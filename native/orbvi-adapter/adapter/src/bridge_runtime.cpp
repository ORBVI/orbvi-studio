#include "orbvi_studio/bridge_runtime.hpp"

#include <utility>

#include "orbvi_studio/message_mapper.hpp"

namespace orbvi_studio {

BridgeRuntime::BridgeRuntime(OrbviSource& source, FoxgloveSink& sink)
    : source_(source), sink_(sink) {}

PollResult BridgeRuntime::PollOnce() {
  auto read_result = source_.ReadStatus();
  if (!read_result.ok) {
    return {
        false,
        {},
        "ORBVI source: " + read_result.error,
        read_result.error_code};
  }

  const auto message = EncodeDeviceStatus(read_result.snapshot);
  auto publish_result = sink_.Publish(message);
  if (!publish_result.ok) {
    return {false, {}, "Foxglove sink: " + publish_result.error, {}};
  }

  for (const auto& telemetry : read_result.telemetry) {
    publish_result = sink_.Publish(telemetry);
    if (!publish_result.ok) {
      return {
          false,
          {},
          "Foxglove telemetry sink " + telemetry.topic + ": " +
              publish_result.error,
          {},
      };
    }
  }

  return {true, std::move(read_result.snapshot), {}, {}};
}

}  // namespace orbvi_studio
