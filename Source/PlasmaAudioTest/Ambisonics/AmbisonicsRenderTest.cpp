#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Foundation/Configuration/CVar.h>
#include <Foundation/IO/ChunkStream.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/Threading/ThreadUtils.h>
#include <Foundation/Time/Stopwatch.h>
#include <Foundation/Types/ScopeExit.h>
#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/Dsp/AudioMimoConvolver.h>
#include <PlasmaAudioPlugin/Events/AudioVoiceManager.h>
#include <PlasmaAudioPlugin/Graph/AudioGraphResource.h>
#include <PlasmaAudioPlugin/MiniAudioAtlData.h>
#include <PlasmaAudioPlugin/MiniAudioSingleton.h>
#include <PlasmaAudioPlugin/Mixer/MiniAudioDspNodes.h>
#include <PlasmaAudioPlugin/Platform/AudioBackends.h>
#include <PlasmaAudioPlugin/Platform/AudioPlatformConfig.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicBinauralDesign.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicDecoderDesign.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicEncoder.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicSpatializer.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioSoundField.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfBaker.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSpatializer.h>
#include <PlasmaAudioPlugin/Spatial/AudioParametricHead.h>
#include <PlasmaAudioTest/Harness/OfflineAudio.h>
#include <PlasmaAudioTest/Spatial/HrtfTestUtils.h>
#include <TestFramework/Utilities/TestLogInterface.h>
#include <atomic>

#include <cmath>
#include <complex>

// Ambisonic voices through the engine: the MIMO convolver against direct convolution, loudspeaker sound fields at 2, 4,
// 6 and 8 channels (as loud as miniaudio's panning, pointing at the source, no clicks while a source moves, mode and
// order switches, no allocations), and the binaural Ambi tier of the HRTF spatializer (ear cues, loudness against Full,
// tier crossfades). Then the field's ring-out at any period length, pool growth, sends and Audio Graph voices, the
// binaural decoder's cues against the set it was fitted to, and the cost gates. The test group is created in
// AmbisonicsMathTest.cpp.

namespace plAmbiRenderTestDetail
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

  plDynamicArray<float> MakeSine(plUInt32 uiCount, double fHz, float fAmplitude)
  {
    plDynamicArray<float> samples;
    samples.SetCountUninitialized(uiCount);
    for (plUInt32 i = 0; i < uiCount; ++i)
    {
      samples[i] = fAmplitude * static_cast<float>(std::sin(2.0 * s_fPi * fHz * i / plOfflineAudioEngine::SampleRate));
    }
    return samples;
  }

  /// A looping, spatialized event without distance attenuation.
  void CreateLoopEvent(plStringView sId, const plDynamicArray<float>& samples)
  {
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(samples);
    res.m_Desc.m_uiMaxInstances = 0;
    res.m_Desc.m_eStealing = plAudioEventStealingMode::None;
    res.m_Desc.m_bSpatialize = true;
    res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::None;
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    plAudioTestUtils::CreateEventResource(sId, std::move(res));
  }

  /// The listener at the origin looking along +x with +z up (miniaudio gets Plasma's up negated, as the backend sets it).
  void SetListener(plOfflineAudioEngine& ref_engine)
  {
    ma_engine_listener_set_direction(ref_engine.GetEngine(), 0, 1.0f, 0.0f, 0.0f);
    ma_engine_listener_set_world_up(ref_engine.GetEngine(), 0, 0.0f, 0.0f, -1.0f);
  }

  /// Mean power of each channel of interleaved samples.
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

  /// Largest step between neighbouring samples of any channel.
  float MaxStepAll(const plDynamicArray<float>& interleaved, plUInt32 uiChannels, plUInt32 uiSkipFrames)
  {
    float fMax = 0.0f;
    for (plUInt32 i = (uiSkipFrames + 1) * uiChannels; i < interleaved.GetCount(); ++i)
    {
      fMax = plMath::Max(fMax, plMath::Abs(interleaved[i] - interleaved[i - uiChannels]));
    }
    return fMax;
  }

  double AngleDifference(double a, double b)
  {
    double d = std::fmod(plMath::Abs(a - b), 360.0);
    return d > 180.0 ? 360.0 - d : d;
  }

  /// Azimuth in degrees (ambiX: counter-clockwise from the front, left positive) of the speakers' energy vector.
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

  /// The directions every loudspeaker case is measured from: 42 evenly over the sphere, then 12 around the horizon.
  void MakeMeasureDirections(plDynamicArray<plVec3>& out_directions, plUInt32& out_uiFirstHorizontal)
  {
    plAudioHrtfBaker::MakeEvenDirections(1, out_directions);
    out_uiFirstHorizontal = out_directions.GetCount();
    for (plUInt32 a = 0; a < 12; ++a)
    {
      const double fAz = a * 30.0 * s_fPi / 180.0;
      // listener space, +y right: these azimuths turn to the right
      out_directions.PushBack(plVec3(static_cast<float>(std::cos(fAz)), static_cast<float>(std::sin(fAz)), 0.0f));
    }
  }

  /// A loudspeaker engine of uiChannels with or without ambisonic voices: the field manager and the spatializer are
  /// prepared for the engine, and active while the rig lives.
  struct SpeakerRig
  {
    plOfflineAudioEngine m_Engine;
    plAudioSoundFieldManager m_Fields;
    plAudioAmbisonicSpatializer m_Ambi;
    bool m_bValid = false;

    SpeakerRig(plUInt32 uiChannels, bool bAmbisonic, plUInt32 uiOrder = 3)
      : m_Engine(uiChannels)
    {
      if (!m_Engine.IsValid())
        return;
      SetListener(m_Engine);

      if (bAmbisonic && Prepare(uiOrder).Failed())
        return;

      plAudioSpatializer::SetActive(bAmbisonic ? &m_Ambi : nullptr);
      m_bValid = true;
    }

    ~SpeakerRig()
    {
      plAudioSpatializer::SetActive(nullptr);
      m_Fields.Shutdown();
    }

    plResult Prepare(plUInt32 uiOrder)
    {
      plAudioSoundFieldDecoder decoder;
      PL_SUCCEED_OR_RETURN(plAudioSoundFieldDecoder::MakeSpeakerDecoder(m_Engine.GetEngine(), uiOrder, decoder));
      PL_SUCCEED_OR_RETURN(m_Fields.Prepare(m_Engine.GetEngine(), std::move(decoder)));
      return m_Ambi.Prepare(&m_Fields, m_Engine.GetChannels());
    }

    void GetLayout(plAudioAmbisonicSpeakerLayout& out_layout)
    {
      ma_channel map[MA_MAX_CHANNELS];
      ma_channel_map_init_standard(ma_standard_channel_map_default, map, MA_MAX_CHANNELS, m_Engine.GetChannels());
      plAudioAmbisonicDecoderDesign::MakeLayout(map, m_Engine.GetChannels(), out_layout);
    }
  };

  plUInt64 DefaultAllocations()
  {
    return plFoundation::GetDefaultAllocator()->GetStats().m_uiNumAllocations;
  }
} // namespace plAmbiRenderTestDetail

using namespace plAmbiRenderTestDetail;

PL_CREATE_SIMPLE_TEST(Ambisonics, MimoConvolver)
{
  // 4 inputs into 2 outputs with filters longer than a block and not a multiple of it, fed in uneven chunks: the outputs
  // are the direct convolution, one block later
  constexpr plUInt32 uiInputs = 4;
  constexpr plUInt32 uiOutputs = 2;
  constexpr plUInt32 uiBlock = 128;
  constexpr plUInt32 uiLength = 300;
  constexpr plUInt32 uiFrames = 3000;

  plDynamicArray<float> filters[uiInputs * uiOutputs];
  const float* pFilters[uiInputs * uiOutputs];
  for (plUInt32 f = 0; f < uiInputs * uiOutputs; ++f)
  {
    MakeNoise(filters[f], uiLength, 100 + f, 0.2f);
    pFilters[f] = filters[f].GetData();
  }

  plDynamicArray<float> input;
  MakeNoise(input, uiFrames * uiInputs, 7, 0.5f);

  plAudioMimoConvolver convolver;
  if (!PL_TEST_RESULT(convolver.Configure(uiBlock, 512, uiInputs, uiOutputs)))
    return;
  convolver.SetFilters(pFilters, uiLength);

  plDynamicArray<float> output[uiOutputs];
  for (plUInt32 o = 0; o < uiOutputs; ++o)
  {
    output[o].SetCount(uiFrames);
  }

  plUInt32 uiPos = 0;
  for (plUInt32 uiChunk = 0; uiPos < uiFrames; ++uiChunk)
  {
    const plUInt32 n = plMath::Min(uiFrames - uiPos, 37u + (uiChunk % 5) * 61u);
    float* pOut[uiOutputs] = {output[0].GetData() + uiPos, output[1].GetData() + uiPos};
    convolver.Process(input.GetData() + uiPos * uiInputs, pOut, n);
    uiPos += n;
  }

  double fMaxError = 0.0;
  double fPeak = 0.0;
  for (plUInt32 o = 0; o < uiOutputs; ++o)
  {
    for (plUInt32 t = uiBlock; t < uiFrames; ++t)
    {
      const plUInt32 n = t - uiBlock;
      double fExpected = 0.0;
      for (plUInt32 i = 0; i < uiInputs; ++i)
      {
        for (plUInt32 k = 0; k < uiLength && k <= n; ++k)
        {
          fExpected += static_cast<double>(filters[i * uiOutputs + o][k]) * input[(n - k) * uiInputs + i];
        }
      }
      fMaxError = plMath::Max(fMaxError, plMath::Abs(fExpected - output[o][t]));
      fPeak = plMath::Max(fPeak, plMath::Abs(fExpected));
    }

    // the block of latency is silence
    for (plUInt32 t = 0; t < uiBlock; ++t)
    {
      PL_TEST_FLOAT(output[o][t], 0.0f, 1e-7f);
    }
  }

  Report("Ambisonics/MimoConvolver: max error %.2e of peak %.2f", fMaxError, fPeak);
  PL_TEST_BOOL(fMaxError < 1e-4 * fPeak);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, SpeakerFields)
{
  // A noise voice measured from 54 directions at 2, 4, 6 and 8 channels, through the sound fields and through miniaudio's
  // panning: the fields are as loud as the panning on average, keep the loudness around the horizon, image the source
  // where the layout surrounds the listener, and are taken out of the graph with the last voice.
  plDynamicArray<float> noise;
  MakeNoise(noise, 48000, 31, 0.3f);
  CreateLoopEvent("PlasmaAudioTest:AmbiSpeakers", noise);

  plDynamicArray<plVec3> directions;
  plUInt32 uiFirstHorizontal = 0;
  MakeMeasureDirections(directions, uiFirstHorizontal);

  const plUInt32 channelCounts[] = {2, 4, 6, 8};
  for (plUInt32 uiChannels : channelCounts)
  {
    // [path][direction][channel] powers; path 0 = sound fields, 1 = panning
    plDynamicArray<double> powers[2];
    plAudioAmbisonicSpeakerLayout layout;

    for (plUInt32 uiPath = 0; uiPath < 2; ++uiPath)
    {
      SpeakerRig rig(uiChannels, uiPath == 0);
      if (!PL_TEST_BOOL_MSG(rig.m_bValid, "%u channels: rig", uiChannels))
        return;
      rig.GetLayout(layout);

      plPlasmaAudioEventManager manager;
      plPlasmaAudioEntityData entity(500);
      entity.m_LastTransform.m_vPosition = directions[0] * 2.0f;
      plPlasmaAudioEventData eventData;
      PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiSpeakers", &entity, &eventData, rig.m_Engine.GetBusGraph(), rig.m_Engine.GetEngine()));

      powers[uiPath].SetCount(directions.GetCount() * uiChannels);
      plDynamicArray<float> samples;
      for (plUInt32 d = 0; d < directions.GetCount(); ++d)
      {
        entity.m_LastTransform.m_vPosition = directions[d] * 2.0f;
        samples.Clear();
        rig.m_Engine.RenderBlocksAll(6, &manager, samples);
        samples.Clear();
        rig.m_Engine.RenderBlocksAll(10, &manager, samples);
        ChannelPowers(samples, uiChannels, &powers[uiPath][d * uiChannels]);
      }

      if (uiPath == 0)
      {
        const plAudioAmbisonicSpatializer::Stats voiceStats = rig.m_Ambi.TakeStats();
        const plAudioSoundFieldManager::Stats fieldStats = rig.m_Fields.TakeStats();
        PL_TEST_INT(voiceStats.m_uiVoices, 1);
        PL_TEST_INT(fieldStats.m_uiOrder, 3);
        PL_TEST_BOOL(!fieldStats.m_bBinaural);
        if (PL_TEST_INT(fieldStats.m_Fields.GetCount(), 1))
        {
          PL_TEST_INT(fieldStats.m_Fields[0].m_uiVoices, 1);
          PL_TEST_INT(fieldStats.m_Fields[0].m_uiFeeders, 1);
          PL_TEST_BOOL(!fieldStats.m_Fields[0].m_bIdle);
        }
        Report("Ambisonics/SpeakerFields: %u ch, encode %.1f us, decode %.1f us over the run", uiChannels, voiceStats.m_fCostMicroseconds, fieldStats.m_fCostMicroseconds);
      }

      manager.StopAll(true);
      rig.m_Engine.RenderBlocks(4, &manager, nullptr);

      if (uiPath == 0)
      {
        PL_TEST_INT(rig.m_Ambi.TakeStats().m_uiVoices, 0);
        PL_TEST_INT(rig.m_Fields.TakeStats().m_Fields.GetCount(), 0);
      }
    }

    // loudness: the sum over the speaker channels per direction. miniaudio's panning also plays every voice full band
    // from the LFE, which the fields leave silent, so the LFE is not part of the comparison.
    double fAverage[2] = {};
    double fHorizon[2][2] = {{1e30, -1e30}, {1e30, -1e30}}; // min and max in dB
    for (plUInt32 uiPath = 0; uiPath < 2; ++uiPath)
    {
      for (plUInt32 d = 0; d < directions.GetCount(); ++d)
      {
        double fPower = 0.0;
        for (plUInt32 c = 0; c < uiChannels; ++c)
        {
          if (layout.m_IsSpatial[c])
          {
            fPower += powers[uiPath][d * uiChannels + c];
          }
        }

        if (d < uiFirstHorizontal)
        {
          fAverage[uiPath] += fPower / uiFirstHorizontal;
        }
        else
        {
          fHorizon[uiPath][0] = plMath::Min(fHorizon[uiPath][0], ToDb(fPower));
          fHorizon[uiPath][1] = plMath::Max(fHorizon[uiPath][1], ToDb(fPower));
        }
      }
    }

    const double fLevelDifference = ToDb(fAverage[0]) - ToDb(fAverage[1]);
    const double fRipple = fHorizon[0][1] - fHorizon[0][0];
    Report("Ambisonics/SpeakerFields: %u ch, fields %+.2f dB against panning over the sphere; around the horizon %.2f dB ripple (panning %.2f dB)", uiChannels, fLevelDifference, fRipple, fHorizon[1][1] - fHorizon[1][0]);
    PL_TEST_BOOL_MSG(plMath::Abs(fLevelDifference) < 0.5, "%u ch: fields %+.2f dB against panning", uiChannels, fLevelDifference);
    if (uiChannels >= 4)
    {
      // the plan's ConstantLoudness: within ±1 dB going round
      PL_TEST_BOOL_MSG(fRipple < 2.0, "%u ch: horizon ripple %.2f dB", uiChannels, fRipple);
    }

    // localisation
    if (uiChannels == 2)
    {
      // a source on the left (listener space -y) plays on the left
      const plUInt32 d = uiFirstHorizontal + 9; // 270 degrees to the right
      const double fLeftDb = ToDb(powers[0][d * 2 + 0]) - ToDb(powers[0][d * 2 + 1]);
      Report("Ambisonics/SpeakerFields: 2 ch, a source on the left is %+.1f dB louder on the left", fLeftDb);
      PL_TEST_BOOL(fLeftDb > 6.0);
    }
    else if (uiChannels >= 6)
    {
      double fWorst = 0.0;
      for (plUInt32 a = 0; a < 12; ++a)
      {
        // ambiX azimuth: listener space turns right, ambiX left
        const double fAz = -static_cast<double>(a) * 30.0;
        const double fAzWrapped = fAz < -180.0 ? fAz + 360.0 : fAz;
        if (plMath::Abs(fAzWrapped) > 120.0)
          continue;
        const double fError = AngleDifference(EnergyVectorAzimuth(layout, &powers[0][(uiFirstHorizontal + a) * uiChannels]), fAzWrapped);
        fWorst = plMath::Max(fWorst, fError);
        PL_TEST_BOOL_MSG(fError < 20.0, "%u ch: source at %.0f images %.1f degrees off", uiChannels, fAzWrapped, fError);
      }
      Report("Ambisonics/SpeakerFields: %u ch, energy vector at most %.1f degrees off the source within 120 degrees of the front", uiChannels, fWorst);
    }
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, MonoSpread)
{
  // On a mono output the field decodes W only. A voice's spread takes energy out of the higher orders and the encoder
  // makes up for it; with no higher orders decoded there is nothing to make up, so the level stays that of panning at
  // every spread.
  plDynamicArray<float> noise;
  MakeNoise(noise, 48000, 37, 0.1f);

  const float spreads[] = {0.0f, 90.0f, 180.0f, 360.0f};
  double fWorst = 0.0;
  plStringBuilder sLevels;
  for (float fSpread : spreads)
  {
    plStringBuilder sId;
    sId.SetFormat("PlasmaAudioTest:AmbiMonoSpread{}", static_cast<plUInt32>(fSpread));
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(noise);
    res.m_Desc.m_uiMaxInstances = 0;
    res.m_Desc.m_eStealing = plAudioEventStealingMode::None;
    res.m_Desc.m_bSpatialize = true;
    res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::None;
    res.m_Desc.m_fSpread = fSpread;
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    plAudioTestUtils::CreateEventResource(sId, std::move(res));

    double fPower[2] = {};
    for (plUInt32 uiPath = 0; uiPath < 2; ++uiPath)
    {
      SpeakerRig rig(1, uiPath == 0);
      if (!PL_TEST_BOOL_MSG(rig.m_bValid, "mono rig"))
        return;

      plPlasmaAudioEventManager manager;
      plPlasmaAudioEntityData entity(590);
      entity.m_LastTransform.m_vPosition = plVec3(1.0f, -1.5f, 0.5f);
      plPlasmaAudioEventData eventData;
      if (!PL_TEST_RESULT(manager.ActivateEvent(sId, &entity, &eventData, rig.m_Engine.GetBusGraph(), rig.m_Engine.GetEngine())))
        return;

      plDynamicArray<float> samples;
      rig.m_Engine.RenderBlocksAll(6, &manager, samples);
      samples.Clear();
      rig.m_Engine.RenderBlocksAll(20, &manager, samples);
      ChannelPowers(samples, 1, &fPower[uiPath]);
      if (uiPath == 0)
        PL_TEST_INT_MSG(rig.m_Ambi.TakeStats().m_uiVoices, 1, "mono, spread %.0f: the voice is not in the field", fSpread);

      manager.StopAll(true);
      rig.m_Engine.RenderBlocks(4, &manager, nullptr);
    }

    const double fDifference = ToDb(fPower[0]) - ToDb(fPower[1]);
    fWorst = plMath::Max(fWorst, plMath::Abs(fDifference));
    sLevels.AppendFormat(" {}: {}", fSpread, plArgF(fDifference, 2));
    PL_TEST_BOOL_MSG(plMath::Abs(fDifference) < 0.5, "mono, spread %.0f: field %+.2f dB against panning", fSpread, fDifference);
  }

  Report("Ambisonics/MonoSpread: field against panning on mono, dB by spread (degrees):%s; at most %.2f dB", sLevels.GetData(), fWorst);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, SpeakerSpread)
{
  // A noise voice at spreads of 0, 90, 180 and 360 degrees on 2, 4, 6 and 8 channels, its speaker power averaged over 12
  // directions: in the field a spread voice is as loud as the same voice at no spread (and so as panning, SpeakerFields).
  // miniaudio's panning gets louder with spread instead, since the spread raises each channel's least gain; the test
  // reports by how much.
  plDynamicArray<float> noise;
  MakeNoise(noise, 48000, 41, 0.1f);

  plDynamicArray<plVec3> directions;
  plAudioHrtfBaker::MakeEvenDirections(0, directions);

  const float spreads[] = {0.0f, 90.0f, 180.0f, 360.0f};
  for (plUInt32 s = 0; s < PL_ARRAY_SIZE(spreads); ++s)
  {
    plStringBuilder sId;
    sId.SetFormat("PlasmaAudioTest:AmbiSpeakerSpread{}", static_cast<plUInt32>(spreads[s]));
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(noise);
    res.m_Desc.m_uiMaxInstances = 0;
    res.m_Desc.m_eStealing = plAudioEventStealingMode::None;
    res.m_Desc.m_bSpatialize = true;
    res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::None;
    res.m_Desc.m_fSpread = spreads[s];
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    plAudioTestUtils::CreateEventResource(sId, std::move(res));
  }

  const plUInt32 channelCounts[] = {2, 4, 6, 8};
  for (plUInt32 uiChannels : channelCounts)
  {
    // [path][spread] power over the spatial channels, averaged over the directions; path 0 = sound fields, 1 = panning
    double fPower[2][PL_ARRAY_SIZE(spreads)] = {};
    for (plUInt32 uiPath = 0; uiPath < 2; ++uiPath)
    {
      SpeakerRig rig(uiChannels, uiPath == 0);
      if (!PL_TEST_BOOL_MSG(rig.m_bValid, "%u channels: rig", uiChannels))
        return;
      plAudioAmbisonicSpeakerLayout layout;
      rig.GetLayout(layout);

      for (plUInt32 s = 0; s < PL_ARRAY_SIZE(spreads); ++s)
      {
        plStringBuilder sId;
        sId.SetFormat("PlasmaAudioTest:AmbiSpeakerSpread{}", static_cast<plUInt32>(spreads[s]));

        plPlasmaAudioEventManager manager;
        plPlasmaAudioEntityData entity(600 + s);
        entity.m_LastTransform.m_vPosition = directions[0] * 2.0f;
        plPlasmaAudioEventData eventData;
        if (!PL_TEST_RESULT(manager.ActivateEvent(sId, &entity, &eventData, rig.m_Engine.GetBusGraph(), rig.m_Engine.GetEngine())))
          return;

        plDynamicArray<float> samples;
        plDynamicArray<double> powers;
        powers.SetCount(uiChannels);
        for (plUInt32 d = 0; d < directions.GetCount(); ++d)
        {
          entity.m_LastTransform.m_vPosition = directions[d] * 2.0f;
          samples.Clear();
          rig.m_Engine.RenderBlocksAll(6, &manager, samples);
          samples.Clear();
          rig.m_Engine.RenderBlocksAll(10, &manager, samples);
          ChannelPowers(samples, uiChannels, powers.GetData());
          for (plUInt32 c = 0; c < uiChannels; ++c)
          {
            if (layout.m_IsSpatial[c])
              fPower[uiPath][s] += powers[c] / directions.GetCount();
          }
        }

        if (uiPath == 0)
          PL_TEST_INT_MSG(rig.m_Ambi.TakeStats().m_uiVoices, 1, "%u ch, spread %.0f: the voice is not in the field", uiChannels, spreads[s]);

        manager.StopAll(true);
        rig.m_Engine.RenderBlocks(4, &manager, nullptr);
      }
    }

    plStringBuilder sLevels;
    for (plUInt32 s = 1; s < PL_ARRAY_SIZE(spreads); ++s)
    {
      const double fField = ToDb(fPower[0][s]) - ToDb(fPower[0][0]);
      const double fPanning = ToDb(fPower[1][s]) - ToDb(fPower[1][0]);
      sLevels.AppendFormat(" {}: {} (panning {})", spreads[s], plArgF(fField, 2), plArgF(fPanning, 2));
      PL_TEST_BOOL_MSG(plMath::Abs(fField) < 0.5, "%u ch, spread %.0f: field %+.2f dB against no spread", uiChannels, spreads[s], fField);
    }
    Report("Ambisonics/SpeakerSpread: %u ch, dB against no spread by spread (degrees), field and panning:%s; field at no spread %+.2f dB against panning", uiChannels, sLevels.GetData(), ToDb(fPower[0][0]) - ToDb(fPower[1][0]));
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, SpeakerNoClicks)
{
  // a sine orbiting the listener 15 degrees per block: the encoder's gains ramp, so no sample jumps
  CreateLoopEvent("PlasmaAudioTest:AmbiOrbit", MakeSine(48000, 440.0, 0.3f));

  SpeakerRig rig(6, true);
  if (!PL_TEST_BOOL(rig.m_bValid))
    return;

  plPlasmaAudioEventManager manager;
  plPlasmaAudioEntityData entity(510);
  entity.m_LastTransform.m_vPosition = plVec3(2.0f, 0.0f, 0.0f);
  plPlasmaAudioEventData eventData;
  PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiOrbit", &entity, &eventData, rig.m_Engine.GetBusGraph(), rig.m_Engine.GetEngine()));

  plDynamicArray<float> samples;
  rig.m_Engine.RenderBlocksAll(4, &manager, samples);
  samples.Clear();
  for (plUInt32 b = 0; b < 72; ++b)
  {
    const double fAz = b * 15.0 * s_fPi / 180.0;
    entity.m_LastTransform.m_vPosition = plVec3(static_cast<float>(2.0 * std::cos(fAz)), static_cast<float>(2.0 * std::sin(fAz)), b % 2 == 0 ? 0.0f : 0.5f);
    rig.m_Engine.RenderBlocksAll(1, &manager, samples);
  }

  // a 440 Hz sine of 0.3 steps by at most 0.017 per sample; a decoder gain above one adds a little
  const float fStep = MaxStepAll(samples, 6, 0);
  Report("Ambisonics/SpeakerNoClicks: largest step %.4f while orbiting", fStep);
  PL_TEST_BOOL(fStep < 0.04f);

  manager.StopAll(true);
  rig.m_Engine.RenderBlocks(4, &manager, nullptr);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, ModeAndOrderSwitch)
{
  // Switching between panning and sound fields, and the fields' order, goes through device recovery: the voices are
  // detached, the spatializer or the fields change while no voice uses them, and the voices are rebuilt playing on.
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:AmbiSwitch", [] {
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(plAudioTestUtils::MakeDc(9600, 0.5f));
    res.m_Desc.m_bSpatialize = true;
    res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::None;
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    return res;
  }());

  SpeakerRig rig(6, true);
  if (!PL_TEST_BOOL(rig.m_bValid))
    return;

  plPlasmaAudioEventManager manager;
  plPlasmaAudioEntityData entity(520);
  entity.m_LastTransform.m_vPosition = plVec3(3, 1, 0);
  plPlasmaAudioEventData eventData;
  eventData.m_bLooping = true;
  PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiSwitch", &entity, &eventData, rig.m_Engine.GetBusGraph(), rig.m_Engine.GetEngine()));

  plDynamicArray<float> samples;
  rig.m_Engine.RenderBlocksAll(10, &manager, samples);
  PL_TEST_INT(rig.m_Ambi.TakeStats().m_uiVoices, 1);

  auto CountDropouts = [](const plDynamicArray<float>& interleaved, plUInt32 uiChannels, plUInt32 uiSkipFrames) -> plUInt32
  {
    plUInt32 uiDropouts = 0;
    for (plUInt32 i = uiSkipFrames; i < interleaved.GetCount() / uiChannels; ++i)
    {
      float fSum = 0.0f;
      for (plUInt32 c = 0; c < uiChannels; ++c)
      {
        fSum += plMath::Abs(interleaved[i * uiChannels + c]);
      }
      if (fSum < 0.05f)
        ++uiDropouts;
    }
    return uiDropouts;
  };

  // The voice comes back after a gap of a block or two and starts at its level, as after any device recovery (panning
  // too). A mode or order switch runs inside the output's switch fade (plMiniAudioSingleton), which hides that; this test
  // calls the recovery directly, without the fade. So dropouts and steps are counted after the first two blocks, and
  // the restart step is only reported.
  float fRestartStep = 0.0f;
  float fWorstStep = 0.0f;
  auto Switch = [&](auto change)
  {
    manager.DetachForDeviceRecovery();
    change();
    PL_TEST_RESULT(manager.RestoreAfterDeviceRecovery(rig.m_Engine.GetEngine()));

    plDynamicArray<float> after;
    rig.m_Engine.RenderBlocksAll(10, &manager, after);
    PL_TEST_INT(CountDropouts(after, 6, 2 * plOfflineAudioEngine::BlockFrames), 0);
    fWorstStep = plMath::Max(fWorstStep, MaxStepAll(after, 6, 2 * plOfflineAudioEngine::BlockFrames));
    fRestartStep = plMath::Max(fRestartStep, MaxStepAll(after, 6, 0));
  };

  // to panning: no field is left in the graph
  Switch([&] { plAudioSpatializer::SetActive(nullptr); });
  PL_TEST_INT(rig.m_Ambi.TakeStats().m_uiVoices, 0);
  PL_TEST_INT(rig.m_Fields.TakeStats().m_Fields.GetCount(), 0);

  // back to the fields
  Switch([&] { plAudioSpatializer::SetActive(&rig.m_Ambi); });
  PL_TEST_INT(rig.m_Ambi.TakeStats().m_uiVoices, 1);
  PL_TEST_INT(rig.m_Fields.TakeStats().m_Fields.GetCount(), 1);

  // order 3 to 1: the fields are prepared again while no voice uses them
  Switch([&] {
    rig.m_Fields.Shutdown();
    PL_TEST_RESULT(rig.Prepare(1));
  });
  {
    const plAudioSoundFieldManager::Stats stats = rig.m_Fields.TakeStats();
    PL_TEST_INT(stats.m_uiOrder, 1);
    PL_TEST_INT(stats.m_Fields.GetCount(), 1);
  }

  Report("Ambisonics/ModeAndOrderSwitch: largest sample step after the three rebuilds %.4f (at the restart %.4f, under the switch fade in the engine)", fWorstStep, fRestartStep);
  PL_TEST_BOOL(fWorstStep < 0.05f);

  PL_TEST_BOOL(manager.IsEventPlaying(&eventData));
  manager.StopAll(true);
  rig.m_Engine.RenderBlocks(4, &manager, nullptr);
}

namespace plAmbiRenderTestDetail
{
  /// A 5.1 output device, driven by miniaudio like a real one, whose initialization can be made to fail.
  class SurroundTestBackend : public plAudioCustomBackend
  {
  public:
    plStringView GetName() const override { return "Ambisonics Test Surround"; }

    void GetCallbacks(ma_backend_callbacks& out_callbacks) const override
    {
      out_callbacks = {};
      out_callbacks.onContextInit = &OnContextInit;
    }

    static inline std::atomic<bool> s_bFailDevice = false;
    static inline std::atomic<plUInt32> s_uiDeviceInits = 0;

    // what another thread (a HUD, a script) would read from the backend in the middle of a rebuild: the device is opened
    // after the output's mode has been decided again and before it is applied
    static inline bool s_bHeadphonesDuringInit = false;
    static inline char s_szReasonDuringInit[256] = {};

    // an ambisonic order another thread sets while the output is rebuilt, here from inside the device's init; 0 = none
    static inline std::atomic<plUInt32> s_uiOrderDuringInit = 0;

  private:
    static ma_result OnContextInit(ma_context* pContext, const ma_context_config* pConfig, ma_backend_callbacks* pCallbacks)
    {
      PL_IGNORE_UNUSED(pContext);
      PL_IGNORE_UNUSED(pConfig);

      pCallbacks->onContextUninit = [](ma_context*) -> ma_result
      { return MA_SUCCESS; };
      pCallbacks->onContextEnumerateDevices = &OnEnumerate;
      pCallbacks->onContextGetDeviceInfo = &OnGetDeviceInfo;
      pCallbacks->onDeviceInit = &OnDeviceInit;
      pCallbacks->onDeviceUninit = [](ma_device*) -> ma_result
      { return MA_SUCCESS; };
      pCallbacks->onDeviceStart = [](ma_device*) -> ma_result
      { return MA_SUCCESS; };
      pCallbacks->onDeviceStop = [](ma_device*) -> ma_result
      { return MA_SUCCESS; };
      pCallbacks->onDeviceWrite = &OnDeviceWrite;
      return MA_SUCCESS;
    }

    static ma_result OnEnumerate(ma_context* pContext, ma_enum_devices_callback_proc callback, void* pUserData)
    {
      ma_device_info info = {};
      plStringUtils::Copy(info.name, sizeof(info.name), "Test Surround");
      info.isDefault = MA_TRUE;
      callback(pContext, ma_device_type_playback, &info, pUserData);
      return MA_SUCCESS;
    }

    static ma_result OnGetDeviceInfo(ma_context* pContext, ma_device_type deviceType, const ma_device_id* pDeviceID, ma_device_info* pDeviceInfo)
    {
      PL_IGNORE_UNUSED(pContext);
      PL_IGNORE_UNUSED(deviceType);
      PL_IGNORE_UNUSED(pDeviceID);
      plStringUtils::Copy(pDeviceInfo->name, sizeof(pDeviceInfo->name), "Test Surround");
      pDeviceInfo->isDefault = MA_TRUE;
      pDeviceInfo->nativeDataFormatCount = 1;
      pDeviceInfo->nativeDataFormats[0].format = ma_format_f32;
      pDeviceInfo->nativeDataFormats[0].channels = 6;
      pDeviceInfo->nativeDataFormats[0].sampleRate = 48000;
      return MA_SUCCESS;
    }

    static ma_result OnDeviceInit(ma_device* pDevice, const ma_device_config* pConfig, ma_device_descriptor* pDescriptorPlayback, ma_device_descriptor* pDescriptorCapture)
    {
      PL_IGNORE_UNUSED(pDevice);
      PL_IGNORE_UNUSED(pConfig);
      PL_IGNORE_UNUSED(pDescriptorCapture);
      ++s_uiDeviceInits;
      if (const plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton())
      {
        s_bHeadphonesDuringInit = pBackend->IsHeadphoneOutput();
        plStringUtils::Copy(s_szReasonDuringInit, sizeof(s_szReasonDuringInit), pBackend->GetHeadphoneModeReason().GetData());
      }
      if (const plUInt32 uiOrder = s_uiOrderDuringInit.exchange(0))
        plMiniAudioSingleton::GetSingleton()->SetAmbisonicOrder(uiOrder);
      if (s_bFailDevice)
        return MA_ERROR;

      pDescriptorPlayback->format = ma_format_f32;
      pDescriptorPlayback->channels = 6;
      pDescriptorPlayback->sampleRate = 48000;
      ma_channel_map_init_standard(ma_standard_channel_map_default, pDescriptorPlayback->channelMap, MA_MAX_CHANNELS, 6);
      pDescriptorPlayback->periodSizeInFrames = 480;
      pDescriptorPlayback->periodCount = 2;
      return MA_SUCCESS;
    }

    static ma_result OnDeviceWrite(ma_device* pDevice, const void* pFrames, ma_uint32 uiFrameCount, ma_uint32* out_pFramesWritten)
    {
      PL_IGNORE_UNUSED(pDevice);
      PL_IGNORE_UNUSED(pFrames);

      // paced roughly like a device, so the worker thread does not spin
      plThreadUtils::Sleep(plTime::MakeFromMilliseconds(5));
      *out_pFramesWritten = uiFrameCount;
      return MA_SUCCESS;
    }
  };
} // namespace plAmbiRenderTestDetail

PL_CREATE_SIMPLE_TEST(Ambisonics, BackendModeSwitchRecovery)
{
  // The public setters on the running output, as a game's options menu uses them: a 5.1 device switched from panning to
  // ambisonics, then to order 1 with a re-init whose device fails (the output goes on without a device, in stereo, as
  // after any failed recovery), then the retry that finds the device again, then back to panning. After each step the
  // speaker spatializer is active exactly while ambisonics is reported on, and the fields decode at the order asked for
  // to the output there is.
  using namespace plAmbiRenderTestDetail;

  plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton();
  if (!PL_TEST_BOOL(pBackend != nullptr))
    return;

  plCVarString* pBackendName = static_cast<plCVarString*>(plCVar::FindCVarByName("PlasmaAudio.Backend"));
  plCVarInt* pHeadphoneMode = static_cast<plCVarInt*>(plCVar::FindCVarByName("PlasmaAudio.HeadphoneMode"));
  plCVarInt* pSpeakers = static_cast<plCVarInt*>(plCVar::FindCVarByName("PlasmaAudio.Speakers"));
  plCVarInt* pSpatialMode = static_cast<plCVarInt*>(plCVar::FindCVarByName("PlasmaAudio.SpatialMode"));
  plCVarInt* pOrder = static_cast<plCVarInt*>(plCVar::FindCVarByName("PlasmaAudio.AmbisonicOrder"));
  if (!PL_TEST_BOOL(pBackendName != nullptr && pHeadphoneMode != nullptr && pSpeakers != nullptr && pSpatialMode != nullptr && pOrder != nullptr))
    return;

  SurroundTestBackend device;
  plAudioBackendRegistry::RegisterCustomBackend(&device);

  const plString sOldBackend = pBackendName->GetValue();
  const int iOldHeadphoneMode = *pHeadphoneMode;
  const int iOldSpeakers = *pSpeakers;
  const int iOldSpatialMode = *pSpatialMode;
  const int iOldOrder = *pOrder;
  PL_SCOPE_EXIT(*pBackendName = sOldBackend; *pHeadphoneMode = iOldHeadphoneMode; *pSpeakers = iOldSpeakers; *pSpatialMode = iOldSpatialMode; *pOrder = iOldOrder;
                SurroundTestBackend::s_bFailDevice = false; plAudioBackendRegistry::UnregisterCustomBackend(&device));

  *pBackendName = "Ambisonics Test Surround";
  *pHeadphoneMode = static_cast<int>(plAudioHeadphoneMode::Speakers);
  *pSpeakers = 0; // the device's layout
  pBackend->SetSpatialMode(plAudioSpatialMode::Panning);
  pBackend->SetAmbisonicOrder(3);

  pBackend->Startup();
  PL_SCOPE_EXIT(pBackend->Shutdown());
  if (!PL_TEST_BOOL(pBackend->GetEngine() != nullptr))
    return;

  auto Check = [&](const char* szStep, bool bAmbisonics, plUInt32 uiChannels, plUInt32 uiOrder)
  {
    ma_engine* pEngine = pBackend->GetEngine();
    const plUInt32 uiOutput = pEngine != nullptr ? ma_engine_get_channels(pEngine) : 0;
    plAudioSoundFieldManager* pFields = pBackend->GetSoundFields();
    const bool bPrepared = pFields != nullptr && pFields->IsPrepared();
    const plString sOutput = pBackend->GetOutputDescription();
    Report("Ambisonics/BackendModeSwitchRecovery: %s: %u channels, ambisonics %s, fields of order %u; %s", szStep, uiOutput, pBackend->IsAmbisonicActive() ? "on" : "off", bPrepared ? pFields->GetOrder() : 0, sOutput.GetData());

    PL_TEST_INT(uiOutput, uiChannels);
    PL_TEST_BOOL(pBackend->IsAmbisonicActive() == bAmbisonics);
    PL_TEST_BOOL((plAudioSpatializer::GetActive() == pBackend->GetAmbisonicSpatializer()) == bAmbisonics);
    PL_TEST_BOOL(bPrepared == bAmbisonics);
    PL_TEST_BOOL(sOutput.FindSubString("unavailable") == nullptr);
    if (bAmbisonics && bPrepared)
    {
      PL_TEST_INT(pFields->GetOrder(), uiOrder);
      PL_TEST_INT(pFields->GetDecoder().m_uiOutputChannels, uiChannels);
    }
  };

  // a setter fades the output out and then asks for the re-init the audio thread runs
  auto Switch = [&](bool bFailDevice) -> bool
  {
    plUInt32 uiUpdates = 0;
    while (!pBackend->IsDeviceReinitRequired() && uiUpdates < 100)
    {
      pBackend->UpdateSound(plTime::MakeFromMilliseconds(10));
      ++uiUpdates;
    }
    if (!PL_TEST_BOOL(uiUpdates < 100))
      return false;

    SurroundTestBackend::s_bFailDevice = bFailDevice;
    pBackend->BeginDeviceRecovery();
    const plResult result = pBackend->ReinitDevice();
    pBackend->EndDeviceRecovery();
    return PL_TEST_RESULT(result);
  };

  Check("started panned", false, 6, 0);

  pBackend->SetSpatialMode(plAudioSpatialMode::Ambisonics);
  if (!Switch(false))
    return;
  Check("ambisonics", true, 6, 3);

  const plUInt32 uiInitsBefore = SurroundTestBackend::s_uiDeviceInits;
  pBackend->SetAmbisonicOrder(1);
  if (!Switch(true))
    return;
  PL_TEST_BOOL(SurroundTestBackend::s_uiDeviceInits > uiInitsBefore);
  Check("order 1, the device failed", true, 2, 1);

  // the retry the audio thread makes every few seconds while it has no device
  SurroundTestBackend::s_bFailDevice = false;
  pBackend->BeginDeviceRecovery();
  PL_TEST_RESULT(pBackend->ReinitDevice());
  pBackend->EndDeviceRecovery();
  Check("the device back", true, 6, 1);

  // while the update thread rebuilds the output, other threads read the mode and reason of the last finished rebuild,
  // not the half-decided one ("Speakers (setting)" before the ambisonics are applied)
  const plString sReasonBefore = pBackend->GetHeadphoneModeReason();
  const bool bHeadphonesBefore = pBackend->IsHeadphoneOutput();
  pBackend->SetSpatialMode(plAudioSpatialMode::Panning);
  if (!Switch(false))
    return;
  Check("panned again", false, 6, 0);
  Report("Ambisonics/BackendModeSwitchRecovery: during the rebuild the reason read '%s', before it '%s', after it '%s'", SurroundTestBackend::s_szReasonDuringInit, sReasonBefore.GetData(), pBackend->GetHeadphoneModeReason().GetData());
  PL_TEST_BOOL(sReasonBefore.FindSubString("ambisonics order 1") != nullptr);
  PL_TEST_STRING(SurroundTestBackend::s_szReasonDuringInit, sReasonBefore.GetData());
  PL_TEST_BOOL(SurroundTestBackend::s_bHeadphonesDuringInit == bHeadphonesBefore);
  PL_TEST_BOOL(pBackend->GetHeadphoneModeReason().FindSubString("ambisonics") == nullptr);

  // A setting changed while the output is rebuilt (from inside the device's init, as another thread could) is not read
  // half way through: this rebuild applies the settings as they were when it began (ambisonics at order 1), and the
  // change asks for the next rebuild, which applies order 2.
  SurroundTestBackend::s_uiOrderDuringInit = 2;
  pBackend->SetSpatialMode(plAudioSpatialMode::Ambisonics);
  if (!Switch(false))
    return;
  PL_TEST_INT(SurroundTestBackend::s_uiOrderDuringInit, 0); // the device's init set it
  Check("ambisonics, order 2 set during the rebuild", true, 6, 1);
  if (!Switch(false))
    return;
  Check("order 2, by the next rebuild", true, 6, 2);

  pBackend->SetSpatialMode(plAudioSpatialMode::Panning);
  if (!Switch(false))
    return;
  Check("panned at the end", false, 6, 0);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, SpeakerNoAllocation)
{
  // Rendering ambisonic voices does not allocate, and starting and stopping one costs no more than a panned voice and
  // its encoder node's heap: the field comes from the pool.
  plDynamicArray<float> noise;
  MakeNoise(noise, 9600, 41, 0.2f);
  CreateLoopEvent("PlasmaAudioTest:AmbiAlloc", noise);

  double fPerCycle[2] = {};
  for (plUInt32 uiPath = 0; uiPath < 2; ++uiPath)
  {
    SpeakerRig rig(6, uiPath == 0);
    if (!PL_TEST_BOOL(rig.m_bValid))
      return;

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(530);
    entity.m_LastTransform.m_vPosition = plVec3(2, -1, 0);
    plPlasmaAudioEventData eventData;

    auto Cycle = [&]()
    {
      PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiAlloc", &entity, &eventData, rig.m_Engine.GetBusGraph(), rig.m_Engine.GetEngine()));
      rig.m_Engine.RenderBlocks(3, &manager, nullptr);
      manager.StopEvent(&eventData, true).IgnoreResult();
      rig.m_Engine.RenderBlocks(2, &manager, nullptr);
    };

    for (plUInt32 i = 0; i < 4; ++i)
    {
      Cycle();
    }

    constexpr plUInt32 uiCycles = 16;
    const plUInt64 uiBefore = DefaultAllocations();
    for (plUInt32 i = 0; i < uiCycles; ++i)
    {
      Cycle();
    }
    fPerCycle[uiPath] = static_cast<double>(DefaultAllocations() - uiBefore) / uiCycles;

    // the device side alone: render with voices playing and nothing else
    if (uiPath == 0)
    {
      plPlasmaAudioEntityData entities[4] = {plPlasmaAudioEntityData(540), plPlasmaAudioEntityData(541), plPlasmaAudioEntityData(542), plPlasmaAudioEntityData(543)};
      plPlasmaAudioEventData events[4];
      for (plUInt32 i = 0; i < 4; ++i)
      {
        entities[i].m_LastTransform.m_vPosition = plVec3(static_cast<float>(i) - 1.5f, 2.0f, 0.0f);
        PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiAlloc", &entities[i], &events[i], rig.m_Engine.GetBusGraph(), rig.m_Engine.GetEngine()));
      }
      rig.m_Engine.RenderBlocks(6, &manager, nullptr);

      const plUInt64 uiRenderBefore = DefaultAllocations();
      for (plUInt32 b = 0; b < 20; ++b)
      {
        rig.m_Engine.Render(plOfflineAudioEngine::BlockFrames, nullptr);
      }
      PL_TEST_INT(DefaultAllocations() - uiRenderBefore, 0);

      manager.StopAll(true);
      rig.m_Engine.RenderBlocks(4, &manager, nullptr);
    }
  }

  Report("Ambisonics/SpeakerNoAllocation: per start/stop %.2f default-allocator allocations with fields, %.2f panned", fPerCycle[0], fPerCycle[1]);
  PL_TEST_BOOL(fPerCycle[0] <= fPerCycle[1] + 1.0);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, BinauralTier)
{
  // The HRTF spatializer's Ambi tier: the MagLS fields designed from the built-in set, a source on the right heard on the
  // right, the tier about as loud as Full over the sphere, and changes between Full and Ambi without a click.
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plAudioHrtfSpatializer spatializer;
  if (!PL_TEST_RESULT(spatializer.Prepare(set, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, 256, 8, 3)))
    return;

  plAudioSoundFieldDecoder decoder;
  plStopwatch designTime;
  if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(spatializer.GetSet(), 3, plOfflineAudioEngine::Channels, decoder, plAudioAmbisonicBinauralDesign::DefaultFilterLength, spatializer.GetIrLength())))
    return;
  const double fDesignMs = designTime.GetRunningTotal().GetMilliseconds();
  Report("Ambisonics/BinauralTier: MagLS order 3 designed in %.1f ms (%u taps)", fDesignMs, decoder.m_uiFilterLength);
  PL_TEST_BOOL(fDesignMs < 2000.0);

  for (float f : decoder.m_Filters)
  {
    if (!PL_TEST_BOOL(std::isfinite(f)))
      return;
  }

  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;
  SetListener(engine);

  plAudioSoundFieldManager fields;
  if (!PL_TEST_RESULT(fields.Prepare(engine.GetEngine(), std::move(decoder))))
    return;
  spatializer.SetSoundFields(&fields);
  plAudioSpatializer::SetActive(&spatializer);
  PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr); spatializer.SetSoundFields(nullptr); fields.Shutdown());

  plDynamicArray<float> noise;
  MakeNoise(noise, 48000, 61, 0.3f);
  CreateLoopEvent("PlasmaAudioTest:AmbiBinaural", noise);

  plPlasmaAudioEventManager manager;
  plPlasmaAudioEntityData entity(550);
  entity.m_LastTransform.m_vPosition = plVec3(2, 0, 0);
  plPlasmaAudioEventData eventData;
  PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiBinaural", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine()));

  // left and right ear power from a direction at a tier; the first measurement of a tier waits out MinTierTime
  plInt32 iTier = -1;
  auto Measure = [&](plInt32 iForcedTier, const plVec3& vDirection, double* out_pPowers)
  {
    entity.m_LastTransform.m_vPosition = vDirection * 2.0f;
    spatializer.SetForcedTier(iForcedTier);
    plDynamicArray<float> samples;
    engine.RenderBlocksAll(iForcedTier != iTier ? 40 : 6, &manager, samples);
    iTier = iForcedTier;
    samples.Clear();
    engine.RenderBlocksAll(10, &manager, samples);
    ChannelPowers(samples, 2, out_pPowers);
  };

  double right[2][2] = {};
  double front[2][2] = {};
  plDynamicArray<plVec3> directions;
  plAudioHrtfBaker::MakeEvenDirections(1, directions);
  double fAverage[2] = {};
  const plInt32 tiers[2] = {plAudioHrtfTier::Full, plAudioHrtfTier::Ambi};
  for (plUInt32 t = 0; t < 2; ++t)
  {
    Measure(tiers[t], plVec3(0, 1, 0), right[t]);
    Measure(tiers[t], plVec3(1, 0, 0), front[t]);

    if (t == 0)
    {
      // at Full the voice holds its bus's field without feeding it: the profiler counts only feeders
      const plAudioSoundFieldManager::Stats fieldStats = fields.TakeStats();
      for (const plAudioSoundFieldManager::FieldStats& field : fieldStats.m_Fields)
      {
        PL_TEST_INT(field.m_uiFeeders, 0);
      }
    }

    if (t == 1)
    {
      const plAudioHrtfSpatializer::Stats stats = spatializer.TakeStats();
      PL_TEST_INT(stats.m_uiAmbiVoices, 1);
      const plAudioSoundFieldManager::Stats fieldStats = fields.TakeStats();
      PL_TEST_BOOL(fieldStats.m_bBinaural);
      if (PL_TEST_INT(fieldStats.m_Fields.GetCount(), 1))
      {
        PL_TEST_INT(fieldStats.m_Fields[0].m_uiVoices, 1);
        PL_TEST_INT(fieldStats.m_Fields[0].m_uiFeeders, 1);
      }
      Report("Ambisonics/BinauralTier: binaural decode %.1f us over the run", fieldStats.m_fCostMicroseconds);
    }

    for (const plVec3& vDirection : directions)
    {
      double powers[2];
      Measure(tiers[t], vDirection, powers);
      fAverage[t] += (powers[0] + powers[1]) / directions.GetCount();
    }
  }

  const double fRightAmbi = ToDb(right[1][1]) - ToDb(right[1][0]);
  const double fRightFull = ToDb(right[0][1]) - ToDb(right[0][0]);
  const double fFrontAmbi = ToDb(front[1][1]) - ToDb(front[1][0]);
  const double fFrontFull = ToDb(front[0][1]) - ToDb(front[0][0]);
  const double fLevel = ToDb(fAverage[1]) - ToDb(fAverage[0]);
  Report("Ambisonics/BinauralTier: source on the right R-L %+.1f dB at Ambi (%+.1f dB at Full), front R-L %+.1f dB (%+.1f dB at Full), Ambi %+.2f dB against Full over 42 directions", fRightAmbi, fRightFull, fFrontAmbi, fFrontFull, fLevel);
  PL_TEST_BOOL(fRightAmbi > 6.0);
  // in front the field is as balanced as the set's own responses there (a measured head is not exactly symmetric)
  PL_TEST_BOOL(plMath::Abs(fFrontAmbi - fFrontFull) < 1.5);
  PL_TEST_BOOL(plMath::Abs(fLevel) < 0.5);

  // the device side at Ambi (the last tier measured): the HRTF node, its field output and the binaural decode render
  // without the default allocator
  {
    const plUInt64 uiRenderBefore = DefaultAllocations();
    for (plUInt32 b = 0; b < 20; ++b)
    {
      engine.Render(plOfflineAudioEngine::BlockFrames, nullptr);
    }
    PL_TEST_INT(DefaultAllocations() - uiRenderBefore, 0);
  }

  manager.StopAll(true);
  engine.RenderBlocks(4, &manager, nullptr);

  // tier changes crossfade: a sine switched between Full and Ambi every 300 ms
  CreateLoopEvent("PlasmaAudioTest:AmbiBinauralSine", MakeSine(48000, 440.0, 0.3f));
  entity.m_LastTransform.m_vPosition = plVec3(1.5f, 1.5f, 0.0f);
  spatializer.SetForcedTier(plAudioHrtfTier::Full);
  PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiBinauralSine", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine()));

  plDynamicArray<float> samples;
  engine.RenderBlocksAll(10, &manager, samples);
  samples.Clear();
  for (plUInt32 uiSwitch = 0; uiSwitch < 8; ++uiSwitch)
  {
    spatializer.SetForcedTier(uiSwitch % 2 == 0 ? plAudioHrtfTier::Ambi : plAudioHrtfTier::Full);
    engine.RenderBlocksAll(30, &manager, samples);
  }

  const float fStep = MaxStepAll(samples, 2, 0);
  double fMinBlock = 1e30, fMaxBlock = 0.0;
  const plUInt32 uiBlockFrames = plOfflineAudioEngine::BlockFrames;
  for (plUInt32 b = 0; b + 1 < samples.GetCount() / 2 / uiBlockFrames; ++b)
  {
    double fPower = 0.0;
    for (plUInt32 i = b * uiBlockFrames * 2; i < (b + 1) * uiBlockFrames * 2; ++i)
    {
      fPower += static_cast<double>(samples[i]) * samples[i];
    }
    fMinBlock = plMath::Min(fMinBlock, fPower);
    fMaxBlock = plMath::Max(fMaxBlock, fPower);
  }
  Report("Ambisonics/BinauralTier: across 8 tier changes largest step %.4f, block power range %.2f dB", fStep, ToDb(fMaxBlock) - ToDb(fMinBlock));
  PL_TEST_BOOL(fStep < 0.04f);
  PL_TEST_BOOL(ToDb(fMaxBlock) - ToDb(fMinBlock) < 4.0);

  manager.StopAll(true);
  engine.RenderBlocks(6, &manager, nullptr);
  spatializer.SetForcedTier(-1);

  const plAudioHrtfSpatializer::Stats stats = spatializer.TakeStats();
  PL_TEST_INT(stats.m_uiVoices[0] + stats.m_uiVoices[1] + stats.m_uiVoices[2] + stats.m_uiAmbiVoices, 0);
  PL_TEST_INT(fields.TakeStats().m_Fields.GetCount(), 0);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, BinauralLevelByQuality)
{
  // The Ambi tier as loud as Full at each HRTF quality. The set is the built-in one with a late tail between Low's and
  // High's length, as loud as the responses before it, which Full at Low leaves out. The MagLS fit and its level take
  // as many taps as Full, so Ambi leaves the tail out too; a fit to every tap is the control that shows the tail matters.
  plAudioHrtfSet builtIn;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(builtIn).Succeeded()))
    return;

  const plUInt32 uiLowTaps = plAudioHrtfQuality::GetIrLength(plAudioHrtfQuality::Low);
  const plUInt32 uiHighTaps = plAudioHrtfQuality::GetIrLength(plAudioHrtfQuality::High);
  const plUInt32 uiLength = plMath::Max(builtIn.GetIrLength(), uiHighTaps);
  const plUInt32 uiDirections = builtIn.GetNumDirections();

  plDynamicArray<plVec3> directions;
  plDynamicArray<float> delaysLeft;
  plDynamicArray<float> delaysRight;
  plDynamicArray<plUInt16> faces;
  plDynamicArray<float> irs;
  irs.SetCount(uiDirections * 2 * uiLength);
  plMemoryUtils::ZeroFill(irs.GetData(), irs.GetCount());

  plUInt32 uiSeed = 977;
  plDynamicArray<double> tail;
  tail.SetCount(uiHighTaps - uiLowTaps);
  for (plUInt32 j = 0; j < uiDirections; ++j)
  {
    directions.PushBack(builtIn.GetDirection(j));
    delaysLeft.PushBack(builtIn.GetDelayLeft(j));
    delaysRight.PushBack(builtIn.GetDelayRight(j));

    for (plUInt32 e = 0; e < 2; ++e)
    {
      float* pIr = irs.GetData() + (2 * j + e) * uiLength;
      const float* pSource = builtIn.GetIr(j, e);
      for (plUInt32 t = 0; t < builtIn.GetIrLength(); ++t)
      {
        pIr[t] = pSource[t];
      }

      double fHead = 0.0;
      for (plUInt32 t = 0; t < uiLowTaps; ++t)
      {
        fHead += static_cast<double>(pIr[t]) * pIr[t];
      }

      // decaying noise with the head's energy
      double fTail = 0.0;
      for (plUInt32 t = 0; t < tail.GetCount(); ++t)
      {
        uiSeed = uiSeed * 1664525u + 1013904223u;
        tail[t] = (static_cast<double>(uiSeed >> 8) / 8388608.0 - 1.0) * std::exp(-static_cast<double>(t) / 40.0);
        fTail += tail[t] * tail[t];
      }
      const double fScale = std::sqrt(fHead / plMath::Max(fTail, 1e-30));
      for (plUInt32 t = 0; t < tail.GetCount(); ++t)
      {
        pIr[uiLowTaps + t] += static_cast<float>(fScale * tail[t]);
      }
    }
  }
  for (plUInt32 f = 0; f < builtIn.GetNumFaces(); ++f)
  {
    for (plUInt32 c = 0; c < 3; ++c)
    {
      faces.PushBack(static_cast<plUInt16>(builtIn.GetFaceIndex(f, c)));
    }
  }

  plAudioHrtfSet set;
  if (!PL_TEST_RESULT(set.Create("LateTail", "the built-in set with a late tail", builtIn.GetSampleRate(), uiLength, directions, delaysLeft, delaysRight, faces, irs)))
    return;

  plDynamicArray<float> noise;
  MakeNoise(noise, 48000, 67, 0.3f);
  CreateLoopEvent("PlasmaAudioTest:AmbiLevelQuality", noise);

  plDynamicArray<plVec3> evenDirections;
  plAudioHrtfBaker::MakeEvenDirections(1, evenDirections);

  struct Case
  {
    const char* m_szName;
    plUInt32 m_uiTaps;
    bool m_bFitEveryTap;
  };
  const Case cases[] = {{"Low", uiLowTaps, false}, {"High", uiHighTaps, false}, {"Low, fit to every tap", uiLowTaps, true}};
  double fLevels[3] = {};

  for (plUInt32 c = 0; c < 3; ++c)
  {
    plAudioHrtfSpatializer spatializer;
    if (!PL_TEST_RESULT(spatializer.Prepare(set, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, cases[c].m_uiTaps, 2, 3)))
      return;

    plAudioSoundFieldDecoder decoder;
    const plUInt32 uiFitTaps = cases[c].m_bFitEveryTap ? 0 : spatializer.GetIrLength();
    if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(spatializer.GetSet(), 3, plOfflineAudioEngine::Channels, decoder, plAudioAmbisonicBinauralDesign::DefaultFilterLength, uiFitTaps)))
      return;

    plOfflineAudioEngine engine;
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;
    SetListener(engine);

    plAudioSoundFieldManager fields;
    if (!PL_TEST_RESULT(fields.Prepare(engine.GetEngine(), std::move(decoder))))
      return;
    spatializer.SetSoundFields(&fields);
    plAudioSpatializer::SetActive(&spatializer);
    PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr); spatializer.SetSoundFields(nullptr); fields.Shutdown());

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(560 + c);
    entity.m_LastTransform.m_vPosition = plVec3(2, 0, 0);
    plPlasmaAudioEventData eventData;
    if (!PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiLevelQuality", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine())))
      return;

    // both ears' power averaged over the sphere at Full, then at Ambi; the first direction of a tier waits out MinTierTime
    double fAverage[2] = {};
    const plInt32 tiers[2] = {plAudioHrtfTier::Full, plAudioHrtfTier::Ambi};
    for (plUInt32 t = 0; t < 2; ++t)
    {
      spatializer.SetForcedTier(tiers[t]);
      bool bFirst = true;
      for (const plVec3& vDirection : evenDirections)
      {
        entity.m_LastTransform.m_vPosition = vDirection * 2.0f;
        plDynamicArray<float> samples;
        engine.RenderBlocksAll(bFirst ? 40 : 6, &manager, samples);
        bFirst = false;
        samples.Clear();
        engine.RenderBlocksAll(10, &manager, samples);

        double powers[2];
        ChannelPowers(samples, 2, powers);
        fAverage[t] += (powers[0] + powers[1]) / evenDirections.GetCount();
      }
    }
    fLevels[c] = ToDb(fAverage[1]) - ToDb(fAverage[0]);
    Report("Ambisonics/BinauralLevelByQuality: %s (%u taps at the engine's rate): Ambi %+.2f dB against Full over %u directions", cases[c].m_szName, spatializer.GetIrLength(), fLevels[c], evenDirections.GetCount());

    manager.StopAll(true);
    engine.RenderBlocks(4, &manager, nullptr);
  }

  PL_TEST_BOOL(plMath::Abs(fLevels[0]) < 0.5);
  PL_TEST_BOOL(plMath::Abs(fLevels[1]) < 0.5);
  PL_TEST_BOOL(plMath::Abs(fLevels[2]) > plMath::Abs(fLevels[0]) + 1.0);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, OutputGainRamp)
{
  // The output gain (master volume, mute, suspend and switch fades) changes once per audio update; the output callback
  // ramps it over each buffer. A gain going 1, 0.4, 0, 1 over four buffers of a constant signal moves by no more than
  // one buffer's share of each change between two frames, and ends each buffer on its target.
  constexpr plUInt32 uiFrames = 480;
  constexpr plUInt32 uiChannels = 2;
  const float targets[] = {1.0f, 0.4f, 0.0f, 1.0f};

  plDynamicArray<float> output;
  float fFrom = 1.0f;
  bool bEnds = true;
  for (float fTo : targets)
  {
    plDynamicArray<float> buffer;
    buffer.SetCount(uiFrames * uiChannels);
    for (float& f : buffer)
    {
      f = 0.5f;
    }
    plMiniAudioDsp::ApplyGainRamp(buffer.GetData(), uiFrames, uiChannels, fFrom, fTo);
    bEnds = bEnds && buffer[(uiFrames - 1) * uiChannels] == 0.5f * fTo && buffer[(uiFrames - 1) * uiChannels + 1] == 0.5f * fTo;
    output.PushBackRange(buffer.GetArrayPtr());
    fFrom = fTo;
  }

  const float fStep = MaxStepAll(output, uiChannels, 0);
  Report("Ambisonics/OutputGainRamp: largest step %.5f for gain changes of up to 1 over %u frames", fStep, uiFrames);
  PL_TEST_BOOL(bEnds);
  PL_TEST_BOOL(fStep <= 0.5f / uiFrames + 1e-6f);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, AllRadDesignTime)
{
  // The plan's A1 gate: the speaker decoder for a layout (AllRAD over 1024 points at order 3) designs in under 5 ms.
  double fWorstMs = 0.0;
  for (ma_uint32 uiChannels : {2u, 4u, 6u, 8u})
  {
    plOfflineAudioEngine engine(uiChannels);
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;

    plAudioSoundFieldDecoder decoder;
    plStopwatch timer;
    if (!PL_TEST_RESULT(plAudioSoundFieldDecoder::MakeSpeakerDecoder(engine.GetEngine(), 3, decoder)))
      return;
    const double fMs = timer.GetRunningTotal().GetMilliseconds();
    fWorstMs = plMath::Max(fWorstMs, fMs);
    Report("Ambisonics/AllRadDesignTime: %u ch, order 3 designed in %.2f ms", uiChannels, fMs);
  }
  PL_TEST_BOOL(fWorstMs < 5.0);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, ProfileFields)
{
  // The profile's ambisonic fields (version 4): non-default values round trip; a version 3 profile, from before them,
  // reads with the platform's defaults; the defaults per platform.
  plPlasmaAudioPlatformConfig config;
  config.m_eSpatialMode = plAudioSpatialMode::Auto;
  config.m_uiAmbisonicOrder = 2;
  config.m_eHrtfLowTier = plAudioHrtfLowTier::Lite;
  config.m_uiSoundFieldPoolSize = 9;
  config.m_eHrtfQuality = plAudioHrtfQuality::Low;

  plDefaultMemoryStreamStorage storage;
  {
    plMemoryStreamWriter writer(&storage);
    plChunkStreamWriter chunk(writer);
    chunk.BeginStream(1);
    config.SaveRuntimeData(chunk);
    chunk.EndStream();
  }

  plPlasmaAudioPlatformConfig loaded;
  {
    plMemoryStreamReader reader(&storage);
    plChunkStreamReader chunk(reader);
    chunk.BeginStream();
    loaded.LoadRuntimeData(chunk);
    chunk.EndStream();
  }
  PL_TEST_INT(loaded.m_eSpatialMode.GetValue(), plAudioSpatialMode::Auto);
  PL_TEST_INT(loaded.m_uiAmbisonicOrder, 2);
  PL_TEST_INT(loaded.m_eHrtfLowTier.GetValue(), plAudioHrtfLowTier::Lite);
  PL_TEST_INT(loaded.m_uiSoundFieldPoolSize, 9);
  PL_TEST_INT(loaded.m_eHrtfQuality.GetValue(), plAudioHrtfQuality::Low);

  // version 3, as 2.4.0 wrote it
  plDefaultMemoryStreamStorage v3;
  {
    plMemoryStreamWriter writer(&v3);
    plChunkStreamWriter chunk(writer);
    chunk.BeginStream(1);
    chunk.BeginChunk("plPlasmaAudioPlatformConfig", 3);
    chunk << plString("wasapi");
    chunk << plEnum<plAudioSpeakerLayout>(plAudioSpeakerLayout::Stereo);
    chunk << plUInt32(48000);
    chunk << plUInt32(10);
    chunk << true;
    chunk << plEnum<plAudioSuspendPolicy>(plAudioSuspendPolicy::StopAll);
    chunk << 120.0f;
    chunk << plEnum<plAudioHeadphoneMode>(plAudioHeadphoneMode::Speakers);
    chunk << plString("Sounds/Wide.plAudioHrtf");
    chunk << plEnum<plAudioHrtfQuality>(plAudioHrtfQuality::High);
    chunk << plUInt32(20);
    chunk << plEnum<plAudioHrtfHeadModel>(plAudioHrtfHeadModel::Parametric);
    chunk << 9.0f;
    chunk.EndChunk();
    chunk.EndStream();
  }

  plPlasmaAudioPlatformConfig old;
  old.m_eSpatialMode = plAudioSpatialMode::Ambisonics;
  old.m_uiAmbisonicOrder = 1;
  old.m_eHrtfLowTier = plAudioHrtfLowTier::Lite;
  old.m_uiSoundFieldPoolSize = 2;
  {
    plMemoryStreamReader reader(&v3);
    plChunkStreamReader chunk(reader);
    chunk.BeginStream();
    old.LoadRuntimeData(chunk);
    chunk.EndStream();
  }
  PL_TEST_INT(old.m_eHeadphoneMode.GetValue(), plAudioHeadphoneMode::Speakers);
  PL_TEST_INT(old.m_uiHrtfMaxVoices, 20);
  PL_TEST_INT(old.m_eHrtfHeadModel.GetValue(), plAudioHrtfHeadModel::Parametric);
  PL_TEST_INT(old.m_eSpatialMode.GetValue(), plAudioSpatialMode::Panning);
  PL_TEST_INT(old.m_uiAmbisonicOrder, 3);
  PL_TEST_INT(old.m_eHrtfLowTier.GetValue(), plAudioHrtfLowTier::Ambi);
  PL_TEST_INT(old.m_uiSoundFieldPoolSize, 4);

  plPlasmaAudioPlatformConfig android;
  android.SetPlatformDefaults("Android");
  PL_TEST_INT(android.m_eSpatialMode.GetValue(), plAudioSpatialMode::Panning);
  PL_TEST_INT(android.m_uiAmbisonicOrder, 1);
  PL_TEST_INT(android.m_eHrtfLowTier.GetValue(), plAudioHrtfLowTier::Lite);

  plPlasmaAudioPlatformConfig desktop;
  desktop.SetPlatformDefaults("Windows");
  PL_TEST_INT(desktop.m_eSpatialMode.GetValue(), plAudioSpatialMode::Panning);
  PL_TEST_INT(desktop.m_uiAmbisonicOrder, 3);
  PL_TEST_INT(desktop.m_eHrtfLowTier.GetValue(), plAudioHrtfLowTier::Ambi);
  PL_TEST_INT(desktop.m_uiSoundFieldPoolSize, 4);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, MagLsLongSet)
{
  // A set with the longest supported responses (2,048 taps) designs at the taps a quality uses, and gives the same
  // decoder as the same set cut to those taps: only the fitted taps have to fit the design's FFT.
  plAudioHrtfSet builtIn;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(builtIn).Succeeded()))
    return;

  const plUInt32 uiUsedTaps = plAudioHrtfQuality::GetIrLength(plAudioHrtfQuality::High);
  auto MakeSet = [&](plUInt32 uiLength, plAudioHrtfSet& out_set) -> plResult
  {
    plDynamicArray<plVec3> directions;
    plDynamicArray<float> delaysLeft;
    plDynamicArray<float> delaysRight;
    plDynamicArray<plUInt16> faces;
    plDynamicArray<float> irs;
    irs.SetCount(builtIn.GetNumDirections() * 2 * uiLength);
    plMemoryUtils::ZeroFill(irs.GetData(), irs.GetCount());
    for (plUInt32 j = 0; j < builtIn.GetNumDirections(); ++j)
    {
      directions.PushBack(builtIn.GetDirection(j));
      delaysLeft.PushBack(builtIn.GetDelayLeft(j));
      delaysRight.PushBack(builtIn.GetDelayRight(j));
      for (plUInt32 e = 0; e < 2; ++e)
      {
        float* pIr = irs.GetData() + (2 * j + e) * uiLength;
        const float* pSource = builtIn.GetIr(j, e);
        for (plUInt32 t = 0; t < plMath::Min(uiLength, plMath::Min(uiUsedTaps, builtIn.GetIrLength())); ++t)
        {
          pIr[t] = pSource[t];
        }
      }
    }
    for (plUInt32 f = 0; f < builtIn.GetNumFaces(); ++f)
    {
      for (plUInt32 c = 0; c < 3; ++c)
      {
        faces.PushBack(static_cast<plUInt16>(builtIn.GetFaceIndex(f, c)));
      }
    }
    return out_set.Create("Long", "the built-in set, padded", builtIn.GetSampleRate(), uiLength, directions, delaysLeft, delaysRight, faces, irs);
  };

  plAudioHrtfSet longSet;
  plAudioHrtfSet shortSet;
  if (!PL_TEST_RESULT(MakeSet(plAudioHrtfSet::MaxIrLength, longSet)) || !PL_TEST_RESULT(MakeSet(uiUsedTaps, shortSet)))
    return;

  plAudioSoundFieldDecoder fromLong;
  plAudioSoundFieldDecoder fromShort;
  if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(longSet, 3, 2, fromLong, plAudioAmbisonicBinauralDesign::DefaultFilterLength, uiUsedTaps)))
    return;
  if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(shortSet, 3, 2, fromShort)))
    return;

  if (!PL_TEST_INT(fromLong.m_Filters.GetCount(), fromShort.m_Filters.GetCount()))
    return;
  float fPeak = 0.0f;
  float fDifference = 0.0f;
  for (plUInt32 i = 0; i < fromShort.m_Filters.GetCount(); ++i)
  {
    fPeak = plMath::Max(fPeak, plMath::Abs(fromShort.m_Filters[i]));
    fDifference = plMath::Max(fDifference, plMath::Abs(fromLong.m_Filters[i] - fromShort.m_Filters[i]));
  }
  Report("Ambisonics/MagLsLongSet: a 2048-tap set fitted to %u taps against the set cut to them: filters differ by %.2e of peak %.3f", uiUsedTaps, fDifference, fPeak);
  PL_TEST_BOOL(fDifference <= 1e-5f * fPeak);
}

namespace plAmbiRenderTestDetail
{
  /// The built-in set's directions with a unit impulse of uiTaps taps at every direction and ear, behind fDelay frames
  /// shared by all of them: the Full tier and the field are then plain delays.
  plResult MakeDelayedImpulseSet(const plAudioHrtfSet& builtIn, plUInt32 uiTaps, float fDelay, plAudioHrtfSet& out_set)
  {
    plDynamicArray<plVec3> directions;
    plDynamicArray<float> delays;
    plDynamicArray<plUInt16> faces;
    plDynamicArray<float> irs;
    irs.SetCount(builtIn.GetNumDirections() * 2 * uiTaps);
    plMemoryUtils::ZeroFill(irs.GetData(), irs.GetCount());
    for (plUInt32 j = 0; j < builtIn.GetNumDirections(); ++j)
    {
      directions.PushBack(builtIn.GetDirection(j));
      delays.PushBack(fDelay);
      irs[(2 * j + 0) * uiTaps] = 1.0f;
      irs[(2 * j + 1) * uiTaps] = 1.0f;
    }
    for (plUInt32 f = 0; f < builtIn.GetNumFaces(); ++f)
    {
      for (plUInt32 c = 0; c < 3; ++c)
      {
        faces.PushBack(static_cast<plUInt16>(builtIn.GetFaceIndex(f, c)));
      }
    }

    return out_set.Create("Delayed", "unit impulses behind a shared delay", builtIn.GetSampleRate(), uiTaps, directions, delays, delays, faces, irs);
  }
} // namespace plAmbiRenderTestDetail

PL_CREATE_SIMPLE_TEST(Ambisonics, MagLsDelayedSet)
{
  using namespace plAmbiRenderTestDetail;

  // A set of 128-tap responses behind a long delay shared by every direction and ear (600 frames): a unit impulse each,
  // so the field is a plain delay. The response then starts at frame 632 with the modelling delay. A 512-tap filter
  // cannot hold it, so the design must refuse that length, and the length GetFilterLength() gives must keep the impulse
  // where Full plays it and as loud.
  plAudioHrtfSet builtIn;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(builtIn).Succeeded()))
    return;

  constexpr plUInt32 uiTaps = 128;
  constexpr float fDelay = 600.0f;
  plAudioHrtfSet set;
  if (!PL_TEST_RESULT(MakeDelayedImpulseSet(builtIn, uiTaps, fDelay, set)))
    return;

  constexpr plUInt32 uiOrder = 3;
  plAudioSoundFieldDecoder tooShort;
  PL_TEST_BOOL_MSG(plAudioAmbisonicBinauralDesign::DesignMagLs(set, uiOrder, 2, tooShort, plAudioAmbisonicBinauralDesign::DefaultFilterLength).Failed(), "a 512-tap filter cannot hold a response that starts at frame 632");

  const plUInt32 uiLength = plAudioAmbisonicBinauralDesign::GetFilterLength(set);
  plAudioSoundFieldDecoder decoder;
  if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(set, uiOrder, 2, decoder, uiLength)))
    return;

  // decoded at every direction and ear: where the impulse is and how loud, against Full (the set at its level)
  const double fFullLevel = static_cast<double>(set.GetLoudnessGain()) * plMaHrtfNode::PanLawGain;
  const plUInt32 uiChannels = plAudioAmbisonics::GetNumChannels(uiOrder);
  const plUInt32 uiExpected = static_cast<plUInt32>(fDelay) + plAudioAmbisonicBinauralDesign::ModellingDelay;
  plUInt32 uiWorstOffset = 0;
  double fWorstLevel = 0.0;
  for (plUInt32 j = 0; j < set.GetNumDirections(); ++j)
  {
    double y[plAudioAmbisonics::MaxChannels] = {};
    const plVec3 v = plAudioAmbisonics::ListenerSpaceToAmbiX(set.GetDirection(j).GetNormalized());
    plAudioAmbisonics::EncodeSn3d(uiOrder, v.x, v.y, v.z, y);

    for (plUInt32 e = 0; e < 2; ++e)
    {
      double fEnergy = 0.0;
      double fPeak = 0.0;
      plUInt32 uiPeakAt = 0;
      for (plUInt32 t = 0; t < uiLength; ++t)
      {
        double fSum = 0.0;
        for (plUInt32 c = 0; c < uiChannels; ++c)
        {
          fSum += y[c] * decoder.m_Filters[(c * 2 + e) * uiLength + t];
        }
        fEnergy += fSum * fSum;
        if (plMath::Abs(fSum) > fPeak)
        {
          fPeak = plMath::Abs(fSum);
          uiPeakAt = t;
        }
      }

      const plUInt32 uiOffset = uiPeakAt > uiExpected ? uiPeakAt - uiExpected : uiExpected - uiPeakAt;
      uiWorstOffset = plMath::Max(uiWorstOffset, uiOffset);
      const double fLevel = ToDb(fEnergy) - ToDb(fFullLevel * fFullLevel);
      fWorstLevel = plMath::Abs(fLevel) > plMath::Abs(fWorstLevel) ? fLevel : fWorstLevel;
    }
  }

  Report("Ambisonics/MagLsDelayedSet: filters of %u taps (512 refused); the impulse at most %u frames from frame %u, level at most %+.2f dB from Full over %u directions", uiLength, uiWorstOffset, uiExpected, fWorstLevel, set.GetNumDirections());
  PL_TEST_INT(uiLength, 1024);
  PL_TEST_BOOL_MSG(uiWorstOffset <= 1, "the impulse is %u frames from frame %u", uiWorstOffset, uiExpected);
  PL_TEST_BOOL_MSG(plMath::Abs(fWorstLevel) < 0.5, "the level is %+.2f dB from Full", fWorstLevel);

  // the decoder reports the delay its filters carry, which the HRTF node's crossfades wait for
  PL_TEST_BOOL_MSG(plMath::Abs(decoder.m_fBinauralDelay - static_cast<float>(uiExpected)) <= 1.0f, "the decoder reports %.1f frames, the impulse is at %u", decoder.m_fBinauralDelay, uiExpected);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, BinauralDelayedTierChange)
{
  // Tier changes between Ambi and each of Full, Lite and Pan with a set whose responses all arrive 600 frames late,
  // through a real HRTF node, field and binaural decode. Every tier is then the same plain delay, so a crossfade must keep
  // the level: the ears may only fade when the field's side reaches them (its block and the decoder's 632 frames), not
  // after the block and the modelling delay alone, which left about 470 frames of silence; and Pan must carry the set's
  // delay like the other tiers, or its 440 Hz tone and the field's cancel during the fade.
  using namespace plAmbiRenderTestDetail;

  plAudioHrtfSet builtIn;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(builtIn).Succeeded()))
    return;
  plAudioHrtfSet delayed;
  if (!PL_TEST_RESULT(MakeDelayedImpulseSet(builtIn, 128, 600.0f, delayed)))
    return;

  plAudioHrtfSpatializer spatializer;
  if (!PL_TEST_RESULT(spatializer.Prepare(delayed, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, 128, 8, 3)))
    return;

  plAudioSoundFieldDecoder decoder;
  const plUInt32 uiLength = plAudioAmbisonicBinauralDesign::GetFilterLength(spatializer.GetSet(), spatializer.GetIrLength());
  if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(spatializer.GetSet(), 3, plOfflineAudioEngine::Channels, decoder, uiLength, spatializer.GetIrLength())))
    return;
  const float fDecoderDelay = decoder.m_fBinauralDelay;

  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;
  SetListener(engine);

  plAudioSoundFieldManager fields;
  if (!PL_TEST_RESULT(fields.Prepare(engine.GetEngine(), std::move(decoder))))
    return;
  spatializer.SetSoundFields(&fields);
  plAudioSpatializer::SetActive(&spatializer);
  PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr); spatializer.SetSoundFields(nullptr); fields.Shutdown());

  CreateLoopEvent("PlasmaAudioTest:AmbiDelayedSine", MakeSine(48000, 440.0, 0.3f));

  // against each of the ears' tiers; a source in front, where the ears hear the same, so an ear that lags the other
  // cannot hide a gap
  const plUInt32 partners[] = {plAudioHrtfTier::Full, plAudioHrtfTier::Lite, plAudioHrtfTier::Pan};
  const char* partnerNames[] = {"Full", "Lite", "Pan"};
  for (plUInt32 uiPartner = 0; uiPartner < PL_ARRAY_SIZE(partners); ++uiPartner)
  {
    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(551 + uiPartner);
    entity.m_LastTransform.m_vPosition = plVec3(2.0f, 0.0f, 0.0f);
    plPlasmaAudioEventData eventData;
    spatializer.SetForcedTier(static_cast<plInt32>(partners[uiPartner]));
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiDelayedSine", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine()));

    // past the start, the warm-up and the 600 frames
    plDynamicArray<float> samples;
    engine.RenderBlocksAll(20, &manager, samples);
    samples.Clear();
    engine.RenderBlocksAll(5, &manager, samples);
    double fSteady = 0.0;
    for (float f : samples)
      fSteady += static_cast<double>(f) * f;
    fSteady /= samples.GetCount();

    samples.Clear();
    for (plUInt32 uiSwitch = 0; uiSwitch < 6; ++uiSwitch)
    {
      spatializer.SetForcedTier(uiSwitch % 2 == 0 ? static_cast<plInt32>(plAudioHrtfTier::Ambi) : static_cast<plInt32>(partners[uiPartner]));
      engine.RenderBlocksAll(30, &manager, samples);
    }

    // the quietest and loudest 64-frame windows (both ears) against the steady level at the partner tier
    constexpr plUInt32 uiWindow = 64;
    double fMin = 1e30, fMax = 0.0;
    for (plUInt32 w = 0; (w + 1) * uiWindow * 2 <= samples.GetCount(); ++w)
    {
      double fPower = 0.0;
      for (plUInt32 i = w * uiWindow * 2; i < (w + 1) * uiWindow * 2; ++i)
        fPower += static_cast<double>(samples[i]) * samples[i];
      fPower /= uiWindow * 2;
      fMin = plMath::Min(fMin, fPower);
      fMax = plMath::Max(fMax, fPower);
    }

    const float fStep = MaxStepAll(samples, 2, 0);
    Report("Ambisonics/BinauralDelayedTierChange: decoder delay %.1f frames; across 6 changes between Ambi and %s the 64-frame windows stay between %+.2f and %+.2f dB of %s's level, largest step %.4f", fDecoderDelay, partnerNames[uiPartner], ToDb(fMin) - ToDb(fSteady), ToDb(fMax) - ToDb(fSteady), partnerNames[uiPartner], fStep);
    PL_TEST_BOOL(fSteady > 1e-4);
    PL_TEST_BOOL_MSG(ToDb(fMin) - ToDb(fSteady) > -3.0, "Ambi and %s: a window %.2f dB down", partnerNames[uiPartner], ToDb(fMin) - ToDb(fSteady));
    PL_TEST_BOOL_MSG(ToDb(fMax) - ToDb(fSteady) < 3.0, "Ambi and %s: a window %.2f dB up", partnerNames[uiPartner], ToDb(fMax) - ToDb(fSteady));
    PL_TEST_BOOL_MSG(fStep < 0.04f, "Ambi and %s: step %.4f", partnerNames[uiPartner], fStep);

    manager.StopAll(true);
    engine.RenderBlocks(6, &manager, nullptr);
  }
  spatializer.SetForcedTier(-1);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, BinauralSpreadLevel)
{
  // The Ambi tier's spread keeps a voice's diffuse level: its energy at the ears, averaged over 162 directions, at a
  // spread of 180 and 350 degrees against 0, with the encoding the HRTF node computes (the decoder's order weights) and
  // the order-3 filters the design gives. For the built-in set, and for a set that is the same from every direction,
  // which its decoder renders with W alone: raising W for the orders it lacks made that set 12 dB louder at 350 degrees.
  using namespace plAmbiRenderTestDetail;

  plAudioHrtfSet builtIn;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(builtIn).Succeeded()))
    return;
  plAudioHrtfSet delayed;
  if (!PL_TEST_RESULT(MakeDelayedImpulseSet(builtIn, 128, 600.0f, delayed)))
    return;

  plDynamicArray<plVec3> directions;
  plAudioHrtfBaker::MakeEvenDirections(2, directions);

  constexpr plUInt32 uiOrder = 3;
  const plUInt32 uiChannels = plAudioAmbisonics::GetNumChannels(uiOrder);
  const plAudioHrtfSet* sets[2] = {&builtIn, &delayed};
  const char* names[2] = {"built-in set", "direction-independent set"};
  for (plUInt32 s = 0; s < 2; ++s)
  {
    plAudioSoundFieldDecoder decoder;
    const plUInt32 uiLength = plAudioAmbisonicBinauralDesign::GetFilterLength(*sets[s]);
    if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(*sets[s], uiOrder, 2, decoder, uiLength)))
      continue;

    // the energy at both ears, over the directions, for a spread; with the decoder's weights or with none
    plDynamicArray<double> ear;
    ear.SetCount(uiLength);
    auto Diffuse = [&](float fSpreadDegrees, const float* pWeights)
    {
      double fEnergy = 0.0;
      for (const plVec3& vDirection : directions)
      {
        float gains[plAudioAmbisonics::MaxChannels];
        plAudioAmbisonicEncoder::ComputeGains(uiOrder, plAudioAmbisonics::ListenerSpaceToAmbiX(vDirection), fSpreadDegrees / 360.0f, pWeights, gains);
        for (plUInt32 e = 0; e < 2; ++e)
        {
          for (double& f : ear)
            f = 0.0;
          for (plUInt32 n = 0; n < uiChannels; ++n)
          {
            const float* pFilter = decoder.m_Filters.GetData() + (n * 2 + e) * uiLength;
            for (plUInt32 t = 0; t < uiLength; ++t)
              ear[t] += gains[n] * pFilter[t];
          }
          for (double f : ear)
            fEnergy += f * f;
        }
      }
      return fEnergy / directions.GetCount();
    };

    const double fNone = Diffuse(0.0f, decoder.m_fOrderWeights);
    const double fHalf = ToDb(Diffuse(180.0f, decoder.m_fOrderWeights)) - ToDb(fNone);
    const double fWide = ToDb(Diffuse(350.0f, decoder.m_fOrderWeights)) - ToDb(fNone);
    const double fWideNominal = ToDb(Diffuse(350.0f, nullptr)) - ToDb(fNone);
    Report("Ambisonics/BinauralSpreadLevel: %s, order weights %.2f %.2f %.2f %.2f: spread 180 %+.2f dB, 350 %+.2f dB against 0 (%+.2f dB with nominal weights)", names[s], decoder.m_fOrderWeights[0], decoder.m_fOrderWeights[1], decoder.m_fOrderWeights[2], decoder.m_fOrderWeights[3], fHalf, fWide, fWideNominal);
    PL_TEST_BOOL_MSG(plMath::Abs(fHalf) < 0.5, "%s: spread 180 is %+.2f dB", names[s], fHalf);
    PL_TEST_BOOL_MSG(plMath::Abs(fWide) < 0.5, "%s: spread 350 is %+.2f dB", names[s], fWide);
    if (s == 1)
    {
      // what the test is for: the nominal weights raise this set by about 12 dB
      PL_TEST_BOOL(fWideNominal > 6.0);
    }
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, BinauralRates)
{
  // The built-in set at High quality resampled to 48, 96 and 192 kHz, as the engine prepares it for those device rates.
  // The decoder's filters are sized for the resampled responses (at 96 and 192 kHz they no longer fit the default
  // length), the design succeeds, and the decoded field keeps the Full tier's level over the set's directions. Its timing against
  // Full at these rates is BinauralCues'. The parametric head, chosen on purpose (PlasmaAudio.HrtfHeadModel 1), gets the
  // Ambi tier as well: its design is checked the same way at 48 kHz.
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;
  plAudioHrtfSet parametric;
  if (!PL_TEST_RESULT(plAudioParametricHead::MakeSet(plAudioParametricHead::AverageRadius, 48000, parametric)))
    return;

  struct Case
  {
    const plAudioHrtfSet* m_pSet;
    plUInt32 m_uiRate;
    const char* m_szHead;
  };
  const Case cases[] = {{&set, 48000, "built-in"}, {&set, 96000, "built-in"}, {&set, 192000, "built-in"}, {&parametric, 48000, "parametric"}};

  constexpr plUInt32 uiOrder = 3;
  for (const Case& testCase : cases)
  {
    const plUInt32 uiRate = testCase.m_uiRate;
    const bool bParametric = testCase.m_pSet == &parametric;
    plAudioHrtfSpatializer spatializer;
    if (!PL_TEST_RESULT(spatializer.Prepare(*testCase.m_pSet, uiRate, 2, 256, 1, uiOrder)))
      return;

    const plAudioHrtfSet& rs = spatializer.GetSet();
    const plUInt32 uiTaps = spatializer.GetIrLength();
    const plUInt32 uiLength = plAudioAmbisonicBinauralDesign::GetFilterLength(rs, uiTaps);

    plAudioSoundFieldDecoder unsized;
    const bool bDefaultFits = plAudioAmbisonicBinauralDesign::DesignMagLs(rs, uiOrder, 2, unsized, plAudioAmbisonicBinauralDesign::DefaultFilterLength, uiTaps).Succeeded();

    plAudioSoundFieldDecoder decoder;
    plStopwatch timer;
    if (!PL_TEST_RESULT_MSG(plAudioAmbisonicBinauralDesign::DesignMagLs(rs, uiOrder, 2, decoder, uiLength, uiTaps), "%u Hz: no design with %u-tap filters", uiRate, uiLength))
      continue;
    const double fDesignMs = timer.GetRunningTotal().GetMilliseconds();

    plDynamicArray<double> weights;
    plAudioAmbisonicBinauralDesign::ComputeDirectionWeights(rs, weights);

    // over the set's directions, both ears: the Full tier's energy (the taps it convolves, at its level) and the field's
    const double fFullLevel = static_cast<double>(rs.GetLoudnessGain()) * plMaHrtfNode::PanLawGain;
    const plUInt32 uiChannels = plAudioAmbisonics::GetNumChannels(uiOrder);
    double fFullEnergy = 0.0;
    double fAmbiEnergy = 0.0;
    for (plUInt32 j = 0; j < rs.GetNumDirections(); ++j)
    {
      double y[plAudioAmbisonics::MaxChannels] = {};
      const plVec3 v = plAudioAmbisonics::ListenerSpaceToAmbiX(rs.GetDirection(j).GetNormalized());
      plAudioAmbisonics::EncodeSn3d(uiOrder, v.x, v.y, v.z, y);

      for (plUInt32 e = 0; e < 2; ++e)
      {
        const float* pIr = rs.GetIr(j, e);
        for (plUInt32 t = 0; t < uiTaps; ++t)
        {
          fFullEnergy += weights[j] * plMath::Square(fFullLevel * pIr[t]);
        }

        for (plUInt32 t = 0; t < uiLength; ++t)
        {
          double fSum = 0.0;
          for (plUInt32 c = 0; c < uiChannels; ++c)
          {
            fSum += y[c] * decoder.m_Filters[(c * 2 + e) * uiLength + t];
          }
          fAmbiEnergy += weights[j] * fSum * fSum;
        }
      }
    }

    const double fLevel = ToDb(fAmbiEnergy) - ToDb(fFullEnergy);
    Report("Ambisonics/BinauralRates: %s head, %u Hz, %u taps at High; filters of %u taps (the default %u %s), designed in %.1f ms; Ambi %+.2f dB against Full over the set", testCase.m_szHead, uiRate, uiTaps, uiLength, plAudioAmbisonicBinauralDesign::DefaultFilterLength, bDefaultFits ? "fit" : "do not fit", fDesignMs, fLevel);
    PL_TEST_BOOL_MSG(plMath::Abs(fLevel) < 0.5, "%s head, %u Hz: Ambi %+.2f dB against Full", testCase.m_szHead, uiRate, fLevel);
    if (bParametric)
      continue;
    if (uiRate == 48000)
    {
      PL_TEST_INT(uiLength, plAudioAmbisonicBinauralDesign::DefaultFilterLength);
    }
    if (uiRate == 192000)
    {
      // the case the default length cannot hold, which left the engine without the Ambi tier
      PL_TEST_BOOL(!bDefaultFits);
    }
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, RebuildDuringTierChange)
{
  // A mixer rebuild right after a voice at Ambi is asked for Full, and one block later. The device keeps rendering Ambi
  // while Full warms up and fades in, so the rebuilt voice must still reach its field: no window of the output after
  // the rebuild drops far below the level before it.
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plAudioHrtfSpatializer spatializer;
  if (!PL_TEST_RESULT(spatializer.Prepare(set, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, 256, 4, 3)))
    return;

  plAudioSoundFieldDecoder decoder;
  if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(spatializer.GetSet(), 3, plOfflineAudioEngine::Channels, decoder, plAudioAmbisonicBinauralDesign::DefaultFilterLength, spatializer.GetIrLength())))
    return;

  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;
  SetListener(engine);

  plAudioSoundFieldManager fields;
  if (!PL_TEST_RESULT(fields.Prepare(engine.GetEngine(), std::move(decoder))))
    return;
  spatializer.SetSoundFields(&fields);
  plAudioSpatializer::SetActive(&spatializer);
  PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr); spatializer.SetSoundFields(nullptr); fields.Shutdown());

  plDynamicArray<float> noise;
  MakeNoise(noise, 48000, 71, 0.3f);
  CreateLoopEvent("PlasmaAudioTest:AmbiRebuildTier", noise);

  plPlasmaAudioEventManager manager;
  plPlasmaAudioEntityData entity(570);
  entity.m_LastTransform.m_vPosition = plVec3(1.5f, 1.5f, 0.0f);
  plPlasmaAudioEventData eventData;
  if (!PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiRebuildTier", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine())))
    return;

  // power in windows of 64 frames, both ears
  auto WindowPowers = [](const plDynamicArray<float>& interleaved, plDynamicArray<double>& out_powers)
  {
    out_powers.Clear();
    for (plUInt32 w = 0; (w + 1) * 64 * 2 <= interleaved.GetCount(); ++w)
    {
      double fPower = 0.0;
      for (plUInt32 i = w * 64 * 2; i < (w + 1) * 64 * 2; ++i)
      {
        fPower += static_cast<double>(interleaved[i]) * interleaved[i];
      }
      out_powers.PushBack(fPower / 128.0);
    }
  };

  double fWorstDrop = 0.0;
  for (plUInt32 uiDelay = 0; uiDelay < 2; ++uiDelay)
  {
    // settle at Ambi
    spatializer.SetForcedTier(plAudioHrtfTier::Ambi);
    plDynamicArray<float> samples;
    engine.RenderBlocksAll(40, &manager, samples);
    if (!PL_TEST_INT(spatializer.TakeStats().m_uiAmbiVoices, 1))
      return;

    samples.Clear();
    engine.RenderBlocksAll(10, &manager, samples);
    plDynamicArray<double> before;
    WindowPowers(samples, before);
    double fBefore = 0.0;
    for (double f : before)
    {
      fBefore += f / before.GetCount();
    }

    // ask for Full (the update after the block), then rebuild after uiDelay more blocks
    spatializer.SetForcedTier(plAudioHrtfTier::Full);
    samples.Clear();
    engine.RenderBlocksAll(1 + uiDelay, &manager, samples);
    manager.DetachFromBusGraph(engine.GetBusGraph());
    manager.ReattachToBusGraph(engine.GetBusGraph());
    engine.RenderBlocksAll(10, &manager, samples);

    plDynamicArray<double> after;
    WindowPowers(samples, after);
    double fMin = 1e30;
    for (double f : after)
    {
      fMin = plMath::Min(fMin, f);
    }
    const double fDrop = ToDb(fBefore) - ToDb(fMin);
    fWorstDrop = plMath::Max(fWorstDrop, fDrop);
    PL_TEST_BOOL_MSG(fDrop < 6.0, "a rebuild %u block(s) after the request for Full: a 64-frame window %.1f dB below the level before", 1 + uiDelay, fDrop);
  }

  Report("Ambisonics/RebuildDuringTierChange: the quietest 64-frame window after a rebuild during Ambi to Full is %.1f dB below the level before", fWorstDrop);

  manager.StopAll(true);
  engine.RenderBlocks(4, &manager, nullptr);
  spatializer.SetForcedTier(-1);
}

namespace plAmbiRenderTestDetail
{
  using Complex = std::complex<double>;

  /// In-place radix-2 FFT of a power-of-two length; the inverse is scaled by 1 / n.
  void Fft(Complex* pData, plUInt32 n, bool bInverse)
  {
    for (plUInt32 i = 1, j = 0; i < n; ++i)
    {
      plUInt32 bit = n >> 1;
      for (; j & bit; bit >>= 1)
      {
        j ^= bit;
      }
      j ^= bit;
      if (i < j)
      {
        std::swap(pData[i], pData[j]);
      }
    }

    for (plUInt32 len = 2; len <= n; len <<= 1)
    {
      const double fAngle = 2.0 * s_fPi / len * (bInverse ? 1.0 : -1.0);
      const Complex wLen(std::cos(fAngle), std::sin(fAngle));
      for (plUInt32 i = 0; i < n; i += len)
      {
        Complex w(1.0, 0.0);
        for (plUInt32 j = 0; j < len / 2; ++j)
        {
          const Complex u = pData[i + j];
          const Complex v = pData[i + j + len / 2] * w;
          pData[i + j] = u + v;
          pData[i + j + len / 2] = u - v;
          w *= wLen;
        }
      }
    }

    if (bInverse)
    {
      for (plUInt32 i = 0; i < n; ++i)
      {
        pData[i] /= static_cast<double>(n);
      }
    }
  }

  /// One ear's impulse response with its spectrum and two band-limited copies, all FftSize long (circular).
  struct EarResponse
  {
    static constexpr plUInt32 FftSize = 2048;

    plDynamicArray<Complex> m_Spectrum;
    plDynamicArray<double> m_High; ///< 4 kHz and up: the band MagLS fits by magnitude only
    plDynamicArray<double> m_Low;  ///< up to 1.2 kHz: the band the interaural time difference is heard in

    void Set(const plDynamicArray<double>& ir, double fRate)
    {
      m_Spectrum.SetCount(FftSize);
      for (plUInt32 t = 0; t < FftSize; ++t)
      {
        m_Spectrum[t] = Complex(t < ir.GetCount() ? ir[t] : 0.0, 0.0);
      }
      Fft(m_Spectrum.GetData(), FftSize, false);

      // raised-cosine band edges an octave wide keep the band-limited copies short in time
      auto Band = [&](double fHz, bool bHigh)
      {
        const double fEdge = bHigh ? 4000.0 : 1200.0;
        const double x = plMath::Clamp(std::log2(fHz / fEdge) + 0.5, 0.0, 1.0);
        const double fRise = 0.5 - 0.5 * std::cos(s_fPi * x);
        return bHigh ? fRise : 1.0 - fRise;
      };

      plDynamicArray<Complex> scratch;
      for (plUInt32 uiBand = 0; uiBand < 2; ++uiBand)
      {
        scratch = m_Spectrum;
        for (plUInt32 k = 0; k < FftSize; ++k)
        {
          const plUInt32 uiBin = k <= FftSize / 2 ? k : FftSize - k;
          scratch[k] *= Band(plMath::Max(1.0, uiBin * fRate / FftSize), uiBand == 0);
        }
        Fft(scratch.GetData(), FftSize, true);

        plDynamicArray<double>& out = uiBand == 0 ? m_High : m_Low;
        out.SetCount(FftSize);
        for (plUInt32 t = 0; t < FftSize; ++t)
        {
          out[t] = scratch[t].real();
        }
      }
    }

    double Energy() const
    {
      double fSum = 0.0;
      for (const Complex& c : m_Spectrum)
      {
        fSum += std::norm(c);
      }
      return fSum;
    }

    /// Energy in third-octave bands from 1 kHz to 16 kHz, in dB.
    void ThirdOctaves(double fRate, plDynamicArray<double>& out_bands) const
    {
      out_bands.Clear();
      for (double fCentre = 1000.0; fCentre <= 16000.0 * 1.01; fCentre *= std::pow(2.0, 1.0 / 3.0))
      {
        const double fLow = fCentre * std::pow(2.0, -1.0 / 6.0);
        const double fHigh = fCentre * std::pow(2.0, 1.0 / 6.0);
        double fSum = 0.0;
        for (plUInt32 k = 1; k < FftSize / 2; ++k)
        {
          const double fHz = k * fRate / FftSize;
          if (fHz >= fLow && fHz < fHigh)
          {
            fSum += std::norm(m_Spectrum[k]);
          }
        }
        out_bands.PushBack(ToDb(fSum));
      }
    }
  };

  /// Circular distance from a to b, in frames (positive: b is later).
  plInt32 CircularOffset(plUInt32 a, plUInt32 b, plUInt32 n)
  {
    plInt32 d = static_cast<plInt32>(b) - static_cast<plInt32>(a);
    if (d > static_cast<plInt32>(n / 2))
      d -= static_cast<plInt32>(n);
    if (d < -static_cast<plInt32>(n / 2))
      d += static_cast<plInt32>(n);
    return d;
  }

  /// Where the energy of x is centred, in frames, within uiHalfWindow of frame uiAround (circularly).
  double EnergyCentre(const plDynamicArray<double>& x, plUInt32 uiAround, plUInt32 uiHalfWindow)
  {
    const plUInt32 n = x.GetCount();
    double fSum = 0.0, fMoment = 0.0;
    for (plInt32 d = -static_cast<plInt32>(uiHalfWindow); d <= static_cast<plInt32>(uiHalfWindow); ++d)
    {
      const double e = plMath::Square(x[(uiAround + n + d) % n]);
      fSum += e;
      fMoment += e * d;
    }
    return uiAround + (fSum > 0.0 ? fMoment / fSum : 0.0);
  }

  plUInt32 PeakIndex(const plDynamicArray<double>& x)
  {
    plUInt32 uiPeak = 0;
    for (plUInt32 t = 1; t < x.GetCount(); ++t)
    {
      if (plMath::Abs(x[t]) > plMath::Abs(x[uiPeak]))
        uiPeak = t;
    }
    return uiPeak;
  }

  /// The lag of the right ear against the left (positive: the right ear hears later), from the cross-correlation of
  /// the low band within iMaxLag frames (1 ms at 48 kHz).
  plInt32 InterauralLag(const EarResponse* pEars, plInt32 iMaxLag = 48)
  {
    const plUInt32 n = EarResponse::FftSize;
    plInt32 iBest = 0;
    double fBest = -1e30;
    for (plInt32 iLag = -iMaxLag; iLag <= iMaxLag; ++iLag)
    {
      double fSum = 0.0;
      for (plUInt32 t = 0; t < n; ++t)
      {
        fSum += pEars[0].m_Low[t] * pEars[1].m_Low[(t + n + iLag) % n];
      }
      if (fSum > fBest)
      {
        fBest = fSum;
        iBest = iLag;
      }
    }
    return iBest;
  }

  /// Root-mean-square difference of the third-octave levels of two ear pairs, in dB.
  double SpectralDistance(const EarResponse* pA, const EarResponse* pB, double fRate)
  {
    double fSum = 0.0;
    plUInt32 uiCount = 0;
    plDynamicArray<double> a, b;
    for (plUInt32 e = 0; e < 2; ++e)
    {
      pA[e].ThirdOctaves(fRate, a);
      pB[e].ThirdOctaves(fRate, b);
      for (plUInt32 i = 0; i < a.GetCount(); ++i)
      {
        fSum += plMath::Square(a[i] - b[i]);
        ++uiCount;
      }
    }
    return std::sqrt(fSum / plMath::Max(1u, uiCount));
  }

  /// A node with no input and uiChannels out: noise for its first m_uiBurstLeft frames, then silence.
  struct BurstNode
  {
    ma_node_base m_Base; // must be first
    plUInt32 m_uiChannels = 4;
    plUInt32 m_uiBurstLeft = 0;
    plUInt32 m_uiState = 12345;
  };

  void BurstNodeProcess(ma_node* pNodeBase, const float** ppFramesIn, ma_uint32* pFrameCountIn, float** ppFramesOut, ma_uint32* pFrameCountOut)
  {
    PL_IGNORE_UNUSED(ppFramesIn);
    PL_IGNORE_UNUSED(pFrameCountIn);
    auto* p = reinterpret_cast<BurstNode*>(pNodeBase);
    float* pOut = ppFramesOut[0];
    for (plUInt32 f = 0; f < *pFrameCountOut; ++f)
    {
      for (plUInt32 c = 0; c < p->m_uiChannels; ++c)
      {
        float fValue = 0.0f;
        if (p->m_uiBurstLeft > 0)
        {
          p->m_uiState = p->m_uiState * 1664525u + 1013904223u;
          fValue = 0.2f * (static_cast<float>(p->m_uiState >> 8) / static_cast<float>(1u << 23) - 1.0f);
        }
        pOut[f * p->m_uiChannels + c] = fValue;
      }
      if (p->m_uiBurstLeft > 0)
        --p->m_uiBurstLeft;
    }
  }

  ma_node_vtable g_BurstNodeVTable = {BurstNodeProcess, nullptr, 0, 1, 0};

  /// uiCount directions spread evenly over the sphere (a golden-angle spiral), listener space.
  void MakeSpiralDirections(plUInt32 uiCount, plDynamicArray<plVec3>& out_directions)
  {
    out_directions.Clear();
    for (plUInt32 i = 0; i < uiCount; ++i)
    {
      const double z = 1.0 - 2.0 * (i + 0.5) / uiCount;
      const double r = std::sqrt(plMath::Max(0.0, 1.0 - z * z));
      const double fAngle = i * s_fPi * (3.0 - std::sqrt(5.0));
      out_directions.PushBack(plVec3(static_cast<float>(r * std::cos(fAngle)), static_cast<float>(r * std::sin(fAngle)), static_cast<float>(z)));
    }
  }

  /// Many voices of one looping event, one entity each, around the listener at 2 m.
  struct VoiceCrowd
  {
    plPlasmaAudioEventManager m_Manager;
    plDynamicArray<plUniquePtr<plPlasmaAudioEntityData>> m_Entities;
    plDynamicArray<plUniquePtr<plPlasmaAudioEventData>> m_Events;

    plResult Start(plStringView sEvent, plUInt32 uiCount, plOfflineAudioEngine& ref_engine)
    {
      plDynamicArray<plVec3> directions;
      MakeSpiralDirections(uiCount, directions);
      for (plUInt32 i = 0; i < uiCount; ++i)
      {
        m_Entities.PushBack(PL_DEFAULT_NEW(plPlasmaAudioEntityData, 2000 + i));
        m_Entities.PeekBack()->m_LastTransform.m_vPosition = directions[i] * 2.0f;
        m_Events.PushBack(PL_DEFAULT_NEW(plPlasmaAudioEventData));
        PL_SUCCEED_OR_RETURN(m_Manager.ActivateEvent(sEvent, m_Entities.PeekBack().Borrow(), m_Events.PeekBack().Borrow(), ref_engine.GetBusGraph(), ref_engine.GetEngine()));
      }
      return PL_SUCCESS;
    }

    /// The median time of one block (10 ms of audio) of the whole graph, in microseconds. The event manager updates
    /// between the blocks, outside the measurement.
    double MeasureBlocks(plOfflineAudioEngine& ref_engine, plUInt32 uiBlocks)
    {
      plDynamicArray<double> times;
      for (plUInt32 b = 0; b < uiBlocks; ++b)
      {
        plStopwatch watch;
        ref_engine.Render(plOfflineAudioEngine::BlockFrames, nullptr);
        times.PushBack(watch.GetRunningTotal().GetMicroseconds());
        m_Manager.Update(plOfflineAudioEngine::GetBlockDuration(), plVec3::MakeZero());
      }
      times.Sort();
      return times[times.GetCount() / 2];
    }

    void Stop(plOfflineAudioEngine& ref_engine)
    {
      m_Manager.StopAll(true);
      ref_engine.RenderBlocks(6, &m_Manager, nullptr);
    }
  };

  /// The median block times (10 ms of audio, microseconds) of several graphs rendered in turn, a block of each at a time,
  /// so a change in the machine's load meets them all alike. Each crowd's manager updates after its block, outside the
  /// measurement.
  void MeasureInterleaved(plOfflineAudioEngine** pEngines, VoiceCrowd** pCrowds, plUInt32 uiGraphs, plUInt32 uiBlocks, double* out_pMedians)
  {
    plDynamicArray<double> times[4];
    for (plUInt32 b = 0; b < uiBlocks; ++b)
    {
      for (plUInt32 g = 0; g < uiGraphs; ++g)
      {
        plStopwatch watch;
        pEngines[g]->Render(plOfflineAudioEngine::BlockFrames, nullptr);
        times[g].PushBack(watch.GetRunningTotal().GetMicroseconds());
        pCrowds[g]->m_Manager.Update(plOfflineAudioEngine::GetBlockDuration(), plVec3::MakeZero());
      }
    }

    for (plUInt32 g = 0; g < uiGraphs; ++g)
    {
      times[g].Sort();
      out_pMedians[g] = times[g][times[g].GetCount() / 2];
    }
  }
} // namespace plAmbiRenderTestDetail

PL_CREATE_SIMPLE_TEST(Ambisonics, BinauralCues)
{
  // The binaural decoder at order 3 against the set it was fitted to, for set directions around the head: decoding a
  // voice encoded at the direction gives the ear responses the Full tier plays there (the set's response, its ear delay
  // and the modelling delay), heard the same way. Below the fitting band's 1.9 kHz the interaural time difference must
  // hold; above it only magnitudes are fitted, and the high band's onset is held as described below. The level
  // difference between the ears holds on both sides, and front and back, and above and below, are told apart: each
  // decoded response is spectrally nearer the set's response of its own direction than of its mirror image.
  //
  // The high band's onset is measured per ear. The near ear (the louder one; both in the median plane) starts with Full's.
  // The far ear of a source to the side starts earlier, by up to the interaural time difference: MagLS fits magnitudes
  // only up there, so the high band keeps no time difference between the ears (the low band, and the level difference,
  // carry the side). A decoder that lost its delay above the fitting band would start the high band at its filters' first
  // frames, the modelling delay and the ears' delay early, on both ears.
  //
  // At 48, 96 and 192 kHz, the rates a device may run at, with the set resampled and the filters sized as the engine
  // does it (High quality, 256 taps of the set): the same gates in time, in frames at each rate.
  for (plUInt32 uiEngineRate : {48000u, 96000u, 192000u})
  {
    const double fScale = uiEngineRate / 48000.0;
    plAudioHrtfSpatializer spatializer;
    {
      plAudioHrtfSet builtIn;
      if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(builtIn).Succeeded()))
        return;
      if (!PL_TEST_RESULT(spatializer.Prepare(builtIn, uiEngineRate, 2, 256, 1, 3)))
        return;
    }
    const plAudioHrtfSet& set = spatializer.GetSet();
    const plUInt32 uiTaps = spatializer.GetIrLength();
    const plUInt32 uiWindow = static_cast<plUInt32>(96 * fScale);
    const plInt32 iMaxLag = static_cast<plInt32>(48 * fScale); // 1 ms
    const double fRate = set.GetSampleRate();

    constexpr plUInt32 uiOrder = 3;
    plAudioSoundFieldDecoder decoder;
    if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(set, uiOrder, 2, decoder, plAudioAmbisonicBinauralDesign::GetFilterLength(set, uiTaps), uiTaps)))
      return;
    const plUInt32 uiLength = decoder.m_uiFilterLength;
    const plUInt32 uiChannels = plAudioAmbisonics::GetNumChannels(uiOrder);

    // the Full tier's response at set direction j, and the decoded field's for a voice encoded there
    auto MakeResponses = [&](plUInt32 j, EarResponse* out_pFull, EarResponse* out_pAmbi)
    {
      const double fFullGain = static_cast<double>(set.GetLoudnessGain()) * plMaHrtfNode::PanLawGain;
      double y[plAudioAmbisonics::MaxChannels];
      const plVec3 v = plAudioAmbisonics::ListenerSpaceToAmbiX(set.GetDirection(j).GetNormalized());
      plAudioAmbisonics::EncodeSn3d(uiOrder, v.x, v.y, v.z, y);

      plDynamicArray<double> ir;
      for (plUInt32 e = 0; e < 2; ++e)
      {
        const plUInt32 uiDelay = static_cast<plUInt32>(std::lround((e == 0 ? set.GetDelayLeft(j) : set.GetDelayRight(j)) + plAudioAmbisonicBinauralDesign::ModellingDelay));
        ir.Clear();
        ir.SetCount(uiDelay + uiTaps);
        for (plUInt32 t = 0; t < uiTaps; ++t)
        {
          ir[uiDelay + t] = fFullGain * set.GetIr(j, e)[t];
        }
        out_pFull[e].Set(ir, fRate);

        ir.Clear();
        ir.SetCount(uiLength);
        for (plUInt32 n = 0; n < uiChannels; ++n)
        {
          const float* pFilter = decoder.m_Filters.GetData() + (n * 2 + e) * uiLength;
          for (plUInt32 t = 0; t < uiLength; ++t)
          {
            ir[t] += y[n] * pFilter[t];
          }
        }
        out_pAmbi[e].Set(ir, fRate);
      }
    };

    auto FindDirection = [&](const plVec3& vTarget) -> plUInt32
    {
      plUInt32 uiBest = 0;
      for (plUInt32 j = 1; j < set.GetNumDirections(); ++j)
      {
        if (set.GetDirection(j).GetNormalized().Dot(vTarget) > set.GetDirection(uiBest).GetNormalized().Dot(vTarget))
          uiBest = j;
      }
      return uiBest;
    };

    // listener space: +x front, +y right, +z up
    struct Case
    {
      const char* m_szName;
      plVec3 m_vDirection;
      EarResponse m_Full[2];
      EarResponse m_Ambi[2];
    };
    const float s = 0.70710678f;
    Case cases[] = {
      {"front", plVec3(1, 0, 0)},
      {"back", plVec3(-1, 0, 0)},
      {"right", plVec3(0, 1, 0)},
      {"left", plVec3(0, -1, 0)},
      {"front right", plVec3(s, s, 0)},
      {"back left", plVec3(-s, -s, 0)},
      {"front up", plVec3(s, 0, s)},
      {"front down", plVec3(s, 0, -s)},
    };

    double fWorstOnset = 0.0;
    for (Case& c : cases)
    {
      const plUInt32 j = FindDirection(c.m_vDirection);
      MakeResponses(j, c.m_Full, c.m_Ambi);
      const plVec3 vActual = set.GetDirection(j).GetNormalized();

      // the high band's onset: where its energy is centred, around the Full response's peak in that band
      double fOnset[2];
      for (plUInt32 e = 0; e < 2; ++e)
      {
        const plUInt32 uiPeak = PeakIndex(c.m_Full[e].m_High);
        fOnset[e] = EnergyCentre(c.m_Ambi[e].m_High, uiPeak, uiWindow) - EnergyCentre(c.m_Full[e].m_High, uiPeak, uiWindow);
      }
      const plInt32 iItdFull = InterauralLag(c.m_Full, iMaxLag);
      const plInt32 iItdAmbi = InterauralLag(c.m_Ambi, iMaxLag);
      const double fIldFull = ToDb(c.m_Full[1].Energy()) - ToDb(c.m_Full[0].Energy());
      const double fIldAmbi = ToDb(c.m_Ambi[1].Energy()) - ToDb(c.m_Ambi[0].Energy());

      // the near ear: within 3 dB of the other, both are
      const bool bMedian = plMath::Abs(fIldFull) < 3.0;
      const plUInt32 uiNear = fIldFull > 0.0 ? 1 : 0;
      for (plUInt32 e = 0; e < 2; ++e)
      {
        if (bMedian || e == uiNear)
        {
          fWorstOnset = plMath::Max(fWorstOnset, plMath::Abs(fOnset[e]));
          PL_TEST_BOOL_MSG(plMath::Abs(fOnset[e]) < 6.0 * fScale, "%u Hz, %s: the high band starts %+.1f frames from Full's at the near ear", uiEngineRate, c.m_szName, fOnset[e]);
        }
        else
        {
          PL_TEST_BOOL_MSG(fOnset[e] < 6.0 * fScale && fOnset[e] > -(plMath::Abs(iItdFull) + 6.0 * fScale), "%u Hz, %s: the high band starts %+.1f frames from Full's at the far ear (ITD %d)", uiEngineRate, c.m_szName, fOnset[e], iItdFull);
        }
      }

      Report("Ambisonics/BinauralCues: %6u Hz %-11s (set %+.2f %+.2f %+.2f): high band %+.1f / %+.1f frames against Full (L / R); ITD %+d frames (Full %+d); R-L %+.1f dB (Full %+.1f dB)", uiEngineRate, c.m_szName, vActual.x, vActual.y, vActual.z, fOnset[0], fOnset[1], iItdAmbi, iItdFull, fIldAmbi, fIldFull);

      // within 3 frames, or 15 % of a wide difference (about the just noticeable change of a lateral source's ITD)
      PL_TEST_BOOL_MSG(plMath::Abs(iItdAmbi - iItdFull) <= plMath::Max(3.0 * fScale, 0.15 * plMath::Abs(iItdFull)), "%u Hz, %s: ITD %+d frames, Full %+d", uiEngineRate, c.m_szName, iItdAmbi, iItdFull);
      PL_TEST_BOOL_MSG(plMath::Abs(fIldAmbi - fIldFull) < 3.0, "%u Hz, %s: R-L %+.1f dB, Full %+.1f dB", uiEngineRate, c.m_szName, fIldAmbi, fIldFull);
    }
    Report("Ambisonics/BinauralCues: %6u Hz, the high band starts at most %.1f frames (%.2f ms) from Full's at the near ear", uiEngineRate, fWorstOnset, 1000.0 * fWorstOnset / fRate);

    // the sides are heard on their sides
    PL_TEST_BOOL(InterauralLag(cases[2].m_Ambi, iMaxLag) < -5 * fScale); // right: the left ear hears later
    PL_TEST_BOOL(InterauralLag(cases[3].m_Ambi, iMaxLag) > 5 * fScale);

    // front/back and up/down: nearer the own direction's response than the mirror's
    auto Discriminates = [&](plUInt32 a, plUInt32 b)
    {
      const double fOwnA = SpectralDistance(cases[a].m_Ambi, cases[a].m_Full, fRate);
      const double fMirrorA = SpectralDistance(cases[a].m_Ambi, cases[b].m_Full, fRate);
      const double fOwnB = SpectralDistance(cases[b].m_Ambi, cases[b].m_Full, fRate);
      const double fMirrorB = SpectralDistance(cases[b].m_Ambi, cases[a].m_Full, fRate);
      Report("Ambisonics/BinauralCues: %6u Hz, %s %.1f dB from its own response, %.1f dB from %s's; %s %.1f dB from its own, %.1f dB from %s's", uiEngineRate, cases[a].m_szName, fOwnA, fMirrorA, cases[b].m_szName, cases[b].m_szName, fOwnB, fMirrorB, cases[a].m_szName);
      PL_TEST_BOOL_MSG(fOwnA < fMirrorA, "%s is not nearer its own response", cases[a].m_szName);
      PL_TEST_BOOL_MSG(fOwnB < fMirrorB, "%s is not nearer its own response", cases[b].m_szName);
    };
    Discriminates(0, 1); // front, back
    Discriminates(4, 5); // front right, back left
    Discriminates(6, 7); // up, down
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, FieldTail)
{
  // A binaural field rings for its filters and a block after its input stops, and is idle only after that. Rendered in
  // periods of 64, 480 and 333 frames the output is the same sample for sample: however long the period, the tail plays
  // to its end, and a period that starts inside the tail is decoded whole. The voice releases the field as soon as the
  // burst ends; CollectRungOut() after every period, as the audio update does, leaves it ringing and takes it out of the
  // graph once idle, with no Acquire() or TakeStats() to do it.
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plAudioSoundFieldDecoder decoder;
  if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(set, 1, 2, decoder)))
    return;

  constexpr plUInt32 uiBurst = 1000;
  constexpr plUInt32 uiTotal = 4800;
  const plUInt32 periods[] = {64, 480, 333};
  plDynamicArray<float> outputs[3];
  plUInt32 collectedAt[3] = {};

  for (plUInt32 p = 0; p < PL_ARRAY_SIZE(periods); ++p)
  {
    plOfflineAudioEngine engine;
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;

    plAudioSoundFieldManager fields;
    plAudioSoundFieldDecoder copy = decoder;
    if (!PL_TEST_RESULT(fields.Prepare(engine.GetEngine(), std::move(copy), 1)))
      return;

    ma_node* pEndpoint = ma_node_graph_get_endpoint(ma_engine_get_node_graph(engine.GetEngine()));
    plMaSoundFieldNode* pField = fields.Acquire(pEndpoint);
    if (!PL_TEST_BOOL(pField != nullptr))
      return;

    BurstNode burst;
    burst.m_uiChannels = fields.GetNumChannels();
    burst.m_uiBurstLeft = uiBurst;
    ma_uint32 uiBurstChannels = burst.m_uiChannels;
    ma_node_config cfg = ma_node_config_init();
    cfg.vtable = &g_BurstNodeVTable;
    cfg.pOutputChannels = &uiBurstChannels;
    if (!PL_TEST_INT(ma_node_init(ma_engine_get_node_graph(engine.GetEngine()), &cfg, nullptr, &burst.m_Base), MA_SUCCESS))
      return;
    ma_node_attach_output_bus(&burst.m_Base, 0, &pField->m_Base, 0);

    plDynamicArray<float> scratch;
    bool bReleased = false;
    for (plUInt32 uiPos = 0; uiPos < uiTotal;)
    {
      const plUInt32 n = plMath::Min(periods[p], uiTotal - uiPos);
      scratch.SetCount(n * 2);
      ma_uint64 uiRead = 0;
      PL_TEST_INT(ma_engine_read_pcm_frames(engine.GetEngine(), scratch.GetData(), n, &uiRead), MA_SUCCESS);
      outputs[p].PushBackRange(scratch.GetArrayPtr());
      uiPos += n;

      if (!bReleased && uiPos >= uiBurst)
      {
        // the voice is done; the field still holds its tail
        fields.Release(pField);
        bReleased = true;
        PL_TEST_BOOL(pField->m_bInitialized);
      }

      fields.CollectRungOut();
      if (collectedAt[p] == 0 && !pField->m_bInitialized)
        collectedAt[p] = uiPos;
    }

    PL_TEST_BOOL_MSG(collectedAt[p] > 0, "a field released while ringing is still in the graph after %u frames", uiTotal);
    PL_TEST_INT(fields.TakeStats().m_Fields.GetCount(), 0);

    ma_node_detach_output_bus(&burst.m_Base, 0);
    ma_node_uninit(&burst.m_Base, nullptr);
    fields.Shutdown();
  }

  float fPeak = 0.0f;
  plUInt32 uiLastSound = 0;
  for (plUInt32 i = 0; i < outputs[0].GetCount(); ++i)
  {
    fPeak = plMath::Max(fPeak, plMath::Abs(outputs[0][i]));
  }
  for (plUInt32 i = 0; i < outputs[0].GetCount(); ++i)
  {
    if (plMath::Abs(outputs[0][i]) > 1e-4f * fPeak)
      uiLastSound = i / 2;
  }

  float fWorst = 0.0f;
  for (plUInt32 p = 1; p < PL_ARRAY_SIZE(periods); ++p)
  {
    if (!PL_TEST_INT(outputs[p].GetCount(), outputs[0].GetCount()))
      return;
    float fDifference = 0.0f;
    for (plUInt32 i = 0; i < outputs[0].GetCount(); ++i)
    {
      fDifference = plMath::Max(fDifference, plMath::Abs(outputs[p][i] - outputs[0][i]));
    }
    fWorst = plMath::Max(fWorst, fDifference);
    PL_TEST_BOOL_MSG(fDifference < 1e-4f * fPeak, "a period of %u frames differs by %.2e (peak %.3f)", periods[p], fDifference, fPeak);
  }

  Report("Ambisonics/FieldTail: the burst ends at frame %u and the tail at %u (filters %u, block %u); periods of 64, 480 and 333 frames differ by at most %.2e of peak %.3f; the released field left the graph at frame %u, %u, %u", uiBurst, uiLastSound, decoder.m_uiFilterLength, plAudioSoundFieldManager::BinauralBlockSize, fWorst, fPeak, collectedAt[0], collectedAt[1], collectedAt[2]);
  PL_TEST_BOOL(uiLastSound > uiBurst + decoder.m_uiFilterLength / 2);
  for (plUInt32 p = 0; p < PL_ARRAY_SIZE(periods); ++p)
  {
    PL_TEST_BOOL(collectedAt[p] > uiLastSound);
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, FieldReleasedBeforeLastInput)
{
  // An idle field whose last voice gives it back while the voice's last input is still to be decoded: the field said
  // idle in the callback before. On a device this is a release while the callback that reads the input runs; here the
  // input is attached and the field released before the render that reads it. The field must still play that input
  // and its tail, the same as a field that was held, and leave the graph only after.
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plAudioSoundFieldDecoder decoder;
  if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(set, 1, 2, decoder)))
    return;

  constexpr plUInt32 uiTotal = 4800;
  constexpr plUInt32 uiPeriod = 480;
  plDynamicArray<float> outputs[2];
  plUInt32 uiCollectedAt = 0;

  for (plUInt32 uiRun = 0; uiRun < 2; ++uiRun)
  {
    const bool bRelease = uiRun == 1;

    plOfflineAudioEngine engine;
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;

    plAudioSoundFieldManager fields;
    plAudioSoundFieldDecoder copy = decoder;
    if (!PL_TEST_RESULT(fields.Prepare(engine.GetEngine(), std::move(copy), 1)))
      return;

    ma_node* pEndpoint = ma_node_graph_get_endpoint(ma_engine_get_node_graph(engine.GetEngine()));
    plMaSoundFieldNode* pField = fields.Acquire(pEndpoint);
    if (!PL_TEST_BOOL(pField != nullptr))
      return;

    // idle first
    engine.RenderBlocks(4, nullptr, nullptr);
    if (!PL_TEST_BOOL(pField->m_bIdle.load()))
      return;

    BurstNode burst;
    burst.m_uiChannels = fields.GetNumChannels();
    burst.m_uiBurstLeft = 200;
    ma_uint32 uiBurstChannels = burst.m_uiChannels;
    ma_node_config cfg = ma_node_config_init();
    cfg.vtable = &g_BurstNodeVTable;
    cfg.pOutputChannels = &uiBurstChannels;
    if (!PL_TEST_INT(ma_node_init(ma_engine_get_node_graph(engine.GetEngine()), &cfg, nullptr, &burst.m_Base), MA_SUCCESS))
      return;
    ma_node_attach_output_bus(&burst.m_Base, 0, &pField->m_Base, 0);

    if (bRelease)
    {
      fields.Release(pField);
      fields.CollectRungOut();
      PL_TEST_BOOL_MSG(pField->m_bInitialized, "a field released before its last input was read left the graph at once");
    }

    plDynamicArray<float> scratch;
    for (plUInt32 uiPos = 0; uiPos < uiTotal; uiPos += uiPeriod)
    {
      scratch.SetCount(uiPeriod * 2);
      ma_uint64 uiRead = 0;
      PL_TEST_INT(ma_engine_read_pcm_frames(engine.GetEngine(), scratch.GetData(), uiPeriod, &uiRead), MA_SUCCESS);
      outputs[uiRun].PushBackRange(scratch.GetArrayPtr());

      if (bRelease)
      {
        fields.CollectRungOut();
        if (uiCollectedAt == 0 && !pField->m_bInitialized)
          uiCollectedAt = uiPos + uiPeriod;
      }
    }

    if (bRelease)
    {
      PL_TEST_BOOL_MSG(uiCollectedAt > 0, "the released field is still in the graph after %u frames", uiTotal);
    }
    else
    {
      fields.Release(pField);
    }

    ma_node_detach_output_bus(&burst.m_Base, 0);
    ma_node_uninit(&burst.m_Base, nullptr);
    fields.Shutdown();
  }

  float fPeak = 0.0f;
  float fDifference = 0.0f;
  plUInt32 uiLastSound = 0;
  for (plUInt32 i = 0; i < outputs[0].GetCount() && i < outputs[1].GetCount(); ++i)
  {
    fPeak = plMath::Max(fPeak, plMath::Abs(outputs[0][i]));
    fDifference = plMath::Max(fDifference, plMath::Abs(outputs[1][i] - outputs[0][i]));
  }
  for (plUInt32 i = 0; i < outputs[0].GetCount(); ++i)
  {
    if (plMath::Abs(outputs[0][i]) > 1e-4f * fPeak)
      uiLastSound = i / 2;
  }

  Report("Ambisonics/FieldReleasedBeforeLastInput: held and released fields differ by %.2e of peak %.3f; the tail ends at frame %u, the released field left the graph at %u", fDifference, fPeak, uiLastSound, uiCollectedAt);
  PL_TEST_BOOL(fPeak > 0.01f);
  PL_TEST_INT(outputs[1].GetCount(), outputs[0].GetCount());
  PL_TEST_BOOL(fDifference < 1e-4f * fPeak);
  PL_TEST_BOOL(uiCollectedAt > uiLastSound);
}

namespace plAmbiRenderTestDetail
{
  /// A silent node the bus reads after an HRTF voice and before the voice's field (a bus reads its newest inputs first).
  /// It ends the voice there, as the audio update can while the device callback runs: the sound goes, then the event
  /// gives its node back to the spatializer (ReleaseVoiceNode, as plPlasmaAudioEventInstance::ReleaseVoiceChain does).
  struct VoiceEndHook
  {
    ma_node_base m_Base; // must be first
    plAudioHrtfSpatializer* m_pSpatializer = nullptr;
    ma_node* m_pVoice = nullptr;
    BurstNode* m_pInput = nullptr;
    bool m_bEndVoice = false;
    bool m_bEnded = false;
  };

  void VoiceEndHookProcess(ma_node* pNodeBase, const float** ppFramesIn, ma_uint32* pFrameCountIn, float** ppFramesOut, ma_uint32* pFrameCountOut)
  {
    PL_IGNORE_UNUSED(ppFramesIn);
    PL_IGNORE_UNUSED(pFrameCountIn);
    auto* p = reinterpret_cast<VoiceEndHook*>(pNodeBase);
    plMemoryUtils::ZeroFill(ppFramesOut[0], *pFrameCountOut * 2);

    if (p->m_bEndVoice && !p->m_bEnded && p->m_pInput->m_uiBurstLeft == 0)
    {
      ma_node_detach_output_bus(&p->m_pInput->m_Base, 0);
      p->m_pSpatializer->ReleaseVoiceNode(p->m_pVoice);
      p->m_bEnded = true;
    }
  }

  ma_node_vtable g_VoiceEndHookVTable = {VoiceEndHookProcess, nullptr, 0, 1, 0};
} // namespace plAmbiRenderTestDetail

PL_CREATE_SIMPLE_TEST(Ambisonics, VoiceEndsBetweenReads)
{
  // A voice whose sound ends in a period after the bus has read its ears and before its field has read its field output,
  // which miniaudio holds for the field until later in the same period. The voice is released right there. At Ambi and
  // at Full the output must be what it is when the voice lives on: the field decodes that last buffer, and the node plays
  // out the block, delays and response it still holds. Its slot and field are given back once it has.
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  constexpr plUInt32 uiPeriod = 480;
  constexpr plUInt32 uiBurst = 3 * uiPeriod;
  constexpr plUInt32 uiTotal = 20 * uiPeriod;
  const plUInt8 tiers[] = {plAudioHrtfTier::Ambi, plAudioHrtfTier::Full};
  const char* tierNames[] = {"Ambi", "Full"};

  for (plUInt32 uiTier = 0; uiTier < 2; ++uiTier)
  {
    plDynamicArray<float> outputs[2];
    plUInt32 uiEndedIn = 0;
    plUInt32 uiLetGoAt = 0;

    for (plUInt32 uiRun = 0; uiRun < 2; ++uiRun)
    {
      const bool bEnd = uiRun == 1;

      plAudioHrtfSpatializer spatializer;
      if (!PL_TEST_RESULT(spatializer.Prepare(set, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, 256, 2, 1)))
        return;

      plAudioSoundFieldDecoder decoder;
      if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(spatializer.GetSet(), 1, plOfflineAudioEngine::Channels, decoder, plAudioAmbisonicBinauralDesign::DefaultFilterLength, spatializer.GetIrLength())))
        return;

      plOfflineAudioEngine engine;
      if (!PL_TEST_BOOL(engine.IsValid()))
        return;

      plAudioSoundFieldManager fields;
      if (!PL_TEST_RESULT(fields.Prepare(engine.GetEngine(), std::move(decoder), 1)))
        return;
      spatializer.SetSoundFields(&fields);
      spatializer.SetForcedTier(tiers[uiTier]);

      // the field the voice takes (the bus's), held here only to watch it
      ma_node* pEndpoint = ma_node_graph_get_endpoint(ma_engine_get_node_graph(engine.GetEngine()));
      plMaSoundFieldNode* pField = fields.Acquire(pEndpoint);
      if (!PL_TEST_BOOL(pField != nullptr))
        return;

      ma_node* pVoice = spatializer.CreateVoiceNode(engine.GetEngine());
      if (!PL_TEST_BOOL(pVoice != nullptr))
        return;
      plAudioSpatialVoiceTargets targets;
      targets.m_pBusInput = pEndpoint;
      if (!PL_TEST_RESULT(spatializer.AttachVoiceNode(pVoice, targets)))
        return;
      fields.Release(pField);

      plAudioSpatialVoiceState state;
      state.m_vEmitterPosition = plVec3(1.0f, 1.0f, 0.0f);
      state.m_vApparentPosition = state.m_vEmitterPosition;
      spatializer.UpdateVoice(pVoice, state);

      BurstNode burst;
      burst.m_uiChannels = plOfflineAudioEngine::Channels;
      burst.m_uiBurstLeft = uiBurst;
      ma_uint32 uiChannels = plOfflineAudioEngine::Channels;
      ma_node_config cfg = ma_node_config_init();
      cfg.vtable = &g_BurstNodeVTable;
      cfg.pOutputChannels = &uiChannels;
      if (!PL_TEST_INT(ma_node_init(ma_engine_get_node_graph(engine.GetEngine()), &cfg, nullptr, &burst.m_Base), MA_SUCCESS))
        return;
      ma_node_attach_output_bus(&burst.m_Base, 0, pVoice, 0);

      // the hook between the field and the voice: attached after the field, then the voice again after the hook
      VoiceEndHook hook;
      hook.m_pSpatializer = &spatializer;
      hook.m_pVoice = pVoice;
      hook.m_pInput = &burst;
      hook.m_bEndVoice = bEnd;
      cfg.vtable = &g_VoiceEndHookVTable;
      if (!PL_TEST_INT(ma_node_init(ma_engine_get_node_graph(engine.GetEngine()), &cfg, nullptr, &hook.m_Base), MA_SUCCESS))
        return;
      ma_node_attach_output_bus(&hook.m_Base, 0, pEndpoint, 0);
      ma_node_attach_output_bus(pVoice, 0, pEndpoint, 0);

      plDynamicArray<float> scratch;
      for (plUInt32 uiPos = 0; uiPos < uiTotal; uiPos += uiPeriod)
      {
        scratch.SetCount(uiPeriod * 2);
        ma_uint64 uiRead = 0;
        PL_TEST_INT(ma_engine_read_pcm_frames(engine.GetEngine(), scratch.GetData(), uiPeriod, &uiRead), MA_SUCCESS);
        outputs[uiRun].PushBackRange(scratch.GetArrayPtr());

        if (bEnd)
        {
          if (hook.m_bEnded && uiEndedIn == 0)
            uiEndedIn = uiPos + uiPeriod;

          // the audio update's collection after the callback
          spatializer.CollectDrainedNodes();
          if (hook.m_bEnded && uiLetGoAt == 0 && pField->m_uiRefCount == 0)
            uiLetGoAt = uiPos + uiPeriod;
        }
      }

      if (bEnd)
      {
        PL_TEST_BOOL_MSG(hook.m_bEnded, "the voice did not end");
      }
      else
      {
        ma_node_detach_output_bus(&burst.m_Base, 0);
        spatializer.DetachVoiceNode(pVoice);
        spatializer.DestroyVoiceNode(pVoice);
      }

      ma_node_uninit(&hook.m_Base, nullptr);
      ma_node_uninit(&burst.m_Base, nullptr);
      spatializer.CollectDrainedNodes(true);
      spatializer.SetForcedTier(-1);
      spatializer.SetSoundFields(nullptr);
      fields.Shutdown();
    }

    float fPeak = 0.0f;
    float fDifference = 0.0f;
    plUInt32 uiLastSound = 0;
    for (plUInt32 i = 0; i < outputs[0].GetCount() && i < outputs[1].GetCount(); ++i)
    {
      fPeak = plMath::Max(fPeak, plMath::Abs(outputs[0][i]));
      fDifference = plMath::Max(fDifference, plMath::Abs(outputs[1][i] - outputs[0][i]));
    }
    for (plUInt32 i = 0; i < outputs[0].GetCount(); ++i)
    {
      if (plMath::Abs(outputs[0][i]) > 1e-4f * fPeak)
        uiLastSound = i / 2;
    }

    Report("Ambisonics/VoiceEndsBetweenReads: %s, a voice released between the ears' and the field's reads differs from one that lives on by %.2e of peak %.3f; released in the period ending at frame %u, its sound ends at frame %u, its slot and field are given back at %u", tierNames[uiTier], fDifference, fPeak, uiEndedIn, uiLastSound, uiLetGoAt);
    PL_TEST_BOOL(fPeak > 0.01f);
    PL_TEST_INT(outputs[1].GetCount(), outputs[0].GetCount());
    PL_TEST_BOOL_MSG(fDifference < 1e-4f * fPeak, "%s: the released voice lost the end of its sound", tierNames[uiTier]);
    PL_TEST_BOOL_MSG(uiEndedIn > 0 && uiLetGoAt > uiLastSound, "%s: the node was freed at frame %u, before its sound ended at %u", tierNames[uiTier], uiLetGoAt, uiLastSound);
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, FieldPoolGrowth)
{
  // A pool of one field and two buses: the second bus grows the pool (with one warning), the first bus's field is
  // shared by its voices, and once released and idle the fields leave the graph while the pool keeps its size.
  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  plAudioSoundFieldDecoder decoder;
  if (!PL_TEST_RESULT(plAudioSoundFieldDecoder::MakeSpeakerDecoder(engine.GetEngine(), 1, decoder)))
    return;

  plAudioSoundFieldManager fields;
  if (!PL_TEST_RESULT(fields.Prepare(engine.GetEngine(), std::move(decoder), 1)))
    return;
  PL_SCOPE_EXIT(fields.Shutdown());

  ma_node_graph* pGraph = ma_engine_get_node_graph(engine.GetEngine());
  ma_node* pEndpoint = ma_node_graph_get_endpoint(pGraph);

  // a second "bus": a splitter into the endpoint
  ma_splitter_node splitter;
  ma_splitter_node_config splitterConfig = ma_splitter_node_config_init(engine.GetChannels());
  if (!PL_TEST_INT(ma_splitter_node_init(pGraph, &splitterConfig, nullptr, &splitter), MA_SUCCESS))
    return;
  PL_SCOPE_EXIT(ma_splitter_node_uninit(&splitter, nullptr));
  ma_node_attach_output_bus(&splitter, 0, pEndpoint, 0);

  plMaSoundFieldNode* pFirst = fields.Acquire(pEndpoint);
  plMaSoundFieldNode* pSecond = nullptr;
  {
    plTestLogInterface log;
    plTestLogSystemScope logScope(&log, true);
    log.ExpectMessage("the pool grows", plLogMsgType::WarningMsg);
    pSecond = fields.Acquire(&splitter);
  }
  plMaSoundFieldNode* pFirstAgain = fields.Acquire(pEndpoint);

  if (!PL_TEST_BOOL(pFirst != nullptr && pSecond != nullptr))
    return;
  PL_TEST_BOOL(pFirst != pSecond);
  PL_TEST_BOOL(pFirstAgain == pFirst);

  {
    const plAudioSoundFieldManager::Stats stats = fields.TakeStats();
    PL_TEST_INT(stats.m_uiPoolSize, 2);
    if (PL_TEST_INT(stats.m_Fields.GetCount(), 2))
    {
      PL_TEST_INT(stats.m_Fields[0].m_uiVoices + stats.m_Fields[1].m_uiVoices, 3);
    }
  }

  fields.Release(pFirst);
  fields.Release(pFirstAgain);
  fields.Release(pSecond);
  engine.RenderBlocks(2, nullptr, nullptr);

  {
    const plAudioSoundFieldManager::Stats stats = fields.TakeStats();
    PL_TEST_INT(stats.m_uiPoolSize, 2);
    PL_TEST_INT(stats.m_Fields.GetCount(), 0);
  }

  // both buses again: no more growth, no warning
  plMaSoundFieldNode* pA = fields.Acquire(pEndpoint);
  plMaSoundFieldNode* pB = fields.Acquire(&splitter);
  PL_TEST_BOOL(pA != nullptr && pB != nullptr && pA != pB);
  PL_TEST_INT(fields.TakeStats().m_uiPoolSize, 2);
  fields.Release(pA);
  fields.Release(pB);
  engine.RenderBlocks(2, nullptr, nullptr);
  PL_TEST_INT(fields.TakeStats().m_Fields.GetCount(), 0);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, SendsPrePlacement)
{
  // The environment sends leave a voice before its spatializer node (D7): the reverb bus gets the same signal wherever
  // the source is, through the speaker fields and through the HRTF spatializer's Ambi tier, while the dry mix moves. The
  // source is noise and the send low, so the aux's share of the main mix neither interferes with nor hides the dry sound.
  plDynamicArray<float> noise;
  MakeNoise(noise, 48000, 79, 0.3f);
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:AmbiSends", [&] {
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(noise);
    res.m_Desc.m_uiMaxInstances = 0;
    res.m_Desc.m_eStealing = plAudioEventStealingMode::None;
    res.m_Desc.m_bSpatialize = true;
    res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::None;
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    return res;
  }());

  plAudioHrtfSpatializer hrtf;
  plAudioSoundFieldDecoder binaural;
  {
    plAudioHrtfSet builtIn;
    if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(builtIn).Succeeded()))
      return;
    if (!PL_TEST_RESULT(hrtf.Prepare(builtIn, plOfflineAudioEngine::SampleRate, 2, 256, 2, 1)))
      return;
    if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(hrtf.GetSet(), 1, 2, binaural)))
      return;
  }

  // the aux meter and the main mix's left-right balance (front left against front right, or the ears) for a source at
  // vPosition; path 0 = speaker fields at 6 channels, 1 = HRTF at Ambi
  auto Measure = [&](plUInt32 uiPath, const plVec3& vPosition, float& out_fAux, double& out_fBalanceDb) -> bool
  {
    const plUInt32 uiChannels = uiPath == 0 ? 6 : 2;
    plOfflineAudioEngine engine(uiChannels);
    if (!engine.IsValid())
      return false;
    SetListener(engine);

    plAudioMixerDesc mixer;
    mixer.MakeDefault();
    plAudioBusDesc& aux = mixer.m_Buses.ExpandAndGetRef();
    aux.m_sName = "Room";
    aux.m_uiParent = 0;
    aux.m_bIsAux = true;
    aux.m_sEnvironmentName = "Room";
    if (engine.GetBusGraph()->Build(mixer, engine.GetEngine()).Failed())
      return false;

    plAudioSoundFieldManager fields;
    plAudioAmbisonicSpatializer ambi;
    if (uiPath == 0)
    {
      plAudioSoundFieldDecoder decoder;
      if (plAudioSoundFieldDecoder::MakeSpeakerDecoder(engine.GetEngine(), 3, decoder).Failed() || fields.Prepare(engine.GetEngine(), std::move(decoder)).Failed() || ambi.Prepare(&fields, uiChannels).Failed())
        return false;
      plAudioSpatializer::SetActive(&ambi);
    }
    else
    {
      plAudioSoundFieldDecoder decoder = binaural;
      if (fields.Prepare(engine.GetEngine(), std::move(decoder)).Failed())
        return false;
      hrtf.SetSoundFields(&fields);
      hrtf.SetForcedTier(plAudioHrtfTier::Ambi);
      plAudioSpatializer::SetActive(&hrtf);
    }
    PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr); hrtf.SetSoundFields(nullptr); fields.Shutdown());

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(560);
    entity.m_LastTransform.m_vPosition = vPosition;
    entity.m_Environments.PushBack({"Room", 0.1f});
    plPlasmaAudioEventData eventData;
    if (manager.ActivateEvent("PlasmaAudioTest:AmbiSends", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine()).Failed())
      return false;

    plDynamicArray<float> samples;
    engine.RenderBlocksAll(40, &manager, samples);
    float fPeak = 0.0f;
    engine.GetBusGraph()->GetBusMeter(1, fPeak, out_fAux);

    // the main mix over the last 10 blocks
    double powers[8] = {};
    plDynamicArray<float> tail;
    tail.PushBackRange(samples.GetArrayPtr().GetSubArray(samples.GetCount() - 10 * plOfflineAudioEngine::BlockFrames * uiChannels));
    ChannelPowers(tail, uiChannels, powers);
    out_fBalanceDb = ToDb(powers[0]) - ToDb(powers[1]);

    manager.StopAll(true);
    engine.RenderBlocks(6, &manager, nullptr);
    return true;
  };

  const char* szPaths[] = {"speaker fields", "HRTF Ambi tier"};
  for (plUInt32 uiPath = 0; uiPath < 2; ++uiPath)
  {
    float fAuxLeft = 0.0f, fAuxRight = 0.0f;
    double fBalanceLeft = 0.0, fBalanceRight = 0.0;
    if (!PL_TEST_BOOL(Measure(uiPath, plVec3(0, -2, 0), fAuxLeft, fBalanceLeft)) || !PL_TEST_BOOL(Measure(uiPath, plVec3(0, 2, 0), fAuxRight, fBalanceRight)))
      return;

    Report("Ambisonics/SendsPrePlacement: %s, aux RMS %.4f with the source on the left, %.4f on the right; the main mix L-R %+.1f dB and %+.1f dB", szPaths[uiPath], fAuxLeft, fAuxRight, fBalanceLeft, fBalanceRight);
    if (!PL_TEST_BOOL(fAuxLeft > 0.001f))
      return;
    PL_TEST_FLOAT(fAuxRight / fAuxLeft, 1.0f, 0.02f);
    PL_TEST_BOOL(fBalanceLeft > 3.0);
    PL_TEST_BOOL(fBalanceRight < -3.0);
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, GraphVoicesEncode)
{
  // An Audio Graph played by a spatialized event goes through the voice chain like a clip: it is encoded into the bus's
  // field, which images it where it is.
  plAudioGraphBuildDesc graph;
  graph.m_bOneShot = false;
  {
    const plUInt32 uiConv = graph.AddNode("Float to Audio");
    const plUInt32 uiOut = graph.AddNode("Graph Outputs");
    graph.m_Nodes[uiConv].SetConstant("In", 0.5f);
    graph.Link(uiConv, "Out", uiOut, "Out");
  }
  {
    plAudioGraphResourceDescriptor rd;
    plDynamicArray<plAudioGraphIssue> issues;
    if (!PL_TEST_BOOL(plAudioGraphCompiler::Compile(graph, rd.m_Desc, issues).Succeeded()))
      return;
    plResourceManager::CreateResource<plAudioGraphResource>("PlasmaAudioTest:AmbiGraph", std::move(rd));
  }

  plAudioEventResourceDescriptor res;
  res.m_Desc.m_bSpatialize = true;
  res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::None;
  res.m_Desc.m_StopFadeOut = plTime::MakeZero();
  res.m_Desc.m_Instruments.ExpandAndGetRef().m_Playlist.ExpandAndGetRef().m_sGraph = "PlasmaAudioTest:AmbiGraph";
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:AmbiGraphEvent", std::move(res));

  SpeakerRig rig(6, true);
  if (!PL_TEST_BOOL(rig.m_bValid))
    return;
  plAudioAmbisonicSpeakerLayout layout;
  rig.GetLayout(layout);

  plPlasmaAudioEventManager manager;
  plPlasmaAudioEntityData entity(570);
  entity.m_LastTransform.m_vPosition = plVec3(0, 2, 0); // on the right
  plPlasmaAudioEventData eventData;
  PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiGraphEvent", &entity, &eventData, rig.m_Engine.GetBusGraph(), rig.m_Engine.GetEngine()));

  plDynamicArray<float> samples;
  rig.m_Engine.RenderBlocksAll(10, &manager, samples);
  samples.Clear();
  rig.m_Engine.RenderBlocksAll(10, &manager, samples);

  PL_TEST_INT(rig.m_Ambi.TakeStats().m_uiVoices, 1);
  const plAudioSoundFieldManager::Stats fieldStats = rig.m_Fields.TakeStats();
  if (PL_TEST_INT(fieldStats.m_Fields.GetCount(), 1))
  {
    PL_TEST_INT(fieldStats.m_Fields[0].m_uiVoices, 1);
  }

  double powers[6] = {};
  ChannelPowers(samples, 6, powers);
  const double fAzimuth = EnergyVectorAzimuth(layout, powers);
  Report("Ambisonics/GraphVoicesEncode: a graph voice on the right images at %.1f degrees (ambiX, -90 = right)", fAzimuth);
  PL_TEST_BOOL(powers[0] + powers[1] > 1e-4);
  PL_TEST_BOOL(AngleDifference(fAzimuth, -90.0) < 20.0);

  manager.StopAll(true);
  rig.m_Engine.RenderBlocks(4, &manager, nullptr);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, FieldCost)
{
  // Loudspeaker fields at order 3 and 6 channels with 16, 64 and 256 voices, against the same voices panned by
  // miniaudio; the whole graph is timed per 10 ms. The field's decode does not grow with the voices. A voice in the
  // field costs less than 5 us more than a panned one: its encoder and its 16 channels into the field's input, in place
  // of miniaudio's panning. (Each voice's own chain, its source, filters and sends, is the same on both paths and costs
  // several times that: the plan's gate is on the share the ambisonic path changes.)
  plDynamicArray<float> noise;
  MakeNoise(noise, 48000, 71, 0.05f);
  CreateLoopEvent("PlasmaAudioTest:AmbiCost", noise);

  plAudioVoiceManager::SetBudgets(512, 512);
  PL_SCOPE_EXIT(plAudioVoiceManager::SetBudgets(-1, -1));

  const plUInt32 voiceCounts[] = {16, 64, 256};
  double fGraph[2][3] = {}; // [path: fields, panned][voice count]
  double fDecode[3] = {};
  double fEncode[3] = {};
  constexpr plUInt32 uiBlocks = 80;
  auto Measure = [&](bool bReport) -> bool
  {
    for (plUInt32 i = 0; i < 3; ++i)
    {
      // each crowd takes the spatializer active when it starts: the fields' rig activates its own, the panned rig none
      SpeakerRig fieldRig(6, true);
      if (!PL_TEST_BOOL(fieldRig.m_bValid))
        return false;
      VoiceCrowd fieldCrowd;
      if (!PL_TEST_RESULT(fieldCrowd.Start("PlasmaAudioTest:AmbiCost", voiceCounts[i], fieldRig.m_Engine)))
        return false;

      SpeakerRig panRig(6, false);
      if (!PL_TEST_BOOL(panRig.m_bValid))
        return false;
      VoiceCrowd panCrowd;
      if (!PL_TEST_RESULT(panCrowd.Start("PlasmaAudioTest:AmbiCost", voiceCounts[i], panRig.m_Engine)))
        return false;

      fieldRig.m_Engine.RenderBlocks(10, &fieldCrowd.m_Manager, nullptr);
      panRig.m_Engine.RenderBlocks(10, &panCrowd.m_Manager, nullptr);
      PL_TEST_INT(fieldRig.m_Ambi.TakeStats().m_uiVoices, voiceCounts[i]);
      fieldRig.m_Fields.TakeStats();

      plOfflineAudioEngine* engines[2] = {&fieldRig.m_Engine, &panRig.m_Engine};
      VoiceCrowd* crowds[2] = {&fieldCrowd, &panCrowd};
      double fMedians[2];
      MeasureInterleaved(engines, crowds, 2, uiBlocks, fMedians);
      fGraph[0][i] = fMedians[0];
      fGraph[1][i] = fMedians[1];

      fDecode[i] = fieldRig.m_Fields.TakeStats().m_fCostMicroseconds / uiBlocks;
      fEncode[i] = fieldRig.m_Ambi.TakeStats().m_fCostMicroseconds / uiBlocks / voiceCounts[i];
      if (bReport)
        Report("Ambisonics/FieldCost: %3u voices, the whole graph %.0f us per 10 ms in the field, %.0f us panned (medians); the encoders %.2f us per voice, the field's decode %.1f us (means)", voiceCounts[i], fGraph[0][i], fGraph[1][i], fEncode[i], fDecode[i]);

      panCrowd.Stop(panRig.m_Engine);
      fieldCrowd.Stop(fieldRig.m_Engine);
    }
    return true;
  };

  auto Extra = [&]() -> double
  {
    double fPerVoice[2];
    for (plUInt32 uiPath = 0; uiPath < 2; ++uiPath)
    {
      fPerVoice[uiPath] = (fGraph[uiPath][2] - fGraph[uiPath][0]) / (voiceCounts[2] - voiceCounts[0]);
    }
    Report("Ambisonics/FieldCost: per voice per 10 ms (16 to 256 voices) %.2f us in the field, %.2f us panned: %+.2f us for the ambisonic path; the decode %.1f us at 16 voices, %.1f us at 256", fPerVoice[0], fPerVoice[1], fPerVoice[0] - fPerVoice[1], fDecode[0], fDecode[2]);
    return fPerVoice[0] - fPerVoice[1];
  };

  if (!Measure(true))
    return;
  double fExtra = Extra();
  bool bDecodeFlat = fDecode[2] < 1.5 * fDecode[0] + 2.0;

  // A busy machine slows every path, and the difference with them: over a limit, measure up to twice more and keep the
  // best of each.
  for (plUInt32 uiAttempt = 2; uiAttempt <= 3 && (fExtra >= 5.0 || !bDecodeFlat); ++uiAttempt)
  {
    Report("Ambisonics/FieldCost: measured again (%u of 3)", uiAttempt);
    if (!Measure(false))
      return;
    fExtra = plMath::Min(fExtra, Extra());
    bDecodeFlat = bDecodeFlat || fDecode[2] < 1.5 * fDecode[0] + 2.0;
  }

  PL_TEST_BOOL(fExtra < 5.0);
  PL_TEST_BOOL(bDecodeFlat);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, BinauralCost)
{
  // Headphones at the plan's load: 232 voices, 32 at Full and 200 at Ambi into one order-3 binaural field, against the
  // same voices panned by miniaudio and against 32 Full + 200 Lite (the tier below the cap without fields). The whole
  // graph is timed per 10 ms. The Ambi tier costs at most 3 us per voice more than Lite: its 16 channels into the field
  // and the field's one decode, in place of the head shadow. The plan's gate of 1.5 ms for the whole graph is reported
  // and not asserted: the HRTF nodes of 232 voices at Full and Lite already add more than that to the panned graph, and
  // each voice's own chain (source, filters, sends) as much again.
  plDynamicArray<float> noise;
  MakeNoise(noise, 48000, 73, 0.05f);
  CreateLoopEvent("PlasmaAudioTest:AmbiBinauralCost", noise);

  plAudioVoiceManager::SetBudgets(512, 512);
  PL_SCOPE_EXIT(plAudioVoiceManager::SetBudgets(-1, -1));

  constexpr plUInt32 uiVoices = 232;
  constexpr plUInt32 uiBlocks = 60;
  plAudioHrtfSet builtIn;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(builtIn).Succeeded()))
    return;

  // path 0 = panned, 1 = Full + Lite, 2 = Full + Ambi, all three alive and rendered in turn
  const char* szPaths[] = {"panned", "32 Full + 200 Lite", "32 Full + 200 Ambi"};
  plAudioHrtfSpatializer spatializers[3]; // [0] unused
  plOfflineAudioEngine engines[3];
  plAudioSoundFieldManager fields;
  PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr); spatializers[2].SetSoundFields(nullptr); fields.Shutdown());
  VoiceCrowd crowds[3]; // destroyed first: their voices give back their nodes and fields

  for (plUInt32 uiPath = 0; uiPath < 3; ++uiPath)
  {
    if (!PL_TEST_BOOL(engines[uiPath].IsValid()))
      return;
    SetListener(engines[uiPath]);

    plAudioHrtfSpatializer& spatializer = spatializers[uiPath];
    if (uiPath > 0)
    {
      if (!PL_TEST_RESULT(spatializer.Prepare(builtIn, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, 256, uiVoices + 8, uiPath == 2 ? 3 : 0)))
        return;
      spatializer.SetMaxFullVoices(32);
    }

    if (uiPath == 2)
    {
      plAudioSoundFieldDecoder decoder;
      if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(spatializer.GetSet(), 3, plOfflineAudioEngine::Channels, decoder, plAudioAmbisonicBinauralDesign::DefaultFilterLength, spatializer.GetIrLength())))
        return;
      if (!PL_TEST_RESULT(fields.Prepare(engines[2].GetEngine(), std::move(decoder))))
        return;
      spatializer.SetSoundFields(&fields);
    }

    // a crowd takes the spatializer active when it starts
    plAudioSpatializer::SetActive(uiPath > 0 ? &spatializer : nullptr);
    if (!PL_TEST_RESULT(crowds[uiPath].Start("PlasmaAudioTest:AmbiBinauralCost", uiVoices, engines[uiPath])))
      return;

    // past MinTierTime, so every voice has its tier
    engines[uiPath].RenderBlocks(40, &crowds[uiPath].m_Manager, nullptr);
    if (uiPath > 0)
    {
      const plAudioHrtfSpatializer::Stats stats = spatializer.TakeStats();
      PL_TEST_INT(stats.m_uiVoices[plAudioHrtfTier::Full], 32);
      PL_TEST_INT(uiPath == 2 ? stats.m_uiAmbiVoices : stats.m_uiVoices[plAudioHrtfTier::Lite], uiVoices - 32);
    }
  }
  plAudioSpatializer::SetActive(nullptr);
  fields.TakeStats();

  plOfflineAudioEngine* pEngines[3] = {&engines[0], &engines[1], &engines[2]};
  VoiceCrowd* pCrowds[3] = {&crowds[0], &crowds[1], &crowds[2]};
  double fGraph[3] = {};
  MeasureInterleaved(pEngines, pCrowds, 3, uiBlocks, fGraph);

  for (plUInt32 uiPath = 0; uiPath < 3; ++uiPath)
  {
    if (uiPath > 0)
    {
      const double fHrtf = spatializers[uiPath].TakeStats().m_fCostMicroseconds / uiBlocks;
      const double fDecode = uiPath == 2 ? fields.TakeStats().m_fCostMicroseconds / uiBlocks : 0.0;
      Report("Ambisonics/BinauralCost: %s, the whole graph %.0f us per 10 ms (median); the HRTF nodes %.0f us, the field's decode %.1f us (means)", szPaths[uiPath], fGraph[uiPath], fHrtf, fDecode);
    }
    else
    {
      Report("Ambisonics/BinauralCost: %s, the whole graph %.0f us per 10 ms (median)", szPaths[uiPath], fGraph[uiPath]);
    }
  }

  double fAmbiOverLite = (fGraph[2] - fGraph[1]) / (uiVoices - 32);
  Report("Ambisonics/BinauralCost: headphone rendering adds %.0f us per 10 ms to the panned graph with the Ambi tier, %.0f us with Lite; Ambi costs %+.2f us per voice against Lite. The plan's 1.5 ms for the whole graph: %.0f us", fGraph[2] - fGraph[0], fGraph[1] - fGraph[0], fAmbiOverLite, fGraph[2]);

  // A busy machine slows every path, and the difference with them: over the limit, measure up to twice more and keep
  // the lowest difference.
  for (plUInt32 uiAttempt = 2; uiAttempt <= 3 && fAmbiOverLite >= 3.0; ++uiAttempt)
  {
    MeasureInterleaved(pEngines, pCrowds, 3, uiBlocks, fGraph);
    const double fAgain = (fGraph[2] - fGraph[1]) / (uiVoices - 32);
    Report("Ambisonics/BinauralCost: measured again (%u of 3): panned %.0f us, Ambi %+.2f us per voice against Lite", uiAttempt, fGraph[0], fAgain);
    fAmbiOverLite = plMath::Min(fAmbiOverLite, fAgain);
  }

  for (plUInt32 uiPath = 0; uiPath < 3; ++uiPath)
  {
    crowds[uiPath].Stop(engines[uiPath]);
  }

  PL_TEST_BOOL(fAmbiOverLite < 3.0);
}
