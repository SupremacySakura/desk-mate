#!/usr/bin/env python3
"""Repeatable test runner for the real ArkTS DisplayRecoveryWatchdog.ets.

1. Verifies that Index.ets passes the exact snapshot fields declared in
   DisplayRecoveryWatchdog.ets's DisplayRecoveryWatchdogSample interface.
2. Strips TypeScript-only annotations from the real DisplayRecoveryWatchdog.ets
   and executes it directly in a JS engine (macOS JavaScriptCore `jsc` or
   `node`) to validate the 4s reconnect timeout, single 2.5s local recovery
   grace extension, USB behavior, static desktop, pause, background/surface,
   non-video work modes, and mode switches.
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
WATCHDOG_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "deskmate"
    / "DisplayRecoveryWatchdog.ets"
)
INDEX_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "pages"
    / "Index.ets"
)


def extract_interface_fields(ets_source: str, interface_name: str) -> set[str]:
    match = re.search(
        rf"export\s+interface\s+{re.escape(interface_name)}\s*\{{([^}}]*)\}}",
        ets_source,
        re.DOTALL,
    )
    if not match:
        raise AssertionError(
            f"Interface {interface_name} not found in {WATCHDOG_ETS}"
        )
    fields: set[str] = set()
    for line in match.group(1).splitlines():
        line = line.strip()
        if not line or line.startswith("//"):
            continue
        m = re.match(r"([A-Za-z_][A-Za-z0-9_]*)\s*:", line)
        if m:
            fields.add(m.group(1))
    return fields


def extract_index_call_fields(index_source: str) -> set[str]:
    match = re.search(
        r"this\.displayRecoveryWatchdog\.evaluateRenderDead\s*\(\s*\{([^}]*)\}\s*\)",
        index_source,
        re.DOTALL,
    )
    if not match:
        raise AssertionError(
            f"displayRecoveryWatchdog.evaluateRenderDead({{...}}) call not found in {INDEX_ETS}"
        )
    fields: set[str] = set()
    for line in match.group(1).splitlines():
        line = line.strip()
        if not line or line.startswith("//"):
            continue
        m = re.match(r"([A-Za-z_][A-Za-z0-9_]*)\s*:", line)
        if m:
            fields.add(m.group(1))
    return fields


def transpile_watchdog_ets_to_js(ets_source: str) -> str:
    # Remove interface block
    js = re.sub(
        r"export\s+interface\s+DisplayRecoveryWatchdogSample\s*\{[^}]*\}",
        "",
        ets_source,
        flags=re.DOTALL,
    )
    # Strip `export `
    js = re.sub(r"\bexport\s+", "", js)
    # Strip `private ` class member modifiers
    js = re.sub(r"\bprivate\s+", "", js)
    # Strip return type annotations on methods: `): void {`, `): number {`, `): boolean {`
    js = re.sub(r"\)\s*:\s*[A-Za-z_][A-Za-z0-9_]*\s*\{", ") {", js)
    # Strip typed parameter annotations inside parens: `(sample: DisplayRecoveryWatchdogSample)`
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(?:number|boolean|string|DisplayRecoveryWatchdogSample)\b",
        r"\1",
        js,
    )
    return js


def find_js_engine() -> list[str]:
    jsc = Path(
        "/System/Library/Frameworks/JavaScriptCore.framework/Versions/A/Helpers/jsc"
    )
    if jsc.exists() and os.access(jsc, os.X_OK):
        return [str(jsc)]
    node = shutil.which("node")
    if node:
        return [node]
    raise RuntimeError(
        "No JavaScript engine found (checked macOS JavaScriptCore jsc and node)"
    )


JS_HARNESS = r"""
let failures = 0;
function check(cond, name, detail) {
  if (!cond) {
    print("FAIL [" + name + "] " + detail);
    failures++;
  }
}

function makeSample(overrides) {
  const base = {
    nowMs: 1000,
    isLanTransport: true,
    isStreaming: true,
    inForegroundWithSurface: true,
    workMode: 1,
    fps: 60,
    framesReceived: 100,
    framesDroppedWaitingKeyframe: 0,
    framesSubmitted: 100,
    framesRendered: 100,
    lanUnrecoverable: 0,
    decoderRecoveries: 0,
    waitingForKeyframe: false,
  };
  return Object.assign(base, overrides || {});
}

// 1. Constants match contract
check(DISPLAY_RENDER_DEAD_TIMEOUT_MS === 4000, "constants", "4s timeout");
check(DISPLAY_LOCAL_RECOVERY_GRACE_MS === 2500, "constants", "2.5s single grace");

// 2. Persistent LAN stall without local recovery -> reconnects at 4000ms
{
  const wd = new DisplayRecoveryWatchdog();
  wd.reset(1000);
  check(!wd.evaluateRenderDead(makeSample({ nowMs: 1000, framesRendered: 100 })), "lan_4s", "baseline");
  check(!wd.evaluateRenderDead(makeSample({ nowMs: 4999, fps: 0, framesReceived: 200, framesSubmitted: 200 })),
        "lan_4s", "3999ms does not reconnect yet");
  check(wd.evaluateRenderDead(makeSample({ nowMs: 5000, fps: 0, framesReceived: 201, framesSubmitted: 201 })),
        "lan_4s", "4000ms triggers reconnect");
}

// 3. Single 2.5s local recovery grace extension on LAN:
//    3A: Render resumes inside 2.5s grace -> NO reconnect.
{
  const wd = new DisplayRecoveryWatchdog();
  wd.reset(1000);
  wd.evaluateRenderDead(makeSample({ nowMs: 1000, framesRendered: 100 }));
  // Local recovery fires at t=2600ms -> grace until 5100ms
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 2600, fps: 0, framesReceived: 220, framesSubmitted: 220, decoderRecoveries: 1
  })), "lan_grace_recover", "local recovery noted at 2600ms");
  // At t=5000ms (4.0s since last render, inside 2.5s grace until 5100ms) -> NO reconnect
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 5000, fps: 0, framesReceived: 350, framesSubmitted: 230, decoderRecoveries: 1, waitingForKeyframe: true
  })), "lan_grace_recover", "grace prevents premature 4s reconnect");
  // Render resumes at 5050ms -> clears grace and resets progress
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 5050, fps: 60, framesReceived: 351, framesSubmitted: 231, framesRendered: 101, decoderRecoveries: 1
  })), "lan_grace_recover", "render resumed without reconnect");
}

//    3B: Persistent stall -> grace is strictly SINGLE (2nd/3rd decoderRecoveries
//        MUST NOT extend grace again) -> triggers reconnect at 5100ms.
{
  const wd = new DisplayRecoveryWatchdog();
  wd.reset(1000);
  wd.evaluateRenderDead(makeSample({ nowMs: 1000, framesRendered: 100 }));
  wd.evaluateRenderDead(makeSample({
    nowMs: 2600, fps: 0, framesReceived: 200, decoderRecoveries: 1
  }));
  // 2nd decoder recovery at 4500ms must NOT grant another 2.5s grace!
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 4500, fps: 0, framesReceived: 300, decoderRecoveries: 2
  })), "lan_single_grace", "4500ms still in first grace");
  check(wd.evaluateRenderDead(makeSample({
    nowMs: 5100, fps: 0, framesReceived: 360, decoderRecoveries: 3
  })), "lan_single_grace", "5100ms triggers reconnect (no second grace extension)");
}

// 4. USB transport: does NOT get LAN 2.5s grace extension; reconnects at 4000ms
{
  const wd = new DisplayRecoveryWatchdog();
  wd.reset(1000);
  wd.evaluateRenderDead(makeSample({ nowMs: 1000, isLanTransport: false, framesRendered: 100 }));
  wd.evaluateRenderDead(makeSample({
    nowMs: 2600, isLanTransport: false, fps: 0, framesReceived: 200, decoderRecoveries: 1
  }));
  check(wd.evaluateRenderDead(makeSample({
    nowMs: 5000, isLanTransport: false, fps: 0, framesReceived: 300, decoderRecoveries: 1
  })), "usb_4s", "USB triggers reconnect at 4s without LAN grace");
}

// 5. Static desktop: no new received/submitted/waitingDrops/unrecoverable -> NO reconnect
{
  const wd = new DisplayRecoveryWatchdog();
  wd.reset(1000);
  wd.evaluateRenderDead(makeSample({ nowMs: 1000, framesRendered: 100 }));
  check(!wd.evaluateRenderDead(makeSample({ nowMs: 8000, fps: 0 })),
        "static_desktop", "7s static desktop does not trigger reconnect");
}

// 6. Pause for 5s then resume -> NO immediate reconnect
{
  const wd = new DisplayRecoveryWatchdog();
  wd.reset(1000);
  wd.evaluateRenderDead(makeSample({ nowMs: 1000, framesRendered: 50, framesReceived: 50, framesSubmitted: 50 }));
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 6000, isStreaming: false, fps: 0, framesRendered: 50, framesReceived: 51, framesSubmitted: 50
  })), "pause_resume", "paused does not trigger");
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 6100, isStreaming: true, fps: 0, framesRendered: 50, framesReceived: 52, framesSubmitted: 50
  })), "pause_resume", "resume from pause does not immediately reconnect");
}

// 7. Background / detached Surface / non-video modes (2=KeyboardTrackpad, 4=DrawingTablet) / mode switch
{
  for (const [label, overrides] of [
    ["background_or_detached_surface", { inForegroundWithSurface: false }],
    ["keyboard_trackpad_mode", { workMode: 2 }],
    ["drawing_tablet_mode", { workMode: 4 }],
    ["mode_switch_1_to_3", { workMode: 3 }],
  ]) {
    const wd = new DisplayRecoveryWatchdog();
    wd.reset(1000);
    wd.evaluateRenderDead(makeSample({ nowMs: 1000, framesRendered: 50, framesReceived: 50 }));
    check(!wd.evaluateRenderDead(makeSample(Object.assign(
      { nowMs: 6500, fps: 0, framesRendered: 50, framesReceived: 300 }, overrides
    ))), label, "must not false-trigger reconnect");
  }
}

// 8. waitingForKeyframe drops and lanUnrecoverable count as activity
{
  const wd = new DisplayRecoveryWatchdog();
  wd.reset(1000);
  wd.evaluateRenderDead(makeSample({ nowMs: 1000, framesRendered: 100 }));
  check(wd.evaluateRenderDead(makeSample({
    nowMs: 5000, fps: 0, framesDroppedWaitingKeyframe: 20, waitingForKeyframe: true
  })), "activity_waiting_drops", "waitingForKeyframe drops trigger 4s reconnect");

  const wd2 = new DisplayRecoveryWatchdog();
  wd2.reset(1000);
  wd2.evaluateRenderDead(makeSample({ nowMs: 1000, framesRendered: 100 }));
  check(wd2.evaluateRenderDead(makeSample({
    nowMs: 5000, fps: 0, lanUnrecoverable: 10
  })), "activity_lan_unrecoverable", "lanUnrecoverable triggers 4s reconnect");
}

if (failures > 0) {
  print("FAILED: " + failures + " real ArkTS DisplayRecoveryWatchdog assertion(s) failed");
  if (typeof quit === "function") quit(1);
  if (typeof process !== "undefined") process.exit(1);
}
print("PASS: all real ArkTS DisplayRecoveryWatchdog.ets tests passed");
"""


def main() -> int:
    watchdog_src = WATCHDOG_ETS.read_text(encoding="utf-8")
    index_src = INDEX_ETS.read_text(encoding="utf-8")

    # Step 1: Verify Index.ets passes the exact snapshot fields expected by DisplayRecoveryWatchdog.ets
    interface_fields = extract_interface_fields(
        watchdog_src, "DisplayRecoveryWatchdogSample"
    )
    index_fields = extract_index_call_fields(index_src)
    expected_fields = {
        "nowMs",
        "isLanTransport",
        "isStreaming",
        "inForegroundWithSurface",
        "workMode",
        "fps",
        "framesReceived",
        "framesDroppedWaitingKeyframe",
        "framesSubmitted",
        "framesRendered",
        "lanUnrecoverable",
        "decoderRecoveries",
        "waitingForKeyframe",
    }
    if interface_fields != expected_fields:
        print(
            f"FAIL [snapshot_fields] DisplayRecoveryWatchdogSample mismatch: "
            f"got={sorted(interface_fields)} expected={sorted(expected_fields)}"
        )
        return 1
    if index_fields != interface_fields:
        print(
            f"FAIL [index_ets_call] Index.ets evaluateRenderDead fields mismatch: "
            f"index={sorted(index_fields)} interface={sorted(interface_fields)}"
        )
        return 1
    print(
        f"PASS [snapshot_fields] Index.ets passes all {len(index_fields)} "
        f"DisplayRecoveryWatchdogSample fields verbatim"
    )

    # Step 2: Execute real DisplayRecoveryWatchdog.ets in JS engine
    transpiled = transpile_watchdog_ets_to_js(watchdog_src)
    # Polyfill print for node if node is used instead of jsc
    prelude = 'if (typeof print === "undefined") { var print = console.log; }\n'
    full_js = prelude + transpiled + "\n" + JS_HARNESS

    engine_cmd = find_js_engine()
    with tempfile.NamedTemporaryFile(
        mode="w", suffix=".js", encoding="utf-8", delete=False
    ) as tf:
        tf.write(full_js)
        temp_path = tf.name
    try:
        proc = subprocess.run(
            engine_cmd + [temp_path],
            capture_output=True,
            text=True,
            check=False,
        )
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
    sys.exit(main())
