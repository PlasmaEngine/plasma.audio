#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Foundation/Configuration/CVar.h>
#include <Foundation/IO/ChunkStream.h>
#include <Foundation/IO/MemoryStream.h>
#include <PlasmaAudioPlugin/Platform/AudioPlatformConfig.h>
#include <PlasmaAudioPlugin/Profiling/AudioProfilingSnapshot.h>
#include <Foundation/Time/Stopwatch.h>
#include <Foundation/Types/ScopeExit.h>
#include <Foundation/Types/UniquePtr.h>
#include <PlasmaAudioPlugin/MiniAudioAtlData.h>
#include <PlasmaAudioPlugin/MiniAudioSingleton.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfNode.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSpatializer.h>
#include <PlasmaAudioPlugin/Spatial/AudioOrbitTest.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfBaker.h>
#include <PlasmaAudioPlugin/Spatial/AudioParametricHead.h>
#include <PlasmaAudioPlugin/Spatial/AudioSafetyLimiter.h>
#include <PlasmaAudioTest/Harness/OfflineAudio.h>
#include <PlasmaAudioTest/Spatial/HrtfTestUtils.h>

#include <cmath>

// The HRTF voice node and spatializer: what the ears hear from each side, front against back, no clicks while a source
// moves or changes tier, the spread, no allocations, the tier ranking, the switch between headphones and speakers and
// the cost per voice.
PL_CREATE_SIMPLE_TEST_GROUP(Hrtf);

namespace
{
  constexpr plUInt32 s_uiRate = 48000;

  void HrtfReport(const char* szFormat, ...)
  {
    va_list args;
    va_start(args, szFormat);
    char szText[1024];
    vsnprintf(szText, sizeof(szText), szFormat, args);
    va_end(args);
    plTestFramework::Output(plTestOutput::Message, "%s", szText);
  }

  plVec3 Direction(float fAzimuthDeg, float fElevationDeg = 0.0f)
  {
    // listener space: +x forward, +y right, +z up; azimuth turns to the right
    const float fAz = plAngle::MakeFromDegree(fAzimuthDeg).GetRadian();
    const float fEl = plAngle::MakeFromDegree(fElevationDeg).GetRadian();
    return plVec3(std::cos(fEl) * std::cos(fAz), std::cos(fEl) * std::sin(fAz), std::sin(fEl));
  }

  /// Pink noise (Paul Kellet's filter on white noise), deterministic.
  void MakePinkNoise(plDynamicArray<float>& out_samples, plUInt32 uiCount, plUInt32 uiSeed)
  {
    out_samples.SetCountUninitialized(uiCount);
    plUInt32 uiState = uiSeed * 747796405u + 2891336453u;
    float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    for (plUInt32 i = 0; i < uiCount; ++i)
    {
      uiState = uiState * 1664525u + 1013904223u;
      const float w = static_cast<float>(uiState >> 8) / static_cast<float>(1u << 23) - 1.0f;
      b0 = 0.99886f * b0 + w * 0.0555179f;
      b1 = 0.99332f * b1 + w * 0.0750759f;
      b2 = 0.96900f * b2 + w * 0.1538520f;
      b3 = 0.86650f * b3 + w * 0.3104856f;
      b4 = 0.55000f * b4 + w * 0.5329522f;
      b5 = -0.7616f * b5 - w * 0.0168980f;
      out_samples[i] = 0.11f * (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362f);
      b6 = w * 0.115926f;
    }
  }

  void MakeWhiteNoise(plDynamicArray<float>& out_samples, plUInt32 uiCount, plUInt32 uiSeed)
  {
    out_samples.SetCountUninitialized(uiCount);
    plUInt32 uiState = uiSeed * 747796405u + 2891336453u;
    for (plUInt32 i = 0; i < uiCount; ++i)
    {
      uiState = uiState * 1664525u + 1013904223u;
      out_samples[i] = 0.3f * (static_cast<float>(uiState >> 8) / static_cast<float>(1u << 23) - 1.0f);
    }
  }

  /// Fourth-order low pass (two Butterworth biquads), for the interaural delay below 1.5 kHz.
  void LowPass(const plDynamicArray<float>& in, plDynamicArray<float>& out_samples, double fHz)
  {
    const double w = 2.0 * plMath::Pi<double>() * fHz / s_uiRate;
    const double alpha = std::sin(w) / (2.0 * 0.70710678);
    const double a0 = 1.0 + alpha;
    const double b0 = (1.0 - std::cos(w)) / 2.0 / a0, b1 = (1.0 - std::cos(w)) / a0, b2 = b0;
    const double a1 = -2.0 * std::cos(w) / a0, a2 = (1.0 - alpha) / a0;

    out_samples = in;
    for (plUInt32 uiPass = 0; uiPass < 2; ++uiPass)
    {
      double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
      for (float& f : out_samples)
      {
        const double x = f;
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        f = static_cast<float>(y);
      }
    }
  }

  void MakeSine(plDynamicArray<float>& out_samples, plUInt32 uiCount, float fHz, float fAmplitude)
  {
    out_samples.SetCountUninitialized(uiCount);
    for (plUInt32 i = 0; i < uiCount; ++i)
      out_samples[i] = fAmplitude * static_cast<float>(std::sin(2.0 * plMath::Pi<double>() * fHz * i / s_uiRate));
  }

  double Rms(const plDynamicArray<float>& samples, plUInt32 uiBegin, plUInt32 uiEnd)
  {
    double fSum = 0.0;
    for (plUInt32 i = uiBegin; i < uiEnd; ++i)
      fSum += static_cast<double>(samples[i]) * samples[i];
    return std::sqrt(fSum / plMath::Max(1u, uiEnd - uiBegin));
  }

  /// Normalized cross-correlation of the ears over lags of +-uiMaxLag frames: the lag where the right ear best matches
  /// the left one (positive = the right ear later) and the largest |correlation|.
  void CrossCorrelate(const plDynamicArray<float>& left, const plDynamicArray<float>& right, plUInt32 uiBegin, plUInt32 uiEnd, plInt32 iMaxLag, plInt32& out_iLag, double& out_fCoherence)
  {
    const double fNorm = std::sqrt(Rms(left, uiBegin, uiEnd) * Rms(left, uiBegin, uiEnd) * Rms(right, uiBegin, uiEnd) * Rms(right, uiBegin, uiEnd)) * (uiEnd - uiBegin);
    double fBest = -1e30;
    out_fCoherence = 0.0;
    out_iLag = 0;
    for (plInt32 iLag = -iMaxLag; iLag <= iMaxLag; ++iLag)
    {
      double fSum = 0.0;
      for (plUInt32 i = uiBegin; i < uiEnd; ++i)
      {
        const plInt32 j = static_cast<plInt32>(i) + iLag;
        if (j >= 0 && j < static_cast<plInt32>(right.GetCount()))
          fSum += static_cast<double>(left[i]) * right[j];
      }
      const double fCorr = fNorm > 0.0 ? fSum / fNorm : 0.0;
      if (fCorr > fBest)
      {
        fBest = fCorr;
        out_iLag = iLag;
      }
      out_fCoherence = plMath::Max(out_fCoherence, plMath::Abs(fCorr));
    }
  }

  /// Magnitude in dB of samples[uiBegin, uiEnd) at fHz (direct DFT).
  double MagnitudeDb(const plDynamicArray<float>& samples, plUInt32 uiBegin, plUInt32 uiEnd, double fHz)
  {
    double re = 0.0, im = 0.0;
    for (plUInt32 i = uiBegin; i < uiEnd; ++i)
    {
      const double fPhase = 2.0 * plMath::Pi<double>() * fHz * (i - uiBegin) / s_uiRate;
      re += samples[i] * std::cos(fPhase);
      im -= samples[i] * std::sin(fPhase);
    }
    return 10.0 * std::log10(re * re + im * im + 1e-30);
  }

  /// A prepared node driven by hand: mono in (copied to both input channels), the ears out.
  struct NodeRig
  {
    plMaHrtfNode m_Node;
    plDynamicArray<float> m_In;
    plDynamicArray<float> m_Out;

    bool Prepare(const plAudioHrtfSet& set, plUInt32 uiIrLength = 256)
    {
      return plMiniAudioHrtf::PrepareNode(&m_Node, &set, uiIrLength, 2).Succeeded();
    }

    ~NodeRig() { plMiniAudioHrtf::FreeNode(&m_Node); }

    void SetPlacement(const plVec3& vDirection, float fDistance = 2.0f, float fSpread = 0.0f)
    {
      m_Node.m_fDirectionX.store(vDirection.x);
      m_Node.m_fDirectionY.store(vDirection.y);
      m_Node.m_fDirectionZ.store(vDirection.z);
      m_Node.m_fDistance.store(fDistance);
      m_Node.m_fSpread.store(fSpread);
    }

    void SetTier(plAudioHrtfTier::Enum tier) { m_Node.m_uiRequestedTier.store(static_cast<plUInt8>(tier)); }

    /// Processes mono[uiBegin, uiBegin + uiFrames) and appends the ears.
    void Process(const plDynamicArray<float>& mono, plUInt32 uiBegin, plUInt32 uiFrames, plDynamicArray<float>& ref_left, plDynamicArray<float>& ref_right)
    {
      m_In.SetCountUninitialized(uiFrames * 2);
      m_Out.SetCountUninitialized(uiFrames * 2);
      for (plUInt32 i = 0; i < uiFrames; ++i)
        m_In[2 * i] = m_In[2 * i + 1] = mono[uiBegin + i];

      plMiniAudioHrtf::ProcessNode(&m_Node, m_In.GetData(), m_Out.GetData(), uiFrames);

      for (plUInt32 i = 0; i < uiFrames; ++i)
      {
        ref_left.PushBack(m_Out[2 * i]);
        ref_right.PushBack(m_Out[2 * i + 1]);
      }
    }

    /// Renders the whole signal from one direction in miniaudio-like chunks.
    void Render(const plDynamicArray<float>& mono, const plVec3& vDirection, plDynamicArray<float>& out_left, plDynamicArray<float>& out_right, float fSpread = 0.0f, float fDistance = 2.0f)
    {
      plMiniAudioHrtf::ResetNode(&m_Node);
      SetPlacement(vDirection, fDistance, fSpread);
      out_left.Clear();
      out_right.Clear();
      plUInt32 uiPos = 0;
      for (plUInt32 uiChunk = 0; uiPos < mono.GetCount(); ++uiChunk)
      {
        const plUInt32 n = plMath::Min(mono.GetCount() - uiPos, 441u + (uiChunk % 3) * 37u);
        Process(mono, uiPos, n, out_left, out_right);
        uiPos += n;
      }
    }
  };

  plUInt64 HrtfDefaultAllocations()
  {
    return plFoundation::GetDefaultAllocator()->GetStats().m_uiNumAllocations;
  }
} // namespace

PL_CREATE_SIMPLE_TEST(Hrtf, Lateralisation)
{
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  NodeRig rig;
  if (!PL_TEST_BOOL(rig.Prepare(set)))
    return;

  // The level difference is measured on white noise: pink noise has most of its energy below 1 kHz, where a head
  // barely shadows, and gives about 6 dB. The delay is measured below 1.5 kHz, where it is what the ear uses; the
  // whole band gives about 0.8 ms because the far ear's response is slower at high frequencies.
  plDynamicArray<float> pink, white, left, right, lowLeft, lowRight;
  MakePinkNoise(pink, s_uiRate, 7);
  MakeWhiteNoise(white, s_uiRate, 8);

  for (float fAzimuth : {90.0f, -90.0f})
  {
    const plUInt32 uiBegin = 2400;

    rig.Render(white, Direction(fAzimuth), left, right);
    const double fIldDb = 20.0 * std::log10(Rms(right, uiBegin, left.GetCount()) / Rms(left, uiBegin, left.GetCount()));

    rig.Render(pink, Direction(fAzimuth), left, right);
    const double fPinkIldDb = 20.0 * std::log10(Rms(right, uiBegin, left.GetCount()) / Rms(left, uiBegin, left.GetCount()));

    LowPass(left, lowLeft, 1500.0);
    LowPass(right, lowRight, 1500.0);
    plInt32 iLag = 0;
    double fCoherence = 0.0;
    CrossCorrelate(lowLeft, lowRight, uiBegin, left.GetCount() - 100, 60, iLag, fCoherence);
    const double fItdMs = 1000.0 * iLag / s_uiRate;

    HrtfReport("Hrtf/Lateralisation: %+.0f deg: right - left %+.1f dB (white noise), %+.1f dB (pink noise); right ear %+.3f ms later below 1.5 kHz", fAzimuth, fIldDb, fPinkIldDb, fItdMs);

    // a source on the right is louder and earlier at the right ear, and mirrored on the left
    const double fSide = fAzimuth > 0.0f ? 1.0 : -1.0;
    PL_TEST_BOOL(fIldDb * fSide >= 8.0);
    PL_TEST_BOOL(-fItdMs * fSide >= 0.55 && -fItdMs * fSide <= 0.75);
  }
}

PL_CREATE_SIMPLE_TEST(Hrtf, FrontBackAndHeight)
{
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  NodeRig rig;
  if (!PL_TEST_BOOL(rig.Prepare(set)))
    return;

  plDynamicArray<float> noise;
  MakePinkNoise(noise, s_uiRate, 11);

  // the ear's response to an impulse from a direction, after the node's latency
  auto Response = [&](const plVec3& vDirection, plDynamicArray<float>& out_left, plDynamicArray<float>& out_right)
  {
    plDynamicArray<float> impulse;
    impulse.SetCount(2048);
    impulse[0] = 1.0f;
    rig.Render(impulse, vDirection, out_left, out_right);
  };

  // the mean difference of two ears' spectra between 4 and 16 kHz, in dB
  auto SpectralDistance = [&](const plDynamicArray<float>& a, const plDynamicArray<float>& b) -> double
  {
    double fSum = 0.0;
    plUInt32 uiBands = 0;
    for (double fHz = 4000.0; fHz <= 16000.0; fHz += 250.0, ++uiBands)
      fSum += plMath::Abs(MagnitudeDb(a, 0, 1024, fHz) - MagnitudeDb(b, 0, 1024, fHz));
    return fSum / uiBands;
  };

  // front and back: about the same level at both ears, a different spectrum above 4 kHz
  plDynamicArray<float> left, right;
  double fIldDb[2];
  for (plUInt32 i = 0; i < 2; ++i)
  {
    rig.Render(noise, Direction(i == 0 ? 0.0f : 180.0f), left, right);
    fIldDb[i] = 20.0 * std::log10(Rms(right, 2400, left.GetCount()) / Rms(left, 2400, left.GetCount()));
  }

  plDynamicArray<float> frontLeft, frontRight, backLeft, backRight, upLeft, upRight, downLeft, downRight;
  Response(Direction(0.0f), frontLeft, frontRight);
  Response(Direction(180.0f), backLeft, backRight);
  Response(Direction(0.0f, 60.0f), upLeft, upRight);
  Response(Direction(0.0f, -40.0f), downLeft, downRight);

  const double fFrontBack = SpectralDistance(frontLeft, backLeft);
  const double fUpDown = SpectralDistance(upLeft, downLeft);

  HrtfReport("Hrtf/FrontBack: right - left %+.2f dB in front, %+.2f dB behind; spectra above 4 kHz differ by %.1f dB front/back, %.1f dB up/down", fIldDb[0], fIldDb[1], fFrontBack, fUpDown);

  // KEMAR is not perfectly symmetric (about 1 dB), so the level bound has a little room
  PL_TEST_BOOL(plMath::Abs(fIldDb[0]) < 1.5 && plMath::Abs(fIldDb[1]) < 1.5);
  PL_TEST_BOOL(fFrontBack > 3.0);
  PL_TEST_BOOL(fUpDown > 3.0);
}

PL_CREATE_SIMPLE_TEST(Hrtf, NoClicks)
{
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  NodeRig rig;
  if (!PL_TEST_BOOL(rig.Prepare(set)))
    return;

  plDynamicArray<float> tone;
  MakeSine(tone, 3 * s_uiRate, 440.0f, 0.5f);

  auto MaxStep = [](const plDynamicArray<float>& a, plUInt32 uiBegin) -> float
  {
    float fMax = 0.0f;
    for (plUInt32 i = plMath::Max(uiBegin, 1u); i < a.GetCount(); ++i)
      fMax = plMath::Max(fMax, plMath::Abs(a[i] - a[i - 1]));
    return fMax;
  };

  // the bound: the largest step of the tone held still at any of 24 directions, at any tier
  float fBound = 0.0f;
  plDynamicArray<float> left, right;
  for (plUInt32 uiTier = 0; uiTier < 3; ++uiTier)
  {
    rig.SetTier(static_cast<plAudioHrtfTier::Enum>(uiTier));
    for (plUInt32 d = 0; d < 24; ++d)
    {
      plDynamicArray<float> shortTone;
      shortTone.SetCountUninitialized(9600);
      plMemoryUtils::Copy(shortTone.GetData(), tone.GetData(), 9600);
      rig.Render(shortTone, Direction(d * 15.0f), left, right);
      fBound = plMath::Max(fBound, plMath::Max(MaxStep(left, 2400), MaxStep(right, 2400)));
    }
  }

  // a source circling the head once a second, its direction updated every 10 ms as the audio thread would
  rig.SetTier(plAudioHrtfTier::Full);
  plMiniAudioHrtf::ResetNode(&rig.m_Node);
  left.Clear();
  right.Clear();
  for (plUInt32 uiPos = 0, uiChunk = 0; uiPos < tone.GetCount(); ++uiChunk)
  {
    const float fSeconds = static_cast<float>(uiPos) / s_uiRate;
    rig.SetPlacement(Direction(fSeconds * 360.0f, 20.0f * std::sin(fSeconds * 3.0f)));
    const plUInt32 n = plMath::Min(tone.GetCount() - uiPos, 480u);
    rig.Process(tone, uiPos, n, left, right);
    uiPos += n;
  }
  const float fSweep = plMath::Max(MaxStep(left, 2400), MaxStep(right, 2400));

  // tiers changing every 50 ms while the source moves
  plMiniAudioHrtf::ResetNode(&rig.m_Node);
  left.Clear();
  right.Clear();
  for (plUInt32 uiPos = 0, uiChunk = 0; uiPos < tone.GetCount(); ++uiChunk)
  {
    const float fSeconds = static_cast<float>(uiPos) / s_uiRate;
    rig.SetPlacement(Direction(fSeconds * 120.0f));
    rig.SetTier(static_cast<plAudioHrtfTier::Enum>((uiChunk / 5) % 3));
    const plUInt32 n = plMath::Min(tone.GetCount() - uiPos, 480u);
    rig.Process(tone, uiPos, n, left, right);
    uiPos += n;
  }
  const float fTiers = plMath::Max(MaxStep(left, 2400), MaxStep(right, 2400));

  HrtfReport("Hrtf/NoClicks: largest step held still %.4f, moving 360 deg/s %.4f, changing tier %.4f", fBound, fSweep, fTiers);

  // a moving source can only be as steep as the steepest still one, give or take the 2 % pitch of the moving delay
  PL_TEST_BOOL(fSweep <= 1.1f * fBound);
  PL_TEST_BOOL(fTiers <= 1.1f * fBound);
}

PL_CREATE_SIMPLE_TEST(Hrtf, Spread)
{
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  NodeRig rig;
  if (!PL_TEST_BOOL(rig.Prepare(set)))
    return;

  plDynamicArray<float> noise, left, right;
  MakePinkNoise(noise, s_uiRate, 3);

  double fCoherence[2];
  for (plUInt32 i = 0; i < 2; ++i)
  {
    rig.Render(noise, Direction(30.0f), left, right, i == 0 ? 0.0f : 1.0f);
    plInt32 iLag = 0;
    CrossCorrelate(left, right, 4800, left.GetCount() - 100, 48, iLag, fCoherence[i]);
  }

  HrtfReport("Hrtf/Spread: interaural coherence %.3f as a point, %.3f at 360 degrees", fCoherence[0], fCoherence[1]);

  PL_TEST_BOOL(fCoherence[0] > 0.5);
  PL_TEST_BOOL(fCoherence[1] < 0.3);
}

PL_CREATE_SIMPLE_TEST(Hrtf, NodeDoesNotAllocate)
{
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  NodeRig rig;
  if (!PL_TEST_BOOL(rig.Prepare(set)))
    return;

  plDynamicArray<float> noise;
  MakePinkNoise(noise, s_uiRate, 5);
  plDynamicArray<float> input, output;
  input.SetCount(2 * 1024);
  output.SetCount(2 * 1024);
  for (plUInt32 i = 0; i < 1024; ++i)
    input[2 * i] = input[2 * i + 1] = noise[i];

  constexpr plUInt32 uiIterations = 400;
  const plUInt64 uiDefaultBefore = HrtfDefaultAllocations();

  for (plUInt32 it = 0; it < uiIterations; ++it)
  {
    rig.SetPlacement(Direction(it * 7.0f, static_cast<float>(it % 60) - 30.0f), 0.2f + (it % 10) * 0.2f, (it % 50) / 50.0f);
    rig.SetTier(static_cast<plAudioHrtfTier::Enum>((it / 20) % 3));
    plMiniAudioHrtf::ProcessNode(&rig.m_Node, input.GetData(), output.GetData(), 64 + (it % 7) * 137);
  }

  const plUInt64 uiDefault = HrtfDefaultAllocations() - uiDefaultBefore;
  HrtfReport("Hrtf/NodeDoesNotAllocate: %llu default allocations over %u calls", uiDefault, uiIterations);

  // the default allocator also serves background threads of the test app, so it is bounded instead of zero
  PL_TEST_BOOL(uiDefault < uiIterations / 4);
}

PL_CREATE_SIMPLE_TEST(Hrtf, SpatializerRanksVoices)
{
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:HrtfRank", [] {
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(plAudioTestUtils::MakeCosineCycle(48000, 2000, 0.3f));
    res.m_Desc.m_uiMaxInstances = 0;
    res.m_Desc.m_eStealing = plAudioEventStealingMode::None;
    res.m_Desc.m_bSpatialize = true;
    res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::Linear;
    res.m_Desc.m_fMinDistance = 1.0f;
    res.m_Desc.m_fMaxDistance = 101.0f;
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    return res;
  }());

  plAudioHrtfSpatializer spatializer;
  if (!PL_TEST_RESULT(spatializer.Prepare(set, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, 256, 8)))
    return;
  spatializer.SetMaxFullVoices(2);

  plAudioSpatializer::SetActive(&spatializer);
  PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr));

  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  // the listener looks along +x with +z up (miniaudio gets Plasma's up negated, as the backend sets it)
  ma_engine_listener_set_direction(engine.GetEngine(), 0, 1.0f, 0.0f, 0.0f);
  ma_engine_listener_set_world_up(engine.GetEngine(), 0, 0.0f, 0.0f, -1.0f);

  plPlasmaAudioEventManager manager;
  constexpr plUInt32 uiVoices = 5;
  plUniquePtr<plPlasmaAudioEntityData> entities[uiVoices];
  plPlasmaAudioEventData events[uiVoices];
  for (plUInt32 i = 0; i < uiVoices; ++i)
  {
    entities[i] = PL_DEFAULT_NEW(plPlasmaAudioEntityData, 100 + i);
    entities[i]->m_LastTransform.m_vPosition = plVec3(0.0f, 4.0f + 10.0f * i, 0.0f); // to the right, ever further
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:HrtfRank", entities[i].Borrow(), &events[i], engine.GetBusGraph(), engine.GetEngine()));
  }

  plDynamicArray<float> left, right;
  engine.RenderBlocksStereo(60, &manager, left, right);

  const plAudioHrtfSpatializer::Stats stats = spatializer.TakeStats();
  HrtfReport("Hrtf/SpatializerRanksVoices: %u Full, %u Lite, %u Pan of %u voices (pool %u), %.1f us of processing", stats.m_uiVoices[0], stats.m_uiVoices[1], stats.m_uiVoices[2], uiVoices, stats.m_uiPoolSize, stats.m_fCostMicroseconds);

  PL_TEST_INT(stats.m_uiVoices[plAudioHrtfTier::Full], 2);
  PL_TEST_INT(stats.m_uiVoices[plAudioHrtfTier::Lite], uiVoices - 2);
  PL_TEST_BOOL(stats.m_fCostMicroseconds > 0.0);

  // everything plays on the right
  const plUInt32 uiTail = 20 * plOfflineAudioEngine::BlockFrames;
  const double fRightDb = 20.0 * std::log10(Rms(right, right.GetCount() - uiTail, right.GetCount()) / Rms(left, left.GetCount() - uiTail, left.GetCount()));
  HrtfReport("Hrtf/SpatializerRanksVoices: right - left %+.1f dB", fRightDb);
  PL_TEST_BOOL(fRightDb > 6.0);

  // the cap moves: every voice gets Full after MinTierTime
  spatializer.SetMaxFullVoices(32);
  engine.RenderBlocksStereo(40, &manager, left, right);
  PL_TEST_INT(spatializer.TakeStats().m_uiVoices[plAudioHrtfTier::Full], uiVoices);

  manager.StopAll(true);
  engine.RenderBlocks(4, &manager, nullptr);
  PL_TEST_INT(spatializer.TakeStats().m_uiVoices[plAudioHrtfTier::Full], 0);
}

PL_CREATE_SIMPLE_TEST(Hrtf, EventSpatialModes)
{
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  // one looping event per spatial mode
  const char* szEvents[] = {"PlasmaAudioTest:HrtfModeAuto", "PlasmaAudioTest:HrtfModeAlways", "PlasmaAudioTest:HrtfModePanned"};
  const plAudioEventSpatialMode::Enum modes[] = {plAudioEventSpatialMode::Auto, plAudioEventSpatialMode::AlwaysHrtf, plAudioEventSpatialMode::PannedOnly};
  for (plUInt32 m = 0; m < 3; ++m)
  {
    plAudioTestUtils::CreateEventResource(szEvents[m], [&] {
      plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(plAudioTestUtils::MakeCosineCycle(48000, 2000, 0.3f));
      res.m_Desc.m_uiMaxInstances = 0;
      res.m_Desc.m_eStealing = plAudioEventStealingMode::None;
      res.m_Desc.m_bSpatialize = true;
      res.m_Desc.m_eSpatialMode = modes[m];
      res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::Linear;
      res.m_Desc.m_fMinDistance = 1.0f;
      res.m_Desc.m_fMaxDistance = 201.0f;
      res.m_Desc.m_Instruments[0].m_bLoop = true;
      return res;
    }());
  }

  plAudioHrtfSpatializer spatializer;
  if (!PL_TEST_RESULT(spatializer.Prepare(set, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, 256, 8)))
    return;
  spatializer.SetMaxFullVoices(1);

  plAudioSpatializer::SetActive(&spatializer);
  PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr));

  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  ma_engine_listener_set_direction(engine.GetEngine(), 0, 1.0f, 0.0f, 0.0f);
  ma_engine_listener_set_world_up(engine.GetEngine(), 0, 0.0f, 0.0f, -1.0f);

  // three Auto voices close by, two Always HRTF voices further away (less audible than all of them), one Panned only
  const plUInt32 eventOf[] = {0, 0, 0, 1, 1, 2};
  constexpr plUInt32 uiVoices = PL_ARRAY_SIZE(eventOf);

  plPlasmaAudioEventManager manager;
  plUniquePtr<plPlasmaAudioEntityData> entities[uiVoices];
  plPlasmaAudioEventData events[uiVoices];
  for (plUInt32 i = 0; i < uiVoices; ++i)
  {
    entities[i] = PL_DEFAULT_NEW(plPlasmaAudioEntityData, 200 + i);
    entities[i]->m_LastTransform.m_vPosition = plVec3(0.0f, 4.0f + 20.0f * i, 0.0f);
    PL_TEST_RESULT(manager.ActivateEvent(szEvents[eventOf[i]], entities[i].Borrow(), &events[i], engine.GetBusGraph(), engine.GetEngine()));
  }

  plDynamicArray<float> left, right;
  engine.RenderBlocksStereo(60, &manager, left, right);

  const plAudioHrtfSpatializer::Stats stats = spatializer.TakeStats();
  HrtfReport("Hrtf/EventSpatialModes: %u Full, %u Lite, %u Pan in the spatializer for %u voices (cap 1)", stats.m_uiVoices[0], stats.m_uiVoices[1], stats.m_uiVoices[2], uiVoices);

  // the closest Auto voice and both Always HRTF voices play at Full: Always HRTF is past the cap and takes none of it
  PL_TEST_INT(stats.m_uiVoices[plAudioHrtfTier::Full], 3);
  PL_TEST_INT(stats.m_uiVoices[plAudioHrtfTier::Lite], 2);

  // the Panned only voice has no node: miniaudio pans it, and it still plays (on the right, like all of them)
  PL_TEST_INT(stats.m_uiVoices[0] + stats.m_uiVoices[1] + stats.m_uiVoices[2], uiVoices - 1);
  const plUInt32 uiTail = 20 * plOfflineAudioEngine::BlockFrames;
  PL_TEST_BOOL(Rms(right, right.GetCount() - uiTail, right.GetCount()) > Rms(left, left.GetCount() - uiTail, left.GetCount()));

  manager.StopAll(true);
  engine.RenderBlocks(4, &manager, nullptr);
}

PL_CREATE_SIMPLE_TEST(Hrtf, Cones)
{
  // A sound cone: facing away the source is quieter by the outer volume and duller by the cone's low pass, the same
  // whether miniaudio pans the voice or the HRTF places it (before, the HRTF path ignored cones).
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  // the same cone with and without its low pass, so the gain and the filter are checked apart
  for (plUInt32 uiEvent = 0; uiEvent < 2; ++uiEvent)
  {
    plAudioTestUtils::CreateEventResource(uiEvent == 0 ? "PlasmaAudioTest:HrtfCone" : "PlasmaAudioTest:HrtfConeOpen", [uiEvent] {
      plDynamicArray<float> noise;
      MakeWhiteNoise(noise, 48000, 51);
      plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(noise);
      res.m_Desc.m_uiMaxInstances = 0;
      res.m_Desc.m_eStealing = plAudioEventStealingMode::None;
      res.m_Desc.m_bSpatialize = true;
      res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::Linear;
      res.m_Desc.m_fMinDistance = 10.0f;
      res.m_Desc.m_fMaxDistance = 100.0f;
      res.m_Desc.m_fConeInnerAngle = 60.0f;
      res.m_Desc.m_fConeOuterAngle = 120.0f;
      res.m_Desc.m_fConeOuterGainDb = -12.0f;
      res.m_Desc.m_fConeOuterCutoffHz = uiEvent == 0 ? 1000.0f : 22000.0f;
      res.m_Desc.m_Instruments[0].m_bLoop = true;
      return res;
    }());
  }

  plAudioHrtfSpatializer spatializer;
  if (!PL_TEST_RESULT(spatializer.Prepare(set, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, 256, 8)))
    return;

  for (plUInt32 uiPath = 0; uiPath < 2; ++uiPath)
  {
    plAudioSpatializer::SetActive(uiPath == 0 ? &spatializer : nullptr);
    PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr));

    double fRms[3] = {}, fHighShare[3] = {};
    for (plUInt32 uiFacing = 0; uiFacing < 3; ++uiFacing) // facing, facing away, facing away without the low pass
    {
      plOfflineAudioEngine engine;
      if (!PL_TEST_BOOL(engine.IsValid()))
        return;
      ma_engine_listener_set_direction(engine.GetEngine(), 0, 1.0f, 0.0f, 0.0f);
      ma_engine_listener_set_world_up(engine.GetEngine(), 0, 0.0f, 0.0f, -1.0f);

      // in front of the listener, facing it (0) or facing away (1)
      plPlasmaAudioEventManager manager;
      plPlasmaAudioEntityData entity(300 + uiFacing);
      entity.m_LastTransform.m_vPosition = plVec3(4.0f, 0.0f, 0.0f);
      entity.m_LastTransform.m_vForward = uiFacing == 0 ? plVec3(-1.0f, 0.0f, 0.0f) : plVec3(1.0f, 0.0f, 0.0f);
      plPlasmaAudioEventData event;
      PL_TEST_RESULT(manager.ActivateEvent(uiFacing == 2 ? "PlasmaAudioTest:HrtfConeOpen" : "PlasmaAudioTest:HrtfCone", &entity, &event, engine.GetBusGraph(), engine.GetEngine()));

      plDynamicArray<float> left, right;
      engine.RenderBlocksStereo(60, &manager, left, right);

      const plUInt32 uiTail = 30 * plOfflineAudioEngine::BlockFrames;
      const plUInt32 uiBegin = left.GetCount() - uiTail;
      fRms[uiFacing] = 20.0 * std::log10(Rms(left, uiBegin, left.GetCount()) + Rms(right, uiBegin, right.GetCount()));
      fHighShare[uiFacing] = MagnitudeDb(left, uiBegin, left.GetCount(), 8000.0) - MagnitudeDb(left, uiBegin, left.GetCount(), 300.0);

      manager.StopAll(true);
      engine.RenderBlocks(4, &manager, nullptr);
    }

    const double fGainDrop = fRms[0] - fRms[2];
    const double fDuller = fHighShare[0] - fHighShare[1];
    HrtfReport("Hrtf/Cones: %s: facing away %.1f dB quieter (%.1f dB with the low pass), 8 kHz against 300 Hz %.1f dB lower", uiPath == 0 ? "HRTF" : "panned", fGainDrop, fRms[0] - fRms[1], fDuller);
    PL_TEST_FLOAT(static_cast<float>(fGainDrop), 12.0f, 1.0f);
    PL_TEST_BOOL(fRms[0] - fRms[1] > fGainDrop + 3.0); // the low pass takes the treble on top
    PL_TEST_BOOL(fDuller > 10.0);
  }
}

PL_CREATE_SIMPLE_TEST(Hrtf, PannedVoices)
{
  // Without a spatializer miniaudio pans the voices: a source on the left is louder on the left, and the event's
  // distance curve (in the voice volume) is heard. Reports the panned level next to the HRTF level of the same source.
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:PannedVoices", [] {
    plDynamicArray<float> noise;
    MakeWhiteNoise(noise, 48000, 53);
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(noise);
    res.m_Desc.m_uiMaxInstances = 0;
    res.m_Desc.m_eStealing = plAudioEventStealingMode::None;
    res.m_Desc.m_bSpatialize = true;
    res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::Linear;
    res.m_Desc.m_fMinDistance = 2.0f;
    res.m_Desc.m_fMaxDistance = 20.0f;
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    return res;
  }());

  plAudioHrtfSpatializer spatializer;
  if (!PL_TEST_RESULT(spatializer.Prepare(set, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, 256, 8)))
    return;

  // left and right ear levels of a source at vPosition, panned or through the HRTF
  auto Measure = [&](const plVec3& vPosition, bool bHrtf, double& out_fLeft, double& out_fRight)
  {
    plAudioSpatializer::SetActive(bHrtf ? &spatializer : nullptr);
    PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr));

    plOfflineAudioEngine engine;
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;
    ma_engine_listener_set_direction(engine.GetEngine(), 0, 1.0f, 0.0f, 0.0f);
    ma_engine_listener_set_world_up(engine.GetEngine(), 0, 0.0f, 0.0f, -1.0f);

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(400);
    entity.m_LastTransform.m_vPosition = vPosition;
    entity.m_LastTransform.m_vForward = plVec3(-1.0f, 0.0f, 0.0f);
    plPlasmaAudioEventData event;
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:PannedVoices", &entity, &event, engine.GetBusGraph(), engine.GetEngine()));

    plDynamicArray<float> left, right;
    engine.RenderBlocksStereo(40, &manager, left, right);
    const plUInt32 uiBegin = left.GetCount() - 20 * plOfflineAudioEngine::BlockFrames;
    out_fLeft = 20.0 * std::log10(Rms(left, uiBegin, left.GetCount()) + 1e-9);
    out_fRight = 20.0 * std::log10(Rms(right, uiBegin, right.GetCount()) + 1e-9);

    manager.StopAll(true);
    engine.RenderBlocks(4, &manager, nullptr);
  };

  double fFrontL = 0, fFrontR = 0, fLeftL = 0, fLeftR = 0, fFarL = 0, fFarR = 0, fHrtfL = 0, fHrtfR = 0;
  Measure(plVec3(2.0f, 0.0f, 0.0f), false, fFrontL, fFrontR);
  Measure(plVec3(0.0f, -2.0f, 0.0f), false, fLeftL, fLeftR); // Plasma: +y is right
  Measure(plVec3(11.0f, 0.0f, 0.0f), false, fFarL, fFarR);   // half way along the linear curve: -6 dB
  Measure(plVec3(2.0f, 0.0f, 0.0f), true, fHrtfL, fHrtfR);

  auto Power = [](double fL, double fR) { return 10.0 * std::log10(std::pow(10.0, fL / 10.0) + std::pow(10.0, fR / 10.0)); };

  HrtfReport("Hrtf/PannedVoices: front L %.1f R %.1f, left L %.1f R %.1f, at 11 m %.1f dB, HRTF front %.1f dB (panned front %.1f dB)", fFrontL, fFrontR, fLeftL, fLeftR,
    Power(fFarL, fFarR) - Power(fFrontL, fFrontR), Power(fHrtfL, fHrtfR), Power(fFrontL, fFrontR));

  PL_TEST_BOOL(plMath::Abs(fFrontL - fFrontR) < 0.5);
  PL_TEST_BOOL(fLeftL - fLeftR > 6.0);
  PL_TEST_FLOAT(static_cast<float>(Power(fFarL, fFarR) - Power(fFrontL, fFrontR)), -6.0f, 0.5f);

  // headphones as loud as speakers: the HRTF and miniaudio's panning averaged over the sphere
  plDynamicArray<plVec3> directions;
  plAudioHrtfBaker::MakeEvenDirections(1, directions); // 42
  double fAverage[2] = {};
  double fLoudestHrtf = -1000.0;
  for (const plVec3& vDirection : directions)
  {
    for (plUInt32 uiPath = 0; uiPath < 2; ++uiPath)
    {
      double fL = 0, fR = 0;
      Measure(vDirection * 2.0f, uiPath == 1, fL, fR);
      fAverage[uiPath] += std::pow(10.0, Power(fL, fR) / 10.0) / directions.GetCount();
      if (uiPath == 1)
        fLoudestHrtf = plMath::Max(fLoudestHrtf, Power(fL, fR));
    }
  }
  const double fPannedDb = 10.0 * std::log10(fAverage[0]);
  const double fHrtfDb = 10.0 * std::log10(fAverage[1]);
  HrtfReport("Hrtf/PannedVoices: over 42 directions panned %.1f dB, HRTF %.1f dB, loudest HRTF direction %+.1f dB", fPannedDb, fHrtfDb, fLoudestHrtf - fPannedDb);
  PL_TEST_BOOL(fHrtfDb - fPannedDb <= 0.5 && fHrtfDb - fPannedDb >= -1.0);
  PL_TEST_BOOL(fLoudestHrtf - fPannedDb <= 4.0);
}

PL_CREATE_SIMPLE_TEST(Hrtf, Doppler)
{
  // The Doppler shift is the event's own, the same panned and through the HRTF (miniaudio's only reached panned
  // voices): a source approaching at a tenth of the speed of sound plays 1/0.9 higher, the shift is capped at an octave
  // and follows a change of speed smoothly.
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:Doppler", [] {
    plDynamicArray<float> tone;
    MakeSine(tone, 48000, 1000.0f, 0.25f);
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(tone);
    res.m_Desc.m_uiMaxInstances = 0;
    res.m_Desc.m_eStealing = plAudioEventStealingMode::None;
    res.m_Desc.m_bSpatialize = true;
    res.m_Desc.m_fMinDistance = 100.0f;
    res.m_Desc.m_fMaxDistance = 1000.0f;
    res.m_Desc.m_fDopplerFactor = 1.0f;
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    return res;
  }());

  plAudioHrtfSpatializer spatializer;
  if (!PL_TEST_RESULT(spatializer.Prepare(set, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, 256, 8)))
    return;

  // the frequency of the left ear from its rising zero crossings
  auto Frequency = [](const plDynamicArray<float>& samples, plUInt32 uiBegin, plUInt32 uiEnd)
  {
    plUInt32 uiFirst = plInvalidIndex, uiLast = 0, uiCrossings = 0;
    for (plUInt32 i = uiBegin + 1; i < uiEnd; ++i)
    {
      if (samples[i - 1] < 0.0f && samples[i] >= 0.0f)
      {
        if (uiFirst == plInvalidIndex)
          uiFirst = i;
        else
          ++uiCrossings;
        uiLast = i;
      }
    }
    return (uiCrossings > 0) ? static_cast<double>(uiCrossings) * plOfflineAudioEngine::SampleRate / (uiLast - uiFirst) : 0.0;
  };

  const double fApproach = plPlasmaAudioEventInstance::SpeedOfSound / (plPlasmaAudioEventInstance::SpeedOfSound * 0.9);

  for (plUInt32 uiPath = 0; uiPath < 2; ++uiPath)
  {
    plAudioSpatializer::SetActive(uiPath == 0 ? &spatializer : nullptr);
    PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr));

    // speed toward the listener for the first 20 blocks and for the rest
    auto Run = [&](float fSpeedBefore, float fSpeedAfter, plDynamicArray<float>& out_left)
    {
      plOfflineAudioEngine engine;
      if (!PL_TEST_BOOL(engine.IsValid()))
        return;
      ma_engine_listener_set_direction(engine.GetEngine(), 0, 1.0f, 0.0f, 0.0f);
      ma_engine_listener_set_world_up(engine.GetEngine(), 0, 0.0f, 0.0f, -1.0f);

      plPlasmaAudioEventManager manager;
      plPlasmaAudioEntityData entity(500);
      entity.m_LastTransform.m_vPosition = plVec3(20.0f, 0.0f, 0.0f);
      entity.m_LastTransform.m_vForward = plVec3(-1.0f, 0.0f, 0.0f);
      entity.m_LastTransform.m_vVelocity = plVec3(-fSpeedBefore, 0.0f, 0.0f);
      plPlasmaAudioEventData event;
      PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:Doppler", &entity, &event, engine.GetBusGraph(), engine.GetEngine()));

      plDynamicArray<float> right;
      engine.RenderBlocksStereo(20, &manager, out_left, right);
      entity.m_LastTransform.m_vVelocity = plVec3(-fSpeedAfter, 0.0f, 0.0f);
      engine.RenderBlocksStereo(40, &manager, out_left, right);

      manager.StopAll(true);
      engine.RenderBlocks(4, &manager, nullptr);
    };

    constexpr plUInt32 uiBlock = plOfflineAudioEngine::BlockFrames;
    const float fTenth = 0.1f * plPlasmaAudioEventInstance::SpeedOfSound;

    plDynamicArray<float> still, moving, capped, change;
    Run(0.0f, 0.0f, still);
    Run(fTenth, fTenth, moving);
    Run(300.0f, 300.0f, capped);
    Run(0.0f, fTenth, change);

    const double fStill = Frequency(still, 10 * uiBlock, 60 * uiBlock);
    const double fMoving = Frequency(moving, 10 * uiBlock, 60 * uiBlock);
    const double fCapped = Frequency(capped, 10 * uiBlock, 60 * uiBlock);
    const double fJustAfter = Frequency(change, 20 * uiBlock, 24 * uiBlock); // the first 40 ms after the change
    const double fSettled = Frequency(change, 40 * uiBlock, 60 * uiBlock);

    HrtfReport("Hrtf/Doppler: %s: still %.1f Hz, approaching at 0.1 c %.1f Hz (expected %.1f), at 300 m/s %.1f Hz (cap 2000), after a change: first 40 ms %.1f Hz, settled %.1f Hz", uiPath == 0 ? "HRTF" : "panned",
      fStill, fMoving, 1000.0 * fApproach, fCapped, fJustAfter, fSettled);

    PL_TEST_FLOAT(static_cast<float>(fStill), 1000.0f, 2.0f);
    PL_TEST_FLOAT(static_cast<float>(fMoving / fStill), static_cast<float>(fApproach), 0.003f);
    PL_TEST_FLOAT(static_cast<float>(fCapped / fStill), plPlasmaAudioEventInstance::DopplerPitchMax, 0.005f);
    PL_TEST_BOOL(fJustAfter > fStill + 5.0 && fJustAfter < fSettled - 10.0); // on its way, not a jump
    PL_TEST_FLOAT(static_cast<float>(fSettled / fStill), static_cast<float>(fApproach), 0.003f);
  }
}

PL_CREATE_SIMPLE_TEST(Hrtf, ModeSwitchKeepsPlaying)
{
  // a switch between headphones and speakers goes through device recovery: the voices are detached, the spatializer is
  // swapped while none exists, and they are rebuilt on it, playing on where they were
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plAudioHrtfSpatializer spatializer;
  if (!PL_TEST_RESULT(spatializer.Prepare(set, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, 256, 4)))
    return;

  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:HrtfSwitch", [] {
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(plAudioTestUtils::MakeDc(9600, 0.5f));
    res.m_Desc.m_bSpatialize = true;
    res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::None;
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    return res;
  }());

  plAudioSpatializer::SetActive(&spatializer);
  PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr));

  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  plPlasmaAudioEventManager manager;
  plPlasmaAudioEntityData entity(200);
  entity.m_LastTransform.m_vPosition = plVec3(3, 0, 0);
  plPlasmaAudioEventData eventData;
  eventData.m_bLooping = true;
  PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:HrtfSwitch", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine()));

  plDynamicArray<float> left, right;
  engine.RenderBlocksStereo(20, &manager, left, right);
  PL_TEST_INT(spatializer.TakeStats().m_uiVoices[plAudioHrtfTier::Full], 1);

  auto Switch = [&](plAudioSpatializer* pNew)
  {
    manager.DetachForDeviceRecovery();
    plAudioSpatializer::SetActive(pNew);
    PL_TEST_RESULT(manager.RestoreAfterDeviceRecovery(engine.GetEngine()));
  };

  auto CountDropouts = [](const plDynamicArray<float>& a, const plDynamicArray<float>& b, plUInt32 uiSkip) -> plUInt32
  {
    plUInt32 uiDropouts = 0;
    for (plUInt32 i = uiSkip; i < a.GetCount(); ++i)
    {
      if (plMath::Abs(a[i]) + plMath::Abs(b[i]) < 0.05f)
        ++uiDropouts;
    }
    return uiDropouts;
  };

  // to speakers: miniaudio pans, no HRTF node is left
  Switch(nullptr);
  {
    PL_TEST_INT(spatializer.TakeStats().m_uiVoices[plAudioHrtfTier::Full], 0);
    plDynamicArray<float> l, r;
    engine.RenderBlocksStereo(10, &manager, l, r);
    PL_TEST_INT(CountDropouts(l, r, 2 * plOfflineAudioEngine::BlockFrames), 0);
  }

  // and back to headphones: the voice is rebuilt through the spatializer
  Switch(&spatializer);
  {
    plDynamicArray<float> l, r;
    engine.RenderBlocksStereo(10, &manager, l, r);
    PL_TEST_INT(spatializer.TakeStats().m_uiVoices[plAudioHrtfTier::Full], 1);
    PL_TEST_INT(CountDropouts(l, r, 2 * plOfflineAudioEngine::BlockFrames), 0);
  }

  PL_TEST_BOOL(manager.IsEventPlaying(&eventData));
  manager.StopAll(true);
  engine.RenderBlocks(4, &manager, nullptr);
}

PL_CREATE_SIMPLE_TEST(Hrtf, BackendHeadphoneMode)
{
  // the backend in headphone mode: 2 channels, the spatializer active, the reason in the output description; a change
  // to Speakers fades out and asks for a re-init, after which the spatializer is off
  plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton();
  if (!PL_TEST_BOOL(pBackend != nullptr))
    return;

  plCVarInt* pMode = static_cast<plCVarInt*>(plCVar::FindCVarByName("PlasmaAudio.HeadphoneMode"));
  if (!PL_TEST_BOOL(pMode != nullptr))
    return;

  const int iOldMode = *pMode;
  PL_SCOPE_EXIT(*pMode = iOldMode);

  if (!PL_TEST_RESULT(plHrtfTestUtils::MountPackageAssets()))
    return;
  PL_SCOPE_EXIT(plFileSystem::RemoveDataDirectoryGroup("HrtfTestAssets"));

  // Auto on this machine, for the record
  *pMode = 0;
  pBackend->Startup();
  HrtfReport("Hrtf/BackendHeadphoneMode: Auto here: %s", pBackend->GetOutputDescription().GetData());
  pBackend->Shutdown();

  *pMode = 1;
  pBackend->Startup();
  PL_SCOPE_EXIT(pBackend->Shutdown());

  if (!PL_TEST_BOOL(pBackend->GetEngine() != nullptr))
    return;

  const plString sHeadphones = pBackend->GetOutputDescription();
  HrtfReport("Hrtf/BackendHeadphoneMode: %s", sHeadphones.GetData());
  PL_TEST_BOOL(pBackend->IsHeadphoneOutput());
  PL_TEST_INT(ma_engine_get_channels(pBackend->GetEngine()), 2);
  PL_TEST_BOOL(plAudioSpatializer::GetActive() == pBackend->GetHrtfSpatializer());
  PL_TEST_BOOL(sHeadphones.FindSubString("Headphones (setting), HRTF") != nullptr);

  pBackend->SetHeadphoneMode(plAudioHeadphoneMode::Speakers);

  // the switch waits for the fade (PlasmaAudio.SuspendFadeMs) before it asks for the re-init
  plUInt32 uiUpdates = 0;
  while (!pBackend->IsDeviceReinitRequired() && uiUpdates < 100)
  {
    pBackend->UpdateSound(plTime::MakeFromMilliseconds(10));
    ++uiUpdates;
  }
  // with a running device the 80 ms fade takes 8 updates, then the switch waits for the device to play the silence
  // (at most 250 ms more of updates, as these updates do not wait for it); without one (no output) it is immediate
  HrtfReport("Hrtf/BackendHeadphoneMode: re-init requested after %u updates of 10 ms", uiUpdates);
  PL_TEST_BOOL(uiUpdates < 100);

  pBackend->BeginDeviceRecovery();
  PL_TEST_RESULT(pBackend->ReinitDevice());
  pBackend->EndDeviceRecovery();

  const plString sSpeakers = pBackend->GetOutputDescription();
  HrtfReport("Hrtf/BackendHeadphoneMode: %s", sSpeakers.GetData());
  PL_TEST_BOOL(!pBackend->IsHeadphoneOutput());
  PL_TEST_BOOL(plAudioSpatializer::GetActive() == nullptr);
  PL_TEST_BOOL(sSpeakers.FindSubString("Speakers (setting)") != nullptr);
}

PL_CREATE_SIMPLE_TEST(Hrtf, ParametricHead)
{
  // the spherical head, without data: built in milliseconds, played through the same node
  plStopwatch timer;
  plAudioHrtfSet set;
  if (!PL_TEST_RESULT(plAudioParametricHead::MakeSet(plAudioParametricHead::AverageRadius, s_uiRate, set)))
    return;
  const double fBuildMs = timer.GetRunningTotal().GetMilliseconds();

  PL_TEST_INT(set.GetNumDirections(), 642);
  PL_TEST_INT(set.GetNumFaces(), 2 * 642 - 4);

  NodeRig rig;
  if (!PL_TEST_BOOL(rig.Prepare(set)))
    return;

  plDynamicArray<float> white, left, right, lowLeft, lowRight;
  MakeWhiteNoise(white, s_uiRate, 21);
  const plUInt32 uiBegin = 2400;

  // The largest interaural delay is where the ear points (100 degrees). Below 1.5 kHz a sphere's delay lies between
  // Woodworth's (pi / 2 + 1) a / c and the low-frequency limit 3 a / c (Kuhn); the head shadow filter puts it there.
  const double fWoodworthMs = 1000.0 * (0.5 * plMath::Pi<double>() + 1.0) * plAudioParametricHead::AverageRadius / plAudioParametricHead::SpeedOfSound;
  const double fKuhnMs = 1000.0 * 3.0 * plAudioParametricHead::AverageRadius / plAudioParametricHead::SpeedOfSound;
  double fItdSideMs = 0.0, fIldSideDb = 0.0;
  for (float fAzimuth : {100.0f, -100.0f, 0.0f})
  {
    rig.Render(white, Direction(fAzimuth), left, right);
    const double fIldDb = 20.0 * std::log10(Rms(right, uiBegin, left.GetCount()) / Rms(left, uiBegin, left.GetCount()));

    LowPass(left, lowLeft, 1500.0);
    LowPass(right, lowRight, 1500.0);
    plInt32 iLag = 0;
    double fCoherence = 0.0;
    CrossCorrelate(lowLeft, lowRight, uiBegin, left.GetCount() - 100, 60, iLag, fCoherence);
    const double fItdMs = -1000.0 * iLag / s_uiRate; // positive = the left ear later

    HrtfReport("Hrtf/ParametricHead: %+.0f deg: right - left %+.1f dB, left ear %+.3f ms later (Woodworth %.3f)", fAzimuth, fIldDb, fItdMs, fWoodworthMs);

    if (fAzimuth == 0.0f)
    {
      PL_TEST_BOOL(plMath::Abs(fItdMs) <= 0.03);
      PL_TEST_BOOL(plMath::Abs(fIldDb) <= 1.0);
    }
    else
    {
      const double fSide = fAzimuth > 0.0f ? 1.0 : -1.0;
      PL_TEST_BOOL(fItdMs * fSide >= fWoodworthMs - 0.02 && fItdMs * fSide <= fKuhnMs + 0.02);
      PL_TEST_BOOL(fIldDb * fSide >= 8.0);
      fItdSideMs = fItdMs * fSide;
      fIldSideDb = fIldDb * fSide;
    }
  }

  // height: the pinna notch rises with the source; front/back: less treble from behind
  auto Response = [&](float fAzimuth, float fElevation, plDynamicArray<float>& out_left)
  {
    plAudioHrtfBlend blend;
    float fLeft[256], fRight[256], fDl, fDr;
    set.Lookup(Direction(fAzimuth, fElevation), blend);
    set.Blend(blend, 256, fLeft, fRight, fDl, fDr);
    out_left.Clear();
    for (float f : fLeft)
      out_left.PushBack(f);
  };

  auto NotchHz = [&](const plDynamicArray<float>& ir)
  {
    double fBestHz = 0.0, fBestDb = 1000.0;
    for (double fHz = 4000.0; fHz <= 13000.0; fHz += 100.0)
    {
      const double fDb = MagnitudeDb(ir, 0, ir.GetCount(), fHz);
      if (fDb < fBestDb)
      {
        fBestDb = fDb;
        fBestHz = fHz;
      }
    }
    return fBestHz;
  };

  plDynamicArray<float> below, above, front, back;
  Response(0.0f, -30.0f, below);
  Response(0.0f, 45.0f, above);
  Response(0.0f, 0.0f, front);
  Response(180.0f, 0.0f, back);

  double fFrontHf = 0.0, fBackHf = 0.0;
  for (double fHz = 5000.0; fHz <= 15000.0; fHz += 1000.0)
  {
    fFrontHf += MagnitudeDb(front, 0, front.GetCount(), fHz) / 11.0;
    fBackHf += MagnitudeDb(back, 0, back.GetCount(), fHz) / 11.0;
  }

  const double fNotchBelow = NotchHz(below), fNotchAbove = NotchHz(above);
  HrtfReport("Hrtf/ParametricHead: built in %.1f ms; notch %.0f Hz at -30 deg, %.0f Hz at +45 deg; 5-15 kHz front %+.1f dB, back %+.1f dB", fBuildMs, fNotchBelow, fNotchAbove, fFrontHf, fBackHf);

  PL_TEST_BOOL(fNotchAbove > fNotchBelow + 1500.0);
  PL_TEST_BOOL(fFrontHf > fBackHf + 2.0);
  PL_TEST_BOOL(fBuildMs < 500.0);
}

PL_CREATE_SIMPLE_TEST(Hrtf, NearField)
{
  // closer than a metre: a larger level difference, and the far ear darker
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  NodeRig rig;
  if (!PL_TEST_BOOL(rig.Prepare(set)))
    return;

  plDynamicArray<float> white, left, right;
  MakeWhiteNoise(white, s_uiRate, 31);
  const plUInt32 uiBegin = 2400;

  double fIld[3] = {}, fFarTilt[3] = {};
  const float fDistances[3] = {2.0f, 0.6f, plMaHrtfNode::NearFieldClosest};
  for (plUInt32 i = 0; i < 3; ++i)
  {
    rig.Render(white, Direction(90.0f), left, right, 0.0f, fDistances[i]);
    fIld[i] = 20.0 * std::log10(Rms(right, uiBegin, right.GetCount()) / Rms(left, uiBegin, left.GetCount()));
    fFarTilt[i] = MagnitudeDb(left, uiBegin, left.GetCount(), 8000.0) - MagnitudeDb(left, uiBegin, left.GetCount(), 500.0);
    HrtfReport("Hrtf/NearField: %.1f m: right - left %+.1f dB, far ear 8 kHz vs 500 Hz %+.1f dB", fDistances[i], fIld[i], fFarTilt[i]);
  }

  // nothing changes beyond a metre, the cues grow towards the head
  PL_TEST_BOOL(fIld[1] > fIld[0] + 1.0);
  PL_TEST_BOOL(fIld[2] > fIld[0] + 9.0);
  PL_TEST_BOOL(fFarTilt[2] < fFarTilt[0] - 6.0);
}

PL_CREATE_SIMPLE_TEST(Hrtf, Loudness)
{
  // Headphone mode must not be louder than speakers: every tier as loud as equal-power panning over the sphere, the
  // near field shaping the ears without adding energy, new voices at full level at once, and the safety limiter's
  // ceiling held.
  auto EnergyDb = [](const plDynamicArray<float>& left, const plDynamicArray<float>& right, plUInt32 uiBegin)
  {
    double fSum = 0.0;
    for (plUInt32 i = uiBegin; i < left.GetCount(); ++i)
      fSum += left[i] * left[i] + right[i] * right[i];
    return 10.0 * std::log10(plMath::Max(fSum / (left.GetCount() - uiBegin), 1e-20));
  };

  plDynamicArray<float> white, left, right;
  MakeWhiteNoise(white, s_uiRate / 2, 41);
  for (float& f : white)
    f *= 0.125f; // about -18 dBFS RMS
  const plUInt32 uiBegin = 2400;

  plDynamicArray<plVec3> directions;
  plAudioHrtfBaker::MakeEvenDirections(1, directions); // 42 directions

  for (plUInt32 uiSet = 0; uiSet < 2; ++uiSet)
  {
    plAudioHrtfSet set;
    const bool bLoaded = uiSet == 0 ? plHrtfTestUtils::LoadBuiltInSet(set).Succeeded() : plAudioParametricHead::MakeSet(plAudioParametricHead::AverageRadius, s_uiRate, set).Succeeded();
    if (!PL_TEST_BOOL(bLoaded))
      continue;

    NodeRig rig;
    if (!PL_TEST_BOOL(rig.Prepare(set)))
      continue;

    double fAverage[3] = {};
    double fLoudest[3] = {-1000.0, -1000.0, -1000.0};
    for (plUInt32 uiTier = 0; uiTier < 3; ++uiTier)
    {
      rig.SetTier(static_cast<plAudioHrtfTier::Enum>(uiTier));
      double fLinear = 0.0;
      for (const plVec3& vDirection : directions)
      {
        rig.Render(white, vDirection, left, right);
        const double fDb = EnergyDb(left, right, uiBegin);
        fLinear += std::pow(10.0, fDb / 10.0) / directions.GetCount();
        fLoudest[uiTier] = plMath::Max(fLoudest[uiTier], fDb);
      }
      fAverage[uiTier] = 10.0 * std::log10(fLinear);
    }
    rig.SetTier(plAudioHrtfTier::Full);

    const double fPan = fAverage[plAudioHrtfTier::Pan];
    HrtfReport("Hrtf/Loudness: %s (gain %+.1f dB): Full %+.1f, Lite %+.1f, Pan %+.1f dB over 42 directions; loudest direction Full %+.1f, Lite %+.1f dB", set.GetName().GetData(),
      20.0 * std::log10(set.GetLoudnessGain()), fAverage[0], fAverage[1], fPan, fLoudest[0], fLoudest[1]);

    // Lite may come out a little quieter on white noise: its far-ear shadow takes treble the equal-power gains do not
    // count; never louder
    PL_TEST_BOOL(plMath::Abs(fAverage[plAudioHrtfTier::Full] - fPan) <= 1.0);
    PL_TEST_BOOL(fAverage[plAudioHrtfTier::Lite] - fPan <= 0.5 && fAverage[plAudioHrtfTier::Lite] - fPan >= -2.5);
    PL_TEST_BOOL(fLoudest[plAudioHrtfTier::Full] - fPan <= 4.0); // no direction jumps out
    PL_TEST_BOOL(fLoudest[plAudioHrtfTier::Lite] - fPan <= 1.5);

    // the near field keeps the energy of a far source
    if (uiSet == 0)
    {
      rig.Render(white, Direction(90.0f), left, right, 0.0f, 2.0f);
      const double fFar = EnergyDb(left, right, uiBegin);
      rig.Render(white, Direction(90.0f), left, right, 0.0f, plMaHrtfNode::NearFieldClosest);
      const double fNear = EnergyDb(left, right, uiBegin);
      HrtfReport("Hrtf/Loudness: from the side at 2 m %+.1f dB, at %.2f m %+.1f dB", fFar, plMaHrtfNode::NearFieldClosest, fNear);
      PL_TEST_BOOL(fNear - fFar <= 0.5 && fNear - fFar >= -3.0); // shaped, never louder
    }

    // no automatic fade: a new voice is at full level on its first sample (a steady level through the Pan tier, which
    // only delays and scales it)
    if (uiSet == 0)
    {
      plDynamicArray<float> dc;
      dc.SetCount(4800);
      for (float& f : dc)
        f = 0.25f;

      rig.SetTier(plAudioHrtfTier::Pan);
      rig.Render(dc, Direction(30.0f), left, right);
      rig.SetTier(plAudioHrtfTier::Full);

      plUInt32 uiFirst = 0;
      while (uiFirst < left.GetCount() && plMath::Abs(left[uiFirst]) < 1e-6f && plMath::Abs(right[uiFirst]) < 1e-6f)
        ++uiFirst;

      const bool bStarted = uiFirst < left.GetCount();
      const float fFirst = bStarted ? plMath::Max(plMath::Abs(left[uiFirst]), plMath::Abs(right[uiFirst])) : 0.0f;
      const float fLater = plMath::Max(plMath::Abs(left[4000]), plMath::Abs(right[4000]));
      HrtfReport("Hrtf/Loudness: first sample (frame %u) %.4f, steady %.4f", uiFirst, fFirst, fLater);
      PL_TEST_BOOL(bStarted);
      PL_TEST_BOOL(fFirst >= 0.99f * fLater);
    }
  }

  // the safety limiter: a mix far over full scale (peaks +8 dBFS) never leaves above -1 dBFS; a normal level is left
  // alone
  {
    plAudioSafetyLimiter limiter;
    limiter.Prepare(s_uiRate);

    plDynamicArray<float> stereo;
    for (plUInt32 i = 0; i < white.GetCount(); ++i)
    {
      stereo.PushBack(white[i] * 64.0f); // white peaks at 0.0375 here
      stereo.PushBack(white[(i + 7) % white.GetCount()] * 64.0f);
    }

    float fInputPeak = 0.0f;
    for (float f : stereo)
      fInputPeak = plMath::Max(fInputPeak, plMath::Abs(f));

    limiter.Process(stereo.GetData(), stereo.GetCount() / 2, 2);

    float fOutputPeak = 0.0f;
    for (float f : stereo)
      fOutputPeak = plMath::Max(fOutputPeak, plMath::Abs(f));

    HrtfReport("Hrtf/Loudness: limiter: input peak %+.1f dBFS, output peak %+.2f dBFS, %llu frames reduced", 20.0 * std::log10(fInputPeak), 20.0 * std::log10(fOutputPeak), limiter.GetLimitedFrames());
    PL_TEST_BOOL(fInputPeak > 1.0f);
    PL_TEST_BOOL(fOutputPeak <= std::pow(10.0f, plAudioSafetyLimiter::DefaultCeilingDb / 20.0f) + 1e-5f);

    plAudioSafetyLimiter quiet;
    quiet.Prepare(s_uiRate);
    plDynamicArray<float> normal;
    for (float f : white)
    {
      normal.PushBack(f);
      normal.PushBack(f);
    }
    quiet.Process(normal.GetData(), normal.GetCount() / 2, 2);
    PL_TEST_INT(quiet.GetLimitedFrames(), 0);
  }
}

PL_CREATE_SIMPLE_TEST(Hrtf, BackendParametricHead)
{
  // the parametric head as the profile's choice, and standing in while no measured set loads
  plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton();
  if (!PL_TEST_BOOL(pBackend != nullptr))
    return;

  plCVarInt* pMode = static_cast<plCVarInt*>(plCVar::FindCVarByName("PlasmaAudio.HeadphoneMode"));
  plCVarInt* pModel = static_cast<plCVarInt*>(plCVar::FindCVarByName("PlasmaAudio.HrtfHeadModel"));
  plCVarString* pSet = static_cast<plCVarString*>(plCVar::FindCVarByName("PlasmaAudio.HrtfSet"));
  if (!PL_TEST_BOOL(pMode != nullptr && pModel != nullptr && pSet != nullptr))
    return;

  const int iOldMode = *pMode;
  const int iOldModel = *pModel;
  const plString sOldSet = *pSet;
  PL_SCOPE_EXIT(*pMode = iOldMode; *pModel = iOldModel; *pSet = sOldSet);

  *pMode = 1;

  // chosen: no data needed
  {
    *pModel = 1;
    pBackend->Startup();
    const plString sDescription = pBackend->GetOutputDescription();
    HrtfReport("Hrtf/BackendParametricHead: %s", sDescription.GetData());
    PL_TEST_BOOL(pBackend->IsHeadphoneOutput());
    PL_TEST_BOOL(plAudioSpatializer::GetActive() == pBackend->GetHrtfSpatializer());
    PL_TEST_BOOL(sDescription.FindSubString("parametric head, HRTF") != nullptr);
    pBackend->Shutdown();
  }

  // the measured set is wanted but missing (the test app does not mount the package's assets, and the file does not
  // exist): headphone mode stays on with the parametric head instead of panning for speakers
  {
    *pModel = 0;
    *pSet = "MissingHrtfSet/DoesNotExist.plAudioHrtf";
    pBackend->Startup();
    const plString sDescription = pBackend->GetOutputDescription();
    HrtfReport("Hrtf/BackendParametricHead: %s", sDescription.GetData());
    PL_TEST_BOOL(pBackend->IsHeadphoneOutput());
    PL_TEST_BOOL(sDescription.FindSubString("parametric head until the measured set loads") != nullptr);
    pBackend->Shutdown();
  }
}

PL_CREATE_SIMPLE_TEST(Hrtf, OrbitTest)
{
  // the listening test: noise circling the head through the active spatializer, louder on the side it passes
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plAudioHrtfSpatializer spatializer;
  if (!PL_TEST_RESULT(spatializer.Prepare(set, plOfflineAudioEngine::SampleRate, plOfflineAudioEngine::Channels, 256, 2)))
    return;

  plAudioSpatializer::SetActive(&spatializer);
  PL_SCOPE_EXIT(plAudioSpatializer::SetActive(nullptr));

  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  ma_engine_listener_set_direction(engine.GetEngine(), 0, 1.0f, 0.0f, 0.0f);
  ma_engine_listener_set_world_up(engine.GetEngine(), 0, 0.0f, 0.0f, -1.0f);

  plCVarFloat* pSeconds = static_cast<plCVarFloat*>(plCVar::FindCVarByName("PlasmaAudio.HrtfOrbitSeconds"));
  if (!PL_TEST_BOOL(pSeconds != nullptr))
    return;
  const float fOldSeconds = *pSeconds;
  PL_SCOPE_EXIT(*pSeconds = fOldSeconds);
  *pSeconds = 4.0f;

  plAudioOrbitTest orbit;
  plDynamicArray<float> left, right;
  double fRightSide = 0.0, fLeftSide = 0.0; // right minus left in dB while the noise is to the right / to the left
  plUInt32 uiRight = 0, uiLeft = 0;

  for (plUInt32 b = 0; b < 400; ++b) // 4 s, one circle
  {
    orbit.Update(engine.GetEngine(), true, plOfflineAudioEngine::GetBlockDuration());
    const plVec3 d = orbit.GetDirection();

    const plUInt32 uiStart = left.GetCount();
    engine.RenderBlocksStereo(1, nullptr, left, right);

    if (b > 10 && plMath::Abs(d.y) > 0.8f)
    {
      const double fDb = 20.0 * std::log10((Rms(right, uiStart, right.GetCount()) + 1e-9) / (Rms(left, uiStart, left.GetCount()) + 1e-9));
      if (d.y > 0.0f)
      {
        fRightSide += fDb;
        ++uiRight;
      }
      else
      {
        fLeftSide += fDb;
        ++uiLeft;
      }
    }
  }

  PL_TEST_BOOL(orbit.IsPlaying());
  PL_TEST_INT(spatializer.TakeStats().m_uiVoices[plAudioHrtfTier::Full], 1);

  if (PL_TEST_BOOL(uiRight > 0 && uiLeft > 0))
  {
    // the routing and orientation are what is checked: pink noise straight to the side gives about 6 dB (see
    // Lateralisation), the 50 degrees around it a little less
    HrtfReport("Hrtf/OrbitTest: right - left %+.1f dB while the noise is on the right, %+.1f dB on the left", fRightSide / uiRight, fLeftSide / uiLeft);
    PL_TEST_BOOL(fRightSide / uiRight > 3.0);
    PL_TEST_BOOL(fLeftSide / uiLeft < -3.0);
  }

  orbit.Update(engine.GetEngine(), false, plOfflineAudioEngine::GetBlockDuration());
  PL_TEST_BOOL(!orbit.IsPlaying());
  PL_TEST_INT(spatializer.TakeStats().m_uiVoices[plAudioHrtfTier::Full], 0);
}

PL_CREATE_SIMPLE_TEST(Hrtf, DataRoundTrips)
{
  PL_TEST_BLOCK(plTestBlock::Enabled, "Platform config: version 2 keeps the headphone settings, version 1 gets the defaults")
  {
    plPlasmaAudioPlatformConfig config;
    config.m_eHeadphoneMode = plAudioHeadphoneMode::Speakers;
    config.m_sHrtfSet = "Sounds/Wide.plAudioHrtf";
    config.m_eHrtfQuality = plAudioHrtfQuality::Low;
    config.m_uiHrtfMaxVoices = 7;
    config.m_uiPeriodMs = 15;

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
    PL_TEST_INT(loaded.m_eHeadphoneMode.GetValue(), plAudioHeadphoneMode::Speakers);
    PL_TEST_STRING(loaded.m_sHrtfSet, "Sounds/Wide.plAudioHrtf");
    PL_TEST_INT(loaded.m_eHrtfQuality.GetValue(), plAudioHrtfQuality::Low);
    PL_TEST_INT(loaded.m_uiHrtfMaxVoices, 7);
    PL_TEST_INT(loaded.m_uiPeriodMs, 15);

    // a version 1 chunk, as 2.2.2 wrote it
    plDefaultMemoryStreamStorage v1;
    {
      plMemoryStreamWriter writer(&v1);
      plChunkStreamWriter chunk(writer);
      chunk.BeginStream(1);
      chunk.BeginChunk("plPlasmaAudioPlatformConfig", 1);
      chunk << plString("wasapi");
      chunk << plEnum<plAudioSpeakerLayout>(plAudioSpeakerLayout::Stereo);
      chunk << plUInt32(48000);
      chunk << plUInt32(10);
      chunk << true;
      chunk << plEnum<plAudioSuspendPolicy>(plAudioSuspendPolicy::StopAll);
      chunk << 120.0f;
      chunk.EndChunk();
      chunk.EndStream();
    }

    plPlasmaAudioPlatformConfig old;
    old.m_eHeadphoneMode = plAudioHeadphoneMode::Speakers;
    old.m_uiHrtfMaxVoices = 3;
    {
      plMemoryStreamReader reader(&v1);
      plChunkStreamReader chunk(reader);
      chunk.BeginStream();
      old.LoadRuntimeData(chunk);
      chunk.EndStream();
    }
    PL_TEST_STRING(old.m_sBackend, "wasapi");
    PL_TEST_INT(old.m_eSuspendPolicy.GetValue(), plAudioSuspendPolicy::StopAll);
    PL_TEST_INT(old.m_eHeadphoneMode.GetValue(), plAudioHeadphoneMode::Auto);
    PL_TEST_INT(old.m_eHrtfQuality.GetValue(), plAudioHrtfQuality::High);
    PL_TEST_INT(old.m_uiHrtfMaxVoices, 32);

    plPlasmaAudioPlatformConfig quest;
    quest.SetPlatformDefaults("Android");
    PL_TEST_INT(quest.m_eHeadphoneMode.GetValue(), plAudioHeadphoneMode::Headphones);
    PL_TEST_INT(quest.m_eHrtfQuality.GetValue(), plAudioHrtfQuality::Low);
    PL_TEST_INT(quest.m_uiHrtfMaxVoices, 12);
  }

  PL_TEST_BLOCK(plTestBlock::Enabled, "Profiler snapshot: version 5 keeps tiers and headphones, version 4 reads without them")
  {
    plAudioProfilingSnapshot snapshot;
    snapshot.m_uiRealVoices = 2;
    snapshot.m_Voices.SetCount(2);
    snapshot.m_Voices[0].m_sEvent = "Gun";
    snapshot.m_Voices[0].m_uiSpatializerTier = plAudioHrtfTier::Full;
    snapshot.m_Voices[1].m_sEvent = "Wind";
    snapshot.m_Voices[1].m_uiSpatializerTier = plAudioHrtfTier::Lite;
    snapshot.m_bHeadphoneOutput = true;
    snapshot.m_sHeadphoneMode = "Headphones (Auto: headset form factor)";
    snapshot.m_fHrtfMicroseconds = 123.5f;
    snapshot.m_uiHrtfMaxFullVoices = 32;

    plDynamicArray<plUInt8> bytes;
    {
      plMemoryStreamContainerWrapperStorage<plDynamicArray<plUInt8>> storage(&bytes);
      plMemoryStreamWriter writer(&storage);
      snapshot.Write(writer);
    }

    plAudioProfilingSnapshot read;
    {
      plRawMemoryStreamReader reader(bytes.GetData(), bytes.GetCount());
      PL_TEST_RESULT(read.Read(reader));
    }
    if (PL_TEST_INT(read.m_Voices.GetCount(), 2))
    {
      PL_TEST_INT(read.m_Voices[0].m_uiSpatializerTier, plAudioHrtfTier::Full);
      PL_TEST_INT(read.m_Voices[1].m_uiSpatializerTier, plAudioHrtfTier::Lite);
    }
    PL_TEST_BOOL(read.m_bHeadphoneOutput);
    PL_TEST_STRING(read.m_sHeadphoneMode, snapshot.m_sHeadphoneMode);
    PL_TEST_FLOAT(read.m_fHrtfMicroseconds, 123.5f, 0.0f);
    PL_TEST_INT(read.m_uiHrtfMaxFullVoices, 32);

    // the same data marked version 4: the reader stops before the version 5 section
    bytes[0] = 4;
    plAudioProfilingSnapshot old;
    {
      plRawMemoryStreamReader reader(bytes.GetData(), bytes.GetCount());
      PL_TEST_RESULT(old.Read(reader));
    }
    if (PL_TEST_INT(old.m_Voices.GetCount(), 2))
      PL_TEST_INT(old.m_Voices[0].m_uiSpatializerTier, plAudioVoiceSnapshotEntry::NoSpatializerTier);
    PL_TEST_BOOL(!old.m_bHeadphoneOutput);
    PL_TEST_BOOL(old.m_sHeadphoneMode.IsEmpty());
  }
}

PL_CREATE_SIMPLE_TEST(Hrtf, Cost)
{
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plDynamicArray<float> noise;
  MakePinkNoise(noise, 480, 9);
  plDynamicArray<float> input, output;
  input.SetCount(2 * 480);
  output.SetCount(2 * 480);
  for (plUInt32 i = 0; i < 480; ++i)
    input[2 * i] = input[2 * i + 1] = noise[i];

  struct Case
  {
    const char* m_szName;
    plUInt32 m_uiVoices;
    plUInt32 m_uiIrLength;
    plAudioHrtfTier::Enum m_eTier;
  };

  const Case cases[] = {
    {"High, 32 voices", 32, 256, plAudioHrtfTier::Full},
    {"High, 64 voices", 64, 256, plAudioHrtfTier::Full},
    {"Low, 12 voices", 12, 128, plAudioHrtfTier::Full},
    {"Low, 32 voices", 32, 128, plAudioHrtfTier::Full},
    {"Lite, 64 voices", 64, 256, plAudioHrtfTier::Lite},
  };

  double fHigh32 = 0.0;
  for (const Case& c : cases)
  {
    plDynamicArray<plUniquePtr<NodeRig>> rigs;
    for (plUInt32 v = 0; v < c.m_uiVoices; ++v)
    {
      plUniquePtr<NodeRig> pRig = PL_DEFAULT_NEW(NodeRig);
      if (!PL_TEST_BOOL(pRig->Prepare(set, c.m_uiIrLength)))
        return;
      pRig->SetTier(c.m_eTier);
      rigs.PushBack(std::move(pRig));
    }

    // every voice moves by 2 degrees per period, so each one blends a new response every 10 ms
    constexpr plUInt32 uiPeriods = 60;
    plStopwatch sw;
    for (plUInt32 p = 0; p < uiPeriods; ++p)
    {
      for (plUInt32 v = 0; v < c.m_uiVoices; ++v)
      {
        rigs[v]->SetPlacement(Direction(v * 11.0f + p * 2.0f, 10.0f));
        plMiniAudioHrtf::ProcessNode(&rigs[v]->m_Node, input.GetData(), output.GetData(), 480);
      }
    }
    const double fPerPeriodUs = sw.GetRunningTotal().GetMicroseconds() / uiPeriods;
    HrtfReport("Hrtf/Cost: %s (%u taps, %s): %.0f us per 10 ms period, %.2f us per voice", c.m_szName, c.m_uiIrLength, plAudioHrtfTier::GetName(c.m_eTier), fPerPeriodUs, fPerPeriodUs / c.m_uiVoices);

    if (c.m_uiVoices == 32 && c.m_uiIrLength == 256 && c.m_eTier == plAudioHrtfTier::Full)
      fHigh32 = fPerPeriodUs;
  }

  // the plan's budget on desktop: High with 32 voices within 1.5 ms per 10 ms period
  PL_TEST_BOOL(fHigh32 > 0.0 && fHigh32 <= 1500.0);
}

PL_CREATE_SIMPLE_TEST(Hrtf, SpreadTailDrain)
{
  // A fully spread impulse, then silent input read in short, uneven buffers (32, 17 and 61 frames), as a device with a
  // small period would. The spread's all-pass decorrelators answer in echoes with silence between them, so the node may
  // say it has rung out (m_bTailDone, after which an ended voice's node is freed) only when nothing it still holds can
  // be heard: everything it outputs after that, kept running here, must stay below -120 dBFS, the level it calls quiet
  // (checking only its output lets an echo at about -100 dBFS through after the node is freed). Without spread it must
  // say so soon after its block, delays, response and fades.
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  const plUInt32 reads[] = {32, 17, 61};
  const float spreads[] = {1.0f, 0.0f};
  for (float fSpread : spreads)
  {
    NodeRig rig;
    if (!PL_TEST_BOOL(rig.Prepare(set)))
      return;
    rig.SetPlacement(plVec3(1, 1, 0).GetNormalized(), 2.0f, fSpread);
    rig.SetTier(plAudioHrtfTier::Full);

    // the impulse at frame 512, after the tier has settled on silence
    constexpr plUInt32 uiImpulseAt = 512;
    constexpr plUInt32 uiTotal = 48000;
    plDynamicArray<float> mono;
    mono.SetCount(uiTotal + 64);
    mono[uiImpulseAt] = 1.0f;

    plDynamicArray<float> left;
    plDynamicArray<float> right;
    plUInt32 uiDoneAt = 0;
    for (plUInt32 uiPos = 0, r = 0; uiPos < uiTotal; ++r)
    {
      const plUInt32 uiFrames = reads[r % PL_ARRAY_SIZE(reads)];
      rig.Process(mono, uiPos, uiFrames, left, right);
      uiPos += uiFrames;
      if (uiDoneAt == 0 && uiPos > uiImpulseAt + 64 && rig.m_Node.m_bTailDone.load())
        uiDoneAt = uiPos;
    }

    float fPeak = 0.0f;
    float fAfterDone = 0.0f;
    for (plUInt32 i = 0; i < left.GetCount(); ++i)
    {
      const float fSample = plMath::Max(plMath::Abs(left[i]), plMath::Abs(right[i]));
      fPeak = plMath::Max(fPeak, fSample);
      if (uiDoneAt > 0 && i >= uiDoneAt)
        fAfterDone = plMath::Max(fAfterDone, fSample);
    }

    HrtfReport("Hrtf/SpreadTailDrain: spread %.0f%%, peak %.3f; rung out %u frames after the impulse (tail %u frames), largest sample after that %.1e", fSpread * 100.0f, fPeak, uiDoneAt > 0 ? uiDoneAt - uiImpulseAt : 0, rig.m_Node.m_uiTailFrames, fAfterDone);
    if (!PL_TEST_BOOL_MSG(uiDoneAt > 0, "spread %.0f%%: the node never rang out", fSpread * 100.0f))
      continue;
    PL_TEST_BOOL_MSG(fAfterDone < 1e-6f,"spread %.0f%%: %.1e after the node said it had rung out", fSpread * 100.0f, fAfterDone);
    if (fSpread == 0.0f)
    {
      PL_TEST_BOOL_MSG(uiDoneAt - uiImpulseAt <= rig.m_Node.m_uiTailFrames + 3 * 61, "without spread it rang out %u frames after the impulse", uiDoneAt - uiImpulseAt);
    }
  }
}

PL_CREATE_SIMPLE_TEST(Hrtf, ReleaseAfterSilence)
{
  // A voice silent long enough for its node to ring out (m_bTailDone), then a last click, then its end. The update
  // thread can see the voice end before the device thread has processed the click, and a node freed on that stale
  // m_bTailDone loses the click. Here the release comes first, as in that race: the node must not count as drained until
  // a buffer begun after the release has rung out, so the click plays out in full before it does.
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  NodeRig rig;
  if (!PL_TEST_BOOL(rig.Prepare(set)))
    return;
  rig.SetPlacement(plVec3(1, 1, 0).GetNormalized(), 2.0f, 0.0f);
  rig.SetTier(plAudioHrtfTier::Full);

  constexpr plUInt32 uiBuffer = 480;
  constexpr plUInt32 uiSilence = 20 * uiBuffer;
  constexpr plUInt32 uiClickAt = uiSilence + 100;
  constexpr plUInt32 uiTotal = uiSilence + 20 * uiBuffer;
  plDynamicArray<float> mono;
  mono.SetCount(uiTotal);
  mono[uiClickAt] = 1.0f;

  plDynamicArray<float> left;
  plDynamicArray<float> right;
  plUInt32 uiPos = 0;
  for (; uiPos < uiSilence; uiPos += uiBuffer)
    rig.Process(mono, uiPos, uiBuffer, left, right);

  const bool bQuietBefore = rig.m_Node.m_bTailDone.load();
  PL_TEST_BOOL(bQuietBefore);
  PL_TEST_BOOL(!plMiniAudioHrtf::HasDrainedSinceRelease(&rig.m_Node));

  // the voice ends: released before the device thread has processed the buffer with the click
  plMiniAudioHrtf::MarkReleased(&rig.m_Node);
  PL_TEST_BOOL_MSG(!plMiniAudioHrtf::HasDrainedSinceRelease(&rig.m_Node), "drained at the release, on the quiet state from before it");

  plUInt32 uiDrainedAt = 0;
  for (; uiPos < uiTotal; uiPos += uiBuffer)
  {
    rig.Process(mono, uiPos, uiBuffer, left, right);
    if (uiDrainedAt == 0 && plMiniAudioHrtf::HasDrainedSinceRelease(&rig.m_Node))
      uiDrainedAt = uiPos + uiBuffer;
  }

  float fClickPeak = 0.0f;
  float fAfterDrained = 0.0f;
  for (plUInt32 i = uiSilence; i < left.GetCount(); ++i)
  {
    const float fSample = plMath::Max(plMath::Abs(left[i]), plMath::Abs(right[i]));
    if (uiDrainedAt == 0 || i < uiDrainedAt)
      fClickPeak = plMath::Max(fClickPeak, fSample);
    else
      fAfterDrained = plMath::Max(fAfterDrained, fSample);
  }

  HrtfReport("Hrtf/ReleaseAfterSilence: rung out before the release %d; drained %u frames after the click (tail %u frames); click peak %.3f before that, largest sample after %.1e", bQuietBefore ? 1 : 0, uiDrainedAt > 0 ? uiDrainedAt - uiClickAt : 0, rig.m_Node.m_uiTailFrames, fClickPeak, fAfterDrained);
  if (!PL_TEST_BOOL_MSG(uiDrainedAt > 0, "the node never drained after the release"))
    return;
  PL_TEST_BOOL(uiDrainedAt > uiClickAt + rig.m_Node.m_uiTailFrames);
  PL_TEST_BOOL(fClickPeak > 0.01f);
  PL_TEST_BOOL(fAfterDrained < 1e-6f);

  // released again with nothing more to play: drained within the tail and a buffer or two, counted from the release
  const plUInt32 uiSecondRelease = uiPos;
  plMiniAudioHrtf::MarkReleased(&rig.m_Node);
  PL_TEST_BOOL(!plMiniAudioHrtf::HasDrainedSinceRelease(&rig.m_Node));
  mono.SetCount(uiTotal + 20 * uiBuffer);
  plUInt32 uiSecondDrainedAt = 0;
  for (; uiPos < mono.GetCount() && uiSecondDrainedAt == 0; uiPos += uiBuffer)
  {
    rig.Process(mono, uiPos, uiBuffer, left, right);
    if (plMiniAudioHrtf::HasDrainedSinceRelease(&rig.m_Node))
      uiSecondDrainedAt = uiPos + uiBuffer;
  }
  PL_TEST_BOOL(uiSecondDrainedAt > 0 && uiSecondDrainedAt - uiSecondRelease <= rig.m_Node.m_uiTailFrames + 3 * uiBuffer);
}
