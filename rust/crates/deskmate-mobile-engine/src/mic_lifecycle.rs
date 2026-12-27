//! HarmonyOS / Android microphone capture lifecycle state machine.
//!
//! 1:1 Rust port of `apps/harmonyos-client/entry/src/main/cpp/mic_capture_lifecycle.hpp`.

use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::{Arc, Mutex};

use deskmate_protocol::protocol::{
    AudioCodec, AudioFrame, MicControlCommand, MicControlMessage, K_AUDIO_FLAG_UPLINK_MIC,
    K_MIC_CONTROL_FLAG_ACK, K_MIC_CONTROL_FLAG_AEC_NS_ENABLED,
};

use crate::mic_pcm_ring::MicRealtimeState;

pub const DEFAULT_MIC_SAMPLE_RATE_HZ: u32 = 48_000;
pub const DEFAULT_MIC_CHANNELS: u8 = 1;
pub const MAX_CONTROL_OUTBOUND_QUEUE: usize = 16;
pub const MAX_UPLINK_PCM_QUEUE: usize = 8;

/// Callback invoked by a [`MicCapturerBackend`] when PCM samples are captured.
pub type PcmCallback = Arc<dyn Fn(&[u8], u32, u8) + Send + Sync + 'static>;

/// Minimal backend abstraction matching C++ `IMicCapturerBackend`.
pub trait MicCapturerBackend: Send {
    fn open(
        &mut self,
        sample_rate_hz: u32,
        channels: u8,
        aec_ns_enabled: bool,
        on_pcm: PcmCallback,
    ) -> bool;
    fn close(&mut self);
    fn set_muted(&mut self, muted: bool);
    fn aec_ns_enabled(&self) -> bool;
}

/// Shared state for microphone capture lifecycle.
pub struct MicCaptureState {
    pub capturer: Option<Box<dyn MicCapturerBackend>>,
    pub requested: bool,
    pub active: bool,
    pub muted: bool,
    pub aec_ns_enabled: bool,
    pub control_seq: u64,
    pub session_gen: u64,
    pub request_gen: u64,
    pub active_session_gen: u64,
    pub active_request_gen: u64,
    pub active_callback_token: u64,
    pub next_callback_token: u64,
    pub rt: Arc<MicRealtimeState>,
    pub uplink_queue: VecDeque<AudioFrame>,
    pub control_outbound_queue: VecDeque<MicControlMessage>,
}

impl Default for MicCaptureState {
    fn default() -> Self {
        Self::new()
    }
}

impl MicCaptureState {
    #[must_use]
    pub fn new() -> Self {
        Self {
            capturer: None,
            requested: false,
            active: false,
            muted: false,
            aec_ns_enabled: false,
            control_seq: 0,
            session_gen: 0,
            request_gen: 0,
            active_session_gen: 0,
            active_request_gen: 0,
            active_callback_token: 0,
            next_callback_token: 0,
            rt: Arc::new(MicRealtimeState::default()),
            uplink_queue: VecDeque::new(),
            control_outbound_queue: VecDeque::new(),
        }
    }
}

/// Thread-safe context owning the mutex-protected [`MicCaptureState`] and pending flags.
///
/// Using an `Arc<MicCaptureContext>` guarantees captured PCM callbacks remain
/// memory-safe even if a platform backend delivers a late callback after close.
#[derive(Default)]
pub struct MicCaptureContext {
    pub state: Mutex<MicCaptureState>,
    pub has_pending_uplink: AtomicBool,
    pub has_pending_control: AtomicBool,
}

impl MicCaptureContext {
    #[must_use]
    pub fn new() -> Arc<Self> {
        Arc::new(Self::default())
    }
}

/// Atomic status flags updated on host `DriverUnavailable` notification.
#[derive(Default)]
pub struct MicDriverStatusFlags {
    pub driver_unavailable: AtomicBool,
    pub host_ack: AtomicBool,
    pub vibe_standby: AtomicBool,
    rms_bits: AtomicU32,
}

impl MicDriverStatusFlags {
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    pub fn set_rms_level(&self, level: f32) {
        self.rms_bits.store(level.to_bits(), Ordering::Release);
    }

    #[must_use]
    pub fn rms_level(&self) -> f32 {
        f32::from_bits(self.rms_bits.load(Ordering::Acquire))
    }
}

/// Hooks supplied by the platform engine (or fake test harness).
pub struct MicCaptureHooks {
    pub is_session_ready: Arc<dyn Fn() -> bool + Send + Sync>,
    pub is_background: Arc<dyn Fn() -> bool + Send + Sync>,
    pub wake_worker: Arc<dyn Fn() + Send + Sync>,
    pub create_backend: Arc<dyn Fn() -> Option<Box<dyn MicCapturerBackend>> + Send + Sync>,
}

pub fn drain_mic_pcm_queue(
    state: &mut MicCaptureState,
    has_pending_uplink: &AtomicBool,
    background: bool,
) -> usize {
    if background
        || !state.rt.active.load(Ordering::Acquire)
        || state.rt.muted.load(Ordering::Acquire)
    {
        state.uplink_queue.clear();
        state.rt.ring.clear();
        has_pending_uplink.store(false, Ordering::Release);
        return 0;
    }
    let active_token = state.rt.callback_token.load(Ordering::Acquire);
    let mut drained = 0;
    while let Some(packet) = state.rt.ring.pop() {
        if packet.callback_token != active_token
            || packet.callback_token != state.active_callback_token
        {
            continue;
        }
        if state.uplink_queue.len() >= MAX_UPLINK_PCM_QUEUE {
            let _ = state.uplink_queue.pop_front();
        }
        state.uplink_queue.push_back(AudioFrame {
            codec: AudioCodec::PcmS16Le,
            channels: packet.channels,
            flags: K_AUDIO_FLAG_UPLINK_MIC,
            sample_rate_hz: packet.sample_rate_hz,
            data: packet.data[..packet.len].to_vec(),
        });
        drained += 1;
    }
    has_pending_uplink.store(!state.rt.ring.is_empty(), Ordering::Release);
    drained
}

/// Enqueues an outbound [`MicControlMessage`] while the state mutex is held,
/// dropping the oldest entry when the queue reaches [`MAX_CONTROL_OUTBOUND_QUEUE`].
pub fn enqueue_mic_control_message_locked(
    state: &mut MicCaptureState,
    has_pending_control: &AtomicBool,
    msg: MicControlMessage,
) {
    if state.control_outbound_queue.len() >= MAX_CONTROL_OUTBOUND_QUEUE {
        let _ = state.control_outbound_queue.pop_front();
    }
    state.control_outbound_queue.push_back(msg);
    has_pending_control.store(true, Ordering::Release);
}

/// Unified cleanup helper: invalidates all in-flight callbacks, clears active
/// state/generations/uplink queue and pending flag, optionally clears requested
/// state and notifies the host with `StatusReport(flags=0)`, and closes any
/// stale capturer outside the lock.
pub fn stop_and_cleanup_mic_capture(
    ctx: &MicCaptureContext,
    wake_worker: Option<&(dyn Fn() + Send + Sync)>,
    clear_requested_and_notify_stopped: bool,
) {
    let mut stale: Option<Box<dyn MicCapturerBackend>>;
    let mut should_wake = false;
    {
        let mut state = ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        stale = state.capturer.take();
        state.rt.deactivate();
        state.rt.ring.clear();
        state.active_callback_token = state.active_callback_token.wrapping_add(1);
        state.active = false;
        state.active_session_gen = 0;
        state.active_request_gen = 0;
        state.aec_ns_enabled = false;
        state.uplink_queue.clear();
        ctx.has_pending_uplink.store(false, Ordering::Release);
        if clear_requested_and_notify_stopped {
            state.requested = false;
            state.muted = false;
            state.request_gen = state.request_gen.wrapping_add(1);
            let stopped = MicControlMessage {
                command: MicControlCommand::StatusReport,
                flags: 0,
                sample_rate_hz: DEFAULT_MIC_SAMPLE_RATE_HZ,
                channels: DEFAULT_MIC_CHANNELS,
            };
            enqueue_mic_control_message_locked(&mut state, &ctx.has_pending_control, stopped);
            should_wake = true;
        }
    }
    if let Some(ref mut capturer) = stale {
        capturer.close();
    }
    drop(stale);
    if should_wake {
        if let Some(wake) = wake_worker {
            wake();
        }
    }
}

/// Reuses an already-running capturer for the current session without changing
/// the captured generation tuple `(callback_token, session_gen, request_gen)`.
pub fn reuse_active_mic_capture_locked(
    state: &mut MicCaptureState,
    has_pending_uplink: &AtomicBool,
    muted: bool,
) -> bool {
    let can_reuse = state.active
        && state.capturer.is_some()
        && state.active_session_gen == state.session_gen
        && state.active_request_gen != 0
        && state.active_request_gen == state.request_gen;
    if !can_reuse {
        return false;
    }
    state.requested = true;
    state.muted = muted;
    state.rt.muted.store(muted, Ordering::Release);
    if let Some(ref mut capturer) = state.capturer {
        capturer.set_muted(muted);
    }
    state.control_seq = state.control_seq.wrapping_add(1);
    if muted {
        state.rt.ring.clear();
        state.uplink_queue.clear();
        has_pending_uplink.store(false, Ordering::Release);
    }
    true
}

/// Detaches an inconsistent/stale active capturer under mutex so the caller can
/// close it outside the lock before starting a fresh request generation.
pub fn detach_invalid_active_capturer_locked(
    state: &mut MicCaptureState,
) -> Option<Box<dyn MicCapturerBackend>> {
    if state.active || state.capturer.is_some() {
        let stale = state.capturer.take();
        state.rt.deactivate();
        state.rt.ring.clear();
        state.active_callback_token = state.active_callback_token.wrapping_add(1);
        state.active = false;
        state.active_session_gen = 0;
        state.active_request_gen = 0;
        state.aec_ns_enabled = false;
        stale
    } else {
        None
    }
}

/// Applies host `StatusReport(K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE)` under mutex:
/// latches `driver_unavailable`, clears standby/ack/rms/requested, mutes locally,
/// bumps `request_gen`/`control_seq`, and drops queued uplink PCM.
///
/// Call [`stop_and_cleanup_mic_capture`] with `clear_requested_and_notify_stopped = false`
/// afterward to close the local capturer without clearing `driver_unavailable`.
pub fn handle_mic_driver_unavailable_locked(
    state: &mut MicCaptureState,
    has_pending_uplink: &AtomicBool,
    flags: &MicDriverStatusFlags,
) {
    flags.driver_unavailable.store(true, Ordering::Release);
    flags.host_ack.store(false, Ordering::Release);
    flags.vibe_standby.store(false, Ordering::Release);
    flags.set_rms_level(0.0);
    state.rt.deactivate();
    state.rt.ring.clear();
    state.requested = false;
    state.muted = true;
    state.request_gen = state.request_gen.wrapping_add(1);
    state.control_seq = state.control_seq.wrapping_add(1);
    state.uplink_queue.clear();
    has_pending_uplink.store(false, Ordering::Release);
}

/// Starts microphone capture with unified cleanup on failure or concurrent stop.
pub fn start_mic_capture_with_cleanup(
    ctx: &Arc<MicCaptureContext>,
    hooks: &MicCaptureHooks,
    expected_session_gen: u64,
    expected_request_gen: u64,
) -> bool {
    let target_session_gen: u64;
    let target_request_gen: u64;
    let target_aec_ns_enabled: bool;
    let rt: Arc<MicRealtimeState>;
    let mut callback_token: u64;
    {
        let mut state = ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        if !(hooks.is_session_ready)() || (hooks.is_background)() || !state.requested {
            return false;
        }
        if expected_session_gen != 0 && expected_session_gen != state.session_gen {
            return false;
        }
        if expected_request_gen != 0 && expected_request_gen != state.request_gen {
            return false;
        }
        target_session_gen = state.session_gen;
        target_request_gen = state.request_gen;
        target_aec_ns_enabled = state.aec_ns_enabled;
        rt = Arc::clone(&state.rt);
        rt.deactivate();
        rt.ring.clear();
        state.next_callback_token = state.next_callback_token.wrapping_add(1);
        callback_token = state.next_callback_token;
        if callback_token == 0 {
            state.next_callback_token = state.next_callback_token.wrapping_add(1);
            callback_token = state.next_callback_token;
        }
    }

    let Some(mut capturer) = (hooks.create_backend)() else {
        stop_and_cleanup_mic_capture(ctx, Some(hooks.wake_worker.as_ref()), true);
        return false;
    };

    let ctx_cb = Arc::clone(ctx);
    let rt_cb = Arc::clone(&rt);
    let wake_cb = Arc::clone(&hooks.wake_worker);
    let on_pcm: PcmCallback =
        Arc::new(move |pcm_data: &[u8], sample_rate_hz: u32, channels: u8| {
            if pcm_data.is_empty() {
                return;
            }
            if !rt_cb.active.load(Ordering::Acquire)
                || rt_cb.muted.load(Ordering::Acquire)
                || rt_cb.callback_token.load(Ordering::Acquire) != callback_token
            {
                return;
            }
            let pushed = rt_cb
                .ring
                .push(pcm_data, sample_rate_hz, channels, callback_token);
            if pushed > 0 {
                ctx_cb.has_pending_uplink.store(true, Ordering::Release);
                wake_cb();
            }
        });

    let opened = capturer.open(
        DEFAULT_MIC_SAMPLE_RATE_HZ,
        DEFAULT_MIC_CHANNELS,
        target_aec_ns_enabled,
        on_pcm,
    );
    if !opened {
        capturer.close();
        drop(capturer);
        stop_and_cleanup_mic_capture(ctx, Some(hooks.wake_worker.as_ref()), true);
        return false;
    }

    let prev: Option<Box<dyn MicCapturerBackend>>;
    let still_valid: bool;
    {
        let mut state = ctx.state.lock().unwrap_or_else(|e| e.into_inner());
        still_valid = (hooks.is_session_ready)()
            && !(hooks.is_background)()
            && state.requested
            && state.session_gen == target_session_gen
            && state.request_gen == target_request_gen;
        if still_valid {
            prev = state.capturer.take();
            let muted_now = state.muted;
            capturer.set_muted(muted_now);
            let aec_ns = capturer.aec_ns_enabled();
            state.aec_ns_enabled = aec_ns;
            state.capturer = Some(capturer);
            state.active = true;
            state.active_callback_token = callback_token;
            state.active_session_gen = target_session_gen;
            state.active_request_gen = target_request_gen;
            state.rt.ring.clear();
            state.uplink_queue.clear();
            state.rt.activate(callback_token, muted_now);
            ctx.has_pending_uplink.store(false, Ordering::Release);
            let status = MicControlMessage {
                command: if muted_now {
                    MicControlCommand::Mute
                } else {
                    MicControlCommand::StatusReport
                },
                flags: K_MIC_CONTROL_FLAG_ACK
                    | if aec_ns {
                        K_MIC_CONTROL_FLAG_AEC_NS_ENABLED
                    } else {
                        0
                    },
                sample_rate_hz: DEFAULT_MIC_SAMPLE_RATE_HZ,
                channels: DEFAULT_MIC_CHANNELS,
            };
            enqueue_mic_control_message_locked(&mut state, &ctx.has_pending_control, status);
        } else {
            // Close outside the lock below.
            let mut failed = capturer;
            drop(state);
            failed.close();
            drop(failed);
            stop_and_cleanup_mic_capture(ctx, Some(hooks.wake_worker.as_ref()), true);
            return false;
        }
    }

    if let Some(mut old) = prev {
        old.close();
    }
    if still_valid {
        (hooks.wake_worker)();
    }
    still_valid
}
