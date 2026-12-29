#!/usr/bin/env python3
"""Deterministic regression checks for HarmonyOS Phase 5 native safety and ArkTS fixes."""

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]


def read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def check(cond: bool, msg: str) -> None:
    if not cond:
        print(f"FAIL: {msg}", file=sys.stderr)
        sys.exit(1)


def main() -> int:
    # 1. DefaultConnectModePolicy / SettingsView / Index.ets restore_last alignment
    settings = read("apps/harmonyos-client/entry/src/main/ets/components/SettingsView.ets")
    check(
        "value: DEFAULT_CONNECT_MODE_RESTORE_LAST, label: '上次模式'" in settings,
        "SettingsView must use DEFAULT_CONNECT_MODE_RESTORE_LAST",
    )
    check(
        "value: 'last_used'" not in settings,
        "SettingsView must not use legacy 'last_used' value",
    )

    policy = read("apps/harmonyos-client/entry/src/main/ets/deskmate/DefaultConnectModePolicy.ets")
    check(
        "if (trimmed === 'last_used')" in policy and "return DEFAULT_CONNECT_MODE_RESTORE_LAST;" in policy,
        "DefaultConnectModePolicy must migrate legacy 'last_used' to DEFAULT_CONNECT_MODE_RESTORE_LAST",
    )

    index = read("apps/harmonyos-client/entry/src/main/ets/pages/Index.ets")
    check(
        "if (pref === DEFAULT_CONNECT_MODE_RESTORE_LAST)" in index,
        "Index.resolveQuickLaunchWorkModeId must check DEFAULT_CONNECT_MODE_RESTORE_LAST",
    )
    check(
        "if (pref === 'last_used')" not in index,
        "Index.resolveQuickLaunchWorkModeId must not check 'last_used'",
    )

    # 2. Keyboard disconnect check includes 'error' and reconnects LAN
    check(
        "parsed.session === 'error'" in index,
        "Index keyboard disconnect check must include parsed.session === 'error'",
    )
    check(
        "this.keyboardReconnectAttempt += 1;\n    if (this.lanSessionActive || this.activeTransport.startsWith('lan'))" in index,
        "runKeyboardReconnectStep must branch on LAN session state",
    )

    # 3. Clipboard echo guard records local send on handlePasteButtonSend
    check(
        "if (status === CLIPBOARD_SEND_QUEUED) {\n        this.clipboardEchoGuard.recordLocalSent(utf8Bytes, Date.now());" in index,
        "handlePasteButtonSend must recordLocalSent when CLIPBOARD_SEND_QUEUED",
    )

    # 4. LAN bitrate not gated behind byteDelta <= 0
    check(
        "isLanTransport && byteDelta <= 0" not in index,
        "LAN bitrate must not be gated behind byteDelta <= 0",
    )
    check(
        "isLanTransport && parsed.lanBitrateKbps !== undefined && parsed.lanBitrateKbps > 0" in index,
        "LAN bitrate must use parsed.lanBitrateKbps when available",
    )

    # 5. Legacy C++ media/io files retired; wrappers delegate unconditionally to Rust FFI
    for retired in (
        "apps/harmonyos-client/entry/src/main/cpp/fd_byte_io.cpp",
        "apps/harmonyos-client/entry/src/main/cpp/audio_player.cpp",
        "apps/harmonyos-client/entry/src/main/cpp/mic_capturer.cpp",
        "apps/harmonyos-client/entry/src/main/cpp/video_decoder.cpp",
        "apps/harmonyos-client/entry/src/main/cpp/fd_byte_io.hpp",
        "apps/harmonyos-client/entry/src/main/cpp/audio_player.hpp",
        "apps/harmonyos-client/entry/src/main/cpp/mic_capturer.hpp",
        "apps/harmonyos-client/entry/src/main/cpp/device_engine.hpp",
        "apps/harmonyos-client/entry/src/main/cpp/video_decoder.hpp",
        "apps/harmonyos-client/entry/src/main/cpp/harmony_performance_diagnostics.cpp",
    ):
        check(not (ROOT / retired).exists(), f"Retired legacy file must be deleted: {retired}")

    # 6. Production HarmonyOS session engine is pure Rust MobileSessionRuntime behind a thin NAPI bridge
    cmake_txt = read("apps/harmonyos-client/entry/src/main/cpp/CMakeLists.txt")
    for legacy_src in (
        "device_engine.cpp",
        "video_decoder_rust.cpp",
        "harmony_performance_diagnostics.cpp",
        "core/src/",
        "apps/common/src/",
        "${DESKMATE_CORE}",
        "apps/common/include",
    ):
        check(legacy_src not in cmake_txt, f"Production OHOS CMake must not compile/link legacy C++ source or include: {legacy_src}")
    check("napi_init.cpp" in cmake_txt and "DESKMATE_OHOS_RUST_ARCHIVE" in cmake_txt,
          "Production OHOS CMake must link only the thin NAPI bridge with the Rust ohos-ffi static archive")
    check("rust/crates/deskmate-ohos-ffi/include" in cmake_txt,
          "Production OHOS CMake must include the Rust ohos-ffi runtime C header")

    napi_src = read("apps/harmonyos-client/entry/src/main/cpp/napi_init.cpp")
    check("device_engine.hpp" not in napi_src and "deskmate/protocol.hpp" not in napi_src,
          "Thin NAPI bridge must not include legacy C++ engine or core protocol headers")
    for token in (
        "dm_ohos_runtime_create",
        "dm_ohos_runtime_destroy",
        "dm_ohos_rt_start_usb",
        "dm_ohos_rt_start_lan_json",
        "dm_ohos_rt_set_surface",
        "dm_ohos_rt_send_input",
        "dm_ohos_rt_send_pen_input",
        "dm_ohos_rt_set_clipboard_callback",
        "dm_ohos_rt_snapshot_json",
        "dm_ohos_rs_set_expected_frame_rate",
    ):
        check(token in napi_src, f"napi_init.cpp must wire thin bridge to Rust runtime C ABI: missing {token}")

    bridge_rs = read("rust/crates/deskmate-ohos-ffi/src/runtime_bridge.rs")
    for token in (
        "pub type OhosRuntime = MobileSessionRuntime<VideoDecoder, AudioPlayer, MicCapturer>",
        "pub extern \"C\" fn dm_ohos_runtime_v1() -> *const MobileRuntimeApi",
        "pub unsafe extern \"C\" fn dm_ohos_rt_start_usb",
        "pub unsafe extern \"C\" fn dm_ohos_rt_start_lan_json",
        "pub unsafe extern \"C\" fn dm_ohos_string_free",
        "pub unsafe extern \"C\" fn dm_ohos_lan_discover_json_owned",
        "pub unsafe extern \"C\" fn dm_ohos_lan_probe_json_owned",
        "dm_ohos_rt_take_clipboard_text_owned",
        "rt.peek_clipboard_text_len()",
        "rt.build_session_config(base_device_config())",
        "rt.start_lan_with_config(options, config)",
    ):
        check(token in bridge_rs, f"ohos-ffi runtime_bridge.rs missing production Rust runtime binding: {token}")

    ohos_header = read("rust/crates/deskmate-ohos-ffi/include/deskmate_ohos_runtime.h")
    for token in (
        "typedef struct DmOhosOwnedString",
        "void dm_ohos_string_free(DmOhosOwnedString value);",
        "dm_ohos_rt_snapshot_json_owned",
        "dm_ohos_rt_touchbar_state_json_owned",
        "dm_ohos_rt_take_clipboard_text_owned",
        "dm_ohos_lan_discover_json_owned",
        "dm_ohos_lan_probe_json_owned",
        "dm_ohos_lan_trusted_hosts_json_owned",
        "dm_ohos_lan_parse_pairing_uri_owned",
    ):
        check(token in ohos_header, f"deskmate_ohos_runtime.h missing single-call owned-string declaration: {token}")

    check("ReadRustUtf8" not in napi_src,
          "napi_init.cpp must not use double-call ReadRustUtf8 on side-effectful/dynamic FFI endpoints")
    for token in (
        "RustOwnedStringGuard",
        "dm_ohos_string_free",
        "dm_ohos_rt_snapshot_json_owned",
        "dm_ohos_rt_touchbar_state_json_owned",
        "dm_ohos_rt_take_clipboard_text_owned",
        "dm_ohos_lan_discover_json_owned",
        "dm_ohos_lan_probe_json_owned",
        "dm_ohos_lan_trusted_hosts_json_owned",
        "dm_ohos_lan_parse_pairing_uri_owned",
    ):
        check(token in napi_src, f"napi_init.cpp must use single-call owned-string ABI: missing {token}")

    # Window lifetime safety now lives in the Rust VideoDecoder leased-window refs and runtime surface detach ack
    vdec_rs = read("rust/crates/deskmate-ohos-ffi/src/video_decoder.rs")
    check("OH_NativeWindow_NativeObjectReference" in vdec_rs and "OH_NativeWindow_NativeObjectUnreference" in vdec_rs,
          "Rust VideoDecoder must retain and unreference OHNativeWindow")
    runtime_rs = read("rust/crates/deskmate-mobile-engine/src/runtime.rs")
    check("surface_ack_cv" in runtime_rs and "pub fn snapshot_json(&self) -> String" in runtime_rs,
          "Rust MobileSessionRuntime must acknowledge surface detach and expose snapshot_json")
    check("base.into_session_config()" in runtime_rs and "pub fn build_session_config(" in runtime_rs,
          "Rust session config must derive limits from RuntimeDeviceConfigC::into_session_config")
    runtime_abi_rs = read("rust/crates/deskmate-mobile-engine/src/runtime_abi.rs")
    check("stage_timeout_ns: MOBILE_STAGE_TIMEOUT_NS" in runtime_abi_rs
          and "initial_idr_timeout_ns: MOBILE_INITIAL_IDR_TIMEOUT_NS" in runtime_abi_rs,
          "Rust session config must preserve 20s stage / 10s initial IDR timeouts")

    import subprocess

    arkts_test = ROOT / "apps/harmonyos-client/tests/run_default_connect_mode_arkts_test.py"
    rc = subprocess.call([sys.executable, str(arkts_test)])
    check(rc == 0, "run_default_connect_mode_arkts_test.py failed")

    consent_test = ROOT / "apps/harmonyos-client/tests/run_input_share_consent_arkts_test.py"
    consent_rc = subprocess.call([sys.executable, str(consent_test)])
    check(consent_rc == 0, "run_input_share_consent_arkts_test.py failed")

    workspace_test = ROOT / "apps/harmonyos-client/tests/run_mobile_workspace_arkts_test.py"
    workspace_rc = subprocess.call([sys.executable, str(workspace_test)])
    check(workspace_rc == 0, "run_mobile_workspace_arkts_test.py failed")

    print("all HarmonyOS Phase 5 regression checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
