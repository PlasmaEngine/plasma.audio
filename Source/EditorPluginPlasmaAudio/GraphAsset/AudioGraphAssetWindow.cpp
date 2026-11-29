#include <EditorPluginPlasmaAudio/EditorPluginPlasmaAudioPCH.h>

#include <EditorFramework/Assets/AssetCurator.h>
#include <EditorPluginPlasmaAudio/EngineUi/AudioEngineUi.h>
#include <EditorPluginPlasmaAudio/EngineUi/AudioEngineViews.h>
#include <EditorPluginPlasmaAudio/EngineUi/AudioShellPanels.h>
#include <EditorPluginPlasmaAudio/GraphAsset/AudioGraphAssetWindow.h>
#include <EditorPluginPlasmaAudio/Preferences/MiniAudioPreferences.h>
#include <EditorUi/DockManager.h>
#include <EditorUi/Menu.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/Utilities/AssetFileHeader.h>
#include <Foundation/Utilities/ConversionUtils.h>
#include <GuiFoundation/EngineUi/EngineGraphView.h>
#include <GuiFoundation/EngineUi/EngineUiControlStrip.h>
#include <GuiFoundation/UIServices/UIServices.h>
#include <PlasmaAudioPlugin/Events/AudioEventResource.h>
#include <ToolsFoundation/Command/TreeCommands.h>
#include <ToolsFoundation/Command/VisualGraphCommands.h>

namespace
{
  /// Level above which an audio wire counts as carrying signal (about -60 dB).
  constexpr float SignalThreshold = 0.001f;
  /// How long a trigger wire stays lit after it fired.
  constexpr plTime FlashTime = plTime::MakeFromMilliseconds(250);

  plStringView NodeIdOf(const plDocumentObject* pNode, plStringBuilder& ref_storage) { return plConversionUtils::ToString(pNode->GetGuid(), ref_storage); }

  float ToDb(float fLinear) { return fLinear > 1e-6f ? 20.0f * plMath::Log10(fLinear) : -120.0f; }

  void AddMsg(plEditorUiAudioMessageList* pList, double fTime, const plFormatString& text, plEditorUiAudioMessageList::Kind kind = plEditorUiAudioMessageList::Kind::Normal)
  {
    plStringBuilder sTmp;
    pList->Add(fTime, text.GetText(sTmp), kind);
  }
} // namespace

// ---------------------------------------------------------------------------------------------
// controller
// ---------------------------------------------------------------------------------------------

void plAudioGraphController::SetCompiled(const plAudioGraphDesc& desc, plArrayPtr<const plAudioGraphIssue> issues)
{
  m_Compiled = desc;
  m_NodeToOp.Clear();
  for (plUInt32 i = 0; i < m_Compiled.m_Ops.GetCount(); ++i)
  {
    // a merge in front of an op carries the op's node id: the node's own op is the last one
    m_NodeToOp[m_Compiled.m_Ops[i].m_sNodeId] = i;
  }

  m_Issues.Clear();
  for (const plAudioGraphIssue& issue : issues)
    m_Issues[issue.m_sNodeId].PushBack(issue);

  m_Probes.Clear();
  m_Problems.Clear();
  m_LastTriggerCounts.Clear();
  m_TriggerFlash.Clear();
  InvalidateLook();
}

void plAudioGraphController::SetLive(plArrayPtr<const float> probes, plArrayPtr<const plUInt32> problems)
{
  const plTime now = plTime::Now();

  if (probes.GetCount() != m_LastTriggerCounts.GetCount())
  {
    m_LastTriggerCounts = probes;
    m_TriggerFlash.SetCount(probes.GetCount());
  }

  // a trigger output whose count rose fired since the last status
  for (plUInt32 i = 0; i < probes.GetCount(); ++i)
  {
    if (probes[i] > m_LastTriggerCounts[i] + 0.5f)
      m_TriggerFlash[i] = now;
    m_LastTriggerCounts[i] = probes[i];
  }

  m_Probes = probes;
  m_Problems = problems;
  InvalidateLook();
}

void plAudioGraphController::SetFooter(plArrayPtr<const plString> lines)
{
  m_Footer = lines;
  InvalidateLook();
}

void plAudioGraphController::FlashInput(plStringView sInput)
{
  m_InputFlash[sInput] = plTime::Now();
  InvalidateLook();
}

plUInt32 plAudioGraphController::FindOp(const plDocumentObject* pNode) const
{
  plStringBuilder sId;
  plUInt32 uiOp = plInvalidIndex;
  m_NodeToOp.TryGetValue(NodeIdOf(pNode, sId), uiOp);
  return uiOp;
}

plUInt32 plAudioGraphController::FindProbe(const plDocumentObject* pNode, plStringView sOutput) const
{
  const plUInt32 uiOp = FindOp(pNode);
  if (uiOp == plInvalidIndex)
    return plInvalidIndex;

  const plAudioGraphOpDesc& op = m_Compiled.m_Ops[uiOp];
  const plUInt32 uiType = plAudioGraphNodeRegistry::Find(op.m_sType);
  if (uiType == plInvalidIndex)
    return plInvalidIndex;

  const plUInt32 uiOutput = plAudioGraphNodeRegistry::Get(uiType).FindOutput(sOutput);
  if (uiOutput == plInvalidIndex)
    return plInvalidIndex;

  return op.m_uiProbeOffset + uiOutput;
}

bool plAudioGraphController::GetLiveValue(const plDocumentObject* pNode, plStringView sOutput, float& out_fValue) const
{
  const plUInt32 uiProbe = FindProbe(pNode, sOutput);
  if (uiProbe >= m_Probes.GetCount())
    return false;

  out_fValue = m_Probes[uiProbe];
  return true;
}

plUInt32 plAudioGraphController::GetLiveProblems(const plDocumentObject* pNode) const
{
  const plUInt32 uiOp = FindOp(pNode);
  return (uiOp < m_Problems.GetCount()) ? m_Problems[uiOp] : 0;
}

void plAudioGraphController::GetNodeLook(const plDocumentObject* pNode, plVisualGraphNodeLook& out_look) const
{
  plVisualGraphController::GetNodeLook(pNode, out_look);

  const plUInt32 uiType = plAudioGraphNodeTypes::GetRegistryIndex(pNode->GetTypeAccessor().GetType());
  if (uiType == plInvalidIndex)
    return;

  const plAudioGraphNodeType& node = plAudioGraphNodeRegistry::Get(uiType);
  out_look.m_sTitle = node.m_szName;
  out_look.m_sSubtitle = node.m_szCategory;
  out_look.m_sTooltip = node.m_szDescription;
  if (node.m_uiFlags & plAudioGraphNodeFlags::Heavy)
    out_look.m_BadgeLines.PushBack({"heavy: costs more per voice", plEditorUi::Muted()});

  // compile issues of this node
  plStringBuilder sId;
  if (const auto* pIssues = m_Issues.GetValue(NodeIdOf(pNode, sId)))
  {
    for (const plAudioGraphIssue& issue : *pIssues)
    {
      if (issue.m_bError)
      {
        out_look.m_bError = true;
        out_look.m_sTooltip = issue.m_sMessage;
      }
      else
      {
        out_look.m_BadgeLines.PushBack({issue.m_sMessage, plColorGammaUB(242, 193, 78)});
      }
    }
  }

  // what the playing voice noted
  const plUInt32 uiProblems = GetLiveProblems(pNode);
  if (uiProblems & plAudioGraphProblem::ClipMissing)
    out_look.m_BadgeLines.PushBack({"a clip is not loaded or missing", plColorGammaUB(255, 138, 107)});
  if (uiProblems & plAudioGraphProblem::ClipStreamed)
    out_look.m_BadgeLines.PushBack({"a streamed clip: graphs play resident clips", plColorGammaUB(255, 138, 107)});
  if (uiProblems & plAudioGraphProblem::ClipNotDecoded)
    out_look.m_BadgeLines.PushBack({"needs a clip decompressed on load", plColorGammaUB(255, 138, 107)});
  if (uiProblems & plAudioGraphProblem::NoClip)
    out_look.m_BadgeLines.PushBack({"Play fired without a clip", plColorGammaUB(255, 138, 107)});

  // a node whose audio output carries signal is lit while the audition plays
  for (const plAudioGraphPinDef& pin : node.m_Outputs)
  {
    float fValue = 0.0f;
    if (pin.m_Type == plAudioGraphPinType::Audio && GetLiveValue(pNode, pin.m_szName, fValue) && fValue > SignalThreshold)
      out_look.m_bHighlighted = true;
  }

  // the signal-chain footer
  if (node.m_uiFlags & plAudioGraphNodeFlags::Outputs)
  {
    for (const plString& sLine : m_Footer)
      out_look.m_BadgeLines.PushBack({sLine, plEditorUi::Muted()});
  }
}

void plAudioGraphController::GetPinLook(const plVisualGraphPin& pin, plVisualGraphPinLook& out_look) const
{
  plVisualGraphController::GetPinLook(pin, out_look);

  const plAudioGraphPinType type = GetGraphManager()->GetPinDataType(pin);
  out_look.m_Color = plAudioGraphNodeTypes::GetPinColor(type);
  out_look.m_Shape = plAudioGraphNodeTypes::GetPinShape(type);

  plStringBuilder sTooltip(plAudioGraphNodeTypes::GetPinTypeName(type));
  if (const plAudioGraphPinDef* pDef = GetGraphManager()->GetPinDef(pin); pDef != nullptr && pDef->m_szTooltip != nullptr)
    sTooltip.Append(" \xC2\xB7 ", pDef->m_szTooltip);

  // live: the value of a value output, the level of an audio output
  if (pin.GetType() == plVisualGraphPin::Type::Output)
  {
    float fValue = 0.0f;
    if (GetLiveValue(pin.GetParent(), pin.GetName(), fValue))
    {
      plStringBuilder sLabel;
      if (type == plAudioGraphPinType::Float)
        sLabel.SetFormat("{}  {}", pin.GetName(), plArgF(fValue, 2));
      else if (type == plAudioGraphPinType::Int || type == plAudioGraphPinType::Bool || type == plAudioGraphPinType::Clip)
        sLabel.SetFormat("{}  {}", pin.GetName(), static_cast<plInt32>(fValue));
      else if (type == plAudioGraphPinType::Audio)
        sTooltip.AppendFormat("\nlevel {} dB", plArgF(ToDb(fValue), 1));

      if (!sLabel.IsEmpty())
        out_look.m_sLabel = sLabel;
    }
  }

  out_look.m_sTooltip = sTooltip;
}

void plAudioGraphController::GetConnectionLook(const plDocumentObject* pConnection, plVisualGraphConnectionLook& out_look) const
{
  plVisualGraphController::GetConnectionLook(pConnection, out_look);

  const plVisualGraphConnection* pWire = m_pManager->GetConnectionIfExists(pConnection);
  if (pWire == nullptr)
    return;

  const plVisualGraphPin& source = pWire->GetSourcePin();
  const plAudioGraphPinType type = GetGraphManager()->GetPinDataType(source);
  out_look.m_SourceColor = plAudioGraphNodeTypes::GetPinColor(type);
  out_look.m_TargetColor = out_look.m_SourceColor;

  const plTime now = plTime::Now();

  // Graph Inputs triggers the audition fired
  if (type == plAudioGraphPinType::Trigger && source.GetParent()->GetTypeAccessor().GetType() == plGetStaticRTTI<plAudioGraphInputsNode>())
  {
    plTime fired;
    if (m_InputFlash.TryGetValue(source.GetName(), fired) && now - fired < FlashTime)
      out_look.m_bActive = true;
    return;
  }

  const plUInt32 uiProbe = FindProbe(source.GetParent(), source.GetName());
  if (uiProbe >= m_Probes.GetCount())
    return;

  if (type == plAudioGraphPinType::Audio)
  {
    // level dots: the wire carries signal
    if (m_Probes[uiProbe] > SignalThreshold)
    {
      out_look.m_bActive = true;
      out_look.m_bFlowBalls = true;
    }

    plStringBuilder sTip;
    sTip.SetFormat("level {} dB", plArgF(ToDb(m_Probes[uiProbe]), 1));
    out_look.m_sTooltip = sTip;
  }
  else if (type == plAudioGraphPinType::Trigger)
  {
    // a flash after each fire
    if (uiProbe < m_TriggerFlash.GetCount() && m_TriggerFlash[uiProbe].IsPositive() && now - m_TriggerFlash[uiProbe] < FlashTime)
      out_look.m_bActive = true;
  }
}

void plAudioGraphController::ConnectPins(const plVisualGraphPin& sourcePin, const plVisualGraphPin& targetPin)
{
  // a second audio wire on an audio input would replace the first: both play through a Mixer instead
  if (GetGraphManager()->GetPinDataType(targetPin) == plAudioGraphPinType::Audio && m_pManager->HasConnections(targetPin))
  {
    const plVisualGraphConnection* pExisting = m_pManager->GetConnections(targetPin)[0];
    if (&pExisting->GetSourcePin() != &sourcePin && plAudioGraphNodeTypes::GetType("Mixer") != nullptr)
    {
      InsertMixer(pExisting->GetSourcePin(), sourcePin, targetPin, pExisting->GetParent());
      return;
    }
  }

  plVisualGraphController::ConnectPins(sourcePin, targetPin);
}

void plAudioGraphController::InsertMixer(const plVisualGraphPin& existingSource, const plVisualGraphPin& newSource, const plVisualGraphPin& target, const plDocumentObject* pExistingConnection)
{
  const plVisualGraphObjectManager* pManager = m_pManager;
  plCommandHistory* pHistory = pManager->GetDocument()->GetCommandHistory();
  pHistory->StartTransaction("Insert Mixer");

  // the mixer goes left of the target, between the two sources
  const plVec2 vTarget = pManager->GetNodePos(target.GetParent());
  const plVec2 vA = pManager->GetNodePos(existingSource.GetParent());
  const plVec2 vB = pManager->GetNodePos(newSource.GetParent());
  const plVec2 vPos(vTarget.x - 220.0f, 0.5f * (vA.y + vB.y));

  plAddObjectCommand add;
  add.m_pType = plAudioGraphNodeTypes::GetType("Mixer");
  add.m_sParentProperty = "Children";
  add.m_Index = -1;
  add.m_NewObjectGuid = plUuid::MakeUuid();

  plStatus res = pHistory->AddCommand(add);
  if (res.Succeeded())
  {
    plMoveNodeCommand move;
    move.m_Object = add.m_NewObjectGuid;
    move.m_NewPos = vPos;
    pHistory->AddCommand(move).IgnoreResult();

    res = plNodeCommands::DisconnectAndRemoveCommand(pHistory, pExistingConnection->GetGuid());
  }

  if (res.Succeeded())
  {
    const plDocumentObject* pMixer = pManager->GetObject(add.m_NewObjectGuid);
    const plVisualGraphPin* pIn1 = pManager->GetInputPinByName(pMixer, "In 1");
    const plVisualGraphPin* pIn2 = pManager->GetInputPinByName(pMixer, "In 2");
    const plVisualGraphPin* pOut = pManager->GetOutputPinByName(pMixer, "Out");

    if (pIn1 == nullptr || pIn2 == nullptr || pOut == nullptr)
      res = plStatus("The Mixer has no In 1, In 2 or Out.");
    else
    {
      res = plNodeCommands::AddAndConnectCommand(pHistory, pManager->GetConnectionType(), existingSource, *pIn1);
      if (res.Succeeded())
        res = plNodeCommands::AddAndConnectCommand(pHistory, pManager->GetConnectionType(), newSource, *pIn2);
      if (res.Succeeded())
        res = plNodeCommands::AddAndConnectCommand(pHistory, pManager->GetConnectionType(), *pOut, target);
    }
  }

  if (res.Failed())
  {
    pHistory->CancelTransaction();
    plEditorUiServices::MessageBoxStatus(res, "Could not insert a Mixer.");
    return;
  }

  pHistory->FinishTransaction();
}

// ---------------------------------------------------------------------------------------------
// window
// ---------------------------------------------------------------------------------------------

plAudioGraphAssetDocumentWindow::plAudioGraphAssetDocumentWindow(plAudioGraphAssetDocument* pDocument)
  : plDocumentWindow(pDocument)
  , m_pAssetDoc(pDocument)
{
  SetMenuBarActions("AudioGraphAssetMenuBar");
  SetToolBarActions("AudioGraphAssetToolBar");

  // the graph
  {
    plUniquePtr<plVisualGraphController> pController = PL_DEFAULT_NEW(plAudioGraphController);
    pController->Init(static_cast<const plVisualGraphObjectManager*>(pDocument->GetObjectManager()));
    m_pController = static_cast<plAudioGraphController*>(pController.Borrow());
    m_pGraphView = AddPanel<plEditorUiGraphView>({"AudioGraphView", "Audio Graph"}, std::move(pController));
  }

  // the selected node's constants, the Graph Inputs node's inputs, the Graph Outputs node's settings
  AddPropertiesPanel({"AudioGraphPropertiesDockWidget", "Properties", plEditorUiDockRole::Right});

  // Audition: play, the inputs, "Why silent?", the meter, and the messages
  {
    plEditorUiAudioShellStack* pAudition = AddPanel<plEditorUiAudioShellStack>({"AudioGraphAuditionDockWidget", "Audition", plEditorUiDockRole::Bottom});

    using plEditorUi::Icon;
    plUniquePtr<plEditorUiControlStrip> pStrip = PL_DEFAULT_NEW(plEditorUiControlStrip);
    m_pToolStrip = pStrip.Borrow();
    m_uiPlay = m_pToolStrip->AddIconButton(Icon::Play, "Plays the graph as it is edited now through the engine process's event manager and mixer, as an event with one instrument would");
    m_uiStop = m_pToolStrip->AddIconButton(Icon::Stop, "Stops the audition (On Stop fires, then the stop fade)");

    // preview volume: only this window's preview, never the asset; kept in the user's project preferences
    {
      const plPlasmaAudioProjectPreferences* pPreferences = plPreferences::QueryPreferences<plPlasmaAudioProjectPreferences>();
      const float fDb = pPreferences != nullptr ? pPreferences->GetGraphPreviewVolumeDb() : -12.0f;
      const bool bMute = pPreferences != nullptr && pPreferences->GetGraphPreviewMute();

      m_uiPreviewMute = m_pToolStrip->AddIconButton(Icon::Mute, "Mutes the preview (the asset and the game are not affected)", true);
      m_pToolStrip->SetValue(m_uiPreviewMute, bMute ? 1 : 0);
      m_uiPreviewVolume = m_pToolStrip->AddSlider(-60, 0, static_cast<plInt32>(fDb), "Preview volume in dB: only this window's preview, never the asset or the game. The preview also has a -1 dBFS safety limiter.", 90.0f);
      plStringBuilder sDb;
      sDb.SetFormat("{} dB", static_cast<plInt32>(fDb));
      m_uiPreviewLabel = m_pToolStrip->AddCodeLabel(sDb, 52.0f);
    }
    m_uiInputs = m_pToolStrip->AddButton("Inputs...", "The graph's inputs while it plays: fire triggers and move the parameters. These are audition values; the document keeps its defaults.", 80.0f);
    m_uiWhySilent = m_pToolStrip->AddButton("Why silent?", "Checks the playing graph: clips that are not loaded, envelopes that never fired, gains at -inf, nodes that get signal but give none", 90.0f);
    m_pToolStrip->AddChip("RUNTIME AUDITION", plEditorUi::Accent(), "The audition runs in the engine process with the real voice chain, mixer and audition mixer.");
    m_pToolStrip->AddSpacer();
    m_pToolStrip->AddLabel("OUT", -1.0f);

    m_pToolStrip->m_OnChanged = [this](plUInt32 uiControl, plInt32 iValue)
    {
      PL_IGNORE_UNUSED(iValue);
      if (uiControl == m_uiPlay)
        OnPlay();
      else if (uiControl == m_uiStop)
        OnStop();
      else if (uiControl == m_uiInputs)
        ShowInputsMenu();
      else if (uiControl == m_uiWhySilent)
        OnWhySilent();
      else if (uiControl == m_uiPreviewVolume || uiControl == m_uiPreviewMute)
        OnPreviewVolumeChanged();
    };

    plEditorUiAudioShellStack* pToolRow = static_cast<plEditorUiAudioShellStack*>(pAudition->AddOwnedPart(PL_DEFAULT_NEW(plEditorUiAudioShellStack, true), m_pToolStrip->GetHeight()));
    pToolRow->AddOwnedPart(std::move(pStrip), 0.0f);
    m_pMeter = static_cast<plEditorUiAudioMeter*>(pToolRow->AddOwnedPart(PL_DEFAULT_NEW(plEditorUiAudioMeter), plEditorUiAudioMeter::GetSize().x));

    m_pMessages = static_cast<plEditorUiAudioMessageList*>(pAudition->AddOwnedPart(PL_DEFAULT_NEW(plEditorUiAudioMessageList, "Messages", "Compile problems, Graph Events the audition sends to the game, and the answers of 'Why silent?' show here."), 0.0f));
  }

  pDocument->GetCommandHistory()->m_Events.AddEventHandler(plMakeDelegate(&plAudioGraphAssetDocumentWindow::CommandHistoryEventHandler, this));
  m_AuditionSubscription = m_pAssetDoc->m_AuditionEvents.AddEventHandler(plMakeDelegate(&plAudioGraphAssetDocumentWindow::OnAuditionStatus, this));

  // while the audition plays, its status (and the live values) are polled; edits recompile on the next tick
  m_Timers.Start(plTime::MakeFromMilliseconds(40), [this]()
    {
      if (m_bDirty)
        Recompile();

      if (m_bAuditioning)
      {
        plAudioAuditionMsgToEngine msg;
        msg.m_Command = plAudioAuditionCommand::Poll;
        if (!m_pAssetDoc->SendMessageToEngine(&msg))
          m_bAuditioning = false;
      } },
    true);

  // the footer names the events that play the graph; it changes when they do
  m_Timers.Start(plTime::MakeFromSeconds(2), [this]()
    { UpdateFooter(); },
    true);

  Recompile();
}

plAudioGraphAssetDocumentWindow::~plAudioGraphAssetDocumentWindow()
{
  m_Timers.StopAll();

  if (m_bAuditioning)
    OnStop();

  m_pAssetDoc->m_AuditionEvents.RemoveEventHandler(m_AuditionSubscription);
  GetDocument()->GetCommandHistory()->m_Events.RemoveEventHandler(plMakeDelegate(&plAudioGraphAssetDocumentWindow::CommandHistoryEventHandler, this));
}

void plAudioGraphAssetDocumentWindow::ArrangePanels(plEditorUiDockManager& ref_panels)
{
  ref_panels.DockPanel("AudioGraphPropertiesDockWidget", "AudioGraphView", plEditorUiDockSide::Right, 0.26f);
  ref_panels.DockPanel("AudioGraphAuditionDockWidget", "AudioGraphView", plEditorUiDockSide::Bottom, 0.24f);
}

void plAudioGraphAssetDocumentWindow::CommandHistoryEventHandler(const plCommandHistoryEvent& e)
{
  if (e.m_Type == plCommandHistoryEvent::Type::TransactionEnded || e.m_Type == plCommandHistoryEvent::Type::UndoEnded || e.m_Type == plCommandHistoryEvent::Type::RedoEnded)
    m_bDirty = true;
}

void plAudioGraphAssetDocumentWindow::Recompile()
{
  m_bDirty = false;

  plAudioGraphDesc desc;
  plDynamicArray<plAudioGraphIssue> issues;
  m_pAssetDoc->Compile(desc, issues).IgnoreResult();
  m_pController->SetCompiled(desc, issues);

  // the messages list the problems while there are any (and once more when they are gone)
  bool bChanged = issues.GetCount() != m_Issues.GetCount();
  for (plUInt32 i = 0; !bChanged && i < issues.GetCount(); ++i)
    bChanged = issues[i].m_sMessage != m_Issues[i].m_sMessage;

  if (bChanged && m_pMessages != nullptr)
  {
    m_pMessages->Clear();
    for (const plAudioGraphIssue& issue : issues)
      m_pMessages->Add(0.0, issue.m_sMessage, plEditorUiAudioMessageList::Kind::Warning);

    if (issues.IsEmpty() && m_bIssuesShown)
      m_pMessages->Add(0.0, "The graph compiles.", plEditorUiAudioMessageList::Kind::Ok);

    m_bIssuesShown = !issues.IsEmpty();
  }
  m_Issues = issues;

  UpdateFooter();

  plStringBuilder sStatus;
  sStatus.SetFormat("{} ops \xC2\xB7 {} audio buffers \xC2\xB7 ~{} \xC2\xB5s per block of {} frames", desc.m_Ops.GetCount(), desc.m_uiPeakAudioBuffers, plArgF(desc.m_fCost, 1), plAudioGraphBlockFrames);
  SetPermanentStatusBarMsg(sStatus);
}

void plAudioGraphAssetDocumentWindow::UpdateFooter()
{
  const plAudioGraphDesc& desc = m_pController->GetCompiled();
  plHybridArray<plString, 6> lines;

  plDynamicArray<plString> events;
  plDynamicArray<plUuid> eventGuids;
  m_pAssetDoc->FindUsingEvents(events, eventGuids);

  plStringBuilder sLine;
  if (events.IsEmpty())
  {
    lines.PushBack("Not played by any event yet: set it as the Graph of a playlist entry in an Audio Event.");
  }
  else
  {
    sLine = "Played by: ";
    for (plUInt32 i = 0; i < events.GetCount() && i < 3; ++i)
      sLine.Append(i > 0 ? ", " : "", events[i]);
    if (events.GetCount() > 3)
      sLine.AppendFormat(" and {} more", events.GetCount() - 3);
    lines.PushBack(sLine);
  }

  // what the event voice does after the graph
  lines.PushBack("\xE2\x86\x92 event voice: spatialiser (HRTF on headphones, panning otherwise) \xC2\xB7 occlusion low-pass \xC2\xB7 environment sends \xC2\xB7 the event's bus");

  if (desc.m_bStereo)
    lines.PushBack("Stereo: heard in mono at its position under headphones (HRTF)");

  if (desc.m_bFinishedWired)
    lines.PushBack("Ends: when On Finished fires");
  else if (desc.m_bOneShot)
    lines.PushBack("Ends: after 2 s of silence (nothing fires On Finished)");
  else
    lines.PushBack("Ends: when the event stops (looping)");

  m_pController->SetFooter(lines);
}

float plAudioGraphAssetDocumentWindow::GetAuditionValue(const plAudioGraphInputDesc& input) const
{
  float fValue = input.m_fDefault;
  m_AuditionValues.TryGetValue(input.m_sName, fValue);
  return fValue;
}

void plAudioGraphAssetDocumentWindow::OnPlay()
{
  plAudioGraphDesc graphDesc;
  plDynamicArray<plAudioGraphIssue> issues;
  if (m_pAssetDoc->Compile(graphDesc, issues).Failed())
  {
    for (const plAudioGraphIssue& issue : issues)
    {
      if (issue.m_bError)
        ShowTemporaryStatusBarMsg(plFmt("Cannot play: {}", issue.m_sMessage));
    }
    return;
  }

  plAssetFileHeader header;
  header.SetFileHashAndVersion(plAssetCurator::GetSingleton()->GetAssetTransformHash(m_pAssetDoc->GetGuid()), m_pAssetDoc->GetAssetTypeVersion());

  // the graph, as a graph resource file holds it
  plContiguousMemoryStreamStorage graphStorage;
  {
    plMemoryStreamWriter writer(&graphStorage);
    plStringBuilder sPath = m_pAssetDoc->GetDocumentPath();
    sPath.ChangeFileExtension("plBinAudioGraph");
    writer << sPath;
    header.Write(writer).IgnoreResult();
    graphDesc.Save(writer).IgnoreResult();
  }

  // an event with one instrument that plays it; its parameters are the graph's inputs at their audition values
  plAudioEventDesc eventDesc;
  eventDesc.m_bSpatialize = false;
  eventDesc.m_StopFadeOut = plTime::MakeFromMilliseconds(50);
  {
    plAudioEventInstrumentDesc& instrument = eventDesc.m_Instruments.ExpandAndGetRef();
    instrument.m_sName = "Graph";
    instrument.m_bLoop = !graphDesc.m_bOneShot;
    plAudioEventPlaylistEntryDesc& entry = instrument.m_Playlist.ExpandAndGetRef();
    entry.m_sGraph = plAudioGraphAuditionResourceId(m_pAssetDoc->GetGuid());
    entry.m_uiSample = plAudioEventSilenceSample;

    for (const plAudioGraphInputDesc& input : graphDesc.m_Inputs)
    {
      if (input.m_Type == plAudioGraphPinType::Trigger)
        continue;

      plAudioEventParameterDesc& parameter = eventDesc.m_Parameters.ExpandAndGetRef();
      parameter.m_sName = input.m_sName;
      parameter.m_fMin = plMath::Min(input.m_fMin, input.m_fMax);
      parameter.m_fMax = plMath::Max(input.m_fMin, input.m_fMax);
      parameter.m_fDefault = plMath::Clamp(GetAuditionValue(input), parameter.m_fMin, parameter.m_fMax);
    }
  }

  plContiguousMemoryStreamStorage eventStorage;
  {
    plMemoryStreamWriter writer(&eventStorage);
    plStringBuilder sPath = m_pAssetDoc->GetDocumentPath();
    sPath.ChangeFileExtension("plBinAudioEvent");
    writer << sPath;
    header.Write(writer).IgnoreResult();
    eventDesc.Save(writer).IgnoreResult();
    writer << static_cast<plUInt32>(0); // no embedded samples
  }

  plAudioAuditionMsgToEngine msg;
  msg.m_Command = plAudioAuditionCommand::Play;
  msg.m_GraphData.PushBackRange(plArrayPtr<const plUInt8>(graphStorage.GetData(), graphStorage.GetStorageSize32()));
  msg.m_EventData.PushBackRange(plArrayPtr<const plUInt8>(eventStorage.GetData(), eventStorage.GetStorageSize32()));
  msg.m_bSeeded = true;
  msg.m_uiSeed = m_uiSeed;

  if (plPlasmaAudioProjectPreferences* pPreferences = plPreferences::QueryPreferences<plPlasmaAudioProjectPreferences>())
  {
    msg.m_sMixer = pPreferences->GetAuditionMixer();
    msg.m_fPreviewGain = pPreferences->GetGraphPreviewGain();
  }
  else
  {
    msg.m_fPreviewGain = 0.25f; // -12 dB
  }

  // previews never go over -1 dBFS, whatever the graph does
  msg.m_fGraphOutputCeiling = 0.891251f;

  m_bAuditioning = m_pAssetDoc->SendMessageToEngine(&msg);
  if (!m_bAuditioning)
  {
    ShowTemporaryStatusBarMsg("The engine process is not running - the audition plays there.");
    return;
  }

  m_pController->FlashInput(plAudioGraphNodeRegistry::OnPlay);
}

void plAudioGraphAssetDocumentWindow::OnStop()
{
  plAudioAuditionMsgToEngine msg;
  msg.m_Command = plAudioAuditionCommand::Stop;
  m_pAssetDoc->SendMessageToEngine(&msg);
  m_pController->FlashInput(plAudioGraphNodeRegistry::OnStop);
}

void plAudioGraphAssetDocumentWindow::OnPreviewVolumeChanged()
{
  const float fDb = static_cast<float>(m_pToolStrip->GetValue(m_uiPreviewVolume));
  const bool bMute = m_pToolStrip->GetValue(m_uiPreviewMute) != 0;

  plStringBuilder sDb;
  sDb.SetFormat("{} dB", static_cast<plInt32>(fDb));
  m_pToolStrip->SetText(m_uiPreviewLabel, sDb);

  plPlasmaAudioProjectPreferences* pPreferences = plPreferences::QueryPreferences<plPlasmaAudioProjectPreferences>();
  if (pPreferences == nullptr)
    return;

  pPreferences->SetGraphPreview(fDb, bMute);

  // a playing preview follows at once
  if (m_bAuditioning)
  {
    plAudioAuditionMsgToEngine msg;
    msg.m_Command = plAudioAuditionCommand::SetParameters;
    msg.m_ParameterNames.PushBack("PlasmaAudio.Volume");
    msg.m_ParameterValues.PushBack(pPreferences->GetGraphPreviewGain());
    m_pAssetDoc->SendMessageToEngine(&msg);
  }
}

void plAudioGraphAssetDocumentWindow::FireTrigger(const plString& sName)
{
  if (!m_bAuditioning)
  {
    ShowTemporaryStatusBarMsg("Play the graph first: triggers fire on the playing graph.");
    return;
  }

  // a parameter of the trigger's name fires it (the event has no parameter of that name)
  plAudioAuditionMsgToEngine msg;
  msg.m_Command = plAudioAuditionCommand::SetParameters;
  msg.m_ParameterNames.PushBack(sName);
  msg.m_ParameterValues.PushBack(1.0f);
  m_pAssetDoc->SendMessageToEngine(&msg);
  m_pController->FlashInput(sName);
}

void plAudioGraphAssetDocumentWindow::SetAuditionValue(const plString& sName, float fValue)
{
  m_AuditionValues[sName] = fValue;

  if (!m_bAuditioning)
    return;

  plAudioAuditionMsgToEngine msg;
  msg.m_Command = plAudioAuditionCommand::SetParameters;
  msg.m_ParameterNames.PushBack(sName);
  msg.m_ParameterValues.PushBack(fValue);
  m_pAssetDoc->SendMessageToEngine(&msg);
}

void plAudioGraphAssetDocumentWindow::ShowInputsMenu()
{
  plDynamicArray<plAudioGraphInputDesc> inputs;
  static_cast<const plAudioGraphNodeManager*>(GetDocument()->GetObjectManager())->GetGraphInputs(m_pAssetDoc->FindInputsNode(), inputs);

  plEditorUiMenu menu;
  plHybridArray<plString, 8> ids; // menu id - 1 -> input name

  bool bAnyTrigger = false;
  for (const plAudioGraphInputDesc& input : inputs)
  {
    if (input.m_Type != plAudioGraphPinType::Trigger || input.m_sName.IsEmpty())
      continue;
    if (!bAnyTrigger)
      menu.AddHeader("Fire trigger");
    bAnyTrigger = true;
    ids.PushBack(input.m_sName);
    menu.AddAction(input.m_sName, ids.GetCount());
  }

  bool bAnyValue = false;
  for (const plAudioGraphInputDesc& input : inputs)
  {
    if (input.m_Type == plAudioGraphPinType::Trigger || input.m_sName.IsEmpty())
      continue;
    if (!bAnyValue)
      menu.AddHeader("Parameters (audition values)");
    bAnyValue = true;
    ids.PushBack(input.m_sName);
    const float fMin = plMath::Min(input.m_fMin, input.m_fMax);
    const float fMax = plMath::Max(input.m_fMin, input.m_fMax);
    menu.AddSlider(input.m_sName, ids.GetCount(), fMin, (fMax > fMin) ? fMax : fMin + 1.0f, GetAuditionValue(input));
  }

  if (!bAnyTrigger && !bAnyValue)
  {
    menu.AddHeader("The graph has no inputs: add them on the Graph Inputs node");
  }

  menu.m_OnValue = [this, ids](plUInt32 uiId, float fValue)
  {
    if (uiId >= 1 && uiId <= ids.GetCount())
      SetAuditionValue(ids[uiId - 1], fValue);
  };

  m_pToolStrip->ShowMenu(m_uiInputs, menu, [this, ids](plUInt32 uiId)
    {
      if (uiId >= 1 && uiId <= ids.GetCount())
        FireTrigger(ids[uiId - 1]); });
}

void plAudioGraphAssetDocumentWindow::OnAuditionStatus(const plAudioAuditionStatusMsgToEditor& status)
{
  m_LastStatus = status;

  if (!status.m_sError.IsEmpty())
    ShowTemporaryStatusBarMsg(status.m_sError.GetView());

  const bool bPlaying = status.m_bAvailable && status.m_bPlaying;
  if (!bPlaying && !status.m_bWaiting)
    m_bAuditioning = false;

  if (m_pMeter != nullptr)
    m_pMeter->SetPeak(bPlaying ? status.m_fPeak : 0.0f);

  // Graph Events reach the game as markers
  for (const plString& sMarker : status.m_Markers)
  {
    if (m_pMessages != nullptr)
      AddMsg(m_pMessages, status.m_fPosition, plFmt("Graph Event '{}' sent to the game", sMarker));
  }

  if (bPlaying && status.m_bGraph)
    m_pController->SetLive(status.m_GraphProbes, status.m_GraphProblems);
  else if (m_pController->IsLive())
    m_pController->SetLive({}, {});
}

void plAudioGraphAssetDocumentWindow::OnWhySilent()
{
  if (m_pMessages == nullptr)
    return;

  m_pMessages->Clear();
  using Kind = plEditorUiAudioMessageList::Kind;

  if (!m_bAuditioning || !m_LastStatus.m_bPlaying)
  {
    m_pMessages->Add(0.0, "Press Play first: 'Why silent?' checks the graph while it plays.", Kind::Warning);
    return;
  }

  if (m_LastStatus.m_bWaiting)
  {
    m_pMessages->Add(0.0, "The audition is still loading the graph, its clips or the audition mixer.", Kind::Warning);
    return;
  }

  if (!m_LastStatus.m_bGraph)
  {
    m_pMessages->Add(0.0, "No graph voice plays: a one-shot graph that finished, or a voice the voice manager culled.", Kind::Warning);
    return;
  }

  const plAudioGraphDesc& desc = m_pController->GetCompiled();
  const plAudioGraphNodeManager* pManager = static_cast<const plAudioGraphNodeManager*>(GetDocument()->GetObjectManager());
  plUInt32 uiFindings = 0;

  for (const plAudioGraphIssue& issue : m_Issues)
  {
    m_pMessages->Add(0.0, issue.m_sMessage, Kind::Warning);
    ++uiFindings;
  }

  // per node: problems the voice noted, and audio that stops at a node
  for (const plDocumentObject* pNode : pManager->GetRootObject()->GetChildren())
  {
    const plUInt32 uiType = plAudioGraphNodeTypes::GetRegistryIndex(pNode->GetTypeAccessor().GetType());
    if (uiType == plInvalidIndex)
      continue;

    const plAudioGraphNodeType& node = plAudioGraphNodeRegistry::Get(uiType);
    const plUInt32 uiProblems = m_pController->GetLiveProblems(pNode);

    if (uiProblems & plAudioGraphProblem::ClipMissing)
    {
      AddMsg(m_pMessages, 0.0, plFmt("{}: a clip it should play is not loaded or does not exist.", node.m_szName), Kind::Warning);
      ++uiFindings;
    }
    if (uiProblems & plAudioGraphProblem::ClipStreamed)
    {
      AddMsg(m_pMessages, 0.0, plFmt("{}: a clip is streamed; graphs play resident clips only (set the clip's load mode).", node.m_szName), Kind::Warning);
      ++uiFindings;
    }
    if (uiProblems & plAudioGraphProblem::ClipNotDecoded)
    {
      AddMsg(m_pMessages, 0.0, plFmt("{}: reads anywhere in its clip, so the clip must be decompressed on load (set the clip's load mode).", node.m_szName), Kind::Warning);
      ++uiFindings;
    }
    if (uiProblems & plAudioGraphProblem::NoClip)
    {
      AddMsg(m_pMessages, 0.0, plFmt("{}: Play fired, but no clip was set.", node.m_szName), Kind::Warning);
      ++uiFindings;
    }

    // a gain at -inf
    if (plStringView(node.m_szName) == "Gain" && pNode->GetTypeAccessor().GetValue("Gain").ConvertTo<float>() <= -80.0f)
    {
      m_pMessages->Add(0.0, "Gain: set to -80 dB or less, which is silent.", Kind::Warning);
      ++uiFindings;
    }

    // audio outputs that stay silent although an audio input of the node has signal
    bool bInputSignal = false;
    for (const auto& pPin : pManager->GetInputPins(pNode))
    {
      if (pManager->GetPinDataType(*pPin) != plAudioGraphPinType::Audio)
        continue;
      for (const plVisualGraphConnection* pWire : pManager->GetConnections(*pPin))
      {
        float fLevel = 0.0f;
        if (m_pController->GetLiveValue(pWire->GetSourcePin().GetParent(), pWire->GetSourcePin().GetName(), fLevel) && fLevel > SignalThreshold)
          bInputSignal = true;
      }
    }

    for (const plAudioGraphPinDef& pin : node.m_Outputs)
    {
      if (pin.m_Type != plAudioGraphPinType::Audio)
        continue;

      float fLevel = 0.0f;
      if (!m_pController->GetLiveValue(pNode, pin.m_szName, fLevel) || fLevel > SignalThreshold)
        continue;

      if (plStringView(node.m_szName) == "ADSR Envelope")
        m_pMessages->Add(0.0, "ADSR Envelope: its level is 0. Its Attack trigger has not fired (or the release ended).", Kind::Warning);
      else if (plStringView(node.m_szName) == "Clip Player" && uiProblems == 0)
        m_pMessages->Add(0.0, "Clip Player: not playing. Its Play trigger has not fired yet, or the clip ended.", Kind::Warning);
      else if (bInputSignal)
        AddMsg(m_pMessages, 0.0, plFmt("{}: gets signal but gives none (a gain, mix level, cutoff or envelope at 0?).", node.m_szName), Kind::Warning);
      else
        continue;

      ++uiFindings;
      break;
    }
  }

  // inputs the audition left at 0
  for (const plAudioGraphInputDesc& input : desc.m_Inputs)
  {
    if (input.m_Type != plAudioGraphPinType::Trigger && GetAuditionValue(input) == 0.0f)
      AddMsg(m_pMessages, 0.0, plFmt("Input '{}' is 0 in the audition (Inputs... to change it).", input.m_sName));
  }

  const float fPeak = m_LastStatus.m_fGraphPeak;
  if (fPeak > SignalThreshold)
  {
    AddMsg(m_pMessages, 0.0, plFmt("The graph is not silent: its output peaks at {} dB. If you hear nothing, check the audition mixer, the bus and the output device.", plArgF(ToDb(fPeak), 1)), Kind::Ok);
  }
  else if (uiFindings == 0)
  {
    m_pMessages->Add(0.0, "The graph's output is silent and no node reports a problem: follow the wires from Graph Outputs back; wires with signal show moving dots.", Kind::Warning);
  }
}
