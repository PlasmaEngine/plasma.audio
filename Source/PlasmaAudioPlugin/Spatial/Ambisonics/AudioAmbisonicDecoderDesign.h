#pragma once

#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonics.h>

#include <Foundation/Containers/HybridArray.h>

/// \brief The loudspeakers a decoder feeds: one entry per output channel, in the device's channel order.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioAmbisonicSpeakerLayout
{
  plHybridArray<plUInt8, 16> m_Channels;     ///< miniaudio channel positions (ma_channel)
  plHybridArray<plVec3, 16> m_Directions;    ///< unit directions in the ambiX frame; zero for a channel without one
  plHybridArray<bool, 16> m_IsSpatial;       ///< false for LFE, mono, aux and unknown positions

  plUInt32 GetCount() const { return m_Channels.GetCount(); }
  plUInt32 GetNumSpatial() const;
};

/// \brief A loudspeaker decoder: output channel k = sum over n of m_Matrix[k * channels + n] * ambiX[n].
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioAmbisonicDecoderMatrix
{
  plUInt32 m_uiOrder = 0;
  plUInt32 m_uiNumSpeakers = 0;
  plDynamicArray<float> m_Matrix;

  plUInt32 GetNumChannels() const { return plAudioAmbisonics::GetNumChannels(m_uiOrder); }
};

/// \brief Builds loudspeaker decoders with AllRAD: a dense virtual decode panned onto the real speakers with VBAP.
///
/// Layouts with gaps get imaginary speakers (above, below, and in the middle of a horizontal gap wider than 160
/// degrees) whose signal is shared out to the real speakers next to them, so no direction falls silent. The decoder is
/// scaled so a diffuse field carries the same energy as miniaudio's own panning puts out for the layout, which keeps an
/// ambisonic voice as loud as the same voice panned.
namespace plAudioAmbisonicDecoderDesign
{
  /// \brief The layout of a device channel map, with the usual ITU angles for each position.
  ///
  /// Fronts sit at +-30 degrees (+-45 on a quad), sides at +-110 when there are no back channels and +-90 when there
  /// are, backs at +-150 (+-110 without sides, +-135 on a quad), and the top channels 45 degrees up.
  PL_PLASMAAUDIOPLUGIN_DLL void MakeLayout(const plUInt8* pChannelMap, plUInt32 uiChannels, plAudioAmbisonicSpeakerLayout& out_layout);

  /// \brief The direction miniaudio pans channel position uiChannel towards, in the ambiX frame.
  PL_PLASMAAUDIOPLUGIN_DLL plVec3 GetPanningDirection(plUInt8 uiChannel);

  /// \brief Whether miniaudio pans channel position uiChannel (it leaves LFE, mono, aux and none at full gain).
  PL_PLASMAAUDIOPLUGIN_DLL bool IsPanned(plUInt8 uiChannel);

  /// \brief The mean, over the sphere, of the energy miniaudio's panning gives a unit mono source on the layout's panned
  /// channels, with minimum channel gain fMinGain.
  PL_PLASMAAUDIOPLUGIN_DLL double ComputePanningEnergy(const plUInt8* pChannelMap, plUInt32 uiChannels, float fMinGain = 0.2f);

  /// \brief The AllRAD decoder of order uiOrder for the layout. Non-spatial channels get no signal; a layout with no
  /// spatial channel but a mono one gets W alone. Fails for a layout with no channel to feed.
  PL_PLASMAAUDIOPLUGIN_DLL plResult DesignAllRad(plUInt32 uiOrder, const plAudioAmbisonicSpeakerLayout& layout, plAudioAmbisonicWeighting::Enum eWeighting, double fTargetEnergy, plAudioAmbisonicDecoderMatrix& out_decoder);

  /// \brief The mean energy over the sphere a decoder gives a unit source (plain SN3D encoding).
  PL_PLASMAAUDIOPLUGIN_DLL double ComputeDecoderEnergy(const plAudioAmbisonicDecoderMatrix& decoder);

  /// \brief VBAP gains for vDirection over the convex hull of points, energy normalised. Returns false when no
  /// triangle of the hull contains the direction (the hull does not enclose the origin).
  PL_PLASMAAUDIOPLUGIN_DLL bool ComputeVbapGains(const plArrayPtr<const plVec3>& points, const plArrayPtr<const plUInt32>& triangles, const plVec3& vDirection, float* out_pGains);

  /// \brief The faces of the convex hull of points (three indices per face), by brute force; meant for speaker counts.
  PL_PLASMAAUDIOPLUGIN_DLL void ComputeConvexHull(const plArrayPtr<const plVec3>& points, plDynamicArray<plUInt32>& out_triangles);
} // namespace plAudioAmbisonicDecoderDesign
