#pragma once

#include <PlasmaAudioPlugin/Events/AudioSpatializer.h>
#include <PlasmaAudioPlugin/Spatial/Ambisonics/AudioSoundField.h>

#include <Foundation/Threading/Mutex.h>
#include <Foundation/Types/UniquePtr.h>

#include <atomic>

/// \brief The node of one voice in speaker-mode ambisonics: the voice in (downmixed to mono), its ambiX encoding out.
///
/// The update thread writes the direction (ambiX frame) and spread through atomics; the device thread ramps the gains to
/// them over each period.
struct plMaAmbiEncoderNode
{
  ma_node_base m_Base; // must be first
  plUInt32 m_uiInputChannels = 2;
  plUInt32 m_uiOrder = 1;
  plUInt32 m_uiOutputChannels = 4;
  float m_fDecoderWeights[plAudioAmbisonics::MaxOrder + 1] = {1.0f, 1.0f, 1.0f, 1.0f};

  std::atomic<float> m_fDirectionX = 1.0f;
  std::atomic<float> m_fDirectionY = 0.0f;
  std::atomic<float> m_fDirectionZ = 0.0f;
  std::atomic<float> m_fSpread = 0.0f; ///< 0 = a point, 1 = everywhere

  float m_fGains[plAudioAmbisonics::MaxChannels] = {};
  bool m_bFirstChunk = true;
  plAudioFftBuffer m_Mono; ///< ScratchFrames
  std::atomic<plUInt64>* m_pCostNanoseconds = nullptr;
};

/// \brief Ambisonics on loudspeakers: every spatialized voice is encoded into its bus's sound field, and each field is
/// decoded once for the speakers (PlasmaAudio.SpatialMode).
///
/// The cost per voice is an encode of (order + 1)^2 gains, whatever the layout; the decode is per bus. Voices are encoded
/// in listener space, so the decoder never rotates. The node pool is prepared up front and grows on demand.
class PL_PLASMAAUDIOPLUGIN_DLL plAudioAmbisonicSpatializer : public plAudioSpatializer
{
public:
  static constexpr plUInt32 DefaultPoolSize = 64;
  static constexpr plUInt32 ScratchFrames = 256;

  plAudioAmbisonicSpatializer();
  ~plAudioAmbisonicSpatializer();

  /// \brief Uses the fields of pFields (prepared) for voices with uiInputChannels, and prepares uiPoolSize nodes. Must be
  /// called while no node of this spatializer exists.
  plResult Prepare(plAudioSoundFieldManager* pFields, plUInt32 uiInputChannels, plUInt32 uiPoolSize = DefaultPoolSize);
  bool IsPrepared() const { return m_pFields != nullptr; }
  virtual plAudioSoundFieldManager* GetSoundFields() const override { return m_pFields; }

  // plAudioSpatializer
  virtual plStringView GetName() const override { return "Ambisonics"; }
  virtual ma_node* CreateVoiceNode(ma_engine* pEngine) override;
  virtual void DestroyVoiceNode(ma_node* pNode) override;
  virtual void UpdateVoice(ma_node* pNode, const plAudioSpatialVoiceState& state) override;
  virtual plInt32 GetVoiceTier(const ma_node* pNode) const override;
  virtual plResult AttachVoiceNode(ma_node* pNode, const plAudioSpatialVoiceTargets& targets) override;
  virtual void DetachVoiceNode(ma_node* pNode) override;

  struct Stats
  {
    plUInt32 m_uiVoices = 0;
    plUInt32 m_uiPoolSize = 0;
    double m_fCostMicroseconds = 0.0; ///< encoding time of all nodes since the previous call
  };

  Stats TakeStats();

private:
  struct Slot
  {
    plMaAmbiEncoderNode m_Node;
    bool m_bInUse = false;
    bool m_bInitialized = false;
    plMaSoundFieldNode* m_pField = nullptr;
    ma_allocation_callbacks m_Callbacks = {};
  };

  Slot* FindSlot(const ma_node* pNode) const;
  void PrepareSlot(Slot& ref_slot) const;

  mutable plMutex m_Mutex;
  plAudioSoundFieldManager* m_pFields = nullptr;
  plUInt32 m_uiInputChannels = 2;
  plDynamicArray<plUniquePtr<Slot>> m_Slots;
  bool m_bWarnedPoolGrowth = false;

  std::atomic<plUInt64> m_uiCostNanoseconds = 0;
};
