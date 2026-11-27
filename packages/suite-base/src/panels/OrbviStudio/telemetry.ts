/** Data already mapped from the ORBVI SDK by the local adapter. */
export const IMU_TOPIC = "/orbvi/imu/data";
export type VioSource = "optimized" | "propagated";
export const VIO_SOURCES: VioSource[] = ["optimized", "propagated"];
export const vioTopic = (source: VioSource): string => `/orbvi/vio/${source}/odometry`;

export type Vector3 = { x: number; y: number; z: number };
export type Quaternion = Vector3 & { w: number };
export type TimedSample = {
  timestampNs: string;
  receivedAtMs: number;
  frameId: string;
};
export type ImuSample = TimedSample & {
  angularVelocity: Vector3;
  linearAcceleration: Vector3;
};
export type PoseSample = TimedSample & {
  childFrameId: string;
  position: Vector3;
  orientation: Quaternion;
};
export type Telemetry = {
  imu: ImuSample[];
  vio: Record<VioSource, PoseSample[]>;
  trajectory: Record<VioSource, PoseSample[]>;
};

export function emptyTelemetry(): Telemetry {
  return {
    imu: [],
    vio: { optimized: [], propagated: [] },
    trajectory: { optimized: [], propagated: [] },
  };
}

function record(value: unknown): Record<string, unknown> {
  return value != undefined && typeof value === "object" && !Array.isArray(value)
    ? (value as Record<string, unknown>)
    : {};
}

function finite(value: unknown): value is number {
  return typeof value === "number" && Number.isFinite(value);
}

function vector3(value: unknown): Vector3 | undefined {
  const data = record(value);
  return finite(data.x) && finite(data.y) && finite(data.z)
    ? { x: data.x, y: data.y, z: data.z }
    : undefined;
}

function timestampNs(value: unknown): string | undefined {
  const stamp = record(value);
  if (
    !Number.isSafeInteger(stamp.sec) ||
    !Number.isInteger(stamp.nsec) ||
    (stamp.sec as number) < 0 ||
    (stamp.nsec as number) < 0 ||
    (stamp.nsec as number) >= 1e9
  ) {
    return undefined;
  }
  return `${stamp.sec as number}:${stamp.nsec as number}`;
}

function base(message: unknown, receivedAtMs: number): TimedSample | undefined {
  const data = record(message);
  const stamp = timestampNs(data.timestamp);
  if (stamp == undefined || typeof data.frame_id !== "string") {
    return undefined;
  }
  return { timestampNs: stamp, receivedAtMs, frameId: data.frame_id };
}

export function parseImu(message: unknown, receivedAtMs: number): ImuSample | undefined {
  const common = base(message, receivedAtMs);
  const data = record(message);
  const angularVelocity = vector3(data.angular_velocity);
  const linearAcceleration = vector3(data.linear_acceleration);
  return common != undefined && angularVelocity != undefined && linearAcceleration != undefined
    ? { ...common, angularVelocity, linearAcceleration }
    : undefined;
}

export function parsePose(message: unknown, receivedAtMs: number): PoseSample | undefined {
  const common = base(message, receivedAtMs);
  const data = record(message);
  const pose = record(data.pose);
  const position = vector3(pose.position);
  const orientationData = record(pose.orientation);
  const xyz = vector3(orientationData);
  const w = orientationData.w;
  if (
    common == undefined ||
    position == undefined ||
    xyz == undefined ||
    !finite(w) ||
    xyz.x * xyz.x + xyz.y * xyz.y + xyz.z * xyz.z + w * w < 1e-12
  ) {
    return undefined;
  }
  return {
    ...common,
    childFrameId: typeof data.child_frame_id === "string" ? data.child_frame_id : "",
    position,
    orientation: { ...xyz, w },
  };
}

/** Bound both memory and visible history; timestamp duplicates must not redraw stale data. */
export function appendSample<T extends TimedSample>(history: T[], sample: T): T[] {
  if (history[history.length - 1]?.timestampNs === sample.timestampNs) {
    return history;
  }
  const recent = history.filter((item) => sample.receivedAtMs - item.receivedAtMs <= 10_000);
  // At high IMU rates, replace the most recent plotted point instead of shrinking a
  // ten-second chart to the last fraction of a second.
  if (
    recent.length > 0 &&
    Math.floor(sample.receivedAtMs / 50) ===
      Math.floor(recent[recent.length - 1]!.receivedAtMs / 50)
  ) {
    return [...recent.slice(0, -1), sample];
  }
  return [...recent, sample].slice(-220);
}

/** Accumulate the selected VINS source by sensor timestamp, retaining at most limit points.
 * A changed reference frame or restarted timestamp starts a new continuous track.
 */
export function appendTrajectorySample(
  history: PoseSample[],
  sample: PoseSample,
  limit: number,
): PoseSample[] {
  const last = history[history.length - 1];
  if (last != undefined && last.frameId !== sample.frameId) {
    return [sample];
  }
  if (last?.timestampNs === sample.timestampNs) {
    return history;
  }
  const [seconds, nanos] = sample.timestampNs.split(":").map(Number);
  const [lastSeconds, lastNanos] = last?.timestampNs.split(":").map(Number) ?? [];
  if (
    last != undefined &&
    (seconds! < lastSeconds! || (seconds === lastSeconds && nanos! < lastNanos!))
  ) {
    return [sample];
  }
  return [...history.slice(-(Math.max(1, limit) - 1)), sample];
}

export function rotateVector(q: Quaternion, v: Vector3): Vector3 {
  const norm = Math.hypot(q.x, q.y, q.z, q.w);
  const x = q.x / norm,
    y = q.y / norm,
    z = q.z / norm,
    w = q.w / norm;
  const tx = 2 * (y * v.z - z * v.y);
  const ty = 2 * (z * v.x - x * v.z);
  const tz = 2 * (x * v.y - y * v.x);
  return {
    x: v.x + w * tx + (y * tz - z * ty),
    y: v.y + w * ty + (z * tx - x * tz),
    z: v.z + w * tz + (x * ty - y * tx),
  };
}

/** Roll(X), pitch(Y), yaw(Z), in degrees; quaternion is the SDK odometry orientation. */
export function eulerDegrees(q: Quaternion): Vector3 {
  const norm = Math.hypot(q.x, q.y, q.z, q.w);
  const x = q.x / norm,
    y = q.y / norm,
    z = q.z / norm,
    w = q.w / norm;
  const degrees = 180 / Math.PI;
  return {
    x: Math.atan2(2 * (w * x + y * z), 1 - 2 * (x * x + y * y)) * degrees,
    y: Math.asin(Math.max(-1, Math.min(1, 2 * (w * y - z * x)))) * degrees,
    z: Math.atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)) * degrees,
  };
}
