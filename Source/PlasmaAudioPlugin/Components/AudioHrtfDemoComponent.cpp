#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <AudioSystem/Components/AudioTriggerComponent.h>
#include <Core/Input/InputManager.h>
#include <Core/World/World.h>
#include <Core/WorldSerializer/WorldReader.h>
#include <Core/WorldSerializer/WorldWriter.h>
#include <Foundation/Configuration/CVar.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/Utilities/Stats.h>
#include <PlasmaAudioPlugin/Components/AudioHrtfDemoComponent.h>
#include <PlasmaAudioPlugin/MiniAudioSingleton.h>
#include <PlasmaAudioPlugin/Profiling/AudioProfilingSnapshot.h>
#include <Core/Interfaces/SoundInterface.h>
#include <Foundation/Configuration/Singleton.h>
#include <RendererCore/Debug/DebugRenderer.h>
#include <RendererCore/Pipeline/View.h>
#include <RendererCore/RenderWorld/RenderWorld.h>

// 2: the spatial mode and order keys and the swarm
constexpr plTypeVersion kVersion_AudioHrtfDemoComponent = 2;

// clang-format off
PL_BEGIN_COMPONENT_TYPE(plAudioHrtfDemoComponent, kVersion_AudioHrtfDemoComponent, plComponentMode::Static)
{
  PL_BEGIN_PROPERTIES
  {
    PL_MEMBER_PROPERTY("ToggleKey", m_sToggleKey)->AddAttributes(new plDefaultValueAttribute(plStringView("keyboard_h"))),
    PL_MEMBER_PROPERTY("ShowLabels", m_bShowLabels)->AddAttributes(new plDefaultValueAttribute(true)),
    PL_MEMBER_PROPERTY("ListenerFollowsGameCamera", m_bListenerFollowsGameCamera)->AddAttributes(new plDefaultValueAttribute(true)),
    PL_MEMBER_PROPERTY("SpatialModeKey", m_sSpatialModeKey)->AddAttributes(new plDefaultValueAttribute(plStringView("keyboard_m"))),
    PL_MEMBER_PROPERTY("OrderKey", m_sOrderKey)->AddAttributes(new plDefaultValueAttribute(plStringView("keyboard_o"))),
    PL_MEMBER_PROPERTY("SwarmEvent", m_sSwarmEvent)->AddAttributes(new plDynamicStringEnumAttribute("AudioSystem.Trigger")),
    PL_MEMBER_PROPERTY("SwarmCount", m_uiSwarmCount)->AddAttributes(new plDefaultValueAttribute(128), new plClampValueAttribute(0, 512)),
    PL_MEMBER_PROPERTY("SwarmRadius", m_fSwarmRadius)->AddAttributes(new plDefaultValueAttribute(12.0f), new plClampValueAttribute(1.0f, 100.0f), new plSuffixAttribute(" m")),
  }
  PL_END_PROPERTIES;
  PL_BEGIN_ATTRIBUTES
  {
    new plCategoryAttribute("Audio/PlasmaAudio"),
  }
  PL_END_ATTRIBUTES;
}
PL_END_COMPONENT_TYPE;
// clang-format on

namespace
{
  const plColor s_OnColor = plColorGammaUB(105, 219, 124);
  const plColor s_OffColor = plColorGammaUB(255, 170, 80);
  const plColor s_TextColor = plColorGammaUB(230, 230, 235);
  const plColor s_DimColor = plColorGammaUB(150, 150, 160);
  const plColor s_GuideColor = plColorGammaUB(120, 160, 255, 140);

  constexpr plUInt8 kNoTier = plAudioVoiceSnapshotEntry::NoSpatializerTier;

  plCVarInt* FindIntCVar(plStringView sName)
  {
    plCVar* pCVar = plCVar::FindCVarByName(sName);
    return pCVar != nullptr && pCVar->GetType() == plCVarType::Int ? static_cast<plCVarInt*>(pCVar) : nullptr;
  }

  plStringView TierName(plUInt8 uiTier)
  {
    switch (uiTier)
    {
      case 0:
        return "Full HRTF";
      case 1:
        return "Lite (left/right only)";
      case 2:
        return "Pan";
      case 3:
        return "Ambi (sound field)";
      default:
        return "panned";
    }
  }

  /// the runtime sources of the swarm, which are not labelled
  constexpr const char* s_szSwarmName = "Swarm";

  /// the swarm starts this many sources per frame at most, so their loads and starts do not all land in one update
  constexpr plUInt32 s_uiSwarmStartsPerFrame = 4;
} // namespace

plAudioHrtfDemoComponent::plAudioHrtfDemoComponent() = default;
plAudioHrtfDemoComponent::~plAudioHrtfDemoComponent() = default;

void plAudioHrtfDemoComponent::SerializeComponent(plWorldWriter& inout_stream) const
{
  SUPER::SerializeComponent(inout_stream);

  auto& s = inout_stream.GetStream();
  s.WriteVersion(kVersion_AudioHrtfDemoComponent);
  s << m_sToggleKey;
  s << m_bShowLabels;
  s << m_bListenerFollowsGameCamera;

  // version 2
  s << m_sSpatialModeKey;
  s << m_sOrderKey;
  s << m_sSwarmEvent;
  s << m_uiSwarmCount;
  s << m_fSwarmRadius;
}

void plAudioHrtfDemoComponent::DeserializeComponent(plWorldReader& inout_stream)
{
  SUPER::DeserializeComponent(inout_stream);

  auto& s = inout_stream.GetStream();
  const plTypeVersion uiVersion = s.ReadVersion(kVersion_AudioHrtfDemoComponent);
  s >> m_sToggleKey;
  s >> m_bShowLabels;
  s >> m_bListenerFollowsGameCamera;

  if (uiVersion >= 2)
  {
    s >> m_sSpatialModeKey;
    s >> m_sOrderKey;
    s >> m_sSwarmEvent;
    s >> m_uiSwarmCount;
    s >> m_fSwarmRadius;
  }
}

void plAudioHrtfDemoComponent::OnSimulationStarted()
{
  SUPER::OnSimulationStarted();

  if (const plCVarInt* pMode = FindIntCVar("PlasmaAudio.HeadphoneMode"))
    m_iModeBefore = pMode->GetValue();
  if (const plCVarInt* pSpatialMode = FindIntCVar("PlasmaAudio.SpatialMode"))
    m_iSpatialModeBefore = pSpatialMode->GetValue();
  if (const plCVarInt* pLowTier = FindIntCVar("PlasmaAudio.HrtfLowTier"))
    m_iLowTierBefore = pLowTier->GetValue();
  if (const plCVarInt* pOrder = FindIntCVar("PlasmaAudio.AmbisonicOrder"))
    m_iOrderBefore = pOrder->GetValue();

  m_bModeChanged = false;
  m_bSpatialModeChanged = false;
  m_bOrderChanged = false;

  SpawnSwarm();

  // the tiers are read from the Audio Profiler's voice snapshot
  if (plCVarInt* pHz = FindIntCVar("PlasmaAudio.ProfilerSnapshotHz"); pHz != nullptr && pHz->GetValue() <= 0)
  {
    *pHz = 10;
    m_bSnapshotTurnedOn = true;
  }
}

void plAudioHrtfDemoComponent::OnDeactivated()
{
  // the mode cvar is saved with the player's settings: the demo must not change it for good
  if (m_bModeChanged)
  {
    if (plCVarInt* pMode = FindIntCVar("PlasmaAudio.HeadphoneMode"))
      *pMode = m_iModeBefore;

    m_bModeChanged = false;
  }

  if (m_bSpatialModeChanged)
  {
    if (plCVarInt* pSpatialMode = FindIntCVar("PlasmaAudio.SpatialMode"))
      *pSpatialMode = m_iSpatialModeBefore;
    if (plCVarInt* pLowTier = FindIntCVar("PlasmaAudio.HrtfLowTier"))
      *pLowTier = m_iLowTierBefore;

    m_bSpatialModeChanged = false;
  }

  if (m_bOrderChanged)
  {
    if (plCVarInt* pOrder = FindIntCVar("PlasmaAudio.AmbisonicOrder"))
      *pOrder = m_iOrderBefore;

    m_bOrderChanged = false;
  }

  DestroySwarm();

  if (m_bSnapshotTurnedOn)
  {
    if (plCVarInt* pHz = FindIntCVar("PlasmaAudio.ProfilerSnapshotHz"))
      *pHz = 0;

    m_bSnapshotTurnedOn = false;
  }

  m_Voices.Clear();

  SUPER::OnDeactivated();
}

void plAudioHrtfDemoComponent::Update()
{
  // the editor's engine process has no keyboard: the Try variant does not warn about a slot that does not exist
  plKeyState::Enum keyState = plKeyState::Up;
  float fKeyValue = 0.0f;
  if (!m_sToggleKey.IsEmpty() && plInputManager::TryGetInputSlotState(m_sToggleKey, keyState, fKeyValue) && keyState == plKeyState::Pressed)
  {
    ToggleMode();
  }

  if (!m_sSpatialModeKey.IsEmpty() && plInputManager::TryGetInputSlotState(m_sSpatialModeKey, keyState, fKeyValue) && keyState == plKeyState::Pressed)
  {
    SwitchSpatialMode();
  }

  if (!m_sOrderKey.IsEmpty() && plInputManager::TryGetInputSlotState(m_sOrderKey, keyState, fKeyValue) && keyState == plKeyState::Pressed)
  {
    StepOrder();
  }

  StartSwarm();

  if (m_bListenerFollowsGameCamera)
  {
    FollowGameCamera();
  }

  ReadSnapshot();
  DrawPanel();

  if (m_bShowLabels)
  {
    DrawSources();
  }
}

void plAudioHrtfDemoComponent::FollowGameCamera()
{
  // only the game's view: while the editor simulates, the editor camera already is the listener (its views are
  // EditorView), and a second source would make the listener jump between the two
  const plView* pView = plRenderWorld::GetViewByUsageHint(plCameraUsageHint::MainView, plCameraUsageHint::None, GetWorld());
  if (pView == nullptr)
    return;

  plSoundInterface* pSound = plSingletonRegistry::GetSingletonInstance<plSoundInterface>();
  if (pSound == nullptr)
    return;

  const plCamera* pCamera = pView->GetCamera();
  pSound->SetListener(-1, pCamera->GetPosition(), pCamera->GetDirForwards(), pCamera->GetDirUp(), plVec3::MakeZero());
}

void plAudioHrtfDemoComponent::ToggleMode()
{
  plCVarInt* pMode = FindIntCVar("PlasmaAudio.HeadphoneMode");
  if (pMode == nullptr)
    return;

  const plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton();
  const bool bHeadphones = pBackend != nullptr && pBackend->IsHeadphoneOutput();

  *pMode = static_cast<plInt32>(bHeadphones ? plAudioHeadphoneMode::Speakers : plAudioHeadphoneMode::Headphones);
  m_bModeChanged = true;
}

void plAudioHrtfDemoComponent::SwitchSpatialMode()
{
  const plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton();
  if (pBackend == nullptr)
    return;

  if (pBackend->IsHeadphoneOutput())
  {
    // headphones: the voices below the Full cap go to the binaural sound field (Ambi) or to Lite
    if (plCVarInt* pLowTier = FindIntCVar("PlasmaAudio.HrtfLowTier"))
    {
      *pLowTier = pLowTier->GetValue() == static_cast<plInt32>(plAudioHrtfLowTier::Ambi) ? static_cast<plInt32>(plAudioHrtfLowTier::Lite) : static_cast<plInt32>(plAudioHrtfLowTier::Ambi);
      m_bSpatialModeChanged = true;
    }
    return;
  }

  if (plCVarInt* pSpatialMode = FindIntCVar("PlasmaAudio.SpatialMode"))
  {
    *pSpatialMode = static_cast<plInt32>(pBackend->IsAmbisonicActive() ? plAudioSpatialMode::Panning : plAudioSpatialMode::Ambisonics);
    m_bSpatialModeChanged = true;
  }
}

void plAudioHrtfDemoComponent::StepOrder()
{
  plCVarInt* pOrder = FindIntCVar("PlasmaAudio.AmbisonicOrder");
  if (pOrder == nullptr)
    return;

  *pOrder = plMath::Clamp(pOrder->GetValue(), 1, 3) % 3 + 1;
  m_bOrderChanged = true;
}

void plAudioHrtfDemoComponent::SpawnSwarm()
{
  DestroySwarm();

  if (m_sSwarmEvent.IsEmpty() || m_uiSwarmCount == 0)
    return;

  plWorld* pWorld = GetWorld();
  m_Swarm.Reserve(m_uiSwarmCount);

  // every source of the swarm is mixed for real, with room for the scene's own; put back with the swarm
  constexpr plInt32 iSceneVoices = 16;
  if (plCVarInt* pMaxReal = FindIntCVar("PlasmaAudio.MaxRealVoices"); pMaxReal != nullptr && pMaxReal->GetValue() < static_cast<plInt32>(m_uiSwarmCount) + iSceneVoices)
  {
    m_iMaxRealVoicesBefore = pMaxReal->GetValue();
    *pMaxReal = static_cast<plInt32>(m_uiSwarmCount) + iSceneVoices;
  }

  // a Fibonacci spiral from a little below the horizon to nearly overhead, so the sources surround the listener without
  // sitting under the floor
  constexpr float fLowest = -0.25f;
  constexpr float fHighest = 0.95f;
  const plAngle goldenAngle = plAngle::MakeFromRadian(plMath::Pi<float>() * (3.0f - plMath::Sqrt(5.0f)));

  for (plUInt32 i = 0; i < m_uiSwarmCount; ++i)
  {
    const float z = plMath::Lerp(fLowest, fHighest, (static_cast<float>(i) + 0.5f) / static_cast<float>(m_uiSwarmCount));
    const float fRing = plMath::Sqrt(plMath::Max(0.0f, 1.0f - z * z));
    const plAngle azimuth = goldenAngle * static_cast<float>(i);

    plGameObjectDesc desc;
    desc.m_sName.Assign(s_szSwarmName);
    desc.m_hParent = GetOwner()->GetHandle();
    desc.m_bDynamic = true;
    desc.m_LocalPosition = plVec3(fRing * plMath::Cos(azimuth), fRing * plMath::Sin(azimuth), z) * m_fSwarmRadius;

    plGameObject* pObject = nullptr;
    const plGameObjectHandle hObject = pWorld->CreateObject(desc, pObject);

    plAudioTriggerComponent* pTrigger = nullptr;
    plAudioTriggerComponent::CreateComponent(pObject, pTrigger);
    pTrigger->SetPlayTrigger(m_sSwarmEvent);
    pTrigger->SetLooping(true);

    m_Swarm.PushBack(hObject);
  }

  m_uiSwarmStarted = 0;
}

void plAudioHrtfDemoComponent::StartSwarm()
{
  plUInt32 uiStarts = 0;
  while (m_uiSwarmStarted < m_Swarm.GetCount() && uiStarts < s_uiSwarmStartsPerFrame)
  {
    plGameObject* pObject = nullptr;
    plAudioTriggerComponent* pTrigger = nullptr;
    if (!GetWorld()->TryGetObject(m_Swarm[m_uiSwarmStarted], pObject) || !pObject->TryGetComponentOfBaseType(pTrigger))
    {
      ++m_uiSwarmStarted;
      continue;
    }

    // a trigger created this frame cannot play before its simulation has started: it is tried again next frame
    pTrigger->Play();
    if (!pTrigger->IsPlaying() && !pTrigger->IsStarting() && pTrigger->GetState() != plAudioSystemTriggerState::Loading)
      return;

    ++m_uiSwarmStarted;
    ++uiStarts;
  }
}

void plAudioHrtfDemoComponent::DestroySwarm()
{
  if (plWorld* pWorld = GetWorld())
  {
    for (const plGameObjectHandle& hObject : m_Swarm)
    {
      pWorld->DeleteObjectDelayed(hObject);
    }
  }

  m_Swarm.Clear();
  m_uiSwarmStarted = 0;

  if (m_iMaxRealVoicesBefore >= 0)
  {
    if (plCVarInt* pMaxReal = FindIntCVar("PlasmaAudio.MaxRealVoices"))
      *pMaxReal = m_iMaxRealVoicesBefore;

    m_iMaxRealVoicesBefore = -1;
  }
}

void plAudioHrtfDemoComponent::ReadSnapshot()
{
  const plTime tNow = plTime::Now();
  if (tNow - m_LastSnapshotRead < plTime::MakeFromMilliseconds(100))
    return;

  m_LastSnapshotRead = tNow;

  const plVariant& value = plStats::GetStat("PlasmaAudio/VoiceSnapshot");
  if (!value.IsA<plDataBuffer>())
    return;

  plAudioProfilingSnapshot snapshot;
  {
    plRawMemoryStreamReader reader(value.Get<plDataBuffer>());
    if (snapshot.Read(reader).Failed())
      return;
  }

  m_Voices.Clear();
  plMemoryUtils::ZeroFillArray(m_TierCounts);
  m_uiPannedVoices = 0;
  m_bAmbisonicsActive = snapshot.m_uiAmbisonicOrder > 0;
  m_uiAmbisonicOrder = snapshot.m_uiAmbisonicOrder;

  for (const plAudioVoiceSnapshotEntry& voice : snapshot.m_Voices)
  {
    const bool bReal = voice.m_uiState == plAudioVoiceSnapshotEntry::Real;
    if (bReal)
    {
      if (voice.m_uiSpatializerTier < PL_ARRAY_SIZE(m_TierCounts))
        ++m_TierCounts[voice.m_uiSpatializerTier];
      else
        ++m_uiPannedVoices;
    }

    if (voice.m_sEntity.IsEmpty())
      continue;

    // an entity can play several voices: a real one wins over a virtual one
    VoiceInfo& info = m_Voices[voice.m_sEntity];
    if (!info.m_bReal || bReal)
    {
      info.m_uiTier = voice.m_uiSpatializerTier;
      info.m_bReal = bReal;
    }
  }
}

void plAudioHrtfDemoComponent::DrawPanel()
{
  const plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton();
  const bool bHeadphones = pBackend != nullptr && pBackend->IsHeadphoneOutput();

  const plDebugRendererContext context(GetWorld());
  plInt32 y = 20;

  plDebugRenderer::Draw2DText(context, "Headphone mode demo", plVec2I32(20, y), s_TextColor, 20);
  y += 28;

  if (bHeadphones)
  {
    plDebugRenderer::Draw2DText(context, "HRTF ON", plVec2I32(20, y), s_OnColor, 20);
    y += 26;
    plDebugRenderer::Draw2DText(context, "front, back, above and below can be heard", plVec2I32(20, y), s_OnColor, 14);
  }
  else
  {
    plDebugRenderer::Draw2DText(context, "HRTF OFF", plVec2I32(20, y), s_OffColor, 20);
    y += 26;
    // on speakers the sound fields replace miniaudio's panning
    if (pBackend != nullptr && pBackend->IsAmbisonicActive())
      plDebugRenderer::Draw2DText(context, "speakers: sound fields decoded to the speaker layout", plVec2I32(20, y), s_OffColor, 14);
    else
      plDebugRenderer::Draw2DText(context, "speaker panning: left and right only", plVec2I32(20, y), s_OffColor, 14);
  }
  y += 22;

  if (pBackend != nullptr)
  {
    // a copy: the update thread may be rebuilding the output while the game thread draws
    const plString sReason = pBackend->GetHeadphoneModeReason();
    plDebugRenderer::Draw2DText(context, sReason.GetView(), plVec2I32(20, y), s_DimColor, 14);
    y += 20;
  }

  // the sound fields: on speakers instead of miniaudio's panning, on headphones below the Full cap
  {
    plStringBuilder sFields;
    if (m_bAmbisonicsActive)
      sFields.SetFormat("Ambisonic sound fields ON, order {} ({} channels)", m_uiAmbisonicOrder, (m_uiAmbisonicOrder + 1) * (m_uiAmbisonicOrder + 1));
    else
      sFields = bHeadphones ? "Ambisonic sound fields off: Lite below the Full cap" : "Ambisonic sound fields off: miniaudio's panning";
    plDebugRenderer::Draw2DText(context, sFields, plVec2I32(20, y), m_bAmbisonicsActive ? s_OnColor : s_OffColor, 14);
    y += 20;
  }

  plStringBuilder sCounts;
  sCounts.SetFormat("Voices: {} Full, {} Lite, {} Pan, {} Ambi, {} panned", m_TierCounts[0], m_TierCounts[1], m_TierCounts[2], m_TierCounts[3], m_uiPannedVoices);
  plDebugRenderer::Draw2DText(context, sCounts, plVec2I32(20, y), s_DimColor, 14);
  y += 20;

  auto KeyName = [](plStringView sSlot)
  {
    plStringBuilder sKey = sSlot;
    sKey.TrimWordStart("keyboard_");
    sKey.ToUpper();
    return sKey;
  };

  if (!m_sToggleKey.IsEmpty())
  {
    plStringBuilder sHint;
    sHint.SetFormat("Press {} to switch (listen on headphones)", KeyName(m_sToggleKey));
    plDebugRenderer::Draw2DText(context, sHint, plVec2I32(20, y), s_TextColor, 14);
    y += 20;
  }

  if (!m_sSpatialModeKey.IsEmpty())
  {
    plStringBuilder sHint;
    sHint.SetFormat(bHeadphones ? "Press {} for the sound fields or Lite below the Full cap" : "Press {} for the sound fields or miniaudio's panning", KeyName(m_sSpatialModeKey));
    plDebugRenderer::Draw2DText(context, sHint, plVec2I32(20, y), s_TextColor, 14);
    y += 20;
  }

  if (!m_sOrderKey.IsEmpty())
  {
    plStringBuilder sHint;
    sHint.SetFormat("Press {} to step the order 1, 2, 3", KeyName(m_sOrderKey));
    plDebugRenderer::Draw2DText(context, sHint, plVec2I32(20, y), s_TextColor, 14);
  }
}

void plAudioHrtfDemoComponent::DrawSources()
{
  const plDebugRendererContext context(GetWorld());
  const plVec3 vCenter = GetOwner()->GetGlobalPosition();

  plHybridArray<plDebugRenderer::Line, 16> lines;
  plHybridArray<const plGameObject*, 32> stack;
  stack.PushBack(GetOwner());

  while (!stack.IsEmpty())
  {
    const plGameObject* pObject = stack.PeekBack();
    stack.PopBack();

    for (auto it = pObject->GetChildren(); it.IsValid(); ++it)
    {
      stack.PushBack(it);
    }

    const plAudioTriggerComponent* pTrigger = nullptr;
    if (pObject == GetOwner() || !pObject->TryGetComponentOfBaseType(pTrigger) || !pTrigger->IsActive())
      continue;

    // the swarm is too many to label: the panel counts it
    if (pObject->GetName() == s_szSwarmName)
      continue;

    const plVec3 vPos = pObject->GetGlobalPosition();
    lines.PushBack(plDebugRenderer::Line(vCenter, vPos, s_GuideColor));

    plUInt8 uiTier = kNoTier;
    bool bPlaying = false;
    if (const VoiceInfo* pInfo = m_Voices.GetValue(pObject->GetName()))
    {
      uiTier = pInfo->m_uiTier;
      bPlaying = pInfo->m_bReal;
    }

    const plVec3 vLabel = vPos + plVec3(0, 0, 0.45f);
    plDebugRenderer::Draw3DText(context, pObject->GetName(), vLabel, s_TextColor, 20, plDebugTextHAlign::Center, plDebugTextVAlign::Bottom);

    const plColor tierColor = uiTier == 0 ? s_OnColor : (uiTier == kNoTier ? s_OffColor : s_DimColor);
    plDebugRenderer::Draw3DText(context, bPlaying ? TierName(uiTier) : plStringView("not playing"), vLabel, bPlaying ? tierColor : s_DimColor, 16, plDebugTextHAlign::Center, plDebugTextVAlign::Top);
  }

  if (!lines.IsEmpty())
  {
    plDebugRenderer::DrawLines(context, lines.GetArrayPtr(), plColor::White);
  }
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Components_AudioHrtfDemoComponent);
