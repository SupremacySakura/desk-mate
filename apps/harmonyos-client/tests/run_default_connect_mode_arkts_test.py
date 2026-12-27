#!/usr/bin/env python3
"""Unit test runner for real ArkTS DefaultConnectModePolicy.ets and DesktopDownload.ets.

Executes the transpiled TypeScript modules directly in a JS engine (node or jsc)
and verifies exact parity with Android's DesktopDownloadCard.java constants.
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
POLICY_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "deskmate"
    / "DefaultConnectModePolicy.ets"
)
DOWNLOAD_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "deskmate"
    / "DesktopDownload.ets"
)
ANDROID_DOWNLOAD_JAVA = (
    ROOT
    / "apps"
    / "android-client"
    / "app"
    / "src"
    / "main"
    / "java"
    / "dev"
    / "deskmate"
    / "client"
    / "DesktopDownloadCard.java"
)


def find_js_engine() -> list[str]:
    node = shutil.which("node")
    if node:
        return [node]
    jsc = "/System/Library/Frameworks/JavaScriptCore.framework/Versions/A/Helpers/jsc"
    if os.path.exists(jsc):
        return [jsc]
    jsc_path = shutil.which("jsc")
    if jsc_path:
        return [jsc_path]
    raise RuntimeError("No JS engine found (install node or use macOS jsc)")


def transpile_ets_to_js(src: str) -> str:
    # Remove imports and HarmonyOS-only async pasteboard helper.
    src = re.sub(r"^import\s+.*?;\s*$", "", src, flags=re.MULTILINE)
    src = re.sub(
        r"export\s+async\s+function\s+copyDesktopDownloadUrl\s*\([^)]*\)\s*:\s*Promise<boolean>\s*\{.*?\n\}",
        "",
        src,
        flags=re.DOTALL,
    )
    # Remove interface and type declarations.
    src = re.sub(r"(?:export\s+)?interface\s+\w+\s*\{[^}]*\}", "", src, flags=re.DOTALL)
    src = re.sub(r"(?:export\s+)?type\s+\w+\s*=\s*[^;]+;", "", src)
    # Strip export keyword.
    src = re.sub(r"\bexport\s+(?=(const|let|var|function|class)\b)", "", src)
    # Strip class field/method modifiers (`readonly`, `private`) and type annotations.
    src = re.sub(r"^\s*private\s+(\w+)\s*:\s*[^=]+=\s*(.+);", r"  \1 = \2;", src, flags=re.MULTILINE)
    src = re.sub(r"^\s*private\s+(?=\w+\s*\()", "  ", src, flags=re.MULTILINE)
    src = re.sub(r"^\s*readonly\s+\w+\s*:\s*[^;]+;\s*$", "", src, flags=re.MULTILINE)
    # Strip parameter/variable type annotations.
    type_pat = (
        r"(?:string|boolean|number|void|DefaultConnectModeOption|DefaultConnectModeAction|"
        r"DefaultConnectModeDecision|RestartRecoveryState|PendingTaskIntent|HostModeEntry|"
        r"DesktopDownloadUrlItem|QrPurpose|ScanFallbackReason|ScanFallbackGuidance|"
        r"Array<[^>]+>|Map<[^>]+>|\w+\s*\|\s*(?:null|undefined))"
    )
    src = re.sub(rf":\s*{type_pat}(?=\s*[=),{{])", "", src)
    # Strip function return type annotations `): Type {`.
    src = re.sub(rf"\)\s*:\s*{type_pat}\s*\{{", ") {", src)
    return src


JS_TESTS = r"""
if (typeof print === "undefined") { var print = console.log; }
var passed = 0;
function check(cond, msg) {
  if (!cond) { throw new Error("FAIL: " + msg); }
  passed++;
}
function checkEq(expected, actual, msg) {
  if (expected !== actual) {
    throw new Error("FAIL: " + msg + " (expected=" + JSON.stringify(expected) + ", actual=" + JSON.stringify(actual) + ")");
  }
  passed++;
}

// 1. Legacy 'last_used' migration & Vibe alias semantics
checkEq(DEFAULT_CONNECT_MODE_RESTORE_LAST, normalizeDefaultConnectModePreference('last_used'), 'last_used migrates');
checkEq(DEFAULT_CONNECT_MODE_INPUT_SHARE, normalizeDefaultConnectModePreference('input_share'), 'input_share pref normalized');
check(isVibeCodingAlias('vibe_coding'), 'vibe_coding recognized as alias');
check(!isWorkMode('vibe_coding'), 'vibe_coding is NOT a 6th work mode');
check(isWorkMode('input_share'), 'input_share IS a work mode');
checkEq('keyboard_trackpad', normalizeLastWorkMode('vibe_coding'), 'vibe_coding resolves to keyboard_trackpad');
checkEq('键鼠共享', defaultConnectModeWorkModeTitle('input_share'), 'input_share title');

// 2. PerHostModeMemory isolation by hostId & failed attempt protection
const mem = new PerHostModeMemory();
mem.setHostDefaultPreference('host-uuid-alpha', DEFAULT_CONNECT_MODE_EXTEND_DISPLAY);
mem.setHostDefaultPreference('host-uuid-beta', DEFAULT_CONNECT_MODE_MIRROR_DISPLAY);
checkEq(DEFAULT_CONNECT_MODE_EXTEND_DISPLAY, mem.getHostDefaultPreference('host-uuid-alpha', DEFAULT_CONNECT_MODE_STAY_HOME), 'hostA pref');
checkEq(DEFAULT_CONNECT_MODE_MIRROR_DISPLAY, mem.getHostDefaultPreference('host-uuid-beta', DEFAULT_CONNECT_MODE_STAY_HOME), 'hostB pref');
checkEq(DEFAULT_CONNECT_MODE_STAY_HOME, mem.getHostDefaultPreference('unknown', DEFAULT_CONNECT_MODE_STAY_HOME), 'unknown host fallback');
check(!mem.recordModeOutcome('   ', DEFAULT_CONNECT_MODE_EXTEND_DISPLAY, true), 'blank hostId rejected');
checkEq(2, mem.size(), 'blank hostId does not create entry');

check(mem.recordModeOutcome('host-uuid-alpha', DEFAULT_CONNECT_MODE_EXTEND_DISPLAY, true), 'hostA succeeded extend');
check(mem.recordModeOutcome('host-uuid-beta', DEFAULT_CONNECT_MODE_VIBE_CODING, true), 'hostB succeeded vibe');
checkEq(DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD, mem.getLastSuccessfulWorkMode('host-uuid-beta'), 'hostB vibe stored as keyboard');
check(mem.wasLastModeVibeLayout('host-uuid-beta'), 'hostB vibe flag set');

check(!mem.recordModeOutcome('host-uuid-alpha', DEFAULT_CONNECT_MODE_MIRROR_DISPLAY, false), 'failed attempt ignored hostA');
checkEq(DEFAULT_CONNECT_MODE_EXTEND_DISPLAY, mem.getLastSuccessfulWorkMode('host-uuid-alpha'), 'hostA preserved');
check(!mem.recordModeOutcome('host-uuid-beta', DEFAULT_CONNECT_MODE_DRAWING_TABLET, false), 'failed attempt ignored hostB');
check(mem.wasLastModeVibeLayout('host-uuid-beta'), 'hostB vibe flag preserved');

check(mem.removeHost('host-uuid-alpha'), 'removeHost alpha');
checkEq('', mem.getLastSuccessfulWorkMode('host-uuid-alpha'), 'alpha cleared');
checkEq(DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD, mem.getLastSuccessfulWorkMode('host-uuid-beta'), 'beta unaffected');

// 3. Explicit user click overrides stay_home / restore_last (pending & connected)
const pendingCtrl = new DefaultConnectModeSessionController();
const mirrorClick = new PendingTaskIntent('host-alpha', DEFAULT_CONNECT_MODE_MIRROR_DISPLAY, 'usb_rndis', true, false);
const dPending = pendingCtrl.evaluate(true, false, false, true, DEFAULT_CONNECT_MODE_STAY_HOME, DEFAULT_CONNECT_MODE_EXTEND_DISPLAY, true, true, false, false, false, false, mirrorClick, 'host-alpha');
checkEq('none', dPending.action, 'pending click waits for sessionReady');
check(!pendingCtrl.isAutoEnterConsumedForSession(), 'pending click not dropped');
const dReady = pendingCtrl.evaluate(true, true, false, true, DEFAULT_CONNECT_MODE_STAY_HOME, DEFAULT_CONNECT_MODE_EXTEND_DISPLAY, true, true, false, false, false, false, mirrorClick, 'host-alpha');
checkEq('enter_mode', dReady.action, 'pending click enters once ready');
checkEq(DEFAULT_CONNECT_MODE_MIRROR_DISPLAY, dReady.targetWorkMode, 'pending click enters exact mode');

const connectedCtrl = new DefaultConnectModeSessionController();
connectedCtrl.evaluate(true, true, true, true, DEFAULT_CONNECT_MODE_STAY_HOME, DEFAULT_CONNECT_MODE_EXTEND_DISPLAY, true, true, false);
check(connectedCtrl.isAutoEnterConsumedForSession(), 'stay_home consumed');
const vibeClick = new PendingTaskIntent('host-alpha', DEFAULT_CONNECT_MODE_VIBE_CODING, 'auto', true, false);
const dVibe = connectedCtrl.evaluate(true, true, false, true, DEFAULT_CONNECT_MODE_RESTORE_LAST, DEFAULT_CONNECT_MODE_EXTEND_DISPLAY, true, true, false, false, false, false, vibeClick, 'host-alpha');
checkEq('enter_mode', dVibe.action, 'explicit vibe click overrides consumed session');
checkEq(DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD, dVibe.targetWorkMode, 'explicit vibe enters keyboard');
check(dVibe.openVibeLayout === true, 'explicit vibe opens vibe layout');
check(dVibe.resumeRecording === false, 'vibe never auto-records');
check(dVibe.resumePttLock === false, 'vibe never auto-locks PTT');
check(dVibe.resumePendingSend === false, 'vibe never auto-sends');

// Cross-host isolation for pending intent
const otherHostCtrl = new DefaultConnectModeSessionController();
const dLeak = otherHostCtrl.evaluate(true, true, true, true, DEFAULT_CONNECT_MODE_STAY_HOME, '', true, true, false, false, false, false, mirrorClick, 'host-beta');
checkEq('none', dLeak.action, 'intent does not leak to other host');

// 4. Vibe Coding restore_last never auto-starts mic recording / PTT lock / unsent send
const vibeRestoreCtrl = new DefaultConnectModeSessionController();
const dVibeRestore = vibeRestoreCtrl.evaluate(true, true, false, true, DEFAULT_CONNECT_MODE_RESTORE_LAST, DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD, true, true, false, false, false, true, null, 'host-1');
checkEq('enter_mode', dVibeRestore.action, 'vibe restore enters mode');
checkEq(DEFAULT_CONNECT_MODE_KEYBOARD_TRACKPAD, dVibeRestore.targetWorkMode, 'vibe restore targets keyboard');
check(dVibeRestore.openVibeLayout === true, 'vibe restore sets openVibeLayout');
check(dVibeRestore.resumeRecording === false, 'vibe restore resumeRecording false');
check(dVibeRestore.resumePttLock === false, 'vibe restore resumePttLock false');
check(dVibeRestore.resumePendingSend === false, 'vibe restore resumePendingSend false');

// 5. MODE_INPUT_SHARE never auto-enters without consent + verified AOA HID + explicit click
const shareUnauthCtrl = new DefaultConnectModeSessionController();
const dShareUnauth = shareUnauthCtrl.evaluate(true, true, false, true, DEFAULT_CONNECT_MODE_RESTORE_LAST, DEFAULT_CONNECT_MODE_INPUT_SHARE, true, true, false, false, false, false, null, 'host-1');
checkEq('stay_home_with_notice', dShareUnauth.action, 'input_share unauth stays home');
checkEq(DEFAULT_CONNECT_NOTICE_INPUT_SHARE_REQUIRES_CONSENT, dShareUnauth.noticeMessage, 'input_share notice');

const shareAutoCtrl = new DefaultConnectModeSessionController();
const dShareAuto = shareAutoCtrl.evaluate(true, true, false, true, DEFAULT_CONNECT_MODE_RESTORE_LAST, DEFAULT_CONNECT_MODE_INPUT_SHARE, true, true, false, true, true, false, null, 'host-1');
checkEq('stay_home_with_notice', dShareAuto.action, 'input_share never auto-enters even with cached consent');

const shareExplicit = new PendingTaskIntent('host-1', DEFAULT_CONNECT_MODE_INPUT_SHARE, 'usb_aoa', true, false);
const shareUnverifiedCtrl = new DefaultConnectModeSessionController();
const dShareUnverified = shareUnverifiedCtrl.evaluate(true, true, false, true, DEFAULT_CONNECT_MODE_STAY_HOME, '', true, true, false, true, false, false, shareExplicit, 'host-1');
checkEq('stay_home_with_notice', dShareUnverified.action, 'input_share unverified stays home');

const shareOkCtrl = new DefaultConnectModeSessionController();
const dShareOk = shareOkCtrl.evaluate(true, true, false, true, DEFAULT_CONNECT_MODE_STAY_HOME, '', true, true, false, true, true, false, shareExplicit, 'host-1');
checkEq('enter_mode', dShareOk.action, 'explicit consented verified input_share enters');
checkEq(DEFAULT_CONNECT_MODE_INPUT_SHARE, dShareOk.targetWorkMode, 'target input_share');

// 6. Restart recovery never auto-resumes sensitive input or active Vibe
const shareBeforeRestart = new PendingTaskIntent('host-1', DEFAULT_CONNECT_MODE_INPUT_SHARE, 'usb_aoa', true, true);
const shareRec = shareBeforeRestart.consumeAfterRestart();
check(shareRec.reviewRequired === true, 'input_share restart reviewRequired');
check(shareRec.autoEnterAllowed === false, 'input_share restart autoEnterAllowed false');
check(shareRec.pendingIntent.explicitUserClick === false, 'input_share restart strips explicitUserClick');
checkEq(DEFAULT_CONNECT_NOTICE_INPUT_SHARE_RESTART_REVIEW, shareRec.noticeMessage, 'input_share restart notice');

const restartCtrl = new DefaultConnectModeSessionController();
const dRestart = restartCtrl.evaluate(true, true, false, true, DEFAULT_CONNECT_MODE_STAY_HOME, '', true, true, false, true, true, false, shareBeforeRestart, 'host-1');
checkEq('stay_home_with_notice', dRestart.action, 'evaluate blocks pre-restart input_share');
check(dRestart.requiresReview === true, 'evaluate marks reviewRequired');

const vibeBeforeRestart = new PendingTaskIntent('host-1', DEFAULT_CONNECT_MODE_VIBE_CODING, 'auto', true, false).markCreatedBeforeRestart();
const vibeRec = vibeBeforeRestart.consumeAfterRestart();
check(vibeRec.reviewRequired === true, 'vibe restart reviewRequired');
check(vibeRec.autoEnterAllowed === false, 'vibe restart autoEnterAllowed false');
check(vibeRec.openVibeLayout === true, 'vibe restart keeps layout');
check(vibeRec.resumeRecording === false, 'vibe restart resumeRecording false');
check(vibeRec.resumePttLock === false, 'vibe restart resumePttLock false');
check(vibeRec.resumePendingSend === false, 'vibe restart resumePendingSend false');

// 7. Tablet vs Phone first-time recommendations
checkEq(DEFAULT_CONNECT_MODE_EXTEND_DISPLAY, recommendedQuickAction(false, ''), 'tablet recommends extend_display');
checkEq('扩展副屏', recommendedQuickActionTitle(false, ''), 'tablet recommendation title');
checkEq(DEFAULT_CONNECT_MODE_MIRROR_DISPLAY, recommendedQuickAction(false, DEFAULT_CONNECT_MODE_MIRROR_DISPLAY), 'tablet recommends last mode');
checkEq('', recommendedQuickAction(true, ''), 'phone explicit selection');
checkEq('', recommendedQuickActionTitle(true, ''), 'phone empty recommendation title');

// 8. T14 DesktopDownload constants & pure helpers
checkEq('电脑还没安装？', DESKTOP_DOWNLOAD_ENTRY_PROMPT, 'entry prompt');
check(isOfficialDesktopDownloadUrl(DESKTOP_DOWNLOAD_OFFICIAL_URL), 'official URL accepted');
check(isOfficialDesktopDownloadUrl(DESKTOP_DOWNLOAD_RELEASES_URL), 'releases URL accepted');
check(!isOfficialDesktopDownloadUrl('https://evil.example.com'), 'non-official URL rejected');
checkEq('用系统相机打开下载页', qrPurposeHint('download'), 'download QR hint');
checkEq('用桌伴扫码连接这台电脑', qrPurposeHint('pairing'), 'pairing QR hint');
const denied = scanFallbackGuidance('permission_denied');
check(denied.suggestPinPairing && denied.suggestManualIp && !denied.retryPermissionAutomatically, 'denied guidance');
const cancelled = scanFallbackGuidance('cancelled');
check(cancelled.suggestPinPairing && cancelled.suggestManualIp && !cancelled.retryPermissionAutomatically, 'cancelled guidance');
const offlineSummary = desktopInstallGuideSummary(true);
check(offlineSummary.indexOf('电脑还没安装？') >= 0 && offlineSummary.indexOf('USB') >= 0 && offlineSummary.indexOf('无需联网') >= 0, 'offline summary');

print('HarmonyOS DefaultConnectModePolicy/DesktopDownload ArkTS test: ' + passed + ' assertions passed');
"""


def check_android_harmony_download_parity() -> None:
    java_src = ANDROID_DOWNLOAD_JAVA.read_text(encoding="utf-8")
    ets_src = DOWNLOAD_ETS.read_text(encoding="utf-8")
    required_literals = [
        "电脑还没安装？",
        "https://supremacysakura.github.io/desk-mate/",
        "https://github.com/SupremacySakura/desk-mate/releases",
        "复制下载链接",
        "用系统相机打开下载页",
        "用桌伴扫码连接这台电脑",
        "未授予相机权限，已停止重复请求。请改用 6 位配对码或手动输入电脑 IP 连接。",
        "已取消扫码，请改用 6 位配对码或手动输入电脑 IP 连接。",
        "离线环境可使用已提前下载的桌面端安装包完成安装，再用 USB 数据线直连，无需联网即可使用。",
    ]
    for lit in required_literals:
        if lit not in java_src:
            raise AssertionError(f"Android DesktopDownloadCard.java missing literal: {lit}")
        if lit not in ets_src:
            raise AssertionError(f"HarmonyOS DesktopDownload.ets missing literal: {lit}")


def main() -> int:
    check_android_harmony_download_parity()
    policy_js = transpile_ets_to_js(POLICY_ETS.read_text(encoding="utf-8"))
    download_js = transpile_ets_to_js(DOWNLOAD_ETS.read_text(encoding="utf-8"))
    full_js = policy_js + "\n" + download_js + "\n" + JS_TESTS
    engine = find_js_engine()
    with tempfile.NamedTemporaryFile(mode="w", suffix=".js", encoding="utf-8", delete=False) as tf:
        tf.write(full_js)
        temp_path = tf.name
    try:
        proc = subprocess.run(engine + [temp_path], capture_output=True, text=True, check=False)
        if proc.stdout:
            print(proc.stdout, end="")
        if proc.stderr:
            print(proc.stderr, end="", file=sys.stderr)
        return proc.returncode
    finally:
        try:
            os.unlink(temp_path)
        except OSError:
            pass


if __name__ == "__main__":
    raise SystemExit(main())
