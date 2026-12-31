use std::ffi::c_void;
use std::sync::Arc;

use crate::media::VideoProgress;
use deskmate_protocol::device_session::DeviceSession;
use deskmate_protocol::io::{ByteIo, MonotonicClock};
use deskmate_protocol::lifecycle::SurfaceOwner;
use deskmate_protocol::protocol::{
    encode_touch_bar_action, encode_touch_bar_subscribe, host_os_name, trackpad_backend_name,
    ColorProfileMode, ControlOpcode, DynamicRangeMode, InputEvent, InputKind, MicControlCommand,
    MicControlMessage, PenInputEvent, PixelFormat, StreamProfile, StreamQualityPreset,
    TouchBarActionKind, TouchBarActionMessage, TouchBarSubscribeMessage, VideoEncoder, WorkMode,
    K_COLOR_PROFILE_FLAG_FALLBACK_8BIT, K_FLAG_KEY_FRAME, K_FLAG_RECOVERY_IDR,
    K_INPUT_CAP_CANVAS_NATIVE_TOUCH, K_INPUT_CAP_CLIPBOARD_SYNC, K_INPUT_CAP_COLOR_PROFILE,
    K_INPUT_CAP_HDR10, K_INPUT_CAP_MIC_UPLINK, K_INPUT_CAP_MIRROR_DISPLAY,
    K_INPUT_CAP_STREAM_QUALITY, K_INPUT_CAP_STYLUS_PEN, K_INPUT_CAP_TEXT_INPUT,
    K_INPUT_CAP_TOUCH_BAR, K_KEY_FLAG_RELEASE_ALL, K_MAX_TEXT_INPUT_BYTES,
    K_MOUSE_ACTION_RELEASE_ALL,
};
use deskmate_protocol::protocol::{
    AudioFrame, ReadinessStage, SessionReadinessMessage, K_READINESS_FLAG_VIDEO_MODE,
};
use deskmate_protocol::session::{
    session_failure_name, session_state_name, BoundaryResult, ClipboardSendStatus, DeviceBoundary,
    DeviceSessionConfig, SessionCommandStatus, SessionState,
};
use deskmate_transport::clipboard_sync::ClipboardOutgoingDecision;
use deskmate_transport::input_frames::TouchSample;

use crate::engine_snapshot::EngineSnapshot;
use crate::engine_state::{
    ClipboardCallback, ClipboardState, MicOrchestrator, OrderedInputItem, OrderedInputQueue,
    StreamPreferences, TouchBarCache, TransportKind,
};
use crate::media::{AudioOutputBackend, VideoDecoderBackend, VideoDecoderConfig};
use crate::mic_lifecycle::MicCaptureHooks;
use crate::reconnect_policy::{
    evaluate_session_rebuild, RenderStallDecision, RenderStallRecoveryPolicy,
    SessionRebuildDecision,
};

#[derive(Clone)]
struct DecoderStream {
    config_id: u32,
    video_stream_id: u32,
    config: VideoDecoderConfig,
}

impl DecoderStream {
    fn matches(&self, config_id: u32, video_stream_id: u32) -> bool {
        self.config_id == config_id && self.video_stream_id == video_stream_id
    }
}

pub struct MobileDeviceBoundary<V: VideoDecoderBackend> {
    decoder: V,
    native_window: *mut c_void,
    surface_owner: Option<Arc<dyn Send + Sync>>,
    lan_mode: bool,
    preferred_codec_name: String,
    color_mode: i32,
    dynamic_range_mode: Option<i32>,
    prepared_config: Option<VideoDecoderConfig>,
    active_stream: Option<DecoderStream>,
    previous_stream: Option<DecoderStream>,
    last_error: String,
    decoder_opens: u64,
    stream_baseline_rendered: u64,
    stream_baseline_errors: u64,
    pending_main10_fallback: bool,
    reopen_pending: bool,
}

impl<V: VideoDecoderBackend> MobileDeviceBoundary<V> {
    #[must_use]
    pub fn new(decoder: V) -> Self {
        Self {
            decoder,
            native_window: std::ptr::null_mut(),
            surface_owner: None,
            lan_mode: false,
            preferred_codec_name: String::new(),
            color_mode: 0,
            dynamic_range_mode: None,
            prepared_config: None,
            active_stream: None,
            previous_stream: None,
            last_error: String::new(),
            decoder_opens: 0,
            stream_baseline_rendered: 0,
            stream_baseline_errors: 0,
            pending_main10_fallback: false,
            reopen_pending: false,
        }
    }

    pub fn set_lan_mode(&mut self, enabled: bool) {
        self.lan_mode = enabled;
    }

    pub fn set_preferred_codec_name(&mut self, codec_name: impl Into<String>) {
        self.preferred_codec_name = codec_name.into();
    }

    /// Updates cached color profile / dynamic range and synchronizes a live decoder.
    /// Returns `true` if a controlled decoder reopen occurred and a fresh IDR should be requested.
    pub fn set_color_profile(&mut self, color_mode: i32, dynamic_range_mode: i32) -> bool {
        self.color_mode = color_mode;
        self.dynamic_range_mode = Some(dynamic_range_mode);
        let live_update = if let Some(stream) = &mut self.active_stream {
            let eff_dr = if stream.config.is_10bit {
                dynamic_range_mode
            } else {
                0
            };
            stream.config.color_mode = color_mode;
            stream.config.dynamic_range_mode = eff_dr;
            Some((color_mode, eff_dr, stream.config.is_10bit))
        } else {
            None
        };
        if let Some((eff_color, eff_dr, is_10bit)) = live_update {
            if self.decoder.is_open()
                && !self
                    .decoder
                    .apply_color_profile(eff_color, eff_dr, is_10bit)
            {
                return self.reopen_active_stream();
            }
        }
        false
    }

    fn record_stream_progress_baseline(&mut self) {
        // Sample after open/close has joined the previous decoder worker.
        // A final callback from the previous stream may have updated its totals.
        let progress = self.decoder.progress().unwrap_or_default();
        self.stream_baseline_rendered = progress.rendered;
        self.stream_baseline_errors = progress.errors;
    }

    fn clamp_stream_progress_baseline_after_reopen(&mut self) {
        if let Some(post) = self.decoder.progress() {
            self.stream_baseline_rendered = self.stream_baseline_rendered.min(post.rendered);
            self.stream_baseline_errors = self.stream_baseline_errors.min(post.errors);
        }
    }

    /// Returns `(rendered_in_current_stream, errors_in_current_stream)` isolated
    /// from cumulative counts produced by earlier streams.
    #[must_use]
    pub(crate) fn active_stream_progress_delta(&self) -> Option<(u64, u64)> {
        let progress = self.decoder.progress()?;
        let base_rendered = self.stream_baseline_rendered.min(progress.rendered);
        let base_errors = self.stream_baseline_errors.min(progress.errors);
        Some((
            progress.rendered.saturating_sub(base_rendered),
            progress.errors.saturating_sub(base_errors),
        ))
    }

    #[must_use]
    pub const fn color_mode(&self) -> i32 {
        self.color_mode
    }

    #[must_use]
    pub const fn dynamic_range_mode(&self) -> Option<i32> {
        self.dynamic_range_mode
    }

    fn take_pending_main10_fallback(&mut self) -> bool {
        std::mem::take(&mut self.pending_main10_fallback)
    }

    /// # Safety
    /// A non-null window must be valid for this backend until replaced or detached.
    pub unsafe fn set_surface(&mut self, native_window: *mut c_void) -> Result<(), String> {
        unsafe { self.set_surface_owned(native_window, None) }
    }

    unsafe fn set_surface_owned(
        &mut self,
        native_window: *mut c_void,
        owner: Option<Arc<dyn Send + Sync>>,
    ) -> Result<(), String> {
        if let Some(stream) = &self.active_stream {
            if !native_window.is_null() && !self.decoder.is_open() {
                if let Err(error) = unsafe { self.decoder.open(&stream.config, native_window) } {
                    if stream.config.is_10bit {
                        self.pending_main10_fallback = true;
                    }
                    self.last_error = error.clone();
                    return Err(error);
                }
                self.decoder_opens = self.decoder_opens.saturating_add(1);
                self.clamp_stream_progress_baseline_after_reopen();
                self.reopen_pending = false;
            } else if let Err(error) = unsafe { self.decoder.set_surface(native_window) } {
                // Some codecs reject output-surface swaps. Recreate using the
                // negotiated stream before the old window reference is released.
                if native_window.is_null() {
                    return Err(error);
                }
                if let Err(open_error) = unsafe { self.decoder.open(&stream.config, native_window) }
                {
                    if stream.config.is_10bit {
                        self.pending_main10_fallback = true;
                    }
                    self.last_error = open_error.clone();
                    return Err(open_error);
                }
                self.decoder_opens = self.decoder_opens.saturating_add(1);
                self.clamp_stream_progress_baseline_after_reopen();
                self.reopen_pending = false;
            }
        }
        self.native_window = native_window;
        self.surface_owner = owner;
        Ok(())
    }

    #[must_use]
    pub fn decoder(&self) -> &V {
        &self.decoder
    }

    pub fn decoder_mut(&mut self) -> &mut V {
        &mut self.decoder
    }

    #[must_use]
    pub fn last_error(&self) -> &str {
        &self.last_error
    }

    #[must_use]
    pub const fn decoder_opens(&self) -> u64 {
        self.decoder_opens
    }

    fn decoder_config(&self, profile: &StreamProfile) -> VideoDecoderConfig {
        let mut config = VideoDecoderConfig::from_profile(profile);
        config.lan_mode = self.lan_mode;
        config.preferred_codec_name = self.preferred_codec_name.clone();
        config.color_mode = self.color_mode;
        if let Some(mode) = self.dynamic_range_mode {
            config.dynamic_range_mode = mode;
        }
        config
    }

    fn open_stream(&mut self, stream: DecoderStream) -> BoundaryResult {
        if self.native_window.is_null() {
            self.decoder.close();
            self.last_error.clear();
            self.active_stream = Some(stream);
            self.record_stream_progress_baseline();
            self.reopen_pending = false;
            return BoundaryResult::Ok;
        }
        match unsafe { self.decoder.open(&stream.config, self.native_window) } {
            Ok(()) => {
                self.last_error.clear();
                self.decoder_opens = self.decoder_opens.saturating_add(1);
                self.active_stream = Some(stream);
                self.record_stream_progress_baseline();
                self.reopen_pending = false;
                BoundaryResult::Ok
            }
            Err(error) => {
                if stream.config.is_10bit {
                    self.pending_main10_fallback = true;
                }
                self.last_error = error;
                BoundaryResult::Failed
            }
        }
    }

    fn restore_previous_stream(&mut self) {
        self.decoder.close();
        self.active_stream = None;
        self.reopen_pending = false;
        if let Some(stream) = self.previous_stream.take() {
            if self.open_stream(stream.clone()) != BoundaryResult::Ok {
                // Keep stream metadata and mark reopen pending so render-stall
                // recovery or surface reattachment can reopen the decoder
                // instead of black-holing every subsequent frame permanently.
                self.active_stream = Some(stream);
                self.reopen_pending = true;
            }
        }
    }

    fn reopen_active_stream(&mut self) -> bool {
        let Some(stream) = self.active_stream.clone() else {
            return false;
        };
        if self.native_window.is_null() {
            self.decoder.close();
            return false;
        }
        self.decoder.close();
        match unsafe { self.decoder.open(&stream.config, self.native_window) } {
            Ok(()) => {
                self.last_error.clear();
                self.decoder_opens = self.decoder_opens.saturating_add(1);
                self.clamp_stream_progress_baseline_after_reopen();
                self.reopen_pending = false;
                true
            }
            Err(error) => {
                if stream.config.is_10bit {
                    self.pending_main10_fallback = true;
                }
                self.last_error = error;
                self.reopen_pending = true;
                false
            }
        }
    }
}

impl<V: VideoDecoderBackend> DeviceBoundary for MobileDeviceBoundary<V> {
    fn prepare_stream(&mut self, profile: &StreamProfile, _config_id: u32) -> BoundaryResult {
        self.prepared_config = Some(self.decoder_config(profile));
        BoundaryResult::Ok
    }

    fn commit_stream(
        &mut self,
        profile: &StreamProfile,
        config_id: u32,
        video_stream_id: u32,
    ) -> BoundaryResult {
        let config = self
            .prepared_config
            .take()
            .unwrap_or_else(|| self.decoder_config(profile));
        self.previous_stream = self.active_stream.take();
        let result = self.open_stream(DecoderStream {
            config_id,
            video_stream_id,
            config,
        });
        if result != BoundaryResult::Ok {
            let error = std::mem::take(&mut self.last_error);
            self.restore_previous_stream();
            self.last_error = error;
        }
        result
    }

    fn discard_prepared_stream(&mut self, _config_id: u32) {
        self.prepared_config = None;
    }

    fn rollback_stream(&mut self, config_id: u32, video_stream_id: u32) {
        if self
            .active_stream
            .as_ref()
            .is_some_and(|stream| stream.matches(config_id, video_stream_id))
        {
            self.restore_previous_stream();
        }
    }

    fn release_stream(&mut self, config_id: u32, video_stream_id: u32) {
        if self
            .previous_stream
            .as_ref()
            .is_some_and(|stream| stream.matches(config_id, video_stream_id))
        {
            self.previous_stream = None;
        }
        if self
            .active_stream
            .as_ref()
            .is_some_and(|stream| stream.matches(config_id, video_stream_id))
        {
            self.decoder.close();
            self.active_stream = None;
            self.previous_stream = None;
            self.reopen_pending = false;
        }
    }
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct MobilePumpStats {
    pub video_frames: usize,
    pub rejected_video_frames: usize,
    pub video_bytes: u64,
    pub audio_frames: usize,
}

#[derive(Default)]
struct ReadinessProgress {
    key: Option<(WorkMode, u32, u32, u32)>,
    decoder: VideoProgress,
    stage: ReadinessStage,
    packets: bool,
}

pub struct MobileEngine<I, C, V, A>
where
    I: ByteIo,
    C: MonotonicClock + Clone,
    V: VideoDecoderBackend,
    A: AudioOutputBackend,
{
    session: DeviceSession<I, C, MobileDeviceBoundary<V>>,
    clock: C,
    audio: A,
    audio_enabled: bool,
    audio_mode: String,
    transport_kind: TransportKind,
    input: OrderedInputQueue,
    touchbar: TouchBarCache,
    clipboard: ClipboardState,
    mic: MicOrchestrator,
    prefs: StreamPreferences,
    render_stall_policy: RenderStallRecoveryPolicy,
    is_background: bool,
    surface_attached: bool,
    surface_generation: u32,
    session_generation: u64,
    reconnect_attempts: i32,
    readiness: ReadinessProgress,
    frames_received: u64,
    frames_rendered: u64,
    frames_dropped: u64,
    decoder_recoveries: u64,
    last_decoder_recovery_reopen_ns: u64,
    p010_streak_stream_key: Option<(u32, u32)>,
    p010_recovery_streak: u32,
    input_events_sent: u64,
    rx_bytes: u64,
    tx_bytes: u64,
    last_clock_sync_ns: u64,
}

impl<I, C, V, A> MobileEngine<I, C, V, A>
where
    I: ByteIo,
    C: MonotonicClock + Clone,
    V: VideoDecoderBackend,
    A: AudioOutputBackend,
{
    #[must_use]
    pub fn new(
        io: I,
        clock: C,
        config: DeviceSessionConfig,
        decoder: V,
        audio: A,
        surface: Option<Arc<SurfaceOwner>>,
    ) -> Self {
        Self {
            session: DeviceSession::new(
                io,
                clock.clone(),
                config,
                MobileDeviceBoundary::new(decoder),
                surface,
            ),
            clock,
            audio,
            audio_enabled: true,
            audio_mode: "未启用".to_owned(),
            transport_kind: TransportKind::Usb,
            input: OrderedInputQueue::new(),
            touchbar: TouchBarCache::new(),
            clipboard: ClipboardState::new(),
            mic: MicOrchestrator::new(),
            prefs: StreamPreferences::default(),
            render_stall_policy: RenderStallRecoveryPolicy::new(),
            is_background: false,
            surface_attached: false,
            surface_generation: 0,
            session_generation: 0,
            reconnect_attempts: 0,
            readiness: ReadinessProgress::default(),
            frames_received: 0,
            frames_rendered: 0,
            frames_dropped: 0,
            decoder_recoveries: 0,
            last_decoder_recovery_reopen_ns: 0,
            p010_streak_stream_key: None,
            p010_recovery_streak: 0,
            input_events_sent: 0,
            rx_bytes: 0,
            tx_bytes: 0,
            last_clock_sync_ns: 0,
        }
    }

    pub(crate) fn now_us(&self) -> u64 {
        self.clock.now_ns() / 1_000
    }

    fn now_ms(&self) -> u64 {
        self.clock.now_ns() / 1_000_000
    }

    pub fn start(&mut self) {
        self.start_with_generation(self.session_generation.wrapping_add(1));
    }

    pub(crate) fn start_with_generation(&mut self, generation: u64) {
        self.session_generation = generation;
        self.last_clock_sync_ns = 0;
        self.p010_streak_stream_key = None;
        self.p010_recovery_streak = 0;
        self.mic.set_session_gen(generation);
        self.reset_render_stall_policy(true);
        self.session.start();
    }

    fn reset_render_stall_policy(&mut self, reset_consecutive: bool) {
        let rendered = self
            .decoder_progress()
            .map_or(self.frames_rendered, |p| p.rendered);
        self.render_stall_policy.reset(
            self.now_ms().min(i64::MAX as u64) as i64,
            self.frames_received,
            rendered,
            reset_consecutive,
        );
    }

    /// # Safety
    /// A non-null window must be valid for this backend until replaced or detached.
    pub unsafe fn set_surface(&mut self, native_window: *mut c_void) -> Result<(), String> {
        unsafe { self.set_surface_owned(native_window, None) }
    }

    pub(crate) unsafe fn set_surface_owned(
        &mut self,
        native_window: *mut c_void,
        owner: Option<Arc<dyn Send + Sync>>,
    ) -> Result<(), String> {
        let boundary = self.session.boundary_mut();
        let changed = boundary.native_window != native_window;
        let reopen = boundary.active_stream.is_some() && (changed || !boundary.decoder.is_open());
        if let Err(error) = unsafe { boundary.set_surface_owned(native_window, owner) } {
            if self.session.boundary_mut().take_pending_main10_fallback() {
                self.trigger_runtime_main10_fallback();
            }
            return Err(error);
        }
        if native_window.is_null() {
            self.surface_attached = false;
            self.session.invalidate_surface();
        } else {
            if changed {
                self.surface_generation = self.surface_generation.wrapping_add(1);
            }
            self.surface_attached = true;
            self.session.attach_surface();
            self.reset_render_stall_policy(true);
            if reopen {
                let _ = self.session.request_idr();
            }
        }
        Ok(())
    }

    pub fn set_background(&mut self, background: bool) {
        self.is_background = background;
        if background {
            let _ = self.mic.drain_outbound_uplink(true);
        }
    }

    pub fn set_transport_kind(&mut self, kind: TransportKind) {
        self.transport_kind = kind;
        let is_lan = kind.is_lan();
        self.session.boundary_mut().set_lan_mode(is_lan);
        self.audio.set_lan_mode(is_lan);
        self.update_audio_mode_label();
    }

    fn update_audio_mode_label(&mut self) {
        self.audio_mode = if !self.audio_enabled || !self.audio.is_open() {
            "未启用".to_owned()
        } else if self.transport_kind.is_lan() {
            "LAN 低延迟".to_owned()
        } else {
            "USB 低延迟".to_owned()
        };
    }

    // --- Input / Touch / Pen / Text ---

    pub fn set_viewport(&mut self, width: u32, height: u32) {
        self.input.set_viewport(width, height);
    }

    pub fn set_touch_enabled(&mut self, enabled: bool) {
        self.input.set_touch_enabled(enabled);
    }

    pub fn send_input(&mut self, mut event: InputEvent) -> bool {
        if event.timestamp_us == 0 {
            event.timestamp_us = self.now_us();
        }
        self.input.push_input(event)
    }

    pub fn send_input_frame(&mut self, events: &[InputEvent]) -> usize {
        if events.is_empty() {
            return 0;
        }
        if events.iter().all(|e| e.timestamp_us != 0) {
            return self.input.push_input_frame(events);
        }
        let now_us = self.now_us();
        let mut stamped = events.to_vec();
        for event in &mut stamped {
            if event.timestamp_us == 0 {
                event.timestamp_us = now_us;
            }
        }
        self.input.push_input_frame(&stamped)
    }

    pub fn send_pen_input(&mut self, mut event: PenInputEvent) -> bool {
        if event.timestamp_us == 0 {
            event.timestamp_us = self.now_us();
        }
        self.input.push_pen(event)
    }

    pub fn send_text_input(&mut self, utf8: &str) -> bool {
        if utf8.is_empty() || utf8.len() > K_MAX_TEXT_INPUT_BYTES {
            self.input.record_rejected();
            return false;
        }
        self.input.push_text(utf8.to_owned())
    }

    pub fn touch_snapshot(
        &mut self,
        samples: &[TouchSample],
        cancel: bool,
        canvas_touch: bool,
    ) -> usize {
        let now_us = self.now_us();
        self.input
            .push_touch_snapshot(samples, cancel, canvas_touch, now_us)
    }

    // --- TouchBar ---

    pub fn send_touchbar_subscribe(
        &mut self,
        feature_mask: u16,
        flags: u8,
        spectrum_hz: u8,
        spectrum_bands: u8,
    ) -> bool {
        let msg = TouchBarSubscribeMessage {
            flags,
            feature_mask,
            spectrum_hz,
            spectrum_bands,
            ..TouchBarSubscribeMessage::default()
        };
        let Ok(body) = encode_touch_bar_subscribe(&msg) else {
            return false;
        };
        self.touchbar
            .enqueue_outbound(ControlOpcode::TouchBarSubscribe, body)
    }

    pub fn send_touchbar_action(&mut self, action_kind: u8, param_i32: i32, payload: &str) -> bool {
        let Some(kind) = TouchBarActionKind::from_u8(action_kind) else {
            return false;
        };
        let msg = TouchBarActionMessage {
            action_kind: kind,
            flags: 0,
            param_i32,
            payload: payload.to_owned(),
        };
        let Ok(body) = encode_touch_bar_action(&msg) else {
            return false;
        };
        self.touchbar
            .enqueue_outbound(ControlOpcode::TouchBarAction, body)
    }

    #[must_use]
    pub fn touchbar_state_json(&self) -> String {
        let supported =
            (self.session.host_capabilities().input_capabilities & K_INPUT_CAP_TOUCH_BAR) != 0;
        let offset_us = self
            .session
            .clock_estimate()
            .map_or(0, |est| est.offset_ns / 1_000);
        self.touchbar.to_json(supported, self.now_us(), offset_us)
    }

    // --- Bidirectional Clipboard ---

    pub fn send_clipboard_text(&mut self, utf8: &str) -> ClipboardOutgoingDecision {
        let now_ms = self.now_ms();
        self.clipboard.enqueue_outbound(utf8, now_ms)
    }

    pub fn set_clipboard_callback(&mut self, callback: Option<ClipboardCallback>) {
        self.clipboard.set_callback(callback);
    }

    // --- Microphone Orchestration ---

    pub fn attach_mic_hooks(&mut self, hooks: MicCaptureHooks) {
        self.mic.attach_hooks(hooks);
    }

    pub fn set_mic_capture_gate(
        &mut self,
        active: bool,
        expected_session_gen: u64,
        expected_request_gen: u64,
    ) -> bool {
        let streaming = self.session.state() == SessionState::Streaming;
        self.mic.set_capture_gate(
            active,
            expected_session_gen,
            expected_request_gen,
            streaming,
        )
    }

    pub fn request_mic_hot_standby(&mut self, enabled: bool) -> bool {
        let streaming = self.session.state() == SessionState::Streaming;
        self.mic.request_hot_standby(enabled, streaming)
    }

    pub fn set_mic_muted(&mut self, muted: bool) -> bool {
        let streaming = self.session.state() == SessionState::Streaming;
        self.mic.set_muted(muted, streaming);
        true
    }

    pub fn set_mic_rms_level(&self, level: f32) {
        self.mic.set_rms_level(level);
    }

    #[must_use]
    pub fn mic_rms_level(&self) -> f32 {
        self.mic.rms_level()
    }

    pub fn start_mic_capture(
        &mut self,
        expected_session_gen: u64,
        expected_request_gen: u64,
    ) -> bool {
        self.mic
            .start_backend_capture(expected_session_gen, expected_request_gen)
    }

    pub fn stop_mic_capture(&mut self, clear_requested_and_notify: bool) {
        self.mic.stop_backend_capture(clear_requested_and_notify);
    }

    pub fn send_uplink_mic_pcm(
        &mut self,
        pcm: &[u8],
        sample_rate_hz: u32,
        channels: u8,
        flags: u16,
    ) -> bool {
        self.mic
            .enqueue_uplink_pcm(pcm, sample_rate_hz, channels, flags)
    }

    pub fn send_mic_control(
        &mut self,
        command: u8,
        flags: u8,
        sample_rate_hz: u32,
        channels: u8,
    ) -> bool {
        self.send_mic_control_for_request(command, flags, sample_rate_hz, channels, 0, 0)
    }

    pub fn send_mic_control_for_request(
        &mut self,
        command: u8,
        flags: u8,
        sample_rate_hz: u32,
        channels: u8,
        expected_session_gen: u64,
        expected_request_gen: u64,
    ) -> bool {
        let Some(command) = MicControlCommand::from_u8(command) else {
            return false;
        };
        self.mic.enqueue_control_for_request(
            MicControlMessage {
                command,
                flags,
                sample_rate_hz,
                channels,
            },
            expected_session_gen,
            expected_request_gen,
        )
    }

    // --- Hot-switch Stream Configuration ---

    pub fn set_work_mode(&mut self, mode: WorkMode) -> bool {
        let changed = self.prefs.work_mode != mode;
        self.prefs.work_mode = mode;
        self.prefs.pending_work_mode = Some(mode);
        if changed {
            self.reset_render_stall_policy(true);
        }
        true
    }

    pub fn set_stream_quality(
        &mut self,
        preset: StreamQualityPreset,
        max_bitrate_mbps: u16,
    ) -> bool {
        self.prefs.stream_quality_preset = preset;
        self.prefs.max_bitrate_mbps = max_bitrate_mbps;
        self.prefs.pending_stream_quality = true;
        true
    }

    fn host_supports_hdr10(&self) -> bool {
        (self.session.host_capabilities().input_capabilities & K_INPUT_CAP_HDR10) != 0
    }

    pub fn set_color_profile(&mut self, color_mode: ColorProfileMode) -> bool {
        self.prefs.color_profile_mode = color_mode;
        self.prefs.pending_color_profile = true;
        let dr = if self.session.state() == SessionState::Streaming {
            self.prefs
                .pending_color_message_for_host(self.host_supports_hdr10())
                .dynamic_range_mode
        } else {
            self.prefs.pending_color_message().dynamic_range_mode
        };
        self.session
            .boundary_mut()
            .set_color_profile(i32::from(color_mode as u8), i32::from(dr.as_u8()));
        true
    }

    pub fn set_dynamic_range_mode(&mut self, mode: DynamicRangeMode) -> bool {
        self.prefs.dynamic_range_mode = mode;
        self.prefs.pending_color_profile = true;
        if mode != DynamicRangeMode::SDR_8_BIT && !self.prefs.can_use_hardware_main10() {
            self.prefs.hdr_fallback_8bit = true;
            self.prefs.active_dynamic_range = DynamicRangeMode::SDR_8_BIT;
        }
        let effective = if self.session.state() == SessionState::Streaming {
            self.prefs
                .pending_color_message_for_host(self.host_supports_hdr10())
                .dynamic_range_mode
        } else {
            self.prefs.pending_color_message().dynamic_range_mode
        };
        self.session.boundary_mut().set_color_profile(
            i32::from(self.prefs.color_profile_mode as u8),
            i32::from(effective.as_u8()),
        );
        true
    }

    pub fn set_preferred_codec(&mut self, codec: &str) {
        let normalized = match codec {
            "h264" | "avc" => "h264",
            "hevc" | "h265" => "hevc",
            _ => "auto",
        };
        self.prefs.preferred_codec = normalized.to_owned();
    }

    pub fn set_preferred_resolution(&mut self, width: u32, height: u32) {
        self.prefs.preferred_width = width;
        self.prefs.preferred_height = height;
    }

    pub fn set_preferred_refresh_hz(&mut self, refresh_hz: u32) {
        self.prefs.preferred_refresh_hz = refresh_hz;
    }

    pub fn set_client_hdr_capabilities(
        &mut self,
        supports_hevc_main10: bool,
        supports_hdr10_display: bool,
        hevc_hw_codec_name: impl Into<String>,
    ) {
        self.prefs.client_supports_hevc_main10 = supports_hevc_main10;
        self.prefs.client_supports_hdr10_display = supports_hdr10_display;
        let name = hevc_hw_codec_name.into();
        self.session
            .boundary_mut()
            .set_preferred_codec_name(name.clone());
        self.prefs.hevc_hw_codec_name = name;
    }

    pub fn set_client_hevc444_support(&mut self, supported: bool) {
        self.prefs.client_supports_hevc_444 = supported;
    }

    #[must_use]
    pub const fn can_use_hardware_main10(&self) -> bool {
        self.prefs.can_use_hardware_main10()
    }

    pub fn trigger_runtime_main10_fallback(&mut self) {
        self.p010_recovery_streak = 0;
        self.prefs.trigger_runtime_main10_fallback();
        self.prefs.pending_color_profile = true;
        let _ = self
            .session
            .boundary_mut()
            .set_color_profile(i32::from(self.prefs.color_profile_mode as u8), 0);
    }

    fn check_main10_fallback(&mut self) {
        if self.session.boundary_mut().take_pending_main10_fallback() {
            self.trigger_runtime_main10_fallback();
            return;
        }
        if self.prefs.runtime_main10_fallback {
            return;
        }
        let is_10bit_active = self
            .session
            .boundary()
            .active_stream
            .as_ref()
            .is_some_and(|s| s.config.is_10bit);
        if !is_10bit_active {
            self.p010_recovery_streak = 0;
            return;
        }
        if let Some((stream_rendered, stream_errors)) =
            self.session.boundary().active_stream_progress_delta()
        {
            if stream_rendered > 0 {
                self.p010_recovery_streak = 0;
            } else if stream_errors >= 3 {
                self.trigger_runtime_main10_fallback();
            }
        }
    }

    #[must_use]
    pub const fn preferences(&self) -> &StreamPreferences {
        &self.prefs
    }

    // --- Recovery & Reconnect Policy Wiring ---

    pub fn evaluate_render_stall(&mut self, now_ms: i64) -> RenderStallDecision {
        let rendered = self
            .decoder_progress()
            .map_or(self.frames_rendered, |p| p.rendered);
        let decision = self
            .render_stall_policy
            .evaluate(now_ms, self.frames_received, rendered);
        if decision == RenderStallDecision::RecoverDecoder {
            self.decoder_recoveries = self.decoder_recoveries.saturating_add(1);
            let reopened = self.session.boundary_mut().reopen_active_stream();
            self.check_main10_fallback();
            if reopened {
                self.readiness.decoder = self.decoder_progress().unwrap_or_default();
                self.readiness.stage = ReadinessStage::default();
                self.readiness.packets = false;
            }
            let post_rendered = self
                .decoder_progress()
                .map_or(self.frames_rendered, |p| p.rendered);
            self.render_stall_policy.note_recovery_triggered(
                now_ms,
                self.frames_received,
                post_rendered,
            );
            let _ = self.session.request_idr();
        }
        decision
    }

    pub fn evaluate_reconnect(
        &mut self,
        requested_rebuild: bool,
        enter_disconnected_hold: bool,
        is_io_failure: bool,
        user_initiated_reconnect: bool,
        hung_up: bool,
        stop_requested: bool,
    ) -> SessionRebuildDecision {
        let decision = evaluate_session_rebuild(
            requested_rebuild,
            enter_disconnected_hold,
            is_io_failure,
            user_initiated_reconnect,
            hung_up,
            stop_requested,
            self.reconnect_attempts,
        );
        self.reconnect_attempts = decision.next_rebuilds;
        decision
    }

    // --- Main Pump Loop ---

    fn flush_outbound_queues(&mut self) {
        let streaming = self.session.state() == SessionState::Streaming;
        if streaming {
            if let Some(wm) = self.prefs.pending_work_mode {
                if self.session.request_work_mode(wm) == SessionCommandStatus::Ok {
                    self.prefs.pending_work_mode = None;
                }
            }
            if self.prefs.pending_stream_quality {
                let msg = self.prefs.pending_quality_message();
                if self.session.request_stream_quality(&msg) == SessionCommandStatus::Ok {
                    self.prefs.pending_stream_quality = false;
                }
            }
            if self.prefs.pending_color_profile {
                let host_caps = self.session.host_capabilities().input_capabilities;
                let host_supports_color = (host_caps & K_INPUT_CAP_COLOR_PROFILE) != 0;
                let host_supports_hdr10 = (host_caps & K_INPUT_CAP_HDR10) != 0;
                if !host_supports_color {
                    self.prefs.pending_color_profile = false;
                    self.prefs.active_color_profile = ColorProfileMode::Auto;
                    self.prefs.active_dynamic_range = DynamicRangeMode::SDR_8_BIT;
                    self.session.boundary_mut().set_color_profile(0, 0);
                } else {
                    let msg = self
                        .prefs
                        .pending_color_message_for_host(host_supports_hdr10);
                    if self.session.send_color_profile(&msg) == SessionCommandStatus::Ok {
                        self.prefs.pending_color_profile = false;
                        if !host_supports_hdr10 {
                            self.prefs.active_dynamic_range = DynamicRangeMode::SDR_8_BIT;
                            self.session.boundary_mut().set_color_profile(
                                i32::from(msg.color_mode as u8),
                                i32::from(DynamicRangeMode::SDR_8_BIT.as_u8()),
                            );
                        }
                    }
                }
            }
            let mut defer_input_drain = false;
            let resync_flags = self.input.take_input_resync_flags();
            if resync_flags.any() {
                let ts = self.now_us();
                let mut sent_any = false;
                if resync_flags.touch {
                    let resync = InputEvent {
                        kind: InputKind::TouchCancel,
                        timestamp_us: ts,
                        ..InputEvent::default()
                    };
                    if self.session.send_input(&resync) == SessionCommandStatus::Ok {
                        self.input_events_sent = self.input_events_sent.saturating_add(1);
                        sent_any = true;
                    } else {
                        self.input.record_rejected();
                    }
                }
                if resync_flags.key {
                    let resync = InputEvent {
                        kind: InputKind::Key,
                        flags: K_KEY_FLAG_RELEASE_ALL,
                        timestamp_us: ts,
                        ..InputEvent::default()
                    };
                    if self.session.send_input(&resync) == SessionCommandStatus::Ok {
                        self.input_events_sent = self.input_events_sent.saturating_add(1);
                        sent_any = true;
                    } else {
                        self.input.record_rejected();
                    }
                }
                if resync_flags.mouse {
                    let resync = InputEvent {
                        kind: InputKind::Mouse,
                        pointer_id: K_MOUSE_ACTION_RELEASE_ALL,
                        timestamp_us: ts,
                        ..InputEvent::default()
                    };
                    if self.session.send_input(&resync) == SessionCommandStatus::Ok {
                        self.input_events_sent = self.input_events_sent.saturating_add(1);
                        sent_any = true;
                    } else {
                        self.input.record_rejected();
                    }
                }
                if sent_any {
                    // Avoid overflowing DeviceSession's 256-packet outbound queue and
                    // silently evicting the resync events before they hit the wire.
                    defer_input_drain = self.input.input_queue_len() + self.input.text_queue_len()
                        >= crate::engine_state::MAX_QUEUED_INPUT;
                }
            }
            if !defer_input_drain && self.input.has_pending() {
                for item in self.input.drain_ordered() {
                    match item {
                        OrderedInputItem::Input(ev) => {
                            if self.session.send_input(&ev) == SessionCommandStatus::Ok {
                                self.input_events_sent = self.input_events_sent.saturating_add(1);
                            } else {
                                self.input.record_rejected();
                            }
                        }
                        OrderedInputItem::Text(text) => {
                            if matches!(self.session.send_text_input(&text), Ok(true)) {
                                self.input_events_sent = self.input_events_sent.saturating_add(1);
                            } else {
                                self.input.record_rejected();
                            }
                        }
                    }
                }
            }
            if self.input.has_pending_pen() {
                for pen in self.input.drain_pen() {
                    if self.session.send_pen_input(&pen) == SessionCommandStatus::Ok {
                        self.input_events_sent = self.input_events_sent.saturating_add(1);
                    } else {
                        self.input.record_rejected();
                    }
                }
            }
            if self.touchbar.has_pending_outbound() {
                for tb in self.touchbar.drain_outbound() {
                    let _ = self.session.send_touch_bar_message(tb.opcode, &tb.body);
                }
            }
            if self.clipboard.has_pending_outbound() {
                for text in self.clipboard.drain_outbound() {
                    let status = self.session.send_clipboard_text(&text);
                    if status == ClipboardSendStatus::Sent {
                        self.tx_bytes = self.tx_bytes.saturating_add(text.len() as u64);
                    }
                }
            }
        }

        // Control messages may also flush outside streaming (e.g., StatusReport stop).
        for msg in self.mic.drain_outbound_control() {
            let _ = self.session.send_mic_control(&msg);
        }

        if streaming {
            let now_us = self.now_us();
            for frame in self.mic.drain_outbound_uplink(self.is_background) {
                let bytes = frame.data.len() as u64;
                if self.session.send_uplink_audio_frame(&frame, now_us)
                    == deskmate_protocol::session::AudioSendStatus::Sent
                {
                    self.tx_bytes = self.tx_bytes.saturating_add(bytes);
                }
            }
        } else if self.is_background {
            let _ = self.mic.drain_outbound_uplink(true);
        }
    }

    fn drain_inbound_extensions(&mut self) {
        let now_us = self.now_us();
        let now_ms = self.now_ms();
        for tb in self.session.take_touch_bar_messages() {
            self.touchbar.apply_inbound(&tb, now_us);
        }
        for clip in self.session.take_clipboard_texts() {
            self.rx_bytes = self.rx_bytes.saturating_add(clip.text.len() as u64);
            let _ = self
                .clipboard
                .handle_inbound(&clip.text, clip.content_hash32, now_ms);
        }
        for cp in self.session.take_color_profile_messages() {
            self.prefs.active_color_profile = cp.color_mode;
            self.prefs.active_dynamic_range = cp.dynamic_range_mode;
            self.prefs.hdr_fallback_8bit = (cp.flags & K_COLOR_PROFILE_FLAG_FALLBACK_8BIT) != 0
                || self.prefs.runtime_main10_fallback;
            let reopened = self.session.boundary_mut().set_color_profile(
                i32::from(cp.color_mode as u8),
                i32::from(cp.dynamic_range_mode.as_u8()),
            );
            if reopened {
                self.readiness.decoder = self.decoder_progress().unwrap_or_default();
                self.readiness.stage = ReadinessStage::default();
                self.readiness.packets = false;
                let _ = self.session.request_idr();
            }
        }
        for mic_msg in self.session.take_mic_control_messages() {
            self.mic.handle_inbound_control(mic_msg);
        }
    }

    fn update_readiness_epoch(&mut self) -> Option<(WorkMode, u32, u32, u32)> {
        if !self.session.readiness_feedback_negotiated()
            || self.session.state() != SessionState::Streaming
        {
            return None;
        }
        let mode = self.session.work_mode();
        let stream = self.session.negotiated_stream()?;
        let stream_id = match mode {
            WorkMode::ExtendedDisplay | WorkMode::MirrorDisplay => stream.video_stream_id,
            WorkMode::KeyboardTrackpad | WorkMode::DrawingTablet => 0,
            _ => return None,
        };
        let key = (mode, stream_id, self.surface_generation, stream.config_id);
        if self.readiness.key != Some(key) {
            self.readiness = ReadinessProgress {
                key: Some(key),
                decoder: self.decoder_progress().unwrap_or_default(),
                ..ReadinessProgress::default()
            };
        }
        Some(key)
    }

    pub(crate) fn report_readiness(&mut self) {
        let Some((mode, stream_id, surface_generation, config_generation)) =
            self.update_readiness_epoch()
        else {
            return;
        };
        let stages: &[_] = if stream_id == 0 {
            &[ReadinessStage::InputChannelReady]
        } else {
            let progress = self.decoder_progress().unwrap_or_default();
            let rendered =
                self.surface_attached && progress.rendered > self.readiness.decoder.rendered;
            let decoded = self.surface_attached
                && (rendered || progress.decoded > self.readiness.decoder.decoded);
            if rendered {
                &[
                    ReadinessStage::PacketsReceived,
                    ReadinessStage::DecodedOutput,
                    ReadinessStage::RenderCommitted,
                ]
            } else if decoded {
                &[
                    ReadinessStage::PacketsReceived,
                    ReadinessStage::DecodedOutput,
                ]
            } else if self.readiness.packets {
                &[ReadinessStage::PacketsReceived]
            } else {
                &[]
            }
        };
        for &stage in stages {
            if stage as u8 <= self.readiness.stage as u8 {
                continue;
            }
            let status = self
                .session
                .send_session_readiness(&SessionReadinessMessage {
                    work_mode: mode,
                    stage,
                    video_stream_id: stream_id,
                    surface_generation,
                    config_generation,
                    flags: if stream_id != 0 {
                        K_READINESS_FLAG_VIDEO_MODE
                    } else {
                        0
                    },
                    ..SessionReadinessMessage::default()
                });
            if status != SessionCommandStatus::Ok {
                break;
            }
            self.readiness.stage = stage;
        }
    }

    pub(crate) fn decoder_progress(&self) -> Option<VideoProgress> {
        self.session.boundary().decoder().progress()
    }

    pub(crate) fn ingest_video_frame(
        &mut self,
        stream_id: u32,
        payload: &[u8],
        pts_us: i64,
        keyframe: bool,
    ) -> bool {
        self.frames_received = self.frames_received.saturating_add(1);
        self.rx_bytes = self.rx_bytes.saturating_add(payload.len() as u64);
        if self
            .update_readiness_epoch()
            .is_some_and(|(_, expected, _, _)| expected == stream_id)
        {
            self.readiness.packets = true;
        }
        let boundary = self.session.boundary_mut();
        let accepted = boundary
            .active_stream
            .as_ref()
            .is_some_and(|stream| stream.video_stream_id == stream_id)
            && !boundary.reopen_pending
            && boundary.decoder.push(payload, pts_us, keyframe);
        if accepted {
            self.frames_rendered = self.frames_rendered.saturating_add(1);
        } else {
            self.frames_dropped = self.frames_dropped.saturating_add(1);
        }
        accepted
    }

    pub(crate) fn ingest_audio_frame(&mut self, frame: &AudioFrame) {
        if self.audio_enabled {
            self.rx_bytes = self.rx_bytes.saturating_add(frame.data.len() as u64);
            if self.audio.open(frame.sample_rate_hz, frame.channels) {
                self.audio.push(&frame.data);
            }
        }
    }

    pub(crate) fn pump_decoder(&mut self) {
        const DECODER_RECOVERY_REOPEN_COOLDOWN_NS: u64 = 500_000_000;
        let (is_10bit, stream_key) = self
            .session
            .boundary()
            .active_stream
            .as_ref()
            .map_or((false, None), |s| {
                (s.config.is_10bit, Some((s.config_id, s.video_stream_id)))
            });
        if self.p010_streak_stream_key != stream_key {
            self.p010_streak_stream_key = stream_key;
            self.p010_recovery_streak = 0;
        }
        self.session.boundary_mut().decoder_mut().pump();
        if self.session.state() == SessionState::Streaming
            && self
                .session
                .boundary_mut()
                .decoder_mut()
                .take_recovery_request()
        {
            let now_ns = self.clock.now_ns();
            if self.last_decoder_recovery_reopen_ns == 0
                || now_ns.saturating_sub(self.last_decoder_recovery_reopen_ns)
                    >= DECODER_RECOVERY_REOPEN_COOLDOWN_NS
            {
                self.last_decoder_recovery_reopen_ns = now_ns.max(1);
                self.decoder_recoveries = self.decoder_recoveries.saturating_add(1);
                let reopened = self.session.boundary_mut().reopen_active_stream();
                self.check_main10_fallback();
                if reopened {
                    self.readiness.decoder = self.decoder_progress().unwrap_or_default();
                    self.readiness.stage = ReadinessStage::default();
                    self.readiness.packets = false;
                }
                let _ = self.session.request_idr();
                return;
            }
        }
        if self
            .session
            .boundary_mut()
            .decoder_mut()
            .consume_keyframe_request()
        {
            self.decoder_recoveries = self.decoder_recoveries.saturating_add(1);
            let _ = self.session.request_idr();
            if is_10bit && !self.prefs.runtime_main10_fallback {
                let stream_rendered = self
                    .session
                    .boundary()
                    .active_stream_progress_delta()
                    .map_or(0, |(rendered, _)| rendered);
                if stream_rendered == 0 {
                    self.p010_recovery_streak = self.p010_recovery_streak.saturating_add(1);
                    if self.p010_recovery_streak >= 3 {
                        self.trigger_runtime_main10_fallback();
                    }
                } else {
                    self.p010_recovery_streak = 0;
                }
            }
        }
        self.check_main10_fallback();
    }

    pub fn pump(&mut self) -> MobilePumpStats {
        const CLOCK_SYNC_INTERVAL_NS: u64 = 1_000_000_000;
        self.flush_outbound_queues();
        self.session.pump();
        self.check_main10_fallback();
        if self.session.state() == SessionState::Streaming {
            let now_ns = self.clock.now_ns();
            if self.last_clock_sync_ns == 0
                || now_ns.saturating_sub(self.last_clock_sync_ns) >= CLOCK_SYNC_INTERVAL_NS
            {
                self.last_clock_sync_ns = now_ns.max(1);
                let _ = self.session.request_clock_sync();
            }
        }
        let video_frames = self.session.take_video_frames();
        let audio_frames = self.session.take_audio_frames();
        let mut stats = MobilePumpStats {
            video_frames: video_frames.len(),
            audio_frames: audio_frames.len(),
            ..MobilePumpStats::default()
        };
        for frame in video_frames {
            stats.video_bytes = stats.video_bytes.saturating_add(frame.payload.len() as u64);
            let keyframe = frame.header.flags & (K_FLAG_KEY_FRAME | K_FLAG_RECOVERY_IDR) != 0;
            let pts_us = frame.header.timestamp_us.min(i64::MAX as u64) as i64;
            if !self.ingest_video_frame(
                frame.header.video_stream_id,
                &frame.payload,
                pts_us,
                keyframe,
            ) {
                stats.rejected_video_frames += 1;
            }
        }
        self.pump_decoder();
        self.report_readiness();
        for received in audio_frames {
            self.ingest_audio_frame(&received.frame);
        }
        if !self.audio_enabled && self.audio.is_open() {
            self.audio.close();
        }
        self.update_audio_mode_label();
        self.drain_inbound_extensions();
        stats
    }

    pub fn set_audio_playback_enabled(&mut self, enabled: bool) {
        self.audio_enabled = enabled;
        if !enabled {
            self.audio.reset_buffer();
        }
        self.update_audio_mode_label();
    }

    pub fn stop(&mut self) {
        self.mic.reset_for_teardown();
        self.input.clear();
        self.touchbar.clear();
        self.clipboard.clear();
        self.p010_streak_stream_key = None;
        self.p010_recovery_streak = 0;
        self.last_decoder_recovery_reopen_ns = 0;
        self.session.stop();
        self.session.boundary_mut().decoder.close();
        self.audio.close();
        self.update_audio_mode_label();
    }

    pub fn request_idr(&mut self) -> SessionCommandStatus {
        self.session.request_idr()
    }

    #[must_use]
    pub fn snapshot(&self) -> EngineSnapshot {
        let caps = self.session.host_capabilities();
        let input_caps = caps.input_capabilities;
        let mic = self.mic.telemetry();
        let negotiated = self.session.negotiated_stream();
        let (codec, resolution, active_pixel_format, stream_id) = match negotiated {
            Some(stream) => {
                let codec = match stream.profile.encoder {
                    VideoEncoder::H264 => "H.264",
                    VideoEncoder::Hevc => "HEVC",
                }
                .to_owned();
                let res = format!(
                    "{}x{}@{}",
                    stream.profile.resolution.width,
                    stream.profile.resolution.height,
                    deskmate_protocol::protocol::decode_refresh_hz(
                        stream.profile.resolution.refresh_hz
                    )
                );
                let pix = match stream.profile.pixel_format {
                    PixelFormat::Nv12 => "nv12",
                    PixelFormat::P010 => "p010",
                    PixelFormat::Bgra8 => "bgra8",
                }
                .to_owned();
                (codec, res, pix, stream.video_stream_id)
            }
            None => (String::new(), String::new(), String::new(), 0),
        };
        let (tablet_w, tablet_h) = self
            .session
            .tablet_target_info()
            .map_or((0, 0), |info| (info.target_width_px, info.target_height_px));
        let link_rtt_ms = self
            .session
            .clock_estimate()
            .map_or(-1.0, |est| est.rtt_ns as f64 / 1_000_000.0);

        EngineSnapshot {
            state: session_state_name(self.session.state()).to_owned(),
            failure: self
                .session
                .failure()
                .map_or_else(String::new, |f| session_failure_name(f).to_owned()),
            profile: if negotiated.is_some() {
                "negotiated".to_owned()
            } else {
                "none".to_owned()
            },
            codec,
            resolution,
            preferred_codec: self.prefs.preferred_codec.clone(),
            preferred_refresh_hz: self.prefs.preferred_refresh_hz,
            preferred_refresh_label: self.prefs.preferred_refresh_label(),
            preferred_resolution: self.prefs.preferred_resolution_label(),
            surface: if self.surface_attached {
                "ready".to_owned()
            } else {
                "none".to_owned()
            },
            surface_generation: self.surface_generation,
            error: self.session.boundary().last_error().to_owned(),
            frames: self
                .decoder_progress()
                .map_or(self.frames_rendered, |stats| stats.rendered),
            frames_received: self.frames_received,
            frames_dropped: self.frames_dropped,
            decoder_opens: self.session.boundary().decoder_opens(),
            decoder_recoveries: self.decoder_recoveries,
            input_events: self.input_events_sent,
            input_rejected: self.input.input_rejected(),
            rx_bytes: self.rx_bytes,
            tx_bytes: self.tx_bytes,
            work_mode: self.session.work_mode() as u8,
            work_mode_rejection_count: self.session.work_mode_rejection_count(),
            work_mode_ack_revision: self.session.work_mode_ack_revision(),
            stream_quality_preset: self.prefs.stream_quality_preset as u8,
            max_bitrate_mbps: self.prefs.max_bitrate_mbps,
            color_profile_mode: self.prefs.color_profile_mode as u8,
            active_color_profile: self.prefs.active_color_profile as u8,
            client_supports_hevc_main10: self.prefs.client_supports_hevc_main10,
            client_supports_hdr10_display: self.prefs.client_supports_hdr10_display,
            client_supports_hevc_444: self.prefs.client_supports_hevc_444,
            dynamic_range_mode: self.prefs.dynamic_range_mode.as_u8(),
            active_dynamic_range: self.prefs.active_dynamic_range.as_u8(),
            active_pixel_format,
            hdr_fallback_8bit: self.prefs.hdr_fallback_8bit,
            runtime_main10_fallback: self.prefs.runtime_main10_fallback,
            host_supports_mirror_display: (input_caps & K_INPUT_CAP_MIRROR_DISPLAY) != 0,
            host_supports_stream_quality: (input_caps & K_INPUT_CAP_STREAM_QUALITY) != 0,
            host_supports_stylus_pen: (input_caps & K_INPUT_CAP_STYLUS_PEN) != 0,
            host_supports_canvas_native_touch: (input_caps & K_INPUT_CAP_CANVAS_NATIVE_TOUCH) != 0,
            host_supports_color_profile: (input_caps & K_INPUT_CAP_COLOR_PROFILE) != 0,
            host_supports_hdr10: (input_caps & K_INPUT_CAP_HDR10) != 0,
            host_supports_clipboard_sync: (input_caps & K_INPUT_CAP_CLIPBOARD_SYNC) != 0,
            host_supports_text_input: (input_caps & K_INPUT_CAP_TEXT_INPUT) != 0,
            host_supports_mic_uplink: (input_caps & K_INPUT_CAP_MIC_UPLINK) != 0,
            mic_requested: mic.requested,
            mic_remote_muted: mic.remote_muted,
            mic_driver_unavailable: mic.driver_unavailable,
            mic_host_ack: mic.host_ack,
            mic_hot_standby: mic.hot_standby,
            mic_muted: mic.muted,
            mic_control_seq: mic.control_seq,
            mic_session_gen: mic.session_gen,
            mic_request_gen: mic.request_gen,
            mic_rms_level: mic.rms_level,
            tablet_target_width: tablet_w,
            tablet_target_height: tablet_h,
            host_os: host_os_name(caps.host_os).to_owned(),
            trackpad_backend: trackpad_backend_name(caps.trackpad_backend).to_owned(),
            input_capabilities: u32::from(input_caps),
            audio_active: self.audio_enabled && self.audio.is_open(),
            audio_mode: self.audio_mode.clone(),
            transport: self.transport_kind.as_str().to_owned(),
            lan_is_usb_ip: self.transport_kind == TransportKind::LanUsbIp,
            stream_id,
            session_generation: self.session_generation,
            reconnect_attempts: self.reconnect_attempts,
            consecutive_render_stalls: self.render_stall_policy.consecutive_recoveries(),
            link_rtt_ms,
        }
    }

    #[must_use]
    pub fn snapshot_json(&self) -> String {
        self.snapshot().to_json()
    }

    #[must_use]
    pub fn session(&self) -> &DeviceSession<I, C, MobileDeviceBoundary<V>> {
        &self.session
    }

    pub fn session_mut(&mut self) -> &mut DeviceSession<I, C, MobileDeviceBoundary<V>> {
        &mut self.session
    }

    #[must_use]
    pub fn audio(&self) -> &A {
        &self.audio
    }

    pub fn audio_mut(&mut self) -> &mut A {
        &mut self.audio
    }

    #[must_use]
    pub fn mic(&self) -> &MicOrchestrator {
        &self.mic
    }

    pub fn mic_mut(&mut self) -> &mut MicOrchestrator {
        &mut self.mic
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[derive(Default)]
    struct ScriptedOpenDecoder {
        open_results: std::collections::VecDeque<Result<(), String>>,
        opened: bool,
        open_calls: usize,
        last_opened_width: i32,
    }

    impl VideoDecoderBackend for ScriptedOpenDecoder {
        unsafe fn open(
            &mut self,
            config: &VideoDecoderConfig,
            _native_window: *mut c_void,
        ) -> Result<(), String> {
            self.open_calls += 1;
            self.last_opened_width = config.width;
            let result = self.open_results.pop_front().unwrap_or(Ok(()));
            self.opened = result.is_ok();
            result
        }

        unsafe fn set_surface(&mut self, _native_window: *mut c_void) -> Result<(), String> {
            Ok(())
        }

        fn push(&mut self, _access_unit: &[u8], _pts_us: i64, _keyframe: bool) -> bool {
            self.opened
        }

        fn flush(&mut self) -> Result<(), String> {
            Ok(())
        }

        fn close(&mut self) {
            self.opened = false;
        }

        fn consume_keyframe_request(&mut self) -> bool {
            false
        }

        fn is_open(&self) -> bool {
            self.opened
        }
    }

    fn make_profile(width: u16, height: u16) -> StreamProfile {
        StreamProfile {
            encoder: VideoEncoder::H264,
            pixel_format: PixelFormat::Nv12,
            resolution: deskmate_protocol::protocol::DisplayResolution {
                width,
                height,
                refresh_hz: 60,
            },
        }
    }

    #[test]
    fn restore_previous_stream_keeps_metadata_for_reopen_after_rollback_open_failure() {
        let mut decoder = ScriptedOpenDecoder::default();
        // 1st open (initial stream) succeeds.
        decoder.open_results.push_back(Ok(()));
        // 2nd open (rollback reopen of previous stream) fails.
        decoder
            .open_results
            .push_back(Err("rollback reopen failed".to_owned()));
        // 3rd open (subsequent reopen_active_stream recovery) succeeds.
        decoder.open_results.push_back(Ok(()));

        let mut boundary = MobileDeviceBoundary::new(decoder);
        unsafe {
            boundary
                .set_surface(0x1234usize as *mut c_void)
                .expect("set_surface");
        }

        let prev_profile = make_profile(1920, 1200);
        let next_profile = make_profile(2560, 1600);
        assert_eq!(
            boundary.commit_stream(&prev_profile, 1, 10),
            BoundaryResult::Ok
        );
        assert!(boundary.decoder().is_open());

        // Simulate reconfiguration rollback whose reopen fails.
        boundary.previous_stream = boundary.active_stream.take();
        boundary.active_stream = Some(DecoderStream {
            config_id: 2,
            video_stream_id: 20,
            config: boundary.decoder_config(&next_profile),
        });
        boundary.rollback_stream(2, 20);

        assert!(!boundary.decoder().is_open());
        assert!(boundary.reopen_pending);
        assert_eq!(boundary.last_error(), "rollback reopen failed");
        assert!(
            boundary.active_stream.is_some(),
            "active_stream metadata must survive rollback open failure"
        );
        assert_eq!(boundary.active_stream.as_ref().unwrap().video_stream_id, 10);

        // Subsequent recovery reopen succeeds on the preserved stream.
        assert!(boundary.reopen_active_stream());
        assert!(!boundary.reopen_pending);
        assert!(boundary.decoder().is_open());
        assert!(boundary.last_error().is_empty());
        assert_eq!(boundary.decoder().last_opened_width, 1920);
        assert_eq!(boundary.decoder().open_calls, 3);
    }
}
