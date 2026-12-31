use std::ffi::c_void;

use deskmate_protocol::protocol::{
    decode_refresh_hz, DynamicRangeMode, PixelFormat, StreamProfile, VideoEncoder,
};

#[derive(Debug, Clone, PartialEq)]
pub struct VideoDecoderConfig {
    pub mime: String,
    pub width: i32,
    pub height: i32,
    pub frame_rate: f64,
    pub color_mode: i32,
    pub is_10bit: bool,
    pub dynamic_range_mode: i32,
    pub preferred_codec_name: String,
    pub lan_mode: bool,
}

impl VideoDecoderConfig {
    #[must_use]
    pub fn from_profile(profile: &StreamProfile) -> Self {
        let is_10bit = profile.pixel_format == PixelFormat::P010;
        Self {
            mime: match profile.encoder {
                VideoEncoder::H264 => "video/avc",
                VideoEncoder::Hevc => "video/hevc",
            }
            .to_string(),
            width: i32::from(profile.resolution.width),
            height: i32::from(profile.resolution.height),
            frame_rate: decode_refresh_hz(profile.resolution.refresh_hz),
            color_mode: 0,
            is_10bit,
            dynamic_range_mode: if is_10bit {
                i32::from(DynamicRangeMode::SDR_10_BIT.as_u8())
            } else {
                i32::from(DynamicRangeMode::SDR_8_BIT.as_u8())
            },
            preferred_codec_name: String::new(),
            lan_mode: false,
        }
    }
}

#[derive(Debug, Clone, Copy)]
pub struct VideoProgress {
    pub submitted: u64,
    pub decoded: u64,
    pub rendered: u64,
    pub keyframes_rendered: u64,
    pub dropped: u64,
    pub errors: u64,
    pub idr_cooldown_rejects: u64,
    pub decode_avg_ms: f64,
    pub waiting_for_keyframe: bool,
    pub deferred_idr_pending: bool,
    pub waiting_keyframe_drops: u64,
    pub queue_overflow_drops: u64,
    pub keyframe_superseded_drops: u64,
    pub jitter: crate::video_recovery_policy::DecoderJitterSnapshot,
    pub queue_wait_avg_ms: f64,
    pub queue_wait_max_ms: f64,
    pub queue_depth_max: u32,
    pub win_queue_wait_max_ms: f64,
}

impl Default for VideoProgress {
    fn default() -> Self {
        Self {
            submitted: 0,
            decoded: 0,
            rendered: 0,
            keyframes_rendered: 0,
            dropped: 0,
            errors: 0,
            idr_cooldown_rejects: 0,
            decode_avg_ms: -1.0,
            waiting_for_keyframe: false,
            deferred_idr_pending: false,
            waiting_keyframe_drops: 0,
            queue_overflow_drops: 0,
            keyframe_superseded_drops: 0,
            jitter: crate::video_recovery_policy::DecoderJitterSnapshot::default(),
            queue_wait_avg_ms: 0.0,
            queue_wait_max_ms: 0.0,
            queue_depth_max: 0,
            win_queue_wait_max_ms: 0.0,
        }
    }
}

pub trait VideoDecoderBackend {
    /// # Safety
    /// A non-null window must be a valid platform handle for this backend.
    unsafe fn open(
        &mut self,
        config: &VideoDecoderConfig,
        native_window: *mut c_void,
    ) -> Result<(), String>;
    /// # Safety
    /// A non-null window must be a valid platform handle for this backend.
    unsafe fn set_surface(&mut self, native_window: *mut c_void) -> Result<(), String>;
    fn push(&mut self, access_unit: &[u8], pts_us: i64, keyframe: bool) -> bool;
    fn pump(&mut self) {}
    fn flush(&mut self) -> Result<(), String>;
    fn close(&mut self);
    /// Applies updated color profile / dynamic range metadata to a live decoder.
    /// Returns `true` if applied in-place (e.g. native surface color space update),
    /// or `false` if the backend requires a controlled decoder reopen at a keyframe
    /// boundary to activate the new configuration.
    fn apply_color_profile(
        &mut self,
        _color_mode: i32,
        _dynamic_range_mode: i32,
        _is_10bit: bool,
    ) -> bool {
        true
    }
    fn consume_keyframe_request(&mut self) -> bool;
    /// Returns `true` if the backend detected buffer/codec loss requiring a
    /// full decoder reopen and fresh IDR keyframe.
    fn take_recovery_request(&mut self) -> bool {
        false
    }
    fn is_open(&self) -> bool;
    fn progress(&self) -> Option<VideoProgress> {
        None
    }
}

pub trait AudioOutputBackend {
    /// Ensures the stream uses the supplied format and reuses a healthy matching stream.
    fn open(&mut self, sample_rate_hz: u32, channels: u8) -> bool;
    fn push(&mut self, pcm_data: &[u8]);
    fn reset_buffer(&mut self);
    fn close(&mut self);
    fn is_open(&self) -> bool;
    fn set_lan_mode(&mut self, _lan: bool) {}
    fn diagnostics(&self) -> Option<crate::audio_abi::AudioSnapshot> {
        None
    }
}

impl<T: VideoDecoderBackend + ?Sized> VideoDecoderBackend for Box<T> {
    unsafe fn open(
        &mut self,
        config: &VideoDecoderConfig,
        window: *mut c_void,
    ) -> Result<(), String> {
        unsafe { (**self).open(config, window) }
    }
    unsafe fn set_surface(&mut self, window: *mut c_void) -> Result<(), String> {
        unsafe { (**self).set_surface(window) }
    }
    fn push(&mut self, bytes: &[u8], pts_us: i64, keyframe: bool) -> bool {
        (**self).push(bytes, pts_us, keyframe)
    }
    fn pump(&mut self) {
        (**self).pump();
    }
    fn flush(&mut self) -> Result<(), String> {
        (**self).flush()
    }
    fn close(&mut self) {
        (**self).close();
    }
    fn apply_color_profile(
        &mut self,
        color_mode: i32,
        dynamic_range_mode: i32,
        is_10bit: bool,
    ) -> bool {
        (**self).apply_color_profile(color_mode, dynamic_range_mode, is_10bit)
    }
    fn consume_keyframe_request(&mut self) -> bool {
        (**self).consume_keyframe_request()
    }
    fn take_recovery_request(&mut self) -> bool {
        (**self).take_recovery_request()
    }
    fn is_open(&self) -> bool {
        (**self).is_open()
    }
    fn progress(&self) -> Option<VideoProgress> {
        (**self).progress()
    }
}

impl<T: AudioOutputBackend + ?Sized> AudioOutputBackend for Box<T> {
    fn open(&mut self, rate: u32, channels: u8) -> bool {
        (**self).open(rate, channels)
    }
    fn push(&mut self, bytes: &[u8]) {
        (**self).push(bytes);
    }
    fn reset_buffer(&mut self) {
        (**self).reset_buffer();
    }
    fn close(&mut self) {
        (**self).close();
    }
    fn is_open(&self) -> bool {
        (**self).is_open()
    }
    fn set_lan_mode(&mut self, lan: bool) {
        (**self).set_lan_mode(lan);
    }
    fn diagnostics(&self) -> Option<crate::audio_abi::AudioSnapshot> {
        (**self).diagnostics()
    }
}
