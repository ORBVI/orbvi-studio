#!/usr/bin/env bash
# Unpack the fast-native-<target>.tar artifacts of fast-native.yml into
# native/orbvi-calibration/stage-dist/<target>, which electronBuilderConfig.js packages per
# installer (${os}-${arch}). Fails when a release target has no FAST stage. win-arm64 reuses the
# x64 build: Windows on Arm runs it under emulation.
set -euo pipefail
artifacts="${1:-fast-native}"
dist=native/orbvi-calibration/stage-dist
rm -rf "$dist"
mkdir -p "$dist"
shopt -s nullglob  # (macOS bash 3.2 has no globstar)
for archive in "$artifacts"/fast-native-*.tar "$artifacts"/*/fast-native-*.tar; do
  tar -C "$dist" -xf "$archive"
done
for target in mac-arm64 mac-x64 linux-x64 linux-arm64 win-x64; do
  if [ ! -f "$dist/$target/fast-native.json" ]; then
    echo "No FAST stage for $target in $artifacts" >&2
    exit 1
  fi
done
cp -R "$dist/win-x64" "$dist/win-arm64"
ls "$dist"
