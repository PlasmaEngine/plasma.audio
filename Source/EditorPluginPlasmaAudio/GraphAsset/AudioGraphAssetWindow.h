#pragma once

#include <EditorPluginPlasmaAudio/GraphAsset/AudioGraphAsset.h>
#include <EditorUi/Runtime.h>
#include <Foundation/Containers/HashTable.h>
#include <Foundation/Time/Time.h>
#include <GuiFoundation/DocumentWindow/DocumentWindow.h>
#include <GuiFoundation/VisualGraph/VisualGraphController.h>

class plEditorUiAudioMessageList;
class plEditorUiAudioMeter;
class plEditorUiControlStrip;
class plEditorUiDockManager;
class plEditorUiGraphView;
struct plCommandHistoryEvent;

/// \brief How the Audio Graph window's graph looks and edits.
///
/// - Nodes are titled by their registry name; compile errors outline a node, warnings and the problems a playing voice
///   noted show under it.
/// - Graph Outputs carries the signal-chain footer: which events play the graph and what the event voice does after it
///   (spatialiser, occlusion, sends, bus), plus how the graph ends.
/// - While the audition plays, audio wires that carry signal run level dots, trigger wires flash when they fire and
///   value outputs show their value (the live values of plAudioGraphInstance).
/// - A second audio wire dropped on an audio input that has one inserts a Mixer that adds both, instead of replacing it.
class plAudioGraphController : public plVisualGraphController
{
public:
  /// The compiled graph and its issues: where live values come from and which nodes are wrong.
  void SetCompiled(const plAudioGraphDesc& desc, plArrayPtr<const plAudioGraphIssue> issues);

  /// The live values of the auditioned graph voice; an empty array ends the live view.
  void SetLive(plArrayPtr<const float> probes, plArrayPtr<const plUInt32> problems);

  /// The lines the Graph Outputs node shows under its pins.
  void SetFooter(plArrayPtr<const plString> lines);

  /// Flashes the Graph Inputs output of that name (a trigger the audition fired).
  void FlashInput(plStringView sInput);

  /// The live value of an output pin; false without one.
  bool GetLiveValue(const plDocumentObject* pNode, plStringView sOutput, float& out_fValue) const;

  /// The problems the playing voice noted for a node (plAudioGraphProblem flags).
  plUInt32 GetLiveProblems(const plDocumentObject* pNode) const;

  PL_NODISCARD const plAudioGraphDesc& GetCompiled() const { return m_Compiled; }
  PL_NODISCARD bool IsLive() const { return !m_Probes.IsEmpty(); }

  virtual void GetNodeLook(const plDocumentObject* pNode, plVisualGraphNodeLook& out_look) const override;
  virtual void GetPinLook(const plVisualGraphPin& pin, plVisualGraphPinLook& out_look) const override;
  virtual void GetConnectionLook(const plDocumentObject* pConnection, plVisualGraphConnectionLook& out_look) const override;
  virtual void ConnectPins(const plVisualGraphPin& sourcePin, const plVisualGraphPin& targetPin) override;

private:
  const plAudioGraphNodeManager* GetGraphManager() const { return static_cast<const plAudioGraphNodeManager*>(m_pManager); }

  /// The op of a node in the compiled graph, or plInvalidIndex.
  plUInt32 FindOp(const plDocumentObject* pNode) const;

  /// The probe index of a node's output, or plInvalidIndex.
  plUInt32 FindProbe(const plDocumentObject* pNode, plStringView sOutput) const;

  /// "Insert Mixer": newSource and the wire target already has both play, through a new Mixer.
  void InsertMixer(const plVisualGraphPin& existingSource, const plVisualGraphPin& newSource, const plVisualGraphPin& target, const plDocumentObject* pExistingConnection);

  plAudioGraphDesc m_Compiled;
  plHashTable<plString, plUInt32> m_NodeToOp; ///< node GUID string -> op index (the node's own op, not a merge)
  plHashTable<plString, plHybridArray<plAudioGraphIssue, 1>> m_Issues;
  plDynamicArray<plString> m_Footer;

  plDynamicArray<float> m_Probes;
  plDynamicArray<plUInt32> m_Problems;
  mutable plDynamicArray<float> m_LastTriggerCounts;
  mutable plDynamicArray<plTime> m_TriggerFlash; ///< per probe: when its trigger count last rose
  plHashTable<plString, plTime> m_InputFlash;
};

/// \brief The Audio Graph window: the graph ("Audio Graph" panel, its node palette on Space or a right-click), the
/// selected node's properties, and the Audition panel.
///
/// The Audition panel plays the graph through the engine process's event manager and mixer (as an event with one
/// instrument playing it), with its inputs and triggers in the Inputs menu, and checks a silent graph ("Why silent?").
/// The audition values are the window's: editing them does not change the document.
class plAudioGraphAssetDocumentWindow : public plDocumentWindow
{
public:
  plAudioGraphAssetDocumentWindow(plAudioGraphAssetDocument* pDocument);
  ~plAudioGraphAssetDocumentWindow();

  /// Properties on the right of the graph, Audition under it.
  static void ArrangePanels(plEditorUiDockManager& ref_panels);

private:
  void CommandHistoryEventHandler(const plCommandHistoryEvent& e);
  void Recompile();
  void UpdateFooter();

  void OnPlay();
  void OnStop();
  void ShowInputsMenu();
  void FireTrigger(const plString& sName);
  void SetAuditionValue(const plString& sName, float fValue);
  float GetAuditionValue(const plAudioGraphInputDesc& input) const;
  void OnAuditionStatus(const plAudioAuditionStatusMsgToEditor& status);
  void OnWhySilent();

  /// The preview volume slider or mute changed: stores it in the preferences and applies it to a playing preview.
  void OnPreviewVolumeChanged();

  plAudioGraphAssetDocument* m_pAssetDoc = nullptr;
  plEditorUiGraphView* m_pGraphView = nullptr;
  plAudioGraphController* m_pController = nullptr; ///< owned by m_pGraphView

  plEditorUiControlStrip* m_pToolStrip = nullptr;
  plUInt32 m_uiPlay = 0;
  plUInt32 m_uiStop = 0;
  plUInt32 m_uiInputs = 0;
  plUInt32 m_uiWhySilent = 0;
  plUInt32 m_uiPreviewMute = 0;
  plUInt32 m_uiPreviewVolume = 0;
  plUInt32 m_uiPreviewLabel = 0;
  plEditorUiAudioMeter* m_pMeter = nullptr;
  plEditorUiAudioMessageList* m_pMessages = nullptr;

  bool m_bAuditioning = false;
  bool m_bDirty = true;
  bool m_bIssuesShown = false;
  plUInt32 m_uiSeed = 1;
  plHashTable<plString, float> m_AuditionValues;
  plAudioAuditionStatusMsgToEditor m_LastStatus;
  plDynamicArray<plAudioGraphIssue> m_Issues;
  plEventSubscriptionID m_AuditionSubscription = 0;
  plEditorUiTimerGroup m_Timers;
};
