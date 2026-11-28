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

private:
  virtual plResourceLoadDesc UnloadData(Unload WhatToUnload) override;
  virtual plResourceLoadDesc UpdateContent(plStreamReader* pStream) override;
  virtual void UpdateMemoryUsage(MemoryUsage& out_NewMemoryUsage) override;

  plAudioHrtfSet m_Set;
};
