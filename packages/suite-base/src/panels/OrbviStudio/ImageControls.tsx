import { ReactElement } from "react";

import type { ImageView } from "./OrbviStudioPanel";
import type { DeviceTransport } from "./deviceConnection";
import type { RecordingStatus } from "./recording";

export function ImageSettingsButton({
  expanded,
  onToggle,
}: {
  expanded: boolean;
  onToggle: () => void;
}): ReactElement {
  return (
    <button
      aria-label="视图设置"
      aria-expanded={expanded}
      aria-pressed={expanded}
      className="image-page__settings"
      onClick={onToggle}
      title={expanded ? "收起视图设置" : "展开视图设置"}
      type="button"
    >
      <svg
        aria-hidden="true"
        viewBox="0 0 24 24"
        fill="none"
        stroke="currentColor"
        strokeWidth="1.8"
        strokeLinecap="round"
        strokeLinejoin="round"
      >
        <path
          d="M10 2h4l.55 2.33a8 8 0 0 1 1.63.94l2.3-.68 2 3.46-1.74 1.65a8 8 0 0 1 0 1.88l1.74 1.65-2 3.46-2.3-.68a8 8 0 0 1-1.63.94L14 19.28h-4l-.55-2.33a8 8 0 0 1-1.63-.94l-2.3.68-2-3.46 1.74-1.65a8 8 0 0 1 0-1.88L3.52 8.05l2-3.46 2.3.68a8 8 0 0 1 1.63-.94L10 2Z"
          transform="translate(0 1.36)"
        />
        <circle cx="12" cy="12" r="2.7" />
      </svg>
    </button>
  );
}

export type ImageControlsProps = {
  connected: boolean;
  onBack: () => void;
  view: ImageView | "default";
  onViewChange: (view: ImageView) => void;
  onRestoreDefault?: () => void;
  onClearDenseCloud?: () => void;
  defaultLayoutModified?: boolean;
  transport?: DeviceTransport;
  recording?: RecordingStatus;
  recordingPath?: string;
  onRecordingPathChange?: (path: string) => void;
  onRecordingToggle?: () => void;
  recordingError?: string;
};

export function ImageControls({
  connected,
  onBack,
  view,
  onViewChange,
  onRestoreDefault,
  defaultLayoutModified = false,
  transport = "network",
  recording,
  recordingPath = "",
  onRecordingPathChange = () => undefined,
  onRecordingToggle = () => undefined,
  recordingError,
  onClearDenseCloud,
}: ImageControlsProps): ReactElement {
  return (
    <>
      <header className="image-page__header">
        <div>
          <p className="eyebrow">ORBVI STUDIO // 图像监看</p>
          <h2>实时图像</h2>
        </div>
        <button
          aria-label="返回设备信息"
          className="icon-button"
          onClick={onBack}
          title="返回设备信息"
          type="button"
        >
          <span aria-hidden="true">←</span>
        </button>
      </header>

      <section className="recording-console" aria-label="SDK 录包">
        <div className="recording-console__title">
          <strong>SDK 录包 {recording?.active === true ? "● REC" : ""}</strong>
          <span>
            {transport === "uvc"
              ? "4V Lite · 四路图像"
              : transport === "bulk"
                ? "4V Lite · USB Full Bulk · 四路图像 + IMU"
                : transport === "uvc-vendor-bulk"
                  ? "4V Lite · UVC + Bulk · 四路图像 + IMU"
                  : "4V · 四路图像 + IMU"}
          </span>
        </div>
        <div className="recording-console__controls">
          <label>
            本地 MCAP 路径
            <input
              aria-label="本地 MCAP 路径"
              placeholder="/absolute/path/capture.mcap"
              value={recordingPath}
              disabled={recording?.active}
              onChange={(event) => {
                onRecordingPathChange(event.target.value);
              }}
            />
          </label>
          <button
            type="button"
            disabled={!connected || recording?.state === "stopping"}
            onClick={onRecordingToggle}
          >
            {recording?.active === true ? "停止并保存" : "开始录包"}
          </button>
        </div>
        <span role="status" aria-live="polite">
          {recordingError ?? recording?.message ?? "停止后保存到指定路径；录制期间图像持续显示"}
        </span>
        {recording != undefined ? (
          <small>
            图像 {recording.imageMessages.toLocaleString()} 帧 · IMU{" "}
            {recording.imuMessages.toLocaleString()} 条 ·{" "}
            {(recording.bytesWritten / 1048576).toFixed(1)} MiB
            {recording.complete ? ` · 已保存 ${recording.path}` : ""}
          </small>
        ) : undefined}
      </section>
      <label className="image-view-picker">
        <span>视图类型</span>
        <select
          aria-label="选择视图类型"
          value={view === "default" && defaultLayoutModified ? "custom" : view}
          onChange={(event) => {
            if (event.target.value === "default") {
              onRestoreDefault?.();
            } else {
              onViewChange(event.target.value as ImageView);
            }
          }}
        >
          {onRestoreDefault != undefined ? <option value="default">默认布局</option> : undefined}
          {/* Native selects do not fire onChange when the selected option is chosen again.
            Use a non-selectable placeholder for edited dashboards so the default can reset them. */}
          {view === "default" && defaultLayoutModified ? (
            <option value="custom" disabled hidden>
              当前多视图（已调整）
            </option>
          ) : undefined}
          <option value="raw">四路原始图像</option>
          {transport !== "uvc" ? (
            <>
              <option value="stereo">四方向左右目</option>
              <option value="panorama">全景画面</option>
              {transport === "network" ? <option value="bev">鸟瞰画面</option> : undefined}
              <option value="depth">深度</option>
              <option value="depthPanorama">环视深度</option>
              <option value="lidarPointCloud">LiDAR 标准点云</option>
              <option value="visualPointCloud">视觉点云</option>
              {transport === "network" ? (
                <option value="densePointCloud">稠密彩色点云</option>
              ) : undefined}
              <option value="imuAngularVelocity">IMU 角速度</option>
              <option value="imuLinearAcceleration">IMU 线加速度</option>
              <option value="vioPose">位置、姿态与 3D 位姿</option>
            </>
          ) : undefined}
        </select>
      </label>
      {transport === "network" && onClearDenseCloud != undefined ? (
        <div className="dense-cloud-controls">
          <button
            type="button"
            className="page-action"
            onClick={onClearDenseCloud}
            title="清除稠密彩色点云历史并重新累计；定位重新初始化后请清空"
          >
            清空点云累计
          </button>
        </div>
      ) : undefined}
    </>
  );
}
