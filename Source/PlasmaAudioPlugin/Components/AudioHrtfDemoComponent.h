#pragma once

#include <Core/World/Component.h>
#include <Core/World/ComponentManager.h>
#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Containers/HashTable.h>
#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

using plAudioHrtfDemoComponentManager = plComponentManagerSimple<class plAudioHrtfDemoComponent, plComponentUpdateType::WhenSimulating>;

/// \brief Shows and switches headphone mode for a demo or test scene.
///
/// While the scene simulates, the component:
/// * draws a panel in the top-left corner: whether the output renders with the HRTF, why (the headphone mode reason),
///   how many voices play at each tier, and the key that switches the mode;
/// * switches `PlasmaAudio.HeadphoneMode` between Headphones and Speakers when the toggle key is pressed, and puts the
///   cvar back to its previous value when the component deactivates, so the player's saved setting is not changed;
/// * labels every audio trigger below its game object (children, grandchildren and so on) with the object's name and
///   the tier its voice plays at, and draws a guide line to it from the component's position;
/// * moves the listener with the game camera while the game runs (Play the Game, the Player), see
///   m_bListenerFollowsGameCamera.
///
/// The tiers come from the voice snapshot of the Audio Profiler. While the component is active it turns the snapshot on
/// at 10 Hz if it was off (`PlasmaAudio.ProfilerSnapshotHz`) and turns it off again afterwards.
///
/// Ambisonics: the spatial mode key switches the speakers between Panning and Ambisonics (`PlasmaAudio.SpatialMode`) and
/// headphones between the Ambi and the Lite tier (`PlasmaAudio.HrtfLowTier`); the order key steps
/// `PlasmaAudio.AmbisonicOrder` through 1, 2 and 3. All three are put back when the component deactivates. With a swarm
/// event the component places SwarmCount looping sources on a sphere around itself at runtime (objects named "Swarm",
/// not labelled) and starts them a few per frame, so the many-voice case of the sound fields can be heard and profiled.
/// While the swarm exists `PlasmaAudio.MaxRealVoices` is raised to hold it, and put back with it.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioHrtfDemoComponent : public plComponent
{
  PL_DECLARE_COMPONENT_TYPE(plAudioHrtfDemoComponent, plComponent, plAudioHrtfDemoComponentManager);

  //////////////////////////////////////////////////////////////////////////
  // plComponent

public:
  virtual void SerializeComponent(plWorldWriter& inout_stream) const override;
  virtual void DeserializeComponent(plWorldReader& inout_stream) override;

protected:
  virtual void OnSimulationStarted() override;
  virtual void OnDeactivated() override;

  //////////////////////////////////////////////////////////////////////////
  // plAudioHrtfDemoComponent

public:
  plAudioHrtfDemoComponent();
  ~plAudioHrtfDemoComponent();

  /// \brief The input slot that switches between Headphones and Speakers, for example "keyboard_h".
  plString m_sToggleKey = "keyboard_h"; // [ property ]

  /// \brief Whether the labels and guide lines of the audio sources are drawn.
  bool m_bShowLabels = true; // [ property ]

  /// \brief Whether the listener follows the camera of the game's main view (Play the Game, the Player).
  ///
  /// A scene without a plAudioListenerComponent has nothing else that moves the listener while the game runs. The
  /// editor's own views are left alone: while the editor simulates, the editor camera is the listener.
  bool m_bListenerFollowsGameCamera = true; // [ property ]

  void Update();

private:
  struct VoiceInfo
  {
    plUInt8 m_uiTier = 0xFF;
    bool m_bReal = false;
  };

  void FollowGameCamera();
  void ToggleMode();
  void ReadSnapshot();
  void DrawPanel();
  void DrawSources();

  plInt32 m_iModeBefore = -1;
  bool m_bModeChanged = false;
  bool m_bSnapshotTurnedOn = false;

  /// the tier of each audio entity's voice (a real voice before a virtual one), by entity (game object) name
  plHashTable<plString, VoiceInfo> m_Voices;
  plUInt32 m_TierCounts[4] = {}; ///< real voices at Full, Lite, Pan and Ambi (the HRTF tiers and the speaker sound fields)
  plTime m_LastSnapshotRead;

  //////////////////////////////////////////////////////////////////////////
  // Ambisonics (since version 2)

public:
  /// \brief The input slot that switches the speakers between miniaudio's panning and the ambisonic sound fields, and
  /// headphones between the Ambi and the Lite tier below the Full cap, for example "keyboard_m".
  plString m_sSpatialModeKey = "keyboard_m"; // [ property ]

  /// \brief The input slot that steps the ambisonic order 1, 2, 3, for example "keyboard_o".
  plString m_sOrderKey = "keyboard_o"; // [ property ]

  /// \brief An event the swarm plays: SwarmCount looping copies around the component, started a few at a time once the
  /// scene simulates. Empty: no swarm.
  plString m_sSwarmEvent; // [ property ]

  /// \brief How many sources the swarm has.
  plUInt32 m_uiSwarmCount = 128; // [ property ]

  /// \brief The radius of the sphere the swarm's sources sit on, in metres.
  float m_fSwarmRadius = 12.0f; // [ property ]

private:
  void SwitchSpatialMode();
  void StepOrder();
  void SpawnSwarm();
  void StartSwarm();
  void DestroySwarm();

  // the cvars as they were before the demo changed them, put back when it deactivates
  plInt32 m_iSpatialModeBefore = -1;
  plInt32 m_iOrderBefore = -1;
  plInt32 m_iLowTierBefore = -1;
  bool m_bSpatialModeChanged = false;
  bool m_bOrderChanged = false;

  plUInt32 m_uiPannedVoices = 0; ///< real voices panned by miniaudio
  bool m_bAmbisonicsActive = false;
  plUInt32 m_uiAmbisonicOrder = 0;

  plDynamicArray<plGameObjectHandle> m_Swarm;
  plUInt32 m_uiSwarmStarted = 0;
  plInt32 m_iMaxRealVoicesBefore = -1; ///< PlasmaAudio.MaxRealVoices before the swarm raised it, -1 while it has not
};
