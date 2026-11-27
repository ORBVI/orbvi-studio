#include "orbvi_studio/user_facing_error.hpp"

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
  using orbvi_studio::DescribeControlPlaneError;
  using orbvi_studio::DescribeStreamWarning;

  Expect(
      DescribeControlPlaneError("CONNECTION_FAILED", "connect failed") ==
          "无法连接设备，请检查 IP、端口、网线和设备是否开机",
      "ConnectionFailed should explain a network/device reachability problem");
  Expect(
      DescribeControlPlaneError("ConnectionFailed") ==
          DescribeControlPlaneError("CONNECTION_FAILED"),
      "control-plane codes should match with or without underscores");
  Expect(
      DescribeControlPlaneError("TIMEOUT", "read timeout") ==
          "设备已可达，但等待响应超时，请检查网络或设备负载",
      "Timeout should explain a reachable device that stopped responding");
  Expect(
      DescribeControlPlaneError("PROTOCOL_ERROR", "HTTP status 500") ==
          "已连上端口，但 SDK 服务返回异常，请检查设备软件是否正常",
      "ProtocolError should explain an SDK service/content problem");
  Expect(
      DescribeControlPlaneError("NOT_CONNECTED") == "尚未连接到设备",
      "NotConnected should explain a local unconnected client");
  Expect(
      DescribeControlPlaneError("DECODE_FAILED", "bad jpeg") ==
          "设备通信失败，请检查网络和设备软件",
      "unknown control-plane codes should use a generic device error");

  Expect(DescribeControlPlaneError("PROTOCOL_TRANSPORT_UNAVAILABLE", "",
             orbvi_studio::DeviceTransport::Bulk).find("不会回退") != std::string::npos,
         "Full Bulk unavailable must explain firmware match and no fallback");
  Expect(
      DescribeControlPlaneError(
          "PROTOCOL_ERROR", "ORBVI source: connect: Bulk transport open failed: DESCRIPTOR_MISMATCH",
          orbvi_studio::DeviceTransport::Bulk) ==
          "设备的 USB 接口与 Full Bulk 不匹配，请检查 4V Lite 是否已启用配套的 Full Bulk 固件配置",
      "the SDK descriptor mismatch should explain the Full Bulk firmware configuration");
  Expect(
      DescribeControlPlaneError(
          "PROTOCOL_ERROR", "unexpected control response",
          orbvi_studio::DeviceTransport::Bulk) ==
          "USB SDK 控制协议异常，请检查固件与 SDK 是否匹配",
      "unrelated USB protocol errors should keep their original guidance");
  Expect(DescribeControlPlaneError("CONNECTION_FAILED", "",
             orbvi_studio::DeviceTransport::Bulk).find("USB") != std::string::npos,
         "USB failures must not instruct the user to check IP or network cable");
  Expect(DescribeControlPlaneError("USB_SUPERSPEED_REQUIRED", "",
             orbvi_studio::DeviceTransport::Bulk) == "请使用 USB 3.0 SuperSpeed 连接设备",
         "USB speed errors must be actionable");
  const auto stream = DescribeStreamWarning(
      "原始鱼眼", "UNSUPPORTED_STREAM", "stream not enabled");
  Expect(
      stream == "设备已连接，未掉线；原始鱼眼异常：设备不支持该数据流",
      "stream warnings must keep the device online and name the stream");
  Expect(
      DescribeStreamWarning("深度图", "TIMEOUT") ==
          "设备已连接，未掉线；深度图异常：等待数据超时",
      "stream timeout should not be described as a whole-device dropout");
  Expect(
      DescribeStreamWarning("VINS", "StreamBlocked") ==
          "设备已连接，未掉线；VINS异常：该数据流当前被占用或不可用",
      "stream codes should match enum names as well as SDK ToString values");
  Expect(
      DescribeStreamWarning("", "CRC_MISMATCH") ==
          "设备已连接，未掉线；数据流异常：数据校验失败",
      "unnamed streams should still stay online with a generic stream label");
  return 0;
}
