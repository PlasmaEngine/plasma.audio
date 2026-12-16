#pragma once

#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

#include <Foundation/Math/Mat3.h>
#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonics.h>

#include <atomic>

class plAudioSoundFieldManager;
struct plMaSoundFieldNode;

/// \brief The node of an ambisonic clip voice: a recorded or designed sound field (ambiX, 4, 9 or 16 channels) that
/// plays around the listener instead of from a point.
///
/// The clip's field is aligned with the world, or with the emitter when the event is spatialized; the node turns it
/// into the listener's frame (plAudioAmbisonics::ComputeRotationMatrix), so the field stays put while the listener turns.
/// It then adds the field to the bus's sound field, cut or padded to the field's order, which decodes it together with
/// the encoded voices. Without sound fields (Panning mode, or headphones without the Ambi tier) it decodes the field
/// itself onto the engine's channels with the loudspeaker decoder of that layout, so the clip still plays. A new
/// orientation crossfades from the previous one over the next processed period. Processing does not allocate.
struct plMaAmbiBedNode
{
  static constexpr plUInt32 MaxOutputChannels = 64; ///< engine channels the node decodes onto itself (22.2 has 24)
  static constexpr plUInt32 MatrixSize = plAudioAmbisonics::MaxChannels * plAudioAmbisonics::MaxChannels;

  ma_node_base m_Base; // must be first

  plUInt32 m_uiOrder = 1;          ///< the clip's order
  plUInt32 m_uiInputChannels = 4;  ///< the clip's channels
  plUInt32 m_uiOutputChannels = 4; ///< the sound field's channels, or the engine's when the node decodes
  bool m_bDecodes = false;
  float m_Decoder[MaxOutputChannels * plAudioAmbisonics::MaxChannels] = {}; ///< [output][clip channel] while m_bDecodes

  // device thread
  float m_Rotation[MatrixSize] = {};         ///< the orientation in use
  float m_PreviousRotation[MatrixSize] = {}; ///< the orientation the current period fades from

  // the update thread writes m_Pending while m_uiPendingState is 0 and sets it to 1; the device thread takes it at 1
  float m_Pending[MatrixSize] = {};
  std::atomic<plUInt32> m_uiPendingState = 0;

  // update thread
  plAudioSoundFieldManager* m_pFields = nullptr; ///< the fields the node plays into, or null when it decodes
  plMaSoundFieldNode* m_pField = nullptr;        ///< the bus's field while attached to it
  ma_engine* m_pEngine = nullptr;
  bool m_bInitialized = false;
};

namespace plAudioAmbisonicBed
{
  /// \brief A node for a clip of uiClipChannels (4, 9 or 16) in pEngine's graph: into pFields' sound fields when not
  /// null, else decoding onto the engine's channels. Allocates the node and its heap with the engine's allocation
  /// callbacks; null on failure.
  PL_PLASMAAUDIOPLUGIN_DLL plMaAmbiBedNode* Create(ma_engine* pEngine, plUInt32 uiClipChannels, plAudioSoundFieldManager* pFields);

  /// \brief Detaches and frees a node from Create().
  PL_PLASMAAUDIOPLUGIN_DLL void Destroy(plMaAmbiBedNode* pNode);

  /// \brief Connects the node to the bus with input pBusInput: to the bus's sound field, or straight to the bus when it
  /// decodes itself. Calling it again for the bus it is connected to does nothing; for another bus it moves there.
  PL_PLASMAAUDIOPLUGIN_DLL plResult Attach(plMaAmbiBedNode* pNode, ma_node* pBusInput);

  /// \brief Takes the node's output out of the graph (and gives back its field).
  PL_PLASMAAUDIOPLUGIN_DLL void Detach(plMaAmbiBedNode* pNode);

  /// \brief Sets the orientation: mRotation maps directions of the clip's ambiX frame to the listener's ambiX frame. From
  /// the update thread; the device thread fades to it over its next period.
  PL_PLASMAAUDIOPLUGIN_DLL void SetOrientation(plMaAmbiBedNode* pNode, const plMat3& mRotation);

  /// \brief The rotation from a clip frame to the listener: the clip's front is vFrameForward and its up vFrameUp, the
  /// listener looks along vListenerForward with vListenerUp (all in Plasma's world space: +x forward, +y right, +z up).
  PL_PLASMAAUDIOPLUGIN_DLL plMat3 ComputeRotation(const plVec3& vListenerForward, const plVec3& vListenerUp, const plVec3& vFrameForward, const plVec3& vFrameUp);

  /// \brief The loudspeaker decoder a node uses without sound fields, for the engine's channels at uiOrder ([output]
  /// [ambiX channel]). Designed once per engine layout and order, then cached. False when the layout has no decoder.
  PL_PLASMAAUDIOPLUGIN_DLL bool GetFallbackDecoder(ma_engine* pEngine, plUInt32 uiOrder, float* out_pMatrix, plUInt32 uiMatrixCapacity);

  /// \brief How many nodes decode themselves now (made by Create without sound fields and not yet destroyed), in every
  /// engine. Several such beds add up on the speakers with no field to share a decode, so while any exists the output's
  /// safety limiter runs (plMiniAudioSingleton's output callback). Any thread.
  PL_PLASMAAUDIOPLUGIN_DLL plUInt32 GetNumDecodingBeds();

  /// \brief Whether a self-decoding bed has rendered since the previous call, which clears it. The output callback takes
  /// it before and after each mix, so a buffer a bed played into is limited even when the bed was made and destroyed
  /// within that buffer.
  PL_PLASMAAUDIOPLUGIN_DLL bool TakeDecodedSinceLastCall();
} // namespace plAudioAmbisonicBed
