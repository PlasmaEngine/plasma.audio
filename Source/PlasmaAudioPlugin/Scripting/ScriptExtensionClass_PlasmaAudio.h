#pragma once

#include <Foundation/Reflection/Reflection.h>
#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

/// \brief What a game's settings screen needs from PlasmaAudio, for scripts ("PlasmaAudio" in visual scripts).
///
/// The setters change the Save cvars, so the player's choice is kept with their settings and the output switches
/// within a short fade (see plMiniAudioSingleton, Headphone mode).
class PL_PLASMAAUDIOPLUGIN_DLL plScriptExtensionClass_PlasmaAudio
{
public:
  /// \brief 0 = Auto, 1 = Headphones, 2 = Speakers; -1 goes back to the platform profile's mode.
  static void SetHeadphoneMode(int iMode);

  /// \brief The mode the player picked, or the profile's while they have not (0 = Auto, 1 = Headphones, 2 = Speakers).
  static int GetHeadphoneMode();

  /// \brief Whether the output renders for headphones right now (Auto resolved).
  static bool IsHeadphoneOutput();

  /// \brief Why, for the settings screen, e.g. "Speakers (Auto: headphones form factor, but the OS spatial sound is on)".
  static plString GetHeadphoneModeReason();

  /// \brief 0 = Low, 1 = High.
  static void SetHrtfQuality(int iQuality);
  static int GetHrtfQuality();

  /// \brief A .plAudioHrtf file for headphone mode; empty uses the profile's set, else the built-in one.
  static void SetHrtfSet(plStringView sFile);
  static plString GetHrtfSet();

  /// \brief How voices are placed on speakers: 0 = Panning, 1 = Ambisonics, 2 = Auto (ambisonics with 4 or more
  /// speakers); -1 goes back to the platform profile's mode.
  static void SetSpatialMode(int iMode);

  /// \brief The mode the player picked, or the profile's while they have not (0 = Panning, 1 = Ambisonics, 2 = Auto).
  static int GetSpatialMode();

  /// \brief The order of the sound fields, 1 to 3.
  static void SetAmbisonicOrder(int iOrder);

  /// \brief The order of the sound fields asked for, 1 to 3; they use it while IsAmbisonicActive().
  static int GetAmbisonicOrder();

  /// \brief Whether voices are rendered into sound fields right now: ambisonic speakers, or headphones with the Ambi tier.
  static bool IsAmbisonicActive();

  /// \brief Reads the voices of the latest profiler snapshot and returns how many there are. GetVoiceEntity(),
  /// GetVoiceTier() and IsVoiceReal() describe the voices this call read. The snapshot is published only while
  /// PlasmaAudio.ProfilerSnapshotHz is above 0; without one this returns 0.
  static int GetVoiceCount();

  /// \brief The name of the object that plays the voice (empty for a voice without one).
  static plString GetVoiceEntity(int iVoice);

  /// \brief How the voice is spatialised: 0 = Full HRTF, 1 = Lite, 2 = Pan, 3 = Ambi (a sound field); -1 = none of
  /// these (miniaudio's panning).
  static int GetVoiceTier(int iVoice);

  /// \brief Whether the voice is mixed, rather than virtual or stopping.
  static bool IsVoiceReal(int iVoice);
};

PL_DECLARE_REFLECTABLE_TYPE(PL_PLASMAAUDIOPLUGIN_DLL, plScriptExtensionClass_PlasmaAudio);
