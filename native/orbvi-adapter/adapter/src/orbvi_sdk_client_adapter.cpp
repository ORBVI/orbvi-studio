#include "orbvi_studio/orbvi_sdk_client_adapter.hpp"

#include <utility>

namespace orbvi_studio {
orbvi_sdk::ClientOptions MakeOrbviSdkClientOptions(OrbviSdkClientOptions options) {
  orbvi_sdk::ClientOptions sdk_options;
  sdk_options.compatibility_mode = orbvi_sdk::CompatibilityMode::Current;
  sdk_options.allow_sample_endpoint_fallback = false;
  sdk_options.device_options.transport_profile = orbvi_sdk::TransportProfile::NetworkNetwork;
  sdk_options.host = std::move(options.host);
  sdk_options.control_port = options.control_port;
  sdk_options.connect_timeout_ms = options.connect_timeout_ms;
  sdk_options.read_timeout_ms = options.read_timeout_ms;
  if (IsUsbTransport(options.endpoint.transport)) {
    sdk_options.device_options.transport_profile = orbvi_sdk::TransportProfile::VendorBulkFull;
    // USB selectors are authoritative; never retain a stale network endpoint.
    sdk_options.host.clear();
    sdk_options.control_port = 0;
    sdk_options.usb_selector.vendor_id = options.endpoint.usb_vendor_id;
    sdk_options.usb_selector.product_id = options.endpoint.usb_product_id;
    sdk_options.usb_selector.serial_number = options.endpoint.usb_serial;
  }
  return sdk_options;
}

OrbviSdkClientAdapter::OrbviSdkClientAdapter(OrbviSdkClientOptions options)
    : client_(std::make_unique<orbvi_sdk::Client>(
          MakeOrbviSdkClientOptions(options))) {}

OrbviSdkClientAdapter::~OrbviSdkClientAdapter() = default;

ClientCallResult<void> OrbviSdkClientAdapter::Connect() {
  contract_.reset();
  const auto result = client_->connect();
  if (!result.ok()) {
    return ClientCallResult<void>::Failure(result.error());
  }

  auto contract = client_->getContract();
  if (!contract.ok()) {
    client_->disconnect();
    return ClientCallResult<void>::Failure(contract.error());
  }
  contract_ = std::move(contract.value());
  return ClientCallResult<void>::Success();
}

void OrbviSdkClientAdapter::Disconnect() {
  client_->disconnect();
  contract_.reset();
}

std::optional<orbvi_sdk::DeviceContract> OrbviSdkClientAdapter::GetContract() const {
  return contract_;
}

ClientCallResult<orbvi_sdk::DeviceInfo>
OrbviSdkClientAdapter::GetDeviceInfo() {
  auto result = client_->getDeviceInfo();
  if (!result.ok()) {
    return ClientCallResult<orbvi_sdk::DeviceInfo>::Failure(
        result.error());
  }
  return ClientCallResult<orbvi_sdk::DeviceInfo>::Success(
      std::move(result.value()));
}

ClientCallResult<orbvi_sdk::DeviceStatus> OrbviSdkClientAdapter::GetStatus() {
  auto result = client_->getStatus();
  if (!result.ok()) {
    return ClientCallResult<orbvi_sdk::DeviceStatus>::Failure(
        result.error());
  }
  return ClientCallResult<orbvi_sdk::DeviceStatus>::Success(
      std::move(result.value()));
}

ClientCallResult<orbvi_sdk::TimeStatus>
OrbviSdkClientAdapter::GetTimeStatus() {
  auto result = client_->getTimeStatus();
  if (!result.ok()) {
    return ClientCallResult<orbvi_sdk::TimeStatus>::Failure(
        result.error());
  }
  return ClientCallResult<orbvi_sdk::TimeStatus>::Success(
      std::move(result.value()));
}

ClientCallResult<orbvi_sdk::CalibrationStatus>
OrbviSdkClientAdapter::GetCalibration() {
  auto result = client_->getCalibration();
  if (!result.ok()) {
    return ClientCallResult<orbvi_sdk::CalibrationStatus>::Failure(
        result.error());
  }
  return ClientCallResult<orbvi_sdk::CalibrationStatus>::Success(
      std::move(result.value()));
}

ClientCallResult<orbvi_sdk::OtaProgress>
OrbviSdkClientAdapter::GetOtaProgress() {
  auto result = client_->getOtaProgress();
  if (!result.ok()) {
    return ClientCallResult<orbvi_sdk::OtaProgress>::Failure(
        result.error());
  }
  return ClientCallResult<orbvi_sdk::OtaProgress>::Success(
      std::move(result.value()));
}

ClientCallResult<std::string> OrbviSdkClientAdapter::GetOtaLog() {
  auto result = client_->getOtaLog();
  if (!result.ok()) {
    return ClientCallResult<std::string>::Failure(
        result.error());
  }
  return ClientCallResult<std::string>::Success(
      std::move(result.value()));
}

ClientCallResult<orbvi_sdk::SubscriptionHandle>
OrbviSdkClientAdapter::Subscribe(
    orbvi_sdk::StreamId stream,
    orbvi_sdk::SubscribeOptions options,
    orbvi_sdk::FrameCallback callback) {
  if (contract_) {
    auto admitted = contract_->admit(stream);
    if (!admitted.ok()) {
      return ClientCallResult<orbvi_sdk::SubscriptionHandle>::Failure(
          admitted.error());
    }
  }
  auto result =
      client_->subscribe(stream, std::move(options), std::move(callback));
  if (!result.ok()) {
    return ClientCallResult<orbvi_sdk::SubscriptionHandle>::Failure(
        result.error());
  }
  return ClientCallResult<orbvi_sdk::SubscriptionHandle>::Success(
      std::move(result.value()));
}

ClientCallResult<orbvi_sdk::DepthSubscriptionHandle>
OrbviSdkClientAdapter::SubscribeDepthMap(
    orbvi_sdk::DepthSubscribeOptions options,
    orbvi_sdk::DepthFrameCallback callback) {
  auto result =
      client_->subscribeDepthMap(std::move(options), std::move(callback));
  if (!result.ok()) {
    return ClientCallResult<orbvi_sdk::DepthSubscriptionHandle>::Failure(
        result.error());
  }
  return ClientCallResult<orbvi_sdk::DepthSubscriptionHandle>::Success(
      std::move(result.value()));
}

}  // namespace orbvi_studio
