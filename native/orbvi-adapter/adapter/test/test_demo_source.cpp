#include "orbvi_studio/demo_source.hpp"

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
  orbvi_studio::DemoSource source;
  const auto result = source.ReadStatus();

  Expect(result.ok, "demo source should produce a snapshot");
  Expect(result.snapshot.device_name == "ORBVI-DEMO", "demo identity should be explicit");
  Expect(
      result.snapshot.device_model == "ORBVI-DEMO-M1",
      "demo model should be explicit");
  Expect(
      result.snapshot.device_sn == "DEMO-0001",
      "demo serial number should be explicit");
  Expect(result.snapshot.sdk_version == "demo", "demo SDK version should be explicit");
  Expect(result.snapshot.state == "READY", "demo should model a ready device");
  Expect(
      result.snapshot.capabilities.size() == 7,
      "demo should cover supported, unsupported, deferred, and unknown capabilities");
  Expect(result.snapshot.time_synced, "demo should model a locked PTP clock");
  Expect(result.snapshot.timestamp_ns > 0, "demo timestamp should use epoch nanoseconds");
  Expect(result.snapshot.streams.size() == 5, "demo should cover five representative streams");
  return 0;
}
