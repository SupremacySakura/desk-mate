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

// 6. [P1-03] Fast Stop + Start in same pump batch (micActive=true, bumped gen without onHostStop).
{
  const gate = new MicSessionGate();
  const t1 = gate.beginPermissionRequestIfNeeded(true, true, true, false, 1, 1);
  assert(t1 !== undefined, 'initial Start(1,1) mints token');
  assert(gate.canCommitPermissionResult(t1, true, true, true, 1, 1) === true, 'Start(1,1) commits');
  assert(
    gate.beginPermissionRequestIfNeeded(true, true, true, true, 1, 1) === undefined,
    'steady active (1,1) does not re-prompt'
  );

  // Rapid Stop+Start bumps requestGen to 3 while micActive is transiently still true.
  const t2 = gate.beginPermissionRequestIfNeeded(true, true, true, true, 1, 3);
  assert(t2 !== undefined && t2.sessionGen === 1 && t2.requestGen === 3, 'bumped requestGen while micActive=true mints fresh token');
  assert(t2.localToken > t1.localToken, 'fresh token id increments');
  assert(gate.canCommitPermissionResult(t1, true, true, true, 1, 3) === false, 'stale (1,1) token rejected');
  assert(gate.canCommitPermissionResult(t2, true, true, true, 1, 3) === true, 'fresh (1,3) token commits');
  assert(
    gate.beginPermissionRequestIfNeeded(true, true, true, true, 1, 3) === undefined,
    'steady active (1,3) does not re-prompt'
  );

  // Session generation bump while micActive=true also mints a fresh token.
  const t3 = gate.beginPermissionRequestIfNeeded(true, true, true, true, 2, 1);
  assert(t3 !== undefined && t3.sessionGen === 2 && t3.requestGen === 1, 'bumped sessionGen while micActive=true mints fresh token');
  assert(gate.canCommitPermissionResult(t3, true, true, true, 2, 1) === true, 'sessionGen bump token commits');

  // In-flight token superseded by bumped requestGen while micActive=true.
  const t4 = gate.beginPermissionRequestIfNeeded(true, true, true, true, 2, 2);
  assert(t4 !== undefined && t4.requestGen === 2, 'in-flight (2,2) minted');
  const t5 = gate.beginPermissionRequestIfNeeded(true, true, true, true, 2, 3);
  assert(t5 !== undefined && t5.requestGen === 3, 'superseding (2,3) minted while micActive=true');
  assert(gate.canCommitPermissionResult(t4, true, true, true, 2, 3) === false, 'superseded (2,2) rejected');
  assert(gate.canCommitPermissionResult(t5, true, true, true, 2, 3) === true, 'superseding (2,3) commits');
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
        "teardownNativeMicForReconnect(",
        "if (parsed.session === 'reconnecting')",
        "native.stopMicCapture();",
        "this.micGate.onHostStop();",
        "if (!micRequested || parsed.micDriverUnavailable === true)",
    ]
    for token in required_index_02:
        if token not in index_src:
            print(f"FAIL [#02 index] Missing '{token}' in Index.ets")
            return 1

    # [P1-04] beginKeyboardAutoReconnect must tear down local/native mic state.
    kb_rec_start = index_src.find("private beginKeyboardAutoReconnect(")
    kb_rec_end = index_src.find("private runKeyboardReconnectStep(")
    if kb_rec_start < 0 or kb_rec_end <= kb_rec_start:
        print("FAIL [P1-04 index] Could not slice beginKeyboardAutoReconnect()")
        return 1
    if "this.teardownNativeMicForReconnect();" not in index_src[kb_rec_start:kb_rec_end]:
        print("FAIL [P1-04 index] beginKeyboardAutoReconnect() must call teardownNativeMicForReconnect()")
        return 1

    # #02: background branch of onAppForegroundChanged must call native.stopMicCapture().
    if "native.reportMicPermissionDenied(token.sessionGen, token.requestGen)" not in index_src:
        print("FAIL [P1-01 index] Index.ets must pass (token.sessionGen, token.requestGen) to reportMicPermissionDenied")
        return 1
    napi_src = (ROOT / "apps/harmonyos-client/entry/src/main/cpp/napi_init.cpp").read_text(encoding="utf-8")
    if "dm_ohos_rt_report_mic_permission_denied_for_request" not in napi_src:
        print("FAIL [P1-01 napi] napi_init.cpp must wire dm_ohos_rt_report_mic_permission_denied_for_request")
        return 1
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
        "this.vibeMicStandbyStartedAtMs = Date.now();",
        "VIBE_MIC_STANDBY_START_GRACE_MS",
        "this.vibeMicStandbyStartInFlight",
        "未授予麦克风权限，已切换为仅发听写热键",
        "手机麦克风启动失败，已切换为仅发听写热键",
    ]
    for token in required_index_03:
        if token not in index_src:
            print(f"FAIL [#03 index] Missing '{token}' in Index.ets")
            return 1

    # Verify standby startup grace window guards evaluateMicGate() against worker mirror lag
    # and vibeMicStandbyStartedAtMs is cleared on background, disconnect, stop, and driverUnavailable.
    eval_start = index_src.find("private evaluateMicGate(")
    eval_end = index_src.find("private async requestMicPermissionAndStart(")
    if eval_start < 0 or eval_end <= eval_start:
        print("FAIL [#03 index] Could not slice evaluateMicGate()")
        return 1
    eval_body = index_src[eval_start:eval_end]
    for token in (
        "const withinStandbyGrace: boolean =",
        "this.vibeMicStandbyActive &&",
        "this.vibeMicStandbyRequested &&",
        "micActive &&",
        "(Date.now() - this.vibeMicStandbyStartedAtMs) < VIBE_MIC_STANDBY_START_GRACE_MS",
        "if (withinStandbyGrace) {",
    ):
        if token not in eval_body:
            print(f"FAIL [#03 grace] Missing '{token}' in evaluateMicGate()")
            return 1
    if index_src.count("this.vibeMicStandbyStartedAtMs = 0;") < 5:
        print("FAIL [#03 grace] vibeMicStandbyStartedAtMs must be cleared on background, disconnect, stop, driverUnavailable, and standby clear")
        return 1

    if "return this.config.phoneMicEnabled && !this.micDriverUnavailable && this.micActive;" not in panel_src:
        print("FAIL [#03 panel] VibeCodingPanel.canUsePhoneMic() contract broken")
        return 1

    # #02/#03/[P1-01]/[P1-03]/[P1-04] Rust runtime reconciliation.
    for token in (
        "fn prepare_native_mic_reconcile",
        "fn close_native_mic_if_current",
        "self.stop_native_mic_nonblocking();",
        "is_mic_hot_standby_requested",
        "shared.stop_native_mic_if_current(&shared.active_lan_gen, worker_gen);",
    ):
        if token not in runtime_src:
            print(f"FAIL [#02/#03/P1 runtime] Missing '{token}' in runtime.rs")
            return 1
    mirror_start = runtime_src.find("fn mirror_engine_snapshot<")
    mirror_end = runtime_src.find("fn initialize_engine<")
    if mirror_start < 0 or mirror_end <= mirror_start:
        print("FAIL [P1-01 runtime] Could not slice mirror_engine_snapshot()")
        return 1
    mirror_body = runtime_src[mirror_start:mirror_end]
    if "stop_native_mic" in mirror_body or "close_mic" in mirror_body or "capturer.lock" in mirror_body:
        print("FAIL [P1-01 runtime] mirror_engine_snapshot() must not stop/close native mic directly")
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
