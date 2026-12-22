#pragma once

#include <Foundation/Algorithm/HashingUtils.h>
#include <Foundation/Profiling/FrameMetrics.h>
#include <PlasmaAudioPlugin/Profiling/AudioProfilingSnapshot.h>

/// Opt in once per session. Submit from one selected source on the frame thread.
struct plAudioFrameMetrics
{
  struct VoiceHistory
  {
    static plUInt64 RegisterLanes()
    {
      using Unit = plFrameMetrics::Unit;
      using View = plFrameMetrics::View;
      static const char* const rows[] = {
        "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O", "Overflow"};
      static const plFrameMetrics::Column columns[] = {
        {"Real", Unit::Count, View::Lanes},
        {"Virtual", Unit::Count, View::Lanes},
        {"Stopping", Unit::Count, View::Lanes},
        {"Ended", Unit::Count, View::Lanes}};
      return plFrameMetrics::Register("plasma.audio.lifetimes", 1, "First 15 voices", "Voice", rows, columns, false);
    }

    bool Submit(const plAudioProfilingSnapshot& snapshot)
    {
      const auto handle = m_Binding.Resolve(RegisterLanes);
      if (!handle)
      {
        return false;
      }
      if (handle != m_uiHandle)
      {
        m_uiHandle = handle;
        m_uiCount = 0;
        m_uiEnded = 0;
      }

      float values[64] = {};
      for (const auto& voice : snapshot.m_Voices)
      {
        if (voice.m_uiState >= plAudioVoiceSnapshotEntry::Ended)
        {
          return false;
        }
        plUInt32 row = Find(voice.m_uiId);
        if (row == m_uiCount)
        {
          if (row == 15)
          {
            // Mark the first observed excess state. Never reuse an occupied row.
            if (!values[60] && !values[61] && !values[62])
            {
              values[60 + voice.m_uiState] = 1;
            }
            continue;
          }
          m_Ids[m_uiCount++] = voice.m_uiId;
        }
        values[4 * row + voice.m_uiState] = 1;
      }

      // The source repeats recent ends. Emit a single transition for a
      // previously observed voice, never a full retention interval.
      for (const auto& ended : snapshot.m_Ended)
      {
        const auto row = Find(ended.m_Voice.m_uiId);
        if (row < m_uiCount && !(m_uiEnded & (1u << row)))
        {
          values[4 * row + 3] = 1;
          m_uiEnded |= 1u << row;
        }
      }
      return plFrameMetrics::Snapshot(handle, values);
    }

    plUInt32 Find(plUInt32 id) const
    {
      for (plUInt32 i = 0; i < m_uiCount; ++i)
      {
        if (m_Ids[i] == id)
        {
          return i;
        }
      }
      return m_uiCount;
    }

    plFrameMetricBinding m_Binding;
    plUInt64 m_uiHandle = 0;
    plUInt32 m_uiCount = 0;
    plUInt32 m_uiEnded = 0;
    plUInt32 m_Ids[15] = {};
  };

  struct BusMeters
  {
    bool Submit(const plAudioProfilingSnapshot& snapshot)
    {
      const auto generation = plFrameMetrics::Generation();
      const auto& buses = snapshot.m_Buses;
      if (!generation || buses.IsEmpty() || buses.GetCount() > 16)
      {
        return false;
      }

      // Sort the bounded forest into preorder. Missing roots, cycles and
      // dangling parents leave rows unvisited and invalidate the sample.
      float values[48] = {};
      plUInt32 order[16] = {};
      plUInt32 count = 0;
      const auto visit = [&](auto& self, plUInt32 parent, plUInt32 parentRow) -> void
      {
        for (plUInt32 i = 0; i < buses.GetCount(); ++i)
        {
          const auto& bus = buses[i];
          if (bus.m_uiParent != parent)
          {
            continue;
          }
          const auto row = count++;
          order[row] = i;
          values[3 * row] = bus.m_fPeak;
          values[3 * row + 1] = bus.m_fRms;
          values[3 * row + 2] = static_cast<float>(parentRow);
          self(self, i, row + 1);
        }
      };
      visit(visit, plAudioBusSnapshotEntry::NoParent, 0);
      if (count != buses.GetCount())
      {
        return false;
      }

      if (generation != m_uiGeneration)
      {
        using Unit = plFrameMetrics::Unit;
        using View = plFrameMetrics::View;
        static const char* const rows[] = {
          "01", "02", "03", "04", "05", "06", "07", "08", "09", "10", "11", "12", "13", "14", "15", "16"};
        static const plFrameMetrics::Column columns[] = {
          {"Peak", Unit::Ratio, View::Reference},
          {"RMS", Unit::Ratio, View::Chart},
          {"Parent", Unit::Count, View::Parent}};
        m_uiHandle = plFrameMetrics::Register("plasma.audio.routing", 1, "Bus levels", "Bus", {rows, count}, columns, false);
        m_uiGeneration = generation;
        m_uiCount = count;
        for (plUInt32 i = 0; i < count; ++i)
        {
          m_NameHashes[i] = plHashingUtils::StringHash(buses[order[i]].m_sName);
        }
      }
      if (!m_uiHandle || count != m_uiCount)
      {
        return false;
      }
      for (plUInt32 i = 0; i < count; ++i)
      {
        if (m_NameHashes[i] != plHashingUtils::StringHash(buses[order[i]].m_sName))
        {
          return false;
        }
      }
      return plFrameMetrics::Snapshot(m_uiHandle, {values, count * 3});
    }

    plUInt32 m_uiGeneration = 0;
    plUInt64 m_uiHandle = 0;
    plUInt32 m_uiCount = 0;
    plUInt64 m_NameHashes[16] = {};
  };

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
