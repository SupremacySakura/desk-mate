use std::ptr;
use std::sync::Arc;
use std::thread;

use deskmate_mobile_core::cabi::*;
use deskmate_mobile_core::canvas_gesture::{PHASE_DOWN, PHASE_MOVE, PHASE_UP};
use deskmate_mobile_core::mini_json::{self, JsonValue, MAX_JSON_DEPTH, MAX_JSON_LENGTH};
use deskmate_mobile_core::pen_routing::{
    PEN_FLAG_DRAWING_TABLET_SURFACE, PEN_FLAG_ERASER, PEN_FLAG_IN_RANGE, PEN_FLAG_TIP_DOWN,
    PEN_PHASE_CANCEL, PEN_PHASE_DOWN, PEN_PHASE_HOVER_ENTER, PEN_PHASE_MOVE, PEN_PHASE_UP,
};
use deskmate_mobile_core::vibe_coding::HID_RALT;
use deskmate_mobile_core::vibe_ptt::{DEFAULT_DOUBLE_TAP_GAP_MS, HID_ESC, PRE_KEY_DELAY_MS};

fn call_json(op: &str, req: &str) -> JsonValue {
    let api = unsafe { &*dm_mobile_core_v1() };
    let mut out_len: usize = 0;
    let ptr = unsafe {
        (api.invoke_json)(
            op.as_ptr(),
            op.len(),
            if req.is_empty() {
                ptr::null()
            } else {
                req.as_ptr()
            },
            req.len(),
            &mut out_len,
        )
    };
    assert!(!ptr.is_null(), "invoke_json returned null for op={op}");
    assert!(out_len > 0, "invoke_json returned empty buffer for op={op}");
    let slice = unsafe { std::slice::from_raw_parts(ptr, out_len) };
    let text = std::str::from_utf8(slice).expect("response must be valid UTF-8");
    let parsed = mini_json::parse(text).expect("response must be valid RFC 8259 JSON");
    unsafe { (api.free_string)(ptr, out_len) };
    parsed
}

fn unwrap_ok(val: &JsonValue) -> &std::collections::BTreeMap<String, JsonValue> {
    let root = val.as_object().expect("envelope must be object");
    assert_eq!(
        root.get("ok").and_then(JsonValue::as_bool),
        Some(true),
        "expected ok=true, got: {}",
        mini_json::to_json_string(val)
    );
    let data = root.get("data").expect("envelope must have data");
    data.as_object().expect("data must be object")
}

fn unwrap_ok_val(val: &JsonValue) -> &JsonValue {
    let root = val.as_object().expect("envelope must be object");
    assert_eq!(
        root.get("ok").and_then(JsonValue::as_bool),
        Some(true),
        "expected ok=true, got: {}",
        mini_json::to_json_string(val)
    );
    root.get("data").expect("envelope must have data")
}

fn assert_err(val: &JsonValue, expected_code: &str) {
    let root = val.as_object().expect("envelope must be object");
    assert_eq!(
        root.get("ok").and_then(JsonValue::as_bool),
        Some(false),
        "expected ok=false, got: {}",
        mini_json::to_json_string(val)
    );
    assert_eq!(
        root.get("code").and_then(JsonValue::as_str),
        Some(expected_code),
        "unexpected error code: {}",
        mini_json::to_json_string(val)
    );
}

#[test]
fn function_table_is_versioned_and_populated() {
    let ptr = dm_mobile_core_v1();
    assert!(!ptr.is_null());
    let api = unsafe { &*ptr };
    assert_eq!(api.abi_version, DM_MOBILE_CORE_ABI_VERSION);
    assert_eq!(
        api.struct_size as usize,
        std::mem::size_of::<MobileCoreApi>()
    );
}

#[test]
fn hot_path_pressure_eval_handles_presets_custom_gamma_and_non_finite() {
    let api = unsafe { &*dm_mobile_core_v1() };
    // Linear 1:1
    assert!(((api.pressure_eval)(1, 1.0, 0.0, 0.0, 0.0, 0.0, 0.5) - 0.5).abs() < 1e-5);
    // Linear + gamma
    assert!(((api.pressure_eval)(1, 2.0, 0.0, 0.0, 0.0, 0.0, 0.5) - 0.25).abs() < 1e-5);
    // Soft > Linear > Firm at midpoint
    let soft = (api.pressure_eval)(0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.5);
    let linear = (api.pressure_eval)(1, 1.0, 0.0, 0.0, 0.0, 0.0, 0.5);
    let firm = (api.pressure_eval)(2, 1.0, 0.0, 0.0, 0.0, 0.0, 0.5);
    assert!(
        soft > linear && linear > firm,
        "soft={soft} linear={linear} firm={firm}"
    );
    // Custom matching Soft preset control points
    let custom_soft = (api.pressure_eval)(3, 1.0, 0.20, 0.55, 0.55, 0.90, 0.5);
    assert!((custom_soft - soft).abs() < 1e-4);
    // Unknown mode falls back safely to linear
    assert!(((api.pressure_eval)(99, 1.0, 0.0, 0.0, 0.0, 0.0, 0.4) - 0.4).abs() < 1e-5);
    // NaN / Inf / out-of-range clamping
    assert_eq!(
        (api.pressure_eval)(0, 1.0, 0.0, 0.0, 0.0, 0.0, f32::NAN),
        0.0
    );
    assert_eq!(
        (api.pressure_eval)(0, 1.0, 0.0, 0.0, 0.0, 0.0, f32::INFINITY),
        0.0
    );
    assert_eq!(
        (api.pressure_eval)(0, 1.0, 0.0, 0.0, 0.0, 0.0, f32::NEG_INFINITY),
        0.0
    );
    assert_eq!((api.pressure_eval)(0, 1.0, 0.0, 0.0, 0.0, 0.0, -0.5), 0.0);
    assert_eq!((api.pressure_eval)(0, 1.0, 0.0, 0.0, 0.0, 0.0, 2.5), 1.0);
    // Non-finite gamma / control points do not produce NaN
    let safe = (api.pressure_eval)(3, f32::NAN, f32::NAN, f32::INFINITY, -10.0, 10.0, 0.5);
    assert!(safe.is_finite() && (0.0..=1.0).contains(&safe));
}

#[test]
fn hot_path_pen_router_routes_recovers_hover_and_cancels() {
    let api = unsafe { &*dm_mobile_core_v1() };
    let router = (api.pen_router_create)();
    assert!(!router.is_null());

    // Active rect computation
    let mut rect = DmSurfaceRect::default();
    let rc = unsafe { (api.pen_compute_active_rect)(1000.0, 800.0, 1600, 800, 1, 0.0, &mut rect) };
    assert_eq!(rc, DM_MC_OK);
    assert!((rect.width - 1000.0).abs() < 1e-3);
    assert!((rect.height - 500.0).abs() < 1e-3);
    assert!((rect.top - 150.0).abs() < 1e-3);

    // Enable software eraser + soft pressure curve
    let cfg = DmPenConfig {
        software_eraser: 1,
        software_barrel_secondary: 0,
        pressure_mode: 0,
        ..DmPenConfig::default()
    };
    assert_eq!(
        unsafe { (api.pen_router_set_config)(router, &cfg) },
        DM_MC_OK
    );

    // Down event with surface mapping + Android radian tilt
    let mut out = DmPenRouteOutput::default();
    let down = DmPenRouteInput {
        phase: PEN_PHASE_DOWN,
        now_ms: 1000,
        raw_x: 500.0,
        raw_y: 400.0,
        raw_pressure: 0.5,
        tilt_x: 0.5,
        tilt_y: 0.0,
        twist_deg: -10.0,
        surface: rect,
        use_surface_rect: 1,
        tilt_is_android_rad: 1,
        is_drawing_tablet_surface: 1,
        ..DmPenRouteInput::default()
    };
    assert_eq!(
        unsafe { (api.pen_router_route)(router, &down, &mut out) },
        DM_MC_OK
    );
    assert_eq!(out.packet_count, 1);
    assert_eq!(out.pen_down, 1);
    assert_eq!(out.suppress_single_finger, 1);
    assert_eq!(out.suppress_multi_finger, 1);
    let p0 = out.packets[0];
    assert_eq!(p0.phase, PEN_PHASE_DOWN);
    assert_ne!(p0.flags & PEN_FLAG_TIP_DOWN, 0);
    assert_ne!(p0.flags & PEN_FLAG_ERASER, 0);
    assert_ne!(p0.flags & PEN_FLAG_DRAWING_TABLET_SURFACE, 0);
    assert!((p0.nx - 0.5).abs() < 1e-4);
    assert!((p0.ny - 0.5).abs() < 1e-4);
    assert!(p0.pressure > 0.5);
    assert!((p0.twist - 350.0).abs() < 1e-3);
    assert!(p0.tilt_y.abs() > 20.0);

    // Hover enter while pen_down emits recovery UP + HOVER_ENTER (2 packets)
    let hover = DmPenRouteInput {
        phase: PEN_PHASE_HOVER_ENTER,
        now_ms: 1020,
        raw_x: 0.5,
        raw_y: 0.5,
        ..DmPenRouteInput::default()
    };
    assert_eq!(
        unsafe { (api.pen_router_route)(router, &hover, &mut out) },
        DM_MC_OK
    );
    assert_eq!(out.packet_count, 2);
    assert_eq!(out.packets[0].phase, PEN_PHASE_UP);
    assert_ne!(out.packets[0].flags & PEN_FLAG_IN_RANGE, 0);
    assert_eq!(out.packets[0].flags & PEN_FLAG_TIP_DOWN, 0);
    assert_eq!(out.packets[1].phase, PEN_PHASE_HOVER_ENTER);

    // Cancel while hovering emits CANCEL
    let cancel = DmPenRouteInput {
        now_ms: 1050,
        is_drawing_tablet_surface: 1,
        cancel_active: 1,
        ..DmPenRouteInput::default()
    };
    assert_eq!(
        unsafe { (api.pen_router_route)(router, &cancel, &mut out) },
        DM_MC_OK
    );
    assert_eq!(out.packet_count, 1);
    assert_eq!(out.packets[0].phase, PEN_PHASE_CANCEL);

    // Non-finite input produces safe finite outputs
    let nan_in = DmPenRouteInput {
        phase: PEN_PHASE_MOVE,
        now_ms: 1060,
        raw_x: f32::NAN,
        raw_y: f32::INFINITY,
        raw_pressure: f32::NAN,
        tilt_x: f32::NEG_INFINITY,
        tilt_y: f32::NAN,
        twist_deg: f32::INFINITY,
        ..DmPenRouteInput::default()
    };
    assert_eq!(
        unsafe { (api.pen_router_route)(router, &nan_in, &mut out) },
        DM_MC_OK
    );
    assert!(out.packets[0].nx.is_finite());
    assert!(out.packets[0].ny.is_finite());
    assert!(out.packets[0].pressure.is_finite());
    assert!(out.packets[0].twist.is_finite());

    assert_eq!(unsafe { (api.pen_router_reset)(router) }, DM_MC_OK);
    unsafe { (api.pen_router_destroy)(router) };
}

#[test]
fn hot_path_canvas_gesture_supports_tap_undo_pan_and_buffer_check() {
    let api = unsafe { &*dm_mobile_core_v1() };
    let g = (api.canvas_gesture_create)();
    assert!(!g.is_null());

    assert_eq!(
        unsafe { (api.canvas_gesture_set_activation_mode)(g, 1, 1, 1, 0) },
        DM_MC_OK
    );
    assert_eq!(
        unsafe { (api.canvas_gesture_record_stylus)(g, 1000, 0.5, 0.5) },
        DM_MC_OK
    );

    // Two-finger tap -> Undo shortcut (macOS Cmd+Z)
    let down_pts = [
        DmGesturePointerInput {
            id: 1,
            phase: PHASE_DOWN,
            x_dp: 200.0,
            y_dp: 200.0,
            major_dp: 10.0,
            normalized_size: 0.05,
            canceled: 0,
        },
        DmGesturePointerInput {
            id: 2,
            phase: PHASE_DOWN,
            x_dp: 280.0,
            y_dp: 200.0,
            major_dp: 10.0,
            normalized_size: 0.05,
            canceled: 0,
        },
    ];
    let frame_down = DmGestureFrameInput {
        now_ms: 1010,
        surface_width_dp: 1000.0,
        surface_height_dp: 600.0,
        inputs: down_pts.as_ptr(),
        input_count: down_pts.len(),
        is_drawing_tablet_surface: 1,
        pen_in_range: 0,
        pen_tip_down: 0,
        pen_last_inactive_at_ms: 0,
        global_cancel: 0,
    };
    let mut out = [DmGestureOutputEvent::default(); 8];
    let mut out_count = 0usize;
    assert_eq!(
        unsafe {
            (api.canvas_gesture_process)(
                g,
                &frame_down,
                out.as_mut_ptr(),
                out.len(),
                &mut out_count,
            )
        },
        DM_MC_OK
    );

    let up_pts = [
        DmGesturePointerInput {
            phase: PHASE_UP,
            ..down_pts[0]
        },
        DmGesturePointerInput {
            phase: PHASE_UP,
            ..down_pts[1]
        },
    ];
    let frame_up = DmGestureFrameInput {
        now_ms: 1090,
        inputs: up_pts.as_ptr(),
        input_count: up_pts.len(),
        ..frame_down
    };
    assert_eq!(
        unsafe {
            (api.canvas_gesture_process)(g, &frame_up, out.as_mut_ptr(), out.len(), &mut out_count)
        },
        DM_MC_OK
    );
    assert_eq!(out_count, 1);
    assert_eq!(out[0].kind, DM_GESTURE_OUT_SHORTCUT);
    assert_eq!(out[0].action, 0); // Undo
    assert_eq!(out[0].hid_usage, 0x1D); // Z

    // Two-finger pan in drawing tablet mode -> trackpad events; test buffer too small
    let frame_pan_down = DmGestureFrameInput {
        now_ms: 2000,
        ..frame_down
    };
    assert_eq!(
        unsafe {
            (api.canvas_gesture_process)(
                g,
                &frame_pan_down,
                out.as_mut_ptr(),
                out.len(),
                &mut out_count,
            )
        },
        DM_MC_OK
    );
    let move_pts = [
        DmGesturePointerInput {
            phase: PHASE_MOVE,
            x_dp: 240.0,
            y_dp: 240.0,
            ..down_pts[0]
        },
        DmGesturePointerInput {
            phase: PHASE_MOVE,
            x_dp: 320.0,
            y_dp: 240.0,
            ..down_pts[1]
        },
    ];
    let frame_pan_move = DmGestureFrameInput {
        now_ms: 2050,
        inputs: move_pts.as_ptr(),
        input_count: move_pts.len(),
        ..frame_down
    };
    let rc_small = unsafe {
        (api.canvas_gesture_process)(g, &frame_pan_move, out.as_mut_ptr(), 1, &mut out_count)
    };
    assert_eq!(rc_small, DM_MC_ERR_BUFFER_TOO_SMALL);
    assert!(out_count > 1);

    // Reset with emit_cancel emits TrackpadCancel
    let rc_reset =
        unsafe { (api.canvas_gesture_reset)(g, 1, out.as_mut_ptr(), out.len(), &mut out_count) };
    assert_eq!(rc_reset, DM_MC_OK);
    assert_eq!(out_count, 1);
    assert_eq!(out[0].kind, DM_GESTURE_OUT_TRACKPAD_CANCEL);

    // Absurd input_count rejected safely
    let bad_frame = DmGestureFrameInput {
        input_count: 999,
        ..frame_down
    };
    assert_eq!(
        unsafe {
            (api.canvas_gesture_process)(g, &bad_frame, out.as_mut_ptr(), out.len(), &mut out_count)
        },
        DM_MC_ERR_INVALID_ARG
    );

    unsafe { (api.canvas_gesture_destroy)(g) };
}

#[test]
fn hot_path_vibe_ptt_handles_phone_mic_drag_lock_and_timers() {
    let api = unsafe { &*dm_mobile_core_v1() };
    let ptt = (api.vibe_ptt_create)(DEFAULT_DOUBLE_TAP_GAP_MS);
    assert!(!ptt.is_null());

    let mut snap = DmPttStateSnapshot::default();
    let mut acts = [DmPttAction::default(); 16];
    let mut count = 0usize;

    let start = DmPttEvent {
        kind: DM_PTT_EVENT_START,
        trigger_mode: 0, // Hold
        using_phone_mic: 1,
        cancel_sends_esc: 1,
        mod_mask: 0,
        hid_usage: HID_RALT,
        tail_hold_ms: 200,
        auto_send_delay_ms: 350,
        ..DmPttEvent::default()
    };
    assert_eq!(
        unsafe {
            (api.vibe_ptt_step)(
                ptt,
                &start,
                &mut snap,
                acts.as_mut_ptr(),
                acts.len(),
                &mut count,
            )
        },
        DM_MC_OK
    );
    assert_eq!(snap.state, 1); // Holding
    assert_eq!(snap.is_active, 1);
    let pre_timer = acts[..count]
        .iter()
        .find(|a| a.kind == DM_PTT_ACT_SCHEDULE_TIMER && a.timer_kind == 0)
        .expect("phone mic must schedule PreKeyStart timer");
    assert_eq!(pre_timer.delay_ms, PRE_KEY_DELAY_MS);
    let pre_timer_id = pre_timer.timer_id;

    // Fire pre-key timer -> KeyDown emitted
    let tick = DmPttEvent {
        kind: DM_PTT_EVENT_TICK,
        timer_id: pre_timer_id,
        ..DmPttEvent::default()
    };
    assert_eq!(
        unsafe {
            (api.vibe_ptt_step)(
                ptt,
                &tick,
                &mut snap,
                acts.as_mut_ptr(),
                acts.len(),
                &mut count,
            )
        },
        DM_MC_OK
    );
    assert_eq!(snap.is_dictation_started, 1);
    assert!(acts[..count]
        .iter()
        .any(|a| a.kind == DM_PTT_ACT_KEY_DOWN && a.hid_usage == HID_RALT));

    // Drag up into Lock zone and release -> Locked
    let move_lock = DmPttEvent {
        kind: DM_PTT_EVENT_MOVE,
        dx: 0.0,
        dy: -80.0,
        ..DmPttEvent::default()
    };
    assert_eq!(
        unsafe {
            (api.vibe_ptt_step)(
                ptt,
                &move_lock,
                &mut snap,
                acts.as_mut_ptr(),
                acts.len(),
                &mut count,
            )
        },
        DM_MC_OK
    );
    assert_eq!(snap.zone, 2); // Lock
    assert_eq!(snap.zone_changed, 1);

    let end = DmPttEvent {
        kind: DM_PTT_EVENT_END,
        ..DmPttEvent::default()
    };
    assert_eq!(
        unsafe {
            (api.vibe_ptt_step)(
                ptt,
                &end,
                &mut snap,
                acts.as_mut_ptr(),
                acts.len(),
                &mut count,
            )
        },
        DM_MC_OK
    );
    assert_eq!(snap.state, 2); // Locked

    // Cancel locked -> Idle + KeyUp + Esc
    let cancel = DmPttEvent {
        kind: DM_PTT_EVENT_CANCEL,
        ..DmPttEvent::default()
    };
    assert_eq!(
        unsafe {
            (api.vibe_ptt_step)(
                ptt,
                &cancel,
                &mut snap,
                acts.as_mut_ptr(),
                acts.len(),
                &mut count,
            )
        },
        DM_MC_OK
    );
    assert_eq!(snap.state, 0); // Idle
    assert!(acts[..count]
        .iter()
        .any(|a| a.kind == DM_PTT_ACT_KEY_DOWN && a.hid_usage == HID_ESC));

    // Buffer too small
    assert_eq!(
        unsafe { (api.vibe_ptt_reset)(ptt, 1, &mut snap, acts.as_mut_ptr(), 0, &mut count) },
        DM_MC_ERR_BUFFER_TOO_SMALL
    );
    assert!(count > 0);

    // Invalid event kind
    let bad = DmPttEvent {
        kind: 250,
        ..DmPttEvent::default()
    };
    assert_eq!(
        unsafe {
            (api.vibe_ptt_step)(
                ptt,
                &bad,
                &mut snap,
                acts.as_mut_ptr(),
                acts.len(),
                &mut count,
            )
        },
        DM_MC_ERR_INVALID_ARG
    );

    unsafe { (api.vibe_ptt_destroy)(ptt) };
}

#[test]
fn hot_path_mic_gate_enforces_tokens_and_background_stop() {
    let api = unsafe { &*dm_mobile_core_v1() };
    let gate = (api.mic_gate_create)();
    assert!(!gate.is_null());
    let mut out = DmMicGateOutput::default();

    let snap = DmMicGateInput {
        op: DM_MIC_OP_HOST_SNAPSHOT,
        streaming: 1,
        host_requested: 1,
        remote_muted: 0,
        live_session_gen: 1,
        live_host_request_gen: 1,
        control_seq: 1,
        ..DmMicGateInput::default()
    };
    assert_eq!(
        unsafe { (api.mic_gate_step)(gate, &snap, &mut out) },
        DM_MC_OK
    );
    assert_eq!(out.host_action, 1); // StartOrRequestPermission

    let begin_perm = DmMicGateInput {
        op: DM_MIC_OP_BEGIN_PERMISSION_REQUEST,
        ..DmMicGateInput::default()
    };
    assert_eq!(
        unsafe { (api.mic_gate_step)(gate, &begin_perm, &mut out) },
        DM_MC_OK
    );
    assert_eq!(out.has_token, 1);
    let tok_local = out.token_local_gen;

    let perm_ok = DmMicGateInput {
        op: DM_MIC_OP_PERMISSION_RESULT,
        has_token: 1,
        granted: 1,
        streaming: 1,
        host_requested: 1,
        live_session_gen: 1,
        live_host_request_gen: 1,
        token_local_gen: tok_local,
        token_session_gen: 1,
        token_host_request_gen: 1,
        ..DmMicGateInput::default()
    };
    assert_eq!(
        unsafe { (api.mic_gate_step)(gate, &perm_ok, &mut out) },
        DM_MC_OK
    );
    assert_eq!(out.permission_decision, 1); // StartCapture

    let started = DmMicGateInput {
        op: DM_MIC_OP_CAPTURE_STARTED,
        live_session_gen: 1,
        live_host_request_gen: 1,
        local_muted: 0,
        ..DmMicGateInput::default()
    };
    assert_eq!(
        unsafe { (api.mic_gate_step)(gate, &started, &mut out) },
        DM_MC_OK
    );
    assert_eq!(out.capture_active, 1);

    // Work mode change preserves mic capture
    let mode_chg = DmMicGateInput {
        op: DM_MIC_OP_WORK_MODE_CHANGED,
        ..DmMicGateInput::default()
    };
    assert_eq!(
        unsafe { (api.mic_gate_step)(gate, &mode_chg, &mut out) },
        DM_MC_OK
    );
    assert_eq!(out.capture_active, 1);

    // True background stops capture
    let bg = DmMicGateInput {
        op: DM_MIC_OP_TRUE_BACKGROUND,
        ..DmMicGateInput::default()
    };
    assert_eq!(
        unsafe { (api.mic_gate_step)(gate, &bg, &mut out) },
        DM_MC_OK
    );
    assert_eq!(out.bool_result, 1);
    assert_eq!(out.capture_active, 0);
    assert_eq!(out.in_foreground, 0);

    // Invalid op
    let bad = DmMicGateInput {
        op: 99,
        ..DmMicGateInput::default()
    };
    assert_eq!(
        unsafe { (api.mic_gate_step)(gate, &bad, &mut out) },
        DM_MC_ERR_INVALID_ARG
    );

    assert_eq!(unsafe { (api.mic_gate_reset)(gate) }, DM_MC_OK);
    unsafe { (api.mic_gate_destroy)(gate) };
}

#[test]
fn hot_path_display_transition_and_watchdog_roundtrip() {
    let api = unsafe { &*dm_mobile_core_v1() };

    // Display transition
    let dt = (api.display_transition_create)();
    assert!(!dt.is_null());
    let mut dt_out = DmDisplayTransitionOutput::default();
    let begin_mode = DmDisplayTransitionInput {
        op: DM_DT_OP_BEGIN_MODE_SWITCH,
        target_work_mode: 3, // Mirror
        keyframes_rendered: 5,
        decoder_opens: 1,
        work_mode_ack_revision: 2,
        now_ms: 1000,
        session_stage_ptr: ptr::null(),
        session_stage_len: 0,
        is_display_page: 1,
        connected: 1,
        target_portrait: 0,
        has_health: 0,
        has_surface_gen: 0,
        in_foreground_with_surface: 1,
        waiting_for_keyframe: 0,
        reconnect_pending: 0,
        session_stage_code: 1,
        current_work_mode: 1,
        health_work_mode: 1,
        surface_generation: 0,
        frames_received: 0,
        frames_rendered: 0,
        frames_dropped_waiting_keyframe: 0,
        lan_unrecoverable: 0,
        decoder_recoveries: 0,
    };
    assert_eq!(
        unsafe { (api.display_transition_step)(dt, &begin_mode, &mut dt_out) },
        DM_MC_OK
    );
    assert_eq!(dt_out.visible, 1);
    assert_eq!(dt_out.reason, 1); // ModeSwitch
    assert!(!dt_out.title_ptr.is_null() && dt_out.title_len > 0);

    // Invalid UTF-8 stage rejected
    let bad_utf8 = [0xFFu8, 0xFE];
    let bad_in = DmDisplayTransitionInput {
        op: DM_DT_OP_SESSION_SAMPLE,
        session_stage_ptr: bad_utf8.as_ptr(),
        session_stage_len: bad_utf8.len(),
        ..begin_mode
    };
    assert_eq!(
        unsafe { (api.display_transition_step)(dt, &bad_in, &mut dt_out) },
        DM_MC_ERR_INVALID_ARG
    );

    // Streaming ack + new keyframe clears overlay
    let stage = b"streaming";
    let ack = DmDisplayTransitionInput {
        op: DM_DT_OP_SESSION_SAMPLE,
        session_stage_ptr: stage.as_ptr(),
        session_stage_len: stage.len(),
        current_work_mode: 3,
        keyframes_rendered: 6,
        work_mode_ack_revision: 3,
        now_ms: 1200,
        ..begin_mode
    };
    assert_eq!(
        unsafe { (api.display_transition_step)(dt, &ack, &mut dt_out) },
        DM_MC_OK
    );
    assert_eq!(dt_out.visible, 0);
    assert_eq!(dt_out.readiness_stage, 3); // RenderCommitted

    assert_eq!(unsafe { (api.display_transition_reset)(dt) }, DM_MC_OK);
    unsafe { (api.display_transition_destroy)(dt) };

    // Display watchdog
    let wd = (api.display_watchdog_create)();
    assert!(!wd.is_null());
    assert_eq!(unsafe { (api.display_watchdog_reset)(wd, 1000) }, DM_MC_OK);
    let mut wd_out = DmDisplayWatchdogOutput::default();
    let s1 = DmDisplayWatchdogInput {
        now_ms: 1000,
        is_streaming: 1,
        in_foreground_with_surface: 1,
        work_mode: 1,
        fps: 0,
        frames_received: 10,
        frames_rendered: 10,
        auto_reconnect_enabled: 1,
        consume_reconnect_if_dead: 1,
        ..DmDisplayWatchdogInput::default()
    };
    assert_eq!(
        unsafe { (api.display_watchdog_evaluate)(wd, &s1, &mut wd_out) },
        DM_MC_OK
    );
    assert_eq!(wd_out.render_dead, 0);

    // Packets arrive at 5000ms while rendered stays 10 & fps == 0 -> render_dead
    let s2 = DmDisplayWatchdogInput {
        now_ms: 5000,
        frames_received: 12,
        ..s1
    };
    assert_eq!(
        unsafe { (api.display_watchdog_evaluate)(wd, &s2, &mut wd_out) },
        DM_MC_OK
    );
    assert_eq!(wd_out.render_dead, 1);
    assert_eq!(wd_out.consumed_auto_reconnect, 1);
    assert_eq!(wd_out.auto_reconnect_attempts, 1);
    assert_eq!(wd_out.can_auto_reconnect, 0);

    unsafe { (api.display_watchdog_destroy)(wd) };
}

#[test]
fn cold_path_mobile_workspace_all_ops() {
    let modes = call_json("mobile_workspace.work_modes", r#"{"isPhone":true}"#);
    let arr = unwrap_ok_val(&modes).as_array().expect("modes array");
    assert_eq!(arr.len(), 4);

    let search = call_json(
        "mobile_workspace.search_work_modes",
        r#"{"query":"触控","isPhone":false}"#,
    );
    let sarr = unwrap_ok_val(&search).as_array().expect("search array");
    assert!(!sarr.is_empty());

    let settings = call_json("mobile_workspace.search_settings", r#"{"query":"黑屏"}"#);
    let sdata = unwrap_ok(&settings);
    let hits = sdata.get("hits").and_then(JsonValue::as_array).unwrap();
    assert!(!hits.is_empty());
    assert_eq!(
        sdata
            .get("groups")
            .and_then(JsonValue::as_array)
            .unwrap()
            .len(),
        6
    );

    let redir = call_json(
        "mobile_workspace.resolve_legacy_settings_redirect",
        r#"{"legacyEntryKey":"system_diag"}"#,
    );
    let rdata = unwrap_ok(&redir);
    assert_eq!(rdata.get("found").and_then(JsonValue::as_bool), Some(true));

    let hud = call_json(
        "mobile_workspace.hud_bar_normalize",
        r#"{"desired":["disconnect","return_home","rotate"],"safety":{"inputShareActive":true,"micActive":true}}"#,
    );
    let hdata = unwrap_ok(&hud);
    let primary = hdata
        .get("primaryActions")
        .and_then(JsonValue::as_array)
        .unwrap();
    assert!(primary.iter().all(
        |p| p.as_object().unwrap().get("id").and_then(JsonValue::as_str) != Some("disconnect")
    ));
    assert!(primary
        .iter()
        .any(|p| p.as_object().unwrap().get("id").and_then(JsonValue::as_str) == Some("more")));
    let badges = hdata
        .get("safetyBadges")
        .and_then(JsonValue::as_array)
        .unwrap();
    assert_eq!(
        badges[0]
            .as_object()
            .unwrap()
            .get("id")
            .and_then(JsonValue::as_str),
        Some("stop_control")
    );

    let order = call_json(
        "mobile_workspace.mode_order_normalize",
        r#"{"isPhone":false,"serialized":"v1|custom=1|grid=0|drawing_tablet,extend_display"}"#,
    );
    let odata = unwrap_ok(&order);
    assert_eq!(
        odata.get("customLocked").and_then(JsonValue::as_bool),
        Some(true)
    );
    assert_eq!(
        odata.get("gridLayout").and_then(JsonValue::as_bool),
        Some(false)
    );
    let ord = odata.get("order").and_then(JsonValue::as_array).unwrap();
    assert_eq!(ord[0].as_str(), Some("drawing_tablet"));
}

#[test]
fn cold_path_connection_diagnostics_all_ops() {
    let health = call_json(
        "connection_diagnostics.evaluate_health",
        r#"{"connected":true,"frameReady":true,"channelLabel":"USB","rttMs":4.0,"lossPct":0.0,"fps":60}"#,
    );
    let hd = unwrap_ok(&health);
    assert_eq!(
        hd.get("stabilityPct").and_then(JsonValue::as_strict_i32),
        Some(100)
    );
    assert_eq!(
        hd.get("isUnstable").and_then(JsonValue::as_bool),
        Some(false)
    );

    let fault = call_json(
        "connection_diagnostics.classify_fault",
        r#"{"linkState":"error","linkMessage":"usb permission denied","frameReady":false}"#,
    );
    let fd = unwrap_ok(&fault);
    assert_eq!(
        fd.get("kind").and_then(JsonValue::as_str),
        Some("device_auth_pending")
    );

    let summary = call_json(
        "connection_diagnostics.build_summary",
        r#"{"clientPlatform":"HarmonyOS","linkState":"error","linkMessage":"busy"}"#,
    );
    let sd = unwrap_ok(&summary);
    assert!(sd
        .get("summary")
        .and_then(JsonValue::as_str)
        .unwrap()
        .contains("HarmonyOS"));
}

#[test]
fn cold_path_default_connect_mode_and_input_share_consent() {
    let dcm = call_json(
        "default_connect_mode.evaluate",
        r#"{"connected":true,"sessionReady":true,"frameReady":true,"isOnHomePage":true,"rawPreference":"last_used","rawLastWorkMode":"mirror_display","hostSupportsMirrorDisplay":true}"#,
    );
    let dd = unwrap_ok(&dcm);
    assert_eq!(
        dd.get("action").and_then(JsonValue::as_str),
        Some("enter_mode")
    );
    assert_eq!(
        dd.get("targetWorkMode").and_then(JsonValue::as_str),
        Some("mirror_display")
    );
    assert_eq!(
        dd.get("normalizedPreference").and_then(JsonValue::as_str),
        Some("restore_last")
    );

    let isc_weak = call_json(
        "input_share_consent.evaluate",
        r#"{"hostDisplayName":"My Mac","hostIdentityHash":"h1","hostIdentityVerifiedStable":false,"aoaHidVerified":true,"choice":"allow_always"}"#,
    );
    let iw = unwrap_ok(&isc_weak);
    assert_eq!(
        iw.get("allowAlwaysOptionEnabled")
            .and_then(JsonValue::as_bool),
        Some(false)
    );
    assert_eq!(
        iw.get("persistedLongTerm").and_then(JsonValue::as_bool),
        Some(false)
    );
    assert_eq!(
        iw.get("lastEffectiveChoice").and_then(JsonValue::as_str),
        Some("allow_once")
    );

    let isc_grant = call_json(
        "input_share_consent.allowlist_parse_serialize",
        r#"{"op":"grant","hostIdentityHash":"abc","hostDisplayName":"Studio","verifiedStable":true}"#,
    );
    let ig = unwrap_ok(&isc_grant);
    assert_eq!(ig.get("changed").and_then(JsonValue::as_bool), Some(true));
    assert_eq!(ig.get("count").and_then(JsonValue::as_strict_i32), Some(1));
    let ser = ig.get("serialized").and_then(JsonValue::as_str).unwrap();
    let check_req = format!(
        r#"{{"op":"check","raw":{},"hostIdentityHash":"abc","verifiedStable":true}}"#,
        mini_json::to_json_string(&JsonValue::String(ser.to_owned()))
    );
    let isc_check = call_json("input_share_consent.allowlist_parse_serialize", &check_req);
    assert_eq!(
        unwrap_ok(&isc_check)
            .get("trusted")
            .and_then(JsonValue::as_bool),
        Some(true)
    );

    // Malformed allowlist falls back safely
    let isc_bad = call_json(
        "input_share_consent.allowlist_parse_serialize",
        r#"{"raw":"{bad"}"#,
    );
    assert_eq!(
        unwrap_ok(&isc_bad)
            .get("fallback")
            .and_then(JsonValue::as_bool),
        Some(true)
    );
}

#[test]
fn cold_path_tablet_express_keys_touch_bar_and_vibe_coding() {
    // tablet_express_keys
    let tek_def = call_json("tablet_express_keys.default_config", "{}");
    let ser = unwrap_ok(&tek_def)
        .get("serialized")
        .and_then(JsonValue::as_str)
        .unwrap()
        .to_owned();
    let norm_req = format!(
        r#"{{"raw":{}}}"#,
        mini_json::to_json_string(&JsonValue::String(ser))
    );
    let tek_norm = call_json("tablet_express_keys.parse_normalize", &norm_req);
    assert!(unwrap_ok(&tek_norm).get("config").is_some());

    let tek_fmt = call_json(
        "tablet_express_keys.format_shortcut",
        r#"{"isMac":false,"slot":{"actionType":"key_tap","usePrimaryMod":true,"modMask":16,"hidUsage":29,"winOverride":{"usePrimaryMod":false,"modMask":32,"hidUsage":28}}}"#,
    );
    let tf = unwrap_ok(&tek_fmt);
    assert_eq!(
        tf.get("shortcut").and_then(JsonValue::as_str),
        Some("Ctrl+Y")
    );

    let tek_tap = call_json(
        "tablet_express_keys.resolve_tap",
        r#"{"isMac":true,"slot":{"actionType":"key_tap","usePrimaryMod":true,"modMask":0,"hidUsage":29}}"#,
    );
    assert_eq!(
        unwrap_ok(&tek_tap)
            .get("modMask")
            .and_then(JsonValue::as_strict_i32),
        Some(0x80)
    );

    // touch_bar_scenes
    let tbs_def = call_json("touch_bar_scenes.default_config", "{}");
    let tbs_ser = unwrap_ok(&tbs_def)
        .get("serialized")
        .and_then(JsonValue::as_str)
        .unwrap()
        .to_owned();
    let tbs_norm = call_json(
        "touch_bar_scenes.parse_normalize",
        &format!(
            r#"{{"raw":{}}}"#,
            mini_json::to_json_string(&JsonValue::String(tbs_ser))
        ),
    );
    assert!(unwrap_ok(&tbs_norm).get("config").is_some());

    let tbs_match = call_json(
        "touch_bar_scenes.match_app",
        r#"{"activeAppId":"com.example.browser","activeAppCategory":2}"#,
    );
    assert_eq!(
        unwrap_ok(&tbs_match)
            .get("sceneId")
            .and_then(JsonValue::as_str),
        Some("browser")
    );

    let tbs_sc = call_json(
        "touch_bar_scenes.resolve_shortcut",
        r#"{"isMacLayout":true,"slot":{"actionType":"shortcut","usePrimaryMod":true,"hidUsage":6}}"#,
    );
    assert_eq!(
        unwrap_ok(&tbs_sc)
            .get("modMask")
            .and_then(JsonValue::as_strict_i32),
        Some(0x80)
    );

    // vibe_coding
    let vc_def = call_json("vibe_coding.default_settings", "{}");
    assert!(unwrap_ok(&vc_def).get("serialized").is_some());

    let vc_norm = call_json(
        "vibe_coding.parse_normalize",
        r#"{"raw":"{\"dictationPresetId\":\"claude_voice\",\"tailHoldMs\":999}"}"#,
    );
    let vs = unwrap_ok(&vc_norm)
        .get("settings")
        .unwrap()
        .as_object()
        .unwrap();
    assert_eq!(
        vs.get("activePresetId").and_then(JsonValue::as_str),
        Some("claude_voice")
    );
    assert_eq!(
        vs.get("tailHoldMs").and_then(JsonValue::as_strict_i32),
        Some(500)
    );

    let vp_empty = call_json("vibe_coding.validate_prompt", r#"{"text":"   "}"#);
    assert_eq!(
        unwrap_ok(&vp_empty)
            .get("result")
            .and_then(JsonValue::as_str),
        Some("empty")
    );

    let long_text = "中".repeat(1400); // 4200 UTF-8 bytes > 4000
    let vp_long = call_json(
        "vibe_coding.validate_prompt",
        &format!(
            r#"{{"text":{}}}"#,
            mini_json::to_json_string(&JsonValue::String(long_text))
        ),
    );
    assert_eq!(
        unwrap_ok(&vp_long)
            .get("result")
            .and_then(JsonValue::as_str),
        Some("too_long")
    );

    let vc_prof = call_json(
        "vibe_coding.resolve_profile_for_app",
        r#"{"foregroundAppId":"com.todesktop.cursor","isWindowsHost":false}"#,
    );
    assert_eq!(
        unwrap_ok(&vc_prof)
            .get("mappedProfileId")
            .and_then(JsonValue::as_str),
        Some("ide_agent")
    );

    let vc_mic = call_json(
        "vibe_coding.should_use_phone_mic",
        r#"{"phoneMicEnabled":true,"micPermissionGranted":true,"micDriverUnavailable":false,"micStandbyActive":true}"#,
    );
    assert_eq!(
        unwrap_ok(&vc_mic)
            .get("shouldUsePhoneMic")
            .and_then(JsonValue::as_bool),
        Some(true)
    );
}

#[test]
fn adversarial_null_malformed_deep_and_oversized_inputs_never_panic() {
    let api = unsafe { &*dm_mobile_core_v1() };

    // Null destroy / null handle / null out pointers
    unsafe {
        (api.pen_router_destroy)(ptr::null_mut());
        (api.canvas_gesture_destroy)(ptr::null_mut());
        (api.vibe_ptt_destroy)(ptr::null_mut());
        (api.mic_gate_destroy)(ptr::null_mut());
        (api.display_transition_destroy)(ptr::null_mut());
        (api.display_watchdog_destroy)(ptr::null_mut());
        (api.free_string)(ptr::null_mut(), 0);
        assert_eq!(
            (api.pen_router_reset)(ptr::null_mut()),
            DM_MC_ERR_INVALID_ARG
        );
        assert_eq!(
            (api.pen_router_route)(ptr::null_mut(), ptr::null(), ptr::null_mut()),
            DM_MC_ERR_INVALID_ARG
        );
        assert_eq!(
            (api.pen_compute_active_rect)(1.0, 1.0, 1, 1, 0, 0.0, ptr::null_mut()),
            DM_MC_ERR_INVALID_ARG
        );
        assert_eq!(
            (api.canvas_gesture_process)(
                ptr::null_mut(),
                ptr::null(),
                ptr::null_mut(),
                0,
                ptr::null_mut()
            ),
            DM_MC_ERR_INVALID_ARG
        );
        assert_eq!(
            (api.vibe_ptt_step)(
                ptr::null_mut(),
                ptr::null(),
                ptr::null_mut(),
                ptr::null_mut(),
                0,
                ptr::null_mut()
            ),
            DM_MC_ERR_INVALID_ARG
        );
        assert_eq!(
            (api.mic_gate_step)(ptr::null_mut(), ptr::null(), ptr::null_mut()),
            DM_MC_ERR_INVALID_ARG
        );
        assert_eq!(
            (api.display_transition_step)(ptr::null_mut(), ptr::null(), ptr::null_mut()),
            DM_MC_ERR_INVALID_ARG
        );
        assert_eq!(
            (api.display_watchdog_evaluate)(ptr::null_mut(), ptr::null(), ptr::null_mut()),
            DM_MC_ERR_INVALID_ARG
        );
        assert!((api.invoke_json)(ptr::null(), 0, ptr::null(), 0, ptr::null_mut()).is_null());
    }

    // Null op / invalid op
    let mut len = 0usize;
    let p_null_op = unsafe { (api.invoke_json)(ptr::null(), 0, ptr::null(), 0, &mut len) };
    let v_null_op = mini_json::parse(
        std::str::from_utf8(unsafe { std::slice::from_raw_parts(p_null_op, len) }).unwrap(),
    )
    .unwrap();
    unsafe { (api.free_string)(p_null_op, len) };
    assert_err(&v_null_op, "invalid_op");

    // Unknown op
    assert_err(&call_json("nonexistent.op", "{}"), "invalid_op");

    // Malformed JSON
    assert_err(
        &call_json("mobile_workspace.work_modes", "{broken"),
        "invalid_json",
    );

    // Non-object root
    assert_err(
        &call_json("mobile_workspace.work_modes", "[1,2,3]"),
        "invalid_arg",
    );

    // Invalid UTF-8 op
    let bad_op = [0xFFu8, 0xFE];
    let p_utf8 =
        unsafe { (api.invoke_json)(bad_op.as_ptr(), bad_op.len(), b"{}".as_ptr(), 2, &mut len) };
    let v_utf8 = mini_json::parse(
        std::str::from_utf8(unsafe { std::slice::from_raw_parts(p_utf8, len) }).unwrap(),
    )
    .unwrap();
    unsafe { (api.free_string)(p_utf8, len) };
    assert_err(&v_utf8, "invalid_utf8");

    // Deeply nested JSON (> MAX_JSON_DEPTH = 32)
    let deep = format!(
        "{}{}",
        "[".repeat(MAX_JSON_DEPTH + 4),
        "]".repeat(MAX_JSON_DEPTH + 4)
    );
    assert_err(
        &call_json("mobile_workspace.work_modes", &deep),
        "invalid_json",
    );

    // Oversized JSON (> MAX_JSON_LENGTH = 256 KiB)
    let huge = format!(r#"{{"query":"{}"}}"#, "a".repeat(MAX_JSON_LENGTH + 16));
    assert_err(
        &call_json("mobile_workspace.search_settings", &huge),
        "invalid_json",
    );
}

#[test]
fn opaque_handles_are_thread_safe() {
    let router = Arc::new(dm_mc_pen_router_create() as usize);
    let mut joins = Vec::new();
    for t in 0..4 {
        let r = Arc::clone(&router);
        joins.push(thread::spawn(move || {
            let ptr = *r as *mut DmPenRouter;
            let mut out = DmPenRouteOutput::default();
            for i in 0..50 {
                let inp = DmPenRouteInput {
                    phase: PEN_PHASE_MOVE,
                    now_ms: (t * 100 + i) as i64,
                    raw_x: (i as f32) / 50.0,
                    raw_y: (t as f32) / 4.0,
                    raw_pressure: 0.5,
                    ..DmPenRouteInput::default()
                };
                assert_eq!(
                    unsafe { dm_mc_pen_router_route(ptr, &inp, &mut out) },
                    DM_MC_OK
                );
            }
        }));
    }
    for j in joins {
        j.join().unwrap();
    }
    unsafe { dm_mc_pen_router_destroy(*router as *mut DmPenRouter) };
}
