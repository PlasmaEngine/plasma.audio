#include <EditorPluginPlasmaAudio/EditorPluginPlasmaAudioPCH.h>

#include <EditorPluginPlasmaAudio/HrtfSetAsset/AudioHrtfSetAsset.h>
#include <EditorPluginPlasmaAudio/HrtfSetAsset/AudioHrtfSetAssetManager.h>
#include <EditorPluginPlasmaAudio/HrtfSetAsset/AudioHrtfSetAssetWindow.h>

// clang-format off
PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioHrtfSetAssetDocumentManager, 1, plRTTIDefaultAllocator<plAudioHrtfSetAssetDocumentManager>)
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

plAudioHrtfSetAssetDocumentManager::plAudioHrtfSetAssetDocumentManager()
{
  plDocumentManager::s_Events.AddEventHandler(plMakeDelegate(&plAudioHrtfSetAssetDocumentManager::OnDocumentManagerEvent, this));

  m_DocTypeDesc.m_sDocumentTypeName = "Audio HRTF Set";
  m_DocTypeDesc.m_sFileExtension = "plAudioHrtfSetAsset";
  m_DocTypeDesc.m_sIcon = ":/AssetIcons/AudioHrtfSet.svg";
  m_DocTypeDesc.m_sAssetCategory = "Audio";
  m_DocTypeDesc.m_pDocumentType = plGetStaticRTTI<plAudioHrtfSetAssetDocument>();
  m_DocTypeDesc.m_pManager = this;
  m_DocTypeDesc.m_CompatibleTypes.PushBack("CompatibleAsset_Audio_HrtfSet");

  // the same format as the built-in set, read by plAudioHrtfResource
  m_DocTypeDesc.m_sResourceFileExtension = "plAudioHrtf";
  m_DocTypeDesc.m_AssetDocumentFlags = plAssetDocumentFlags::AutoTransformOnSave;
}

plAudioHrtfSetAssetDocumentManager::~plAudioHrtfSetAssetDocumentManager()
{
  plDocumentManager::s_Events.RemoveEventHandler(plMakeDelegate(&plAudioHrtfSetAssetDocumentManager::OnDocumentManagerEvent, this));
}

void plAudioHrtfSetAssetDocumentManager::OnDocumentManagerEvent(const plDocumentManager::Event& e)
{
  if (e.m_Type == plDocumentManager::Event::Type::DocumentWindowRequested && e.m_pDocument->GetDynamicRTTI() == plGetStaticRTTI<plAudioHrtfSetAssetDocument>())
  {
    new plAudioHrtfSetAssetDocumentWindow(e.m_pDocument); // NOLINT: Not a memory leak
  }
}

void plAudioHrtfSetAssetDocumentManager::InternalCreateDocument(plStringView sDocumentTypeName, plStringView sPath, bool bCreateNewDocument, plDocument*& out_pDocument, const plDocumentObject* pOpenContext)
{
  out_pDocument = new plAudioHrtfSetAssetDocument(sPath);
}

void plAudioHrtfSetAssetDocumentManager::InternalGetSupportedDocumentTypes(plDynamicArray<const plDocumentTypeDescriptor*>& inout_DocumentTypes) const
{
  inout_DocumentTypes.PushBack(&m_DocTypeDesc);
}
