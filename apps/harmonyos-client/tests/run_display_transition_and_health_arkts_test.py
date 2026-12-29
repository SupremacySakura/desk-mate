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
DISPLAY_KEYBOARD_OVERLAY_ETS = ETS_ROOT / "components" / "DisplayKeyboardOverlay.ets"
DISPLAY_KEYBOARD_HELPER_ETS = ETS_ROOT / "deskmate" / "DisplayKeyboardHelper.ets"
LEGACY_DISPLAY_IME_BAR_ETS = ETS_ROOT / "components" / "DisplayImeBar.ets"
LEGACY_DISPLAY_IME_HELPER_ETS = ETS_ROOT / "deskmate" / "DisplayImeHelper.ets"
STUDIO_GLYPH_ETS = ETS_ROOT / "components" / "StudioGlyph.ets"
STUDIO_GLYPH_DATA_ETS = ETS_ROOT / "components" / "StudioGlyphData.ets"
STUDIO_GLYPH_LOCAL_DATA_ETS = ETS_ROOT / "components" / "StudioGlyphLocalData.ets"
RUNTIME_BRIDGE_RS = ROOT / "rust" / "crates" / "deskmate-ohos-ffi" / "src" / "runtime_bridge.rs"
RUNTIME_RS = ROOT / "rust" / "crates" / "deskmate-mobile-engine" / "src" / "runtime.rs"
RUNTIME_DIAG_RS = ROOT / "rust" / "crates" / "deskmate-mobile-engine" / "src" / "runtime_diag.rs"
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
        r"export\s+interface\s+(?:DisplayTransitionHealthSample|SurfaceGenerationResolution)\s*\{[^}]*\}",
        "",
        ets_source,
        flags=re.DOTALL,
    )
    js = re.sub(r"\bexport\s+", "", js)
    js = re.sub(r"\bpublic\s+", "", js)
    js = re.sub(r"\bprivate\s+", "", js)
    js = re.sub(r"\breadonly\s+", "", js)
    # Strip return type annotations on methods/functions: `): void {`
    js = re.sub(r"\)\s*:\s*[A-Za-z_][A-Za-z0-9_]*\s*\{", ") {", js)
    # Strip parameter/variable type annotations (`foo?: Type` or `foo: Type`)
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*\??\s*:\s*"
        r"(?:number\s*\|\s*undefined|number|boolean|string|DisplayTransitionHealthSample|SurfaceGenerationResolution)\b",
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


def load_valid_glyph_names() -> set[str]:
    shared_src = STUDIO_GLYPH_DATA_ETS.read_text(encoding="utf-8")
    local_src = STUDIO_GLYPH_LOCAL_DATA_ETS.read_text(encoding="utf-8")
    return set(re.findall(r"name:\s*'([^']+)'", shared_src)) | set(
        re.findall(r"name:\s*'([^']+)'", local_src)
    )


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
        "HudActionId.PERF_OVERLAY",
        "this.orderedPrimaryActions()",
        "this.mandatoryBadges()",
        "activeTransport",
        "lanRttMs",
        "lanLossPct",
        "this.theme().primary",
        "this.theme().onPrimary",
        "this.wakeFromIdle();",
        "this.onToggleShowFps();",
    ):
        if required not in hud_src:
            raise AssertionError(f"DisplayHudOverlay.ets missing required token: {required}")
    telemetry_fn = re.search(r"private telemetryCapsule\(\)\s*\{.*?\n  \}", hud_src, re.DOTALL)
    if not telemetry_fn or ".hitTestBehavior(HitTestMode.None)" not in telemetry_fn.group(0):
        raise AssertionError("DisplayHudOverlay.ets telemetryCapsule() missing HitTestMode.None")
    if hud_src.count("this.orderedPrimaryActions()") < 2:
        raise AssertionError("DisplayHudOverlay.ets orderedPrimaryActions() must appear on both left and right docks")
    if hud_src.count("this.mandatoryBadges()") < 2:
        raise AssertionError("DisplayHudOverlay.ets mandatoryBadges() must appear on both left and right docks")

    valid_glyphs = load_valid_glyph_names()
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
    valid_glyphs = load_valid_glyph_names()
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
        DISPLAY_KEYBOARD_OVERLAY_ETS,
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
    if "#B81B1A18" not in hud_src or ("#D91B1A18" not in hud_src and "#E01B1A18" not in hud_src and "#E61B1A18" not in hud_src):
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
        "ohos.permission.GET_NETWORK_INFO",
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

// 5A. B5-02: Cumulative OHOS counters vs resetting decoder counters on reopen
{
  // (a) Mode switch with cumulative OHOS counters: stays masked when decoderOpens increments
  // while keyframesRendered remains equal to baseline; clears once keyframesRendered advances.
  const dtCum = new DisplayTransitionState();
  dtCum.onSessionSample(true, true, 'streaming', 1, 5, 1, 2, 900, makeHealth({ workMode: 1, framesRendered: 20 }));
  dtCum.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 5, 1, 2, 1000);
  check(dtCum.isVisible(), "b5_02_cum_mode", "visible after beginModeSwitch");
  dtCum.onSessionSample(true, true, 'streaming', 3, 5, 2, 3, 1100, makeHealth({ workMode: 3, framesRendered: 20 }));
  check(dtCum.isVisible(), "b5_02_cum_mode", "must stay masked when reopened decoder has not rendered a new keyframe (5 == 5)");
  dtCum.onSessionSample(true, true, 'streaming', 3, 6, 2, 3, 1200, makeHealth({ workMode: 3, framesRendered: 21 }));
  check(!dtCum.isVisible(), "b5_02_cum_mode", "clears once cumulative keyframe counter advances (6 > 5)");

  // (b) Orientation switch with cumulative counters
  dtCum.beginOrientationSwitch(true, 6, 2, 2000);
  dtCum.onSessionSample(true, true, 'streaming', 3, 6, 3, 3, 2100, makeHealth({ workMode: 3, framesRendered: 21 }));
  check(dtCum.isVisible(), "b5_02_cum_orient", "must stay masked until new keyframe after reopen");
  dtCum.onSessionSample(true, true, 'streaming', 3, 7, 3, 3, 2200, makeHealth({ workMode: 3, framesRendered: 22 }));
  check(!dtCum.isVisible(), "b5_02_cum_orient", "clears once cumulative keyframe counter advances (7 > 6)");

  // (c) Reconfigure & stall recovery with cumulative counters
  const dtRec = new DisplayTransitionState();
  dtRec.onSessionSample(true, true, 'streaming', 1, 5, 1, 1, 1000, makeHealth({ framesRendered: 50 }));
  dtRec.onSessionSample(true, true, 'reconfiguring', 1, 5, 1, 1, 1050, makeHealth({ framesRendered: 50 }));
  check(dtRec.isVisible(), "b5_02_cum_reconf", "visible during reconfiguring");
  dtRec.onSessionSample(true, true, 'streaming', 1, 5, 2, 1, 1100, makeHealth({ framesRendered: 50 }));
  check(dtRec.isVisible(), "b5_02_cum_reconf", "must stay masked when decoder reopened but cumulative counters unchanged");
  dtRec.onSessionSample(true, true, 'streaming', 1, 6, 2, 1, 1200, makeHealth({ framesRendered: 51 }));
  check(!dtRec.isVisible(), "b5_02_cum_reconf", "clears once cumulative counters advance");

  const dtStall = new DisplayTransitionState();
  dtStall.onSessionSample(true, true, 'streaming', 1, 5, 1, 1, 1000, makeHealth({ framesReceived: 50, framesRendered: 50 }));
  dtStall.onSessionSample(true, true, 'streaming', 1, 5, 1, 1, 2500, makeHealth({
    framesReceived: 55, framesRendered: 50, waitingForKeyframe: true
  }));
  check(dtStall.isVisible() && dtStall.getReason() === 'stall_recovery', "b5_02_cum_stall", "stall overlay visible");
  dtStall.onSessionSample(true, true, 'streaming', 1, 5, 2, 1, 2600, makeHealth({
    framesReceived: 55, framesRendered: 50, waitingForKeyframe: false
  }));
  check(dtStall.isVisible(), "b5_02_cum_stall", "must stay masked when reopened decoder still reports cumulative framesRendered=50");
  dtStall.onSessionSample(true, true, 'streaming', 1, 6, 2, 1, 2700, makeHealth({
    framesReceived: 56, framesRendered: 51, waitingForKeyframe: false
  }));
  check(!dtStall.isVisible(), "b5_02_cum_stall", "clears once framesRendered advances past baseline");

  // (d) Surface generation change with cumulative counters (hidden & visible paths)
  const dtSurf = new DisplayTransitionState();
  dtSurf.onSurfaceGenerationChanged(1, 1000);
  dtSurf.onSessionSample(true, true, 'streaming', 1, 5, 1, 1, 1100, makeHealth({ framesRendered: 20 }), 1);
  check(!dtSurf.isVisible(), "b5_02_cum_surface", "hidden after gen 1 frame");
  dtSurf.onSurfaceGenerationChanged(2, 1200);
  dtSurf.onSessionSample(true, true, 'streaming', 1, 5, 2, 1, 1300, makeHealth({ framesRendered: 20 }), 2);
  check(dtSurf.isVisible(), "b5_02_cum_surface", "must stay masked after surface change when reopened decoder counters stay at baseline");
  dtSurf.onSessionSample(true, true, 'streaming', 1, 5, 2, 1, 1400, makeHealth({ framesRendered: 20 }), 2);
  check(dtSurf.isVisible(), "b5_02_cum_surface", "still masked while visible with unchanged cumulative counters");
  dtSurf.onSessionSample(true, true, 'streaming', 1, 6, 2, 1, 1500, makeHealth({ framesRendered: 21 }), 2);
  check(!dtSurf.isVisible(), "b5_02_cum_surface", "clears once counters advance after surface change");

  // (e) Resetting decoder counters: baseline=5 -> reopen -> 0 [masked] -> 1 [cleared]
  const dtReset = new DisplayTransitionState();
  dtReset.onSessionSample(true, true, 'streaming', 1, 5, 1, 2, 900, makeHealth({ workMode: 1, framesRendered: 20 }));
  dtReset.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 5, 1, 2, 1000);
  dtReset.onSessionSample(true, true, 'streaming', 3, 0, 2, 3, 1100, makeHealth({ workMode: 3, framesRendered: 0 }));
  check(dtReset.isVisible(), "b5_02_reset_mode", "stays masked when reset counter is 0");
  dtReset.onSessionSample(true, true, 'streaming', 3, 1, 2, 3, 1200, makeHealth({ workMode: 3, framesRendered: 1 }));
  check(!dtReset.isVisible(), "b5_02_reset_mode", "clears when reset counter advances from 0 to 1 (1 > 0 && 1 < 5)");

  // (f) Baseline == 0 edge case: 0 [masked] -> 1 [cleared]
  const dtZero = new DisplayTransitionState();
  dtZero.beginModeSwitch(DisplayTransitionState.WORK_MODE_MIRROR, 0, 1, 0, 1000);
  dtZero.onSessionSample(true, true, 'streaming', 3, 0, 2, 1, 1100, makeHealth({ workMode: 3, framesRendered: 0 }));
  check(dtZero.isVisible(), "b5_02_zero_baseline", "stays masked when baseline=0 and current=0");
  dtZero.onSessionSample(true, true, 'streaming', 3, 1, 2, 1, 1200, makeHealth({ workMode: 3, framesRendered: 1 }));
  check(!dtZero.isVisible(), "b5_02_zero_baseline", "clears when baseline=0 and current=1");
}

// 5A2. P1-08: Fast Surface A (attached, gen 1) -> detached -> Surface B (attached, gen 2) between polls
{
  const dt = new DisplayTransitionState();
  let lastNativeGen = -1;
  let lastAttached = false;
  let localGen = 0;

  // Poll 0: initial detached (native gen 0)
  const r0 = resolveSurfaceGeneration(0, false, lastNativeGen, lastAttached, localGen);
  lastNativeGen = r0.nextNativeSurfaceGen;
  lastAttached = r0.nextSurfaceAttached;
  localGen = r0.generation;
  check(r0.generation === 0 && r0.changed === true, "p1_08_init_native_zero", JSON.stringify(r0));
  dt.onSurfaceGenerationChanged(localGen, 1000);
  check(dt.getSurfaceGeneration() === 0, "p1_08_init_dt_gen", "expected 0");

  // Poll 1: Surface A attached (native gen 1), renders first frame -> clears overlay
  const r1 = resolveSurfaceGeneration(1, true, lastNativeGen, lastAttached, localGen);
  lastNativeGen = r1.nextNativeSurfaceGen;
  lastAttached = r1.nextSurfaceAttached;
  localGen = r1.generation;
  check(r1.generation === 1 && r1.changed === true, "p1_08_attach_a", JSON.stringify(r1));
  dt.onSurfaceGenerationChanged(localGen, 1250);
  dt.onSessionSample(true, true, 'streaming', 1, 1, 1, 1, 1300, makeHealth({ framesReceived: 10, framesRendered: 10 }), localGen);
  check(!dt.isVisible(), "p1_08_attach_a_cleared", "overlay clears after Surface A renders");
  check(dt.getReadinessStage() === DisplayTransitionState.READINESS_RENDER_COMMITTED, "p1_08_attach_a_ready", "committed after Surface A frame");

  // Poll 2: consecutive surface === 'attached', native surface_generation jumped 1 -> 2
  // (Surface A destroyed & Surface B created between two 250ms polls), stale framesRendered=10
  const r2 = resolveSurfaceGeneration(2, true, lastNativeGen, lastAttached, localGen);
  lastNativeGen = r2.nextNativeSurfaceGen;
  lastAttached = r2.nextSurfaceAttached;
  localGen = r2.generation;
  check(r2.generation === 2 && r2.changed === true, "p1_08_fast_rebuild", JSON.stringify(r2));
  dt.onSurfaceGenerationChanged(localGen, 1550);
  check(dt.getSurfaceGeneration() === 2, "p1_08_dt_gen_2", "expected gen 2");
  check(dt.getReadinessStage() === DisplayTransitionState.READINESS_WAITING, "p1_08_reset_waiting", "readiness reset on gen 2");
  dt.onSessionSample(true, true, 'streaming', 1, 1, 1, 1, 1550, makeHealth({ framesReceived: 10, framesRendered: 10 }), localGen);
  check(dt.isVisible(), "p1_08_mask_shown_stale", "overlay must show on stale pre-destroy frame count");
  check(dt.getReason() === 'first_frame', "p1_08_mask_reason", "expected first_frame, got " + dt.getReason());

  // Poll 3: still stale framesRendered=10 on gen 2 -> overlay MUST stay visible
  const r3 = resolveSurfaceGeneration(2, true, lastNativeGen, lastAttached, localGen);
  check(r3.generation === 2 && r3.changed === false, "p1_08_same_gen_2", JSON.stringify(r3));
  dt.onSessionSample(true, true, 'streaming', 1, 1, 1, 1, 1800, makeHealth({ framesReceived: 12, framesRendered: 10 }), r3.generation);
  check(dt.isVisible(), "p1_08_mask_stays_visible", "overlay must remain visible until new post-rebuild frames render");

  // Poll 4: post-rebuild frame renders (framesRendered: 11 > baseline 10) -> clears overlay & commits
  dt.onSessionSample(true, true, 'streaming', 1, 2, 1, 1, 2050, makeHealth({ framesReceived: 13, framesRendered: 11 }), r3.generation);
  check(!dt.isVisible(), "p1_08_clears_after_new_frame", "overlay clears once new Surface B frame renders");
  check(dt.getReadinessStage() === DisplayTransitionState.READINESS_RENDER_COMMITTED, "p1_08_committed_gen_2", "readiness advances to RENDER_COMMITTED on gen 2");

  // Poll 5: detach-only snapshot with unchanged native surface_generation=2 -> does NOT bump generation
  const rDet = resolveSurfaceGeneration(2, false, lastNativeGen, lastAttached, localGen);
  check(rDet.generation === 2 && rDet.changed === false && rDet.nextSurfaceAttached === false, "p1_08_detach_same_gen", JSON.stringify(rDet));

  // Fallback path: legacy/synthetic snapshots omitting surface_generation (undefined)
  const f1 = resolveSurfaceGeneration(undefined, true, -1, false, 0);
  check(f1.generation === 1 && f1.changed === true && f1.nextNativeSurfaceGen === -1 && f1.nextSurfaceAttached === true, "p1_08_fallback_attach", JSON.stringify(f1));
  const f2 = resolveSurfaceGeneration(undefined, true, f1.nextNativeSurfaceGen, f1.nextSurfaceAttached, f1.generation);
  check(f2.generation === 1 && f2.changed === false, "p1_08_fallback_steady", JSON.stringify(f2));
  const f3 = resolveSurfaceGeneration(undefined, false, f2.nextNativeSurfaceGen, f2.nextSurfaceAttached, f2.generation);
  check(f3.generation === 2 && f3.changed === true && f3.nextSurfaceAttached === false, "p1_08_fallback_detach", JSON.stringify(f3));

  // Invalid native values (NaN / -1 / Infinity) fall back safely
  const fNan = resolveSurfaceGeneration(NaN, true, -1, false, 4);
  check(fNan.generation === 5 && fNan.changed === true, "p1_08_nan_fallback", JSON.stringify(fNan));
  const fNeg = resolveSurfaceGeneration(-1, true, -1, false, 4);
  check(fNeg.generation === 5 && fNeg.changed === true, "p1_08_neg_fallback", JSON.stringify(fNeg));
}

// 5B. Surface generation invalidation (4 -> 5), readiness labels, non-video modes (2, 4, 5), and static black screen
{
  const dt = new DisplayTransitionState();
  dt.onSurfaceGenerationChanged(4, 1000);
  check(dt.getSurfaceGeneration() === 4, "surface_gen", "surface gen should be 4");
  check(dt.getReadinessStage() === DisplayTransitionState.READINESS_WAITING, "surface_gen", "gen 4 starts waiting");
  dt.onFrameRenderCommitted(4);
  check(dt.getReadinessStage() === DisplayTransitionState.READINESS_RENDER_COMMITTED, "surface_gen", "gen 4 committed");
  check(dt.getReadinessLabel() === '画面已提交，等待显示确认', "surface_gen", "must not claim system presented: " + dt.getReadinessLabel());

  dt.onSurfaceGenerationChanged(5, 2000);
  check(dt.getSurfaceGeneration() === 5, "surface_gen", "surface gen should be 5");
  check(dt.getReadinessStage() === DisplayTransitionState.READINESS_WAITING, "surface_gen", "gen 5 resets readiness");

  // Stale gen 4 evidence MUST be rejected
  dt.onPacketsReceived(4);
  dt.onDecodedOutput(4);
  dt.onFrameRenderCommitted(4);
  dt.onSystemPresented(4);
  dt.onSessionSample(true, true, 'streaming', 1, 10, 1, 1, 2100, makeHealth({ framesReceived: 100, framesRendered: 100 }), 4);
  check(dt.getReadinessStage() === DisplayTransitionState.READINESS_WAITING, "surface_gen", "stale gen 4 rejected");

  // New gen 5 commit advances to RENDER_COMMITTED only
  dt.onFrameRenderCommitted(5);
  check(dt.getReadinessStage() === DisplayTransitionState.READINESS_RENDER_COMMITTED, "surface_gen", "gen 5 commit accepted");
  check(dt.getReadinessLabel() === '画面已提交，等待显示确认', "surface_gen", "gen 5 commit label mismatch");
  dt.onSystemPresented(4);
  check(dt.getReadinessStage() === DisplayTransitionState.READINESS_RENDER_COMMITTED, "surface_gen", "stale gen 4 presented rejected");
  dt.onSystemPresented(5);
  check(dt.getReadinessStage() === DisplayTransitionState.READINESS_SYSTEM_PRESENTED, "surface_gen", "gen 5 explicit system presentation");

  // Non-video modes (2, 4, 5) never wait for video frame
  for (const mode of [
    DisplayTransitionState.WORK_MODE_KEYBOARD,
    DisplayTransitionState.WORK_MODE_DRAWING,
    DisplayTransitionState.WORK_MODE_INPUT_SHARE,
  ]) {
    const dtn = new DisplayTransitionState();
    dtn.beginModeSwitch(mode, 0, 0, 0, 1000);
    check(!dtn.isVisible(), "non_video_" + mode, "never visible on switch");
    dtn.onSessionSample(true, true, 'awaiting_first_idr', mode, 0, 0, 0, 1500, makeHealth({ workMode: mode, framesReceived: 0, framesRendered: 0 }));
    check(!dtn.isVisible(), "non_video_" + mode, "never shows waiting overlay");
    check(dtn.getReadinessStage() === DisplayTransitionState.READINESS_INPUT_CHANNEL_READY, "non_video_" + mode, "directly INPUT_CHANNEL_READY");
  }

  // Static black screen (constant rendered count, zero diff, no abnormal counters) must not trigger stall or regress readiness
  const dtb = new DisplayTransitionState();
  dtb.onSurfaceGenerationChanged(1, 1000);
  dtb.onSessionSample(true, true, 'streaming', 1, 1, 1, 1, 1500, makeHealth({ framesReceived: 1, framesRendered: 1 }), 1);
  check(!dtb.isVisible(), "static_black", "hidden after first frame");
  check(dtb.getReadinessStage() === DisplayTransitionState.READINESS_RENDER_COMMITTED, "static_black", "committed after first frame");
  for (let t = 2000; t <= 32000; t += 2000) {
    dtb.onSessionSample(true, true, 'streaming', 1, 1, 1, 1, t, makeHealth({ framesReceived: 1, framesRendered: 1 }), 1);
    check(!dtb.isVisible(), "static_black", "no stall overlay at t=" + t);
    check(dtb.getReadinessStage() === DisplayTransitionState.READINESS_RENDER_COMMITTED, "static_black", "readiness stays RENDER_COMMITTED at t=" + t);
  }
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


def transpile_display_keyboard_helper(ets_source: str) -> str:
    js = re.sub(r"^\s*import\s+.*?;\s*$", "", ets_source, flags=re.MULTILINE | re.DOTALL)
    js = re.sub(r"\bexport\s+", "", js)
    js = re.sub(r"\)\s*:\s*(?:KeyboardOsLayout|HostOsType|number|boolean|string)\s*\{", ") {", js)
    js = re.sub(
        r"([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(?:KeyboardOsLayout|HostOsType|number|boolean|string)\b",
        r"\1",
        js,
    )
    return js


def verify_display_keyboard_static_wiring() -> None:
    # 1. Legacy DisplayImeBar UI & helper must be removed
    assert not LEGACY_DISPLAY_IME_BAR_ETS.exists(), "DisplayImeBar.ets must be removed"
    assert not LEGACY_DISPLAY_IME_HELPER_ETS.exists(), "DisplayImeHelper.ets must be removed"

    # 2. Strict ArkTS check on DisplayKeyboardHelper.ets
    helper_src = DISPLAY_KEYBOARD_HELPER_ETS.read_text(encoding="utf-8")
    assert not re.search(r":\s*any\b", helper_src), "DisplayKeyboardHelper.ets must not use 'any'"
    for token in (
        "export function resolveDefaultDisplayKeyboardOsLayout(",
        "export function computeDisplayKeyboardHeightVp(",
    ):
        assert token in helper_src, f"DisplayKeyboardHelper.ets missing '{token}'"

    # 3. StudioGlyphData.ets has generated 'keyboard'; StudioGlyphLocalData.ets preserves 15 local glyphs
    glyph_src = STUDIO_GLYPH_DATA_ETS.read_text(encoding="utf-8")
    shared_glyphs = set(re.findall(r"name:\s*'([^']+)'", glyph_src))
    assert "keyboard" in shared_glyphs, "StudioGlyphData.ets missing 'keyboard' glyph"
    local_glyph_src = STUDIO_GLYPH_LOCAL_DATA_ETS.read_text(encoding="utf-8")
    local_glyphs = set(re.findall(r"name:\s*'([^']+)'", local_glyph_src))
    expected_local = {
        "wifi",
        "pen",
        "clipboard",
        "palette",
        "scan",
        "plus",
        "grid",
        "list",
        "windows",
        "macos",
        "logo",
        "extend-mode",
        "mirror-mode",
        "trackpad-mode",
        "play-solid",
    }
    missing_local = sorted(expected_local - local_glyphs)
    assert not missing_local, f"StudioGlyphLocalData.ets missing local glyphs: {missing_local}"
    studio_glyph_src = STUDIO_GLYPH_ETS.read_text(encoding="utf-8")
    assert "STUDIO_LOCAL_GLYPHS" in studio_glyph_src, (
        "StudioGlyph.ets must search STUDIO_LOCAL_GLYPHS after STUDIO_GLYPHS"
    )
    assert studio_glyph_src.index("STUDIO_GLYPHS.find(") < studio_glyph_src.index("STUDIO_LOCAL_GLYPHS.find("), (
        "StudioGlyph.ets must search STUDIO_GLYPHS before STUDIO_LOCAL_GLYPHS"
    )
    valid_glyphs = shared_glyphs | local_glyphs

    # 4. DisplayHudOverlay.ets uses HudActionId.FLOATING_KEYBOARD ('悬浮键盘') & '键盘与触控板（无视频）'
    hud_src = DISPLAY_HUD_ETS.read_text(encoding="utf-8")
    for forbidden in ("imeActive", "onToggleIme", "imePillButton", "Text('输入法')"):
        assert forbidden not in hud_src, f"DisplayHudOverlay.ets still contains legacy '{forbidden}'"
    for required in (
        "displayKeyboardActive",
        "onToggleDisplayKeyboard",
        "HudActionId.FLOATING_KEYBOARD",
        "return '悬浮键盘';",
        "return 'keyboard';",
        "打开悬浮键盘",
        "键盘与触控板（无视频）",
        "this.orderedPrimaryActions()",
    ):
        assert required in hud_src, f"DisplayHudOverlay.ets missing '{required}'"
    assert hud_src.count("this.orderedPrimaryActions()") == 2, (
        "DisplayHudOverlay.ets must dock orderedPrimaryActions() on both left and right sides"
    )
    assert hud_src.count("this.mandatoryBadges()") == 2, (
        "DisplayHudOverlay.ets must dock mandatoryBadges() on both left and right sides"
    )
    for gname in re.findall(r"name:\s*'([^']+)'", hud_src):
        assert gname in valid_glyphs, f"DisplayHudOverlay.ets uses unknown glyph '{gname}'"

    # 5. KeyboardPanel.ets supports translucentSurface and reactive resetToken
    kp_src = KEYBOARD_PANEL_ETS.read_text(encoding="utf-8")
    for required in (
        "@Prop translucentSurface: boolean = false;",
        "@Prop @Watch('onResetTokenChanged') resetToken: number = 0;",
        "onResetTokenChanged(): void",
        "this.translucentSurface ? 't' : 's'",
        "hexWithAlpha(this.theme().bg, 0xB8)",
        "hexWithAlpha(this.theme().card, 0xCC)",
        "hexWithAlpha(this.theme().well, 0xB8)",
        "BlurStyle.BACKGROUND_THIN",
        "BlurStyle.NONE",
        "translucentSurface: this.translucentSurface",
    ):
        assert required in kp_src, f"KeyboardPanel.ets missing '{required}'"
    assert kp_src.count("this.translucentSurface ? 't' : 's'") >= 2, (
        "KeyboardPanel.ets must include translucentSurface marker in both row and key ForEach keys"
    )
    reset_fn = re.search(r"onResetTokenChanged\s*\(\s*\)\s*:\s*void\s*\{[^}]*\}", kp_src)
    assert reset_fn and "this.clearAllState();" in reset_fn.group(0), (
        "KeyboardPanel.ets onResetTokenChanged() must call this.clearAllState()"
    )

    # 6. DisplayKeyboardOverlay.ets structure, controls, hitTest isolation, and theme adherence
    ov_src = DISPLAY_KEYBOARD_OVERLAY_ETS.read_text(encoding="utf-8")
    for required in (
        "computeDisplayKeyboardHeightVp(",
        "resolveDefaultDisplayKeyboardOsLayout(",
        "KeyboardPanel({",
        "translucentSurface: this.translucent",
        "resetToken: this.resetToken + this.localResetToken",
        "osLayoutPinnedByUser",
        "includeFunctionRow: boolean = false",
        "translucent: boolean = true",
        "HID_USAGE_ESC",
        "0x29",
        "triggerSoftKeyHaptic(this.keyboardHaptics)",
        "TouchType.Down",
        "TouchType.Up",
        "TouchType.Cancel",
        "HID_FLAG_RELEASE_ALL",
        "'F 键行'",
        "'Win'",
        "'Mac'",
        "'半透明'",
        "'实色'",
        "'收起'",
        ".hitTestBehavior(HitTestMode.Default)",
        ".onTouch(() => {",
        ".onClick(() => {",
        ".hitTestBehavior(HitTestMode.None)",
        ".zIndex(25)",
        "onAreaChange(",
    ):
        assert required in ov_src, f"DisplayKeyboardOverlay.ets missing '{required}'"
    assert "HitTestMode.Block" not in ov_src, (
        "DisplayKeyboardOverlay.ets must not use HitTestMode.Block on containers with child controls"
    )
    assert not re.search(r":\s*any\b", ov_src), "DisplayKeyboardOverlay.ets must not use 'any'"

    # 7. Index.ets wiring, zero outer modifier on DisplayKeyboardOverlay, and all closeDisplayKeyboard(true) paths
    index_src = INDEX_ETS.read_text(encoding="utf-8")
    for forbidden in (
        "DisplayImeBar",
        "DisplayImeHelper",
        "handleDisplayImeSpecialKey",
        "handleDisplayImeCommitText",
        "imeLegacyHintShownThisSession",
        "displayImeOpen",
        "imeActive:",
        "onToggleIme:",
    ):
        assert forbidden not in index_src, f"Index.ets still references legacy '{forbidden}'"

    for required in (
        "displayKeyboardOpen",
        "hostSupportsTextInput",
        "private closeDisplayKeyboard(releaseKeys: boolean = true): void",
        "this.displayKeyboardOpen = false;",
        "this.keyboardReleaseModifiersToken += 1;",
        "native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);",
        "displayKeyboardActive: this.displayKeyboardOpen",
        "onToggleDisplayKeyboard:",
        "DisplayKeyboardOverlay({",
        "resetToken: this.keyboardReleaseModifiersToken",
        "hostOs: this.activeHostIdentity().os",
        "handshakeHostOs: this.handshakeHostOs",
    ):
        assert required in index_src, f"Index.ets missing '{required}'"

    # Verify closeDisplayKeyboard(true) is called across all exit/disconnect/lifecycle/mode-switch paths
    close_calls = index_src.count("this.closeDisplayKeyboard(true)")
    assert close_calls >= 10, (
        f"Index.ets must call closeDisplayKeyboard(true) on all exit/disconnect/hide/background/toggle/mirror-switch paths (found {close_calls})"
    )
    close_fn = re.search(
        r"private closeDisplayKeyboard\s*\(\s*releaseKeys:\s*boolean\s*=\s*true\s*\)\s*:\s*void\s*\{.*?\n  \}",
        index_src,
        re.DOTALL,
    )
    assert close_fn is not None, "Index.ets closeDisplayKeyboard() body not found"
    close_body = close_fn.group(0)
    for token in (
        "if (!this.displayKeyboardOpen)",
        "this.displayKeyboardOpen = false;",
        "this.keyboardReleaseModifiersToken += 1;",
        "if (releaseKeys)",
        "native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);",
    ):
        assert token in close_body, f"Index.ets closeDisplayKeyboard() missing '{token}'"
    assert (
        close_body.index("if (!this.displayKeyboardOpen)")
        < close_body.index("this.displayKeyboardOpen = false;")
        < close_body.index("this.keyboardReleaseModifiersToken += 1;")
        < close_body.index("if (releaseKeys)")
        < close_body.index("native.sendInput(KEY_KIND, 0, HID_FLAG_RELEASE_ALL, 0, 0, 0, 0, 0);")
    ), "Index.ets closeDisplayKeyboard() statement order must guard -> close -> bump token -> release-all"

    mirror_fn = re.search(
        r"private toggleMirrorModeInSession\s*\(\s*\)\s*:\s*void\s*\{.*?\n  \}",
        index_src,
        re.DOTALL,
    )
    assert mirror_fn is not None, "Index.ets toggleMirrorModeInSession() body not found"
    mirror_body = mirror_fn.group(0)
    assert "this.currentWorkMode === 3 ? 1 : 3" in mirror_body, (
        "Index.ets toggleMirrorModeInSession() must toggle bidirectionally between extend(1) and mirror(3)"
    )
    assert "this.closeDisplayKeyboard(true);" in mirror_body, (
        "Index.ets toggleMirrorModeInSession() must call this.closeDisplayKeyboard(true)"
    )
    assert "native.setWorkMode(nextMode);" in mirror_body, (
        "Index.ets toggleMirrorModeInSession() must call native.setWorkMode(nextMode)"
    )
    assert (
        mirror_body.index("this.closeDisplayKeyboard(true);")
        < mirror_body.index("native.setWorkMode(nextMode);")
    ), "Index.ets toggleMirrorModeInSession() must call closeDisplayKeyboard(true) before native.setWorkMode(nextMode)"
    on_back = re.search(r"onBackPress\s*\(\s*\)\s*:\s*boolean\s*\{.*?\n  \}", index_src, re.DOTALL)
    assert on_back and "this.page === 'display' && this.displayKeyboardOpen" in on_back.group(0) and "this.closeDisplayKeyboard(true);" in on_back.group(0), (
        "Index.ets onBackPress() must closeDisplayKeyboard(true) on display page"
    )
    on_hide = re.search(r"onPageHide\s*\(\s*\)\s*:\s*void\s*\{.*?\n  \}", index_src, re.DOTALL)
    assert on_hide and "this.closeDisplayKeyboard(true);" in on_hide.group(0) and "if (this.page === 'keyboard' || this.page === 'drawing_tablet')" in on_hide.group(0), (
        "Index.ets onPageHide() must closeDisplayKeyboard(true) and preserve keyboard/drawing_tablet release"
    )
    on_fg = re.search(r"private onAppForegroundChanged\s*\(\s*\)\s*:\s*void\s*\{.*?\n  \}", index_src, re.DOTALL)
    assert on_fg and "this.closeDisplayKeyboard(true);" in on_fg.group(0) and "if (this.page === 'keyboard')" in on_fg.group(0), (
        "Index.ets onAppForegroundChanged() must closeDisplayKeyboard(true) and preserve keyboard release"
    )
    on_nav = re.search(r"private navigate\s*\(page: Page\)\s*:\s*void\s*\{.*?\n  \}", index_src, re.DOTALL)
    assert on_nav and re.search(r"if\s*\(page !== 'display'\)\s*\{\s*this\.closeDisplayKeyboard\(true\);", on_nav.group(0)), (
        "Index.ets navigate() must closeDisplayKeyboard(true) when leaving display"
    )
    toggle_block = re.search(r"onToggleDisplayKeyboard:\s*\(\)\s*=>\s*\{.*?\n          \},", index_src, re.DOTALL)
    assert toggle_block and "this.controlsExpanded = false;" in toggle_block.group(0) and "this.closeDisplayKeyboard(true);" in toggle_block.group(0), (
        "Index.ets onToggleDisplayKeyboard must collapse HUD when opening and call closeDisplayKeyboard(true) when closing"
    )
    # Verify DisplayKeyboardOverlay call site has NO outer chained modifiers (e.g. .zIndex())
    ov_call = re.search(
        r"if \(this\.displayKeyboardOpen\) \{\s*DisplayKeyboardOverlay\(\{.*?\}\)\s*\}",
        index_src,
        re.DOTALL,
    )
    assert ov_call is not None, "Index.ets DisplayKeyboardOverlay call must have no outer chained modifiers"

    # 8. Underlying 0x1D TextInput protocol/NAPI channel must remain completely intact
    ui_models_src = UI_MODELS_ETS.read_text(encoding="utf-8")
    assert "hostSupportsTextInput?: boolean;" in ui_models_src

    bridge_rs = RUNTIME_BRIDGE_RS.read_text(encoding="utf-8")
    for token in ("dm_ohos_rt_send_text_input", "K_MAX_TEXT_INPUT_BYTES", "rt.send_text_input(text)"):
        assert token in bridge_rs, f"ohos-ffi runtime_bridge.rs missing '{token}'"

    runtime_rs = RUNTIME_RS.read_text(encoding="utf-8")
    for token in ("RuntimeCommand::SendTextInput", "engine.send_text_input(&text)"):
        assert token in runtime_rs, f"mobile-engine runtime.rs missing '{token}'"

    runtime_diag_rs = RUNTIME_DIAG_RS.read_text(encoding="utf-8")
    assert '"hostSupportsTextInput"' in runtime_diag_rs, (
        "Unified Rust snapshot must expose hostSupportsTextInput for text input capability negotiation"
    )
    assert "host_supports_text_input: (input_caps & K_INPUT_CAP_TEXT_INPUT)" in (
        ROOT / "rust/crates/deskmate-mobile-engine/src/engine.rs"
    ).read_text(encoding="utf-8"), (
        "Rust MobileEngine must negotiate text input capability from K_INPUT_CAP_TEXT_INPUT"
    )

    napi_src = NAPI_INIT_CPP.read_text(encoding="utf-8")
    assert '"sendTextInput"' in napi_src and "dm_ohos_rt_send_text_input" in napi_src and "kMaxTextInputBytes" in napi_src
    assert "device_engine.hpp" not in napi_src

    dts_src = DEVICE_INDEX_DTS.read_text(encoding="utf-8")
    assert "export const sendTextInput: (text: string) => number;" in dts_src
    print("PASS: static wiring for DisplayKeyboardOverlay + KeyboardPanel + DisplayHudOverlay + intact 0x1D NAPI verified")


def extract_index_display_keyboard_methods_js(index_source: str) -> str:
    close_match = re.search(
        r"private\s+(closeDisplayKeyboard\s*\(.*?\n  \})",
        index_source,
        re.DOTALL,
    )
    mirror_match = re.search(
        r"private\s+(toggleMirrorModeInSession\s*\(.*?\n  \})",
        index_source,
        re.DOTALL,
    )
    if not close_match or not mirror_match:
        raise AssertionError("closeDisplayKeyboard / toggleMirrorModeInSession not found in Index.ets")
    out = []
    for raw in (close_match.group(1), mirror_match.group(1)):
        js = "function " + raw
        js = re.sub(r"\)\s*:\s*void\s*\{", ") {", js)
        js = re.sub(r"releaseKeys\s*:\s*boolean\s*=\s*true", "releaseKeys = true", js)
        js = re.sub(
            r"\b(const|let|var)\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*(?:EngineSnapshot\s*\|\s*undefined|number|boolean|string)\s*=",
            r"\1 \2 =",
            js,
        )
        out.append(js)
    return "\n".join(out)


def main() -> int:
    verify_display_keyboard_static_wiring()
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
    display_keyboard_methods_js = extract_index_display_keyboard_methods_js(index_src)
    display_keyboard_helper_js = transpile_display_keyboard_helper(
        DISPLAY_KEYBOARD_HELPER_ETS.read_text(encoding="utf-8")
    )
    display_keyboard_methods_prelude_js = r"""
  const KEY_KIND = 6;
  const HID_FLAG_RELEASE_ALL = 0x0008;
  const events = [];
  const native = {
    sendInput: function(kind, a, flags, b, c, d, e, usage) {
      events.push({ op: 'sendInput', kind: kind, flags: flags, usage: usage });
    },
    setWorkMode: function(mode) {
      events.push({ op: 'setWorkMode', mode: mode });
    },
  };
"""
    display_keyboard_methods_test_js = r"""
// Real Index.ets closeDisplayKeyboard() & toggleMirrorModeInSession() execution tests
{
  function makeCtx(workMode, open) {
    return {
      hostSupportsMirrorDisplay: true,
      currentWorkMode: workMode,
      displayKeyboardOpen: open,
      keyboardReleaseModifiersToken: 0,
      controlsExpanded: true,
      bgKeepAliveSuppressedByCancel: true,
      lastDisplayWorkMode: workMode,
      activeWorkModeId: workMode === 3 ? 'mirror_display' : 'extend_display',
      displayTransition: { beginModeSwitch: function() {} },
      parseEngine: function() { return undefined; },
      recordLastWorkMode: function() {},
      syncDisplayTransitionUi: function() {},
      showToast: function() {},
      closeDisplayKeyboard: closeDisplayKeyboard,
      toggleMirrorModeInSession: toggleMirrorModeInSession,
    };
  }

  // Extend (1) -> Mirror (3) with keyboard open: closes, bumps token, sends HID_FLAG_RELEASE_ALL before setWorkMode(3)
  events.length = 0;
  const ctx1 = makeCtx(1, true);
  ctx1.toggleMirrorModeInSession();
  check(ctx1.currentWorkMode === 3, 'mirror_1_to_3_mode', 'expected mode 3');
  check(ctx1.displayKeyboardOpen === false, 'mirror_1_to_3_closed', 'expected keyboard closed');
  check(ctx1.controlsExpanded === false, 'mirror_1_to_3_hud', 'expected HUD collapsed');
  check(ctx1.keyboardReleaseModifiersToken === 1, 'mirror_1_to_3_token', 'expected token 1');
  check(events.length === 2 &&
        events[0].op === 'sendInput' && events[0].kind === KEY_KIND && events[0].flags === HID_FLAG_RELEASE_ALL &&
        events[1].op === 'setWorkMode' && events[1].mode === 3,
        'mirror_1_to_3_order', 'unexpected events: ' + JSON.stringify(events));

  // Mirror (3) -> Extend (1) with keyboard open: closes, bumps token, sends HID_FLAG_RELEASE_ALL before setWorkMode(1)
  events.length = 0;
  ctx1.displayKeyboardOpen = true;
  ctx1.toggleMirrorModeInSession();
  check(ctx1.currentWorkMode === 1, 'mirror_3_to_1_mode', 'expected mode 1');
  check(ctx1.displayKeyboardOpen === false, 'mirror_3_to_1_closed', 'expected keyboard closed');
  check(ctx1.keyboardReleaseModifiersToken === 2, 'mirror_3_to_1_token', 'expected token 2');
  check(events.length === 2 &&
        events[0].op === 'sendInput' && events[0].kind === KEY_KIND && events[0].flags === HID_FLAG_RELEASE_ALL &&
        events[1].op === 'setWorkMode' && events[1].mode === 1,
        'mirror_3_to_1_order', 'unexpected events: ' + JSON.stringify(events));

  // Extend (1) -> Mirror (3) with keyboard already closed: no spurious release or token bump
  events.length = 0;
  const ctx2 = makeCtx(1, false);
  ctx2.toggleMirrorModeInSession();
  check(ctx2.currentWorkMode === 3, 'mirror_closed_mode', 'expected mode 3');
  check(ctx2.keyboardReleaseModifiersToken === 0, 'mirror_closed_token', 'expected token unchanged at 0');
  check(events.length === 1 && events[0].op === 'setWorkMode' && events[0].mode === 3,
        'mirror_closed_events', 'unexpected events: ' + JSON.stringify(events));

  // closeDisplayKeyboard(false): closes and bumps token without sending HID_FLAG_RELEASE_ALL
  events.length = 0;
  const ctx3 = makeCtx(1, true);
  ctx3.closeDisplayKeyboard(false);
  check(ctx3.displayKeyboardOpen === false && ctx3.keyboardReleaseModifiersToken === 1 && events.length === 0,
        'close_no_release', 'expected close+token without sendInput, got ' + JSON.stringify(events));
}
"""
    display_keyboard_methods_wrapped_js = (
        "(function() {\n"
        + display_keyboard_methods_prelude_js
        + "\n"
        + display_keyboard_methods_js
        + "\n"
        + display_keyboard_methods_test_js
        + "\n})();\n"
    )
    display_keyboard_helper_test_js = r"""
// DisplayKeyboardHelper unit tests
{
  // OS layout auto-detection
  check(resolveDefaultDisplayKeyboardOsLayout('windows', 'unknown') === 'windows', 'dk_os_host_win', 'hostOs=windows should map to windows');
  check(resolveDefaultDisplayKeyboardOsLayout('desktop', 'windows') === 'windows', 'dk_os_hs_win', 'handshakeHostOs=windows should map to windows');
  check(resolveDefaultDisplayKeyboardOsLayout('macos', 'windows') === 'windows', 'dk_os_hs_win_override', 'handshakeHostOs=windows should take priority');
  check(resolveDefaultDisplayKeyboardOsLayout('macos', 'macos') === 'macos', 'dk_os_mac', 'macos should map to macos');
  check(resolveDefaultDisplayKeyboardOsLayout('desktop', 'unknown') === 'macos', 'dk_os_default', 'default should map to macos');

  // Tablet landscape: 5 rows ~38% [220, 360], 6 rows ~43% [250, 410]
  check(computeDisplayKeyboardHeightVp(800, false, false, false) === 304, 'dk_tab_land_5_800', 'expected 304');
  check(computeDisplayKeyboardHeightVp(800, false, false, true) === 344, 'dk_tab_land_6_800', 'expected 344');
  check(computeDisplayKeyboardHeightVp(1200, false, false, false) === 360, 'dk_tab_land_5_max', 'expected 360');
  check(computeDisplayKeyboardHeightVp(1200, false, false, true) === 410, 'dk_tab_land_6_max', 'expected 410');
  check(computeDisplayKeyboardHeightVp(500, false, false, false) === 220, 'dk_tab_land_5_min', 'expected 220');
  check(computeDisplayKeyboardHeightVp(500, false, false, true) === 250, 'dk_tab_land_6_min', 'expected 250');

  // Phone landscape: 5 rows ~48% [170, 260], 6 rows ~54% [195, 295], capped by floor(h * 0.52)
  check(computeDisplayKeyboardHeightVp(400, true, false, false) === 192, 'dk_phone_land_5_400', 'expected 192');
  check(computeDisplayKeyboardHeightVp(400, true, false, true) === 208, 'dk_phone_land_6_400_cap', 'expected cap 208');
  check(computeDisplayKeyboardHeightVp(600, true, false, false) === 260, 'dk_phone_land_5_max', 'expected 260');
  check(computeDisplayKeyboardHeightVp(600, true, false, true) === 295, 'dk_phone_land_6_max', 'expected 295');
  check(computeDisplayKeyboardHeightVp(340, true, false, false) === 170, 'dk_phone_land_5_min', 'expected 170');
  check(computeDisplayKeyboardHeightVp(340, true, false, true) === 176, 'dk_phone_land_6_cap_340', 'expected cap 176');

  // Tablet portrait: 5 rows [240, 340], 6 rows [275, 380]
  check(computeDisplayKeyboardHeightVp(1200, false, true, false) === 340, 'dk_tab_port_5_max', 'expected 340');
  check(computeDisplayKeyboardHeightVp(1200, false, true, true) === 380, 'dk_tab_port_6_max', 'expected 380');
  check(computeDisplayKeyboardHeightVp(600, false, true, false) === 240, 'dk_tab_port_5_min', 'expected 240');
  check(computeDisplayKeyboardHeightVp(600, false, true, true) === 275, 'dk_tab_port_6_min', 'expected 275');

  // Phone portrait: 5 rows [210, 290], 6 rows [240, 325]
  check(computeDisplayKeyboardHeightVp(900, true, true, false) === 290, 'dk_phone_port_5_max', 'expected 290');
  check(computeDisplayKeyboardHeightVp(900, true, true, true) === 325, 'dk_phone_port_6_max', 'expected 325');
  check(computeDisplayKeyboardHeightVp(500, true, true, false) === 210, 'dk_phone_port_5_min', 'expected 210');
  check(computeDisplayKeyboardHeightVp(500, true, true, true) === 240, 'dk_phone_port_6_min', 'expected 240');

  // Hard cap: never exceeds Math.max(160, Math.floor(containerHeightVp * 0.52))
  for (const h of [100, 200, 300, 360, 400, 480, 600, 800, 1200]) {
    const cap = Math.max(160, Math.floor(h * 0.52));
    for (const isPhone of [false, true]) {
      for (const isPortrait of [false, true]) {
        for (const incF of [false, true]) {
          const val = computeDisplayKeyboardHeightVp(h, isPhone, isPortrait, incF);
          check(val <= cap, 'dk_cap_' + h + '_' + isPhone + '_' + isPortrait + '_' + incF,
            'val=' + val + ' exceeded cap=' + cap);
          check(val > 0, 'dk_pos_' + h, 'expected positive height');
        }
      }
    }
  }

  // Non-positive or invalid containerHeightVp returns safe defaults within each range
  check(computeDisplayKeyboardHeightVp(0, false, false, false) === 280, 'dk_zero_tab_land_5', 'expected 280');
  check(computeDisplayKeyboardHeightVp(0, false, false, true) === 320, 'dk_zero_tab_land_6', 'expected 320');
  check(computeDisplayKeyboardHeightVp(-10, true, false, false) === 210, 'dk_neg_phone_land_5', 'expected 210');
  check(computeDisplayKeyboardHeightVp(-10, true, false, true) === 240, 'dk_neg_phone_land_6', 'expected 240');
  check(computeDisplayKeyboardHeightVp(0, false, true, false) === 290, 'dk_zero_tab_port_5', 'expected 290');
  check(computeDisplayKeyboardHeightVp(0, false, true, true) === 330, 'dk_zero_tab_port_6', 'expected 330');
  check(computeDisplayKeyboardHeightVp(NaN, true, true, false) === 250, 'dk_nan_phone_port_5', 'expected 250');
  check(computeDisplayKeyboardHeightVp(NaN, true, true, true) === 285, 'dk_nan_phone_port_6', 'expected 285');
}
"""
    home_view_src = (ETS_ROOT / "components" / "HomeView.ets").read_text(encoding="utf-8")
    lan_mgr_src = (ETS_ROOT / "deskmate" / "LanConnectionManager.ets").read_text(encoding="utf-8")
    if "this.activeTransport === 'lan_connecting'" not in home_view_src or "'正在连接…'" not in home_view_src:
        raise AssertionError("HomeView.ets must show '正在连接…' during lan_connecting")
    if "aboutToDisappear()" not in home_view_src or "this.componentAlive = false" not in home_view_src:
        raise AssertionError("HomeView.ets missing aboutToDisappear lifecycle guard")
    if "if (this.isDisappeared) {\n      return [];\n    }" not in index_src:
        raise AssertionError("Index.ets handleProbeLanHost missing isDisappeared early return")
    if "dm_ohos_lan_probe_json" not in NAPI_INIT_CPP.read_text(encoding="utf-8"):
        raise AssertionError("napi_init.cpp missing dm_ohos_lan_probe_json wiring for probeLanHostAsync")
    if "dm_ohos_lan_probe_json" not in RUNTIME_BRIDGE_RS.read_text(encoding="utf-8"):
        raise AssertionError("runtime_bridge.rs missing dm_ohos_lan_probe_json Rust binding")
    if "probeLanHostAsync" not in NAPI_INIT_CPP.read_text(encoding="utf-8"):
        raise AssertionError("napi_init.cpp missing probeLanHostAsync")
    if "probeLanHostAsync" not in DEVICE_INDEX_DTS.read_text(encoding="utf-8"):
        raise AssertionError("Index.d.ts missing probeLanHostAsync")
    if "probeHostAsync(" not in lan_mgr_src:
        raise AssertionError("LanConnectionManager.ets missing probeHostAsync")

    # P1-08 static wiring checks: native surface_generation flows from EngineSnapshot -> resolveSurfaceGeneration -> DisplayTransitionState
    ui_models_src = UI_MODELS_ETS.read_text(encoding="utf-8")
    engine_snap_match = re.search(
        r"export\s+interface\s+EngineSnapshot\s*\{([^}]*)\}",
        ui_models_src,
        re.DOTALL,
    )
    if not engine_snap_match or "surface_generation?: number;" not in engine_snap_match.group(1):
        raise AssertionError("UiModels.ets EngineSnapshot missing 'surface_generation?: number;'")
    for required in (
        "private lastNativeSurfaceGeneration: number = -1;",
        "resolveSurfaceGeneration(",
        "parsed.surface_generation,",
        "this.displayTransition.onSurfaceGenerationChanged(this.displaySurfaceGeneration, now);",
    ):
        if required not in index_src:
            raise AssertionError(f"Index.ets missing P1-08 surface_generation wiring: {required}")
    on_sample_match = re.search(
        r"this\.displayTransition\.onSessionSample\((.*?)\);",
        index_src,
        re.DOTALL,
    )
    if not on_sample_match or "this.displaySurfaceGeneration" not in on_sample_match.group(1):
        raise AssertionError("Index.ets onSessionSample must pass this.displaySurfaceGeneration")
    disappear_match = re.search(
        r"aboutToDisappear\(\): void \{.*?\n  \}",
        index_src,
        re.DOTALL,
    )
    if (
        not disappear_match
        or "this.lastNativeSurfaceGeneration >= 0" not in disappear_match.group(0)
        or "this.lastNativeSurfaceGeneration = -1;" not in disappear_match.group(0)
    ):
        raise AssertionError("Index.ets aboutToDisappear() must reset lastNativeSurfaceGeneration without colliding with native surface_generation")

    cgnat_match = re.search(r"(export\s+function\s+isCgnatTailscaleIpv4\s*\(.*?\n\})", lan_mgr_src, re.DOTALL)
    err_match = re.search(r"(export\s+function\s+lanErrorDisplayMessage\s*\(.*?\n\})", lan_mgr_src, re.DOTALL)
    if not cgnat_match or not err_match:
        raise AssertionError("Missing isCgnatTailscaleIpv4 or lanErrorDisplayMessage in LanConnectionManager.ets")
    lan_tailscale_js = cgnat_match.group(1) + "\n" + err_match.group(1)
    lan_tailscale_js = re.sub(r"\bexport\s+", "", lan_tailscale_js)
    lan_tailscale_js = re.sub(r"\)\s*:\s*(?:boolean|string)\s*\{", ") {", lan_tailscale_js)
    lan_tailscale_js = re.sub(r"([A-Za-z_][A-Za-z0-9_]*)\s*\??\s*:\s*(?:Array<string>|Array<number>|(?:string|number|boolean)\b)", r"\1", lan_tailscale_js)

    # Extract real HomeView.ets manual probe lifecycle methods and test async races.
    hv_methods = []
    for method_pat in [
        r"(  aboutToDisappear\(\): void \{\n.*?\n  \})",
        r"(  private openAddSheet\(.*?  \})",
        r"(  private closeAddSheet\(\): void \{\n.*?\n  \})",
        r"(  private handleAddIpChange\(val: string\): void \{\n.*?\n  \})",
        r"(  private async runManualProbe\(\): Promise<void> \{\n.*?\n  \})",
        r"(  private submitAddLanHost\(\): void \{\n.*?\n  \})",
    ]:
        m = re.search(method_pat, home_view_src, re.DOTALL)
        if not m:
            raise AssertionError(f"Could not extract HomeView method matching {method_pat}")
        m_js = m.group(1)
        m_js = re.sub(r"\bprivate\s+", "", m_js)
        m_js = re.sub(r"\)\s*:\s*(?:Promise<void>|void|boolean|string)\s*\{", ") {", m_js)
        m_js = re.sub(r"([A-Za-z_][A-Za-z0-9_]*)\s*\??\s*:\s*(?:Array<DiscoveredLanHost>|(?:DiscoveredLanHost|string|number|boolean)\b)", r"\1", m_js)
        m_js = re.sub(r"\)\s*:\s*boolean\s*=>", ") =>", m_js)
        hv_methods.append(m_js)
    home_view_probe_js = "class HomeViewProbeHarness {\n" + "\n".join(hv_methods) + "\n}\n"

    lan_tailscale_test_js = r"""
{
  check(isCgnatTailscaleIpv4('100.64.0.0') === true, 'ts_cgnat_lo', 'expected true');
  check(isCgnatTailscaleIpv4('100.127.255.255') === true, 'ts_cgnat_hi', 'expected true');
  check(isCgnatTailscaleIpv4('100.63.255.255') === false, 'ts_cgnat_below', 'expected false');
  check(isCgnatTailscaleIpv4('100.128.0.0') === false, 'ts_cgnat_above', 'expected false');
  check(isCgnatTailscaleIpv4('100.064.0.1') === false, 'ts_cgnat_leadzero', 'expected false');
  check(isCgnatTailscaleIpv4('192.168.1.10') === false, 'ts_cgnat_rfc1918', 'expected false');
  check(lanErrorDisplayMessage('non_private_address').indexOf('100.64-127.x') >= 0, 'ts_err_non_private', 'expected Tailscale range');
  check(lanErrorDisplayMessage('connect_failed', 'connect_unreachable', '100.88.1.2').indexOf('Tailscale') >= 0, 'ts_err_unreachable', 'expected Tailscale hint');
  check(lanErrorDisplayMessage('connect_failed', 'connect_unreachable', '192.168.1.2').indexOf('路由不可达') >= 0, 'lan_err_unreachable', 'expected unreachable hint');
  check(lanErrorDisplayMessage('connect_failed', 'connect_timeout', '100.88.1.2').indexOf('19820') >= 0, 'ts_err_timeout', 'expected 19820 hint');
  check(lanErrorDisplayMessage('connect_failed', 'connect_refused', '192.168.1.2').indexOf('拒绝连接') >= 0, 'lan_err_refused', 'expected refused hint');
  check(lanErrorDisplayMessage('connect_failed', 'connect_permission_denied', '192.168.1.2').indexOf('受限') >= 0, 'lan_err_perm', 'expected permission hint');
}

function makeDeferred() {
  let resolveFn = null;
  let rejectFn = null;
  const promise = new Promise(function(res, rej) {
    resolveFn = res;
    rejectFn = rej;
  });
  return { promise: promise, resolve: resolveFn, reject: rejectFn };
}

function makeHomeViewHarness(probeImpl) {
  const h = new HomeViewProbeHarness();
  h.componentAlive = true;
  h.addSheetOpen = false;
  h.addIpDraft = '';
  h.addPortDraft = '19820';
  h.addPinDraft = '';
  h.addExpectedFingerprint = '';
  h.addHostTitle = '';
  h.addProbing = false;
  h.addProbeStatus = '';
  h.addProbeSuccess = false;
  h.addSheetGen = 0;
  h.addProbeGen = 0;
  h.addProbedIp = '';
  h.submitted = [];
  h.onConnectLanHost = function(ip, port, pin, fp) {
    h.submitted.push({ ip: ip, port: port, pin: pin, fp: fp });
  };
  h.onProbeLanHost = probeImpl;
  return h;
}

const flushMicrotasks = async function() {
  for (let i = 0; i < 6; i++) {
    await Promise.resolve();
  }
};

const runHomeViewAsyncProbeTests = async function() {
  // 1. Close & reopen same IP: new probe resolves first, old probe resolves second -> old must NOT overwrite.
  {
    const dOld = makeDeferred();
    const dNew = makeDeferred();
    let callIdx = 0;
    const h = makeHomeViewHarness(function() {
      callIdx += 1;
      return callIdx === 1 ? dOld.promise : dNew.promise;
    });
    h.openAddSheet('100.88.1.1', 19820, '', '');
    const pOld = h.runManualProbe();
    h.closeAddSheet();
    h.openAddSheet('100.88.1.1', 19820, '', '');
    const pNew = h.runManualProbe();
    dNew.resolve([{ ip: '100.88.1.1', tcpPort: 19901, hostName: 'NewHost', fingerprint: 'fp-new', trusted: true }]);
    await pNew;
    dOld.resolve([{ ip: '100.88.1.1', tcpPort: 19999, hostName: 'OldHost', fingerprint: 'fp-old', trusted: false }]);
    await pOld;
    check(h.addPortDraft === '19901', 'hv_reopen_port_kept', h.addPortDraft);
    check(h.addExpectedFingerprint === 'fp-new', 'hv_reopen_fp_kept', h.addExpectedFingerprint);
    check(h.addHostTitle === 'NewHost', 'hv_reopen_title_kept', h.addHostTitle);
    check(h.addProbeStatus.indexOf('NewHost') >= 0, 'hv_reopen_status_kept', h.addProbeStatus);
    check(h.addProbing === false, 'hv_reopen_probing_done', String(h.addProbing));
  }

  // 2. Old probe finally returns while new probe is still pending -> addProbing MUST remain true.
  {
    const dOld = makeDeferred();
    const dNew = makeDeferred();
    let callIdx = 0;
    const h = makeHomeViewHarness(function() {
      callIdx += 1;
      return callIdx === 1 ? dOld.promise : dNew.promise;
    });
    h.openAddSheet('100.88.1.1', 19820, '', '');
    const pOld = h.runManualProbe();
    h.closeAddSheet();
    h.openAddSheet('100.88.1.1', 19820, '', '');
    const pNew = h.runManualProbe();
    dOld.resolve([{ ip: '100.88.1.1', tcpPort: 19999, hostName: 'OldHost', fingerprint: 'fp-old', trusted: false }]);
    await pOld;
    await flushMicrotasks();
    check(h.addProbing === true, 'hv_old_finally_keeps_new_probing', String(h.addProbing));
    check(h.addExpectedFingerprint === '', 'hv_old_result_blocked_during_new', h.addExpectedFingerprint);
    dNew.resolve([{ ip: '100.88.1.1', tcpPort: 19902, hostName: 'LiveHost', fingerprint: 'fp-live', trusted: true }]);
    await pNew;
    check(h.addProbing === false, 'hv_new_finally_clears_probing', String(h.addProbing));
    check(h.addExpectedFingerprint === 'fp-live', 'hv_new_result_applied', h.addExpectedFingerprint);
  }

  // 3. Component aboutToDisappear before old probe resolves -> zero state writes.
  {
    const d = makeDeferred();
    const h = makeHomeViewHarness(function() { return d.promise; });
    h.openAddSheet('100.88.1.1', 19820, '', '');
    const p = h.runManualProbe();
    h.aboutToDisappear();
    const statusBefore = h.addProbeStatus;
    const portBefore = h.addPortDraft;
    d.resolve([{ ip: '100.88.1.1', tcpPort: 20001, hostName: 'GhostHost', fingerprint: 'fp-ghost', trusted: true }]);
    await p;
    check(h.addPortDraft === portBefore, 'hv_disappear_no_port_write', h.addPortDraft);
    check(h.addExpectedFingerprint === '', 'hv_disappear_no_fp_write', h.addExpectedFingerprint);
    check(h.addHostTitle === '', 'hv_disappear_no_title_write', h.addHostTitle);
    check(h.addProbeStatus === statusBefore, 'hv_disappear_no_status_write', h.addProbeStatus);
    check(h.addProbedIp === '', 'hv_disappear_no_probed_ip_write', h.addProbedIp);
  }

  // 4. Probe A succeeds, edit IP to B -> port/fp/title/status cleared & submit B carries empty fp.
  {
    const h = makeHomeViewHarness(function() {
      return Promise.resolve([{ ip: '100.88.1.1', tcpPort: 19888, hostName: 'HostA', fingerprint: 'fp-aaa', trusted: true }]);
    });
    h.openAddSheet('100.88.1.1', 19820, '', '');
    await h.runManualProbe();
    check(h.addPortDraft === '19888', 'hv_edit_a_port_set', h.addPortDraft);
    check(h.addExpectedFingerprint === 'fp-aaa', 'hv_edit_a_fp_set', h.addExpectedFingerprint);
    h.handleAddIpChange('100.88.2.2');
    check(h.addPortDraft === '19820', 'hv_edit_b_port_reset', h.addPortDraft);
    check(h.addExpectedFingerprint === '', 'hv_edit_b_fp_cleared', h.addExpectedFingerprint);
    check(h.addHostTitle === '', 'hv_edit_b_title_cleared', h.addHostTitle);
    check(h.addProbeStatus === '', 'hv_edit_b_status_cleared', h.addProbeStatus);
    check(h.addProbedIp === '', 'hv_edit_b_probed_ip_cleared', h.addProbedIp);
    h.submitAddLanHost();
    check(h.submitted.length === 1 && h.submitted[0].ip === '100.88.2.2' && h.submitted[0].fp === '', 'hv_edit_b_submit_empty_fp', JSON.stringify(h.submitted));
  }
};
runHomeViewAsyncProbeTests().then(function() {
  if (failures > 0) {
    print("FAIL async: " + failures + " assertion(s) failed");
    if (typeof process !== "undefined") process.exit(1);
    if (typeof quit === "function") quit(1);
  } else {
    print("PASS: HomeView async probe lifecycle & stale callback tests passed");
  }
}, function(err) {
  print("FAIL async exception: " + String(err));
  if (typeof process !== "undefined") process.exit(1);
  if (typeof quit === "function") quit(1);
});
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
        + display_keyboard_helper_js
        + "\n"
        + lan_tailscale_js
        + "\n"
        + home_view_probe_js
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
        + display_keyboard_helper_test_js
        + "\n"
        + display_keyboard_methods_wrapped_js
        + "\n"
        + lan_tailscale_test_js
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
