[CmdletBinding()]
param(
  [Parameter(Position = 0)]
  [ValidateSet("install", "uninstall", "start", "stop", "restart", "status", "logs")]
  [string]$Action = "status",

  [string]$BinaryPath = $env:ORBVI_STUDIO_BINARY,
  [string]$LibraryDirectory = $env:ORBVI_STUDIO_LIBRARY_DIR,
  [string]$FoxgloveHost = $(if ($env:ORBVI_STUDIO_FOXGLOVE_HOST) { $env:ORBVI_STUDIO_FOXGLOVE_HOST } else { "127.0.0.1" }),
  [int]$FoxglovePort = $(if ($env:ORBVI_STUDIO_FOXGLOVE_PORT) { [int]$env:ORBVI_STUDIO_FOXGLOVE_PORT } else { 8765 }),
  [string[]]$ServiceArguments = @()
)

$ErrorActionPreference = "Stop"
$TaskName = "ORBVI STUDIO"
$InstallRoot = if ($env:ORBVI_STUDIO_HOME) {
  $env:ORBVI_STUDIO_HOME
} else {
  Join-Path $env:LOCALAPPDATA "ORBVI STUDIO"
}
$InstalledBinary = Join-Path $InstallRoot "bin\orbvi_studio.exe"
$LogDirectory = Join-Path $InstallRoot "logs"
$LauncherPath = Join-Path $InstallRoot "bin\orbvi_studio-launch.cmd"
$LogPath = Join-Path $LogDirectory "service.log"

function Write-Info([string]$Message) {
  Write-Host $Message
}

function Fail([string]$Message) {
  Write-Error "错误: $Message"
  exit 1
}

function Get-RepositoryRoot {
  return (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
}

function Find-CoreBinary {
  if ($BinaryPath) {
    if (-not (Test-Path $BinaryPath -PathType Leaf)) {
      Fail "ORBVI STUDIO 本机核心不存在: $BinaryPath"
    }
    return (Resolve-Path $BinaryPath).Path
  }

  $repoRoot = Get-RepositoryRoot
  $candidates = @(
    (Join-Path $repoRoot "build-live\orbvi_studio.exe"),
    (Join-Path $repoRoot "build-live\Release\orbvi_studio.exe"),
    (Join-Path $PSScriptRoot "orbvi_studio.exe")
  )
  foreach ($candidate in $candidates) {
    if (Test-Path $candidate -PathType Leaf) {
      return (Resolve-Path $candidate).Path
    }
  }

  $command = Get-Command "orbvi_studio.exe" -ErrorAction SilentlyContinue
  if ($command) {
    return $command.Source
  }
  Fail "未找到 ORBVI STUDIO 本机核心；请先构建，或通过 -BinaryPath 指定"
}

function Find-LibraryDirectory([string]$ResolvedBinary) {
  if ($LibraryDirectory) {
    if (-not (Test-Path $LibraryDirectory -PathType Container)) {
      Fail "ORBVI SDK 动态库目录不存在: $LibraryDirectory"
    }
    return (Resolve-Path $LibraryDirectory).Path
  }

  $binaryDirectory = Split-Path $ResolvedBinary -Parent
  if (Get-ChildItem -Path $binaryDirectory -Filter "orbvi_sdk*.dll" -File -ErrorAction SilentlyContinue) {
    return $binaryDirectory
  }
  Fail "未找到 ORBVI SDK 动态库；请通过 -LibraryDirectory 指定"
}

function Copy-Runtime([string]$ResolvedBinary, [string]$ResolvedLibraryDirectory) {
  $temporaryRoot = "$InstallRoot.new"
  Remove-Item $temporaryRoot -Recurse -Force -ErrorAction SilentlyContinue
  New-Item (Join-Path $temporaryRoot "bin") -ItemType Directory -Force | Out-Null

  Copy-Item $ResolvedBinary (Join-Path $temporaryRoot "bin\orbvi_studio.exe") -Force
  $libraries = Get-ChildItem -Path $ResolvedLibraryDirectory -Filter "orbvi_sdk*.dll" -File
  if (-not $libraries) {
    Fail "未复制任何 ORBVI SDK 动态库"
  }
  $libraries | Copy-Item -Destination (Join-Path $temporaryRoot "bin") -Force

  Remove-Item $InstallRoot -Recurse -Force -ErrorAction SilentlyContinue
  New-Item (Split-Path $InstallRoot -Parent) -ItemType Directory -Force | Out-Null
  Move-Item $temporaryRoot $InstallRoot
}

function Quote-CmdArgument([string]$Value) {
  return '"' + ($Value -replace '"', '\"') + '"'
}

function Write-Launcher([string]$ResolvedBinary) {
  New-Item $LogDirectory -ItemType Directory -Force | Out-Null
  $arguments = @(
    $ResolvedBinary
    "--foxglove-host", $FoxgloveHost
    "--foxglove-port", "$FoxglovePort"
  ) + $ServiceArguments
  $commandArguments = ($arguments | ForEach-Object { Quote-CmdArgument $_ }) -join " "

  $launcher = @(
    "@echo off",
    "setlocal",
    "$commandArguments >> `"$LogPath`" 2>&1",
    "exit /b %ERRORLEVEL%"
  )
  Set-Content -Path $LauncherPath -Value $launcher -Encoding Ascii
}

function Register-StudioTask {
  $action = New-ScheduledTaskAction `
    -Execute $env:ComSpec `
    -Argument "/d /c `"$LauncherPath`"" `
    -WorkingDirectory $InstallRoot
  $trigger = New-ScheduledTaskTrigger -AtLogOn
  $settings = New-ScheduledTaskSettingsSet `
    -AllowStartIfOnBatteries `
    -DontStopIfGoingOnBatteries `
    -MultipleInstances IgnoreNew `
    -RestartCount 999 `
    -RestartInterval (New-TimeSpan -Minutes 1) `
    -ExecutionTimeLimit ([TimeSpan]::Zero)
  Register-ScheduledTask `
    -TaskName $TaskName `
    -Action $action `
    -Trigger $trigger `
    -Settings $settings `
    -Description "ORBVI STUDIO 本机后台服务" `
    -Force | Out-Null
}

function Install-Service {
  if ($FoxglovePort -lt 1 -or $FoxglovePort -gt 65535) {
    Fail "无效端口: $FoxglovePort"
  }
  $resolvedBinary = Find-CoreBinary
  $resolvedLibraryDirectory = Find-LibraryDirectory $resolvedBinary
  Write-Info "安装 ORBVI STUDIO 后台服务..."
  Write-Info "本机核心: $resolvedBinary"
  Write-Info "ORBVI SDK: $resolvedLibraryDirectory"

  Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false -ErrorAction SilentlyContinue
  Copy-Runtime $resolvedBinary $resolvedLibraryDirectory
  Write-Launcher $InstalledBinary
  Register-StudioTask
  Start-ScheduledTask -TaskName $TaskName
  Write-Info "ORBVI STUDIO 已设置为登录后自动启动，并已立即启动。"
  Write-Info "服务日志: $LogPath"
}

function Uninstall-Service {
  Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false -ErrorAction SilentlyContinue
  Remove-Item $InstallRoot -Recurse -Force -ErrorAction SilentlyContinue
  Write-Info "ORBVI STUDIO 后台服务已卸载。"
}

function Start-Service {
  Start-ScheduledTask -TaskName $TaskName
  Write-Info "ORBVI STUDIO 后台服务已启动。"
}

function Stop-Service {
  Stop-ScheduledTask -TaskName $TaskName
  Write-Info "ORBVI STUDIO 后台服务已停止；下次登录仍会自动启动。"
}

function Restart-Service {
  Stop-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue
  Start-ScheduledTask -TaskName $TaskName
  Write-Info "ORBVI STUDIO 后台服务已重启。"
}

function Show-Status {
  $task = Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue
  if (-not $task) {
    Write-Info "服务状态: 未安装"
  } else {
    $info = Get-ScheduledTaskInfo -TaskName $TaskName
    Write-Info "服务状态: $($task.State)"
    Write-Info "上次运行: $($info.LastRunTime)"
    Write-Info "上次结果: $($info.LastTaskResult)"
  }

  $listener = Get-NetTCPConnection -LocalPort $FoxglovePort -State Listen -ErrorAction SilentlyContinue |
    Select-Object -First 1
  if ($listener) {
    Write-Info "WebSocket 监听: 127.0.0.1:$FoxglovePort（PID $($listener.OwningProcess)）"
  } else {
    Write-Info "WebSocket 监听: 未监听 $FoxglovePort"
  }
}

function Show-Logs {
  if (-not (Test-Path $LogPath)) {
    Write-Info "暂无服务日志: $LogPath"
    return
  }
  Get-Content $LogPath -Tail 100
}

switch ($Action) {
  "install" { Install-Service }
  "uninstall" { Uninstall-Service }
  "start" { Start-Service }
  "stop" { Stop-Service }
  "restart" { Restart-Service }
  "status" { Show-Status }
  "logs" { Show-Logs }
}
