#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Foundation/IO/MemoryStream.h>
#include <Foundation/Time/Stopwatch.h>
#include <Foundation/Utilities/AssetFileHeader.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfBaker.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfResource.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSet.h>

#include <cmath>

// plAudioHrtfBaker, which the HRTF Set asset uses to turn SOFA measurements into a set: the convex-hull triangulation,
// minimum phase, the interaural delay and a full bake of a synthetic spherical head.
PL_CREATE_SIMPLE_TEST_GROUP(HrtfBaker);

namespace
{
  plVec3 BakerDirection(float fAzimuthDeg, float fElevationDeg)
  {
    // listener space: +x forward, +y right, +z up; azimuth turns to the right
    const float fAz = plAngle::MakeFromDegree(fAzimuthDeg).GetRadian();
    const float fEl = plAngle::MakeFromDegree(fElevationDeg).GetRadian();
    return plVec3(std::cos(fEl) * std::cos(fAz), std::cos(fEl) * std::sin(fAz), std::sin(fEl));
  }

  /// A measurement grid like many HRTF databases: rings of one elevation (many four-on-a-circle cases) and one pole.
  void MakeGrid(float fAzimuthStep, float fElevationStep, float fLowestElevation, plDynamicArray<plVec3>& out_directions)
  {
    out_directions.Clear();
    for (float fEl = fLowestElevation; fEl < 89.0f; fEl += fElevationStep)
    {
      for (float fAz = -180.0f; fAz < 179.9f; fAz += fAzimuthStep)
        out_directions.PushBack(BakerDirection(fAz, fEl));
    }
    out_directions.PushBack(plVec3(0, 0, 1));
  }

  float BakerMagnitudeDb(const float* pIr, plUInt32 uiLength, float fHz, plUInt32 uiSampleRate)
  {
    double re = 0.0, im = 0.0;
    for (plUInt32 i = 0; i < uiLength; ++i)
    {
      const double fPhase = 2.0 * plMath::Pi<double>() * fHz * i / uiSampleRate;
      re += pIr[i] * std::cos(fPhase);
      im -= pIr[i] * std::sin(fPhase);
    }
    return static_cast<float>(20.0 * std::log10(plMath::Max(std::sqrt(re * re + im * im), 1e-9)));
  }

  /// Woodworth's interaural delay of a spherical head (radius 8.75 cm) in seconds; positive when the source is to the
  /// right, so the left ear hears later.
  double WoodworthItd(const plVec3& vDirection)
  {
    const double fLateral = std::asin(plMath::Clamp(static_cast<double>(vDirection.y), -1.0, 1.0));
    return 0.0875 / 343.0 * (fLateral + std::sin(fLateral));
  }
} // namespace

PL_CREATE_SIMPLE_TEST(HrtfBaker, Triangulate)
{
  // rings of 24 directions every 15 degrees from -45 up, and the pole: closed at the top, open below -45
  plDynamicArray<plVec3> directions;
  MakeGrid(15.0f, 15.0f, -45.0f, directions);

  plDynamicArray<plUInt16> faces;
  if (!PL_TEST_BOOL(plAudioHrtfBaker::Triangulate(directions, faces).Succeeded()))
    return;

  const plUInt32 uiFaces = faces.GetCount() / 3;

  // every direction is a corner, the hull is closed (Euler: F = 2V - 4) and every face points outwards
  plDynamicArray<bool> used;
  used.SetCount(directions.GetCount(), false);
  plUInt32 uiInwards = 0;
  for (plUInt32 f = 0; f < uiFaces; ++f)
  {
    const plVec3 a = directions[faces[f * 3]], b = directions[faces[f * 3 + 1]], c = directions[faces[f * 3 + 2]];
    if ((b - a).CrossRH(c - a).Dot(a + b + c) <= 0.0f)
      ++uiInwards;
    for (plUInt32 k = 0; k < 3; ++k)
      used[faces[f * 3 + k]] = true;
  }

  plUInt32 uiUnused = 0;
  for (bool b : used)
    uiUnused += b ? 0 : 1;

  PL_TEST_INT(uiFaces, 2 * directions.GetCount() - 4);
  PL_TEST_INT(uiUnused, 0);
  PL_TEST_INT(uiInwards, 0);

  // fewer than four directions, or all in one plane, cannot be triangulated
  plDynamicArray<plVec3> flat;
  for (plUInt32 i = 0; i < 12; ++i)
    flat.PushBack(BakerDirection(i * 30.0f, 0.0f));
  PL_TEST_BOOL(plAudioHrtfBaker::Triangulate(flat, faces).Failed());
}

PL_CREATE_SIMPLE_TEST(HrtfBaker, MinimumPhase)
{
  // a response that starts late and has some phase of its own
  constexpr plUInt32 uiLength = 256;
  float ir[uiLength] = {};
  ir[40] = 1.0f;
  ir[41] = 0.6f;
  ir[43] = -0.45f;
  ir[47] = 0.2f;

  float minPhase[128];
  plAudioHrtfBaker::MakeMinimumPhase(ir, uiLength, 128, minPhase);

  // the same magnitude (within the tail fade)
  float fWorstDb = 0.0f;
  for (float fHz : {200.0f, 1000.0f, 3000.0f, 7000.0f, 12000.0f, 18000.0f})
  {
    const float fDiff = plMath::Abs(BakerMagnitudeDb(ir, uiLength, fHz, 48000) - BakerMagnitudeDb(minPhase, 128, fHz, 48000));
    fWorstDb = plMath::Max(fWorstDb, fDiff);
  }

  // the energy at the start: no 40-frame lead-in left
  double fTotal = 0.0, fFirst = 0.0;
  for (plUInt32 i = 0; i < 128; ++i)
  {
    fTotal += minPhase[i] * minPhase[i];
    if (i < 8)
      fFirst += minPhase[i] * minPhase[i];
  }

  plTestFramework::Output(plTestOutput::Message, "HrtfBaker: minimum phase magnitude error %.3f dB, %.1f %% of the energy in the first 8 frames", fWorstDb, 100.0 * fFirst / fTotal);
  PL_TEST_BOOL(fWorstDb < 0.1f);
  PL_TEST_BOOL(fFirst / fTotal > 0.95);
}

PL_CREATE_SIMPLE_TEST(HrtfBaker, InterauralDelay)
{
  // a noise burst, and the same burst 13 frames later
  constexpr plUInt32 uiLength = 512;
  float left[uiLength] = {}, right[uiLength] = {};

  plUInt32 uiSeed = 12345;
  for (plUInt32 i = 0; i < 64; ++i)
  {
    uiSeed = uiSeed * 1664525u + 1013904223u;
    const float fNoise = (static_cast<float>(uiSeed >> 8) / 16777216.0f - 0.5f) * std::sin(plMath::Pi<float>() * i / 63.0f);
    left[20 + i] = fNoise;
    right[33 + i] = fNoise;
  }

  const double fLag = plAudioHrtfBaker::MeasureInterauralDelay(left, right, uiLength, 48000);
  const double fNegative = plAudioHrtfBaker::MeasureInterauralDelay(right, left, uiLength, 48000);

  plTestFramework::Output(plTestOutput::Message, "HrtfBaker: measured delay %.2f and %.2f frames (13 and -13 expected)", fLag, fNegative);
  PL_TEST_FLOAT(static_cast<float>(fLag), 13.0f, 0.25f);
  PL_TEST_FLOAT(static_cast<float>(fNegative), -13.0f, 0.25f);
}

PL_CREATE_SIMPLE_TEST(HrtfBaker, BakeSphericalHead)
{
  // A spherical head measured every 5 degrees down to -40: each ear hears a click delayed by Woodworth's interaural
  // delay, the far ear through a low-pass that closes with the lateral angle (the head shadow).
  plAudioHrtfMeasurements measurements;
  measurements.m_sName = "Spherical head";
  measurements.m_sSource = "synthetic";
  measurements.m_uiSampleRate = 48000;
  measurements.m_uiIrLength = 256;
  MakeGrid(5.0f, 10.0f, -40.0f, measurements.m_Directions);

  const plUInt32 uiCount = measurements.m_Directions.GetCount();
  measurements.m_Irs.SetCount(uiCount * 2 * 256, 0.0f);

  for (plUInt32 m = 0; m < uiCount; ++m)
  {
    const plVec3& d = measurements.m_Directions[m];
    const double fItdFrames = WoodworthItd(d) * 48000.0;

    for (plUInt32 uiEar = 0; uiEar < 2; ++uiEar)
    {
      // ear 0 (left) is far from a source on the right
      const double fDelay = 30.0 + (uiEar == 0 ? plMath::Max(0.0, fItdFrames) : plMath::Max(0.0, -fItdFrames));
      const float fShadow = plMath::Max(0.0f, uiEar == 0 ? d.y : -d.y);
      const float fPole = 0.85f * fShadow;

      float* pIr = measurements.m_Irs.GetData() + (m * 2 + uiEar) * 256;
      const plUInt32 uiStart = static_cast<plUInt32>(fDelay);
      const float fFrac = static_cast<float>(fDelay - uiStart);
      // a click split between two frames for the fraction, through a one-pole low-pass
      float fState = 0.0f;
      for (plUInt32 i = uiStart; i < 256; ++i)
      {
        const float fIn = (i == uiStart ? 1.0f - fFrac : 0.0f) + (i == uiStart + 1 ? fFrac : 0.0f);
        fState = (1.0f - fPole) * fIn + fPole * fState;
        pIr[i] = fState;
      }
    }
  }

  plAudioHrtfBakeSettings settings;
  settings.m_uiSubdivisions = 3;
  settings.m_uiTaps = 128;

  plStopwatch timer;
  plAudioHrtfSet set;
  const plStatus status = plAudioHrtfBaker::Bake(measurements, settings, set);
  const double fBakeMs = timer.GetRunningTotal().GetMilliseconds();
  if (!PL_TEST_BOOL_MSG(status.Succeeded(), "%s", status.m_sMessage.GetData()))
    return;

  PL_TEST_INT(set.GetIrLength(), 128);
  PL_TEST_INT(set.GetSampleRate(), 48000);
  PL_TEST_BOOL(set.GetNumDirections() > 400 && set.GetNumDirections() <= 642);
  PL_TEST_INT(set.GetNumFaces(), 2 * set.GetNumDirections() - 4);

  // The rendered pair keeps the interaural delay measured on the input pair (stored delays plus what the minimum-phase
  // pair carries). That is a little more than Woodworth's at the sides: the far ear's low-pass delays its low
  // frequencies too, as a real head shadow does.
  auto MeasuredItdMs = [&](float fAzimuth)
  {
    const plVec3 vDir = BakerDirection(fAzimuth, 0.0f);
    plUInt32 uiBest = 0;
    for (plUInt32 m = 1; m < uiCount; ++m)
    {
      if (measurements.m_Directions[m].Dot(vDir) > measurements.m_Directions[uiBest].Dot(vDir))
        uiBest = m;
    }
    const float* pIr = measurements.m_Irs.GetData() + uiBest * 2 * 256;
    return -plAudioHrtfBaker::MeasureInterauralDelay(pIr, pIr + 256, 256, 48000) / 48.0;
  };

  auto RenderedItdMs = [&](float fAzimuth)
  {
    plAudioHrtfBlend blend;
    float fLeft[128], fRight[128], fDelayLeft, fDelayRight;
    set.Lookup(BakerDirection(fAzimuth, 0.0f), blend);
    set.Blend(blend, 128, fLeft, fRight, fDelayLeft, fDelayRight);
    // positive when the left ear hears later; MeasureInterauralDelay is positive when the right ear does
    return (fDelayLeft - fDelayRight - plAudioHrtfBaker::MeasureInterauralDelay(fLeft, fRight, 128, 48000)) / 48.0;
  };

  const double fRightMs = RenderedItdMs(90.0f);
  const double fLeftMs = RenderedItdMs(-90.0f);
  const double fFrontMs = RenderedItdMs(0.0f);
  const double fMeasuredRightMs = MeasuredItdMs(90.0f);
  const double fMeasuredLeftMs = MeasuredItdMs(-90.0f);
  const double fModelMs = WoodworthItd(plVec3(0, 1, 0)) * 1000.0;

  plTestFramework::Output(plTestOutput::Message, "HrtfBaker: %u of %u directions, %u faces in %.0f ms; ITD right %.3f (input %.3f), left %.3f (input %.3f), front %.3f ms; Woodworth %.3f", set.GetNumDirections(),
    uiCount, set.GetNumFaces(), fBakeMs, fRightMs, fMeasuredRightMs, fLeftMs, fMeasuredLeftMs, fFrontMs, fModelMs);

  PL_TEST_FLOAT(static_cast<float>(fRightMs), static_cast<float>(fMeasuredRightMs), 0.03f);
  PL_TEST_FLOAT(static_cast<float>(fLeftMs), static_cast<float>(fMeasuredLeftMs), 0.03f);
  PL_TEST_FLOAT(static_cast<float>(fFrontMs), 0.0f, 0.03f);
  PL_TEST_BOOL(fMeasuredRightMs > fModelMs && fMeasuredRightMs < fModelMs + 0.15); // the input is what it should be
  PL_TEST_BOOL(fBakeMs < 2000.0);

  // the far ear is darker than the near one at the side
  {
    plAudioHrtfBlend blend;
    float fLeft[128], fRight[128], fDelayLeft, fDelayRight;
    set.Lookup(BakerDirection(90.0f, 0.0f), blend);
    set.Blend(blend, 128, fLeft, fRight, fDelayLeft, fDelayRight);
    PL_TEST_BOOL(BakerMagnitudeDb(fRight, 128, 8000.0f, 48000) - BakerMagnitudeDb(fLeft, 128, 8000.0f, 48000) > 6.0f);
  }

  // what the asset writes, a resource reads: after the asset file header the transform puts in front
  {
    plDefaultMemoryStreamStorage storage;
    plMemoryStreamWriter writer(&storage);
    plAssetFileHeader header;
    header.SetFileHashAndVersion(1234, 1);
    header.Write(writer).AssertSuccess();
    set.Write(writer);

    plMemoryStreamReader reader(&storage);
    plAudioHrtfSet read;
    PL_TEST_BOOL(plAudioHrtfResource::ReadSet(reader, read).Succeeded());
    PL_TEST_INT(read.GetNumDirections(), set.GetNumDirections());
    PL_TEST_INT(read.GetNumFaces(), set.GetNumFaces());
  }

  // bad input is refused with a message
  {
    plAudioHrtfMeasurements broken = measurements;
    broken.m_Irs.SetCount(10);
    PL_TEST_BOOL(plAudioHrtfBaker::Bake(broken, settings, set).Failed());

    plAudioHrtfBakeSettings tooLong = settings;
    tooLong.m_uiTaps = plAudioHrtfSet::MaxIrLength + 1;
    PL_TEST_BOOL(plAudioHrtfBaker::Bake(measurements, tooLong, set).Failed());
  }
}
