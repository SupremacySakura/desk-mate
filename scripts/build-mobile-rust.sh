#!/usr/bin/env bash
set -euo pipefail

if [[ -d "${HOME}/.cargo/bin" ]]; then
  export PATH="${HOME}/.cargo/bin:${PATH}"
fi

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
RUST_DIR="${REPO_ROOT}/rust"
MANIFEST_PATH="${RUST_DIR}/Cargo.toml"

TARGET_GROUP="all"
PROFILE="release"
CHECK_ONLY=0

usage() {
  cat <<'EOF'
Usage: scripts/build-mobile-rust.sh [options]

Cross-build DeskMate mobile Rust FFI libraries into rust/target/.
Set DESKMATE_ANDROID_RUST_TARGETS to a space-separated subset of
aarch64-linux-android, armv7-linux-androideabi, and x86_64-linux-android
to select Android ABIs.

Options:
  --target android|ohos|all   Target platform group (default: all)
  --profile debug|release     Cargo build profile (default: release)
  --check                     Build and verify only; do not copy artifacts
  -h, --help                  Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --target)
      if [[ $# -lt 2 ]]; then
        echo "error: --target requires a value (android|ohos|all)" >&2
        exit 2
      fi
      TARGET_GROUP="$2"
      shift 2
      ;;
    --profile)
      if [[ $# -lt 2 ]]; then
        echo "error: --profile requires a value (debug|release)" >&2
        exit 2
      fi
      PROFILE="$2"
      shift 2
      ;;
    --check)
      CHECK_ONLY=1
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "error: unknown option: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

case "${TARGET_GROUP}" in
  android|ohos|all) ;;
  *)
    echo "error: invalid --target '${TARGET_GROUP}' (expected android|ohos|all)" >&2
    exit 2
    ;;
esac

case "${PROFILE}" in
  debug|release) ;;
  *)
    echo "error: invalid --profile '${PROFILE}' (expected debug|release)" >&2
    exit 2
    ;;
esac

if ! command -v cargo >/dev/null 2>&1; then
  echo "error: cargo not found in PATH" >&2
  exit 1
fi

if ! command -v rustup >/dev/null 2>&1; then
  echo "error: rustup not found in PATH" >&2
  exit 1
fi

if [[ ! -f "${MANIFEST_PATH}" ]]; then
  echo "error: Cargo workspace manifest not found at ${MANIFEST_PATH}" >&2
  exit 1
fi

CARGO_PROFILE_ARGS=()
if [[ "${PROFILE}" == "release" ]]; then
  CARGO_PROFILE_ARGS+=(--release)
fi

detect_ndk_host_tag() {
  case "$(uname -s)" in
    Darwin) echo "darwin-x86_64" ;;
    Linux) echo "linux-x86_64" ;;
    *)
      echo "error: unsupported host OS for Android NDK: $(uname -s)" >&2
      return 1
      ;;
  esac
}

latest_version_dir() {
  local base_dir="$1"
  if [[ ! -d "${base_dir}" ]]; then
    return 1
  fi
  find "${base_dir}" -mindepth 1 -maxdepth 1 -type d 2>/dev/null | sort -V | tail -n 1
}

detect_android_ndk() {
  local candidate=""
  if [[ -n "${NDK:-}" && -d "${NDK}" ]]; then
    echo "${NDK}"
    return 0
  fi
  if [[ -n "${ANDROID_NDK_HOME:-}" && -d "${ANDROID_NDK_HOME}" ]]; then
    echo "${ANDROID_NDK_HOME}"
    return 0
  fi
  if [[ -n "${ANDROID_HOME:-}" ]]; then
    candidate="$(latest_version_dir "${ANDROID_HOME}/ndk" || true)"
    if [[ -n "${candidate}" && -d "${candidate}" ]]; then
      echo "${candidate}"
      return 0
    fi
  fi
  if [[ -n "${ANDROID_SDK_ROOT:-}" ]]; then
    candidate="$(latest_version_dir "${ANDROID_SDK_ROOT}/ndk" || true)"
    if [[ -n "${candidate}" && -d "${candidate}" ]]; then
      echo "${candidate}"
      return 0
    fi
  fi
  candidate="$(latest_version_dir "${HOME}/Library/Android/sdk/ndk" || true)"
  if [[ -n "${candidate}" && -d "${candidate}" ]]; then
    echo "${candidate}"
    return 0
  fi
  echo "error: Android NDK not found. Set NDK or ANDROID_NDK_HOME, or install via Android SDK Manager." >&2
  return 1
}

detect_ohos_ndk() {
  if [[ -n "${OHOS_SDK_NATIVE:-}" && -d "${OHOS_SDK_NATIVE}" ]]; then
    echo "${OHOS_SDK_NATIVE}"
    return 0
  fi
  local default_path="/Applications/DevEco-Studio.app/Contents/sdk/default/openharmony/native"
  if [[ -d "${default_path}" ]]; then
    echo "${default_path}"
    return 0
  fi
  echo "error: OHOS Native SDK not found. Set OHOS_SDK_NATIVE or install DevEco Studio SDK." >&2
  return 1
}

require_rust_target() {
  local target="$1"
  if ! rustup target list --installed | grep -qx "${target}"; then
    echo "error: rustup target '${target}' is not installed. Run: rustup target add ${target}" >&2
    exit 1
  fi
}

verify_elf_16k_align() {
  local readelf_bin="$1"
  local so_path="$2"
  local load_count=0
  local bad=0

  echo ">>> Checking 16 KB LOAD alignment for ${so_path}"
  while IFS= read -r line; do
    if [[ "${line}" =~ ^[[:space:]]*LOAD[[:space:]] ]]; then
      load_count=$((load_count + 1))
      local align_hex
      align_hex="$(awk '{print $NF}' <<<"${line}")"
      if [[ ! "${align_hex}" =~ ^0x[0-9a-fA-F]+$ ]]; then
        echo "error: could not parse alignment from LOAD segment line: ${line}" >&2
        bad=1
        continue
      fi
      local align_dec=$((align_hex))
      echo "    LOAD #${load_count}: Align=${align_hex} (${align_dec} bytes)"
      if (( align_dec < 16384 )); then
        echo "error: LOAD segment alignment ${align_hex} is smaller than 0x4000 (16384)" >&2
        bad=1
      fi
    fi
  done < <("${readelf_bin}" -lW "${so_path}")

  if (( load_count == 0 )); then
    echo "error: no LOAD segments found in ${so_path}" >&2
    exit 1
  fi
  if (( bad != 0 )); then
    exit 1
  fi
}

BUILT_ARTIFACTS=()

build_android() {
  local ndk_dir host_tag ndk_bin readelf_bin ar_bin
  ndk_dir="$(detect_android_ndk)"
  host_tag="$(detect_ndk_host_tag)"
  ndk_bin="${ndk_dir}/toolchains/llvm/prebuilt/${host_tag}/bin"
  readelf_bin="${ndk_bin}/llvm-readelf"
  ar_bin="${ndk_bin}/llvm-ar"

  if [[ ! -d "${ndk_bin}" ]]; then
    echo "error: Android NDK LLVM bin directory not found: ${ndk_bin}" >&2
    exit 1
  fi
  if [[ ! -x "${readelf_bin}" ]]; then
    echo "error: llvm-readelf not found at ${readelf_bin}" >&2
    exit 1
  fi

  echo "=== Building Android targets (NDK=${ndk_dir}, host=${host_tag}, profile=${PROFILE}) ==="

  local targets
  read -r -a targets <<<"${DESKMATE_ANDROID_RUST_TARGETS:-aarch64-linux-android x86_64-linux-android}"
  for target in "${targets[@]}"; do
    case "$target" in
      aarch64-linux-android|armv7-linux-androideabi|x86_64-linux-android) ;;
      *) echo "error: unsupported Android Rust target: $target" >&2; exit 2 ;;
    esac
    require_rust_target "${target}"
    local linker_target="${target}"
    if [[ "$target" == armv7-linux-androideabi ]]; then
      linker_target=armv7a-linux-androideabi
    fi
    local linker="${ndk_bin}/${linker_target}26-clang"
    if [[ ! -x "${linker}" ]]; then
      echo "error: Android linker not found: ${linker}" >&2
      exit 1
    fi
    local env_prefix
    env_prefix="$(tr '[:lower:]-' '[:upper:]_' <<<"${target}")"

    echo ">>> cargo build -p deskmate-android-ffi --target ${target} --profile ${PROFILE}"
    env \
      "CARGO_TARGET_${env_prefix}_LINKER=${linker}" \
      "CARGO_TARGET_${env_prefix}_AR=${ar_bin}" \
      "CARGO_TARGET_${env_prefix}_RUSTFLAGS=-C link-arg=-Wl,-z,max-page-size=16384" \
      cargo build \
        --locked \
        --manifest-path "${MANIFEST_PATH}" \
        --target-dir "${RUST_DIR}/target" \
        -p deskmate-android-ffi \
        --target "${target}" \
        "${CARGO_PROFILE_ARGS[@]}"

    local so_path="${RUST_DIR}/target/${target}/${PROFILE}/libdeskmate_android_ffi.so"
    if [[ ! -f "${so_path}" ]]; then
      echo "error: expected artifact missing: ${so_path}" >&2
      exit 1
    fi
    verify_elf_16k_align "${readelf_bin}" "${so_path}"
    local sym_table native_bridge symbol
    sym_table="$("${readelf_bin}" --dyn-syms --wide "${so_path}")"
    native_bridge="${REPO_ROOT}/apps/android-client/app/src/main/java/dev/deskmate/client/NativeBridge.java"
    while IFS= read -r symbol; do
      if ! awk -v name="Java_dev_deskmate_client_NativeBridge_${symbol}" \
        '$NF == name && $7 != "UND" { found=1 } END { exit !found }' <<<"${sym_table}"; then
        echo "error: Android JNI export missing in ${so_path}: ${symbol}" >&2
        exit 1
      fi
    done < <(sed -nE 's/^ +.*native [[:alnum:]]+ ([[:alnum:]_]+)\(.*/\1/p' "${native_bridge}")
    for symbol in dm_android_runtime_v1 dm_android_fd_v1 dm_android_video_v1 \
                  dm_android_audio_v1 dm_android_mic_v1 dm_mobile_core_v1 dm_wire_v1; do
      if ! awk -v name="${symbol}" '$NF == name && $7 != "UND" { found=1 } END { exit !found }' <<<"${sym_table}"; then
        echo "error: Android ABI export missing in ${so_path}: ${symbol}" >&2
        exit 1
      fi
    done
    BUILT_ARTIFACTS+=("${so_path}")
  done
}

build_ohos() {
  local ohos_native ohos_bin linker ar_bin target
  ohos_native="$(detect_ohos_ndk)"
  ohos_bin="${ohos_native}/llvm/bin"
  target="aarch64-unknown-linux-ohos"
  linker="${ohos_bin}/aarch64-unknown-linux-ohos-clang"
  ar_bin="${ohos_bin}/llvm-ar"

  if [[ ! -x "${linker}" ]]; then
    echo "error: OHOS linker not found or not executable: ${linker}" >&2
    exit 1
  fi
  require_rust_target "${target}"

  echo "=== Building OHOS target (OHOS_SDK_NATIVE=${ohos_native}, profile=${PROFILE}) ==="
  echo ">>> cargo build -p deskmate-ohos-ffi --target ${target} --profile ${PROFILE}"

  export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_OHOS_LINKER="${linker}"
  if [[ -x "${ar_bin}" ]]; then
    export CARGO_TARGET_AARCH64_UNKNOWN_LINUX_OHOS_AR="${ar_bin}"
  fi

  cargo build \
    --locked \
    --manifest-path "${MANIFEST_PATH}" \
    --target-dir "${RUST_DIR}/target" \
    -p deskmate-ohos-ffi \
    --target "${target}" \
    "${CARGO_PROFILE_ARGS[@]}"

  local so_path="${RUST_DIR}/target/${target}/${PROFILE}/libdeskmate_ohos_ffi.so"
  local archive_path="${RUST_DIR}/target/${target}/${PROFILE}/libdeskmate_ohos_ffi.a"
  if [[ ! -f "${so_path}" || ! -f "${archive_path}" ]]; then
    echo "error: expected OHOS shared library and archive in ${so_path%/*}" >&2
    exit 1
  fi

  local readelf_bin="${ohos_bin}/llvm-readelf"
  if [[ ! -x "${readelf_bin}" ]]; then
    echo "error: OHOS llvm-readelf not found or not executable: ${readelf_bin}" >&2
    exit 1
  fi
  echo ">>> Verifying OHOS dynamic exports in ${so_path}"
  local sym_table
  sym_table="$("${readelf_bin}" --dyn-syms --wide "${so_path}")"
  local required_syms=(
    dm_wire_v1
    dm_ohos_fd_v1
    dm_ohos_audio_v1
    dm_ohos_mic_v1
    dm_ohos_video_v1
    dm_ohos_engine_v1
    dm_ohos_runtime_v1
    dm_mobile_core_v1
  )
  local sym
  for sym in "${required_syms[@]}"; do
    if ! awk -v target="${sym}" '$NF == target && $7 != "UND" { found=1 } END { exit !found }' <<<"${sym_table}"; then
      echo "error: OHOS dynamic export missing in ${so_path}: ${sym}" >&2
      exit 1
    fi
    echo "    OK export: ${sym}"
  done

  BUILT_ARTIFACTS+=("${so_path}" "${archive_path}")
}

case "${TARGET_GROUP}" in
  android)
    build_android
    ;;
  ohos)
    build_ohos
    ;;
  all)
    build_android
    build_ohos
    ;;
esac

if (( CHECK_ONLY == 1 )); then
  echo "=== Check mode enabled: artifacts verified in rust/target/ (no copy performed) ==="
fi

echo "=== Built mobile Rust artifacts ==="
for artifact in "${BUILT_ARTIFACTS[@]}"; do
  ls -lh "${artifact}"
done
