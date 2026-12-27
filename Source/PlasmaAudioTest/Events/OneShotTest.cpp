#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <PlasmaAudioPlugin/Events/AudioOneShots.h>
#include <PlasmaAudioPlugin/Profiling/AudioProfilingSnapshot.h>
#include <PlasmaAudioTest/Harness/OfflineAudio.h>

PL_CREATE_SIMPLE_TEST_GROUP(NativeOneShot);

PL_CREATE_SIMPLE_TEST(NativeOneShot, IndependentPlaybackAndCleanup)
{
  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  constexpr const char* szId = "PlasmaAudioTest:OneShot";
  auto descriptor = plAudioTestUtils::MakeSingleInstrumentEvent(plAudioTestUtils::MakeDc(19200, 0.5f));
  descriptor.m_Desc.m_uiMaxInstances = 0;
  descriptor.m_Desc.m_bSpatialize = true;
  descriptor.m_Desc.m_fMinDistance = 10.0f;
  descriptor.m_Desc.m_fMaxDistance = 50.0f;
  const auto hEvent = plAudioTestUtils::CreateEventResource(szId, std::move(descriptor));
  plPlasmaAudioOneShots shots;
  plPlasmaAudioEventManager manager;
  auto update = [&]() { shots.Update(manager, *engine.GetBusGraph(), engine.GetEngine()); };

  plAudioSystemTransform pose;
  pose.m_vPosition = plVec3(1, 0, 0);
  pose.m_vForward = plVec3::MakeAxisY();
  pose.m_vUp = plVec3::MakeAxisZ();
  PL_TEST_BOOL(shots.Queue("", pose, 1.0f, 1.0f, false).Failed());
  PL_TEST_RESULT(shots.Queue(szId, pose, 1.0f, 0.25f, false));
  pose.m_vPosition = plVec3(2, 0, 0);
  PL_TEST_RESULT(shots.Queue(szId, pose, 2.0f, 0.5f, true));
  PL_TEST_INT(manager.GetInstanceCount(), 0);
  update();
  PL_TEST_INT(shots.GetActiveCount(), 2);
  plDynamicArray<float> samples;
  engine.RenderBlocks(10, &manager, &samples);
  PL_TEST_BOOL(plAudioTestUtils::FindFirstAbove(samples, 0.01f) != plInvalidIndex);

  plAudioProfilingSnapshot voices;
  manager.FillSnapshot(voices);
  if (PL_TEST_INT(voices.m_Voices.GetCount(), 2))
  {
    const auto& a = voices.m_Voices[0];
    const auto& b = voices.m_Voices[1];
    PL_TEST_BOOL(a.m_uiEntityId > 1 && b.m_uiEntityId > 1 && a.m_uiEntityId != b.m_uiEntityId);
    PL_TEST_FLOAT(plMath::Min(a.m_fVolume, b.m_fVolume), 0.25f, 0.001f);
    PL_TEST_FLOAT(plMath::Max(a.m_fVolume, b.m_fVolume), 0.5f, 0.001f);
  }

  plAudioDebugSnapshot scene;
  manager.GetDebugSnapshot(scene);
  if (PL_TEST_INT(scene.m_Emitters.GetCount(), 2))
  {
    PL_TEST_VEC3(scene.m_Emitters[0].m_vForward, plVec3::MakeAxisY(), 1e-5f);
    PL_TEST_FLOAT(plMath::Min(scene.m_Emitters[0].m_vPosition.x, scene.m_Emitters[1].m_vPosition.x), 1.0f, 0.0f);
    PL_TEST_FLOAT(plMath::Max(scene.m_Emitters[0].m_vPosition.x, scene.m_Emitters[1].m_vPosition.x), 2.0f, 0.0f);
  }

  engine.RenderBlocks(60, &manager, nullptr);
  update();
  PL_TEST_INT(manager.GetInstanceCount(), 0);
  PL_TEST_INT(shots.GetActiveCount(), 0);

  // A stop covers both accepted requests still on the game side and native instances.
  PL_TEST_RESULT(shots.Queue(szId, pose, 1.0f, 1.0f, false));
  update();
  PL_TEST_RESULT(shots.Queue(szId, pose, 1.0f, 1.0f, false));
  shots.StopAll(manager);
  update();
  engine.RenderBlocks(5, &manager, nullptr);
  PL_TEST_INT(manager.GetInstanceCount(), 0);
  PL_TEST_INT(manager.GetPendingActivationCount(), 0);
  PL_TEST_INT(shots.GetActiveCount(), 0);
}
