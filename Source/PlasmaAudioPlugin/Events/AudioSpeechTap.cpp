#include <PlasmaAudioPlugin/PlasmaAudioPluginPCH.h>

#include <PlasmaAudioPlugin/Events/AudioSpeechTap.h>

plAudioSpeechTap::plAudioSpeechTap()
{
  m_bRingValid = ma_pcm_rb_init(ma_format_f32, 1, RingSamples, nullptr, nullptr, &m_Ring) == MA_SUCCESS;
}

plAudioSpeechTap::~plAudioSpeechTap()
{
  if (m_bRingValid)
  {
    ma_pcm_rb_uninit(&m_Ring);
  }
}

void plAudioSpeechTap::Write(const void* pFrames, ma_uint64 uiFrames, ma_format format, ma_uint32 uiChannels, ma_uint32 uiRate)
{
  if (!m_bRingValid || pFrames == nullptr || uiFrames == 0 || uiChannels == 0 || uiRate == 0 || (format != ma_format_f32 && format != ma_format_s16))
    return;

  // the game thread asked for a fresh start (a new voice): the resampler restarts here, on the thread that owns it
  if (m_iResetRequested.Set(0) != 0 || uiRate != m_uiRate)
  {
    m_fNext = 0.0;
    m_fLast = 0.0f;
    m_uiRate = uiRate;
  }

  const double fStep = static_cast<double>(uiRate) / SampleRate;
  const float fChannelScale = 1.0f / uiChannels;

  constexpr plUInt32 BlockSize = 256;
  float out[BlockSize];
  plUInt32 uiOut = 0;

  auto Flush = [&]()
  {
    plUInt32 uiDone = 0;
    while (uiDone < uiOut)
    {
      ma_uint32 uiSpace = uiOut - uiDone;
      void* pWrite = nullptr;
      if (ma_pcm_rb_acquire_write(&m_Ring, &uiSpace, &pWrite) != MA_SUCCESS || uiSpace == 0)
      {
        m_iDropped.Add(uiOut - uiDone);
        break;
      }

      plMemoryUtils::Copy(static_cast<float*>(pWrite), out + uiDone, uiSpace);
      ma_pcm_rb_commit_write(&m_Ring, uiSpace);
      uiDone += uiSpace;
    }
    uiOut = 0;
  };

  for (ma_uint64 i = 0; i < uiFrames; ++i)
  {
    float fSample = 0.0f;
    if (format == ma_format_f32)
    {
      const float* pIn = static_cast<const float*>(pFrames) + i * uiChannels;
      for (ma_uint32 c = 0; c < uiChannels; ++c)
        fSample += pIn[c];
    }
    else
    {
      const ma_int16* pIn = static_cast<const ma_int16*>(pFrames) + i * uiChannels;
      for (ma_uint32 c = 0; c < uiChannels; ++c)
        fSample += pIn[c] * (1.0f / 32768.0f);
    }
    fSample *= fChannelScale;

    // linear interpolation between the previous sample (position i - 1) and this one (position i)
    const double fPosition = static_cast<double>(i);
    while (m_fNext <= fPosition)
    {
      const float fFraction = static_cast<float>(m_fNext - (fPosition - 1.0));
      out[uiOut++] = plMath::Lerp(m_fLast, fSample, plMath::Clamp(fFraction, 0.0f, 1.0f));
      m_fNext += fStep;

      if (uiOut == BlockSize)
        Flush();
    }

    m_fLast = fSample;
  }

  Flush();
  m_fNext -= static_cast<double>(uiFrames);
}

plUInt32 plAudioSpeechTap::Read(plArrayPtr<float> out_samples)
{
  if (!m_bRingValid)
    return 0;

  plUInt32 uiDone = 0;
  while (uiDone < out_samples.GetCount())
  {
    ma_uint32 uiAvailable = out_samples.GetCount() - uiDone;
    void* pRead = nullptr;
    if (ma_pcm_rb_acquire_read(&m_Ring, &uiAvailable, &pRead) != MA_SUCCESS || uiAvailable == 0)
      break;

    plMemoryUtils::Copy(out_samples.GetPtr() + uiDone, static_cast<const float*>(pRead), uiAvailable);
    ma_pcm_rb_commit_read(&m_Ring, uiAvailable);
    uiDone += uiAvailable;
  }

  return uiDone;
}

void plAudioSpeechTap::Reset()
{
  // drain on the reading side; the writer restarts its resampler on its next write
  float scratch[256];
  while (Read(plMakeArrayPtr(scratch, 256)) > 0)
  {
  }

  m_iResetRequested = 1;
  m_iDropped = 0;
}

PL_STATICLINK_FILE(PlasmaAudioPlugin, PlasmaAudioPlugin_Events_AudioSpeechTap);
