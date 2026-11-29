#include <EditorPluginPlasmaAudio/EditorPluginPlasmaAudioPCH.h>

#include <EditorPluginPlasmaAudio/HrtfSetAsset/AudioSofaReader.h>

#include <mysofa.h>

namespace
{
  plStringView ErrorText(int iError)
  {
    switch (iError)
    {
      case MYSOFA_INVALID_FORMAT:
        return "not a SOFA (HDF5) file";
      case MYSOFA_UNSUPPORTED_FORMAT:
        return "an HDF5 feature libmysofa does not read";
      case MYSOFA_NO_MEMORY:
        return "out of memory";
      case MYSOFA_READ_ERROR:
        return "the file could not be read";
      case MYSOFA_INVALID_ATTRIBUTES:
        return "not a SimpleFreeFieldHRIR file (missing or wrong attributes)";
      case MYSOFA_INVALID_DIMENSIONS:
      case MYSOFA_INVALID_DIMENSION_LIST:
        return "unexpected dimensions";
      case MYSOFA_INVALID_COORDINATE_TYPE:
        return "an unsupported coordinate type";
      case MYSOFA_ONLY_EMITTER_WITH_ECI_SUPPORTED:
        return "more than one emitter per measurement";
      case MYSOFA_ONLY_DELAYS_WITH_IR_OR_MR_SUPPORTED:
        return "delays in an unsupported layout";
      case MYSOFA_ONLY_THE_SAME_SAMPLING_RATE_SUPPORTED:
        return "measurements at different sample rates";
      case MYSOFA_RECEIVERS_WITH_RCI_SUPPORTED:
      case MYSOFA_RECEIVERS_WITH_CARTESIAN_SUPPORTED:
      case MYSOFA_INVALID_RECEIVER_POSITIONS:
        return "unsupported receiver (ear) positions";
      case MYSOFA_ONLY_SOURCES_WITH_MC_SUPPORTED:
        return "source positions in an unsupported layout";
      default:
        return "an unknown error";
    }
  }

  plString Attribute(MYSOFA_HRTF* pHrtf, const char* szName)
  {
    const char* szValue = mysofa_getAttribute(pHrtf->attributes, const_cast<char*>(szName));
    return szValue != nullptr ? plString(szValue) : plString();
  }
} // namespace

plStatus plAudioSofaReader::Read(plStringView sAbsolutePath, plAudioHrtfMeasurements& out_measurements)
{
  const plStringBuilder sPath = sAbsolutePath;

  int iError = MYSOFA_OK;
  MYSOFA_HRTF* pHrtf = mysofa_load(sPath.GetData(), &iError);
  if (pHrtf == nullptr || iError != MYSOFA_OK)
  {
    if (pHrtf != nullptr)
      mysofa_free(pHrtf);
    return plStatus(plFmt("'{}' could not be read: {} ({}).", sPath, ErrorText(iError), iError));
  }

  PL_SCOPE_EXIT(mysofa_free(pHrtf));

  iError = mysofa_check(pHrtf);
  if (iError != MYSOFA_OK)
    return plStatus(plFmt("'{}' is not a usable HRTF: {} ({}).", sPath, ErrorText(iError), iError));

  if (pHrtf->R != 2)
    return plStatus(plFmt("'{}' has {} receivers; an HRTF needs two ears.", sPath, pHrtf->R));

  const plUInt32 uiCount = pHrtf->M;
  const plUInt32 uiLength = pHrtf->N;
  if (uiCount < 4 || uiLength == 0 || pHrtf->DataIR.elements < uiCount * 2 * uiLength)
    return plStatus(plFmt("'{}' has {} measurements of {} frames.", sPath, uiCount, uiLength));

  if (pHrtf->DataSamplingRate.elements < 1)
    return plStatus(plFmt("'{}' has no sample rate.", sPath));

  // SOFA positions: +x forward, +y left, +z up; ours: +y right
  mysofa_tocartesian(pHrtf);
  if (pHrtf->SourcePosition.elements < uiCount * 3)
    return plStatus(plFmt("'{}' has no position for every measurement.", sPath));

  // delays stored apart from the responses: one per ear for all measurements, or one per measurement and ear
  const MYSOFA_ARRAY& delays = pHrtf->DataDelay;
  auto GetDelay = [&](plUInt32 uiMeasurement, plUInt32 uiEar) -> plUInt32
  {
    float fDelay = 0.0f;
    if (delays.elements >= uiCount * 2)
      fDelay = delays.values[uiMeasurement * 2 + uiEar];
    else if (delays.elements >= 2)
      fDelay = delays.values[uiEar];
    return static_cast<plUInt32>(plMath::Max(0.0f, plMath::Round(fDelay)));
  };

  plUInt32 uiMaxDelay = 0;
  for (plUInt32 m = 0; m < uiCount; ++m)
    uiMaxDelay = plMath::Max(uiMaxDelay, plMath::Max(GetDelay(m, 0), GetDelay(m, 1)));

  if (uiMaxDelay > 4096)
    return plStatus(plFmt("'{}' stores delays of up to {} frames; that is not an HRTF.", sPath, uiMaxDelay));

  out_measurements.m_uiSampleRate = static_cast<plUInt32>(plMath::Round(pHrtf->DataSamplingRate.values[0]));
  out_measurements.m_uiIrLength = uiLength + uiMaxDelay;
  out_measurements.m_Directions.SetCount(uiCount);
  out_measurements.m_Irs.Clear();
  out_measurements.m_Irs.SetCount(uiCount * 2 * out_measurements.m_uiIrLength, 0.0f);

  for (plUInt32 m = 0; m < uiCount; ++m)
  {
    const float* pPos = pHrtf->SourcePosition.values + m * 3;
    out_measurements.m_Directions[m] = plVec3(pPos[0], -pPos[1], pPos[2]);

    for (plUInt32 uiEar = 0; uiEar < 2; ++uiEar)
    {
      const float* pSrc = pHrtf->DataIR.values + (m * 2 + uiEar) * uiLength;
      float* pDst = out_measurements.m_Irs.GetData() + (m * 2 + uiEar) * out_measurements.m_uiIrLength + GetDelay(m, uiEar);
      plMemoryUtils::Copy(pDst, pSrc, uiLength);
    }
  }

  plStringBuilder sName = Attribute(pHrtf, "DatabaseName");
  const plString sListener = Attribute(pHrtf, "ListenerShortName");
  if (!sListener.IsEmpty())
  {
    if (!sName.IsEmpty())
      sName.Append(" ");
    sName.Append(sListener);
  }

  if (sName.IsEmpty())
    sName = sPath.GetFileName();

  plStringBuilder sSource = sPath.GetFileNameAndExtension();
  const plString sTitle = Attribute(pHrtf, "Title");
  const plString sLicense = Attribute(pHrtf, "License");
  if (!sTitle.IsEmpty())
    sSource.AppendFormat(", {}", sTitle);
  if (!sLicense.IsEmpty())
    sSource.AppendFormat(". {}", sLicense);

  out_measurements.m_sName = sName;
  out_measurements.m_sSource = sSource;

  return plStatus(PL_SUCCESS);
}
