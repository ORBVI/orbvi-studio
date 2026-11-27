#include "orbvi_studio/orbvi_sdk_source.hpp"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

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

struct CallLog {
  int connect_calls = 0;
  int disconnect_calls = 0;
  int device_info_calls = 0;
  int status_calls = 0;
  int time_status_calls = 0;
  int calibration_calls = 0;
  int ota_progress_calls = 0;
  int ota_log_calls = 0;
};

class FakeClient final : public orbvi_studio::OrbviClientPort {
 public:
  explicit FakeClient(std::shared_ptr<CallLog> log)
      : log_(std::move(log)) {}

  void SetDeviceRefresh(
      std::string app_version,
      std::vector<std::string> supported_streams,
      std::vector<std::string> unsupported_streams,
      std::vector<orbvi_sdk::DeferredCapabilityStatus> deferred_capabilities) {
    app_version_ = std::move(app_version);
    supported_streams_ = std::move(supported_streams);
    unsupported_streams_ = std::move(unsupported_streams);
    deferred_capabilities_ = std::move(deferred_capabilities);
  }

  std::optional<orbvi_sdk::DeviceContract> contract;

  void FailNextStatus() { fail_next_status_ = true; }

  orbvi_studio::ClientCallResult<void> Connect() override {
    ++log_->connect_calls;
    return orbvi_studio::ClientCallResult<void>::Success();
  }

  std::optional<orbvi_sdk::DeviceContract> GetContract() const override {
    return contract;
  }

  void Disconnect() override {
    ++log_->disconnect_calls;
  }

  orbvi_studio::ClientCallResult<orbvi_sdk::DeviceInfo> GetDeviceInfo() override {
    ++log_->device_info_calls;
    orbvi_sdk::DeviceInfo info;
    info.device_name = "ORBVI-63";
    info.product = "ORBVI One";
    info.device_model = "ORBVI-63-M2";
    info.device_sn = "SN-000063";
    info.hardware_profile = "production";
    info.app_version = app_version_;
    info.supported_streams = supported_streams_;
    info.unsupported_streams = unsupported_streams_;
    return orbvi_studio::ClientCallResult<orbvi_sdk::DeviceInfo>::Success(
        std::move(info));
  }

  orbvi_studio::ClientCallResult<orbvi_sdk::DeviceStatus> GetStatus() override {
    ++log_->status_calls;
    if (fail_next_status_) {
      fail_next_status_ = false;
      return orbvi_studio::ClientCallResult<orbvi_sdk::DeviceStatus>::Failure(
          "read timeout", orbvi_sdk::SdkErrorCode::Timeout);
    }
    orbvi_sdk::DeviceStatus status;
    status.state = "READY";
    status.deferred_capabilities = deferred_capabilities_;
    return orbvi_studio::ClientCallResult<orbvi_sdk::DeviceStatus>::Success(
        std::move(status));
  }

  orbvi_studio::ClientCallResult<orbvi_sdk::TimeStatus> GetTimeStatus() override {
    ++log_->time_status_calls;
    orbvi_sdk::TimeStatus time;
    time.synced = true;
    time.time_source = "PTP";
    return orbvi_studio::ClientCallResult<orbvi_sdk::TimeStatus>::Success(
        std::move(time));
  }

  orbvi_studio::ClientCallResult<orbvi_sdk::CalibrationStatus>
  GetCalibration() override {
    ++log_->calibration_calls;
    orbvi_sdk::CalibrationStatus calibration;
    calibration.status = "READY";
    calibration.calibration_version = "v1.0";
    calibration.raw_json =
        R"({"status":"READY","calibration_version":"v1.0"})";
    return orbvi_studio::ClientCallResult<
        orbvi_sdk::CalibrationStatus>::Success(std::move(calibration));
  }

  orbvi_studio::ClientCallResult<orbvi_sdk::OtaProgress>
  GetOtaProgress() override {
    ++log_->ota_progress_calls;
    orbvi_sdk::OtaProgress ota;
    ota.state = "IDLE";
    ota.raw_json = R"({"state":"IDLE","progress":0})";
    return orbvi_studio::ClientCallResult<
        orbvi_sdk::OtaProgress>::Success(std::move(ota));
  }

  orbvi_studio::ClientCallResult<std::string> GetOtaLog() override {
    ++log_->ota_log_calls;
    return orbvi_studio::ClientCallResult<std::string>::Success(
        "OTA agent idle");
  }

 private:
  std::shared_ptr<CallLog> log_;
  std::string app_version_ = "0.9.0";
  std::vector<std::string> supported_streams_ = {"raw_fisheye"};
  std::vector<std::string> unsupported_streams_ = {"disparity"};
  std::vector<orbvi_sdk::DeferredCapabilityStatus> deferred_capabilities_ = {
      {"rectified_fisheye", "WAITING_CALIBRATION", "CALIBRATION_MISSING",
       "waiting for calibration"},
  };
  bool fail_next_status_ = false;
};

class FailingClient final : public orbvi_studio::OrbviClientPort {
 public:
  FailingClient(
      orbvi_sdk::SdkErrorCode code,
      std::string message,
      bool connect_ok = false)
      : code_(code), message_(std::move(message)), connect_ok_(connect_ok) {}

  orbvi_studio::ClientCallResult<void> Connect() override {
    if (connect_ok_) {
      return orbvi_studio::ClientCallResult<void>::Success();
    }
    return orbvi_studio::ClientCallResult<void>::Failure(message_, code_);
  }

  std::optional<orbvi_sdk::DeviceContract> GetContract() const override {
    return std::nullopt;
  }

  void Disconnect() override { ++disconnect_calls; }

  orbvi_studio::ClientCallResult<orbvi_sdk::DeviceInfo> GetDeviceInfo() override {
    return Fail<orbvi_sdk::DeviceInfo>();
  }
  orbvi_studio::ClientCallResult<orbvi_sdk::DeviceStatus> GetStatus() override {
    return Fail<orbvi_sdk::DeviceStatus>();
  }
  orbvi_studio::ClientCallResult<orbvi_sdk::TimeStatus> GetTimeStatus() override {
    return Fail<orbvi_sdk::TimeStatus>();
  }
  orbvi_studio::ClientCallResult<orbvi_sdk::CalibrationStatus>
  GetCalibration() override {
    return Fail<orbvi_sdk::CalibrationStatus>();
  }
  orbvi_studio::ClientCallResult<orbvi_sdk::OtaProgress>
  GetOtaProgress() override {
    return Fail<orbvi_sdk::OtaProgress>();
  }
  orbvi_studio::ClientCallResult<std::string> GetOtaLog() override {
    return Fail<std::string>();
  }

  int disconnect_calls = 0;

 private:
  template <typename T>
  orbvi_studio::ClientCallResult<T> Fail() const {
    return orbvi_studio::ClientCallResult<T>::Failure(message_, code_);
  }

  orbvi_sdk::SdkErrorCode code_;
  std::string message_;
  bool connect_ok_ = false;
};

}  // namespace

int main() {
  auto steady_now = std::chrono::steady_clock::time_point{};
  orbvi_studio::OrbviSdkSourceOptions source_options;
  source_options.steady_now = [&steady_now]() { return steady_now; };
  {
    auto uvc_log = std::make_shared<CallLog>();
    orbvi_studio::OrbviSdkSourceOptions uvc_options;
    uvc_options.transport = orbvi_studio::DeviceTransport::Uvc;
    uvc_options.uvc_product = "4v-lite";
    uvc_options.usb_serial = "SERIAL-001";
    orbvi_studio::OrbviSdkSource uvc_source(
        std::make_unique<FakeClient>(uvc_log), uvc_options);
    const auto result = uvc_source.ReadStatus();
    Expect(result.ok && result.snapshot.device_sn == "SERIAL-001" &&
               result.snapshot.streams.size() == 1 &&
               result.snapshot.streams.front().stream_id == "raw_fisheye",
           "UVC source should expose raw stream without control plane");
    Expect(result.snapshot.product.empty() &&
               result.snapshot.device_model == "UVC-only (product identity unavailable)",
           "UVC product selector must not become verified device identity");
    Expect(uvc_log->connect_calls == 1 && uvc_log->device_info_calls == 0 &&
               uvc_log->status_calls == 0 && uvc_log->time_status_calls == 0,
           "UVC source must not access network control-plane APIs");
  }
  {
    auto bulk_log = std::make_shared<CallLog>();
    auto bulk_client = std::make_unique<FakeClient>(bulk_log);
    auto contract = orbvi_sdk::ResolveDeviceContract(
        R"({"device_model":"orbvi-4v-lite","hardware_profile":"4v-lite","usb_transport_profile":"vendor-bulk-full"})",
        orbvi_sdk::CompatibilityMode::Current, orbvi_sdk::TransportProfile::VendorBulkFull);
    Expect(contract.ok(), "Full Bulk mock uses actual SDK contract");
    bulk_client->contract = contract.value();
    auto bulk_options = source_options;
    bulk_options.transport = orbvi_studio::DeviceTransport::Bulk;
    orbvi_studio::OrbviSdkSource bulk_source(std::move(bulk_client), bulk_options);
    const auto result = bulk_source.ReadStatus();
    Expect(result.ok && bulk_log->connect_calls == 1 && bulk_log->device_info_calls == 1 &&
               bulk_log->status_calls == 1 && bulk_log->time_status_calls == 1,
           "Full Bulk must use SDK control plane, never identity-free UVC branch");
    const auto* bev = FindCapability(result.snapshot, "bev_display_stream");
    Expect(bev != nullptr && bev->state == orbvi_studio::CapabilityState::Unsupported,
           "source publishes frozen transport capabilities");
  }
  auto first_log = std::make_shared<CallLog>();
  auto client = std::make_unique<FakeClient>(first_log);
  orbvi_studio::OrbviSdkSource source(
      std::move(client), source_options);

  const auto first = source.ReadStatus();
  const auto second = source.ReadStatus();

  Expect(first.ok, "first status poll should connect and succeed");
  Expect(second.ok, "second status poll should reuse the connection");
  Expect(first.snapshot.device_name == "ORBVI-63", "public device status should be mapped");
  Expect(
      first.snapshot.device_model == "ORBVI-63-M2" &&
          first.snapshot.device_sn == "SN-000063",
      "public device status should expose model and serial number");
  Expect(
      !first.snapshot.sdk_version.empty(),
      "public device status should expose the linked SDK version");
  Expect(
      first.snapshot.capabilities.size() == 3,
      "public device status should expose the SDK capability list");
  Expect(
      FindCapability(first.snapshot, "raw_fisheye") != nullptr &&
          FindCapability(first.snapshot, "raw_fisheye")->state ==
              orbvi_studio::CapabilityState::Supported,
      "supported SDK capabilities should be exposed");
  Expect(
      FindCapability(first.snapshot, "rectified_fisheye") != nullptr &&
          FindCapability(first.snapshot, "rectified_fisheye")->state ==
              orbvi_studio::CapabilityState::TemporarilyUnavailable,
      "deferred SDK capabilities should be exposed as temporarily unavailable");
  Expect(first.snapshot.time_synced, "public time status should be mapped");
  Expect(
      first.telemetry.size() == 6,
      "all SDK control-plane outputs should be exposed as telemetry");
  Expect(
      first.telemetry[0].topic == "/orbvi/sdk/device_info" &&
          first.telemetry[1].topic == "/orbvi/sdk/device_status" &&
          first.telemetry[2].topic == "/orbvi/sdk/time_status" &&
          first.telemetry[3].topic == "/orbvi/sdk/calibration" &&
          first.telemetry[4].topic == "/orbvi/sdk/ota/progress" &&
          first.telemetry[5].topic == "/orbvi/sdk/ota/log",
      "SDK telemetry topics should be stable and complete");
  Expect(first_log->connect_calls == 1, "connected client should not reconnect per poll");
  Expect(first_log->disconnect_calls == 0, "healthy polling should not disconnect");
  Expect(
      first_log->status_calls == 2,
      "device status should remain a fast control-plane poll");
  Expect(
      first_log->device_info_calls == 1 &&
          first_log->time_status_calls == 1 &&
          first_log->calibration_calls == 1 &&
          first_log->ota_progress_calls == 1 &&
          first_log->ota_log_calls == 1,
      "slow control-plane resources should be cached between immediate polls");

  steady_now += std::chrono::seconds(2);
  const auto after_two_seconds = source.ReadStatus();
  Expect(after_two_seconds.ok, "cached source should refresh OTA progress");
  Expect(
      first_log->ota_progress_calls == 2 &&
          first_log->time_status_calls == 1 &&
          first_log->ota_log_calls == 1 &&
          first_log->calibration_calls == 1,
      "only OTA progress should refresh after two seconds");

  steady_now += std::chrono::seconds(3);
  const auto after_five_seconds = source.ReadStatus();
  Expect(after_five_seconds.ok, "cached source should refresh five-second data");
  Expect(
      first_log->time_status_calls == 2 &&
          first_log->ota_progress_calls == 3 &&
          first_log->ota_log_calls == 2 &&
          first_log->calibration_calls == 1,
      "time, OTA progress, and OTA log should refresh after five seconds");

  steady_now += std::chrono::seconds(25);
  const auto after_thirty_seconds = source.ReadStatus();
  Expect(
      after_thirty_seconds.ok,
      "cached source should refresh calibration after thirty seconds");
  Expect(
      first_log->device_info_calls == 1 &&
          first_log->calibration_calls == 2,
      "device info should remain cached while calibration refreshes");

  auto second_log = std::make_shared<CallLog>();
  source.ReplaceClient(std::make_unique<FakeClient>(second_log));
  Expect(
      first_log->disconnect_calls == 1,
      "replacing a connected client should disconnect the old endpoint");
  const auto after_replace = source.ReadStatus();
  Expect(after_replace.ok, "replacement client should serve the next poll");
  Expect(
      second_log->connect_calls == 1,
      "replacement client should connect exactly once");
  source.Disconnect();
  Expect(
      second_log->disconnect_calls == 1,
      "explicit disconnect should close the active client");
  const auto after_disconnect = source.ReadStatus();
  Expect(
      after_disconnect.ok && second_log->connect_calls == 2,
      "a later status poll should reconnect after an explicit disconnect");

  orbvi_studio::OrbviSdkSource connect_failure(
      std::make_unique<FailingClient>(
          orbvi_sdk::SdkErrorCode::ConnectionFailed, "connect failed"));
  const auto connect_result = connect_failure.ReadStatus();
  Expect(!connect_result.ok, "unreachable device should fail the control plane");
  Expect(
      connect_result.error_code == "CONNECTION_FAILED",
      "connect failure should preserve ConnectionFailed");
  Expect(
      connect_result.error.find("connect failed") != std::string::npos,
      "connect failure should keep the original SDK detail for logs");

  auto status_client = std::make_unique<FailingClient>(
      orbvi_sdk::SdkErrorCode::Timeout, "read timeout", true);
  auto* status_client_ptr = status_client.get();
  orbvi_studio::OrbviSdkSource status_failure(std::move(status_client));
  const auto status_result = status_failure.ReadStatus();
  Expect(!status_result.ok, "control-plane timeout should fail the poll");
  Expect(
      status_result.error_code == "TIMEOUT",
      "status timeout should preserve Timeout rather than ConnectionFailed");
  Expect(
      status_client_ptr->disconnect_calls == 1,
      "control-plane failure should disconnect the SDK client");

  auto refresh_log = std::make_shared<CallLog>();
  auto refresh_client = std::make_unique<FakeClient>(refresh_log);
  auto* refresh_client_ptr = refresh_client.get();
  orbvi_studio::OrbviSdkSource refresh_source(
      std::move(refresh_client), source_options);
  const auto before_refresh = refresh_source.ReadStatus();
  Expect(
      before_refresh.ok && before_refresh.snapshot.app_version == "0.9.0",
      "initial connection should cache the first reported version and capabilities");

  refresh_client_ptr->SetDeviceRefresh(
      "1.0.0",
      {"imu", "bev_display"},
      {"lidar_point_cloud"},
      {{"imu", "DEFERRED", "WAITING_FOR_CALIBRATION", "retry later"}});
  refresh_client_ptr->FailNextStatus();
  const auto disconnected = refresh_source.ReadStatus();
  Expect(!disconnected.ok, "a control-plane failure should end the connection");

  const auto after_refresh = refresh_source.ReadStatus();
  Expect(after_refresh.ok, "the next poll should reconnect automatically");
  Expect(
      refresh_log->connect_calls == 2 && refresh_log->device_info_calls == 2,
      "reconnection should fetch basic information again");
  Expect(
      after_refresh.snapshot.app_version == "1.0.0",
      "reconnection should refresh the device software version");
  Expect(
      FindCapability(after_refresh.snapshot, "imu") != nullptr &&
          FindCapability(after_refresh.snapshot, "imu")->state ==
              orbvi_studio::CapabilityState::TemporarilyUnavailable,
      "reconnection should refresh deferred capabilities");
  Expect(
      FindCapability(after_refresh.snapshot, "raw_fisheye") == nullptr,
      "stale capabilities from the previous connection should be discarded");
  return 0;
}
