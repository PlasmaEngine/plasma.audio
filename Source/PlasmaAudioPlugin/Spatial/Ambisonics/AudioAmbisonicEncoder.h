#pragma once

#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonics.h>

/// \brief Encodes a mono signal into an ambiX field: the per-voice kernel the ambisonic spatializer's nodes and the
/// HRTF node's Ambi tier share.
///
/// The gains of a direction are the SN3D harmonics times the spread weights of each order. Between two calls the gains
/// ramp linearly over the frames, so a moving source does not zipper. Nothing here allocates.
namespace plAudioAmbisonicEncoder
{
  /// \brief The gains for a source in vDirection (ambiX frame, need not be normalised; zero means straight ahead) with
  /// fSpread in [0, 1]. pDecoderWeights are the order weights of the field's decoder (see GetSpreadWeights), or null.
  PL_PLASMAAUDIOPLUGIN_DLL void ComputeGains(plUInt32 uiOrder, const plVec3& vDirection, float fSpread, const float* pDecoderWeights, float* out_pGains);

  /// \brief Writes uiFrames frames of GetNumChannels(uiOrder) channels: pMono times gains ramping from pFromGains to
  /// pToGains (reached on the last frame). With bAccumulate the result is added to pOutput.
  PL_PLASMAAUDIOPLUGIN_DLL void Encode(plUInt32 uiOrder, const float* pMono, plUInt32 uiFrames, const float* pFromGains, const float* pToGains, float* pOutput, bool bAccumulate = false);
} // namespace plAudioAmbisonicEncoder
