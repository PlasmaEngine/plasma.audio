#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <PlasmaAudioPlugin/Spatial/AudioHrtfBaker.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSet.h>
#include <PlasmaAudioPlugin/Spatial/AudioParametricHead.h>

#include <cmath>

namespace
{
  /// A biquad in direct form I, coefficients normalized by a0.
  struct ParametricBiquad
  {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

    double Process(double x)
    {
      const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
      x2 = x1;
      x1 = x;
      y2 = y1;
      y1 = y;
      return y;
    }

    /// RBJ peaking filter: a cut of fGainDb (negative) around fHz.
    void SetPeaking(double fHz, double fQ, double fGainDb, double fRate)
    {
      const double A = std::pow(10.0, fGainDb / 40.0);
      const double w = 2.0 * plMath::Pi<double>() * fHz / fRate;
      const double alpha = std::sin(w) / (2.0 * fQ);
      const double a0 = 1.0 + alpha / A;
      b0 = (1.0 + alpha * A) / a0;
      b1 = -2.0 * std::cos(w) / a0;
      b2 = (1.0 - alpha * A) / a0;
      a1 = -2.0 * std::cos(w) / a0;
      a2 = (1.0 - alpha / A) / a0;
    }

    /// RBJ high shelf of fGainDb above fHz (slope 1).
    void SetHighShelf(double fHz, double fGainDb, double fRate)
    {
      const double A = std::pow(10.0, fGainDb / 40.0);
      const double w = 2.0 * plMath::Pi<double>() * fHz / fRate;
      const double cw = std::cos(w);
      const double alpha = std::sin(w) / 2.0 * std::sqrt(2.0);
      const double sa = 2.0 * std::sqrt(A) * alpha;
      const double a0 = (A + 1.0) - (A - 1.0) * cw + sa;
      b0 = A * ((A + 1.0) + (A - 1.0) * cw + sa) / a0;
      b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw) / a0;
      b2 = A * ((A + 1.0) + (A - 1.0) * cw - sa) / a0;
      a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cw) / a0;
      a2 = ((A + 1.0) - (A - 1.0) * cw - sa) / a0;
    }
  };
} // namespace

plVec3 plAudioParametricHead::GetEarDirection(plUInt32 uiEar)
{
  const float fAngle = plAngle::MakeFromDegree(EarAngleDeg).GetRadian();
  return plVec3(std::cos(fAngle), uiEar == 0 ? -std::sin(fAngle) : std::sin(fAngle), 0.0f);
}

float plAudioParametricHead::GetShadowGain(float fAngle)
{
  // Brown and Duda: alpha(theta) = (1 + alpha_min / 2) + (1 - alpha_min / 2) cos(theta / theta_min * pi), with the boost
  // facing the ear capped at +3.5 dB (the model's +6 dB makes the near ear jump out against panning)
  constexpr float fAlphaMin = 0.1f;
  constexpr float fAlphaMax = 1.5f;
  const float fThetaMin = plAngle::MakeFromDegree(150.0f).GetRadian();
  const float fAlpha = (1.0f + 0.5f * fAlphaMin) + (1.0f - 0.5f * fAlphaMin) * std::cos(plMath::Min(fAngle, plMath::Pi<float>()) / fThetaMin * plMath::Pi<float>());
  return plMath::Min(fAlpha, fAlphaMax);
}

void plAudioParametricHead::GetEarDelays(const plVec3& vDirection, float fRadius, float& out_fLeft, float& out_fRight)
{
  const plVec3 d = vDirection.GetNormalized();
  const float fScale = fRadius / SpeedOfSound;

  for (plUInt32 uiEar = 0; uiEar < 2; ++uiEar)
  {
    // the straight path while the ear sees the source, then the path around the sphere
    const float fAngle = std::acos(plMath::Clamp(d.Dot(GetEarDirection(uiEar)), -1.0f, 1.0f));
    const float fDelay = fAngle < 0.5f * plMath::Pi<float>() ? -fScale * std::cos(fAngle) : fScale * (fAngle - 0.5f * plMath::Pi<float>());
    (uiEar == 0 ? out_fLeft : out_fRight) = fDelay;
  }
}

void plAudioParametricHead::MakeResponse(const plVec3& vDirection, plUInt32 uiEar, float fRadius, plUInt32 uiSampleRate, plUInt32 uiTaps, float* out_pResponse)
{
  const plVec3 d = vDirection.GetNormalized();
  const double fRate = static_cast<double>(uiSampleRate);

  // the head shadow, H(s) = (beta + alpha s) / (beta + s) with beta = 2 c / a, through the bilinear transform
  const float fAngle = std::acos(plMath::Clamp(d.Dot(GetEarDirection(uiEar)), -1.0f, 1.0f));
  const double fAlpha = GetShadowGain(fAngle);
  const double fBeta = 2.0 * SpeedOfSound / plMath::Max(fRadius, 0.01f);
  const double K = 2.0 * fRate;
  const double fNorm = fBeta + K;
  const double sb0 = (fBeta + fAlpha * K) / fNorm;
  const double sb1 = (fBeta - fAlpha * K) / fNorm;
  const double sa1 = (fBeta - K) / fNorm;

  // the pinna: a notch that rises with the elevation, deeper in front; a high shelf cut behind
  const double fElevation = std::asin(plMath::Clamp(d.z, -1.0f, 1.0f));
  const double fFront = plMath::Max(0.0f, d.x);
  const double fBehind = plMath::Max(0.0f, -d.x);
  const double fNotchHz = plMath::Clamp(8000.0 + 3000.0 * std::sin(fElevation) * 1.5, 5000.0, 11000.0);
  const double fNotchDb = -(8.0 + 6.0 * fFront) * (1.0 - 0.5 * plMath::Max(0.0, std::sin(fElevation)));

  ParametricBiquad notch, shelf;
  notch.SetPeaking(plMath::Min(fNotchHz, 0.45 * fRate), 3.0, fNotchDb, fRate);
  // The pinna shades sounds from behind. It has to outweigh the head shadow, which favours the back here: the ears sit
  // 100 degrees from the front, so a source straight behind is closer to facing them than one straight ahead.
  shelf.SetHighShelf(plMath::Min(3500.0, 0.4 * fRate), -12.0 * fBehind, fRate);

  double x1 = 0.0, y1 = 0.0;
  for (plUInt32 i = 0; i < uiTaps; ++i)
  {
    const double x = i == 0 ? 1.0 : 0.0;
    const double y = sb0 * x + sb1 * x1 - sa1 * y1;
    x1 = x;
    y1 = y;
    out_pResponse[i] = static_cast<float>(shelf.Process(notch.Process(y)));
  }
}

plResult plAudioParametricHead::MakeSet(float fRadius, plUInt32 uiSampleRate, plAudioHrtfSet& out_set, plUInt32 uiTaps)
{
  if (fRadius < 0.03f || fRadius > 0.2f || uiSampleRate < 8000 || uiTaps < 16)
    return PL_FAILURE;

  plDynamicArray<plVec3> directions;
  plAudioHrtfBaker::MakeEvenDirections(3, directions);

  plDynamicArray<plUInt16> faces;
  PL_SUCCEED_OR_RETURN(plAudioHrtfBaker::Triangulate(directions, faces));

  const plUInt32 uiCount = directions.GetCount();
  plDynamicArray<float> delaysLeft, delaysRight, irs;
  delaysLeft.SetCount(uiCount);
  delaysRight.SetCount(uiCount);
  irs.SetCount(uiCount * 2 * uiTaps);

  for (plUInt32 i = 0; i < uiCount; ++i)
  {
    // the ear that hears first starts at 0, the other one the interaural delay later
    float fLeft, fRight;
    GetEarDelays(directions[i], fRadius, fLeft, fRight);
    const float fFirst = plMath::Min(fLeft, fRight);
    delaysLeft[i] = (fLeft - fFirst) * uiSampleRate;
    delaysRight[i] = (fRight - fFirst) * uiSampleRate;

    MakeResponse(directions[i], 0, fRadius, uiSampleRate, uiTaps, irs.GetData() + (2 * i) * uiTaps);
    MakeResponse(directions[i], 1, fRadius, uiSampleRate, uiTaps, irs.GetData() + (2 * i + 1) * uiTaps);
  }

  plStringBuilder sName;
  sName.SetFormat("Parametric head ({} cm)", plArgF(fRadius * 100.0f, 2));
  return out_set.Create(sName, "plasma.audio spherical head model (Brown-Duda head shadow, Woodworth delay, pinna notch)", uiSampleRate, uiTaps, directions, delaysLeft, delaysRight, faces, irs);
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Spatial_AudioParametricHead);
