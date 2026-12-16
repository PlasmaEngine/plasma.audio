#include <EditorPluginPlasmaAudio/EditorPluginPlasmaAudioPCH.h>

#include <EditorPluginPlasmaAudio/EngineUi/AudioEngineUi.h>
#include <EditorPluginPlasmaAudio/Platform/AudioPlatformsView.h>
#include <EditorUi/Menu.h>
#include <EditorUi/Surface.h>
#include <EditorUi/Widgets.h>
#include <GameUiPlugin/Components/UiCanvasComponent.h>

namespace
{
  const plHashedString s_sDrawingEntry = plMakeHashedString("Platforms.Drawing");

  constexpr float s_fPad = 12.0f;
  constexpr float s_fTabRow = 32.0f;
  constexpr float s_fRowPitch = 30.0f;
  constexpr float s_fLabelWidth = 110.0f;
  constexpr float s_fSideWidth = 290.0f;
  constexpr float s_fMaxControl = 420.0f;
  constexpr plUInt32 s_uiMaxLog = 24;

  constexpr float s_fMaxPeriodMs = 40.0f;
  constexpr float s_fMaxFadeMs = 500.0f;

  // rows of the settings column
  constexpr plUInt32 s_uiRowOutput = 0;
  constexpr plUInt32 s_uiRowBackend = 1;
  constexpr plUInt32 s_uiRowSpeakers = 2;
  constexpr plUInt32 s_uiRowRate = 3;
  constexpr plUInt32 s_uiRowPeriod = 4;
  constexpr plUInt32 s_uiRowDecoding = 5;
  constexpr plUInt32 s_uiRowOpus = 6;
  constexpr plUInt32 s_uiRowBars = 7; ///< three rows of bars
  constexpr plUInt32 s_uiRowSuspend = 10;
  constexpr plUInt32 s_uiRowPolicy = 11;
  constexpr plUInt32 s_uiRowFade = 12;
  constexpr plUInt32 s_uiRowSimulate = 13;
  constexpr plUInt32 s_uiRowHeadphones = 15;
  constexpr plUInt32 s_uiRowHeadphoneMode = 16;
  constexpr plUInt32 s_uiRowHrtfQuality = 17;
  constexpr plUInt32 s_uiRowHrtfVoices = 18;
  constexpr plUInt32 s_uiRowHrtfCost = 19;
  constexpr plUInt32 s_uiRowSpatial = 21;
  constexpr plUInt32 s_uiRowSpatialMode = 22;
  constexpr plUInt32 s_uiRowAmbiOrder = 23;
  constexpr plUInt32 s_uiRowAmbiCost = 24;

  constexpr float s_fMaxHrtfVoices = 64.0f;

  // sound field cost per 10 ms period at order 3 on a desktop CPU, as Ambisonics/SpeakerFields, Ambisonics/FieldCost and
  // Ambisonics/BinauralCost measure it (development build, optimised): the decode of one field for 7.1 (about 2 us per
  // speaker), its binaural decode, and what a voice costs on top of the tier it replaces (a panned voice on speakers, a
  // Lite voice on headphones); lower orders scale with the channel count
  constexpr float s_fFieldSpeakerMicroseconds = 16.0f;
  constexpr float s_fFieldBinauralMicroseconds = 35.0f;
  constexpr float s_fAmbiVoiceMicroseconds = 4.0f;
  constexpr float s_fAmbiBinauralVoiceMicroseconds = 2.0f;
  constexpr float s_fAmbiAssumedVoices = 32.0f; ///< the voices the estimate encodes

  constexpr const char* s_szSpatialModes[] = {"Panning (each voice between the speakers)", "Ambisonics (a sound field per bus)", "Auto (ambisonics on 4 or more speakers)"};
  constexpr const char* s_szAmbiOrders[] = {"Order 1 (4 channels)", "Order 2 (9 channels)", "Order 3 (16 channels)"};
  constexpr const char* s_szLowTiers[] = {"Low tier: ambisonic", "Low tier: Lite"};

  // HRTF cost per Full voice and 10 ms period, as Hrtf/Cost measures it on a desktop CPU with every voice moving (a new
  // response each period); a mobile CPU is assumed to take three times as long
  constexpr float s_fHrtfMicrosecondsHigh = 8.5f;
  constexpr float s_fHrtfMicrosecondsLow = 7.5f;
  constexpr float s_fMobileFactor = 3.0f;
  constexpr float s_fHrtfBudgetMicroseconds = 1500.0f;

  constexpr const char* s_szHeadphoneModes[] = {"Auto (headphones when the OS reports them)", "Headphones (HRTF)", "Speakers"};
  constexpr const char* s_szHrtfQualities[] = {"Low (128 taps)", "High (256 taps)"};
  constexpr const char* s_szHeadModels[] = {"Measured head", "Parametric head"};
  constexpr float s_fHeadModelX = 220.0f; ///< the head dropdown, after the quality's on the same row
  constexpr float s_fHeadModelWidth = 180.0f;

  constexpr const char* s_szSpeakers[] = {"Device", "Stereo", "5.1", "7.1"};
  constexpr plUInt32 s_uiRates[] = {0, 44100, 48000, 96000};
  constexpr const char* s_szPolicies[] = {"Pause everything, resume where it was", "Keep playing (background audio)", "Stop everything"};

  plString IndexedName(const char* szPrefix, plUInt32 uiIndex)
  {
    plStringBuilder s;
    s.SetFormat("{}.{}", szPrefix, uiIndex);
    return s;
  }

  plString RateText(plUInt32 uiRate)
  {
    if (uiRate == 0)
      return "Device";

    plStringBuilder s;
    s.SetFormat("{} Hz", uiRate);
    return s;
  }
} // namespace

plEditorUiAudioPlatformsView::plEditorUiAudioPlatformsView()
  : plEditorUiContent("AudioPlatforms")
{
  if (IsReady())
  {
    m_PointerSubscription = GetSurface()->m_PointerEvents.AddEventHandler(plMakeDelegate(&plEditorUiAudioPlatformsView::OnPointer, this));
  }
}

plEditorUiAudioPlatformsView::~plEditorUiAudioPlatformsView()
{
  if (IsReady())
  {
    GetSurface()->m_PointerEvents.RemoveEventHandler(m_PointerSubscription);
  }
}

void plEditorUiAudioPlatformsView::SetProfiles(plArrayPtr<const plString> names, plUInt32 uiShown, plUInt32 uiActive)
{
  if (m_Profiles == names && m_uiShownProfile == uiShown && m_uiActiveProfile == uiActive)
    return;

  m_Profiles = names;
  m_uiShownProfile = uiShown;
  m_uiActiveProfile = uiActive;
  m_bRebuild = true;
  RequestRedraw();
}

void plEditorUiAudioPlatformsView::SetConfig(const plPlasmaAudioPlatformConfig& config)
{
  m_Config.m_sBackend = config.m_sBackend;
  m_Config.m_eSpeakers = config.m_eSpeakers;
  m_Config.m_uiSampleRate = config.m_uiSampleRate;
  m_Config.m_uiPeriodMs = config.m_uiPeriodMs;
  m_Config.m_bFollowDefaultDevice = config.m_bFollowDefaultDevice;
  m_Config.m_eSuspendPolicy = config.m_eSuspendPolicy;
  m_Config.m_fSuspendFadeMs = config.m_fSuspendFadeMs;
  m_Config.m_eHeadphoneMode = config.m_eHeadphoneMode;
  m_Config.m_sHrtfSet = config.m_sHrtfSet;
  m_Config.m_eHrtfQuality = config.m_eHrtfQuality;
  m_Config.m_uiHrtfMaxVoices = config.m_uiHrtfMaxVoices;
  m_Config.m_eHrtfHeadModel = config.m_eHrtfHeadModel;
  m_Config.m_fHrtfHeadRadiusCm = config.m_fHrtfHeadRadiusCm;
  m_Config.m_eSpatialMode = config.m_eSpatialMode;
  m_Config.m_uiAmbisonicOrder = config.m_uiAmbisonicOrder;
  m_Config.m_eHrtfLowTier = config.m_eHrtfLowTier;
  m_Config.m_uiSoundFieldPoolSize = config.m_uiSoundFieldPoolSize;
  m_bDrawDirty = true;
  RequestRedraw();
}

void plEditorUiAudioPlatformsView::SetShownPlatform(plStringView sPlatform)
{
  if (m_sPlatform == sPlatform)
    return;

  m_sPlatform = sPlatform;
  m_bDrawDirty = true;
  RequestRedraw();
}

void plEditorUiAudioPlatformsView::SetBackends(plArrayPtr<const plString> names)
{
  m_Backends = names;
  m_bDrawDirty = true;
}

void plEditorUiAudioPlatformsView::SetOutput(plStringView sDevice, plStringView sState)
{
  if (m_sDevice == sDevice && m_sState == sState)
    return;

  m_sDevice = sDevice;
  m_sState = sState;
  m_bDrawDirty = true;
  RequestRedraw();
}

void plEditorUiAudioPlatformsView::AddLog(plStringView sText, LogKind kind)
{
  if (m_Log.GetCount() >= s_uiMaxLog)
    m_Log.RemoveAtAndCopy(0);

  LogLine& line = m_Log.ExpandAndGetRef();
  line.m_sText = sText;
  line.m_Kind = kind;
  m_bDrawDirty = true;
  RequestRedraw();
}

void plEditorUiAudioPlatformsView::SetSimdName(plStringView sName)
{
  m_sSimd = sName;
  m_bDrawDirty = true;
}

void plEditorUiAudioPlatformsView::SetBenchmark(const plAudioCodecBenchmark::Result& result)
{
  m_Benchmark = result;
  m_bHasBenchmark = true;
  m_bDrawDirty = true;
  RequestRedraw();
}

void plEditorUiAudioPlatformsView::SetBenchmarkRunning(bool bRunning)
{
  m_bBenchmarkRunning = bRunning;
  m_bDrawDirty = true;
  RequestRedraw();
}

void plEditorUiAudioPlatformsView::SetSuspendRunning(bool bRunning)
{
  m_bSuspendRunning = bRunning;
  m_bDrawDirty = true;
  RequestRedraw();
}

float plEditorUiAudioPlatformsView::GetRowY(plUInt32 uiRow) const
{
  return s_fTabRow + 8.0f + uiRow * s_fRowPitch;
}

float plEditorUiAudioPlatformsView::GetSideX() const
{
  const float fWidth = IsReady() ? GetSurface()->GetLogicalSize().x : 900.0f;
  return plMath::Max(fWidth - s_fSideWidth, 360.0f);
}

plRectFloat plEditorUiAudioPlatformsView::GetSliderRect(Slider slider) const
{
  const float x = s_fPad + s_fLabelWidth;
  const float fWidth = plMath::Min(GetSideX() - x - s_fPad - 70.0f, s_fMaxControl);
  const plUInt32 uiRow = slider == Slider::Period ? s_uiRowPeriod : (slider == Slider::Fade ? s_uiRowFade : s_uiRowHrtfVoices);
  return plRectFloat(x, GetRowY(uiRow) + 6.0f, plMath::Max(fWidth, 60.0f), plEditorUi::ControlHeight - 12.0f);
}

void plEditorUiAudioPlatformsView::OnUiUpdate()
{
  if (!IsReady())
    return;

  if (GetSurface()->GetLogicalSize() != m_vBuiltSize)
    m_bRebuild = true;

  if (m_bRebuild)
    BuildDocument();

  if (m_bDrawDirty)
    Draw();
}

void plEditorUiAudioPlatformsView::BuildDocument()
{
  using namespace plEditorUi;

  m_bRebuild = false;
  m_vBuiltSize = GetSurface()->GetLogicalSize();

  plUiPanel* pRoot = Panel();
  pRoot->m_Color = Surface();
  DrawList(pRoot, "Platforms.Drawing", s_sDrawingEntry.GetView());

  plBlackboard* pBoard = &GetSurface()->GetBlackboard();

  // profile tabs
  float x = s_fPad;
  for (plUInt32 i = 0; i < m_Profiles.GetCount(); ++i)
  {
    const float fWidth = MeasureText(m_Profiles[i], FontSize) + 28.0f;
    plAudioEngineUi::HitButton(pRoot, plRectFloat(x, 2.0f, fWidth, s_fTabRow - 4.0f), IndexedName("Pf.Tab", i), i == m_uiActiveProfile ? "The profile the editor runs: changes apply to its engine process at once" : "Changes are saved with this profile", pBoard);
    x += fWidth;
  }

  const float fControlX = s_fPad + s_fLabelWidth;
  const float fControl = plMath::Min(GetSideX() - fControlX - s_fPad, s_fMaxControl);

  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX, GetRowY(s_uiRowBackend), fControl, ControlHeight), "Pf.Backend", "The output backend; a backend plugin adds its own entry", pBoard);
  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX, GetRowY(s_uiRowSpeakers), 150.0f, ControlHeight), "Pf.Speakers", "The speaker layout the output mixes for", pBoard);
  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX + 170.0f, GetRowY(s_uiRowSpeakers), 230.0f, ControlHeight), "Pf.Follow", "Moves to the new default device when the system's default changes", pBoard);
  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX, GetRowY(s_uiRowRate), 150.0f, ControlHeight), "Pf.Rate", "The output sample rate", pBoard);

  const float fBench = plAudioEngineUi::TextButtonWidth("Run decode benchmark", false);
  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX + fControl - fBench, GetRowY(s_uiRowOpus), fBench, ControlHeight), "Pf.Bench", "Decodes a test signal for a moment with each codec on this computer", pBoard);

  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX, GetRowY(s_uiRowPolicy), fControl, ControlHeight), "Pf.Policy", "What the output does while the application is suspended", pBoard);
  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX, GetRowY(s_uiRowSimulate), plAudioEngineUi::TextButtonWidth("Simulate suspend", false), ControlHeight), "Pf.Suspend", "Suspends the editor's engine process for a moment and resumes it, as a platform does", pBoard);

  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX, GetRowY(s_uiRowHeadphoneMode), fControl, ControlHeight), "Pf.Headphones", "How a game starts out until the player picks a headphone mode (PlasmaAudio.HeadphoneMode)", pBoard);
  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX, GetRowY(s_uiRowHrtfQuality), 200.0f, ControlHeight), "Pf.HrtfQuality", "The length of the head-related responses: longer ones keep more detail, shorter ones cost less", pBoard);
  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX + s_fHeadModelX, GetRowY(s_uiRowHrtfQuality), s_fHeadModelWidth, ControlHeight), "Pf.HeadModel",
    "Measured: an HRTF set (the profile's HrtfSet, else the built-in KEMAR head). Parametric: a spherical head computed from its radius, no data; weaker height cues", pBoard);

  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX, GetRowY(s_uiRowSpatialMode), fControl, ControlHeight), "Pf.SpatialMode", "How voices are placed on speakers until the player picks a mode (PlasmaAudio.SpatialMode)", pBoard);
  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX, GetRowY(s_uiRowAmbiOrder), 200.0f, ControlHeight), "Pf.AmbiOrder", "Higher orders place sounds more sharply and cost more: (order + 1)^2 channels per sound field", pBoard);
  plAudioEngineUi::HitButton(pRoot, plRectFloat(fControlX + s_fHeadModelX, GetRowY(s_uiRowAmbiOrder), s_fHeadModelWidth, ControlHeight), "Pf.LowTier",
    "Headphones, beyond the Full voices. Ambisonic: one binaural sound field per bus, front, back and height stay (order 2 or more). Lite: left and right only", pBoard);

  SetDocument(Finish(pRoot));
  m_bDrawDirty = true;
}

void plEditorUiAudioPlatformsView::Draw()
{
  using namespace plEditorUi;

  m_bDrawDirty = false;
  m_Writer.Clear();

  const plVec2 size = GetSurface()->GetLogicalSize();

  // profile tabs: the shown one underlined, the active one with a dot
  m_Writer.Rect(plRectFloat(0.0f, 0.0f, size.x, s_fTabRow), Surface());
  m_Writer.Rect(plRectFloat(0.0f, s_fTabRow - 1.0f, size.x, 1.0f), Line());

  float x = s_fPad;
  for (plUInt32 i = 0; i < m_Profiles.GetCount(); ++i)
  {
    const float fWidth = MeasureText(m_Profiles[i], FontSize) + 28.0f;
    const bool bShown = i == m_uiShownProfile;

    if (i == m_uiActiveProfile)
      m_Writer.Rect(plRectFloat(x + 6.0f, s_fTabRow * 0.5f - 2.0f, 4.0f, 4.0f), Accent(), 2.0f);

    m_Writer.Text(plRectFloat(x + 14.0f, 0.0f, fWidth - 14.0f, s_fTabRow), m_Profiles[i], bShown ? Foreground() : Muted(), FontSize);
    if (bShown)
      m_Writer.Rect(plRectFloat(x + 4.0f, s_fTabRow - 3.0f, fWidth - 8.0f, 2.0f), Accent());

    x += fWidth;
  }

  if (m_Profiles.IsEmpty())
    m_Writer.Text(plRectFloat(s_fPad, 0.0f, 400.0f, s_fTabRow), "no asset profiles", Dim(), FontSize);

  DrawSettings();
  DrawSide();

  plUiPublishDrawList(GetSurface()->GetBlackboard(), s_sDrawingEntry, m_Writer);
}

void plEditorUiAudioPlatformsView::DrawSettings()
{
  using namespace plEditorUi;

  const float fSideX = GetSideX();
  const float fControlX = s_fPad + s_fLabelWidth;
  const float fControl = plMath::Min(fSideX - fControlX - s_fPad, s_fMaxControl);
  const plColorGammaUB audio = plAudioEngineUi::AudioColor();

  auto section = [&](plUInt32 uiRow, plStringView sTitle)
  { m_Writer.Text(plRectFloat(s_fPad, GetRowY(uiRow) + 8.0f, 300.0f, 16.0f), sTitle, Muted(), MinFontSize, plUiTextHAlign::Left, plUiTextVAlign::Center, true); };

  auto label = [&](plUInt32 uiRow, plStringView sText)
  { m_Writer.Text(plRectFloat(s_fPad, GetRowY(uiRow), s_fLabelWidth - 8.0f, ControlHeight), sText, Foreground(), FontSize - 1); };

  // output
  section(s_uiRowOutput, "OUTPUT");

  label(s_uiRowBackend, "Backend");
  plAudioEngineUi::Dropdown(m_Writer, plRectFloat(fControlX, GetRowY(s_uiRowBackend), fControl, ControlHeight), {}, m_Config.m_sBackend.IsEmpty() ? plStringView("Platform default (usual order)") : m_Config.m_sBackend.GetView());

  label(s_uiRowSpeakers, "Speakers");
  plAudioEngineUi::Dropdown(m_Writer, plRectFloat(fControlX, GetRowY(s_uiRowSpeakers), 150.0f, ControlHeight), {}, s_szSpeakers[plMath::Min<plUInt32>(m_Config.m_eSpeakers.GetValue(), 3)]);

  {
    // the follow checkbox
    const plRectFloat box(fControlX + 170.0f, GetRowY(s_uiRowSpeakers) + 6.0f, 14.0f, 14.0f);
    m_Writer.Rect(box, m_Config.m_bFollowDefaultDevice ? Accent() : Field(), 3.0f);
    m_Writer.RectOutline(box, m_Config.m_bFollowDefaultDevice ? Accent() : Border(), 1.0f, 3.0f);
    if (m_Config.m_bFollowDefaultDevice)
    {
      const plVec2 tick[] = {plVec2(box.x + 3.5f, box.y + 7.5f), plVec2(box.x + 6.0f, box.y + 10.0f), plVec2(box.x + 10.5f, box.y + 4.5f)};
      m_Writer.Polyline(plUiPoints(tick), Background(), 1.75f);
    }
    m_Writer.Text(plRectFloat(box.x + 22.0f, GetRowY(s_uiRowSpeakers), 220.0f, ControlHeight), "follow the default device", Foreground(), FontSize - 1);
  }

  label(s_uiRowRate, "Sample rate");
  plAudioEngineUi::Dropdown(m_Writer, plRectFloat(fControlX, GetRowY(s_uiRowRate), 150.0f, ControlHeight), {}, RateText(m_Config.m_uiSampleRate));

  label(s_uiRowPeriod, "Period");
  {
    const float fPeriod = m_DragSlider == Slider::Period ? m_fDragValue : static_cast<float>(m_Config.m_uiPeriodMs);
    const plRectFloat rect = GetSliderRect(Slider::Period);
    plAudioEngineUi::Slider(m_Writer, rect, fPeriod / s_fMaxPeriodMs, true, m_DragSlider == Slider::Period);

    plStringBuilder sValue;
    if (fPeriod <= 0.0f)
      sValue = "default";
    else
      sValue.SetFormat("{} ms", plArgF(fPeriod, 0));
    m_Writer.Text(plRectFloat(rect.x + rect.width + 8.0f, GetRowY(s_uiRowPeriod), 64.0f, ControlHeight), sValue, Muted(), FontSize - 2, plUiTextHAlign::Right, plUiTextVAlign::Center, true);
  }

  // decoding
  section(s_uiRowDecoding, "DECODING");

  label(s_uiRowOpus, "Opus");
  {
    plStringBuilder sSimd("kernels: ", m_sSimd);
    m_Writer.Text(plRectFloat(fControlX, GetRowY(s_uiRowOpus), fControl - 200.0f, ControlHeight), sSimd, Muted(), FontSize - 2, plUiTextHAlign::Left, plUiTextVAlign::Center, true);

    const float fBench = plAudioEngineUi::TextButtonWidth("Run decode benchmark", false);
    plAudioEngineUi::TextButton(m_Writer, plRectFloat(fControlX + fControl - fBench, GetRowY(s_uiRowOpus), fBench, ControlHeight), m_bBenchmarkRunning ? "Measuring..." : "Run decode benchmark", {}, !m_bBenchmarkRunning);
  }

  {
    plStringBuilder sSimdBar("Opus, ", m_sSimd);
    const char* szNames[] = {"Opus, plain C", sSimdBar.GetData(), "IMA ADPCM"};
    const float fValues[] = {m_Benchmark.m_fOpusPlainVoices, m_Benchmark.m_fOpusSimdVoices, m_Benchmark.m_fAdpcmVoices};
    const plColorGammaUB colors[] = {Muted(), Accent(), audio};

    const float fMax = plMath::Max(plMath::Max(fValues[0], fValues[1]), plMath::Max(fValues[2], 0.001f));
    for (plUInt32 i = 0; i < 3; ++i)
    {
      const float y = GetRowY(s_uiRowBars + i);
      m_Writer.Text(plRectFloat(s_fPad + 8.0f, y, s_fLabelWidth + 40.0f, ControlHeight), szNames[i], Foreground(), FontSize - 2);

      const plRectFloat bar(fControlX + 40.0f, y + 7.0f, fControl - 110.0f, ControlHeight - 14.0f);
      m_Writer.Rect(bar, Field(), 2.0f);
      if (m_bHasBenchmark && fValues[i] > 0.0f)
        m_Writer.Rect(plRectFloat(bar.x, bar.y, bar.width * fValues[i] / fMax, bar.height), colors[i], 2.0f);

      plStringBuilder sValue;
      if (m_bHasBenchmark && fValues[i] > 0.0f)
        sValue.SetFormat("{}", plArgF(fValues[i], 1));
      else
        sValue = "-";
      m_Writer.Text(plRectFloat(bar.x + bar.width + 8.0f, y, 60.0f, ControlHeight), sValue, Muted(), FontSize - 2, plUiTextHAlign::Right, plUiTextVAlign::Center, true);
    }

    m_Writer.Text(plRectFloat(fControlX + 40.0f, GetRowY(s_uiRowBars + 3) - 8.0f, fControl, 14.0f), "voices decoded per 1 % of one core, on this computer", Dim(), MinFontSize);
  }

  // suspend and resume
  section(s_uiRowSuspend, "SUSPEND AND RESUME");

  label(s_uiRowPolicy, "On suspend");
  plAudioEngineUi::Dropdown(m_Writer, plRectFloat(fControlX, GetRowY(s_uiRowPolicy), fControl, ControlHeight), {}, s_szPolicies[plMath::Min<plUInt32>(m_Config.m_eSuspendPolicy.GetValue(), 2)]);

  label(s_uiRowFade, "Fade");
  {
    const float fFade = m_DragSlider == Slider::Fade ? m_fDragValue : m_Config.m_fSuspendFadeMs;
    const plRectFloat rect = GetSliderRect(Slider::Fade);
    plAudioEngineUi::Slider(m_Writer, rect, fFade / s_fMaxFadeMs, true, m_DragSlider == Slider::Fade);

    plStringBuilder sValue;
    sValue.SetFormat("{} ms", plArgF(fFade, 0));
    m_Writer.Text(plRectFloat(rect.x + rect.width + 8.0f, GetRowY(s_uiRowFade), 64.0f, ControlHeight), sValue, Muted(), FontSize - 2, plUiTextHAlign::Right, plUiTextVAlign::Center, true);
  }

  plAudioEngineUi::TextButton(m_Writer, plRectFloat(fControlX, GetRowY(s_uiRowSimulate), plAudioEngineUi::TextButtonWidth("Simulate suspend", false), ControlHeight), "Simulate suspend", {}, !m_bSuspendRunning);

  // headphones
  section(s_uiRowHeadphones, "HEADPHONES");

  label(s_uiRowHeadphoneMode, "Mode");
  plAudioEngineUi::Dropdown(m_Writer, plRectFloat(fControlX, GetRowY(s_uiRowHeadphoneMode), fControl, ControlHeight), {}, s_szHeadphoneModes[plMath::Min<plUInt32>(m_Config.m_eHeadphoneMode.GetValue(), 2)]);

  label(s_uiRowHrtfQuality, "3D quality, head");
  plAudioEngineUi::Dropdown(m_Writer, plRectFloat(fControlX, GetRowY(s_uiRowHrtfQuality), 200.0f, ControlHeight), {}, s_szHrtfQualities[plMath::Min<plUInt32>(m_Config.m_eHrtfQuality.GetValue(), 1)]);
  plAudioEngineUi::Dropdown(m_Writer, plRectFloat(fControlX + s_fHeadModelX, GetRowY(s_uiRowHrtfQuality), s_fHeadModelWidth, ControlHeight), {}, s_szHeadModels[plMath::Min<plUInt32>(m_Config.m_eHrtfHeadModel.GetValue(), 1)]);

  const float fVoices = m_DragSlider == Slider::HrtfVoices ? m_fDragValue : static_cast<float>(m_Config.m_uiHrtfMaxVoices);
  label(s_uiRowHrtfVoices, "Full voices");
  {
    const plRectFloat rect = GetSliderRect(Slider::HrtfVoices);
    plAudioEngineUi::Slider(m_Writer, rect, fVoices / s_fMaxHrtfVoices, true, m_DragSlider == Slider::HrtfVoices);

    plStringBuilder sValue;
    sValue.SetFormat("{}", plArgF(fVoices, 0));
    m_Writer.Text(plRectFloat(rect.x + rect.width + 8.0f, GetRowY(s_uiRowHrtfVoices), 64.0f, ControlHeight), sValue, Muted(), FontSize - 2, plUiTextHAlign::Right, plUiTextVAlign::Center, true);
  }

  // the estimated cost of the Full voices against the 1.5 ms per 10 ms budget; amber from 60 %, red from 90 %
  label(s_uiRowHrtfCost, "Est. cost");
  {
    const bool bMobile = m_sPlatform.IsEqual_NoCase("Android");
    const float fPerVoice = (m_Config.m_eHrtfQuality == plAudioHrtfQuality::Low ? s_fHrtfMicrosecondsLow : s_fHrtfMicrosecondsHigh) * (bMobile ? s_fMobileFactor : 1.0f);
    const float fCost = fVoices * fPerVoice;
    const float fShare = fCost / s_fHrtfBudgetMicroseconds;
    const plColorGammaUB color = fShare >= 0.9f ? Axis(0) : (fShare >= 0.6f ? Warning() : Accent());

    const plRectFloat bar(fControlX, GetRowY(s_uiRowHrtfCost) + 8.0f, fControl - 160.0f, ControlHeight - 16.0f);
    m_Writer.Rect(bar, Field(), 2.0f);
    m_Writer.Rect(plRectFloat(bar.x, bar.y, bar.width * plMath::Clamp(fShare, 0.0f, 1.0f), bar.height), color, 2.0f);

    plStringBuilder sValue;
    sValue.SetFormat("{} us / 10 ms ({} %)", plArgF(fCost, 0), plArgF(fShare * 100.0f, 0));
    m_Writer.Text(plRectFloat(bar.x + bar.width + 8.0f, GetRowY(s_uiRowHrtfCost), 152.0f, ControlHeight), sValue, color, FontSize - 2, plUiTextHAlign::Left, plUiTextVAlign::Center, true);

    m_Writer.Text(plRectFloat(fControlX, GetRowY(s_uiRowHrtfCost + 1) - 4.0f, fControl, 14.0f),
      bMobile ? "desktop measurement x3 for a mobile CPU; budget 1.5 ms per 10 ms" : "measured on a desktop CPU; budget 1.5 ms per 10 ms; other voices use the low tier",
      Dim(), MinFontSize);
  }

  // spatialisation
  section(s_uiRowSpatial, "SPATIALISATION");

  label(s_uiRowSpatialMode, "Speakers");
  plAudioEngineUi::Dropdown(m_Writer, plRectFloat(fControlX, GetRowY(s_uiRowSpatialMode), fControl, ControlHeight), {}, s_szSpatialModes[plMath::Min<plUInt32>(m_Config.m_eSpatialMode.GetValue(), 2)]);

  const plUInt32 uiOrder = plMath::Clamp<plUInt32>(m_Config.m_uiAmbisonicOrder, 1, 3);
  label(s_uiRowAmbiOrder, "Order, low tier");
  plAudioEngineUi::Dropdown(m_Writer, plRectFloat(fControlX, GetRowY(s_uiRowAmbiOrder), 200.0f, ControlHeight), {}, s_szAmbiOrders[uiOrder - 1]);
  plAudioEngineUi::Dropdown(m_Writer, plRectFloat(fControlX + s_fHeadModelX, GetRowY(s_uiRowAmbiOrder), s_fHeadModelWidth, ControlHeight), {}, s_szLowTiers[plMath::Min<plUInt32>(m_Config.m_eHrtfLowTier.GetValue(), 1)]);

  // The estimated cost of the sound fields in use: every pooled field decoded, plus the encode of the voices. Measured
  // at 48 kHz; the work per second grows with the rate, and the binaural filters grow with it too (512 taps up to
  // 48 kHz, 1024 up to 96 kHz, 2048 above), so their convolution is counted per tap. On
  // speakers Panning uses no fields; Auto is counted as Ambisonics (it is on 4 or more speakers).
  label(s_uiRowAmbiCost, "Est. cost");
  {
    const bool bMobile = m_sPlatform.IsEqual_NoCase("Android");
    const float fChannelShare = static_cast<float>((uiOrder + 1) * (uiOrder + 1)) / 16.0f;
    const float fFields = static_cast<float>(plMath::Max<plUInt32>(m_Config.m_uiSoundFieldPoolSize, 1));
    const plUInt32 uiRate = m_Config.m_uiSampleRate != 0 ? m_Config.m_uiSampleRate : 48000;
    const float fRate = static_cast<float>(uiRate) / 48000.0f;
    const float fBinauralFilters = uiRate > 96000 ? 4.0f : (uiRate > 48000 ? 2.0f : 1.0f);
    const float fCpu = bMobile ? s_fMobileFactor : 1.0f;
    const bool bSpeakerFields = m_Config.m_eSpatialMode != plAudioSpatialMode::Panning;
    const bool bBinaural = m_Config.m_eHrtfLowTier == plAudioHrtfLowTier::Ambi && uiOrder >= 2;
    const float fSpeakers = bSpeakerFields ? (fFields * s_fFieldSpeakerMicroseconds + s_fAmbiAssumedVoices * s_fAmbiVoiceMicroseconds) * fChannelShare * fRate * fCpu : 0.0f;
    const float fHeadphones = bBinaural ? (fFields * s_fFieldBinauralMicroseconds * fBinauralFilters + s_fAmbiAssumedVoices * s_fAmbiBinauralVoiceMicroseconds) * fChannelShare * fRate * fCpu : 0.0f;
    const float fCost = plMath::Max(fSpeakers, fHeadphones);
    const float fShare = fCost / s_fHrtfBudgetMicroseconds;
    const plColorGammaUB color = fShare >= 0.9f ? Axis(0) : (fShare >= 0.6f ? Warning() : Accent());

    const plRectFloat bar(fControlX, GetRowY(s_uiRowAmbiCost) + 8.0f, fControl - 160.0f, ControlHeight - 16.0f);
    m_Writer.Rect(bar, Field(), 2.0f);
    m_Writer.Rect(plRectFloat(bar.x, bar.y, bar.width * plMath::Clamp(fShare, 0.0f, 1.0f), bar.height), color, 2.0f);

    plStringBuilder sValue;
    sValue.SetFormat("{} us / 10 ms ({} %)", plArgF(fCost, 0), plArgF(fShare * 100.0f, 0));
    m_Writer.Text(plRectFloat(bar.x + bar.width + 8.0f, GetRowY(s_uiRowAmbiCost), 152.0f, ControlHeight), sValue, color, FontSize - 2, plUiTextHAlign::Left, plUiTextVAlign::Center, true);

    plStringBuilder sNote;
    sNote.SetFormat("{} sound fields and {} voices at {} kHz{}{}{}", plArgF(fFields, 0), plArgF(s_fAmbiAssumedVoices, 0), uiRate / 1000, bSpeakerFields ? "" : ", none on speakers (Panning)", bBinaural ? ", binaural on headphones" : "", bMobile ? "; x3 for a mobile CPU" : "");
    m_Writer.Text(plRectFloat(fControlX, GetRowY(s_uiRowAmbiCost + 1) - 4.0f, fControl, 14.0f), sNote, Dim(), MinFontSize);
  }
}

void plEditorUiAudioPlatformsView::DrawSide()
{
  using namespace plEditorUi;

  const plVec2 size = GetSurface()->GetLogicalSize();
  const float fSideX = GetSideX();
  const float fWidth = size.x - fSideX;

  m_Writer.Rect(plRectFloat(fSideX, s_fTabRow, fWidth, plMath::Max(size.y - s_fTabRow, 1.0f)), plAudioEngineUi::Mix(Surface(), Background(), 0.5f));
  m_Writer.Rect(plRectFloat(fSideX, s_fTabRow, 1.0f, plMath::Max(size.y - s_fTabRow, 1.0f)), Line());

  float y = s_fTabRow + 16.0f;
  m_Writer.Text(plRectFloat(fSideX + s_fPad, y, fWidth, 16.0f), "ENGINE PROCESS OUTPUT", Muted(), MinFontSize, plUiTextHAlign::Left, plUiTextVAlign::Center, true);
  y += 22.0f;

  // the device description, one part per line; the headphone part ("Headphones (Auto: headset form factor), HRTF") is
  // long, so its reason in brackets and what follows a comma get lines of their own
  plHybridArray<plStringView, 8> sections;
  plStringView(m_sDevice).Split(false, sections, " \xC2\xB7 ");

  plHybridArray<plString, 12> parts;
  for (plStringView sSection : sections)
  {
    const char* szBracket = sSection.FindSubString(" (");
    if (szBracket == nullptr || !sSection.StartsWith("Headphones") && !sSection.StartsWith("Speakers"))
    {
      parts.PushBack(sSection);
      continue;
    }

    parts.PushBack(plStringView(sSection.GetStartPointer(), szBracket));
    plHybridArray<plStringView, 4> rest;
    plStringView(szBracket + 1, sSection.GetEndPointer()).Split(false, rest, ", ");
    for (plStringView sRest : rest)
      parts.PushBack(sRest);
  }

  if (parts.IsEmpty())
    parts.PushBack("no engine process");

  for (plStringView sPart : parts)
  {
    m_Writer.Text(plRectFloat(fSideX + s_fPad, y, fWidth - 2.0f * s_fPad, 16.0f), sPart, Foreground(), FontSize - 2, plUiTextHAlign::Left, plUiTextVAlign::Center, true);
    y += 17.0f;
  }

  y += 8.0f;
  if (!m_sState.IsEmpty())
  {
    const bool bRunning = m_sState.StartsWith("running");
    const plColorGammaUB color = bRunning ? Axis(1) : Warning();
    plAudioEngineUi::Chip(m_Writer, plRectFloat(fSideX + s_fPad, y, plAudioEngineUi::ChipWidth(m_sState), 18.0f), m_sState, color, true);
    y += 28.0f;
  }

  m_Writer.Text(plRectFloat(fSideX + s_fPad, y, fWidth, 16.0f), "OUTPUT LOG", Muted(), MinFontSize, plUiTextHAlign::Left, plUiTextVAlign::Center, true);
  y += 20.0f;

  for (plUInt32 i = m_Log.GetCount(); i > 0 && y + 18.0f < size.y; --i)
  {
    const LogLine& line = m_Log[i - 1];
    const plColorGammaUB color = line.m_Kind == LogKind::Ok ? Axis(1) : (line.m_Kind == LogKind::Warning ? Warning() : Foreground());
    m_Writer.Text(plRectFloat(fSideX + s_fPad, y, fWidth - 2.0f * s_fPad, 18.0f), line.m_sText, color, FontSize - 2);
    y += 18.0f;
  }
}

void plEditorUiAudioPlatformsView::Changed()
{
  m_bDrawDirty = true;
  RequestRedraw();

  if (m_OnConfigChanged.IsValid())
    m_OnConfigChanged(m_Config);
}

void plEditorUiAudioPlatformsView::ShowMenu(plStringView sAction)
{
  const float fControlX = s_fPad + s_fLabelWidth;
  plEditorUiMenu menu;
  plUInt32 uiRow = 0;

  if (sAction == "Pf.Backend")
  {
    uiRow = s_uiRowBackend;
    menu.AddAction("Platform default (usual order)", 0);
    for (plUInt32 i = 0; i < m_Backends.GetCount(); ++i)
      menu.AddAction(m_Backends[i], i + 1);
  }
  else if (sAction == "Pf.Speakers")
  {
    uiRow = s_uiRowSpeakers;
    for (plUInt32 i = 0; i < PL_ARRAY_SIZE(s_szSpeakers); ++i)
      menu.AddAction(s_szSpeakers[i], i);
  }
  else if (sAction == "Pf.Rate")
  {
    uiRow = s_uiRowRate;
    for (plUInt32 i = 0; i < PL_ARRAY_SIZE(s_uiRates); ++i)
      menu.AddAction(RateText(s_uiRates[i]), i);
  }
  else if (sAction == "Pf.Policy")
  {
    uiRow = s_uiRowPolicy;
    for (plUInt32 i = 0; i < PL_ARRAY_SIZE(s_szPolicies); ++i)
      menu.AddAction(s_szPolicies[i], i);
  }
  else if (sAction == "Pf.Headphones")
  {
    uiRow = s_uiRowHeadphoneMode;
    for (plUInt32 i = 0; i < PL_ARRAY_SIZE(s_szHeadphoneModes); ++i)
      menu.AddAction(s_szHeadphoneModes[i], i);
  }
  else if (sAction == "Pf.HrtfQuality")
  {
    uiRow = s_uiRowHrtfQuality;
    for (plUInt32 i = 0; i < PL_ARRAY_SIZE(s_szHrtfQualities); ++i)
      menu.AddAction(s_szHrtfQualities[i], i);
  }
  else if (sAction == "Pf.HeadModel")
  {
    uiRow = s_uiRowHrtfQuality;
    for (plUInt32 i = 0; i < PL_ARRAY_SIZE(s_szHeadModels); ++i)
      menu.AddAction(s_szHeadModels[i], i);
  }
  else if (sAction == "Pf.SpatialMode")
  {
    uiRow = s_uiRowSpatialMode;
    for (plUInt32 i = 0; i < PL_ARRAY_SIZE(s_szSpatialModes); ++i)
      menu.AddAction(s_szSpatialModes[i], i);
  }
  else if (sAction == "Pf.AmbiOrder")
  {
    uiRow = s_uiRowAmbiOrder;
    for (plUInt32 i = 0; i < PL_ARRAY_SIZE(s_szAmbiOrders); ++i)
      menu.AddAction(s_szAmbiOrders[i], i);
  }
  else if (sAction == "Pf.LowTier")
  {
    uiRow = s_uiRowAmbiOrder;
    for (plUInt32 i = 0; i < PL_ARRAY_SIZE(s_szLowTiers); ++i)
      menu.AddAction(s_szLowTiers[i], i);
  }
  else
  {
    return;
  }

  const float fMenuX = (sAction == "Pf.HeadModel" || sAction == "Pf.LowTier") ? fControlX + s_fHeadModelX : fControlX;
  const plString sChosen = sAction;
  plEditorUiMenuView::Show(*GetSurface(), plVec2(fMenuX, GetRowY(uiRow) + plEditorUi::ControlHeight), menu, [this, sChosen](plUInt32 uiId)
    {
      if (sChosen == "Pf.Backend")
        m_Config.m_sBackend = (uiId == 0 || uiId > m_Backends.GetCount()) ? plString() : m_Backends[uiId - 1];
      else if (sChosen == "Pf.Speakers")
        m_Config.m_eSpeakers = static_cast<plAudioSpeakerLayout::Enum>(uiId);
      else if (sChosen == "Pf.Rate")
        m_Config.m_uiSampleRate = s_uiRates[plMath::Min<plUInt32>(uiId, PL_ARRAY_SIZE(s_uiRates) - 1)];
      else if (sChosen == "Pf.Policy")
        m_Config.m_eSuspendPolicy = static_cast<plAudioSuspendPolicy::Enum>(uiId);
      else if (sChosen == "Pf.Headphones")
        m_Config.m_eHeadphoneMode = static_cast<plAudioHeadphoneMode::Enum>(plMath::Min<plUInt32>(uiId, plAudioHeadphoneMode::Speakers));
      else if (sChosen == "Pf.HrtfQuality")
        m_Config.m_eHrtfQuality = static_cast<plAudioHrtfQuality::Enum>(plMath::Min<plUInt32>(uiId, plAudioHrtfQuality::High));
      else if (sChosen == "Pf.HeadModel")
        m_Config.m_eHrtfHeadModel = static_cast<plAudioHrtfHeadModel::Enum>(plMath::Min<plUInt32>(uiId, plAudioHrtfHeadModel::Parametric));
      else if (sChosen == "Pf.SpatialMode")
        m_Config.m_eSpatialMode = static_cast<plAudioSpatialMode::Enum>(plMath::Min<plUInt32>(uiId, plAudioSpatialMode::Auto));
      else if (sChosen == "Pf.AmbiOrder")
        m_Config.m_uiAmbisonicOrder = plMath::Min<plUInt32>(uiId, 2) + 1;
      else if (sChosen == "Pf.LowTier")
        m_Config.m_eHrtfLowTier = static_cast<plAudioHrtfLowTier::Enum>(plMath::Min<plUInt32>(uiId, plAudioHrtfLowTier::Lite));

      Changed();
    });
}

void plEditorUiAudioPlatformsView::OnUiEvent(const plMsgUiEvent& event)
{
  const plStringView sId = event.m_sIdentifier.GetView();

  if (sId.StartsWith("Pf.Tab."))
  {
    plUInt32 uiTab = 0;
    if (plConversionUtils::StringToUInt(sId.GetSubString(7, 8), uiTab).Succeeded() && m_OnProfileChosen.IsValid())
      m_OnProfileChosen(uiTab);
  }
  else if (sId == "Pf.Follow")
  {
    m_Config.m_bFollowDefaultDevice = !m_Config.m_bFollowDefaultDevice;
    Changed();
  }
  else if (sId == "Pf.Bench")
  {
    if (!m_bBenchmarkRunning && m_OnRunBenchmark.IsValid())
      m_OnRunBenchmark();
  }
  else if (sId == "Pf.Suspend")
  {
    if (!m_bSuspendRunning && m_OnSimulateSuspend.IsValid())
      m_OnSimulateSuspend();
  }
  else
  {
    ShowMenu(sId);
  }
}

void plEditorUiAudioPlatformsView::OnPointer(const plEditorUiPointerEvent& e)
{
  using Type = plEditorUiPointerEvent::Type;

  auto valueAt = [&](Slider slider, float x)
  {
    const float fFraction = plAudioEngineUi::SliderFractionAt(GetSliderRect(slider), x);
    if (slider == Slider::HrtfVoices)
      return plMath::Round(fFraction * s_fMaxHrtfVoices);
    return slider == Slider::Period ? plMath::Round(fFraction * s_fMaxPeriodMs) : plMath::Round(fFraction * s_fMaxFadeMs / 10.0f) * 10.0f;
  };

  switch (e.m_Type)
  {
    case Type::Press:
    {
      if (e.m_Button != plEditorUiPointerEvent::Button::Left || !e.m_sElement.IsEmpty())
        return;

      for (Slider slider : {Slider::Period, Slider::Fade, Slider::HrtfVoices})
      {
        const plRectFloat rect = GetSliderRect(slider);
        if (plRectFloat(rect.x - 4.0f, rect.y - 4.0f, rect.width + 8.0f, rect.height + 8.0f).Contains(e.m_vPosition))
        {
          m_DragSlider = slider;
          m_fDragValue = valueAt(slider, e.m_vPosition.x);
          m_bDrawDirty = true;
          RequestRedraw();
          return;
        }
      }
      return;
    }

    case Type::Move:
    case Type::DragStart:
    case Type::DragMove:
    {
      if (m_DragSlider == Slider::None)
        return;

      m_fDragValue = valueAt(m_DragSlider, e.m_vPosition.x);
      m_bDrawDirty = true;
      RequestRedraw();
      return;
    }

    case Type::Release:
    case Type::Drop:
    {
      if (m_DragSlider == Slider::None)
        return;

      // one change per drag, on release
      if (m_DragSlider == Slider::Period)
        m_Config.m_uiPeriodMs = static_cast<plUInt32>(m_fDragValue);
      else if (m_DragSlider == Slider::HrtfVoices)
        m_Config.m_uiHrtfMaxVoices = static_cast<plUInt32>(m_fDragValue);
      else
        m_Config.m_fSuspendFadeMs = m_fDragValue;

      m_DragSlider = Slider::None;
      Changed();
      return;
    }

    case Type::DragCancel:
      m_DragSlider = Slider::None;
      m_bDrawDirty = true;
      return;

    default:
      return;
  }
}
