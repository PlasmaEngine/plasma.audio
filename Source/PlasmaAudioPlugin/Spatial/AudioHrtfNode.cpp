#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/Time/Time.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfNode.h>

#include <cmath>

const char* plAudioHrtfTier::GetName(Enum tier)
{
  switch (tier)
  {
    case Full:
      return "Full";
    case Lite:
      return "Lite";
    case Pan:
      return "Pan";
  }
  return "?";
}

namespace
{
  // decorrelating allpass delays at 48 kHz (scaled to the set's rate) and gains, left and right: no two delays or
  // sums of them line up within a millisecond, and the gains have opposite signs, so the ears share little
  constexpr plUInt32 s_DecorrelatorDelays[2][plMaHrtfNode::NumDecorrelatorStages] = {{113, 337, 557}, {179, 263, 467}};
  constexpr float s_DecorrelatorGains[2] = {0.6f, -0.6f};

  plUInt32 NextPowerOfTwo(plUInt32 x)
  {
    plUInt32 v = 1;
    while (v < x)
      v <<= 1;
    return v;
  }

  void AllocateLine(plMaHrtfNode::DelayLine& ref_line, plUInt32 uiMaxDelay)
  {
    const plUInt32 uiSize = NextPowerOfTwo(uiMaxDelay + 4);
    ref_line.m_Buffer.Allocate(uiSize);
    ref_line.m_uiMask = uiSize - 1;
    ref_line.m_uiWrite = 0;
  }

  void ClearLine(plMaHrtfNode::DelayLine& ref_line)
  {
    if (ref_line.m_Buffer.GetData() != nullptr)
      plMemoryUtils::ZeroFill(ref_line.m_Buffer.GetData(), ref_line.m_Buffer.GetCount());
    ref_line.m_uiWrite = 0;
  }

  PL_FORCE_INLINE void WriteLine(plMaHrtfNode::DelayLine& ref_line, float fValue)
  {
    ref_line.m_uiWrite = (ref_line.m_uiWrite + 1) & ref_line.m_uiMask;
    ref_line.m_Buffer.GetData()[ref_line.m_uiWrite] = fValue;
  }

  /// The sample written fDelay frames ago (fDelay >= 1), with third-order Lagrange interpolation.
  PL_FORCE_INLINE float ReadLine(const plMaHrtfNode::DelayLine& line, float fDelay)
  {
    const plInt32 k = static_cast<plInt32>(fDelay);
    const float f = fDelay - static_cast<float>(k);
    const float* b = line.m_Buffer.GetData();
    const plUInt32 m = line.m_uiMask;
    const plUInt32 w = line.m_uiWrite;

    const float pm1 = b[(w - static_cast<plUInt32>(k - 1)) & m];
    const float p0 = b[(w - static_cast<plUInt32>(k)) & m];
    const float p1 = b[(w - static_cast<plUInt32>(k + 1)) & m];
    const float p2 = b[(w - static_cast<plUInt32>(k + 2)) & m];

    const float fm1 = f + 1.0f;
    const float fp1 = f - 1.0f;
    const float fp2 = f - 2.0f;
    return -f * fp1 * fp2 * (1.0f / 6.0f) * pm1 + fm1 * fp1 * fp2 * 0.5f * p0 - fm1 * f * fp2 * 0.5f * p1 + fm1 * f * fp1 * (1.0f / 6.0f) * p2;
  }

  PL_FORCE_INLINE float ProcessAllpass(plMaHrtfNode::Allpass& ref_ap, float x)
  {
    float* pBuffer = ref_ap.m_Buffer.GetData();
    const float fDelayed = pBuffer[ref_ap.m_uiIndex];
    const float v = x + ref_ap.m_fGain * fDelayed;
    pBuffer[ref_ap.m_uiIndex] = v;
    ref_ap.m_uiIndex = ref_ap.m_uiIndex + 1 < ref_ap.m_Buffer.GetCount() ? ref_ap.m_uiIndex + 1 : 0;
    return fDelayed - ref_ap.m_fGain * v;
  }

  /// The parameters a placement asks for; the chunk ramps from the current ones to these.
  struct Targets
  {
    float m_fDelay[2];
    float m_fEarGain[2];
    float m_fNearCoeff[2];
    float m_fShadowCoeff[2];
    float m_fLiteGain[2];
    float m_fPanGain[2];
  };

  void ComputeTargets(const plMaHrtfNode* p, const plVec3& vDirection, float fDistance, const plAudioHrtfBlend& blend, Targets& out_t)
  {
    const plAudioHrtfSet* pSet = p->m_pSet;
    out_t.m_fDelay[0] = 0.0f;
    out_t.m_fDelay[1] = 0.0f;
    for (plUInt32 c = 0; c < 3; ++c)
    {
      out_t.m_fDelay[0] += blend.m_fWeight[c] * pSet->GetDelayLeft(blend.m_uiDirection[c]);
      out_t.m_fDelay[1] += blend.m_fWeight[c] * pSet->GetDelayRight(blend.m_uiDirection[c]);
    }

    const float fRight = plMath::Max(0.0f, vDirection.y);
    const float fLeft = plMath::Max(0.0f, -vDirection.y);
    const float fBehind = plMath::Max(0.0f, -vDirection.x);

    // Near field, from NearFieldDistance to NearFieldClosest, growing with the inverse distance as the level
    // difference of a close source does: from the side up to 15 dB more between the ears (the shape of a near ear at
    // +6 dB and a far ear at -9 dB), and the far ear's low pass closing from 20 kHz to 2 kHz. Only the far ear is
    // turned down, never the near one up: the near field shapes the difference between the ears, the distance curve
    // alone makes a close source louder.
    const float fNear = plMath::Clamp((1.0f / plMath::Max(fDistance, 0.01f) - 1.0f / plMaHrtfNode::NearFieldDistance) /
                                        (1.0f / plMaHrtfNode::NearFieldClosest - 1.0f / plMaHrtfNode::NearFieldDistance),
      0.0f, 1.0f);
    const float fNearSide[2] = {fLeft, fRight}; // how much each ear faces the source
    const float fFarSide[2] = {fRight, fLeft};
    for (plUInt32 e = 0; e < 2; ++e)
    {
      out_t.m_fEarGain[e] = (1.0f + fNear * fNearSide[e]) * (1.0f - fNear * 0.645f * fFarSide[e]);
      const float fCutoff = plMath::Lerp(20000.0f, 2000.0f, fNear * fFarSide[e]);
      out_t.m_fNearCoeff[e] = fNear * fFarSide[e] > 0.0f ? std::exp(-2.0f * plMath::Pi<float>() * plMath::Min(fCutoff, 0.45f * p->m_uiSampleRate) / p->m_uiSampleRate) : 0.0f;
    }
    {
      const float fNorm = 1.0f / (1.0f + fNear * plMath::Max(fLeft, fRight)); // the nearer ear back to 1
      out_t.m_fEarGain[0] *= fNorm;
      out_t.m_fEarGain[1] *= fNorm;
    }

    // Lite: the head shadows the far ear (a low pass down to 1.8 kHz and up to -5 dB), a little more from behind
    const float fShadow[2] = {fRight, fLeft};
    for (plUInt32 e = 0; e < 2; ++e)
    {
      const float fCutoff = plMath::Lerp(18000.0f, 1800.0f, fShadow[e]) * (1.0f - 0.35f * fBehind);
      out_t.m_fShadowCoeff[e] = std::exp(-2.0f * plMath::Pi<float>() * plMath::Min(fCutoff, 0.45f * p->m_uiSampleRate) / p->m_uiSampleRate);
      out_t.m_fLiteGain[e] = 1.0f - 0.45f * fShadow[e];
    }
    {
      // equal power, like Pan: the ears together as loud as a panned voice from every direction
      const float fEnergy = out_t.m_fLiteGain[0] * out_t.m_fLiteGain[0] + out_t.m_fLiteGain[1] * out_t.m_fLiteGain[1];
      const float fNorm = 1.0f / std::sqrt(plMath::Max(fEnergy, 1e-6f));
      out_t.m_fLiteGain[0] *= fNorm;
      out_t.m_fLiteGain[1] *= fNorm;
    }

    // Pan: equal power across the lateral axis
    const float fAngle = (plMath::Clamp(vDirection.y, -1.0f, 1.0f) + 1.0f) * 0.25f * plMath::Pi<float>();
    out_t.m_fPanGain[0] = std::cos(fAngle);
    out_t.m_fPanGain[1] = std::sin(fAngle);
  }

  void ProcessChunk(plMaHrtfNode* p, const float* pInput, float* pOutput, plUInt32 n)
  {
    const plAudioHrtfSet* pSet = p->m_pSet;
    const plUInt32 uiChannels = p->m_uiChannels;

    plVec3 vDirection(p->m_fDirectionX.load(std::memory_order_relaxed), p->m_fDirectionY.load(std::memory_order_relaxed), p->m_fDirectionZ.load(std::memory_order_relaxed));
    if (!vDirection.IsValid() || vDirection.NormalizeIfNotZero(plVec3(1, 0, 0)).Failed())
      vDirection.Set(1, 0, 0);

    const float fDistance = plMath::Max(p->m_fDistance.load(std::memory_order_relaxed), 0.0f);
    const float fSpreadTarget = plMath::Clamp(p->m_fSpread.load(std::memory_order_relaxed), 0.0f, 1.0f);
    const plUInt32 uiRequested = plMath::Min<plUInt32>(p->m_uiRequestedTier.load(std::memory_order_relaxed), plAudioHrtfTier::Pan);

    // tier changes: the first chunk starts at the requested tier; later ones crossfade, and Full warms up first
    if (p->m_bFirstChunk)
    {
      p->m_uiActiveTier_DeviceThread = uiRequested;
      p->m_uiFadeLeft = 0;
    }
    else if (p->m_uiFadeLeft == 0 && uiRequested != p->m_uiActiveTier_DeviceThread)
    {
      if (uiRequested != plAudioHrtfTier::Full || (p->m_bConvolverRunning && p->m_uiWarmFrames >= plMaHrtfNode::WarmupFrames))
      {
        p->m_uiFadeFromTier = p->m_uiActiveTier_DeviceThread;
        p->m_uiActiveTier_DeviceThread = uiRequested;
        p->m_uiFadeLeft = plMaHrtfNode::FadeFrames;
      }
    }

    const plUInt32 uiActive = p->m_uiActiveTier_DeviceThread;
    const bool bFading = p->m_uiFadeLeft > 0;
    const bool bWarming = uiRequested == plAudioHrtfTier::Full && uiActive != plAudioHrtfTier::Full;
    const bool bNeedFull = uiActive == plAudioHrtfTier::Full || (bFading && p->m_uiFadeFromTier == plAudioHrtfTier::Full) || bWarming;
    const bool bNeedLite = uiActive == plAudioHrtfTier::Lite || (bFading && p->m_uiFadeFromTier == plAudioHrtfTier::Lite);
    const bool bNeedPan = uiActive == plAudioHrtfTier::Pan || (bFading && p->m_uiFadeFromTier == plAudioHrtfTier::Pan);

    // the convolver runs only while Full is heard or about to be
    if (bNeedFull && !p->m_bConvolverRunning)
    {
      p->m_Convolver.Reset();
      ClearLine(p->m_EarLine[0]);
      ClearLine(p->m_EarLine[1]);
      p->m_bConvolverRunning = true;
      p->m_bResponseApplied = false;
      p->m_uiWarmFrames = p->m_bFirstChunk ? plMaHrtfNode::WarmupFrames : 0;
    }
    else if (!bNeedFull && p->m_bConvolverRunning)
    {
      p->m_bConvolverRunning = false;
      p->m_bResponseApplied = false;
      p->m_uiWarmFrames = 0;
    }

    plAudioHrtfBlend blend;
    pSet->Lookup(vDirection, blend);

    if (p->m_bConvolverRunning && (!p->m_bResponseApplied || vDirection.Dot(p->m_vAppliedDirection) < plMaHrtfNode::DirectionThresholdCos))
    {
      float* pLeft = p->m_Response.GetData();
      float* pRight = pLeft + p->m_uiIrLength;
      float fUnusedLeft, fUnusedRight;
      pSet->Blend(blend, p->m_uiIrLength, pLeft, pRight, fUnusedLeft, fUnusedRight);

      const float* responses[2] = {pLeft, pRight};
      p->m_Convolver.SetImpulseResponses(responses, p->m_uiIrLength, p->m_bResponseApplied);
      p->m_bResponseApplied = true;
      p->m_vAppliedDirection = vDirection;
    }

    Targets t;
    ComputeTargets(p, vDirection, fDistance, blend, t);

    if (p->m_bFirstChunk)
    {
      for (plUInt32 e = 0; e < 2; ++e)
      {
        p->m_fDelay[e] = t.m_fDelay[e];
        p->m_fEarGain[e] = t.m_fEarGain[e];
        p->m_fNearCoeff[e] = t.m_fNearCoeff[e];
        p->m_fShadowCoeff[e] = t.m_fShadowCoeff[e];
        p->m_fLiteGain[e] = t.m_fLiteGain[e];
        p->m_fPanGain[e] = t.m_fPanGain[e];
      }
      p->m_fSpreadMix = fSpreadTarget;
      p->m_bFirstChunk = false;
    }

    // downmix to mono
    float* pMono = p->m_Scratch.GetData();
    float* pConv[2] = {pMono + plMaHrtfNode::BlockSize, pMono + 2 * plMaHrtfNode::BlockSize};
    const float fDownmix = 1.0f / static_cast<float>(uiChannels);
    for (plUInt32 i = 0; i < n; ++i)
    {
      float fSum = 0.0f;
      for (plUInt32 c = 0; c < uiChannels; ++c)
        fSum += pInput[i * uiChannels + c];
      pMono[i] = fSum * fDownmix;
    }

    if (p->m_bConvolverRunning)
    {
      p->m_Convolver.Process(pMono, pConv, n);
      p->m_uiWarmFrames = plMath::Min(p->m_uiWarmFrames + n, plMaHrtfNode::WarmupFrames);
    }

    const bool bSpread = fSpreadTarget > 0.0f || p->m_fSpreadMix > 0.0f;
    const float fInvN = 1.0f / static_cast<float>(n);
    const float fLatency = static_cast<float>(p->m_uiLatency);

    for (plUInt32 i = 0; i < n; ++i)
    {
      const float r = static_cast<float>(i + 1) * fInvN; // ramp of the per-chunk parameters

      WriteLine(p->m_MonoLine, pMono[i]);
      if (p->m_bConvolverRunning)
      {
        WriteLine(p->m_EarLine[0], pConv[0][i]);
        WriteLine(p->m_EarLine[1], pConv[1][i]);
      }

      float fOut[2] = {0.0f, 0.0f};
      const float fFade = bFading ? static_cast<float>(plMaHrtfNode::FadeFrames - p->m_uiFadeLeft) / plMaHrtfNode::FadeFrames : 1.0f;

      for (plUInt32 e = 0; e < 2; ++e)
      {
        // the interaural delay follows its target at a limited rate
        const float fStep = plMath::Clamp(t.m_fDelay[e] - p->m_fDelay[e], -plMaHrtfNode::DelaySlewFramesPerFrame, plMaHrtfNode::DelaySlewFramesPerFrame);
        p->m_fDelay[e] += fStep;

        const float fEarGain = plMath::Lerp(p->m_fEarGain[e], t.m_fEarGain[e], r);
        float fFull = 0.0f, fLite = 0.0f, fPan = 0.0f;

        if (bNeedFull)
          fFull = p->m_fFullGain * fEarGain * ReadLine(p->m_EarLine[e], 1.0f + p->m_fDelay[e]);

        if (bNeedLite)
        {
          const float a = plMath::Lerp(p->m_fShadowCoeff[e], t.m_fShadowCoeff[e], r);
          p->m_fShadowState[e] = (1.0f - a) * ReadLine(p->m_MonoLine, fLatency + p->m_fDelay[e]) + a * p->m_fShadowState[e];
          fLite = fEarGain * plMath::Lerp(p->m_fLiteGain[e], t.m_fLiteGain[e], r) * p->m_fShadowState[e];
        }

        if (bNeedPan)
          fPan = plMath::Lerp(p->m_fPanGain[e], t.m_fPanGain[e], r) * ReadLine(p->m_MonoLine, fLatency);

        const float fTier[3] = {fFull, fLite, fPan};
        fOut[e] = bFading ? plMath::Lerp(fTier[p->m_uiFadeFromTier], fTier[uiActive], fFade) : fTier[uiActive];

        // near field: the far ear's low pass (the state runs while it is open, so it never steps in)
        const float a = plMath::Lerp(p->m_fNearCoeff[e], t.m_fNearCoeff[e], r);
        p->m_fNearState[e] = (1.0f - a) * fOut[e] + a * p->m_fNearState[e];
        fOut[e] = p->m_fNearState[e];
      }

      if (bSpread)
      {
        const float fSpread = plMath::Lerp(p->m_fSpreadMix, fSpreadTarget, r);
        const float fSource = ReadLine(p->m_MonoLine, fLatency);
        for (plUInt32 e = 0; e < 2; ++e)
        {
          float fWide = fSource;
          for (plUInt32 s = 0; s < plMaHrtfNode::NumDecorrelatorStages; ++s)
            fWide = ProcessAllpass(p->m_Decorrelator[e][s], fWide);

          fOut[e] = plMath::Lerp(fOut[e], 0.7071f * fWide, fSpread);
        }
      }

      if (p->m_uiFadeLeft > 0)
        --p->m_uiFadeLeft;

      // a new voice fades in, so nothing starts at full level with a click
      if (p->m_uiStartFadeLeft > 0)
      {
        const float fStart = 1.0f - static_cast<float>(p->m_uiStartFadeLeft) / p->m_uiStartFadeFrames;
        fOut[0] *= fStart;
        fOut[1] *= fStart;
        --p->m_uiStartFadeLeft;
      }

      float* pFrame = pOutput + i * uiChannels;
      if (uiChannels == 1)
      {
        pFrame[0] = 0.5f * (fOut[0] + fOut[1]);
      }
      else
      {
        pFrame[0] = fOut[0];
        pFrame[1] = fOut[1];
        for (plUInt32 c = 2; c < uiChannels; ++c)
          pFrame[c] = 0.0f;
      }
    }

    for (plUInt32 e = 0; e < 2; ++e)
    {
      p->m_fEarGain[e] = t.m_fEarGain[e];
      p->m_fNearCoeff[e] = t.m_fNearCoeff[e];
      p->m_fShadowCoeff[e] = t.m_fShadowCoeff[e];
      p->m_fLiteGain[e] = t.m_fLiteGain[e];
      p->m_fPanGain[e] = t.m_fPanGain[e];
    }
    p->m_fSpreadMix = fSpreadTarget;
    p->m_uiActiveTier.store(static_cast<plUInt8>(p->m_uiActiveTier_DeviceThread), std::memory_order_relaxed);
  }

  void plMaHrtfNodeProcess(ma_node* pNodeBase, const float** ppFramesIn, ma_uint32* pFrameCountIn, float** ppFramesOut, ma_uint32* pFrameCountOut)
  {
    PL_IGNORE_UNUSED(pFrameCountIn);
    auto* pNode = reinterpret_cast<plMaHrtfNode*>(pNodeBase);

    const plTime tStart = pNode->m_pCostNanoseconds != nullptr ? plTime::Now() : plTime::MakeZero();
    plMiniAudioHrtf::ProcessNode(pNode, ppFramesIn[0], ppFramesOut[0], *pFrameCountOut);

    if (pNode->m_pCostNanoseconds != nullptr)
      pNode->m_pCostNanoseconds->fetch_add(static_cast<plUInt64>((plTime::Now() - tStart).GetNanoseconds()), std::memory_order_relaxed);
  }

  ma_node_vtable g_plMaHrtfNodeVTable = {plMaHrtfNodeProcess, nullptr, 1, 1, 0};
} // namespace

plResult plMiniAudioHrtf::PrepareNode(plMaHrtfNode* pNode, const plAudioHrtfSet* pSet, plUInt32 uiIrLength, plUInt32 uiChannels)
{
  if (pSet == nullptr || !pSet->IsValid() || uiChannels == 0 || pNode->m_bAttached)
    return PL_FAILURE;

  pNode->m_pSet = pSet;
  pNode->m_uiSampleRate = pSet->GetSampleRate();
  pNode->m_uiChannels = uiChannels;
  pNode->m_uiIrLength = plMath::Clamp(uiIrLength, 1u, pSet->GetIrLength());
  pNode->m_uiLatency = plMaHrtfNode::BlockSize + 1;
  pNode->m_fFullGain = pSet->GetLoudnessGain();
  pNode->m_uiStartFadeFrames = plMath::Max(1u, static_cast<plUInt32>(plMaHrtfNode::StartFadeSeconds * pNode->m_uiSampleRate));

  if (pNode->m_Convolver.Configure(plMaHrtfNode::BlockSize, pNode->m_uiIrLength, 2).Failed())
    return PL_FAILURE;

  const plUInt32 uiMaxDelay = static_cast<plUInt32>(std::ceil(pSet->GetMaxDelay())) + 2;
  AllocateLine(pNode->m_MonoLine, pNode->m_uiLatency + uiMaxDelay);
  AllocateLine(pNode->m_EarLine[0], 1 + uiMaxDelay);
  AllocateLine(pNode->m_EarLine[1], 1 + uiMaxDelay);

  for (plUInt32 e = 0; e < 2; ++e)
  {
    for (plUInt32 s = 0; s < plMaHrtfNode::NumDecorrelatorStages; ++s)
    {
      const plUInt32 uiDelay = plMath::Max(1u, static_cast<plUInt32>(static_cast<plUInt64>(s_DecorrelatorDelays[e][s]) * pNode->m_uiSampleRate / 48000));
      pNode->m_Decorrelator[e][s].m_Buffer.Allocate(uiDelay);
      pNode->m_Decorrelator[e][s].m_fGain = s_DecorrelatorGains[e];
    }
  }

  pNode->m_Scratch.Allocate(3 * plMaHrtfNode::BlockSize);
  pNode->m_Response.Allocate(2 * pNode->m_uiIrLength);

  ResetNode(pNode);
  return PL_SUCCESS;
}

void plMiniAudioHrtf::FreeNode(plMaHrtfNode* pNode)
{
  PL_ASSERT_DEV(!pNode->m_bAttached, "The HRTF node must be detached before it is freed.");

  // the convolver keeps its buffers until the node is destroyed
  pNode->m_MonoLine.m_Buffer.Allocate(0);
  pNode->m_EarLine[0].m_Buffer.Allocate(0);
  pNode->m_EarLine[1].m_Buffer.Allocate(0);
  for (auto& ear : pNode->m_Decorrelator)
  {
    for (auto& ap : ear)
      ap.m_Buffer.Allocate(0);
  }
  pNode->m_Scratch.Allocate(0);
  pNode->m_Response.Allocate(0);
  pNode->m_pSet = nullptr;
}

plResult plMiniAudioHrtf::AttachNode(ma_engine* pEngine, plMaHrtfNode* pNode, const ma_allocation_callbacks* pCallbacks)
{
  if (pNode->m_pSet == nullptr || pNode->m_bAttached || ma_engine_get_channels(pEngine) != pNode->m_uiChannels)
    return PL_FAILURE;

  ResetNode(pNode);

  ma_node_config cfg = ma_node_config_init();
  cfg.vtable = &g_plMaHrtfNodeVTable;
  cfg.pInputChannels = &pNode->m_uiChannels;
  cfg.pOutputChannels = &pNode->m_uiChannels;

  if (ma_node_init(ma_engine_get_node_graph(pEngine), &cfg, pCallbacks, &pNode->m_Base) != MA_SUCCESS)
    return PL_FAILURE;

  pNode->m_bAttached = true;
  return PL_SUCCESS;
}

void plMiniAudioHrtf::DetachNode(plMaHrtfNode* pNode, const ma_allocation_callbacks* pCallbacks)
{
  if (!pNode->m_bAttached)
    return;

  ma_node_uninit(&pNode->m_Base, pCallbacks);
  pNode->m_bAttached = false;
}

void plMiniAudioHrtf::ResetNode(plMaHrtfNode* pNode)
{
  pNode->m_Convolver.Reset();
  ClearLine(pNode->m_MonoLine);
  ClearLine(pNode->m_EarLine[0]);
  ClearLine(pNode->m_EarLine[1]);
  for (auto& ear : pNode->m_Decorrelator)
  {
    for (auto& ap : ear)
    {
      if (ap.m_Buffer.GetData() != nullptr)
        plMemoryUtils::ZeroFill(ap.m_Buffer.GetData(), ap.m_Buffer.GetCount());
      ap.m_uiIndex = 0;
    }
  }

  pNode->m_uiFadeLeft = 0;
  pNode->m_uiWarmFrames = 0;
  pNode->m_bConvolverRunning = false;
  pNode->m_bResponseApplied = false;
  pNode->m_bFirstChunk = true;
  pNode->m_fShadowState[0] = pNode->m_fShadowState[1] = 0.0f;
  pNode->m_fNearState[0] = pNode->m_fNearState[1] = 0.0f;
  pNode->m_fNearCoeff[0] = pNode->m_fNearCoeff[1] = 0.0f;
  pNode->m_uiStartFadeLeft = pNode->m_uiStartFadeFrames;

  pNode->m_fDirectionX.store(1.0f, std::memory_order_relaxed);
  pNode->m_fDirectionY.store(0.0f, std::memory_order_relaxed);
  pNode->m_fDirectionZ.store(0.0f, std::memory_order_relaxed);
  pNode->m_fDistance.store(1.0f, std::memory_order_relaxed);
  pNode->m_fSpread.store(0.0f, std::memory_order_relaxed);
}

void plMiniAudioHrtf::ProcessNode(plMaHrtfNode* pNode, const float* pInput, float* pOutput, plUInt32 uiFrames)
{
  // in chunks of at most one block, so the scratch buffers fit and parameters ramp over short spans
  plUInt32 uiDone = 0;
  while (uiDone < uiFrames)
  {
    const plUInt32 n = plMath::Min(uiFrames - uiDone, plMaHrtfNode::BlockSize);
    ProcessChunk(pNode, pInput + uiDone * pNode->m_uiChannels, pOutput + uiDone * pNode->m_uiChannels, n);
    uiDone += n;
  }
}
