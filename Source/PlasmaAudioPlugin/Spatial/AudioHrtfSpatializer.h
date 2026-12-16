#pragma once

#include <Foundation/Threading/Mutex.h>
#include <Foundation/Time/Time.h>
#include <Foundation/Types/UniquePtr.h>
#include <PlasmaAudioPlugin/Events/AudioSpatializer.h>
#include <PlasmaAudioPlugin/Spatial/AudioHrtfNode.h>

class plAudioSoundFieldManager;
struct plMaSoundFieldNode;

/// \brief Binaural rendering for headphones: every spatialized voice is placed with a head-related transfer function.
///
/// Prepare() takes the HRTF set (resampled to the engine's rate) and fills a pool of voice nodes, so starting a voice
/// takes a node without allocating its buffers. Every update ranks the voices by the audibility the voice manager
/// computed: the most audible GetMaxFullVoices() play at the Full tier, the rest at Ambi when the spatializer has binaural
/// sound fields (SetSoundFields), else at Lite; a spread of 360 degrees plays at Pan. Each voice holds its bus's field from
/// AttachVoiceNode on (so the field is older on the bus than the voice); its second output is connected to the field
/// only while the voice is at Ambi or fading to or from it. A voice keeps its tier for at least MinTierTime of the engine's audio clock, so voices close in audibility
/// do not flip back and forth.
///
/// The singleton creates one and activates it while the output runs in headphone mode (see PlasmaAudio.HeadphoneMode).
class PL_PLASMAAUDIOPLUGIN_DLL plAudioHrtfSpatializer : public plAudioSpatializer
{
public:
  static constexpr plUInt32 DefaultPoolSize = 64;
  static constexpr float FullSpreadDegrees = 359.5f;
  static inline const plTime MinTierTime = plTime::MakeFromMilliseconds(250);
  static inline const plTime StaleTime = plTime::MakeFromMilliseconds(500); ///< voices without an update this long are not ranked

  plAudioHrtfSpatializer();
  ~plAudioHrtfSpatializer();

  /// \brief Takes a copy of the set at uiSampleRate and prepares uiPoolSize nodes with uiChannels. uiIrLength is in taps
  /// at the set's own rate (256 = all of the built-in set); at another rate the nodes use the same share of the
  /// resampled responses. Must be called while no node of this spatializer exists.
  ///
  /// With uiAmbiOrder > 0 the nodes get the Ambi tier's output of that order and line up with a binaural field's
  /// modelling delay (plAudioAmbisonicBinauralDesign::ModellingDelay); the tier is used once SetSoundFields() gives
  /// fields of the same order.
  plResult Prepare(const plAudioHrtfSet& set, plUInt32 uiSampleRate, plUInt32 uiChannels, plUInt32 uiIrLength, plUInt32 uiPoolSize = DefaultPoolSize, plUInt32 uiAmbiOrder = 0);
  bool IsPrepared() const { return m_Set.IsValid(); }

  const plAudioHrtfSet& GetSet() const { return m_Set; }
  plUInt32 GetIrLength() const { return m_uiIrLength; }

  void SetMaxFullVoices(plUInt32 uiCount) { m_uiMaxFullVoices = uiCount; }
  plUInt32 GetMaxFullVoices() const { return m_uiMaxFullVoices; }

  /// \brief Plays every voice at this tier; -1 (the default) ranks them.
  void SetForcedTier(plInt32 iTier) { m_iForcedTier = iTier; }

  /// \brief The binaural sound fields the Ambi tier renders into (of the order Prepare() was given), or null for Lite
  /// below the Full cap. Set while no voice exists.
  void SetSoundFields(plAudioSoundFieldManager* pFields);
  virtual plAudioSoundFieldManager* GetSoundFields() const override { return m_pFields; }
  plUInt32 GetAmbiOrder() const { return m_uiAmbiOrder; }

  // plAudioSpatializer
  virtual plStringView GetName() const override { return "HRTF"; }
  virtual ma_node* CreateVoiceNode(ma_engine* pEngine) override;
  virtual void DestroyVoiceNode(ma_node* pNode) override;
  virtual void UpdateVoice(ma_node* pNode, const plAudioSpatialVoiceState& state) override;

  /// \brief The plAudioHrtfTier a node plays at (as heard, after any crossfade), or -1 for a node of another
  /// spatializer.
  virtual plInt32 GetVoiceTier(const ma_node* pNode) const override;

  virtual plResult AttachVoiceNode(ma_node* pNode, const plAudioSpatialVoiceTargets& targets) override;
  virtual void DetachVoiceNode(ma_node* pNode) override;

  /// \brief An ended voice's node drains: it stays on its bus and its field and plays out what it holds (its block, its
  /// delays, its response; plMaHrtfNode::m_bTailDone), then CollectDrainedNodes frees it. The bus reads the ears and the
  /// field reads output 1 later in the same period, so a node taken out at once could also lose its last field buffer.
  virtual void ReleaseVoiceNode(ma_node* pNode) override;

  /// \brief Frees the slots of ended voices whose nodes have played out, or that nothing reads any more; the audio update
  /// calls it every tick, and CreateVoiceNode before it takes a slot. bForce frees every one: before the fields are shut
  /// down or the set changes.
  void CollectDrainedNodes(bool bForce = false);

  struct Stats
  {
    plUInt32 m_uiVoices[3] = {}; ///< nodes in use at Full, Lite and Pan (plAudioHrtfTier)
    plUInt32 m_uiPoolSize = 0;
    double m_fCostMicroseconds = 0.0; ///< processing time of all nodes since the previous call
    plUInt32 m_uiAmbiVoices = 0;      ///< nodes in use at Ambi (last, so the members above keep their offsets)
  };

  /// \brief Voice counts and the processing time since the previous call (which it resets).
  Stats TakeStats();

  /// \brief The listener-space direction (+x forward, +y right, +z up) and distance of an emitter.
  static plVec3 ToListenerSpace(const plAudioSpatialVoiceState& state, float& out_fDistance);

private:
  struct Slot
  {
    plMaHrtfNode m_Node;
    bool m_bInUse = false;
    float m_fAudibility = 1.0f;
    float m_fSpread = 0.0f;
    bool m_bAlwaysFull = false; ///< the event is set to Always HRTF: Full past the cap
    plTime m_LastUpdate;
    plTime m_TierSince;
    plUInt8 m_uiTier = plAudioHrtfTier::Full;
    bool m_bTierSet = false;
    ma_allocation_callbacks m_Callbacks = {}; ///< the engine's, used to attach and detach the node
    ma_engine* m_pEngine = nullptr;           ///< whose clock times the tier changes
    ma_node* m_pBusInput = nullptr;           ///< where AttachVoiceNode sent output 0
    plMaSoundFieldNode* m_pField = nullptr;   ///< the bus's field, held from AttachVoiceNode to DetachVoiceNode or the end of the drain
    bool m_bFieldConnected = false;           ///< output 1 feeds m_pField: while the voice is at Ambi or fading from it
    bool m_bDraining = false;                 ///< the voice has ended; the node plays out its tail (ReleaseVoiceNode)
  };

  Slot* FindSlot(const ma_node* pNode) const;
  plUInt8 ChooseTier(const Slot& slot, plTime now) const;
  bool AcquireField(Slot& ref_slot);
  bool ConnectField(Slot& ref_slot);
  void DisconnectField(Slot& ref_slot);
  void ReleaseField(Slot& ref_slot);
  void FreeSlot(Slot& ref_slot);

  mutable plMutex m_Mutex;
  plAudioHrtfSet m_Set;
  plUInt32 m_uiChannels = 2;
  plUInt32 m_uiIrLength = 256;
  plUInt32 m_uiMaxFullVoices = 32;
  plInt32 m_iForcedTier = -1;
  plDynamicArray<plUniquePtr<Slot>> m_Slots;
  bool m_bWarnedPoolGrowth = false;

  std::atomic<plUInt64> m_uiCostNanoseconds = 0;

  // the Ambi tier, last so the members above keep their offsets
  plUInt32 m_uiAmbiOrder = 0;
  plAudioSoundFieldManager* m_pFields = nullptr;
};
