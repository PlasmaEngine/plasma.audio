#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Core/Scripting/ScriptAttributes.h>
#include <Foundation/Configuration/CVar.h>
#include <PlasmaAudioPlugin/MiniAudioSingleton.h>
#include <PlasmaAudioPlugin/Scripting/ScriptExtensionClass_PlasmaAudio.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonics.h>

// clang-format off
PL_BEGIN_STATIC_REFLECTED_TYPE(plScriptExtensionClass_PlasmaAudio, plNoBase, 1, plRTTINoAllocator)
{
  PL_BEGIN_FUNCTIONS
  {
    PL_SCRIPT_FUNCTION_PROPERTY(SetHeadphoneMode, In, "Mode"),
    PL_SCRIPT_FUNCTION_PROPERTY(GetHeadphoneMode),
    PL_SCRIPT_FUNCTION_PROPERTY(IsHeadphoneOutput),
    PL_SCRIPT_FUNCTION_PROPERTY(GetHeadphoneModeReason),
    PL_SCRIPT_FUNCTION_PROPERTY(SetHrtfQuality, In, "Quality"),
    PL_SCRIPT_FUNCTION_PROPERTY(GetHrtfQuality),
    PL_SCRIPT_FUNCTION_PROPERTY(SetHrtfSet, In, "File"),
    PL_SCRIPT_FUNCTION_PROPERTY(GetHrtfSet),
    PL_SCRIPT_FUNCTION_PROPERTY(SetSpatialMode, In, "Mode"),
    PL_SCRIPT_FUNCTION_PROPERTY(GetSpatialMode),
    PL_SCRIPT_FUNCTION_PROPERTY(SetAmbisonicOrder, In, "Order"),
    PL_SCRIPT_FUNCTION_PROPERTY(IsAmbisonicActive),
  }
  PL_END_FUNCTIONS;
  PL_BEGIN_ATTRIBUTES
  {
    new plScriptExtensionAttribute("PlasmaAudio"),
  }
  PL_END_ATTRIBUTES;
}
PL_END_STATIC_REFLECTED_TYPE;
// clang-format on

namespace
{
  template <typename CVAR>
  CVAR* Find(plStringView sName)
  {
    return static_cast<CVAR*>(plCVar::FindCVarByName(sName));
  }
} // namespace

void plScriptExtensionClass_PlasmaAudio::SetHeadphoneMode(int iMode)
{
  if (plCVarInt* pCVar = Find<plCVarInt>("PlasmaAudio.HeadphoneMode"))
    *pCVar = plMath::Clamp(iMode, -1, static_cast<int>(plAudioHeadphoneMode::Speakers));
}

int plScriptExtensionClass_PlasmaAudio::GetHeadphoneMode()
{
  if (plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton())
    return static_cast<int>(pBackend->GetHeadphoneMode());

  const plCVarInt* pCVar = Find<plCVarInt>("PlasmaAudio.HeadphoneMode");
  return pCVar != nullptr ? plMath::Max(pCVar->GetValue(), 0) : 0;
}

bool plScriptExtensionClass_PlasmaAudio::IsHeadphoneOutput()
{
  const plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton();
  return pBackend != nullptr && pBackend->IsHeadphoneOutput();
}

plString plScriptExtensionClass_PlasmaAudio::GetHeadphoneModeReason()
{
  const plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton();
  return pBackend != nullptr ? pBackend->GetHeadphoneModeReason() : plString();
}

void plScriptExtensionClass_PlasmaAudio::SetHrtfQuality(int iQuality)
{
  if (plCVarInt* pCVar = Find<plCVarInt>("PlasmaAudio.HrtfQuality"))
    *pCVar = plMath::Clamp(iQuality, 0, static_cast<int>(plAudioHrtfQuality::High));
}

int plScriptExtensionClass_PlasmaAudio::GetHrtfQuality()
{
  const plCVarInt* pCVar = Find<plCVarInt>("PlasmaAudio.HrtfQuality");
  return pCVar != nullptr ? pCVar->GetValue() : static_cast<int>(plAudioHrtfQuality::High);
}

void plScriptExtensionClass_PlasmaAudio::SetHrtfSet(plStringView sFile)
{
  if (plCVarString* pCVar = Find<plCVarString>("PlasmaAudio.HrtfSet"))
    *pCVar = plString(sFile);
}

plString plScriptExtensionClass_PlasmaAudio::GetHrtfSet()
{
  const plCVarString* pCVar = Find<plCVarString>("PlasmaAudio.HrtfSet");
  return pCVar != nullptr ? pCVar->GetValue() : plString();
}

void plScriptExtensionClass_PlasmaAudio::SetSpatialMode(int iMode)
{
  if (plCVarInt* pCVar = Find<plCVarInt>("PlasmaAudio.SpatialMode"))
    *pCVar = plMath::Clamp(iMode, -1, static_cast<int>(plAudioSpatialMode::Auto));
}

int plScriptExtensionClass_PlasmaAudio::GetSpatialMode()
{
  if (plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton())
    return static_cast<int>(pBackend->GetSpatialMode());

  const plCVarInt* pCVar = Find<plCVarInt>("PlasmaAudio.SpatialMode");
  return pCVar != nullptr ? plMath::Max(pCVar->GetValue(), 0) : 0;
}

void plScriptExtensionClass_PlasmaAudio::SetAmbisonicOrder(int iOrder)
{
  if (plCVarInt* pCVar = Find<plCVarInt>("PlasmaAudio.AmbisonicOrder"))
    *pCVar = plMath::Clamp(iOrder, 1, static_cast<int>(plAudioAmbisonics::MaxOrder));
}

bool plScriptExtensionClass_PlasmaAudio::IsAmbisonicActive()
{
  const plMiniAudioSingleton* pBackend = plMiniAudioSingleton::GetSingleton();
  return pBackend != nullptr && pBackend->IsAmbisonicActive();
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Scripting_ScriptExtensionClass_PlasmaAudio);
