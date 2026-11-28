#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Core/ResourceManager/ResourceManager.h>
#include <Foundation/IO/FileSystem/FileReader.h>
#include <Foundation/IO/JSONReader.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/IO/OSFile.h>
#include <PlasmaAudioPlugin/Graph/AudioGraphResource.h>

// The min-tier nodes (LFO, dynamics, effects, routing, triggers, maths) and the sample graphs of
// Samples/AudioGraphDemo/Graphs.json, which the generator also turns into editor assets.

PL_CREATE_SIMPLE_TEST_GROUP(AudioGraphNodes);

namespace
{
  constexpr plUInt32 Rate = 48000;

  void Report(const plFormatString& text)
  {
    plStringBuilder sTmp;
    plTestFramework::Output(plTestOutput::Message, "%s", text.GetTextCStr(sTmp));
  }

  plResult CompileQuiet(const plAudioGraphBuildDesc& graph, plAudioGraphDesc& out_desc)
  {
    plDynamicArray<plAudioGraphIssue> issues;
    const plResult res = plAudioGraphCompiler::Compile(graph, out_desc, issues);
    for (const auto& issue : issues)
    {
      if (issue.m_bError)
        Report(plFmt("  error [{}] {}", issue.m_sNodeId, issue.m_sMessage));
    }
    return res;
  }

  /// Renders a mono graph; returns the frames it produced.
  plUInt32 Render(const plAudioGraphDesc& desc, plArrayPtr<const plAudioClipResourceHandle> clips, plUInt32 uiFrames, plDynamicArray<float>& out_samples, plUInt64 uiSeed = 5)
  {
    plAudioGraphInstance instance;
    if (instance.Init(desc, clips, nullptr, Rate, uiSeed).Failed())
      return 0;

    out_samples.SetCount(uiFrames * instance.GetChannels());
    plUInt32 uiDone = 0;
    while (uiDone < uiFrames)
    {
      const plUInt32 uiAsk = plMath::Min<plUInt32>(480, uiFrames - uiDone);
      const plUInt32 uiGot = instance.Render(out_samples.GetData() + uiDone * instance.GetChannels(), uiAsk);
      uiDone += uiGot;
      if (uiGot < uiAsk)
        break;
    }
    out_samples.SetCount(uiDone * instance.GetChannels());
    return uiDone;
  }

  float Peak(const plDynamicArray<float>& samples, plUInt32 uiBegin = 0, plUInt32 uiEnd = plInvalidIndex)
  {
    float fPeak = 0.0f;
    for (plUInt32 i = uiBegin; i < samples.GetCount() && i < uiEnd; ++i)
      fPeak = plMath::Max(fPeak, plMath::Abs(samples[i]));
    return fPeak;
  }

  /// A graph that outputs the Float output sOut of a node as audio: Value -> Float to Audio -> Out.
  struct ValueProbe
  {
    plAudioGraphBuildDesc m_Graph;
    plUInt32 m_uiNode = 0;

    ValueProbe(plStringView sType)
    {
      m_Graph.m_bOneShot = false;
      m_uiNode = m_Graph.AddNode(sType, "node");
    }

    float Run(plStringView sOut, plUInt32 uiFrames = 2048)
    {
      const plUInt32 uiConv = m_Graph.AddNode("Float to Audio");
      const plUInt32 uiOut = m_Graph.AddNode("Graph Outputs");
      m_Graph.Link(m_uiNode, sOut, uiConv, "In");
      m_Graph.Link(uiConv, "Out", uiOut, "Out");

      plAudioGraphDesc desc;
      if (!PL_TEST_BOOL(CompileQuiet(m_Graph, desc).Succeeded()))
        return 0.0f;

      plDynamicArray<float> samples;
      Render(desc, {}, uiFrames, samples);
      return samples.IsEmpty() ? 0.0f : samples.PeekBack();
    }
  };
} // namespace

PL_CREATE_SIMPLE_TEST(AudioGraphNodes, Maths)
{
  {
    ValueProbe p("Clamp");
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("Value", 5.0f);
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("Max", 2.0f);
    PL_TEST_FLOAT(p.Run("Out"), 2.0f, 1e-5f);
  }
  {
    ValueProbe p("Lerp");
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("A", 10.0f);
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("B", 20.0f);
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("T", 0.25f);
    PL_TEST_FLOAT(p.Run("Out"), 12.5f, 1e-4f);
  }
  {
    ValueProbe p("Compare");
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("A", 3.0f);
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("B", 2.0f);
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("Op", 0); // Greater
    PL_TEST_FLOAT(p.Run("Result"), 1.0f, 1e-6f);
  }
  {
    ValueProbe p("Curve Map");
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("Value", 0.5f);
    // default points (0,0) (0.33,0.1) (0.66,0.4) (1,1): 0.5 lies between 0.33 and 0.66
    const float fExpected = 0.1f + (0.5f - 0.33f) / (0.66f - 0.33f) * 0.3f;
    PL_TEST_FLOAT(p.Run("Out"), fExpected, 1e-4f);
  }
  {
    ValueProbe p("dB to Linear");
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("dB", -6.0f);
    PL_TEST_FLOAT(p.Run("Linear"), 0.501187f, 1e-4f);
  }
  {
    ValueProbe p("Semitones to Ratio");
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("Semitones", 12.0f);
    PL_TEST_FLOAT(p.Run("Ratio"), 2.0f, 1e-4f);
  }
  {
    ValueProbe p("Select (Float)");
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("Index", 2);
    p.m_Graph.m_Nodes[p.m_uiNode].SetConstant("Value 2", 7.0f);
    PL_TEST_FLOAT(p.Run("Out"), 7.0f, 1e-6f);
  }
}

PL_CREATE_SIMPLE_TEST(AudioGraphNodes, LfoAndFollower)
{
  // a 4 Hz square LFO at audio rate: 8 changes of sign per second
  plAudioGraphBuildDesc graph;
  graph.m_bOneShot = false;
  const plUInt32 uiLfo = graph.AddNode("LFO");
  const plUInt32 uiOut = graph.AddNode("Graph Outputs");
  graph.m_Nodes[uiLfo].SetConstant("Rate", 4.0f);
  graph.m_Nodes[uiLfo].SetConstant("Shape", 3);
  graph.Link(uiLfo, "Audio", uiOut, "Out");

  plAudioGraphDesc desc;
  if (!PL_TEST_BOOL(CompileQuiet(graph, desc).Succeeded()))
    return;

  plDynamicArray<float> samples;
  Render(desc, {}, Rate, samples);
  plUInt32 uiFlips = 0;
  for (plUInt32 i = 1; i < samples.GetCount(); ++i)
    uiFlips += (samples[i] > 0.0f) != (samples[i - 1] > 0.0f) ? 1 : 0;
  Report(plFmt("LFO: {} sign changes in 1 s at 4 Hz", uiFlips));
  PL_TEST_BOOL(uiFlips >= 7 && uiFlips <= 8);

  // the follower of a full-scale sine settles near 1
  ValueProbe p("Envelope Follower");
  const plUInt32 uiOsc = p.m_Graph.AddNode("Oscillator");
  p.m_Graph.Link(uiOsc, "Audio", p.m_uiNode, "In");
  const float fLevel = p.Run("Level", Rate / 2);
  Report(plFmt("Envelope Follower: level {} of a full-scale sine", fLevel));
  PL_TEST_BOOL(fLevel > 0.8f && fLevel <= 1.0f);
}

PL_CREATE_SIMPLE_TEST(AudioGraphNodes, Dynamics)
{
  // a full-scale 220 Hz sine through each processor
  auto run = [](plStringView sType, plArrayPtr<const plString> names, plArrayPtr<const float> values) -> float
  {
    plAudioGraphBuildDesc graph;
    graph.m_bOneShot = false;
    const plUInt32 uiOsc = graph.AddNode("Oscillator");
    graph.m_Nodes[uiOsc].SetConstant("Frequency", 220.0f);
    const plUInt32 uiNode = graph.AddNode(sType);
    for (plUInt32 i = 0; i < names.GetCount(); ++i)
      graph.m_Nodes[uiNode].SetConstant(names[i], values[i]);
    const plUInt32 uiOut = graph.AddNode("Graph Outputs");
    graph.Link(uiOsc, "Audio", uiNode, "In");
    graph.Link(uiNode, "Out", uiOut, "Out");

    plAudioGraphDesc desc;
    if (!PL_TEST_BOOL(CompileQuiet(graph, desc).Succeeded()))
      return 0.0f;

    plDynamicArray<float> samples;
    Render(desc, {}, Rate, samples);
    return Peak(samples, Rate / 2); // the second half: settled
  };

  const plString compNames[] = {"Threshold", "Ratio", "Attack", "Release"};
  const float compValues[] = {-12.0f, 4.0f, 0.001f, 0.05f};
  const float fComp = run("Compressor", compNames, compValues);

  const plString limNames[] = {"Ceiling"};
  const float limValues[] = {-6.0f};
  const float fLim = run("Limiter", limNames, limValues);

  const plString distNames[] = {"Mode", "Drive", "Mix"};
  const float distValues[] = {1.0f, 12.0f, 1.0f}; // hard clip
  const float fDist = run("Distortion", distNames, distValues);

  const plString chorusNames[] = {"Mix"};
  const float chorusValues[] = {0.5f};
  const float fChorus = run("Chorus", chorusNames, chorusValues);

  Report(plFmt("Dynamics: compressor peak {} (12 dB over by 4:1 -> about -9 dB = 0.35), limiter {} (ceiling 0.5), hard clip {}, chorus {}", fComp, fLim, fDist, fChorus));
  PL_TEST_BOOL(fComp > 0.25f && fComp < 0.45f);
  PL_TEST_BOOL(fLim <= 0.502f && fLim > 0.45f);
  PL_TEST_FLOAT(fDist, 1.0f, 1e-4f);
  PL_TEST_BOOL(fChorus > 0.3f && fChorus <= 1.01f);
}

PL_CREATE_SIMPLE_TEST(AudioGraphNodes, RoutingAndTriggers)
{
  // Crossfade at 0 passes A (a DC of 0.5); at 1, B (silence)
  for (float fMix : {0.0f, 1.0f})
  {
    plAudioGraphBuildDesc graph;
    graph.m_bOneShot = false;
    const plUInt32 uiDc = graph.AddNode("Float to Audio");
    graph.m_Nodes[uiDc].SetConstant("In", 0.5f);
    const plUInt32 uiFade = graph.AddNode("Crossfade");
    graph.m_Nodes[uiFade].SetConstant("Mix", fMix);
    const plUInt32 uiOut = graph.AddNode("Graph Outputs");
    graph.Link(uiDc, "Out", uiFade, "A");
    graph.Link(uiFade, "Out", uiOut, "Out");

    plAudioGraphDesc desc;
    if (!PL_TEST_BOOL(CompileQuiet(graph, desc).Succeeded()))
      return;
    plDynamicArray<float> samples;
    Render(desc, {}, 2048, samples);
    PL_TEST_FLOAT(samples.PeekBack(), fMix == 0.0f ? 0.5f : 0.0f, 1e-5f);
  }

  // a trigger every 100 ms: Trigger Sequence (count 3) -> Out 2 fires every third; Trigger Once fires once;
  // each drives an envelope whose onsets are counted
  auto countOnsets = [](plStringView sNode, plStringView sOut, plArrayPtr<const plString> names, plArrayPtr<const float> values) -> plUInt32
  {
    plAudioGraphBuildDesc graph;
    graph.m_bOneShot = false;
    const plUInt32 uiIn = graph.AddNode("Graph Inputs");
    const plUInt32 uiClock = graph.AddNode("Trigger Repeat");
    graph.m_Nodes[uiClock].SetConstant("Period", 0.1f);
    const plUInt32 uiNode = graph.AddNode(sNode);
    for (plUInt32 i = 0; i < names.GetCount(); ++i)
      graph.m_Nodes[uiNode].SetConstant(names[i], values[i]);
    const plUInt32 uiEnv = graph.AddNode("ADSR Envelope");
    graph.m_Nodes[uiEnv].SetConstant("A", 0.0f);
    graph.m_Nodes[uiEnv].SetConstant("D", 0.01f);
    graph.m_Nodes[uiEnv].SetConstant("S", 0.0f);
    const plUInt32 uiOut = graph.AddNode("Graph Outputs");
    graph.Link(uiIn, "On Play", uiClock, "Start");
    graph.Link(uiClock, "Out", uiNode, sNode == "Trigger Sequence" ? "Next" : "In");
    graph.Link(uiNode, sOut, uiEnv, "Attack");
    graph.Link(uiEnv, "Envelope", uiOut, "Out");

    plAudioGraphDesc desc;
    if (!PL_TEST_BOOL(CompileQuiet(graph, desc).Succeeded()))
      return 0;
    plDynamicArray<float> samples;
    Render(desc, {}, Rate, samples);

    // an onset on frame 0 counts too
    plUInt32 uiOnsets = (!samples.IsEmpty() && samples[0] > 0.5f) ? 1 : 0;
    for (plUInt32 i = 1; i < samples.GetCount(); ++i)
      uiOnsets += (samples[i] > 0.5f && samples[i - 1] <= 0.5f) ? 1 : 0;
    return uiOnsets;
  };

  const plString seqNames[] = {"Count"};
  const float seqValues[] = {3.0f};
  const plUInt32 uiSequence = countOnsets("Trigger Sequence", "Out 2", seqNames, seqValues);
  const plUInt32 uiOnce = countOnsets("Trigger Once", "Out", {}, {});
  Report(plFmt("Triggers: 10 clock ticks per second -> Sequence Out 2 {} times, Once {} time(s)", uiSequence, uiOnce));
  PL_TEST_BOOL(uiSequence == 3 || uiSequence == 4);
  PL_TEST_INT(uiOnce, 1);

  // Threshold Trigger on a slow sine LFO: rises and falls once per cycle
  {
    plAudioGraphBuildDesc graph;
    graph.m_bOneShot = false;
    const plUInt32 uiLfo = graph.AddNode("LFO");
    graph.m_Nodes[uiLfo].SetConstant("Rate", 2.0f);
    const plUInt32 uiThreshold = graph.AddNode("Threshold Trigger");
    graph.m_Nodes[uiThreshold].SetConstant("Threshold", 0.0f);
    const plUInt32 uiCounter = graph.AddNode("Trigger Counter");
    graph.m_Nodes[uiCounter].SetConstant("Count", 1000);
    const plUInt32 uiConv = graph.AddNode("Float to Audio");
    const plUInt32 uiOut = graph.AddNode("Graph Outputs");
    graph.Link(uiLfo, "Value", uiThreshold, "Value");
    graph.Link(uiThreshold, "Rising", uiCounter, "In");
    graph.Link(uiCounter, "Value", uiConv, "In");
    graph.Link(uiConv, "Out", uiOut, "Out");

    plAudioGraphDesc desc;
    if (!PL_TEST_BOOL(CompileQuiet(graph, desc).Succeeded()))
      return;
    plDynamicArray<float> samples;
    Render(desc, {}, 2 * Rate, samples);
    Report(plFmt("Threshold Trigger: {} rising crossings in 2 s of a 2 Hz LFO", samples.PeekBack()));
    PL_TEST_BOOL(samples.PeekBack() >= 3.0f && samples.PeekBack() <= 4.0f);
  }
}

// ---------------------------------------------------------------------------------------------
// the sample graphs
// ---------------------------------------------------------------------------------------------

namespace
{
  plAudioGraphPinType InputType(plStringView sType)
  {
    if (sType == "Int")
      return plAudioGraphPinType::Int;
    if (sType == "Bool")
      return plAudioGraphPinType::Bool;
    if (sType == "Trigger")
      return plAudioGraphPinType::Trigger;
    return plAudioGraphPinType::Float;
  }

  float ToFloat(const plVariant& value) { return value.IsA<bool>() ? (value.Get<bool>() ? 1.0f : 0.0f) : value.ConvertTo<float>(); }

  /// The value of a JSON key, or an invalid variant.
  const plVariant& Get(const plVariantDictionary& dict, plStringView sKey)
  {
    static const plVariant s_None;
    const plVariant* pValue = dict.GetValue(sKey);
    return (pValue != nullptr) ? *pValue : s_None;
  }

  float GetFloat(const plVariantDictionary& dict, plStringView sKey, float fDefault)
  {
    const plVariant& value = Get(dict, sKey);
    return value.IsValid() ? ToFloat(value) : fDefault;
  }

  plString GetString(const plVariantDictionary& dict, plStringView sKey, plStringView sDefault = {})
  {
    const plVariant& value = Get(dict, sKey);
    return value.IsA<plString>() ? value.Get<plString>() : plString(sDefault);
  }

  const plVariantArray& GetArray(const plVariantDictionary& dict, plStringView sKey)
  {
    static const plVariantArray s_Empty;
    const plVariant& value = Get(dict, sKey);
    return value.IsA<plVariantArray>() ? value.Get<plVariantArray>() : s_Empty;
  }

  /// Builds a graph of Graphs.json. Clip names become the ids of the test clips ("PlasmaAudioTest:SampleClip:<name>").
  plResult BuildSample(const plVariantDictionary& json, plAudioGraphBuildDesc& out_graph)
  {
    out_graph = plAudioGraphBuildDesc();
    out_graph.m_bOneShot = GetFloat(json, "oneShot", 1.0f) >= 0.5f;
    out_graph.m_bStereo = GetFloat(json, "stereo", 0.0f) >= 0.5f;

    for (const plVariant& v : GetArray(json, "inputs"))
    {
      const plVariantDictionary& input = v.Get<plVariantDictionary>();
      plAudioGraphInputDesc& desc = out_graph.m_Inputs.ExpandAndGetRef();
      desc.m_sName = GetString(input, "name");
      desc.m_Type = InputType(GetString(input, "type", "Float"));
      desc.m_fDefault = GetFloat(input, "default", 0.0f);
      desc.m_fMin = GetFloat(input, "min", 0.0f);
      desc.m_fMax = GetFloat(input, "max", 1.0f);
    }

    plHashTable<plString, plUInt32> ids;
    for (const plVariant& v : GetArray(json, "nodes"))
    {
      const plVariantDictionary& node = v.Get<plVariantDictionary>();
      const plString sType = GetString(node, "type");
      const plString sId = GetString(node, "id");
      const plUInt32 uiType = plAudioGraphNodeRegistry::Find(sType);
      if (uiType == plInvalidIndex)
      {
        Report(plFmt("unknown node type '{}'", sType));
        return PL_FAILURE;
      }

      const plUInt32 uiNode = out_graph.AddNode(sType, sId);
      ids[sId] = uiNode;

      const plVariant* pValues = node.GetValue("values");
      if (pValues == nullptr)
        continue;

      const plAudioGraphNodeType& type = plAudioGraphNodeRegistry::Get(uiType);
      for (auto it = pValues->Get<plVariantDictionary>().GetIterator(); it.IsValid(); ++it)
      {
        const plUInt32 uiPin = type.FindInput(it.Key());
        if (uiPin == plInvalidIndex)
        {
          Report(plFmt("{} has no input '{}'", sType, it.Key()));
          return PL_FAILURE;
        }

        const plAudioGraphPinDef& pin = type.m_Inputs[uiPin];
        if (pin.m_Type == plAudioGraphPinType::Clip)
        {
          out_graph.m_Nodes[uiNode].SetConstant(it.Key(), plString(plStringBuilder("PlasmaAudioTest:SampleClip:", it.Value().ConvertTo<plString>())));
        }
        else if (pin.m_Type == plAudioGraphPinType::String)
        {
          // text, or the sample graph a Subgraph plays (by name)
          out_graph.m_Nodes[uiNode].SetConstant(it.Key(), it.Value().ConvertTo<plString>());
        }
        else if (pin.m_szEnum != nullptr && it.Value().IsA<plString>())
        {
          plHybridArray<plStringView, 8> names;
          plStringView(pin.m_szEnum).Split(false, names, "|");
          plInt32 iIndex = -1;
          for (plUInt32 i = 0; i < names.GetCount(); ++i)
          {
            if (names[i] == it.Value().Get<plString>())
              iIndex = static_cast<plInt32>(i);
          }
          if (iIndex < 0)
          {
            Report(plFmt("{} · {} has no choice '{}'", sType, it.Key(), it.Value().Get<plString>()));
            return PL_FAILURE;
          }
          out_graph.m_Nodes[uiNode].SetConstant(it.Key(), iIndex);
        }
        else
        {
          out_graph.m_Nodes[uiNode].SetConstant(it.Key(), static_cast<double>(ToFloat(it.Value())));
        }
      }
    }

    for (const plVariant& v : GetArray(json, "links"))
    {
      const plVariantArray& link = v.Get<plVariantArray>();
      plUInt32 uiFrom = 0, uiTo = 0;
      if (link.GetCount() != 4 || !ids.TryGetValue(link[0].ConvertTo<plString>(), uiFrom) || !ids.TryGetValue(link[2].ConvertTo<plString>(), uiTo))
      {
        Report("a link names an unknown node");
        return PL_FAILURE;
      }
      out_graph.Link(uiFrom, link[1].ConvertTo<plString>(), uiTo, link[3].ConvertTo<plString>());
    }

    return PL_SUCCESS;
  }
} // namespace

PL_CREATE_SIMPLE_TEST(AudioGraphNodes, Samples)
{
  // Graphs.json lives in the package's Samples folder; the test runs from <package>/Bin/Tests/<config>
  plStringBuilder sPath = plOSFile::GetApplicationDirectory();
  sPath.AppendPath("../../../Samples/AudioGraphDemo/Graphs.json");
  sPath.MakeCleanPath();

  plOSFile file;
  if (!PL_TEST_BOOL_MSG(file.Open(sPath, plFileOpenMode::Read).Succeeded(), "Graphs.json not found at %s", sPath.GetData()))
    return;
  plDynamicArray<plUInt8> bytes;
  file.ReadAll(bytes);
  file.Close();

  plRawMemoryStreamReader reader(bytes.GetData(), bytes.GetCount());
  plJSONReader json;
  if (!PL_TEST_BOOL(json.Parse(reader).Succeeded()))
    return;

  // test clips under the names the samples use: a thump, a 110 Hz and a 440 Hz tone
  auto makeClip = [](plStringView sName, plUInt32 uiFrames, float fFreq, bool bDecay)
  {
    plAudioClipResourceDescriptor clip;
    clip.m_Header.m_uiFrames = uiFrames;
    clip.m_Header.m_uiSampleRate = Rate;
    clip.m_Header.m_uiChannels = 1;
    clip.m_Pcm.SetCount(uiFrames);
    for (plUInt32 i = 0; i < uiFrames; ++i)
    {
      const float t = static_cast<float>(i) / Rate;
      const float fEnv = bDecay ? plMath::Exp(-t * 18.0f) : 1.0f;
      clip.m_Pcm[i] = static_cast<plInt16>(12000.0f * fEnv * plMath::Sin(plAngle::MakeFromRadian(2.0f * 3.14159265f * fFreq * t)));
    }
    plResourceManager::CreateResource<plAudioClipResource>(plStringBuilder("PlasmaAudioTest:SampleClip:", sName), std::move(clip));
  };
  makeClip("DoorBump", Rate / 3, 80.0f, true);
  makeClip("Hum110", Rate, 110.0f, false);
  makeClip("Tone440", Rate, 440.0f, false);

  const plVariantArray& graphs = GetArray(json.GetTopLevelObject(), "graphs");
  PL_TEST_INT(graphs.GetCount(), 6);

  // every sample by name: Subgraph nodes play other samples
  struct Samples
  {
    plHashTable<plString, plAudioGraphBuildDesc> m_Graphs;

    plResult Resolve(plStringView sGraph, plAudioGraphBuildDesc& out_graph)
    {
      const plAudioGraphBuildDesc* pGraph = m_Graphs.GetValue(sGraph);
      if (pGraph == nullptr)
        return PL_FAILURE;
      out_graph = *pGraph;
      return PL_SUCCESS;
    }
  } samples;

  for (const plVariant& v : graphs)
  {
    const plVariantDictionary& sample = v.Get<plVariantDictionary>();
    plAudioGraphBuildDesc graph;
    if (PL_TEST_BOOL_MSG(BuildSample(sample, graph).Succeeded(), "%s", GetString(sample, "name").GetData()))
      samples.m_Graphs[GetString(sample, "name")] = graph;
  }

  plUInt32 uiSubgraphs = 0;
  for (const plVariant& v : graphs)
  {
    const plVariantDictionary& sample = v.Get<plVariantDictionary>();
    const plString sName = GetString(sample, "name");
    const bool bHasEvent = !Get(sample, "event").IsA<bool>(); // "event": false = only played as a Subgraph

    const plAudioGraphBuildDesc* pBuild = samples.m_Graphs.GetValue(sName);
    if (pBuild == nullptr)
      continue;
    for (const auto& node : pBuild->m_Nodes)
      uiSubgraphs += (node.m_sType == plAudioGraphNodeRegistry::SubgraphNode) ? 1 : 0;

    plAudioGraphResourceDescriptor rd;
    plDynamicArray<plAudioGraphIssue> issues;
    const plResult res = plAudioGraphCompiler::Compile(*pBuild, rd.m_Desc, issues, plMakeDelegate(&Samples::Resolve, &samples), sName);
    for (const auto& issue : issues)
    {
      if (issue.m_bError)
        Report(plFmt("  error [{}] {}", issue.m_sNodeId, issue.m_sMessage));
    }
    if (!PL_TEST_BOOL_MSG(res.Succeeded(), "%s does not compile", sName.GetData()))
      continue;

    const plUInt32 uiOps = rd.m_Desc.m_Ops.GetCount();
    const float fCost = rd.m_Desc.m_fCost;
    const bool bOneShot = rd.m_Desc.m_bOneShot;
    plAudioGraphResourceHandle hGraph = plResourceManager::CreateResource<plAudioGraphResource>(plStringBuilder("PlasmaAudioTest:Sample:", sName), std::move(rd));
    plResourceLock<plAudioGraphResource> pGraph(hGraph, plResourceAcquireMode::BlockTillLoaded);

    plDynamicArray<float> samples;
    const plUInt32 uiFrames = Render(pGraph->GetDesc(), pGraph->GetClips(), 4 * Rate, samples);

    bool bFinite = true;
    for (float f : samples)
      bFinite &= plMath::IsFinite(f);
    const float fPeak = Peak(samples);

    Report(plFmt("Sample {}: {} ops, ~{} us/block, {} ({} frames), peak {}", sName, uiOps, plArgF(fCost, 1), bOneShot ? "one-shot" : "looping", uiFrames, plArgF(fPeak, 3)));

    PL_TEST_BOOL_MSG(bFinite, "%s renders NaN or Inf", sName.GetData());
    if (bHasEvent)
      PL_TEST_BOOL_MSG(fPeak > 0.02f, "%s is silent", sName.GetData());
    PL_TEST_BOOL_MSG(fPeak <= 1.0f, "%s clips", sName.GetData());
    if (bOneShot)
      PL_TEST_BOOL_MSG(uiFrames < 4 * Rate, "%s does not end", sName.GetData());
    else
      PL_TEST_INT(uiFrames, 4 * Rate);
  }

  // the samples show the next-tier nodes
  PL_TEST_BOOL(uiSubgraphs >= 1);
  for (const char* szType : {"Reverb", "Granular Player", "Pitch Shifter"})
  {
    bool bUsed = false;
    for (auto it = samples.m_Graphs.GetIterator(); it.IsValid(); ++it)
    {
      for (const auto& node : it.Value().m_Nodes)
        bUsed |= node.m_sType == szType;
    }
    PL_TEST_BOOL_MSG(bUsed, "no sample uses %s", szType);
  }
}
