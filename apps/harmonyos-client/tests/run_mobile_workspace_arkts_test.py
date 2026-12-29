#!/usr/bin/env python3
"""Offline ArkTS/JS unit test runner for MobileWorkspaceModel.ets and v2.5.0 mode names.

Transpiles the real pure-ArkTS MobileWorkspaceModel.ets module to JS, executes
logic assertions for Tasks T16, T17, T21, T22, T30, T31, T33, and T34 in
node or jsc, and validates strict ArkTS hygiene, zero emoji icons, and unified
v2.5.0 mode naming across ModeGridView.ets, UiModels.ets, and DisplayHudOverlay.ets.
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
MODEL_ETS = ETS_ROOT / "deskmate" / "MobileWorkspaceModel.ets"
UI_MODELS_ETS = ETS_ROOT / "deskmate" / "UiModels.ets"
MODE_GRID_ETS = ETS_ROOT / "components" / "ModeGridView.ets"
HOME_VIEW_ETS = ETS_ROOT / "components" / "HomeView.ets"
SETTINGS_VIEW_ETS = ETS_ROOT / "components" / "SettingsView.ets"
DISPLAY_HUD_ETS = ETS_ROOT / "components" / "DisplayHudOverlay.ets"


def find_js_engine() -> list[str]:
    node = shutil.which("node")
    if node:
        return [node]
    jsc = Path("/System/Library/Frameworks/JavaScriptCore.framework/Versions/A/Helpers/jsc")
    if jsc.exists() and os.access(jsc, os.X_OK):
        return [str(jsc)]
    jsc_path = shutil.which("jsc")
    if jsc_path:
        return [jsc_path]
    raise RuntimeError("No JavaScript engine found (checked node and jsc)")


def check_no_emoji(path: Path) -> list[str]:
    text = path.read_text(encoding="utf-8")
    hits: list[str] = []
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
    js = re.sub(
        r"export\s+enum\s+(\w+)\s*\{([^}]*)\}",
        _convert_enum,
        src,
        flags=re.DOTALL,
    )
    # Remove interface blocks.
    js = re.sub(
        r"(?:export\s+)?interface\s+[A-Za-z_][A-Za-z0-9_]*\s*\{[^}]*\}",
        "",
        js,
        flags=re.DOTALL,
    )
    # Remove type alias declarations.
    js = re.sub(
        r"(?:export\s+)?type\s+[A-Za-z_][A-Za-z0-9_]*\s*=\s*[^;]+;",
        "",
        js,
        flags=re.DOTALL,
    )
    # Strip export keyword.
    js = re.sub(r"\bexport\s+(?=(const|let|var|function|class)\b)", "", js)
    # Strip class field modifiers and type annotations.
    js = re.sub(
        r"^\s*private\s+(\w+)\s*:\s*[^=;]+=\s*(.+);",
        r"  \1 = \2;",
        js,
        flags=re.MULTILINE,
    )
    js = re.sub(
        r"^\s*private\s+(\w+)\s*:\s*[^=;]+;\s*$",
        r"  \1;",
        js,
        flags=re.MULTILINE,
    )
    js = re.sub(r"^\s*private\s+(?=\w+\s*\()", "  ", js, flags=re.MULTILINE)
    # Strip `as Type` assertions.
    js = re.sub(r"\s+as\s+[A-Za-z_][A-Za-z0-9_]*", "", js)
    # Strip `Array<...>` annotations (including optional `?`).
    js = re.sub(r"\??\s*:\s*Array<[^>]+>", "", js)
    # Strip function/method return type annotations.
    js = re.sub(
        r"\)\s*:\s*[A-Za-z_][A-Za-z0-9_]*(?:\s*\|\s*undefined)?\s*\{",
        ") {",
        js,
    )
    # Strip typed param/variable annotations (including optional `?`).
    known_types = (
        r"string|number|boolean|void|Object|"
        r"WorkModeKey|CanonicalWorkModeSpec|VibeQuickEntryResolution|"
        r"OrderedModeSlot|RawModeOrderDto|ModeOrderController|"
        r"HomeViewState|WorkspaceHostSummary|HomePresentation|HostSwitchImpact|"
        r"SettingsOrigin|SettingsReturnDecision|SettingsReturnTracker|"
        r"SettingsGroupId|SettingsGroupSpec|SettingsScope|SettingsApplyTiming|"
        r"SettingsSearchItem|SettingsSearchResult|"
        r"HudActionId|HudActionSpec|HudSafetyInput|HudMandatoryBadge|"
        r"ResolvedHudBar|RawHudConfigDto|HudConfigController"
    )
    js = re.sub(
        rf"([A-Za-z_][A-Za-z0-9_]*)\??\s*:\s*(?:{known_types})(?:\s*\|\s*undefined)?(?=\s*[=,);\{{])",
        r"\1",
        js,
    )
    # Strip remaining optional parameter markers inside parameter lists (e.g. `foo?`).
    js = re.sub(r"([A-Za-z_][A-Za-z0-9_]*)\?(?=\s*[,)])", r"\1", js)
    return js


JS_TESTS = r"""
let passed = 0;
let failures = 0;
const log = (typeof console !== 'undefined' && console.log) ? console.log.bind(console) : print;

function check(cond, name, detail) {
  if (!cond) {
    log('FAIL [' + name + '] ' + (detail || 'assertion failed'));
    failures++;
  } else {
    passed++;
  }
}

function checkEq(expected, actual, name) {
  const e = JSON.stringify(expected);
  const a = JSON.stringify(actual);
  check(e === a, name, 'expected=' + e + ' actual=' + a);
}

// 1. T21: Unified 5 Work Modes Dictionary
checkEq(5, CANONICAL_WORK_MODES.length, 't21_exact_five_modes');
checkEq('扩展副屏', findCanonicalWorkMode('extend_display').title, 't21_extend_title');
checkEq('把平板变成电脑的第二块屏幕', findCanonicalWorkMode('extend_display').subtitle, 't21_extend_subtitle');
checkEq('镜像主屏', findCanonicalWorkMode('mirror_display').title, 't21_mirror_title');
checkEq('同步显示电脑屏幕', findCanonicalWorkMode('mirror_display').subtitle, 't21_mirror_subtitle');
checkEq('键鼠共享', findCanonicalWorkMode('input_share').title, 't21_input_share_title');
checkEq('用电脑键鼠操控平板', findCanonicalWorkMode('input_share').subtitle, 't21_input_share_subtitle');
check(findCanonicalWorkMode('input_share').requiresIndependentConsent === true, 't21_input_share_consent', 'requires consent');
checkEq('数位板', findCanonicalWorkMode('drawing_tablet').title, 't21_drawing_title');
checkEq('在平板上用笔，在电脑上看画面', findCanonicalWorkMode('drawing_tablet').subtitle, 't21_drawing_subtitle');
check(findCanonicalWorkMode('drawing_tablet').hiddenOnPhone === true, 't21_drawing_hidden_phone', 'hidden on phone');
checkEq('键盘与触控板', findCanonicalWorkMode('keyboard_trackpad').title, 't21_kbd_title');
checkEq('用手机或平板操控电脑', findCanonicalWorkMode('keyboard_trackpad').subtitle, 't21_kbd_subtitle');

for (const m of CANONICAL_WORK_MODES) {
  check(m.isSixthWorkMode === false, 't21_not_sixth_' + m.id, 'must not be sixth mode');
  check(!isForbiddenShortModeLabel(m.title), 't21_no_forbidden_title_' + m.id, 'forbidden title: ' + m.title);
}
check(isForbiddenShortModeLabel('键鼠'), 't21_reject_short_label', 'rejects 键鼠');
check(isForbiddenShortModeLabel('无线触控板'), 't21_reject_old_trackpad', 'rejects 无线触控板');
check(isForbiddenShortModeLabel('数位屏画板'), 't21_reject_old_tablet', 'rejects 数位屏画板');

// Legacy aliases still searchable
checkEq('keyboard_trackpad', searchCanonicalWorkModes('无线触控板', true)[0].id, 't21_alias_old_trackpad');
checkEq('drawing_tablet', searchCanonicalWorkModes('数位屏画板', false)[0].id, 't21_alias_old_tablet_tablet');
checkEq(0, searchCanonicalWorkModes('数位屏画板', true).length, 't21_alias_old_tablet_hidden_phone');

// 2. T31: Vibe Coding Quick Entry
const vibePhoneNoMic = resolveVibeQuickEntry(true, false);
checkEq('keyboard_trackpad', vibePhoneNoMic.targetModeId, 't31_target_mode');
checkEq('vibe', vibePhoneNoMic.layout, 't31_layout');
check(vibePhoneNoMic.isSixthWorkMode === false, 't31_not_sixth_mode', 'not a 6th work mode');
checkEq('portrait', vibePhoneNoMic.orientation, 't31_phone_portrait');
check(vibePhoneNoMic.preservesPttRules === true, 't31_ptt_rules', 'preserves PTT rules');
check(vibePhoneNoMic.autoStartRecording === false, 't31_no_auto_rec', 'never auto starts recording');
check(vibePhoneNoMic.autoSendMessage === false, 't31_no_auto_send', 'never auto sends');
check(vibePhoneNoMic.hotkeysUsable === true && vibePhoneNoMic.macrosUsable === true, 't31_hotkeys_usable_no_mic', 'hotkeys usable');
check(vibePhoneNoMic.voiceUsable === false && vibePhoneNoMic.voiceNotice.length > 0, 't31_voice_notice', 'explains mic unavailable');

const vibeTabletWithMic = resolveVibeQuickEntry(false, true);
checkEq('landscape', vibeTabletWithMic.orientation, 't31_tablet_landscape');
check(vibeTabletWithMic.voiceUsable === true && vibeTabletWithMic.voiceNotice === '', 't31_voice_ready', 'mic ready');

// 3. T17: Phone vs Tablet Order, Custom Reorder & Reset
checkEq(
  ['extend_display', 'mirror_display', 'input_share', 'drawing_tablet', 'keyboard_trackpad'],
  TABLET_DEFAULT_MODE_ORDER,
  't17_tablet_default'
);
checkEq(
  ['keyboard_trackpad', 'vibe_coding', 'mirror_display', 'extend_display', 'input_share'],
  PHONE_DEFAULT_MODE_ORDER,
  't17_phone_default'
);

const tabletOrder = new ModeOrderController(false);
checkEq(TABLET_DEFAULT_MODE_ORDER, tabletOrder.getOrder(), 't17_tablet_init');
check(tabletOrder.moveItem(4, 0) === true, 't17_move_item', 'move keyboard_trackpad to front');
check(tabletOrder.isCustomLocked() === true, 't17_custom_locked', 'locked after reorder');
const expectedReordered = ['keyboard_trackpad', 'extend_display', 'mirror_display', 'input_share', 'drawing_tablet'];
checkEq(expectedReordered, tabletOrder.getOrder(), 't17_after_move');

// Usage frequency never reshuffles
for (let i = 0; i < 20; i++) {
  tabletOrder.recordModeUsage('mirror_display');
}
checkEq(expectedReordered, tabletOrder.getOrder(), 't17_no_freq_reorder');

// Temporarily unavailable mode preserves its slot position
const slots = tabletOrder.getOrderedSlots(['input_share', 'drawing_tablet']);
checkEq('input_share', slots[3].id, 't17_unavail_pos_3');
check(slots[3].available === false, 't17_unavail_flag_3', 'input_share marked unavailable');
checkEq('drawing_tablet', slots[4].id, 't17_unavail_pos_4');
check(slots[4].available === false, 't17_unavail_flag_4', 'drawing_tablet marked unavailable');

// Safe serialize/deserialize preserves order and locked state
const restoredTablet = ModeOrderController.deserialize(tabletOrder.serialize(), false);
checkEq(expectedReordered, restoredTablet.getOrder(), 't17_deserialize_rt');
check(restoredTablet.isCustomLocked() === true, 't17_deserialize_locked', 'locked round-trips');

// Malformed & mismatched form-factor fallback cleanly
const badOrder = ModeOrderController.deserialize('{broken', true);
checkEq(PHONE_DEFAULT_MODE_ORDER, badOrder.getOrder(), 't17_malformed_fallback');
const mismatchOrder = ModeOrderController.deserialize(tabletOrder.serialize(), true);
checkEq(PHONE_DEFAULT_MODE_ORDER, mismatchOrder.getOrder(), 't17_form_factor_mismatch');

// Reset to default
restoredTablet.resetToDefault(true);
checkEq(PHONE_DEFAULT_MODE_ORDER, restoredTablet.getOrder(), 't17_reset_phone');
check(restoredTablet.isCustomLocked() === false, 't17_reset_unlocked', 'unlocks on reset');

// 4. T16: Merged Home Computer Card, 6 States, Multi-Host Switch & Return Tracker
checkEq(
  HomeViewState.NO_HOST_FOUND,
  resolveHomePresentation([], '', false, '', false).state,
  't16_state_no_host'
);
check(
  resolveHomePresentation([], '', false, '', false).showInstallEntry === true,
  't16_no_host_install_entry',
  'shows install entry'
);

const unpairedHost = {
  hostIdentityId: 'lan:fp-unpaired-1',
  displayName: 'Studio Mac',
  paired: false,
  online: true,
  activeSession: false,
  channelLabel: '局域网',
  activeModeId: '',
  lastConnectedAtMs: 0
};
checkEq(
  HomeViewState.DISCOVERED_UNPAIRED,
  resolveHomePresentation([unpairedHost], '', false, '', false).state,
  't16_state_discovered_unpaired'
);

const hostA = {
  hostIdentityId: 'usb:macos:aaa111',
  displayName: '办公室 MacBook',
  paired: true,
  online: true,
  activeSession: true,
  channelLabel: 'USB 直连',
  activeModeId: 'extend_display',
  lastConnectedAtMs: 1000
};
const hostB = {
  hostIdentityId: 'usb:macos:bbb222',
  displayName: '办公室 MacBook', // Intentionally duplicate display name!
  paired: true,
  online: true,
  activeSession: false,
  channelLabel: '局域网',
  activeModeId: '',
  lastConnectedAtMs: 2000
};
const offlineHost = {
  hostIdentityId: 'lan:fp-old-9',
  displayName: '家里的 PC',
  paired: true,
  online: false,
  activeSession: false,
  channelLabel: '局域网',
  activeModeId: '',
  lastConnectedAtMs: 500
};

const singlePres = resolveHomePresentation([hostA], '', false, 'extend_display', false);
checkEq(HomeViewState.SINGLE_PAIRED_HOST, singlePres.state, 't16_state_single_paired');
check(singlePres.quickOneTapModeReady === true, 't16_single_one_tap', 'one-tap ready');
checkEq('继续扩展副屏', singlePres.primaryActionLabel, 't16_single_action_label');

const multiPres = resolveHomePresentation([hostA, hostB], hostB.hostIdentityId, false, '', false);
checkEq(HomeViewState.MULTI_PAIRED_HOSTS, multiPres.state, 't16_state_multi_paired');
checkEq(hostB.hostIdentityId, multiPres.primaryHostId, 't16_multi_selected_by_id');
checkEq([hostA.hostIdentityId], multiPres.secondaryHostIds, 't16_multi_secondary_distinct');
check(multiPres.showSwitcher === true, 't16_multi_switcher', 'switcher shown');

const offlinePres = resolveHomePresentation([offlineHost], '', false, '', false);
checkEq(HomeViewState.OFFLINE_HISTORY_ONLY, offlinePres.state, 't16_state_offline_only');
check(offlinePres.quickOneTapModeReady === false, 't16_offline_not_controllable', 'offline not controllable');

const returnPres = resolveHomePresentation([hostA], hostA.hostIdentityId, false, '', true);
checkEq(HomeViewState.SETTINGS_RETURN_PENDING, returnPres.state, 't16_state_return_pending');

// Multi-host switch impact (never matches duplicate display name alone)
const switchImpact = evaluateHostSwitchImpact([hostA, hostB], hostA.hostIdentityId, hostB.hostIdentityId);
check(switchImpact.allowed === true && switchImpact.requiresConfirmation === true, 't16_switch_requires_confirm', 'active session impact');
check(switchImpact.cancelKeepsCurrentState === true, 't16_switch_cancel_keeps', 'cancel preserves state');
check(switchImpact.impactSummary.indexOf('中断') >= 0, 't16_switch_explains_impact', 'explains interruption');
const fakeNameSwitch = evaluateHostSwitchImpact([hostA, hostB], hostA.hostIdentityId, '办公室 MacBook');
check(fakeNameSwitch.allowed === false, 't16_never_match_by_name', 'cannot switch using display name alone');
const offlineSwitch = evaluateHostSwitchImpact([hostA, offlineHost], hostA.hostIdentityId, offlineHost.hostIdentityId);
check(offlineSwitch.allowed === false, 't16_offline_switch_blocked', 'cannot switch to offline host');

// SettingsReturnTracker
const tracker = new SettingsReturnTracker();
tracker.capture({
  originPage: 'display',
  hostId: hostA.hostIdentityId,
  modeId: 'extend_display',
  anchorId: 'video_quality',
  sessionGeneration: 7
});
const exactRet = tracker.resolveReturn(hostA.hostIdentityId, true, 7, 'home');
checkEq('display', exactRet.targetPage, 't16_return_exact_page');
checkEq('video_quality', exactRet.targetAnchorId, 't16_return_exact_anchor');
check(exactRet.fellBackToHomeCard === false, 't16_return_no_fallback', 'no fallback when alive');

const goneRet = tracker.resolveReturn(hostA.hostIdentityId, false, 7, 'home');
checkEq('home', goneRet.targetPage, 't16_return_fallback_home');
checkEq(hostA.hostIdentityId, goneRet.targetHostId, 't16_return_fallback_host');
check(goneRet.fellBackToHomeCard === true && goneRet.explanation.length > 0, 't16_return_fallback_reason', 'explains fallback');

const genMismatchRet = tracker.resolveReturn(hostA.hostIdentityId, true, 8, 'home');
check(genMismatchRet.fellBackToHomeCard === true, 't16_return_gen_mismatch', 'stale session gen falls back');

// 5. T22: 6 Canonical Settings Groups & Item-Level Search
checkEq(
  ['通用', '连接', '显示', '输入', '音频与协同', '系统与诊断'],
  SETTINGS_GROUPS_V25.map((g) => g.title),
  't22_six_canonical_groups'
);
checkEq(0, searchSettingsItems('').length, 't22_empty_query');
checkEq(0, searchSettingsItems('不存在的设置XYZ').length, 't22_no_match');

const qOldTrackpad = searchSettingsItems('无线触控板');
check(qOldTrackpad.length > 0 && qOldTrackpad[0].item.id === 'input_keyboard_trackpad', 't22_search_old_trackpad', 'finds keyboard_trackpad');
const qOldTablet = searchSettingsItems('数位屏画板');
check(qOldTablet.length > 0 && qOldTablet[0].item.id === 'input_drawing_stylus', 't22_search_old_tablet', 'finds drawing_stylus');
const qAoa = searchSettingsItems('AOA');
check(qAoa.length > 0 && qAoa.some((r) => r.item.id === 'connection_usb_aoa'), 't22_search_aoa', 'finds AOA');
const qRndis = searchSettingsItems('RNDIS');
check(qRndis.length > 0 && qRndis[0].item.id === 'connection_usb_rndis' && qRndis[0].expandAdvanced === true, 't22_search_rndis_adv', 'finds RNDIS and expands advanced');
const qHdr = searchSettingsItems('HDR');
check(qHdr.length > 0 && qHdr[0].item.id === 'display_hdr_color', 't22_search_hdr', 'finds HDR');
const qBlack = searchSettingsItems('黑屏');
check(qBlack.length > 0 && qBlack[0].item.id === 'diag_connection_health', 't22_search_black_screen', 'finds diagnostics for 黑屏');
const qLag = searchSettingsItems('卡顿');
check(qLag.length > 0 && qLag[0].item.id === 'diag_connection_health', 't22_search_lag', 'finds diagnostics for 卡顿');
const qNoAudio = searchSettingsItems('没声音');
check(qNoAudio.length > 0 && qNoAudio.some((r) => r.item.id === 'audio_output'), 't22_search_no_audio', 'finds audio for 没声音');
const qSmallText = searchSettingsItems('字太小');
check(qSmallText.length > 0 && qSmallText[0].item.id === 'display_resolution_scale', 't22_search_small_text', 'finds resolution/scale for 字太小');

// Metadata completeness
for (const res of qHdr) {
  check(res.item.path.length > 0 && res.item.scopeLabel.length > 0 && res.item.applyTimingLabel.length > 0 && res.item.permissionHint.length > 0, 't22_metadata_complete', 'path/scope/timing/permission');
}
const legacyUpdate = resolveLegacySettingsEntry('update_notice');
check(legacyUpdate !== undefined && legacyUpdate.path === '通用 → 更新', 't22_legacy_update_route', 'update_notice -> 通用 → 更新');

// 6. T30: Streamlined Full-Screen HUD & Mandatory Safety Badges
checkEq(
  ['返回', '工作模式', '旋转', '悬浮键盘', '更多'],
  DEFAULT_HUD_PRIMARY_ACTIONS.map((id) => findHudActionSpec(id).label),
  't30_default_five_actions'
);
const floatKbdSpec = findHudActionSpec(HudActionId.FLOATING_KEYBOARD);
check(floatKbdSpec.keepsVideo === true && floatKbdSpec.switchesToNonVideoMode === false, 't30_floating_kbd_keeps_video', 'floating keyboard keeps video');
check(HUD_SWITCH_TO_KEYBOARD_TRACKPAD_SPEC.keepsVideo === false && HUD_SWITCH_TO_KEYBOARD_TRACKPAD_SPEC.switchesToNonVideoMode === true, 't30_kbd_mode_no_video', 'keyboard_trackpad is non-video');
check(findHudActionSpec(HudActionId.BACK).disconnectsSession === false, 't30_back_no_disconnect', 'back != disconnect');
check(findHudActionSpec(HudActionId.DISCONNECT).disconnectsSession === true, 't30_disconnect_ends_session', 'disconnect ends session');

const hudCtrl = new HudConfigController();
hudCtrl.setPrimaryActions([HudActionId.BACK, HudActionId.AUDIO_OUTPUT, HudActionId.PERF_OVERLAY]);
const customized = hudCtrl.getPrimaryActions();
check(customized.indexOf(HudActionId.MORE) >= 0, 't30_more_always_retained', 'MORE always reachable');
const hudBar = hudCtrl.resolveBar({
  micActive: true,
  micMuted: false,
  inputShareActive: true,
  penActive: true,
  palmRejectionEnabled: false,
  faultPresent: true,
  faultMessage: '连接波动'
});
const badgeIds = hudBar.mandatoryBadges.map((b) => b.id);
check(badgeIds.indexOf('stop_input_share') >= 0, 't30_badge_stop_control', '停止控制 always visible');
check(hudBar.mandatoryBadges.find((b) => b.id === 'stop_input_share').label === '停止控制', 't30_badge_stop_label', 'exact 停止控制 label');
check(badgeIds.indexOf('mic_status') >= 0, 't30_badge_mic', 'mic always visible');
check(badgeIds.indexOf('palm_rejection_quick') >= 0, 't30_badge_palm', 'palm rejection quick entry');
check(badgeIds.indexOf('fault_retry') >= 0, 't30_badge_fault_retry', 'fault retry direct entry');
check(hudBar.mandatoryBadges.every((b) => b.mandatory === true), 't30_all_mandatory', 'mandatory flag true');

const hudRound = HudConfigController.deserialize(hudCtrl.serialize());
checkEq(hudCtrl.getPrimaryActions(), hudRound.getPrimaryActions(), 't30_hud_serialize_rt');
hudRound.resetDefaults();
checkEq(DEFAULT_HUD_PRIMARY_ACTIONS, hudRound.getPrimaryActions(), 't30_hud_reset_defaults');

// 7. T33/T34: Reduced Motion & Extreme Layout Helpers
checkEq('未命名设备', clampDisplayTitle('   ', 10), 't34_empty_title');
checkEq('短名称', clampDisplayTitle('短名称', 10), 't34_short_unchanged');
checkEq('超长设备名称测试…', clampDisplayTitle('超长设备名称测试超过限制长度', 9), 't34_clamp_cjk');
checkEq('…', clampDisplayTitle('ABCDEF', 1), 't34_clamp_one');
checkEq('', clampDisplayTitle('ABCDEF', 0), 't34_clamp_zero');
checkEq('A\uD83D\uDE00…', clampDisplayTitle('A\uD83D\uDE00BC', 3), 't34_clamp_surrogate_pair');

check(shouldAnimate(false, false) === true, 't33_normal_animates', 'normal animates');
check(shouldAnimate(true, false) === false, 't33_reduced_no_anim', 'reduced motion skips anim');
check(shouldAnimate(false, true) === false, 't33_emergency_no_anim', 'high freq/emergency instant');
check(shouldAnimate(true, true) === false, 't33_both_no_anim', 'both instant');
checkEq(0, resolveAnimationDurationMs(true, false, 240), 't33_duration_zero_reduced');
checkEq(0, resolveAnimationDurationMs(false, true, 240), 't33_duration_zero_emergency');
checkEq(240, resolveAnimationDurationMs(false, false, 240), 't33_duration_normal');

if (failures > 0) {
  log('FAILED: ' + failures + ' assertion(s) failed (' + passed + ' passed)');
  if (typeof quit === 'function') quit(1);
  if (typeof process !== 'undefined') process.exit(1);
}
log('PASS: all ' + passed + ' MobileWorkspaceModel ArkTS assertions passed');
"""


def verify_tablet_settings_navigation() -> None:
    # JS logic tests cannot detect an ArkUI @Builder capturing a value on first render.
    src = re.sub(r"//[^\n]*", "", SETTINGS_VIEW_ETS.read_text(encoding="utf-8"))
    if not re.search(r"@State\s+private\s+activeGroup\s*:", src):
        raise AssertionError("Tablet settings selection must be reactive")
    pane = re.search(
        r"^([ \t]*)Scroll\(\s*this\.tabletPaneScroller\s*\)\s*\{(.*?)^\1\}",
        src, re.MULTILINE | re.DOTALL,
    )
    if not pane:
        raise AssertionError("Tablet settings pane not found")
    content = pane.group(2)
    if re.search(r"this\.\w+\s*\(\s*this\.activeGroup\s*[,)]", content):
        raise AssertionError("Tablet pane must read this.activeGroup directly, not pass it by value to a @Builder")
    for group, body in (
        ("CONNECTION", "connection"),
        ("DISPLAY", "display"),
        ("INPUT", "input"),
        ("AUDIO_COLLAB", "audioCollab"),
        ("SYSTEM_DIAG", "systemDiag"),
    ):
        branch = (
            rf"if\s*\(\s*this\.activeGroup\s*===\s*SettingsGroupId\.{group}\s*\)"
            rf"\s*{{\s*this\.{body}GroupBody\(\)"
        )
        if not re.search(branch, content):
            raise AssertionError(f"Missing reactive tablet settings branch for {group}")
    if not re.search(r"else\s*\{\s*this\.generalGroupBody\(\)", content):
        raise AssertionError("Tablet settings must return to General")
    print("PASS [settings] All six tablet groups render from activeGroup")


def verify_static_hygiene() -> None:
    model_src = MODEL_ETS.read_text(encoding="utf-8")

    # Zero platform imports
    if "@kit." in model_src or "@ohos." in model_src:
        raise AssertionError("MobileWorkspaceModel.ets must not import HarmonyOS platform modules")

    # Strict ArkTS: zero any / unknown / Record<string, unknown>
    bad_types = re.findall(r":\s*(?:any|unknown)\b|Record<string,\s*(?:any|unknown)>", model_src)
    if bad_types:
        raise AssertionError(f"MobileWorkspaceModel.ets contains forbidden types: {bad_types}")

    # Zero emoji icons across inspected ArkTS files
    emoji_hits: list[str] = []
    for path in (MODEL_ETS, UI_MODELS_ETS, MODE_GRID_ETS, HOME_VIEW_ETS, SETTINGS_VIEW_ETS, DISPLAY_HUD_ETS):
        emoji_hits.extend(check_no_emoji(path))
    if emoji_hits:
        raise AssertionError(f"Forbidden emoji/Unicode icon glyphs found: {emoji_hits}")

    # HarmonyOS-supported 4 mode names in ModeGridView.ets & UiModels.ets (input_share removed after H1 EP0 STALL)
    mode_grid_src = MODE_GRID_ETS.read_text(encoding="utf-8")
    ui_models_src = UI_MODELS_ETS.read_text(encoding="utf-8")
    hud_src = DISPLAY_HUD_ETS.read_text(encoding="utf-8")

    for old_name in ("无线触控板", "数位屏画板"):
        if old_name in mode_grid_src:
            raise AssertionError(f"ModeGridView.ets still contains old user-facing mode name '{old_name}'")

    # Ensure UiModels.ets WORK_MODE_CATALOG uses unified names and excludes input_share on HarmonyOS
    catalog_match = re.search(
        r"export const WORK_MODE_CATALOG:\s*Array<WorkModeItem>\s*=\s*\[(.*?)\];",
        ui_models_src,
        re.DOTALL,
    )
    if not catalog_match:
        raise AssertionError("WORK_MODE_CATALOG not found in UiModels.ets")
    catalog_body = catalog_match.group(1)
    for old_name in ("无线触控板", "数位屏画板"):
        if old_name in catalog_body:
            raise AssertionError(f"UiModels.ets WORK_MODE_CATALOG still contains old name '{old_name}'")
    for title in ("扩展副屏", "镜像主屏", "数位板", "键盘与触控板"):
        if f"title: '{title}'" not in catalog_body:
            raise AssertionError(f"UiModels.ets WORK_MODE_CATALOG missing unified mode title '{title}'")
        if f"title: '{title}'" not in mode_grid_src:
            raise AssertionError(f"ModeGridView.ets MODE_COVERS missing unified mode title '{title}'")
    for removed in ("键鼠共享", "input_share"):
        if removed in catalog_body:
            raise AssertionError(f"UiModels.ets WORK_MODE_CATALOG must not expose '{removed}' on HarmonyOS")
        if removed in mode_grid_src:
            raise AssertionError(f"ModeGridView.ets must not expose '{removed}' on HarmonyOS")
    if "currentWorkMode === 5" in mode_grid_src:
        raise AssertionError("ModeGridView.ets must not contain currentWorkMode === 5 branch")

    # Legacy aliases preserved in UiModels.ets
    if "LEGACY_WORK_MODE_SEARCH_ALIASES" not in ui_models_src:
        raise AssertionError("UiModels.ets must preserve LEGACY_WORK_MODE_SEARCH_ALIASES")
    for alias in ("无线触控板", "数位屏画板"):
        if f"'{alias}'" not in ui_models_src:
            raise AssertionError(f"UiModels.ets missing legacy alias '{alias}'")

    # DisplayHudOverlay must not shorten mode label to '键鼠'
    if "Text('键鼠')" in hud_src:
        raise AssertionError("DisplayHudOverlay.ets must not use shortened label Text('键鼠')")

    # B5-05: DisplayHudOverlay must read dynamic toggle state directly inside reactive
    # builders instead of passing dynamic primitives by value to moreDrawerRow().
    hud_no_comments = re.sub(r"//[^\n]*", "", hud_src)
    drawer_match = re.search(
        r"private\s+moreControlsDrawer\s*\(\s*\)\s*\{(.*?)\n  \}",
        hud_no_comments,
        re.DOTALL,
    )
    if not drawer_match:
        raise AssertionError("DisplayHudOverlay.ets moreControlsDrawer() not found")
    drawer_body = drawer_match.group(1)
    for call_match in re.finditer(r"this\.moreDrawerRow\s*\((.*?)\)", drawer_body, re.DOTALL):
        args_text = call_match.group(1)
        if re.search(r"\bthis\.(?:streamQualityPreset|penOnlyMode|audioPlaybackEnabled|micMuted|showFps)\b", args_text):
            raise AssertionError(
                "DisplayHudOverlay.ets moreDrawerRow() must not capture dynamic toggle state by value: "
                + args_text.strip()
            )
    for helper in (
        "qualityDrawerRow",
        "palmRejectionDrawerRow",
        "audioOutputDrawerRow",
        "micMuteDrawerRow",
        "perfOverlayDrawerRow",
    ):
        if f"this.{helper}()" not in drawer_body:
            raise AssertionError(f"DisplayHudOverlay.ets moreControlsDrawer() missing reactive row {helper}()")

    # B7A-03: DisplayHudOverlay must wire USER_REDUCE_MOTION_STORAGE_KEY alongside system reduceMotion.
    if "USER_REDUCE_MOTION_STORAGE_KEY" not in hud_no_comments:
        raise AssertionError("DisplayHudOverlay.ets missing USER_REDUCE_MOTION_STORAGE_KEY binding")
    if not re.search(r"@StorageProp\(USER_REDUCE_MOTION_STORAGE_KEY\)\s+private\s+userReduceMotion\s*:", hud_no_comments):
        raise AssertionError("DisplayHudOverlay.ets missing @StorageProp(USER_REDUCE_MOTION_STORAGE_KEY) userReduceMotion")
    if "private effectiveReduceMotion(): boolean" not in hud_no_comments:
        raise AssertionError("DisplayHudOverlay.ets missing effectiveReduceMotion() helper")
    if "this.reduceMotion || this.userReduceMotion" not in hud_no_comments:
        raise AssertionError("DisplayHudOverlay.ets effectiveReduceMotion() must combine reduceMotion and userReduceMotion")
    if re.search(r"\bthis\.reduceMotion\b(?!\s*\|\|)", hud_no_comments):
        raise AssertionError("DisplayHudOverlay.ets must use this.effectiveReduceMotion() everywhere instead of raw this.reduceMotion")

    # B7A-04: Zero raw Unicode '●' status dot icons across all HarmonyOS ArkTS source files.
    bullet_hits: list[str] = []
    for ets_file in sorted(ETS_ROOT.rglob("*.ets")):
        for line_no, line in enumerate(ets_file.read_text(encoding="utf-8").splitlines(), 1):
            if "●" in line:
                bullet_hits.append(f"{ets_file.relative_to(ETS_ROOT)}:{line_no}: {line.strip()}")
    if bullet_hits:
        raise AssertionError(f"Raw Unicode '●' status dots remain in ArkTS sources: {bullet_hits}")

    diag_view_src = (ETS_ROOT / "components" / "DiagnosticsView.ets").read_text(encoding="utf-8")
    if "this.healthDotColor()" not in diag_view_src or ".borderRadius(999)" not in diag_view_src:
        raise AssertionError("DiagnosticsView.ets must render a native circular indicator dot via healthDotColor()")
    settings_view_src = SETTINGS_VIEW_ETS.read_text(encoding="utf-8")
    if "this.diagHeadlineDotColor()" not in settings_view_src or ".borderRadius(999)" not in settings_view_src:
        raise AssertionError("SettingsView.ets must render a native circular indicator dot via diagHeadlineDotColor()")

    # B5-10: Secondary ArkUI V1 @Builder value-capture & stale ForEach key regressions.
    home_no_comments = re.sub(r"//[^\n]*", "", HOME_VIEW_ETS.read_text(encoding="utf-8"))
    tablet_no_comments = re.sub(r"//[^\n]*", "", (ETS_ROOT / "components" / "DrawingTabletView.ets").read_text(encoding="utf-8"))
    mode_grid_no_comments = re.sub(r"//[^\n]*", "", mode_grid_src)

    merged_chip_sig = re.search(r"private\s+mergedModeChip\s*\(([^)]*)\)", home_no_comments)
    if not merged_chip_sig:
        raise AssertionError("HomeView.ets mergedModeChip() not found")
    for frozen_param in ("index", "total", "rememberedMode"):
        if re.search(rf"\b{frozen_param}\b", merged_chip_sig.group(1)):
            raise AssertionError(
                f"HomeView.ets mergedModeChip() must not capture dynamic '{frozen_param}' by value"
            )
    picker_sig = re.search(r"private\s+optionPickerOverlay\s*\(([^)]*)\)", home_no_comments)
    if not picker_sig or picker_sig.group(1).strip() != "":
        raise AssertionError("HomeView.ets optionPickerOverlay() must take no parameters and read this.pickerCard directly")
    hero_key_fn = re.search(r"private\s+heroCardRenderKey\s*\([^)]*\)\s*:\s*string\s*\{.*?\n  \}", home_no_comments, re.DOTALL)
    if not hero_key_fn:
        raise AssertionError("HomeView.ets heroCardRenderKey() not found")
    for required_key_state in (
        "this.disconnected",
        "this.userDisconnected",
        "this.lanSessionActive",
        "this.hostSupportsMirrorDisplay",
        "this.hostSupportsStylusPen",
        "this.isPhone",
        "this.lastModeForCard(card)",
        "this.resolvedModeOrder().join(',')",
    ):
        if required_key_state not in hero_key_fn.group(0):
            raise AssertionError(f"HomeView.ets heroCardRenderKey() missing reactive state {required_key_state}")
    if "this.modeChipRenderKey(card, entryId)" not in home_no_comments or "this.modeRowRenderKey(card, row, rowIndex)" not in home_no_comments:
        raise AssertionError("HomeView.ets must use reactive modeChipRenderKey() and modeRowRenderKey() in ForEach")

    plus_icon_sig = re.search(r"private\s+plusIcon\s*\(([^)]*)\)", tablet_no_comments)
    if not plus_icon_sig or plus_icon_sig.group(1).strip() != "":
        raise AssertionError("DrawingTabletView.ets plusIcon() must take no dynamic color parameter")
    if "this.expressKeyRenderKey(slot, index)" not in tablet_no_comments:
        raise AssertionError("DrawingTabletView.ets must use expressKeyRenderKey(slot, index) in ForEach")
    key_fn = re.search(r"private\s+expressKeyRenderKey\s*\([^)]*\)\s*:\s*string\s*\{.*?\n  \}", tablet_no_comments, re.DOTALL)
    if not key_fn or "slot.winOverride.hidUsage" not in key_fn.group(0) or "this.isMacHost()" not in key_fn.group(0):
        raise AssertionError("DrawingTabletView.ets expressKeyRenderKey() must include winOverride fields and isMacHost()")

    for builder_name, forbidden_params in (
        ("reorderControlsRow", ("index", "total", "compactStyle")),
        ("modeGridCard", ("index", "total")),
        ("modeListCard", ("index", "total")),
    ):
        bsig = re.search(rf"private\s+{builder_name}\s*\(([^)]*)\)", mode_grid_no_comments)
        if not bsig:
            raise AssertionError(f"ModeGridView.ets {builder_name}() not found")
        for fp in forbidden_params:
            if re.search(rf"\b{fp}\b", bsig.group(1)):
                raise AssertionError(
                    f"ModeGridView.ets {builder_name}() must not capture dynamic '{fp}' by value"
                )
    if "this.modeItemRenderKey('list', spec)" not in mode_grid_no_comments or "this.modeItemRenderKey('grid', spec)" not in mode_grid_no_comments:
        raise AssertionError("ModeGridView.ets must use modeItemRenderKey() for list and grid ForEach keys")
    if "this.modeRowRenderKey(row, rowIndex)" not in mode_grid_no_comments:
        raise AssertionError("ModeGridView.ets must use modeRowRenderKey() for grid row ForEach keys")

    print("PASS [hygiene] Zero platform imports, zero any/unknown, zero emojis/bullets, 4 HarmonyOS modes (no input_share), HUD & B5-10 reactivity, and userReduceMotion verified")


def main() -> int:
    verify_tablet_settings_navigation()
    verify_static_hygiene()
    engine = find_js_engine()
    js_model = transpile_ets_to_js(MODEL_ETS.read_text(encoding="utf-8"))
    with tempfile.NamedTemporaryFile("w", suffix=".js", encoding="utf-8", delete=False) as tf:
        tf.write(js_model + "\n" + JS_TESTS)
        tmp_path = tf.name
    try:
        proc = subprocess.run(engine + [tmp_path], capture_output=True, text=True, check=False)
        if proc.stdout:
            print(proc.stdout.rstrip())
        if proc.stderr:
            print(proc.stderr.rstrip(), file=sys.stderr)
        return proc.returncode
    finally:
        try:
            os.unlink(tmp_path)
        except OSError:
            pass


if __name__ == "__main__":
    raise SystemExit(main())
