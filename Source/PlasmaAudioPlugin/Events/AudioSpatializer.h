#pragma once

#include <Foundation/Math/Vec3.h>
#include <Foundation/Strings/StringView.h>
#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

struct ma_engine;
using ma_node = void;

/// \brief Where a voice plays from and where it is heard, handed to the active spatializer by every update.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioSpatialVoiceState
{
  plVec3 m_vEmitterPosition = plVec3::MakeZero();
  plVec3 m_vEmitterForward = plVec3::MakeZero(); ///< zero when the emitter has no direction
  plVec3 m_vListenerPosition = plVec3::MakeZero();
  plVec3 m_vListenerForward = plVec3(1, 0, 0);
  plVec3 m_vListenerUp = plVec3(0, 0, 1); ///< in Plasma's coordinates, like the positions
  float m_fSpread = 0.0f; ///< degrees, 0..360 (plAudioEventDesc::m_fSpread)
  float m_fAudibility = 1.0f; ///< the voice manager's audibility of the event (0..1), to rank voices by

  /// The event asks for the spatializer's best quality whatever its voice cap (plAudioEventSpatialMode::AlwaysHrtf).
  bool m_bAlwaysBestQuality = false;

  /// \name Computed occlusion (PLASM-117)
  /// The voice's filters already render the path; these say where it is heard from and how blocked it is.
  ///@{
  plVec3 m_vApparentPosition = plVec3::MakeZero(); ///< where to place the voice: the opening of the way round while the line is blocked, else the emitter position
  float m_fOcclusion = 0.0f;   ///< 0..1, how much of the whole sound the walls take
  float m_fObstruction = 0.0f; ///< 0..1, how much of the dry sound the blockers take
  float m_fDiffuseness = 0.0f; ///< 0..1, the share arriving the way round; less of a point source
  ///@}
};

/// \brief A spatializer replaces miniaudio's panning for spatialized voices, e.g. with HRTF rendering.
///
/// While one is active, every spatialized voice that starts gets a node from CreateVoiceNode between its sound and its
/// occlusion filter, and miniaudio's own panning is off for that voice. The distance curve, cone, occlusion and Doppler
/// stay with the event system; the spatializer only places the sound. CreateVoiceNode returning null leaves the voice to
/// miniaudio. All functions are called on the audio thread; SetActive must happen while no voice plays (at startup).
class PL_PLASMAAUDIOPLUGIN_DLL plAudioSpatializer
{
public:
  virtual ~plAudioSpatializer() = default;

  virtual plStringView GetName() const = 0;

  /// \brief The node one voice plays through: one input and one output, both at the engine's channel count.
  virtual ma_node* CreateVoiceNode(ma_engine* pEngine) = 0;
  virtual void DestroyVoiceNode(ma_node* pNode) = 0;

  /// \brief The voice's current placement; called by every audio update while the voice is real.
  virtual void UpdateVoice(ma_node* pNode, const plAudioSpatialVoiceState& state) = 0;

  /// \brief For the profiler: the quality tier a node renders at (spatializer-defined, 0 = best), or -1 without tiers.
  virtual plInt32 GetVoiceTier(const ma_node* pNode) const { return -1; }

  /// \brief The spatializer new voices use; null (the default) uses miniaudio's panning.
  static void SetActive(plAudioSpatializer* pSpatializer);
  static plAudioSpatializer* GetActive();
};
