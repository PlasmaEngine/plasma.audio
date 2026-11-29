#pragma once

#include <PlasmaAudioPlugin/Graph/AudioGraphDesc.h>

#include <Foundation/Math/Random.h>
#include <Foundation/Threading/AtomicInteger.h>
#include <PlasmaAudioPlugin/Clips/AudioClipResource.h>

class plAudioGraphInstance;
class plAudioStreamService;
struct plAudioClipVoiceSource;

/// \brief What a node's Process function works with: its slots, constants and state for the current block.
struct plAudioGraphOpContext
{
  plAudioGraphInstance* m_pInstance = nullptr;
  const plAudioGraphOpDesc* m_pOp = nullptr;
  plUInt32 m_uiOpIndex = 0;
  void* m_pState = nullptr;
  plUInt32 m_uiFrames = plAudioGraphBlockFrames; ///< frames of this block
  plUInt32 m_uiSampleRate = 48000;
  plUInt64 m_uiBlockStart = 0; ///< graph frame of the block's first frame

  template <typename T>
  T& State() const
  {
    return *static_cast<T*>(m_pState);
  }

  const float* AudioIn(plUInt32 uiPin) const;
  /// \brief False when no wire feeds the audio input (it reads silence).
  bool IsAudioWired(plUInt32 uiPin) const { return m_pOp->m_Inputs[uiPin] != 0; }
  float* AudioOut(plUInt32 uiPin) const;
  const plAudioGraphTriggers& TriggersIn(plUInt32 uiPin) const;
  plAudioGraphTriggers& TriggersOut(plUInt32 uiPin) const;
  float FloatIn(plUInt32 uiPin) const;
  plInt32 IntIn(plUInt32 uiPin) const { return static_cast<plInt32>(plMath::Floor(FloatIn(uiPin) + 0.5f)); }
  bool BoolIn(plUInt32 uiPin) const { return FloatIn(uiPin) >= 0.5f; }
  float Constant(plUInt32 uiPin) const { return m_pOp->m_Constants[uiPin]; }
  void SetOut(plUInt32 uiPin, float fValue) const;
  float GetOut(plUInt32 uiPin) const;

  plRandom& Rng() const;
  /// \brief The clip source of clip table entry iClip for this op, or null (none, missing, not loaded).
  plAudioClipVoiceSource* ClipSource(plInt32 iClip) const;
  /// \brief Sends a Graph Event to the game, at frame uiFrame of the block.
  void EmitEvent(plUInt32 uiNameIndex, plUInt32 uiFrame) const;
  /// \brief Notes a problem the "Why silent?" check reports (e.g. a clip that cannot play). Lock-free.
  void SetProblem(plUInt32 uiProblem) const;
};

/// \brief Problems a node notes for the "Why silent?" check, per op.
struct plAudioGraphProblem
{
  enum Enum : plUInt32
  {
    None = 0,
    ClipMissing = 1 << 0,    ///< a clip it should play is not loaded or does not exist
    ClipStreamed = 1 << 1,   ///< a streamed clip: graphs play resident clips only
    NoClip = 1 << 2,         ///< told to play without a clip
    ClipNotDecoded = 1 << 3, ///< the Granular Player reads anywhere in a clip: it needs one decompressed on load
  };
};

/// \brief One playing voice of an Audio Graph: the instance memory (buffers, values, node states) and the queues to and
/// from the audio thread.
///
/// Threads: Init, Deinit and the command functions (SetInput, FireTrigger, PopOutput, ReadProbes) belong to the audio
/// thread; Render belongs to the device thread. Commands and outputs pass through single-producer single-consumer
/// rings, so neither side locks. Render never allocates.
///
/// Time: graph frame 0 is the first frame Render produces. The audio thread stamps commands with the graph frame they
/// apply at (the voice's start frame is known), so triggers land on their exact frame.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphInstance
{
  PL_DISALLOW_COPY_AND_ASSIGN(plAudioGraphInstance);

public:
  plAudioGraphInstance();
  ~plAudioGraphInstance();

  /// \brief Prepares the instance for a voice. pClips holds a handle per entry of desc.m_Clips (may be shorter: missing
  /// entries play nothing). The desc must outlive the instance's use. Audio thread.
  plResult Init(const plAudioGraphDesc& desc, plArrayPtr<const plAudioClipResourceHandle> clips, plAudioStreamService* pStreams, plUInt32 uiSampleRate, plUInt64 uiSeed);

  /// \brief Releases everything Init took. Audio thread, while the device thread does not render the instance.
  void Deinit();

  PL_NODISCARD bool IsInitialized() const { return m_pDesc != nullptr; }
  PL_NODISCARD const plAudioGraphDesc* GetDesc() const { return m_pDesc; }
  PL_NODISCARD plUInt32 GetChannels() const { return (m_pDesc != nullptr && m_pDesc->m_bStereo) ? 2 : 1; }

  /// \name Audio thread: commands
  ///@{

  /// \brief Sets a Float/Int/Bool input (by index into desc.m_Inputs). It applies from the next block.
  bool SetInput(plUInt32 uiInput, float fValue);
  /// \brief Fires a trigger input at a graph frame (a frame in the past fires with the next block).
  bool FireTrigger(plUInt32 uiInput, plUInt64 uiGraphFrame);
  /// \brief Fires the built-in On Stop trigger.
  bool FireStop(plUInt64 uiGraphFrame);

  struct Output
  {
    enum class Kind : plUInt8
    {
      Event,    ///< a Graph Event fired; m_uiIndex = index into desc.m_EventNames
      Finished, ///< the graph finished
    };

    plUInt64 m_uiFrame = 0;
    plUInt16 m_uiIndex = 0;
    Kind m_Kind = Kind::Event;
  };

  /// \brief Takes the next output the device thread produced. False when there is none.
  bool PopOutput(Output& out_output);

  /// \brief Graph frames rendered so far (published by the device thread).
  PL_NODISCARD plUInt64 GetRenderedFrames() const { return static_cast<plUInt64>(static_cast<plInt64>(m_iRenderedFrames)); }

  /// \brief Whether the graph finished: Render returns no more frames.
  PL_NODISCARD bool IsFinished() const { return m_bFinishedPublished; }

  ///@}

  /// \name Live values (editor audition, "Why silent?")
  ///@{

  /// \brief Turns the per-output values on. They cost a little per block, so only auditioned voices have them.
  void EnableProbes(bool bEnable) { m_bProbes = bEnable; }

  /// \brief A safety limiter on the graph's output: peaks above the ceiling (linear) are turned down at once and the
  /// gain recovers over 50 ms. 0 (the default) turns it off. Editor previews use -1 dBFS. Any thread; applies from the
  /// next block.
  void SetOutputCeiling(float fCeiling) { m_iCeilingBits = static_cast<plInt32>(plMath::Max(fCeiling, 0.0f) * 1000000.0f); }

  /// \brief Per op output (desc.m_uiProbeCount entries, at each op's m_uiProbeOffset): the value of a Float/Int/Bool/Clip
  /// output, the peak of the last block of an Audio output, and how often a Trigger output fired so far.
  void ReadProbes(plDynamicArray<float>& out_values) const;

  /// \brief Per op: the plAudioGraphProblem flags its nodes noted.
  void ReadProblems(plDynamicArray<plUInt32>& out_problems) const;

  /// \brief Peak of the graph's output over the last block.
  PL_NODISCARD float GetOutputPeak() const;

  /// \brief Whether a clip player of the instance reads that clip.
  PL_NODISCARD bool UsesClip(const plAudioClipResource* pClip) const { return m_AcquiredClips.Contains(const_cast<plAudioClipResource*>(pClip)); }

  ///@}

  /// \brief Device thread: renders uiFrames frames of interleaved float (GetChannels() per frame). Returns the frames
  /// produced; fewer than asked once the graph finished.
  plUInt32 Render(float* pOut, plUInt32 uiFrames);

private:
  friend struct plAudioGraphOpContext;

  void RunBlock();
  void ApplyCommands(plUInt64 uiBlockStart);

  struct Command
  {
    plUInt64 m_uiFrame = 0;
    float m_fValue = 0.0f;
    plUInt16 m_uiSlot = 0;
    plUInt8 m_uiKind = 0; ///< 0 = scalar, 1 = trigger
  };

  /// a single-producer single-consumer ring
  template <typename T, plUInt32 Capacity>
  struct Ring
  {
    T m_Items[Capacity];
    plAtomicInteger32 m_iHead; ///< next slot the producer writes
    plAtomicInteger32 m_iTail; ///< next slot the consumer reads

    bool Push(const T& item)
    {
      const plInt32 iHead = m_iHead;
      const plInt32 iNext = (iHead + 1) % Capacity;
      if (iNext == static_cast<plInt32>(m_iTail))
        return false;
      m_Items[iHead] = item;
      m_iHead = iNext;
      return true;
    }

    bool Pop(T& out_item)
    {
      const plInt32 iTail = m_iTail;
      if (iTail == static_cast<plInt32>(m_iHead))
        return false;
      out_item = m_Items[iTail];
      m_iTail = (iTail + 1) % Capacity;
      return true;
    }

    void Reset()
    {
      m_iHead = 0;
      m_iTail = 0;
    }
  };

  const plAudioGraphDesc* m_pDesc = nullptr;
  plUInt32 m_uiSampleRate = 48000;
  plRandom m_Rng;

  // the instance memory: audio slots, trigger slots, scalar slots, node states
  void* m_pMemory = nullptr;
  float* m_pAudio = nullptr;
  plAudioGraphTriggers* m_pTriggers = nullptr;
  float* m_pScalars = nullptr;
  plDynamicArray<void*> m_States; ///< per op, null for nodes without state

  // clip sources: per op, one per entry of the op's m_Clips
  plDynamicArray<plUInt32> m_ClipSourceBase; ///< per op: index of its first source in m_ClipSources
  plDynamicArray<plAudioClipVoiceSource*> m_ClipSources;
  plDynamicArray<plAudioClipResource*> m_AcquiredClips;

  Ring<Command, 128> m_Commands;
  Ring<Output, 64> m_Outputs;

  // device thread state
  static constexpr plUInt32 MaxPendingTriggers = 32;
  Command m_PendingTriggers[MaxPendingTriggers];
  plUInt32 m_uiPendingTriggers = 0;
  float m_OutBlock[2 * plAudioGraphBlockFrames];
  plUInt32 m_uiOutBlockFrames = 0; ///< frames of m_OutBlock that are valid
  plUInt32 m_uiOutBlockPos = 0;    ///< frames of m_OutBlock already handed out
  plUInt64 m_uiFrame = 0;          ///< graph frame of the next block
  plUInt64 m_uiSilentFrames = 0;   ///< one-shot graphs without On Finished: frames of silence so far
  bool m_bFinished = false;
  bool m_bProbes = false;

  plAtomicInteger64 m_iRenderedFrames;
  plAtomicBool m_bFinishedPublished;
  plAtomicInteger32 m_iOutputPeakBits;
  plAtomicInteger32 m_iCeilingBits; ///< output ceiling in millionths (0 = no limiter)
  float m_fLimiterEnvelope = 0.0f;  ///< device thread: the safety limiter's peak envelope

  // live values, written by the device thread (float bits), read by the audio thread
  plDynamicArray<plAtomicInteger32> m_Probes;
  plDynamicArray<plAtomicInteger32> m_Problems;
};
