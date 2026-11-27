#include "orbvi_studio/user_facing_error.hpp"

#include <cctype>
#include <string>

namespace orbvi_studio {
namespace {

std::string NormalizedCode(std::string_view error_code) {
  std::string normalized;
  normalized.reserve(error_code.size());
  for (const char character : error_code) {
    if (character == '_' || character == '-' || character == ' ') {
      continue;
    }
    normalized.push_back(static_cast<char>(
        std::toupper(static_cast<unsigned char>(character))));
  }
  return normalized;
}

std::string StreamCause(std::string_view error_code) {
  const auto code = NormalizedCode(error_code);
  if (code == "UNSUPPORTEDSTREAM") {
    return "设备不支持该数据流";
  }
  if (code == "STREAMBLOCKED") {
    return "该数据流当前被占用或不可用";
  }
  if (code == "DECODEFAILED") {
    return "数据解码失败";
  }
  if (code == "CRCMISMATCH") {
    return "数据校验失败";
  }
  if (code == "METADATAMISMATCH") {
    return "数据元信息不匹配";
  }
  if (code == "CALIBRATIONMISSING") {
    return "缺少标定参数";
  }
  if (code == "RESOURCELIMIT") {
    return "设备资源不足";
  }
  if (code == "CONNECTIONFAILED") {
    return "数据流连接失败";
  }
  if (code == "TIMEOUT") {
    return "等待数据超时";
  }
  if (code == "PROTOCOLERROR") {
    return "SDK 服务返回异常";
  }
  if (code == "NOTCONNECTED") {
    return "尚未建立数据流连接";
  }
  return "数据流异常";
}

}  // namespace

std::string DescribeControlPlaneError(
    std::string_view error_code,
    std::string_view detail,
    DeviceTransport transport) {
  const auto code = NormalizedCode(error_code);
  if (IsUsbTransport(transport)) {
    // The SDK reports a Bulk descriptor mismatch under the broader ProtocolError code.
    if (transport == DeviceTransport::Bulk && code == "PROTOCOLERROR" &&
        detail.find("Bulk transport open failed: DESCRIPTOR_MISMATCH") !=
            std::string_view::npos) {
      return "设备的 USB 接口与 Full Bulk 不匹配，请检查 4V Lite 是否已启用配套的 Full Bulk 固件配置";
    }
    if (code == "PROTOCOLTRANSPORTUNAVAILABLE" || code == "IMAGETRANSPORTUNAVAILABLE") {
      return transport == DeviceTransport::Bulk
          ? "设备固件或 USB 接口不支持 Full Bulk，请升级匹配固件；不会回退到 UVC 或网口"
          : "UVC 图像接口不可用，请检查 USB 线缆、序列号和访问权限";
    }
    if (code == "USBSUPERSPEEDREQUIRED") return "请使用 USB 3.0 SuperSpeed 连接设备";
    if (code == "DEVICEIDENTITYMISMATCH") return "USB 设备身份不匹配，请检查 VID/PID 和序列号";
    if (code == "DEVICEREENUMERATING") return "USB 设备正在重新枚举，请等待重连";
    if (code == "NOTCONNECTED") return "尚未连接到 USB 设备";
    if (code == "TIMEOUT") return "USB 设备响应超时，请检查连接或设备负载";
    if (code == "PROTOCOLERROR") return "USB SDK 控制协议异常，请检查固件与 SDK 是否匹配";
    return "USB 设备通信失败，请检查 VID/PID、序列号、USB 线缆和访问权限";
  }
  if (code == "CONNECTIONFAILED") {
    return "无法连接设备，请检查 IP、端口、网线和设备是否开机";
  }
  if (code == "TIMEOUT") {
    return "设备已可达，但等待响应超时，请检查网络或设备负载";
  }
  if (code == "PROTOCOLERROR") {
    return "已连上端口，但 SDK 服务返回异常，请检查设备软件是否正常";
  }
  if (code == "NOTCONNECTED") {
    return "尚未连接到设备";
  }
  return "设备通信失败，请检查网络和设备软件";
}

std::string DescribeStreamWarning(
    std::string_view stream_name,
    std::string_view error_code,
    std::string_view) {
  const std::string name =
      stream_name.empty() ? std::string("数据流") : std::string(stream_name);
  return "设备已连接，未掉线；" + name + "异常：" + StreamCause(error_code);
}

}  // namespace orbvi_studio
