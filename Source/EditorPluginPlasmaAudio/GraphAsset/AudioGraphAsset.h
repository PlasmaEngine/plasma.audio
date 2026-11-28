#pragma once

#include <EditorFramework/Assets/AssetDocument.h>
#include <EditorPluginPlasmaAudio/EditorPluginPlasmaAudioDLL.h>
#include <EnginePluginPlasmaAudio/Audition/AudioAuditionMessages.h>
#include <PlasmaAudioPlugin/Graph/AudioGraphDesc.h>
#include <ToolsFoundation/VisualGraph/VisualGraphObjectManager.h>

/// \brief Base of every Audio Graph node type. The node types with constant inputs are phantom types the editor makes
/// from the runtime's node registry (plAudioGraphNodeRegistry), so the runtime list is the only list.
class plAudioGraphNodeBase : public plReflectedClass
{
  PL_ADD_DYNAMIC_REFLECTION(plAudioGraphNodeBase, plReflectedClass);
};

/// \brief The type of a graph input.
struct plAudioGraphInputKind
{
  using StorageType = plUInt8;
  enum Enum : StorageType
  {
    Float,
    Int,
    Bool,
    Trigger,
    Default = Float
  };
};
PL_DECLARE_REFLECTABLE_TYPE(PL_NO_LINKAGE, plAudioGraphInputKind);

/// \brief One game-facing input of the graph. A Float, Int or Bool input follows the event parameter of the same name
/// (else the global parameter of that name); a Trigger fires when the game sets an event parameter of its name.
class plAudioGraphInputProperty : public plReflectedClass
{
  PL_ADD_DYNAMIC_REFLECTION(plAudioGraphInputProperty, plReflectedClass);

public:
  plString m_sName;
  plEnum<plAudioGraphInputKind> m_eType;
  float m_fDefault = 0.0f;
  float m_fMin = 0.0f;
  float m_fMax = 1.0f;
};

/// \brief The Graph Inputs node: its outputs are On Play, On Stop and the graph's inputs.
class plAudioGraphInputsNode : public plAudioGraphNodeBase
{
  PL_ADD_DYNAMIC_REFLECTION(plAudioGraphInputsNode, plAudioGraphNodeBase);

public:
  plDynamicArray<plAudioGraphInputProperty> m_Inputs;
};

/// \brief The Graph Outputs node: what the graph plays and the trigger that ends it.
class plAudioGraphOutputsNode : public plAudioGraphNodeBase
{
  PL_ADD_DYNAMIC_REFLECTION(plAudioGraphOutputsNode, plAudioGraphNodeBase);

public:
  bool m_bStereo = false;
  bool m_bOneShot = true;
};

/// \brief The editor's node types: the registry index of a node object's type, and the pin types.
class plAudioGraphNodeTypes
{
public:
  /// Registers a phantom type per registry node (except the interface nodes, which are real classes). Plugin load.
  static void Register();
  static void Unregister();

  /// The registry index of a node type, or plInvalidIndex.
  static plUInt32 GetRegistryIndex(const plRTTI* pType);

  /// The editor type of a registry node.
  static const plRTTI* GetType(plUInt32 uiRegistryIndex);

  /// The editor type of the node type of that registry name; null when unknown.
  static const plRTTI* GetType(plStringView sRegistryName);

  /// Colour and shape of a pin type; every type differs in both.
  static plColorGammaUB GetPinColor(plAudioGraphPinType type);
  static plVisualGraphPin::Shape GetPinShape(plAudioGraphPinType type);
  static plStringView GetPinTypeName(plAudioGraphPinType type);
};

/// \brief The Audio Graph's nodes and wires: pins from the registry, the compiler's connection rules (one wire per
/// non-trigger input, loops rejected, Int and Bool into Float).
class plAudioGraphNodeManager : public plVisualGraphObjectManager
{
public:
  plAudioGraphNodeManager();
  ~plAudioGraphNodeManager();

  /// The data type of a pin.
  plAudioGraphPinType GetPinDataType(const plVisualGraphPin& pin) const;

  /// The registry pin definition of a pin; null for the Graph Inputs node's pins.
  const plAudioGraphPinDef* GetPinDef(const plVisualGraphPin& pin) const;

  /// The Graph Inputs node's inputs, in order: name and type.
  void GetGraphInputs(const plDocumentObject* pInputsNode, plDynamicArray<plAudioGraphInputDesc>& out_inputs) const;

  /// A Subgraph node's inputs: those of the graph it plays (from that asset's meta info), name and type.
  void GetSubgraphInputs(const plDocumentObject* pSubgraphNode, plDynamicArray<plAudioGraphInputDesc>& out_inputs) const;

  /// Whether the object is a Subgraph node.
  static bool IsSubgraphNode(const plDocumentObject* pObject);

  virtual void GetCreateableTypes(plHybridArray<const plRTTI*, 32>& ref_types) const override;
  virtual void GetNodeCreationTemplates(plDynamicArray<plVisualGraphNodeDesc>& out_templates) const override;
  virtual plUInt8 ScorePinMatch(const plVisualGraphPin& fromPin, const plVisualGraphPin& candidate) const override;
  virtual plString GetPinTypeName(const plVisualGraphPin& pin) const override;

private:
  virtual bool InternalIsNode(const plDocumentObject* pObject) const override;
  virtual void InternalCreatePins(const plDocumentObject* pObject, NodeInternal& ref_node) override;
  virtual plStatus InternalCanConnect(const plVisualGraphPin& source, const plVisualGraphPin& target, CanConnectResult& out_result) const override;

  void ObjectPropertyEventHandler(const plDocumentObjectPropertyEvent& e);
  void ObjectStructureEventHandler(const plDocumentObjectStructureEvent& e);

  /// Recreates the Graph Inputs node's pins when one of its inputs (a child object) changed.
  void RecreateInputPins(const plDocumentObject* pObject);
};

/// \brief What an event needs to know about a graph without opening it: its inputs and whether it is stereo.
class plAudioGraphAssetMetaInfo : public plReflectedClass
{
  PL_ADD_DYNAMIC_REFLECTION(plAudioGraphAssetMetaInfo, plReflectedClass);

public:
  plDynamicArray<plString> m_InputNames;
  plDynamicArray<plString> m_InputTypes; ///< "Float", "Int", "Bool", "Trigger"
  plDynamicArray<float> m_InputDefaults;
  bool m_bStereo = false;
  bool m_bOneShot = true;

  /// \brief The meta info of the graph asset with that GUID. False for an unknown asset.
  static bool Find(plStringView sAssetGuid, plAudioGraphAssetMetaInfo& out_info, plString* out_pDisplayName = nullptr);
};

/// \brief An Audio Graph asset (.plAudioGraphAsset): a node graph that builds a sound. It transforms into a compiled
/// plAudioGraphDesc that audio events play through a playlist entry.
class plAudioGraphAssetDocument : public plAssetDocument
{
  PL_ADD_DYNAMIC_REFLECTION(plAudioGraphAssetDocument, plAssetDocument);

public:
  plAudioGraphAssetDocument(plStringView sDocumentPath);
  ~plAudioGraphAssetDocument();

  /// \brief The graph as it is edited now, for the compiler.
  plStatus BuildGraph(plAudioGraphBuildDesc& out_graph) const;

  /// \brief Compiles the graph as it is edited now. Issues name nodes by their object GUID.
  plResult Compile(plAudioGraphDesc& out_desc, plDynamicArray<plAudioGraphIssue>& out_issues) const;

  /// \brief The Graph Inputs and Graph Outputs nodes; null when the graph has none.
  const plDocumentObject* FindInputsNode() const;
  const plDocumentObject* FindOutputsNode() const;

  /// \brief The audio events of the project whose playlists play this graph: their display names and GUIDs.
  void FindUsingEvents(plDynamicArray<plString>& out_names, plDynamicArray<plUuid>& out_guids) const;

  /// \brief The audition status the engine process reported last.
  const plAudioAuditionStatusMsgToEditor& GetAuditionStatus() const { return m_AuditionStatus; }

  /// \brief Raised for every audition status from the engine process.
  plEvent<const plAudioAuditionStatusMsgToEditor&> m_AuditionEvents;

protected:
  virtual void HandleEngineMessage(const plEditorEngineDocumentMsg* pMsg) override;
  virtual void UpdateAssetDocumentInfo(plAssetDocumentInfo* pInfo) const override;
  virtual plTransformStatus InternalTransformAsset(plStreamWriter& stream, plStringView sOutputTag, const plPlatformProfile* pAssetProfile, const plAssetFileHeader& AssetHeader, plBitflags<plTransformFlags> transformFlags) override;

  virtual void GetSupportedMimeTypesForPasting(plHybridArray<plString, 4>& out_MimeTypes) const override;
  virtual bool CopySelectedObjects(plAbstractObjectGraph& out_objectGraph, plStringBuilder& out_MimeType) const override;
  virtual bool Paste(const plArrayPtr<PasteInfo>& info, const plAbstractObjectGraph& objectGraph, bool bAllowPickedPosition, plStringView sMimeType) override;

  virtual void InternalGetMetaDataHash(const plDocumentObject* pObject, plUInt64& inout_uiHash) const override;
  virtual void AttachMetaDataBeforeSaving(plAbstractObjectGraph& graph) const override;
  virtual void RestoreMetaDataAfterLoading(const plAbstractObjectGraph& graph, bool bUndoable) override;
  virtual void InitializeAfterLoading(bool bFirstTimeCreation) override;

private:
  plAudioAuditionStatusMsgToEditor m_AuditionStatus;
};

/// Action maps of the Audio Graph window. Called when the plugin loads.
void plConfigureAudioGraphAsset();
