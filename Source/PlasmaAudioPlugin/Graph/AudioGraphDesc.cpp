#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/Containers/HashTable.h>
#include <Foundation/IO/Stream.h>
#include <PlasmaAudioPlugin/Graph/AudioGraphDesc.h>

static constexpr plTypeVersion kAudioGraphDescVersion = 1;

// ---------------------------------------------------------------------------------------------
// node types
// ---------------------------------------------------------------------------------------------

plUInt32 plAudioGraphNodeType::FindInput(plStringView sName) const
{
  for (plUInt32 i = 0; i < m_Inputs.GetCount(); ++i)
  {
    if (sName == m_Inputs[i].m_szName)
      return i;
  }
  return plInvalidIndex;
}

plUInt32 plAudioGraphNodeType::FindOutput(plStringView sName) const
{
  for (plUInt32 i = 0; i < m_Outputs.GetCount(); ++i)
  {
    if (sName == m_Outputs[i].m_szName)
      return i;
  }
  return plInvalidIndex;
}

plUInt32 plAudioGraphNodeRegistry::Find(plStringView sName)
{
  for (plUInt32 i = 0; i < GetCount(); ++i)
  {
    if (sName == Get(i).m_szName)
      return i;
  }
  return plInvalidIndex;
}

// ---------------------------------------------------------------------------------------------
// build desc
// ---------------------------------------------------------------------------------------------

void plAudioGraphBuildNode::SetConstant(plStringView sPin, const plVariant& value)
{
  for (plUInt32 i = 0; i < m_ConstantNames.GetCount(); ++i)
  {
    if (m_ConstantNames[i] == sPin)
    {
      m_ConstantValues[i] = value;
      return;
    }
  }

  m_ConstantNames.PushBack(sPin);
  m_ConstantValues.PushBack(value);
}

plUInt32 plAudioGraphBuildDesc::AddNode(plStringView sType, plStringView sId)
{
  plAudioGraphBuildNode& node = m_Nodes.ExpandAndGetRef();
  node.m_sType = sType;
  node.m_sId = sId;
  if (node.m_sId.IsEmpty())
  {
    plStringBuilder sTmp;
    sTmp.SetFormat("node{}", m_Nodes.GetCount() - 1);
    node.m_sId = sTmp;
  }
  return m_Nodes.GetCount() - 1;
}

void plAudioGraphBuildDesc::Link(plUInt32 uiSource, plStringView sSourcePin, plUInt32 uiTarget, plStringView sTargetPin)
{
  plAudioGraphBuildLink& link = m_Links.ExpandAndGetRef();
  link.m_uiSourceNode = uiSource;
  link.m_sSourcePin = sSourcePin;
  link.m_uiTargetNode = uiTarget;
  link.m_sTargetPin = sTargetPin;
}

// ---------------------------------------------------------------------------------------------
// compiled desc
// ---------------------------------------------------------------------------------------------

namespace
{
  template <typename T>
  void WriteArray16(plStreamWriter& s, const T& arr)
  {
    s << static_cast<plUInt32>(arr.GetCount());
    for (const auto& v : arr)
      s << v;
  }

  template <typename T>
  void ReadArray16(plStreamReader& s, T& arr)
  {
    plUInt32 uiCount = 0;
    s >> uiCount;
    arr.SetCount(uiCount);
    for (auto& v : arr)
      s >> v;
  }

  void WriteInput(plStreamWriter& s, const plAudioGraphInputDesc& input)
  {
    s << input.m_sName;
    s << static_cast<plUInt8>(input.m_Type);
    s << input.m_fDefault;
    s << input.m_fMin;
    s << input.m_fMax;
    s << input.m_uiSlot;
  }

  void ReadInput(plStreamReader& s, plAudioGraphInputDesc& input)
  {
    plUInt8 uiType = 0;
    s >> input.m_sName;
    s >> uiType;
    input.m_Type = static_cast<plAudioGraphPinType>(uiType);
    s >> input.m_fDefault;
    s >> input.m_fMin;
    s >> input.m_fMax;
    s >> input.m_uiSlot;
  }
} // namespace

plResult plAudioGraphDesc::Save(plStreamWriter& inout_stream) const
{
  inout_stream.WriteVersion(kAudioGraphDescVersion);

  inout_stream << static_cast<plUInt32>(m_Inputs.GetCount());
  for (const auto& input : m_Inputs)
    WriteInput(inout_stream, input);

  inout_stream << m_bStereo;
  inout_stream << m_bOneShot;
  inout_stream << m_uiAudioSlots;
  inout_stream << m_uiTriggerSlots;
  inout_stream << m_uiScalarSlots;
  inout_stream << m_uiProbeCount;
  inout_stream << m_uiOnPlaySlot;
  inout_stream << m_uiOnStopSlot;
  inout_stream << m_uiOutLeftSlot;
  inout_stream << m_uiOutRightSlot;
  inout_stream << m_uiFinishedSlot;
  inout_stream << m_bFinishedWired;

  WriteArray16(inout_stream, m_Clips);
  WriteArray16(inout_stream, m_EventNames);

  inout_stream << static_cast<plUInt32>(m_Ops.GetCount());
  for (const auto& op : m_Ops)
  {
    inout_stream << op.m_sType;
    inout_stream << op.m_sNodeId;
    WriteArray16(inout_stream, op.m_Inputs);
    WriteArray16(inout_stream, op.m_Outputs);
    WriteArray16(inout_stream, op.m_Constants);
    WriteArray16(inout_stream, op.m_Clips);
    inout_stream << op.m_uiProbeOffset;
  }

  inout_stream << m_fCost;
  inout_stream << m_uiPeakAudioBuffers;
  return PL_SUCCESS;
}

plResult plAudioGraphDesc::Load(plStreamReader& inout_stream)
{
  const plTypeVersion uiVersion = inout_stream.ReadVersion(kAudioGraphDescVersion);
  PL_IGNORE_UNUSED(uiVersion);

  plUInt32 uiCount = 0;
  inout_stream >> uiCount;
  m_Inputs.SetCount(uiCount);
  for (auto& input : m_Inputs)
    ReadInput(inout_stream, input);

  inout_stream >> m_bStereo;
  inout_stream >> m_bOneShot;
  inout_stream >> m_uiAudioSlots;
  inout_stream >> m_uiTriggerSlots;
  inout_stream >> m_uiScalarSlots;
  inout_stream >> m_uiProbeCount;
  inout_stream >> m_uiOnPlaySlot;
  inout_stream >> m_uiOnStopSlot;
  inout_stream >> m_uiOutLeftSlot;
  inout_stream >> m_uiOutRightSlot;
  inout_stream >> m_uiFinishedSlot;
  inout_stream >> m_bFinishedWired;

  ReadArray16(inout_stream, m_Clips);
  ReadArray16(inout_stream, m_EventNames);

  inout_stream >> uiCount;
  m_Ops.SetCount(uiCount);
  for (auto& op : m_Ops)
  {
    inout_stream >> op.m_sType;
    inout_stream >> op.m_sNodeId;
    ReadArray16(inout_stream, op.m_Inputs);
    ReadArray16(inout_stream, op.m_Outputs);
    ReadArray16(inout_stream, op.m_Constants);
    ReadArray16(inout_stream, op.m_Clips);
    inout_stream >> op.m_uiProbeOffset;
  }

  inout_stream >> m_fCost;
  inout_stream >> m_uiPeakAudioBuffers;

  return ResolveTypes();
}

plResult plAudioGraphDesc::ResolveTypes()
{
  for (auto& op : m_Ops)
  {
    op.m_uiType = plAudioGraphNodeRegistry::Find(op.m_sType);
    if (op.m_uiType == plInvalidIndex)
    {
      plLog::Error("Audio Graph: unknown node type '{}'", op.m_sType);
      return PL_FAILURE;
    }

    const plAudioGraphNodeType& type = plAudioGraphNodeRegistry::Get(op.m_uiType);
    if (op.m_Inputs.GetCount() != type.m_Inputs.GetCount() || op.m_Outputs.GetCount() != type.m_Outputs.GetCount() || op.m_Constants.GetCount() != type.m_Inputs.GetCount())
    {
      plLog::Error("Audio Graph: node '{}' was compiled with different pins; transform the graph again", op.m_sType);
      return PL_FAILURE;
    }
  }

  return PL_SUCCESS;
}

plUInt32 plAudioGraphDesc::FindInput(plStringView sName) const
{
  for (plUInt32 i = 0; i < m_Inputs.GetCount(); ++i)
  {
    if (m_Inputs[i].m_sName == sName)
      return i;
  }
  return plInvalidIndex;
}

// ---------------------------------------------------------------------------------------------
// compiler
// ---------------------------------------------------------------------------------------------

namespace
{
  bool IsScalar(plAudioGraphPinType type)
  {
    return type == plAudioGraphPinType::Float || type == plAudioGraphPinType::Int || type == plAudioGraphPinType::Bool || type == plAudioGraphPinType::Clip;
  }

  bool CanConnect(plAudioGraphPinType source, plAudioGraphPinType target)
  {
    if (source == target)
      return source != plAudioGraphPinType::String;

    // the only conversions without a node: whole numbers and switches feed numbers
    if (target == plAudioGraphPinType::Float && (source == plAudioGraphPinType::Int || source == plAudioGraphPinType::Bool))
      return true;
    if (target == plAudioGraphPinType::Int && source == plAudioGraphPinType::Bool)
      return true;

    return false;
  }

  const char* TypeName(plAudioGraphPinType type)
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
      case plAudioGraphPinType::String:
        return "Text";
    }
    return "?";
  }

  /// The pins of a node in the graph being compiled (the Graph Inputs node has the interface as outputs).
  struct NodePins
  {
    plHybridArray<plString, 8> m_OutNames;
    plHybridArray<plAudioGraphPinType, 8> m_OutTypes;
  };

  struct Compiler
  {
    const plAudioGraphBuildDesc& m_Graph;
    plAudioGraphDesc& m_Out;
    plDynamicArray<plAudioGraphIssue>& m_Issues;

    plDynamicArray<plUInt32> m_Types; // registry index per node
    plDynamicArray<NodePins> m_Pins;
    plUInt32 m_uiOutputsNode = plInvalidIndex;
    plUInt32 m_uiInputsNode = plInvalidIndex;

    struct Source
    {
      plUInt32 m_uiNode = 0;
      plUInt32 m_uiPin = 0;
    };

    /// per node, per input pin: the outputs feeding it
    plDynamicArray<plDynamicArray<plHybridArray<Source, 1>>> m_Incoming;
    /// per node, per output pin: how many inputs read it
    plDynamicArray<plHybridArray<plUInt32, 4>> m_Readers;
    /// per node, per output pin: the slot it writes
    plDynamicArray<plHybridArray<plUInt16, 4>> m_OutSlots;

    void Issue(bool bError, plUInt32 uiNode, const plFormatString& message)
    {
      plAudioGraphIssue& issue = m_Issues.ExpandAndGetRef();
      issue.m_bError = bError;
      if (uiNode != plInvalidIndex)
        issue.m_sNodeId = m_Graph.m_Nodes[uiNode].m_sId;
      plStringBuilder sTmp;
      issue.m_sMessage = message.GetText(sTmp);
    }

    bool HasErrors() const
    {
      for (const auto& issue : m_Issues)
      {
        if (issue.m_bError)
          return true;
      }
      return false;
    }

    const plAudioGraphNodeType& Type(plUInt32 uiNode) const { return plAudioGraphNodeRegistry::Get(m_Types[uiNode]); }

    plUInt32 FindOutput(plUInt32 uiNode, plStringView sName) const
    {
      for (plUInt32 i = 0; i < m_Pins[uiNode].m_OutNames.GetCount(); ++i)
      {
        if (m_Pins[uiNode].m_OutNames[i] == sName)
          return i;
      }
      return plInvalidIndex;
    }

    const plVariant* FindConstant(plUInt32 uiNode, plStringView sPin) const
    {
      const plAudioGraphBuildNode& node = m_Graph.m_Nodes[uiNode];
      for (plUInt32 i = 0; i < node.m_ConstantNames.GetCount(); ++i)
      {
        if (node.m_ConstantNames[i] == sPin)
          return &node.m_ConstantValues[i];
      }
      return nullptr;
    }

    plUInt16 ClipIndex(plStringView sClip)
    {
      if (sClip.IsEmpty())
        return plAudioGraphNoSlot;

      for (plUInt32 i = 0; i < m_Out.m_Clips.GetCount(); ++i)
      {
        if (m_Out.m_Clips[i] == sClip)
          return static_cast<plUInt16>(i);
      }
      m_Out.m_Clips.PushBack(sClip);
      return static_cast<plUInt16>(m_Out.m_Clips.GetCount() - 1);
    }

    plUInt16 EventNameIndex(plStringView sName)
    {
      for (plUInt32 i = 0; i < m_Out.m_EventNames.GetCount(); ++i)
      {
        if (m_Out.m_EventNames[i] == sName)
          return static_cast<plUInt16>(i);
      }
      m_Out.m_EventNames.PushBack(sName);
      return static_cast<plUInt16>(m_Out.m_EventNames.GetCount() - 1);
    }

    /// The clip table entries a Clip input can receive: its constant, or the clips the node feeding it can choose from.
    void CollectClips(plUInt32 uiNode, plUInt32 uiPin, plHybridArray<plUInt16, 4>& inout_clips, plUInt32 uiDepth)
    {
      if (uiDepth > 32)
        return;

      if (m_Incoming[uiNode][uiPin].IsEmpty())
      {
        const plAudioGraphPinDef& pin = Type(uiNode).m_Inputs[uiPin];
        const plVariant* pValue = FindConstant(uiNode, pin.m_szName);
        if (pValue != nullptr && pValue->IsA<plString>())
        {
          const plUInt16 uiClip = ClipIndex(pValue->Get<plString>());
          if (uiClip != plAudioGraphNoSlot && !inout_clips.Contains(uiClip))
            inout_clips.PushBack(uiClip);
        }
        return;
      }

      const Source& src = m_Incoming[uiNode][uiPin][0];
      const plAudioGraphNodeType& srcType = Type(src.m_uiNode);
      for (plUInt32 i = 0; i < srcType.m_Inputs.GetCount(); ++i)
      {
        if (srcType.m_Inputs[i].m_Type == plAudioGraphPinType::Clip)
          CollectClips(src.m_uiNode, i, inout_clips, uiDepth + 1);
      }
    }

    plResult Run()
    {
      const plUInt32 uiNodes = m_Graph.m_Nodes.GetCount();
      m_Types.SetCount(uiNodes);
      m_Pins.SetCount(uiNodes);

      // ---- node types and the interface
      for (plUInt32 n = 0; n < uiNodes; ++n)
      {
        m_Types[n] = plAudioGraphNodeRegistry::Find(m_Graph.m_Nodes[n].m_sType);
        if (m_Types[n] == plInvalidIndex)
        {
          Issue(true, n, plFmt("Unknown node type '{}'.", m_Graph.m_Nodes[n].m_sType));
          continue;
        }

        const plAudioGraphNodeType& type = Type(n);
        if (type.m_uiFlags & plAudioGraphNodeFlags::Outputs)
        {
          if (m_uiOutputsNode != plInvalidIndex)
            Issue(true, n, "A graph has one Graph Outputs node.");
          m_uiOutputsNode = n;
        }

        if (type.m_uiFlags & plAudioGraphNodeFlags::Inputs)
        {
          if (m_uiInputsNode != plInvalidIndex)
            Issue(true, n, "A graph has one Graph Inputs node.");
          m_uiInputsNode = n;

          m_Pins[n].m_OutNames.PushBack(plAudioGraphNodeRegistry::OnPlay);
          m_Pins[n].m_OutTypes.PushBack(plAudioGraphPinType::Trigger);
          m_Pins[n].m_OutNames.PushBack(plAudioGraphNodeRegistry::OnStop);
          m_Pins[n].m_OutTypes.PushBack(plAudioGraphPinType::Trigger);

          for (const auto& input : m_Graph.m_Inputs)
          {
            m_Pins[n].m_OutNames.PushBack(input.m_sName);
            m_Pins[n].m_OutTypes.PushBack(input.m_Type);
          }
        }
        else
        {
          for (const auto& pin : type.m_Outputs)
          {
            m_Pins[n].m_OutNames.PushBack(pin.m_szName);
            m_Pins[n].m_OutTypes.PushBack(pin.m_Type);
          }
        }
      }

      if (HasErrors())
        return PL_FAILURE;

      if (m_uiOutputsNode == plInvalidIndex)
      {
        Issue(true, plInvalidIndex, "The graph has no Graph Outputs node.");
        return PL_FAILURE;
      }

      // interface names
      for (plUInt32 i = 0; i < m_Graph.m_Inputs.GetCount(); ++i)
      {
        const auto& input = m_Graph.m_Inputs[i];
        if (input.m_sName.IsEmpty() || input.m_sName == plAudioGraphNodeRegistry::OnPlay || input.m_sName == plAudioGraphNodeRegistry::OnStop)
          Issue(true, m_uiInputsNode, plFmt("Graph input {} needs a name other than On Play and On Stop.", i + 1));

        if (input.m_Type == plAudioGraphPinType::Audio || input.m_Type == plAudioGraphPinType::Clip || input.m_Type == plAudioGraphPinType::String)
          Issue(true, m_uiInputsNode, plFmt("Graph input '{}': inputs are Float, Int, Bool or Trigger.", input.m_sName));

        for (plUInt32 j = 0; j < i; ++j)
        {
          if (m_Graph.m_Inputs[j].m_sName == input.m_sName)
            Issue(true, m_uiInputsNode, plFmt("Two graph inputs are called '{}'.", input.m_sName));
        }
      }

      // ---- links
      m_Incoming.SetCount(uiNodes);
      m_Readers.SetCount(uiNodes);
      m_OutSlots.SetCount(uiNodes);
      for (plUInt32 n = 0; n < uiNodes; ++n)
      {
        m_Incoming[n].SetCount(Type(n).m_Inputs.GetCount());
        m_Readers[n].SetCount(m_Pins[n].m_OutNames.GetCount());
        m_OutSlots[n].SetCount(m_Pins[n].m_OutNames.GetCount());
        for (auto& slot : m_OutSlots[n])
          slot = plAudioGraphNoSlot;
      }

      for (const auto& link : m_Graph.m_Links)
      {
        if (link.m_uiSourceNode >= uiNodes || link.m_uiTargetNode >= uiNodes)
        {
          Issue(true, plInvalidIndex, "A wire connects a node that does not exist.");
          continue;
        }

        const plUInt32 uiOut = FindOutput(link.m_uiSourceNode, link.m_sSourcePin);
        const plUInt32 uiIn = Type(link.m_uiTargetNode).FindInput(link.m_sTargetPin);
        if (uiOut == plInvalidIndex)
        {
          Issue(true, link.m_uiSourceNode, plFmt("{} has no output '{}'.", m_Graph.m_Nodes[link.m_uiSourceNode].m_sType, link.m_sSourcePin));
          continue;
        }
        if (uiIn == plInvalidIndex)
        {
          Issue(true, link.m_uiTargetNode, plFmt("{} has no input '{}'.", m_Graph.m_Nodes[link.m_uiTargetNode].m_sType, link.m_sTargetPin));
          continue;
        }

        const plAudioGraphPinDef& inPin = Type(link.m_uiTargetNode).m_Inputs[uiIn];
        const plAudioGraphPinType outType = m_Pins[link.m_uiSourceNode].m_OutTypes[uiOut];

        if (inPin.m_bConstantOnly)
        {
          Issue(true, link.m_uiTargetNode, plFmt("{} · {} is a setting and takes no wire.", m_Graph.m_Nodes[link.m_uiTargetNode].m_sType, inPin.m_szName));
          continue;
        }

        if (!CanConnect(outType, inPin.m_Type))
        {
          Issue(true, link.m_uiTargetNode, plFmt("{} · {} takes {}, but the wire carries {}.", m_Graph.m_Nodes[link.m_uiTargetNode].m_sType, inPin.m_szName, TypeName(inPin.m_Type), TypeName(outType)));
          continue;
        }

        auto& incoming = m_Incoming[link.m_uiTargetNode][uiIn];
        if (!incoming.IsEmpty() && inPin.m_Type != plAudioGraphPinType::Trigger)
        {
          Issue(true, link.m_uiTargetNode,
            inPin.m_Type == plAudioGraphPinType::Audio ? plFmt("{} · {} has two audio wires: mix them with a Mixer first.", m_Graph.m_Nodes[link.m_uiTargetNode].m_sType, inPin.m_szName)
                                                       : plFmt("{} · {} has more than one wire.", m_Graph.m_Nodes[link.m_uiTargetNode].m_sType, inPin.m_szName));
          continue;
        }

        incoming.PushBack({link.m_uiSourceNode, uiOut});
      }

      if (HasErrors())
        return PL_FAILURE;

      // ---- what the graph needs: everything that feeds the outputs or has a side effect
      plDynamicArray<bool> needed;
      needed.SetCount(uiNodes);
      {
        plDynamicArray<plUInt32> stack;
        for (plUInt32 n = 0; n < uiNodes; ++n)
        {
          if (n == m_uiOutputsNode || n == m_uiInputsNode || (Type(n).m_uiFlags & plAudioGraphNodeFlags::SideEffect))
          {
            needed[n] = true;
            stack.PushBack(n);
          }
        }

        while (!stack.IsEmpty())
        {
          const plUInt32 n = stack.PeekBack();
          stack.PopBack();
          for (const auto& pin : m_Incoming[n])
          {
            for (const Source& src : pin)
            {
              if (!needed[src.m_uiNode])
              {
                needed[src.m_uiNode] = true;
                stack.PushBack(src.m_uiNode);
              }
            }
          }
        }
      }

      // ---- order: every node after the nodes it reads (Kahn); a node left over sits on a loop
      plDynamicArray<plUInt32> order;
      {
        plDynamicArray<plUInt32> pending;
        pending.SetCount(uiNodes);
        plDynamicArray<plDynamicArray<plUInt32>> readersOf;
        readersOf.SetCount(uiNodes);

        for (plUInt32 n = 0; n < uiNodes; ++n)
        {
          if (!needed[n])
            continue;

          for (const auto& pin : m_Incoming[n])
          {
            for (const Source& src : pin)
            {
              ++pending[n];
              readersOf[src.m_uiNode].PushBack(n);
            }
          }
        }

        plDynamicArray<plUInt32> ready;
        for (plUInt32 n = 0; n < uiNodes; ++n)
        {
          if (needed[n] && pending[n] == 0)
            ready.PushBack(n);
        }

        // the outputs node goes last, so the slots it reads stay valid to the end of the block
        while (!ready.IsEmpty())
        {
          plUInt32 uiPick = 0;
          if (ready[0] == m_uiOutputsNode && ready.GetCount() > 1)
            uiPick = 1;

          const plUInt32 n = ready[uiPick];
          ready.RemoveAtAndCopy(uiPick);
          order.PushBack(n);

          for (plUInt32 r : readersOf[n])
          {
            if (--pending[r] == 0)
              ready.PushBack(r);
          }
        }

        plUInt32 uiNeeded = 0;
        for (bool b : needed)
          uiNeeded += b ? 1 : 0;

        if (order.GetCount() != uiNeeded)
        {
          for (plUInt32 n = 0; n < uiNodes; ++n)
          {
            if (needed[n] && pending[n] != 0)
            {
              Issue(true, n, plFmt("{} is part of a loop. Feedback belongs inside a Delay node.", m_Graph.m_Nodes[n].m_sType));
              break;
            }
          }
          return PL_FAILURE;
        }
      }

      // ---- readers of every output
      for (plUInt32 n = 0; n < uiNodes; ++n)
      {
        if (!needed[n])
          continue;

        for (const auto& pin : m_Incoming[n])
        {
          for (const Source& src : pin)
            ++m_Readers[src.m_uiNode][src.m_uiPin];
        }
      }

      // ---- interface slots: every input gets one, used or not, so the game can always set it
      m_Out.m_Inputs = m_Graph.m_Inputs;
      m_Out.m_bStereo = m_Graph.m_bStereo;
      m_Out.m_bOneShot = m_Graph.m_bOneShot;

      if (m_uiInputsNode != plInvalidIndex)
      {
        m_OutSlots[m_uiInputsNode][0] = m_Out.m_uiTriggerSlots++;
        m_OutSlots[m_uiInputsNode][1] = m_Out.m_uiTriggerSlots++;
        m_Out.m_uiOnPlaySlot = m_OutSlots[m_uiInputsNode][0];
        m_Out.m_uiOnStopSlot = m_OutSlots[m_uiInputsNode][1];

        for (plUInt32 i = 0; i < m_Out.m_Inputs.GetCount(); ++i)
        {
          auto& input = m_Out.m_Inputs[i];
          input.m_uiSlot = (input.m_Type == plAudioGraphPinType::Trigger) ? m_Out.m_uiTriggerSlots++ : m_Out.m_uiScalarSlots++;
          m_OutSlots[m_uiInputsNode][2 + i] = input.m_uiSlot;
        }
      }

      // ---- ops in order, with slots: audio buffers are reused once their last reader ran
      // outputs the outputs node reads keep their buffers to the end of the block
      for (const auto& pin : m_Incoming[m_uiOutputsNode])
      {
        for (const Source& src : pin)
        {
          if (src.m_uiPin < 8)
            m_KeepAlive[src.m_uiNode * 8 + src.m_uiPin] = true;
        }
      }

      for (plUInt32 n : order)
      {
        if (n == m_uiInputsNode || n == m_uiOutputsNode)
          continue;

        const plAudioGraphNodeType& type = Type(n);
        plAudioGraphOpDesc op;
        op.m_sType = type.m_szName;
        op.m_sNodeId = m_Graph.m_Nodes[n].m_sId;
        op.m_uiType = m_Types[n];
        op.m_uiProbeOffset = m_Out.m_uiProbeCount;
        m_Out.m_uiProbeCount += type.m_Outputs.GetCount();
        m_Out.m_fCost += type.m_fCost;

        for (plUInt32 i = 0; i < type.m_Inputs.GetCount(); ++i)
        {
          const plAudioGraphPinDef& pin = type.m_Inputs[i];
          const auto& incoming = m_Incoming[n][i];

          op.m_Constants.PushBack(ConstantOf(n, pin));

          if (incoming.IsEmpty())
          {
            if (pin.m_Type == plAudioGraphPinType::Audio)
            {
              op.m_Inputs.PushBack(0);

              // the first audio input of a node is what it processes; later ones (Mixer In 2, ...) are optional
              if (i == 0)
                Issue(false, n, plFmt("{} · {} has no audio, so the node renders silence.", type.m_szName, pin.m_szName));
            }
            else if (pin.m_Type == plAudioGraphPinType::Trigger)
              op.m_Inputs.PushBack(0);
            else
              op.m_Inputs.PushBack(plAudioGraphNoSlot);
            continue;
          }

          if (pin.m_Type == plAudioGraphPinType::Trigger && incoming.GetCount() > 1)
          {
            // several trigger wires: a Trigger Any in front of the op merges them into a slot of its own
            plAudioGraphOpDesc& anyOp = m_Out.m_Ops.ExpandAndGetRef();
            anyOp.m_sType = "Trigger Any";
            anyOp.m_sNodeId = op.m_sNodeId;
            anyOp.m_uiType = plAudioGraphNodeRegistry::Find("Trigger Any");
            const plAudioGraphNodeType& anyType = plAudioGraphNodeRegistry::Get(anyOp.m_uiType);
            for (plUInt32 k = 0; k < anyType.m_Inputs.GetCount(); ++k)
            {
              anyOp.m_Inputs.PushBack(k < incoming.GetCount() ? m_OutSlots[incoming[k].m_uiNode][incoming[k].m_uiPin] : static_cast<plUInt16>(0));
              anyOp.m_Constants.PushBack(0.0f);
            }
            const plUInt16 uiMerged = m_Out.m_uiTriggerSlots++;
            anyOp.m_Outputs.PushBack(uiMerged);
            anyOp.m_uiProbeOffset = m_Out.m_uiProbeCount++;

            if (incoming.GetCount() > anyType.m_Inputs.GetCount())
              Issue(true, n, plFmt("{} · {} has more than {} trigger wires.", type.m_szName, pin.m_szName, anyType.m_Inputs.GetCount()));

            op.m_Inputs.PushBack(uiMerged);
            continue;
          }

          const Source& src = incoming[0];
          op.m_Inputs.PushBack(m_OutSlots[src.m_uiNode][src.m_uiPin]);
        }

        m_Out.m_Ops.PushBack(op);

        if (FinishOp(n).Failed())
          return PL_FAILURE;
      }

      return Finish();
    }

    /// The value an input uses without a wire.
    float ConstantOf(plUInt32 n, const plAudioGraphPinDef& pin)
    {
      const plVariant* pValue = FindConstant(n, pin.m_szName);

      if (pin.m_Type == plAudioGraphPinType::Clip)
      {
        const plUInt16 uiClip = (pValue != nullptr && pValue->IsA<plString>()) ? ClipIndex(pValue->Get<plString>()) : plAudioGraphNoSlot;
        return (uiClip == plAudioGraphNoSlot) ? -1.0f : static_cast<float>(uiClip);
      }

      if (pin.m_Type == plAudioGraphPinType::String)
        return static_cast<float>(EventNameIndex((pValue != nullptr && pValue->IsA<plString>()) ? pValue->Get<plString>().GetView() : plStringView()));

      if (pValue != nullptr && pValue->CanConvertTo<float>())
        return pValue->ConvertTo<float>();

      return pin.m_fDefault;
    }

    plDynamicArray<plUInt16> m_FreeAudio;
    plUInt32 m_uiLiveAudio = 0;
    plDynamicArray<bool> m_KeepAlive;

    /// Assigns the op's output slots and releases the audio buffers whose last reader it was.
    plResult FinishOp(plUInt32 n)
    {
      const plAudioGraphNodeType& type = Type(n);
      plAudioGraphOpDesc& op = m_Out.m_Ops.PeekBack();

      for (plUInt32 o = 0; o < type.m_Outputs.GetCount(); ++o)
      {
        const plAudioGraphPinType outType = type.m_Outputs[o].m_Type;
        plUInt16 uiSlot = plAudioGraphNoSlot;

        if (m_Readers[n][o] == 0)
        {
          // nobody reads it: audio and triggers go to the discard slots, values still get a slot for live values
          if (outType == plAudioGraphPinType::Audio)
            uiSlot = 1;
          else if (outType == plAudioGraphPinType::Trigger)
            uiSlot = 1;
          else
            uiSlot = m_Out.m_uiScalarSlots++;
        }
        else if (outType == plAudioGraphPinType::Audio)
        {
          if (!m_FreeAudio.IsEmpty())
          {
            uiSlot = m_FreeAudio.PeekBack();
            m_FreeAudio.PopBack();
          }
          else
          {
            uiSlot = m_Out.m_uiAudioSlots++;
          }
          ++m_uiLiveAudio;
          m_Out.m_uiPeakAudioBuffers = plMath::Max(m_Out.m_uiPeakAudioBuffers, m_uiLiveAudio);
        }
        else if (outType == plAudioGraphPinType::Trigger)
        {
          uiSlot = m_Out.m_uiTriggerSlots++;
        }
        else
        {
          uiSlot = m_Out.m_uiScalarSlots++;
        }

        op.m_Outputs.PushBack(uiSlot);
        m_OutSlots[n][o] = uiSlot;
      }

      // Clip Player: the clips it may play
      for (plUInt32 i = 0; i < type.m_Inputs.GetCount(); ++i)
      {
        if (type.m_Inputs[i].m_Type == plAudioGraphPinType::Clip && type.m_Outputs.GetCount() > 0 && type.m_Outputs[0].m_Type == plAudioGraphPinType::Audio)
          CollectClips(n, i, op.m_Clips, 0);
      }

      // release the audio inputs whose last reader this op was
      for (plUInt32 i = 0; i < type.m_Inputs.GetCount(); ++i)
      {
        if (type.m_Inputs[i].m_Type != plAudioGraphPinType::Audio)
          continue;

        for (const Source& src : m_Incoming[n][i])
        {
          if (src.m_uiPin < 8 && m_KeepAlive[src.m_uiNode * 8 + src.m_uiPin])
            continue;

          if (--m_Readers[src.m_uiNode][src.m_uiPin] == 0)
          {
            m_FreeAudio.PushBack(m_OutSlots[src.m_uiNode][src.m_uiPin]);
            --m_uiLiveAudio;
          }
        }
      }

      return PL_SUCCESS;
    }

    plResult Finish()
    {
      // the outputs node
      const plAudioGraphNodeType& outType = Type(m_uiOutputsNode);
      const plUInt32 uiOutL = outType.FindInput("Out");
      const plUInt32 uiOutR = outType.FindInput("Out R");
      const plUInt32 uiFinished = outType.FindInput("On Finished");

      auto SlotOf = [&](plUInt32 uiPin) -> plUInt16
      {
        if (uiPin == plInvalidIndex || m_Incoming[m_uiOutputsNode][uiPin].IsEmpty())
          return 0;
        const Source& src = m_Incoming[m_uiOutputsNode][uiPin][0];
        return m_OutSlots[src.m_uiNode][src.m_uiPin];
      };

      m_Out.m_uiOutLeftSlot = SlotOf(uiOutL);
      m_Out.m_uiOutRightSlot = m_Out.m_bStereo ? SlotOf(uiOutR) : m_Out.m_uiOutLeftSlot;
      if (m_Out.m_bStereo && m_Out.m_uiOutRightSlot == 0)
        m_Out.m_uiOutRightSlot = m_Out.m_uiOutLeftSlot;

      if (m_Out.m_uiOutLeftSlot == 0)
      {
        Issue(true, m_uiOutputsNode, "Graph Outputs · Out is not connected.");
        return PL_FAILURE;
      }

      if (uiFinished != plInvalidIndex)
      {
        const auto& incoming = m_Incoming[m_uiOutputsNode][uiFinished];
        if (incoming.GetCount() > 1)
        {
          // several sources end the graph: merge them
          plAudioGraphOpDesc anyOp;
          anyOp.m_sType = "Trigger Any";
          anyOp.m_sNodeId = m_Graph.m_Nodes[m_uiOutputsNode].m_sId;
          anyOp.m_uiType = plAudioGraphNodeRegistry::Find("Trigger Any");
          const plAudioGraphNodeType& anyType = plAudioGraphNodeRegistry::Get(anyOp.m_uiType);
          for (plUInt32 k = 0; k < anyType.m_Inputs.GetCount(); ++k)
          {
            anyOp.m_Inputs.PushBack(k < incoming.GetCount() ? m_OutSlots[incoming[k].m_uiNode][incoming[k].m_uiPin] : static_cast<plUInt16>(0));
            anyOp.m_Constants.PushBack(0.0f);
          }
          const plUInt16 uiMerged = m_Out.m_uiTriggerSlots++;
          anyOp.m_Outputs.PushBack(uiMerged);
          anyOp.m_uiProbeOffset = m_Out.m_uiProbeCount++;
          m_Out.m_Ops.PushBack(anyOp);
          m_Out.m_uiFinishedSlot = uiMerged;
        }
        else
        {
          m_Out.m_uiFinishedSlot = SlotOf(uiFinished);
        }
        m_Out.m_bFinishedWired = !incoming.IsEmpty();
      }

      if (m_Out.m_bOneShot && !m_Out.m_bFinishedWired)
        Issue(false, m_uiOutputsNode, "This one-shot graph never fires On Finished: it ends after 2 s of silence.");

      return HasErrors() ? PL_FAILURE : PL_SUCCESS;
    }
  };

  // ---------------------------------------------------------------------------------------------
  // Subgraphs: inlined into the graph before it compiles
  // ---------------------------------------------------------------------------------------------

  /// Separates the id of a Subgraph node from the ids of the nodes it inlined.
  constexpr const char* SubgraphIdSeparator = "|";

  bool IsSubgraph(const plAudioGraphBuildNode& node) { return node.m_sType == plAudioGraphNodeRegistry::SubgraphNode; }

  bool HasSubgraphs(const plAudioGraphBuildDesc& graph)
  {
    for (const auto& node : graph.m_Nodes)
    {
      if (IsSubgraph(node))
        return true;
    }
    return false;
  }

  const plVariant* FindBuildConstant(const plAudioGraphBuildNode& node, plStringView sPin)
  {
    for (plUInt32 i = 0; i < node.m_ConstantNames.GetCount(); ++i)
    {
      if (node.m_ConstantNames[i] == sPin)
        return &node.m_ConstantValues[i];
    }
    return nullptr;
  }

  plUInt32 FindBuildNode(const plAudioGraphBuildDesc& graph, plStringView sType)
  {
    for (plUInt32 i = 0; i < graph.m_Nodes.GetCount(); ++i)
    {
      if (graph.m_Nodes[i].m_sType == sType)
        return i;
    }
    return plInvalidIndex;
  }

  struct Flattener
  {
    const plAudioGraphResolver& m_Resolver;
    plDynamicArray<plAudioGraphIssue>& m_Issues;
    plHybridArray<plString, 8> m_Stack; ///< the graphs being inlined, outermost first

    struct Endpoint
    {
      plUInt32 m_uiNode = 0; ///< node of the flat graph
      plString m_sPin;
    };

    /// What one Subgraph node became in the flat graph.
    struct Inlined
    {
      bool m_bValid = false;
      plDynamicArray<plAudioGraphInputDesc> m_Inputs; ///< the inner graph's inputs
      /// per inner input (and On Play, On Stop): the flat-graph inputs it feeds
      plHashTable<plString, plDynamicArray<Endpoint>> m_InputUses;
      /// per output (Out, Out R, On Finished): the flat-graph outputs feeding it; an endpoint with m_uiNode ==
      /// plInvalidIndex passes an inner input straight through (m_sPin is that input)
      plHashTable<plString, plDynamicArray<Endpoint>> m_Outputs;
    };

    void Issue(bool bError, plStringView sNodeId, const plFormatString& message)
    {
      plAudioGraphIssue& issue = m_Issues.ExpandAndGetRef();
      issue.m_bError = bError;
      issue.m_sNodeId = sNodeId;
      plStringBuilder sTmp;
      issue.m_sMessage = message.GetText(sTmp);
    }

    /// The flat-graph outputs that a wire from (uiNode, sPin) of the graph being flattened reads.
    void Resolve(const plAudioGraphBuildDesc& graph, const plDynamicArray<plUInt32>& map, const plDynamicArray<Inlined>& inlined, plUInt32 uiNode, plStringView sPin,
      plDynamicArray<Endpoint>& out_sources, plUInt32 uiDepth) const
    {
      if (uiDepth > 64 || uiNode >= graph.m_Nodes.GetCount())
        return;

      if (!IsSubgraph(graph.m_Nodes[uiNode]))
      {
        if (map[uiNode] != plInvalidIndex)
          out_sources.PushBack({map[uiNode], sPin});
        return;
      }

      const Inlined& sub = inlined[uiNode];
      if (!sub.m_bValid)
        return;

      const plDynamicArray<Endpoint>* pFeeds = sub.m_Outputs.GetValue(sPin);
      if ((pFeeds == nullptr || pFeeds->IsEmpty()) && sPin == "Out R")
        pFeeds = sub.m_Outputs.GetValue("Out"); // a mono graph: Out R is Out
      if (pFeeds == nullptr)
        return;

      for (const Endpoint& feed : *pFeeds)
      {
        if (feed.m_uiNode != plInvalidIndex)
        {
          out_sources.PushBack(feed);
          continue;
        }

        // an inner input passed straight through: whatever feeds the Subgraph's input of that name
        for (const auto& link : graph.m_Links)
        {
          if (link.m_uiTargetNode == uiNode && link.m_sTargetPin == feed.m_sPin)
            Resolve(graph, map, inlined, link.m_uiSourceNode, link.m_sSourcePin, out_sources, uiDepth + 1);
        }
      }
    }

    plResult Flatten(const plAudioGraphBuildDesc& graph, plAudioGraphBuildDesc& out_flat)
    {
      out_flat = plAudioGraphBuildDesc();
      out_flat.m_Inputs = graph.m_Inputs;
      out_flat.m_bStereo = graph.m_bStereo;
      out_flat.m_bOneShot = graph.m_bOneShot;

      const plUInt32 uiNodes = graph.m_Nodes.GetCount();
      plDynamicArray<plUInt32> map;
      map.SetCount(uiNodes, plInvalidIndex);
      plDynamicArray<Inlined> inlined;
      inlined.SetCount(uiNodes);

      plUInt32 uiFlatInputs = plInvalidIndex;
      bool bFailed = false;

      for (plUInt32 n = 0; n < uiNodes; ++n)
      {
        if (IsSubgraph(graph.m_Nodes[n]))
          continue;
        map[n] = out_flat.m_Nodes.GetCount();
        out_flat.m_Nodes.PushBack(graph.m_Nodes[n]);
        if (graph.m_Nodes[n].m_sType == plAudioGraphNodeRegistry::InputsNode)
          uiFlatInputs = map[n];
      }

      // the On Play and On Stop of inlined graphs are the outer graph's: it needs a Graph Inputs node for them
      auto FlatInputs = [&]() -> plUInt32
      {
        if (uiFlatInputs == plInvalidIndex)
          uiFlatInputs = out_flat.AddNode(plAudioGraphNodeRegistry::InputsNode, "Subgraph|Graph Inputs");
        return uiFlatInputs;
      };

      // ---- inline every Subgraph
      for (plUInt32 n = 0; n < uiNodes; ++n)
      {
        const plAudioGraphBuildNode& node = graph.m_Nodes[n];
        if (!IsSubgraph(node))
          continue;

        const plVariant* pGraph = FindBuildConstant(node, plAudioGraphNodeRegistry::SubgraphPin);
        const plString sGraph = (pGraph != nullptr && pGraph->IsA<plString>()) ? pGraph->Get<plString>() : plString();
        if (sGraph.IsEmpty())
        {
          Issue(true, node.m_sId, "Subgraph: pick the Audio Graph it plays.");
          bFailed = true;
          continue;
        }

        if (m_Stack.Contains(sGraph))
        {
          Issue(true, node.m_sId, "Subgraph: the graph it plays contains this graph, so it would play itself forever.");
          bFailed = true;
          continue;
        }

        if (m_Stack.GetCount() > plAudioGraphCompiler::MaxSubgraphDepth)
        {
          Issue(true, node.m_sId, plFmt("Subgraph: more than {} graphs inside each other.", plAudioGraphCompiler::MaxSubgraphDepth));
          bFailed = true;
          continue;
        }

        plAudioGraphBuildDesc inner;
        if (!m_Resolver.IsValid() || m_Resolver(sGraph, inner).Failed())
        {
          Issue(true, node.m_sId, plFmt("Subgraph: the Audio Graph '{}' does not exist.", sGraph));
          bFailed = true;
          continue;
        }

        // the inner graph's own subgraphs first; their issues are about this node
        plAudioGraphBuildDesc innerFlat;
        const plUInt32 uiIssuesBefore = m_Issues.GetCount();
        m_Stack.PushBack(sGraph);
        const plResult innerResult = Flatten(inner, innerFlat);
        m_Stack.PopBack();
        for (plUInt32 i = uiIssuesBefore; i < m_Issues.GetCount(); ++i)
        {
          m_Issues[i].m_sNodeId = node.m_sId;
          m_Issues[i].m_sMessage = plStringBuilder("Inside the subgraph: ", m_Issues[i].m_sMessage);
        }
        if (innerResult.Failed())
        {
          bFailed = true;
          continue;
        }

        Inlined& sub = inlined[n];
        sub.m_bValid = true;
        sub.m_Inputs = innerFlat.m_Inputs;

        const plUInt32 uiInnerInputs = FindBuildNode(innerFlat, plAudioGraphNodeRegistry::InputsNode);
        const plUInt32 uiInnerOutputs = FindBuildNode(innerFlat, plAudioGraphNodeRegistry::OutputsNode);

        plDynamicArray<plUInt32> innerMap;
        innerMap.SetCount(innerFlat.m_Nodes.GetCount(), plInvalidIndex);
        for (plUInt32 i = 0; i < innerFlat.m_Nodes.GetCount(); ++i)
        {
          if (i == uiInnerInputs || i == uiInnerOutputs)
            continue;
          innerMap[i] = out_flat.m_Nodes.GetCount();
          plAudioGraphBuildNode& copy = out_flat.m_Nodes.ExpandAndGetRef();
          copy = innerFlat.m_Nodes[i];
          copy.m_sId = plStringBuilder(node.m_sId, SubgraphIdSeparator, innerFlat.m_Nodes[i].m_sId);
        }

        for (const auto& link : innerFlat.m_Links)
        {
          const bool bFromInputs = link.m_uiSourceNode == uiInnerInputs;
          const bool bToOutputs = link.m_uiTargetNode == uiInnerOutputs;

          if (bToOutputs)
          {
            Endpoint feed;
            feed.m_uiNode = bFromInputs ? plInvalidIndex : innerMap[link.m_uiSourceNode];
            feed.m_sPin = link.m_sSourcePin;
            sub.m_Outputs[link.m_sTargetPin].PushBack(feed);
            continue;
          }

          if (innerMap[link.m_uiTargetNode] == plInvalidIndex)
            continue;

          if (bFromInputs)
          {
            sub.m_InputUses[link.m_sSourcePin].PushBack({innerMap[link.m_uiTargetNode], link.m_sTargetPin});
            continue;
          }

          out_flat.Link(innerMap[link.m_uiSourceNode], link.m_sSourcePin, innerMap[link.m_uiTargetNode], link.m_sTargetPin);
        }

        // wires into the Subgraph must name one of its inputs, wires out of it one of its outputs
        for (const auto& link : graph.m_Links)
        {
          if (link.m_uiTargetNode == n)
          {
            bool bKnown = false;
            for (const auto& input : sub.m_Inputs)
              bKnown |= input.m_sName == link.m_sTargetPin;
            if (!bKnown)
            {
              Issue(true, node.m_sId, plFmt("Subgraph: the graph it plays has no input '{}' (any more).", link.m_sTargetPin));
              bFailed = true;
            }
          }
          if (link.m_uiSourceNode == n && link.m_sSourcePin != "Out" && link.m_sSourcePin != "Out R" && link.m_sSourcePin != "On Finished")
          {
            Issue(true, node.m_sId, plFmt("Subgraph has no output '{}'.", link.m_sSourcePin));
            bFailed = true;
          }
        }
      }

      if (bFailed)
        return PL_FAILURE;

      // ---- the outer wires, through the inlined graphs
      plDynamicArray<Endpoint> sources;
      for (const auto& link : graph.m_Links)
      {
        if (link.m_uiTargetNode >= uiNodes || IsSubgraph(graph.m_Nodes[link.m_uiTargetNode]))
          continue; // into a Subgraph: below, per input use

        sources.Clear();
        Resolve(graph, map, inlined, link.m_uiSourceNode, link.m_sSourcePin, sources, 0);
        for (const Endpoint& src : sources)
          out_flat.Link(src.m_uiNode, src.m_sPin, map[link.m_uiTargetNode], link.m_sTargetPin);
      }

      // ---- the inner inputs: the Subgraph's wire, else its constant, else the input's default
      for (plUInt32 n = 0; n < uiNodes; ++n)
      {
        const Inlined& sub = inlined[n];
        if (!sub.m_bValid)
          continue;

        for (auto it = sub.m_InputUses.GetIterator(); it.IsValid(); ++it)
        {
          const plString& sInput = it.Key();

          if (sInput == plAudioGraphNodeRegistry::OnPlay || sInput == plAudioGraphNodeRegistry::OnStop)
          {
            const plUInt32 uiInputs = FlatInputs();
            for (const Endpoint& use : it.Value())
              out_flat.Link(uiInputs, sInput, use.m_uiNode, use.m_sPin);
            continue;
          }

          sources.Clear();
          for (const auto& link : graph.m_Links)
          {
            if (link.m_uiTargetNode == n && link.m_sTargetPin == sInput)
              Resolve(graph, map, inlined, link.m_uiSourceNode, link.m_sSourcePin, sources, 0);
          }

          if (!sources.IsEmpty())
          {
            for (const Endpoint& use : it.Value())
            {
              for (const Endpoint& src : sources)
                out_flat.Link(src.m_uiNode, src.m_sPin, use.m_uiNode, use.m_sPin);
            }
            continue;
          }

          const plVariant* pConstant = FindBuildConstant(graph.m_Nodes[n], sInput);
          plVariant value;
          if (pConstant != nullptr)
          {
            value = *pConstant;
          }
          else
          {
            for (const auto& input : sub.m_Inputs)
            {
              if (input.m_sName == sInput && input.m_Type != plAudioGraphPinType::Trigger)
                value = static_cast<double>(input.m_fDefault);
            }
          }

          if (value.IsValid())
          {
            for (const Endpoint& use : it.Value())
              out_flat.m_Nodes[use.m_uiNode].SetConstant(use.m_sPin, value);
          }
        }
      }

      return PL_SUCCESS;
    }
  };
} // namespace

plResult plAudioGraphCompiler::Compile(const plAudioGraphBuildDesc& graph, plAudioGraphDesc& out_desc, plDynamicArray<plAudioGraphIssue>& out_issues,
  const plAudioGraphResolver& resolver, plStringView sGraph)
{
  out_desc = plAudioGraphDesc();
  out_issues.Clear();

  if (HasSubgraphs(graph))
  {
    Flattener flattener{resolver, out_issues};
    if (!sGraph.IsEmpty())
      flattener.m_Stack.PushBack(sGraph);

    plAudioGraphBuildDesc flat;
    if (flattener.Flatten(graph, flat).Failed())
      return PL_FAILURE;

    plDynamicArray<plAudioGraphIssue> issues;
    const plResult res = Compile(flat, out_desc, issues);

    // issues about inlined nodes name the Subgraph node they came from
    for (plAudioGraphIssue& issue : issues)
    {
      const char* szSeparator = issue.m_sNodeId.FindSubString(SubgraphIdSeparator);
      if (szSeparator != nullptr)
      {
        const plString sOuter = plStringView(issue.m_sNodeId.GetData(), szSeparator);
        issue.m_sNodeId = sOuter;
        issue.m_sMessage = plStringBuilder("Inside the subgraph: ", issue.m_sMessage);
      }
      out_issues.PushBack(issue);
    }
    return res;
  }

  Compiler compiler{graph, out_desc, out_issues};
  compiler.m_KeepAlive.SetCount(graph.m_Nodes.GetCount() * 8);

  const plResult res = compiler.Run();
  if (res.Failed())
    return PL_FAILURE;

  return out_desc.ResolveTypes();
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Graph_AudioGraphDesc);
