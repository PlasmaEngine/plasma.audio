#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/IO/FileSystem/FileReader.h>
#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/Utilities/AssetFileHeader.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfResource.h>

// clang-format off
PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioHrtfResource, 1, plRTTIDefaultAllocator<plAudioHrtfResource>)
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

PL_RESOURCE_IMPLEMENT_COMMON_CODE(plAudioHrtfResource);

plAudioHrtfResource::plAudioHrtfResource()
  : plResource(DoUpdate::OnAnyThread, 1)
{
  ModifyMemoryUsage().m_uiMemoryCPU = sizeof(plAudioHrtfResource);
}

plAudioHrtfResource::~plAudioHrtfResource() = default;

plResourceLoadDesc plAudioHrtfResource::UnloadData(Unload WhatToUnload)
{
  m_Set.Clear();

  plResourceLoadDesc res;
  res.m_uiQualityLevelsDiscardable = 0;
  res.m_uiQualityLevelsLoadable = 0;
  res.m_State = plResourceState::Unloaded;
  return res;
}

plResourceLoadDesc plAudioHrtfResource::UpdateContent(plStreamReader* pStream)
{
  PL_LOG_BLOCK("plAudioHrtfResource::UpdateContent", GetResourceIdOrDescription());

  plResourceLoadDesc res;
  res.m_uiQualityLevelsDiscardable = 0;
  res.m_uiQualityLevelsLoadable = 0;
  res.m_State = plResourceState::LoadedResourceMissing;

  if (pStream == nullptr)
    return res;

  // the standard file reader writes the absolute file path into the stream
  plString sAbsFilePath;
  (*pStream) >> sAbsFilePath;

  if (ReadSet(*pStream, m_Set).Succeeded())
    res.m_State = plResourceState::Loaded;

  return res;
}

plResult plAudioHrtfResource::ReadSet(plStreamReader& inout_stream, plAudioHrtfSet& out_set)
{
  // a transformed asset starts with the asset file header, a baked file with the set's magic: read the first four
  // bytes, then give the set reader a stream that starts with them again
  plDefaultMemoryStreamStorage storage;
  {
    plMemoryStreamWriter writer(&storage);
    plUInt8 buffer[4096];
    while (true)
    {
      const plUInt64 uiRead = inout_stream.ReadBytes(buffer, sizeof(buffer));
      if (uiRead == 0)
        break;
      writer.WriteBytes(buffer, uiRead).IgnoreResult();
    }
  }

  plMemoryStreamReader reader(&storage);

  char magic[4] = {};
  if (storage.GetStorageSize64() >= 4)
  {
    reader.ReadBytes(magic, 4);
    reader.SetReadPosition(0);
  }

  if (plStringView(magic, magic + 4) != "PLHR")
  {
    plAssetFileHeader header;
    if (header.Read(reader).Failed())
      return PL_FAILURE;
  }

  return out_set.Read(reader);
}

plResult plAudioHrtfResource::ReadSetFile(plStringView sPathOrAssetGuid, plAudioHrtfSet& out_set)
{
  // an asset GUID goes to the transformed file; a plain path stays as it is
  plStringBuilder sFile;
  plFileSystem::ResolveAssetRedirection(sPathOrAssetGuid, sFile);

  plFileReader file;
  if (file.Open(sFile).Failed())
    return PL_FAILURE;

  return ReadSet(file, out_set);
}

void plAudioHrtfResource::UpdateMemoryUsage(MemoryUsage& out_NewMemoryUsage)
{
  out_NewMemoryUsage.m_uiMemoryCPU = sizeof(plAudioHrtfResource) + m_Set.GetMemoryUsage();
  out_NewMemoryUsage.m_uiMemoryGPU = 0;
}

PL_RESOURCE_IMPLEMENT_CREATEABLE(plAudioHrtfResource, plAudioHrtfResourceDescriptor)
{
  m_Set = std::move(descriptor.m_Set);

  plResourceLoadDesc res;
  res.m_uiQualityLevelsDiscardable = 0;
  res.m_uiQualityLevelsLoadable = 0;
  res.m_State = m_Set.IsValid() ? plResourceState::Loaded : plResourceState::LoadedResourceMissing;
  return res;
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Spatial_AudioHrtfResource);
