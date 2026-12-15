#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicBinauralDesign.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfNode.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSet.h>

#include <cmath>
#include <complex>

namespace
{
  using Complex = std::complex<double>;
  constexpr double s_fPi = 3.14159265358979323846;
  constexpr double s_fSpeedOfSound = 343.0;

  /// In-place radix-2 FFT of a power-of-two length, natural order; the inverse is unscaled.
  void Fft(Complex* pData, plUInt32 n, bool bInverse)
  {
    for (plUInt32 i = 1, j = 0; i < n; ++i)
    {
      plUInt32 bit = n >> 1;
      for (; j & bit; bit >>= 1)
      {
        j ^= bit;
      }
      j ^= bit;
      if (i < j)
      {
        std::swap(pData[i], pData[j]);
      }
    }

    for (plUInt32 len = 2; len <= n; len <<= 1)
    {
      const double fAngle = 2.0 * s_fPi / len * (bInverse ? 1.0 : -1.0);
      const Complex wLen(std::cos(fAngle), std::sin(fAngle));
      for (plUInt32 i = 0; i < n; i += len)
      {
        Complex w(1.0, 0.0);
        for (plUInt32 j = 0; j < len / 2; ++j)
        {
          const Complex u = pData[i + j];
          const Complex v = pData[i + j + len / 2] * w;
          pData[i + j] = u + v;
          pData[i + j + len / 2] = u - v;
          w *= wLen;
        }
      }
    }
  }

  /// Solves A X = B for X in place of B (A is uiSize x uiSize, symmetric positive definite; B is uiSize x uiColumns),
  /// with a Cholesky factorisation. Returns false when A is not positive definite.
  bool SolveSpd(plDynamicArray<double>& ref_a, plUInt32 uiSize, plDynamicArray<double>& ref_b, plUInt32 uiColumns)
  {
    for (plUInt32 j = 0; j < uiSize; ++j)
    {
      double fSum = ref_a[j * uiSize + j];
      for (plUInt32 k = 0; k < j; ++k)
      {
        fSum -= ref_a[j * uiSize + k] * ref_a[j * uiSize + k];
      }
      if (fSum <= 0.0)
        return false;

      const double fDiag = std::sqrt(fSum);
      ref_a[j * uiSize + j] = fDiag;
      for (plUInt32 i = j + 1; i < uiSize; ++i)
      {
        double s = ref_a[i * uiSize + j];
        for (plUInt32 k = 0; k < j; ++k)
        {
          s -= ref_a[i * uiSize + k] * ref_a[j * uiSize + k];
        }
        ref_a[i * uiSize + j] = s / fDiag;
      }
    }

    for (plUInt32 c = 0; c < uiColumns; ++c)
    {
      // L y = b, then L^T x = y
      for (plUInt32 i = 0; i < uiSize; ++i)
      {
        double s = ref_b[i * uiColumns + c];
        for (plUInt32 k = 0; k < i; ++k)
        {
          s -= ref_a[i * uiSize + k] * ref_b[k * uiColumns + c];
        }
        ref_b[i * uiColumns + c] = s / ref_a[i * uiSize + i];
      }
      for (plInt32 i = static_cast<plInt32>(uiSize) - 1; i >= 0; --i)
      {
        double s = ref_b[i * uiColumns + c];
        for (plUInt32 k = i + 1; k < uiSize; ++k)
        {
          s -= ref_a[k * uiSize + i] * ref_b[k * uiColumns + c];
        }
        ref_b[i * uiColumns + c] = s / ref_a[i * uiSize + i];
      }
    }

    return true;
  }
} // namespace

void plAudioAmbisonicBinauralDesign::ComputeDirectionWeights(const plAudioHrtfSet& set, plDynamicArray<double>& out_weights)
{
  const plUInt32 uiDirections = set.GetNumDirections();
  out_weights.Clear();
  out_weights.SetCount(uiDirections);

  double fTotal = 0.0;
  for (plUInt32 f = 0; f < set.GetNumFaces(); ++f)
  {
    const plUInt32 a = set.GetFaceIndex(f, 0);
    const plUInt32 b = set.GetFaceIndex(f, 1);
    const plUInt32 c = set.GetFaceIndex(f, 2);
    const plVec3 va = set.GetDirection(a).GetNormalized();
    const plVec3 vb = set.GetDirection(b).GetNormalized();
    const plVec3 vc = set.GetDirection(c).GetNormalized();

    // solid angle of the spherical triangle (Van Oosterom and Strackee)
    const double fDet = std::abs(static_cast<double>(va.Dot(vb.CrossRH(vc))));
    const double fDiv = 1.0 + va.Dot(vb) + vb.Dot(vc) + vc.Dot(va);
    const double fArea = 2.0 * std::atan2(fDet, fDiv);

    out_weights[a] += fArea / 3.0;
    out_weights[b] += fArea / 3.0;
    out_weights[c] += fArea / 3.0;
    fTotal += fArea;
  }

  // a set without a triangulation (or with holes) still gets weights that add up to the sphere
  if (fTotal <= 0.0)
  {
    for (double& fWeight : out_weights)
    {
      fWeight = 4.0 * s_fPi / plMath::Max(uiDirections, 1u);
    }
    return;
  }

  for (double& fWeight : out_weights)
  {
    fWeight *= 4.0 * s_fPi / fTotal;
  }
}

plUInt32 plAudioAmbisonicBinauralDesign::GetFilterLength(const plAudioHrtfSet& set, plUInt32 uiIrLength)
{
  const plUInt32 uiTaps = uiIrLength > 0 ? plMath::Min(uiIrLength, set.GetIrLength()) : set.GetIrLength();
  const double fNeeded = static_cast<double>(uiTaps) + set.GetMaxDelay() + ModellingDelay + 2.0;

  // the response, delayed, has to fit the stored filter before its fade-out (see DesignMagLs)
  plUInt32 uiLength = DefaultFilterLength;
  while (GetUsableLength(uiLength) < fNeeded)
  {
    uiLength *= 2;
  }
  return uiLength;
}

plResult plAudioAmbisonicBinauralDesign::DesignMagLs(const plAudioHrtfSet& set, plUInt32 uiOrder, plUInt32 uiOutputChannels, plAudioSoundFieldDecoder& out_decoder, plUInt32 uiFilterLength, plUInt32 uiIrLength)
{
  const plUInt32 uiTaps = uiIrLength > 0 ? plMath::Min(uiIrLength, set.GetIrLength()) : set.GetIrLength();

  if (!set.IsValid() || uiOrder == 0 || uiOrder > plAudioAmbisonics::MaxOrder || uiFilterLength < 128 || !plMath::IsPowerOf2(uiFilterLength))
    return PL_FAILURE;

  const plUInt32 uiChannels = plAudioAmbisonics::GetNumChannels(uiOrder);
  const plUInt32 uiDirections = set.GetNumDirections();
  if (uiDirections < 2 * uiChannels)
    return PL_FAILURE;

  const plUInt32 uiFft = 2 * uiFilterLength;
  const plUInt32 uiBins = uiFft / 2 + 1;
  const double fRate = static_cast<double>(set.GetSampleRate());
  // The fitted taps, after the ears' delays and the modelling delay, have to fit the stored filter before its fade-out
  // (the FFT is twice as long, so they fit it too). Only the fitted taps: a set may be longer than the Full tier uses.
  if (uiTaps + set.GetMaxDelay() + ModellingDelay + 2 > GetUsableLength(uiFilterLength))
    return PL_FAILURE;

  plDynamicArray<double> weights;
  ComputeDirectionWeights(set, weights);

  // the harmonics at every direction (listener space to the ambiX frame)
  plDynamicArray<double> y;
  y.SetCount(uiDirections * uiChannels);
  for (plUInt32 j = 0; j < uiDirections; ++j)
  {
    const plVec3 v = plAudioAmbisonics::ListenerSpaceToAmbiX(set.GetDirection(j).GetNormalized());
    plAudioAmbisonics::EncodeSn3d(uiOrder, v.x, v.y, v.z, y.GetData() + j * uiChannels);
  }

  // P = (Y^T W Y + lambda I)^-1 Y^T W, the weighted least-squares projection
  plDynamicArray<double> gram;
  gram.SetCount(uiChannels * uiChannels);
  plDynamicArray<double> projection;
  projection.SetCount(uiChannels * uiDirections);
  for (plUInt32 j = 0; j < uiDirections; ++j)
  {
    const double* pY = y.GetData() + j * uiChannels;
    for (plUInt32 a = 0; a < uiChannels; ++a)
    {
      projection[a * uiDirections + j] = weights[j] * pY[a];
      for (plUInt32 b = 0; b < uiChannels; ++b)
      {
        gram[a * uiChannels + b] += weights[j] * pY[a] * pY[b];
      }
    }
  }

  double fTrace = 0.0;
  for (plUInt32 a = 0; a < uiChannels; ++a)
  {
    fTrace += gram[a * uiChannels + a];
  }
  for (plUInt32 a = 0; a < uiChannels; ++a)
  {
    gram[a * uiChannels + a] += 1e-4 * fTrace / uiChannels;
  }

  if (!SolveSpd(gram, uiChannels, projection, uiDirections))
    return PL_FAILURE;

  // The fit runs on the responses less a shared delay: the modelling delay and the mean of the ears' delays. Above the
  // cutoff it keeps only magnitudes, with a phase carried on from the bin below, so any delay left in the fitted
  // responses would be lost there. The shared delay goes back onto every bin after the fit, which keeps the whole band
  // at the Full tier's mean onset; the ears' differences from that mean stay in the fit, below the cutoff.
  // The responses may also start after a lead-in of their own, the same for every direction and ear (a resampled set has
  // the resampler's half width, 32 frames at 96 kHz). That is part of the shared delay too: the lead-in is the earliest
  // frame at which any response reaches half its peak.
  double fSharedDelay = 0.0;
  {
    double fWeightSum = 0.0;
    for (plUInt32 j = 0; j < uiDirections; ++j)
    {
      fSharedDelay += weights[j] * (set.GetDelayLeft(j) + set.GetDelayRight(j));
      fWeightSum += 2.0 * weights[j];
    }
    fSharedDelay = fWeightSum > 0.0 ? fSharedDelay / fWeightSum : 0.0;
  }

  plUInt32 uiLeadIn = uiTaps;
  for (plUInt32 e = 0; e < 2; ++e)
  {
    for (plUInt32 j = 0; j < uiDirections; ++j)
    {
      const float* pIr = set.GetIr(j, e);
      float fPeak = 0.0f;
      for (plUInt32 t = 0; t < uiTaps; ++t)
        fPeak = plMath::Max(fPeak, plMath::Abs(pIr[t]));

      for (plUInt32 t = 0; t < uiLeadIn && fPeak > 0.0f; ++t)
      {
        if (plMath::Abs(pIr[t]) >= 0.5f * fPeak)
        {
          uiLeadIn = t;
          break;
        }
      }
    }
  }
  if (uiLeadIn == uiTaps)
    uiLeadIn = 0;

  // the complete responses: minimum-phase response, then the ear's delay less the mean as a linear phase
  plDynamicArray<Complex> responses; // [ear][direction][bin]
  responses.SetCount(2 * uiDirections * uiBins);
  plDynamicArray<Complex> scratch;
  scratch.SetCount(uiFft);

  for (plUInt32 e = 0; e < 2; ++e)
  {
    for (plUInt32 j = 0; j < uiDirections; ++j)
    {
      const float* pIr = set.GetIr(j, e);
      for (plUInt32 t = 0; t < uiFft; ++t)
      {
        scratch[t] = Complex(t < uiTaps ? pIr[t] : 0.0, 0.0);
      }
      Fft(scratch.GetData(), uiFft, false);

      const double fDelay = (e == 0 ? set.GetDelayLeft(j) : set.GetDelayRight(j)) - fSharedDelay - uiLeadIn;
      Complex* pOut = responses.GetData() + (e * uiDirections + j) * uiBins;
      for (plUInt32 k = 0; k < uiBins; ++k)
      {
        const double fPhase = -2.0 * s_fPi * k * fDelay / uiFft;
        pOut[k] = scratch[k] * Complex(std::cos(fPhase), std::sin(fPhase));
      }
    }
  }

  const double fCutoff = uiOrder * s_fSpeedOfSound / (2.0 * s_fPi * HeadRadius);
  const plUInt32 uiCutoffBin = static_cast<plUInt32>(std::ceil(fCutoff / fRate * uiFft));

  plDynamicArray<Complex> coefficients; // [ear][bin][channel]
  coefficients.SetCount(2 * uiBins * uiChannels);
  plDynamicArray<Complex> target;
  target.SetCount(uiDirections);

  for (plUInt32 e = 0; e < 2; ++e)
  {
    const Complex* pH = responses.GetData() + e * uiDirections * uiBins;
    for (plUInt32 k = 0; k < uiBins; ++k)
    {
      Complex* pA = coefficients.GetData() + (e * uiBins + k) * uiChannels;

      if (k < uiCutoffBin || k == 0)
      {
        for (plUInt32 j = 0; j < uiDirections; ++j)
        {
          target[j] = pH[j * uiBins + k];
        }
      }
      else
      {
        // magnitudes only, with the phase of the previous frequency's fit
        const Complex* pPrevious = pA - uiChannels;
        for (plUInt32 j = 0; j < uiDirections; ++j)
        {
          Complex estimate(0.0, 0.0);
          const double* pY = y.GetData() + j * uiChannels;
          for (plUInt32 n = 0; n < uiChannels; ++n)
          {
            estimate += pY[n] * pPrevious[n];
          }

          const Complex h = pH[j * uiBins + k];
          const double fPhase = std::abs(estimate) > 1e-12 ? std::arg(estimate) : std::arg(h);
          target[j] = std::polar(std::abs(h), fPhase);
        }
      }

      for (plUInt32 n = 0; n < uiChannels; ++n)
      {
        Complex sum(0.0, 0.0);
        const double* pP = projection.GetData() + n * uiDirections;
        for (plUInt32 j = 0; j < uiDirections; ++j)
        {
          sum += pP[j] * target[j];
        }
        pA[n] = sum;
      }
    }
  }

  // diffuse-field equalisation, the same for both ears so the level difference between them stays
  for (plUInt32 k = 0; k < uiBins; ++k)
  {
    double fTarget = 0.0;
    double fDecoded = 0.0;
    for (plUInt32 e = 0; e < 2; ++e)
    {
      const Complex* pH = responses.GetData() + e * uiDirections * uiBins;
      const Complex* pA = coefficients.GetData() + (e * uiBins + k) * uiChannels;
      for (plUInt32 j = 0; j < uiDirections; ++j)
      {
        Complex estimate(0.0, 0.0);
        const double* pY = y.GetData() + j * uiChannels;
        for (plUInt32 n = 0; n < uiChannels; ++n)
        {
          estimate += pY[n] * pA[n];
        }
        fTarget += weights[j] * std::norm(pH[j * uiBins + k]);
        fDecoded += weights[j] * std::norm(estimate);
      }
    }

    const double fGain = fDecoded > 1e-30 ? plMath::Clamp(std::sqrt(fTarget / fDecoded), 0.5, 2.0) : 1.0;

    // with the shared delay back on as a linear phase, the same for every bin
    const double fPhase = -2.0 * s_fPi * k * (fSharedDelay + uiLeadIn + ModellingDelay) / uiFft;
    const Complex scale = std::polar(fGain, fPhase);
    for (plUInt32 e = 0; e < 2; ++e)
    {
      Complex* pA = coefficients.GetData() + (e * uiBins + k) * uiChannels;
      for (plUInt32 n = 0; n < uiChannels; ++n)
      {
        pA[n] *= scale;
      }
    }
  }

  // back to filters, with the Full tier's level and a short fade at the end
  out_decoder = plAudioSoundFieldDecoder();
  out_decoder.m_uiOrder = uiOrder;
  out_decoder.m_uiOutputChannels = uiOutputChannels;
  out_decoder.m_uiFilterLength = uiFilterLength;
  out_decoder.m_fBinauralDelay = static_cast<float>(fSharedDelay + uiLeadIn + ModellingDelay);
  out_decoder.m_Filters.SetCount(uiChannels * 2 * uiFilterLength);
  plAudioAmbisonics::GetOrderWeights(plAudioAmbisonicWeighting::Basic, uiOrder, out_decoder.m_fOrderWeights);

  const double fLevel = static_cast<double>(set.GetLoudnessGain()) * plMaHrtfNode::PanLawGain / uiFft;
  const plUInt32 uiFade = uiFilterLength - GetUsableLength(uiFilterLength);

  for (plUInt32 n = 0; n < uiChannels; ++n)
  {
    for (plUInt32 e = 0; e < 2; ++e)
    {
      for (plUInt32 k = 0; k < uiBins; ++k)
      {
        Complex value = coefficients[(e * uiBins + k) * uiChannels + n];
        if (k == 0 || k == uiBins - 1)
        {
          value = Complex(value.real(), 0.0);
        }
        scratch[k] = value;
        if (k > 0 && k < uiBins - 1)
        {
          scratch[uiFft - k] = std::conj(value);
        }
      }
      Fft(scratch.GetData(), uiFft, true);

      float* pFilter = out_decoder.m_Filters.GetData() + (n * 2 + e) * uiFilterLength;
      for (plUInt32 t = 0; t < uiFilterLength; ++t)
      {
        double fWindow = 1.0;
        if (t >= uiFilterLength - uiFade)
        {
          const double x = static_cast<double>(t - (uiFilterLength - uiFade) + 1) / static_cast<double>(uiFade);
          fWindow = 0.5 * (1.0 + std::cos(s_fPi * x));
        }
        pFilter[t] = static_cast<float>(scratch[t].real() * fLevel * fWindow);
      }
    }
  }

  // The equalisation above holds per bin; the clamp, the cut to uiFilterLength and the fade lose a little of it. Over the
  // set's directions the field is brought to the Full tier's energy: the set's responses at its loudness and pan law.
  {
    const double fFullLevel = static_cast<double>(set.GetLoudnessGain()) * plMaHrtfNode::PanLawGain;
    double fTarget = 0.0;
    double fDecoded = 0.0;
    plDynamicArray<double> decoded;
    decoded.SetCount(uiFilterLength);

    for (plUInt32 j = 0; j < uiDirections; ++j)
    {
      const double* pY = y.GetData() + j * uiChannels;
      for (plUInt32 e = 0; e < 2; ++e)
      {
        const float* pIr = set.GetIr(j, e);
        for (plUInt32 t = 0; t < uiTaps; ++t)
        {
          fTarget += weights[j] * plMath::Square(fFullLevel * pIr[t]);
        }

        for (double& f : decoded)
          f = 0.0;
        for (plUInt32 n = 0; n < uiChannels; ++n)
        {
          const float* pFilter = out_decoder.m_Filters.GetData() + (n * 2 + e) * uiFilterLength;
          for (plUInt32 t = 0; t < uiFilterLength; ++t)
          {
            decoded[t] += pY[n] * pFilter[t];
          }
        }
        for (double f : decoded)
        {
          fDecoded += weights[j] * f * f;
        }
      }
    }

    if (fDecoded <= 1e-30)
      return PL_FAILURE;

    const float fScale = static_cast<float>(plMath::Clamp(std::sqrt(fTarget / fDecoded), 0.5, 2.0));
    for (float& f : out_decoder.m_Filters)
    {
      f *= fScale;
    }
  }

  // The order weights, against which an encoder's spread keeps a voice's level: how much of each order reaches the ears.
  // Averaged over all directions a voice's encoding gives each SN3D channel of order l the energy 1 / (2l + 1), so order
  // l brings E_l = sum of its channels' filter energy / (2l + 1) to the ears, and GetSpreadWeights() counts it as
  // (2l + 1) w_l^2. A set that is the same from every direction is decoded by W alone, and its other orders weigh 0, so
  // a spread voice keeps its level instead of having W raised to make up for orders that bring nothing.
  {
    double fOrderEnergy[plAudioAmbisonics::MaxOrder + 1] = {};
    for (plUInt32 n = 0; n < uiChannels; ++n)
    {
      const plUInt32 l = plAudioAmbisonics::GetOrderOfChannel(n);
      const float* pFilters = out_decoder.m_Filters.GetData() + n * 2 * uiFilterLength;
      for (plUInt32 t = 0; t < 2 * uiFilterLength; ++t)
      {
        fOrderEnergy[l] += static_cast<double>(pFilters[t]) * pFilters[t];
      }
    }

    if (fOrderEnergy[0] > 1e-30)
    {
      for (plUInt32 l = 0; l <= uiOrder; ++l)
      {
        const double fMultiplicity = 2.0 * l + 1.0;
        out_decoder.m_fOrderWeights[l] = static_cast<float>(std::sqrt((fOrderEnergy[l] / fMultiplicity) / fMultiplicity) / std::sqrt(fOrderEnergy[0]));
      }
    }
  }

  return PL_SUCCESS;
}
