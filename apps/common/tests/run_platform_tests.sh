#!/usr/bin/env bash
# Builds and runs every Windows/Android platform contract test with the host
# toolchain. No NDK, MSVC or USB hardware is required: the tests exercise the
# shared core, the AOA link/session adapter, the Android fd semantics and the
# 12 KiB fragmentation policy through in-memory transports.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD="$ROOT/build/platform-tests"
CXX="${CXX:-clang++}"
FLAGS=(-std=c++20 -Wall -Wextra -Wpedantic -Werror -O1 -g)

mkdir -p "$BUILD"

CARGO="${CARGO:-$(command -v cargo || echo "$HOME/.cargo/bin/cargo")}"
if [[ ! -x "$CARGO" ]]; then
  echo "error: cargo not found (install Rust via rustup or set CARGO)" >&2
  exit 1
fi
DESKTOP_CORE_TARGET="$BUILD/desktop-core-target"
DESKTOP_CORE_LIB="$DESKTOP_CORE_TARGET/release/libdeskmate_desktop_core.a"

echo "==> desktop-core (Rust unit tests)"
"$CARGO" test --manifest-path "$ROOT/desktop-core/Cargo.toml" --target-dir "$DESKTOP_CORE_TARGET"

echo "==> desktop-core (Rust release staticlib)"
"$CARGO" build --release --manifest-path "$ROOT/desktop-core/Cargo.toml" --target-dir "$DESKTOP_CORE_TARGET"

COMMON_SOURCES=("$ROOT"/apps/common/src/*.cpp)
CORE_SOURCES=("$ROOT"/core/src/*.cpp)
INCLUDES=(-I"$ROOT/core/include" -I"$ROOT/apps/common/include" -I"$ROOT/desktop-core/include")
LINK_FLAGS=()
if [[ "$(uname -s)" == "Darwin" ]]; then
  LINK_FLAGS=(-framework IOKit -framework CoreFoundation)
fi

build() {
  local output="$1"
  shift
  echo "==> $(basename "$output")"
  "$CXX" "${FLAGS[@]}" "${INCLUDES[@]}" "$@" "${LINK_FLAGS[@]}" -o "$output"
}

build "$BUILD/platform-tests" \
  "$ROOT/apps/common/tests/platform_tests.cpp" \
  "${COMMON_SOURCES[@]}" "${CORE_SOURCES[@]}"

build "$BUILD/wire-compat-tests" \
  "$ROOT/apps/common/tests/wire_compat_tests.cpp" \
  "${COMMON_SOURCES[@]}" "${CORE_SOURCES[@]}"

build "$BUILD/update-tests" \
  "$ROOT/apps/common/tests/update_tests.cpp" \
  "${COMMON_SOURCES[@]}" "${CORE_SOURCES[@]}"

build "$BUILD/aoa-session-tests" \
  -I"$ROOT/apps/windows-host/include" \
  "$ROOT/apps/common/tests/aoa_session_tests.cpp" \
  "$ROOT/apps/windows-host/src/aoa_links.cpp" \
  "${COMMON_SOURCES[@]}" "${CORE_SOURCES[@]}"

build "$BUILD/windows-contract-tests" \
  -I"$ROOT/apps/windows-host/include" \
  "$ROOT/apps/windows-host/tests/contract_tests.cpp" \
  "$ROOT/apps/windows-host/src/aoa_links.cpp" \
  "$ROOT/apps/windows-host/src/lan_link_transport.cpp" \
  "$ROOT/apps/windows-host/src/color_convert.cpp" \
  "$ROOT/apps/windows-host/src/display_path_planner.cpp" \
  "$ROOT/apps/windows-host/src/capture_encoder.cpp" \
  "$ROOT/apps/windows-host/src/capture_encoder_common.cpp" \
  "$ROOT/apps/windows-host/src/capture_encoder_mft.cpp" \
  "$ROOT/apps/windows-host/src/monitor_layout.cpp" \
  "$ROOT/apps/windows-host/src/display_topology.cpp" \
  "$ROOT/apps/windows-host/src/host_settings_persistence.cpp" \
  "$ROOT/apps/windows-host/src/host_state.cpp" \
  "$ROOT/apps/windows-host/src/multi_finger_gesture.cpp" \
  "$ROOT/apps/windows-host/src/qr_encoder.cpp" \
  "$ROOT/apps/windows-host/src/studio_ui_model.cpp" \
  "$ROOT/apps/windows-host/src/input_injector.cpp" \
  "$ROOT/apps/windows-host/src/input_synthetic_planner.cpp" \
  "$ROOT/apps/windows-host/src/input_touch_sink.cpp" \
  "$ROOT/apps/windows-host/src/touchbar_coordinator.cpp" \
  "$ROOT/apps/windows-host/src/touchbar_lyrics.cpp" \
  "$ROOT/apps/windows-host/src/touchbar_spectrum.cpp" \
  "$ROOT/apps/windows-host/src/trackpad_engine.cpp" \
  "$ROOT/apps/windows-host/src/usb_onboarding.cpp" \
  "$ROOT/apps/windows-host/src/virtual_display.cpp" \
  "$ROOT/apps/windows-host/src/virtual_display_planner.cpp" \
  "$ROOT/apps/windows-host/src/virtual_mic.cpp" \
  "$ROOT/apps/windows-host/src/updater.cpp" \
  "$ROOT/apps/windows-host/src/window_snapback_planner.cpp" \
  "$ROOT/apps/windows-host/src/audio_capture.cpp" \
  "$ROOT/apps/windows-host/src/host_controller.cpp" \
  "$ROOT/apps/windows-host/src/host_controller_lan.cpp" \
  "$ROOT/apps/windows-host/src/host_controller_usb.cpp" \
  "$ROOT/apps/windows-host/src/host_controller_media.cpp" \
  "$ROOT/apps/windows-host/src/host_controller_actions.cpp" \
  "$ROOT/apps/windows-host/src/libusb_aoa.cpp" \
  "$ROOT/apps/windows-host/src/libusb_transport.cpp" \
  "$ROOT/apps/windows-host/src/window_snapback.cpp" \
  "${COMMON_SOURCES[@]}" "${CORE_SOURCES[@]}" \
  "$DESKTOP_CORE_LIB"

# The AOA link/session library and the Windows entry point must also compile as
# one unit; only the platform graphics/input backends are Windows-only.
build "$BUILD/windows-host-smoke" \
  -I"$ROOT/apps/windows-host/include" \
  "$ROOT/apps/windows-host/src/main.cpp" \
  "$ROOT/apps/windows-host/src/aoa_links.cpp" \
  "$ROOT/apps/windows-host/src/audio_capture.cpp" \
  "$ROOT/apps/windows-host/src/virtual_mic.cpp" \
  "$ROOT/apps/windows-host/src/color_convert.cpp" \
  "$ROOT/apps/windows-host/src/capture_encoder.cpp" \
  "$ROOT/apps/windows-host/src/capture_encoder_common.cpp" \
  "$ROOT/apps/windows-host/src/capture_encoder_mft.cpp" \
  "$ROOT/apps/windows-host/src/monitor_layout.cpp" \
  "$ROOT/apps/windows-host/src/display_path_planner.cpp" \
  "$ROOT/apps/windows-host/src/display_topology.cpp" \
  "$ROOT/apps/windows-host/src/host_controller.cpp" \
  "$ROOT/apps/windows-host/src/host_controller_lan.cpp" \
  "$ROOT/apps/windows-host/src/host_controller_usb.cpp" \
  "$ROOT/apps/windows-host/src/host_controller_media.cpp" \
  "$ROOT/apps/windows-host/src/host_controller_actions.cpp" \
  "$ROOT/apps/windows-host/src/host_settings_persistence.cpp" \
  "$ROOT/apps/windows-host/src/host_state.cpp" \
  "$ROOT/apps/windows-host/src/lan_link_transport.cpp" \
  "$ROOT/apps/windows-host/src/multi_finger_gesture.cpp" \
  "$ROOT/apps/windows-host/src/qr_encoder.cpp" \
  "$ROOT/apps/windows-host/src/studio_ui_model.cpp" \
  "$ROOT/apps/windows-host/src/input_injector.cpp" \
  "$ROOT/apps/windows-host/src/input_synthetic_planner.cpp" \
  "$ROOT/apps/windows-host/src/input_touch_sink.cpp" \
  "$ROOT/apps/windows-host/src/touchbar_coordinator.cpp" \
  "$ROOT/apps/windows-host/src/touchbar_lyrics.cpp" \
  "$ROOT/apps/windows-host/src/touchbar_spectrum.cpp" \
  "$ROOT/apps/windows-host/src/trackpad_engine.cpp" \
  "$ROOT/apps/windows-host/src/libusb_aoa.cpp" \
  "$ROOT/apps/windows-host/src/libusb_transport.cpp" \
  "$ROOT/apps/windows-host/src/studio_ui.cpp" \
  "$ROOT/apps/windows-host/src/updater.cpp" \
  "$ROOT/apps/windows-host/src/usb_onboarding.cpp" \
  "$ROOT/apps/windows-host/src/virtual_display.cpp" \
  "$ROOT/apps/windows-host/src/virtual_display_planner.cpp" \
  "$ROOT/apps/windows-host/src/window_snapback.cpp" \
  "$ROOT/apps/windows-host/src/window_snapback_planner.cpp" \
  "${COMMON_SOURCES[@]}" "${CORE_SOURCES[@]}" \
  "$DESKTOP_CORE_LIB"

build "$BUILD/lan-host-service-tests" \
  "$ROOT/apps/common/tests/lan_host_service_tests.cpp" \
  "${COMMON_SOURCES[@]}" "${CORE_SOURCES[@]}"

build "$BUILD/lan-client-server-e2e-tests" \
  "$ROOT/apps/common/tests/lan_client_server_e2e_tests.cpp" \
  "${COMMON_SOURCES[@]}" "${CORE_SOURCES[@]}"

build "$BUILD/harmonyos-mic-lifecycle-tests" \
  -I"$ROOT/apps/harmonyos-client/entry/src/main/cpp" \
  "$ROOT/apps/harmonyos-client/tests/mic_capture_lifecycle_test.cpp"

build "$BUILD/harmonyos-session-reconnect-policy-tests" \
  -I"$ROOT/apps/harmonyos-client/entry/src/main/cpp" \
  "$ROOT/apps/harmonyos-client/tests/session_reconnect_policy_test.cpp"

build "$BUILD/harmonyos-performance-diagnostics-tests" \
  -I"$ROOT/apps/harmonyos-client/entry/src/main/cpp" \
  "$ROOT/apps/harmonyos-client/tests/harmony_performance_diagnostics_test.cpp" \
  "$ROOT/apps/harmonyos-client/entry/src/main/cpp/harmony_performance_diagnostics.cpp" \
  "$ROOT/apps/common/src/performance_diagnostics.cpp"

build "$BUILD/harmonyos-lan-video-recovery-tests" \
  -I"$ROOT/apps/harmonyos-client/entry/src/main/cpp" \
  "$ROOT/apps/harmonyos-client/tests/lan_video_recovery_test.cpp" \
  "$ROOT/apps/harmonyos-client/entry/src/main/cpp/harmony_performance_diagnostics.cpp" \
  "$ROOT/apps/common/src/performance_diagnostics.cpp" \
  "${CORE_SOURCES[@]}"

build "$BUILD/android-qr-decoder-tests" \
  -I"$ROOT/apps/android-client/app/src/main/cpp" \
  "$ROOT/apps/android-client/app/src/main/cpp/qr_decoder.cpp" \
  "$ROOT/apps/android-client/app/src/main/cpp/qr_decoder_test.cpp"

echo "==> Android accessory fd contract"
bash "$ROOT/apps/common/tests/run_android_io_test.sh"

# Syntax-check the real libusb branch of Windows Host whenever real libusb-1.0
# headers are present (either via LIBUSB_INCLUDE_ROOT or system/Homebrew).
LIBUSB_INC="${LIBUSB_INCLUDE_ROOT:-}"
if [[ -z "$LIBUSB_INC" ]] && command -v pkg-config >/dev/null 2>&1; then
  LIBUSB_INC="$(pkg-config --variable=includedir libusb-1.0 2>/dev/null || true)"
fi
if [[ -z "$LIBUSB_INC" ]]; then
  for candidate in /opt/homebrew/opt/libusb/include /usr/local/opt/libusb/include /usr/local/include /usr/include; do
    if [[ -f "$candidate/libusb-1.0/libusb.h" ]]; then
      LIBUSB_INC="$candidate"
      break
    fi
  done
fi
if [[ -n "$LIBUSB_INC" && -f "$LIBUSB_INC/libusb-1.0/libusb.h" ]]; then
  echo "==> windows-host real-libusb syntax check ($LIBUSB_INC)"
  LIBUSB_ISYSTEM_ARGS=()
  if [[ "$LIBUSB_INC" != "/usr/include" ]]; then
    LIBUSB_ISYSTEM_ARGS=(-isystem "$LIBUSB_INC")
  fi
  for src in "$ROOT/apps/windows-host/src/libusb_aoa.cpp" \
             "$ROOT/apps/windows-host/src/libusb_transport.cpp"; do
    "$CXX" "${FLAGS[@]}" -fsyntax-only -DDESKMATE_HAVE_LIBUSB=1 \
      "${LIBUSB_ISYSTEM_ARGS[@]}" \
      -I"$ROOT/apps/windows-host/include" \
      "${INCLUDES[@]}" \
      "$src"
  done
elif [[ -n "${LIBUSB_INCLUDE_ROOT:-}" ]]; then
  echo "LIBUSB_INCLUDE_ROOT='$LIBUSB_INCLUDE_ROOT' does not contain libusb-1.0/libusb.h" >&2
  exit 1
fi

"$BUILD/platform-tests"
"$BUILD/wire-compat-tests"
"$BUILD/update-tests"
"$BUILD/aoa-session-tests"
"$BUILD/windows-contract-tests"
"$BUILD/lan-host-service-tests"
"$BUILD/lan-client-server-e2e-tests"
"$BUILD/harmonyos-mic-lifecycle-tests"
"$BUILD/harmonyos-session-reconnect-policy-tests"
"$BUILD/harmonyos-performance-diagnostics-tests"
"$BUILD/harmonyos-lan-video-recovery-tests"
echo "==> HarmonyOS real ArkTS DisplayRecoveryWatchdog.ets tests"
python3 "$ROOT/apps/harmonyos-client/tests/run_display_recovery_watchdog_arkts_test.py"
echo "==> HarmonyOS real ArkTS VibeCodingModel/VibePttController tests"
python3 "$ROOT/apps/harmonyos-client/tests/run_vibe_coding_arkts_test.py"
echo "==> HarmonyOS real ArkTS DisplayTransition/Health tests"
python3 "$ROOT/apps/harmonyos-client/tests/run_display_transition_and_health_arkts_test.py"
echo "==> HarmonyOS Phase 5 regression checks"
python3 "$ROOT/apps/harmonyos-client/tests/run_phase5_regression_test.py"
"$BUILD/android-qr-decoder-tests"

echo "all platform test suites passed"
