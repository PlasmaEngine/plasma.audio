#pragma once

#include <MiniAudio/miniaudio.h>
#include <PlasmaAudioPlugin/Dsp/AudioMimoConvolver.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioAmbisonics.h>

#include <Foundation/Containers/HybridArray.h>
#include <Foundation/Threading/Mutex.h>
#include <Foundation/Types/UniquePtr.h>

#include <atomic>

class plAudioSoundFieldManager;

/// \brief How a sound field turns its ambiX channels into the engine's output.
struct PL_PLASMAAUDIOPLUGIN_DLL plAudioSoundFieldDecoder
{
  plUInt32 m_uiOrder = 1;
  plUInt32 m_uiOutputChannels = 2; ///< the engine's channel count

  /// The order weights the decoder was designed with, 0 for an order it does not decode; encoders scale their spread
  /// against them.
  float m_fOrderWeights[plAudioAmbisonics::MaxOrder + 1] = {1.0f, 1.0f, 1.0f, 1.0f};

  /// Loudspeakers: [output][ambiX channel], m_uiOutputChannels x GetNumChannels(m_uiOrder).
  plDynamicArray<float> m_Matrix;

  /// Headphones: [ambiX channel][ear][m_uiFilterLength] filters for the left and right ear; empty for a matrix decoder.
  plDynamicArray<float> m_Filters;
  plUInt32 m_uiFilterLength = 0;

  plUInt32 GetNumChannels() const { return plAudioAmbisonics::GetNumChannels(m_uiOrder); }
  bool IsBinaural() const { return m_uiFilterLength > 0; }

  /// Headphones: frames from a voice's encoding to the onset its filters put at the ears, the field's block not counted:
  /// the set's shared delay and lead-in and the modelling delay, as the Full tier hears the same voice. 0 for a matrix
  /// decoder. The HRTF node times its crossfades to and from the field by it.
  float m_fBinauralDelay = 0.0f;

  /// \brief The AllRAD loudspeaker decoder (max-rE) for the engine's channel count and map: the device's map, or
  /// miniaudio's default map for the count when the engine has no device. Level-matched to miniaudio's panning.
  static plResult MakeSpeakerDecoder(ma_engine* pEngine, plUInt32 uiOrder, plAudioSoundFieldDecoder& out_decoder);
};

/// \brief One output bus's ambisonic sound field: every ambisonic voice routed to the bus adds its ambiX channels into
/// the field's input, and the field decodes the sum once into the bus.
///
/// The input bus has the order's channel count and the output the engine's. A matrix decoder adds no latency; a binaural
/// one convolves in blocks of plAudioSoundFieldManager::BinauralBlockSize and adds one block. While the input has been
/// silent for longer than the decoder rings, the decode is skipped. Processing does not allocate.
struct plMaSoundFieldNode
{
  ma_node_base m_Base; // must be first

  plAudioSoundFieldManager* m_pOwner = nullptr;
  plUInt32 m_uiInputChannels = 4;
  plUInt32 m_uiOutputChannels = 2;
  const float* m_pMatrix = nullptr; ///< the manager's decoder matrix, or null for a binaural field
  plAudioMimoConvolver m_Convolver;
  plAudioFftBuffer m_Scratch; ///< the binaural decode's left and right ear, ScratchFrames each
  plUInt32 m_uiSilentFrames = 0;
  plUInt32 m_uiRingFrames = 0; ///< how long the decode keeps sounding after the input stops

  // update thread, under the manager's mutex
  plAudioFftBuffer m_Heap; ///< miniaudio's node heap, allocated once with the pool
  ma_node* m_pBusInput = nullptr;
  plUInt32 m_uiRefCount = 0;
  bool m_bInitialized = false;

  // written by the device thread
  std::atomic<bool> m_bIdle = true;
  std::atomic<plUInt32> m_uiCallbacks = 0; ///< callbacks finished, counted after m_bIdle is stored

  /// m_uiCallbacks when the last voice released the field (update thread). It is collected once idle in a callback that
  /// began after that: the one running at the release may already hold the last voice's input without having said so.
  plUInt32 m_uiReleasedAtCallback = 0;

  /// \name Profiler covariance
  /// While the manager profiles, the device thread sums the input's covariance (the upper triangle, row-major in
  /// m_Covariance). When the update thread asks for it (state Requested), the device thread publishes the sum, starts a
  /// new one and sets the state to Published; the update thread reads the published sum and asks again.
  ///@{
  enum CovarianceState : plUInt32
  {
    Accumulating,
    Requested,
    Published
  };

  float m_Covariance[plAudioAmbisonics::MaxChannels * plAudioAmbisonics::MaxChannels] = {};
  plUInt32 m_uiCovarianceFrames = 0;
  float m_PublishedCovariance[plAudioAmbisonics::MaxChannels * plAudioAmbisonics::MaxChannels] = {};
  plUInt32 m_uiPublishedFrames = 0;
  std::atomic<plUInt32> m_uiCovarianceState = Accumulating;
  ///@}

  /// Nodes whose output is attached to the field now (plAudioSoundFieldManager::AttachFeeder()), out of the
  /// m_uiRefCount holders: an HRTF voice holds its field at every tier but feeds it only at Ambi.
  std::atomic<plUInt32> m_uiFeeders = 0;
};

/// \brief Hands out one sound field per output bus to the ambisonic voices routed there.
///
/// The fields come from a pool prepared with the decoder, so acquiring one only initializes a node in preallocated
/// memory. A field joins the graph with its first voice and leaves it with its last; after a mixer rebuild the voices
/// re-acquire fields for the rebuilt buses. Prepare() and Shutdown() must happen while no field is in use. All functions
/// are for the audio update thread, except the node processing (device thread).
class PL_PLASMAAUDIOPLUGIN_DLL plAudioSoundFieldManager
{
public:
  static constexpr plUInt32 DefaultPoolSize = 4;
  static constexpr plUInt32 BinauralBlockSize = 128;
  static constexpr plUInt32 ScratchFrames = 256;

  plAudioSoundFieldManager();
  ~plAudioSoundFieldManager();

  /// \brief Takes the decoder and prepares uiPoolSize fields for the engine's graph.
  plResult Prepare(ma_engine* pEngine, plAudioSoundFieldDecoder&& decoder, plUInt32 uiPoolSize = DefaultPoolSize);

  /// \brief Takes every field out of the graph and forgets the engine. Call before the engine is uninitialized.
  void Shutdown();

  bool IsPrepared() const { return m_pEngine != nullptr; }
  ma_engine* GetEngine() const { return m_pEngine; }
  const plAudioSoundFieldDecoder& GetDecoder() const { return m_Decoder; }
  plUInt32 GetOrder() const { return m_Decoder.m_uiOrder; }
  plUInt32 GetNumChannels() const { return m_Decoder.GetNumChannels(); }

  /// \brief Frames from a voice's encoder output to the field's output: 0 for loudspeakers, one block binaurally.
  plUInt32 GetLatencyFrames() const { return m_Decoder.IsBinaural() ? BinauralBlockSize : 0; }

  /// \brief The field of the bus with input pBusInput, joined to the graph on first use. Null when unprepared or when
  /// the field cannot be attached. A field still ringing out on that bus is taken back as it is. A voice that also
  /// sends to the bus itself acquires before it attaches there: the bus reads its newest inputs first, and the voice
  /// must run before the field reads it, or the field hears it a period late.
  plMaSoundFieldNode* Acquire(ma_node* pBusInput);

  /// \brief Gives back a field from Acquire(). After the last release the field stays in the graph until its decode has
  /// rung out (the voices' last frames are still in a binaural field's blocks and filters); CollectRungOut() then takes
  /// it out.
  void Release(plMaSoundFieldNode* pField);

  /// \brief Takes the released fields that have rung out, or whose bus is gone, out of the graph. The audio update calls
  /// it every tick; Acquire(), Release() and TakeStats() call it too.
  void CollectRungOut();

  /// \brief Attaches output uiOutputBus of pNode to the field's input, counted as a feeder (FieldStats::m_uiFeeders).
  static plResult AttachFeeder(ma_node* pNode, plUInt32 uiOutputBus, plMaSoundFieldNode* pField);

  /// \brief Detaches output uiOutputBus of pNode, attached to pField by AttachFeeder().
  static void DetachFeeder(ma_node* pNode, plUInt32 uiOutputBus, plMaSoundFieldNode* pField);

  struct FieldStats
  {
    const void* m_pBusInput = nullptr;
    plUInt32 m_uiVoices = 0; ///< voices and beds holding the field (Acquire() less Release())
    bool m_bIdle = true;

    /// While profiling: the field's covariance (N x N, full) averaged over the frames since the previous published sum,
    /// empty until the device thread has published one
    plDynamicArray<float> m_Covariance;

    plUInt32 m_uiFeeders = 0; ///< of those, the ones attached to it now: what the field hears
  };

  struct Stats
  {
    plUInt32 m_uiPoolSize = 0;
    plUInt32 m_uiOrder = 0;
    bool m_bBinaural = false;
    double m_fCostMicroseconds = 0.0; ///< decode time of all fields since the previous call
    plHybridArray<FieldStats, 8> m_Fields; ///< the fields in use
  };

  /// \brief The fields in use and the decode time since the previous call (which it resets).
  Stats TakeStats();

  /// \brief Decode time is added here by the device thread.
  std::atomic<plUInt64> m_uiCostNanoseconds = 0;

  /// \brief Whether the fields sum their covariance for the profiler's energy map. Off, the device thread does no
  /// profiling work. TakeStats() returns the covariance while this is on.
  void SetProfiling(bool bEnabled) { m_bProfiling.store(bEnabled, std::memory_order_relaxed); }
  bool IsProfiling() const { return m_bProfiling.load(std::memory_order_relaxed); }
  std::atomic<bool> m_bProfiling = false;

  static constexpr plUInt32 EnergyMapWidth = 32;  ///< azimuth cells, from the front (0) turning left
  static constexpr plUInt32 EnergyMapHeight = 16; ///< elevation cells, from above (row 0) to below

  /// \brief The field's energy per direction, P(d) = y(d)^T C y(d) at the centre of each EnergyMapWidth x
  /// EnergyMapHeight cell, row by row, from a full N x N covariance of order uiOrder.
  static void ComputeEnergyMap(plUInt32 uiOrder, const float* pCovariance, float* out_pMap);

private:
  plResult PrepareField(plMaSoundFieldNode& ref_field);
  plResult InitField(plMaSoundFieldNode& ref_field);
  void UninitField(plMaSoundFieldNode& ref_field);
  void CollectRungOutLocked(); ///< takes released fields that have rung out out of the graph
  void ShutdownLocked();

  mutable plMutex m_Mutex;
  ma_engine* m_pEngine = nullptr;
  plAudioSoundFieldDecoder m_Decoder;
  ma_node_config m_NodeConfig;
  ma_uint32 m_uiConfigChannels[2] = {}; ///< the input and output channel counts m_NodeConfig points to
  size_t m_uiHeapBytes = 0;
  plDynamicArray<plUniquePtr<plMaSoundFieldNode>> m_Fields;
  bool m_bWarnedPoolGrowth = false;
};
