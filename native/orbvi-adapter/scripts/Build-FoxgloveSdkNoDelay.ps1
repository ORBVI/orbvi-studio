param(
  [Parameter(Mandatory = $true)]
  [string]$OutputDirectory,
  [string]$SourceDirectory = ""
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$SdkVersion = "0.24.0"
$SourceCommit = "429c28100fc1679c95536c5c321adbd95abb9a07"
$TransportPatch = "tcp-nodelay-v1"
$PatchFile = Join-Path $RepoRoot "patches\foxglove-sdk-v0.24.0-tcp-nodelay.patch"

if (Test-Path $OutputDirectory) {
  throw "Output already exists: $OutputDirectory"
}
$OutputParent = Split-Path $OutputDirectory -Parent
if ([string]::IsNullOrWhiteSpace($OutputParent)) {
  $OutputParent = (Get-Location).Path
} else {
  New-Item -ItemType Directory -Path $OutputParent -Force | Out-Null
  $OutputParent = (Resolve-Path $OutputParent).Path
}
$OutputDirectory = Join-Path $OutputParent (Split-Path $OutputDirectory -Leaf)
if (-not [string]::IsNullOrWhiteSpace($SourceDirectory) -and
    -not (Test-Path (Join-Path $SourceDirectory ".git"))) {
  throw "-SourceDirectory must identify a Foxglove SDK git checkout"
}
foreach ($Command in @("cargo", "git")) {
  if ($null -eq (Get-Command $Command -ErrorAction SilentlyContinue)) {
    throw "$Command is required"
  }
}

$WorkDirectory = Join-Path ([System.IO.Path]::GetTempPath()) (
  "orbvi-foxglove-sdk-" + [guid]::NewGuid().ToString("N")
)
$Checkout = Join-Path $WorkDirectory "foxglove-sdk"
New-Item -ItemType Directory -Path $WorkDirectory | Out-Null
try {
  if ([string]::IsNullOrWhiteSpace($SourceDirectory)) {
    & git clone --quiet --filter=blob:none `
      https://github.com/foxglove/foxglove-sdk.git $Checkout
  } else {
    & git clone --quiet --no-hardlinks $SourceDirectory $Checkout
  }
  if ($LASTEXITCODE -ne 0) { throw "Foxglove SDK clone failed" }
  & git -C $Checkout checkout --quiet --detach $SourceCommit
  if ($LASTEXITCODE -ne 0) { throw "Foxglove SDK checkout failed" }
  $ActualCommit = (& git -C $Checkout rev-parse HEAD).Trim()
  if ($ActualCommit -ne $SourceCommit) {
    throw "Foxglove SDK commit mismatch: $ActualCommit"
  }
  & git -C $Checkout apply --check $PatchFile
  if ($LASTEXITCODE -ne 0) { throw "Foxglove SDK transport patch check failed" }
  & git -C $Checkout apply $PatchFile
  if ($LASTEXITCODE -ne 0) { throw "Foxglove SDK transport patch failed" }

  $env:RUSTFLAGS = "-C target-feature=+crt-static"
  Push-Location (Join-Path $Checkout "c")
  try {
    $env:FOXGLOVE_SDK_LANGUAGE = "c"
    & cargo rustc --release --lib --crate-type staticlib `
      --no-default-features --features ring
    if ($LASTEXITCODE -ne 0) { throw "Foxglove static library build failed" }
    & cargo rustc --release --lib --crate-type cdylib `
      --no-default-features --features ring
    if ($LASTEXITCODE -ne 0) { throw "Foxglove DLL build failed" }
  } finally {
    Pop-Location
  }

  $DistLib = Join-Path $OutputDirectory "lib"
  $DistInclude = Join-Path $OutputDirectory "include"
  $DistSource = Join-Path $OutputDirectory "src"
  $DistCmake = Join-Path $DistLib "cmake\foxglove-sdk"
  New-Item -ItemType Directory -Path $DistLib,$DistInclude,$DistSource,$DistCmake |
    Out-Null
  Copy-Item (Join-Path $Checkout "target\release\foxglove.lib") $DistLib
  Copy-Item (Join-Path $Checkout "target\release\foxglove.dll") $DistLib
  $ImportLibrary = Join-Path $Checkout "target\release\foxglove.dll.lib"
  if (Test-Path $ImportLibrary) { Copy-Item $ImportLibrary $DistLib }
  Copy-Item (Join-Path $Checkout "c\include\foxglove-c") $DistInclude -Recurse
  Copy-Item (Join-Path $Checkout "cpp\foxglove\include\foxglove") `
    $DistInclude -Recurse
  Copy-Item (Join-Path $Checkout "cpp\foxglove\src\*") $DistSource -Recurse
  Copy-Item (Join-Path $Checkout "cpp\cmake\foxglove-sdk-dist-config.cmake") `
    (Join-Path $DistCmake "foxglove-sdkConfig.cmake")
  foreach ($CmakeFile in @(
    "foxglove-c-imports.cmake",
    "foxglove-static-platform-links.cmake",
    "foxglove-sources.cmake"
  )) {
    Copy-Item (Join-Path $Checkout "cpp\cmake\$CmakeFile") $DistCmake
  }
  [System.IO.File]::WriteAllText(
    (Join-Path $DistCmake "dist-flavor.cmake"),
    "set(FOXGLOVE_SDK_CDYLIB_REMOTE_ACCESS OFF)`n",
    [System.Text.UTF8Encoding]::new($false)
  )

  $PatchSha256 = (Get-FileHash $PatchFile -Algorithm SHA256).Hash.ToLowerInvariant()
  $Identity = [ordered]@{
    sdk_version = $SdkVersion
    source_commit = $SourceCommit
    transport_patch = $TransportPatch
    patch_sha256 = $PatchSha256
  } | ConvertTo-Json
  [System.IO.File]::WriteAllText(
    (Join-Path $OutputDirectory "orbvi-foxglove-transport.json"),
    $Identity,
    [System.Text.UTF8Encoding]::new($false)
  )
} finally {
  if (Test-Path $WorkDirectory) {
    Remove-Item $WorkDirectory -Recurse -Force
  }
}

Write-Host "Patched Foxglove SDK dist ready: $OutputDirectory"
