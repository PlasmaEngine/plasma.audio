#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Core/ResourceManager/ResourceManager.h>
#include <PlasmaAudioPlugin/Events/AudioOneShots.h>
#include <PlasmaAudioPlugin/Events/MiniAudioAudioEvents.h>
#include <PlasmaAudioPlugin/MiniAudioAtlData.h>

struct plPlasmaAudioOneShots::Instance
{
  plPlasmaAudioEntityData m_Entity;
  plPlasmaAudioEventData m_EventData;
  plAudioEventResourceHandle m_hEvent;
  plMiniAudioSoundResourceHandle m_hLegacy;
};

plPlasmaAudioOneShots::plPlasmaAudioOneShots() = default;
plPlasmaAudioOneShots::~plPlasmaAudioOneShots() = default;

namespace
{
  template <typename Resource>
  bool PrepareOneShot(const plTypedResourceHandle<Resource>& hResource, bool bBlock)
  {
    if (!hResource.IsValid())
      return false;

    if (bBlock)
    {
      plResourceLock<Resource> lock(hResource, plResourceAcquireMode::BlockTillLoaded_NeverFail);
      return lock.GetAcquireResult() == plResourceAcquireResult::Final;
    }

    plResourceLock<Resource> lock(hResource, plResourceAcquireMode::PointerOnly);
    return lock->GetLoadingState() != plResourceState::LoadedResourceMissing;
  }
}

plResult plPlasmaAudioOneShots::Queue(plStringView sResourceID, const plAudioSystemTransform& transform, float fPitch, float fVolume, bool bBlockIfNotLoaded)
{
  if (sResourceID.IsEmpty())
    return PL_FAILURE;

  // Match ActivateTrigger: a known legacy sound plays as a generated event. Other IDs name audio events.
  // Do all potentially blocking work before taking the queue lock. ActivateEvent handles asynchronous loads.
  plUniquePtr<Instance> pInstance = PL_DEFAULT_NEW(Instance);
  pInstance->m_hLegacy = plResourceManager::GetExistingResource<plMiniAudioSoundResource>(sResourceID);
  if (pInstance->m_hLegacy.IsValid())
  {
    if (!PrepareOneShot(pInstance->m_hLegacy, bBlockIfNotLoaded))
      return PL_FAILURE;
  }
  else
  {
    pInstance->m_hEvent = plResourceManager::LoadResource<plAudioEventResource>(sResourceID);
    if (!PrepareOneShot(pInstance->m_hEvent, bBlockIfNotLoaded))
      return PL_FAILURE;
  }

  pInstance->m_Entity.m_sName = sResourceID;
  pInstance->m_Entity.m_LastTransform = transform;
  pInstance->m_Entity.m_fPitchMultiplier = fPitch;
  pInstance->m_Entity.m_fVolumeMultiplier = fVolume;

  PL_LOCK(m_QueueMutex);
  pInstance->m_Entity.m_uiEntityId = m_uiNextId++;
  pInstance->m_EventData.m_uiEventId = m_uiNextId++;
  m_Queued.PushBack(std::move(pInstance));
  return PL_SUCCESS;
}

void plPlasmaAudioOneShots::CancelPending()
{
  PL_LOCK(m_QueueMutex);
  m_Queued.Clear();
}

void plPlasmaAudioOneShots::Update(plPlasmaAudioEventManager& ref_events, plMiniAudioBusGraph& ref_busGraph, ma_engine* pEngine)
{
  if (!m_Active.IsEmpty())
  {
    // A child can still reference the entity without owning the parent's event data. Scan the manager only once.
    ref_events.GetReferencedEntities(m_Referenced);
    for (plUInt32 i = m_Active.GetCount(); i > 0; --i)
    {
      if (!m_Referenced.Contains(&m_Active[i - 1]->m_Entity))
        m_Active.RemoveAtAndSwap(i - 1);
    }
    m_Referenced.Clear();
  }

  if (pEngine == nullptr)
  {
    CancelPending(); // avoid replaying stale cues after a device outage
    return;
  }

  {
    PL_LOCK(m_QueueMutex);
    m_Starting.Swap(m_Queued);
  }

  for (auto& pInstance : m_Starting)
  {
    const plResult result = pInstance->m_hLegacy.IsValid()
      ? ref_events.ActivateLegacySound(pInstance->m_hLegacy, &pInstance->m_Entity, &pInstance->m_EventData, &ref_busGraph, pEngine)
      : ref_events.ActivateEvent(pInstance->m_hEvent.GetResourceID(), &pInstance->m_Entity, &pInstance->m_EventData, &ref_busGraph, pEngine);
    if (result.Succeeded())
      m_Active.PushBack(std::move(pInstance));
  }
  m_Starting.Clear();
}

void plPlasmaAudioOneShots::StopAll(plPlasmaAudioEventManager& ref_events)
{
  CancelPending();
  for (auto& pInstance : m_Active)
  {
    ref_events.StopAllOnEntity(&pInstance->m_Entity, true);
    ref_events.DetachEventData(&pInstance->m_EventData);
  }
  m_Active.Clear();
}

plUInt32 plPlasmaAudioOneShots::GetActiveCount() const
{
  return m_Active.GetCount();
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Events_AudioOneShots);
