#pragma once

#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

#include <Foundation/Types/ArrayPtr.h>

struct PFFFT_Setup;

/// \brief A float buffer aligned for the SIMD paths of plAudioFft, allocated from the aligned allocator.
///
/// Move-only. The contents are zeroed when the buffer is allocated.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioFftBuffer
{
public:
  plAudioFftBuffer() = default;
  explicit plAudioFftBuffer(plUInt32 uiCount);
  ~plAudioFftBuffer();

  plAudioFftBuffer(plAudioFftBuffer&& other);
  plAudioFftBuffer& operator=(plAudioFftBuffer&& other);

  plAudioFftBuffer(const plAudioFftBuffer&) = delete;
  plAudioFftBuffer& operator=(const plAudioFftBuffer&) = delete;

  /// \brief Frees the old contents and allocates uiCount zeroed floats; 0 frees only.
  void Allocate(plUInt32 uiCount);
  void Clear();

  float* GetData() { return m_pData; }
  const float* GetData() const { return m_pData; }
  plUInt32 GetCount() const { return m_uiCount; }
  plArrayPtr<float> GetArrayPtr() { return plArrayPtr<float>(m_pData, m_uiCount); }

private:
  float* m_pData = nullptr;
  plUInt32 m_uiCount = 0;
};

/// \brief A real single-precision FFT of a fixed size (PFFFT).
///
/// The size must be 32 or larger and of the form 2^a * 3^b * 5^c with a >= 5; IsSupportedSize() checks it. All
/// pointers must have the alignment plAudioFftBuffer gives.
///
/// The spectrum is kept in PFFFT's internal order, which is only meaningful to MultiplyAccumulate() and Inverse(): it
/// is the cheapest layout for convolution. Neither direction scales, so Inverse(Forward(x)) = size * x.
///
/// Configure() allocates; the transforms do not. One instance is not safe to use from two threads at once, because the
/// transforms share its work buffer.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioFft
{
public:
  plAudioFft();
  ~plAudioFft();

  plAudioFft(const plAudioFft&) = delete;
  plAudioFft& operator=(const plAudioFft&) = delete;

  static bool IsSupportedSize(plUInt32 uiSize);

  /// \brief Prepares transforms of uiSize real samples. Fails for an unsupported size.
  plResult Configure(plUInt32 uiSize);

  bool IsConfigured() const { return m_pSetup != nullptr; }
  plUInt32 GetSize() const { return m_uiSize; }

  /// \brief GetSize() real samples to a GetSize() float spectrum (internal order). The pointers may be equal.
  void Forward(const float* pTime, float* pSpectrum);

  /// \brief A GetSize() float spectrum (internal order) back to GetSize() real samples, unscaled. The pointers may be
  /// equal.
  void Inverse(const float* pSpectrum, float* pTime);

  /// \brief pAccumulator += pA * pB * fScale, as complex spectra in internal order.
  void MultiplyAccumulate(const float* pA, const float* pB, float* pAccumulator, float fScale) const;

private:
  void Release();

  PFFFT_Setup* m_pSetup = nullptr;
  plUInt32 m_uiSize = 0;
  plAudioFftBuffer m_Work;
};
