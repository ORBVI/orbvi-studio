#include "orbvi_studio/orbvi_sdk_source.hpp"

#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <utility>

#include "orbvi_studio/orbvi_status_mapper.hpp"
#include "orbvi_studio/sdk_telemetry_mapper.hpp"
#include "orbvi_sdk/version.hpp"

namespace orbvi_studio {
namespace {

std::uint64_t NowEpochNanoseconds() {
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

}  // namespace

OrbviSdkSource::OrbviSdkSource(
    std::unique_ptr<OrbviClientPort> client,
    OrbviSdkSourceOptions options)
    : client_(std::move(client)), options_(std::move(options)) {
  if (!client_) {
    throw std::invalid_argument("ORBVI client must not be null");
  }
  if (!options_.steady_now) {
    options_.steady_now =
        []() { return std::chrono::steady_clock::now(); };
  }
}

OrbviSdkSource::~OrbviSdkSource() {
  if (connected_) {
    client_->Disconnect();
  }
}

SourceReadResult OrbviSdkSource::ReadStatus() {
  if (!connected_) {
    auto connected = client_->Connect();
    if (!connected.ok) {
      return SourceReadResult::Failure(
          "connect: " + connected.error,
          orbvi_sdk::ToString(connected.error_code));
    }
    connected_ = true;
  }

  if (options_.transport == DeviceTransport::Uvc) {
    DeviceSnapshot snapshot;
    snapshot.device_name = "ORBVI UVC";
    snapshot.device_model = "UVC-only (product identity unavailable)";
    snapshot.device_sn = options_.usb_serial;
    snapshot.sdk_version = ORBVI_SDK_VERSION;
    snapshot.state = "READY";
    snapshot.timestamp_ns = NowEpochNanoseconds();
    snapshot.streams.push_back({"raw_fisheye", "ready"});
    return SourceReadResult::Success(std::move(snapshot));
  }

  const auto steady_now = options_.steady_now();
  if (!device_info_.has_value()) {
    auto info = client_->GetDeviceInfo();
    if (!info.ok) {
      return FailAndDisconnect(
          "device info", std::move(info.error), info.error_code);
    }
    device_info_ = std::move(info.value);
  }

  auto status = client_->GetStatus();
  if (!status.ok) {
    return FailAndDisconnect(
        "device status", std::move(status.error), status.error_code);
  }

  if (!time_status_.has_value() ||
      steady_now >= next_time_status_refresh_) {
    auto time = client_->GetTimeStatus();
    if (!time.ok) {
      return FailAndDisconnect(
          "time status", std::move(time.error), time.error_code);
    }
    time_status_ = std::move(time.value);
    next_time_status_refresh_ =
        steady_now + options_.time_status_refresh_interval;
  }

  const auto timestamp_ns = NowEpochNanoseconds();
  std::vector<EncodedMessage> telemetry;
  telemetry.reserve(6);
  telemetry.push_back(EncodeSdkDeviceInfo(*device_info_, timestamp_ns));
  telemetry.push_back(EncodeSdkDeviceStatus(status.value, timestamp_ns));
  telemetry.push_back(EncodeSdkTimeStatus(*time_status_, timestamp_ns));

  if (!calibration_refreshed_ ||
      steady_now >= next_calibration_refresh_) {
    auto calibration = client_->GetCalibration();
    calibration_refreshed_ = true;
    next_calibration_refresh_ =
        steady_now + options_.calibration_refresh_interval;
    if (calibration.ok) {
      calibration_ = std::move(calibration.value);
      calibration_error_.clear();
    } else {
      calibration_.reset();
      calibration_error_ = std::move(calibration.error);
    }
  }
  telemetry.push_back(
      calibration_.has_value()
          ? EncodeSdkCalibration(*calibration_, timestamp_ns)
          : EncodeSdkTelemetryError(
                "/orbvi/sdk/calibration",
                "orbvi.SdkCalibration",
                calibration_error_,
                timestamp_ns));

  if (!ota_progress_refreshed_ ||
      steady_now >= next_ota_progress_refresh_) {
    auto ota_progress = client_->GetOtaProgress();
    ota_progress_refreshed_ = true;
    next_ota_progress_refresh_ =
        steady_now + options_.ota_progress_refresh_interval;
    if (ota_progress.ok) {
      ota_progress_ = std::move(ota_progress.value);
      ota_progress_error_.clear();
    } else {
      ota_progress_.reset();
      ota_progress_error_ = std::move(ota_progress.error);
    }
  }
  telemetry.push_back(
      ota_progress_.has_value()
          ? EncodeSdkOtaProgress(*ota_progress_, timestamp_ns)
          : EncodeSdkTelemetryError(
                "/orbvi/sdk/ota/progress",
                "orbvi.SdkOtaProgress",
                ota_progress_error_,
                timestamp_ns));

  if (!ota_log_refreshed_ ||
      steady_now >= next_ota_log_refresh_) {
    auto ota_log = client_->GetOtaLog();
    ota_log_refreshed_ = true;
    next_ota_log_refresh_ =
        steady_now + options_.ota_log_refresh_interval;
    if (ota_log.ok) {
      ota_log_ = std::move(ota_log.value);
      ota_log_error_.clear();
    } else {
      ota_log_.reset();
      ota_log_error_ = std::move(ota_log.error);
    }
  }
  telemetry.push_back(
      ota_log_.has_value()
          ? EncodeSdkOtaLog(*ota_log_, timestamp_ns)
          : EncodeSdkTelemetryError(
                "/orbvi/sdk/ota/log",
                "orbvi.SdkOtaLog",
                ota_log_error_,
                timestamp_ns));

  const auto contract = client_->GetContract();
  return SourceReadResult::Success(
      MapOrbviStatus(
          *device_info_,
          status.value,
          *time_status_,
          timestamp_ns,
          contract.has_value() ? &*contract : nullptr),
      std::move(telemetry));
}

void OrbviSdkSource::Disconnect() {
  client_->Disconnect();
  connected_ = false;
  ResetCache();
}

void OrbviSdkSource::SetEndpoint(const DeviceEndpoint& endpoint) {
  options_.transport = endpoint.transport;
  options_.uvc_product = endpoint.uvc_product;
  options_.usb_serial = endpoint.usb_serial;
}

void OrbviSdkSource::ReplaceClient(
    std::unique_ptr<OrbviClientPort> client) {
  if (!client) {
    throw std::invalid_argument("ORBVI client must not be null");
  }
  if (connected_) {
    client_->Disconnect();
  }
  client_ = std::move(client);
  connected_ = false;
  ResetCache();
}

SourceReadResult OrbviSdkSource::FailAndDisconnect(
    std::string stage,
    std::string error,
    orbvi_sdk::SdkErrorCode code) {
  client_->Disconnect();
  connected_ = false;
  ResetCache();
  return SourceReadResult::Failure(
      std::move(stage) + ": " + std::move(error),
      orbvi_sdk::ToString(code));
}

void OrbviSdkSource::ResetCache() {
  device_info_.reset();
  time_status_.reset();
  calibration_.reset();
  ota_progress_.reset();
  ota_log_.reset();
  calibration_error_.clear();
  ota_progress_error_.clear();
  ota_log_error_.clear();
  calibration_refreshed_ = false;
  ota_progress_refreshed_ = false;
  ota_log_refreshed_ = false;
  next_time_status_refresh_ = {};
  next_calibration_refresh_ = {};
  next_ota_progress_refresh_ = {};
  next_ota_log_refresh_ = {};
}

}  // namespace orbvi_studio
