#pragma once

#include <EditorFramework/Assets/AssetDocumentGenerator.h>
#include <EditorFramework/Assets/SimpleAssetDocument.h>

/// \brief How many of the measured directions an HRTF Set keeps: the measured direction closest to each vertex of a
/// geodesic sphere.
struct plAudioHrtfSetDensity
{
  using StorageType = plUInt8;

  enum Enum
  {
    Coarse,   ///< 162 directions, about 16 degrees apart
    Standard, ///< 642 directions, about 8 degrees apart (the built-in set)
    Fine,     ///< 2562 directions, about 4 degrees apart

    Default = Standard
  };

  /// \brief The subdivisions of the geodesic sphere (plAudioHrtfBakeSettings::m_uiSubdivisions).
  static plUInt32 GetSubdivisions(Enum density) { return 2 + static_cast<plUInt32>(density); }
};

PL_DECLARE_REFLECTABLE_TYPE(PL_NO_LINKAGE, plAudioHrtfSetDensity);

/// \brief The settings of an HRTF Set asset: the SOFA file it is made from and how it is baked.
class plAudioHrtfSetAssetProperties : public plReflectedClass
{
  PL_ADD_DYNAMIC_REFLECTION(plAudioHrtfSetAssetProperties, plReflectedClass);

public:
  plString m_sSourceFile;  ///< a SOFA (AES69) SimpleFreeFieldHRIR file
  plString m_sDisplayName; ///< empty: the database and listener name of the file
  plEnum<plAudioHrtfSetDensity> m_Density;
  plUInt32 m_uiTaps = 256; ///< length of the responses in frames
};

/// \brief An HRTF set imported from a SOFA file, for PlasmaAudio's headphone mode.
///
/// The transform reads the file with libmysofa and bakes it like the built-in set (plAudioHrtfBaker) into the
/// .plAudioHrtf format. Games pick the set by the asset's GUID in `PlasmaAudio.HrtfSet` or the platform profile's
/// HrtfSet; SOFA is never read at runtime.
class plAudioHrtfSetAssetDocument : public plSimpleAssetDocument<plAudioHrtfSetAssetProperties>
{
  PL_ADD_DYNAMIC_REFLECTION(plAudioHrtfSetAssetDocument, plSimpleAssetDocument<plAudioHrtfSetAssetProperties>);

public:
  plAudioHrtfSetAssetDocument(plStringView sDocumentPath);

protected:
  virtual void UpdateAssetDocumentInfo(plAssetDocumentInfo* pInfo) const override;
  virtual plTransformStatus InternalTransformAsset(plStreamWriter& stream, plStringView sOutputTag, const plPlatformProfile* pAssetProfile,
    const plAssetFileHeader& AssetHeader, plBitflags<plTransformFlags> transformFlags) override;
};

//////////////////////////////////////////////////////////////////////////

/// \brief Imports SOFA files as HRTF Set assets ("Audio_HrtfSet").
class plAudioHrtfSetAssetDocumentGenerator : public plAssetDocumentGenerator
{
  PL_ADD_DYNAMIC_REFLECTION(plAudioHrtfSetAssetDocumentGenerator, plAssetDocumentGenerator);

public:
  plAudioHrtfSetAssetDocumentGenerator();
  ~plAudioHrtfSetAssetDocumentGenerator();

  virtual void GetImportModes(plStringView sAbsInputFile, plDynamicArray<plAssetDocumentGenerator::ImportMode>& out_modes) const override;
  virtual plStringView GetDocumentExtension() const override { return "plAudioHrtfSetAsset"; }
  virtual plStringView GetGeneratorGroup() const override { return "Audio"; }
  virtual plStatus Generate(plStringView sInputFileAbs, plStringView sMode, plDynamicArray<plDocument*>& out_generatedDocuments) override;
};
