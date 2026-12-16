#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <PlasmaAudioPlugin/Dsp/AudioMimoConvolver.h>

plAudioMimoConvolver::plAudioMimoConvolver() = default;
plAudioMimoConvolver::~plAudioMimoConvolver() = default;

plResult plAudioMimoConvolver::Configure(plUInt32 uiBlockSize, plUInt32 uiMaxFilterLength, plUInt32 uiInputs, plUInt32 uiOutputs)
{
  m_uiBlockSize = 0;

  if (uiBlockSize == 0 || (uiBlockSize % 16) != 0 || uiInputs == 0 || uiInputs > MaxInputs || uiOutputs == 0 || uiOutputs > MaxOutputs)
    return PL_FAILURE;

  if (m_Fft.Configure(uiBlockSize * 2).Failed())
    return PL_FAILURE;

  m_uiFftSize = uiBlockSize * 2;
  m_uiNumPartitions = plMath::Max(1u, (uiMaxFilterLength + uiBlockSize - 1) / uiBlockSize);
  m_uiNumInputs = uiInputs;
  m_uiNumOutputs = uiOutputs;

  m_FilterSpectra.Allocate(uiInputs * uiOutputs * m_uiNumPartitions * m_uiFftSize);
  m_InputSpectra.Allocate(uiInputs * m_uiNumPartitions * m_uiFftSize);
  m_InputWindows.Allocate(uiInputs * m_uiFftSize);
  m_Accumulator.Allocate(m_uiFftSize);
  m_InFifo.Allocate(uiBlockSize * uiInputs);
  m_OutFifo.Allocate(uiBlockSize * uiOutputs);

  m_uiNewest = 0;
  m_uiFifoPos = 0;
  m_uiBlockSize = uiBlockSize;
  return PL_SUCCESS;
}

float* plAudioMimoConvolver::GetFilterSpectrum(plUInt32 uiInput, plUInt32 uiOutput, plUInt32 uiPartition)
{
  return m_FilterSpectra.GetData() + ((uiInput * m_uiNumOutputs + uiOutput) * m_uiNumPartitions + uiPartition) * m_uiFftSize;
}

void plAudioMimoConvolver::SetFilters(const float* const* pFilters, plUInt32 uiLength)
{
  PL_ASSERT_DEV(IsConfigured(), "plAudioMimoConvolver is not configured");

  const plUInt32 uiUsed = plMath::Min(uiLength, m_uiNumPartitions * m_uiBlockSize);
  float* pTime = m_Accumulator.GetData();

  for (plUInt32 i = 0; i < m_uiNumInputs; ++i)
  {
    for (plUInt32 o = 0; o < m_uiNumOutputs; ++o)
    {
      const float* pFilter = pFilters[i * m_uiNumOutputs + o];
      for (plUInt32 p = 0; p < m_uiNumPartitions; ++p)
      {
        const plUInt32 uiStart = p * m_uiBlockSize;
        const plUInt32 uiCount = uiStart < uiUsed ? plMath::Min(m_uiBlockSize, uiUsed - uiStart) : 0;

        // the partition in the first half, zeros after it: the second half of each window's circular convolution is
        // the linear one
        plMemoryUtils::ZeroFill(pTime, m_uiFftSize);
        if (uiCount > 0 && pFilter != nullptr)
        {
          plMemoryUtils::Copy(pTime, pFilter + uiStart, uiCount);
        }
        m_Fft.Forward(pTime, GetFilterSpectrum(i, o, p));
      }
    }
  }

  m_Accumulator.Clear();
}

void plAudioMimoConvolver::ProcessBlock(const float* pInterleaved, float* const* pOutputs)
{
  PL_ASSERT_DEBUG(IsConfigured(), "plAudioMimoConvolver is not configured");

  const plUInt32 uiBlock = m_uiBlockSize;
  const plUInt32 uiInputs = m_uiNumInputs;
  m_uiNewest = (m_uiNewest + 1) % m_uiNumPartitions;

  // slide every input's window by one block and transform it into the newest slot of its ring
  for (plUInt32 i = 0; i < uiInputs; ++i)
  {
    float* pWindow = m_InputWindows.GetData() + i * m_uiFftSize;
    plMemoryUtils::Copy(pWindow, pWindow + uiBlock, uiBlock);
    for (plUInt32 f = 0; f < uiBlock; ++f)
    {
      pWindow[uiBlock + f] = pInterleaved[f * uiInputs + i];
    }

    m_Fft.Forward(pWindow, m_InputSpectra.GetData() + (i * m_uiNumPartitions + m_uiNewest) * m_uiFftSize);
  }

  const float fScale = 1.0f / static_cast<float>(m_uiFftSize);
  float* pAccumulator = m_Accumulator.GetData();

  for (plUInt32 o = 0; o < m_uiNumOutputs; ++o)
  {
    plMemoryUtils::ZeroFill(pAccumulator, m_uiFftSize);
    for (plUInt32 i = 0; i < uiInputs; ++i)
    {
      for (plUInt32 p = 0; p < m_uiNumPartitions; ++p)
      {
        const plUInt32 uiSlot = (m_uiNewest + m_uiNumPartitions - p) % m_uiNumPartitions;
        m_Fft.MultiplyAccumulate(m_InputSpectra.GetData() + (i * m_uiNumPartitions + uiSlot) * m_uiFftSize, GetFilterSpectrum(i, o, p), pAccumulator, fScale);
      }
    }

    m_Fft.Inverse(pAccumulator, pAccumulator);
    plMemoryUtils::Copy(pOutputs[o], pAccumulator + uiBlock, uiBlock);
  }
}

void plAudioMimoConvolver::Process(const float* pInterleaved, float* const* pOutputs, plUInt32 uiFrames)
{
  PL_ASSERT_DEBUG(IsConfigured(), "plAudioMimoConvolver is not configured");

  float* pFifoOutputs[MaxOutputs];
  for (plUInt32 o = 0; o < m_uiNumOutputs; ++o)
  {
    pFifoOutputs[o] = m_OutFifo.GetData() + o * m_uiBlockSize;
  }

  plUInt32 uiDone = 0;
  while (uiDone < uiFrames)
  {
    const plUInt32 uiCount = plMath::Min(m_uiBlockSize - m_uiFifoPos, uiFrames - uiDone);

    plMemoryUtils::Copy(m_InFifo.GetData() + m_uiFifoPos * m_uiNumInputs, pInterleaved + uiDone * m_uiNumInputs, uiCount * m_uiNumInputs);
    for (plUInt32 o = 0; o < m_uiNumOutputs; ++o)
    {
      plMemoryUtils::Copy(pOutputs[o] + uiDone, pFifoOutputs[o] + m_uiFifoPos, uiCount);
    }

    m_uiFifoPos += uiCount;
    uiDone += uiCount;

    if (m_uiFifoPos == m_uiBlockSize)
    {
      ProcessBlock(m_InFifo.GetData(), pFifoOutputs);
      m_uiFifoPos = 0;
    }
  }
}

void plAudioMimoConvolver::Reset()
{
  m_InputSpectra.Clear();
  m_InputWindows.Clear();
  m_InFifo.Clear();
  m_OutFifo.Clear();
  m_uiNewest = 0;
  m_uiFifoPos = 0;
}
