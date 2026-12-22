#pragma once

#include <Foundation/Profiling/FrameMetrics.h>
#include <PlasmaAudioPlugin/Profiling/AudioProfilingSnapshot.h>

/// Opt in once per session. Submit from one selected source on the frame thread.
struct plAudioFrameMetrics
{
  struct Overview
  {
    static plUInt64 RegisterLoad()
    {
      using Unit = plFrameMetrics::Unit;
      using View = plFrameMetrics::View;
      static const char* const rows[] = {"Device"};
      static const plFrameMetrics::Column columns[] = {
        {"DSP load", Unit::Ratio, View::Chart},
        {"Update", Unit::Milliseconds, View::Chart},
        {"Instances", Unit::Count, View::Chart},
        {"Memory", Unit::Bytes, View::Chart}};

      return plFrameMetrics::Register("plasma.audio.load", 1, "Audio load", "Scope", rows, columns, false);
    }

    static plUInt64 RegisterStreams()
    {
      using Unit = plFrameMetrics::Unit;
      using View = plFrameMetrics::View;
      static const char* const rows[] = {"Device"};
      static const plFrameMetrics::Column columns[] = {
        {"Open", Unit::Count, View::Chart},
        {"Pooled", Unit::Count, View::Chart},
        {"Underruns", Unit::Count, View::Chart},
        {"Ring memory", Unit::Bytes, View::Chart}};

      return plFrameMetrics::Register("plasma.audio.streams", 1, "Stream health", "Scope", rows, columns, false);
    }

    bool Submit(const plAudioProfilingSnapshot& snapshot)
    {
      const auto load = m_Load.Resolve(RegisterLoad);
      const auto streams = m_Streams.Resolve(RegisterStreams);
      const float values[] = {
        snapshot.m_fDspLoad, snapshot.m_fUpdateMs, static_cast<float>(snapshot.m_uiInstances),
        static_cast<float>(snapshot.m_uiMemoryBytes)};
      const bool bLoad = load && plFrameMetrics::Snapshot(load, values);
      if (!streams)
      {
        return false;
      }

      // Match the live panel. Do not carry a baseline across profiling sessions.
      plUInt64 uiDelta = 0;
      if (streams == m_uiLastHandle && snapshot.m_uiStreamUnderruns > m_uiLastUnderruns)
      {
        uiDelta = snapshot.m_uiStreamUnderruns - m_uiLastUnderruns;
      }

      m_uiLastHandle = streams;
      m_uiLastUnderruns = snapshot.m_uiStreamUnderruns;
      const float counts[] = {
        static_cast<float>(snapshot.m_uiStreams), static_cast<float>(snapshot.m_uiPooledStreams),
        static_cast<float>(uiDelta), static_cast<float>(snapshot.m_uiStreamRingBytes)};

      return plFrameMetrics::Snapshot(streams, counts) && bLoad;
    }

    plFrameMetricBinding m_Load;
    plFrameMetricBinding m_Streams;
    plUInt64 m_uiLastHandle = 0;
    plUInt64 m_uiLastUnderruns = 0;
  };

  static plUInt64 RegisterField()
  {
    static const char* const rows[] = {"Selected field"};
    static const plFrameMetrics::Column columns[] = {
      {"Peak energy", plFrameMetrics::Unit::Ratio, plFrameMetrics::View::LogPowerGrid}};

    return plFrameMetrics::Register("plasma.audio.field", 1, "Directional energy", "Source", rows, columns, false);
  }

  /// Call from snapshot dispatch, never from the audio device callback.
  static bool SubmitField(plUInt64 uiHandle, const plAudioSoundFieldSnapshotEntry& field)
  {
    constexpr auto width = plAudioSoundFieldSnapshotEntry::EnergyMapWidth;
    constexpr auto height = plAudioSoundFieldSnapshotEntry::EnergyMapHeight;
    if (field.m_EnergyMap.GetCount() != width * height)
    {
      return false;
    }

    // Convert the source azimuth convention to the panel's front-centred
    // ordering. Every scalar retains the full original linear power.
    float values[width * height];
    for (plUInt32 row = 0; row < height; ++row)
    {
      for (plUInt32 col = 0; col < width; ++col)
      {
        const plUInt32 x = (width / 2 + width - 1 - col) % width;
        values[row * width + x] = field.m_EnergyMap[row * width + col];
      }
    }

    return plFrameMetrics::Grid(uiHandle, width, height, values);
  }

  static plUInt64 Register()
  {
    using Unit = plFrameMetrics::Unit;
    using View = plFrameMetrics::View;
    static const char* const rows[] = {"Real", "Virtual"};
    static const plFrameMetrics::Column columns[] = {
      {"Used", Unit::Count, View::Reference},
      {"Limit", Unit::Count, View::Chart}};

    return plFrameMetrics::Register("plasma.audio.capacity", 1, "Voice capacity", "Pool", rows, columns, false);
  }

  static bool Submit(plUInt64 uiHandle, const plAudioProfilingSnapshot& snapshot)
  {
    const float values[] = {
      static_cast<float>(snapshot.m_uiRealVoices), static_cast<float>(snapshot.m_uiMaxReal),
      static_cast<float>(snapshot.m_uiVirtualVoices), static_cast<float>(snapshot.m_uiMaxVirtual)};

    return plFrameMetrics::Snapshot(uiHandle, values);
  }
};
