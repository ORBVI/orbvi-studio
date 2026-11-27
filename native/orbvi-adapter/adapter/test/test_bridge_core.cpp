#include "orbvi_studio/bridge_runtime.hpp"
#include "orbvi_studio/client_presence.hpp"
#include "orbvi_studio/stream_activation.hpp"

#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using orbvi_studio::BridgeRuntime;
using orbvi_studio::DeviceSnapshot;
using orbvi_studio::EncodedMessage;
using orbvi_studio::FoxgloveSink;
using orbvi_studio::OrbviSource;
using orbvi_studio::PublishResult;
using orbvi_studio::SourceReadResult;
using orbvi_studio::StreamSnapshot;
using orbvi_studio::ShouldActivateStream;

void Expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

class FakeSource final : public OrbviSource {
 public:
  SourceReadResult ReadStatus() override {
    DeviceSnapshot snapshot;
    snapshot.device_name = "ORBVI-DEMO";
    snapshot.product = "ORBVI Studio Demo";
    snapshot.device_model = "ORBVI-DEMO-M1";
    snapshot.device_sn = "DEMO-0001";
    snapshot.hardware_profile = "virtual";
    snapshot.app_version = "0.1.0";
    snapshot.sdk_version = "1.0.0-test";
    snapshot.capabilities = {
        {"raw_fisheye", orbvi_studio::CapabilityState::Supported, "READY", "", ""},
        {"rectified_fisheye", orbvi_studio::CapabilityState::TemporarilyUnavailable,
         "WAITING_CALIBRATION", "CALIBRATION_MISSING", "waiting"},
        {"disparity", orbvi_studio::CapabilityState::Unsupported, "", "", ""},
    };
    snapshot.state = "READY";
    snapshot.active_sessions = 2;
    snapshot.time_synced = true;
    snapshot.time_source = "PTP";
    snapshot.calibration_version = "v1.0";
    snapshot.calibration_hash = "sha256:abc123";
    snapshot.timestamp_ns = 1'750'000'000'000'000'000ULL;
    snapshot.streams.push_back(StreamSnapshot{
        "raw_fisheye",
        "READY",
        20.0,
        19.8,
        0,
        0,
        4.2,
        "",
    });
    EncodedMessage telemetry;
    telemetry.topic = "/orbvi/sdk/device_info";
    telemetry.schema_name = "orbvi.SdkDeviceInfo";
    telemetry.schema = R"({"title":"orbvi.SdkDeviceInfo","type":"object"})";
    telemetry.payload = R"({"protocol_version":"1.0"})";
    telemetry.timestamp_ns = snapshot.timestamp_ns;
    return SourceReadResult::Success(
        std::move(snapshot), {std::move(telemetry)});
  }
};

class RecordingSink final : public FoxgloveSink {
 public:
  PublishResult Publish(const EncodedMessage& message) override {
    messages.push_back(message);
    return PublishResult::Success();
  }

  std::vector<EncodedMessage> messages;
};

}  // namespace

int main() {
  struct FakeHandle {
    bool running;
    bool* stopped;
    bool active() const { return running; }
    void stop() { *stopped = true; }
  };
  bool stopped = false;
  std::optional<FakeHandle> handle{FakeHandle{true, &stopped}};
  Expect(!orbvi_studio::RemoveInactiveSubscription(&handle) && handle.has_value(),
         "active subscriptions remain in place");
  handle->running = false;
  Expect(orbvi_studio::RemoveInactiveSubscription(&handle) && stopped && !handle.has_value(),
         "inactive subscriptions are stopped and removed for reconciliation");
  Expect(!orbvi_studio::RemoveInactiveSubscription(&handle), "empty handles remain empty");
  Expect(orbvi_studio::StreamStartRequiresReconnect(
             "stream start outcome unknown; disconnect before starting another session"),
         "latched SDK start failure requires a fresh session");
  Expect(!orbvi_studio::StreamStartRequiresReconnect("source not ready"),
         "ordinary unavailable streams must not disconnect the device");
  orbvi_studio::ClientPresence clients;
  Expect(clients.Count() == 0, "bridge should start without Foxglove clients");
  clients.Connected();
  clients.Connected();
  Expect(clients.Count() == 2, "connected Foxglove clients should be counted");
  clients.Disconnected();
  clients.Disconnected();
  clients.Disconnected();
  Expect(clients.Count() == 0, "client count should not underflow");

  StreamSnapshot ready_stream;
  ready_stream.stream_id = "imu";
  ready_stream.status = "READY";
  Expect(
      ShouldActivateStream(ready_stream),
      "ready streams should activate subscriptions");

  StreamSnapshot demand_gated_stream;
  demand_gated_stream.stream_id = "pano_display";
  demand_gated_stream.status = "BLOCKED";
  demand_gated_stream.blocked_reason = "SOURCE_NOT_READY";
  Expect(
      ShouldActivateStream(demand_gated_stream),
      "demand-gated idle streams should activate subscriptions");

  StreamSnapshot unavailable_stream;
  unavailable_stream.stream_id = "rectified_fisheye";
  unavailable_stream.status = "BLOCKED";
  unavailable_stream.blocked_reason = "CALIBRATION_MISSING";
  Expect(
      !ShouldActivateStream(unavailable_stream),
      "streams with a real blocking reason should remain inactive");

  DeviceSnapshot idle_snapshot;
  idle_snapshot.streams.push_back(demand_gated_stream);
  Expect(
      ShouldActivateStream(idle_snapshot, "pano_display"),
      "snapshot lookup should preserve demand-gated activation");
  Expect(
      !ShouldActivateStream(idle_snapshot, "missing"),
      "missing streams should remain inactive");

  FakeSource source;
  RecordingSink sink;
  BridgeRuntime runtime(source, sink);

  const auto result = runtime.PollOnce();

  Expect(result.ok, "PollOnce should succeed");
  Expect(
      result.snapshot.device_name == "ORBVI-DEMO",
      "PollOnce should return the published device snapshot");
  Expect(
      result.snapshot.streams.size() == 1 &&
          result.snapshot.streams.front().stream_id == "raw_fisheye",
      "PollOnce should expose stream readiness to live subscribers");
  Expect(
      sink.messages.size() == 2,
      "status and source telemetry should be published");
  const auto& message = sink.messages.front();
  Expect(message.topic == "/orbvi/device/status", "status topic should be stable");
  Expect(message.schema_name == "orbvi.DeviceStatus", "schema name should be stable");
  Expect(
      message.schema.find("\"title\": \"orbvi.DeviceStatus\"") !=
          std::string::npos,
      "published schema should come from the public DeviceStatus contract");
  Expect(
      message.timestamp_ns == 1'750'000'000'000'000'000ULL,
      "device timestamp should be preserved");
  Expect(
      message.payload ==
          "{\"device_name\":\"ORBVI-DEMO\","
          "\"product\":\"ORBVI Studio Demo\","
          "\"device_model\":\"ORBVI-DEMO-M1\","
          "\"device_sn\":\"DEMO-0001\","
          "\"hardware_profile\":\"virtual\","
          "\"app_version\":\"0.1.0\",\"sdk_version\":\"1.0.0-test\","
          "\"capabilities\":["
          "{\"name\":\"raw_fisheye\",\"state\":\"supported\","
          "\"status\":\"READY\",\"blocked_reason\":\"\",\"note\":\"\"},"
          "{\"name\":\"rectified_fisheye\",\"state\":\"temporarily_unavailable\","
          "\"status\":\"WAITING_CALIBRATION\","
          "\"blocked_reason\":\"CALIBRATION_MISSING\",\"note\":\"waiting\"},"
          "{\"name\":\"disparity\",\"state\":\"unsupported\","
          "\"status\":\"\",\"blocked_reason\":\"\",\"note\":\"\"}],"
          "\"state\":\"READY\",\"active_sessions\":2,"
          "\"time_synced\":true,\"time_source\":\"PTP\","
          "\"calibration_version\":\"v1.0\","
          "\"calibration_hash\":\"sha256:abc123\",\"streams\":[{"
          "\"stream_id\":\"raw_fisheye\",\"status\":\"READY\","
          "\"target_rate_hz\":20,\"observed_rate_hz\":19.8,"
          "\"dropped_frames\":0,\"parse_errors\":0,\"latency_ms\":4.2,"
          "\"blocked_reason\":\"\"}]}",
      "status JSON should match the public schema");
  Expect(
      sink.messages[1].topic == "/orbvi/sdk/device_info",
      "source telemetry topic should be forwarded");
  return 0;
}
