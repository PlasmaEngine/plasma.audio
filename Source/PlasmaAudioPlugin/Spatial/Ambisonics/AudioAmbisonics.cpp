#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonics.h>

#include <cmath>

// clang-format off
PL_BEGIN_STATIC_REFLECTED_ENUM(plAudioAmbisonicFormat, 1)
  PL_ENUM_CONSTANTS(plAudioAmbisonicFormat::AmbiX, plAudioAmbisonicFormat::FuMa, plAudioAmbisonicFormat::N3D)
PL_END_STATIC_REFLECTED_ENUM;
// clang-format on

namespace
{
  constexpr double s_fPi = 3.14159265358979323846;

  double Factorial(plUInt32 n)
  {
    double f = 1.0;
    for (plUInt32 i = 2; i <= n; ++i)
    {
      f *= static_cast<double>(i);
    }
    return f;
  }

  /// Legendre polynomial P_l(x).
  double Legendre(plUInt32 l, double x)
  {
    double p0 = 1.0;
    if (l == 0)
      return p0;

    double p1 = x;
    for (plUInt32 k = 2; k <= l; ++k)
    {
      const double p2 = ((2.0 * k - 1.0) * x * p1 - (k - 1.0) * p0) / static_cast<double>(k);
      p0 = p1;
      p1 = p2;
    }
    return p1;
  }

  template <typename T>
  void EncodeSn3dT(plUInt32 uiOrder, T x, T y, T z, T* out)
  {
    out[0] = T(1);
    if (uiOrder < 1)
      return;

    out[1] = y;
    out[2] = z;
    out[3] = x;
    if (uiOrder < 2)
      return;

    const T fSqrt3 = T(1.7320508075688772);
    const T xx = x * x;
    const T yy = y * y;
    const T zz = z * z;
    out[4] = fSqrt3 * x * y;
    out[5] = fSqrt3 * y * z;
    out[6] = T(0.5) * (T(3) * zz - T(1));
    out[7] = fSqrt3 * x * z;
    out[8] = T(0.5) * fSqrt3 * (xx - yy);
    if (uiOrder < 3)
      return;

    const T fSqrt5Over8 = T(0.79056941504209483);  // sqrt(5/8)
    const T fSqrt15 = T(3.872983346207417);         // sqrt(15)
    const T fSqrt3Over8 = T(0.61237243569579452);  // sqrt(3/8)
    out[9] = fSqrt5Over8 * y * (T(3) * xx - yy);
    out[10] = fSqrt15 * x * y * z;
    out[11] = fSqrt3Over8 * y * (T(5) * zz - T(1));
    out[12] = T(0.5) * z * (T(5) * zz - T(3));
    out[13] = fSqrt3Over8 * x * (T(5) * zz - T(1));
    out[14] = T(0.5) * fSqrt15 * z * (xx - yy);
    out[15] = fSqrt5Over8 * x * (xx - T(3) * yy);
  }
} // namespace

plUInt32 plAudioAmbisonics::GetOrderOfChannel(plUInt32 uiAcn)
{
  plUInt32 l = 0;
  while ((l + 1) * (l + 1) <= uiAcn)
  {
    ++l;
  }
  return l;
}

plInt32 plAudioAmbisonics::GetOrderForChannelCount(plUInt32 uiChannels)
{
  for (plUInt32 l = 0; l <= MaxOrder; ++l)
  {
    if (GetNumChannels(l) == uiChannels)
      return static_cast<plInt32>(l);
  }
  return -1;
}

void plAudioAmbisonics::EncodeSn3d(plUInt32 uiOrder, const plVec3& vDirection, float* out_pCoefficients)
{
  EncodeSn3dT<float>(plMath::Min(uiOrder, MaxOrder), vDirection.x, vDirection.y, vDirection.z, out_pCoefficients);
}

void plAudioAmbisonics::EncodeSn3d(plUInt32 uiOrder, double x, double y, double z, double* out_pCoefficients)
{
  EncodeSn3dT<double>(plMath::Min(uiOrder, MaxOrder), x, y, z, out_pCoefficients);
}

void plAudioAmbisonics::EvaluateSn3dReference(plUInt32 uiOrder, double fAzimuth, double fElevation, double* out_pCoefficients)
{
  const double x = std::sin(fElevation);
  const double c = std::cos(fElevation);

  for (plUInt32 l = 0; l <= uiOrder; ++l)
  {
    for (plUInt32 m = 0; m <= l; ++m)
    {
      // P_l^m(x) without the Condon-Shortley phase: P_m^m = (2m-1)!! c^m, then the upward recursion in l
      double pmm = 1.0;
      for (plUInt32 k = 1; k <= m; ++k)
      {
        pmm *= (2.0 * k - 1.0) * c;
      }

      double plm = pmm;
      if (l > m)
      {
        double pPrev = pmm;
        double pCur = x * (2.0 * m + 1.0) * pmm;
        for (plUInt32 ll = m + 2; ll <= l; ++ll)
        {
          const double pNext = ((2.0 * ll - 1.0) * x * pCur - (ll + m - 1.0) * pPrev) / static_cast<double>(ll - m);
          pPrev = pCur;
          pCur = pNext;
        }
        plm = pCur;
      }

      const double fNorm = std::sqrt((m == 0 ? 1.0 : 2.0) * Factorial(l - m) / Factorial(l + m));
      out_pCoefficients[l * l + l + m] = fNorm * plm * std::cos(m * fAzimuth);
      if (m > 0)
      {
        out_pCoefficients[l * l + l - m] = fNorm * plm * std::sin(m * fAzimuth);
      }
    }
  }
}

plResult plAudioAmbisonics::GetConversionToAmbiX(plAudioAmbisonicFormat::Enum eFormat, plUInt32 uiOrder, ChannelConversion* out_pConversion)
{
  if (uiOrder > MaxOrder)
    return PL_FAILURE;

  const plUInt32 uiChannels = GetNumChannels(uiOrder);

  switch (eFormat)
  {
    case plAudioAmbisonicFormat::AmbiX:
      for (plUInt32 n = 0; n < uiChannels; ++n)
      {
        out_pConversion[n] = {static_cast<plUInt8>(n), 1.0f};
      }
      return PL_SUCCESS;

    case plAudioAmbisonicFormat::N3D:
      for (plUInt32 n = 0; n < uiChannels; ++n)
      {
        const float fOrder = static_cast<float>(GetOrderOfChannel(n));
        out_pConversion[n] = {static_cast<plUInt8>(n), 1.0f / plMath::Sqrt(2.0f * fOrder + 1.0f)};
      }
      return PL_SUCCESS;

    case plAudioAmbisonicFormat::FuMa:
    {
      // FuMa scales W by 1/sqrt(2) and every other channel so its peak over the sphere is 1 (maxN). The scale is the
      // SN3D peak of the matching ACN channel.
      static const ChannelConversion s_FuMa[MaxChannels] = {
        {0, 1.41421356f},   // W
        {2, 1.0f},          // Y
        {3, 1.0f},          // Z
        {1, 1.0f},          // X
        {8, 0.866025404f},  // V: sqrt(3)/2
        {6, 0.866025404f},  // T
        {4, 1.0f},          // R
        {5, 0.866025404f},  // S
        {7, 0.866025404f},  // U
        {15, 0.790569415f}, // Q: sqrt(5/8)
        {13, 0.745355992f}, // O: sqrt(5)/3
        {11, 0.843274043f}, // M: sqrt(32/45)
        {9, 1.0f},          // K
        {10, 0.843274043f}, // L
        {12, 0.745355992f}, // N
        {14, 0.790569415f}, // P
      };

      for (plUInt32 n = 0; n < uiChannels; ++n)
      {
        out_pConversion[n] = s_FuMa[n];
      }
      return PL_SUCCESS;
    }
  }

  return PL_FAILURE;
}

plResult plAudioAmbisonics::ConvertToAmbiX(plAudioAmbisonicFormat::Enum eFormat, plUInt32 uiOrder, float* pInterleaved, plUInt64 uiFrames)
{
  ChannelConversion conversion[MaxChannels];
  PL_SUCCEED_OR_RETURN(GetConversionToAmbiX(eFormat, uiOrder, conversion));

  if (eFormat == plAudioAmbisonicFormat::AmbiX)
    return PL_SUCCESS;

  const plUInt32 uiChannels = GetNumChannels(uiOrder);
  float frame[MaxChannels];
  for (plUInt64 f = 0; f < uiFrames; ++f)
  {
    float* pFrame = pInterleaved + f * uiChannels;
    for (plUInt32 n = 0; n < uiChannels; ++n)
    {
      frame[n] = pFrame[conversion[n].m_uiSource] * conversion[n].m_fScale;
    }
    plMemoryUtils::Copy(pFrame, frame, uiChannels);
  }

  return PL_SUCCESS;
}

bool plAudioAmbisonics::GuessFormatFromFileName(plStringView sFileName, plUInt32 uiChannels, plAudioAmbisonicFormat::Enum& out_format)
{
  out_format = plAudioAmbisonicFormat::AmbiX;

  if (GetOrderForChannelCount(uiChannels) < 1)
    return false;

  plStringBuilder sName = sFileName;
  sName.ToLower();

  // a short tag counts only at the start of a word: not inside "foam", "whoa" or "sn3d"
  auto IsLetter = [](char c) { return c >= 'a' && c <= 'z'; };
  auto IsDigit = [](char c) { return c >= '0' && c <= '9'; };
  const char* szName = sName.GetData();
  const plUInt32 uiLength = sName.GetElementCount();
  auto HasTag = [&](const char* szTag, bool bDigitsMayFollow)
  {
    const plUInt32 uiTag = plStringUtils::GetStringElementCount(szTag);
    for (const char* szAt = sName.FindSubString(szTag); szAt != nullptr; szAt = sName.FindSubString(szTag, szAt + 1))
    {
      const plUInt32 uiStart = static_cast<plUInt32>(szAt - szName);
      const bool bStartsWord = uiStart == 0 || (!IsLetter(szName[uiStart - 1]) && !IsDigit(szName[uiStart - 1]));
      const char cNext = uiStart + uiTag < uiLength ? szName[uiStart + uiTag] : '\0';
      const bool bEndsWord = !IsLetter(cNext) && (bDigitsMayFollow || !IsDigit(cNext));
      if (bStartsWord && bEndsWord)
        return true;
    }
    return false;
  };

  // the long hints anywhere; "foa" and "hoa" as tags, which may carry the order ("hoa3")
  const char* szHints[] = {"ambix", "ambisonic", "fuma", "bformat", "b-format"};
  bool bHinted = HasTag("foa", true) || HasTag("hoa", true);
  for (const char* szHint : szHints)
  {
    bHinted = bHinted || sName.FindSubString(szHint) != nullptr;
  }

  if (!bHinted)
    return false;

  // "n3d" as a word of its own, not part of "sn3d" or "n3d2"
  const bool bN3d = HasTag("n3d", false);

  if (sName.FindSubString("fuma") != nullptr)
    out_format = plAudioAmbisonicFormat::FuMa;
  else if (bN3d)
    out_format = plAudioAmbisonicFormat::N3D;

  return true;
}

void plAudioAmbisonics::GetOrderWeights(plAudioAmbisonicWeighting::Enum eWeighting, plUInt32 uiOrder, float* out_pWeights)
{
  uiOrder = plMath::Min(uiOrder, MaxOrder);

  switch (eWeighting)
  {
    case plAudioAmbisonicWeighting::MaxRe:
    {
      // P_l(rE), with rE the largest root of P_(N+1)
      double nodes[MaxOrder + 1];
      double weights[MaxOrder + 1];
      GetGaussLegendre(uiOrder + 1, nodes, weights);

      double fRe = 0.0;
      for (plUInt32 i = 0; i <= uiOrder; ++i)
      {
        fRe = plMath::Max(fRe, nodes[i]);
      }

      for (plUInt32 l = 0; l <= uiOrder; ++l)
      {
        out_pWeights[l] = static_cast<float>(Legendre(l, fRe));
      }
      return;
    }

    case plAudioAmbisonicWeighting::InPhase:
      for (plUInt32 l = 0; l <= uiOrder; ++l)
      {
        out_pWeights[l] = static_cast<float>(Factorial(uiOrder) * Factorial(uiOrder + 1) / (Factorial(uiOrder + l + 1) * Factorial(uiOrder - l)));
      }
      return;

    case plAudioAmbisonicWeighting::Basic:
    default:
      for (plUInt32 l = 0; l <= uiOrder; ++l)
      {
        out_pWeights[l] = 1.0f;
      }
      return;
  }
}

void plAudioAmbisonics::GetSpreadWeights(plUInt32 uiOrder, float fSpread, const float* pDecoderWeights, float* out_pWeights)
{
  uiOrder = plMath::Min(uiOrder, MaxOrder);
  const float fKeep = 1.0f - plMath::Clamp(fSpread, 0.0f, 1.0f);

  float fTarget = 0.0f;
  float fEnergy = 0.0f;
  float fGain = 1.0f;
  for (plUInt32 l = 0; l <= uiOrder; ++l)
  {
    const float fMultiplicity = 2.0f * static_cast<float>(l) + 1.0f;
    const float fDecoder = pDecoderWeights != nullptr ? pDecoderWeights[l] : 1.0f;

    out_pWeights[l] = fGain;
    fTarget += fMultiplicity * fDecoder * fDecoder;
    fEnergy += fMultiplicity * fDecoder * fDecoder * fGain * fGain;
    fGain *= fKeep;
  }

  const float fScale = fEnergy > 0.0f ? plMath::Sqrt(fTarget / fEnergy) : 1.0f;
  for (plUInt32 l = 0; l <= uiOrder; ++l)
  {
    out_pWeights[l] *= fScale;
  }
}

void plAudioAmbisonics::GetDecoderOrderWeights(plUInt32 uiOrder, const double* pOrderEnergy, float* out_pWeights)
{
  uiOrder = plMath::Min(uiOrder, MaxOrder);
  for (plUInt32 l = 0; l <= uiOrder; ++l)
  {
    out_pWeights[l] = 1.0f;
  }

  if (!(pOrderEnergy[0] > 1e-30))
    return;

  for (plUInt32 l = 0; l <= uiOrder; ++l)
  {
    const double fMultiplicity = 2.0 * l + 1.0;
    out_pWeights[l] = static_cast<float>(std::sqrt(pOrderEnergy[l] / pOrderEnergy[0]) / fMultiplicity);
  }
}

void plAudioAmbisonics::ComputeRotationMatrix(plUInt32 uiOrder, const plMat3& mRotation, float* out_pMatrix)
{
  uiOrder = plMath::Min(uiOrder, MaxOrder);
  const plUInt32 uiChannels = GetNumChannels(uiOrder);

  // Products of two harmonics of order <= 3 are spherical polynomials of degree <= 6. Four Gauss nodes in elevation and
  // eight azimuths integrate degree 7 exactly, so the projection below is exact, not an approximation.
  constexpr plUInt32 uiElevations = 4;
  constexpr plUInt32 uiAzimuths = 8;
  double nodes[uiElevations];
  double weights[uiElevations];
  GetGaussLegendre(uiElevations, nodes, weights);

  double matrix[MaxChannels * MaxChannels] = {};
  double y[MaxChannels];
  double yRotated[MaxChannels];

  for (plUInt32 e = 0; e < uiElevations; ++e)
  {
    const double z = nodes[e];
    const double r = std::sqrt(plMath::Max(0.0, 1.0 - z * z));
    const double fWeight = weights[e] * (2.0 * s_fPi / uiAzimuths);

    for (plUInt32 a = 0; a < uiAzimuths; ++a)
    {
      const double fAzimuth = 2.0 * s_fPi * a / uiAzimuths;
      const double x = r * std::cos(fAzimuth);
      const double yy = r * std::sin(fAzimuth);

      const plVec3 vRotated = mRotation * plVec3(static_cast<float>(x), static_cast<float>(yy), static_cast<float>(z));
      EncodeSn3d(uiOrder, x, yy, z, y);
      EncodeSn3d(uiOrder, vRotated.x, vRotated.y, vRotated.z, yRotated);

      for (plUInt32 i = 0; i < uiChannels; ++i)
      {
        const plUInt32 l = GetOrderOfChannel(i);
        const double fScale = fWeight * (2.0 * l + 1.0) / (4.0 * s_fPi);
        for (plUInt32 j = l * l; j < (l + 1) * (l + 1); ++j)
        {
          matrix[i * uiChannels + j] += fScale * yRotated[i] * y[j];
        }
      }
    }
  }

  for (plUInt32 i = 0; i < uiChannels * uiChannels; ++i)
  {
    out_pMatrix[i] = static_cast<float>(matrix[i]);
  }
}

void plAudioAmbisonics::ApplyRotation(plUInt32 uiOrder, const float* pMatrix, const float* pIn, float* pOut)
{
  uiOrder = plMath::Min(uiOrder, MaxOrder);
  const plUInt32 uiChannels = GetNumChannels(uiOrder);

  pOut[0] = pIn[0];
  for (plUInt32 l = 1; l <= uiOrder; ++l)
  {
    const plUInt32 uiFirst = l * l;
    const plUInt32 uiEnd = (l + 1) * (l + 1);
    for (plUInt32 i = uiFirst; i < uiEnd; ++i)
    {
      const float* pRow = pMatrix + i * uiChannels;
      float fSum = 0.0f;
      for (plUInt32 j = uiFirst; j < uiEnd; ++j)
      {
        fSum += pRow[j] * pIn[j];
      }
      pOut[i] = fSum;
    }
  }
}

void plAudioAmbisonics::GetGaussLegendre(plUInt32 uiCount, double* out_pNodes, double* out_pWeights)
{
  for (plUInt32 i = 0; i < uiCount; ++i)
  {
    // Newton's method on P_n from the usual Chebyshev-like starting guess
    double x = std::cos(s_fPi * (i + 0.75) / (uiCount + 0.5));
    double fDerivative = 1.0;
    for (plUInt32 iter = 0; iter < 100; ++iter)
    {
      const double p = Legendre(uiCount, x);
      const double pPrev = Legendre(uiCount - 1, x);
      fDerivative = uiCount * (x * p - pPrev) / (x * x - 1.0);
      const double dx = p / fDerivative;
      x -= dx;
      if (std::abs(dx) < 1e-15)
        break;
    }

    {
      const double p = Legendre(uiCount, x);
      const double pPrev = Legendre(uiCount - 1, x);
      fDerivative = uiCount * (x * p - pPrev) / (x * x - 1.0);
    }

    out_pNodes[i] = x;
    out_pWeights[i] = 2.0 / ((1.0 - x * x) * fDerivative * fDerivative);
  }
}

void plAudioAmbisonics::MakeGaussProductQuadrature(plUInt32 uiElevations, plUInt32 uiAzimuths, plDynamicArray<plAudioSpherePoint>& out_points)
{
  plDynamicArray<double> nodes;
  plDynamicArray<double> weights;
  nodes.SetCount(uiElevations);
  weights.SetCount(uiElevations);
  GetGaussLegendre(uiElevations, nodes.GetData(), weights.GetData());

  out_points.Clear();
  out_points.Reserve(uiElevations * uiAzimuths);

  for (plUInt32 e = 0; e < uiElevations; ++e)
  {
    const double z = nodes[e];
    const double r = std::sqrt(plMath::Max(0.0, 1.0 - z * z));
    for (plUInt32 a = 0; a < uiAzimuths; ++a)
    {
      const double fAzimuth = 2.0 * s_fPi * a / uiAzimuths;
      plAudioSpherePoint& point = out_points.ExpandAndGetRef();
      point.x = r * std::cos(fAzimuth);
      point.y = r * std::sin(fAzimuth);
      point.z = z;
      point.m_fWeight = weights[e] * 2.0 * s_fPi / uiAzimuths;
    }
  }
}

void plAudioAmbisonics::MakeFibonacciSphere(plUInt32 uiCount, plDynamicArray<plAudioSpherePoint>& out_points)
{
  const double fGoldenAngle = s_fPi * (3.0 - std::sqrt(5.0));

  out_points.Clear();
  out_points.Reserve(uiCount);

  for (plUInt32 i = 0; i < uiCount; ++i)
  {
    const double z = 1.0 - (2.0 * i + 1.0) / uiCount;
    const double r = std::sqrt(plMath::Max(0.0, 1.0 - z * z));
    const double fAzimuth = fGoldenAngle * i;

    plAudioSpherePoint& point = out_points.ExpandAndGetRef();
    point.x = r * std::cos(fAzimuth);
    point.y = r * std::sin(fAzimuth);
    point.z = z;
    point.m_fWeight = 4.0 * s_fPi / uiCount;
  }
}
