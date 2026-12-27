//! Session capability sets and default host/device session configuration builders.
//!
//! Equivalent to `apps/common/include/deskmate/platform/session_profile.hpp` and
//! `apps/common/src/session_profile.cpp`, plus the configuration structs mirrored
//! from `core/include/deskmate/session_types.hpp` and `scheduler.hpp`.

use deskmate_protocol::protocol::{
    decode_refresh_hz, CapabilitySet, ClientPlatform, DisplayResolution, HostCapabilities,
    PixelFormat, VideoEncoder, K_MAX_CAPABILITY_ITEMS, K_PROTOCOL_REVISION,
};
use deskmate_protocol::recovery::DeviceRecoveryConfig;

/// A 12 KiB video payload plus the 32-byte header stays below the 16 KiB
/// HarmonyOS accessory read buffer.
pub const K_VIDEO_FRAGMENT_PAYLOAD: usize = 12 * 1024;
pub const K_AOA_HANDSHAKE_TIMEOUT_NS: u64 = 20_000_000_000;
pub const K_AOA_INITIAL_IDR_TIMEOUT_NS: u64 = 10_000_000_000;

pub const K_HANDSHAKE_STAGE_TIMEOUT_NS: u64 = 2_000_000_000;
pub const K_DEFAULT_PAUSE_GRACE_TIMEOUT_NS: u64 = 30_000_000_000;
pub const K_DEFAULT_VIDEO_FRAGMENT_PAYLOAD: usize = 32 * 1024;

pub const K_DEFAULT_MAX_VIDEO_URBS: usize = 2;
pub const K_DEFAULT_MAX_PENDING_VIDEO_BYTES: usize = 512 * 1024;
pub const K_DEFAULT_MAX_PENDING_AUDIO_PACKETS: usize = 6;
pub const K_DEFAULT_MAX_PENDING_LOW_PRIORITY_PACKETS: usize = 36;
pub const K_DEFAULT_MAX_UNSENT_FRAME_AGE_NS: u64 = 18_000_000;
pub const K_DEFAULT_RECOVERY_RETRY_NS: u64 = 150_000_000;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SendSchedulerConfig {
    pub max_video_urbs: usize,
    pub max_pending_video_bytes: usize,
    pub max_pending_audio_packets: usize,
    pub max_oldest_unsent_frame_age_ns: u64,
    pub recovery_retry_ns: u64,
    pub max_pending_low_priority_packets: usize,
}

impl Default for SendSchedulerConfig {
    fn default() -> Self {
        Self {
            max_video_urbs: K_DEFAULT_MAX_VIDEO_URBS,
            max_pending_video_bytes: K_DEFAULT_MAX_PENDING_VIDEO_BYTES,
            max_pending_audio_packets: K_DEFAULT_MAX_PENDING_AUDIO_PACKETS,
            max_oldest_unsent_frame_age_ns: K_DEFAULT_MAX_UNSENT_FRAME_AGE_NS,
            recovery_retry_ns: K_DEFAULT_RECOVERY_RETRY_NS,
            max_pending_low_priority_packets: K_DEFAULT_MAX_PENDING_LOW_PRIORITY_PACKETS,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SessionLimits {
    pub stage_timeout_ns: u64,
    /// Zero falls back to `stage_timeout_ns`.
    pub initial_idr_timeout_ns: u64,
    pub pause_grace_timeout_ns: u64,
    pub video_fragment_payload: usize,
}

impl Default for SessionLimits {
    fn default() -> Self {
        Self {
            stage_timeout_ns: K_HANDSHAKE_STAGE_TIMEOUT_NS,
            initial_idr_timeout_ns: 0,
            pause_grace_timeout_ns: K_DEFAULT_PAUSE_GRACE_TIMEOUT_NS,
            video_fragment_payload: K_DEFAULT_VIDEO_FRAGMENT_PAYLOAD,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HostSessionConfig {
    pub capabilities: CapabilitySet,
    pub video_stream_id: u32,
    pub initial_config_id: u32,
    pub protocol_revision: u32,
    pub limits: SessionLimits,
    pub scheduler: SendSchedulerConfig,
    /// When `true`, accept the peer's preferred resolution instead of requiring it
    /// to appear in `capabilities.resolutions`.
    pub accept_device_resolution: bool,
    pub host_capabilities: HostCapabilities,
}

impl Default for HostSessionConfig {
    fn default() -> Self {
        Self {
            capabilities: CapabilitySet::default(),
            video_stream_id: 0,
            initial_config_id: 1,
            protocol_revision: K_PROTOCOL_REVISION,
            limits: SessionLimits::default(),
            scheduler: SendSchedulerConfig::default(),
            accept_device_resolution: false,
            host_capabilities: HostCapabilities::default(),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DeviceSessionConfig {
    pub session_nonce: u32,
    pub capabilities: CapabilitySet,
    pub protocol_revision: u32,
    pub client_platform: ClientPlatform,
    pub limits: SessionLimits,
    pub recovery: DeviceRecoveryConfig,
    pub supports_clipboard_sync: bool,
    pub supports_readiness_feedback: bool,
    pub supports_input_share: bool,
}

impl Default for DeviceSessionConfig {
    fn default() -> Self {
        Self {
            session_nonce: 0,
            capabilities: CapabilitySet::default(),
            protocol_revision: K_PROTOCOL_REVISION,
            client_platform: ClientPlatform::Unknown,
            limits: SessionLimits::default(),
            recovery: DeviceRecoveryConfig::default(),
            supports_clipboard_sync: true,
            supports_readiness_feedback: false,
            supports_input_share: false,
        }
    }
}

fn append_resolution_unique(
    capabilities: &mut CapabilitySet,
    width: u16,
    height: u16,
    refresh_hz: u16,
) {
    if width == 0
        || height == 0
        || refresh_hz == 0
        || capabilities.resolutions.len() >= K_MAX_CAPABILITY_ITEMS
    {
        return;
    }
    let candidate = DisplayResolution {
        width,
        height,
        refresh_hz,
    };
    if !capabilities.resolutions.contains(&candidate) {
        capabilities.resolutions.push(candidate);
    }
}

fn base_capabilities(width: u16, height: u16, refresh_hz: u16) -> CapabilitySet {
    let mut capabilities = CapabilitySet {
        pixel_formats: vec![PixelFormat::Nv12],
        ..CapabilitySet::default()
    };
    append_resolution_unique(&mut capabilities, width, height, refresh_hz);
    let decoded_hz = decode_refresh_hz(refresh_hz);
    if decoded_hz > 120.5 {
        append_resolution_unique(&mut capabilities, width, height, 120);
    }
    if decoded_hz > 90.5 {
        append_resolution_unique(&mut capabilities, width, height, 90);
    }
    if decoded_hz > 60.5 {
        append_resolution_unique(&mut capabilities, width, height, 60);
    }
    capabilities
}

#[must_use]
pub fn make_host_capabilities(
    width: u16,
    height: u16,
    refresh_hz: u16,
    allow_hevc: bool,
) -> CapabilitySet {
    let mut capabilities = base_capabilities(width, height, refresh_hz);
    capabilities.encoders = if allow_hevc {
        vec![VideoEncoder::Hevc, VideoEncoder::H264]
    } else {
        vec![VideoEncoder::H264]
    };
    capabilities
}

#[must_use]
pub fn make_device_capabilities(
    width: u16,
    height: u16,
    refresh_hz: u16,
    prefer_hevc: bool,
) -> CapabilitySet {
    let mut capabilities = base_capabilities(width, height, refresh_hz);
    capabilities.encoders = if prefer_hevc {
        vec![VideoEncoder::Hevc, VideoEncoder::H264]
    } else {
        vec![VideoEncoder::H264]
    };
    if height > width {
        append_resolution_unique(&mut capabilities, 1840, 2800, 120);
        append_resolution_unique(&mut capabilities, 1840, 2800, 60);
        append_resolution_unique(&mut capabilities, 1200, 1920, 60);
        append_resolution_unique(&mut capabilities, 800, 1280, 60);
    } else {
        append_resolution_unique(&mut capabilities, 2800, 1840, 120);
        append_resolution_unique(&mut capabilities, 2800, 1840, 60);
        append_resolution_unique(&mut capabilities, 1920, 1200, 60);
        append_resolution_unique(&mut capabilities, 1280, 800, 60);
    }
    capabilities
}

#[must_use]
pub fn make_host_session_config(
    video_stream_id: u32,
    config_id: u32,
    width: u16,
    height: u16,
    refresh_hz: u16,
    allow_hevc: bool,
    accept_device_resolution: bool,
) -> HostSessionConfig {
    let mut config = HostSessionConfig {
        video_stream_id,
        initial_config_id: config_id,
        capabilities: make_host_capabilities(width, height, refresh_hz, allow_hevc),
        accept_device_resolution,
        ..HostSessionConfig::default()
    };
    config.limits.video_fragment_payload = K_VIDEO_FRAGMENT_PAYLOAD;
    config.limits.stage_timeout_ns = K_AOA_HANDSHAKE_TIMEOUT_NS;
    config.limits.initial_idr_timeout_ns = K_AOA_INITIAL_IDR_TIMEOUT_NS;
    config.scheduler.max_video_urbs = 8;
    config.scheduler.max_pending_video_bytes = 2 * 1024 * 1024;
    config.scheduler.max_oldest_unsent_frame_age_ns = 100_000_000;
    config
}

#[must_use]
pub fn make_device_session_config(
    session_nonce: u32,
    width: u16,
    height: u16,
    refresh_hz: u16,
    prefer_hevc: bool,
    client_platform: ClientPlatform,
) -> DeviceSessionConfig {
    let mut config = DeviceSessionConfig {
        session_nonce,
        capabilities: make_device_capabilities(width, height, refresh_hz, prefer_hevc),
        client_platform,
        ..DeviceSessionConfig::default()
    };
    config.limits.stage_timeout_ns = K_AOA_HANDSHAKE_TIMEOUT_NS;
    config.limits.initial_idr_timeout_ns = K_AOA_INITIAL_IDR_TIMEOUT_NS;
    config
}
