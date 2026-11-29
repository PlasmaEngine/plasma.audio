#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <PlasmaAudioPlugin/Spatial/AudioSafetyLimiter.h>

#include <cmath>

void plAudioSafetyLimiter::Prepare(plUInt32 uiSampleRate, float fCeilingDb)
{
  m_fCeiling = std::pow(10.0f, fCeilingDb / 20.0f);
  m_fRelease = std::exp(-1.0f / (ReleaseSeconds * plMath::Max(uiSampleRate, 1u)));
  m_fGain = 1.0f;
  m_uiLimitedFrames = 0;
}

void plAudioSafetyLimiter::Process(float* pFrames, plUInt32 uiFrames, plUInt32 uiChannels)
{
  for (plUInt32 i = 0; i < uiFrames; ++i)
  {
    float* pFrame = pFrames + i * uiChannels;

    float fPeak = 0.0f;
    for (plUInt32 c = 0; c < uiChannels; ++c)
      fPeak = plMath::Max(fPeak, plMath::Abs(pFrame[c]));

    // recover towards no reduction, but never above what keeps this frame at the ceiling
    m_fGain = 1.0f - (1.0f - m_fGain) * m_fRelease;
    if (fPeak * m_fGain > m_fCeiling)
      m_fGain = m_fCeiling / fPeak;

    if (m_fGain < 1.0f)
    {
      ++m_uiLimitedFrames;
      for (plUInt32 c = 0; c < uiChannels; ++c)
        pFrame[c] *= m_fGain;
    }
  }
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Spatial_AudioSafetyLimiter);
