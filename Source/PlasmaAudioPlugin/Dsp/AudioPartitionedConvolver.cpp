#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <PlasmaAudioPlugin/Dsp/AudioPartitionedConvolver.h>

plAudioPartitionedConvolver::plAudioPartitionedConvolver() = default;
plAudioPartitionedConvolver::~plAudioPartitionedConvolver() = default;

plResult plAudioPartitionedConvolver::Configure(plUInt32 uiBlockSize, plUInt32 uiMaxResponseLength, plUInt32 uiNumOutputs)
{
  m_uiBlockSize = 0;
  m_uiFftSize = 0;
  m_uiNumPartitions = 0;
  m_uiNumOutputs = 0;

  if (uiBlockSize == 0 || (uiBlockSize % 16) != 0 || uiNumOutputs == 0 || uiNumOutputs > MaxOutputs)
    return PL_FAILURE;

  // overlap-save: a block of new input after a block of history, against a response partition padded to the same size
  if (m_Fft.Configure(uiBlockSize * 2).Failed())
    return PL_FAILURE;

  m_uiBlockSize = uiBlockSize;
  m_uiFftSize = uiBlockSize * 2;
  m_uiNumPartitions = plMath::Max(1u, (uiMaxResponseLength + uiBlockSize - 1) / uiBlockSize);
  m_uiNumOutputs = uiNumOutputs;

  m_ResponseSpectra.Allocate(2 * m_uiNumOutputs * m_uiNumPartitions * m_uiFftSize);
  m_InputSpectra.Allocate(m_uiNumPartitions * m_uiFftSize);
  m_InputWindow.Allocate(m_uiFftSize);
  m_Scratch.Allocate(m_uiFftSize);
  m_Scratch2.Allocate(m_uiFftSize);
  m_InFifo.Allocate(m_uiBlockSize);
  m_OutFifo.Allocate(m_uiNumOutputs * m_uiBlockSize);

  m_uiActiveSet = 0;
  m_bCrossfadePending = false;
  m_uiNewestInput = 0;
  m_uiFifoPos = 0;
  return PL_SUCCESS;
}

float* plAudioPartitionedConvolver::GetResponseSpectrum(plUInt32 uiSet, plUInt32 uiOutput, plUInt32 uiPartition)
{
  return m_ResponseSpectra.GetData() + ((uiSet * m_uiNumOutputs + uiOutput) * m_uiNumPartitions + uiPartition) * m_uiFftSize;
}

void plAudioPartitionedConvolver::SetImpulseResponses(const float* const* pResponses, plUInt32 uiLength, bool bCrossfade)
{
  PL_ASSERT_DEV(IsConfigured(), "plAudioPartitionedConvolver is not configured");

  // a crossfade writes the set that is not heard; without one, the heard set is replaced and a pending fade is dropped
  const plUInt32 uiSet = bCrossfade ? 1 - m_uiActiveSet : m_uiActiveSet;
  m_bCrossfadePending = bCrossfade;

  const plUInt32 uiLength2 = plMath::Min(uiLength, GetMaxResponseLength());
  float* pTime = m_Scratch.GetData();

  for (plUInt32 uiOutput = 0; uiOutput < m_uiNumOutputs; ++uiOutput)
  {
    for (plUInt32 uiPartition = 0; uiPartition < m_uiNumPartitions; ++uiPartition)
    {
      const plUInt32 uiStart = uiPartition * m_uiBlockSize;
      const plUInt32 uiCount = uiStart < uiLength2 ? plMath::Min(m_uiBlockSize, uiLength2 - uiStart) : 0;

      // the partition in the first half, zeros after it, so the circular convolution of the window is linear in its
      // second half
      plMemoryUtils::ZeroFill(pTime, m_uiFftSize);
      if (uiCount > 0)
      {
        plMemoryUtils::Copy(pTime, pResponses[uiOutput] + uiStart, uiCount);
      }

      m_Fft.Forward(pTime, GetResponseSpectrum(uiSet, uiOutput, uiPartition));
    }
  }
}

void plAudioPartitionedConvolver::ConvolveSet(plUInt32 uiSet, plUInt32 uiOutput, float* pTimeOut)
{
  // the product of the newest input spectrum with partition 0, the one before it with partition 1, and so on
  plMemoryUtils::ZeroFill(pTimeOut, m_uiFftSize);
  const float fScale = 1.0f / static_cast<float>(m_uiFftSize);

  for (plUInt32 uiPartition = 0; uiPartition < m_uiNumPartitions; ++uiPartition)
  {
    const plUInt32 uiInput = (m_uiNewestInput + m_uiNumPartitions - uiPartition) % m_uiNumPartitions;
    m_Fft.MultiplyAccumulate(m_InputSpectra.GetData() + uiInput * m_uiFftSize, GetResponseSpectrum(uiSet, uiOutput, uiPartition), pTimeOut, fScale);
  }

  m_Fft.Inverse(pTimeOut, pTimeOut);
}

void plAudioPartitionedConvolver::ProcessBlock(const float* pInput, float* const* pOutputs)
{
  PL_ASSERT_DEBUG(IsConfigured(), "plAudioPartitionedConvolver is not configured");

  const plUInt32 uiBlock = m_uiBlockSize;
  float* pWindow = m_InputWindow.GetData();

  // slide the window by one block and transform it into the newest slot of the input ring
  plMemoryUtils::Copy(pWindow, pWindow + uiBlock, uiBlock);
  plMemoryUtils::Copy(pWindow + uiBlock, pInput, uiBlock);

  m_uiNewestInput = (m_uiNewestInput + 1) % m_uiNumPartitions;
  m_Fft.Forward(pWindow, m_InputSpectra.GetData() + m_uiNewestInput * m_uiFftSize);

  for (plUInt32 uiOutput = 0; uiOutput < m_uiNumOutputs; ++uiOutput)
  {
    float* pOut = pOutputs[uiOutput];
    float* pOld = m_Scratch.GetData();
    ConvolveSet(m_uiActiveSet, uiOutput, pOld);

    if (!m_bCrossfadePending)
    {
      plMemoryUtils::Copy(pOut, pOld + uiBlock, uiBlock);
      continue;
    }

    float* pNew = m_Scratch2.GetData();
    ConvolveSet(1 - m_uiActiveSet, uiOutput, pNew);

    // linear fade that ends on the new response, so the next block continues it without a step
    const float fStep = 1.0f / static_cast<float>(uiBlock);
    for (plUInt32 i = 0; i < uiBlock; ++i)
    {
      const float fNew = static_cast<float>(i + 1) * fStep;
      pOut[i] = pOld[uiBlock + i] + (pNew[uiBlock + i] - pOld[uiBlock + i]) * fNew;
    }
  }

  if (m_bCrossfadePending)
  {
    m_uiActiveSet = 1 - m_uiActiveSet;
    m_bCrossfadePending = false;
  }
}

void plAudioPartitionedConvolver::Process(const float* pInput, float* const* pOutputs, plUInt32 uiFrames)
{
  PL_ASSERT_DEBUG(IsConfigured(), "plAudioPartitionedConvolver is not configured");

  float* pFifoOutputs[MaxOutputs];
  for (plUInt32 uiOutput = 0; uiOutput < m_uiNumOutputs; ++uiOutput)
  {
    pFifoOutputs[uiOutput] = m_OutFifo.GetData() + uiOutput * m_uiBlockSize;
  }

  plUInt32 uiDone = 0;
  while (uiDone < uiFrames)
  {
    const plUInt32 uiCount = plMath::Min(m_uiBlockSize - m_uiFifoPos, uiFrames - uiDone);

    // the input is taken before the output is written, so the input may be one of the outputs
    plMemoryUtils::Copy(m_InFifo.GetData() + m_uiFifoPos, pInput + uiDone, uiCount);
    for (plUInt32 uiOutput = 0; uiOutput < m_uiNumOutputs; ++uiOutput)
    {
      plMemoryUtils::Copy(pOutputs[uiOutput] + uiDone, pFifoOutputs[uiOutput] + m_uiFifoPos, uiCount);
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

void plAudioPartitionedConvolver::Reset()
{
  m_InputSpectra.Clear();
  m_InputWindow.Clear();
  m_InFifo.Clear();
  m_OutFifo.Clear();
  m_uiNewestInput = 0;
  m_uiFifoPos = 0;

  // nothing is ringing any more, so a pending fade has nothing to fade from
  if (m_bCrossfadePending)
  {
    m_uiActiveSet = 1 - m_uiActiveSet;
    m_bCrossfadePending = false;
  }
}
