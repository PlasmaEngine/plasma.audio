#include <EditorPluginPlasmaAudio/EditorPluginPlasmaAudioPCH.h>

#include <EditorFramework/Assets/AssetCurator.h>
#include <EditorFramework/Assets/AssetDocument.h>
#include <EditorFramework/Assets/AssetDocumentManager.h>
#include <EditorPluginPlasmaAudio/EngineUi/AudioEngineUi.h>
#include <EditorPluginPlasmaAudio/HrtfSetAsset/AudioHrtfSetView.h>
#include <EditorUi/Drawings.h>
#include <EditorUi/Surface.h>
#include <EditorUi/Widgets.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfResource.h>

namespace
{
  constexpr float s_fPad = 8.0f;
  constexpr float s_fHeader = plAudioEngineUi::SectionHeight;
  constexpr float s_fInfoTop = s_fHeader + 6.0f;
  constexpr float s_fMapTop = s_fInfoTop + 22.0f;
  constexpr float s_fPlotLabel = 16.0f;
  constexpr float s_fMapLabels = 20.0f; ///< the azimuth labels under the map
  constexpr float s_fMinimumHeight = s_fMapTop + 140.0f + s_fMapLabels + 8.0f + s_fPlotLabel + 110.0f + 22.0f;
  constexpr float s_fFloorDb = -40.0f;
  constexpr plUInt32 s_uiMagnitudeBins = 96;

  const plHashedString s_sDrawingEntry = plMakeHashedString("HrtfSet.Drawing");

  /// azimuth in degrees, positive to the left (as SOFA counts it); elevation in degrees
  void ToAngles(const plVec3& vDirection, float& out_fAzimuth, float& out_fElevation)
  {
    const plVec3 d = vDirection.GetNormalized();
    out_fAzimuth = plMath::ATan2(-d.y, d.x).GetDegree();
    out_fElevation = plMath::ASin(plMath::Clamp(d.z, -1.0f, 1.0f)).GetDegree();
  }

  /// the magnitude in dB of a response at a frequency, by a direct DFT term
  float MagnitudeDb(const float* pIr, plUInt32 uiLength, float fFrequency, float fSampleRate)
  {
    double fRe = 0.0, fIm = 0.0;
    const double fStep = 2.0 * plMath::Pi<double>() * fFrequency / fSampleRate;
    for (plUInt32 i = 0; i < uiLength; ++i)
    {
      fRe += pIr[i] * std::cos(fStep * i);
      fIm -= pIr[i] * std::sin(fStep * i);
    }

    const double fMag = std::sqrt(fRe * fRe + fIm * fIm);
    return static_cast<float>(20.0 * std::log10(plMath::Max(fMag, 1e-6)));
  }
} // namespace

plEditorUiAudioHrtfSet::plEditorUiAudioHrtfSet(plAssetDocument* pDocument)
  : plEditorUiContent("AudioHrtfSet")
  , m_pDocument(pDocument)
{
  if (IsReady())
    m_PointerSubscription = GetSurface()->m_PointerEvents.AddEventHandler(plMakeDelegate(&plEditorUiAudioHrtfSet::OnPointer, this));

  plAssetCurator::GetSingleton()->m_Events.AddEventHandler(plMakeDelegate(&plEditorUiAudioHrtfSet::AssetCuratorEventHandler, this));
}

plEditorUiAudioHrtfSet::~plEditorUiAudioHrtfSet()
{
  plAssetCurator::GetSingleton()->m_Events.RemoveEventHandler(plMakeDelegate(&plEditorUiAudioHrtfSet::AssetCuratorEventHandler, this));

  if (IsReady())
    GetSurface()->m_PointerEvents.RemoveEventHandler(m_PointerSubscription);
}

float plEditorUiAudioHrtfSet::GetMinimumHeight()
{
  return s_fMinimumHeight;
}

void plEditorUiAudioHrtfSet::AssetCuratorEventHandler(const plAssetCuratorEvent& e)
{
  // a transform of this asset writes a new output
  if (e.m_Type == plAssetCuratorEvent::Type::AssetUpdated && e.m_AssetGuid == m_pDocument->GetGuid())
  {
    m_bReload = true;
    RequestRedraw();
  }
}

void plEditorUiAudioHrtfSet::LoadSet()
{
  m_bReload = false;

  const plString sOutput = m_pDocument->GetAssetDocumentManager()->GetAbsoluteOutputFileName(m_pDocument->GetAssetDocumentTypeDescriptor(), m_pDocument->GetDocumentPath(), "");

  plAudioHrtfSet set;
  m_bLoaded = plAudioHrtfResource::ReadSetFile(sOutput, set).Succeeded() && set.IsValid();

  // without an output: why the last transform failed, if it did
  m_sProblem.Clear();
  if (!m_bLoaded)
  {
    const auto pSubAsset = plAssetCurator::GetSingleton()->GetSubAsset(m_pDocument->GetGuid());
    if (pSubAsset.isValid() && pSubAsset->m_pAssetInfo != nullptr && pSubAsset->m_pAssetInfo->m_TransformState == plAssetInfo::TransformError)
    {
      for (const plLogEntry& entry : pSubAsset->m_pAssetInfo->m_LogEntries)
      {
        if (entry.m_Type == plLogMsgType::ErrorMsg || entry.m_Type == plLogMsgType::SeriousWarningMsg)
          m_sProblem = entry.m_sMsg;
      }

      if (m_sProblem.IsEmpty())
        m_sProblem = "The transform failed; see the log.";
    }
  }

  if (m_bLoaded)
  {
    m_Set = std::move(set);

    // straight ahead to start with
    plAudioHrtfBlend blend;
    m_Set.Lookup(plVec3(1, 0, 0), blend);
    m_uiSelected = blend.m_uiDirection[0];
    for (plUInt32 i = 1; i < 3; ++i)
    {
      if (blend.m_fWeight[i] > blend.m_fWeight[0])
        m_uiSelected = blend.m_uiDirection[i];
    }
  }

  m_bDrawDirty = true;
}

plRectFloat plEditorUiAudioHrtfSet::GetMapRect() const
{
  const plVec2 size = IsReady() ? GetSurface()->GetLogicalSize() : plVec2(400.0f, s_fMinimumHeight);
  const float fWidth = plMath::Max(size.x - 2.0f * s_fPad - 12.0f, 60.0f);
  const float fHeight = plMath::Clamp(fWidth * 0.5f, 100.0f, plMath::Max(100.0f, (size.y - s_fMapTop) * 0.5f));
  return plRectFloat(s_fPad + 6.0f, s_fMapTop + 6.0f, fWidth, fHeight);
}

plRectFloat plEditorUiAudioHrtfSet::GetIrRect() const
{
  const plVec2 size = IsReady() ? GetSurface()->GetLogicalSize() : plVec2(400.0f, s_fMinimumHeight);
  const plRectFloat map = GetMapRect();
  const float fTop = map.y + map.height + s_fMapLabels + 8.0f + s_fPlotLabel;
  const float fHalf = (map.width - 16.0f) * 0.5f;
  return plRectFloat(map.x, fTop, fHalf, plMath::Max(size.y - fTop - 22.0f, 60.0f));
}

plRectFloat plEditorUiAudioHrtfSet::GetMagnitudeRect() const
{
  const plRectFloat ir = GetIrRect();
  return plRectFloat(ir.x + ir.width + 16.0f, ir.y, ir.width, ir.height);
}

plVec2 plEditorUiAudioHrtfSet::DirectionToMap(const plVec3& vDirection) const
{
  const plRectFloat map = GetMapRect();
  float fAzimuth, fElevation;
  ToAngles(vDirection, fAzimuth, fElevation);

  // the front in the middle, the left to the left
  return plVec2(map.x + (0.5f - fAzimuth / 360.0f) * map.width, map.y + (0.5f - fElevation / 180.0f) * map.height);
}

plInt32 plEditorUiAudioHrtfSet::PickDirection(const plVec2& vPos) const
{
  if (!m_bLoaded)
    return -1;

  const plRectFloat map = GetMapRect();
  if (!plRectFloat(map.x - 6.0f, map.y - 6.0f, map.width + 12.0f, map.height + 12.0f).Contains(vPos))
    return -1;

  plInt32 iBest = -1;
  float fBest = 12.0f * 12.0f;
  for (plUInt32 i = 0; i < m_Set.GetNumDirections(); ++i)
  {
    const float f = (DirectionToMap(m_Set.GetDirection(i)) - vPos).GetLengthSquared();
    if (f < fBest)
    {
      fBest = f;
      iBest = static_cast<plInt32>(i);
    }
  }

  return iBest;
}

void plEditorUiAudioHrtfSet::OnPointer(const plEditorUiPointerEvent& e)
{
  if (e.m_Type != plEditorUiPointerEvent::Type::Press || e.m_Button != plEditorUiPointerEvent::Button::Left)
    return;

  const plInt32 iPicked = PickDirection(e.m_vPosition);
  if (iPicked < 0 || static_cast<plUInt32>(iPicked) == m_uiSelected)
    return;

  m_uiSelected = static_cast<plUInt32>(iPicked);
  m_bDrawDirty = true;
  RequestRedraw();
}

plString plEditorUiAudioHrtfSet::GetToolTipAt(const plVec2& vLogical) const
{
  const plInt32 iPicked = PickDirection(vLogical);
  if (iPicked < 0)
    return plString();

  float fAzimuth, fElevation;
  ToAngles(m_Set.GetDirection(iPicked), fAzimuth, fElevation);

  plStringBuilder sText;
  sText.SetFormat("Azimuth {}°, elevation {}°", plArgF(fAzimuth, 0), plArgF(fElevation, 0));
  return sText;
}

void plEditorUiAudioHrtfSet::OnUiUpdate()
{
  if (!IsReady())
    return;

  if (m_bReload)
    LoadSet();

  if (GetSurface()->GetLogicalSize() != m_vBuiltSize)
    m_bRebuild = true;

  if (m_bRebuild)
    BuildDocument();

  if (m_bDrawDirty)
    Draw();
}

void plEditorUiAudioHrtfSet::BuildDocument()
{
  using namespace plEditorUi;

  m_bRebuild = false;
  m_vBuiltSize = GetSurface()->GetLogicalSize();

  plUiPanel* pRoot = Panel();
  pRoot->m_Color = Surface();
  DrawList(pRoot, "HrtfSet.Canvas", s_sDrawingEntry.GetView());

  SetDocument(Finish(pRoot));
  m_bDrawDirty = true;
}

void plEditorUiAudioHrtfSet::Draw()
{
  using namespace plEditorUi;

  m_bDrawDirty = false;
  m_Writer.Clear();

  const plVec2 size = GetSurface()->GetLogicalSize();
  const plColorGammaUB audio = plAudioEngineUi::AudioColor();

  plAudioEngineUi::SectionHeader(m_Writer, plRectFloat(0.0f, 0.0f, size.x, s_fHeader), "HRTF Set", audio, plStringView());

  if (!m_bLoaded)
  {
    if (m_sProblem.IsEmpty())
    {
      m_Writer.Text(plRectFloat(s_fPad, s_fInfoTop, size.x - 2.0f * s_fPad, 20.0f), "Not transformed yet: pick a SOFA file and transform the asset (Ctrl+E).", Muted(), FontSize - 1);
    }
    else
    {
      m_Writer.Text(plRectFloat(s_fPad, s_fInfoTop, size.x - 2.0f * s_fPad, 20.0f), "The SOFA file could not be imported:", Foreground(), FontSize - 1);
      m_Writer.Text(plRectFloat(s_fPad, s_fInfoTop + 20.0f, size.x - 2.0f * s_fPad, 20.0f), m_sProblem, plColorGammaUB(255, 120, 110), FontSize - 1);
    }
    plUiPublishDrawList(GetSurface()->GetBlackboard(), s_sDrawingEntry, m_Writer);
    return;
  }

  // what the set holds
  {
    plStringBuilder sInfo;
    sInfo.SetFormat("{}  ·  {} directions  ·  {} taps  ·  {} Hz", m_Set.GetName(), m_Set.GetNumDirections(), m_Set.GetIrLength(), m_Set.GetSampleRate());
    m_Writer.Text(plRectFloat(s_fPad, s_fInfoTop, size.x - 2.0f * s_fPad, 18.0f), sInfo, Foreground(), FontSize - 1);
  }

  // the map of the directions
  const plRectFloat map = GetMapRect();
  m_Writer.Rect(plRectFloat(map.x - 6.0f, map.y - 6.0f, map.width + 12.0f, map.height + 12.0f), Background(), 4.0f);

  for (float fAzimuth : {-180.0f, -90.0f, 0.0f, 90.0f, 180.0f})
  {
    const float x = plMath::Round(map.x + (0.5f - fAzimuth / 360.0f) * map.width) + 0.5f;
    m_Writer.Line(plVec2(x, map.y), plVec2(x, map.y + map.height), Line());
  }
  for (float fElevation : {-45.0f, 0.0f, 45.0f})
  {
    const float y = plMath::Round(map.y + (0.5f - fElevation / 180.0f) * map.height) + 0.5f;
    m_Writer.Line(plVec2(map.x, y), plVec2(map.x + map.width, y), Line());
  }

  const char* szAzimuthLabels[] = {"back", "left", "front", "right", "back"};
  for (plUInt32 i = 0; i < 5; ++i)
  {
    const float x = map.x + i * 0.25f * map.width;
    m_Writer.Text(plRectFloat(x - 30.0f, map.y + map.height + 6.0f, 60.0f, 11.0f), szAzimuthLabels[i], Dim(), MinFontSize, plUiTextHAlign::Center, plUiTextVAlign::Center, true);
  }

  for (plUInt32 i = 0; i < m_Set.GetNumDirections(); ++i)
  {
    if (i != m_uiSelected)
      m_Writer.Circle(DirectionToMap(m_Set.GetDirection(i)), 1.6f, plAudioEngineUi::Mix(Background(), audio, 0.75f));
  }
  m_Writer.Circle(DirectionToMap(m_Set.GetDirection(m_uiSelected)), 4.0f, Accent());

  // the selected direction
  const plRectFloat irRect = GetIrRect();
  const plRectFloat magRect = GetMagnitudeRect();
  const plUInt32 uiLength = m_Set.GetIrLength();
  const float* pLeft = m_Set.GetIr(m_uiSelected, 0);
  const float* pRight = m_Set.GetIr(m_uiSelected, 1);
  const plColorGammaUB leftColor = audio;
  const plColorGammaUB rightColor = Accent();

  {
    float fAzimuth, fElevation;
    ToAngles(m_Set.GetDirection(m_uiSelected), fAzimuth, fElevation);

    const float fItdMs = (m_Set.GetDelayRight(m_uiSelected) - m_Set.GetDelayLeft(m_uiSelected)) * 1000.0f / m_Set.GetSampleRate();
    plStringBuilder sLabel;
    sLabel.SetFormat("Azimuth {}°, elevation {}°  ·  interaural delay {} ms ({} first)", plArgF(fAzimuth, 0), plArgF(fElevation, 0), plArgF(plMath::Abs(fItdMs), 3),
      fItdMs >= 0.0f ? "left" : "right");
    m_Writer.Text(plRectFloat(irRect.x - 6.0f, irRect.y - s_fPlotLabel - 4.0f, size.x - 2.0f * s_fPad, 14.0f), sLabel, Foreground(), FontSize - 1);
  }

  // impulse responses: left and right, scaled to the larger peak
  {
    m_Writer.Rect(plRectFloat(irRect.x - 6.0f, irRect.y - 2.0f, irRect.width + 12.0f, irRect.height + 4.0f), Background(), 4.0f);
    const float fMid = irRect.y + irRect.height * 0.5f;
    m_Writer.Line(plVec2(irRect.x, fMid), plVec2(irRect.x + irRect.width, fMid), Line());

    float fPeak = 1e-6f;
    for (plUInt32 i = 0; i < uiLength; ++i)
      fPeak = plMath::Max(fPeak, plMath::Max(plMath::Abs(pLeft[i]), plMath::Abs(pRight[i])));

    for (plUInt32 uiEar = 0; uiEar < 2; ++uiEar)
    {
      const float* pIr = uiEar == 0 ? pLeft : pRight;
      plHybridArray<plVec2, 512> line;
      const plUInt32 uiStep = plMath::Max(1u, uiLength / plMath::Max(1u, static_cast<plUInt32>(irRect.width)));
      for (plUInt32 i = 0; i < uiLength; i += uiStep)
      {
        line.PushBack(plVec2(irRect.x + irRect.width * i / plMath::Max(1u, uiLength - 1), fMid - pIr[i] / fPeak * irRect.height * 0.45f));
      }
      m_Writer.Polyline(plUiPoints(line), uiEar == 0 ? leftColor : rightColor, 1.25f);
    }

    m_Writer.Text(plRectFloat(irRect.x, irRect.y + irRect.height + 4.0f, irRect.width, 12.0f), "Responses (minimum phase): left, right", Dim(), MinFontSize, plUiTextHAlign::Left, plUiTextVAlign::Center, true);
  }

  // magnitude responses over 100 Hz .. Nyquist on a log axis
  {
    m_Writer.Rect(plRectFloat(magRect.x - 6.0f, magRect.y - 2.0f, magRect.width + 12.0f, magRect.height + 4.0f), Background(), 4.0f);

    const float fRate = static_cast<float>(m_Set.GetSampleRate());
    const float fLow = 100.0f;
    const float fHigh = fRate * 0.5f;

    float fMaxDb = -1000.0f;
    plHybridArray<float, s_uiMagnitudeBins> db[2];
    for (plUInt32 uiEar = 0; uiEar < 2; ++uiEar)
    {
      for (plUInt32 k = 0; k < s_uiMagnitudeBins; ++k)
      {
        const float fFreq = fLow * plMath::Pow(fHigh / fLow, static_cast<float>(k) / (s_uiMagnitudeBins - 1));
        db[uiEar].PushBack(MagnitudeDb(uiEar == 0 ? pLeft : pRight, uiLength, fFreq, fRate));
        fMaxDb = plMath::Max(fMaxDb, db[uiEar].PeekBack());
      }
    }

    // 0 dB at the top is the louder ear's peak; 10 dB lines
    for (float fDb = 0.0f; fDb >= s_fFloorDb; fDb -= 10.0f)
    {
      const float y = plMath::Round(magRect.y + fDb / s_fFloorDb * magRect.height) + 0.5f;
      m_Writer.Line(plVec2(magRect.x, y), plVec2(magRect.x + magRect.width, y), Line());
    }

    for (plUInt32 uiEar = 0; uiEar < 2; ++uiEar)
    {
      plHybridArray<plVec2, s_uiMagnitudeBins> line;
      for (plUInt32 k = 0; k < s_uiMagnitudeBins; ++k)
      {
        const float fDb = plMath::Clamp(db[uiEar][k] - fMaxDb, s_fFloorDb, 0.0f);
        line.PushBack(plVec2(magRect.x + magRect.width * k / (s_uiMagnitudeBins - 1), magRect.y + fDb / s_fFloorDb * magRect.height));
      }
      m_Writer.Polyline(plUiPoints(line), uiEar == 0 ? leftColor : rightColor, 1.25f);
    }

    plStringBuilder sAxis;
    sAxis.SetFormat("Magnitude, 100 Hz to {} kHz, 10 dB lines", plArgF(fHigh / 1000.0f, 0));
    m_Writer.Text(plRectFloat(magRect.x, magRect.y + magRect.height + 4.0f, magRect.width, 12.0f), sAxis, Dim(), MinFontSize, plUiTextHAlign::Left, plUiTextVAlign::Center, true);
  }

  plUiPublishDrawList(GetSurface()->GetBlackboard(), s_sDrawingEntry, m_Writer);
}
