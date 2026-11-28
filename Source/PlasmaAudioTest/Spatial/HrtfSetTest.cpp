#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Foundation/IO/MemoryStream.h>
#include <Foundation/IO/OSFile.h>
#include <Foundation/Time/Stopwatch.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSet.h>
#include <PlasmaAudioTest/Spatial/HrtfTestUtils.h>
#include <TestFramework/Utilities/TestLogInterface.h>

#include <cmath>
#include <limits>

// The .plAudioHrtf format and the built-in SADIE II KEMAR set: loading, the triangle lookup, round trips, corrupt files
// and resampling at load.
PL_CREATE_SIMPLE_TEST_GROUP(HrtfSet);

namespace
{
  plVec3 HrtfDirection(float fAzimuthDeg, float fElevationDeg)
  {
    // listener space: +x forward, +y right, +z up; azimuth turns to the right
    const float fAz = plAngle::MakeFromDegree(fAzimuthDeg).GetRadian();
    const float fEl = plAngle::MakeFromDegree(fElevationDeg).GetRadian();
    return plVec3(std::cos(fEl) * std::cos(fAz), std::cos(fEl) * std::sin(fAz), std::sin(fEl));
  }

  /// Magnitude of the response at fHz (direct DFT).
  float MagnitudeAt(const float* pIr, plUInt32 uiLength, float fHz, plUInt32 uiSampleRate)
  {
    double re = 0.0, im = 0.0;
    for (plUInt32 i = 0; i < uiLength; ++i)
    {
      const double fPhase = 2.0 * plMath::Pi<double>() * fHz * i / uiSampleRate;
      re += pIr[i] * std::cos(fPhase);
      im -= pIr[i] * std::sin(fPhase);
    }
    return static_cast<float>(std::sqrt(re * re + im * im));
  }
} // namespace

PL_CREATE_SIMPLE_TEST(HrtfSet, BuiltInSetLoads)
{
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  PL_TEST_INT(set.GetSampleRate(), 48000);
  PL_TEST_INT(set.GetIrLength(), 256);
  PL_TEST_BOOL(set.GetNumDirections() > 500);
  PL_TEST_INT(set.GetNumFaces(), 2 * set.GetNumDirections() - 4); // a closed triangulated sphere
  PL_TEST_BOOL(set.GetName().FindSubString("KEMAR") != nullptr);
  PL_TEST_BOOL(set.GetSource().FindSubString("Apache") != nullptr);

  // the stored delay of the far ear at the sides: most of a dummy head's 0.7 ms (the minimum-phase responses carry the
  // rest, see Hrtf/Lateralisation for what is heard)
  plAudioHrtfBlend blend;
  float fLeft[256], fRight[256], fDelayLeft, fDelayRight;

  set.Lookup(HrtfDirection(90.0f, 0.0f), blend);
  set.Blend(blend, 256, fLeft, fRight, fDelayLeft, fDelayRight);
  const float fItdRightMs = (fDelayLeft - fDelayRight) / 48.0f;

  set.Lookup(HrtfDirection(-90.0f, 0.0f), blend);
  set.Blend(blend, 256, fLeft, fRight, fDelayLeft, fDelayRight);
  const float fItdLeftMs = (fDelayRight - fDelayLeft) / 48.0f;

  plTestFramework::Output(plTestOutput::Message, "HrtfSet: %u directions, %u faces, %.0f KB, stored far-ear delay right %.3f ms, left %.3f ms", set.GetNumDirections(), set.GetNumFaces(),
    set.GetMemoryUsage() / 1024.0, fItdRightMs, fItdLeftMs);

  PL_TEST_BOOL(fItdRightMs > 0.55f && fItdRightMs < 0.8f);
  PL_TEST_BOOL(fItdLeftMs > 0.55f && fItdLeftMs < 0.8f);
}

PL_CREATE_SIMPLE_TEST(HrtfSet, LookupFindsTriangle)
{
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  // a measured direction comes back with all of its weight
  plUInt32 uiExact = 0;
  for (plUInt32 i = 0; i < set.GetNumDirections(); ++i)
  {
    plAudioHrtfBlend blend;
    set.Lookup(set.GetDirection(i), blend);
    for (plUInt32 c = 0; c < 3; ++c)
    {
      if (blend.m_uiDirection[c] == i && blend.m_fWeight[c] > 0.999f)
        ++uiExact;
    }
  }
  PL_TEST_INT(uiExact, set.GetNumDirections());

  // any direction: three corners of one face whose weights rebuild the direction
  float fWorstAngle = 0.0f;
  plUInt32 uiState = 12345;
  for (plUInt32 n = 0; n < 20000; ++n)
  {
    uiState = uiState * 1664525u + 1013904223u;
    const float fAz = (uiState >> 8) / static_cast<float>(1u << 24) * 360.0f - 180.0f;
    uiState = uiState * 1664525u + 1013904223u;
    const float fZ = (uiState >> 8) / static_cast<float>(1u << 24) * 2.0f - 1.0f;
    const plVec3 d = HrtfDirection(fAz, plAngle::MakeFromRadian(std::asin(fZ)).GetDegree());

    plAudioHrtfBlend blend;
    set.Lookup(d, blend);

    const float fSum = blend.m_fWeight[0] + blend.m_fWeight[1] + blend.m_fWeight[2];
    if (!PL_TEST_FLOAT(fSum, 1.0f, 1e-4f))
      return;

    plVec3 vRebuilt = plVec3::MakeZero();
    for (plUInt32 c = 0; c < 3; ++c)
    {
      PL_TEST_BOOL(blend.m_fWeight[c] >= 0.0f);
      vRebuilt += set.GetDirection(blend.m_uiDirection[c]) * blend.m_fWeight[c];
    }
    vRebuilt.Normalize();
    fWorstAngle = plMath::Max(fWorstAngle, std::acos(plMath::Clamp(vRebuilt.Dot(d), -1.0f, 1.0f)));
  }

  plTestFramework::Output(plTestOutput::Message, "HrtfSet/Lookup: worst rebuilt direction %.4f degrees off", plAngle::MakeFromRadian(fWorstAngle).GetDegree());
  PL_TEST_BOOL(fWorstAngle < plAngle::MakeFromDegree(0.05f).GetRadian());

  // cost: constant per lookup, whatever the direction
  plStopwatch sw;
  plAudioHrtfBlend blend;
  float fSink = 0.0f;
  for (plUInt32 n = 0; n < 100000; ++n)
  {
    set.Lookup(HrtfDirection(static_cast<float>(n % 360), static_cast<float>(n % 180) - 90.0f), blend);
    fSink += blend.m_fWeight[0];
  }
  plTestFramework::Output(plTestOutput::Message, "HrtfSet/Lookup: %.3f us per lookup (%.1f)", sw.GetRunningTotal().GetMicroseconds() / 100000.0, fSink * 0.0f);
}

PL_CREATE_SIMPLE_TEST(HrtfSet, RoundTrip)
{
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plDefaultMemoryStreamStorage storage;
  plMemoryStreamWriter writer(&storage);
  set.Write(writer);

  plMemoryStreamReader reader(&storage);
  plAudioHrtfSet copy;
  if (!PL_TEST_BOOL(copy.Read(reader).Succeeded()))
    return;

  PL_TEST_INT(copy.GetNumDirections(), set.GetNumDirections());
  PL_TEST_INT(copy.GetNumFaces(), set.GetNumFaces());
  PL_TEST_INT(copy.GetSampleRate(), set.GetSampleRate());
  PL_TEST_STRING(copy.GetName(), set.GetName());

  bool bSame = true;
  for (plUInt32 i = 0; i < set.GetNumDirections(); ++i)
  {
    bSame = bSame && copy.GetDirection(i).IsEqual(set.GetDirection(i), 1e-6f) && copy.GetDelayLeft(i) == set.GetDelayLeft(i) && copy.GetDelayRight(i) == set.GetDelayRight(i);
    bSame = bSame && plMemoryUtils::IsEqual(copy.GetIr(i, 0), set.GetIr(i, 0), set.GetIrLength()) && plMemoryUtils::IsEqual(copy.GetIr(i, 1), set.GetIr(i, 1), set.GetIrLength());
  }
  PL_TEST_BOOL(bSame);
}

PL_CREATE_SIMPLE_TEST(HrtfSet, CorruptFilesFail)
{
  plDynamicArray<plUInt8> file;
  if (!PL_TEST_BOOL(plHrtfTestUtils::ReadBuiltInFile(file).Succeeded()))
    return;

  // a rejected file logs exactly one error
  auto TryRead = [](const plDynamicArray<plUInt8>& bytes, bool bExpectError = true) -> bool
  {
    plTestLogInterface log;
    plTestLogSystemScope logScope(&log, true);
    if (bExpectError)
      log.ExpectMessage("HRTF set:", plLogMsgType::ErrorMsg);

    plRawMemoryStreamReader reader(bytes.GetData(), bytes.GetCount());
    plAudioHrtfSet set;
    return set.Read(reader).Succeeded() && set.IsValid();
  };

  PL_TEST_BOOL(TryRead(file, false));

  // wrong magic, future version, truncated, a face pointing past the directions, a NaN response
  {
    plDynamicArray<plUInt8> bad = file;
    bad[0] = 'X';
    PL_TEST_BOOL(!TryRead(bad));
  }
  {
    plDynamicArray<plUInt8> bad = file;
    bad[4] = 99;
    PL_TEST_BOOL(!TryRead(bad));
  }
  {
    plDynamicArray<plUInt8> bad = file;
    bad.SetCount(file.GetCount() / 2);
    PL_TEST_BOOL(!TryRead(bad));
  }

  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plUInt32 uiNameBytes = 0, uiSourceBytes = 0;
  plMemoryUtils::Copy(reinterpret_cast<plUInt8*>(&uiNameBytes), file.GetData() + 24, 4);
  plMemoryUtils::Copy(reinterpret_cast<plUInt8*>(&uiSourceBytes), file.GetData() + 28 + uiNameBytes, 4);
  const plUInt32 uiFacesAt = 32 + uiNameBytes + uiSourceBytes + set.GetNumDirections() * 20;
  {
    plDynamicArray<plUInt8> bad = file;
    const plUInt16 uiPastEnd = static_cast<plUInt16>(set.GetNumDirections());
    plMemoryUtils::Copy(bad.GetData() + uiFacesAt, reinterpret_cast<const plUInt8*>(&uiPastEnd), 2);
    PL_TEST_BOOL(!TryRead(bad));
  }
  {
    plDynamicArray<plUInt8> bad = file;
    const float fNaN = std::numeric_limits<float>::quiet_NaN();
    plMemoryUtils::Copy(bad.GetData() + uiFacesAt + set.GetNumFaces() * 6 + 40, reinterpret_cast<const plUInt8*>(&fNaN), 4);
    PL_TEST_BOOL(!TryRead(bad));
  }
}

PL_CREATE_SIMPLE_TEST(HrtfSet, ResampleKeepsResponse)
{
  plAudioHrtfSet set;
  if (!PL_TEST_BOOL(plHrtfTestUtils::LoadBuiltInSet(set).Succeeded()))
    return;

  plAudioHrtfBlend blend;
  set.Lookup(HrtfDirection(60.0f, 20.0f), blend);
  const plUInt32 uiDir = blend.m_uiDirection[0];

  for (plUInt32 uiRate : {44100u, 96000u, 24000u})
  {
    plAudioHrtfSet resampled;
    set.MakeResampled(uiRate, resampled);
    if (!PL_TEST_BOOL(resampled.IsValid()))
      return;

    PL_TEST_INT(resampled.GetSampleRate(), uiRate);
    PL_TEST_INT(resampled.GetNumDirections(), set.GetNumDirections());
    PL_TEST_FLOAT(resampled.GetDelayRight(uiDir) / uiRate, set.GetDelayRight(uiDir) / 48000.0f, 1e-6f);
    PL_TEST_FLOAT(resampled.GetDelayLeft(uiDir) / uiRate, set.GetDelayLeft(uiDir) / 48000.0f, 1e-6f);

    // the magnitude response below both Nyquists stays within 0.5 dB
    float fWorstDb = 0.0f;
    for (float fHz : {200.0f, 1000.0f, 3000.0f, 6000.0f, 9000.0f})
    {
      for (plUInt32 uiEar = 0; uiEar < 2; ++uiEar)
      {
        const float fBefore = MagnitudeAt(set.GetIr(uiDir, uiEar), set.GetIrLength(), fHz, 48000);
        const float fAfter = MagnitudeAt(resampled.GetIr(uiDir, uiEar), resampled.GetIrLength(), fHz, uiRate);
        fWorstDb = plMath::Max(fWorstDb, plMath::Abs(20.0f * std::log10(fAfter / fBefore)));
      }
    }

    plTestFramework::Output(plTestOutput::Message, "HrtfSet/Resample: 48000 -> %u Hz, %u taps, worst %.3f dB below 9 kHz", uiRate, resampled.GetIrLength(), fWorstDb);
    PL_TEST_BOOL(fWorstDb < 0.5f);
  }
}
