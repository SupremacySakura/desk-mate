//! Phase 3B integration tests for `deskmate-mobile-core`.
//!
//! Ports core assertions from Android and HarmonyOS suites:
//! - `mini_json` strict RFC 8259 / depth / size / integer validation
//! - `MobileWorkspaceModelTest` & `run_mobile_workspace_arkts_test.py`
//! - `TouchBarCustomScenesTest`
//! - `DrawingTabletLogicTest` (ExpressKeys)
//! - `VibeCodingLogicTest` (non-PTT) & `run_vibe_coding_arkts_test.py` (v1 -> v2 migration)
//! - `ConnectionDiagnosticsTest` & `Step3aParityTest` (health evaluation)

use deskmate_mobile_core::connection_diagnostics::{
    build_diagnostic_summary, classify_client_connection_fault, evaluate_connection_health,
    DiagnosticSignals, FaultKind, HealthInput,
};
use deskmate_mobile_core::mini_json::{self, JsonValue, MAX_JSON_DEPTH, MAX_JSON_LENGTH};
use deskmate_mobile_core::mobile_workspace::{
    self, clamp_display_title, clamp_display_title_or_fallback, default_mode_order, find_work_mode,
    has_readable_icon_label, is_forbidden_short_label, recommended_first_launch_mode,
    resolve_animation_duration_ms, resolve_legacy_settings_redirect,
    resolve_work_mode_by_name_or_alias, search_settings, search_work_modes, should_animate,
    visible_work_modes, work_mode_direction_subtitle, work_mode_title, work_modes,
    HomeDisplayState, HomeStateController, HostRecord, HudActionId, HudBarModel, HudCapabilities,
    HudSafetyBadge, HudSafetyState, LastSuccessfulModeTracker, ModeOrderController, SettingsGroup,
    SettingsOrigin, SettingsReturnTracker, VibeCodingSession, VibePttState, ENTRY_VIBE_CODING,
    MODE_DRAWING_TABLET, MODE_EXTEND_DISPLAY, MODE_INPUT_SHARE, MODE_KEYBOARD_TRACKPAD,
    MODE_MIRROR_DISPLAY,
};
use deskmate_mobile_core::tablet_express_keys::{
    self, apply_action_type_change, create_blank_profile_in_config,
    create_default_config as ek_default, delete_custom_profile_in_config,
    duplicate_profile_in_config, effective_tap_hid_usage, effective_tap_mod_mask,
    effective_tap_use_primary_mod, format_shortcut, get_active_profile, key_short_label,
    materialize_win_override_if_needed, parse_config_json as ek_parse, rename_profile_in_config,
    resolve_effective_tap, resolve_hold_usage, restore_all_built_in_profiles,
    restore_single_built_in_profile, serialize_config as ek_serialize, ACTION_KEY_HOLD,
    ACTION_KEY_TAP, HID_KEY_LBRACKET, HID_KEY_LCTRL, HID_KEY_LMETA, HID_KEY_LSHIFT, HID_KEY_SPACE,
    HID_KEY_Y, HID_KEY_Z, HID_MOD_CTRL, HID_MOD_META, HID_MOD_SHIFT, MAX_PROFILES,
    MAX_SLOTS as EK_MAX_SLOTS, MIN_SLOTS as EK_MIN_SLOTS, SCHEMA_VERSION as EK_SCHEMA,
};
use deskmate_mobile_core::touch_bar_scenes::{
    self, add_slot_to_scene, bind_app_id_to_scene, create_built_in_scene, create_custom_scene,
    create_default_config as tb_default, delete_scene, duplicate_scene, find_scene_by_id,
    format_slot_hint, move_slot_in_scene, parse_config_json as tb_parse, parse_recent_apps_json,
    record_recent_app, remove_slot_from_scene, reset_built_in_scene, resolve_modifier_for_host,
    resolve_shortcut_for_host, serialize_config as tb_serialize, serialize_recent_apps,
    truncate_utf8_bytes, TouchBarSceneMatcher, TouchBarSlot, WinOverride as TbWinOverride,
    ACCENT_AMBER, ACCENT_COBALT, ACCENT_EMERALD, ACCENT_NEUTRAL, ACCENT_VIOLET,
    ACTION_MODIFIER_HOLD, MATCH_SOURCE_APP_ID, MATCH_SOURCE_CATEGORY, MATCH_SOURCE_PINNED,
    MAX_LABEL_LEN, MAX_RECENT_APPS, MAX_SCENES, MAX_SCENE_NAME_LEN, MAX_SLOTS as TB_MAX_SLOTS,
    MAX_TEXT_SNIPPET_UTF8_BYTES, MIN_SLOTS as TB_MIN_SLOTS, SCENE_ID_BROWSER, SCENE_ID_GENERAL,
    SCENE_ID_IDE, SCENE_ID_MEDIA_EDIT, TB_ACTION_SWITCH_INPUT_METHOD, TB_ACTION_TRIGGER_SCREENSHOT,
};
use deskmate_mobile_core::vibe_coding::{
    self, clamp_auto_send_delay_ms, clamp_repeat_count, clamp_tail_hold_ms,
    map_foreground_app_to_profile_id, parse_settings, prompt_validation_error,
    resolve_effective_hotkey, resolve_profile_for_app, serialize_settings,
    should_lock_vibe_trackpad, should_restore_vibe_mic_standby, should_use_phone_mic,
    utf8_byte_length, validate_prompt_text, ActionType, HotkeyConfig, KeyComboEmitter, KeyEvent,
    MicReadDecision, MicReadExitReason, MicReadLoopPolicy, PhoneActionDrawerState,
    ProfileAutoSwitcher, PromptValidationResult, PttState, ScrollRailTracker, TriggerMode,
    VibeSettings, CUSTOM_KEY_OPTIONS, HID_C, HID_F13, HID_F20, HID_FN, HID_H, HID_P, HID_RALT,
    HID_SPACE, MAX_AUTO_SEND_DELAY_MS, MAX_CONSECUTIVE_ZERO_READS, MAX_PROMPT_UTF8_BYTES,
    MAX_TAIL_HOLD_MS, MIN_AUTO_SEND_DELAY_MS, MIN_TAIL_HOLD_MS, MOD_ALT, MOD_CTRL, MOD_META,
    MOD_SHIFT, PRESET_CLAUDE_VOICE, PRESET_CUSTOM, PRESET_DOUBAO, PRESET_MACOS_DICTATION,
    PRESET_TYPELESS, PRESET_WIN_VOICE, PROFILE_CLI, PROFILE_IDE, PROFILE_SHELL,
    SCHEMA_VERSION as VIBE_SCHEMA, SLOTS_PER_PROFILE, TP_KIND_CANCEL, TP_KIND_DOWN, TP_KIND_MOVE,
    TP_KIND_UP, ZERO_READ_BACKOFF_MS,
};

// =========================================================================
// mini_json
// =========================================================================

#[test]
fn mini_json_enforces_rfc8259_depth_size_and_strict_ints() {
    // Depth exactly MAX_JSON_DEPTH succeeds; MAX_JSON_DEPTH + 1 fails.
    let ok_deep = format!(
        "{}1{}",
        "[".repeat(MAX_JSON_DEPTH),
        "]".repeat(MAX_JSON_DEPTH)
    );
    assert!(mini_json::parse(&ok_deep).is_ok());

    let too_deep = format!(
        "{}1{}",
        "[".repeat(MAX_JSON_DEPTH + 1),
        "]".repeat(MAX_JSON_DEPTH + 1)
    );
    assert_eq!(
        mini_json::parse(&too_deep),
        Err(mini_json::JsonError::MaxDepthExceeded)
    );

    // Oversized input (> 256 KiB) rejected.
    let huge = format!("\"{}\"", "a".repeat(MAX_JSON_LENGTH));
    assert_eq!(mini_json::parse(&huge), Err(mini_json::JsonError::TooLong));

    // Strict integer validation rejects 1.5, 1.0, and overflow.
    assert_eq!(mini_json::parse("42").unwrap().as_strict_i32(), Some(42));
    assert_eq!(mini_json::parse("1.5").unwrap().as_strict_i32(), None);
    assert_eq!(mini_json::parse("1.0").unwrap().as_strict_i32(), None);
    assert_eq!(mini_json::parse("1e2").unwrap().as_strict_i32(), None);
    assert_eq!(
        mini_json::parse("4294967297").unwrap().as_strict_i32(),
        None
    );

    // Unicode surrogate pair decoded correctly; lone surrogate and \u+041 rejected.
    assert_eq!(
        mini_json::parse("\"\\uD83D\\uDE80\"").unwrap(),
        JsonValue::String("🚀".to_owned())
    );
    assert!(mini_json::parse("\"\\uD83D\"").is_err());
    assert!(mini_json::parse("\"\\u+041\"").is_err());

    // Rejects trailing commas, trailing garbage, leading zero, raw control char.
    assert!(mini_json::parse("[1,]").is_err());
    assert!(mini_json::parse("{\"a\":1,}").is_err());
    assert!(mini_json::parse("{} extra").is_err());
    assert!(mini_json::parse("01").is_err());
    assert!(mini_json::parse("\"a\nb\"").is_err());
}

// =========================================================================
// mobile_workspace (T21, T31, T17, T16, T22, T30, T33/T34)
// =========================================================================

#[test]
fn workspace_t21_work_modes_and_forbidden_labels() {
    let all = work_modes();
    assert_eq!(all.len(), 5);
    assert_eq!(find_work_mode(MODE_EXTEND_DISPLAY).unwrap().wire_mode, 1);
    assert_eq!(find_work_mode(MODE_MIRROR_DISPLAY).unwrap().wire_mode, 3);
    assert_eq!(find_work_mode(MODE_INPUT_SHARE).unwrap().wire_mode, 5);
    assert_eq!(find_work_mode(MODE_DRAWING_TABLET).unwrap().wire_mode, 4);
    assert_eq!(find_work_mode(MODE_KEYBOARD_TRACKPAD).unwrap().wire_mode, 2);

    assert_eq!(work_mode_title(MODE_EXTEND_DISPLAY), "扩展副屏");
    assert_eq!(
        work_mode_direction_subtitle(MODE_EXTEND_DISPLAY),
        "把平板变成电脑的第二块屏幕"
    );
    assert_eq!(work_mode_title(MODE_MIRROR_DISPLAY), "镜像主屏");
    assert_eq!(work_mode_title(MODE_INPUT_SHARE), "键鼠共享");
    assert_eq!(work_mode_title(MODE_DRAWING_TABLET), "数位板");
    assert_eq!(work_mode_title(MODE_KEYBOARD_TRACKPAD), "键盘与触控板");
    assert!(
        find_work_mode(MODE_INPUT_SHARE)
            .unwrap()
            .requires_independent_consent
    );

    for m in all {
        assert!(!m.is_sixth_work_mode);
        assert!(!is_forbidden_short_label(m.title));
    }
    assert!(is_forbidden_short_label("键鼠"));
    assert!(is_forbidden_short_label("无线触控板"));
    assert!(is_forbidden_short_label("数位屏画板"));
    assert!(resolve_work_mode_by_name_or_alias("键鼠").is_none());

    // Legacy search aliases still resolve/search properly.
    assert_eq!(
        resolve_work_mode_by_name_or_alias("无线触控板").unwrap().id,
        MODE_KEYBOARD_TRACKPAD
    );
    assert_eq!(
        resolve_work_mode_by_name_or_alias("数位屏画板").unwrap().id,
        MODE_DRAWING_TABLET
    );
    assert_eq!(
        search_work_modes("无线触控板", true)[0].id,
        MODE_KEYBOARD_TRACKPAD
    );
    assert_eq!(
        search_work_modes("数位屏画板", false)[0].id,
        MODE_DRAWING_TABLET
    );
    assert!(search_work_modes("数位屏画板", true).is_empty());

    let phone_modes = visible_work_modes(true);
    assert_eq!(phone_modes.len(), 4);
    assert!(phone_modes.iter().all(|m| m.id != MODE_DRAWING_TABLET));
    assert_eq!(visible_work_modes(false).len(), 5);
}

#[test]
fn workspace_t31_vibe_coding_quick_entry() {
    let mut session = VibeCodingSession::new(true);
    let phone_launch = session.open_entry(true);
    assert!(!phone_launch.is_sixth_work_mode);
    assert_eq!(phone_launch.target_work_mode_id, MODE_KEYBOARD_TRACKPAD);
    assert_eq!(phone_launch.orientation_layout, "portrait_single_hand");
    assert!(!phone_launch.auto_started_recording);
    assert!(!phone_launch.auto_sent_message);
    assert!(phone_launch.voice_available);
    assert_eq!(phone_launch.voice_notice, "");

    assert!(session.start_hold());
    assert_eq!(session.ptt_state(), VibePttState::Holding);
    assert!(session.is_active_mic_uplink());
    assert!(!session.is_mic_route_restored());
    assert!(session.lock_recording());
    assert_eq!(session.ptt_state(), VibePttState::Locked);
    session.complete_recording(true);
    assert_eq!(session.ptt_state(), VibePttState::Completed);
    assert!(session.is_pending_send());
    assert!(session.is_mic_route_restored());

    assert!(session.start_hold());
    session.cancel_hold();
    assert_eq!(session.ptt_state(), VibePttState::Cancelled);
    assert!(!session.is_pending_send());
    assert!(session.is_mic_route_restored());

    assert!(session.start_hold());
    assert!(session.lock_recording());
    session.on_disconnect();
    assert_eq!(session.ptt_state(), VibePttState::Idle);
    assert!(session.is_mic_route_restored());

    let tablet_restart = session.restore_layout_after_restart(false);
    assert_eq!(tablet_restart.orientation_layout, "landscape_dual_pane");
    assert_eq!(session.ptt_state(), VibePttState::Idle);
    assert!(!session.is_pending_send());

    session.set_mic_available(false);
    let no_mic = session.open_entry(true);
    assert!(!no_mic.voice_available);
    assert!(no_mic.hotkeys_usable);
    assert!(no_mic.macros_usable);
    assert!(no_mic.voice_notice.contains("语音"));
    assert!(!session.start_hold());
}

#[test]
fn workspace_t17_mode_order_json_and_android_legacy_v1() {
    let mut tablet = ModeOrderController::new(false);
    assert_eq!(
        default_mode_order(false),
        &[
            MODE_EXTEND_DISPLAY,
            MODE_MIRROR_DISPLAY,
            MODE_INPUT_SHARE,
            MODE_DRAWING_TABLET,
            MODE_KEYBOARD_TRACKPAD
        ]
    );
    assert_eq!(recommended_first_launch_mode(false), MODE_EXTEND_DISPLAY);
    assert_eq!(recommended_first_launch_mode(true), "");

    assert!(tablet.reorder(4, 0));
    assert!(tablet.is_user_customized());
    for _ in 0..20 {
        tablet.record_usage(MODE_MIRROR_DISPLAY);
    }
    assert_eq!(tablet.ordered_ids()[0], MODE_KEYBOARD_TRACKPAD);
    assert_eq!(tablet.usage_count(MODE_MIRROR_DISPLAY), 20);

    let entries = tablet.entries(Some(&[MODE_EXTEND_DISPLAY, MODE_KEYBOARD_TRACKPAD]));
    assert_eq!(entries[4].id, MODE_DRAWING_TABLET);
    assert!(!entries[4].available);

    // Unified JSON round-trip.
    tablet.set_grid_layout(false);
    let json = tablet.serialize();
    assert!(json.starts_with('{'));
    let mut restored = ModeOrderController::new(false);
    restored.restore(&json, false);
    assert_eq!(restored.ordered_ids(), tablet.ordered_ids());
    assert!(restored.is_user_customized());
    assert!(!restored.is_grid_layout());

    // Form-factor mismatch falls back to target form-factor default.
    let mut mismatched = ModeOrderController::new(true);
    mismatched.restore(&json, true);
    assert_eq!(
        mismatched.ordered_ids(),
        &default_mode_order(true)
            .iter()
            .map(|&s| s.to_owned())
            .collect::<Vec<_>>()
    );
    assert!(!mismatched.is_user_customized());

    // Backward-compatible Android v1|custom=...|grid=...|... format.
    let mut legacy = ModeOrderController::new(true);
    legacy.restore(
        "v1|custom=1|grid=0|bogus_id,drawing_tablet,extend_display,vibe_coding",
        true,
    );
    assert_eq!(
        legacy.ordered_ids(),
        &[
            MODE_EXTEND_DISPLAY.to_owned(),
            ENTRY_VIBE_CODING.to_owned(),
            MODE_KEYBOARD_TRACKPAD.to_owned(),
            MODE_MIRROR_DISPLAY.to_owned(),
            MODE_INPUT_SHARE.to_owned(),
        ]
    );
    assert!(legacy.is_user_customized());
    assert!(!legacy.is_grid_layout());

    // Malformed JSON falls back cleanly.
    let mut broken = ModeOrderController::new(true);
    broken.restore("{not json", true);
    assert!(!broken.is_user_customized());
    assert_eq!(broken.ordered_ids()[0], MODE_KEYBOARD_TRACKPAD);

    tablet.reset_to_default(false);
    assert!(!tablet.is_user_customized());
    assert_eq!(tablet.ordered_ids()[0], MODE_EXTEND_DISPLAY);

    let mut tracker = LastSuccessfulModeTracker::new();
    tracker.record_attempt_result("host-a", MODE_EXTEND_DISPLAY, true);
    tracker.record_attempt_result("host-a", MODE_MIRROR_DISPLAY, false);
    assert_eq!(tracker.get_last_success("host-a"), MODE_EXTEND_DISPLAY);
}

#[test]
fn workspace_t16_home_states_and_settings_return_generation_guard() {
    let mut home = HomeStateController::new();
    home.set_selected_target_id("pending-mac");

    home.update_hosts(Vec::new(), "");
    let empty = home.snapshot();
    assert_eq!(empty.display_state, HomeDisplayState::NoHostFound);
    assert!(
        empty.show_install_entry
            && empty.show_usb_hint
            && empty.show_qr_scan
            && empty.show_manual_add
    );

    home.update_hosts(
        vec![
            HostRecord::new(
                "other-pc",
                "Office PC",
                "windows",
                "lan",
                true,
                false,
                false,
                100,
            ),
            HostRecord::new(
                "pending-mac",
                "Studio Mac",
                "macos",
                "lan",
                true,
                false,
                false,
                200,
            ),
        ],
        "",
    );
    let unpaired = home.snapshot();
    assert_eq!(unpaired.display_state, HomeDisplayState::DiscoveredUnpaired);
    assert_eq!(unpaired.pinned_host.as_ref().unwrap().id, "pending-mac");

    let mac_a = HostRecord::new(
        "mac-1",
        "MacBook Pro",
        "macos",
        "usb",
        true,
        true,
        true,
        300,
    );
    let mac_b = HostRecord::new(
        "mac-2",
        "MacBook Pro",
        "macos",
        "lan",
        true,
        true,
        false,
        400,
    );
    let old_off = HostRecord::new(
        "win-old", "Old Win", "windows", "lan", false, true, false, 50,
    );

    home.update_hosts(vec![mac_a.clone()], "mac-1");
    let single = home.snapshot();
    assert_eq!(single.display_state, HomeDisplayState::SinglePairedHost);
    assert_eq!(single.continue_action_label, "继续扩展副屏");
    assert_eq!(single.taps_to_enter_mode_when_active, 1);
    assert!(home.launch_mode_in_one_tap("mac-1", MODE_MIRROR_DISPLAY));

    home.update_hosts(vec![mac_b, mac_a, old_off.clone()], "mac-1");
    let multi = home.snapshot();
    assert_eq!(multi.display_state, HomeDisplayState::MultiPairedHosts);
    assert_eq!(multi.pinned_host.as_ref().unwrap().id, "mac-1");
    assert_eq!(multi.other_hosts.len(), 1);
    assert_eq!(multi.offline_history.len(), 1);
    assert!(home.find_host_by_unique_name("MacBook Pro").is_none());
    assert_eq!(home.find_host_by_id("mac-2").unwrap().id, "mac-2");

    let prompt = home.request_switch_host("mac-2");
    assert!(prompt.requires_confirmation);
    assert!(prompt.impact_message.contains("MacBook Pro"));
    home.cancel_pending_switch();
    assert_eq!(home.active_host_id(), "mac-1");
    home.request_switch_host("mac-2");
    assert!(home.confirm_pending_switch());
    assert_eq!(home.active_host_id(), "mac-2");

    home.update_hosts(vec![old_off], "");
    assert_eq!(
        home.snapshot().display_state,
        HomeDisplayState::OfflineHistoryOnly
    );
    assert!(!home.can_control_host("win-old"));

    home.set_in_settings_from_mode(true);
    assert_eq!(
        home.snapshot().display_state,
        HomeDisplayState::InSettingsFromMode
    );

    let mut ret = SettingsReturnTracker::new();
    ret.record_entry(SettingsOrigin {
        origin_page: "DISPLAY".to_owned(),
        host_id: "mac-1".to_owned(),
        anchor_id: "resolution".to_owned(),
        mode_id: MODE_EXTEND_DISPLAY.to_owned(),
        entered_from_mode: true,
        session_generation: 7,
    });
    let exact = ret.resolve_return("mac-1", true, true, 7, "");
    assert!(exact.returned_to_origin);
    assert!(!exact.fell_back_to_home_card);
    assert_eq!(exact.target_page, "DISPLAY");
    assert_eq!(exact.target_anchor_id, "resolution");

    ret.record_entry(SettingsOrigin {
        origin_page: "DISPLAY".to_owned(),
        host_id: "mac-1".to_owned(),
        anchor_id: "resolution".to_owned(),
        mode_id: MODE_EXTEND_DISPLAY.to_owned(),
        entered_from_mode: true,
        session_generation: 7,
    });
    let stale_gen = ret.resolve_return("mac-1", true, true, 8, "");
    assert!(!stale_gen.returned_to_origin);
    assert!(stale_gen.fell_back_to_home_card);
    assert_eq!(stale_gen.target_page, "HOME");
    assert_eq!(stale_gen.target_host_id, "mac-1");

    ret.record_entry(SettingsOrigin {
        origin_page: "DISPLAY".to_owned(),
        host_id: "mac-1".to_owned(),
        anchor_id: "resolution".to_owned(),
        mode_id: MODE_EXTEND_DISPLAY.to_owned(),
        entered_from_mode: true,
        session_generation: 7,
    });
    let dead = ret.resolve_return("mac-1", true, false, 7, "连接已断开");
    assert!(dead.fell_back_to_home_card);
    assert_eq!(dead.explanation, "连接已断开");
}

#[test]
fn workspace_t22_settings_groups_search_and_legacy_ids() {
    assert_eq!(SettingsGroup::ALL.len(), 6);
    assert_eq!(
        SettingsGroup::ALL.map(SettingsGroup::title),
        ["通用", "连接", "显示", "输入", "音频与协同", "系统与诊断"]
    );
    assert_eq!(
        SettingsGroup::from_id("system_diag"),
        Some(SettingsGroup::SystemDiagnostics)
    );

    let trackpad = search_settings("无线触控板");
    assert_eq!(trackpad[0].item.group, SettingsGroup::Input);
    assert_eq!(trackpad[0].focus_target_id, "trackpad_speed");
    assert!(!trackpad[0].item.path_label.is_empty());

    let rndis = search_settings("RNDIS");
    assert_eq!(rndis[0].item.item_id, "usb_rndis");
    assert!(rndis[0].expand_advanced);

    assert_eq!(
        search_settings("数位屏画板")[0].item.item_id,
        "stylus_pressure"
    );
    assert_eq!(search_settings("黑屏")[0].item.item_id, "connection_health");
    assert_eq!(search_settings("没声音")[0].item.item_id, "audio_output");
    assert_eq!(search_settings("字太小")[0].item.item_id, "resolution");
    assert!(!search_settings("AOA").is_empty());
    assert!(!search_settings("HDR").is_empty());
    assert!(!search_settings("卡顿").is_empty());
    assert!(search_settings("").is_empty());
    assert!(search_settings("不存在的设置xyz").is_empty());

    let redir = resolve_legacy_settings_redirect("update_notice").unwrap();
    assert_eq!(redir.item.path_label, "通用 → 更新");
    assert!(!redir.item.permission_note.is_empty());
    let diag = resolve_legacy_settings_redirect("system_diag").unwrap();
    assert_eq!(diag.item.item_id, "connection_health");
}

#[test]
fn workspace_t30_hud_and_t33_t34_motion_and_clamp() {
    let mut hud = HudBarModel::new();
    assert_eq!(
        hud.primary_actions(),
        &[
            HudActionId::ReturnHome,
            HudActionId::WorkMode,
            HudActionId::Rotate,
            HudActionId::FloatingKeyboard,
            HudActionId::More
        ]
    );
    assert!(HudBarModel::is_floating_keyboard_distinct_from_keyboard_trackpad());
    assert!(HudBarModel::is_return_home_distinct_from_disconnect());

    // Disconnect rejected; capped at 5; More always retained.
    hud.customize_primary_bar(&[
        HudActionId::ReturnHome,
        HudActionId::Disconnect,
        HudActionId::Rotate,
        HudActionId::WorkMode,
        HudActionId::FloatingKeyboard,
    ]);
    assert!(hud.primary_actions().len() <= mobile_workspace::MAX_HUD_PRIMARY_ACTIONS);
    assert!(hud.primary_actions().contains(&HudActionId::More));
    assert!(!hud.primary_actions().contains(&HudActionId::Disconnect));

    // STOP_CONTROL pinned first and unhideable.
    let badges = hud.visible_safety_badges(&HudSafetyState {
        mic_active: true,
        mic_muted: false,
        input_share_active: true,
        pen_active: true,
        fault_present: true,
        fault_message: "链路超时".to_owned(),
    });
    assert_eq!(badges[0], HudSafetyBadge::StopControl);
    assert!(badges.contains(&HudSafetyBadge::MicStatusAndMute));
    assert!(badges.contains(&HudSafetyBadge::PenPalmRejection));
    assert!(badges.contains(&HudSafetyBadge::DirectRetry));
    for b in badges {
        assert!(!hud.is_safety_badge_hideable(b));
    }

    let drawer = hud.build_more_drawer(&HudCapabilities {
        can_change_resolution: true,
        can_change_refresh_rate: true,
        can_change_quality: true,
        can_change_touch_mode: true,
        can_toggle_pen_only: true,
        can_toggle_audio: true,
        can_toggle_mic: false,
        mic_unlock_hint: "需前台麦克风权限".to_owned(),
        can_sync_clipboard: false,
        clipboard_unlock_hint: String::new(),
        can_toggle_perf_overlay: true,
        can_open_diagnostics: true,
        can_reconnect: true,
        can_disconnect: true,
    });
    assert_eq!(drawer.len(), 11);
    assert!(drawer
        .iter()
        .any(|i| i.id == "mic" && i.unlock_hint == "需前台麦克风权限"));
    assert!(drawer.iter().all(|i| i.id != "clipboard"));

    // T33/T34 motion & title clamping.
    assert!(!should_animate(true, false));
    assert!(!should_animate(false, true));
    assert!(should_animate(false, false));
    assert_eq!(resolve_animation_duration_ms(true, false, 240.0), 0);
    assert_eq!(resolve_animation_duration_ms(false, false, 240.0), 240);

    let clamped = clamp_display_title("💻💻工作台💻电脑名称超长测试", 5);
    assert_eq!(clamped, "💻💻工作…");
    assert_eq!(clamped.chars().count(), 5);
    assert_eq!(clamp_display_title("   ", 5), "");
    assert_eq!(
        clamp_display_title_or_fallback("   ", 5, "未命名设备"),
        "未命名设备"
    );
    assert_eq!(clamp_display_title("abc", 0), "");
    assert_eq!(clamp_display_title("ABCDEF", 1), "…");
    assert!(has_readable_icon_label("返回"));
    assert!(!has_readable_icon_label("  "));
}

// =========================================================================
// touch_bar_scenes
// =========================================================================

#[test]
fn touch_bar_presets_json_omits_empty_win_override_and_recovers() {
    let mut cfg = tb_default();
    assert_eq!(cfg.scenes.len(), 4);
    assert_eq!(cfg.default_scene_id, SCENE_ID_GENERAL);
    assert_eq!(
        find_scene_by_id(&cfg.scenes, SCENE_ID_GENERAL)
            .unwrap()
            .slots
            .len(),
        6
    );
    assert_eq!(
        find_scene_by_id(&cfg.scenes, SCENE_ID_IDE)
            .unwrap()
            .slots
            .len(),
        7
    );
    assert_eq!(
        find_scene_by_id(&cfg.scenes, SCENE_ID_BROWSER)
            .unwrap()
            .slots
            .len(),
        6
    );
    assert_eq!(
        find_scene_by_id(&cfg.scenes, SCENE_ID_MEDIA_EDIT)
            .unwrap()
            .slots
            .len(),
        6
    );

    // Modify & reset single built-in.
    cfg.scenes[0].name = "改名通用".to_owned();
    let reset = reset_built_in_scene(&cfg, SCENE_ID_GENERAL);
    assert_eq!(
        find_scene_by_id(&reset.scenes, SCENE_ID_GENERAL)
            .unwrap()
            .name,
        "通用效率"
    );

    // Custom scene round-trip with escapes & winOverride omission check.
    let mut with_custom = create_custom_scene(&tb_default(), "Figma 专属");
    let custom_id = with_custom.scenes.last().unwrap().id.clone();
    {
        let custom = with_custom.scenes.last_mut().unwrap();
        custom.slots[0] = TouchBarSlot::shortcut(
            "s1",
            "导出",
            "copy",
            ACCENT_COBALT,
            true,
            tablet_express_keys::HID_MOD_SHIFT,
            0x08,
            Some(TbWinOverride::new(
                tablet_express_keys::HID_MOD_CTRL | tablet_express_keys::HID_MOD_ALT,
                0x08,
            )),
        );
        custom.slots[1] = TouchBarSlot::system_action(
            "s2",
            "输入法",
            "info",
            ACCENT_VIOLET,
            TB_ACTION_SWITCH_INPUT_METHOD,
        );
        custom.slots[2] = TouchBarSlot::text_snippet(
            "s3",
            "常用语",
            "edit",
            ACCENT_EMERALD,
            "你好 DeskMate! \"quoted\" \\path\nline2",
            true,
        );
        custom.slots[3] = TouchBarSlot::modifier_hold(
            "s4",
            "按住Shift",
            "touch",
            ACCENT_AMBER,
            false,
            HID_KEY_LSHIFT,
        );
    }
    let bound = bind_app_id_to_scene(&with_custom, &custom_id, "com.figma.Desktop");
    let json = tb_serialize(&bound);
    assert!(!json.contains("\"winOverride\":null"));
    assert_eq!(json.matches("\"winOverride\":").count(), 3); // browser back, fwd + custom s1

    let parsed = tb_parse(&json);
    assert_eq!(parsed.scenes.len(), 5);
    let p_custom = find_scene_by_id(&parsed.scenes, &custom_id).unwrap();
    assert_eq!(p_custom.name, "Figma 专属");
    assert_eq!(p_custom.auto_match_app_ids, vec!["com.figma.Desktop"]);
    assert!(p_custom.slots[0].win_override.is_some());
    assert_eq!(
        p_custom.slots[1].system_action_kind,
        TB_ACTION_SWITCH_INPUT_METHOD
    );
    assert_eq!(
        p_custom.slots[2].text_snippet,
        "你好 DeskMate! \"quoted\" \\path\nline2"
    );
    assert!(p_custom.slots[2].auto_paste);
    assert_eq!(p_custom.slots[3].action_type, ACTION_MODIFIER_HOLD);

    // Corrupt & deep JSON recovery.
    assert_eq!(tb_parse("").scenes.len(), 4);
    assert_eq!(tb_parse("{bad json").scenes.len(), 4);
    assert_eq!(tb_parse("[]").scenes.len(), 4);
    let deep = format!("{}1{}", "{\"a\":".repeat(40), "}".repeat(40));
    assert_eq!(tb_parse(&deep).scenes.len(), 4);

    // Invalid field sanitization.
    let dirty = r#"{"schemaVersion":99,"defaultSceneId":"missing","pinnedSceneId":"missing","scenes":[{"id":"s_dirty","name":"超长场景名称一二三四五六七八九十零","slots":[{"id":"a","label":"一二三四五六七八九十","icon":"evil_icon","accentColor":"neon","actionType":"system_action","systemActionKind":8},{"id":"b","label":"","icon":"copy","accentColor":"coral","actionType":"modifier_hold","modifierUsage":4}]}]}"#;
    let repaired = tb_parse(dirty);
    assert_eq!(repaired.scenes.len(), 1);
    assert_eq!(repaired.pinned_scene_id, "");
    let rs = &repaired.scenes[0];
    assert_eq!(rs.name.chars().count(), MAX_SCENE_NAME_LEN);
    assert_eq!(rs.slots.len(), TB_MIN_SLOTS);
    assert_eq!(rs.slots[0].label.chars().count(), MAX_LABEL_LEN);
    assert_eq!(rs.slots[0].icon, "");
    assert_eq!(rs.slots[0].accent_color, ACCENT_NEUTRAL);
    assert_eq!(rs.slots[0].system_action_kind, TB_ACTION_TRIGGER_SCREENSHOT);
    assert_eq!(rs.slots[1].modifier_usage, HID_KEY_LSHIFT);
}

#[test]
fn touch_bar_utf8_truncation_crud_matcher_and_lru() {
    let cn = "中".repeat(100);
    let trunc_cn = truncate_utf8_bytes(&cn, MAX_TEXT_SNIPPET_UTF8_BYTES);
    assert_eq!(trunc_cn.chars().count(), 85);
    assert_eq!(trunc_cn.len(), 255);

    let emoji = "🚀".repeat(70);
    let trunc_emoji = truncate_utf8_bytes(&emoji, MAX_TEXT_SNIPPET_UTF8_BYTES);
    assert_eq!(trunc_emoji.chars().count(), 64);
    assert_eq!(trunc_emoji.len(), 256);

    let mixed = format!("{}🚀", "a".repeat(254));
    let trunc_mixed = truncate_utf8_bytes(&mixed, MAX_TEXT_SNIPPET_UTF8_BYTES);
    assert_eq!(trunc_mixed.len(), 254);

    // Scene & slot CRUD bounds.
    let mut cfg = tb_default();
    for i in 0..15 {
        cfg = create_custom_scene(&cfg, &format!("场景{i}"));
    }
    assert_eq!(cfg.scenes.len(), MAX_SCENES);
    assert_eq!(
        delete_scene(&cfg, SCENE_ID_GENERAL).scenes.len(),
        MAX_SCENES
    );
    let last_id = cfg.scenes.last().unwrap().id.clone();
    cfg.pinned_scene_id = last_id.clone();
    cfg = delete_scene(&cfg, &last_id);
    assert_eq!(cfg.scenes.len(), MAX_SCENES - 1);
    assert_eq!(cfg.pinned_scene_id, "");
    cfg = duplicate_scene(&cfg, SCENE_ID_IDE);
    assert_eq!(cfg.scenes.len(), MAX_SCENES);

    let s = cfg.scenes.last_mut().unwrap();
    while s.slots.len() < TB_MAX_SLOTS {
        assert!(add_slot_to_scene(s));
    }
    assert!(!add_slot_to_scene(s));
    let first_id = s.slots[0].id.clone();
    assert!(move_slot_in_scene(s, 0, 2));
    assert_eq!(s.slots[2].id, first_id);
    while s.slots.len() > TB_MIN_SLOTS {
        assert!(remove_slot_from_scene(s, s.slots.len() - 1));
    }
    assert!(!remove_slot_from_scene(s, 0));

    // Matcher priority, 350ms debounce, is_current_explicit_app_match & clock rollback.
    let mut mcfg = tb_default();
    mcfg = create_custom_scene(&mcfg, "VSCode 专属");
    let vscode_scene = mcfg.scenes.last().unwrap().id.clone();
    mcfg = bind_app_id_to_scene(&mcfg, &vscode_scene, "com.microsoft.VSCode");

    let m_app = TouchBarSceneMatcher::resolve_immediate(&mcfg, "  COM.MICROSOFT.VSCODE ", 1);
    assert_eq!(m_app.scene_id, vscode_scene);
    assert_eq!(m_app.match_source, MATCH_SOURCE_APP_ID);
    assert!(m_app.explicit_app_match);

    let m_cat = TouchBarSceneMatcher::resolve_immediate(&mcfg, "com.jetbrains.intellij", 1);
    assert_eq!(m_cat.scene_id, SCENE_ID_IDE);
    assert_eq!(m_cat.match_source, MATCH_SOURCE_CATEGORY);

    mcfg.pinned_scene_id = SCENE_ID_BROWSER.to_owned();
    let m_pin = TouchBarSceneMatcher::resolve_immediate(&mcfg, "com.microsoft.VSCode", 1);
    assert_eq!(m_pin.scene_id, SCENE_ID_BROWSER);
    assert_eq!(m_pin.match_source, MATCH_SOURCE_PINNED);

    mcfg.pinned_scene_id.clear();
    let mut matcher = TouchBarSceneMatcher::new();
    assert_eq!(
        matcher
            .update(&mcfg, "com.apple.finder", 0, 1000)
            .active_scene_id,
        SCENE_ID_GENERAL
    );
    assert!(!matcher.is_current_explicit_app_match());
    assert!(!matcher.update(&mcfg, "com.google.Chrome", 2, 1100).switched);
    assert!(
        !matcher
            .update(&mcfg, "com.microsoft.VSCode", 1, 1350)
            .switched
    );
    assert!(
        !matcher
            .update(&mcfg, "com.microsoft.VSCode", 1, 1699)
            .switched
    );
    let committed = matcher.update(&mcfg, "com.microsoft.VSCode", 1, 1700);
    assert!(committed.switched);
    assert_eq!(committed.active_scene_id, vscode_scene);
    assert!(committed.should_switch_away_from_lyrics);
    assert!(matcher.is_current_explicit_app_match());

    // Clock rollback protection.
    let mut rb_matcher = TouchBarSceneMatcher::new();
    let rb_cfg = tb_default();
    rb_matcher.update(&rb_cfg, "", 0, 10_000);
    rb_matcher.update(&rb_cfg, "com.apple.Safari", 2, 10_000);
    assert!(
        !rb_matcher
            .update(&rb_cfg, "com.apple.Safari", 2, 5_000)
            .switched
    );
    let after_rb = rb_matcher.update(&rb_cfg, "com.apple.Safari", 2, 5_350);
    assert!(after_rb.switched);
    assert_eq!(after_rb.active_scene_id, SCENE_ID_BROWSER);

    // Recent apps LRU.
    let r0 = record_recent_app(&[], "macos", "  ", "Finder", 0, 100);
    assert!(!r0.dirty && r0.list.is_empty());
    let r1 = record_recent_app(&[], "macos", "com.apple.Safari", "Safari", 2, 200);
    assert!(r1.dirty && r1.list.len() == 1);
    let r2 = record_recent_app(&r1.list, "macos", "COM.APPLE.SAFARI", "Safari", 2, 245);
    assert!(!r2.dirty);
    let mut list = r1.list;
    for i in 0..25 {
        let ri = record_recent_app(
            &list,
            "windows",
            &format!("app{i}.exe"),
            &format!("App {i}"),
            i % 8,
            300 + i as i64,
        );
        assert!(ri.dirty);
        list = ri.list;
    }
    assert_eq!(list.len(), MAX_RECENT_APPS);
    assert_eq!(list[0].app_id, "app24.exe");
    let rt = parse_recent_apps_json(&serialize_recent_apps(&list));
    assert_eq!(rt.len(), MAX_RECENT_APPS);
    assert_eq!(rt[0].app_id, "app24.exe");

    // Shortcut formatting & winOverride.
    let browser = create_built_in_scene(SCENE_ID_BROWSER).unwrap();
    let back = &browser.slots[0];
    assert_eq!(resolve_shortcut_for_host(back, true).hid_usage, 0x2F);
    assert_eq!(resolve_shortcut_for_host(back, false).hid_usage, 0x50);
    assert_eq!(format_slot_hint(back, true), "⌘[");
    assert_eq!(format_slot_hint(back, false), "Alt+←");
    let mod_slot =
        touch_bar_scenes::TouchBarSlot::modifier_hold("m1", "主修饰", "", ACCENT_NEUTRAL, true, 0);
    assert_eq!(
        resolve_modifier_for_host(&mod_slot, true).hid_usage,
        HID_KEY_LMETA
    );
    assert_eq!(
        resolve_modifier_for_host(&mod_slot, false).hid_usage,
        HID_KEY_LCTRL
    );
}

// =========================================================================
// tablet_express_keys (strict Android parity)
// =========================================================================

#[test]
fn express_keys_strict_parsing_reserved_builtins_and_crud() {
    let def = ek_default();
    assert_eq!(def.schema_version, EK_SCHEMA);
    assert_eq!(def.profiles.len(), 3);
    assert_eq!(def.profiles[0].keys.len(), 9);
    assert_eq!(def.profiles[1].keys.len(), 7);
    assert_eq!(def.profiles[2].keys.len(), 8);

    let redo = &def.profiles[0].keys[1];
    assert_eq!(format_shortcut(redo, true), "⇧⌘Z");
    assert_eq!(format_shortcut(redo, false), "Ctrl+Y");
    assert!(!effective_tap_use_primary_mod(redo, false));
    assert_eq!(effective_tap_mod_mask(redo, false), HID_MOD_CTRL);
    assert_eq!(effective_tap_hid_usage(redo, false), HID_KEY_Y);

    let renamed = rename_profile_in_config(&def, "general_drawing", "PS \"插画\"");
    let parsed = ek_parse(&ek_serialize(&renamed));
    assert_eq!(parsed.profiles[0].name, "PS \"插画\"");
    assert!(parsed.profiles[0].keys[1].win_override.is_some());
    assert!(parsed.profiles[0].keys[3].repeat_on_hold);

    // Corrupt, deep, oversized, fractional schemaVersion, invalid \u+041.
    assert_eq!(ek_parse("").profiles.len(), 3);
    assert_eq!(ek_parse("{bad").profiles.len(), 3);
    assert_eq!(
        ek_parse("{\"schemaVersion\":1.5,\"profiles\":[]}")
            .profiles
            .len(),
        3
    );
    let deep = format!("{}{}", "[".repeat(64), "]".repeat(64));
    assert_eq!(ek_parse(&deep).profiles.len(), 3);
    let huge = format!(
        "{{\"schemaVersion\":1,\"profiles\":[],\"pad\":\"{}\"}}",
        "a".repeat(265 * 1024)
    );
    assert_eq!(ek_parse(&huge).profiles.len(), 3);
    let bad_uni = r#"{"schemaVersion":1,"profiles":[{"id":"c1","name":"\u+041","keys":[]}]}"#;
    assert_eq!(ek_parse(bad_uni).profiles[0].name, "通用绘画");

    // Strict integer validation rejects 1.5, 16.5, 29.4, and 4294967297 without wraparound.
    let bad_int = r#"{"schemaVersion":1,"activeProfileId":"custom_num","profiles":[{"id":"custom_num","name":"NumTest","isBuiltIn":false,"keys":[{"id":"k1","label":"K1","actionType":"key_tap","usePrimaryMod":false,"modMask":4294967297,"hidUsage":4294967297,"repeatOnHold":false},{"id":"k2","label":"K2","actionType":"key_tap","usePrimaryMod":false,"modMask":16.5,"hidUsage":29.4,"repeatOnHold":false}]}]}"#;
    let bad_int_cfg = ek_parse(bad_int);
    let num_prof = get_active_profile(&bad_int_cfg);
    assert_eq!(num_prof.id, "custom_num");
    assert_eq!(num_prof.keys[0].hid_usage, HID_KEY_Z);
    assert_eq!(num_prof.keys[0].mod_mask, 0);
    assert_eq!(num_prof.keys[1].hid_usage, HID_KEY_Z);
    assert_eq!(num_prof.keys[1].mod_mask, 0);

    // 12 custom profiles JSON still preserves all 3 built-ins (MAX_CUSTOM_PROFILES = 9).
    let items: Vec<String> = (1..=12)
        .map(|i| {
            format!("{{\"id\":\"c{i}\",\"name\":\"Custom {i}\",\"isBuiltIn\":false,\"keys\":[]}}")
        })
        .collect();
    let twelve_custom = format!(
        "{{\"schemaVersion\":1,\"activeProfileId\":\"c1\",\"profiles\":[{}]}}",
        items.join(",")
    );
    let capped = ek_parse(&twelve_custom);
    assert_eq!(capped.profiles.len(), MAX_PROFILES);
    assert_eq!(capped.profiles.iter().filter(|p| p.is_built_in).count(), 3);
    assert_eq!(capped.profiles.iter().filter(|p| !p.is_built_in).count(), 9);

    // Duplicate fallback slotId deduplication.
    let dup_slot = r#"{"schemaVersion":1,"activeProfileId":"dup","profiles":[{"id":"dup","name":"Dup","isBuiltIn":false,"keys":[{"id":"slot_2_1","label":"A","actionType":"key_tap","usePrimaryMod":false,"modMask":0,"hidUsage":4,"repeatOnHold":false},{"id":"","label":"B","actionType":"key_tap","usePrimaryMod":false,"modMask":0,"hidUsage":5,"repeatOnHold":false}]}]}"#;
    let dup_cfg = ek_parse(dup_slot);
    let dup_prof = get_active_profile(&dup_cfg);
    let ids: std::collections::BTreeSet<&str> =
        dup_prof.keys.iter().map(|k| k.id.as_str()).collect();
    assert_eq!(ids.len(), dup_prof.keys.len());

    // use_primary_mod repair on action type change & Windows override materialization.
    let mut hold_mod = tablet_express_keys::KeySlot {
        id: "s1".to_owned(),
        label: "Shift".to_owned(),
        action_type: ACTION_KEY_HOLD.to_owned(),
        use_primary_mod: false,
        mod_mask: 0,
        hid_usage: HID_KEY_LSHIFT,
        repeat_on_hold: false,
        win_override: None,
    };
    apply_action_type_change(&mut hold_mod, ACTION_KEY_TAP);
    assert_eq!(hold_mod.hid_usage, HID_KEY_Z);

    let mut tap_primary = tablet_express_keys::KeySlot {
        id: "s2".to_owned(),
        label: "Undo".to_owned(),
        action_type: ACTION_KEY_TAP.to_owned(),
        use_primary_mod: true,
        mod_mask: HID_MOD_SHIFT,
        hid_usage: HID_KEY_Z,
        repeat_on_hold: true,
        win_override: None,
    };
    apply_action_type_change(&mut tap_primary, ACTION_KEY_HOLD);
    assert!(!tap_primary.use_primary_mod && tap_primary.hid_usage == HID_KEY_Z);
    assert_eq!(tap_primary.mod_mask, 0);
    assert!(!tap_primary.repeat_on_hold);

    let mut edited_redo = redo.clone();
    materialize_win_override_if_needed(&mut edited_redo, false);
    edited_redo.mod_mask |= HID_MOD_SHIFT;
    assert!(edited_redo.win_override.is_none());
    assert_eq!(format_shortcut(&edited_redo, false), "Ctrl+Shift+Y");

    // CRUD & single/all restore.
    let mut working = create_blank_profile_in_config(&renamed, None);
    assert_eq!(working.profiles.len(), 4);
    working = duplicate_profile_in_config(&working, "general_drawing", None);
    assert_eq!(working.profiles.len(), 5);
    let dup_id = working.active_profile_id.clone();
    working = restore_single_built_in_profile(&working, "general_drawing");
    assert_eq!(working.profiles[0].name, "通用绘画");
    working = rename_profile_in_config(&working, "notes_annotation", "Custom Notes");
    working = restore_all_built_in_profiles(&working);
    assert_eq!(working.profiles[1].name, "笔记批注");
    assert_eq!(working.profiles.len(), 5);
    assert_eq!(
        delete_custom_profile_in_config(&working, "general_drawing")
            .profiles
            .len(),
        5
    );
    working = delete_custom_profile_in_config(&working, &dup_id);
    assert_eq!(working.profiles.len(), 4);
    for _ in 0..20 {
        working = create_blank_profile_in_config(&working, None);
    }
    assert_eq!(working.profiles.len(), MAX_PROFILES);

    // Key labels & primary modifiers.
    assert_eq!(key_short_label(HID_KEY_LBRACKET, true, false), "[");
    let undo = &def.profiles[0].keys[0];
    assert_ne!(resolve_effective_tap(undo, true).mod_mask & HID_MOD_META, 0);
    assert_ne!(
        resolve_effective_tap(undo, false).mod_mask & HID_MOD_CTRL,
        0
    );
    let pri_hold = tablet_express_keys::KeySlot {
        id: "h".to_owned(),
        label: "Pri".to_owned(),
        action_type: ACTION_KEY_HOLD.to_owned(),
        use_primary_mod: true,
        mod_mask: 0,
        hid_usage: 0,
        repeat_on_hold: false,
        win_override: None,
    };
    assert_eq!(resolve_hold_usage(&pri_hold, true), HID_KEY_LMETA);
    assert_eq!(resolve_hold_usage(&pri_hold, false), HID_KEY_LCTRL);
    assert!(
        def.profiles[0].keys.len() >= EK_MIN_SLOTS && def.profiles[0].keys.len() <= EK_MAX_SLOTS
    );
    let _ = HID_KEY_SPACE;
}

// =========================================================================
// vibe_coding (v2 schema + Android v1 / HarmonyOS v1 migration)
// =========================================================================

#[test]
fn vibe_coding_presets_v2_round_trip_and_dual_v1_migration() {
    let custom = HotkeyConfig::new(HID_F13, MOD_CTRL | MOD_SHIFT, TriggerMode::TapToggle);
    assert_eq!(
        resolve_effective_hotkey(PRESET_DOUBAO, Some(custom), false).hid_usage,
        HID_RALT
    );
    assert_eq!(
        resolve_effective_hotkey(PRESET_DOUBAO, Some(custom), true).hid_usage,
        HID_RALT
    );
    assert_eq!(
        resolve_effective_hotkey(PRESET_TYPELESS, Some(custom), false).hid_usage,
        HID_FN
    );
    assert_eq!(
        resolve_effective_hotkey(PRESET_TYPELESS, Some(custom), true).hid_usage,
        HID_RALT
    );
    assert_eq!(
        resolve_effective_hotkey(PRESET_MACOS_DICTATION, Some(custom), false).trigger_mode,
        TriggerMode::DoubleTapToggle
    );
    let win_v = resolve_effective_hotkey(PRESET_WIN_VOICE, Some(custom), true);
    assert_eq!(
        (win_v.hid_usage, win_v.modifiers, win_v.trigger_mode),
        (HID_H, MOD_META, TriggerMode::TapToggle)
    );
    assert_eq!(
        resolve_effective_hotkey(PRESET_CLAUDE_VOICE, Some(custom), false).hid_usage,
        HID_SPACE
    );
    assert_eq!(
        resolve_effective_hotkey(PRESET_CUSTOM, Some(custom), false),
        custom
    );
    assert_eq!(
        CUSTOM_KEY_OPTIONS
            .iter()
            .filter(|k| (HID_F13..=HID_F20).contains(&k.hid_usage))
            .count(),
        8
    );

    // v2 round-trip.
    let mut s = VibeSettings::defaults();
    assert_eq!(s.version, VIBE_SCHEMA);
    assert_eq!(s.profiles.len(), 3);
    assert!(s
        .profiles
        .iter()
        .all(|p| p.slots.len() == SLOTS_PER_PROFILE));
    s.phone_mic_enabled = false;
    s.active_preset_id = PRESET_CUSTOM.to_owned();
    s.custom_hotkey = HotkeyConfig::new(0x6D, MOD_ALT | MOD_META, TriggerMode::DoubleTapToggle);
    s.active_profile_id = PROFILE_IDE.to_owned();
    s.profile_locked = true;
    s.auto_switch_profile = false;
    s.tail_hold_ms = 320;
    s.auto_send_delay_ms = 0; // Allowed in v2 (0..=1000)!
    s.cancel_sends_esc = false;
    {
        let slot = &mut s.find_profile_mut(PROFILE_IDE).unwrap().slots[2];
        slot.label = "审查 \"Diff\"".to_owned();
        slot.action_type = ActionType::PromptMacro;
        slot.prompt_text = "请审查改动\n重点关注边界条件 \\ 并发".to_owned();
        slot.auto_enter = true;
        slot.repeat_count = 3;
    }
    let v2_json = serialize_settings(&s);
    assert!(v2_json.contains("\"version\":2"));
    assert!(v2_json.contains("\"tailHoldMs\":320"));
    assert!(v2_json.contains("\"autoSendDelayMs\":0"));
    assert!(v2_json.contains("\"profileLocked\":true"));
    let loaded = parse_settings(&v2_json);
    assert_eq!(loaded.version, 2);
    assert!(!loaded.phone_mic_enabled);
    assert_eq!(loaded.active_preset_id, PRESET_CUSTOM);
    assert_eq!(loaded.tail_hold_ms, 320);
    assert_eq!(loaded.auto_send_delay_ms, 0);
    assert!(loaded.profile_locked);
    assert!(!loaded.cancel_sends_esc);
    let slot = &loaded.find_profile(PROFILE_IDE).unwrap().slots[2];
    assert_eq!(slot.label, "审查 \"Diff\"");
    assert_eq!(slot.prompt_text, "请审查改动\n重点关注边界条件 \\ 并发");
    assert_eq!(slot.repeat_count, 3);

    // Clamping bounds.
    assert_eq!(clamp_tail_hold_ms(10), MIN_TAIL_HOLD_MS);
    assert_eq!(clamp_tail_hold_ms(999), MAX_TAIL_HOLD_MS);
    assert_eq!(clamp_auto_send_delay_ms(-5), MIN_AUTO_SEND_DELAY_MS);
    assert_eq!(clamp_auto_send_delay_ms(5000), MAX_AUTO_SEND_DELAY_MS);
    assert_eq!(clamp_repeat_count(0), 1);
    assert_eq!(clamp_repeat_count(9), 3);

    // Android v1 migration (`activePresetId` / `slots` / `adaptPrimaryMod` / `HID_COMBO`).
    let android_v1 = r#"{
        "phoneMicEnabled": false,
        "activePresetId": "typeless",
        "customHotkey": { "hidUsage": 104, "modifiers": 32, "triggerMode": "TAP_TOGGLE" },
        "activeProfileId": "ide_agent",
        "profileLocked": true,
        "autoSwitchProfile": true,
        "autoSendDelayMs": 625,
        "cancelSendsEsc": false,
        "profiles": [
            {
                "id": "ide_agent",
                "name": "IDE Agent",
                "slots": [
                    { "label": "内联编辑", "type": "HID_COMBO", "hidUsage": 14, "modifiers": 128, "adaptPrimaryMod": true, "promptText": "", "autoEnter": false },
                    { "label": "审查", "type": "PROMPT_MACRO", "hidUsage": 0, "modifiers": 0, "adaptPrimaryMod": false, "promptText": "检查风险", "autoEnter": true }
                ]
            }
        ]
    }"#;
    let from_android = parse_settings(android_v1);
    assert_eq!(from_android.version, 2);
    assert!(!from_android.phone_mic_enabled);
    assert_eq!(from_android.active_preset_id, PRESET_TYPELESS);
    assert_eq!(from_android.custom_hotkey.hid_usage, 104);
    assert_eq!(
        from_android.custom_hotkey.trigger_mode,
        TriggerMode::TapToggle
    );
    assert!(from_android.profile_locked);
    assert_eq!(from_android.auto_send_delay_ms, 625);
    assert_eq!(from_android.profiles.len(), 3); // missing cli/shell restored
    let a_ide = from_android.find_profile(PROFILE_IDE).unwrap();
    assert_eq!(a_ide.slots.len(), 8);
    assert!(a_ide.slots[0].use_primary_mod);
    assert_eq!(a_ide.slots[0].resolve_modifiers(false), MOD_META);
    assert_eq!(a_ide.slots[0].resolve_modifiers(true), MOD_CTRL);
    assert_eq!(a_ide.slots[1].action_type, ActionType::PromptMacro);
    assert_eq!(a_ide.slots[1].prompt_text, "检查风险");
    assert!(!a_ide.app_patterns.is_empty());

    // HarmonyOS v1 migration (`dictationPresetId` / `actions` / `primaryUsage` / `modMask`).
    let ohos_v1 = r#"{
        "version": 1,
        "phoneMicEnabled": true,
        "dictationPresetId": "win_voice",
        "customHotkey": { "modMask": 48, "primaryUsage": 110, "triggerMode": "double_tap_toggle", "label": "Custom" },
        "tailHoldMs": 320,
        "autoSendDelayMs": 600,
        "cancelSendsEsc": false,
        "autoSwitchProfile": true,
        "activeProfileId": "cli_agent",
        "profiles": [
            {
                "id": "cli_agent",
                "name": "CLI Agent · Claude",
                "shortName": "CLI",
                "builtIn": true,
                "appPatterns": ["Warp", "Ghostty"],
                "actions": [
                    { "id": "cli_paste", "label": "粘贴", "kind": "key_combo", "modMask": 0, "usePrimaryMod": true, "primaryUsage": 25, "repeatCount": 2, "promptText": "", "autoEnter": false },
                    { "id": "cli_macro", "label": "测试", "kind": "prompt_macro", "modMask": 0, "usePrimaryMod": false, "primaryUsage": 0, "repeatCount": 1, "promptText": "跑全部测试", "autoEnter": true }
                ]
            }
        ]
    }"#;
    let from_ohos = parse_settings(ohos_v1);
    assert_eq!(from_ohos.version, 2);
    assert_eq!(from_ohos.active_preset_id, PRESET_WIN_VOICE);
    assert_eq!(from_ohos.custom_hotkey.hid_usage, 110);
    assert_eq!(from_ohos.custom_hotkey.modifiers, 48);
    assert_eq!(
        from_ohos.custom_hotkey.trigger_mode,
        TriggerMode::DoubleTapToggle
    );
    assert_eq!(from_ohos.tail_hold_ms, 320);
    assert_eq!(from_ohos.auto_send_delay_ms, 600);
    let o_cli = from_ohos.find_profile(PROFILE_CLI).unwrap();
    assert_eq!(o_cli.app_patterns, vec!["warp", "ghostty"]);
    assert!(o_cli.slots[0].use_primary_mod);
    assert_eq!(o_cli.slots[0].resolve_modifiers(false), MOD_META);
    assert_eq!(o_cli.slots[0].resolve_modifiers(true), MOD_CTRL);
    assert_eq!(o_cli.slots[0].repeat_count, 2);
    assert_eq!(o_cli.slots[1].action_type, ActionType::PromptMacro);
    assert_eq!(o_cli.slots[1].prompt_text, "跑全部测试");
    assert_eq!(
        resolve_profile_for_app(&from_ohos, "dev.warp.Warp", "Warp").id,
        PROFILE_CLI
    );
    assert_eq!(
        resolve_profile_for_app(&from_ohos, "com.apple.Safari", "Safari").id,
        PROFILE_SHELL
    );
    assert_eq!(from_ohos.profiles.len(), 3);
}

#[test]
fn vibe_coding_switcher_prompt_emitter_scroll_mic_and_drawer() {
    assert_eq!(
        map_foreground_app_to_profile_id("com.apple.Terminal"),
        Some(PROFILE_CLI)
    );
    assert_eq!(
        map_foreground_app_to_profile_id("WindowsTerminal.exe"),
        Some(PROFILE_CLI)
    );
    assert_eq!(
        map_foreground_app_to_profile_id("com.microsoft.VSCode"),
        Some(PROFILE_IDE)
    );
    assert_eq!(
        map_foreground_app_to_profile_id("Antigravity"),
        Some(PROFILE_IDE)
    );
    assert_eq!(map_foreground_app_to_profile_id("com.apple.Safari"), None);

    let mut s = VibeSettings::defaults();
    let mut sw = ProfileAutoSwitcher::new();
    assert_eq!(sw.update("Cursor", &s, 1000), None);
    assert_eq!(sw.update("Cursor", &s, 1200), None);
    assert_eq!(sw.update("Cursor", &s, 1350).as_deref(), Some(PROFILE_IDE));

    s.profile_locked = true;
    assert_eq!(sw.update("iTerm2", &s, 2000), None);
    assert_eq!(sw.update("iTerm2", &s, 3000), None);

    s.profile_locked = false;
    s.active_profile_id = PROFILE_IDE.to_owned();
    assert_eq!(sw.update("iTerm2", &s, 4000), None);
    assert_eq!(sw.update("Safari", &s, 4200), None);
    assert_eq!(sw.update("iTerm2", &s, 4300), None);
    assert_eq!(sw.update("iTerm2", &s, 4600), None);
    assert_eq!(sw.update("iTerm2", &s, 4650).as_deref(), Some(PROFILE_CLI));

    // Prompt UTF-8 4000-byte validation.
    assert_eq!(MAX_PROMPT_UTF8_BYTES, 4000);
    assert_eq!(
        validate_prompt_text("   \t\n"),
        PromptValidationResult::Empty
    );
    assert_eq!(
        validate_prompt_text(&"a".repeat(4000)),
        PromptValidationResult::Valid
    );
    assert_eq!(
        validate_prompt_text(&"a".repeat(4001)),
        PromptValidationResult::TooLong
    );
    assert!(prompt_validation_error(&"a".repeat(4001))
        .unwrap()
        .contains("4000"));
    let cjk_3999 = "你".repeat(1333);
    assert_eq!(utf8_byte_length(&cjk_3999), 3999);
    assert_eq!(
        validate_prompt_text(&format!("{cjk_3999}a")),
        PromptValidationResult::Valid
    );
    assert_eq!(
        validate_prompt_text(&format!("{cjk_3999}aa")),
        PromptValidationResult::TooLong
    );
    let emoji_4000 = "🚀".repeat(1000);
    assert_eq!(
        validate_prompt_text(&emoji_4000),
        PromptValidationResult::Valid
    );
    assert_eq!(
        validate_prompt_text(&format!("{emoji_4000}a")),
        PromptValidationResult::TooLong
    );

    // Phone mic standby & trackpad lock.
    assert!(should_use_phone_mic(true, true, false, true));
    assert!(!should_use_phone_mic(true, true, false, false));
    assert!(should_restore_vibe_mic_standby(
        true, true, true, true, true, true, false, false, false
    ));
    assert!(!should_restore_vibe_mic_standby(
        true, true, true, true, true, true, false, false, true
    ));
    assert!(should_lock_vibe_trackpad(PttState::Holding));
    assert!(!should_lock_vibe_trackpad(PttState::Locked));

    // Explicit modifier KeyComboEmitter.
    let mut emitter = KeyComboEmitter::new();
    let ctrl_c = emitter.emit_tap(HID_C, MOD_CTRL, 0);
    assert_eq!(
        ctrl_c,
        vec![
            KeyEvent {
                hid_usage: 0xE0,
                flags: 0x0021
            },
            KeyEvent {
                hid_usage: 0x06,
                flags: 0x0021
            },
            KeyEvent {
                hid_usage: 0x06,
                flags: 0x0020
            },
            KeyEvent {
                hid_usage: 0xE0,
                flags: 0x0000
            },
        ]
    );
    let cmd_shift_p = emitter.emit_tap(HID_P, MOD_META | MOD_SHIFT, 0);
    assert_eq!(
        cmd_shift_p,
        vec![
            KeyEvent {
                hid_usage: 0xE1,
                flags: 0x0011
            },
            KeyEvent {
                hid_usage: 0xE3,
                flags: 0x0091
            },
            KeyEvent {
                hid_usage: 0x13,
                flags: 0x0091
            },
            KeyEvent {
                hid_usage: 0x13,
                flags: 0x0090
            },
            KeyEvent {
                hid_usage: 0xE3,
                flags: 0x0010
            },
            KeyEvent {
                hid_usage: 0xE1,
                flags: 0x0000
            },
        ]
    );
    assert_eq!(
        emitter.emit_key_down(HID_RALT, MOD_ALT, 0),
        vec![KeyEvent {
            hid_usage: HID_RALT,
            flags: 0x0001
        }]
    );
    assert_eq!(emitter.active_modifier_mask(), MOD_ALT);
    assert_eq!(
        emitter.emit_release_all(),
        vec![KeyEvent {
            hid_usage: 0,
            flags: vibe_coding::HID_FLAG_RELEASE_ALL
        }]
    );
    assert_eq!(emitter.active_modifier_mask(), 0);

    // ScrollRailTracker.
    let mut rail = ScrollRailTracker::new(6.0, 120.0);
    rail.on_down(100.0);
    assert!(rail.on_move(103.0, 100).is_empty());
    assert!(rail.on_up(100).is_empty());
    rail.on_down(100.0);
    let eng = rail.on_move(112.0, 100);
    assert_eq!(eng.len(), 4);
    assert_eq!(eng[0].kind, TP_KIND_DOWN);
    assert_eq!(eng[2].kind, TP_KIND_MOVE);
    let up = rail.on_up(100);
    assert_eq!(up.len(), 2);
    assert_eq!(up[0].kind, TP_KIND_UP);
    rail.on_down(100.0);
    let _ = rail.on_move(115.0, 100);
    let cancel = rail.on_cancel(100);
    assert_eq!(cancel.len(), 2);
    assert_eq!(cancel[0].kind, TP_KIND_CANCEL);

    // MicReadLoopPolicy.
    let mut mic = MicReadLoopPolicy::new();
    assert_eq!(
        mic.evaluate_read(-6),
        MicReadDecision::Exit(MicReadExitReason::ReadError(-6))
    );
    for _ in 1..MAX_CONSECUTIVE_ZERO_READS {
        assert_eq!(
            mic.evaluate_read(0),
            MicReadDecision::Backoff {
                delay_ms: ZERO_READ_BACKOFF_MS
            }
        );
    }
    assert_eq!(
        mic.evaluate_read(0),
        MicReadDecision::Exit(MicReadExitReason::ZeroReadTimeout)
    );
    mic.reset();
    assert_eq!(mic.evaluate_read(1920), MicReadDecision::Continue);

    // PhoneActionDrawerState.
    let mut drawer = PhoneActionDrawerState::new();
    assert!(!drawer.is_expanded());
    assert!(drawer.toggle());
    assert!(drawer.on_action_triggered());
    assert!(!drawer.is_expanded());
    assert!(!drawer.on_action_triggered());
    drawer.set_expanded(true);
    assert!(drawer.reset());
    assert!(!drawer.is_expanded());
}

// =========================================================================
// connection_diagnostics
// =========================================================================

#[test]
fn connection_diagnostics_classify_summary_and_health_jitter() {
    // 1. Streaming / frameReady suppresses fault.
    let s_stream = DiagnosticSignals {
        link_state: "error".to_owned(),
        link_message: "usb interface busy".to_owned(),
        frame_ready: true,
        ..DiagnosticSignals::default()
    };
    assert_eq!(
        classify_client_connection_fault(&s_stream).kind,
        FaultKind::None
    );

    // 2. Host sleep recovery.
    let s_sleep = DiagnosticSignals {
        link_state: "connected".to_owned(),
        disconnected: true,
        engine_failure: "system_sleep".to_owned(),
        ..DiagnosticSignals::default()
    };
    let a_sleep = classify_client_connection_fault(&s_sleep);
    assert_eq!(a_sleep.kind, FaultKind::HostSleepRecovery);
    assert!(!a_sleep.is_warning);

    // 3. Authorizing >= 8s escalates to urgent auth warning.
    let mut s_auth = DiagnosticSignals {
        link_state: "authorizing".to_owned(),
        authorizing_elapsed_ms: 4000,
        ..DiagnosticSignals::default()
    };
    assert!(!classify_client_connection_fault(&s_auth).is_warning);
    s_auth.authorizing_elapsed_ms = 8500;
    let a_auth = classify_client_connection_fault(&s_auth);
    assert_eq!(a_auth.kind, FaultKind::DeviceAuthPending);
    assert!(a_auth.is_warning);
    assert!(a_auth.detail.contains("8 秒"));

    // 4. Busy / occupied error.
    let s_busy = DiagnosticSignals {
        link_state: "error".to_owned(),
        link_message: "libusb_claim_interface failed: BUSY".to_owned(),
        ..DiagnosticSignals::default()
    };
    let a_busy = classify_client_connection_fault(&s_busy);
    assert_eq!(a_busy.kind, FaultKind::PortOccupiedOrBusy);
    assert!(a_busy.is_warning);

    // 5. Searching >= 6s hint; < 6s quiet.
    let mut s_search = DiagnosticSignals {
        link_state: "searching".to_owned(),
        waiting_elapsed_ms: 5999,
        ..DiagnosticSignals::default()
    };
    assert_eq!(
        classify_client_connection_fault(&s_search).kind,
        FaultKind::None
    );
    s_search.waiting_elapsed_ms = 6000;
    let a_search = classify_client_connection_fault(&s_search);
    assert_eq!(a_search.kind, FaultKind::CableOrHostUnready);
    assert!(!a_search.is_warning);

    // 6. hello_timeout.
    let s_hello = DiagnosticSignals {
        link_state: "connected".to_owned(),
        disconnected: true,
        engine_failure: "hello_timeout".to_owned(),
        ..DiagnosticSignals::default()
    };
    let a_hello = classify_client_connection_fault(&s_hello);
    assert_eq!(a_hello.kind, FaultKind::DeviceAuthPending);
    assert!(a_hello.is_warning);
    let hello_summary = build_diagnostic_summary(&s_hello, &a_hello);
    assert!(hello_summary.contains("FaultKind: device_auth_pending"));
    assert!(hello_summary.contains("Failure: hello_timeout"));

    // 7. Full diagnostic summary keeps target cap and measured bitrate separate.
    let s_full = DiagnosticSignals {
        link_state: "connected".to_owned(),
        session_stage: "streaming".to_owned(),
        frame_ready: true,
        measured_bitrate_kbps: 18450.0,
        target_bitrate_kbps: 25000,
        client_receive_window_fps: 59.5,
        client_submit_window_fps: 58.0,
        client_render_window_fps: 57.5,
        udp_bytes_received: 123456,
        udp_data_bytes_received: 120000,
        udp_fec_bytes_received: 3456,
        tcp_bytes_received: 4000,
        tcp_bytes_sent: 900,
        tcp_fallback_frames: 2,
        recovery_requests: 4,
        recovery_peer_requests: 1,
        recovery_congestion_requests: 2,
        recovery_client_requests: 1,
        recovery_completed: 3,
        recovery_pending: 1,
        recovery_last_source: "congestion".to_owned(),
        last_disconnect_valid: true,
        last_disconnect_reason: "io_error".to_owned(),
        last_disconnect_generation: 2,
        reconnect_attempts: 3,
        reconnect_completed: 2,
        reconnect_last_duration_ms: 740,
        reconnect_max_duration_ms: 910,
        reconnect_last_source: "usb_user".to_owned(),
        active_transport: "lan_usb_ip_udp_fec".to_owned(),
        lan_is_usb_ip: true,
        client_supports_hevc444: true,
        ..DiagnosticSignals::default()
    };
    let a_full = classify_client_connection_fault(&s_full);
    assert_eq!(a_full.kind, FaultKind::None);
    let summary = build_diagnostic_summary(&s_full, &a_full);
    assert!(summary.contains("Transport: USB 共享网络 (UDP+FEC) (lan_usb_ip_udp_fec, usbIp=true)"));
    assert!(summary.contains("Capabilities: hevc444=supported"));
    assert!(summary.contains("measured=18450.0kbps, targetCap=25000kbps"));
    assert!(summary.contains("receive=59.5fps, submit=58.0fps, render=57.5fps"));
    assert!(summary.contains("udp=123456 (data=120000, fec=3456)"));
    assert!(summary.contains("mftCong=0(win=0, n/a on Android)"));
    assert!(summary.contains("Recovery: requests=4 peer=1 congestion=2 client=1"));
    assert!(summary.contains("Disconnect: valid=true reason=io_error"));
    assert!(summary.contains("Reconnect: attempts=3 completed=2 lastMs=740 maxMs=910"));

    // 8. Health evaluation & jitter rules (Step3aParityTest).
    let static_res = evaluate_connection_health(&HealthInput {
        connected: true,
        frame_ready: true,
        fps: 5,
        target_refresh_hz: 60.0,
        decoder_out_max_gap_ms: 120.0,
        decoder_out_jitter_3x: 4,
        ..HealthInput::default()
    });
    assert!(
        !static_res.has_severe_jitter && !static_res.has_moderate_jitter && !static_res.is_unstable
    );
    assert_eq!(static_res.stability_pct, 100);

    let wake_res = evaluate_connection_health(&HealthInput {
        connected: true,
        frame_ready: true,
        fps: 60,
        loss_pct: 0.1,
        target_refresh_hz: 60.0,
        decoder_out_max_gap_ms: 650.0,
        decoder_out_jitter_3x: 1,
        decoder_push_jitter_3x: 0,
        ..HealthInput::default()
    });
    assert!(wake_res.single_idle_wake_spike);
    assert!(!wake_res.has_severe_jitter && !wake_res.has_moderate_jitter && !wake_res.is_unstable);

    let severe_res = evaluate_connection_health(&HealthInput {
        connected: true,
        frame_ready: true,
        fps: 60,
        loss_pct: 0.0,
        target_refresh_hz: 60.0,
        decoder_out_max_gap_ms: 65.0,
        decoder_out_jitter_3x: 3,
        ..HealthInput::default()
    });
    assert!(severe_res.has_severe_jitter && severe_res.is_unstable);
    assert!(severe_res.stability_pct < 90);

    let mod_res = evaluate_connection_health(&HealthInput {
        connected: true,
        frame_ready: true,
        fps: 60,
        rtt_ms: 8.0,
        target_refresh_hz: 60.0,
        decoder_out_max_gap_ms: 40.0,
        ..HealthInput::default()
    });
    assert!(!mod_res.has_severe_jitter && mod_res.has_moderate_jitter && !mod_res.is_unstable);
    assert_eq!(mod_res.stability_pct, 91);
}
