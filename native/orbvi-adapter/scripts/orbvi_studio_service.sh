#!/usr/bin/env bash
set -Eeuo pipefail

LABEL="com.orbvi.studio"
SERVICE_NAME="ORBVI STUDIO"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

SOURCE_BINARY="${ORBVI_STUDIO_BINARY:-}"
SOURCE_LIBRARY_DIR="${ORBVI_STUDIO_LIBRARY_DIR:-}"
FOXGLOVE_HOST="${ORBVI_STUDIO_FOXGLOVE_HOST:-127.0.0.1}"
FOXGLOVE_PORT="${ORBVI_STUDIO_FOXGLOVE_PORT:-8765}"
SERVICE_ARGS=()

usage() {
  cat <<'USAGE'
ORBVI STUDIO 后台服务管理

用法:
  orbvi_studio_service.sh install [选项] [-- <核心参数>...]
  orbvi_studio_service.sh uninstall
  orbvi_studio_service.sh start
  orbvi_studio_service.sh stop
  orbvi_studio_service.sh restart
  orbvi_studio_service.sh status
  orbvi_studio_service.sh logs

install 选项:
  --binary <路径>        指定 ORBVI STUDIO 本机核心可执行文件
  --library-dir <路径>   指定 ORBVI SDK 动态库目录
  --foxglove-host <地址> 本机 WebSocket 监听地址，默认 127.0.0.1
  --foxglove-port <端口> 本机 WebSocket 监听端口，默认 8765
  -- <参数...>           透传给 ORBVI STUDIO 本机核心的额外参数

环境变量:
  ORBVI_STUDIO_BINARY
  ORBVI_STUDIO_LIBRARY_DIR
  ORBVI_STUDIO_HOME
  ORBVI_STUDIO_FOXGLOVE_HOST
  ORBVI_STUDIO_FOXGLOVE_PORT

支持平台:
  macOS 使用用户级 LaunchAgent；Linux 使用 systemd --user。
  Windows 请使用 scripts/OrbviStudioService.ps1。
USAGE
}

info() {
  printf '%s\n' "$*"
}

warn() {
  printf '警告: %s\n' "$*" >&2
}

fail() {
  printf '错误: %s\n' "$*" >&2
  exit 1
}

xml_escape() {
  local value="$1"
  value="${value//&/&amp;}"
  value="${value//</&lt;}"
  value="${value//>/&gt;}"
  value="${value//\"/&quot;}"
  value="${value//\'/&apos;}"
  printf '%s' "${value}"
}

systemd_quote() {
  local value="$1"
  value="${value//\\/\\\\}"
  value="${value//\"/\\\"}"
  value="${value//%/%%}"
  printf '"%s"' "${value}"
}

command_exists() {
  command -v "$1" >/dev/null 2>&1
}

parse_arguments() {
  while (($# > 0)); do
    case "$1" in
      --binary)
        (($# >= 2)) || fail "--binary 缺少路径"
        SOURCE_BINARY="$2"
        shift 2
        ;;
      --library-dir)
        (($# >= 2)) || fail "--library-dir 缺少路径"
        SOURCE_LIBRARY_DIR="$2"
        shift 2
        ;;
      --foxglove-host)
        (($# >= 2)) || fail "--foxglove-host 缺少地址"
        FOXGLOVE_HOST="$2"
        shift 2
        ;;
      --foxglove-port)
        (($# >= 2)) || fail "--foxglove-port 缺少端口"
        FOXGLOVE_PORT="$2"
        shift 2
        ;;
      --)
        shift
        SERVICE_ARGS=("$@")
        break
        ;;
      -h|--help)
        usage
        exit 0
        ;;
      *)
        fail "未知选项: $1"
        ;;
    esac
  done

  [[ "${FOXGLOVE_PORT}" =~ ^[0-9]+$ ]] || fail "无效端口: ${FOXGLOVE_PORT}"
  ((FOXGLOVE_PORT >= 1 && FOXGLOVE_PORT <= 65535)) || fail "无效端口: ${FOXGLOVE_PORT}"
}

detect_platform() {
  case "$(uname -s)" in
    Darwin)
      PLATFORM="macos"
      command_exists launchctl || fail "未找到 launchctl"
      command_exists plutil || fail "未找到 plutil"
      INSTALL_ROOT="${ORBVI_STUDIO_HOME:-${HOME}/Library/Application Support/ORBVI STUDIO}"
      CONFIG_PATH="${HOME}/Library/LaunchAgents/${LABEL}.plist"
      LOG_DIR="${HOME}/Library/Logs/ORBVI STUDIO"
      DOMAIN="gui/$(id -u)"
      ;;
    Linux)
      PLATFORM="linux"
      command_exists systemctl || fail "未找到 systemctl"
      INSTALL_ROOT="${ORBVI_STUDIO_HOME:-${XDG_DATA_HOME:-${HOME}/.local/share}/orbvi-studio}"
      CONFIG_ROOT="${XDG_CONFIG_HOME:-${HOME}/.config}/systemd/user"
      CONFIG_PATH="${CONFIG_ROOT}/orbvi-studio.service"
      LOG_DIR="${XDG_STATE_HOME:-${HOME}/.local/state}/orbvi-studio"
      DOMAIN=""
      ;;
    *)
      fail "当前平台不受 shell 服务脚本支持；Windows 请使用 scripts/OrbviStudioService.ps1"
      ;;
  esac

  INSTALLED_BINARY="${INSTALL_ROOT}/bin/orbvi_studio"
  INSTALLED_LIBRARY_DIR="${INSTALL_ROOT}/lib"
  INSTALLED_LOG="${LOG_DIR}/service.log"
  INSTALLED_ERROR_LOG="${LOG_DIR}/service-error.log"
}

detect_source_binary() {
  if [[ -n "${SOURCE_BINARY}" ]]; then
    [[ -x "${SOURCE_BINARY}" ]] || fail "ORBVI STUDIO 本机核心不可执行: ${SOURCE_BINARY}"
    SOURCE_BINARY="$(cd "$(dirname "${SOURCE_BINARY}")" && pwd)/$(basename "${SOURCE_BINARY}")"
    return
  fi

  local candidate
  for candidate in \
    "${REPO_ROOT}/build-live/orbvi_studio" \
    "${REPO_ROOT}/build/orbvi_studio" \
    "${SCRIPT_DIR}/orbvi_studio"; do
    if [[ -x "${candidate}" ]]; then
      SOURCE_BINARY="${candidate}"
      return
    fi
  done

  if command_exists orbvi_studio; then
    SOURCE_BINARY="$(command -v orbvi_studio)"
    return
  fi

  fail "未找到 ORBVI STUDIO 本机核心；请先构建，或通过 --binary 指定"
}

library_in_dir() {
  local directory="$1"
  [[ -d "${directory}" ]] || return 1
  if [[ "${PLATFORM}" == "macos" ]]; then
    compgen -G "${directory}/liborbvi_sdk*.dylib" >/dev/null
  else
    compgen -G "${directory}/liborbvi_sdk*.so*" >/dev/null
  fi
}

detect_source_library_dir() {
  if [[ -n "${SOURCE_LIBRARY_DIR}" ]]; then
    library_in_dir "${SOURCE_LIBRARY_DIR}" || fail "目录中未找到 ORBVI SDK 动态库: ${SOURCE_LIBRARY_DIR}"
    SOURCE_LIBRARY_DIR="$(cd "${SOURCE_LIBRARY_DIR}" && pwd)"
    return
  fi

  local candidate
  local binary_dir
  binary_dir="$(dirname "${SOURCE_BINARY}")"
  if library_in_dir "${binary_dir}"; then
    SOURCE_LIBRARY_DIR="${binary_dir}"
    return
  fi

  if [[ "${PLATFORM}" == "macos" ]] && command_exists otool; then
    while IFS= read -r candidate; do
      if library_in_dir "${candidate}"; then
        SOURCE_LIBRARY_DIR="${candidate}"
        return
      fi
    done < <(otool -l "${SOURCE_BINARY}" 2>/dev/null | awk '/LC_RPATH/{getline; getline; print $2}')
  fi

  if [[ "${PLATFORM}" == "linux" ]] && command_exists ldd; then
    while IFS= read -r candidate; do
      if [[ -n "${candidate}" && -e "${candidate}" ]]; then
        candidate="$(cd "$(dirname "${candidate}")" && pwd)"
        if library_in_dir "${candidate}"; then
          SOURCE_LIBRARY_DIR="${candidate}"
          return
        fi
      fi
    done < <(ldd "${SOURCE_BINARY}" 2>/dev/null | awk '/liborbvi_sdk/{print $3}')
  fi

  fail "未找到 ORBVI SDK 动态库；请通过 --library-dir 指定"
}

copy_runtime() {
  local temporary_root="${INSTALL_ROOT}.new"
  local library_file
  local copied=0

  rm -rf "${temporary_root}"
  mkdir -p "${temporary_root}/bin" "${temporary_root}/lib"
  cp "${SOURCE_BINARY}" "${temporary_root}/bin/orbvi_studio"
  chmod +x "${temporary_root}/bin/orbvi_studio"

  if [[ "${PLATFORM}" == "macos" ]]; then
    for library_file in "${SOURCE_LIBRARY_DIR}"/liborbvi_sdk*.dylib; do
      [[ -e "${library_file}" || -L "${library_file}" ]] || continue
      cp -P -p "${library_file}" "${temporary_root}/lib/"
      copied=1
    done
  else
    for library_file in "${SOURCE_LIBRARY_DIR}"/liborbvi_sdk*.so*; do
      [[ -e "${library_file}" || -L "${library_file}" ]] || continue
      cp -a "${library_file}" "${temporary_root}/lib/"
      copied=1
    done
  fi
  ((copied == 1)) || fail "未复制任何 ORBVI SDK 动态库"

  if [[ "${PLATFORM}" == "macos" ]]; then
    patch_macos_rpath "${temporary_root}/bin/orbvi_studio"
  fi

  rm -rf "${INSTALL_ROOT}"
  mkdir -p "$(dirname "${INSTALL_ROOT}")"
  mv "${temporary_root}" "${INSTALL_ROOT}"
}

patch_macos_rpath() {
  local binary="$1"
  local rpath
  local has_local_rpath=0

  while IFS= read -r rpath; do
    [[ -n "${rpath}" ]] || continue
    if [[ "${rpath}" == "@loader_path/../lib" ]]; then
      has_local_rpath=1
      continue
    fi
    if [[ "${rpath}" == *orbvi* || "${rpath}" == *tmp* ]]; then
      install_name_tool -delete_rpath "${rpath}" "${binary}" >/dev/null 2>&1 || true
    fi
  done < <(otool -l "${binary}" 2>/dev/null | awk '/LC_RPATH/{getline; getline; print $2}')

  if ((has_local_rpath == 0)); then
    install_name_tool -add_rpath "@loader_path/../lib" "${binary}"
  fi
  codesign --force --sign - "${binary}" >/dev/null 2>&1 || true
}

listener_pids() {
  lsof -tiTCP:"${FOXGLOVE_PORT}" -sTCP:LISTEN 2>/dev/null || true
}

stop_manual_orbvi_process() {
  local pid
  local command_line
  local pids
  pids="$(listener_pids)"

  for pid in ${pids}; do
    command_line="$(ps -p "${pid}" -o command= 2>/dev/null || true)"
    if [[ "${command_line}" != *orbvi_studio* && "${command_line}" != *orbvi-studio* ]]; then
      fail "端口 ${FOXGLOVE_PORT} 已被其他进程占用: ${command_line:-PID ${pid}}"
    fi
    info "停止旧的 ORBVI STUDIO 进程（PID ${pid}）..."
    kill -TERM "${pid}" >/dev/null 2>&1 || true
    local attempt=0
    while kill -0 "${pid}" >/dev/null 2>&1 && ((attempt < 50)); do
      sleep 0.1
      attempt=$((attempt + 1))
    done
    if kill -0 "${pid}" >/dev/null 2>&1; then
      kill -KILL "${pid}" >/dev/null 2>&1 || true
    fi
  done
}

write_macos_plist() {
  local temporary_plist="${CONFIG_PATH}.new"
  local argument
  mkdir -p "$(dirname "${CONFIG_PATH}")" "${LOG_DIR}"

  cat >"${temporary_plist}" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Label</key>
  <string>$(xml_escape "${LABEL}")</string>
  <key>ProgramArguments</key>
  <array>
    <string>$(xml_escape "${INSTALLED_BINARY}")</string>
    <string>--foxglove-host</string>
    <string>$(xml_escape "${FOXGLOVE_HOST}")</string>
    <string>--foxglove-port</string>
    <string>$(xml_escape "${FOXGLOVE_PORT}")</string>
PLIST

  for argument in ${SERVICE_ARGS[@]+"${SERVICE_ARGS[@]}"}; do
    printf '    <string>%s</string>\n' "$(xml_escape "${argument}")" >>"${temporary_plist}"
  done

  cat >>"${temporary_plist}" <<PLIST
  </array>
  <key>RunAtLoad</key>
  <true/>
  <key>KeepAlive</key>
  <dict>
    <key>SuccessfulExit</key>
    <false/>
  </dict>
  <key>ThrottleInterval</key>
  <integer>5</integer>
  <key>ProcessType</key>
  <string>Background</string>
  <key>WorkingDirectory</key>
  <string>$(xml_escape "${INSTALL_ROOT}")</string>
  <key>StandardOutPath</key>
  <string>$(xml_escape "${INSTALLED_LOG}")</string>
  <key>StandardErrorPath</key>
  <string>$(xml_escape "${INSTALLED_ERROR_LOG}")</string>
</dict>
</plist>
PLIST

  plutil -lint "${temporary_plist}" >/dev/null || fail "LaunchAgent 配置无效"
  mv "${temporary_plist}" "${CONFIG_PATH}"
}

write_linux_unit() {
  local argument
  local exec_start
  mkdir -p "$(dirname "${CONFIG_PATH}")" "${LOG_DIR}"
  exec_start="$(systemd_quote "${INSTALLED_BINARY}") --foxglove-host $(systemd_quote "${FOXGLOVE_HOST}") --foxglove-port $(systemd_quote "${FOXGLOVE_PORT}")"
  for argument in ${SERVICE_ARGS[@]+"${SERVICE_ARGS[@]}"}; do
    exec_start+=" $(systemd_quote "${argument}")"
  done

  cat >"${CONFIG_PATH}.new" <<UNIT
[Unit]
Description=ORBVI STUDIO local core
After=network-online.target

[Service]
Type=simple
WorkingDirectory=${INSTALL_ROOT}
ExecStart=${exec_start}
Environment=LD_LIBRARY_PATH=${INSTALLED_LIBRARY_DIR}
Restart=on-failure
RestartSec=5
KillSignal=SIGTERM
TimeoutStopSec=10
StandardOutput=append:${INSTALLED_LOG}
StandardError=append:${INSTALLED_ERROR_LOG}

[Install]
WantedBy=default.target
UNIT

  mv "${CONFIG_PATH}.new" "${CONFIG_PATH}"
}

install_service() {
  detect_source_binary
  detect_source_library_dir
  info "安装 ORBVI STUDIO 后台服务..."
  info "本机核心: ${SOURCE_BINARY}"
  info "ORBVI SDK: ${SOURCE_LIBRARY_DIR}"
  copy_runtime

  if [[ "${PLATFORM}" == "macos" ]]; then
    write_macos_plist
    launchctl bootout "${DOMAIN}/${LABEL}" >/dev/null 2>&1 || true
    stop_manual_orbvi_process
    launchctl bootstrap "${DOMAIN}" "${CONFIG_PATH}"
    launchctl enable "${DOMAIN}/${LABEL}" >/dev/null 2>&1 || true
    launchctl kickstart -k "${DOMAIN}/${LABEL}" >/dev/null
    info "ORBVI STUDIO 已设置为登录后自动启动，并已立即启动。"
    info "服务配置: ${CONFIG_PATH}"
    info "服务日志: ${INSTALLED_LOG}"
  else
    systemctl --user disable --now orbvi-studio.service >/dev/null 2>&1 || true
    stop_manual_orbvi_process
    write_linux_unit
    systemctl --user daemon-reload
    systemctl --user enable --now orbvi-studio.service
    info "ORBVI STUDIO 已设置为登录后自动启动，并已立即启动。"
    info "服务配置: ${CONFIG_PATH}"
    info "如需要在未登录时也运行，请执行: loginctl enable-linger ${USER}"
  fi
}

uninstall_service() {
  if [[ "${PLATFORM}" == "macos" ]]; then
    launchctl bootout "${DOMAIN}/${LABEL}" >/dev/null 2>&1 || true
    rm -f "${CONFIG_PATH}"
  else
    systemctl --user disable --now orbvi-studio.service >/dev/null 2>&1 || true
    rm -f "${CONFIG_PATH}"
    systemctl --user daemon-reload >/dev/null 2>&1 || true
  fi
  rm -rf "${INSTALL_ROOT}"
  info "ORBVI STUDIO 后台服务已卸载。日志保留在 ${LOG_DIR}。"
}

start_service() {
  if [[ "${PLATFORM}" == "macos" ]]; then
    launchctl bootstrap "${DOMAIN}" "${CONFIG_PATH}" >/dev/null 2>&1 || true
    launchctl enable "${DOMAIN}/${LABEL}" >/dev/null 2>&1 || true
    launchctl kickstart -k "${DOMAIN}/${LABEL}" >/dev/null
  else
    systemctl --user start orbvi-studio.service
  fi
  info "ORBVI STUDIO 后台服务已启动。"
}

stop_service() {
  if [[ "${PLATFORM}" == "macos" ]]; then
    launchctl bootout "${DOMAIN}/${LABEL}" >/dev/null 2>&1 || true
  else
    systemctl --user stop orbvi-studio.service
  fi
  info "ORBVI STUDIO 后台服务已停止；下次登录仍会自动启动。"
}

restart_service() {
  if [[ "${PLATFORM}" == "macos" ]]; then
    launchctl kickstart -k "${DOMAIN}/${LABEL}" >/dev/null
  else
    systemctl --user restart orbvi-studio.service
  fi
  info "ORBVI STUDIO 后台服务已重启。"
}

status_service() {
  if [[ "${PLATFORM}" == "macos" ]]; then
    if launchctl print "${DOMAIN}/${LABEL}" >/dev/null 2>&1; then
      launchctl print "${DOMAIN}/${LABEL}" | awk '
        /state =/ {print "服务状态: " $3}
        /pid =/ {print "进程 PID: " $3}
      '
    else
      info "服务状态: 未加载"
    fi
  else
    systemctl --user status orbvi-studio.service --no-pager || true
  fi

  local pids
  pids="$(listener_pids)"
  if [[ -n "${pids}" ]]; then
    info "WebSocket 监听: 127.0.0.1:${FOXGLOVE_PORT}（PID ${pids}）"
  else
    info "WebSocket 监听: 未监听 ${FOXGLOVE_PORT}"
  fi
}

show_logs() {
  mkdir -p "${LOG_DIR}"
  if [[ "${PLATFORM}" == "macos" ]]; then
    touch "${INSTALLED_LOG}" "${INSTALLED_ERROR_LOG}"
    tail -n 100 "${INSTALLED_LOG}" "${INSTALLED_ERROR_LOG}"
  else
    journalctl --user -u orbvi-studio.service -n 100 --no-pager
  fi
}

ACTION="${1:-}"
if [[ -z "${ACTION}" ]]; then
  usage
  exit 2
fi
shift || true
if [[ "${ACTION}" == "-h" || "${ACTION}" == "--help" || "${ACTION}" == "help" ]]; then
  usage
  exit 0
fi
parse_arguments "$@"
detect_platform

case "${ACTION}" in
  install)
    install_service
    ;;
  uninstall)
    uninstall_service
    ;;
  start)
    start_service
    ;;
  stop)
    stop_service
    ;;
  restart)
    restart_service
    ;;
  status)
    status_service
    ;;
  logs)
    show_logs
    ;;
  *)
    usage
    fail "未知命令: ${ACTION}"
    ;;
esac
