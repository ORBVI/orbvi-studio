#include "orbvi_studio/device_connection.hpp"

#include <cctype>
#include <charconv>
#include <cstddef>
#include <iomanip>
#include <sstream>
#include <string_view>

namespace orbvi_studio {
namespace {

constexpr std::string_view kConnectionStatusSchema = R"({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "title": "orbvi.DeviceConnectionStatus",
  "type": "object",
  "required": ["request_id", "transport", "host", "port", "state", "message"],
  "properties": {
    "request_id": {"type": "string"},
    "transport": {"type": "string", "enum": ["network", "uvc", "uvc-vendor-bulk", "bulk"]},
    "host": {"type": "string"},
    "port": {"type": "integer", "minimum": 0, "maximum": 65535},
    "usb_vendor_id": {"type": "integer", "minimum": 0, "maximum": 65535},
    "usb_product_id": {"type": "integer", "minimum": 0, "maximum": 65535},
    "usb_serial": {"type": "string"},
    "uvc_product": {"type": "string"},
    "state": {
      "type": "string",
      "enum": ["connecting", "connected", "retrying", "disconnecting", "disconnected", "error"]
    },
    "message": {"type": "string"},
    "error_code": {"type": "string"}
  },
  "additionalProperties": false
})";

std::size_t SkipWhitespace(std::string_view value, std::size_t offset) {
  while (offset < value.size() &&
         std::isspace(static_cast<unsigned char>(value[offset])) != 0) {
    ++offset;
  }
  return offset;
}

bool FindFieldValue(
    std::string_view payload,
    std::string_view field,
    std::size_t* offset) {
  const std::string quoted = "\"" + std::string(field) + "\"";
  const auto key = payload.find(quoted);
  if (key == std::string_view::npos) {
    return false;
  }
  const auto colon = payload.find(':', key + quoted.size());
  if (colon == std::string_view::npos) {
    return false;
  }
  *offset = SkipWhitespace(payload, colon + 1);
  return true;
}

bool ParseJsonString(
    std::string_view payload,
    std::size_t offset,
    std::string* value) {
  if (offset >= payload.size() || payload[offset] != '"') {
    return false;
  }
  std::string parsed;
  for (++offset; offset < payload.size(); ++offset) {
    const char character = payload[offset];
    if (character == '"') {
      *value = std::move(parsed);
      return true;
    }
    if (static_cast<unsigned char>(character) < 0x20) {
      return false;
    }
    if (character != '\\') {
      parsed.push_back(character);
      continue;
    }
    if (++offset >= payload.size()) {
      return false;
    }
    switch (payload[offset]) {
      case '"':
      case '\\':
      case '/':
        parsed.push_back(payload[offset]);
        break;
      case 'b':
        parsed.push_back('\b');
        break;
      case 'f':
        parsed.push_back('\f');
        break;
      case 'n':
        parsed.push_back('\n');
        break;
      case 'r':
        parsed.push_back('\r');
        break;
      case 't':
        parsed.push_back('\t');
        break;
      default:
        return false;
    }
  }
  return false;
}

bool ParseUnsigned(
    std::string_view payload,
    std::size_t offset,
    std::uint32_t* value) {
  if (offset >= payload.size()) {
    return false;
  }
  const char* begin = payload.data() + offset;
  const char* end = payload.data() + payload.size();
  std::uint32_t parsed = 0;
  const auto result = std::from_chars(begin, end, parsed);
  if (result.ec != std::errc{} || result.ptr == begin) {
    return false;
  }
  *value = parsed;
  return true;
}

bool IsValidIpv4(const std::string& host) {
  std::size_t start = 0;
  int part_count = 0;
  while (start <= host.size()) {
    const auto end = host.find('.', start);
    const auto part = host.substr(
        start,
        end == std::string::npos ? std::string::npos : end - start);
    if (part.empty() || part.size() > 3) {
      return false;
    }
    int value = 0;
    for (const char character : part) {
      if (!std::isdigit(static_cast<unsigned char>(character))) {
        return false;
      }
      value = value * 10 + (character - '0');
    }
    if (value > 255) {
      return false;
    }
    ++part_count;
    if (end == std::string::npos) {
      break;
    }
    start = end + 1;
  }
  return part_count == 4;
}

bool IsValidHostname(const std::string& host) {
  if (host.empty() || host.size() > 253) {
    return false;
  }
  std::size_t start = 0;
  while (start <= host.size()) {
    const auto end = host.find('.', start);
    const auto label = host.substr(
        start,
        end == std::string::npos ? std::string::npos : end - start);
    if (label.empty() || label.size() > 63 || label.front() == '-' ||
        label.back() == '-') {
      return false;
    }
    for (const char character : label) {
      if (std::isalnum(static_cast<unsigned char>(character)) == 0 &&
          character != '-') {
        return false;
      }
    }
    if (end == std::string::npos) {
      break;
    }
    start = end + 1;
  }
  return true;
}

bool IsValidHost(const std::string& host) {
  if (host.empty() || host.find("://") != std::string::npos ||
      host.find('/') != std::string::npos ||
      host.find('\\') != std::string::npos) {
    return false;
  }
  bool numeric = true;
  for (const char character : host) {
    if (std::isdigit(static_cast<unsigned char>(character)) == 0 &&
        character != '.') {
      numeric = false;
      break;
    }
  }
  return numeric ? IsValidIpv4(host) : IsValidHostname(host);
}

std::string JsonEscape(const std::string& value) {
  std::ostringstream out;
  for (const unsigned char character : value) {
    switch (character) {
      case '"':
        out << "\\\"";
        break;
      case '\\':
        out << "\\\\";
        break;
      case '\b':
        out << "\\b";
        break;
      case '\f':
        out << "\\f";
        break;
      case '\n':
        out << "\\n";
        break;
      case '\r':
        out << "\\r";
        break;
      case '\t':
        out << "\\t";
        break;
      default:
        if (character < 0x20) {
          out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
              << static_cast<int>(character) << std::dec;
        } else {
          out << static_cast<char>(character);
        }
    }
  }
  return out.str();
}

void WriteJsonString(std::ostringstream& out, const std::string& value) {
  out << '"' << JsonEscape(value) << '"';
}

}  // namespace

std::string_view ToString(DeviceTransport transport) {
  switch (transport) {
    case DeviceTransport::Network:
      return "network";
    case DeviceTransport::Uvc:
      return "uvc";
    case DeviceTransport::UvcVendorBulk:
      return "uvc-vendor-bulk";
    case DeviceTransport::Bulk:
      return "bulk";
  }
  return "network";
}

bool ParseDeviceTransport(
    std::string_view value,
    DeviceTransport* transport) {
  if (transport == nullptr) {
    return false;
  }
  if (value == "network") {
    *transport = DeviceTransport::Network;
    return true;
  }
  if (value == "bulk") {
    *transport = DeviceTransport::Bulk;
    return true;
  }
  if (value == "uvc") {
    *transport = DeviceTransport::Uvc;
    return true;
  }
  if (value == "uvc-vendor-bulk") {
    *transport = DeviceTransport::UvcVendorBulk;
    return true;
  }
  return false;
}

DeviceConnectionCommandResult ParseDeviceConnectionCommand(
    const std::string& payload) {
  std::size_t offset = 0;
  DeviceConnectionCommand command;
  if (!FindFieldValue(payload, "request_id", &offset) ||
      !ParseJsonString(payload, offset, &command.request_id) ||
      command.request_id.empty() || command.request_id.size() > 128) {
    return DeviceConnectionCommandResult::Failure("请求 ID 无效");
  }
  if (FindFieldValue(payload, "action", &offset)) {
    if (!ParseJsonString(payload, offset, &command.action) ||
        (command.action != "connect" && command.action != "disconnect")) {
      return DeviceConnectionCommandResult::Failure("连接操作无效");
    }
  }

  if (FindFieldValue(payload, "transport", &offset)) {
    std::string transport;
    if (!ParseJsonString(payload, offset, &transport) ||
        !ParseDeviceTransport(transport, &command.transport)) {
      return DeviceConnectionCommandResult::Failure("设备连接类型无效");
    }
  }

  if (command.transport == DeviceTransport::Network) {
    if (!FindFieldValue(payload, "host", &offset) ||
        !ParseJsonString(payload, offset, &command.host) ||
        !IsValidHost(command.host)) {
      return DeviceConnectionCommandResult::Failure("设备 IP 或主机名无效");
    }
    std::uint32_t port = 0;
    if (!FindFieldValue(payload, "port", &offset) ||
        !ParseUnsigned(payload, offset, &port) || port == 0 ||
        port > 65535) {
      return DeviceConnectionCommandResult::Failure("设备端口无效");
    }
    command.port = static_cast<std::uint16_t>(port);
    return DeviceConnectionCommandResult::Success(std::move(command));
  }

  std::uint32_t vendor_id = 0;
  if (!FindFieldValue(payload, "usb_vendor_id", &offset) ||
      !ParseUnsigned(payload, offset, &vendor_id) || vendor_id == 0 ||
      vendor_id > 65535) {
    return DeviceConnectionCommandResult::Failure("USB Vendor ID 无效");
  }
  std::uint32_t product_id = 0;
  if (!FindFieldValue(payload, "usb_product_id", &offset) ||
      !ParseUnsigned(payload, offset, &product_id) || product_id == 0 ||
      product_id > 65535) {
    return DeviceConnectionCommandResult::Failure("USB Product ID 无效");
  }
  if (!FindFieldValue(payload, "usb_serial", &offset) ||
      !ParseJsonString(payload, offset, &command.usb_serial) ||
      command.usb_serial.empty() || command.usb_serial.size() > 128) {
    return DeviceConnectionCommandResult::Failure("USB 序列号无效");
  }
  if (command.transport == DeviceTransport::Uvc &&
      (!FindFieldValue(payload, "uvc_product", &offset) ||
       !ParseJsonString(payload, offset, &command.uvc_product) ||
       (command.uvc_product != "4v-lite" && command.uvc_product != "4p"))) {
    return DeviceConnectionCommandResult::Failure("UVC 产品类型无效");
  }
  command.usb_vendor_id = static_cast<std::uint16_t>(vendor_id);
  command.usb_product_id = static_cast<std::uint16_t>(product_id);
  command.host.clear();
  command.port = 0;
  return DeviceConnectionCommandResult::Success(std::move(command));
}

std::uint64_t DeviceConnectionCommandInbox::ChannelKey(
    std::uint32_t client_id,
    std::uint32_t channel_id) {
  return (static_cast<std::uint64_t>(client_id) << 32U) | channel_id;
}

bool DeviceConnectionCommandInbox::RegisterChannel(
    std::uint32_t client_id,
    std::uint32_t channel_id,
    std::string_view topic,
    std::string_view schema_name,
    std::string_view encoding) {
  const bool accepted =
      topic == kDeviceConnectionCommandTopic &&
      schema_name == kDeviceConnectionCommandSchema && encoding == "json";
  std::lock_guard<std::mutex> lock(mutex_);
  const auto key = ChannelKey(client_id, channel_id);
  if (accepted) {
    command_channels_.insert(key);
  } else {
    command_channels_.erase(key);
  }
  return accepted;
}

void DeviceConnectionCommandInbox::UnregisterChannel(
    std::uint32_t client_id,
    std::uint32_t channel_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  command_channels_.erase(ChannelKey(client_id, channel_id));
}

void DeviceConnectionCommandInbox::ReceiveMessage(
    std::uint32_t client_id,
    std::uint32_t channel_id,
    std::string_view payload) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (command_channels_.count(ChannelKey(client_id, channel_id)) == 0) {
    return;
  }
  latest_ = ParseDeviceConnectionCommand(std::string(payload));
}

std::optional<DeviceConnectionCommandResult>
DeviceConnectionCommandInbox::TakeLatest() {
  std::lock_guard<std::mutex> lock(mutex_);
  auto latest = std::move(latest_);
  latest_.reset();
  return latest;
}

EncodedMessage EncodeDeviceConnectionStatus(
    const DeviceConnectionStatus& status) {
  std::ostringstream payload;
  payload << "{\"request_id\":";
  WriteJsonString(payload, status.request_id);
  payload << ",\"transport\":";
  WriteJsonString(payload, std::string(ToString(status.transport)));
  payload << ",\"host\":";
  WriteJsonString(payload, status.host);
  payload << ",\"port\":" << status.port << ",\"state\":";
  WriteJsonString(payload, status.state);
  payload << ",\"message\":";
  WriteJsonString(payload, status.message);
  if (!status.error_code.empty()) {
    payload << ",\"error_code\":";
    WriteJsonString(payload, status.error_code);
  }
  if (IsUsbTransport(status.transport)) {
    payload << ",\"usb_vendor_id\":" << status.usb_vendor_id;
    payload << ",\"usb_product_id\":" << status.usb_product_id;
    payload << ",\"usb_serial\":";
    WriteJsonString(payload, status.usb_serial);
    if (status.transport == DeviceTransport::Uvc) {
      payload << ",\"uvc_product\":";
      WriteJsonString(payload, status.uvc_product);
    }
  }
  payload << '}';

  return {
      kDeviceConnectionStatusTopic,
      kDeviceConnectionStatusSchema,
      std::string(kConnectionStatusSchema),
      payload.str(),
      status.timestamp_ns,
  };
}

}  // namespace orbvi_studio
