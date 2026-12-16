#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Foundation/Configuration/CVar.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/Utilities/Stats.h>
#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/MiniAudioAtlData.h>
#include <PlasmaAudioPlugin/MiniAudioSingleton.h>
#include <PlasmaAudioPlugin/Profiling/AudioProfilingSnapshot.h>
#include <PlasmaAudioPlugin/Scripting/ScriptExtensionClass_PlasmaAudio.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicSpatializer.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioSoundField.h>
#include <PlasmaAudioTest/Harness/OfflineAudio.h>

#include <cmath>

// What the editor sees of the sound fields: the profiler snapshot's sound field section (version 7, and version 6 data
// still reads), the covariance the fields measure only while profiling, the energy map that points at a source, and the
// script functions of a settings screen.

namespace plAmbiProfilerTestDetail
{
  constexpr double s_fPi = 3.14159265358979323846;

  void WriteSnapshot(const plAudioProfilingSnapshot& snapshot, plDataBuffer& out_buffer)
  {
    out_buffer.Clear();
    plMemoryStreamContainerWrapperStorage<plDataBuffer> storage(&out_buffer);
    plMemoryStreamWriter writer(&storage);
    snapshot.Write(writer);
  }

  /// The cell of the energy map with the most energy.
  void FindPeak(const float* pMap, plUInt32& out_uiRow, plUInt32& out_uiCol)
  {
    float fMax = -1.0f;
    for (plUInt32 row = 0; row < plAudioSoundFieldManager::EnergyMapHeight; ++row)
    {
      for (plUInt32 col = 0; col < plAudioSoundFieldManager::EnergyMapWidth; ++col)
      {
        const float fValue = pMap[row * plAudioSoundFieldManager::EnergyMapWidth + col];
        if (fValue > fMax)
        {
          fMax = fValue;
          out_uiRow = row;
          out_uiCol = col;
        }
      }
    }
  }

  /// The ambiX direction at the centre of an energy map cell.
  plVec3 CellDirection(plUInt32 uiRow, plUInt32 uiCol)
  {
    const double fElevation = s_fPi * (0.5 - (uiRow + 0.5) / plAudioSoundFieldManager::EnergyMapHeight);
    const double fAzimuth = 2.0 * s_fPi * (uiCol + 0.5) / plAudioSoundFieldManager::EnergyMapWidth;
    return plVec3(static_cast<float>(std::cos(fElevation) * std::cos(fAzimuth)), static_cast<float>(std::cos(fElevation) * std::sin(fAzimuth)), static_cast<float>(std::sin(fElevation)));
  }

  double AngleBetween(const plVec3& a, const plVec3& b)
  {
    return std::acos(plMath::Clamp(static_cast<double>(a.GetNormalized().Dot(b.GetNormalized())), -1.0, 1.0)) * 180.0 / s_fPi;
  }

  /// A quad engine with sound fields of order 3 and the speaker spatializer active.
  struct FieldRig
  {
    plOfflineAudioEngine m_Engine;
    plAudioSoundFieldManager m_Fields;
    plAudioAmbisonicSpatializer m_Ambi;
    bool m_bValid = false;

    FieldRig()
      : m_Engine(4)
    {
      if (!m_Engine.IsValid())
        return;

      ma_engine_listener_set_direction(m_Engine.GetEngine(), 0, 1.0f, 0.0f, 0.0f);
      ma_engine_listener_set_world_up(m_Engine.GetEngine(), 0, 0.0f, 0.0f, -1.0f);

      plAudioSoundFieldDecoder decoder;
      if (plAudioSoundFieldDecoder::MakeSpeakerDecoder(m_Engine.GetEngine(), 3, decoder).Failed())
        return;
      if (m_Fields.Prepare(m_Engine.GetEngine(), std::move(decoder)).Failed())
        return;
      if (m_Ambi.Prepare(&m_Fields, m_Engine.GetChannels()).Failed())
        return;

      plAudioSpatializer::SetActive(&m_Ambi);
      m_bValid = true;
    }

    ~FieldRig()
    {
      plAudioSpatializer::SetActive(nullptr);
      m_Fields.Shutdown();
    }
  };

  void CreateNoiseLoop(plStringView sId)
  {
    plDynamicArray<float> noise;
    noise.SetCountUninitialized(48000);
    plUInt32 uiState = 12345u;
    for (float& fSample : noise)
    {
      uiState = uiState * 1664525u + 1013904223u;
      fSample = 0.3f * (static_cast<float>(uiState >> 8) / static_cast<float>(1u << 23) - 1.0f);
    }

    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(noise);
    res.m_Desc.m_uiMaxInstances = 0;
    res.m_Desc.m_eStealing = plAudioEventStealingMode::None;
    res.m_Desc.m_bSpatialize = true;
    res.m_Desc.m_eAttenuationCurve = plAudioAttenuationCurve::None;
    res.m_Desc.m_Instruments[0].m_bLoop = true;
    plAudioTestUtils::CreateEventResource(sId, std::move(res));
  }
} // namespace plAmbiProfilerTestDetail

using namespace plAmbiProfilerTestDetail;

PL_CREATE_SIMPLE_TEST(Ambisonics, SnapshotRoundTripV7)
{
  plAudioProfilingSnapshot a;
  a.m_sSpatialMode = "Ambisonics";
  a.m_uiAmbisonicOrder = 3;
  a.m_bBinauralFields = true;
  a.m_uiSoundFieldPool = 4;
  a.m_uiAmbisonicVoices = 17;
  a.m_fSoundFieldMicroseconds = 23.5f;
  a.m_fAmbisonicEncodeMicroseconds = 9.25f;

  {
    plAudioSoundFieldSnapshotEntry& field = a.m_SoundFields.ExpandAndGetRef();
    field.m_sBus = "Effects";
    field.m_uiVoices = 12;
    field.m_bIdle = false;
    field.m_EnergyMap.SetCount(plAudioSoundFieldSnapshotEntry::EnergyMapWidth * plAudioSoundFieldSnapshotEntry::EnergyMapHeight);
    for (plUInt32 i = 0; i < field.m_EnergyMap.GetCount(); ++i)
      field.m_EnergyMap[i] = 0.25f * i;
  }
  {
    // not measured yet: no map
    plAudioSoundFieldSnapshotEntry& field = a.m_SoundFields.ExpandAndGetRef();
    field.m_sBus = "Ambience";
    field.m_uiVoices = 1;
    field.m_bIdle = true;
  }

  plDataBuffer buffer;
  WriteSnapshot(a, buffer);
  PL_TEST_INT(buffer[0], 7);

  plAudioProfilingSnapshot b;
  {
    plRawMemoryStreamReader reader(buffer);
    if (!PL_TEST_RESULT(b.Read(reader)))
      return;
  }

  PL_TEST_STRING(b.m_sSpatialMode, "Ambisonics");
  PL_TEST_INT(b.m_uiAmbisonicOrder, 3);
  PL_TEST_BOOL(b.m_bBinauralFields);
  PL_TEST_INT(b.m_uiSoundFieldPool, 4);
  PL_TEST_INT(b.m_uiAmbisonicVoices, 17);
  PL_TEST_FLOAT(b.m_fSoundFieldMicroseconds, 23.5f, 0.0f);
  PL_TEST_FLOAT(b.m_fAmbisonicEncodeMicroseconds, 9.25f, 0.0f);

  if (PL_TEST_INT(b.m_SoundFields.GetCount(), 2))
  {
    PL_TEST_STRING(b.m_SoundFields[0].m_sBus, "Effects");
    PL_TEST_INT(b.m_SoundFields[0].m_uiVoices, 12);
    PL_TEST_BOOL(!b.m_SoundFields[0].m_bIdle);
    if (PL_TEST_INT(b.m_SoundFields[0].m_EnergyMap.GetCount(), a.m_SoundFields[0].m_EnergyMap.GetCount()))
    {
      bool bSame = true;
      for (plUInt32 i = 0; i < b.m_SoundFields[0].m_EnergyMap.GetCount(); ++i)
        bSame = bSame && b.m_SoundFields[0].m_EnergyMap[i] == a.m_SoundFields[0].m_EnergyMap[i];
      PL_TEST_BOOL(bSame);
    }

    PL_TEST_STRING(b.m_SoundFields[1].m_sBus, "Ambience");
    PL_TEST_BOOL(b.m_SoundFields[1].m_bIdle);
    PL_TEST_BOOL(b.m_SoundFields[1].m_EnergyMap.IsEmpty());
  }

  // version 7 data that stops inside the sound field section is rejected
  {
    plRawMemoryStreamReader reader(buffer.GetData(), buffer.GetCount() - 1);
    PL_TEST_BOOL(b.Read(reader).Failed());
  }

  // version 6 data (the same snapshot without the section) still reads, as panning without fields
  {
    plAudioProfilingSnapshot plain;
    plDataBuffer v6;
    WriteSnapshot(plain, v6);

    // the empty section: mode string (count only), order, binaural flag, pool, voices, two costs, field count
    constexpr plUInt32 uiSectionBytes = 4 + 1 + 1 + 4 + 4 + 4 + 4 + 4;
    v6.SetCount(v6.GetCount() - uiSectionBytes);
    v6[0] = 6;

    plAudioProfilingSnapshot read;
    read.m_sSpatialMode = "stale";
    read.m_uiAmbisonicOrder = 2;
    plRawMemoryStreamReader reader(v6);
    PL_TEST_RESULT(read.Read(reader));
    PL_TEST_BOOL(read.m_sSpatialMode.IsEmpty());
    PL_TEST_INT(read.m_uiAmbisonicOrder, 0);
    PL_TEST_BOOL(read.m_SoundFields.IsEmpty());
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, EnergyMap)
{
  // a covariance of a single plane wave peaks in the map's cell around its direction, for every order
  const plVec3 directions[] = {plVec3(1, 0, 0), plVec3(0, 1, 0), plVec3(0, -1, 0), plVec3(-1, 0, 0), plVec3(0.5f, 0.5f, 0.7f), plVec3(0.3f, -0.8f, -0.5f)};

  float map[plAudioSoundFieldManager::EnergyMapWidth * plAudioSoundFieldManager::EnergyMapHeight];
  float y[plAudioAmbisonics::MaxChannels];
  float covariance[plAudioAmbisonics::MaxChannels * plAudioAmbisonics::MaxChannels];

  for (plUInt32 uiOrder = 1; uiOrder <= plAudioAmbisonics::MaxOrder; ++uiOrder)
  {
    const plUInt32 n = plAudioAmbisonics::GetNumChannels(uiOrder);
    double fWorst = 0.0;

    for (const plVec3& vDirection : directions)
    {
      plAudioAmbisonics::EncodeSn3d(uiOrder, vDirection.GetNormalized(), y);
      for (plUInt32 r = 0; r < n; ++r)
        for (plUInt32 c = 0; c < n; ++c)
          covariance[r * n + c] = y[r] * y[c];

      plAudioSoundFieldManager::ComputeEnergyMap(uiOrder, covariance, map);

      plUInt32 uiRow = 0, uiCol = 0;
      FindPeak(map, uiRow, uiCol);
      fWorst = plMath::Max(fWorst, AngleBetween(CellDirection(uiRow, uiCol), vDirection));
    }

    // the cells are 11.25 degrees wide: the peak cell's centre is within a cell of the source
    plTestFramework::Output(plTestOutput::Message, "Ambisonics/EnergyMap: order %u, worst peak %.1f degrees off", uiOrder, fWorst);
    PL_TEST_BOOL(fWorst < 12.0);
  }
}

PL_CREATE_SIMPLE_TEST(Ambisonics, ProfilerGate)
{
  // the fields sum no covariance while profiling is off, and while it is on the map of a voice to the front left peaks
  // there
  FieldRig rig;
  if (!PL_TEST_BOOL(rig.m_bValid))
    return;

  CreateNoiseLoop("PlasmaAudioTest:AmbiProfiler");

  plPlasmaAudioEventManager manager;
  plPlasmaAudioEntityData entity(600);

  // 60 degrees to the left: Plasma's +y is to the right
  const double fAzimuth = 60.0 * s_fPi / 180.0;
  entity.m_LastTransform.m_vPosition = plVec3(static_cast<float>(std::cos(fAzimuth)), static_cast<float>(-std::sin(fAzimuth)), 0.0f) * 2.0f;

  plPlasmaAudioEventData eventData;
  if (!PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:AmbiProfiler", &entity, &eventData, rig.m_Engine.GetBusGraph(), rig.m_Engine.GetEngine())))
    return;

  PL_TEST_BOOL(!rig.m_Fields.IsProfiling());
  rig.m_Engine.RenderBlocks(6, &manager, nullptr);
  {
    const plAudioSoundFieldManager::Stats first = rig.m_Fields.TakeStats();
    rig.m_Engine.RenderBlocks(6, &manager, nullptr);
    const plAudioSoundFieldManager::Stats second = rig.m_Fields.TakeStats();

    if (PL_TEST_INT(first.m_Fields.GetCount(), 1) && PL_TEST_INT(second.m_Fields.GetCount(), 1))
    {
      PL_TEST_BOOL(first.m_Fields[0].m_Covariance.IsEmpty());
      PL_TEST_BOOL(second.m_Fields[0].m_Covariance.IsEmpty());
    }
  }

  rig.m_Fields.SetProfiling(true);
  rig.m_Fields.TakeStats(); // asks the device thread for a sum
  rig.m_Engine.RenderBlocks(10, &manager, nullptr);

  const plAudioSoundFieldManager::Stats stats = rig.m_Fields.TakeStats();
  if (PL_TEST_INT(stats.m_Fields.GetCount(), 1) && PL_TEST_INT(stats.m_Fields[0].m_Covariance.GetCount(), 16 * 16))
  {
    const plDynamicArray<float>& covariance = stats.m_Fields[0].m_Covariance;
    PL_TEST_BOOL(covariance[0] > 0.0f);

    // symmetric
    float fAsymmetry = 0.0f;
    for (plUInt32 r = 0; r < 16; ++r)
      for (plUInt32 c = 0; c < 16; ++c)
        fAsymmetry = plMath::Max(fAsymmetry, plMath::Abs(covariance[r * 16 + c] - covariance[c * 16 + r]));
    PL_TEST_FLOAT(fAsymmetry, 0.0f, 0.0f);

    float map[plAudioSoundFieldManager::EnergyMapWidth * plAudioSoundFieldManager::EnergyMapHeight];
    plAudioSoundFieldManager::ComputeEnergyMap(3, covariance.GetData(), map);

    plUInt32 uiRow = 0, uiCol = 0;
    FindPeak(map, uiRow, uiCol);

    // the field is in ambiX listener space: 60 degrees to the left is +60 degrees azimuth
    const plVec3 vExpected(static_cast<float>(std::cos(fAzimuth)), static_cast<float>(std::sin(fAzimuth)), 0.0f);
    const double fError = AngleBetween(CellDirection(uiRow, uiCol), vExpected);
    plTestFramework::Output(plTestOutput::Message, "Ambisonics/ProfilerGate: map peak at row %u, column %u, %.1f degrees from the source", uiRow, uiCol, fError);
    PL_TEST_BOOL(fError < 15.0);
  }

  // off again: no more sums
  rig.m_Fields.SetProfiling(false);
  rig.m_Engine.RenderBlocks(4, &manager, nullptr);
  const plAudioSoundFieldManager::Stats off = rig.m_Fields.TakeStats();
  if (PL_TEST_INT(off.m_Fields.GetCount(), 1))
  {
    PL_TEST_BOOL(off.m_Fields[0].m_Covariance.IsEmpty());
  }

  manager.StopAll(true);
  rig.m_Engine.RenderBlocks(4, &manager, nullptr);
}

PL_CREATE_SIMPLE_TEST(Ambisonics, ScriptApi)
{
  // the functions are offered to scripts and change the Save cvars a settings screen keeps, within range
  const plRTTI* pType = plGetStaticRTTI<plScriptExtensionClass_PlasmaAudio>();
  const char* szFunctions[] = {"SetSpatialMode", "GetSpatialMode", "SetAmbisonicOrder", "GetAmbisonicOrder", "IsAmbisonicActive", "GetVoiceCount", "GetVoiceEntity", "GetVoiceTier", "IsVoiceReal"};
  for (const char* szName : szFunctions)
  {
    bool bFound = false;
    for (const plAbstractFunctionProperty* pFunction : pType->GetFunctions())
      bFound = bFound || plStringUtils::IsEqual(pFunction->GetPropertyName(), szName);
    PL_TEST_BOOL_MSG(bFound, "%s is not a script function", szName);
  }

  plCVarInt* pMode = static_cast<plCVarInt*>(plCVar::FindCVarByName("PlasmaAudio.SpatialMode"));
  plCVarInt* pOrder = static_cast<plCVarInt*>(plCVar::FindCVarByName("PlasmaAudio.AmbisonicOrder"));
  if (!PL_TEST_BOOL(pMode != nullptr && pOrder != nullptr))
    return;

  const int iOldMode = pMode->GetValue();
  const int iOldOrder = pOrder->GetValue();

  plScriptExtensionClass_PlasmaAudio::SetSpatialMode(1);
  PL_TEST_INT(pMode->GetValue(), 1);
  PL_TEST_INT(plScriptExtensionClass_PlasmaAudio::GetSpatialMode(), 1);

  plScriptExtensionClass_PlasmaAudio::SetSpatialMode(9);
  PL_TEST_INT(pMode->GetValue(), 2);

  plScriptExtensionClass_PlasmaAudio::SetSpatialMode(-5);
  PL_TEST_INT(pMode->GetValue(), -1);

  plScriptExtensionClass_PlasmaAudio::SetAmbisonicOrder(7);
  PL_TEST_INT(pOrder->GetValue(), 3);
  plScriptExtensionClass_PlasmaAudio::SetAmbisonicOrder(0);
  PL_TEST_INT(pOrder->GetValue(), 1);
  plScriptExtensionClass_PlasmaAudio::SetAmbisonicOrder(2);
  PL_TEST_INT(pOrder->GetValue(), 2);
  PL_TEST_INT(plScriptExtensionClass_PlasmaAudio::GetAmbisonicOrder(), 2);

  // with no output running, nothing is rendered into sound fields
  const plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton();
  PL_TEST_BOOL(plScriptExtensionClass_PlasmaAudio::IsAmbisonicActive() == (pBackend != nullptr && pBackend->IsAmbisonicActive()));

  *pMode = iOldMode;
  *pOrder = iOldOrder;

  // the voices come from the published profiler snapshot; a test snapshot stands in for the middleware's
  if (!PL_TEST_BOOL_MSG(!plStats::GetStat("PlasmaAudio/VoiceSnapshot").IsValid(), "a profiler snapshot is published already"))
    return;

  PL_TEST_INT(plScriptExtensionClass_PlasmaAudio::GetVoiceCount(), 0);

  plAudioProfilingSnapshot snapshot;
  {
    plAudioVoiceSnapshotEntry& field = snapshot.m_Voices.ExpandAndGetRef();
    field.m_sEntity = "Orders - Order 3";
    field.m_uiState = plAudioVoiceSnapshotEntry::Real;
    field.m_uiSpatializerTier = 3;

    plAudioVoiceSnapshotEntry& panned = snapshot.m_Voices.ExpandAndGetRef();
    panned.m_uiState = plAudioVoiceSnapshotEntry::Virtual;
  }

  plDataBuffer buffer;
  plAmbiProfilerTestDetail::WriteSnapshot(snapshot, buffer);
  plStats::SetStat("PlasmaAudio/VoiceSnapshot", plVariant(buffer));

  PL_TEST_INT(plScriptExtensionClass_PlasmaAudio::GetVoiceCount(), 2);
  PL_TEST_STRING(plScriptExtensionClass_PlasmaAudio::GetVoiceEntity(0), "Orders - Order 3");
  PL_TEST_INT(plScriptExtensionClass_PlasmaAudio::GetVoiceTier(0), 3);
  PL_TEST_BOOL(plScriptExtensionClass_PlasmaAudio::IsVoiceReal(0));
  PL_TEST_STRING(plScriptExtensionClass_PlasmaAudio::GetVoiceEntity(1), "");
  PL_TEST_INT(plScriptExtensionClass_PlasmaAudio::GetVoiceTier(1), -1);
  PL_TEST_BOOL(!plScriptExtensionClass_PlasmaAudio::IsVoiceReal(1));

  // out of range: nothing, not a crash
  PL_TEST_STRING(plScriptExtensionClass_PlasmaAudio::GetVoiceEntity(2), "");
  PL_TEST_INT(plScriptExtensionClass_PlasmaAudio::GetVoiceTier(-1), -1);
  PL_TEST_BOOL(!plScriptExtensionClass_PlasmaAudio::IsVoiceReal(5));

  // once the snapshot is gone, the next count reads none
  plStats::RemoveStat("PlasmaAudio/VoiceSnapshot");
  PL_TEST_INT(plScriptExtensionClass_PlasmaAudio::GetVoiceCount(), 0);
  PL_TEST_STRING(plScriptExtensionClass_PlasmaAudio::GetVoiceEntity(0), "");
}
