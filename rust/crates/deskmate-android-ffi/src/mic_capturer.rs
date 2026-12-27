use std::ffi::c_void;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::Arc;

use deskmate_mobile_engine::{PcmCallback, MIC_PCM_MAX_BYTES};

use crate::sys::{
    self, AAUDIO_CALLBACK_RESULT_CONTINUE, AAUDIO_CALLBACK_RESULT_STOP, AAUDIO_DIRECTION_INPUT,
    AAUDIO_FORMAT_PCM_I16, AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION, AAUDIO_OK,
    AAUDIO_PERFORMANCE_MODE_LOW_LATENCY, AAUDIO_SHARING_MODE_SHARED,
};

struct CapturerCallbackContext {
    callback: PcmCallback,
    sample_rate_hz: u32,
    channels: u8,
    chunk_bytes: usize,
    muted: Arc<AtomicBool>,
    reset_accum: Arc<AtomicBool>,
    rms_level_bits: Arc<AtomicU32>,
    rms_sink: Option<Arc<AtomicU32>>,
    needs_reopen: Arc<AtomicBool>,
    accum: Vec<u8>,
}

impl CapturerCallbackContext {
    fn store_rms_level(&self, level: f32) {
        let level = if level.is_finite() {
            level.clamp(0.0, 1.0)
        } else {
            0.0
        };
        let bits = level.to_bits();
        self.rms_level_bits.store(bits, Ordering::Release);
        if let Some(sink) = self.rms_sink.as_ref() {
            sink.store(bits, Ordering::Release);
        }
    }
}

struct ActiveCapturer {
    stream: *mut sys::AAudioStream,
    context: *mut CapturerCallbackContext,
}

impl ActiveCapturer {
    fn teardown(&mut self) {
        if !self.stream.is_null() {
            unsafe {
                let _ = sys::AAudioStream_requestStop(self.stream);
                let _ = sys::AAudioStream_close(self.stream);
            }
            self.stream = ptr::null_mut();
        }
        if !self.context.is_null() {
            unsafe {
                drop(Box::from_raw(self.context));
            }
            self.context = ptr::null_mut();
        }
    }
}

impl Drop for ActiveCapturer {
    fn drop(&mut self) {
        self.teardown();
    }
}

unsafe impl Send for ActiveCapturer {}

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
            chunk_bytes: 1_920,
            aec_ns_enabled: false,
            muted: Arc::new(AtomicBool::new(false)),
            reset_accum: Arc::new(AtomicBool::new(false)),
            rms_level_bits: Arc::new(AtomicU32::new(0.0f32.to_bits())),
            rms_sink: None,
            needs_reopen: Arc::new(AtomicBool::new(false)),
        }
    }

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
        if sample_rate_hz == 0 || channels == 0 || channels > 8 {
            return false;
        }
        let was_muted = self.muted.load(Ordering::Acquire);
        self.close();
        self.muted.store(was_muted, Ordering::Release);
        self.needs_reopen.store(false, Ordering::Release);
        self.reset_accum.store(false, Ordering::Release);
        self.store_rms_level(0.0);

        let frame_bytes = usize::from(channels) * std::mem::size_of::<i16>();
        let frames_per_chunk = (sample_rate_hz as usize / 50).max(1);
        let mut chunk_bytes = frames_per_chunk.saturating_mul(frame_bytes);
        if chunk_bytes > MIC_PCM_MAX_BYTES {
            chunk_bytes = MIC_PCM_MAX_BYTES - MIC_PCM_MAX_BYTES % frame_bytes;
        }
        let context = Box::new(CapturerCallbackContext {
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
        });
        let context = Box::into_raw(context);

        let mut builder = ptr::null_mut();
        let create_result = unsafe { sys::AAudio_createStreamBuilder(&mut builder) };
        if create_result != AAUDIO_OK || builder.is_null() {
            unsafe {
                drop(Box::from_raw(context));
            }
            return false;
        }
        let mut stream = ptr::null_mut();
        let open_result = unsafe {
            sys::AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_INPUT);
            sys::AAudioStreamBuilder_setSampleRate(builder, sample_rate_hz as i32);
            sys::AAudioStreamBuilder_setChannelCount(builder, i32::from(channels));
            sys::AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
            sys::AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
            sys::AAudioStreamBuilder_setPerformanceMode(
                builder,
                AAUDIO_PERFORMANCE_MODE_LOW_LATENCY,
            );
            if aec_ns_enabled {
                sys::AAudioStreamBuilder_setInputPreset(
                    builder,
                    AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION,
                );
            }
            sys::AAudioStreamBuilder_setDataCallback(
                builder,
                Some(Self::on_read_data),
                context.cast::<c_void>(),
            );
            sys::AAudioStreamBuilder_setErrorCallback(
                builder,
                Some(Self::on_error),
                context.cast::<c_void>(),
            );
            let result = sys::AAudioStreamBuilder_openStream(builder, &mut stream);
            let _ = sys::AAudioStreamBuilder_delete(builder);
            result
        };
        if open_result != AAUDIO_OK || stream.is_null() {
            unsafe {
                drop(Box::from_raw(context));
            }
            return false;
        }
        let start_result = unsafe { sys::AAudioStream_requestStart(stream) };
        if start_result != AAUDIO_OK {
            unsafe {
                let _ = sys::AAudioStream_close(stream);
                drop(Box::from_raw(context));
            }
            return false;
        }
        self.active = Some(ActiveCapturer { stream, context });
        self.sample_rate_hz = sample_rate_hz;
        self.channels = channels;
        self.chunk_bytes = chunk_bytes;
        self.aec_ns_enabled = aec_ns_enabled;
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
    pub fn needs_reopen(&self) -> bool {
        self.needs_reopen.load(Ordering::Acquire)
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
        let bits = level.clamp(0.0, 1.0).to_bits();
        self.rms_level_bits.store(bits, Ordering::Release);
        if let Some(sink) = self.rms_sink.as_ref() {
            sink.store(bits, Ordering::Release);
        }
    }

    unsafe extern "C" fn on_read_data(
        _stream: *mut sys::AAudioStream,
        user_data: *mut c_void,
        audio_data: *mut c_void,
        num_frames: i32,
    ) -> i32 {
        catch_unwind(AssertUnwindSafe(|| {
            if user_data.is_null() || audio_data.is_null() || num_frames <= 0 {
                return AAUDIO_CALLBACK_RESULT_CONTINUE;
            }
            let context = &mut *user_data.cast::<CapturerCallbackContext>();
            if context.reset_accum.swap(false, Ordering::AcqRel) {
                context.accum.clear();
            }
            if context.muted.load(Ordering::Acquire) {
                context.accum.clear();
                context.store_rms_level(0.0);
                return AAUDIO_CALLBACK_RESULT_CONTINUE;
            }
            let byte_len = num_frames as usize * usize::from(context.channels) * 2;
            let bytes = std::slice::from_raw_parts(audio_data.cast::<u8>(), byte_len);
            let sample_count = bytes.len() / 2;
            if sample_count > 0 {
                let mut sum_squares = 0.0f64;
                for sample in bytes.as_chunks::<2>().0 {
                    let value = i16::from_le_bytes(*sample);
                    let normalized = f64::from(value) / 32_768.0;
                    sum_squares += normalized * normalized;
                }
                let rms = (sum_squares / sample_count as f64).sqrt() as f32;
                context.store_rms_level((rms * 3.2).clamp(0.0, 1.0));
            }
            let free = context.accum.capacity().saturating_sub(context.accum.len());
            let amount = bytes.len().min(free);
            context.accum.extend_from_slice(&bytes[..amount]);
            while context.accum.len() >= context.chunk_bytes {
                (context.callback)(
                    &context.accum[..context.chunk_bytes],
                    context.sample_rate_hz,
                    context.channels,
                );
                let remaining = context.accum.len() - context.chunk_bytes;
                context.accum.copy_within(context.chunk_bytes.., 0);
                context.accum.truncate(remaining);
            }
            AAUDIO_CALLBACK_RESULT_CONTINUE
        }))
        .unwrap_or(AAUDIO_CALLBACK_RESULT_STOP)
    }

    unsafe extern "C" fn on_error(
        _stream: *mut sys::AAudioStream,
        user_data: *mut c_void,
        _error: i32,
    ) {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            if !user_data.is_null() {
                (*user_data.cast::<CapturerCallbackContext>())
                    .needs_reopen
                    .store(true, Ordering::Release);
            }
        }));
    }
}

impl deskmate_mobile_engine::mic_abi::NativeMicCapturer for MicCapturer {
    fn open_mic(
        &mut self,
        sample_rate_hz: u32,
        channels: u8,
        aec_ns_enabled: bool,
        callback: PcmCallback,
    ) -> bool {
        self.open(sample_rate_hz, channels, aec_ns_enabled, callback)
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
pub extern "C" fn dm_android_mic_v1() -> *const deskmate_mobile_engine::mic_abi::MicApi {
    &MIC_API
}
