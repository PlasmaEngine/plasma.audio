#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/Configuration/CVar.h>
#include <PlasmaAudioPlugin/Events/AudioSpatializer.h>
#include <PlasmaAudioPlugin/Spatial/AudioOrbitTest.h>

#include <cmath>

plCVarFloat cvar_PlasmaAudioHrtfOrbitSeconds("PlasmaAudio.HrtfOrbitSeconds", 4.0f, plCVarFlags::Default, "PlasmaAudio.HrtfOrbitTest: seconds per circle around the head");

namespace
{
  constexpr float s_fRadius = 2.0f;
  constexpr float s_fAmplitude = 0.2f;
  constexpr double s_fElevationCycleFactor = 2.5; ///< the rise and fall takes this many circles
} // namespace

plAudioOrbitTest::~plAudioOrbitTest()
{
  Stop();
}

plVec3 plAudioOrbitTest::GetDirection() const
{
  const double fCircle = plMath::Max(static_cast<double>(cvar_PlasmaAudioHrtfOrbitSeconds), 0.5);
  const double fAzimuth = 2.0 * plMath::Pi<double>() * m_fTime / fCircle;
  const double fElevation = plAngle::MakeFromDegree(30.0f).GetRadian() * std::sin(2.0 * plMath::Pi<double>() * m_fTime / (fCircle * s_fElevationCycleFactor));
  return plVec3(static_cast<float>(std::cos(fElevation) * std::cos(fAzimuth)), static_cast<float>(std::cos(fElevation) * std::sin(fAzimuth)), static_cast<float>(std::sin(fElevation)));
}

bool plAudioOrbitTest::Start(ma_engine* pEngine)
{
  // two seconds of pink noise in 180 ms bursts (bursts are easier to place than steady noise), looped; miniaudio is
  // built without its generators
  const plUInt32 uiRate = ma_engine_get_sample_rate(pEngine);
  const plUInt32 uiBurst = uiRate / 4;
  m_Samples.SetCountUninitialized(8 * uiBurst);
  plUInt32 uiState = 1234;
  float b[7] = {};
  for (plUInt32 i = 0; i < m_Samples.GetCount(); ++i)
  {
    uiState = uiState * 1664525u + 1013904223u;
    const float w = static_cast<float>(uiState >> 8) / static_cast<float>(1u << 23) - 1.0f;
    b[0] = 0.99886f * b[0] + w * 0.0555179f;
    b[1] = 0.99332f * b[1] + w * 0.0750759f;
    b[2] = 0.96900f * b[2] + w * 0.1538520f;
    b[3] = 0.86650f * b[3] + w * 0.3104856f;
    b[4] = 0.55000f * b[4] + w * 0.5329522f;
    b[5] = -0.7616f * b[5] - w * 0.0168980f;
    const float fPink = 0.11f * (b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + w * 0.5362f);
    b[6] = w * 0.115926f;

    const plUInt32 uiPos = i % uiBurst;
    const plUInt32 uiOn = uiBurst * 72 / 100;
    const plUInt32 uiRamp = plMath::Max(1u, uiRate / 200);
    float fGain = uiPos < uiOn ? 1.0f : 0.0f;
    if (uiPos < uiRamp)
      fGain = static_cast<float>(uiPos) / uiRamp;
    else if (uiPos < uiOn && uiPos + uiRamp >= uiOn)
      fGain = static_cast<float>(uiOn - uiPos) / uiRamp;

    m_Samples[i] = s_fAmplitude * fPink * fGain;
  }

  if (ma_audio_buffer_ref_init(ma_format_f32, 1, m_Samples.GetData(), m_Samples.GetCount(), &m_Buffer) != MA_SUCCESS)
    return false;

  if (ma_sound_init_from_data_source(pEngine, &m_Buffer, MA_SOUND_FLAG_NO_DEFAULT_ATTACHMENT, nullptr, &m_Sound) != MA_SUCCESS)
  {
    ma_audio_buffer_ref_uninit(&m_Buffer);
    return false;
  }

  m_pEngine = pEngine;
  ma_sound_set_looping(&m_Sound, MA_TRUE);
  // no distance gain, but panned: miniaudio's spatializer passes the input through unpanned with no attenuation model
  ma_sound_set_attenuation_model(&m_Sound, ma_attenuation_model_linear);
  ma_sound_set_rolloff(&m_Sound, 0.0f);
  ma_sound_set_doppler_factor(&m_Sound, 0.0f);

  // like an event voice: the active spatializer places it, else miniaudio pans it
  ma_node* pEndpoint = ma_node_graph_get_endpoint(ma_engine_get_node_graph(pEngine));
  m_pSpatializer = plAudioSpatializer::GetActive();
  m_pSpatializerNode = m_pSpatializer != nullptr ? m_pSpatializer->CreateVoiceNode(pEngine) : nullptr;
  if (m_pSpatializerNode != nullptr)
  {
    ma_sound_set_spatialization_enabled(&m_Sound, MA_FALSE);
    ma_node_attach_output_bus(&m_Sound, 0, m_pSpatializerNode, 0);
    ma_node_attach_output_bus(m_pSpatializerNode, 0, pEndpoint, 0);
  }
  else
  {
    m_pSpatializer = nullptr;
    ma_sound_set_spatialization_enabled(&m_Sound, MA_TRUE);
    ma_node_attach_output_bus(&m_Sound, 0, pEndpoint, 0);
  }

  m_bPlaying = true;
  Update(pEngine, true, plTime::MakeZero());
  ma_sound_start(&m_Sound);
  return true;
}

void plAudioOrbitTest::Stop()
{
  if (!m_bPlaying)
    return;

  ma_sound_uninit(&m_Sound);
  if (m_pSpatializerNode != nullptr)
    m_pSpatializer->DestroyVoiceNode(m_pSpatializerNode);
  ma_audio_buffer_ref_uninit(&m_Buffer);

  m_pSpatializerNode = nullptr;
  m_pSpatializer = nullptr;
  m_pEngine = nullptr;
  m_bPlaying = false;
}

void plAudioOrbitTest::Update(ma_engine* pEngine, bool bEnabled, plTime delta)
{
  if (!bEnabled || pEngine == nullptr || (m_bPlaying && pEngine != m_pEngine))
  {
    Stop();
    if (!bEnabled || pEngine == nullptr)
      return;
  }

  if (!m_bPlaying)
  {
    Start(pEngine);
    return;
  }

  m_fTime += delta.GetSeconds();

  // listener 0 in Plasma's coordinates (miniaudio's world up is Plasma's up negated)
  const ma_vec3f maPos = ma_engine_listener_get_position(pEngine, 0);
  const ma_vec3f maDir = ma_engine_listener_get_direction(pEngine, 0);
  const ma_vec3f maUp = ma_engine_listener_get_world_up(pEngine, 0);
  const plVec3 vListener(maPos.x, maPos.y, maPos.z);
  plVec3 vForward(maDir.x, maDir.y, maDir.z);
  plVec3 vUp(-maUp.x, -maUp.y, -maUp.z);
  vForward.NormalizeIfNotZero(plVec3(1, 0, 0)).IgnoreResult();
  plVec3 vRight = vUp.CrossRH(vForward);
  vRight.NormalizeIfNotZero(plVec3(0, 1, 0)).IgnoreResult();
  vUp = vForward.CrossRH(vRight);

  const plVec3 d = GetDirection();
  const plVec3 vEmitter = vListener + (vForward * d.x + vRight * d.y + vUp * d.z) * s_fRadius;
  ma_sound_set_position(&m_Sound, vEmitter.x, vEmitter.y, vEmitter.z);

  if (m_pSpatializerNode != nullptr)
  {
    plAudioSpatialVoiceState state;
    state.m_vEmitterPosition = vEmitter;
    state.m_vApparentPosition = vEmitter;
    state.m_vListenerPosition = vListener;
    state.m_vListenerForward = vForward;
    state.m_vListenerUp = vUp;
    m_pSpatializer->UpdateVoice(m_pSpatializerNode, state);
  }
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Spatial_AudioOrbitTest);
