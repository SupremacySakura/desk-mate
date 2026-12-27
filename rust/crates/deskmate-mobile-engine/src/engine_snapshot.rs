//! Zero-dependency engine snapshot struct and JSON serializer matching the
//! Android/HarmonyOS `snapshot()` contract.

use std::fmt::Write;

/// Hand-written zero-dependency JSON builder with RFC 8259 string escaping.
#[derive(Debug, Default)]
pub struct JsonWriter {
    buf: String,
    depth_needs_comma: Vec<bool>,
}

impl JsonWriter {
    #[must_use]
    pub fn with_capacity(cap: usize) -> Self {
        Self {
            buf: String::with_capacity(cap),
            depth_needs_comma: Vec::with_capacity(4),
        }
    }

    fn sep(&mut self) {
        if let Some(needs_comma) = self.depth_needs_comma.last_mut() {
            if *needs_comma {
                self.buf.push(',');
            }
            *needs_comma = true;
        }
    }

    pub fn begin_object(&mut self) {
        self.sep();
        self.buf.push('{');
        self.depth_needs_comma.push(false);
    }

    pub fn end_object(&mut self) {
        self.depth_needs_comma.pop();
        self.buf.push('}');
    }

    pub fn begin_array(&mut self) {
        self.sep();
        self.buf.push('[');
        self.depth_needs_comma.push(false);
    }

    pub fn end_array(&mut self) {
        self.depth_needs_comma.pop();
        self.buf.push(']');
    }

    pub fn key(&mut self, key: &str) {
        self.sep();
        escape_json_string(&mut self.buf, key);
        self.buf.push(':');
        // Next value directly follows `:` without a leading comma.
        if let Some(needs_comma) = self.depth_needs_comma.last_mut() {
            *needs_comma = false;
        }
    }

    pub fn str(&mut self, key: &str, value: &str) {
        self.key(key);
        escape_json_string(&mut self.buf, value);
        if let Some(needs_comma) = self.depth_needs_comma.last_mut() {
            *needs_comma = true;
        }
    }

    pub fn u64(&mut self, key: &str, value: u64) {
        self.key(key);
        let _ = write!(&mut self.buf, "{value}");
        if let Some(needs_comma) = self.depth_needs_comma.last_mut() {
            *needs_comma = true;
        }
    }

    pub fn i64(&mut self, key: &str, value: i64) {
        self.key(key);
        let _ = write!(&mut self.buf, "{value}");
        if let Some(needs_comma) = self.depth_needs_comma.last_mut() {
            *needs_comma = true;
        }
    }

    pub fn bool(&mut self, key: &str, value: bool) {
        self.key(key);
        self.buf.push_str(if value { "true" } else { "false" });
        if let Some(needs_comma) = self.depth_needs_comma.last_mut() {
            *needs_comma = true;
        }
    }

    pub fn f64(&mut self, key: &str, value: f64) {
        self.key(key);
        let finite = if value.is_finite() { value } else { 0.0 };
        let _ = write!(&mut self.buf, "{finite:.2}");
        if let Some(needs_comma) = self.depth_needs_comma.last_mut() {
            *needs_comma = true;
        }
    }

    pub fn null(&mut self, key: &str) {
        self.key(key);
        self.buf.push_str("null");
        if let Some(needs_comma) = self.depth_needs_comma.last_mut() {
            *needs_comma = true;
        }
    }

    pub fn raw_u64(&mut self, value: u64) {
        self.sep();
        let _ = write!(&mut self.buf, "{value}");
    }

    pub fn raw_str(&mut self, value: &str) {
        self.sep();
        escape_json_string(&mut self.buf, value);
    }

    pub fn str_array(&mut self, key: &str, values: &[String]) {
        self.key(key);
        self.begin_array();
        for value in values {
            self.raw_str(value);
        }
        self.end_array();
    }

    #[must_use]
    pub fn finish(self) -> String {
        self.buf
    }
}

/// Escapes `input` as a quoted RFC 8259 JSON string appended into `out`.
pub fn escape_json_string(out: &mut String, input: &str) {
    out.push('"');
    for ch in input.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            '\u{08}' => out.push_str("\\b"),
            '\u{0C}' => out.push_str("\\f"),
            c if (c as u32) < 0x20 => {
                let _ = write!(out, "\\u{:04x}", c as u32);
            }
            c => out.push(c),
        }
    }
    out.push('"');
}

/// Unified snapshot returned by [`crate::MobileEngine::snapshot`].
#[derive(Debug, Clone, PartialEq)]
pub struct EngineSnapshot {
    pub state: String,
    pub failure: String,
    pub profile: String,
    pub codec: String,
    pub resolution: String,
    pub preferred_codec: String,
    pub preferred_refresh_hz: u32,
    pub preferred_refresh_label: String,
    pub preferred_resolution: String,
    pub surface: String,
    pub surface_generation: u32,
    pub error: String,
    pub frames: u64,
    pub frames_received: u64,
    pub frames_dropped: u64,
    pub decoder_opens: u64,
    pub decoder_recoveries: u64,
    pub input_events: u64,
    pub input_rejected: u64,
    pub rx_bytes: u64,
    pub tx_bytes: u64,
    pub work_mode: u8,
    pub work_mode_rejection_count: u64,
    pub work_mode_ack_revision: u64,
    pub stream_quality_preset: u8,
    pub max_bitrate_mbps: u16,
    pub color_profile_mode: u8,
    pub active_color_profile: u8,
    pub client_supports_hevc_main10: bool,
    pub client_supports_hdr10_display: bool,
    pub client_supports_hevc_444: bool,
    pub dynamic_range_mode: u8,
    pub active_dynamic_range: u8,
    pub active_pixel_format: String,
    pub hdr_fallback_8bit: bool,
    pub runtime_main10_fallback: bool,
    pub host_supports_mirror_display: bool,
    pub host_supports_stream_quality: bool,
    pub host_supports_stylus_pen: bool,
    pub host_supports_canvas_native_touch: bool,
    pub host_supports_color_profile: bool,
    pub host_supports_hdr10: bool,
    pub host_supports_clipboard_sync: bool,
    pub host_supports_text_input: bool,
    pub host_supports_mic_uplink: bool,
    pub mic_requested: bool,
    pub mic_remote_muted: bool,
    pub mic_driver_unavailable: bool,
    pub mic_host_ack: bool,
    pub mic_hot_standby: bool,
    pub mic_muted: bool,
    pub mic_control_seq: u64,
    pub mic_session_gen: u64,
    pub mic_request_gen: u64,
    pub mic_rms_level: f32,
    pub tablet_target_width: u32,
    pub tablet_target_height: u32,
    pub host_os: String,
    pub trackpad_backend: String,
    pub input_capabilities: u32,
    pub audio_active: bool,
    pub audio_mode: String,
    pub transport: String,
    pub lan_is_usb_ip: bool,
    pub stream_id: u32,
    pub session_generation: u64,
    pub reconnect_attempts: i32,
    pub consecutive_render_stalls: i32,
    pub link_rtt_ms: f64,
}

impl Default for EngineSnapshot {
    fn default() -> Self {
        Self {
            state: "idle".to_owned(),
            failure: String::new(),
            profile: "none".to_owned(),
            codec: String::new(),
            resolution: String::new(),
            preferred_codec: "auto".to_owned(),
            preferred_refresh_hz: 0,
            preferred_refresh_label: "自动".to_owned(),
            preferred_resolution: "auto".to_owned(),
            surface: "none".to_owned(),
            surface_generation: 0,
            error: String::new(),
            frames: 0,
            frames_received: 0,
            frames_dropped: 0,
            decoder_opens: 0,
            decoder_recoveries: 0,
            input_events: 0,
            input_rejected: 0,
            rx_bytes: 0,
            tx_bytes: 0,
            work_mode: 1,
            work_mode_rejection_count: 0,
            work_mode_ack_revision: 0,
            stream_quality_preset: 0,
            max_bitrate_mbps: 0,
            color_profile_mode: 0,
            active_color_profile: 0,
            client_supports_hevc_main10: false,
            client_supports_hdr10_display: false,
            client_supports_hevc_444: false,
            dynamic_range_mode: 0,
            active_dynamic_range: 0,
            active_pixel_format: String::new(),
            hdr_fallback_8bit: false,
            runtime_main10_fallback: false,
            host_supports_mirror_display: false,
            host_supports_stream_quality: false,
            host_supports_stylus_pen: false,
            host_supports_canvas_native_touch: false,
            host_supports_color_profile: false,
            host_supports_hdr10: false,
            host_supports_clipboard_sync: false,
            host_supports_text_input: false,
            host_supports_mic_uplink: false,
            mic_requested: false,
            mic_remote_muted: false,
            mic_driver_unavailable: false,
            mic_host_ack: false,
            mic_hot_standby: false,
            mic_muted: true,
            mic_control_seq: 0,
            mic_session_gen: 0,
            mic_request_gen: 0,
            mic_rms_level: 0.0,
            tablet_target_width: 0,
            tablet_target_height: 0,
            host_os: "unknown".to_owned(),
            trackpad_backend: "unknown".to_owned(),
            input_capabilities: 0,
            audio_active: false,
            audio_mode: "未启用".to_owned(),
            transport: "none".to_owned(),
            lan_is_usb_ip: false,
            stream_id: 0,
            session_generation: 0,
            reconnect_attempts: 0,
            consecutive_render_stalls: 0,
            link_rtt_ms: -1.0,
        }
    }
}

impl EngineSnapshot {
    /// Serializes this snapshot into JSON aligned with Android/HarmonyOS `snapshot()`.
    #[must_use]
    pub fn to_json(&self) -> String {
        let mut w = JsonWriter::with_capacity(1024);
        w.begin_object();
        w.str("session", &self.state);
        w.str("state", &self.state);
        w.str("failure", &self.failure);
        w.str("profile", &self.profile);
        w.str("codec", &self.codec);
        w.str("resolution", &self.resolution);
        w.str("preferredCodec", &self.preferred_codec);
        w.u64("preferredRefreshHz", u64::from(self.preferred_refresh_hz));
        w.str("preferredRefreshLabel", &self.preferred_refresh_label);
        w.str("preferredResolution", &self.preferred_resolution);
        w.str("surface", &self.surface);
        w.u64("surface_generation", u64::from(self.surface_generation));
        w.str("error", &self.error);
        w.u64("frames", self.frames);
        w.u64("framesReceived", self.frames_received);
        w.u64("framesDropped", self.frames_dropped);
        w.u64("decoderOpens", self.decoder_opens);
        w.u64("decoderRecoveries", self.decoder_recoveries);
        w.u64("inputSent", self.input_events);
        w.u64("input", self.input_events);
        w.u64("inputRejected", self.input_rejected);
        w.u64("rxBytes", self.rx_bytes);
        w.u64("rx", self.rx_bytes);
        w.u64("txBytes", self.tx_bytes);
        w.u64("tx", self.tx_bytes);
        w.u64("workMode", u64::from(self.work_mode));
        w.u64("workModeRejectionCount", self.work_mode_rejection_count);
        w.u64("workModeAckRevision", self.work_mode_ack_revision);
        w.u64("streamQualityPreset", u64::from(self.stream_quality_preset));
        w.u64("maxBitrateMbps", u64::from(self.max_bitrate_mbps));
        w.u64("colorProfileMode", u64::from(self.color_profile_mode));
        w.u64("activeColorProfile", u64::from(self.active_color_profile));
        w.bool("clientSupportsHevcMain10", self.client_supports_hevc_main10);
        w.bool(
            "clientSupportsHdr10Display",
            self.client_supports_hdr10_display,
        );
        w.bool("clientSupportsHevc444", self.client_supports_hevc_444);
        w.u64("dynamicRangeMode", u64::from(self.dynamic_range_mode));
        w.u64("activeDynamicRange", u64::from(self.active_dynamic_range));
        w.str("activePixelFormat", &self.active_pixel_format);
        w.bool("hdrFallback8Bit", self.hdr_fallback_8bit);
        w.bool("runtimeMain10Fallback", self.runtime_main10_fallback);
        w.bool(
            "hostSupportsMirrorDisplay",
            self.host_supports_mirror_display,
        );
        w.bool(
            "hostSupportsStreamQuality",
            self.host_supports_stream_quality,
        );
        w.bool("hostSupportsStylusPen", self.host_supports_stylus_pen);
        w.bool(
            "hostSupportsCanvasNativeTouch",
            self.host_supports_canvas_native_touch,
        );
        w.bool("hostSupportsColorProfile", self.host_supports_color_profile);
        w.bool("hostSupportsHdr10", self.host_supports_hdr10);
        w.bool(
            "hostSupportsClipboardSync",
            self.host_supports_clipboard_sync,
        );
        w.bool("hostSupportsTextInput", self.host_supports_text_input);
        w.bool("hostSupportsMicUplink", self.host_supports_mic_uplink);
        w.bool("micRequested", self.mic_requested);
        w.bool("micRemoteMuted", self.mic_remote_muted);
        w.bool("micDriverUnavailable", self.mic_driver_unavailable);
        w.bool("micHostAck", self.mic_host_ack);
        w.bool("micHotStandby", self.mic_hot_standby);
        w.bool("micMuted", self.mic_muted);
        w.u64("micControlSeq", self.mic_control_seq);
        w.u64("micSessionGen", self.mic_session_gen);
        w.u64("micRequestGen", self.mic_request_gen);
        w.f64("micRmsLevel", f64::from(self.mic_rms_level));
        w.u64("tabletTargetWidth", u64::from(self.tablet_target_width));
        w.u64("tabletTargetHeight", u64::from(self.tablet_target_height));
        w.str("hostOs", &self.host_os);
        w.str("trackpadBackend", &self.trackpad_backend);
        w.u64("inputCapabilities", u64::from(self.input_capabilities));
        w.bool("audioActive", self.audio_active);
        w.str("audioMode", &self.audio_mode);
        w.str("transport", &self.transport);
        w.bool("lanIsUsbIp", self.lan_is_usb_ip);
        w.u64("streamId", u64::from(self.stream_id));
        w.u64("sessionGeneration", self.session_generation);
        w.i64("reconnectAttempts", i64::from(self.reconnect_attempts));
        w.i64(
            "consecutiveRenderStalls",
            i64::from(self.consecutive_render_stalls),
        );
        w.f64("linkRttMs", self.link_rtt_ms);
        w.end_object();
        w.finish()
    }
}
