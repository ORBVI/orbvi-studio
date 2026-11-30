import {
  PointerEvent as ReactPointerEvent,
  ReactElement,
  useEffect,
  useRef,
  useState,
} from "react";

import {
  ImuSample,
  PoseSample,
  Quaternion,
  Telemetry,
  Vector3,
  VioSource,
  eulerDegrees,
  rotateVector,
} from "./telemetry";

const AXES = ["x", "y", "z"] as const;
const ALL_AXES = { x: true, y: true, z: true };
const COLORS = { x: "#ff786d", y: "#79d5a6", z: "#78aaff" };
const format = (n: number): string => n.toFixed(3);

function StreamState({
  sample,
  nowMs,
  connected,
}: {
  sample?: { receivedAtMs: number };
  nowMs: number;
  connected: boolean;
}): ReactElement {
  const state = !connected
    ? "设备已断开"
    : sample == undefined
      ? "等待数据"
      : nowMs - sample.receivedAtMs > 5_000
        ? "数据断流"
        : nowMs - sample.receivedAtMs > 2_500
          ? "数据延迟"
          : "实时";
  return (
    <span
      className={`telemetry-state ${state === "实时" ? "telemetry-state--live" : ""}`}
      role="status"
    >
      {state}
    </span>
  );
}

function VectorValues({ value, unit }: { value?: Vector3; unit: string }): ReactElement {
  return (
    <div className="telemetry-values">
      {AXES.map((axis) => (
        <div key={axis}>
          <span style={{ color: COLORS[axis] }}>{axis.toUpperCase()}</span>
          <strong>{value == undefined ? "—" : format(value[axis])}</strong>
          <small>{unit}</small>
        </div>
      ))}
    </div>
  );
}

export function ImuPlot({
  samples,
  metric,
  axes,
}: {
  samples: ImuSample[];
  metric: "angularVelocity" | "linearAcceleration";
  axes: Record<"x" | "y" | "z", boolean>;
}): ReactElement {
  const visible = AXES.filter((axis) => axes[axis]);
  const end = samples[samples.length - 1]?.receivedAtMs ?? 0;
  const window = samples.filter((sample) => end - sample.receivedAtMs <= 10_000);
  const values = window.flatMap((sample) => visible.map((axis) => sample[metric][axis]));
  const maxAbs = Math.max(0.1, ...values.map(Math.abs));
  const x = (ms: number): number => 42 + (ms - (end - 10_000)) * 0.039;
  const y = (value: number): number => 78 - (value / maxAbs) * 61;
  return (
    <svg
      aria-label={`IMU 最近 10 秒曲线，横轴时间（秒），纵轴${metric === "angularVelocity" ? "角速度（rad/s）" : "线加速度（m/s²）"}`}
      className="telemetry-plot"
      viewBox="0 0 450 180"
      role="img"
    >
      <line x1="42" y1="78" x2="432" y2="78" className="telemetry-gridline" />
      <line x1="42" y1="17" x2="432" y2="17" className="telemetry-gridline" />
      <line x1="42" y1="139" x2="432" y2="139" className="telemetry-gridline" />
      <line x1="42" y1="17" x2="42" y2="139" className="telemetry-gridline" />
      <text x="3" y="20">
        {format(maxAbs)}
      </text>
      <text x="26" y="81">
        0
      </text>
      <text x="1" y="142">
        -{format(maxAbs)}
      </text>
      <text x="41" y="159">
        -10 s
      </text>
      <text x="432" y="159" textAnchor="end">
        0s
      </text>
      {visible.map((axis) => (
        <polyline
          key={axis}
          fill="none"
          stroke={COLORS[axis]}
          strokeWidth="2"
          points={window
            .map((sample) => `${x(sample.receivedAtMs)},${y(sample[metric][axis])}`)
            .join(" ")}
        />
      ))}
      {window.length === 0 && (
        <text x="165" y="85">
          等待有效 IMU 数据
        </text>
      )}
      {visible.length === 0 && (
        <text x="165" y="85">
          请选择至少一个坐标轴
        </text>
      )}
    </svg>
  );
}

export type PoseCamera = { yaw: number; pitch: number; zoom: number };
export const DEFAULT_POSE_CAMERA: PoseCamera = {
  yaw: Math.PI / 4,
  pitch: 0.46,
  zoom: 1,
};

/** Camera-only rotation: the SDK position and orientation never change on drag. */
export function projectPosePoint(
  point: Vector3,
  center: Vector3,
  scale: number,
  camera: PoseCamera,
): [number, number] {
  const x = (point.x - center.x) * scale * camera.zoom;
  const y = (point.y - center.y) * scale * camera.zoom;
  const z = (point.z - center.z) * scale * camera.zoom;
  const horizontal = Math.cos(camera.yaw) * x - Math.sin(camera.yaw) * y;
  const depth = Math.sin(camera.yaw) * x + Math.cos(camera.yaw) * y;
  return [200 + horizontal, 108 + Math.sin(camera.pitch) * depth - Math.cos(camera.pitch) * z];
}

export function rotatePoseCamera(camera: PoseCamera, dx: number, dy: number): PoseCamera {
  return {
    ...camera,
    yaw: camera.yaw + dx * 0.008,
    pitch: Math.max(-1.45, Math.min(1.45, camera.pitch + dy * 0.008)),
  };
}

function endpoint(origin: Vector3, quaternion: Quaternion, axis: Vector3, length: number): Vector3 {
  const rotated = rotateVector(quaternion, axis);
  return {
    x: origin.x + rotated.x * length,
    y: origin.y + rotated.y * length,
    z: origin.z + rotated.z * length,
  };
}

/** Rebase only the displayed position; the SDK pose and its orientation remain untouched. */
export function relativePosePosition(pose: PoseSample, origin: Vector3): PoseSample {
  return {
    ...pose,
    position: {
      x: pose.position.x - origin.x,
      y: pose.position.y - origin.y,
      z: pose.position.z - origin.z,
    },
  };
}

export function PoseView({
  samples,
  latest = samples[samples.length - 1],
}: {
  samples: PoseSample[];
  latest?: PoseSample;
}): ReactElement {
  const [camera, setCamera] = useState<PoseCamera>(DEFAULT_POSE_CAMERA);
  const drag = useRef<{ id: number; x: number; y: number }>();
  const svgRef = useRef<SVGSVGElement>(null);
  useEffect(() => {
    const svg = svgRef.current;
    if (svg == undefined) {
      return;
    }
    const wheel = (event: WheelEvent): void => {
      event.preventDefault();
      setCamera((current) => ({
        ...current,
        zoom: Math.max(0.3, Math.min(5, current.zoom * (event.deltaY > 0 ? 0.9 : 1.1))),
      }));
    };
    svg.addEventListener("wheel", wheel, { passive: false });
    return () => {
      svg.removeEventListener("wheel", wheel);
    };
  }, []);
  const startDrag = (event: ReactPointerEvent<SVGSVGElement>): void => {
    if (event.button !== 0 || drag.current != undefined) {
      return;
    }
    drag.current = { id: event.pointerId, x: event.clientX, y: event.clientY };
    event.currentTarget.setPointerCapture(event.pointerId);
  };
  const moveDrag = (event: ReactPointerEvent<SVGSVGElement>): void => {
    const previous = drag.current;
    if (previous?.id !== event.pointerId) {
      return;
    }
    drag.current = { id: event.pointerId, x: event.clientX, y: event.clientY };
    setCamera((current) =>
      rotatePoseCamera(current, event.clientX - previous.x, event.clientY - previous.y),
    );
  };
  const stopDrag = (event: ReactPointerEvent<SVGSVGElement>): void => {
    if (drag.current?.id !== event.pointerId) {
      return;
    }
    drag.current = undefined;
    if (event.currentTarget.hasPointerCapture(event.pointerId)) {
      event.currentTarget.releasePointerCapture(event.pointerId);
    }
  };
  const center = latest?.position ?? { x: 0, y: 0, z: 0 };
  const trail = samples;
  const extent = Math.max(
    1,
    ...trail.flatMap(({ position }) => AXES.map((axis) => Math.abs(position[axis] - center[axis]))),
  );
  const scale = Math.min(65, 95 / extent);
  const posePoint = projectPosePoint(center, center, scale, camera);
  const axes =
    latest == undefined
      ? []
      : AXES.map((axis) => ({
          axis,
          end: projectPosePoint(
            endpoint(
              latest.position,
              latest.orientation,
              {
                x: axis === "x" ? 1 : 0,
                y: axis === "y" ? 1 : 0,
                z: axis === "z" ? 1 : 0,
              },
              0.7 * extent,
            ),
            center,
            scale,
            camera,
          ),
        }));
  return (
    <svg
      className="pose-view"
      onPointerDown={startDrag}
      onPointerMove={moveDrag}
      onPointerUp={stopDrag}
      onPointerCancel={stopDrag}
      onLostPointerCapture={(event) => {
        if (drag.current?.id === event.pointerId) {
          drag.current = undefined;
        }
      }}
      ref={svgRef}
      viewBox="0 0 400 220"
      role="img"
      aria-label="3D 位姿：拖动旋转视角，滚轮缩放轨迹与姿态坐标轴"
    >
      <line x1="65" y1="165" x2="335" y2="165" className="telemetry-gridline" />
      <line x1="200" y1="28" x2="200" y2="195" className="telemetry-gridline" />
      {trail.length > 1 && (
        <polyline
          fill="none"
          stroke="#56d7c6"
          strokeWidth="2"
          points={trail
            .map(({ position }) => projectPosePoint(position, center, scale, camera).join(","))
            .join(" ")}
        />
      )}
      {latest == undefined ? (
        <text x="110" y="110">
          等待有效定位位姿数据
        </text>
      ) : (
        <>
          <circle cx={posePoint[0]} cy={posePoint[1]} r="4" fill="#ffffff" />
          {axes.map(({ axis, end }) => (
            <g key={axis}>
              <line
                x1={posePoint[0]}
                y1={posePoint[1]}
                x2={end[0]}
                y2={end[1]}
                stroke={COLORS[axis]}
                strokeWidth="3"
              />
              <text x={end[0] + 4} y={end[1] - 4} fill={COLORS[axis]}>
                {axis.toUpperCase()}
              </text>
            </g>
          ))}
        </>
      )}
      <text x="10" y="210">
        轨迹 · 青色 / 姿态轴 · X 红 Y 绿 Z 蓝
      </text>
    </svg>
  );
}

export function ImuSection({
  telemetry,
  nowMs,
  connected,
  metric,
}: {
  telemetry: Telemetry;
  nowMs: number;
  connected: boolean;
  metric: "angularVelocity" | "linearAcceleration";
}): ReactElement {
  const imu = telemetry.imu[telemetry.imu.length - 1];
  const unit = metric === "angularVelocity" ? "rad/s" : "m/s²";
  const title = metric === "angularVelocity" ? "IMU 角速度" : "IMU 线加速度";
  return (
    <section className="image-section telemetry-section" aria-label={title}>
      <div className="image-section__header">
        <div>
          <h3>{title}</h3>
        </div>
        <StreamState sample={imu} nowMs={nowMs} connected={connected} />
      </div>
      <ImuPlot samples={telemetry.imu} metric={metric} axes={ALL_AXES} />
      <VectorValues value={imu?.[metric]} unit={unit} />
    </section>
  );
}

export function VioSection({
  telemetry,
  nowMs,
  connected,
}: {
  telemetry: Telemetry;
  nowMs: number;
  connected: boolean;
}): ReactElement {
  const [source, setSource] = useState<VioSource>("optimized");
  const poses = telemetry.vio[source];
  const pose = poses[poses.length - 1];
  const trail = telemetry.trajectory[source];
  const angles = pose == undefined ? undefined : eulerDegrees(pose.orientation);
  return (
    <section className="image-section telemetry-section" aria-label="定位位置姿态与 3D 位姿">
      <div className="image-section__header">
        <div>
          <h3>位置、姿态与 3D 位姿</h3>
        </div>
        <StreamState sample={pose} nowMs={nowMs} connected={connected} />
      </div>
      <div className="telemetry-controls">
        <label>
          位姿来源{" "}
          <select
            aria-label="定位位姿类型"
            value={source}
            onChange={(event) => {
              setSource(event.target.value as VioSource);
            }}
          >
            <option value="optimized">优化位姿</option>
            <option value="propagated">传播位姿</option>
          </select>
        </label>
      </div>
      <PoseView samples={trail} latest={pose} />
      <h4>位置 · m</h4>
      <VectorValues value={pose?.position} unit="m" />
      <h4>姿态 · Roll (X) / Pitch (Y) / Yaw (Z) · °</h4>
      <VectorValues value={angles} unit="°" />
    </section>
  );
}
