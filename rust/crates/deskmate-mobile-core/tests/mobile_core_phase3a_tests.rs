//! Comprehensive Phase 3A parity test suite porting Android Java unit tests
//! and HarmonyOS ArkTS/Python boundary assertions for all 9 mobile core modules.

use std::collections::BTreeMap;

use deskmate_mobile_core::canvas_gesture::*;
use deskmate_mobile_core::default_connect_mode::{self as dcm, EvaluateInput};
use deskmate_mobile_core::display_transition::{
    DisplayTransitionHealthSample, DisplayTransitionState, ReadinessStage, TransitionReason,
    STALL_SHOW_DELAY_MS, TIMEOUT_MS, WORK_MODE_DRAWING, WORK_MODE_EXTENDED, WORK_MODE_INPUT_SHARE,
    WORK_MODE_KEYBOARD, WORK_MODE_MIRROR,
};
use deskmate_mobile_core::display_watchdog::{
    DisplayAutoReconnectPolicy, DisplayAutoReconnectSample, DisplayRecoveryWatchdog,
    DisplayRecoveryWatchdogSample,
};
use deskmate_mobile_core::input_share_consent::{
    self as isc, ConsentChoice, InputShareConsentController, Phase, StopReason,
    TrustedHostAllowList,
};
use deskmate_mobile_core::mic_session_gate::{HostAction, MicSessionGate, PermissionDecision};
use deskmate_mobile_core::pen_routing::{
    self as pen, PenRoutingLogic, SurfaceRect, PEN_FLAG_BARREL_SECONDARY,
    PEN_FLAG_DRAWING_TABLET_SURFACE, PEN_FLAG_ERASER, PEN_FLAG_IN_RANGE, PEN_FLAG_TIP_DOWN,
    PEN_PHASE_CANCEL, PEN_PHASE_DOWN, PEN_PHASE_HOVER_ENTER, PEN_PHASE_HOVER_EXIT,
    PEN_PHASE_HOVER_MOVE, PEN_PHASE_MOVE, PEN_PHASE_UP, TOOL_TYPE_ERASER, TOOL_TYPE_FINGER,
    TOOL_TYPE_STYLUS,
};
use deskmate_mobile_core::pressure_curve::{
    self as pc, PressureCurve, PressureCurveConfig, PressureCurveMode,
};
use deskmate_mobile_core::vibe_ptt::{
    self as ptt, HotkeyConfig, PttAction, PttStartOptions, PttState, PttZone, TriggerMode,
    VibePttController,
};

fn approx(actual: f32, expected: f32, eps: f32, msg: &str) {
    assert!(
        actual.is_finite() && (actual - expected).abs() <= eps,
        "{msg}: expected={expected}, actual={actual}"
    );
}

// ============================================================================
// 1. PressureCurve
// ============================================================================

#[test]
fn pressure_curve_presets_and_endpoints() {
    let linear = PressureCurve::with_config(PressureCurveConfig::preset(PressureCurveMode::Linear));
    approx(linear.evaluate(0.0), 0.0, 1e-6, "linear 0");
    approx(linear.evaluate(1.0), 1.0, 1e-6, "linear 1");
    approx(linear.evaluate(0.25), 0.25, 1e-4, "linear 0.25");
    approx(linear.evaluate(0.5), 0.5, 1e-4, "linear 0.5");
    approx(linear.evaluate(0.75), 0.75, 1e-4, "linear 0.75");

    let soft = PressureCurve::with_config(PressureCurveConfig::preset(PressureCurveMode::Soft));
    approx(soft.evaluate(0.0), 0.0, 1e-6, "soft 0");
    approx(soft.evaluate(1.0), 1.0, 1e-6, "soft 1");
    assert!(soft.evaluate(0.25) > 0.25);
    assert!(soft.evaluate(0.5) > 0.5);

    let firm = PressureCurve::with_config(PressureCurveConfig::preset(PressureCurveMode::Firm));
    approx(firm.evaluate(0.0), 0.0, 1e-6, "firm 0");
    approx(firm.evaluate(1.0), 1.0, 1e-6, "firm 1");
    assert!(firm.evaluate(0.25) < 0.25);
    assert!(firm.evaluate(0.5) < 0.5);

    for i in 1..20 {
        let x = i as f32 / 20.0;
        assert!(soft.evaluate(x) > linear.evaluate(x) && linear.evaluate(x) > firm.evaluate(x));
    }
}

#[test]
fn pressure_curve_monotonicity_clamping_and_same_config() {
    for mode in [
        PressureCurveMode::Soft,
        PressureCurveMode::Linear,
        PressureCurveMode::Firm,
    ] {
        let curve = PressureCurve::with_config(PressureCurveConfig::preset(mode));
        let mut prev = -1.0f32;
        for i in 0..=500 {
            let x = i as f32 / 500.0;
            let y = curve.evaluate(x);
            assert!(y.is_finite() && (0.0..=1.0).contains(&y));
            assert!(y >= prev - 1e-6);
            prev = y;
        }
    }

    let extreme = PressureCurveConfig::custom(1.5, 0.2, -0.5, 0.8);
    assert!((extreme.x1 - pc::MAX_X).abs() < 1e-6);
    assert!((extreme.x2 - pc::MIN_X).abs() < 1e-6);
    let extreme_curve = PressureCurve::with_config(extreme);
    approx(extreme_curve.evaluate(0.0), 0.0, 1e-6, "extreme 0");
    approx(extreme_curve.evaluate(1.0), 1.0, 1e-6, "extreme 1");
    let mut prev_y = -1.0f32;
    for i in 0..=200 {
        let y = extreme_curve.evaluate(i as f32 / 200.0);
        assert!(y.is_finite() && (0.0..=1.0).contains(&y));
        assert!(y >= prev_y - 1e-5);
        prev_y = y;
    }

    // Non-convex control points (y1=1.0, y2=0.0)
    let non_convex = PressureCurve::with_config(PressureCurveConfig::custom(0.05, 1.0, 0.95, 0.0));
    approx(non_convex.evaluate(0.0), 0.0, 1e-6, "non-convex 0");
    approx(non_convex.evaluate(1.0), 1.0, 1e-6, "non-convex 1");
    let mut prev_nc = -1.0f32;
    for i in 0..=256 {
        let y = non_convex.evaluate(i as f32 / 256.0);
        assert!(y.is_finite() && (0.0..=1.0).contains(&y));
        assert!(y >= prev_nc - 1e-5);
        prev_nc = y;
    }

    let ca = PressureCurveConfig::custom(0.2000, 0.5000, 0.7000, 0.8000);
    let cb = PressureCurveConfig::custom(0.2001, 0.5000, 0.7000, 0.8000);
    assert!(!ca.is_same(&cb));

    let soft = PressureCurve::with_config(PressureCurveConfig::preset(PressureCurveMode::Soft));
    assert_eq!(soft.evaluate(f32::NAN), 0.0);
    assert_eq!(soft.evaluate(f32::INFINITY), 0.0);
    assert_eq!(soft.evaluate(f32::NEG_INFINITY), 0.0);
    assert_eq!(soft.evaluate(-0.5), 0.0);
    assert_eq!(soft.evaluate(1.5), 1.0);
    assert_eq!(soft.lut().len(), pc::LUT_SIZE);
}

#[test]
fn pressure_curve_json_roundtrip_and_strict_fault_tolerance() {
    let custom = PressureCurveConfig::custom(0.22, 0.68, 0.74, 0.92);
    let round_trip = PressureCurveConfig::from_json(&custom.to_json());
    assert_eq!(round_trip.mode, PressureCurveMode::Custom);
    assert!(custom.is_same(&round_trip));

    for preset in [
        PressureCurveMode::Soft,
        PressureCurveMode::Linear,
        PressureCurveMode::Firm,
    ] {
        let p = PressureCurveConfig::preset(preset);
        let parsed = PressureCurveConfig::from_json(&p.to_json());
        assert_eq!(parsed.mode, preset);
        assert!(p.is_same(&parsed));
    }

    let bad_inputs = [
        "",
        "   ",
        "{bad",
        "[]",
        r#"{"schemaVersion":2,"mode":"soft"}"#,
        r#"{"schemaVersion":1.5,"mode":"soft"}"#,
        r#"{"schemaVersion":"1","mode":"soft"}"#,
        r#"{"mode":"soft"}"#,
        r#"{"schemaVersion":1,"mode":"unknown"}"#,
        r#"{"schemaVersion":1,"mode":"custom","x1":0.04,"y1":0.5,"x2":0.7,"y2":0.8}"#,
        r#"{"schemaVersion":1,"mode":"custom","x1":0.96,"y1":0.5,"x2":0.7,"y2":0.8}"#,
        r#"{"schemaVersion":1,"mode":"custom","x1":0.2,"y1":-0.1,"x2":0.7,"y2":0.8}"#,
        r#"{"schemaVersion":1,"mode":"custom","x1":0.2,"y1":0.5,"x2":0.7,"y2":1.01}"#,
        r#"{"schemaVersion":1,"mode":"custom","x1":"0.2","y1":0.5,"x2":0.7,"y2":0.8}"#,
        r#"{"schemaVersion":1,"mode":"custom","x1":0.2,"y1":0.5,"x2":0.7}"#,
        r#"{"schemaVersion":1,"mode":"soft"} trailing"#,
        r#"{"schemaVersion":4294967297,"mode":"soft"}"#,
        r#"{"schemaVersion":1,"mode":"soft","x1":4294967297}"#,
        r#"{"schemaVersion":1,"mode":"soft","x1":0.99}"#,
        r#"{"schemaVersion":1,"mode":"soft","y2":-0.1}"#,
        r#"{"schemaVersion":1,"mode":"soft","extra":[[[[[[[[[1]]]]]]]]]}"#,
        r#"{"schemaVersion":1,"mode":"soft","pad":"\u+041"}"#,
    ];
    for bad in bad_inputs {
        let fallback = pc::parse_config_json(bad);
        assert_eq!(
            fallback.mode,
            PressureCurveMode::Linear,
            "expected linear fallback for: {bad}"
        );
    }

    // Cross-platform schemaVersion 1.0 parity
    assert_eq!(
        pc::parse_config_json(r#"{"schemaVersion":1.0,"mode":"soft"}"#).mode,
        PressureCurveMode::Soft
    );

    // 4096-byte JSON boundary
    let mut pad4096 = String::from(r#"{"schemaVersion":1,"mode":"soft","pad":""#);
    while pad4096.len() < 4094 {
        pad4096.push('a');
    }
    pad4096.push_str(r#""}"#);
    assert_eq!(pad4096.len(), 4096);
    assert_eq!(
        pc::parse_config_json(&pad4096).mode,
        PressureCurveMode::Soft
    );
    let over4096 = pad4096.replace(r#""pad":""#, r#""pad":"x"#);
    assert!(over4096.len() > 4096);
    assert_eq!(
        pc::parse_config_json(&over4096).mode,
        PressureCurveMode::Linear
    );

    // Nesting depth == 8 accepted
    assert_eq!(
        pc::parse_config_json(r#"{"schemaVersion":1,"mode":"soft","extra":[[[[[[[1]]]]]]]}"#).mode,
        PressureCurveMode::Soft
    );
}

#[test]
fn pressure_curve_pen_routing_integration() {
    let mut logic = PenRoutingLogic::new();
    logic.set_pressure_curve_config(PressureCurveConfig::preset(PressureCurveMode::Soft));

    let raw = 0.35f32;
    let expected = PressureCurve::with_config(PressureCurveConfig::preset(PressureCurveMode::Soft))
        .evaluate(raw);

    approx(
        logic.map_touch_pressure(PEN_PHASE_DOWN, raw),
        expected,
        1e-6,
        "DOWN",
    );
    approx(
        logic.map_touch_pressure(PEN_PHASE_MOVE, raw),
        expected,
        1e-6,
        "MOVE",
    );
    assert_eq!(logic.map_touch_pressure(PEN_PHASE_HOVER_ENTER, raw), 0.0);
    assert_eq!(logic.map_touch_pressure(PEN_PHASE_HOVER_MOVE, raw), 0.0);
    assert_eq!(logic.map_touch_pressure(PEN_PHASE_HOVER_EXIT, raw), 0.0);
    assert_eq!(logic.map_touch_pressure(PEN_PHASE_UP, raw), 0.0);
    assert_eq!(logic.map_touch_pressure(PEN_PHASE_CANCEL, raw), 0.0);

    logic.set_pressure_curve_config_json("{corrupt");
    approx(
        logic.map_touch_pressure(PEN_PHASE_MOVE, 0.42),
        0.42,
        1e-6,
        "corrupt reset",
    );
}

// ============================================================================
// 2. PenRoutingLogic (DrawingTabletLogicTest pen portion)
// ============================================================================

#[test]
fn pen_routing_tilt_twist_rect_and_coords() {
    let zero = pen::android_tilt_to_xy(0.0, 0.0);
    approx(zero.tilt_x, 0.0, 1e-4, "tilt 0 x");
    approx(zero.tilt_y, 0.0, 1e-4, "tilt 0 y");

    let tilt30 = 30.0f32.to_radians();
    let up = pen::android_tilt_to_xy(tilt30, 0.0);
    approx(up.tilt_x, 0.0, 1e-3, "up x");
    approx(up.tilt_y, -30.0, 1e-3, "up y");

    let right = pen::android_tilt_to_xy(tilt30, std::f32::consts::FRAC_PI_2);
    approx(right.tilt_x, 30.0, 1e-3, "right x");
    approx(right.tilt_y, 0.0, 1e-3, "right y");

    let nan_tilt = pen::android_tilt_to_xy(f32::NAN, 0.0);
    assert_eq!(nan_tilt.tilt_x, 0.0);
    assert_eq!(nan_tilt.tilt_y, 0.0);

    let inf_tilt = pen::android_tilt_to_xy(0.5, f32::INFINITY);
    assert_eq!(inf_tilt.tilt_x, 0.0);

    let extreme = pen::android_tilt_to_xy(110.0f32.to_radians(), std::f32::consts::FRAC_PI_2);
    approx(extreme.tilt_x, 90.0, 1e-3, "extreme x");
    approx(extreme.tilt_y, 0.0, 1e-3, "extreme no flip y");

    let extreme_up = pen::android_tilt_to_xy(110.0f32.to_radians(), 0.0);
    approx(extreme_up.tilt_x, 0.0, 1e-3, "extreme up x");
    approx(extreme_up.tilt_y, -90.0, 1e-3, "extreme up y");

    let neg = pen::android_tilt_to_xy(-0.5, 1.0);
    assert_eq!(neg.tilt_x, 0.0);
    assert_eq!(neg.tilt_y, 0.0);

    approx(pen::normalize_twist(-30.0), 330.0, 1e-4, "twist -30");
    approx(pen::normalize_twist(405.0), 45.0, 1e-4, "twist 405");
    assert_eq!(pen::normalize_twist(f32::NAN), 0.0);

    let prop_wide = pen::compute_tablet_active_rect(1628.0, 1028.0, 2560, 1440, true, 14.0);
    approx(prop_wide.left, 14.0, 1e-3, "wide left");
    approx(prop_wide.width, 1600.0, 1e-3, "wide w");
    approx(prop_wide.height, 900.0, 1e-2, "wide h");
    approx(prop_wide.top, 64.0, 1e-2, "wide top");

    let prop_tall = pen::compute_tablet_active_rect(1628.0, 1028.0, 1080, 1920, true, 14.0);
    approx(prop_tall.top, 14.0, 1e-3, "tall top");
    approx(prop_tall.height, 1000.0, 1e-3, "tall h");
    approx(prop_tall.width, 1000.0 * (1080.0 / 1920.0), 1e-1, "tall w");

    let stretched = pen::compute_tablet_active_rect(1628.0, 1028.0, 1080, 1920, false, 14.0);
    approx(stretched.width, 1600.0, 1e-3, "stretch w");
    approx(stretched.height, 1000.0, 1e-3, "stretch h");

    approx(
        pen::normalize_coord(14.0, 14.0, 1600.0),
        0.0,
        1e-4,
        "norm 0",
    );
    approx(
        pen::normalize_coord(814.0, 14.0, 1600.0),
        0.5,
        1e-4,
        "norm 0.5",
    );
    approx(
        pen::normalize_coord(1614.0, 14.0, 1600.0),
        1.0,
        1e-4,
        "norm 1",
    );
    assert_eq!(pen::normalize_coord(f32::NAN, 0.0, 100.0), 0.0);

    assert!(pen::is_valid_surface_rect(Some(SurfaceRect {
        left: 0.0,
        top: 0.0,
        width: 100.0,
        height: 50.0,
    })));
    assert!(!pen::is_valid_surface_rect(None));
    assert!(!pen::is_valid_surface_rect(Some(SurfaceRect {
        left: 0.0,
        top: 0.0,
        width: f32::NAN,
        height: 50.0,
    })));
    assert!(!pen::is_valid_surface_rect(Some(SurfaceRect {
        left: 0.0,
        top: 0.0,
        width: 0.0,
        height: 50.0,
    })));
}

#[test]
fn pen_routing_palm_window_cancel_hover_recovery_and_stabilization() {
    let mut r = PenRoutingLogic::new();
    assert!(!r.should_suppress_finger_touch(1000));

    r.on_pen_phase_transition(PEN_PHASE_HOVER_ENTER, 1000);
    assert!(r.is_pen_in_range() && !r.is_pen_down());
    assert!(r.should_suppress_finger_touch(1005));

    r.on_pen_phase_transition(PEN_PHASE_DOWN, 1010);
    assert!(r.is_pen_down());
    assert!(r.should_suppress_multi_finger_touch());

    // Hover move clears pen_down
    r.on_pen_phase_transition(PEN_PHASE_HOVER_MOVE, 1015);
    assert!(r.is_pen_in_range() && !r.is_pen_down());

    r.on_pen_phase_transition(PEN_PHASE_DOWN, 1020);
    r.on_pen_phase_transition(PEN_PHASE_UP, 1050);
    assert!(!r.is_pen_down());
    assert!(r.should_suppress_finger_touch(1499));
    assert!(!r.should_suppress_finger_touch(1500));

    // CANCEL does NOT refresh last_pen_activity_at_ms
    r.on_pen_phase_transition(PEN_PHASE_HOVER_MOVE, 2000);
    assert_eq!(r.last_pen_activity_at_ms(), 2000);
    r.on_pen_phase_transition(PEN_PHASE_CANCEL, 2500);
    assert_eq!(r.last_pen_activity_at_ms(), 2000);
    assert_eq!(r.last_pen_inactive_at_ms(), 2500);

    // Flags
    r.set_software_eraser(true);
    r.set_software_barrel_secondary(true);
    let flags = r.build_flags(true, true, true, false, false, false);
    assert_ne!(flags & PEN_FLAG_IN_RANGE, 0);
    assert_ne!(flags & PEN_FLAG_TIP_DOWN, 0);
    assert_ne!(flags & PEN_FLAG_DRAWING_TABLET_SURFACE, 0);
    assert_ne!(flags & PEN_FLAG_ERASER, 0);
    assert_ne!(flags & PEN_FLAG_BARREL_SECONDARY, 0);

    // Recover stale pen_down for hover
    r.on_pen_phase_transition(PEN_PHASE_DOWN, 3000);
    let up_pkt = r
        .recover_stale_pen_down_for_hover(true, false, false, false, 0.5, 0.5, 0.0, 0.0, 3010)
        .expect("expected UP recovery packet");
    assert_eq!(up_pkt.phase, PEN_PHASE_UP);
    assert!(!r.is_pen_down());

    // cancel_if_active emits UP(surfaceOnly | IN_RANGE) then CANCEL(surfaceOnly)
    r.on_pen_phase_transition(PEN_PHASE_DOWN, 3020);
    let pkts = r.cancel_if_active(true, 3030);
    assert!(!r.is_software_barrel_secondary_enabled());
    assert!(!r.is_pen_down() && !r.is_pen_in_range());
    assert_eq!(pkts.len(), 2);
    assert_eq!(pkts.as_slice()[0].phase, PEN_PHASE_UP);
    assert_eq!(
        pkts.as_slice()[0].flags,
        PEN_FLAG_DRAWING_TABLET_SURFACE | PEN_FLAG_IN_RANGE
    );
    assert_eq!(pkts.as_slice()[1].phase, PEN_PHASE_CANCEL);
    assert_eq!(pkts.as_slice()[1].flags, PEN_FLAG_DRAWING_TABLET_SURFACE);

    // Also clears software_barrel_secondary when inactive
    r.set_software_barrel_secondary(true);
    assert!(r.cancel_if_active(false, 3040).is_empty());
    assert!(!r.is_software_barrel_secondary_enabled());

    // Coordinate stabilization
    let mut s = PenRoutingLogic::new();
    s.resolve_and_track_norm(PEN_PHASE_HOVER_ENTER, 0.62, 0.38);
    s.on_pen_phase_transition(PEN_PHASE_HOVER_ENTER, 100);
    let exit_norm = s.resolve_and_track_norm(PEN_PHASE_HOVER_EXIT, 0.0, 0.0);
    assert!(exit_norm.reused_last);
    approx(exit_norm.nx, 0.62, 1e-4, "exit nx");
    approx(exit_norm.ny, 0.38, 1e-4, "exit ny");

    s.resolve_and_track_norm(PEN_PHASE_DOWN, 0.60, 0.40);
    s.on_pen_phase_transition(PEN_PHASE_DOWN, 200);
    let jump_up = s.resolve_and_track_norm(PEN_PHASE_UP, 0.0, 0.0);
    assert!(jump_up.reused_last);
    approx(jump_up.nx, 0.60, 1e-4, "jump nx");
    s.on_pen_phase_transition(PEN_PHASE_UP, 210);

    s.resolve_and_track_norm(PEN_PHASE_DOWN, 0.04, 0.04);
    s.on_pen_phase_transition(PEN_PHASE_DOWN, 300);
    let snap = s.resolve_and_track_norm(PEN_PHASE_UP, 0.0, 0.0);
    assert!(snap.reused_last);
    approx(snap.nx, 0.04, 1e-4, "snap nx");

    // Stylus pointer selection
    let wrist_plus_stylus = [TOOL_TYPE_FINGER, TOOL_TYPE_STYLUS];
    assert_eq!(
        pen::select_stylus_pointer_index(true, 1, &wrist_plus_stylus),
        Some(1)
    );
    assert_eq!(
        pen::select_stylus_pointer_index(false, 0, &wrist_plus_stylus),
        Some(1)
    );
    assert_eq!(
        pen::select_stylus_pointer_index(true, 0, &[TOOL_TYPE_FINGER, TOOL_TYPE_ERASER]),
        Some(1)
    );
    assert_eq!(
        pen::select_stylus_pointer_index(false, 0, &[TOOL_TYPE_FINGER, TOOL_TYPE_FINGER]),
        None
    );
}

// ============================================================================
// 3. CanvasGestureRecognizer
// ============================================================================

fn finger(id: i32, phase: i32, x: f32, y: f32) -> PointerInput {
    PointerInput {
        id,
        phase,
        x_dp: x,
        y_dp: y,
        major_dp: 8.0,
        normalized_size: 0.05,
        canceled: false,
    }
}

#[allow(clippy::too_many_arguments)]
fn frame<'a>(
    now_ms: i64,
    w: f32,
    h: f32,
    inputs: &'a [PointerInput],
    tablet: bool,
    pen_in_range: bool,
    pen_tip_down: bool,
    pen_last_inactive: i64,
) -> TouchFrameInput<'a> {
    TouchFrameInput {
        now_ms,
        surface_width_dp: w,
        surface_height_dp: h,
        inputs,
        is_drawing_tablet_surface: tablet,
        pen_in_range,
        pen_tip_down,
        pen_last_inactive_at_ms: pen_last_inactive,
        global_cancel: false,
    }
}

#[test]
fn canvas_gesture_two_and_three_finger_taps() {
    assert_eq!(PALM_REJECTION_WINDOW_MS, pen::PALM_REJECTION_WINDOW_MS);

    let mut rec = CanvasGestureRecognizer::new();
    rec.set_config(true, ACTIVATION_STYLUS_WINDOW, true);
    let mut out = Vec::new();

    // macOS 2-finger Undo
    rec.process_touch_frame(
        &frame(
            1000,
            1200.0,
            800.0,
            &[finger(0, PHASE_DOWN, 400.0, 300.0)],
            true,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    rec.process_touch_frame(
        &frame(
            1080,
            1200.0,
            800.0,
            &[
                finger(0, PHASE_MOVE, 403.0, 302.0),
                finger(1, PHASE_DOWN, 480.0, 305.0),
            ],
            true,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    rec.process_touch_frame(
        &frame(
            1160,
            1200.0,
            800.0,
            &[
                finger(0, PHASE_UP, 404.0, 302.0),
                finger(1, PHASE_UP, 482.0, 306.0),
            ],
            true,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    assert_eq!(out.len(), 1);
    assert_eq!(
        out[0],
        GestureOutput::Shortcut(ShortcutSpec {
            action: ShortcutAction::Undo,
            mod_mask: HID_MOD_META,
            hid_usage: HID_KEY_Z,
            toast_text: "撤销 ⌘Z",
        })
    );
    assert!(rec.is_idle());

    // Windows 3-finger Redo
    out.clear();
    rec.set_config(true, "bogus_falls_back_to_stylus_window", false);
    assert_eq!(rec.activation_mode(), ActivationMode::StylusWindow);
    rec.process_touch_frame(
        &frame(
            2000,
            1200.0,
            800.0,
            &[
                finger(0, PHASE_DOWN, 300.0, 300.0),
                finger(1, PHASE_DOWN, 360.0, 300.0),
                finger(2, PHASE_DOWN, 420.0, 300.0),
            ],
            true,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    rec.process_touch_frame(
        &frame(
            2220,
            1200.0,
            800.0,
            &[
                finger(0, PHASE_UP, 300.0, 300.0),
                finger(1, PHASE_UP, 360.0, 300.0),
                finger(2, PHASE_UP, 420.0, 300.0),
            ],
            true,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    assert_eq!(out.len(), 1);
    assert_eq!(
        out[0],
        GestureOutput::Shortcut(ShortcutSpec {
            action: ShortcutAction::Redo,
            mod_mask: HID_MOD_CTRL,
            hid_usage: HID_KEY_Y,
            toast_text: "重做 Ctrl+Y",
        })
    );
}

#[test]
fn canvas_gesture_pan_pinch_palm_persistence_and_pen_only() {
    let mut rec = CanvasGestureRecognizer::new();
    rec.set_config(true, ACTIVATION_STYLUS_WINDOW, false);
    rec.record_stylus_activity_with_pos(1000, 0.25, 0.25);
    let mut out = Vec::new();

    // Persistent palm id=7 across penTipDown
    rec.process_touch_frame(
        &frame(
            1000,
            1200.0,
            800.0,
            &[PointerInput {
                id: 7,
                phase: PHASE_DOWN,
                x_dp: 900.0,
                y_dp: 700.0,
                major_dp: 52.0,
                normalized_size: 0.30,
                canceled: false,
            }],
            false,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    assert!(rec.is_ignored_palm_id(7));
    rec.notify_pen_tip_down(&mut out);
    assert!(rec.is_ignored_palm_id(7));
    rec.process_touch_frame(
        &frame(1100, 1200.0, 800.0, &[], false, true, true, -1),
        &mut out,
    );
    assert!(rec.is_ignored_palm_id(7));

    // Past 450ms still ignored until explicit UP
    rec.process_touch_frame(
        &frame(
            1800,
            1200.0,
            800.0,
            &[finger(7, PHASE_MOVE, 905.0, 704.0)],
            false,
            false,
            false,
            1150,
        ),
        &mut out,
    );
    assert!(rec.is_ignored_palm_id(7));
    assert!(out.is_empty());

    // Pairing with finger 8 must not fire Undo
    rec.process_touch_frame(
        &frame(
            1850,
            1200.0,
            800.0,
            &[
                finger(7, PHASE_MOVE, 905.0, 704.0),
                finger(8, PHASE_DOWN, 400.0, 300.0),
            ],
            false,
            false,
            false,
            1150,
        ),
        &mut out,
    );
    rec.process_touch_frame(
        &frame(
            1900,
            1200.0,
            800.0,
            &[
                finger(7, PHASE_UP, 905.0, 704.0),
                finger(8, PHASE_UP, 401.0, 301.0),
            ],
            false,
            false,
            false,
            1150,
        ),
        &mut out,
    );
    assert!(!rec.is_ignored_palm_id(7));
    assert!(!out.iter().any(|e| matches!(e, GestureOutput::Shortcut(_))));

    // Stationary edge wrist dwell >= 120ms
    out.clear();
    rec.process_touch_frame(
        &frame(
            2600,
            1200.0,
            800.0,
            &[PointerInput {
                id: 12,
                phase: PHASE_DOWN,
                x_dp: 1165.0,
                y_dp: 765.0,
                major_dp: 16.0,
                normalized_size: 0.08,
                canceled: false,
            }],
            false,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    rec.process_touch_frame(
        &frame(
            2740,
            1200.0,
            800.0,
            &[PointerInput {
                id: 12,
                phase: PHASE_MOVE,
                x_dp: 1167.0,
                y_dp: 766.0,
                major_dp: 16.0,
                normalized_size: 0.08,
                canceled: false,
            }],
            false,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    assert!(rec.is_ignored_palm_id(12));
    assert!(out.is_empty());

    // Pen-only mode blocks single finger, keeps 2-finger pinch, releases trailing single finger
    let mut po = CanvasGestureRecognizer::new();
    po.set_config_with_pen_only(false, ACTIVATION_STYLUS_WINDOW, false, true);
    po.clear_stylus_activity();
    assert!(po.is_display_shortcut_gate_open(500_000));

    let mut pout = Vec::new();
    po.process_touch_frame(
        &frame(
            1000,
            1200.0,
            800.0,
            &[finger(0, PHASE_DOWN, 400.0, 300.0)],
            false,
            false,
            false,
            -1,
        ),
        &mut pout,
    );
    po.process_touch_frame(
        &frame(
            1030,
            1200.0,
            800.0,
            &[finger(0, PHASE_UP, 401.0, 300.0)],
            false,
            false,
            false,
            -1,
        ),
        &mut pout,
    );
    assert!(pout.is_empty());

    po.process_touch_frame(
        &frame(
            4000,
            1200.0,
            800.0,
            &[
                finger(0, PHASE_DOWN, 400.0, 300.0),
                finger(1, PHASE_DOWN, 500.0, 300.0),
            ],
            false,
            false,
            false,
            -1,
        ),
        &mut pout,
    );
    po.process_touch_frame(
        &frame(
            4030,
            1200.0,
            800.0,
            &[
                finger(0, PHASE_MOVE, 370.0, 300.0),
                finger(1, PHASE_MOVE, 535.0, 300.0),
            ],
            false,
            false,
            false,
            -1,
        ),
        &mut pout,
    );
    assert!(pout.len() >= 2);
    po.process_touch_frame(
        &frame(
            4080,
            1200.0,
            800.0,
            &[
                finger(0, PHASE_UP, 370.0, 300.0),
                finger(1, PHASE_MOVE, 560.0, 300.0),
            ],
            false,
            false,
            false,
            -1,
        ),
        &mut pout,
    );
    assert!(matches!(
        pout.last(),
        Some(GestureOutput::DisplayTouchFrame { points, .. }) if points.is_empty()
    ));
}

#[test]
fn canvas_gesture_trackpad_pan_and_cancel_batch() {
    let mut rec = CanvasGestureRecognizer::new();
    rec.set_config(true, ACTIVATION_ALWAYS, true);
    let mut out = Vec::new();

    rec.process_touch_frame(
        &frame(
            1000,
            1000.0,
            500.0,
            &[
                finger(10, PHASE_DOWN, 400.0, 250.0),
                finger(11, PHASE_DOWN, 500.0, 250.0),
            ],
            true,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    rec.process_touch_frame(
        &frame(
            1030,
            1000.0,
            500.0,
            &[
                finger(10, PHASE_MOVE, 430.0, 250.0),
                finger(11, PHASE_MOVE, 535.0, 250.0),
            ],
            true,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    assert!(rec.is_active_trackpad_pan_pinch());
    assert!(out.len() >= 2);

    rec.process_touch_frame(
        &frame(
            1050,
            1000.0,
            500.0,
            &[
                PointerInput {
                    id: 10,
                    phase: PHASE_CANCEL,
                    x_dp: 430.0,
                    y_dp: 250.0,
                    major_dp: 8.0,
                    normalized_size: 0.05,
                    canceled: true,
                },
                finger(11, PHASE_UP, 535.0, 250.0),
            ],
            true,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    assert!(!out.iter().any(|e| matches!(e, GestureOutput::Shortcut(_))));
    if let Some(GestureOutput::TrackpadFrame(batch)) = out.last() {
        assert_eq!(batch[0].kind, TP_KIND_CANCEL);
        assert!(batch.last().unwrap().commit);
    } else {
        panic!("expected final TrackpadFrame");
    }
    assert!(rec.is_idle());
}

// ============================================================================
// 4. DisplayRecoveryWatchdog & DisplayAutoReconnectPolicy
// ============================================================================

#[allow(clippy::too_many_arguments)]
fn wd_sample(
    now_ms: i64,
    is_lan: bool,
    streaming: bool,
    work_mode: i32,
    fps: i32,
    rx: i64,
    sub: i64,
    drop_wait: i64,
    unrec: i64,
    rendered: i64,
    recoveries: i64,
) -> DisplayRecoveryWatchdogSample {
    DisplayRecoveryWatchdogSample {
        now_ms,
        is_lan_transport: is_lan,
        is_streaming: streaming,
        in_foreground_with_surface: true,
        work_mode,
        fps,
        frames_received: rx,
        frames_dropped_waiting_keyframe: drop_wait,
        frames_submitted: sub,
        frames_rendered: rendered,
        lan_unrecoverable: unrec,
        decoder_recoveries: recoveries,
        waiting_for_keyframe: false,
    }
}

fn ar_sample(
    now_ms: i64,
    streaming: bool,
    render_active: bool,
    render_dead: bool,
    rendered: i64,
    recoveries: i64,
) -> DisplayAutoReconnectSample {
    DisplayAutoReconnectSample {
        now_ms,
        is_streaming: streaming,
        in_foreground_with_surface: true,
        reconnect_pending: false,
        render_dead,
        render_active,
        frames_rendered: rendered,
        decoder_recoveries: recoveries,
    }
}

#[test]
fn display_watchdog_and_auto_reconnect_parity() {
    let mut wd = DisplayRecoveryWatchdog::new();
    wd.reset(1000);
    assert!(!wd.evaluate_render_dead(&wd_sample(1000, false, true, 1, 0, 10, 10, 0, 0, 10, 0)));
    assert!(!wd.evaluate_render_dead(&wd_sample(8000, false, true, 1, 0, 10, 10, 0, 0, 10, 0)));

    assert!(!wd.evaluate_render_dead(&wd_sample(8100, false, true, 1, 0, 11, 10, 0, 0, 10, 0)));
    assert!(!wd.evaluate_render_dead(&wd_sample(12200, false, true, 1, 0, 15, 10, 0, 0, 10, 1)));
    assert!(wd.is_in_local_recovery_grace(14699));
    assert!(!wd.is_in_local_recovery_grace(14700));
    assert!(!wd.evaluate_render_dead(&wd_sample(14600, false, true, 1, 0, 16, 10, 0, 0, 10, 2)));
    assert!(wd.evaluate_render_dead(&wd_sample(14700, false, true, 1, 0, 17, 10, 0, 0, 10, 2)));

    // LAN unrecoverable delta + 2500ms grace
    wd.reset(2000);
    assert!(!wd.evaluate_render_dead(&wd_sample(2000, true, true, 1, 0, 10, 10, 0, 0, 10, 0)));
    assert!(!wd.evaluate_render_dead(&wd_sample(2500, true, true, 1, 0, 10, 10, 0, 1, 10, 0)));
    assert!(!wd.evaluate_render_dead(&wd_sample(6500, true, true, 1, 0, 10, 10, 0, 5, 10, 1)));
    assert!(wd.evaluate_render_dead(&wd_sample(9000, true, true, 1, 0, 10, 10, 0, 9, 10, 1)));

    // Stale rx beyond 1500ms resets timer
    wd.reset(3000);
    assert!(!wd.evaluate_render_dead(&wd_sample(3100, false, true, 1, 0, 2, 1, 0, 0, 1, 0)));
    assert!(!wd.evaluate_render_dead(&wd_sample(4700, false, true, 1, 0, 2, 1, 0, 0, 1, 0)));
    // Non-video modes
    wd.reset(6000);
    assert!(!wd.evaluate_render_dead(&wd_sample(12000, false, true, 2, 0, 20, 0, 0, 0, 0, 0)));
    assert!(!wd.evaluate_render_dead(&wd_sample(12000, false, true, 4, 0, 20, 0, 0, 0, 0, 0)));

    let mut policy = DisplayAutoReconnectPolicy::new();
    assert!(policy.can_auto_reconnect(true));
    assert!(!policy.can_auto_reconnect(false));
    assert!(policy.consume_auto_reconnect_attempt(true));
    assert!(!policy.consume_auto_reconnect_attempt(true));

    assert!(!policy.observe_render_sample(&ar_sample(1000, true, true, false, 100, 0)));
    assert!(!policy.observe_render_sample(&ar_sample(6500, true, true, false, 101, 0)));
    assert_eq!(policy.attempts(), 1);

    policy.reset_for_new_link_or_manual_reconnect();
    assert!(policy.consume_auto_reconnect_attempt(true));
    assert!(!policy.observe_render_sample(&ar_sample(20000, true, true, false, 200, 0)));
    assert!(!policy.observe_render_sample(&ar_sample(24999, true, true, false, 230, 0)));
    assert!(policy.observe_render_sample(&ar_sample(25000, true, true, false, 230, 0)));
    assert_eq!(policy.attempts(), 0);

    assert!(policy.consume_auto_reconnect_attempt(true));
    assert!(!policy.observe_render_sample(&ar_sample(30000, true, true, false, 300, 1)));
    assert!(!policy.observe_render_sample(&ar_sample(35000, true, true, false, 340, 2)));
    assert_eq!(policy.attempts(), 1);
}

// ============================================================================
// 5. DefaultConnectModePolicy
// ============================================================================

#[test]
fn default_connect_mode_normalization_and_last_used_alias() {
    assert_eq!(dcm::options().len(), 6);
    assert_eq!(dcm::normalize_preference(""), dcm::MODE_STAY_HOME);
    assert_eq!(dcm::normalize_preference("unknown"), dcm::MODE_STAY_HOME);
    assert_eq!(
        dcm::normalize_preference(" extend_display "),
        dcm::MODE_EXTEND_DISPLAY
    );
    assert_eq!(
        dcm::normalize_preference("last_used"),
        dcm::MODE_RESTORE_LAST
    );
    assert_eq!(
        dcm::normalize_preference(" last_used "),
        dcm::MODE_RESTORE_LAST
    );
    assert_eq!(
        dcm::normalize_last_work_mode("vibe_coding"),
        dcm::MODE_KEYBOARD_TRACKPAD
    );
    assert!(!dcm::is_work_mode("vibe_coding"));
    assert!(dcm::is_work_mode("input_share"));
    assert_eq!(
        dcm::recommended_quick_action(false, ""),
        dcm::MODE_EXTEND_DISPLAY
    );
    assert_eq!(dcm::recommended_quick_action(true, ""), "");
    assert_eq!(
        dcm::summary_text("restore_last", "mirror_display"),
        "恢复上次模式 · 当前记忆：镜像主屏"
    );
}

#[test]
fn default_connect_mode_one_shot_per_host_input_share_and_restart() {
    let mut ctrl = dcm::SessionController::new();
    let d1 = ctrl.evaluate(&EvaluateInput {
        connected: true,
        session_ready: true,
        frame_ready: true,
        raw_preference: "extend_display",
        ..Default::default()
    });
    assert_eq!(d1.action, dcm::Action::EnterMode);
    assert_eq!(d1.target_work_mode, dcm::MODE_EXTEND_DISPLAY);
    let d2 = ctrl.evaluate(&EvaluateInput {
        connected: true,
        session_ready: true,
        frame_ready: true,
        raw_preference: "extend_display",
        ..Default::default()
    });
    assert_eq!(d2.action, dcm::Action::None);

    // Input share requires explicit click + consent + AOA HID verified
    let mut share_ctrl = dcm::SessionController::new();
    let explicit_share =
        dcm::PendingTaskIntent::new("host-1", dcm::MODE_INPUT_SHARE, "usb_aoa", true, false);
    let blocked = share_ctrl.evaluate(&EvaluateInput {
        connected: true,
        session_ready: true,
        raw_preference: dcm::MODE_STAY_HOME,
        input_share_consent_granted: true,
        input_share_aoa_hid_verified: false,
        pending_intent: Some(&explicit_share),
        current_host_id: "host-1",
        ..Default::default()
    });
    assert_eq!(blocked.action, dcm::Action::StayHomeWithNotice);
    assert_eq!(
        blocked.notice_message,
        dcm::NOTICE_INPUT_SHARE_REQUIRES_CONSENT
    );

    let mut ok_ctrl = dcm::SessionController::new();
    let allowed = ok_ctrl.evaluate(&EvaluateInput {
        connected: true,
        session_ready: true,
        raw_preference: dcm::MODE_STAY_HOME,
        input_share_consent_granted: true,
        input_share_aoa_hid_verified: true,
        pending_intent: Some(&explicit_share),
        current_host_id: "host-1",
        ..Default::default()
    });
    assert_eq!(allowed.action, dcm::Action::EnterMode);
    assert_eq!(allowed.target_work_mode, dcm::MODE_INPUT_SHARE);

    // Restart recovery never auto-resumes sensitive input or vibe audio/PTT
    let pre_restart_vibe =
        dcm::PendingTaskIntent::new("host-1", dcm::MODE_VIBE_CODING, "auto", true, false)
            .mark_created_before_restart();
    let rec = pre_restart_vibe.consume_after_restart();
    assert!(rec.review_required && !rec.auto_enter_allowed && rec.open_vibe_layout);
    assert!(!rec.resume_recording && !rec.resume_ptt_lock && !rec.resume_pending_send);

    // Per-host memory isolation
    let mut mem = dcm::PerHostModeMemory::new();
    mem.set_host_default_preference("host-a", "extend_display");
    mem.set_host_default_preference("host-b", "last_used");
    assert_eq!(
        mem.get_host_default_preference("host-b", "stay_home"),
        dcm::MODE_RESTORE_LAST
    );
    assert!(mem.record_mode_outcome("host-b", "vibe_coding", true));
    assert!(!mem.record_mode_outcome("host-b", "drawing_tablet", false));
    assert_eq!(
        mem.get_last_successful_work_mode("host-b"),
        dcm::MODE_KEYBOARD_TRACKPAD
    );
    assert!(mem.was_last_mode_vibe_layout("host-b"));
    assert!(mem.remove_host("host-a"));
    assert_eq!(
        mem.get_last_successful_work_mode("host-b"),
        dcm::MODE_KEYBOARD_TRACKPAD
    );
}

// ============================================================================
// 6. InputShareConsentState
// ============================================================================

#[test]
fn input_share_consent_lifecycle_and_fencing() {
    assert_eq!(isc::DEFAULT_PROMPT_CHOICE, ConsentChoice::AllowOnce);
    assert_eq!(
        isc::choice_label(ConsentChoice::AllowAlways),
        "始终允许这台电脑"
    );

    // Unverified combination blocked honestly
    let mut unv = InputShareConsentController::new();
    assert_eq!(
        unv.request_entry("MacBook Pro", "sha256:alpha", true, false, 10, 1000),
        Phase::UnsupportedCombination
    );
    assert_eq!(unv.stop_reason(), StopReason::HostUnverifiedCombination);
    assert!(unv.preserves_other_four_modes() && !unv.is_authorized());
    assert_eq!(unv.auth_generation(), 0);

    // Weak identity downgrades AllowAlways -> AllowOnce
    let mut weak = InputShareConsentController::new();
    assert_eq!(
        weak.request_entry("MacBook Pro", "serial-123", false, true, 1, 1000),
        Phase::PromptingConsent
    );
    assert!(!weak.is_allow_always_option_enabled());
    assert_eq!(
        weak.respond_to_prompt(ConsentChoice::AllowAlways, 1050),
        Phase::StandbyReady
    );
    assert_eq!(weak.last_effective_choice(), ConsentChoice::AllowOnce);
    assert!(!weak.was_persisted_long_term());
    assert!(weak.allow_list().is_empty());

    // Strong identity, same-name isolation, monotonic auth_generation, background banner
    let mut allow = TrustedHostAllowList::new();
    assert!(!allow.grant_always("   ", "MBP", true));
    let mut ctrl = InputShareConsentController::with_allow_list(allow);
    ctrl.request_entry("MacBook Pro", "sha256:mbp-1", true, true, 2, 2000);
    ctrl.respond_to_prompt(ConsentChoice::AllowAlways, 2100);
    let g1 = ctrl.auth_generation();
    assert_eq!(g1, 1);
    assert!(ctrl.allow_list().is_trusted("sha256:mbp-1", true));
    assert!(!ctrl.allow_list().is_trusted("sha256:mbp-impostor", true));

    ctrl.on_app_moved_to_background();
    assert!(ctrl.is_persistent_stop_banner_required());
    assert!(ctrl.on_host_focus_entered(g1));
    assert_eq!(ctrl.phase(), Phase::ActivelyControlling);
    assert!(!ctrl.on_host_focus_left(g1 + 1));
    assert!(!ctrl.on_revoke_host("sha256:other"));
    assert!(ctrl.is_actively_controlling());

    ctrl.on_screen_locked();
    assert_eq!(ctrl.phase(), Phase::RevokedOrStopped);
    assert_eq!(ctrl.stop_reason(), StopReason::ScreenLocked);
    assert!(ctrl.is_must_send_stop_control());
    assert_eq!(ctrl.auth_generation(), 0);
    assert!(!ctrl.on_host_focus_entered(g1));
}

// ============================================================================
// 7. DisplayTransitionState (HarmonyOS superset)
// ============================================================================

fn health(frames_rx: i64, frames_rendered: i64) -> DisplayTransitionHealthSample {
    DisplayTransitionHealthSample {
        in_foreground_with_surface: true,
        work_mode: WORK_MODE_EXTENDED,
        frames_received: frames_rx,
        frames_rendered,
        ..Default::default()
    }
}

#[test]
fn display_transition_first_frame_stall_timeout_and_surface_gen() {
    // First frame wait + hard 10s latch
    let mut dt = DisplayTransitionState::new();
    dt.on_session_sample(
        true,
        true,
        "starting",
        WORK_MODE_EXTENDED,
        0,
        0,
        0,
        1000,
        Some(health(0, 0)),
        None,
    );
    assert!(dt.is_visible());
    assert_eq!(dt.reason(), TransitionReason::FirstFrame);
    assert_eq!(dt.title(), "正在协商画面…");
    dt.on_session_sample(
        true,
        true,
        "streaming",
        WORK_MODE_EXTENDED,
        0,
        1,
        0,
        1000 + TIMEOUT_MS,
        Some(health(0, 0)),
        None,
    );
    assert!(!dt.is_visible());
    dt.on_session_sample(
        true,
        true,
        "streaming",
        WORK_MODE_EXTENDED,
        0,
        1,
        0,
        11500,
        Some(health(0, 0)),
        None,
    );
    assert!(!dt.is_visible(), "timeout must stay latched");

    // Stall recovery shows after STALL_SHOW_DELAY_MS = 1200ms
    let mut st = DisplayTransitionState::new();
    st.on_session_sample(
        true,
        true,
        "streaming",
        WORK_MODE_EXTENDED,
        10,
        1,
        0,
        1000,
        Some(health(100, 100)),
        None,
    );
    let mut wait_kf = health(120, 100);
    wait_kf.waiting_for_keyframe = true;
    st.on_session_sample(
        true,
        true,
        "streaming",
        WORK_MODE_EXTENDED,
        10,
        1,
        0,
        1500,
        Some(wait_kf),
        None,
    );
    assert!(!st.is_visible());
    wait_kf.frames_received = 140;
    wait_kf.frames_dropped_waiting_keyframe = 5;
    st.on_session_sample(
        true,
        true,
        "streaming",
        WORK_MODE_EXTENDED,
        10,
        1,
        0,
        1000 + STALL_SHOW_DELAY_MS,
        Some(wait_kf),
        None,
    );
    assert!(st.is_visible());
    assert_eq!(st.reason(), TransitionReason::StallRecovery);
    assert_eq!(st.title(), "正在恢复画面…");
    st.on_session_sample(
        true,
        true,
        "streaming",
        WORK_MODE_EXTENDED,
        11,
        1,
        0,
        2350,
        Some(health(142, 101)),
        None,
    );
    assert!(!st.is_visible());

    // Static desktop never shows stall overlay
    let mut stat = DisplayTransitionState::new();
    stat.on_session_sample(
        true,
        true,
        "streaming",
        WORK_MODE_EXTENDED,
        10,
        1,
        0,
        1000,
        Some(health(100, 100)),
        None,
    );
    for t in (2000..=12000).step_by(1000) {
        stat.on_session_sample(
            true,
            true,
            "streaming",
            WORK_MODE_EXTENDED,
            10,
            1,
            0,
            t,
            Some(health(100, 100)),
            None,
        );
        assert!(!stat.is_visible());
    }

    // Surface generation invalidation (4 -> 5)
    let mut sg = DisplayTransitionState::new();
    sg.on_surface_generation_changed(4, 1000);
    sg.on_frame_render_committed(4);
    assert_eq!(sg.readiness_stage(), ReadinessStage::RenderCommitted);
    sg.on_surface_generation_changed(5, 2000);
    assert_eq!(sg.readiness_stage(), ReadinessStage::Waiting);
    sg.on_packets_received(4);
    sg.on_decoded_output(4);
    sg.on_frame_render_committed(4);
    sg.on_system_presented(4);
    sg.on_session_sample(
        true,
        true,
        "streaming",
        WORK_MODE_EXTENDED,
        10,
        1,
        1,
        2100,
        Some(health(100, 100)),
        Some(4),
    );
    assert_eq!(sg.readiness_stage(), ReadinessStage::Waiting);
    sg.on_frame_render_committed(5);
    assert_eq!(sg.readiness_stage(), ReadinessStage::RenderCommitted);
    sg.on_system_presented(5);
    assert_eq!(sg.readiness_stage(), ReadinessStage::SystemPresented);

    // Mode switch & non-video modes
    let mut ms = DisplayTransitionState::new();
    ms.begin_mode_switch(WORK_MODE_MIRROR, 5, 1, 2, 1000);
    assert!(ms.is_visible());
    ms.on_session_sample(
        true,
        true,
        "streaming",
        WORK_MODE_EXTENDED,
        5,
        1,
        2,
        1100,
        None,
        None,
    );
    assert!(ms.is_visible());
    ms.on_session_sample(
        true,
        true,
        "streaming",
        WORK_MODE_MIRROR,
        6,
        1,
        3,
        1400,
        None,
        None,
    );
    assert!(!ms.is_visible());

    for non_video in [WORK_MODE_KEYBOARD, WORK_MODE_DRAWING, WORK_MODE_INPUT_SHARE] {
        ms.begin_mode_switch(non_video, 0, 0, 0, 2000);
        assert!(!ms.is_visible());
        ms.on_session_sample(
            true,
            true,
            "awaiting_first_idr",
            non_video,
            0,
            0,
            0,
            2500,
            None,
            None,
        );
        assert!(!ms.is_visible());
        assert_eq!(ms.readiness_stage(), ReadinessStage::InputChannelReady);
    }
}

// ============================================================================
// 8. MicSessionGate (Android complete state machine)
// ============================================================================

#[test]
fn mic_session_gate_races_background_reject_and_dedupe() {
    let mut gate = MicSessionGate::new();
    let r1 = gate.on_host_snapshot(true, 1, 1, true, false, 1);
    assert_eq!(r1.action, HostAction::StartOrRequestPermission);
    let tok = gate.begin_permission_request().expect("token");
    gate.on_transient_pause();
    assert!(gate.is_in_foreground());
    assert_eq!(
        gate.on_permission_result(Some(tok), true, true, 1, 1, true),
        PermissionDecision::StartCapture
    );
    gate.on_capture_started(1, 1, false);
    gate.on_work_mode_changed();
    assert!(gate.is_capture_active());
    assert!(gate.on_true_background());
    assert!(!gate.is_capture_active());

    // Same snapshot in background deduplicates to None
    assert_eq!(
        gate.on_host_snapshot(true, 1, 1, true, false, 1).action,
        HostAction::None
    );
    // New explicit host Start in background emits RejectBackgroundStart once
    assert_eq!(
        gate.on_host_snapshot(true, 1, 2, true, false, 2).action,
        HostAction::RejectBackgroundStart
    );
    assert_eq!(
        gate.on_host_snapshot(true, 1, 2, true, false, 2).action,
        HostAction::None
    );
    // Engine StatusReport(0) reset prevents ghost recording on foreground
    assert_eq!(
        gate.on_host_snapshot(true, 1, 3, false, false, 3).action,
        HostAction::None
    );
    assert!(!gate.on_foreground(true, 1, 3, false, false));

    // Stale denied token from session 1 must not affect session 2
    let s1 = gate.on_host_snapshot(true, 1, 4, true, false, 4);
    assert_eq!(s1.action, HostAction::StartOrRequestPermission);
    let old_tok = gate.begin_permission_request().expect("old token");
    assert_eq!(
        gate.on_host_snapshot(true, 2, 1, true, false, 1).action,
        HostAction::StartOrRequestPermission
    );
    let new_tok = gate.begin_permission_request().expect("new token");
    assert_eq!(
        gate.on_permission_result(Some(old_tok), false, true, 2, 1, true),
        PermissionDecision::IgnoreStale
    );
    assert!(gate.is_permission_pending());
    assert_eq!(
        gate.on_permission_result(Some(new_tok), true, true, 2, 1, true),
        PermissionDecision::StartCapture
    );
}

#[test]
fn mic_session_gate_preserves_local_mute_across_reconfig_and_clears_on_teardown() {
    // 1. Streaming (local_muted=true) -> Reconfiguring (same session/request gen) -> Streaming
    let mut gate = MicSessionGate::new();
    let start = gate.on_host_snapshot_with_connection(true, true, 1, 1, true, false, 1);
    assert_eq!(start.action, HostAction::StartOrRequestPermission);
    assert!(!start.effective_muted);
    gate.on_capture_started(1, 1, start.effective_muted);
    gate.set_local_muted(true);
    assert!(gate.is_local_muted());

    let reconfig = gate.on_host_snapshot_with_connection(true, false, 1, 1, true, false, 1);
    assert_eq!(reconfig.action, HostAction::StopAndClear);
    assert!(reconfig.local_muted);
    assert!(reconfig.effective_muted);
    gate.on_capture_stopped();
    assert!(!gate.is_capture_active());
    assert!(gate.is_local_muted());

    let reconfig_poll = gate.on_host_snapshot_with_connection(true, false, 1, 1, true, false, 2);
    assert_eq!(reconfig_poll.action, HostAction::None);
    assert!(reconfig_poll.effective_muted);

    let resumed = gate.on_host_snapshot_with_connection(true, true, 1, 1, true, false, 2);
    assert_eq!(resumed.action, HostAction::StartOrRequestPermission);
    assert!(resumed.local_muted);
    assert!(resumed.effective_muted);
    assert!(gate.effective_muted(1, 1, false));
    gate.on_capture_started(1, 1, resumed.effective_muted);
    assert!(gate.is_local_muted());

    // Host control update with remote_muted=false must not wipe user local mute
    let host_unmute = gate.on_host_snapshot_with_connection(true, true, 1, 1, true, false, 3);
    assert_eq!(host_unmute.action, HostAction::UpdateMute);
    assert!(host_unmute.local_muted);
    assert!(host_unmute.effective_muted);
    assert!(gate.is_local_muted());

    // Explicit user unmute clears local mute
    gate.set_local_muted(false);
    assert!(!gate.is_local_muted());

    // 2. Remote-only mute clears when host unmutes after reconfig
    let mut remote_only = MicSessionGate::new();
    let rs = remote_only.on_host_snapshot_with_connection(true, true, 2, 1, true, true, 1);
    assert!(rs.effective_muted);
    remote_only.on_capture_started(2, 1, rs.effective_muted);
    remote_only.on_host_snapshot_with_connection(true, false, 2, 1, true, true, 1);
    remote_only.on_capture_stopped();
    let rs_resumed = remote_only.on_host_snapshot_with_connection(true, true, 2, 1, true, false, 2);
    assert!(!rs_resumed.local_muted);
    assert!(!rs_resumed.effective_muted);

    // 3. True disconnect (!connected) clears local mute
    let mut disc = MicSessionGate::new();
    disc.on_host_snapshot_with_connection(true, true, 1, 1, true, false, 1);
    disc.on_capture_started(1, 1, false);
    disc.set_local_muted(true);
    let d_res = disc.on_host_snapshot_with_connection(false, false, 1, 1, true, false, 1);
    assert_eq!(d_res.action, HostAction::StopAndClear);
    assert!(!disc.is_local_muted());
    let after_disc = disc.on_host_snapshot_with_connection(true, true, 1, 1, true, false, 2);
    assert!(!after_disc.local_muted && !after_disc.effective_muted);

    // 4. Host Stop (!mic_requested) during reconfig clears local mute
    let mut stop = MicSessionGate::new();
    stop.on_host_snapshot_with_connection(true, true, 1, 1, true, false, 1);
    stop.on_capture_started(1, 1, false);
    stop.set_local_muted(true);
    stop.on_host_snapshot_with_connection(true, false, 1, 1, true, false, 1);
    stop.on_capture_stopped();
    stop.on_host_snapshot_with_connection(true, false, 1, 2, false, false, 2);
    assert!(!stop.is_local_muted());
    let after_stop = stop.on_host_snapshot_with_connection(true, true, 1, 3, true, false, 3);
    assert!(!after_stop.local_muted && !after_stop.effective_muted);

    // 5. Bumped request_gen during reconfig clears local mute
    let mut req_bump = MicSessionGate::new();
    req_bump.on_host_snapshot_with_connection(true, true, 1, 1, true, false, 1);
    req_bump.on_capture_started(1, 1, false);
    req_bump.set_local_muted(true);
    req_bump.on_host_snapshot_with_connection(true, false, 1, 1, true, false, 1);
    req_bump.on_capture_stopped();
    req_bump.on_host_snapshot_with_connection(true, false, 1, 2, true, false, 2);
    assert!(!req_bump.is_local_muted());
    let after_req_bump =
        req_bump.on_host_snapshot_with_connection(true, true, 1, 2, true, false, 2);
    assert!(!after_req_bump.local_muted && !after_req_bump.effective_muted);

    // 6. Bumped session_gen clears local mute
    let mut sess_bump = MicSessionGate::new();
    sess_bump.on_host_snapshot_with_connection(true, true, 1, 1, true, false, 1);
    sess_bump.on_capture_started(1, 1, false);
    sess_bump.set_local_muted(true);
    let after_sess_bump =
        sess_bump.on_host_snapshot_with_connection(true, true, 2, 1, true, false, 1);
    assert!(!after_sess_bump.local_muted && !after_sess_bump.effective_muted);
    assert!(!sess_bump.is_local_muted());
}

#[test]
fn mic_session_gate_background_during_reconfig_preserves_user_local_mute() {
    // Exact P0-01 regression sequence:
    // Streaming (local_muted=true) -> Reconfiguring (connected=true, streaming=false, same gen)
    // -> on_capture_stopped -> on_true_background (notify_host=false, local_muted STILL true!)
    // -> on_foreground (same gen, streaming=true, host_requested=true, remote_muted=false)
    // -> resume triggers with effective_muted==true && local_muted==true.
    let mut gate = MicSessionGate::new();
    let start = gate.on_host_snapshot_with_connection(true, true, 1, 1, true, false, 1);
    assert_eq!(start.action, HostAction::StartOrRequestPermission);
    gate.on_capture_started(1, 1, start.effective_muted);
    gate.set_local_muted(true);
    assert!(gate.is_local_muted());

    let reconfig = gate.on_host_snapshot_with_connection(true, false, 1, 1, true, false, 1);
    assert_eq!(reconfig.action, HostAction::StopAndClear);
    assert!(reconfig.local_muted && reconfig.effective_muted);
    gate.on_capture_stopped();
    assert!(!gate.is_capture_active());
    assert!(gate.is_local_muted());

    let notify_host = gate.on_true_background();
    assert!(!notify_host);
    // MainActivity.onStop() invokes stopLocalMicCapture -> on_capture_stopped() after on_true_background().
    gate.on_capture_stopped();
    assert!(gate.is_local_muted());
    assert!(gate.effective_muted(1, 1, false));

    // Case 1: Foreground resume on same (session_gen, request_gen) with streaming=true.
    assert!(gate.on_foreground(true, 1, 1, true, false));
    assert!(gate.is_local_muted());
    assert!(gate.effective_muted(1, 1, false));

    // Follow-up snapshot (new seq before capture restart) keeps effective_muted=true.
    let post_fg = gate.on_host_snapshot_with_connection(true, true, 1, 1, true, false, 2);
    assert_eq!(post_fg.action, HostAction::StartOrRequestPermission);
    assert!(post_fg.local_muted && post_fg.effective_muted);
    gate.on_capture_started(1, 1, post_fg.effective_muted);
    assert!(gate.is_local_muted());

    // Case 2: Background during reconfig -> return while STILL reconfiguring.
    gate.on_host_snapshot_with_connection(true, false, 1, 1, true, false, 2);
    gate.on_capture_stopped();
    assert!(!gate.on_true_background());
    gate.on_capture_stopped();
    assert!(gate.is_local_muted());
    assert!(!gate.on_foreground_with_connection(true, false, 1, 1, true, false));
    assert!(gate.is_local_muted());
    let resumed = gate.on_host_snapshot_with_connection(true, true, 1, 1, true, false, 3);
    assert_eq!(resumed.action, HostAction::StartOrRequestPermission);
    assert!(resumed.local_muted && resumed.effective_muted);

    // Case 3: Background snapshot on same gen preserves user local mute.
    let mut bg_live = MicSessionGate::new();
    bg_live.on_host_snapshot_with_connection(true, true, 5, 1, true, false, 1);
    bg_live.on_capture_started(5, 1, false);
    bg_live.set_local_muted(true);
    assert!(bg_live.on_true_background());
    bg_live.on_capture_stopped();
    assert!(bg_live.is_local_muted());
    let bg_snap = bg_live.on_host_snapshot_with_connection(true, true, 5, 1, true, false, 2);
    assert_eq!(bg_snap.action, HostAction::RejectBackgroundStart);
    assert!(bg_snap.local_muted && bg_snap.effective_muted);
    assert!(bg_live.on_foreground(true, 5, 1, true, false));
    assert!(bg_live.is_local_muted() && bg_live.effective_muted(5, 1, false));

    // Case 4: Background -> on_foreground with NEW request_gen clears local_muted.
    let mut new_req = MicSessionGate::new();
    new_req.on_host_snapshot_with_connection(true, true, 6, 1, true, false, 1);
    new_req.on_capture_started(6, 1, false);
    new_req.set_local_muted(true);
    assert!(new_req.on_true_background());
    new_req.on_capture_stopped();
    assert!(new_req.is_local_muted());
    assert!(new_req.on_foreground(true, 6, 2, true, false));
    assert!(!new_req.is_local_muted());
    assert!(!new_req.effective_muted(6, 2, false));
    assert!(new_req.effective_muted(6, 2, true));

    // Case 5: Streaming (local_muted=true) -> Reconfig -> Background -> Host Stop -> Foreground clears local_muted.
    let mut host_stop = MicSessionGate::new();
    host_stop.on_host_snapshot_with_connection(true, true, 7, 1, true, false, 1);
    host_stop.on_capture_started(7, 1, false);
    host_stop.set_local_muted(true);
    host_stop.on_host_snapshot_with_connection(true, false, 7, 1, true, false, 1);
    host_stop.on_capture_stopped();
    assert!(!host_stop.on_true_background());
    host_stop.on_capture_stopped();
    assert!(host_stop.is_local_muted());
    assert!(!host_stop.on_foreground(true, 7, 2, false, false));
    assert!(!host_stop.is_local_muted());
    assert!(!host_stop.effective_muted(7, 2, false));
}

// ============================================================================
// 9. VibePttController (Sans-IO)
// ============================================================================

struct SansIoHarness {
    now: i64,
    ctrl: VibePttController,
    timers: BTreeMap<(i64, u64), ()>,
    events: Vec<(i64, PttAction)>,
}

impl SansIoHarness {
    fn new(gap_ms: i64) -> Self {
        Self {
            now: 0,
            ctrl: VibePttController::with_double_tap_gap_ms(gap_ms),
            timers: BTreeMap::new(),
            events: Vec::new(),
        }
    }

    fn apply(&mut self, actions: Vec<PttAction>) {
        for act in actions {
            match act {
                PttAction::ScheduleTimer { id, delay_ms, .. } => {
                    self.timers.insert((self.now + delay_ms.max(0), id), ());
                }
                PttAction::CancelTimer { id } => {
                    self.timers.retain(|&(_, tid), _| tid != id);
                }
                _ => {}
            }
            self.events.push((self.now, act));
        }
    }

    fn advance_by(&mut self, delta: i64) {
        let target = self.now + delta;
        while let Some((&(at, id), _)) = self.timers.first_key_value() {
            if at > target {
                break;
            }
            self.timers.remove(&(at, id));
            self.now = at;
            let actions = self.ctrl.on_timer_fired(id);
            self.apply(actions);
        }
        self.now = target;
    }

    fn has_pending_timers(&self) -> bool {
        !self.timers.is_empty()
    }
}

#[test]
fn vibe_ptt_hold_zone_and_clamping() {
    assert_eq!(ptt::DEFAULT_DOUBLE_TAP_GAP_MS, 70);
    assert_eq!(ptt::clamp_tail_hold_ms(10), 80);
    assert_eq!(ptt::clamp_tail_hold_ms(999), 500);
    assert_eq!(ptt::resolve_hold_zone(0.0, 0.0), PttZone::Normal);
    assert_eq!(ptt::resolve_hold_zone(-56.0, 0.0), PttZone::Cancel);
    assert_eq!(ptt::resolve_hold_zone(56.0, 0.0), PttZone::Send);
    assert_eq!(ptt::resolve_hold_zone(-60.0, -80.0), PttZone::Lock);
    assert_eq!(ptt::resolve_hold_zone(-90.0, -60.0), PttZone::Cancel);
}

#[test]
fn vibe_ptt_hold_autosend_cancel_lock_and_no_pre_delay_without_mic() {
    let hk = HotkeyConfig {
        mod_mask: 0,
        hid_usage: 0xE6,
        trigger_mode: TriggerMode::Hold,
    };

    // With phone mic: 40ms pre-key delay + 200ms tail hold
    let mut h = SansIoHarness::new(ptt::DEFAULT_DOUBLE_TAP_GAP_MS);
    let a = h.ctrl.start_press(PttStartOptions::with_defaults(hk, true));
    h.apply(a);
    assert!(h
        .events
        .contains(&(0, PttAction::SetMicMuted { muted: false })));
    h.advance_by(39);
    assert!(!h
        .events
        .iter()
        .any(|(_, e)| matches!(e, PttAction::KeyDown { .. })));
    h.advance_by(1);
    assert!(h.events.contains(&(
        40,
        PttAction::KeyDown {
            mod_mask: 0,
            hid_usage: 0xE6,
        }
    )));
    let rel = h.ctrl.release_press();
    h.apply(rel);
    assert_eq!(h.ctrl.state(), PttState::TailHold);
    h.advance_by(200);
    assert_eq!(h.ctrl.state(), PttState::Idle);
    assert!(h.events.contains(&(
        240,
        PttAction::KeyUp {
            mod_mask: 0,
            hid_usage: 0xE6,
        }
    )));
    assert!(h
        .events
        .contains(&(240, PttAction::SetMicMuted { muted: true })));

    // Without phone mic: 0ms start delay, zero mic mute/unmute
    let mut d = SansIoHarness::new(ptt::DEFAULT_DOUBLE_TAP_GAP_MS);
    let a2 = d
        .ctrl
        .start_press(PttStartOptions::with_defaults(hk, false));
    d.apply(a2);
    assert!(d.events.contains(&(
        0,
        PttAction::KeyDown {
            mod_mask: 0,
            hid_usage: 0xE6,
        }
    )));
    assert!(!d
        .events
        .iter()
        .any(|(_, e)| matches!(e, PttAction::SetMicMuted { .. })));

    // Right swipe auto-send: tail + auto_send_delay + Enter
    let mut s = SansIoHarness::new(ptt::DEFAULT_DOUBLE_TAP_GAP_MS);
    let a3 = s.ctrl.start_press(PttStartOptions::with_defaults(hk, true));
    s.apply(a3);
    s.advance_by(60);
    let (_, drag_a) = s.ctrl.update_drag(70.0, 0.0);
    s.apply(drag_a);
    let rel3 = s.ctrl.release_press();
    s.apply(rel3);
    s.advance_by(200);
    assert_eq!(s.ctrl.state(), PttState::AutoSending);
    s.advance_by(350);
    assert_eq!(s.ctrl.state(), PttState::Idle);
    assert!(s.events.contains(&(
        610,
        PttAction::KeyDown {
            mod_mask: 0,
            hid_usage: ptt::HID_ENTER,
        }
    )));
}

#[test]
fn vibe_ptt_double_tap_stopping_queue_and_sync_abort() {
    let hk = HotkeyConfig {
        mod_mask: 0,
        hid_usage: 0xFF,
        trigger_mode: TriggerMode::DoubleTapToggle,
    };

    // Android 55ms gap: quick re-press mid stop double-tap queues next session (2+2+2 = 6 downs)
    let mut h55 = SansIoHarness::new(55);
    let a = h55
        .ctrl
        .start_press(PttStartOptions::with_defaults(hk, false));
    h55.apply(a);
    h55.advance_by(100);
    let rel = h55.ctrl.release_press();
    h55.apply(rel);
    h55.advance_by(210); // t=310: 1st stop tap at 300, state=Stopping, 2nd stop tap due at 355
    assert_eq!(h55.ctrl.state(), PttState::Stopping);
    let q = h55
        .ctrl
        .start_press(PttStartOptions::with_defaults(hk, false));
    h55.apply(q);
    h55.advance_by(150);
    let downs = h55
        .events
        .iter()
        .filter(|(_, e)| {
            matches!(
                e,
                PttAction::KeyDown {
                    hid_usage: 0xFF,
                    ..
                }
            )
        })
        .count();
    assert_eq!(downs, 6);

    // HarmonyOS 90ms gap: cancel during start gap completes start tap 2 + stop pair + Esc
    let mut h90 = SansIoHarness::new(90);
    let a90 = h90
        .ctrl
        .start_press(PttStartOptions::with_defaults(hk, true));
    h90.apply(a90);
    h90.advance_by(60); // 1st start tap at 40, 2nd pending at 130
    let (_, drag) = h90.ctrl.update_drag(-70.0, 0.0);
    h90.apply(drag);
    let c90 = h90.ctrl.release_press();
    h90.apply(c90);
    assert_eq!(h90.ctrl.state(), PttState::Stopping);
    assert!(h90
        .events
        .iter()
        .any(|(_, e)| matches!(e, PttAction::SetMicMuted { muted: true })));
    h90.advance_by(70 + 90);
    assert_eq!(h90.ctrl.state(), PttState::Idle);
    assert!(h90.events.iter().any(|(_, e)| matches!(
        e,
        PttAction::KeyDown {
            hid_usage: ptt::HID_ESC,
            ..
        }
    )));

    // Synchronous abort_safety completes cleanly with zero pending timers
    let mut ab = SansIoHarness::new(70);
    let aa = ab
        .ctrl
        .start_press(PttStartOptions::with_defaults(hk, true));
    ab.apply(aa);
    ab.advance_by(40 + 70);
    let abort_acts = ab.ctrl.abort_safety(true);
    ab.apply(abort_acts);
    assert_eq!(ab.ctrl.state(), PttState::Idle);
    assert!(!ab.has_pending_timers());
    assert!(ab
        .events
        .iter()
        .any(|(_, e)| matches!(e, PttAction::ReleaseAll)));
    assert!(ab
        .events
        .iter()
        .any(|(_, e)| matches!(e, PttAction::SetMicMuted { muted: true })));
}

#[test]
fn canvas_gesture_stylus_window_quick_tap_and_resting_fingers() {
    let mut rec = CanvasGestureRecognizer::new();
    rec.set_config(true, ACTIVATION_STYLUS_WINDOW, true);
    assert!(!rec.is_display_shortcut_gate_open(1000));
    rec.record_stylus_activity(10_000);
    assert!(rec.is_display_shortcut_gate_open(10_000));
    assert!(rec.is_display_shortcut_gate_open(20_000));
    assert!(!rec.is_display_shortcut_gate_open(20_001));

    rec.set_config(true, ACTIVATION_ALWAYS, true);
    rec.clear_stylus_activity();
    assert!(rec.is_display_shortcut_gate_open(50_000));

    // Quick (<70ms) single-finger tap replays DOWN then UP in Display mode
    let mut out = Vec::new();
    rec.process_touch_frame(
        &frame(
            4000,
            1000.0,
            500.0,
            &[finger(0, PHASE_DOWN, 250.0, 125.0)],
            false,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    assert!(out.is_empty());
    rec.process_touch_frame(
        &frame(
            4045,
            1000.0,
            500.0,
            &[finger(0, PHASE_UP, 251.0, 126.0)],
            false,
            false,
            false,
            -1,
        ),
        &mut out,
    );
    assert_eq!(out.len(), 2);

    // Resting 2 fingers lifting after penTipDown must NOT cold-start Undo
    out.clear();
    rec.process_touch_frame(
        &frame(
            5000,
            1000.0,
            600.0,
            &[
                finger(0, PHASE_DOWN, 300.0, 300.0),
                finger(1, PHASE_DOWN, 380.0, 300.0),
            ],
            true,
            true,
            true,
            -1,
        ),
        &mut out,
    );
    rec.process_touch_frame(
        &frame(
            5020,
            1000.0,
            600.0,
            &[
                finger(0, PHASE_MOVE, 301.0, 300.0),
                finger(1, PHASE_MOVE, 381.0, 300.0),
            ],
            true,
            false,
            false,
            5015,
        ),
        &mut out,
    );
    rec.process_touch_frame(
        &frame(
            5090,
            1000.0,
            600.0,
            &[
                finger(0, PHASE_UP, 301.0, 300.0),
                finger(1, PHASE_UP, 381.0, 300.0),
            ],
            true,
            false,
            false,
            5015,
        ),
        &mut out,
    );
    assert!(out.is_empty());
    assert!(rec.is_idle());
}

#[test]
fn vibe_ptt_early_release_lock_and_abort_variants() {
    let hk_hold = HotkeyConfig {
        mod_mask: 0,
        hid_usage: 0xFF,
        trigger_mode: TriggerMode::Hold,
    };

    // Early release before 40ms pre-key fires zero dictation keys & zero Enter
    let mut e = SansIoHarness::new(ptt::DEFAULT_DOUBLE_TAP_GAP_MS);
    let a = e
        .ctrl
        .start_press(PttStartOptions::with_defaults(hk_hold, true));
    e.apply(a);
    e.advance_by(15);
    let (_, drag) = e.ctrl.update_drag(70.0, 0.0);
    e.apply(drag);
    let rel = e.ctrl.release_press();
    e.apply(rel);
    e.advance_by(1000);
    assert_eq!(e.ctrl.state(), PttState::Idle);
    assert!(!e.has_pending_timers());
    assert!(!e
        .events
        .iter()
        .any(|(_, act)| matches!(act, PttAction::KeyDown { .. })));

    // Up-swipe lock -> finish_locked(true) / cancel_locked
    let mut lk = SansIoHarness::new(ptt::DEFAULT_DOUBLE_TAP_GAP_MS);
    let a2 = lk
        .ctrl
        .start_press(PttStartOptions::with_defaults(hk_hold, true));
    lk.apply(a2);
    lk.advance_by(40);
    let (_, drag2) = lk.ctrl.update_drag(0.0, -70.0);
    lk.apply(drag2);
    let rel2 = lk.ctrl.release_press();
    lk.apply(rel2);
    assert_eq!(lk.ctrl.state(), PttState::Locked);
    let fl = lk.ctrl.finish_locked(true);
    lk.apply(fl);
    lk.advance_by(550);
    assert_eq!(lk.ctrl.state(), PttState::Idle);
    assert!(lk.events.iter().any(|(_, act)| matches!(
        act,
        PttAction::KeyDown {
            mod_mask: 0,
            hid_usage: ptt::HID_ENTER,
        }
    )));

    // abort_safety(false) during start gap cancels 2nd start tap with zero leaked timers
    let hk_dbl = HotkeyConfig {
        mod_mask: 0,
        hid_usage: 0xFF,
        trigger_mode: TriggerMode::DoubleTapToggle,
    };
    let mut ab = SansIoHarness::new(90);
    let a3 = ab
        .ctrl
        .start_press(PttStartOptions::with_defaults(hk_dbl, true));
    ab.apply(a3);
    ab.advance_by(60);
    let pre = ab
        .events
        .iter()
        .filter(|(_, act)| matches!(act, PttAction::KeyDown { .. }))
        .count();
    let ab_acts = ab.ctrl.abort_safety(false);
    ab.apply(ab_acts);
    assert!(!ab.has_pending_timers());
    ab.advance_by(500);
    let post = ab
        .events
        .iter()
        .filter(|(_, act)| matches!(act, PttAction::KeyDown { .. }))
        .count();
    assert_eq!(pre, post);
    assert_eq!(ab.ctrl.state(), PttState::Idle);
}
