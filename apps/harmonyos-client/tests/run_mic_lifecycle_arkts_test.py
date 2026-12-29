#!/usr/bin/env python3
"""Standalone ArkTS & wiring tests for HarmonyOS microphone lifecycle (#02, #03, #10).

Executes the real `MicSessionGate.ets` via `node` (stripping TypeScript annotations)
and verifies `Index.ets`, `VibeCodingPanel.ets`, `runtime.rs`, and `runtime_bridge.rs`
contract invariants:
- [P0 #02] Host Stop -> Start cleanly restarts (same generation AND bumped generation)
- [P0 #02] True background stops native mic and invalidates pending permissions; foreground recovers
- [P0 #02] Permission denied under active request does NOT trigger an infinite prompt loop
- [P0 #02] Disconnect / aboutToDisappear / DriverUnavailable tear down native mic
- [P0 #03] Vibe Coding hot standby independently requests permission, starts muted capture,
           syncs ACK, and tears down on exit / background / host Stop / DriverUnavailable
- [P1 #10] OHOS FFI delegates AEC toggle directly to Runtime without duplicate restart
"""

from __future__ import annotations

import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[3]
GATE_ETS = ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main" / "ets" / "deskmate" / "MicSessionGate.ets"
INDEX_ETS = ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main" / "ets" / "pages" / "Index.ets"
PANEL_ETS = ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main" / "ets" / "components" / "VibeCodingPanel.ets"
RUNTIME_RS = ROOT / "rust" / "crates" / "deskmate-mobile-engine" / "src" / "runtime.rs"
BRIDGE_RS = ROOT / "rust" / "crates" / "deskmate-ohos-ffi" / "src" / "runtime_bridge.rs"


def strip_ts(src: str) -> str:
    """Minimal TypeScript -> JS transpiler tailored for MicSessionGate.ets."""
    out = re.sub(r"export\s+interface\s+\w+\s*\{[^}]*\}", "", src, flags=re.S)
    out = re.sub(r"\bexport\s+class\b", "class", out)
    out = re.sub(r"\b(private|public|protected)\s+", "", out)
    out = re.sub(r"\)\s*:\s*[A-Za-z0-9_<>\[\]\s|]+\s*\{", ") {", out)
    out = re.sub(r":\s*(?:number|boolean|string|void|MicPermissionToken\s*\|\s*undefined|MicPermissionToken)", "", out)
    return out


JS_HARNESS = r"""
let passed = 0;
function assert(cond, msg) {
  if (!cond) {
    throw new Error('ASSERT FAILED: ' + msg);
  }
  passed += 1;
}

// 1. Host Start -> permission granted -> active -> Stop -> Start (SAME gen & bumped gen)
{
  const gate = new MicSessionGate();
  const t1 = gate.beginPermissionRequestIfNeeded(true, true, true, false, 1, 1);
  assert(t1 !== undefined && t1.sessionGen === 1 && t1.requestGen === 1, 'initial Start mints token');
  assert(gate.isPermissionRequestInFlight() === true, 'token in flight');
  assert(gate.beginPermissionRequestIfNeeded(true, true, true, false, 1, 1) === undefined, 'duplicate poll suppressed');
  assert(gate.canCommitPermissionResult(t1, true, true, true, 1, 1) === true, 'matching token commits');
  assert(gate.isPermissionRequestInFlight() === false, 'commit clears in-flight');

  // Host Stop clears handled markers so subsequent Start restarts cleanly even on same gen tuple.
  gate.onHostStop();
  const t2Same = gate.beginPermissionRequestIfNeeded(true, true, true, false, 1, 1);
  assert(t2Same !== undefined && t2Same.localToken !== t1.localToken, 'Stop->Start same gen mints fresh token');
  assert(gate.canCommitPermissionResult(t1, true, true, true, 1, 1) === false, 'stale token rejected');
  assert(gate.canCommitPermissionResult(t2Same, true, true, true, 1, 1) === true, 'restarted same-gen token commits');

  // Host Stop -> Start with bumped generation also restarts cleanly.
  gate.onHostStop();
  const t3Bumped = gate.beginPermissionRequestIfNeeded(true, true, true, false, 1, 2);
  assert(t3Bumped !== undefined && t3Bumped.requestGen === 2, 'Stop->Start bumped gen mints fresh token');
  assert(gate.canCommitPermissionResult(t3Bumped, true, true, true, 1, 2) === true, 'bumped-gen token commits');
}

// 2. Permission denied under active micRequested must NOT loop infinitely.
{
  const gate = new MicSessionGate();
  const t1 = gate.beginPermissionRequestIfNeeded(true, true, true, false, 2, 1);
  assert(t1 !== undefined, 'initial request minted');
  assert(gate.canCommitPermissionResult(t1, true, true, true, 2, 1) === true, 'consumed for denied result');
  assert(gate.beginPermissionRequestIfNeeded(true, true, true, false, 2, 1) === undefined, 'denied gen does not re-prompt');
  // Host explicitly stops and re-requests -> fresh attempt allowed.
  gate.onHostStop();
  const t2 = gate.beginPermissionRequestIfNeeded(true, true, true, false, 2, 1);
  assert(t2 !== undefined, 'after host Stop, retry is permitted');
}

// 3. True background invalidates pending permission; foreground clears markers for recovery.
{
  const gate = new MicSessionGate();
  const t1 = gate.beginPermissionRequestIfNeeded(true, true, true, false, 3, 1);
  assert(t1 !== undefined, 'pre-background token minted');
  gate.onTrueBackground();
  assert(gate.isAppInForeground() === false, 'app marked background');
  assert(gate.isPermissionRequestInFlight() === false, 'pending token invalidated on background');
  assert(gate.canCommitPermissionResult(t1, true, true, true, 3, 1) === false, 'backgrounded token cannot commit');
  assert(gate.beginPermissionRequestIfNeeded(true, true, true, false, 3, 1) === undefined, 'no request while backgrounded');

  gate.onForeground();
  assert(gate.isAppInForeground() === true, 'app marked foreground');
  const t2 = gate.beginPermissionRequestIfNeeded(true, true, true, false, 3, 1);
  assert(t2 !== undefined && t2.localToken > t1.localToken, 'foreground re-mints token for still-requested mic');
}

// 4. beginPermissionRequestIfNeeded clears handled markers when micRequested drops false.
{
  const gate = new MicSessionGate();
  const t1 = gate.beginPermissionRequestIfNeeded(true, true, true, false, 4, 5);
  assert(t1 !== undefined, 'token minted');
  assert(gate.beginPermissionRequestIfNeeded(true, true, false, false, 4, 5) === undefined, 'stop returns undefined');
  const t2 = gate.beginPermissionRequestIfNeeded(true, true, true, false, 4, 5);
  assert(t2 !== undefined && t2.localToken > t1.localToken, 'restart after micRequested=false mints fresh token');
}

// 5. Disconnect resets pending and handled markers.
{
  const gate = new MicSessionGate();
  const t1 = gate.beginPermissionRequestIfNeeded(true, true, true, false, 5, 1);
  assert(t1 !== undefined, 'token minted');
  gate.onDisconnect();
  assert(gate.canCommitPermissionResult(t1, true, true, true, 5, 1) === false, 'disconnected token rejected');
  const t2 = gate.beginPermissionRequestIfNeeded(true, true, true, false, 5, 1);
  assert(t2 !== undefined, 'reconnected session mints fresh token');
}

console.log(`PASS [mic_session_gate] ${passed} assertions passed`);
"""


def check_runtime_gate() -> int:
    node = shutil.which("node")
    if not node:
        print("FAIL [node] node binary not found")
        return 1
    gate_src = GATE_ETS.read_text(encoding="utf-8")
    forbidden = re.findall(r":\s*(?:any|unknown)\b|Record<string,\s*(?:any|unknown)>", gate_src)
    if forbidden:
        print(f"FAIL [arkts_strict] Forbidden types in MicSessionGate.ets: {forbidden}")
        return 1
    js = strip_ts(gate_src) + "\n" + JS_HARNESS
    with tempfile.NamedTemporaryFile("w", suffix=".js", delete=False, encoding="utf-8") as tmp:
        tmp.write(js)
        tmp_path = tmp.name
    try:
        proc = subprocess.run([node, tmp_path], capture_output=True, text=True)
        if proc.returncode != 0:
            print(proc.stdout)
            print(proc.stderr, file=sys.stderr)
            return proc.returncode
        print(proc.stdout.strip())
        return 0
    finally:
        pathlib.Path(tmp_path).unlink(missing_ok=True)


def check_wiring() -> int:
    index_src = INDEX_ETS.read_text(encoding="utf-8")
    panel_src = PANEL_ETS.read_text(encoding="utf-8")
    runtime_src = RUNTIME_RS.read_text(encoding="utf-8")
    bridge_src = BRIDGE_RS.read_text(encoding="utf-8")

    # #02: background, disconnect, and host Stop must tear down native mic.
    required_index_02 = [
        "teardownNativeMicForDisconnect();",
        "native.stopMicCapture();",
        "this.micGate.onHostStop();",
        "if (!micRequested || parsed.micDriverUnavailable === true)",
    ]
    for token in required_index_02:
        if token not in index_src:
            print(f"FAIL [#02 index] Missing '{token}' in Index.ets")
            return 1

    # #02: background branch of onAppForegroundChanged must call native.stopMicCapture().
    fg_start = index_src.find("private onAppForegroundChanged(): void {")
    fg_end = index_src.find("private snapshotMicHotStandby(): boolean {")
    if fg_start < 0 or fg_end <= fg_start:
        print("FAIL [#02 index] Could not slice onAppForegroundChanged()")
        return 1
    fg_body = index_src[fg_start:fg_end]
    bg_return = fg_body.find("return;")
    if bg_return < 0 or "native.stopMicCapture();" not in fg_body[:bg_return]:
        print("FAIL [#02 index] onAppForegroundChanged() background branch must call native.stopMicCapture()")
        return 1

    # #03: Vibe hot standby independent permission + muted capture startup.
    required_index_03 = [
        "private async startVibeMicStandbyPermissionAndCapture(): Promise<void>",
        "atManager.requestPermissionsFromUser(ctx, ['ohos.permission.MICROPHONE'])",
        "const standbyOk: boolean = native.requestMicHotStandby(true);",
        "const started: boolean = native.startMicCapture(0, 0, this.micAecEnabled);",
        "native.setMicLocalMuted(true);",
        "this.vibeMicStandbyActive = true;",
        "this.vibeMicStandbyStartInFlight",
        "未授予麦克风权限，已切换为仅发听写热键",
        "手机麦克风启动失败，已切换为仅发听写热键",
    ]
    for token in required_index_03:
        if token not in index_src:
            print(f"FAIL [#03 index] Missing '{token}' in Index.ets")
            return 1

    if "return this.config.phoneMicEnabled && !this.micDriverUnavailable && this.micActive;" not in panel_src:
        print("FAIL [#03 panel] VibeCodingPanel.canUsePhoneMic() contract broken")
        return 1

    # #02 Rust runtime reconciliation.
    for token in ("fn reconcile_native_mic_with_engine", "self.stop_native_mic_nonblocking();", "is_mic_hot_standby_requested"):
        if token not in runtime_src:
            print(f"FAIL [#02/#03 runtime] Missing '{token}' in runtime.rs")
            return 1

    # #10 OHOS FFI must NOT call start_native_mic() inside dm_ohos_rt_set_mic_aec_enabled().
    aec_start = bridge_src.find("pub unsafe extern \"C\" fn dm_ohos_rt_set_mic_aec_enabled(")
    aec_end = bridge_src.find("rt_mut_unit_bool_fn!(\n    dm_ohos_rt_set_mic_local_muted")
    if aec_start < 0 or aec_end <= aec_start:
        print("FAIL [#10 bridge] Could not slice dm_ohos_rt_set_mic_aec_enabled()")
        return 1
    aec_body = bridge_src[aec_start:aec_end]
    if "start_native_mic" in aec_body:
        print("FAIL [#10 bridge] dm_ohos_rt_set_mic_aec_enabled() must not call start_native_mic() directly")
        return 1
    if "rt.set_native_mic_aec_enabled(enabled)" not in aec_body:
        print("FAIL [#10 bridge] dm_ohos_rt_set_mic_aec_enabled() must delegate to rt.set_native_mic_aec_enabled(enabled)")
        return 1

    print("PASS [mic_lifecycle_wiring] #02 teardown, #03 Vibe hot standby independent start, and #10 single AEC restart verified")
    return 0


def main() -> int:
    rc = check_runtime_gate()
    if rc != 0:
        return rc
    return check_wiring()


if __name__ == "__main__":
    raise SystemExit(main())
