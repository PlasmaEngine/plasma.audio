#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Core/ResourceManager/ResourceManager.h>
#include <PlasmaAudioPlugin/Graph/AudioGraphResource.h>

PL_CREATE_SIMPLE_TEST_GROUP(AudioGraph);

namespace
{
  constexpr plUInt32 Rate = 48000;

  void Report(const plFormatString& text)
  {
    plStringBuilder sTmp;
    plTestFramework::Output(plTestOutput::Message, "%s", text.GetTextCStr(sTmp));
  }

  plResult CompileGraph(const plAudioGraphBuildDesc& graph, plAudioGraphDesc& out_desc, bool bExpectSuccess = true)
  {
    plDynamicArray<plAudioGraphIssue> issues;
    const plResult res = plAudioGraphCompiler::Compile(graph, out_desc, issues);
    for (const auto& issue : issues)
    {
      Report(plFmt("  {} [{}] {}", issue.m_bError ? "error" : "warning", issue.m_sNodeId, issue.m_sMessage));
    }
    if (bExpectSuccess)
      PL_TEST_BOOL(res.Succeeded());
    return res;
  }

  /// Renders uiFrames frames of a mono graph into out_samples, uiChunk frames per call (as the device would).
  plUInt32 RenderAll(plAudioGraphInstance& ref_instance, plUInt32 uiFrames, plDynamicArray<float>& out_samples, plUInt32 uiChunk = 480)
  {
    out_samples.SetCount(uiFrames * ref_instance.GetChannels());
    plUInt32 uiDone = 0;
    while (uiDone < uiFrames)
    {
      const plUInt32 uiAsk = plMath::Min(uiChunk, uiFrames - uiDone);
      const plUInt32 uiGot = ref_instance.Render(out_samples.GetData() + uiDone * ref_instance.GetChannels(), uiAsk);
      uiDone += uiGot;
      if (uiGot < uiAsk)
        break;
    }
    out_samples.SetCount(uiDone * ref_instance.GetChannels());
    return uiDone;
  }

  plUInt32 FirstAbove(const plDynamicArray<float>& samples, float fThreshold)
  {
    for (plUInt32 i = 0; i < samples.GetCount(); ++i)
    {
      if (plMath::Abs(samples[i]) > fThreshold)
        return i;
    }
    return plInvalidIndex;
  }

  /// Graph Inputs (with a trigger input "Hit") -> ADSR (attack only) -> Graph Outputs; the envelope is the output.
  plAudioGraphBuildDesc MakeEnvelopeGraph(plStringView sTriggerSource)
  {
    plAudioGraphBuildDesc graph;
    graph.m_bOneShot = false;
    plAudioGraphInputDesc& hit = graph.m_Inputs.ExpandAndGetRef();
    hit.m_sName = "Hit";
    hit.m_Type = plAudioGraphPinType::Trigger;

    const plUInt32 uiIn = graph.AddNode("Graph Inputs", "in");
    const plUInt32 uiEnv = graph.AddNode("ADSR Envelope", "env");
    const plUInt32 uiOut = graph.AddNode("Graph Outputs", "out");
    graph.m_Nodes[uiEnv].SetConstant("A", 0.0f);
    graph.m_Nodes[uiEnv].SetConstant("S", 1.0f);
    graph.Link(uiIn, sTriggerSource, uiEnv, "Attack");
    graph.Link(uiEnv, "Envelope", uiOut, "Out");
    return graph;
  }
} // namespace

PL_CREATE_SIMPLE_TEST(AudioGraph, NodeRegistry)
{
  // every node type has a unique name, and every typed pin a name
  PL_TEST_BOOL(plAudioGraphNodeRegistry::GetCount() >= 27);
  for (plUInt32 i = 0; i < plAudioGraphNodeRegistry::GetCount(); ++i)
  {
    const plAudioGraphNodeType& type = plAudioGraphNodeRegistry::Get(i);
    PL_TEST_BOOL(plAudioGraphNodeRegistry::Find(type.m_szName) == i);
    for (const auto& pin : type.m_Inputs)
      PL_TEST_BOOL(pin.m_szName != nullptr);
    for (const auto& pin : type.m_Outputs)
      PL_TEST_BOOL(pin.m_szName != nullptr);
  }
}

PL_CREATE_SIMPLE_TEST(AudioGraph, CompileErrors)
{
  plAudioGraphDesc desc;

  // no outputs node
  {
    plAudioGraphBuildDesc graph;
    graph.AddNode("Oscillator");
    PL_TEST_BOOL(CompileGraph(graph, desc, false).Failed());
  }

  // Out not connected
  {
    plAudioGraphBuildDesc graph;
    graph.AddNode("Graph Outputs");
    PL_TEST_BOOL(CompileGraph(graph, desc, false).Failed());
  }

  // a loop
  {
    plAudioGraphBuildDesc graph;
    const plUInt32 a = graph.AddNode("Gain", "a");
    const plUInt32 b = graph.AddNode("Gain", "b");
    const plUInt32 out = graph.AddNode("Graph Outputs");
    graph.Link(a, "Out", b, "In");
    graph.Link(b, "Out", a, "In");
    graph.Link(b, "Out", out, "Out");
    PL_TEST_BOOL(CompileGraph(graph, desc, false).Failed());
  }

  // two audio wires into one input
  {
    plAudioGraphBuildDesc graph;
    const plUInt32 a = graph.AddNode("Oscillator");
    const plUInt32 b = graph.AddNode("Noise");
    const plUInt32 out = graph.AddNode("Graph Outputs");
    graph.Link(a, "Audio", out, "Out");
    graph.Link(b, "Audio", out, "Out");
    PL_TEST_BOOL(CompileGraph(graph, desc, false).Failed());
  }

  // a Float into an Audio input
  {
    plAudioGraphBuildDesc graph;
    const plUInt32 a = graph.AddNode("Map Range");
    const plUInt32 out = graph.AddNode("Graph Outputs");
    graph.Link(a, "Out", out, "Out");
    PL_TEST_BOOL(CompileGraph(graph, desc, false).Failed());
  }
}

PL_CREATE_SIMPLE_TEST(AudioGraph, BufferReuse)
{
  // a chain of six audio nodes needs two buffers (one in, one out), not six
  plAudioGraphBuildDesc graph;
  graph.m_bOneShot = false;
  plUInt32 uiPrev = graph.AddNode("Oscillator");
  for (plUInt32 i = 0; i < 5; ++i)
  {
    const plUInt32 uiGain = graph.AddNode("Gain");
    graph.Link(uiPrev, (i == 0) ? "Audio" : "Out", uiGain, "In");
    uiPrev = uiGain;
  }
  const plUInt32 uiOut = graph.AddNode("Graph Outputs");
  graph.Link(uiPrev, "Out", uiOut, "Out");

  plAudioGraphDesc desc;
  if (CompileGraph(graph, desc).Failed())
    return;

  Report(plFmt("BufferReuse: {} ops, {} audio slots, peak {} buffers", desc.m_Ops.GetCount(), desc.m_uiAudioSlots, desc.m_uiPeakAudioBuffers));
  PL_TEST_INT(desc.m_Ops.GetCount(), 6);
  PL_TEST_INT(desc.m_uiPeakAudioBuffers, 2);
  PL_TEST_BOOL(desc.m_uiAudioSlots <= 4); // silence + discard + 2
}

PL_CREATE_SIMPLE_TEST(AudioGraph, OscillatorFrequency)
{
  plAudioGraphBuildDesc graph;
  graph.m_bOneShot = false;
  const plUInt32 uiOsc = graph.AddNode("Oscillator");
  graph.m_Nodes[uiOsc].SetConstant("Frequency", 1000.0f);
  const plUInt32 uiOut = graph.AddNode("Graph Outputs");
  graph.Link(uiOsc, "Audio", uiOut, "Out");

  plAudioGraphDesc desc;
  if (CompileGraph(graph, desc).Failed())
    return;

  plAudioGraphInstance instance;
  PL_TEST_RESULT(instance.Init(desc, {}, nullptr, Rate, 1));

  plDynamicArray<float> samples;
  PL_TEST_INT(RenderAll(instance, Rate, samples), Rate);

  plUInt32 uiCrossings = 0;
  for (plUInt32 i = 1; i < samples.GetCount(); ++i)
  {
    if (samples[i - 1] < 0.0f && samples[i] >= 0.0f)
      ++uiCrossings;
  }

  Report(plFmt("OscillatorFrequency: {} rising zero crossings in 1 s", uiCrossings));
  PL_TEST_BOOL(uiCrossings >= 999 && uiCrossings <= 1001);
}

PL_CREATE_SIMPLE_TEST(AudioGraph, TriggerExactFrame)
{
  // a trigger stamped at graph frame F starts the envelope on frame F, inside a block and across block edges
  for (plUInt64 uiFrame : {plUInt64(0), plUInt64(100), plUInt64(255), plUInt64(256), plUInt64(1000), plUInt64(4801)})
  {
    plAudioGraphDesc desc;
    if (CompileGraph(MakeEnvelopeGraph("Hit"), desc).Failed())
      return;

    plAudioGraphInstance instance;
    PL_TEST_RESULT(instance.Init(desc, {}, nullptr, Rate, 1));
    PL_TEST_BOOL(instance.FireTrigger(desc.FindInput("Hit"), uiFrame));

    plDynamicArray<float> samples;
    RenderAll(instance, 8000, samples, 333);

    PL_TEST_INT(FirstAbove(samples, 0.5f), static_cast<plUInt32>(uiFrame));
  }
}

PL_CREATE_SIMPLE_TEST(AudioGraph, OnPlayAndTriggerDelay)
{
  // On Play fires on frame 0; a Trigger Delay of 0.01 s moves it to frame 480
  plAudioGraphBuildDesc graph = MakeEnvelopeGraph("On Play");
  {
    plAudioGraphDesc desc;
    if (CompileGraph(graph, desc).Failed())
      return;
    plAudioGraphInstance instance;
    PL_TEST_RESULT(instance.Init(desc, {}, nullptr, Rate, 1));
    plDynamicArray<float> samples;
    RenderAll(instance, 2000, samples);
    PL_TEST_INT(FirstAbove(samples, 0.5f), 0);
  }

  // insert the delay between the inputs and the envelope
  graph.m_Links.Clear();
  const plUInt32 uiDelay = graph.AddNode("Trigger Delay");
  graph.m_Nodes[uiDelay].SetConstant("Delay", 0.01f);
  graph.Link(0, "On Play", uiDelay, "In");
  graph.Link(uiDelay, "Out", 1, "Attack");
  graph.Link(1, "Envelope", 2, "Out");

  plAudioGraphDesc desc;
  if (CompileGraph(graph, desc).Failed())
    return;
  plAudioGraphInstance instance;
  PL_TEST_RESULT(instance.Init(desc, {}, nullptr, Rate, 1));
  plDynamicArray<float> samples;
  RenderAll(instance, 2000, samples);
  PL_TEST_INT(FirstAbove(samples, 0.5f), 480);
}

PL_CREATE_SIMPLE_TEST(AudioGraph, OneShotFinishes)
{
  // On Play -> ADSR (S = 0, so it ends after the decay) -> On Done -> On Finished
  plAudioGraphBuildDesc graph;
  graph.m_bOneShot = true;
  const plUInt32 uiIn = graph.AddNode("Graph Inputs");
  const plUInt32 uiOsc = graph.AddNode("Oscillator");
  const plUInt32 uiEnv = graph.AddNode("ADSR Envelope");
  const plUInt32 uiMul = graph.AddNode("Multiply (Audio)");
  const plUInt32 uiOut = graph.AddNode("Graph Outputs");
  graph.m_Nodes[uiEnv].SetConstant("A", 0.001f);
  graph.m_Nodes[uiEnv].SetConstant("D", 0.1f);
  graph.m_Nodes[uiEnv].SetConstant("S", 0.0f);
  graph.Link(uiIn, "On Play", uiEnv, "Attack");
  graph.Link(uiOsc, "Audio", uiMul, "A");
  graph.Link(uiEnv, "Envelope", uiMul, "B");
  graph.Link(uiMul, "Out", uiOut, "Out");
  graph.Link(uiEnv, "On Done", uiOut, "On Finished");

  plAudioGraphDesc desc;
  if (CompileGraph(graph, desc).Failed())
    return;

  plAudioGraphInstance instance;
  PL_TEST_RESULT(instance.Init(desc, {}, nullptr, Rate, 1));

  plDynamicArray<float> samples;
  const plUInt32 uiFrames = RenderAll(instance, Rate, samples);

  // attack 48 frames + decay 4800 frames
  Report(plFmt("OneShotFinishes: ended after {} frames", uiFrames));
  PL_TEST_BOOL(uiFrames >= 4840 && uiFrames <= 4860);
  PL_TEST_BOOL(instance.IsFinished());

  plAudioGraphInstance::Output output;
  bool bFinished = false;
  while (instance.PopOutput(output))
    bFinished |= output.m_Kind == plAudioGraphInstance::Output::Kind::Finished;
  PL_TEST_BOOL(bFinished);
}

PL_CREATE_SIMPLE_TEST(AudioGraph, SilenceTimeout)
{
  // a one-shot graph without On Finished ends after two seconds of silence
  plAudioGraphBuildDesc graph;
  graph.m_bOneShot = true;
  const plUInt32 uiIn = graph.AddNode("Graph Inputs");
  const plUInt32 uiEnv = graph.AddNode("ADSR Envelope");
  const plUInt32 uiOut = graph.AddNode("Graph Outputs");
  graph.m_Nodes[uiEnv].SetConstant("S", 0.0f);
  graph.m_Nodes[uiEnv].SetConstant("D", 0.1f);
  graph.Link(uiIn, "On Play", uiEnv, "Attack");
  graph.Link(uiEnv, "Envelope", uiOut, "Out");

  plAudioGraphDesc desc;
  if (CompileGraph(graph, desc).Failed())
    return;

  plAudioGraphInstance instance;
  PL_TEST_RESULT(instance.Init(desc, {}, nullptr, Rate, 1));
  plDynamicArray<float> samples;
  const plUInt32 uiFrames = RenderAll(instance, 4 * Rate, samples);
  PL_TEST_BOOL(uiFrames > 2 * Rate && uiFrames < 2 * Rate + 6000);
}

PL_CREATE_SIMPLE_TEST(AudioGraph, Deterministic)
{
  plAudioGraphBuildDesc graph;
  graph.m_bOneShot = false;
  const plUInt32 uiNoise = graph.AddNode("Noise");
  const plUInt32 uiFilter = graph.AddNode("Filter");
  const plUInt32 uiDelay = graph.AddNode("Delay");
  const plUInt32 uiOut = graph.AddNode("Graph Outputs");
  graph.Link(uiNoise, "Audio", uiFilter, "In");
  graph.Link(uiFilter, "Out", uiDelay, "In");
  graph.Link(uiDelay, "Out", uiOut, "Out");

  plAudioGraphDesc desc;
  if (CompileGraph(graph, desc).Failed())
    return;

  plDynamicArray<float> a, b;
  {
    plAudioGraphInstance instance;
    PL_TEST_RESULT(instance.Init(desc, {}, nullptr, Rate, 42));
    RenderAll(instance, 20000, a, 480);
  }
  {
    plAudioGraphInstance instance;
    PL_TEST_RESULT(instance.Init(desc, {}, nullptr, Rate, 42));
    RenderAll(instance, 20000, b, 97);
  }

  PL_TEST_INT(a.GetCount(), b.GetCount());
  bool bSame = true;
  for (plUInt32 i = 0; i < a.GetCount() && i < b.GetCount(); ++i)
    bSame &= a[i] == b[i];
  PL_TEST_BOOL(bSame);

  // and it is not silent or broken
  float fPeak = 0.0f;
  bool bFinite = true;
  for (float f : a)
  {
    fPeak = plMath::Max(fPeak, plMath::Abs(f));
    bFinite &= plMath::IsFinite(f);
  }
  PL_TEST_BOOL(bFinite);
  PL_TEST_BOOL(fPeak > 0.01f && fPeak < 4.0f);
}

PL_CREATE_SIMPLE_TEST(AudioGraph, RenderDoesNotAllocate)
{
  // every node that needs no clip, wired into one graph; rendering it (with live values on) allocates nothing
  plAudioGraphBuildDesc graph;
  graph.m_bOneShot = false;
  plAudioGraphInputDesc& hit = graph.m_Inputs.ExpandAndGetRef();
  hit.m_sName = "Hit";
  hit.m_Type = plAudioGraphPinType::Trigger;

  const plUInt32 uiIn = graph.AddNode("Graph Inputs");
  const plUInt32 uiRepeat = graph.AddNode("Trigger Repeat");
  const plUInt32 uiDelayT = graph.AddNode("Trigger Delay");
  const plUInt32 uiRandomT = graph.AddNode("Trigger Random");
  const plUInt32 uiCounter = graph.AddNode("Trigger Counter");
  const plUInt32 uiAny = graph.AddNode("Trigger Any");
  const plUInt32 uiRnd = graph.AddNode("Random Float");
  const plUInt32 uiMap = graph.AddNode("Map Range");
  const plUInt32 uiSmooth = graph.AddNode("Smooth");
  const plUInt32 uiMulF = graph.AddNode("Multiply (Float)");
  const plUInt32 uiAddF = graph.AddNode("Add (Float)");
  const plUInt32 uiOsc = graph.AddNode("Oscillator");
  const plUInt32 uiNoise = graph.AddNode("Noise");
  const plUInt32 uiAd = graph.AddNode("AD Envelope");
  const plUInt32 uiAdsr = graph.AddNode("ADSR Envelope");
  const plUInt32 uiFilter = graph.AddNode("Filter");
  const plUInt32 uiDelay = graph.AddNode("Delay");
  const plUInt32 uiMix = graph.AddNode("Mixer");
  const plUInt32 uiGain = graph.AddNode("Gain");
  const plUInt32 uiMul = graph.AddNode("Multiply (Audio)");
  const plUInt32 uiF2A = graph.AddNode("Float to Audio");
  const plUInt32 uiPan = graph.AddNode("Pan");
  const plUInt32 uiEvent = graph.AddNode("Graph Event");
  const plUInt32 uiOut = graph.AddNode("Graph Outputs");
  graph.m_bStereo = true;

  graph.m_Nodes[uiRepeat].SetConstant("Period", 0.05f);
  graph.Link(uiIn, "On Play", uiRepeat, "Start");
  graph.Link(uiRepeat, "Out", uiDelayT, "In");
  graph.Link(uiDelayT, "Out", uiRandomT, "In");
  graph.Link(uiRandomT, "Out", uiCounter, "In");
  graph.Link(uiCounter, "Out", uiAny, "In 1");
  graph.Link(uiIn, "Hit", uiAny, "In 2");
  graph.Link(uiAny, "Out", uiRnd, "Next");
  graph.Link(uiRnd, "Value", uiMap, "Value");
  graph.Link(uiMap, "Out", uiSmooth, "In");
  graph.Link(uiSmooth, "Out", uiMulF, "A");
  graph.Link(uiMulF, "Out", uiAddF, "A");
  graph.Link(uiAddF, "Out", uiOsc, "Frequency");
  graph.Link(uiRepeat, "Out", uiAd, "Trigger");
  graph.Link(uiRepeat, "Out", uiAdsr, "Attack");
  graph.Link(uiAd, "On Done", uiAdsr, "Release");
  graph.Link(uiOsc, "Audio", uiMix, "In 1");
  graph.Link(uiNoise, "Audio", uiMix, "In 2");
  graph.Link(uiAd, "Envelope", uiMix, "Gain 2");
  graph.Link(uiMix, "Out", uiFilter, "In");
  graph.Link(uiFilter, "Out", uiDelay, "In");
  graph.Link(uiDelay, "Out", uiGain, "In");
  graph.Link(uiGain, "Out", uiMul, "A");
  graph.Link(uiAdsr, "Envelope", uiMul, "B");
  graph.Link(uiMul, "Out", uiPan, "In");
  graph.Link(uiAd, "Envelope", uiF2A, "In");
  graph.Link(uiCounter, "Out", uiEvent, "In");
  graph.Link(uiPan, "Left", uiOut, "Out");
  graph.Link(uiPan, "Right", uiOut, "Out R");
  graph.m_Nodes[uiMap].SetConstant("Out Min", 100.0f);
  graph.m_Nodes[uiMap].SetConstant("Out Max", 800.0f);

  plAudioGraphDesc desc;
  if (CompileGraph(graph, desc).Failed())
    return;

  plAudioGraphInstance instance;
  PL_TEST_RESULT(instance.Init(desc, {}, nullptr, Rate, 7));
  instance.EnableProbes(true);

  plDynamicArray<float> buffer;
  buffer.SetCount(2 * 480);

  // warm up, then measure
  instance.Render(buffer.GetData(), 480);
  const plUInt64 uiDefaultBefore = plFoundation::GetDefaultAllocator()->GetStats().m_uiNumAllocations;
  const plUInt64 uiAlignedBefore = plFoundation::GetAlignedAllocator()->GetStats().m_uiNumAllocations;

  float fPeak = 0.0f;
  bool bFinite = true;
  for (plUInt32 i = 0; i < 200; ++i)
  {
    instance.Render(buffer.GetData(), 480);
    if (i == 50)
      instance.FireTrigger(desc.FindInput("Hit"), instance.GetRenderedFrames() + 100);
    for (float f : buffer)
    {
      fPeak = plMath::Max(fPeak, plMath::Abs(f));
      bFinite &= plMath::IsFinite(f);
    }
  }

  const plUInt64 uiAligned = plFoundation::GetAlignedAllocator()->GetStats().m_uiNumAllocations - uiAlignedBefore;
  const plUInt64 uiDefault = plFoundation::GetDefaultAllocator()->GetStats().m_uiNumAllocations - uiDefaultBefore;
  Report(plFmt("RenderDoesNotAllocate: {} ops, peak {}, aligned allocations {}, default allocations {} (background threads count there too)", desc.m_Ops.GetCount(), fPeak, uiAligned, uiDefault));

  PL_TEST_BOOL(bFinite);
  PL_TEST_BOOL(fPeak > 0.001f);
  PL_TEST_INT(uiAligned, 0);
  PL_TEST_BOOL(uiDefault < 50); // the render itself makes none; the bound only allows for other threads

  plAudioGraphInstance::Output output;
  plUInt32 uiEvents = 0;
  while (instance.PopOutput(output))
    uiEvents += output.m_Kind == plAudioGraphInstance::Output::Kind::Event ? 1 : 0;
  PL_TEST_BOOL(uiEvents > 0);
}

PL_CREATE_SIMPLE_TEST(AudioGraph, ClipPlayer)
{
  // a clip of 4800 frames of 0.5 (16 bit PCM at 48 kHz, mono)
  {
    plAudioClipResourceDescriptor clip;
    clip.m_Header.m_uiFrames = 4800;
    clip.m_Header.m_uiSampleRate = Rate;
    clip.m_Header.m_uiChannels = 1;
    clip.m_Pcm.SetCount(4800);
    for (plInt16& sample : clip.m_Pcm)
      sample = 16384;
    plResourceManager::CreateResource<plAudioClipResource>("PlasmaAudioTest:GraphClip", std::move(clip));
  }

  // On Play -> Clip Player -> Out, its On Finished ends the graph
  auto run = [&](plStringView sId, float fPitch, bool bLoop, plUInt32 uiFrames, plDynamicArray<float>& out_samples, plUInt32& out_uiLooped, plDynamicArray<plUInt32>& out_problems)
  {
    plAudioGraphBuildDesc graph;
    graph.m_bOneShot = true;
    const plUInt32 uiIn = graph.AddNode("Graph Inputs");
    const plUInt32 uiPlayer = graph.AddNode("Clip Player", "player");
    const plUInt32 uiOut = graph.AddNode("Graph Outputs");
    graph.m_Nodes[uiPlayer].SetConstant("Clip", plString("PlasmaAudioTest:GraphClip"));
    graph.m_Nodes[uiPlayer].SetConstant("Pitch", fPitch);
    graph.m_Nodes[uiPlayer].SetConstant("Loop", bLoop ? 1.0 : 0.0);
    graph.Link(uiIn, "On Play", uiPlayer, "Play");
    graph.Link(uiPlayer, "Audio", uiOut, "Out");
    graph.Link(uiPlayer, "On Finished", uiOut, "On Finished");

    plAudioGraphResourceDescriptor rd;
    if (CompileGraph(graph, rd.m_Desc).Failed())
      return;
    plAudioGraphResourceHandle hGraph = plResourceManager::CreateResource<plAudioGraphResource>(sId, std::move(rd));
    plResourceLock<plAudioGraphResource> pGraph(hGraph, plResourceAcquireMode::BlockTillLoaded);

    plAudioGraphInstance instance;
    PL_TEST_RESULT(instance.Init(pGraph->GetDesc(), pGraph->GetClips(), nullptr, Rate, 3));
    instance.EnableProbes(true);
    RenderAll(instance, uiFrames, out_samples);

    plDynamicArray<float> probes;
    instance.ReadProbes(probes);
    out_uiLooped = static_cast<plUInt32>(probes[pGraph->GetDesc().m_Ops[0].m_uiProbeOffset + 3]); // On Looped count
    instance.ReadProblems(out_problems);
  };

  plDynamicArray<float> samples;
  plDynamicArray<plUInt32> problems;
  plUInt32 uiLooped = 0;

  // plays the clip once, at its level, and ends with it
  run("PlasmaAudioTest:GraphClipOnce", 0.0f, false, Rate, samples, uiLooped, problems);
  Report(plFmt("ClipPlayer: once -> {} frames, sample 100 = {}", samples.GetCount(), samples.GetCount() > 100 ? samples[100] : 0.0f));
  PL_TEST_INT(samples.GetCount(), 4800);
  if (samples.GetCount() > 100)
    PL_TEST_FLOAT(samples[100], 0.5f, 0.001f);
  PL_TEST_INT(problems.IsEmpty() ? 0 : problems[0], 0);

  // an octave up plays twice as fast
  run("PlasmaAudioTest:GraphClipOctave", 12.0f, false, Rate, samples, uiLooped, problems);
  Report(plFmt("ClipPlayer: +12 st -> {} frames", samples.GetCount()));
  PL_TEST_BOOL(samples.GetCount() >= 2398 && samples.GetCount() <= 2402);

  // looping: plays on, and On Looped fires per pass
  run("PlasmaAudioTest:GraphClipLoop", 0.0f, true, 20000, samples, uiLooped, problems);
  Report(plFmt("ClipPlayer: loop -> {} frames, {} loops", samples.GetCount(), uiLooped));
  PL_TEST_INT(samples.GetCount(), 20000);
  PL_TEST_INT(uiLooped, 4);
  PL_TEST_FLOAT(samples[19000], 0.5f, 0.001f);
}

PL_CREATE_SIMPLE_TEST(AudioGraph, InputsAndProbes)
{
  // Float input "Level" (0..1) -> Float to Audio -> Out; probes show the live value
  plAudioGraphBuildDesc graph;
  graph.m_bOneShot = false;
  plAudioGraphInputDesc& level = graph.m_Inputs.ExpandAndGetRef();
  level.m_sName = "Level";
  level.m_fDefault = 0.25f;
  const plUInt32 uiIn = graph.AddNode("Graph Inputs");
  const plUInt32 uiMap = graph.AddNode("Map Range", "map");
  const plUInt32 uiConv = graph.AddNode("Float to Audio");
  const plUInt32 uiOut = graph.AddNode("Graph Outputs");
  graph.Link(uiIn, "Level", uiMap, "Value");
  graph.Link(uiMap, "Out", uiConv, "In");
  graph.Link(uiConv, "Out", uiOut, "Out");

  plAudioGraphDesc desc;
  if (CompileGraph(graph, desc).Failed())
    return;

  plAudioGraphInstance instance;
  PL_TEST_RESULT(instance.Init(desc, {}, nullptr, Rate, 1));
  instance.EnableProbes(true);

  plDynamicArray<float> samples;
  RenderAll(instance, 1024, samples);
  PL_TEST_FLOAT(samples.PeekBack(), 0.25f, 1e-5f);

  PL_TEST_BOOL(instance.SetInput(desc.FindInput("Level"), 2.0f)); // clamped to the range
  RenderAll(instance, 1024, samples);
  PL_TEST_FLOAT(samples.PeekBack(), 1.0f, 1e-5f);

  plDynamicArray<float> probes;
  instance.ReadProbes(probes);
  PL_TEST_FLOAT(probes[desc.m_Ops[0].m_uiProbeOffset], 1.0f, 1e-5f); // Map Range Out
  PL_TEST_FLOAT(probes[desc.m_Ops[1].m_uiProbeOffset], 1.0f, 1e-5f); // Float to Audio peak
}
