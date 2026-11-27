/** Foxglove RawImage metric depths published by the SDK adapter (little-endian pixels). */
export type DisplayRange = { min: number; max: number };

export type ScalarPixels = {
  width: number;
  height: number;
  rgba: Uint8ClampedArray;
  invalidCount: number;
  validCount: number;
  displayRange?: DisplayRange;
};

export const LITE_DEPTH_RANGE = { min: 0.2, max: 8 } as const;
const JET_SIZE = 4096;
const JET = new Uint8Array(JET_SIZE * 3);
for (let index = 0; index < JET_SIZE; index++) {
  const t = (4 * index) / (JET_SIZE - 1);
  [3, 2, 1].forEach((center, channel) => {
    JET[index * 3 + channel] = Math.floor(
      255 * Math.max(0, Math.min(1, 1.5 - Math.abs(t - center))),
    );
  });
}

function byteView(data: unknown): Uint8Array | undefined {
  if (data instanceof Uint8Array) {
    return data;
  }
  if (data instanceof ArrayBuffer) {
    return new Uint8Array(data);
  }
  if (
    Array.isArray(data) &&
    data.every((item) => Number.isInteger(item) && item >= 0 && item <= 255)
  ) {
    return Uint8Array.from(data);
  }
  return undefined;
}

// Near → red, far → blue; shared by directional depth and spherical depth.
export function pseudoColor(t: number): [number, number, number] {
  const hue = Math.max(0, Math.min(1, t)) * 4;
  const segment = Math.min(3, Math.floor(hue));
  const fraction = hue - segment;
  const stops: [number, number, number][] = [
    [40, 80, 230],
    [35, 210, 230],
    [55, 210, 95],
    [245, 210, 45],
    [235, 65, 55],
  ];
  const a = stops[segment]!;
  const b = stops[segment + 1]!;
  return [0, 1, 2].map((channel) =>
    Math.round(a[channel]! + (b[channel]! - a[channel]!) * fraction),
  ) as [number, number, number];
}

function colorizeMetricDepth(
  message: unknown,
  projection: "directional" | "panorama",
  fixedRange?: DisplayRange,
): ScalarPixels | undefined {
  if (typeof message !== "object" || message == undefined) {
    return undefined;
  }
  const raw = message as Record<string, unknown>;
  const { width, height, step, encoding } = raw;
  const data = byteView(raw.data);
  if (encoding !== "32FC1" && (projection === "panorama" || encoding !== "16UC1")) {
    return undefined;
  }
  const bytesPerPixel = encoding === "16UC1" ? 2 : 4;
  if (
    !Number.isSafeInteger(width) ||
    !Number.isSafeInteger(height) ||
    !Number.isSafeInteger(step) ||
    (width as number) <= 0 ||
    (height as number) <= 0 ||
    (width as number) * (height as number) > 16_000_000 ||
    (step as number) < (width as number) * bytesPerPixel ||
    data?.byteLength !== (step as number) * (height as number)
  ) {
    return undefined;
  }
  const w = width as number;
  const h = height as number;
  const stride = step as number;
  const reader = new DataView(data.buffer, data.byteOffset, data.byteLength);
  const readMetres = (offset: number): number => {
    if (encoding === "16UC1") {
      const sample = reader.getUint16(offset, true);
      return sample === 0xffff ? NaN : sample / 1_000;
    }
    return reader.getFloat32(offset, true);
  };

  let minimum = Number.POSITIVE_INFINITY;
  let maximum = 0;
  if (fixedRange == undefined) {
    for (let y = 0; y < h; y++) {
      for (let x = 0; x < w; x++) {
        const metres = readMetres(y * stride + x * bytesPerPixel);
        if (Number.isFinite(metres) && metres > 0) {
          minimum = Math.min(minimum, metres);
          maximum = Math.max(maximum, metres);
        }
      }
    }
  }

  const rgba = new Uint8ClampedArray(w * h * 4);
  let invalidCount = 0;
  const minimumInverse = 1 / (fixedRange == undefined ? maximum : Math.fround(fixedRange.max));
  const maximumInverse = 1 / (fixedRange == undefined ? minimum : Math.fround(fixedRange.min));
  const span = maximumInverse - minimumInverse;
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const metres = readMetres(y * stride + x * bytesPerPixel);
      const dest = (y * w + x) * 4;
      if (!Number.isFinite(metres) || metres <= 0) {
        rgba[dest] = rgba[dest + 1] = rgba[dest + 2] = fixedRange == undefined ? 20 : 0;
        invalidCount++;
      } else {
        const normalized = span > 1e-12 ? (1 / metres - minimumInverse) / span : 1;
        if (fixedRange == undefined) {
          const [r, g, b] = pseudoColor(normalized);
          rgba[dest] = r;
          rgba[dest + 1] = g;
          rgba[dest + 2] = b;
        } else {
          const index = Math.floor(Math.max(0, Math.min(1, normalized)) * (JET_SIZE - 1)) * 3;
          rgba[dest] = JET[index]!;
          rgba[dest + 1] = JET[index + 1]!;
          rgba[dest + 2] = JET[index + 2]!;
        }
      }
      rgba[dest + 3] = 255;
    }
  }
  return {
    width: w,
    height: h,
    rgba,
    invalidCount,
    validCount: w * h - invalidCount,
    displayRange:
      invalidCount === w * h ? undefined : (fixedRange ?? { min: minimum, max: maximum }),
  };
}

/** Per-frame inverse-distance coloring of each SDK directional depth map. */
export function colorizeDepthImage(message: unknown): ScalarPixels | undefined {
  return colorizeMetricDepth(message, "directional");
}

/** Fixed inverse-distance JET scale shared by all four 4V Lite stereo pairs. */
export function colorizeLiteDepthImage(message: unknown): ScalarPixels | undefined {
  return colorizeMetricDepth(message, "directional", LITE_DEPTH_RANGE);
}

/** Per-frame inverse-distance coloring of the SDK's 32FC1 spherical range image. */
export function colorizeDepthPanorama(message: unknown): ScalarPixels | undefined {
  return colorizeMetricDepth(message, "panorama");
}
