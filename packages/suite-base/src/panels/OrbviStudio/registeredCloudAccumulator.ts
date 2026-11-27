import type { CloudChunk } from "./pointCloudRenderer";

const DEFAULT_MAX_BYTES = 6 * 1024 * 1024 * 1024;
const DEFAULT_RETAIN_BYTES = 5 * 1024 * 1024 * 1024;
const DEFAULT_MAX_FRAME_BYTES = 256 * 1024 * 1024;
const DEFAULT_RETENTION_MS = 1_000_000;
const BYTES_PER_POINT = 3 * Float32Array.BYTES_PER_ELEMENT + 3;
const BUDGET_NOTICE = "点云缓存已达上限，保留时间不足 1000 秒";
// Eight bins per power of two give a < 9.1% radius overestimate without sorting
// or retaining distances. The range covers the norm of every finite Float32 XYZ.
const VIEW_BINS_PER_OCTAVE = 8;
const VIEW_HISTOGRAM_BINS = 1056;
const VIEW_MIN_EXPONENT = -2;
const VIEW_QUANTILE = 0.99;

export type AccumulatedCloud = {
  chunks: readonly CloudChunk[];
  pointCount: number;
  frameCount: number;
  lastFramePoints: number;
  evictedFrameCount: number;
  evictedPointCount: number;
  /** Complete retained world bounds, including distant points, for depth clipping. */
  radius: number;
  /** Robust default framing only; no source points are removed or transformed. */
  viewRadius: number;
  notice?: string;
  full: boolean;
};

type Timestamp = { sec: number; nsec: number };
type PackedCloud = {
  message: object;
  data: Uint8Array;
  stride: number;
  offsets: readonly [number, number, number, number, number, number];
  timestamp?: Timestamp;
};
type DecodeResult = { cloud: PackedCloud; error?: never } | { error: string; cloud?: never };

function record(value: unknown): Record<string, unknown> | undefined {
  return typeof value === "object" && value != undefined && !Array.isArray(value)
    ? (value as Record<string, unknown>)
    : undefined;
}

function timestamp(value: unknown): Timestamp | undefined {
  const stamp = record(value);
  if (
    stamp == undefined ||
    typeof stamp.sec !== "number" ||
    typeof stamp.nsec !== "number" ||
    !Number.isSafeInteger(stamp.sec) ||
    stamp.sec < 0 ||
    !Number.isInteger(stamp.nsec) ||
    stamp.nsec < 0 ||
    stamp.nsec >= 1_000_000_000
  ) {
    return undefined;
  }
  return { sec: stamp.sec, nsec: stamp.nsec };
}

function compareTimestamp(left: Timestamp, right: Timestamp): number {
  return left.sec === right.sec ? left.nsec - right.nsec : left.sec - right.sec;
}

/** Validate the STUDIO PointCloud contract; coordinates already belong to camera_init. */
function packedCloud(message: unknown): DecodeResult {
  const cloud = record(message);
  if (cloud == undefined) {
    return { error: "点云格式无效，已清空累计" };
  }
  if (cloud.frame_id !== "camera_init") {
    return { error: "点云坐标系不是 camera_init，已清空累计" };
  }
  const data =
    cloud.data instanceof Uint8Array
      ? cloud.data
      : cloud.data instanceof ArrayBuffer
        ? new Uint8Array(cloud.data)
        : undefined;
  const stride = cloud.point_stride;
  if (
    data == undefined ||
    typeof stride !== "number" ||
    !Number.isInteger(stride) ||
    stride < 15 ||
    stride > 1024 ||
    data.byteLength % stride !== 0 ||
    !Array.isArray(cloud.fields)
  ) {
    return { error: "点云格式无效，已清空累计" };
  }
  const fields = cloud.fields as unknown[];
  const offset = (name: string, type: number, bytes: number): number | undefined => {
    const matches = fields.map(record).filter((field) => field?.name === name);
    if (matches.length !== 1) {
      return undefined;
    }
    const field = matches[0]!;
    return field.type === type &&
      typeof field.offset === "number" &&
      Number.isInteger(field.offset) &&
      field.offset >= 0 &&
      field.offset + bytes <= stride
      ? field.offset
      : undefined;
  };
  // foxglove.PackedElementField uses FLOAT32=7 and UINT8=1.
  const x = offset("x", 7, 4),
    y = offset("y", 7, 4),
    z = offset("z", 7, 4);
  const red = offset("red", 1, 1),
    green = offset("green", 1, 1),
    blue = offset("blue", 1, 1);
  if (
    x == undefined ||
    y == undefined ||
    z == undefined ||
    red == undefined ||
    green == undefined ||
    blue == undefined
  ) {
    return { error: "点云坐标或 RGB 字段无效，已清空累计" };
  }
  const stamp = timestamp(cloud.timestamp);
  if (cloud.timestamp != undefined && stamp == undefined) {
    return { error: "点云时间戳无效，已清空累计" };
  }
  return {
    cloud: {
      message: cloud,
      data,
      stride,
      offsets: [x, y, z, red, green, blue],
      timestamp: stamp,
    },
  };
}

/** Append complete scans without geometric filtering, resampling, or color quantization. */
export class RegisteredCloudAccumulator {
  readonly #maxBytes: number;
  readonly #retainBytes: number;
  readonly #maxFrameBytes: number;
  #chunks: CloudChunk[] = [];
  #frameRadii: number[] = [];
  #frameHistograms: Uint32Array[] = [];
  readonly #radiusHistogram = new Float64Array(VIEW_HISTOGRAM_BINS);
  #frameReceivedAtMs: number[] = [];
  #pointCount = 0;
  #lastFramePoints = 0;
  #evictedFrameCount = 0;
  #evictedPointCount = 0;
  #byteLength = 0;
  #radius = 4;
  #viewRadius = 4;
  #lastTimestamp?: Timestamp;
  #lastMessage?: object;
  #notice?: string;
  #budgetLimitedUntilMs?: number;
  #snapshot?: AccumulatedCloud;

  public constructor(
    maxBytes = DEFAULT_MAX_BYTES,
    retainBytes = maxBytes === DEFAULT_MAX_BYTES ? DEFAULT_RETAIN_BYTES : maxBytes,
    maxFrameBytes = Math.min(maxBytes, DEFAULT_MAX_FRAME_BYTES),
  ) {
    if (!Number.isSafeInteger(maxBytes) || maxBytes < 0) {
      throw new RangeError("Point-cloud memory budget must be a nonnegative safe integer");
    }
    if (!Number.isSafeInteger(retainBytes) || retainBytes < 0 || retainBytes > maxBytes) {
      throw new RangeError(
        "Point-cloud retention budget must be between zero and the memory budget",
      );
    }
    if (!Number.isSafeInteger(maxFrameBytes) || maxFrameBytes < 0 || maxFrameBytes > maxBytes) {
      throw new RangeError(
        "Point-cloud single-frame budget must be between zero and the memory budget",
      );
    }
    this.#maxBytes = maxBytes;
    this.#retainBytes = retainBytes;
    this.#maxFrameBytes = maxFrameBytes;
  }

  public clear(): void {
    this.#chunks = [];
    this.#frameRadii = [];
    this.#frameHistograms = [];
    this.#radiusHistogram.fill(0);
    this.#frameReceivedAtMs = [];
    this.#pointCount = 0;
    this.#lastFramePoints = 0;
    this.#evictedFrameCount = 0;
    this.#evictedPointCount = 0;
    this.#byteLength = 0;
    this.#radius = 4;
    this.#viewRadius = 4;
    this.#lastTimestamp = undefined;
    this.#lastMessage = undefined;
    this.#notice = undefined;
    this.#budgetLimitedUntilMs = undefined;
    this.#snapshot = undefined;
  }

  #evictOldest(): void {
    const oldest = this.#chunks.shift();
    if (oldest == undefined) {
      return;
    }
    this.#frameRadii.shift();
    const histogram = this.#frameHistograms.shift()!;
    for (let index = 0; index < VIEW_HISTOGRAM_BINS; index++) {
      this.#radiusHistogram[index] = this.#radiusHistogram[index]! - histogram[index]!;
    }
    this.#frameReceivedAtMs.shift();
    this.#pointCount -= oldest.pointCount;
    this.#byteLength -= oldest.positions.byteLength + oldest.colors.byteLength;
    this.#evictedFrameCount++;
    this.#evictedPointCount += oldest.pointCount;
  }

  #finishEviction(): void {
    // Metadata only: historical coordinates are never decoded or walked again.
    this.#radius = 4;
    for (const radius of this.#frameRadii) {
      this.#radius = Math.max(this.#radius, radius);
    }
    this.#updateViewRadius();
    if (this.#chunks.length === 0) {
      this.#lastFramePoints = 0;
    }
    this.#snapshot = undefined;
  }

  #updateViewRadius(): void {
    this.#viewRadius = 4;
    const target = Math.ceil(this.#pointCount * VIEW_QUANTILE);
    if (target === 0) {
      return;
    }
    let count = 0;
    for (let index = 0; index < VIEW_HISTOGRAM_BINS; index++) {
      count += this.#radiusHistogram[index]!;
      if (count >= target) {
        const upperRadius = 2 ** (VIEW_MIN_EXPONENT + (index + 1) / VIEW_BINS_PER_OCTAVE);
        this.#viewRadius = Math.max(4, Math.min(this.#radius, upperRadius * 1.1));
        return;
      }
    }
    // Retain a usable full-scene fallback if metadata is ever inconsistent.
    this.#viewRadius = this.#radius;
  }

  /** Expire whole scans by monotonic arrival time, even when source timestamps are absent. */
  public expire(nowMs = performance.now()): boolean {
    if (!Number.isFinite(nowMs)) {
      throw new RangeError("Point-cloud arrival time must be finite");
    }
    // A budget-evicted frame stops affecting the 1000-second window at its
    // original expiry time. Keep warning until the newest such gap has aged out.
    const recovered =
      this.#budgetLimitedUntilMs != undefined && nowMs >= this.#budgetLimitedUntilMs;
    if (recovered) {
      this.#budgetLimitedUntilMs = undefined;
    }
    let evicted = false;
    while (
      this.#frameReceivedAtMs.length > 0 &&
      nowMs - this.#frameReceivedAtMs[0]! >= DEFAULT_RETENTION_MS
    ) {
      this.#evictOldest();
      evicted = true;
    }
    if (evicted) {
      this.#finishEviction();
    } else if (recovered) {
      this.#snapshot = undefined;
    }
    return evicted || recovered;
  }

  public append(message: unknown, receivedAtMs = performance.now()): void {
    if (!Number.isFinite(receivedAtMs)) {
      throw new RangeError("Point-cloud arrival time must be finite");
    }
    const decoded = packedCloud(message);
    if (decoded.cloud == undefined) {
      this.clear();
      this.#notice = decoded.error;
      return;
    }
    const cloud = decoded.cloud;
    if (cloud.message === this.#lastMessage) {
      return;
    }
    let resetNotice: string | undefined;
    if (cloud.timestamp != undefined && this.#lastTimestamp != undefined) {
      const order = compareTimestamp(cloud.timestamp, this.#lastTimestamp);
      if (order === 0) {
        return;
      }
      if (order < 0) {
        this.clear();
        resetNotice = "点云时间回退，已重新累计";
      }
    }
    this.expire(receivedAtMs);
    const {
      data,
      stride,
      offsets: [x, y, z, red, green, blue],
    } = cloud;
    const sourceCount = data.byteLength / stride;
    const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
    let validCount = 0;
    let frameRadius = 0;
    const frameHistogram = new Uint32Array(VIEW_HISTOGRAM_BINS);
    // Count first, so one large/invalid scan cannot allocate beyond the budget.
    // Both passes visit this scan only; no historical points are traversed.
    for (let index = 0; index < sourceCount; index++) {
      const base = index * stride;
      const px = view.getFloat32(base + x, true);
      const py = view.getFloat32(base + y, true);
      const pz = view.getFloat32(base + z, true);
      if (!Number.isFinite(px) || !Number.isFinite(py) || !Number.isFinite(pz)) {
        continue;
      }
      validCount++;
      const distance = Math.hypot(px, py, pz);
      frameRadius = Math.max(frameRadius, distance);
      const bin =
        distance <= 2 ** VIEW_MIN_EXPONENT
          ? 0
          : Math.max(
              0,
              Math.min(
                VIEW_HISTOGRAM_BINS - 1,
                Math.floor((Math.log2(distance) - VIEW_MIN_EXPONENT) * VIEW_BINS_PER_OCTAVE),
              ),
            );
      frameHistogram[bin] = frameHistogram[bin]! + 1;
    }
    if (validCount === 0) {
      this.clear();
      this.#notice = "点云没有有效坐标，已清空累计";
      return;
    }
    const addedBytes = validCount * BYTES_PER_POINT;
    if (addedBytes > this.#maxBytes || addedBytes > this.#maxFrameBytes) {
      this.#notice = "单帧点云超过内存上限，已跳过此帧，继续接收后续帧";
      this.#lastTimestamp = cloud.timestamp;
      this.#lastMessage = cloud.message;
      this.#snapshot = undefined;
      return;
    }

    // Reserve headroom before allocating the new scan. Remove complete oldest
    // scans only; a scan larger than the retention target can stand on its own.
    const retentionLimit = Math.max(this.#retainBytes, addedBytes);
    let evicted = false;
    while (this.#byteLength + addedBytes > retentionLimit) {
      if (this.#chunks.length === 0) {
        break;
      }
      const evictedAtMs = this.#frameReceivedAtMs[0]!;
      this.#budgetLimitedUntilMs = Math.max(
        this.#budgetLimitedUntilMs ?? -Infinity,
        evictedAtMs + DEFAULT_RETENTION_MS,
      );
      this.#evictOldest();
      evicted = true;
    }
    if (evicted) {
      this.#finishEviction();
    }

    let positions: Float32Array;
    let colors: Uint8Array;
    try {
      positions = new Float32Array(validCount * 3);
      colors = new Uint8Array(validCount * 3);
    } catch {
      this.#lastFramePoints = this.#chunks[this.#chunks.length - 1]?.pointCount ?? 0;
      this.#lastTimestamp = cloud.timestamp;
      this.#lastMessage = cloud.message;
      this.#notice = "点云内存分配失败，继续接收后续帧";
      this.#snapshot = undefined;
      return;
    }
    let target = 0;
    for (let index = 0; index < sourceCount; index++) {
      const base = index * stride;
      const px = view.getFloat32(base + x, true);
      const py = view.getFloat32(base + y, true);
      const pz = view.getFloat32(base + z, true);
      if (!Number.isFinite(px) || !Number.isFinite(py) || !Number.isFinite(pz)) {
        continue;
      }
      positions[target] = px;
      positions[target + 1] = py;
      positions[target + 2] = pz;
      colors[target] = view.getUint8(base + red);
      colors[target + 1] = view.getUint8(base + green);
      colors[target + 2] = view.getUint8(base + blue);
      target += 3;
    }
    this.#chunks.push({ positions, colors, pointCount: validCount });
    this.#frameRadii.push(frameRadius);
    this.#frameHistograms.push(frameHistogram);
    for (let index = 0; index < VIEW_HISTOGRAM_BINS; index++) {
      this.#radiusHistogram[index] = this.#radiusHistogram[index]! + frameHistogram[index]!;
    }
    this.#frameReceivedAtMs.push(receivedAtMs);
    this.#pointCount += validCount;
    this.#lastFramePoints = validCount;
    this.#byteLength += addedBytes;
    this.#radius = Math.max(this.#radius, frameRadius);
    this.#updateViewRadius();
    this.#lastTimestamp = cloud.timestamp;
    this.#lastMessage = cloud.message;
    this.#notice = resetNotice;
    this.#snapshot = undefined;
  }

  public snapshot(): AccumulatedCloud {
    this.#snapshot ??= {
      chunks: [...this.#chunks],
      pointCount: this.#pointCount,
      frameCount: this.#chunks.length,
      lastFramePoints: this.#lastFramePoints,
      evictedFrameCount: this.#evictedFrameCount,
      evictedPointCount: this.#evictedPointCount,
      radius: this.#radius,
      viewRadius: this.#viewRadius,
      notice: this.#notice ?? (this.#budgetLimitedUntilMs == undefined ? undefined : BUDGET_NOTICE),
      full: false,
    };
    return this.#snapshot;
  }
}
