#pragma once

#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioSoundField.h>

class plAudioHrtfSet;

/// \brief Designs binaural decoders: one filter per ambiX channel and ear, fitted to an HRTF set with MagLS.
///
/// Below the order's aliasing frequency f_c = N c / (2 pi r) the filters are a least-squares fit of the complete
/// responses (minimum-phase response plus the ear's delay); above it, a least-squares fit of the magnitudes, whose phase
/// follows the previous frequency's fit. That keeps the interaural time differences where they matter and the timbre and
/// level differences where phase no longer can be matched. The fit runs with the ears' mean delay taken off, and that
/// delay plus the modelling delay go back onto every bin afterwards, so the whole band starts where the Full tier's
/// mean onset is rather than only the band below f_c. The directions are weighted by the
/// area of the set's triangulation around them, and a diffuse-field equalisation (within -6 to +6 dB) keeps the
/// decoder's average spectrum on the set's.
///
/// The filters are scaled like the HRTF node's Full tier (the set's loudness gain and plMaHrtfNode::PanLawGain), so a
/// voice in the field is as loud as the same voice rendered at Full.
namespace plAudioAmbisonicBinauralDesign
{
  /// The default filter length, in taps.
  constexpr plUInt32 DefaultFilterLength = 512;

  /// The modelling delay the filters carry, in frames: it keeps the least-squares fit causal. The HRTF node delays its
  /// other tiers by the same amount while it feeds a binaural field (see plMaHrtfNode::m_uiExtraLatency).
  constexpr plUInt32 ModellingDelay = 32;

  /// The head radius f_c is computed from, in metres.
  constexpr double HeadRadius = 0.0875;

  /// \brief The taps of a filter of uiFilterLength before its fade-out (the last eighth fades to 0).
  constexpr plUInt32 GetUsableLength(plUInt32 uiFilterLength) { return uiFilterLength - uiFilterLength / 8; }

  /// \brief A decoder of uiOrder for the set (at the set's sample rate) with filters of uiFilterLength taps (a power of
  /// two, at least 128). The fit and its level use the first uiIrLength taps of each response, the ones the Full tier
  /// convolves with (0: all of them). Fails for an invalid set or one with too few directions for the order, and when
  /// those taps, after the largest ear delay and the modelling delay, do not fit the filter before its fade-out
  /// (GetFilterLength() gives a length that does).
  PL_PLASMAAUDIOPLUGIN_DLL plResult DesignMagLs(const plAudioHrtfSet& set, plUInt32 uiOrder, plUInt32 uiOutputChannels, plAudioSoundFieldDecoder& out_decoder, plUInt32 uiFilterLength = DefaultFilterLength, plUInt32 uiIrLength = 0);

  /// \brief The filter length DesignMagLs() needs for the set's first uiIrLength taps (0: all of them), with the ears'
  /// delays and the modelling delay: DefaultFilterLength, or the next power of two that holds them before its fade-out
  /// when the responses are longer or later (a set resampled to 96 or 192 kHz at High quality, or one with long delays).
  PL_PLASMAAUDIOPLUGIN_DLL plUInt32 GetFilterLength(const plAudioHrtfSet& set, plUInt32 uiIrLength = 0);

  /// \brief The quadrature weights of the set's directions: a third of the solid angle of every face around each
  /// direction. They add up to 4 pi.
  PL_PLASMAAUDIOPLUGIN_DLL void ComputeDirectionWeights(const plAudioHrtfSet& set, plDynamicArray<double>& out_weights);
} // namespace plAudioAmbisonicBinauralDesign
