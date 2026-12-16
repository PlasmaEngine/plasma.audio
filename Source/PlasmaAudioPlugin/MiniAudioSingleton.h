#pragma once

#include <Core/World/Declarations.h>
#include <Foundation/Configuration/Plugin.h>
#include <Foundation/Configuration/Singleton.h>
#include <Foundation/Memory/CommonAllocators.h>
#include <Foundation/Types/UniquePtr.h>
#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/Mixer/MiniAudioDspNodes.h>
#include <PlasmaAudioPlugin/Platform/AudioPlatformConfig.h>
#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>
#include <PlasmaAudioPlugin/Spatial/AudioSafetyLimiter.h>

#include <atomic>

struct plCVarEvent;
class plAudioHrtfSet;
class plAudioHrtfSpatializer;
class plAudioAmbisonicSpatializer;
class plAudioSoundFieldManager;

/// \brief Owns the miniaudio context and engine: output device selection, master volume / mute / pause,
/// legacy sound groups and the listener slots.
///
/// Voices are owned by plPlasmaAudioEventManager; this class does not play sounds itself.
/// The playback device is chosen by the PlasmaAudio.OutputDevice cvar (empty = system default).
/// When the device is lost or the cvar changes, IsDeviceReinitRequired() turns true; the middleware then
/// releases everything attached to the engine and calls ReinitDevice().
///
/// At startup the platform profile's plPlasmaAudioPlatformConfig fills the output cvars: PlasmaAudio.Backend (another
/// backend recreates the context too), PlasmaAudio.Speakers, PlasmaAudio.SampleRate, PlasmaAudio.PeriodMs,
/// PlasmaAudio.FollowDefaultDevice, and the suspend cvars PlasmaAudio.SuspendPolicy and PlasmaAudio.SuspendFadeMs.
/// Changing an output cvar re-initializes the device like a device change.
/// The mixing sample rate remains stable during recovery; a changed SampleRate takes effect after a full restart.
///
/// On Windows, every entry point that creates or queries the context, engine or device first initializes COM on the
/// calling thread (once per thread, multithreaded apartment unless the thread already has a single-threaded one) and
/// keeps it for the thread's lifetime, so Startup() and ReinitDevice() work on any thread.
class PL_PLASMAAUDIOPLUGIN_DLL plMiniAudioSingleton
{
  PL_DECLARE_SINGLETON(plMiniAudioSingleton);

public:
  /// \brief Number of miniaudio listener slots the engine is created with.
  static constexpr plUInt8 MaxListeners = 4;

  plMiniAudioSingleton();
  ~plMiniAudioSingleton();

  void Startup();
  void Shutdown();

  /// \brief The miniaudio engine, or nullptr while none is usable (startup or a device re-init failed to create even
  /// an engine without output). Callers must not touch the engine when this returns nullptr.
  ma_engine* GetEngine() { return m_bInitialized ? &m_pData->m_Engine : nullptr; }

  /// \brief Whether the engine exists. False after a failed startup. After a failed ReinitDevice() it is false until a
  /// later retry (IsDeviceReinitRequired() asks for one every few seconds) succeeds.
  bool IsEngineValid() const { return m_bInitialized; }

  /// \brief Whether the engine has to be recreated: the device stopped without us stopping it, or the
  /// requested output device changed. While no device is available the engine runs without output and this
  /// checks every few seconds whether a playback device is back. Audio thread only.
  bool IsDeviceReinitRequired();

  /// \brief Recreates the engine on the requested (or default) playback device.
  ///
  /// Every ma_sound / ma_node created on the old engine is invalid afterwards, so the caller must uninit
  /// them before this call. Legacy sound groups, master state and listener slots are restored here.
  /// Without a usable device the engine is recreated without output. Fails only when not even that engine
  /// can be created; the engine is then gone for good and GetEngine() returns nullptr.
  plResult ReinitDevice();

  /// \brief Stops mixing while the middleware saves voices and rebuilds the graph. Retains the engine clock and
  /// prevents ReinitDevice() from starting output before the voices and mixer are restored.
  void BeginDeviceRecovery();
  void EndDeviceRecovery();

  /// \brief Names of the playback devices the context currently reports.
  void GetPlaybackDeviceNames(plDynamicArray<plString>& out_names) const;

  /// \brief What the output runs on, e.g. "WASAPI · Speakers · 2 ch · 48000 Hz · 10.0 ms · Speakers (Auto: speakers
  /// form factor)".
  plString GetOutputDescription() const;

  /// \name Headphone mode
  /// PlasmaAudio.HeadphoneMode (a Save cvar; -1 = the platform profile's mode) chooses between HRTF rendering for
  /// headphones and panning for speakers. Auto asks the OS about the output device when it opens, and again when the
  /// output is rerouted. In headphone mode the output runs at 2 channels and plAudioHrtfSpatializer places every
  /// spatialized voice. A change fades the output out, re-initializes it like a device change (voices keep playing
  /// where they were) and fades back in.
  ///@{

  /// \brief The mode the player or the profile asks for.
  plAudioHeadphoneMode::Enum GetHeadphoneMode() const;

  /// \brief Sets PlasmaAudio.HeadphoneMode; the output switches within a fade.
  void SetHeadphoneMode(plAudioHeadphoneMode::Enum mode);

  /// \brief Whether the output currently renders for headphones (Auto resolved). Safe from any thread: the update thread
  /// publishes it once a rebuild of the output has finished.
  bool IsHeadphoneOutput() const { return m_bHeadphoneOutputPublished.load(std::memory_order_acquire); }

  /// \brief Why the output renders the way it does, e.g. "Auto: headset form factor". A copy, safe from any thread:
  /// published with IsHeadphoneOutput() once a rebuild of the output has finished.
  plString GetHeadphoneModeReason() const;

  /// \brief The HRTF spatializer, or null before startup. Active only while IsHeadphoneOutput().
  plAudioHrtfSpatializer* GetHrtfSpatializer() { return m_pHrtf.Borrow(); }

  ///@}

  /// \name Ambisonics
  /// On speakers, PlasmaAudio.SpatialMode (a Save cvar; -1 = the platform profile's mode) chooses miniaudio's panning or
  /// ambisonics: every spatialized voice encoded into its bus's sound field and decoded once for the layout. In headphone
  /// mode, PlasmaAudio.HrtfLowTier renders the voices below the Full cap into binaurally decoded sound fields (Ambi) or
  /// with the Lite tier. PlasmaAudio.AmbisonicOrder (1 to 3) sets the order. A change re-initializes the output within a
  /// fade, like a headphone mode switch.
  ///@{

  /// \brief The speaker mode the player or the profile asks for.
  plAudioSpatialMode::Enum GetSpatialMode() const;

  /// \brief Sets PlasmaAudio.SpatialMode; the output switches within a fade.
  void SetSpatialMode(plAudioSpatialMode::Enum mode);

  /// \brief The ambisonic order asked for (1 to 3).
  plUInt32 GetAmbisonicOrder() const;

  /// \brief Sets PlasmaAudio.AmbisonicOrder; the output switches within a fade.
  void SetAmbisonicOrder(plUInt32 uiOrder);

  /// \brief Whether voices are rendered into sound fields now: ambisonic speakers, or headphones with the Ambi tier. Any
  /// thread; it turns true only after the fields and the spatializer of the mode are in place.
  bool IsAmbisonicActive() const { return m_bAmbisonicsActive.load(std::memory_order_acquire); }

  /// \brief The sound fields of the current output, or null before startup. Prepared only while IsAmbisonicActive().
  plAudioSoundFieldManager* GetSoundFields() { return m_pSoundFields.Borrow(); }

  /// \brief The speaker-mode ambisonic spatializer, or null before startup.
  plAudioAmbisonicSpatializer* GetAmbisonicSpatializer() { return m_pAmbisonics.Borrow(); }

  ///@}

  /// \name Suspend
  /// The middleware takes the output through a suspend (see plAudioSuspendController) and applies the result here.
  ///@{

  /// \brief Sets the suspend cvars (PlasmaAudio.SuspendPolicy, PlasmaAudio.SuspendFadeMs).
  void SetSuspendPolicy(plAudioSuspendPolicy::Enum policy, plTime fade);

  /// \brief Whether PlasmaAudio.Suspend asks for a suspend.
  bool IsSuspendRequested() const;
  plAudioSuspendPolicy::Enum GetSuspendPolicy() const;
  plTime GetSuspendFade() const;

  /// \brief The gain the output plays at on top of the master volume, and whether the device runs.
  void SetSuspendOutput(float fGain, bool bDeviceRunning);

  ///@}

  /// \brief Can be called before startup to load the configuration from a different file.
  /// Otherwise will automatically be loaded at startup with the default path.
  void LoadConfiguration(plStringView sFile);

  /// \brief By default the integration will auto-detect the platform (and thus the config) to use.
  /// Calling this before startup allows to override which configuration is used.
  void SetOverridePlatform(plStringView sPlatform);

  /// \brief Called by the middleware on every audio update with the time since the previous one.
  ///
  /// Applies master volume / mute / pause. Without a playback device nothing pulls audio from the engine, so this
  /// mixes and discards delta worth of frames: the engine clock, fades and voice ends then advance as with a device.
  void UpdateSound(plTime delta);

  /// \brief Adjusts the master volume. This affects all sounds, with no exception. Value must be between 0.0f and 1.0f.
  void SetMasterChannelVolume(float fVolume);
  float GetMasterChannelVolume() const;

  /// \brief Allows to mute all sounds. Useful for when the application goes to a background state.
  void SetMasterChannelMute(bool bMute);
  bool GetMasterChannelMute() const;

  /// \brief Allows to pause all sounds. Useful for when the application goes to a background state and you want to pause all sounds,
  /// instead of mute them.
  void SetMasterChannelPaused(bool bPaused);
  bool GetMasterChannelPaused() const;

  /// \brief Specifies the volume for a sound group.
  ///
  /// This is used to control the volume of high level sound groups, such as 'Effects', 'Music', 'Ambiance or 'Speech'.
  void SetSoundGroupVolume(plStringView sGroupName, float fVolume);
  float GetSoundGroupVolume(plStringView sGroupName) const;

  struct SoundGroup
  {
    plString m_sName;
    float m_fVolume = 1.0f;
    plUniquePtr<ma_sound_group> m_pGroup;
  };

  SoundGroup& GetSoundGroup(plStringView sGroupName);

  /// \brief Default is 1, clamped to [1, MaxListeners]. Sets how many listener slots may be active (split screen game play).
  /// Slots at or above the count are disabled and ignore SetListener().
  void SetNumListeners(plUInt8 uiNumListeners);
  plUInt8 GetNumListeners() const;

  /// \brief In override mode only index -1 is accepted and drives slot 0.
  void SetListenerOverrideMode(bool bEnabled);

  /// \brief Updates listener slot iIndex. A slot takes part in spatialization (each voice uses the closest
  /// enabled slot) from its first update until ReleaseListenerSlot(); slot 0 is always enabled.
  void SetListener(plInt32 iIndex, const plVec3& vPosition, const plVec3& vForward, const plVec3& vUp, const plVec3& vVelocity);

  /// \brief Disables a listener slot until it is updated again. Slot 0 stays enabled.
  void ReleaseListenerSlot(plUInt8 uiSlot);

  /// \brief Position of listener slot 0.
  plVec3 GetListenerPosition() const { return m_Listeners[0].m_vPosition; }

  /// \brief Writes the positions of the listeners that are heard (slot 0 and every other active slot below
  /// GetNumListeners()) and returns how many were written.
  plUInt32 GetActiveListenerPositions(plArrayPtr<plVec3> out_positions) const;

  /// \brief Share of real time spent mixing (0 = idle, 1 = mixing takes as long as the audio it produces), smoothed.
  ///
  /// With a device: time spent in the device data callback divided by the duration of the frames it produced. Without
  /// one: time UpdateSound() spends mixing divided by the update delta. Any thread.
  float GetDspLoad() const { return m_fDspLoad.load(std::memory_order_relaxed); }

  /// \brief Duration of the last mix (device data callback, or the mix in UpdateSound() without a device) in
  /// microseconds. Any thread.
  float GetLastMixMicroseconds() const { return m_fLastMixMicroseconds.load(std::memory_order_relaxed); }

  /// \brief Peak of what the device plays (linear, falling off over a few callbacks); 0 without a device. Any thread.
  float GetOutputPeak() const { return m_fOutputPeak.load(std::memory_order_relaxed); }

  /// \brief The allocator the heap memory of the miniaudio context, engine, device and sounds comes from, or nullptr
  /// before Startup(). Named "PlasmaAudio/miniaudio" in the memory tracker.
  plAllocator* GetMiniAudioAllocator() { return m_pData != nullptr ? &m_pData->m_Allocator : nullptr; }

  /// \brief miniaudio allocation callbacks backed by GetMiniAudioAllocator(), or nullptr before Startup(). Nodes created
  /// with null callbacks use miniaudio's default heap instead; pass these (to init and uninit alike) to track them.
  const ma_allocation_callbacks* GetAllocationCallbacks() const { return m_pData != nullptr ? &m_pData->m_AllocationCallbacks : nullptr; }

private:
  struct ListenerSlot
  {
    plVec3 m_vPosition = plVec3::MakeZero();
    plVec3 m_vForward = plVec3(1, 0, 0);
    plVec3 m_vUp = plVec3(0, 0, 1);
    plVec3 m_vVelocity = plVec3::MakeZero();
    bool m_bActive = false; ///< received a transform since it was last released
  };

  static void DeviceNotificationCallback(const ma_device_notification* pNotification);

  /// Replaces the device's data callback (device thread): forwards to m_OriginalDataCallback and measures it.
  static void TimedDataCallback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 uiFrameCount);

  /// Folds one mix that took mixTime and produced fAudioSeconds of audio into the DSP load.
  void RecordMixTime(plTime mixTime, double fAudioSeconds);

  void OnOutputDeviceCVarChanged(const plCVarEvent& e);
  void OnOutputSettingsCVarChanged(const plCVarEvent& e);
  void OnHeadphoneCVarChanged(const plCVarEvent& e);

  /// Copies the platform profile's plPlasmaAudioPlatformConfig into the output and suspend cvars.
  void ApplyPlatformConfig();

  /// Copies the cvars a rebuild applies into m_RequestedSettings (on the thread that set them).
  void CaptureRequestedSettings();

  /// At the start of a rebuild: m_Settings = m_RequestedSettings.
  void TakeRequestedSettings();

  /// The modes and order m_Settings resolves to (as GetHeadphoneMode(), GetSpatialMode() and GetAmbisonicOrder() do for
  /// the cvars).
  plAudioHeadphoneMode::Enum GetAppliedHeadphoneMode() const;
  plAudioSpatialMode::Enum GetAppliedSpatialMode() const;
  plUInt32 GetAppliedAmbisonicOrder() const;

  /// Decides headphones or speakers for the device about to be opened (null = the default device).
  void ResolveHeadphoneMode(const ma_device_id* pDeviceId);

  /// After the engine exists: prepares and activates the HRTF spatializer in headphone mode, or the ambisonic one on
  /// speakers in ambisonic mode, and the sound fields either uses.
  void ApplyHeadphoneMode();

  /// Copies m_bHrtfActive and m_sHeadphoneReason for IsHeadphoneOutput() and GetHeadphoneModeReason(), which other
  /// threads call while the update thread rebuilds the output.
  void PublishHeadphoneState();

  /// Speakers: activates ambisonics when PlasmaAudio.SpatialMode resolves to it. Returns whether it did.
  bool ApplySpeakerAmbisonics();

  /// The HRTF set PlasmaAudio.HrtfSet or the profile names, else the built-in one; loaded once per path.
  const plAudioHrtfSet* LoadHrtfSet();

  /// Master volume, mute, suspend fade and the headphone switch fade combined.
  float GetOutputGain() const;

  /// Hands GetOutputGain() to the output: with a device the data callback ramps to it over its next buffer, without one
  /// it is the engine's volume.
  void ApplyOutputGain();

  /// Creates the context on the backend PlasmaAudio.Backend names, else the usual ones.
  plResult InitContext();
  plResult InitEngine();
  void UninitEngine();
  void ApplyListenerSlot(plUInt8 uiSlot);
  void ApplyListenerEnabledStates();

  bool m_bInitialized = false;
  bool m_bContextInitialized = false;
  bool m_bListenerOverrideMode = false;
  bool m_bEnginePaused = false;
  bool m_bHeadless = false; ///< engine runs without a playback device
  bool m_bFallbackDevice = false; ///< selected device is unavailable; retry it while playing on the default
  bool m_bDeviceRecovery = false;
  bool m_bReinitFailed = false; ///< ReinitDevice() could not create any engine; retried periodically
  bool m_bCVarHandlersRegistered = false;
  bool m_bSuspendStopped = false; ///< a suspend stopped the device
  float m_fSuspendGain = 1.0f;    ///< the suspend fade, on top of the master volume
  plUInt8 m_uiNumListeners = 1;
  ListenerSlot m_Listeners[MaxListeners];

  // headphone mode
  plUniquePtr<plAudioHrtfSpatializer> m_pHrtf;
  plUniquePtr<plAudioHrtfSet> m_pHrtfSet;
  plString m_sLoadedHrtfSet; ///< the path m_pHrtfSet was loaded for ("" = built-in)
  bool m_bHrtfSetMissing = false; ///< headphones want a measured set that did not load; UpdateSound retries
  bool m_bParametricFallback = false; ///< the parametric head stands in while m_bHrtfSetMissing
  plTime m_LastHrtfSetRetry;
  const plAudioHrtfSet* m_pPreparedHrtfSet = nullptr; ///< the set m_pHrtf was prepared from, with the rate, channels and length
  plUInt32 m_uiPreparedHrtfKey[3] = {};
  plString m_sProfileHrtfSet;
  bool m_bHeadphonesResolved = false; ///< what ResolveHeadphoneMode decided for the device being opened
  bool m_bHrtfActive = false;
  plString m_sHeadphoneReason;
  float m_fSwitchGain = 1.0f;        ///< fades the output around a headphone mode switch
  bool m_bSwitchFadingOut = false;   ///< fading out; the device change follows at 0
  bool m_bSwitchFadingIn = false;
  std::atomic<bool> m_bHeadphoneSwitchRequested = false;

  // written by the device notification callback (device thread) and the cvar handler (main thread)
  std::atomic<bool> m_bDeviceLost = false;
  std::atomic<bool> m_bDeviceRerouted = false;
  std::atomic<bool> m_bDeviceStopExpected = false;
  std::atomic<bool> m_bDeviceChangeRequested = false;
  std::atomic<bool> m_bContextChangeRequested = false; ///< PlasmaAudio.Backend changed
  plTime m_LastReinitCheck;
  ma_uint64 m_uiRecoveryFrame = 0;
  ma_uint32 m_uiRecoverySampleRate = 0;

  // written by the device thread (or UpdateSound without a device), read anywhere
  std::atomic<float> m_fDspLoad = 0.0f;
  std::atomic<float> m_fLastMixMicroseconds = 0.0f;
  std::atomic<float> m_fOutputPeak = 0.0f;
  std::atomic<bool> m_bSafetyLimiterOn = false; ///< headphone mode renders; read by the device thread
  plAudioSafetyLimiter m_SafetyLimiter;          ///< device thread; prepared before the device starts

  /// the engine's device data callback, called by TimedDataCallback; set before the device starts
  ma_device_data_proc m_OriginalDataCallback = nullptr;

  struct Data
  {
    Data();

    /// declared first so it is destroyed last: the context and engine free into it until they are uninitialized
    plProxyAllocator m_Allocator;
    ma_allocation_callbacks m_AllocationCallbacks;

    plMutex m_Mutex;

    ma_context m_Context;
    ma_engine m_Engine;
    plMaClockNode m_ClockNode;

    plHybridArray<SoundGroup, 4> m_SoundGroups;

    /// frames mixed by UpdateSound without a device: fraction carried to the next update, and the discarded output
    double m_fHeadlessFrameRemainder = 0.0;
    plDynamicArray<float> m_HeadlessScratch;

    /// copy of the PlasmaAudio.OutputDevice cvar, taken on the thread that sets the cvar
    plMutex m_OutputDeviceMutex;
    plString m_sRequestedOutputDevice;
  };

  plUniquePtr<Data> m_pData;

  // Ambisonics. Last in the class, so the members above keep the offsets the inline getters of earlier builds read.
  plUniquePtr<plAudioSoundFieldManager> m_pSoundFields;
  plUniquePtr<plAudioAmbisonicSpatializer> m_pAmbisonics;
  std::atomic<bool> m_bAmbisonicsActive = false; ///< the update thread sets it once the mode is applied; read from any thread
  plUInt32 m_uiPreparedAmbiOrder = 0;            ///< the Ambi order m_pHrtf was prepared with, next to m_uiPreparedHrtfKey

  // the output gain with a device, ramped per frame in TimedDataCallback (the engine's volume would step once per read)
  std::atomic<float> m_fDeviceGainTarget = 1.0f;   ///< written by the update thread (ApplyOutputGain)
  float m_fDeviceGain = 1.0f;                      ///< device thread: the gain at the end of the last buffer
  std::atomic<float> m_fDeviceGainRendered = 1.0f; ///< written by the device thread: the gain the last buffer ended at
  plTime m_SwitchSilentFor;                        ///< update time since the switch fade reached 0

  // m_bHrtfActive and m_sHeadphoneReason as the update thread last published them, for other threads
  std::atomic<bool> m_bHeadphoneOutputPublished = false;
  mutable plMutex m_PublishedReasonMutex;
  plString m_sHeadphoneReasonPublished; ///< guarded by m_PublishedReasonMutex

  // The settings an output rebuild applies (the cvars OnHeadphoneCVarChanged watches). The handler copies them on the
  // thread that sets a cvar, and each rebuild takes one copy when it begins (TakeRequestedSettings), so a setting
  // changed while the update thread rebuilds is applied by the next rebuild, never read half way through this one.
  struct OutputSettings
  {
    plInt32 m_iHeadphoneMode = -1;
    plInt32 m_iProfileHeadphoneMode = 0;
    plInt32 m_iSpatialMode = -1;
    plInt32 m_iProfileSpatialMode = 0;
    plInt32 m_iAmbisonicOrder = 3;
    plInt32 m_iHrtfLowTier = 0;
    plInt32 m_iSoundFieldPool = 4;
    plInt32 m_iHrtfQuality = 1;
    plInt32 m_iHrtfHeadModel = 0;
    float m_fHrtfHeadRadiusCm = 8.75f;
    plString m_sHrtfSet;
  };
  mutable plMutex m_SettingsMutex;
  OutputSettings m_RequestedSettings; ///< guarded by m_SettingsMutex; the cvars as last set
  OutputSettings m_Settings;          ///< update thread: what the output being built (or last built) applies
};
