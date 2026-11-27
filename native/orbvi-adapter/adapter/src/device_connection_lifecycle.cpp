#include "orbvi_studio/device_connection_lifecycle.hpp"

#include <algorithm>
#include <utility>

namespace orbvi_studio {
namespace {

std::string UsbModeLabel(const DeviceEndpoint& endpoint) {
  if (endpoint.transport == DeviceTransport::Bulk) return "USB Full Bulk";
  if (endpoint.transport == DeviceTransport::UvcVendorBulk) return "USB UVC + Bulk";
  return "UVC " + endpoint.uvc_product;
}

std::string ConnectingMessage(const DeviceEndpoint& endpoint) {
  if (IsUsbTransport(endpoint.transport)) {
    return "正在连接 " + UsbModeLabel(endpoint) + " 设备" +
           "（USB " + std::to_string(endpoint.usb_vendor_id) + ":" +
           std::to_string(endpoint.usb_product_id) + "，序列号 " +
           endpoint.usb_serial + "）";
  }
  return "正在连接 " + endpoint.host + ":" +
         std::to_string(endpoint.port);
}

std::string FormatRetryDelay(std::chrono::milliseconds delay) {
  if (delay.count() >= 1000 && delay.count() % 1000 == 0) {
    return std::to_string(delay.count() / 1000) + " 秒";
  }
  return std::to_string(delay.count()) + " ms";
}

}  // namespace

DeviceConnectionLifecycle::DeviceConnectionLifecycle(
    DeviceEndpoint endpoint,
    ReconnectPolicy policy)
    : endpoint_(std::move(endpoint)), policy_(policy) {
  if (policy_.initial_delay <= std::chrono::milliseconds::zero()) {
    policy_.initial_delay = std::chrono::milliseconds(1000);
  }
  if (policy_.maximum_attempts == 0) {
    policy_.maximum_attempts = 1;
  }
  if (policy_.maximum_delay < policy_.initial_delay) {
    policy_.maximum_delay = policy_.initial_delay;
  }
  message_ = ConnectingMessage(endpoint_);
}

void DeviceConnectionLifecycle::RequestConnect(
    std::string request_id,
    DeviceEndpoint endpoint,
    TimePoint now) {
  request_id_ = std::move(request_id);
  endpoint_ = std::move(endpoint);
  state_ = "connecting";
  message_ = ConnectingMessage(endpoint_);
  error_code_.clear();
  polling_enabled_ = true;
  ResetRetry(now);
}

void DeviceConnectionLifecycle::RequestDisconnect(std::string request_id) {
  request_id_ = std::move(request_id);
  state_ = "disconnected";
  message_ = "设备已断开";
  error_code_.clear();
  polling_enabled_ = false;
  retry_attempt_ = 0;
  retry_delay_ = std::chrono::milliseconds::zero();
  next_poll_ = TimePoint{};
}

void DeviceConnectionLifecycle::RecordPollFailure(
    std::string error,
    TimePoint now,
    std::string error_code) {
  if (!polling_enabled_) {
    return;
  }
  ++retry_attempt_;
  error_code_ = std::move(error_code);
  if (retry_attempt_ >= policy_.maximum_attempts) {
    state_ = "error";
    message_ = std::move(error) + "（已尝试 " +
               std::to_string(retry_attempt_) + " 次，请检查设备后重新连接）";
    polling_enabled_ = false;
    next_poll_ = TimePoint{};
    return;
  }
  retry_delay_ =
      retry_delay_ <= std::chrono::milliseconds::zero()
          ? policy_.initial_delay
          : std::min(retry_delay_ * 2, policy_.maximum_delay);
  next_poll_ = now + retry_delay_;
  state_ = "retrying";
  message_ = std::move(error);
  message_ += "（第 " + std::to_string(retry_attempt_) + "/" +
              std::to_string(policy_.maximum_attempts) + " 次失败，将在 ";
  message_ += FormatRetryDelay(retry_delay_);
  message_ += "后重试）";
}

bool DeviceConnectionLifecycle::BeginRetry() {
  if (!polling_enabled_ || state_ != "retrying") {
    return false;
  }
  state_ = "connecting";
  message_ = "正在重试连接 " +
             (IsUsbTransport(endpoint_.transport)
                  ? UsbModeLabel(endpoint_) +
                        "（USB 序列号 " +
                        endpoint_.usb_serial + "）"
                  : endpoint_.host + ":" +
                        std::to_string(endpoint_.port)) +
             "（第 " + std::to_string(retry_attempt_ + 1) + "/" +
             std::to_string(policy_.maximum_attempts) + " 次）";
  error_code_.clear();
  return true;
}

void DeviceConnectionLifecycle::RecordPollSuccess(
    std::string message,
    std::string error_code) {
  if (!polling_enabled_) {
    return;
  }
  state_ = "connected";
  message_ = std::move(message);
  error_code_ = std::move(error_code);
  retry_attempt_ = 0;
  retry_delay_ = std::chrono::milliseconds::zero();
  next_poll_ = TimePoint{};
}

bool DeviceConnectionLifecycle::polling_enabled() const {
  return polling_enabled_;
}

bool DeviceConnectionLifecycle::poll_due(TimePoint now) const {
  return polling_enabled_ &&
         (next_poll_ == TimePoint{} || now >= next_poll_);
}

const DeviceEndpoint& DeviceConnectionLifecycle::endpoint() const {
  return endpoint_;
}

const std::string& DeviceConnectionLifecycle::state() const {
  return state_;
}

std::uint32_t DeviceConnectionLifecycle::retry_attempt() const {
  return retry_attempt_;
}

DeviceConnectionStatus DeviceConnectionLifecycle::Status(
    std::uint64_t timestamp_ns) const {
  DeviceConnectionStatus status;
  status.request_id = request_id_;
  status.transport = endpoint_.transport;
  status.host = endpoint_.host;
  status.port = endpoint_.port;
  status.usb_vendor_id = endpoint_.usb_vendor_id;
  status.usb_product_id = endpoint_.usb_product_id;
  status.usb_serial = endpoint_.usb_serial;
  status.uvc_product = endpoint_.uvc_product;
  status.state = state_;
  status.message = message_;
  status.error_code = error_code_;
  status.timestamp_ns = timestamp_ns;
  return status;
}

void DeviceConnectionLifecycle::ResetRetry(TimePoint now) {
  retry_attempt_ = 0;
  retry_delay_ = std::chrono::milliseconds::zero();
  next_poll_ = now;
}

}  // namespace orbvi_studio
