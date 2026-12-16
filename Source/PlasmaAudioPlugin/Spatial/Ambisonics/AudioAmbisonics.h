#pragma once

#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Math/Mat3.h>
#include <Foundation/Math/Vec3.h>
#include <Foundation/Reflection/Reflection.h>

/// \brief How the channels of an ambisonic signal are ordered and scaled.
///
/// The engine works in ambiX (ACN order, SN3D scaling) only. The other conventions are converted at import.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioAmbisonicFormat
{
  using StorageType = plUInt8;

  enum Enum : StorageType
  {
    AmbiX, ///< ACN order, SN3D scaling
    FuMa,  ///< Furse-Malham order and scaling (W X Y Z R S T U V K L M N O P Q), up to order 3
    N3D,   ///< ACN order, N3D scaling

    Default = AmbiX
  };
};

PL_DECLARE_REFLECTABLE_TYPE(PL_PLASMAAUDIOPLUGIN_DLL, plAudioAmbisonicFormat);

/// \brief Per-order weights that shape a decoder's directional response.
struct plAudioAmbisonicWeighting
{
  using StorageType = plUInt8;

  enum Enum : StorageType
  {
    Basic,   ///< all orders at 1: the sharpest image, with side lobes
    MaxRe,   ///< maximises the energy vector: the usual choice for loudspeakers
    InPhase, ///< no side lobes at all: the widest image

    Default = MaxRe
  };
};

/// \brief A direction on the unit sphere and its quadrature weight. The weights of a set add up to 4 pi.
struct plAudioSpherePoint
{
  double x = 1.0;
  double y = 0.0;
  double z = 0.0;
  double m_fWeight = 0.0;
};

/// \brief The spherical harmonic maths of the ambisonic path: encoding, format conversion, order weights, rotation and
/// quadratures on the sphere.
///
/// All directions are in the ambiX frame: +x forward, +y left, +z up. The listener space of the HRTF spatializer has
/// +y to the right, so ListenerSpaceToAmbiX() negates y. Channel n is ACN n = l * l + l + m for order l and degree m.
///
/// Nothing here allocates except the functions that fill a plDynamicArray, so the encoder and the rotation are safe on
/// the audio thread.
namespace plAudioAmbisonics
{
  constexpr plUInt32 MaxOrder = 3;
  constexpr plUInt32 MaxChannels = (MaxOrder + 1) * (MaxOrder + 1);

  constexpr plUInt32 GetNumChannels(plUInt32 uiOrder) { return (uiOrder + 1) * (uiOrder + 1); }

  /// \brief The order l of ACN channel uiAcn.
  PL_PLASMAAUDIOPLUGIN_DLL plUInt32 GetOrderOfChannel(plUInt32 uiAcn);

  /// \brief The order whose full set has uiChannels channels (1, 4, 9, 16 give 0 to 3), or -1 for any other count.
  PL_PLASMAAUDIOPLUGIN_DLL plInt32 GetOrderForChannelCount(plUInt32 uiChannels);

  /// \brief A direction in the HRTF spatializer's listener space (+y right) in the ambiX frame (+y left).
  inline plVec3 ListenerSpaceToAmbiX(const plVec3& vDirection) { return plVec3(vDirection.x, -vDirection.y, vDirection.z); }

  /// \brief The SN3D spherical harmonics of orders 0 to uiOrder at a unit direction, in closed form.
  ///
  /// Writes GetNumChannels(uiOrder) values. Encoding a mono sample s at that direction gives s times these values.
  PL_PLASMAAUDIOPLUGIN_DLL void EncodeSn3d(plUInt32 uiOrder, const plVec3& vDirection, float* out_pCoefficients);

  /// \brief The double precision form of EncodeSn3d(), for decoder and filter design.
  PL_PLASMAAUDIOPLUGIN_DLL void EncodeSn3d(plUInt32 uiOrder, double x, double y, double z, double* out_pCoefficients);

  /// \brief The SN3D harmonics from the associated Legendre recursion, any order, without the Condon-Shortley phase.
  ///
  /// The reference the closed forms are tested against. Azimuth turns from +x towards +y, elevation from the horizontal
  /// plane towards +z, both in radians.
  PL_PLASMAAUDIOPLUGIN_DLL void EvaluateSn3dReference(plUInt32 uiOrder, double fAzimuth, double fElevation, double* out_pCoefficients);

  /// \brief For each ambiX channel, the source channel it is read from and the scale applied.
  struct ChannelConversion
  {
    plUInt8 m_uiSource = 0;
    float m_fScale = 1.0f;
  };

  /// \brief How a signal in eFormat maps to ambiX, for GetNumChannels(uiOrder) channels: ambiX[n] = in[source] * scale.
  ///
  /// Fails for FuMa above order 3, the highest order FuMa defines.
  PL_PLASMAAUDIOPLUGIN_DLL plResult GetConversionToAmbiX(plAudioAmbisonicFormat::Enum eFormat, plUInt32 uiOrder, ChannelConversion* out_pConversion);

  /// \brief Converts interleaved frames in place from eFormat to ambiX.
  PL_PLASMAAUDIOPLUGIN_DLL plResult ConvertToAmbiX(plAudioAmbisonicFormat::Enum eFormat, plUInt32 uiOrder, float* pInterleaved, plUInt64 uiFrames);

  /// \brief Whether a sound file is an ambisonic sound field, as an import guesses it from its name: 4, 9 or 16 channels
  /// and a name containing "ambix", "ambisonic", "bformat", "b-format" or "fuma", or the tag "foa" or "hoa" at the start
  /// of a word and not followed by a letter ("hoa3" is one, "foam" and "whoa" are not). The convention is FuMa for a
  /// "fuma" in the name, N3D for a word "n3d" on its own (between separators or the name's ends, so "sn3d" is not one),
  /// else ambiX.
  PL_PLASMAAUDIOPLUGIN_DLL bool GuessFormatFromFileName(plStringView sFileName, plUInt32 uiChannels, plAudioAmbisonicFormat::Enum& out_format);

  /// \brief The weight of each order 0 to uiOrder (uiOrder + 1 values).
  PL_PLASMAAUDIOPLUGIN_DLL void GetOrderWeights(plAudioAmbisonicWeighting::Enum eWeighting, plUInt32 uiOrder, float* out_pWeights);

  /// \brief Per-order gains that widen an encoded source by fSpread in [0, 1], 1 being fully omnidirectional.
  ///
  /// The higher orders fade as (1 - spread)^l. The gains are scaled so the energy a decoder with pDecoderWeights produces
  /// for a diffuse field stays the same, which keeps the loudness of a source steady as it widens.
  PL_PLASMAAUDIOPLUGIN_DLL void GetSpreadWeights(plUInt32 uiOrder, float fSpread, const float* pDecoderWeights, float* out_pWeights);

  /// \brief The decoder weights GetSpreadWeights() takes, measured from a finished decoder.
  ///
  /// pOrderEnergy[l] is the summed square of every decoder coefficient (or filter tap) of order l's channels, over all
  /// outputs. Averaged over directions an SN3D encoding gives each channel of order l the energy 1 / (2l + 1), so order l
  /// brings pOrderEnergy[l] / (2l + 1) to the output; the weights are scaled so that GetSpreadWeights() counts it as
  /// (2l + 1) w_l^2, with w_0 = 1. An order the decoder leaves out weighs 0. With no energy in W the weights are all 1.
  PL_PLASMAAUDIOPLUGIN_DLL void GetDecoderOrderWeights(plUInt32 uiOrder, const double* pOrderEnergy, float* out_pWeights);

  /// \brief The (N+1)^2 x (N+1)^2 row-major matrix that rotates an ambiX field by mRotation.
  ///
  /// mRotation maps directions of the ambiX frame: a source encoded at d moves to mRotation * d. The matrix is block
  /// diagonal (orders never mix) and is the same in SN3D and N3D. It is computed exactly with a product quadrature.
  PL_PLASMAAUDIOPLUGIN_DLL void ComputeRotationMatrix(plUInt32 uiOrder, const plMat3& mRotation, float* out_pMatrix);

  /// \brief pOut = matrix * pIn for one frame, using only the diagonal blocks. pIn and pOut must not overlap.
  PL_PLASMAAUDIOPLUGIN_DLL void ApplyRotation(plUInt32 uiOrder, const float* pMatrix, const float* pIn, float* pOut);

  /// \brief Gauss-Legendre in sin(elevation) times equally spaced azimuths: exact for spherical polynomials of degree up
  /// to min(2 * uiElevations - 1, uiAzimuths - 1).
  PL_PLASMAAUDIOPLUGIN_DLL void MakeGaussProductQuadrature(plUInt32 uiElevations, plUInt32 uiAzimuths, plDynamicArray<plAudioSpherePoint>& out_points);

  /// \brief uiCount nearly uniform points on a Fibonacci spiral, each with the weight 4 pi / uiCount.
  PL_PLASMAAUDIOPLUGIN_DLL void MakeFibonacciSphere(plUInt32 uiCount, plDynamicArray<plAudioSpherePoint>& out_points);

  /// \brief The nodes and weights of uiCount-point Gauss-Legendre quadrature on [-1, 1].
  PL_PLASMAAUDIOPLUGIN_DLL void GetGaussLegendre(plUInt32 uiCount, double* out_pNodes, double* out_pWeights);
} // namespace plAudioAmbisonics
