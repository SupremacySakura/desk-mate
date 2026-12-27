//! Zero-dependency, thread-safe, versioned C-ABI facade for `deskmate-mobile-core`.
//!
//! Exposes:
//! - Single versioned function table [`MOBILE_CORE_API`] via [`dm_mobile_core_v1`]
//! - Direct `dm_mc_*` C-ABI symbols for static/dynamic linking
//! - Flat, allocation-free/low-overhead hot-path APIs for:
//!   - `pressure_curve` (`pressure_eval`)
//!   - `pen_routing` (`pen_router_*`, `pen_compute_active_rect`)
//!   - `canvas_gesture` (`canvas_gesture_*`)
//!   - `vibe_ptt` (`vibe_ptt_*`)
//!   - `mic_session_gate` (`mic_gate_*`)
//!   - `display_transition` (`display_transition_*`)
//!   - `display_watchdog` (`display_watchdog_*`)
//! - Unified cold-path JSON command dispatcher (`invoke_json` / `free_string`)
//!   reusing [`crate::mini_json`] across all 7 cold-path domain modules.
//!
//! Safety guarantees:
//! - All opaque handles wrap `std::sync::Mutex` (poison-recovered) for full thread safety.
//! - All pointer/length pairs are validated before dereferencing.
//! - Zero panics cross the FFI boundary (no `unwrap()` on external inputs).

use std::collections::BTreeMap;
use std::sync::Mutex;

use crate::canvas_gesture::{
    ActivationMode, CanvasGestureRecognizer, GestureOutput, PointerInput, ShortcutAction,
    TouchFrameInput,
};
use crate::connection_diagnostics::{
    self, DiagnosticSignals, FaultAttribution, FaultKind, HealthInput,
};
use crate::default_connect_mode::{self, EvaluateInput, PendingTaskIntent, SessionController};
use crate::display_transition::{
    DisplayTransitionHealthSample, DisplayTransitionState, TransitionReason,
};
use crate::display_watchdog::{
    DisplayAutoReconnectPolicy, DisplayAutoReconnectSample, DisplayRecoveryWatchdog,
    DisplayRecoveryWatchdogSample,
};
use crate::input_share_consent::{
    self, ConsentChoice, InputShareConsentController, Phase as ConsentPhase,
    StopReason as ConsentStopReason, TrustedHostAllowList,
};
use crate::mic_session_gate::{HostAction, MicSessionGate, PermissionDecision, PermissionToken};
use crate::mini_json::{self, JsonError, JsonValue};
use crate::mobile_workspace::{
    self, HudActionId, HudBarModel, HudCapabilities, HudSafetyBadge, HudSafetyState,
    ModeOrderController, SettingsGroup, SettingsSearchHit, WorkModeSpec,
};
use crate::pen_routing::{
    self, compute_tablet_active_rect, is_valid_surface_rect, normalize_coord, normalize_twist,
    PenPacket, PenRoutingLogic, SurfaceRect, PEN_PHASE_HOVER_ENTER, PEN_PHASE_HOVER_MOVE,
};
use crate::pressure_curve::{
    self, cubic_bezier_1d, solve_cubic_bezier_t_for_x, PressureCurveConfig, PressureCurveMode,
};
use crate::tablet_express_keys::{self, KeySlot as TekKeySlot, WinOverride as TekWinOverride};
use crate::touch_bar_scenes::{
    self, TouchBarSceneMatcher, TouchBarSlot as TbSlot, WinOverride as TbWinOverride,
};
use crate::vibe_coding::{self, HotkeyConfig as VibeHotkeyConfig, PromptValidationResult};
use crate::vibe_ptt::{
    self, HotkeyConfig as PttHotkeyConfig, PttAction, PttStartOptions, PttState, PttTimerKind,
    PttZone, TriggerMode, VibePttController,
};

// ============================================================================
// ABI constants & status codes
// ============================================================================

pub const DM_MOBILE_CORE_ABI_VERSION: u32 = 1;

pub const DM_MC_OK: i32 = 0;
pub const DM_MC_ERR_INVALID_ARG: i32 = -1;
pub const DM_MC_ERR_INTERNAL: i32 = -2;
pub const DM_MC_ERR_BUFFER_TOO_SMALL: i32 = -3;

const MAX_OP_LEN: usize = 128;
const MAX_GESTURE_INPUTS: usize = 64;

// Gesture output kinds
pub const DM_GESTURE_OUT_SHORTCUT: u8 = 0;
pub const DM_GESTURE_OUT_TRACKPAD_EVENT: u8 = 1;
pub const DM_GESTURE_OUT_TRACKPAD_CANCEL: u8 = 2;
pub const DM_GESTURE_OUT_DISPLAY_POINT: u8 = 3;

// PTT event kinds
pub const DM_PTT_EVENT_START: u8 = 0;
pub const DM_PTT_EVENT_MOVE: u8 = 1;
pub const DM_PTT_EVENT_END: u8 = 2;
pub const DM_PTT_EVENT_CANCEL: u8 = 3;
pub const DM_PTT_EVENT_TICK: u8 = 4;
pub const DM_PTT_EVENT_FINISH_LOCKED: u8 = 5;
pub const DM_PTT_EVENT_ABORT_SAFETY: u8 = 6;
pub const DM_PTT_EVENT_SET_DOUBLE_TAP_GAP: u8 = 7;

// PTT action kinds
pub const DM_PTT_ACT_KEY_DOWN: u8 = 0;
pub const DM_PTT_ACT_KEY_UP: u8 = 1;
pub const DM_PTT_ACT_RELEASE_ALL: u8 = 2;
pub const DM_PTT_ACT_SET_MIC_MUTED: u8 = 3;
pub const DM_PTT_ACT_SCHEDULE_TIMER: u8 = 4;
pub const DM_PTT_ACT_CANCEL_TIMER: u8 = 5;
pub const DM_PTT_ACT_STATE_CHANGED: u8 = 6;

// Mic gate op codes
pub const DM_MIC_OP_HOST_SNAPSHOT: u8 = 0;
pub const DM_MIC_OP_BEGIN_PERMISSION_REQUEST: u8 = 1;
pub const DM_MIC_OP_PERMISSION_RESULT: u8 = 2;
pub const DM_MIC_OP_CAN_START_CAPTURE_NOW: u8 = 3;
pub const DM_MIC_OP_CAPTURE_STARTED: u8 = 4;
pub const DM_MIC_OP_CAPTURE_STOPPED: u8 = 5;
pub const DM_MIC_OP_TRUE_BACKGROUND: u8 = 6;
pub const DM_MIC_OP_FOREGROUND: u8 = 7;
pub const DM_MIC_OP_TRANSIENT_PAUSE: u8 = 8;
pub const DM_MIC_OP_WORK_MODE_CHANGED: u8 = 9;
pub const DM_MIC_OP_DISCONNECT_OR_STOP: u8 = 10;
pub const DM_MIC_OP_SET_LOCAL_MUTED: u8 = 11;

// Display transition op codes
pub const DM_DT_OP_SESSION_SAMPLE: u8 = 0;
pub const DM_DT_OP_BEGIN_MODE_SWITCH: u8 = 1;
pub const DM_DT_OP_BEGIN_ORIENTATION_SWITCH: u8 = 2;
pub const DM_DT_OP_SURFACE_GEN_CHANGED: u8 = 3;
pub const DM_DT_OP_PACKETS_RECEIVED: u8 = 4;
pub const DM_DT_OP_DECODED_OUTPUT: u8 = 5;
pub const DM_DT_OP_FRAME_RENDER_COMMITTED: u8 = 6;
pub const DM_DT_OP_SYSTEM_PRESENTED: u8 = 7;
pub const DM_DT_OP_WORK_MODE_REJECTED: u8 = 8;
pub const DM_DT_OP_CLEAR: u8 = 9;

// ============================================================================
// Opaque thread-safe handle wrappers
// ============================================================================

pub struct DmPenRouter {
    inner: Mutex<PenRoutingLogic>,
}

pub struct DmCanvasGesture {
    inner: Mutex<CanvasGestureRecognizer>,
}

pub struct DmVibePtt {
    inner: Mutex<VibePttController>,
}

pub struct DmMicGate {
    inner: Mutex<MicSessionGate>,
}

pub struct DmDisplayTransition {
    inner: Mutex<DisplayTransitionState>,
}

struct WatchdogInner {
    watchdog: DisplayRecoveryWatchdog,
    reconnect: DisplayAutoReconnectPolicy,
}

pub struct DmDisplayWatchdog {
    inner: Mutex<WatchdogInner>,
}

#[inline]
fn lock_unpoison<T>(mutex: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    mutex.lock().unwrap_or_else(|e| e.into_inner())
}

// ============================================================================
// Flat #[repr(C)] structs
// ============================================================================

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct DmSurfaceRect {
    pub left: f32,
    pub top: f32,
    pub width: f32,
    pub height: f32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct DmPenConfig {
    pub software_eraser: u8,
    pub software_barrel_secondary: u8,
    pub pressure_mode: u8,
    pub pressure_x1: f64,
    pub pressure_y1: f64,
    pub pressure_x2: f64,
    pub pressure_y2: f64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct DmPenPacket {
    pub phase: i32,
    pub flags: i32,
    pub nx: f32,
    pub ny: f32,
    pub pressure: f32,
    pub tilt_x: f32,
    pub tilt_y: f32,
    pub twist: f32,
}

impl From<PenPacket> for DmPenPacket {
    fn from(p: PenPacket) -> Self {
        Self {
            phase: p.phase,
            flags: p.flags,
            nx: p.nx,
            ny: p.ny,
            pressure: p.pressure,
            tilt_x: p.tilt_x,
            tilt_y: p.tilt_y,
            twist: p.twist,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct DmPenRouteInput {
    pub phase: i32,
    pub now_ms: i64,
    pub raw_x: f32,
    pub raw_y: f32,
    pub raw_pressure: f32,
    pub tilt_x: f32,
    pub tilt_y: f32,
    pub twist_deg: f32,
    pub surface: DmSurfaceRect,
    pub use_surface_rect: u8,
    pub tilt_is_android_rad: u8,
    pub is_drawing_tablet_surface: u8,
    pub hardware_barrel_primary: u8,
    pub hardware_barrel_secondary: u8,
    pub hardware_eraser: u8,
    pub cancel_active: u8,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct DmPenRouteOutput {
    pub packet_count: u32,
    pub packets: [DmPenPacket; 2],
    pub reused_last_norm: u8,
    pub pen_in_range: u8,
    pub pen_down: u8,
    pub suppress_single_finger: u8,
    pub suppress_multi_finger: u8,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct DmGesturePointerInput {
    pub id: i32,
    pub phase: i32,
    pub x_dp: f32,
    pub y_dp: f32,
    pub major_dp: f32,
    pub normalized_size: f32,
    pub canceled: u8,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct DmGestureFrameInput {
    pub now_ms: i64,
    pub surface_width_dp: f32,
    pub surface_height_dp: f32,
    pub inputs: *const DmGesturePointerInput,
    pub input_count: usize,
    pub is_drawing_tablet_surface: u8,
    pub pen_in_range: u8,
    pub pen_tip_down: u8,
    pub pen_last_inactive_at_ms: i64,
    pub global_cancel: u8,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct DmGestureOutputEvent {
    pub kind: u8,
    pub action: u8,
    pub cancel: u8,
    pub commit: u8,
    pub tp_kind: i32,
    pub pointer_id: i32,
    pub mod_mask: i32,
    pub hid_usage: i32,
    pub active_count: i32,
    pub norm_x: f32,
    pub norm_y: f32,
    pub x_dp: f32,
    pub y_dp: f32,
    pub aspect: f32,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct DmPttEvent {
    pub kind: u8,
    pub trigger_mode: u8,
    pub using_phone_mic: u8,
    pub cancel_sends_esc: u8,
    pub auto_send_enter: u8,
    pub emit_toggle_stop: u8,
    pub use_explicit_zone: u8,
    pub explicit_zone: u8,
    pub mod_mask: i32,
    pub hid_usage: i32,
    pub tail_hold_ms: i64,
    pub auto_send_delay_ms: i64,
    pub dx: f32,
    pub dy: f32,
    pub timer_id: u64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct DmPttAction {
    pub kind: u8,
    pub timer_kind: u8,
    pub muted: u8,
    pub state: u8,
    pub zone: u8,
    pub mod_mask: i32,
    pub hid_usage: i32,
    pub timer_id: u64,
    pub delay_ms: i64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct DmPttStateSnapshot {
    pub state: u8,
    pub zone: u8,
    pub is_active: u8,
    pub is_dictation_started: u8,
    pub zone_changed: u8,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct DmMicGateInput {
    pub op: u8,
    pub streaming: u8,
    pub host_requested: u8,
    pub remote_muted: u8,
    pub granted: u8,
    pub has_token: u8,
    pub local_muted: u8,
    pub live_session_gen: i64,
    pub live_host_request_gen: i64,
    pub control_seq: i64,
    pub token_local_gen: i64,
    pub token_session_gen: i64,
    pub token_host_request_gen: i64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct DmMicGateOutput {
    pub host_action: u8,
    pub permission_decision: u8,
    pub has_token: u8,
    pub bool_result: u8,
    pub in_foreground: u8,
    pub capture_active: u8,
    pub local_muted: u8,
    pub permission_pending: u8,
    pub remote_muted: u8,
    pub session_gen: i64,
    pub host_request_gen: i64,
    pub local_request_gen: i64,
    pub token_local_gen: i64,
    pub token_session_gen: i64,
    pub token_host_request_gen: i64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DmDisplayTransitionInput {
    pub op: u8,
    pub is_display_page: u8,
    pub connected: u8,
    pub target_portrait: u8,
    pub has_health: u8,
    pub has_surface_gen: u8,
    pub in_foreground_with_surface: u8,
    pub waiting_for_keyframe: u8,
    pub reconnect_pending: u8,
    pub session_stage_code: u8,
    pub session_stage_ptr: *const u8,
    pub session_stage_len: usize,
    pub current_work_mode: i32,
    pub target_work_mode: i32,
    pub health_work_mode: i32,
    pub keyframes_rendered: i64,
    pub decoder_opens: i64,
    pub work_mode_ack_revision: i64,
    pub now_ms: i64,
    pub surface_generation: i64,
    pub frames_received: i64,
    pub frames_rendered: i64,
    pub frames_dropped_waiting_keyframe: i64,
    pub lan_unrecoverable: i64,
    pub decoder_recoveries: i64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DmDisplayTransitionOutput {
    pub visible: u8,
    pub reason: u8,
    pub readiness_stage: i32,
    pub surface_generation: i64,
    pub title_ptr: *const u8,
    pub title_len: usize,
    pub subtitle_ptr: *const u8,
    pub subtitle_len: usize,
    pub readiness_label_ptr: *const u8,
    pub readiness_label_len: usize,
}

impl Default for DmDisplayTransitionOutput {
    fn default() -> Self {
        Self {
            visible: 0,
            reason: 0,
            readiness_stage: 0,
            surface_generation: 0,
            title_ptr: std::ptr::null(),
            title_len: 0,
            subtitle_ptr: std::ptr::null(),
            subtitle_len: 0,
            readiness_label_ptr: std::ptr::null(),
            readiness_label_len: 0,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct DmDisplayWatchdogInput {
    pub now_ms: i64,
    pub is_lan_transport: u8,
    pub is_streaming: u8,
    pub in_foreground_with_surface: u8,
    pub waiting_for_keyframe: u8,
    pub reconnect_pending: u8,
    pub render_active: u8,
    pub auto_reconnect_enabled: u8,
    pub consume_reconnect_if_dead: u8,
    pub reset_reconnect_quota: u8,
    pub work_mode: i32,
    pub fps: i32,
    pub frames_received: i64,
    pub frames_dropped_waiting_keyframe: i64,
    pub frames_submitted: i64,
    pub frames_rendered: i64,
    pub lan_unrecoverable: i64,
    pub decoder_recoveries: i64,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct DmDisplayWatchdogOutput {
    pub render_dead: u8,
    pub in_local_recovery_grace: u8,
    pub can_auto_reconnect: u8,
    pub consumed_auto_reconnect: u8,
    pub healthy_quota_reset: u8,
    pub auto_reconnect_attempts: i32,
    pub last_render_progress_at_ms: i64,
    pub last_rendered_observed: i64,
}

// ============================================================================
// Versioned function table
// ============================================================================

#[repr(C)]
pub struct MobileCoreApi {
    pub abi_version: u32,
    pub struct_size: u32,

    // Hot path: pressure curve
    pub pressure_eval: extern "C" fn(u8, f32, f32, f32, f32, f32, f32) -> f32,

    // Hot path: pen routing
    pub pen_router_create: extern "C" fn() -> *mut DmPenRouter,
    pub pen_router_destroy: unsafe extern "C" fn(*mut DmPenRouter),
    pub pen_router_reset: unsafe extern "C" fn(*mut DmPenRouter) -> i32,
    pub pen_router_set_config: unsafe extern "C" fn(*mut DmPenRouter, *const DmPenConfig) -> i32,
    pub pen_router_route: unsafe extern "C" fn(
        *mut DmPenRouter,
        *const DmPenRouteInput,
        *mut DmPenRouteOutput,
    ) -> i32,
    pub pen_compute_active_rect:
        unsafe extern "C" fn(f32, f32, i32, i32, u8, f32, *mut DmSurfaceRect) -> i32,

    // Hot path: canvas multi-finger gesture
    pub canvas_gesture_create: extern "C" fn() -> *mut DmCanvasGesture,
    pub canvas_gesture_destroy: unsafe extern "C" fn(*mut DmCanvasGesture),
    pub canvas_gesture_reset: unsafe extern "C" fn(
        *mut DmCanvasGesture,
        u8,
        *mut DmGestureOutputEvent,
        usize,
        *mut usize,
    ) -> i32,
    pub canvas_gesture_set_activation_mode:
        unsafe extern "C" fn(*mut DmCanvasGesture, u8, u8, u8, u8) -> i32,
    pub canvas_gesture_record_stylus:
        unsafe extern "C" fn(*mut DmCanvasGesture, i64, f32, f32) -> i32,
    pub canvas_gesture_process: unsafe extern "C" fn(
        *mut DmCanvasGesture,
        *const DmGestureFrameInput,
        *mut DmGestureOutputEvent,
        usize,
        *mut usize,
    ) -> i32,

    // Hot path: vibe PTT state machine
    pub vibe_ptt_create: extern "C" fn(i64) -> *mut DmVibePtt,
    pub vibe_ptt_destroy: unsafe extern "C" fn(*mut DmVibePtt),
    pub vibe_ptt_reset: unsafe extern "C" fn(
        *mut DmVibePtt,
        u8,
        *mut DmPttStateSnapshot,
        *mut DmPttAction,
        usize,
        *mut usize,
    ) -> i32,
    pub vibe_ptt_step: unsafe extern "C" fn(
        *mut DmVibePtt,
        *const DmPttEvent,
        *mut DmPttStateSnapshot,
        *mut DmPttAction,
        usize,
        *mut usize,
    ) -> i32,

    // Hot path: microphone session gate
    pub mic_gate_create: extern "C" fn() -> *mut DmMicGate,
    pub mic_gate_destroy: unsafe extern "C" fn(*mut DmMicGate),
    pub mic_gate_reset: unsafe extern "C" fn(*mut DmMicGate) -> i32,
    pub mic_gate_step:
        unsafe extern "C" fn(*mut DmMicGate, *const DmMicGateInput, *mut DmMicGateOutput) -> i32,

    // Hot path: display transition
    pub display_transition_create: extern "C" fn() -> *mut DmDisplayTransition,
    pub display_transition_destroy: unsafe extern "C" fn(*mut DmDisplayTransition),
    pub display_transition_reset: unsafe extern "C" fn(*mut DmDisplayTransition) -> i32,
    pub display_transition_step: unsafe extern "C" fn(
        *mut DmDisplayTransition,
        *const DmDisplayTransitionInput,
        *mut DmDisplayTransitionOutput,
    ) -> i32,

    // Hot path: display watchdog & auto-reconnect policy
    pub display_watchdog_create: extern "C" fn() -> *mut DmDisplayWatchdog,
    pub display_watchdog_destroy: unsafe extern "C" fn(*mut DmDisplayWatchdog),
    pub display_watchdog_reset: unsafe extern "C" fn(*mut DmDisplayWatchdog, i64) -> i32,
    pub display_watchdog_evaluate: unsafe extern "C" fn(
        *mut DmDisplayWatchdog,
        *const DmDisplayWatchdogInput,
        *mut DmDisplayWatchdogOutput,
    ) -> i32,

    // Cold path: JSON command dispatcher
    pub invoke_json:
        unsafe extern "C" fn(*const u8, usize, *const u8, usize, *mut usize) -> *mut u8,
    pub free_string: unsafe extern "C" fn(*mut u8, usize),
}

pub static MOBILE_CORE_API: MobileCoreApi = MobileCoreApi {
    abi_version: DM_MOBILE_CORE_ABI_VERSION,
    struct_size: std::mem::size_of::<MobileCoreApi>() as u32,
    pressure_eval: dm_mc_pressure_eval,
    pen_router_create: dm_mc_pen_router_create,
    pen_router_destroy: dm_mc_pen_router_destroy,
    pen_router_reset: dm_mc_pen_router_reset,
    pen_router_set_config: dm_mc_pen_router_set_config,
    pen_router_route: dm_mc_pen_router_route,
    pen_compute_active_rect: dm_mc_pen_compute_active_rect,
    canvas_gesture_create: dm_mc_canvas_gesture_create,
    canvas_gesture_destroy: dm_mc_canvas_gesture_destroy,
    canvas_gesture_reset: dm_mc_canvas_gesture_reset,
    canvas_gesture_set_activation_mode: dm_mc_canvas_gesture_set_activation_mode,
    canvas_gesture_record_stylus: dm_mc_canvas_gesture_record_stylus,
    canvas_gesture_process: dm_mc_canvas_gesture_process,
    vibe_ptt_create: dm_mc_vibe_ptt_create,
    vibe_ptt_destroy: dm_mc_vibe_ptt_destroy,
    vibe_ptt_reset: dm_mc_vibe_ptt_reset,
    vibe_ptt_step: dm_mc_vibe_ptt_step,
    mic_gate_create: dm_mc_mic_gate_create,
    mic_gate_destroy: dm_mc_mic_gate_destroy,
    mic_gate_reset: dm_mc_mic_gate_reset,
    mic_gate_step: dm_mc_mic_gate_step,
    display_transition_create: dm_mc_display_transition_create,
    display_transition_destroy: dm_mc_display_transition_destroy,
    display_transition_reset: dm_mc_display_transition_reset,
    display_transition_step: dm_mc_display_transition_step,
    display_watchdog_create: dm_mc_display_watchdog_create,
    display_watchdog_destroy: dm_mc_display_watchdog_destroy,
    display_watchdog_reset: dm_mc_display_watchdog_reset,
    display_watchdog_evaluate: dm_mc_display_watchdog_evaluate,
    invoke_json: dm_mc_invoke_json,
    free_string: dm_mc_free_string,
};

#[no_mangle]
pub extern "C" fn dm_mobile_core_v1() -> *const MobileCoreApi {
    &MOBILE_CORE_API
}

// ============================================================================
// Hot-path exports: pressure curve
// ============================================================================

#[inline]
fn pressure_mode_from_u8(mode: u8) -> PressureCurveMode {
    match mode {
        0 => PressureCurveMode::Soft,
        1 => PressureCurveMode::Linear,
        2 => PressureCurveMode::Firm,
        3 => PressureCurveMode::Custom,
        _ => PressureCurveMode::Linear,
    }
}

/// Evaluates stylus pressure `[0.0, 1.0]` with zero heap allocations.
///
/// - `mode`: `0=Soft`, `1=Linear`, `2=Firm`, `3=Custom` (uses `p0..p3` as `(x1, y1, x2, y2)`).
/// - `gamma`: if finite, `> 0`, and `!= 1.0`, applies `output.powf(gamma)`.
#[no_mangle]
pub extern "C" fn dm_mc_pressure_eval(
    mode: u8,
    gamma: f32,
    p0: f32,
    p1: f32,
    p2: f32,
    p3: f32,
    raw: f32,
) -> f32 {
    if !raw.is_finite() {
        return 0.0;
    }
    let x = pressure_curve::clamp01(f64::from(raw));
    if x <= 0.0 {
        return 0.0;
    }
    if x >= 1.0 {
        return 1.0;
    }

    let curve_mode = pressure_mode_from_u8(mode);
    let mut y = match curve_mode {
        PressureCurveMode::Linear => x,
        PressureCurveMode::Soft | PressureCurveMode::Firm => {
            let cfg = PressureCurveConfig::preset(curve_mode);
            let t = solve_cubic_bezier_t_for_x(cfg.x1, cfg.x2, x);
            pressure_curve::clamp01(cubic_bezier_1d(cfg.y1, cfg.y2, t))
        }
        PressureCurveMode::Custom => {
            let cfg = PressureCurveConfig::custom(
                f64::from(p0),
                f64::from(p1),
                f64::from(p2),
                f64::from(p3),
            );
            let t = solve_cubic_bezier_t_for_x(cfg.x1, cfg.x2, x);
            pressure_curve::clamp01(cubic_bezier_1d(cfg.y1, cfg.y2, t))
        }
    };

    if gamma.is_finite() && gamma > 0.0 && (gamma - 1.0).abs() > 1e-6 {
        let powered = y.powf(f64::from(gamma));
        y = pressure_curve::clamp01(powered);
    }

    pressure_curve::clamp01_f32(y as f32)
}

// ============================================================================
// Hot-path exports: pen routing
// ============================================================================

#[no_mangle]
pub extern "C" fn dm_mc_pen_router_create() -> *mut DmPenRouter {
    Box::into_raw(Box::new(DmPenRouter {
        inner: Mutex::new(PenRoutingLogic::new()),
    }))
}

/// # Safety
/// `handle` must be null or a pointer returned by [`dm_mc_pen_router_create`].
#[no_mangle]
pub unsafe extern "C" fn dm_mc_pen_router_destroy(handle: *mut DmPenRouter) {
    if !handle.is_null() {
        drop(unsafe { Box::from_raw(handle) });
    }
}

/// # Safety
/// `handle` must be null or a valid pointer returned by [`dm_mc_pen_router_create`].
#[no_mangle]
pub unsafe extern "C" fn dm_mc_pen_router_reset(handle: *mut DmPenRouter) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let mut logic = lock_unpoison(&h.inner);
    logic.reset_state();
    logic.set_software_eraser(false);
    logic.set_software_barrel_secondary(false);
    DM_MC_OK
}

/// # Safety
/// `handle` and `config` must be valid non-null pointers.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_pen_router_set_config(
    handle: *mut DmPenRouter,
    config: *const DmPenConfig,
) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let Some(cfg) = (unsafe { config.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let mut logic = lock_unpoison(&h.inner);
    logic.set_software_eraser(cfg.software_eraser != 0);
    logic.set_software_barrel_secondary(cfg.software_barrel_secondary != 0);
    let mode = pressure_mode_from_u8(cfg.pressure_mode);
    let pc = if mode == PressureCurveMode::Custom {
        PressureCurveConfig::custom(
            cfg.pressure_x1,
            cfg.pressure_y1,
            cfg.pressure_x2,
            cfg.pressure_y2,
        )
    } else {
        PressureCurveConfig::preset(mode)
    };
    logic.set_pressure_curve_config(pc);
    DM_MC_OK
}

/// # Safety
/// `handle`, `input`, and `output` must be valid non-null pointers.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_pen_router_route(
    handle: *mut DmPenRouter,
    input: *const DmPenRouteInput,
    output: *mut DmPenRouteOutput,
) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let Some(inp) = (unsafe { input.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let Some(out) = (unsafe { output.as_mut() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };

    let mut result = DmPenRouteOutput::default();
    let mut logic = lock_unpoison(&h.inner);
    let is_tablet = inp.is_drawing_tablet_surface != 0;

    if inp.cancel_active != 0 {
        let cancel_pkts = logic.cancel_if_active(is_tablet, inp.now_ms);
        for (i, pkt) in cancel_pkts.as_slice().iter().enumerate().take(2) {
            result.packets[i] = (*pkt).into();
            result.packet_count = (i + 1) as u32;
        }
        result.pen_in_range = u8::from(logic.is_pen_in_range());
        result.pen_down = u8::from(logic.is_pen_down());
        result.suppress_single_finger =
            u8::from(logic.should_suppress_single_finger_touch(inp.now_ms));
        result.suppress_multi_finger = u8::from(logic.should_suppress_multi_finger_touch());
        *out = result;
        return DM_MC_OK;
    }

    let rect = SurfaceRect {
        left: inp.surface.left,
        top: inp.surface.top,
        width: inp.surface.width,
        height: inp.surface.height,
    };
    let (raw_nx, raw_ny) = if inp.use_surface_rect != 0 && is_valid_surface_rect(Some(rect)) {
        (
            normalize_coord(inp.raw_x, rect.left, rect.width),
            normalize_coord(inp.raw_y, rect.top, rect.height),
        )
    } else {
        (inp.raw_x, inp.raw_y)
    };

    let (tilt_x, tilt_y) = if inp.tilt_is_android_rad != 0 {
        let txy = pen_routing::android_tilt_to_xy(inp.tilt_x, inp.tilt_y);
        (txy.tilt_x, txy.tilt_y)
    } else {
        (
            pen_routing::clamp_range(inp.tilt_x, -90.0, 90.0),
            pen_routing::clamp_range(inp.tilt_y, -90.0, 90.0),
        )
    };

    let hw_bp = inp.hardware_barrel_primary != 0;
    let hw_bs = inp.hardware_barrel_secondary != 0;
    let hw_eraser = inp.hardware_eraser != 0;

    let mut count = 0usize;
    if (inp.phase == PEN_PHASE_HOVER_ENTER || inp.phase == PEN_PHASE_HOVER_MOVE)
        && logic.is_pen_down()
    {
        if let Some(up_pkt) = logic.recover_stale_pen_down_for_hover(
            is_tablet, hw_bp, hw_bs, hw_eraser, raw_nx, raw_ny, tilt_x, tilt_y, inp.now_ms,
        ) {
            result.packets[count] = up_pkt.into();
            count += 1;
        }
    }

    let resolved = logic.resolve_and_track_norm(inp.phase, raw_nx, raw_ny);
    result.reused_last_norm = u8::from(resolved.reused_last);
    let pressure = logic.map_touch_pressure(inp.phase, inp.raw_pressure);
    let twist = normalize_twist(inp.twist_deg);
    logic.on_pen_phase_transition(inp.phase, inp.now_ms);
    let flags = logic.build_flags(
        is_tablet,
        logic.is_pen_in_range(),
        logic.is_pen_down(),
        hw_bp,
        hw_bs,
        hw_eraser,
    );

    if count < 2 {
        result.packets[count] = DmPenPacket {
            phase: inp.phase,
            flags,
            nx: resolved.nx,
            ny: resolved.ny,
            pressure,
            tilt_x,
            tilt_y,
            twist,
        };
        count += 1;
    }

    result.packet_count = count as u32;
    result.pen_in_range = u8::from(logic.is_pen_in_range());
    result.pen_down = u8::from(logic.is_pen_down());
    result.suppress_single_finger = u8::from(logic.should_suppress_single_finger_touch(inp.now_ms));
    result.suppress_multi_finger = u8::from(logic.should_suppress_multi_finger_touch());
    *out = result;
    DM_MC_OK
}

/// # Safety
/// `out_rect` must be a valid non-null pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_pen_compute_active_rect(
    canvas_width: f32,
    canvas_height: f32,
    target_width_px: i32,
    target_height_px: i32,
    force_proportions: u8,
    inset: f32,
    out_rect: *mut DmSurfaceRect,
) -> i32 {
    let Some(out) = (unsafe { out_rect.as_mut() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let rect = compute_tablet_active_rect(
        canvas_width,
        canvas_height,
        target_width_px,
        target_height_px,
        force_proportions != 0,
        inset,
    );
    *out = DmSurfaceRect {
        left: rect.left,
        top: rect.top,
        width: rect.width,
        height: rect.height,
    };
    DM_MC_OK
}

// ============================================================================
// Hot-path exports: canvas multi-finger gesture
// ============================================================================

#[no_mangle]
pub extern "C" fn dm_mc_canvas_gesture_create() -> *mut DmCanvasGesture {
    Box::into_raw(Box::new(DmCanvasGesture {
        inner: Mutex::new(CanvasGestureRecognizer::new()),
    }))
}

/// # Safety
/// `handle` must be null or a pointer returned by [`dm_mc_canvas_gesture_create`].
#[no_mangle]
pub unsafe extern "C" fn dm_mc_canvas_gesture_destroy(handle: *mut DmCanvasGesture) {
    if !handle.is_null() {
        drop(unsafe { Box::from_raw(handle) });
    }
}

unsafe fn write_gesture_outputs(
    outputs: &[GestureOutput],
    out_buf: *mut DmGestureOutputEvent,
    out_cap: usize,
    out_count: *mut usize,
) -> i32 {
    let mut flat: Vec<DmGestureOutputEvent> = Vec::with_capacity(outputs.len() * 2);
    for item in outputs {
        match item {
            GestureOutput::Shortcut(spec) => {
                flat.push(DmGestureOutputEvent {
                    kind: DM_GESTURE_OUT_SHORTCUT,
                    action: match spec.action {
                        ShortcutAction::Undo => 0,
                        ShortcutAction::Redo => 1,
                    },
                    mod_mask: spec.mod_mask,
                    hid_usage: spec.hid_usage,
                    ..DmGestureOutputEvent::default()
                });
            }
            GestureOutput::TrackpadFrame(events) => {
                for ev in events {
                    flat.push(DmGestureOutputEvent {
                        kind: DM_GESTURE_OUT_TRACKPAD_EVENT,
                        commit: u8::from(ev.commit),
                        tp_kind: ev.kind,
                        pointer_id: ev.pointer_id,
                        active_count: ev.active_count,
                        norm_x: ev.norm_x,
                        norm_y: ev.norm_y,
                        aspect: ev.aspect,
                        ..DmGestureOutputEvent::default()
                    });
                }
            }
            GestureOutput::TrackpadCancel => {
                flat.push(DmGestureOutputEvent {
                    kind: DM_GESTURE_OUT_TRACKPAD_CANCEL,
                    cancel: 1,
                    ..DmGestureOutputEvent::default()
                });
            }
            GestureOutput::DisplayTouchFrame { cancel, points } => {
                if points.is_empty() {
                    flat.push(DmGestureOutputEvent {
                        kind: DM_GESTURE_OUT_DISPLAY_POINT,
                        cancel: u8::from(*cancel),
                        commit: 1,
                        pointer_id: -1,
                        active_count: 0,
                        ..DmGestureOutputEvent::default()
                    });
                } else {
                    let count = points.len() as i32;
                    for (idx, pt) in points.iter().enumerate() {
                        flat.push(DmGestureOutputEvent {
                            kind: DM_GESTURE_OUT_DISPLAY_POINT,
                            cancel: u8::from(*cancel),
                            commit: u8::from(idx + 1 == points.len()),
                            pointer_id: pt.id,
                            active_count: count,
                            norm_x: pt.norm_x,
                            norm_y: pt.norm_y,
                            x_dp: pt.x_dp,
                            y_dp: pt.y_dp,
                            ..DmGestureOutputEvent::default()
                        });
                    }
                }
            }
        }
    }

    if let Some(len_out) = unsafe { out_count.as_mut() } {
        *len_out = flat.len();
    }
    if out_cap > 0 && out_buf.is_null() {
        return DM_MC_ERR_INVALID_ARG;
    }
    let to_copy = flat.len().min(out_cap);
    for (i, ev) in flat.iter().take(to_copy).enumerate() {
        unsafe { out_buf.add(i).write(*ev) };
    }
    if flat.len() > out_cap {
        DM_MC_ERR_BUFFER_TOO_SMALL
    } else {
        DM_MC_OK
    }
}

/// # Safety
/// `handle` must be a valid pointer. `out_buf` must be valid for `out_cap` items when `out_cap > 0`.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_canvas_gesture_reset(
    handle: *mut DmCanvasGesture,
    emit_cancel: u8,
    out_buf: *mut DmGestureOutputEvent,
    out_cap: usize,
    out_count: *mut usize,
) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let mut outputs = Vec::new();
    {
        let mut recognizer = lock_unpoison(&h.inner);
        recognizer.reset(emit_cancel != 0, &mut outputs);
    }
    unsafe { write_gesture_outputs(&outputs, out_buf, out_cap, out_count) }
}

/// Sets activation mode (`0 = stylus_window`, `1 = always`), enabled flag,
/// host OS flag (`is_mac_host`), and `pen_only_mode`.
///
/// # Safety
/// `handle` must be a valid non-null pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_canvas_gesture_set_activation_mode(
    handle: *mut DmCanvasGesture,
    mode: u8,
    enabled: u8,
    is_mac_host: u8,
    pen_only_mode: u8,
) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let mode_str = if mode == 1 {
        ActivationMode::Always.as_str()
    } else {
        ActivationMode::StylusWindow.as_str()
    };
    let mut recognizer = lock_unpoison(&h.inner);
    recognizer.set_config_with_pen_only(
        enabled != 0,
        mode_str,
        is_mac_host != 0,
        pen_only_mode != 0,
    );
    DM_MC_OK
}

/// Records stylus activity. Pass negative/non-finite `norm_x`/`norm_y` to update timestamp only.
///
/// # Safety
/// `handle` must be a valid non-null pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_canvas_gesture_record_stylus(
    handle: *mut DmCanvasGesture,
    now_ms: i64,
    norm_x: f32,
    norm_y: f32,
) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let mut recognizer = lock_unpoison(&h.inner);
    if norm_x.is_finite()
        && norm_y.is_finite()
        && (0.0..=1.0).contains(&norm_x)
        && (0.0..=1.0).contains(&norm_y)
    {
        recognizer.record_stylus_activity_with_pos(now_ms, norm_x, norm_y);
    } else {
        recognizer.record_stylus_activity(now_ms);
    }
    DM_MC_OK
}

/// # Safety
/// `handle` and `frame` must be valid non-null pointers. `frame.inputs` must be valid for
/// `frame.input_count` items when `frame.input_count > 0`. `out_buf` must be valid for `out_cap`
/// items when `out_cap > 0`.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_canvas_gesture_process(
    handle: *mut DmCanvasGesture,
    frame: *const DmGestureFrameInput,
    out_buf: *mut DmGestureOutputEvent,
    out_cap: usize,
    out_count: *mut usize,
) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let Some(f) = (unsafe { frame.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    if f.input_count > MAX_GESTURE_INPUTS || (f.input_count > 0 && f.inputs.is_null()) {
        return DM_MC_ERR_INVALID_ARG;
    }

    let mut stack_inputs: Vec<PointerInput> = Vec::with_capacity(f.input_count);
    if f.input_count > 0 {
        let slice = unsafe { std::slice::from_raw_parts(f.inputs, f.input_count) };
        for p in slice {
            stack_inputs.push(PointerInput {
                id: p.id,
                phase: p.phase,
                x_dp: p.x_dp,
                y_dp: p.y_dp,
                major_dp: p.major_dp,
                normalized_size: p.normalized_size,
                canceled: p.canceled != 0,
            });
        }
    }

    let touch_frame = TouchFrameInput {
        now_ms: f.now_ms,
        surface_width_dp: f.surface_width_dp,
        surface_height_dp: f.surface_height_dp,
        inputs: &stack_inputs,
        is_drawing_tablet_surface: f.is_drawing_tablet_surface != 0,
        pen_in_range: f.pen_in_range != 0,
        pen_tip_down: f.pen_tip_down != 0,
        pen_last_inactive_at_ms: f.pen_last_inactive_at_ms,
        global_cancel: f.global_cancel != 0,
    };

    let mut outputs = Vec::new();
    {
        let mut recognizer = lock_unpoison(&h.inner);
        recognizer.process_touch_frame(&touch_frame, &mut outputs);
    }
    unsafe { write_gesture_outputs(&outputs, out_buf, out_cap, out_count) }
}

// ============================================================================
// Hot-path exports: Vibe PTT state machine
// ============================================================================

#[inline]
fn ptt_state_to_u8(s: PttState) -> u8 {
    match s {
        PttState::Idle => 0,
        PttState::Holding => 1,
        PttState::Locked => 2,
        PttState::TailHold => 3,
        PttState::Stopping => 4,
        PttState::AutoSending => 5,
    }
}

#[inline]
fn ptt_zone_to_u8(z: PttZone) -> u8 {
    match z {
        PttZone::Normal => 0,
        PttZone::Cancel => 1,
        PttZone::Lock => 2,
        PttZone::Send => 3,
    }
}

#[inline]
fn ptt_zone_from_u8(z: u8) -> PttZone {
    match z {
        1 => PttZone::Cancel,
        2 => PttZone::Lock,
        3 => PttZone::Send,
        _ => PttZone::Normal,
    }
}

#[inline]
fn trigger_mode_from_u8(m: u8) -> TriggerMode {
    match m {
        1 => TriggerMode::TapToggle,
        2 => TriggerMode::DoubleTapToggle,
        _ => TriggerMode::Hold,
    }
}

#[inline]
fn ptt_timer_kind_to_u8(k: PttTimerKind) -> u8 {
    match k {
        PttTimerKind::PreKeyStart => 0,
        PttTimerKind::StartDoubleTap => 1,
        PttTimerKind::TailHold => 2,
        PttTimerKind::StopDoubleTap => 3,
        PttTimerKind::AutoSend => 4,
    }
}

fn convert_ptt_action(a: PttAction) -> DmPttAction {
    match a {
        PttAction::KeyDown {
            mod_mask,
            hid_usage,
        } => DmPttAction {
            kind: DM_PTT_ACT_KEY_DOWN,
            mod_mask,
            hid_usage,
            ..DmPttAction::default()
        },
        PttAction::KeyUp {
            mod_mask,
            hid_usage,
        } => DmPttAction {
            kind: DM_PTT_ACT_KEY_UP,
            mod_mask,
            hid_usage,
            ..DmPttAction::default()
        },
        PttAction::ReleaseAll => DmPttAction {
            kind: DM_PTT_ACT_RELEASE_ALL,
            ..DmPttAction::default()
        },
        PttAction::SetMicMuted { muted } => DmPttAction {
            kind: DM_PTT_ACT_SET_MIC_MUTED,
            muted: u8::from(muted),
            ..DmPttAction::default()
        },
        PttAction::ScheduleTimer { id, kind, delay_ms } => DmPttAction {
            kind: DM_PTT_ACT_SCHEDULE_TIMER,
            timer_kind: ptt_timer_kind_to_u8(kind),
            timer_id: id,
            delay_ms,
            ..DmPttAction::default()
        },
        PttAction::CancelTimer { id } => DmPttAction {
            kind: DM_PTT_ACT_CANCEL_TIMER,
            timer_id: id,
            ..DmPttAction::default()
        },
        PttAction::StateChanged { state, zone } => DmPttAction {
            kind: DM_PTT_ACT_STATE_CHANGED,
            state: ptt_state_to_u8(state),
            zone: ptt_zone_to_u8(zone),
            ..DmPttAction::default()
        },
    }
}

unsafe fn write_ptt_outputs(
    snapshot: DmPttStateSnapshot,
    actions: &[PttAction],
    out_state: *mut DmPttStateSnapshot,
    out_actions: *mut DmPttAction,
    out_cap: usize,
    out_count: *mut usize,
) -> i32 {
    if let Some(st) = unsafe { out_state.as_mut() } {
        *st = snapshot;
    }
    if let Some(len_out) = unsafe { out_count.as_mut() } {
        *len_out = actions.len();
    }
    if out_cap > 0 && out_actions.is_null() {
        return DM_MC_ERR_INVALID_ARG;
    }
    let to_copy = actions.len().min(out_cap);
    for (i, a) in actions.iter().take(to_copy).enumerate() {
        unsafe { out_actions.add(i).write(convert_ptt_action(*a)) };
    }
    if actions.len() > out_cap {
        DM_MC_ERR_BUFFER_TOO_SMALL
    } else {
        DM_MC_OK
    }
}

#[no_mangle]
pub extern "C" fn dm_mc_vibe_ptt_create(double_tap_gap_ms: i64) -> *mut DmVibePtt {
    let gap = if double_tap_gap_ms > 0 {
        double_tap_gap_ms
    } else {
        vibe_ptt::DEFAULT_DOUBLE_TAP_GAP_MS
    };
    Box::into_raw(Box::new(DmVibePtt {
        inner: Mutex::new(VibePttController::with_double_tap_gap_ms(gap)),
    }))
}

/// # Safety
/// `handle` must be null or a pointer returned by [`dm_mc_vibe_ptt_create`].
#[no_mangle]
pub unsafe extern "C" fn dm_mc_vibe_ptt_destroy(handle: *mut DmVibePtt) {
    if !handle.is_null() {
        drop(unsafe { Box::from_raw(handle) });
    }
}

/// # Safety
/// `handle` must be valid. `out_actions` must be valid for `out_cap` items when `out_cap > 0`.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_vibe_ptt_reset(
    handle: *mut DmVibePtt,
    emit_toggle_stop: u8,
    out_state: *mut DmPttStateSnapshot,
    out_actions: *mut DmPttAction,
    out_cap: usize,
    out_count: *mut usize,
) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let (actions, snapshot) = {
        let mut ptt = lock_unpoison(&h.inner);
        let acts = ptt.abort_safety(emit_toggle_stop != 0);
        let snap = DmPttStateSnapshot {
            state: ptt_state_to_u8(ptt.state()),
            zone: ptt_zone_to_u8(ptt.zone()),
            is_active: u8::from(ptt.is_active()),
            is_dictation_started: u8::from(ptt.is_dictation_started()),
            zone_changed: 0,
        };
        (acts, snap)
    };
    unsafe {
        write_ptt_outputs(
            snapshot,
            &actions,
            out_state,
            out_actions,
            out_cap,
            out_count,
        )
    }
}

/// # Safety
/// `handle` and `event` must be valid non-null pointers.
/// `out_actions` must be valid for `out_cap` items when `out_cap > 0`.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_vibe_ptt_step(
    handle: *mut DmVibePtt,
    event: *const DmPttEvent,
    out_state: *mut DmPttStateSnapshot,
    out_actions: *mut DmPttAction,
    out_cap: usize,
    out_count: *mut usize,
) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let Some(ev) = (unsafe { event.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };

    let (actions, snapshot, status_ok) = {
        let mut ptt = lock_unpoison(&h.inner);
        let mut zone_changed = false;
        let mut ok = true;
        let acts = match ev.kind {
            DM_PTT_EVENT_START => {
                let tail_ms = if ev.tail_hold_ms > 0 {
                    ev.tail_hold_ms
                } else {
                    vibe_ptt::DEFAULT_TAIL_HOLD_MS
                };
                let auto_ms = if ev.auto_send_delay_ms > 0 {
                    ev.auto_send_delay_ms
                } else {
                    vibe_ptt::DEFAULT_AUTO_SEND_DELAY_MS
                };
                ptt.start_press(PttStartOptions {
                    hotkey: PttHotkeyConfig {
                        mod_mask: ev.mod_mask,
                        hid_usage: ev.hid_usage,
                        trigger_mode: trigger_mode_from_u8(ev.trigger_mode),
                    },
                    using_phone_mic: ev.using_phone_mic != 0,
                    tail_hold_ms: tail_ms,
                    auto_send_delay_ms: auto_ms,
                    cancel_sends_esc: ev.cancel_sends_esc != 0,
                })
            }
            DM_PTT_EVENT_MOVE => {
                if ev.use_explicit_zone != 0 {
                    let next = ptt_zone_from_u8(ev.explicit_zone);
                    zone_changed = next != ptt.zone() && ptt.state() == PttState::Holding;
                    ptt.update_swipe_zone(next)
                } else {
                    let (upd, list) = ptt.update_drag(ev.dx, ev.dy);
                    zone_changed = upd.changed;
                    list
                }
            }
            DM_PTT_EVENT_END => ptt.release_press(),
            DM_PTT_EVENT_CANCEL => match ptt.state() {
                PttState::Locked => ptt.cancel_locked(),
                PttState::Holding => {
                    let mut list = ptt.update_swipe_zone(PttZone::Cancel);
                    list.extend(ptt.release_press());
                    list
                }
                _ => ptt.abort_safety(ev.emit_toggle_stop != 0),
            },
            DM_PTT_EVENT_TICK => ptt.on_timer_fired(ev.timer_id),
            DM_PTT_EVENT_FINISH_LOCKED => ptt.finish_locked(ev.auto_send_enter != 0),
            DM_PTT_EVENT_ABORT_SAFETY => ptt.abort_safety(ev.emit_toggle_stop != 0),
            DM_PTT_EVENT_SET_DOUBLE_TAP_GAP => {
                if ev.tail_hold_ms > 0 {
                    ptt.set_double_tap_gap_ms(ev.tail_hold_ms);
                }
                Vec::new()
            }
            _ => {
                ok = false;
                Vec::new()
            }
        };
        let snap = DmPttStateSnapshot {
            state: ptt_state_to_u8(ptt.state()),
            zone: ptt_zone_to_u8(ptt.zone()),
            is_active: u8::from(ptt.is_active()),
            is_dictation_started: u8::from(ptt.is_dictation_started()),
            zone_changed: u8::from(zone_changed),
        };
        (acts, snap, ok)
    };

    if !status_ok {
        return DM_MC_ERR_INVALID_ARG;
    }
    unsafe {
        write_ptt_outputs(
            snapshot,
            &actions,
            out_state,
            out_actions,
            out_cap,
            out_count,
        )
    }
}

// ============================================================================
// Hot-path exports: microphone session gate
// ============================================================================

#[no_mangle]
pub extern "C" fn dm_mc_mic_gate_create() -> *mut DmMicGate {
    Box::into_raw(Box::new(DmMicGate {
        inner: Mutex::new(MicSessionGate::new()),
    }))
}

/// # Safety
/// `handle` must be null or a pointer returned by [`dm_mc_mic_gate_create`].
#[no_mangle]
pub unsafe extern "C" fn dm_mc_mic_gate_destroy(handle: *mut DmMicGate) {
    if !handle.is_null() {
        drop(unsafe { Box::from_raw(handle) });
    }
}

/// # Safety
/// `handle` must be a valid non-null pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_mic_gate_reset(handle: *mut DmMicGate) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    *lock_unpoison(&h.inner) = MicSessionGate::new();
    DM_MC_OK
}

/// # Safety
/// `handle`, `input`, and `output` must be valid non-null pointers.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_mic_gate_step(
    handle: *mut DmMicGate,
    input: *const DmMicGateInput,
    output: *mut DmMicGateOutput,
) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let Some(inp) = (unsafe { input.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let Some(out) = (unsafe { output.as_mut() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };

    let mut gate = lock_unpoison(&h.inner);
    let mut res = DmMicGateOutput::default();

    match inp.op {
        DM_MIC_OP_HOST_SNAPSHOT => {
            let sync = gate.on_host_snapshot(
                inp.streaming != 0,
                inp.live_session_gen,
                inp.live_host_request_gen,
                inp.host_requested != 0,
                inp.remote_muted != 0,
                inp.control_seq,
            );
            res.host_action = match sync.action {
                HostAction::None => 0,
                HostAction::StartOrRequestPermission => 1,
                HostAction::UpdateMute => 2,
                HostAction::StopAndClear => 3,
                HostAction::RejectBackgroundStart => 4,
            };
            res.remote_muted = u8::from(sync.remote_muted);
        }
        DM_MIC_OP_BEGIN_PERMISSION_REQUEST => {
            if let Some(tok) = gate.begin_permission_request() {
                res.has_token = 1;
                res.token_local_gen = tok.local_gen;
                res.token_session_gen = tok.session_gen;
                res.token_host_request_gen = tok.host_request_gen;
            }
        }
        DM_MIC_OP_PERMISSION_RESULT => {
            let token = if inp.has_token != 0 {
                Some(PermissionToken {
                    local_gen: inp.token_local_gen,
                    session_gen: inp.token_session_gen,
                    host_request_gen: inp.token_host_request_gen,
                })
            } else {
                None
            };
            let decision = gate.on_permission_result(
                token,
                inp.granted != 0,
                inp.streaming != 0,
                inp.live_session_gen,
                inp.live_host_request_gen,
                inp.host_requested != 0,
            );
            res.permission_decision = match decision {
                PermissionDecision::IgnoreStale => 0,
                PermissionDecision::StartCapture => 1,
                PermissionDecision::ReportDenied => 2,
            };
        }
        DM_MIC_OP_CAN_START_CAPTURE_NOW => {
            res.bool_result = u8::from(gate.can_start_capture_now(
                inp.streaming != 0,
                inp.live_session_gen,
                inp.live_host_request_gen,
                inp.host_requested != 0,
            ));
        }
        DM_MIC_OP_CAPTURE_STARTED => {
            gate.on_capture_started(
                inp.live_session_gen,
                inp.live_host_request_gen,
                inp.local_muted != 0,
            );
        }
        DM_MIC_OP_CAPTURE_STOPPED => {
            gate.on_capture_stopped();
        }
        DM_MIC_OP_TRUE_BACKGROUND => {
            res.bool_result = u8::from(gate.on_true_background());
        }
        DM_MIC_OP_FOREGROUND => {
            res.bool_result = u8::from(gate.on_foreground(
                inp.streaming != 0,
                inp.live_session_gen,
                inp.live_host_request_gen,
                inp.host_requested != 0,
                inp.remote_muted != 0,
            ));
        }
        DM_MIC_OP_TRANSIENT_PAUSE => {
            gate.on_transient_pause();
        }
        DM_MIC_OP_WORK_MODE_CHANGED => {
            gate.on_work_mode_changed();
        }
        DM_MIC_OP_DISCONNECT_OR_STOP => {
            res.bool_result = u8::from(gate.on_disconnect_or_stop_service());
        }
        DM_MIC_OP_SET_LOCAL_MUTED => {
            gate.set_local_muted(inp.local_muted != 0);
        }
        _ => return DM_MC_ERR_INVALID_ARG,
    }

    res.in_foreground = u8::from(gate.is_in_foreground());
    res.capture_active = u8::from(gate.is_capture_active());
    res.local_muted = u8::from(gate.is_local_muted());
    res.permission_pending = u8::from(gate.is_permission_pending());
    res.session_gen = gate.session_gen();
    res.host_request_gen = gate.host_request_gen();
    res.local_request_gen = gate.local_request_gen();
    *out = res;
    DM_MC_OK
}

// ============================================================================
// Hot-path exports: display transition
// ============================================================================

#[no_mangle]
pub extern "C" fn dm_mc_display_transition_create() -> *mut DmDisplayTransition {
    Box::into_raw(Box::new(DmDisplayTransition {
        inner: Mutex::new(DisplayTransitionState::new()),
    }))
}

/// # Safety
/// `handle` must be null or a pointer returned by [`dm_mc_display_transition_create`].
#[no_mangle]
pub unsafe extern "C" fn dm_mc_display_transition_destroy(handle: *mut DmDisplayTransition) {
    if !handle.is_null() {
        drop(unsafe { Box::from_raw(handle) });
    }
}

/// # Safety
/// `handle` must be a valid non-null pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_display_transition_reset(handle: *mut DmDisplayTransition) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    *lock_unpoison(&h.inner) = DisplayTransitionState::new();
    DM_MC_OK
}

#[inline]
fn static_str_ptr_len(s: &'static str) -> (*const u8, usize) {
    if s.is_empty() {
        (std::ptr::null(), 0)
    } else {
        (s.as_ptr(), s.len())
    }
}

#[inline]
fn stage_from_code(code: u8) -> &'static str {
    match code {
        1 => "streaming",
        2 => "reconfiguring",
        3 => "awaiting_first_idr",
        4 => "paused",
        5 => "idle",
        6 => "disconnected",
        7 => "stopped",
        8 => "failed",
        _ => "",
    }
}

/// # Safety
/// `handle`, `input`, and `output` must be valid non-null pointers. When
/// `input.session_stage_len > 0`, `input.session_stage_ptr` must be valid UTF-8.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_display_transition_step(
    handle: *mut DmDisplayTransition,
    input: *const DmDisplayTransitionInput,
    output: *mut DmDisplayTransitionOutput,
) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let Some(inp) = (unsafe { input.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let Some(out) = (unsafe { output.as_mut() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };

    let mut dt = lock_unpoison(&h.inner);
    match inp.op {
        DM_DT_OP_SESSION_SAMPLE => {
            let stage = if !inp.session_stage_ptr.is_null() && inp.session_stage_len > 0 {
                let Some(s) =
                    (unsafe { read_utf8_slice(inp.session_stage_ptr, inp.session_stage_len) })
                else {
                    return DM_MC_ERR_INVALID_ARG;
                };
                s
            } else {
                stage_from_code(inp.session_stage_code)
            };
            let health = if inp.has_health != 0 {
                Some(DisplayTransitionHealthSample {
                    in_foreground_with_surface: inp.in_foreground_with_surface != 0,
                    work_mode: inp.health_work_mode,
                    frames_received: inp.frames_received,
                    frames_rendered: inp.frames_rendered,
                    frames_dropped_waiting_keyframe: inp.frames_dropped_waiting_keyframe,
                    lan_unrecoverable: inp.lan_unrecoverable,
                    decoder_recoveries: inp.decoder_recoveries,
                    waiting_for_keyframe: inp.waiting_for_keyframe != 0,
                    reconnect_pending: inp.reconnect_pending != 0,
                })
            } else {
                None
            };
            let surface_gen = if inp.has_surface_gen != 0 {
                Some(inp.surface_generation)
            } else {
                None
            };
            dt.on_session_sample(
                inp.is_display_page != 0,
                inp.connected != 0,
                stage,
                inp.current_work_mode,
                inp.keyframes_rendered,
                inp.decoder_opens,
                inp.work_mode_ack_revision,
                inp.now_ms,
                health,
                surface_gen,
            );
        }
        DM_DT_OP_BEGIN_MODE_SWITCH => {
            dt.begin_mode_switch(
                inp.target_work_mode,
                inp.keyframes_rendered,
                inp.decoder_opens,
                inp.work_mode_ack_revision,
                inp.now_ms,
            );
        }
        DM_DT_OP_BEGIN_ORIENTATION_SWITCH => {
            dt.begin_orientation_switch(
                inp.target_portrait != 0,
                inp.keyframes_rendered,
                inp.decoder_opens,
                inp.now_ms,
            );
        }
        DM_DT_OP_SURFACE_GEN_CHANGED => {
            dt.on_surface_generation_changed(inp.surface_generation, inp.now_ms);
        }
        DM_DT_OP_PACKETS_RECEIVED => dt.on_packets_received(inp.surface_generation),
        DM_DT_OP_DECODED_OUTPUT => dt.on_decoded_output(inp.surface_generation),
        DM_DT_OP_FRAME_RENDER_COMMITTED => dt.on_frame_render_committed(inp.surface_generation),
        DM_DT_OP_SYSTEM_PRESENTED => dt.on_system_presented(inp.surface_generation),
        DM_DT_OP_WORK_MODE_REJECTED => dt.on_work_mode_rejected(),
        DM_DT_OP_CLEAR => dt.clear(),
        _ => return DM_MC_ERR_INVALID_ARG,
    }

    let (title_ptr, title_len) = static_str_ptr_len(dt.title());
    let (subtitle_ptr, subtitle_len) = static_str_ptr_len(dt.subtitle());
    let (readiness_label_ptr, readiness_label_len) = static_str_ptr_len(dt.readiness_label());
    let reason = match dt.reason() {
        TransitionReason::None => 0,
        TransitionReason::ModeSwitch => 1,
        TransitionReason::OrientationSwitch => 2,
        TransitionReason::FirstFrame => 3,
        TransitionReason::Reconfigure => 4,
        TransitionReason::StallRecovery => 5,
    };

    *out = DmDisplayTransitionOutput {
        visible: u8::from(dt.is_visible()),
        reason,
        readiness_stage: dt.readiness_stage() as i32,
        surface_generation: dt.surface_generation(),
        title_ptr,
        title_len,
        subtitle_ptr,
        subtitle_len,
        readiness_label_ptr,
        readiness_label_len,
    };
    DM_MC_OK
}

// ============================================================================
// Hot-path exports: display watchdog & auto-reconnect policy
// ============================================================================

#[no_mangle]
pub extern "C" fn dm_mc_display_watchdog_create() -> *mut DmDisplayWatchdog {
    Box::into_raw(Box::new(DmDisplayWatchdog {
        inner: Mutex::new(WatchdogInner {
            watchdog: DisplayRecoveryWatchdog::new(),
            reconnect: DisplayAutoReconnectPolicy::new(),
        }),
    }))
}

/// # Safety
/// `handle` must be null or a pointer returned by [`dm_mc_display_watchdog_create`].
#[no_mangle]
pub unsafe extern "C" fn dm_mc_display_watchdog_destroy(handle: *mut DmDisplayWatchdog) {
    if !handle.is_null() {
        drop(unsafe { Box::from_raw(handle) });
    }
}

/// # Safety
/// `handle` must be a valid non-null pointer.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_display_watchdog_reset(
    handle: *mut DmDisplayWatchdog,
    now_ms: i64,
) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let mut inner = lock_unpoison(&h.inner);
    inner.watchdog.reset(now_ms);
    inner.reconnect.reset_for_new_link_or_manual_reconnect();
    DM_MC_OK
}

/// # Safety
/// `handle`, `input`, and `output` must be valid non-null pointers.
#[no_mangle]
pub unsafe extern "C" fn dm_mc_display_watchdog_evaluate(
    handle: *mut DmDisplayWatchdog,
    input: *const DmDisplayWatchdogInput,
    output: *mut DmDisplayWatchdogOutput,
) -> i32 {
    let Some(h) = (unsafe { handle.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let Some(inp) = (unsafe { input.as_ref() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };
    let Some(out) = (unsafe { output.as_mut() }) else {
        return DM_MC_ERR_INVALID_ARG;
    };

    let mut inner = lock_unpoison(&h.inner);
    if inp.reset_reconnect_quota != 0 {
        inner.reconnect.reset_for_new_link_or_manual_reconnect();
    }

    let wd_sample = DisplayRecoveryWatchdogSample {
        now_ms: inp.now_ms,
        is_lan_transport: inp.is_lan_transport != 0,
        is_streaming: inp.is_streaming != 0,
        in_foreground_with_surface: inp.in_foreground_with_surface != 0,
        work_mode: inp.work_mode,
        fps: inp.fps,
        frames_received: inp.frames_received,
        frames_dropped_waiting_keyframe: inp.frames_dropped_waiting_keyframe,
        frames_submitted: inp.frames_submitted,
        frames_rendered: inp.frames_rendered,
        lan_unrecoverable: inp.lan_unrecoverable,
        decoder_recoveries: inp.decoder_recoveries,
        waiting_for_keyframe: inp.waiting_for_keyframe != 0,
    };
    let render_dead = inner.watchdog.evaluate_render_dead(&wd_sample);
    let in_grace = inner.watchdog.is_in_local_recovery_grace(inp.now_ms);

    let ar_sample = DisplayAutoReconnectSample {
        now_ms: inp.now_ms,
        is_streaming: inp.is_streaming != 0,
        in_foreground_with_surface: inp.in_foreground_with_surface != 0,
        reconnect_pending: inp.reconnect_pending != 0,
        render_dead,
        render_active: inp.render_active != 0,
        frames_rendered: inp.frames_rendered,
        decoder_recoveries: inp.decoder_recoveries,
    };
    let healthy_quota_reset = inner.reconnect.observe_render_sample(&ar_sample);
    let consumed = if render_dead && inp.consume_reconnect_if_dead != 0 {
        inner
            .reconnect
            .consume_auto_reconnect_attempt(inp.auto_reconnect_enabled != 0)
    } else {
        false
    };
    let can_reconnect = inner
        .reconnect
        .can_auto_reconnect(inp.auto_reconnect_enabled != 0);

    *out = DmDisplayWatchdogOutput {
        render_dead: u8::from(render_dead),
        in_local_recovery_grace: u8::from(in_grace),
        can_auto_reconnect: u8::from(can_reconnect),
        consumed_auto_reconnect: u8::from(consumed),
        healthy_quota_reset: u8::from(healthy_quota_reset),
        auto_reconnect_attempts: inner.reconnect.attempts(),
        last_render_progress_at_ms: inner.watchdog.last_render_progress_at_ms(),
        last_rendered_observed: inner.watchdog.last_rendered_observed(),
    };
    DM_MC_OK
}

// ============================================================================
// Cold-path unified JSON command dispatcher
// ============================================================================

/// # Safety
/// `ptr` and `len` must match a previous non-null allocation returned by
/// [`dm_mc_invoke_json`] (or be null / 0).
#[no_mangle]
pub unsafe extern "C" fn dm_mc_free_string(ptr: *mut u8, len: usize) {
    if ptr.is_null() || len == 0 {
        return;
    }
    unsafe {
        drop(Box::from_raw(std::ptr::slice_from_raw_parts_mut(ptr, len)));
    }
}

/// # Safety
/// `op` must be valid for `op_len` bytes, `req` must be valid for `req_len` bytes
/// (or null when `req_len == 0`), and `out_len` must be a valid non-null pointer.
/// The returned buffer must be released with [`dm_mc_free_string`].
#[no_mangle]
pub unsafe extern "C" fn dm_mc_invoke_json(
    op: *const u8,
    op_len: usize,
    req: *const u8,
    req_len: usize,
    out_len: *mut usize,
) -> *mut u8 {
    if out_len.is_null() {
        return std::ptr::null_mut();
    }

    let response = (|| -> Result<String, (&'static str, String)> {
        if op.is_null() || op_len == 0 || op_len > MAX_OP_LEN {
            return Err((
                "invalid_op",
                "op pointer is null or length out of bounds".to_owned(),
            ));
        }
        let op_str = unsafe { read_utf8_slice(op, op_len) }
            .ok_or_else(|| ("invalid_utf8", "op is not valid UTF-8".to_owned()))?;

        if req_len > mini_json::MAX_JSON_LENGTH {
            return Err(("invalid_json", JsonError::TooLong.to_string()));
        }
        let req_str = if req_len == 0 {
            "{}"
        } else if req.is_null() {
            return Err((
                "invalid_arg",
                "req pointer is null with non-zero length".to_owned(),
            ));
        } else {
            unsafe { read_utf8_slice(req, req_len) }
                .ok_or_else(|| ("invalid_utf8", "req is not valid UTF-8".to_owned()))?
        };

        let parsed = if req_str.trim().is_empty() {
            JsonValue::Object(BTreeMap::new())
        } else {
            mini_json::parse(req_str).map_err(|e| ("invalid_json", e.to_string()))?
        };
        let req_map = parsed.as_object().ok_or_else(|| {
            (
                "invalid_arg",
                "request JSON root must be an object".to_owned(),
            )
        })?;

        let data = dispatch_json_op(op_str, req_map)?;
        Ok(ok_envelope(data))
    })();

    let json = match response {
        Ok(s) => s,
        Err((code, msg)) => err_envelope(code, &msg),
    };
    unsafe { write_output_string(json, out_len) }
}

unsafe fn read_utf8_slice<'a>(ptr: *const u8, len: usize) -> Option<&'a str> {
    if len == 0 {
        return Some("");
    }
    if ptr.is_null() || len > isize::MAX as usize {
        return None;
    }
    let bytes = unsafe { std::slice::from_raw_parts(ptr, len) };
    std::str::from_utf8(bytes).ok()
}

unsafe fn write_output_string(json: String, out_len: *mut usize) -> *mut u8 {
    let boxed: Box<[u8]> = json.into_bytes().into_boxed_slice();
    let len = boxed.len();
    if len == 0 {
        unsafe { *out_len = 0 };
        return std::ptr::null_mut();
    }
    let raw = Box::into_raw(boxed) as *mut u8;
    unsafe { *out_len = len };
    raw
}

fn ok_envelope(data: JsonValue) -> String {
    let mut map = BTreeMap::new();
    map.insert("ok".to_owned(), JsonValue::Bool(true));
    map.insert("data".to_owned(), data);
    mini_json::to_json_string(&JsonValue::Object(map))
}

fn err_envelope(code: &str, message: &str) -> String {
    let mut map = BTreeMap::new();
    map.insert("ok".to_owned(), JsonValue::Bool(false));
    map.insert("code".to_owned(), JsonValue::String(code.to_owned()));
    map.insert("error".to_owned(), JsonValue::String(message.to_owned()));
    mini_json::to_json_string(&JsonValue::Object(map))
}

#[inline]
fn opt_f64(map: &BTreeMap<String, JsonValue>, key: &str, fallback: f64) -> f64 {
    map.get(key).and_then(JsonValue::as_f64).unwrap_or(fallback)
}

#[inline]
fn j_str(s: impl Into<String>) -> JsonValue {
    JsonValue::String(s.into())
}

#[inline]
fn j_int(v: i64) -> JsonValue {
    JsonValue::Int(v)
}

#[inline]
fn j_bool(v: bool) -> JsonValue {
    JsonValue::Bool(v)
}

#[inline]
fn j_float(v: f64) -> JsonValue {
    if v.is_finite() {
        JsonValue::Float(v)
    } else {
        JsonValue::Null
    }
}

fn dispatch_json_op(
    op: &str,
    req: &BTreeMap<String, JsonValue>,
) -> Result<JsonValue, (&'static str, String)> {
    match op {
        // 1. mobile_workspace
        "mobile_workspace.work_modes" => Ok(mw_work_modes(req)),
        "mobile_workspace.search_work_modes" => Ok(mw_search_work_modes(req)),
        "mobile_workspace.search_settings" => Ok(mw_search_settings(req)),
        "mobile_workspace.resolve_legacy_settings_redirect" => {
            Ok(mw_resolve_legacy_settings_redirect(req))
        }
        "mobile_workspace.hud_bar_normalize" => Ok(mw_hud_bar_normalize(req)),
        "mobile_workspace.mode_order_normalize" => Ok(mw_mode_order_normalize(req)),

        // 2. connection_diagnostics
        "connection_diagnostics.evaluate_health" => Ok(cd_evaluate_health(req)),
        "connection_diagnostics.classify_fault" => Ok(cd_classify_fault(req)),
        "connection_diagnostics.build_summary" => Ok(cd_build_summary(req)),

        // 3. default_connect_mode
        "default_connect_mode.evaluate" => Ok(dcm_evaluate(req)),

        // 4. input_share_consent
        "input_share_consent.evaluate" => Ok(isc_evaluate(req)),
        "input_share_consent.allowlist_parse_serialize" => Ok(isc_allowlist_parse_serialize(req)),

        // 5. tablet_express_keys
        "tablet_express_keys.default_config" => Ok(tek_default_config()),
        "tablet_express_keys.parse_normalize" => Ok(tek_parse_normalize(req)),
        "tablet_express_keys.format_shortcut" => Ok(tek_format_shortcut(req)),
        "tablet_express_keys.resolve_tap" => Ok(tek_resolve_tap(req)),

        // 6. touch_bar_scenes
        "touch_bar_scenes.default_config" => Ok(tbs_default_config()),
        "touch_bar_scenes.parse_normalize" => Ok(tbs_parse_normalize(req)),
        "touch_bar_scenes.match_app" => Ok(tbs_match_app(req)),
        "touch_bar_scenes.resolve_shortcut" => Ok(tbs_resolve_shortcut(req)),

        // 7. vibe_coding
        "vibe_coding.default_settings" => Ok(vc_default_settings()),
        "vibe_coding.parse_normalize" => Ok(vc_parse_normalize(req)),
        "vibe_coding.validate_prompt" => Ok(vc_validate_prompt(req)),
        "vibe_coding.resolve_profile_for_app" => Ok(vc_resolve_profile_for_app(req)),
        "vibe_coding.should_use_phone_mic" => Ok(vc_should_use_phone_mic(req)),

        _ => Err(("invalid_op", format!("unknown op: {op}"))),
    }
}

// ----------------------------------------------------------------------------
// 1. mobile_workspace JSON handlers
// ----------------------------------------------------------------------------

fn work_mode_to_json(spec: &WorkModeSpec) -> JsonValue {
    let mut m = BTreeMap::new();
    m.insert("id".to_owned(), j_str(spec.id));
    m.insert("title".to_owned(), j_str(spec.title));
    m.insert(
        "directionSubtitle".to_owned(),
        j_str(spec.direction_subtitle),
    );
    m.insert("directionHint".to_owned(), j_str(spec.direction_hint));
    m.insert("hostResource".to_owned(), j_str(spec.host_resource));
    m.insert("wireMode".to_owned(), j_int(i64::from(spec.wire_mode)));
    m.insert("carriesVideo".to_owned(), j_bool(spec.carries_video));
    m.insert("hiddenOnPhone".to_owned(), j_bool(spec.hidden_on_phone));
    m.insert(
        "requiresIndependentConsent".to_owned(),
        j_bool(spec.requires_independent_consent),
    );
    m.insert(
        "isSixthWorkMode".to_owned(),
        j_bool(spec.is_sixth_work_mode),
    );
    m.insert(
        "legacyAliases".to_owned(),
        JsonValue::Array(spec.legacy_aliases.iter().map(|&a| j_str(a)).collect()),
    );
    JsonValue::Object(m)
}

fn settings_hit_to_json(hit: &SettingsSearchHit) -> JsonValue {
    let item = hit.item;
    let mut m = BTreeMap::new();
    m.insert("itemId".to_owned(), j_str(item.item_id));
    m.insert("groupId".to_owned(), j_str(item.group.id()));
    m.insert("groupTitle".to_owned(), j_str(item.group.title()));
    m.insert("title".to_owned(), j_str(item.title));
    m.insert("pathLabel".to_owned(), j_str(item.path_label));
    m.insert("scopeLabel".to_owned(), j_str(item.scope_label));
    m.insert("applyTiming".to_owned(), j_str(item.apply_timing));
    m.insert("permissionNote".to_owned(), j_str(item.permission_note));
    m.insert("advanced".to_owned(), j_bool(item.advanced));
    m.insert("legacyEntryId".to_owned(), j_str(item.legacy_entry_id));
    m.insert("score".to_owned(), j_int(i64::from(hit.score)));
    m.insert("expandAdvanced".to_owned(), j_bool(hit.expand_advanced));
    m.insert("focusTargetId".to_owned(), j_str(hit.focus_target_id));
    JsonValue::Object(m)
}

fn mw_work_modes(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let filter_phone = req.get("isPhone").and_then(JsonValue::as_bool);
    let items: Vec<JsonValue> = match filter_phone {
        Some(is_phone) => mobile_workspace::visible_work_modes(is_phone)
            .iter()
            .map(work_mode_to_json)
            .collect(),
        None => mobile_workspace::work_modes()
            .iter()
            .map(work_mode_to_json)
            .collect(),
    };
    JsonValue::Array(items)
}

fn mw_search_work_modes(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let query = mini_json::opt_str(req, "query", "");
    let is_phone = mini_json::opt_bool(req, "isPhone", false);
    JsonValue::Array(
        mobile_workspace::search_work_modes(query, is_phone)
            .into_iter()
            .map(work_mode_to_json)
            .collect(),
    )
}

fn mw_search_settings(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let query = mini_json::opt_str(req, "query", "");
    let hits: Vec<JsonValue> = mobile_workspace::search_settings(query)
        .iter()
        .map(settings_hit_to_json)
        .collect();
    let mut out = BTreeMap::new();
    out.insert("hits".to_owned(), JsonValue::Array(hits));
    out.insert(
        "groups".to_owned(),
        JsonValue::Array(
            SettingsGroup::ALL
                .iter()
                .map(|g| {
                    let mut gm = BTreeMap::new();
                    gm.insert("id".to_owned(), j_str(g.id()));
                    gm.insert("title".to_owned(), j_str(g.title()));
                    JsonValue::Object(gm)
                })
                .collect(),
        ),
    );
    JsonValue::Object(out)
}

fn mw_resolve_legacy_settings_redirect(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let key = mini_json::opt_str(req, "legacyEntryKey", "");
    let hit = mobile_workspace::resolve_legacy_settings_redirect(key);
    let mut out = BTreeMap::new();
    out.insert("found".to_owned(), j_bool(hit.is_some()));
    out.insert(
        "hit".to_owned(),
        hit.as_ref().map_or(JsonValue::Null, settings_hit_to_json),
    );
    JsonValue::Object(out)
}

fn parse_hud_action(s: &str) -> Option<HudActionId> {
    match s.trim() {
        "return_home" => Some(HudActionId::ReturnHome),
        "work_mode" => Some(HudActionId::WorkMode),
        "rotate" => Some(HudActionId::Rotate),
        "floating_keyboard" => Some(HudActionId::FloatingKeyboard),
        "more" => Some(HudActionId::More),
        "disconnect" => Some(HudActionId::Disconnect),
        _ => None,
    }
}

fn hud_badge_id(badge: HudSafetyBadge) -> &'static str {
    match badge {
        HudSafetyBadge::StopControl => "stop_control",
        HudSafetyBadge::MicStatusAndMute => "mic_status_and_mute",
        HudSafetyBadge::PenPalmRejection => "pen_palm_rejection",
        HudSafetyBadge::DirectRetry => "direct_retry",
    }
}

fn mw_hud_bar_normalize(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let mut model = HudBarModel::new();
    if let Some(arr) = req.get("desired").and_then(JsonValue::as_array) {
        let desired: Vec<HudActionId> = arr
            .iter()
            .filter_map(JsonValue::as_str)
            .filter_map(parse_hud_action)
            .collect();
        model.customize_primary_bar(&desired);
    }

    let primary_actions: Vec<JsonValue> = model
        .primary_actions()
        .iter()
        .map(|a| {
            let mut m = BTreeMap::new();
            m.insert("id".to_owned(), j_str(a.id()));
            m.insert("title".to_owned(), j_str(a.title()));
            m.insert("preservesVideo".to_owned(), j_bool(a.preserves_video()));
            m.insert(
                "switchesWorkMode".to_owned(),
                j_bool(a.switches_work_mode()),
            );
            m.insert(
                "disconnectsSession".to_owned(),
                j_bool(a.disconnects_session()),
            );
            JsonValue::Object(m)
        })
        .collect();

    let safety = req
        .get("safety")
        .and_then(JsonValue::as_object)
        .map(|sm| HudSafetyState {
            mic_active: mini_json::opt_bool(sm, "micActive", false),
            mic_muted: mini_json::opt_bool(sm, "micMuted", false),
            input_share_active: mini_json::opt_bool(sm, "inputShareActive", false),
            pen_active: mini_json::opt_bool(sm, "penActive", false),
            fault_present: mini_json::opt_bool(sm, "faultPresent", false),
            fault_message: mini_json::opt_str(sm, "faultMessage", "").to_owned(),
        })
        .unwrap_or_default();

    let badges: Vec<JsonValue> = model
        .visible_safety_badges(&safety)
        .into_iter()
        .map(|b| {
            let mut m = BTreeMap::new();
            m.insert("id".to_owned(), j_str(hud_badge_id(b)));
            m.insert("label".to_owned(), j_str(b.label()));
            JsonValue::Object(m)
        })
        .collect();

    let mut out = BTreeMap::new();
    out.insert(
        "primaryActions".to_owned(),
        JsonValue::Array(primary_actions),
    );
    out.insert("safetyBadges".to_owned(), JsonValue::Array(badges));
    if let Some(cm) = req.get("capabilities").and_then(JsonValue::as_object) {
        let caps = HudCapabilities {
            can_change_resolution: mini_json::opt_bool(cm, "canChangeResolution", false),
            can_change_refresh_rate: mini_json::opt_bool(cm, "canChangeRefreshRate", false),
            can_change_quality: mini_json::opt_bool(cm, "canChangeQuality", false),
            can_change_touch_mode: mini_json::opt_bool(cm, "canChangeTouchMode", false),
            can_toggle_pen_only: mini_json::opt_bool(cm, "canTogglePenOnly", false),
            can_toggle_audio: mini_json::opt_bool(cm, "canToggleAudio", false),
            can_toggle_mic: mini_json::opt_bool(cm, "canToggleMic", false),
            mic_unlock_hint: mini_json::opt_str(cm, "micUnlockHint", "").to_owned(),
            can_sync_clipboard: mini_json::opt_bool(cm, "canSyncClipboard", false),
            clipboard_unlock_hint: mini_json::opt_str(cm, "clipboardUnlockHint", "").to_owned(),
            can_toggle_perf_overlay: mini_json::opt_bool(cm, "canTogglePerfOverlay", false),
            can_open_diagnostics: mini_json::opt_bool(cm, "canOpenDiagnostics", false),
            can_reconnect: mini_json::opt_bool(cm, "canReconnect", false),
            can_disconnect: mini_json::opt_bool(cm, "canDisconnect", false),
        };
        let drawer: Vec<JsonValue> = model
            .build_more_drawer(&caps)
            .into_iter()
            .map(|item| {
                let mut m = BTreeMap::new();
                m.insert("id".to_owned(), j_str(item.id));
                m.insert("title".to_owned(), j_str(item.title));
                m.insert("executable".to_owned(), j_bool(item.executable));
                m.insert("unlockHint".to_owned(), j_str(item.unlock_hint));
                JsonValue::Object(m)
            })
            .collect();
        out.insert("moreDrawer".to_owned(), JsonValue::Array(drawer));
    }
    JsonValue::Object(out)
}

fn mw_mode_order_normalize(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let is_phone = mini_json::opt_bool(req, "isPhone", false);
    let mut ctrl = ModeOrderController::new(is_phone);
    if let Some(serialized) = req.get("serialized").and_then(JsonValue::as_str) {
        ctrl.restore(serialized, is_phone);
    } else if let Some(order_arr) = req.get("order").and_then(JsonValue::as_array) {
        let mut obj = BTreeMap::new();
        obj.insert(
            "version".to_owned(),
            j_int(i64::from(mobile_workspace::MODE_ORDER_SCHEMA_VERSION)),
        );
        obj.insert("isPhone".to_owned(), j_bool(is_phone));
        obj.insert(
            "customLocked".to_owned(),
            j_bool(mini_json::opt_bool(req, "customLocked", true)),
        );
        obj.insert(
            "gridLayout".to_owned(),
            j_bool(mini_json::opt_bool(req, "gridLayout", true)),
        );
        obj.insert("order".to_owned(), JsonValue::Array(order_arr.to_vec()));
        let tmp = mini_json::to_json_string(&JsonValue::Object(obj));
        ctrl.restore(&tmp, is_phone);
    }
    if let Some(grid) = req.get("gridLayout").and_then(JsonValue::as_bool) {
        ctrl.set_grid_layout(grid);
    }
    let available: Option<Vec<&str>> = req
        .get("availableIds")
        .and_then(JsonValue::as_array)
        .map(|arr| arr.iter().filter_map(JsonValue::as_str).collect());
    let entries: Vec<JsonValue> = ctrl
        .entries(available.as_deref())
        .into_iter()
        .map(|e| {
            let mut m = BTreeMap::new();
            m.insert("id".to_owned(), j_str(e.id));
            m.insert("title".to_owned(), j_str(e.title));
            m.insert("available".to_owned(), j_bool(e.available));
            m.insert("quickEntry".to_owned(), j_bool(e.quick_entry));
            JsonValue::Object(m)
        })
        .collect();

    let mut out = BTreeMap::new();
    out.insert(
        "version".to_owned(),
        j_int(i64::from(mobile_workspace::MODE_ORDER_SCHEMA_VERSION)),
    );
    out.insert("isPhone".to_owned(), j_bool(ctrl.is_phone()));
    out.insert("customLocked".to_owned(), j_bool(ctrl.is_user_customized()));
    out.insert("gridLayout".to_owned(), j_bool(ctrl.is_grid_layout()));
    out.insert(
        "order".to_owned(),
        JsonValue::Array(
            ctrl.ordered_ids()
                .iter()
                .map(|s| j_str(s.clone()))
                .collect(),
        ),
    );
    out.insert("serialized".to_owned(), j_str(ctrl.serialize()));
    out.insert("entries".to_owned(), JsonValue::Array(entries));
    JsonValue::Object(out)
}

// ----------------------------------------------------------------------------
// 2. connection_diagnostics JSON handlers
// ----------------------------------------------------------------------------

fn cd_evaluate_health(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let input = HealthInput {
        connected: mini_json::opt_bool(req, "connected", false),
        frame_ready: mini_json::opt_bool(req, "frameReady", false),
        channel_label: mini_json::opt_str(req, "channelLabel", "USB").to_owned(),
        rtt_ms: opt_f64(req, "rttMs", -1.0),
        loss_pct: opt_f64(req, "lossPct", 0.0),
        fps: mini_json::opt_i32(req, "fps", 0),
        target_refresh_hz: opt_f64(req, "targetRefreshHz", 60.0),
        decoder_out_max_gap_ms: opt_f64(req, "decoderOutMaxGapMs", 0.0),
        decoder_push_max_gap_ms: opt_f64(req, "decoderPushMaxGapMs", 0.0),
        decoder_out_jitter_3x: mini_json::opt_i64(req, "decoderOutJitter3x", 0),
        decoder_push_jitter_3x: mini_json::opt_i64(req, "decoderPushJitter3x", 0),
        waiting_for_keyframe: mini_json::opt_bool(req, "waitingForKeyframe", false),
        recovering: mini_json::opt_bool(req, "recovering", false),
    };
    let r = connection_diagnostics::evaluate_connection_health(&input);
    let mut out = BTreeMap::new();
    out.insert("stabilityPct".to_owned(), j_int(i64::from(r.stability_pct)));
    out.insert("title".to_owned(), j_str(r.title));
    out.insert("subtitle".to_owned(), j_str(r.subtitle));
    out.insert("isUnstable".to_owned(), j_bool(r.is_unstable));
    out.insert("hasSevereJitter".to_owned(), j_bool(r.has_severe_jitter));
    out.insert(
        "hasModerateJitter".to_owned(),
        j_bool(r.has_moderate_jitter),
    );
    out.insert(
        "singleIdleWakeSpike".to_owned(),
        j_bool(r.single_idle_wake_spike),
    );
    out.insert("worstGapMs".to_owned(), j_float(r.worst_gap_ms));
    JsonValue::Object(out)
}

fn parse_diagnostic_signals(m: &BTreeMap<String, JsonValue>) -> DiagnosticSignals {
    let mut s = DiagnosticSignals::default();
    if let Some(v) = m.get("clientPlatform").and_then(JsonValue::as_str) {
        s.client_platform = v.to_owned();
    }
    if let Some(v) = m.get("linkState").and_then(JsonValue::as_str) {
        s.link_state = v.to_owned();
    }
    s.link_message = mini_json::opt_str(m, "linkMessage", "").to_owned();
    s.frame_ready = mini_json::opt_bool(m, "frameReady", false);
    s.disconnected = mini_json::opt_bool(m, "disconnected", false);
    s.peer_disconnected = mini_json::opt_bool(m, "peerDisconnected", false);
    s.user_disconnected = mini_json::opt_bool(m, "userDisconnected", false);
    s.session_stage = mini_json::opt_str(m, "sessionStage", "").to_owned();
    s.engine_failure = mini_json::opt_str(m, "engineFailure", "").to_owned();
    s.engine_error = mini_json::opt_str(m, "engineError", "").to_owned();
    s.authorizing_elapsed_ms = mini_json::opt_i64(m, "authorizingElapsedMs", 0);
    s.waiting_elapsed_ms = mini_json::opt_i64(m, "waitingElapsedMs", 0);
    s.is_phone = mini_json::opt_bool(m, "isPhone", false);
    if let Some(v) = m.get("hostLabel").and_then(JsonValue::as_str) {
        s.host_label = v.to_owned();
    }
    s.active_transport = mini_json::opt_str(m, "activeTransport", "").to_owned();
    s.lan_is_usb_ip = mini_json::opt_bool(m, "lanIsUsbIp", false);
    s.client_supports_hevc444 = mini_json::opt_bool(m, "clientSupportsHevc444", false);
    s.active_codec = mini_json::opt_str(m, "activeCodec", "").to_owned();
    s.active_resolution = mini_json::opt_str(m, "activeResolution", "").to_owned();
    s.fps = mini_json::opt_i32(m, "fps", 0);
    s.bitrate_mbps = opt_f64(m, "bitrateMbps", 0.0);
    s.link_rtt_ms = opt_f64(m, "linkRttMs", -1.0);
    s.decode_avg_ms = opt_f64(m, "decodeAvgMs", -1.0);
    s.app_version_name = mini_json::opt_str(m, "appVersionName", "").to_owned();
    s.device_model = mini_json::opt_str(m, "deviceModel", "").to_owned();
    if let Some(v) = m.get("defaultConnectMode").and_then(JsonValue::as_str) {
        s.default_connect_mode = v.to_owned();
    }
    s.last_work_mode = mini_json::opt_str(m, "lastWorkMode", "").to_owned();
    s.measured_bitrate_kbps = opt_f64(m, "measuredBitrateKbps", 0.0);
    s.target_bitrate_kbps = mini_json::opt_i64(m, "targetBitrateKbps", 0);
    s.client_receive_window_fps = opt_f64(m, "clientReceiveWindowFps", 0.0);
    s.client_submit_window_fps = opt_f64(m, "clientSubmitWindowFps", 0.0);
    s.client_render_window_fps = opt_f64(m, "clientRenderWindowFps", 0.0);
    s.keyframe_count = mini_json::opt_i64(m, "keyframeCount", 0);
    s.keyframe_window = mini_json::opt_i64(m, "keyframeWindow", 0);
    s.mft_congestion = mini_json::opt_i64(m, "mftCongestion", 0);
    s.mft_congestion_window = mini_json::opt_i64(m, "mftCongestionWindow", 0);
    s.mft_congestion_applicable = m
        .get("mftCongestionApplicable")
        .and_then(JsonValue::as_bool);
    s.idr_reject = mini_json::opt_i64(m, "idrReject", 0);
    s.idr_reject_window = mini_json::opt_i64(m, "idrRejectWindow", 0);
    s.unrecoverable = mini_json::opt_i64(m, "unrecoverable", 0);
    s.unrecoverable_window = mini_json::opt_i64(m, "unrecoverableWindow", 0);
    s.udp_bytes_received = mini_json::opt_i64(m, "udpBytesReceived", 0);
    s.udp_data_bytes_received = mini_json::opt_i64(m, "udpDataBytesReceived", 0);
    s.udp_fec_bytes_received = mini_json::opt_i64(m, "udpFecBytesReceived", 0);
    s.udp_bytes_window = mini_json::opt_i64(m, "udpBytesWindow", 0);
    s.udp_data_bytes_window = mini_json::opt_i64(m, "udpDataBytesWindow", 0);
    s.udp_fec_bytes_window = mini_json::opt_i64(m, "udpFecBytesWindow", 0);
    s.tcp_bytes_received = mini_json::opt_i64(m, "tcpBytesReceived", 0);
    s.tcp_bytes_sent = mini_json::opt_i64(m, "tcpBytesSent", 0);
    s.tcp_bytes_window = mini_json::opt_i64(m, "tcpBytesWindow", 0);
    s.tcp_fallback_frames = mini_json::opt_i64(m, "tcpFallbackFrames", 0);
    s.tcp_video_frames = mini_json::opt_i64(m, "tcpVideoFrames", 0);
    s.recovery_requests = mini_json::opt_i64(m, "recoveryRequests", 0);
    s.recovery_peer_requests = mini_json::opt_i64(m, "recoveryPeerRequests", 0);
    s.recovery_congestion_requests = mini_json::opt_i64(m, "recoveryCongestionRequests", 0);
    s.recovery_client_requests = mini_json::opt_i64(m, "recoveryClientRequests", 0);
    s.recovery_completed = mini_json::opt_i64(m, "recoveryCompleted", 0);
    s.recovery_superseded = mini_json::opt_i64(m, "recoverySuperseded", 0);
    s.recovery_pending = mini_json::opt_i64(m, "recoveryPending", 0);
    s.recovery_last_wait_ns = mini_json::opt_i64(m, "recoveryLastWaitNs", 0);
    s.recovery_max_wait_ns = mini_json::opt_i64(m, "recoveryMaxWaitNs", 0);
    if let Some(v) = m.get("recoveryLastSource").and_then(JsonValue::as_str) {
        s.recovery_last_source = v.to_owned();
    }
    s.last_disconnect_valid = mini_json::opt_bool(m, "lastDisconnectValid", false);
    s.last_disconnect_reason = mini_json::opt_str(m, "lastDisconnectReason", "").to_owned();
    s.last_disconnect_generation = mini_json::opt_i64(m, "lastDisconnectGeneration", 0);
    s.last_disconnect_link_id = mini_json::opt_i64(m, "lastDisconnectLinkId", 0);
    s.last_disconnect_at_unix_ms = mini_json::opt_i64(m, "lastDisconnectAtUnixMs", 0);
    s.reconnect_attempts = mini_json::opt_i64(m, "reconnectAttempts", 0);
    s.reconnect_completed = mini_json::opt_i64(m, "reconnectCompleted", 0);
    s.reconnect_last_duration_ms = mini_json::opt_i64(m, "reconnectLastDurationMs", 0);
    s.reconnect_max_duration_ms = mini_json::opt_i64(m, "reconnectMaxDurationMs", 0);
    s.reconnect_last_source = mini_json::opt_str(m, "reconnectLastSource", "").to_owned();
    s.decoder_push_jitter_3x = mini_json::opt_i64(m, "decoderPushJitter3x", 0);
    s.decoder_out_jitter_3x = mini_json::opt_i64(m, "decoderOutJitter3x", 0);
    s.decoder_win_push_jitter_3x = mini_json::opt_i64(m, "decoderWinPushJitter3x", 0);
    s.decoder_win_out_jitter_3x = mini_json::opt_i64(m, "decoderWinOutJitter3x", 0);
    s
}

fn fault_kind_from_str(s: &str) -> FaultKind {
    match s.trim() {
        "device_auth_pending" => FaultKind::DeviceAuthPending,
        "cable_or_host_unready" => FaultKind::CableOrHostUnready,
        "port_occupied_or_busy" => FaultKind::PortOccupiedOrBusy,
        "windows_winusb" => FaultKind::WindowsWinUsb,
        "suspected_non_aoa" => FaultKind::SuspectedNonAoa,
        "host_sleep_recovery" => FaultKind::HostSleepRecovery,
        _ => FaultKind::None,
    }
}

fn attribution_to_json(a: &FaultAttribution) -> JsonValue {
    let mut m = BTreeMap::new();
    m.insert("kind".to_owned(), j_str(a.kind.id()));
    m.insert("isWarning".to_owned(), j_bool(a.is_warning));
    m.insert("badgeText".to_owned(), j_str(a.badge_text.clone()));
    m.insert("title".to_owned(), j_str(a.title.clone()));
    m.insert("detail".to_owned(), j_str(a.detail.clone()));
    JsonValue::Object(m)
}

fn cd_classify_fault(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let signals_map = req
        .get("signals")
        .and_then(JsonValue::as_object)
        .unwrap_or(req);
    let signals = parse_diagnostic_signals(signals_map);
    let attribution = connection_diagnostics::classify_client_connection_fault(&signals);
    attribution_to_json(&attribution)
}

fn cd_build_summary(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let signals_map = req
        .get("signals")
        .and_then(JsonValue::as_object)
        .unwrap_or(req);
    let signals = parse_diagnostic_signals(signals_map);
    let attribution = req
        .get("attribution")
        .and_then(JsonValue::as_object)
        .map(|am| FaultAttribution {
            kind: fault_kind_from_str(mini_json::opt_str(am, "kind", "none")),
            is_warning: mini_json::opt_bool(am, "isWarning", false),
            badge_text: mini_json::opt_str(am, "badgeText", "").to_owned(),
            title: mini_json::opt_str(am, "title", "").to_owned(),
            detail: mini_json::opt_str(am, "detail", "").to_owned(),
        })
        .unwrap_or_else(|| connection_diagnostics::classify_client_connection_fault(&signals));
    let summary = connection_diagnostics::build_diagnostic_summary(&signals, &attribution);
    let mut out = BTreeMap::new();
    out.insert("summary".to_owned(), j_str(summary));
    out.insert("attribution".to_owned(), attribution_to_json(&attribution));
    JsonValue::Object(out)
}

// ----------------------------------------------------------------------------
// 3. default_connect_mode JSON handler
// ----------------------------------------------------------------------------

fn dcm_evaluate(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let raw_pref = mini_json::opt_str(req, "rawPreference", default_connect_mode::MODE_STAY_HOME);
    let raw_last = mini_json::opt_str(req, "rawLastWorkMode", "");
    let pending_intent = req
        .get("pendingIntent")
        .and_then(JsonValue::as_object)
        .map(|pm| {
            PendingTaskIntent::new(
                mini_json::opt_str(pm, "hostId", ""),
                mini_json::opt_str(pm, "targetMode", ""),
                mini_json::opt_str(pm, "transportPreference", ""),
                mini_json::opt_bool(pm, "explicitUserClick", false),
                mini_json::opt_bool(pm, "createdBeforeRestart", false),
            )
        });

    let mut ctrl = SessionController::new();
    if mini_json::opt_bool(req, "autoEnterConsumed", false) {
        ctrl.mark_active_session_consumed();
    }
    let input = EvaluateInput {
        connected: mini_json::opt_bool(req, "connected", false),
        session_ready: mini_json::opt_bool(req, "sessionReady", false),
        frame_ready: mini_json::opt_bool(req, "frameReady", false),
        is_on_home_page: mini_json::opt_bool(req, "isOnHomePage", true),
        raw_preference: raw_pref,
        raw_last_work_mode: raw_last,
        host_supports_mirror_display: mini_json::opt_bool(req, "hostSupportsMirrorDisplay", true),
        host_supports_stylus_pen: mini_json::opt_bool(req, "hostSupportsStylusPen", true),
        is_phone: mini_json::opt_bool(req, "isPhone", false),
        input_share_consent_granted: mini_json::opt_bool(req, "inputShareConsentGranted", false),
        input_share_aoa_hid_verified: mini_json::opt_bool(req, "inputShareAoaHidVerified", false),
        last_was_vibe_layout: mini_json::opt_bool(req, "lastWasVibeLayout", false),
        pending_intent: pending_intent.as_ref(),
        current_host_id: mini_json::opt_str(req, "currentHostId", ""),
    };
    let decision = ctrl.evaluate(&input);
    let action_str = match decision.action {
        default_connect_mode::Action::None => "none",
        default_connect_mode::Action::EnterMode => "enter_mode",
        default_connect_mode::Action::StayHomeWithNotice => "stay_home_with_notice",
    };

    let options: Vec<JsonValue> = default_connect_mode::options()
        .iter()
        .map(|o| {
            let mut m = BTreeMap::new();
            m.insert("value".to_owned(), j_str(o.value));
            m.insert("title".to_owned(), j_str(o.title));
            m.insert("subtitle".to_owned(), j_str(o.subtitle));
            JsonValue::Object(m)
        })
        .collect();

    let mut out = BTreeMap::new();
    out.insert("action".to_owned(), j_str(action_str));
    out.insert(
        "targetWorkMode".to_owned(),
        j_str(decision.target_work_mode),
    );
    out.insert("noticeMessage".to_owned(), j_str(decision.notice_message));
    out.insert(
        "openVibeLayout".to_owned(),
        j_bool(decision.open_vibe_layout),
    );
    out.insert(
        "resumeRecording".to_owned(),
        j_bool(decision.resume_recording),
    );
    out.insert("resumePttLock".to_owned(), j_bool(decision.resume_ptt_lock));
    out.insert(
        "resumePendingSend".to_owned(),
        j_bool(decision.resume_pending_send),
    );
    out.insert(
        "requiresReview".to_owned(),
        j_bool(decision.requires_review),
    );
    out.insert(
        "autoEnterConsumed".to_owned(),
        j_bool(ctrl.is_auto_enter_consumed_for_session()),
    );
    out.insert(
        "normalizedPreference".to_owned(),
        j_str(default_connect_mode::normalize_preference(raw_pref)),
    );
    out.insert(
        "normalizedLastWorkMode".to_owned(),
        j_str(default_connect_mode::normalize_last_work_mode(raw_last)),
    );
    out.insert(
        "summaryText".to_owned(),
        j_str(default_connect_mode::summary_text(raw_pref, raw_last)),
    );
    out.insert("options".to_owned(), JsonValue::Array(options));
    JsonValue::Object(out)
}

// ----------------------------------------------------------------------------
// 4. input_share_consent JSON handlers
// ----------------------------------------------------------------------------

fn consent_phase_str(p: ConsentPhase) -> &'static str {
    match p {
        ConsentPhase::Idle => "idle",
        ConsentPhase::UnsupportedCombination => "unsupported_combination",
        ConsentPhase::PromptingConsent => "prompting_consent",
        ConsentPhase::StandbyReady => "standby_ready",
        ConsentPhase::ActivelyControlling => "actively_controlling",
        ConsentPhase::RevokedOrStopped => "revoked_or_stopped",
    }
}

fn consent_stop_reason_str(r: ConsentStopReason) -> &'static str {
    match r {
        ConsentStopReason::None => "none",
        ConsentStopReason::UserTappedStop => "user_tapped_stop",
        ConsentStopReason::UserRevokedTrust => "user_revoked_trust",
        ConsentStopReason::ScreenLocked => "screen_locked",
        ConsentStopReason::ModeExited => "mode_exited",
        ConsentStopReason::TransportDisconnected => "transport_disconnected",
        ConsentStopReason::ConsentTimedOut => "consent_timed_out",
        ConsentStopReason::ConsentCancelled => "consent_cancelled",
        ConsentStopReason::HostUnverifiedCombination => "host_unverified_combination",
    }
}

fn consent_choice_str(c: ConsentChoice) -> &'static str {
    match c {
        ConsentChoice::Deny => "deny",
        ConsentChoice::AllowOnce => "allow_once",
        ConsentChoice::AllowAlways => "allow_always",
    }
}

fn consent_choice_from_str(s: &str) -> ConsentChoice {
    match s.trim() {
        "allow_once" => ConsentChoice::AllowOnce,
        "allow_always" => ConsentChoice::AllowAlways,
        _ => ConsentChoice::Deny,
    }
}

fn allowlist_entries_to_json(entries: &BTreeMap<String, String>) -> JsonValue {
    JsonValue::Array(
        entries
            .iter()
            .map(|(hash, name)| {
                let mut m = BTreeMap::new();
                m.insert("hostIdentityHash".to_owned(), j_str(hash.clone()));
                m.insert("hostDisplayName".to_owned(), j_str(name.clone()));
                JsonValue::Object(m)
            })
            .collect(),
    )
}

fn build_allowlist_from_json(
    arr: Option<&[JsonValue]>,
) -> (TrustedHostAllowList, BTreeMap<String, String>) {
    let mut list = TrustedHostAllowList::new();
    let mut mirror = BTreeMap::new();
    if let Some(items) = arr {
        for item in items {
            let Some(m) = item.as_object() else {
                continue;
            };
            let hash =
                input_share_consent::normalize_text(mini_json::opt_str(m, "hostIdentityHash", ""));
            let name =
                input_share_consent::normalize_text(mini_json::opt_str(m, "hostDisplayName", ""));
            if list.grant_always(hash, name, true) {
                mirror.insert(hash.to_owned(), name.to_owned());
            }
        }
    }
    (list, mirror)
}

fn isc_evaluate(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let (allow_list, mut mirror) =
        build_allowlist_from_json(req.get("allowList").and_then(JsonValue::as_array));
    let mut ctrl = InputShareConsentController::with_allow_list(allow_list);

    let host_name = mini_json::opt_str(req, "hostDisplayName", "");
    let host_hash = mini_json::opt_str(req, "hostIdentityHash", "");
    let verified_stable = mini_json::opt_bool(req, "hostIdentityVerifiedStable", false);
    let aoa_hid_verified = mini_json::opt_bool(req, "aoaHidVerified", false);
    let session_gen = mini_json::opt_i64(req, "sessionGen", 1);
    let now_ms = mini_json::opt_i64(req, "nowMs", 0);

    ctrl.request_entry(
        host_name,
        host_hash,
        verified_stable,
        aoa_hid_verified,
        session_gen,
        now_ms,
    );

    if let Some(choice_str) = req.get("choice").and_then(JsonValue::as_str) {
        let choice = consent_choice_from_str(choice_str);
        ctrl.respond_to_prompt(choice, now_ms);
        if ctrl.was_persisted_long_term() {
            let norm_hash = input_share_consent::normalize_text(host_hash);
            let norm_name = input_share_consent::normalize_text(host_name);
            if !norm_hash.is_empty() {
                mirror.insert(norm_hash.to_owned(), norm_name.to_owned());
            }
        }
    }

    if let Some(post) = req.get("postAction").and_then(JsonValue::as_str) {
        match post.trim() {
            "timeout" => {
                ctrl.on_prompt_timeout(now_ms);
            }
            "dismiss" => {
                ctrl.on_prompt_dismissed();
            }
            "focus_entered" => {
                let auth_gen = req
                    .get("authGeneration")
                    .and_then(JsonValue::as_lenient_i64)
                    .unwrap_or_else(|| ctrl.auth_generation());
                ctrl.on_host_focus_entered(auth_gen);
            }
            "focus_left" => {
                let auth_gen = req
                    .get("authGeneration")
                    .and_then(JsonValue::as_lenient_i64)
                    .unwrap_or_else(|| ctrl.auth_generation());
                ctrl.on_host_focus_left(auth_gen);
            }
            "stop" => ctrl.on_user_tap_stop(),
            "revoke_host" => {
                let target = mini_json::opt_str(req, "targetHostIdentityHash", host_hash);
                if ctrl.on_revoke_host(target) {
                    mirror.remove(input_share_consent::normalize_text(target));
                }
            }
            "screen_locked" => ctrl.on_screen_locked(),
            "exit_mode" => ctrl.on_exit_mode(),
            "disconnect" => ctrl.on_transport_disconnected(),
            "background" => ctrl.on_app_moved_to_background(),
            "foreground" => ctrl.on_app_returned_to_foreground(),
            _ => {}
        }
    }

    let mut out = BTreeMap::new();
    out.insert("phase".to_owned(), j_str(consent_phase_str(ctrl.phase())));
    out.insert(
        "stopReason".to_owned(),
        j_str(consent_stop_reason_str(ctrl.stop_reason())),
    );
    out.insert("authGeneration".to_owned(), j_int(ctrl.auth_generation()));
    out.insert("authorized".to_owned(), j_bool(ctrl.is_authorized()));
    out.insert(
        "activelyControlling".to_owned(),
        j_bool(ctrl.is_actively_controlling()),
    );
    out.insert(
        "allowAlwaysOptionEnabled".to_owned(),
        j_bool(ctrl.is_allow_always_option_enabled()),
    );
    out.insert(
        "defaultChoice".to_owned(),
        j_str(consent_choice_str(ctrl.default_choice())),
    );
    out.insert(
        "lastEffectiveChoice".to_owned(),
        j_str(consent_choice_str(ctrl.last_effective_choice())),
    );
    out.insert(
        "lastEffectiveChoiceLabel".to_owned(),
        j_str(input_share_consent::choice_label(
            ctrl.last_effective_choice(),
        )),
    );
    out.insert(
        "persistedLongTerm".to_owned(),
        j_bool(ctrl.was_persisted_long_term()),
    );
    out.insert(
        "trustedHostRecognized".to_owned(),
        j_bool(ctrl.is_trusted_host_recognized()),
    );
    out.insert(
        "preservesOtherFourModes".to_owned(),
        j_bool(ctrl.preserves_other_four_modes()),
    );
    out.insert(
        "mustSendStopControl".to_owned(),
        j_bool(ctrl.is_must_send_stop_control()),
    );
    out.insert(
        "persistentStopBannerRequired".to_owned(),
        j_bool(ctrl.is_persistent_stop_banner_required()),
    );
    out.insert(
        "appInBackground".to_owned(),
        j_bool(ctrl.is_app_in_background()),
    );
    out.insert("explanation".to_owned(), j_str(ctrl.explanation()));
    out.insert("statusLabel".to_owned(), j_str(ctrl.status_label()));
    out.insert("allowList".to_owned(), allowlist_entries_to_json(&mirror));
    JsonValue::Object(out)
}

fn isc_allowlist_parse_serialize(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let mut fallback = false;
    let (mut list, mut mirror) = if let Some(raw) = req.get("raw").and_then(JsonValue::as_str) {
        if raw.trim().is_empty() {
            (TrustedHostAllowList::new(), BTreeMap::new())
        } else if let Ok(parsed) = mini_json::parse(raw) {
            if let Some(arr) = parsed.as_array() {
                build_allowlist_from_json(Some(arr))
            } else {
                fallback = true;
                (TrustedHostAllowList::new(), BTreeMap::new())
            }
        } else {
            fallback = true;
            (TrustedHostAllowList::new(), BTreeMap::new())
        }
    } else {
        build_allowlist_from_json(req.get("entries").and_then(JsonValue::as_array))
    };

    let mut out = BTreeMap::new();
    let op = mini_json::opt_str(req, "op", "serialize");
    let hash = input_share_consent::normalize_text(mini_json::opt_str(req, "hostIdentityHash", ""));
    let name = input_share_consent::normalize_text(mini_json::opt_str(req, "hostDisplayName", ""));
    let verified = mini_json::opt_bool(req, "verifiedStable", true);

    match op.trim() {
        "grant" => {
            let changed = list.grant_always(hash, name, verified);
            if changed {
                mirror.insert(hash.to_owned(), name.to_owned());
            }
            out.insert("changed".to_owned(), j_bool(changed));
        }
        "revoke" => {
            let changed = list.revoke(hash);
            if changed {
                mirror.remove(hash);
            }
            out.insert("changed".to_owned(), j_bool(changed));
        }
        "check" => {
            out.insert(
                "trusted".to_owned(),
                j_bool(list.is_trusted(hash, verified)),
            );
            out.insert(
                "hostDisplayName".to_owned(),
                j_str(list.host_display_name(hash)),
            );
        }
        _ => {}
    }

    let entries_json = allowlist_entries_to_json(&mirror);
    let serialized = mini_json::to_json_string(&entries_json);
    out.insert("entries".to_owned(), entries_json);
    out.insert("serialized".to_owned(), j_str(serialized));
    out.insert("count".to_owned(), j_int(list.len() as i64));
    out.insert("fallback".to_owned(), j_bool(fallback));
    JsonValue::Object(out)
}

// ----------------------------------------------------------------------------
// 5. tablet_express_keys JSON handlers
// ----------------------------------------------------------------------------

fn tek_config_response(cfg: &tablet_express_keys::Config) -> JsonValue {
    let serialized = tablet_express_keys::serialize_config(cfg);
    let parsed = mini_json::parse(&serialized).unwrap_or(JsonValue::Null);
    let mut out = BTreeMap::new();
    out.insert("config".to_owned(), parsed);
    out.insert("serialized".to_owned(), j_str(serialized));
    JsonValue::Object(out)
}

fn parse_tek_slot_from_obj(m: &BTreeMap<String, JsonValue>) -> TekKeySlot {
    let win_override = m
        .get("winOverride")
        .and_then(JsonValue::as_object)
        .map(|wm| TekWinOverride {
            use_primary_mod: mini_json::opt_bool(wm, "usePrimaryMod", false),
            mod_mask: mini_json::opt_i32(wm, "modMask", 0),
            hid_usage: mini_json::opt_i32(wm, "hidUsage", 0),
        });
    TekKeySlot {
        id: mini_json::opt_str(m, "id", "slot").to_owned(),
        label: mini_json::opt_str(m, "label", "按键").to_owned(),
        action_type: mini_json::opt_str(m, "actionType", tablet_express_keys::ACTION_KEY_TAP)
            .to_owned(),
        use_primary_mod: mini_json::opt_bool(m, "usePrimaryMod", false),
        mod_mask: mini_json::opt_i32(m, "modMask", 0),
        hid_usage: mini_json::opt_i32(m, "hidUsage", 0),
        repeat_on_hold: mini_json::opt_bool(m, "repeatOnHold", false),
        win_override,
    }
}

fn tek_default_config() -> JsonValue {
    let cfg = tablet_express_keys::create_default_config();
    tek_config_response(&cfg)
}

fn tek_parse_normalize(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let raw = if let Some(s) = req.get("raw").and_then(JsonValue::as_str) {
        s.to_owned()
    } else if let Some(cfg_val) = req.get("config") {
        mini_json::to_json_string(cfg_val)
    } else {
        String::new()
    };
    let cfg = tablet_express_keys::parse_config_json(&raw);
    tek_config_response(&cfg)
}

fn tek_format_shortcut(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let slot_map = req
        .get("slot")
        .and_then(JsonValue::as_object)
        .unwrap_or(req);
    let slot = parse_tek_slot_from_obj(slot_map);
    let is_mac = mini_json::opt_bool(req, "isMac", true);
    let software_eraser = mini_json::opt_bool(req, "softwareEraser", false);
    let is_held = mini_json::opt_bool(req, "isHeld", false);
    let resolved = tablet_express_keys::resolve_effective_tap(&slot, is_mac);

    let mut out = BTreeMap::new();
    out.insert(
        "shortcut".to_owned(),
        j_str(tablet_express_keys::format_shortcut(&slot, is_mac)),
    );
    out.insert(
        "sidebarSubLabel".to_owned(),
        j_str(tablet_express_keys::format_sidebar_sub_label(
            &slot,
            is_mac,
            software_eraser,
            is_held,
        )),
    );
    out.insert(
        "actionTypeDisplayName".to_owned(),
        j_str(tablet_express_keys::action_type_display_name(
            &slot.action_type,
        )),
    );
    out.insert(
        "resolvedModMask".to_owned(),
        j_int(i64::from(resolved.mod_mask)),
    );
    out.insert(
        "resolvedHidUsage".to_owned(),
        j_int(i64::from(resolved.hid_usage)),
    );
    JsonValue::Object(out)
}

fn tek_resolve_tap(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let slot_map = req
        .get("slot")
        .and_then(JsonValue::as_object)
        .unwrap_or(req);
    let slot = parse_tek_slot_from_obj(slot_map);
    let is_mac = mini_json::opt_bool(req, "isMac", true);
    let resolved = tablet_express_keys::resolve_effective_tap(&slot, is_mac);
    let hold_usage = tablet_express_keys::resolve_hold_usage(&slot, is_mac);

    let mut out = BTreeMap::new();
    out.insert("modMask".to_owned(), j_int(i64::from(resolved.mod_mask)));
    out.insert("hidUsage".to_owned(), j_int(i64::from(resolved.hid_usage)));
    out.insert("holdUsage".to_owned(), j_int(i64::from(hold_usage)));
    out.insert(
        "shortcut".to_owned(),
        j_str(tablet_express_keys::format_shortcut(&slot, is_mac)),
    );
    JsonValue::Object(out)
}

// ----------------------------------------------------------------------------
// 6. touch_bar_scenes JSON handlers
// ----------------------------------------------------------------------------

fn tbs_config_response(cfg: &touch_bar_scenes::TouchBarConfig) -> JsonValue {
    let serialized = touch_bar_scenes::serialize_config(cfg);
    let parsed = mini_json::parse(&serialized).unwrap_or(JsonValue::Null);
    let mut out = BTreeMap::new();
    out.insert("config".to_owned(), parsed);
    out.insert("serialized".to_owned(), j_str(serialized));
    JsonValue::Object(out)
}

fn parse_tb_slot_from_obj(m: &BTreeMap<String, JsonValue>) -> TbSlot {
    let win_override = m
        .get("winOverride")
        .and_then(JsonValue::as_object)
        .and_then(|wm| {
            let usage = mini_json::opt_i32(wm, "hidUsage", 0);
            if usage > 0 {
                Some(TbWinOverride::new(
                    mini_json::opt_i32(wm, "modMask", 0),
                    usage,
                ))
            } else {
                None
            }
        });
    TbSlot::new(
        mini_json::opt_str(m, "id", "slot"),
        mini_json::opt_str(m, "label", "快捷"),
        mini_json::opt_str(m, "icon", ""),
        mini_json::opt_str(m, "accentColor", touch_bar_scenes::ACCENT_NEUTRAL),
        mini_json::opt_str(m, "actionType", touch_bar_scenes::ACTION_SHORTCUT),
        mini_json::opt_bool(m, "usePrimaryMod", false),
        mini_json::opt_i32(m, "modMask", 0),
        mini_json::opt_i32(m, "hidUsage", 0),
        win_override,
        mini_json::opt_i32(
            m,
            "systemActionKind",
            touch_bar_scenes::TB_ACTION_TRIGGER_SCREENSHOT,
        ),
        mini_json::opt_str(m, "textSnippet", ""),
        mini_json::opt_bool(m, "autoPaste", false),
        mini_json::opt_i32(m, "modifierUsage", tablet_express_keys::HID_KEY_LSHIFT),
    )
}

fn tbs_default_config() -> JsonValue {
    let cfg = touch_bar_scenes::create_default_config();
    tbs_config_response(&cfg)
}

fn tbs_parse_normalize(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let raw = if let Some(s) = req.get("raw").and_then(JsonValue::as_str) {
        s.to_owned()
    } else if let Some(cfg_val) = req.get("config") {
        mini_json::to_json_string(cfg_val)
    } else {
        String::new()
    };
    let cfg = touch_bar_scenes::parse_config_json(&raw);
    tbs_config_response(&cfg)
}

fn tbs_match_app(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let cfg = if let Some(s) = req.get("configJson").and_then(JsonValue::as_str) {
        touch_bar_scenes::parse_config_json(s)
    } else if let Some(cfg_val) = req.get("config") {
        touch_bar_scenes::parse_config_json(&mini_json::to_json_string(cfg_val))
    } else {
        touch_bar_scenes::create_default_config()
    };
    let app_id = mini_json::opt_str(req, "activeAppId", "");
    let app_cat = mini_json::opt_i32(req, "activeAppCategory", -1);
    let mres = TouchBarSceneMatcher::resolve_immediate(&cfg, app_id, app_cat);
    let scene_name = touch_bar_scenes::find_scene_by_id(&cfg.scenes, &mres.scene_id)
        .map_or("", |s| s.name.as_str());

    let mut out = BTreeMap::new();
    out.insert("sceneId".to_owned(), j_str(mres.scene_id));
    out.insert("sceneName".to_owned(), j_str(scene_name));
    out.insert("matchSource".to_owned(), j_str(mres.match_source));
    out.insert(
        "explicitAppMatch".to_owned(),
        j_bool(mres.explicit_app_match),
    );
    JsonValue::Object(out)
}

fn tbs_resolve_shortcut(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let slot_map = req
        .get("slot")
        .and_then(JsonValue::as_object)
        .unwrap_or(req);
    let slot = parse_tb_slot_from_obj(slot_map);
    let is_mac_layout = mini_json::opt_bool(req, "isMacLayout", true);
    let sc = touch_bar_scenes::resolve_shortcut_for_host(&slot, is_mac_layout);
    let md = touch_bar_scenes::resolve_modifier_for_host(&slot, is_mac_layout);

    let mut out = BTreeMap::new();
    out.insert("actionType".to_owned(), j_str(slot.action_type.clone()));
    out.insert("modMask".to_owned(), j_int(i64::from(sc.mod_mask)));
    out.insert("hidUsage".to_owned(), j_int(i64::from(sc.hid_usage)));
    out.insert("modifierBit".to_owned(), j_int(i64::from(md.mod_bit)));
    out.insert("modifierUsage".to_owned(), j_int(i64::from(md.hid_usage)));
    out.insert(
        "hint".to_owned(),
        j_str(touch_bar_scenes::format_slot_hint(&slot, is_mac_layout)),
    );
    JsonValue::Object(out)
}

// ----------------------------------------------------------------------------
// 7. vibe_coding JSON handlers
// ----------------------------------------------------------------------------

fn vc_settings_response(settings: &vibe_coding::VibeSettings) -> JsonValue {
    let serialized = vibe_coding::serialize_settings(settings);
    let parsed = mini_json::parse(&serialized).unwrap_or(JsonValue::Null);
    let mut out = BTreeMap::new();
    out.insert("settings".to_owned(), parsed);
    out.insert("serialized".to_owned(), j_str(serialized));
    JsonValue::Object(out)
}

fn vc_default_settings() -> JsonValue {
    let settings = vibe_coding::VibeSettings::defaults();
    vc_settings_response(&settings)
}

fn vc_parse_normalize(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let raw = if let Some(s) = req.get("raw").and_then(JsonValue::as_str) {
        s.to_owned()
    } else if let Some(sv) = req.get("settings") {
        mini_json::to_json_string(sv)
    } else {
        String::new()
    };
    let settings = vibe_coding::parse_settings(&raw);
    vc_settings_response(&settings)
}

fn vc_validate_prompt(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let text = mini_json::opt_str(req, "text", "");
    let result = vibe_coding::validate_prompt_text(text);
    let err = vibe_coding::prompt_validation_error(text);
    let result_str = match result {
        PromptValidationResult::Valid => "valid",
        PromptValidationResult::Empty => "empty",
        PromptValidationResult::TooLong => "too_long",
    };
    let mut out = BTreeMap::new();
    out.insert("result".to_owned(), j_str(result_str));
    out.insert(
        "valid".to_owned(),
        j_bool(result == PromptValidationResult::Valid),
    );
    out.insert(
        "byteLength".to_owned(),
        j_int(vibe_coding::utf8_byte_length(text) as i64),
    );
    out.insert(
        "maxBytes".to_owned(),
        j_int(vibe_coding::MAX_PROMPT_UTF8_BYTES as i64),
    );
    out.insert(
        "error".to_owned(),
        err.map_or(JsonValue::Null, JsonValue::String),
    );
    JsonValue::Object(out)
}

fn vc_resolve_profile_for_app(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let settings = if let Some(s) = req.get("settingsJson").and_then(JsonValue::as_str) {
        vibe_coding::parse_settings(s)
    } else if let Some(sv) = req.get("settings") {
        vibe_coding::parse_settings(&mini_json::to_json_string(sv))
    } else {
        vibe_coding::VibeSettings::defaults()
    };
    let app_id = mini_json::opt_str(req, "foregroundAppId", "");
    let app_name = mini_json::opt_str(req, "foregroundAppName", "");
    let is_windows = mini_json::opt_bool(req, "isWindowsHost", false);
    let mapped = vibe_coding::map_foreground_app_to_profile_id(app_id);
    let profile = vibe_coding::resolve_profile_for_app(&settings, app_id, app_name);
    let eff_hk: VibeHotkeyConfig = settings.resolve_effective_hotkey(is_windows);

    let slots: Vec<JsonValue> = profile
        .slots
        .iter()
        .map(|slot| {
            let mut sm = BTreeMap::new();
            sm.insert("id".to_owned(), j_str(slot.id.clone()));
            sm.insert("label".to_owned(), j_str(slot.label.clone()));
            sm.insert("type".to_owned(), j_str(slot.action_type.wire_name()));
            sm.insert("hidUsage".to_owned(), j_int(i64::from(slot.hid_usage)));
            sm.insert(
                "resolvedModifiers".to_owned(),
                j_int(i64::from(slot.resolve_modifiers(is_windows))),
            );
            sm.insert("hintLabel".to_owned(), j_str(slot.hint_label(is_windows)));
            sm.insert("autoEnter".to_owned(), j_bool(slot.auto_enter));
            JsonValue::Object(sm)
        })
        .collect();

    let mut pm = BTreeMap::new();
    pm.insert("id".to_owned(), j_str(profile.id.clone()));
    pm.insert("name".to_owned(), j_str(profile.name.clone()));
    pm.insert("shortName".to_owned(), j_str(profile.short_name.clone()));
    pm.insert("builtIn".to_owned(), j_bool(profile.built_in));
    pm.insert("slots".to_owned(), JsonValue::Array(slots));

    let mut hk = BTreeMap::new();
    hk.insert("hidUsage".to_owned(), j_int(i64::from(eff_hk.hid_usage)));
    hk.insert("modifiers".to_owned(), j_int(i64::from(eff_hk.modifiers)));
    hk.insert(
        "triggerMode".to_owned(),
        j_str(vibe_coding::trigger_mode_wire_name(eff_hk.trigger_mode)),
    );
    hk.insert(
        "displayLabel".to_owned(),
        j_str(eff_hk.display_label(is_windows)),
    );

    let mut out = BTreeMap::new();
    out.insert(
        "mappedProfileId".to_owned(),
        mapped.map_or(JsonValue::Null, j_str),
    );
    out.insert("profile".to_owned(), JsonValue::Object(pm));
    out.insert("effectiveHotkey".to_owned(), JsonValue::Object(hk));
    JsonValue::Object(out)
}

fn vc_should_use_phone_mic(req: &BTreeMap<String, JsonValue>) -> JsonValue {
    let use_mic = vibe_coding::should_use_phone_mic(
        mini_json::opt_bool(req, "phoneMicEnabled", false),
        mini_json::opt_bool(req, "micPermissionGranted", false),
        mini_json::opt_bool(req, "micDriverUnavailable", false),
        mini_json::opt_bool(req, "micStandbyActive", false),
    );
    let mut out = BTreeMap::new();
    out.insert("shouldUsePhoneMic".to_owned(), j_bool(use_mic));
    JsonValue::Object(out)
}
