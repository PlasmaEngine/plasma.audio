#pragma once

#include <Foundation/Profiling/FrameMetrics.h>
#include <Foundation/Threading/Mutex.h>

/// Bounded management-thread observations. No audio callback, identifiers or strings.
/// Rows are retirement order, so a reused voice slot starts a separate interval.
class plVoiceRetirements
{
public:
  struct Observation
  {
    plUInt64 m_uiScheduledFrame;
    plUInt64 m_uiRetiredFrame;
    plUInt32 m_uiRate;
    plUInt32 m_uiReason;
    plUInt32 m_uiGraphOps;
    float m_fGraphPeak;
  };

  bool Record(const Observation& observation)
  {
    PL_LOCK(m_Mutex);
    const auto session = plFrameMetrics::Generation();
    if (!session || !observation.m_uiRate || observation.m_uiRate > ExactLimit ||
        observation.m_uiScheduledFrame / observation.m_uiRate > ExactLimit ||
        observation.m_uiRetiredFrame / observation.m_uiRate > ExactLimit ||
        observation.m_uiGraphOps > ExactLimit || !(observation.m_fGraphPeak >= 0 && observation.m_fGraphPeak <= 1e12f))
    {
      return false;
    }

    if (session != m_uiSession)
    {
      m_uiSession = session;
      m_uiCount = 0;
      m_Data = {};
    }
    if (m_uiCount == PL_ARRAY_SIZE(s_Rows))
    {
      return false;
    }

    const auto offset = 4 * m_uiCount++;
    const auto rate = observation.m_uiRate;
    // Keep both PCM frame indices exact even for sessions longer than 2^24 frames.
    m_Data.m_Time[offset] = static_cast<float>(observation.m_uiScheduledFrame / rate);
    m_Data.m_Time[offset + 1] = static_cast<float>(observation.m_uiScheduledFrame % rate);
    m_Data.m_Time[offset + 2] = static_cast<float>(observation.m_uiRetiredFrame / rate);
    m_Data.m_Time[offset + 3] = static_cast<float>(observation.m_uiRetiredFrame % rate);
    m_Data.m_Detail[offset] = static_cast<float>(rate);
    m_Data.m_Detail[offset + 1] = static_cast<float>(observation.m_uiReason);
    m_Data.m_Detail[offset + 2] = static_cast<float>(observation.m_uiGraphOps);
    m_Data.m_Detail[offset + 3] = observation.m_fGraphPeak;
    return true;
  }

  bool Submit()
  {
    Data data;
    plUInt32 session;
    {
      PL_LOCK(m_Mutex);
      session = m_uiSession;
      if (!session || session != plFrameMetrics::Generation())
      {
        return false;
      }
      data = m_Data;
    }

    static thread_local plFrameMetricBinding times;
    static thread_local plFrameMetricBinding detail;
    const auto timeHandle = times.Resolve(RegisterTime);
    const auto detailHandle = detail.Resolve(RegisterDetail);
    return timeHandle && detailHandle && session == plFrameMetrics::Generation() &&
           plFrameMetrics::Snapshot(timeHandle, data.m_Time) && plFrameMetrics::Snapshot(detailHandle, data.m_Detail);
  }

private:
  static constexpr plUInt32 ExactLimit = 1u << 24;
  static constexpr const char* s_Rows[] = {
    "01", "02", "03", "04", "05", "06", "07", "08",
    "09", "10", "11", "12", "13", "14", "15", "16"};

  static plUInt64 RegisterTime()
  {
    using Unit = plFrameMetrics::Unit;
    using View = plFrameMetrics::View;
    static const plFrameMetrics::Column columns[] = {
      {"Start seconds", Unit::Count, View::Chart},
      {"Start residual frames", Unit::Count, View::Chart},
      {"Retired seconds", Unit::Count, View::Chart},
      {"Retired residual frames", Unit::Count, View::Chart}};
    return plFrameMetrics::Register("plasma.audio.interval", 1, "First 16 retirements - PCM clock", "End", s_Rows, columns, false);
  }

  static plUInt64 RegisterDetail()
  {
    using Unit = plFrameMetrics::Unit;
    using View = plFrameMetrics::View;
    static const plFrameMetrics::Column columns[] = {
      {"Sample rate Hz", Unit::Count, View::Chart},
      {"Stop reason", Unit::Count, View::Heatmap},
      {"Graph operations", Unit::Count, View::Chart},
      {"Graph peak", Unit::Ratio, View::Chart}};
    return plFrameMetrics::Register("plasma.audio.retired", 1, "First 16 retirements - details", "End", s_Rows, columns, false);
  }

  struct Data
  {
    float m_Time[64] = {};
    float m_Detail[64] = {};
  };

  plMutex m_Mutex;
  Data m_Data;
  plUInt32 m_uiSession = 0;
  plUInt32 m_uiCount = 0;
};
