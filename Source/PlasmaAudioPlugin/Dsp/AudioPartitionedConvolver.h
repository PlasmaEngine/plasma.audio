#pragma once

#include <PlasmaAudioPlugin/Dsp/AudioFft.h>

#include <Foundation/Containers/HybridArray.h>

/// \brief Convolves one input signal with one impulse response per output (uniform partitioned overlap-save).
///
/// The impulse responses are cut into partitions of the block size and transformed once. Each input block is transformed
/// once and multiplied with every partition of every output, so extra outputs that share the input (the left and right
/// ear of an HRTF) cost one spectrum product per partition and one inverse transform, not a second forward transform.
///
/// ProcessBlock() works on whole blocks with no added latency. Process() takes any number of frames and buffers them
/// into blocks, which delays the output by exactly GetLatencyInFrames() (the block size).
///
/// SetImpulseResponses() can crossfade: the next block is filtered with both the old and the new responses from the same
/// input history and faded from one to the other, so a response that changes every block (a moving HRTF source) does not
/// click. Without a crossfade the change is immediate, with a tail of the old response still ringing out of the overlap.
///
/// Configure() allocates. Nothing else does, so everything except Configure() is safe on the audio thread. One instance
/// is not thread-safe: set the responses on the thread that processes.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioPartitionedConvolver
{
public:
  static constexpr plUInt32 MaxOutputs = 8;

  plAudioPartitionedConvolver();
  ~plAudioPartitionedConvolver();

  plAudioPartitionedConvolver(const plAudioPartitionedConvolver&) = delete;
  plAudioPartitionedConvolver& operator=(const plAudioPartitionedConvolver&) = delete;

  /// \brief Sets the shape. The block size must be a multiple of 16 for which plAudioFft supports twice the size (16, 32,
  /// 64, 128, 256, ...). Responses longer than uiMaxResponseLength are cut. The responses start as silence.
  plResult Configure(plUInt32 uiBlockSize, plUInt32 uiMaxResponseLength, plUInt32 uiNumOutputs);

  bool IsConfigured() const { return m_uiBlockSize != 0; }
  plUInt32 GetBlockSize() const { return m_uiBlockSize; }
  plUInt32 GetNumOutputs() const { return m_uiNumOutputs; }
  plUInt32 GetNumPartitions() const { return m_uiNumPartitions; }
  plUInt32 GetMaxResponseLength() const { return m_uiNumPartitions * m_uiBlockSize; }

  /// \brief The delay Process() adds: one block. ProcessBlock() adds none.
  plUInt32 GetLatencyInFrames() const { return m_uiBlockSize; }

  /// \brief Replaces the response of every output. pResponses holds GetNumOutputs() pointers to uiLength samples each.
  ///
  /// With bCrossfade the next processed block fades from the old to the new responses; calling this again before that
  /// block replaces the pending responses and still fades from the ones that were last heard.
  void SetImpulseResponses(const float* const* pResponses, plUInt32 uiLength, bool bCrossfade);

  /// \brief Convolves exactly GetBlockSize() frames of pInput into GetBlockSize() frames of each pOutputs[i].
  void ProcessBlock(const float* pInput, float* const* pOutputs);

  /// \brief Convolves uiFrames frames of any count, GetLatencyInFrames() late. pInput may be one of pOutputs.
  void Process(const float* pInput, float* const* pOutputs, plUInt32 uiFrames);

  /// \brief Clears the input history and the buffered frames, so the next output starts from silence. Keeps the
  /// responses.
  void Reset();

private:
  float* GetResponseSpectrum(plUInt32 uiSet, plUInt32 uiOutput, plUInt32 uiPartition);
  void ConvolveSet(plUInt32 uiSet, plUInt32 uiOutput, float* pTimeOut);

  plAudioFft m_Fft;

  plUInt32 m_uiBlockSize = 0;
  plUInt32 m_uiFftSize = 0;
  plUInt32 m_uiNumPartitions = 0;
  plUInt32 m_uiNumOutputs = 0;

  plAudioFftBuffer m_ResponseSpectra; ///< [2 sets][outputs][partitions][fft size]
  plUInt32 m_uiActiveSet = 0;
  bool m_bCrossfadePending = false;

  plAudioFftBuffer m_InputSpectra; ///< ring of the last m_uiNumPartitions input block spectra
  plUInt32 m_uiNewestInput = 0;    ///< ring index of the newest input spectrum

  plAudioFftBuffer m_InputWindow; ///< [previous block | current block], the overlap-save input
  plAudioFftBuffer m_Scratch;     ///< accumulator spectrum, then time signal
  plAudioFftBuffer m_Scratch2;    ///< second time signal while crossfading

  plAudioFftBuffer m_InFifo;  ///< Process(): input frames of the block being collected
  plAudioFftBuffer m_OutFifo; ///< Process(): [outputs][block] output of the last processed block
  plUInt32 m_uiFifoPos = 0;
};
