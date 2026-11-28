#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/Utilities/AssetFileHeader.h>
#include <Core/ResourceManager/ResourceManager.h>
#include <PlasmaAudioPlugin/Graph/AudioGraphResource.h>

// clang-format off
PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioGraphResource, 1, plRTTIDefaultAllocator<plAudioGraphResource>)
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

PL_RESOURCE_IMPLEMENT_COMMON_CODE(plAudioGraphResource);

plAudioGraphResource::plAudioGraphResource()
  : plResource(DoUpdate::OnAnyThread, 1)
{
}

plAudioGraphResource::~plAudioGraphResource() = default;

bool plAudioGraphResource::AreClipsReady() const
{
  for (const plAudioClipResourceHandle& hClip : m_Clips)
  {
    if (!hClip.IsValid())
      continue;

    plAudioClipResource* pClip = plResourceManager::BeginAcquireResource(hClip, plResourceAcquireMode::PointerOnly);
    const plResourceState state = pClip->GetLoadingState();
    plResourceManager::EndAcquireResource(pClip);

    if (state != plResourceState::Loaded && state != plResourceState::LoadedResourceMissing)
      return false;
  }
  return true;
}

void plAudioGraphResource::SetupClips()
{
  m_Clips.Clear();
  m_Clips.SetCount(m_Desc.m_Clips.GetCount());

  for (plUInt32 i = 0; i < m_Desc.m_Clips.GetCount(); ++i)
  {
    if (m_Desc.m_Clips[i].IsEmpty())
      continue;

    m_Clips[i] = plResourceManager::LoadResource<plAudioClipResource>(m_Desc.m_Clips[i]);
    plResourceManager::PreloadResource(m_Clips[i]);
  }
}

plResourceLoadDesc plAudioGraphResource::UnloadData(Unload WhatToUnload)
{
  PL_IGNORE_UNUSED(WhatToUnload);

  m_Desc = plAudioGraphDesc();
  m_Clips.Clear();
  m_Clips.Compact();

  plResourceLoadDesc res;
  res.m_uiQualityLevelsDiscardable = 0;
  res.m_uiQualityLevelsLoadable = 0;
  res.m_State = plResourceState::Unloaded;
  return res;
}

plResourceLoadDesc plAudioGraphResource::UpdateContent(plStreamReader* pStream)
{
  PL_LOG_BLOCK("plAudioGraphResource::UpdateContent", GetResourceIdOrDescription());

  plResourceLoadDesc res;
  res.m_uiQualityLevelsDiscardable = 0;
  res.m_uiQualityLevelsLoadable = 0;

  if (pStream == nullptr)
  {
    res.m_State = plResourceState::LoadedResourceMissing;
    return res;
  }

  // the standard file reader writes the absolute file path into the stream
  plString sAbsFilePath;
  (*pStream) >> sAbsFilePath;

  plAssetFileHeader header;
  header.Read(*pStream).IgnoreResult();

  if (m_Desc.Load(*pStream).Failed())
  {
    res.m_State = plResourceState::LoadedResourceMissing;
    return res;
  }

  SetupClips();

  res.m_State = plResourceState::Loaded;
  return res;
}

void plAudioGraphResource::UpdateMemoryUsage(MemoryUsage& out_NewMemoryUsage)
{
  out_NewMemoryUsage.m_uiMemoryCPU = sizeof(plAudioGraphResource) + m_Desc.m_Ops.GetHeapMemoryUsage() + m_Clips.GetHeapMemoryUsage();
  out_NewMemoryUsage.m_uiMemoryGPU = 0;
}

PL_RESOURCE_IMPLEMENT_CREATEABLE(plAudioGraphResource, plAudioGraphResourceDescriptor)
{
  m_Desc = descriptor.m_Desc;

  plResourceLoadDesc res;
  res.m_uiQualityLevelsDiscardable = 0;
  res.m_uiQualityLevelsLoadable = 0;

  if (m_Desc.ResolveTypes().Failed())
  {
    res.m_State = plResourceState::LoadedResourceMissing;
    return res;
  }

  SetupClips();
  res.m_State = plResourceState::Loaded;
  return res;
}

// ---------------------------------------------------------------------------------------------
// data source
// ---------------------------------------------------------------------------------------------

namespace
{
  ma_result GraphRead(ma_data_source* pDataSource, void* pFramesOut, ma_uint64 uiFrameCount, ma_uint64* pFramesRead)
  {
    auto* pSource = static_cast<plAudioGraphDataSource*>(pDataSource);
    plUInt32 uiDone = 0;

    if (pSource->m_pInstance != nullptr)
      uiDone = pSource->m_pInstance->Render(static_cast<float*>(pFramesOut), static_cast<plUInt32>(plMath::Min<ma_uint64>(uiFrameCount, 0x7FFFFFFF)));

    if (pFramesRead != nullptr)
      *pFramesRead = uiDone;

    return (uiDone == 0 && uiFrameCount > 0) ? MA_AT_END : MA_SUCCESS;
  }

  ma_result GraphSeek(ma_data_source* pDataSource, ma_uint64 uiFrameIndex)
  {
    auto* pSource = static_cast<plAudioGraphDataSource*>(pDataSource);
    if (uiFrameIndex == 0 && pSource->m_pInstance != nullptr && pSource->m_pInstance->GetRenderedFrames() == 0)
      return MA_SUCCESS;
    return MA_NOT_IMPLEMENTED;
  }

  ma_result GraphGetFormat(ma_data_source* pDataSource, ma_format* pFormat, ma_uint32* pChannels, ma_uint32* pSampleRate, ma_channel* pChannelMap, size_t uiChannelMapCap)
  {
    auto* pSource = static_cast<plAudioGraphDataSource*>(pDataSource);
    if (pFormat != nullptr)
      *pFormat = ma_format_f32;
    if (pChannels != nullptr)
      *pChannels = pSource->m_uiChannels;
    if (pSampleRate != nullptr)
      *pSampleRate = pSource->m_uiSampleRate;
    if (pChannelMap != nullptr)
      ma_channel_map_init_standard(ma_standard_channel_map_default, pChannelMap, uiChannelMapCap, pSource->m_uiChannels);
    return MA_SUCCESS;
  }

  ma_result GraphGetCursor(ma_data_source* pDataSource, ma_uint64* pCursor)
  {
    auto* pSource = static_cast<plAudioGraphDataSource*>(pDataSource);
    *pCursor = (pSource->m_pInstance != nullptr) ? pSource->m_pInstance->GetRenderedFrames() : 0;
    return MA_SUCCESS;
  }

  ma_result GraphGetLength(ma_data_source* pDataSource, ma_uint64* pLength)
  {
    PL_IGNORE_UNUSED(pDataSource);
    *pLength = 0;
    return MA_NOT_IMPLEMENTED;
  }

  ma_data_source_vtable s_GraphVTable = {GraphRead, GraphSeek, GraphGetFormat, GraphGetCursor, GraphGetLength, nullptr, 0};
} // namespace

ma_result plAudioGraphDataSource::Init(plAudioGraphInstance* pInstance, ma_uint32 uiSampleRate)
{
  m_pInstance = pInstance;
  m_uiChannels = pInstance->GetChannels();
  m_uiSampleRate = uiSampleRate;

  ma_data_source_config config = ma_data_source_config_init();
  config.vtable = &s_GraphVTable;
  return ma_data_source_init(&config, &m_Base);
}

void plAudioGraphDataSource::Uninit()
{
  ma_data_source_uninit(&m_Base);
  m_pInstance = nullptr;
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Graph_AudioGraphResource);
