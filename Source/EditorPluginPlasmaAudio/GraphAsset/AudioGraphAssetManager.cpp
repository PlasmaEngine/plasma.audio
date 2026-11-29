#include <EditorPluginPlasmaAudio/EditorPluginPlasmaAudioPCH.h>

#include <EditorPluginPlasmaAudio/GraphAsset/AudioGraphAsset.h>
#include <EditorPluginPlasmaAudio/GraphAsset/AudioGraphAssetManager.h>
#include <EditorPluginPlasmaAudio/GraphAsset/AudioGraphAssetWindow.h>

// clang-format off
PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioGraphAssetDocumentManager, 1, plRTTIDefaultAllocator<plAudioGraphAssetDocumentManager>)
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

plAudioGraphAssetDocumentManager::plAudioGraphAssetDocumentManager()
{
  plDocumentManager::s_Events.AddEventHandler(plMakeDelegate(&plAudioGraphAssetDocumentManager::OnDocumentManagerEvent, this));

  m_DocTypeDesc.m_sDocumentTypeName = "Audio Graph";
  m_DocTypeDesc.m_sFileExtension = "plAudioGraphAsset";
  m_DocTypeDesc.m_sIcon = ":/AssetIcons/AudioGraph.svg";
  m_DocTypeDesc.m_sAssetCategory = "Audio";
  m_DocTypeDesc.m_pDocumentType = plGetStaticRTTI<plAudioGraphAssetDocument>();
  m_DocTypeDesc.m_pManager = this;
  m_DocTypeDesc.m_CompatibleTypes.PushBack("CompatibleAsset_Audio_Graph");

  m_DocTypeDesc.m_sResourceFileExtension = "plBinAudioGraph";
  m_DocTypeDesc.m_AssetDocumentFlags = plAssetDocumentFlags::AutoTransformOnSave;
}

plAudioGraphAssetDocumentManager::~plAudioGraphAssetDocumentManager()
{
  plDocumentManager::s_Events.RemoveEventHandler(plMakeDelegate(&plAudioGraphAssetDocumentManager::OnDocumentManagerEvent, this));
}

void plAudioGraphAssetDocumentManager::OnDocumentManagerEvent(const plDocumentManager::Event& e)
{
  switch (e.m_Type)
  {
    case plDocumentManager::Event::Type::DocumentWindowRequested:
    {
      if (e.m_pDocument->GetDynamicRTTI() == plGetStaticRTTI<plAudioGraphAssetDocument>())
      {
        new plAudioGraphAssetDocumentWindow(static_cast<plAudioGraphAssetDocument*>(e.m_pDocument)); // NOLINT: Not a memory leak
      }
    }
    break;
    default:
      break;
  }
}

void plAudioGraphAssetDocumentManager::InternalCreateDocument(plStringView sDocumentTypeName, plStringView sPath, bool bCreateNewDocument, plDocument*& out_pDocument, const plDocumentObject* pOpenContext)
{
  out_pDocument = new plAudioGraphAssetDocument(sPath);
}

void plAudioGraphAssetDocumentManager::InternalGetSupportedDocumentTypes(plDynamicArray<const plDocumentTypeDescriptor*>& inout_DocumentTypes) const
{
  inout_DocumentTypes.PushBack(&m_DocTypeDesc);
}
