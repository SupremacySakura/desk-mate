#!/usr/bin/env python3
"""Standalone ArkTS & wiring tests for HarmonyOS external keyboard & mouse mapping.

Executes the real `KeyboardLayout.ets` and `ExternalInputMapper.ets` via `node`
(stripping TypeScript annotations) and verifies protocol alignment, strict ArkTS
hygiene, and `Index.ets` / `SettingsView.ets` / `MobileWorkspaceModel.ets` wiring.
"""

from __future__ import annotations

import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[3]
ETS_ROOT = ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main" / "ets"
KEYBOARD_LAYOUT_ETS = ETS_ROOT / "deskmate" / "KeyboardLayout.ets"
MAPPER_ETS = ETS_ROOT / "deskmate" / "ExternalInputMapper.ets"
INDEX_ETS = ETS_ROOT / "pages" / "Index.ets"
SETTINGS_VIEW_ETS = ETS_ROOT / "components" / "SettingsView.ets"
MOBILE_MODEL_ETS = ETS_ROOT / "deskmate" / "MobileWorkspaceModel.ets"
PROTOCOL_RS = ROOT / "rust" / "crates" / "deskmate-protocol" / "src" / "protocol.rs"


def strip_ts(src: str) -> str:
    """Minimal TypeScript -> JS transpiler tailored for KeyboardLayout/ExternalInputMapper."""
    out = re.sub(r"import\s+\{[^}]*\}\s+from\s+['\"][^'\"]+['\"];?", "", src, flags=re.S)
    out = re.sub(r"export\s+type\s+\w+\s*=\s*[^;]+;", "", out)
    out = re.sub(r"export\s+interface\s+\w+\s*\{[^}]*\}", "", out, flags=re.S)
    out = re.sub(r"\bexport\s+const\b", "const", out)
    out = re.sub(r"\bexport\s+function\b", "function", out)
    out = re.sub(r"\bexport\s+class\b", "class", out)
    out = re.sub(r"\b(private|public|protected)\s+", "", out)
    # Strip class property type annotations
    out = re.sub(
        r"(^\s*[A-Za-z_]\w*)\s*:\s*Map<number,\s*number>\s*=\s*new\s+Map<number,\s*number>\(\)",
        r"\1 = new Map()",
        out,
        flags=re.M,
    )
    out = re.sub(
        r"(^\s*(?:const|let)\s+[A-Za-z_]\w*)\s*:\s*(?:Array<[^>]+>|Map<[^>]+>|number\s*\|\s*undefined|ExternalWireInputEvent\s*\|\s*undefined|ExternalWireInputEvent|number|boolean|string)",
        r"\1",
        out,
        flags=re.M,
    )
    out = re.sub(
        r"(^\s*[A-Za-z_]\w*)\s*:\s*(?:number|boolean|string)(?=\s*=)",
        r"\1",
        out,
        flags=re.M,
    )
    # Strip parameter annotations
    out = re.sub(
        r"\b([A-Za-z_]\w*)\s*:\s*(?:ExternalMouseAction|ExternalWireInputEvent|KeyboardOsLayout|number|boolean|string)(?=\s*[,)=])",
        r"\1",
        out,
    )
    # Strip function return type annotations
    out = re.sub(
        r"\)\s*:\s*(?:Array<[^>]+>|ExternalWireInputEvent\s*\|\s*undefined|ExternalWireInputEvent|number|boolean|string|void)\s*\{",
        ") {",
        out,
    )
    return out


JS_HARNESS = r"""
let passed = 0;
function assert(cond, msg) {
  if (!cond) {
    throw new Error('ASSERT FAILED: ' + msg);
  }
  passed += 1;
}
function assertEq(actual, expected, msg) {
  if (actual !== expected) {
    throw new Error(`ASSERT FAILED: ${msg} (actual=${actual}, expected=${expected})`);
  }
  passed += 1;
}
function assertNear(actual, expected, eps, msg) {
  if (Math.abs(actual - expected) > eps) {
    throw new Error(`ASSERT FAILED: ${msg} (actual=${actual}, expected=${expected})`);
  }
  passed += 1;
}

// 1. Wire protocol constants
assertEq(KEY_KIND, 6, 'KEY_KIND');
assertEq(MOUSE_KIND, 8, 'MOUSE_KIND');
assertEq(MOUSE_ACTION_MOVE, 1, 'MOUSE_ACTION_MOVE');
assertEq(MOUSE_ACTION_BUTTON_DOWN, 2, 'MOUSE_ACTION_BUTTON_DOWN');
assertEq(MOUSE_ACTION_BUTTON_UP, 3, 'MOUSE_ACTION_BUTTON_UP');
assertEq(MOUSE_ACTION_SCROLL, 4, 'MOUSE_ACTION_SCROLL');
assertEq(MOUSE_ACTION_RELEASE_ALL, 5, 'MOUSE_ACTION_RELEASE_ALL');
assertEq(MOUSE_FLAG_RELATIVE, 0x0001, 'MOUSE_FLAG_RELATIVE');
assertEq(MOUSE_FLAG_HAS_POSITION, 0x0002, 'MOUSE_FLAG_HAS_POSITION');
assertEq(MOUSE_FLAG_SMOOTH_SCROLL, 0x0004, 'MOUSE_FLAG_SMOOTH_SCROLL');
assertEq(MOUSE_FLAG_PRIMARY_SCREEN, 0x0010, 'MOUSE_FLAG_PRIMARY_SCREEN');
assertEq(MOUSE_BUTTON_LEFT, 1, 'MOUSE_BUTTON_LEFT');
assertEq(MOUSE_BUTTON_RIGHT, 2, 'MOUSE_BUTTON_RIGHT');
assertEq(MOUSE_BUTTON_MIDDLE, 3, 'MOUSE_BUTTON_MIDDLE');
assertEq(MOUSE_BUTTON_BACK, 4, 'MOUSE_BUTTON_BACK');
assertEq(MOUSE_BUTTON_FORWARD, 5, 'MOUSE_BUTTON_FORWARD');

// 2. Letters A-Z (2017..2042 -> 0x04..0x1D)
for (let i = 0; i < 26; i++) {
  assertEq(mapHarmonyKeyCodeToHidUsage(2017 + i), 0x04 + i, `letter ${i}`);
}

// 3. Digits 0-9
assertEq(mapHarmonyKeyCodeToHidUsage(2000), 0x27, 'digit 0');
for (let d = 1; d <= 9; d++) {
  assertEq(mapHarmonyKeyCodeToHidUsage(2000 + d), 0x1E + (d - 1), `digit ${d}`);
}

// 4. Function keys F1-F12 (2090..2101 -> 0x3A..0x45)
for (let f = 0; f < 12; f++) {
  assertEq(mapHarmonyKeyCodeToHidUsage(2090 + f), 0x3A + f, `F${f + 1}`);
}

// 5. Navigation & editing
const navCases = [
  [2054, 0x28, 'Enter'],
  [2070, 0x29, 'Escape'],
  [2055, 0x2A, 'Backspace'],
  [2049, 0x2B, 'Tab'],
  [2050, 0x2C, 'Space'],
  [2071, 0x4C, 'ForwardDelete'],
  [2083, 0x49, 'Insert'],
  [2081, 0x4A, 'Home'],
  [2082, 0x4D, 'End'],
  [2068, 0x4B, 'PageUp'],
  [2069, 0x4E, 'PageDown'],
  [2012, 0x52, 'DpadUp'],
  [2013, 0x51, 'DpadDown'],
  [2014, 0x50, 'DpadLeft'],
  [2015, 0x4F, 'DpadRight'],
  [2074, 0x39, 'CapsLock'],
  [2079, 0x46, 'PrintScreen'],
  [2075, 0x47, 'ScrollLock'],
  [2080, 0x48, 'Pause'],
];
for (const [kc, hid, label] of navCases) {
  assertEq(mapHarmonyKeyCodeToHidUsage(kc), hid, label);
}

// 6. Punctuation
const punctCases = [
  [2057, 0x2D, 'Minus'],
  [2058, 0x2E, 'Equals'],
  [2059, 0x2F, 'LeftBracket'],
  [2060, 0x30, 'RightBracket'],
  [2061, 0x31, 'Backslash'],
  [2062, 0x33, 'Semicolon'],
  [2063, 0x34, 'Apostrophe'],
  [2056, 0x35, 'Grave'],
  [2043, 0x36, 'Comma'],
  [2044, 0x37, 'Period'],
  [2064, 0x38, 'Slash'],
];
for (const [kc, hid, label] of punctCases) {
  assertEq(mapHarmonyKeyCodeToHidUsage(kc), hid, label);
}

// 7. Modifiers
assertEq(mapHarmonyKeyCodeToHidUsage(2072), 0xE0, 'CtrlLeft');
assertEq(mapHarmonyKeyCodeToHidUsage(2073), 0xE4, 'CtrlRight');
assertEq(mapHarmonyKeyCodeToHidUsage(2047), 0xE1, 'ShiftLeft');
assertEq(mapHarmonyKeyCodeToHidUsage(2048), 0xE5, 'ShiftRight');
assertEq(mapHarmonyKeyCodeToHidUsage(2045), 0xE2, 'AltLeft');
assertEq(mapHarmonyKeyCodeToHidUsage(2046), 0xE6, 'AltRight');
assertEq(mapHarmonyKeyCodeToHidUsage(2076), 0xE3, 'MetaLeft');
assertEq(mapHarmonyKeyCodeToHidUsage(2077), 0xE7, 'MetaRight');

// 8. Numpad (2102..2120)
const numpadCases = [
  [2102, 0x53, 'NumLock'],
  [2103, 0x62, 'Numpad0'],
  [2104, 0x59, 'Numpad1'],
  [2105, 0x5A, 'Numpad2'],
  [2106, 0x5B, 'Numpad3'],
  [2107, 0x5C, 'Numpad4'],
  [2108, 0x5D, 'Numpad5'],
  [2109, 0x5E, 'Numpad6'],
  [2110, 0x5F, 'Numpad7'],
  [2111, 0x60, 'Numpad8'],
  [2112, 0x61, 'Numpad9'],
  [2113, 0x54, 'NumpadDivide'],
  [2114, 0x55, 'NumpadMultiply'],
  [2115, 0x56, 'NumpadSubtract'],
  [2116, 0x57, 'NumpadAdd'],
  [2117, 0x63, 'NumpadDot'],
  [2118, 0x85, 'NumpadComma'],
  [2119, 0x58, 'NumpadEnter'],
  [2120, 0x67, 'NumpadEquals'],
];
for (const [kc, hid, label] of numpadCases) {
  assertEq(mapHarmonyKeyCodeToHidUsage(kc), hid, label);
}

// 9. Unknown keycode
assertEq(mapHarmonyKeyCodeToHidUsage(9999), 0, 'unknown keyCode returns 0');
assertEq(mapHarmonyKeyCodeToHidUsage(-1), 0, 'negative keyCode returns 0');

// 10. Modifier tracking, dual-shift, repeat, and swapCtrlMeta
{
  const s = new ExternalInputSession();
  assertEq(s.handleKeyEvent(9999, true, false, false), undefined, 'unknown ignored');
  const lsDown = s.handleKeyEvent(2047, true, false, false);
  assertEq(lsDown.kind, KEY_KIND, 'lsDown kind');
  assertEq(lsDown.keycode, 0xE1, 'lsDown usage');
  assertEq(lsDown.flags, HID_MOD_SHIFT | HID_FLAG_KEY_DOWN, 'lsDown flags');
  assertEq(s.isKeyCodePressed(2047), true, 'LShift pressed');

  const rsDown = s.handleKeyEvent(2048, true, false, false);
  assertEq(rsDown.flags, HID_MOD_SHIFT | HID_FLAG_KEY_DOWN, 'rsDown flags');

  const aDown = s.handleKeyEvent(2017, true, false, false);
  assertEq(aDown.keycode, 0x04, 'A usage');
  assertEq(aDown.flags, HID_MOD_SHIFT | HID_FLAG_KEY_DOWN, 'A down with shift');

  const aRepeat = s.handleKeyEvent(2017, true, true, false);
  assertEq(aRepeat.flags, HID_MOD_SHIFT | HID_FLAG_KEY_DOWN | HID_FLAG_KEY_REPEAT, 'A repeat flag');

  const lsUp = s.handleKeyEvent(2047, false, false, false);
  assertEq(lsUp.flags, HID_MOD_SHIFT, 'releasing LShift keeps RShift bit set');

  const rsUp = s.handleKeyEvent(2048, false, false, false);
  assertEq(rsUp.flags, 0, 'releasing RShift clears shift bit');

  s.handleKeyEvent(2017, false, false, false);
  assertEq(s.hasActiveInput(), false, 'idle after all keys released');

  // swapCtrlMeta: CtrlLeft (2072) -> MetaLeft (0xE3), MetaLeft (2076) -> CtrlLeft (0xE0)
  const ctrlSwapped = s.handleKeyEvent(2072, true, false, true);
  assertEq(ctrlSwapped.keycode, 0xE3, 'CtrlLeft swapped to MetaLeft');
  assertEq(ctrlSwapped.flags, HID_MOD_META | HID_FLAG_KEY_DOWN, 'CtrlLeft sets HID_MOD_META when swapped');

  // Toggle swapCtrlMeta=false while CtrlLeft still held -> must still release 0xE3!
  const ctrlSwappedUp = s.handleKeyEvent(2072, false, false, false);
  assertEq(ctrlSwappedUp.keycode, 0xE3, 'CtrlLeft releases exact pressed usage 0xE3 even after toggle');
  assertEq(ctrlSwappedUp.flags, 0, 'modifier cleared after swapped release');

  const metaSwapped = s.handleKeyEvent(2076, true, false, true);
  assertEq(metaSwapped.keycode, 0xE0, 'MetaLeft swapped to CtrlLeft');
  assertEq(metaSwapped.flags, HID_MOD_CTRL | HID_FLAG_KEY_DOWN, 'MetaLeft sets HID_MOD_CTRL when swapped');
  s.handleKeyEvent(2076, false, false, true);
}

// 11. Absolute mouse move, click, drag, all 5 buttons, clamping, primaryScreen
{
  const s = new ExternalInputSession();
  const move1 = s.handleMouseEvent('move', 0, 500, 250, 1000, 500, false, false, 1.0);
  assertEq(move1.length, 1, 'abs move length');
  assertEq(move1[0].kind, MOUSE_KIND, 'abs move kind');
  assertEq(move1[0].pointerId, MOUSE_ACTION_MOVE, 'abs move action');
  assertEq(move1[0].flags, 0, 'abs move flags clear');
  assertNear(move1[0].x, 0.5, 1e-6, 'abs move x');
  assertNear(move1[0].y, 0.5, 1e-6, 'abs move y');
  assertEq(move1[0].keycode, 0, 'abs move no buttons');

  const clamped = s.handleMouseEvent('hover', 0, -50, 9999, 1000, 500, false, true, 1.0);
  assertEq(clamped[0].flags, MOUSE_FLAG_PRIMARY_SCREEN, 'primaryScreen flag on abs hover');
  assertEq(clamped[0].x, 0, 'x clamped to 0');
  assertEq(clamped[0].y, 1, 'y clamped to 1');

  const zeroView = s.handleMouseEvent('move', 0, 10, 20, 0, -5, false, false, 1.0);
  assertEq(zeroView[0].x, 0, 'zero width yields 0');
  assertEq(zeroView[0].y, 0, 'negative height yields 0');

  // Press Left (OHOS 1 -> wire 1), Right (2 -> 2), Middle (4 -> 3), Back (8 -> 4), Forward (16 -> 5)
  const buttons = [
    [1, MOUSE_BUTTON_LEFT, 0x01],
    [2, MOUSE_BUTTON_RIGHT, 0x02],
    [4, MOUSE_BUTTON_MIDDLE, 0x04],
    [8, MOUSE_BUTTON_BACK, 0x08],
    [16, MOUSE_BUTTON_FORWARD, 0x10],
  ];
  let expectedMask = 0;
  for (const [ohosBtn, wireBtn, bit] of buttons) {
    const down = s.handleMouseEvent('press', ohosBtn, 250, 125, 1000, 500, false, false, 1.0);
    assertEq(down[0].pointerId, MOUSE_ACTION_BUTTON_DOWN, `btn ${wireBtn} down`);
    assertEq(down[0].flags, MOUSE_FLAG_HAS_POSITION, `btn ${wireBtn} has pos`);
    assertEq(down[0].keycode, wireBtn, `btn ${wireBtn} code`);
    expectedMask |= bit;
    assertEq(s.getPressedButtonMask(), expectedMask, `mask after press ${wireBtn}`);
  }
  const dragMove = s.handleMouseEvent('move', 0, 750, 375, 1000, 500, false, false, 1.0);
  assertEq(dragMove[0].keycode, 0x1F, 'all 5 buttons bitmask during drag');

  for (const [ohosBtn, wireBtn, bit] of buttons) {
    const up = s.handleMouseEvent('release', ohosBtn, 750, 375, 1000, 500, false, false, 1.0);
    assertEq(up[0].pointerId, MOUSE_ACTION_BUTTON_UP, `btn ${wireBtn} up`);
    assertEq(up[0].keycode, wireBtn, `btn ${wireBtn} release code`);
    expectedMask &= ~bit;
    assertEq(s.getPressedButtonMask(), expectedMask, `mask after release ${wireBtn}`);
  }
}

// 12. Relative mouse move, speedGain, resetPointerAnchor, cancel
{
  const s = new ExternalInputSession();
  const first = s.handleMouseEvent('move', 0, 100, 200, 1000, 500, true, true, 1.5);
  assertEq(first.length, 0, 'first relative move seeds anchor without jump');

  const second = s.handleMouseEvent('move', 0, 120, 190, 1000, 500, true, true, 1.5);
  assertEq(second.length, 1, 'second relative move emitted');
  assertEq(second[0].flags, MOUSE_FLAG_RELATIVE, 'relative flag only (no primaryScreen)');
  assertNear(second[0].dx, 30, 1e-6, 'dx scaled by 1.5');
  assertNear(second[0].dy, -15, 1e-6, 'dy scaled by 1.5');

  const zeroDelta = s.handleMouseEvent('move', 0, 120, 190, 1000, 500, true, false, 1.5);
  assertEq(zeroDelta.length, 0, 'zero delta suppressed');

  s.resetPointerAnchor();
  const afterReset = s.handleMouseEvent('move', 0, 500, 500, 1000, 500, true, false, 1.5);
  assertEq(afterReset.length, 0, 'after resetPointerAnchor seeds fresh anchor');

  const pressRel = s.handleMouseEvent('press', 1, 500, 500, 1000, 500, true, true, 1.0);
  assertEq(pressRel[0].flags, MOUSE_FLAG_RELATIVE, 'relative press flags');
  const cancel = s.handleMouseEvent('cancel', 0, 0, 0, 1000, 500, true, false, 1.0);
  assertEq(cancel.length, 1, 'cancel emits release all');
  assertEq(cancel[0].pointerId, MOUSE_ACTION_RELEASE_ALL, 'cancel action');
  assertEq(s.getPressedButtonMask(), 0, 'cancel clears buttons');
}

// 13. Scroll (vertical, horizontal, naturalScroll, absolute vs relative)
{
  const s = new ExternalInputSession();
  assertEq(s.handleScrollEvent(0, 0, 100, 100, 1000, 500, false, false, false), undefined, 'zero scroll ignored');
  const absScroll = s.handleScrollEvent(12, -30, 500, 250, 1000, 500, false, false, true);
  assertEq(absScroll.kind, MOUSE_KIND, 'scroll kind');
  assertEq(absScroll.pointerId, MOUSE_ACTION_SCROLL, 'scroll action');
  assertEq(absScroll.flags, MOUSE_FLAG_SMOOTH_SCROLL | MOUSE_FLAG_HAS_POSITION | MOUSE_FLAG_PRIMARY_SCREEN, 'abs scroll flags');
  assertNear(absScroll.x, 0.5, 1e-6, 'abs scroll x');
  assertNear(absScroll.y, 0.5, 1e-6, 'abs scroll y');
  assertEq(absScroll.dx, 12, 'abs scroll dx');
  assertEq(absScroll.dy, -30, 'abs scroll dy');

  const natRel = s.handleScrollEvent(12, -30, 500, 250, 1000, 500, true, true, true);
  assertEq(natRel.flags, MOUSE_FLAG_SMOOTH_SCROLL | MOUSE_FLAG_RELATIVE, 'rel scroll flags');
  assertEq(natRel.dx, -12, 'natural scroll inverts dx');
  assertEq(natRel.dy, 30, 'natural scroll inverts dy');

  const discreteWheel = s.handleScrollEvent(0, -3, 500, 250, 1000, 500, false, false, false, false);
  assertEq(discreteWheel.flags, MOUSE_FLAG_HAS_POSITION, 'discrete wheel omits MOUSE_FLAG_SMOOTH_SCROLL');
  assertEq(discreteWheel.dy, -3, 'discrete wheel dy');
}

// 14. buildReleaseAll()
{
  const s = new ExternalInputSession();
  assertEq(s.buildReleaseAll().length, 0, 'idle release emits nothing');

  s.handleKeyEvent(2017, true, false, false);
  const keyOnly = s.buildReleaseAll();
  assertEq(keyOnly.length, 1, 'key-only release');
  assertEq(keyOnly[0].kind, KEY_KIND, 'key release kind');
  assertEq(keyOnly[0].flags, HID_FLAG_RELEASE_ALL, 'key release flag');
  assertEq(s.hasActiveInput(), false, 'cleared after key release');

  s.handleMouseEvent('press', 2, 100, 100, 500, 500, false, false, 1.0);
  const mouseOnly = s.buildReleaseAll();
  assertEq(mouseOnly.length, 1, 'mouse-only release');
  assertEq(mouseOnly[0].kind, MOUSE_KIND, 'mouse release kind');
  assertEq(mouseOnly[0].pointerId, MOUSE_ACTION_RELEASE_ALL, 'mouse release action');

  s.handleKeyEvent(2072, true, false, false);
  s.handleMouseEvent('press', 1, 100, 100, 500, 500, false, false, 1.0);
  const both = s.buildReleaseAll();
  assertEq(both.length, 2, 'both key and mouse release emitted');
  assertEq(both[0].kind, KEY_KIND, 'first is key release');
  assertEq(both[1].kind, MOUSE_KIND, 'second is mouse release');
  assertEq(s.getHeldModifierMask(), 0, 'held modifiers reset');
  assertEq(s.getPressedButtonMask(), 0, 'pressed buttons reset');
}

console.log(`PASS [external_input_mapper] ${passed} assertions passed`);
"""


def check_hygiene_and_protocol() -> None:
    mapper_src = MAPPER_ETS.read_text(encoding="utf-8")
    if re.search(r"from\s+['\"](?:@kit\.|@ohos\.|libdeskmate_device)", mapper_src):
        raise AssertionError("ExternalInputMapper.ets must have zero platform/@kit/@ohos imports")
    forbidden = re.findall(r":\s*(?:any|unknown)\b|Record<string,\s*(?:any|unknown)>", mapper_src)
    if forbidden:
        raise AssertionError(f"Forbidden ArkTS types in ExternalInputMapper.ets: {forbidden}")

    # Cross-check HID_MOD_* bits against Rust protocol.rs
    layout_src = KEYBOARD_LAYOUT_ETS.read_text(encoding="utf-8")
    proto_src = PROTOCOL_RS.read_text(encoding="utf-8")
    pairs = [
        ("HID_FLAG_KEY_DOWN", "K_KEY_FLAG_DOWN"),
        ("HID_FLAG_KEY_REPEAT", "K_KEY_FLAG_REPEAT"),
        ("HID_FLAG_CONSUMER_PAGE", "K_KEY_FLAG_CONSUMER_PAGE"),
        ("HID_FLAG_RELEASE_ALL", "K_KEY_FLAG_RELEASE_ALL"),
        ("HID_MOD_SHIFT", "K_KEY_MOD_SHIFT"),
        ("HID_MOD_CTRL", "K_KEY_MOD_CTRL"),
        ("HID_MOD_ALT", "K_KEY_MOD_ALT"),
        ("HID_MOD_META", "K_KEY_MOD_META"),
    ]
    for ets_name, rs_name in pairs:
        em = re.search(rf"export const {ets_name}:\s*number\s*=\s*(0x[0-9A-Fa-f]+);", layout_src)
        rm = re.search(rf"pub const {rs_name}:\s*u16\s*=\s*(0x[0-9A-Fa-f]+);", proto_src)
        if not em or not rm:
            raise AssertionError(f"Missing constant definition for {ets_name} / {rs_name}")
        if int(em.group(1), 16) != int(rm.group(1), 16):
            raise AssertionError(
                f"Protocol mismatch: {ets_name}={em.group(1)} vs {rs_name}={rm.group(1)}"
            )
    print("PASS [protocol_alignment] HID_FLAG_* and HID_MOD_* match protocol.rs verbatim")


def check_runtime_mapper() -> int:
    node = shutil.which("node")
    if not node:
        print("FAIL [node] node binary not found")
        return 1
    layout_src = KEYBOARD_LAYOUT_ETS.read_text(encoding="utf-8")
    mapper_src = MAPPER_ETS.read_text(encoding="utf-8")
    layout_consts = "\n".join(
        line for line in layout_src.splitlines()
        if re.match(r"^export const [A-Z0-9_]+:\s*number\s*=\s*[^;]+;", line)
    )
    js = strip_ts(layout_consts) + "\n" + strip_ts(mapper_src) + "\n" + JS_HARNESS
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


def check_wiring() -> None:
    # The XComponent compatibility layer runs before onMouse/onAxisEvent.
    # Mapper tests alone cannot detect the OS replacing left clicks and wheels with touch.
    main = ETS_ROOT.parent
    module = json.loads((main / "module.json5").read_text(encoding="utf-8"))["module"]
    if module.get("easyGo") != "$profile:easy_go":
        raise AssertionError("module.json5 must reference the native mouse profile via easyGo")
    profile = json.loads((main / "resources/base/profile/easy_go.json").read_text(encoding="utf-8"))
    options = profile.get("tablet", {}).get("multiModalInputOptions", {})
    if options.get("mouse2TouchEventMode") != "disabled":
        raise AssertionError("Tablet must preserve native mouse buttons and wheel over XComponent")

    index_src = INDEX_ETS.read_text(encoding="utf-8")
    settings_src = SETTINGS_VIEW_ETS.read_text(encoding="utf-8")
    model_src = MOBILE_MODEL_ETS.read_text(encoding="utf-8")

    # 1. PersistentStorage keys & @StorageLink bindings
    for key in (
        "deskMateExternalInputEnabled",
        "deskMateExternalMouseRelativeMode",
        "deskMateExternalKeyboardSwapCtrlCmd",
    ):
        if f"PersistentStorage.persistProp('{key}'" not in index_src:
            raise AssertionError(f"Index.ets missing PersistentStorage.persistProp for {key}")
        if f"@StorageLink('{key}')" not in index_src:
            raise AssertionError(f"Index.ets missing @StorageLink for {key}")

    # 2. Display & Keyboard page event bindings
    for needle in (
        "this.handleExternalKeyEvent(event, true)",
        "this.handleExternalMouseEvent(event, true)",
        "this.handleExternalAxisEvent(event, true)",
        "this.handleExternalKeyEvent(event, false)",
        "this.handleExternalMouseEvent(event, false)",
        "this.handleExternalAxisEvent(event, false)",
        "this.handleRootExternalKeyEvent(event)",
        "this.handleRootExternalAxisEvent(event)",
        ".onKeyPreIme(",
        ".onKeyEventDispatch(",
        ".requestFocus(EXTERNAL_INPUT_HOST_ID)",
        ".focusable(true)",
        ".defaultFocus(true)",
    ):
        if needle not in index_src:
            raise AssertionError(f"Index.ets missing external input binding: {needle}")
    if index_src.count(".focusable(true)") < 2 or index_src.count(".defaultFocus(true)") < 2:
        raise AssertionError("Index.ets must bind focusable/defaultFocus on both display and keyboard containers")

    # 3. Release cleanup on background / hide / disappear / navigate / disconnect / HUD / modal / toggle-off
    for fn_name, pattern in (
        ("onPageHide", r"onPageHide\(\):\s*void\s*\{.*?\n  \}"),
        ("onAppForegroundChanged", r"private onAppForegroundChanged\(\):\s*void\s*\{.*?\n  \}"),
        ("aboutToDisappear", r"aboutToDisappear\(\):\s*void\s*\{.*?\n  \}"),
        ("sendReleaseAllAndCancel", r"private sendReleaseAllAndCancel\(\):\s*void\s*\{.*?\n  \}"),
        ("navigate", r"private navigate\(page: Page\):\s*void\s*\{.*?\n  \}"),
        ("cleanupAndReturnHomeOnDisconnect", r"private cleanupAndReturnHomeOnDisconnect\(\):\s*void\s*\{.*?\n  \}"),
    ):
        m = re.search(pattern, index_src, re.DOTALL)
        if not m or "this.releaseExternalInput();" not in m.group(0):
            raise AssertionError(f"Index.ets {fn_name}() must call this.releaseExternalInput()")

    # 4. SettingsView props, callbacks, and toggles inside touchSectionBody()
    touch_body = re.search(r"private touchSectionBody\(\)\s*\{.*?\n  \}", settings_src, re.DOTALL)
    if not touch_body:
        raise AssertionError("SettingsView.ets touchSectionBody() not found")
    for token in (
        "this.externalInputEnabled",
        "this.externalMouseRelativeMode",
        "this.externalKeyboardSwapCtrlCmd",
        "this.onToggleExternalInput",
        "this.onToggleExternalMouseRelative",
        "this.onToggleExternalKeyboardSwapCtrlCmd",
    ):
        if token not in touch_body.group(0):
            raise AssertionError(f"SettingsView.ets touchSectionBody() missing {token}")

    # 5. DisplayHudOverlay and DisplayKeyboardOverlay remain free of outer chained modifiers
    hud_call = re.search(r"DisplayHudOverlay\(\{.*?\n        \}\)", index_src, re.DOTALL)
    if not hud_call:
        raise AssertionError("DisplayHudOverlay call not found")
    after_hud = index_src[hud_call.end():hud_call.end() + 40].lstrip()
    if after_hud.startswith("."):
        raise AssertionError("DisplayHudOverlay must not have outer chained modifiers")

    # 6. MobileWorkspaceModel search aliases
    for alias in ("外接键盘", "外接鼠标", "相对位移"):
        if alias not in model_src:
            raise AssertionError(f"MobileWorkspaceModel.ets missing search alias '{alias}'")

    print("PASS [external_input_wiring] Persistence, Display/Keyboard focus & events, release paths, SettingsView toggles, and search aliases verified")


def main() -> int:
    check_hygiene_and_protocol()
    rc = check_runtime_mapper()
    if rc != 0:
        return rc
    check_wiring()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
