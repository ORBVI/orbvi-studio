#include "orbvi_studio/message_mapper.hpp"

#include <iomanip>
#include <sstream>

#include "orbvi_studio/device_status_schema.hpp"

namespace orbvi_studio {
namespace {

std::string JsonEscape(const std::string& value) {
  std::ostringstream out;
  for (const unsigned char character : value) {
    switch (character) {
      case '"':
        out << "\\\"";
        break;
      case '\\':
        out << "\\\\";
        break;
      case '\b':
        out << "\\b";
        break;
      case '\f':
        out << "\\f";
        break;
      case '\n':
        out << "\\n";
        break;
      case '\r':
        out << "\\r";
        break;
      case '\t':
        out << "\\t";
        break;
      default:
        if (character < 0x20) {
          out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
              << static_cast<int>(character) << std::dec;
        } else {
          out << static_cast<char>(character);
        }
    }
  }
  return out.str();
}

void WriteJsonString(std::ostringstream& out, const std::string& value) {
  out << '"' << JsonEscape(value) << '"';
}

const char* CapabilityStateName(CapabilityState state) {
  switch (state) {
    case CapabilityState::Supported:
      return "supported";
    case CapabilityState::Unsupported:
      return "unsupported";
    case CapabilityState::TemporarilyUnavailable:
      return "temporarily_unavailable";
    case CapabilityState::Unknown:
      return "unknown";
  }
  return "unknown";
}

std::string EncodePayload(const DeviceSnapshot& snapshot) {
  std::ostringstream out;
  out << "{\"device_name\":";
  WriteJsonString(out, snapshot.device_name);
  out << ",\"product\":";
  WriteJsonString(out, snapshot.product);
  out << ",\"device_model\":";
  WriteJsonString(out, snapshot.device_model);
  out << ",\"device_sn\":";
  WriteJsonString(out, snapshot.device_sn);
  out << ",\"hardware_profile\":";
  WriteJsonString(out, snapshot.hardware_profile);
  out << ",\"app_version\":";
  WriteJsonString(out, snapshot.app_version);
  out << ",\"sdk_version\":";
  WriteJsonString(out, snapshot.sdk_version);
  out << ",\"capabilities\":[";
  for (std::size_t index = 0; index < snapshot.capabilities.size(); ++index) {
    if (index != 0) {
      out << ',';
    }
    const auto& capability = snapshot.capabilities[index];
    out << "{\"name\":";
    WriteJsonString(out, capability.name);
    out << ",\"state\":\"";
    out << CapabilityStateName(capability.state) << "\",\"status\":";
    WriteJsonString(out, capability.status);
    out << ",\"blocked_reason\":";
    WriteJsonString(out, capability.blocked_reason);
    out << ",\"note\":";
    WriteJsonString(out, capability.note);
    out << '}';
  }
  out << ']';
  out << ",\"state\":";
  WriteJsonString(out, snapshot.state);
  out << ",\"active_sessions\":" << snapshot.active_sessions;
  out << ",\"time_synced\":" << (snapshot.time_synced ? "true" : "false");
  out << ",\"time_source\":";
  WriteJsonString(out, snapshot.time_source);
  out << ",\"calibration_version\":";
  WriteJsonString(out, snapshot.calibration_version);
  out << ",\"calibration_hash\":";
  WriteJsonString(out, snapshot.calibration_hash);
  out << ",\"streams\":[";

  for (std::size_t index = 0; index < snapshot.streams.size(); ++index) {
    if (index != 0) {
      out << ',';
    }
    const auto& stream = snapshot.streams[index];
    out << "{\"stream_id\":";
    WriteJsonString(out, stream.stream_id);
    out << ",\"status\":";
    WriteJsonString(out, stream.status);
    out << ",\"target_rate_hz\":" << stream.target_rate_hz;
    out << ",\"observed_rate_hz\":" << stream.observed_rate_hz;
    out << ",\"dropped_frames\":" << stream.dropped_frames;
    out << ",\"parse_errors\":" << stream.parse_errors;
    out << ",\"latency_ms\":" << stream.latency_ms;
    out << ",\"blocked_reason\":";
    WriteJsonString(out, stream.blocked_reason);
    out << '}';
  }
  out << "]}";
  return out.str();
}

}  // namespace

EncodedMessage EncodeDeviceStatus(const DeviceSnapshot& snapshot) {
  return {
      "/orbvi/device/status",
      "orbvi.DeviceStatus",
      std::string(kDeviceStatusSchema),
      EncodePayload(snapshot),
      snapshot.timestamp_ns,
  };
}

}  // namespace orbvi_studio
