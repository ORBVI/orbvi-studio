export type CapabilityState = "supported" | "unsupported" | "temporarily_unavailable" | "unknown";

export type DeviceCapability = {
  name: string;
  state: CapabilityState;
  status: string;
  blockedReason: string;
  note: string;
};

export type DeviceStream = {
  streamId: string;
  observedRateHz?: number;
  blockedReason: string;
};

export type DeviceStatusModel = {
  deviceName: string;
  product: string;
  deviceModel: string;
  serialNumber: string;
  hardwareProfile: string;
  appVersion: string;
  sdkVersion: string;
  capabilities: DeviceCapability[];
  streams?: DeviceStream[];
  state: string;
  time: {
    synced: boolean;
    source: string;
  };
};

type UnknownRecord = Record<string, unknown>;

function asRecord(value: unknown): UnknownRecord {
  return typeof value === "object" && value != undefined && !Array.isArray(value)
    ? (value as UnknownRecord)
    : {};
}

function asString(value: unknown, fallback = ""): string {
  return typeof value === "string" ? value : fallback;
}

function normalizeCapabilityState(value: unknown): CapabilityState {
  switch (value) {
    case "supported":
    case "unsupported":
    case "temporarily_unavailable":
    case "unknown":
      return value;
    default:
      return "unknown";
  }
}

function normalizeCapabilities(value: unknown): DeviceCapability[] {
  if (!Array.isArray(value)) {
    return [];
  }

  return value.flatMap((item) => {
    const capability = asRecord(item);
    const name = asString(capability.name).trim();
    if (name.length === 0) {
      return [];
    }
    return [
      {
        name,
        state: normalizeCapabilityState(capability.state),
        status: asString(capability.status),
        blockedReason: asString(capability.blocked_reason),
        note: asString(capability.note),
      },
    ];
  });
}

function normalizeStreams(value: unknown): DeviceStream[] {
  if (!Array.isArray(value)) {
    return [];
  }
  return value.flatMap((item) => {
    const stream = asRecord(item);
    const streamId = asString(stream.stream_id);
    if (!streamId) {
      return [];
    }
    const rate = stream.observed_rate_hz;
    return [
      {
        streamId,
        observedRateHz: typeof rate === "number" && Number.isFinite(rate) ? rate : undefined,
        blockedReason: asString(stream.blocked_reason),
      },
    ];
  });
}

export function normalizeDeviceStatus(value: unknown): DeviceStatusModel {
  const status = asRecord(value);

  return {
    deviceName: asString(status.device_name, "ORBVI"),
    product: asString(status.product, "未上报"),
    deviceModel: asString(status.device_model, "未上报"),
    serialNumber: asString(status.device_sn, "未上报"),
    hardwareProfile: asString(status.hardware_profile, "未上报"),
    appVersion: asString(status.app_version, "未上报"),
    sdkVersion: asString(status.sdk_version, "未上报"),
    capabilities: normalizeCapabilities(status.capabilities),
    streams: normalizeStreams(status.streams),
    state: asString(status.state, "UNKNOWN"),
    time: {
      synced: status.time_synced === true,
      source: asString(status.time_source, "unknown"),
    },
  };
}
