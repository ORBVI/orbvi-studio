// SPDX-FileCopyrightText: Copyright (C) 2023-2026 Bayerische Motoren Werke Aktiengesellschaft (BMW AG)<lichtblick@bmwgroup.com>
// SPDX-License-Identifier: MPL-2.0

import { ReactElement, useEffect, useMemo, useState } from "react";

import {
  CALIBRATION_CAMERA_ROLES,
  CalibrationClient,
  CalibrationMetric,
  CalibrationServiceConfig,
  CalibrationServiceStatus,
  CameraRole,
  GuidanceLatestView,
  GuidanceSnapshot,
  JobLiveSnapshot,
  SolverRuntimeStatus,
} from "./calibrationClient";
import {
  boardOutlinePoints,
  extractRawImageSource,
  formatMetricValue,
  heatmapCellFill,
  isMetricPassed,
  maxCellCount,
} from "./calibrationGuidance";

export type RawImageFrame = {
  message: unknown;
  receivedAtMs: number;
};

function RawTopicImage({
  frame,
  alt,
}: {
  frame?: RawImageFrame;
  alt: string;
}): ReactElement | undefined {
  const source = useMemo(() => extractRawImageSource(frame?.message), [frame?.message]);
  useEffect(() => {
    return () => {
      if (source?.startsWith("blob:") === true) {
        globalThis.URL.revokeObjectURL(source);
      }
    };
  }, [source]);
  if (source == undefined) {
    return undefined;
  }
  return <img alt={alt} src={source} />;
}

function GuidanceOverlay({
  view,
  cells,
  showHeatmap,
}: {
  view?: GuidanceLatestView;
  cells?: number[][];
  showHeatmap: boolean;
}): ReactElement | undefined {
  const width = view?.width ?? 1280;
  const height = view?.height ?? 1088;
  const outline = boardOutlinePoints(view?.corners, view?.columns, view?.rows);
  const maxN = maxCellCount(cells);
  const hasHeatmap = showHeatmap && cells != undefined && cells.length > 0;
  const hasCorners =
    view?.status === "detected" && view.corners != undefined && view.corners.length > 0;

  if (!hasHeatmap && !hasCorners) {
    return undefined;
  }

  const rows = cells?.length ?? 0;
  const cols = cells?.[0]?.length ?? 0;

  return (
    <svg
      className="calib-camera__overlay"
      viewBox={`0 0 ${width} ${height}`}
      preserveAspectRatio="xMidYMid meet"
      aria-hidden="true"
    >
      {showHeatmap &&
        cells != undefined &&
        rows > 0 &&
        cols > 0 &&
        cells.map((row, r) =>
          row.map((count, c) => (
            <rect
              key={`${r}-${c}`}
              x={(c * width) / cols}
              y={(r * height) / rows}
              width={width / cols}
              height={height / rows}
              fill={heatmapCellFill(count, maxN)}
              stroke="rgba(255,255,255,0.14)"
              strokeWidth={1.5}
            />
          )),
        )}
      {outline != undefined ? (
        <polygon
          points={outline.map(([x, y]) => `${x},${y}`).join(" ")}
          fill="rgba(34, 197, 94, 0.14)"
          stroke="#22c55e"
          strokeWidth={4}
        />
      ) : undefined}
      {view?.status === "detected" &&
        view.corners?.map(([x, y], index) => (
          <circle
            key={index}
            cx={x}
            cy={y}
            r={index === 0 ? 7 : 4}
            fill={index === 0 ? "#f59e0b" : "#38bdf8"}
          />
        ))}
    </svg>
  );
}

export function RawFourCameraGrid({
  client,
  rawImages,
  live,
  guidance,
  showHeatmap = true,
  highlightCameraIndex,
  selectedRole,
  onSelectRole,
}: {
  client: CalibrationClient;
  rawImages: Partial<Record<string, RawImageFrame>>;
  live?: JobLiveSnapshot;
  guidance?: GuidanceSnapshot;
  showHeatmap?: boolean;
  highlightCameraIndex?: number;
  selectedRole?: CameraRole;
  onSelectRole?: (role: CameraRole | undefined) => void;
}): ReactElement {
  const cameras =
    selectedRole != undefined
      ? CALIBRATION_CAMERA_ROLES.filter((c) => c.role === selectedRole)
      : CALIBRATION_CAMERA_ROLES;

  return (
    <div
      className={`calib-camera-grid${selectedRole != undefined ? " calib-camera-grid--single" : ""}`}
      aria-label="4VL 四目原始图像"
    >
      {cameras.map((cam) => {
        const guidanceView = live?.guidance?.latest[cam.role] ?? guidance?.latest[cam.role];
        const previewFrame = live?.preview.frames[cam.role];
        const camStats = guidance?.cameras[cam.role];
        const liveImageUrl =
          guidanceView?.url != undefined
            ? client.assetUrl(guidanceView.url)
            : previewFrame?.url != undefined
              ? client.assetUrl(previewFrame.url)
              : undefined;
        const fallbackFrame = rawImages[cam.rawTopic];
        const isHighlighted = highlightCameraIndex === cam.index;
        const detected = guidanceView?.status === "detected";

        return (
          <article
            key={cam.role}
            className={`calib-camera-tile${isHighlighted ? " calib-camera-tile--target" : ""}${detected ? " calib-camera-tile--detected" : ""}`}
          >
            <div className="calib-camera-tile__viewport">
              {liveImageUrl != undefined ? (
                <img alt={`${cam.label} 标定画面`} src={liveImageUrl} />
              ) : (
                <RawTopicImage frame={fallbackFrame} alt={`${cam.label} 原图`} />
              )}
              {liveImageUrl == undefined && fallbackFrame == undefined ? (
                <div className="calib-camera-tile__empty">等待 {cam.shortLabel} 原始图像</div>
              ) : undefined}
              <GuidanceOverlay
                view={guidanceView}
                cells={camStats?.cells}
                showHeatmap={showHeatmap}
              />
              {isHighlighted ? (
                <span className="calib-camera-tile__badge">当前标定目标</span>
              ) : undefined}
            </div>
            <footer className="calib-camera-tile__footer">
              <div className="calib-camera-tile__meta">
                <strong>{cam.label}</strong>
              </div>
              <div className="calib-camera-tile__actions">
                {camStats != undefined ? (
                  <span className="calib-camera-tile__count">已采纳 {camStats.adopted}/100</span>
                ) : undefined}
                {onSelectRole != undefined ? (
                  <button
                    type="button"
                    className="calib-mini-btn"
                    onClick={() => {
                      onSelectRole(selectedRole === cam.role ? undefined : cam.role);
                    }}
                  >
                    {selectedRole === cam.role ? "返回四宫格" : "放大"}
                  </button>
                ) : undefined}
              </div>
            </footer>
          </article>
        );
      })}
    </div>
  );
}

export function MetricsTable({
  metrics,
  title = "质量指标",
  defaultExpanded = false,
}: {
  metrics?: CalibrationMetric[];
  title?: string;
  defaultExpanded?: boolean;
}): ReactElement | undefined {
  const [expanded, setExpanded] = useState(defaultExpanded);

  if (metrics == undefined || metrics.length === 0) {
    return undefined;
  }

  let passedCount = 0;
  let failedCount = 0;
  for (const metric of metrics) {
    const passed = isMetricPassed(metric);
    if (passed === true) {
      passedCount += 1;
    } else if (passed === false) {
      failedCount += 1;
    }
  }
  const evaluatedCount = passedCount + failedCount;
  const summary =
    failedCount > 0
      ? `${failedCount} 项未通过 / 共 ${metrics.length} 项`
      : evaluatedCount > 0
        ? `${passedCount}/${evaluatedCount} 项通过`
        : `共 ${metrics.length} 项`;

  return (
    <div className="calib-metrics">
      <button
        type="button"
        className="calib-metrics__toggle"
        aria-expanded={expanded}
        onClick={() => {
          setExpanded((current) => !current);
        }}
      >
        <span className="calib-metrics__toggle-title">
          <span>{title}</span>
          <span className="calib-metrics__summary">{summary}</span>
        </span>
        <span className="calib-metrics__toggle-action">{expanded ? "收起 ▴" : "展开 ▾"}</span>
      </button>
      {expanded ? (
        <div className="calib-metrics__body">
          <table className="calib-metrics__table">
            <thead>
              <tr>
                <th>指标</th>
                <th>实测值</th>
                <th>门限</th>
                <th>结论</th>
              </tr>
            </thead>
            <tbody>
              {metrics.map((metric, idx) => {
                const passed = isMetricPassed(metric);
                return (
                  <tr key={`${metric.name}-${idx}`}>
                    <td>
                      <code>{metric.name}</code>
                    </td>
                    <td>{formatMetricValue(metric)}</td>
                    <td>
                      {metric.threshold != undefined
                        ? `${metric.comparison ?? ""} ${metric.threshold}${metric.unit != undefined && metric.unit !== "count" ? ` ${metric.unit}` : ""}`
                        : "信息项"}
                    </td>
                    <td>
                      {passed === true ? (
                        <span className="calib-pill calib-pill--pass">通过</span>
                      ) : passed === false ? (
                        <span className="calib-pill calib-pill--fail">未通过</span>
                      ) : (
                        <span className="calib-pill calib-pill--neutral">待评价</span>
                      )}
                    </td>
                  </tr>
                );
              })}
            </tbody>
          </table>
        </div>
      ) : undefined}
    </div>
  );
}

export function JobLogDrawer({
  client,
  jobId,
  label = "查看运行日志",
}: {
  client: CalibrationClient;
  jobId?: string;
  label?: string;
}): ReactElement | undefined {
  const [open, setOpen] = useState(false);
  const [logText, setLogText] = useState("");
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState<string | undefined>();

  useEffect(() => {
    if (!open || jobId == undefined) {
      return;
    }
    let cancelled = false;
    setLoading(true);
    setError(undefined);
    client
      .getJobLog(jobId)
      .then((text) => {
        if (!cancelled) {
          setLogText(text || "暂无日志输出");
        }
      })
      .catch((err: unknown) => {
        if (!cancelled) {
          setError(err instanceof Error ? err.message : "读取日志失败");
        }
      })
      .finally(() => {
        if (!cancelled) {
          setLoading(false);
        }
      });
    return () => {
      cancelled = true;
    };
  }, [client, jobId, open]);

  if (jobId == undefined) {
    return undefined;
  }

  return (
    <div className="calib-log-drawer">
      <button
        type="button"
        className="calib-mini-btn"
        onClick={() => {
          setOpen((current) => !current);
        }}
      >
        {open ? "收起日志" : label}
      </button>
      {open ? (
        <div className="calib-log-drawer__body">
          {loading ? (
            <p>读取中…</p>
          ) : error != undefined ? (
            <p className="calib-error">{error}</p>
          ) : (
            <pre>{logText}</pre>
          )}
        </div>
      ) : undefined}
    </div>
  );
}

const SOLVER_TITLES: Record<"fast" | "kalibr", string> = {
  fast: "FAST-Calib2 (B 站)",
  kalibr: "Kalibr (VINS)",
};

const SOLVER_SCOPE_HINTS: Record<"fast" | "kalibr", string> = {
  fast: "B 站停位提取与联合求解需要本机 FAST-Calib2 原生工具，A 站相机标定不受影响。",
  kalibr: "VINS Bag 导出与联合求解需要本机 Kalibr 原生构建，A 站相机标定与 VINS 采集不受影响。",
};

export function SolverRuntimeBanner({
  role,
  client,
  runtime,
  extraDetails,
  onRefresh,
}: {
  role: "fast" | "kalibr";
  client: CalibrationClient;
  runtime?: SolverRuntimeStatus;
  extraDetails?: ReactElement;
  onRefresh: () => void;
}): ReactElement | undefined {
  const [busy, setBusy] = useState(false);
  const [errorText, setErrorText] = useState<string | undefined>();

  const dependencyDetails =
    extraDetails != undefined ? (
      <details className="calib-copy">
        <summary>标定依赖详情</summary>
        {extraDetails}
      </details>
    ) : undefined;
  const solver = runtime?.solvers[role];
  if (runtime == undefined || solver == undefined) {
    return dependencyDetails;
  }
  const unsupported = !solver.ready && solver.supported === false;

  const handleRecheck = async (): Promise<void> => {
    setBusy(true);
    setErrorText(undefined);
    try {
      await client.checkRuntime();
      onRefresh();
    } catch (err: unknown) {
      setErrorText(err instanceof Error ? err.message : "重新检测失败");
    } finally {
      setBusy(false);
    }
  };

  return (
    <section
      className={`calib-runtime-banner ${solver.ready ? "calib-runtime-banner--ready" : "calib-runtime-banner--warn"}`}
      aria-label="求解引擎状态"
    >
      <div className="calib-runtime-banner__head">
        <div className="calib-runtime-banner__title">
          <strong>
            求解引擎：{SOLVER_TITLES[role]} · 本机原生 ({runtime.host_arch})
          </strong>
          <span className={`calib-pill ${solver.ready ? "calib-pill--pass" : "calib-pill--fail"}`}>
            {solver.ready ? "就绪" : unsupported ? "暂不支持" : "未就绪"}
          </span>
        </div>
        <button
          type="button"
          className="calib-mini-btn"
          disabled={busy}
          onClick={() => {
            void handleRecheck();
          }}
        >
          重新检测
        </button>
      </div>
      {solver.ready && solver.revision != undefined && solver.revision.length > 0 ? (
        <div className="calib-runtime-banner__meta">版本：{solver.revision}</div>
      ) : undefined}
      {!solver.ready && solver.error != undefined && solver.error.length > 0 ? (
        <p className="calib-runtime-banner__desc">{solver.error}</p>
      ) : undefined}
      {!solver.ready ? (
        <p className="calib-runtime-banner__hint">
          {unsupported
            ? `当前平台（${runtime.host_os} / ${runtime.host_arch}）暂无${SOLVER_TITLES[role]}原生构建，请在受支持的平台上完成此步骤。`
            : `${SOLVER_SCOPE_HINTS[role]}配置完成后点击「重新检测」。`}
        </p>
      ) : undefined}
      {solver.warning != undefined && solver.warning.length > 0 ? (
        <p className="calib-runtime-banner__warning">{solver.warning}</p>
      ) : undefined}
      {dependencyDetails}
      {errorText != undefined ? <div className="calib-error">{errorText}</div> : undefined}
    </section>
  );
}

const TOOL_LABELS: Record<string, string> = {
  capture_a: "相机采集 (SDK Bridge)",
  solve_a: "相机求解 A (TSCM)",
  capture_b: "雷视停位采集 (SDK Bridge)",
  extract_b: "停位提取 B (FAST)",
  solve_b: "联合求解 B (FAST)",
  installation: "SDK 板端写入工具",
  capture_vins: "VINS 采集 (libhscalib_vins)",
  export_vins: "VINS Bag 导出 (Kalibr)",
  solve_vins: "VINS 联合求解 (Kalibr)",
};

type AdvancedSettingsProps = {
  serviceUrl: string;
  onServiceUrlChange: (url: string) => void;
  status?: CalibrationServiceStatus;
  onSaveConfig: (patch: Partial<CalibrationServiceConfig>) => Promise<void>;
};

const tools = Object.entries(TOOL_LABELS);

export function CalibrationSettingsPanel({
  statusError,
  onRefresh,
  ...settings
}: AdvancedSettingsProps & {
  statusError?: string;
  onRefresh: () => Promise<void>;
}): ReactElement {
  const [expanded, setExpanded] = useState(false);
  const [checking, setChecking] = useState(false);
  const status = statusError == undefined ? settings.status : undefined;
  const missing = tools.filter(([key]) => status?.tools[key]?.available !== true);
  const issues: string[] = [];
  if (statusError != undefined) {
    issues.push(`${statusError}。请检查本地标定服务和「高级设置」中的服务地址。`);
  } else if (status != undefined) {
    if (!status.worker_ready) {
      issues.push("任务执行进程未运行，请重启本地标定服务后重新检测。");
    }
    if (missing.length > 0) {
      const labels = missing.map(([, label]) => label).join("、");
      const solvers = Object.values(status.runtime?.solvers ?? {});
      const solverIssue = solvers.some((solver) => !solver.ready);
      const platformIssue = solvers.some((solver) => !solver.ready && solver.supported === false);
      const hint = platformIssue
        ? "部分求解工具在当前平台暂无原生构建（见各求解页面的说明），其余项请在「高级设置」中查看缺失原因。"
        : solverIssue
          ? "B 站与 VINS 求解只使用本机原生求解工具，请在「高级设置」中查看缺失项，并在工具配置文件中配置对应的原生工具。"
          : "请在「高级设置」中查看缺失原因并检查工具配置文件路径。";
      issues.push(`${labels} 未就绪。${hint}`);
    }
  }
  const health = issues.length === 0 ? "标定环境正常" : "标定环境异常";
  const summary =
    status != undefined
      ? `${health} · ${tools.length - missing.length}/${tools.length} 项就绪`
      : statusError == undefined
        ? "正在检测标定环境…"
        : "标定环境检测失败";

  return (
    <section className="calib-settings-panel" aria-label="本地标定服务配置">
      <div className="calib-settings-panel__header">
        <strong aria-live="polite" className={issues.length > 0 ? "is-missing" : undefined}>
          {summary}
        </strong>
        <div className="calib-settings-panel__actions">
          <button
            type="button"
            className="calib-mini-btn"
            disabled={checking}
            onClick={() => {
              setChecking(true);
              void onRefresh().finally(() => {
                setChecking(false);
              });
            }}
          >
            {checking ? "检测中…" : "重新检测"}
          </button>
          <button
            type="button"
            className="calib-mini-btn"
            aria-expanded={expanded}
            onClick={() => {
              setExpanded((value) => !value);
            }}
          >
            {expanded ? "收起高级设置" : "高级设置"}
          </button>
        </div>
      </div>
      {issues.length > 0 && (
        <div className="calib-fail-recovery" role="alert">
          {issues.map((issue) => (
            <div key={issue}>{issue}</div>
          ))}
        </div>
      )}
      {expanded && (
        <CalibrationAdvancedSettings key={settings.serviceUrl} {...settings} status={status} />
      )}
    </section>
  );
}

function CalibrationAdvancedSettings({
  serviceUrl,
  onServiceUrlChange,
  status,
  onSaveConfig,
}: AdvancedSettingsProps): ReactElement {
  const [urlDraft, setUrlDraft] = useState(serviceUrl);
  const [draft, setDraft] = useState<Partial<CalibrationServiceConfig>>({});
  const [saving, setSaving] = useState(false);
  const [feedback, setFeedback] = useState<string | undefined>();
  const paths = {
    tools_file: draft.tools_file ?? status?.config.tools_file ?? "",
    profile_file: draft.profile_file ?? status?.config.profile_file ?? "",
    b_config_file: draft.b_config_file ?? status?.config.b_config_file ?? "",
  };

  return (
    <>
      <div className="calib-settings-panel__grid">
        <label>
          <span>标定服务地址</span>
          <div className="calib-inline-input">
            <input
              value={urlDraft}
              onChange={(event) => {
                setUrlDraft(event.target.value);
              }}
              placeholder="http://127.0.0.1:8858"
            />
            <button
              type="button"
              className="calib-mini-btn"
              onClick={() => {
                onServiceUrlChange(urlDraft);
              }}
            >
              应用地址
            </button>
          </div>
        </label>
        <label>
          <span>工具配置文件路径 (tools.json)</span>
          <input
            disabled={saving}
            value={paths.tools_file}
            onChange={(event) => {
              setDraft({ ...draft, tools_file: event.target.value });
            }}
            placeholder="/path/to/tools.json"
          />
        </label>
        <label>
          <span>标定配置 (profile.json)</span>
          <input
            disabled={saving}
            value={paths.profile_file}
            onChange={(event) => {
              setDraft({ ...draft, profile_file: event.target.value });
            }}
            placeholder="默认使用内置 4vl-calibration-profile.json"
          />
        </label>
        <label>
          <span>B 停位提取配置 (b-extraction.json)</span>
          <input
            disabled={saving}
            value={paths.b_config_file}
            onChange={(event) => {
              setDraft({ ...draft, b_config_file: event.target.value });
            }}
            placeholder="默认使用内置 4vl-b-extraction.json"
          />
        </label>
      </div>
      <div className="calib-settings-panel__actions">
        <button
          type="button"
          className="page-action"
          disabled={saving || status == undefined}
          onClick={() => {
            setSaving(true);
            setFeedback(undefined);
            void onSaveConfig(paths)
              .then(() => {
                setDraft({});
                setFeedback("配置已保存并重新加载");
              })
              .catch((err: unknown) => {
                setFeedback(err instanceof Error ? err.message : "保存配置失败");
              })
              .finally(() => {
                setSaving(false);
              });
          }}
        >
          {saving ? "保存中…" : "保存并重载工具配置"}
        </button>
        {feedback != undefined ? <span className="calib-hint-inline">{feedback}</span> : undefined}
      </div>

      {status != undefined ? (
        <div className="calib-tools-matrix">
          <div className="calib-tools-matrix__summary">
            <span>平台：{status.host_platform}</span>
            <span>Worker：{status.worker_ready ? "运行中" : "未运行"}</span>
            <span>求解方式：本机原生（B 站 FAST-Calib2 / VINS Kalibr）</span>
            <span>数据目录：{status.data_root}</span>
          </div>
          <ul>
            {tools.map(([key, label]) => {
              const info = status.tools[key];
              const ok = info?.available === true;
              return (
                <li key={key} className={ok ? "is-ready" : "is-missing"}>
                  <span>{label}</span>
                  <span>
                    {ok
                      ? `就绪${info.revision ? ` (${info.revision})` : ""}`
                      : (info?.error ?? "未配置")}
                  </span>
                </li>
              );
            })}
          </ul>
        </div>
      ) : undefined}
    </>
  );
}
