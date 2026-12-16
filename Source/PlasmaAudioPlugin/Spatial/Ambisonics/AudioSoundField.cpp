#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/Logging/Log.h>
#include <Foundation/Time/Time.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicDecoderDesign.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioSoundField.h>

namespace
{
  bool IsSilent(const float* pSamples, plUInt32 uiCount)
  {
    for (plUInt32 i = 0; i < uiCount; ++i)
    {
      if (pSamples[i] != 0.0f)
        return false;
    }
    return true;
  }

  void DecodeMatrix(const plMaSoundFieldNode* pField, const float* pIn, float* pOut, plUInt32 uiFrames)
  {
    const plUInt32 uiIn = pField->m_uiInputChannels;
    const plUInt32 uiOut = pField->m_uiOutputChannels;
    const float* pMatrix = pField->m_pMatrix;

    for (plUInt32 f = 0; f < uiFrames; ++f)
    {
      const float* pFrameIn = pIn + f * uiIn;
      float* pFrameOut = pOut + f * uiOut;
      for (plUInt32 k = 0; k < uiOut; ++k)
      {
        const float* pRow = pMatrix + k * uiIn;
        float fSum = 0.0f;
        for (plUInt32 n = 0; n < uiIn; ++n)
        {
          fSum += pRow[n] * pFrameIn[n];
        }
        pFrameOut[k] = fSum;
      }
    }
  }

  void DecodeBinaural(plMaSoundFieldNode* pField, const float* pIn, float* pOut, plUInt32 uiFrames)
  {
    const plUInt32 uiIn = pField->m_uiInputChannels;
    const plUInt32 uiOut = pField->m_uiOutputChannels;
    float* pEars[2] = {pField->m_Scratch.GetData(), pField->m_Scratch.GetData() + plAudioSoundFieldManager::ScratchFrames};

    plUInt32 uiDone = 0;
    while (uiDone < uiFrames)
    {
      const plUInt32 n = plMath::Min(uiFrames - uiDone, plAudioSoundFieldManager::ScratchFrames);
      pField->m_Convolver.Process(pIn + uiDone * uiIn, pEars, n);

      for (plUInt32 f = 0; f < n; ++f)
      {
        float* pFrame = pOut + (uiDone + f) * uiOut;
        if (uiOut == 1)
        {
          pFrame[0] = 0.5f * (pEars[0][f] + pEars[1][f]);
          continue;
        }

        pFrame[0] = pEars[0][f];
        pFrame[1] = pEars[1][f];
        for (plUInt32 c = 2; c < uiOut; ++c)
        {
          pFrame[c] = 0.0f;
        }
      }

      uiDone += n;
    }
  }

  /// The profiler's covariance: sums the upper triangle of x x^T over the frames, and hands the sum over on request.
  void AccumulateCovariance(plMaSoundFieldNode* pField, const float* pIn, plUInt32 uiFrames, bool bSilent)
  {
    const plUInt32 uiIn = pField->m_uiInputChannels;

    if (!bSilent)
    {
      for (plUInt32 f = 0; f < uiFrames; ++f)
      {
        const float* pFrame = pIn + f * uiIn;
        for (plUInt32 r = 0; r < uiIn; ++r)
        {
          float* pRow = pField->m_Covariance + r * uiIn;
          const float fR = pFrame[r];
          for (plUInt32 c = r; c < uiIn; ++c)
          {
            pRow[c] += fR * pFrame[c];
          }
        }
      }
    }

    pField->m_uiCovarianceFrames += uiFrames;

    if (pField->m_uiCovarianceState.load(std::memory_order_acquire) == plMaSoundFieldNode::Requested)
    {
      plMemoryUtils::Copy(pField->m_PublishedCovariance, pField->m_Covariance, uiIn * uiIn);
      pField->m_uiPublishedFrames = pField->m_uiCovarianceFrames;
      plMemoryUtils::ZeroFill(pField->m_Covariance, uiIn * uiIn);
      pField->m_uiCovarianceFrames = 0;
      pField->m_uiCovarianceState.store(plMaSoundFieldNode::Published, std::memory_order_release);
    }
  }

  void plMaSoundFieldNodeProcess(ma_node* pNodeBase, const float** ppFramesIn, ma_uint32* pFrameCountIn, float** ppFramesOut, ma_uint32* pFrameCountOut)
  {
    // continuous processing: the input holds *pFrameCountOut frames, silence where no voice wrote
    PL_IGNORE_UNUSED(pFrameCountIn);
    auto* pField = reinterpret_cast<plMaSoundFieldNode*>(pNodeBase);
    const plUInt32 uiFrames = *pFrameCountOut;
    const float* pIn = ppFramesIn[0];
    float* pOut = ppFramesOut[0];

    const plTime tStart = plTime::Now();

    // A silent input needs no decode once the silence already decoded covers the ring: the count from before this
    // callback decides, so a callback that starts inside the tail still decodes all of it, whatever its length.
    const bool bSilent = IsSilent(pIn, uiFrames * pField->m_uiInputChannels);
    const bool bIdle = bSilent && pField->m_uiSilentFrames >= pField->m_uiRingFrames;
    if (bSilent)
    {
      pField->m_uiSilentFrames = plMath::Min(pField->m_uiSilentFrames + uiFrames, 0x7FFFFFFFu);
    }
    else
    {
      // Waking from idle: the skipped decodes would have run the convolver's history out to zeros, but it still holds the
      // blocks from before the silence, which would play again now. Silence is what it must hold, so it is cleared.
      if (pField->m_bIdle.load(std::memory_order_relaxed) && pField->m_pMatrix == nullptr)
      {
        pField->m_Convolver.Reset();
      }
      pField->m_uiSilentFrames = 0;
    }

    if (pField->m_pOwner->m_bProfiling.load(std::memory_order_relaxed))
    {
      AccumulateCovariance(pField, pIn, uiFrames, bSilent);
    }

    pField->m_bIdle.store(bIdle, std::memory_order_relaxed);

    if (bIdle)
    {
      plMemoryUtils::ZeroFill(pOut, uiFrames * pField->m_uiOutputChannels);
    }
    else if (pField->m_pMatrix != nullptr)
    {
      DecodeMatrix(pField, pIn, pOut, uiFrames);
    }
    else
    {
      DecodeBinaural(pField, pIn, pOut, uiFrames);
    }

    pField->m_pOwner->m_uiCostNanoseconds.fetch_add(static_cast<plUInt64>((plTime::Now() - tStart).GetNanoseconds()), std::memory_order_relaxed);
    pField->m_uiCallbacks.fetch_add(1, std::memory_order_release);
  }

  // Processed every period, also while no voice feeds it (miniaudio then hands over silence): otherwise a field whose
  // last voice has gone is never run again, never rings out or goes idle, and plays its frozen tail when a voice comes back.
  ma_node_vtable g_plMaSoundFieldNodeVTable = {plMaSoundFieldNodeProcess, nullptr, 1, 1, MA_NODE_FLAG_CONTINUOUS_PROCESSING};

  /// Whether the field's output still goes to pBusInput. Attachments change only on the update thread, under the
  /// manager's mutex or in a mixer rebuild, so a plain read is enough here.
  bool IsAttachedTo(const plMaSoundFieldNode& field, const ma_node* pBusInput)
  {
    return pBusInput != nullptr && field.m_Base.pOutputBuses[0].pInputNode == pBusInput;
  }
} // namespace

plResult plAudioSoundFieldDecoder::MakeSpeakerDecoder(ma_engine* pEngine, plUInt32 uiOrder, plAudioSoundFieldDecoder& out_decoder)
{
  if (pEngine == nullptr)
    return PL_FAILURE;

  const plUInt32 uiChannels = ma_engine_get_channels(pEngine);
  if (uiChannels == 0 || uiChannels > MA_MAX_CHANNELS)
    return PL_FAILURE;

  ma_channel channelMap[MA_MAX_CHANNELS];
  if (const ma_device* pDevice = ma_engine_get_device(pEngine))
  {
    plMemoryUtils::Copy(channelMap, pDevice->playback.channelMap, uiChannels);
  }
  else
  {
    ma_channel_map_init_standard(ma_standard_channel_map_default, channelMap, MA_MAX_CHANNELS, uiChannels);
  }

  plAudioAmbisonicSpeakerLayout layout;
  plAudioAmbisonicDecoderDesign::MakeLayout(channelMap, uiChannels, layout);
  const double fPanningEnergy = plAudioAmbisonicDecoderDesign::ComputePanningEnergy(channelMap, uiChannels);

  plAudioAmbisonicDecoderMatrix matrix;
  PL_SUCCEED_OR_RETURN(plAudioAmbisonicDecoderDesign::DesignAllRad(uiOrder, layout, plAudioAmbisonicWeighting::MaxRe, fPanningEnergy, matrix));

  out_decoder = plAudioSoundFieldDecoder();
  out_decoder.m_uiOrder = matrix.m_uiOrder;
  out_decoder.m_uiOutputChannels = uiChannels;
  out_decoder.m_Matrix = std::move(matrix.m_Matrix);

  // The order weights, against which an encoder's spread keeps a voice's level: how much of each order reaches the
  // speakers, measured from the finished matrix (GetDecoderOrderWeights). A few speakers reproduce the higher orders
  // only in part, so their nominal max-rE weights would have the spread raise W too far: up to 7 dB on stereo at 360
  // degrees. An order the matrix does not decode (a mono output keeps W only) weighs 0.
  const plUInt32 uiAmbiChannels = plAudioAmbisonics::GetNumChannels(out_decoder.m_uiOrder);
  double fOrderEnergy[plAudioAmbisonics::MaxOrder + 1] = {};
  for (plUInt32 k = 0; k < uiChannels; ++k)
  {
    for (plUInt32 c = 0; c < uiAmbiChannels; ++c)
    {
      const double fCoefficient = out_decoder.m_Matrix[k * uiAmbiChannels + c];
      fOrderEnergy[plAudioAmbisonics::GetOrderOfChannel(c)] += fCoefficient * fCoefficient;
    }
  }
  plAudioAmbisonics::GetDecoderOrderWeights(out_decoder.m_uiOrder, fOrderEnergy, out_decoder.m_fOrderWeights);

  return PL_SUCCESS;
}

plAudioSoundFieldManager::plAudioSoundFieldManager() = default;

plAudioSoundFieldManager::~plAudioSoundFieldManager()
{
  Shutdown();
}

plResult plAudioSoundFieldManager::Prepare(ma_engine* pEngine, plAudioSoundFieldDecoder&& decoder, plUInt32 uiPoolSize)
{
  PL_LOCK(m_Mutex);

  for (const auto& pField : m_Fields)
  {
    PL_ASSERT_DEV(pField->m_uiRefCount == 0, "Sound fields must not be in use while the manager is prepared.");
  }

  ShutdownLocked();
  m_Fields.Clear();
  m_pEngine = nullptr;

  if (pEngine == nullptr || decoder.m_uiOrder > plAudioAmbisonics::MaxOrder || decoder.m_uiOutputChannels == 0 || decoder.m_uiOutputChannels != ma_engine_get_channels(pEngine))
    return PL_FAILURE;

  const plUInt32 uiChannels = decoder.GetNumChannels();
  if (!decoder.IsBinaural() && decoder.m_Matrix.GetCount() != uiChannels * decoder.m_uiOutputChannels)
    return PL_FAILURE;
  if (decoder.IsBinaural() && decoder.m_Filters.GetCount() != uiChannels * 2 * decoder.m_uiFilterLength)
    return PL_FAILURE;

  m_Decoder = std::move(decoder);

  m_uiConfigChannels[0] = uiChannels;
  m_uiConfigChannels[1] = m_Decoder.m_uiOutputChannels;
  m_NodeConfig = ma_node_config_init();
  m_NodeConfig.vtable = &g_plMaSoundFieldNodeVTable;
  m_NodeConfig.pInputChannels = &m_uiConfigChannels[0];
  m_NodeConfig.pOutputChannels = &m_uiConfigChannels[1];

  m_uiHeapBytes = 0;
  if (ma_node_get_heap_size(ma_engine_get_node_graph(pEngine), &m_NodeConfig, &m_uiHeapBytes) != MA_SUCCESS)
    return PL_FAILURE;

  m_pEngine = pEngine;
  m_bWarnedPoolGrowth = false;

  for (plUInt32 i = 0; i < uiPoolSize; ++i)
  {
    plUniquePtr<plMaSoundFieldNode> pField = PL_DEFAULT_NEW(plMaSoundFieldNode);
    if (PrepareField(*pField).Failed())
    {
      m_pEngine = nullptr;
      m_Fields.Clear();
      return PL_FAILURE;
    }
    m_Fields.PushBack(std::move(pField));
  }

  return PL_SUCCESS;
}

plResult plAudioSoundFieldManager::PrepareField(plMaSoundFieldNode& ref_field)
{
  ref_field.m_pOwner = this;
  ref_field.m_uiInputChannels = m_Decoder.GetNumChannels();
  ref_field.m_uiOutputChannels = m_Decoder.m_uiOutputChannels;
  ref_field.m_Heap.Allocate(static_cast<plUInt32>((m_uiHeapBytes + sizeof(float) - 1) / sizeof(float)));

  if (m_Decoder.IsBinaural())
  {
    ref_field.m_pMatrix = nullptr;
    if (ref_field.m_Convolver.Configure(BinauralBlockSize, m_Decoder.m_uiFilterLength, ref_field.m_uiInputChannels, 2).Failed())
      return PL_FAILURE;

    plHybridArray<const float*, 2 * plAudioAmbisonics::MaxChannels> filters;
    for (plUInt32 n = 0; n < ref_field.m_uiInputChannels; ++n)
    {
      for (plUInt32 e = 0; e < 2; ++e)
      {
        filters.PushBack(m_Decoder.m_Filters.GetData() + (n * 2 + e) * m_Decoder.m_uiFilterLength);
      }
    }
    ref_field.m_Convolver.SetFilters(filters.GetData(), m_Decoder.m_uiFilterLength);
    ref_field.m_Scratch.Allocate(2 * ScratchFrames);
    ref_field.m_uiRingFrames = m_Decoder.m_uiFilterLength + 2 * BinauralBlockSize;
  }
  else
  {
    ref_field.m_pMatrix = m_Decoder.m_Matrix.GetData();
    ref_field.m_uiRingFrames = 0;
  }

  return PL_SUCCESS;
}

plResult plAudioSoundFieldManager::InitField(plMaSoundFieldNode& ref_field)
{
  // a field taken from the pool starts like a new one: no history, no tail and no covariance from its last bus
  ref_field.m_Convolver.Reset();
  ref_field.m_uiSilentFrames = 0;
  ref_field.m_bIdle.store(true, std::memory_order_relaxed);
  plMemoryUtils::ZeroFill(ref_field.m_Covariance, plAudioAmbisonics::MaxChannels * plAudioAmbisonics::MaxChannels);
  ref_field.m_uiCovarianceFrames = 0;
  plMemoryUtils::ZeroFill(ref_field.m_PublishedCovariance, plAudioAmbisonics::MaxChannels * plAudioAmbisonics::MaxChannels);
  ref_field.m_uiPublishedFrames = 0;
  ref_field.m_uiCovarianceState.store(plMaSoundFieldNode::Accumulating, std::memory_order_release);
  ref_field.m_uiFeeders.store(0, std::memory_order_relaxed);

  if (ma_node_init_preallocated(ma_engine_get_node_graph(m_pEngine), &m_NodeConfig, ref_field.m_Heap.GetData(), &ref_field.m_Base) != MA_SUCCESS)
    return PL_FAILURE;

  ref_field.m_bInitialized = true;
  return PL_SUCCESS;
}

void plAudioSoundFieldManager::Shutdown()
{
  PL_LOCK(m_Mutex);
  ShutdownLocked();
  m_pEngine = nullptr;
}

void plAudioSoundFieldManager::ShutdownLocked()
{
  for (auto& pField : m_Fields)
  {
    if (pField->m_bInitialized)
    {
      ma_node_uninit(&pField->m_Base, nullptr);
      pField->m_bInitialized = false;
    }
    pField->m_uiRefCount = 0;
    pField->m_uiFeeders.store(0, std::memory_order_relaxed);
    pField->m_pBusInput = nullptr;
  }
}

plResult plAudioSoundFieldManager::AttachFeeder(ma_node* pNode, plUInt32 uiOutputBus, plMaSoundFieldNode* pField)
{
  if (pNode == nullptr || pField == nullptr || ma_node_attach_output_bus(pNode, uiOutputBus, &pField->m_Base, 0) != MA_SUCCESS)
    return PL_FAILURE;

  pField->m_uiFeeders.fetch_add(1, std::memory_order_relaxed);
  return PL_SUCCESS;
}

void plAudioSoundFieldManager::DetachFeeder(ma_node* pNode, plUInt32 uiOutputBus, plMaSoundFieldNode* pField)
{
  ma_node_detach_output_bus(pNode, uiOutputBus);

  // a held field is never taken down, so attaches and detaches pair up; the count still never goes below 0 (Shutdown())
  if (pField == nullptr)
    return;
  plUInt32 uiFeeders = pField->m_uiFeeders.load(std::memory_order_relaxed);
  while (uiFeeders > 0 && !pField->m_uiFeeders.compare_exchange_weak(uiFeeders, uiFeeders - 1, std::memory_order_relaxed))
  {
  }
}

plMaSoundFieldNode* plAudioSoundFieldManager::Acquire(ma_node* pBusInput)
{
  PL_LOCK(m_Mutex);

  if (m_pEngine == nullptr || pBusInput == nullptr)
    return nullptr;

  CollectRungOutLocked();

  plMaSoundFieldNode* pFree = nullptr;
  plMaSoundFieldNode* pRinging = nullptr;
  for (auto& pField : m_Fields)
  {
    // the bus's field, in use or still ringing out after its last voice: it goes on where it is. A field whose bus was
    // taken down (a mixer rebuild detaches it) is not that bus's any more, even when the new bus has the old address.
    if (pField->m_bInitialized && pField->m_pBusInput == pBusInput && IsAttachedTo(*pField, pBusInput))
    {
      ++pField->m_uiRefCount;
      return pField.Borrow();
    }

    if (pField->m_uiRefCount == 0)
    {
      if (!pField->m_bInitialized && pFree == nullptr)
        pFree = pField.Borrow();
      else if (pField->m_bInitialized && pRinging == nullptr)
        pRinging = pField.Borrow();
    }
  }

  // every field is in use or ringing: cutting another bus's tail short is better than growing the pool
  if (pFree == nullptr && pRinging != nullptr)
  {
    UninitField(*pRinging);
    pFree = pRinging;
  }

  if (pFree == nullptr)
  {
    // more buses with ambisonic voices than the pool has fields: grow, on the update thread
    plUniquePtr<plMaSoundFieldNode> pField = PL_DEFAULT_NEW(plMaSoundFieldNode);
    if (PrepareField(*pField).Failed())
      return nullptr;

    if (!m_bWarnedPoolGrowth)
    {
      plLog::Warning("PlasmaAudio: more output buses carry ambisonic voices than the {} sound fields prepared; the pool grows.", m_Fields.GetCount());
      m_bWarnedPoolGrowth = true;
    }

    pFree = pField.Borrow();
    m_Fields.PushBack(std::move(pField));
  }

  if (InitField(*pFree).Failed())
    return nullptr;

  if (ma_node_attach_output_bus(&pFree->m_Base, 0, pBusInput, 0) != MA_SUCCESS)
  {
    UninitField(*pFree);
    return nullptr;
  }

  pFree->m_pBusInput = pBusInput;
  pFree->m_uiRefCount = 1;
  return pFree;
}

void plAudioSoundFieldManager::Release(plMaSoundFieldNode* pField)
{
  PL_LOCK(m_Mutex);

  if (pField == nullptr || pField->m_uiRefCount == 0)
    return;

  // the last voice's input stops here, its output does not: the field rings out in the graph and is collected later
  --pField->m_uiRefCount;
  if (pField->m_uiRefCount == 0)
    pField->m_uiReleasedAtCallback = pField->m_uiCallbacks.load(std::memory_order_acquire);
  CollectRungOutLocked();
}

void plAudioSoundFieldManager::CollectRungOut()
{
  PL_LOCK(m_Mutex);
  CollectRungOutLocked();
}

void plAudioSoundFieldManager::UninitField(plMaSoundFieldNode& ref_field)
{
  if (ref_field.m_bInitialized)
  {
    ma_node_uninit(&ref_field.m_Base, nullptr);
    ref_field.m_bInitialized = false;
  }
  ref_field.m_pBusInput = nullptr;
}

void plAudioSoundFieldManager::CollectRungOutLocked()
{
  for (auto& pField : m_Fields)
  {
    if (pField->m_uiRefCount != 0 || !pField->m_bInitialized)
      continue;

    // Idle: the input has been silent for longer than the decode rings, so the output is silence from here on. The idle
    // must come from a callback that began after the release: two finished since then. The one running at the release
    // may already have read the last voice's input and still say idle from the callback before. Detached: its bus is
    // gone, and nothing it plays is heard.
    const bool bCallbackSinceRelease = pField->m_uiCallbacks.load(std::memory_order_acquire) - pField->m_uiReleasedAtCallback >= 2;
    const bool bRungOut = bCallbackSinceRelease && pField->m_bIdle.load(std::memory_order_relaxed);
    if (bRungOut || !IsAttachedTo(*pField, pField->m_pBusInput))
    {
      UninitField(*pField);
    }
  }
}

plAudioSoundFieldManager::Stats plAudioSoundFieldManager::TakeStats()
{
  PL_LOCK(m_Mutex);

  CollectRungOutLocked();

  Stats stats;
  stats.m_uiPoolSize = m_Fields.GetCount();
  stats.m_uiOrder = m_Decoder.m_uiOrder;
  stats.m_bBinaural = m_Decoder.IsBinaural();
  stats.m_fCostMicroseconds = static_cast<double>(m_uiCostNanoseconds.exchange(0, std::memory_order_relaxed)) / 1000.0;

  for (const auto& pField : m_Fields)
  {
    if (pField->m_uiRefCount == 0)
      continue;

    FieldStats& field = stats.m_Fields.ExpandAndGetRef();
    field.m_pBusInput = pField->m_pBusInput;
    field.m_uiVoices = pField->m_uiRefCount;
    field.m_uiFeeders = plMath::Min(pField->m_uiFeeders.load(std::memory_order_relaxed), pField->m_uiRefCount);
    field.m_bIdle = pField->m_bIdle.load(std::memory_order_relaxed);

    if (!m_bProfiling.load(std::memory_order_relaxed))
      continue;

    // the device thread published a sum since the last call: average it and mirror the triangle; then ask for the next
    const plUInt32 uiState = pField->m_uiCovarianceState.load(std::memory_order_acquire);
    if (uiState == plMaSoundFieldNode::Published)
    {
      const plUInt32 n = pField->m_uiInputChannels;
      const float fScale = pField->m_uiPublishedFrames > 0 ? 1.0f / static_cast<float>(pField->m_uiPublishedFrames) : 0.0f;

      field.m_Covariance.SetCount(n * n);
      for (plUInt32 r = 0; r < n; ++r)
      {
        for (plUInt32 c = r; c < n; ++c)
        {
          const float fValue = pField->m_PublishedCovariance[r * n + c] * fScale;
          field.m_Covariance[r * n + c] = fValue;
          field.m_Covariance[c * n + r] = fValue;
        }
      }
    }

    if (uiState != plMaSoundFieldNode::Requested)
    {
      pField->m_uiCovarianceState.store(plMaSoundFieldNode::Requested, std::memory_order_release);
    }
  }

  return stats;
}

void plAudioSoundFieldManager::ComputeEnergyMap(plUInt32 uiOrder, const float* pCovariance, float* out_pMap)
{
  const plUInt32 n = plAudioAmbisonics::GetNumChannels(uiOrder);
  float y[plAudioAmbisonics::MaxChannels];
  float cy[plAudioAmbisonics::MaxChannels];

  for (plUInt32 row = 0; row < EnergyMapHeight; ++row)
  {
    const float fElevation = plMath::Pi<float>() * (0.5f - (row + 0.5f) / EnergyMapHeight);
    for (plUInt32 col = 0; col < EnergyMapWidth; ++col)
    {
      const float fAzimuth = 2.0f * plMath::Pi<float>() * (col + 0.5f) / EnergyMapWidth;
      const plVec3 vDirection(plMath::Cos(plAngle::MakeFromRadian(fElevation)) * plMath::Cos(plAngle::MakeFromRadian(fAzimuth)),
        plMath::Cos(plAngle::MakeFromRadian(fElevation)) * plMath::Sin(plAngle::MakeFromRadian(fAzimuth)),
        plMath::Sin(plAngle::MakeFromRadian(fElevation)));
      plAudioAmbisonics::EncodeSn3d(uiOrder, vDirection, y);

      float fEnergy = 0.0f;
      for (plUInt32 r = 0; r < n; ++r)
      {
        cy[r] = 0.0f;
        for (plUInt32 c = 0; c < n; ++c)
        {
          cy[r] += pCovariance[r * n + c] * y[c];
        }
        fEnergy += y[r] * cy[r];
      }

      out_pMap[row * EnergyMapWidth + col] = plMath::Max(fEnergy, 0.0f);
    }
  }
}
