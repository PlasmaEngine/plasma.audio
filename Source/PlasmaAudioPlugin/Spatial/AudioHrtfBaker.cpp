#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/Containers/HashTable.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfBaker.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSet.h>

#include <cmath>

// the plugin builds as unity: these names are prefixed so they do not meet other files' file-local helpers
namespace
{
  struct BakeComplex
  {
    double m_fRe = 0.0;
    double m_fIm = 0.0;
  };

  plUInt32 BakeNextPowerOfTwo(plUInt32 uiValue)
  {
    plUInt32 uiResult = 1;
    while (uiResult < uiValue)
      uiResult <<= 1;
    return uiResult;
  }

  /// In-place radix-2 FFT of a power-of-two length; the inverse divides by the length. Double precision: the bake
  /// takes cepstra, where single precision loses the small magnitudes. The twiddle factors come from a table per
  /// length, computed directly rather than by repeated multiplication so the error does not grow with the length.
  void BakeFft(plArrayPtr<BakeComplex> data, bool bInverse)
  {
    const plUInt32 n = data.GetCount();

    plDynamicArray<BakeComplex> twiddles;
    twiddles.SetCount(n / 2);
    for (plUInt32 k = 0; k < n / 2; ++k)
    {
      const double fAngle = -2.0 * plMath::Pi<double>() * k / n;
      twiddles[k] = {std::cos(fAngle), std::sin(fAngle)};
    }

    for (plUInt32 i = 1, j = 0; i < n; ++i)
    {
      plUInt32 uiBit = n >> 1;
      for (; j & uiBit; uiBit >>= 1)
        j ^= uiBit;
      j ^= uiBit;

      if (i < j)
        plMath::Swap(data[i], data[j]);
    }

    for (plUInt32 uiLength = 2; uiLength <= n; uiLength <<= 1)
    {
      const plUInt32 uiHalf = uiLength / 2;
      const plUInt32 uiStride = n / uiLength;

      for (plUInt32 i = 0; i < n; i += uiLength)
      {
        for (plUInt32 j = 0; j < uiHalf; ++j)
        {
          const BakeComplex& w = twiddles[j * uiStride];
          const double fWr = w.m_fRe;
          const double fWi = bInverse ? -w.m_fIm : w.m_fIm;

          const BakeComplex u = data[i + j];
          const BakeComplex t = data[i + j + uiHalf];
          const BakeComplex v = {t.m_fRe * fWr - t.m_fIm * fWi, t.m_fRe * fWi + t.m_fIm * fWr};

          data[i + j] = {u.m_fRe + v.m_fRe, u.m_fIm + v.m_fIm};
          data[i + j + uiHalf] = {u.m_fRe - v.m_fRe, u.m_fIm - v.m_fIm};
        }
      }
    }

    if (bInverse)
    {
      for (BakeComplex& c : data)
      {
        c.m_fRe /= n;
        c.m_fIm /= n;
      }
    }
  }

  struct BakeVec3d
  {
    double x = 0.0, y = 0.0, z = 0.0;

    BakeVec3d operator-(const BakeVec3d& o) const { return {x - o.x, y - o.y, z - o.z}; }
    BakeVec3d operator+(const BakeVec3d& o) const { return {x + o.x, y + o.y, z + o.z}; }
    BakeVec3d operator*(double f) const { return {x * f, y * f, z * f}; }
    double Dot(const BakeVec3d& o) const { return x * o.x + y * o.y + z * o.z; }
    BakeVec3d Cross(const BakeVec3d& o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
    double Length() const { return std::sqrt(Dot(*this)); }
  };

  /// The vertices of an icosahedron subdivided uiSubdivisions times, on the unit sphere.
  void BakeGeodesicSphere(plUInt32 uiSubdivisions, plDynamicArray<BakeVec3d>& out_vertices)
  {
    const double t = (1.0 + std::sqrt(5.0)) / 2.0;
    const BakeVec3d corners[] = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t}, {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    const plUInt32 faces[][3] = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8}, {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};

    out_vertices.Clear();
    for (const BakeVec3d& v : corners)
      out_vertices.PushBack(v * (1.0 / v.Length()));

    plDynamicArray<plUInt32> tris;
    for (const auto& f : faces)
    {
      tris.PushBack(f[0]);
      tris.PushBack(f[1]);
      tris.PushBack(f[2]);
    }

    for (plUInt32 uiStep = 0; uiStep < uiSubdivisions; ++uiStep)
    {
      plHashTable<plUInt64, plUInt32> midpoints;
      auto Mid = [&](plUInt32 a, plUInt32 b) -> plUInt32
      {
        const plUInt64 uiKey = (static_cast<plUInt64>(plMath::Min(a, b)) << 32) | plMath::Max(a, b);
        if (const plUInt32* pIndex = midpoints.GetValue(uiKey))
          return *pIndex;

        const BakeVec3d m = out_vertices[a] + out_vertices[b];
        out_vertices.PushBack(m * (1.0 / m.Length()));
        midpoints[uiKey] = out_vertices.GetCount() - 1;
        return out_vertices.GetCount() - 1;
      };

      plDynamicArray<plUInt32> next;
      for (plUInt32 i = 0; i < tris.GetCount(); i += 3)
      {
        const plUInt32 a = tris[i], b = tris[i + 1], c = tris[i + 2];
        const plUInt32 ab = Mid(a, b), bc = Mid(b, c), ca = Mid(c, a);
        const plUInt32 split[] = {a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca};
        for (plUInt32 v : split)
          next.PushBack(v);
      }
      tris.Swap(next);
    }
  }
} // namespace

void plAudioHrtfBaker::MakeMinimumPhase(const float* pIr, plUInt32 uiLength, plUInt32 uiTaps, float* out_pResult)
{
  const plUInt32 n = BakeNextPowerOfTwo(plMath::Max(8192u, 4 * plMath::Max(uiLength, uiTaps)));

  plDynamicArray<BakeComplex> spectrum;
  spectrum.SetCount(n);
  for (plUInt32 i = 0; i < uiLength; ++i)
    spectrum[i].m_fRe = pIr[i];

  BakeFft(spectrum, false);

  // real cepstrum of the magnitude
  for (BakeComplex& c : spectrum)
  {
    const double fMag = std::sqrt(c.m_fRe * c.m_fRe + c.m_fIm * c.m_fIm);
    c = {std::log(plMath::Max(fMag, 1e-9)), 0.0};
  }
  BakeFft(spectrum, true);

  // fold the anti-causal part onto the causal part
  for (plUInt32 i = 0; i < n; ++i)
  {
    const double fCep = spectrum[i].m_fRe;
    if (i == 0 || i == n / 2)
      spectrum[i] = {fCep, 0.0};
    else if (i < n / 2)
      spectrum[i] = {2.0 * fCep, 0.0};
    else
      spectrum[i] = {0.0, 0.0};
  }

  BakeFft(spectrum, false);
  for (BakeComplex& c : spectrum)
  {
    const double fScale = std::exp(c.m_fRe);
    c = {fScale * std::cos(c.m_fIm), fScale * std::sin(c.m_fIm)};
  }
  BakeFft(spectrum, true);

  for (plUInt32 i = 0; i < uiTaps; ++i)
    out_pResult[i] = static_cast<float>(spectrum[i].m_fRe);

  const plUInt32 uiFade = plMath::Min(32u, uiTaps / 4);
  for (plUInt32 k = 0; k < uiFade; ++k)
  {
    const double fT = uiFade > 1 ? plMath::Pi<double>() * k / (uiFade - 1) : plMath::Pi<double>();
    out_pResult[uiTaps - uiFade + k] *= static_cast<float>(0.5 * (1.0 + std::cos(fT)));
  }
}

double plAudioHrtfBaker::MeasureInterauralDelay(const float* pLeft, const float* pRight, plUInt32 uiLength, plUInt32 uiSampleRate)
{
  const plUInt32 n = BakeNextPowerOfTwo(plMath::Max(4096u, 2 * uiLength));

  plDynamicArray<BakeComplex> left, right;
  left.SetCount(n);
  right.SetCount(n);
  for (plUInt32 i = 0; i < uiLength; ++i)
  {
    left[i].m_fRe = pLeft[i];
    right[i].m_fRe = pRight[i];
  }

  BakeFft(left, false);
  BakeFft(right, false);

  // conj(L) * R below 1.5 kHz, where the delay dominates the difference between the ears
  for (plUInt32 k = 0; k < n; ++k)
  {
    const double fFreq = static_cast<double>(plMath::Min(k, n - k)) * uiSampleRate / n;
    if (fFreq >= 1500.0)
    {
      left[k] = {0.0, 0.0};
      continue;
    }

    const BakeComplex l = left[k];
    const BakeComplex r = right[k];
    left[k] = {l.m_fRe * r.m_fRe + l.m_fIm * r.m_fIm, l.m_fRe * r.m_fIm - l.m_fIm * r.m_fRe};
  }
  BakeFft(left, true);

  const plInt32 iMaxLag = static_cast<plInt32>(uiSampleRate / 1000);
  auto Value = [&](plInt32 iLag)
  { return left[static_cast<plUInt32>((iLag + static_cast<plInt32>(n)) % static_cast<plInt32>(n))].m_fRe; };

  plInt32 iBest = 0;
  for (plInt32 iLag = -iMaxLag; iLag <= iMaxLag; ++iLag)
  {
    if (Value(iLag) > Value(iBest))
      iBest = iLag;
  }

  double fLag = iBest;
  if (iBest > -iMaxLag && iBest < iMaxLag)
  {
    const double a = Value(iBest - 1), b = Value(iBest), c = Value(iBest + 1);
    const double fDenom = a - 2.0 * b + c;
    if (std::abs(fDenom) > 1e-12)
      fLag += 0.5 * (a - c) / fDenom;
  }

  return fLag;
}

plResult plAudioHrtfBaker::Triangulate(plArrayPtr<const plVec3> points, plDynamicArray<plUInt16>& out_faces)
{
  out_faces.Clear();

  const plUInt32 uiCount = points.GetCount();
  if (uiCount < 4 || uiCount > plAudioHrtfSet::MaxDirections)
    return PL_FAILURE;

  // Measured grids often have four or more directions on one circle (a ring of one elevation), where the hull has
  // no unique triangulation and a coplanar point would not count as outside. Moving every point by a tiny,
  // deterministic amount along its radius puts each in general position; it stays a corner of the hull because
  // neighbouring directions are degrees apart, far more than the 1e-6 it moves.
  plDynamicArray<BakeVec3d> p;
  p.SetCount(uiCount);
  for (plUInt32 i = 0; i < uiCount; ++i)
  {
    const plVec3 v = points[i].GetNormalized();
    const double fJitter = 1.0 + 1e-6 * (static_cast<double>((i * 2654435761u) % 2001u) / 1000.0 - 1.0);
    p[i] = BakeVec3d{v.x, v.y, v.z} * fJitter;
  }

  struct Face
  {
    plUInt32 v[3];
    BakeVec3d n;
    double d = 0.0;
    bool bAlive = true;
    plUInt32 uiVisibleStamp = 0;
  };

  plDynamicArray<Face> faces;
  plHashTable<plUInt64, plUInt32> edgeToFace; // directed edge a -> b to the face that has it
  auto EdgeKey = [](plUInt32 a, plUInt32 b)
  { return (static_cast<plUInt64>(a) << 32) | b; };

  auto AddFace = [&](plUInt32 a, plUInt32 b, plUInt32 c)
  {
    Face& f = faces.ExpandAndGetRef();
    f.v[0] = a;
    f.v[1] = b;
    f.v[2] = c;
    BakeVec3d n = (p[b] - p[a]).Cross(p[c] - p[a]);
    n = n * (1.0 / plMath::Max(n.Length(), 1e-300));
    f.n = n;
    f.d = n.Dot(p[a]);
    const plUInt32 uiFace = faces.GetCount() - 1;
    edgeToFace[EdgeKey(a, b)] = uiFace;
    edgeToFace[EdgeKey(b, c)] = uiFace;
    edgeToFace[EdgeKey(c, a)] = uiFace;
  };

  // initial tetrahedron: a point, the farthest from it, the farthest from that line, the farthest from that plane
  const plUInt32 i0 = 0;
  plUInt32 i1 = 0, i2 = 0, i3 = 0;
  double fBest = -1.0;
  for (plUInt32 i = 0; i < uiCount; ++i)
  {
    const double f = (p[i] - p[i0]).Length();
    if (f > fBest)
    {
      fBest = f;
      i1 = i;
    }
  }

  fBest = -1.0;
  const BakeVec3d line = p[i1] - p[i0];
  for (plUInt32 i = 0; i < uiCount; ++i)
  {
    const double f = line.Cross(p[i] - p[i0]).Length();
    if (f > fBest)
    {
      fBest = f;
      i2 = i;
    }
  }

  fBest = -1.0;
  const BakeVec3d planeNormal = line.Cross(p[i2] - p[i0]);
  for (plUInt32 i = 0; i < uiCount; ++i)
  {
    const double f = std::abs(planeNormal.Dot(p[i] - p[i0]));
    if (f > fBest)
    {
      fBest = f;
      i3 = i;
    }
  }

  if (fBest < 1e-9 || i1 == i0 || i2 == i0 || i2 == i1)
    return PL_FAILURE;

  // the tetrahedron's faces, each wound so that the fourth corner is behind it
  {
    const plUInt32 tet[4] = {i0, i1, i2, i3};
    const plUInt32 tetFaces[4][3] = {{0, 1, 2}, {0, 3, 1}, {0, 2, 3}, {1, 3, 2}};
    const plUInt32 opposite[4] = {3, 2, 1, 0};

    for (plUInt32 f = 0; f < 4; ++f)
    {
      plUInt32 a = tet[tetFaces[f][0]], b = tet[tetFaces[f][1]], c = tet[tetFaces[f][2]];
      const BakeVec3d n = (p[b] - p[a]).Cross(p[c] - p[a]);
      if (n.Dot(p[tet[opposite[f]]] - p[a]) > 0.0)
        plMath::Swap(b, c);
      AddFace(a, b, c);
    }
  }

  plDynamicArray<plUInt32> visible;
  plDynamicArray<plUInt32> horizon; // pairs a, b
  plUInt32 uiStamp = 0;

  for (plUInt32 i = 0; i < uiCount; ++i)
  {
    if (i == i0 || i == i1 || i == i2 || i == i3)
      continue;

    ++uiStamp;
    visible.Clear();

    for (plUInt32 f = 0; f < faces.GetCount(); ++f)
    {
      Face& face = faces[f];
      if (face.bAlive && face.n.Dot(p[i]) - face.d > 1e-12)
      {
        face.uiVisibleStamp = uiStamp;
        visible.PushBack(f);
      }
    }

    // a point that is not outside lies inside the hull within the jitter: a near duplicate of another direction. It
    // gets no faces; Lookup() blends its neighbours there instead.
    if (visible.IsEmpty())
      continue;

    horizon.Clear();
    for (plUInt32 f : visible)
    {
      const Face& face = faces[f];
      for (plUInt32 e = 0; e < 3; ++e)
      {
        const plUInt32 a = face.v[e];
        const plUInt32 b = face.v[(e + 1) % 3];
        const plUInt32* pTwin = edgeToFace.GetValue(EdgeKey(b, a));
        if (pTwin == nullptr || faces[*pTwin].uiVisibleStamp != uiStamp)
        {
          horizon.PushBack(a);
          horizon.PushBack(b);
        }
      }
    }

    for (plUInt32 f : visible)
    {
      Face& face = faces[f];
      face.bAlive = false;
      for (plUInt32 e = 0; e < 3; ++e)
        edgeToFace.Remove(EdgeKey(face.v[e], face.v[(e + 1) % 3]));
    }

    for (plUInt32 h = 0; h < horizon.GetCount(); h += 2)
      AddFace(horizon[h], horizon[h + 1], i);
  }

  for (const Face& face : faces)
  {
    if (!face.bAlive)
      continue;

    plUInt32 a = face.v[0], b = face.v[1], c = face.v[2];

    // outwards on the original (unmoved) directions
    const plVec3 pa = points[a].GetNormalized(), pb = points[b].GetNormalized(), pc = points[c].GetNormalized();
    if ((pb - pa).CrossRH(pc - pa).Dot(pa + pb + pc) < 0.0f)
      plMath::Swap(b, c);

    out_faces.PushBack(static_cast<plUInt16>(a));
    out_faces.PushBack(static_cast<plUInt16>(b));
    out_faces.PushBack(static_cast<plUInt16>(c));
  }

  return PL_SUCCESS;
}

void plAudioHrtfBaker::MakeEvenDirections(plUInt32 uiSubdivisions, plDynamicArray<plVec3>& out_directions)
{
  plDynamicArray<BakeVec3d> vertices;
  BakeGeodesicSphere(uiSubdivisions, vertices);

  out_directions.SetCount(vertices.GetCount());
  for (plUInt32 i = 0; i < vertices.GetCount(); ++i)
    out_directions[i].Set(static_cast<float>(vertices[i].x), static_cast<float>(vertices[i].y), static_cast<float>(vertices[i].z));
}

plStatus plAudioHrtfBaker::Bake(const plAudioHrtfMeasurements& measurements, const plAudioHrtfBakeSettings& settings, plAudioHrtfSet& out_set)
{
  const plUInt32 uiCount = measurements.m_Directions.GetCount();
  const plUInt32 uiLength = measurements.m_uiIrLength;
  const plUInt32 uiTaps = settings.m_uiTaps;

  if (measurements.m_uiSampleRate < 8000 || measurements.m_uiSampleRate > 384000)
    return plStatus(plFmt("Unsupported sample rate {} Hz.", measurements.m_uiSampleRate));

  if (uiLength == 0 || measurements.m_Irs.GetCount() != static_cast<plUInt64>(uiCount) * 2 * uiLength)
    return plStatus("The responses do not match the directions: expected a left and a right response per direction.");

  if (uiCount < 4)
    return plStatus(plFmt("{} measured directions; at least 4 are needed.", uiCount));

  if (uiTaps < 16 || uiTaps > plAudioHrtfSet::MaxIrLength)
    return plStatus(plFmt("{} taps; the set takes 16 to {}.", uiTaps, plAudioHrtfSet::MaxIrLength));

  if (settings.m_uiSubdivisions > 5)
    return plStatus("At most 5 subdivisions (10242 directions).");

  plDynamicArray<plVec3> measured;
  measured.SetCount(uiCount);
  for (plUInt32 i = 0; i < uiCount; ++i)
  {
    if (measurements.m_Directions[i].IsZero(1e-6f))
      return plStatus(plFmt("Measurement {} has no direction.", i));

    measured[i] = measurements.m_Directions[i].GetNormalized();
  }

  // the measured direction closest to each geodesic vertex, once each, in measurement order
  plDynamicArray<BakeVec3d> vertices;
  BakeGeodesicSphere(settings.m_uiSubdivisions, vertices);

  plDynamicArray<bool> keep;
  keep.SetCount(uiCount, false);
  for (const BakeVec3d& v : vertices)
  {
    plUInt32 uiBest = 0;
    double fBest = -2.0;
    for (plUInt32 i = 0; i < uiCount; ++i)
    {
      const double f = v.x * measured[i].x + v.y * measured[i].y + v.z * measured[i].z;
      if (f > fBest)
      {
        fBest = f;
        uiBest = i;
      }
    }
    keep[uiBest] = true;
  }

  plDynamicArray<plUInt32> chosen;
  for (plUInt32 i = 0; i < uiCount; ++i)
  {
    if (keep[i])
      chosen.PushBack(i);
  }

  if (chosen.GetCount() < 4)
    return plStatus("The measurements cover too few distinct directions.");

  const plUInt32 uiChosen = chosen.GetCount();

  plDynamicArray<plVec3> directions;
  plDynamicArray<float> irs;
  plDynamicArray<float> delaysLeft, delaysRight;
  directions.SetCount(uiChosen);
  irs.SetCount(uiChosen * 2 * uiTaps);
  delaysLeft.SetCount(uiChosen);
  delaysRight.SetCount(uiChosen);

  for (plUInt32 k = 0; k < uiChosen; ++k)
  {
    const plUInt32 i = chosen[k];
    directions[k] = measured[i];

    const float* pLeft = measurements.m_Irs.GetData() + (2 * i) * uiLength;
    const float* pRight = measurements.m_Irs.GetData() + (2 * i + 1) * uiLength;
    float* pMinLeft = irs.GetData() + (2 * k) * uiTaps;
    float* pMinRight = irs.GetData() + (2 * k + 1) * uiTaps;

    MakeMinimumPhase(pLeft, uiLength, uiTaps, pMinLeft);
    MakeMinimumPhase(pRight, uiLength, uiTaps, pMinRight);

    // The rendered pair must arrive with the measured interaural delay. The far ear's minimum-phase response is itself
    // a little slower at low frequencies than the near ear's, so the stored delay is what is left after that; the ear
    // that hears first starts at 0.
    const double fMeasured = MeasureInterauralDelay(pLeft, pRight, uiLength, measurements.m_uiSampleRate);
    const double fOwn = MeasureInterauralDelay(pMinLeft, pMinRight, uiTaps, measurements.m_uiSampleRate);
    const double fItd = fMeasured - fOwn;

    delaysLeft[k] = static_cast<float>(plMath::Max(0.0, -fItd));
    delaysRight[k] = static_cast<float>(plMath::Max(0.0, fItd));
  }

  plDynamicArray<plUInt16> faces;
  if (Triangulate(directions, faces).Failed())
    return plStatus("The measured directions could not be triangulated (do they cover the sphere?).");

  if (out_set.Create(measurements.m_sName, measurements.m_sSource, measurements.m_uiSampleRate, uiTaps, directions, delaysLeft, delaysRight, faces, irs).Failed())
    return plStatus("The baked set is not valid.");

  return plStatus(PL_SUCCESS);
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Spatial_AudioHrtfBaker);
