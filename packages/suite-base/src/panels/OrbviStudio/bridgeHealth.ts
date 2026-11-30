export const BRIDGE_HEALTH_TOPIC = "/orbvi/bridge/health";
export const BRIDGE_HEARTBEAT_TIMEOUT_MS = 3_000;

export type BridgeDeviceState =
  | "connecting"
  | "connected"
  | "retrying"
  | "disconnecting"
  | "disconnected"
  | "error";

export type BridgeHealth = {
  instanceId: string;
  bridgeVersion: string;
  sequence: number;
  startedAtNs: string;
  connectedClients: number;
  deviceState: BridgeDeviceState;
};

export type BridgeLiveness = "connecting" | "online" | "offline";

type UnknownRecord = Record<string, unknown>;

function asRecord(value: unknown): UnknownRecord {
  return typeof value === "object" && value != undefined && !Array.isArray(value)
    ? (value as UnknownRecord)
    : {};
}

function isDeviceState(value: unknown): value is BridgeDeviceState {
  return (
    value === "connecting" ||
    value === "connected" ||
    value === "retrying" ||
    value === "disconnecting" ||
    value === "disconnected" ||
    value === "error"
  );
}

export function normalizeBridgeHealth(value: unknown): BridgeHealth | undefined {
  const health = asRecord(value);
  if (
    typeof health.instance_id !== "string" ||
    typeof health.bridge_version !== "string" ||
    typeof health.sequence !== "number" ||
    !Number.isSafeInteger(health.sequence) ||
    health.sequence < 0 ||
    typeof health.started_at_ns !== "string" ||
    !/^[0-9]+$/.test(health.started_at_ns) ||
    typeof health.connected_clients !== "number" ||
    !Number.isSafeInteger(health.connected_clients) ||
    health.connected_clients < 0 ||
    !isDeviceState(health.device_state)
  ) {
    return undefined;
  }
  return {
    instanceId: health.instance_id,
    bridgeVersion: health.bridge_version,
    sequence: health.sequence,
    startedAtNs: health.started_at_ns,
    connectedClients: health.connected_clients,
    deviceState: health.device_state,
  };
}

export function bridgeLivenessAt(options: {
  receivedAtMs?: number;
  nowMs: number;
  healthTopicAvailable: boolean;
  timeoutMs?: number;
}): BridgeLiveness {
  const {
    receivedAtMs,
    nowMs,
    healthTopicAvailable,
    timeoutMs = BRIDGE_HEARTBEAT_TIMEOUT_MS,
  } = options;
  if (receivedAtMs == undefined) {
    return healthTopicAvailable ? "connecting" : "offline";
  }
  const ageMs = Math.max(0, nowMs - receivedAtMs);
  return ageMs <= timeoutMs ? "online" : "offline";
}
