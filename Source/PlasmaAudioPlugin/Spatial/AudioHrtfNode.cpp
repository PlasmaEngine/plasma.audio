#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/Time/Time.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicEncoder.h>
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
    case Ambi:
      return "Ambi";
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

  /// Frames from a voice going into the binaural field to the ears hearing it: the field convolves in blocks of the
  /// node's BlockSize (plAudioSoundFieldManager::BinauralBlockSize) and its filters carry the set's shared delay and
  /// lead-in and the modelling delay (m_uiAmbiFadeLag), as the Full tier's responses and delays do. Zero for a fade
  /// without Ambi.
  plUInt32 GetAmbiFadeLag(const plMaHrtfNode* p, plUInt32 uiFromTier, plUInt32 uiToTier)
  {
    const bool bAmbi = uiFromTier == plAudioHrtfTier::Ambi || uiToTier == plAudioHrtfTier::Ambi;
    if (!bAmbi || p->m_uiAmbiOrder == 0)
      return 0;
    return p->m_uiAmbiFadeLag > 0 ? p->m_uiAmbiFadeLag : plMaHrtfNode::BlockSize + p->m_uiExtraLatency;
  }

  /// Returns whether the chunk rendered any Ambi tier, heard or fading.
  bool ProcessChunk(plMaHrtfNode* p, const float* pInput, float* pOutput, float* pFieldOutput, plUInt32 n)
  {
    const plAudioHrtfSet* pSet = p->m_pSet;
    const plUInt32 uiChannels = p->m_uiChannels;

    plVec3 vDirection(p->m_fDirectionX.load(std::memory_order_relaxed), p->m_fDirectionY.load(std::memory_order_relaxed), p->m_fDirectionZ.load(std::memory_order_relaxed));
    if (!vDirection.IsValid() || vDirection.NormalizeIfNotZero(plVec3(1, 0, 0)).Failed())
      vDirection.Set(1, 0, 0);

    const float fDistance = plMath::Max(p->m_fDistance.load(std::memory_order_relaxed), 0.0f);
    const float fSpreadTarget = plMath::Clamp(p->m_fSpread.load(std::memory_order_relaxed), 0.0f, 1.0f);
    plUInt32 uiRequested = plMath::Min<plUInt32>(p->m_uiRequestedTier.load(std::memory_order_relaxed), plAudioHrtfTier::Ambi);
    if (uiRequested == plAudioHrtfTier::Ambi && p->m_uiAmbiOrder == 0)
      uiRequested = plAudioHrtfTier::Lite; // no field output to render into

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
        p->m_uiFadeLeft = plMaHrtfNode::FadeFrames + GetAmbiFadeLag(p, p->m_uiFadeFromTier, uiRequested);
      }
    }

    const plUInt32 uiActive = p->m_uiActiveTier_DeviceThread;
    const bool bFading = p->m_uiFadeLeft > 0;
    const plUInt32 uiAmbiLag = bFading ? GetAmbiFadeLag(p, p->m_uiFadeFromTier, uiActive) : 0;
    const plUInt32 uiFadeTotal = plMaHrtfNode::FadeFrames + uiAmbiLag;
    const bool bWarming = uiRequested == plAudioHrtfTier::Full && uiActive != plAudioHrtfTier::Full;
    const bool bNeedFull = uiActive == plAudioHrtfTier::Full || (bFading && p->m_uiFadeFromTier == plAudioHrtfTier::Full) || bWarming;
    const bool bNeedLite = uiActive == plAudioHrtfTier::Lite || (bFading && p->m_uiFadeFromTier == plAudioHrtfTier::Lite);
    const bool bNeedPan = uiActive == plAudioHrtfTier::Pan || (bFading && p->m_uiFadeFromTier == plAudioHrtfTier::Pan);
    const bool bNeedAmbi = uiActive == plAudioHrtfTier::Ambi || (bFading && p->m_uiFadeFromTier == plAudioHrtfTier::Ambi);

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

    // the Ambi tier's encoding gains: the spread keeps the level against how much of each order the binaural decoder
    // brings to the ears
    float ambiTarget[plAudioAmbisonics::MaxChannels];
    if (p->m_uiAmbiOrder > 0)
    {
      plAudioAmbisonicEncoder::ComputeGains(p->m_uiAmbiOrder, plAudioAmbisonics::ListenerSpaceToAmbiX(vDirection), fSpreadTarget, p->m_fAmbiDecoderWeights, ambiTarget);
    }

    if (p->m_bFirstChunk)
    {
      if (p->m_uiAmbiOrder > 0)
        plMemoryUtils::Copy(p->m_fAmbiGains, ambiTarget, p->m_uiAmbiChannels);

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
    const float fEarLatency = 1.0f + static_cast<float>(p->m_uiExtraLatency);
    const float fPanDelay = static_cast<float>(p->m_uiPanDelay);
    const bool bFieldOutput = pFieldOutput != nullptr && p->m_uiAmbiOrder > 0;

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

      // The field's share is set where the voice goes into the field and is heard uiAmbiLag frames later; the ears' tiers
      // are faded where they are heard. A fade with Ambi on one side therefore fades the field first and the ears
      // uiAmbiLag frames later, so both sides of the crossfade are heard over the same frames.
      const plUInt32 uiElapsed = bFading ? uiFadeTotal - p->m_uiFadeLeft : uiFadeTotal;
      const float fFieldFade = static_cast<float>(plMath::Min(uiElapsed, plMaHrtfNode::FadeFrames)) / plMaHrtfNode::FadeFrames;
      const float fFade = static_cast<float>(plMath::Min(uiElapsed - plMath::Min(uiElapsed, uiAmbiLag), plMaHrtfNode::FadeFrames)) / plMaHrtfNode::FadeFrames;

      for (plUInt32 e = 0; e < 2; ++e)
      {
        // the interaural delay follows its target at a limited rate
        const float fStep = plMath::Clamp(t.m_fDelay[e] - p->m_fDelay[e], -plMaHrtfNode::DelaySlewFramesPerFrame, plMaHrtfNode::DelaySlewFramesPerFrame);
        p->m_fDelay[e] += fStep;

        const float fEarGain = plMath::Lerp(p->m_fEarGain[e], t.m_fEarGain[e], r);
        float fFull = 0.0f, fLite = 0.0f, fPan = 0.0f;

        if (bNeedFull)
          fFull = p->m_fFullGain * fEarGain * ReadLine(p->m_EarLine[e], fEarLatency + p->m_fDelay[e]);

        if (bNeedLite)
        {
          const float a = plMath::Lerp(p->m_fShadowCoeff[e], t.m_fShadowCoeff[e], r);
          p->m_fShadowState[e] = (1.0f - a) * ReadLine(p->m_MonoLine, fLatency + p->m_fDelay[e]) + a * p->m_fShadowState[e];
          fLite = fEarGain * plMath::Lerp(p->m_fLiteGain[e], t.m_fLiteGain[e], r) * p->m_fShadowState[e];
        }

        // Pan has no time difference between the ears, but with fields it carries the field's delay (m_uiPanDelay, whole
        // frames, so the read is not smoothed); without it a set whose responses arrive late put Pan that much ahead of
        // the field, and a crossfade between them cancelled in part
        if (bNeedPan)
          fPan = plMath::Lerp(p->m_fPanGain[e], t.m_fPanGain[e], r) * ReadLine(p->m_MonoLine, fLatency + fPanDelay);

        // Ambi is heard through the field, so its share of the ears' output is silence
        const float fTier[4] = {fFull, fLite, fPan, 0.0f};
        fOut[e] = bFading ? plMath::Lerp(fTier[p->m_uiFadeFromTier], fTier[uiActive], fFade) : fTier[uiActive];

        // near field: the far ear's low pass (the state runs while it is open, so it never steps in)
        const float a = plMath::Lerp(p->m_fNearCoeff[e], t.m_fNearCoeff[e], r);
        p->m_fNearState[e] = (1.0f - a) * fOut[e] + a * p->m_fNearState[e];
        fOut[e] = p->m_fNearState[e];
      }

      // how much of the voice the field carries: as it goes into the field, and as the ears hear it
      float fAmbiShare = 0.0f;
      float fAmbiHeard = 0.0f;
      if (bNeedAmbi)
      {
        if (!bFading)
        {
          fAmbiShare = 1.0f;
          fAmbiHeard = 1.0f;
        }
        else
        {
          const bool bToAmbi = uiActive == plAudioHrtfTier::Ambi;
          fAmbiShare = bToAmbi ? fFieldFade : 1.0f - fFieldFade;
          fAmbiHeard = bToAmbi ? fFade : 1.0f - fFade;
        }
      }

      if (bFieldOutput)
      {
        float* pField = pFieldOutput + i * p->m_uiAmbiChannels;
        if (bNeedAmbi)
        {
          // the field's filters carry the ears' delays; the voice goes in one frame late like the ear lines' reads
          const float fSource = ReadLine(p->m_MonoLine, 1.0f) * fAmbiShare;
          for (plUInt32 c = 0; c < p->m_uiAmbiChannels; ++c)
            pField[c] = fSource * plMath::Lerp(p->m_fAmbiGains[c], ambiTarget[c], r);
        }
        else
        {
          for (plUInt32 c = 0; c < p->m_uiAmbiChannels; ++c)
            pField[c] = 0.0f;
        }
      }

      if (bSpread)
      {
        // the field widens the Ambi share itself (order weights); the decorrelators widen only the ears' share
        const float fSpread = plMath::Lerp(p->m_fSpreadMix, fSpreadTarget, r) * (1.0f - fAmbiHeard);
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

      // down to the average level of miniaudio's panning, which the speakers get
      fOut[0] *= plMaHrtfNode::PanLawGain;
      fOut[1] *= plMaHrtfNode::PanLawGain;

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
    if (p->m_uiAmbiOrder > 0)
      plMemoryUtils::Copy(p->m_fAmbiGains, ambiTarget, p->m_uiAmbiChannels);

    p->m_uiActiveTier.store(static_cast<plUInt8>(p->m_uiActiveTier_DeviceThread), std::memory_order_relaxed);
    return bNeedAmbi;
  }

  void plMaHrtfNodeProcess(ma_node* pNodeBase, const float** ppFramesIn, ma_uint32* pFrameCountIn, float** ppFramesOut, ma_uint32* pFrameCountOut)
  {
    PL_IGNORE_UNUSED(pFrameCountIn);
    auto* pNode = reinterpret_cast<plMaHrtfNode*>(pNodeBase);

    // null for the first buffer nothing fed (MA_NODE_FLAG_ALLOW_NULL_INPUT), silenced after that
    const float* pInput = ppFramesIn != nullptr ? ppFramesIn[0] : nullptr;

    const plTime tStart = pNode->m_pCostNanoseconds != nullptr ? plTime::Now() : plTime::MakeZero();
    plMiniAudioHrtf::ProcessNode(pNode, pInput, ppFramesOut[0], *pFrameCountOut, pNode->m_uiAmbiOrder > 0 ? ppFramesOut[1] : nullptr);

    if (pNode->m_pCostNanoseconds != nullptr)
      pNode->m_pCostNanoseconds->fetch_add(static_cast<plUInt64>((plTime::Now() - tStart).GetNanoseconds()), std::memory_order_relaxed);
  }

  // processed whether or not anything feeds it, so an ended voice's node plays out its tail
  constexpr ma_uint32 HrtfNodeFlags = MA_NODE_FLAG_CONTINUOUS_PROCESSING | MA_NODE_FLAG_ALLOW_NULL_INPUT;

  ma_node_vtable g_plMaHrtfNodeVTable = {plMaHrtfNodeProcess, nullptr, 1, 1, HrtfNodeFlags};

  // with the Ambi tier: output 1 carries the voice's ambiX encoding to the bus's sound field
  ma_node_vtable g_plMaHrtfNodeAmbiVTable = {plMaHrtfNodeProcess, nullptr, 1, 2, HrtfNodeFlags};

  // the input of a node nothing feeds, one block of the most channels
  float s_Silence[plMaHrtfNode::BlockSize * MA_MAX_CHANNELS] = {}; // never written
} // namespace

plResult plMiniAudioHrtf::PrepareNode(plMaHrtfNode* pNode, const plAudioHrtfSet* pSet, plUInt32 uiIrLength, plUInt32 uiChannels, plUInt32 uiAmbiOrder, plUInt32 uiExtraLatency)
{
  if (pSet == nullptr || !pSet->IsValid() || uiChannels == 0 || pNode->m_bAttached || uiAmbiOrder > plAudioAmbisonics::MaxOrder)
    return PL_FAILURE;

  pNode->m_uiAmbiOrder = uiAmbiOrder;
  pNode->m_uiAmbiChannels = uiAmbiOrder > 0 ? plAudioAmbisonics::GetNumChannels(uiAmbiOrder) : 0;
  pNode->m_uiExtraLatency = uiAmbiOrder > 0 ? uiExtraLatency : 0;

  pNode->m_pSet = pSet;
  pNode->m_uiSampleRate = pSet->GetSampleRate();
  pNode->m_uiChannels = uiChannels;
  pNode->m_uiIrLength = plMath::Clamp(uiIrLength, 1u, pSet->GetIrLength());
  pNode->m_uiLatency = plMaHrtfNode::BlockSize + 1 + pNode->m_uiExtraLatency;
  pNode->m_fFullGain = pSet->GetLoudnessGain();

  if (pNode->m_Convolver.Configure(plMaHrtfNode::BlockSize, pNode->m_uiIrLength, 2).Failed())
    return PL_FAILURE;

  const plUInt32 uiMaxDelay = static_cast<plUInt32>(std::ceil(pSet->GetMaxDelay())) + 2;
  AllocateLine(pNode->m_MonoLine, pNode->m_uiLatency + uiMaxDelay);
  AllocateLine(pNode->m_EarLine[0], 1 + pNode->m_uiExtraLatency + uiMaxDelay);
  AllocateLine(pNode->m_EarLine[1], 1 + pNode->m_uiExtraLatency + uiMaxDelay);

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

  // after the last input: the block and the delays, the response, and a crossfade or warm-up still under way
  pNode->m_uiTailFrames = pNode->m_uiLatency + uiMaxDelay + pNode->m_uiIrLength + plMaHrtfNode::WarmupFrames + plMaHrtfNode::FadeFrames;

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

  const ma_uint32 outputChannels[2] = {pNode->m_uiChannels, pNode->m_uiAmbiChannels};
  ma_node_config cfg = ma_node_config_init();
  cfg.vtable = pNode->m_uiAmbiOrder > 0 ? &g_plMaHrtfNodeAmbiVTable : &g_plMaHrtfNodeVTable;
  cfg.pInputChannels = &pNode->m_uiChannels;
  cfg.pOutputChannels = outputChannels;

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

  pNode->m_fDirectionX.store(1.0f, std::memory_order_relaxed);
  pNode->m_fDirectionY.store(0.0f, std::memory_order_relaxed);
  pNode->m_fDirectionZ.store(0.0f, std::memory_order_relaxed);
  pNode->m_fDistance.store(1.0f, std::memory_order_relaxed);
  pNode->m_fSpread.store(0.0f, std::memory_order_relaxed);
  pNode->m_bFieldOutputInUse.store(false, std::memory_order_relaxed);
  plMemoryUtils::ZeroFill(pNode->m_fAmbiGains, plAudioAmbisonics::MaxChannels);
  pNode->m_uiSilentFrames = 0;
  pNode->m_bTailDone.store(false, std::memory_order_relaxed);
  pNode->m_uiReleaseGeneration.store(0, std::memory_order_relaxed);
  pNode->m_uiDrainedGeneration.store(0, std::memory_order_relaxed);
  pNode->m_uiSeenRelease = 0;
}

void plMiniAudioHrtf::MarkReleased(plMaHrtfNode* pNode)
{
  pNode->m_uiReleaseGeneration.fetch_add(1, std::memory_order_acq_rel);
}

bool plMiniAudioHrtf::HasDrainedSinceRelease(const plMaHrtfNode* pNode)
{
  const plUInt32 uiRelease = pNode->m_uiReleaseGeneration.load(std::memory_order_acquire);
  return uiRelease != 0 && pNode->m_uiDrainedGeneration.load(std::memory_order_acquire) == uiRelease;
}

void plMiniAudioHrtf::ProcessNode(plMaHrtfNode* pNode, const float* pInput, float* pOutput, plUInt32 uiFrames, float* pFieldOutput)
{
  // m_uiSilentFrames counts the frames since the last input that was not silence; Quiet marks a node that has rung out
  // since. miniaudio passes null for the first buffer nothing fed, then its cached input buffer, silenced: both are
  // silence here. A live voice that is silent is processed the same way; only an ended one is freed on m_bTailDone.
  constexpr plUInt32 Quiet = 0xFFFFFFFFu;

  // A release seen for the first time: drain from the start, so a quiet state from before it (a silent spell of the live
  // voice, or a buffer processed before the voice's last input) cannot free the node. The voice's last input is in this
  // buffer or an earlier one, since the voice ended before the release.
  const plUInt32 uiRelease = pNode->m_uiReleaseGeneration.load(std::memory_order_acquire);
  if (uiRelease != pNode->m_uiSeenRelease)
  {
    pNode->m_uiSeenRelease = uiRelease;
    pNode->m_uiSilentFrames = 0;
    pNode->m_bTailDone.store(false, std::memory_order_relaxed);
  }

  bool bSilentInput = true;
  for (plUInt32 i = 0; pInput != nullptr && i < uiFrames * pNode->m_uiChannels; ++i)
  {
    if (pInput[i] != 0.0f)
    {
      bSilentInput = false;
      break;
    }
  }

  if (!bSilentInput)
  {
    pNode->m_uiSilentFrames = 0;
    pNode->m_bTailDone.store(false, std::memory_order_relaxed);
  }
  else if (pNode->m_uiSilentFrames == Quiet)
  {
    // rung out in an earlier buffer, which the bus and the field have both read by now
    pNode->m_bTailDone.store(true, std::memory_order_release);
    pNode->m_uiDrainedGeneration.store(uiRelease, std::memory_order_release);
  }

  // in chunks of at most one block, so the scratch buffers fit and parameters ramp over short spans
  plUInt32 uiDone = 0;
  bool bFieldInUse = false;
  while (uiDone < uiFrames)
  {
    const plUInt32 n = plMath::Min(uiFrames - uiDone, plMaHrtfNode::BlockSize);
    const float* pChunkIn = pInput != nullptr ? pInput + uiDone * pNode->m_uiChannels : s_Silence;
    bFieldInUse |= ProcessChunk(pNode, pChunkIn, pOutput + uiDone * pNode->m_uiChannels, pFieldOutput != nullptr ? pFieldOutput + uiDone * pNode->m_uiAmbiChannels : nullptr, n);
    uiDone += n;
  }

  // Whether any of this buffer carries Ambi, not only its end: the field reads output 1 after the bus has read the ears,
  // so the buffer that ends a fade away from Ambi still holds field samples until the field's turn. The flag clears in
  // the next buffer, by when the field has taken them.
  if (uiFrames > 0)
    pNode->m_bFieldOutputInUse.store(bFieldInUse, std::memory_order_relaxed);

  // With silent input past the block, delays, response and fades, only the spread's all-pass decorrelators can still
  // hold sound. Their output comes in echoes with silence between them, so a quiet buffer alone says nothing: the node
  // has rung out once a whole buffer is below -120 dBFS and so is everything the decorrelators hold (when the spread
  // runs them). The next buffer says so (m_bTailDone).
  if (bSilentInput && pNode->m_uiSilentFrames != Quiet)
  {
    pNode->m_uiSilentFrames = plMath::Min(pNode->m_uiSilentFrames + uiFrames, Quiet - 1);
    if (pNode->m_uiSilentFrames >= pNode->m_uiTailFrames)
    {
      constexpr float fQuiet = 1e-6f;
      float fPeak = 0.0f;
      for (plUInt32 i = 0; i < uiFrames * pNode->m_uiChannels; ++i)
        fPeak = plMath::Max(fPeak, plMath::Abs(pOutput[i]));
      for (plUInt32 i = 0; pFieldOutput != nullptr && i < uiFrames * pNode->m_uiAmbiChannels; ++i)
        fPeak = plMath::Max(fPeak, plMath::Abs(pFieldOutput[i]));

      if (fPeak < fQuiet && pNode->m_fSpreadMix > 0.0f)
      {
        for (const auto& ear : pNode->m_Decorrelator)
        {
          for (const auto& ap : ear)
          {
            const float* pBuffer = ap.m_Buffer.GetData();
            for (plUInt32 i = 0; i < ap.m_Buffer.GetCount() && fPeak < fQuiet; ++i)
              fPeak = plMath::Max(fPeak, plMath::Abs(pBuffer[i]));
          }
        }
      }

      if (fPeak < fQuiet)
        pNode->m_uiSilentFrames = Quiet;
    }
  }
}
