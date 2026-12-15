#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <PlasmaAudioPlugin/Events/AudioSpatializer.h>

#include <MiniAudio/miniaudio.h>

namespace
{
  plAudioSpatializer* s_pActiveSpatializer = nullptr;
} // namespace

void plAudioSpatializer::SetActive(plAudioSpatializer* pSpatializer)
{
  s_pActiveSpatializer = pSpatializer;
}

plAudioSpatializer* plAudioSpatializer::GetActive()
{
  return s_pActiveSpatializer;
}

plResult plAudioSpatializer::AttachVoiceNode(ma_node* pNode, const plAudioSpatialVoiceTargets& targets)
{
  if (pNode == nullptr || targets.m_pBusInput == nullptr)
    return PL_FAILURE;

  return ma_node_attach_output_bus(pNode, 0, targets.m_pBusInput, 0) == MA_SUCCESS ? PL_SUCCESS : PL_FAILURE;
}

void plAudioSpatializer::DetachVoiceNode(ma_node* pNode)
{
  if (pNode != nullptr)
  {
    ma_node_detach_output_bus(pNode, 0);
  }
}

void plAudioSpatializer::ReleaseVoiceNode(ma_node* pNode)
{
  DetachVoiceNode(pNode);
  DestroyVoiceNode(pNode);
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Events_AudioSpatializer);
