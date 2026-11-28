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

constexpr plTypeVersion kVersion_AudioHrtfDemoComponent = 1;

// clang-format off
PL_BEGIN_COMPONENT_TYPE(plAudioHrtfDemoComponent, kVersion_AudioHrtfDemoComponent, plComponentMode::Static)
{
  PL_BEGIN_PROPERTIES
  {
    PL_MEMBER_PROPERTY("ToggleKey", m_sToggleKey)->AddAttributes(new plDefaultValueAttribute(plStringView("keyboard_h"))),
    PL_MEMBER_PROPERTY("ShowLabels", m_bShowLabels)->AddAttributes(new plDefaultValueAttribute(true)),
    PL_MEMBER_PROPERTY("ListenerFollowsGameCamera", m_bListenerFollowsGameCamera)->AddAttributes(new plDefaultValueAttribute(true)),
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
      default:
        return "panned";
    }
  }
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
}

void plAudioHrtfDemoComponent::DeserializeComponent(plWorldReader& inout_stream)
{
  SUPER::DeserializeComponent(inout_stream);

  auto& s = inout_stream.GetStream();
  s.ReadVersion(kVersion_AudioHrtfDemoComponent);
  s >> m_sToggleKey;
  s >> m_bShowLabels;
  s >> m_bListenerFollowsGameCamera;
}

void plAudioHrtfDemoComponent::OnSimulationStarted()
{
  SUPER::OnSimulationStarted();

  if (const plCVarInt* pMode = FindIntCVar("PlasmaAudio.HeadphoneMode"))
    m_iModeBefore = pMode->GetValue();

  m_bModeChanged = false;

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

  for (const plAudioVoiceSnapshotEntry& voice : snapshot.m_Voices)
  {
    const bool bReal = voice.m_uiState == plAudioVoiceSnapshotEntry::Real;
    if (bReal)
      ++m_TierCounts[plMath::Min<plUInt32>(voice.m_uiSpatializerTier, 3)];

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
    plDebugRenderer::Draw2DText(context, "speaker panning: left and right only", plVec2I32(20, y), s_OffColor, 14);
  }
  y += 22;

  if (pBackend != nullptr)
  {
    plDebugRenderer::Draw2DText(context, pBackend->GetHeadphoneModeReason().GetView(), plVec2I32(20, y), s_DimColor, 14);
    y += 20;
  }

  plStringBuilder sCounts;
  sCounts.SetFormat("Voices: {} Full, {} Lite, {} Pan, {} panned", m_TierCounts[0], m_TierCounts[1], m_TierCounts[2], m_TierCounts[3]);
  plDebugRenderer::Draw2DText(context, sCounts, plVec2I32(20, y), s_DimColor, 14);
  y += 20;

  if (!m_sToggleKey.IsEmpty())
  {
    plStringBuilder sKey = m_sToggleKey;
    sKey.TrimWordStart("keyboard_");
    sKey.ToUpper();

    plStringBuilder sHint;
    sHint.SetFormat("Press {} to switch (listen on headphones)", sKey);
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
