#pragma once

#include <Foundation/Threading/AtomicInteger.h>
#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/PlasmaAudioPluginDLL.h>

/// \brief The three-band filter computed occlusion and obstruction render through (PLASM-117).
///
/// One gain per band in dB: below 800 Hz, 800 Hz to 8 kHz and above 8 kHz, read at the band centres 400 Hz, 2.5 kHz and
/// 15 kHz. The node is a broadband gain, a low shelf at 800 Hz and a high shelf at 8 kHz, identical on every channel; the
/// shelf gains are solved so the response at the three centres is the requested one.
///
/// The writer stores target gains; the device thread moves toward them in dB per 32-frame step, with the attack time
/// when a band gets quieter and the release time when it opens up (each the time to cover 90 % of a change). The
/// broadband gain is interpolated per sample, the shelves step per 32 frames. During a glide the shelves come from a
/// linear solve (a fraction of a dB off); once the bands reach their targets the exact solve replaces it. While every
/// band is at 0 dB the input passes through unchanged and the filter state is cleared, so an open voice is bit-exact
/// and costs a copy.
struct plMaAcousticFilterNode
{
  static constexpr plUInt32 MaxChannels = 8;
  static constexpr plUInt32 StepFrames = 32;
  static constexpr plUInt32 BandCount = 3;

  struct Biquad
  {
    float m_fB0 = 1.0f;
    float m_fB1 = 0.0f;
    float m_fB2 = 0.0f;
    float m_fA1 = 0.0f;
    float m_fA2 = 0.0f;
  };

  /// What depends only on the sample rate, computed at init.
  struct Geometry
  {
    float m_fLowCos = 1.0f, m_fLowSin = 0.0f;   ///< of the low shelf's angular frequency
    float m_fHighCos = 1.0f, m_fHighSin = 0.0f; ///< of the high shelf's angular frequency
    float m_fCenter[BandCount][4] = {};         ///< cos w, sin w, cos 2w, sin 2w at each band centre
    float m_fLowShare[BandCount] = {};          ///< the share of the low shelf's gain at each centre
    float m_fHighShare[BandCount] = {};         ///< the share of the high shelf's gain at each centre
  };

  ma_node_base m_Base; // must be first
  plUInt32 m_uiChannels = 0;
  plUInt32 m_uiSampleRate = 48000;
  bool m_bValid = false;

  // written by the audio thread, read once per processed chunk by the device thread; float bits, so voices stay copyable
  plAtomicInteger32 m_iTargetDbBits[BandCount];
  plAtomicInteger32 m_iAttackMsBits;
  plAtomicInteger32 m_iReleaseMsBits;

  Geometry m_Geometry;

  // device thread
  float m_fCurrentDb[BandCount] = {0.0f, 0.0f, 0.0f};
  float m_fGain = 1.0f; ///< the broadband gain at the end of the last step
  Biquad m_LowShelf;
  Biquad m_HighShelf;
  float m_LowState[MaxChannels][2] = {};
  float m_HighState[MaxChannels][2] = {};
};

namespace plMiniAudioDsp
{
  /// \brief Initializes the node at the band gains, without a transition: a voice that starts behind a wall is filtered
  /// from its first sample. The engine's channel count must be at most plMaAcousticFilterNode::MaxChannels.
  PL_PLASMAAUDIOPLUGIN_DLL plResult InitAcousticFilterNode(ma_engine* pEngine, plMaAcousticFilterNode* pNode, const float* pBandDb, const ma_allocation_callbacks* pCallbacks);
  PL_PLASMAAUDIOPLUGIN_DLL void UninitAcousticFilterNode(plMaAcousticFilterNode* pNode, const ma_allocation_callbacks* pCallbacks);

  /// \brief The band gains (dB, 0 or below) the node moves toward, and the transition times in milliseconds.
  PL_PLASMAAUDIOPLUGIN_DLL void SetAcousticFilter(plMaAcousticFilterNode* pNode, const float* pBandDb, float fAttackMs, float fReleaseMs);

  /// \brief The response in dB the node has at a frequency when it sits at the band gains. For tests and the profiler.
  PL_PLASMAAUDIOPLUGIN_DLL float GetAcousticFilterResponseDb(const float* pBandDb, float fFrequency, plUInt32 uiSampleRate);
} // namespace plMiniAudioDsp
