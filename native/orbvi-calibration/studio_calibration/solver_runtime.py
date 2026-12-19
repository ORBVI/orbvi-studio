# SPDX-License-Identifier: MPL-2.0
"""Native solver readiness for station B (FAST-Calib2) and VINS (Kalibr).

Both solvers run only as native host tools from the engine submodule:
- FAST-Calib2 (``extract_b`` / ``solve_b``): ``engine/scripts/fast_native.py`` plus the
  ``fast_calib`` / ``rig_calib`` / ``fast_visualize`` executables.
- Kalibr (``export_vins`` / ``solve_vins``): Studio's job runner ``scripts/kalibr_job.py`` run by the
  Python of the Kalibr build environment, with ``--kalibr-prefix`` naming the Kalibr install's
  ``site-packages``; it calls the engine's ``engine/scripts/kalibr_native.py --run`` for each Kalibr CLI.

There is no fallback: a missing, unconfigured, wrong-format or wrong-architecture tool, or one that
cannot start (for example a missing shared library), makes its solver not ready, with a Chinese
message that names what is missing and where to configure it. Each tool is started once with
``--help`` to prove its libraries load; results are cached per file and modification time.
"""

from __future__ import annotations

import json
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import threading
from pathlib import Path
from typing import Any

from . import BUNDLE_ROOT, ENGINE_ROOT
from .native_binary import FORMAT_LABELS, HOST_FORMATS, arch_runnable as _arch_runnable, binary_architectures, binary_format
from .native_binary import loader_failure as _loader_failure

SOLVER_GROUPS: dict[str, tuple[str, ...]] = {
    "fast": ("extract_b", "solve_b"),
    "kalibr": ("export_vins", "solve_vins"),
}
ROLE_BY_KIND = {kind: role for role, kinds in SOLVER_GROUPS.items() for kind in kinds}
MODE_BY_KIND = {"extract_b": "extract", "solve_b": "solve", "export_vins": "export", "solve_vins": "solve"}

FAST_NATIVE_SCRIPT = "fast_native.py"
FAST_NATIVE_TOOLS = ("fast_calib", "rig_calib", "fast_visualize")
FAST_NATIVE_MANIFEST = "fast-native.json"
FAST_NATIVE_TOOL_FLAGS = {"fast_calib": "--fast-calib", "rig_calib": "--rig-calib", "fast_visualize": "--visualize"}
FAST_HINT = (
    "请用 scripts/stage_fast_native.py 将 fast_calib / rig_calib / fast_visualize 部署到 stage/bin，"
    "或在工具配置文件中把 tools.extract_b / tools.solve_b 设为 engine/scripts/fast_native.py 命令"
    "（用 --fast-calib / --rig-calib / --visualize 指定工具路径）"
)

KALIBR_JOB_SCRIPT = "kalibr_job.py"
KALIBR_JOB_SCRIPT_PATH = BUNDLE_ROOT / "scripts" / KALIBR_JOB_SCRIPT
# The engine's Kalibr entry: the job runner calls it, and the readiness probe imports it.
KALIBR_NATIVE_SCRIPT_PATH = ENGINE_ROOT / "scripts" / "kalibr_native.py"
KALIBR_CLI_DIR = ENGINE_ROOT / "algorithms" / "kalibr" / "aslam_offline_calibration" / "kalibr" / "python"
KALIBR_CLIS = ("kalibr_calibrate_cameras", "kalibr_calibrate_imu_camera")
# Release installers carry FAST builds for these targets (win-arm64 runs the x64 build under
# emulation). Kalibr has no Windows build; on macOS and Linux it must be built and configured.
FAST_PLATFORMS = {("darwin", "arm64"), ("darwin", "amd64"), ("linux", "amd64"), ("linux", "arm64"),
                  ("windows", "amd64"), ("windows", "arm64")}
KALIBR_PLATFORMS = {"darwin", "linux"}
PROBE_TIMEOUT_S = 20
KALIBR_PROBE_TIMEOUT_S = 90
# Matplotlib / Qt without a display, as in the former runtime image.
HEADLESS_ENV = {"MPLBACKEND": "Agg", "QT_QPA_PLATFORM": "offscreen"}
KALIBR_HINT = (
    "安装包暂未内置 Kalibr：请按 engine/README.md「Building the native tools」「Kalibr solve」构建 Kalibr，"
    "并在工具配置文件中把 tools.export_vins / tools.solve_vins 设为 "
    "[<Kalibr 环境 python>, scripts/kalibr_job.py, --kalibr-prefix, <Kalibr 安装的 site-packages 目录>, "
    "--mode, export|solve]"
)


def normalize_arch(raw: str | None) -> str:
    value = (raw or "").strip().lower()
    if value in ("arm64", "aarch64"):
        return "arm64"
    if value in ("x86_64", "amd64", "x64"):
        return "amd64"
    return value or "unknown"


def normalize_os(raw: str | None = None) -> str:
    value = (raw or platform.system()).strip().lower()
    if value.startswith("darwin") or value == "macos":
        return "darwin"
    if value.startswith("win"):
        return "windows"
    if value.startswith("linux"):
        return "linux"
    return value or "unknown"


def _flag_value(command: list[str], flag: str) -> str | None:
    for index, token in enumerate(command):
        if token == flag and index + 1 < len(command):
            return str(command[index + 1])
    return None


def _script_token(command: list[str], name: str) -> str | None:
    return next((str(t) for t in command[1:] if Path(str(t)).name == name), None)


def _runnable_file(path: Path, host_os: str) -> bool:
    return path.is_file() and (host_os == "windows" or os.name == "nt" or os.access(path, os.X_OK))


def is_fast_native_command(command: list[str] | None) -> bool:
    return isinstance(command, list) and bool(command) and _script_token(command, FAST_NATIVE_SCRIPT) is not None


def is_kalibr_native_command(command: list[str] | None) -> bool:
    return isinstance(command, list) and bool(command) and _script_token(command, KALIBR_JOB_SCRIPT) is not None


def fast_native_tool(bin_dir: Path, name: str, host_os: str) -> Path | None:
    suffixes = (".exe", ".cmd", ".bat", "") if host_os == "windows" else ("",)
    for suffix in suffixes:
        candidate = bin_dir / (name + suffix)
        if _runnable_file(candidate, host_os):
            return candidate
    return None


def fast_native_tools(command: list[str] | None, host_os: str) -> dict[str, Path | None] | None:
    """Tools a ``fast_native.py`` command will run (None if missing); None for other commands.

    Mirrors fast_native.py: explicit ``--fast-calib`` / ``--rig-calib`` / ``--visualize`` win over
    ``--bin-dir`` lookup; ``--mode`` decides which tools are needed.
    """
    if not is_fast_native_command(command):
        return None
    mode = _flag_value(command, "--mode")
    needed = {"extract": ("fast_calib", "fast_visualize"), "solve": ("rig_calib", "fast_visualize")}.get(
        mode or "", FAST_NATIVE_TOOLS
    )
    bin_dir = _flag_value(command, "--bin-dir")
    tools: dict[str, Path | None] = {}
    for name in needed:
        explicit = _flag_value(command, FAST_NATIVE_TOOL_FLAGS[name])
        if explicit:
            path = Path(explicit).expanduser()
            tools[name] = path if _runnable_file(path, host_os) else None
        elif bin_dir:
            tools[name] = fast_native_tool(Path(bin_dir).expanduser(), name, host_os)
        else:
            tools[name] = None
    return tools


def fast_native_manifest(bin_dir: Path) -> dict[str, Any]:
    """Staging manifest written by scripts/stage_fast_native.py (stage/fast-native.json)."""
    path = bin_dir.parent / FAST_NATIVE_MANIFEST
    try:
        payload = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}
    return payload if isinstance(payload, dict) else {}


def _executable(command: list[str]) -> Path | None:
    found = shutil.which(str(command[0]))
    return Path(found) if found else None


def headless_environment(base: dict[str, str] | None = None) -> dict[str, str]:
    env = dict(os.environ if base is None else base)
    for key, value in HEADLESS_ENV.items():
        env.setdefault(key, value)
    return env


def _library_environment(tool: Path, host_os: str) -> dict[str, str]:
    """Mirror engine/scripts/fast_native.py: the tool's directory and ../lib come first."""
    env = headless_environment()
    dirs = [str(d) for d in (tool.parent, tool.parent.parent / "lib") if d.is_dir()]
    key = "PATH" if host_os == "windows" else "DYLD_FALLBACK_LIBRARY_PATH" if host_os == "darwin" else "LD_LIBRARY_PATH"
    env[key] = os.pathsep.join([*dirs, *([env[key]] if env.get(key) else [])])
    return env


_PROBE_CACHE: dict[tuple, str | None] = {}
_PROBE_LOCK = threading.Lock()


def _run_probe(key: tuple, command: list[str], env: dict[str, str], timeout: float) -> str | None:
    with _PROBE_LOCK:
        if key in _PROBE_CACHE:
            return _PROBE_CACHE[key]
    with tempfile.TemporaryDirectory(prefix="orbvi-probe-") as cwd:
        try:
            proc = subprocess.run(command, cwd=cwd, env=env, stdin=subprocess.DEVNULL, capture_output=True,
                                  timeout=timeout, check=False)
            output = (proc.stdout + proc.stderr).decode("utf-8", errors="replace")
            failure = _loader_failure(proc.returncode, output)
            if failure is None and proc.returncode != 0 and command[1:2] == ["-c"]:
                failure = (output.strip().splitlines() or [f"退出码 {proc.returncode}"])[-1][:300]
        except subprocess.TimeoutExpired:
            failure = f"{timeout:.0f} 秒内没有结束"
        except OSError as error:
            failure = str(error)
    with _PROBE_LOCK:
        _PROBE_CACHE[key] = failure
    return failure


def probe_tool(tool: Path, host_os: str) -> str | None:
    """Start ``tool --help`` once; return why it cannot start (missing libraries), else None."""
    try:
        stat = tool.stat()
    except OSError as error:
        return str(error)
    lib = tool.parent.parent / "lib"
    lib_stamp = lib.stat().st_mtime_ns if lib.is_dir() else 0
    key = ("tool", str(tool), stat.st_mtime_ns, stat.st_size, lib_stamp)
    return _run_probe(key, [str(tool), "--help"], _library_environment(tool, host_os), PROBE_TIMEOUT_S)


def probe_kalibr(python: Path, prefix: Path) -> str | None:
    """Import Kalibr the way engine/scripts/kalibr_native.py does; return why it fails, else None."""
    code = (
        "import sys; sys.path.insert(0, sys.argv[1]); import kalibr_native; "
        "kalibr_native._prepare_kalibr(sys.argv[2])"
    )
    try:
        stamp = (python.stat().st_mtime_ns, prefix.stat().st_mtime_ns)
    except OSError as error:
        return str(error)
    key = ("kalibr", str(python), str(prefix), *stamp)
    command = [str(python), "-c", code, str(KALIBR_NATIVE_SCRIPT_PATH.parent), str(prefix)]
    return _run_probe(key, command, headless_environment(), KALIBR_PROBE_TIMEOUT_S)


def _format_issue(path: Path, host_os: str) -> str | None:
    kind = binary_format(path)
    allowed = HOST_FORMATS.get(host_os)
    if allowed is None or kind in allowed:
        return None
    expected = FORMAT_LABELS[allowed[0]]
    return f"不是本机可运行的 {expected} 可执行文件（检测到 {FORMAT_LABELS[kind]}）"


def fast_command_state(
    command: list[str] | None, host_os: str, host_arch: str, kind: str = "extract_b / tools.solve_b"
) -> tuple[bool, str | None]:
    """(ready, issue) for a station B FAST command; ``issue`` is a Chinese, actionable message."""
    if not isinstance(command, list) or not command:
        return False, f"尚未配置 FAST 原生求解（tools.{kind}）：{FAST_HINT}"
    if not is_fast_native_command(command):
        return False, f"tools.{kind} 不是 FAST 原生适配器 engine/scripts/fast_native.py：{FAST_HINT}"
    if _executable(command) is None:
        return False, f"找不到运行 FAST 原生适配器的 Python 解释器：{command[0]}（tools.{kind} 的第一个参数）"
    script = Path(_script_token(command, FAST_NATIVE_SCRIPT) or "")
    if not script.is_file():
        return False, f"找不到 FAST 原生适配器：{script}"
    tools = fast_native_tools(command, host_os) or {}
    bin_dir = _flag_value(command, "--bin-dir")
    if bin_dir and not Path(bin_dir).expanduser().is_dir() and None in tools.values():
        return False, f"本机 FAST 原生工具目录不存在：{bin_dir}（{FAST_HINT}）"
    missing = []
    for name, tool in tools.items():
        if tool is None:
            missing.append(name)
            continue
        issue = _format_issue(tool, host_os)
        if issue:
            return False, f"本机 FAST 原生工具 {name} {issue}：{tool}，请部署本平台的构建（{FAST_HINT}）"
        arches = binary_architectures(tool)
        if not _arch_runnable(arches, host_os, host_arch):
            return False, (
                f"本机 FAST 原生工具 {name} 架构 ({'/'.join(sorted(arches))}) 与本机 ({host_arch}) 不兼容："
                f"{tool}，请部署 {host_arch} 架构的构建"
            )
    if missing:
        return False, "本机 FAST 原生工具缺失：" + "、".join(missing) + f"（{FAST_HINT}）"
    for name, tool in tools.items():
        failure = probe_tool(tool, host_os)
        if failure:
            return False, (
                f"本机 FAST 原生工具 {name} 无法启动：{failure}。请重新部署包含依赖库的构建"
                "（scripts/stage_fast_native.py 会把依赖库一并部署到 stage/lib）"
            )
    return True, None


def kalibr_command_state(
    command: list[str] | None, host_os: str, host_arch: str, kind: str = "export_vins / tools.solve_vins"
) -> tuple[bool, str | None]:
    """(ready, issue) for a VINS Kalibr command: scripts/kalibr_job.py, Kalibr Python and install prefix."""
    if not isinstance(command, list) or not command:
        return False, f"尚未配置 Kalibr 原生求解（tools.{kind}）。{KALIBR_HINT}"
    script = _script_token(command, KALIBR_JOB_SCRIPT)
    if script is None:
        return False, f"tools.{kind} 不是 Kalibr 作业入口 scripts/kalibr_job.py。{KALIBR_HINT}"
    if not KALIBR_JOB_SCRIPT_PATH.is_file() or Path(script).resolve() != KALIBR_JOB_SCRIPT_PATH.resolve():
        return False, f"tools.{kind} 应使用 Studio 自带的 {KALIBR_JOB_SCRIPT_PATH}，当前为 {script}"
    if not KALIBR_NATIVE_SCRIPT_PATH.is_file():
        return False, f"标定引擎缺少 {KALIBR_NATIVE_SCRIPT_PATH}：请运行 git submodule update --init"
    python = _executable(command)
    if python is None:
        return False, f"找不到 Kalibr 环境的 Python 解释器：{command[0]}（tools.{kind} 的第一个参数）"
    issue = _format_issue(python.resolve(), host_os)
    if issue:
        return False, f"Kalibr 环境的 Python 解释器{issue}：{python}"
    arches = binary_architectures(python.resolve())
    if not _arch_runnable(arches, host_os, host_arch):
        return False, (
            f"Kalibr 环境的 Python 解释器架构 ({'/'.join(sorted(arches))}) 与本机 ({host_arch}) 不兼容：{python}，"
            f"请使用 {host_arch} 架构的 Kalibr 环境"
        )
    prefix = _flag_value(command, "--kalibr-prefix")
    if not prefix:
        return False, f"tools.{kind} 缺少 --kalibr-prefix（Kalibr 安装的 site-packages 目录）"
    if not Path(prefix).expanduser().is_dir():
        return False, f"Kalibr 安装目录不存在：{prefix}（--kalibr-prefix 应指向 Kalibr 安装的 site-packages 目录）"
    expected = MODE_BY_KIND.get(kind)
    if expected and _flag_value(command, "--mode") != expected:
        return False, f"tools.{kind} 的 --mode 应为 {expected}"
    cli_dir = Path(os.environ.get("KALIBR_SCRIPTS") or KALIBR_CLI_DIR)
    if not all((cli_dir / name).is_file() for name in KALIBR_CLIS):
        return False, f"找不到 Kalibr 命令行脚本：{cli_dir}（可用环境变量 KALIBR_SCRIPTS 指定 Kalibr 的 python 脚本目录）"
    failure = probe_kalibr(python, Path(prefix).expanduser().resolve())
    if failure:
        return False, (
            f"Kalibr 环境无法加载：{failure}。请确认 --kalibr-prefix 与该 Python 属于同一次 Kalibr 构建，"
            "且依赖（NumPy < 2、OpenCV、PyYAML、matplotlib、python-igraph、rosbags）已安装"
        )
    return True, None


def platform_issue(role: str, host_os: str, host_arch: str) -> str | None:
    """Why this platform has no native build of the solver (None when one exists or can be configured)."""
    if role == "fast" and (host_os, host_arch) not in FAST_PLATFORMS:
        return f"当前平台（{host_os} / {host_arch}）暂无 FAST-Calib2 原生构建，B 站求解暂不支持"
    if role == "kalibr" and host_os not in KALIBR_PLATFORMS:
        return f"当前平台（{host_os}）暂不支持 VINS 求解：Kalibr 尚无该平台的原生构建，请在 macOS 或 Linux 上进行 VINS 求解"
    return None


def tool_state(kind: str, command: list[str] | None, host_os: str, host_arch: str) -> tuple[bool, str | None]:
    # A platform without a native build is the reason, whatever the configuration says.
    unsupported = platform_issue(ROLE_BY_KIND[kind], host_os, host_arch)
    if unsupported:
        return False, unsupported
    check = fast_command_state if ROLE_BY_KIND[kind] == "fast" else kalibr_command_state
    return check(command, host_os, host_arch, kind)


class SolverRuntimeManager:
    """Reports native FAST (station B) and Kalibr (VINS) readiness for the configured tools."""

    def __init__(self, data_root: Path, *, host_os: str | None = None, host_arch: str | None = None) -> None:
        self.data_root = data_root
        self.host_os = normalize_os(host_os)
        self.host_arch = normalize_arch(host_arch or platform.machine())

    def tool_state(self, tools_config: dict[str, Any], kind: str) -> tuple[bool, str | None]:
        entry = (tools_config.get("tools") or {}).get(kind)
        return tool_state(kind, entry.get("command") if isinstance(entry, dict) else None, self.host_os, self.host_arch)

    def check(self, tools_config: dict[str, Any]) -> dict[str, Any]:
        tool_entries = tools_config.get("tools") or {}
        solvers: dict[str, dict[str, Any]] = {}
        for role, kinds in SOLVER_GROUPS.items():
            if not any((tool_entries.get(kind) or {}).get("command") for kind in kinds):
                # Nothing configured: one message for the group instead of one per step.
                check = fast_command_state if role == "fast" else kalibr_command_state
                states = [check(None, self.host_os, self.host_arch)]
            else:
                states = [self.tool_state(tools_config, kind) for kind in kinds]
            ready = all(ok for ok, _ in states)
            unsupported = platform_issue(role, self.host_os, self.host_arch)
            if unsupported and not ready:
                states = [(False, unsupported)]
            warning = None
            if role == "fast" and ready:
                staged = [
                    tool.parent
                    for kind in kinds
                    for tool in (fast_native_tools((tool_entries.get(kind) or {}).get("command"), self.host_os) or {}).values()
                    if tool is not None
                ]
                if any(fast_native_manifest(directory).get("stub") for directory in staged):
                    warning = "当前 FAST 原生工具为桩程序（stub），结果不是真实标定，仅用于流程验证"
            revisions = [str((tool_entries.get(kind) or {}).get("revision") or "") for kind in kinds]
            solvers[role] = {
                "role": role,
                "ready": ready,
                # False: no native build exists for this platform (the UI says so instead of a config hint).
                "supported": unsupported is None or ready,
                "revision": " / ".join(dict.fromkeys(r for r in revisions if r)) if ready else "",
                "warning": warning,
                "error": "；".join(dict.fromkeys(issue for _, issue in states if issue)) or None,
            }
        return {"host_os": self.host_os, "host_arch": self.host_arch, "solvers": solvers}
