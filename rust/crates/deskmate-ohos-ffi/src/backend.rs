use std::ffi::c_void;

use deskmate_mobile_engine::audio_abi::{AudioApi, AudioSnapshot, AudioState, NativeAudioOutput};
#[cfg(unix)]
use deskmate_mobile_engine::engine_abi::{EngineApi, EngineHandle};
use deskmate_mobile_engine::video_recovery_policy::DecoderJitterSnapshot;
use deskmate_mobile_engine::{
    AudioOutputBackend, MicCapturerBackend, PcmCallback, VideoDecoderBackend, VideoDecoderConfig,
    VideoProgress,
};
#[cfg(unix)]
use deskmate_mobile_engine::{FdByteIo, MobileEngine, MobilePumpStats};
#[cfg(unix)]
use deskmate_protocol::io::SteadyClock;
#[cfg(unix)]
use deskmate_protocol::protocol::{InputEvent, PenInputEvent};
#[cfg(unix)]
use deskmate_protocol::session::DeviceSessionConfig;
#[cfg(unix)]
use deskmate_transport::input_frames::TouchSample;

use crate::audio_player::AudioPlayer;
use crate::mic_capturer::MicCapturer;
use crate::sys;
use crate::video_decoder::{DecoderConfig, VideoDecoder};

static AUDIO_API: AudioApi = AudioApi::for_backend::<AudioPlayer>();

#[no_mangle]
pub extern "C" fn dm_ohos_audio_v1() -> *const AudioApi {
    &AUDIO_API
}

/// Unified OHOS session engine binding `FdByteIo`, `VideoDecoder`, `AudioPlayer`, and `MicCapturer`.
#[cfg(unix)]
pub struct OhosEngine {
    pub inner: MobileEngine<FdByteIo, SteadyClock, VideoDecoder, AudioPlayer>,
    pub mic: MicCapturer,
}

#[cfg(unix)]
impl OhosEngine {
    #[must_use]
    pub fn new(
        accessory_fd: std::ffi::c_int,
        wake_fd: std::ffi::c_int,
        config: DeviceSessionConfig,
    ) -> Self {
        let io = FdByteIo::new(accessory_fd);
        let clock = SteadyClock::new();
        let decoder = VideoDecoder::new(wake_fd);
        let audio = AudioPlayer::new();
        Self {
            inner: MobileEngine::new(io, clock, config, decoder, audio, None),
            mic: MicCapturer::new(),
        }
    }
}

#[cfg(unix)]
impl EngineHandle for OhosEngine {
    fn start(&mut self) {
        self.inner.start();
    }

    fn stop(&mut self) {
        MicCapturerBackend::close(&mut self.mic);
        self.inner.stop();
    }

    fn pump(&mut self) -> MobilePumpStats {
        self.inner.pump()
    }

    unsafe fn set_surface(&mut self, native_window: *mut c_void) -> bool {
        unsafe { EngineHandle::set_surface(&mut self.inner, native_window) }
    }

    fn set_viewport(&mut self, width: u32, height: u32) {
        self.inner.set_viewport(width, height);
    }

    fn set_touch_enabled(&mut self, enabled: bool) {
        self.inner.set_touch_enabled(enabled);
    }

    fn set_audio_playback_enabled(&mut self, enabled: bool) {
        self.inner.set_audio_playback_enabled(enabled);
    }

    fn set_work_mode(&mut self, mode: u8) -> bool {
        EngineHandle::set_work_mode(&mut self.inner, mode)
    }

    fn set_stream_quality(&mut self, preset: u8, max_bitrate_mbps: u16) -> bool {
        EngineHandle::set_stream_quality(&mut self.inner, preset, max_bitrate_mbps)
    }

    fn set_color_profile(&mut self, color_mode: u8) -> bool {
        EngineHandle::set_color_profile(&mut self.inner, color_mode)
    }

    fn set_dynamic_range_mode(&mut self, mode: u8) -> bool {
        EngineHandle::set_dynamic_range_mode(&mut self.inner, mode)
    }

    fn set_preferred_codec(&mut self, codec: &str) {
        self.inner.set_preferred_codec(codec);
    }

    fn set_preferred_resolution(&mut self, width: u32, height: u32) {
        self.inner.set_preferred_resolution(width, height);
    }

    fn set_preferred_refresh_hz(&mut self, refresh_hz: u32) {
        self.inner.set_preferred_refresh_hz(refresh_hz);
    }

    fn send_input(&mut self, event: InputEvent) -> bool {
        self.inner.send_input(event)
    }

    fn send_pen_input(&mut self, event: PenInputEvent) -> bool {
        self.inner.send_pen_input(event)
    }

    fn send_text_input(&mut self, utf8: &str) -> bool {
        self.inner.send_text_input(utf8)
    }

    fn touch_snapshot(
        &mut self,
        samples: &[TouchSample],
        cancel: bool,
        canvas_touch: bool,
    ) -> usize {
        self.inner.touch_snapshot(samples, cancel, canvas_touch)
    }

    fn send_touchbar_subscribe(
        &mut self,
        feature_mask: u16,
        flags: u8,
        spectrum_hz: u8,
        spectrum_bands: u8,
    ) -> bool {
        self.inner
            .send_touchbar_subscribe(feature_mask, flags, spectrum_hz, spectrum_bands)
    }

    fn send_touchbar_action(&mut self, action_kind: u8, param_i32: i32, payload: &str) -> bool {
        self.inner
            .send_touchbar_action(action_kind, param_i32, payload)
    }

    fn touchbar_state_json(&self) -> String {
        self.inner.touchbar_state_json()
    }

    fn send_clipboard_text(&mut self, utf8: &str) -> u8 {
        EngineHandle::send_clipboard_text(&mut self.inner, utf8)
    }

    fn set_clipboard_callback(
        &mut self,
        callback: Option<deskmate_mobile_engine::ClipboardCallback>,
    ) {
        self.inner.set_clipboard_callback(callback);
    }

    fn set_mic_capture_gate(&mut self, active: bool, session_gen: u64, request_gen: u64) -> bool {
        self.inner
            .set_mic_capture_gate(active, session_gen, request_gen)
    }

    fn request_mic_hot_standby(&mut self, enabled: bool) -> bool {
        self.inner.request_mic_hot_standby(enabled)
    }

    fn set_mic_muted(&mut self, muted: bool) -> bool {
        MicCapturerBackend::set_muted(&mut self.mic, muted);
        self.inner.set_mic_muted(muted)
    }

    fn send_uplink_mic_pcm(
        &mut self,
        pcm: &[u8],
        sample_rate_hz: u32,
        channels: u8,
        flags: u16,
    ) -> bool {
        self.inner
            .send_uplink_mic_pcm(pcm, sample_rate_hz, channels, flags)
    }

    fn send_mic_control(
        &mut self,
        command: u8,
        flags: u8,
        sample_rate_hz: u32,
        channels: u8,
    ) -> bool {
        self.inner
            .send_mic_control(command, flags, sample_rate_hz, channels)
    }

    fn request_idr(&mut self) -> bool {
        EngineHandle::request_idr(&mut self.inner)
    }

    fn evaluate_render_stall(
        &mut self,
        now_ms: i64,
    ) -> deskmate_mobile_engine::RenderStallDecision {
        self.inner.evaluate_render_stall(now_ms)
    }

    fn evaluate_reconnect(
        &mut self,
        requested_rebuild: bool,
        enter_disconnected_hold: bool,
        is_io_failure: bool,
        user_initiated: bool,
        hung_up: bool,
        stop_requested: bool,
    ) -> deskmate_mobile_engine::SessionRebuildDecision {
        self.inner.evaluate_reconnect(
            requested_rebuild,
            enter_disconnected_hold,
            is_io_failure,
            user_initiated,
            hung_up,
            stop_requested,
        )
    }

    fn snapshot_json(&self) -> String {
        self.inner.snapshot_json()
    }
}

#[cfg(unix)]
static ENGINE_API: EngineApi = EngineApi::for_engine::<OhosEngine>();

/// Returns the versioned C-ABI dispatch table binding OHOS hardware backends
/// (`FdByteIo` + `VideoDecoder` + `AudioPlayer` + `MicCapturer`) to [`MobileEngine`].
#[cfg(unix)]
#[no_mangle]
pub extern "C" fn dm_ohos_engine_v1() -> *const EngineApi {
    &ENGINE_API
}

/// Constructs an opaque boxed [`OhosEngine`] owned by [`dm_ohos_engine_v1`].
#[cfg(unix)]
pub fn create_ohos_engine(
    accessory_fd: std::ffi::c_int,
    wake_fd: std::ffi::c_int,
    config: DeviceSessionConfig,
) -> *mut c_void {
    EngineApi::box_engine(OhosEngine::new(accessory_fd, wake_fd, config))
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
            needs_restart: self.needs_restart(),
        }
    }

    fn snapshot(&self) -> AudioSnapshot {
        let diag = self.diagnostics();
        AudioSnapshot {
            ring: diag.ring,
            open: diag.is_open,
            fast: diag.latency_mode_fast,
            callback_frames: diag.callback_frames,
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
    }
}

impl VideoDecoderBackend for VideoDecoder {
    unsafe fn open(
        &mut self,
        config: &VideoDecoderConfig,
        native_window: *mut c_void,
    ) -> Result<(), String> {
        if native_window.is_null() {
            return Err("decoder surface is not available".to_string());
        }
        self.set_color_profile_state(
            config.color_mode,
            config.dynamic_range_mode,
            config.is_10bit,
        );
        let lan_mode = config.lan_mode;
        let config = decoder_config(config);
        if unsafe {
            VideoDecoder::open(
                self,
                &config,
                native_window.cast::<sys::OHNativeWindow>(),
                lan_mode,
            )
        } {
            Ok(())
        } else {
            Err(self.last_error())
        }
    }

    unsafe fn set_surface(&mut self, native_window: *mut c_void) -> Result<(), String> {
        if native_window.is_null() {
            self.close();
        } else if !unsafe {
            VideoDecoder::set_surface(self, native_window.cast::<sys::OHNativeWindow>())
        } {
            return Err(self.last_error());
        }
        Ok(())
    }

    fn push(&mut self, access_unit: &[u8], pts_us: i64, keyframe: bool) -> bool {
        VideoDecoder::push(self, access_unit.to_vec(), pts_us, keyframe)
    }

    fn pump(&mut self) {
        self.pump_frames();
    }

    fn flush(&mut self) -> Result<(), String> {
        VideoDecoder::flush(self);
        Ok(())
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
        self.set_color_profile_state(color_mode, dynamic_range_mode, is_10bit);
        true
    }

    fn consume_keyframe_request(&mut self) -> bool {
        VideoDecoder::consume_keyframe_request(self)
    }

    fn take_recovery_request(&mut self) -> bool {
        VideoDecoder::consume_recovery_request(self)
    }

    fn is_open(&self) -> bool {
        VideoDecoder::is_open(self)
    }

    fn progress(&self) -> Option<VideoProgress> {
        let s = self.stats();
        Some(VideoProgress {
            submitted: s.frames_submitted,
            decoded: s.frames_rendered,
            rendered: s.frames_rendered,
            keyframes_rendered: s.keyframes_rendered,
            dropped: s.frames_dropped,
            errors: s.output_errors,
            idr_cooldown_rejects: s.idr_cooldown_rejects,
            decode_avg_ms: s.decode_avg_ms,
            waiting_for_keyframe: s.waiting_for_keyframe,
            deferred_idr_pending: s.deferred_idr_pending,
            waiting_keyframe_drops: s.frames_dropped_waiting_keyframe,
            queue_overflow_drops: s.queue_overflow_drops,
            keyframe_superseded_drops: s.keyframe_superseded_drops,
            jitter: DecoderJitterSnapshot {
                push_max_gap_ms: s.push_max_gap_ms,
                push_avg_gap_ms: s.push_avg_gap_ms,
                out_min_gap_ms: s.out_min_gap_ms,
                out_avg_gap_ms: s.out_avg_gap_ms,
                out_max_gap_ms: s.out_max_gap_ms,
                frames_5s: s.frames_5s,
                push_jitter_2x_frames: s.push_jitter_2x_frames,
                push_jitter_3x_frames: s.push_jitter_3x_frames,
                out_jitter_2x_frames: s.out_jitter_2x_frames,
                out_jitter_3x_frames: s.out_jitter_3x_frames,
                win_push_max_gap_ms: s.win_push_max_gap_ms,
                win_out_min_gap_ms: s.win_out_min_gap_ms,
                win_out_avg_gap_ms: s.win_out_avg_gap_ms,
                win_out_max_gap_ms: s.win_out_max_gap_ms,
                win_frames: s.win_frames,
                win_push_jitter_2x_frames: s.win_push_jitter_2x_frames,
                win_push_jitter_3x_frames: s.win_push_jitter_3x_frames,
                win_out_jitter_2x_frames: s.win_out_jitter_2x_frames,
                win_out_jitter_3x_frames: s.win_out_jitter_3x_frames,
                ..DecoderJitterSnapshot::default()
            },
            queue_wait_avg_ms: s.queue_wait_avg_ms,
            queue_wait_max_ms: s.queue_wait_max_ms,
            queue_depth_max: s.queue_depth_max,
            win_queue_wait_max_ms: s.win_queue_wait_max_ms,
        })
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

    fn is_open(&self) -> bool {
        AudioPlayer::is_open(self)
    }

    fn set_lan_mode(&mut self, lan: bool) {
        self.set_transport_mode(lan);
    }

    fn diagnostics(&self) -> Option<AudioSnapshot> {
        Some(NativeAudioOutput::snapshot(self))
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
        let callback = move |pcm: &[u8], sample_rate_hz: u32, channels: u8| {
            on_pcm(pcm, sample_rate_hz, channels);
        };
        MicCapturer::open(
            self,
            sample_rate_hz,
            channels,
            aec_ns_enabled,
            Box::new(callback),
        )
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

#[cfg(test)]
mod tests {
    use std::cell::RefCell;
    use std::collections::VecDeque;
    use std::rc::Rc;
    use std::sync::Arc;

    use deskmate_mobile_engine::AudioOutputBackend;
    use deskmate_protocol::host_session::HostSession;
    use deskmate_protocol::io::{ByteIo, IoResult, ManualClock};
    use deskmate_protocol::protocol::{
        CapabilitySet, DisplayResolution, PixelFormat, VideoEncoder,
    };
    use deskmate_protocol::session::{
        HostSessionConfig, NoopHostBoundary, SessionState, VideoSendStatus,
    };

    use super::*;

    #[derive(Default)]
    struct Pipe {
        bytes: VecDeque<u8>,
    }

    #[derive(Clone)]
    struct DirectedIo {
        inbound: Rc<RefCell<Pipe>>,
        outbound: Rc<RefCell<Pipe>>,
    }

    impl ByteIo for DirectedIo {
        fn read(&mut self, destination: &mut [u8]) -> IoResult {
            let mut pipe = self.inbound.borrow_mut();
            if pipe.bytes.is_empty() {
                return IoResult::would_block();
            }
            let amount = destination.len().min(pipe.bytes.len());
            for slot in &mut destination[..amount] {
                *slot = pipe.bytes.pop_front().unwrap();
            }
            IoResult::ok(amount)
        }

        fn write(&mut self, source: &[u8]) -> IoResult {
            self.outbound.borrow_mut().bytes.extend(source);
            IoResult::ok(source.len())
        }
    }

    #[derive(Default)]
    struct NoopAudio;

    impl AudioOutputBackend for NoopAudio {
        fn open(&mut self, _sample_rate_hz: u32, _channels: u8) -> bool {
            true
        }
        fn push(&mut self, _pcm_data: &[u8]) {}
        fn reset_buffer(&mut self) {}
        fn close(&mut self) {}
        fn is_open(&self) -> bool {
            true
        }
    }

    fn caps() -> CapabilitySet {
        CapabilitySet {
            encoders: vec![VideoEncoder::H264],
            pixel_formats: vec![PixelFormat::Nv12],
            resolutions: vec![DisplayResolution {
                width: 1280,
                height: 720,
                refresh_hz: 60,
            }],
        }
    }

    #[test]
    fn ohos_video_decoder_recovery_request_reopens_via_mobile_engine() {
        let host_to_device = Rc::new(RefCell::new(Pipe::default()));
        let device_to_host = Rc::new(RefCell::new(Pipe::default()));
        let clock = Arc::new(ManualClock::new(1_000_000_000));
        let mut host = HostSession::new(
            DirectedIo {
                inbound: Rc::clone(&device_to_host),
                outbound: Rc::clone(&host_to_device),
            },
            Arc::clone(&clock),
            HostSessionConfig {
                capabilities: caps(),
                video_stream_id: 0x4242,
                ..HostSessionConfig::default()
            },
            NoopHostBoundary,
        );
        let mut engine = MobileEngine::new(
            DirectedIo {
                inbound: host_to_device,
                outbound: device_to_host,
            },
            Arc::clone(&clock),
            DeviceSessionConfig {
                session_nonce: 0x1357,
                capabilities: caps(),
                ..DeviceSessionConfig::default()
            },
            VideoDecoder::new(-1),
            NoopAudio,
            None,
        );
        let fake_window = sys::mock::create_window(false);
        unsafe {
            engine
                .set_surface(fake_window.cast::<c_void>())
                .expect("set_surface");
        }
        host.start();
        engine.start();
        for _ in 0..6 {
            engine.pump();
            host.pump();
        }
        assert_eq!(host.state(), SessionState::Streaming);
        assert_eq!(
            host.send_video_frame(&[0x00, 0x00, 0x00, 0x01, 0x65, 0x88], 1_000, true),
            VideoSendStatus::Sent
        );
        host.pump();
        engine.pump();
        assert_eq!(engine.session().state(), SessionState::Streaming);
        assert!(engine.session().boundary().decoder().is_open());
        let opens_before = engine.session().boundary().decoder_opens();

        // Simulate OH_VideoDecoder buffer loss setting needs_recovery.
        engine
            .session()
            .boundary()
            .decoder()
            .mark_recovery_needed_for_test("mock buffer loss");
        engine.pump();
        engine.pump();
        host.pump();

        assert_eq!(
            engine.session().boundary().decoder_opens(),
            opens_before + 1,
            "MobileEngine::pump() must reopen OHOS VideoDecoder on recovery request"
        );
        assert!(engine.session().boundary().decoder().is_open());
        assert!(
            !engine
                .session()
                .boundary()
                .decoder()
                .consume_recovery_request(),
            "recovery flag must be consumed by MobileEngine::pump()"
        );
        assert!(
            host.pending_idr_request().is_some(),
            "MobileEngine::pump() must request a fresh IDR after reopening OHOS VideoDecoder"
        );

        // Subsequent recovery IDR is accepted cleanly by the reopened OHOS VideoDecoder.
        assert_eq!(
            host.send_video_frame(&[0x00, 0x00, 0x00, 0x01, 0x65, 0x99], 2_000, true),
            VideoSendStatus::Sent
        );
        host.pump();
        engine.pump();
        let stats = engine.session().boundary().decoder().stats();
        assert!(
            stats.frames_submitted >= 1,
            "recovery IDR must be submitted to reopened OHOS VideoDecoder"
        );

        engine.stop();
    }
}
