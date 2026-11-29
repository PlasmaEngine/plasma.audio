#pragma once

#include <Core/ResourceManager/Resource.h>
#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/Clips/AudioClipResource.h>
#include <PlasmaAudioPlugin/Graph/AudioGraphInstance.h>

using plAudioGraphResourceHandle = plTypedResourceHandle<class plAudioGraphResource>;

struct PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphResourceDescriptor
{
  plAudioGraphDesc m_Desc;
};

/// \brief A compiled Audio Graph (.plAudioGraph, transformed from a .plAudioGraphAsset).
///
/// An audio event plays it through a playlist entry that references the graph (plAudioEventPlaylistEntryDesc::m_sGraph).
/// The graph's clips are loaded with it, so a voice can open them without waiting.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphResource : public plResource
{
  PL_ADD_DYNAMIC_REFLECTION(plAudioGraphResource, plResource);
  PL_RESOURCE_DECLARE_COMMON_CODE(plAudioGraphResource);
  PL_RESOURCE_DECLARE_CREATEABLE(plAudioGraphResource, plAudioGraphResourceDescriptor);

public:
  plAudioGraphResource();
  ~plAudioGraphResource();

  PL_NODISCARD const plAudioGraphDesc& GetDesc() const { return m_Desc; }

  /// \brief A handle per entry of GetDesc().m_Clips.
  PL_NODISCARD plArrayPtr<const plAudioClipResourceHandle> GetClips() const { return m_Clips; }

  /// \brief Whether every clip of the graph finished loading (or is missing for good).
  PL_NODISCARD bool AreClipsReady() const;

private:
  virtual plResourceLoadDesc UnloadData(Unload WhatToUnload) override;
  virtual plResourceLoadDesc UpdateContent(plStreamReader* pStream) override;
  virtual void UpdateMemoryUsage(MemoryUsage& out_NewMemoryUsage) override;

  void SetupClips();

  plAudioGraphDesc m_Desc;
  plDynamicArray<plAudioClipResourceHandle> m_Clips;
};

/// \brief The miniaudio data source a graph voice plays through: it renders its plAudioGraphInstance on the device thread.
///
/// It reports no length and cannot seek (except to its start before it played); it reaches its end when the graph
/// finished. Its format is float at the engine's sample rate, mono or stereo as the graph.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioGraphDataSource
{
  ma_data_source_base m_Base;
  plAudioGraphInstance* m_pInstance = nullptr;
  ma_uint32 m_uiChannels = 1;
  ma_uint32 m_uiSampleRate = 48000;

  /// \brief Sets the data source up over an initialized instance. The instance must outlive the data source's use.
  ma_result Init(plAudioGraphInstance* pInstance, ma_uint32 uiSampleRate);
  void Uninit();
};
