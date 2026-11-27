#include "orbvi_studio/sdk_telemetry_mapper.hpp"

#include <iomanip>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "orbvi_sdk/version.hpp"

namespace orbvi_studio {
namespace {

std::string JsonEscape(const std::string& value) {
  std::ostringstream output;
  for (const unsigned char character : value) {
    switch (character) {
      case '"':
        output << "\\\"";
        break;
      case '\\':
        output << "\\\\";
        break;
      case '\b':
        output << "\\b";
        break;
      case '\f':
        output << "\\f";
        break;
      case '\n':
        output << "\\n";
        break;
      case '\r':
        output << "\\r";
        break;
      case '\t':
        output << "\\t";
        break;
      default:
        if (character < 0x20) {
          output << "\\u" << std::hex << std::setw(4)
                 << std::setfill('0')
                 << static_cast<unsigned int>(character)
                 << std::dec << std::setfill(' ');
        } else {
          output << static_cast<char>(character);
        }
    }
  }
  return output.str();
}

std::string ObjectSchema(const std::string& title) {
  return "{\"$schema\":\"https://json-schema.org/draft/2020-12/schema\","
         "\"title\":\"" +
         JsonEscape(title) +
         "\",\"type\":\"object\",\"additionalProperties\":true}";
}

EncodedMessage MakeMessage(
    std::string topic,
    std::string schema_name,
    std::string payload,
    std::uint64_t timestamp_ns) {
  EncodedMessage message;
  message.topic = std::move(topic);
  message.schema_name = std::move(schema_name);
  message.schema = ObjectSchema(message.schema_name);
  message.payload = std::move(payload);
  message.timestamp_ns = timestamp_ns;
  return message;
}

void AppendStringArray(
    std::ostringstream* output,
    const std::vector<std::string>& values) {
  *output << '[';
  for (std::size_t index = 0; index < values.size(); ++index) {
    if (index != 0) {
      *output << ',';
    }
    *output << '"' << JsonEscape(values[index]) << '"';
  }
  *output << ']';
}

}  // namespace

EncodedMessage EncodeSdkDeviceInfo(
    const orbvi_sdk::DeviceInfo& info,
    std::uint64_t timestamp_ns) {
  std::ostringstream payload;
  payload << "{\"device_name\":\"" << JsonEscape(info.device_name)
          << "\",\"product\":\"" << JsonEscape(info.product)
          << "\",\"device_model\":\"" << JsonEscape(info.device_model)
          << "\",\"device_sn\":\"" << JsonEscape(info.device_sn)
          << "\",\"hardware_profile\":\""
          << JsonEscape(info.hardware_profile)
          << "\",\"app_version\":\"" << JsonEscape(info.app_version)
          << "\",\"sdk_version\":\"" << ORBVI_SDK_VERSION
          << "\",\"protocol_version\":\""
          << JsonEscape(info.protocol_version)
          << "\",\"supported_streams\":";
  AppendStringArray(&payload, info.supported_streams);
  payload << ",\"unsupported_streams\":";
  AppendStringArray(&payload, info.unsupported_streams);
  payload << '}';
  return MakeMessage(
      "/orbvi/sdk/device_info",
      "orbvi.SdkDeviceInfo",
      payload.str(),
      timestamp_ns);
}

EncodedMessage EncodeSdkDeviceStatus(
    const orbvi_sdk::DeviceStatus& status,
    std::uint64_t timestamp_ns) {
  std::string payload = status.raw_json;
  if (payload.empty()) {
    std::ostringstream fallback;
    fallback << "{\"state\":\"" << JsonEscape(status.state)
             << "\",\"active_sessions\":" << status.active_sessions
             << '}';
    payload = fallback.str();
  }
  return MakeMessage(
      "/orbvi/sdk/device_status",
      "orbvi.SdkDeviceStatus",
      std::move(payload),
      timestamp_ns);
}

EncodedMessage EncodeSdkTimeStatus(
    const orbvi_sdk::TimeStatus& time,
    std::uint64_t timestamp_ns) {
  std::ostringstream payload;
  payload << "{\"synced\":" << (time.synced ? "true" : "false")
          << ",\"time_source\":\"" << JsonEscape(time.time_source)
          << "\",\"last_sync_age_ms\":" << time.last_sync_age_ms
          << ",\"status\":\"" << JsonEscape(time.status) << "\"}";
  return MakeMessage(
      "/orbvi/sdk/time_status",
      "orbvi.SdkTimeStatus",
      payload.str(),
      timestamp_ns);
}

EncodedMessage EncodeSdkCalibration(
    const orbvi_sdk::CalibrationStatus& calibration,
    std::uint64_t timestamp_ns) {
  std::string payload = calibration.raw_json;
  if (payload.empty()) {
    std::ostringstream fallback;
    fallback << "{\"status\":\"" << JsonEscape(calibration.status)
             << "\",\"calibration_version\":\""
             << JsonEscape(calibration.calibration_version)
             << "\",\"calibration_hash\":\""
             << JsonEscape(calibration.calibration_hash)
             << "\",\"source\":\"" << JsonEscape(calibration.source)
             << "\",\"last_fetch_timestamp_ns\":"
             << calibration.last_fetch_timestamp_ns << '}';
    payload = fallback.str();
  }
  return MakeMessage(
      "/orbvi/sdk/calibration",
      "orbvi.SdkCalibration",
      std::move(payload),
      timestamp_ns);
}

EncodedMessage EncodeSdkOtaProgress(
    const orbvi_sdk::OtaProgress& progress,
    std::uint64_t timestamp_ns) {
  std::string payload = progress.raw_json;
  if (payload.empty()) {
    std::ostringstream fallback;
    fallback << "{\"session_id\":\"" << JsonEscape(progress.session_id)
             << "\",\"state\":\"" << JsonEscape(progress.state)
             << "\",\"progress\":" << progress.progress
             << ",\"component\":\"" << JsonEscape(progress.component)
             << "\",\"message\":\"" << JsonEscape(progress.message)
             << "\",\"uploaded_bytes\":" << progress.uploaded_bytes
             << ",\"total_bytes\":" << progress.total_bytes
             << ",\"error_code\":" << progress.error_code
             << ",\"can_cancel\":"
             << (progress.can_cancel ? "true" : "false")
             << ",\"diagnostic_counters\":{\"last_failure_stage\":\""
             << JsonEscape(
                    progress.diagnostic_counters.last_failure_stage)
             << "\",\"last_error_code\":"
             << progress.diagnostic_counters.last_error_code
             << ",\"payload_cleanup_success\":"
             << (progress.diagnostic_counters.payload_cleanup_success
                     ? "true"
                     : "false")
             << "}}";
    payload = fallback.str();
  }
  return MakeMessage(
      "/orbvi/sdk/ota/progress",
      "orbvi.SdkOtaProgress",
      std::move(payload),
      timestamp_ns);
}

EncodedMessage EncodeSdkOtaLog(
    const std::string& log,
    std::uint64_t timestamp_ns) {
  return MakeMessage(
      "/orbvi/sdk/ota/log",
      "orbvi.SdkOtaLog",
      "{\"log\":\"" + JsonEscape(log) + "\"}",
      timestamp_ns);
}

EncodedMessage EncodeSdkTelemetryError(
    std::string topic,
    std::string schema_name,
    std::string error,
    std::uint64_t timestamp_ns) {
  return MakeMessage(
      std::move(topic),
      std::move(schema_name),
      "{\"available\":false,\"error\":\"" + JsonEscape(error) + "\"}",
      timestamp_ns);
}

}  // namespace orbvi_studio
