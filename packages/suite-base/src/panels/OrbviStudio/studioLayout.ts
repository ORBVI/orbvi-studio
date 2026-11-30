import type { ImageLayoutPreferences, ImageView } from "./OrbviStudioPanel";
import type { DeviceTransport } from "./deviceConnection";
import type { DeviceStatusModel } from "./deviceStatus";

export const STUDIO_VIEWS: readonly { value: ImageView; label: string }[] = [
  { value: "raw", label: "四路原始图像" },
  { value: "depth", label: "深度" },
  { value: "lidarPointCloud", label: "LiDAR 3D 点云" },
  { value: "depthPanorama", label: "环视深度" },
  { value: "imuAngularVelocity", label: "IMU 角速度" },
  { value: "imuLinearAcceleration", label: "IMU 线加速度" },
  { value: "panorama", label: "全景画面" },
  { value: "stereo", label: "矫正图" },
  { value: "bev", label: "BEV" },
  { value: "visualPointCloud", label: "视觉点云" },
  { value: "densePointCloud", label: "稠密彩色点云" },
  { value: "vioPose", label: "定位位姿" },
];

export type StudioTile = {
  view: ImageView;
  preferences: ImageLayoutPreferences;
  uvcCameraIndex?: number;
};
export type FourVlLayout = {
  columns: number[];
  // Row percentages per column; tiles are ordered column-first, then top-to-bottom.
  rows: number[][];
  tiles: StudioTile[];
};
export type DeviceLayoutPreset = "4vl" | "non4vl" | "lite" | "uvc";
export type StudioLayoutState = {
  layoutInitialized: boolean;
  viewerMode: "single" | DeviceLayoutPreset;
  fourVlLayout: FourVlLayout;
  nonFourVlLayout: FourVlLayout;
  fourVLiteLayout: FourVlLayout;
  uvcLayout: FourVlLayout;
};

export const DEVICE_LAYOUT_KEYS = {
  "4vl": "fourVlLayout",
  non4vl: "nonFourVlLayout",
  lite: "fourVLiteLayout",
  uvc: "uvcLayout",
} as const satisfies Record<DeviceLayoutPreset, keyof StudioLayoutState>;

function record(value: unknown): Record<string, unknown> {
  return typeof value === "object" && value != undefined && !Array.isArray(value)
    ? (value as Record<string, unknown>)
    : {};
}

// Only explicit SDK product/model identity selects the preset. 4V Lite is not 4VL.
export function isFourVlDevice(
  status?: Pick<DeviceStatusModel, "product" | "deviceModel">,
): boolean {
  return [status?.product, status?.deviceModel].some(
    (value) => value != undefined && /(?:^|[\s_-])4vl(?:$|[\s_-])/i.test(value.trim()),
  );
}

// The UVC diagnostic layout comes from the connection mode. Other presets use SDK identity.
export function deviceLayoutPreset(
  status?: Pick<DeviceStatusModel, "product" | "deviceModel"> &
    Partial<Pick<DeviceStatusModel, "hardwareProfile">>,
  transport?: DeviceTransport,
): DeviceLayoutPreset | undefined {
  if (transport === "uvc") {
    return "uvc";
  }
  if (
    [status?.deviceModel, status?.hardwareProfile, status?.product].some(
      (identity) =>
        identity != undefined && /(?:^|[\s_-])4v[\s_-]*lite(?:$|[\s_-])/i.test(identity.trim()),
    )
  ) {
    return "lite";
  }
  if (isFourVlDevice(status)) {
    return "4vl";
  }
  const known = [status?.product, status?.deviceModel].some((value) => {
    const identity = value?.trim() ?? "";
    return (
      identity !== "" &&
      !/^(unknown|未上报|未确认|n\/a|orbvi)$/i.test(identity) &&
      !/^uvc/i.test(identity)
    );
  });
  return known ? "non4vl" : undefined;
}

function defaultTile(
  view: ImageView,
  stereoDirection: ImageLayoutPreferences["stereoDirection"] = "front",
): StudioTile {
  return {
    view,
    preferences: {
      rawLayout: "vertical",
      depthLayout: "vertical",
      stereoDirection,
    },
  };
}

export function defaultFourVlLayout(): FourVlLayout {
  return {
    // Reference screenshot: 2048 px wide, content from y=24 to y=1062.
    // Keep the measured proportions independent of the host panel's size.
    columns: [14.3, 24, 15.9, 22.9, 22.9],
    rows: [[100], [29.1, 23.1, 22.7, 25.1], [100], [52.8, 47.2], [66.4, 33.6]],
    tiles: [
      defaultTile("raw"),
      ...(["front", "right", "rear", "left"] as const).map((direction) =>
        defaultTile("stereo", direction),
      ),
      defaultTile("depth"),
      defaultTile("depthPanorama"),
      defaultTile("panorama"),
      defaultTile("densePointCloud"),
      defaultTile("imuLinearAcceleration"),
    ],
  };
}

export function defaultNonFourVlLayout(): FourVlLayout {
  return {
    // Non-4VL reference: boundaries at x=298/841/1162/1591 of 2048px.
    columns: [14.55, 26.51, 15.67, 20.95, 22.32],
    rows: [[100], [24.9, 24.9, 24.9, 25.3], [100], [59.8, 40.2], [29.8, 30, 40.2]],
    tiles: [
      defaultTile("raw"),
      ...(["front", "right", "rear", "left"] as const).map((direction) =>
        defaultTile("stereo", direction),
      ),
      defaultTile("depth"),
      defaultTile("vioPose"),
      defaultTile("panorama"),
      defaultTile("imuAngularVelocity"),
      defaultTile("imuLinearAcceleration"),
      defaultTile("depthPanorama"),
    ],
  };
}

function defaultUvcLayout(): FourVlLayout {
  return {
    columns: [50, 50],
    rows: [
      [50, 50],
      [50, 50],
    ],
    // Layout storage is column-first, so cameras 0 and 1 appear on the top row.
    tiles: [0, 2, 1, 3].map((uvcCameraIndex) => ({
      ...defaultTile("raw"),
      uvcCameraIndex,
    })),
  };
}

function defaultFourVLiteLayout(): FourVlLayout {
  return {
    columns: [19, 34, 19, 28],
    rows: [[100], [25, 25, 25, 25], [100], [60, 40]],
    tiles: [
      defaultTile("raw"),
      ...(["front", "right", "rear", "left"] as const).map((direction) =>
        defaultTile("stereo", direction),
      ),
      defaultTile("depth"),
      defaultTile("panorama"),
      defaultTile("depthPanorama"),
    ],
  };
}

export function defaultDeviceLayout(preset: DeviceLayoutPreset): FourVlLayout {
  switch (preset) {
    case "4vl":
      return defaultFourVlLayout();
    case "non4vl":
      return defaultNonFourVlLayout();
    case "lite":
      return defaultFourVLiteLayout();
    case "uvc":
      return defaultUvcLayout();
  }
}

function legacyFourVlLayout(): FourVlLayout {
  return {
    columns: [21, 21, 36, 22],
    rows: [[100], [100], [68, 32], [30, 30, 40]],
    tiles: STUDIO_VIEWS.slice(0, 7).map(({ value }) => defaultTile(value)),
  };
}

const MIN_COLUMN_PERCENT = 10;

function validSizes(value: unknown, length: number, minimum: number): value is number[] {
  return (
    Array.isArray(value) &&
    value.length === length &&
    value.every((size) => typeof size === "number" && Number.isFinite(size) && size >= minimum) &&
    Math.abs((value as number[]).reduce((sum, size) => sum + size, 0) - 100) < 0.01
  );
}

export function restoreFourVlLayout(value: unknown): FourVlLayout {
  return restoreDeviceLayout(value, "4vl");
}

export function restoreDeviceLayout(value: unknown, preset: DeviceLayoutPreset): FourVlLayout {
  const state = record(value);
  // Keep the previous four-column/seven-view layout when it was saved by a user.
  const legacy =
    preset === "4vl" &&
    Array.isArray(state.columns) &&
    state.columns.length === 4 &&
    ((Array.isArray(state.rows) && state.rows.length === 4) ||
      (state.rows == undefined && ("centerSplit" in state || "rightSplits" in state)));
  const defaults = legacy ? legacyFourVlLayout() : defaultDeviceLayout(preset);
  let columns = validSizes(state.columns, defaults.columns.length, MIN_COLUMN_PERCENT)
    ? state.columns
    : defaults.columns;
  if (preset === "lite" && validSizes(state.columns, 3, MIN_COLUMN_PERCENT)) {
    // Reserve the new panorama column and keep the old columns' proportions above the resize minimum.
    const panoramaWidth = defaults.columns[3]!;
    const adjustableWidth = 100 - state.columns.length * MIN_COLUMN_PERCENT;
    const scale = (adjustableWidth - panoramaWidth) / adjustableWidth;
    columns = state.columns.map(
      (width) => MIN_COLUMN_PERCENT + (width - MIN_COLUMN_PERCENT) * scale,
    );
    columns.push(panoramaWidth);
  }
  let savedRows: unknown[] = Array.isArray(state.rows) ? state.rows : [];
  if (legacy && state.rows == undefined) {
    const center = typeof state.centerSplit === "number" ? state.centerSplit : 68;
    const right: unknown[] = Array.isArray(state.rightSplits) ? state.rightSplits : [30, 30];
    const first = typeof right[0] === "number" ? right[0] : 30;
    const second = typeof right[1] === "number" ? right[1] : 30;
    savedRows = [[100], [100], [center, 100 - center], [first, second, 100 - first - second]];
  }
  const tiles: unknown[] = Array.isArray(state.tiles) ? state.tiles : [];
  return {
    columns: [...columns],
    rows: defaults.rows.map((fallback, index) => {
      const row = savedRows[index];
      return validSizes(row, fallback.length, 15) ? [...row] : [...fallback];
    }),
    tiles: defaults.tiles.map((fallback, index) => {
      // UVC tiles have fixed camera assignments. Only their sizes are customizable.
      if (preset === "uvc") {
        return fallback;
      }
      const tile = record(tiles[index]);
      const preferences = record(tile.preferences);
      const imageLayout = (layout: unknown, fallbackLayout: ImageLayoutPreferences["rawLayout"]) =>
        layout === "grid" || layout === "horizontal" || layout === "vertical"
          ? layout
          : fallbackLayout;
      return {
        view: STUDIO_VIEWS.find(({ value: view }) => view === tile.view)?.value ?? fallback.view,
        preferences: {
          rawLayout: imageLayout(preferences.rawLayout, fallback.preferences.rawLayout),
          depthLayout: imageLayout(preferences.depthLayout, fallback.preferences.depthLayout),
          stereoDirection: ["front", "right", "rear", "left"].includes(
            String(preferences.stereoDirection),
          )
            ? (preferences.stereoDirection as ImageLayoutPreferences["stereoDirection"])
            : fallback.preferences.stereoDirection,
        },
      };
    }),
  };
}

export function restoreStudioLayoutState(value: unknown): StudioLayoutState {
  const state = record(value);
  // Explicit old single-panel selections count as user settings; config-only states do not.
  const legacySelection = STUDIO_VIEWS.some(({ value: view }) => view === state.imageView);
  return {
    layoutInitialized:
      typeof state.layoutInitialized === "boolean" ? state.layoutInitialized : legacySelection,
    viewerMode:
      state.viewerMode === "4vl" ||
      state.viewerMode === "non4vl" ||
      state.viewerMode === "lite" ||
      state.viewerMode === "uvc"
        ? state.viewerMode
        : "single",
    fourVlLayout: restoreFourVlLayout(state.fourVlLayout),
    nonFourVlLayout: restoreDeviceLayout(state.nonFourVlLayout, "non4vl"),
    fourVLiteLayout: restoreDeviceLayout(state.fourVLiteLayout, "lite"),
    uvcLayout: restoreDeviceLayout(state.uvcLayout, "uvc"),
  };
}

function resizeAdjacent(
  sizes: readonly number[],
  index: number,
  delta: number,
  minimum: number,
): number[] {
  const next = [...sizes];
  const first = sizes[index];
  const second = sizes[index + 1];
  if (first == undefined || second == undefined || !Number.isFinite(delta)) {
    return next;
  }
  const change = Math.max(minimum - first, Math.min(second - minimum, delta));
  next[index] = first + change;
  next[index + 1] = second - change;
  return next;
}

export function resizeColumns(columns: readonly number[], index: number, delta: number): number[] {
  return resizeAdjacent(columns, index, delta, MIN_COLUMN_PERCENT);
}

export function resizeRows(rows: readonly number[], index: number, delta: number): number[] {
  return resizeAdjacent(rows, index, delta, 15);
}
