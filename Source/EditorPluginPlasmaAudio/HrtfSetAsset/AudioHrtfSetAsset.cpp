#include <EditorPluginPlasmaAudio/EditorPluginPlasmaAudioPCH.h>

#include <EditorPluginPlasmaAudio/HrtfSetAsset/AudioHrtfSetAsset.h>
#include <EditorPluginPlasmaAudio/HrtfSetAsset/AudioSofaReader.h>
#include <Foundation/IO/OSFile.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfBaker.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSet.h>
#include <ToolsFoundation/Object/ObjectCommandAccessor.h>

// clang-format off
PL_BEGIN_STATIC_REFLECTED_ENUM(plAudioHrtfSetDensity, 1)
  PL_ENUM_CONSTANTS(plAudioHrtfSetDensity::Coarse, plAudioHrtfSetDensity::Standard, plAudioHrtfSetDensity::Fine)
PL_END_STATIC_REFLECTED_ENUM;

PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioHrtfSetAssetProperties, 1, plRTTIDefaultAllocator<plAudioHrtfSetAssetProperties>)
{
  PL_BEGIN_PROPERTIES
  {
    PL_MEMBER_PROPERTY("SourceFile", m_sSourceFile)->AddAttributes(new plFileBrowserAttribute("Select SOFA File", "*.sofa")),
    PL_MEMBER_PROPERTY("DisplayName", m_sDisplayName),
    PL_ENUM_MEMBER_PROPERTY("Density", plAudioHrtfSetDensity, m_Density),
    PL_MEMBER_PROPERTY("Taps", m_uiTaps)->AddAttributes(new plDefaultValueAttribute(256), new plClampValueAttribute(64, 1024)),
  }
  PL_END_PROPERTIES;
}
PL_END_DYNAMIC_REFLECTED_TYPE;

PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioHrtfSetAssetDocument, 1, plRTTINoAllocator)
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

plAudioHrtfSetAssetDocument::plAudioHrtfSetAssetDocument(plStringView sDocumentPath)
  : plSimpleAssetDocument<plAudioHrtfSetAssetProperties>(sDocumentPath, plAssetDocEngineConnection::None)
{
}

void plAudioHrtfSetAssetDocument::UpdateAssetDocumentInfo(plAssetDocumentInfo* pInfo) const
{
  SUPER::UpdateAssetDocumentInfo(pInfo);

  const plAudioHrtfSetAssetProperties* pProp = GetProperties();
  if (!pProp->m_sSourceFile.IsEmpty())
    pInfo->m_TransformDependencies.Insert(pProp->m_sSourceFile);
}

plTransformStatus plAudioHrtfSetAssetDocument::InternalTransformAsset(plStreamWriter& stream, plStringView sOutputTag, const plPlatformProfile* pAssetProfile, const plAssetFileHeader& AssetHeader, plBitflags<plTransformFlags> transformFlags)
{
  const plAudioHrtfSetAssetProperties* pProp = GetProperties();

  if (pProp->m_sSourceFile.IsEmpty())
    return plStatus("The HRTF set has no SOFA file.");

  plStringBuilder sAbsPath = pProp->m_sSourceFile;
  if (!plEditorApp::GetSingleton()->MakeDataDirectoryRelativePathAbsolute(sAbsPath))
    return plStatus(plFmt("Failed to make the SOFA file path absolute: '{0}'", pProp->m_sSourceFile));

  plAudioHrtfMeasurements measurements;
  PL_SUCCEED_OR_RETURN(plAudioSofaReader::Read(sAbsPath, measurements));

  if (!pProp->m_sDisplayName.IsEmpty())
    measurements.m_sName = pProp->m_sDisplayName;

  plAudioHrtfBakeSettings settings;
  settings.m_uiSubdivisions = plAudioHrtfSetDensity::GetSubdivisions(pProp->m_Density);
  settings.m_uiTaps = plMath::Clamp<plUInt32>(pProp->m_uiTaps, 64, 1024);

  plAudioHrtfSet set;
  PL_SUCCEED_OR_RETURN(plAudioHrtfBaker::Bake(measurements, settings, set));

  set.Write(stream);

  plLog::Info("HRTF set '{}': {} directions, {} faces, {} taps at {} Hz", set.GetName(), set.GetNumDirections(), set.GetNumFaces(), set.GetIrLength(), set.GetSampleRate());
  return plStatus(PL_SUCCESS);
}

//////////////////////////////////////////////////////////////////////////
// plAudioHrtfSetAssetDocumentGenerator
//////////////////////////////////////////////////////////////////////////

// clang-format off
PL_BEGIN_DYNAMIC_REFLECTED_TYPE(plAudioHrtfSetAssetDocumentGenerator, 1, plRTTIDefaultAllocator<plAudioHrtfSetAssetDocumentGenerator>)
PL_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

plAudioHrtfSetAssetDocumentGenerator::plAudioHrtfSetAssetDocumentGenerator()
{
  AddSupportedFileType("sofa");
}

plAudioHrtfSetAssetDocumentGenerator::~plAudioHrtfSetAssetDocumentGenerator() = default;

void plAudioHrtfSetAssetDocumentGenerator::GetImportModes(plStringView sAbsInputFile, plDynamicArray<plAssetDocumentGenerator::ImportMode>& out_modes) const
{
  plAssetDocumentGenerator::ImportMode& info = out_modes.ExpandAndGetRef();
  info.m_Priority = plAssetDocGeneratorPriority::HighPriority;
  info.m_sName = "Audio_HrtfSet";
  info.m_sIcon = ":/AssetIcons/AudioHrtfSet.svg";
}

plStatus plAudioHrtfSetAssetDocumentGenerator::Generate(plStringView sInputFileAbs, plStringView sMode, plDynamicArray<plDocument*>& out_generatedDocuments)
{
  plStringBuilder sOutFile = sInputFileAbs;
  sOutFile.ChangeFileExtension(GetDocumentExtension());

  if (plOSFile::ExistsFile(sOutFile))
  {
    plLog::Info("Skipping HRTF set import, file has been imported before: '{}'", sOutFile);
    return plStatus(PL_SUCCESS);
  }

  auto pApp = plEditorApp::GetSingleton();

  plStringBuilder sInputFileRel = sInputFileAbs;
  pApp->MakePathDataDirectoryRelative(sInputFileRel);

  plDocument* pDoc = pApp->CreateDocument(sOutFile, plDocumentFlags::None);
  if (pDoc == nullptr)
    return plStatus("Could not create target document");

  out_generatedDocuments.PushBack(pDoc);

  plAudioHrtfSetAssetDocument* pAssetDoc = plDynamicCast<plAudioHrtfSetAssetDocument*>(pDoc);
  if (pAssetDoc == nullptr)
    return plStatus("Target document is not a valid plAudioHrtfSetAssetDocument");

  plObjectCommandAccessor ca(pAssetDoc->GetCommandHistory());
  ca.StartTransaction("Init Values");
  ca.SetValueByName(pAssetDoc->GetPropertyObject(), "SourceFile", sInputFileRel.GetView()).AssertSuccess();
  ca.FinishTransaction();

  plLog::Success("Imported HRTF set: '{}'", sOutFile);
  return plStatus(PL_SUCCESS);
}
