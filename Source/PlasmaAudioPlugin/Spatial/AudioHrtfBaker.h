#pragma once

#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Math/Vec3.h>
#include <Foundation/Strings/String.h>
#include <Foundation/Types/Status.h>
#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

class plAudioHrtfSet;

/// \brief Measured head-related impulse responses, as an HRTF database holds them (for example a SOFA
/// SimpleFreeFieldHRIR file).
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioHrtfMeasurements
{
  plString m_sName;   ///< shown in the editor and the logs, e.g. "SADIE II KEMAR (D2)"
  plString m_sSource; ///< where the data comes from and its licence

  plUInt32 m_uiSampleRate = 0;
  plUInt32 m_uiIrLength = 0;

  /// The direction of each measurement in listener space (+x forward, +y right, +z up); need not be normalized.
  plDynamicArray<plVec3> m_Directions;

  /// Per measurement the left, then the right response, m_uiIrLength frames each.
  plDynamicArray<float> m_Irs;
};

/// \brief How plAudioHrtfBaker turns measurements into a set.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioHrtfBakeSettings
{
  /// Subdivisions of the geodesic sphere whose vertices pick the directions to keep: 2 = 162, 3 = 642 (about 8 degrees
  /// apart, the built-in set), 4 = 2562. The measured direction closest to each vertex is kept, once.
  plUInt32 m_uiSubdivisions = 3;

  /// Length of the stored responses in frames, at most plAudioHrtfSet::MaxIrLength.
  plUInt32 m_uiTaps = 256;
};

/// \brief Turns measured responses into a plAudioHrtfSet, the same way Utilities/BakeHrtf.py made the built-in set.
///
/// - keeps the measured direction closest to each vertex of a geodesic sphere, so the set is evenly dense;
/// - turns every response into its minimum-phase version (real cepstrum), cut to the tap count with a short fade, so
///   three neighbouring responses blend without comb filtering;
/// - measures the interaural delay by cross-correlation below 1.5 kHz (refined to a fraction of a frame) and stores it
///   apart from the responses, less the small delay the minimum-phase pair has of its own;
/// - triangulates the kept directions (their convex hull).
///
/// Runs in the editor's asset transform; it allocates and takes about a second for a 642-direction set.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioHrtfBaker
{
public:
  static plStatus Bake(const plAudioHrtfMeasurements& measurements, const plAudioHrtfBakeSettings& settings, plAudioHrtfSet& out_set);

  /// \brief Frames by which the right ear lags the left (negative when the right ear hears first): cross-correlation
  /// of both ears below 1.5 kHz, refined with a parabola through the peak, within +-1 ms.
  static double MeasureInterauralDelay(const float* pLeft, const float* pRight, plUInt32 uiLength, plUInt32 uiSampleRate);

  /// \brief The minimum-phase version of a response (real cepstrum), uiTaps frames long with a short fade at the end.
  static void MakeMinimumPhase(const float* pIr, plUInt32 uiLength, plUInt32 uiTaps, float* out_pResult);

  /// \brief The triangles of the convex hull of directions, wound outwards (three indices per face).
  ///
  /// Every direction is a corner, also where four or more lie on one circle; only a near duplicate of another
  /// direction (within about 1e-6) is left out of the faces. Fails when the directions span no volume.
  static plResult Triangulate(plArrayPtr<const plVec3> points, plDynamicArray<plUInt16>& out_faces);

  /// \brief Evenly spread directions: the vertices of an icosahedron subdivided uiSubdivisions times (3 = 642).
  static void MakeEvenDirections(plUInt32 uiSubdivisions, plDynamicArray<plVec3>& out_directions);
};
