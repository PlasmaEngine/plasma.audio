#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicDecoderDesign.h>

#include <MiniAudio/miniaudio.h>

#include <cmath>

namespace
{
  constexpr double s_fPi = 3.14159265358979323846;

  /// Virtual speakers of the AllRAD decode: dense enough that order 3 is sampled with a wide margin.
  constexpr plUInt32 s_uiVirtualSpeakers = 1024;

  /// Points the decoder and the panning energies are averaged over; deliberately not the virtual speaker grid.
  constexpr plUInt32 s_uiEnergyPoints = 2000;

  plVec3 FromAngles(double fAzimuthDegrees, double fElevationDegrees)
  {
    const double fAz = fAzimuthDegrees * s_fPi / 180.0;
    const double fEl = fElevationDegrees * s_fPi / 180.0;
    return plVec3(static_cast<float>(std::cos(fEl) * std::cos(fAz)), static_cast<float>(std::cos(fEl) * std::sin(fAz)), static_cast<float>(std::sin(fEl)));
  }

  double ElevationDegrees(const plVec3& v) { return std::asin(plMath::Clamp(static_cast<double>(v.z), -1.0, 1.0)) * 180.0 / s_fPi; }

  double AzimuthDegrees(const plVec3& v) { return std::atan2(static_cast<double>(v.y), static_cast<double>(v.x)) * 180.0 / s_fPi; }

  double Det(const plVec3& a, const plVec3& b, const plVec3& c)
  {
    // a . (b x c) in double, so nearly flat triangles are judged reliably
    const double bx = b.x, by = b.y, bz = b.z;
    const double cx = c.x, cy = c.y, cz = c.z;
    return a.x * (by * cz - bz * cy) + a.y * (bz * cx - bx * cz) + a.z * (bx * cy - by * cx);
  }
} // namespace

plUInt32 plAudioAmbisonicSpeakerLayout::GetNumSpatial() const
{
  plUInt32 uiCount = 0;
  for (bool bSpatial : m_IsSpatial)
  {
    uiCount += bSpatial ? 1 : 0;
  }
  return uiCount;
}

void plAudioAmbisonicDecoderDesign::MakeLayout(const plUInt8* pChannelMap, plUInt32 uiChannels, plAudioAmbisonicSpeakerLayout& out_layout)
{
  out_layout.m_Channels.Clear();
  out_layout.m_Directions.Clear();
  out_layout.m_IsSpatial.Clear();

  bool bHasBack = false;
  bool bHasSide = false;
  bool bHasOtherFront = false;
  for (plUInt32 i = 0; i < uiChannels; ++i)
  {
    switch (pChannelMap[i])
    {
      case MA_CHANNEL_BACK_LEFT:
      case MA_CHANNEL_BACK_RIGHT:
      case MA_CHANNEL_BACK_CENTER:
        bHasBack = true;
        break;
      case MA_CHANNEL_SIDE_LEFT:
      case MA_CHANNEL_SIDE_RIGHT:
        bHasSide = true;
        break;
      case MA_CHANNEL_FRONT_CENTER:
      case MA_CHANNEL_FRONT_LEFT_CENTER:
      case MA_CHANNEL_FRONT_RIGHT_CENTER:
        bHasOtherFront = true;
        break;
      default:
        break;
    }
  }

  // four corners and nothing else: the square of a quad setup
  const bool bQuad = bHasBack && !bHasSide && !bHasOtherFront;
  const double fFront = bQuad ? 45.0 : 30.0;
  const double fBack = bQuad ? 135.0 : (bHasSide ? 150.0 : 110.0);
  const double fSide = bHasBack ? 90.0 : 110.0;

  for (plUInt32 i = 0; i < uiChannels; ++i)
  {
    const plUInt8 uiChannel = pChannelMap[i];
    plVec3 vDirection = plVec3::MakeZero();
    bool bSpatial = true;

    switch (uiChannel)
    {
      case MA_CHANNEL_FRONT_LEFT: vDirection = FromAngles(fFront, 0.0); break;
      case MA_CHANNEL_FRONT_RIGHT: vDirection = FromAngles(-fFront, 0.0); break;
      case MA_CHANNEL_FRONT_CENTER: vDirection = FromAngles(0.0, 0.0); break;
      case MA_CHANNEL_FRONT_LEFT_CENTER: vDirection = FromAngles(15.0, 0.0); break;
      case MA_CHANNEL_FRONT_RIGHT_CENTER: vDirection = FromAngles(-15.0, 0.0); break;
      case MA_CHANNEL_BACK_LEFT: vDirection = FromAngles(fBack, 0.0); break;
      case MA_CHANNEL_BACK_RIGHT: vDirection = FromAngles(-fBack, 0.0); break;
      case MA_CHANNEL_BACK_CENTER: vDirection = FromAngles(180.0, 0.0); break;
      case MA_CHANNEL_SIDE_LEFT: vDirection = FromAngles(fSide, 0.0); break;
      case MA_CHANNEL_SIDE_RIGHT: vDirection = FromAngles(-fSide, 0.0); break;
      case MA_CHANNEL_TOP_CENTER: vDirection = FromAngles(0.0, 90.0); break;
      case MA_CHANNEL_TOP_FRONT_LEFT: vDirection = FromAngles(30.0, 45.0); break;
      case MA_CHANNEL_TOP_FRONT_CENTER: vDirection = FromAngles(0.0, 45.0); break;
      case MA_CHANNEL_TOP_FRONT_RIGHT: vDirection = FromAngles(-30.0, 45.0); break;
      case MA_CHANNEL_TOP_BACK_LEFT: vDirection = FromAngles(150.0, 45.0); break;
      case MA_CHANNEL_TOP_BACK_CENTER: vDirection = FromAngles(180.0, 45.0); break;
      case MA_CHANNEL_TOP_BACK_RIGHT: vDirection = FromAngles(-150.0, 45.0); break;
      default: bSpatial = false; break;
    }

    out_layout.m_Channels.PushBack(uiChannel);
    out_layout.m_Directions.PushBack(vDirection);
    out_layout.m_IsSpatial.PushBack(bSpatial);
  }
}

plVec3 plAudioAmbisonicDecoderDesign::GetPanningDirection(plUInt8 uiChannel)
{
  // miniaudio's g_maChannelDirections (static in miniaudio.h): +x right, +y up, -z forward
  static const float s_Directions[][3] = {
    {0.0f, 0.0f, -1.0f},          // NONE
    {0.0f, 0.0f, -1.0f},          // MONO
    {-0.7071f, 0.0f, -0.7071f},   // FRONT_LEFT
    {+0.7071f, 0.0f, -0.7071f},   // FRONT_RIGHT
    {0.0f, 0.0f, -1.0f},          // FRONT_CENTER
    {0.0f, 0.0f, -1.0f},          // LFE
    {-0.7071f, 0.0f, +0.7071f},   // BACK_LEFT
    {+0.7071f, 0.0f, +0.7071f},   // BACK_RIGHT
    {-0.3162f, 0.0f, -0.9487f},   // FRONT_LEFT_CENTER
    {+0.3162f, 0.0f, -0.9487f},   // FRONT_RIGHT_CENTER
    {0.0f, 0.0f, +1.0f},          // BACK_CENTER
    {-1.0f, 0.0f, 0.0f},          // SIDE_LEFT
    {+1.0f, 0.0f, 0.0f},          // SIDE_RIGHT
    {0.0f, +1.0f, 0.0f},          // TOP_CENTER
    {-0.5774f, +0.5774f, -0.5774f}, // TOP_FRONT_LEFT
    {0.0f, +0.7071f, -0.7071f},   // TOP_FRONT_CENTER
    {+0.5774f, +0.5774f, -0.5774f}, // TOP_FRONT_RIGHT
    {-0.5774f, +0.5774f, +0.5774f}, // TOP_BACK_LEFT
    {0.0f, +0.7071f, +0.7071f},   // TOP_BACK_CENTER
    {+0.5774f, +0.5774f, +0.5774f}, // TOP_BACK_RIGHT
  };

  const float* pMa = uiChannel < PL_ARRAY_SIZE(s_Directions) ? s_Directions[uiChannel] : s_Directions[0];
  return plVec3(-pMa[2], -pMa[0], pMa[1]);
}

bool plAudioAmbisonicDecoderDesign::IsPanned(plUInt8 uiChannel)
{
  return uiChannel != MA_CHANNEL_NONE && uiChannel != MA_CHANNEL_MONO && uiChannel != MA_CHANNEL_LFE && uiChannel <= MA_CHANNEL_TOP_BACK_RIGHT;
}

double plAudioAmbisonicDecoderDesign::ComputePanningEnergy(const plUInt8* pChannelMap, plUInt32 uiChannels, float fMinGain)
{
  plDynamicArray<plAudioSpherePoint> points;
  plAudioAmbisonics::MakeFibonacciSphere(s_uiEnergyPoints, points);

  double fSum = 0.0;
  for (const plAudioSpherePoint& point : points)
  {
    for (plUInt32 i = 0; i < uiChannels; ++i)
    {
      if (!IsPanned(pChannelMap[i]))
        continue;

      const plVec3 vChannel = GetPanningDirection(pChannelMap[i]);
      const double fDot = point.x * vChannel.x + point.y * vChannel.y + point.z * vChannel.z;
      const double fGain = plMath::Max((fDot + 1.0) * 0.5, static_cast<double>(fMinGain));
      fSum += fGain * fGain;
    }
  }

  return fSum / static_cast<double>(points.GetCount());
}

void plAudioAmbisonicDecoderDesign::ComputeConvexHull(const plArrayPtr<const plVec3>& points, plDynamicArray<plUInt32>& out_triangles)
{
  out_triangles.Clear();
  const plUInt32 uiCount = points.GetCount();
  constexpr double fEpsilon = 1e-5;

  for (plUInt32 i = 0; i < uiCount; ++i)
  {
    for (plUInt32 j = i + 1; j < uiCount; ++j)
    {
      for (plUInt32 k = j + 1; k < uiCount; ++k)
      {
        const plVec3 vNormal = (points[j] - points[i]).CrossRH(points[k] - points[i]);
        if (vNormal.GetLengthSquared() < 1e-10f)
          continue;

        bool bAbove = false;
        bool bBelow = false;
        for (plUInt32 m = 0; m < uiCount && !(bAbove && bBelow); ++m)
        {
          if (m == i || m == j || m == k)
            continue;

          const double fSide = vNormal.Dot(points[m] - points[i]);
          bAbove = bAbove || fSide > fEpsilon;
          bBelow = bBelow || fSide < -fEpsilon;
        }

        if (!(bAbove && bBelow))
        {
          out_triangles.PushBack(i);
          out_triangles.PushBack(j);
          out_triangles.PushBack(k);
        }
      }
    }
  }
}

bool plAudioAmbisonicDecoderDesign::ComputeVbapGains(const plArrayPtr<const plVec3>& points, const plArrayPtr<const plUInt32>& triangles, const plVec3& vDirection, float* out_pGains)
{
  for (plUInt32 i = 0; i < points.GetCount(); ++i)
  {
    out_pGains[i] = 0.0f;
  }

  for (plUInt32 t = 0; t + 2 < triangles.GetCount(); t += 3)
  {
    const plVec3& a = points[triangles[t + 0]];
    const plVec3& b = points[triangles[t + 1]];
    const plVec3& c = points[triangles[t + 2]];

    const double fDet = Det(a, b, c);
    if (plMath::Abs(fDet) < 1e-9)
      continue;

    const double ga = Det(vDirection, b, c) / fDet;
    const double gb = Det(a, vDirection, c) / fDet;
    const double gc = Det(a, b, vDirection) / fDet;

    constexpr double fTolerance = -1e-5;
    if (ga < fTolerance || gb < fTolerance || gc < fTolerance)
      continue;

    const double fa = plMath::Max(ga, 0.0);
    const double fb = plMath::Max(gb, 0.0);
    const double fc = plMath::Max(gc, 0.0);
    const double fLength = std::sqrt(fa * fa + fb * fb + fc * fc);
    if (fLength <= 0.0)
      continue;

    out_pGains[triangles[t + 0]] = static_cast<float>(fa / fLength);
    out_pGains[triangles[t + 1]] = static_cast<float>(fb / fLength);
    out_pGains[triangles[t + 2]] = static_cast<float>(fc / fLength);
    return true;
  }

  return false;
}

double plAudioAmbisonicDecoderDesign::ComputeDecoderEnergy(const plAudioAmbisonicDecoderMatrix& decoder)
{
  plDynamicArray<plAudioSpherePoint> points;
  plAudioAmbisonics::MakeFibonacciSphere(s_uiEnergyPoints, points);

  const plUInt32 uiChannels = decoder.GetNumChannels();
  double y[plAudioAmbisonics::MaxChannels];
  double fSum = 0.0;

  for (const plAudioSpherePoint& point : points)
  {
    plAudioAmbisonics::EncodeSn3d(decoder.m_uiOrder, point.x, point.y, point.z, y);
    for (plUInt32 k = 0; k < decoder.m_uiNumSpeakers; ++k)
    {
      double fOut = 0.0;
      for (plUInt32 n = 0; n < uiChannels; ++n)
      {
        fOut += decoder.m_Matrix[k * uiChannels + n] * y[n];
      }
      fSum += fOut * fOut;
    }
  }

  return fSum / static_cast<double>(points.GetCount());
}

plResult plAudioAmbisonicDecoderDesign::DesignAllRad(plUInt32 uiOrder, const plAudioAmbisonicSpeakerLayout& layout, plAudioAmbisonicWeighting::Enum eWeighting, double fTargetEnergy, plAudioAmbisonicDecoderMatrix& out_decoder)
{
  uiOrder = plMath::Min(uiOrder, plAudioAmbisonics::MaxOrder);
  const plUInt32 uiChannels = plAudioAmbisonics::GetNumChannels(uiOrder);
  const plUInt32 uiSpeakers = layout.GetCount();

  out_decoder.m_uiOrder = uiOrder;
  out_decoder.m_uiNumSpeakers = uiSpeakers;
  out_decoder.m_Matrix.Clear();
  out_decoder.m_Matrix.SetCount(uiSpeakers * uiChannels);

  plHybridArray<plUInt32, 16> spatial;
  for (plUInt32 k = 0; k < uiSpeakers; ++k)
  {
    if (layout.m_IsSpatial[k])
    {
      spatial.PushBack(k);
    }
  }

  // nothing to pan between: the omnidirectional part only, at the gain a panned mono voice has there
  if (spatial.GetCount() <= 1)
  {
    plUInt32 uiTarget = spatial.IsEmpty() ? plInvalidIndex : spatial[0];
    for (plUInt32 k = 0; k < uiSpeakers && uiTarget == plInvalidIndex; ++k)
    {
      if (layout.m_Channels[k] == MA_CHANNEL_MONO)
      {
        uiTarget = k;
      }
    }

    if (uiTarget == plInvalidIndex)
      return PL_FAILURE;

    out_decoder.m_Matrix[uiTarget * uiChannels] = fTargetEnergy > 0.0 ? static_cast<float>(std::sqrt(fTargetEnergy)) : 1.0f;
    return PL_SUCCESS;
  }

  // the real speakers first, then imaginary ones where the layout leaves a hole
  plHybridArray<plVec3, 24> points;
  double fMinElevation = 90.0;
  double fMaxElevation = -90.0;
  plHybridArray<double, 16> azimuths;
  for (plUInt32 k : spatial)
  {
    const plVec3& vDirection = layout.m_Directions[k];
    points.PushBack(vDirection);

    const double fElevation = ElevationDegrees(vDirection);
    fMinElevation = plMath::Min(fMinElevation, fElevation);
    fMaxElevation = plMath::Max(fMaxElevation, fElevation);
    if (plMath::Abs(fElevation) < 60.0)
    {
      azimuths.PushBack(AzimuthDegrees(vDirection));
    }
  }

  const plUInt32 uiReal = points.GetCount();

  if (fMaxElevation < 60.0)
  {
    points.PushBack(plVec3(0, 0, 1));
  }
  if (fMinElevation > -30.0)
  {
    points.PushBack(plVec3(0, 0, -1));
  }

  // fill horizontal gaps wider than 160 degrees, the widest a VBAP pair can still image across
  for (plUInt32 uiPass = 0; uiPass < 4 && !azimuths.IsEmpty(); ++uiPass)
  {
    azimuths.Sort();
    double fWidest = 0.0;
    double fMiddle = 0.0;
    for (plUInt32 i = 0; i < azimuths.GetCount(); ++i)
    {
      const double fFrom = azimuths[i];
      const double fTo = i + 1 < azimuths.GetCount() ? azimuths[i + 1] : azimuths[0] + 360.0;
      if (fTo - fFrom > fWidest)
      {
        fWidest = fTo - fFrom;
        fMiddle = 0.5 * (fFrom + fTo);
      }
    }

    if (fWidest <= 160.0)
      break;

    points.PushBack(FromAngles(fMiddle, 0.0));
    azimuths.PushBack(fMiddle > 180.0 ? fMiddle - 360.0 : fMiddle);
  }

  plDynamicArray<plUInt32> triangles;
  ComputeConvexHull(points.GetArrayPtr(), triangles);
  if (triangles.IsEmpty())
    return PL_FAILURE;

  // the real neighbours of each imaginary speaker, which share its signal equally in energy
  const plUInt32 uiPoints = points.GetCount();
  plDynamicArray<plHybridArray<plUInt32, 8>> neighbours;
  neighbours.SetCount(uiPoints);
  for (plUInt32 t = 0; t < triangles.GetCount(); t += 3)
  {
    for (plUInt32 a = 0; a < 3; ++a)
    {
      const plUInt32 uiImaginary = triangles[t + a];
      if (uiImaginary < uiReal)
        continue;

      for (plUInt32 b = 0; b < 3; ++b)
      {
        const plUInt32 uiOther = triangles[t + b];
        if (uiOther < uiReal && !neighbours[uiImaginary].Contains(uiOther))
        {
          neighbours[uiImaginary].PushBack(uiOther);
        }
      }
    }
  }

  float orderWeights[plAudioAmbisonics::MaxOrder + 1];
  plAudioAmbisonics::GetOrderWeights(eWeighting, uiOrder, orderWeights);

  plDynamicArray<plAudioSpherePoint> virtualSpeakers;
  plAudioAmbisonics::MakeFibonacciSphere(s_uiVirtualSpeakers, virtualSpeakers);

  plDynamicArray<double> matrix;
  matrix.SetCount(uiReal * uiChannels);

  plHybridArray<float, 24> pointGains;
  pointGains.SetCount(uiPoints);
  plHybridArray<double, 16> realGains;
  realGains.SetCount(uiReal);
  double y[plAudioAmbisonics::MaxChannels];

  for (const plAudioSpherePoint& virtualSpeaker : virtualSpeakers)
  {
    const plVec3 vDirection(static_cast<float>(virtualSpeaker.x), static_cast<float>(virtualSpeaker.y), static_cast<float>(virtualSpeaker.z));
    if (!ComputeVbapGains(points.GetArrayPtr(), triangles.GetArrayPtr(), vDirection, pointGains.GetData()))
      continue;

    for (plUInt32 r = 0; r < uiReal; ++r)
    {
      realGains[r] = pointGains[r];
    }
    for (plUInt32 p = uiReal; p < uiPoints; ++p)
    {
      const plUInt32 uiNeighbours = neighbours[p].GetCount();
      if (pointGains[p] == 0.0f || uiNeighbours == 0)
        continue;

      const double fShare = pointGains[p] / std::sqrt(static_cast<double>(uiNeighbours));
      for (plUInt32 r : neighbours[p])
      {
        realGains[r] += fShare;
      }
    }

    // the sampling decoder's feed for this virtual speaker, panned onto the real ones
    plAudioAmbisonics::EncodeSn3d(uiOrder, virtualSpeaker.x, virtualSpeaker.y, virtualSpeaker.z, y);
    for (plUInt32 n = 0; n < uiChannels; ++n)
    {
      const plUInt32 l = plAudioAmbisonics::GetOrderOfChannel(n);
      y[n] *= orderWeights[l] * (2.0 * l + 1.0) / static_cast<double>(s_uiVirtualSpeakers);
    }

    for (plUInt32 r = 0; r < uiReal; ++r)
    {
      if (realGains[r] == 0.0)
        continue;

      for (plUInt32 n = 0; n < uiChannels; ++n)
      {
        matrix[r * uiChannels + n] += realGains[r] * y[n];
      }
    }
  }

  // Neither the virtual speakers nor the hull's split of square faces are their own mirror images, so a layout whose
  // speakers mirror left to right gets the average of the decoder and its mirror image. That is exactly symmetric; the
  // channels odd in y (m < 0) change sign in the mirror.
  plHybridArray<plUInt32, 16> mirrors;
  for (plUInt32 r = 0; r < uiReal && mirrors.GetCount() == r; ++r)
  {
    const plVec3 vMirror(points[r].x, -points[r].y, points[r].z);
    for (plUInt32 j = 0; j < uiReal; ++j)
    {
      if ((points[j] - vMirror).GetLengthSquared() < 1e-8f)
      {
        mirrors.PushBack(j);
        break;
      }
    }
  }

  if (mirrors.GetCount() == uiReal)
  {
    plDynamicArray<double> symmetric;
    symmetric.SetCount(matrix.GetCount());
    for (plUInt32 r = 0; r < uiReal; ++r)
    {
      for (plUInt32 n = 0; n < uiChannels; ++n)
      {
        const plUInt32 l = plAudioAmbisonics::GetOrderOfChannel(n);
        const bool bOddInY = n < l * l + l;
        const double fMirrored = matrix[mirrors[r] * uiChannels + n];
        symmetric[r * uiChannels + n] = 0.5 * (matrix[r * uiChannels + n] + (bOddInY ? -fMirrored : fMirrored));
      }
    }
    matrix = std::move(symmetric);
  }

  for (plUInt32 r = 0; r < uiReal; ++r)
  {
    const plUInt32 k = spatial[r];
    for (plUInt32 n = 0; n < uiChannels; ++n)
    {
      out_decoder.m_Matrix[k * uiChannels + n] = static_cast<float>(matrix[r * uiChannels + n]);
    }
  }

  const double fEnergy = ComputeDecoderEnergy(out_decoder);
  if (fEnergy <= 0.0)
    return PL_FAILURE;

  const float fScale = static_cast<float>(std::sqrt((fTargetEnergy > 0.0 ? fTargetEnergy : 1.0) / fEnergy));
  for (float& fValue : out_decoder.m_Matrix)
  {
    fValue *= fScale;
  }

  return PL_SUCCESS;
}
