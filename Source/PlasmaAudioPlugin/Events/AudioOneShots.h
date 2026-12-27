#pragma once

#include <AudioSystem/Core/AudioSystemData.h>
#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Containers/HashSet.h>
#include <Foundation/Threading/Mutex.h>
#include <Foundation/Types/UniquePtr.h>
#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

class plMiniAudioBusGraph;
class plPlasmaAudioEntityData;
class plPlasmaAudioEventManager;
struct ma_engine;

/// \brief Fire-and-forget instances owned by the middleware, independent of a component manager or world.
class PL_PLASMAAUDIOPLUGIN_DLL plPlasmaAudioOneShots
{
public:
  plPlasmaAudioOneShots();
  ~plPlasmaAudioOneShots();

  /// Called from the game. Only the blocking policy can wait for a resource.
  plResult Queue(plStringView sResourceID, const plAudioSystemTransform& transform, float fPitch, float fVolume, bool bBlockIfNotLoaded);
  void CancelPending();

  /// Audio-thread operations. The event manager may retain pointers while a start is waiting for its asset.
  void Update(plPlasmaAudioEventManager& ref_events, plMiniAudioBusGraph& ref_busGraph, ma_engine* pEngine);
  void StopAll(plPlasmaAudioEventManager& ref_events);
  plUInt32 GetActiveCount() const;

private:
  struct Instance;
  plMutex m_QueueMutex;
  plDynamicArray<plUniquePtr<Instance>> m_Queued;
  plDynamicArray<plUniquePtr<Instance>> m_Starting;
  plDynamicArray<plUniquePtr<Instance>> m_Active;
  plHashSet<const plPlasmaAudioEntityData*> m_Referenced;
  plUInt64 m_uiNextId = plUInt64(1) << 61; // separate from components, legacy sounds and editor auditions
};
