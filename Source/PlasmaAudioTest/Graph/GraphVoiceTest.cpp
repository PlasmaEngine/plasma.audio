#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Foundation/Algorithm/HashingUtils.h>
#include <PlasmaAudioPlugin/Events/AudioAudition.h>
#include <PlasmaAudioPlugin/Graph/AudioGraphResource.h>
#include <PlasmaAudioPlugin/MiniAudioAtlData.h>
#include <PlasmaAudioTest/Harness/OfflineAudio.h>

// Audio Graphs played by audio events: the graph is a playlist entry, so it goes through the voice chain and the
// event's scheduling, parameters and markers.

PL_CREATE_SIMPLE_TEST_GROUP(GraphVoice);

namespace
{
  void Report(const plFormatString& text)
  {
    plStringBuilder sTmp;
    plTestFramework::Output(plTestOutput::Message, "%s", text.GetTextCStr(sTmp));
  }

  plAudioGraphResourceHandle CreateGraph(plStringView sId, const plAudioGraphBuildDesc& graph)
  {
    plAudioGraphResourceDescriptor rd;
    plDynamicArray<plAudioGraphIssue> issues;
    if (!PL_TEST_BOOL(plAudioGraphCompiler::Compile(graph, rd.m_Desc, issues).Succeeded()))
    {
      for (const auto& issue : issues)
        Report(plFmt("  {}", issue.m_sMessage));
    }
    return plResourceManager::CreateResource<plAudioGraphResource>(sId, std::move(rd));
  }

  /// An event with one instrument that plays the graph, unspatialized, no fades.
  plAudioEventResourceDescriptor MakeGraphEvent(plStringView sGraphId, plTime startDelay = plTime::MakeZero())
  {
    plAudioEventResourceDescriptor res;
    res.m_Desc.m_bSpatialize = false;
    res.m_Desc.m_StopFadeOut = plTime::MakeZero();
    plAudioEventInstrumentDesc& instrument = res.m_Desc.m_Instruments.ExpandAndGetRef();
    instrument.m_StartDelay = startDelay;
    plAudioEventPlaylistEntryDesc& entry = instrument.m_Playlist.ExpandAndGetRef();
    entry.m_sGraph = sGraphId;
    return res;
  }

  /// A constant graph: Float to Audio of fValue, or of the input "Level" when bInput.
  plAudioGraphBuildDesc MakeLevelGraph(float fValue, bool bInput)
  {
    plAudioGraphBuildDesc graph;
    graph.m_bOneShot = false;
    if (bInput)
    {
      plAudioGraphInputDesc& level = graph.m_Inputs.ExpandAndGetRef();
      level.m_sName = "Level";
      level.m_fDefault = 0.0f;
    }
    const plUInt32 uiIn = graph.AddNode("Graph Inputs");
    const plUInt32 uiConv = graph.AddNode("Float to Audio");
    const plUInt32 uiOut = graph.AddNode("Graph Outputs");
    graph.m_Nodes[uiConv].SetConstant("In", fValue);
    if (bInput)
      graph.Link(uiIn, "Level", uiConv, "In");
    graph.Link(uiConv, "Out", uiOut, "Out");
    return graph;
  }

  float Last(const plDynamicArray<float>& samples) { return samples.IsEmpty() ? 0.0f : samples.PeekBack(); }
} // namespace

PL_CREATE_SIMPLE_TEST(GraphVoice, StartsLikeAClip)
{
  // a graph entry starts on the same frame as an embedded sample with the same start delay
  plUInt32 uiSampleOnset = plInvalidIndex;
  plUInt32 uiGraphOnset = plInvalidIndex;

  {
    plOfflineAudioEngine engine;
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;
    plAudioEventResourceDescriptor res = plAudioTestUtils::MakeSingleInstrumentEvent(plAudioTestUtils::MakeDc(48000, 0.5f));
    res.m_Desc.m_Instruments[0].m_StartDelay = plTime::MakeFromMilliseconds(30);
    plAudioTestUtils::CreateEventResource("PlasmaAudioTest:GraphVoice_SampleRef", std::move(res));

    plPlasmaAudioEventData eventData;
    plPlasmaAudioEventManager manager;
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:GraphVoice_SampleRef", nullptr, &eventData, engine.GetBusGraph(), engine.GetEngine()));
    plDynamicArray<float> output;
    engine.RenderBlocks(20, &manager, &output);
    manager.StopAll(true);
    uiSampleOnset = plAudioTestUtils::FindFirstAbove(output, 0.01f);
  }

  {
    plOfflineAudioEngine engine;
    if (!PL_TEST_BOOL(engine.IsValid()))
      return;
    CreateGraph("PlasmaAudioTest:GraphVoice_Level", MakeLevelGraph(0.5f, false));
    plAudioTestUtils::CreateEventResource("PlasmaAudioTest:GraphVoice_GraphRef", MakeGraphEvent("PlasmaAudioTest:GraphVoice_Level", plTime::MakeFromMilliseconds(30)));

    plPlasmaAudioEventData eventData;
    plPlasmaAudioEventManager manager;
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:GraphVoice_GraphRef", nullptr, &eventData, engine.GetBusGraph(), engine.GetEngine()));
    plDynamicArray<float> output;
    engine.RenderBlocks(20, &manager, &output);
    PL_TEST_INT(manager.GetRealVoiceCount(), 1);
    manager.StopAll(true);
    uiGraphOnset = plAudioTestUtils::FindFirstAbove(output, 0.01f);
  }

  Report(plFmt("StartsLikeAClip: sample onset {}, graph onset {}", uiSampleOnset, uiGraphOnset));
  PL_TEST_BOOL(uiSampleOnset != plInvalidIndex);
  PL_TEST_INT(uiGraphOnset, uiSampleOnset);
}

PL_CREATE_SIMPLE_TEST(GraphVoice, InputsFollowParameters)
{
  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  CreateGraph("PlasmaAudioTest:GraphVoice_Input", MakeLevelGraph(0.0f, true));

  // event A has a parameter "Level"; event B has none and follows the global parameter "Level"
  plAudioEventResourceDescriptor resA = MakeGraphEvent("PlasmaAudioTest:GraphVoice_Input");
  plAudioEventParameterDesc& param = resA.m_Desc.m_Parameters.ExpandAndGetRef();
  param.m_sName = "Level";
  param.m_fMin = 0.0f;
  param.m_fMax = 1.0f;
  param.m_fDefault = 0.2f;
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:GraphVoice_InputA", std::move(resA));
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:GraphVoice_InputB", MakeGraphEvent("PlasmaAudioTest:GraphVoice_Input"));

  float fDefault = 0.0f, fSet = 0.0f, fGlobal = 0.0f, fNoBinding = 0.0f;

  {
    plPlasmaAudioEventData eventData;
    plPlasmaAudioEventManager manager;
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:GraphVoice_InputA", nullptr, &eventData, engine.GetBusGraph(), engine.GetEngine()));
    plDynamicArray<float> output;
    engine.RenderBlocks(20, &manager, &output);
    fDefault = Last(output);
    manager.SetEventParameter(nullptr, "Level", 0.8f);
    engine.RenderBlocks(20, &manager, &output);
    fSet = Last(output);
    manager.StopAll(true);
    engine.RenderBlocks(2, &manager, nullptr);
  }

  {
    plPlasmaAudioEventData eventData;
    plPlasmaAudioEventManager manager;
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:GraphVoice_InputB", nullptr, &eventData, engine.GetBusGraph(), engine.GetEngine()));
    plDynamicArray<float> output;
    engine.RenderBlocks(20, &manager, &output);
    fNoBinding = Last(output);

    plHashTable<plUInt64, float> globals;
    globals[plHashingUtils::StringHash("Level")] = 0.6f;
    manager.SetGlobalParameters(globals);
    engine.RenderBlocks(20, &manager, &output);
    fGlobal = Last(output);
    manager.StopAll(true);
  }

  Report(plFmt("InputsFollowParameters: default {}, set {}, no binding {}, global {}", fDefault, fSet, fNoBinding, fGlobal));
  PL_TEST_BOOL(fDefault > 0.05f);
  PL_TEST_FLOAT(fSet / fDefault, 4.0f, 0.01f);
  PL_TEST_FLOAT(fNoBinding, 0.0f, 1e-6f);
  PL_TEST_FLOAT(fGlobal / fDefault, 3.0f, 0.01f);
}

PL_CREATE_SIMPLE_TEST(GraphVoice, TriggerFromGame)
{
  // setting an event parameter named like a graph trigger input fires it, one look-ahead span later, on its frame
  plAudioGraphBuildDesc graph;
  graph.m_bOneShot = false;
  plAudioGraphInputDesc& hit = graph.m_Inputs.ExpandAndGetRef();
  hit.m_sName = "Hit";
  hit.m_Type = plAudioGraphPinType::Trigger;
  const plUInt32 uiIn = graph.AddNode("Graph Inputs");
  const plUInt32 uiEnv = graph.AddNode("ADSR Envelope");
  const plUInt32 uiOut = graph.AddNode("Graph Outputs");
  graph.m_Nodes[uiEnv].SetConstant("A", 0.0f);
  graph.m_Nodes[uiEnv].SetConstant("S", 1.0f);
  graph.Link(uiIn, "Hit", uiEnv, "Attack");
  graph.Link(uiEnv, "Envelope", uiOut, "Out");
  CreateGraph("PlasmaAudioTest:GraphVoice_Trigger", graph);
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:GraphVoice_TriggerEvent", MakeGraphEvent("PlasmaAudioTest:GraphVoice_Trigger"));

  // plays the event, hits it after uiBlocks blocks plus uiExtraFrames frames; returns the hit frame and where it sounds
  auto measure = [&](plUInt32 uiBlocks, plUInt32 uiExtraFrames, ma_uint64& out_uiSetAt, plUInt32& out_uiOnset)
  {
    plOfflineAudioEngine engine2;
    if (!PL_TEST_BOOL(engine2.IsValid()))
      return;

    plPlasmaAudioEventData eventData;
    plPlasmaAudioEventManager manager;
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:GraphVoice_TriggerEvent", nullptr, &eventData, engine2.GetBusGraph(), engine2.GetEngine()));

    plDynamicArray<float> output;
    engine2.RenderBlocks(uiBlocks, &manager, &output);
    if (uiExtraFrames > 0)
      engine2.Render(uiExtraFrames, &output);
    PL_TEST_INT(plAudioTestUtils::FindFirstAbove(output, 0.25f), plInvalidIndex);

    out_uiSetAt = engine2.GetTime();
    manager.SetEventParameter(nullptr, "Hit", 1.0f);
    engine2.RenderBlocks(10, &manager, &output);
    manager.StopAll(true);
    out_uiOnset = plAudioTestUtils::FindFirstAbove(output, 0.25f);
  };

  ma_uint64 uiSetAt = 0, uiSetAt2 = 0;
  plUInt32 uiOnset = 0, uiOnset2 = 0;
  measure(10, 0, uiSetAt, uiOnset);
  measure(17, 13, uiSetAt2, uiOnset2);

  // the voice chain itself (the sound's resampler) delays every voice by the same frames as a clip voice
  Report(plFmt("TriggerFromGame: set at {} -> sounds at {}; set at {} -> sounds at {} (look-ahead {})", uiSetAt, uiOnset, uiSetAt2, uiOnset2, plOfflineAudioEngine::LookAheadFrames));
  const plInt64 iLatency = static_cast<plInt64>(uiOnset) - static_cast<plInt64>(uiSetAt + plOfflineAudioEngine::LookAheadFrames);
  PL_TEST_BOOL(iLatency >= 0 && iLatency <= 2);
  PL_TEST_INT(static_cast<plInt64>(uiOnset2) - static_cast<plInt64>(uiSetAt2 + plOfflineAudioEngine::LookAheadFrames), iLatency);
}

PL_CREATE_SIMPLE_TEST(GraphVoice, PreviewGainAndCeiling)
{
  // the editor preview's safety limiter: a graph that plays a DC of 2.0 comes out at -1 dBFS
  {
    plAudioGraphBuildDesc graph = MakeLevelGraph(2.0f, false);
    plAudioGraphDesc desc;
    plDynamicArray<plAudioGraphIssue> issues;
    if (!PL_TEST_BOOL(plAudioGraphCompiler::Compile(graph, desc, issues).Succeeded()))
      return;

    plAudioGraphInstance instance;
    PL_TEST_RESULT(instance.Init(desc, {}, nullptr, 48000, 1));
    instance.SetOutputCeiling(0.891251f);

    plDynamicArray<float> samples;
    samples.SetCount(4800);
    instance.Render(samples.GetData(), 4800);
    float fPeak = 0.0f;
    for (float f : samples)
      fPeak = plMath::Max(fPeak, plMath::Abs(f));

    Report(plFmt("PreviewGainAndCeiling: a DC of 2.0 through the -1 dBFS ceiling peaks at {}", fPeak));
    PL_TEST_BOOL(fPeak <= 0.8913f && fPeak > 0.88f);
  }

  // the preview volume: the audition's entity plays at the preview gain (-12 dB = 0.25), every voice on it
  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  CreateGraph("PlasmaAudioTest:GraphVoice_PreviewLevel", MakeLevelGraph(0.5f, false));
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:GraphVoice_PreviewEvent", MakeGraphEvent("PlasmaAudioTest:GraphVoice_PreviewLevel"));

  auto measure = [&](float fGain) -> float
  {
    plPlasmaAudioEntityData entity(0xA0D17100000000AAull, true);
    plAudioAudition::ApplyPreviewGain(entity, fGain);

    plPlasmaAudioEventData eventData;
    plPlasmaAudioEventManager manager;
    PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:GraphVoice_PreviewEvent", &entity, &eventData, engine.GetBusGraph(), engine.GetEngine()));
    plDynamicArray<float> output;
    engine.RenderBlocks(20, &manager, &output);
    manager.StopAll(true);
    engine.RenderBlocks(2, &manager, nullptr);
    return Last(output);
  };

  const float fFull = measure(1.0f);
  const float fPreview = measure(0.25f);
  const float fMuted = measure(0.0f);

  Report(plFmt("PreviewGainAndCeiling: full {}, preview at -12 dB {}, muted {}", fFull, fPreview, fMuted));
  PL_TEST_BOOL(fFull > 0.1f);
  PL_TEST_FLOAT(fPreview / fFull, 0.25f, 0.01f);
  PL_TEST_FLOAT(fMuted, 0.0f, 1e-6f);
}

PL_CREATE_SIMPLE_TEST(GraphVoice, EventsAndOneShotEnd)
{
  // On Play -> Graph Event "Step"; a one-shot ADSR ends the voice; the instance finishes
  plOfflineAudioEngine engine;
  if (!PL_TEST_BOOL(engine.IsValid()))
    return;

  plAudioGraphBuildDesc graph;
  graph.m_bOneShot = true;
  const plUInt32 uiIn = graph.AddNode("Graph Inputs");
  const plUInt32 uiOsc = graph.AddNode("Oscillator");
  const plUInt32 uiEnv = graph.AddNode("ADSR Envelope");
  const plUInt32 uiMul = graph.AddNode("Multiply (Audio)");
  const plUInt32 uiEvent = graph.AddNode("Graph Event");
  const plUInt32 uiOut = graph.AddNode("Graph Outputs");
  graph.m_Nodes[uiEnv].SetConstant("D", 0.05f);
  graph.m_Nodes[uiEnv].SetConstant("S", 0.0f);
  graph.m_Nodes[uiEvent].SetConstant("Name", plString("Step"));
  graph.Link(uiIn, "On Play", uiEnv, "Attack");
  graph.Link(uiIn, "On Play", uiEvent, "In");
  graph.Link(uiOsc, "Audio", uiMul, "A");
  graph.Link(uiEnv, "Envelope", uiMul, "B");
  graph.Link(uiMul, "Out", uiOut, "Out");
  graph.Link(uiEnv, "On Done", uiOut, "On Finished");
  CreateGraph("PlasmaAudioTest:GraphVoice_OneShot", graph);
  plAudioTestUtils::CreateEventResource("PlasmaAudioTest:GraphVoice_OneShotEvent", MakeGraphEvent("PlasmaAudioTest:GraphVoice_OneShot"));

  plPlasmaAudioEventData eventData;
  plPlasmaAudioEventManager manager;
  PL_TEST_RESULT(manager.ActivateEvent("PlasmaAudioTest:GraphVoice_OneShotEvent", nullptr, &eventData, engine.GetBusGraph(), engine.GetEngine()));

  plDynamicArray<float> output;
  engine.RenderBlocks(10, &manager, &output);
  plDynamicArray<plString> markers;
  manager.TakeMarkers(&eventData, markers);

  engine.RenderBlocks(30, &manager, &output);

  Report(plFmt("EventsAndOneShotEnd: {} markers, instances left {}", markers.GetCount(), manager.GetInstanceCount()));
  PL_TEST_BOOL(markers.Contains("Step"));
  PL_TEST_BOOL(plAudioTestUtils::FindFirstAbove(output, 0.1f) != plInvalidIndex);
  PL_TEST_INT(manager.GetInstanceCount(), 0);
  PL_TEST_FLOAT(Last(output), 0.0f, 1e-6f);
}
