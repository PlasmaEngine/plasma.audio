#pragma once

#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

#include <Foundation/Threading/AtomicInteger.h>
#include <MiniAudio/miniaudio.h>

/// \brief A live tap of one dialogue voice for lip-sync (plAudioSpeechProvider::SetSpeechTap): the voice's data source
/// writes the frames it reads into it on the device thread, mono at 16 kHz, before any spatialisation; the game thread
/// reads them out.
///
/// The ring is single-producer, single-consumer and lock-free, so the device thread never waits. When the game thread
/// does not read for a while, the newest samples that do not fit are dropped. A tap is never freed while the engine
/// runs: a released one waits a while before it is bound again (plPlasmaAudioMiddleware::SpeechTapReuseDelay), so a
/// device-thread write that raced the release lands in a tap nobody reads.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioSpeechTap
{
  PL_DISALLOW_COPY_AND_ASSIGN(plAudioSpeechTap);

public:
  static constexpr plUInt32 SampleRate = 16000;
  static constexpr plUInt32 RingSamples = SampleRate / 2; ///< half a second

  plAudioSpeechTap();
  ~plAudioSpeechTap();

  /// \brief Device thread: adds interleaved frames of the voice (f32 or s16) at uiRate.
  void Write(const void* pFrames, ma_uint64 uiFrames, ma_format format, ma_uint32 uiChannels, ma_uint32 uiRate);

  /// \brief Game thread: takes up to out_samples.GetCount() samples, returns how many.
  plUInt32 Read(plArrayPtr<float> out_samples);

  /// \brief Game thread, while no voice writes: empties the ring and restarts the resampler.
  void Reset();

  /// \brief Samples the device thread dropped because the ring was full.
  plInt64 GetDroppedSamples() const { return m_iDropped; }

private:
  ma_pcm_rb m_Ring = {};
  bool m_bRingValid = false;

  /// \name Device thread
  ///@{
  double m_fNext = 0.0;  ///< position of the next output sample, in input samples from the first sample of the block
  float m_fLast = 0.0f;  ///< the last input sample of the previous block
  ma_uint32 m_uiRate = 0;
  ///@}

  plAtomicInteger64 m_iDropped;
  plAtomicInteger32 m_iResetRequested;
};
