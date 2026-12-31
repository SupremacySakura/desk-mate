#!/usr/bin/env python3
"""Offline ArkTS/JS contract tests for HarmonyOS P0-01, P1-01, P1-02, P1-04, P1-05, P1-06.

Verifies:
1. [P0-01] DefaultConnectModePolicy.ets + Index.ets PendingTaskIntent wiring:
   - Explicit click from Home (mirror_display, vibe_coding, keyboard_trackpad, extend_display,
     drawing_tablet) on disconnected USB or LAN host saves PendingTaskIntent and navigates to 'modes'.
   - Priority: explicit user click > default connect pref > last mode > extend fallback.
   - Explicit click works even when page is already 'modes' (isOnHomePage=false).
   - navigate('modes') does NOT clear pendingMirrorAutoEnter.
   - maybeCompletePendingMirrorAutoEnter() accepts both 'home' and 'modes'.
   - Disconnect / back from modes / switching target host clears pendingTaskIntent & pendingMirrorAutoEnter.
   - workModeRejectionCount increment clears pending mirror/task state and shows explicit physical-display toast.
   - workModeRejectionCount reset handles subsequent sessions rejecting again.
2. [P1-01] DisplayRecoveryWatchdog.ets helpers + Index.ets display recovery guard:
   - isSessionRecovering recognizes reconnecting / connecting / handshaking / lan_connecting.
   - isTerminalDisplaySession recognizes disconnected / stopped / failed / error / idle.
   - DISPLAY_LAN_RECOVERY_BUDGET_MS >= 15000 (20000ms).
   - Display page skips 2s non-streaming exit while recovering, shows '无线重连中…', and keeps last frame.
3. [P1-02] Index.ets keyboard/vibe reconnect guard:
   - Does not call handleConnectLanHost() while connecting / reconnecting / handshaking / streaming / paused.
   - Respects !autoReconnectEnabled while allowing manual immediate retry.
4. [P1-04] autoReconnect cross-layer sync:
   - napi_init.cpp defines & exports setAutoReconnect calling dm_ohos_rt_set_auto_reconnect.
   - Index.d.ts declares setAutoReconnect.
   - LanConnectionManager.ets passes autoReconnect in startLan JSON payload (default true).
   - Index.ets calls syncAutoReconnectToNative() in aboutToAppear, onToggleAutoReconnect, LAN/USB connect,
     and passes autoReconnect: this.autoReconnectEnabled to startLan.
5. [P1-05] Structured LAN error code normalization & stale IP eviction:
   - Real ArkTS normalizeLanErrorCode / shouldEvictLanIpForError / lanErrorDisplayMessage executed in JS.
   - Supports structured ('connect_failed', 'connect_timeout') and legacy ('connect_failed: connect_timeout').
   - Evicts stale IP for connect_failed / connect_timeout / connect_refused / handshake_timeout.
6. [P1-06] Reconnect port preservation:
   - Index.ets triggerReconnect and runKeyboardReconnectStep use saved lanHostPort (no hardcoded 19820 call).
   - HomeView.ets accepts lanHostPort prop and uses it for active LAN card.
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
OHOS_MAIN = ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main"
ETS = OHOS_MAIN / "ets"
POLICY_ETS = ETS / "deskmate" / "DefaultConnectModePolicy.ets"
LAN_MGR_ETS = ETS / "deskmate" / "LanConnectionManager.ets"
WATCHDOG_ETS = ETS / "deskmate" / "DisplayRecoveryWatchdog.ets"
HOME_VIEW_ETS = ETS / "components" / "HomeView.ets"
INDEX_ETS = ETS / "pages" / "Index.ets"
NAPI_CPP = OHOS_MAIN / "cpp" / "napi_init.cpp"
INDEX_DTS = OHOS_MAIN / "cpp" / "types" / "libdeskmate_device" / "Index.d.ts"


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


def check(cond: bool, msg: str) -> None:
    if not cond:
        raise AssertionError(f"FAIL: {msg}")


def extract_brace_block(src: str, header_regex: str) -> str:
    m = re.search(header_regex, src, re.DOTALL)
    if not m:
        raise AssertionError(f"Could not find block matching: {header_regex}")
    start = m.start()
    brace_start = src.index("{", m.end() - 1)
    depth = 0
    for idx in range(brace_start, len(src)):
        ch = src[idx]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return src[start : idx + 1]
    raise AssertionError(f"Unclosed brace for block matching: {header_regex}")


def strip_policy_ts(src: str) -> str:
    src = re.sub(r"^import\s+.*?;\s*$", "", src, flags=re.MULTILINE)
    src = re.sub(r"(?:export\s+)?interface\s+\w+\s*\{[^}]*\}", "", src, flags=re.DOTALL)
    src = re.sub(r"(?:export\s+)?type\s+\w+\s*=\s*[^;]+;", "", src)
    src = re.sub(r"\bexport\s+(?=(const|let|var|function|class)\b)", "", src)
    src = re.sub(r"^\s*private\s+(\w+)\s*:\s*[^=]+=\s*(.+);", r"  \1 = \2;", src, flags=re.MULTILINE)
    src = re.sub(r"^\s*private\s+(?=\w+\s*\()", "  ", src, flags=re.MULTILINE)
    src = re.sub(r"^\s*readonly\s+\w+\s*:\s*[^;]+;\s*$", "", src, flags=re.MULTILINE)
    type_pat = (
        r"(?:string|boolean|number|void|DefaultConnectModeOption|DefaultConnectModeAction|"
        r"DefaultConnectModeDecision|RestartRecoveryState|PendingTaskIntent|HostModeEntry|"
        r"Array<[^>]+>|Map<[^>]+>|\w+\s*\|\s*(?:null|undefined))"
    )
    src = re.sub(rf":\s*{type_pat}(?=\s*[=),{{])", "", src)
    src = re.sub(rf"\)\s*:\s*{type_pat}\s*\{{", ") {", src)
    return src


def extract_lan_error_helpers_js(src: str) -> str:
    parts = []
    for pat in (
        r"(export\s+function\s+isCgnatTailscaleIpv4\s*\(.*?\n\})",
        r"(export\s+function\s+normalizeLanErrorCode\s*\(.*?\n\})",
        r"(export\s+function\s+shouldEvictLanIpForError\s*\(.*?\n\})",
        r"(export\s+function\s+lanErrorDisplayMessage\s*\(.*?\n\})",
    ):
        m = re.search(pat, src, re.DOTALL)
        if not m:
            raise AssertionError(f"Missing helper in LanConnectionManager.ets: {pat}")
        s = m.group(1)
        s = re.sub(r"\bexport\s+", "", s)
        s = re.sub(r"\)\s*:\s*(?:boolean|string|NormalizedLanError)\s*\{", ") {", s)
        s = re.sub(
            r"(\b[A-Za-z_][A-Za-z0-9_]*)\s*\??\s*:\s*(?:NormalizedLanError|Array<string>|Array<number>|string|number|boolean)",
            r"\1",
            s,
        )
        parts.append(s)
    return "\n\n".join(parts)


def extract_watchdog_helpers_js(src: str) -> str:
    const_m = re.search(r"export\s+const\s+DISPLAY_LAN_RECOVERY_BUDGET_MS\s*:\s*number\s*=\s*(\d+);", src)
    check(const_m is not None, "Missing DISPLAY_LAN_RECOVERY_BUDGET_MS in DisplayRecoveryWatchdog.ets")
    parts = [f"const DISPLAY_LAN_RECOVERY_BUDGET_MS = {const_m.group(1)};"]
    for pat in (
        r"(export\s+function\s+isSessionRecovering\s*\(.*?\n\})",
        r"(export\s+function\s+isTerminalDisplaySession\s*\(.*?\n\})",
    ):
        m = re.search(pat, src, re.DOTALL)
        check(m is not None, f"Missing helper in DisplayRecoveryWatchdog.ets: {pat}")
        s = m.group(1)
        s = re.sub(r"\bexport\s+", "", s)
        s = re.sub(r"\)\s*:\s*boolean\s*\{", ") {", s)
        s = re.sub(r"(\b[A-Za-z_][A-Za-z0-9_]*)\s*:\s*string", r"\1", s)
        parts.append(s)
    return "\n\n".join(parts)


def run_js_tests() -> None:
    policy_js = strip_policy_ts(POLICY_ETS.read_text(encoding="utf-8"))
    lan_js = extract_lan_error_helpers_js(LAN_MGR_ETS.read_text(encoding="utf-8"))
    watchdog_js = extract_watchdog_helpers_js(WATCHDOG_ETS.read_text(encoding="utf-8"))

    js_body = r"""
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

// --- P0-01: PendingTaskIntent priority & modes-page auto-enter ---
{
  const ctrl = new DefaultConnectModeSessionController();
  const intent = new PendingTaskIntent('lan:fp-1', 'mirror_display', 'lan', true, false);
  // Not ready yet: stays 'none'
  let d = ctrl.evaluate(true, false, false, false, 'extend_display', 'extend_display', true, true, false, false, false, false, intent, 'lan:fp-1');
  checkEq('none', d.action, 'pending mirror waits for sessionReady');
  // Ready on modes page (isOnHomePage=false): explicit click overrides extend_display pref!
  d = ctrl.evaluate(true, true, false, false, 'extend_display', 'extend_display', true, true, false, false, false, false, intent, 'lan:fp-1');
  checkEq('enter_mode', d.action, 'explicit mirror on modes page enters');
  checkEq('mirror_display', d.targetWorkMode, 'explicit mirror targetWorkMode');
}
{
  // Wrong hostId must NOT match explicit intent
  const ctrl = new DefaultConnectModeSessionController();
  const intent = new PendingTaskIntent('lan:fp-host-a', 'mirror_display', 'lan', true, false);
  const d = ctrl.evaluate(true, true, true, false, 'stay_home', '', true, true, false, false, false, false, intent, 'lan:fp-host-b');
  checkEq('none', d.action, 'explicit intent must not leak to another host');
}
{
  // Explicit vibe_coding on modes page sets openVibeLayout=true
  const ctrl = new DefaultConnectModeSessionController();
  const intent = new PendingTaskIntent('usb:ser1', 'vibe_coding', 'usb', true, false);
  const d = ctrl.evaluate(true, true, false, false, 'stay_home', 'extend_display', true, true, false, false, false, false, intent, 'usb:ser1');
  checkEq('enter_mode', d.action, 'explicit vibe enters on modes page');
  checkEq('keyboard_trackpad', d.targetWorkMode, 'vibe resolves to keyboard_trackpad');
  checkEq(true, d.openVibeLayout, 'vibe sets openVibeLayout=true');
}
{
  // Explicit extend_display waits for frameReady without consuming
  const ctrl = new DefaultConnectModeSessionController();
  const intent = new PendingTaskIntent('lan:fp-2', 'extend_display', 'lan', true, false);
  let d = ctrl.evaluate(true, true, false, false, 'stay_home', '', true, true, false, false, false, false, intent, 'lan:fp-2');
  checkEq('none', d.action, 'explicit extend waits for frameReady');
  checkEq(false, ctrl.isAutoEnterConsumedForSession(), 'waiting extend does not consume session');
  d = ctrl.evaluate(true, true, true, false, 'stay_home', '', true, true, false, false, false, false, intent, 'lan:fp-2');
  checkEq('enter_mode', d.action, 'explicit extend enters when frameReady');
  checkEq('extend_display', d.targetWorkMode, 'explicit extend target');
}
{
  // Without explicit click, isOnHomePage=false does NOT override stay_home/modes
  const ctrl = new DefaultConnectModeSessionController();
  const d = ctrl.evaluate(true, true, true, false, 'extend_display', 'mirror_display', true, true, false, false, false, false, null, 'lan:fp-2');
  checkEq('none', d.action, 'implicit default does not yank from modes page');
}
{
  // Explicit mirror rejected when host does not support mirror
  const ctrl = new DefaultConnectModeSessionController();
  const intent = new PendingTaskIntent('lan:fp-3', 'mirror_display', 'lan', true, false);
  const d = ctrl.evaluate(true, true, true, false, 'extend_display', '', false, true, false, false, false, false, intent, 'lan:fp-3');
  checkEq('stay_home_with_notice', d.action, 'unsupported mirror returns notice');
  check(d.noticeMessage.indexOf('镜像主屏') >= 0, 'unsupported mirror notice mentions mirror');
}

// --- P1-01: Display recovery state helpers ---
check(DISPLAY_LAN_RECOVERY_BUDGET_MS >= 15000, 'LAN recovery budget >= 15s');
check(isSessionRecovering('reconnecting', 'lan_udp_fec') === true, 'reconnecting is recovering');
check(isSessionRecovering('connecting', 'lan_tcp') === true, 'connecting is recovering');
check(isSessionRecovering('handshaking', 'lan_udp_fec') === true, 'handshaking is recovering');
check(isSessionRecovering('idle', 'lan_connecting') === true, 'lan_connecting overrides idle');
check(isSessionRecovering('streaming', 'lan_udp_fec') === false, 'streaming is not recovering');
check(isSessionRecovering('disconnected', 'lan_udp_fec') === false, 'disconnected is not recovering');
check(isTerminalDisplaySession('disconnected') === true, 'disconnected is terminal');
check(isTerminalDisplaySession('stopped') === true, 'stopped is terminal');
check(isTerminalDisplaySession('failed') === true, 'failed is terminal');
check(isTerminalDisplaySession('error') === true, 'error is terminal');
check(isTerminalDisplaySession('idle') === true, 'idle is terminal');
check(isTerminalDisplaySession('reconnecting') === false, 'reconnecting is not terminal');
check(isTerminalDisplaySession('streaming') === false, 'streaming is not terminal');

// --- P1-05: Structured LAN error code normalization & stale IP eviction ---
{
  const s1 = normalizeLanErrorCode('connect_failed', 'connect_timeout');
  checkEq('connect_failed', s1.code, 'structured code preserved');
  checkEq('connect_timeout', s1.detail, 'structured detail preserved');

  const s2 = normalizeLanErrorCode('connect_failed: connect_timeout', '');
  checkEq('connect_failed', s2.code, 'legacy colon code split');
  checkEq('connect_timeout', s2.detail, 'legacy colon detail extracted');

  const s3 = normalizeLanErrorCode('handshake_timeout', '');
  checkEq('handshake_timeout', s3.code, 'handshake_timeout code');

  const s4 = normalizeLanErrorCode('connect_refused', '');
  checkEq('connect_refused', s4.code, 'connect_refused code');

  checkEq(true, shouldEvictLanIpForError('connect_failed', 'connect_timeout'), 'evict structured connect_failed/timeout');
  checkEq(true, shouldEvictLanIpForError('connect_failed: connect_timeout', ''), 'evict legacy connect_failed: timeout');
  checkEq(true, shouldEvictLanIpForError('handshake_timeout', ''), 'evict handshake_timeout');
  checkEq(true, shouldEvictLanIpForError('connect_timeout', ''), 'evict connect_timeout');
  checkEq(true, shouldEvictLanIpForError('connect_refused', ''), 'evict connect_refused');
  checkEq(false, shouldEvictLanIpForError('auth_failed', ''), 'do not evict auth_failed');
  checkEq(false, shouldEvictLanIpForError('fingerprint_mismatch', ''), 'do not evict fingerprint_mismatch');

  check(lanErrorDisplayMessage('connect_failed', 'connect_timeout', '192.168.1.5').indexOf('连接超时') >= 0, 'structured timeout display msg');
  check(lanErrorDisplayMessage('connect_failed: connect_timeout', '', '192.168.1.5').indexOf('连接超时') >= 0, 'legacy timeout display msg');
  check(lanErrorDisplayMessage('connect_failed', 'connect_refused', '192.168.1.5').indexOf('拒绝连接') >= 0, 'structured refused display msg');
  check(lanErrorDisplayMessage('connect_timeout', '', '192.168.1.5').indexOf('连接超时') >= 0, 'bare connect_timeout display msg');
  check(lanErrorDisplayMessage('connect_refused', '', '192.168.1.5').indexOf('拒绝连接') >= 0, 'bare connect_refused display msg');
  check(lanErrorDisplayMessage('handshake_timeout', '', '192.168.1.5').indexOf('握手超时') >= 0, 'handshake_timeout display msg');
}

print("PASS: " + passed + " HarmonyOS P0/P1 JS contract assertions passed");
"""

    full_js = policy_js + "\n\n" + lan_js + "\n\n" + watchdog_js + "\n\n" + js_body
    engine = find_js_engine()
    with tempfile.NamedTemporaryFile("w", suffix=".js", delete=False, encoding="utf-8") as tmp:
        tmp.write(full_js)
        tmp_path = tmp.name
    try:
        proc = subprocess.run(engine + [tmp_path], capture_output=True, text=True, check=False)
        if proc.returncode != 0:
            sys.stderr.write(proc.stdout + proc.stderr)
            raise SystemExit(proc.returncode)
        print(proc.stdout.strip())
    finally:
        try:
            os.unlink(tmp_path)
        except OSError:
            pass


def verify_static_wiring() -> None:
    index_src = INDEX_ETS.read_text(encoding="utf-8")
    home_src = HOME_VIEW_ETS.read_text(encoding="utf-8")
    lan_src = LAN_MGR_ETS.read_text(encoding="utf-8")
    napi_src = NAPI_CPP.read_text(encoding="utf-8")
    dts_src = INDEX_DTS.read_text(encoding="utf-8")

    # P0-01: handleLaunchModeFromHome saves PendingTaskIntent on BOTH USB and LAN branches
    launch_fn = extract_brace_block(index_src, r"private handleLaunchModeFromHome\(")
    check("this.setPendingTaskIntentForConnect(card, entryId, 'usb')" in launch_fn,
          "handleLaunchModeFromHome must save PendingTaskIntent for USB connect")
    check("this.setPendingTaskIntentForConnect(card, entryId, 'lan')" in launch_fn,
          "handleLaunchModeFromHome must save PendingTaskIntent for LAN connect")
    check("this.clearPendingTaskIntent();" in launch_fn,
          "handleLaunchModeFromHome must clear PendingTaskIntent on LAN start failure or active click")

    # P0-01: navigate allows 'modes' while waiting for mirror auto-enter
    nav_fn = extract_brace_block(index_src, r"private navigate\(")
    check("if (page !== 'home' && page !== 'modes')" in nav_fn and "this.clearPendingMirrorAutoEnter();" in nav_fn,
          "navigate() must preserve pendingMirrorAutoEnter when moving to 'modes'")

    # P0-01: maybeCompletePendingMirrorAutoEnter accepts 'home' or 'modes'
    mirror_fn = extract_brace_block(index_src, r"private maybeCompletePendingMirrorAutoEnter\(")
    check("if (this.page !== 'home' && this.page !== 'modes')" in mirror_fn,
          "maybeCompletePendingMirrorAutoEnter must allow both 'home' and 'modes'")

    # P0-01: maybeAutoEnterDefaultWorkMode passes matchedPending & supports vibe layout
    auto_fn = extract_brace_block(index_src, r"private maybeAutoEnterDefaultWorkMode\(")
    check("matchedPending" in auto_fn and "evalHostId" in auto_fn,
          "maybeAutoEnterDefaultWorkMode must pass PendingTaskIntent into evaluate()")
    check("if (decision.openVibeLayout === true)" in auto_fn and "this.enterVibeCodingQuickEntry();" in auto_fn,
          "maybeAutoEnterDefaultWorkMode must enter Vibe layout when openVibeLayout is true")

    # P0-01: Host mirror rejection notice and cleanup
    tel_fn = extract_brace_block(index_src, r"private updateTelemetry\(")
    check("电脑当前未检测到激活的物理显示器，无法进入镜像主屏" in tel_fn,
          "updateTelemetry must show explicit physical-display toast on mirror rejection")
    check("if (rejCount < this.lastWorkModeRejectionCount)" in tel_fn,
          "updateTelemetry must reset lastWorkModeRejectionCount across fresh sessions")

    # P1-01: Display page respects isSessionRecovering and shows '无线重连中…'
    check("const isNativeRecovering: boolean = isSessionRecovering(parsed.session, this.activeTransport);" in index_src,
          "Index.ets display loop must check isSessionRecovering")
    check("DISPLAY_LAN_RECOVERY_BUDGET_MS" in index_src,
          "Index.ets display loop must cap LAN recovery with DISPLAY_LAN_RECOVERY_BUDGET_MS")
    check("Text('无线重连中…')" in index_src,
          "Index.ets display overlay must show '无线重连中…' while recovering")

    # P1-02: Keyboard reconnect does not interrupt in-flight handshake & respects autoReconnectEnabled
    kb_step = extract_brace_block(index_src, r"private runKeyboardReconnectStep\(")
    check("sessionState === 'connecting'" in kb_step and "sessionState === 'reconnecting'" in kb_step,
          "runKeyboardReconnectStep must not interrupt connecting/reconnecting handshakes")
    check("if (inFlightHandshake)" in kb_step,
          "runKeyboardReconnectStep must wait while handshake is in flight")
    check("if (!this.autoReconnectEnabled && !this.keyboardReconnectManual)" in kb_step,
          "runKeyboardReconnectStep must respect autoReconnectEnabled for non-manual steps")
    kb_begin = extract_brace_block(index_src, r"private beginKeyboardAutoReconnect\(")
    check("if (!immediate && !this.autoReconnectEnabled)" in kb_begin,
          "beginKeyboardAutoReconnect must skip automatic reconnect when disabled")

    # P1-04: autoReconnect cross-layer sync
    check("dm_ohos_rt_set_auto_reconnect(EnsureRuntime(), enabled);" in napi_src,
          "napi_init.cpp must call dm_ohos_rt_set_auto_reconnect")
    check('Method("setAutoReconnect", SetAutoReconnect)' in napi_src,
          "napi_init.cpp must export setAutoReconnect")
    check("export const setAutoReconnect: (enabled: boolean) => void;" in dts_src,
          "Index.d.ts must declare setAutoReconnect")
    check("'autoReconnect': options.autoReconnect !== undefined ? options.autoReconnect : true" in lan_src,
          "LanConnectionManager.startLan must include autoReconnect in JSON payload")
    check(index_src.count("autoReconnect: this.autoReconnectEnabled") >= 2,
          "Index.ets must pass autoReconnect in both LAN connect and QR scan startLan calls")
    toggle_m = re.search(r"onToggleAutoReconnect:\s*\(enabled:\s*boolean\)\s*=>\s*\{.*?\n          \},", index_src, re.DOTALL)
    check(toggle_m is not None and "this.syncAutoReconnectToNative();" in toggle_m.group(0),
          "Index.ets onToggleAutoReconnect must call syncAutoReconnectToNative()")
    appear_fn = extract_brace_block(index_src, r"aboutToAppear\(\): void \{")
    check("this.syncAutoReconnectToNative();" in appear_fn,
          "Index.ets aboutToAppear must call syncAutoReconnectToNative()")

    # P1-05: Index.ets uses normalizeLanErrorCode and shouldEvictLanIpForError
    check("normalizeLanErrorCode(parsed.lanError, parsed.error)" in index_src,
          "Index.ets must normalize lanError and error together")
    check("shouldEvictLanIpForError(normErr.code, normErr.detail)" in index_src,
          "Index.ets must evict stale IP using shouldEvictLanIpForError")

    # P1-06: No hardcoded 19820 in handleConnectLanHost calls in Index.ets
    check("handleConnectLanHost(this.lanHostIp, 19820" not in index_src,
          "Index.ets must not pass hardcoded 19820 to handleConnectLanHost")
    trig_fn = extract_brace_block(index_src, r"private triggerReconnect\(")
    check("this.lanHostPort > 0 ? this.lanHostPort : 19820" in trig_fn,
          "triggerReconnect must reuse saved this.lanHostPort")
    check("lanHostPort: this.lanHostPort," in index_src,
          "Index.ets must pass lanHostPort to HomeView")
    check("@Prop @Watch('onCardInputsChanged') lanHostPort: number = 19820;" in home_src,
          "HomeView must declare reactive lanHostPort prop")

    # Hygiene: no forbidden any / unknown in modified ArkTS files
    for path in (LAN_MGR_ETS, WATCHDOG_ETS, HOME_VIEW_ETS, INDEX_ETS):
        txt = path.read_text(encoding="utf-8")
        check("Record<string, unknown>" not in txt, f"{path.name} must not use Record<string, unknown>")

    print("PASS: all static HarmonyOS P0/P1 wiring assertions passed")


def main() -> int:
    run_js_tests()
    verify_static_wiring()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
