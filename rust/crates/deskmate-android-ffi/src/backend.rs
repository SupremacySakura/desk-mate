use std::ffi::c_void;
use std::sync::atomic::AtomicBool;
use std::sync::{Arc, RwLock};

use deskmate_mobile_engine::audio_abi::{AudioApi, AudioSnapshot, AudioState, NativeAudioOutput};
#[cfg(unix)]
use deskmate_mobile_engine::engine_abi::EngineApi;
#[cfg(unix)]
use deskmate_mobile_engine::mic_lifecycle::MicCaptureHooks;
use deskmate_mobile_engine::video_recovery_policy::DecoderJitterSnapshot;
use deskmate_mobile_engine::{
    AudioOutputBackend, MicCapturerBackend, MobileRuntimeApi, MobileSessionRuntime, PcmCallback,
    RuntimeStopHandle, VideoDecoderBackend, VideoDecoderConfig, VideoProgress,
};
#[cfg(unix)]
use deskmate_mobile_engine::{FdByteIo, MobileEngine};
#[cfg(unix)]
use deskmate_protocol::io::SteadyClock;
#[cfg(unix)]
use deskmate_protocol::session::DeviceSessionConfig;

use crate::audio_player::AudioPlayer;
use crate::mic_capturer::MicCapturer;
use crate::sys::ANativeWindow;
use crate::video_decoder::{DecoderConfig, VideoDecoder};

static AUDIO_API: AudioApi = AudioApi::for_backend::<AudioPlayer>();

#[no_mangle]
pub extern "C" fn dm_android_audio_v1() -> *const AudioApi {
    &AUDIO_API
}

pub type AndroidRuntime = MobileSessionRuntime<VideoDecoder, AudioPlayer, MicCapturer>;

/// Lock-free-path wrapper around an [`Arc<AndroidRuntime>`] used by the JNI bridge.
///
/// Normal calls (`snapshot`, `touchFrame`, `sendInput`, `setSurface`, etc.) clone
/// the `Arc` under a brief read lock and drop the lock before calling into the
/// runtime, so high-frequency UI calls never block behind `stop()`, `stopLan()`,
/// or `startLanWithOptions()`. `destroy()` calls `stop_handle.request_stop()`
/// lock-free first and then removes the `Arc` under a brief write lock.
pub struct AndroidHandleSlot {
    pub stop_handle: RuntimeStopHandle,
    runtime: RwLock<Option<Arc<AndroidRuntime>>>,
    pub supports_main10: AtomicBool,
    pub pinned_lan: AtomicBool,
}

impl AndroidHandleSlot {
    #[must_use]
    pub fn new(runtime: AndroidRuntime) -> Self {
        let stop_handle = runtime.stop_handle();
        Self {
            stop_handle,
            runtime: RwLock::new(Some(Arc::new(runtime))),
            supports_main10: AtomicBool::new(false),
            pinned_lan: AtomicBool::new(false),
        }
    }

    #[must_use]
    pub fn clone_runtime(&self) -> Option<Arc<AndroidRuntime>> {
        self.runtime
            .read()
            .unwrap_or_else(|e| e.into_inner())
            .as_ref()
            .cloned()
    }

    #[must_use]
    pub fn take_runtime(&self) -> Option<Arc<AndroidRuntime>> {
        self.stop_handle.request_stop();
        self.runtime
            .write()
            .unwrap_or_else(|e| e.into_inner())
            .take()
    }

    pub fn with_runtime<T: Default>(&self, f: impl FnOnce(&AndroidRuntime) -> T) -> T {
        let Some(rt) = self.clone_runtime() else {
            return T::default();
        };
        f(&rt)
    }
}

#[must_use]
pub fn create_android_runtime() -> AndroidRuntime {
    MobileSessionRuntime::new(
        VideoDecoder::new(-1),
        AudioPlayer::new(),
        MicCapturer::new(),
    )
}

static RUNTIME_API: MobileRuntimeApi = MobileRuntimeApi::for_runtime::<AndroidRuntime>();

#[no_mangle]
pub extern "C" fn dm_android_runtime_v1() -> *const MobileRuntimeApi {
    &RUNTIME_API
}

#[cfg(unix)]
pub type AndroidEngine = MobileEngine<FdByteIo, SteadyClock, VideoDecoder, AudioPlayer>;

#[cfg(unix)]
static ENGINE_API: EngineApi = EngineApi::for_engine::<AndroidEngine>();

/// Returns the versioned C-ABI dispatch table for the unified Android [`MobileEngine`]
/// bound to `VideoDecoder`, `AudioPlayer`, and `MicCapturer`.
#[cfg(unix)]
#[no_mangle]
pub extern "C" fn dm_android_engine_v1() -> *const EngineApi {
    &ENGINE_API
}

/// Constructs an [`AndroidEngine`] over a borrowed POSIX descriptor, binding
/// [`VideoDecoder`], [`AudioPlayer`], and [`MicCapturer`] hooks.
#[cfg(unix)]
#[must_use]
pub fn create_android_engine(accessory_fd: i32, config: DeviceSessionConfig) -> AndroidEngine {
    let io = FdByteIo::new(accessory_fd);
    let wake_fd = io.wake_fd();
    let decoder = VideoDecoder::new(wake_fd);
    let audio = AudioPlayer::new();
    let mut engine = MobileEngine::new(io, SteadyClock::new(), config, decoder, audio, None);
    engine.attach_mic_hooks(MicCaptureHooks {
        is_session_ready: std::sync::Arc::new(|| true),
        is_background: std::sync::Arc::new(|| false),
        wake_worker: std::sync::Arc::new(|| {}),
        create_backend: std::sync::Arc::new(|| Some(Box::new(MicCapturer::new()))),
    });
    engine
}

/// Boxes a newly created [`AndroidEngine`] into an opaque pointer owned by [`dm_android_engine_v1`].
#[cfg(unix)]
#[must_use]
pub fn box_android_engine(accessory_fd: i32, config: DeviceSessionConfig) -> *mut c_void {
    EngineApi::box_engine(create_android_engine(accessory_fd, config))
}

impl NativeAudioOutput for AudioPlayer {
    fn set_transport(&mut self, is_lan: bool) {
        self.set_transport_mode(is_lan);
    }

    fn state(&self) -> AudioState {
        AudioState {
            sample_rate_hz: self.sample_rate_hz(),
            channels: self.channels(),
            open: self.is_open(),
            needs_restart: self.needs_reopen(),
        }
    }

    fn snapshot(&self) -> AudioSnapshot {
        let diag = self.diagnostics();
        AudioSnapshot {
            ring: diag.ring,
            open: diag.is_open,
            exclusive: diag.is_exclusive,
            fast: diag.is_low_latency,
            callback_frames: diag.frames_per_burst,
            buffer_frames: diag.buffer_size_frames,
            capacity_frames: diag.buffer_capacity_frames,
            ..AudioSnapshot::with_mode(&diag.mode)
        }
    }
}

fn decoder_config(config: &VideoDecoderConfig) -> DecoderConfig {
    DecoderConfig {
        mime: config.mime.clone(),
        width: config.width,
        height: config.height,
        frame_rate: config.frame_rate,
        color_mode: config.color_mode,
        is_10bit: config.is_10bit,
        dynamic_range_mode: config.dynamic_range_mode,
        preferred_codec_name: config.preferred_codec_name.clone(),
        lan_mode: config.lan_mode,
    }
}

impl VideoDecoderBackend for VideoDecoder {
    unsafe fn open(
        &mut self,
        config: &VideoDecoderConfig,
        native_window: *mut c_void,
    ) -> Result<(), String> {
        let config = decoder_config(config);
        unsafe { VideoDecoder::open(self, &config, native_window.cast::<ANativeWindow>(), None) }
    }

    unsafe fn set_surface(&mut self, native_window: *mut c_void) -> Result<(), String> {
        unsafe { VideoDecoder::set_surface(self, native_window.cast::<ANativeWindow>()) }
    }

    fn push(&mut self, access_unit: &[u8], pts_us: i64, keyframe: bool) -> bool {
        VideoDecoder::push(self, access_unit.to_vec(), pts_us, keyframe)
    }

    fn flush(&mut self) -> Result<(), String> {
        VideoDecoder::flush(self)
    }

    fn close(&mut self) {
        VideoDecoder::close(self);
    }

    fn apply_color_profile(
        &mut self,
        color_mode: i32,
        dynamic_range_mode: i32,
        is_10bit: bool,
    ) -> bool {
        VideoDecoder::apply_color_profile(self, color_mode, dynamic_range_mode, is_10bit)
    }

    fn consume_keyframe_request(&mut self) -> bool {
        VideoDecoder::consume_keyframe_request(self)
    }

    fn progress(&self) -> Option<VideoProgress> {
        let stats = self.stats();
        Some(VideoProgress {
            submitted: stats.submitted,
            decoded: stats.decoded,
            rendered: stats.rendered,
            keyframes_rendered: stats.keyframes_rendered,
            dropped: stats.dropped,
            errors: stats.errors,
            idr_cooldown_rejects: stats.idr_cooldown_rejects,
            decode_avg_ms: stats.decode_avg_ms,
            jitter: DecoderJitterSnapshot {
                push_max_gap_ms: stats.push_max_gap_ms,
                out_min_gap_ms: stats.out_min_gap_ms,
                out_avg_gap_ms: stats.out_avg_gap_ms,
                out_max_gap_ms: stats.out_max_gap_ms,
                frames_5s: stats.frames_5s,
                push_jitter_2x_frames: stats.push_jitter_2x,
                push_jitter_3x_frames: stats.push_jitter_3x,
                out_jitter_2x_frames: stats.out_jitter_2x,
                out_jitter_3x_frames: stats.out_jitter_3x,
                win_push_jitter_2x_frames: stats.win_push_jitter_2x,
                win_push_jitter_3x_frames: stats.win_push_jitter_3x,
                win_out_jitter_2x_frames: stats.win_out_jitter_2x,
                win_out_jitter_3x_frames: stats.win_out_jitter_3x,
                ..DecoderJitterSnapshot::default()
            },
            ..VideoProgress::default()
        })
    }

    fn is_open(&self) -> bool {
        VideoDecoder::is_open(self)
    }
}

impl AudioOutputBackend for AudioPlayer {
    fn open(&mut self, sample_rate_hz: u32, channels: u8) -> bool {
        AudioPlayer::open(self, sample_rate_hz, channels)
    }

    fn push(&mut self, pcm_data: &[u8]) {
        AudioPlayer::push(self, pcm_data);
    }

    fn reset_buffer(&mut self) {
        AudioPlayer::reset_buffer(self);
    }

    fn close(&mut self) {
        AudioPlayer::close(self);
    }

    fn set_lan_mode(&mut self, lan: bool) {
        self.set_transport_mode(lan);
    }

    fn diagnostics(&self) -> Option<AudioSnapshot> {
        Some(NativeAudioOutput::snapshot(self))
    }

    fn is_open(&self) -> bool {
        AudioPlayer::is_open(self)
    }
}

impl MicCapturerBackend for MicCapturer {
    fn open(
        &mut self,
        sample_rate_hz: u32,
        channels: u8,
        aec_ns_enabled: bool,
        on_pcm: PcmCallback,
    ) -> bool {
        MicCapturer::open(self, sample_rate_hz, channels, aec_ns_enabled, on_pcm)
    }

    fn close(&mut self) {
        MicCapturer::close(self);
    }

    fn set_muted(&mut self, muted: bool) {
        MicCapturer::set_muted(self, muted);
    }

    fn aec_ns_enabled(&self) -> bool {
        MicCapturer::aec_ns_enabled(self)
    }
}
