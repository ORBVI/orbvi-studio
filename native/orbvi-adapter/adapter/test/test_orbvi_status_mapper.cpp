#include "orbvi_studio/orbvi_status_mapper.hpp"
#include "orbvi_studio/stream_activation.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

#include "orbvi_sdk/client.hpp"
#include "orbvi_sdk/version.hpp"

namespace {

void Expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

const orbvi_studio::CapabilitySnapshot* FindCapability(
    const orbvi_studio::DeviceSnapshot& snapshot,
    const std::string& name) {
  for (const auto& capability : snapshot.capabilities) {
    if (capability.name == name) {
      return &capability;
    }
  }
  return nullptr;
}

}  // namespace

int main() {
  orbvi_sdk::DeviceInfo info;
  info.device_name = "ORBVI-63";
  info.product = "ORBVI One";
  info.device_model = "ORBVI-63-M2";
  info.device_sn = "SN-000063";
  info.hardware_profile = "production";
  info.app_version = "0.9.0";
  info.supported_streams = {
      "raw_fisheye_stream",
      "bev_display_stream",
      "frame_sync_stream",
      "rectified_fisheye_stream",
  };
  info.unsupported_streams = {"disparity_stream"};

  orbvi_sdk::DeviceStatus status;
  status.state = "READY";
  status.active_sessions = 3;
  status.calibration.calibration_version = "v1.0";
  status.calibration.calibration_hash = "sha256:abc123";
  status.deferred_capabilities.push_back({
      "rectified_fisheye_stream",
      "WAITING_CALIBRATION",
      "CALIBRATION_MISSING",
      "waiting for calibration",
  });
  orbvi_sdk::StreamStatus stream;
  stream.stream_id = orbvi_sdk::StreamId::RawFisheye;
  stream.status = "READY";
  stream.target_rate_hz = 20.0;
  stream.observed_rate_hz = 19.8;
  stream.dropped_frames = 2;
  stream.send_latency_ms = 4.2;
  status.streams.push_back(stream);
  orbvi_sdk::StreamStatus bev_stream;
  bev_stream.stream_id = orbvi_sdk::StreamId::BevDisplay;
  bev_stream.status = "READY";
  status.streams.push_back(bev_stream);
  orbvi_sdk::StreamStatus frame_sync_stream;
  frame_sync_stream.stream_id = orbvi_sdk::StreamId::FrameSync;
  frame_sync_stream.status = "READY";
  status.streams.push_back(frame_sync_stream);
  orbvi_sdk::StreamStatus imu_stream;
  imu_stream.stream_id = orbvi_sdk::StreamId::Imu;
  imu_stream.status = "READY";
  imu_stream.blocked_reason = "not returned by device info";
  status.streams.push_back(imu_stream);

  orbvi_sdk::TimeStatus time;
  time.synced = true;
  time.time_source = "PTP";

  const auto snapshot = orbvi_studio::MapOrbviStatus(
      info, status, time, 1'750'000'000'000'000'000ULL);

  Expect(snapshot.device_name == "ORBVI-63", "device name should be preserved");
  Expect(snapshot.product == "ORBVI One", "product should be preserved");
  Expect(snapshot.device_model == "ORBVI-63-M2", "device model should be preserved");
  Expect(snapshot.device_sn == "SN-000063", "device serial number should be preserved");
  Expect(
      snapshot.hardware_profile == "production",
      "hardware profile should be preserved");
  Expect(snapshot.app_version == "0.9.0", "app version should be preserved");
  Expect(
      snapshot.sdk_version == ORBVI_SDK_VERSION,
      "SDK version should come from the linked SDK headers");
  Expect(snapshot.active_sessions == 3, "active sessions should be preserved");
  Expect(snapshot.time_synced, "time synchronization should be preserved");
  Expect(snapshot.calibration_version == "v1.0", "calibration version should be preserved");
  Expect(
      snapshot.capabilities.size() == 6,
      "stream status should merge into its *_stream capability without duplicates");
  Expect(
      FindCapability(snapshot, "raw_fisheye") == nullptr,
      "logical stream name should not create a duplicate capability");
  const auto* raw_capability = FindCapability(snapshot, "raw_fisheye_stream");
  Expect(
      raw_capability != nullptr &&
          raw_capability->state == orbvi_studio::CapabilityState::Supported,
      "supported streams should be marked supported");
  const auto* unsupported_capability = FindCapability(snapshot, "disparity_stream");
  Expect(
      unsupported_capability != nullptr &&
          unsupported_capability->state == orbvi_studio::CapabilityState::Unsupported,
      "unsupported streams should remain unsupported");
  const auto* deferred_capability = FindCapability(snapshot, "rectified_fisheye_stream");
  Expect(
      deferred_capability != nullptr &&
          deferred_capability->state ==
              orbvi_studio::CapabilityState::TemporarilyUnavailable,
      "runtime deferred capabilities should take precedence over supported streams");
  Expect(
      deferred_capability != nullptr &&
          deferred_capability->status == "WAITING_CALIBRATION" &&
          deferred_capability->blocked_reason == "CALIBRATION_MISSING" &&
          deferred_capability->note == "waiting for calibration",
      "deferred capability details should be preserved");
  const auto* unknown_capability = FindCapability(snapshot, "imu");
  Expect(
      unknown_capability != nullptr &&
          unknown_capability->state == orbvi_studio::CapabilityState::Unknown,
      "unclassified status streams should be marked unknown");
  Expect(
      unknown_capability != nullptr &&
          unknown_capability->blocked_reason == "not returned by device info",
      "unknown capability details should be preserved");
  Expect(snapshot.streams.size() == 4, "all streams should be mapped");
  Expect(snapshot.streams[0].stream_id == "raw_fisheye", "stream identifier should be stable");
  Expect(snapshot.streams[0].dropped_frames == 2, "drop counter should be preserved");
  Expect(snapshot.streams[0].parse_errors == 0, "unavailable parse counter should not be invented");
  Expect(
      snapshot.streams[1].stream_id == "bev_display",
      "new SDK stream identifiers should be mapped explicitly");
  Expect(
      snapshot.streams[2].stream_id == "frame_sync",
      "frame sync SDK status should be mapped explicitly");
  auto bulk_contract = orbvi_sdk::ResolveDeviceContract(
      R"({"device_model":"orbvi-4v-lite","hardware_profile":"4v-lite","usb_transport_profile":"vendor-bulk-full"})",
      orbvi_sdk::CompatibilityMode::Current, orbvi_sdk::TransportProfile::VendorBulkFull);
  Expect(bulk_contract.ok(), "resolve Full Bulk session contract");
  // Firmware may advertise a stream used by another transport. Runtime READY
  // and deferred declarations must not override the frozen session denial.
  info.supported_streams.push_back("bev_stream");
  info.supported_streams.push_back("disparity_stream");
  info.unsupported_streams.clear();
  orbvi_sdk::StreamStatus ready_bev;
  ready_bev.stream_id = orbvi_sdk::StreamId::BevDisplay;
  ready_bev.status = "READY";
  status.streams.push_back(ready_bev);
  status.deferred_capabilities.push_back({"bev_display_stream", "WAITING", "SOURCE_NOT_READY", "other transport"});
  auto bulk_snapshot = orbvi_studio::MapOrbviStatus(info, status, time, 42, &bulk_contract.value());
  for (const auto* name : {"bev_stream", "bev_display_stream"}) {
    const auto* capability = FindCapability(bulk_snapshot, name);
    Expect(capability != nullptr && capability->state == orbvi_studio::CapabilityState::Unsupported &&
               !capability->blocked_reason.empty(), "Full Bulk denial includes reason, including aliases");
  }
  Expect(FindCapability(bulk_snapshot, "raw_fisheye_stream")->state ==
             orbvi_studio::CapabilityState::Supported, "allowed raw stream remains supported");
  Expect(FindCapability(bulk_snapshot, "disparity_stream")->state ==
             orbvi_studio::CapabilityState::Supported, "Full Bulk does not falsely block disparity");
  Expect(!orbvi_studio::ShouldActivateStream(bulk_snapshot, "bev_display"),
         "contract-denied firmware READY stream must not be subscribed");
  Expect(info.unsupported_streams.empty(), "do not mutate raw SDK device-info telemetry");

  auto split_contract = orbvi_sdk::ResolveDeviceContract(
      R"({"device_model":"orbvi-4v-lite","hardware_profile":"4v-lite","usb_transport_profile":"vendor-bulk-full","supported_streams":["imu_stream","predicted_pose_stream"]})",
      orbvi_sdk::CompatibilityMode::Current, orbvi_sdk::TransportProfile::VendorBulkFull);
  Expect(split_contract.ok(), "resolve split pose contract");
  info.supported_streams = {"predicted_pose_stream", "optimized_pose_stream"};
  for (auto id : {orbvi_sdk::StreamId::PredictedPose, orbvi_sdk::StreamId::OptimizedPose}) {
    orbvi_sdk::StreamStatus pose;
    pose.stream_id = id;
    pose.status = "READY";
    status.streams.push_back(pose);
  }
  const auto split = orbvi_studio::MapOrbviStatus(info, status, time, 42, &split_contract.value());
  Expect(orbvi_studio::ShouldActivateStream(split, "predicted_pose"),
         "advertised predicted pose is independently ready");
  Expect(!orbvi_studio::ShouldActivateStream(split, "optimized_pose"),
         "undeclared optimized pose is not enabled by firmware READY");
  Expect(FindCapability(split, "optimized_pose_stream")->state ==
             orbvi_studio::CapabilityState::Unsupported,
         "contract denial is reflected in capability status");
  return 0;
}
