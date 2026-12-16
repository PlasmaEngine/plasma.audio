#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Core/ResourceManager/ResourceManager.h>
#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/IO/FileSystem/FileWriter.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/IO/OSFile.h>
#include <Foundation/Types/ScopeExit.h>
#include <Foundation/Utilities/AssetFileHeader.h>
#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/Clips/AudioClipBuilder.h>
#include <PlasmaAudioPlugin/Clips/AudioClipResource.h>
#include <PlasmaAudioPlugin/Clips/AudioClipVoiceSource.h>
#include <PlasmaAudioPlugin/Codecs/OpusCodec.h>
#include <PlasmaAudioPlugin/MiniAudioAtlData.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicBed.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicDecoderDesign.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicSpatializer.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioSoundField.h>
#include <PlasmaAudioTest/Harness/OfflineAudio.h>
#include <TestFramework/Utilities/TestLogInterface.h>

#include <cmath>

// Ambisonic clips: import from FuMa and the channel-count checks, multistream Opus, the channels kept apart (no quad
// down-mix), clips of every codec heard from the direction they were encoded at, the field turning against the listener,
// and the fallback decode without sound fields.
namespace plAmbiClipTestDetail
{
  constexpr double s_fPi = 3.14159265358979323846;

  void Report(const char* szFormat, ...)
  {
    va_list args;
    va_start(args, szFormat);
    char szText[1024];
    vsnprintf(szText, sizeof(szText), szFormat, args);
    va_end(args);
    plTestFramework::Output(plTestOutput::Message, "%s", szText);
  }

  void MakeNoise(plDynamicArray<float>& out_samples, plUInt32 uiCount, plUInt32 uiSeed, float fAmplitude)
  {
    out_samples.SetCountUninitialized(uiCount);
    plUInt32 uiState = uiSeed * 747796405u + 2891336453u;
    for (plUInt32 i = 0; i < uiCount; ++i)
    {
      uiState = uiState * 1664525u + 1013904223u;
      out_samples[i] = fAmplitude * (static_cast<float>(uiState >> 8) / static_cast<float>(1u << 23) - 1.0f);
    }
  }

  /// ambiX direction (front, left, up) from an azimuth (left positive) and elevation in degrees.
  plVec3 AmbiDirection(double fAzimuth, double fElevation = 0.0)
  {
    const double a = fAzimuth * s_fPi / 180.0;
    const double e = fElevation * s_fPi / 180.0;
    return plVec3(static_cast<float>(std::cos(e) * std::cos(a)), static_cast<float>(std::cos(e) * std::sin(a)), static_cast<float>(std::sin(e)));
  }

  /// A mono signal encoded at vDirection (ambiX) into the order's channels, interleaved.
  plAudioClipSourcePcm MakeField(plUInt32 uiOrder, const plVec3& vDirection, const plDynamicArray<float>& mono)
  {
    const plUInt32 uiChannels = plAudioAmbisonics::GetNumChannels(uiOrder);
    double y[plAudioAmbisonics::MaxChannels];
    plAudioAmbisonics::EncodeSn3d(uiOrder, vDirection.x, vDirection.y, vDirection.z, y);

    plAudioClipSourcePcm source;
    source.m_uiChannels = static_cast<plUInt8>(uiChannels);
    source.m_uiSampleRate = 48000;
    source.m_Samples.SetCountUninitialized(mono.GetCount() * uiChannels);
    for (plUInt32 f = 0; f < mono.GetCount(); ++f)
    {
      for (plUInt32 n = 0; n < uiChannels; ++n)
      {
        source.m_Samples[f * uiChannels + n] = static_cast<float>(mono[f] * y[n]);
      }
    }
    return source;
  }

  plResult BuildClip(const plAudioClipSourcePcm& source, const plAudioClipBuildSettings& settings, plDynamicArray<plUInt8>& out_bytes)
  {
    out_bytes.Clear();
    plMemoryStreamContainerWrapperStorage<plDynamicArray<plUInt8>> storage(&out_bytes);
    plMemoryStreamWriter writer(&storage);
    return plAudioClipBuilder::Build(source, settings, writer);
  }

  /// Builds the clip and writes it as :ambitest/<name>.plBinAudioClip, returning the loaded resource.
  plAudioClipResourceHandle WriteClip(plStringView sName, const plAudioClipSourcePcm& source, const plAudioClipBuildSettings& settings)
  {
    plDynamicArray<plUInt8> bytes;
    if (BuildClip(source, settings, bytes).Failed())
      return {};

    plStringBuilder sPath;
    sPath.SetFormat(":ambitest/{}.plBinAudioClip", sName);

    {
      plFileWriter file;
      if (file.Open(sPath).Failed())
        return {};

      plAssetFileHeader assetHeader;
      assetHeader.SetFileHashAndVersion(1, 1);
      if (assetHeader.Write(file).Failed() || file.WriteBytes(bytes.GetData(), bytes.GetCount()).Failed())
        return {};
    }

    return plResourceManager::LoadResource<plAudioClipResource>(sPath);
  }

  /// A looping event playing the clip, without spatialization (the field is the world's).
  void CreateClipEvent(plStringView sEventId, plStringView sClipPath, bool bSpatialize = false)
  {
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(plDynamicArray<float>());
    res.m_SampleData.Clear();
    res.m_Desc.m_SampleNames.Clear();
    res.m_Desc.m_Instruments[0].m_Playlist[0].m_uiSample = plAudioEventSilenceSample;
    res.m_Desc.m_Instruments[0].m_Playlist[0].m_sClip = sClipPath;
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    res.m_Desc.m_bSpatialize = bSpatialize;
    res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::None;
    plAudioTestUtils::CreateEventResource(sEventId, std::move(res));
  }

  void ChannelPowers(const plDynamicArray<float>& interleaved, plUInt32 uiChannels, double* out_pPowers)
  {
    const plUInt32 uiFrames = interleaved.GetCount() / uiChannels;
    for (plUInt32 c = 0; c < uiChannels; ++c)
    {
      double fSum = 0.0;
      for (plUInt32 i = 0; i < uiFrames; ++i)
      {
        fSum += static_cast<double>(interleaved[i * uiChannels + c]) * interleaved[i * uiChannels + c];
      }
      out_pPowers[c] = fSum / plMath::Max(1u, uiFrames);
    }
  }

  double ToDb(double fPower) { return 10.0 * std::log10(fPower + 1e-30); }

  double AngleDifference(double a, double b)
  {
    double d = std::fmod(plMath::Abs(a - b), 360.0);
    return d > 180.0 ? 360.0 - d : d;
  }

  void GetLayout(plUInt32 uiChannels, plAudioAmbisonicSpeakerLayout& out_layout)
  {
    ma_channel map[MA_MAX_CHANNELS];
    ma_channel_map_init_standard(ma_standard_channel_map_default, map, MA_MAX_CHANNELS, uiChannels);
    plAudioAmbisonicDecoderDesign::MakeLayout(map, uiChannels, out_layout);
  }

  double EnergyVectorAzimuth(const plAudioAmbisonicSpeakerLayout& layout, const double* pPowers)
  {
    double x = 0.0, y = 0.0;
    for (plUInt32 k = 0; k < layout.GetCount(); ++k)
    {
      if (!layout.m_IsSpatial[k])
        continue;
      x += pPowers[k] * layout.m_Directions[k].x;
      y += pPowers[k] * layout.m_Directions[k].y;
    }
    return std::atan2(y, x) * 180.0 / s_fPi;
  }

  /// A loudspeaker engine, with sound fields or (bFields false) without any spatializer, so clips decode themselves.
  struct ClipRig
  {
    plOfflineAudioEngine m_Engine;
    plAudioSoundFieldManager m_Fields;
    plAudioAmbisonicSpatializer m_Ambi;
    bool m_bValid = false;

    ClipRig(plUInt32 uiChannels, bool bFields)
      : m_Engine(uiChannels)
    {
      if (!m_Engine.IsValid())
        return;
      ma_engine_listener_set_direction(m_Engine.GetEngine(), 0, 1.0f, 0.0f, 0.0f);
      ma_engine_listener_set_world_up(m_Engine.GetEngine(), 0, 0.0f, 0.0f, -1.0f);

      if (bFields)
      {
        plAudioSoundFieldDecoder decoder;
        if (plAudioSoundFieldDecoder::MakeSpeakerDecoder(m_Engine.GetEngine(), 3, decoder).Failed() || m_Fields.Prepare(m_Engine.GetEngine(), std::move(decoder)).Failed() ||
            m_Ambi.Prepare(&m_Fields, m_Engine.GetChannels()).Failed())
          return;
      }

      plAudioSpatializer::SetActive(bFields ? &m_Ambi : nullptr);
      m_bValid = true;
    }

    ~ClipRig()
    {
      plAudioSpatializer::SetActive(nullptr);
      m_Fields.Shutdown();
    }

    /// Plays the event for a while and returns the power per channel of the last half.
    void Measure(plStringView sEventId, double* out_pPowers, plUInt32 uiBlocks = 30)
    {
      plPlasmaAudioEventManager manager;
      plPlasmaAudioEntityData entity(800);
      plPlasmaAudioEventData eventData;
      PL_TEST_RESULT(manager.ActivateEvent(sEventId, &entity, &eventData, m_Engine.GetBusGraph(), m_Engine.GetEngine()));

      plDynamicArray<float> samples;
      m_Engine.RenderBlocksAll(uiBlocks / 2, &manager, samples);
      samples.Clear();
      m_Engine.RenderBlocksAll(uiBlocks / 2, &manager, samples);
      ChannelPowers(samples, m_Engine.GetChannels(), out_pPowers);

      manager.StopAll(true);
      m_Engine.RenderBlocks(4, &manager, nullptr);
    }
  };

  struct DataDirScope
  {
    bool m_bValid = false;
    DataDirScope() { m_bValid = plFileSystem::AddDataDirectory(">pltest/", "PlasmaAudioAmbiClipTest", "ambitest", plDataDirUsage::AllowWrites).Succeeded(); }
    ~DataDirScope() { plFileSystem::RemoveDataDirectoryGroup("PlasmaAudioAmbiClipTest"); }
  };
} // namespace plAmbiClipTestDetail

using namespace plAmbiClipTestDetail;

PL_CREATE_SIMPLE_TEST(Ambisonics, FormatFromFileName)
{
  // What the import guesses from a file's name. "sn3d" is ambiX's own scaling and must not be read as N3D, which would
  // turn orders 1 to 3 down by about 4.8, 7.0 and 8.5 dB. The short tags "foa" and "hoa" count only as tags: a 4-channel
  // "foam" sound is not a sound field.
  struct Case
  {
    const char* m_szName;
    plUInt32 m_uiChannels;
    bool m_bAmbisonic;
    plAudioAmbisonicFormat::Enum m_Format;
  };
  const Case cases[] = {
    {"room_ambix_sn3d", 16, true, plAudioAmbisonicFormat::AmbiX},
    {"Room_AmbiX_SN3D", 4, true, plAudioAmbisonicFormat::AmbiX},
    {"room_ambix_n3d", 16, true, plAudioAmbisonicFormat::N3D},
    {"forest-hoa-N3D", 9, true, plAudioAmbisonicFormat::N3D},
    {"n3d_ambisonic", 4, true, plAudioAmbisonicFormat::N3D},
    {"hoa_n3d2", 9, true, plAudioAmbisonicFormat::AmbiX},
    {"forest_fuma", 4, true, plAudioAmbisonicFormat::FuMa},
    {"forest_bformat", 4, true, plAudioAmbisonicFormat::AmbiX},
    {"room_ambix", 6, false, plAudioAmbisonicFormat::AmbiX},
    {"dialogue_n3d", 4, false, plAudioAmbisonicFormat::AmbiX},
    {"forest_hoa3", 16, true, plAudioAmbisonicFormat::AmbiX},
    {"FOA-wind", 4, true, plAudioAmbisonicFormat::AmbiX},
    {"foam_hit", 4, false, plAudioAmbisonicFormat::AmbiX},
    {"whoa_vo", 4, false, plAudioAmbisonicFormat::AmbiX},
  };

  for (const Case& c : cases)
  {
    plAudioAmbisonicFormat::Enum format = plAudioAmbisonicFormat::FuMa;
    const bool bAmbisonic = plAudioAmbisonics::GuessFormatFromFileName(c.m_szName, c.m_uiChannels, format);
    PL_TEST_BOOL_MSG(bAmbisonic == c.m_bAmbisonic, "'%s', %u channels: ambisonic %d", c.m_szName, c.m_uiChannels, bAmbisonic ? 1 : 0);
    PL_TEST_INT_MSG(format, c.m_Format, "'%s'", c.m_szName);
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, DemoSounds)
{
  // The Ambisonics Demo sample's recordings (Utilities/MakeAmbisonicsDemoSounds.py). The chime files at every order and
  // in every format are one field, so once converted to ambiX each matches the order-3 ambiX file cut to its channels.
  // The test runs from <package>/Bin/Tests/<config>.
  plStringBuilder sFolder = plOSFile::GetApplicationDirectory();
  sFolder.AppendPath("../../../Samples/AmbisonicsDemo/Sounds");
  sFolder.MakeCleanPath();

  auto Decode = [&](const char* szName, plAudioClipSourcePcm& out_source)
  {
    plStringBuilder sPath = sFolder;
    sPath.AppendPath(szName);
    return PL_TEST_BOOL_MSG(plAudioClipBuilder::DecodeSourceFile(sPath, out_source).Succeeded(), "%s did not decode", sPath.GetData());
  };

  // no channel of any file above -3 dBFS (one 16-bit step of headroom for the rounding)
  const float fPeakLimit = plMath::Pow(10.0f, -3.0f / 20.0f) + 1.0f / 32768.0f;
  auto Peak = [](const plAudioClipSourcePcm& source)
  {
    float fPeak = 0.0f;
    for (float f : source.m_Samples)
      fPeak = plMath::Max(fPeak, plMath::Abs(f));
    return fPeak;
  };

  plAudioClipSourcePcm reference;
  if (!Decode("Chimes_hoa3_ambix.wav", reference))
    return;
  PL_TEST_INT(reference.m_uiChannels, 16);
  PL_TEST_INT(reference.m_uiSampleRate, 48000);
  const plUInt64 uiFrames = reference.GetFrames();
  PL_TEST_INT(static_cast<plInt64>(uiFrames), 8 * 48000);

  struct Case
  {
    const char* m_szName;
    plUInt32 m_uiOrder;
    plAudioAmbisonicFormat::Enum m_Format;
  };

  const Case cases[] = {
    {"Chimes_foa_ambix.wav", 1, plAudioAmbisonicFormat::AmbiX},
    {"Chimes_hoa2_ambix.wav", 2, plAudioAmbisonicFormat::AmbiX},
    {"Chimes_hoa3_ambix.wav", 3, plAudioAmbisonicFormat::AmbiX},
    {"Chimes_foa_fuma.wav", 1, plAudioAmbisonicFormat::FuMa},
    {"Chimes_hoa3_n3d.wav", 3, plAudioAmbisonicFormat::N3D},
    {"Carousel_hoa3_ambix.wav", 3, plAudioAmbisonicFormat::AmbiX},
  };

  for (const Case& c : cases)
  {
    plAudioClipSourcePcm source;
    if (!Decode(c.m_szName, source))
      continue;

    const plUInt32 uiChannels = plAudioAmbisonics::GetNumChannels(c.m_uiOrder);
    if (!PL_TEST_INT_MSG(source.m_uiChannels, uiChannels, "%s", c.m_szName))
      continue;

    // the name tells the clip import the format
    plAudioAmbisonicFormat::Enum format = plAudioAmbisonicFormat::AmbiX;
    PL_TEST_BOOL_MSG(plAudioAmbisonics::GuessFormatFromFileName(c.m_szName, uiChannels, format), "%s", c.m_szName);
    PL_TEST_INT_MSG(format, c.m_Format, "%s", c.m_szName);

    const float fPeak = Peak(source);
    PL_TEST_BOOL_MSG(fPeak <= fPeakLimit, "%s peaks at %.2f dBFS", c.m_szName, 20.0f * plMath::Log10(fPeak));

    // the carousel is a different recording
    if (plStringUtils::StartsWith(c.m_szName, "Carousel"))
      continue;

    if (!PL_TEST_INT_MSG(static_cast<plInt64>(source.GetFrames()), static_cast<plInt64>(uiFrames), "%s", c.m_szName))
      continue;
    if (!PL_TEST_RESULT(plAudioAmbisonics::ConvertToAmbiX(c.m_Format, c.m_uiOrder, source.m_Samples.GetData(), uiFrames)))
      continue;

    float fMaxError = 0.0f;
    for (plUInt64 f = 0; f < uiFrames; ++f)
    {
      for (plUInt32 n = 0; n < uiChannels; ++n)
      {
        fMaxError = plMath::Max(fMaxError, plMath::Abs(source.m_Samples[static_cast<plUInt32>(f * uiChannels + n)] - reference.m_Samples[static_cast<plUInt32>(f * 16 + n)]));
      }
    }
    Report("Ambisonics/DemoSounds: %s, largest difference to the order-3 ambiX file %.6f", c.m_szName, fMaxError);
    PL_TEST_BOOL_MSG(fMaxError < 1e-4f, "%s differs from the order-3 ambiX file by %.6f", c.m_szName, fMaxError);
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, FuMaImport)
{
  plDynamicArray<float> mono;
  // longer than the loudness meter's 400 ms gating block, so the clip gets a measured loudness
  MakeNoise(mono, 28800, 3, 0.25f);

  for (plUInt32 uiOrder = 1; uiOrder <= 3; uiOrder += 2)
  {
    // the field in ambiX, and the same field written the FuMa way
    const plAudioClipSourcePcm ambiX = MakeField(uiOrder, AmbiDirection(40.0, 20.0), mono);
    const plUInt32 uiChannels = ambiX.m_uiChannels;

    plAudioAmbisonics::ChannelConversion conversion[plAudioAmbisonics::MaxChannels];
    if (!PL_TEST_RESULT(plAudioAmbisonics::GetConversionToAmbiX(plAudioAmbisonicFormat::FuMa, uiOrder, conversion)))
      continue;

    plAudioClipSourcePcm fuma = ambiX;
    for (plUInt32 f = 0; f < mono.GetCount(); ++f)
    {
      for (plUInt32 n = 0; n < uiChannels; ++n)
      {
        fuma.m_Samples[f * uiChannels + conversion[n].m_uiSource] = ambiX.m_Samples[f * uiChannels + n] / conversion[n].m_fScale;
      }
    }

    plAudioClipBuildSettings settings;
    settings.m_eCodec = plAudioClipCodec::Pcm16;
    settings.m_eLoadMode = plAudioClipLoadMode::CompressedInMemory;
    settings.m_bAmbisonic = true;
    settings.m_eAmbisonicFormat = plAudioAmbisonicFormat::FuMa;
    settings.m_bForceMono = true; // ignored for an ambisonic clip

    plDynamicArray<plUInt8> bytes;
    if (!PL_TEST_RESULT(BuildClip(fuma, settings, bytes)))
      continue;

    plAudioClipHeader header;
    plRawMemoryStreamReader reader(bytes);
    if (!PL_TEST_RESULT(header.Read(reader)))
      continue;

    PL_TEST_INT(header.m_uiVersion, 5);
    PL_TEST_BOOL(header.m_bAmbisonic);
    PL_TEST_INT(header.m_uiChannels, uiChannels);
    PL_TEST_INT(header.m_uiAmbisonicSourceFormat, plAudioAmbisonicFormat::FuMa);
    PL_TEST_BOOL(plMath::IsFinite(header.m_fMeasuredLufs));

    // the payload (PCM16 right after the header and its section) is the ambiX field
    const plUInt32 uiPayloadStart = static_cast<plUInt32>(reader.GetReadPosition()) + header.m_Languages[0].m_uiPrimingBytes + header.m_Languages[0].m_uiLoopPrimingBytes;
    const plInt16* pPcm = reinterpret_cast<const plInt16*>(bytes.GetData() + uiPayloadStart);
    float fMaxError = 0.0f;
    for (plUInt32 i = 0; i < mono.GetCount() * uiChannels; ++i)
    {
      fMaxError = plMath::Max(fMaxError, plMath::Abs(pPcm[i] / 32767.0f - ambiX.m_Samples[i]));
    }
    Report("Ambisonics/FuMaImport: order %u, largest difference to the ambiX field %.5f", uiOrder, fMaxError);
    PL_TEST_BOOL(fMaxError < 2e-4f);
  }

  // an ambisonic clip needs a whole order's channels, and FuMa ends at order 3
  {
    plTestLogInterface log;
    plTestLogSystemScope logScope(&log, true);
    log.ExpectMessage("the source has 5", plLogMsgType::ErrorMsg);
    log.ExpectMessage("the source has 25", plLogMsgType::ErrorMsg);

    plAudioClipSourcePcm five;
    five.m_uiChannels = 5;
    five.m_Samples.SetCount(5 * 4800);

    plAudioClipBuildSettings settings;
    settings.m_bAmbisonic = true;
    plDynamicArray<plUInt8> bytes;
    PL_TEST_BOOL(BuildClip(five, settings, bytes).Failed());

    plAudioClipSourcePcm twentyFive;
    twentyFive.m_uiChannels = 25;
    twentyFive.m_Samples.SetCount(25 * 4800);
    settings.m_eAmbisonicFormat = plAudioAmbisonicFormat::FuMa;
    PL_TEST_BOOL(BuildClip(twentyFive, settings, bytes).Failed());
  }

  // an older header reads as not ambisonic
  {
    plAudioClipSourcePcm stereo;
    stereo.m_uiChannels = 2;
    stereo.m_Samples.SetCount(2 * 4800);
    plAudioClipBuildSettings settings;
    settings.m_eCodec = plAudioClipCodec::Pcm16;
    plDynamicArray<plUInt8> bytes;
    if (PL_TEST_RESULT(BuildClip(stereo, settings, bytes)))
    {
      plAudioClipHeader header;
      plRawMemoryStreamReader reader(bytes);
      PL_TEST_RESULT(header.Read(reader));
      PL_TEST_BOOL(!header.m_bAmbisonic);
    }
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, TrimAfterConversion)
{
  // The clip window maps loop markers drawn on the built waveform back to source time with the trim the builder
  // reports. An N3D field whose 480-frame intro has only a first-order channel at 0.12 clears a -20 dB trim level as it
  // is in the file, but not once converted to ambiX (0.12 / sqrt(3) = 0.069): the builder trims the intro and says so.
  plDynamicArray<float> mono;
  MakeNoise(mono, 28800, 5, 0.25f);

  constexpr plUInt32 uiIntro = 480;
  plAudioClipSourcePcm source;
  source.m_uiChannels = 4;
  source.m_uiSampleRate = 48000;
  source.m_Samples.SetCount((uiIntro + mono.GetCount()) * 4);
  for (plUInt32 f = 0; f < uiIntro; ++f)
    source.m_Samples[f * 4 + 1] = 0.12f;
  for (plUInt32 f = 0; f < mono.GetCount(); ++f)
    source.m_Samples[(uiIntro + f) * 4] = mono[f];

  plAudioClipBuildSettings settings;
  settings.m_eCodec = plAudioClipCodec::Pcm16;
  settings.m_eLoadMode = plAudioClipLoadMode::CompressedInMemory;
  settings.m_bAmbisonic = true;
  settings.m_eAmbisonicFormat = plAudioAmbisonicFormat::N3D;
  settings.m_fTrimSilenceDb = -20.0f;

  plDynamicArray<plUInt8> bytes;
  plMemoryStreamContainerWrapperStorage<plDynamicArray<plUInt8>> storage(&bytes);
  plMemoryStreamWriter writer(&storage);
  double fTrim = -1.0;
  if (!PL_TEST_RESULT(plAudioClipBuilder::Build(source, settings, writer, fTrim)))
    return;

  // the noise's first frame may itself be under the level, so the trim is at least the intro
  const double fTrimFrames = fTrim * 48000.0;
  plTestFramework::Output(plTestOutput::Message, "Ambisonics/TrimAfterConversion: trimmed %.1f frames (intro %u)", fTrimFrames, uiIntro);
  PL_TEST_BOOL(fTrimFrames >= uiIntro - 0.5 && fTrimFrames < uiIntro + 8.0);

  // as an ambiX file the intro is loud enough and stays
  settings.m_eAmbisonicFormat = plAudioAmbisonicFormat::AmbiX;
  bytes.Clear();
  plMemoryStreamContainerWrapperStorage<plDynamicArray<plUInt8>> storage2(&bytes);
  plMemoryStreamWriter writer2(&storage2);
  if (PL_TEST_RESULT(plAudioClipBuilder::Build(source, settings, writer2, fTrim)))
    PL_TEST_DOUBLE(fTrim, 0.0, 1e-9);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, OpusMultistream)
{
  // 16 channels, each its own sine and channel 5 silent: every channel decodes to its own signal
  constexpr plUInt32 uiChannels = 16;
  constexpr plUInt32 uiFrames = 48000;
  plDynamicArray<float> samples;
  samples.SetCountUninitialized(uiFrames * uiChannels);
  for (plUInt32 f = 0; f < uiFrames; ++f)
  {
    for (plUInt32 c = 0; c < uiChannels; ++c)
    {
      const double fHz = 200.0 + 150.0 * c;
      samples[f * uiChannels + c] = c == 5 ? 0.0f : 0.3f * static_cast<float>(std::sin(2.0 * s_fPi * fHz * f / 48000.0));
    }
  }

  plDynamicArray<plUInt8> payload;
  plUInt32 uiPreSkip = 0;
  plDynamicArray<plAudioClipSeekEntry> seekTable;
  if (!PL_TEST_RESULT(plOpusCodec::Encode(samples, static_cast<plUInt8>(uiChannels), 96000, payload, uiPreSkip, seekTable)))
    return;

  plDynamicArray<plInt16> decoded;
  if (!PL_TEST_RESULT(plOpusCodec::Decode(payload, static_cast<plUInt8>(uiChannels), uiPreSkip, uiFrames, decoded)))
    return;

  const double fKbps = payload.GetCount() * 8.0 / 1000.0;
  double fWorstSnr = 1000.0;
  plUInt32 uiWorstChannel = 0;
  for (plUInt32 c = 0; c < uiChannels; ++c)
  {
    double fSignal = 0.0, fError = 0.0;
    for (plUInt32 f = 4800; f < uiFrames - 4800; ++f)
    {
      const double fExpected = samples[f * uiChannels + c];
      const double fGot = decoded[f * uiChannels + c] / 32767.0;
      fSignal += fExpected * fExpected;
      fError += (fGot - fExpected) * (fGot - fExpected);
    }

    if (c == 5)
    {
      const double fSilenceDb = ToDb(fError / (uiFrames - 9600));
      Report("Ambisonics/OpusMultistream: the silent channel decodes at %.1f dBFS", fSilenceDb);
      PL_TEST_BOOL(fSilenceDb < -60.0);
      continue;
    }

    const double fSnr = 10.0 * std::log10(fSignal / plMath::Max(fError, 1e-20));
    if (fSnr < fWorstSnr)
    {
      fWorstSnr = fSnr;
      uiWorstChannel = c;
    }
  }

  // the worst channel's best alignment: anything but 0 is a delay between the streams, not coding noise
  plInt32 iBestLag = 0;
  double fBestCorrelation = -1e30;
  for (plInt32 iLag = -48; iLag <= 48; ++iLag)
  {
    double fCorrelation = 0.0;
    for (plUInt32 f = 4800; f < uiFrames - 4800; ++f)
    {
      fCorrelation += samples[f * uiChannels + uiWorstChannel] * (decoded[(f + iLag) * uiChannels + uiWorstChannel] / 32767.0);
    }
    if (fCorrelation > fBestCorrelation)
    {
      fBestCorrelation = fCorrelation;
      iBestLag = iLag;
    }
  }

  Report("Ambisonics/OpusMultistream: 16 channels at %.0f kbps, worst channel SNR %.1f dB (channel %u, best aligned %+d frames)", fKbps, fWorstSnr, uiWorstChannel, iBestLag);
  PL_TEST_INT(iBestLag, 0);
  PL_TEST_BOOL(fWorstSnr > 15.0);

  // more than a whole order's channels is not an Opus clip
  plTestLogInterface log;
  plTestLogSystemScope logScope(&log, true);
  log.ExpectMessage("the source has 5 channels", plLogMsgType::ErrorMsg);
  plDynamicArray<float> five;
  five.SetCount(5 * 960);
  PL_TEST_BOOL(plOpusCodec::Encode(five, 5, 96000, payload, uiPreSkip, seekTable).Failed());
}

PL_CREATE_SIMPLE_TEST(Ambisonics, ClipDirections)
{
  // a noise field at 60 degrees to the left, as a clip of each codec, heard on 7.1 from where it was encoded
  DataDirScope dataDir;
  if (!PL_TEST_BOOL(dataDir.m_bValid))
    return;

  plDynamicArray<float> mono;
  MakeNoise(mono, 48000, 11, 0.3f);

  struct Case
  {
    const char* m_szName;
    plUInt32 m_uiOrder;
    plAudioClipCodec::Enum m_eCodec;
    plAudioClipLoadMode::Enum m_eLoadMode;
  };
  const Case cases[] = {
    {"Pcm1", 1, plAudioClipCodec::Pcm16, plAudioClipLoadMode::DecompressOnLoad},
    {"Pcm3", 3, plAudioClipCodec::Pcm16, plAudioClipLoadMode::DecompressOnLoad},
    {"Adpcm1", 1, plAudioClipCodec::ImaAdpcm, plAudioClipLoadMode::CompressedInMemory},
    {"Opus1", 1, plAudioClipCodec::Opus, plAudioClipLoadMode::CompressedInMemory},
    {"Opus3", 3, plAudioClipCodec::Opus, plAudioClipLoadMode::CompressedInMemory},
  };

  plAudioAmbisonicSpeakerLayout layout;
  GetLayout(8, layout);

  double fPcmLevel[plAudioAmbisonics::MaxOrder + 1];
  for (double& f : fPcmLevel)
    f = plMath::Infinity<double>();

  for (const Case& c : cases)
  {
    plAudioClipBuildSettings settings;
    settings.m_eCodec = c.m_eCodec;
    settings.m_eLoadMode = c.m_eLoadMode;
    settings.m_bAmbisonic = true;

    plAudioClipResourceHandle hClip = WriteClip(c.m_szName, MakeField(c.m_uiOrder, AmbiDirection(60.0), mono), settings);
    plResourceLock<plAudioClipResource> pClip(hClip, plResourceAcquireMode::BlockTillLoaded);
    if (!PL_TEST_BOOL_MSG(pClip.GetAcquireResult() == plResourceAcquireResult::Final, "clip %s did not load", c.m_szName))
      continue;
    PL_TEST_BOOL(pClip->GetHeader().m_bAmbisonic);

    // the channels have no speaker positions
    {
      plAudioClipVoiceSource voice;
      if (PL_TEST_RESULT(pClip->CreateVoiceSource(voice, nullptr)))
      {
        ma_channel map[16] = {};
        ma_uint32 uiChannels = 0;
        ma_data_source_get_data_format(voice.m_pSource, nullptr, &uiChannels, nullptr, map, 16);
        PL_TEST_INT(uiChannels, plAudioAmbisonics::GetNumChannels(c.m_uiOrder));
        PL_TEST_INT(map[0], MA_CHANNEL_AUX_0);
        PL_TEST_INT(map[3], MA_CHANNEL_AUX_3);
      }
    }

    plStringBuilder sPath, sEvent;
    sPath.SetFormat(":ambitest/{}.plBinAudioClip", c.m_szName);
    sEvent.SetFormat("PlasmaAudioTest:AmbiClip{}", c.m_szName);
    CreateClipEvent(sEvent, sPath);

    ClipRig rig(8, true);
    if (!PL_TEST_BOOL(rig.m_bValid))
      return;

    double powers[8];
    rig.Measure(sEvent, powers);
    const plAudioSoundFieldManager::Stats stats = rig.m_Fields.TakeStats();

    const double fAzimuth = EnergyVectorAzimuth(layout, powers);
    double fTotal = 0.0;
    for (double f : powers)
      fTotal += f;
    Report("Ambisonics/ClipDirections: %s heard at %.1f degrees (encoded at 60), %.1f dB", c.m_szName, fAzimuth, ToDb(fTotal));
    PL_TEST_BOOL_MSG(AngleDifference(fAzimuth, 60.0) < 15.0, "%s heard at %.1f degrees", c.m_szName, fAzimuth);
    PL_TEST_BOOL(ToDb(fTotal) > -40.0);

    // the codecs keep the field's level: the PCM clip of the same order is the reference (cases list PCM first)
    const double fLevel = ToDb(fTotal);
    if (c.m_eCodec == plAudioClipCodec::Pcm16)
    {
      fPcmLevel[c.m_uiOrder] = fLevel;
    }
    else if (plMath::IsFinite(fPcmLevel[c.m_uiOrder]))
    {
      PL_TEST_BOOL_MSG(plMath::Abs(fLevel - fPcmLevel[c.m_uiOrder]) < 1.0, "%s is %+.1f dB against PCM", c.m_szName, fLevel - fPcmLevel[c.m_uiOrder]);
    }
    PL_TEST_BOOL(stats.m_fCostMicroseconds > 0.0);
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, ListenerRotation)
{
  // the rotation itself: a field direction turned by the listener's orientation, read back from the first order
  {
    struct Turn
    {
      plVec3 m_vForward;
      plVec3 m_vUp;
    };
    const Turn turns[] = {
      {plVec3(0, -1, 0), plVec3(0, 0, 1)},                            // facing left
      {plVec3(-1, 0, 0), plVec3(0, 0, 1)},                            // facing back
      {plVec3(0, 0, 1), plVec3(-1, 0, 0)},                            // looking up
      {plVec3(1, 0, 0), plVec3(0, 1, 1).GetNormalized()},             // rolled
      {plVec3(1, 1, 0.5f).GetNormalized(), plVec3(-0.2f, 0.1f, 1.0f)}, // anywhere
    };

    double fWorst = 0.0;
    for (const Turn& turn : turns)
    {
      const plMat3 m = plAudioAmbisonicBed::ComputeRotation(turn.m_vForward, turn.m_vUp, plVec3(1, 0, 0), plVec3(0, 0, 1));
      float rotation[plMaAmbiBedNode::MatrixSize];
      plAudioAmbisonics::ComputeRotationMatrix(3, m, rotation);

      for (plUInt32 d = 0; d < 6; ++d)
      {
        const plVec3 vSource = AmbiDirection(d * 60.0, d % 2 == 0 ? 0.0 : 30.0);

        // where the listener hears it: the world direction (Plasma: +y right) in listener space, as ambiX
        const plVec3 vWorld(vSource.x, -vSource.y, vSource.z);
        plVec3 f = turn.m_vForward.GetNormalized();
        plVec3 r = turn.m_vUp.CrossRH(f).GetNormalized();
        plVec3 u = f.CrossRH(r);
        const plVec3 vExpected(vWorld.Dot(f), -vWorld.Dot(r), vWorld.Dot(u));

        float in[16], out[16];
        double y[16];
        plAudioAmbisonics::EncodeSn3d(3, vSource.x, vSource.y, vSource.z, y);
        for (plUInt32 n = 0; n < 16; ++n)
          in[n] = static_cast<float>(y[n]);
        plAudioAmbisonics::ApplyRotation(3, rotation, in, out);

        // the rotated field is the field encoded at the expected direction
        double expected[16];
        plAudioAmbisonics::EncodeSn3d(3, vExpected.x, vExpected.y, vExpected.z, expected);
        for (plUInt32 n = 0; n < 16; ++n)
        {
          PL_TEST_FLOAT(out[n], static_cast<float>(expected[n]), 2e-4f);
        }

        // ACN 1..3 are Y, Z, X
        const plVec3 vHeard = plVec3(out[3], out[1], out[2]).GetNormalized();
        fWorst = plMath::Max(fWorst, static_cast<double>(plMath::ACos(plMath::Clamp(vHeard.Dot(vExpected), -1.0f, 1.0f)).GetDegree()));
      }
    }
    Report("Ambisonics/ListenerRotation: largest direction error of the turned field %.3f degrees", fWorst);
    PL_TEST_BOOL(fWorst < 1.0);
  }

  // through the engine: a field in front of the world, heard on 7.1 by a listener facing left, then back
  DataDirScope dataDir;
  if (!PL_TEST_BOOL(dataDir.m_bValid))
    return;

  plDynamicArray<float> mono;
  MakeNoise(mono, 48000, 13, 0.3f);
  plAudioClipBuildSettings settings;
  settings.m_eCodec = plAudioClipCodec::Pcm16;
  settings.m_bAmbisonic = true;
  plAudioClipResourceHandle hClip = WriteClip("Rotate", MakeField(3, AmbiDirection(0.0), mono), settings);
  plResourceLock<plAudioClipResource> pClip(hClip, plResourceAcquireMode::BlockTillLoaded);
  if (!PL_TEST_BOOL(pClip.GetAcquireResult() == plResourceAcquireResult::Final))
    return;
  CreateClipEvent("PlasmaAudioTest:AmbiRotate", ":ambitest/Rotate.plBinAudioClip");

  plAudioAmbisonicSpeakerLayout layout;
  GetLayout(8, layout);

  struct Facing
  {
    plVec3 m_vDirection;
    double m_fExpected; ///< ambiX azimuth the world's front is heard at
  };
  const Facing facings[] = {{plVec3(1, 0, 0), 0.0}, {plVec3(0, -1, 0), -90.0}, {plVec3(-1, 0, 0), 180.0}, {plVec3(0, 1, 0), 90.0}};
  for (const Facing& facing : facings)
  {
    ClipRig rig(8, true);
    if (!PL_TEST_BOOL(rig.m_bValid))
      return;
    ma_engine_listener_set_direction(rig.m_Engine.GetEngine(), 0, facing.m_vDirection.x, facing.m_vDirection.y, facing.m_vDirection.z);

    double powers[8];
    rig.Measure("PlasmaAudioTest:AmbiRotate", powers);
    const double fAzimuth = EnergyVectorAzimuth(layout, powers);
    Report("Ambisonics/ListenerRotation: facing (%.0f, %.0f) the world's front is heard at %.1f degrees (expected %.0f)", facing.m_vDirection.x, facing.m_vDirection.y, fAzimuth, facing.m_fExpected);
    PL_TEST_BOOL(AngleDifference(fAzimuth, facing.m_fExpected) < 15.0);
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, FallbackDecode)
{
  // In Panning mode there are no sound fields: the clip decodes itself onto the layout. On miniaudio's four channels
  // (FL, FR, FC, BC) a first-order field in front plays from the front speakers (read as speaker channels it would play
  // W, Y, Z, X from FL, FR, FC, BC), and on 5.1 its speakers are as loud as a panned voice's averaged over the sphere.
  DataDirScope dataDir;
  if (!PL_TEST_BOOL(dataDir.m_bValid))
    return;

  plDynamicArray<float> mono;
  MakeNoise(mono, 48000, 17, 0.3f);
  plAudioClipBuildSettings settings;
  settings.m_eCodec = plAudioClipCodec::Pcm16;
  settings.m_bAmbisonic = true;
  plAudioClipResourceHandle hClip = WriteClip("Fallback", MakeField(1, AmbiDirection(0.0), mono), settings);
  plResourceLock<plAudioClipResource> pClip(hClip, plResourceAcquireMode::BlockTillLoaded);
  if (!PL_TEST_BOOL(pClip.GetAcquireResult() == plResourceAcquireResult::Final))
    return;
  CreateClipEvent("PlasmaAudioTest:AmbiFallback", ":ambitest/Fallback.plBinAudioClip");

  {
    ClipRig rig(4, false);
    if (!PL_TEST_BOOL(rig.m_bValid))
      return;

    ma_channel map[4];
    ma_channel_map_init_standard(ma_standard_channel_map_default, map, 4, 4);
    PL_TEST_BOOL(map[0] == MA_CHANNEL_FRONT_LEFT && map[1] == MA_CHANNEL_FRONT_RIGHT && map[2] == MA_CHANNEL_FRONT_CENTER && map[3] == MA_CHANNEL_BACK_CENTER);

    double powers[4];
    rig.Measure("PlasmaAudioTest:AmbiFallback", powers);
    const double fFront = ToDb(powers[0] + powers[1] + powers[2]);
    const double fBack = ToDb(powers[3]);
    Report("Ambisonics/FallbackDecode: 4 ch FL %.1f FR %.1f FC %.1f BC %.1f dB", ToDb(powers[0]), ToDb(powers[1]), ToDb(powers[2]), ToDb(powers[3]));
    PL_TEST_BOOL_MSG(fFront - fBack > 4.0, "front %.1f dB over the back", fFront - fBack);
    PL_TEST_BOOL(plMath::Abs(ToDb(powers[0]) - ToDb(powers[1])) < 0.5);
  }

  {
    // more outputs than 16 (22.2 has 24): the clip still decodes, from the front
    ClipRig rig(24, false);
    if (!PL_TEST_BOOL(rig.m_bValid))
      return;

    double powers[24];
    rig.Measure("PlasmaAudioTest:AmbiFallback", powers);
    double fTotal = 0.0;
    for (double fPower : powers)
      fTotal += fPower;
    Report("Ambisonics/FallbackDecode: 24 ch total %.1f dB, FL %.1f FR %.1f BL %.1f BR %.1f dB", ToDb(fTotal), ToDb(powers[0]), ToDb(powers[1]), ToDb(powers[4]), ToDb(powers[5]));
    PL_TEST_BOOL_MSG(fTotal > 1e-4, "24 channels: the clip did not play");
    PL_TEST_BOOL_MSG(powers[0] + powers[1] > powers[4] + powers[5], "24 channels: the front is not louder than the back");
  }

  {
    // the same noise as a mono voice panned to the front
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(mono);
    res.m_Desc.m_bSpatialize = true;
    res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::None;
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    plAudioTestUtils::CreateEventResource("PlasmaAudioTest:AmbiFallbackPanned", std::move(res));

    ClipRig rig(6, false);
    if (!PL_TEST_BOOL(rig.m_bValid))
      return;

    ma_channel map[6];
    ma_channel_map_init_standard(ma_standard_channel_map_default, map, 6, 6);
    plAudioAmbisonicSpeakerLayout layout;
    plAudioAmbisonicDecoderDesign::MakeLayout(map, 6, layout);

    double bed[6];
    rig.Measure("PlasmaAudioTest:AmbiFallback", bed);

    // the panned voice from the six axes: its per-speaker power is close to a quadratic in the direction, which the
    // octahedron averages exactly as the whole sphere does
    const plVec3 axes[] = {plVec3(1, 0, 0), plVec3(-1, 0, 0), plVec3(0, 1, 0), plVec3(0, -1, 0), plVec3(0, 0, 1), plVec3(0, 0, -1)};
    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(810);
    entity.m_LastTransform.m_vPosition = axes[0] * 2.0f;
    plPlasmaAudioEventData eventData;
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiFallbackPanned", &entity, &eventData, rig.m_Engine.GetBusGraph(), rig.m_Engine.GetEngine()));

    double fPannedAverage = 0.0;
    double fPannedFront = 0.0;
    plDynamicArray<float> samples;
    for (plUInt32 a = 0; a < PL_ARRAY_SIZE(axes); ++a)
    {
      entity.m_LastTransform.m_vPosition = axes[a] * 2.0f;
      samples.Clear();
      rig.m_Engine.RenderBlocksAll(8, &manager, samples);
      samples.Clear();
      rig.m_Engine.RenderBlocksAll(15, &manager, samples);

      double panned[6];
      ChannelPowers(samples, 6, panned);
      double fPower = 0.0;
      for (plUInt32 c = 0; c < 6; ++c)
      {
        fPower += layout.m_IsSpatial[c] ? panned[c] : 0.0;
      }
      fPannedAverage += fPower / PL_ARRAY_SIZE(axes);
      fPannedFront = a == 0 ? fPower : fPannedFront;
    }
    manager.StopAll(true);
    rig.m_Engine.RenderBlocks(4, &manager, nullptr);

    // the LFE: miniaudio plays the panned voice full band from it, the field leaves it silent
    double fBed = 0.0;
    for (plUInt32 c = 0; c < 6; ++c)
    {
      fBed += layout.m_IsSpatial[c] ? bed[c] : 0.0;
      if (map[c] == MA_CHANNEL_LFE)
      {
        PL_TEST_BOOL_MSG(bed[c] < 1e-10, "the field plays %.1f dB from the LFE", ToDb(bed[c]));
      }
    }
    Report("Ambisonics/FallbackDecode: 5.1 speakers, the field %+.2f dB against the panned voice over the sphere (%+.2f dB against it in front)", ToDb(fBed) - ToDb(fPannedAverage), ToDb(fBed) - ToDb(fPannedFront));
    PL_TEST_BOOL(plMath::Abs(ToDb(fBed) - ToDb(fPannedAverage)) < 1.0);
  }
}
