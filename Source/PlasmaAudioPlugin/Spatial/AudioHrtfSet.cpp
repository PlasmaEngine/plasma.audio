#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/IO/Stream.h>
#include <Foundation/Logging/Log.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSet.h>

#include <cmath>

namespace
{
  constexpr char s_Magic[4] = {'P', 'L', 'H', 'R'};
  constexpr plUInt32 s_MaxStringBytes = 64 * 1024;

  template <typename T>
  plResult ReadRaw(plStreamReader& inout_stream, T* pData, plUInt64 uiCount)
  {
    const plUInt64 uiBytes = uiCount * sizeof(T);
    return inout_stream.ReadBytes(pData, uiBytes) == uiBytes ? PL_SUCCESS : PL_FAILURE;
  }

  plResult ReadString(plStreamReader& inout_stream, plString& out_sText)
  {
    plUInt32 uiBytes = 0;
    PL_SUCCEED_OR_RETURN(ReadRaw(inout_stream, &uiBytes, 1));
    if (uiBytes > s_MaxStringBytes)
      return PL_FAILURE;

    plDynamicArray<char> text;
    text.SetCountUninitialized(uiBytes + 1);
    PL_SUCCEED_OR_RETURN(ReadRaw(inout_stream, text.GetData(), uiBytes));
    text[uiBytes] = '\0';
    out_sText = text.GetData();
    return PL_SUCCESS;
  }

  void WriteString(plStreamWriter& inout_stream, const plString& sText)
  {
    const plUInt32 uiBytes = sText.GetElementCount();
    inout_stream.WriteBytes(&uiBytes, sizeof(uiBytes)).IgnoreResult();
    inout_stream.WriteBytes(sText.GetData(), uiBytes).IgnoreResult();
  }

  /// The angle between two unit vectors, in radians.
  float AngleBetween(const plVec3& a, const plVec3& b)
  {
    return std::acos(plMath::Clamp(a.Dot(b), -1.0f, 1.0f));
  }

  /// The direction through point (u, v) in [-1, 1] of cube face iFace (+x, -x, +y, -y, +z, -z).
  plVec3 CubeDirection(plUInt32 uiFace, float u, float v)
  {
    plVec3 d;
    switch (uiFace)
    {
      case 0: d.Set(1.0f, u, v); break;
      case 1: d.Set(-1.0f, u, v); break;
      case 2: d.Set(u, 1.0f, v); break;
      case 3: d.Set(u, -1.0f, v); break;
      case 4: d.Set(u, v, 1.0f); break;
      default: d.Set(u, v, -1.0f); break;
    }
    return d.GetNormalized();
  }

  double Sinc(double x)
  {
    if (std::abs(x) < 1e-9)
      return 1.0;
    const double px = plMath::Pi<double>() * x;
    return std::sin(px) / px;
  }
} // namespace

void plAudioHrtfSet::Clear()
{
  m_sName.Clear();
  m_sSource.Clear();
  m_uiSampleRate = 0;
  m_uiIrLength = 0;
  m_fMaxDelay = 0.0f;
  m_fLoudnessGain = 1.0f;
  m_Directions.Clear();
  m_DelaysLeft.Clear();
  m_DelaysRight.Clear();
  m_Faces.Clear();
  m_Irs.Clear();
  m_FaceInverse.Clear();
  m_CellStart.Clear();
  m_CellFaces.Clear();
}

plResult plAudioHrtfSet::Read(plStreamReader& inout_stream)
{
  Clear();

  auto Fail = [this](const char* szWhat) -> plResult
  {
    plLog::Error("HRTF set: {}", szWhat);
    Clear();
    return PL_FAILURE;
  };

  char magic[4] = {};
  if (ReadRaw(inout_stream, magic, 4).Failed() || plMemoryUtils::Compare(magic, s_Magic, 4) != 0)
    return Fail("not a .plAudioHrtf file");

  plUInt32 header[5] = {};
  if (ReadRaw(inout_stream, header, 5).Failed())
    return Fail("truncated header");

  const plUInt32 uiVersion = header[0];
  const plUInt32 uiSampleRate = header[1];
  const plUInt32 uiIrLength = header[2];
  const plUInt32 uiDirections = header[3];
  const plUInt32 uiFaces = header[4];

  if (uiVersion != FileVersion)
    return Fail("unknown version");
  if (uiSampleRate < 8000 || uiSampleRate > 384000 || uiIrLength == 0 || uiIrLength > MaxIrLength || uiDirections < 4 || uiDirections > MaxDirections || uiFaces < 4 || uiFaces > 2 * MaxDirections)
    return Fail("header values out of range");

  plString sName, sSource;
  if (ReadString(inout_stream, sName).Failed() || ReadString(inout_stream, sSource).Failed())
    return Fail("truncated name");

  plDynamicArray<float> directionData;
  directionData.SetCountUninitialized(uiDirections * 5);
  if (ReadRaw(inout_stream, directionData.GetData(), directionData.GetCount()).Failed())
    return Fail("truncated directions");

  plDynamicArray<plUInt16> faces;
  faces.SetCountUninitialized(uiFaces * 3);
  if (ReadRaw(inout_stream, faces.GetData(), faces.GetCount()).Failed())
    return Fail("truncated faces");

  plDynamicArray<float> irs;
  irs.SetCountUninitialized(uiDirections * 2 * uiIrLength);
  if (ReadRaw(inout_stream, irs.GetData(), irs.GetCount()).Failed())
    return Fail("truncated responses");

  plDynamicArray<plVec3> directions;
  plDynamicArray<float> delaysLeft, delaysRight;
  directions.SetCountUninitialized(uiDirections);
  delaysLeft.SetCountUninitialized(uiDirections);
  delaysRight.SetCountUninitialized(uiDirections);
  for (plUInt32 i = 0; i < uiDirections; ++i)
  {
    directions[i].Set(directionData[i * 5 + 0], directionData[i * 5 + 1], directionData[i * 5 + 2]);
    delaysLeft[i] = directionData[i * 5 + 3];
    delaysRight[i] = directionData[i * 5 + 4];
  }

  if (Create(sName, sSource, uiSampleRate, uiIrLength, directions, delaysLeft, delaysRight, faces, irs).Failed())
    return Fail("invalid geometry");

  return PL_SUCCESS;
}

void plAudioHrtfSet::Write(plStreamWriter& inout_stream) const
{
  inout_stream.WriteBytes(s_Magic, 4).IgnoreResult();
  const plUInt32 header[5] = {FileVersion, m_uiSampleRate, m_uiIrLength, m_Directions.GetCount(), m_Faces.GetCount() / 3};
  inout_stream.WriteBytes(header, sizeof(header)).IgnoreResult();
  WriteString(inout_stream, m_sName);
  WriteString(inout_stream, m_sSource);

  for (plUInt32 i = 0; i < m_Directions.GetCount(); ++i)
  {
    const float values[5] = {m_Directions[i].x, m_Directions[i].y, m_Directions[i].z, m_DelaysLeft[i], m_DelaysRight[i]};
    inout_stream.WriteBytes(values, sizeof(values)).IgnoreResult();
  }

  inout_stream.WriteBytes(m_Faces.GetData(), m_Faces.GetCount() * sizeof(plUInt16)).IgnoreResult();
  inout_stream.WriteBytes(m_Irs.GetData(), m_Irs.GetCount() * sizeof(float)).IgnoreResult();
}

plResult plAudioHrtfSet::Create(plStringView sName, plStringView sSource, plUInt32 uiSampleRate, plUInt32 uiIrLength, plArrayPtr<const plVec3> directions,
  plArrayPtr<const float> delaysLeft, plArrayPtr<const float> delaysRight, plArrayPtr<const plUInt16> faces, plArrayPtr<const float> irs)
{
  Clear();

  const plUInt32 uiDirections = directions.GetCount();
  if (uiDirections < 4 || uiDirections > MaxDirections || delaysLeft.GetCount() != uiDirections || delaysRight.GetCount() != uiDirections || faces.GetCount() < 12 ||
      faces.GetCount() % 3 != 0 || uiIrLength == 0 || uiIrLength > MaxIrLength || irs.GetCount() != uiDirections * 2 * uiIrLength || uiSampleRate == 0)
  {
    return PL_FAILURE;
  }

  for (plUInt16 uiIndex : faces)
  {
    if (uiIndex >= uiDirections)
      return PL_FAILURE;
  }

  m_sName = sName;
  m_sSource = sSource;
  m_uiSampleRate = uiSampleRate;
  m_uiIrLength = uiIrLength;

  m_Directions.SetCountUninitialized(uiDirections);
  m_DelaysLeft = delaysLeft;
  m_DelaysRight = delaysRight;
  m_Faces = faces;
  m_Irs = irs;

  for (plUInt32 i = 0; i < uiDirections; ++i)
  {
    plVec3 d = directions[i];
    if (!d.IsValid() || d.NormalizeIfNotZero(plVec3::MakeZero()).Failed() || !plMath::IsFinite(m_DelaysLeft[i]) || !plMath::IsFinite(m_DelaysRight[i]) ||
        m_DelaysLeft[i] < 0.0f || m_DelaysRight[i] < 0.0f)
    {
      Clear();
      return PL_FAILURE;
    }

    m_Directions[i] = d;
    m_fMaxDelay = plMath::Max(m_fMaxDelay, plMath::Max(m_DelaysLeft[i], m_DelaysRight[i]));
  }

  for (float f : m_Irs)
  {
    if (!plMath::IsFinite(f))
    {
      Clear();
      return PL_FAILURE;
    }
  }

  if (BuildIndex().Failed())
  {
    Clear();
    return PL_FAILURE;
  }

  return PL_SUCCESS;
}

plResult plAudioHrtfSet::BuildIndex()
{
  // loudness: the responses' energy, averaged over the directions and both ears, against equal-power panning's 0.5
  {
    double fEnergy = 0.0;
    for (float f : m_Irs)
      fEnergy += static_cast<double>(f) * f;

    const double fPerEar = m_Directions.IsEmpty() ? 0.5 : fEnergy / (2.0 * m_Directions.GetCount());
    m_fLoudnessGain = fPerEar > 1e-12 ? static_cast<float>(plMath::Clamp(std::sqrt(0.5 / fPerEar), 0.25, 2.0)) : 1.0f;
  }

  const plUInt32 uiFaces = m_Faces.GetCount() / 3;

  // barycentric solve per face, and its bounding cap on the sphere
  m_FaceInverse.SetCountUninitialized(uiFaces * 3);
  plDynamicArray<plVec3> capCenters;
  plDynamicArray<float> capRadii;
  capCenters.SetCountUninitialized(uiFaces);
  capRadii.SetCountUninitialized(uiFaces);

  for (plUInt32 f = 0; f < uiFaces; ++f)
  {
    const plVec3& a = m_Directions[m_Faces[f * 3 + 0]];
    const plVec3& b = m_Directions[m_Faces[f * 3 + 1]];
    const plVec3& c = m_Directions[m_Faces[f * 3 + 2]];

    const float fDet = a.Dot(b.CrossRH(c));
    if (plMath::Abs(fDet) < 1e-8f)
      return PL_FAILURE; // a face through the centre, or a degenerate one

    m_FaceInverse[f * 3 + 0] = b.CrossRH(c) / fDet;
    m_FaceInverse[f * 3 + 1] = c.CrossRH(a) / fDet;
    m_FaceInverse[f * 3 + 2] = a.CrossRH(b) / fDet;

    plVec3 vCenter = a + b + c;
    vCenter.NormalizeIfNotZero(a).IgnoreResult();
    capCenters[f] = vCenter;
    capRadii[f] = plMath::Max(AngleBetween(vCenter, a), plMath::Max(AngleBetween(vCenter, b), AngleBetween(vCenter, c)));
  }

  // every cube-map cell lists the faces whose cap overlaps the cell's cap
  const plUInt32 uiCells = 6 * CellsPerSide * CellsPerSide;
  m_CellStart.SetCountUninitialized(uiCells + 1);
  m_CellFaces.Clear();
  m_CellFaces.Reserve(uiFaces * 4);

  const float fStep = 2.0f / CellsPerSide;
  for (plUInt32 uiCubeFace = 0; uiCubeFace < 6; ++uiCubeFace)
  {
    for (plUInt32 j = 0; j < CellsPerSide; ++j)
    {
      for (plUInt32 i = 0; i < CellsPerSide; ++i)
      {
        const plUInt32 uiCell = (uiCubeFace * CellsPerSide + j) * CellsPerSide + i;
        m_CellStart[uiCell] = m_CellFaces.GetCount();

        const float u0 = -1.0f + i * fStep;
        const float v0 = -1.0f + j * fStep;
        const plVec3 vCellCenter = CubeDirection(uiCubeFace, u0 + 0.5f * fStep, v0 + 0.5f * fStep);
        const float fCellRadius = plMath::Max(plMath::Max(AngleBetween(vCellCenter, CubeDirection(uiCubeFace, u0, v0)), AngleBetween(vCellCenter, CubeDirection(uiCubeFace, u0 + fStep, v0))),
          plMath::Max(AngleBetween(vCellCenter, CubeDirection(uiCubeFace, u0, v0 + fStep)), AngleBetween(vCellCenter, CubeDirection(uiCubeFace, u0 + fStep, v0 + fStep))));

        for (plUInt32 f = 0; f < uiFaces; ++f)
        {
          if (AngleBetween(vCellCenter, capCenters[f]) <= fCellRadius + capRadii[f] + 1e-3f)
            m_CellFaces.PushBack(f);
        }

        if (m_CellFaces.GetCount() == m_CellStart[uiCell])
          return PL_FAILURE; // the faces do not cover the sphere
      }
    }
  }

  m_CellStart[uiCells] = m_CellFaces.GetCount();
  m_CellFaces.Compact();
  return PL_SUCCESS;
}

plUInt32 plAudioHrtfSet::GetCell(const plVec3& d)
{
  const float ax = plMath::Abs(d.x);
  const float ay = plMath::Abs(d.y);
  const float az = plMath::Abs(d.z);

  plUInt32 uiCubeFace;
  float u, v;
  if (ax >= ay && ax >= az)
  {
    uiCubeFace = d.x >= 0.0f ? 0 : 1;
    u = d.y / ax;
    v = d.z / ax;
  }
  else if (ay >= az)
  {
    uiCubeFace = d.y >= 0.0f ? 2 : 3;
    u = d.x / ay;
    v = d.z / ay;
  }
  else
  {
    uiCubeFace = d.z >= 0.0f ? 4 : 5;
    u = d.x / az;
    v = d.y / az;
  }

  const plUInt32 i = plMath::Min(static_cast<plUInt32>((u + 1.0f) * 0.5f * CellsPerSide), CellsPerSide - 1);
  const plUInt32 j = plMath::Min(static_cast<plUInt32>((v + 1.0f) * 0.5f * CellsPerSide), CellsPerSide - 1);
  return (uiCubeFace * CellsPerSide + j) * CellsPerSide + i;
}

void plAudioHrtfSet::Lookup(const plVec3& vDirection, plAudioHrtfBlend& out_blend) const
{
  out_blend = plAudioHrtfBlend();
  if (m_Directions.IsEmpty())
    return;

  plVec3 d = vDirection;
  if (!d.IsValid() || d.NormalizeIfNotZero(plVec3::MakeZero()).Failed())
    d.Set(1.0f, 0.0f, 0.0f);

  const plUInt32 uiCell = GetCell(d);

  // the face whose smallest weight is largest: inside it when that weight is >= 0, otherwise the closest miss
  float fBestMin = -plMath::MaxValue<float>();
  plUInt32 uiBestFace = m_CellFaces[m_CellStart[uiCell]];
  plVec3 vBestWeights(1.0f, 0.0f, 0.0f);

  for (plUInt32 k = m_CellStart[uiCell]; k < m_CellStart[uiCell + 1]; ++k)
  {
    const plUInt32 f = m_CellFaces[k];
    const plVec3 w(m_FaceInverse[f * 3 + 0].Dot(d), m_FaceInverse[f * 3 + 1].Dot(d), m_FaceInverse[f * 3 + 2].Dot(d));
    const float fMin = plMath::Min(w.x, w.y, w.z);
    if (fMin > fBestMin && w.x + w.y + w.z > 0.0f)
    {
      fBestMin = fMin;
      uiBestFace = f;
      vBestWeights = w;
      if (fMin >= 0.0f)
        break;
    }
  }

  vBestWeights.x = plMath::Max(vBestWeights.x, 0.0f);
  vBestWeights.y = plMath::Max(vBestWeights.y, 0.0f);
  vBestWeights.z = plMath::Max(vBestWeights.z, 0.0f);
  const float fSum = vBestWeights.x + vBestWeights.y + vBestWeights.z;
  if (fSum <= 0.0f)
    vBestWeights.Set(1.0f, 0.0f, 0.0f);
  else
    vBestWeights /= fSum;

  for (plUInt32 c = 0; c < 3; ++c)
    out_blend.m_uiDirection[c] = m_Faces[uiBestFace * 3 + c];

  out_blend.m_fWeight[0] = vBestWeights.x;
  out_blend.m_fWeight[1] = vBestWeights.y;
  out_blend.m_fWeight[2] = vBestWeights.z;
}

void plAudioHrtfSet::Blend(const plAudioHrtfBlend& blend, plUInt32 uiLength, float* pLeft, float* pRight, float& out_fDelayLeft, float& out_fDelayRight) const
{
  uiLength = plMath::Min(uiLength, m_uiIrLength);
  plMemoryUtils::ZeroFill(pLeft, uiLength);
  plMemoryUtils::ZeroFill(pRight, uiLength);
  out_fDelayLeft = 0.0f;
  out_fDelayRight = 0.0f;

  if (m_Directions.IsEmpty())
    return;

  for (plUInt32 c = 0; c < 3; ++c)
  {
    const float fWeight = blend.m_fWeight[c];
    if (fWeight <= 0.0f)
      continue;

    const plUInt32 uiDir = blend.m_uiDirection[c];
    const float* pIrLeft = GetIr(uiDir, 0);
    const float* pIrRight = GetIr(uiDir, 1);
    for (plUInt32 i = 0; i < uiLength; ++i)
    {
      pLeft[i] += fWeight * pIrLeft[i];
      pRight[i] += fWeight * pIrRight[i];
    }

    out_fDelayLeft += fWeight * m_DelaysLeft[uiDir];
    out_fDelayRight += fWeight * m_DelaysRight[uiDir];
  }
}

void plAudioHrtfSet::MakeResampled(plUInt32 uiSampleRate, plAudioHrtfSet& out_set) const
{
  if (uiSampleRate == m_uiSampleRate || uiSampleRate == 0 || !IsValid())
  {
    out_set = *this;
    return;
  }

  const double fRatio = static_cast<double>(uiSampleRate) / m_uiSampleRate; // output frames per input frame
  const double fCutoff = plMath::Min(1.0, fRatio);                             // relative to the input Nyquist
  constexpr plInt32 iHalfTaps = 16;                                            // of the kernel, in input frames at the cutoff
  const double fKernelHalfWidth = iHalfTaps / fCutoff;

  // A band-limited version of a minimum-phase response rings before its onset. Every response starts that ringing
  // after a lead-in of the kernel's half width, so cutting at frame 0 does not change its spectrum; the lead-in is the
  // same for every direction and ear and only adds latency.
  const plUInt32 uiLeadIn = static_cast<plUInt32>(std::ceil(fKernelHalfWidth * fRatio));
  const plUInt32 uiNewLength = plMath::Clamp<plUInt32>(static_cast<plUInt32>(std::ceil(m_uiIrLength * fRatio)) + uiLeadIn, 1u, MaxIrLength);

  plDynamicArray<float> irs;
  irs.SetCountUninitialized(m_Directions.GetCount() * 2 * uiNewLength);

  // h'[n] = h(n / ratio) / ratio, h band-limited to the lower of the two rates: the same continuous response sampled
  // at the new rate, so the frequency response stays the same
  for (plUInt32 r = 0; r < m_Directions.GetCount() * 2; ++r)
  {
    const float* pIn = m_Irs.GetData() + r * m_uiIrLength;
    float* pOut = irs.GetData() + r * uiNewLength;

    for (plUInt32 n = 0; n < uiNewLength; ++n)
    {
      const double t = (static_cast<double>(n) - uiLeadIn) / fRatio; // in input frames
      const plInt32 iFirst = plMath::Max(0, static_cast<plInt32>(std::floor(t - fKernelHalfWidth)));
      const plInt32 iLast = plMath::Min(static_cast<plInt32>(m_uiIrLength) - 1, static_cast<plInt32>(std::ceil(t + fKernelHalfWidth)));

      double fSum = 0.0;
      for (plInt32 k = iFirst; k <= iLast; ++k)
      {
        const double x = t - k;
        if (plMath::Abs(x) >= fKernelHalfWidth)
          continue;
        const double fWindow = 0.5 * (1.0 + std::cos(plMath::Pi<double>() * x / fKernelHalfWidth));
        fSum += pIn[k] * fCutoff * Sinc(fCutoff * x) * fWindow;
      }

      pOut[n] = static_cast<float>(fSum / fRatio);
    }
  }

  plDynamicArray<float> delaysLeft = m_DelaysLeft;
  plDynamicArray<float> delaysRight = m_DelaysRight;
  for (plUInt32 i = 0; i < delaysLeft.GetCount(); ++i)
  {
    delaysLeft[i] = static_cast<float>(delaysLeft[i] * fRatio);
    delaysRight[i] = static_cast<float>(delaysRight[i] * fRatio);
  }

  out_set.Create(m_sName, m_sSource, uiSampleRate, uiNewLength, m_Directions, delaysLeft, delaysRight, m_Faces, irs).IgnoreResult();

  // the energy of the resampled responses depends on the new rate (white noise spreads over another band); the set
  // is as loud as before, so it keeps the gain measured at its own rate
  out_set.m_fLoudnessGain = m_fLoudnessGain;
}

plUInt64 plAudioHrtfSet::GetMemoryUsage() const
{
  return m_Directions.GetHeapMemoryUsage() + m_DelaysLeft.GetHeapMemoryUsage() + m_DelaysRight.GetHeapMemoryUsage() + m_Faces.GetHeapMemoryUsage() +
         m_Irs.GetHeapMemoryUsage() + m_FaceInverse.GetHeapMemoryUsage() + m_CellStart.GetHeapMemoryUsage() + m_CellFaces.GetHeapMemoryUsage();
}
