#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/Platform/AudioHeadphoneDetect.h>

#if PL_ENABLED(PL_PLATFORM_WINDOWS_DESKTOP)
#  include <Foundation/Basics/Platform/Win/IncludeWindows.h>
#  include <mmdeviceapi.h>
#  include <propidl.h>
#  include <spatialaudioclient.h>
#  pragma comment(lib, "ole32.lib")

namespace
{
  // PKEY_AudioEndpoint_FormFactor, declared here so no translation unit has to define the mmdeviceapi GUIDs
  constexpr PROPERTYKEY s_FormFactorKey = {{0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 0};

  template <typename T>
  struct ComPtr
  {
    T* m_p = nullptr;
    ~ComPtr()
    {
      if (m_p != nullptr)
        m_p->Release();
    }
  };

  plAudioHeadphoneDetection DetectWasapi(const wchar_t* szEndpointId)
  {
    plAudioHeadphoneDetection result;

    ComPtr<IMMDeviceEnumerator> pEnumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&pEnumerator.m_p))))
    {
      result.m_sReason = "endpoint not readable";
      return result;
    }

    ComPtr<IMMDevice> pDevice;
    const HRESULT hrDevice = szEndpointId != nullptr ? pEnumerator.m_p->GetDevice(szEndpointId, &pDevice.m_p) : pEnumerator.m_p->GetDefaultAudioEndpoint(eRender, eConsole, &pDevice.m_p);
    if (FAILED(hrDevice))
    {
      result.m_sReason = "endpoint not found";
      return result;
    }

    ComPtr<IPropertyStore> pProperties;
    if (SUCCEEDED(pDevice.m_p->OpenPropertyStore(STGM_READ, &pProperties.m_p)))
    {
      PROPVARIANT value;
      PropVariantInit(&value);
      if (SUCCEEDED(pProperties.m_p->GetValue(s_FormFactorKey, &value)) && value.vt == VT_UI4)
      {
        switch (static_cast<EndpointFormFactor>(value.ulVal))
        {
          case Headphones:
            result.m_eKind = plAudioHeadphoneDetection::Kind::Headphones;
            result.m_sReason = "headphones form factor";
            break;
          case Headset:
            result.m_eKind = plAudioHeadphoneDetection::Kind::Headphones;
            result.m_sReason = "headset form factor";
            break;
          case Speakers:
            result.m_eKind = plAudioHeadphoneDetection::Kind::Speakers;
            result.m_sReason = "speakers form factor";
            break;
          case DigitalAudioDisplayDevice:
            result.m_eKind = plAudioHeadphoneDetection::Kind::Speakers;
            result.m_sReason = "display form factor";
            break;
          default:
            result.m_eKind = plAudioHeadphoneDetection::Kind::Speakers;
            result.m_sReason = "other form factor";
            break;
        }
      }
      PropVariantClear(&value);
    }

    // spatial sound on the endpoint: dynamic objects are only offered while a spatial sound format is selected
    ComPtr<ISpatialAudioClient> pSpatial;
    if (SUCCEEDED(pDevice.m_p->Activate(__uuidof(ISpatialAudioClient), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(&pSpatial.m_p))))
    {
      UINT32 uiObjects = 0;
      if (SUCCEEDED(pSpatial.m_p->GetMaxDynamicObjectCount(&uiObjects)) && uiObjects > 0)
        result.m_bOsSpatialSound = true;
    }

    if (result.m_sReason.IsEmpty())
      result.m_sReason = "no form factor";

    return result;
  }
} // namespace
#endif

#if PL_ENABLED(PL_PLATFORM_ANDROID)
#  include <Foundation/Basics/Platform/Android/AndroidJni.h>

namespace
{
  plAudioHeadphoneDetection DetectAndroid()
  {
    plAudioHeadphoneDetection result;
    result.m_eKind = plAudioHeadphoneDetection::Kind::Speakers;
    result.m_sReason = "no headset connected";

    plJniAttachment attachment;
    JNIEnv* pEnv = plJniAttachment::GetEnv();
    plJniObject activity = plJniAttachment::GetActivity();
    if (pEnv == nullptr || activity.GetHandle() == nullptr)
    {
      result.m_eKind = plAudioHeadphoneDetection::Kind::Unknown;
      result.m_sReason = "no activity";
      return result;
    }

    auto Failed = [pEnv]() -> bool
    {
      if (!pEnv->ExceptionCheck())
        return false;
      pEnv->ExceptionClear();
      return true;
    };

    jclass contextClass = pEnv->FindClass("android/content/Context");
    jclass managerClass = pEnv->FindClass("android/media/AudioManager");
    jclass deviceClass = pEnv->FindClass("android/media/AudioDeviceInfo");
    if (Failed() || contextClass == nullptr || managerClass == nullptr || deviceClass == nullptr)
    {
      result.m_eKind = plAudioHeadphoneDetection::Kind::Unknown;
      result.m_sReason = "audio manager not available";
      return result;
    }

    jfieldID serviceField = pEnv->GetStaticFieldID(contextClass, "AUDIO_SERVICE", "Ljava/lang/String;");
    jobject serviceName = serviceField != nullptr ? pEnv->GetStaticObjectField(contextClass, serviceField) : nullptr;
    jmethodID getSystemService = pEnv->GetMethodID(contextClass, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    jobject manager = (serviceName != nullptr && getSystemService != nullptr) ? pEnv->CallObjectMethod(activity.GetHandle(), getSystemService, serviceName) : nullptr;
    jmethodID getDevices = pEnv->GetMethodID(managerClass, "getDevices", "(I)[Landroid/media/AudioDeviceInfo;");
    jmethodID getType = pEnv->GetMethodID(deviceClass, "getType", "()I");

    if (Failed() || manager == nullptr || getDevices == nullptr || getType == nullptr)
    {
      result.m_eKind = plAudioHeadphoneDetection::Kind::Unknown;
      result.m_sReason = "audio devices not readable";
      return result;
    }

    constexpr jint GetDevicesOutputs = 2;
    jobjectArray devices = static_cast<jobjectArray>(pEnv->CallObjectMethod(manager, getDevices, GetDevicesOutputs));
    const jsize uiCount = (!Failed() && devices != nullptr) ? pEnv->GetArrayLength(devices) : 0;

    for (jsize i = 0; i < uiCount; ++i)
    {
      jobject device = pEnv->GetObjectArrayElement(devices, i);
      const jint iType = device != nullptr ? pEnv->CallIntMethod(device, getType) : 0;
      if (device != nullptr)
        pEnv->DeleteLocalRef(device);
      if (Failed())
        continue;

      // AudioDeviceInfo: WIRED_HEADSET 3, WIRED_HEADPHONES 4, BLUETOOTH_A2DP 8, USB_HEADSET 22, BLE_HEADSET 26
      const char* szReason = nullptr;
      switch (iType)
      {
        case 3: szReason = "wired headset"; break;
        case 4: szReason = "wired headphones"; break;
        case 8: szReason = "Bluetooth headphones"; break;
        case 22: szReason = "USB headset"; break;
        case 26: szReason = "Bluetooth LE headset"; break;
        default: break;
      }

      if (szReason != nullptr)
      {
        result.m_eKind = plAudioHeadphoneDetection::Kind::Headphones;
        result.m_sReason = szReason;
        break;
      }
    }

    return result;
  }
} // namespace
#endif

#if PL_ENABLED(PL_PLATFORM_OSX)
#  include <CoreAudio/CoreAudio.h>
#  include <dlfcn.h>

namespace
{
  /// Core Audio, loaded at run time as miniaudio loads it, so the plugin needs no framework to link.
  struct CoreAudioFunctions
  {
    using GetDataSize = OSStatus (*)(AudioObjectID, const AudioObjectPropertyAddress*, UInt32, const void*, UInt32*);
    using GetData = OSStatus (*)(AudioObjectID, const AudioObjectPropertyAddress*, UInt32, const void*, UInt32*, void*);
    using CFStringGetCStringFn = Boolean (*)(CFStringRef, char*, CFIndex, CFStringEncoding);
    using CFStringCreateWithCStringFn = CFStringRef (*)(CFAllocatorRef, const char*, CFStringEncoding);
    using CFReleaseFn = void (*)(CFTypeRef);

    GetDataSize m_GetDataSize = nullptr;
    GetData m_GetData = nullptr;
    CFStringGetCStringFn m_CFStringGetCString = nullptr;
    CFStringCreateWithCStringFn m_CFStringCreateWithCString = nullptr;
    CFReleaseFn m_CFRelease = nullptr;

    bool Load()
    {
      // loaded once and kept, like miniaudio keeps its Core Audio handles
      static void* s_pCoreAudio = dlopen("/System/Library/Frameworks/CoreAudio.framework/CoreAudio", RTLD_NOW | RTLD_LOCAL);
      static void* s_pCoreFoundation = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_NOW | RTLD_LOCAL);
      if (s_pCoreAudio == nullptr || s_pCoreFoundation == nullptr)
        return false;

      m_GetDataSize = reinterpret_cast<GetDataSize>(dlsym(s_pCoreAudio, "AudioObjectGetPropertyDataSize"));
      m_GetData = reinterpret_cast<GetData>(dlsym(s_pCoreAudio, "AudioObjectGetPropertyData"));
      m_CFStringGetCString = reinterpret_cast<CFStringGetCStringFn>(dlsym(s_pCoreFoundation, "CFStringGetCString"));
      m_CFStringCreateWithCString = reinterpret_cast<CFStringCreateWithCStringFn>(dlsym(s_pCoreFoundation, "CFStringCreateWithCString"));
      m_CFRelease = reinterpret_cast<CFReleaseFn>(dlsym(s_pCoreFoundation, "CFRelease"));
      return m_GetDataSize != nullptr && m_GetData != nullptr && m_CFStringGetCString != nullptr && m_CFStringCreateWithCString != nullptr && m_CFRelease != nullptr;
    }

    template <typename T>
    bool Get(AudioObjectID object, AudioObjectPropertySelector selector, AudioObjectPropertyScope scope, T& out_value) const
    {
      // element 0 is the main element (kAudioObjectPropertyElementMain, kAudioObjectPropertyElementMaster in older SDKs)
      const AudioObjectPropertyAddress address = {selector, scope, 0};
      UInt32 uiSize = sizeof(T);
      return m_GetData(object, &address, 0, nullptr, &uiSize, &out_value) == noErr && uiSize == sizeof(T);
    }
  };

  /// The output's data source (headphone jack or internal speakers) and transport. Unknown for a device that has
  /// neither answer (Bluetooth, USB): out_sName then holds its name for DetectByName().
  plAudioHeadphoneDetection DetectCoreAudio(const char* szDeviceUid, plString& out_sName)
  {
    constexpr UInt32 DataSourceHeadphones = 0x6864706E;      // 'hdpn'
    constexpr UInt32 DataSourceInternalSpeakers = 0x6973706B; // 'ispk'

    plAudioHeadphoneDetection result;

    CoreAudioFunctions ca;
    if (!ca.Load())
    {
      result.m_sReason = "Core Audio not loadable";
      return result;
    }

    // the device: miniaudio's id is the device UID; none is the system's default output
    AudioObjectID device = kAudioObjectUnknown;
    if (szDeviceUid != nullptr && szDeviceUid[0] != '\0')
    {
      CFStringRef uid = ca.m_CFStringCreateWithCString(nullptr, szDeviceUid, kCFStringEncodingUTF8);
      if (uid != nullptr)
      {
        AudioValueTranslation translation = {&uid, sizeof(uid), &device, sizeof(device)};
        const AudioObjectPropertyAddress address = {kAudioHardwarePropertyDeviceForUID, kAudioObjectPropertyScopeGlobal, 0};
        UInt32 uiSize = sizeof(translation);
        ca.m_GetData(kAudioObjectSystemObject, &address, 0, nullptr, &uiSize, &translation);
        ca.m_CFRelease(uid);
      }
    }
    if (device == kAudioObjectUnknown)
      ca.Get(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, device);

    if (device == kAudioObjectUnknown)
    {
      result.m_sReason = "no output device";
      return result;
    }

    // the built-in output says which jack it plays on
    UInt32 uiSource = 0;
    if (ca.Get(device, kAudioDevicePropertyDataSource, kAudioDevicePropertyScopeOutput, uiSource))
    {
      if (uiSource == DataSourceHeadphones)
      {
        result.m_eKind = plAudioHeadphoneDetection::Kind::Headphones;
        result.m_sReason = "headphone jack";
        return result;
      }
      if (uiSource == DataSourceInternalSpeakers)
      {
        result.m_eKind = plAudioHeadphoneDetection::Kind::Speakers;
        result.m_sReason = "internal speakers";
        return result;
      }
    }

    // Bluetooth and USB devices have no data source: their transport and name decide (below)
    UInt32 uiTransport = 0;
    if (ca.Get(device, kAudioDevicePropertyTransportType, kAudioObjectPropertyScopeGlobal, uiTransport))
    {
      if (uiTransport == kAudioDeviceTransportTypeHDMI || uiTransport == kAudioDeviceTransportTypeDisplayPort || uiTransport == kAudioDeviceTransportTypeAirPlay)
      {
        result.m_eKind = plAudioHeadphoneDetection::Kind::Speakers;
        result.m_sReason = "display or AirPlay output";
        return result;
      }
    }

    CFStringRef name = nullptr;
    if (ca.Get(device, kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, name) && name != nullptr)
    {
      char szName[256] = {};
      ca.m_CFStringGetCString(name, szName, sizeof(szName), kCFStringEncodingUTF8);
      ca.m_CFRelease(name);
      out_sName = szName;
    }

    // macOS spatializes AirPods only for apps that opt in to its spatial audio, which plasma.audio does not
    return result;
  }
} // namespace
#endif

#if !PL_ENABLED(PL_PLATFORM_WINDOWS_DESKTOP) && !PL_ENABLED(PL_PLATFORM_ANDROID)
namespace
{
  /// Device names and ids that say headphones: USB and Bluetooth headsets, AirPods and earbuds, and PulseAudio or
  /// PipeWire sinks of a headset profile ("headset-head-unit", "handsfree"). Case-insensitive. A Bluetooth A2DP sink alone
  /// is not enough: speakers use it too.
  bool NameSaysHeadphones(plStringView sText)
  {
    for (const char* szWord : {"headphone", "headset", "earphone", "earbud", "airpods", "buds", "handsfree"})
    {
      if (sText.FindSubString_NoCase(szWord) != nullptr)
        return true;
    }
    return false;
  }

  /// The best effort where the OS reports no form factor: the device's name and id.
  void DetectByName(ma_context* pContext, const ma_device_id* pDeviceId, plStringView sKnownName, plAudioHeadphoneDetection& inout_result)
  {
    plStringBuilder sText = sKnownName;

    ma_device_info info;
    if (ma_context_get_device_info(pContext, ma_device_type_playback, pDeviceId, &info) == MA_SUCCESS)
    {
      sText.Append(" ", info.name);
#  if PL_ENABLED(PL_PLATFORM_LINUX)
      // PulseAudio: the sink name, e.g. "bluez_output.XX.a2dp-sink" or "alsa_output.usb-..._Headset-00.analog-stereo"
      if (pContext->backend == ma_backend_pulseaudio)
        sText.Append(" ", info.id.pulse);
#  endif
    }

    if (NameSaysHeadphones(sText))
    {
      inout_result.m_eKind = plAudioHeadphoneDetection::Kind::Headphones;
      plStringBuilder sReason;
      sReason.SetFormat("device name '{}'", plStringView(info.name).IsEmpty() ? sKnownName : plStringView(info.name));
      inout_result.m_sReason = sReason;
    }
    else if (inout_result.m_eKind == plAudioHeadphoneDetection::Kind::Unknown)
    {
      inout_result.m_sReason = "the device does not say it is headphones";
    }
  }
} // namespace
#endif

plAudioHeadphoneDetection plAudioHeadphoneDetection::Detect(ma_context* pContext, const ma_device_id* pDeviceId)
{
  plAudioHeadphoneDetection result;

  if (pContext == nullptr)
  {
    result.m_sReason = "no audio context";
    return result;
  }

#if PL_ENABLED(PL_PLATFORM_WINDOWS_DESKTOP)
  if (pContext->backend == ma_backend_wasapi)
    return DetectWasapi(pDeviceId != nullptr ? reinterpret_cast<const wchar_t*>(pDeviceId->wasapi) : nullptr);

  result.m_sReason = "backend reports no form factor";
  return result;
#elif PL_ENABLED(PL_PLATFORM_ANDROID)
  PL_IGNORE_UNUSED(pDeviceId);
  return DetectAndroid();
#elif PL_ENABLED(PL_PLATFORM_OSX)
  if (pContext->backend == ma_backend_coreaudio)
  {
    plString sName;
    result = DetectCoreAudio(pDeviceId != nullptr ? pDeviceId->coreaudio : nullptr, sName);
    if (result.m_eKind != Kind::Unknown)
      return result;

    // a Bluetooth or USB device without a data source: its name decides
    DetectByName(pContext, pDeviceId, sName, result);
    return result;
  }

  DetectByName(pContext, pDeviceId, {}, result);
  return result;
#else
  // Linux (PulseAudio, PipeWire, ALSA) and the rest: the device's name, the best the backends offer
  DetectByName(pContext, pDeviceId, {}, result);
  return result;
#endif
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Platform_AudioHeadphoneDetect);
