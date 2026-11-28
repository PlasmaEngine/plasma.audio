#pragma once

#include <Foundation/Strings/String.h>
#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

/// \brief What the operating system says about the output device: headphones, speakers, or nothing useful.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioHeadphoneDetection
{
  enum class Kind : plUInt8
  {
    Unknown,
    Headphones,
    Speakers,
  };

  Kind m_eKind = Kind::Unknown;
  bool m_bOsSpatialSound = false; ///< the OS spatializes this output itself (Windows Sonic, Dolby Atmos for Headphones)
  plString m_sReason;             ///< what the answer is based on, e.g. "headset form factor"

  /// \brief Asks the OS about a playback device of the context; a null id is the system's default device. Windows
  /// (WASAPI): the endpoint's form factor and whether spatial sound is on for it. Android: whether a wired, USB or
  /// Bluetooth headset is connected. Elsewhere Unknown.
  static plAudioHeadphoneDetection Detect(ma_context* pContext, const ma_device_id* pDeviceId);
};
