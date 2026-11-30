#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

#include "orbvi_studio/model.hpp"

namespace orbvi_studio {

inline constexpr char kDeviceConnectionCommandTopic[] = "/orbvi/bridge/connect";
inline constexpr char kDeviceConnectionCommandSchema[] =
    "orbvi.DeviceConnectionCommand";
inline constexpr char kDeviceConnectionStatusTopic[] =
    "/orbvi/bridge/connection";
inline constexpr char kDeviceConnectionStatusSchema[] =
    "orbvi.DeviceConnectionStatus";

enum class DeviceTransport {
  Network,
  Uvc,
  UvcVendorBulk,
  Bulk,
};

inline constexpr bool IsUsbTransport(DeviceTransport transport) {
  return transport == DeviceTransport::Uvc ||
         transport == DeviceTransport::UvcVendorBulk ||
         transport == DeviceTransport::Bulk;
}

std::string_view ToString(DeviceTransport transport);
bool ParseDeviceTransport(std::string_view value, DeviceTransport* transport);

struct DeviceEndpoint {
  // Keep host/port first so existing aggregate initialization remains valid.
  std::string host;
  std::uint16_t port = 18088;
  DeviceTransport transport = DeviceTransport::Network;
  std::uint16_t usb_vendor_id = 0;
  std::uint16_t usb_product_id = 0;
  std::string usb_serial;
  std::string uvc_product = "4v-lite";
};

struct DeviceConnectionCommand {
  std::string action = "connect";
  std::string request_id;
  DeviceTransport transport = DeviceTransport::Network;
  std::string host;
  std::uint16_t port = 18088;
  std::uint16_t usb_vendor_id = 0;
  std::uint16_t usb_product_id = 0;
  std::string usb_serial;
  std::string uvc_product = "4v-lite";
};

struct DeviceConnectionCommandResult {
  bool ok = false;
  DeviceConnectionCommand value;
  std::string error;

  static DeviceConnectionCommandResult Success(
      DeviceConnectionCommand command) {
    DeviceConnectionCommandResult result;
    result.ok = true;
    result.value = std::move(command);
    return result;
  }

  static DeviceConnectionCommandResult Failure(std::string message) {
    DeviceConnectionCommandResult result;
    result.error = std::move(message);
    return result;
  }
};

struct DeviceConnectionStatus {
  std::string request_id;
  DeviceTransport transport = DeviceTransport::Network;
  std::string host;
  std::uint16_t port = 18088;
  std::uint16_t usb_vendor_id = 0;
  std::uint16_t usb_product_id = 0;
  std::string usb_serial;
  std::string uvc_product;
  std::string state;
  std::string message;
  std::string error_code;
  std::uint64_t timestamp_ns = 0;
};

class DeviceConnectionCommandInbox {
 public:
  bool RegisterChannel(
      std::uint32_t client_id,
      std::uint32_t channel_id,
      std::string_view topic,
      std::string_view schema_name,
      std::string_view encoding);
  void UnregisterChannel(
      std::uint32_t client_id,
      std::uint32_t channel_id);
  void ReceiveMessage(
      std::uint32_t client_id,
      std::uint32_t channel_id,
      std::string_view payload);
  std::optional<DeviceConnectionCommandResult> TakeLatest();

 private:
  static std::uint64_t ChannelKey(
      std::uint32_t client_id,
      std::uint32_t channel_id);

  std::mutex mutex_;
  std::unordered_set<std::uint64_t> command_channels_;
  std::optional<DeviceConnectionCommandResult> latest_;
};

DeviceConnectionCommandResult ParseDeviceConnectionCommand(
    const std::string& payload);
EncodedMessage EncodeDeviceConnectionStatus(
    const DeviceConnectionStatus& status);

}  // namespace orbvi_studio
