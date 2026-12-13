#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/Logging/Log.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSpatializer.h>

namespace
{
  /// The engine's audio clock: tier times follow the audio that was mixed, also when it is rendered faster or slower
  /// than real time.
  plTime GetClock(ma_engine* pEngine)
  {
    const ma_uint32 uiRate = pEngine != nullptr ? ma_engine_get_sample_rate(pEngine) : 0;
    return uiRate > 0 ? plTime::MakeFromSeconds(static_cast<double>(ma_engine_get_time_in_pcm_frames(pEngine)) / uiRate) : plTime::MakeZero();
  }
} // namespace

plAudioHrtfSpatializer::plAudioHrtfSpatializer() = default;

plAudioHrtfSpatializer::~plAudioHrtfSpatializer()
{
  if (plAudioSpatializer::GetActive() == this)
    plAudioSpatializer::SetActive(nullptr);

  for (auto& pSlot : m_Slots)
  {
    PL_ASSERT_DEV(!pSlot->m_bInUse, "An HRTF voice node still exists while its spatializer is destroyed.");
    plMiniAudioHrtf::DetachNode(&pSlot->m_Node, &pSlot->m_Callbacks);
    plMiniAudioHrtf::FreeNode(&pSlot->m_Node);
  }
}

plResult plAudioHrtfSpatializer::Prepare(const plAudioHrtfSet& set, plUInt32 uiSampleRate, plUInt32 uiChannels, plUInt32 uiIrLength, plUInt32 uiPoolSize)
{
  PL_LOCK(m_Mutex);

  for (const auto& pSlot : m_Slots)
  {
    if (pSlot->m_bInUse)
    {
      plLog::Error("PlasmaAudio: the HRTF spatializer cannot change its set while voices use it.");
      return PL_FAILURE;
    }
  }

  for (auto& pSlot : m_Slots)
    plMiniAudioHrtf::FreeNode(&pSlot->m_Node);
  m_Slots.Clear();

  set.MakeResampled(uiSampleRate, m_Set);
  if (!m_Set.IsValid())
    return PL_FAILURE;

  // uiIrLength counts taps at the set's own rate: the resampled set keeps the same share of its (longer or shorter)
  // responses
  m_uiChannels = uiChannels;
  m_uiIrLength = plMath::Clamp<plUInt32>(static_cast<plUInt32>((static_cast<plUInt64>(plMath::Min(uiIrLength, set.GetIrLength())) * m_Set.GetIrLength() + set.GetIrLength() - 1) / set.GetIrLength()), 1u, m_Set.GetIrLength());

  m_Slots.Reserve(uiPoolSize);
  for (plUInt32 i = 0; i < uiPoolSize; ++i)
  {
    plUniquePtr<Slot> pSlot = PL_DEFAULT_NEW(Slot);
    if (plMiniAudioHrtf::PrepareNode(&pSlot->m_Node, &m_Set, m_uiIrLength, m_uiChannels).Failed())
    {
      m_Slots.Clear();
      m_Set.Clear();
      return PL_FAILURE;
    }
    pSlot->m_Node.m_pCostNanoseconds = &m_uiCostNanoseconds;
    m_Slots.PushBack(std::move(pSlot));
  }

  m_bWarnedPoolGrowth = false;
  return PL_SUCCESS;
}

ma_node* plAudioHrtfSpatializer::CreateVoiceNode(ma_engine* pEngine)
{
  PL_LOCK(m_Mutex);

  if (!m_Set.IsValid() || ma_engine_get_channels(pEngine) != m_uiChannels)
    return nullptr; // miniaudio pans the voice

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
    // more voices than the pool: grow, allocating on this thread
    if (!m_bWarnedPoolGrowth)
    {
      plLog::Warning("PlasmaAudio: more than {} HRTF voices; the node pool grows.", m_Slots.GetCount());
      m_bWarnedPoolGrowth = true;
    }

    plUniquePtr<Slot> pSlot = PL_DEFAULT_NEW(Slot);
    if (plMiniAudioHrtf::PrepareNode(&pSlot->m_Node, &m_Set, m_uiIrLength, m_uiChannels).Failed())
      return nullptr;
    pSlot->m_Node.m_pCostNanoseconds = &m_uiCostNanoseconds;
    pFree = pSlot.Borrow();
    m_Slots.PushBack(std::move(pSlot));
  }

  pFree->m_Callbacks = pEngine->allocationCallbacks;
  pFree->m_pEngine = pEngine;
  if (plMiniAudioHrtf::AttachNode(pEngine, &pFree->m_Node, &pFree->m_Callbacks).Failed())
    return nullptr;

  pFree->m_bInUse = true;
  pFree->m_bTierSet = false;
  pFree->m_fAudibility = 1.0f;
  pFree->m_fSpread = 0.0f;
  pFree->m_bAlwaysFull = false;
  pFree->m_LastUpdate = GetClock(pEngine);
  return &pFree->m_Node.m_Base;
}

void plAudioHrtfSpatializer::DestroyVoiceNode(ma_node* pNode)
{
  PL_LOCK(m_Mutex);

  if (Slot* pSlot = FindSlot(pNode))
  {
    plMiniAudioHrtf::DetachNode(&pSlot->m_Node, &pSlot->m_Callbacks);
    pSlot->m_bInUse = false;
  }
}

plAudioHrtfSpatializer::Slot* plAudioHrtfSpatializer::FindSlot(const ma_node* pNode) const
{
  for (const auto& pSlot : m_Slots)
  {
    if (&pSlot->m_Node.m_Base == pNode)
      return pSlot.Borrow();
  }
  return nullptr;
}

plVec3 plAudioHrtfSpatializer::ToListenerSpace(const plAudioSpatialVoiceState& state, float& out_fDistance)
{
  plVec3 vForward = state.m_vListenerForward;
  plVec3 vUp = state.m_vListenerUp;
  if (vForward.NormalizeIfNotZero(plVec3(1, 0, 0)).Failed())
    vForward.Set(1, 0, 0);

  plVec3 vRight = vUp.CrossRH(vForward);
  if (vRight.NormalizeIfNotZero(plVec3::MakeZero()).Failed())
  {
    // looking straight up or down: any right that is perpendicular
    vRight = vForward.GetOrthogonalVector().GetNormalized();
  }
  vUp = vForward.CrossRH(vRight);

  // the distance is the emitter's; the direction is where it is heard from, the opening of the way round when blocked
  out_fDistance = (state.m_vEmitterPosition - state.m_vListenerPosition).GetLength();

  const plVec3 vToHeard = state.m_vApparentPosition - state.m_vListenerPosition;
  const float fHeardDistance = vToHeard.GetLength();
  if (fHeardDistance < 1e-5f)
    return plVec3(1, 0, 0);

  return plVec3(vToHeard.Dot(vForward), vToHeard.Dot(vRight), vToHeard.Dot(vUp)) / fHeardDistance;
}

plUInt8 plAudioHrtfSpatializer::ChooseTier(const Slot& slot, plTime now) const
{
  if (m_iForcedTier >= 0)
    return static_cast<plUInt8>(plMath::Min<plInt32>(m_iForcedTier, plAudioHrtfTier::Pan));

  if (slot.m_fSpread >= FullSpreadDegrees)
    return plAudioHrtfTier::Pan;

  // an event set to Always HRTF plays at Full past the cap, and takes none of its places
  if (slot.m_bAlwaysFull)
    return plAudioHrtfTier::Full;

  // the rank among the voices that are being updated; ties go to the earlier slot
  plUInt32 uiRank = 0;
  for (const auto& pOther : m_Slots)
  {
    if (pOther.Borrow() == &slot || !pOther->m_bInUse || now - pOther->m_LastUpdate > StaleTime || pOther->m_fSpread >= FullSpreadDegrees || pOther->m_bAlwaysFull)
      continue;

    if (pOther->m_fAudibility > slot.m_fAudibility || (pOther->m_fAudibility == slot.m_fAudibility && pOther.Borrow() < &slot))
      ++uiRank;
  }

  return uiRank < m_uiMaxFullVoices ? plAudioHrtfTier::Full : plAudioHrtfTier::Lite;
}

void plAudioHrtfSpatializer::UpdateVoice(ma_node* pNode, const plAudioSpatialVoiceState& state)
{
  PL_LOCK(m_Mutex);

  Slot* pSlot = FindSlot(pNode);
  if (pSlot == nullptr)
    return;

  float fDistance = 0.0f;
  const plVec3 vDirection = ToListenerSpace(state, fDistance);

  plMaHrtfNode& node = pSlot->m_Node;
  node.m_fDirectionX.store(vDirection.x, std::memory_order_relaxed);
  node.m_fDirectionY.store(vDirection.y, std::memory_order_relaxed);
  node.m_fDirectionZ.store(vDirection.z, std::memory_order_relaxed);
  node.m_fDistance.store(fDistance, std::memory_order_relaxed);
  node.m_fSpread.store(plMath::Clamp(state.m_fSpread / 360.0f, 0.0f, 1.0f), std::memory_order_relaxed);

  const plTime now = GetClock(pSlot->m_pEngine);
  pSlot->m_fAudibility = state.m_fAudibility;
  pSlot->m_fSpread = state.m_fSpread;
  pSlot->m_bAlwaysFull = state.m_bAlwaysBestQuality;
  pSlot->m_LastUpdate = now;

  const plUInt8 uiTier = ChooseTier(*pSlot, now);
  if (!pSlot->m_bTierSet || (uiTier != pSlot->m_uiTier && now - pSlot->m_TierSince >= MinTierTime))
  {
    pSlot->m_uiTier = uiTier;
    pSlot->m_TierSince = now;
    pSlot->m_bTierSet = true;
    node.m_uiRequestedTier.store(uiTier, std::memory_order_relaxed);
  }
}

plInt32 plAudioHrtfSpatializer::GetVoiceTier(const ma_node* pNode) const
{
  PL_LOCK(m_Mutex);
  const Slot* pSlot = FindSlot(pNode);
  return pSlot != nullptr && pSlot->m_bInUse ? pSlot->m_Node.m_uiActiveTier.load(std::memory_order_relaxed) : -1;
}

plAudioHrtfSpatializer::Stats plAudioHrtfSpatializer::TakeStats()
{
  PL_LOCK(m_Mutex);

  Stats stats;
  stats.m_uiPoolSize = m_Slots.GetCount();
  for (const auto& pSlot : m_Slots)
  {
    if (pSlot->m_bInUse)
      ++stats.m_uiVoices[plMath::Min<plUInt32>(pSlot->m_Node.m_uiActiveTier.load(std::memory_order_relaxed), plAudioHrtfTier::Pan)];
  }
  stats.m_fCostMicroseconds = m_uiCostNanoseconds.exchange(0, std::memory_order_relaxed) / 1000.0;
  return stats;
}
