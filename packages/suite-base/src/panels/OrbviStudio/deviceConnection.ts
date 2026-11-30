export const DEVICE_CONNECTION_COMMAND_TOPIC = "/orbvi/bridge/connect";
export const DEVICE_CONNECTION_COMMAND_SCHEMA = "orbvi.DeviceConnectionCommand";
export const DEVICE_CONNECTION_STATUS_TOPIC = "/orbvi/bridge/connection";

export const DEFAULT_4V_LITE_USB_VID = 0x3652;
export const DEFAULT_4V_LITE_USB_PID = 0x1055;

export type DeviceTransport = "network" | "uvc" | "uvc-vendor-bulk" | "bulk";

export function isUsbTransport(
  transport: unknown,
): transport is Exclude<DeviceTransport, "network"> {
  return transport === "uvc" || transport === "uvc-vendor-bulk" || transport === "bulk";
}

export type DeviceConnectionConfig = {
  deviceHost: string;
  devicePort: number;
  transport?: DeviceTransport;
  usbVendorId?: number;
  usbProductId?: number;
  usbSerial?: string;
};

export type DeviceConnectionAction = "connect" | "disconnect";

export type DeviceConnectionCommand = {
  action: DeviceConnectionAction;
  request_id: string;
  host: string;
  port: number;
  transport?: DeviceTransport;
  usb_vendor_id?: number;
  usb_product_id?: number;
  usb_serial?: string;
  uvc_product?: string;
};

export type DeviceConnectionState =
  | "connecting"
  | "connected"
  | "retrying"
  | "disconnecting"
  | "disconnected"
  | "error";

export type DeviceConnectionStatus = {
  requestId: string;
  host: string;
  port: number;
  transport?: DeviceTransport;
  usbSerial?: string;
  usbVendorId?: number;
  usbProductId?: number;
  state: DeviceConnectionState;
  message: string;
  errorCode?: string;
};

type UnknownRecord = Record<string, unknown>;

const DEFAULT_DEVICE_PORT = 18088;

const CONTROL_PLANE_ERROR_MESSAGES: Record<string, string> = {
  CONNECTIONFAILED: "无法连接设备，请检查 IP、端口、网线和设备是否开机",
  TIMEOUT: "设备已可达，但等待响应超时，请检查网络或设备负载",
  PROTOCOLERROR: "已连上端口，但 SDK 服务返回异常，请检查设备软件是否正常",
  NOTCONNECTED: "尚未连接到设备",
};

const STREAM_ERROR_MESSAGES: Record<string, string> = {
  UNSUPPORTEDSTREAM: "设备不支持该数据流",
  STREAMBLOCKED: "该数据流当前被占用或不可用",
  DECODEFAILED: "数据解码失败",
  CRCMISMATCH: "数据校验失败",
  METADATAMISMATCH: "数据元信息不匹配",
  CALIBRATIONMISSING: "缺少标定参数",
  RESOURCELIMIT: "设备资源不足",
  CONNECTIONFAILED: "数据流连接失败",
  TIMEOUT: "等待数据超时",
  PROTOCOLERROR: "SDK 服务返回异常",
  NOTCONNECTED: "尚未建立数据流连接",
};

function asRecord(value: unknown): UnknownRecord {
  return typeof value === "object" && value != undefined && !Array.isArray(value)
    ? (value as UnknownRecord)
    : {};
}

function normalizedErrorCode(errorCode?: string): string {
  return (errorCode ?? "").replace(/[_\-\s]/g, "").toUpperCase();
}

function containsChinese(value: string): boolean {
  return /[\u3400-\u9fff]/u.test(value);
}

function retrySuffix(message: string): string {
  const chineseSuffix = /（将在[^）]*后重试）/u.exec(message);
  if (chineseSuffix?.[0] != undefined) {
    return chineseSuffix[0];
  }
  const seconds = /retry in\s+(\d+)\s*(?:s|sec|seconds?)/i.exec(message);
  if (seconds?.[1] != undefined) {
    return `（将在 ${seconds[1]} 秒后重试）`;
  }
  return /retry|retrying/i.test(message) ? "（将自动重试）" : "";
}

function controlPlaneErrorMessage(errorCode?: string, transport?: DeviceTransport): string {
  if (isUsbTransport(transport)) {
    switch (normalizedErrorCode(errorCode)) {
      case "PROTOCOLTRANSPORTUNAVAILABLE":
      case "IMAGETRANSPORTUNAVAILABLE":
        if (transport === "bulk") {
          return "设备固件或 USB 接口不支持 Full Bulk，请升级匹配固件；不会回退到 UVC 或网口";
        }
        if (transport === "uvc-vendor-bulk") {
          return "UVC + Bulk 接口不可用，请检查 USB 连接、访问权限和固件模式";
        }
        return "UVC 图像接口不可用，请检查 USB 线缆、序列号和访问权限";
      case "USBSUPERSPEEDREQUIRED":
        return "请使用 USB 3.0 SuperSpeed 连接设备";
      case "DEVICEIDENTITYMISMATCH":
        return "USB 设备身份不匹配，请检查 VID/PID 和序列号";
      case "DEVICEREENUMERATING":
        return "USB 设备正在重新枚举，请等待重连";
      case "NOTCONNECTED":
        return "尚未连接到 USB 设备";
      case "TIMEOUT":
        return "USB 设备响应超时，请检查连接或设备负载";
      case "PROTOCOLERROR":
        return "USB SDK 控制协议异常，请检查固件与 SDK 是否匹配";
      default:
        return "USB 设备通信失败，请检查 VID/PID、序列号、USB 线缆和访问权限";
    }
  }
  return (
    CONTROL_PLANE_ERROR_MESSAGES[normalizedErrorCode(errorCode)] ??
    "设备通信失败，请检查网络和设备软件"
  );
}

function streamErrorMessage(errorCode?: string): string {
  return STREAM_ERROR_MESSAGES[normalizedErrorCode(errorCode)] ?? "数据流异常";
}

function validPort(value: unknown): value is number {
  return typeof value === "number" && Number.isInteger(value) && value >= 1 && value <= 65535;
}

function validIpv4(host: string): boolean {
  const parts = host.split(".");
  return (
    parts.length === 4 &&
    parts.every((part) => /^[0-9]{1,3}$/.test(part) && Number(part) >= 0 && Number(part) <= 255)
  );
}

function validHostname(host: string): boolean {
  if (host.length > 253) {
    return false;
  }
  return host
    .split(".")
    .every((label) => /^[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?$/.test(label));
}

function validHost(host: string): boolean {
  if (host.length === 0 || /\s|[/\\]/.test(host) || host.includes("://")) {
    return false;
  }
  if (/^[0-9.]+$/.test(host)) {
    return validIpv4(host);
  }
  return validHostname(host);
}

export function normalizeDeviceConnectionConfig(value: unknown): DeviceConnectionConfig {
  const config = asRecord(value);
  const usbSerial = typeof config.usbSerial === "string" ? config.usbSerial.trim() : "";
  return {
    deviceHost: typeof config.deviceHost === "string" ? config.deviceHost.trim() : "",
    devicePort: validPort(config.devicePort) ? config.devicePort : DEFAULT_DEVICE_PORT,
    ...(config.transport === "network" || isUsbTransport(config.transport)
      ? { transport: config.transport }
      : {}),
    ...(typeof config.usbVendorId === "number" ? { usbVendorId: config.usbVendorId } : {}),
    ...(typeof config.usbProductId === "number" ? { usbProductId: config.usbProductId } : {}),
    ...(usbSerial.length > 0 ? { usbSerial } : {}),
  };
}

export function prefillDeviceConnectionConfig(
  config: DeviceConnectionConfig,
  connection: DeviceConnectionStatus | undefined,
): DeviceConnectionConfig {
  if (connection == undefined) {
    return config;
  }
  if (isUsbTransport(connection.transport)) {
    const unconfigured = config.transport == undefined && config.deviceHost.length === 0;
    const usbSerial = connection.usbSerial?.trim();
    const { usbVendorId, usbProductId } = connection;
    const sameLiteDevice =
      isUsbTransport(config.transport) &&
      (config.usbVendorId ?? DEFAULT_4V_LITE_USB_VID) === usbVendorId &&
      (config.usbProductId ?? DEFAULT_4V_LITE_USB_PID) === usbProductId;
    // An empty string in the current form is a manual edit. An absent value can be prefilled.
    if (
      (!unconfigured && !sameLiteDevice && config.transport !== connection.transport) ||
      config.usbSerial != undefined ||
      !usbSerial ||
      usbSerial.length > 128 ||
      !validPort(usbVendorId) ||
      !validPort(usbProductId)
    ) {
      return config;
    }
    return {
      ...config,
      transport: config.transport ?? connection.transport,
      usbVendorId,
      usbProductId,
      usbSerial,
    };
  }
  if (
    isUsbTransport(config.transport) ||
    config.deviceHost.length > 0 ||
    !validHost(connection.host)
  ) {
    return config;
  }
  return {
    ...config,
    transport: config.transport ?? connection.transport,
    deviceHost: connection.host,
    devicePort: connection.port,
  };
}

export function validateDeviceConnectionConfig(config: DeviceConnectionConfig): string | undefined {
  if (isUsbTransport(config.transport)) {
    const vid = config.usbVendorId ?? DEFAULT_4V_LITE_USB_VID;
    const pid = config.usbProductId ?? DEFAULT_4V_LITE_USB_PID;
    if (
      !Number.isInteger(vid) ||
      vid < 1 ||
      vid > 65535 ||
      !Number.isInteger(pid) ||
      pid < 1 ||
      pid > 65535
    ) {
      return "USB VID/PID 必须为 1 到 65535";
    }
    if (!config.usbSerial?.trim() || config.usbSerial.length > 128) {
      return "请输入 USB 设备序列号";
    }
    return undefined;
  }
  const host = config.deviceHost.trim();
  if (host.includes("://") || /[/\\]/.test(host)) {
    return "请输入设备 IP 或主机名，不要包含协议和路径";
  }
  if (!validHost(host)) {
    return "设备 IP 或主机名格式无效";
  }
  if (!validPort(config.devicePort)) {
    return "端口必须是 1 到 65535 的整数";
  }
  return undefined;
}

export function formatDeviceConnectionMessage(
  status: Pick<
    DeviceConnectionStatus,
    "host" | "port" | "state" | "message" | "errorCode" | "transport"
  >,
): string {
  if (containsChinese(status.message)) {
    return status.message;
  }

  switch (status.state) {
    case "connecting":
      if (status.host) {
        return `正在连接 ${status.host}:${status.port}`;
      }
      if (status.transport === "bulk") {
        return "正在连接 USB Full Bulk 设备";
      }
      if (status.transport === "uvc-vendor-bulk") {
        return "正在连接 USB UVC + Bulk 设备";
      }
      return "正在连接 UVC 设备";
    case "connected":
      return status.errorCode == undefined || status.errorCode.length === 0
        ? "设备已连接，状态和数据流正常"
        : `设备已连接，未掉线；异常：${streamErrorMessage(status.errorCode)}`;
    case "retrying":
      return `${controlPlaneErrorMessage(status.errorCode, status.transport)}${retrySuffix(status.message)}`;
    case "disconnecting":
      return isUsbTransport(status.transport)
        ? "正在断开 USB 设备"
        : `正在断开 ${status.host}:${status.port}`;
    case "disconnected":
      return "设备已断开";
    case "error":
      return controlPlaneErrorMessage(status.errorCode, status.transport);
  }
}

export function buildDeviceConnectionCommand(
  config: DeviceConnectionConfig,
  requestId: string,
  action: DeviceConnectionAction = "connect",
): DeviceConnectionCommand {
  return {
    action,
    request_id: requestId,
    host: isUsbTransport(config.transport) ? "" : config.deviceHost.trim(),
    port: isUsbTransport(config.transport) ? 0 : config.devicePort,
    ...(isUsbTransport(config.transport)
      ? {
          transport: config.transport,
          usb_vendor_id: config.usbVendorId ?? DEFAULT_4V_LITE_USB_VID,
          usb_product_id: config.usbProductId ?? DEFAULT_4V_LITE_USB_PID,
          usb_serial: config.usbSerial?.trim() ?? "",
          ...(config.transport === "uvc" ? { uvc_product: "4v-lite" } : {}),
        }
      : config.transport === "network"
        ? { transport: "network" as const }
        : {}),
  };
}

export function normalizeDeviceConnectionStatus(
  value: unknown,
): DeviceConnectionStatus | undefined {
  const status = asRecord(value);
  if (
    (status.transport != undefined &&
      status.transport !== "network" &&
      !isUsbTransport(status.transport)) ||
    typeof status.request_id !== "string" ||
    typeof status.host !== "string" ||
    !(isUsbTransport(status.transport) ? status.port === 0 : validPort(status.port)) ||
    (status.state !== "connecting" &&
      status.state !== "connected" &&
      status.state !== "retrying" &&
      status.state !== "disconnecting" &&
      status.state !== "disconnected" &&
      status.state !== "error") ||
    typeof status.message !== "string"
  ) {
    return undefined;
  }
  return {
    requestId: status.request_id,
    host: status.host,
    port: status.port as number,
    ...(isUsbTransport(status.transport)
      ? {
          transport: status.transport,
          usbSerial: typeof status.usb_serial === "string" ? status.usb_serial : "",
          ...(validPort(status.usb_vendor_id) ? { usbVendorId: status.usb_vendor_id } : {}),
          ...(validPort(status.usb_product_id) ? { usbProductId: status.usb_product_id } : {}),
        }
      : status.transport === "network"
        ? { transport: "network" as const }
        : {}),
    state: status.state,
    message: status.message,
    ...(typeof status.error_code === "string" && status.error_code.length > 0
      ? { errorCode: status.error_code }
      : {}),
  };
}
