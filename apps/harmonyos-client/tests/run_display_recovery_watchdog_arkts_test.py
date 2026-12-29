#!/usr/bin/env python3
"""Repeatable test runner for the real ArkTS DisplayRecoveryWatchdog.ets.

1. Verifies that Index.ets passes the exact 13 snapshot fields declared in
   DisplayRecoveryWatchdog.ets's DisplayRecoveryWatchdogSample interface.
2. Extracts the real mapping block from Index.ets (local bindings +
   `this.displayRecoveryWatchdog.evaluateRenderDead({...})`) and executes it in
   a JS engine with distinct synthetic values for every field to verify actual
   value sources (e.g., `framesReceived` comes from `parsed.framesReceived` and
   `framesRendered` comes from `parsed.decoderRendered`, not swapped). Includes
   a negative self-test proving that swapping `framesReceived` and
   `framesRendered` sources causes validation to fail.
3. Strips TypeScript-only annotations from the real DisplayRecoveryWatchdog.ets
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
TRANSITION_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "deskmate"
    / "DisplayTransitionState.ets"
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


def extract_index_mapping_block(index_source: str) -> str:
    """Extract the real local variable bindings + evaluateRenderDead({...}) call
    from Index.ets so we can execute it directly against distinct test inputs."""
    match = re.search(
        r"(const\s+now\s*:\s*number\s*=\s*Date\.now\(\)\s*;.*?"
        r"const\s+watchdogRenderDead\s*:\s*boolean\s*=\s*"
        r"this\.displayRecoveryWatchdog\.evaluateRenderDead\s*\(\s*\{[^}]*\}\s*\)\s*;)",
        index_source,
        re.DOTALL,
    )
    if not match:
        raise AssertionError(
            f"Index.ets watchdog snapshot mapping block not found in {INDEX_ETS}"
        )
    block = match.group(1)
    # Strip TypeScript variable type annotations (`const foo: number = ...`)
    # without touching object literal keys (`framesReceived: receivedNow`).
    js_block = re.sub(
        r"\b(const|let|var)\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*"
        r"(?:number|boolean|string|SurfaceGenerationResolution)\s*=",
        r"\1 \2 =",
        block,
    )
    return js_block


def extract_resolve_surface_generation_js(transition_source: str) -> str:
    match = re.search(
        r"(export\s+function\s+resolveSurfaceGeneration\s*\(.*?\n\})",
        transition_source,
        re.DOTALL,
    )
    if not match:
        raise AssertionError(
            f"resolveSurfaceGeneration not found in {TRANSITION_ETS}"
        )
    js = match.group(1)
    js = re.sub(r"\bexport\s+", "", js)
    js = re.sub(r"\)\s*:\s*SurfaceGenerationResolution\s*\{", ") {", js)
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(?:number\s*\|\s*undefined|number|boolean|string)\b",
        r"\1",
        js,
    )
    return js


def transpile_watchdog_ets_to_js(ets_source: str) -> str:
    # Remove interface blocks
    js = re.sub(
        r"export\s+interface\s+(?:DisplayRecoveryWatchdogSample|DisplayHealthyRenderSample)\s*\{[^}]*\}",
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
    # Strip typed parameter annotations inside parens
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(?:number|boolean|string|DisplayRecoveryWatchdogSample|DisplayHealthyRenderSample)\b",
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


def build_mapping_verification_js(real_block_js: str, swapped_block_js: str) -> str:
    return f"""
function runIndexMapping(fn, parsed, ctxOverrides) {{
  let captured = null;
  const ctx = Object.assign({{
    lanSessionActive: false,
    currentWorkMode: 1,
    fps: 0,
    displaySurfaceGeneration: 0,
    lastNativeSurfaceGeneration: -1,
    lastSurfaceAttached: false,
    displayTransition: {{
      onSurfaceGenerationChanged: function() {{}}
    }},
    displayRecoveryWatchdog: {{
      evaluateRenderDead: function(sample) {{
        captured = sample;
        return false;
      }}
    }}
  }}, ctxOverrides || {{}});
  fn.call(ctx, parsed);
  return captured;
}}

function realIndexMapper(parsed) {{
{real_block_js}
}}

function swappedIndexMapper(parsed) {{
{swapped_block_js}
}}

function verifyIndexMapper(mapperFn) {{
  const errs = [];
  const sample1 = runIndexMapping(mapperFn, {{
    session: 'streaming',
    lifecycle: 'foreground',
    surface: 'attached',
    transport: 'lan_udp_fec',
    workMode: 3,
    framesReceived: 111,
    decoderRendered: 222,
    decoderSubmitted: 333,
    decoderWaitingKeyframeDrops: 444,
    lanUnrecoverable: 555,
    decoderRecoveries: 666,
    decoderWaitingForKeyframe: true
  }}, {{
    lanSessionActive: false,
    currentWorkMode: 1,
    fps: 77
  }});
  if (!sample1) {{
    errs.push("mapper did not invoke evaluateRenderDead");
    return errs;
  }}
  if (typeof sample1.nowMs !== "number" || sample1.nowMs <= 0) errs.push("nowMs invalid");
  if (sample1.isLanTransport !== true) errs.push("isLanTransport expected true");
  if (sample1.isStreaming !== true) errs.push("isStreaming expected true");
  if (sample1.inForegroundWithSurface !== true) errs.push("inForegroundWithSurface expected true");
  if (sample1.workMode !== 3) errs.push("workMode expected 3 got " + sample1.workMode);
  if (sample1.fps !== 77) errs.push("fps expected 77 got " + sample1.fps);
  if (sample1.framesReceived !== 111) errs.push("framesReceived expected 111 got " + sample1.framesReceived);
  if (sample1.framesRendered !== 222) errs.push("framesRendered expected 222 got " + sample1.framesRendered);
  if (sample1.framesSubmitted !== 333) errs.push("framesSubmitted expected 333 got " + sample1.framesSubmitted);
  if (sample1.framesDroppedWaitingKeyframe !== 444) errs.push("framesDroppedWaitingKeyframe expected 444 got " + sample1.framesDroppedWaitingKeyframe);
  if (sample1.lanUnrecoverable !== 555) errs.push("lanUnrecoverable expected 555 got " + sample1.lanUnrecoverable);
  if (sample1.decoderRecoveries !== 666) errs.push("decoderRecoveries expected 666 got " + sample1.decoderRecoveries);
  if (sample1.waitingForKeyframe !== true) errs.push("waitingForKeyframe expected true");

  // Second distinct payload: non-LAN, paused, background, fallback workMode, different counters
  const sample2 = runIndexMapping(mapperFn, {{
    session: 'paused',
    lifecycle: 'background',
    surface: 'attached',
    transport: 'usb',
    workMode: 0,
    framesReceived: 901,
    decoderRendered: 802,
    decoderSubmitted: 703,
    decoderWaitingKeyframeDrops: 604,
    lanUnrecoverable: 505,
    decoderRecoveries: 406,
    decoderWaitingForKeyframe: false
  }}, {{
    lanSessionActive: false,
    currentWorkMode: 4,
    fps: 0
  }});
  if (sample2.isLanTransport !== false) errs.push("sample2 isLanTransport expected false");
  if (sample2.isStreaming !== false) errs.push("sample2 isStreaming expected false");
  if (sample2.inForegroundWithSurface !== false) errs.push("sample2 inForegroundWithSurface expected false");
  if (sample2.workMode !== 4) errs.push("sample2 workMode fallback expected 4 got " + sample2.workMode);
  if (sample2.framesReceived !== 901) errs.push("sample2 framesReceived expected 901 got " + sample2.framesReceived);
  if (sample2.framesRendered !== 802) errs.push("sample2 framesRendered expected 802 got " + sample2.framesRendered);
  if (sample2.waitingForKeyframe !== false) errs.push("sample2 waitingForKeyframe expected false");
  return errs;
}}

// Positive check on real Index.ets mapping
{{
  const realErrors = verifyIndexMapper(realIndexMapper);
  check(realErrors.length === 0, "index_value_sources",
        "real Index.ets mapping errors: " + realErrors.join("; "));
  if (realErrors.length === 0) {{
    print("PASS [index_value_sources] Index.ets maps framesReceived=111 (parsed.framesReceived) and framesRendered=222 (parsed.decoderRendered) plus all 11 other sources accurately");
  }}
}}

// Negative self-check: swapping framesReceived <-> framesRendered MUST FAIL validation
{{
  const swappedErrors = verifyIndexMapper(swappedIndexMapper);
  check(swappedErrors.length >= 2, "index_swap_negative_check",
        "swapped framesReceived<->framesRendered must fail validation, got errors=" + swappedErrors.length);
  if (swappedErrors.length >= 2) {{
    print("PASS [index_swap_negative_check] Swapping framesReceived<->framesRendered failed validation as expected (" + swappedErrors.length + " mismatches caught)");
  }}
}}
"""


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
check(DISPLAY_RECENT_ACTIVITY_WINDOW_MS === 1500, "constants", "1.5s recent activity window");
check(DISPLAY_MAX_AUTO_RECONNECT_ATTEMPTS === 1, "constants", "max 1 auto reconnect attempt");
check(DISPLAY_HEALTHY_RESET_MIN_FRAMES === 30, "constants", "min 30 rendered frames for healthy reset");
check(DISPLAY_HEALTHY_RESET_MIN_DURATION_MS === 5000, "constants", "min 5000ms for healthy reset");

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

// 4. USB transport: gets SINGLE bounded 2.5s local recovery grace and checks framesReceived only
{
  const wd = new DisplayRecoveryWatchdog();
  wd.reset(1000);
  wd.evaluateRenderDead(makeSample({ nowMs: 1000, isLanTransport: false, framesRendered: 100 }));
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 2600, isLanTransport: false, fps: 0, framesReceived: 200, decoderRecoveries: 1
  })), "usb_single_grace", "USB local recovery noted at 2600ms");
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 5000, isLanTransport: false, fps: 0, framesReceived: 300, decoderRecoveries: 1
  })), "usb_single_grace", "USB grace prevents premature 4s reconnect");
  // 2nd decoder recovery MUST NOT extend grace again!
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 5050, isLanTransport: false, fps: 0, framesReceived: 310, decoderRecoveries: 2
  })), "usb_single_grace", "USB 2nd recovery still inside original grace");
  check(wd.evaluateRenderDead(makeSample({
    nowMs: 5100, isLanTransport: false, fps: 0, framesReceived: 320, decoderRecoveries: 3
  })), "usb_single_grace", "USB triggers reconnect at 5100ms (no infinite grace extension)");

  const wdUsbActivity = new DisplayRecoveryWatchdog();
  wdUsbActivity.reset(1000);
  wdUsbActivity.evaluateRenderDead(makeSample({ nowMs: 1000, isLanTransport: false, framesRendered: 100 }));
  check(!wdUsbActivity.evaluateRenderDead(makeSample({
    nowMs: 5000, isLanTransport: false, fps: 0,
    framesSubmitted: 250, framesDroppedWaitingKeyframe: 50, lanUnrecoverable: 10
  })), "usb_activity_guard", "USB ignores LAN-only activity fields when framesReceived is unchanged");
  check(wdUsbActivity.evaluateRenderDead(makeSample({
    nowMs: 9000, isLanTransport: false, fps: 0, framesReceived: 101
  })), "usb_activity_guard", "USB triggers reconnect at 4s once framesReceived advances");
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

// 9. Stale cumulative receive (1 frame early, then static desktop) MUST NOT false-trigger
{
  const wd = new DisplayRecoveryWatchdog();
  wd.reset(1000);
  wd.evaluateRenderDead(makeSample({ nowMs: 1000, isLanTransport: false, framesRendered: 100, framesReceived: 100 }));
  // 1 frame arrives at t=1200ms
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 1200, isLanTransport: false, fps: 0, framesRendered: 100, framesReceived: 101
  })), "stale_cumulative_rx", "1 early frame does not trigger at 200ms");
  // Desktop completely static afterwards; no new frames arrive
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 5000, isLanTransport: false, fps: 0, framesRendered: 100, framesReceived: 101
  })), "stale_cumulative_rx", "stale framesReceived delta > 1500ms ago must NOT trigger renderDead");
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 9000, isLanTransport: false, fps: 0, framesRendered: 100, framesReceived: 101
  })), "stale_cumulative_rx", "still static at 9000ms must NOT trigger renderDead");
}

// 10. Counter regression / reset to zero and equality unchanged MUST NOT trigger renderDead
{
  const wd = new DisplayRecoveryWatchdog();
  wd.reset(1000);
  wd.evaluateRenderDead(makeSample({ nowMs: 1000, isLanTransport: false, framesRendered: 100, framesReceived: 100 }));
  wd.evaluateRenderDead(makeSample({ nowMs: 4000, isLanTransport: false, fps: 0, framesRendered: 100, framesReceived: 150 }));
  // Counter resets to zero at t=5000ms (within 1500ms of t=4000 activity)
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 5000, isLanTransport: false, fps: 0, framesRendered: 100, framesReceived: 0
  })), "counter_regression", "counter reset to 0 must NOT trigger renderDead");
  // Equality unchanged afterwards
  check(!wd.evaluateRenderDead(makeSample({
    nowMs: 6000, isLanTransport: false, fps: 0, framesRendered: 100, framesReceived: 0
  })), "counter_regression", "equal counters after reset must NOT trigger renderDead");
}

// 11. DisplayAutoReconnectPolicy: single-frame recovery MUST NOT clear attempts
{
  const policy = new DisplayAutoReconnectPolicy();
  check(policy.consumeAutoReconnectAttempt(true) === true, "auto_reconnect_single_frame", "1st auto reconnect allowed");
  check(policy.getAttempts() === 1, "auto_reconnect_single_frame", "attempts=1 after consume");

  // Single frame renders after soft reconnect -> MUST NOT reset attempts!
  check(policy.observeRenderSample({
    nowMs: 2000, isStreaming: true, inForegroundWithSurface: true,
    reconnectPending: false, renderDead: false, renderActive: true,
    framesRendered: 1, decoderRecoveries: 1
  }) === false, "auto_reconnect_single_frame", "1 frame does not reset attempts");
  // Static after 1 frame (renderActive becomes false) -> MUST NOT reset attempts!
  check(policy.observeRenderSample({
    nowMs: 7500, isStreaming: true, inForegroundWithSurface: true,
    reconnectPending: false, renderDead: false, renderActive: false,
    framesRendered: 1, decoderRecoveries: 1
  }) === false, "auto_reconnect_single_frame", "static after 1 frame does not reset attempts");
  // 2nd stall occurs -> MUST NOT auto reconnect again!
  check(policy.consumeAutoReconnectAttempt(true) === false, "auto_reconnect_single_frame", "2nd auto reconnect blocked");
  check(policy.getAttempts() === 1, "auto_reconnect_single_frame", "attempts remains 1");
}

// 12. DisplayAutoReconnectPolicy: sustained healthy rendering (>=30 frames AND >=5000ms) resets attempts
{
  const policy = new DisplayAutoReconnectPolicy();
  check(policy.consumeAutoReconnectAttempt(true) === true, "auto_reconnect_healthy_reset", "consume 1");

  // Start healthy window at t=1000, rendered=10, recoveries=1
  check(policy.observeRenderSample({
    nowMs: 1000, isStreaming: true, inForegroundWithSurface: true,
    reconnectPending: false, renderDead: false, renderActive: true,
    framesRendered: 10, decoderRecoveries: 1
  }) === false, "auto_reconnect_healthy_reset", "window start");

  // 30 frames in 2000ms (duration too short) -> does NOT reset
  check(policy.observeRenderSample({
    nowMs: 3000, isStreaming: true, inForegroundWithSurface: true,
    reconnectPending: false, renderDead: false, renderActive: true,
    framesRendered: 40, decoderRecoveries: 1
  }) === false, "auto_reconnect_healthy_reset", "duration < 5000ms does not reset");

  // 5000ms elapsed with only 29 frames -> does NOT reset
  check(policy.observeRenderSample({
    nowMs: 6000, isStreaming: true, inForegroundWithSurface: true,
    reconnectPending: false, renderDead: false, renderActive: true,
    framesRendered: 39, decoderRecoveries: 1
  }) === false, "auto_reconnect_healthy_reset", "frames < 30 does not reset");

  // A decoder recovery interrupts the healthy window -> restarts window
  check(policy.observeRenderSample({
    nowMs: 6500, isStreaming: true, inForegroundWithSurface: true,
    reconnectPending: false, renderDead: false, renderActive: true,
    framesRendered: 45, decoderRecoveries: 2
  }) === false, "auto_reconnect_healthy_reset", "decoder recovery interrupts window");

  // 4999ms after interruption with +30 frames -> still does NOT reset
  check(policy.observeRenderSample({
    nowMs: 11499, isStreaming: true, inForegroundWithSurface: true,
    reconnectPending: false, renderDead: false, renderActive: true,
    framesRendered: 75, decoderRecoveries: 2
  }) === false, "auto_reconnect_healthy_reset", "4999ms after recovery does not reset");

  // 5000ms after interruption with +30 frames and no new recovery -> RESETS!
  check(policy.observeRenderSample({
    nowMs: 11500, isStreaming: true, inForegroundWithSurface: true,
    reconnectPending: false, renderDead: false, renderActive: true,
    framesRendered: 75, decoderRecoveries: 2
  }) === true, "auto_reconnect_healthy_reset", "sustained healthy rendering resets budget");
  check(policy.getAttempts() === 0, "auto_reconnect_healthy_reset", "attempts reset to 0");
  check(policy.consumeAutoReconnectAttempt(true) === true, "auto_reconnect_healthy_reset", "can reconnect again after healthy reset");
}

// 13. DisplayAutoReconnectPolicy: manual reconnect / new physical link resets attempts
{
  const policy = new DisplayAutoReconnectPolicy();
  check(policy.consumeAutoReconnectAttempt(true) === true, "auto_reconnect_manual_reset", "consume 1");
  check(policy.consumeAutoReconnectAttempt(true) === false, "auto_reconnect_manual_reset", "blocked before reset");
  policy.resetForNewLinkOrManualReconnect();
  check(policy.getAttempts() === 0, "auto_reconnect_manual_reset", "attempts reset to 0");
  check(policy.consumeAutoReconnectAttempt(true) === true, "auto_reconnect_manual_reset", "allowed after manual/new-link reset");
}
"""

JS_EPILOGUE = r"""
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
    if "this.autoReconnectAttempts = 0;" in index_src:
        print(
            "FAIL [index_auto_reconnect_reset] Index.ets must not directly zero "
            "this.autoReconnectAttempts = 0; route resets through DisplayAutoReconnectPolicy"
        )
        return 1
    if "this.displayAutoReconnectPolicy.observeRenderSample(" not in index_src:
        print(
            "FAIL [index_auto_reconnect_wiring] Index.ets does not call "
            "displayAutoReconnectPolicy.observeRenderSample"
        )
        return 1
    if "this.displayAutoReconnectPolicy.consumeAutoReconnectAttempt(" not in index_src:
        print(
            "FAIL [index_auto_reconnect_wiring] Index.ets does not call "
            "displayAutoReconnectPolicy.consumeAutoReconnectAttempt"
        )
        return 1
    print("PASS [index_auto_reconnect_wiring] Index.ets delegates auto-reconnect budget to DisplayAutoReconnectPolicy")

    # Step 2: Extract real Index.ets mapping block and construct a mutated copy
    # with framesReceived <-> framesRendered swapped for the negative self-test.
    real_block_js = extract_index_mapping_block(index_src)
    swapped_block_js = re.sub(
        r"framesReceived\s*:\s*receivedNow",
        "framesReceived: __TMP_RENDERED__",
        real_block_js,
        count=1,
    )
    swapped_block_js = re.sub(
        r"framesRendered\s*:\s*renderedNow",
        "framesRendered: receivedNow",
        swapped_block_js,
        count=1,
    )
    swapped_block_js = swapped_block_js.replace("__TMP_RENDERED__", "renderedNow")
    if swapped_block_js == real_block_js:
        print(
            "FAIL [index_swap_negative_check] Failed to synthesize swapped "
            "framesReceived<->framesRendered mapping from Index.ets"
        )
        return 1

    # Step 3: Execute real DisplayRecoveryWatchdog.ets + Index.ets value-source checks in JS engine
    transpiled = transpile_watchdog_ets_to_js(watchdog_src)
    resolve_surface_js = extract_resolve_surface_generation_js(
        TRANSITION_ETS.read_text(encoding="utf-8")
    )
    prelude = 'if (typeof print === "undefined") { var print = console.log; }\n'
    mapping_js = build_mapping_verification_js(real_block_js, swapped_block_js)
    full_js = (
        prelude
        + transpiled
        + "\n"
        + resolve_surface_js
        + "\n"
        + JS_HARNESS
        + "\n"
        + mapping_js
        + "\n"
        + JS_EPILOGUE
    )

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
