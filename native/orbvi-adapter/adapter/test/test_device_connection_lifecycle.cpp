#include "orbvi_studio/device_connection_lifecycle.hpp"

#include <chrono>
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
  using namespace std::chrono_literals;
  using Lifecycle = orbvi_studio::DeviceConnectionLifecycle;

  const Lifecycle::TimePoint start{10s};
  Lifecycle lifecycle(
      {"192.168.8.56", 18088},
      {100ms, 400ms, 5});
  Expect(lifecycle.poll_due(start), "startup polling should be immediately due");

  lifecycle.RecordPollFailure(
      "无法连接设备，请检查 IP、端口、网线和设备是否开机",
      start,
      "CONNECTION_FAILED");
  Expect(lifecycle.state() == "retrying", "failure should enter retrying state");
  Expect(
      lifecycle.Status(1).error_code == "CONNECTION_FAILED",
      "failure should preserve the SDK error code");
  Expect(
      lifecycle.Status(1).message.find("无法连接设备") != std::string::npos,
      "retrying should keep the Chinese user-facing error reason");
  Expect(
      lifecycle.Status(1).message.find("后重试") != std::string::npos,
      "retrying should tell the user a retry is scheduled");
  Expect(lifecycle.retry_attempt() == 1, "first failure should count one retry");
  Expect(!lifecycle.poll_due(start + 99ms), "first retry should respect delay");
  Expect(lifecycle.poll_due(start + 100ms), "first retry should become due");

  Expect(lifecycle.BeginRetry(), "retry should visibly enter connecting");
  Expect(lifecycle.state() == "connecting", "retry must leave the waiting state");
  Expect(
      lifecycle.Status(1).message.find("第 2/5 次") != std::string::npos,
      "retry should show attempt progress");
  lifecycle.RecordPollFailure("无法连接设备", start + 100ms);
  Expect(lifecycle.retry_attempt() == 2, "second failure should increment retry");
  Expect(!lifecycle.poll_due(start + 299ms), "second retry should double delay");
  Expect(lifecycle.poll_due(start + 300ms), "second retry should become due");

  lifecycle.RecordPollFailure("无法连接设备", start + 300ms);
  lifecycle.RecordPollFailure("无法连接设备", start + 700ms);
  Expect(
      !lifecycle.poll_due(start + 1099ms),
      "retry delay should remain capped");
  Expect(
      lifecycle.poll_due(start + 1100ms),
      "capped retry should become due");

  lifecycle.RecordPollSuccess("设备已连接");
  Expect(lifecycle.state() == "connected", "success should enter connected state");
  Expect(
      lifecycle.Status(2).error_code.empty(),
      "healthy success should clear the error code");
  Expect(lifecycle.retry_attempt() == 0, "success should reset retry state");

  const auto recovered_at = start + 2s;
  lifecycle.RecordPollFailure(
      "无法连接设备，请检查 IP、端口、网线和设备是否开机",
      recovered_at,
      "CONNECTION_FAILED");
  Expect(
      lifecycle.retry_attempt() == 1,
      "recovery should restart backoff from the first attempt");
  Expect(
      !lifecycle.poll_due(recovered_at + 99ms),
      "recovery should restore the initial retry delay");
  Expect(
      lifecycle.poll_due(recovered_at + 100ms),
      "recovered backoff should become due at the initial delay");

  lifecycle.RequestDisconnect("cancel-retry");
  Expect(lifecycle.state() == "disconnected", "cancel should leave retrying");
  Expect(!lifecycle.polling_enabled(), "cancel during retry should stop polling");
  Expect(
      !lifecycle.poll_due(recovered_at + 10s),
      "manual disconnect should not auto-reconnect");
  lifecycle.RecordPollFailure("stale failure", recovered_at + 10s);
  lifecycle.RecordPollSuccess("stale success");
  Expect(
      lifecycle.state() == "disconnected",
      "in-flight poll results should not resume a cancelled session");

  lifecycle.RequestConnect(
      "request-switch",
      {"192.168.8.65", 18089},
      recovered_at + 11s);
  Expect(lifecycle.polling_enabled(), "connect should re-enable polling");
  Expect(lifecycle.poll_due(recovered_at + 11s), "device switch should poll immediately");
  const auto status = lifecycle.Status(42);
  Expect(status.request_id == "request-switch", "request id should follow switch");
  Expect(status.host == "192.168.8.65", "host should follow switch");
  Expect(status.port == 18089, "port should follow switch");
  Expect(status.state == "connecting", "switch should publish connecting");

  Lifecycle limited({"192.168.8.65", 18088}, {100ms, 400ms, 3});
  limited.RecordPollFailure("无法连接设备", start, "CONNECTION_FAILED");
  Expect(limited.state() == "retrying", "first failure should schedule retry");
  limited.BeginRetry();
  limited.RecordPollFailure("无法连接设备", start + 100ms, "CONNECTION_FAILED");
  Expect(limited.state() == "retrying", "second failure should schedule last attempt");
  limited.BeginRetry();
  limited.RecordPollFailure("无法连接设备", start + 300ms, "CONNECTION_FAILED");
  Expect(limited.state() == "error", "third failure should stop trying");
  Expect(!limited.polling_enabled(), "exhaustion should disable SDK polling");
  Expect(!limited.poll_due(start + 30s), "exhaustion should never poll again");
  Expect(!limited.BeginRetry(), "exhaustion should not start another attempt");
  Expect(
      limited.Status(3).message.find("已尝试 3 次") != std::string::npos,
      "terminal error should explain the attempt limit");
  Expect(limited.Status(3).error_code == "CONNECTION_FAILED", "terminal error keeps SDK code");
  limited.RequestConnect("manual-retry", {"192.168.8.65", 18088}, start + 31s);
  Expect(limited.poll_due(start + 31s), "manual connect should reset retry budget");
  Expect(limited.retry_attempt() == 0, "manual connect should reset counter");
  orbvi_studio::DeviceEndpoint bulk{"", 0, orbvi_studio::DeviceTransport::Bulk,
                                    0x3652, 0x1056, "BULK-001"};
  Lifecycle usb(bulk, {100ms, 400ms, 3});
  Expect(usb.Status(1).message.find("USB Full Bulk") != std::string::npos,
         "Full Bulk connecting message identifies selected transport");
  usb.RecordPollFailure("USB unavailable", start, "PROTOCOL_TRANSPORT_UNAVAILABLE");
  Expect(usb.BeginRetry(), "Full Bulk retries same USB transport");
  Expect(usb.Status(2).transport == bulk.transport &&
             usb.Status(2).usb_serial == bulk.usb_serial &&
             usb.Status(2).host.empty() && usb.Status(2).port == 0 &&
             usb.Status(2).message.find("BULK-001") != std::string::npos,
         "Full Bulk retries keep exact USB selector");
  return 0;
}
