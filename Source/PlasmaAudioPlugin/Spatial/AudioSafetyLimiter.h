#pragma once

#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

/// \brief Keeps the output under a ceiling, so a pile of loud voices never reaches the ears at full scale.
///
/// A peak limiter with no look-ahead: the gain drops at once to what keeps the loudest channel of a frame at the
/// ceiling, so no sample ever exceeds it, and recovers over the release time. It is a safety net, not a mastering
/// limiter: in a balanced mix it never acts. The output runs it while headphone mode renders, where loud transients
/// go straight into the ears.
///
/// Process() runs on the device thread and does not allocate.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioSafetyLimiter
{
  static constexpr float DefaultCeilingDb = -1.0f;
  static constexpr float ReleaseSeconds = 0.1f;

  void Prepare(plUInt32 uiSampleRate, float fCeilingDb = DefaultCeilingDb);

  /// \brief Limits uiFrames interleaved frames of uiChannels channels in place.
  void Process(float* pFrames, plUInt32 uiFrames, plUInt32 uiChannels);

  /// \brief The current gain reduction, linear (1 = none).
  float GetGain() const { return m_fGain; }

  /// \brief How many frames the limiter has reduced since Prepare(); for the logs and tests.
  plUInt64 GetLimitedFrames() const { return m_uiLimitedFrames; }

private:
  float m_fCeiling = 0.891f;
  float m_fRelease = 0.9998f; ///< per frame: how much of the remaining reduction stays
  float m_fGain = 1.0f;
  plUInt64 m_uiLimitedFrames = 0;
};
