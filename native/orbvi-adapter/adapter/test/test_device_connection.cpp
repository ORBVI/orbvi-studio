#include "orbvi_studio/device_connection.hpp"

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
  const auto command = orbvi_studio::ParseDeviceConnectionCommand(
      R"({"request_id":"request-42","host":"192.168.8.65","port":18088})");
  Expect(command.ok, "valid command should parse: " + command.error);
  Expect(command.value.action == "connect", "missing action should preserve legacy connect");
  Expect(command.value.request_id == "request-42", "request id should be preserved");
  Expect(command.value.host == "192.168.8.65", "host should be preserved");
  Expect(command.value.port == 18088, "port should be preserved");

  const auto disconnect = orbvi_studio::ParseDeviceConnectionCommand(
      R"({"action":"disconnect","request_id":"request-42d","host":"192.168.8.65","port":18088})");
  Expect(disconnect.ok, "disconnect command should parse: " + disconnect.error);
  Expect(
      disconnect.value.action == "disconnect",
      "disconnect action should be preserved");

  const auto invalid_action = orbvi_studio::ParseDeviceConnectionCommand(
      R"({"action":"restart","request_id":"request-42r","host":"192.168.8.65","port":18088})");
  Expect(!invalid_action.ok, "unknown connection action should be rejected");
  Expect(
      invalid_action.error == "连接操作无效",
      "invalid action should have stable error text");

  const auto invalid_host = orbvi_studio::ParseDeviceConnectionCommand(
      R"({"request_id":"request-43","host":"http://192.168.8.65","port":18088})");
  Expect(!invalid_host.ok, "URL-shaped host should be rejected");
  Expect(
      invalid_host.error == "设备 IP 或主机名无效",
      "invalid host should have stable error text");

  const auto invalid_port = orbvi_studio::ParseDeviceConnectionCommand(
      R"({"request_id":"request-44","host":"192.168.8.65","port":70000})");
  Expect(!invalid_port.ok, "out-of-range port should be rejected");
  Expect(
      invalid_port.error == "设备端口无效",
      "invalid port should have stable error text");

  orbvi_studio::DeviceConnectionStatus status;
  status.request_id = "request-42";
  status.host = "192.168.8.65";
  status.port = 18088;
  status.state = "connected";
  status.message = "device status ready";
  status.timestamp_ns = 1'750'000'000'000'000'000ULL;
  const auto encoded = orbvi_studio::EncodeDeviceConnectionStatus(status);
  Expect(
      encoded.topic == "/orbvi/bridge/connection",
      "connection status should use the public topic");
  Expect(
      encoded.schema_name == "orbvi.DeviceConnectionStatus",
      "connection status should use the public schema");
  Expect(
      encoded.payload ==
          R"({"request_id":"request-42","transport":"network","host":"192.168.8.65","port":18088,"state":"connected","message":"device status ready"})",
      "connection status payload should match the public JSON contract");
  Expect(
      encoded.timestamp_ns == status.timestamp_ns,
      "connection status timestamp should be preserved");

  status.error_code = "CONNECTION_FAILED";
  status.message = "无法连接设备，请检查 IP、端口、网线和设备是否开机";
  const auto encoded_error = orbvi_studio::EncodeDeviceConnectionStatus(status);
  Expect(
      encoded_error.payload.find("\"error_code\":\"CONNECTION_FAILED\"") !=
          std::string::npos,
      "error status should include the SDK error code");
  Expect(
      encoded_error.payload.find("无法连接设备") != std::string::npos,
      "error status should include the user-facing prompt");

  orbvi_studio::DeviceConnectionCommandInbox inbox;
  Expect(
      !inbox.RegisterChannel(
          7,
          2,
          "/unrelated",
          orbvi_studio::kDeviceConnectionCommandSchema,
          "json"),
      "unrelated client channel should be ignored");
  Expect(
      inbox.RegisterChannel(
          7,
          3,
          orbvi_studio::kDeviceConnectionCommandTopic,
          orbvi_studio::kDeviceConnectionCommandSchema,
          "json"),
      "public connection command channel should be accepted");
  inbox.ReceiveMessage(
      7,
      2,
      R"({"request_id":"ignored","host":"192.168.8.1","port":18088})");
  Expect(
      !inbox.TakeLatest().has_value(),
      "messages from unregistered channels should be ignored");
  inbox.ReceiveMessage(
      7,
      3,
      R"({"request_id":"request-45","host":"192.168.8.65","port":18088})");
  const auto received = inbox.TakeLatest();
  Expect(received.has_value(), "registered command should enter the inbox");
  Expect(received->ok, "registered command should parse");
  Expect(
      received->value.request_id == "request-45",
      "received request id should be preserved");
  Expect(
      !inbox.TakeLatest().has_value(),
      "taking the latest command should drain the bounded inbox");
  inbox.UnregisterChannel(7, 3);
  inbox.ReceiveMessage(
      7,
      3,
      R"({"request_id":"ignored-again","host":"192.168.8.1","port":18088})");
  Expect(
      !inbox.TakeLatest().has_value(),
      "unadvertised channels should stop accepting commands");
  const auto bulk = orbvi_studio::ParseDeviceConnectionCommand(
      R"({"request_id":"bulk","transport":"bulk","host":"stale.local","port":18088,"usb_vendor_id":13906,"usb_product_id":4182,"usb_serial":"BULK-001"})");
  Expect(bulk.ok, "Full Bulk needs no user-selected product");
  Expect(bulk.value.transport == orbvi_studio::DeviceTransport::Bulk &&
             bulk.value.host.empty() && bulk.value.port == 0 &&
             bulk.value.usb_serial == "BULK-001", "Full Bulk clears stale network endpoint");
  for (const auto* payload : {
      R"({"request_id":"bulk","transport":"bulk","usb_vendor_id":0,"usb_product_id":4182,"usb_serial":"B"})",
      R"({"request_id":"bulk","transport":"bulk","usb_vendor_id":13906,"usb_product_id":65536,"usb_serial":"B"})",
      R"({"request_id":"bulk","transport":"bulk","usb_vendor_id":13906,"usb_product_id":4182,"usb_serial":""})",
      R"({"request_id":"bulk","transport":"bulk","host":"stale.local","port":18088})"}) {
    Expect(!orbvi_studio::ParseDeviceConnectionCommand(payload).ok,
           "Full Bulk requires a complete exact USB selector, never network fallback");
  }
  status.transport = orbvi_studio::DeviceTransport::Bulk;
  status.host.clear();
  status.port = 0;
  status.usb_vendor_id = 0x3652;
  status.usb_product_id = 0x1056;
  status.usb_serial = "BULK-001";
  const auto bulk_status = orbvi_studio::EncodeDeviceConnectionStatus(status);
  Expect(bulk_status.payload.find("\"transport\":\"bulk\"") != std::string::npos &&
             bulk_status.payload.find("BULK-001") != std::string::npos &&
             bulk_status.payload.find("uvc_product") == std::string::npos,
         "Full Bulk status includes selector");
  for (const auto* retired : {
      R"({"request_id":"retired-uvc","transport":"uvc","usb_vendor_id":13906,"usb_product_id":4181,"usb_serial":"LITE-001","uvc_product":"4v-lite"})",
      R"({"request_id":"retired-mixed","transport":"uvc-vendor-bulk","usb_vendor_id":13906,"usb_product_id":4181,"usb_serial":"LITE-001"})"}) {
    Expect(!orbvi_studio::ParseDeviceConnectionCommand(retired).ok,
           "retired UVC transports must be rejected");
  }
  const auto minimal_disconnect = orbvi_studio::ParseDeviceConnectionCommand(
      R"({"action":"disconnect","request_id":"disc-1"})");
  Expect(minimal_disconnect.ok && minimal_disconnect.value.action == "disconnect" &&
             minimal_disconnect.value.request_id == "disc-1",
         "disconnect must not require network host/port or USB selector fields");
  const auto empty_usb_disconnect = orbvi_studio::ParseDeviceConnectionCommand(
      R"({"action":"disconnect","request_id":"disc-2","transport":"bulk","usb_vendor_id":13906,"usb_product_id":4181,"usb_serial":""})");
  Expect(empty_usb_disconnect.ok && empty_usb_disconnect.value.action == "disconnect" &&
             empty_usb_disconnect.value.request_id == "disc-2",
         "disconnect from a panel with an empty USB serial must still succeed");
  return 0;
}
