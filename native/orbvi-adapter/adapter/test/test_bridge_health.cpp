#include "orbvi_studio/bridge_health.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

void Expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

}  // namespace

int main() {
  orbvi_studio::BridgeHealth health;
  health.instance_id = "bridge-42";
  health.bridge_version = "0.1.0";
  health.sequence = 17;
  health.started_at_ns = 1'750'000'000'000'000'000ULL;
  health.timestamp_ns = 1'750'000'001'000'000'000ULL;
  health.connected_clients = 2;
  health.device_state = "connected";

  const auto encoded = orbvi_studio::EncodeBridgeHealth(health);
  Expect(
      encoded.topic == "/orbvi/bridge/health",
      "bridge health should use the public topic");
  Expect(
      encoded.schema_name == "orbvi.BridgeHealth",
      "bridge health should use the public schema");
  Expect(
      encoded.payload ==
          R"({"instance_id":"bridge-42","bridge_version":"0.1.0","sequence":17,"started_at_ns":"1750000000000000000","connected_clients":2,"device_state":"connected"})",
      "bridge health payload should match the public JSON contract");
  Expect(
      encoded.timestamp_ns == health.timestamp_ns,
      "bridge health timestamp should be preserved");
  return 0;
}
