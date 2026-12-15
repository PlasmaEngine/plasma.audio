#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicEncoder.h>

void plAudioAmbisonicEncoder::ComputeGains(plUInt32 uiOrder, const plVec3& vDirection, float fSpread, const float* pDecoderWeights, float* out_pGains)
{
  uiOrder = plMath::Min(uiOrder, plAudioAmbisonics::MaxOrder);

  plVec3 vUnit = vDirection;
  if (!vUnit.IsValid() || vUnit.NormalizeIfNotZero(plVec3(1, 0, 0)).Failed())
  {
    vUnit.Set(1, 0, 0);
  }

  plAudioAmbisonics::EncodeSn3d(uiOrder, vUnit, out_pGains);

  if (fSpread <= 0.0f)
    return;

  float weights[plAudioAmbisonics::MaxOrder + 1];
  plAudioAmbisonics::GetSpreadWeights(uiOrder, fSpread, pDecoderWeights, weights);

  const plUInt32 uiChannels = plAudioAmbisonics::GetNumChannels(uiOrder);
  for (plUInt32 n = 0; n < uiChannels; ++n)
  {
    out_pGains[n] *= weights[plAudioAmbisonics::GetOrderOfChannel(n)];
  }
}

void plAudioAmbisonicEncoder::Encode(plUInt32 uiOrder, const float* pMono, plUInt32 uiFrames, const float* pFromGains, const float* pToGains, float* pOutput, bool bAccumulate)
{
  const plUInt32 uiChannels = plAudioAmbisonics::GetNumChannels(plMath::Min(uiOrder, plAudioAmbisonics::MaxOrder));
  if (uiFrames == 0)
    return;

  float gains[plAudioAmbisonics::MaxChannels];
  float steps[plAudioAmbisonics::MaxChannels];
  const float fInvFrames = 1.0f / static_cast<float>(uiFrames);
  for (plUInt32 n = 0; n < uiChannels; ++n)
  {
    steps[n] = (pToGains[n] - pFromGains[n]) * fInvFrames;
    gains[n] = pFromGains[n];
  }

  for (plUInt32 f = 0; f < uiFrames; ++f)
  {
    const float fSample = pMono[f];
    float* pFrame = pOutput + f * uiChannels;
    for (plUInt32 n = 0; n < uiChannels; ++n)
    {
      gains[n] += steps[n];
      pFrame[n] = bAccumulate ? pFrame[n] + fSample * gains[n] : fSample * gains[n];
    }
  }
}
