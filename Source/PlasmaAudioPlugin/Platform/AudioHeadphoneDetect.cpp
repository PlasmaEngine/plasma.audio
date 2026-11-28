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
#else
  PL_IGNORE_UNUSED(pDeviceId);
  result.m_sReason = "not detected on this platform";
  return result;
#endif
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Platform_AudioHeadphoneDetect);
