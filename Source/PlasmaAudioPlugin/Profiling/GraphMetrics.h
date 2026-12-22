#pragma once

#include <Foundation/Profiling/FrameMetrics.h>
#include <PlasmaAudioPlugin/Graph/AudioGraphDesc.h>

/// Read an already probed graph on the management thread. Operation ordinals
/// and internal trigger connections only. Never send asset or authoring names.
struct plAudioGraphMetrics
{
  static bool Submit(const plAudioGraphDesc& desc, plArrayPtr<const float> probes)
  {
    const auto count = desc.m_Ops.GetCount();
    if (!count || count > 16 || desc.m_uiProbeCount != probes.GetCount() || probes.GetCount() > 256)
    {
      return false;
    }

    float cells[16 * 3] = {};
    float ports[16 * 4] = {};
    plUInt32 portCount = 0;
    for (plUInt32 i = 0; i < count; ++i)
    {
      const auto& op = desc.m_Ops[i];
      if (op.m_uiType >= plAudioGraphNodeRegistry::GetCount())
      {
        return false;
      }

      const auto& type = plAudioGraphNodeRegistry::Get(op.m_uiType);
      if (op.m_Inputs.GetCount() != type.m_Inputs.GetCount() || op.m_Outputs.GetCount() != type.m_Outputs.GetCount() ||
          op.m_Inputs.GetCount() > 16 || op.m_Outputs.GetCount() > 16 || op.m_uiProbeOffset > probes.GetCount() ||
          op.m_Outputs.GetCount() > probes.GetCount() - op.m_uiProbeOffset)
      {
        return false;
      }

      cells[3 * i + 2] = 1;
      for (plUInt32 pin = 0; pin < op.m_Outputs.GetCount(); ++pin)
      {
        const auto kind = type.m_Outputs[pin].m_Type;
        const float value = probes[op.m_uiProbeOffset + pin];
        if (kind == plAudioGraphPinType::Trigger)
        {
          if (!(value >= 0 && value < 16777216.0f) || plMath::Floor(value) != value)
          {
            return false;
          }
          cells[3 * i + 1] += value;
        }
        if (kind <= plAudioGraphPinType::Bool && portCount < 16)
        {
          // Stable numeric output order. Exclude asset slots and string indices.
          float* port = ports + 4 * portCount++;
          if (plMath::Abs(value) <= 1.0e12f)
          {
            port[0] = static_cast<float>(i + 1);
            port[1] = static_cast<float>(pin + 1);
            port[2] = static_cast<float>(kind);
            port[3] = plMath::Abs(value);
          }
        }
      }

      for (plUInt32 pin = 0; pin < op.m_Inputs.GetCount(); ++pin)
      {
        const auto slot = op.m_Inputs[pin];
        if (type.m_Inputs[pin].m_Type != plAudioGraphPinType::Trigger || slot < 2 || slot == plAudioGraphNoSlot)
        {
          continue;
        }

        // The compiler can recycle slots. Use the most recent preceding writer.
        for (plUInt32 j = i; j > 0; --j)
        {
          const auto& source = desc.m_Ops[j - 1];
          const auto& outputs = plAudioGraphNodeRegistry::Get(source.m_uiType).m_Outputs;
          bool found = false;
          for (plUInt32 k = 0; k < source.m_Outputs.GetCount(); ++k)
          {
            if (outputs[k].m_Type == plAudioGraphPinType::Trigger && source.m_Outputs[k] == slot)
            {
              found = true;
              break;
            }
          }
          if (found)
          {
            auto& mask = cells[3 * (j - 1)];
            mask = static_cast<float>(static_cast<plUInt32>(mask) | PL_BIT(i));
            break;
          }
        }
      }
    }

    static thread_local plFrameMetricBinding binding;
    const auto handle = binding.Resolve(Register);
    if (!handle || !plFrameMetrics::Snapshot(handle, cells))
    {
      return false;
    }

    static thread_local plFrameMetricBinding portBinding;
    const auto portHandle = portBinding.Resolve(RegisterPorts);
    return !portHandle || plFrameMetrics::Snapshot(portHandle, ports);
  }

private:
  static plUInt64 RegisterPorts()
  {
    using Unit = plFrameMetrics::Unit;
    using View = plFrameMetrics::View;
    static const char* const rows[] = {
      "01", "02", "03", "04", "05", "06", "07", "08",
      "09", "10", "11", "12", "13", "14", "15", "16"};
    static const plFrameMetrics::Column columns[] = {
      {"plasma.audio.trigger.links", Unit::Count, View::RowLink},
      {"Output index", Unit::Count, View::Chart},
      {"Pin type", Unit::Count, View::Heatmap},
      {"Probe magnitude", Unit::Count, View::Chart}};
    return plFrameMetrics::Register("plasma.audio.ports", 1, "First 16 numeric outputs", "Output", rows, columns, false);
  }

  static plUInt64 Register()
  {
    using Unit = plFrameMetrics::Unit;
    using View = plFrameMetrics::View;
    static const char* const rows[] = {
      "01", "02", "03", "04", "05", "06", "07", "08",
      "09", "10", "11", "12", "13", "14", "15", "16"};
    static const plFrameMetrics::Column columns[] = {
      {"Trigger destinations", Unit::Count, View::Links},
      {"Total triggers", Unit::Count, View::Chart},
      {"Present", Unit::Count, View::Heatmap}};
    return plFrameMetrics::Register("plasma.audio.trigger.links", 1, "Internal trigger routes", "Operation", rows, columns, false);
  }
};
