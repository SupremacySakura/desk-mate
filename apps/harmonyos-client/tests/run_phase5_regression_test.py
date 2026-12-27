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

    # 5. OHAudio interrupt thread safety
    mic_hpp = read("apps/harmonyos-client/entry/src/main/cpp/mic_capturer.hpp")
    mic_cpp = read("apps/harmonyos-client/entry/src/main/cpp/mic_capturer.cpp")
    check("std::atomic<bool> reset_accum_{false};" in mic_hpp, "MicCapturer must define atomic reset_accum_")
    check("self->reset_accum_.store(true, std::memory_order_release);" in mic_cpp, "MicCapturer::OnInterruptEvent must signal reset_accum_")
    check("self->reset_accum_.exchange(false, std::memory_order_acq_rel)" in mic_cpp, "MicCapturer::OnReadData must consume reset_accum_")

    audio_cpp = read("apps/harmonyos-client/entry/src/main/cpp/audio_player.cpp")
    check("self->ring_buffer_.request_reset();" in audio_cpp, "AudioPlayer::OnInterruptEvent must call request_reset()")

    # 6. OHNativeWindow refcounted lease & decoder/wake_fd safety
    vdec_hpp = read("apps/harmonyos-client/entry/src/main/cpp/video_decoder.hpp")
    vdec_cpp = read("apps/harmonyos-client/entry/src/main/cpp/video_decoder.cpp")
    check("window_mutex_" in vdec_hpp and "leased_window_" in vdec_hpp, "VideoDecoder must track leased_window_ under window_mutex_")
    check("OH_NativeWindow_NativeObjectReference" in vdec_cpp and "OH_NativeWindow_NativeObjectUnreference" in vdec_cpp, "VideoDecoder must refcount OHNativeWindow")
    check("input_ready_.emplace_front(index, buffer);" in vdec_cpp, "VideoDecoder::PushOne must return unused input buffer slot")
    check("EnterWaitingForKeyframe" in vdec_cpp, "VideoDecoder::PushOne must re-enter waiting_for_keyframe on failed keyframe push")

    eng_hpp = read("apps/harmonyos-client/entry/src/main/cpp/device_engine.hpp")
    eng_cpp = read("apps/harmonyos-client/entry/src/main/cpp/device_engine.cpp")
    check("window_ref_mutex_" in eng_hpp, "DeviceEngine must serialize OHNativeWindow refcount ops")
    check("std::atomic<std::uint64_t> frames_received_{0};" in eng_hpp, "DeviceEngine::frames_received_ must be atomic")
    check("OH_NativeWindow_NativeObjectReference" in eng_cpp and "OH_NativeWindow_NativeObjectUnreference" in eng_cpp, "DeviceEngine must refcount OHNativeWindow")
    check("DeviceEngine::DeviceEngine()\n{\n    const int persistent_wake_fd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);" in eng_cpp, "DeviceEngine must create persistent wake_fd_ in constructor")
    check("decoder_stream_id_ = 0;" in eng_cpp, "DeviceEngine::EnsureDecoder must clear decoder_stream_id_ before reopening")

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
