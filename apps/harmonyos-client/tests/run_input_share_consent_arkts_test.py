#!/usr/bin/env python3
"""Unit test runner for real ArkTS InputShareConsentState.ets.

Transpiles the pure ArkTS module directly to JS, runs H02-H04 assertions in
node or jsc, and verifies exact constant/enum parity with Android's
InputShareConsentState.java.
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
CONSENT_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "deskmate"
    / "InputShareConsentState.ets"
)
ANDROID_CONSENT_JAVA = (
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
    / "InputShareConsentState.java"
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


def _convert_enum(match: re.Match[str]) -> str:
    name = match.group(1)
    body = match.group(2)
    entries: list[str] = []
    for raw_line in body.splitlines():
        line = raw_line.strip().rstrip(",")
        if not line or line.startswith("//"):
            continue
        m = re.match(r"^(\w+)\s*=\s*(.+)$", line)
        if m:
            entries.append(f"  {m.group(1)}: {m.group(2)}")
    return f"const {name} = Object.freeze({{\n" + ",\n".join(entries) + "\n});"


def transpile_ets_to_js(src: str) -> str:
    # Convert exported string enums to frozen objects.
    src = re.sub(
        r"export\s+enum\s+(\w+)\s*\{([^}]*)\}",
        _convert_enum,
        src,
        flags=re.DOTALL,
    )
    # Strip export keyword.
    src = re.sub(r"\bexport\s+(?=(const|let|var|function|class)\b)", "", src)
    # Strip class field `private name: Type = expr;` or `private name: Type;`.
    src = re.sub(
        r"^\s*private\s+(\w+)\s*:\s*[^=;]+=\s*(.+);",
        r"  \1 = \2;",
        src,
        flags=re.MULTILINE,
    )
    src = re.sub(
        r"^\s*private\s+(\w+)\s*:\s*[^=;]+;\s*$",
        r"  \1;",
        src,
        flags=re.MULTILINE,
    )
    # Strip private method keyword.
    src = re.sub(r"^\s*private\s+(?=\w+\s*\()", "  ", src, flags=re.MULTILINE)
    # Strip parameter/variable type annotations.
    type_pat = (
        r"(?:string|boolean|number|void|Phase|ConsentChoice|StopReason|"
        r"TrustedHostAllowList|InputShareConsentController|"
        r"Map<[^>]+>|string\s*\|\s*undefined)"
    )
    src = re.sub(rf":\s*{type_pat}(?=\s*[=),{{;])", "", src)
    # Strip method/function return type annotations `): Type {`.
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

// 1. Exact PRD 5.2 labels & default
checkEq('允许此电脑使用键盘和鼠标操控本设备上的第三方应用', SCOPE_EXPLANATION, 'scope explanation');
checkEq('退到后台仍可通过常驻状态栏或桌伴随时停止，也可在电脑端按紧急快捷键取回', STOP_EXPLANATION, 'stop explanation');
checkEq('仅本次允许', choiceLabel(ConsentChoice.ALLOW_ONCE), 'allow once label');
checkEq('始终允许这台电脑', choiceLabel(ConsentChoice.ALLOW_ALWAYS), 'allow always label');
checkEq('拒绝控制', choiceLabel(ConsentChoice.DENY), 'deny label');
checkEq('已就绪，按快捷键控制此平板', STATUS_STANDBY_READY, 'standby label');
checkEq('正在被电脑控制 · 点击停止', STATUS_ACTIVELY_CONTROLLING, 'active label');
checkEq('停止键鼠共享', STOP_BUTTON_LABEL, 'stop button label');
checkEq(ConsentChoice.ALLOW_ONCE, DEFAULT_PROMPT_CHOICE, 'default choice is ALLOW_ONCE');

// 2. Unverified combination blocked honestly while preserving 4 modes
const unverified = new InputShareConsentController();
checkEq(Phase.UNSUPPORTED_COMBINATION, unverified.requestEntry('MacBook Pro', 'sha256:host-alpha', true, false, 10, 1000), 'unverified phase');
checkEq(StopReason.HOST_UNVERIFIED_COMBINATION, unverified.getStopReason(), 'unverified reason');
check(unverified.preservesOtherFourModes(), 'preserves other 4 modes');
check(!unverified.isAuthorized(), 'unverified not authorized');
check(!unverified.isAllowAlwaysOptionEnabled(), 'allow always disabled when unverified');
checkEq(0, unverified.getAuthGeneration(), 'unverified authGeneration 0');
check(!unverified.isPersistentStopBannerRequired(), 'no stop banner when unverified');
check(unverified.getExplanation().indexOf('AOA HID') >= 0, 'honest AOA HID explanation');
check(!unverified.onHostFocusEntered(0), 'focus enter 0 rejected');
check(!unverified.onHostFocusEntered(1), 'focus enter 1 rejected');
checkEq(Phase.UNSUPPORTED_COMBINATION, unverified.respondToPrompt(ConsentChoice.ALLOW_ALWAYS, 1005), 'respond ignored when unsupported');
checkEq(0, unverified.getAllowList().size(), 'allowList untouched');

// 3. Deny, cancel (dismiss), and timeout never grant control
const denyCtrl = new InputShareConsentController();
checkEq(Phase.PROMPTING_CONSENT, denyCtrl.requestEntry('PC-A', 'sha256:a', true, true, 1, 100), 'deny prompts');
checkEq(ConsentChoice.ALLOW_ONCE, denyCtrl.getDefaultChoice(), 'default ALLOW_ONCE');
checkEq(Phase.REVOKED_OR_STOPPED, denyCtrl.respondToPrompt(ConsentChoice.DENY, 200), 'DENY stops');
checkEq(StopReason.CONSENT_CANCELLED, denyCtrl.getStopReason(), 'DENY reason');
checkEq(0, denyCtrl.getAuthGeneration(), 'DENY no authGeneration');
check(!denyCtrl.isAuthorized(), 'DENY unauthorized');
checkEq(0, denyCtrl.getAllowList().size(), 'DENY not persisted');

const dismissCtrl = new InputShareConsentController();
dismissCtrl.requestEntry('PC-B', 'sha256:b', true, true, 2, 300);
checkEq(Phase.REVOKED_OR_STOPPED, dismissCtrl.onPromptDismissed(), 'dismiss stops');
checkEq(StopReason.CONSENT_CANCELLED, dismissCtrl.getStopReason(), 'dismiss reason');
checkEq(0, dismissCtrl.getAuthGeneration(), 'dismiss no authGeneration');

const timeoutCtrl = new InputShareConsentController();
timeoutCtrl.requestEntry('PC-C', 'sha256:c', true, true, 3, 400);
checkEq(Phase.REVOKED_OR_STOPPED, timeoutCtrl.onPromptTimeout(30400), 'timeout stops');
checkEq(StopReason.CONSENT_TIMED_OUT, timeoutCtrl.getStopReason(), 'timeout reason');
checkEq(0, timeoutCtrl.getAuthGeneration(), 'timeout no authGeneration');
check(!timeoutCtrl.onHostFocusEntered(1), 'timeout rejects focus enter');

// 4. ALLOW_ONCE never persists across sessions
const onceList = new TrustedHostAllowList();
const onceCtrl = new InputShareConsentController(onceList);
onceCtrl.requestEntry('Office Mac', 'sha256:office-mac', true, true, 1, 1000);
check(onceCtrl.isAllowAlwaysOptionEnabled(), 'allow always enabled for stable identity');
checkEq(Phase.STANDBY_READY, onceCtrl.respondToPrompt(ConsentChoice.ALLOW_ONCE, 1100), 'ALLOW_ONCE standby');
checkEq(1, onceCtrl.getAuthGeneration(), 'gen 1 issued');
check(!onceCtrl.wasPersistedLongTerm(), 'ALLOW_ONCE not persisted');
check(!onceList.isTrusted('sha256:office-mac', true), 'allowList rejects ALLOW_ONCE host');
checkEq(0, onceList.size(), 'allowList empty');
onceCtrl.onTransportDisconnected();
checkEq(0, onceCtrl.getAuthGeneration(), 'gen invalidated on disconnect');
onceCtrl.requestEntry('Office Mac', 'sha256:office-mac', true, true, 2, 2000);
check(!onceCtrl.isTrustedHostRecognized(), 'session 2 does not recognize ALLOW_ONCE host');
onceCtrl.respondToPrompt(ConsentChoice.ALLOW_ONCE, 2100);
checkEq(2, onceCtrl.getAuthGeneration(), 'monotonic gen 2 issued');

// 5. ALLOW_ALWAYS blocked for unverified/weak identity; accepted for stable; same-name isolated
const allowList = new TrustedHostAllowList();
check(!allowList.grantAlways('sha256:weak', 'MacBook Pro', false), 'allowList rejects unverified');
check(!allowList.grantAlways('   ', 'MacBook Pro', true), 'allowList rejects blank hash');
checkEq(0, allowList.size(), 'allowList still empty');

const weakCtrl = new InputShareConsentController(allowList);
weakCtrl.requestEntry('MacBook Pro', 'serial-only-123', false, true, 1, 1000);
check(!weakCtrl.isAllowAlwaysOptionEnabled(), 'weak identity disables ALLOW_ALWAYS');
weakCtrl.respondToPrompt(ConsentChoice.ALLOW_ALWAYS, 1050);
checkEq(Phase.STANDBY_READY, weakCtrl.getPhase(), 'weak ALLOW_ALWAYS safely downgrades to STANDBY_READY');
checkEq(ConsentChoice.ALLOW_ONCE, weakCtrl.getLastEffectiveChoice(), 'weak ALLOW_ALWAYS effective choice ALLOW_ONCE');
check(!weakCtrl.wasPersistedLongTerm(), 'weak identity not persisted');
check(!allowList.isTrusted('serial-only-123', false), 'weak host not trusted');
check(!allowList.isTrusted('serial-only-123', true), 'weak host not stored');

const strongCtrl = new InputShareConsentController(allowList);
strongCtrl.requestEntry('MacBook Pro', 'sha256:mbp-one', true, true, 2, 2000);
strongCtrl.respondToPrompt(ConsentChoice.ALLOW_ALWAYS, 2100);
checkEq(ConsentChoice.ALLOW_ALWAYS, strongCtrl.getLastEffectiveChoice(), 'strong effective choice ALLOW_ALWAYS');
check(strongCtrl.wasPersistedLongTerm(), 'strong persisted');
check(allowList.isTrusted('sha256:mbp-one', true), 'mbp-one trusted');
check(!allowList.isTrusted('sha256:mbp-one', false), 'unverified check returns false');
check(!allowList.isTrusted('sha256:mbp-impostor', true), 'same-name different-hash NOT trusted');
strongCtrl.requestEntry('MacBook Pro', 'sha256:mbp-impostor', true, true, 3, 3000);
check(!strongCtrl.isTrustedHostRecognized(), 'impostor not recognized');
checkEq(Phase.PROMPTING_CONSENT, strongCtrl.getPhase(), 'impostor prompted');

// 6. Trusted host never auto-starts active control on plug/wake
const tList = new TrustedHostAllowList();
tList.grantAlways('sha256:trusted-pc', 'Workstation', true);
const tCtrl = new InputShareConsentController(tList);
checkEq(Phase.PROMPTING_CONSENT, tCtrl.requestEntry('Workstation', 'sha256:trusted-pc', true, true, 5, 5000), 'trusted host prompts');
check(tCtrl.isTrustedHostRecognized(), 'trusted host recognized');
checkEq(ConsentChoice.ALLOW_ONCE, tCtrl.getDefaultChoice(), 'default ALLOW_ONCE');
check(!tCtrl.isActivelyControlling(), 'never auto active');
check(!tCtrl.isAuthorized(), 'never auto authorized');

// 7. Focus transitions & stale authGeneration rejection
const fCtrl = new InputShareConsentController();
fCtrl.requestEntry('Studio Mac', 'sha256:studio', true, true, 1, 100);
fCtrl.respondToPrompt(ConsentChoice.ALLOW_ONCE, 200);
const gen1 = fCtrl.getAuthGeneration();
checkEq(STATUS_STANDBY_READY, fCtrl.statusLabel(), 'standby status label');
check(!fCtrl.onHostFocusEntered(0), 'gen 0 rejected');
check(!fCtrl.onHostFocusEntered(gen1 + 1), 'future gen rejected');
check(fCtrl.onHostFocusEntered(gen1), 'gen1 enters active');
checkEq(Phase.ACTIVELY_CONTROLLING, fCtrl.getPhase(), 'active phase');
checkEq(STATUS_ACTIVELY_CONTROLLING, fCtrl.statusLabel(), 'active status label');
check(!fCtrl.onHostFocusLeft(gen1 + 1), 'stale leave rejected');
check(fCtrl.onHostFocusLeft(gen1), 'gen1 leaves active');
checkEq(Phase.STANDBY_READY, fCtrl.getPhase(), 'back to standby');

fCtrl.requestEntry('Studio Mac', 'sha256:studio', true, true, 2, 300);
fCtrl.respondToPrompt(ConsentChoice.ALLOW_ONCE, 400);
const gen2 = fCtrl.getAuthGeneration();
check(gen2 > gen1, 'monotonic gen2 > gen1');
check(!fCtrl.onHostFocusEntered(gen1), 'stale gen1 rejected');
check(fCtrl.onHostFocusEntered(gen2), 'gen2 accepted');

// 8. Background keeps persistent stop banner reachable without re-handshake
const bgCtrl = new InputShareConsentController();
bgCtrl.requestEntry('PC', 'sha256:pc', true, true, 1, 100);
bgCtrl.respondToPrompt(ConsentChoice.ALLOW_ONCE, 200);
const bgGen = bgCtrl.getAuthGeneration();
check(bgCtrl.isPersistentStopBannerRequired(), 'banner required in foreground standby');
bgCtrl.onAppMovedToBackground();
check(bgCtrl.isAppInBackground(), 'app in background');
checkEq(Phase.STANDBY_READY, bgCtrl.getPhase(), 'background keeps standby');
checkEq(bgGen, bgCtrl.getAuthGeneration(), 'background keeps gen');
check(bgCtrl.isPersistentStopBannerRequired(), 'banner required in background standby');
check(bgCtrl.onHostFocusEntered(bgGen), 'focus enters in background');
check(bgCtrl.isPersistentStopBannerRequired(), 'banner required in background active');
bgCtrl.onAppReturnedToForeground();
check(!bgCtrl.isAppInBackground(), 'app foreground');
checkEq(Phase.ACTIVELY_CONTROLLING, bgCtrl.getPhase(), 'foreground keeps active');

// 9. Immediate stop / revoke / lock / exit / disconnect invalidate authGeneration
const c1 = new InputShareConsentController();
c1.requestEntry('PC', 'sha256:pc', true, true, 1, 100);
c1.respondToPrompt(ConsentChoice.ALLOW_ALWAYS, 200);
const g1 = c1.getAuthGeneration();
c1.onHostFocusEntered(g1);
c1.onUserTapStop();
checkEq(Phase.REVOKED_OR_STOPPED, c1.getPhase(), 'tap stop phase');
checkEq(StopReason.USER_TAPPED_STOP, c1.getStopReason(), 'tap stop reason');
check(c1.isMustSendStopControl(), 'tap stop mustSendStopControl');
checkEq(0, c1.getAuthGeneration(), 'tap stop gen 0');
check(!c1.isPersistentStopBannerRequired(), 'tap stop clears banner');
check(!c1.onHostFocusEntered(g1), 'stale gen rejected after tap stop');
check(c1.getAllowList().isTrusted('sha256:pc', true), 'tap stop keeps allowList');
c1.acknowledgeStopControlSent();
check(!c1.isMustSendStopControl(), 'ack clears mustSendStopControl');

const c2 = new InputShareConsentController();
c2.requestEntry('PC', 'sha256:pc', true, true, 1, 100);
c2.respondToPrompt(ConsentChoice.ALLOW_ALWAYS, 200);
const g2 = c2.getAuthGeneration();
c2.onHostFocusEntered(g2);
check(c2.onRevokeHost('sha256:pc'), 'revoke true');
checkEq(StopReason.USER_REVOKED_TRUST, c2.getStopReason(), 'revoke reason');
check(c2.isMustSendStopControl(), 'revoke mustSendStopControl');
checkEq(0, c2.getAuthGeneration(), 'revoke gen 0');
check(!c2.getAllowList().isTrusted('sha256:pc', true), 'revoke removes allowList');
check(!c2.onHostFocusEntered(g2), 'stale gen rejected after revoke');

const c3 = new InputShareConsentController();
c3.requestEntry('PC', 'sha256:pc', true, true, 1, 100);
c3.respondToPrompt(ConsentChoice.ALLOW_ONCE, 200);
const g3 = c3.getAuthGeneration();
c3.onScreenLocked();
checkEq(StopReason.SCREEN_LOCKED, c3.getStopReason(), 'lock reason');
check(c3.isMustSendStopControl(), 'lock mustSendStopControl');
checkEq(0, c3.getAuthGeneration(), 'lock gen 0');
check(!c3.onHostFocusEntered(g3), 'stale gen rejected after lock');

const c4 = new InputShareConsentController();
c4.requestEntry('PC', 'sha256:pc', true, true, 1, 100);
c4.respondToPrompt(ConsentChoice.ALLOW_ONCE, 200);
const g4 = c4.getAuthGeneration();
c4.onExitMode();
checkEq(StopReason.MODE_EXITED, c4.getStopReason(), 'exit reason');
check(c4.isMustSendStopControl(), 'exit mustSendStopControl');
check(!c4.onHostFocusEntered(g4), 'stale gen rejected after exit');

const c5 = new InputShareConsentController();
c5.requestEntry('PC', 'sha256:pc', true, true, 1, 100);
c5.respondToPrompt(ConsentChoice.ALLOW_ONCE, 200);
const g5 = c5.getAuthGeneration();
c5.onTransportDisconnected();
checkEq(StopReason.TRANSPORT_DISCONNECTED, c5.getStopReason(), 'disconnect reason');
check(c5.isMustSendStopControl(), 'disconnect mustSendStopControl');
check(!c5.onHostFocusEntered(g5), 'stale gen rejected after disconnect');

// 10. Revoking another host does not kill active host with same display name
const isoList = new TrustedHostAllowList();
isoList.grantAlways('sha256:host-a', 'MacBook Pro', true);
isoList.grantAlways('sha256:host-b', 'MacBook Pro', true);
const isoCtrl = new InputShareConsentController(isoList);
isoCtrl.requestEntry('MacBook Pro', 'sha256:host-b', true, true, 1, 100);
isoCtrl.respondToPrompt(ConsentChoice.ALLOW_ALWAYS, 200);
const genB = isoCtrl.getAuthGeneration();
isoCtrl.onHostFocusEntered(genB);
check(isoCtrl.onRevokeHost('sha256:host-a'), 'revoke host-a');
check(!isoList.isTrusted('sha256:host-a', true), 'host-a removed');
check(isoList.isTrusted('sha256:host-b', true), 'host-b preserved');
checkEq(Phase.ACTIVELY_CONTROLLING, isoCtrl.getPhase(), 'host-b still active');
checkEq(genB, isoCtrl.getAuthGeneration(), 'host-b gen preserved');

print('HarmonyOS InputShareConsentState ArkTS test: ' + passed + ' assertions passed');
"""


def check_android_harmony_parity() -> None:
    java_src = ANDROID_CONSENT_JAVA.read_text(encoding="utf-8")
    ets_src = CONSENT_ETS.read_text(encoding="utf-8")
    required_literals = [
        # PRD 5.2 labels
        "允许此电脑使用键盘和鼠标操控本设备上的第三方应用",
        "退到后台仍可通过常驻状态栏或桌伴随时停止，也可在电脑端按紧急快捷键取回",
        "仅本次允许",
        "始终允许这台电脑",
        "拒绝控制",
        "已就绪，按快捷键控制此平板",
        "正在被电脑控制 · 点击停止",
        "停止键鼠共享",
        "当前设备与电脑组合尚未验证支持 AOA HID 键鼠共享，已保留扩展副屏、镜像主屏、键盘与触控板、数位板四项原有模式",
        "无法核验稳定可信电脑身份（仅有名称、序列号或临时 USB 标识），仅支持「仅本次允许」",
        # Enum values
        "UNSUPPORTED_COMBINATION",
        "PROMPTING_CONSENT",
        "STANDBY_READY",
        "ACTIVELY_CONTROLLING",
        "REVOKED_OR_STOPPED",
        "ALLOW_ONCE",
        "ALLOW_ALWAYS",
        "USER_TAPPED_STOP",
        "USER_REVOKED_TRUST",
        "SCREEN_LOCKED",
        "MODE_EXITED",
        "TRANSPORT_DISCONNECTED",
        "CONSENT_TIMED_OUT",
        "CONSENT_CANCELLED",
        "HOST_UNVERIFIED_COMBINATION",
    ]
    for lit in required_literals:
        if lit not in java_src:
            raise AssertionError(f"Android InputShareConsentState.java missing literal: {lit}")
        if lit not in ets_src:
            raise AssertionError(f"HarmonyOS InputShareConsentState.ets missing literal: {lit}")


def main() -> int:
    check_android_harmony_parity()
    js_src = transpile_ets_to_js(CONSENT_ETS.read_text(encoding="utf-8"))
    full_js = js_src + "\n" + JS_TESTS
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
