#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Foundation/IO/MemoryStream.h>
#include <Foundation/Time/Stopwatch.h>
#include <PlasmaAudioPlugin/Mixer/MiniAudioAcousticFilterNode.h>
#include <PlasmaAudioPlugin/MiniAudioAtlData.h>
#include <PlasmaAudioPlugin/Profiling/AudioDebugSnapshot.h>
#include <PlasmaAudioPlugin/Profiling/AudioProfilingSnapshot.h>
#include <PlasmaAudioTest/Harness/OfflineAudio.h>

// PLASM-117: computed occlusion and obstruction rendered by the acoustic filter (whole sound, before the environment
// sends) and the direct filter (dry branch only), offline.
PL_CREATE_SIMPLE_TEST_GROUP(Occlusion);

namespace
{
  constexpr float kConcreteDb[3] = {-18.2f, -27.0f, -30.0f};
  constexpr float kCenterHz[3] = {400.0f, 2500.0f, 15000.0f};

  float DbToGain(float fDb) { return plMath::Pow(10.0f, fDb / 20.0f); }
  float GainToDb(float fGain) { return 20.0f * plMath::Log10(plMath::Max(fGain, 1e-9f)); }

  /// A looping spatialized event of one second of the samples, heard at full volume within 1 m.
  plAudioEventResourceDescriptor MakeLoop(const plDynamicArray<float>& samples)
  {
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(samples);
    res.m_Desc.m_uiMaxInstances = 0;
    res.m_Desc.m_eStealing = plAudioEventStealingMode::None;
    res.m_Desc.m_bSpatialize = true;
    res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::Linear;
    res.m_Desc.m_fMinDistance = 1.0f;
    res.m_Desc.m_fMaxDistance = 101.0f;
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    return res;
  }

  /// A blocked path with the same loss through every wall in each band, heard from the source.
  plAudioAcousticPath MakePath(const plVec3& vSource, const float* pAcousticDb, const float* pDirectDb)
  {
    plAudioAcousticPath path;
    for (plUInt32 b = 0; b < plAudioAcousticBand::Count; ++b)
    {
      path.m_fAcousticGain[b] = DbToGain(pAcousticDb != nullptr ? pAcousticDb[b] : 0.0f);
      path.m_fDirectGain[b] = DbToGain(pDirectDb != nullptr ? pDirectDb[b] : 0.0f);
    }
    path.m_vApparentPosition = vSource;
    path.m_uiFlags = plAudioAcousticPathFlags::NoWayRound;
    return path;
  }

  float Rms(const plDynamicArray<float>& samples, plUInt32 uiBegin, plUInt32 uiEnd)
  {
    uiEnd = plMath::Min(uiEnd, samples.GetCount());
    double fSum = 0.0;
    for (plUInt32 i = uiBegin; i < uiEnd; ++i)
      fSum += static_cast<double>(samples[i]) * samples[i];

    return uiEnd > uiBegin ? static_cast<float>(plMath::Sqrt(fSum / (uiEnd - uiBegin))) : 0.0f;
  }

  float TailRms(const plDynamicArray<float>& samples, plUInt32 uiFrames)
  {
    return Rms(samples, samples.GetCount() > uiFrames ? samples.GetCount() - uiFrames : 0, samples.GetCount());
  }

  /// Plays the event on an entity at vPosition for uiBlocks blocks and returns channel 0.
  plDynamicArray<float> RenderEntity(plStringView sEvent, const plVec3& vPosition, const plAudioAcousticPath* pPath, plUInt32 uiBlocks)
  {
    plDynamicArray<float> output;

    plOfflineAudioEngine engine;
    if (!engine.IsValid())
      return output;

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(21);
    entity.m_LastTransform.m_vPosition = vPosition;
    if (pPath != nullptr)
    {
      entity.m_AcousticPath = *pPath;
      entity.m_bHasAcousticPath = true;
    }

    plPlasmaAudioEventData event;
    if (manager.ActivateEvent(sEvent, &entity, &event, engine.GetBusGraph(), engine.GetEngine()).Failed())
      return output;

    engine.RenderBlocks(uiBlocks, &manager, &output);
    manager.StopAll(true);
    engine.RenderBlocks(2, &manager, nullptr);
    return output;
  }
} // namespace

PL_CREATE_SIMPLE_TEST(Occlusion, FilterResponse)
{
  // the solved gain and shelves give the requested loss at each band centre
  for (plUInt32 b = 0; b < 3; ++b)
    PL_TEST_FLOAT(plMiniAudioDsp::GetAcousticFilterResponseDb(kConcreteDb, kCenterHz[b], 48000), kConcreteDb[b], 0.3f);

  // glass: the high band loses less than the low band would suggest, the opposite of a low pass
  const float fGlass[3] = {-12.2f, -13.6f, -19.6f};
  for (plUInt32 b = 0; b < 3; ++b)
    PL_TEST_FLOAT(plMiniAudioDsp::GetAcousticFilterResponseDb(fGlass, kCenterHz[b], 48000), fGlass[b], 0.3f);

  const float fFoliage[3] = {-1.0f, -2.5f, -5.0f};
  for (plUInt32 b = 0; b < 3; ++b)
    PL_TEST_FLOAT(plMiniAudioDsp::GetAcousticFilterResponseDb(fFoliage, kCenterHz[b], 48000), fFoliage[b], 0.3f);

  // open is exactly open
  const float fOpen[3] = {0.0f, 0.0f, 0.0f};
  PL_TEST_FLOAT(plMiniAudioDsp::GetAcousticFilterResponseDb(fOpen, 1000.0f, 48000), 0.0f, 0.0f);
}

PL_CREATE_SIMPLE_TEST(Occlusion, BandLevels)
{
  // Behind concrete, a tone at each band centre loses the band's loss (the acoustic filter; the direct one is open).
  const plVec3 vSource(0.5f, 0, 0);
  const plAudioAcousticPath concrete = MakePath(vSource, kConcreteDb, nullptr);

  for (plUInt32 b = 0; b < 3; ++b)
  {
    plStringBuilder sEvent;
    sEvent.SetFormat("PlasmaAudioTest:OcclusionBand{}", b);
    plAudioTestUtils::CreateEventResource(sEvent, MakeLoop(plAudioTestUtils::MakeCosineCycle(plOfflineAudioEngine::SampleRate, static_cast<plUInt32>(kCenterHz[b]), 0.5f)));

    const plDynamicArray<float> open = RenderEntity(sEvent, vSource, nullptr, 40);
    const plDynamicArray<float> blocked = RenderEntity(sEvent, vSource, &concrete, 40);

    const float fOpen = TailRms(open, 10 * plOfflineAudioEngine::BlockFrames);
    const float fBlocked = TailRms(blocked, 10 * plOfflineAudioEngine::BlockFrames);
    if (!PL_TEST_BOOL(fOpen > 0.01f))
      return;

    const float fLossDb = GainToDb(fBlocked / fOpen);
    plTestFramework::Output(plTestOutput::Message, "Occlusion/BandLevels: %.0f Hz %.2f dB (path %.2f dB)", kCenterHz[b], fLossDb, kConcreteDb[b]);
    PL_TEST_FLOAT(fLossDb, kConcreteDb[b], 1.5f);
  }
}

PL_CREATE_SIMPLE_TEST(Occlusion, ObstructionKeepsSends)
{
  // Obstruction lowers the dry sound and leaves the environment send; occlusion lowers both.
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:OcclusionSends", MakeLoop(plAudioTestUtils::MakeCosineCycle(plOfflineAudioEngine::SampleRate, 2500, 0.5f)));

  struct Levels
  {
    float m_fMaster = 0.0f;
    float m_fAux = 0.0f;
  };

  auto Render = [](const plAudioAcousticPath* pPath) -> Levels
  {
    Levels levels;
    plOfflineAudioEngine engine;
    if (!engine.IsValid())
      return levels;

    plAudioMixerDesc mixer;
    mixer.MakeDefault();
    plAudioBusDesc& aux = mixer.m_Buses.ExpandAndGetRef();
    aux.m_sName = "Room";
    aux.m_uiParent = 0;
    aux.m_bIsAux = true;
    aux.m_sEnvironmentName = "Room";
    if (engine.GetBusGraph()->Build(mixer, engine.GetEngine()).Failed())
      return levels;

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(22);
    entity.m_LastTransform.m_vPosition = plVec3(0.5f, 0, 0);
    entity.m_Environments.PushBack({"Room", 1.0f});
    if (pPath != nullptr)
    {
      entity.m_AcousticPath = *pPath;
      entity.m_bHasAcousticPath = true;
    }

    plPlasmaAudioEventData event;
    if (manager.ActivateEvent("PlasmaAudioTest:OcclusionSends", &entity, &event, engine.GetBusGraph(), engine.GetEngine()).Failed())
      return levels;

    engine.RenderBlocks(40, &manager, nullptr);

    float fPeak = 0.0f;
    engine.GetBusGraph()->GetBusMeter(0, fPeak, levels.m_fMaster);
    engine.GetBusGraph()->GetBusMeter(1, fPeak, levels.m_fAux);

    manager.StopAll(true);
    engine.RenderBlocks(2, &manager, nullptr);
    return levels;
  };

  const float fLoss[3] = {-20.0f, -20.0f, -20.0f};
  const plAudioAcousticPath obstructed = MakePath(plVec3(0.5f, 0, 0), nullptr, fLoss);
  const plAudioAcousticPath occluded = MakePath(plVec3(0.5f, 0, 0), fLoss, nullptr);

  const Levels open = Render(nullptr);
  const Levels obstruction = Render(&obstructed);
  const Levels occlusion = Render(&occluded);

  plTestFramework::Output(plTestOutput::Message, "Occlusion/ObstructionKeepsSends: aux open %.4f, obstructed %.4f, occluded %.4f; master open %.4f, obstructed %.4f", open.m_fAux, obstruction.m_fAux, occlusion.m_fAux, open.m_fMaster, obstruction.m_fMaster);

  if (!PL_TEST_BOOL(open.m_fAux > 0.01f))
    return;

  PL_TEST_FLOAT(obstruction.m_fAux / open.m_fAux, 1.0f, 0.02f);
  PL_TEST_BOOL(obstruction.m_fMaster < open.m_fMaster * 0.9f);
  PL_TEST_FLOAT(GainToDb(occlusion.m_fAux / open.m_fAux), -20.0f, 1.0f);
}

PL_CREATE_SIMPLE_TEST(Occlusion, Transition)
{
  // From open to occluded the level glides: no step, and 90 % of the way in dB after the attack time (120 ms).
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:OcclusionStep", MakeLoop(plAudioTestUtils::MakeDc(plOfflineAudioEngine::SampleRate, 0.5f)));

  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  plPlasmaAudioEventManager manager;
  plPlasmaAudioEntityData entity(23);
  entity.m_LastTransform.m_vPosition = plVec3(0.5f, 0, 0);
  entity.m_AcousticPath = plAudioAcousticPath::MakeOpen(entity.m_LastTransform.m_vPosition);
  entity.m_bHasAcousticPath = true;

  plPlasmaAudioEventData event;
  PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:OcclusionStep", &entity, &event, engine.GetBusGraph(), engine.GetEngine()));

  plDynamicArray<float> output;
  engine.RenderBlocks(20, &manager, &output);
  const float fOpen = Rms(output, output.GetCount() - plOfflineAudioEngine::BlockFrames, output.GetCount());

  // the update after the next block sets the target; the block after it starts the glide
  const float fLoss[3] = {-20.0f, -20.0f, -20.0f};
  entity.m_AcousticPath = MakePath(entity.m_LastTransform.m_vPosition, fLoss, nullptr);
  engine.RenderBlocks(1, &manager, &output);
  const plUInt32 uiStart = output.GetCount();
  engine.RenderBlocks(60, &manager, &output);

  manager.StopAll(true);
  engine.RenderBlocks(2, &manager, nullptr);

  if (!PL_TEST_BOOL(fOpen > 0.01f))
    return;

  const float fNinety = fOpen * DbToGain(-18.0f);
  plUInt32 uiReached = output.GetCount();
  for (plUInt32 i = uiStart; i < output.GetCount(); ++i)
  {
    if (plMath::Abs(output[i]) <= fNinety)
    {
      uiReached = i;
      break;
    }
  }

  const float fMs = 1000.0f * static_cast<float>(uiReached - uiStart) / plOfflineAudioEngine::SampleRate;
  const float fStep = plAudioTestUtils::MaxStep(output, uiStart - 10, output.GetCount());
  const float fEnd = Rms(output, output.GetCount() - plOfflineAudioEngine::BlockFrames, output.GetCount());

  plTestFramework::Output(plTestOutput::Message, "Occlusion/Transition: 90 %% after %.1f ms, largest sample step %.6f (open level %.4f), end %.2f dB", fMs, fStep, fOpen, GainToDb(fEnd / fOpen));

  PL_TEST_FLOAT(fMs, 120.0f, 24.0f);
  PL_TEST_BOOL(fStep < 0.002f);
  PL_TEST_FLOAT(GainToDb(fEnd / fOpen), -20.0f, 0.1f);
}

PL_CREATE_SIMPLE_TEST(Occlusion, OneShotStartsMuffled)
{
  // A sound that starts behind a wall is muffled from its first block, without a glide from open.
  plAudioEventResourceDescriptor res = MakeLoop(plAudioTestUtils::MakeDc(plOfflineAudioEngine::SampleRate / 2, 0.5f));
  res.m_Desc.m_Instruments[0].m_bLoop = false;
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:OcclusionOneShot", std::move(res));

  const float fLoss[3] = {-20.0f, -20.0f, -20.0f};
  const plAudioAcousticPath wall = MakePath(plVec3(0.5f, 0, 0), fLoss, nullptr);

  const plDynamicArray<float> open = RenderEntity("PlasmaAudioTest:OcclusionOneShot", plVec3(0.5f, 0, 0), nullptr, 10);
  const plDynamicArray<float> blocked = RenderEntity("PlasmaAudioTest:OcclusionOneShot", plVec3(0.5f, 0, 0), &wall, 10);

  const plUInt32 uiOnset = plAudioTestUtils::FindFirstAbove(open, 0.01f);
  if (!PL_TEST_BOOL(uiOnset < open.GetCount() && uiOnset + 32 < blocked.GetCount()))
    return;

  // the first 32 samples, not a settled tail
  const float fRatio = Rms(blocked, uiOnset, uiOnset + 32) / Rms(open, uiOnset, uiOnset + 32);
  plTestFramework::Output(plTestOutput::Message, "Occlusion/OneShotStartsMuffled: first samples at %.2f dB", GainToDb(fRatio));
  PL_TEST_FLOAT(GainToDb(fRatio), -20.0f, 0.2f);
}

PL_CREATE_SIMPLE_TEST(Occlusion, OpenIsBitExact)
{
  // An open path renders exactly like no path at all: the filters pass the voice through.
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:OcclusionOpen", MakeLoop(plAudioTestUtils::MakeCosineCycle(plOfflineAudioEngine::SampleRate, 440, 0.5f)));

  const plAudioAcousticPath open = plAudioAcousticPath::MakeOpen(plVec3(3, 1, 0));
  const plDynamicArray<float> withoutPath = RenderEntity("PlasmaAudioTest:OcclusionOpen", plVec3(3, 1, 0), nullptr, 20);
  const plDynamicArray<float> withPath = RenderEntity("PlasmaAudioTest:OcclusionOpen", plVec3(3, 1, 0), &open, 20);

  if (!PL_TEST_INT(withPath.GetCount(), withoutPath.GetCount()))
    return;

  plUInt32 uiDifferent = 0;
  for (plUInt32 i = 0; i < withPath.GetCount(); ++i)
  {
    if (withPath[i] != withoutPath[i])
      ++uiDifferent;
  }

  PL_TEST_INT(uiDifferent, 0);
  PL_TEST_BOOL(TailRms(withPath, 4800) > 0.01f);
}

PL_CREATE_SIMPLE_TEST(Occlusion, LegacyScalars)
{
  // An entity without a computed path still renders the legacy occlusion amount (low pass and volume); once a path
  // arrives the amount no longer drives them.
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:OcclusionLegacy", MakeLoop(plAudioTestUtils::MakeCosineCycle(plOfflineAudioEngine::SampleRate, 2500, 0.5f)));

  auto Render = [](bool bLegacy, bool bPath) -> float
  {
    plOfflineAudioEngine engine;
    if (!engine.IsValid())
      return -1.0f;

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(24);
    entity.m_LastTransform.m_vPosition = plVec3(0.5f, 0, 0);
    if (bLegacy)
    {
      entity.m_fTargetOcclusion = entity.m_fCurrentOcclusion = 1.0f;
    }
    if (bPath)
    {
      entity.m_AcousticPath = plAudioAcousticPath::MakeOpen(entity.m_LastTransform.m_vPosition);
      entity.m_bHasAcousticPath = true;
    }

    plPlasmaAudioEventData event;
    plDynamicArray<float> output;
    if (manager.ActivateEvent("PlasmaAudioTest:OcclusionLegacy", &entity, &event, engine.GetBusGraph(), engine.GetEngine()).Failed())
      return -1.0f;

    engine.RenderBlocks(40, &manager, &output);
    manager.StopAll(true);
    engine.RenderBlocks(2, &manager, nullptr);
    return TailRms(output, 4800);
  };

  const float fOpen = Render(false, false);
  const float fLegacy = Render(true, false);
  const float fPathWins = Render(true, true);

  plTestFramework::Output(plTestOutput::Message, "Occlusion/LegacyScalars: legacy %.2f dB, with a path %.2f dB", GainToDb(fLegacy / fOpen), GainToDb(fPathWins / fOpen));

  if (!PL_TEST_BOOL(fOpen > 0.01f))
    return;

  // 250 Hz second-order low pass at 2.5 kHz and the -6 dB volume: far below
  PL_TEST_BOOL(GainToDb(fLegacy / fOpen) < -30.0f);
  PL_TEST_FLOAT(fPathWins / fOpen, 1.0f, 0.001f);
}

PL_CREATE_SIMPLE_TEST(Occlusion, Placement)
{
  // While the line is blocked the voice is panned from the apparent position (the opening), not the source.
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:OcclusionPlacement", MakeLoop(plAudioTestUtils::MakeDc(plOfflineAudioEngine::SampleRate, 0.5f)));

  auto Balance = [](const plAudioAcousticPath& path) -> float
  {
    plOfflineAudioEngine engine;
    if (!engine.IsValid())
      return 0.0f;

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(25);
    entity.m_LastTransform.m_vPosition = plVec3(5, 0, 0);
    entity.m_AcousticPath = path;
    entity.m_bHasAcousticPath = true;

    plPlasmaAudioEventData event;
    if (manager.ActivateEvent("PlasmaAudioTest:OcclusionPlacement", &entity, &event, engine.GetBusGraph(), engine.GetEngine()).Failed())
      return 0.0f;

    plDynamicArray<float> left, right;
    engine.RenderBlocksStereo(20, &manager, left, right);
    manager.StopAll(true);
    engine.RenderBlocks(2, &manager, nullptr);

    // left over right in dB
    return GainToDb(TailRms(left, 2400) / plMath::Max(TailRms(right, 2400), 1e-9f));
  };

  const float fClear = Balance(plAudioAcousticPath::MakeOpen(plVec3(5, 0, 0)));

  plAudioAcousticPath blocked = MakePath(plVec3(-5, 0, 0), nullptr, nullptr);
  blocked.m_uiFlags = plAudioAcousticPathFlags::EdgePath;
  const float fBlocked = Balance(blocked);

  plTestFramework::Output(plTestOutput::Message, "Occlusion/Placement: balance clear %.2f dB, heard from the other side %.2f dB", fClear, fBlocked);

  PL_TEST_BOOL(plMath::Abs(fClear) > 1.0f);
  PL_TEST_FLOAT(fBlocked, -fClear, 0.5f);
}

PL_CREATE_SIMPLE_TEST(Occlusion, Audibility)
{
  // An occluded voice ranks lower: its audibility includes both filters' mid band.
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:OcclusionAudibility", MakeLoop(plAudioTestUtils::MakeDc(plOfflineAudioEngine::SampleRate, 0.5f)));

  auto Audibility = [](const plAudioAcousticPath* pPath) -> float
  {
    plOfflineAudioEngine engine;
    if (!engine.IsValid())
      return -1.0f;

    plPlasmaAudioEventManager manager;
    plPlasmaAudioEntityData entity(26);
    entity.m_LastTransform.m_vPosition = plVec3(0.5f, 0, 0);
    if (pPath != nullptr)
    {
      entity.m_AcousticPath = *pPath;
      entity.m_bHasAcousticPath = true;
    }

    plPlasmaAudioEventData event;
    if (manager.ActivateEvent("PlasmaAudioTest:OcclusionAudibility", &entity, &event, engine.GetBusGraph(), engine.GetEngine()).Failed())
      return -1.0f;

    engine.RenderBlocks(10, &manager, nullptr);

    plAudioDebugSnapshot snapshot;
    manager.GetDebugSnapshot(snapshot);
    const float fAudibility = snapshot.m_Emitters.IsEmpty() ? -1.0f : snapshot.m_Emitters[0].m_fAudibility;

    manager.StopAll(true);
    engine.RenderBlocks(2, &manager, nullptr);
    return fAudibility;
  };

  const float fAcoustic[3] = {-6.0f, -10.0f, -12.0f};
  const float fDirect[3] = {-3.0f, -10.0f, -15.0f};
  const plAudioAcousticPath path = MakePath(plVec3(0.5f, 0, 0), fAcoustic, fDirect);

  const float fOpen = Audibility(nullptr);
  const float fBlocked = Audibility(&path);
  if (!PL_TEST_BOOL(fOpen > 0.0f))
    return;

  PL_TEST_FLOAT(GainToDb(fBlocked / fOpen), -20.0f, 0.05f);
}

PL_CREATE_SIMPLE_TEST(Occlusion, NoAllocationsWhileRendering)
{
  // Changing paths on playing voices: the device thread's rendering never allocates.
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:OcclusionAlloc", MakeLoop(plAudioTestUtils::MakeCosineCycle(plOfflineAudioEngine::SampleRate, 1000, 0.2f)));

  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  plPlasmaAudioEventManager manager;
  plPlasmaAudioEntityData entities[8] = {plPlasmaAudioEntityData(30), plPlasmaAudioEntityData(31), plPlasmaAudioEntityData(32), plPlasmaAudioEntityData(33), plPlasmaAudioEntityData(34), plPlasmaAudioEntityData(35), plPlasmaAudioEntityData(36), plPlasmaAudioEntityData(37)};
  plPlasmaAudioEventData events[8];

  for (plUInt32 i = 0; i < 8; ++i)
  {
    entities[i].m_LastTransform.m_vPosition = plVec3(static_cast<float>(i), 1, 0);
    entities[i].m_bHasAcousticPath = true;
    entities[i].m_AcousticPath = plAudioAcousticPath::MakeOpen(entities[i].m_LastTransform.m_vPosition);
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:OcclusionAlloc", &entities[i], &events[i], engine.GetBusGraph(), engine.GetEngine()));
  }

  engine.RenderBlocks(4, &manager, nullptr);

  plUInt64 uiAllocations = 0;
  for (plUInt32 uiBlock = 0; uiBlock < 40; ++uiBlock)
  {
    for (plUInt32 i = 0; i < 8; ++i)
    {
      const float fDb = -3.0f * static_cast<float>((uiBlock + i) % 9);
      const float fLoss[3] = {fDb, fDb * 1.5f, fDb * 2.0f};
      entities[i].m_AcousticPath = MakePath(entities[i].m_LastTransform.m_vPosition, fLoss, fLoss);
    }
    manager.Update(plOfflineAudioEngine::GetBlockDuration(), plVec3::MakeZero());

    const plUInt64 uiBefore = plFoundation::GetDefaultAllocator()->GetStats().m_uiNumAllocations;
    engine.Render(plOfflineAudioEngine::BlockFrames, nullptr);
    uiAllocations += plFoundation::GetDefaultAllocator()->GetStats().m_uiNumAllocations - uiBefore;
  }

  manager.StopAll(true);
  engine.RenderBlocks(2, &manager, nullptr);

  PL_TEST_INT(uiAllocations, 0);
}

PL_CREATE_SIMPLE_TEST(Occlusion, Cost)
{
  // CPU per block of 64 voices behind walls that keep changing, against the same voices open. Reported, not gated.
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:OcclusionCost", MakeLoop(plAudioTestUtils::MakeCosineCycle(plOfflineAudioEngine::SampleRate, 1000, 0.01f)));

  constexpr plUInt32 uiVoices = 64;
  constexpr plUInt32 uiBlocks = 200;

  auto Measure = [&](bool bOccluded) -> double
  {
    plOfflineAudioEngine engine;
    if (!engine.IsValid())
      return -1.0;

    plPlasmaAudioEventManager manager;
    plDynamicArray<plUniquePtr<plPlasmaAudioEntityData>> entities;
    plDynamicArray<plUniquePtr<plPlasmaAudioEventData>> events;

    for (plUInt32 i = 0; i < uiVoices; ++i)
    {
      entities.PushBack(PL_DEFAULT_NEW(plPlasmaAudioEntityData, 100 + i));
      events.PushBack(PL_DEFAULT_NEW(plPlasmaAudioEventData));
      plPlasmaAudioEntityData& entity = *entities.PeekBack();
      entity.m_LastTransform.m_vPosition = plVec3(static_cast<float>(i % 8), static_cast<float>(i / 8), 0);
      entity.m_bHasAcousticPath = true;
      entity.m_AcousticPath = plAudioAcousticPath::MakeOpen(entity.m_LastTransform.m_vPosition);
      if (manager.ActivateEvent("PlasmaAudioTest:OcclusionCost", &entity, events.PeekBack().Borrow(), engine.GetBusGraph(), engine.GetEngine()).Failed())
        return -1.0;
    }

    engine.RenderBlocks(4, &manager, nullptr);

    plTime rendering;
    for (plUInt32 uiBlock = 0; uiBlock < uiBlocks; ++uiBlock)
    {
      if (bOccluded)
      {
        // a new path every 8 blocks (about every 80 ms), so the filters are always gliding
        for (plUInt32 i = 0; i < uiVoices; ++i)
        {
          const float fDb = -6.0f - 2.0f * static_cast<float>(((uiBlock / 8) + i) % 10);
          const float fLoss[3] = {fDb, fDb * 1.4f, fDb * 1.7f};
          entities[i]->m_AcousticPath = MakePath(entities[i]->m_LastTransform.m_vPosition, fLoss, fLoss);
        }
      }
      manager.Update(plOfflineAudioEngine::GetBlockDuration(), plVec3::MakeZero());

      plStopwatch watch;
      engine.Render(plOfflineAudioEngine::BlockFrames, nullptr);
      rendering += watch.GetRunningTotal();
    }

    manager.StopAll(true);
    engine.RenderBlocks(2, &manager, nullptr);
    return rendering.GetMicroseconds() / uiBlocks;
  };

  const double fOpen = Measure(false);
  const double fOccluded = Measure(true);

  plTestFramework::Output(plTestOutput::Message, "Occlusion/Cost: %u voices, %.1f us per 10 ms block open, %.1f us occluded and gliding (%.2f us per voice)", uiVoices, fOpen, fOccluded, (fOccluded - fOpen) / uiVoices);
  PL_TEST_BOOL(fOpen > 0.0 && fOccluded > 0.0);
}

PL_CREATE_SIMPLE_TEST(Occlusion, BuiltInParameters)
{
  // An event that names Occlusion, Obstruction, Transmission and Portal parameters reads the path into them. With the
  // response set to ParametersOnly the filters stay open, so the sound is unchanged and the event's own graph decides.
  plAudioEventResourceDescriptor res = MakeLoop(plAudioTestUtils::MakeCosineCycle(plOfflineAudioEngine::SampleRate, 2500, 0.5f));
  res.m_Desc.m_eOcclusionResponse = plAudioEventOcclusionResponse::ParametersOnly;
  for (plUInt32 i = 0; i < plPlasmaAudioBuiltInParameter::OcclusionCount; ++i)
  {
    plAudioEventParameterDesc& param = res.m_Desc.m_Parameters.ExpandAndGetRef();
    param.m_sName = plPlasmaAudioBuiltInParameter::OcclusionNames[i];
    param.m_fMin = 0.0f;
    param.m_fMax = 1.0f;
    param.m_fDefault = 0.5f;
  }
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:OcclusionParameters", std::move(res));

  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  const float fLoss[3] = {-20.0f, -20.0f, -20.0f};
  plAudioAcousticPath path = MakePath(plVec3(0.5f, 0, 0), fLoss, nullptr);
  path.m_fOcclusion = 0.9f;
  path.m_fObstruction = 0.25f;
  path.m_uiFlags = plAudioAcousticPathFlags::PortalPath;

  plPlasmaAudioEventManager manager;
  plPlasmaAudioEntityData entity(31);
  entity.m_LastTransform.m_vPosition = plVec3(0.5f, 0, 0);
  entity.m_AcousticPath = path;
  entity.m_bHasAcousticPath = true;

  plPlasmaAudioEventData event;
  PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:OcclusionParameters", &entity, &event, engine.GetBusGraph(), engine.GetEngine()));

  plDynamicArray<float> output;
  engine.RenderBlocks(20, &manager, &output);

  plAudioProfilingSnapshot snapshot;
  manager.FillSnapshot(snapshot);

  manager.StopAll(true);
  engine.RenderBlocks(2, &manager, nullptr);

  // the filters stay open: the level is the open one
  const plDynamicArray<float> open = RenderEntity("PlasmaAudioTest:OcclusionParameters", plVec3(0.5f, 0, 0), nullptr, 20);
  const float fOpen = TailRms(open, plOfflineAudioEngine::BlockFrames);
  const float fParametersOnly = TailRms(output, plOfflineAudioEngine::BlockFrames);
  plTestFramework::Output(plTestOutput::Message, "Occlusion/BuiltInParameters: open %.4f, parameters only %.4f", fOpen, fParametersOnly);
  if (PL_TEST_BOOL(fOpen > 0.01f))
    PL_TEST_FLOAT(fParametersOnly / fOpen, 1.0f, 0.001f);

  if (!PL_TEST_INT(snapshot.m_Voices.GetCount(), 1))
    return;

  const float fExpected[plPlasmaAudioBuiltInParameter::OcclusionCount] = {0.9f, 0.25f, DbToGain(-20.0f), 1.0f};
  const plAudioVoiceSnapshotEntry& voice = snapshot.m_Voices[0];
  for (plUInt32 i = 0; i < plPlasmaAudioBuiltInParameter::OcclusionCount; ++i)
  {
    bool bFound = false;
    for (const plAudioVoiceParameterSnapshotEntry& parameter : voice.m_Parameters)
    {
      if (parameter.m_sName == plPlasmaAudioBuiltInParameter::OcclusionNames[i])
      {
        bFound = true;
        PL_TEST_FLOAT(parameter.m_fValue, fExpected[i], 0.0001f);
      }
    }
    PL_TEST_BOOL_MSG(bFound, "%s is in the voice's parameters", plPlasmaAudioBuiltInParameter::OcclusionNames[i]);
  }

  // ParametersOnly: the snapshot shows the path but no filter loss
  PL_TEST_BOOL(voice.m_bAcousticPath);
  PL_TEST_INT(voice.m_uiPathFlags, plAudioAcousticPathFlags::PortalPath);
  PL_TEST_FLOAT(voice.m_fObstruction, 0.25f, 0.0001f);
  for (plUInt32 b = 0; b < 3; ++b)
    PL_TEST_FLOAT(voice.m_fAcousticDb[b], 0.0f, 0.0001f);
}

PL_CREATE_SIMPLE_TEST(Occlusion, Snapshot)
{
  // A voice behind a wall shows its path and band losses in the profiler snapshot; they survive serialization, and a
  // version 5 snapshot (without them) still reads.
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:OcclusionSnapshot", MakeLoop(plAudioTestUtils::MakeDc(plOfflineAudioEngine::SampleRate, 0.5f)));

  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  const float fDirect[3] = {-3.0f, -6.0f, -9.0f};
  plAudioAcousticPath path = MakePath(plVec3(0.5f, 0, 0), kConcreteDb, fDirect);
  path.m_fObstruction = 0.4f;

  plPlasmaAudioEventManager manager;
  plPlasmaAudioEntityData entity(33);
  entity.m_LastTransform.m_vPosition = plVec3(0.5f, 0, 0);
  entity.m_AcousticPath = path;
  entity.m_bHasAcousticPath = true;

  plPlasmaAudioEventData event;
  PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:OcclusionSnapshot", &entity, &event, engine.GetBusGraph(), engine.GetEngine()));
  engine.RenderBlocks(4, &manager, nullptr);

  plAudioProfilingSnapshot snapshot;
  manager.FillSnapshot(snapshot);

  manager.StopAll(true);
  engine.RenderBlocks(2, &manager, nullptr);

  if (!PL_TEST_INT(snapshot.m_Voices.GetCount(), 1))
    return;

  const plAudioVoiceSnapshotEntry& voice = snapshot.m_Voices[0];
  PL_TEST_BOOL(voice.m_bAcousticPath);
  PL_TEST_INT(voice.m_uiPathFlags, plAudioAcousticPathFlags::NoWayRound);
  PL_TEST_FLOAT(voice.m_fObstruction, 0.4f, 0.0001f);
  for (plUInt32 b = 0; b < 3; ++b)
  {
    PL_TEST_FLOAT(voice.m_fAcousticDb[b], kConcreteDb[b], 0.01f);
    PL_TEST_FLOAT(voice.m_fDirectDb[b], fDirect[b], 0.01f);
  }

  plDataBuffer buffer;
  {
    plMemoryStreamContainerWrapperStorage<plDataBuffer> storage(&buffer);
    plMemoryStreamWriter writer(&storage);
    snapshot.Write(writer);
  }
  PL_TEST_INT(buffer[0], plAudioProfilingSnapshot::kSnapshotVersion);

  {
    plAudioProfilingSnapshot read;
    plRawMemoryStreamReader reader(buffer);
    PL_TEST_RESULT(read.Read(reader));
    if (PL_TEST_INT(read.m_Voices.GetCount(), 1))
    {
      const plAudioVoiceSnapshotEntry& readVoice = read.m_Voices[0];
      PL_TEST_BOOL(readVoice.m_bAcousticPath);
      PL_TEST_INT(readVoice.m_uiPathFlags, voice.m_uiPathFlags);
      PL_TEST_FLOAT(readVoice.m_fObstruction, voice.m_fObstruction, 0.0f);
      for (plUInt32 b = 0; b < 3; ++b)
      {
        PL_TEST_FLOAT(readVoice.m_fAcousticDb[b], voice.m_fAcousticDb[b], 0.0f);
        PL_TEST_FLOAT(readVoice.m_fDirectDb[b], voice.m_fDirectDb[b], 0.0f);
      }
    }

    // a cut inside the new section is rejected
    plRawMemoryStreamReader cut(buffer.GetData(), buffer.GetCount() - 5);
    PL_TEST_BOOL(read.Read(cut).Failed());
  }

  // version 5: the same bytes without the occlusion section (flag, flags, obstruction and six band values per voice)
  {
    constexpr plUInt32 uiSectionBytes = 1 + 4 + 4 + 6 * 4;
    plDataBuffer older = buffer;
    older[0] = 5;
    older.SetCount(older.GetCount() - uiSectionBytes);

    plAudioProfilingSnapshot read;
    plRawMemoryStreamReader reader(older);
    PL_TEST_RESULT(read.Read(reader));
    if (PL_TEST_INT(read.m_Voices.GetCount(), 1))
    {
      PL_TEST_BOOL(!read.m_Voices[0].m_bAcousticPath);
      PL_TEST_FLOAT(read.m_Voices[0].m_fObstruction, 0.0f, 0.0f);
    }
  }
}
