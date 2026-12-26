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
    # Strip callback parameter annotation `fn: () => void`
    js = re.sub(r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*\(\)\s*=>\s*void", r"\1", js)
    # Strip simple variable/param/field type annotations (never match ternary `: undefined`)
    known_types = (
        r"string|number|boolean|unknown|void|"
        r"VibeTriggerMode|VibeActionKind|VibeOsLayout|VibeDictationPresetId|"
        r"VibeHotkeyBinding|VibeDictationPreset|VibeActionItem|VibeAgentProfile|"
        r"VibeCodingConfig|VibeKeyChoice|VibePttState|VibePttZone|"
        r"VibePttSessionOptions|VibePttDragUpdate|VibePttDeps"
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
    # 1. Zero-emoji check across all new UI/model files
    emoji_hits: list[str] = []
    for p in (MODEL_ETS, PTT_ETS, VIBE_PANEL_ETS, VIBE_MODAL_ETS):
        emoji_hits.extend(check_no_emoji(p))
    if emoji_hits:
        print("FAIL [no_emoji] Found forbidden emoji/Unicode icon glyphs:")
        for hit in emoji_hits:
            print("  ", hit)
        return 1
    print("PASS [no_emoji] Zero emoji/Unicode icon glyphs in all Vibe Coding ArkTS files")

    # 2. Structural wiring checks across KeyboardTrackpadView, Index.ets,
    #    VibeCodingPanel.ets, EntryAbility.ets, and device_engine.cpp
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
    device_engine_cpp = (
        ROOT
        / "apps"
        / "harmonyos-client"
        / "entry"
        / "src"
        / "main"
        / "cpp"
        / "device_engine.cpp"
    )
    engine_src = device_engine_cpp.read_text(encoding="utf-8")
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
    for token in ("ReuseActiveMicCaptureLocked(", "HandleMicDriverUnavailableLocked(", "DetachInvalidActiveCapturerLocked("):
        if token not in engine_src:
            print(f"FAIL [engine_wiring] Missing '{token}' in device_engine.cpp")
            return 1
    print("PASS [wiring] Index.ets, KeyboardTrackpadView.ets, VibeCodingPanel.ets, EntryAbility.ets, and device_engine.cpp wire Vibe mode, foreground recovery, reuse, and DriverUnavailable")

    # 3. Execute real transpiled VibeCodingModel.ets + VibePttController.ets
    model_js = strip_ts(MODEL_ETS.read_text(encoding="utf-8"))
    ptt_js = strip_ts(PTT_ETS.read_text(encoding="utf-8"))
    prelude = 'if (typeof print === "undefined") { var print = console.log; }\n'
    full_js = prelude + model_js + "\n" + ptt_js + "\n" + JS_TESTS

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
