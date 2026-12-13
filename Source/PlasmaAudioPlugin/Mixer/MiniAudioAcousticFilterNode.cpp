#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/Math/Math.h>
#include <PlasmaAudioPlugin/Mixer/MiniAudioAcousticFilterNode.h>

namespace
{
  constexpr plUInt32 kBands = plMaAcousticFilterNode::BandCount;
  constexpr float kLowShelfHz = 800.0f;
  constexpr float kHighShelfHz = 8000.0f;
  constexpr float kCenterHz[kBands] = {400.0f, 2500.0f, 15000.0f};

  /// Band gains are clamped to this range; 96 dB below is silence for any practical purpose.
  constexpr float kMinDb = -96.0f;
  constexpr float kMaxDb = 24.0f;

  /// A band closer than this to its target (dB) lands on it.
  constexpr float kSnapDb = 0.001f;

  using Biquad = plMaAcousticFilterNode::Biquad;
  using Geometry = plMaAcousticFilterNode::Geometry;

  plInt32 FloatToBits(float f)
  {
    plInt32 i;
    plMemoryUtils::Copy(reinterpret_cast<plUInt8*>(&i), reinterpret_cast<const plUInt8*>(&f), sizeof(float));
    return i;
  }

  float BitsToFloat(plInt32 i)
  {
    float f;
    plMemoryUtils::Copy(reinterpret_cast<plUInt8*>(&f), reinterpret_cast<const plUInt8*>(&i), sizeof(float));
    return f;
  }

  struct Settings
  {
    float m_fGainDb = 0.0f;
    float m_fLowShelfDb = 0.0f;
    float m_fHighShelfDb = 0.0f;
  };

  float AngularFrequency(float fHz, plUInt32 uiSampleRate)
  {
    // a centre above the Nyquist frequency of a low sample rate is read just below it
    const float fNyquist = 0.5f * static_cast<float>(uiSampleRate);
    return 2.0f * plMath::Pi<float>() * plMath::Min(fHz, 0.92f * fNyquist) / static_cast<float>(uiSampleRate);
  }

  void Trig(float fOmega, float* out_pTrig)
  {
    out_pTrig[0] = plMath::Cos(plAngle::MakeFromRadian(fOmega));
    out_pTrig[1] = plMath::Sin(plAngle::MakeFromRadian(fOmega));
    out_pTrig[2] = plMath::Cos(plAngle::MakeFromRadian(2.0f * fOmega));
    out_pTrig[3] = plMath::Sin(plAngle::MakeFromRadian(2.0f * fOmega));
  }

  /// RBJ cookbook shelf with slope 1, normalized by a0.
  Biquad MakeShelf(bool bHigh, float fGainDb, float fCos, float fSin)
  {
    Biquad q;
    if (fGainDb == 0.0f)
      return q;

    const float A = plMath::Pow(10.0f, fGainDb / 40.0f);
    const float fTwoSqrtAAlpha = plMath::Sqrt(A) * fSin * plMath::Sqrt(2.0f);

    float b0, b1, b2, a0, a1, a2;
    if (!bHigh)
    {
      b0 = A * ((A + 1.0f) - (A - 1.0f) * fCos + fTwoSqrtAAlpha);
      b1 = 2.0f * A * ((A - 1.0f) - (A + 1.0f) * fCos);
      b2 = A * ((A + 1.0f) - (A - 1.0f) * fCos - fTwoSqrtAAlpha);
      a0 = (A + 1.0f) + (A - 1.0f) * fCos + fTwoSqrtAAlpha;
      a1 = -2.0f * ((A - 1.0f) + (A + 1.0f) * fCos);
      a2 = (A + 1.0f) + (A - 1.0f) * fCos - fTwoSqrtAAlpha;
    }
    else
    {
      b0 = A * ((A + 1.0f) + (A - 1.0f) * fCos + fTwoSqrtAAlpha);
      b1 = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * fCos);
      b2 = A * ((A + 1.0f) + (A - 1.0f) * fCos - fTwoSqrtAAlpha);
      a0 = (A + 1.0f) - (A - 1.0f) * fCos + fTwoSqrtAAlpha;
      a1 = 2.0f * ((A - 1.0f) - (A + 1.0f) * fCos);
      a2 = (A + 1.0f) - (A - 1.0f) * fCos - fTwoSqrtAAlpha;
    }

    const float fInvA0 = 1.0f / a0;
    q.m_fB0 = b0 * fInvA0;
    q.m_fB1 = b1 * fInvA0;
    q.m_fB2 = b2 * fInvA0;
    q.m_fA1 = a1 * fInvA0;
    q.m_fA2 = a2 * fInvA0;
    return q;
  }

  Biquad MakeLowShelf(const Geometry& g, float fGainDb) { return MakeShelf(false, fGainDb, g.m_fLowCos, g.m_fLowSin); }
  Biquad MakeHighShelf(const Geometry& g, float fGainDb) { return MakeShelf(true, fGainDb, g.m_fHighCos, g.m_fHighSin); }

  /// The magnitude in dB at the angular frequency whose cos w, sin w, cos 2w and sin 2w are given.
  float MagnitudeDb(const Biquad& q, const float* pTrig)
  {
    const float fNumRe = q.m_fB0 + q.m_fB1 * pTrig[0] + q.m_fB2 * pTrig[2];
    const float fNumIm = -(q.m_fB1 * pTrig[1] + q.m_fB2 * pTrig[3]);
    const float fDenRe = 1.0f + q.m_fA1 * pTrig[0] + q.m_fA2 * pTrig[2];
    const float fDenIm = -(q.m_fA1 * pTrig[1] + q.m_fA2 * pTrig[3]);

    const float fNum = fNumRe * fNumRe + fNumIm * fNumIm;
    const float fDen = plMath::Max(fDenRe * fDenRe + fDenIm * fDenIm, 1e-30f);
    return 10.0f * plMath::Log10(plMath::Max(fNum / fDen, 1e-30f));
  }

  Geometry MakeGeometry(plUInt32 uiSampleRate)
  {
    Geometry g;

    float fTrig[4];
    Trig(AngularFrequency(kLowShelfHz, uiSampleRate), fTrig);
    g.m_fLowCos = fTrig[0];
    g.m_fLowSin = fTrig[1];
    Trig(AngularFrequency(kHighShelfHz, uiSampleRate), fTrig);
    g.m_fHighCos = fTrig[0];
    g.m_fHighSin = fTrig[1];

    for (plUInt32 b = 0; b < kBands; ++b)
      Trig(AngularFrequency(kCenterHz[b], uiSampleRate), g.m_fCenter[b]);

    // each shelf's share of its gain at each centre, read at a typical 12 dB
    constexpr float fProbeDb = 12.0f;
    const Biquad low = MakeLowShelf(g, fProbeDb);
    const Biquad high = MakeHighShelf(g, fProbeDb);
    for (plUInt32 b = 0; b < kBands; ++b)
    {
      g.m_fLowShare[b] = MagnitudeDb(low, g.m_fCenter[b]) / fProbeDb;
      g.m_fHighShare[b] = MagnitudeDb(high, g.m_fCenter[b]) / fProbeDb;
    }

    return g;
  }

  /// Solves x for [1 low high] x = d at the three centres (Cramer's rule).
  Settings SolveLinear(const Geometry& g, const float* d)
  {
    const float* a = g.m_fLowShare;
    const float* b = g.m_fHighShare;

    auto Det = [](float m00, float m01, float m02, float m10, float m11, float m12, float m20, float m21, float m22)
    {
      return m00 * (m11 * m22 - m12 * m21) - m01 * (m10 * m22 - m12 * m20) + m02 * (m10 * m21 - m11 * m20);
    };

    const float fDet = Det(1, a[0], b[0], 1, a[1], b[1], 1, a[2], b[2]);
    if (plMath::Abs(fDet) < 1e-6f)
      return {d[1], d[0] - d[1], d[2] - d[1]};

    Settings s;
    s.m_fGainDb = Det(d[0], a[0], b[0], d[1], a[1], b[1], d[2], a[2], b[2]) / fDet;
    s.m_fLowShelfDb = plMath::Clamp(Det(1, d[0], b[0], 1, d[1], b[1], 1, d[2], b[2]) / fDet, -60.0f, 60.0f);
    s.m_fHighShelfDb = plMath::Clamp(Det(1, a[0], d[0], 1, a[1], d[1], 1, a[2], d[2]) / fDet, -60.0f, 60.0f);
    return s;
  }

  /// The linear solve, then two corrections against the exact response at the centres.
  Settings SolveExact(const Geometry& g, const float* pBandDb)
  {
    Settings s = SolveLinear(g, pBandDb);

    for (plUInt32 uiIteration = 0; uiIteration < 2; ++uiIteration)
    {
      const Biquad low = MakeLowShelf(g, s.m_fLowShelfDb);
      const Biquad high = MakeHighShelf(g, s.m_fHighShelfDb);

      float fResidual[kBands];
      for (plUInt32 b = 0; b < kBands; ++b)
        fResidual[b] = pBandDb[b] - (s.m_fGainDb + MagnitudeDb(low, g.m_fCenter[b]) + MagnitudeDb(high, g.m_fCenter[b]));

      const Settings delta = SolveLinear(g, fResidual);
      s.m_fGainDb += delta.m_fGainDb;
      s.m_fLowShelfDb = plMath::Clamp(s.m_fLowShelfDb + delta.m_fLowShelfDb, -60.0f, 60.0f);
      s.m_fHighShelfDb = plMath::Clamp(s.m_fHighShelfDb + delta.m_fHighShelfDb, -60.0f, 60.0f);
    }

    return s;
  }

  bool IsOpen(const float* pDb)
  {
    return pDb[0] == 0.0f && pDb[1] == 0.0f && pDb[2] == 0.0f;
  }

  void ClearState(plMaAcousticFilterNode* pNode)
  {
    plMemoryUtils::ZeroFill(&pNode->m_LowState[0][0], plMaAcousticFilterNode::MaxChannels * 2);
    plMemoryUtils::ZeroFill(&pNode->m_HighState[0][0], plMaAcousticFilterNode::MaxChannels * 2);
    pNode->m_LowShelf = {};
    pNode->m_HighShelf = {};
    pNode->m_fGain = 1.0f;
  }

  /// Sets the shelves for the node's current band gains and returns the broadband gain.
  float ApplyCurrent(plMaAcousticFilterNode* pNode, bool bExact)
  {
    if (IsOpen(pNode->m_fCurrentDb))
    {
      pNode->m_LowShelf = {};
      pNode->m_HighShelf = {};
      return 1.0f;
    }

    const Geometry& g = pNode->m_Geometry;
    const Settings s = bExact ? SolveExact(g, pNode->m_fCurrentDb) : SolveLinear(g, pNode->m_fCurrentDb);
    pNode->m_LowShelf = MakeLowShelf(g, s.m_fLowShelfDb);
    pNode->m_HighShelf = MakeHighShelf(g, s.m_fHighShelfDb);
    return plMath::Pow(10.0f, s.m_fGainDb / 20.0f);
  }

  PL_ALWAYS_INLINE float RunBiquad(const Biquad& q, float* pState, float x)
  {
    // transposed direct form II
    const float y = q.m_fB0 * x + pState[0];
    pState[0] = q.m_fB1 * x - q.m_fA1 * y + pState[1];
    pState[1] = q.m_fB2 * x - q.m_fA2 * y;
    return y;
  }
} // namespace

static void plMaAcousticFilterNodeProcess(ma_node* pNodeBase, const float** ppFramesIn, ma_uint32* pFrameCountIn, float** ppFramesOut, ma_uint32* pFrameCountOut)
{
  PL_IGNORE_UNUSED(pFrameCountIn);

  auto* pNode = reinterpret_cast<plMaAcousticFilterNode*>(pNodeBase);
  const ma_uint32 uiFrames = *pFrameCountOut;
  const plUInt32 uiChannels = pNode->m_uiChannels;

  float fTarget[kBands];
  for (plUInt32 b = 0; b < kBands; ++b)
    fTarget[b] = BitsToFloat(pNode->m_iTargetDbBits[b]);

  // open and staying open: the input unchanged
  if (IsOpen(fTarget) && IsOpen(pNode->m_fCurrentDb))
  {
    plMemoryUtils::Copy(ppFramesOut[0], ppFramesIn[0], static_cast<size_t>(uiFrames) * uiChannels);
    return;
  }

  // a time constant that covers 90 % of a change in the given time
  constexpr float fLn10 = 2.302585093f;
  const float fAttackTau = plMath::Max(BitsToFloat(pNode->m_iAttackMsBits), 0.0f) * 0.001f / fLn10;
  const float fReleaseTau = plMath::Max(BitsToFloat(pNode->m_iReleaseMsBits), 0.0f) * 0.001f / fLn10;

  const float* pIn = ppFramesIn[0];
  float* pOut = ppFramesOut[0];

  for (ma_uint32 uiStart = 0; uiStart < uiFrames; uiStart += plMaAcousticFilterNode::StepFrames)
  {
    const ma_uint32 uiCount = plMath::Min<ma_uint32>(plMaAcousticFilterNode::StepFrames, uiFrames - uiStart);
    const float fStep = static_cast<float>(uiCount) / static_cast<float>(pNode->m_uiSampleRate);

    bool bChanged = false;
    bool bSettled = true;
    for (plUInt32 b = 0; b < kBands; ++b)
    {
      const float fDiff = fTarget[b] - pNode->m_fCurrentDb[b];
      if (fDiff == 0.0f)
        continue;

      bChanged = true;
      const float fTau = (fDiff < 0.0f) ? fAttackTau : fReleaseTau;
      const float fNext = (fTau <= 0.0f) ? fTarget[b] : pNode->m_fCurrentDb[b] + fDiff * (1.0f - plMath::Exp(-fStep / fTau));
      pNode->m_fCurrentDb[b] = (plMath::Abs(fTarget[b] - fNext) < kSnapDb) ? fTarget[b] : fNext;
      bSettled = bSettled && pNode->m_fCurrentDb[b] == fTarget[b];
    }

    // gliding: the cheap solve; the step that lands on the targets: the exact one, which stays until the next change
    const float fPrevGain = pNode->m_fGain;
    const float fGain = bChanged ? ApplyCurrent(pNode, bSettled) : fPrevGain;

    // fully open again: the rest passes through, and the filters start from rest next time
    if (IsOpen(pNode->m_fCurrentDb) && IsOpen(fTarget) && fPrevGain == 1.0f)
    {
      const size_t uiOffset = static_cast<size_t>(uiStart) * uiChannels;
      plMemoryUtils::Copy(pOut + uiOffset, pIn + uiOffset, static_cast<size_t>(uiFrames - uiStart) * uiChannels);
      ClearState(pNode);
      return;
    }

    const float fGainStep = (fGain - fPrevGain) / static_cast<float>(uiCount);
    for (ma_uint32 i = 0; i < uiCount; ++i)
    {
      const float g = fPrevGain + fGainStep * static_cast<float>(i + 1);
      const size_t uiBase = static_cast<size_t>(uiStart + i) * uiChannels;
      for (plUInt32 c = 0; c < uiChannels; ++c)
      {
        float x = pIn[uiBase + c];
        x = RunBiquad(pNode->m_LowShelf, pNode->m_LowState[c], x);
        x = RunBiquad(pNode->m_HighShelf, pNode->m_HighState[c], x);
        pOut[uiBase + c] = g * x;
      }
    }

    pNode->m_fGain = fGain;
  }
}

static ma_node_vtable g_plMaAcousticFilterNodeVTable = {plMaAcousticFilterNodeProcess, nullptr, 1, 1, 0};

plResult plMiniAudioDsp::InitAcousticFilterNode(ma_engine* pEngine, plMaAcousticFilterNode* pNode, const float* pBandDb, const ma_allocation_callbacks* pCallbacks)
{
  pNode->m_bValid = false;
  pNode->m_uiChannels = ma_engine_get_channels(pEngine);
  pNode->m_uiSampleRate = ma_engine_get_sample_rate(pEngine);

  if (pNode->m_uiChannels == 0 || pNode->m_uiChannels > plMaAcousticFilterNode::MaxChannels)
    return PL_FAILURE;

  pNode->m_Geometry = MakeGeometry(pNode->m_uiSampleRate);

  ClearState(pNode);
  for (plUInt32 b = 0; b < kBands; ++b)
  {
    const float fDb = (pBandDb != nullptr) ? plMath::Clamp(pBandDb[b], kMinDb, kMaxDb) : 0.0f;
    pNode->m_fCurrentDb[b] = fDb;
    pNode->m_iTargetDbBits[b] = FloatToBits(fDb);
  }
  pNode->m_iAttackMsBits = FloatToBits(120.0f);
  pNode->m_iReleaseMsBits = FloatToBits(60.0f);

  // starts at the band gains, not on the way to them
  pNode->m_fGain = ApplyCurrent(pNode, true);

  ma_node_config cfg = ma_node_config_init();
  cfg.vtable = &g_plMaAcousticFilterNodeVTable;
  cfg.pInputChannels = &pNode->m_uiChannels;
  cfg.pOutputChannels = &pNode->m_uiChannels;

  if (ma_node_init(ma_engine_get_node_graph(pEngine), &cfg, pCallbacks, &pNode->m_Base) != MA_SUCCESS)
    return PL_FAILURE;

  pNode->m_bValid = true;
  return PL_SUCCESS;
}

void plMiniAudioDsp::UninitAcousticFilterNode(plMaAcousticFilterNode* pNode, const ma_allocation_callbacks* pCallbacks)
{
  if (!pNode->m_bValid)
    return;

  ma_node_uninit(&pNode->m_Base, pCallbacks);
  pNode->m_bValid = false;
}

void plMiniAudioDsp::SetAcousticFilter(plMaAcousticFilterNode* pNode, const float* pBandDb, float fAttackMs, float fReleaseMs)
{
  if (!pNode->m_bValid)
    return;

  pNode->m_iAttackMsBits = FloatToBits(fAttackMs);
  pNode->m_iReleaseMsBits = FloatToBits(fReleaseMs);

  // each band is read on its own; a chunk that sees a mix of old and new bands only starts the transition one band early
  for (plUInt32 b = 0; b < kBands; ++b)
    pNode->m_iTargetDbBits[b] = FloatToBits(plMath::Clamp(pBandDb[b], kMinDb, kMaxDb));
}

float plMiniAudioDsp::GetAcousticFilterResponseDb(const float* pBandDb, float fFrequency, plUInt32 uiSampleRate)
{
  float fDb[kBands];
  for (plUInt32 b = 0; b < kBands; ++b)
    fDb[b] = plMath::Clamp(pBandDb[b], kMinDb, kMaxDb);

  if (IsOpen(fDb))
    return 0.0f;

  const Geometry g = MakeGeometry(uiSampleRate);
  const Settings s = SolveExact(g, fDb);

  float fTrig[4];
  Trig(AngularFrequency(fFrequency, uiSampleRate), fTrig);
  return s.m_fGainDb + MagnitudeDb(MakeLowShelf(g, s.m_fLowShelfDb), fTrig) + MagnitudeDb(MakeHighShelf(g, s.m_fHighShelfDb), fTrig);
}
