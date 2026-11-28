#pragma once

#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Math/Vec3.h>
#include <Foundation/Strings/String.h>
#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

class plStreamReader;
class plStreamWriter;

/// \brief The three measured directions around a direction and how much each one contributes.
struct plAudioHrtfBlend
{
  plUInt32 m_uiDirection[3] = {0, 0, 0};
  float m_fWeight[3] = {1.0f, 0.0f, 0.0f}; ///< 0..1, sum to 1
};

/// \brief A set of head-related impulse responses measured on a sphere around the listener (the .plAudioHrtf format).
///
/// Every direction has a minimum-phase left and right impulse response and a separate delay per ear, so three
/// neighbouring directions blend without comb filtering. The directions are triangulated; Lookup() finds the triangle
/// a direction falls into through a cube-map index built at load, in a time that does not grow with the set.
///
/// Directions are in listener space: +x forward, +y right, +z up. The format is written by Utilities/BakeHrtf.py (see
/// the layout there). Reading allocates; Lookup() and Blend() do not, and are safe to call from any thread while
/// nothing modifies the set.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioHrtfSet
{
public:
  static constexpr plUInt32 FileVersion = 1;
  static constexpr plUInt32 MaxIrLength = 2048;
  static constexpr plUInt32 MaxDirections = 65535;

  /// \brief Reads a .plAudioHrtf file and builds the lookup index. Fails (and logs) on a corrupt or unknown file.
  plResult Read(plStreamReader& inout_stream);
  void Write(plStreamWriter& inout_stream) const;

  /// \brief Builds a set from raw data (used by importers and tests). pIrs holds per direction the left then the right
  /// response, uiIrLength frames each.
  plResult Create(plStringView sName, plStringView sSource, plUInt32 uiSampleRate, plUInt32 uiIrLength, plArrayPtr<const plVec3> directions,
    plArrayPtr<const float> delaysLeft, plArrayPtr<const float> delaysRight, plArrayPtr<const plUInt16> faces, plArrayPtr<const float> irs);

  /// \brief A copy of this set at another sample rate: the responses are resampled with a windowed sinc and the
  /// delays scaled. Returns a plain copy when the rates match.
  void MakeResampled(plUInt32 uiSampleRate, plAudioHrtfSet& out_set) const;

  void Clear();
  bool IsValid() const { return !m_Directions.IsEmpty(); }

  /// \brief The triangle of measured directions vDirection falls into, with barycentric weights. vDirection need not
  /// be normalized; a zero vector counts as straight ahead.
  void Lookup(const plVec3& vDirection, plAudioHrtfBlend& out_blend) const;

  /// \brief Writes the blended left and right responses (uiLength frames each, at most GetIrLength(); the rest is cut)
  /// and the blended delays in frames.
  void Blend(const plAudioHrtfBlend& blend, plUInt32 uiLength, float* pLeft, float* pRight, float& out_fDelayLeft, float& out_fDelayRight) const;

  plUInt32 GetSampleRate() const { return m_uiSampleRate; }
  plUInt32 GetIrLength() const { return m_uiIrLength; }
  plUInt32 GetNumDirections() const { return m_Directions.GetCount(); }
  plUInt32 GetNumFaces() const { return m_Faces.GetCount() / 3; }
  const plVec3& GetDirection(plUInt32 uiIndex) const { return m_Directions[uiIndex]; }
  float GetDelayLeft(plUInt32 uiIndex) const { return m_DelaysLeft[uiIndex]; }
  float GetDelayRight(plUInt32 uiIndex) const { return m_DelaysRight[uiIndex]; }
  const float* GetIr(plUInt32 uiIndex, plUInt32 uiEar) const { return m_Irs.GetData() + (2 * uiIndex + uiEar) * m_uiIrLength; }
  plUInt32 GetFaceIndex(plUInt32 uiFace, plUInt32 uiCorner) const { return m_Faces[uiFace * 3 + uiCorner]; }
  const plString& GetName() const { return m_sName; }
  const plString& GetSource() const { return m_sSource; }

  /// \brief The largest delay of any direction and ear, in frames.
  float GetMaxDelay() const { return m_fMaxDelay; }

  /// \brief The gain that makes the set as loud as equal-power panning: its responses, averaged over every direction and
  /// both ears, carry this much less (or more) energy than panning's 0.5 per ear. The HRTF node applies it, so switching
  /// between headphones and speakers does not jump in level, whatever set is loaded. Within 0.25 to 2 (-12 to +6 dB).
  float GetLoudnessGain() const { return m_fLoudnessGain; }

  /// \brief Bytes used by the responses, directions, faces and index.
  plUInt64 GetMemoryUsage() const;

private:
  static constexpr plUInt32 CellsPerSide = 16;

  plResult BuildIndex();
  static plUInt32 GetCell(const plVec3& vDirection);

  plString m_sName;
  plString m_sSource;
  plUInt32 m_uiSampleRate = 0;
  plUInt32 m_uiIrLength = 0;
  float m_fMaxDelay = 0.0f;
  float m_fLoudnessGain = 1.0f;

  plDynamicArray<plVec3> m_Directions;
  plDynamicArray<float> m_DelaysLeft;
  plDynamicArray<float> m_DelaysRight;
  plDynamicArray<plUInt16> m_Faces; ///< three direction indices per face, wound outwards
  plDynamicArray<float> m_Irs;      ///< per direction: left, then right, m_uiIrLength each

  // per face: the rows of the inverse of the matrix whose columns are the three directions, so the barycentric
  // weights of d are (row0 . d, row1 . d, row2 . d)
  plDynamicArray<plVec3> m_FaceInverse;

  // cube-map index: the faces that may contain a direction of each cell, m_CellStart[c] .. m_CellStart[c + 1]
  plDynamicArray<plUInt32> m_CellStart;
  plDynamicArray<plUInt32> m_CellFaces;
};
