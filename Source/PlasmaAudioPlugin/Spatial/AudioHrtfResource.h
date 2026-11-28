#pragma once

#include <Core/ResourceManager/Resource.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSet.h>

using plAudioHrtfResourceHandle = plTypedResourceHandle<class plAudioHrtfResource>;

struct PL_PLASMAAUDIOPLUGIN_DLL plAudioHrtfResourceDescriptor
{
  plAudioHrtfSet m_Set;
};

/// \brief An HRTF set loaded from a .plAudioHrtf file: the built-in set that ships with the package
/// (BuiltInSetPath) or one imported into a project.
///
/// The file may start with an asset file header (a transformed asset) or directly with the set (a baked file).
class PL_PLASMAAUDIOPLUGIN_DLL plAudioHrtfResource : public plResource
{
  PL_ADD_DYNAMIC_REFLECTION(plAudioHrtfResource, plResource);
  PL_RESOURCE_DECLARE_COMMON_CODE(plAudioHrtfResource);
  PL_RESOURCE_DECLARE_CREATEABLE(plAudioHrtfResource, plAudioHrtfResourceDescriptor);

public:
  /// \brief The SADIE II KEMAR set in the package's assets.
  static constexpr const char* BuiltInSetPath = ":plasma.audio/Hrtf/Default.plAudioHrtf";

  plAudioHrtfResource();
  ~plAudioHrtfResource();

  const plAudioHrtfSet& GetSet() const { return m_Set; }

  /// \brief Reads a set from a baked .plAudioHrtf file or a transformed HRTF Set asset.
  ///
  /// sPathOrAssetGuid is a file path or the GUID of an HRTF Set asset ("{ ... }"), which the data directories redirect
  /// to the transformed file. Fails (and logs) when the file is missing or corrupt.
  static plResult ReadSetFile(plStringView sPathOrAssetGuid, plAudioHrtfSet& out_set);

  /// \brief Reads a set from a stream that starts with an asset file header (a transformed asset) or with the set.
  static plResult ReadSet(plStreamReader& inout_stream, plAudioHrtfSet& out_set);

private:
  virtual plResourceLoadDesc UnloadData(Unload WhatToUnload) override;
  virtual plResourceLoadDesc UpdateContent(plStreamReader* pStream) override;
  virtual void UpdateMemoryUsage(MemoryUsage& out_NewMemoryUsage) override;

  plAudioHrtfSet m_Set;
};
