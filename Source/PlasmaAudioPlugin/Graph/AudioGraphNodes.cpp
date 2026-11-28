#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <PlasmaAudioPlugin/Clips/AudioClipVoiceSource.h>
#include <PlasmaAudioPlugin/Graph/AudioGraphInstance.h>

#include <cmath>

// The node types of the Audio Graph. Every node processes one block of plAudioGraphBlockFrames frames: audio pins are
// buffers, value pins one value per block, trigger pins the frame offsets they fire at. Nodes never allocate; their
// per-voice state lives in the instance memory (m_GetStateSize / State<T>()).

namespace
{
  using Pin = plAudioGraphPinDef;
  using T = plAudioGraphPinType;
  constexpr float Pi = 3.14159265358979f;

  template <typename S>
  plUInt32 StateSize(const float*, plUInt32)
  {
    return sizeof(S);
  }

  float DbToLinear(float fDb) { return (fDb <= -144.0f) ? 0.0f : plMath::Pow(10.0f, fDb / 20.0f); }

  /// A value that ramps linearly across a block from its last value to the new one, so changes do not click.
  struct Ramp
  {
    float m_fValue = 0.0f;
    bool m_bSet = false;

    /// Returns the start value and the step per frame towards fTarget.
    void Begin(float fTarget, plUInt32 uiFrames, float& out_fStart, float& out_fStep)
    {
      if (!m_bSet)
      {
        m_fValue = fTarget;
        m_bSet = true;
      }
      out_fStart = m_fValue;
      out_fStep = (fTarget - m_fValue) / static_cast<float>(uiFrames);
      m_fValue = fTarget;
    }
  };

  // ---------------------------------------------------------------------------------------------
  // Interface
  // ---------------------------------------------------------------------------------------------

  const Pin s_OutputsIn[] = {
    {"Out", T::Audio, 0.0f, nullptr, false, "What the graph plays (the left channel of a stereo graph)."},
    {"Out R", T::Audio, 0.0f, nullptr, false, "Right channel of a stereo graph; a mono graph ignores it."},
    {"On Finished", T::Trigger, 0.0f, nullptr, false, "Ends the voice at this frame."},
  };

  const Pin s_EventIn[] = {
    {"In", T::Trigger},
    {"Name", T::String, 0.0f, nullptr, true, "The message name the game object receives (as a marker)."},
  };

  void EventProcess(plAudioGraphOpContext& ctx)
  {
    const plAudioGraphTriggers& in = ctx.TriggersIn(0);
    for (plUInt32 i = 0; i < in.m_uiCount; ++i)
      ctx.EmitEvent(static_cast<plUInt32>(ctx.Constant(1)), in.m_Frames[i]);
  }

  // ---------------------------------------------------------------------------------------------
  // Sources
  // ---------------------------------------------------------------------------------------------

  constexpr plUInt32 ClipChunk = plAudioGraphBlockFrames;
  constexpr plUInt32 ClipMaxChannels = 8;

  struct ClipPlayerState
  {
    plAudioClipVoiceSource* m_pSource = nullptr;
    ma_format m_Format = ma_format_unknown;
    ma_uint32 m_uiChannels = 0;
    ma_uint32 m_uiRate = 0;
    bool m_bPlaying = false;
    bool m_bSourceDone = false;
    bool m_bLooped = false;
    double m_fFrac = 0.0;
    plUInt32 m_uiPos = 0;
    plUInt32 m_uiCount = 0;
    float m_Buf[2 * (ClipChunk + 4)];                         // stereo frames
    float m_Converted[ClipChunk * ClipMaxChannels];           // the chunk read, as float
    plUInt8 m_Raw[ClipChunk * ClipMaxChannels * sizeof(float)]; // the chunk read, as the source delivers it
  };

  const Pin s_ClipPlayerIn[] = {
    {"Play", T::Trigger, 0.0f, nullptr, false, "Starts the clip at this frame (again from the start if it plays)."},
    {"Stop", T::Trigger, 0.0f, nullptr, false, "Stops at this frame."},
    {"Clip", T::Clip, -1.0f, nullptr, false, "The clip to play."},
    {"Pitch", T::Float, 0.0f, nullptr, false, "Semitones; 12 plays an octave higher and twice as fast."},
    {"Loop", T::Bool, 0.0f},
    {"Start Time", T::Float, 0.0f, nullptr, false, "Seconds into the clip where Play starts."},
  };
  const Pin s_ClipPlayerOut[] = {
    {"Audio", T::Audio},
    {"Audio R", T::Audio, 0.0f, nullptr, false, "Right channel; equals Audio for a mono clip."},
    {"On Finished", T::Trigger},
    {"On Looped", T::Trigger},
  };

  /// Reads the next chunk of the source into the stereo buffer, after the frames not used yet. False at the end.
  bool ClipRefill(const plAudioGraphOpContext& ctx, ClipPlayerState& s)
  {
    if (s.m_uiPos > 0)
    {
      const plUInt32 uiKeep = (s.m_uiCount > s.m_uiPos) ? s.m_uiCount - s.m_uiPos : 0;
      for (plUInt32 i = 0; i < uiKeep * 2; ++i)
        s.m_Buf[i] = s.m_Buf[s.m_uiPos * 2 + i];
      s.m_uiCount = uiKeep;
      s.m_uiPos = 0;
    }

    const plUInt32 uiSpace = (ClipChunk + 4) - s.m_uiCount;
    if (uiSpace == 0 || s.m_bSourceDone)
      return false;

    ma_uint64 uiRead = 0;
    ma_data_source_read_pcm_frames(s.m_pSource->m_pSource, s.m_Raw, plMath::Min(uiSpace, ClipChunk), &uiRead);

    if (uiRead == 0)
    {
      if (ctx.BoolIn(4))
      {
        // loop: from the start again
        ma_data_source_seek_to_pcm_frame(s.m_pSource->m_pSource, 0);
        ma_data_source_read_pcm_frames(s.m_pSource->m_pSource, s.m_Raw, plMath::Min(uiSpace, ClipChunk), &uiRead);
        if (uiRead == 0)
        {
          s.m_bSourceDone = true;
          return false;
        }
        s.m_bLooped = true; // the caller fires On Looped at the frame it is rendering
      }
      else
      {
        s.m_bSourceDone = true;
        return false;
      }
    }

    ma_pcm_convert(s.m_Converted, ma_format_f32, s.m_Raw, s.m_Format, uiRead * s.m_uiChannels, ma_dither_mode_none);

    for (plUInt32 f = 0; f < uiRead; ++f)
    {
      const float fLeft = s.m_Converted[f * s.m_uiChannels];
      const float fRight = (s.m_uiChannels > 1) ? s.m_Converted[f * s.m_uiChannels + 1] : fLeft;
      s.m_Buf[(s.m_uiCount + f) * 2 + 0] = fLeft;
      s.m_Buf[(s.m_uiCount + f) * 2 + 1] = fRight;
    }
    s.m_uiCount += static_cast<plUInt32>(uiRead);
    return true;
  }

  void ClipStart(const plAudioGraphOpContext& ctx, ClipPlayerState& s)
  {
    s.m_bPlaying = false;
    const plInt32 iClip = static_cast<plInt32>(plMath::Floor(ctx.FloatIn(2) + 0.5f));
    if (iClip < 0)
    {
      ctx.SetProblem(plAudioGraphProblem::NoClip);
      return;
    }

    plAudioClipVoiceSource* pSource = ctx.ClipSource(iClip);
    if (pSource == nullptr || !pSource->IsValid())
    {
      ctx.SetProblem(plAudioGraphProblem::ClipMissing);
      return;
    }

    s.m_pSource = pSource;
    if (ma_data_source_get_data_format(pSource->m_pSource, &s.m_Format, &s.m_uiChannels, &s.m_uiRate, nullptr, 0) != MA_SUCCESS || s.m_uiChannels == 0 ||
        s.m_uiChannels > ClipMaxChannels || s.m_uiRate == 0)
    {
      ctx.SetProblem(plAudioGraphProblem::ClipMissing);
      return;
    }

    ma_data_source_set_looping(pSource->m_pSource, MA_FALSE);
    const float fStart = plMath::Max(ctx.FloatIn(5), 0.0f);
    ma_data_source_seek_to_pcm_frame(pSource->m_pSource, static_cast<ma_uint64>(fStart * static_cast<float>(s.m_uiRate)));

    s.m_uiPos = 0;
    s.m_uiCount = 0;
    s.m_fFrac = 0.0;
    s.m_bSourceDone = false;
    s.m_bPlaying = true;
  }

  void ClipPlayerProcess(plAudioGraphOpContext& ctx)
  {
    ClipPlayerState& s = ctx.State<ClipPlayerState>();
    float* pLeft = ctx.AudioOut(0);
    float* pRight = ctx.AudioOut(1);
    const plAudioGraphTriggers& play = ctx.TriggersIn(0);
    const plAudioGraphTriggers& stop = ctx.TriggersIn(1);
    plAudioGraphTriggers& finished = ctx.TriggersOut(2);

    const double fPitch = plMath::Pow(2.0, static_cast<double>(ctx.FloatIn(3)) / 12.0);

    plUInt32 uiPlay = 0;
    plUInt32 uiStop = 0;

    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      while (uiStop < stop.m_uiCount && stop.m_Frames[uiStop] == f)
      {
        s.m_bPlaying = false;
        ++uiStop;
      }
      while (uiPlay < play.m_uiCount && play.m_Frames[uiPlay] == f)
      {
        ClipStart(ctx, s);
        ++uiPlay;
      }

      if (!s.m_bPlaying)
      {
        pLeft[f] = 0.0f;
        pRight[f] = 0.0f;
        continue;
      }

      // the two frames to interpolate between must be in the buffer
      while (s.m_uiPos + 1 >= s.m_uiCount)
      {
        if (!ClipRefill(ctx, s))
          break;
      }

      if (s.m_bLooped)
      {
        s.m_bLooped = false;
        ctx.TriggersOut(3).Add(f);
      }

      if (s.m_uiPos + 1 >= s.m_uiCount)
      {
        // the clip ran out: its last frame plays, and On Finished fires on the frame after it (a graph that ends
        // with it keeps every frame of the clip)
        if (s.m_uiPos < s.m_uiCount)
        {
          pLeft[f] = s.m_Buf[s.m_uiPos * 2];
          pRight[f] = s.m_Buf[s.m_uiPos * 2 + 1];
          ++s.m_uiPos;
          continue;
        }

        pLeft[f] = 0.0f;
        pRight[f] = 0.0f;
        s.m_bPlaying = false;
        finished.Add(f);
        continue;
      }

      const float fT = static_cast<float>(s.m_fFrac);
      const float* pA = &s.m_Buf[s.m_uiPos * 2];
      pLeft[f] = pA[0] + (pA[2] - pA[0]) * fT;
      pRight[f] = pA[1] + (pA[3] - pA[1]) * fT;

      s.m_fFrac += fPitch * static_cast<double>(s.m_uiRate) / static_cast<double>(ctx.m_uiSampleRate);
      const double fWhole = plMath::Floor(s.m_fFrac);
      s.m_uiPos += static_cast<plUInt32>(fWhole);
      s.m_fFrac -= fWhole;
    }
  }

  const Pin s_RandomClipIn[] = {
    {"Next", T::Trigger, 0.0f, nullptr, false, "Picks another clip."},
    {"Clip 1", T::Clip, -1.0f},
    {"Clip 2", T::Clip, -1.0f},
    {"Clip 3", T::Clip, -1.0f},
    {"Clip 4", T::Clip, -1.0f},
    {"Mode", T::Int, 1.0f, "Random|Shuffle|Sequential", true, "Shuffle never repeats the clip it picked last."},
  };
  const Pin s_RandomClipOut[] = {
    {"Clip", T::Clip},
    {"Index", T::Int},
  };

  struct RandomClipState
  {
    plInt32 m_iLast = -1;
    plInt32 m_iCursor = 0;
  };

  void RandomClipPick(plAudioGraphOpContext& ctx)
  {
    RandomClipState& s = ctx.State<RandomClipState>();
    plInt32 valid[4];
    plUInt32 uiValid = 0;
    for (plUInt32 i = 0; i < 4; ++i)
    {
      if (ctx.FloatIn(1 + i) >= 0.0f)
        valid[uiValid++] = static_cast<plInt32>(i);
    }

    if (uiValid == 0)
    {
      ctx.SetOut(0, -1.0f);
      ctx.SetOut(1, -1.0f);
      return;
    }

    plInt32 iPick = valid[0];
    switch (static_cast<plInt32>(ctx.Constant(5)))
    {
      case 2: // sequential
        iPick = valid[s.m_iCursor % uiValid];
        s.m_iCursor = (s.m_iCursor + 1) % static_cast<plInt32>(uiValid);
        break;
      case 1: // shuffle
        if (uiValid > 1)
        {
          do
          {
            iPick = valid[ctx.Rng().UIntInRange(uiValid)];
          } while (iPick == s.m_iLast);
          break;
        }
        [[fallthrough]];
      default:
        iPick = valid[ctx.Rng().UIntInRange(uiValid)];
        break;
    }

    s.m_iLast = iPick;
    ctx.SetOut(0, ctx.FloatIn(1 + iPick));
    ctx.SetOut(1, static_cast<float>(iPick));
  }

  void RandomClipProcess(plAudioGraphOpContext& ctx)
  {
    if (ctx.TriggersIn(0).m_uiCount > 0)
      RandomClipPick(ctx);
  }

  const Pin s_SelectClipIn[] = {
    {"Index", T::Int, 0.0f},
    {"Clip 0", T::Clip, -1.0f},
    {"Clip 1", T::Clip, -1.0f},
    {"Clip 2", T::Clip, -1.0f},
    {"Clip 3", T::Clip, -1.0f},
  };
  const Pin s_ClipOut[] = {{"Clip", T::Clip}};

  void SelectClipProcess(plAudioGraphOpContext& ctx)
  {
    const plInt32 iIndex = plMath::Clamp(ctx.IntIn(0), 0, 3);
    ctx.SetOut(0, ctx.FloatIn(1 + iIndex));
  }

  // Oscillator: polyBLEP band-limited saw and square, plain sine and triangle

  const Pin s_OscIn[] = {
    {"Frequency", T::Float, 440.0f, nullptr, false, "Hz."},
    {"Shape", T::Int, 0.0f, "Sine|Saw|Square|Triangle", false},
    {"Phase Reset", T::Trigger, 0.0f, nullptr, false, "Restarts the waveform at this frame."},
    {"Pulse Width", T::Float, 0.5f, nullptr, false, "Square only: the share of the period that is high."},
  };
  const Pin s_AudioOut[] = {{"Audio", T::Audio}};

  struct OscState
  {
    double m_fPhase = 0.0;
    Ramp m_Freq;
  };

  float PolyBlep(double t, double dt)
  {
    if (t < dt)
    {
      t /= dt;
      return static_cast<float>(t + t - t * t - 1.0);
    }
    if (t > 1.0 - dt)
    {
      t = (t - 1.0) / dt;
      return static_cast<float>(t * t + t + t + 1.0);
    }
    return 0.0f;
  }

  void OscProcess(plAudioGraphOpContext& ctx)
  {
    OscState& s = ctx.State<OscState>();
    float* pOut = ctx.AudioOut(0);
    const plInt32 iShape = ctx.IntIn(1);
    const plAudioGraphTriggers& reset = ctx.TriggersIn(2);
    const double fPw = plMath::Clamp(static_cast<double>(ctx.FloatIn(3)), 0.01, 0.99);
    const float fNyquist = 0.5f * static_cast<float>(ctx.m_uiSampleRate);

    float fFreq, fStep;
    s.m_Freq.Begin(plMath::Clamp(ctx.FloatIn(0), 0.0f, fNyquist), ctx.m_uiFrames, fFreq, fStep);

    plUInt32 uiReset = 0;
    const double fInvRate = 1.0 / static_cast<double>(ctx.m_uiSampleRate);

    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f, fFreq += fStep)
    {
      while (uiReset < reset.m_uiCount && reset.m_Frames[uiReset] == f)
      {
        s.m_fPhase = 0.0;
        ++uiReset;
      }

      const double dt = static_cast<double>(fFreq) * fInvRate;
      const double t = s.m_fPhase;
      float fValue = 0.0f;

      switch (iShape)
      {
        case 1: // saw
          fValue = static_cast<float>(2.0 * t - 1.0) - PolyBlep(t, dt);
          break;
        case 2: // square
        {
          fValue = (t < fPw) ? 1.0f : -1.0f;
          fValue += PolyBlep(t, dt);
          double t2 = t + 1.0 - fPw;
          t2 -= plMath::Floor(t2);
          fValue -= PolyBlep(t2, dt);
          break;
        }
        case 3: // triangle
          fValue = static_cast<float>(4.0 * plMath::Abs(t - 0.5) - 1.0);
          break;
        default: // sine
          fValue = plMath::Sin(plAngle::MakeFromRadian(static_cast<float>(2.0 * t) * Pi));
          break;
      }

      pOut[f] = fValue;
      s.m_fPhase += dt;
      s.m_fPhase -= plMath::Floor(s.m_fPhase);
    }
  }

  const Pin s_NoiseIn[] = {
    {"Type", T::Int, 0.0f, "White|Pink", true},
    {"Seed", T::Int, 0.0f, nullptr, true, "0 picks a new seed per voice."},
  };

  struct NoiseState
  {
    plUInt32 m_uiState = 1;
    float m_B[3] = {};
  };

  void NoiseInit(plAudioGraphOpContext& ctx)
  {
    NoiseState& s = ctx.State<NoiseState>();
    const plInt32 iSeed = static_cast<plInt32>(ctx.Constant(1));
    s.m_uiState = (iSeed != 0) ? static_cast<plUInt32>(iSeed) * 2654435761u : ctx.Rng().UInt();
    if (s.m_uiState == 0)
      s.m_uiState = 1;
  }

  void NoiseProcess(plAudioGraphOpContext& ctx)
  {
    NoiseState& s = ctx.State<NoiseState>();
    float* pOut = ctx.AudioOut(0);
    const bool bPink = static_cast<plInt32>(ctx.Constant(0)) == 1;

    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      // xorshift32
      plUInt32 x = s.m_uiState;
      x ^= x << 13;
      x ^= x >> 17;
      x ^= x << 5;
      s.m_uiState = x;
      const float fWhite = static_cast<float>(x) * (2.0f / 4294967295.0f) - 1.0f;

      if (bPink)
      {
        // Paul Kellet's economy filter
        s.m_B[0] = 0.99765f * s.m_B[0] + fWhite * 0.0990460f;
        s.m_B[1] = 0.96300f * s.m_B[1] + fWhite * 0.2965164f;
        s.m_B[2] = 0.57000f * s.m_B[2] + fWhite * 1.0526913f;
        pOut[f] = (s.m_B[0] + s.m_B[1] + s.m_B[2] + fWhite * 0.1848f) * 0.25f;
      }
      else
      {
        pOut[f] = fWhite;
      }
    }
  }

  // ---------------------------------------------------------------------------------------------
  // Envelopes
  // ---------------------------------------------------------------------------------------------

  const Pin s_AdIn[] = {
    {"Trigger", T::Trigger},
    {"Attack", T::Float, 0.005f, nullptr, false, "Seconds from 0 to 1."},
    {"Decay", T::Float, 0.25f, nullptr, false, "Seconds from 1 back to 0."},
  };
  const Pin s_AdOut[] = {
    {"Envelope", T::Float},
    {"On Done", T::Trigger},
  };

  struct EnvState
  {
    plInt32 m_iStage = 0; // 0 idle, 1 attack, 2 decay, 3 sustain, 4 release
    float m_fLevel = 0.0f;
    float m_fReleaseFrom = 0.0f;
  };

  void AdProcess(plAudioGraphOpContext& ctx)
  {
    EnvState& s = ctx.State<EnvState>();
    const plAudioGraphTriggers& trig = ctx.TriggersIn(0);
    plAudioGraphTriggers& done = ctx.TriggersOut(1);
    const float fRate = static_cast<float>(ctx.m_uiSampleRate);
    const float fAttackStep = 1.0f / plMath::Max(ctx.FloatIn(1) * fRate, 1.0f);
    const float fDecayStep = 1.0f / plMath::Max(ctx.FloatIn(2) * fRate, 1.0f);

    plUInt32 uiTrig = 0;
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      while (uiTrig < trig.m_uiCount && trig.m_Frames[uiTrig] == f)
      {
        s.m_iStage = 1;
        ++uiTrig;
      }

      if (s.m_iStage == 1)
      {
        s.m_fLevel += fAttackStep;
        if (s.m_fLevel >= 1.0f)
        {
          s.m_fLevel = 1.0f;
          s.m_iStage = 2;
        }
      }
      else if (s.m_iStage == 2)
      {
        s.m_fLevel -= fDecayStep;
        if (s.m_fLevel <= 0.0f)
        {
          s.m_fLevel = 0.0f;
          s.m_iStage = 0;
          done.Add(f);
        }
      }
    }

    ctx.SetOut(0, s.m_fLevel);
  }

  const Pin s_AdsrIn[] = {
    {"Attack", T::Trigger, 0.0f, nullptr, false, "Starts the attack at this frame."},
    {"Release", T::Trigger, 0.0f, nullptr, false, "Starts the release at this frame."},
    {"A", T::Float, 0.005f, nullptr, false, "Attack seconds."},
    {"D", T::Float, 0.2f, nullptr, false, "Decay seconds."},
    {"S", T::Float, 0.7f, nullptr, false, "Sustain level 0..1; 0 ends after the decay."},
    {"R", T::Float, 0.3f, nullptr, false, "Release seconds."},
  };
  const Pin s_AdsrOut[] = {
    {"Envelope", T::Audio},
    {"On Done", T::Trigger},
  };

  void AdsrProcess(plAudioGraphOpContext& ctx)
  {
    EnvState& s = ctx.State<EnvState>();
    float* pOut = ctx.AudioOut(0);
    const plAudioGraphTriggers& attack = ctx.TriggersIn(0);
    const plAudioGraphTriggers& release = ctx.TriggersIn(1);
    plAudioGraphTriggers& done = ctx.TriggersOut(1);

    const float fRate = static_cast<float>(ctx.m_uiSampleRate);
    const float fSustain = plMath::Clamp(ctx.FloatIn(4), 0.0f, 1.0f);
    const float fAttackStep = 1.0f / plMath::Max(ctx.FloatIn(2) * fRate, 1.0f);
    const float fDecayStep = (1.0f - fSustain) / plMath::Max(ctx.FloatIn(3) * fRate, 1.0f);
    const float fReleaseFrames = plMath::Max(ctx.FloatIn(5) * fRate, 1.0f);

    plUInt32 uiA = 0;
    plUInt32 uiR = 0;
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      while (uiA < attack.m_uiCount && attack.m_Frames[uiA] == f)
      {
        s.m_iStage = 1;
        ++uiA;
      }
      while (uiR < release.m_uiCount && release.m_Frames[uiR] == f)
      {
        if (s.m_iStage != 0)
        {
          s.m_iStage = 4;
          s.m_fReleaseFrom = s.m_fLevel;
        }
        ++uiR;
      }

      switch (s.m_iStage)
      {
        case 1:
          s.m_fLevel += fAttackStep;
          if (s.m_fLevel >= 1.0f)
          {
            s.m_fLevel = 1.0f;
            s.m_iStage = 2;
          }
          break;
        case 2:
          s.m_fLevel -= fDecayStep;
          if (s.m_fLevel <= fSustain)
          {
            s.m_fLevel = fSustain;
            s.m_iStage = 3;
            if (fSustain <= 0.0001f)
            {
              s.m_fLevel = 0.0f;
              s.m_iStage = 0;
              done.Add(f);
            }
          }
          break;
        case 4:
          s.m_fLevel -= s.m_fReleaseFrom / fReleaseFrames;
          if (s.m_fLevel <= 0.0f)
          {
            s.m_fLevel = 0.0f;
            s.m_iStage = 0;
            done.Add(f);
          }
          break;
        default:
          break;
      }

      pOut[f] = s.m_fLevel;
    }
  }

  // ---------------------------------------------------------------------------------------------
  // Filters
  // ---------------------------------------------------------------------------------------------

  const Pin s_BiquadIn[] = {
    {"In", T::Audio},
    {"Type", T::Int, 0.0f, "Low Pass|High Pass|Band Pass|Notch|Low Shelf|High Shelf|Peak", false},
    {"Cutoff", T::Float, 1000.0f, nullptr, false, "Hz."},
    {"Q", T::Float, 0.707f, nullptr, false, "Resonance; 0.707 is flat."},
    {"Gain", T::Float, 0.0f, nullptr, false, "dB, for the shelves and the peak."},
  };
  const Pin s_OutAudio[] = {{"Out", T::Audio}};

  struct BiquadState
  {
    float m_fB0 = 1, m_fB1 = 0, m_fB2 = 0, m_fA1 = 0, m_fA2 = 0;
    float m_fZ1 = 0, m_fZ2 = 0;
    float m_fLastCutoff = -1, m_fLastQ = -1, m_fLastGain = -1;
    plInt32 m_iLastType = -1;
    bool m_bReady = false; ///< the state starts zeroed: false until the coefficients were computed once
  };

  void BiquadCoefficients(BiquadState& s, plInt32 iType, float fCutoff, float fQ, float fGainDb, float fRate)
  {
    // RBJ audio EQ cookbook
    const float w0 = 2.0f * Pi * plMath::Clamp(fCutoff, 10.0f, 0.49f * fRate) / fRate;
    const float fCos = plMath::Cos(plAngle::MakeFromRadian(w0));
    const float fSin = plMath::Sin(plAngle::MakeFromRadian(w0));
    const float fAlpha = fSin / (2.0f * plMath::Max(fQ, 0.05f));
    const float A = plMath::Pow(10.0f, fGainDb / 40.0f);

    float b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    switch (iType)
    {
      case 1: // high pass
        b0 = (1 + fCos) / 2;
        b1 = -(1 + fCos);
        b2 = (1 + fCos) / 2;
        a0 = 1 + fAlpha;
        a1 = -2 * fCos;
        a2 = 1 - fAlpha;
        break;
      case 2: // band pass (0 dB peak)
        b0 = fAlpha;
        b1 = 0;
        b2 = -fAlpha;
        a0 = 1 + fAlpha;
        a1 = -2 * fCos;
        a2 = 1 - fAlpha;
        break;
      case 3: // notch
        b0 = 1;
        b1 = -2 * fCos;
        b2 = 1;
        a0 = 1 + fAlpha;
        a1 = -2 * fCos;
        a2 = 1 - fAlpha;
        break;
      case 4: // low shelf
      {
        const float fSq = 2.0f * plMath::Sqrt(A) * fAlpha;
        b0 = A * ((A + 1) - (A - 1) * fCos + fSq);
        b1 = 2 * A * ((A - 1) - (A + 1) * fCos);
        b2 = A * ((A + 1) - (A - 1) * fCos - fSq);
        a0 = (A + 1) + (A - 1) * fCos + fSq;
        a1 = -2 * ((A - 1) + (A + 1) * fCos);
        a2 = (A + 1) + (A - 1) * fCos - fSq;
        break;
      }
      case 5: // high shelf
      {
        const float fSq = 2.0f * plMath::Sqrt(A) * fAlpha;
        b0 = A * ((A + 1) + (A - 1) * fCos + fSq);
        b1 = -2 * A * ((A - 1) + (A + 1) * fCos);
        b2 = A * ((A + 1) + (A - 1) * fCos - fSq);
        a0 = (A + 1) - (A - 1) * fCos + fSq;
        a1 = 2 * ((A - 1) - (A + 1) * fCos);
        a2 = (A + 1) - (A - 1) * fCos - fSq;
        break;
      }
      case 6: // peak
        b0 = 1 + fAlpha * A;
        b1 = -2 * fCos;
        b2 = 1 - fAlpha * A;
        a0 = 1 + fAlpha / A;
        a1 = -2 * fCos;
        a2 = 1 - fAlpha / A;
        break;
      default: // low pass
        b0 = (1 - fCos) / 2;
        b1 = 1 - fCos;
        b2 = (1 - fCos) / 2;
        a0 = 1 + fAlpha;
        a1 = -2 * fCos;
        a2 = 1 - fAlpha;
        break;
    }

    s.m_fB0 = b0 / a0;
    s.m_fB1 = b1 / a0;
    s.m_fB2 = b2 / a0;
    s.m_fA1 = a1 / a0;
    s.m_fA2 = a2 / a0;
  }

  void BiquadProcess(plAudioGraphOpContext& ctx)
  {
    BiquadState& s = ctx.State<BiquadState>();
    const float* pIn = ctx.AudioIn(0);
    float* pOut = ctx.AudioOut(0);

    const plInt32 iType = ctx.IntIn(1);
    const float fCutoff = ctx.FloatIn(2);
    const float fQ = ctx.FloatIn(3);
    const float fGain = ctx.FloatIn(4);

    if (!s.m_bReady || iType != s.m_iLastType || fCutoff != s.m_fLastCutoff || fQ != s.m_fLastQ || fGain != s.m_fLastGain)
    {
      s.m_bReady = true;
      BiquadCoefficients(s, iType, fCutoff, fQ, fGain, static_cast<float>(ctx.m_uiSampleRate));
      s.m_iLastType = iType;
      s.m_fLastCutoff = fCutoff;
      s.m_fLastQ = fQ;
      s.m_fLastGain = fGain;
    }

    float z1 = s.m_fZ1, z2 = s.m_fZ2;
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      const float x = pIn[f];
      const float y = s.m_fB0 * x + z1;
      z1 = s.m_fB1 * x - s.m_fA1 * y + z2;
      z2 = s.m_fB2 * x - s.m_fA2 * y;
      pOut[f] = y;
    }
    s.m_fZ1 = z1;
    s.m_fZ2 = z2;
  }

  const Pin s_SmoothIn[] = {
    {"In", T::Float, 0.0f},
    {"Time", T::Float, 0.05f, nullptr, false, "Seconds to get most of the way to a new value."},
  };
  const Pin s_OutFloat[] = {{"Out", T::Float}};

  struct SmoothState
  {
    float m_fValue = 0.0f;
    bool m_bSet = false;
  };

  void SmoothProcess(plAudioGraphOpContext& ctx)
  {
    SmoothState& s = ctx.State<SmoothState>();
    const float fTarget = ctx.FloatIn(0);
    const float fTime = ctx.FloatIn(1);

    if (!s.m_bSet || fTime <= 0.0f)
    {
      s.m_fValue = fTarget;
      s.m_bSet = true;
    }
    else
    {
      const float fBlock = static_cast<float>(ctx.m_uiFrames) / static_cast<float>(ctx.m_uiSampleRate);
      s.m_fValue += (fTarget - s.m_fValue) * (1.0f - plMath::Exp(-fBlock / fTime));
    }

    ctx.SetOut(0, s.m_fValue);
  }

  // ---------------------------------------------------------------------------------------------
  // Effects
  // ---------------------------------------------------------------------------------------------

  const Pin s_DelayIn[] = {
    {"In", T::Audio},
    {"Time", T::Float, 0.25f, nullptr, false, "Seconds."},
    {"Feedback", T::Float, 0.3f, nullptr, false, "0..0.95: how much of the echo is fed back."},
    {"Mix", T::Float, 0.3f, nullptr, false, "0 = dry only, 1 = echo only."},
    {"Max Time", T::Float, 1.0f, nullptr, true, "The longest Time the delay can be set to (memory per voice)."},
  };

  struct DelayState
  {
    plUInt32 m_uiSize = 0;
    plUInt32 m_uiWrite = 0;
    Ramp m_Time;
    // followed by m_uiSize floats
    float* Buffer() { return reinterpret_cast<float*>(this + 1); }
  };

  plUInt32 DelayStateSize(const float* pConstants, plUInt32 uiSampleRate)
  {
    const float fMax = plMath::Clamp(pConstants[4], 0.01f, 5.0f);
    return sizeof(DelayState) + (static_cast<plUInt32>(fMax * static_cast<float>(uiSampleRate)) + 4) * sizeof(float);
  }

  void DelayInit(plAudioGraphOpContext& ctx)
  {
    DelayState& s = ctx.State<DelayState>();
    const float fMax = plMath::Clamp(ctx.Constant(4), 0.01f, 5.0f);
    s.m_uiSize = static_cast<plUInt32>(fMax * static_cast<float>(ctx.m_uiSampleRate)) + 4;
  }

  void DelayProcess(plAudioGraphOpContext& ctx)
  {
    DelayState& s = ctx.State<DelayState>();
    float* pBuf = s.Buffer();
    const float* pIn = ctx.AudioIn(0);
    float* pOut = ctx.AudioOut(0);
    const float fRate = static_cast<float>(ctx.m_uiSampleRate);
    const float fFeedback = plMath::Clamp(ctx.FloatIn(2), 0.0f, 0.95f);
    const float fMix = plMath::Clamp(ctx.FloatIn(3), 0.0f, 1.0f);
    const float fMaxDelay = static_cast<float>(s.m_uiSize - 2);

    float fDelay, fStep;
    s.m_Time.Begin(plMath::Clamp(ctx.FloatIn(1) * fRate, 1.0f, fMaxDelay), ctx.m_uiFrames, fDelay, fStep);

    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f, fDelay += fStep)
    {
      float fRead = static_cast<float>(s.m_uiWrite) - fDelay;
      if (fRead < 0.0f)
        fRead += static_cast<float>(s.m_uiSize);
      const plUInt32 i0 = static_cast<plUInt32>(fRead) % s.m_uiSize;
      const plUInt32 i1 = (i0 + 1) % s.m_uiSize;
      const float fT = fRead - plMath::Floor(fRead);
      const float fWet = pBuf[i0] + (pBuf[i1] - pBuf[i0]) * fT;

      pBuf[s.m_uiWrite] = pIn[f] + fWet * fFeedback;
      s.m_uiWrite = (s.m_uiWrite + 1) % s.m_uiSize;
      pOut[f] = pIn[f] * (1.0f - fMix) + fWet * fMix;
    }
  }

  // ---------------------------------------------------------------------------------------------
  // Mix
  // ---------------------------------------------------------------------------------------------

  const Pin s_MixerIn[] = {
    {"In 1", T::Audio},
    {"Gain 1", T::Float, 1.0f, nullptr, false, "Linear: 1 is unchanged, 0.5 is about -6 dB."},
    {"In 2", T::Audio},
    {"Gain 2", T::Float, 1.0f},
    {"In 3", T::Audio},
    {"Gain 3", T::Float, 1.0f},
    {"In 4", T::Audio},
    {"Gain 4", T::Float, 1.0f},
  };

  struct MixerState
  {
    Ramp m_Gains[4];
  };

  void MixerProcess(plAudioGraphOpContext& ctx)
  {
    MixerState& s = ctx.State<MixerState>();
    float* pOut = ctx.AudioOut(0);
    plMemoryUtils::ZeroFill(pOut, ctx.m_uiFrames);

    for (plUInt32 k = 0; k < 4; ++k)
    {
      float fGain, fStep;
      s.m_Gains[k].Begin(ctx.FloatIn(2 * k + 1), ctx.m_uiFrames, fGain, fStep);

      if (ctx.m_pOp->m_Inputs[2 * k] == 0)
        continue;

      const float* pIn = ctx.AudioIn(2 * k);
      for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f, fGain += fStep)
        pOut[f] += pIn[f] * fGain;
    }
  }

  const Pin s_GainIn[] = {
    {"In", T::Audio},
    {"Gain", T::Float, 0.0f, nullptr, false, "dB; 0 is unchanged."},
  };

  struct RampState
  {
    Ramp m_Ramp;
    Ramp m_Ramp2;
  };

  void GainProcess(plAudioGraphOpContext& ctx)
  {
    RampState& s = ctx.State<RampState>();
    const float* pIn = ctx.AudioIn(0);
    float* pOut = ctx.AudioOut(0);
    float fGain, fStep;
    s.m_Ramp.Begin(DbToLinear(ctx.FloatIn(1)), ctx.m_uiFrames, fGain, fStep);
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f, fGain += fStep)
      pOut[f] = pIn[f] * fGain;
  }

  const Pin s_MulAudioIn[] = {{"A", T::Audio}, {"B", T::Audio}};

  void MulAudioProcess(plAudioGraphOpContext& ctx)
  {
    const float* pA = ctx.AudioIn(0);
    const float* pB = ctx.AudioIn(1);
    float* pOut = ctx.AudioOut(0);
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
      pOut[f] = pA[f] * pB[f];
  }

  const Pin s_PanIn[] = {
    {"In", T::Audio},
    {"Pan", T::Float, 0.0f, nullptr, false, "-1 left, 0 centre, 1 right (equal power)."},
  };
  const Pin s_PanOut[] = {{"Left", T::Audio}, {"Right", T::Audio}};

  void PanProcess(plAudioGraphOpContext& ctx)
  {
    RampState& s = ctx.State<RampState>();
    const float* pIn = ctx.AudioIn(0);
    float* pL = ctx.AudioOut(0);
    float* pR = ctx.AudioOut(1);
    const float fAngle = (plMath::Clamp(ctx.FloatIn(1), -1.0f, 1.0f) + 1.0f) * Pi * 0.25f;
    float fL, fLStep, fR, fRStep;
    s.m_Ramp.Begin(plMath::Cos(plAngle::MakeFromRadian(fAngle)), ctx.m_uiFrames, fL, fLStep);
    s.m_Ramp2.Begin(plMath::Sin(plAngle::MakeFromRadian(fAngle)), ctx.m_uiFrames, fR, fRStep);
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f, fL += fLStep, fR += fRStep)
    {
      pL[f] = pIn[f] * fL;
      pR[f] = pIn[f] * fR;
    }
  }

  const Pin s_FloatToAudioIn[] = {{"In", T::Float, 0.0f}};

  void FloatToAudioProcess(plAudioGraphOpContext& ctx)
  {
    RampState& s = ctx.State<RampState>();
    float* pOut = ctx.AudioOut(0);
    float fValue, fStep;
    s.m_Ramp.Begin(ctx.FloatIn(0), ctx.m_uiFrames, fValue, fStep);
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f, fValue += fStep)
      pOut[f] = fValue;
  }

  // ---------------------------------------------------------------------------------------------
  // Maths
  // ---------------------------------------------------------------------------------------------

  const Pin s_MapRangeIn[] = {
    {"Value", T::Float, 0.0f},
    {"In Min", T::Float, 0.0f},
    {"In Max", T::Float, 1.0f},
    {"Out Min", T::Float, 0.0f},
    {"Out Max", T::Float, 1.0f},
    {"Clamp", T::Bool, 1.0f},
  };

  void MapRangeProcess(plAudioGraphOpContext& ctx)
  {
    const float fInMin = ctx.FloatIn(1);
    const float fInMax = ctx.FloatIn(2);
    float fT = (fInMax != fInMin) ? (ctx.FloatIn(0) - fInMin) / (fInMax - fInMin) : 0.0f;
    if (ctx.BoolIn(5))
      fT = plMath::Clamp(fT, 0.0f, 1.0f);
    ctx.SetOut(0, ctx.FloatIn(3) + fT * (ctx.FloatIn(4) - ctx.FloatIn(3)));
  }

  const Pin s_MulFloatIn[] = {{"A", T::Float, 1.0f}, {"B", T::Float, 1.0f}};
  const Pin s_AddFloatIn[] = {{"A", T::Float, 0.0f}, {"B", T::Float, 0.0f}};

  void MulFloatProcess(plAudioGraphOpContext& ctx) { ctx.SetOut(0, ctx.FloatIn(0) * ctx.FloatIn(1)); }
  void AddFloatProcess(plAudioGraphOpContext& ctx) { ctx.SetOut(0, ctx.FloatIn(0) + ctx.FloatIn(1)); }

  const Pin s_RandomFloatIn[] = {
    {"Next", T::Trigger, 0.0f, nullptr, false, "Rolls a new value (the voice starts with one)."},
    {"Min", T::Float, 0.0f},
    {"Max", T::Float, 1.0f},
  };
  const Pin s_RandomFloatOut[] = {{"Value", T::Float}};

  void RandomFloatInit(plAudioGraphOpContext& ctx) { ctx.SetOut(0, ctx.Rng().FloatMinMax(ctx.FloatIn(1), plMath::Max(ctx.FloatIn(1), ctx.FloatIn(2)))); }

  void RandomFloatProcess(plAudioGraphOpContext& ctx)
  {
    if (ctx.TriggersIn(0).m_uiCount > 0)
      ctx.SetOut(0, ctx.Rng().FloatMinMax(ctx.FloatIn(1), plMath::Max(ctx.FloatIn(1), ctx.FloatIn(2))));
  }

  // ---------------------------------------------------------------------------------------------
  // Triggers
  // ---------------------------------------------------------------------------------------------

  const Pin s_RepeatIn[] = {
    {"Start", T::Trigger, 0.0f, nullptr, false, "Fires right away, then every Period."},
    {"Stop", T::Trigger},
    {"Period", T::Float, 0.5f, nullptr, false, "Seconds."},
  };
  const Pin s_TrigOut[] = {{"Out", T::Trigger}};

  struct RepeatState
  {
    bool m_bRunning = false;
    double m_fCountdown = 0.0;
  };

  void RepeatProcess(plAudioGraphOpContext& ctx)
  {
    RepeatState& s = ctx.State<RepeatState>();
    const plAudioGraphTriggers& start = ctx.TriggersIn(0);
    const plAudioGraphTriggers& stop = ctx.TriggersIn(1);
    plAudioGraphTriggers& out = ctx.TriggersOut(0);
    const double fPeriod = plMath::Max(static_cast<double>(ctx.FloatIn(2)), 0.001) * static_cast<double>(ctx.m_uiSampleRate);

    plUInt32 uiStart = 0;
    plUInt32 uiStop = 0;
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      bool bFired = false;
      while (uiStop < stop.m_uiCount && stop.m_Frames[uiStop] == f)
      {
        s.m_bRunning = false;
        ++uiStop;
      }
      while (uiStart < start.m_uiCount && start.m_Frames[uiStart] == f)
      {
        s.m_bRunning = true;
        s.m_fCountdown = fPeriod;
        bFired = true;
        ++uiStart;
      }

      if (bFired)
      {
        out.Add(f);
        continue;
      }

      if (s.m_bRunning)
      {
        s.m_fCountdown -= 1.0;
        if (s.m_fCountdown <= 0.0)
        {
          out.Add(f);
          s.m_fCountdown += fPeriod;
        }
      }
    }
  }

  const Pin s_TrigDelayIn[] = {
    {"In", T::Trigger},
    {"Delay", T::Float, 0.1f, nullptr, false, "Seconds."},
  };

  struct TrigDelayState
  {
    static constexpr plUInt32 Max = 16;
    plUInt64 m_Due[Max] = {};
    plUInt32 m_uiCount = 0;
  };

  void TrigDelayProcess(plAudioGraphOpContext& ctx)
  {
    TrigDelayState& s = ctx.State<TrigDelayState>();
    const plAudioGraphTriggers& in = ctx.TriggersIn(0);
    plAudioGraphTriggers& out = ctx.TriggersOut(0);
    const plUInt64 uiDelay = static_cast<plUInt64>(plMath::Max(ctx.FloatIn(1), 0.0f) * static_cast<float>(ctx.m_uiSampleRate) + 0.5f);

    for (plUInt32 i = 0; i < in.m_uiCount && s.m_uiCount < TrigDelayState::Max; ++i)
      s.m_Due[s.m_uiCount++] = ctx.m_uiBlockStart + in.m_Frames[i] + uiDelay;

    const plUInt64 uiEnd = ctx.m_uiBlockStart + ctx.m_uiFrames;
    for (plUInt32 i = 0; i < s.m_uiCount;)
    {
      if (s.m_Due[i] < uiEnd)
      {
        out.Add(static_cast<plUInt32>(s.m_Due[i] > ctx.m_uiBlockStart ? s.m_Due[i] - ctx.m_uiBlockStart : 0));
        s.m_Due[i] = s.m_Due[--s.m_uiCount];
      }
      else
      {
        ++i;
      }
    }
  }

  const Pin s_TrigRandomIn[] = {
    {"In", T::Trigger},
    {"Probability", T::Float, 0.5f, nullptr, false, "0..1: the chance each trigger passes."},
  };

  void TrigRandomProcess(plAudioGraphOpContext& ctx)
  {
    const plAudioGraphTriggers& in = ctx.TriggersIn(0);
    plAudioGraphTriggers& out = ctx.TriggersOut(0);
    const float fChance = ctx.FloatIn(1);
    for (plUInt32 i = 0; i < in.m_uiCount; ++i)
    {
      if (ctx.Rng().FloatZeroToOneExclusive() < fChance)
        out.Add(in.m_Frames[i]);
    }
  }

  const Pin s_TrigAnyIn[] = {{"In 1", T::Trigger}, {"In 2", T::Trigger}, {"In 3", T::Trigger}, {"In 4", T::Trigger}};

  void TrigAnyProcess(plAudioGraphOpContext& ctx)
  {
    plAudioGraphTriggers& out = ctx.TriggersOut(0);
    for (plUInt32 i = 0; i < 4; ++i)
      out.Merge(ctx.TriggersIn(i));
  }

  const Pin s_CounterIn[] = {
    {"In", T::Trigger},
    {"Reset", T::Trigger},
    {"Count", T::Int, 4.0f, nullptr, false, "Out fires on every Count-th trigger."},
  };
  const Pin s_CounterOut[] = {{"Out", T::Trigger}, {"Value", T::Int}};

  struct CounterState
  {
    plInt32 m_iValue = 0;
  };

  void CounterProcess(plAudioGraphOpContext& ctx)
  {
    CounterState& s = ctx.State<CounterState>();
    const plAudioGraphTriggers& in = ctx.TriggersIn(0);
    const plAudioGraphTriggers& reset = ctx.TriggersIn(1);
    plAudioGraphTriggers& out = ctx.TriggersOut(0);
    const plInt32 iCount = plMath::Max(ctx.IntIn(2), 1);

    plUInt32 i = 0, r = 0;
    while (i < in.m_uiCount || r < reset.m_uiCount)
    {
      // a reset at the same frame as a trigger comes first
      if (r < reset.m_uiCount && (i >= in.m_uiCount || reset.m_Frames[r] <= in.m_Frames[i]))
      {
        s.m_iValue = 0;
        ++r;
        continue;
      }

      s.m_iValue = (s.m_iValue + 1) % iCount;
      if (s.m_iValue == 0)
        out.Add(in.m_Frames[i]);
      ++i;
    }

    ctx.SetOut(1, static_cast<float>(s.m_iValue));
  }

  // ---------------------------------------------------------------------------------------------
  // Modulation
  // ---------------------------------------------------------------------------------------------

  const Pin s_LfoIn[] = {
    {"Rate", T::Float, 1.0f, nullptr, false, "Cycles per second."},
    {"Shape", T::Int, 0.0f, "Sine|Triangle|Saw|Square|Random", false, "Random holds a new random value each cycle."},
    {"Depth", T::Float, 1.0f, nullptr, false, "The value swings this far around Offset."},
    {"Offset", T::Float, 0.0f},
    {"Phase Reset", T::Trigger},
  };
  const Pin s_LfoOut[] = {
    {"Value", T::Float, 0.0f, nullptr, false, "Offset + Depth x wave, at the end of the block."},
    {"Audio", T::Audio, 0.0f, nullptr, false, "The same, per frame (for audio-rate modulation)."},
  };

  struct LfoState
  {
    double m_fPhase = 0.0;
    float m_fRandom = 0.0f;
  };

  void LfoProcess(plAudioGraphOpContext& ctx)
  {
    LfoState& s = ctx.State<LfoState>();
    float* pOut = ctx.AudioOut(1);
    const double fInc = plMath::Max(static_cast<double>(ctx.FloatIn(0)), 0.0) / static_cast<double>(ctx.m_uiSampleRate);
    const plInt32 iShape = ctx.IntIn(1);
    const float fDepth = ctx.FloatIn(2);
    const float fOffset = ctx.FloatIn(3);
    const plAudioGraphTriggers& reset = ctx.TriggersIn(4);

    plUInt32 uiReset = 0;
    float fValue = 0.0f;
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      while (uiReset < reset.m_uiCount && reset.m_Frames[uiReset] == f)
      {
        s.m_fPhase = 0.0;
        ++uiReset;
      }

      const double t = s.m_fPhase;
      float fWave = 0.0f;
      switch (iShape)
      {
        case 1:
          fWave = static_cast<float>(1.0 - 4.0 * plMath::Abs(t - 0.5));
          break;
        case 2:
          fWave = static_cast<float>(2.0 * t - 1.0);
          break;
        case 3:
          fWave = (t < 0.5) ? 1.0f : -1.0f;
          break;
        case 4:
          fWave = s.m_fRandom;
          break;
        default:
          fWave = plMath::Sin(plAngle::MakeFromRadian(static_cast<float>(2.0 * t) * Pi));
          break;
      }

      fValue = fOffset + fDepth * fWave;
      pOut[f] = fValue;

      s.m_fPhase += fInc;
      if (s.m_fPhase >= 1.0)
      {
        s.m_fPhase -= plMath::Floor(s.m_fPhase);
        s.m_fRandom = ctx.Rng().FloatMinMax(-1.0f, 1.0f);
      }
    }

    ctx.SetOut(0, fValue);
  }

  // ---------------------------------------------------------------------------------------------
  // Dynamics
  // ---------------------------------------------------------------------------------------------

  float LinearToDb(float f) { return (f > 1e-6f) ? 20.0f * plMath::Log10(f) : -120.0f; }

  /// One-pole coefficient for a time constant in seconds.
  float TimeCoefficient(float fSeconds, float fRate) { return (fSeconds <= 0.0f) ? 0.0f : plMath::Exp(-1.0f / (fSeconds * fRate)); }

  const Pin s_CompressorIn[] = {
    {"In", T::Audio},
    {"Key", T::Audio, 0.0f, nullptr, false, "Optional: the level of this signal drives the gain (ducking). Without a wire, In does."},
    {"Threshold", T::Float, -18.0f, nullptr, false, "dB."},
    {"Ratio", T::Float, 4.0f, nullptr, false, "4 turns 4 dB over the threshold into 1 dB."},
    {"Attack", T::Float, 0.005f, nullptr, false, "Seconds."},
    {"Release", T::Float, 0.1f, nullptr, false, "Seconds."},
    {"Makeup", T::Float, 0.0f, nullptr, false, "dB added after the compression."},
  };
  const Pin s_DynamicsOut[] = {
    {"Out", T::Audio},
    {"Gain Reduction", T::Float, 0.0f, nullptr, false, "dB, 0 or negative."},
  };

  struct DynamicsState
  {
    float m_fEnvelope = 0.0f;
    float m_fMinGainDb = 0.0f;
  };

  void CompressorProcess(plAudioGraphOpContext& ctx)
  {
    DynamicsState& s = ctx.State<DynamicsState>();
    const float* pIn = ctx.AudioIn(0);
    const float* pKey = (ctx.m_pOp->m_Inputs[1] != 0) ? ctx.AudioIn(1) : pIn;
    float* pOut = ctx.AudioOut(0);

    const float fRate = static_cast<float>(ctx.m_uiSampleRate);
    const float fThreshold = ctx.FloatIn(2);
    const float fSlope = 1.0f - 1.0f / plMath::Max(ctx.FloatIn(3), 1.0f);
    const float fAttack = TimeCoefficient(ctx.FloatIn(4), fRate);
    const float fRelease = TimeCoefficient(ctx.FloatIn(5), fRate);
    const float fMakeup = DbToLinear(ctx.FloatIn(6));

    float fMinGainDb = 0.0f;
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      const float fLevel = plMath::Abs(pKey[f]);
      const float fCoeff = (fLevel > s.m_fEnvelope) ? fAttack : fRelease;
      s.m_fEnvelope = fLevel + fCoeff * (s.m_fEnvelope - fLevel);

      const float fOver = LinearToDb(s.m_fEnvelope) - fThreshold;
      const float fGainDb = (fOver > 0.0f) ? -fOver * fSlope : 0.0f;
      fMinGainDb = plMath::Min(fMinGainDb, fGainDb);
      pOut[f] = pIn[f] * DbToLinear(fGainDb) * fMakeup;
    }

    ctx.SetOut(1, fMinGainDb);
  }

  const Pin s_LimiterIn[] = {
    {"In", T::Audio},
    {"Ceiling", T::Float, -1.0f, nullptr, false, "dB the output never goes over."},
    {"Release", T::Float, 0.05f, nullptr, false, "Seconds the gain takes to come back."},
  };

  void LimiterProcess(plAudioGraphOpContext& ctx)
  {
    DynamicsState& s = ctx.State<DynamicsState>();
    const float* pIn = ctx.AudioIn(0);
    float* pOut = ctx.AudioOut(0);
    const float fCeiling = DbToLinear(ctx.FloatIn(1));
    const float fRelease = TimeCoefficient(ctx.FloatIn(2), static_cast<float>(ctx.m_uiSampleRate));

    float fMinGain = 1.0f;
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      // instant attack, smooth release: the envelope follows peaks at once and falls slowly
      const float fLevel = plMath::Abs(pIn[f]);
      s.m_fEnvelope = plMath::Max(fLevel, s.m_fEnvelope * fRelease);
      const float fGain = (s.m_fEnvelope > fCeiling) ? fCeiling / s.m_fEnvelope : 1.0f;
      fMinGain = plMath::Min(fMinGain, fGain);
      pOut[f] = pIn[f] * fGain;
    }

    ctx.SetOut(1, LinearToDb(fMinGain));
  }

  const Pin s_FollowerIn[] = {
    {"In", T::Audio},
    {"Attack", T::Float, 0.01f, nullptr, false, "Seconds."},
    {"Release", T::Float, 0.15f, nullptr, false, "Seconds."},
  };
  const Pin s_FollowerOut[] = {
    {"Level", T::Float, 0.0f, nullptr, false, "Linear, 0..1 for a full-scale signal."},
    {"Level dB", T::Float},
  };

  void FollowerProcess(plAudioGraphOpContext& ctx)
  {
    DynamicsState& s = ctx.State<DynamicsState>();
    const float* pIn = ctx.AudioIn(0);
    const float fRate = static_cast<float>(ctx.m_uiSampleRate);
    const float fAttack = TimeCoefficient(ctx.FloatIn(1), fRate);
    const float fRelease = TimeCoefficient(ctx.FloatIn(2), fRate);

    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      const float fLevel = plMath::Abs(pIn[f]);
      const float fCoeff = (fLevel > s.m_fEnvelope) ? fAttack : fRelease;
      s.m_fEnvelope = fLevel + fCoeff * (s.m_fEnvelope - fLevel);
    }

    ctx.SetOut(0, s.m_fEnvelope);
    ctx.SetOut(1, LinearToDb(s.m_fEnvelope));
  }

  // ---------------------------------------------------------------------------------------------
  // Effects (more)
  // ---------------------------------------------------------------------------------------------

  const Pin s_DistortionIn[] = {
    {"In", T::Audio},
    {"Mode", T::Int, 0.0f, "Soft Clip|Hard Clip|Fold", false},
    {"Drive", T::Float, 12.0f, nullptr, false, "dB of gain into the shaper."},
    {"Mix", T::Float, 1.0f, nullptr, false, "0 = dry, 1 = distorted."},
    {"Output", T::Float, 0.0f, nullptr, false, "dB after the shaper."},
  };

  void DistortionProcess(plAudioGraphOpContext& ctx)
  {
    RampState& s = ctx.State<RampState>();
    const float* pIn = ctx.AudioIn(0);
    float* pOut = ctx.AudioOut(0);
    const plInt32 iMode = ctx.IntIn(1);
    const float fMix = plMath::Clamp(ctx.FloatIn(3), 0.0f, 1.0f);
    const float fOutput = DbToLinear(ctx.FloatIn(4));

    float fDrive, fStep;
    s.m_Ramp.Begin(DbToLinear(ctx.FloatIn(2)), ctx.m_uiFrames, fDrive, fStep);

    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f, fDrive += fStep)
    {
      const float x = pIn[f] * fDrive;
      float y = 0.0f;
      switch (iMode)
      {
        case 1:
          y = plMath::Clamp(x, -1.0f, 1.0f);
          break;
        case 2:
        {
          // folds back into -1..1 like a triangle
          float t = (x + 1.0f) * 0.25f;
          t -= plMath::Floor(t);
          y = 1.0f - 4.0f * plMath::Abs(t - 0.5f);
          break;
        }
        default:
          y = static_cast<float>(std::tanh(static_cast<double>(x)));
          break;
      }
      pOut[f] = (pIn[f] * (1.0f - fMix) + y * fMix) * fOutput;
    }
  }

  const Pin s_ChorusIn[] = {
    {"In", T::Audio},
    {"Rate", T::Float, 0.8f, nullptr, false, "Hz of the delay sweep."},
    {"Depth", T::Float, 3.0f, nullptr, false, "Milliseconds the delay sweeps by."},
    {"Delay", T::Float, 15.0f, nullptr, false, "Milliseconds of the centre delay."},
    {"Mix", T::Float, 0.5f},
  };

  constexpr float ChorusMaxSeconds = 0.06f;

  struct ChorusState
  {
    plUInt32 m_uiSize = 0;
    plUInt32 m_uiWrite = 0;
    double m_fPhase = 0.0;
    float* Buffer() { return reinterpret_cast<float*>(this + 1); }
  };

  plUInt32 ChorusStateSize(const float*, plUInt32 uiSampleRate)
  {
    return sizeof(ChorusState) + (static_cast<plUInt32>(ChorusMaxSeconds * static_cast<float>(uiSampleRate)) + 4) * sizeof(float);
  }

  void ChorusInit(plAudioGraphOpContext& ctx)
  {
    ChorusState& s = ctx.State<ChorusState>();
    s.m_uiSize = static_cast<plUInt32>(ChorusMaxSeconds * static_cast<float>(ctx.m_uiSampleRate)) + 4;
  }

  void ChorusProcess(plAudioGraphOpContext& ctx)
  {
    ChorusState& s = ctx.State<ChorusState>();
    float* pBuf = s.Buffer();
    const float* pIn = ctx.AudioIn(0);
    float* pOut = ctx.AudioOut(0);
    const float fRate = static_cast<float>(ctx.m_uiSampleRate);
    const double fInc = plMath::Max(static_cast<double>(ctx.FloatIn(1)), 0.0) / static_cast<double>(fRate);
    const float fDepth = plMath::Max(ctx.FloatIn(2), 0.0f) * 0.001f * fRate;
    const float fCentre = plMath::Max(ctx.FloatIn(3), 0.5f) * 0.001f * fRate;
    const float fMix = plMath::Clamp(ctx.FloatIn(4), 0.0f, 1.0f);
    const float fMax = static_cast<float>(s.m_uiSize - 2);

    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      pBuf[s.m_uiWrite] = pIn[f];

      const float fDelay = plMath::Clamp(fCentre + fDepth * plMath::Sin(plAngle::MakeFromRadian(static_cast<float>(2.0 * s.m_fPhase) * Pi)), 1.0f, fMax);
      float fRead = static_cast<float>(s.m_uiWrite) - fDelay;
      if (fRead < 0.0f)
        fRead += static_cast<float>(s.m_uiSize);
      const plUInt32 i0 = static_cast<plUInt32>(fRead) % s.m_uiSize;
      const plUInt32 i1 = (i0 + 1) % s.m_uiSize;
      const float fT = fRead - plMath::Floor(fRead);
      const float fWet = pBuf[i0] + (pBuf[i1] - pBuf[i0]) * fT;

      s.m_uiWrite = (s.m_uiWrite + 1) % s.m_uiSize;
      s.m_fPhase += fInc;
      s.m_fPhase -= plMath::Floor(s.m_fPhase);
      pOut[f] = pIn[f] * (1.0f - fMix) + fWet * fMix;
    }
  }

  // ---------------------------------------------------------------------------------------------
  // Mix and routing (more)
  // ---------------------------------------------------------------------------------------------

  const Pin s_CrossfadeIn[] = {
    {"A", T::Audio},
    {"B", T::Audio},
    {"Mix", T::Float, 0.0f, nullptr, false, "0 = A, 1 = B (equal power between)."},
  };

  void CrossfadeProcess(plAudioGraphOpContext& ctx)
  {
    RampState& s = ctx.State<RampState>();
    const float* pA = ctx.AudioIn(0);
    const float* pB = ctx.AudioIn(1);
    float* pOut = ctx.AudioOut(0);
    const float fAngle = plMath::Clamp(ctx.FloatIn(2), 0.0f, 1.0f) * Pi * 0.5f;

    float fGa, fGaStep, fGb, fGbStep;
    s.m_Ramp.Begin(plMath::Cos(plAngle::MakeFromRadian(fAngle)), ctx.m_uiFrames, fGa, fGaStep);
    s.m_Ramp2.Begin(plMath::Sin(plAngle::MakeFromRadian(fAngle)), ctx.m_uiFrames, fGb, fGbStep);
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f, fGa += fGaStep, fGb += fGbStep)
      pOut[f] = pA[f] * fGa + pB[f] * fGb;
  }

  const Pin s_SwitchAudioIn[] = {
    {"Index", T::Int, 0.0f},
    {"In 0", T::Audio},
    {"In 1", T::Audio},
    {"In 2", T::Audio},
    {"In 3", T::Audio},
  };

  void SwitchAudioProcess(plAudioGraphOpContext& ctx)
  {
    const plInt32 iIndex = plMath::Clamp(ctx.IntIn(0), 0, 3);
    plMemoryUtils::Copy(ctx.AudioOut(0), ctx.AudioIn(1 + iIndex), ctx.m_uiFrames);
  }

  const Pin s_SelectFloatIn[] = {
    {"Index", T::Int, 0.0f},
    {"Value 0", T::Float, 0.0f},
    {"Value 1", T::Float, 0.0f},
    {"Value 2", T::Float, 0.0f},
    {"Value 3", T::Float, 0.0f},
  };

  void SelectFloatProcess(plAudioGraphOpContext& ctx) { ctx.SetOut(0, ctx.FloatIn(1 + plMath::Clamp(ctx.IntIn(0), 0, 3))); }

  // ---------------------------------------------------------------------------------------------
  // Triggers (more)
  // ---------------------------------------------------------------------------------------------

  const Pin s_SequenceIn[] = {
    {"Next", T::Trigger},
    {"Reset", T::Trigger, 0.0f, nullptr, false, "The next trigger goes to Out 1 again."},
    {"Count", T::Int, 4.0f, nullptr, false, "How many outputs take turns (1..4)."},
    {"Loop", T::Bool, 1.0f, nullptr, false, "Off: after the last output, the sequence stops until Reset."},
  };
  const Pin s_SequenceOut[] = {{"Out 1", T::Trigger}, {"Out 2", T::Trigger}, {"Out 3", T::Trigger}, {"Out 4", T::Trigger}};

  struct SequenceState
  {
    plInt32 m_iNext = 0;
  };

  void SequenceProcess(plAudioGraphOpContext& ctx)
  {
    SequenceState& s = ctx.State<SequenceState>();
    const plAudioGraphTriggers& next = ctx.TriggersIn(0);
    const plAudioGraphTriggers& reset = ctx.TriggersIn(1);
    const plInt32 iCount = plMath::Clamp(ctx.IntIn(2), 1, 4);
    const bool bLoop = ctx.BoolIn(3);

    plUInt32 n = 0, r = 0;
    while (n < next.m_uiCount || r < reset.m_uiCount)
    {
      if (r < reset.m_uiCount && (n >= next.m_uiCount || reset.m_Frames[r] <= next.m_Frames[n]))
      {
        s.m_iNext = 0;
        ++r;
        continue;
      }

      if (s.m_iNext < iCount)
        ctx.TriggersOut(s.m_iNext).Add(next.m_Frames[n]);

      ++s.m_iNext;
      if (s.m_iNext >= iCount && bLoop)
        s.m_iNext = 0;
      ++n;
    }
  }

  const Pin s_OnceIn[] = {{"In", T::Trigger}, {"Reset", T::Trigger}};

  struct OnceState
  {
    bool m_bFired = false;
  };

  void OnceProcess(plAudioGraphOpContext& ctx)
  {
    OnceState& s = ctx.State<OnceState>();
    const plAudioGraphTriggers& in = ctx.TriggersIn(0);
    const plAudioGraphTriggers& reset = ctx.TriggersIn(1);

    plUInt32 i = 0, r = 0;
    while (i < in.m_uiCount || r < reset.m_uiCount)
    {
      if (r < reset.m_uiCount && (i >= in.m_uiCount || reset.m_Frames[r] <= in.m_Frames[i]))
      {
        s.m_bFired = false;
        ++r;
        continue;
      }
      if (!s.m_bFired)
      {
        ctx.TriggersOut(0).Add(in.m_Frames[i]);
        s.m_bFired = true;
      }
      ++i;
    }
  }

  const Pin s_ThresholdIn[] = {
    {"Value", T::Float, 0.0f},
    {"Threshold", T::Float, 0.5f},
  };
  const Pin s_ThresholdOut[] = {
    {"Rising", T::Trigger, 0.0f, nullptr, false, "Value went above the threshold."},
    {"Falling", T::Trigger, 0.0f, nullptr, false, "Value went back to or below it."},
    {"Above", T::Bool},
  };

  struct ThresholdState
  {
    bool m_bKnown = false;
    bool m_bAbove = false;
  };

  void ThresholdProcess(plAudioGraphOpContext& ctx)
  {
    ThresholdState& s = ctx.State<ThresholdState>();
    const bool bAbove = ctx.FloatIn(0) > ctx.FloatIn(1);

    // the first block only learns the side: a value that starts above fires nothing
    if (s.m_bKnown && bAbove != s.m_bAbove)
      ctx.TriggersOut(bAbove ? 0 : 1).Add(0);

    s.m_bKnown = true;
    s.m_bAbove = bAbove;
    ctx.SetOut(2, bAbove ? 1.0f : 0.0f);
  }

  // ---------------------------------------------------------------------------------------------
  // Maths (more)
  // ---------------------------------------------------------------------------------------------

  const Pin s_ClampIn[] = {{"Value", T::Float, 0.0f}, {"Min", T::Float, 0.0f}, {"Max", T::Float, 1.0f}};
  void ClampProcess(plAudioGraphOpContext& ctx) { ctx.SetOut(0, plMath::Clamp(ctx.FloatIn(0), plMath::Min(ctx.FloatIn(1), ctx.FloatIn(2)), plMath::Max(ctx.FloatIn(1), ctx.FloatIn(2)))); }

  const Pin s_LerpIn[] = {{"A", T::Float, 0.0f}, {"B", T::Float, 1.0f}, {"T", T::Float, 0.5f, nullptr, false, "0 = A, 1 = B."}};
  void LerpProcess(plAudioGraphOpContext& ctx) { ctx.SetOut(0, plMath::Lerp(ctx.FloatIn(0), ctx.FloatIn(1), ctx.FloatIn(2))); }

  const Pin s_CompareIn[] = {
    {"A", T::Float, 0.0f},
    {"B", T::Float, 0.0f},
    {"Op", T::Int, 0.0f, "Greater|Less|Equal|Not Equal|Greater or Equal|Less or Equal", false},
  };
  const Pin s_BoolOut[] = {{"Result", T::Bool}};

  void CompareProcess(plAudioGraphOpContext& ctx)
  {
    const float a = ctx.FloatIn(0);
    const float b = ctx.FloatIn(1);
    bool bResult = false;
    switch (ctx.IntIn(2))
    {
      case 1:
        bResult = a < b;
        break;
      case 2:
        bResult = plMath::IsEqual(a, b, 1e-5f);
        break;
      case 3:
        bResult = !plMath::IsEqual(a, b, 1e-5f);
        break;
      case 4:
        bResult = a >= b;
        break;
      case 5:
        bResult = a <= b;
        break;
      default:
        bResult = a > b;
        break;
    }
    ctx.SetOut(0, bResult ? 1.0f : 0.0f);
  }

  const Pin s_CurveIn[] = {
    {"Value", T::Float, 0.0f},
    {"X1", T::Float, 0.0f},
    {"Y1", T::Float, 0.0f},
    {"X2", T::Float, 0.33f},
    {"Y2", T::Float, 0.1f},
    {"X3", T::Float, 0.66f},
    {"Y3", T::Float, 0.4f},
    {"X4", T::Float, 1.0f},
    {"Y4", T::Float, 1.0f},
  };

  void CurveProcess(plAudioGraphOpContext& ctx)
  {
    // four points, sorted by x; straight lines between them, flat outside
    float xs[4], ys[4];
    for (plUInt32 i = 0; i < 4; ++i)
    {
      xs[i] = ctx.FloatIn(1 + 2 * i);
      ys[i] = ctx.FloatIn(2 + 2 * i);
    }
    for (plUInt32 i = 1; i < 4; ++i)
    {
      for (plUInt32 j = i; j > 0 && xs[j - 1] > xs[j]; --j)
      {
        plMath::Swap(xs[j - 1], xs[j]);
        plMath::Swap(ys[j - 1], ys[j]);
      }
    }

    const float x = ctx.FloatIn(0);
    float y = ys[0];
    if (x >= xs[3])
      y = ys[3];
    else
    {
      for (plUInt32 i = 0; i < 3; ++i)
      {
        if (x >= xs[i] && x < xs[i + 1])
        {
          const float fSpan = xs[i + 1] - xs[i];
          y = (fSpan > 1e-6f) ? plMath::Lerp(ys[i], ys[i + 1], (x - xs[i]) / fSpan) : ys[i + 1];
          break;
        }
      }
    }
    ctx.SetOut(0, y);
  }

  const Pin s_DbIn[] = {{"dB", T::Float, 0.0f}};
  const Pin s_LinearOut[] = {{"Linear", T::Float}};
  void DbToLinearProcess(plAudioGraphOpContext& ctx) { ctx.SetOut(0, DbToLinear(ctx.FloatIn(0))); }

  const Pin s_SemitonesIn[] = {{"Semitones", T::Float, 0.0f}};
  const Pin s_RatioOut[] = {{"Ratio", T::Float}};
  void SemitonesProcess(plAudioGraphOpContext& ctx) { ctx.SetOut(0, plMath::Pow(2.0f, ctx.FloatIn(0) / 12.0f)); }

  // ---------------------------------------------------------------------------------------------
  // Reverb: eight damped feedback combs into four allpasses per channel (the right channel's lines are slightly
  // longer, which makes the tail stereo), after a pre-delay
  // ---------------------------------------------------------------------------------------------

  const Pin s_ReverbIn[] = {
    {"In", T::Audio},
    {"In R", T::Audio, 0.0f, nullptr, false, "Right channel of a stereo sound; without a wire, In feeds both."},
    {"Room Size", T::Float, 0.6f, nullptr, false, "0..1: how long the tail rings."},
    {"Damping", T::Float, 0.4f, nullptr, false, "0..1: how quickly the highs die away in the tail."},
    {"Pre-Delay", T::Float, 20.0f, nullptr, false, "Milliseconds before the tail starts (0..250)."},
    {"Width", T::Float, 1.0f, nullptr, false, "0 = the same tail on both sides, 1 = a wide stereo tail."},
    {"Mix", T::Float, 0.3f, nullptr, false, "0 = dry only, 1 = reverb only."},
  };
  const Pin s_StereoOut[] = {
    {"Audio", T::Audio},
    {"Audio R", T::Audio, 0.0f, nullptr, false, "Right channel (for stereo graphs)."},
  };

  constexpr plUInt32 ReverbCombs = 8;
  constexpr plUInt32 ReverbAllpasses = 4;
  constexpr plUInt32 s_ReverbCombTuning[ReverbCombs] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617}; // frames at 44.1 kHz
  constexpr plUInt32 s_ReverbAllpassTuning[ReverbAllpasses] = {556, 441, 341, 225};
  constexpr plUInt32 ReverbSpread = 23;
  constexpr float ReverbMaxPreDelay = 0.25f;

  struct ReverbLine
  {
    plUInt32 m_uiOffset = 0;
    plUInt32 m_uiSize = 0;
    plUInt32 m_uiPos = 0;
    float m_fStore = 0.0f; ///< the comb's damping filter
  };

  struct ReverbState
  {
    ReverbLine m_Combs[2][ReverbCombs];
    ReverbLine m_Allpasses[2][ReverbAllpasses];
    plUInt32 m_uiPreSize = 0;
    plUInt32 m_uiPreWrite = 0;
    Ramp m_Mix;
    // followed by the pre-delay, then every line's floats
    float* Buffer() { return reinterpret_cast<float*>(this + 1); }
  };

  plUInt32 ReverbLength(plUInt32 uiTuning, plUInt32 uiSampleRate)
  {
    return plMath::Max<plUInt32>(1, static_cast<plUInt32>(static_cast<plUInt64>(uiTuning) * uiSampleRate / 44100));
  }

  plUInt32 ReverbFloats(plUInt32 uiSampleRate)
  {
    plUInt32 uiFloats = static_cast<plUInt32>(ReverbMaxPreDelay * static_cast<float>(uiSampleRate)) + 2;
    for (plUInt32 c = 0; c < 2; ++c)
    {
      for (plUInt32 uiTuning : s_ReverbCombTuning)
        uiFloats += ReverbLength(uiTuning + c * ReverbSpread, uiSampleRate);
      for (plUInt32 uiTuning : s_ReverbAllpassTuning)
        uiFloats += ReverbLength(uiTuning + c * ReverbSpread, uiSampleRate);
    }
    return uiFloats;
  }

  plUInt32 ReverbStateSize(const float*, plUInt32 uiSampleRate) { return sizeof(ReverbState) + ReverbFloats(uiSampleRate) * sizeof(float); }

  void ReverbInit(plAudioGraphOpContext& ctx)
  {
    ReverbState& s = ctx.State<ReverbState>();
    s.m_uiPreSize = static_cast<plUInt32>(ReverbMaxPreDelay * static_cast<float>(ctx.m_uiSampleRate)) + 2;

    plUInt32 uiOffset = s.m_uiPreSize;
    for (plUInt32 c = 0; c < 2; ++c)
    {
      for (plUInt32 i = 0; i < ReverbCombs; ++i)
      {
        s.m_Combs[c][i].m_uiOffset = uiOffset;
        s.m_Combs[c][i].m_uiSize = ReverbLength(s_ReverbCombTuning[i] + c * ReverbSpread, ctx.m_uiSampleRate);
        uiOffset += s.m_Combs[c][i].m_uiSize;
      }
      for (plUInt32 i = 0; i < ReverbAllpasses; ++i)
      {
        s.m_Allpasses[c][i].m_uiOffset = uiOffset;
        s.m_Allpasses[c][i].m_uiSize = ReverbLength(s_ReverbAllpassTuning[i] + c * ReverbSpread, ctx.m_uiSampleRate);
        uiOffset += s.m_Allpasses[c][i].m_uiSize;
      }
    }
  }

  void ReverbProcess(plAudioGraphOpContext& ctx)
  {
    ReverbState& s = ctx.State<ReverbState>();
    float* pBuf = s.Buffer();
    const float* pInL = ctx.AudioIn(0);
    const bool bStereoIn = ctx.IsAudioWired(1);
    const float* pInR = bStereoIn ? ctx.AudioIn(1) : pInL;
    float* pOutL = ctx.AudioOut(0);
    float* pOutR = ctx.AudioOut(1);

    const float fFeedback = 0.7f + 0.28f * plMath::Clamp(ctx.FloatIn(2), 0.0f, 1.0f);
    const float fDamp = 0.4f * plMath::Clamp(ctx.FloatIn(3), 0.0f, 1.0f);
    const plUInt32 uiPreDelay = plMath::Min(static_cast<plUInt32>(plMath::Clamp(ctx.FloatIn(4), 0.0f, ReverbMaxPreDelay * 1000.0f) * 0.001f * static_cast<float>(ctx.m_uiSampleRate)), s.m_uiPreSize - 1);
    const float fWidth = plMath::Clamp(ctx.FloatIn(5), 0.0f, 1.0f);
    const float fWet1 = 3.0f * (fWidth * 0.5f + 0.5f); // 3 = the tail's make-up gain after the 0.015 input gain
    const float fWet2 = 3.0f * ((1.0f - fWidth) * 0.5f);

    float fMix, fMixStep;
    s.m_Mix.Begin(plMath::Clamp(ctx.FloatIn(6), 0.0f, 1.0f), ctx.m_uiFrames, fMix, fMixStep);

    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f, fMix += fMixStep)
    {
      // pre-delay, on the mono sum
      pBuf[s.m_uiPreWrite] = bStereoIn ? 0.5f * (pInL[f] + pInR[f]) : pInL[f];
      const plUInt32 uiRead = (s.m_uiPreWrite + s.m_uiPreSize - uiPreDelay) % s.m_uiPreSize;
      const float fIn = pBuf[uiRead] * 0.015f;
      s.m_uiPreWrite = (s.m_uiPreWrite + 1) % s.m_uiPreSize;

      float fAcc[2] = {0.0f, 0.0f};
      for (plUInt32 c = 0; c < 2; ++c)
      {
        for (ReverbLine& comb : s.m_Combs[c])
        {
          float& fCell = pBuf[comb.m_uiOffset + comb.m_uiPos];
          const float fY = fCell;
          comb.m_fStore = fY * (1.0f - fDamp) + comb.m_fStore * fDamp;
          fCell = fIn + comb.m_fStore * fFeedback;
          comb.m_uiPos = (comb.m_uiPos + 1 == comb.m_uiSize) ? 0 : comb.m_uiPos + 1;
          fAcc[c] += fY;
        }

        for (ReverbLine& allpass : s.m_Allpasses[c])
        {
          float& fCell = pBuf[allpass.m_uiOffset + allpass.m_uiPos];
          const float fDelayed = fCell;
          fCell = fAcc[c] + fDelayed * 0.5f;
          fAcc[c] = fDelayed - fAcc[c];
          allpass.m_uiPos = (allpass.m_uiPos + 1 == allpass.m_uiSize) ? 0 : allpass.m_uiPos + 1;
        }
      }

      const float fWetL = fAcc[0] * fWet1 + fAcc[1] * fWet2;
      const float fWetR = fAcc[1] * fWet1 + fAcc[0] * fWet2;
      pOutL[f] = pInL[f] * (1.0f - fMix) + fWetL * fMix;
      pOutR[f] = pInR[f] * (1.0f - fMix) + fWetR * fMix;
    }
  }

  // ---------------------------------------------------------------------------------------------
  // Pitch Shifter: two read taps sweep through a short delay line at the new speed, each faded in and out with a
  // triangle so one is always quiet where it jumps back
  // ---------------------------------------------------------------------------------------------

  const Pin s_PitchShiftIn[] = {
    {"In", T::Audio},
    {"Semitones", T::Float, 0.0f, nullptr, false, "-24..24; 12 is an octave up. The length stays the same."},
    {"Cents", T::Float, 0.0f, nullptr, false, "-100..100, added to Semitones."},
    {"Window", T::Float, 50.0f, nullptr, false, "Milliseconds per splice (10..100): longer is smoother for low sounds, shorter for drums."},
    {"Mix", T::Float, 1.0f, nullptr, false, "0 = dry only, 1 = shifted only."},
  };

  constexpr float PitchShiftMaxSeconds = 0.1f;

  struct PitchShiftState
  {
    plUInt32 m_uiSize = 0;
    plUInt32 m_uiWrite = 0;
    double m_fPhase = 0.0;
    Ramp m_Mix;
    float* Buffer() { return reinterpret_cast<float*>(this + 1); }
  };

  plUInt32 PitchShiftStateSize(const float*, plUInt32 uiSampleRate)
  {
    return sizeof(PitchShiftState) + (static_cast<plUInt32>(PitchShiftMaxSeconds * static_cast<float>(uiSampleRate)) + 4) * sizeof(float);
  }

  void PitchShiftInit(plAudioGraphOpContext& ctx)
  {
    PitchShiftState& s = ctx.State<PitchShiftState>();
    s.m_uiSize = static_cast<plUInt32>(PitchShiftMaxSeconds * static_cast<float>(ctx.m_uiSampleRate)) + 4;
  }

  void PitchShiftProcess(plAudioGraphOpContext& ctx)
  {
    PitchShiftState& s = ctx.State<PitchShiftState>();
    float* pBuf = s.Buffer();
    const float* pIn = ctx.AudioIn(0);
    float* pOut = ctx.AudioOut(0);

    const float fSemitones = plMath::Clamp(ctx.FloatIn(1), -24.0f, 24.0f) + plMath::Clamp(ctx.FloatIn(2), -100.0f, 100.0f) * 0.01f;
    const double fRatio = plMath::Pow(2.0, static_cast<double>(fSemitones) / 12.0);
    const float fWindow = plMath::Min(plMath::Clamp(ctx.FloatIn(3), 10.0f, 100.0f) * 0.001f * static_cast<float>(ctx.m_uiSampleRate), static_cast<float>(s.m_uiSize - 3));
    // the delay of a tap shrinks by (ratio - 1) frames per frame, so the tap reads at the ratio's speed
    const double fPhaseStep = (1.0 - fRatio) / static_cast<double>(fWindow);
    const bool bUnshifted = plMath::Abs(fRatio - 1.0) < 1e-5;

    float fMix, fMixStep;
    s.m_Mix.Begin(plMath::Clamp(ctx.FloatIn(4), 0.0f, 1.0f), ctx.m_uiFrames, fMix, fMixStep);

    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f, fMix += fMixStep)
    {
      pBuf[s.m_uiWrite] = pIn[f];

      float fWet = pIn[f];
      if (!bUnshifted)
      {
        fWet = 0.0f;
        for (double fOffset : {0.0, 0.5})
        {
          double fP = s.m_fPhase + fOffset;
          fP -= plMath::Floor(fP);

          const float fDelay = 1.0f + static_cast<float>(fP) * fWindow;
          float fRead = static_cast<float>(s.m_uiWrite) - fDelay;
          if (fRead < 0.0f)
            fRead += static_cast<float>(s.m_uiSize);
          const plUInt32 i0 = static_cast<plUInt32>(fRead) % s.m_uiSize;
          const plUInt32 i1 = (i0 + 1) % s.m_uiSize;
          const float fT = fRead - plMath::Floor(fRead);
          const float fGain = 1.0f - plMath::Abs(2.0f * static_cast<float>(fP) - 1.0f); // the two gains add up to 1
          fWet += (pBuf[i0] + (pBuf[i1] - pBuf[i0]) * fT) * fGain;
        }

        s.m_fPhase += fPhaseStep;
        s.m_fPhase -= plMath::Floor(s.m_fPhase);
      }

      s.m_uiWrite = (s.m_uiWrite + 1) % s.m_uiSize;
      pOut[f] = pIn[f] * (1.0f - fMix) + fWet * fMix;
    }
  }

  // ---------------------------------------------------------------------------------------------
  // Granular Player: short faded grains from anywhere in a clip, at a density, each from a jittered position and pitch
  // ---------------------------------------------------------------------------------------------

  const Pin s_GranularIn[] = {
    {"Play", T::Trigger, 0.0f, nullptr, false, "Starts making grains."},
    {"Stop", T::Trigger, 0.0f, nullptr, false, "Stops making grains; the ones playing fade out."},
    {"Clip", T::Clip, -1.0f, nullptr, false, "The clip the grains come from (decompressed on load)."},
    {"Position", T::Float, 0.5f, nullptr, false, "0..1: where in the clip grains start."},
    {"Position Jitter", T::Float, 0.1f, nullptr, false, "0..1 of the clip: how far each grain's start may stray from Position."},
    {"Grain Size", T::Float, 80.0f, nullptr, false, "Milliseconds per grain (5..1000)."},
    {"Density", T::Float, 20.0f, nullptr, false, "Grains per second (0.5..200)."},
    {"Pitch", T::Float, 0.0f, nullptr, false, "Semitones."},
    {"Pitch Jitter", T::Float, 0.0f, nullptr, false, "Semitones each grain may stray by, up or down."},
    {"Envelope", T::Int, 0.0f, "Hann|Triangle|Trapezoid", true, "How each grain fades in and out."},
  };

  constexpr plUInt32 GranularMaxGrains = 32;

  struct Grain
  {
    double m_fPos = 0.0;  ///< clip frame
    double m_fStep = 1.0; ///< clip frames per output frame
    plUInt32 m_uiAge = 0;
    plUInt32 m_uiLength = 0; ///< 0 = not playing
  };

  struct GranularState
  {
    Grain m_Grains[GranularMaxGrains];
    bool m_bPlaying = false;
    double m_fUntilNext = 0.0; ///< output frames until the next grain
  };

  float GrainEnvelope(plInt32 iShape, float fT)
  {
    switch (iShape)
    {
      case 1: // triangle
        return 1.0f - plMath::Abs(2.0f * fT - 1.0f);
      case 2: // trapezoid: 10 % fades
        return plMath::Min(1.0f, plMath::Min(fT, 1.0f - fT) * 10.0f);
      default: // Hann
        return 0.5f - 0.5f * plMath::Cos(plAngle::MakeFromRadian(2.0f * Pi * fT));
    }
  }

  void GranularProcess(plAudioGraphOpContext& ctx)
  {
    GranularState& s = ctx.State<GranularState>();
    float* pLeft = ctx.AudioOut(0);
    float* pRight = ctx.AudioOut(1);
    const plAudioGraphTriggers& play = ctx.TriggersIn(0);
    const plAudioGraphTriggers& stop = ctx.TriggersIn(1);

    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      pLeft[f] = 0.0f;
      pRight[f] = 0.0f;
    }

    // the clip: grains read anywhere in it, so it must be PCM in memory
    const plInt16* pPcm = nullptr;
    plUInt32 uiClipFrames = 0;
    plUInt32 uiClipChannels = 1;
    double fClipRate = static_cast<double>(ctx.m_uiSampleRate);
    {
      const plInt32 iClip = static_cast<plInt32>(plMath::Floor(ctx.FloatIn(2) + 0.5f));
      plAudioClipVoiceSource* pSource = (iClip >= 0) ? ctx.ClipSource(iClip) : nullptr;
      if (pSource != nullptr && pSource->IsValid() && pSource->m_Kind == plAudioClipVoiceSource::Kind::PcmBuffer && pSource->m_PcmRef.format == ma_format_s16 &&
          pSource->m_PcmRef.sizeInFrames > 1 && pSource->m_PcmRef.channels > 0)
      {
        pPcm = static_cast<const plInt16*>(pSource->m_PcmRef.pData);
        uiClipFrames = static_cast<plUInt32>(pSource->m_PcmRef.sizeInFrames);
        uiClipChannels = pSource->m_PcmRef.channels;
        fClipRate = static_cast<double>(pSource->m_PcmRef.sampleRate);
      }
      else if (s.m_bPlaying || play.m_uiCount > 0)
      {
        ctx.SetProblem(iClip < 0 ? plAudioGraphProblem::NoClip : (pSource != nullptr && pSource->IsValid()) ? plAudioGraphProblem::ClipNotDecoded : plAudioGraphProblem::ClipMissing);
      }
    }

    if (pPcm == nullptr)
    {
      // nothing to read from: grains that were playing end
      for (Grain& g : s.m_Grains)
        g.m_uiLength = 0;
    }

    const float fRate = static_cast<float>(ctx.m_uiSampleRate);
    const float fPosition = plMath::Clamp(ctx.FloatIn(3), 0.0f, 1.0f);
    const float fPosJitter = plMath::Clamp(ctx.FloatIn(4), 0.0f, 1.0f);
    const float fGrainSeconds = plMath::Clamp(ctx.FloatIn(5), 5.0f, 1000.0f) * 0.001f;
    const float fDensity = plMath::Clamp(ctx.FloatIn(6), 0.5f, 200.0f);
    const float fPitch = ctx.FloatIn(7);
    const float fPitchJitter = plMath::Max(ctx.FloatIn(8), 0.0f);
    const plInt32 iShape = static_cast<plInt32>(ctx.Constant(9));
    const plUInt32 uiGrainLength = plMath::Max<plUInt32>(2, static_cast<plUInt32>(fGrainSeconds * fRate));
    const double fInterval = static_cast<double>(fRate / fDensity);
    // overlapping grains add up: about the square root of the overlap keeps the level steady
    const float fGain = 1.0f / plMath::Sqrt(plMath::Max(1.0f, fDensity * fGrainSeconds));

    plUInt32 uiPlay = 0;
    plUInt32 uiStop = 0;
    for (plUInt32 f = 0; f < ctx.m_uiFrames; ++f)
    {
      while (uiStop < stop.m_uiCount && stop.m_Frames[uiStop] == f)
      {
        s.m_bPlaying = false;
        ++uiStop;
      }
      while (uiPlay < play.m_uiCount && play.m_Frames[uiPlay] == f)
      {
        s.m_bPlaying = true;
        s.m_fUntilNext = 0.0;
        ++uiPlay;
      }

      if (pPcm == nullptr)
        continue;

      if (s.m_bPlaying)
      {
        s.m_fUntilNext -= 1.0;
        if (s.m_fUntilNext <= 0.0)
        {
          s.m_fUntilNext += fInterval;

          for (Grain& g : s.m_Grains)
          {
            if (g.m_uiLength != 0)
              continue;

            double fStart = (static_cast<double>(fPosition) + static_cast<double>(fPosJitter) * ctx.Rng().DoubleMinMax(-1.0, 1.0)) * static_cast<double>(uiClipFrames);
            fStart = std::fmod(fStart, static_cast<double>(uiClipFrames));
            if (fStart < 0.0)
              fStart += static_cast<double>(uiClipFrames);

            const float fGrainPitch = fPitch + ((fPitchJitter > 0.0f) ? ctx.Rng().FloatMinMax(-fPitchJitter, fPitchJitter) : 0.0f);
            g.m_fPos = fStart;
            g.m_fStep = plMath::Pow(2.0, static_cast<double>(plMath::Clamp(fGrainPitch, -48.0f, 48.0f)) / 12.0) * fClipRate / static_cast<double>(fRate);
            g.m_uiAge = 0;
            g.m_uiLength = uiGrainLength;
            break; // every grain plays: the new one is skipped
          }
        }
      }

      for (Grain& g : s.m_Grains)
      {
        if (g.m_uiLength == 0)
          continue;

        const plUInt32 i0 = static_cast<plUInt32>(g.m_fPos) % uiClipFrames;
        const plUInt32 i1 = (i0 + 1) % uiClipFrames;
        const float fT = static_cast<float>(g.m_fPos - plMath::Floor(g.m_fPos));
        const float fEnv = GrainEnvelope(iShape, static_cast<float>(g.m_uiAge) / static_cast<float>(g.m_uiLength)) * fGain * (1.0f / 32768.0f);

        const float fL0 = pPcm[i0 * uiClipChannels];
        const float fL1 = pPcm[i1 * uiClipChannels];
        const float fR0 = (uiClipChannels > 1) ? pPcm[i0 * uiClipChannels + 1] : fL0;
        const float fR1 = (uiClipChannels > 1) ? pPcm[i1 * uiClipChannels + 1] : fL1;
        pLeft[f] += (fL0 + (fL1 - fL0) * fT) * fEnv;
        pRight[f] += (fR0 + (fR1 - fR0) * fT) * fEnv;

        g.m_fPos += g.m_fStep;
        if (g.m_fPos >= static_cast<double>(uiClipFrames))
          g.m_fPos -= static_cast<double>(uiClipFrames);
        if (++g.m_uiAge >= g.m_uiLength)
          g.m_uiLength = 0;
      }
    }
  }

  // ---------------------------------------------------------------------------------------------
  // Subgraph: never processed; the compiler puts the graph it names in its place
  // ---------------------------------------------------------------------------------------------

  const Pin s_SubgraphIn[] = {
    {plAudioGraphNodeRegistry::SubgraphPin, T::String, 0.0f, nullptr, true, "The Audio Graph this node plays; its inputs become this node's inputs."},
  };
  const Pin s_SubgraphOut[] = {
    {"Out", T::Audio, 0.0f, nullptr, false, "What the graph plays."},
    {"Out R", T::Audio, 0.0f, nullptr, false, "The right channel of a stereo graph (Out for a mono one)."},
    {"On Finished", T::Trigger, 0.0f, nullptr, false, "When the graph's own On Finished fires."},
  };

  // ---------------------------------------------------------------------------------------------
  // registry
  // ---------------------------------------------------------------------------------------------

  template <size_t N>
  plArrayPtr<const Pin> Pins(const Pin (&pins)[N])
  {
    return plArrayPtr<const Pin>(pins, static_cast<plUInt32>(N));
  }

  plAudioGraphNodeType MakeType(const char* szName, const char* szCategory, const char* szKeywords, const char* szDescription, plArrayPtr<const Pin> inputs,
    plArrayPtr<const Pin> outputs, float fCost, plUInt32 (*getStateSize)(const float*, plUInt32), void (*init)(plAudioGraphOpContext&), void (*process)(plAudioGraphOpContext&),
    plUInt8 uiFlags = plAudioGraphNodeFlags::None)
  {
    plAudioGraphNodeType t;
    t.m_szName = szName;
    t.m_szCategory = szCategory;
    t.m_szKeywords = szKeywords;
    t.m_szDescription = szDescription;
    t.m_Inputs = inputs;
    t.m_Outputs = outputs;
    t.m_fCost = fCost;
    t.m_GetStateSize = getStateSize;
    t.m_Init = init;
    t.m_Process = process;
    t.m_uiFlags = uiFlags;
    return t;
  }

  const plAudioGraphNodeType* GetTypes(plUInt32& out_uiCount)
  {
    static const plAudioGraphNodeType s_Types[] = {
      // interface
      MakeType(plAudioGraphNodeRegistry::InputsNode, "Interface", "parameters triggers game inputs on play", "The graph's game-facing inputs, plus On Play and On Stop.",
        plArrayPtr<const Pin>(), plArrayPtr<const Pin>(), 0.0f, nullptr, nullptr, nullptr, plAudioGraphNodeFlags::Inputs),
      MakeType(plAudioGraphNodeRegistry::OutputsNode, "Interface", "output out finished end", "What the graph plays, and the trigger that ends it.",
        Pins(s_OutputsIn), plArrayPtr<const Pin>(), 0.05f, nullptr, nullptr, nullptr, plAudioGraphNodeFlags::Outputs),
      MakeType("Graph Event", "Interface", "message marker notify game callback", "Sends a named message to the game object at the exact frame.",
        Pins(s_EventIn), plArrayPtr<const Pin>(), 0.02f, nullptr, nullptr, EventProcess, plAudioGraphNodeFlags::SideEffect),

      // sources
      MakeType("Clip Player", "Sources", "sample wave play sound file audio clip", "Plays an audio clip, with pitch, loop and start time.",
        Pins(s_ClipPlayerIn), Pins(s_ClipPlayerOut), 2.4f, StateSize<ClipPlayerState>, nullptr, ClipPlayerProcess, plAudioGraphNodeFlags::Heavy),
      MakeType("Random Clip", "Sources", "variation random pick shuffle playlist", "Picks one of up to four clips on each Next: random, shuffled or in turn.",
        Pins(s_RandomClipIn), Pins(s_RandomClipOut), 0.02f, StateSize<RandomClipState>, RandomClipPick, RandomClipProcess),
      MakeType("Select Clip", "Sources", "switch surface choose clip by index", "Chooses one of four clips by an index, e.g. a surface type.",
        Pins(s_SelectClipIn), Pins(s_ClipOut), 0.01f, nullptr, nullptr, SelectClipProcess),
      MakeType("Oscillator", "Sources", "synth tone sine saw square triangle wave generator", "A tone: sine, saw, square or triangle (band-limited).",
        Pins(s_OscIn), Pins(s_AudioOut), 0.6f, StateSize<OscState>, nullptr, OscProcess),
      MakeType("Noise", "Sources", "white pink hiss wind generator", "White or pink noise.",
        Pins(s_NoiseIn), Pins(s_AudioOut), 0.4f, StateSize<NoiseState>, NoiseInit, NoiseProcess),

      // envelopes
      MakeType("AD Envelope", "Envelopes", "attack decay ramp control", "A value that rises to 1 and falls back to 0 on each trigger.",
        Pins(s_AdIn), Pins(s_AdOut), 0.05f, StateSize<EnvState>, nullptr, AdProcess),
      MakeType("ADSR Envelope", "Envelopes", "attack decay sustain release volume shape amp", "Shapes a sound's volume: attack, decay, sustain, release, exact to the frame.",
        Pins(s_AdsrIn), Pins(s_AdsrOut), 0.3f, StateSize<EnvState>, nullptr, AdsrProcess),

      // filters
      MakeType("Filter", "Filters", "biquad lowpass highpass bandpass notch shelf eq muffle tone", "A biquad filter: low pass, high pass, band pass, notch, shelves or peak.",
        Pins(s_BiquadIn), Pins(s_OutAudio), 0.5f, StateSize<BiquadState>, nullptr, BiquadProcess),
      MakeType("Smooth", "Filters", "one pole lag glide slew ramp", "Glides a value towards its input instead of jumping.",
        Pins(s_SmoothIn), Pins(s_OutFloat), 0.03f, StateSize<SmoothState>, nullptr, SmoothProcess),

      // effects
      MakeType("Delay", "Effects", "echo feedback", "An echo with feedback; the time can change while it plays.",
        Pins(s_DelayIn), Pins(s_OutAudio), 0.6f, DelayStateSize, DelayInit, DelayProcess),

      // mix
      MakeType("Mixer", "Mix", "add sum combine layer blend", "Adds up to four sounds, each with its own gain.",
        Pins(s_MixerIn), Pins(s_OutAudio), 0.2f, StateSize<MixerState>, nullptr, MixerProcess),
      MakeType("Gain", "Mix", "volume level db attenuate louder quieter", "Changes the volume in dB, without clicks.",
        Pins(s_GainIn), Pins(s_OutAudio), 0.1f, StateSize<RampState>, nullptr, GainProcess),
      MakeType("Multiply (Audio)", "Mix", "vca ring modulation envelope apply amplitude", "Multiplies two sounds: applies an envelope, or ring-modulates.",
        Pins(s_MulAudioIn), Pins(s_OutAudio), 0.1f, nullptr, nullptr, MulAudioProcess),
      MakeType("Pan", "Mix", "stereo left right balance", "Places a mono sound between left and right (for stereo graphs).",
        Pins(s_PanIn), Pins(s_PanOut), 0.15f, StateSize<RampState>, nullptr, PanProcess),
      MakeType("Float to Audio", "Mix", "convert value signal control to audio", "Turns a value into an audio signal, ramped without clicks.",
        Pins(s_FloatToAudioIn), Pins(s_OutAudio), 0.05f, StateSize<RampState>, nullptr, FloatToAudioProcess),

      // maths
      MakeType("Map Range", "Maths", "remap scale convert lerp rpm to hz", "Maps a value from one range to another.",
        Pins(s_MapRangeIn), Pins(s_OutFloat), 0.02f, nullptr, nullptr, MapRangeProcess),
      MakeType("Multiply (Float)", "Maths", "times scale product", "Multiplies two values.",
        Pins(s_MulFloatIn), Pins(s_OutFloat), 0.01f, nullptr, nullptr, MulFloatProcess),
      MakeType("Add (Float)", "Maths", "plus sum offset", "Adds two values.",
        Pins(s_AddFloatIn), Pins(s_OutFloat), 0.01f, nullptr, nullptr, AddFloatProcess),
      MakeType("Random Float", "Maths", "random pitch vary variation", "A random value between Min and Max, rolled again on each Next.",
        Pins(s_RandomFloatIn), Pins(s_RandomFloatOut), 0.02f, nullptr, RandomFloatInit, RandomFloatProcess),

      // triggers
      MakeType("Trigger Repeat", "Triggers", "metronome loop interval timer every", "Fires every Period after Start until Stop.",
        Pins(s_RepeatIn), Pins(s_TrigOut), 0.02f, StateSize<RepeatState>, nullptr, RepeatProcess),
      MakeType("Trigger Delay", "Triggers", "wait later offset", "Fires each trigger again after a delay, exact to the frame.",
        Pins(s_TrigDelayIn), Pins(s_TrigOut), 0.02f, StateSize<TrigDelayState>, nullptr, TrigDelayProcess),
      MakeType("Trigger Random", "Triggers", "chance probability sometimes", "Passes each trigger with a probability.",
        Pins(s_TrigRandomIn), Pins(s_TrigOut), 0.02f, nullptr, nullptr, TrigRandomProcess),
      MakeType("Trigger Any", "Triggers", "merge or combine", "Fires when any of its inputs fires.",
        Pins(s_TrigAnyIn), Pins(s_TrigOut), 0.01f, nullptr, nullptr, TrigAnyProcess),
      MakeType("Trigger Counter", "Triggers", "count every nth divide", "Fires on every Count-th trigger.",
        Pins(s_CounterIn), Pins(s_CounterOut), 0.02f, StateSize<CounterState>, nullptr, CounterProcess),

      // modulation
      MakeType("LFO", "Modulation", "low frequency oscillator wobble vibrato tremolo sweep modulate", "A slow wave that moves a value: sine, triangle, saw, square or random steps.",
        Pins(s_LfoIn), Pins(s_LfoOut), 0.3f, StateSize<LfoState>, nullptr, LfoProcess),

      // dynamics
      MakeType("Compressor", "Dynamics", "dynamics squash duck sidechain level", "Turns loud parts down above a threshold; a Key input ducks under another sound.",
        Pins(s_CompressorIn), Pins(s_DynamicsOut), 0.6f, StateSize<DynamicsState>, nullptr, CompressorProcess),
      MakeType("Limiter", "Dynamics", "ceiling clip protect peak loudness", "Keeps the peaks under a ceiling.",
        Pins(s_LimiterIn), Pins(s_DynamicsOut), 0.4f, StateSize<DynamicsState>, nullptr, LimiterProcess),
      MakeType("Envelope Follower", "Dynamics", "level meter amplitude audio to float sidechain", "The level of a sound as a value, to drive other values with.",
        Pins(s_FollowerIn), Pins(s_FollowerOut), 0.3f, StateSize<DynamicsState>, nullptr, FollowerProcess),

      // effects
      MakeType("Distortion", "Effects", "overdrive saturate clip fold crunch", "Drives the sound into soft clipping, hard clipping or folding.",
        Pins(s_DistortionIn), Pins(s_OutAudio), 0.4f, StateSize<RampState>, nullptr, DistortionProcess),
      MakeType("Chorus", "Effects", "thicken detune flanger modulated delay", "Thickens a sound with a slowly swept short delay.",
        Pins(s_ChorusIn), Pins(s_OutAudio), 0.7f, ChorusStateSize, ChorusInit, ChorusProcess),

      // mix and routing
      MakeType("Crossfade", "Mix", "blend fade a b morph", "Fades between two sounds with equal power.",
        Pins(s_CrossfadeIn), Pins(s_OutAudio), 0.15f, StateSize<RampState>, nullptr, CrossfadeProcess),
      MakeType("Switch (Audio)", "Mix", "choose select route index", "Passes one of four sounds, chosen by an index.",
        Pins(s_SwitchAudioIn), Pins(s_OutAudio), 0.05f, nullptr, nullptr, SwitchAudioProcess),
      MakeType("Select (Float)", "Maths", "choose switch pick value by index", "Picks one of four values by an index.",
        Pins(s_SelectFloatIn), Pins(s_OutFloat), 0.01f, nullptr, nullptr, SelectFloatProcess),

      // triggers
      MakeType("Trigger Sequence", "Triggers", "step order cycle round robin", "Sends each trigger to the next of up to four outputs.",
        Pins(s_SequenceIn), Pins(s_SequenceOut), 0.02f, StateSize<SequenceState>, nullptr, SequenceProcess),
      MakeType("Trigger Once", "Triggers", "first only latch gate", "Passes the first trigger, then nothing until Reset.",
        Pins(s_OnceIn), Pins(s_TrigOut), 0.01f, StateSize<OnceState>, nullptr, OnceProcess),
      MakeType("Threshold Trigger", "Triggers", "crossing edge detect float to trigger bool", "Fires when a value goes above or falls back below a threshold.",
        Pins(s_ThresholdIn), Pins(s_ThresholdOut), 0.01f, StateSize<ThresholdState>, nullptr, ThresholdProcess),

      // maths
      MakeType("Clamp", "Maths", "limit range min max", "Keeps a value between Min and Max.",
        Pins(s_ClampIn), Pins(s_OutFloat), 0.01f, nullptr, nullptr, ClampProcess),
      MakeType("Lerp", "Maths", "blend mix interpolate", "Blends between A and B by T.",
        Pins(s_LerpIn), Pins(s_OutFloat), 0.01f, nullptr, nullptr, LerpProcess),
      MakeType("Compare", "Maths", "greater less equal condition if", "Compares two values; the result is a Bool.",
        Pins(s_CompareIn), Pins(s_BoolOut), 0.01f, nullptr, nullptr, CompareProcess),
      MakeType("Curve Map", "Maths", "curve shape response remap points", "Shapes a value with four points and straight lines between them.",
        Pins(s_CurveIn), Pins(s_OutFloat), 0.02f, nullptr, nullptr, CurveProcess),
      MakeType("dB to Linear", "Maths", "decibel gain volume convert", "Turns decibels into a linear gain.",
        Pins(s_DbIn), Pins(s_LinearOut), 0.01f, nullptr, nullptr, DbToLinearProcess),
      MakeType("Semitones to Ratio", "Maths", "pitch ratio convert", "Turns semitones into a playback-rate ratio (12 = 2).",
        Pins(s_SemitonesIn), Pins(s_RatioOut), 0.01f, nullptr, nullptr, SemitonesProcess),

      // next tier
      MakeType("Reverb", "Effects", "room hall space tail ambience reverberation freeverb", "A room's tail: room size, damping, pre-delay and width, in stereo.",
        Pins(s_ReverbIn), Pins(s_StereoOut), 6.0f, ReverbStateSize, ReverbInit, ReverbProcess, plAudioGraphNodeFlags::Heavy),
      MakeType("Granular Player", "Sources", "granular grains random segment texture cloud scatter clip", "Plays short faded grains from anywhere in a clip, with jittered position and pitch.",
        Pins(s_GranularIn), Pins(s_StereoOut), 4.0f, StateSize<GranularState>, nullptr, GranularProcess, plAudioGraphNodeFlags::Heavy),
      MakeType("Pitch Shifter", "Effects", "pitch shift transpose semitones cents harmonizer", "Shifts the pitch without changing the length (time-domain splicing).",
        Pins(s_PitchShiftIn), Pins(s_OutAudio), 1.0f, PitchShiftStateSize, PitchShiftInit, PitchShiftProcess),
      MakeType(plAudioGraphNodeRegistry::SubgraphNode, "Interface", "nested reuse include graph asset function", "Plays another Audio Graph inside this one: its inputs and outputs become the node's pins.",
        Pins(s_SubgraphIn), Pins(s_SubgraphOut), 0.0f, nullptr, nullptr, nullptr, plAudioGraphNodeFlags::Subgraph),
    };

    out_uiCount = PL_ARRAY_SIZE(s_Types);
    return s_Types;
  }
} // namespace

plUInt32 plAudioGraphNodeRegistry::GetCount()
{
  plUInt32 uiCount = 0;
  GetTypes(uiCount);
  return uiCount;
}

const plAudioGraphNodeType& plAudioGraphNodeRegistry::Get(plUInt32 uiIndex)
{
  plUInt32 uiCount = 0;
  const plAudioGraphNodeType* pTypes = GetTypes(uiCount);
  PL_ASSERT_DEV(uiIndex < uiCount, "Invalid Audio Graph node type index");
  return pTypes[uiIndex];
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Graph_AudioGraphNodes);
