#pragma once

#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Math/Vec3.h>
#include <Foundation/Time/Time.h>
#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

class plAudioSpatializer;

/// \brief A listening test for headphone mode: bursts of pink noise circling the listener's head
/// (PlasmaAudio.HrtfOrbitTest).
///
/// The noise plays as an ma_sound placed like an event voice: through the active spatializer's node in headphone mode,
/// through miniaudio's panning otherwise, so switching PlasmaAudio.HeadphoneMode while it runs is an A/B of the two. It
/// circles at 2 m once every PlasmaAudio.HrtfOrbitSeconds and rises and falls by 30 degrees on a slower cycle.
/// Audio thread only. Stop() must be called before the engine is re-initialized; the next Update() starts it again.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioOrbitTest
{
public:
  ~plAudioOrbitTest();

  void Update(ma_engine* pEngine, bool bEnabled, plTime delta);
  void Stop();

  bool IsPlaying() const { return m_bPlaying; }

  /// \brief The direction of the noise in listener space (+x forward, +y right, +z up).
  plVec3 GetDirection() const;

private:
  bool Start(ma_engine* pEngine);

  ma_engine* m_pEngine = nullptr;
  plDynamicArray<float> m_Samples;
  ma_audio_buffer_ref m_Buffer = {};
  ma_sound m_Sound = {};
  ma_node* m_pSpatializerNode = nullptr;
  plAudioSpatializer* m_pSpatializer = nullptr;
  bool m_bPlaying = false;
  double m_fTime = 0.0;
};
