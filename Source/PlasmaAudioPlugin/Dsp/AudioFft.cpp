#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <PlasmaAudioPlugin/Dsp/AudioFft.h>

#include <pffft.h>

namespace
{
  // PFFFT's SIMD paths load and store 4 floats at a time
  constexpr size_t s_uiFftAlignment = 16;
} // namespace

plAudioFftBuffer::plAudioFftBuffer(plUInt32 uiCount)
{
  Allocate(uiCount);
}

plAudioFftBuffer::~plAudioFftBuffer()
{
  Allocate(0);
}

plAudioFftBuffer::plAudioFftBuffer(plAudioFftBuffer&& other)
{
  *this = std::move(other);
}

plAudioFftBuffer& plAudioFftBuffer::operator=(plAudioFftBuffer&& other)
{
  if (this != &other)
  {
    Allocate(0);
    m_pData = other.m_pData;
    m_uiCount = other.m_uiCount;
    other.m_pData = nullptr;
    other.m_uiCount = 0;
  }
  return *this;
}

void plAudioFftBuffer::Allocate(plUInt32 uiCount)
{
  if (m_pData != nullptr)
  {
    plFoundation::GetAlignedAllocator()->Deallocate(m_pData);
    m_pData = nullptr;
    m_uiCount = 0;
  }

  if (uiCount == 0)
    return;

  m_pData = static_cast<float*>(plFoundation::GetAlignedAllocator()->Allocate(uiCount * sizeof(float), s_uiFftAlignment));
  m_uiCount = uiCount;
  Clear();
}

void plAudioFftBuffer::Clear()
{
  if (m_pData != nullptr)
  {
    plMemoryUtils::ZeroFill(m_pData, m_uiCount);
  }
}

plAudioFft::plAudioFft() = default;

plAudioFft::~plAudioFft()
{
  Release();
}

bool plAudioFft::IsSupportedSize(plUInt32 uiSize)
{
  if (uiSize < 32 || (uiSize % 32) != 0)
    return false;

  plUInt32 uiRest = uiSize;
  for (plUInt32 uiFactor : {2u, 3u, 5u})
  {
    while (uiRest % uiFactor == 0)
      uiRest /= uiFactor;
  }
  return uiRest == 1;
}

plResult plAudioFft::Configure(plUInt32 uiSize)
{
  Release();

  if (!IsSupportedSize(uiSize))
    return PL_FAILURE;

  m_pSetup = pffft_new_setup(static_cast<int>(uiSize), PFFFT_REAL);
  if (m_pSetup == nullptr)
    return PL_FAILURE;

  m_uiSize = uiSize;
  m_Work.Allocate(uiSize);
  return PL_SUCCESS;
}

void plAudioFft::Forward(const float* pTime, float* pSpectrum)
{
  PL_ASSERT_DEBUG(IsConfigured(), "plAudioFft is not configured");
  pffft_transform(m_pSetup, pTime, pSpectrum, m_Work.GetData(), PFFFT_FORWARD);
}

void plAudioFft::Inverse(const float* pSpectrum, float* pTime)
{
  PL_ASSERT_DEBUG(IsConfigured(), "plAudioFft is not configured");
  pffft_transform(m_pSetup, pSpectrum, pTime, m_Work.GetData(), PFFFT_BACKWARD);
}

void plAudioFft::MultiplyAccumulate(const float* pA, const float* pB, float* pAccumulator, float fScale) const
{
  PL_ASSERT_DEBUG(IsConfigured(), "plAudioFft is not configured");
  pffft_zconvolve_accumulate(m_pSetup, pA, pB, pAccumulator, fScale);
}

void plAudioFft::Release()
{
  if (m_pSetup != nullptr)
  {
    pffft_destroy_setup(m_pSetup);
    m_pSetup = nullptr;
  }

  m_uiSize = 0;
  m_Work.Allocate(0);
}
