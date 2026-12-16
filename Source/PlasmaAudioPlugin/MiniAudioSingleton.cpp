#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <Core/GameApplication/GameApplicationBase.h>
#include <Foundation/Configuration/CVar.h>
#include <Foundation/IO/ChunkStream.h>
#include <Foundation/IO/FileSystem/FileReader.h>
#include <Foundation/IO/FileSystem/FileSystem.h>
#include <PlasmaAudioPlugin/MiniAudioSingleton.h>
#include <PlasmaAudioPlugin/Platform/AudioBackends.h>
#include <PlasmaAudioPlugin/Platform/AudioHeadphoneDetect.h>
#include <PlasmaAudioPlugin/Platform/AudioPlatformConfig.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfResource.h>
#include <PlasmaAudioPlugin/Spatial/AudioParametricHead.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSpatializer.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicBed.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicBinauralDesign.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonicSpatializer.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioSoundField.h>

#if PL_ENABLED(PL_PLATFORM_WINDOWS)
#  include <Foundation/Basics/Platform/Win/IncludeWindows.h>
#  include <objbase.h>
#  pragma comment(lib, "ole32.lib")
#endif

plCVarFloat cvar_MiniAudioMasterVolume("PlasmaAudio.Volume", 1.0f, plCVarFlags::Save, "Overall volume for all PlasmaAudio output");
plCVarBool cvar_MiniAudioMute("PlasmaAudio.Mute", false, plCVarFlags::Default, "Whether PlasmaAudio output is muted");
plCVarBool cvar_MiniAudioPause("PlasmaAudio.Pause", false, plCVarFlags::Default, "Whether PlasmaAudio output is paused");
plCVarString cvar_PlasmaAudioOutputDevice("PlasmaAudio.OutputDevice", "", plCVarFlags::Save, "Playback device name; empty = system default");

// output settings: set from the platform profile's plPlasmaAudioPlatformConfig at startup, changeable while running
plCVarString cvar_PlasmaAudioBackend("PlasmaAudio.Backend", "", plCVarFlags::Default, "Output backend by name (see plAudioBackendRegistry); empty = the platform's usual order");
plCVarInt cvar_PlasmaAudioSpeakers("PlasmaAudio.Speakers", 0, plCVarFlags::Default, "Speaker layout: 0 = device, 1 = stereo, 2 = 5.1, 3 = 7.1");
plCVarInt cvar_PlasmaAudioSampleRate("PlasmaAudio.SampleRate", 0, plCVarFlags::Default, "Output sample rate in Hz; 0 = the device's");
plCVarInt cvar_PlasmaAudioPeriodMs("PlasmaAudio.PeriodMs", 0, plCVarFlags::Default, "Output update period in milliseconds; 0 = the backend's default");
plCVarBool cvar_PlasmaAudioFollowDefaultDevice("PlasmaAudio.FollowDefaultDevice", true, plCVarFlags::Default, "Whether the output moves to the new default device when the system default changes");

// suspend: the platform layer (or the editor's Audio Platforms page) sets PlasmaAudio.Suspend while the app is suspended
plCVarBool cvar_PlasmaAudioSuspend("PlasmaAudio.Suspend", false, plCVarFlags::Default, "Whether the application is suspended; the output follows PlasmaAudio.SuspendPolicy");
plCVarInt cvar_PlasmaAudioSuspendPolicy("PlasmaAudio.SuspendPolicy", 0, plCVarFlags::Default, "While suspended: 0 = pause and resume where it was, 1 = keep playing, 2 = stop everything");
plCVarFloat cvar_PlasmaAudioSuspendFadeMs("PlasmaAudio.SuspendFadeMs", 80.0f, plCVarFlags::Default, "Fade out before a suspend and in after the resume, in milliseconds");

// headphone mode: -1 and an empty set follow the platform profile until the player picks something
plCVarInt cvar_PlasmaAudioHeadphoneMode("PlasmaAudio.HeadphoneMode", -1, plCVarFlags::Save, "Headphone mode: -1 = the platform profile's, 0 = Auto (ask the OS), 1 = Headphones (HRTF), 2 = Speakers");
plCVarInt cvar_PlasmaAudioProfileHeadphoneMode("PlasmaAudio.ProfileHeadphoneMode", 0, plCVarFlags::Default, "The platform profile's headphone mode (0 = Auto, 1 = Headphones, 2 = Speakers), used while PlasmaAudio.HeadphoneMode is -1; set from the profile at startup and by the editor's Audio Platforms page");
plCVarString cvar_PlasmaAudioHrtfSet("PlasmaAudio.HrtfSet", "", plCVarFlags::Save, "HRTF set for headphone mode: an HRTF Set asset's GUID or a .plAudioHrtf file; empty = the platform profile's, else the built-in set");
plCVarInt cvar_PlasmaAudioHrtfQuality("PlasmaAudio.HrtfQuality", 1, plCVarFlags::Default, "HRTF quality: 0 = Low (128 taps), 1 = High (256 taps)");
plCVarInt cvar_PlasmaAudioHrtfMaxVoices("PlasmaAudio.HrtfMaxVoices", 32, plCVarFlags::Default, "Voices rendered with the full HRTF; the less audible ones use the Lite tier");
plCVarBool cvar_PlasmaAudioHeadphoneLimiter("PlasmaAudio.HeadphoneLimiter", true, plCVarFlags::Default, "In headphone mode a safety limiter keeps the output under -1 dBFS");
plCVarInt cvar_PlasmaAudioHrtfHeadModel("PlasmaAudio.HrtfHeadModel", 0, plCVarFlags::Default, "0 = a measured HRTF set (PlasmaAudio.HrtfSet, else the built-in one), 1 = the parametric spherical head");
plCVarFloat cvar_PlasmaAudioHrtfHeadRadius("PlasmaAudio.HrtfHeadRadius", 8.75f, plCVarFlags::Default, "Radius of the parametric head in cm (6 to 11)");
plCVarInt cvar_PlasmaAudioSpatialMode("PlasmaAudio.SpatialMode", -1, plCVarFlags::Save, "Speaker spatial mode: -1 = the platform profile's, 0 = Panning, 1 = Ambisonics, 2 = Auto (Ambisonics with 4 or more speakers)");
plCVarInt cvar_PlasmaAudioProfileSpatialMode("PlasmaAudio.ProfileSpatialMode", 0, plCVarFlags::Default, "The platform profile's speaker spatial mode (0 = Panning, 1 = Ambisonics, 2 = Auto), used while PlasmaAudio.SpatialMode is -1");
plCVarInt cvar_PlasmaAudioAmbisonicOrder("PlasmaAudio.AmbisonicOrder", 3, plCVarFlags::Default, "Ambisonic order of the sound fields, 1 to 3 ((order + 1)^2 channels)");
plCVarInt cvar_PlasmaAudioHrtfLowTier("PlasmaAudio.HrtfLowTier", 0, plCVarFlags::Default, "Headphones, below the Full voice cap: 0 = Ambi (binaural sound fields), 1 = Lite");
plCVarInt cvar_PlasmaAudioSoundFieldPool("PlasmaAudio.SoundFieldPool", 4, plCVarFlags::Default, "Sound fields prepared up front, one per bus with ambisonic voices (grows on demand)");
plCVarInt cvar_PlasmaAudioHrtfForceTier("PlasmaAudio.HrtfForceTier", -1, plCVarFlags::Default, "-1 = rank voices by audibility, 0 = every voice Full, 1 = Lite, 2 = Pan");

PL_IMPLEMENT_SINGLETON(plMiniAudioSingleton);

static plMiniAudioSingleton g_MiniAudioSingleton;

/// seconds between attempts to get a real device back while running without one
static constexpr double s_fDeviceRetryIntervalSeconds = 3.0;

/// gain ramp of every sound and bus, about 5 ms at 48 kHz
static constexpr ma_uint32 s_uiVolumeSmoothFrames = 256;

/// weight of the newest mix in the smoothed DSP load
static constexpr float s_fDspLoadSmoothing = 0.2f;

namespace
{
  // miniaudio's heap goes through the "PlasmaAudio/miniaudio" allocator. miniaudio reallocates without passing the old
  // size, so every block starts with a header that stores it.
  constexpr size_t s_uiMaHeaderBytes = 16;

  void* MaMalloc(size_t uiBytes, void* pUserData)
  {
    plAllocator* pAllocator = static_cast<plAllocator*>(pUserData);
    plUInt8* pBlock = static_cast<plUInt8*>(pAllocator->Allocate(uiBytes + s_uiMaHeaderBytes, s_uiMaHeaderBytes));
    if (pBlock == nullptr)
      return nullptr;

    *reinterpret_cast<size_t*>(pBlock) = uiBytes;
    return pBlock + s_uiMaHeaderBytes;
  }

  void MaFree(void* p, void* pUserData)
  {
    if (p == nullptr)
      return;

    static_cast<plAllocator*>(pUserData)->Deallocate(static_cast<plUInt8*>(p) - s_uiMaHeaderBytes);
  }

  void* MaRealloc(void* p, size_t uiBytes, void* pUserData)
  {
    if (p == nullptr)
      return MaMalloc(uiBytes, pUserData);

    const size_t uiOldBytes = *reinterpret_cast<const size_t*>(static_cast<const plUInt8*>(p) - s_uiMaHeaderBytes);

    void* pNew = MaMalloc(uiBytes, pUserData);
    if (pNew == nullptr)
      return nullptr;

    plMemoryUtils::Copy(static_cast<plUInt8*>(pNew), static_cast<const plUInt8*>(p), plMath::Min(uiOldBytes, uiBytes));
    MaFree(p, pUserData);
    return pNew;
  }

#if PL_ENABLED(PL_PLATFORM_WINDOWS)
  /// Joins the COM apartment the calling thread already has, else initializes COM with dwCoInit.
  HRESULT JoinComApartment(LPVOID pvReserved, DWORD dwCoInit)
  {
    const HRESULT hr = CoInitializeEx(pvReserved, dwCoInit);
    if (hr != RPC_E_CHANGED_MODE)
      return hr;

    // the thread is in the other apartment type: a reference to that one (S_FALSE) balances a later CoUninitialize
    return CoInitializeEx(pvReserved, (dwCoInit & COINIT_APARTMENTTHREADED) != 0 ? COINIT_MULTITHREADED : COINIT_APARTMENTTHREADED);
  }

  /// Replaces CoInitializeEx in the miniaudio context. miniaudio's WASAPI backend wraps the creation of its device
  /// enumerator in CoInitializeEx(COINIT_MULTITHREADED) and an unconditional CoUninitialize. On a thread in a
  /// single-threaded apartment the initialization fails, adds no reference, and the uninitialization then drops one of
  /// the thread's own references until COM is gone from the thread. Joining the existing apartment keeps the pair
  /// balanced.
  HRESULT WINAPI MaCoInitializeEx(LPVOID pvReserved, DWORD dwCoInit)
  {
    return JoinComApartment(pvReserved, dwCoInit);
  }
#endif

  /// Makes sure COM is initialized on the calling thread before it touches the miniaudio context or engine.
  ///
  /// miniaudio's WASAPI backend creates its device enumerator inside its own CoInitializeEx / CoUninitialize pair, which
  /// leaves the enumerator unusable (and starting a device crashes) on a thread without COM of its own. The first call
  /// on a thread joins the multithreaded apartment, or the single-threaded apartment the thread already is in (e.g. the
  /// Qt main thread). That reference is kept for the thread's lifetime and never released.
  ///
  /// A thread counts as done once COM is initialized (S_OK, S_FALSE) or already runs in an apartment that could not be
  /// joined (RPC_E_CHANGED_MODE); no reference is held then either. Any other failure is retried by the next call, and
  /// warned about once per thread.
  void EnsureComOnThread()
  {
#if PL_ENABLED(PL_PLATFORM_WINDOWS)
    thread_local bool s_bComInitialized = false;
    thread_local bool s_bComFailureLogged = false;
    if (s_bComInitialized)
      return;

    const HRESULT hr = JoinComApartment(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE)
    {
      s_bComInitialized = true;
      return;
    }

    if (!s_bComFailureLogged)
    {
      s_bComFailureLogged = true;
      plLog::Warning("PlasmaAudio: COM could not be initialized on this thread (0x{0}).", plArgU(static_cast<plUInt32>(hr), 8, true, 16));
    }
#endif
  }
} // namespace

plMiniAudioSingleton::Data::Data()
  : m_Allocator("PlasmaAudio/miniaudio", plFoundation::GetDefaultAllocator(), plAllocatorTrackingMode::AllocationStats)
{
  m_AllocationCallbacks.pUserData = &m_Allocator;
  m_AllocationCallbacks.onMalloc = &MaMalloc;
  m_AllocationCallbacks.onRealloc = &MaRealloc;
  m_AllocationCallbacks.onFree = &MaFree;
}

plMiniAudioSingleton::plMiniAudioSingleton()
  : m_SingletonRegistrar(this)
{
  m_bInitialized = false;
}

plMiniAudioSingleton::~plMiniAudioSingleton() = default;

void plMiniAudioSingleton::Startup()
{
  if (m_bInitialized)
    return;

  m_pData = PL_DEFAULT_NEW(Data);

  PL_LOCK(m_pData->m_Mutex);

  ApplyPlatformConfig();

  if (InitContext().Failed())
    return;

  {
    PL_LOCK(m_pData->m_OutputDeviceMutex);
    m_pData->m_sRequestedOutputDevice = cvar_PlasmaAudioOutputDevice.GetValue();
  }
  cvar_PlasmaAudioOutputDevice.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnOutputDeviceCVarChanged, this));
  cvar_PlasmaAudioBackend.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnOutputSettingsCVarChanged, this));
  cvar_PlasmaAudioSpeakers.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnOutputSettingsCVarChanged, this));
  cvar_PlasmaAudioSampleRate.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnOutputSettingsCVarChanged, this));
  cvar_PlasmaAudioPeriodMs.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnOutputSettingsCVarChanged, this));
  cvar_PlasmaAudioFollowDefaultDevice.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnOutputSettingsCVarChanged, this));
  cvar_PlasmaAudioHeadphoneMode.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
  cvar_PlasmaAudioProfileHeadphoneMode.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
  cvar_PlasmaAudioHrtfSet.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
  cvar_PlasmaAudioHrtfQuality.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
  cvar_PlasmaAudioHrtfHeadModel.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
  cvar_PlasmaAudioHrtfHeadRadius.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
  cvar_PlasmaAudioSpatialMode.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
  cvar_PlasmaAudioProfileSpatialMode.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
  cvar_PlasmaAudioAmbisonicOrder.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
  cvar_PlasmaAudioHrtfLowTier.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
  cvar_PlasmaAudioSoundFieldPool.m_CVarEvents.AddEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
  m_bCVarHandlersRegistered = true;
  CaptureRequestedSettings(); // the profile set the cvars above, before the handlers watched them

  m_pHrtf = PL_DEFAULT_NEW(plAudioHrtfSpatializer);
  m_pSoundFields = PL_DEFAULT_NEW(plAudioSoundFieldManager);
  m_pAmbisonics = PL_DEFAULT_NEW(plAudioAmbisonicSpatializer);

  if (InitEngine().Failed())
    return;

  m_bInitialized = true;
  UpdateSound(plTime::MakeZero());
}

void plMiniAudioSingleton::Shutdown()
{
  if (m_pData == nullptr)
    return;

  {
    PL_LOCK(m_pData->m_Mutex);

    if (m_bInitialized)
    {
      m_bInitialized = false;
      UninitEngine();
    }

    m_bReinitFailed = false;
    m_bDeviceRecovery = false;
    m_uiRecoveryFrame = 0;
    m_uiRecoverySampleRate = 0;
    m_pData->m_SoundGroups.Clear();

    if (m_bCVarHandlersRegistered)
    {
      m_bCVarHandlersRegistered = false;
      cvar_PlasmaAudioOutputDevice.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnOutputDeviceCVarChanged, this));
      cvar_PlasmaAudioBackend.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnOutputSettingsCVarChanged, this));
      cvar_PlasmaAudioSpeakers.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnOutputSettingsCVarChanged, this));
      cvar_PlasmaAudioSampleRate.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnOutputSettingsCVarChanged, this));
      cvar_PlasmaAudioPeriodMs.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnOutputSettingsCVarChanged, this));
      cvar_PlasmaAudioFollowDefaultDevice.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnOutputSettingsCVarChanged, this));
      cvar_PlasmaAudioHeadphoneMode.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
      cvar_PlasmaAudioProfileHeadphoneMode.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
      cvar_PlasmaAudioHrtfSet.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
      cvar_PlasmaAudioHrtfQuality.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
      cvar_PlasmaAudioHrtfHeadModel.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
      cvar_PlasmaAudioHrtfHeadRadius.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
      cvar_PlasmaAudioSpatialMode.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
      cvar_PlasmaAudioProfileSpatialMode.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
      cvar_PlasmaAudioAmbisonicOrder.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
      cvar_PlasmaAudioHrtfLowTier.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
      cvar_PlasmaAudioSoundFieldPool.m_CVarEvents.RemoveEventHandler(plMakeDelegate(&plMiniAudioSingleton::OnHeadphoneCVarChanged, this));
    }

    // the engine and its voices are gone, so no node of the spatializers is left
    if (plAudioSpatializer::GetActive() == m_pHrtf.Borrow() || plAudioSpatializer::GetActive() == m_pAmbisonics.Borrow())
      plAudioSpatializer::SetActive(nullptr);
    m_pHrtf.Clear();
    m_pAmbisonics.Clear();
    m_pSoundFields.Clear();
    m_bAmbisonicsActive.store(false, std::memory_order_release);
    m_pHrtfSet.Clear();
    m_pPreparedHrtfSet = nullptr;
    m_sLoadedHrtfSet.Clear();
    m_bHrtfActive = false;
    m_bHrtfSetMissing = false;
    m_bParametricFallback = false;
    PublishHeadphoneState();

    if (m_bContextInitialized)
    {
      ma_context_uninit(&m_pData->m_Context);
      m_bContextInitialized = false;
    }
  }

  // finally delete all data
  m_pData.Clear();
}

void plMiniAudioSingleton::DeviceNotificationCallback(const ma_device_notification* pNotification)
{
  // runs on the device thread: only flags are set here, the audio thread acts on them
  plMiniAudioSingleton* pThis = GetSingleton();
  if (pThis == nullptr || pNotification == nullptr)
    return;

  switch (pNotification->type)
  {
    case ma_device_notification_type_rerouted:
      pThis->m_bDeviceRerouted = true;
      break;

    case ma_device_notification_type_stopped:
      if (!pThis->m_bDeviceStopExpected)
        pThis->m_bDeviceLost = true;
      break;

    default:
      break;
  }
}

void plMiniAudioSingleton::TimedDataCallback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 uiFrameCount)
{
  // runs on the device thread; the device only runs between InitEngine and UninitEngine, while the singleton exists
  plMiniAudioSingleton* pThis = GetSingleton();

  // whether a self-decoding bed renders into this buffer: cleared here, set by any bed that renders during the mix
  plAudioAmbisonicBed::TakeDecodedSinceLastCall();

  const plTime tStart = plTime::Now();
  pThis->m_OriginalDataCallback(pDevice, pOutput, pInput, uiFrameCount);
  const plTime tEnd = plTime::Now();

  if (pDevice->sampleRate > 0)
  {
    pThis->RecordMixTime(tEnd - tStart, static_cast<double>(uiFrameCount) / pDevice->sampleRate);
  }

  // the engine mixes in f32; the peak falls off like the bus meters'
  if (pDevice->playback.format == ma_format_f32)
  {
    // the output gain (master volume, mute, suspend and switch fades), ramped over the buffer from where the last ended
    const float fGainTarget = pThis->m_fDeviceGainTarget.load(std::memory_order_relaxed);
    plMiniAudioDsp::ApplyGainRamp(static_cast<float*>(pOutput), uiFrameCount, pDevice->playback.channels, pThis->m_fDeviceGain, fGainTarget);
    pThis->m_fDeviceGain = fGainTarget;
    pThis->m_fDeviceGainRendered.store(fGainTarget, std::memory_order_release);

    // Headphones and ambisonic speakers: nothing reaches the output above the safety limiter's ceiling. The same for a
    // buffer an ambisonic clip decoded itself into (Panning mode, or headphones without the Ambi tier), as several such
    // clips add up.
    const bool bBedDecoded = plAudioAmbisonicBed::TakeDecodedSinceLastCall();
    if (pThis->m_bSafetyLimiterOn.load(std::memory_order_relaxed) || bBedDecoded || plAudioAmbisonicBed::GetNumDecodingBeds() > 0)
      pThis->m_SafetyLimiter.Process(static_cast<float*>(pOutput), uiFrameCount, pDevice->playback.channels);

    const float* pSamples = static_cast<const float*>(pOutput);
    const ma_uint32 uiSamples = uiFrameCount * pDevice->playback.channels;

    float fPeak = 0.0f;
    for (ma_uint32 i = 0; i < uiSamples; ++i)
      fPeak = plMath::Max(fPeak, plMath::Abs(pSamples[i]));

    const float fPrevious = pThis->m_fOutputPeak.load(std::memory_order_relaxed);
    pThis->m_fOutputPeak.store(plMath::Max(fPeak, fPrevious * 0.95f), std::memory_order_relaxed);
  }
}

void plMiniAudioSingleton::RecordMixTime(plTime mixTime, double fAudioSeconds)
{
  m_fLastMixMicroseconds.store(static_cast<float>(mixTime.GetMicroseconds()), std::memory_order_relaxed);

  if (fAudioSeconds <= 0.0)
    return;

  const float fLoad = static_cast<float>(mixTime.GetSeconds() / fAudioSeconds);
  const float fOld = m_fDspLoad.load(std::memory_order_relaxed);
  m_fDspLoad.store(fOld + s_fDspLoadSmoothing * (fLoad - fOld), std::memory_order_relaxed);
}

void plMiniAudioSingleton::OnOutputDeviceCVarChanged(const plCVarEvent& e)
{
  if (e.m_EventType == plCVarEvent::ValueChanged)
  {
    // runs on the thread that set the cvar; the audio thread only reads this copy
    {
      PL_LOCK(m_pData->m_OutputDeviceMutex);
      m_pData->m_sRequestedOutputDevice = cvar_PlasmaAudioOutputDevice.GetValue();
    }
    m_bDeviceChangeRequested = true;
  }
}

void plMiniAudioSingleton::OnOutputSettingsCVarChanged(const plCVarEvent& e)
{
  if (e.m_EventType != plCVarEvent::ValueChanged)
    return;

  // another backend needs another context; the audio thread recreates both
  if (e.m_pCVar == &cvar_PlasmaAudioBackend)
    m_bContextChangeRequested = true;

  m_bDeviceChangeRequested = true;
}

void plMiniAudioSingleton::OnHeadphoneCVarChanged(const plCVarEvent& e)
{
  // the audio thread fades the output out first (UpdateSound), then re-initializes it like a device change, with the
  // settings as they are now
  if (e.m_EventType == plCVarEvent::ValueChanged)
  {
    CaptureRequestedSettings();
    m_bHeadphoneSwitchRequested = true;
  }
}

void plMiniAudioSingleton::CaptureRequestedSettings()
{
  OutputSettings settings;
  settings.m_iHeadphoneMode = cvar_PlasmaAudioHeadphoneMode;
  settings.m_iProfileHeadphoneMode = cvar_PlasmaAudioProfileHeadphoneMode;
  settings.m_iSpatialMode = cvar_PlasmaAudioSpatialMode;
  settings.m_iProfileSpatialMode = cvar_PlasmaAudioProfileSpatialMode;
  settings.m_iAmbisonicOrder = cvar_PlasmaAudioAmbisonicOrder;
  settings.m_iHrtfLowTier = cvar_PlasmaAudioHrtfLowTier;
  settings.m_iSoundFieldPool = cvar_PlasmaAudioSoundFieldPool;
  settings.m_iHrtfQuality = cvar_PlasmaAudioHrtfQuality;
  settings.m_iHrtfHeadModel = cvar_PlasmaAudioHrtfHeadModel;
  settings.m_fHrtfHeadRadiusCm = cvar_PlasmaAudioHrtfHeadRadius;
  settings.m_sHrtfSet = cvar_PlasmaAudioHrtfSet.GetValue();

  PL_LOCK(m_SettingsMutex);
  m_RequestedSettings = std::move(settings);
}

void plMiniAudioSingleton::TakeRequestedSettings()
{
  PL_LOCK(m_SettingsMutex);
  m_Settings = m_RequestedSettings;
}

plAudioHeadphoneMode::Enum plMiniAudioSingleton::GetAppliedHeadphoneMode() const
{
  const plInt32 iMode = m_Settings.m_iHeadphoneMode < 0 ? m_Settings.m_iProfileHeadphoneMode : m_Settings.m_iHeadphoneMode;
  return static_cast<plAudioHeadphoneMode::Enum>(plMath::Clamp<plInt32>(iMode, 0, plAudioHeadphoneMode::Speakers));
}

plAudioSpatialMode::Enum plMiniAudioSingleton::GetAppliedSpatialMode() const
{
  const plInt32 iMode = m_Settings.m_iSpatialMode < 0 ? m_Settings.m_iProfileSpatialMode : m_Settings.m_iSpatialMode;
  return static_cast<plAudioSpatialMode::Enum>(plMath::Clamp<plInt32>(iMode, 0, plAudioSpatialMode::Auto));
}

plUInt32 plMiniAudioSingleton::GetAppliedAmbisonicOrder() const
{
  return static_cast<plUInt32>(plMath::Clamp<plInt32>(m_Settings.m_iAmbisonicOrder, 1, static_cast<plInt32>(plAudioAmbisonics::MaxOrder)));
}

plAudioHeadphoneMode::Enum plMiniAudioSingleton::GetHeadphoneMode() const
{
  const int iMode = cvar_PlasmaAudioHeadphoneMode;
  if (iMode < 0)
    return static_cast<plAudioHeadphoneMode::Enum>(plMath::Clamp<int>(cvar_PlasmaAudioProfileHeadphoneMode, 0, plAudioHeadphoneMode::Speakers));

  return static_cast<plAudioHeadphoneMode::Enum>(plMath::Clamp<int>(iMode, 0, plAudioHeadphoneMode::Speakers));
}

void plMiniAudioSingleton::SetHeadphoneMode(plAudioHeadphoneMode::Enum mode)
{
  cvar_PlasmaAudioHeadphoneMode = static_cast<int>(mode);
}

plAudioSpatialMode::Enum plMiniAudioSingleton::GetSpatialMode() const
{
  const int iMode = cvar_PlasmaAudioSpatialMode;
  if (iMode < 0)
    return static_cast<plAudioSpatialMode::Enum>(plMath::Clamp<int>(cvar_PlasmaAudioProfileSpatialMode, 0, plAudioSpatialMode::Auto));

  return static_cast<plAudioSpatialMode::Enum>(plMath::Clamp<int>(iMode, 0, plAudioSpatialMode::Auto));
}

void plMiniAudioSingleton::SetSpatialMode(plAudioSpatialMode::Enum mode)
{
  cvar_PlasmaAudioSpatialMode = static_cast<int>(mode);
}

plUInt32 plMiniAudioSingleton::GetAmbisonicOrder() const
{
  return static_cast<plUInt32>(plMath::Clamp<int>(cvar_PlasmaAudioAmbisonicOrder, 1, static_cast<int>(plAudioAmbisonics::MaxOrder)));
}

void plMiniAudioSingleton::SetAmbisonicOrder(plUInt32 uiOrder)
{
  cvar_PlasmaAudioAmbisonicOrder = plMath::Clamp<int>(static_cast<int>(uiOrder), 1, static_cast<int>(plAudioAmbisonics::MaxOrder));
}

float plMiniAudioSingleton::GetOutputGain() const
{
  return cvar_MiniAudioMute ? 0.0f : cvar_MiniAudioMasterVolume * m_fSuspendGain * m_fSwitchGain;
}

void plMiniAudioSingleton::ApplyOutputGain()
{
  const float fGain = GetOutputGain();
  m_fDeviceGainTarget.store(fGain, std::memory_order_relaxed);
  ma_engine_set_volume(&m_pData->m_Engine, m_bHeadless ? fGain : 1.0f);
}

void plMiniAudioSingleton::ResolveHeadphoneMode(const ma_device_id* pDeviceId)
{
  const plAudioHeadphoneMode::Enum mode = GetAppliedHeadphoneMode();
  const plStringView sSource = m_Settings.m_iHeadphoneMode < 0 ? "profile" : "setting";
  plStringBuilder sReason;
  const bool bWasMissing = m_bHrtfSetMissing;
  m_bHrtfSetMissing = false; // set again below while headphones wait for a set

  if (mode == plAudioHeadphoneMode::Headphones)
  {
    m_bHeadphonesResolved = true;
    sReason.SetFormat("Headphones ({})", sSource);
  }
  else if (mode == plAudioHeadphoneMode::Speakers)
  {
    m_bHeadphonesResolved = false;
    sReason.SetFormat("Speakers ({})", sSource);
  }
  else
  {
    // Auto: headphones only when the OS says so and does not spatialize the output itself
    EnsureComOnThread();
    const plAudioHeadphoneDetection detection = plAudioHeadphoneDetection::Detect(&m_pData->m_Context, pDeviceId);
    if (detection.m_eKind == plAudioHeadphoneDetection::Kind::Headphones && detection.m_bOsSpatialSound)
    {
      m_bHeadphonesResolved = false;
      sReason.SetFormat("Speakers (Auto: {}, but the OS spatial sound is on)", detection.m_sReason);
    }
    else if (detection.m_eKind == plAudioHeadphoneDetection::Kind::Headphones)
    {
      m_bHeadphonesResolved = true;
      sReason.SetFormat("Headphones (Auto: {})", detection.m_sReason);
    }
    else
    {
      m_bHeadphonesResolved = false;
      sReason.SetFormat("Speakers (Auto: {})", detection.m_sReason);
    }
  }

  // without an HRTF set the output stays as it would be for speakers, channel count included
  m_bHrtfSetMissing = bWasMissing && m_bHeadphonesResolved; // keeps the warning to once while it stays missing
  if (m_bHeadphonesResolved && LoadHrtfSet() == nullptr)
  {
    m_bHeadphonesResolved = false;
    sReason.Append(", but no HRTF set could be loaded");
  }

  m_sHeadphoneReason = sReason;
}

const plAudioHrtfSet* plMiniAudioSingleton::LoadHrtfSet()
{
  const float fRadiusCm = plMath::Clamp(m_Settings.m_fHrtfHeadRadiusCm, 6.0f, 11.0f);
  plStringBuilder sParametricKey;
  sParametricKey.SetFormat("<parametric {}>", plArgF(fRadiusCm, 2));

  // the parametric head: computed, never missing
  auto UseParametric = [&]() -> const plAudioHrtfSet*
  {
    if (m_pHrtfSet == nullptr || !m_pHrtfSet->IsValid() || m_sLoadedHrtfSet != sParametricKey)
    {
      plUniquePtr<plAudioHrtfSet> pSet = PL_DEFAULT_NEW(plAudioHrtfSet);
      if (plAudioParametricHead::MakeSet(fRadiusCm * 0.01f, 48000, *pSet).Failed())
      {
        m_pHrtfSet.Clear();
        m_sLoadedHrtfSet.Clear();
        return nullptr;
      }
      m_pHrtfSet = std::move(pSet);
      m_sLoadedHrtfSet = sParametricKey;
    }
    return m_pHrtfSet.Borrow();
  };

  if (m_Settings.m_iHrtfHeadModel == static_cast<int>(plAudioHrtfHeadModel::Parametric))
  {
    m_bHrtfSetMissing = false;
    m_bParametricFallback = false;
    return UseParametric();
  }

  plString sPath = m_Settings.m_sHrtfSet;
  if (sPath.IsEmpty())
    sPath = m_sProfileHrtfSet;

  if (m_pHrtfSet != nullptr && m_pHrtfSet->IsValid() && m_sLoadedHrtfSet == sPath)
    return m_pHrtfSet.Borrow();

  // a .plAudioHrtf file or the GUID of an HRTF Set asset
  auto TryLoad = [](plStringView sFile, plAudioHrtfSet& out_set) -> bool
  { return plAudioHrtfResource::ReadSetFile(sFile, out_set).Succeeded(); };

  plUniquePtr<plAudioHrtfSet> pSet = PL_DEFAULT_NEW(plAudioHrtfSet);
  if (!sPath.IsEmpty() && !TryLoad(sPath, *pSet) && !m_bHrtfSetMissing)
  {
    plLog::Warning("PlasmaAudio: HRTF set '{}' could not be loaded; using the built-in set.", sPath);
  }

  if (!pSet->IsValid() && !TryLoad(plAudioHrtfResource::BuiltInSetPath, *pSet))
  {
    // In the editor the audio starts before the project mounts the package's assets. Until a measured set loads (UpdateSound
    // retries), the parametric head renders headphone mode instead of panning for speakers.
    if (!m_bHrtfSetMissing)
      plLog::Warning("PlasmaAudio: the built-in HRTF set '{}' could not be loaded yet (are the plasma.audio assets mounted?); the parametric head renders headphone mode until it can be.", plAudioHrtfResource::BuiltInSetPath);
    m_bHrtfSetMissing = true;
    m_bParametricFallback = true;
    return UseParametric();
  }

  m_pHrtfSet = std::move(pSet);
  m_sLoadedHrtfSet = sPath;
  m_bHrtfSetMissing = false;
  m_bParametricFallback = false;
  return m_pHrtfSet.Borrow();
}

void plMiniAudioSingleton::ApplyHeadphoneMode()
{
  // a spatializer someone else activated (a test, another package) is left alone
  plAudioSpatializer* pActive = plAudioSpatializer::GetActive();
  const bool bOursOrNone = pActive == nullptr || pActive == m_pHrtf.Borrow() || pActive == m_pAmbisonics.Borrow();

  m_bHrtfActive = false;
  m_bAmbisonicsActive.store(false, std::memory_order_release);
  m_bSafetyLimiterOn.store(false, std::memory_order_relaxed);
  if (m_pHrtf == nullptr || !bOursOrNone)
    return;

  // no voice exists here, so the fields are prepared again for this engine (or stay unused)
  m_pHrtf->CollectDrainedNodes(true);
  m_pSoundFields->Shutdown();

  if (!m_bHeadphonesResolved)
  {
    plAudioSpatializer::SetActive(nullptr);
    ApplySpeakerAmbisonics();
    return;
  }

  const plAudioHrtfSet* pSet = LoadHrtfSet();
  const plUInt32 uiIrLength = plAudioHrtfQuality::GetIrLength(static_cast<plAudioHrtfQuality::Enum>(plMath::Clamp<int>(m_Settings.m_iHrtfQuality, 0, plAudioHrtfQuality::High)));
  const plUInt32 uiRate = ma_engine_get_sample_rate(&m_pData->m_Engine);
  const plUInt32 uiChannels = ma_engine_get_channels(&m_pData->m_Engine);

  // Below the Full cap: binaural sound fields (Ambi) where the order resolves the front from the back (2 and up) and the
  // measured set is the one in use, else the Lite tier
  const plUInt32 uiOrder = GetAppliedAmbisonicOrder();
  const bool bAmbiLowTier = m_Settings.m_iHrtfLowTier == static_cast<int>(plAudioHrtfLowTier::Ambi) && uiOrder >= 2 && !m_bParametricFallback;
  const plUInt32 uiAmbiOrder = bAmbiLowTier ? uiOrder : 0;

  // the pool is kept while the set, rate, channels, length and Ambi order stay the same
  const bool bPrepared = m_pHrtf->IsPrepared() && m_pPreparedHrtfSet == pSet && m_uiPreparedHrtfKey[0] == uiRate && m_uiPreparedHrtfKey[1] == uiChannels && m_uiPreparedHrtfKey[2] == uiIrLength && m_uiPreparedAmbiOrder == uiAmbiOrder;

  if (pSet == nullptr || (!bPrepared && m_pHrtf->Prepare(*pSet, uiRate, uiChannels, uiIrLength, plAudioHrtfSpatializer::DefaultPoolSize, uiAmbiOrder).Failed()))
  {
    plAudioSpatializer::SetActive(nullptr);
    m_pPreparedHrtfSet = nullptr;
    plStringBuilder sReason = m_sHeadphoneReason;
    sReason.Append(", HRTF unavailable");
    m_sHeadphoneReason = sReason;
    return;
  }

  m_pPreparedHrtfSet = pSet;
  m_uiPreparedHrtfKey[0] = uiRate;
  m_uiPreparedHrtfKey[1] = uiChannels;
  m_uiPreparedHrtfKey[2] = uiIrLength;
  m_uiPreparedAmbiOrder = uiAmbiOrder;

  // the binaural fields, designed from the set as the nodes use it (at the engine's rate, as many taps as Full), with
  // filters long enough for those taps at that rate
  m_pHrtf->SetSoundFields(nullptr);
  if (uiAmbiOrder > 0)
  {
    plAudioSoundFieldDecoder decoder;
    const plUInt32 uiPool = static_cast<plUInt32>(plMath::Clamp<int>(m_Settings.m_iSoundFieldPool, 1, 32));
    const plUInt32 uiFilterLength = plAudioAmbisonicBinauralDesign::GetFilterLength(m_pHrtf->GetSet(), m_pHrtf->GetIrLength());
    if (plAudioAmbisonicBinauralDesign::DesignMagLs(m_pHrtf->GetSet(), uiAmbiOrder, uiChannels, decoder, uiFilterLength, m_pHrtf->GetIrLength()).Succeeded() &&
        m_pSoundFields->Prepare(&m_pData->m_Engine, std::move(decoder), uiPool).Succeeded())
    {
      m_pHrtf->SetSoundFields(m_pSoundFields.Borrow());
    }
    else
    {
      plLog::Warning("PlasmaAudio: the binaural sound fields could not be designed for this HRTF set; voices below the Full cap use the Lite tier.");
    }
  }

  m_pHrtf->SetMaxFullVoices(static_cast<plUInt32>(plMath::Max<int>(cvar_PlasmaAudioHrtfMaxVoices, 0)));
  m_pHrtf->SetForcedTier(cvar_PlasmaAudioHrtfForceTier);
  plAudioSpatializer::SetActive(m_pHrtf.Borrow());
  m_bHrtfActive = true;
  m_bAmbisonicsActive.store(m_pHrtf->GetSoundFields() != nullptr, std::memory_order_release);
  m_bSafetyLimiterOn.store(cvar_PlasmaAudioHeadphoneLimiter.GetValue(), std::memory_order_relaxed);

  // which head the output renders with, for the output description ("..., parametric head, HRTF")
  plStringBuilder sReason = m_sHeadphoneReason;
  if (m_bParametricFallback)
    sReason.Append(", parametric head until the measured set loads");
  else if (m_Settings.m_iHrtfHeadModel == static_cast<int>(plAudioHrtfHeadModel::Parametric))
    sReason.Append(", parametric head");
  m_sHeadphoneReason = sReason;
}

void plMiniAudioSingleton::PublishHeadphoneState()
{
  PL_LOCK(m_PublishedReasonMutex);
  m_sHeadphoneReasonPublished = m_sHeadphoneReason;
  m_bHeadphoneOutputPublished.store(m_bHrtfActive, std::memory_order_release);
}

plString plMiniAudioSingleton::GetHeadphoneModeReason() const
{
  PL_LOCK(m_PublishedReasonMutex);
  return m_sHeadphoneReasonPublished;
}

bool plMiniAudioSingleton::ApplySpeakerAmbisonics()
{
  ma_engine* pEngine = &m_pData->m_Engine;
  const plUInt32 uiChannels = ma_engine_get_channels(pEngine);

  plAudioSpatialMode::Enum mode = GetAppliedSpatialMode();
  if (mode == plAudioSpatialMode::Auto)
  {
    mode = uiChannels >= 4 ? plAudioSpatialMode::Ambisonics : plAudioSpatialMode::Panning;
  }

  if (mode != plAudioSpatialMode::Ambisonics)
    return false;

  plAudioSoundFieldDecoder decoder;
  const plUInt32 uiOrder = GetAppliedAmbisonicOrder();
  const plUInt32 uiPool = static_cast<plUInt32>(plMath::Clamp<int>(m_Settings.m_iSoundFieldPool, 1, 32));
  if (plAudioSoundFieldDecoder::MakeSpeakerDecoder(pEngine, uiOrder, decoder).Failed() || m_pSoundFields->Prepare(pEngine, std::move(decoder), uiPool).Failed() ||
      m_pAmbisonics->Prepare(m_pSoundFields.Borrow(), uiChannels).Failed())
  {
    m_pSoundFields->Shutdown();
    plStringBuilder sReason = m_sHeadphoneReason;
    sReason.Append(", ambisonics unavailable for this layout");
    m_sHeadphoneReason = sReason;
    return false;
  }

  plAudioSpatializer::SetActive(m_pAmbisonics.Borrow());
  m_bAmbisonicsActive.store(true, std::memory_order_release);

  // every new path is level-matched and limited
  m_bSafetyLimiterOn.store(true, std::memory_order_relaxed);

  plStringBuilder sReason = m_sHeadphoneReason;
  sReason.AppendFormat(", ambisonics order {}", uiOrder);
  m_sHeadphoneReason = sReason;
  return true;
}

void plMiniAudioSingleton::ApplyPlatformConfig()
{
  plGameApplicationBase* pApp = plGameApplicationBase::GetGameApplicationBaseInstance();
  if (pApp == nullptr)
    return;

  // A plugin package may load after the application read its platform profile; the profile then has no config of this
  // type, and the config is read from the profile's runtime file instead.
  plPlasmaAudioPlatformConfig config;
  if (const plPlasmaAudioPlatformConfig* pConfig = pApp->GetPlatformProfile().GetTypeConfig<plPlasmaAudioPlatformConfig>())
  {
    config.m_sBackend = pConfig->m_sBackend;
    config.m_eSpeakers = pConfig->m_eSpeakers;
    config.m_uiSampleRate = pConfig->m_uiSampleRate;
    config.m_uiPeriodMs = pConfig->m_uiPeriodMs;
    config.m_bFollowDefaultDevice = pConfig->m_bFollowDefaultDevice;
    config.m_eSuspendPolicy = pConfig->m_eSuspendPolicy;
    config.m_fSuspendFadeMs = pConfig->m_fSuspendFadeMs;
    config.m_eHeadphoneMode = pConfig->m_eHeadphoneMode;
    config.m_sHrtfSet = pConfig->m_sHrtfSet;
    config.m_eHrtfQuality = pConfig->m_eHrtfQuality;
    config.m_uiHrtfMaxVoices = pConfig->m_uiHrtfMaxVoices;
    config.m_eHrtfHeadModel = pConfig->m_eHrtfHeadModel;
    config.m_fHrtfHeadRadiusCm = pConfig->m_fHrtfHeadRadiusCm;
    config.m_eSpatialMode = pConfig->m_eSpatialMode;
    config.m_uiAmbisonicOrder = pConfig->m_uiAmbisonicOrder;
    config.m_eHrtfLowTier = pConfig->m_eHrtfLowTier;
    config.m_uiSoundFieldPoolSize = pConfig->m_uiSoundFieldPoolSize;
  }
  else
  {
    const plStringBuilder sFile(":project/RuntimeConfigs/", pApp->GetPlatformProfile().GetConfigName(), ".plProfile");

    plFileReader file;
    if (file.Open(sFile).Failed())
      return;

    plChunkStreamReader chunk(file);
    chunk.BeginStream();
    while (chunk.GetCurrentChunk().m_bValid)
    {
      config.LoadRuntimeData(chunk);
      chunk.NextChunk();
    }
    chunk.EndStream();
  }

  cvar_PlasmaAudioBackend = config.m_sBackend;
  cvar_PlasmaAudioSpeakers = static_cast<int>(config.m_eSpeakers.GetValue());
  cvar_PlasmaAudioSampleRate = static_cast<int>(config.m_uiSampleRate);
  cvar_PlasmaAudioPeriodMs = static_cast<int>(config.m_uiPeriodMs);
  cvar_PlasmaAudioFollowDefaultDevice = config.m_bFollowDefaultDevice;
  SetSuspendPolicy(config.m_eSuspendPolicy, plTime::MakeFromMilliseconds(config.m_fSuspendFadeMs));

  // the mode and set are the player's once chosen (Save cvars), so the profile's only fill in while they are unset
  cvar_PlasmaAudioProfileHeadphoneMode = static_cast<int>(config.m_eHeadphoneMode.GetValue());
  m_sProfileHrtfSet = config.m_sHrtfSet;
  cvar_PlasmaAudioHrtfQuality = static_cast<int>(config.m_eHrtfQuality.GetValue());
  cvar_PlasmaAudioHrtfMaxVoices = static_cast<int>(config.m_uiHrtfMaxVoices);
  cvar_PlasmaAudioHrtfHeadModel = static_cast<int>(config.m_eHrtfHeadModel.GetValue());
  cvar_PlasmaAudioHrtfHeadRadius = config.m_fHrtfHeadRadiusCm;
  cvar_PlasmaAudioProfileSpatialMode = static_cast<int>(config.m_eSpatialMode.GetValue());
  cvar_PlasmaAudioAmbisonicOrder = static_cast<int>(plMath::Clamp(config.m_uiAmbisonicOrder, 1u, plAudioAmbisonics::MaxOrder));
  cvar_PlasmaAudioHrtfLowTier = static_cast<int>(config.m_eHrtfLowTier.GetValue());
  cvar_PlasmaAudioSoundFieldPool = static_cast<int>(config.m_uiSoundFieldPoolSize);
}

plResult plMiniAudioSingleton::InitContext()
{
  EnsureComOnThread();

  m_bContextChangeRequested = false;

  ma_context_config contextConfig = ma_context_config_init();
  contextConfig.allocationCallbacks = m_pData->m_AllocationCallbacks;

  const plString sBackend = cvar_PlasmaAudioBackend.GetValue();
  const plAudioBackendRegistry::Choice choice = plAudioBackendRegistry::Resolve(sBackend);

  if (!sBackend.IsEmpty() && !choice.m_bFound)
  {
    plLog::Warning("PlasmaAudio: unknown output backend '{0}', trying the usual ones.", sBackend);
  }

  if (choice.m_pCustom != nullptr)
  {
    choice.m_pCustom->GetCallbacks(contextConfig.custom);
  }

  const ma_backend backends[1] = {choice.m_Backend};
  bool bContext = ma_context_init(choice.m_bFound ? backends : nullptr, choice.m_bFound ? 1 : 0, &contextConfig, &m_pData->m_Context) == MA_SUCCESS;

  if (!bContext && choice.m_bFound)
  {
    plLog::Warning("PlasmaAudio: the output backend '{0}' could not start, trying the usual ones.", sBackend);
    bContext = ma_context_init(nullptr, 0, &contextConfig, &m_pData->m_Context) == MA_SUCCESS;
  }

  if (!bContext)
  {
    plLog::Error("PlasmaAudio: failed to initialize the audio context.");
    return PL_FAILURE;
  }

  m_bContextInitialized = true;

#if PL_ENABLED(PL_PLATFORM_WINDOWS)
  // the context's own reference was taken with the original function and is released only when it succeeded
  m_pData->m_Context.win32.CoInitializeEx = reinterpret_cast<ma_proc>(&MaCoInitializeEx);
#endif

  return PL_SUCCESS;
}

plString plMiniAudioSingleton::GetOutputDescription() const
{
  if (!m_bInitialized)
    return "no output";

  plStringBuilder sDescription = ma_get_backend_name(m_pData->m_Context.backend);

  if (m_bHeadless)
  {
    sDescription.Append(" \xC2\xB7 no playback device (silent)");
  }
  else if (const ma_device* pDevice = ma_engine_get_device(const_cast<ma_engine*>(&m_pData->m_Engine)))
  {
    const double fPeriodMs = pDevice->playback.internalSampleRate > 0 ? 1000.0 * pDevice->playback.internalPeriodSizeInFrames / pDevice->playback.internalSampleRate : 0.0;
    sDescription.AppendFormat(" \xC2\xB7 {} \xC2\xB7 {} ch \xC2\xB7 {} Hz \xC2\xB7 {} ms", pDevice->playback.name, pDevice->playback.channels, pDevice->sampleRate, plArgF(fPeriodMs, 1));
  }

  // e.g. "Headphones (Auto: headset form factor), HRTF, Ambi tier order 3"
  if (!m_sHeadphoneReason.IsEmpty())
    sDescription.AppendFormat(" \xC2\xB7 {}{}", m_sHeadphoneReason, m_bHrtfActive ? ", HRTF" : "");
  if (m_bHrtfActive && IsAmbisonicActive())
    sDescription.AppendFormat(", Ambi tier order {}", m_pHrtf->GetAmbiOrder());

  return sDescription;
}

void plMiniAudioSingleton::SetSuspendPolicy(plAudioSuspendPolicy::Enum policy, plTime fade)
{
  cvar_PlasmaAudioSuspendPolicy = static_cast<int>(policy);
  cvar_PlasmaAudioSuspendFadeMs = static_cast<float>(fade.GetMilliseconds());
}

bool plMiniAudioSingleton::IsSuspendRequested() const
{
  return cvar_PlasmaAudioSuspend;
}

plAudioSuspendPolicy::Enum plMiniAudioSingleton::GetSuspendPolicy() const
{
  return static_cast<plAudioSuspendPolicy::Enum>(plMath::Clamp<int>(cvar_PlasmaAudioSuspendPolicy, 0, plAudioSuspendPolicy::StopAll));
}

plTime plMiniAudioSingleton::GetSuspendFade() const
{
  return plTime::MakeFromMilliseconds(plMath::Max<float>(cvar_PlasmaAudioSuspendFadeMs, 0.0f));
}

void plMiniAudioSingleton::SetSuspendOutput(float fGain, bool bDeviceRunning)
{
  m_fSuspendGain = plMath::Clamp(fGain, 0.0f, 1.0f);
  m_bSuspendStopped = !bDeviceRunning;
}

plResult plMiniAudioSingleton::InitEngine()
{
  // Startup runs on the thread that starts the audio system, a device re-init on the audio thread
  EnsureComOnThread();

  // one copy of the settings for the whole rebuild; a change made from here on asks for the next one
  TakeRequestedSettings();

  m_bDeviceChangeRequested = false;
  m_bDeviceRerouted = false;
  m_bDeviceLost = false;
  m_pData->m_fHeadlessFrameRemainder = 0.0;

  plString sRequested;
  {
    PL_LOCK(m_pData->m_OutputDeviceMutex);
    sRequested = m_pData->m_sRequestedOutputDevice;
  }

  ma_device_id deviceId;
  bool bDeviceFound = false;

  if (!sRequested.IsEmpty())
  {
    ma_device_info* pPlaybackInfos = nullptr;
    ma_uint32 uiPlaybackCount = 0;
    if (ma_context_get_devices(&m_pData->m_Context, &pPlaybackInfos, &uiPlaybackCount, nullptr, nullptr) == MA_SUCCESS)
    {
      for (ma_uint32 i = 0; i < uiPlaybackCount; ++i)
      {
        if (plStringView(pPlaybackInfos[i].name).IsEqual_NoCase(sRequested))
        {
          deviceId = pPlaybackInfos[i].id;
          bDeviceFound = true;
          break;
        }
      }
    }

    if (!bDeviceFound)
    {
      plLog::Warning("PlasmaAudio: output device '{0}' not found, using the system default.", sRequested);
    }
  }

  m_bFallbackDevice = !sRequested.IsEmpty() && !bDeviceFound;

  // miniaudio follows the system's default device only when it opened the default without a device id; naming the
  // current default by its id keeps the output on it
  if (!bDeviceFound && !cvar_PlasmaAudioFollowDefaultDevice)
  {
    ma_device_info* pPlaybackInfos = nullptr;
    ma_uint32 uiPlaybackCount = 0;
    if (ma_context_get_devices(&m_pData->m_Context, &pPlaybackInfos, &uiPlaybackCount, nullptr, nullptr) == MA_SUCCESS)
    {
      for (ma_uint32 i = 0; i < uiPlaybackCount; ++i)
      {
        if (pPlaybackInfos[i].isDefault)
        {
          deviceId = pPlaybackInfos[i].id;
          bDeviceFound = true;
          break;
        }
      }
    }
  }

  // What the engine allocates (its node graph, the device through the context, every ma_sound) goes through the
  // "PlasmaAudio/miniaudio" allocator; nodes initialized with null allocation callbacks do not. A voice's ma_sound
  // still allocates its node heap on every start: ma_sound_init_ex() takes no caller-provided heap, so sounds cannot
  // be preallocated.
  ma_engine_config cfg = ma_engine_config_init();
  cfg.pContext = &m_pData->m_Context;
  cfg.allocationCallbacks = m_pData->m_AllocationCallbacks;
  cfg.pPlaybackDeviceID = bDeviceFound ? &deviceId : nullptr;
  cfg.notificationCallback = &plMiniAudioSingleton::DeviceNotificationCallback;
  cfg.listenerCount = MaxListeners;

  // the output settings; 0 = the device's channel count, sample rate and period
  cfg.channels = plAudioSpeakerLayout::GetChannelCount(static_cast<plAudioSpeakerLayout::Enum>(plMath::Clamp<int>(cvar_PlasmaAudioSpeakers, 0, plAudioSpeakerLayout::Surround71)));

  // headphones or speakers for this device; the binaural pair needs exactly two channels
  ResolveHeadphoneMode(bDeviceFound ? &deviceId : nullptr);
  if (m_bHeadphonesResolved)
    cfg.channels = 2;
  cfg.sampleRate = static_cast<ma_uint32>(plMath::Clamp<int>(cvar_PlasmaAudioSampleRate, 0, 192000));
  // Keep event and music frame units stable while their graph is rebuilt. miniaudio converts to the device rate.
  // Changing the mixer rate itself requires a full restart; ordinary output changes preserve all timelines.
  if (m_bDeviceRecovery && m_uiRecoverySampleRate != 0)
  {
    if (cfg.sampleRate != 0 && cfg.sampleRate != m_uiRecoverySampleRate)
      plLog::Warning("PlasmaAudio: changing the mixing sample rate takes effect after restarting audio; preserving {} Hz during device recovery.", m_uiRecoverySampleRate);
    cfg.sampleRate = m_uiRecoverySampleRate;
  }
  cfg.periodSizeInMilliseconds = static_cast<ma_uint32>(plMath::Clamp<int>(cvar_PlasmaAudioPeriodMs, 0, 100));

  // volume changes (automation, snapshot fades, bus faders) are ramped over this many frames instead of stepping once
  // per audio update
  cfg.defaultVolumeSmoothTimeInPCMFrames = s_uiVolumeSmoothFrames;
  cfg.noAutoStart = MA_TRUE; // started below, once the data callback is wrapped

  m_bDeviceStopExpected = false;
  m_OriginalDataCallback = nullptr;
  m_fDspLoad.store(0.0f, std::memory_order_relaxed);
  m_fLastMixMicroseconds.store(0.0f, std::memory_order_relaxed);

  const auto TryDevice = [&]() -> bool
  {
    if (ma_engine_init(&cfg, &m_pData->m_Engine) != MA_SUCCESS)
      return false;

    // the device is not running yet, so its data callback can be swapped for the timing wrapper
    ma_device* pDevice = ma_engine_get_device(&m_pData->m_Engine);
    m_OriginalDataCallback = pDevice->onData;
    pDevice->onData = &plMiniAudioSingleton::TimedDataCallback;
    m_SafetyLimiter.Prepare(pDevice->sampleRate);
    // the callback ramps the output gain from here on; the engine's volume stays at 1
    m_fDeviceGain = GetOutputGain();
    m_fDeviceGainTarget.store(m_fDeviceGain, std::memory_order_relaxed);
    m_fDeviceGainRendered.store(m_fDeviceGain, std::memory_order_relaxed);
    ma_engine_set_volume(&m_pData->m_Engine, 1.0f);

    if (!m_bDeviceRecovery && !cvar_MiniAudioPause && !m_bSuspendStopped && ma_engine_start(&m_pData->m_Engine) != MA_SUCCESS)
    {
      plLog::Warning("PlasmaAudio: the output device '{0}' could not be started.", pDevice->playback.name);
      m_bDeviceStopExpected = true;
      ma_engine_uninit(&m_pData->m_Engine);
      m_bDeviceStopExpected = false;
      m_OriginalDataCallback = nullptr;
      return false;
    }
    return true;
  };

  bool bDeviceEngine = TryDevice();
  if (!bDeviceEngine && bDeviceFound && !sRequested.IsEmpty())
  {
    // An enumerated device can already be invalidated. Keep required playback on the default until it returns.
    plLog::Warning("PlasmaAudio: selected output device '{0}' is unavailable, trying the system default.", sRequested);
    cfg.pPlaybackDeviceID = nullptr;
    m_bFallbackDevice = true;
    bDeviceEngine = TryDevice();
  }

  if (bDeviceEngine)
  {
    m_bHeadless = false;
    plLog::Info("PlasmaAudio: output device '{0}'.", ma_engine_get_device(&m_pData->m_Engine)->playback.name);
  }
  else
  {
    // no usable playback device: run the graph without output so voices and nodes stay valid,
    // and keep checking for a device (IsDeviceReinitRequired)
    cfg.pPlaybackDeviceID = nullptr;
    cfg.noDevice = MA_TRUE;
    cfg.channels = cfg.channels != 0 ? cfg.channels : 2;
    cfg.sampleRate = cfg.sampleRate != 0 ? cfg.sampleRate : 48000;

    if (ma_engine_init(&cfg, &m_pData->m_Engine) != MA_SUCCESS)
    {
      plLog::Error("PlasmaAudio: failed to initialize the audio engine.");
      return PL_FAILURE;
    }

    m_bHeadless = true;
    m_LastReinitCheck = plTime::Now();
    plLog::Warning("PlasmaAudio: no playback device available, audio output is silent.");
  }

  m_bEnginePaused = m_bDeviceRecovery || cvar_MiniAudioPause || m_bSuspendStopped;
  m_LastReinitCheck = plTime::Now();
  m_bDeviceStopExpected = m_bEnginePaused;
  ApplyOutputGain();
  if (m_bDeviceRecovery && m_uiRecoverySampleRate != 0)
  {
    const ma_uint32 uiRate = ma_engine_get_sample_rate(&m_pData->m_Engine);
    const ma_uint64 uiFrame = m_uiRecoveryFrame / m_uiRecoverySampleRate * uiRate +
                             (m_uiRecoveryFrame % m_uiRecoverySampleRate) * uiRate / m_uiRecoverySampleRate;
    ma_engine_set_time_in_pcm_frames(&m_pData->m_Engine, uiFrame);
  }

  if (plMiniAudioDsp::InitClockNode(&m_pData->m_Engine, &m_pData->m_ClockNode).Failed())
  {
    plLog::Warning("PlasmaAudio: failed to create the clock node; delayed sounds only start while other audio plays.");
  }

  for (auto& group : m_pData->m_SoundGroups)
  {
    ma_sound_group_init(&m_pData->m_Engine, 0, nullptr, group.m_pGroup.Borrow());
    ma_sound_group_set_volume(group.m_pGroup.Borrow(), group.m_fVolume);
  }

  for (plUInt8 i = 0; i < MaxListeners; ++i)
  {
    ApplyListenerSlot(i);
  }
  ApplyListenerEnabledStates();

  // no voice exists yet (startup, or between the detach and the restore of a device recovery)
  ApplyHeadphoneMode();
  PublishHeadphoneState();
  plLog::Info("PlasmaAudio: {}{}{}.", m_sHeadphoneReason, m_bHrtfActive ? ", HRTF on" : "", m_bHrtfActive && IsAmbisonicActive() ? ", Ambi tier" : "");

  return PL_SUCCESS;
}

void plMiniAudioSingleton::UninitEngine()
{
  m_bDeviceStopExpected = true;

  for (auto& group : m_pData->m_SoundGroups)
  {
    ma_sound_group_uninit(group.m_pGroup.Borrow());
  }

  plMiniAudioDsp::UninitClockNode(&m_pData->m_ClockNode);

  // the sound fields are nodes of this engine's graph; until the next engine applies its mode again (which can take
  // several retries after a failed recovery), nothing is rendered into fields
  m_bAmbisonicsActive.store(false, std::memory_order_release);
  if (m_pHrtf != nullptr)
    m_pHrtf->CollectDrainedNodes(true); // HRTF nodes still feeding a field let go of it before the fields go
  if (m_pSoundFields != nullptr)
    m_pSoundFields->Shutdown();

  ma_engine_uninit(&m_pData->m_Engine);
}

bool plMiniAudioSingleton::IsDeviceReinitRequired()
{
  // The engine was rebuilt but one of its voice chains could not be restored. Keep it stopped and retry.
  if (m_bDeviceRecovery && m_bInitialized)
  {
    const plTime now = plTime::Now();
    if (now - m_LastReinitCheck < plTime::MakeFromSeconds(s_fDeviceRetryIntervalSeconds))
      return false;
    m_LastReinitCheck = now;
    return true;
  }
  if (!m_bInitialized)
  {
    // a failed re-init left no engine at all: try again now and then
    if (!m_bReinitFailed)
      return false;

    const plTime now = plTime::Now();
    if (now - m_LastReinitCheck < plTime::MakeFromSeconds(s_fDeviceRetryIntervalSeconds))
      return false;

    m_LastReinitCheck = now;
    return true;
  }

  if (m_bDeviceChangeRequested)
    return true;

  if (!m_bDeviceLost && !m_bHeadless && !m_bFallbackDevice)
    return false;

  if (m_bDeviceLost && !m_bHeadless)
    return true;

  // without a device: re-init only once the context reports a playback device again
  const plTime now = plTime::Now();
  if (now - m_LastReinitCheck < plTime::MakeFromSeconds(s_fDeviceRetryIntervalSeconds))
    return false;

  m_LastReinitCheck = now;

  PL_LOCK(m_pData->m_Mutex);
  EnsureComOnThread();
  ma_device_info* pPlaybackInfos = nullptr;
  ma_uint32 uiPlaybackCount = 0;
  if (ma_context_get_devices(&m_pData->m_Context, &pPlaybackInfos, &uiPlaybackCount, nullptr, nullptr) != MA_SUCCESS)
    return false;

  if (m_bHeadless)
    return uiPlaybackCount > 0;

  PL_LOCK(m_pData->m_OutputDeviceMutex);
  for (ma_uint32 i = 0; i < uiPlaybackCount; ++i)
  {
    if (plStringView(pPlaybackInfos[i].name).IsEqual_NoCase(m_pData->m_sRequestedOutputDevice))
      return true;
  }
  return false;
}

void plMiniAudioSingleton::BeginDeviceRecovery()
{
  if (m_bDeviceRecovery)
    return;

  m_bDeviceRecovery = true;
  if (m_bInitialized)
  {
    m_bDeviceStopExpected = true;
    if (!m_bHeadless)
      ma_engine_stop(&m_pData->m_Engine);
    m_uiRecoveryFrame = ma_engine_get_time_in_pcm_frames(&m_pData->m_Engine);
    m_uiRecoverySampleRate = ma_engine_get_sample_rate(&m_pData->m_Engine);
    m_bEnginePaused = true;
  }
}

void plMiniAudioSingleton::EndDeviceRecovery()
{
  m_bDeviceRecovery = false;
  UpdateSound(plTime::MakeZero());
}

plResult plMiniAudioSingleton::ReinitDevice()
{
  if (m_pData == nullptr || (!m_bInitialized && !m_bReinitFailed))
    return PL_FAILURE;

  PL_LOCK(m_pData->m_Mutex);

  if (m_bInitialized)
  {
    UninitEngine();
  }

  // another backend: the context goes with the engine
  if (m_bContextChangeRequested && m_bContextInitialized)
  {
    ma_context_uninit(&m_pData->m_Context);
    m_bContextInitialized = false;
  }

  if (!m_bContextInitialized && InitContext().Failed())
  {
    // retried by IsDeviceReinitRequired every s_fDeviceRetryIntervalSeconds
    m_bInitialized = false;
    m_bReinitFailed = true;
    m_LastReinitCheck = plTime::Now();
    return PL_FAILURE;
  }

  if (InitEngine().Failed())
  {
    // retried by IsDeviceReinitRequired every s_fDeviceRetryIntervalSeconds
    m_bInitialized = false;
    m_bReinitFailed = true;
    m_LastReinitCheck = plTime::Now();
    return PL_FAILURE;
  }

  m_bInitialized = true;
  m_bReinitFailed = false;
  return PL_SUCCESS;
}

plUInt32 plMiniAudioSingleton::GetActiveListenerPositions(plArrayPtr<plVec3> out_positions) const
{
  plUInt32 uiCount = 0;

  for (plUInt8 i = 0; i < m_uiNumListeners && uiCount < out_positions.GetCount(); ++i)
  {
    // slot 0 is always heard; the others once they received a transform
    if (i == 0 || m_Listeners[i].m_bActive)
    {
      out_positions[uiCount++] = m_Listeners[i].m_vPosition;
    }
  }

  return uiCount;
}

void plMiniAudioSingleton::GetPlaybackDeviceNames(plDynamicArray<plString>& out_names) const
{
  out_names.Clear();

  if (m_pData == nullptr || !m_bContextInitialized)
    return;

  PL_LOCK(m_pData->m_Mutex);
  EnsureComOnThread();

  ma_device_info* pPlaybackInfos = nullptr;
  ma_uint32 uiPlaybackCount = 0;
  if (ma_context_get_devices(&m_pData->m_Context, &pPlaybackInfos, &uiPlaybackCount, nullptr, nullptr) != MA_SUCCESS)
    return;

  for (ma_uint32 i = 0; i < uiPlaybackCount; ++i)
  {
    out_names.PushBack(pPlaybackInfos[i].name);
  }
}

void plMiniAudioSingleton::SetNumListeners(plUInt8 uiNumListeners)
{
  m_uiNumListeners = plMath::Clamp<plUInt8>(uiNumListeners, 1, MaxListeners);

  if (m_bInitialized)
  {
    ApplyListenerEnabledStates();
  }
}

plUInt8 plMiniAudioSingleton::GetNumListeners() const
{
  return m_uiNumListeners;
}

void plMiniAudioSingleton::LoadConfiguration(plStringView sFile)
{
}

void plMiniAudioSingleton::SetOverridePlatform(plStringView sPlatform)
{
}

void plMiniAudioSingleton::UpdateSound(plTime delta)
{
  if (!m_bInitialized)
    return;

  PL_LOCK(m_pData->m_Mutex);

  // fields released while they rang out leave the graph once idle, whether or not a voice or the profiler asks next
  if (m_pHrtf != nullptr)
    m_pHrtf->CollectDrainedNodes();
  if (m_pSoundFields != nullptr)
    m_pSoundFields->CollectRungOut();

  if (m_bDeviceRerouted.exchange(false))
  {
    if (ma_device* pDevice = ma_engine_get_device(&m_pData->m_Engine))
    {
      plLog::Info("PlasmaAudio: output rerouted to '{0}'.", pDevice->playback.name);

      // Auto decides again for the device the output moved to (a headset unplugged, a new default)
      if (GetAppliedHeadphoneMode() == plAudioHeadphoneMode::Auto && !m_bHeadless)
      {
        ma_device_info info;
        const bool bHaveId = ma_device_get_info(pDevice, ma_device_type_playback, &info) == MA_SUCCESS;
        const bool bWasHeadphones = m_bHeadphonesResolved;
        const plString sWasReason = m_sHeadphoneReason;
        ResolveHeadphoneMode(bHaveId ? &info.id : nullptr);
        if (m_bHeadphonesResolved != bWasHeadphones)
          m_bHeadphoneSwitchRequested = true;
        else
          m_sHeadphoneReason = sWasReason;
      }
    }
  }

  // a headphone mode switch: fade out, re-initialize like a device change, fade back in
  const float fSwitchFadeSeconds = plMath::Max(static_cast<float>(cvar_PlasmaAudioSuspendFadeMs), 1.0f) / 1000.0f;
  if (m_bHeadphoneSwitchRequested.exchange(false))
  {
    m_bSwitchFadingOut = true;
    m_bSwitchFadingIn = false;
  }

  if (m_bSwitchFadingOut)
  {
    const bool bWasAudible = m_fSwitchGain > 0.0f;
    m_fSwitchGain = plMath::Max(0.0f, m_fSwitchGain - static_cast<float>(delta.GetSeconds()) / fSwitchFadeSeconds);
    if (bWasAudible)
      m_SwitchSilentFor = plTime::MakeZero();
    else
      m_SwitchSilentFor += delta;

    // the output is rebuilt once the device has played the fade down to silence (the callback ramps to the gain set
    // below), or a quarter second of updates after the fade ended if the device plays nothing
    const bool bSilenceRendered = m_fDeviceGainRendered.load(std::memory_order_acquire) <= 0.0f || m_SwitchSilentFor > plTime::MakeFromSeconds(0.25);
    if ((m_fSwitchGain <= 0.0f && bSilenceRendered) || m_bEnginePaused || m_bHeadless)
    {
      m_fSwitchGain = 0.0f;
      m_bSwitchFadingOut = false;
      m_bSwitchFadingIn = true;
      m_bDeviceChangeRequested = true;
    }
  }
  else if (m_bSwitchFadingIn && !m_bDeviceRecovery && !m_bDeviceChangeRequested)
  {
    m_fSwitchGain = plMath::Min(1.0f, m_fSwitchGain + static_cast<float>(delta.GetSeconds()) / fSwitchFadeSeconds);
    if (m_fSwitchGain >= 1.0f)
      m_bSwitchFadingIn = false;
  }

  // headphones were asked for but the set was not there yet (the editor mounts package assets after the audio starts):
  // once it loads, switch over like any other mode change
  if (m_bHrtfSetMissing && !m_bSwitchFadingOut && plTime::Now() - m_LastHrtfSetRetry > plTime::MakeFromSeconds(2.0))
  {
    m_LastHrtfSetRetry = plTime::Now();
    LoadHrtfSet();
    if (!m_bHrtfSetMissing)
    {
      plLog::Info("PlasmaAudio: the measured HRTF set is available now; switching over from the parametric head.");
      m_bHeadphoneSwitchRequested = true;
    }
  }

  // read live, without a re-init
  if (m_pHrtf != nullptr)
  {
    m_pHrtf->SetMaxFullVoices(static_cast<plUInt32>(plMath::Max<int>(cvar_PlasmaAudioHrtfMaxVoices, 0)));
    m_pHrtf->SetForcedTier(cvar_PlasmaAudioHrtfForceTier);
  }

  // a pause and a suspend both stop the device
  if (cvar_MiniAudioPause || m_bSuspendStopped || m_bDeviceRecovery)
  {
    if (!m_bEnginePaused && !m_bHeadless)
    {
      // the device stop this causes is ours, not a device loss
      m_bDeviceStopExpected = true;
      PL_MA_CHECK(ma_engine_stop(&m_pData->m_Engine));
    }
    m_bEnginePaused = true;
  }
  else
  {
    if (m_bEnginePaused && !m_bHeadless)
    {
      EnsureComOnThread();
      if (ma_engine_start(&m_pData->m_Engine) == MA_SUCCESS)
      {
        m_bDeviceStopExpected = false;
      }
      else
      {
        // the device went away while paused
        m_bDeviceLost = true;
      }
    }
    else if (!m_bHeadless && ma_device_get_state(ma_engine_get_device(&m_pData->m_Engine)) == ma_device_state_stopped)
    {
      // the backend stopped the device without a stopped notification, as AAudio does when a route change cannot reopen the stream
      m_bDeviceLost = true;
    }
    m_bEnginePaused = false;

    ApplyOutputGain();

    // without a device nothing pulls the graph; mixing here keeps the engine clock and voice ends moving
    if (m_bHeadless)
    {
      const plTime tStart = plTime::Now();
      plMiniAudioDsp::RenderWithoutDevice(&m_pData->m_Engine, delta, m_pData->m_fHeadlessFrameRemainder, m_pData->m_HeadlessScratch);
      RecordMixTime(plTime::Now() - tStart, delta.GetSeconds());
    }
  }
}

void plMiniAudioSingleton::SetMasterChannelVolume(float fVolume)
{
  cvar_MiniAudioMasterVolume = plMath::Clamp<float>(fVolume, 0.0f, 1.0f);
}

float plMiniAudioSingleton::GetMasterChannelVolume() const
{
  return cvar_MiniAudioMasterVolume;
}

void plMiniAudioSingleton::SetMasterChannelMute(bool bMute)
{
  cvar_MiniAudioMute = bMute;
}

bool plMiniAudioSingleton::GetMasterChannelMute() const
{
  return cvar_MiniAudioMute;
}

void plMiniAudioSingleton::SetMasterChannelPaused(bool bPaused)
{
  cvar_MiniAudioPause = bPaused;
}

bool plMiniAudioSingleton::GetMasterChannelPaused() const
{
  return cvar_MiniAudioPause;
}

void plMiniAudioSingleton::SetSoundGroupVolume(plStringView sGroupName, float fVolume)
{
  if (!m_bInitialized)
    return;

  auto& group = GetSoundGroup(sGroupName);
  group.m_fVolume = fVolume;

  ma_sound_group_set_volume(group.m_pGroup.Borrow(), fVolume);
}

float plMiniAudioSingleton::GetSoundGroupVolume(plStringView sGroupName) const
{
  for (plUInt32 i = 0; i < m_pData->m_SoundGroups.GetCount(); ++i)
  {
    if (m_pData->m_SoundGroups[i].m_sName == sGroupName)
      return m_pData->m_SoundGroups[i].m_fVolume;
  }

  return 1.0f;
}

plMiniAudioSingleton::SoundGroup& plMiniAudioSingleton::GetSoundGroup(plStringView sGroupName)
{
  PL_ASSERT_DEV(m_bInitialized, "Legacy sound groups need a valid engine.");

  for (plUInt32 i = 0; i < m_pData->m_SoundGroups.GetCount(); ++i)
  {
    if (m_pData->m_SoundGroups[i].m_sName == sGroupName)
      return m_pData->m_SoundGroups[i];
  }

  auto& group = m_pData->m_SoundGroups.ExpandAndGetRef();
  group.m_sName = sGroupName;
  group.m_pGroup = PL_DEFAULT_NEW(ma_sound_group);

  ma_sound_group_init(GetEngine(), 0, nullptr, group.m_pGroup.Borrow());

  return group;
}

void plMiniAudioSingleton::SetListenerOverrideMode(bool bEnabled)
{
  m_bListenerOverrideMode = bEnabled;
}

void plMiniAudioSingleton::SetListener(plInt32 iIndex, const plVec3& vPosition, const plVec3& vForward, const plVec3& vUp, const plVec3& vVelocity)
{
  if (m_bListenerOverrideMode)
  {
    if (iIndex != -1)
      return;

    iIndex = 0;
  }

  if (iIndex < 0 || iIndex >= m_uiNumListeners)
    return;

  const plUInt8 uiSlot = static_cast<plUInt8>(iIndex);
  ListenerSlot& slot = m_Listeners[uiSlot];
  slot.m_vPosition = vPosition;
  slot.m_vForward = vForward;
  slot.m_vUp = vUp;
  slot.m_vVelocity = vVelocity;

  const bool bWasActive = slot.m_bActive;
  slot.m_bActive = true;

  if (!m_bInitialized)
    return;

  ApplyListenerSlot(uiSlot);

  if (!bWasActive)
  {
    ma_engine_listener_set_enabled(&m_pData->m_Engine, uiSlot, MA_TRUE);
  }
}

void plMiniAudioSingleton::ReleaseListenerSlot(plUInt8 uiSlot)
{
  if (uiSlot == 0 || uiSlot >= MaxListeners)
    return;

  m_Listeners[uiSlot].m_bActive = false;

  if (m_bInitialized)
  {
    ma_engine_listener_set_enabled(&m_pData->m_Engine, uiSlot, MA_FALSE);
  }
}

void plMiniAudioSingleton::ApplyListenerSlot(plUInt8 uiSlot)
{
  const ListenerSlot& slot = m_Listeners[uiSlot];
  const plVec3 vMaUp = -slot.m_vUp; // PL and MiniAudio use different coordinate systems

  ma_engine_listener_set_position(&m_pData->m_Engine, uiSlot, slot.m_vPosition.x, slot.m_vPosition.y, slot.m_vPosition.z);
  ma_engine_listener_set_direction(&m_pData->m_Engine, uiSlot, slot.m_vForward.x, slot.m_vForward.y, slot.m_vForward.z);
  ma_engine_listener_set_world_up(&m_pData->m_Engine, uiSlot, vMaUp.x, vMaUp.y, vMaUp.z);
  ma_engine_listener_set_velocity(&m_pData->m_Engine, uiSlot, slot.m_vVelocity.x, slot.m_vVelocity.y, slot.m_vVelocity.z);
}

void plMiniAudioSingleton::ApplyListenerEnabledStates()
{
  // voices spatialize against the closest enabled slot; slot 0 is always enabled so there is one
  for (plUInt8 i = 0; i < MaxListeners; ++i)
  {
    const bool bEnabled = i == 0 || (i < m_uiNumListeners && m_Listeners[i].m_bActive);
    ma_engine_listener_set_enabled(&m_pData->m_Engine, i, bEnabled ? MA_TRUE : MA_FALSE);
  }
}
