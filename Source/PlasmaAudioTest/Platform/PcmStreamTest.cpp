#include <PlasmaAudioTest/PlasmaAudioTestPCH.h>

#include <Foundation/Types/ScopeExit.h>
#include <PlasmaAudioPlugin/Mixer/MiniAudioDspNodes.h>

PL_CREATE_SIMPLE_TEST_GROUP(PcmStream);

PL_CREATE_SIMPLE_TEST(PcmStream, SeekWhileDrainedOrPaused)
{
  ma_engine_config config = ma_engine_config_init();
  config.noDevice = MA_TRUE;
  config.channels = 2;
  config.sampleRate = 48000;
  ma_engine engine = {};
  if (!PL_TEST_BOOL(ma_engine_init(&config, &engine) == MA_SUCCESS))
    return;
  PL_SCOPE_EXIT(ma_engine_uninit(&engine));

  constexpr plUInt32 uiCapacity = 1024;
  for (const plUInt32 uiRemaining : {0u, 1u, 2u, uiCapacity})
  {
    plMaPcmStreamNode node = {};
    if (!PL_TEST_RESULT(plMiniAudioDsp::InitPcmStreamNode(&engine, &node, 1, config.sampleRate, uiCapacity)))
      return;
    PL_SCOPE_EXIT(plMiniAudioDsp::UninitPcmStreamNode(&node));
    if (!PL_TEST_BOOL(ma_node_attach_output_bus(&node.m_Base, 0, ma_engine_get_endpoint(&engine), 0) == MA_SUCCESS))
      return;

    float oldFrames[uiCapacity];
    for (float& sample : oldFrames)
      sample = 0.75f;
    float output[16] = {};
    ma_uint64 uiRead = 0;
    const auto Render = [&]()
    {
      PL_TEST_INT(ma_engine_read_pcm_frames(&engine, output, 8, &uiRead), MA_SUCCESS);
      PL_TEST_INT(uiRead, 8);
    };

    PL_TEST_INT(plMiniAudioDsp::WritePcmStreamFrames(&node, oldFrames, 8), 8);
    Render();
    PL_TEST_FLOAT(output[15], 0.75f, 0.00001f);
    PL_TEST_INT(plMiniAudioDsp::WritePcmStreamFrames(&node, oldFrames, uiRemaining), uiRemaining);

    // Two seeks can reach the producer before the callback runs, even on an already empty ring.
    node.m_bPaused.store(uiRemaining == 1);
    node.m_uiFlushRequested.fetch_add(1, std::memory_order_release);
    node.m_uiFlushRequested.fetch_add(1, std::memory_order_release);
    const float newFrames[8] = {0.25f};
    PL_TEST_INT(plMiniAudioDsp::GetPcmStreamFreeFrames(&node), 0);
    PL_TEST_INT(plMiniAudioDsp::WritePcmStreamFrames(&node, newFrames, 8), 0);
    Render();
    PL_TEST_INT(node.m_uiFramesRendered.load(), 0);
    PL_TEST_INT(plMiniAudioDsp::GetPcmStreamFreeFrames(&node), uiCapacity);

    PL_TEST_INT(plMiniAudioDsp::WritePcmStreamFrames(&node, newFrames, 8), 8);
    node.m_bPaused.store(false);
    Render();
    PL_TEST_INT(node.m_uiFramesRendered.load(), 8);
    // Interpolation starts from silence, never from the last sample before the seek.
    PL_TEST_FLOAT(output[0], 0.0f, 0.00001f);
    PL_TEST_FLOAT(output[2], 0.25f, 0.00001f);
  }
}
