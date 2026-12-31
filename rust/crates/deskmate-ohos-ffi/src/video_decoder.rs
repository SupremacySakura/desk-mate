//! Streaming H.264 / HEVC hardware decoder onto a single `OHNativeWindow`.
//!
//! Mirror of `apps/harmonyos-client/entry/src/main/cpp/video_decoder.{hpp,cpp}`.
//!
//! Threading & safety contract:
//! - Every `OH_VideoDecoder_*` lifecycle and data-plane call (`PushInputBuffer`,
//!   `RenderOutputBufferAtTime`, `Flush`, `Reset`, `Stop`, `Destroy`) runs on the
//!   owner / dedicated control thread, NEVER inside an `OH_AVCodec` callback.
//! - AVCodec callbacks only enqueue an `Event`, notify the control `Condvar`, and
//!   are wrapped in `std::panic::catch_unwind` so no panic can unwind across FFI.
//! - Leased `OHNativeWindow` handles are retained via `OH_NativeWindow_NativeObjectReference`
//!   and unreferenced strictly after `Stop`/`Destroy` finishes unbinding them, serialized
//!   under `window_mutex`.
//! - `push()` wakes the control thread immediately and `drain_events_and_pump()` always runs
//!   `pump_frames()` both before rendering outputs and at the end of the cycle, preventing
//!   first-frame deadlocks when `OnNeedInputBuffer` arrives before the first access unit.

use std::collections::VecDeque;
use std::ffi::{c_char, c_void, CStr, CString};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;
use std::sync::atomic::{AtomicBool, AtomicI32, AtomicUsize, Ordering};
use std::sync::{Arc, Condvar, Mutex, OnceLock};
use std::thread::{self, JoinHandle};
use std::time::Instant;

use deskmate_mobile_engine::video_recovery_policy::{
    apply_video_decoder_push, DecoderJitterTracker, IdrRequestResult, LanFramePacer,
    VideoDecoderPushCounters, VideoPushDecision, VideoQueueRecoveryPolicy,
    DEFAULT_DECODER_JITTER_WINDOW_NS,
};
use deskmate_protocol::protocol::K_MAX_VIDEO_FRAME_PAYLOAD;
use deskmate_transport::performance_diagnostics::RecoveryRequestSource;

use crate::sys::{
    self, hilog_error, hilog_info, hilog_warn, AVCODEC_BUFFER_FLAGS_NONE,
    AVCODEC_BUFFER_FLAGS_SYNC_FRAME, AV_ERR_INVALID_STATE, AV_ERR_INVALID_VAL, AV_ERR_IO,
    AV_ERR_NO_MEMORY, AV_ERR_OK, AV_ERR_OPERATE_NOT_PERMIT, AV_ERR_SERVICE_DIED, AV_ERR_TIMEOUT,
    AV_ERR_TRY_AGAIN_LATER, AV_ERR_UNKNOWN, AV_ERR_UNSUPPORT, AV_PIXEL_FORMAT_SURFACE_FORMAT,
    HARDWARE, HEVC_LEVEL_41, HEVC_PROFILE_MAIN_10, HEVC_PROFILE_MAIN_10_HDR10, LOG_DOMAIN_DESKMATE,
    OH_COLORSPACE_BT2020_PQ_LIMIT, OH_COLORSPACE_BT709_LIMIT, OH_COLORSPACE_P3_LIMIT,
};

const LOG_TAG: &str = "DeskMateDecoder";
const MAX_CONSECUTIVE_ERRORS: u32 = 3;
const MAX_EVENT_QUEUE_LEN: usize = 256;
const MAX_INPUT_READY_LEN: usize = 32;
const MAX_INFLIGHT_PTS_LEN: usize = 64;
const MAX_PENDING_KEYFRAME_PTS_LEN: usize = 32;
const MAX_INPUT_BUFFER_SIZE_BYTES: i32 = 2 * 1024 * 1024;

#[derive(Debug, Clone)]
pub struct DecoderConfig {
    pub mime: String,
    pub width: i32,
    pub height: i32,
    pub frame_rate: f64,
    pub color_mode: i32,
    pub is_10bit: bool,
    pub dynamic_range_mode: i32,
    pub preferred_codec_name: String,
}

impl Default for DecoderConfig {
    fn default() -> Self {
        Self {
            mime: "video/avc".to_string(),
            width: 0,
            height: 0,
            frame_rate: 60.0,
            color_mode: 0,
            is_10bit: false,
            dynamic_range_mode: 0,
            preferred_codec_name: String::new(),
        }
    }
}

/// Hardware HEVC capability probe result cached once per process.
///
/// Note: The current OHOS SDK (`native_avcodec_base.h`) defines `OH_HEVCProfile`
/// values `0..=4` and does not define `HEVC_PROFILE_MAIN_444`, so `supports_hevc_444`
/// accurately remains `false` until the platform SDK exposes that profile.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct HardwareCapabilities {
    pub supports_hevc_main10: bool,
    pub supports_hdr10: bool,
    pub supports_hevc_444: bool,
    pub hevc_hw_codec_name: String,
}

#[repr(C)]
#[derive(Debug, Clone, Default)]
pub struct DecoderStats {
    pub frames_received: u64,
    pub frames_submitted: u64,
    pub frames_rendered: u64,
    pub keyframes_rendered: u64,
    pub frames_dropped: u64,
    pub idr_wait_rejects: u64,
    pub idr_cooldown_rejects: u64,
    pub queue_overflow_drops: u64,
    pub keyframe_superseded_drops: u64,
    pub frames_dropped_waiting_keyframe: u64,
    pub waiting_for_keyframe: bool,
    pub deferred_idr_pending: bool,
    pub input_callbacks: u64,
    pub output_callbacks: u64,
    pub input_buffers: u64,
    pub stale_callbacks: u64,
    pub output_errors: u64,
    pub stream_changes: u64,
    pub width: i32,
    pub height: i32,
    pub pixel_format: i32,
    pub push_max_gap_ms: f64,
    pub push_avg_gap_ms: f64,
    pub out_min_gap_ms: f64,
    pub out_avg_gap_ms: f64,
    pub out_max_gap_ms: f64,
    pub frames_5s: u64,
    pub push_jitter_2x_frames: u64,
    pub push_jitter_3x_frames: u64,
    pub out_jitter_2x_frames: u64,
    pub out_jitter_3x_frames: u64,
    pub queue_wait_avg_ms: f64,
    pub queue_wait_max_ms: f64,
    pub queue_depth_max: u32,
    pub win_push_max_gap_ms: f64,
    pub win_out_min_gap_ms: f64,
    pub win_out_avg_gap_ms: f64,
    pub win_out_max_gap_ms: f64,
    pub win_frames: u64,
    pub win_push_jitter_2x_frames: u64,
    pub win_push_jitter_3x_frames: u64,
    pub win_out_jitter_2x_frames: u64,
    pub win_out_jitter_3x_frames: u64,
    pub win_queue_wait_max_ms: f64,
    pub decode_avg_ms: f64,
}

/// Companion tracker for HarmonyOS-specific queue-depth / queue-wait diagnostics,
/// paired with `deskmate_mobile_engine::video_recovery_policy::DecoderJitterTracker`.
#[derive(Debug, Clone, Copy, Default)]
struct QueueWaitTracker {
    win_wait_sum_ns: i64,
    win_wait_count: u64,
    win_wait_max_ns: i64,
    win_depth_max: u32,
    completed_avg_ms: f64,
    completed_max_ms: f64,
    completed_depth_max: u32,
}

impl QueueWaitTracker {
    fn reset(&mut self) {
        *self = Self::default();
    }

    fn on_push(&mut self, queue_depth: usize) {
        let depth_u32 = queue_depth.min(u32::MAX as usize) as u32;
        if depth_u32 > self.win_depth_max {
            self.win_depth_max = depth_u32;
        }
    }

    fn on_queue_pop(&mut self, enqueued_ns: i64, now_ns: i64) {
        if enqueued_ns <= 0 || now_ns < enqueued_ns {
            return;
        }
        let wait_ns = now_ns - enqueued_ns;
        self.win_wait_sum_ns += wait_ns;
        self.win_wait_count += 1;
        if wait_ns > self.win_wait_max_ns {
            self.win_wait_max_ns = wait_ns;
        }
    }

    fn finish_window(&mut self) {
        self.completed_avg_ms = if self.win_wait_count > 0 {
            (self.win_wait_sum_ns as f64 / 1_000_000.0) / self.win_wait_count as f64
        } else {
            0.0
        };
        self.completed_max_ms = self.win_wait_max_ns as f64 / 1_000_000.0;
        self.completed_depth_max = self.win_depth_max;
        self.win_wait_sum_ns = 0;
        self.win_wait_count = 0;
        self.win_wait_max_ns = 0;
        self.win_depth_max = 0;
    }

    fn win_wait_max_ms(&self) -> f64 {
        self.win_wait_max_ns as f64 / 1_000_000.0
    }
}

struct PendingFrame {
    bytes: Vec<u8>,
    pts_us: i64,
    enqueued_ns: i64,
    keyframe: bool,
    gop_gen: u64,
}

#[derive(Clone, Copy)]
enum EventKind {
    InputReady,
    OutputReady,
    Error,
    StreamChanged,
}

#[derive(Clone, Copy)]
struct Event {
    kind: EventKind,
    index: u32,
    buffer: usize,
    code: i32,
    width: i32,
    height: i32,
    pixel_format: i32,
    pts_us: i64,
    ready_ns: i64,
}

enum ControlCommand {
    Flush,
    Reset,
}

struct DecoderInner {
    stop_control: bool,
    queued: VecDeque<PendingFrame>,
    commands: VecDeque<ControlCommand>,
    lan_mode: bool,
    recovery_policy: VideoQueueRecoveryPolicy,
    push_counters: VideoDecoderPushCounters,
    /// Idle input buffers handed to us by the codec; never drop or the pool stalls.
    input_ready: VecDeque<(u32, usize)>,
    events: VecDeque<Event>,
    inflight_pts_ns: VecDeque<(i64, i64)>,
    pending_keyframe_pts_us: VecDeque<i64>,
    jitter_tracker: DecoderJitterTracker,
    queue_wait: QueueWaitTracker,
    consecutive_errors: u32,
    gop_gen: u64,
    corrupted_gop_gen: u64,
    decode_ema_ms: f64,
    stats: DecoderStats,
    last_error: String,
    frame_rate: f64,
}

impl DecoderInner {
    fn new() -> Self {
        Self {
            stop_control: false,
            queued: VecDeque::new(),
            commands: VecDeque::new(),
            lan_mode: false,
            recovery_policy: VideoQueueRecoveryPolicy::new(),
            push_counters: VideoDecoderPushCounters::default(),
            input_ready: VecDeque::new(),
            events: VecDeque::new(),
            inflight_pts_ns: VecDeque::new(),
            pending_keyframe_pts_us: VecDeque::new(),
            jitter_tracker: DecoderJitterTracker::new(DEFAULT_DECODER_JITTER_WINDOW_NS),
            queue_wait: QueueWaitTracker::default(),
            consecutive_errors: 0,
            gop_gen: 0,
            corrupted_gop_gen: 0,
            decode_ema_ms: -1.0,
            stats: DecoderStats {
                decode_avg_ms: -1.0,
                ..DecoderStats::default()
            },
            last_error: String::new(),
            frame_rate: 60.0,
        }
    }

    fn sync_policy_flags(&mut self) {
        let policy_stats = self.recovery_policy.stats();
        self.push_counters.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
        self.push_counters.deferred_idr_pending = policy_stats.deferred_idr_pending;
        self.stats.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
        self.stats.deferred_idr_pending = policy_stats.deferred_idr_pending;
    }
}

struct SharedState {
    wake_fd: i32,
    open: AtomicBool,
    needs_recovery: AtomicBool,
    attached_window: AtomicUsize,
    color_mode: AtomicI32,
    dynamic_range_mode: AtomicI32,
    is_10bit: AtomicBool,
    /// Only mutated while control thread is stopped (or accessed exclusively on control thread).
    codec_ptr: AtomicUsize,
    mutex: Mutex<DecoderInner>,
    control_cv: Condvar,
}

impl SharedState {
    fn now_ns() -> i64 {
        static EPOCH: OnceLock<Instant> = OnceLock::new();
        let start = *EPOCH.get_or_init(Instant::now);
        start.elapsed().as_nanos().min(i64::MAX as u128) as i64
    }

    fn render_clock_now_ns() -> i64 {
        sys::monotonic_now_ns()
    }

    fn fail_active_gop_locked(
        inner: &mut DecoderInner,
        failed_gop_gen: u64,
        now_ns: i64,
        source: RecoveryRequestSource,
    ) {
        inner.corrupted_gop_gen = inner.corrupted_gop_gen.max(failed_gop_gen);
        // Drop any queued dependent P-frames from the corrupted GOP before a
        // newer queued keyframe (if one already arrived) can start a fresh GOP.
        let mut purged = 0u64;
        let mut has_newer_keyframe = false;
        while let Some(front) = inner.queued.front() {
            if front.keyframe && front.gop_gen > failed_gop_gen {
                has_newer_keyframe = true;
                break;
            }
            if !front.keyframe || front.gop_gen <= failed_gop_gen {
                inner.queued.pop_front();
                purged += 1;
            } else {
                break;
            }
        }
        if purged > 0 {
            inner.push_counters.frames_dropped =
                inner.push_counters.frames_dropped.saturating_add(purged);
            inner.push_counters.frames_dropped_waiting_keyframe = inner
                .push_counters
                .frames_dropped_waiting_keyframe
                .saturating_add(purged);
            inner.stats.frames_dropped = inner.push_counters.frames_dropped;
            inner.stats.frames_dropped_waiting_keyframe =
                inner.push_counters.frames_dropped_waiting_keyframe;
        }
        if !has_newer_keyframe {
            inner
                .recovery_policy
                .enter_waiting_for_keyframe(now_ns, source);
            inner.sync_policy_flags();
        }
    }

    fn set_error(&self, message: String) {
        let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
        inner.last_error = message;
    }

    fn note_result(&self, operation: &str, result: sys::OH_AVErrCode) {
        if result == AV_ERR_OK {
            return;
        }
        let message = format!("{operation} failed: {} ({result})", error_name(result));
        self.set_error(message.clone());
        hilog_error(LOG_DOMAIN_DESKMATE, LOG_TAG, &message);
    }

    fn mark_recovery_needed(&self, reason: &str) {
        if !self.needs_recovery.swap(true, Ordering::AcqRel) {
            hilog_warn(
                LOG_DOMAIN_DESKMATE,
                LOG_TAG,
                &format!("decoder recovery requested: {reason}"),
            );
        }
        #[cfg(unix)]
        if self.wake_fd >= 0 {
            extern "C" {
                fn write(fd: i32, buf: *const c_void, count: usize) -> isize;
            }
            let val: u64 = 1;
            // SAFETY: writing 8 bytes to a caller-owned eventfd.
            unsafe {
                let _ = write(
                    self.wake_fd,
                    (&val as *const u64).cast::<c_void>(),
                    std::mem::size_of::<u64>(),
                );
            }
        }
    }

    fn enqueue_event(&self, event: Event, count_input: bool, count_output: bool) {
        let dropped_buffer_event = {
            let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
            if count_input {
                inner.stats.input_callbacks += 1;
            }
            if count_output {
                inner.stats.output_callbacks += 1;
            }
            let mut dropped_buffer_event = false;
            if inner.events.len() >= MAX_EVENT_QUEUE_LEN {
                if let Some(dropped) = inner.events.pop_front() {
                    if matches!(dropped.kind, EventKind::InputReady | EventKind::OutputReady) {
                        dropped_buffer_event = true;
                    }
                }
                inner.stats.stale_callbacks += 1;
            }
            inner.events.push_back(event);
            dropped_buffer_event
        };
        if dropped_buffer_event {
            self.mark_recovery_needed("event queue overflow dropped buffer event");
        }
        self.control_cv.notify_one();
    }

    fn push_one(
        &self,
        codec: *mut sys::OH_AVCodec,
        frame: PendingFrame,
        index: u32,
        buffer: usize,
    ) -> bool {
        if buffer == 0 {
            let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
            inner.stats.stale_callbacks += 1;
            return false;
        }
        let buf_ptr = buffer as *mut sys::OH_AVBuffer;
        // SAFETY: `buf_ptr` was handed to us by `OnNeedInputBuffer` and not yet returned.
        let capacity = unsafe { sys::OH_AVBuffer_GetCapacity(buf_ptr) };
        if capacity < 0 || frame.bytes.len() > capacity as usize {
            self.set_error("input buffer capacity is smaller than the access unit".to_string());
            let now_ns = Self::now_ns();
            let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
            // Return unused input buffer slot so the decoder pool never shrinks.
            inner.input_ready.push_front((index, buffer));
            inner.stats.output_errors += 1;
            Self::fail_active_gop_locked(
                &mut inner,
                frame.gop_gen,
                now_ns,
                RecoveryRequestSource::InputFailure,
            );
            return false;
        }

        // SAFETY: `capacity >= frame.bytes.len()` checked above.
        let dest = unsafe { sys::OH_AVBuffer_GetAddr(buf_ptr) };
        if dest.is_null() {
            self.set_error("OH_AVBuffer_GetAddr returned null for input".to_string());
            let now_ns = Self::now_ns();
            let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
            inner.input_ready.push_front((index, buffer));
            inner.stats.output_errors += 1;
            Self::fail_active_gop_locked(
                &mut inner,
                frame.gop_gen,
                now_ns,
                RecoveryRequestSource::InputFailure,
            );
            return false;
        }

        // SAFETY: `dest` is writable for `capacity >= frame.bytes.len()` bytes.
        unsafe {
            ptr::copy_nonoverlapping(frame.bytes.as_ptr(), dest, frame.bytes.len());
        }

        let attr = sys::OH_AVCodecBufferAttr {
            pts: frame.pts_us,
            size: frame.bytes.len() as i32,
            offset: 0,
            flags: if frame.keyframe {
                AVCODEC_BUFFER_FLAGS_SYNC_FRAME
            } else {
                AVCODEC_BUFFER_FLAGS_NONE
            },
        };
        let attr_res = unsafe { sys::OH_AVBuffer_SetBufferAttr(buf_ptr, &attr) };
        if attr_res != AV_ERR_OK {
            self.note_result("OH_AVBuffer_SetBufferAttr(input)", attr_res);
            let now_ns = Self::now_ns();
            let trigger_recovery = {
                let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
                // Return unused input buffer slot before PushInputBuffer consumed it
                // so the hardware decoder pool never shrinks.
                inner.input_ready.push_front((index, buffer));
                inner.stats.output_errors += 1;
                inner.consecutive_errors += 1;
                Self::fail_active_gop_locked(
                    &mut inner,
                    frame.gop_gen,
                    now_ns,
                    RecoveryRequestSource::InputFailure,
                );
                attr_res == AV_ERR_SERVICE_DIED
                    || attr_res == AV_ERR_INVALID_STATE
                    || inner.consecutive_errors >= MAX_CONSECUTIVE_ERRORS
            };
            if trigger_recovery {
                self.mark_recovery_needed("set buffer attr failed");
            }
            return false;
        }

        let push_res = unsafe { sys::OH_VideoDecoder_PushInputBuffer(codec, index) };
        if push_res != AV_ERR_OK {
            self.note_result("OH_VideoDecoder_PushInputBuffer", push_res);
            let now_ns = Self::now_ns();
            {
                let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
                inner.stats.output_errors += 1;
                inner.consecutive_errors += 1;
                Self::fail_active_gop_locked(
                    &mut inner,
                    frame.gop_gen,
                    now_ns,
                    RecoveryRequestSource::InputFailure,
                );
            }
            // Any failed PushInputBuffer may leave the buffer index unreturned to the
            // codec pool; request recovery immediately to prevent permanent starvation.
            self.mark_recovery_needed("push input failed");
            return false;
        }

        let pushed_ns = Self::now_ns();
        let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
        inner.consecutive_errors = 0;
        inner.stats.input_buffers += 1;
        if inner.inflight_pts_ns.len() >= MAX_INFLIGHT_PTS_LEN {
            inner.inflight_pts_ns.pop_front();
        }
        inner.inflight_pts_ns.push_back((frame.pts_us, pushed_ns));
        if frame.keyframe {
            if inner.pending_keyframe_pts_us.len() >= MAX_PENDING_KEYFRAME_PTS_LEN {
                inner.pending_keyframe_pts_us.pop_front();
            }
            inner.pending_keyframe_pts_us.push_back(frame.pts_us);
        }
        true
    }

    fn pump_frames(&self, codec: *mut sys::OH_AVCodec) {
        if codec.is_null() {
            return;
        }
        loop {
            let (frame, index, buffer) = {
                let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
                let mut dropped = 0u64;
                while let Some(front) = inner.queued.front() {
                    if !front.keyframe && front.gop_gen <= inner.corrupted_gop_gen {
                        inner.queued.pop_front();
                        dropped += 1;
                    } else {
                        break;
                    }
                }
                if dropped > 0 {
                    inner.push_counters.frames_dropped =
                        inner.push_counters.frames_dropped.saturating_add(dropped);
                    inner.push_counters.frames_dropped_waiting_keyframe = inner
                        .push_counters
                        .frames_dropped_waiting_keyframe
                        .saturating_add(dropped);
                    inner.stats.frames_dropped = inner.push_counters.frames_dropped;
                    inner.stats.frames_dropped_waiting_keyframe =
                        inner.push_counters.frames_dropped_waiting_keyframe;
                }
                let (Some(frame), Some((index, buffer))) =
                    (inner.queued.front(), inner.input_ready.front())
                else {
                    return;
                };
                let _ = frame;
                let _ = (index, buffer);
                let frame = inner.queued.pop_front().unwrap();
                let (index, buffer) = inner.input_ready.pop_front().unwrap();
                inner
                    .queue_wait
                    .on_queue_pop(frame.enqueued_ns, Self::now_ns());
                (frame, index, buffer)
            };
            if !self.push_one(codec, frame, index, buffer) {
                return;
            }
        }
    }

    fn drain_events_and_pump(&self, frame_pacer: &mut LanFramePacer) {
        let codec = self.codec_ptr.load(Ordering::Acquire) as *mut sys::OH_AVCodec;
        if codec.is_null() {
            return;
        }

        // Process serialized non-callback control commands (Flush / Reset) first.
        let commands = {
            let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
            std::mem::take(&mut inner.commands)
        };
        for cmd in commands {
            match cmd {
                ControlCommand::Flush => {
                    let res = unsafe { sys::OH_VideoDecoder_Flush(codec) };
                    self.note_result("OH_VideoDecoder_Flush", res);
                    let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
                    inner.input_ready.clear();
                    inner.events.clear();
                    inner.inflight_pts_ns.clear();
                    inner.pending_keyframe_pts_us.clear();
                    let now_ns = Self::now_ns();
                    inner
                        .recovery_policy
                        .enter_waiting_for_keyframe(now_ns, RecoveryRequestSource::DecoderError);
                    inner.sync_policy_flags();
                    frame_pacer.reset();
                }
                ControlCommand::Reset => {
                    let res = unsafe { sys::OH_VideoDecoder_Reset(codec) };
                    self.note_result("OH_VideoDecoder_Reset", res);
                    let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
                    inner.queued.clear();
                    inner.input_ready.clear();
                    inner.events.clear();
                    inner.inflight_pts_ns.clear();
                    inner.pending_keyframe_pts_us.clear();
                    frame_pacer.reset();
                }
            }
        }

        let (events, has_input_ready, has_error, input_ready_overflow) = {
            let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
            let events = std::mem::take(&mut inner.events);
            let mut has_input_ready = false;
            let mut has_error = false;
            let mut input_ready_overflow = false;
            for event in &events {
                match event.kind {
                    EventKind::InputReady => {
                        if inner.input_ready.len() >= MAX_INPUT_READY_LEN {
                            inner.input_ready.pop_front();
                            inner.stats.stale_callbacks += 1;
                            input_ready_overflow = true;
                        }
                        inner.input_ready.push_back((event.index, event.buffer));
                        has_input_ready = true;
                    }
                    EventKind::Error => {
                        has_error = true;
                    }
                    EventKind::OutputReady | EventKind::StreamChanged => {}
                }
            }
            (events, has_input_ready, has_error, input_ready_overflow)
        };

        if input_ready_overflow {
            self.mark_recovery_needed("input_ready queue overflow dropped buffer index");
        }

        // Feed queued access units immediately before blocking on output rendering
        // so the hardware decoder pipeline does not stall behind SurfaceFlinger calls.
        if has_input_ready && !has_error && self.open.load(Ordering::Acquire) {
            self.pump_frames(codec);
        }

        let mut remaining_output_events = events
            .iter()
            .filter(|e| matches!(e.kind, EventKind::OutputReady))
            .count();

        for event in events {
            if !self.open.load(Ordering::Acquire) {
                return;
            }
            match event.kind {
                EventKind::InputReady => {}
                EventKind::OutputReady => {
                    remaining_output_events = remaining_output_events.saturating_sub(1);
                    let (queued_depth, lan_mode, frame_rate) = {
                        let inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
                        (
                            remaining_output_events + inner.queued.len(),
                            inner.lan_mode,
                            inner.frame_rate,
                        )
                    };
                    let now_ns = Self::now_ns();
                    let render_now_ns = Self::render_clock_now_ns();
                    let target_ns = frame_pacer.next_render_target_ns(
                        render_now_ns,
                        frame_rate,
                        lan_mode,
                        queued_depth,
                    );
                    let skew_ns = target_ns.saturating_sub(render_now_ns);
                    if !(-50_000_000..=250_000_000).contains(&skew_ns) {
                        hilog_warn(
                            LOG_DOMAIN_DESKMATE,
                            LOG_TAG,
                            &format!(
                                "render timestamp skew out of range: target_ns={target_ns} now_ns={render_now_ns} skew_ms={:.2}",
                                skew_ns as f64 / 1_000_000.0
                            ),
                        );
                    }
                    let render_res = unsafe {
                        sys::OH_VideoDecoder_RenderOutputBufferAtTime(codec, event.index, target_ns)
                    };
                    if render_res != AV_ERR_OK {
                        self.note_result("OH_VideoDecoder_RenderOutputBufferAtTime", render_res);
                        let trigger_recovery = {
                            let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
                            inner.stats.output_errors += 1;
                            inner.consecutive_errors += 1;
                            render_res == AV_ERR_SERVICE_DIED
                                || render_res == AV_ERR_INVALID_STATE
                                || inner.consecutive_errors >= MAX_CONSECUTIVE_ERRORS
                        };
                        if trigger_recovery {
                            self.mark_recovery_needed("render output failed");
                        }
                    } else {
                        let log_msg = {
                            let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
                            inner.consecutive_errors = 0;
                            inner.stats.frames_rendered += 1;
                            inner.recovery_policy.on_frame_rendered();
                            if inner
                                .pending_keyframe_pts_us
                                .front()
                                .is_some_and(|&pts| event.pts_us >= pts)
                            {
                                while inner
                                    .pending_keyframe_pts_us
                                    .front()
                                    .is_some_and(|&pts| pts <= event.pts_us)
                                {
                                    inner.pending_keyframe_pts_us.pop_front();
                                }
                                inner.stats.keyframes_rendered += 1;
                            }
                            if event.ready_ns > 0 {
                                if let Some(pos) = inner
                                    .inflight_pts_ns
                                    .iter()
                                    .position(|&(pts, _)| pts == event.pts_us)
                                {
                                    let (_, pushed_ns) = inner.inflight_pts_ns[pos];
                                    let sample_ms =
                                        (event.ready_ns - pushed_ns) as f64 / 1_000_000.0;
                                    if (0.0..500.0).contains(&sample_ms) {
                                        inner.decode_ema_ms = if inner.decode_ema_ms < 0.0 {
                                            sample_ms
                                        } else {
                                            inner.decode_ema_ms * 0.8 + sample_ms * 0.2
                                        };
                                        inner.stats.decode_avg_ms = inner.decode_ema_ms;
                                    }
                                    inner.inflight_pts_ns.drain(..=pos);
                                }
                            }
                            if inner.jitter_tracker.on_output(now_ns) {
                                inner.queue_wait.finish_window();
                                let snap = inner.jitter_tracker.snapshot();
                                Some(format!(
                                    "jitter5s fps={:.2} target={:.2} push(avg={:.2} max={:.2} j2={} j3={}) out(min={:.2} avg={:.2} max={:.2} j2={} j3={}) qWait(avg={:.2} max={:.2} depthMax={}) rendered={} dropped={} err={}",
                                    snap.fps_5s,
                                    frame_rate,
                                    snap.push_avg_gap_ms,
                                    snap.push_max_gap_ms,
                                    snap.push_jitter_2x_frames,
                                    snap.push_jitter_3x_frames,
                                    snap.out_min_gap_ms,
                                    snap.out_avg_gap_ms,
                                    snap.out_max_gap_ms,
                                    snap.out_jitter_2x_frames,
                                    snap.out_jitter_3x_frames,
                                    inner.queue_wait.completed_avg_ms,
                                    inner.queue_wait.completed_max_ms,
                                    inner.queue_wait.completed_depth_max,
                                    inner.stats.frames_rendered,
                                    inner.stats.frames_dropped,
                                    inner.stats.output_errors,
                                ))
                            } else {
                                None
                            }
                        };
                        if let Some(msg) = log_msg {
                            hilog_info(LOG_DOMAIN_DESKMATE, LOG_TAG, &msg);
                        }
                    }
                }
                EventKind::Error => {
                    let message = format!("decoder error: {}", event.code);
                    self.set_error(message.clone());
                    hilog_error(LOG_DOMAIN_DESKMATE, LOG_TAG, &message);
                    self.mark_recovery_needed("OH_AVCodec OnError");
                }
                EventKind::StreamChanged => {
                    let (log_w, log_h, log_fmt) = {
                        let mut inner = self.mutex.lock().unwrap_or_else(|e| e.into_inner());
                        inner.stats.stream_changes += 1;
                        if event.width > 0 {
                            inner.stats.width = event.width;
                        }
                        if event.height > 0 {
                            inner.stats.height = event.height;
                        }
                        inner.stats.pixel_format = event.pixel_format;
                        (
                            inner.stats.width,
                            inner.stats.height,
                            inner.stats.pixel_format,
                        )
                    };
                    hilog_info(
                        LOG_DOMAIN_DESKMATE,
                        LOG_TAG,
                        &format!("stream changed {log_w}x{log_h} format={log_fmt}"),
                    );
                }
            }
        }

        // Always pump remaining queued frames (critical for first-frame deadlock prevention
        // when `OnNeedInputBuffer` arrived before `push()`).
        if self.open.load(Ordering::Acquire) {
            self.pump_frames(codec);
        }
    }
}

struct WindowLeaseState {
    leased_window: *mut sys::OHNativeWindow,
    surface_set: bool,
}

// SAFETY: only accessed under `window_mutex`.
unsafe impl Send for WindowLeaseState {}

/// Streaming H.264/HEVC decoder onto a single `OHNativeWindow`.
pub struct VideoDecoder {
    shared: Arc<SharedState>,
    window_mutex: Mutex<WindowLeaseState>,
    control_thread: Option<JoinHandle<()>>,
    config: DecoderConfig,
    generation: u64,
}

impl Drop for VideoDecoder {
    fn drop(&mut self) {
        self.close();
    }
}

impl VideoDecoder {
    #[must_use]
    pub fn new(wake_fd: i32) -> Self {
        Self {
            shared: Arc::new(SharedState {
                wake_fd,
                open: AtomicBool::new(false),
                needs_recovery: AtomicBool::new(false),
                attached_window: AtomicUsize::new(0),
                color_mode: AtomicI32::new(0),
                dynamic_range_mode: AtomicI32::new(0),
                is_10bit: AtomicBool::new(false),
                codec_ptr: AtomicUsize::new(0),
                mutex: Mutex::new(DecoderInner::new()),
                control_cv: Condvar::new(),
            }),
            window_mutex: Mutex::new(WindowLeaseState {
                leased_window: ptr::null_mut(),
                surface_set: false,
            }),
            control_thread: None,
            config: DecoderConfig::default(),
            generation: 0,
        }
    }

    /// Probes hardware HEVC decoder capabilities once per process via `OH_AVCapability`.
    #[must_use]
    pub fn probe_hardware_capabilities() -> &'static HardwareCapabilities {
        static CACHED: OnceLock<HardwareCapabilities> = OnceLock::new();
        CACHED.get_or_init(|| {
            let mut caps = HardwareCapabilities::default();
            // SAFETY: querying platform capability registry with static HEVC MIME pointer.
            let cap = unsafe {
                sys::OH_AVCodec_GetCapabilityByCategory(
                    sys::mimetype_video_hevc(),
                    false,
                    HARDWARE,
                )
            };
            if cap.is_null() {
                hilog_warn(
                    LOG_DOMAIN_DESKMATE,
                    LOG_TAG,
                    "no hardware HEVC decoder capability found",
                );
                return caps;
            }
            let name_ptr = unsafe { sys::OH_AVCapability_GetName(cap) };
            if !name_ptr.is_null() {
                caps.hevc_hw_codec_name = unsafe { CStr::from_ptr(name_ptr) }
                    .to_string_lossy()
                    .into_owned();
            }
            let mut profiles_ptr: *const i32 = ptr::null();
            let mut profile_num: u32 = 0;
            let mut has_main10 = false;
            let mut has_hdr10_profile = false;
            let prof_res = unsafe {
                sys::OH_AVCapability_GetSupportedProfiles(cap, &mut profiles_ptr, &mut profile_num)
            };
            if prof_res == AV_ERR_OK && !profiles_ptr.is_null() && profile_num > 0 {
                let profiles =
                    unsafe { std::slice::from_raw_parts(profiles_ptr, profile_num as usize) };
                for &p in profiles {
                    if p == HEVC_PROFILE_MAIN_10 {
                        has_main10 = true;
                    }
                    if p == HEVC_PROFILE_MAIN_10_HDR10 {
                        has_main10 = true;
                        has_hdr10_profile = true;
                    }
                }
            }
            if !has_main10 {
                has_main10 = unsafe {
                    sys::OH_AVCapability_AreProfileAndLevelSupported(
                        cap,
                        HEVC_PROFILE_MAIN_10,
                        HEVC_LEVEL_41,
                    )
                };
            }
            caps.supports_hevc_main10 = has_main10;
            caps.supports_hdr10 = has_hdr10_profile || has_main10;
            // `HEVC_PROFILE_MAIN_444` is not exposed in the current OHOS SDK header.
            caps.supports_hevc_444 = false;

            hilog_info(
                LOG_DOMAIN_DESKMATE,
                LOG_TAG,
                &format!(
                    "probed HW HEVC decoder name={} main10={} hdr10={} main444={} profiles={profile_num}",
                    caps.hevc_hw_codec_name,
                    u8::from(caps.supports_hevc_main10),
                    u8::from(caps.supports_hdr10),
                    u8::from(caps.supports_hevc_444),
                ),
            );
            caps
        })
    }

    /// # Safety
    /// `native_window` must be null or a valid `OHNativeWindow*` whose lifetime
    /// is protected by the caller until the native surface lease is released.
    pub unsafe fn open(
        &mut self,
        config: &DecoderConfig,
        native_window: *mut sys::OHNativeWindow,
        lan_mode: bool,
    ) -> bool {
        self.close();
        let norm_dr = normalize_mode(config.dynamic_range_mode);
        self.shared
            .is_10bit
            .store(config.is_10bit, Ordering::Release);
        self.shared
            .dynamic_range_mode
            .store(norm_dr, Ordering::Release);
        self.set_color_profile_state(config.color_mode, norm_dr, config.is_10bit);

        if !self.create_codec(config) {
            return false;
        }
        self.generation = self.generation.wrapping_add(1);
        if !native_window.is_null() && !unsafe { self.set_surface(native_window) } {
            self.destroy_codec();
            return false;
        }

        let codec = self.shared.codec_ptr.load(Ordering::Acquire) as *mut sys::OH_AVCodec;
        let prep_res = unsafe { sys::OH_VideoDecoder_Prepare(codec) };
        if prep_res != AV_ERR_OK {
            self.shared.note_result("OH_VideoDecoder_Prepare", prep_res);
            self.destroy_codec();
            return false;
        }
        let start_res = unsafe { sys::OH_VideoDecoder_Start(codec) };
        if start_res != AV_ERR_OK {
            self.shared.note_result("OH_VideoDecoder_Start", start_res);
            self.destroy_codec();
            return false;
        }

        {
            let open_now_ns = SharedState::now_ns();
            let mut inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
            inner.queued.clear();
            inner.commands.clear();
            inner.stats.width = config.width;
            inner.stats.height = config.height;
            inner.last_error.clear();
            inner.stop_control = false;
            inner.lan_mode = lan_mode;
            inner.frame_rate = if config.frame_rate > 1.0 {
                config.frame_rate
            } else {
                60.0
            };
            inner.recovery_policy.reset(
                true,
                if lan_mode { open_now_ns } else { 0 },
                lan_mode,
                RecoveryRequestSource::FirstFrame,
            );
            inner.sync_policy_flags();
            inner.consecutive_errors = 0;
            let frame_rate = inner.frame_rate;
            inner.jitter_tracker.reset(frame_rate);
            inner.queue_wait.reset();
            inner.inflight_pts_ns.clear();
            inner.pending_keyframe_pts_us.clear();
            inner.decode_ema_ms = -1.0;
            inner.stats.decode_avg_ms = -1.0;
        }
        self.shared.needs_recovery.store(false, Ordering::Release);
        self.shared.open.store(true, Ordering::Release);

        let shared = Arc::clone(&self.shared);
        self.control_thread = Some(thread::spawn(move || {
            let mut frame_pacer = LanFramePacer::new();
            loop {
                {
                    let mut inner = shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
                    inner = shared
                        .control_cv
                        .wait_while(inner, |st| {
                            !st.stop_control
                                && st.events.is_empty()
                                && st.commands.is_empty()
                                && (st.queued.is_empty() || st.input_ready.is_empty())
                        })
                        .unwrap_or_else(|e| e.into_inner());
                    if inner.stop_control {
                        return;
                    }
                }
                shared.drain_events_and_pump(&mut frame_pacer);
            }
        }));
        true
    }

    pub fn reconfigure(&mut self, config: &DecoderConfig) -> bool {
        let retained_window = {
            let wstate = self.window_mutex.lock().unwrap_or_else(|e| e.into_inner());
            let window = wstate.leased_window;
            if !window.is_null()
                && unsafe { sys::OH_NativeWindow_NativeObjectReference(window.cast::<c_void>()) }
                    != 0
            {
                self.shared
                    .set_error("native window reference failed".to_string());
                return false;
            }
            window
        };
        let lan_mode = {
            let inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
            inner.lan_mode
        };
        // SAFETY: `retained_window` owns an additional native reference until below.
        let ok = unsafe { self.open(config, retained_window, lan_mode) };
        if !retained_window.is_null() {
            let _wlock = self.window_mutex.lock().unwrap_or_else(|e| e.into_inner());
            unsafe {
                let _ =
                    sys::OH_NativeWindow_NativeObjectUnreference(retained_window.cast::<c_void>());
            }
        }
        ok
    }

    /// Requests a serialized `OH_VideoDecoder_Flush` on the control thread.
    pub fn flush(&self) {
        if !self.shared.open.load(Ordering::Acquire) {
            return;
        }
        {
            let mut inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
            inner.commands.push_back(ControlCommand::Flush);
        }
        self.shared.control_cv.notify_one();
    }

    /// Requests a serialized `OH_VideoDecoder_Reset` on the control thread.
    pub fn reset(&self) {
        if !self.shared.open.load(Ordering::Acquire) {
            return;
        }
        {
            let mut inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
            inner.commands.push_back(ControlCommand::Reset);
        }
        self.shared.control_cv.notify_one();
    }

    pub fn close(&mut self) {
        self.shared.open.store(false, Ordering::Release);
        {
            let mut inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
            inner.stop_control = true;
        }
        self.shared.control_cv.notify_all();
        if let Some(handle) = self.control_thread.take() {
            let _ = handle.join();
        }
        let codec = self.shared.codec_ptr.load(Ordering::Acquire) as *mut sys::OH_AVCodec;
        if codec.is_null() {
            return;
        }
        unsafe {
            let _ = sys::OH_VideoDecoder_Stop(codec);
        }
        self.destroy_codec();
    }

    pub fn push(&self, access_unit: Vec<u8>, pts_us: i64, keyframe: bool) -> bool {
        if !self.shared.open.load(Ordering::Acquire) {
            return false;
        }
        if access_unit.len() > K_MAX_VIDEO_FRAME_PAYLOAD {
            self.shared
                .set_error("access unit exceeds K_MAX_VIDEO_FRAME_PAYLOAD".to_string());
            return false;
        }
        let push_now_ns = SharedState::now_ns();
        let should_pump = {
            let mut inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
            if !self.shared.open.load(Ordering::Acquire) {
                return false;
            }
            let queued_len = inner.queued.len();
            let lan_mode = inner.lan_mode;
            let outcome = {
                let inner_ref = &mut *inner;
                apply_video_decoder_push(
                    &mut inner_ref.recovery_policy,
                    &mut inner_ref.push_counters,
                    queued_len,
                    push_now_ns,
                    keyframe,
                    lan_mode,
                )
            };
            inner.stats.frames_received = inner.push_counters.frames_received;
            inner.stats.frames_submitted = inner.push_counters.frames_submitted;
            inner.stats.frames_dropped = inner.push_counters.frames_dropped;
            inner.stats.idr_wait_rejects = inner.push_counters.idr_wait_rejects;
            inner.stats.idr_cooldown_rejects = inner.push_counters.idr_cooldown_rejects;
            inner.stats.queue_overflow_drops = inner.push_counters.queue_overflow_drops;
            inner.stats.keyframe_superseded_drops = inner.push_counters.keyframe_superseded_drops;
            inner.stats.frames_dropped_waiting_keyframe =
                inner.push_counters.frames_dropped_waiting_keyframe;
            inner.stats.waiting_for_keyframe = inner.push_counters.waiting_for_keyframe;
            inner.stats.deferred_idr_pending = inner.push_counters.deferred_idr_pending;
            if outcome.clear_stale_queue && !inner.queued.is_empty() {
                inner.queued.clear();
            }
            if outcome.decision != VideoPushDecision::Enqueue {
                let depth = inner.queued.len();
                inner.jitter_tracker.on_push(push_now_ns);
                inner.queue_wait.on_push(depth);
                return false;
            }
            if keyframe {
                inner.gop_gen = inner.gop_gen.saturating_add(1);
            }
            let gop_gen = inner.gop_gen;
            inner.queued.push_back(PendingFrame {
                bytes: access_unit,
                pts_us,
                enqueued_ns: push_now_ns,
                keyframe,
                gop_gen,
            });
            let depth = inner.queued.len();
            inner.jitter_tracker.on_push(push_now_ns);
            inner.queue_wait.on_push(depth);
            !inner.input_ready.is_empty()
        };
        // Immediately wake the control thread to run `pump_frames()` (prevents first-frame
        // deadlock when `OnNeedInputBuffer` fired before the first access unit arrived).
        if should_pump || self.shared.open.load(Ordering::Acquire) {
            self.shared.control_cv.notify_one();
        }
        true
    }

    /// Explicitly triggers `pump_frames()` on the control thread (never from a callback).
    pub fn pump_frames(&self) {
        if self.shared.open.load(Ordering::Acquire) {
            self.shared.control_cv.notify_one();
        }
    }

    /// # Safety
    /// `native_window` must be null or a valid `OHNativeWindow*` whose lifetime
    /// is protected by the caller until the native surface lease is released.
    pub unsafe fn set_surface(&self, native_window: *mut sys::OHNativeWindow) -> bool {
        let codec = self.shared.codec_ptr.load(Ordering::Acquire) as *mut sys::OH_AVCodec;
        if codec.is_null() || native_window.is_null() {
            return false;
        }
        let mut wstate = self.window_mutex.lock().unwrap_or_else(|e| e.into_inner());
        let acquire_window = native_window != wstate.leased_window;
        if acquire_window
            && unsafe { sys::OH_NativeWindow_NativeObjectReference(native_window.cast::<c_void>()) }
                != 0
        {
            self.shared
                .set_error("native window reference failed".to_string());
            return false;
        }
        let geometry = unsafe {
            sys::native_window_set_buffer_geometry(
                native_window,
                self.config.width,
                self.config.height,
            )
        };
        if geometry != 0 {
            let msg = format!("SET_BUFFER_GEOMETRY failed: {geometry}");
            self.shared.set_error(msg.clone());
            hilog_error(LOG_DOMAIN_DESKMATE, LOG_TAG, &msg);
        }
        self.apply_surface_color_space(native_window);
        let result = unsafe { sys::OH_VideoDecoder_SetSurface(codec, native_window) };
        self.shared
            .note_result("OH_VideoDecoder_SetSurface", result);
        if result == AV_ERR_OK {
            wstate.surface_set = true;
            if acquire_window {
                let previous = wstate.leased_window;
                wstate.leased_window = native_window;
                self.shared
                    .attached_window
                    .store(native_window as usize, Ordering::Release);
                if !previous.is_null() {
                    unsafe {
                        let _ =
                            sys::OH_NativeWindow_NativeObjectUnreference(previous.cast::<c_void>());
                    }
                }
            }
        } else if acquire_window {
            unsafe {
                let _ =
                    sys::OH_NativeWindow_NativeObjectUnreference(native_window.cast::<c_void>());
            }
        }
        hilog_info(
            LOG_DOMAIN_DESKMATE,
            LOG_TAG,
            &format!(
                "surface set {}x{} geometry={geometry} result={result}",
                self.config.width, self.config.height,
            ),
        );
        result == AV_ERR_OK
    }

    pub fn set_color_mode(&self, color_mode: i32) {
        let normalized = normalize_mode(color_mode);
        let prev = self.shared.color_mode.swap(normalized, Ordering::AcqRel);
        if prev != normalized {
            self.apply_surface_color_space_on_leased_window();
        }
    }

    pub fn set_dynamic_range_mode(&self, dynamic_range_mode: i32) {
        let normalized = normalize_mode(dynamic_range_mode);
        let prev = self
            .shared
            .dynamic_range_mode
            .swap(normalized, Ordering::AcqRel);
        if prev != normalized {
            self.apply_surface_color_space_on_leased_window();
        }
    }

    pub fn set_color_profile_state(
        &self,
        color_mode: i32,
        dynamic_range_mode: i32,
        is_10bit: bool,
    ) {
        let norm_color = normalize_mode(color_mode);
        let norm_dr = normalize_mode(dynamic_range_mode);
        let prev_color = self.shared.color_mode.swap(norm_color, Ordering::AcqRel);
        let prev_dr = self
            .shared
            .dynamic_range_mode
            .swap(norm_dr, Ordering::AcqRel);
        let prev_10bit = self.shared.is_10bit.swap(is_10bit, Ordering::AcqRel);
        if prev_color != norm_color || prev_dr != norm_dr || prev_10bit != is_10bit {
            self.apply_surface_color_space_on_leased_window();
        }
    }

    #[must_use]
    pub fn consume_keyframe_request(&self) -> bool {
        let mut inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
        let requested = inner
            .recovery_policy
            .consume_keyframe_request(SharedState::now_ns());
        inner.sync_policy_flags();
        requested
    }

    pub fn sync_idr_throttle_anchor(&self, anchor_ns: i64) {
        let mut inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
        inner.recovery_policy.sync_throttle_anchor(anchor_ns);
        inner.sync_policy_flags();
    }

    #[must_use]
    pub fn has_pending_keyframe_request(&self, now_ns: i64, external_last_idr_ns: i64) -> bool {
        let inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
        inner
            .recovery_policy
            .has_pending_keyframe_request(now_ns, external_last_idr_ns)
    }

    #[must_use]
    pub fn pending_keyframe_request_source(&self) -> RecoveryRequestSource {
        let inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
        inner.recovery_policy.pending_keyframe_request_source()
    }

    pub fn complete_keyframe_request(
        &self,
        now_ns: i64,
        result: IdrRequestResult,
        source: Option<RecoveryRequestSource>,
    ) {
        let mut inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
        inner
            .recovery_policy
            .complete_keyframe_request(now_ns, result, source);
        inner.sync_policy_flags();
    }

    #[must_use]
    pub fn consume_recovery_request(&self) -> bool {
        self.shared.needs_recovery.swap(false, Ordering::AcqRel)
    }

    #[cfg(test)]
    pub(crate) fn mark_recovery_needed_for_test(&self, reason: &str) {
        self.shared.mark_recovery_needed(reason);
    }

    #[must_use]
    pub fn is_open(&self) -> bool {
        self.shared.open.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn surface_attached(&self) -> bool {
        if !self.shared.open.load(Ordering::Acquire) {
            return false;
        }
        let wstate = self.window_mutex.lock().unwrap_or_else(|e| e.into_inner());
        wstate.surface_set
    }

    #[must_use]
    pub fn attached_window(&self) -> *mut sys::OHNativeWindow {
        self.shared.attached_window.load(Ordering::Acquire) as *mut sys::OHNativeWindow
    }

    #[must_use]
    pub fn stats(&self) -> DecoderStats {
        let inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
        let mut out = inner.stats.clone();
        let jitter = inner.jitter_tracker.snapshot();
        out.push_max_gap_ms = jitter.push_max_gap_ms;
        out.push_avg_gap_ms = jitter.push_avg_gap_ms;
        out.out_min_gap_ms = jitter.out_min_gap_ms;
        out.out_avg_gap_ms = jitter.out_avg_gap_ms;
        out.out_max_gap_ms = jitter.out_max_gap_ms;
        out.frames_5s = jitter.frames_5s;
        out.push_jitter_2x_frames = jitter.push_jitter_2x_frames;
        out.push_jitter_3x_frames = jitter.push_jitter_3x_frames;
        out.out_jitter_2x_frames = jitter.out_jitter_2x_frames;
        out.out_jitter_3x_frames = jitter.out_jitter_3x_frames;
        out.queue_wait_avg_ms = inner.queue_wait.completed_avg_ms;
        out.queue_wait_max_ms = inner.queue_wait.completed_max_ms;
        out.queue_depth_max = inner.queue_wait.completed_depth_max;
        out.win_push_max_gap_ms = jitter.win_push_max_gap_ms;
        out.win_out_min_gap_ms = jitter.win_out_min_gap_ms;
        out.win_out_avg_gap_ms = jitter.win_out_avg_gap_ms;
        out.win_out_max_gap_ms = jitter.win_out_max_gap_ms;
        out.win_frames = jitter.win_frames;
        out.win_push_jitter_2x_frames = jitter.win_push_jitter_2x_frames;
        out.win_push_jitter_3x_frames = jitter.win_push_jitter_3x_frames;
        out.win_out_jitter_2x_frames = jitter.win_out_jitter_2x_frames;
        out.win_out_jitter_3x_frames = jitter.win_out_jitter_3x_frames;
        out.win_queue_wait_max_ms = inner.queue_wait.win_wait_max_ms();
        out
    }

    #[must_use]
    pub fn last_error(&self) -> String {
        let inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
        inner.last_error.clone()
    }

    #[cfg(not(target_env = "ohos"))]
    pub fn codec_handle_for_test(&self) -> *mut sys::OH_AVCodec {
        self.shared.codec_ptr.load(Ordering::Acquire) as *mut sys::OH_AVCodec
    }

    // -----------------------------------------------------------------------
    // Internal codec lifecycle helpers
    // -----------------------------------------------------------------------

    fn create_codec(&mut self, config: &DecoderConfig) -> bool {
        let mut codec: *mut sys::OH_AVCodec = ptr::null_mut();
        if config.is_10bit && !config.preferred_codec_name.is_empty() {
            if let Ok(c_name) = CString::new(config.preferred_codec_name.as_str()) {
                codec = unsafe { sys::OH_VideoDecoder_CreateByName(c_name.as_ptr()) };
                if !codec.is_null() {
                    hilog_info(
                        LOG_DOMAIN_DESKMATE,
                        LOG_TAG,
                        &format!(
                            "created 10-bit HW decoder by preferred name={}",
                            config.preferred_codec_name
                        ),
                    );
                }
            }
        }
        if config.is_10bit && codec.is_null() {
            let caps = Self::probe_hardware_capabilities();
            if !caps.hevc_hw_codec_name.is_empty() {
                if let Ok(c_name) = CString::new(caps.hevc_hw_codec_name.as_str()) {
                    codec = unsafe { sys::OH_VideoDecoder_CreateByName(c_name.as_ptr()) };
                    if !codec.is_null() {
                        hilog_info(
                            LOG_DOMAIN_DESKMATE,
                            LOG_TAG,
                            &format!(
                                "created 10-bit HW decoder by name={}",
                                caps.hevc_hw_codec_name
                            ),
                        );
                    }
                }
            }
        }
        let Ok(c_mime) = CString::new(config.mime.as_str()) else {
            self.shared
                .set_error(format!("invalid mime string: {}", config.mime));
            return false;
        };
        if codec.is_null() {
            codec = unsafe { sys::OH_VideoDecoder_CreateByMime(c_mime.as_ptr()) };
        }
        if codec.is_null() {
            self.shared.set_error(format!(
                "OH_VideoDecoder_CreateByMime returned null for {}",
                config.mime
            ));
            return false;
        }

        let callbacks = sys::OH_AVCodecCallback {
            onError: Some(Self::on_error),
            onStreamChanged: Some(Self::on_stream_changed),
            onNeedInputBuffer: Some(Self::on_need_input_buffer),
            onNewOutputBuffer: Some(Self::on_new_output_buffer),
        };
        let user_data = Arc::as_ptr(&self.shared) as *mut c_void;
        let reg_res = unsafe { sys::OH_VideoDecoder_RegisterCallback(codec, callbacks, user_data) };
        if reg_res != AV_ERR_OK {
            self.shared
                .note_result("OH_VideoDecoder_RegisterCallback", reg_res);
            unsafe {
                let _ = sys::OH_VideoDecoder_Destroy(codec);
            }
            return false;
        }

        let format = unsafe {
            sys::OH_AVFormat_CreateVideoFormat(c_mime.as_ptr(), config.width, config.height)
        };
        if format.is_null() {
            self.shared
                .set_error("OH_AVFormat_CreateVideoFormat returned null".to_string());
            unsafe {
                let _ = sys::OH_VideoDecoder_Destroy(codec);
            }
            return false;
        }
        unsafe {
            let _ = sys::OH_AVFormat_SetIntValue(format, sys::md_key_video_enable_low_latency(), 1);
            let _ = sys::OH_AVFormat_SetIntValue(
                format,
                sys::md_key_pixel_format(),
                AV_PIXEL_FORMAT_SURFACE_FORMAT,
            );
            // `OH_MD_KEY_FRAME_RATE` is typed as double in OH_AVFormat.
            let _ = sys::OH_AVFormat_SetDoubleValue(
                format,
                sys::md_key_frame_rate(),
                config.frame_rate,
            );
            let _ = sys::OH_AVFormat_SetIntValue(
                format,
                sys::md_key_max_input_size(),
                MAX_INPUT_BUFFER_SIZE_BYTES,
            );
        }
        let cfg_res = unsafe { sys::OH_VideoDecoder_Configure(codec, format) };
        unsafe { sys::OH_AVFormat_Destroy(format) };
        if cfg_res != AV_ERR_OK {
            self.shared
                .note_result("OH_VideoDecoder_Configure", cfg_res);
            unsafe {
                let _ = sys::OH_VideoDecoder_Destroy(codec);
            }
            return false;
        }

        self.shared
            .codec_ptr
            .store(codec as usize, Ordering::Release);
        self.config = config.clone();
        true
    }

    fn destroy_codec(&mut self) -> bool {
        let codec = self.shared.codec_ptr.swap(0, Ordering::AcqRel) as *mut sys::OH_AVCodec;
        if codec.is_null() {
            return true;
        }
        let result = unsafe { sys::OH_VideoDecoder_Destroy(codec) };
        self.shared.note_result("OH_VideoDecoder_Destroy", result);
        self.shared.needs_recovery.store(false, Ordering::Release);
        {
            // Release leased OHNativeWindow strictly after Stop/Destroy finished unbinding it.
            let mut wstate = self.window_mutex.lock().unwrap_or_else(|e| e.into_inner());
            wstate.surface_set = false;
            self.shared.attached_window.store(0, Ordering::Release);
            if !wstate.leased_window.is_null() {
                unsafe {
                    let _ = sys::OH_NativeWindow_NativeObjectUnreference(
                        wstate.leased_window.cast::<c_void>(),
                    );
                }
                wstate.leased_window = ptr::null_mut();
            }
        }
        {
            let mut inner = self.shared.mutex.lock().unwrap_or_else(|e| e.into_inner());
            inner.queued.clear();
            inner.commands.clear();
            let lan_mode = inner.lan_mode;
            inner
                .recovery_policy
                .reset(false, 0, lan_mode, RecoveryRequestSource::Unknown);
            inner.sync_policy_flags();
            inner.input_ready.clear();
            inner.events.clear();
            inner.inflight_pts_ns.clear();
            inner.pending_keyframe_pts_us.clear();
            inner.consecutive_errors = 0;
            inner.decode_ema_ms = -1.0;
            inner.stats.decode_avg_ms = -1.0;
        }
        result == AV_ERR_OK
    }

    fn apply_surface_color_space(&self, native_window: *mut sys::OHNativeWindow) {
        if native_window.is_null() {
            return;
        }
        let mode = self.shared.color_mode.load(Ordering::Acquire);
        let dr = self.shared.dynamic_range_mode.load(Ordering::Acquire);
        let is_10bit = self.shared.is_10bit.load(Ordering::Acquire);
        let sdr_cs = if mode == 2 {
            OH_COLORSPACE_P3_LIMIT
        } else {
            OH_COLORSPACE_BT709_LIMIT
        };
        if is_10bit && dr == 2 {
            let pq_res = unsafe {
                sys::OH_NativeWindow_SetColorSpace(native_window, OH_COLORSPACE_BT2020_PQ_LIMIT)
            };
            hilog_info(
                LOG_DOMAIN_DESKMATE,
                LOG_TAG,
                &format!("surface colorSpace HDR10-PQ mode={mode} dr={dr} res={pq_res}"),
            );
            if pq_res == 0 {
                return;
            }
            hilog_warn(
                LOG_DOMAIN_DESKMATE,
                LOG_TAG,
                &format!(
                    "BT2020_PQ_LIMIT unsupported on window (res={pq_res}), falling back to SDR cs={sdr_cs}"
                ),
            );
        }
        let cs_res = unsafe { sys::OH_NativeWindow_SetColorSpace(native_window, sdr_cs) };
        hilog_info(
            LOG_DOMAIN_DESKMATE,
            LOG_TAG,
            &format!(
                "surface colorSpace mode={mode} dr={dr} is10={} cs={sdr_cs} res={cs_res}",
                u8::from(is_10bit),
            ),
        );
    }

    fn apply_surface_color_space_on_leased_window(&self) {
        let wstate = self.window_mutex.lock().unwrap_or_else(|e| e.into_inner());
        if !wstate.leased_window.is_null() {
            self.apply_surface_color_space(wstate.leased_window);
        }
    }

    // -----------------------------------------------------------------------
    // OH_AVCodec C callbacks (enqueue-only, panic-isolated)
    // -----------------------------------------------------------------------

    unsafe extern "C" fn on_error(
        _codec: *mut sys::OH_AVCodec,
        error_code: i32,
        user_data: *mut c_void,
    ) {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            if user_data.is_null() {
                return;
            }
            let shared = &*user_data.cast::<SharedState>();
            shared.enqueue_event(
                Event {
                    kind: EventKind::Error,
                    index: 0,
                    buffer: 0,
                    code: error_code,
                    width: 0,
                    height: 0,
                    pixel_format: 0,
                    pts_us: 0,
                    ready_ns: 0,
                },
                false,
                false,
            );
        }));
    }

    unsafe extern "C" fn on_stream_changed(
        _codec: *mut sys::OH_AVCodec,
        format: *mut sys::OH_AVFormat,
        user_data: *mut c_void,
    ) {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            if user_data.is_null() || format.is_null() {
                return;
            }
            let shared = &*user_data.cast::<SharedState>();
            let mut width = 0i32;
            let mut height = 0i32;
            let mut pixel_format = 0i32;
            let _ = sys::OH_AVFormat_GetIntValue(format, sys::md_key_video_pic_width(), &mut width);
            let _ =
                sys::OH_AVFormat_GetIntValue(format, sys::md_key_video_pic_height(), &mut height);
            if width == 0 {
                let _ = sys::OH_AVFormat_GetIntValue(format, sys::md_key_width(), &mut width);
            }
            if height == 0 {
                let _ = sys::OH_AVFormat_GetIntValue(format, sys::md_key_height(), &mut height);
            }
            let _ =
                sys::OH_AVFormat_GetIntValue(format, sys::md_key_pixel_format(), &mut pixel_format);
            shared.enqueue_event(
                Event {
                    kind: EventKind::StreamChanged,
                    index: 0,
                    buffer: 0,
                    code: 0,
                    width,
                    height,
                    pixel_format,
                    pts_us: 0,
                    ready_ns: 0,
                },
                false,
                false,
            );
        }));
    }

    unsafe extern "C" fn on_need_input_buffer(
        _codec: *mut sys::OH_AVCodec,
        index: u32,
        buffer: *mut sys::OH_AVBuffer,
        user_data: *mut c_void,
    ) {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            if user_data.is_null() {
                return;
            }
            let shared = &*user_data.cast::<SharedState>();
            shared.enqueue_event(
                Event {
                    kind: EventKind::InputReady,
                    index,
                    buffer: buffer as usize,
                    code: 0,
                    width: 0,
                    height: 0,
                    pixel_format: 0,
                    pts_us: 0,
                    ready_ns: 0,
                },
                true,
                false,
            );
        }));
    }

    unsafe extern "C" fn on_new_output_buffer(
        _codec: *mut sys::OH_AVCodec,
        index: u32,
        buffer: *mut sys::OH_AVBuffer,
        user_data: *mut c_void,
    ) {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            if user_data.is_null() {
                return;
            }
            let shared = &*user_data.cast::<SharedState>();
            let ready_ns = SharedState::now_ns();
            let mut pts_us = 0i64;
            if !buffer.is_null() {
                let mut attr = sys::OH_AVCodecBufferAttr::default();
                if sys::OH_AVBuffer_GetBufferAttr(buffer, &mut attr) == AV_ERR_OK {
                    pts_us = attr.pts;
                }
            }
            shared.enqueue_event(
                Event {
                    kind: EventKind::OutputReady,
                    index,
                    buffer: 0,
                    code: 0,
                    width: 0,
                    height: 0,
                    pixel_format: 0,
                    pts_us,
                    ready_ns,
                },
                false,
                true,
            );
        }));
    }
}

#[inline]
const fn normalize_mode(mode: i32) -> i32 {
    if mode == 1 || mode == 2 {
        mode
    } else {
        0
    }
}

fn error_name(code: sys::OH_AVErrCode) -> &'static str {
    match code {
        AV_ERR_OK => "AV_ERR_OK",
        AV_ERR_NO_MEMORY => "AV_ERR_NO_MEMORY",
        AV_ERR_OPERATE_NOT_PERMIT => "AV_ERR_OPERATE_NOT_PERMIT",
        AV_ERR_INVALID_VAL => "AV_ERR_INVALID_VAL",
        AV_ERR_IO => "AV_ERR_IO",
        AV_ERR_TIMEOUT => "AV_ERR_TIMEOUT",
        AV_ERR_UNKNOWN => "AV_ERR_UNKNOWN",
        AV_ERR_SERVICE_DIED => "AV_ERR_SERVICE_DIED",
        AV_ERR_INVALID_STATE => "AV_ERR_INVALID_STATE",
        AV_ERR_UNSUPPORT => "AV_ERR_UNSUPPORT",
        AV_ERR_TRY_AGAIN_LATER => "AV_ERR_TRY_AGAIN_LATER",
        _ => "AV_ERR_OTHER",
    }
}

/// Convenience helper checking whether `ptr` is non-null C string and converting to lossy UTF-8.
#[allow(dead_code)]
fn _cstr_opt(ptr: *const c_char) -> Option<String> {
    if ptr.is_null() {
        None
    } else {
        Some(
            unsafe { CStr::from_ptr(ptr) }
                .to_string_lossy()
                .into_owned(),
        )
    }
}

#[cfg(all(test, not(target_env = "ohos")))]
mod tests {
    use super::*;

    fn make_event(kind: EventKind, index: u32, buffer: usize) -> Event {
        Event {
            kind,
            index,
            buffer,
            code: 0,
            width: 0,
            height: 0,
            pixel_format: 0,
            pts_us: index as i64 * 16_667,
            ready_ns: 0,
        }
    }

    fn alloc_mock_buffer(size: usize) -> usize {
        sys::mock::create_av_buffer(size) as usize
    }

    fn free_mock_buffer(handle: usize) {
        sys::mock::destroy_av_buffer(handle as *mut sys::OH_AVBuffer);
    }

    fn make_open_shared(codec: *mut sys::OH_AVCodec) -> Arc<SharedState> {
        Arc::new(SharedState {
            wake_fd: -1,
            open: AtomicBool::new(true),
            needs_recovery: AtomicBool::new(false),
            attached_window: AtomicUsize::new(0),
            color_mode: AtomicI32::new(0),
            dynamic_range_mode: AtomicI32::new(0),
            is_10bit: AtomicBool::new(false),
            codec_ptr: AtomicUsize::new(codec as usize),
            mutex: Mutex::new(DecoderInner::new()),
            control_cv: Condvar::new(),
        })
    }

    fn create_mock_codec() -> *mut sys::OH_AVCodec {
        let c_mime = CString::new("video/avc").unwrap();
        unsafe { sys::OH_VideoDecoder_CreateByMime(c_mime.as_ptr()) }
    }

    #[test]
    fn enqueue_event_overflow_requests_recovery_for_buffer_events() {
        let codec = create_mock_codec();
        let shared = make_open_shared(codec);

        for i in 0..MAX_EVENT_QUEUE_LEN {
            shared.enqueue_event(make_event(EventKind::InputReady, i as u32, 0), true, false);
        }
        assert!(!shared.needs_recovery.load(Ordering::Acquire));

        // Pushing one more InputReady evicts the oldest InputReady index and must flag recovery.
        shared.enqueue_event(
            make_event(EventKind::InputReady, MAX_EVENT_QUEUE_LEN as u32, 0),
            true,
            false,
        );
        assert!(shared.needs_recovery.load(Ordering::Acquire));

        // Verify OutputReady eviction also triggers recovery.
        shared.needs_recovery.store(false, Ordering::Release);
        {
            let mut inner = shared.mutex.lock().unwrap();
            inner.events.clear();
        }
        for i in 0..MAX_EVENT_QUEUE_LEN {
            shared.enqueue_event(make_event(EventKind::OutputReady, i as u32, 0), false, true);
        }
        assert!(!shared.needs_recovery.load(Ordering::Acquire));
        shared.enqueue_event(
            make_event(EventKind::OutputReady, MAX_EVENT_QUEUE_LEN as u32, 0),
            false,
            true,
        );
        assert!(shared.needs_recovery.load(Ordering::Acquire));

        unsafe {
            let _ = sys::OH_VideoDecoder_Destroy(codec);
        }
    }

    #[test]
    fn input_ready_overflow_requests_recovery() {
        let codec = create_mock_codec();
        let shared = make_open_shared(codec);
        let mut pacer = LanFramePacer::new();

        for i in 0..=MAX_INPUT_READY_LEN {
            shared.enqueue_event(make_event(EventKind::InputReady, i as u32, 0), true, false);
        }
        assert!(!shared.needs_recovery.load(Ordering::Acquire));

        shared.drain_events_and_pump(&mut pacer);
        assert!(
            shared.needs_recovery.load(Ordering::Acquire),
            "dropping an input_ready buffer index must request decoder recovery"
        );
        let inner = shared.mutex.lock().unwrap();
        assert_eq!(inner.input_ready.len(), MAX_INPUT_READY_LEN);
        assert!(inner.stats.stale_callbacks >= 1);

        drop(inner);
        unsafe {
            let _ = sys::OH_VideoDecoder_Destroy(codec);
        }
    }

    #[test]
    fn push_input_buffer_non_fatal_error_requests_recovery() {
        let codec = create_mock_codec();
        let shared = make_open_shared(codec);
        let buf = alloc_mock_buffer(1024);

        {
            let mut reg = sys::mock::registry().lock().unwrap();
            reg.decoders
                .get_mut(&(codec as usize))
                .unwrap()
                .fail_next_push_with = Some(AV_ERR_TRY_AGAIN_LATER);
        }

        let frame = PendingFrame {
            bytes: vec![0x00, 0x00, 0x00, 0x01, 0x65],
            pts_us: 1000,
            enqueued_ns: 1,
            keyframe: true,
            gop_gen: 1,
        };
        let ok = shared.push_one(codec, frame, 7, buf);
        assert!(!ok);
        assert!(
            shared.needs_recovery.load(Ordering::Acquire),
            "failed PushInputBuffer must immediately trigger recovery to prevent buffer pool leak"
        );
        {
            let inner = shared.mutex.lock().unwrap();
            assert_eq!(inner.stats.output_errors, 1);
            assert!(inner.stats.waiting_for_keyframe);
        }

        free_mock_buffer(buf);
        unsafe {
            let _ = sys::OH_VideoDecoder_Destroy(codec);
        }
    }

    #[test]
    fn set_buffer_attr_failure_requeues_input_buffer_slot() {
        let codec = create_mock_codec();
        let shared = make_open_shared(codec);
        let buf = alloc_mock_buffer(1024);
        {
            let mut reg = sys::mock::registry().lock().unwrap();
            reg.buffers.get_mut(&buf).unwrap().fail_next_set_attr_with = Some(AV_ERR_INVALID_VAL);
        }
        let frame = PendingFrame {
            bytes: vec![0x00, 0x00, 0x00, 0x01, 0x65],
            pts_us: 2000,
            enqueued_ns: 1,
            keyframe: true,
            gop_gen: 1,
        };
        assert!(!shared.push_one(codec, frame, 9, buf));
        {
            let inner = shared.mutex.lock().unwrap();
            assert_eq!(inner.input_ready.front().copied(), Some((9, buf)));
            assert_eq!(inner.stats.output_errors, 1);
            assert!(inner.stats.waiting_for_keyframe);
        }
        assert!(
            !shared.needs_recovery.load(Ordering::Acquire),
            "single non-fatal SetBufferAttr failure should requeue slot without premature recovery"
        );
        free_mock_buffer(buf);
        unsafe {
            let _ = sys::OH_VideoDecoder_Destroy(codec);
        }
    }

    #[test]
    fn flush_discards_stale_queued_input_and_output_events() {
        let codec = create_mock_codec();
        let shared = make_open_shared(codec);
        let buf = alloc_mock_buffer(1024);
        let mut pacer = LanFramePacer::new();

        {
            let mut inner = shared.mutex.lock().unwrap();
            inner
                .events
                .push_back(make_event(EventKind::InputReady, 3, buf));
            inner
                .events
                .push_back(make_event(EventKind::OutputReady, 4, 0));
            inner.queued.push_back(PendingFrame {
                bytes: vec![0x00, 0x00, 0x00, 0x01, 0x65],
                pts_us: 3000,
                enqueued_ns: 1,
                keyframe: true,
                gop_gen: 1,
            });
            inner.commands.push_back(ControlCommand::Flush);
        }

        shared.drain_events_and_pump(&mut pacer);

        {
            let reg = sys::mock::registry().lock().unwrap();
            let d = reg.decoders.get(&(codec as usize)).unwrap();
            assert_eq!(d.flushes, 1);
            assert!(
                d.pushed_inputs.is_empty(),
                "stale InputReady event must not be pushed after Flush"
            );
            assert!(
                d.rendered_outputs.is_empty(),
                "stale OutputReady event must not be rendered after Flush"
            );
        }
        {
            let inner = shared.mutex.lock().unwrap();
            assert!(inner.events.is_empty());
            assert!(inner.input_ready.is_empty());
            assert!(inner.stats.waiting_for_keyframe);
        }

        free_mock_buffer(buf);
        unsafe {
            let _ = sys::OH_VideoDecoder_Destroy(codec);
        }
    }
}
