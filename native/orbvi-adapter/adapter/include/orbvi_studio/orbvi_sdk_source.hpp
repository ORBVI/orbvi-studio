#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "orbvi_studio/ports.hpp"
#include "orbvi_studio/device_connection.hpp"
#include "orbvi_sdk/device_info.hpp"
#include "orbvi_sdk/device_contract.hpp"

namespace orbvi_studio {

template <typename T>
struct ClientCallResult {
  bool ok = false;
  T value{};
  std::string error;
  orbvi_sdk::SdkErrorCode error_code = orbvi_sdk::SdkErrorCode::Ok;

  static ClientCallResult Success(T result_value) {
    ClientCallResult result;
    result.ok = true;
    result.value = std::move(result_value);
    return result;
  }

  static ClientCallResult Failure(
      std::string message,
      orbvi_sdk::SdkErrorCode code = orbvi_sdk::SdkErrorCode::Ok) {
    ClientCallResult result;
    result.error = std::move(message);
    result.error_code = code;
    return result;
  }

  static ClientCallResult Failure(orbvi_sdk::SdkError error) {
    return Failure(std::move(error.message), error.code);
  }
};

template <>
struct ClientCallResult<void> {
  bool ok = false;
  std::string error;
  orbvi_sdk::SdkErrorCode error_code = orbvi_sdk::SdkErrorCode::Ok;

  static ClientCallResult Success() {
    ClientCallResult result;
    result.ok = true;
    return result;
  }

  static ClientCallResult Failure(
      std::string message,
      orbvi_sdk::SdkErrorCode code = orbvi_sdk::SdkErrorCode::Ok) {
    ClientCallResult result;
    result.error = std::move(message);
    result.error_code = code;
    return result;
  }

  static ClientCallResult Failure(orbvi_sdk::SdkError error) {
    return Failure(std::move(error.message), error.code);
  }
};

class OrbviClientPort {
 public:
  virtual ~OrbviClientPort() = default;

  virtual ClientCallResult<void> Connect() = 0;
  virtual void Disconnect() = 0;
  virtual std::optional<orbvi_sdk::DeviceContract> GetContract() const = 0;
  virtual ClientCallResult<orbvi_sdk::DeviceInfo> GetDeviceInfo() = 0;
  virtual ClientCallResult<orbvi_sdk::DeviceStatus> GetStatus() = 0;
  virtual ClientCallResult<orbvi_sdk::TimeStatus> GetTimeStatus() = 0;
  virtual ClientCallResult<orbvi_sdk::CalibrationStatus> GetCalibration() = 0;
  virtual ClientCallResult<orbvi_sdk::OtaProgress> GetOtaProgress() = 0;
  virtual ClientCallResult<std::string> GetOtaLog() = 0;
};

struct OrbviSdkSourceOptions {
  DeviceTransport transport = DeviceTransport::Network;
  std::string uvc_product = "4v-lite";
  std::string usb_serial;
  std::chrono::milliseconds time_status_refresh_interval{5000};
  std::chrono::milliseconds calibration_refresh_interval{30000};
  std::chrono::milliseconds ota_progress_refresh_interval{2000};
  std::chrono::milliseconds ota_log_refresh_interval{5000};
  std::function<std::chrono::steady_clock::time_point()> steady_now =
      []() { return std::chrono::steady_clock::now(); };
};

class OrbviSdkSource final : public OrbviSource {
 public:
  explicit OrbviSdkSource(
      std::unique_ptr<OrbviClientPort> client,
      OrbviSdkSourceOptions options = {});
  ~OrbviSdkSource() override;

  SourceReadResult ReadStatus() override;
  void Disconnect();
  void ReplaceClient(std::unique_ptr<OrbviClientPort> client);
  void SetEndpoint(const DeviceEndpoint& endpoint);

 private:
  SourceReadResult FailAndDisconnect(
      std::string stage,
      std::string error,
      orbvi_sdk::SdkErrorCode code);
  void ResetCache();

  std::unique_ptr<OrbviClientPort> client_;
  OrbviSdkSourceOptions options_;
  bool connected_ = false;
  std::optional<orbvi_sdk::DeviceInfo> device_info_;
  std::optional<orbvi_sdk::TimeStatus> time_status_;
  std::optional<orbvi_sdk::CalibrationStatus> calibration_;
  std::optional<orbvi_sdk::OtaProgress> ota_progress_;
  std::optional<std::string> ota_log_;
  std::string calibration_error_;
  std::string ota_progress_error_;
  std::string ota_log_error_;
  bool calibration_refreshed_ = false;
  bool ota_progress_refreshed_ = false;
  bool ota_log_refreshed_ = false;
  std::chrono::steady_clock::time_point next_time_status_refresh_{};
  std::chrono::steady_clock::time_point next_calibration_refresh_{};
  std::chrono::steady_clock::time_point next_ota_progress_refresh_{};
  std::chrono::steady_clock::time_point next_ota_log_refresh_{};
};

}  // namespace orbvi_studio
