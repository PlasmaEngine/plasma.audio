#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Foundation/IO/ChunkStream.h>
#include <PlasmaAudioPlugin/Platform/AudioPlatformConfig.h>

// clang-format off
PL_BEGIN_STATIC_REFLECTED_ENUM(plAudioSpeakerLayout, 1)
  PL_ENUM_CONSTANTS(plAudioSpeakerLayout::Device, plAudioSpeakerLayout::Stereo, plAudioSpeakerLayout::Surround51, plAudioSpeakerLayout::Surround71)
PL_END_STATIC_REFLECTED_ENUM;

PL_BEGIN_STATIC_REFLECTED_ENUM(plAudioSuspendPolicy, 1)
  PL_ENUM_CONSTANTS(plAudioSuspendPolicy::Pause, plAudioSuspendPolicy::KeepPlaying, plAudioSuspendPolicy::StopAll)
PL_END_STATIC_REFLECTED_ENUM;

PL_BEGIN_STATIC_REFLECTED_ENUM(plAudioHeadphoneMode, 1)
  PL_ENUM_CONSTANTS(plAudioHeadphoneMode::Auto, plAudioHeadphoneMode::Headphones, plAudioHeadphoneMode::Speakers)
PL_END_STATIC_REFLECTED_ENUM;

PL_BEGIN_STATIC_REFLECTED_ENUM(plAudioHrtfQuality, 1)
  PL_ENUM_CONSTANTS(plAudioHrtfQuality::Low, plAudioHrtfQuality::High)
PL_END_STATIC_REFLECTED_ENUM;

PL_BEGIN_STATIC_REFLECTED_ENUM(plAudioHrtfHeadModel, 1)
  PL_ENUM_CONSTANTS(plAudioHrtfHeadModel::Measured, plAudioHrtfHeadModel::Parametric)
PL_END_STATIC_REFLECTED_ENUM;

PL_BEGIN_STATIC_REFLECTED_ENUM(plAudioSpatialMode, 1)
  PL_ENUM_CONSTANTS(plAudioSpatialMode::Panning, plAudioSpatialMode::Ambisonics, plAudioSpatialMode::Auto)
PL_END_STATIC_REFLECTED_ENUM;

PL_BEGIN_STATIC_REFLECTED_ENUM(plAudioHrtfLowTier, 1)
  PL_ENUM_CONSTANTS(plAudioHrtfLowTier::Ambi, plAudioHrtfLowTier::Lite)
PL_END_STATIC_REFLECTED_ENUM;

PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plPlasmaAudioPlatformConfig, 1, plRTTIDefaultAllocator<plPlasmaAudioPlatformConfig>)
{
  PL_BEGIN_PROPERTIES
  {
    PL_MEMBER_PROPERTY("Backend", m_sBackend),
    PL_ENUM_MEMBER_PROPERTY("Speakers", plAudioSpeakerLayout, m_eSpeakers),
    PL_MEMBER_PROPERTY("SampleRate", m_uiSampleRate)->AddAttributes(new plClampValueAttribute(0, 192000)),
    PL_MEMBER_PROPERTY("PeriodMs", m_uiPeriodMs)->AddAttributes(new plClampValueAttribute(0, 100), new plSuffixAttribute(" ms")),
    PL_MEMBER_PROPERTY("FollowDefaultDevice", m_bFollowDefaultDevice)->AddAttributes(new plDefaultValueAttribute(true)),
    PL_ENUM_MEMBER_PROPERTY("SuspendPolicy", plAudioSuspendPolicy, m_eSuspendPolicy),
    PL_MEMBER_PROPERTY("SuspendFade", m_fSuspendFadeMs)->AddAttributes(new plDefaultValueAttribute(80.0f), new plClampValueAttribute(0.0f, 2000.0f), new plSuffixAttribute(" ms")),
    PL_ENUM_MEMBER_PROPERTY("HeadphoneMode", plAudioHeadphoneMode, m_eHeadphoneMode),
    PL_MEMBER_PROPERTY("HrtfSet", m_sHrtfSet)->AddAttributes(new plAssetBrowserAttribute("CompatibleAsset_Audio_HrtfSet", plDependencyFlags::Package)),
    PL_ENUM_MEMBER_PROPERTY("HrtfQuality", plAudioHrtfQuality, m_eHrtfQuality),
    PL_MEMBER_PROPERTY("HrtfMaxVoices", m_uiHrtfMaxVoices)->AddAttributes(new plDefaultValueAttribute(32), new plClampValueAttribute(0, 256)),
    PL_ENUM_MEMBER_PROPERTY("HrtfHeadModel", plAudioHrtfHeadModel, m_eHrtfHeadModel),
    PL_MEMBER_PROPERTY("HrtfHeadRadius", m_fHrtfHeadRadiusCm)->AddAttributes(new plDefaultValueAttribute(8.75f), new plClampValueAttribute(6.0f, 11.0f), new plSuffixAttribute(" cm")),
    PL_ENUM_MEMBER_PROPERTY("SpatialMode", plAudioSpatialMode, m_eSpatialMode),
    PL_MEMBER_PROPERTY("AmbisonicOrder", m_uiAmbisonicOrder)->AddAttributes(new plDefaultValueAttribute(3), new plClampValueAttribute(1, 3)),
    PL_ENUM_MEMBER_PROPERTY("HrtfLowTier", plAudioHrtfLowTier, m_eHrtfLowTier),
    PL_MEMBER_PROPERTY("SoundFieldPoolSize", m_uiSoundFieldPoolSize)->AddAttributes(new plDefaultValueAttribute(4), new plClampValueAttribute(1, 32)),
  }
  PL_END_PROPERTIES;
}
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

plUInt32 plAudioSpeakerLayout::GetChannelCount(Enum layout)
{
  switch (layout)
  {
    case Stereo:
      return 2;
    case Surround51:
      return 6;
    case Surround71:
      return 8;
    default:
      return 0;
  }
}

const char* plAudioHeadphoneMode::GetName(Enum mode)
{
  switch (mode)
  {
    case Auto:
      return "Auto";
    case Headphones:
      return "Headphones";
    case Speakers:
      return "Speakers";
  }
  return "?";
}

const char* plAudioSpatialMode::GetName(Enum mode)
{
  switch (mode)
  {
    case Panning:
      return "Panning";
    case Ambisonics:
      return "Ambisonics";
    case Auto:
      return "Auto";
  }
  return "?";
}

plUInt32 plAudioHrtfQuality::GetIrLength(Enum quality)
{
  return quality == Low ? 128 : 256;
}

void plPlasmaAudioPlatformConfig::SetPlatformDefaults(plStringView sTargetPlatform)
{
  if (sTargetPlatform.IsEqual_NoCase("Android"))
  {
    m_eHeadphoneMode = plAudioHeadphoneMode::Headphones;
    m_eHrtfQuality = plAudioHrtfQuality::Low;
    m_uiHrtfMaxVoices = 12;
    m_uiAmbisonicOrder = 1;
    m_eHrtfLowTier = plAudioHrtfLowTier::Lite;
  }
  else
  {
    m_eHeadphoneMode = plAudioHeadphoneMode::Auto;
    m_eHrtfQuality = plAudioHrtfQuality::High;
    m_uiHrtfMaxVoices = 32;
    m_uiAmbisonicOrder = 3;
    m_eHrtfLowTier = plAudioHrtfLowTier::Ambi;
  }

  m_eSpatialMode = plAudioSpatialMode::Panning;
  m_uiSoundFieldPoolSize = 4;
}

void plPlasmaAudioPlatformConfig::SaveRuntimeData(plChunkStreamWriter& inout_stream) const
{
  inout_stream.BeginChunk("plPlasmaAudioPlatformConfig", 4);

  inout_stream << m_sBackend;
  inout_stream << m_eSpeakers;
  inout_stream << m_uiSampleRate;
  inout_stream << m_uiPeriodMs;
  inout_stream << m_bFollowDefaultDevice;
  inout_stream << m_eSuspendPolicy;
  inout_stream << m_fSuspendFadeMs;

  // version 2
  inout_stream << m_eHeadphoneMode;
  inout_stream << m_sHrtfSet;
  inout_stream << m_eHrtfQuality;
  inout_stream << m_uiHrtfMaxVoices;

  // version 3
  inout_stream << m_eHrtfHeadModel;
  inout_stream << m_fHrtfHeadRadiusCm;

  // version 4
  inout_stream << m_eSpatialMode;
  inout_stream << m_uiAmbisonicOrder;
  inout_stream << m_eHrtfLowTier;
  inout_stream << m_uiSoundFieldPoolSize;

  inout_stream.EndChunk();
}

void plPlasmaAudioPlatformConfig::LoadRuntimeData(plChunkStreamReader& inout_stream)
{
  const auto& chunk = inout_stream.GetCurrentChunk();

  if (chunk.m_sChunkName == "plPlasmaAudioPlatformConfig" && chunk.m_uiChunkVersion >= 1)
  {
    inout_stream >> m_sBackend;
    inout_stream >> m_eSpeakers;
    inout_stream >> m_uiSampleRate;
    inout_stream >> m_uiPeriodMs;
    inout_stream >> m_bFollowDefaultDevice;
    inout_stream >> m_eSuspendPolicy;
    inout_stream >> m_fSuspendFadeMs;

#if PL_ENABLED(PL_PLATFORM_ANDROID)
    SetPlatformDefaults("Android");
#else
    SetPlatformDefaults("");
#endif

    if (chunk.m_uiChunkVersion >= 2)
    {
      inout_stream >> m_eHeadphoneMode;
      inout_stream >> m_sHrtfSet;
      inout_stream >> m_eHrtfQuality;
      inout_stream >> m_uiHrtfMaxVoices;
    }

    m_eHrtfHeadModel = plAudioHrtfHeadModel::Measured;
    m_fHrtfHeadRadiusCm = 8.75f;
    if (chunk.m_uiChunkVersion >= 3)
    {
      inout_stream >> m_eHrtfHeadModel;
      inout_stream >> m_fHrtfHeadRadiusCm;
    }

    if (chunk.m_uiChunkVersion >= 4)
    {
      inout_stream >> m_eSpatialMode;
      inout_stream >> m_uiAmbisonicOrder;
      inout_stream >> m_eHrtfLowTier;
      inout_stream >> m_uiSoundFieldPoolSize;
      m_uiAmbisonicOrder = plMath::Clamp(m_uiAmbisonicOrder, 1u, 3u);
      m_uiSoundFieldPoolSize = plMath::Clamp(m_uiSoundFieldPoolSize, 1u, 32u);
    }
  }
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Platform_AudioPlatformConfig);
