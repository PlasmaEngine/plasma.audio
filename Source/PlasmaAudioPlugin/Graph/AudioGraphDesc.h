#pragma once

#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Containers/HybridArray.h>
#include <Foundation/Strings/String.h>
#include <Foundation/Types/Delegate.h>
#include <Foundation/Types/Status.h>
#include <Foundation/Types/Variant.h>

class plStreamWriter;
class plStreamReader;
struct plAudioGraphOpContext;

/// \brief The data type of an Audio Graph pin.
///
/// Audio pins carry one mono buffer per block, Trigger pins up to plAudioGraphTriggers::MaxPerBlock frame offsets per
/// block, and the other types one value per block. A Clip value is an index into the graph's clip table (-1 = none).
enum class plAudioGraphPinType : plUInt8
{
  Audio,
  Trigger,
  Float,
  Int,
  Bool,
  Clip,
  String, ///< a constant only (no wires): event names
};

PL_DEFINE_AS_POD_TYPE(plAudioGraphPinType);

/// \brief Frames an Audio Graph processes per block. Control-rate values change at block boundaries, triggers land on
/// their exact frame inside a block.
constexpr plUInt32 plAudioGraphBlockFrames = 256;

/// \brief A slot index that means "not connected".
constexpr plUInt16 plAudioGraphNoSlot = 0xFFFF;

/// \brief The triggers of one block on one pin: frame offsets in increasing order.
struct plAudioGraphTriggers
{
  static constexpr plUInt32 MaxPerBlock = 16;

  plUInt16 m_uiCount = 0;
  plUInt16 m_Frames[MaxPerBlock] = {};

  void Clear() { m_uiCount = 0; }

  /// \brief Adds a trigger, keeping the offsets sorted. When full, the trigger merges with the closest one.
  void Add(plUInt32 uiFrame)
  {
    if (m_uiCount == MaxPerBlock)
      return;

    plUInt32 i = m_uiCount;
    while (i > 0 && m_Frames[i - 1] > uiFrame)
    {
      m_Frames[i] = m_Frames[i - 1];
      --i;
    }
    m_Frames[i] = static_cast<plUInt16>(uiFrame);
    ++m_uiCount;
  }

  void Merge(const plAudioGraphTriggers& other)
  {
    for (plUInt32 i = 0; i < other.m_uiCount; ++i)
      Add(other.m_Frames[i]);
  }
};

/// \brief One pin of a node type.
struct plAudioGraphPinDef
{
  const char* m_szName = nullptr;
  plAudioGraphPinType m_Type = plAudioGraphPinType::Float;
  float m_fDefault = 0.0f;
  /// \brief For Int pins shown as a choice: the names of the values 0, 1, 2... separated by '|'. Null otherwise.
  const char* m_szEnum = nullptr;
  /// \brief The input takes no wire: it is a constant of the node (e.g. the longest delay a Delay can be set to).
  bool m_bConstantOnly = false;
  const char* m_szTooltip = nullptr;
};

/// \brief Flags of a node type.
struct plAudioGraphNodeFlags
{
  enum Enum : plUInt8
  {
    None = 0,
    Inputs = 1 << 0,  ///< the Graph Inputs node: its outputs are the graph's interface
    Outputs = 1 << 1, ///< the Graph Outputs node: what the graph plays
    SideEffect = 1 << 2, ///< kept even when nothing reads its outputs (Graph Event)
    Heavy = 1 << 3,   ///< marked in the palette
    Subgraph = 1 << 4, ///< another graph played as a node: the compiler puts that graph's nodes in its place
  };
};

/// \brief A node type of the Audio Graph: its pins and its processing functions.
///
/// The registry (plAudioGraphNodeRegistry) is the single list both the runtime and the editor read: the editor creates
/// a node type per entry with its pins and constant inputs, the compiler resolves the names, the runtime processes.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphNodeType
{
  const char* m_szName = nullptr;
  const char* m_szCategory = nullptr;
  const char* m_szKeywords = nullptr;    ///< extra words the node palette finds the node by
  const char* m_szDescription = nullptr; ///< one sentence for the palette and the tooltip
  plArrayPtr<const plAudioGraphPinDef> m_Inputs;
  plArrayPtr<const plAudioGraphPinDef> m_Outputs;
  float m_fCost = 0.1f; ///< estimated microseconds per block at 48 kHz
  plUInt8 m_uiFlags = plAudioGraphNodeFlags::None;

  /// \brief Bytes of per-voice state, from the node's constants and the sample rate. Null = no state.
  plUInt32 (*m_GetStateSize)(const float* pConstants, plUInt32 uiSampleRate) = nullptr;
  /// \brief Called once per voice before the first block, on the audio thread. The state is zeroed before. Optional.
  void (*m_Init)(plAudioGraphOpContext& ref_ctx) = nullptr;
  /// \brief Processes one block on the device thread. Null for the interface nodes.
  void (*m_Process)(plAudioGraphOpContext& ref_ctx) = nullptr;

  plUInt32 FindInput(plStringView sName) const;
  plUInt32 FindOutput(plStringView sName) const;
};

/// \brief Every node type of the Audio Graph.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphNodeRegistry
{
public:
  static plUInt32 GetCount();
  static const plAudioGraphNodeType& Get(plUInt32 uiIndex);
  /// \brief Index of the node type of that name, or plInvalidIndex.
  static plUInt32 Find(plStringView sName);

  static constexpr const char* InputsNode = "Graph Inputs";
  static constexpr const char* OutputsNode = "Graph Outputs";
  static constexpr const char* OnPlay = "On Play";
  static constexpr const char* OnStop = "On Stop";
  static constexpr const char* SubgraphNode = "Subgraph";
  static constexpr const char* SubgraphPin = "Graph"; ///< the Subgraph constant naming the graph it plays
};

/// \brief A game-facing input of a graph: a parameter (Float, Int, Bool) or a trigger.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphInputDesc
{
  plString m_sName;
  plAudioGraphPinType m_Type = plAudioGraphPinType::Float;
  float m_fDefault = 0.0f;
  float m_fMin = 0.0f;
  float m_fMax = 1.0f;
  plUInt16 m_uiSlot = plAudioGraphNoSlot; ///< compiled: trigger slot for triggers, scalar slot otherwise
};

// ---------------------------------------------------------------------------------------------
// The graph as the editor hands it to the compiler
// ---------------------------------------------------------------------------------------------

struct PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphBuildNode
{
  plString m_sType;
  plString m_sId; ///< editor object id, carried into the compiled op for live values and messages
  /// \brief Constant per input pin, by pin name: numbers for Float/Int/Bool, the resource id for Clip, text for String.
  plHybridArray<plString, 8> m_ConstantNames;
  plHybridArray<plVariant, 8> m_ConstantValues;

  void SetConstant(plStringView sPin, const plVariant& value);
};

struct PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphBuildLink
{
  plUInt32 m_uiSourceNode = 0;
  plString m_sSourcePin;
  plUInt32 m_uiTargetNode = 0;
  plString m_sTargetPin;
};

struct PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphBuildDesc
{
  plDynamicArray<plAudioGraphInputDesc> m_Inputs;
  bool m_bStereo = false;
  bool m_bOneShot = true;
  plDynamicArray<plAudioGraphBuildNode> m_Nodes;
  plDynamicArray<plAudioGraphBuildLink> m_Links;

  plUInt32 AddNode(plStringView sType, plStringView sId = {});
  void Link(plUInt32 uiSource, plStringView sSourcePin, plUInt32 uiTarget, plStringView sTargetPin);
};

/// \brief A problem the compiler found. Errors stop the compile, warnings are reported with the result.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphIssue
{
  bool m_bError = false;
  plString m_sNodeId; ///< the node it is about (editor object id), empty for the whole graph
  plString m_sMessage;
};

// ---------------------------------------------------------------------------------------------
// The compiled graph
// ---------------------------------------------------------------------------------------------

/// \brief One processing step: a node with its slots.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphOpDesc
{
  plString m_sType;
  plString m_sNodeId;
  plHybridArray<plUInt16, 8> m_Inputs;     ///< slot per input pin (of the pin's type), plAudioGraphNoSlot = the constant
  plHybridArray<plUInt16, 4> m_Outputs;    ///< slot per output pin
  plHybridArray<float, 8> m_Constants;     ///< per input pin: the value used without a wire
  plHybridArray<plUInt16, 4> m_Clips;      ///< clip table entries this op may play (Clip Player)
  plUInt32 m_uiProbeOffset = 0;            ///< index of the op's first output in the probe arrays

  // runtime only
  plUInt32 m_uiType = plInvalidIndex;      ///< registry index, resolved on load
};

/// \brief A compiled Audio Graph: the processing steps in order and what the instance memory holds.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphDesc
{
  plDynamicArray<plAudioGraphInputDesc> m_Inputs;
  bool m_bStereo = false;
  bool m_bOneShot = true;

  plUInt16 m_uiAudioSlots = 2;   ///< slot 0 = silence, slot 1 = discarded output
  plUInt16 m_uiTriggerSlots = 2; ///< slot 0 = never fires, slot 1 = discarded output
  plUInt16 m_uiScalarSlots = 0;
  plUInt32 m_uiProbeCount = 0;   ///< outputs of all ops, for live values

  plUInt16 m_uiOnPlaySlot = 0;   ///< trigger slots of the built-in inputs
  plUInt16 m_uiOnStopSlot = 0;
  plUInt16 m_uiOutLeftSlot = 0;  ///< audio slots the graph plays (0 = silence)
  plUInt16 m_uiOutRightSlot = 0;
  plUInt16 m_uiFinishedSlot = 0; ///< trigger slot that ends a one-shot graph
  bool m_bFinishedWired = false;

  plDynamicArray<plString> m_Clips;      ///< clip resource ids
  plDynamicArray<plString> m_EventNames; ///< names Graph Event nodes send
  plDynamicArray<plAudioGraphOpDesc> m_Ops;

  float m_fCost = 0.0f; ///< estimated microseconds per block at 48 kHz
  plUInt32 m_uiPeakAudioBuffers = 0;

  plResult Save(plStreamWriter& inout_stream) const;
  plResult Load(plStreamReader& inout_stream);

  /// \brief Resolves the op types against the registry. Fails when a node type is unknown.
  plResult ResolveTypes();

  /// \brief Index of the input of that name, or plInvalidIndex.
  plUInt32 FindInput(plStringView sName) const;
};

/// \brief Hands the compiler the graph a Subgraph node names (its asset id). Fails when there is no such graph.
using plAudioGraphResolver = plDelegate<plResult(plStringView sGraph, plAudioGraphBuildDesc& out_graph)>;

/// \brief Turns a graph from the editor into a compiled graph.
///
/// Subgraph nodes are inlined before the compile: the named graph's nodes take the node's place, its Graph Inputs
/// outputs read what is wired (or set) on the Subgraph's input of that name (else the input's default), On Play and
/// On Stop are the outer graph's, and the Subgraph's Out, Out R and On Finished are what the inner Graph Outputs gets.
/// A graph that contains itself, directly or through others, is an error. Issues about inlined nodes name the Subgraph
/// node of the compiled graph.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphCompiler
{
public:
  /// \brief Compiles the graph. Fails with the first error; out_issues holds every error and warning.
  ///
  /// resolver finds the graphs Subgraph nodes play; sGraph is this graph's own id, to catch it containing itself.
  static plResult Compile(const plAudioGraphBuildDesc& graph, plAudioGraphDesc& out_desc, plDynamicArray<plAudioGraphIssue>& out_issues,
    const plAudioGraphResolver& resolver = plAudioGraphResolver(), plStringView sGraph = {});

  /// \brief Most Subgraph nodes deep a graph may nest.
  static constexpr plUInt32 MaxSubgraphDepth = 8;
};
