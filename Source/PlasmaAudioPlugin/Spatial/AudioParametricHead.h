#pragma once

#include <Foundation/Math/Vec3.h>
#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

class plAudioHrtfSet;

/// \brief A head computed from its radius instead of measured: headphone mode without an HRTF data set.
///
/// The model (Brown and Duda's structural model, simplified):
/// - each ear sits on a rigid sphere, 100 degrees from the front, so a little behind the middle;
/// - the head shadow of each ear is a one-pole, one-zero filter whose high-frequency gain falls from +3.5 dB facing the
///   ear (the model's +6 dB, capped) to -20 dB at 150 degrees from it;
/// - each ear's delay is the path around the sphere (Woodworth): 0.66 ms between the ears of a 8.75 cm head at the
///   side. The head shadow filter adds a little low-frequency delay at the far ear, so below 1.5 kHz the ears hear
///   about 0.7 ms, between Woodworth's value and the low-frequency limit of a sphere (3 a / c, 0.77 ms);
/// - the pinna adds a notch that rises from about 5 kHz below to 11 kHz above as the source rises, and a high shelf
///   cut of up to 12 dB for sources behind, the cues for height and front/back. They are weaker than a measured set's.
///
/// MakeSet() fills a plAudioHrtfSet with these responses on 642 even directions, so the HRTF node and spatializer play
/// it like a measured set. It takes a few milliseconds.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioParametricHead
{
public:
  static constexpr float SpeedOfSound = 343.0f;  ///< m/s
  static constexpr float EarAngleDeg = 100.0f;   ///< each ear's angle from the front
  static constexpr float AverageRadius = 0.0875f; ///< m

  /// \brief A set of the parametric head: uiTaps-long responses at uiSampleRate on 642 directions.
  static plResult MakeSet(float fRadius, plUInt32 uiSampleRate, plAudioHrtfSet& out_set, plUInt32 uiTaps = 256);

  /// \brief The arrival time of a far source at each ear, in seconds, relative to the centre of the head (negative =
  /// earlier). vDirection in listener space: +x forward, +y right, +z up.
  static void GetEarDelays(const plVec3& vDirection, float fRadius, float& out_fLeft, float& out_fRight);

  /// \brief The high-frequency gain of the head shadow (linear) at fAngle radians between the source and the ear.
  static float GetShadowGain(float fAngle);

  /// \brief The direction of the left (uiEar 0) or right ear (uiEar 1) in listener space.
  static plVec3 GetEarDirection(plUInt32 uiEar);

  /// \brief Writes one ear's response for vDirection (without its delay): the head shadow and the pinna filters.
  static void MakeResponse(const plVec3& vDirection, plUInt32 uiEar, float fRadius, plUInt32 uiSampleRate, plUInt32 uiTaps, float* out_pResponse);
};
