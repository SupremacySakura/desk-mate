//! Low-latency HarmonyOS `OHAudio` microphone capturer.
//!
//! Mirror of `apps/harmonyos-client/entry/src/main/cpp/mic_capturer.{hpp,cpp}`.
//!
//! Real-time safety contract:
//! - Inside `on_read_data`, `on_interrupt_event`, and `on_error`:
//!   - zero heap allocations (accumulator buffer is pre-allocated during `open()`),
//!   - zero mutex/lock acquisitions,
//!   - wrapped in `std::panic::catch_unwind` so panics never unwind across FFI.

use std::ffi::c_void;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::Arc;

use crate::sys::{
    self, hilog_error, hilog_info, AUDIOSTREAM_ENCODING_TYPE_RAW, AUDIOSTREAM_INTERRUPT_HINT_PAUSE,
    AUDIOSTREAM_INTERRUPT_HINT_STOP, AUDIOSTREAM_LATENCY_MODE_FAST, AUDIOSTREAM_SAMPLE_S16LE,
    AUDIOSTREAM_SOURCE_TYPE_MIC, AUDIOSTREAM_SOURCE_TYPE_VOICE_COMMUNICATION, AUDIOSTREAM_SUCCESS,
    AUDIOSTREAM_TYPE_CAPTURER, LOG_DOMAIN_DESKMATE,
};

const LOG_TAG: &str = "DeskMateMic";

/// Maximum chunk size matching protocol payload headroom (3840 bytes).
const MAX_MIC_CHUNK_BYTES: usize = 3840;

/// Callback invoked from the real-time capturer thread with fixed 20 ms S16LE PCM chunks.
/// Implementations MUST be real-time safe (no blocking locks, no unbounded allocations).
pub type PcmCallback = Box<dyn FnMut(&[u8], u32, u8) + Send + 'static>;

struct CapturerCallbackCtx {
    callback: PcmCallback,
    sample_rate_hz: u32,
    channels: u8,
    chunk_bytes: usize,
    muted: Arc<AtomicBool>,
    reset_accum: Arc<AtomicBool>,
    rms_level_bits: Arc<AtomicU32>,
    rms_sink: Option<Arc<AtomicU32>>,
    needs_reopen: Arc<AtomicBool>,
    /// Pre-allocated with capacity `chunk_bytes * 2` inside `open()`.
    /// `on_read_data` never grows this buffer.
    accum: Vec<u8>,
}

impl CapturerCallbackCtx {
    #[inline]
    fn store_rms_level(&self, level: f32) {
        let clamped = if level.is_finite() {
            level.clamp(0.0, 1.0)
        } else {
            0.0
        };
        let bits = clamped.to_bits();
        self.rms_level_bits.store(bits, Ordering::Release);
        if let Some(sink) = self.rms_sink.as_ref() {
            sink.store(bits, Ordering::Release);
        }
    }

    #[inline]
    fn push_accum_no_alloc(&mut self, bytes: &[u8]) {
        let free = self.accum.capacity().saturating_sub(self.accum.len());
        let take = bytes.len().min(free);
        if take > 0 {
            self.accum.extend_from_slice(&bytes[..take]);
        }
    }
}

struct ActiveCapturer {
    capturer: *mut sys::OH_AudioCapturer,
    ctx_ptr: *mut CapturerCallbackCtx,
}

impl ActiveCapturer {
    fn teardown(&mut self) {
        if !self.capturer.is_null() {
            // SAFETY: stop + release ensures no callback runs after this returns.
            unsafe {
                let _ = sys::OH_AudioCapturer_Stop(self.capturer);
                let _ = sys::OH_AudioCapturer_Release(self.capturer);
            }
            self.capturer = ptr::null_mut();
        }
        if !self.ctx_ptr.is_null() {
            // SAFETY: callback stopped; reclaim owned context.
            unsafe {
                drop(Box::from_raw(self.ctx_ptr));
            }
            self.ctx_ptr = ptr::null_mut();
        }
    }
}

impl Drop for ActiveCapturer {
    fn drop(&mut self) {
        self.teardown();
    }
}

// SAFETY: `ActiveCapturer` owns `capturer` and `ctx_ptr`, synchronizing teardown via Stop+Release.
unsafe impl Send for ActiveCapturer {}

/// Low-latency microphone capturer wrapping `OH_AudioCapturer`.
pub struct MicCapturer {
    active: Option<ActiveCapturer>,
    sample_rate_hz: u32,
    channels: u8,
    chunk_bytes: usize,
    aec_ns_enabled: bool,
    muted: Arc<AtomicBool>,
    reset_accum: Arc<AtomicBool>,
    rms_level_bits: Arc<AtomicU32>,
    rms_sink: Option<Arc<AtomicU32>>,
    needs_reopen: Arc<AtomicBool>,
}

impl Default for MicCapturer {
    fn default() -> Self {
        Self::new()
    }
}

impl Drop for MicCapturer {
    fn drop(&mut self) {
        self.close();
    }
}

impl MicCapturer {
    #[must_use]
    pub fn new() -> Self {
        Self {
            active: None,
            sample_rate_hz: 48_000,
            channels: 1,
            chunk_bytes: 1920,
            aec_ns_enabled: false,
            muted: Arc::new(AtomicBool::new(false)),
            reset_accum: Arc::new(AtomicBool::new(false)),
            rms_level_bits: Arc::new(AtomicU32::new(0.0f32.to_bits())),
            rms_sink: None,
            needs_reopen: Arc::new(AtomicBool::new(false)),
        }
    }

    /// Configures an external atomic RMS level sink (storing `f32::to_bits()`).
    /// Takes effect on the next `open()` call (avoids data race with an active callback).
    pub fn set_rms_sink(&mut self, sink: Option<Arc<AtomicU32>>) {
        self.rms_sink = sink;
    }

    pub fn open(
        &mut self,
        sample_rate_hz: u32,
        channels: u8,
        aec_ns_enabled: bool,
        callback: PcmCallback,
    ) -> bool {
        if sample_rate_hz == 0 || channels == 0 {
            return false;
        }
        let was_muted = self.muted.load(Ordering::Acquire);
        self.close();
        self.muted.store(was_muted, Ordering::Release);

        let mut builder: *mut sys::OH_AudioStreamBuilder = ptr::null_mut();
        // SAFETY: valid out pointer passed to `OH_AudioStreamBuilder_Create`.
        let create_res =
            unsafe { sys::OH_AudioStreamBuilder_Create(&mut builder, AUDIOSTREAM_TYPE_CAPTURER) };
        if create_res != AUDIOSTREAM_SUCCESS || builder.is_null() {
            hilog_error(
                LOG_DOMAIN_DESKMATE,
                LOG_TAG,
                &format!("OH_AudioStreamBuilder_Create(CAPTURER) failed: {create_res}"),
            );
            return false;
        }

        let source_type = if aec_ns_enabled {
            AUDIOSTREAM_SOURCE_TYPE_VOICE_COMMUNICATION
        } else {
            AUDIOSTREAM_SOURCE_TYPE_MIC
        };

        // SAFETY: `builder` is valid until `OH_AudioStreamBuilder_Destroy` below.
        let src_res = unsafe {
            let _ = sys::OH_AudioStreamBuilder_SetSamplingRate(builder, sample_rate_hz as i32);
            let _ = sys::OH_AudioStreamBuilder_SetChannelCount(builder, i32::from(channels));
            let _ = sys::OH_AudioStreamBuilder_SetSampleFormat(builder, AUDIOSTREAM_SAMPLE_S16LE);
            let _ =
                sys::OH_AudioStreamBuilder_SetEncodingType(builder, AUDIOSTREAM_ENCODING_TYPE_RAW);
            let res = sys::OH_AudioStreamBuilder_SetCapturerInfo(builder, source_type);
            let _ =
                sys::OH_AudioStreamBuilder_SetLatencyMode(builder, AUDIOSTREAM_LATENCY_MODE_FAST);
            res
        };
        let effective_aec_ns = aec_ns_enabled && src_res == AUDIOSTREAM_SUCCESS;

        // 20 ms chunks: 48000 Hz * 1 ch * 2 bytes * 0.02s = 1920 bytes (fits within 4096 B payload).
        let frame_bytes = usize::from(channels) * std::mem::size_of::<i16>();
        let mut chunk_bytes = ((sample_rate_hz as usize) / 50 * frame_bytes).max(frame_bytes);
        if chunk_bytes > MAX_MIC_CHUNK_BYTES {
            chunk_bytes = MAX_MIC_CHUNK_BYTES - (MAX_MIC_CHUNK_BYTES % frame_bytes);
        }

        self.reset_accum.store(false, Ordering::Release);
        self.needs_reopen.store(false, Ordering::Release);
        self.store_rms_level(0.0);

        let ctx_ptr = Box::into_raw(Box::new(CapturerCallbackCtx {
            callback,
            sample_rate_hz,
            channels,
            chunk_bytes,
            muted: Arc::clone(&self.muted),
            reset_accum: Arc::clone(&self.reset_accum),
            rms_level_bits: Arc::clone(&self.rms_level_bits),
            rms_sink: self.rms_sink.clone(),
            needs_reopen: Arc::clone(&self.needs_reopen),
            accum: Vec::with_capacity(chunk_bytes * 2),
        }));

        let callbacks = sys::OH_AudioCapturer_Callbacks {
            OH_AudioCapturer_OnReadData: Some(Self::on_read_data),
            OH_AudioCapturer_OnStreamEvent: None,
            OH_AudioCapturer_OnInterruptEvent: Some(Self::on_interrupt_event),
            OH_AudioCapturer_OnError: Some(Self::on_error),
        };

        let mut capturer: *mut sys::OH_AudioCapturer = ptr::null_mut();
        // SAFETY: `builder` and `ctx_ptr` are valid; builder is destroyed immediately after generate.
        let gen_res = unsafe {
            let _ = sys::OH_AudioStreamBuilder_SetCapturerCallback(
                builder,
                callbacks,
                ctx_ptr.cast::<c_void>(),
            );
            let res = sys::OH_AudioStreamBuilder_GenerateCapturer(builder, &mut capturer);
            let _ = sys::OH_AudioStreamBuilder_Destroy(builder);
            res
        };
        if gen_res != AUDIOSTREAM_SUCCESS || capturer.is_null() {
            hilog_error(
                LOG_DOMAIN_DESKMATE,
                LOG_TAG,
                &format!("OH_AudioStreamBuilder_GenerateCapturer failed: {gen_res}"),
            );
            // SAFETY: generate failed, so no callback holds `ctx_ptr`.
            unsafe {
                drop(Box::from_raw(ctx_ptr));
            }
            return false;
        }

        // SAFETY: `capturer` is valid.
        let start_res = unsafe { sys::OH_AudioCapturer_Start(capturer) };
        if start_res != AUDIOSTREAM_SUCCESS {
            hilog_error(
                LOG_DOMAIN_DESKMATE,
                LOG_TAG,
                &format!("OH_AudioCapturer_Start failed: {start_res}"),
            );
            unsafe {
                let _ = sys::OH_AudioCapturer_Release(capturer);
                drop(Box::from_raw(ctx_ptr));
            }
            return false;
        }

        self.active = Some(ActiveCapturer { capturer, ctx_ptr });
        self.sample_rate_hz = sample_rate_hz;
        self.channels = channels;
        self.chunk_bytes = chunk_bytes;
        self.aec_ns_enabled = effective_aec_ns;

        hilog_info(
            LOG_DOMAIN_DESKMATE,
            LOG_TAG,
            &format!(
                "OHAudio capturer started {sample_rate_hz}Hz {channels}ch aec={}",
                u8::from(effective_aec_ns),
            ),
        );
        true
    }

    pub fn close(&mut self) {
        if let Some(mut active) = self.active.take() {
            active.teardown();
        }
        self.aec_ns_enabled = false;
        self.muted.store(false, Ordering::Release);
        self.reset_accum.store(false, Ordering::Release);
        self.needs_reopen.store(false, Ordering::Release);
        self.store_rms_level(0.0);
    }

    #[must_use]
    pub fn needs_reopen(&self) -> bool {
        self.needs_reopen.load(Ordering::Acquire)
    }

    pub fn set_muted(&self, muted: bool) {
        self.muted.store(muted, Ordering::Release);
        if muted {
            self.store_rms_level(0.0);
        }
    }

    #[must_use]
    pub fn is_muted(&self) -> bool {
        self.muted.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn rms_level(&self) -> f32 {
        f32::from_bits(self.rms_level_bits.load(Ordering::Acquire))
    }

    #[must_use]
    pub fn is_open(&self) -> bool {
        self.active.is_some()
    }

    #[must_use]
    pub const fn aec_ns_enabled(&self) -> bool {
        self.aec_ns_enabled
    }

    #[must_use]
    pub const fn sample_rate_hz(&self) -> u32 {
        self.sample_rate_hz
    }

    #[must_use]
    pub const fn channels(&self) -> u8 {
        self.channels
    }

    #[must_use]
    pub const fn chunk_bytes(&self) -> usize {
        self.chunk_bytes
    }

    fn store_rms_level(&self, level: f32) {
        let clamped = if level.is_finite() {
            level.clamp(0.0, 1.0)
        } else {
            0.0
        };
        let bits = clamped.to_bits();
        self.rms_level_bits.store(bits, Ordering::Release);
        if let Some(sink) = self.rms_sink.as_ref() {
            sink.store(bits, Ordering::Release);
        }
    }

    // -----------------------------------------------------------------------
    // OHAudio C callbacks (zero heap allocation, lock-free, panic-isolated)
    // -----------------------------------------------------------------------

    unsafe extern "C" fn on_read_data(
        _capturer: *mut sys::OH_AudioCapturer,
        user_data: *mut c_void,
        buffer: *mut c_void,
        length: i32,
    ) -> i32 {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            if buffer.is_null() || length <= 0 || user_data.is_null() {
                return;
            }
            let ctx = &mut *user_data.cast::<CapturerCallbackCtx>();
            if ctx.reset_accum.swap(false, Ordering::AcqRel) {
                ctx.accum.clear();
            }
            if ctx.muted.load(Ordering::Acquire) {
                ctx.accum.clear();
                ctx.store_rms_level(0.0);
                return;
            }

            let bytes = std::slice::from_raw_parts(buffer.cast::<u8>(), length as usize);
            let sample_count = bytes.len() / 2;
            if sample_count > 0 {
                let mut sum_sq = 0.0f64;
                for i in 0..sample_count {
                    let s = i16::from_le_bytes([bytes[i * 2], bytes[i * 2 + 1]]);
                    let norm = f64::from(s) / 32768.0;
                    sum_sq += norm * norm;
                }
                let rms = (sum_sq / sample_count as f64).sqrt() as f32;
                // Scale gently so conversational speech fills ~0.35..0.90 on the UI meter.
                ctx.store_rms_level((rms * 3.2).clamp(0.0, 1.0));
            }

            let mut offset = 0usize;
            if !ctx.accum.is_empty() {
                let need = ctx.chunk_bytes.saturating_sub(ctx.accum.len());
                let take = need.min(bytes.len());
                ctx.push_accum_no_alloc(&bytes[..take]);
                offset += take;
                if ctx.accum.len() == ctx.chunk_bytes {
                    (ctx.callback)(&ctx.accum, ctx.sample_rate_hz, ctx.channels);
                    ctx.accum.clear();
                }
            }

            while bytes.len().saturating_sub(offset) >= ctx.chunk_bytes {
                let end = offset + ctx.chunk_bytes;
                (ctx.callback)(&bytes[offset..end], ctx.sample_rate_hz, ctx.channels);
                offset = end;
            }

            if offset < bytes.len() {
                ctx.push_accum_no_alloc(&bytes[offset..]);
            }
        }));
        0
    }

    unsafe extern "C" fn on_interrupt_event(
        _capturer: *mut sys::OH_AudioCapturer,
        user_data: *mut c_void,
        _force_type: sys::OH_AudioInterrupt_ForceType,
        hint: sys::OH_AudioInterrupt_Hint,
    ) -> i32 {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            if user_data.is_null() {
                return;
            }
            let ctx = &*user_data.cast::<CapturerCallbackCtx>();
            if hint == AUDIOSTREAM_INTERRUPT_HINT_PAUSE || hint == AUDIOSTREAM_INTERRUPT_HINT_STOP {
                ctx.reset_accum.store(true, Ordering::Release);
                ctx.needs_reopen.store(true, Ordering::Release);
            }
        }));
        0
    }

    unsafe extern "C" fn on_error(
        _capturer: *mut sys::OH_AudioCapturer,
        user_data: *mut c_void,
        _error: sys::OH_AudioStream_Result,
    ) -> i32 {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            if !user_data.is_null() {
                (*user_data.cast::<CapturerCallbackCtx>())
                    .needs_reopen
                    .store(true, Ordering::Release);
            }
        }));
        0
    }
}

impl deskmate_mobile_engine::mic_abi::NativeMicCapturer for MicCapturer {
    fn open_mic(
        &mut self,
        sample_rate_hz: u32,
        channels: u8,
        aec_ns_enabled: bool,
        callback: deskmate_mobile_engine::PcmCallback,
    ) -> bool {
        self.open(
            sample_rate_hz,
            channels,
            aec_ns_enabled,
            Box::new(move |pcm, rate, ch| callback(pcm, rate, ch)),
        )
    }

    fn close_mic(&mut self) {
        self.close();
    }

    fn set_muted(&self, muted: bool) {
        MicCapturer::set_muted(self, muted);
    }

    fn state(&self) -> deskmate_mobile_engine::mic_abi::MicState {
        deskmate_mobile_engine::mic_abi::MicState {
            sample_rate_hz: self.sample_rate_hz(),
            channels: self.channels(),
            open: self.is_open(),
            aec_ns_enabled: self.aec_ns_enabled(),
            muted: self.is_muted(),
            needs_reopen: self.needs_reopen(),
            rms_level: self.rms_level(),
        }
    }
}

static MIC_API: deskmate_mobile_engine::mic_abi::MicApi =
    deskmate_mobile_engine::mic_abi::MicApi::for_backend::<MicCapturer>();

#[no_mangle]
pub extern "C" fn dm_ohos_mic_v1() -> *const deskmate_mobile_engine::mic_abi::MicApi {
    &MIC_API
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn open_preserves_muted_state_across_reopen() {
        let mut capturer = MicCapturer::new();
        assert!(capturer.open(48_000, 1, false, Box::new(|_, _, _| {})));
        capturer.set_muted(true);
        assert!(capturer.is_muted());

        // Reopen (e.g., toggling AEC/NS) must keep muted == true.
        assert!(capturer.open(48_000, 1, true, Box::new(|_, _, _| {})));
        assert!(capturer.is_muted());
        assert!(capturer.aec_ns_enabled());

        // Explicit close resets mute state.
        capturer.close();
        assert!(!capturer.is_muted());
    }

    #[test]
    fn on_error_sets_needs_reopen_and_open_close_reset_it() {
        use deskmate_mobile_engine::mic_abi::NativeMicCapturer;

        let mut capturer = MicCapturer::new();
        assert!(capturer.open(48_000, 1, false, Box::new(|_, _, _| {})));
        assert!(!capturer.state().needs_reopen);

        let ctx_ptr = capturer.active.as_ref().expect("active capturer").ctx_ptr;
        unsafe {
            assert_eq!(
                MicCapturer::on_error(ptr::null_mut(), ctx_ptr.cast(), -1),
                0
            );
        }
        assert!(capturer.state().needs_reopen);

        // Reopen must clear needs_reopen.
        assert!(capturer.open(48_000, 1, false, Box::new(|_, _, _| {})));
        assert!(!capturer.state().needs_reopen);

        // Close must also clear needs_reopen.
        let ctx_ptr = capturer.active.as_ref().expect("active capturer").ctx_ptr;
        unsafe {
            assert_eq!(
                MicCapturer::on_error(ptr::null_mut(), ctx_ptr.cast(), -1),
                0
            );
        }
        assert!(capturer.state().needs_reopen);
        capturer.close();
        assert!(!capturer.state().needs_reopen);
    }
}
