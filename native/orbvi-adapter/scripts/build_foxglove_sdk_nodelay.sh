#!/bin/bash

set -euo pipefail

repo_root="$(cd "$(dirname "$0")/.." && pwd)"
sdk_version="0.24.0"
source_commit="429c28100fc1679c95536c5c321adbd95abb9a07"
transport_patch="tcp-nodelay-v1"
patch_file="$repo_root/patches/foxglove-sdk-v0.24.0-tcp-nodelay.patch"
output_dir=""
source_dir=""

usage() {
  echo "Usage: $0 --output-dir DIR [--source-dir DIR]"
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --output-dir) output_dir="$2"; shift 2 ;;
    --source-dir) source_dir="$2"; shift 2 ;;
    --help) usage; exit 0 ;;
    *) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
done

if [[ -z "$output_dir" ]]; then
  echo "--output-dir is required" >&2
  exit 2
fi
if [[ -e "$output_dir" ]]; then
  echo "Output already exists: $output_dir" >&2
  exit 1
fi
output_parent="$(dirname "$output_dir")"
mkdir -p "$output_parent"
output_dir="$(cd "$output_parent" && pwd)/$(basename "$output_dir")"
if [[ -n "$source_dir" && ! -d "$source_dir/.git" ]]; then
  echo "--source-dir must identify a Foxglove SDK git checkout" >&2
  exit 1
fi
if ! command -v cargo >/dev/null || ! command -v git >/dev/null || \
   ! command -v make >/dev/null; then
  echo "cargo, git, and make are required" >&2
  exit 1
fi

work_dir="$(mktemp -d "${TMPDIR:-/tmp}/orbvi-foxglove-sdk.XXXXXX")"
cleanup() {
  rm -rf "$work_dir"
}
trap cleanup EXIT

checkout="$work_dir/foxglove-sdk"
if [[ -n "$source_dir" ]]; then
  git clone --quiet --no-hardlinks "$source_dir" "$checkout"
else
  git clone --quiet --filter=blob:none \
    https://github.com/foxglove/foxglove-sdk.git "$checkout"
fi
git -C "$checkout" checkout --quiet --detach "$source_commit"
actual_commit="$(git -C "$checkout" rev-parse HEAD)"
if [[ "$actual_commit" != "$source_commit" ]]; then
  echo "Foxglove SDK commit mismatch: $actual_commit" >&2
  exit 1
fi
git -C "$checkout" apply --check "$patch_file"
git -C "$checkout" apply "$patch_file"

case "$(uname -s)" in
  Darwin)
    staticlib_name="libfoxglove.a"
    cdylib_name="libfoxglove.dylib"
    export MACOSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-13.0}"
    patch_sha256="$(shasum -a 256 "$patch_file" | awk '{print $1}')"
    ;;
  Linux)
    staticlib_name="libfoxglove.a"
    cdylib_name="libfoxglove.so"
    patch_sha256="$(sha256sum "$patch_file" | awk '{print $1}')"
    ;;
  *) echo "Unsupported host: $(uname -s)" >&2; exit 1 ;;
esac

make -C "$checkout" -f Container.mk build-cpp-dist \
  CPP_SDK_DIR="$output_dir" \
  FOXGLOVE_REMOTE_ACCESS=OFF \
  FOXGLOVE_CRYPTO_PROVIDER=ring \
  STATICLIB_NAME="$staticlib_name" \
  CDYLIB_NAME="$cdylib_name"

printf '%s\n' \
  '{' \
  "  \"sdk_version\": \"$sdk_version\"," \
  "  \"source_commit\": \"$source_commit\"," \
  "  \"transport_patch\": \"$transport_patch\"," \
  "  \"patch_sha256\": \"$patch_sha256\"" \
  '}' > "$output_dir/orbvi-foxglove-transport.json"

echo "Patched Foxglove SDK dist ready: $output_dir"
