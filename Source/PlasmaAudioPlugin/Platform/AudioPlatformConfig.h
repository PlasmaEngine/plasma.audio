#pragma once

#include <Core/Configuration/PlatformProfile.h>
#include <Foundation/Reflection/Reflection.h>
#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

/// \brief The speaker layout the output mixes for.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioSpeakerLayout
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    Device,     ///< whatever the device reports
    Stereo,     ///< 2 channels
    Surround51, ///< 6 channels
    Surround71, ///< 8 channels

    Default = Device
  };

  /// \brief The channel count of the layout; 0 for Device.
  static plUInt32 GetChannelCount(Enum layout);
};

PL_DECLARE_REFLECTABLE_TYPE(PL_PLASMAAUDIOPLUGIN_DLL, plAudioSpeakerLayout);

/// \brief What the output does while the application is suspended (sent to the background, a console's system menu).
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioSuspendPolicy
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    Pause,       ///< fades out and stops the device; everything resumes where it was
    KeepPlaying, ///< keeps playing (background audio)
    StopAll,     ///< fades out, stops every event and the device

    Default = Pause
  };
};

PL_DECLARE_REFLECTABLE_TYPE(PL_PLASMAAUDIOPLUGIN_DLL, plAudioSuspendPolicy);

/// \brief Whether spatialized voices are rendered for headphones (HRTF) or for speakers.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioHeadphoneMode
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    Auto,       ///< headphones when the OS reports a headset or headphones (and does not spatialize itself), else speakers
    Headphones, ///< always HRTF; the output runs at 2 channels
    Speakers,   ///< miniaudio's panning over the speaker layout

    Default = Auto
  };

  static const char* GetName(Enum mode);
};

PL_DECLARE_REFLECTABLE_TYPE(PL_PLASMAAUDIOPLUGIN_DLL, plAudioHeadphoneMode);

/// \brief How much the HRTF rendering may cost.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioHrtfQuality
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    Low,  ///< 128-tap responses
    High, ///< 256-tap responses

    Default = High
  };

  /// \brief The response length the quality uses, in taps at 48 kHz.
  static plUInt32 GetIrLength(Enum quality);
};

PL_DECLARE_REFLECTABLE_TYPE(PL_PLASMAAUDIOPLUGIN_DLL, plAudioHrtfQuality);

/// \brief Where headphone mode's head comes from.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioHrtfHeadModel
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    Measured,   ///< a measured HRTF set: the profile's or the player's, else the built-in SADIE II KEMAR set
    Parametric, ///< a spherical head computed from its radius (plAudioParametricHead): no data, weaker height cues

    Default = Measured
  };
};

PL_DECLARE_REFLECTABLE_TYPE(PL_PLASMAAUDIOPLUGIN_DLL, plAudioHrtfHeadModel);

/// \brief How spatialized voices are placed on loudspeakers (headphone mode always renders binaurally).
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioSpatialMode
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    Panning,    ///< miniaudio's panning between the speakers
    Ambisonics, ///< every voice is encoded into its bus's ambisonic sound field, decoded once for the speaker layout
    Auto,       ///< Ambisonics with four or more speakers, Panning on stereo and mono

    Default = Panning
  };

  static const char* GetName(Enum mode);
};

PL_DECLARE_REFLECTABLE_TYPE(PL_PLASMAAUDIOPLUGIN_DLL, plAudioSpatialMode);

/// \brief How headphone mode renders the voices below the Full tier's voice cap.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioHrtfLowTier
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    Ambi, ///< encoded into an ambisonic sound field and decoded binaurally once per bus: front, back and height stay
    Lite, ///< the interaural delay and a head-shadow filter per voice: left and right only

    Default = Ambi
  };
};

PL_DECLARE_REFLECTABLE_TYPE(PL_PLASMAAUDIOPLUGIN_DLL, plAudioHrtfLowTier);

/// \brief The PlasmaAudio output settings of a platform profile.
///
/// Edited per profile (the editor's Audio Platforms page and the asset profiles dialog) and saved with the profile's
/// runtime data, so a game started with that profile opens its output this way. At startup the middleware copies the
/// settings into the PlasmaAudio output cvars, which can change them while the game runs.
class PL_PLASMAAUDIOPLUGIN_DLL plPlasmaAudioPlatformConfig : public plProfileConfigData
{
  PL_ADD_DYNAMIC_REFLECTION(plPlasmaAudioPlatformConfig, plProfileConfigData);

public:
  /// \brief The output backend by name (see plAudioBackendRegistry); empty tries the platform's backends in their
  /// usual order.
  plString m_sBackend;

  plEnum<plAudioSpeakerLayout> m_eSpeakers;
  plUInt32 m_uiSampleRate = 0;  ///< Hz; 0 = the device's
  plUInt32 m_uiPeriodMs = 0;    ///< update period of the output; 0 = the backend's default
  bool m_bFollowDefaultDevice = true; ///< moves to the new default device when the system's default changes

  plEnum<plAudioSuspendPolicy> m_eSuspendPolicy;
  float m_fSuspendFadeMs = 80.0f; ///< fade out before a suspend and in after the resume

  /// \name Headphones (runtime chunk version 2; a version 1 chunk keeps the defaults of SetPlatformDefaults)
  ///@{
  plEnum<plAudioHeadphoneMode> m_eHeadphoneMode; ///< until the player picks a mode (PlasmaAudio.HeadphoneMode)
  plString m_sHrtfSet;                           ///< HRTF Set asset; empty = the built-in set
  plEnum<plAudioHrtfQuality> m_eHrtfQuality;
  plUInt32 m_uiHrtfMaxVoices = 32; ///< voices at the Full tier; the rest play at Lite
  ///@}

  /// \name Head model (runtime chunk version 3; older chunks use the measured set and the average head)
  ///@{
  plEnum<plAudioHrtfHeadModel> m_eHrtfHeadModel;
  float m_fHrtfHeadRadiusCm = 8.75f; ///< the parametric head's radius
  ///@}

  /// \name Ambisonics (runtime chunk version 4; older chunks keep the defaults of SetPlatformDefaults)
  ///@{
  plEnum<plAudioSpatialMode> m_eSpatialMode; ///< speakers, until the player picks a mode (PlasmaAudio.SpatialMode)
  plUInt32 m_uiAmbisonicOrder = 3;           ///< 1 to 3: (order + 1)^2 channels per sound field
  plEnum<plAudioHrtfLowTier> m_eHrtfLowTier; ///< headphones, below the Full voice cap
  plUInt32 m_uiSoundFieldPoolSize = 4;       ///< sound fields prepared up front (one per bus with ambisonic voices)
  ///@}

  /// \brief The headphone and ambisonic defaults for a target platform: Android (standalone VR) starts at Headphones,
  /// Low, 12 voices, order 1 and the Lite low tier, everything else at Auto, High, 32 voices, order 3 and the Ambi low
  /// tier. The speaker spatial mode starts at Panning everywhere.
  void SetPlatformDefaults(plStringView sTargetPlatform);

  virtual void SaveRuntimeData(plChunkStreamWriter& inout_stream) const override;
  virtual void LoadRuntimeData(plChunkStreamReader& inout_stream) override;
};
