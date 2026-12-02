#include <EditorPluginPlasmaAudio/EditorPluginPlasmaAudioPCH.h>

#include <EditorFramework/Actions/AssetActions.h>
#include <EditorFramework/Actions/ProjectActions.h>
#include <EditorFramework/Assets/AssetCurator.h>
#include <EditorPluginPlasmaAudio/GraphAsset/AudioGraphAsset.h>
#include <Foundation/Reflection/ReflectionUtils.h>
#include <Foundation/Serialization/AbstractObjectGraph.h>
#include <Foundation/Utilities/ConversionUtils.h>
#include <GuiFoundation/Action/CommandHistoryActions.h>
#include <GuiFoundation/Action/DocumentActions.h>
#include <GuiFoundation/Action/EditActions.h>
#include <GuiFoundation/Action/StandardMenus.h>
#include <GuiFoundation/EngineUi/EngineGraphView.h>
#include <ToolsFoundation/Command/TreeCommands.h>
#include <ToolsFoundation/Command/VisualGraphCommands.h>
#include <ToolsFoundation/Reflection/PhantomRttiManager.h>

// clang-format off
PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioGraphNodeBase, 1, plRTTINoAllocator)
{
  PL_BEGIN_ATTRIBUTES
  {
    new plHiddenAttribute(),
  }
  PL_END_ATTRIBUTES;
}
PL_END_DYNAMIC_REFLECTED_TYPE;

PL_BEGIN_STATIC_REFLECTED_ENUM(plAudioGraphInputKind, 1)
  PL_ENUM_CONSTANTS(plAudioGraphInputKind::Float, plAudioGraphInputKind::Int, plAudioGraphInputKind::Bool, plAudioGraphInputKind::Trigger)
PL_END_STATIC_REFLECTED_ENUM;

PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioGraphInputProperty, 1, plRTTIDefaultAllocator<plAudioGraphInputProperty>)
{
  PL_BEGIN_PROPERTIES
  {
    PL_MEMBER_PROPERTY("Name", m_sName),
    PL_ENUM_MEMBER_PROPERTY("Type", plAudioGraphInputKind, m_eType),
    PL_MEMBER_PROPERTY("Default", m_fDefault),
    PL_MEMBER_PROPERTY("Min", m_fMin),
    PL_MEMBER_PROPERTY("Max", m_fMax)->AddAttributes(new plDefaultValueAttribute(1.0f)),
  }
  PL_END_PROPERTIES;
}
PL_END_DYNAMIC_REFLECTED_TYPE;

PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioGraphInputsNode, 1, plRTTIDefaultAllocator<plAudioGraphInputsNode>)
{
  PL_BEGIN_PROPERTIES
  {
    PL_ARRAY_MEMBER_PROPERTY("Inputs", m_Inputs),
  }
  PL_END_PROPERTIES;
  PL_BEGIN_ATTRIBUTES
  {
    new plCategoryAttribute("Interface"),
  }
  PL_END_ATTRIBUTES;
}
PL_END_DYNAMIC_REFLECTED_TYPE;

PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioGraphOutputsNode, 1, plRTTIDefaultAllocator<plAudioGraphOutputsNode>)
{
  PL_BEGIN_PROPERTIES
  {
    PL_MEMBER_PROPERTY("Stereo", m_bStereo),
    PL_MEMBER_PROPERTY("OneShot", m_bOneShot)->AddAttributes(new plDefaultValueAttribute(true)),
  }
  PL_END_PROPERTIES;
  PL_BEGIN_ATTRIBUTES
  {
    new plCategoryAttribute("Interface"),
  }
  PL_END_ATTRIBUTES;
}
PL_END_DYNAMIC_REFLECTED_TYPE;

PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioGraphAssetMetaInfo, 1, plRTTIDefaultAllocator<plAudioGraphAssetMetaInfo>)
{
  PL_BEGIN_PROPERTIES
  {
    PL_ARRAY_MEMBER_PROPERTY("InputNames", m_InputNames),
    PL_ARRAY_MEMBER_PROPERTY("InputTypes", m_InputTypes),
    PL_ARRAY_MEMBER_PROPERTY("InputDefaults", m_InputDefaults),
    PL_MEMBER_PROPERTY("Stereo", m_bStereo),
    PL_MEMBER_PROPERTY("OneShot", m_bOneShot),
  }
  PL_END_PROPERTIES;
}
PL_END_DYNAMIC_REFLECTED_TYPE;

PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioGraphAssetDocument, 1, plRTTINoAllocator)
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

namespace
{
  constexpr const char* s_szMimeType = "application/plEditor.AudioGraph";
  constexpr const char* s_szPhantomPlugin = "AudioGraphTypes";

  plHashTable<const plRTTI*, plUInt32> s_TypeToIndex;
  plDynamicArray<const plRTTI*> s_IndexToType;

  /// The phantom types Register() added, by name. Not by pointer: plPhantomRttiManager deletes every phantom type when
  /// any plugin starts to unload, which is before this plugin's own unload callback runs.
  struct PhantomTypeEntry
  {
    plString m_sTypeName;
    bool m_bIsEnum = false;
  };
  plDynamicArray<PhantomTypeEntry> s_PhantomTypes;

  /// "Multiply (Audio)" -> "MultiplyAudio"
  void AppendIdentifier(plStringBuilder& inout_s, plStringView sName)
  {
    for (auto it = sName.GetIteratorFront(); it.IsValid(); ++it)
    {
      const plUInt32 c = it.GetCharacter();
      if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
        inout_s.Append(c);
    }
  }

  plAudioGraphPinType InputKindToPinType(plInt64 iKind)
  {
    switch (iKind)
    {
      case plAudioGraphInputKind::Int:
        return plAudioGraphPinType::Int;
      case plAudioGraphInputKind::Bool:
        return plAudioGraphPinType::Bool;
      case plAudioGraphInputKind::Trigger:
        return plAudioGraphPinType::Trigger;
      default:
        return plAudioGraphPinType::Float;
    }
  }

  bool CanFeed(plAudioGraphPinType source, plAudioGraphPinType target)
  {
    if (source == target)
      return source != plAudioGraphPinType::String;
    if (target == plAudioGraphPinType::Float && (source == plAudioGraphPinType::Int || source == plAudioGraphPinType::Bool))
      return true;
    if (target == plAudioGraphPinType::Int && source == plAudioGraphPinType::Bool)
      return true;
    return false;
  }

  /// A pin of a registry node, not a wire: constants are node properties.
  bool IsPinWired(const plAudioGraphPinDef& pin) { return !pin.m_bConstantOnly && pin.m_Type != plAudioGraphPinType::String; }

  /// A node property: inputs that take no wire, and every value input (its value when unconnected).
  bool IsPinProperty(const plAudioGraphPinDef& pin) { return pin.m_Type != plAudioGraphPinType::Audio && pin.m_Type != plAudioGraphPinType::Trigger; }

  /// The children of an object under a property, in index order.
  void GetChildrenOf(const plDocumentObject* pObject, plStringView sProperty, plHybridArray<const plDocumentObject*, 8>& out_children)
  {
    out_children.Clear();
    for (const plDocumentObject* pChild : pObject->GetChildren())
    {
      if (pChild->GetParentProperty() == sProperty)
        out_children.PushBack(pChild);
    }
    out_children.Sort([](const plDocumentObject* a, const plDocumentObject* b)
      { return a->GetPropertyIndex().ConvertTo<plInt32>() < b->GetPropertyIndex().ConvertTo<plInt32>(); });
  }
} // namespace

// ---------------------------------------------------------------------------------------------
// node types
// ---------------------------------------------------------------------------------------------

void plAudioGraphNodeTypes::Register()
{
  const plUInt32 uiCount = plAudioGraphNodeRegistry::GetCount();
  s_IndexToType.SetCount(uiCount);

  for (plUInt32 i = 0; i < uiCount; ++i)
  {
    const plAudioGraphNodeType& node = plAudioGraphNodeRegistry::Get(i);

    if (node.m_uiFlags & plAudioGraphNodeFlags::Inputs)
    {
      s_IndexToType[i] = plGetStaticRTTI<plAudioGraphInputsNode>();
      s_TypeToIndex[s_IndexToType[i]] = i;
      continue;
    }

    if (node.m_uiFlags & plAudioGraphNodeFlags::Outputs)
    {
      s_IndexToType[i] = plGetStaticRTTI<plAudioGraphOutputsNode>();
      s_TypeToIndex[s_IndexToType[i]] = i;
      continue;
    }

    plStringBuilder sTypeName("plAudioGraphNode_");
    AppendIdentifier(sTypeName, node.m_szName);

    plReflectedTypeDescriptor desc;
    desc.m_sTypeName = sTypeName;
    desc.m_sPluginName = s_szPhantomPlugin;
    desc.m_sParentTypeName = plGetStaticRTTI<plAudioGraphNodeBase>()->GetTypeName();
    desc.m_Flags = plTypeFlags::Phantom | plTypeFlags::Class;
    desc.m_uiTypeVersion = 1;

    for (const plAudioGraphPinDef& pin : node.m_Inputs)
    {
      if (!IsPinProperty(pin))
        continue;

      plReflectedPropertyDescriptor prop;
      prop.m_Category = plPropertyCategory::Member;
      prop.m_sName = pin.m_szName;

      switch (pin.m_Type)
      {
        case plAudioGraphPinType::Int:
          if (pin.m_szEnum != nullptr)
          {
            // a choice: a phantom enum with the names of the values 0, 1, 2...
            plStringBuilder sEnumName("plAudioGraphEnum_");
            AppendIdentifier(sEnumName, node.m_szName);
            sEnumName.Append("_");
            AppendIdentifier(sEnumName, pin.m_szName);

            plReflectedTypeDescriptor descEnum;
            descEnum.m_sTypeName = sEnumName;
            descEnum.m_sPluginName = s_szPhantomPlugin;
            descEnum.m_sParentTypeName = plGetStaticRTTI<plEnumBase>()->GetTypeName();
            descEnum.m_Flags = plTypeFlags::IsEnum | plTypeFlags::Phantom;
            descEnum.m_uiTypeVersion = 1;

            plArrayPtr<plPropertyAttribute* const> noAttributes;
            plStringBuilder sValue;
            sValue.SetFormat("{0}::Default", sEnumName);
            descEnum.m_Properties.PushBack(plReflectedPropertyDescriptor(sValue, static_cast<plInt32>(pin.m_fDefault), noAttributes));

            plHybridArray<plStringView, 8> names;
            plStringView(pin.m_szEnum).Split(false, names, "|");
            for (plUInt32 v = 0; v < names.GetCount(); ++v)
            {
              sValue.Set(sEnumName, "::");
              AppendIdentifier(sValue, names[v]);
              descEnum.m_Properties.PushBack(plReflectedPropertyDescriptor(sValue, static_cast<plInt32>(v), noAttributes));
            }

            const plRTTI* pEnum = plPhantomRttiManager::RegisterType(descEnum);
            s_PhantomTypes.PushBack({pEnum->GetTypeName(), true});

            prop.m_sType = pEnum->GetTypeName();
            prop.m_Flags = plPropertyFlags::Phantom | plPropertyFlags::IsEnum;
            prop.m_Attributes.PushBack(PL_DEFAULT_NEW(plDefaultValueAttribute, static_cast<plInt32>(pin.m_fDefault)));
          }
          else
          {
            prop.m_sType = plGetStaticRTTI<plInt32>()->GetTypeName();
            prop.m_Flags = plPropertyFlags::Phantom | plPropertyFlags::StandardType;
            prop.m_Attributes.PushBack(PL_DEFAULT_NEW(plDefaultValueAttribute, static_cast<plInt32>(pin.m_fDefault)));
          }
          break;

        case plAudioGraphPinType::Bool:
          prop.m_sType = plGetStaticRTTI<bool>()->GetTypeName();
          prop.m_Flags = plPropertyFlags::Phantom | plPropertyFlags::StandardType;
          prop.m_Attributes.PushBack(PL_DEFAULT_NEW(plDefaultValueAttribute, pin.m_fDefault >= 0.5f));
          break;

        case plAudioGraphPinType::Clip:
          prop.m_sType = plGetStaticRTTI<plString>()->GetTypeName();
          prop.m_Flags = plPropertyFlags::Phantom | plPropertyFlags::StandardType;
          prop.m_Attributes.PushBack(PL_DEFAULT_NEW(plAssetBrowserAttribute, "CompatibleAsset_Audio_Clip", plDependencyFlags::Package));
          break;

        case plAudioGraphPinType::String:
          prop.m_sType = plGetStaticRTTI<plString>()->GetTypeName();
          prop.m_Flags = plPropertyFlags::Phantom | plPropertyFlags::StandardType;
          // the graph a Subgraph plays: compiled into this graph, so a change to it transforms this graph again
          if ((node.m_uiFlags & plAudioGraphNodeFlags::Subgraph) && plStringView(pin.m_szName) == plAudioGraphNodeRegistry::SubgraphPin)
            prop.m_Attributes.PushBack(PL_DEFAULT_NEW(plAssetBrowserAttribute, "CompatibleAsset_Audio_Graph", plDependencyFlags::Transform));
          break;

        default:
          prop.m_sType = plGetStaticRTTI<float>()->GetTypeName();
          prop.m_Flags = plPropertyFlags::Phantom | plPropertyFlags::StandardType;
          prop.m_Attributes.PushBack(PL_DEFAULT_NEW(plDefaultValueAttribute, pin.m_fDefault));
          break;
      }

      desc.m_Properties.PushBack(prop);
    }

    desc.m_Attributes.PushBack(PL_DEFAULT_NEW(plCategoryAttribute, node.m_szCategory));

    const plRTTI* pType = plPhantomRttiManager::RegisterType(desc);
    s_PhantomTypes.PushBack({pType->GetTypeName(), false});
    s_IndexToType[i] = pType;
    s_TypeToIndex[pType] = i;
  }
}

void plAudioGraphNodeTypes::Unregister()
{
  // Node types first, then the enums their properties use. A type that is gone was already deleted by
  // plPhantomRttiManager, which removes every phantom type before a plugin unloads (editor shutdown included).
  auto UnregisterIfPresent = [](const PhantomTypeEntry& entry)
  {
    const plRTTI* pType = plRTTI::FindTypeByName(entry.m_sTypeName);

    if (pType != nullptr && pType->GetTypeFlags().IsSet(plTypeFlags::Phantom))
      plPhantomRttiManager::UnregisterType(pType);
  };

  for (plUInt32 i = s_PhantomTypes.GetCount(); i > 0; --i)
  {
    if (!s_PhantomTypes[i - 1].m_bIsEnum)
      UnregisterIfPresent(s_PhantomTypes[i - 1]);
  }

  for (plUInt32 i = s_PhantomTypes.GetCount(); i > 0; --i)
  {
    if (s_PhantomTypes[i - 1].m_bIsEnum)
      UnregisterIfPresent(s_PhantomTypes[i - 1]);
  }

  s_PhantomTypes.Clear();
  s_IndexToType.Clear();
  s_TypeToIndex.Clear();
}

plUInt32 plAudioGraphNodeTypes::GetRegistryIndex(const plRTTI* pType)
{
  plUInt32 uiIndex = plInvalidIndex;
  s_TypeToIndex.TryGetValue(pType, uiIndex);
  return uiIndex;
}

const plRTTI* plAudioGraphNodeTypes::GetType(plUInt32 uiRegistryIndex)
{
  return uiRegistryIndex < s_IndexToType.GetCount() ? s_IndexToType[uiRegistryIndex] : nullptr;
}

const plRTTI* plAudioGraphNodeTypes::GetType(plStringView sRegistryName)
{
  return GetType(plAudioGraphNodeRegistry::Find(sRegistryName));
}

plColorGammaUB plAudioGraphNodeTypes::GetPinColor(plAudioGraphPinType type)
{
  switch (type)
  {
    case plAudioGraphPinType::Audio:
      return plColorGammaUB(11, 222, 179);
    case plAudioGraphPinType::Trigger:
      return plColorGammaUB(242, 193, 78);
    case plAudioGraphPinType::Float:
      return plColorGammaUB(143, 180, 255);
    case plAudioGraphPinType::Int:
      return plColorGammaUB(195, 155, 255);
    case plAudioGraphPinType::Bool:
      return plColorGammaUB(155, 227, 143);
    case plAudioGraphPinType::Clip:
      return plColorGammaUB(255, 138, 107);
    default:
      return plColorGammaUB(190, 190, 190);
  }
}

plVisualGraphPin::Shape plAudioGraphNodeTypes::GetPinShape(plAudioGraphPinType type)
{
  switch (type)
  {
    case plAudioGraphPinType::Trigger:
      return plVisualGraphPin::Shape::Arrow;
    case plAudioGraphPinType::Float:
      return plVisualGraphPin::Shape::RoundRect;
    case plAudioGraphPinType::Int:
    case plAudioGraphPinType::Bool:
      return plVisualGraphPin::Shape::Rect;
    case plAudioGraphPinType::Clip:
      return plVisualGraphPin::Shape::RoundRect;
    default:
      return plVisualGraphPin::Shape::Circle;
  }
}

plStringView plAudioGraphNodeTypes::GetPinTypeName(plAudioGraphPinType type)
{
  switch (type)
  {
    case plAudioGraphPinType::Audio:
      return "Audio";
    case plAudioGraphPinType::Trigger:
      return "Trigger";
    case plAudioGraphPinType::Float:
      return "Float";
    case plAudioGraphPinType::Int:
      return "Int";
    case plAudioGraphPinType::Bool:
      return "Bool";
    case plAudioGraphPinType::Clip:
      return "Clip";
    default:
      return "Text";
  }
}

// ---------------------------------------------------------------------------------------------
// node manager
// ---------------------------------------------------------------------------------------------

plAudioGraphNodeManager::plAudioGraphNodeManager()
{
  m_PropertyEvents.AddEventHandler(plMakeDelegate(&plAudioGraphNodeManager::ObjectPropertyEventHandler, this));
  m_StructureEvents.AddEventHandler(plMakeDelegate(&plAudioGraphNodeManager::ObjectStructureEventHandler, this));
}

plAudioGraphNodeManager::~plAudioGraphNodeManager()
{
  m_PropertyEvents.RemoveEventHandler(plMakeDelegate(&plAudioGraphNodeManager::ObjectPropertyEventHandler, this));
  m_StructureEvents.RemoveEventHandler(plMakeDelegate(&plAudioGraphNodeManager::ObjectStructureEventHandler, this));
}

bool plAudioGraphNodeManager::InternalIsNode(const plDocumentObject* pObject) const
{
  return pObject->GetTypeAccessor().GetType()->IsDerivedFrom<plAudioGraphNodeBase>();
}

void plAudioGraphNodeManager::GetGraphInputs(const plDocumentObject* pInputsNode, plDynamicArray<plAudioGraphInputDesc>& out_inputs) const
{
  out_inputs.Clear();
  if (pInputsNode == nullptr)
    return;

  plHybridArray<const plDocumentObject*, 8> children;
  GetChildrenOf(pInputsNode, "Inputs", children);

  for (const plDocumentObject* pChild : children)
  {
    const auto& accessor = pChild->GetTypeAccessor();
    plAudioGraphInputDesc& input = out_inputs.ExpandAndGetRef();
    input.m_sName = accessor.GetValue("Name").ConvertTo<plString>();
    input.m_Type = InputKindToPinType(accessor.GetValue("Type").ConvertTo<plInt64>());
    input.m_fDefault = accessor.GetValue("Default").ConvertTo<float>();
    input.m_fMin = accessor.GetValue("Min").ConvertTo<float>();
    input.m_fMax = accessor.GetValue("Max").ConvertTo<float>();
  }
}

bool plAudioGraphNodeManager::IsSubgraphNode(const plDocumentObject* pObject)
{
  const plUInt32 uiIndex = plAudioGraphNodeTypes::GetRegistryIndex(pObject->GetTypeAccessor().GetType());
  return uiIndex != plInvalidIndex && (plAudioGraphNodeRegistry::Get(uiIndex).m_uiFlags & plAudioGraphNodeFlags::Subgraph) != 0;
}

void plAudioGraphNodeManager::GetSubgraphInputs(const plDocumentObject* pSubgraphNode, plDynamicArray<plAudioGraphInputDesc>& out_inputs) const
{
  out_inputs.Clear();

  plAudioGraphAssetMetaInfo info;
  const plString sGraph = pSubgraphNode->GetTypeAccessor().GetValue(plAudioGraphNodeRegistry::SubgraphPin).ConvertTo<plString>();
  if (!plAudioGraphAssetMetaInfo::Find(sGraph, info))
    return;

  for (plUInt32 i = 0; i < info.m_InputNames.GetCount(); ++i)
  {
    plAudioGraphInputDesc& input = out_inputs.ExpandAndGetRef();
    input.m_sName = info.m_InputNames[i];
    const plStringView sType = i < info.m_InputTypes.GetCount() ? plStringView(info.m_InputTypes[i]) : plStringView("Float");
    input.m_Type = sType == "Trigger" ? plAudioGraphPinType::Trigger : sType == "Int" ? plAudioGraphPinType::Int : sType == "Bool" ? plAudioGraphPinType::Bool : plAudioGraphPinType::Float;
    input.m_fDefault = i < info.m_InputDefaults.GetCount() ? info.m_InputDefaults[i] : 0.0f;
  }
}

void plAudioGraphNodeManager::InternalCreatePins(const plDocumentObject* pObject, NodeInternal& ref_node)
{
  const plUInt32 uiIndex = plAudioGraphNodeTypes::GetRegistryIndex(pObject->GetTypeAccessor().GetType());
  if (uiIndex == plInvalidIndex)
    return;

  auto AddPin = [&](plVisualGraphPin::Type pinType, plStringView sName, plAudioGraphPinType dataType)
  {
    plUniquePtr<plVisualGraphPin> pPin = PL_DEFAULT_NEW(plVisualGraphPin, pinType, sName, plAudioGraphNodeTypes::GetPinColor(dataType), pObject);
    pPin->m_Shape = plAudioGraphNodeTypes::GetPinShape(dataType);
    (pinType == plVisualGraphPin::Type::Input ? ref_node.m_Inputs : ref_node.m_Outputs).PushBack(std::move(pPin));
  };

  if (pObject->GetTypeAccessor().GetType() == plGetStaticRTTI<plAudioGraphInputsNode>())
  {
    AddPin(plVisualGraphPin::Type::Output, plAudioGraphNodeRegistry::OnPlay, plAudioGraphPinType::Trigger);
    AddPin(plVisualGraphPin::Type::Output, plAudioGraphNodeRegistry::OnStop, plAudioGraphPinType::Trigger);

    plDynamicArray<plAudioGraphInputDesc> inputs;
    GetGraphInputs(pObject, inputs);
    for (const plAudioGraphInputDesc& input : inputs)
    {
      if (!input.m_sName.IsEmpty())
        AddPin(plVisualGraphPin::Type::Output, input.m_sName, input.m_Type);
    }
    return;
  }

  const plAudioGraphNodeType& node = plAudioGraphNodeRegistry::Get(uiIndex);
  for (const plAudioGraphPinDef& pin : node.m_Inputs)
  {
    if (IsPinWired(pin))
      AddPin(plVisualGraphPin::Type::Input, pin.m_szName, pin.m_Type);
  }

  // a Subgraph's inputs are those of the graph it plays
  if (node.m_uiFlags & plAudioGraphNodeFlags::Subgraph)
  {
    plDynamicArray<plAudioGraphInputDesc> inputs;
    GetSubgraphInputs(pObject, inputs);
    for (const plAudioGraphInputDesc& input : inputs)
    {
      if (!input.m_sName.IsEmpty())
        AddPin(plVisualGraphPin::Type::Input, input.m_sName, input.m_Type);
    }
  }

  for (const plAudioGraphPinDef& pin : node.m_Outputs)
  {
    AddPin(plVisualGraphPin::Type::Output, pin.m_szName, pin.m_Type);
  }
}

const plAudioGraphPinDef* plAudioGraphNodeManager::GetPinDef(const plVisualGraphPin& pin) const
{
  const plUInt32 uiIndex = plAudioGraphNodeTypes::GetRegistryIndex(pin.GetParent()->GetTypeAccessor().GetType());
  if (uiIndex == plInvalidIndex)
    return nullptr;

  const plAudioGraphNodeType& node = plAudioGraphNodeRegistry::Get(uiIndex);
  const bool bInput = pin.GetType() == plVisualGraphPin::Type::Input;
  const plUInt32 uiPin = bInput ? node.FindInput(pin.GetName()) : node.FindOutput(pin.GetName());
  if (uiPin == plInvalidIndex)
    return nullptr;
  return bInput ? &node.m_Inputs[uiPin] : &node.m_Outputs[uiPin];
}

plAudioGraphPinType plAudioGraphNodeManager::GetPinDataType(const plVisualGraphPin& pin) const
{
  if (const plAudioGraphPinDef* pDef = GetPinDef(pin))
    return pDef->m_Type;

  // the Graph Inputs node: On Play, On Stop and the inputs
  if (pin.GetParent()->GetTypeAccessor().GetType() == plGetStaticRTTI<plAudioGraphInputsNode>())
  {
    plDynamicArray<plAudioGraphInputDesc> inputs;
    GetGraphInputs(pin.GetParent(), inputs);
    for (const plAudioGraphInputDesc& input : inputs)
    {
      if (input.m_sName == pin.GetName())
        return input.m_Type;
    }
  }

  // a Subgraph: the inputs of the graph it plays
  if (pin.GetType() == plVisualGraphPin::Type::Input && IsSubgraphNode(pin.GetParent()))
  {
    plDynamicArray<plAudioGraphInputDesc> inputs;
    GetSubgraphInputs(pin.GetParent(), inputs);
    for (const plAudioGraphInputDesc& input : inputs)
    {
      if (input.m_sName == pin.GetName())
        return input.m_Type;
    }
  }

  return plAudioGraphPinType::Trigger;
}

plStatus plAudioGraphNodeManager::InternalCanConnect(const plVisualGraphPin& source, const plVisualGraphPin& target, CanConnectResult& out_result) const
{
  out_result = CanConnectResult::ConnectNever;

  const plAudioGraphPinType sourceType = GetPinDataType(source);
  const plAudioGraphPinType targetType = GetPinDataType(target);

  if (!CanFeed(sourceType, targetType))
  {
    if (sourceType == plAudioGraphPinType::Float && targetType == plAudioGraphPinType::Audio)
      return plStatus("A Float cannot feed an Audio input: put a 'Float to Audio' node in between.");

    return plStatus(plFmt("{} · {} takes {}, but {} gives {}.", target.GetParent()->GetTypeAccessor().GetType()->GetTypeName(), target.GetName(),
      plAudioGraphNodeTypes::GetPinTypeName(targetType), source.GetName(), plAudioGraphNodeTypes::GetPinTypeName(sourceType)));
  }

  if (WouldConnectionCreateCircle(source, target))
    return plStatus("This wire would make a loop. Feedback belongs inside a Delay node.");

  // a trigger input merges every wire; any other input takes one (a second audio wire is mixed in by the controller)
  out_result = (targetType == plAudioGraphPinType::Trigger) ? CanConnectResult::ConnectNtoN : CanConnectResult::ConnectNto1;
  return plStatus(PL_SUCCESS);
}

void plAudioGraphNodeManager::GetCreateableTypes(plHybridArray<const plRTTI*, 32>& ref_types) const
{
  ref_types.Clear();
  for (plUInt32 i = 0; i < s_IndexToType.GetCount(); ++i)
  {
    if (s_IndexToType[i] != nullptr)
      ref_types.PushBack(s_IndexToType[i]);
  }
}

void plAudioGraphNodeManager::GetNodeCreationTemplates(plDynamicArray<plVisualGraphNodeDesc>& out_templates) const
{
  for (plUInt32 i = 0; i < s_IndexToType.GetCount(); ++i)
  {
    if (s_IndexToType[i] == nullptr)
      continue;

    const plAudioGraphNodeType& node = plAudioGraphNodeRegistry::Get(i);
    plVisualGraphNodeDesc& nodeTemplate = out_templates.ExpandAndGetRef();
    nodeTemplate.m_pType = s_IndexToType[i];
    nodeTemplate.m_sTypeName = node.m_szName;
    nodeTemplate.m_sCategory.Assign(node.m_szCategory);
  }
}

plUInt8 plAudioGraphNodeManager::ScorePinMatch(const plVisualGraphPin& fromPin, const plVisualGraphPin& candidate) const
{
  if (fromPin.GetType() == candidate.GetType())
    return plVisualGraphTemplateMatch::None;

  const bool bFromOutput = fromPin.GetType() == plVisualGraphPin::Type::Output;
  const plAudioGraphPinType sourceType = GetPinDataType(bFromOutput ? fromPin : candidate);
  const plAudioGraphPinType targetType = GetPinDataType(bFromOutput ? candidate : fromPin);

  if (sourceType == targetType)
    return plVisualGraphTemplateMatch::Exact;
  if (CanFeed(sourceType, targetType))
    return plVisualGraphTemplateMatch::Converts;
  return plVisualGraphTemplateMatch::None;
}

plString plAudioGraphNodeManager::GetPinTypeName(const plVisualGraphPin& pin) const
{
  return plAudioGraphNodeTypes::GetPinTypeName(GetPinDataType(pin));
}

void plAudioGraphNodeManager::RecreateInputPins(const plDocumentObject* pObject)
{
  if (pObject != nullptr && pObject->GetTypeAccessor().GetType() == plGetStaticRTTI<plAudioGraphInputsNode>())
    TryRecreatePins(pObject);
}

void plAudioGraphNodeManager::ObjectPropertyEventHandler(const plDocumentObjectPropertyEvent& e)
{
  // an input of the Graph Inputs node was renamed or changed its type: the node's pins follow
  if (e.m_pObject != nullptr && e.m_pObject->GetTypeAccessor().GetType() == plGetStaticRTTI<plAudioGraphInputProperty>() && (e.m_sProperty == "Name" || e.m_sProperty == "Type"))
    RecreateInputPins(e.m_pObject->GetParent());

  // a Subgraph picked another graph: its input pins are that graph's
  if (e.m_pObject != nullptr && e.m_sProperty == plAudioGraphNodeRegistry::SubgraphPin && IsSubgraphNode(e.m_pObject))
    TryRecreatePins(e.m_pObject);
}

void plAudioGraphNodeManager::ObjectStructureEventHandler(const plDocumentObjectStructureEvent& e)
{
  if (e.m_pObject == nullptr || e.m_pObject->GetTypeAccessor().GetType() != plGetStaticRTTI<plAudioGraphInputProperty>())
    return;

  switch (e.m_EventType)
  {
    case plDocumentObjectStructureEvent::Type::AfterObjectAdded:
    case plDocumentObjectStructureEvent::Type::AfterObjectMoved:
      RecreateInputPins(e.m_pNewParent);
      RecreateInputPins(e.m_pPreviousParent);
      break;
    case plDocumentObjectStructureEvent::Type::AfterObjectRemoved:
      RecreateInputPins(e.m_pPreviousParent);
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------------------------------------
// meta info
// ---------------------------------------------------------------------------------------------

bool plAudioGraphAssetMetaInfo::Find(plStringView sAssetGuid, plAudioGraphAssetMetaInfo& out_info, plString* out_pDisplayName)
{
  if (sAssetGuid.IsEmpty())
    return false;

  const auto pSubAsset = plAssetCurator::GetSingleton()->FindSubAsset(sAssetGuid);
  if (!pSubAsset.isValid() || pSubAsset->m_pAssetInfo == nullptr || pSubAsset->m_pAssetInfo->m_Info == nullptr)
    return false;

  const plAudioGraphAssetMetaInfo* pMeta = pSubAsset->m_pAssetInfo->m_Info->GetMetaInfo<plAudioGraphAssetMetaInfo>();
  if (pMeta == nullptr)
    return false;

  if (out_pDisplayName != nullptr)
    *out_pDisplayName = pSubAsset->GetName();

  out_info.m_InputNames = pMeta->m_InputNames;
  out_info.m_InputTypes = pMeta->m_InputTypes;
  out_info.m_InputDefaults = pMeta->m_InputDefaults;
  out_info.m_bStereo = pMeta->m_bStereo;
  out_info.m_bOneShot = pMeta->m_bOneShot;
  return true;
}

// ---------------------------------------------------------------------------------------------
// document
// ---------------------------------------------------------------------------------------------

plAudioGraphAssetDocument::plAudioGraphAssetDocument(plStringView sDocumentPath)
  : plAssetDocument(sDocumentPath, PL_DEFAULT_NEW(plAudioGraphNodeManager), plAssetDocEngineConnection::Simple)
{
}

plAudioGraphAssetDocument::~plAudioGraphAssetDocument() = default;

const plDocumentObject* plAudioGraphAssetDocument::FindInputsNode() const
{
  for (const plDocumentObject* pObject : GetObjectManager()->GetRootObject()->GetChildren())
  {
    if (pObject->GetTypeAccessor().GetType() == plGetStaticRTTI<plAudioGraphInputsNode>())
      return pObject;
  }
  return nullptr;
}

const plDocumentObject* plAudioGraphAssetDocument::FindOutputsNode() const
{
  for (const plDocumentObject* pObject : GetObjectManager()->GetRootObject()->GetChildren())
  {
    if (pObject->GetTypeAccessor().GetType() == plGetStaticRTTI<plAudioGraphOutputsNode>())
      return pObject;
  }
  return nullptr;
}

plStatus plAudioGraphAssetDocument::BuildGraph(plAudioGraphBuildDesc& out_graph) const
{
  out_graph = plAudioGraphBuildDesc();
  const plAudioGraphNodeManager* pManager = static_cast<const plAudioGraphNodeManager*>(GetObjectManager());

  plHashTable<const plDocumentObject*, plUInt32> nodeIndex;
  plStringBuilder sGuid;

  for (const plDocumentObject* pObject : pManager->GetRootObject()->GetChildren())
  {
    if (!pManager->IsNode(pObject))
      continue;

    const plUInt32 uiType = plAudioGraphNodeTypes::GetRegistryIndex(pObject->GetTypeAccessor().GetType());
    if (uiType == plInvalidIndex)
      continue;

    const plAudioGraphNodeType& node = plAudioGraphNodeRegistry::Get(uiType);
    const plUInt32 uiNode = out_graph.AddNode(node.m_szName, plConversionUtils::ToString(pObject->GetGuid(), sGuid));
    nodeIndex[pObject] = uiNode;

    const auto& accessor = pObject->GetTypeAccessor();

    if (node.m_uiFlags & plAudioGraphNodeFlags::Inputs)
    {
      pManager->GetGraphInputs(pObject, out_graph.m_Inputs);
      continue;
    }

    if (node.m_uiFlags & plAudioGraphNodeFlags::Outputs)
    {
      out_graph.m_bStereo = accessor.GetValue("Stereo").ConvertTo<bool>();
      out_graph.m_bOneShot = accessor.GetValue("OneShot").ConvertTo<bool>();
      continue;
    }

    for (const plAudioGraphPinDef& pin : node.m_Inputs)
    {
      if (!IsPinProperty(pin))
        continue;

      const plVariant value = accessor.GetValue(pin.m_szName);
      if (pin.m_Type == plAudioGraphPinType::Clip || pin.m_Type == plAudioGraphPinType::String)
        out_graph.m_Nodes[uiNode].SetConstant(pin.m_szName, value.ConvertTo<plString>());
      else if (value.IsValid())
        out_graph.m_Nodes[uiNode].SetConstant(pin.m_szName, value.ConvertTo<double>());
    }
  }

  // the wires, from every output pin
  for (auto it = nodeIndex.GetIterator(); it.IsValid(); ++it)
  {
    for (const auto& pPin : pManager->GetOutputPins(it.Key()))
    {
      for (const plVisualGraphConnection* pConnection : pManager->GetConnections(*pPin))
      {
        plUInt32 uiTarget = 0;
        if (!nodeIndex.TryGetValue(pConnection->GetTargetPin().GetParent(), uiTarget))
          continue;

        out_graph.Link(it.Value(), pPin->GetName(), uiTarget, pConnection->GetTargetPin().GetName());
      }
    }
  }

  return plStatus(PL_SUCCESS);
}

namespace
{
  /// A node property value of a saved graph as the compiler takes it: enum values (saved as "Enum::Name") become their
  /// index, text stays text, everything else a number.
  plVariant SavedPinValue(const plAudioGraphPinDef& pin, const plVariant& value)
  {
    if (pin.m_Type == plAudioGraphPinType::Clip || pin.m_Type == plAudioGraphPinType::String)
      return value.ConvertTo<plString>();

    if (pin.m_szEnum != nullptr && value.IsA<plString>())
    {
      plStringView sName = value.Get<plString>();
      if (const char* szSeparator = sName.FindLastSubString("::"))
        sName = plStringView(szSeparator + 2, sName.GetEndPointer());

      plHybridArray<plStringView, 8> names;
      plStringView(pin.m_szEnum).Split(false, names, "|");
      plStringBuilder sIdent;
      for (plUInt32 i = 0; i < names.GetCount(); ++i)
      {
        sIdent.Clear();
        AppendIdentifier(sIdent, names[i]);
        if (sIdent == sName)
          return static_cast<double>(i);
      }
      return plVariant();
    }

    return value.CanConvertTo<double>() ? plVariant(value.ConvertTo<double>()) : plVariant();
  }

  /// The graph of a saved Audio Graph file, as BuildGraph() makes it from an open document. Reads the file only: opening
  /// a document here would run inside whatever document event asked for a compile (the window opening a graph).
  plResult ReadSavedGraph(plStringView sPath, plAudioGraphBuildDesc& out_graph)
  {
    out_graph = plAudioGraphBuildDesc();

    plUniquePtr<plAbstractObjectGraph> pHeader, pObjects, pTypes;
    if (plDocument::ReadDocument(sPath, pHeader, pObjects, pTypes).Failed())
      return PL_FAILURE;

    const plAbstractObjectNode* pRoot = pObjects->GetNodeByName("ObjectTree");
    const plAbstractObjectNode::Property* pChildren = pRoot != nullptr ? pRoot->FindProperty("Children") : nullptr;
    if (pChildren == nullptr || !pChildren->m_Value.IsA<plVariantArray>())
      return PL_FAILURE;

    auto ValueOf = [](const plAbstractObjectNode* pNode, plStringView sName) -> plVariant
    {
      const plAbstractObjectNode::Property* pProp = pNode->FindProperty(sName);
      return pProp != nullptr ? pProp->m_Value : plVariant();
    };

    plHashTable<plUuid, plUInt32> nodeIndex;
    plHybridArray<const plAbstractObjectNode*, 32> connections;
    plStringBuilder sGuid;

    for (const plVariant& child : pChildren->m_Value.Get<plVariantArray>())
    {
      const plAbstractObjectNode* pNode = child.IsA<plUuid>() ? pObjects->GetNode(child.Get<plUuid>()) : nullptr;
      if (pNode == nullptr)
        continue;

      const plRTTI* pType = plRTTI::FindTypeByName(pNode->GetType());
      const plUInt32 uiType = plAudioGraphNodeTypes::GetRegistryIndex(pType);
      if (uiType == plInvalidIndex)
      {
        if (pType != nullptr && pType->IsDerivedFrom<plDocumentObject_ConnectionBase>())
          connections.PushBack(pNode);
        continue;
      }

      const plAudioGraphNodeType& node = plAudioGraphNodeRegistry::Get(uiType);
      const plUInt32 uiNode = out_graph.AddNode(node.m_szName, plConversionUtils::ToString(pNode->GetGuid(), sGuid));
      nodeIndex[pNode->GetGuid()] = uiNode;

      if (node.m_uiFlags & plAudioGraphNodeFlags::Inputs)
      {
        const plVariant inputs = ValueOf(pNode, "Inputs");
        if (!inputs.IsA<plVariantArray>())
          continue;

        for (const plVariant& inputId : inputs.Get<plVariantArray>())
        {
          const plAbstractObjectNode* pInput = inputId.IsA<plUuid>() ? pObjects->GetNode(inputId.Get<plUuid>()) : nullptr;
          if (pInput == nullptr)
            continue;

          plAudioGraphInputDesc& input = out_graph.m_Inputs.ExpandAndGetRef();
          input.m_sName = ValueOf(pInput, "Name").ConvertTo<plString>();
          const plVariant kind = ValueOf(pInput, "Type");
          plInt64 iKind = plAudioGraphInputKind::Float;
          if (kind.IsA<plString>())
            plReflectionUtils::StringToEnumeration(plGetStaticRTTI<plAudioGraphInputKind>(), kind.Get<plString>().GetData(), iKind);
          else if (kind.CanConvertTo<plInt64>())
            iKind = kind.ConvertTo<plInt64>();
          input.m_Type = InputKindToPinType(iKind);
          input.m_fDefault = ValueOf(pInput, "Default").ConvertTo<float>();
          input.m_fMin = ValueOf(pInput, "Min").ConvertTo<float>();
          input.m_fMax = ValueOf(pInput, "Max").ConvertTo<float>();
        }
        continue;
      }

      if (node.m_uiFlags & plAudioGraphNodeFlags::Outputs)
      {
        out_graph.m_bStereo = ValueOf(pNode, "Stereo").ConvertTo<bool>();
        out_graph.m_bOneShot = ValueOf(pNode, "OneShot").ConvertTo<bool>();
        continue;
      }

      for (const plAudioGraphPinDef& pin : node.m_Inputs)
      {
        if (!IsPinProperty(pin))
          continue;

        const plVariant value = SavedPinValue(pin, ValueOf(pNode, pin.m_szName));
        if (value.IsValid())
          out_graph.m_Nodes[uiNode].SetConstant(pin.m_szName, value);
      }
    }

    for (const plAbstractObjectNode* pConnection : connections)
    {
      const plVariant source = ValueOf(pConnection, "Source");
      const plVariant target = ValueOf(pConnection, "Target");
      plUInt32 uiSource = 0, uiTarget = 0;
      if (!source.IsA<plUuid>() || !target.IsA<plUuid>() || !nodeIndex.TryGetValue(source.Get<plUuid>(), uiSource) || !nodeIndex.TryGetValue(target.Get<plUuid>(), uiTarget))
        continue;

      out_graph.Link(uiSource, ValueOf(pConnection, "SourcePin").ConvertTo<plString>(), uiTarget, ValueOf(pConnection, "TargetPin").ConvertTo<plString>());
    }

    return PL_SUCCESS;
  }

  /// The graph a Subgraph node plays: from its document if it is open (with its unsaved edits), else from its file.
  plResult ResolveSubgraph(plStringView sGraph, plAudioGraphBuildDesc& out_graph)
  {
    const auto pSubAsset = plAssetCurator::GetSingleton()->FindSubAsset(sGraph);
    if (!pSubAsset.isValid() || pSubAsset->m_pAssetInfo == nullptr || pSubAsset->m_pAssetInfo->m_Info == nullptr ||
        pSubAsset->m_pAssetInfo->m_Info->m_sAssetsDocumentTypeName != "Audio Graph")
      return PL_FAILURE;

    if (const plAudioGraphAssetDocument* pOpen = plDynamicCast<const plAudioGraphAssetDocument*>(plDocumentManager::GetDocumentByGuid(pSubAsset->m_Data.m_Guid)))
      return pOpen->BuildGraph(out_graph).m_Result;

    return ReadSavedGraph(pSubAsset->m_pAssetInfo->m_Path.GetAbsolutePath(), out_graph);
  }
} // namespace

plResult plAudioGraphAssetDocument::Compile(plAudioGraphDesc& out_desc, plDynamicArray<plAudioGraphIssue>& out_issues) const
{
  plAudioGraphBuildDesc graph;
  if (BuildGraph(graph).Failed())
    return PL_FAILURE;

  // Subgraph nodes name their graph by asset GUID: this graph's own GUID catches one that plays itself
  plStringBuilder sGuid;
  return plAudioGraphCompiler::Compile(graph, out_desc, out_issues, plAudioGraphResolver(&ResolveSubgraph), plConversionUtils::ToString(GetGuid(), sGuid));
}

void plAudioGraphAssetDocument::FindUsingEvents(plDynamicArray<plString>& out_names, plDynamicArray<plUuid>& out_guids) const
{
  out_names.Clear();
  out_guids.Clear();

  plSet<plUuid> uses;
  plAssetCurator::GetSingleton()->FindAllUses(GetGuid(), uses, false);

  for (const plUuid& guid : uses)
  {
    const auto pAsset = plAssetCurator::GetSingleton()->GetSubAsset(guid);
    if (!pAsset.isValid() || pAsset->m_pAssetInfo == nullptr || pAsset->m_pAssetInfo->m_Info == nullptr)
      continue;

    if (pAsset->m_pAssetInfo->m_Info->m_sAssetsDocumentTypeName != "Audio Event")
      continue;

    out_names.PushBack(pAsset->GetName());
    out_guids.PushBack(guid);
  }
}

void plAudioGraphAssetDocument::HandleEngineMessage(const plEditorEngineDocumentMsg* pMsg)
{
  if (const auto* pStatus = plDynamicCast<const plAudioAuditionStatusMsgToEditor*>(pMsg))
  {
    m_AuditionStatus = *pStatus;
    m_AuditionEvents.Broadcast(m_AuditionStatus);
    return;
  }

  plAssetDocument::HandleEngineMessage(pMsg);
}

void plAudioGraphAssetDocument::UpdateAssetDocumentInfo(plAssetDocumentInfo* pInfo) const
{
  SUPER::UpdateAssetDocumentInfo(pInfo);

  plAudioGraphAssetMetaInfo* pMeta = PL_DEFAULT_NEW(plAudioGraphAssetMetaInfo);

  plDynamicArray<plAudioGraphInputDesc> inputs;
  static_cast<const plAudioGraphNodeManager*>(GetObjectManager())->GetGraphInputs(FindInputsNode(), inputs);
  for (const plAudioGraphInputDesc& input : inputs)
  {
    pMeta->m_InputNames.PushBack(input.m_sName);
    pMeta->m_InputTypes.PushBack(plAudioGraphNodeTypes::GetPinTypeName(input.m_Type));
    pMeta->m_InputDefaults.PushBack(input.m_fDefault);
  }

  if (const plDocumentObject* pOutputs = FindOutputsNode())
  {
    pMeta->m_bStereo = pOutputs->GetTypeAccessor().GetValue("Stereo").ConvertTo<bool>();
    pMeta->m_bOneShot = pOutputs->GetTypeAccessor().GetValue("OneShot").ConvertTo<bool>();
  }

  pInfo->m_MetaInfo.PushBack(pMeta);
}

plTransformStatus plAudioGraphAssetDocument::InternalTransformAsset(plStreamWriter& stream, plStringView sOutputTag, const plPlatformProfile* pAssetProfile, const plAssetFileHeader& AssetHeader, plBitflags<plTransformFlags> transformFlags)
{
  plAudioGraphDesc desc;
  plDynamicArray<plAudioGraphIssue> issues;
  if (Compile(desc, issues).Failed())
  {
    for (const plAudioGraphIssue& issue : issues)
    {
      if (issue.m_bError)
        return plTransformStatus(plFmt("Audio Graph: {}", issue.m_sMessage));
    }
    return plTransformStatus("The Audio Graph could not be compiled.");
  }

  return plStatus(desc.Save(stream));
}

void plAudioGraphAssetDocument::InternalGetMetaDataHash(const plDocumentObject* pObject, plUInt64& inout_uiHash) const
{
  // the wires change the compiled graph: they are part of the hash that decides a new transform
  static_cast<const plVisualGraphObjectManager*>(GetObjectManager())->GetMetaDataHash(pObject, inout_uiHash);
}

void plAudioGraphAssetDocument::AttachMetaDataBeforeSaving(plAbstractObjectGraph& ref_graph) const
{
  SUPER::AttachMetaDataBeforeSaving(ref_graph);
  static_cast<const plVisualGraphObjectManager*>(GetObjectManager())->AttachMetaDataBeforeSaving(ref_graph);
}

void plAudioGraphAssetDocument::RestoreMetaDataAfterLoading(const plAbstractObjectGraph& ref_graph, bool bUndoable)
{
  SUPER::RestoreMetaDataAfterLoading(ref_graph, bUndoable);
  static_cast<plVisualGraphObjectManager*>(GetObjectManager())->RestoreMetaDataAfterLoading(ref_graph, bUndoable);
}

void plAudioGraphAssetDocument::GetSupportedMimeTypesForPasting(plHybridArray<plString, 4>& out_MimeTypes) const
{
  out_MimeTypes.PushBack(s_szMimeType);
}

bool plAudioGraphAssetDocument::CopySelectedObjects(plAbstractObjectGraph& out_objectGraph, plStringBuilder& out_MimeType) const
{
  out_MimeType = s_szMimeType;
  return static_cast<const plVisualGraphObjectManager*>(GetObjectManager())->CopySelectedObjects(out_objectGraph);
}

bool plAudioGraphAssetDocument::Paste(const plArrayPtr<PasteInfo>& info, const plAbstractObjectGraph& objectGraph, bool bAllowPickedPosition, plStringView sMimeType)
{
  return static_cast<plVisualGraphObjectManager*>(GetObjectManager())->PasteObjects(info, objectGraph, plEditorUiGraphView::GetLastPointerGraphPos(), bAllowPickedPosition);
}

void plAudioGraphAssetDocument::InitializeAfterLoading(bool bFirstTimeCreation)
{
  SUPER::InitializeAfterLoading(bFirstTimeCreation);

  if (!bFirstTimeCreation)
    return;

  // A new graph plays one clip: Graph Inputs -> Clip Player -> Graph Outputs, ending when the clip ends. Pick the clip
  // on the Clip Player, or replace the middle with anything else.
  const plRTTI* types[] = {plGetStaticRTTI<plAudioGraphInputsNode>(), plAudioGraphNodeTypes::GetType("Clip Player"), plGetStaticRTTI<plAudioGraphOutputsNode>()};
  const plVec2 positions[] = {plVec2(0, 0), plVec2(260, 0), plVec2(560, 0)};

  plCommandHistory* pHistory = GetCommandHistory();
  pHistory->StartTransaction("Create Audio Graph");

  plHybridArray<plUuid, 3> nodes;
  for (plUInt32 i = 0; i < PL_ARRAY_SIZE(types); ++i)
  {
    if (types[i] == nullptr)
      continue;

    plAddObjectCommand add;
    add.m_pType = types[i];
    add.m_sParentProperty = "Children";
    add.m_Index = -1;
    add.m_NewObjectGuid = plUuid::MakeUuid();
    if (pHistory->AddCommand(add).Failed())
      break;

    plMoveNodeCommand move;
    move.m_Object = add.m_NewObjectGuid;
    move.m_NewPos = positions[i];
    pHistory->AddCommand(move).IgnoreResult();
    nodes.PushBack(add.m_NewObjectGuid);
  }

  if (nodes.GetCount() == 3)
  {
    const plAudioGraphNodeManager* pManager = static_cast<const plAudioGraphNodeManager*>(GetObjectManager());
    auto Connect = [&](plUInt32 uiFrom, plStringView sOut, plUInt32 uiTo, plStringView sIn)
    {
      const plVisualGraphPin* pOut = pManager->GetOutputPinByName(pManager->GetObject(nodes[uiFrom]), sOut);
      const plVisualGraphPin* pIn = pManager->GetInputPinByName(pManager->GetObject(nodes[uiTo]), sIn);
      if (pOut != nullptr && pIn != nullptr)
        plNodeCommands::AddAndConnectCommand(pHistory, pManager->GetConnectionType(), *pOut, *pIn).IgnoreResult();
    };

    Connect(0, plAudioGraphNodeRegistry::OnPlay, 1, "Play");
    Connect(1, "Audio", 2, "Out");
    Connect(1, "On Finished", 2, "On Finished");
  }

  pHistory->FinishTransaction();
  GetCommandHistory()->ClearUndoHistory();
}

// ---------------------------------------------------------------------------------------------

void plConfigureAudioGraphAsset()
{
  const char* szMenuBar = "AudioGraphAssetMenuBar";
  plActionMapManager::RegisterActionMap(szMenuBar).IgnoreResult();
  plStandardMenus::MapActions(szMenuBar, plStandardMenuTypes::Default | plStandardMenuTypes::Edit);
  plProjectActions::MapActions(szMenuBar);
  plDocumentActions::MapMenuActions(szMenuBar);
  plAssetActions::MapMenuActions(szMenuBar);
  plCommandHistoryActions::MapActions(szMenuBar);
  plEditActions::MapActions(szMenuBar, false, false);

  const char* szToolBar = "AudioGraphAssetToolBar";
  plActionMapManager::RegisterActionMap(szToolBar).IgnoreResult();
  plDocumentActions::MapToolbarActions(szToolBar);
  plCommandHistoryActions::MapActions(szToolBar, "");
  plAssetActions::MapToolBarActions(szToolBar, true);
}
