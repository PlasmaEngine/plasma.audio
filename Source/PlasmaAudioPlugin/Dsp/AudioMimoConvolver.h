#pragma once

#include <PlasmaAudioPlugin/Dsp/AudioFft.h>

/// \brief Convolves several inputs with one filter per input and output and sums them per output: uniformly partitioned
/// overlap-save, accumulated in the frequency domain.
///
/// Each input is transformed once per block and each output transformed back once, so the cost of a block is
/// inputs + outputs FFTs plus inputs * outputs * partitions spectrum products. The ambisonic binaural decoder uses it
/// with 4 to 16 inputs and 2 outputs.
///
/// Configure() and SetFilters() allocate; processing does not. Process() buffers whole blocks and so adds one block of
/// latency; ProcessBlock() has none but takes exactly one block.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioMimoConvolver
{
public:
  static constexpr plUInt32 MaxInputs = 16;
  static constexpr plUInt32 MaxOutputs = 2;

  plAudioMimoConvolver();
  ~plAudioMimoConvolver();

  plAudioMimoConvolver(const plAudioMimoConvolver&) = delete;
  plAudioMimoConvolver& operator=(const plAudioMimoConvolver&) = delete;

  /// \brief Prepares uiInputs x uiOutputs filters of up to uiMaxFilterLength taps, processed in blocks of uiBlockSize
  /// (a multiple of 16). Clears all state and filters.
  plResult Configure(plUInt32 uiBlockSize, plUInt32 uiMaxFilterLength, plUInt32 uiInputs, plUInt32 uiOutputs);

  bool IsConfigured() const { return m_uiBlockSize != 0; }
  plUInt32 GetBlockSize() const { return m_uiBlockSize; }
  plUInt32 GetNumInputs() const { return m_uiNumInputs; }
  plUInt32 GetNumOutputs() const { return m_uiNumOutputs; }

  /// \brief Sets the filters, pFilters[input * outputs + output] with uiLength taps each (cut to the configured length).
  /// Meant for setup: the new filters apply from the next block without a crossfade.
  void SetFilters(const float* const* pFilters, plUInt32 uiLength);

  /// \brief One block: pInterleaved holds GetBlockSize() frames of GetNumInputs() channels; each pOutputs[o] receives
  /// GetBlockSize() samples.
  void ProcessBlock(const float* pInterleaved, float* const* pOutputs);

  /// \brief Any number of frames, one block of latency: the outputs of a frame come GetBlockSize() frames later.
  void Process(const float* pInterleaved, float* const* pOutputs, plUInt32 uiFrames);

  /// \brief Clears the signal state; the filters stay.
  void Reset();

private:
  float* GetFilterSpectrum(plUInt32 uiInput, plUInt32 uiOutput, plUInt32 uiPartition);

  plAudioFft m_Fft;
  plUInt32 m_uiBlockSize = 0;
  plUInt32 m_uiFftSize = 0;
  plUInt32 m_uiNumPartitions = 0;
  plUInt32 m_uiNumInputs = 0;
  plUInt32 m_uiNumOutputs = 0;

  plAudioFftBuffer m_FilterSpectra; ///< [inputs][outputs][partitions][fft size]
  plAudioFftBuffer m_InputSpectra;  ///< [inputs][partitions][fft size], a ring over the partitions
  plAudioFftBuffer m_InputWindows;  ///< [inputs][fft size]: previous block | current block
  plAudioFftBuffer m_Accumulator;   ///< fft size
  plUInt32 m_uiNewest = 0;

  plAudioFftBuffer m_InFifo;  ///< Process(): [block][inputs] interleaved frames being collected
  plAudioFftBuffer m_OutFifo; ///< Process(): [outputs][block] of the last processed block
  plUInt32 m_uiFifoPos = 0;
};
