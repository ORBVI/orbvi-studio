#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "orbvi_studio/orbvi_sdk_source.hpp"
#include "orbvi_sdk/client.hpp"

namespace orbvi_studio {

struct OrbviSdkClientOptions {
  DeviceEndpoint endpoint;
  std::string host = "127.0.0.1";
  std::uint16_t control_port = 18088;
  std::uint32_t connect_timeout_ms = 2000;
  std::uint32_t read_timeout_ms = 2000;
};

// Explicit Current-only options; no legacy or transport fallback.
orbvi_sdk::ClientOptions MakeOrbviSdkClientOptions(OrbviSdkClientOptions options);

class OrbviSdkClientAdapter final : public OrbviClientPort {
 public:
  explicit OrbviSdkClientAdapter(OrbviSdkClientOptions options);
  ~OrbviSdkClientAdapter() override;

  ClientCallResult<void> Connect() override;
  void Disconnect() override;
  std::optional<orbvi_sdk::DeviceContract> GetContract() const override;
  ClientCallResult<orbvi_sdk::DeviceInfo> GetDeviceInfo() override;
  ClientCallResult<orbvi_sdk::DeviceStatus> GetStatus() override;
  ClientCallResult<orbvi_sdk::TimeStatus> GetTimeStatus() override;
  ClientCallResult<orbvi_sdk::CalibrationStatus> GetCalibration() override;
  ClientCallResult<orbvi_sdk::OtaProgress> GetOtaProgress() override;
  ClientCallResult<std::string> GetOtaLog() override;
  ClientCallResult<orbvi_sdk::SubscriptionHandle> Subscribe(
      orbvi_sdk::StreamId stream,
      orbvi_sdk::SubscribeOptions options,
      orbvi_sdk::FrameCallback callback);
  ClientCallResult<orbvi_sdk::DepthSubscriptionHandle> SubscribeDepthMap(
      orbvi_sdk::DepthSubscribeOptions options,
      orbvi_sdk::DepthFrameCallback callback);

 private:
  std::unique_ptr<orbvi_sdk::Client> client_;
  bool uvc_only_ = false;
  std::optional<orbvi_sdk::DeviceContract> contract_;
};

}  // namespace orbvi_studio
