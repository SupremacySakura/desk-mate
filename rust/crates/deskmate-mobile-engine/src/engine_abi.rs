//! Zero-dependency C-ABI handle table for the unified [`crate::MobileEngine`],
//! consumed by `deskmate-android-ffi` and `deskmate-ohos-ffi`.

use std::ffi::{c_char, c_void, CStr};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::sync::Arc;

use deskmate_protocol::protocol::{
    ColorProfileMode, DynamicRangeMode, InputEvent, InputKind, PenInputEvent, PenPhase,
    StreamQualityPreset, WorkMode,
};
use deskmate_transport::clipboard_sync::ClipboardOutgoingDecision;
use deskmate_transport::input_frames::TouchSample;

use crate::engine::{MobileEngine, MobilePumpStats};
use crate::engine_state::ClipboardCallback;
use crate::media::{AudioOutputBackend, VideoDecoderBackend};
use crate::reconnect_policy::{RenderStallDecision, SessionRebuildDecision};
use deskmate_protocol::io::{ByteIo, MonotonicClock};

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct EnginePumpStatsC {
    pub video_frames: usize,
    pub rejected_video_frames: usize,
    pub audio_frames: usize,
}

impl From<MobilePumpStats> for EnginePumpStatsC {
    fn from(stats: MobilePumpStats) -> Self {
        Self {
            video_frames: stats.video_frames,
            rejected_video_frames: stats.rejected_video_frames,
            audio_frames: stats.audio_frames,
        }
    }
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq)]
pub struct EngineTouchSampleC {
    pub pointer_id: i32,
    pub x: f32,
    pub y: f32,
    pub pressed: bool,
}

#[repr(C)]
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct EngineReconnectDecisionC {
    pub rebuild: bool,
    pub enter_disconnected_hold: bool,
    pub hit_limit: bool,
    pub next_rebuilds: i32,
    pub sleep_ms: i32,
}

impl From<SessionRebuildDecision> for EngineReconnectDecisionC {
    fn from(d: SessionRebuildDecision) -> Self {
        Self {
            rebuild: d.rebuild,
            enter_disconnected_hold: d.enter_disconnected_hold,
            hit_limit: d.hit_limit,
            next_rebuilds: d.next_rebuilds,
            sleep_ms: d.sleep_ms,
        }
    }
}

pub type EngineClipboardCallbackFn =
    unsafe extern "C" fn(user_data: *mut c_void, utf8: *const u8, len: usize);

/// Writes `text` as NUL-terminated UTF-8 into `out_buf` (up to `out_cap - 1` bytes).
/// Always returns the full byte length of `text` (excluding the NUL terminator).
///
/// # Safety
/// If `out_buf` is non-null and `out_cap > 0`, `out_buf` must point to at least
/// `out_cap` writable bytes.
pub unsafe fn write_utf8_to_buf(text: &str, out_buf: *mut c_char, out_cap: usize) -> usize {
    let bytes = text.as_bytes();
    if !out_buf.is_null() && out_cap > 0 {
        let copy_len = bytes.len().min(out_cap - 1);
        if copy_len > 0 {
            unsafe {
                std::ptr::copy_nonoverlapping(bytes.as_ptr(), out_buf.cast::<u8>(), copy_len);
            }
        }
        unsafe {
            *out_buf.add(copy_len) = 0;
        }
    }
    bytes.len()
}

macro_rules! engine_mut_unit_methods {
    ($callback:ident) => {
        $callback! {
            start(),
            stop(),
            set_viewport(width: u32, height: u32),
            set_touch_enabled(enabled: bool),
            set_audio_playback_enabled(enabled: bool),
            set_preferred_codec(codec: &str),
            set_preferred_resolution(width: u32, height: u32),
            set_preferred_refresh_hz(refresh_hz: u32),
            set_clipboard_callback(callback: Option<ClipboardCallback>),
        }
    };
}

macro_rules! engine_mut_ret_methods {
    ($callback:ident) => {
        $callback! {
            pump() -> MobilePumpStats,
            send_input(event: InputEvent) -> bool,
            send_pen_input(event: PenInputEvent) -> bool,
            send_text_input(utf8: &str) -> bool,
            touch_snapshot(samples: &[TouchSample], cancel: bool, canvas_touch: bool) -> usize,
            send_touchbar_subscribe(
                feature_mask: u16,
                flags: u8,
                spectrum_hz: u8,
                spectrum_bands: u8
            ) -> bool,
            send_touchbar_action(action_kind: u8, param_i32: i32, payload: &str) -> bool,
            set_mic_capture_gate(active: bool, session_gen: u64, request_gen: u64) -> bool,
            request_mic_hot_standby(enabled: bool) -> bool,
            set_mic_muted(muted: bool) -> bool,
            send_uplink_mic_pcm(pcm: &[u8], sample_rate_hz: u32, channels: u8, flags: u16) -> bool,
            send_mic_control(command: u8, flags: u8, sample_rate_hz: u32, channels: u8) -> bool,
        }
    };
}

macro_rules! engine_ref_ret_methods {
    ($callback:ident) => {
        $callback! {
            touchbar_state_json() -> String,
            snapshot_json() -> String,
        }
    };
}

macro_rules! engine_trait_mut_unit {
    ($($name:ident($($arg:ident: $ty:ty),*)),* $(,)?) => {
        $(fn $name(&mut self $(, $arg: $ty)*);)*
    };
}
macro_rules! engine_trait_mut_ret {
    ($($name:ident($($arg:ident: $ty:ty),*) -> $ret:ty),* $(,)?) => {
        $(fn $name(&mut self $(, $arg: $ty)*) -> $ret;)*
    };
}
macro_rules! engine_trait_ref_ret {
    ($($name:ident($($arg:ident: $ty:ty),*) -> $ret:ty),* $(,)?) => {
        $(fn $name(&self $(, $arg: $ty)*) -> $ret;)*
    };
}
macro_rules! engine_impl_mut_unit {
    ($($name:ident($($arg:ident: $ty:ty),*)),* $(,)?) => {
        $(
            fn $name(&mut self $(, $arg: $ty)*) {
                MobileEngine::$name(self $(, $arg)*);
            }
        )*
    };
}
macro_rules! engine_impl_mut_ret {
    ($($name:ident($($arg:ident: $ty:ty),*) -> $ret:ty),* $(,)?) => {
        $(
            fn $name(&mut self $(, $arg: $ty)*) -> $ret {
                MobileEngine::$name(self $(, $arg)*)
            }
        )*
    };
}
macro_rules! engine_impl_ref_ret {
    ($($name:ident($($arg:ident: $ty:ty),*) -> $ret:ty),* $(,)?) => {
        $(
            fn $name(&self $(, $arg: $ty)*) -> $ret {
                MobileEngine::$name(self $(, $arg)*)
            }
        )*
    };
}

/// Trait implemented by concrete [`MobileEngine`] instantiations exported through [`EngineApi`].
pub trait EngineHandle {
    /// # Safety
    /// A non-null `native_window` must remain valid until detached or replaced.
    unsafe fn set_surface(&mut self, native_window: *mut c_void) -> bool;
    fn set_work_mode(&mut self, mode: u8) -> bool;
    fn set_stream_quality(&mut self, preset: u8, max_bitrate_mbps: u16) -> bool;
    fn set_color_profile(&mut self, color_mode: u8) -> bool;
    fn set_dynamic_range_mode(&mut self, mode: u8) -> bool;
    fn send_clipboard_text(&mut self, utf8: &str) -> u8;
    fn request_idr(&mut self) -> bool;
    fn evaluate_render_stall(&mut self, now_ms: i64) -> RenderStallDecision;
    fn evaluate_reconnect(
        &mut self,
        requested_rebuild: bool,
        enter_disconnected_hold: bool,
        is_io_failure: bool,
        user_initiated: bool,
        hung_up: bool,
        stop_requested: bool,
    ) -> SessionRebuildDecision;

    engine_mut_unit_methods!(engine_trait_mut_unit);
    engine_mut_ret_methods!(engine_trait_mut_ret);
    engine_ref_ret_methods!(engine_trait_ref_ret);
}

impl<I, C, V, A> EngineHandle for MobileEngine<I, C, V, A>
where
    I: ByteIo,
    C: MonotonicClock + Clone,
    V: VideoDecoderBackend,
    A: AudioOutputBackend,
{
    unsafe fn set_surface(&mut self, native_window: *mut c_void) -> bool {
        unsafe { MobileEngine::set_surface(self, native_window).is_ok() }
    }

    fn set_work_mode(&mut self, mode: u8) -> bool {
        let Some(wm) = WorkMode::from_u8(mode) else {
            return false;
        };
        MobileEngine::set_work_mode(self, wm)
    }

    fn set_stream_quality(&mut self, preset: u8, max_bitrate_mbps: u16) -> bool {
        let Some(p) = StreamQualityPreset::from_u8(preset) else {
            return false;
        };
        MobileEngine::set_stream_quality(self, p, max_bitrate_mbps)
    }

    fn set_color_profile(&mut self, color_mode: u8) -> bool {
        let Some(mode) = ColorProfileMode::from_u8(color_mode) else {
            return false;
        };
        MobileEngine::set_color_profile(self, mode)
    }

    fn set_dynamic_range_mode(&mut self, mode: u8) -> bool {
        MobileEngine::set_dynamic_range_mode(self, DynamicRangeMode::from_u8(mode))
    }

    fn send_clipboard_text(&mut self, utf8: &str) -> u8 {
        match MobileEngine::send_clipboard_text(self, utf8) {
            ClipboardOutgoingDecision::Send => 0,
            ClipboardOutgoingDecision::TooLarge => 1,
            ClipboardOutgoingDecision::SuppressLoop => 2,
            ClipboardOutgoingDecision::IgnoreEmpty => 3,
            ClipboardOutgoingDecision::InvalidUtf8 => 4,
        }
    }

    fn request_idr(&mut self) -> bool {
        MobileEngine::request_idr(self) == deskmate_protocol::session::SessionCommandStatus::Ok
    }

    fn evaluate_render_stall(&mut self, now_ms: i64) -> RenderStallDecision {
        MobileEngine::evaluate_render_stall(self, now_ms)
    }

    fn evaluate_reconnect(
        &mut self,
        requested_rebuild: bool,
        enter_disconnected_hold: bool,
        is_io_failure: bool,
        user_initiated: bool,
        hung_up: bool,
        stop_requested: bool,
    ) -> SessionRebuildDecision {
        MobileEngine::evaluate_reconnect(
            self,
            requested_rebuild,
            enter_disconnected_hold,
            is_io_failure,
            user_initiated,
            hung_up,
            stop_requested,
        )
    }

    engine_mut_unit_methods!(engine_impl_mut_unit);
    engine_mut_ret_methods!(engine_impl_mut_ret);
    engine_ref_ret_methods!(engine_impl_ref_ret);
}

/// Versioned C-ABI facade table exposing the unified mobile session engine.
/// Callers own the opaque handle returned by `create` and serialize calls on it.
#[repr(C)]
pub struct EngineApi {
    pub destroy: unsafe extern "C" fn(*mut c_void),
    pub start: unsafe extern "C" fn(*mut c_void),
    pub stop: unsafe extern "C" fn(*mut c_void),
    pub pump: unsafe extern "C" fn(*mut c_void) -> EnginePumpStatsC,
    pub set_surface: unsafe extern "C" fn(*mut c_void, *mut c_void) -> bool,
    pub set_viewport: unsafe extern "C" fn(*mut c_void, u32, u32),
    pub set_touch_enabled: unsafe extern "C" fn(*mut c_void, bool),
    pub set_audio_playback_enabled: unsafe extern "C" fn(*mut c_void, bool),
    pub set_work_mode: unsafe extern "C" fn(*mut c_void, u8) -> bool,
    pub set_stream_quality: unsafe extern "C" fn(*mut c_void, u8, u16) -> bool,
    pub set_color_profile: unsafe extern "C" fn(*mut c_void, u8) -> bool,
    pub set_dynamic_range_mode: unsafe extern "C" fn(*mut c_void, u8) -> bool,
    pub set_preferred_codec: unsafe extern "C" fn(*mut c_void, *const c_char),
    pub set_preferred_resolution: unsafe extern "C" fn(*mut c_void, u32, u32),
    pub set_preferred_refresh_hz: unsafe extern "C" fn(*mut c_void, u32),
    pub send_input: unsafe extern "C" fn(*mut c_void, u8, u8, u16, f32, f32, f32, f32, u32) -> bool,
    pub send_pen_input:
        unsafe extern "C" fn(*mut c_void, u8, u16, f32, f32, f32, f32, f32, f32) -> bool,
    pub send_text_input: unsafe extern "C" fn(*mut c_void, *const u8, usize) -> bool,
    pub touch_snapshot:
        unsafe extern "C" fn(*mut c_void, *const EngineTouchSampleC, usize, bool, bool) -> usize,
    pub send_touchbar_subscribe: unsafe extern "C" fn(*mut c_void, u16, u8, u8, u8) -> bool,
    pub send_touchbar_action: unsafe extern "C" fn(*mut c_void, u8, i32, *const u8, usize) -> bool,
    pub touchbar_state_json: unsafe extern "C" fn(*const c_void, *mut c_char, usize) -> usize,
    pub send_clipboard_text: unsafe extern "C" fn(*mut c_void, *const u8, usize) -> u8,
    pub set_clipboard_callback:
        unsafe extern "C" fn(*mut c_void, Option<EngineClipboardCallbackFn>, *mut c_void),
    pub set_mic_capture_gate: unsafe extern "C" fn(*mut c_void, bool, u64, u64) -> bool,
    pub request_mic_hot_standby: unsafe extern "C" fn(*mut c_void, bool) -> bool,
    pub set_mic_muted: unsafe extern "C" fn(*mut c_void, bool) -> bool,
    pub send_uplink_mic_pcm:
        unsafe extern "C" fn(*mut c_void, *const u8, usize, u32, u8, u16) -> bool,
    pub send_mic_control: unsafe extern "C" fn(*mut c_void, u8, u8, u32, u8) -> bool,
    pub request_idr: unsafe extern "C" fn(*mut c_void) -> bool,
    pub evaluate_render_stall: unsafe extern "C" fn(*mut c_void, i64) -> u8,
    pub evaluate_reconnect: unsafe extern "C" fn(
        *mut c_void,
        bool,
        bool,
        bool,
        bool,
        bool,
        bool,
    ) -> EngineReconnectDecisionC,
    pub snapshot_json: unsafe extern "C" fn(*const c_void, *mut c_char, usize) -> usize,
}

impl EngineApi {
    /// Builds an [`EngineApi`] dispatch table for any concrete [`EngineHandle`].
    #[must_use]
    pub const fn for_engine<T: EngineHandle>() -> Self {
        Self {
            destroy: destroy::<T>,
            start: start::<T>,
            stop: stop::<T>,
            pump: pump::<T>,
            set_surface: set_surface::<T>,
            set_viewport: set_viewport::<T>,
            set_touch_enabled: set_touch_enabled::<T>,
            set_audio_playback_enabled: set_audio_playback_enabled::<T>,
            set_work_mode: set_work_mode::<T>,
            set_stream_quality: set_stream_quality::<T>,
            set_color_profile: set_color_profile::<T>,
            set_dynamic_range_mode: set_dynamic_range_mode::<T>,
            set_preferred_codec: set_preferred_codec::<T>,
            set_preferred_resolution: set_preferred_resolution::<T>,
            set_preferred_refresh_hz: set_preferred_refresh_hz::<T>,
            send_input: send_input::<T>,
            send_pen_input: send_pen_input::<T>,
            send_text_input: send_text_input::<T>,
            touch_snapshot: touch_snapshot::<T>,
            send_touchbar_subscribe: send_touchbar_subscribe::<T>,
            send_touchbar_action: send_touchbar_action::<T>,
            touchbar_state_json: touchbar_state_json::<T>,
            send_clipboard_text: send_clipboard_text::<T>,
            set_clipboard_callback: set_clipboard_callback::<T>,
            set_mic_capture_gate: set_mic_capture_gate::<T>,
            request_mic_hot_standby: request_mic_hot_standby::<T>,
            set_mic_muted: set_mic_muted::<T>,
            send_uplink_mic_pcm: send_uplink_mic_pcm::<T>,
            send_mic_control: send_mic_control::<T>,
            request_idr: request_idr::<T>,
            evaluate_render_stall: evaluate_render_stall::<T>,
            evaluate_reconnect: evaluate_reconnect::<T>,
            snapshot_json: snapshot_json::<T>,
        }
    }

    /// Boxes a concrete [`EngineHandle`] into an opaque pointer owned by this table.
    #[must_use]
    pub fn box_engine<T: EngineHandle>(engine: T) -> *mut c_void {
        Box::into_raw(Box::new(engine)).cast()
    }
}

fn input_kind_from_u8(kind: u8) -> Option<InputKind> {
    match kind {
        1 => Some(InputKind::TouchDown),
        2 => Some(InputKind::TouchMove),
        3 => Some(InputKind::TouchUp),
        4 => Some(InputKind::TouchCancel),
        5 => Some(InputKind::Scroll),
        6 => Some(InputKind::Key),
        7 => Some(InputKind::Pen),
        8 => Some(InputKind::Mouse),
        _ => None,
    }
}

unsafe fn utf8_from_raw<'a>(ptr: *const u8, len: usize) -> Option<&'a str> {
    if len == 0 {
        return Some("");
    }
    if ptr.is_null() || len > isize::MAX as usize {
        return None;
    }
    let slice = unsafe { std::slice::from_raw_parts(ptr, len) };
    std::str::from_utf8(slice).ok()
}

macro_rules! engine_c_void {
    ($($name:ident($($arg:ident: $ty:ty),*)),* $(,)?) => {
        $(
            unsafe extern "C" fn $name<T: EngineHandle>(handle: *mut c_void $(, $arg: $ty)*) {
                let _ = catch_unwind(AssertUnwindSafe(|| {
                    if let Some(engine) = unsafe { handle.cast::<T>().as_mut() } {
                        engine.$name($($arg),*);
                    }
                }));
            }
        )*
    };
}

macro_rules! engine_c_bool {
    ($($name:ident($($arg:ident: $ty:ty),*)),* $(,)?) => {
        $(
            #[allow(clippy::too_many_arguments)]
            unsafe extern "C" fn $name<T: EngineHandle>(
                handle: *mut c_void $(, $arg: $ty)*
            ) -> bool {
                catch_unwind(AssertUnwindSafe(|| {
                    unsafe { handle.cast::<T>().as_mut() }
                        .is_some_and(|engine| engine.$name($($arg),*))
                }))
                .unwrap_or(false)
            }
        )*
    };
}

engine_c_void! {
    set_viewport(width: u32, height: u32),
    set_touch_enabled(enabled: bool),
    set_audio_playback_enabled(enabled: bool),
    set_preferred_resolution(width: u32, height: u32),
    set_preferred_refresh_hz(refresh_hz: u32),
}
engine_c_bool! {
    set_work_mode(mode: u8),
    set_stream_quality(preset: u8, max_bitrate_mbps: u16),
    set_color_profile(color_mode: u8),
    set_dynamic_range_mode(mode: u8),
    set_mic_capture_gate(active: bool, session_gen: u64, request_gen: u64),
    request_mic_hot_standby(enabled: bool),
    set_mic_muted(muted: bool),
    send_mic_control(command: u8, flags: u8, sample_rate_hz: u32, channels: u8),
    request_idr(),
}

unsafe extern "C" fn destroy<T: EngineHandle>(handle: *mut c_void) {
    if !handle.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            drop(unsafe { Box::from_raw(handle.cast::<T>()) });
        }));
    }
}

unsafe extern "C" fn start<T: EngineHandle>(handle: *mut c_void) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(engine) = unsafe { handle.cast::<T>().as_mut() } {
            engine.start();
        }
    }));
}

unsafe extern "C" fn stop<T: EngineHandle>(handle: *mut c_void) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if let Some(engine) = unsafe { handle.cast::<T>().as_mut() } {
            engine.stop();
        }
    }));
}

unsafe extern "C" fn pump<T: EngineHandle>(handle: *mut c_void) -> EnginePumpStatsC {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_mut() }
            .map_or_else(EnginePumpStatsC::default, |e| e.pump().into())
    }))
    .unwrap_or_default()
}

unsafe extern "C" fn set_surface<T: EngineHandle>(
    handle: *mut c_void,
    window: *mut c_void,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_mut() }.is_some_and(|e| unsafe { e.set_surface(window) })
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn set_preferred_codec<T: EngineHandle>(
    handle: *mut c_void,
    codec: *const c_char,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if codec.is_null() {
            return;
        }
        if let (Some(engine), Ok(s)) = (
            unsafe { handle.cast::<T>().as_mut() },
            unsafe { CStr::from_ptr(codec) }.to_str(),
        ) {
            engine.set_preferred_codec(s);
        }
    }));
}

unsafe extern "C" fn send_input<T: EngineHandle>(
    handle: *mut c_void,
    kind: u8,
    pointer_id: u8,
    flags: u16,
    x: f32,
    y: f32,
    dx: f32,
    dy: f32,
    keycode: u32,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(kind) = input_kind_from_u8(kind) else {
            return false;
        };
        let Some(engine) = (unsafe { handle.cast::<T>().as_mut() }) else {
            return false;
        };
        engine.send_input(InputEvent {
            kind,
            pointer_id,
            flags,
            x,
            y,
            dx,
            dy,
            keycode,
            timestamp_us: 0,
        })
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn send_pen_input<T: EngineHandle>(
    handle: *mut c_void,
    phase: u8,
    flags: u16,
    x: f32,
    y: f32,
    pressure: f32,
    tilt_x: f32,
    tilt_y: f32,
    twist: f32,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(phase) = PenPhase::from_u8(phase) else {
            return false;
        };
        let Some(engine) = (unsafe { handle.cast::<T>().as_mut() }) else {
            return false;
        };
        engine.send_pen_input(PenInputEvent {
            phase,
            flags,
            x,
            y,
            pressure,
            tilt_x,
            tilt_y,
            twist,
            timestamp_us: 0,
        })
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn send_text_input<T: EngineHandle>(
    handle: *mut c_void,
    utf8: *const u8,
    len: usize,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(text) = (unsafe { utf8_from_raw(utf8, len) }) else {
            return false;
        };
        unsafe { handle.cast::<T>().as_mut() }.is_some_and(|e| e.send_text_input(text))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn touch_snapshot<T: EngineHandle>(
    handle: *mut c_void,
    samples_ptr: *const EngineTouchSampleC,
    count: usize,
    cancel: bool,
    canvas_touch: bool,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(engine) = (unsafe { handle.cast::<T>().as_mut() }) else {
            return 0;
        };
        if count == 0 || samples_ptr.is_null() {
            return engine.touch_snapshot(&[], cancel, canvas_touch);
        }
        if count > 64 {
            return 0;
        }
        let raw = unsafe { std::slice::from_raw_parts(samples_ptr, count) };
        let samples: Vec<TouchSample> = raw
            .iter()
            .map(|s| TouchSample {
                pointer_id: s.pointer_id,
                x: s.x,
                y: s.y,
                pressed: s.pressed,
            })
            .collect();
        engine.touch_snapshot(&samples, cancel, canvas_touch)
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn send_touchbar_subscribe<T: EngineHandle>(
    handle: *mut c_void,
    feature_mask: u16,
    flags: u8,
    spectrum_hz: u8,
    spectrum_bands: u8,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_mut() }.is_some_and(|e| {
            e.send_touchbar_subscribe(feature_mask, flags, spectrum_hz, spectrum_bands)
        })
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn send_touchbar_action<T: EngineHandle>(
    handle: *mut c_void,
    action_kind: u8,
    param_i32: i32,
    payload: *const u8,
    payload_len: usize,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(text) = (unsafe { utf8_from_raw(payload, payload_len) }) else {
            return false;
        };
        unsafe { handle.cast::<T>().as_mut() }
            .is_some_and(|e| e.send_touchbar_action(action_kind, param_i32, text))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn touchbar_state_json<T: EngineHandle>(
    handle: *const c_void,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(engine) = (unsafe { handle.cast::<T>().as_ref() }) else {
            return unsafe { write_utf8_to_buf("{}", out_buf, out_cap) };
        };
        let json = engine.touchbar_state_json();
        unsafe { write_utf8_to_buf(&json, out_buf, out_cap) }
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn send_clipboard_text<T: EngineHandle>(
    handle: *mut c_void,
    utf8: *const u8,
    len: usize,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(text) = (unsafe { utf8_from_raw(utf8, len) }) else {
            return 4;
        };
        unsafe { handle.cast::<T>().as_mut() }.map_or(2, |e| e.send_clipboard_text(text))
    }))
    .unwrap_or(4)
}

unsafe extern "C" fn set_clipboard_callback<T: EngineHandle>(
    handle: *mut c_void,
    callback: Option<EngineClipboardCallbackFn>,
    user_data: *mut c_void,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let Some(engine) = (unsafe { handle.cast::<T>().as_mut() }) else {
            return;
        };
        let Some(cb_fn) = callback else {
            engine.set_clipboard_callback(None);
            return;
        };
        let user_addr = user_data as usize;
        let wrapped: ClipboardCallback = Arc::new(move |text: &str| unsafe {
            cb_fn(user_addr as *mut c_void, text.as_ptr(), text.len());
        });
        engine.set_clipboard_callback(Some(wrapped));
    }));
}

unsafe extern "C" fn send_uplink_mic_pcm<T: EngineHandle>(
    handle: *mut c_void,
    pcm: *const u8,
    len: usize,
    sample_rate_hz: u32,
    channels: u8,
    flags: u16,
) -> bool {
    catch_unwind(AssertUnwindSafe(|| {
        if pcm.is_null() || len == 0 || len > isize::MAX as usize {
            return false;
        }
        let bytes = unsafe { std::slice::from_raw_parts(pcm, len) };
        unsafe { handle.cast::<T>().as_mut() }
            .is_some_and(|e| e.send_uplink_mic_pcm(bytes, sample_rate_hz, channels, flags))
    }))
    .unwrap_or(false)
}

unsafe extern "C" fn evaluate_render_stall<T: EngineHandle>(
    handle: *mut c_void,
    now_ms: i64,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_mut() }.map_or(0, |e| e.evaluate_render_stall(now_ms) as u8)
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn evaluate_reconnect<T: EngineHandle>(
    handle: *mut c_void,
    requested_rebuild: bool,
    enter_disconnected_hold: bool,
    is_io_failure: bool,
    user_initiated: bool,
    hung_up: bool,
    stop_requested: bool,
) -> EngineReconnectDecisionC {
    catch_unwind(AssertUnwindSafe(|| {
        unsafe { handle.cast::<T>().as_mut() }.map_or_else(EngineReconnectDecisionC::default, |e| {
            e.evaluate_reconnect(
                requested_rebuild,
                enter_disconnected_hold,
                is_io_failure,
                user_initiated,
                hung_up,
                stop_requested,
            )
            .into()
        })
    }))
    .unwrap_or_default()
}

unsafe extern "C" fn snapshot_json<T: EngineHandle>(
    handle: *const c_void,
    out_buf: *mut c_char,
    out_cap: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        let Some(engine) = (unsafe { handle.cast::<T>().as_ref() }) else {
            return unsafe { write_utf8_to_buf("{}", out_buf, out_cap) };
        };
        let json = engine.snapshot_json();
        unsafe { write_utf8_to_buf(&json, out_buf, out_cap) }
    }))
    .unwrap_or(0)
}
