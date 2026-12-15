#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/Threading/Lock.h>
#include <Foundation/Threading/Mutex.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicBed.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioSoundField.h>

#include <new>

namespace
{
  /// Set whenever a self-decoding bed renders (see plAudioAmbisonicBed::TakeDecodedSinceLastCall).
  std::atomic<bool> s_bDecodedSinceTake = false;

  void plMaAmbiBedNodeProcess(ma_node* pNodeBase, const float** ppFramesIn, ma_uint32* pFrameCountIn, float** ppFramesOut, ma_uint32* pFrameCountOut)
  {
    PL_IGNORE_UNUSED(pFrameCountIn);
    auto* p = reinterpret_cast<plMaAmbiBedNode*>(pNodeBase);
    if (p->m_bDecodes)
      s_bDecodedSinceTake.store(true, std::memory_order_relaxed);

    // a new orientation: this period fades to it from the one before
    bool bFade = false;
    if (p->m_uiPendingState.load(std::memory_order_acquire) == 1)
    {
      plMemoryUtils::Copy(p->m_PreviousRotation, p->m_Rotation, plMaAmbiBedNode::MatrixSize);
      plMemoryUtils::Copy(p->m_Rotation, p->m_Pending, plMaAmbiBedNode::MatrixSize);
      p->m_uiPendingState.store(0, std::memory_order_release);
      bFade = true;
    }

    const plUInt32 uiFrames = *pFrameCountOut;
    const plUInt32 uiOrder = p->m_uiOrder;
    const plUInt32 uiIn = p->m_uiInputChannels;
    const plUInt32 uiOut = p->m_uiOutputChannels;
    const float* pIn = ppFramesIn[0];
    float* pOut = ppFramesOut[0];
    const float fStep = uiFrames > 0 ? 1.0f / static_cast<float>(uiFrames) : 1.0f;

    for (plUInt32 f = 0; f < uiFrames; ++f)
    {
      const float* pFrame = pIn + f * uiIn;

      float rotated[plAudioAmbisonics::MaxChannels];
      plAudioAmbisonics::ApplyRotation(uiOrder, p->m_Rotation, pFrame, rotated);

      if (bFade)
      {
        float previous[plAudioAmbisonics::MaxChannels];
        plAudioAmbisonics::ApplyRotation(uiOrder, p->m_PreviousRotation, pFrame, previous);

        const float t = static_cast<float>(f + 1) * fStep;
        for (plUInt32 n = 0; n < uiIn; ++n)
        {
          rotated[n] = previous[n] + t * (rotated[n] - previous[n]);
        }
      }

      float* pTarget = pOut + f * uiOut;
      if (p->m_bDecodes)
      {
        for (plUInt32 c = 0; c < uiOut; ++c)
        {
          const float* pRow = p->m_Decoder + c * uiIn;
          float fSum = 0.0f;
          for (plUInt32 n = 0; n < uiIn; ++n)
          {
            fSum += pRow[n] * rotated[n];
          }
          pTarget[c] = fSum;
        }
      }
      else
      {
        // the field's order: higher orders of the clip are cut, missing ones stay silent
        for (plUInt32 c = 0; c < uiOut; ++c)
        {
          pTarget[c] = c < uiIn ? rotated[c] : 0.0f;
        }
      }
    }
  }

  ma_node_vtable g_plMaAmbiBedNodeVTable = {plMaAmbiBedNodeProcess, nullptr, 1, 1, 0};

  /// The fallback decoders already designed, per engine layout and order. A small fixed cache: designs are rare (one per
  /// output layout), and a full cache just designs again.
  struct FallbackEntry
  {
    ma_engine* m_pEngine = nullptr;
    plUInt32 m_uiOrder = 0;
    plUInt32 m_uiOutputs = 0;
    ma_channel m_Map[plMaAmbiBedNode::MaxOutputChannels] = {};
    float m_Matrix[plMaAmbiBedNode::MaxOutputChannels * plAudioAmbisonics::MaxChannels] = {};
  };

  /// The nodes that decode themselves and are initialised (see plAudioAmbisonicBed::GetNumDecodingBeds).
  std::atomic<plUInt32> s_uiDecodingBeds = 0;

  constexpr plUInt32 s_uiFallbackCacheSize = 8;
  FallbackEntry s_FallbackCache[s_uiFallbackCacheSize];
  plUInt32 s_uiFallbackNext = 0;
  plMutex s_FallbackMutex;

  void GetEngineLayout(ma_engine* pEngine, plUInt32& out_uiChannels, ma_channel* out_pMap)
  {
    out_uiChannels = ma_engine_get_channels(pEngine);
    ma_device* pDevice = ma_engine_get_device(pEngine);
    if (pDevice != nullptr && out_uiChannels <= plMaAmbiBedNode::MaxOutputChannels)
    {
      plMemoryUtils::Copy(out_pMap, pDevice->playback.channelMap, out_uiChannels);
    }
    else if (out_uiChannels <= plMaAmbiBedNode::MaxOutputChannels)
    {
      ma_channel_map_init_standard(ma_standard_channel_map_default, out_pMap, plMaAmbiBedNode::MaxOutputChannels, out_uiChannels);
    }
  }
} // namespace

bool plAudioAmbisonicBed::GetFallbackDecoder(ma_engine* pEngine, plUInt32 uiOrder, float* out_pMatrix, plUInt32 uiMatrixCapacity)
{
  if (pEngine == nullptr)
    return false;

  plUInt32 uiOutputs = 0;
  ma_channel map[plMaAmbiBedNode::MaxOutputChannels] = {};
  GetEngineLayout(pEngine, uiOutputs, map);

  const plUInt32 uiChannels = plAudioAmbisonics::GetNumChannels(uiOrder);
  if (uiOutputs == 0 || uiOutputs > plMaAmbiBedNode::MaxOutputChannels || uiOutputs * uiChannels > uiMatrixCapacity)
    return false;

  PL_LOCK(s_FallbackMutex);

  for (const FallbackEntry& entry : s_FallbackCache)
  {
    if (entry.m_pEngine == pEngine && entry.m_uiOrder == uiOrder && entry.m_uiOutputs == uiOutputs && plMemoryUtils::IsEqual(entry.m_Map, map, uiOutputs))
    {
      plMemoryUtils::Copy(out_pMatrix, entry.m_Matrix, uiOutputs * uiChannels);
      return true;
    }
  }

  plAudioSoundFieldDecoder decoder;
  if (plAudioSoundFieldDecoder::MakeSpeakerDecoder(pEngine, uiOrder, decoder).Failed() || decoder.m_Matrix.GetCount() != uiOutputs * uiChannels)
    return false;

  FallbackEntry& entry = s_FallbackCache[s_uiFallbackNext];
  s_uiFallbackNext = (s_uiFallbackNext + 1) % s_uiFallbackCacheSize;
  entry.m_pEngine = pEngine;
  entry.m_uiOrder = uiOrder;
  entry.m_uiOutputs = uiOutputs;
  plMemoryUtils::Copy(entry.m_Map, map, uiOutputs);
  plMemoryUtils::Copy(entry.m_Matrix, decoder.m_Matrix.GetData(), uiOutputs * uiChannels);

  plMemoryUtils::Copy(out_pMatrix, entry.m_Matrix, uiOutputs * uiChannels);
  return true;
}

plMaAmbiBedNode* plAudioAmbisonicBed::Create(ma_engine* pEngine, plUInt32 uiClipChannels, plAudioSoundFieldManager* pFields)
{
  const plInt32 iOrder = plAudioAmbisonics::GetOrderForChannelCount(uiClipChannels);
  if (pEngine == nullptr || iOrder < 1)
    return nullptr;

  if (pFields != nullptr && (!pFields->IsPrepared() || pFields->GetEngine() != pEngine))
  {
    pFields = nullptr;
  }

  void* pMemory = ma_malloc(sizeof(plMaAmbiBedNode), &pEngine->allocationCallbacks);
  if (pMemory == nullptr)
    return nullptr;

  plMaAmbiBedNode* pNode = new (pMemory) plMaAmbiBedNode();
  pNode->m_pEngine = pEngine;
  pNode->m_uiOrder = static_cast<plUInt32>(iOrder);
  pNode->m_uiInputChannels = uiClipChannels;
  pNode->m_pFields = pFields;

  if (pFields != nullptr)
  {
    pNode->m_uiOutputChannels = pFields->GetNumChannels();
  }
  else
  {
    pNode->m_bDecodes = true;
    pNode->m_uiOutputChannels = ma_engine_get_channels(pEngine);
    if (!GetFallbackDecoder(pEngine, pNode->m_uiOrder, pNode->m_Decoder, PL_ARRAY_SIZE(pNode->m_Decoder)))
    {
      Destroy(pNode);
      return nullptr;
    }
  }

  // until the first orientation arrives the field plays as recorded
  plAudioAmbisonics::ComputeRotationMatrix(pNode->m_uiOrder, plMat3::MakeIdentity(), pNode->m_Rotation);
  plMemoryUtils::Copy(pNode->m_PreviousRotation, pNode->m_Rotation, plMaAmbiBedNode::MatrixSize);

  ma_uint32 uiInputChannels = pNode->m_uiInputChannels;
  ma_uint32 uiOutputChannels = pNode->m_uiOutputChannels;
  ma_node_config cfg = ma_node_config_init();
  cfg.vtable = &g_plMaAmbiBedNodeVTable;
  cfg.pInputChannels = &uiInputChannels;
  cfg.pOutputChannels = &uiOutputChannels;

  if (ma_node_init(ma_engine_get_node_graph(pEngine), &cfg, &pEngine->allocationCallbacks, &pNode->m_Base) != MA_SUCCESS)
  {
    Destroy(pNode);
    return nullptr;
  }

  pNode->m_bInitialized = true;
  if (pNode->m_bDecodes)
  {
    s_uiDecodingBeds.fetch_add(1, std::memory_order_relaxed);
  }
  return pNode;
}

plUInt32 plAudioAmbisonicBed::GetNumDecodingBeds()
{
  return s_uiDecodingBeds.load(std::memory_order_relaxed);
}

bool plAudioAmbisonicBed::TakeDecodedSinceLastCall()
{
  return s_bDecodedSinceTake.exchange(false, std::memory_order_relaxed);
}

void plAudioAmbisonicBed::Destroy(plMaAmbiBedNode* pNode)
{
  if (pNode == nullptr)
    return;

  ma_engine* pEngine = pNode->m_pEngine;
  Detach(pNode);

  if (pNode->m_bInitialized)
  {
    ma_node_uninit(&pNode->m_Base, &pEngine->allocationCallbacks);
    pNode->m_bInitialized = false;
    if (pNode->m_bDecodes)
    {
      s_uiDecodingBeds.fetch_sub(1, std::memory_order_relaxed);
    }
  }

  pNode->~plMaAmbiBedNode();
  ma_free(pNode, &pEngine->allocationCallbacks);
}

plResult plAudioAmbisonicBed::Attach(plMaAmbiBedNode* pNode, ma_node* pBusInput)
{
  if (pNode == nullptr || !pNode->m_bInitialized || pBusInput == nullptr)
    return PL_FAILURE;

  // Already connected to this bus (a device recovery reattaches every voice, then the mixer rebuild does again): nothing
  // to do. Connected to another bus: that connection goes first.
  if (pNode->m_bDecodes ? pNode->m_Base.pOutputBuses[0].pInputNode == pBusInput
                        : pNode->m_pField != nullptr && pNode->m_pField->m_pBusInput == pBusInput && pNode->m_pField->m_Base.pOutputBuses[0].pInputNode == pBusInput)
    return PL_SUCCESS;
  Detach(pNode);

  if (pNode->m_bDecodes)
    return ma_node_attach_output_bus(&pNode->m_Base, 0, pBusInput, 0) == MA_SUCCESS ? PL_SUCCESS : PL_FAILURE;

  plMaSoundFieldNode* pField = pNode->m_pFields->Acquire(pBusInput);
  if (pField == nullptr)
    return PL_FAILURE;

  if (plAudioSoundFieldManager::AttachFeeder(&pNode->m_Base, 0, pField).Failed())
  {
    pNode->m_pFields->Release(pField);
    return PL_FAILURE;
  }

  pNode->m_pField = pField;
  return PL_SUCCESS;
}

void plAudioAmbisonicBed::Detach(plMaAmbiBedNode* pNode)
{
  if (pNode == nullptr || !pNode->m_bInitialized)
    return;

  if (pNode->m_pField == nullptr)
  {
    ma_node_detach_output_bus(&pNode->m_Base, 0);
  }
  else
  {
    plAudioSoundFieldManager::DetachFeeder(&pNode->m_Base, 0, pNode->m_pField);
    pNode->m_pFields->Release(pNode->m_pField);
    pNode->m_pField = nullptr;
  }
}

void plAudioAmbisonicBed::SetOrientation(plMaAmbiBedNode* pNode, const plMat3& mRotation)
{
  // while the device thread has not taken the previous orientation, this one is skipped; the next update brings a newer one
  if (pNode == nullptr || pNode->m_uiPendingState.load(std::memory_order_acquire) != 0)
    return;

  plAudioAmbisonics::ComputeRotationMatrix(pNode->m_uiOrder, mRotation, pNode->m_Pending);
  pNode->m_uiPendingState.store(1, std::memory_order_release);
}

plMat3 plAudioAmbisonicBed::ComputeRotation(const plVec3& vListenerForward, const plVec3& vListenerUp, const plVec3& vFrameForward, const plVec3& vFrameUp)
{
  // forward, right and up of a frame, as plAudioHrtfSpatializer::ToListenerSpace builds them
  auto MakeBasis = [](plVec3 vForward, plVec3 vUp, plVec3& out_vForward, plVec3& out_vRight, plVec3& out_vUp)
  {
    if (vForward.NormalizeIfNotZero(plVec3(1, 0, 0)).Failed())
      vForward.Set(1, 0, 0);

    plVec3 vRight = vUp.CrossRH(vForward);
    if (vRight.NormalizeIfNotZero(plVec3::MakeZero()).Failed())
    {
      vRight = vForward.GetOrthogonalVector().GetNormalized();
    }

    out_vForward = vForward;
    out_vRight = vRight;
    out_vUp = vForward.CrossRH(vRight);
  };

  plVec3 f, r, u;
  MakeBasis(vListenerForward, vListenerUp, f, r, u);
  plVec3 F, R, U;
  MakeBasis(vFrameForward, vFrameUp, F, R, U);

  // ambiX axes (front, left, up) of the clip in the world, then in the listener's ambiX frame (front, left, up)
  auto ToListenerAmbiX = [&](const plVec3& vWorld) { return plVec3(vWorld.Dot(f), -vWorld.Dot(r), vWorld.Dot(u)); };

  plMat3 m;
  m.SetColumn(0, ToListenerAmbiX(F));
  m.SetColumn(1, ToListenerAmbiX(-R));
  m.SetColumn(2, ToListenerAmbiX(U));
  return m;
}
