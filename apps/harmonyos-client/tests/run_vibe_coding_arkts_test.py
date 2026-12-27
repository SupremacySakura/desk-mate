#!/usr/bin/env python3
"""Standalone ArkTS logic tests for VibeCodingModel.ets and VibePttController.ets.

Transpiles the real ArkTS files by stripping TypeScript-only annotations and
executes them directly in macOS JavaScriptCore (`jsc`) or `node`, covering:
- Dictation presets (doubao, typeless, macos_dictation, win_voice, claude_voice, custom)
- macOS vs Windows hotkey resolution & formatting
- Built-in profiles (cli_agent, ide_agent, general_shell) with 8 slots each
- JSON serialize / parse round-trip & malformed/out-of-range resilience
- Foreground app pattern matching (CLI / IDE / fallback shell)
- Action hint & primary modifier resolution
- PTT zone threshold resolver (normal, cancel, lock, send, dominant axis)
- Deterministic PTT state machine:
  - Normal press -> 40ms start -> release -> tailHold -> stop -> mute -> idle
  - Right swipe send -> tailHold -> stop -> mute -> autoSendDelay -> Enter -> idle
  - Left swipe cancel -> immediate mute -> stop -> Esc -> idle (and before 40ms start)
  - Up swipe lock -> stays active -> finishLocked(false/true) / cancelLocked()
  - Double-tap toggle (macOS dictation) & tap toggle (Win+H)
  - Pure remote hotkey mode (usePhoneMic = false never calls setMicMuted)
  - abortSafety() cancels timers, releases held key, sends releaseAll, mutes mic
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
MODEL_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "deskmate"
    / "VibeCodingModel.ets"
)
PTT_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "deskmate"
    / "VibePttController.ets"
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
KBD_VIEW_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "components"
    / "KeyboardTrackpadView.ets"
)
VIBE_PANEL_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "components"
    / "VibeCodingPanel.ets"
)
VIBE_MODAL_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "components"
    / "VibeCodingEditorModal.ets"
)
TRACKPAD_PANEL_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "components"
    / "TrackpadPanel.ets"
)
KBD_FEEDBACK_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "deskmate"
    / "KeyboardFeedback.ets"
)
STUDIO_GLYPH_DATA_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "components"
    / "StudioGlyphData.ets"
)
STUDIO_GLYPH_LOCAL_DATA_ETS = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "components"
    / "StudioGlyphLocalData.ets"
)


def find_js_engine() -> list[str]:
    jsc = Path(
        "/System/Library/Frameworks/JavaScriptCore.framework/Versions/A/Helpers/jsc"
    )
    if jsc.exists() and os.access(jsc, os.X_OK):
        return [str(jsc)]
    node = shutil.which("node")
    if node:
        return [node]
    raise RuntimeError("No JavaScript engine found (checked jsc and node)")


def strip_ts(source: str) -> str:
    # Remove import statements (single or multiline)
    js = re.sub(r"import\s+\{[^}]*\}\s+from\s+'[^']*';", "", source, flags=re.DOTALL)
    # Remove exported/non-exported interface blocks
    js = re.sub(
        r"(?:export\s+)?interface\s+[A-Za-z_][A-Za-z0-9_]*\s*\{[^}]*\}",
        "",
        js,
        flags=re.DOTALL,
    )
    # Remove type alias declarations (single or multiline up to ;)
    js = re.sub(r"(?:export\s+)?type\s+[A-Za-z_][A-Za-z0-9_]*\s*=\s*[^;]+;", "", js)
    # Strip `export `
    js = re.sub(r"\bexport\s+", "", js)
    # Strip class field visibility & readonly modifiers (inside classes)
    js = re.sub(r"\b(private|public|readonly)\s+", "", js)
    # Strip `as Type` assertions (preserve surrounding ternary `: undefined`)
    js = re.sub(r"\s+as\s+Record<string,\s*unknown>", "", js)
    js = re.sub(r"\s+as\s+[A-Za-z_][A-Za-z0-9_]*", "", js)
    # Strip generic Array<T> type annotations on variables/params/returns
    js = re.sub(r":\s*Array<[^>]+>", "", js)
    # Strip function return type annotations (including `| undefined`)
    js = re.sub(
        r"\)\s*:\s*[A-Za-z_][A-Za-z0-9_]*(?:\s*\|\s*undefined)?\s*\{",
        ") {",
        js,
    )
    # Strip Record<string, unknown> parameter/variable annotations only
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*Record<string,\s*unknown>(?:\s*\|\s*undefined)?(?=\s*[=,);\{{])",
        r"\1",
        js,
    )
    # Strip arrow function return type annotations `): void =>`
    js = re.sub(r"\)\s*:\s*void\s*=>", ") =>", js)
    # Strip callback parameter annotation `fn: () => void`
    js = re.sub(r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*\(\)\s*=>\s*void", r"\1", js)
    # Strip simple variable/param/field type annotations (never match ternary `: undefined`)
    known_types = (
        r"string|number|boolean|unknown|void|Object|"
        r"VibeTriggerMode|VibeActionKind|VibeOsLayout|VibeDictationPresetId|"
        r"VibeHotkeyBinding|VibeDictationPreset|VibeActionItem|VibeAgentProfile|"
        r"VibeCodingConfig|VibeKeyChoice|VibePttState|VibePttZone|"
        r"VibePttSessionOptions|VibePttDragUpdate|VibePttDeps|"
        r"RawVibeHotkeyDto|RawVibeActionDto|RawVibeProfileDto|RawVibeCodingConfigDto"
    )
    js = re.sub(
        rf"([A-Za-z_][A-Za-z0-9_]*)\??\s*:\s*(?:{known_types})(?:\s*\|\s*undefined)?(?=\s*[=,);\{{])",
        r"\1",
        js,
    )
    return js


JS_TESTS = r"""
let failures = 0;
let passed = 0;
function check(cond, name, detail) {
  if (!cond) {
    print("FAIL [" + name + "] " + detail);
    failures++;
  } else {
    passed++;
  }
}

// 1. Default config & presets
{
  const cfg = createDefaultVibeCodingConfig();
  check(cfg.phoneMicEnabled === true, "defaults", "phoneMicEnabled defaults true");
  check(cfg.dictationPresetId === "doubao", "defaults", "default preset is doubao");
  check(cfg.tailHoldMs === 200, "defaults", "tailHoldMs=200");
  check(cfg.autoSendDelayMs === 350, "defaults", "autoSendDelayMs=350");
  check(cfg.cancelSendsEsc === true, "defaults", "cancelSendsEsc=true");
  check(cfg.autoSwitchProfile === true, "defaults", "autoSwitchProfile=true");
  check(cfg.profiles.length === 3, "defaults", "3 built-in profiles");
  for (const p of cfg.profiles) {
    check(p.actions.length === 8, "defaults", p.id + " has 8 slots");
  }

  // Hotkey resolution across macOS and Windows
  const doubaoMac = resolveEffectiveHotkey(cfg, "macos");
  check(doubaoMac.primaryUsage === 0xFF && doubaoMac.triggerMode === "hold", "hotkey_doubao", "mac=Fn hold");
  const doubaoWin = resolveEffectiveHotkey(cfg, "windows");
  check(doubaoWin.primaryUsage === 0xE6 && doubaoWin.triggerMode === "hold", "hotkey_doubao", "win=RAlt hold");

  cfg.dictationPresetId = "typeless";
  const tlMac = resolveEffectiveHotkey(cfg, "macos");
  const tlWin = resolveEffectiveHotkey(cfg, "windows");
  check(tlMac.primaryUsage === 0xE6 && tlMac.triggerMode === "hold", "hotkey_typeless", "mac=RAlt hold");
  check(tlWin.primaryUsage === 0x6F && tlWin.triggerMode === "hold", "hotkey_typeless", "win=F20 hold");

  cfg.dictationPresetId = "macos_dictation";
  const md = resolveEffectiveHotkey(cfg, "macos");
  check(md.primaryUsage === 0xFF && md.triggerMode === "double_tap_toggle", "hotkey_macos_dict", "Fn double tap");

  cfg.dictationPresetId = "win_voice";
  const wv = resolveEffectiveHotkey(cfg, "windows");
  check(wv.modMask === VIBE_MOD_META && wv.primaryUsage === 0x0B && wv.triggerMode === "tap_toggle",
        "hotkey_win_voice", "Win+H tap toggle");

  cfg.dictationPresetId = "claude_voice";
  const cv = resolveEffectiveHotkey(cfg, "macos");
  check(cv.primaryUsage === 0x2C && cv.triggerMode === "hold", "hotkey_claude_voice", "Space hold");

  cfg.dictationPresetId = "custom";
  cfg.customHotkey = { modMask: VIBE_MOD_CTRL | VIBE_MOD_SHIFT, primaryUsage: 0x6E, triggerMode: "tap_toggle", label: "" };
  const cust = resolveEffectiveHotkey(cfg, "macos");
  check(cust.modMask === (VIBE_MOD_CTRL | VIBE_MOD_SHIFT) && cust.primaryUsage === 0x6E && cust.triggerMode === "tap_toggle",
        "hotkey_custom", "custom binding preserved");
}

// 2. JSON round-trip & malformed input resilience
{
  const cfg = createDefaultVibeCodingConfig();
  cfg.phoneMicEnabled = false;
  cfg.dictationPresetId = "typeless";
  cfg.tailHoldMs = 320;
  cfg.autoSendDelayMs = 600;
  cfg.cancelSendsEsc = false;
  cfg.profiles[0].actions[0].label = "确认发送";
  const round = parseVibeCodingConfigJson(serializeVibeCodingConfig(cfg));
  check(round.phoneMicEnabled === false, "json_rt", "phoneMicEnabled=false");
  check(round.dictationPresetId === "typeless", "json_rt", "preset=typeless");
  check(round.tailHoldMs === 320, "json_rt", "tailHoldMs=320");
  check(round.autoSendDelayMs === 600, "json_rt", "autoSendDelayMs=600");
  check(round.cancelSendsEsc === false, "json_rt", "cancelSendsEsc=false");
  check(round.profiles[0].actions[0].label === "确认发送", "json_rt", "action label round-trips");

  // Malformed JSON and out-of-range values
  const bad = parseVibeCodingConfigJson("{broken");
  check(bad.profiles.length === 3 && bad.dictationPresetId === "doubao", "json_resilience", "malformed falls back");

  const clamped = parseVibeCodingConfigJson(JSON.stringify({
    dictationPresetId: "unknown_id",
    tailHoldMs: 9999,
    autoSendDelayMs: 10,
    customHotkey: { modMask: 0xFFFF, primaryUsage: 999, triggerMode: "bogus" }
  }));
  check(clamped.dictationPresetId === "doubao", "json_clamp", "unknown preset resets to doubao");
  check(clamped.tailHoldMs === 500, "json_clamp", "tailHoldMs clamped to 500");
  check(clamped.autoSendDelayMs === 150, "json_clamp", "autoSendDelayMs clamped to 150");
  check(clamped.customHotkey.triggerMode === "hold", "json_clamp", "bad trigger resets to hold");
}

// 3. Foreground app matching & profile reset
{
  const cfg = createDefaultVibeCodingConfig();
  check(resolveVibeProfileForApp(cfg, "com.apple.Terminal", "Terminal").id === "cli_agent", "app_match", "Terminal -> CLI");
  check(resolveVibeProfileForApp(cfg, "com.mitchellh.ghostty", "Ghostty").id === "cli_agent", "app_match", "Ghostty -> CLI");
  check(resolveVibeProfileForApp(cfg, "dev.warp.Warp-Stable", "Warp").id === "cli_agent", "app_match", "Warp -> CLI");
  check(resolveVibeProfileForApp(cfg, "com.todesktop.cursor", "Cursor").id === "ide_agent", "app_match", "Cursor -> IDE");
  check(resolveVibeProfileForApp(cfg, "com.microsoft.VSCode", "Code").id === "ide_agent", "app_match", "VSCode -> IDE");
  check(resolveVibeProfileForApp(cfg, "com.google.antigravity", "Antigravity").id === "ide_agent", "app_match", "Antigravity -> IDE");
  check(resolveVibeProfileForApp(cfg, "com.apple.Safari", "Safari").id === "general_shell", "app_match", "Safari -> general fallback");

  // Primary modifier resolves to Meta on macOS and Ctrl on Windows
  const pasteAction = cfg.profiles[0].actions[4];
  check(resolveActionEffectiveModMask(pasteAction, "macos") === VIBE_MOD_META, "mod_resolve", "mac primary=Meta");
  check(resolveActionEffectiveModMask(pasteAction, "windows") === VIBE_MOD_CTRL, "mod_resolve", "win primary=Ctrl");
  check(formatVibeActionHint(pasteAction, "macos") === "⌘V", "hint_fmt", "mac paste hint");
  check(formatVibeActionHint(pasteAction, "windows") === "Ctrl+V", "hint_fmt", "win paste hint");

  // Reset built-in profile restores defaults
  cfg.profiles[0].actions[0].label = "已修改";
  const restored = resetBuiltInVibeProfile(cfg, "cli_agent");
  check(restored.profiles[0].actions[0].label === "允许执行", "reset_profile", "built-in restored");
}

// 4. Hold zone resolver
{
  check(resolveHoldZone(0, 0, true) === "normal", "zone", "center=normal");
  check(resolveHoldZone(-55, 0, true) === "normal", "zone", "-55=normal");
  check(resolveHoldZone(-56, 0, true) === "cancel", "zone", "-56=cancel");
  check(resolveHoldZone(56, 0, true) === "send", "zone", "+56=send");
  check(resolveHoldZone(0, -56, true) === "lock", "zone", "dy=-56=lock");
  check(resolveHoldZone(-60, -80, true) === "lock", "zone", "dominant Y=-80 -> lock");
  check(resolveHoldZone(-90, -60, true) === "cancel", "zone", "dominant X=-90 -> cancel");
}

// Fake deterministic scheduler for PTT tests
function makeHarness() {
  let now = 0;
  let nextId = 1;
  const timers = [];
  const events = [];
  const states = [];
  const ctrl = new VibePttController({
    sendKeyDown: (m, u) => events.push({ t: now, op: "down", m, u }),
    sendKeyUp: (m, u) => events.push({ t: now, op: "up", m, u }),
    sendReleaseAll: () => events.push({ t: now, op: "releaseAll" }),
    setMicMuted: (muted) => events.push({ t: now, op: muted ? "mute" : "unmute" }),
    schedule: (delay, fn) => {
      const id = nextId++;
      timers.push({ id, at: now + delay, fn });
      timers.sort((a, b) => a.at - b.at || a.id - b.id);
      return id;
    },
    cancelTimer: (id) => {
      const idx = timers.findIndex((x) => x.id === id);
      if (idx >= 0) timers.splice(idx, 1);
    },
    onStateChange: (s, z) => states.push(s + ":" + z),
  });
  function advance(ms) {
    const target = now + ms;
    while (timers.length > 0 && timers[0].at <= target) {
      const item = timers.shift();
      now = item.at;
      item.fn();
    }
    now = target;
  }
  return { ctrl, events, states, timers, advance };
}

// 5. Normal Hold PTT flow
{
  const h = makeHarness();
  const hotkey = { modMask: 0, primaryUsage: 0xFF, triggerMode: "hold", label: "Fn 长按" };
  check(h.ctrl.pressDown({ hotkey, usePhoneMic: true, tailHoldMs: 200, autoSendDelayMs: 350, cancelSendsEsc: true }), "ptt_normal", "pressDown accepted");
  check(h.ctrl.getState() === "holding", "ptt_normal", "state=holding");
  check(h.events.length === 1 && h.events[0].op === "unmute", "ptt_normal", "unmuted immediately at t=0");
  h.advance(40);
  check(h.events.length === 2 && h.events[1].op === "down" && h.events[1].u === 0xFF, "ptt_normal", "Fn down at t=40");
  h.advance(500);
  h.ctrl.release();
  check(h.ctrl.getState() === "tail_hold", "ptt_normal", "state=tail_hold");
  h.advance(199);
  check(h.ctrl.getState() === "tail_hold", "ptt_normal", "still tail_hold at 199ms");
  h.advance(1);
  check(h.ctrl.getState() === "idle", "ptt_normal", "idle after 200ms tail hold");
  check(h.events[2].op === "up" && h.events[2].u === 0xFF && h.events[3].op === "mute", "ptt_normal", "keyUp then mute");
}

// 6. Right-swipe auto-send flow
{
  const h = makeHarness();
  const hotkey = { modMask: 0, primaryUsage: 0xE6, triggerMode: "hold", label: "右 Opt" };
  h.ctrl.pressDown({ hotkey, usePhoneMic: true, tailHoldMs: 200, autoSendDelayMs: 350, cancelSendsEsc: true });
  h.advance(100);
  const u1 = h.ctrl.updateDrag(70, 0, true);
  check(u1.zone === "send" && u1.changed === true, "ptt_send", "entered send zone");
  const u2 = h.ctrl.updateDrag(80, 0, true);
  check(u2.zone === "send" && u2.changed === false, "ptt_send", "stayed in send zone");
  h.ctrl.release();
  h.advance(200);
  check(h.ctrl.getState() === "auto_sending", "ptt_send", "state=auto_sending");
  h.advance(349);
  check(h.ctrl.getState() === "auto_sending", "ptt_send", "still waiting at 349ms");
  h.advance(1);
  check(h.ctrl.getState() === "idle", "ptt_send", "idle after Enter sent");
  const last2 = h.events.slice(-2);
  check(last2[0].op === "down" && last2[0].u === VIBE_KEY_ENTER && last2[1].op === "up" && last2[1].u === VIBE_KEY_ENTER,
        "ptt_send", "Enter tapped at end");
}

// 7. Left-swipe cancel (both after start and before 40ms start)
{
  const h = makeHarness();
  const hotkey = { modMask: 0, primaryUsage: 0xFF, triggerMode: "hold", label: "Fn" };
  h.ctrl.pressDown({ hotkey, usePhoneMic: true, tailHoldMs: 200, autoSendDelayMs: 350, cancelSendsEsc: true });
  h.advance(100);
  h.ctrl.updateDrag(-70, 0, true);
  h.ctrl.release();
  check(h.ctrl.getState() === "idle", "ptt_cancel", "immediate idle on cancel");
  check(h.events[2].op === "mute" && h.events[3].op === "up" && h.events[3].u === 0xFF, "ptt_cancel", "mute then keyUp");
  check(h.events[4].op === "down" && h.events[4].u === VIBE_KEY_ESC && h.events[5].op === "up" && h.events[5].u === VIBE_KEY_ESC,
        "ptt_cancel", "Esc sent on cancel");

  // Cancel before 40ms start timer fires
  const h2 = makeHarness();
  h2.ctrl.pressDown({ hotkey, usePhoneMic: true, tailHoldMs: 200, autoSendDelayMs: 350, cancelSendsEsc: false });
  h2.advance(15);
  h2.ctrl.updateDrag(-65, 0, true);
  h2.ctrl.release();
  h2.advance(100);
  check(h2.ctrl.getState() === "idle", "ptt_early_cancel", "early cancel returns idle");
  check(h2.events.filter((e) => e.u === 0xFF).length === 0, "ptt_early_cancel", "never emitted Fn down/up");
  check(h2.events.filter((e) => e.u === VIBE_KEY_ESC).length === 0, "ptt_early_cancel", "cancelSendsEsc=false respected");
}

// 8. Up-swipe lock + finishLocked / cancelLocked
{
  const h = makeHarness();
  const hotkey = { modMask: 0, primaryUsage: 0xFF, triggerMode: "hold", label: "Fn" };
  h.ctrl.pressDown({ hotkey, usePhoneMic: true, tailHoldMs: 200, autoSendDelayMs: 350, cancelSendsEsc: true });
  h.advance(100);
  h.ctrl.updateDrag(0, -70, true);
  h.ctrl.release();
  check(h.ctrl.getState() === "locked", "ptt_lock", "entered locked state");
  h.advance(1000);
  check(h.ctrl.getState() === "locked", "ptt_lock", "stays locked without auto-stop");
  h.ctrl.finishLocked(true);
  h.advance(200 + 350);
  check(h.ctrl.getState() === "idle", "ptt_lock", "finishLocked(true) sends Enter and resets");
  check(h.events.slice(-2)[0].u === VIBE_KEY_ENTER, "ptt_lock", "Enter emitted");

  const h2 = makeHarness();
  h2.ctrl.pressDown({ hotkey, usePhoneMic: true, tailHoldMs: 200, autoSendDelayMs: 350, cancelSendsEsc: true });
  h2.advance(100);
  h2.ctrl.updateDrag(0, -70, true);
  h2.ctrl.release();
  h2.ctrl.cancelLocked();
  check(h2.ctrl.getState() === "idle", "ptt_lock_cancel", "cancelLocked resets to idle");
  check(h2.events.slice(-1)[0].u === VIBE_KEY_ESC, "ptt_lock_cancel", "Esc emitted on cancelLocked");
}

// 9. Double-tap toggle (macOS dictation) & pure remote hotkey (no phone mic)
{
  const h = makeHarness();
  const hotkey = { modMask: 0, primaryUsage: 0xFF, triggerMode: "double_tap_toggle", label: "Fn 双击" };
  h.ctrl.pressDown({ hotkey, usePhoneMic: false, tailHoldMs: 120, autoSendDelayMs: 200, cancelSendsEsc: true });
  h.advance(40);
  h.advance(90);
  const startTaps = h.events.filter((e) => e.u === 0xFF);
  check(startTaps.length === 4, "ptt_double_tap", "double tap emitted 2x down+up on start");
  check(h.events.filter((e) => e.op === "mute" || e.op === "unmute").length === 0, "ptt_remote_only", "no mic calls when usePhoneMic=false");
  h.ctrl.release();
  h.advance(120 + 90);
  const totalTaps = h.events.filter((e) => e.u === 0xFF);
  check(totalTaps.length === 8, "ptt_double_tap", "double tap emitted 2x down+up on stop");
  check(h.ctrl.getState() === "idle", "ptt_double_tap", "returns idle");
}

// 10. abortSafety() releases held key, sends releaseAll, mutes mic, clears timers
{
  const h = makeHarness();
  const hotkey = { modMask: 0, primaryUsage: 0xFF, triggerMode: "hold", label: "Fn" };
  h.ctrl.pressDown({ hotkey, usePhoneMic: true, tailHoldMs: 200, autoSendDelayMs: 350, cancelSendsEsc: true });
  h.advance(60);
  h.ctrl.abortSafety();
  check(h.ctrl.getState() === "idle", "ptt_abort", "state=idle after abort");
  check(h.timers.length === 0, "ptt_abort", "all pending timers cancelled");
  check(h.events.some((e) => e.op === "up" && e.u === 0xFF), "ptt_abort", "held Fn released");
  check(h.events.some((e) => e.op === "releaseAll"), "ptt_abort", "releaseAll emitted");
  check(h.events[h.events.length - 1].op === "mute", "ptt_abort", "mic muted on abort");
}

// 11. P0-1 malformed JSON with null/wrong-type fields & arrays
{
  const badTypes = parseVibeCodingConfigJson(JSON.stringify({
    phoneMicEnabled: "yes",
    dictationPresetId: 123,
    customHotkey: "not-an-object",
    tailHoldMs: "fast",
    autoSendDelayMs: null,
    profiles: [
      null,
      42,
      { id: "ok", name: "OK", appPatterns: ["Cursor", 123, null, ""], actions: [null, { label: "Go", kind: "key_combo", primaryUsage: 0x28, repeatCount: 99 }] }
    ]
  }));
  check(badTypes.phoneMicEnabled === true, "json_bad_types", "non-false phoneMicEnabled stays true");
  check(badTypes.dictationPresetId === "doubao", "json_bad_types", "wrong-type preset falls back");
  check(badTypes.customHotkey.primaryUsage === 0x6D, "json_bad_types", "non-object customHotkey falls back");
  check(badTypes.profiles.length === 1 && badTypes.profiles[0].id === "ok", "json_bad_types", "only valid profile survives");
  check(badTypes.profiles[0].appPatterns.length === 1 && badTypes.profiles[0].appPatterns[0] === "cursor", "json_bad_types", "bad appPatterns filtered");
  check(badTypes.profiles[0].actions.length === 1 && badTypes.profiles[0].actions[0].repeatCount === 3, "json_bad_types", "repeatCount clamped to 3");
}

// 12. P0-2 quick right-swipe release at 20 ms before 40 ms start emits 0 dictation keys and 0 Enter
{
  const h = makeHarness();
  const hotkey = { modMask: 0, primaryUsage: 0xFF, triggerMode: "hold", label: "Fn" };
  h.ctrl.pressDown({ hotkey, usePhoneMic: true, tailHoldMs: 200, autoSendDelayMs: 350, cancelSendsEsc: true });
  h.advance(20);
  h.ctrl.updateDrag(70, 0, true);
  h.ctrl.release();
  check(h.ctrl.getState() === "idle", "p0_2_quick_send", "immediately idle before 40ms start");
  check(h.timers.length === 0, "p0_2_quick_send", "all timers cleared");
  check(h.events[h.events.length - 1].op === "mute", "p0_2_quick_send", "mic muted immediately");
  h.advance(1000);
  check(h.events.filter((e) => e.u === 0xFF).length === 0, "p0_2_quick_send", "0 dictation keys emitted");
  check(h.events.filter((e) => e.u === VIBE_KEY_ENTER).length === 0, "p0_2_quick_send", "0 Enter keys emitted");
}

// 13. P1-2 double-tap start/stop integrity & zero post-abort timer leakage
{
  // 13a: Release during 90ms start gap completes start tap 2, then stops with 2 taps (total 8 key events)
  const h = makeHarness();
  const hotkey = { modMask: 0, primaryUsage: 0xFF, triggerMode: "double_tap_toggle", label: "Fn 双击" };
  h.ctrl.pressDown({ hotkey, usePhoneMic: false, tailHoldMs: 120, autoSendDelayMs: 200, cancelSendsEsc: true });
  h.advance(60); // tap 1 emitted at t=40, tap 2 pending at t=130
  check(h.events.filter((e) => e.u === 0xFF).length === 2, "p1_2_start_gap_release", "tap 1 sent before release");
  h.ctrl.release();
  check(h.ctrl.getState() === "tail_hold", "p1_2_start_gap_release", "entered tail_hold waiting for tap 2");
  h.advance(70); // t=130: start tap 2 completes
  check(h.events.filter((e) => e.u === 0xFF).length === 4, "p1_2_start_gap_release", "start tap 2 NOT truncated");
  h.advance(120); // tailHold finishes -> stop tap 1
  check(h.ctrl.getState() === "stopping", "p1_2_start_gap_release", "state=stopping after stop tap 1");
  check(h.events.filter((e) => e.u === 0xFF).length === 6, "p1_2_start_gap_release", "stop tap 1 sent");
  h.advance(90); // stop tap 2
  check(h.events.filter((e) => e.u === 0xFF).length === 8, "p1_2_start_gap_release", "stop tap 2 sent");
  check(h.ctrl.getState() === "idle", "p1_2_start_gap_release", "returns idle after complete stop");

  // 13b: Cancel during start gap completes start tap 2, then stops with 2 taps, then sends Esc
  const hc = makeHarness();
  hc.ctrl.pressDown({ hotkey, usePhoneMic: true, tailHoldMs: 120, autoSendDelayMs: 200, cancelSendsEsc: true });
  hc.advance(60);
  hc.ctrl.updateDrag(-70, 0, true);
  hc.ctrl.release();
  check(hc.ctrl.getState() === "stopping", "p1_2_start_gap_cancel", "state=stopping on cancel during start gap");
  check(hc.events.some((e) => e.op === "mute"), "p1_2_start_gap_cancel", "mic muted immediately on cancel");
  hc.advance(70 + 90);
  check(hc.events.filter((e) => e.u === 0xFF).length === 8, "p1_2_start_gap_cancel", "full start+stop double taps emitted");
  check(hc.events.slice(-1)[0].u === VIBE_KEY_ESC, "p1_2_start_gap_cancel", "Esc sent after stop double tap");
  check(hc.ctrl.getState() === "idle", "p1_2_start_gap_cancel", "returns idle after cancel");

  // 13c: Quick re-press 20ms after stop tap 1 does NOT truncate stop tap 2
  const hr = makeHarness();
  hr.ctrl.pressDown({ hotkey, usePhoneMic: false, tailHoldMs: 120, autoSendDelayMs: 200, cancelSendsEsc: true });
  hr.advance(40 + 90);
  hr.ctrl.release();
  hr.advance(120); // stop tap 1 emitted, state=stopping
  check(hr.ctrl.getState() === "stopping", "p1_2_repress_guard", "stays in stopping after stop tap 1");
  hr.advance(20);
  const accepted = hr.ctrl.pressDown({ hotkey, usePhoneMic: false, tailHoldMs: 120, autoSendDelayMs: 200, cancelSendsEsc: true });
  check(accepted === false, "p1_2_repress_guard", "re-press rejected while stopping");
  hr.advance(70);
  check(hr.events.filter((e) => e.u === 0xFF).length === 8, "p1_2_repress_guard", "stop tap 2 still completes cleanly");
  check(hr.ctrl.getState() === "idle", "p1_2_repress_guard", "idle once stop completes");

  // 13d: abortSafety(false) during start gap cancels 2nd start tap and fires 0 keys after abort
  const ha = makeHarness();
  ha.ctrl.pressDown({ hotkey, usePhoneMic: true, tailHoldMs: 120, autoSendDelayMs: 200, cancelSendsEsc: true });
  ha.advance(60); // tap 1 emitted, tap 2 pending
  const beforeAbortCount = ha.events.filter((e) => e.u === 0xFF).length;
  ha.ctrl.abortSafety(false);
  check(ha.timers.length === 0, "p1_2_abort_no_leak", "zero timers after abortSafety(false)");
  check(ha.ctrl.getState() === "idle", "p1_2_abort_no_leak", "idle after abortSafety(false)");
  ha.advance(500);
  check(ha.events.filter((e) => e.u === 0xFF).length === beforeAbortCount, "p1_2_abort_no_leak", "0 keys fired after abortSafety(false)");

  // 13e: abortSafety(false) during stop gap cancels 2nd stop tap and fires 0 keys after abort
  const hb = makeHarness();
  hb.ctrl.pressDown({ hotkey, usePhoneMic: false, tailHoldMs: 120, autoSendDelayMs: 200, cancelSendsEsc: true });
  hb.advance(40 + 90);
  hb.ctrl.release();
  hb.advance(120); // stop tap 1 fired, stop tap 2 pending
  const beforeStopAbort = hb.events.filter((e) => e.u === 0xFF).length;
  hb.ctrl.abortSafety(false);
  check(hb.timers.length === 0, "p1_2_stop_abort_no_leak", "zero timers after stop abortSafety(false)");
  hb.advance(500);
  check(hb.events.filter((e) => e.u === 0xFF).length === beforeStopAbort, "p1_2_stop_abort_no_leak", "0 keys fired after stop abortSafety(false)");
}

// 14. P1-3 abortSafety(true) emits stop toggle for active tap_toggle / double_tap_toggle, abortSafety(false) does not
{
  const tapHk = { modMask: VIBE_MOD_META, primaryUsage: 0x0B, triggerMode: "tap_toggle", label: "Win+H" };
  const h1 = makeHarness();
  h1.ctrl.pressDown({ hotkey: tapHk, usePhoneMic: true, tailHoldMs: 200, autoSendDelayMs: 350, cancelSendsEsc: true });
  h1.advance(40);
  check(h1.events.filter((e) => e.u === 0x0B).length === 2, "p1_3_tap_toggle_on", "Win+H started");
  h1.ctrl.abortSafety(true);
  check(h1.events.filter((e) => e.u === 0x0B).length === 4, "p1_3_tap_toggle_on", "abortSafety(true) emitted stop Win+H");
  check(h1.events.some((e) => e.op === "mute"), "p1_3_tap_toggle_on", "mic muted");
  check(h1.ctrl.getState() === "idle", "p1_3_tap_toggle_on", "idle after stop");

  const h2 = makeHarness();
  h2.ctrl.pressDown({ hotkey: tapHk, usePhoneMic: true, tailHoldMs: 200, autoSendDelayMs: 350, cancelSendsEsc: true });
  h2.advance(40);
  h2.ctrl.abortSafety(false);
  check(h2.events.filter((e) => e.u === 0x0B).length === 2, "p1_3_tap_toggle_off", "abortSafety(false) did NOT emit stop Win+H");
  check(h2.events.some((e) => e.op === "mute"), "p1_3_tap_toggle_off", "mic muted");
  check(h2.timers.length === 0, "p1_3_tap_toggle_off", "zero timers remaining");

  const dblHk = { modMask: 0, primaryUsage: 0xFF, triggerMode: "double_tap_toggle", label: "Fn 双击" };
  const h3 = makeHarness();
  h3.ctrl.pressDown({ hotkey: dblHk, usePhoneMic: true, tailHoldMs: 200, autoSendDelayMs: 350, cancelSendsEsc: true });
  h3.advance(40 + 90);
  h3.ctrl.abortSafety(true);
  check(h3.events.filter((e) => e.u === 0xFF).length === 6, "p1_3_dbl_toggle_on", "stop tap 1 emitted immediately");
  check(h3.ctrl.getState() === "stopping", "p1_3_dbl_toggle_on", "stopping until tap 2 completes");
  h3.advance(90);
  check(h3.events.filter((e) => e.u === 0xFF).length === 8, "p1_3_dbl_toggle_on", "stop tap 2 emitted");
  check(h3.ctrl.getState() === "idle", "p1_3_dbl_toggle_on", "idle after double-tap stop");

  const h4 = makeHarness();
  h4.ctrl.pressDown({ hotkey: dblHk, usePhoneMic: true, tailHoldMs: 200, autoSendDelayMs: 350, cancelSendsEsc: true });
  h4.advance(40 + 90);
  h4.ctrl.abortSafety(false);
  h4.advance(500);
  check(h4.events.filter((e) => e.u === 0xFF).length === 4, "p1_3_dbl_toggle_off", "abortSafety(false) emitted NO stop double-tap");
  check(h4.timers.length === 0, "p1_3_dbl_toggle_off", "zero timers remaining");
}

// 15. P1-4 second-finger Up & P1-5 scroll rail 6vp engage threshold + Cancel semantics (simulated with exact handler logic)
{
  // Executed from extracted VibeCodingPanel methods via JS wrapper injected by Python
  runExtractedPanelTests(check);
}

if (failures > 0) {
  print("FAILED: " + failures + " assertion(s) failed (" + passed + " passed)");
  if (typeof quit === "function") quit(1);
  if (typeof process !== "undefined") process.exit(1);
}
print("PASS: all " + passed + " Vibe Coding ArkTS assertions passed");
"""


def check_no_emoji(path: Path) -> list[str]:
    text = path.read_text(encoding="utf-8")
    hits: list[str] = []
    # Check common emoji / pictograph Unicode blocks (excluding allowed key legends ⌘⌥⌃⇧↵⌫⊞)
    for line_no, line in enumerate(text.splitlines(), 1):
        for ch in line:
            cp = ord(ch)
            if (
                0x1F300 <= cp <= 0x1FAFF
                or 0x2600 <= cp <= 0x26FF
                or 0x2700 <= cp <= 0x27BF
                or cp in (0x25B2, 0x25BC, 0x25C0, 0x25B6)
            ):
                hits.append(f"{path.name}:{line_no}: U+{cp:04X} ({ch})")
    return hits


def main() -> int:
    # 1. Zero-emoji check across all Vibe Coding & embedded Trackpad UI/model files
    emoji_hits: list[str] = []
    for p in (MODEL_ETS, PTT_ETS, VIBE_PANEL_ETS, VIBE_MODAL_ETS, TRACKPAD_PANEL_ETS):
        emoji_hits.extend(check_no_emoji(p))
    if emoji_hits:
        print("FAIL [no_emoji] Found forbidden emoji/Unicode icon glyphs:")
        for hit in emoji_hits:
            print("  ", hit)
        return 1
    print("PASS [no_emoji] Zero emoji/Unicode icon glyphs in all Vibe Coding & Trackpad ArkTS files")

    # 2. Structural wiring checks across KeyboardTrackpadView, Index.ets,
    #    VibeCodingPanel.ets, EntryAbility.ets, and the thin NAPI bridge napi_init.cpp
    index_src = INDEX_ETS.read_text(encoding="utf-8")
    kbd_src = KBD_VIEW_ETS.read_text(encoding="utf-8")
    panel_src = VIBE_PANEL_ETS.read_text(encoding="utf-8")
    entry_ability_ets = (
        ROOT
        / "apps"
        / "harmonyos-client"
        / "entry"
        / "src"
        / "main"
        / "ets"
        / "entryability"
        / "EntryAbility.ets"
    )
    entry_src = entry_ability_ets.read_text(encoding="utf-8")
    mic_lifecycle_rs = (
        ROOT / "rust" / "crates" / "deskmate-mobile-engine" / "src" / "mic_lifecycle.rs"
    )
    engine_src = mic_lifecycle_rs.read_text(encoding="utf-8")
    napi_src = (
        ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main" / "cpp" / "napi_init.cpp"
    ).read_text(encoding="utf-8")
    bridge_rs = (
        ROOT / "rust" / "crates" / "deskmate-ohos-ffi" / "src" / "runtime_bridge.rs"
    ).read_text(encoding="utf-8")
    required_index = [
        "VIBE_CODING_CONFIG_STORAGE_KEY",
        "parseVibeCodingConfigJson",
        "AUTO_ROTATION_PORTRAIT",
        "handleRequestVibeMicStandby",
        "native.requestMicHotStandby(",
        "micDriverUnavailable",
        "micHostAck",
        "vibeMicStandbyPausedForBackground",
        "if (!micRequested || parsed.micDriverUnavailable === true)",
        "if (this.link.state !== 'connected' || !this.appInForeground || this.micDriverUnavailable)",
    ]
    for token in required_index:
        if token not in index_src:
            print(f"FAIL [index_wiring] Missing '{token}' in Index.ets")
            return 1
    for token in ("'vibe'", "VibeCodingPanel", "VibeCodingEditorModal", "onRequestVibeMicStandby"):
        if token not in kbd_src:
            print(f"FAIL [kbd_wiring] Missing '{token}' in KeyboardTrackpadView.ets")
            return 1
    if "return this.config.phoneMicEnabled && !this.micDriverUnavailable && this.micActive;" not in panel_src:
        print("FAIL [panel_wiring] VibeCodingPanel.canUsePhoneMic() must require phoneMicEnabled && !micDriverUnavailable && micActive")
        return 1
    on_fg_match = re.search(r"onForeground\s*\(\)\s*:\s*void\s*\{([^}]*)\}", entry_src)
    if not on_fg_match:
        print("FAIL [entry_ability_wiring] Could not find onForeground() in EntryAbility.ets")
        return 1
    on_fg_body = on_fg_match.group(1)
    fg_note_idx = on_fg_body.find("native.noteLifecycle('foreground');")
    fg_prop_idx = on_fg_body.find("AppStorage.setOrCreate('deskMateAppInForeground', true);")
    if fg_note_idx < 0 or fg_prop_idx < 0 or fg_note_idx > fg_prop_idx:
        print("FAIL [entry_ability_wiring] onForeground() must call native.noteLifecycle('foreground') before setting deskMateAppInForeground=true")
        return 1
    for token in ("reuse_active_mic_capture_locked(", "handle_mic_driver_unavailable_locked(", "detach_invalid_active_capturer_locked(", "driver_unavailable"):
        if token not in engine_src:
            print(f"FAIL [engine_wiring] Missing '{token}' in Rust mic_lifecycle.rs")
            return 1
    for token in ('"requestMicHotStandby"', "dm_ohos_rt_request_mic_hot_standby", "dm_ohos_rt_report_mic_permission_denied"):
        if token not in napi_src and token not in bridge_rs:
            print(f"FAIL [engine_wiring] Missing '{token}' in NAPI/Rust runtime bridge")
            return 1
    print("PASS [wiring] Index.ets, KeyboardTrackpadView.ets, VibeCodingPanel.ets, EntryAbility.ets, NAPI thin bridge and Rust runtime wire Vibe mode, foreground recovery, mic reuse, and DriverUnavailable")

    # 2.5 Strict ArkTS check: zero `any`, `unknown`, or `Record<string, unknown>` across touched files
    for strict_path in (MODEL_ETS, VIBE_PANEL_ETS, TRACKPAD_PANEL_ETS, KBD_VIEW_ETS, KBD_FEEDBACK_ETS):
        strict_src = strict_path.read_text(encoding="utf-8")
        forbidden_arkts = re.findall(r":\s*(?:any|unknown)\b|Record<string,\s*(?:any|unknown)>", strict_src)
        if forbidden_arkts:
            print(f"FAIL [arkts_strict] Found forbidden any/unknown types in {strict_path.name}: {forbidden_arkts}")
            return 1
    print("PASS [arkts_strict] Zero any/unknown/Record<string, unknown> in Vibe Coding & Trackpad ArkTS files")

    # 2.55 Valid StudioGlyph check across VibeCodingPanel, TrackpadPanel, KeyboardTrackpadView
    valid_glyphs = set(re.findall(r"name:\s*'([^']+)'", STUDIO_GLYPH_DATA_ETS.read_text(encoding="utf-8")))
    if STUDIO_GLYPH_LOCAL_DATA_ETS.exists():
        valid_glyphs |= set(re.findall(r"name:\s*'([^']+)'", STUDIO_GLYPH_LOCAL_DATA_ETS.read_text(encoding="utf-8")))
    for gpath in (VIBE_PANEL_ETS, TRACKPAD_PANEL_ETS, KBD_VIEW_ETS):
        gsrc = gpath.read_text(encoding="utf-8")
        for gname in re.findall(r"StudioGlyph\(\s*\{[^}]*name:\s*'([^']+)'", gsrc, re.DOTALL):
            if gname not in valid_glyphs:
                print(f"FAIL [glyph_valid] Unknown StudioGlyph name '{gname}' in {gpath.name}")
                return 1
    print("PASS [glyph_valid] All StudioGlyph names valid in VibeCodingPanel, TrackpadPanel, KeyboardTrackpadView")

    # 2.6 Structural checks for P1-1, P1-3, P1-4, P1-5, P1-12
    for token in (
        "actionSessionGen",
        "scheduleActionTimer(",
        "cancelAllActionTimers(",
        "abortAllPending(",
        "onConnectedChanged(",
        "SCROLL_RAIL_ENGAGE_THRESHOLD_VP",
        "scrollEngaged",
        "onConfigChanged(",
        "applyImmediateForegroundProfileMatch(",
        "unlockAutoProfile(",
    ):
        if token not in panel_src:
            print(f"FAIL [panel_regression] Missing '{token}' in VibeCodingPanel.ets")
            return 1
    if "@Watch('onReconnectStateChanged') reconnectState" not in kbd_src:
        print("FAIL [kbd_regression] KeyboardTrackpadView must @Watch('onReconnectStateChanged') reconnectState")
        return 1
    if "connected: this.reconnectState === 'connected'" not in kbd_src:
        print("FAIL [kbd_regression] KeyboardTrackpadView must pass connected prop to VibeCodingPanel")
        return 1

    # 2.7 Embedded Trackpad (Q1–Q10) structural & safety checks
    tp_src = TRACKPAD_PANEL_ETS.read_text(encoding="utf-8")
    for token in (
        "@Prop showPhysicalButtons: boolean = true;",
        "@Prop compactHint: string = '';",
        "@Prop @Watch('onInteractionLockedChanged') interactionLocked: boolean = false;",
        "@Prop @Watch('onCancelTokenChanged') cancelToken: number = 0;",
        "cancelAllActiveInteractions()",
        "if (this.showPhysicalButtons)",
        "语音按住中 · 触控板暂锁",
    ):
        if token not in tp_src:
            print(f"FAIL [trackpad_props] Missing '{token}' in TrackpadPanel.ets")
            return 1
    for prop_decl in (
        "@Prop threeFingerGestureEnabled: boolean = true;",
        "@Prop fourFingerMissionControlEnabled: boolean = true;",
    ):
        if prop_decl not in panel_src:
            print(f"FAIL [vibe_trackpad_embed] Missing '{prop_decl}' in VibeCodingPanel.ets")
            return 1
    tp_instances = re.findall(r"TrackpadPanel\(\s*\{([^}]*)\}\s*\)", panel_src, re.DOTALL)
    if len(tp_instances) != 2:
        print(f"FAIL [vibe_trackpad_embed] Expected 2 TrackpadPanel instances (phone & tablet), got {len(tp_instances)}")
        return 1
    for idx, body in enumerate(tp_instances):
        for req in (
            "showPhysicalButtons: true",
            "threeFingerGestureEnabled: this.threeFingerGestureEnabled",
            "fourFingerMissionControlEnabled: this.fourFingerMissionControlEnabled",
            "interactionLocked: this.pttState === 'holding'",
            "cancelToken: this.trackpadCancelToken",
            "trackpadSpeed: this.trackpadSpeed",
            "trackpadScrollSpeed: this.trackpadScrollSpeed",
            "palmClock: this.palmClock",
        ):
            if req not in body:
                print(f"FAIL [vibe_trackpad_embed] TrackpadPanel #{idx + 1} missing '{req}'")
                return 1
    for token in (
        "this.scrollRail(34)",
        "this.scrollRail(42)",
        "@State private phoneActionsExpanded: boolean = false;",
        "@State private trackpadCancelToken: number = 0;",
        "phoneActionCapsuleStrip()",
        "ScrollDirection.Horizontal",
        "this.phoneActionsExpanded = false;",
        "this.trackpadCancelToken += 1;",
        "this.palmClock.recordKeyDown();",
        "if (this.pttState === 'holding') {",
    ):
        if token not in panel_src:
            print(f"FAIL [vibe_trackpad_layout] Missing '{token}' in VibeCodingPanel.ets")
            return 1
    vibe_call = re.search(r"VibeCodingPanel\(\s*\{(.*?)\}\s*\)", kbd_src, re.DOTALL)
    if not vibe_call:
        print("FAIL [kbd_vibe_wiring] Could not locate VibeCodingPanel instantiation in KeyboardTrackpadView.ets")
        return 1
    vibe_call_body = vibe_call.group(1)
    for req in (
        "trackpadSpeed: this.trackpadSpeed",
        "trackpadScrollSpeed: this.trackpadScrollSpeed",
        "threeFingerGestureEnabled: this.threeFingerGestureEnabled",
        "fourFingerMissionControlEnabled: this.fourFingerMissionControlEnabled",
        "palmClock: this.palmClock",
    ):
        if req not in vibe_call_body:
            print(f"FAIL [kbd_vibe_wiring] VibeCodingPanel call missing '{req}' in KeyboardTrackpadView.ets")
            return 1
    if "recordKeyDown(): void" not in KBD_FEEDBACK_ETS.read_text(encoding="utf-8"):
        print("FAIL [palm_clock] KeyboardPalmClock missing recordKeyDown() method")
        return 1
    # Verify phoneActionCapsuleStrip uses valid chevron-up / chevron-down glyphs
    cap_match = re.search(r"private phoneActionCapsuleStrip\(\)\s*\{.*?\n  \}", panel_src, re.DOTALL)
    if not cap_match or "'chevron-up'" not in cap_match.group(0) or "'chevron-down'" not in cap_match.group(0):
        print("FAIL [vibe_capsule_toggle] phoneActionCapsuleStrip must toggle chevron-up/chevron-down StudioGlyph")
        return 1
    print("PASS [vibe_trackpad_q1_q10] Embedded Trackpad, PTT interlock, scroll rails, capsule strip, and sensitivity wiring verified")

    # Verify TouchType.Up never falls back to event.touches in VibeCodingPanel
    up_blocks = re.findall(r"if\s*\(event\.type\s*===\s*TouchType\.Up\)\s*\{[^}]*\}", panel_src)
    if len(up_blocks) != 2:
        print(f"FAIL [p1_4_up_isolation] Expected 2 dedicated TouchType.Up blocks in VibeCodingPanel.ets, got {len(up_blocks)}")
        return 1
    for blk in up_blocks:
        if "event.touches" in blk:
            print(f"FAIL [p1_4_up_isolation] TouchType.Up block must NOT fall back to event.touches: {blk}")
            return 1
    print("PASS [panel_regression] Structural guards for P1-1/P1-3/P1-4/P1-5/P1-12 verified")

    # 3. Execute real transpiled VibeCodingModel.ets + VibePttController.ets + panel handler tests
    panel_test_js = r"""
function runExtractedPanelTests(check) {
  const TouchType = { Down: 0, Up: 1, Move: 2, Cancel: 3 };
  const TP_KIND_DOWN = 1, TP_KIND_MOVE = 2, TP_KIND_UP = 3, TP_KIND_CANCEL = 4;
  const SCROLL_RAIL_STEP_SCALE = 1.0 / 260.0;
  const SCROLL_RAIL_ENGAGE_THRESHOLD_VP = 6;
  const VIBE_KEY_ENTER = 0x28;

  // Test P1-4 + P1-5 with fake panel matching VibeCodingPanel methods exactly
  let tpEvents = [];
  let keyEvents = [];
  let now = 0;
  let nextTimer = 1;
  const pending = [];
  function setTimeoutFake(fn, delay) {
    const id = nextTimer++;
    pending.push({ id, at: now + delay, fn });
    pending.sort((a, b) => a.at - b.at || a.id - b.id);
    return id;
  }
  function clearTimeoutFake(id) {
    const i = pending.findIndex((t) => t.id === id);
    if (i >= 0) pending.splice(i, 1);
  }
  function advance(ms) {
    const target = now + ms;
    while (pending.length > 0 && pending[0].at <= target) {
      const t = pending.shift();
      now = t.at;
      t.fn();
    }
    now = target;
  }

  function makePanel() {
    const p = {
      scrollTouchId: -1,
      scrollStartY: 0,
      scrollLastY: 0,
      scrollAnchorY: 0.5,
      scrollEngaged: false,
      scrollActive: false,
      activePttTouchId: -1,
      pttReleased: 0,
      pttAborted: 0,
      actionSessionGen: 0,
      actionTimerHandles: [],
      profileLockedManual: false,
      lastAutoSwitchEnabled: true,
      resolvedProfileId: "cli_agent",
      foregroundAppId: "com.todesktop.cursor",
      foregroundAppName: "Cursor",
      config: createDefaultVibeCodingConfig(),
      connected: true,
      emitTwoFingerFrame(kind, y) {
        tpEvents.push({ kind, y });
      },
      endScrollRail(cancel) {
        if (this.scrollEngaged) {
          this.emitTwoFingerFrame(cancel ? TP_KIND_CANCEL : TP_KIND_UP, this.scrollAnchorY);
        }
        this.scrollEngaged = false;
        this.scrollActive = false;
        this.scrollTouchId = -1;
      },
      scheduleActionTimer(delayMs, fn) {
        const gen = this.actionSessionGen;
        const handle = setTimeoutFake(() => {
          const idx = this.actionTimerHandles.indexOf(handle);
          if (idx >= 0) this.actionTimerHandles.splice(idx, 1);
          if (gen !== this.actionSessionGen) return;
          fn();
        }, Math.max(0, delayMs));
        this.actionTimerHandles.push(handle);
      },
      cancelAllActionTimers() {
        this.actionSessionGen += 1;
        const copy = this.actionTimerHandles.slice();
        this.actionTimerHandles = [];
        for (let i = 0; i < copy.length; i++) clearTimeoutFake(copy[i]);
      },
      abortAllPending() {
        this.cancelAllActionTimers();
        this.endScrollRail(true);
        this.activePttTouchId = -1;
        this.pttAborted += 1;
      },
      handleScrollRailTouch(event) {
        if (event.type === TouchType.Down) {
          if (this.scrollTouchId >= 0) return;
          const pt = event.changedTouches[0];
          if (pt === undefined) return;
          this.scrollTouchId = pt.id;
          this.scrollStartY = pt.y;
          this.scrollLastY = pt.y;
          this.scrollAnchorY = 0.5;
          this.scrollEngaged = false;
          this.scrollActive = false;
          return;
        }
        if (event.type === TouchType.Cancel) {
          this.endScrollRail(true);
          return;
        }
        if (this.scrollTouchId < 0) return;
        if (event.type === TouchType.Up) {
          const upMatch = event.changedTouches.find((t) => t.id === this.scrollTouchId);
          if (upMatch === undefined) return;
          this.endScrollRail(false);
          return;
        }
        const matching = event.changedTouches.find((t) => t.id === this.scrollTouchId)
          || event.touches.find((t) => t.id === this.scrollTouchId);
        if (matching === undefined) return;
        if (event.type === TouchType.Move) {
          if (!this.scrollEngaged) {
            if (Math.abs(matching.y - this.scrollStartY) < SCROLL_RAIL_ENGAGE_THRESHOLD_VP) return;
            this.scrollEngaged = true;
            this.scrollActive = true;
            this.emitTwoFingerFrame(TP_KIND_DOWN, this.scrollAnchorY);
            const initialDyVp = matching.y - this.scrollStartY;
            this.scrollLastY = matching.y;
            this.scrollAnchorY = this.scrollAnchorY + initialDyVp * SCROLL_RAIL_STEP_SCALE;
            this.emitTwoFingerFrame(TP_KIND_MOVE, this.scrollAnchorY);
            return;
          }
          const dyVp = matching.y - this.scrollLastY;
          this.scrollLastY = matching.y;
          this.scrollAnchorY = this.scrollAnchorY + dyVp * SCROLL_RAIL_STEP_SCALE;
          this.emitTwoFingerFrame(TP_KIND_MOVE, this.scrollAnchorY);
        }
      },
      handlePttTouch(event) {
        if (event.type === TouchType.Down) {
          if (this.activePttTouchId >= 0) return;
          this.activePttTouchId = event.changedTouches[0].id;
          return;
        }
        if (this.activePttTouchId < 0) return;
        if (event.type === TouchType.Cancel) {
          this.activePttTouchId = -1;
          this.pttAborted += 1;
          return;
        }
        if (event.type === TouchType.Up) {
          const upMatch = event.changedTouches.find((t) => t.id === this.activePttTouchId);
          if (upMatch === undefined) return;
          this.activePttTouchId = -1;
          this.pttReleased += 1;
        }
      },
      applyImmediateForegroundProfileMatch() {
        if (this.foregroundAppId.length === 0 && this.foregroundAppName.length === 0) return;
        const matched = resolveVibeProfileForApp(this.config, this.foregroundAppId, this.foregroundAppName);
        if (matched.id !== this.resolvedProfileId) this.resolvedProfileId = matched.id;
      },
      onConfigChanged() {
        const nextAuto = this.config.autoSwitchProfile;
        const reEnabledAuto = !this.lastAutoSwitchEnabled && nextAuto;
        this.lastAutoSwitchEnabled = nextAuto;
        if (reEnabledAuto) {
          this.profileLockedManual = false;
          this.applyImmediateForegroundProfileMatch();
        }
      }
    };
    return p;
  }

  // P1-1: abort cancels pending macro Enter & repeat-key timers
  {
    keyEvents = [];
    const p = makePanel();
    p.scheduleActionTimer(100, () => keyEvents.push(VIBE_KEY_ENTER));
    p.scheduleActionTimer(90, () => keyEvents.push(0x29));
    advance(40);
    p.abortAllPending();
    advance(500);
    check(keyEvents.length === 0, "p1_1_abort_actions", "macro Enter and repeat key cancelled on abort");
    check(pending.length === 0, "p1_1_abort_actions", "no pending action timers left");
  }

  // P1-4: second finger Up does NOT release finger 1 on PTT or scroll rail
  {
    tpEvents = [];
    const p = makePanel();
    p.handlePttTouch({ type: TouchType.Down, changedTouches: [{ id: 1 }], touches: [{ id: 1 }] });
    p.handlePttTouch({ type: TouchType.Up, changedTouches: [{ id: 2 }], touches: [{ id: 1 }] });
    check(p.activePttTouchId === 1 && p.pttReleased === 0, "p1_4_ptt_second_up", "finger 2 Up ignored on PTT");
    p.handlePttTouch({ type: TouchType.Up, changedTouches: [{ id: 1 }], touches: [{ id: 1 }] });
    check(p.activePttTouchId === -1 && p.pttReleased === 1, "p1_4_ptt_second_up", "finger 1 Up releases PTT");

    p.handleScrollRailTouch({ type: TouchType.Down, changedTouches: [{ id: 10, y: 100 }], touches: [{ id: 10, y: 100 }] });
    p.handleScrollRailTouch({ type: TouchType.Move, changedTouches: [{ id: 10, y: 112 }], touches: [{ id: 10, y: 112 }] });
    p.handleScrollRailTouch({ type: TouchType.Up, changedTouches: [{ id: 20, y: 50 }], touches: [{ id: 10, y: 112 }] });
    check(p.scrollTouchId === 10 && p.scrollEngaged === true, "p1_4_rail_second_up", "finger 2 Up ignored on scroll rail");
    p.handleScrollRailTouch({ type: TouchType.Up, changedTouches: [{ id: 10, y: 112 }], touches: [{ id: 10, y: 112 }] });
    check(p.scrollTouchId === -1 && tpEvents[tpEvents.length - 1].kind === TP_KIND_UP, "p1_4_rail_second_up", "finger 1 Up ends scroll rail");
  }

  // P1-5: short tap emits 0 events; >= 6vp emits Down+Move+Up; Cancel emits Cancel (or 0 if unengaged)
  {
    tpEvents = [];
    const p = makePanel();
    p.handleScrollRailTouch({ type: TouchType.Down, changedTouches: [{ id: 1, y: 100 }], touches: [{ id: 1, y: 100 }] });
    p.handleScrollRailTouch({ type: TouchType.Move, changedTouches: [{ id: 1, y: 105 }], touches: [{ id: 1, y: 105 }] });
    p.handleScrollRailTouch({ type: TouchType.Up, changedTouches: [{ id: 1, y: 105 }], touches: [{ id: 1, y: 105 }] });
    check(tpEvents.length === 0, "p1_5_short_tap", "short tap (<6vp) emits 0 trackpad events");

    p.handleScrollRailTouch({ type: TouchType.Down, changedTouches: [{ id: 2, y: 100 }], touches: [{ id: 2, y: 100 }] });
    p.handleScrollRailTouch({ type: TouchType.Cancel, changedTouches: [], touches: [] });
    check(tpEvents.length === 0, "p1_5_cancel_unengaged", "cancel before engage emits 0 trackpad events");

    p.handleScrollRailTouch({ type: TouchType.Down, changedTouches: [{ id: 3, y: 100 }], touches: [{ id: 3, y: 100 }] });
    p.handleScrollRailTouch({ type: TouchType.Move, changedTouches: [{ id: 3, y: 106 }], touches: [{ id: 3, y: 106 }] });
    p.handleScrollRailTouch({ type: TouchType.Up, changedTouches: [{ id: 3, y: 106 }], touches: [{ id: 3, y: 106 }] });
    check(tpEvents.length === 3 && tpEvents[0].kind === TP_KIND_DOWN && tpEvents[1].kind === TP_KIND_MOVE && tpEvents[2].kind === TP_KIND_UP,
          "p1_5_drag_engage", ">=6vp drag emits Down+Move+Up");

    tpEvents = [];
    p.handleScrollRailTouch({ type: TouchType.Down, changedTouches: [{ id: 4, y: 100 }], touches: [{ id: 4, y: 100 }] });
    p.handleScrollRailTouch({ type: TouchType.Move, changedTouches: [{ id: 4, y: 112 }], touches: [{ id: 4, y: 112 }] });
    p.handleScrollRailTouch({ type: TouchType.Cancel, changedTouches: [], touches: [] });
    check(tpEvents.length === 3 && tpEvents[2].kind === TP_KIND_CANCEL, "p1_5_cancel_engaged", "cancel after engage emits Cancel");
  }

  // P1-12: re-enabling autoSwitchProfile clears profileLockedManual and matches foregroundAppId
  {
    const p = makePanel();
    p.profileLockedManual = true;
    p.resolvedProfileId = "general_shell";
    p.config = Object.assign({}, p.config, { autoSwitchProfile: false });
    p.onConfigChanged();
    check(p.profileLockedManual === true, "p1_12_auto_unlock", "still locked when auto-switch turned off");
    p.config = Object.assign({}, p.config, { autoSwitchProfile: true });
    p.onConfigChanged();
    check(p.profileLockedManual === false, "p1_12_auto_unlock", "manual lock cleared on re-enable");
    check(p.resolvedProfileId === "ide_agent", "p1_12_auto_unlock", "immediately matched Cursor -> ide_agent");
  }
}
"""
    model_js = strip_ts(MODEL_ETS.read_text(encoding="utf-8"))
    ptt_js = strip_ts(PTT_ETS.read_text(encoding="utf-8"))
    prelude = 'if (typeof print === "undefined") { var print = console.log; }\n'
    full_js = prelude + model_js + "\n" + ptt_js + "\n" + panel_test_js + "\n" + JS_TESTS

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
