#pragma once

#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/Dsp/AudioFft.h>
#include <PlasmaAudioPlugin/Dsp/AudioPartitionedConvolver.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonics.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfSet.h>

#include <atomic>

/// \brief How a voice is rendered for headphones.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioHrtfTier
{
  using StorageType = plUInt8;

  enum Enum : plUInt8
  {
    Full, ///< the blended HRIR pair of its direction plus the interaural delay: front, back and height can be heard
    Lite, ///< the interaural delay plus a head-shadow filter on the far ear; left and right only, about a biquad's cost
    Pan,  ///< equal-power stereo panning
    Ambi, ///< encoded into the bus's ambisonic sound field, which one binaural decode renders for all such voices

    Default = Full
  };

  static const char* GetName(Enum tier);
};

/// \brief The node a voice plays through while the HRTF spatializer is active: mono in (the voice is downmixed), the
/// binaural pair out on channels 0 and 1.
///
/// The update thread writes the direction, distance, spread and tier through atomics; the device thread picks them up
/// at the next chunk. All tiers share one latency (the convolver's block plus one frame for the delay interpolation),
/// so a tier change crossfades over FadeFrames without a jump in time. Switching to Full feeds the convolver for two
/// blocks before the fade starts, so the response has its history. A new direction for Full crossfades the old and the
/// new responses over one block (plAudioPartitionedConvolver); the interaural delays follow at a limited rate.
///
/// The spread blends the point source into two decorrelated copies of the voice (allpass chains), heard everywhere at
/// 360 degrees.
///
/// Ambi tier: a node prepared with an ambisonic order has a second output with that order's channels, which the
/// spatializer connects to its bus's binaural sound field while the voice is at Ambi. The tier encodes the voice there
/// (its spread as order weights) instead of rendering it per voice; a change to or from Ambi crossfades between the two
/// outputs. The field's filters carry a modelling delay (m_uiExtraLatency), and every other tier is delayed by the same
/// amount, so the crossfade has no jump in time. The field's share is set where the voice enters the field, one block
/// and the modelling delay before it is heard, so the ears' side of that crossfade starts as much later.
///
/// Near field: closer than NearFieldDistance a source is no longer "far" for the head, and the measured (far-field)
/// responses no longer hold. The far ear gets quieter (up to 15 dB at 0.15 m, from the side) and a low pass that closes
/// with the distance, the stronger head shadow of a close source. The near ear keeps its level: the near field never
/// makes a voice louder.
///
/// Level: the Full tier applies the set's loudness gain and Lite and Pan are equal power, and all are scaled by
/// PanLawGain, so every tier is as loud as miniaudio's panning averaged over the sphere. A new voice starts at full level on its first frame: fades are the event's Fade In and Fade Out.
///
/// End: the node processes continuously, so with only silence at its input (its voice's sound is gone) it still plays
/// out what it holds; once that has rung out it says so (m_bTailDone). The spatializer frees an ended voice's node then.
///
/// Every buffer is allocated by plMiniAudioHrtf::PrepareNode(); processing does not allocate. The set must stay valid
/// while the node is prepared.
struct plMaHrtfNode
{
  static constexpr plUInt32 BlockSize = 128;
  static constexpr plUInt32 FadeFrames = 128;
  static constexpr plUInt32 WarmupFrames = 2 * BlockSize;
  static constexpr plUInt32 NumDecorrelatorStages = 3;
  static constexpr float DelaySlewFramesPerFrame = 0.02f; ///< how fast the interaural delays may move (2 % pitch)
  static constexpr float DirectionThresholdCos = 0.99985f; ///< about 1 degree: smaller moves keep the response
  static constexpr float NearFieldDistance = 1.0f;          ///< m: the near-field cues start here
  static constexpr float NearFieldClosest = 0.15f;          ///< m: and are full here

  /// The tiers are equal power; miniaudio pans a channel with max((1 + cos) / 2, 0.2), which over the sphere averages
  /// 0.677 of that power (-1.7 dB). Every tier is scaled by its square root, so headphones and speakers are as loud.
  static constexpr float PanLawGain = 0.823f;

  ma_node_base m_Base; // must be first
  plUInt32 m_uiChannels = 2;
  plUInt32 m_uiSampleRate = 48000;
  const plAudioHrtfSet* m_pSet = nullptr;
  plUInt32 m_uiIrLength = 0;

  // written by the update thread, read by the device thread at the start of a chunk
  std::atomic<float> m_fDirectionX = 1.0f; ///< listener space: +x forward, +y right, +z up
  std::atomic<float> m_fDirectionY = 0.0f;
  std::atomic<float> m_fDirectionZ = 0.0f;
  std::atomic<float> m_fDistance = 1.0f;
  std::atomic<float> m_fSpread = 0.0f; ///< 0 = a point, 1 = everywhere (360 degrees)
  std::atomic<plUInt8> m_uiRequestedTier = plAudioHrtfTier::Full;

  // written by the device thread, read anywhere
  std::atomic<plUInt8> m_uiActiveTier = plAudioHrtfTier::Full;
  std::atomic<plUInt64>* m_pCostNanoseconds = nullptr; ///< processing time is added here when set

  // device thread
  struct DelayLine
  {
    plAudioFftBuffer m_Buffer;
    plUInt32 m_uiMask = 0;
    plUInt32 m_uiWrite = 0;
  };

  struct Allpass
  {
    plAudioFftBuffer m_Buffer;
    plUInt32 m_uiIndex = 0;
    float m_fGain = 0.5f;
  };

  plAudioPartitionedConvolver m_Convolver;
  DelayLine m_MonoLine;   ///< the downmixed input, read by Lite, Pan and the spread
  DelayLine m_EarLine[2]; ///< the convolver's left and right output, read at each ear's delay
  Allpass m_Decorrelator[2][NumDecorrelatorStages];

  plUInt32 m_uiLatency = BlockSize + 1;
  plUInt32 m_uiActiveTier_DeviceThread = plAudioHrtfTier::Full;
  plUInt32 m_uiFadeFromTier = plAudioHrtfTier::Full;
  plUInt32 m_uiFadeLeft = 0;   ///< frames of the tier crossfade still to go
  plUInt32 m_uiWarmFrames = 0; ///< frames the convolver has been fed since it was last idle
  bool m_bConvolverRunning = false;
  bool m_bResponseApplied = false;
  bool m_bFirstChunk = true;
  bool m_bAttached = false;
  plVec3 m_vAppliedDirection = plVec3(1, 0, 0);

  float m_fFullGain = 1.0f;          ///< the set's loudness gain (plAudioHrtfSet::GetLoudnessGain), for the Full tier
  float m_fDelay[2] = {0.0f, 0.0f}; ///< the interaural delays, frames
  float m_fEarGain[2] = {1.0f, 1.0f};
  float m_fShadowCoeff[2] = {0.0f, 0.0f}; ///< Lite: one-pole low pass per ear (0 = open)
  float m_fShadowState[2] = {0.0f, 0.0f};
  float m_fNearCoeff[2] = {0.0f, 0.0f}; ///< near field: one-pole low pass on each ear's output (0 = open)
  float m_fNearState[2] = {0.0f, 0.0f};
  float m_fLiteGain[2] = {1.0f, 1.0f};
  float m_fPanGain[2] = {0.7071f, 0.7071f};
  float m_fSpreadMix = 0.0f;

  plAudioFftBuffer m_Scratch; ///< mono, convolver left and right, BlockSize each
  plAudioFftBuffer m_Response; ///< blended left and right response, m_uiIrLength each

  // The Ambi tier. Last in the struct, so the members above keep the offsets earlier builds of other packages read.
  std::atomic<bool> m_bFieldOutputInUse = false; ///< written by the device thread: the last buffer carried Ambi, heard or fading, so output 1 must stay connected
  plUInt32 m_uiAmbiOrder = 0;                    ///< fixed by PrepareNode; 0 = no field output
  plUInt32 m_uiAmbiChannels = 0;                 ///< fixed by PrepareNode: channels of output 1
  plUInt32 m_uiExtraLatency = 0;                 ///< fixed by PrepareNode: the binaural field's modelling delay, added to every other tier
  float m_fAmbiGains[plAudioAmbisonics::MaxChannels] = {}; ///< device thread: the voice's encoding, its spread as order weights

  // The voice's end: once nothing feeds the node it plays out what it holds (its block, delays and response), then is
  // silent. Last, like the Ambi members.
  plUInt32 m_uiTailFrames = 0;           ///< fixed by PrepareNode: frames with no input for the block, delays, response and fades
  plUInt32 m_uiSilentFrames = 0;         ///< device thread: frames since the last input that was not silence, 0xFFFFFFFF once rung out (below -120 dBFS)
  std::atomic<bool> m_bTailDone = false; ///< written by the device thread: rung out, with only silence at the input since

  // The drain's acknowledgement (MarkReleased, HasDrainedSinceRelease). m_bTailDone can be left over from a silent spell
  // of the live voice, and the update thread can see the voice end before the device thread has processed the voice's
  // last input, so a release counts as drained only once a buffer that began after it has rung out. Last, like the rest.
  std::atomic<plUInt32> m_uiReleaseGeneration = 0; ///< written by the update thread: one more per release
  std::atomic<plUInt32> m_uiDrainedGeneration = 0; ///< written by the device thread: the release a buffer begun after it has rung out for
  plUInt32 m_uiSeenRelease = 0;                    ///< device thread: the release generation the last buffer began with

  /// Frames from the voice's encoding to the ears hearing it through the binaural field (the field's block and its
  /// decoder's delay, plAudioSoundFieldDecoder::m_fBinauralDelay), so a crossfade with Ambi on one side fades the ears
  /// as the field's side arrives. Set while no voice plays (plAudioHrtfSpatializer::SetSoundFields); 0 = the block and
  /// m_uiExtraLatency, the delay of a set without one of its own. Last, like the rest.
  plUInt32 m_uiAmbiFadeLag = 0;

  /// The binaural decoder's order weights (plAudioSoundFieldDecoder::m_fOrderWeights: how much each order of the field
  /// reaches the ears), which the Ambi tier's spread keeps the voice's level against. Set with m_uiAmbiFadeLag.
  float m_fAmbiDecoderWeights[plAudioAmbisonics::MaxOrder + 1] = {1.0f, 1.0f, 1.0f, 1.0f};

  /// Frames the Pan tier is delayed by on top of m_uiLatency: the delay the binaural field carries beyond the modelling
  /// delay (the set's shared delay and lead-in), whole frames, at most the set's largest delay, so Pan is heard when
  /// the field is and a crossfade between them does not cancel. 0 without fields. Set with m_uiAmbiFadeLag. Last.
  plUInt32 m_uiPanDelay = 0;
};

namespace plMiniAudioHrtf
{
  /// \brief Allocates the node's buffers for the set (at its sample rate), uiIrLength taps (at most the set's length)
  /// and uiChannels in and out. With uiAmbiOrder > 0 the node gets the Ambi tier's output of that order, and every
  /// other tier is delayed by uiExtraLatency frames to line up with the field. Does not touch the graph; may be called
  /// again for another set after FreeNode().
  PL_PLASMAAUDIOPLUGIN_DLL plResult PrepareNode(plMaHrtfNode* pNode, const plAudioHrtfSet* pSet, plUInt32 uiIrLength, plUInt32 uiChannels, plUInt32 uiAmbiOrder = 0, plUInt32 uiExtraLatency = 0);
  PL_PLASMAAUDIOPLUGIN_DLL void FreeNode(plMaHrtfNode* pNode);

  /// \brief Puts a prepared node into the engine's graph (pCallbacks may be null) with its signal state cleared.
  PL_PLASMAAUDIOPLUGIN_DLL plResult AttachNode(ma_engine* pEngine, plMaHrtfNode* pNode, const ma_allocation_callbacks* pCallbacks);

  /// \brief Takes the node out of the graph. The buffers stay for the next AttachNode().
  PL_PLASMAAUDIOPLUGIN_DLL void DetachNode(plMaHrtfNode* pNode, const ma_allocation_callbacks* pCallbacks);

  /// \brief Clears all signal state, as if nothing had played through the node yet.
  PL_PLASMAAUDIOPLUGIN_DLL void ResetNode(plMaHrtfNode* pNode);

  /// \brief Processes uiFrames of interleaved input (pNode->m_uiChannels each) into the output, and the Ambi tier's
  /// encoding into pFieldOutput (m_uiAmbiChannels each) when the node has one. The node's process callback calls this;
  /// tests call it directly on a prepared node. A null pInput is silence. After silent input the node plays out its
  /// tail (m_uiTailFrames); the buffer after the one that rang out sets m_bTailDone.
  PL_PLASMAAUDIOPLUGIN_DLL void ProcessNode(plMaHrtfNode* pNode, const float* pInput, float* pOutput, plUInt32 uiFrames, float* pFieldOutput = nullptr);

  /// \brief The voice feeding the node has ended (any thread). From the next buffer the device thread begins, the node
  /// drains again from its start: whatever it rang out of before does not count.
  PL_PLASMAAUDIOPLUGIN_DLL void MarkReleased(plMaHrtfNode* pNode);

  /// \brief Whether the node has rung out in buffers the device thread began after the last MarkReleased(), so nothing
  /// the ended voice fed it is left to play. False before any release.
  PL_PLASMAAUDIOPLUGIN_DLL bool HasDrainedSinceRelease(const plMaHrtfNode* pNode);
} // namespace plMiniAudioHrtf
