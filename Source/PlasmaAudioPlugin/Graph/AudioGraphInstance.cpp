#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Core/ResourceManager/ResourceManager.h>
#include <PlasmaAudioPlugin/Clips/AudioClipVoiceSource.h>
#include <PlasmaAudioPlugin/Graph/AudioGraphInstance.h>

#if PL_ENABLED(PL_PLATFORM_ARCH_X86)
#  include <xmmintrin.h>
#endif

namespace
{
  constexpr plUInt32 StateAlignment = 16;

  plUInt32 AlignUp(plUInt32 uiValue, plUInt32 uiAlign) { return (uiValue + uiAlign - 1) & ~(uiAlign - 1); }

  plInt32 FloatBits(float f)
  {
    plInt32 i;
    plMemoryUtils::Copy(reinterpret_cast<plUInt8*>(&i), reinterpret_cast<const plUInt8*>(&f), sizeof(float));
    return i;
  }

  float BitsFloat(plInt32 i)
  {
    float f;
    plMemoryUtils::Copy(reinterpret_cast<plUInt8*>(&f), reinterpret_cast<const plUInt8*>(&i), sizeof(float));
    return f;
  }

  /// Flushes denormals to zero while a graph renders (filters and envelopes decay into them), restoring the mode after.
  struct DenormalGuard
  {
#if PL_ENABLED(PL_PLATFORM_ARCH_X86)
    unsigned int m_uiOld = 0;
    DenormalGuard()
    {
      m_uiOld = _mm_getcsr();
      _mm_setcsr(m_uiOld | 0x8040); // FTZ | DAZ
    }
    ~DenormalGuard() { _mm_setcsr(m_uiOld); }
#endif
  };
} // namespace

// ---------------------------------------------------------------------------------------------
// op context
// ---------------------------------------------------------------------------------------------

const float* plAudioGraphOpContext::AudioIn(plUInt32 uiPin) const
{
  return m_pInstance->m_pAudio + static_cast<plUInt32>(m_pOp->m_Inputs[uiPin]) * plAudioGraphBlockFrames;
}

float* plAudioGraphOpContext::AudioOut(plUInt32 uiPin) const
{
  return m_pInstance->m_pAudio + static_cast<plUInt32>(m_pOp->m_Outputs[uiPin]) * plAudioGraphBlockFrames;
}

const plAudioGraphTriggers& plAudioGraphOpContext::TriggersIn(plUInt32 uiPin) const
{
  return m_pInstance->m_pTriggers[m_pOp->m_Inputs[uiPin]];
}

plAudioGraphTriggers& plAudioGraphOpContext::TriggersOut(plUInt32 uiPin) const
{
  return m_pInstance->m_pTriggers[m_pOp->m_Outputs[uiPin]];
}

float plAudioGraphOpContext::FloatIn(plUInt32 uiPin) const
{
  const plUInt16 uiSlot = m_pOp->m_Inputs[uiPin];
  return (uiSlot == plAudioGraphNoSlot) ? m_pOp->m_Constants[uiPin] : m_pInstance->m_pScalars[uiSlot];
}

void plAudioGraphOpContext::SetOut(plUInt32 uiPin, float fValue) const
{
  m_pInstance->m_pScalars[m_pOp->m_Outputs[uiPin]] = fValue;
}

float plAudioGraphOpContext::GetOut(plUInt32 uiPin) const
{
  return m_pInstance->m_pScalars[m_pOp->m_Outputs[uiPin]];
}

plRandom& plAudioGraphOpContext::Rng() const
{
  return m_pInstance->m_Rng;
}

plAudioClipVoiceSource* plAudioGraphOpContext::ClipSource(plInt32 iClip) const
{
  if (iClip < 0)
    return nullptr;

  const plUInt32 uiBase = m_pInstance->m_ClipSourceBase[m_uiOpIndex];
  for (plUInt32 i = 0; i < m_pOp->m_Clips.GetCount(); ++i)
  {
    if (m_pOp->m_Clips[i] == static_cast<plUInt32>(iClip))
      return m_pInstance->m_ClipSources[uiBase + i];
  }
  return nullptr;
}

void plAudioGraphOpContext::EmitEvent(plUInt32 uiNameIndex, plUInt32 uiFrame) const
{
  plAudioGraphInstance::Output output;
  output.m_Kind = plAudioGraphInstance::Output::Kind::Event;
  output.m_uiIndex = static_cast<plUInt16>(uiNameIndex);
  output.m_uiFrame = m_uiBlockStart + uiFrame;
  m_pInstance->m_Outputs.Push(output);
}

void plAudioGraphOpContext::SetProblem(plUInt32 uiProblem) const
{
  plAtomicInteger32& problems = m_pInstance->m_Problems[m_uiOpIndex];
  const plInt32 iOld = problems;
  if ((iOld & static_cast<plInt32>(uiProblem)) == 0)
    problems = iOld | static_cast<plInt32>(uiProblem);
}

// ---------------------------------------------------------------------------------------------
// instance
// ---------------------------------------------------------------------------------------------

plAudioGraphInstance::plAudioGraphInstance()
{
  m_Commands.Reset();
  m_Outputs.Reset();
}

plAudioGraphInstance::~plAudioGraphInstance()
{
  Deinit();
}

plResult plAudioGraphInstance::Init(const plAudioGraphDesc& desc, plArrayPtr<const plAudioClipResourceHandle> clips, plAudioStreamService* pStreams, plUInt32 uiSampleRate, plUInt64 uiSeed)
{
  Deinit();

  m_pDesc = &desc;
  m_uiSampleRate = uiSampleRate;
  m_Rng.Initialize(uiSeed != 0 ? uiSeed : 0x9E3779B97F4A7C15ull);

  // ---- layout
  const plUInt32 uiAudioBytes = static_cast<plUInt32>(desc.m_uiAudioSlots) * plAudioGraphBlockFrames * sizeof(float);
  const plUInt32 uiTriggerBytes = AlignUp(static_cast<plUInt32>(desc.m_uiTriggerSlots) * sizeof(plAudioGraphTriggers), StateAlignment);
  const plUInt32 uiScalarBytes = AlignUp(plMath::Max<plUInt32>(desc.m_uiScalarSlots, 1) * sizeof(float), StateAlignment);

  plUInt32 uiSize = uiAudioBytes + uiTriggerBytes + uiScalarBytes;

  plHybridArray<plUInt32, 32> stateOffsets;
  stateOffsets.SetCount(desc.m_Ops.GetCount());
  for (plUInt32 i = 0; i < desc.m_Ops.GetCount(); ++i)
  {
    const plAudioGraphOpDesc& op = desc.m_Ops[i];
    const plAudioGraphNodeType& type = plAudioGraphNodeRegistry::Get(op.m_uiType);
    const plUInt32 uiStateSize = (type.m_GetStateSize != nullptr) ? type.m_GetStateSize(op.m_Constants.GetData(), uiSampleRate) : 0;
    stateOffsets[i] = (uiStateSize > 0) ? uiSize : plInvalidIndex;
    uiSize += AlignUp(uiStateSize, StateAlignment);
  }

  m_pMemory = plFoundation::GetAlignedAllocator()->Allocate(uiSize, 32);
  plMemoryUtils::ZeroFill(static_cast<plUInt8*>(m_pMemory), uiSize);

  plUInt8* pBytes = static_cast<plUInt8*>(m_pMemory);
  m_pAudio = reinterpret_cast<float*>(pBytes);
  m_pTriggers = reinterpret_cast<plAudioGraphTriggers*>(pBytes + uiAudioBytes);
  m_pScalars = reinterpret_cast<float*>(pBytes + uiAudioBytes + uiTriggerBytes);

  m_States.SetCount(desc.m_Ops.GetCount());
  for (plUInt32 i = 0; i < desc.m_Ops.GetCount(); ++i)
  {
    m_States[i] = (stateOffsets[i] != plInvalidIndex) ? pBytes + stateOffsets[i] : nullptr;
  }

  // inputs start at their defaults
  for (const plAudioGraphInputDesc& input : desc.m_Inputs)
  {
    if (input.m_Type != plAudioGraphPinType::Trigger && input.m_uiSlot < desc.m_uiScalarSlots)
      m_pScalars[input.m_uiSlot] = input.m_fDefault;
  }

  // ---- clip sources: every clip an op may play is opened now, on the audio thread
  m_ClipSourceBase.SetCount(desc.m_Ops.GetCount());
  m_Probes.SetCount(desc.m_uiProbeCount);
  m_Problems.SetCount(desc.m_Ops.GetCount());

  for (plUInt32 i = 0; i < desc.m_Ops.GetCount(); ++i)
  {
    const plAudioGraphOpDesc& op = desc.m_Ops[i];
    m_ClipSourceBase[i] = m_ClipSources.GetCount();

    for (plUInt16 uiClip : op.m_Clips)
    {
      plAudioClipVoiceSource* pSource = nullptr;

      if (uiClip < clips.GetCount() && clips[uiClip].IsValid())
      {
        plAudioClipResource* pClip = plResourceManager::BeginAcquireResource(clips[uiClip], plResourceAcquireMode::PointerOnly);
        if (pClip->GetLoadingState() == plResourceState::Loaded)
        {
          pSource = PL_DEFAULT_NEW(plAudioClipVoiceSource);
          if (pClip->CreateVoiceSource(*pSource, pStreams).Succeeded())
          {
            m_AcquiredClips.PushBack(pClip);
            pClip = nullptr;
          }
          else
          {
            PL_DEFAULT_DELETE(pSource);
            m_Problems[i] = m_Problems[i] | plAudioGraphProblem::ClipStreamed;
          }
        }
        else
        {
          m_Problems[i] = m_Problems[i] | plAudioGraphProblem::ClipMissing;
        }

        if (pClip != nullptr)
          plResourceManager::EndAcquireResource(pClip);
      }
      else
      {
        m_Problems[i] = m_Problems[i] | plAudioGraphProblem::ClipMissing;
      }

      m_ClipSources.PushBack(pSource);
    }
  }

  // ---- node states
  for (plUInt32 i = 0; i < desc.m_Ops.GetCount(); ++i)
  {
    const plAudioGraphOpDesc& op = desc.m_Ops[i];
    const plAudioGraphNodeType& type = plAudioGraphNodeRegistry::Get(op.m_uiType);
    if (type.m_Init == nullptr)
      continue;

    plAudioGraphOpContext ctx;
    ctx.m_pInstance = this;
    ctx.m_pOp = &op;
    ctx.m_uiOpIndex = i;
    ctx.m_pState = m_States[i];
    ctx.m_uiSampleRate = m_uiSampleRate;
    type.m_Init(ctx);
  }

  m_Commands.Reset();
  m_Outputs.Reset();
  m_uiPendingTriggers = 0;
  m_uiOutBlockFrames = 0;
  m_uiOutBlockPos = 0;
  m_uiFrame = 0;
  m_uiSilentFrames = 0;
  m_bFinished = false;
  m_iRenderedFrames = 0;
  m_bFinishedPublished = false;
  m_iOutputPeakBits = 0;
  m_fLimiterEnvelope = 0.0f;

  return PL_SUCCESS;
}

void plAudioGraphInstance::Deinit()
{
  for (plAudioClipVoiceSource* pSource : m_ClipSources)
  {
    if (pSource != nullptr)
    {
      pSource->Uninit();
      PL_DEFAULT_DELETE(pSource);
    }
  }
  m_ClipSources.Clear();
  m_ClipSourceBase.Clear();

  for (plAudioClipResource* pClip : m_AcquiredClips)
    plResourceManager::EndAcquireResource(pClip);
  m_AcquiredClips.Clear();

  if (m_pMemory != nullptr)
  {
    plFoundation::GetAlignedAllocator()->Deallocate(m_pMemory);
    m_pMemory = nullptr;
  }

  m_pAudio = nullptr;
  m_pTriggers = nullptr;
  m_pScalars = nullptr;
  m_States.Clear();
  m_Probes.Clear();
  m_Problems.Clear();
  m_pDesc = nullptr;
}

bool plAudioGraphInstance::SetInput(plUInt32 uiInput, float fValue)
{
  if (m_pDesc == nullptr || uiInput >= m_pDesc->m_Inputs.GetCount())
    return false;

  const plAudioGraphInputDesc& input = m_pDesc->m_Inputs[uiInput];
  if (input.m_Type == plAudioGraphPinType::Trigger)
    return false;

  Command cmd;
  cmd.m_uiKind = 0;
  cmd.m_uiSlot = input.m_uiSlot;
  cmd.m_fValue = plMath::Clamp(fValue, plMath::Min(input.m_fMin, input.m_fMax), plMath::Max(input.m_fMin, input.m_fMax));
  return m_Commands.Push(cmd);
}

bool plAudioGraphInstance::FireTrigger(plUInt32 uiInput, plUInt64 uiGraphFrame)
{
  if (m_pDesc == nullptr || uiInput >= m_pDesc->m_Inputs.GetCount())
    return false;

  const plAudioGraphInputDesc& input = m_pDesc->m_Inputs[uiInput];
  if (input.m_Type != plAudioGraphPinType::Trigger)
    return false;

  Command cmd;
  cmd.m_uiKind = 1;
  cmd.m_uiSlot = input.m_uiSlot;
  cmd.m_uiFrame = uiGraphFrame;
  return m_Commands.Push(cmd);
}

bool plAudioGraphInstance::FireStop(plUInt64 uiGraphFrame)
{
  if (m_pDesc == nullptr || m_pDesc->m_uiOnStopSlot == 0)
    return false;

  Command cmd;
  cmd.m_uiKind = 1;
  cmd.m_uiSlot = m_pDesc->m_uiOnStopSlot;
  cmd.m_uiFrame = uiGraphFrame;
  return m_Commands.Push(cmd);
}

bool plAudioGraphInstance::PopOutput(Output& out_output)
{
  return m_Outputs.Pop(out_output);
}

void plAudioGraphInstance::ReadProbes(plDynamicArray<float>& out_values) const
{
  out_values.SetCount(m_Probes.GetCount());
  for (plUInt32 i = 0; i < m_Probes.GetCount(); ++i)
    out_values[i] = BitsFloat(m_Probes[i]);
}

void plAudioGraphInstance::ReadProblems(plDynamicArray<plUInt32>& out_problems) const
{
  out_problems.SetCount(m_Problems.GetCount());
  for (plUInt32 i = 0; i < m_Problems.GetCount(); ++i)
    out_problems[i] = static_cast<plUInt32>(static_cast<plInt32>(m_Problems[i]));
}

float plAudioGraphInstance::GetOutputPeak() const
{
  return BitsFloat(m_iOutputPeakBits);
}

void plAudioGraphInstance::ApplyCommands(plUInt64 uiBlockStart)
{
  const plUInt64 uiBlockEnd = uiBlockStart + plAudioGraphBlockFrames;

  auto placeTrigger = [&](const Command& cmd) -> bool
  {
    if (cmd.m_uiFrame >= uiBlockEnd)
      return false;

    const plUInt32 uiOffset = (cmd.m_uiFrame > uiBlockStart) ? static_cast<plUInt32>(cmd.m_uiFrame - uiBlockStart) : 0;
    m_pTriggers[cmd.m_uiSlot].Add(uiOffset);
    return true;
  };

  // triggers queued earlier for a later block
  for (plUInt32 i = 0; i < m_uiPendingTriggers;)
  {
    if (placeTrigger(m_PendingTriggers[i]))
    {
      m_PendingTriggers[i] = m_PendingTriggers[m_uiPendingTriggers - 1];
      --m_uiPendingTriggers;
    }
    else
    {
      ++i;
    }
  }

  Command cmd;
  while (m_Commands.Pop(cmd))
  {
    if (cmd.m_uiKind == 0)
    {
      m_pScalars[cmd.m_uiSlot] = cmd.m_fValue;
    }
    else if (!placeTrigger(cmd) && m_uiPendingTriggers < MaxPendingTriggers)
    {
      m_PendingTriggers[m_uiPendingTriggers++] = cmd;
    }
  }
}

void plAudioGraphInstance::RunBlock()
{
  const plAudioGraphDesc& desc = *m_pDesc;
  const plUInt64 uiBlockStart = m_uiFrame;

  // triggers live for one block
  for (plUInt32 i = 0; i < desc.m_uiTriggerSlots; ++i)
    m_pTriggers[i].Clear();

  // the silence slot may have been written by a node that wrote its discard output into the wrong slot: keep it silent
  plMemoryUtils::ZeroFill(m_pAudio, plAudioGraphBlockFrames);

  if (uiBlockStart == 0 && desc.m_uiOnPlaySlot != 0)
    m_pTriggers[desc.m_uiOnPlaySlot].Add(0);

  ApplyCommands(uiBlockStart);

  plAudioGraphOpContext ctx;
  ctx.m_pInstance = this;
  ctx.m_uiSampleRate = m_uiSampleRate;
  ctx.m_uiBlockStart = uiBlockStart;
  ctx.m_uiFrames = plAudioGraphBlockFrames;

  for (plUInt32 i = 0; i < desc.m_Ops.GetCount(); ++i)
  {
    const plAudioGraphOpDesc& op = desc.m_Ops[i];
    const plAudioGraphNodeType& type = plAudioGraphNodeRegistry::Get(op.m_uiType);
    if (type.m_Process == nullptr)
      continue;

    ctx.m_pOp = &op;
    ctx.m_uiOpIndex = i;
    ctx.m_pState = m_States[i];
    type.m_Process(ctx);

    if (m_bProbes)
    {
      for (plUInt32 o = 0; o < op.m_Outputs.GetCount(); ++o)
      {
        const plAudioGraphPinType outType = type.m_Outputs[o].m_Type;
        plAtomicInteger32& probe = m_Probes[op.m_uiProbeOffset + o];

        if (outType == plAudioGraphPinType::Audio)
        {
          const float* pData = ctx.AudioOut(o);
          float fPeak = 0.0f;
          for (plUInt32 f = 0; f < plAudioGraphBlockFrames; ++f)
            fPeak = plMath::Max(fPeak, plMath::Abs(pData[f]));
          probe = FloatBits(fPeak);
        }
        else if (outType == plAudioGraphPinType::Trigger)
        {
          const plUInt32 uiFired = ctx.TriggersOut(o).m_uiCount;
          if (uiFired > 0)
            probe = FloatBits(BitsFloat(probe) + static_cast<float>(uiFired));
        }
        else
        {
          probe = FloatBits(ctx.GetOut(o));
        }
      }
    }
  }

  // the block the graph plays
  const float* pLeft = m_pAudio + static_cast<plUInt32>(desc.m_uiOutLeftSlot) * plAudioGraphBlockFrames;
  const float* pRight = m_pAudio + static_cast<plUInt32>(desc.m_uiOutRightSlot) * plAudioGraphBlockFrames;
  float fPeak = 0.0f;

  plUInt32 uiValid = plAudioGraphBlockFrames;
  if (desc.m_uiFinishedSlot != 0 && m_pTriggers[desc.m_uiFinishedSlot].m_uiCount > 0)
  {
    uiValid = m_pTriggers[desc.m_uiFinishedSlot].m_Frames[0];
    m_bFinished = true;
  }

  if (desc.m_bStereo)
  {
    for (plUInt32 f = 0; f < uiValid; ++f)
    {
      m_OutBlock[2 * f + 0] = pLeft[f];
      m_OutBlock[2 * f + 1] = pRight[f];
      fPeak = plMath::Max(fPeak, plMath::Max(plMath::Abs(pLeft[f]), plMath::Abs(pRight[f])));
    }
  }
  else
  {
    for (plUInt32 f = 0; f < uiValid; ++f)
    {
      m_OutBlock[f] = pLeft[f];
      fPeak = plMath::Max(fPeak, plMath::Abs(pLeft[f]));
    }
  }

  // the safety limiter: instant attack, 50 ms release, over every channel together
  const plInt32 iCeiling = m_iCeilingBits;
  if (iCeiling > 0)
  {
    const float fCeiling = static_cast<float>(iCeiling) / 1000000.0f;
    const float fRelease = plMath::Exp(-1.0f / (0.05f * static_cast<float>(m_uiSampleRate)));
    const plUInt32 uiChannels = desc.m_bStereo ? 2 : 1;
    fPeak = 0.0f;

    for (plUInt32 f = 0; f < uiValid; ++f)
    {
      float* pFrame = m_OutBlock + f * uiChannels;
      float fLevel = plMath::Abs(pFrame[0]);
      if (uiChannels > 1)
        fLevel = plMath::Max(fLevel, plMath::Abs(pFrame[1]));

      m_fLimiterEnvelope = plMath::Max(fLevel, m_fLimiterEnvelope * fRelease);
      const float fGain = (m_fLimiterEnvelope > fCeiling) ? fCeiling / m_fLimiterEnvelope : 1.0f;
      for (plUInt32 c = 0; c < uiChannels; ++c)
      {
        pFrame[c] *= fGain;
        fPeak = plMath::Max(fPeak, plMath::Abs(pFrame[c]));
      }
    }
  }

  m_iOutputPeakBits = FloatBits(fPeak);

  // a one-shot graph that cannot fire On Finished ends after two seconds of silence
  if (desc.m_bOneShot && !desc.m_bFinishedWired && !m_bFinished)
  {
    m_uiSilentFrames = (fPeak < 1e-5f) ? m_uiSilentFrames + plAudioGraphBlockFrames : 0;
    if (m_uiSilentFrames >= 2ull * m_uiSampleRate)
      m_bFinished = true;
  }

  if (m_bFinished)
  {
    Output output;
    output.m_Kind = Output::Kind::Finished;
    output.m_uiFrame = uiBlockStart + uiValid;
    m_Outputs.Push(output);
  }

  m_uiOutBlockFrames = uiValid;
  m_uiOutBlockPos = 0;
  m_uiFrame += plAudioGraphBlockFrames;
}

plUInt32 plAudioGraphInstance::Render(float* pOut, plUInt32 uiFrames)
{
  if (m_pDesc == nullptr)
    return 0;

  DenormalGuard guard;
  const plUInt32 uiChannels = GetChannels();
  plUInt32 uiDone = 0;

  while (uiDone < uiFrames)
  {
    if (m_uiOutBlockPos == m_uiOutBlockFrames)
    {
      if (m_bFinished)
        break;

      RunBlock();

      if (m_uiOutBlockFrames == 0)
        break;
    }

    const plUInt32 uiCopy = plMath::Min(uiFrames - uiDone, m_uiOutBlockFrames - m_uiOutBlockPos);
    plMemoryUtils::Copy(pOut + uiDone * uiChannels, m_OutBlock + m_uiOutBlockPos * uiChannels, uiCopy * uiChannels);
    m_uiOutBlockPos += uiCopy;
    uiDone += uiCopy;
  }

  m_iRenderedFrames = m_iRenderedFrames + static_cast<plInt64>(uiDone);

  if (m_bFinished && m_uiOutBlockPos == m_uiOutBlockFrames)
    m_bFinishedPublished = true;

  return uiDone;
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Graph_AudioGraphInstance);
