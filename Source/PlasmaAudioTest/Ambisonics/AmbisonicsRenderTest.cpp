#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Foundation/Time/Stopwatch.h>
#include <Foundation/Types/ScopeExit.h>
#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/Dsp/AudioMimoConvolver.h>
#include <PlasmaAudioPlugin/MiniAudioAtlData.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicBinauralDesign.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicDecoderDesign.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicSpatializer.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioSoundField.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfBaker.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSpatializer.h>
#include <PlasmaAudioTest/Harness/OfflineAudio.h>
#include <PlasmaAudioTest/Spatial/HrtfTestUtils.h>

#include <cmath>

// Ambisonic voices through the engine: the MIMO convolver against direct convolution, loudspeaker sound fields at 2, 4,
// 6 and 8 channels (as loud as miniaudio's panning, pointing at the source, no clicks while a source moves, mode and
// order switches, no allocations), and the binaural Ambi tier of the HRTF spatializer (ear cues, loudness against Full,
// tier crossfades). The test group is created in AmbisonicsMathTest.cpp.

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
    PL_TEST_BOOL_MSG(plMath::Abs(fLevelDifference) < 1.0, "%u ch: fields %+.2f dB against panning", uiChannels, fLevelDifference);
    if (uiChannels >= 4)
    {
      PL_TEST_BOOL_MSG(fRipple < 4.0, "%u ch: horizon ripple %.2f dB", uiChannels, fRipple);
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

  auto Switch = [&](auto change)
  {
    manager.DetachForDeviceRecovery();
    change();
    PL_TEST_RESULT(manager.RestoreAfterDeviceRecovery(rig.m_Engine.GetEngine()));

    plDynamicArray<float> after;
    rig.m_Engine.RenderBlocksAll(10, &manager, after);
    PL_TEST_INT(CountDropouts(after, 6, 2 * plOfflineAudioEngine::BlockFrames), 0);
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

  PL_TEST_BOOL(manager.IsEventPlaying(&eventData));
  manager.StopAll(true);
  rig.m_Engine.RenderBlocks(4, &manager, nullptr);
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
  if (!PL_TEST_RESULT(plAudioAmbisonicBinauralDesign::DesignMagLs(spatializer.GetSet(), 3, plOfflineAudioEngine::Channels, decoder)))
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

    if (t == 1)
    {
      const plAudioHrtfSpatializer::Stats stats = spatializer.TakeStats();
      PL_TEST_INT(stats.m_uiVoices[plAudioHrtfTier::Ambi], 1);
      const plAudioSoundFieldManager::Stats fieldStats = fields.TakeStats();
      PL_TEST_BOOL(fieldStats.m_bBinaural);
      if (PL_TEST_INT(fieldStats.m_Fields.GetCount(), 1))
      {
        PL_TEST_INT(fieldStats.m_Fields[0].m_uiVoices, 1);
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
  PL_TEST_BOOL(plMath::Abs(fLevel) < 1.0);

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
  PL_TEST_INT(stats.m_uiVoices[0] + stats.m_uiVoices[1] + stats.m_uiVoices[2] + stats.m_uiVoices[3], 0);
  PL_TEST_INT(fields.TakeStats().m_Fields.GetCount(), 0);
}
