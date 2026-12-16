#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/Logging/Log.h>
#include <Foundation/Time/Time.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicEncoder.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicSpatializer.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfNode.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSpatializer.h>

namespace
{
  void plMaAmbiEncoderNodeProcess(ma_node* pNodeBase, const float** ppFramesIn, ma_uint32* pFrameCountIn, float** ppFramesOut, ma_uint32* pFrameCountOut)
  {
    PL_IGNORE_UNUSED(pFrameCountIn);
    auto* p = reinterpret_cast<plMaAmbiEncoderNode*>(pNodeBase);
    const plTime tStart = p->m_pCostNanoseconds != nullptr ? plTime::Now() : plTime::MakeZero();

    const plVec3 vDirection(p->m_fDirectionX.load(std::memory_order_relaxed), p->m_fDirectionY.load(std::memory_order_relaxed), p->m_fDirectionZ.load(std::memory_order_relaxed));
    const float fSpread = plMath::Clamp(p->m_fSpread.load(std::memory_order_relaxed), 0.0f, 1.0f);

    float target[plAudioAmbisonics::MaxChannels];
    plAudioAmbisonicEncoder::ComputeGains(p->m_uiOrder, vDirection, fSpread, p->m_fDecoderWeights, target);

    // the first period starts at the voice's place, later ones ramp to the new one
    if (p->m_bFirstChunk)
    {
      plMemoryUtils::Copy(p->m_fGains, target, p->m_uiOutputChannels);
      p->m_bFirstChunk = false;
    }

    const plUInt32 uiFrames = *pFrameCountOut;
    const plUInt32 uiIn = p->m_uiInputChannels;
    const float fDownmix = 1.0f / static_cast<float>(uiIn);
    const float* pIn = ppFramesIn[0];
    float* pOut = ppFramesOut[0];
    float* pMono = p->m_Mono.GetData();

    // the period in chunks, each ramping its share of the way from the period's start to the target
    float start[plAudioAmbisonics::MaxChannels];
    plMemoryUtils::Copy(start, p->m_fGains, p->m_uiOutputChannels);

    plUInt32 uiDone = 0;
    while (uiDone < uiFrames)
    {
      const plUInt32 n = plMath::Min(uiFrames - uiDone, plAudioAmbisonicSpatializer::ScratchFrames);
      for (plUInt32 f = 0; f < n; ++f)
      {
        const float* pFrame = pIn + (uiDone + f) * uiIn;
        float fSum = 0.0f;
        for (plUInt32 c = 0; c < uiIn; ++c)
        {
          fSum += pFrame[c];
        }
        pMono[f] = fSum * fDownmix;
      }

      float to[plAudioAmbisonics::MaxChannels];
      const float fReached = static_cast<float>(uiDone + n) / static_cast<float>(uiFrames);
      for (plUInt32 c = 0; c < p->m_uiOutputChannels; ++c)
      {
        to[c] = start[c] + (target[c] - start[c]) * fReached;
      }

      plAudioAmbisonicEncoder::Encode(p->m_uiOrder, pMono, n, p->m_fGains, to, pOut + uiDone * p->m_uiOutputChannels);
      plMemoryUtils::Copy(p->m_fGains, to, p->m_uiOutputChannels);
      uiDone += n;
    }

    if (p->m_pCostNanoseconds != nullptr)
    {
      p->m_pCostNanoseconds->fetch_add(static_cast<plUInt64>((plTime::Now() - tStart).GetNanoseconds()), std::memory_order_relaxed);
    }
  }

  ma_node_vtable g_plMaAmbiEncoderNodeVTable = {plMaAmbiEncoderNodeProcess, nullptr, 1, 1, 0};
} // namespace

plAudioAmbisonicSpatializer::plAudioAmbisonicSpatializer() = default;

plAudioAmbisonicSpatializer::~plAudioAmbisonicSpatializer()
{
  for (auto& pSlot : m_Slots)
  {
    PL_ASSERT_DEV(!pSlot->m_bInUse, "An ambisonic voice node outlives its spatializer.");
  }
}

plResult plAudioAmbisonicSpatializer::Prepare(plAudioSoundFieldManager* pFields, plUInt32 uiInputChannels, plUInt32 uiPoolSize)
{
  PL_LOCK(m_Mutex);

  for (auto& pSlot : m_Slots)
  {
    PL_ASSERT_DEV(!pSlot->m_bInUse, "The ambisonic spatializer must not have voices while it is prepared.");
  }

  m_Slots.Clear();
  m_pFields = nullptr;

  if (pFields == nullptr || !pFields->IsPrepared() || uiInputChannels == 0)
    return PL_FAILURE;

  m_pFields = pFields;
  m_uiInputChannels = uiInputChannels;
  m_bWarnedPoolGrowth = false;

  for (plUInt32 i = 0; i < uiPoolSize; ++i)
  {
    plUniquePtr<Slot> pSlot = PL_DEFAULT_NEW(Slot);
    PrepareSlot(*pSlot);
    m_Slots.PushBack(std::move(pSlot));
  }

  return PL_SUCCESS;
}

void plAudioAmbisonicSpatializer::PrepareSlot(Slot& ref_slot) const
{
  plMaAmbiEncoderNode& node = ref_slot.m_Node;
  node.m_uiInputChannels = m_uiInputChannels;
  node.m_uiOrder = m_pFields->GetOrder();
  node.m_uiOutputChannels = m_pFields->GetNumChannels();
  plMemoryUtils::Copy(node.m_fDecoderWeights, m_pFields->GetDecoder().m_fOrderWeights, plAudioAmbisonics::MaxOrder + 1);
  node.m_Mono.Allocate(ScratchFrames);
  node.m_pCostNanoseconds = const_cast<std::atomic<plUInt64>*>(&m_uiCostNanoseconds);
}

plAudioAmbisonicSpatializer::Slot* plAudioAmbisonicSpatializer::FindSlot(const ma_node* pNode) const
{
  for (const auto& pSlot : m_Slots)
  {
    if (pSlot->m_bInUse && &pSlot->m_Node == pNode)
      return pSlot.Borrow();
  }
  return nullptr;
}

ma_node* plAudioAmbisonicSpatializer::CreateVoiceNode(ma_engine* pEngine)
{
  PL_LOCK(m_Mutex);

  if (m_pFields == nullptr || pEngine == nullptr || pEngine != m_pFields->GetEngine() || ma_engine_get_channels(pEngine) != m_uiInputChannels)
    return nullptr;

  Slot* pFree = nullptr;
  for (auto& pSlot : m_Slots)
  {
    if (!pSlot->m_bInUse)
    {
      pFree = pSlot.Borrow();
      break;
    }
  }

  if (pFree == nullptr)
  {
    if (!m_bWarnedPoolGrowth)
    {
      plLog::Warning("PlasmaAudio: more than {} ambisonic voices; the node pool grows.", m_Slots.GetCount());
      m_bWarnedPoolGrowth = true;
    }

    plUniquePtr<Slot> pSlot = PL_DEFAULT_NEW(Slot);
    PrepareSlot(*pSlot);
    pFree = pSlot.Borrow();
    m_Slots.PushBack(std::move(pSlot));
  }

  plMaAmbiEncoderNode& node = pFree->m_Node;
  node.m_bFirstChunk = true;
  node.m_fDirectionX.store(1.0f, std::memory_order_relaxed);
  node.m_fDirectionY.store(0.0f, std::memory_order_relaxed);
  node.m_fDirectionZ.store(0.0f, std::memory_order_relaxed);
  node.m_fSpread.store(0.0f, std::memory_order_relaxed);

  ma_node_config cfg = ma_node_config_init();
  cfg.vtable = &g_plMaAmbiEncoderNodeVTable;
  cfg.pInputChannels = &node.m_uiInputChannels;
  cfg.pOutputChannels = &node.m_uiOutputChannels;

  pFree->m_Callbacks = pEngine->allocationCallbacks;
  if (ma_node_init(ma_engine_get_node_graph(pEngine), &cfg, &pFree->m_Callbacks, &node.m_Base) != MA_SUCCESS)
    return nullptr;

  pFree->m_bInitialized = true;
  pFree->m_bInUse = true;
  pFree->m_pField = nullptr;
  return &node.m_Base;
}

void plAudioAmbisonicSpatializer::DestroyVoiceNode(ma_node* pNode)
{
  PL_LOCK(m_Mutex);

  Slot* pSlot = FindSlot(pNode);
  if (pSlot == nullptr)
    return;

  if (pSlot->m_pField != nullptr)
  {
    plAudioSoundFieldManager::DetachFeeder(&pSlot->m_Node.m_Base, 0, pSlot->m_pField);
    m_pFields->Release(pSlot->m_pField);
    pSlot->m_pField = nullptr;
  }

  if (pSlot->m_bInitialized)
  {
    ma_node_uninit(&pSlot->m_Node.m_Base, &pSlot->m_Callbacks);
    pSlot->m_bInitialized = false;
  }

  pSlot->m_bInUse = false;
}

plResult plAudioAmbisonicSpatializer::AttachVoiceNode(ma_node* pNode, const plAudioSpatialVoiceTargets& targets)
{
  PL_LOCK(m_Mutex);

  Slot* pSlot = FindSlot(pNode);
  if (pSlot == nullptr || targets.m_pBusInput == nullptr)
    return PL_FAILURE;

  // attached already (a voice built into the rebuilt graph is reattached with the others): it stays, or moves to the
  // field of the bus it is attached to now
  if (pSlot->m_pField != nullptr)
  {
    // the field's own attachment, not its bus pointer: a rebuilt bus can come back at the old address
    if (pSlot->m_pField->m_Base.pOutputBuses[0].pInputNode == targets.m_pBusInput)
      return PL_SUCCESS;

    plAudioSoundFieldManager::DetachFeeder(pNode, 0, pSlot->m_pField);
    m_pFields->Release(pSlot->m_pField);
    pSlot->m_pField = nullptr;
  }

  plMaSoundFieldNode* pField = m_pFields->Acquire(targets.m_pBusInput);
  if (pField == nullptr)
    return PL_FAILURE;

  if (plAudioSoundFieldManager::AttachFeeder(pNode, 0, pField).Failed())
  {
    m_pFields->Release(pField);
    return PL_FAILURE;
  }

  pSlot->m_pField = pField;
  return PL_SUCCESS;
}

void plAudioAmbisonicSpatializer::DetachVoiceNode(ma_node* pNode)
{
  PL_LOCK(m_Mutex);

  Slot* pSlot = FindSlot(pNode);
  if (pSlot == nullptr || pSlot->m_pField == nullptr)
    return;

  plAudioSoundFieldManager::DetachFeeder(pNode, 0, pSlot->m_pField);
  m_pFields->Release(pSlot->m_pField);
  pSlot->m_pField = nullptr;
}

void plAudioAmbisonicSpatializer::UpdateVoice(ma_node* pNode, const plAudioSpatialVoiceState& state)
{
  // the slot's node is fixed while the voice lives, so the atomics are written without the lock
  plMaAmbiEncoderNode* p = reinterpret_cast<plMaAmbiEncoderNode*>(pNode);

  float fDistance = 0.0f;
  const plVec3 vDirection = plAudioAmbisonics::ListenerSpaceToAmbiX(plAudioHrtfSpatializer::ToListenerSpace(state, fDistance));
  p->m_fDirectionX.store(vDirection.x, std::memory_order_relaxed);
  p->m_fDirectionY.store(vDirection.y, std::memory_order_relaxed);
  p->m_fDirectionZ.store(vDirection.z, std::memory_order_relaxed);
  p->m_fSpread.store(plMath::Clamp(state.m_fSpread / 360.0f, 0.0f, 1.0f), std::memory_order_relaxed);
}

plInt32 plAudioAmbisonicSpatializer::GetVoiceTier(const ma_node* pNode) const
{
  PL_LOCK(m_Mutex);
  return FindSlot(pNode) != nullptr ? static_cast<plInt32>(plAudioHrtfTier::Ambi) : -1;
}

plAudioAmbisonicSpatializer::Stats plAudioAmbisonicSpatializer::TakeStats()
{
  PL_LOCK(m_Mutex);

  Stats stats;
  stats.m_uiPoolSize = m_Slots.GetCount();
  for (const auto& pSlot : m_Slots)
  {
    stats.m_uiVoices += pSlot->m_bInUse ? 1 : 0;
  }
  stats.m_fCostMicroseconds = static_cast<double>(m_uiCostNanoseconds.exchange(0, std::memory_order_relaxed)) / 1000.0;
  return stats;
}
