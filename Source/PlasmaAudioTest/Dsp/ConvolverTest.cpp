#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Foundation/Time/Stopwatch.h>
#include <PlasmaAudioPlugin/Dsp/AudioFft.h>
#include <PlasmaAudioPlugin/Dsp/AudioPartitionedConvolver.h>

#include <cmath>

// The FFT and the partitioned convolver behind the HRTF spatializer: exactness against a direct FIR, crossfades, the
// streaming path with odd frame counts, no allocations while processing, and the cost of the HRTF shape.
PL_CREATE_SIMPLE_TEST_GROUP(Dsp);

namespace
{
  /// Deterministic white noise in [-1, 1].
  void FillNoise(plDynamicArray<float>& out_samples, plUInt32 uiCount, plUInt32 uiSeed)
  {
    out_samples.SetCountUninitialized(uiCount);
    plUInt32 uiState = uiSeed * 747796405u + 2891336453u;
    for (plUInt32 i = 0; i < uiCount; ++i)
    {
      uiState = uiState * 1664525u + 1013904223u;
      out_samples[i] = static_cast<float>(uiState >> 8) / static_cast<float>(1u << 23) - 1.0f;
    }
  }

  /// A decaying noise burst, shaped like a measured impulse response.
  void FillResponse(plDynamicArray<float>& out_samples, plUInt32 uiLength, plUInt32 uiSeed)
  {
    FillNoise(out_samples, uiLength, uiSeed);
    for (plUInt32 i = 0; i < uiLength; ++i)
    {
      out_samples[i] *= plMath::Exp(-4.0f * static_cast<float>(i) / static_cast<float>(plMath::Max(uiLength, 1u)));
    }
  }

  /// Linear convolution, cut to the input length.
  void DirectConvolve(const plDynamicArray<float>& input, const plDynamicArray<float>& response, plDynamicArray<float>& out_result)
  {
    out_result.SetCount(input.GetCount());
    for (plUInt32 n = 0; n < input.GetCount(); ++n)
    {
      double fSum = 0.0;
      const plUInt32 uiTaps = plMath::Min(response.GetCount(), n + 1);
      for (plUInt32 k = 0; k < uiTaps; ++k)
      {
        fSum += static_cast<double>(input[n - k]) * response[k];
      }
      out_result[n] = static_cast<float>(fSum);
    }
  }

  /// Largest difference relative to the largest reference sample, in dB; compares actual[i + uiDelay] with expected[i].
  double ErrorDb(const plDynamicArray<float>& expected, const plDynamicArray<float>& actual, plUInt32 uiDelay, plUInt32 uiFirst = 0)
  {
    double fPeak = 1e-30;
    double fError = 0.0;
    for (plUInt32 i = uiFirst; i + uiDelay < actual.GetCount() && i < expected.GetCount(); ++i)
    {
      fPeak = plMath::Max(fPeak, plMath::Abs(static_cast<double>(expected[i])));
      fError = plMath::Max(fError, plMath::Abs(static_cast<double>(expected[i]) - actual[i + uiDelay]));
    }
    return fError <= 0.0 ? -400.0 : 20.0 * std::log10(fError / fPeak);
  }

  plUInt64 DspDefaultAllocations()
  {
    return plFoundation::GetDefaultAllocator()->GetStats().m_uiNumAllocations;
  }

  plUInt64 DspAlignedAllocations()
  {
    return plFoundation::GetAlignedAllocator()->GetStats().m_uiNumAllocations;
  }

  void DspReport(plStringView sText)
  {
    plStringBuilder sTmp = sText;
    plTestFramework::Output(plTestOutput::Message, "%s", sTmp.GetData());
  }
} // namespace

PL_CREATE_SIMPLE_TEST(Dsp, FftSizes)
{
  PL_TEST_BOOL(!plAudioFft::IsSupportedSize(0));
  PL_TEST_BOOL(!plAudioFft::IsSupportedSize(16));
  PL_TEST_BOOL(!plAudioFft::IsSupportedSize(31));
  PL_TEST_BOOL(!plAudioFft::IsSupportedSize(16 * 7)); // multiple of 16 but has a factor 7
  PL_TEST_BOOL(!plAudioFft::IsSupportedSize(32 * 7));
  PL_TEST_BOOL(plAudioFft::IsSupportedSize(32));
  PL_TEST_BOOL(plAudioFft::IsSupportedSize(96));
  PL_TEST_BOOL(plAudioFft::IsSupportedSize(160));
  PL_TEST_BOOL(plAudioFft::IsSupportedSize(256));
  PL_TEST_BOOL(plAudioFft::IsSupportedSize(960));

  plAudioFft fft;
  PL_TEST_BOOL(fft.Configure(100).Failed());
  PL_TEST_BOOL(!fft.IsConfigured());
  PL_TEST_BOOL(fft.Configure(256).Succeeded());
  PL_TEST_INT(fft.GetSize(), 256);
}

PL_CREATE_SIMPLE_TEST(Dsp, FftRoundTrip)
{
  for (plUInt32 uiSize : {32u, 64u, 96u, 128u, 256u, 480u, 1024u})
  {
    plAudioFft fft;
    PL_TEST_BOOL(fft.Configure(uiSize).Succeeded());

    plDynamicArray<float> noise;
    FillNoise(noise, uiSize, uiSize);

    plAudioFftBuffer time(uiSize), spectrum(uiSize);
    plMemoryUtils::Copy(time.GetData(), noise.GetData(), uiSize);

    fft.Forward(time.GetData(), spectrum.GetData());
    fft.Inverse(spectrum.GetData(), time.GetData());

    float fMaxError = 0.0f;
    for (plUInt32 i = 0; i < uiSize; ++i)
    {
      fMaxError = plMath::Max(fMaxError, plMath::Abs(time.GetData()[i] / static_cast<float>(uiSize) - noise[i]));
    }
    PL_TEST_BOOL_MSG(fMaxError < 1e-5f, "size %u: round-trip error %g", uiSize, fMaxError);
  }
}

PL_CREATE_SIMPLE_TEST(Dsp, ConvolverConfigure)
{
  plAudioPartitionedConvolver conv;
  PL_TEST_BOOL(conv.Configure(0, 256, 2).Failed());
  PL_TEST_BOOL(conv.Configure(24, 256, 2).Failed());
  PL_TEST_BOOL(conv.Configure(128, 256, 0).Failed());
  PL_TEST_BOOL(conv.Configure(128, 256, plAudioPartitionedConvolver::MaxOutputs + 1).Failed());
  PL_TEST_BOOL(!conv.IsConfigured());

  PL_TEST_BOOL(conv.Configure(128, 256, 2).Succeeded());
  PL_TEST_INT(conv.GetNumPartitions(), 2);
  PL_TEST_INT(conv.GetLatencyInFrames(), 128);

  PL_TEST_BOOL(conv.Configure(128, 257, 1).Succeeded());
  PL_TEST_INT(conv.GetNumPartitions(), 3);
  PL_TEST_INT(conv.GetMaxResponseLength(), 384);

  // a zero length still has one partition, which is silent
  PL_TEST_BOOL(conv.Configure(16, 0, 1).Succeeded());
  PL_TEST_INT(conv.GetNumPartitions(), 1);
}

PL_CREATE_SIMPLE_TEST(Dsp, ConvolverMatchesDirectFir)
{
  constexpr plUInt32 uiInputLength = 6000;
  plDynamicArray<float> input;
  FillNoise(input, uiInputLength, 7);

  for (plUInt32 uiBlock : {16u, 64u, 128u})
  {
    for (plUInt32 uiLength : {1u, 100u, 128u, 129u, 300u, 1000u})
    {
      plDynamicArray<float> responseL, responseR, expectedL, expectedR;
      FillResponse(responseL, uiLength, uiLength + 1);
      FillResponse(responseR, uiLength, uiLength + 2);
      DirectConvolve(input, responseL, expectedL);
      DirectConvolve(input, responseR, expectedR);

      plAudioPartitionedConvolver conv;
      PL_TEST_BOOL(conv.Configure(uiBlock, uiLength, 2).Succeeded());
      const float* pResponses[] = {responseL.GetData(), responseR.GetData()};
      conv.SetImpulseResponses(pResponses, uiLength, false);

      // whole blocks: no latency
      {
        plDynamicArray<float> outL, outR;
        outL.SetCount(uiInputLength);
        outR.SetCount(uiInputLength);
        for (plUInt32 uiPos = 0; uiPos + uiBlock <= uiInputLength; uiPos += uiBlock)
        {
          float* pOutputs[] = {outL.GetData() + uiPos, outR.GetData() + uiPos};
          conv.ProcessBlock(input.GetData() + uiPos, pOutputs);
        }

        const plUInt32 uiCovered = (uiInputLength / uiBlock) * uiBlock;
        outL.SetCount(uiCovered);
        outR.SetCount(uiCovered);
        const double fErrL = ErrorDb(expectedL, outL, 0);
        const double fErrR = ErrorDb(expectedR, outR, 0);
        PL_TEST_BOOL_MSG(fErrL < -100.0 && fErrR < -100.0, "ProcessBlock, block %u, %u taps: error L %.1f dB, R %.1f dB", uiBlock, uiLength, fErrL, fErrR);
      }

      // odd frame counts, as miniaudio delivers them: one block late
      {
        conv.Reset();
        plDynamicArray<float> outL, outR;
        outL.SetCount(uiInputLength);
        outR.SetCount(uiInputLength);

        constexpr plUInt32 uiPattern[] = {1, 7, 128, 333, 480, 2, 65, 441};
        plUInt32 uiPos = 0;
        for (plUInt32 i = 0; uiPos < uiInputLength; ++i)
        {
          const plUInt32 uiCount = plMath::Min(uiPattern[i % PL_ARRAY_SIZE(uiPattern)], uiInputLength - uiPos);
          float* pOutputs[] = {outL.GetData() + uiPos, outR.GetData() + uiPos};
          conv.Process(input.GetData() + uiPos, pOutputs, uiCount);
          uiPos += uiCount;
        }

        for (plUInt32 i = 0; i < uiBlock; ++i)
        {
          PL_TEST_FLOAT(outL[i], 0.0f, 0.0f);
        }
        const double fErrL = ErrorDb(expectedL, outL, uiBlock);
        const double fErrR = ErrorDb(expectedR, outR, uiBlock);
        PL_TEST_BOOL_MSG(fErrL < -100.0 && fErrR < -100.0, "Process, block %u, %u taps: error L %.1f dB, R %.1f dB", uiBlock, uiLength, fErrL, fErrR);
      }
    }
  }
}

PL_CREATE_SIMPLE_TEST(Dsp, ConvolverInPlace)
{
  plDynamicArray<float> input, response, expected;
  FillNoise(input, 2000, 3);
  FillResponse(response, 200, 4);
  DirectConvolve(input, response, expected);

  plAudioPartitionedConvolver conv;
  PL_TEST_BOOL(conv.Configure(64, 200, 1).Succeeded());
  const float* pResponses[] = {response.GetData()};
  conv.SetImpulseResponses(pResponses, response.GetCount(), false);

  plDynamicArray<float> buffer = input;
  float* pOutputs[] = {buffer.GetData()};
  conv.Process(buffer.GetData(), pOutputs, 999);
  pOutputs[0] = buffer.GetData() + 999;
  conv.Process(buffer.GetData() + 999, pOutputs, buffer.GetCount() - 999);

  const double fErr = ErrorDb(expected, buffer, 64);
  PL_TEST_BOOL_MSG(fErr < -100.0, "in-place error %.1f dB", fErr);
}

PL_CREATE_SIMPLE_TEST(Dsp, ConvolverCrossfade)
{
  constexpr plUInt32 uiBlock = 128;
  constexpr plUInt32 uiLength = 256;
  constexpr plUInt32 uiSwitchBlock = 20;

  plDynamicArray<float> input, responseA, responseB, expectedA, expectedB;
  FillNoise(input, uiBlock * 40, 11);
  FillResponse(responseA, uiLength, 12);
  FillResponse(responseB, uiLength, 13);
  DirectConvolve(input, responseA, expectedA);
  DirectConvolve(input, responseB, expectedB);

  for (bool bCrossfade : {true, false})
  {
    plAudioPartitionedConvolver conv;
    PL_TEST_BOOL(conv.Configure(uiBlock, uiLength, 1).Succeeded());
    const float* pA[] = {responseA.GetData()};
    const float* pB[] = {responseB.GetData()};
    conv.SetImpulseResponses(pA, uiLength, false);

    plDynamicArray<float> out;
    out.SetCount(input.GetCount());
    for (plUInt32 uiIndex = 0; uiIndex * uiBlock < input.GetCount(); ++uiIndex)
    {
      if (uiIndex == uiSwitchBlock)
      {
        // a second update before the block replaces the pending one
        conv.SetImpulseResponses(pA, uiLength, bCrossfade);
        conv.SetImpulseResponses(pB, uiLength, bCrossfade);
      }

      float* pOutputs[] = {out.GetData() + uiIndex * uiBlock};
      conv.ProcessBlock(input.GetData() + uiIndex * uiBlock, pOutputs);
    }

    const plUInt32 uiSwitch = uiSwitchBlock * uiBlock;

    // before the switch: A; from the block after the switch: exactly B, which already knows the whole input history
    plDynamicArray<float> before = out;
    before.SetCount(uiSwitch);
    PL_TEST_BOOL(ErrorDb(expectedA, before, 0) < -100.0);

    const plUInt32 uiExactFrom = bCrossfade ? uiSwitch + uiBlock : uiSwitch;
    const double fErrB = ErrorDb(expectedB, out, 0, uiExactFrom);
    PL_TEST_BOOL_MSG(fErrB < -100.0, "crossfade %d: error after the switch %.1f dB", bCrossfade ? 1 : 0, fErrB);

    if (bCrossfade)
    {
      // inside the fade block the output lies between the two responses, weighted by the fade position
      double fMaxDeviation = 0.0;
      for (plUInt32 i = 0; i < uiBlock; ++i)
      {
        const float fNew = static_cast<float>(i + 1) / static_cast<float>(uiBlock);
        const float fExpected = expectedA[uiSwitch + i] + (expectedB[uiSwitch + i] - expectedA[uiSwitch + i]) * fNew;
        fMaxDeviation = plMath::Max(fMaxDeviation, static_cast<double>(plMath::Abs(out[uiSwitch + i] - fExpected)));
      }
      PL_TEST_BOOL_MSG(fMaxDeviation < 1e-4, "fade block deviates by %g", fMaxDeviation);
    }
  }
}

PL_CREATE_SIMPLE_TEST(Dsp, ConvolverCrossfadeHasNoStep)
{
  // a sine through a unit impulse that halves every block: with a crossfade the largest sample-to-sample step stays at
  // the sine's own, without one a step appears at every change
  constexpr plUInt32 uiBlock = 64;
  constexpr plUInt32 uiBlocks = 64;
  const float fOmega = 2.0f * plMath::Pi<float>() * 440.0f / 48000.0f;

  plDynamicArray<float> input;
  input.SetCount(uiBlock * uiBlocks);
  for (plUInt32 i = 0; i < input.GetCount(); ++i)
    input[i] = plMath::Sin(plAngle::MakeFromRadian(fOmega * static_cast<float>(i)));

  float fMaxStep[2] = {};
  for (plUInt32 uiMode = 0; uiMode < 2; ++uiMode)
  {
    plAudioPartitionedConvolver conv;
    PL_TEST_BOOL(conv.Configure(uiBlock, 16, 1).Succeeded());

    float fPrev = 0.0f;
    plDynamicArray<float> out;
    out.SetCount(uiBlock);
    for (plUInt32 b = 0; b < uiBlocks; ++b)
    {
      float response[16] = {};
      response[0] = (b % 2 == 0) ? 1.0f : 0.25f;
      const float* pResponses[] = {response};
      conv.SetImpulseResponses(pResponses, 16, uiMode == 0);

      float* pOutputs[] = {out.GetData()};
      conv.ProcessBlock(input.GetData() + b * uiBlock, pOutputs);

      for (plUInt32 i = (b == 0 ? 1u : 0u); i < uiBlock; ++i)
      {
        fMaxStep[uiMode] = plMath::Max(fMaxStep[uiMode], plMath::Abs(out[i] - fPrev));
        fPrev = out[i];
      }
      fPrev = out[uiBlock - 1];
    }
  }

  // the sine's own largest step plus the gain ramp of one fade (0.75 over a block)
  const float fSineStep = fOmega;
  const float fSmoothStep = fSineStep + 0.75f / static_cast<float>(uiBlock) + 1e-4f;
  PL_TEST_BOOL_MSG(fMaxStep[0] < fSmoothStep, "crossfaded step %g, allowed %g", fMaxStep[0], fSmoothStep);
  PL_TEST_BOOL_MSG(fMaxStep[1] > 4.0f * fSineStep, "hard switch step %g", fMaxStep[1]);
}

PL_CREATE_SIMPLE_TEST(Dsp, ConvolverReset)
{
  plDynamicArray<float> response, noise;
  FillResponse(response, 300, 5);
  FillNoise(noise, 512, 6);

  plAudioPartitionedConvolver conv;
  PL_TEST_BOOL(conv.Configure(64, 300, 1).Succeeded());
  const float* pResponses[] = {response.GetData()};
  conv.SetImpulseResponses(pResponses, response.GetCount(), false);

  plDynamicArray<float> out;
  out.SetCount(512);
  float* pOutputs[] = {out.GetData()};
  conv.Process(noise.GetData(), pOutputs, 512);

  // after a reset silence in is silence out, with no tail of the old input
  conv.Reset();
  plDynamicArray<float> silence;
  silence.SetCount(512);
  conv.Process(silence.GetData(), pOutputs, 512);
  for (float f : out)
  {
    PL_TEST_FLOAT(f, 0.0f, 0.0f);
  }
}

PL_CREATE_SIMPLE_TEST(Dsp, ConvolverDoesNotAllocate)
{
  plDynamicArray<float> response, input;
  FillResponse(response, 256, 8);
  FillNoise(input, 4096, 9);

  plAudioPartitionedConvolver conv;
  PL_TEST_BOOL(conv.Configure(128, 256, 2).Succeeded());

  plDynamicArray<float> outL, outR;
  outL.SetCount(input.GetCount());
  outR.SetCount(input.GetCount());
  const float* pResponses[] = {response.GetData(), response.GetData()};
  float* pOutputs[] = {outL.GetData(), outR.GetData()};

  // Every convolver buffer comes from the aligned allocator, which nothing else in the test application uses while this
  // runs, so it must not move at all. The default allocator is also used by other threads of the test application, at a
  // rate that depends on time rather than on these calls; an allocation inside the convolver would add at least one per
  // iteration, far above that background.
  constexpr plUInt32 uiIterations = 400;
  const plUInt64 uiAlignedBefore = DspAlignedAllocations();
  const plUInt64 uiDefaultBefore = DspDefaultAllocations();

  for (plUInt32 uiIteration = 0; uiIteration < uiIterations; ++uiIteration)
  {
    const plUInt32 uiPos = (uiIteration * 441) % (input.GetCount() - 441);
    conv.SetImpulseResponses(pResponses, response.GetCount(), true);
    pOutputs[0] = outL.GetData() + uiPos;
    pOutputs[1] = outR.GetData() + uiPos;
    conv.Process(input.GetData() + uiPos, pOutputs, 441);
  }
  conv.Reset();

  const plUInt64 uiAligned = DspAlignedAllocations() - uiAlignedBefore;
  const plUInt64 uiDefault = DspDefaultAllocations() - uiDefaultBefore;
  PL_TEST_INT(uiAligned, 0);
  PL_TEST_BOOL_MSG(uiDefault < uiIterations / 4, "%u default allocations in %u iterations", static_cast<plUInt32>(uiDefault), uiIterations);
}

PL_CREATE_SIMPLE_TEST(Dsp, ConvolverCost)
{
  // the HRTF shape: mono in, two ears, 256 taps, 128-frame blocks, one second at 48 kHz; with and without a new response
  // (and so a crossfade) on every block, which is the worst case of a fast-moving source
  constexpr plUInt32 uiBlock = 128;
  constexpr plUInt32 uiLength = 256;
  constexpr plUInt32 uiFrames = 48000;

  plDynamicArray<float> response, input, outL, outR;
  FillResponse(response, uiLength, 10);
  FillNoise(input, uiFrames, 11);
  outL.SetCount(uiBlock);
  outR.SetCount(uiBlock);
  const float* pResponses[] = {response.GetData(), response.GetData()};
  float* pOutputs[] = {outL.GetData(), outR.GetData()};

  for (bool bMoving : {false, true})
  {
    plAudioPartitionedConvolver conv;
    PL_TEST_BOOL(conv.Configure(uiBlock, uiLength, 2).Succeeded());
    conv.SetImpulseResponses(pResponses, uiLength, false);

    plStopwatch watch;
    for (plUInt32 uiPos = 0; uiPos + uiBlock <= uiFrames; uiPos += uiBlock)
    {
      if (bMoving)
        conv.SetImpulseResponses(pResponses, uiLength, true);
      conv.ProcessBlock(input.GetData() + uiPos, pOutputs);
    }
    const double fSecondsPerSecond = watch.GetRunningTotal().GetSeconds();

    // per 10 ms of output, the unit the plan's budget uses
    plStringBuilder sText;
    sText.SetFormat("HRTF convolver ({}): {} us of CPU per 10 ms of audio per voice", bMoving ? "new response every block" : "static", plArgF(fSecondsPerSecond * 1e6 / 100.0, 1));
    DspReport(sText);

    PL_TEST_BOOL(fSecondsPerSecond > 0.0);
  }
}
