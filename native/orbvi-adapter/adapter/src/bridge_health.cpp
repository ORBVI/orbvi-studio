#include "orbvi_studio/bridge_health.hpp"

#include <iomanip>
#include <sstream>
#include <string_view>

namespace orbvi_studio {
namespace {

constexpr std::string_view kHealthSchema = R"({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "title": "orbvi.BridgeHealth",
  "type": "object",
  "required": [
    "instance_id",
    "bridge_version",
    "sequence",
    "started_at_ns",
    "connected_clients",
    "device_state"
  ],
  "properties": {
    "instance_id": {"type": "string"},
    "bridge_version": {"type": "string"},
    "sequence": {"type": "integer", "minimum": 0},
    "started_at_ns": {"type": "string", "pattern": "^[0-9]+$"},
    "connected_clients": {"type": "integer", "minimum": 0},
    "device_state": {
      "type": "string",
      "enum": ["connecting", "connected", "retrying", "disconnecting", "disconnected", "error"]
    }
  },
  "additionalProperties": false
})";

void WriteJsonString(std::ostringstream& output, const std::string& value) {
  output << std::quoted(value);
}

}  // namespace

EncodedMessage EncodeBridgeHealth(const BridgeHealth& health) {
  std::ostringstream payload;
  payload << "{\"instance_id\":";
  WriteJsonString(payload, health.instance_id);
  payload << ",\"bridge_version\":";
  WriteJsonString(payload, health.bridge_version);
  payload << ",\"sequence\":" << health.sequence;
  payload << ",\"started_at_ns\":";
  WriteJsonString(payload, std::to_string(health.started_at_ns));
  payload << ",\"connected_clients\":" << health.connected_clients;
  payload << ",\"device_state\":";
  WriteJsonString(payload, health.device_state);
  payload << '}';

  return {
      kBridgeHealthTopic,
      kBridgeHealthSchema,
      std::string(kHealthSchema),
      payload.str(),
      health.timestamp_ns,
  };
}

}  // namespace orbvi_studio
