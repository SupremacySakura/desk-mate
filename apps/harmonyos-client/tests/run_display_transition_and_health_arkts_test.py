#!/usr/bin/env python3
"""Offline ArkTS/JS regression test runner for:
1. Real DisplayTransitionState.ets:
   - First-frame wait overlay ('正在协商画面…' / '等待桌面端下发首帧画面') and auto-clear on render progress
   - Mid-stream abnormal stall overlay ('正在恢复画面…' + keyframe/recovery subtitle) and auto-clear only on actual render progress
   - Normal static desktop must NOT trigger '正在恢复画面…'
   - Hard 10s timeout guard latches so overlay does not flicker back immediately
   - Existing mode switch, orientation switch, workMode rejection, non-video mode & background behaviors
2. Real evaluateConnectionHealth() from UiModels.ets + DiagnosticsView.ets / SettingsView.ets wiring:
   - High jitter (90 Hz with outMaxGapMs=48.76 / pushMaxGapMs=52.33) reports '● 存在波动', not '流畅运行' or '连接非常稳定'
   - Recovery / waitingForKeyframe state reports '● 存在波动'
   - Normal low-jitter 90 Hz / 60 Hz / USB links keep '● 连接非常稳定' and '流畅运行'
3. Real Index.ets diagnostic RTT row logic:
   - Wireless channels display 'LAN RTT' (preferring lanRttMs >= 0 ? lanRttMs : linkRttMs) and never 'USB RTT'
   - USB channel keeps 'USB RTT'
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
ETS_ROOT = ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main" / "ets"
TRANSITION_ETS = ETS_ROOT / "deskmate" / "DisplayTransitionState.ets"
UI_MODELS_ETS = ETS_ROOT / "deskmate" / "UiModels.ets"
THEME_TOKENS_ETS = ETS_ROOT / "deskmate" / "ThemeTokens.ets"
DIAG_VIEW_ETS = ETS_ROOT / "components" / "DiagnosticsView.ets"
SETTINGS_CONTROLS_ETS = ETS_ROOT / "components" / "SettingsControls.ets"
SETTINGS_VIEW_ETS = ETS_ROOT / "components" / "SettingsView.ets"
MODE_GRID_VIEW_ETS = ETS_ROOT / "components" / "ModeGridView.ets"
KEYBOARD_TRACKPAD_ETS = ETS_ROOT / "components" / "KeyboardTrackpadView.ets"
TRACKPAD_PANEL_ETS = ETS_ROOT / "components" / "TrackpadPanel.ets"
KEYBOARD_PANEL_ETS = ETS_ROOT / "components" / "KeyboardPanel.ets"
TOUCHBAR_PANEL_ETS = ETS_ROOT / "components" / "TouchBarPanel.ets"
DRAWING_TABLET_ETS = ETS_ROOT / "components" / "DrawingTabletView.ets"
EXPRESS_KEYS_MODAL_ETS = ETS_ROOT / "components" / "ExpressKeysEditorModal.ets"
PRESSURE_CURVE_MODAL_ETS = ETS_ROOT / "components" / "PressureCurveModal.ets"
DISPLAY_HUD_ETS = ETS_ROOT / "components" / "DisplayHudOverlay.ets"
DISPLAY_IME_BAR_ETS = ETS_ROOT / "components" / "DisplayImeBar.ets"
DISPLAY_IME_HELPER_ETS = ETS_ROOT / "deskmate" / "DisplayImeHelper.ets"
STUDIO_GLYPH_DATA_ETS = ETS_ROOT / "components" / "StudioGlyphData.ets"
DEVICE_ENGINE_HPP = ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main" / "cpp" / "device_engine.hpp"
DEVICE_ENGINE_CPP = ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main" / "cpp" / "device_engine.cpp"
NAPI_INIT_CPP = ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main" / "cpp" / "napi_init.cpp"
DEVICE_INDEX_DTS = ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main" / "cpp" / "types" / "libdeskmate_device" / "Index.d.ts"
BG_KEEPER_ETS = ETS_ROOT / "deskmate" / "BackgroundAudioKeeper.ets"
ENTRY_ABILITY_ETS = ETS_ROOT / "entryability" / "EntryAbility.ets"
MODULE_JSON5 = ROOT / "apps" / "harmonyos-client" / "entry" / "src" / "main" / "module.json5"
INDEX_ETS = ETS_ROOT / "pages" / "Index.ets"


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


def transpile_display_transition(ets_source: str) -> str:
    js = re.sub(
        r"export\s+interface\s+DisplayTransitionHealthSample\s*\{[^}]*\}",
        "",
        ets_source,
        flags=re.DOTALL,
    )
    js = re.sub(r"\bexport\s+", "", js)
    js = re.sub(r"\bpublic\s+", "", js)
    js = re.sub(r"\bprivate\s+", "", js)
    js = re.sub(r"\breadonly\s+", "", js)
    # Strip return type annotations on methods: `): void {`
    js = re.sub(r"\)\s*:\s*[A-Za-z_][A-Za-z0-9_]*\s*\{", ") {", js)
    # Strip parameter/variable type annotations (`foo?: Type` or `foo: Type`)
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*\??\s*:\s*"
        r"(?:number|boolean|string|DisplayTransitionHealthSample)\b",
        r"\1",
        js,
    )
    return js


def extract_connection_health_js(ui_models_source: str) -> str:
    match = re.search(
        r"(export\s+function\s+evaluateConnectionHealth\s*\(.*?\n\})",
        ui_models_source,
        re.DOTALL,
    )
    if not match:
        raise AssertionError("evaluateConnectionHealth not found in UiModels.ets")
    js = match.group(1)
    js = re.sub(r"\bexport\s+", "", js)
    js = re.sub(
        r"\)\s*:\s*ConnectionHealthResult\s*\{",
        ") {",
        js,
    )
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(?:ConnectionHealthInput|number|boolean|string)\b",
        r"\1",
        js,
    )
    return js


def extract_should_return_home_js(ui_models_source: str) -> str:
    match = re.search(
        r"(export\s+function\s+shouldReturnHomeOnDisconnect\s*\(.*?\n\})",
        ui_models_source,
        re.DOTALL,
    )
    if not match:
        raise AssertionError("shouldReturnHomeOnDisconnect not found in UiModels.ets")
    js = match.group(1)
    js = re.sub(r"\bexport\s+", "", js)
    js = re.sub(r"\)\s*:\s*boolean\s*\{", ") {", js)
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(?:string|boolean|number)\b",
        r"\1",
        js,
    )
    return js


def verify_step1_ui_and_wiring() -> None:
    controls_src = SETTINGS_CONTROLS_ETS.read_text(encoding="utf-8")
    settings_src = SETTINGS_VIEW_ETS.read_text(encoding="utf-8")
    mode_grid_src = MODE_GRID_VIEW_ETS.read_text(encoding="utf-8")
    hud_src = DISPLAY_HUD_ETS.read_text(encoding="utf-8")
    glyph_data_src = STUDIO_GLYPH_DATA_ETS.read_text(encoding="utf-8")
    theme_src = THEME_TOKENS_ETS.read_text(encoding="utf-8")
    index_src = INDEX_ETS.read_text(encoding="utf-8")

    # 1. Theme token propagation: SettingsControls, SettingsView, ModeGridView
    if "theme().inv" in controls_src or "theme().onInv" in controls_src:
        raise AssertionError("SettingsControls.ets still references theme().inv/onInv")
    if "this.theme().primary" not in controls_src or "this.theme().onPrimary" not in controls_src:
        raise AssertionError("SettingsControls.ets missing theme().primary/onPrimary binding")
    if "theme().inv" in settings_src or "theme().onInv" in settings_src:
        raise AssertionError("SettingsView.ets still references theme().inv/onInv")
    slider_count = len(re.findall(r"\bSlider\s*\(", settings_src))
    block_color_count = len(re.findall(r"\.blockColor\(\s*this\.theme\(\)\.primary\s*\)", settings_src))
    selected_color_count = len(re.findall(r"\.selectedColor\(\s*this\.theme\(\)\.primary\s*\)", settings_src))
    track_color_count = len(re.findall(r"\.trackColor\(\s*this\.theme\(\)\.well\s*\)", settings_src))
    if slider_count < 3 or block_color_count < slider_count or selected_color_count < slider_count or track_color_count < slider_count:
        raise AssertionError(
            f"SettingsView.ets sliders missing theme colors: sliders={slider_count}, "
            f"block={block_color_count}, selected={selected_color_count}, track={track_color_count}"
        )
    if "theme().inv" in mode_grid_src or "theme().onInv" in mode_grid_src:
        raise AssertionError("ModeGridView.ets still references theme().inv/onInv")

    # 2. SettingsView preset sync for customColorDraft
    if not re.search(r"@StorageProp\(ACCENT_PRESET_STORAGE_KEY\)\s+@Watch\('syncCustomColorDraft'\)", settings_src):
        raise AssertionError("SettingsView.ets accentPreset missing @Watch('syncCustomColorDraft')")
    if not re.search(r"@StorageProp\(CUSTOM_ACCENT_HEX_STORAGE_KEY\)\s+@Watch\('syncCustomColorDraft'\)", settings_src):
        raise AssertionError("SettingsView.ets customAccentHex missing @Watch('syncCustomColorDraft')")
    if "this.customColorDraft = preset.hex;" not in settings_src:
        raise AssertionError("SettingsView.ets accentPresetDot click does not sync customColorDraft")
    if "this.theme().primary" not in re.search(r"syncCustomColorDraft\s*\(\s*\)\s*:\s*void\s*\{[^}]*\}", settings_src).group(0):
        raise AssertionError("SettingsView.ets syncCustomColorDraft does not read this.theme().primary")

    # 3. Verify all ThemeTokens preset onPrimary values satisfy luminance rule
    for m in re.finditer(r"hex:\s*'(#[0-9A-Fa-f]{6})'.*?onPrimary:\s*'(#[0-9A-Fa-f]{6})'", theme_src, re.DOTALL):
        hx, onp = m.group(1), m.group(2)
        r, g, b = int(hx[1:3], 16) / 255.0, int(hx[3:5], 16) / 255.0, int(hx[5:7], 16) / 255.0
        lum = 0.299 * r + 0.587 * g + 0.114 * b
        expected = "#1B1C22" if lum > 0.62 else "#FFFFFF"
        if onp.upper() != expected:
            raise AssertionError(f"ThemeTokens preset {hx} lum={lum:.3f} expected onPrimary={expected}, got {onp}")

    # 4. DisplayHudOverlay theme colors, quick telemetry toggle, wireless metrics, hitTest, glyph validity
    for forbidden in ("#3D82FF", "#60A5FA", "#93C5FD", "#DBEAFE", "#BF16243A"):
        if forbidden in hud_src:
            raise AssertionError(f"DisplayHudOverlay.ets still contains hardcoded color {forbidden}")
    for required in (
        "onToggleShowFps",
        "telemetryPillButton",
        "activeTransport",
        "lanRttMs",
        "lanLossPct",
        "this.theme().primary",
        "this.theme().primarySoft",
        "this.theme().onPrimary",
        "this.wakeFromIdle();",
        "this.onToggleShowFps();",
    ):
        if required not in hud_src:
            raise AssertionError(f"DisplayHudOverlay.ets missing required token: {required}")
    telemetry_fn = re.search(r"private telemetryCapsule\(\)\s*\{.*?\n  \}", hud_src, re.DOTALL)
    if not telemetry_fn or ".hitTestBehavior(HitTestMode.None)" not in telemetry_fn.group(0):
        raise AssertionError("DisplayHudOverlay.ets telemetryCapsule() missing HitTestMode.None")
    if hud_src.count("this.telemetryPillButton()") < 2:
        raise AssertionError("DisplayHudOverlay.ets telemetryPillButton() must appear on both left and right docks")

    valid_glyphs = set(re.findall(r"name:\s*'([^']+)'", glyph_data_src))
    for gname in re.findall(r"StudioGlyph\(\s*\{[^}]*name:\s*'([^']+)'", hud_src, re.DOTALL):
        if gname not in valid_glyphs:
            raise AssertionError(f"DisplayHudOverlay.ets uses unknown StudioGlyph name: {gname}")

    # 5. Index.ets wiring for HUD & disconnect-return-home
    for required in (
        "shouldReturnHomeOnDisconnect(",
        "onToggleShowFps: () => this.toggleShowFps(!this.showFps)",
        "activeTransport: this.activeTransport",
        "lanRttMs: this.lanRttMs",
        "lanLossPct: this.lanLossPct",
    ):
        if required not in index_src:
            raise AssertionError(f"Index.ets missing required Step 1 wiring: {required}")


def verify_step2_ui_and_wiring() -> None:
    glyph_data_src = STUDIO_GLYPH_DATA_ETS.read_text(encoding="utf-8")
    valid_glyphs = set(re.findall(r"name:\s*'([^']+)'", glyph_data_src))
    mode_grid_src = MODE_GRID_VIEW_ETS.read_text(encoding="utf-8")
    hud_src = DISPLAY_HUD_ETS.read_text(encoding="utf-8")
    index_src = INDEX_ETS.read_text(encoding="utf-8")
    pressure_src = PRESSURE_CURVE_MODAL_ETS.read_text(encoding="utf-8")

    # 1. ModeGridView.ets: 2-column grid, subtitle in grid card, unified bottom control card
    grid_rows_fn = re.search(
        r"private gridRows\(.*?\n  \}", mode_grid_src, re.DOTALL
    )
    if not grid_rows_fn:
        raise AssertionError("ModeGridView.ets missing gridRows()")
    if "const cols: number = 2;" not in grid_rows_fn.group(0):
        raise AssertionError("ModeGridView.ets gridRows() must use 2 columns (not 4)")
    grid_card_fn = re.search(
        r"private modeGridCard\(.*?\n  \}", mode_grid_src, re.DOTALL
    )
    if not grid_card_fn or "this.modeSubtitle(spec)" not in grid_card_fn.group(0):
        raise AssertionError("ModeGridView.ets modeGridCard() must display modeSubtitle(spec)")
    if "this.bottomControlCard()" not in mode_grid_src:
        raise AssertionError("ModeGridView.ets missing unified bottomControlCard()")
    bottom_card_fn = re.search(
        r"private bottomControlCard\(.*?\n  \}", mode_grid_src, re.DOTALL
    )
    if not bottom_card_fn or "this.theme().card" not in bottom_card_fn.group(0):
        raise AssertionError("ModeGridView.ets bottomControlCard() must use theme().card")
    if "calc(" in mode_grid_src:
        raise AssertionError("ModeGridView.ets must not use CSS calc() in ArkUI")
    for gname in re.findall(r"glyph:\s*'([^']+)'", mode_grid_src):
        if gname not in valid_glyphs:
            raise AssertionError(f"ModeGridView.ets MODE_COVERS uses unknown glyph: {gname}")

    # 2. All Step 2 views/modals: no hardcoded #3D82FF/#60A5FA/#2E7BFF, no theme().inv/onInv, Oink linked
    step2_paths = [
        MODE_GRID_VIEW_ETS,
        KEYBOARD_TRACKPAD_ETS,
        TRACKPAD_PANEL_ETS,
        KEYBOARD_PANEL_ETS,
        TOUCHBAR_PANEL_ETS,
        DRAWING_TABLET_ETS,
        EXPRESS_KEYS_MODAL_ETS,
        PRESSURE_CURVE_MODAL_ETS,
        DISPLAY_HUD_ETS,
    ]
    for path in step2_paths:
        src = path.read_text(encoding="utf-8")
        for forbidden in ("#3D82FF", "#60A5FA", "#2E7BFF"):
            if re.search(re.escape(forbidden), src, re.IGNORECASE):
                raise AssertionError(f"{path.name} still contains hardcoded blue {forbidden}")
        if "theme().inv" in src or "theme().onInv" in src:
            raise AssertionError(f"{path.name} still references theme().inv/onInv")
        if "resolveOinkPalette" not in src:
            raise AssertionError(f"{path.name} missing resolveOinkPalette binding")
        for key_name in (
            "APPEARANCE_MODE_STORAGE_KEY",
            "SYSTEM_DARK_MODE_STORAGE_KEY",
            "ACCENT_PRESET_STORAGE_KEY",
            "CUSTOM_ACCENT_HEX_STORAGE_KEY",
        ):
            if key_name not in src:
                raise AssertionError(f"{path.name} missing @StorageProp key {key_name}")
        # Strict glyph validation across every StudioGlyph call in Step 2 components
        for gname in re.findall(r"StudioGlyph\(\s*\{[^}]*name:\s*'([^']+)'", src, re.DOTALL):
            if gname not in valid_glyphs:
                raise AssertionError(f"{path.name} uses unknown StudioGlyph name: {gname}")

    # 3. No legacy dm_* color resources in keyboard/trackpad files
    for path in (KEYBOARD_TRACKPAD_ETS, TRACKPAD_PANEL_ETS, KEYBOARD_PANEL_ETS):
        src = path.read_text(encoding="utf-8")
        if "app.color.dm_" in src:
            raise AssertionError(f"{path.name} still references legacy $r('app.color.dm_*')")

    # 4. PressureCurveModal redraws canvases when theme changes
    for key_name in (
        "APPEARANCE_MODE_STORAGE_KEY",
        "SYSTEM_DARK_MODE_STORAGE_KEY",
        "ACCENT_PRESET_STORAGE_KEY",
        "CUSTOM_ACCENT_HEX_STORAGE_KEY",
    ):
        pat = rf"@StorageProp\({key_name}\)\s+@Watch\('onThemeChanged'\)"
        if not re.search(pat, pressure_src):
            raise AssertionError(f"PressureCurveModal.ets {key_name} missing @Watch('onThemeChanged')")

    # 5. DisplayHudOverlay warm charcoal glass + HitTestMode.None preserved
    for old_glass in ("#9914161A", "#D914161A"):
        if old_glass in hud_src:
            raise AssertionError(f"DisplayHudOverlay.ets still contains cool glass {old_glass}")
    if "#B81B1A18" not in hud_src or "#D91B1A18" not in hud_src:
        raise AssertionError("DisplayHudOverlay.ets missing Oink warm charcoal glass tones")
    build_tail = hud_src[hud_src.rfind("build()"):]
    if ".hitTestBehavior(HitTestMode.None)" not in build_tail:
        raise AssertionError("DisplayHudOverlay.ets root Stack missing HitTestMode.None")

    # 6. Index.ets display transition loading overlay uses Oink palette card + bg + primary
    transition_block = re.search(
        r"if \(this\.page === 'display' && this\.displayTransitionVisible && this\.transitionMaskEnabled\) \{.*?\n        \}",
        index_src,
        re.DOTALL,
    )
    if not transition_block:
        raise AssertionError("Index.ets display transition overlay block not found")
    tb = transition_block.group(0)
    for token in (
        "this.currentPalette().bg",
        "this.currentPalette().card",
        "this.currentPalette().border",
        "this.currentPalette().primary",
        "this.currentPalette().text",
        "this.currentPalette().text2",
    ):
        if token not in tb:
            raise AssertionError(f"Index.ets display transition overlay missing {token}")


def extract_theme_hex_helpers_js(theme_source: str) -> str:
    match = re.search(
        r"(const HEX_COLOR_PATTERN.*?return fallback;\s*\})",
        theme_source,
        re.DOTALL,
    )
    helpers_match = re.search(
        r"(export function hexWithAlpha.*?^export function hexToRgba.*?^\})",
        theme_source,
        re.DOTALL | re.MULTILINE,
    )
    if not match or not helpers_match:
        raise AssertionError("hexWithAlpha/hexToRgba helpers not found in ThemeTokens.ets")
    js = match.group(1) + "\n" + helpers_match.group(1)
    js = re.sub(r"\bexport\s+", "", js)
    js = re.sub(r"\)\s*:\s*(?:string|boolean|number)\s*\{", ") {", js)
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(?:string|boolean|number|RegExp)\b",
        r"\1",
        js,
    )
    js = js.replace("fallback = '#F5B82E'", "fallback = '#F5B82E'")
    return js


def extract_bg_keep_alive_js(keeper_source: str) -> str:
    match = re.search(
        r"(export function evaluateBackgroundKeepAlive\s*\(.*?\n\})",
        keeper_source,
        re.DOTALL,
    )
    if not match:
        raise AssertionError("evaluateBackgroundKeepAlive not found in BackgroundAudioKeeper.ets")
    js = match.group(1)
    js = re.sub(r"\bexport\s+", "", js)
    js = re.sub(r"\)\s*:\s*BackgroundKeepAlivePlan\s*\{", ") {", js)
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*Array<string>",
        r"\1",
        js,
    )
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(?:BackgroundKeepAliveInput|boolean|string|number)\b",
        r"\1",
        js,
    )
    return js


def verify_step2b_background_keep_alive() -> None:
    import json

    module_text = MODULE_JSON5.read_text(encoding="utf-8")
    module_data = json.loads(module_text)
    permissions = [p["name"] for p in module_data["module"]["requestPermissions"]]
    expected_perms = [
        "ohos.permission.INTERNET",
        "ohos.permission.VIBRATE",
        "ohos.permission.KEEP_BACKGROUND_RUNNING",
        "ohos.permission.MICROPHONE",
    ]
    if permissions != expected_perms:
        raise AssertionError(f"module.json5 permissions changed unexpectedly: {permissions}")

    abilities = module_data["module"]["abilities"]
    entry = next(a for a in abilities if a["name"] == "EntryAbility")
    bg_modes = entry.get("backgroundModes", [])
    if "multiDeviceConnection" not in bg_modes or "audioPlayback" not in bg_modes:
        raise AssertionError(f"module.json5 backgroundModes missing required modes: {bg_modes}")
    if "audioRecording" in bg_modes:
        raise AssertionError("module.json5 must NOT declare audioRecording")
    if bg_modes != ["multiDeviceConnection", "audioPlayback"]:
        raise AssertionError(f"module.json5 backgroundModes unexpected order/values: {bg_modes}")

    keeper_src = BG_KEEPER_ETS.read_text(encoding="utf-8")
    for required in (
        "export interface BackgroundKeepAliveInput",
        "export interface BackgroundKeepAlivePlan",
        "export function evaluateBackgroundKeepAlive",
        "startBackgroundRunning(context, bgModes, agent)",
        "updateBackgroundRunning(context, bgModes)",
        "stopBackgroundRunning(context)",
        "on('continuousTaskCancel', this.handleTaskCancel)",
        "off('continuousTaskCancel', this.handleTaskCancel)",
        "setSystemCancelCallback(",
        "桌伴副屏 · 音频输出",
    ):
        if required not in keeper_src:
            raise AssertionError(f"BackgroundAudioKeeper.ets missing required token: {required}")
    if "audioRecording" in keeper_src:
        raise AssertionError("BackgroundAudioKeeper.ets must not reference audioRecording")
    if re.search(r":\s*any\b", keeper_src):
        raise AssertionError("BackgroundAudioKeeper.ets must not use 'any'")

    index_src = INDEX_ETS.read_text(encoding="utf-8")
    for required in (
        "evaluateBackgroundKeepAlive(",
        "syncKeepAlive(",
        "stopBackgroundKeepAlive()",
        "bgKeepAliveSuppressedByCancel",
        "setSystemCancelCallback(",
    ):
        if required not in index_src:
            raise AssertionError(f"Index.ets missing Step 2b keep-alive wiring: {required}")

    ability_src = ENTRY_ABILITY_ETS.read_text(encoding="utf-8")
    if "native.noteLifecycle('background');" not in ability_src:
        raise AssertionError("EntryAbility.ets onBackground() must preserve native.noteLifecycle('background')")
    if "stopBackgroundRunning(this.context)" not in ability_src:
        raise AssertionError("EntryAbility.ets onDestroy() must call stopBackgroundRunning(this.context)")


def extract_index_rtt_mapping_js(index_source: str) -> str:
    match = re.search(
        r"(const\s+isLanRow\s*:\s*boolean\s*=.*?const\s+rowRttLabel\s*:\s*string\s*=.*?;)",
        index_source,
        re.DOTALL,
    )
    if not match:
        raise AssertionError("Index.ets RTT label mapping block not found")
    row_match = re.search(
        r"(\{\s*label:\s*'链路与解码延迟',\s*value:\s*`[^`]+`\s*\})",
        index_source,
    )
    if not row_match:
        raise AssertionError("Index.ets '链路与解码延迟' row not found")
    block = match.group(1) + "\nconst rttRow = " + row_match.group(1) + ";\nreturn rttRow;"
    block = re.sub(
        r"\b(const|let|var)\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(?:number|boolean|string)\s*=",
        r"\1 \2 =",
        block,
    )
    return block


JS_TEST_BODY = r"""
let failures = 0;
function check(cond, name, detail) {
  if (!cond) {
    print("FAIL [" + name + "] " + detail);
    failures++;
  }
}

function makeHealth(overrides) {
  return Object.assign({
    inForegroundWithSurface: true,
    workMode: 1,
    framesReceived: 100,
    framesRendered: 100,
    framesDroppedWaitingKeyframe: 0,
    lanUnrecoverable: 0,
    decoderRecoveries: 0,
    waitingForKeyframe: false,
    reconnectPending: false,
  }, overrides || {});
}

// 1. First frame pending shows '正在协商画面…' and auto-clears once framesRendered advances
{
  const dt = new DisplayTransitionState();
  dt.onSessionSample(true, true, 'starting', 1, 0, 0, 0, 1000, makeHealth({ framesReceived: 0, framesRendered: 0 }));
  check(dt.isVisible(), "first_frame", "visible before first frame");
  check(dt.getTitle() === '正在协商画面…', "first_frame", "title mismatch: " + dt.getTitle());
  check(dt.getSubtitle() === '等待桌面端下发首帧画面', "first_frame", "subtitle mismatch: " + dt.getSubtitle());

  dt.onSessionSample(true, true, 'streaming', 1, 0, 1, 0, 1500, makeHealth({ framesReceived: 1, framesRendered: 0 }));
  check(dt.isVisible(), "first_frame", "still visible while rendered == 0");

  dt.onSessionSample(true, true, 'streaming', 1, 1, 1, 0, 1600, makeHealth({ framesReceived: 2, framesRendered: 1 }));
  check(!dt.isVisible(), "first_frame", "auto-clears after first frame renders");
}

// 2. Mid-stream abnormal stall (waitingForKeyframe / drops / unrecoverable / recovery) shows '正在恢复画面…'
{
  const dt = new DisplayTransitionState();
  dt.onSessionSample(true, true, 'streaming', 1, 10, 1, 0, 1000, makeHealth({ framesReceived: 100, framesRendered: 100 }));
  check(!dt.isVisible(), "stall_wait_kf", "healthy baseline hidden");

  dt.onSessionSample(true, true, 'streaming', 1, 10, 1, 0, 1500, makeHealth({
    framesReceived: 120, framesRendered: 100, waitingForKeyframe: true
  }));
  check(!dt.isVisible(), "stall_wait_kf", "not shown before 1200ms threshold");

  dt.onSessionSample(true, true, 'streaming', 1, 10, 1, 0, 2200, makeHealth({
    framesReceived: 140, framesRendered: 100, waitingForKeyframe: true, framesDroppedWaitingKeyframe: 5
  }));
  check(dt.isVisible(), "stall_wait_kf", "shown at 1200ms abnormal stall");
  check(dt.getReason() === 'stall_recovery', "stall_wait_kf", "reason mismatch: " + dt.getReason());
  check(dt.getTitle() === '正在恢复画面…', "stall_wait_kf", "title mismatch: " + dt.getTitle());
  check(dt.getSubtitle().indexOf('关键帧') >= 0, "stall_wait_kf", "subtitle should mention keyframe: " + dt.getSubtitle());

  // Even if waitingForKeyframe clears before the frame renders, overlay stays visible until framesRendered advances
  dt.onSessionSample(true, true, 'streaming', 1, 10, 1, 0, 2300, makeHealth({
    framesReceived: 141, framesRendered: 100, waitingForKeyframe: false
  }));
  check(dt.isVisible(), "stall_wait_kf", "stays visible until render actually advances");

  // Render advances -> auto-clears!
  dt.onSessionSample(true, true, 'streaming', 1, 11, 1, 0, 2350, makeHealth({
    framesReceived: 142, framesRendered: 101, waitingForKeyframe: false
  }));
  check(!dt.isVisible(), "stall_wait_kf", "auto-clears after rendered count advances");
}

// 2B. reconnectPending / reconfiguring / awaiting_first_idr triggers '正在恢复画面…' after first frame
{
  const dt = new DisplayTransitionState();
  dt.onSessionSample(true, true, 'streaming', 1, 5, 1, 0, 1000, makeHealth({ framesReceived: 50, framesRendered: 50 }));
  dt.onSessionSample(true, true, 'streaming', 1, 5, 1, 0, 1100, makeHealth({
    framesReceived: 50, framesRendered: 50, reconnectPending: true
  }));
  check(dt.isVisible(), "stall_reconnect", "shown immediately on reconnectPending");
  check(dt.getTitle() === '正在恢复画面…', "stall_reconnect", "title mismatch: " + dt.getTitle());
  dt.onSessionSample(true, true, 'streaming', 1, 6, 1, 0, 1400, makeHealth({
    framesReceived: 52, framesRendered: 51, reconnectPending: false
  }));
  check(!dt.isVisible(), "stall_reconnect", "clears after render advances");

  const dt2 = new DisplayTransitionState();
  dt2.onSessionSample(true, true, 'streaming', 1, 5, 1, 0, 1000, makeHealth({ framesReceived: 50, framesRendered: 50 }));
  dt2.onSessionSample(true, true, 'awaiting_first_idr', 1, 5, 1, 0, 1050, makeHealth({
    framesReceived: 50, framesRendered: 50
  }));
  check(dt2.isVisible(), "reconfigure_awaiting_idr", "shown on awaiting_first_idr");
  check(dt2.getReason() === 'reconfigure', "reconfigure_awaiting_idr", "expected reason reconfigure, got " + dt2.getReason());
  check(dt2.getTitle() === '正在重新协商画面…', "reconfigure_awaiting_idr", "title mismatch: " + dt2.getTitle());
  dt2.onSessionSample(true, true, 'streaming', 1, 6, 1, 0, 1300, makeHealth({
    framesReceived: 52, framesRendered: 51
  }));
  check(!dt2.isVisible(), "reconfigure_awaiting_idr", "clears when keyframe renders");

  const dt3 = new DisplayTransitionState();
  dt3.onSessionSample(true, true, 'streaming', 1, 5, 1, 0, 1000, makeHealth({ framesReceived: 50, framesRendered: 50 }));
  dt3.onSessionSample(true, true, 'reconfiguring', 1, 5, 1, 0, 1050, makeHealth({
    framesReceived: 50, framesRendered: 50
  }));
  check(dt3.isVisible(), "reconfigure_stage", "shown on reconfiguring");
  check(dt3.getReason() === 'reconfigure', "reconfigure_stage", "expected reason reconfigure, got " + dt3.getReason());
  check(dt3.getTitle() === '正在重新协商画面…', "reconfigure_stage", "title mismatch: " + dt3.getTitle());
  dt3.onSessionSample(true, true, 'streaming', 1, 6, 1, 0, 1300, makeHealth({
    framesReceived: 52, framesRendered: 51
  }));
  check(!dt3.isVisible(), "reconfigure_stage", "clears when keyframe renders");
}

// 3. Normal static desktop must NOT trigger '正在恢复画面…'
{
  const dt = new DisplayTransitionState();
  dt.onSessionSample(true, true, 'streaming', 1, 10, 1, 0, 1000, makeHealth({ framesReceived: 100, framesRendered: 100 }));
  for (let t = 2000; t <= 12000; t += 1000) {
    dt.onSessionSample(true, true, 'streaming', 1, 10, 1, 0, t, makeHealth({ framesReceived: 100, framesRendered: 100 }));
    check(!dt.isVisible(), "static_desktop", "static desktop must not show overlay at t=" + t);
  }
}

// 4. Hard 10s timeout guard latches so overlay does not flicker back on the next poll
{
  const dt = new DisplayTransitionState();
  dt.onSessionSample(true, true, 'streaming', 1, 0, 1, 0, 1000, makeHealth({ framesReceived: 0, framesRendered: 0 }));
  check(dt.isVisible(), "first_frame_timeout", "visible initially");
  dt.onSessionSample(true, true, 'streaming', 1, 0, 1, 0, 11000, makeHealth({ framesReceived: 0, framesRendered: 0 }));
  check(!dt.isVisible(), "first_frame_timeout", "clears at 10s timeout");
  dt.onSessionSample(true, true, 'streaming', 1, 0, 1, 0, 11500, makeHealth({ framesReceived: 0, framesRendered: 0 }));
  check(!dt.isVisible(), "first_frame_timeout", "stays latched after timeout");
}

// 5. Mode switch / orientation switch / workMode rejection preserved
{
  const dt = new DisplayTransitionState();
  dt.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 5, 1, 2, 1000);
  check(dt.isVisible() && dt.getTitle() === '正在切换为镜像主屏…', "mode_switch", "mirror switch title");
  dt.onSessionSample(true, true, 'streaming', 1, 5, 1, 2, 1100, makeHealth({ workMode: 1, framesRendered: 10 }));
  check(dt.isVisible(), "mode_switch", "stays visible before mirror ack");
  dt.onSessionSample(true, true, 'streaming', 3, 6, 1, 3, 1400, makeHealth({ workMode: 3, framesRendered: 11 }));
  check(!dt.isVisible(), "mode_switch", "clears on mirror keyframe render");

  dt.beginOrientationSwitch(true, 6, 1, 2000);
  check(dt.isVisible() && dt.getTitle() === '正在切换为竖屏副屏…', "orientation_switch", "portrait title");
  dt.onWorkModeRejected();
  check(!dt.isVisible(), "workmode_rejected", "clears on rejection");
}

// 6. Health evaluation: jitter, recovery, and smooth USB/LAN streams
{
  // 90 Hz severe jitter (exact reported values, even with jitter3x === 1)
  const hJitter = evaluateConnectionHealth({
    connected: true,
    frameReady: true,
    channelLabel: 'LAN UDP+FEC',
    rttMs: 4.5,
    lossPct: 0,
    fps: 89,
    targetRefreshHz: 90,
    decoderOutMaxGapMs: 48.76,
    decoderPushMaxGapMs: 52.33,
    decoderOutJitter3x: 1,
    decoderPushJitter3x: 1,
    waitingForKeyframe: false,
    recovering: false,
  });
  check(hJitter.title === '● 存在波动', "health_jitter_90hz", "expected 存在波动, got " + hJitter.title);
  check(hJitter.subtitle.indexOf('流畅运行') < 0, "health_jitter_90hz", "must not say 流畅运行: " + hJitter.subtitle);
  check(hJitter.stabilityPct < 90, "health_jitter_90hz", "stabilityPct should reflect jitter, got " + hJitter.stabilityPct);
  check(hJitter.isUnstable === true, "health_jitter_90hz", "isUnstable expected true");

  // Repeated severe stall (>= 500ms AND jitter3x >= 2) MUST report 存在波动
  const hRepeatStall = evaluateConnectionHealth({
    connected: true,
    frameReady: true,
    channelLabel: 'LAN UDP+FEC',
    rttMs: 4.0,
    lossPct: 0,
    fps: 89,
    targetRefreshHz: 90,
    decoderOutMaxGapMs: 650,
    decoderPushMaxGapMs: 650,
    decoderOutJitter3x: 2,
    decoderPushJitter3x: 2,
    waitingForKeyframe: false,
    recovering: false,
  });
  check(hRepeatStall.title === '● 存在波动', "health_repeat_stall", "expected 存在波动, got " + hRepeatStall.title);
  check(hRepeatStall.subtitle.indexOf('流畅运行') < 0, "health_repeat_stall", "must not say 流畅运行: " + hRepeatStall.subtitle);
  check(hRepeatStall.hasSevereJitter === true, "health_repeat_stall", "hasSevereJitter expected true");

  // Static desktop (fps=0 or fps=3, long idle gap, zero loss, not waiting/recovering) -> 非常稳定 on USB & LAN
  for (const [label, ch, fpsVal] of [
    ["static_usb_0", "USB-C", 0],
    ["static_usb_3", "USB-C", 3],
    ["static_lan_0", "LAN UDP+FEC", 0],
    ["static_lan_3", "LAN UDP+FEC", 3],
  ]) {
    const hs = evaluateConnectionHealth({
      connected: true,
      frameReady: true,
      channelLabel: ch,
      rttMs: 3.0,
      lossPct: 0,
      fps: fpsVal,
      targetRefreshHz: 90,
      decoderOutMaxGapMs: 1200,
      decoderPushMaxGapMs: 1200,
      decoderOutJitter3x: 1,
      decoderPushJitter3x: 1,
      waitingForKeyframe: false,
      recovering: false,
    });
    check(hs.title === '● 连接非常稳定', label, "expected 连接非常稳定, got " + hs.title);
    check(hs.subtitle.indexOf('帧间隔波动较大') < 0, label, "must not falsely warn jitter: " + hs.subtitle);
    check(hs.stabilityPct === 100, label, "expected 100%, got " + hs.stabilityPct);
  }

  // Wake from 2s idle into smooth 90 FPS (single >=500ms spike, jitter3x <= 1, loss < 0.5%) -> 非常稳定
  const hWake = evaluateConnectionHealth({
    connected: true,
    frameReady: true,
    channelLabel: 'LAN UDP+FEC',
    rttMs: 3.5,
    lossPct: 0,
    fps: 90,
    targetRefreshHz: 90,
    decoderOutMaxGapMs: 2000,
    decoderPushMaxGapMs: 2000,
    decoderOutJitter3x: 1,
    decoderPushJitter3x: 1,
    waitingForKeyframe: false,
    recovering: false,
  });
  check(hWake.title === '● 连接非常稳定', "health_idle_wake", "expected 连接非常稳定, got " + hWake.title);
  check(hWake.subtitle.indexOf('帧间隔波动较大') < 0, "health_idle_wake", "must not falsely warn jitter: " + hWake.subtitle);
  check(hWake.stabilityPct === 100, "health_idle_wake", "expected 100%, got " + hWake.stabilityPct);

  // Wake spike WITH elevated packet loss (>= 0.5%) still flags 存在波动
  const hWakeLoss = evaluateConnectionHealth({
    connected: true,
    frameReady: true,
    channelLabel: 'LAN UDP+FEC',
    rttMs: 3.5,
    lossPct: 0.8,
    fps: 90,
    targetRefreshHz: 90,
    decoderOutMaxGapMs: 1200,
    decoderPushMaxGapMs: 1200,
    decoderOutJitter3x: 1,
    decoderPushJitter3x: 1,
    waitingForKeyframe: false,
    recovering: false,
  });
  check(hWakeLoss.title === '● 存在波动', "health_wake_with_loss", "expected 存在波动, got " + hWakeLoss.title);

  // Recovering / waitingForKeyframe state
  const hRecover = evaluateConnectionHealth({
    connected: true,
    frameReady: true,
    channelLabel: 'LAN UDP+FEC',
    rttMs: 3.0,
    lossPct: 0,
    fps: 0,
    targetRefreshHz: 90,
    decoderOutMaxGapMs: 12.0,
    decoderPushMaxGapMs: 12.0,
    waitingForKeyframe: true,
    recovering: true,
  });
  check(hRecover.title === '● 存在波动', "health_recovering", "expected 存在波动, got " + hRecover.title);
  check(hRecover.subtitle.indexOf('流畅运行') < 0, "health_recovering", "must not say 流畅运行: " + hRecover.subtitle);

  // Smooth 90 Hz LAN
  const hLanOk = evaluateConnectionHealth({
    connected: true,
    frameReady: true,
    channelLabel: 'LAN UDP+FEC',
    rttMs: 3.2,
    lossPct: 0,
    fps: 90,
    targetRefreshHz: 90,
    decoderOutMaxGapMs: 13.5,
    decoderPushMaxGapMs: 14.0,
    waitingForKeyframe: false,
    recovering: false,
  });
  check(hLanOk.title === '● 连接非常稳定', "health_lan_ok", "expected 连接非常稳定, got " + hLanOk.title);
  check(hLanOk.subtitle.indexOf('流畅运行') >= 0, "health_lan_ok", "expected 流畅运行, got " + hLanOk.subtitle);
  check(hLanOk.stabilityPct === 100, "health_lan_ok", "expected 100%, got " + hLanOk.stabilityPct);

  // Smooth 60 Hz USB
  const hUsbOk = evaluateConnectionHealth({
    connected: true,
    frameReady: true,
    channelLabel: 'USB-C',
    rttMs: 1.8,
    lossPct: 0,
    fps: 60,
    targetRefreshHz: 60,
    decoderOutMaxGapMs: 18.2,
    decoderPushMaxGapMs: 19.1,
    waitingForKeyframe: false,
    recovering: false,
  });
  check(hUsbOk.title === '● 连接非常稳定', "health_usb_ok", "expected 连接非常稳定, got " + hUsbOk.title);
  check(hUsbOk.subtitle === 'USB-C · 60 FPS 流畅运行', "health_usb_ok", "unexpected subtitle: " + hUsbOk.subtitle);
}
"""


def transpile_display_ime_helper(ets_source: str) -> str:
    js = re.sub(
        r"export\s+interface\s+[A-Za-z_][A-Za-z0-9_]*\s*\{[^}]*\}",
        "",
        ets_source,
        flags=re.DOTALL,
    )
    js = re.sub(r"\bexport\s+", "", js)
    js = re.sub(r"\)\s*:\s*DisplayImeHidStroke\s*\|\s*undefined\s*\{", ") {", js)
    js = re.sub(
        r"\)\s*:\s*(?:DisplayImeChangeResult|DisplayImeSubmitResult|DisplayImeAsciiFallback|DisplayImeAsciiKeySequence|string|number|boolean)\s*\{",
        ") {",
        js,
    )
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*Array<[^>]+>",
        r"\1",
        js,
    )
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*DisplayImeHidStroke\s*\|\s*undefined",
        r"\1",
        js,
    )
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(?:DisplayImeAsciiFallback|DisplayImeHidStroke|string|number|boolean)\b",
        r"\1",
        js,
    )
    return js


def verify_display_ime_static_wiring() -> None:
    glyph_src = STUDIO_GLYPH_DATA_ETS.read_text(encoding="utf-8")
    valid_glyphs = set(re.findall(r"name:\s*'([^']+)'", glyph_src))
    assert valid_glyphs, "No glyphs parsed from StudioGlyphData.ets"

    hud_src = DISPLAY_HUD_ETS.read_text(encoding="utf-8")
    assert "imePillButton(" in hud_src, "DisplayHudOverlay missing imePillButton"
    assert "onToggleIme" in hud_src, "DisplayHudOverlay missing onToggleIme"
    assert "Text('输入法')" in hud_src, "DisplayHudOverlay missing '输入法' label"
    ime_builder = hud_src.split("private imePillButton()", 1)[1].split("@Builder", 1)[0]
    for gname in re.findall(r"name:\s*'([^']+)'", ime_builder):
        assert gname in valid_glyphs, f"imePillButton uses unknown glyph '{gname}'"

    bar_src = DISPLAY_IME_BAR_ETS.read_text(encoding="utf-8")
    for token in (
        "APPEARANCE_MODE_STORAGE_KEY",
        "SYSTEM_DARK_MODE_STORAGE_KEY",
        "ACCENT_PRESET_STORAGE_KEY",
        "CUSTOM_ACCENT_HEX_STORAGE_KEY",
        "resolveOinkPalette",
        "$$this.draft",
        "keepEditableState()",
        "processDisplayImeChange(",
        "processDisplayImeSubmit(",
        "deskmate_display_ime_input",
        "stopEditing()",
        "focusControl.requestFocus",
    ):
        assert token in bar_src, f"DisplayImeBar.ets missing '{token}'"
    for banned in ("#3D82FF", "#60A5FA"):
        assert banned.lower() not in bar_src.lower(), f"DisplayImeBar.ets contains legacy blue {banned}"

    index_src = INDEX_ETS.read_text(encoding="utf-8")
    for token in (
        "displayImeOpen",
        "hostSupportsTextInput",
        "DisplayImeBar({",
        "native.sendTextInput(",
        "rc !== 0",
        "buildAsciiFallbackKeySequence(",
        "this.displayImeOpen = false",
        "imeActive: this.displayImeOpen",
        "onToggleIme:",
    ):
        assert token in index_src, f"Index.ets missing '{token}'"
    assert index_src.count("this.displayImeOpen = false") >= 5, (
        "Index.ets must close displayImeOpen on disconnect/leave/hide/background/close"
    )

    ui_models_src = UI_MODELS_ETS.read_text(encoding="utf-8")
    assert "hostSupportsTextInput?: boolean;" in ui_models_src

    eng_hpp = DEVICE_ENGINE_HPP.read_text(encoding="utf-8")
    for token in ("SendTextInput(", "DrainOrderedInputAndText(", "text_input_outbound_queue_", "has_pending_text_input_"):
        assert token in eng_hpp, f"device_engine.hpp missing '{token}'"

    eng_cpp = DEVICE_ENGINE_CPP.read_text(encoding="utf-8")
    assert "0xE1" in DISPLAY_IME_HELPER_ETS.read_text(encoding="utf-8"), (
        "DisplayImeHelper.ets must emit real Left Shift 0xE1 down/up for ASCII fallback"
    )
    for token in (
        "DeviceEngine::SendTextInput",
        "kMaxTextInputBytes",
        "kInputCapTextInput",
        "send_text_input(",
        '\\"hostSupportsTextInput\\":',
    ):
        assert token in eng_cpp, f"device_engine.cpp missing '{token}'"
    assert eng_cpp.count("send_text_input(") >= 2, (
        "device_engine.cpp must drain text_input_outbound_queue_ in both USB and LAN loops"
    )
    assert eng_cpp.count("text_input_outbound_queue_.clear()") >= 4, (
        "device_engine.cpp must clear text_input_outbound_queue_ in all session teardown/rebuild blocks"
    )

    napi_src = NAPI_INIT_CPP.read_text(encoding="utf-8")
    assert '"sendTextInput"' in napi_src and "SendTextInput" in napi_src

    dts_src = DEVICE_INDEX_DTS.read_text(encoding="utf-8")
    assert "export const sendTextInput: (text: string) => number;" in dts_src
    print("PASS: static wiring for HarmonyOS 0x1D TextInput + DisplayImeBar + DisplayHudOverlay verified")


def main() -> int:
    verify_display_ime_static_wiring()
    transition_src = TRANSITION_ETS.read_text(encoding="utf-8")
    ui_models_src = UI_MODELS_ETS.read_text(encoding="utf-8")
    diag_view_src = DIAG_VIEW_ETS.read_text(encoding="utf-8")
    settings_view_src = SETTINGS_VIEW_ETS.read_text(encoding="utf-8")
    index_src = INDEX_ETS.read_text(encoding="utf-8")

    # Verify both views call the shared evaluator
    if "evaluateConnectionHealth(" not in diag_view_src:
        print("FAIL [wiring] DiagnosticsView.ets does not call evaluateConnectionHealth")
        return 1
    if "evaluateConnectionHealth(" not in settings_view_src:
        print("FAIL [wiring] SettingsView.ets does not call evaluateConnectionHealth")
        return 1
    if "decoderOutJitter3x" not in diag_view_src or "decoderPushJitter3x" not in diag_view_src:
        print("FAIL [wiring] DiagnosticsView.ets missing jitter3x forwarding")
        return 1
    if "decoderOutJitter3x" not in settings_view_src or "decoderPushJitter3x" not in settings_view_src:
        print("FAIL [wiring] SettingsView.ets missing jitter3x forwarding")
        return 1
    if "winOutJitter3x" not in index_src or "winPushJitter3x" not in index_src:
        print("FAIL [wiring] Index.ets missing completed+live window jitter3x merge")
        return 1
    if re.search(r"\bany\b", re.search(r"export interface ConnectionHealthInput.*", ui_models_src, re.DOTALL).group(0)):
        print("FAIL [strict_arkts] Found 'any' in ConnectionHealth/evaluateConnectionHealth block")
        return 1
    if "USB RTT ${" in index_src:
        print("FAIL [rtt_hardcode] Index.ets still contains hardcoded 'USB RTT ${'")
        return 1

    verify_step1_ui_and_wiring()
    verify_step2_ui_and_wiring()
    verify_step2b_background_keep_alive()

    theme_src = THEME_TOKENS_ETS.read_text(encoding="utf-8")
    keeper_src = BG_KEEPER_ETS.read_text(encoding="utf-8")
    theme_hex_js = extract_theme_hex_helpers_js(theme_src)
    bg_keep_alive_js = extract_bg_keep_alive_js(keeper_src)
    transition_js = transpile_display_transition(transition_src)
    health_js = extract_connection_health_js(ui_models_src)
    return_home_js = extract_should_return_home_js(ui_models_src)
    rtt_block_js = extract_index_rtt_mapping_js(index_src)

    bg_keep_alive_test_js = r"""
// 9. evaluateBackgroundKeepAlive() real ArkTS tests
{
  function sameModes(a, b) {
    if (a.length !== b.length) return false;
    for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false;
    return true;
  }

  // All 4 work modes stay alive with multiDeviceConnection even without audio
  const silentModes = [
    ['extend_display', 'display', 1],
    ['mirror_display', 'display', 3],
    ['keyboard_trackpad', 'keyboard', 2],
    ['drawing_tablet', 'drawing_tablet', 4],
    ['modes_extend', 'modes', 1],
    ['modes_mirror', 'modes', 3],
    ['modes_keyboard', 'modes', 2],
    ['modes_tablet', 'modes', 4],
  ];
  for (const [label, page, wm] of silentModes) {
    const p = evaluateBackgroundKeepAlive({
      linkConnected: true,
      sessionStage: 'streaming',
      page: page,
      workMode: wm,
      audioActive: false,
      audioPlaybackEnabled: true,
      suppressedByUserCancel: false,
    });
    check(p.active === true, 'bg_silent_' + label, 'expected active=true');
    check(sameModes(p.bgModes, ['multiDeviceConnection']), 'bg_silent_modes_' + label, 'got ' + JSON.stringify(p.bgModes));
    check(p.avSessionWanted === false, 'bg_silent_av_' + label, 'expected avSessionWanted=false');
  }

  // Active stages: reconfiguring & awaiting_first_idr also keep multiDeviceConnection alive
  for (const st of ['reconfiguring', 'awaiting_first_idr']) {
    const p = evaluateBackgroundKeepAlive({
      linkConnected: true,
      sessionStage: st,
      page: 'display',
      workMode: 1,
      audioActive: false,
      audioPlaybackEnabled: true,
      suppressedByUserCancel: false,
    });
    check(p.active === true && sameModes(p.bgModes, ['multiDeviceConnection']) && p.avSessionWanted === false,
      'bg_stage_' + st, 'unexpected plan: ' + JSON.stringify(p));
  }

  // Real audio + enabled -> adds audioPlayback + avSessionWanted=true
  const pAudioOn = evaluateBackgroundKeepAlive({
    linkConnected: true,
    sessionStage: 'streaming',
    page: 'display',
    workMode: 1,
    audioActive: true,
    audioPlaybackEnabled: true,
    suppressedByUserCancel: false,
  });
  check(pAudioOn.active === true, 'bg_audio_on', 'expected active=true');
  check(sameModes(pAudioOn.bgModes, ['multiDeviceConnection', 'audioPlayback']), 'bg_audio_on_modes', 'got ' + JSON.stringify(pAudioOn.bgModes));
  check(pAudioOn.avSessionWanted === true, 'bg_audio_on_av', 'expected avSessionWanted=true');

  // Audio playback disabled -> falls back to multiDeviceConnection only, avSessionWanted=false
  const pAudioDisabled = evaluateBackgroundKeepAlive({
    linkConnected: true,
    sessionStage: 'streaming',
    page: 'display',
    workMode: 1,
    audioActive: true,
    audioPlaybackEnabled: false,
    suppressedByUserCancel: false,
  });
  check(pAudioDisabled.active === true, 'bg_audio_disabled', 'expected active=true');
  check(sameModes(pAudioDisabled.bgModes, ['multiDeviceConnection']), 'bg_audio_disabled_modes', 'got ' + JSON.stringify(pAudioDisabled.bgModes));
  check(pAudioDisabled.avSessionWanted === false, 'bg_audio_disabled_av', 'expected avSessionWanted=false');

  // Audio stopped -> falls back to multiDeviceConnection only, avSessionWanted=false
  const pAudioStop = evaluateBackgroundKeepAlive({
    linkConnected: true,
    sessionStage: 'streaming',
    page: 'display',
    workMode: 1,
    audioActive: false,
    audioPlaybackEnabled: true,
    suppressedByUserCancel: false,
  });
  check(pAudioStop.active === true && sameModes(pAudioStop.bgModes, ['multiDeviceConnection']) && pAudioStop.avSessionWanted === false,
    'bg_audio_stop', 'unexpected plan: ' + JSON.stringify(pAudioStop));

  // Disconnected, home, terminal stages, suppressedByUserCancel -> inactive, [], false
  const inactiveCases = [
    ['disconnected_link', { linkConnected: false, sessionStage: 'streaming', page: 'display', workMode: 1, audioActive: true, audioPlaybackEnabled: true, suppressedByUserCancel: false }],
    ['home_page', { linkConnected: true, sessionStage: 'streaming', page: 'home', workMode: 1, audioActive: true, audioPlaybackEnabled: true, suppressedByUserCancel: false }],
    ['modes_invalid_wm', { linkConnected: true, sessionStage: 'streaming', page: 'modes', workMode: 0, audioActive: false, audioPlaybackEnabled: true, suppressedByUserCancel: false }],
    ['stage_disconnected', { linkConnected: true, sessionStage: 'disconnected', page: 'display', workMode: 1, audioActive: true, audioPlaybackEnabled: true, suppressedByUserCancel: false }],
    ['stage_stopped', { linkConnected: true, sessionStage: 'stopped', page: 'keyboard', workMode: 2, audioActive: false, audioPlaybackEnabled: true, suppressedByUserCancel: false }],
    ['stage_failed', { linkConnected: true, sessionStage: 'failed', page: 'drawing_tablet', workMode: 4, audioActive: false, audioPlaybackEnabled: true, suppressedByUserCancel: false }],
    ['user_cancelled', { linkConnected: true, sessionStage: 'streaming', page: 'display', workMode: 1, audioActive: true, audioPlaybackEnabled: true, suppressedByUserCancel: true }],
  ];
  for (const [name, inp] of inactiveCases) {
    const p = evaluateBackgroundKeepAlive(inp);
    check(p.active === false && p.bgModes.length === 0 && p.avSessionWanted === false,
      'bg_inactive_' + name, 'expected inactive empty plan, got ' + JSON.stringify(p));
  }
}
"""

    theme_hex_test_js = r"""
// 8. hexWithAlpha / hexToRgba real ArkTS helper tests
{
  check(hexWithAlpha('#F5B82E', 0x4A) === '#4AF5B82E', 'hex_alpha_amber', 'got ' + hexWithAlpha('#F5B82E', 0x4A));
  check(hexWithAlpha('#2e7bff', 0x00) === '#002E7BFF', 'hex_alpha_zero', 'got ' + hexWithAlpha('#2e7bff', 0x00));
  check(hexWithAlpha('#2e7bff', 0xFF) === '#FF2E7BFF', 'hex_alpha_ff', 'got ' + hexWithAlpha('#2e7bff', 0xFF));
  check(hexToRgba('#F5B82E', 0.28) === 'rgba(245, 184, 46, 0.28)', 'hex_rgba_amber', 'got ' + hexToRgba('#F5B82E', 0.28));
  check(hexToRgba('invalid', 2) === 'rgba(245, 184, 46, 1.00)', 'hex_rgba_clamp', 'got ' + hexToRgba('invalid', 2));
}
"""

    return_home_test_js = r"""
// 7. shouldReturnHomeOnDisconnect() real ArkTS tests
{
  const devicePages = ['modes', 'mode_grid', 'display', 'keyboard', 'keyboard_trackpad', 'drawing_tablet'];
  for (const p of devicePages) {
    // Active user disconnect -> return home
    check(shouldReturnHomeOnDisconnect(p, true, true, false, false) === true, "rh_active_usb_" + p, "active disconnect should return home");
    check(shouldReturnHomeOnDisconnect(p, false, true, true, false) === true, "rh_active_lan_" + p, "active LAN disconnect should return home");
    // Passive disconnect (both link and LAN dropped) -> return home
    check(shouldReturnHomeOnDisconnect(p, false, false, false, false) === true, "rh_passive_" + p, "passive disconnect should return home");
    // Grace period protects against jumping home
    check(shouldReturnHomeOnDisconnect(p, false, false, false, true) === false, "rh_grace_" + p, "grace period must hold page");
    check(shouldReturnHomeOnDisconnect(p, false, true, false, true) === false, "rh_grace_disc_" + p, "grace period must hold page");
    // Still connected over USB or LAN -> stay on page
    check(shouldReturnHomeOnDisconnect(p, true, false, false, false) === false, "rh_stay_usb_" + p, "connected USB must stay");
    check(shouldReturnHomeOnDisconnect(p, false, false, true, false) === false, "rh_stay_lan_" + p, "connected LAN must stay");
  }
  const nonDevicePages = ['home', 'settings', 'diagnostics', 'about'];
  for (const p of nonDevicePages) {
    check(shouldReturnHomeOnDisconnect(p, false, true, false, false) === false, "rh_non_device_" + p, "non-device page must not redirect");
    check(shouldReturnHomeOnDisconnect(p, false, false, false, false) === false, "rh_non_device_p_" + p, "non-device page must not redirect");
  }
}
"""

    rtt_test_js = f"""
function evalRttRow(ctx, parsed) {{
  return (function() {{
{rtt_block_js}
  }}).call(ctx);
}}

// Wireless LAN with lanRttMs available
{{
  const row = evalRttRow({{ lanSessionActive: true, activeTransport: 'lan_udp_fec', lanRttMs: 6.4, linkRttMs: 9.9, decodeAvgMs: 3.12 }}, {{ transport: 'lan_udp_fec' }});
  check(row.value.indexOf('LAN RTT 6.4 ms') === 0, "rtt_lan_primary", "unexpected value: " + row.value);
  check(row.value.indexOf('USB RTT') < 0, "rtt_lan_primary", "must not report USB RTT: " + row.value);
}}
// Wireless LAN falling back to linkRttMs when lanRttMs < 0
{{
  const row = evalRttRow({{ lanSessionActive: true, activeTransport: 'lan_tcp', lanRttMs: -1, linkRttMs: 8.2, decodeAvgMs: 2.5 }}, {{ transport: 'lan_tcp' }});
  check(row.value.indexOf('LAN RTT 8.2 ms') === 0, "rtt_lan_fallback", "unexpected value: " + row.value);
  check(row.value.indexOf('USB RTT') < 0, "rtt_lan_fallback", "must not report USB RTT: " + row.value);
}}
// USB channel keeps USB RTT
{{
  const row = evalRttRow({{ lanSessionActive: false, activeTransport: 'usb', lanRttMs: -1, linkRttMs: 1.5, decodeAvgMs: 1.8 }}, {{ transport: 'usb' }});
  check(row.value.indexOf('USB RTT 1.5 ms') === 0, "rtt_usb", "unexpected value: " + row.value);
}}
"""

    prelude = 'if (typeof print === "undefined") { var print = console.log; }\n'
    epilogue = r"""
if (failures > 0) {
  print("FAILED: " + failures + " DisplayTransitionState/Health/RTT assertion(s) failed");
  if (typeof quit === "function") quit(1);
  if (typeof process !== "undefined") process.exit(1);
}
print("PASS: all real ArkTS DisplayTransitionState, ConnectionHealth, and RTT label tests passed");
"""
    ime_helper_js = transpile_display_ime_helper(
        DISPLAY_IME_HELPER_ETS.read_text(encoding="utf-8")
    )
    ime_helper_test_js = r"""
// DisplayImeHelper unit tests
{
  const rComp = processDisplayImeChange(DISPLAY_IME_SENTINEL + 'nihao', true);
  check(rComp.kind === 'composing' && rComp.text === '' && rComp.resetValue === DISPLAY_IME_SENTINEL + 'nihao',
    'ime_composing', JSON.stringify(rComp));

  const rCommit = processDisplayImeChange(DISPLAY_IME_SENTINEL + '你好🚀', false);
  check(rCommit.kind === 'commit' && rCommit.text === '你好🚀' && rCommit.resetValue === DISPLAY_IME_SENTINEL,
    'ime_commit_zh_emoji', JSON.stringify(rCommit));

  const rBs = processDisplayImeChange('', false);
  check(rBs.kind === 'backspace' && rBs.text === '' && rBs.resetValue === DISPLAY_IME_SENTINEL,
    'ime_backspace', JSON.stringify(rBs));

  const rNoop = processDisplayImeChange(DISPLAY_IME_SENTINEL, false);
  check(rNoop.kind === 'noop' && rNoop.text === '' && rNoop.resetValue === DISPLAY_IME_SENTINEL,
    'ime_noop', JSON.stringify(rNoop));

  const fbAscii = mapTextToAsciiHidFallback('Ab1 !\n\t');
  check(!fbAscii.hasNonAscii && fbAscii.strokes.length === 7, 'ime_fb_ascii_len', JSON.stringify(fbAscii));
  check(fbAscii.strokes[0].usage === 0x04 && fbAscii.strokes[0].shift === true, 'ime_fb_A', JSON.stringify(fbAscii.strokes[0]));
  check(fbAscii.strokes[1].usage === 0x05 && fbAscii.strokes[1].shift === false, 'ime_fb_b', JSON.stringify(fbAscii.strokes[1]));
  check(fbAscii.strokes[2].usage === 0x1E && fbAscii.strokes[2].shift === false, 'ime_fb_1', JSON.stringify(fbAscii.strokes[2]));
  check(fbAscii.strokes[3].usage === 0x2C && fbAscii.strokes[3].shift === false, 'ime_fb_space', JSON.stringify(fbAscii.strokes[3]));
  check(fbAscii.strokes[4].usage === 0x1E && fbAscii.strokes[4].shift === true, 'ime_fb_bang', JSON.stringify(fbAscii.strokes[4]));
  check(fbAscii.strokes[5].usage === 0x28 && fbAscii.strokes[5].shift === false, 'ime_fb_enter', JSON.stringify(fbAscii.strokes[5]));
  check(fbAscii.strokes[6].usage === 0x2B && fbAscii.strokes[6].shift === false, 'ime_fb_tab', JSON.stringify(fbAscii.strokes[6]));

  const fbMixed = mapTextToAsciiHidFallback('Hi中文!');
  check(fbMixed.hasNonAscii === true && fbMixed.strokes.length === 3, 'ime_fb_mixed', JSON.stringify(fbMixed));

  // processDisplayImeSubmit: never send raw pinyin preview while composing.
  const subComp = processDisplayImeSubmit(DISPLAY_IME_SENTINEL + 'nihao', true);
  check(subComp.kind === 'ignore' && subComp.text === '', 'ime_submit_composing_ignored', JSON.stringify(subComp));

  const subEmpty = processDisplayImeSubmit(DISPLAY_IME_SENTINEL, false);
  check(subEmpty.kind === 'enter' && subEmpty.text === '', 'ime_submit_enter', JSON.stringify(subEmpty));

  const subResidual = processDisplayImeSubmit(DISPLAY_IME_SENTINEL + '你好', false);
  check(subResidual.kind === 'commit' && subResidual.text === '你好' && subResidual.resetValue === DISPLAY_IME_SENTINEL,
    'ime_submit_residual_commit', JSON.stringify(subResidual));

  // Two-way reset sequence: type 'a' -> reset to sentinel -> type 'b' emits only 'a' and 'b'.
  let draft = DISPLAY_IME_SENTINEL;
  const emitted = [];
  const step1 = processDisplayImeChange(draft + 'a', false);
  check(step1.kind === 'commit' && step1.text === 'a', 'ime_seq_a', JSON.stringify(step1));
  emitted.push(step1.text);
  draft = step1.resetValue;
  check(draft === DISPLAY_IME_SENTINEL, 'ime_seq_reset', JSON.stringify(draft));
  const echo = processDisplayImeChange(draft, false);
  check(echo.kind === 'noop', 'ime_seq_echo_noop', JSON.stringify(echo));
  const step2 = processDisplayImeChange(draft + 'b', false);
  check(step2.kind === 'commit' && step2.text === 'b', 'ime_seq_b', JSON.stringify(step2));
  emitted.push(step2.text);
  check(emitted.join(',') === 'a,b', 'ime_seq_no_dup_ab', JSON.stringify(emitted));

  // buildAsciiFallbackKeySequence("A!") must emit real Left Shift 0xE1 down/up around each shifted key.
  const seq = buildAsciiFallbackKeySequence('A!');
  check(!seq.hasNonAscii && seq.events.length === 8, 'ime_shift_seq_len', JSON.stringify(seq));
  const expected = [
    [0xE1, true], [0x04, true], [0x04, false], [0xE1, false],
    [0xE1, true], [0x1E, true], [0x1E, false], [0xE1, false]
  ];
  for (let i = 0; i < expected.length; i++) {
    check(seq.events[i].usage === expected[i][0] && seq.events[i].down === expected[i][1],
      'ime_shift_seq_' + i, JSON.stringify(seq.events[i]));
  }
}
"""
    full_js = (
        prelude
        + theme_hex_js
        + "\n"
        + bg_keep_alive_js
        + "\n"
        + transition_js
        + "\n"
        + health_js
        + "\n"
        + return_home_js
        + "\n"
        + ime_helper_js
        + "\n"
        + JS_TEST_BODY
        + "\n"
        + return_home_test_js
        + "\n"
        + theme_hex_test_js
        + "\n"
        + bg_keep_alive_test_js
        + "\n"
        + rtt_test_js
        + "\n"
        + ime_helper_test_js
        + "\n"
        + epilogue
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
