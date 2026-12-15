#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Foundation/IO/MemoryStream.h>
#include <PlasmaAudioPlugin/Clips/AudioClipBuilder.h>
#include <PlasmaAudioPlugin/Clips/AudioClipResource.h>
#include <PlasmaAudioPlugin/Events/AudioSpeechTap.h>
#include <PlasmaAudioPlugin/Events/AudioVoiceManager.h>
#include <PlasmaAudioPlugin/MiniAudioAtlData.h>
#include <PlasmaAudioTest/Harness/OfflineAudio.h>

#include <cmath>

PL_CREATE_SIMPLE_TEST_GROUP(LipSync);

namespace
{
  void Report(plStringView sText)
  {
    plStringBuilder sTmp = sText;
    plTestFramework::Output(plTestOutput::Message, "%s", sTmp.GetData());
  }

  /// \brief A vowel-like tone at 48 kHz: harmonics of 150 Hz shaped by two formant bumps (730 Hz and 1090 Hz, an open
  /// "ah"), between stretches of silence.
  plAudioClipSourcePcm MakeSpeechSource(double fLeadSeconds, double fVowelSeconds, double fTailSeconds)
  {
    constexpr double fRate = 48000.0;
    constexpr double fF0 = 150.0;

    plAudioClipSourcePcm source;
    source.m_uiSampleRate = 48000;
    source.m_uiChannels = 1;

    const plUInt32 uiLead = static_cast<plUInt32>(fLeadSeconds * fRate);
    const plUInt32 uiVowel = static_cast<plUInt32>(fVowelSeconds * fRate);
    const plUInt32 uiTail = static_cast<plUInt32>(fTailSeconds * fRate);

    source.m_Samples.SetCount(uiLead + uiVowel + uiTail);

    double amplitudes[32] = {};
    double fSum = 0.0;
    for (plUInt32 k = 1; k < 32; ++k)
    {
      const double fFreq = k * fF0;
      const double f1 = (fFreq - 730.0) / 120.0;
      const double f2 = (fFreq - 1090.0) / 150.0;
      amplitudes[k] = plMath::Exp(-0.5 * f1 * f1) + 0.6 * plMath::Exp(-0.5 * f2 * f2) + 0.02;
      fSum += amplitudes[k];
    }

    for (plUInt32 i = 0; i < uiVowel; ++i)
    {
      const double t = i / fRate;
      double fValue = 0.0;
      for (plUInt32 k = 1; k < 32; ++k)
        fValue += amplitudes[k] * std::sin(2.0 * plMath::Pi<double>() * k * fF0 * t);

      source.m_Samples[uiLead + i] = static_cast<float>(0.6 * fValue / fSum);
    }

    return source;
  }

  plAudioClipSourcePcm MakeSineSource(plUInt32 uiFrames, double fFrequency, float fAmplitude)
  {
    plAudioClipSourcePcm source;
    source.m_uiSampleRate = 48000;
    source.m_uiChannels = 1;
    source.m_Samples.SetCountUninitialized(uiFrames);

    for (plUInt32 i = 0; i < uiFrames; ++i)
      source.m_Samples[i] = fAmplitude * static_cast<float>(std::sin(2.0 * plMath::Pi<double>() * fFrequency * i / 48000.0));

    return source;
  }

  plResult BuildClip(plArrayPtr<const plAudioClipSourcePcm* const> sources, const plAudioClipBuildSettings& settings, plDynamicArray<plUInt8>& out_bytes)
  {
    out_bytes.Clear();
    plMemoryStreamContainerWrapperStorage<plDynamicArray<plUInt8>> storage(&out_bytes);
    plMemoryStreamWriter writer(&storage);
    return plAudioClipBuilder::Build(sources, settings, writer);
  }

  /// \brief Builds a one-language PCM16 clip and creates it as the resource sId. Returns the header that was built.
  plAudioClipHeader CreateClip(plStringView sId, const plAudioClipSourcePcm& source, bool bSpeech, bool bGenerateLipSync)
  {
    plAudioClipBuildSettings settings;
    settings.m_eCodec = plAudioClipCodec::Pcm16;
    settings.m_eLoadMode = plAudioClipLoadMode::CompressedInMemory;
    settings.m_bSpeech = bSpeech;
    settings.m_bGenerateLipSync = bGenerateLipSync;

    const plAudioClipSourcePcm* sources[] = {&source};

    plDynamicArray<plUInt8> bytes;
    PL_TEST_RESULT(BuildClip(plArrayPtr<const plAudioClipSourcePcm* const>(sources), settings, bytes));

    plAudioClipResourceDescriptor desc;
    plRawMemoryStreamReader reader(bytes);
    PL_TEST_RESULT(desc.m_Header.Read(reader));

    const plAudioClipLanguageEntry& language = desc.m_Header.m_Languages[0];
    reader.SkipBytes(static_cast<plUInt64>(language.m_uiPrimingBytes) + language.m_uiLoopPrimingBytes);
    desc.m_Payload.SetCountUninitialized(static_cast<plUInt32>(language.m_uiPayloadBytes));
    PL_TEST_INT(reader.ReadBytes(desc.m_Payload.GetData(), language.m_uiPayloadBytes), language.m_uiPayloadBytes);

    plAudioClipHeader header = desc.m_Header;
    plResourceManager::CreateResource<plAudioClipResource>(sId, std::move(desc));
    return header;
  }

  /// \brief An event whose instrument plays the clip sClipId once.
  plAudioEventResourceDescriptor MakeClipEvent(plStringView sClipId)
  {
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(plDynamicArray<float>());
    res.m_SampleData.Clear();
    res.m_Desc.m_SampleNames.Clear();
    res.m_Desc.m_uiMaxInstances = 0;
    res.m_Desc.m_eStealing = plAudioEventStealingMode::None;
    res.m_Desc.m_Instruments[0].m_Playlist[0].m_uiSample = plAudioEventSilenceSample;
    res.m_Desc.m_Instruments[0].m_Playlist[0].m_sClip = sClipId;
    return res;
  }

  struct SpeechQuery
  {
    plPlasmaAudioEventInstance::SpeechVoice m_Voice;
    plLipSyncTrack m_Track;
    plUInt64 m_uiTrackKey = 0;
    bool m_bSpeaking = false;

    bool Query(plPlasmaAudioEventManager& ref_manager, plAudioSystemDataID uiEntity, plAudioSpeechTap* pTap = nullptr)
    {
      m_bSpeaking = ref_manager.GetSpeech(uiEntity, pTap, m_Voice, m_Track, m_uiTrackKey);
      return m_bSpeaking;
    }
  };

  /// \brief Renders one block, updates the manager and reads what the tap has into inout_samples.
  void RenderBlockAndRead(plOfflineAudioEngine& ref_engine, plPlasmaAudioEventManager& ref_manager, plAudioSpeechTap* pTap, plDynamicArray<float>* pSamples)
  {
    ref_engine.Render(plOfflineAudioEngine::BlockFrames, nullptr);
    ref_manager.Update(plOfflineAudioEngine::GetBlockDuration(), plVec3::MakeZero());

    if (pTap != nullptr && pSamples != nullptr)
    {
      float buffer[1024];
      while (true)
      {
        const plUInt32 uiRead = pTap->Read(plArrayPtr<float>(buffer));
        for (plUInt32 i = 0; i < uiRead; ++i)
          pSamples->PushBack(buffer[i]);

        if (uiRead < PL_ARRAY_SIZE(buffer))
          break;
      }
    }
  }

  struct BudgetScope
  {
    BudgetScope(plInt32 iReal, plInt32 iVirtual) { plAudioVoiceManager::SetBudgets(iReal, iVirtual); }
    ~BudgetScope() { plAudioVoiceManager::SetBudgets(-1, -1); }
  };
} // namespace

PL_CREATE_SIMPLE_TEST(LipSync, ClipTracks)
{
  // 0.3 s of silence, 1 s of vowel, 0.2 s of silence; trimming removes the silence
  const plAudioClipSourcePcm source = MakeSpeechSource(0.3, 1.0, 0.2);
  const plAudioClipSourcePcm* sources[] = {&source, &source};

  // the German line has a timing file, in seconds of the source file
  plLipSyncTrack timing;
  timing.m_fDuration = 1.5f;
  timing.m_Keys.PushBack({0.0f, plViseme::Sil, 1.0f});
  timing.m_Keys.PushBack({0.5f, plViseme::AA, 1.0f});
  timing.m_Keys.PushBack({0.9f, plViseme::E, 0.5f});
  timing.m_Keys.PushBack({1.25f, plViseme::Sil, 1.0f});
  timing.m_Keys.PushBack({1.4f, plViseme::PP, 1.0f}); // in the trimmed tail

  plAudioClipBuildSettings settings;
  settings.m_eCodec = plAudioClipCodec::Pcm16;
  settings.m_eLoadMode = plAudioClipLoadMode::CompressedInMemory;
  settings.m_fTrimSilenceDb = -50.0f;
  settings.m_bGenerateLipSync = true;
  settings.m_Languages.PushBack("");
  settings.m_Languages.PushBack("de");
  settings.m_TimingTracks.SetCount(2);
  settings.m_TimingTracks[1] = timing;

  plDynamicArray<plUInt8> bytes;
  if (!PL_TEST_RESULT(BuildClip(plArrayPtr<const plAudioClipSourcePcm* const>(sources), settings, bytes)))
    return;

  plAudioClipHeader header;
  {
    plRawMemoryStreamReader reader(bytes);
    if (!PL_TEST_RESULT(header.Read(reader)))
      return;
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "Version 4")
  {
    PL_TEST_INT(header.m_uiVersion, 4);
    PL_TEST_BOOL(header.m_bSpeech);
    PL_TEST_INT(header.m_Languages.GetCount(), 2);
  }

  const float fTrimmed = 0.3f;
  const float fDuration = static_cast<float>(static_cast<double>(header.m_uiFrames) / header.m_uiSampleRate);

  PL_TEST_BLOCK(plTestBlock::Enabled, "Analysed track")
  {
    const plLipSyncTrack& track = header.m_Languages[0].m_LipSync;

    PL_TEST_BOOL(track.Validate().Succeeded());
    PL_TEST_BOOL(!track.IsEmpty());
    PL_TEST_FLOAT(track.m_fDuration, fDuration, 2e-3f);
    PL_TEST_BOOL(!track.m_Energy.IsEmpty());

    // the audio is all vowel after the trim: most of the track has the mouth open
    float fOpen = 0.0f;
    for (plUInt32 k = 0; k < track.m_Keys.GetCount(); ++k)
    {
      if (track.m_Keys[k].m_Viseme != plViseme::Sil && track.m_Keys[k].m_Viseme != plViseme::PP)
        fOpen += track.GetKeyEnd(k) - track.m_Keys[k].m_fTime;
    }

    plStringBuilder sMsg;
    sMsg.SetFormat("LipSync ClipTracks: analysed {} keys over {} s, {} s open", track.m_Keys.GetCount(), track.m_fDuration, fOpen);
    Report(sMsg);

    PL_TEST_BOOL(fOpen >= 0.7f * track.m_fDuration);
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "Timing file overrides analysis and survives the trim")
  {
    const plLipSyncTrack& track = header.m_Languages[1].m_LipSync;

    PL_TEST_BOOL(track.Validate().Succeeded());
    PL_TEST_FLOAT(track.m_fDuration, fDuration, 2e-3f);

    // Sil at -0.3 holds from 0; PP at 1.1 s lies past the trimmed end
    if (PL_TEST_INT(track.m_Keys.GetCount(), 4))
    {
      PL_TEST_INT(track.m_Keys[0].m_Viseme, plViseme::Sil);
      PL_TEST_FLOAT(track.m_Keys[0].m_fTime, 0.0f, 0.0f);
      PL_TEST_INT(track.m_Keys[1].m_Viseme, plViseme::AA);
      PL_TEST_FLOAT(track.m_Keys[1].m_fTime, 0.5f - fTrimmed, 2e-3f);
      PL_TEST_INT(track.m_Keys[2].m_Viseme, plViseme::E);
      PL_TEST_FLOAT(track.m_Keys[2].m_fTime, 0.9f - fTrimmed, 2e-3f);
      PL_TEST_FLOAT(track.m_Keys[2].m_fStrength, 0.5f, 0.01f);
      PL_TEST_INT(track.m_Keys[3].m_Viseme, plViseme::Sil);
      PL_TEST_FLOAT(track.m_Keys[3].m_fTime, 1.25f - fTrimmed, 2e-3f);
    }

    // the jaw energy still comes from the audio
    PL_TEST_BOOL(!track.m_Energy.IsEmpty());
    PL_TEST_BOOL(track.SampleEnergy(0.5f) > 0.2f);
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "Header round trip")
  {
    plDynamicArray<plUInt8> written;
    {
      plMemoryStreamContainerWrapperStorage<plDynamicArray<plUInt8>> storage(&written);
      plMemoryStreamWriter writer(&storage);
      header.Write(writer);
    }

    plAudioClipHeader read;
    plRawMemoryStreamReader reader(written);
    if (PL_TEST_RESULT(read.Read(reader)))
    {
      PL_TEST_INT(reader.GetReadPosition(), written.GetCount());
      PL_TEST_BOOL(read.m_bSpeech);
      PL_TEST_BOOL(read.m_Languages[0].m_LipSync == header.m_Languages[0].m_LipSync);
      PL_TEST_BOOL(read.m_Languages[1].m_LipSync == header.m_Languages[1].m_LipSync);
    }
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "Language switch")
  {
    PL_TEST_INT(header.GetSelectedLanguage(), 0);
    PL_TEST_BOOL(&header.GetLipSyncTrack() == &header.m_Languages[0].m_LipSync);

    header.SelectLanguage(header.FindLanguage("de"));
    PL_TEST_INT(header.GetSelectedLanguage(), 1);
    PL_TEST_BOOL(header.GetLipSyncTrack() == header.m_Languages[1].m_LipSync);

    // an unknown language falls back to the default one
    header.SelectLanguage(header.FindLanguage("fr"));
    PL_TEST_BOOL(header.GetLipSyncTrack() == header.m_Languages[0].m_LipSync);
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "Music and effects carry no track")
  {
    plAudioClipBuildSettings plain;
    plain.m_eCodec = plAudioClipCodec::Pcm16;
    plain.m_eLoadMode = plAudioClipLoadMode::CompressedInMemory;

    const plAudioClipSourcePcm* one[] = {&source};
    plDynamicArray<plUInt8> plainBytes;
    PL_TEST_RESULT(BuildClip(plArrayPtr<const plAudioClipSourcePcm* const>(one), plain, plainBytes));

    plAudioClipHeader plainHeader;
    plRawMemoryStreamReader reader(plainBytes);
    if (PL_TEST_RESULT(plainHeader.Read(reader)))
    {
      PL_TEST_BOOL(!plainHeader.m_bSpeech);
      PL_TEST_BOOL(plainHeader.GetLipSyncTrack().IsEmpty());
    }
  }
}

PL_CREATE_SIMPLE_TEST(LipSync, Provider)
{
  // a 1 s line with a baked track
  const plAudioClipHeader lineHeader = CreateClip("PlasmaAudioTest:LipSyncLine", MakeSpeechSource(0.0, 1.0, 0.0), false, true);
  const plAudioClipHeader secondHeader = CreateClip("PlasmaAudioTest:LipSyncLine2", MakeSpeechSource(0.0, 0.6, 0.0), true, true);
  CreateClip("PlasmaAudioTest:LipSyncMusic", MakeSineSource(48000, 440.0, 0.5f), false, false);
  CreateClip("PlasmaAudioTest:LipSyncLive", MakeSineSource(48000, 440.0, 0.5f), true, false);

  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:LipSyncLineEvent", MakeClipEvent("PlasmaAudioTest:LipSyncLine"));
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:LipSyncMusicEvent", MakeClipEvent("PlasmaAudioTest:LipSyncMusic"));
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:LipSyncLiveEvent", MakeClipEvent("PlasmaAudioTest:LipSyncLive"));

  {
    // the second line starts 300 ms after the first on another instrument of the same event
    plAudioEventResourceDescriptor res = MakeClipEvent("PlasmaAudioTest:LipSyncLine");
    plAudioEventInstrumentDesc second = res.m_Desc.m_Instruments[0];
    second.m_sName = "Second";
    second.m_Playlist[0].m_sClip = "PlasmaAudioTest:LipSyncLine2";
    second.m_StartDelay = plTime::MakeFromMilliseconds(300);
    res.m_Desc.m_Instruments.PushBack(second);
    plAudioTestUtils::CreateEventResource("PlasmaAudioTest:LipSyncTwoLines", std::move(res));
  }

  {
    // a quiet line with a long stop fade
    plAudioEventResourceDescriptor res = MakeClipEvent("PlasmaAudioTest:LipSyncLine");
    res.m_Desc.m_Instruments[0].m_fVolumeDb = -12.0f;
    res.m_Desc.m_StopFadeOut = plTime::MakeFromSeconds(0.5);
    plAudioTestUtils::CreateEventResource("PlasmaAudioTest:LipSyncQuietLine", std::move(res));
  }

  const double fBlockSeconds = plOfflineAudioEngine::GetBlockDuration().GetSeconds();

  PL_TEST_BLOCK(plTestBlock::Enabled, "Cursor within one update")
  {
    plOfflineAudioEngine engine;
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(0x51DE0001ull, true);
    plPlasmaAudioEventData eventData;

    SpeechQuery query;
    PL_TEST_BOOL(!query.Query(manager, entity.m_uiEntityId));

    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:LipSyncLineEvent", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine()));

    // the voice starts within the look-ahead
    plUInt32 uiBlock = 0;
    while (uiBlock < 10 && !query.Query(manager, entity.m_uiEntityId))
    {
      RenderBlockAndRead(engine, manager, nullptr, nullptr);
      ++uiBlock;
    }

    if (!PL_TEST_BOOL(query.m_bSpeaking))
      return;

    PL_TEST_BOOL(query.m_Track == lineHeader.GetLipSyncTrack());
    PL_TEST_FLOAT(query.m_Voice.m_fPitch, 1.0f, 1e-4f);
    PL_TEST_FLOAT(query.m_Voice.m_fGain, 1.0f, 1e-4f);
    PL_TEST_BOOL(query.m_Voice.m_pClip == nullptr); // only valid under the manager's lock

    const double fStart = query.m_Voice.m_fClipTime;
    const plUInt64 uiKey = query.m_uiTrackKey;
    PL_TEST_BOOL(fStart >= 0.0 && fStart <= fBlockSeconds + 1e-6);

    // every update moves the cursor by the block that was rendered
    double fLast = fStart;
    double fWorst = 0.0;
    for (plUInt32 i = 0; i < 40; ++i)
    {
      RenderBlockAndRead(engine, manager, nullptr, nullptr);
      if (!PL_TEST_BOOL(query.Query(manager, entity.m_uiEntityId)))
        break;

      fWorst = plMath::Max(fWorst, plMath::Abs(query.m_Voice.m_fClipTime - fLast - fBlockSeconds));
      fLast = query.m_Voice.m_fClipTime;
      PL_TEST_INT(query.m_uiTrackKey, uiKey);
    }

    plStringBuilder sMsg;
    sMsg.SetFormat("LipSync Provider: first cursor {} s, worst step error {} s", fStart, fWorst);
    Report(sMsg);

    PL_TEST_BOOL(fWorst <= 1e-6);

    // the line ends: nothing is reported, also while the voice pads its last block
    for (plUInt32 i = 0; i < 70 && query.Query(manager, entity.m_uiEntityId); ++i)
      RenderBlockAndRead(engine, manager, nullptr, nullptr);

    PL_TEST_BOOL(!query.m_bSpeaking);
    PL_TEST_BOOL(fLast < 1.0);
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "Newest line wins")
  {
    plOfflineAudioEngine engine;
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(0x51DE0002ull, true);
    plPlasmaAudioEventData eventData;

    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:LipSyncTwoLines", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine()));

    SpeechQuery query;
    for (plUInt32 i = 0; i < 10; ++i)
      RenderBlockAndRead(engine, manager, nullptr, nullptr);

    if (!PL_TEST_BOOL(query.Query(manager, entity.m_uiEntityId)))
      return;

    const plUInt64 uiFirstKey = query.m_uiTrackKey;
    PL_TEST_BOOL(query.m_Track == lineHeader.GetLipSyncTrack());

    // 400 ms in, the second line has started
    for (plUInt32 i = 0; i < 30; ++i)
      RenderBlockAndRead(engine, manager, nullptr, nullptr);

    if (!PL_TEST_BOOL(query.Query(manager, entity.m_uiEntityId)))
      return;

    PL_TEST_BOOL(query.m_uiTrackKey != uiFirstKey);
    PL_TEST_BOOL(query.m_Track == secondHeader.GetLipSyncTrack());
    PL_TEST_BOOL(query.m_Voice.m_fClipTime < 0.2);
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "Virtual voices keep speaking")
  {
    plOfflineAudioEngine engine;
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(0x51DE0003ull, true);
    plPlasmaAudioEventData eventData;

    BudgetScope budgets(64, 512);
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:LipSyncLineEvent", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine()));

    for (plUInt32 i = 0; i < 10; ++i)
      RenderBlockAndRead(engine, manager, nullptr, nullptr);

    SpeechQuery query;
    if (!PL_TEST_BOOL(query.Query(manager, entity.m_uiEntityId)))
      return;

    const plUInt64 uiKey = query.m_uiTrackKey;
    double fLast = query.m_Voice.m_fClipTime;

    // no real voice: the line goes virtual and its cursor keeps running
    plAudioVoiceManager::SetBudgets(0, 512);
    RenderBlockAndRead(engine, manager, nullptr, nullptr);

    plUInt32 uiReal = 0;
    plUInt32 uiVirtual = 0;
    manager.GetEventVoiceCounts(&eventData, uiReal, uiVirtual);
    PL_TEST_INT(uiVirtual, 1);

    for (plUInt32 i = 0; i < 20; ++i)
    {
      RenderBlockAndRead(engine, manager, nullptr, nullptr);
      if (!PL_TEST_BOOL(query.Query(manager, entity.m_uiEntityId)))
        break;

      PL_TEST_INT(query.m_uiTrackKey, uiKey);
      PL_TEST_BOOL(query.m_Voice.m_fClipTime > fLast);
      fLast = query.m_Voice.m_fClipTime;
    }

    PL_TEST_FLOAT(static_cast<float>(fLast), static_cast<float>(31 * fBlockSeconds), 0.04f);
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "A line that starts virtual speaks")
  {
    plOfflineAudioEngine engine;
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(0x51DE0005ull, true);
    plPlasmaAudioEventData eventData;

    // no real voice from the start
    BudgetScope budgets(0, 512);
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:LipSyncLineEvent", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine()));

    for (plUInt32 i = 0; i < 10; ++i)
      RenderBlockAndRead(engine, manager, nullptr, nullptr);

    plUInt32 uiReal = 0;
    plUInt32 uiVirtual = 0;
    manager.GetEventVoiceCounts(&eventData, uiReal, uiVirtual);
    PL_TEST_INT(uiVirtual, 1);

    SpeechQuery query;
    if (PL_TEST_BOOL(query.Query(manager, entity.m_uiEntityId)))
      PL_TEST_BOOL(query.m_Voice.m_fClipTime > 0.0);
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "Gain follows the line's volume and its stop fade")
  {
    plOfflineAudioEngine engine;
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(0x51DE0006ull, true);
    plPlasmaAudioEventData eventData;

    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:LipSyncQuietLine", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine()));

    for (plUInt32 i = 0; i < 10; ++i)
      RenderBlockAndRead(engine, manager, nullptr, nullptr);

    SpeechQuery query;
    if (!PL_TEST_BOOL(query.Query(manager, entity.m_uiEntityId)))
      return;

    const float fQuiet = std::pow(10.0f, -12.0f / 20.0f);
    PL_TEST_FLOAT(query.m_Voice.m_fGain, fQuiet, 0.01f);

    // stopping fades the gain over the 0.5 s, not at once
    PL_TEST_RESULT(manager.StopEvent(&eventData, false));
    RenderBlockAndRead(engine, manager, nullptr, nullptr);
    if (PL_TEST_BOOL(query.Query(manager, entity.m_uiEntityId)))
    {
      PL_TEST_BOOL(query.m_Voice.m_fGain > 0.8f * fQuiet);
      PL_TEST_BOOL(query.m_Voice.m_fGain < fQuiet);
    }

    const plUInt32 uiHalfFade = static_cast<plUInt32>(0.25 / fBlockSeconds);
    for (plUInt32 i = 0; i < uiHalfFade; ++i)
      RenderBlockAndRead(engine, manager, nullptr, nullptr);

    if (PL_TEST_BOOL(query.Query(manager, entity.m_uiEntityId)))
      PL_TEST_FLOAT(query.m_Voice.m_fGain, 0.5f * fQuiet, 0.1f * fQuiet);

    for (plUInt32 i = 0; i < uiHalfFade + 10; ++i)
      RenderBlockAndRead(engine, manager, nullptr, nullptr);

    PL_TEST_BOOL(!query.Query(manager, entity.m_uiEntityId));
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "Music and effects are never reported")
  {
    plOfflineAudioEngine engine;
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(0x51DE0004ull, true);
    plPlasmaAudioEventData musicData;
    plPlasmaAudioEventData embeddedData;

    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:LipSyncMusicEvent", &entity, &musicData, engine.GetBusGraph(), engine.GetEngine()));

    plAudioTestUtils::CreateEventResource("PlasmaAudioTest:LipSyncEmbedded", plAudioTestUtils::MakeSingleInstrumentEvent(plAudioTestUtils::MakeCosineCycle(48000, 440, 0.5f)));
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:LipSyncEmbedded", &entity, &embeddedData, engine.GetBusGraph(), engine.GetEngine()));

    plAudioSpeechTap tap;
    plDynamicArray<float> samples;
    SpeechQuery query;
    for (plUInt32 i = 0; i < 20; ++i)
    {
      RenderBlockAndRead(engine, manager, &tap, &samples);
      PL_TEST_BOOL(!query.Query(manager, entity.m_uiEntityId, &tap));
    }

    PL_TEST_BOOL(manager.IsEventPlaying(&musicData));
    PL_TEST_INT(samples.GetCount(), 0);
  }
}

PL_CREATE_SIMPLE_TEST(LipSync, LiveTap)
{
  // a speech clip without a track: a 1 kHz tone, so the tap's rate and level can be measured
  CreateClip("PlasmaAudioTest:LipSyncTapLine", MakeSineSource(3 * 48000, 1000.0, 0.5f), true, false);
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:LipSyncTapEvent", MakeClipEvent("PlasmaAudioTest:LipSyncTapLine"));

  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  plPlasmaAudioEventManager manager;
  plPlasmaAudioEntityData entity(0x51DE0005ull, true);
  plPlasmaAudioEventData eventData;
  plAudioSpeechTap tap;
  SpeechQuery query;

  PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:LipSyncTapEvent", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine()));

  plUInt32 uiBlock = 0;
  while (uiBlock < 10 && !query.Query(manager, entity.m_uiEntityId, &tap))
  {
    RenderBlockAndRead(engine, manager, &tap, nullptr);
    ++uiBlock;
  }

  if (!PL_TEST_BOOL(query.m_bSpeaking))
    return;

  PL_TEST_BOOL(query.m_Track.IsEmpty());

  PL_TEST_BLOCK(plTestBlock::Enabled, "16 kHz mono")
  {
    // half a second, read after every update
    plDynamicArray<float> samples;
    constexpr plUInt32 uiBlocks = 50;
    for (plUInt32 i = 0; i < uiBlocks; ++i)
    {
      RenderBlockAndRead(engine, manager, &tap, &samples);
      query.Query(manager, entity.m_uiEntityId, &tap);
    }

    const plUInt32 uiExpected = uiBlocks * plOfflineAudioEngine::BlockFrames * plAudioSpeechTap::SampleRate / plOfflineAudioEngine::SampleRate;

    // skip the resampler's start
    double fSquares = 0.0;
    plUInt32 uiCrossings = 0;
    const plUInt32 uiFrom = 64;
    for (plUInt32 i = uiFrom; i < samples.GetCount(); ++i)
    {
      fSquares += samples[i] * samples[i];
      if (i > uiFrom && (samples[i - 1] < 0.0f) != (samples[i] < 0.0f))
        ++uiCrossings;
    }

    const plUInt32 uiMeasured = samples.GetCount() > uiFrom ? samples.GetCount() - uiFrom : 0;
    const double fRms = uiMeasured > 0 ? plMath::Sqrt(fSquares / uiMeasured) : 0.0;
    const double fFrequency = uiMeasured > 0 ? 0.5 * uiCrossings * plAudioSpeechTap::SampleRate / uiMeasured : 0.0;

    plStringBuilder sMsg;
    sMsg.SetFormat("LipSync LiveTap: {} samples (expected {}), rms {}, {} Hz, {} dropped", samples.GetCount(), uiExpected, fRms, fFrequency, tap.GetDroppedSamples());
    Report(sMsg);

    PL_TEST_BOOL(samples.GetCount() + 512 >= uiExpected && samples.GetCount() <= uiExpected + 256);
    PL_TEST_FLOAT(static_cast<float>(fRms), 0.5f / plMath::Sqrt(2.0f), 0.03f);
    PL_TEST_FLOAT(static_cast<float>(fFrequency), 1000.0f, 20.0f);
    PL_TEST_INT(tap.GetDroppedSamples(), 0);
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "A full ring drops instead of blocking")
  {
    // one second without reading: the device thread keeps rendering and the ring holds at most half a second
    for (plUInt32 i = 0; i < 100; ++i)
      RenderBlockAndRead(engine, manager, nullptr, nullptr);

    PL_TEST_BOOL(tap.GetDroppedSamples() > 0);

    plDynamicArray<float> samples;
    RenderBlockAndRead(engine, manager, &tap, &samples);
    PL_TEST_BOOL(samples.GetCount() <= plAudioSpeechTap::RingSamples);
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "Unbound tap stays silent")
  {
    manager.RemoveSpeechTap(&tap);

    plDynamicArray<float> samples;
    RenderBlockAndRead(engine, manager, &tap, &samples);
    samples.Clear();

    for (plUInt32 i = 0; i < 10; ++i)
      RenderBlockAndRead(engine, manager, &tap, &samples);

    PL_TEST_INT(samples.GetCount(), 0);
    PL_TEST_BOOL(query.Query(manager, entity.m_uiEntityId)); // the line still plays
  }
}
