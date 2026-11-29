#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Core/ResourceManager/ResourceManager.h>
#include <PlasmaAudioPlugin/Graph/AudioGraphResource.h>

// The next-tier nodes: Reverb, Pitch Shifter, Granular Player (rendered offline, with their parameters' edge cases)
// and Subgraph (inlining, pin mapping, cycles).

PL_CREATE_SIMPLE_TEST_GROUP(AudioGraphNextTier);

namespace
{
  constexpr plUInt32 Rate = 48000;
  constexpr float TwoPi = 6.28318530718f;

  void Report(const plFormatString& text)
  {
    plStringBuilder sTmp;
    plTestFramework::Output(plTestOutput::Message, "%s", text.GetTextCStr(sTmp));
  }

  plResult CompileWith(const plAudioGraphBuildDesc& graph, plAudioGraphDesc& out_desc, plDynamicArray<plAudioGraphIssue>& out_issues,
    const plAudioGraphResolver& resolver = plAudioGraphResolver(), plStringView sGraph = {})
  {
    const plResult res = plAudioGraphCompiler::Compile(graph, out_desc, out_issues, resolver, sGraph);
    for (const auto& issue : out_issues)
    {
      if (issue.m_bError)
        Report(plFmt("  error [{}] {}", issue.m_sNodeId, issue.m_sMessage));
    }
    return res;
  }

  struct Rendered
  {
    plDynamicArray<float> m_Samples; ///< interleaved, GetChannels() per frame
    plUInt32 m_uiChannels = 1;
    plDynamicArray<plUInt32> m_Problems;

    float Peak(plUInt32 uiBeginFrame = 0, plUInt32 uiEndFrame = plInvalidIndex) const
    {
      float fPeak = 0.0f;
      for (plUInt32 i = uiBeginFrame * m_uiChannels; i < m_Samples.GetCount() && i / m_uiChannels < uiEndFrame; ++i)
        fPeak = plMath::Max(fPeak, plMath::Abs(m_Samples[i]));
      return fPeak;
    }

    float Rms(plUInt32 uiBeginFrame, plUInt32 uiEndFrame) const
    {
      double fSum = 0.0;
      plUInt32 uiCount = 0;
      for (plUInt32 i = uiBeginFrame * m_uiChannels; i < m_Samples.GetCount() && i / m_uiChannels < uiEndFrame; ++i, ++uiCount)
        fSum += static_cast<double>(m_Samples[i]) * m_Samples[i];
      return uiCount > 0 ? static_cast<float>(plMath::Sqrt(fSum / uiCount)) : 0.0f;
    }

    /// Magnitude of one frequency (Goertzel) on channel uiChannel, over [uiBegin, uiEnd).
    float Tone(float fFrequency, plUInt32 uiBeginFrame, plUInt32 uiEndFrame, plUInt32 uiChannel = 0) const
    {
      const double fCoeff = 2.0 * plMath::Cos(plAngle::MakeFromRadian(TwoPi * fFrequency / Rate));
      double s1 = 0.0, s2 = 0.0;
      plUInt32 uiCount = 0;
      for (plUInt32 f = uiBeginFrame; f < uiEndFrame && f * m_uiChannels + uiChannel < m_Samples.GetCount(); ++f, ++uiCount)
      {
        const double s0 = m_Samples[f * m_uiChannels + uiChannel] + fCoeff * s1 - s2;
        s2 = s1;
        s1 = s0;
      }
      const double fPower = s1 * s1 + s2 * s2 - fCoeff * s1 * s2;
      return uiCount > 0 ? static_cast<float>(plMath::Sqrt(plMath::Max(fPower, 0.0)) / uiCount) : 0.0f;
    }

    /// The pitch from the zero crossings of channel 0 over [uiBegin, uiEnd), in Hz. Robust where a splicing effect moves
    /// energy into sidebands around the pitch.
    float ZeroCrossingPitch(plUInt32 uiBeginFrame, plUInt32 uiEndFrame) const
    {
      plUInt32 uiCrossings = 0;
      for (plUInt32 f = uiBeginFrame + 1; f < uiEndFrame && f * m_uiChannels < m_Samples.GetCount(); ++f)
        uiCrossings += ((m_Samples[(f - 1) * m_uiChannels] < 0.0f) != (m_Samples[f * m_uiChannels] < 0.0f)) ? 1 : 0;
      return 0.5f * static_cast<float>(uiCrossings) * static_cast<float>(Rate) / static_cast<float>(uiEndFrame - uiBeginFrame);
    }

    bool IsFinite() const
    {
      for (float f : m_Samples)
      {
        if (!plMath::IsFinite(f))
          return false;
      }
      return true;
    }
  };

  /// Compiles and renders a graph (through a graph resource, so its clips load). Trigger input 'Stop' (if the graph has
  /// one) fires at uiStopFrame.
  bool RenderGraph(const plAudioGraphBuildDesc& graph, plUInt32 uiFrames, Rendered& out_result, plUInt64 uiSeed = 7, plUInt32 uiStopFrame = plInvalidIndex,
    const plAudioGraphResolver& resolver = plAudioGraphResolver())
  {
    static plUInt32 s_uiCounter = 0;

    plAudioGraphResourceDescriptor rd;
    plDynamicArray<plAudioGraphIssue> issues;
    if (CompileWith(graph, rd.m_Desc, issues, resolver).Failed())
      return false;

    plStringBuilder sId;
    sId.SetFormat("PlasmaAudioTest:NextTier:{}", ++s_uiCounter);
    plAudioGraphResourceHandle hGraph = plResourceManager::CreateResource<plAudioGraphResource>(sId, std::move(rd));
    plResourceLock<plAudioGraphResource> pGraph(hGraph, plResourceAcquireMode::BlockTillLoaded);

    plAudioGraphInstance instance;
    if (instance.Init(pGraph->GetDesc(), pGraph->GetClips(), nullptr, Rate, uiSeed).Failed())
      return false;

    if (uiStopFrame != plInvalidIndex)
    {
      const plUInt32 uiStop = pGraph->GetDesc().FindInput("Stop");
      if (uiStop != plInvalidIndex)
        instance.FireTrigger(uiStop, uiStopFrame);
    }

    out_result.m_uiChannels = instance.GetChannels();
    out_result.m_Samples.SetCount(uiFrames * out_result.m_uiChannels);
    plUInt32 uiDone = 0;
    while (uiDone < uiFrames)
    {
      const plUInt32 uiAsk = plMath::Min<plUInt32>(480, uiFrames - uiDone);
      const plUInt32 uiGot = instance.Render(out_result.m_Samples.GetData() + uiDone * out_result.m_uiChannels, uiAsk);
      uiDone += uiGot;
      if (uiGot < uiAsk)
        break;
    }
    out_result.m_Samples.SetCount(uiDone * out_result.m_uiChannels);
    instance.ReadProblems(out_result.m_Problems);
    instance.Deinit();
    return true;
  }

  plUInt32 AllProblems(const Rendered& r)
  {
    plUInt32 uiAll = 0;
    for (plUInt32 ui : r.m_Problems)
      uiAll |= ui;
    return uiAll;
  }

  /// Test clips: a 50 ms noise burst and a 440 Hz tone (1 s). Unused resources are freed between tests, so every test
  /// makes the ones that are gone.
  void MakeClips()
  {
    auto makeClip = [](plStringView sName, plUInt32 uiFrames, auto sample)
    {
      const plStringBuilder sId("PlasmaAudioTest:NextTierClip:", sName);
      if (plResourceManager::GetExistingResource<plAudioClipResource>(sId).IsValid())
        return;

      plAudioClipResourceDescriptor clip;
      clip.m_Header.m_uiFrames = uiFrames;
      clip.m_Header.m_uiSampleRate = Rate;
      clip.m_Header.m_uiChannels = 1;
      clip.m_Pcm.SetCount(uiFrames);
      for (plUInt32 i = 0; i < uiFrames; ++i)
        clip.m_Pcm[i] = static_cast<plInt16>(plMath::Clamp(sample(i), -1.0f, 1.0f) * 16000.0f);
      plResourceManager::CreateResource<plAudioClipResource>(sId, std::move(clip));
    };

    plRandom rng;
    rng.Initialize(3);
    makeClip("Burst", Rate / 20, [&](plUInt32) { return rng.FloatMinMax(-1.0f, 1.0f); });
    makeClip("Tone440", Rate, [](plUInt32 i) { return 0.9f * plMath::Sin(plAngle::MakeFromRadian(TwoPi * 440.0f * static_cast<float>(i) / Rate)); });
  }

  plString ClipId(plStringView sName) { return plStringBuilder("PlasmaAudioTest:NextTierClip:", sName); }

  /// Graph Inputs · On Play -> Clip Player (the burst) -> [node] -> Graph Outputs
  plAudioGraphBuildDesc BurstThrough(plStringView sNode, plUInt32& out_uiNode, bool bStereo = false)
  {
    plAudioGraphBuildDesc graph;
    graph.m_bOneShot = false;
    graph.m_bStereo = bStereo;
    const plUInt32 uiIn = graph.AddNode("Graph Inputs");
    const plUInt32 uiClip = graph.AddNode("Clip Player");
    graph.m_Nodes[uiClip].SetConstant("Clip", ClipId("Burst"));
    out_uiNode = graph.AddNode(sNode, "node");
    const plUInt32 uiOut = graph.AddNode("Graph Outputs");
    graph.Link(uiIn, "On Play", uiClip, "Play");
    graph.Link(uiClip, "Audio", out_uiNode, "In");
    graph.Link(out_uiNode, sNode == "Reverb" ? "Audio" : "Out", uiOut, "Out");
    if (bStereo)
      graph.Link(out_uiNode, "Audio R", uiOut, "Out R");
    return graph;
  }

  /// Oscillator (sine) -> [node] -> Graph Outputs; uiNode = plInvalidIndex plays the oscillator alone.
  plAudioGraphBuildDesc ToneThrough(float fFrequency, plStringView sNode, plUInt32& out_uiNode)
  {
    plAudioGraphBuildDesc graph;
    graph.m_bOneShot = false;
    const plUInt32 uiOsc = graph.AddNode("Oscillator");
    graph.m_Nodes[uiOsc].SetConstant("Frequency", fFrequency);
    const plUInt32 uiOut = graph.AddNode("Graph Outputs");
    if (sNode.IsEmpty())
    {
      out_uiNode = plInvalidIndex;
      graph.Link(uiOsc, "Audio", uiOut, "Out");
      return graph;
    }
    out_uiNode = graph.AddNode(sNode, "node");
    graph.Link(uiOsc, "Audio", out_uiNode, "In");
    graph.Link(out_uiNode, "Out", uiOut, "Out");
    return graph;
  }
} // namespace

PL_CREATE_SIMPLE_TEST(AudioGraphNextTier, Reverb)
{
  MakeClips();

  auto tail = [](float fRoom, float fMix, float fPreDelayMs, Rendered& out_r, float fDamping = 0.4f)
  {
    plUInt32 uiNode = 0;
    plAudioGraphBuildDesc graph = BurstThrough("Reverb", uiNode);
    graph.m_Nodes[uiNode].SetConstant("Room Size", fRoom);
    graph.m_Nodes[uiNode].SetConstant("Mix", fMix);
    graph.m_Nodes[uiNode].SetConstant("Pre-Delay", fPreDelayMs);
    graph.m_Nodes[uiNode].SetConstant("Damping", fDamping);
    return RenderGraph(graph, 3 * Rate, out_r);
  };

  // a bigger room rings longer
  Rendered small, large;
  if (!PL_TEST_BOOL(tail(0.2f, 1.0f, 0.0f, small)) || !PL_TEST_BOOL(tail(0.9f, 1.0f, 0.0f, large)))
    return;
  const float fSmallTail = small.Rms(Rate / 2, Rate);
  const float fLargeTail = large.Rms(Rate / 2, Rate);
  Report(plFmt("Reverb: tail RMS 0.5..1 s: room 0.2 -> {}, room 0.9 -> {}; early peak {}", fSmallTail, fLargeTail, large.Peak(0, Rate / 10)));
  PL_TEST_BOOL(large.IsFinite() && small.IsFinite());
  PL_TEST_BOOL(fLargeTail > 4.0f * fSmallTail);
  PL_TEST_BOOL(large.Peak(0, Rate / 10) > 0.01f);
  PL_TEST_BOOL(large.Peak() < 1.0f);

  // the tail decays
  PL_TEST_BOOL(large.Rms(2 * Rate, 3 * Rate) < large.Rms(Rate / 2, Rate));

  // Mix 0 is the dry burst only: silent once the 50 ms burst is over
  Rendered dry;
  if (PL_TEST_BOOL(tail(0.9f, 0.0f, 0.0f, dry)))
  {
    PL_TEST_BOOL(dry.Peak(0, Rate / 20) > 0.3f);
    PL_TEST_FLOAT(dry.Peak(Rate / 20 + 256), 0.0f, 0.0f);
  }

  // Pre-delay 100 ms: nothing before 100 ms plus the shortest comb (about 25 ms), wet only
  Rendered pre;
  if (PL_TEST_BOOL(tail(0.6f, 1.0f, 100.0f, pre)))
  {
    PL_TEST_FLOAT(pre.Peak(0, Rate / 10), 0.0f, 0.0f);
    PL_TEST_BOOL(pre.Peak(Rate / 10, Rate / 2) > 0.005f);
  }

  // out-of-range values are clamped: room 5 behaves like room 1 (still decays), room -3 like room 0, pre-delay 2 s like 250 ms
  Rendered huge, negative, longPre;
  if (PL_TEST_BOOL(tail(5.0f, 1.0f, 2000.0f, huge)) && PL_TEST_BOOL(tail(-3.0f, 1.0f, 0.0f, negative)) && PL_TEST_BOOL(tail(1.0f, 1.0f, 250.0f, longPre)))
  {
    PL_TEST_BOOL(huge.IsFinite() && negative.IsFinite());
    PL_TEST_BOOL(huge.Rms(2 * Rate, 3 * Rate) < huge.Rms(Rate / 2, Rate));
    PL_TEST_FLOAT(huge.Rms(0, 3 * Rate), longPre.Rms(0, 3 * Rate), 1e-6f);
    PL_TEST_BOOL(negative.Rms(Rate / 2, Rate) <= fSmallTail);
  }

  // stereo: width 1 gives different sides, width 0 the same tail on both
  for (float fWidth : {1.0f, 0.0f})
  {
    plUInt32 uiNode = 0;
    plAudioGraphBuildDesc graph = BurstThrough("Reverb", uiNode, true);
    graph.m_Nodes[uiNode].SetConstant("Mix", 1.0f);
    graph.m_Nodes[uiNode].SetConstant("Width", fWidth);
    Rendered r;
    if (!PL_TEST_BOOL(RenderGraph(graph, Rate, r)))
      continue;

    float fDiff = 0.0f;
    for (plUInt32 f = 0; f + 1 < r.m_Samples.GetCount() / 2; ++f)
      fDiff = plMath::Max(fDiff, plMath::Abs(r.m_Samples[f * 2] - r.m_Samples[f * 2 + 1]));
    Report(plFmt("Reverb width {}: largest left/right difference {}", fWidth, fDiff));
    if (fWidth > 0.5f)
      PL_TEST_BOOL(fDiff > 0.001f);
    else
      PL_TEST_FLOAT(fDiff, 0.0f, 1e-6f);
  }
}

PL_CREATE_SIMPLE_TEST(AudioGraphNextTier, PitchShifter)
{
  auto shifted = [](float fSemitones, float fCents, Rendered& out_r, float fMix = 1.0f)
  {
    plUInt32 uiNode = 0;
    plAudioGraphBuildDesc graph = ToneThrough(220.0f, "Pitch Shifter", uiNode);
    graph.m_Nodes[uiNode].SetConstant("Semitones", fSemitones);
    graph.m_Nodes[uiNode].SetConstant("Cents", fCents);
    graph.m_Nodes[uiNode].SetConstant("Mix", fMix);
    return RenderGraph(graph, Rate, out_r);
  };

  const plUInt32 uiFrom = Rate / 4; // past the first window
  const plUInt32 uiTo = Rate;

  // an octave up and down: the pitch moves to 440 and 110 Hz, and the original 220 Hz is gone (the splices put the
  // energy into sidebands around the new pitch, so the pitch is measured by zero crossings)
  Rendered up, down;
  if (PL_TEST_BOOL(shifted(12.0f, 0.0f, up)) && PL_TEST_BOOL(shifted(-12.0f, 0.0f, down)))
  {
    const float fUp = up.ZeroCrossingPitch(uiFrom, uiTo), fDown = down.ZeroCrossingPitch(uiFrom, uiTo);
    Report(plFmt("Pitch Shifter: 220 Hz +12 -> {} Hz (220 Hz left {}), -12 -> {} Hz (220 Hz left {})", fUp, up.Tone(220.0f, uiFrom, uiTo), fDown, down.Tone(220.0f, uiFrom, uiTo)));
    PL_TEST_BOOL(fUp > 400.0f && fUp < 480.0f);
    PL_TEST_BOOL(fDown > 95.0f && fDown < 130.0f); // zero crossings are coarse this low: an octave down from 220
    PL_TEST_BOOL(up.Tone(220.0f, uiFrom, uiTo) < 0.05f && down.Tone(220.0f, uiFrom, uiTo) < 0.05f);
    PL_TEST_BOOL(up.Peak() <= 1.01f && up.IsFinite() && down.IsFinite());
  }

  // 0 semitones passes the sound unchanged (no splicing)
  {
    Rendered zero, plain;
    plUInt32 uiNode = 0;
    if (PL_TEST_BOOL(shifted(0.0f, 0.0f, zero)) && PL_TEST_BOOL(RenderGraph(ToneThrough(220.0f, {}, uiNode), Rate, plain)))
    {
      float fDiff = 0.0f;
      for (plUInt32 i = 0; i < zero.m_Samples.GetCount() && i < plain.m_Samples.GetCount(); ++i)
        fDiff = plMath::Max(fDiff, plMath::Abs(zero.m_Samples[i] - plain.m_Samples[i]));
      PL_TEST_FLOAT(fDiff, 0.0f, 1e-6f);
    }
  }

  // 100 cents = 1 semitone; 48 semitones are clamped to 24; Mix 0 is the dry tone
  {
    Rendered cents, semitone, clampedHigh, max, dryMix;
    if (PL_TEST_BOOL(shifted(0.0f, 100.0f, cents)) && PL_TEST_BOOL(shifted(1.0f, 0.0f, semitone)) && PL_TEST_BOOL(shifted(48.0f, 0.0f, clampedHigh)) &&
        PL_TEST_BOOL(shifted(24.0f, 0.0f, max)) && PL_TEST_BOOL(shifted(7.0f, 0.0f, dryMix, 0.0f)))
    {
      float fCentsDiff = 0.0f, fClampDiff = 0.0f;
      for (plUInt32 i = 0; i < cents.m_Samples.GetCount(); ++i)
      {
        fCentsDiff = plMath::Max(fCentsDiff, plMath::Abs(cents.m_Samples[i] - semitone.m_Samples[i]));
        fClampDiff = plMath::Max(fClampDiff, plMath::Abs(clampedHigh.m_Samples[i] - max.m_Samples[i]));
      }
      PL_TEST_FLOAT(fCentsDiff, 0.0f, 1e-4f);
      PL_TEST_FLOAT(fClampDiff, 0.0f, 0.0f);
      PL_TEST_BOOL(dryMix.Tone(220.0f, uiFrom, uiTo) > 0.3f);
      const float fMax = max.ZeroCrossingPitch(uiFrom, uiTo);
      Report(plFmt("Pitch Shifter: 220 Hz +24 -> {} Hz", fMax));
      PL_TEST_BOOL(fMax > 800.0f && fMax < 960.0f);
    }
  }
}

PL_CREATE_SIMPLE_TEST(AudioGraphNextTier, GranularPlayer)
{
  MakeClips();

  auto granular = [](Rendered& out_r, auto setup, plUInt64 uiSeed = 7, plUInt32 uiStopFrame = plInvalidIndex, plUInt32 uiFrames = Rate)
  {
    plAudioGraphBuildDesc graph;
    graph.m_bOneShot = false;
    plAudioGraphInputDesc& stop = graph.m_Inputs.ExpandAndGetRef();
    stop.m_sName = "Stop";
    stop.m_Type = plAudioGraphPinType::Trigger;

    const plUInt32 uiIn = graph.AddNode("Graph Inputs");
    const plUInt32 uiNode = graph.AddNode("Granular Player", "grains");
    graph.m_Nodes[uiNode].SetConstant("Clip", ClipId("Tone440"));
    const plUInt32 uiOut = graph.AddNode("Graph Outputs");
    graph.Link(uiIn, "On Play", uiNode, "Play");
    graph.Link(uiIn, "Stop", uiNode, "Stop");
    graph.Link(uiNode, "Audio", uiOut, "Out");
    setup(graph.m_Nodes[uiNode]);
    return RenderGraph(graph, uiFrames, out_r, uiSeed, uiStopFrame);
  };

  // grains of a 440 Hz clip sound at 440 Hz; Pitch 12 moves them to 880 Hz
  Rendered plain, octave;
  if (PL_TEST_BOOL(granular(plain, [](plAudioGraphBuildNode&) {})) && PL_TEST_BOOL(granular(octave, [](plAudioGraphBuildNode& n) { n.SetConstant("Pitch", 12.0f); })))
  {
    Report(plFmt("Granular: peak {}, 440 Hz {} vs 880 Hz {}; pitched +12: 880 Hz {} vs 440 Hz {}", plain.Peak(), plain.Tone(440.0f, 0, Rate), plain.Tone(880.0f, 0, Rate),
      octave.Tone(880.0f, 0, Rate), octave.Tone(440.0f, 0, Rate)));
    PL_TEST_BOOL(plain.IsFinite() && plain.Peak() > 0.1f && plain.Peak() <= 1.0f);
    PL_TEST_BOOL(plain.Tone(440.0f, 0, Rate) > 4.0f * plain.Tone(880.0f, 0, Rate));
    PL_TEST_BOOL(octave.Tone(880.0f, 0, Rate) > 4.0f * octave.Tone(440.0f, 0, Rate));
    PL_TEST_INT(AllProblems(plain), 0);
  }

  // the seed decides the jitter: the same seed renders the same, another seed differently
  {
    auto jitter = [](plAudioGraphBuildNode& n)
    {
      n.SetConstant("Position Jitter", 0.5f);
      n.SetConstant("Pitch Jitter", 3.0f);
    };
    Rendered a, b, c;
    if (PL_TEST_BOOL(granular(a, jitter, 11)) && PL_TEST_BOOL(granular(b, jitter, 11)) && PL_TEST_BOOL(granular(c, jitter, 12)))
    {
      float fSame = 0.0f, fOther = 0.0f;
      for (plUInt32 i = 0; i < a.m_Samples.GetCount(); ++i)
      {
        fSame = plMath::Max(fSame, plMath::Abs(a.m_Samples[i] - b.m_Samples[i]));
        fOther = plMath::Max(fOther, plMath::Abs(a.m_Samples[i] - c.m_Samples[i]));
      }
      PL_TEST_FLOAT(fSame, 0.0f, 0.0f);
      PL_TEST_BOOL(fOther > 0.01f);
    }
  }

  // Stop: no new grains; the last one (80 ms) fades out
  {
    Rendered stopped;
    if (PL_TEST_BOOL(granular(stopped, [](plAudioGraphBuildNode&) {}, 7, Rate / 2)))
    {
      PL_TEST_BOOL(stopped.Peak(Rate / 4, Rate / 2) > 0.1f);
      PL_TEST_FLOAT(stopped.Peak(Rate / 2 + Rate / 10), 0.0f, 0.0f);
    }
  }

  // edge cases: density and grain size far out of range are clamped (still sound, never clip far); a grain size of
  // 1 s at 200 grains/s hits the grain limit
  for (int iCase = 0; iCase < 3; ++iCase)
  {
    Rendered r;
    const bool bOk = granular(r,
      [iCase](plAudioGraphBuildNode& n)
      {
        n.SetConstant("Density", iCase == 0 ? 0.0f : 10000.0f);
        n.SetConstant("Grain Size", iCase == 1 ? 0.0f : 100000.0f);
        n.SetConstant("Envelope", iCase); // Hann, Triangle, Trapezoid
        n.SetConstant("Position", iCase == 2 ? 7.0f : -1.0f);
      });
    if (!PL_TEST_BOOL(bOk))
      continue;
    Report(plFmt("Granular edge case {}: peak {}", iCase, r.Peak()));
    PL_TEST_BOOL(r.IsFinite());
    PL_TEST_BOOL(r.Peak() > 0.001f);
    PL_TEST_BOOL(r.Peak() < 2.5f);
  }

  // without a clip: silence, and the "Why silent?" problem
  {
    Rendered none;
    if (PL_TEST_BOOL(granular(none, [](plAudioGraphBuildNode& n) { n.SetConstant("Clip", plString()); })))
    {
      PL_TEST_FLOAT(none.Peak(), 0.0f, 0.0f);
      PL_TEST_BOOL((AllProblems(none) & plAudioGraphProblem::NoClip) != 0);
    }
  }
}

// ---------------------------------------------------------------------------------------------
// Subgraph
// ---------------------------------------------------------------------------------------------

namespace
{
  /// The graphs Subgraph nodes of the tests play, by id.
  struct TestGraphs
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

    plAudioGraphResolver Resolver() { return plMakeDelegate(&TestGraphs::Resolve, this); }
  };

  /// "tone": inputs Freq (Float, default 330) and Hit (Trigger); Oscillator(Freq) * ADSR(Hit) -> Out.
  plAudioGraphBuildDesc MakeToneGraph()
  {
    plAudioGraphBuildDesc graph;
    graph.m_bOneShot = false;
    plAudioGraphInputDesc& freq = graph.m_Inputs.ExpandAndGetRef();
    freq.m_sName = "Freq";
    freq.m_fDefault = 330.0f;
    freq.m_fMax = 2000.0f;
    plAudioGraphInputDesc& hit = graph.m_Inputs.ExpandAndGetRef();
    hit.m_sName = "Hit";
    hit.m_Type = plAudioGraphPinType::Trigger;

    const plUInt32 uiIn = graph.AddNode("Graph Inputs", "in");
    const plUInt32 uiOsc = graph.AddNode("Oscillator", "osc");
    const plUInt32 uiEnv = graph.AddNode("ADSR Envelope", "env");
    graph.m_Nodes[uiEnv].SetConstant("A", 0.0f);
    graph.m_Nodes[uiEnv].SetConstant("S", 1.0f);
    const plUInt32 uiMul = graph.AddNode("Multiply (Audio)", "mul");
    const plUInt32 uiOut = graph.AddNode("Graph Outputs", "out");
    graph.Link(uiIn, "Freq", uiOsc, "Frequency");
    graph.Link(uiIn, "Hit", uiEnv, "Attack");
    graph.Link(uiOsc, "Audio", uiMul, "A");
    graph.Link(uiEnv, "Envelope", uiMul, "B");
    graph.Link(uiMul, "Out", uiOut, "Out");
    return graph;
  }

  /// A graph that plays one Subgraph of sGraph: On Play -> Hit (when bHit), the Subgraph's Out -> Out.
  plAudioGraphBuildDesc MakeParent(plStringView sGraph, plUInt32& out_uiSub, bool bHit = true, bool bStereo = false)
  {
    plAudioGraphBuildDesc graph;
    graph.m_bOneShot = false;
    graph.m_bStereo = bStereo;
    const plUInt32 uiIn = graph.AddNode("Graph Inputs", "pin");
    out_uiSub = graph.AddNode(plAudioGraphNodeRegistry::SubgraphNode, "sub");
    graph.m_Nodes[out_uiSub].SetConstant(plAudioGraphNodeRegistry::SubgraphPin, plString(sGraph));
    const plUInt32 uiOut = graph.AddNode("Graph Outputs", "pout");
    if (bHit)
      graph.Link(uiIn, "On Play", out_uiSub, "Hit");
    graph.Link(out_uiSub, "Out", uiOut, "Out");
    if (bStereo)
      graph.Link(out_uiSub, "Out R", uiOut, "Out R");
    return graph;
  }

  bool HasErrorOn(const plDynamicArray<plAudioGraphIssue>& issues, plStringView sNodeId)
  {
    for (const auto& issue : issues)
    {
      if (issue.m_bError && issue.m_sNodeId == sNodeId)
        return true;
    }
    return false;
  }
} // namespace

PL_CREATE_SIMPLE_TEST(AudioGraphNextTier, SubgraphPins)
{
  TestGraphs graphs;
  graphs.m_Graphs["tone"] = MakeToneGraph();

  const plUInt32 uiFrom = Rate / 10, uiTo = Rate / 2;

  // the inner default (330 Hz) without a wire or value on Freq
  {
    plUInt32 uiSub = 0;
    Rendered r;
    if (PL_TEST_BOOL(RenderGraph(MakeParent("tone", uiSub), Rate / 2, r, 7, plInvalidIndex, graphs.Resolver())))
    {
      Report(plFmt("Subgraph default: 330 Hz {} vs 880 Hz {}", r.Tone(330.0f, uiFrom, uiTo), r.Tone(880.0f, uiFrom, uiTo)));
      PL_TEST_BOOL(r.Tone(330.0f, uiFrom, uiTo) > 0.3f);
    }
  }

  // a value set on the Subgraph's Freq pin
  {
    plUInt32 uiSub = 0;
    plAudioGraphBuildDesc parent = MakeParent("tone", uiSub);
    parent.m_Nodes[uiSub].SetConstant("Freq", 880.0f);
    Rendered r;
    if (PL_TEST_BOOL(RenderGraph(parent, Rate / 2, r, 7, plInvalidIndex, graphs.Resolver())))
    {
      PL_TEST_BOOL(r.Tone(880.0f, uiFrom, uiTo) > 0.3f);
      PL_TEST_BOOL(r.Tone(330.0f, uiFrom, uiTo) < 0.05f);
    }
  }

  // a wire from the outer graph's own input: it follows SetInput
  {
    plUInt32 uiSub = 0;
    plAudioGraphBuildDesc parent = MakeParent("tone", uiSub);
    plAudioGraphInputDesc& pitch = parent.m_Inputs.ExpandAndGetRef();
    pitch.m_sName = "Pitch";
    pitch.m_fDefault = 550.0f;
    parent.Link(0, "Pitch", uiSub, "Freq");

    plAudioGraphDesc desc;
    plDynamicArray<plAudioGraphIssue> issues;
    if (PL_TEST_BOOL(CompileWith(parent, desc, issues, graphs.Resolver()).Succeeded()))
    {
      PL_TEST_INT(desc.m_Inputs.GetCount(), 1); // the outer graph's inputs only
      Rendered r;
      if (PL_TEST_BOOL(RenderGraph(parent, Rate / 2, r, 7, plInvalidIndex, graphs.Resolver())))
        PL_TEST_BOOL(r.Tone(550.0f, uiFrom, uiTo) > 0.3f);
    }
  }

  // Hit not wired: the inner trigger never fires, so the envelope stays shut
  {
    plUInt32 uiSub = 0;
    Rendered r;
    if (PL_TEST_BOOL(RenderGraph(MakeParent("tone", uiSub, false), Rate / 4, r, 7, plInvalidIndex, graphs.Resolver())))
      PL_TEST_FLOAT(r.Peak(), 0.0f, 0.0f);
  }

  // the inner On Play is the outer graph's; a mono graph's Out R is its Out
  {
    plAudioGraphBuildDesc onPlay;
    onPlay.m_bOneShot = false;
    const plUInt32 uiIn = onPlay.AddNode("Graph Inputs", "in");
    const plUInt32 uiOsc = onPlay.AddNode("Oscillator", "osc");
    const plUInt32 uiEnv = onPlay.AddNode("ADSR Envelope", "env");
    onPlay.m_Nodes[uiEnv].SetConstant("A", 0.0f);
    onPlay.m_Nodes[uiEnv].SetConstant("S", 1.0f);
    const plUInt32 uiMul = onPlay.AddNode("Multiply (Audio)", "mul");
    const plUInt32 uiOut = onPlay.AddNode("Graph Outputs", "out");
    onPlay.Link(uiIn, "On Play", uiEnv, "Attack");
    onPlay.Link(uiOsc, "Audio", uiMul, "A");
    onPlay.Link(uiEnv, "Envelope", uiMul, "B");
    onPlay.Link(uiMul, "Out", uiOut, "Out");
    graphs.m_Graphs["onplay"] = onPlay;

    // the outer graph has no Graph Inputs node of its own
    plAudioGraphBuildDesc parent;
    parent.m_bOneShot = false;
    parent.m_bStereo = true;
    const plUInt32 uiSub = parent.AddNode(plAudioGraphNodeRegistry::SubgraphNode, "sub");
    parent.m_Nodes[uiSub].SetConstant(plAudioGraphNodeRegistry::SubgraphPin, plString("onplay"));
    const plUInt32 uiPOut = parent.AddNode("Graph Outputs", "pout");
    parent.Link(uiSub, "Out", uiPOut, "Out");
    parent.Link(uiSub, "Out R", uiPOut, "Out R");

    Rendered r;
    if (PL_TEST_BOOL(RenderGraph(parent, Rate / 4, r, 7, plInvalidIndex, graphs.Resolver())))
    {
      PL_TEST_INT(r.m_uiChannels, 2);
      PL_TEST_BOOL(r.Tone(440.0f, 0, Rate / 4, 0) > 0.3f);
      PL_TEST_FLOAT(r.Tone(440.0f, 0, Rate / 4, 1), r.Tone(440.0f, 0, Rate / 4, 0), 1e-6f);
    }
  }

  // two levels: "wrap" plays "tone" at 660 Hz and passes its own trigger input through
  {
    plAudioGraphBuildDesc wrap;
    wrap.m_bOneShot = false;
    plAudioGraphInputDesc& go = wrap.m_Inputs.ExpandAndGetRef();
    go.m_sName = "Hit";
    go.m_Type = plAudioGraphPinType::Trigger;
    const plUInt32 uiIn = wrap.AddNode("Graph Inputs", "in");
    const plUInt32 uiSub = wrap.AddNode(plAudioGraphNodeRegistry::SubgraphNode, "inner");
    wrap.m_Nodes[uiSub].SetConstant(plAudioGraphNodeRegistry::SubgraphPin, plString("tone"));
    wrap.m_Nodes[uiSub].SetConstant("Freq", 660.0f);
    const plUInt32 uiGain = wrap.AddNode("Gain", "gain");
    const plUInt32 uiOut = wrap.AddNode("Graph Outputs", "out");
    wrap.Link(uiIn, "Hit", uiSub, "Hit");
    wrap.Link(uiSub, "Out", uiGain, "In");
    wrap.Link(uiGain, "Out", uiOut, "Out");
    graphs.m_Graphs["wrap"] = wrap;

    plUInt32 uiOuter = 0;
    Rendered r;
    if (PL_TEST_BOOL(RenderGraph(MakeParent("wrap", uiOuter), Rate / 2, r, 7, plInvalidIndex, graphs.Resolver())))
      PL_TEST_BOOL(r.Tone(660.0f, uiFrom, uiTo) > 0.3f);
  }
}

PL_CREATE_SIMPLE_TEST(AudioGraphNextTier, SubgraphErrors)
{
  TestGraphs graphs;
  graphs.m_Graphs["tone"] = MakeToneGraph();

  plAudioGraphDesc desc;
  plDynamicArray<plAudioGraphIssue> issues;
  plUInt32 uiSub = 0;

  auto cycleMessage = [&]()
  {
    for (const auto& issue : issues)
    {
      if (issue.m_bError && issue.m_sMessage.FindSubString("play itself") != nullptr)
        return true;
    }
    return false;
  };

  // a graph that plays itself
  graphs.m_Graphs["self"] = MakeParent("self", uiSub, false);
  PL_TEST_BOOL(CompileWith(graphs.m_Graphs["self"], desc, issues, graphs.Resolver(), "self").Failed());
  PL_TEST_BOOL(HasErrorOn(issues, "sub"));
  PL_TEST_BOOL(cycleMessage());

  // a cycle through another graph: a plays b, b plays a
  graphs.m_Graphs["a"] = MakeParent("b", uiSub, false);
  graphs.m_Graphs["b"] = MakeParent("a", uiSub, false);
  PL_TEST_BOOL(CompileWith(graphs.m_Graphs["a"], desc, issues, graphs.Resolver(), "a").Failed());
  PL_TEST_BOOL(HasErrorOn(issues, "sub"));
  PL_TEST_BOOL(cycleMessage());

  // ... also caught when the graph being compiled has no id (one level later)
  PL_TEST_BOOL(CompileWith(MakeParent("a", uiSub, false), desc, issues, graphs.Resolver()).Failed());
  PL_TEST_BOOL(cycleMessage());

  // a missing graph, no graph picked, no resolver
  PL_TEST_BOOL(CompileWith(MakeParent("nowhere", uiSub), desc, issues, graphs.Resolver()).Failed());
  PL_TEST_BOOL(HasErrorOn(issues, "sub"));
  PL_TEST_BOOL(CompileWith(MakeParent("", uiSub), desc, issues, graphs.Resolver()).Failed());
  PL_TEST_BOOL(CompileWith(MakeParent("tone", uiSub), desc, issues).Failed());

  // a wire into an input the graph does not have
  {
    plAudioGraphBuildDesc parent = MakeParent("tone", uiSub);
    parent.Link(0, "On Stop", uiSub, "Volume");
    PL_TEST_BOOL(CompileWith(parent, desc, issues, graphs.Resolver()).Failed());
    PL_TEST_BOOL(HasErrorOn(issues, "sub"));
  }

  // an error inside the inner graph names the Subgraph node
  {
    plAudioGraphBuildDesc broken = MakeToneGraph();
    broken.Link(1, "Audio", 3, "B"); // a second audio wire into Multiply · B
    graphs.m_Graphs["broken"] = broken;
    plAudioGraphBuildDesc parent = MakeParent("broken", uiSub);
    PL_TEST_BOOL(CompileWith(parent, desc, issues, graphs.Resolver()).Failed());
    PL_TEST_BOOL(HasErrorOn(issues, "sub"));
    bool bInside = false;
    for (const auto& issue : issues)
      bInside |= issue.m_sMessage.StartsWith("Inside the subgraph");
    PL_TEST_BOOL(bInside);
  }

  // nesting deeper than the limit
  {
    for (plUInt32 i = 0; i <= plAudioGraphCompiler::MaxSubgraphDepth + 1; ++i)
    {
      plStringBuilder sName, sNext;
      sName.SetFormat("level{}", i);
      sNext.SetFormat("level{}", i + 1);
      graphs.m_Graphs[sName] = MakeParent(sNext, uiSub, false);
    }
    plStringBuilder sLast;
    sLast.SetFormat("level{}", plAudioGraphCompiler::MaxSubgraphDepth + 2);
    graphs.m_Graphs[sLast] = MakeToneGraph();
    PL_TEST_BOOL(CompileWith(graphs.m_Graphs["level0"], desc, issues, graphs.Resolver(), "level0").Failed());

    // within the limit it compiles
    PL_TEST_BOOL(CompileWith(graphs.m_Graphs["level7"], desc, issues, graphs.Resolver(), "level7").Succeeded());
  }
}
