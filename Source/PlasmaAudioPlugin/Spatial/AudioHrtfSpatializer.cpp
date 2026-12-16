#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/Logging/Log.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicBinauralDesign.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioSoundField.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSpatializer.h>

// a node's crossfade to and from Ambi waits out the binaural field's block (GetAmbiFadeLag in AudioHrtfNode.cpp)
static_assert(plAudioSoundFieldManager::BinauralBlockSize == plMaHrtfNode::BlockSize, "The Ambi crossfade lag assumes the field and the node share a block size");

namespace
{
  /// The engine's audio clock: tier times follow the audio that was mixed, also when it is rendered faster or slower
  /// than real time.
  plTime GetClock(ma_engine* pEngine)
  {
    const ma_uint32 uiRate = pEngine != nullptr ? ma_engine_get_sample_rate(pEngine) : 0;
    return uiRate > 0 ? plTime::MakeFromSeconds(static_cast<double>(ma_engine_get_time_in_pcm_frames(pEngine)) / uiRate) : plTime::MakeZero();
  }

  /// What a node needs of the binaural decoder: crossfades with the field fade the ears when the field's side reaches
  /// them, after its block and its decoder's delay (plMaHrtfNode::m_uiAmbiFadeLag), and the Ambi tier's spread keeps its
  /// level against the decoder's order weights. Without fields, the defaults.
  void ApplyFieldTiming(plMaHrtfNode& ref_node, const plAudioSoundFieldManager* pFields)
  {
    const plUInt32 uiDecoderDelay = pFields != nullptr ? static_cast<plUInt32>(plMath::Round(plMath::Max(pFields->GetDecoder().m_fBinauralDelay, 0.0f))) : 0;
    ref_node.m_uiAmbiFadeLag = pFields != nullptr ? plMaHrtfNode::BlockSize + uiDecoderDelay : 0;

    // Pan's share of the field's delay: what the decoder carries beyond the node's extra latency (the modelling delay),
    // which every tier has; the mono line holds the set's largest delay and 2 frames more
    const plUInt32 uiLineDelay = ref_node.m_pSet != nullptr ? static_cast<plUInt32>(std::ceil(ref_node.m_pSet->GetMaxDelay())) + 2 : 0;
    ref_node.m_uiPanDelay = pFields != nullptr ? plMath::Min(uiDecoderDelay - plMath::Min(uiDecoderDelay, ref_node.m_uiExtraLatency), uiLineDelay) : 0;
    for (plUInt32 l = 0; l <= plAudioAmbisonics::MaxOrder; ++l)
    {
      ref_node.m_fAmbiDecoderWeights[l] = pFields != nullptr ? pFields->GetDecoder().m_fOrderWeights[l] : 1.0f;
    }
  }
} // namespace

plAudioHrtfSpatializer::plAudioHrtfSpatializer() = default;

plAudioHrtfSpatializer::~plAudioHrtfSpatializer()
{
  if (plAudioSpatializer::GetActive() == this)
    plAudioSpatializer::SetActive(nullptr);

  CollectDrainedNodes(true);

  for (auto& pSlot : m_Slots)
  {
    PL_ASSERT_DEV(!pSlot->m_bInUse, "An HRTF voice node still exists while its spatializer is destroyed.");
    plMiniAudioHrtf::DetachNode(&pSlot->m_Node, &pSlot->m_Callbacks);
    plMiniAudioHrtf::FreeNode(&pSlot->m_Node);
  }
}

plResult plAudioHrtfSpatializer::Prepare(const plAudioHrtfSet& set, plUInt32 uiSampleRate, plUInt32 uiChannels, plUInt32 uiIrLength, plUInt32 uiPoolSize, plUInt32 uiAmbiOrder)
{
  PL_LOCK(m_Mutex);

  CollectDrainedNodes(true);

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

  m_pFields = nullptr;
  m_uiAmbiOrder = plMath::Min(uiAmbiOrder, plAudioAmbisonics::MaxOrder);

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
    if (plMiniAudioHrtf::PrepareNode(&pSlot->m_Node, &m_Set, m_uiIrLength, m_uiChannels, m_uiAmbiOrder, plAudioAmbisonicBinauralDesign::ModellingDelay).Failed())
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

  CollectDrainedNodes();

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
    if (plMiniAudioHrtf::PrepareNode(&pSlot->m_Node, &m_Set, m_uiIrLength, m_uiChannels, m_uiAmbiOrder, plAudioAmbisonicBinauralDesign::ModellingDelay).Failed())
      return nullptr;
    pSlot->m_Node.m_pCostNanoseconds = &m_uiCostNanoseconds;
    ApplyFieldTiming(pSlot->m_Node, m_pFields);
    pFree = pSlot.Borrow();
    m_Slots.PushBack(std::move(pSlot));
  }

  pFree->m_Callbacks = pEngine->allocationCallbacks;
  pFree->m_pEngine = pEngine;
  if (plMiniAudioHrtf::AttachNode(pEngine, &pFree->m_Node, &pFree->m_Callbacks).Failed())
    return nullptr;

  pFree->m_bInUse = true;
  pFree->m_bTierSet = false;
  pFree->m_pBusInput = nullptr;
  pFree->m_pField = nullptr;
  pFree->m_bFieldConnected = false;
  pFree->m_bDraining = false;
  pFree->m_fAudibility = 1.0f;
  pFree->m_fSpread = 0.0f;
  pFree->m_bAlwaysFull = false;
  pFree->m_LastUpdate = GetClock(pEngine);
  return &pFree->m_Node.m_Base;
}

void plAudioHrtfSpatializer::DestroyVoiceNode(ma_node* pNode)
{
  PL_LOCK(m_Mutex);

  Slot* pSlot = FindSlot(pNode);
  if (pSlot == nullptr || !pSlot->m_bInUse || pSlot->m_bDraining)
    return;

  FreeSlot(*pSlot);
}

void plAudioHrtfSpatializer::ReleaseVoiceNode(ma_node* pNode)
{
  PL_LOCK(m_Mutex);

  Slot* pSlot = FindSlot(pNode);
  if (pSlot == nullptr || !pSlot->m_bInUse || pSlot->m_bDraining)
    return;

  // The voice's sound is gone, but the node still holds its last block, its delays and its response tail; the bus has
  // read the ears and the field may yet read output 1 later in this period. The node stays connected to both and plays
  // that out with silence at its input (CollectDrainedNodes frees it after). The device thread acknowledges the release
  // at its next buffer and counts the drain from there.
  pSlot->m_bDraining = true;
  plMiniAudioHrtf::MarkReleased(&pSlot->m_Node);
}

void plAudioHrtfSpatializer::FreeSlot(Slot& ref_slot)
{
  ma_node_detach_output_bus(&ref_slot.m_Node.m_Base, 0);
  ReleaseField(ref_slot);
  plMiniAudioHrtf::DetachNode(&ref_slot.m_Node, &ref_slot.m_Callbacks);
  ref_slot.m_bInUse = false;
  ref_slot.m_bDraining = false;
  ref_slot.m_pBusInput = nullptr;
}

void plAudioHrtfSpatializer::CollectDrainedNodes(bool bForce)
{
  PL_LOCK(m_Mutex);

  for (auto& pSlot : m_Slots)
  {
    if (!pSlot->m_bDraining)
      continue;

    // Done once the node has output only silence for a whole buffer, counted from the first buffer the device thread
    // began after the release: it says so at the start of a later buffer, after the bus and the field have read
    // everything before it. A quiet state from before the release (a silent spell of the live voice, or the voice's last
    // input not yet processed when the update thread saw it end) does not count. Done as well once nothing reads the node
    // any more (its bus or field was taken down by a mixer rebuild).
    const plMaHrtfNode& node = pSlot->m_Node;
    const bool bBusReads = node.m_Base.pOutputBuses[0].pInputNode != nullptr;
    const bool bFieldReads = pSlot->m_bFieldConnected && pSlot->m_pField != nullptr && pSlot->m_pField->m_Base.pOutputBuses[0].pInputNode != nullptr;
    if (bForce || plMiniAudioHrtf::HasDrainedSinceRelease(&node) || (!bBusReads && !bFieldReads))
      FreeSlot(*pSlot);
  }
}

void plAudioHrtfSpatializer::SetSoundFields(plAudioSoundFieldManager* pFields)
{
  PL_LOCK(m_Mutex);

  CollectDrainedNodes(true);

  for (const auto& pSlot : m_Slots)
  {
    PL_ASSERT_DEV(!pSlot->m_bInUse, "The HRTF spatializer's sound fields must be set while no voice exists.");
  }

  // only fields of the order the nodes were prepared with
  m_pFields = (pFields != nullptr && m_uiAmbiOrder > 0 && pFields->IsPrepared() && pFields->GetOrder() == m_uiAmbiOrder) ? pFields : nullptr;

  for (const auto& pSlot : m_Slots)
  {
    ApplyFieldTiming(pSlot->m_Node, m_pFields);
  }
}

bool plAudioHrtfSpatializer::AcquireField(Slot& ref_slot)
{
  if (ref_slot.m_pField != nullptr)
    return true;

  if (m_pFields == nullptr || ref_slot.m_pBusInput == nullptr || ref_slot.m_Node.m_uiAmbiOrder == 0)
    return false;

  ref_slot.m_pField = m_pFields->Acquire(ref_slot.m_pBusInput);
  return ref_slot.m_pField != nullptr;
}

bool plAudioHrtfSpatializer::ConnectField(Slot& ref_slot)
{
  if (ref_slot.m_bFieldConnected)
    return true;

  if (plAudioSoundFieldManager::AttachFeeder(&ref_slot.m_Node.m_Base, 1, ref_slot.m_pField).Failed())
    return false;

  ref_slot.m_bFieldConnected = true;
  return true;
}

void plAudioHrtfSpatializer::DisconnectField(Slot& ref_slot)
{
  if (!ref_slot.m_bFieldConnected)
    return;

  plAudioSoundFieldManager::DetachFeeder(&ref_slot.m_Node.m_Base, 1, ref_slot.m_pField);
  ref_slot.m_bFieldConnected = false;
}

void plAudioHrtfSpatializer::ReleaseField(Slot& ref_slot)
{
  DisconnectField(ref_slot);

  if (ref_slot.m_pField == nullptr)
    return;

  if (m_pFields != nullptr)
    m_pFields->Release(ref_slot.m_pField);
  ref_slot.m_pField = nullptr;
}

plResult plAudioHrtfSpatializer::AttachVoiceNode(ma_node* pNode, const plAudioSpatialVoiceTargets& targets)
{
  PL_LOCK(m_Mutex);

  Slot* pSlot = FindSlot(pNode);
  if (pSlot == nullptr || !pSlot->m_bInUse || pSlot->m_bDraining || targets.m_pBusInput == nullptr)
    return PL_FAILURE;


  // a field that no longer goes to this bus (another bus, or the bus was rebuilt) is not this voice's any more
  if (pSlot->m_pField != nullptr && pSlot->m_pField->m_Base.pOutputBuses[0].pInputNode != targets.m_pBusInput)
    ReleaseField(*pSlot);

  // The bus's field is taken before output 0 is attached. A bus reads its newest inputs first, so the voice, newer than
  // the field, runs before the field reads output 1 in every period. Were the field attached after the voice, it would
  // read output 1 before the voice ran and hear the voice one period late, off the ears' fade.
  pSlot->m_pBusInput = targets.m_pBusInput;
  AcquireField(*pSlot);

  if (ma_node_attach_output_bus(pNode, 0, targets.m_pBusInput, 0) != MA_SUCCESS)
    return PL_FAILURE;

  // A voice at Ambi before a mixer rebuild goes on in the rebuilt bus's field. So does one asked to leave Ambi that the
  // device still renders there: Full warms up and fades in while Ambi plays, and Update() disconnects the field once the
  // node is done with it.
  const bool bAmbiRequested = pSlot->m_bTierSet && pSlot->m_uiTier == plAudioHrtfTier::Ambi;
  const bool bAmbiRendering = pSlot->m_Node.m_bFieldOutputInUse.load(std::memory_order_relaxed) || pSlot->m_Node.m_uiActiveTier.load(std::memory_order_relaxed) == plAudioHrtfTier::Ambi;
  if ((bAmbiRequested || bAmbiRendering) && !ConnectField(*pSlot) && bAmbiRequested)
  {
    pSlot->m_uiTier = plAudioHrtfTier::Lite;
    pSlot->m_Node.m_uiRequestedTier.store(plAudioHrtfTier::Lite, std::memory_order_relaxed);
  }

  return PL_SUCCESS;
}

void plAudioHrtfSpatializer::DetachVoiceNode(ma_node* pNode)
{
  PL_LOCK(m_Mutex);

  Slot* pSlot = FindSlot(pNode);
  if (pSlot == nullptr || !pSlot->m_bInUse || pSlot->m_bDraining)
    return;

  ma_node_detach_output_bus(pNode, 0);
  ReleaseField(*pSlot);
  pSlot->m_pBusInput = nullptr;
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
  const plUInt8 uiLowTier = m_pFields != nullptr ? plAudioHrtfTier::Ambi : plAudioHrtfTier::Lite;

  if (m_iForcedTier >= 0)
  {
    const plUInt8 uiForced = static_cast<plUInt8>(plMath::Min<plInt32>(m_iForcedTier, plAudioHrtfTier::Ambi));
    return uiForced == plAudioHrtfTier::Ambi ? uiLowTier : uiForced;
  }

  if (slot.m_fSpread >= FullSpreadDegrees)
    return plAudioHrtfTier::Pan;

  // an event set to Always HRTF plays at Full past the cap, and takes none of its places
  if (slot.m_bAlwaysFull)
    return plAudioHrtfTier::Full;

  // the rank among the voices that are being updated; ties go to the earlier slot
  plUInt32 uiRank = 0;
  for (const auto& pOther : m_Slots)
  {
    if (pOther.Borrow() == &slot || !pOther->m_bInUse || pOther->m_bDraining || now - pOther->m_LastUpdate > StaleTime || pOther->m_fSpread >= FullSpreadDegrees || pOther->m_bAlwaysFull)
      continue;

    if (pOther->m_fAudibility > slot.m_fAudibility || (pOther->m_fAudibility == slot.m_fAudibility && pOther.Borrow() < &slot))
      ++uiRank;
  }

  return uiRank < m_uiMaxFullVoices ? plAudioHrtfTier::Full : uiLowTier;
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

  plUInt8 uiTier = ChooseTier(*pSlot, now);
  if (!pSlot->m_bTierSet || (uiTier != pSlot->m_uiTier && now - pSlot->m_TierSince >= MinTierTime))
  {
    // the field output is connected before the node is asked to render into it; the field is the one taken on attach
    if (uiTier == plAudioHrtfTier::Ambi && !ConnectField(*pSlot))
      uiTier = plAudioHrtfTier::Lite;

    pSlot->m_uiTier = uiTier;
    pSlot->m_TierSince = now;
    pSlot->m_bTierSet = true;
    node.m_uiRequestedTier.store(uiTier, std::memory_order_relaxed);
  }

  // and disconnected once the node has faded away from Ambi; the field stays the voice's until it is detached
  if (pSlot->m_bFieldConnected && pSlot->m_uiTier != plAudioHrtfTier::Ambi && !node.m_bFieldOutputInUse.load(std::memory_order_relaxed))
    DisconnectField(*pSlot);
}

plInt32 plAudioHrtfSpatializer::GetVoiceTier(const ma_node* pNode) const
{
  PL_LOCK(m_Mutex);
  const Slot* pSlot = FindSlot(pNode);
  return pSlot != nullptr && pSlot->m_bInUse && !pSlot->m_bDraining ? pSlot->m_Node.m_uiActiveTier.load(std::memory_order_relaxed) : -1;
}

plAudioHrtfSpatializer::Stats plAudioHrtfSpatializer::TakeStats()
{
  PL_LOCK(m_Mutex);

  Stats stats;
  stats.m_uiPoolSize = m_Slots.GetCount();
  for (const auto& pSlot : m_Slots)
  {
    if (pSlot->m_bInUse && !pSlot->m_bDraining)
    {
      const plUInt32 uiTier = pSlot->m_Node.m_uiActiveTier.load(std::memory_order_relaxed);
      ++(uiTier >= plAudioHrtfTier::Ambi ? stats.m_uiAmbiVoices : stats.m_uiVoices[uiTier]);
    }
  }
  stats.m_fCostMicroseconds = m_uiCostNanoseconds.exchange(0, std::memory_order_relaxed) / 1000.0;
  return stats;
}
