#include <EditorPluginPlasmaAudio/EditorPluginPlasmaAudioPCH.h>

#include <EditorFramework/Assets/AssetCurator.h>
#include <EditorPluginPlasmaAudio/Preferences/MiniAudioPreferences.h>

// clang-format off
PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plPlasmaAudioProjectPreferences, 1, plRTTIDefaultAllocator<plPlasmaAudioProjectPreferences>)
{
  PL_BEGIN_PROPERTIES
  {
    PL_MEMBER_PROPERTY("Mute", m_bMute),
    PL_MEMBER_PROPERTY("Volume", m_fMasterVolume)->AddAttributes(new plDefaultValueAttribute(1.0f), new plClampValueAttribute(0.0f, 1.0f)),
    PL_MEMBER_PROPERTY("AuditionMixer", m_sAuditionMixer)->AddAttributes(new plAssetBrowserAttribute("CompatibleAsset_Audio_Mixer")),
    PL_ACCESSOR_PROPERTY("AuditionWithHeadphones", GetAuditionWithHeadphones, SetAuditionWithHeadphones),
    PL_MEMBER_PROPERTY("GraphPreviewVolume", m_fGraphPreviewVolumeDb)->AddAttributes(new plDefaultValueAttribute(-12.0f), new plClampValueAttribute(-60.0f, 0.0f), new plSuffixAttribute(" dB")),
    PL_MEMBER_PROPERTY("GraphPreviewMute", m_bGraphPreviewMute),
  }
  PL_END_PROPERTIES;
}
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

plPlasmaAudioProjectPreferences::plPlasmaAudioProjectPreferences()
  : plPreferences(Domain::Project, "PlasmaAudio")
{
  plEditorEngineProcessConnection::s_Events.AddEventHandler(plMakeDelegate(&plPlasmaAudioProjectPreferences::ProcessEventHandler, this));
}

plPlasmaAudioProjectPreferences::~plPlasmaAudioProjectPreferences()
{
  plEditorEngineProcessConnection::s_Events.RemoveEventHandler(plMakeDelegate(&plPlasmaAudioProjectPreferences::ProcessEventHandler, this));
}

void plPlasmaAudioProjectPreferences::SetMute(bool bMute)
{
  m_bMute = bMute;

  SyncCVars();
}

void plPlasmaAudioProjectPreferences::SetVolume(float fVolume)
{
  m_fMasterVolume = plMath::Clamp(fVolume, 0.0f, 1.0f);

  SyncCVars();
}

void plPlasmaAudioProjectPreferences::SetAuditionWithHeadphones(bool bHeadphones)
{
  if (m_bAuditionWithHeadphones == bHeadphones)
    return;

  m_bAuditionWithHeadphones = bHeadphones;
  SyncCVars();
}

void plPlasmaAudioProjectPreferences::SetGraphPreview(float fVolumeDb, bool bMute)
{
  m_fGraphPreviewVolumeDb = plMath::Clamp(fVolumeDb, -60.0f, 0.0f);
  m_bGraphPreviewMute = bMute;
  TriggerPreferencesChangedEvent();
}

float plPlasmaAudioProjectPreferences::GetGraphPreviewGain() const
{
  return m_bGraphPreviewMute ? 0.0f : plMath::Pow(10.0f, m_fGraphPreviewVolumeDb / 20.0f);
}

void plPlasmaAudioProjectPreferences::SyncCVars()
{
  TriggerPreferencesChangedEvent();

  {
    // -1 follows the active profile's mode
    plChangeCVarMsgToEngine msg;
    msg.m_sCVarName = "PlasmaAudio.HeadphoneMode";
    msg.m_NewValue = m_bAuditionWithHeadphones ? 1 : -1;

    plEditorEngineProcessConnection::GetSingleton()->SendMessage(&msg);
  }

  {
    plChangeCVarMsgToEngine msg;
    msg.m_sCVarName = "PlasmaAudio.Mute";
    msg.m_NewValue = m_bMute;

    plEditorEngineProcessConnection::GetSingleton()->SendMessage(&msg);
  }

  {
    plChangeCVarMsgToEngine msg;
    msg.m_sCVarName = "PlasmaAudio.Volume";
    msg.m_NewValue = m_fMasterVolume;

    plEditorEngineProcessConnection::GetSingleton()->SendMessage(&msg);
  }
}

void plPlasmaAudioProjectPreferences::ProcessEventHandler(const plEditorEngineProcessConnection::Event& e)
{
  if (e.m_Type == plEditorEngineProcessConnection::Event::Type::ProcessRestarted)
  {
    SyncCVars();
  }
}

plString plPlasmaAudioProjectPreferences::GetAuditionMixer() const
{
  if (!m_sAuditionMixer.IsEmpty())
    return m_sAuditionMixer;

  plString sOnlyMixer;

  plAssetCurator::plLockedAssetTable assets = plAssetCurator::GetSingleton()->GetKnownAssets();
  for (auto it = assets->GetIterator(); it.IsValid(); ++it)
  {
    const plAssetInfo* pInfo = it.Value();
    if (pInfo->m_Info == nullptr || !plStringView(pInfo->m_Info->GetAssetsDocumentTypeName()).IsEqual("Audio Mixer"))
      continue;

    // several mixers: which one the game loads is not known
    if (!sOnlyMixer.IsEmpty())
      return plString();

    plStringBuilder sGuid;
    sOnlyMixer = plConversionUtils::ToString(it.Key(), sGuid);
  }

  return sOnlyMixer;
}
