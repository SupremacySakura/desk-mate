//! DeskMate wire protocol constants, types, codecs, and validation.
//!
//! Byte-for-byte equivalent to `core/include/deskmate/protocol*.hpp`,
//! `core/include/deskmate/session_types.hpp` codec types, `core/src/protocol.cpp`,
//! and session capability/profile codecs in `core/src/session.cpp`.

pub const K_WIRE_HEADER_SIZE: usize = 32;
pub const K_WIRE_VERSION: u8 = 1;
pub const K_PROTOCOL_REVISION: u32 = 1;
pub const K_MAX_PACKET_PAYLOAD: usize = 65536;
pub const K_MAX_NON_VIDEO_PAYLOAD: usize = 4096;
pub const K_MAX_VIDEO_FRAGMENTS: u8 = 255;
pub const K_MAX_VIDEO_FRAME_PAYLOAD: usize =
    K_MAX_PACKET_PAYLOAD * (K_MAX_VIDEO_FRAGMENTS as usize);
const K_CONTROL_PREFIX_SIZE: usize = 10;
const K_MAX_CONTROL_BODY_BYTES: usize = K_MAX_NON_VIDEO_PAYLOAD - K_CONTROL_PREFIX_SIZE;

pub const K_FLAG_KEY_FRAME: u16 = 0x0001;
pub const K_FLAG_RECOVERY_IDR: u16 = 0x0002;

pub const K_CAPABILITY_ENCODING_VERSION: u8 = 1;
pub const K_PROFILE_ENCODING_VERSION: u8 = 1;
pub const K_MAX_CAPABILITY_ITEMS: usize = 8;
pub const K_REFRESH_HZ_CENTI_THRESHOLD: u16 = 1000;

pub const K_CLIENT_CONFIG_FLAG_EXTENDED_PREPARE: u32 = 0x0100;
pub const K_CLIENT_CONFIG_FLAG_CLIPBOARD_SYNC: u32 = 0x0200;
pub const K_CLIENT_CONFIG_FLAG_READINESS_FEEDBACK: u32 = 0x0400;
pub const K_CLIENT_CONFIG_FLAG_INPUT_SHARE: u32 = 0x0800;

pub const K_INPUT_CAP_HID_KEYBOARD: u16 = 0x0001;
pub const K_INPUT_CAP_CONSUMER_KEYS: u16 = 0x0002;
pub const K_INPUT_CAP_TRACKPAD_SURFACE: u16 = 0x0004;
pub const K_INPUT_CAP_TOUCH_BAR: u16 = 0x0008;
pub const K_INPUT_CAP_MIRROR_DISPLAY: u16 = 0x0010;
pub const K_INPUT_CAP_STREAM_QUALITY: u16 = 0x0020;
pub const K_INPUT_CAP_STYLUS_PEN: u16 = 0x0040;
pub const K_INPUT_CAP_CLIPBOARD_SYNC: u16 = 0x0080;
pub const K_INPUT_CAP_CANVAS_NATIVE_TOUCH: u16 = 0x0100;
pub const K_INPUT_CAP_COLOR_PROFILE: u16 = 0x0200;
pub const K_INPUT_CAP_MIC_UPLINK: u16 = 0x0400;
pub const K_INPUT_CAP_HDR10: u16 = 0x0800;
pub const K_INPUT_CAP_LAN_UDP_FEC: u16 = 0x1000;
pub const K_INPUT_CAP_TEXT_INPUT: u16 = 0x2000;
pub const K_INPUT_CAP_READINESS_FEEDBACK: u16 = 0x4000;
pub const K_INPUT_CAP_INPUT_SHARE: u16 = 0x8000;

pub const K_WORK_MODE_FLAG_ACK: u8 = 0x01;
pub const K_WORK_MODE_FLAG_REJECTED: u8 = 0x02;

pub const K_STREAM_QUALITY_ENCODING_VERSION: u8 = 1;
pub const K_STREAM_QUALITY_FLAG_ACK: u8 = 0x01;
pub const K_STREAM_QUALITY_MIN_BITRATE_MBPS: u16 = 5;
pub const K_STREAM_QUALITY_MAX_BITRATE_MBPS: u16 = 120;

pub const K_TABLET_TARGET_INFO_ENCODING_VERSION: u8 = 1;

pub const K_COLOR_PROFILE_ENCODING_VERSION: u8 = 1;
pub const K_COLOR_PROFILE_FLAG_ACK: u8 = 0x01;
pub const K_COLOR_PROFILE_FLAG_FALLBACK_8BIT: u8 = 0x02;

pub const K_MIC_CONTROL_ENCODING_VERSION: u8 = 1;
pub const K_MIC_CONTROL_FLAG_ACK: u8 = 0x01;
pub const K_MIC_CONTROL_FLAG_AEC_NS_ENABLED: u8 = 0x02;
pub const K_MIC_CONTROL_FLAG_PERMISSION_DENIED: u8 = 0x04;
pub const K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE: u8 = 0x08;
pub const K_DEFAULT_MIC_CHANNELS: u8 = 1;
pub const K_DEFAULT_MIC_SAMPLE_RATE_HZ: u32 = 48000;
pub const K_MIN_AUDIO_SAMPLE_RATE_HZ: u32 = 8000;
pub const K_MAX_AUDIO_SAMPLE_RATE_HZ: u32 = 192000;

pub const K_LAN_VIDEO_CONFIG_ENCODING_VERSION: u8 = 1;
pub const K_LAN_VIDEO_CONFIG_FLAG_ACK: u8 = 0x01;
pub const K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP: u8 = 0x02;
pub const K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP: u8 = 0x04;
pub const K_LAN_VIDEO_CONFIG_FLAG_UDP_AUDIO: u8 = 0x08;
pub const K_LAN_VIDEO_CONFIG_VALID_FLAGS_MASK: u8 = K_LAN_VIDEO_CONFIG_FLAG_ACK
    | K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP
    | K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP
    | K_LAN_VIDEO_CONFIG_FLAG_UDP_AUDIO;
pub const K_LAN_MIN_SHARD_PAYLOAD: u16 = 256;
pub const K_LAN_MAX_SHARD_PAYLOAD: u16 = 1400;

pub const K_LAN_TRANSPORT_FEEDBACK_ENCODING_VERSION: u8 = 1;
pub const K_LAN_MAX_LOSS_PPM: u32 = 1_000_000;

pub const K_TEXT_INPUT_ENCODING_VERSION: u8 = 1;
pub const K_TEXT_INPUT_HEADER_SIZE: usize = 4;
pub const K_MAX_TEXT_INPUT_BYTES: usize = 4000;

pub const K_SESSION_READINESS_ENCODING_VERSION: u8 = 1;
pub const K_SESSION_READINESS_BODY_SIZE: usize = 18;
pub const K_READINESS_FLAG_ACK: u8 = 0x01;
pub const K_READINESS_FLAG_VIDEO_MODE: u8 = 0x02;
pub const K_READINESS_FLAG_LEGACY_PEER: u8 = 0x04;

pub const K_INPUT_SHARE_CONTROL_ENCODING_VERSION: u8 = 1;
pub const K_INPUT_SHARE_CONTROL_HEADER_SIZE: usize = 13;
pub const K_MAX_INPUT_SHARE_HOST_IDENTITY_HASH_BYTES: usize = 64;
pub const K_INPUT_SHARE_FLAG_ACK: u8 = 0x01;
pub const K_INPUT_SHARE_FLAG_REQUIRE_ACTIVE_USB_HID: u8 = 0x02;
pub const K_INPUT_SHARE_FLAG_EDGE_CROSSING_ALLOWED: u8 = 0x04;

// Input / Pen / Audio constants.
pub const K_PEN_FLAG_IN_RANGE: u16 = 0x0001;
pub const K_PEN_FLAG_TIP_DOWN: u16 = 0x0002;
pub const K_PEN_FLAG_BARREL_PRIMARY: u16 = 0x0004;
pub const K_PEN_FLAG_BARREL_SECONDARY: u16 = 0x0008;
pub const K_PEN_FLAG_ERASER: u16 = 0x0010;
pub const K_PEN_FLAG_DRAWING_TABLET_SURFACE: u16 = 0x0020;
pub const K_PEN_FLAG_VALID_MASK: u16 = 0x003F;

pub const K_INPUT_FLAG_PRIMARY_BUTTON: u16 = 0x0001;
pub const K_INPUT_FLAG_MULTI_TOUCH_FRAME: u16 = 0x0002;
pub const K_INPUT_FLAG_FRAME_COMMIT: u16 = 0x0004;
pub const K_INPUT_FLAG_TRACKPAD_SURFACE: u16 = 0x0008;
pub const K_INPUT_FLAG_TRACKPAD_BUTTON_EVENT: u16 = 0x0010;
pub const K_INPUT_FLAG_CANVAS_TOUCH: u16 = 0x0020;
pub const K_INPUT_FLAG_CONTACT_COUNT_MASK: u16 = 0x0F00;
pub const K_INPUT_FLAG_CONTACT_COUNT_SHIFT: u16 = 8;

pub const K_KEY_FLAG_DOWN: u16 = 0x0001;
pub const K_KEY_FLAG_REPEAT: u16 = 0x0002;
pub const K_KEY_FLAG_CONSUMER_PAGE: u16 = 0x0004;
pub const K_KEY_FLAG_RELEASE_ALL: u16 = 0x0008;
pub const K_KEY_MOD_SHIFT: u16 = 0x0010;
pub const K_KEY_MOD_CTRL: u16 = 0x0020;
pub const K_KEY_MOD_ALT: u16 = 0x0040;
pub const K_KEY_MOD_META: u16 = 0x0080;
pub const K_KEY_MOD_MASK: u16 = 0x00F0;

pub const K_MOUSE_ACTION_MOVE: u8 = 1;
pub const K_MOUSE_ACTION_BUTTON_DOWN: u8 = 2;
pub const K_MOUSE_ACTION_BUTTON_UP: u8 = 3;
pub const K_MOUSE_ACTION_SCROLL: u8 = 4;
pub const K_MOUSE_ACTION_RELEASE_ALL: u8 = 5;

pub const K_MOUSE_BUTTON_LEFT: u32 = 1;
pub const K_MOUSE_BUTTON_RIGHT: u32 = 2;
pub const K_MOUSE_BUTTON_MIDDLE: u32 = 3;
pub const K_MOUSE_BUTTON_BACK: u32 = 4;
pub const K_MOUSE_BUTTON_FORWARD: u32 = 5;

pub const K_MOUSE_FLAG_RELATIVE: u16 = 0x0001;
pub const K_MOUSE_FLAG_HAS_POSITION: u16 = 0x0002;
pub const K_MOUSE_FLAG_SMOOTH_SCROLL: u16 = 0x0004;
pub const K_MOUSE_FLAG_PRIMARY_SCREEN: u16 = 0x0010;

pub const K_AUDIO_PAYLOAD_HEADER_SIZE: usize = 8;
pub const K_DEFAULT_AUDIO_SAMPLE_RATE_HZ: u32 = 48000;
pub const K_DEFAULT_AUDIO_CHANNELS: u8 = 2;
pub const K_AUDIO_FLAG_UPLINK_MIC: u16 = 0x0001;
pub const K_AUDIO_FLAG_VALID_MASK: u16 = K_AUDIO_FLAG_UPLINK_MIC;

// TouchBar constants.
pub const K_TOUCH_BAR_ENCODING_VERSION: u8 = 1;
pub const K_TOUCH_BAR_FLAG_ACK: u8 = 0x01;
pub const K_TOUCH_BAR_FLAG_PREFER_SUB: u8 = 0x02;
pub const K_TOUCH_BAR_FLAG_PREFER_WORDS: u8 = 0x04;

pub const K_TB_FEAT_SYSTEM_STATE: u16 = 0x0001;
pub const K_TB_FEAT_MEDIA_STATE: u16 = 0x0002;
pub const K_TB_FEAT_LYRICS: u16 = 0x0004;
pub const K_TB_FEAT_MEDIA_ART: u16 = 0x0008;
pub const K_TB_FEAT_SPECTRUM: u16 = 0x0010;
pub const K_TB_FEAT_APP_LIST: u16 = 0x0020;

pub const K_TB_SYS_FLAG_MUTED: u16 = 0x0001;
pub const K_TB_SYS_FLAG_CHARGING: u16 = 0x0002;
pub const K_TB_SYS_FLAG_CAPS_LOCK: u16 = 0x0004;
pub const K_TB_SYS_FLAG_BATTERY_VALID: u16 = 0x0008;
pub const K_TB_SYS_FLAG_BRIGHTNESS_VALID: u16 = 0x0010;
pub const K_TB_SYS_FLAG_VOLUME_VALID: u16 = 0x0020;
pub const K_TB_PERCENT_UNKNOWN: u8 = 0xFF;

pub const K_TB_MEDIA_FLAG_HAS_LYRICS: u16 = 0x0001;
pub const K_TB_MEDIA_FLAG_HAS_ART: u16 = 0x0002;
pub const K_TB_MEDIA_FLAG_CAN_SEEK: u16 = 0x0004;
pub const K_TB_MEDIA_FLAG_CAN_NEXT: u16 = 0x0008;
pub const K_TB_MEDIA_FLAG_CAN_PREV: u16 = 0x0010;
pub const K_TB_MEDIA_FLAG_IS_LIVE_STREAM: u16 = 0x0020;

pub const K_TB_LYRIC_FLAG_HAS_WORD_TIMING: u8 = 0x01;
pub const K_TB_LYRIC_FLAG_IS_INSTRUMENTAL: u8 = 0x02;
pub const K_TB_LYRIC_FLAG_IS_PLAIN_FALLBACK: u8 = 0x04;
pub const K_TB_MAX_LYRIC_WORD_SPANS: usize = 128;

pub const K_TB_MAX_MEDIA_ART_BYTES: usize = 3800;

pub const K_TB_SPECTRUM_FLAG_SILENT: u8 = 0x01;
pub const K_TB_MAX_SPECTRUM_BANDS: usize = 32;

pub const K_TB_MAX_ACTION_PAYLOAD_BYTES: usize = 1024;

pub const K_TB_MAX_APP_LIST_ENTRIES: usize = 12;
pub const K_TB_APP_FLAG_ACTIVE: u8 = 0x01;
pub const K_TB_APP_FLAG_HAS_BADGE: u8 = 0x02;

// ClipboardSync constants.
pub const K_CLIPBOARD_SYNC_ENCODING_VERSION: u8 = 1;
pub const K_CLIPBOARD_FLAG_ACK: u8 = 0x01;
pub const K_CLIPBOARD_RESERVED_FLAGS_MASK: u8 = !K_CLIPBOARD_FLAG_ACK;
pub const K_CLIPBOARD_MAX_UTF8_BYTES: usize = 65536;
pub const K_CLIPBOARD_MAX_CHUNK_BYTES: usize = 3800;
pub const K_CLIPBOARD_MAX_CHUNKS: u8 = 18;
pub const K_CLIPBOARD_HEADER_SIZE: usize = 16;

// --- Core enums ---

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum MessageType {
    Video = 0x01,
    Audio = 0x02,
    Input = 0x03,
    Control = 0x04,
    Clock = 0x05,
}

impl MessageType {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            0x01 => Some(Self::Video),
            0x02 => Some(Self::Audio),
            0x03 => Some(Self::Input),
            0x04 => Some(Self::Control),
            0x05 => Some(Self::Clock),
            _ => None,
        }
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum ControlOpcode {
    ClientHello = 0x01,
    StreamPrepare = 0x02,
    StreamReady = 0x03,
    StreamCommit = 0x04,
    StreamCommitted = 0x05,
    Pause = 0x06,
    PauseAck = 0x07,
    Resume = 0x08,
    Heartbeat = 0x09,
    RequestIdr = 0x0A,
    ProtocolError = 0x0B,
    SetWorkMode = 0x0C,
    SetStreamQuality = 0x0D,
    TabletTargetInfo = 0x0E,
    // 0x0F reserved / undefined for core stream control.
    TouchBarSubscribe = 0x10,
    TouchBarSystemState = 0x11,
    TouchBarMediaState = 0x12,
    TouchBarLyricState = 0x13,
    TouchBarMediaArt = 0x14,
    TouchBarSpectrum = 0x15,
    TouchBarAction = 0x16,
    TouchBarAppList = 0x17,
    ClipboardSync = 0x18,
    MicControl = 0x19,
    SetColorProfile = 0x1A,
    LanVideoConfig = 0x1B,
    LanTransportFeedback = 0x1C,
    TextInput = 0x1D,
    SessionReadiness = 0x1E,
    InputShareControl = 0x1F,
}

impl ControlOpcode {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            0x01 => Some(Self::ClientHello),
            0x02 => Some(Self::StreamPrepare),
            0x03 => Some(Self::StreamReady),
            0x04 => Some(Self::StreamCommit),
            0x05 => Some(Self::StreamCommitted),
            0x06 => Some(Self::Pause),
            0x07 => Some(Self::PauseAck),
            0x08 => Some(Self::Resume),
            0x09 => Some(Self::Heartbeat),
            0x0A => Some(Self::RequestIdr),
            0x0B => Some(Self::ProtocolError),
            0x0C => Some(Self::SetWorkMode),
            0x0D => Some(Self::SetStreamQuality),
            0x0E => Some(Self::TabletTargetInfo),
            // 0x0F intentionally undefined.
            0x10 => Some(Self::TouchBarSubscribe),
            0x11 => Some(Self::TouchBarSystemState),
            0x12 => Some(Self::TouchBarMediaState),
            0x13 => Some(Self::TouchBarLyricState),
            0x14 => Some(Self::TouchBarMediaArt),
            0x15 => Some(Self::TouchBarSpectrum),
            0x16 => Some(Self::TouchBarAction),
            0x17 => Some(Self::TouchBarAppList),
            0x18 => Some(Self::ClipboardSync),
            0x19 => Some(Self::MicControl),
            0x1A => Some(Self::SetColorProfile),
            0x1B => Some(Self::LanVideoConfig),
            0x1C => Some(Self::LanTransportFeedback),
            0x1D => Some(Self::TextInput),
            0x1E => Some(Self::SessionReadiness),
            0x1F => Some(Self::InputShareControl),
            _ => None,
        }
    }
}

#[must_use]
pub const fn is_touch_bar_opcode(opcode: ControlOpcode) -> bool {
    let raw = opcode as u8;
    raw >= ControlOpcode::TouchBarSubscribe as u8 && raw <= ControlOpcode::TouchBarAppList as u8
}

#[repr(u32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum ErrorCode {
    #[default]
    None,
    TruncatedHeader,
    InvalidMagic,
    UnsupportedVersion,
    UnsupportedMessageType,
    InvalidFlags,
    InvalidFragmentation,
    PayloadTooLarge,
    EmptyVideoFragment,
    InvalidSessionNonce,
    InvalidVideoStreamId,
    SessionMismatch,
    VideoStreamMismatch,
    DuplicateFragment,
    FragmentMetadataMismatch,
    InterleavedFrame,
    OutOfOrderFrame,
    SequenceDiscontinuity,
    RecoveryIdMissing,
    InvalidControlPayload,
    UnsupportedControlOpcode,
    InvalidLocalArgument,
}

#[repr(u32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum ErrorAction {
    #[default]
    None,
    DiscardMessage,
    RequestRecovery,
    ResetStream,
    RejectLocalArgument,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct ProtocolError {
    pub code: ErrorCode,
    pub action: ErrorAction,
    pub detail: &'static str,
}

impl std::fmt::Display for ProtocolError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{:?} ({:?}): {}", self.code, self.action, self.detail)
    }
}

impl std::error::Error for ProtocolError {}

pub type ProtocolResult<T> = std::result::Result<T, ProtocolError>;

const fn proto_err(code: ErrorCode, action: ErrorAction, detail: &'static str) -> ProtocolError {
    ProtocolError {
        code,
        action,
        detail,
    }
}

// --- Wire header / packet / control / video ---

#[repr(C)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Header {
    pub magic: [u8; 2],
    pub version: u8,
    pub msg_type: u8,
    pub flags: u16,
    pub fragment_index: u8,
    pub fragment_total: u8,
    pub session_nonce: u32,
    pub video_stream_id: u32,
    pub seq: u32,
    pub payload_len: u32,
    pub timestamp_us: u64,
}

impl Default for Header {
    fn default() -> Self {
        Self {
            magic: *b"DM",
            version: K_WIRE_VERSION,
            msg_type: 0,
            flags: 0,
            fragment_index: 0,
            fragment_total: 1,
            session_nonce: 0,
            video_stream_id: 0,
            seq: 0,
            payload_len: 0,
            timestamp_us: 0,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct Packet {
    pub header: Header,
    pub payload: Vec<u8>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ControlMessage {
    pub opcode: ControlOpcode,
    pub proto_rev: u32,
    pub config_id: u32,
    pub body: Vec<u8>,
}

impl Default for ControlMessage {
    fn default() -> Self {
        Self {
            opcode: ControlOpcode::ClientHello,
            proto_rev: 0,
            config_id: 0,
            body: Vec::new(),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct VideoFrameToSend {
    pub session_nonce: u32,
    pub video_stream_id: u32,
    pub seq: u32,
    pub timestamp_us: u64,
    pub flags: u16,
    pub recovery_id: Option<u32>,
    pub payload: Vec<u8>,
}

// --- Session / capability / mode enums ---

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum WorkMode {
    #[default]
    ExtendedDisplay = 1,
    KeyboardTrackpad = 2,
    MirrorDisplay = 3,
    DrawingTablet = 4,
    InputShare = 5,
}

impl WorkMode {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            1 => Some(Self::ExtendedDisplay),
            2 => Some(Self::KeyboardTrackpad),
            3 => Some(Self::MirrorDisplay),
            4 => Some(Self::DrawingTablet),
            5 => Some(Self::InputShare),
            _ => None,
        }
    }
}

#[must_use]
pub const fn work_mode_name(mode: WorkMode) -> &'static str {
    match mode {
        WorkMode::ExtendedDisplay => "extended_display",
        WorkMode::KeyboardTrackpad => "keyboard_trackpad",
        WorkMode::MirrorDisplay => "mirror_display",
        WorkMode::DrawingTablet => "drawing_tablet",
        WorkMode::InputShare => "input_share",
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum HostOs {
    #[default]
    Unknown = 0,
    MacOS = 1,
    Windows = 2,
}

impl HostOs {
    #[must_use]
    pub const fn from_u8(value: u8) -> Self {
        match value {
            1 => Self::MacOS,
            2 => Self::Windows,
            _ => Self::Unknown,
        }
    }
}

#[must_use]
pub const fn host_os_name(os: HostOs) -> &'static str {
    match os {
        HostOs::Unknown => "unknown",
        HostOs::MacOS => "macos",
        HostOs::Windows => "windows",
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum TrackpadBackend {
    #[default]
    Unknown = 0,
    NativeVirtualHid = 1,
    QuartzCompatible = 2,
    SimulatedPhysics = 3,
}

impl TrackpadBackend {
    #[must_use]
    pub const fn from_u8(value: u8) -> Self {
        match value {
            1 => Self::NativeVirtualHid,
            2 => Self::QuartzCompatible,
            3 => Self::SimulatedPhysics,
            _ => Self::Unknown,
        }
    }
}

#[must_use]
pub const fn trackpad_backend_name(backend: TrackpadBackend) -> &'static str {
    match backend {
        TrackpadBackend::Unknown => "unknown",
        TrackpadBackend::NativeVirtualHid => "native_virtual_hid",
        TrackpadBackend::QuartzCompatible => "quartz_compatible",
        TrackpadBackend::SimulatedPhysics => "simulated_physics",
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum ClientPlatform {
    #[default]
    Unknown = 0,
    HarmonyOS = 1,
    Android = 2,
    MacOS = 3,
    Windows = 4,
}

impl ClientPlatform {
    #[must_use]
    pub const fn from_u8(value: u8) -> Self {
        match value {
            1 => Self::HarmonyOS,
            2 => Self::Android,
            3 => Self::MacOS,
            4 => Self::Windows,
            _ => Self::Unknown,
        }
    }
}

#[must_use]
pub const fn client_platform_name(platform: ClientPlatform) -> &'static str {
    match platform {
        ClientPlatform::HarmonyOS => "harmonyos",
        ClientPlatform::Android => "android",
        ClientPlatform::MacOS => "macos",
        ClientPlatform::Windows => "windows",
        ClientPlatform::Unknown => "unknown",
    }
}

#[must_use]
pub const fn encode_client_platform(platform: ClientPlatform) -> u32 {
    platform as u32
}

#[must_use]
pub const fn decode_client_platform(raw: u32) -> ClientPlatform {
    ClientPlatform::from_u8((raw & 0xFF) as u8)
}

#[must_use]
pub const fn client_supports_extended_prepare(raw: u32) -> bool {
    (raw & K_CLIENT_CONFIG_FLAG_EXTENDED_PREPARE) != 0
}

#[must_use]
pub const fn client_supports_clipboard_sync(raw: u32) -> bool {
    (raw & K_CLIENT_CONFIG_FLAG_CLIPBOARD_SYNC) != 0
}

#[must_use]
pub const fn client_supports_readiness_feedback(raw: u32) -> bool {
    (raw & K_CLIENT_CONFIG_FLAG_READINESS_FEEDBACK) != 0
}

#[must_use]
pub const fn client_supports_input_share(raw: u32) -> bool {
    (raw & K_CLIENT_CONFIG_FLAG_INPUT_SHARE) != 0
}

#[must_use]
pub const fn supports_readiness_feedback(host_caps: u16, peer_caps: u16) -> bool {
    (host_caps & K_INPUT_CAP_READINESS_FEEDBACK) != 0
        && (peer_caps & K_INPUT_CAP_READINESS_FEEDBACK) != 0
}

#[must_use]
pub const fn supports_input_share_protocol(host_caps: u16, peer_caps: u16) -> bool {
    (host_caps & K_INPUT_CAP_INPUT_SHARE) != 0 && (peer_caps & K_INPUT_CAP_INPUT_SHARE) != 0
}

#[must_use]
pub const fn sanitize_outgoing_work_mode(
    mode: WorkMode,
    peer_supports_input_share: bool,
) -> Option<WorkMode> {
    if matches!(mode, WorkMode::InputShare) && !peer_supports_input_share {
        None
    } else {
        Some(mode)
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum VideoEncoder {
    #[default]
    H264 = 1,
    Hevc = 2,
}

impl VideoEncoder {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            1 => Some(Self::H264),
            2 => Some(Self::Hevc),
            _ => None,
        }
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum PixelFormat {
    #[default]
    Nv12 = 1,
    P010 = 2,
    Bgra8 = 3,
}

impl PixelFormat {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            1 => Some(Self::Nv12),
            2 => Some(Self::P010),
            3 => Some(Self::Bgra8),
            _ => None,
        }
    }
}

#[must_use]
pub const fn is_pixel_format_compatible_with_encoder(
    encoder: VideoEncoder,
    format: PixelFormat,
) -> bool {
    !matches!(format, PixelFormat::P010) || matches!(encoder, VideoEncoder::Hevc)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct HostCapabilities {
    pub host_os: HostOs,
    pub trackpad_backend: TrackpadBackend,
    pub input_capabilities: u16,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct SetWorkModeMessage {
    pub mode: WorkMode,
    pub flags: u8,
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum StreamQualityPreset {
    #[default]
    Standard = 0,
    TextSharp = 1,
}

impl StreamQualityPreset {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            0 => Some(Self::Standard),
            1 => Some(Self::TextSharp),
            _ => None,
        }
    }
}

#[must_use]
pub const fn stream_quality_preset_name(preset: StreamQualityPreset) -> &'static str {
    match preset {
        StreamQualityPreset::Standard => "standard",
        StreamQualityPreset::TextSharp => "text_sharp",
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum StreamChromaHint {
    #[default]
    Auto420 = 0,
    Prefer444 = 1,
}

impl StreamChromaHint {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            0 => Some(Self::Auto420),
            1 => Some(Self::Prefer444),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct StreamQualityMessage {
    pub preset: StreamQualityPreset,
    pub chroma_hint: StreamChromaHint,
    pub max_bitrate_mbps: u16,
    pub flags: u8,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct TabletTargetInfoMessage {
    pub flags: u8,
    pub target_width_px: u32,
    pub target_height_px: u32,
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum ColorProfileMode {
    #[default]
    Auto = 0,
    StandardSrgb = 1,
    DisplayP3 = 2,
}

impl ColorProfileMode {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            0 => Some(Self::Auto),
            1 => Some(Self::StandardSrgb),
            2 => Some(Self::DisplayP3),
            _ => None,
        }
    }
}

#[must_use]
pub const fn color_profile_mode_name(mode: ColorProfileMode) -> &'static str {
    match mode {
        ColorProfileMode::Auto => "auto",
        ColorProfileMode::StandardSrgb => "standard_srgb",
        ColorProfileMode::DisplayP3 => "display_p3",
    }
}

/// Dynamic range mode at wire offset 3 of `SetColorProfile` (0x1A).
///
/// Wraps the raw `u8` so unknown future values are preserved verbatim across
/// decode and re-encode without loss.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct DynamicRangeMode(pub u8);

impl DynamicRangeMode {
    pub const SDR_8_BIT: Self = Self(0);
    pub const SDR_10_BIT: Self = Self(1);
    pub const HDR10_PQ: Self = Self(2);

    #[must_use]
    pub const fn from_u8(value: u8) -> Self {
        Self(value)
    }

    #[must_use]
    pub const fn as_u8(self) -> u8 {
        self.0
    }
}

#[must_use]
pub const fn is_known_dynamic_range_mode(mode: DynamicRangeMode) -> bool {
    mode.0 <= DynamicRangeMode::HDR10_PQ.0
}

#[must_use]
pub const fn dynamic_range_mode_name(mode: DynamicRangeMode) -> &'static str {
    match mode.0 {
        0 => "sdr_8bit",
        1 => "sdr_10bit",
        2 => "hdr10_pq",
        _ => "unknown",
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct EffectiveDynamicRange {
    pub mode: DynamicRangeMode,
    pub fallback_8bit: bool,
}

#[must_use]
pub const fn effective_dynamic_range_mode(
    requested: DynamicRangeMode,
    peer_supports_hdr10: bool,
    active_encoder: VideoEncoder,
    active_pixel_format: PixelFormat,
) -> EffectiveDynamicRange {
    if requested.0 == DynamicRangeMode::SDR_8_BIT.0 {
        return EffectiveDynamicRange {
            mode: DynamicRangeMode::SDR_8_BIT,
            fallback_8bit: false,
        };
    }
    if !is_known_dynamic_range_mode(requested)
        || !peer_supports_hdr10
        || !matches!(active_encoder, VideoEncoder::Hevc)
        || !matches!(active_pixel_format, PixelFormat::P010)
    {
        return EffectiveDynamicRange {
            mode: DynamicRangeMode::SDR_8_BIT,
            fallback_8bit: true,
        };
    }
    EffectiveDynamicRange {
        mode: requested,
        fallback_8bit: false,
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct ColorProfileMessage {
    pub flags: u8,
    pub color_mode: ColorProfileMode,
    pub dynamic_range_mode: DynamicRangeMode,
}

#[must_use]
pub const fn sanitize_outgoing_color_profile(
    mut message: ColorProfileMessage,
    peer_supports_hdr10: bool,
) -> ColorProfileMessage {
    if !peer_supports_hdr10 {
        message.dynamic_range_mode = DynamicRangeMode::SDR_8_BIT;
    }
    message
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum MicControlCommand {
    #[default]
    Start = 1,
    Stop = 2,
    Mute = 3,
    Unmute = 4,
    StatusReport = 5,
}

impl MicControlCommand {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            1 => Some(Self::Start),
            2 => Some(Self::Stop),
            3 => Some(Self::Mute),
            4 => Some(Self::Unmute),
            5 => Some(Self::StatusReport),
            _ => None,
        }
    }
}

#[must_use]
pub const fn mic_control_command_name(command: MicControlCommand) -> &'static str {
    match command {
        MicControlCommand::Start => "start",
        MicControlCommand::Stop => "stop",
        MicControlCommand::Mute => "mute",
        MicControlCommand::Unmute => "unmute",
        MicControlCommand::StatusReport => "status_report",
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct MicControlMessage {
    pub command: MicControlCommand,
    pub flags: u8,
    pub channels: u8,
    pub sample_rate_hz: u32,
}

impl Default for MicControlMessage {
    fn default() -> Self {
        Self {
            command: MicControlCommand::Start,
            flags: 0,
            channels: K_DEFAULT_MIC_CHANNELS,
            sample_rate_hz: K_DEFAULT_MIC_SAMPLE_RATE_HZ,
        }
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum LanFecMode {
    #[default]
    Auto = 0,
    Off = 1,
    High = 2,
}

impl LanFecMode {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            0 => Some(Self::Auto),
            1 => Some(Self::Off),
            2 => Some(Self::High),
            _ => None,
        }
    }
}

#[must_use]
pub const fn lan_fec_mode_name(mode: LanFecMode) -> &'static str {
    match mode {
        LanFecMode::Auto => "auto",
        LanFecMode::Off => "off",
        LanFecMode::High => "high",
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct LanVideoConfigMessage {
    pub version: u8,
    pub flags: u8,
    pub udp_port: u16,
    pub max_shard_payload: u16,
    pub fec_mode: LanFecMode,
    pub key_epoch: u8,
    pub video_stream_id: u32,
}

impl Default for LanVideoConfigMessage {
    fn default() -> Self {
        Self {
            version: K_LAN_VIDEO_CONFIG_ENCODING_VERSION,
            flags: 0,
            udp_port: 0,
            max_shard_payload: 1200,
            fec_mode: LanFecMode::Auto,
            key_epoch: 0,
            video_stream_id: 0,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct LanTransportFeedbackMessage {
    pub version: u8,
    pub flags: u8,
    pub rtt_us: u32,
    pub jitter_us: u32,
    pub loss_ppm: u32,
    pub fec_recovered_frames: u32,
    pub unrecoverable_frames: u32,
    pub rx_bitrate_kbps: u32,
}

impl Default for LanTransportFeedbackMessage {
    fn default() -> Self {
        Self {
            version: K_LAN_TRANSPORT_FEEDBACK_ENCODING_VERSION,
            flags: 0,
            rtt_us: 0,
            jitter_us: 0,
            loss_ppm: 0,
            fec_recovered_frames: 0,
            unrecoverable_frames: 0,
            rx_bitrate_kbps: 0,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct TextInputMessage {
    pub text: String,
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum ReadinessStage {
    #[default]
    Waiting = 0,
    PacketsReceived = 1,
    DecodedOutput = 2,
    RenderCommitted = 3,
    SystemPresented = 4,
    InputChannelReady = 5,
    PeerUnsupported = 6,
    Failed = 7,
}

impl ReadinessStage {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            0 => Some(Self::Waiting),
            1 => Some(Self::PacketsReceived),
            2 => Some(Self::DecodedOutput),
            3 => Some(Self::RenderCommitted),
            4 => Some(Self::SystemPresented),
            5 => Some(Self::InputChannelReady),
            6 => Some(Self::PeerUnsupported),
            7 => Some(Self::Failed),
            _ => None,
        }
    }
}

#[must_use]
pub const fn readiness_stage_name(stage: ReadinessStage) -> &'static str {
    match stage {
        ReadinessStage::Waiting => "waiting",
        ReadinessStage::PacketsReceived => "packets_received",
        ReadinessStage::DecodedOutput => "decoded_output",
        ReadinessStage::RenderCommitted => "render_committed",
        ReadinessStage::SystemPresented => "system_presented",
        ReadinessStage::InputChannelReady => "input_channel_ready",
        ReadinessStage::PeerUnsupported => "peer_unsupported",
        ReadinessStage::Failed => "failed",
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct SessionReadinessMessage {
    pub version: u8,
    pub work_mode: WorkMode,
    pub stage: ReadinessStage,
    pub flags: u8,
    pub video_stream_id: u32,
    pub surface_generation: u32,
    pub config_generation: u32,
    pub reason_code: u16,
}

impl Default for SessionReadinessMessage {
    fn default() -> Self {
        Self {
            version: K_SESSION_READINESS_ENCODING_VERSION,
            work_mode: WorkMode::ExtendedDisplay,
            stage: ReadinessStage::Waiting,
            flags: 0,
            video_stream_id: 0,
            surface_generation: 0,
            config_generation: 0,
            reason_code: 0,
        }
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum InputShareAction {
    #[default]
    CapabilityProbe = 1,
    RequestConsent = 2,
    ConsentGrantOnce = 3,
    ConsentGrantAlways = 4,
    ConsentDeny = 5,
    Revoke = 6,
    FocusEnter = 7,
    FocusLeave = 8,
    EmergencyStop = 9,
    Heartbeat = 10,
    StatusSync = 11,
}

impl InputShareAction {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            1 => Some(Self::CapabilityProbe),
            2 => Some(Self::RequestConsent),
            3 => Some(Self::ConsentGrantOnce),
            4 => Some(Self::ConsentGrantAlways),
            5 => Some(Self::ConsentDeny),
            6 => Some(Self::Revoke),
            7 => Some(Self::FocusEnter),
            8 => Some(Self::FocusLeave),
            9 => Some(Self::EmergencyStop),
            10 => Some(Self::Heartbeat),
            11 => Some(Self::StatusSync),
            _ => None,
        }
    }
}

#[must_use]
pub const fn input_share_action_name(action: InputShareAction) -> &'static str {
    match action {
        InputShareAction::CapabilityProbe => "capability_probe",
        InputShareAction::RequestConsent => "request_consent",
        InputShareAction::ConsentGrantOnce => "consent_grant_once",
        InputShareAction::ConsentGrantAlways => "consent_grant_always",
        InputShareAction::ConsentDeny => "consent_deny",
        InputShareAction::Revoke => "revoke",
        InputShareAction::FocusEnter => "focus_enter",
        InputShareAction::FocusLeave => "focus_leave",
        InputShareAction::EmergencyStop => "emergency_stop",
        InputShareAction::Heartbeat => "heartbeat",
        InputShareAction::StatusSync => "status_sync",
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct InputShareControlMessage {
    pub version: u8,
    pub action: InputShareAction,
    pub flags: u8,
    pub auth_generation: u32,
    pub lease_ttl_ms: u32,
    pub reason_code: u16,
    pub host_identity_hash: String,
}

impl Default for InputShareControlMessage {
    fn default() -> Self {
        Self {
            version: K_INPUT_SHARE_CONTROL_ENCODING_VERSION,
            action: InputShareAction::CapabilityProbe,
            flags: 0,
            auth_generation: 0,
            lease_ttl_ms: 0,
            reason_code: 0,
            host_identity_hash: String::new(),
        }
    }
}

// --- DisplayResolution / CapabilitySet / StreamProfile / StreamPrepareBody ---

#[must_use]
pub const fn decode_refresh_hz(raw: u16) -> f64 {
    if raw == 0 {
        return 0.0;
    }
    if raw >= K_REFRESH_HZ_CENTI_THRESHOLD {
        (raw as f64) / 100.0
    } else {
        raw as f64
    }
}

#[must_use]
pub fn encode_refresh_hz(hz: f64) -> u16 {
    if hz.is_nan() || hz <= 0.0 {
        return 0;
    }
    let rounded_int = hz.round();
    if (hz - rounded_int).abs() < 0.005
        && rounded_int >= 1.0
        && rounded_int < (K_REFRESH_HZ_CENTI_THRESHOLD as f64)
    {
        return rounded_int as u16;
    }
    let centi = (hz * 100.0).round();
    if centi >= (K_REFRESH_HZ_CENTI_THRESHOLD as f64) && centi <= 65535.0 {
        return centi as u16;
    }
    rounded_int.clamp(1.0, 999.0) as u16
}

#[must_use]
pub fn format_refresh_hz(raw: u16) -> String {
    if raw == 0 {
        return "0".to_string();
    }
    if raw < K_REFRESH_HZ_CENTI_THRESHOLD {
        return raw.to_string();
    }
    let whole = raw / 100;
    let frac = raw % 100;
    if frac == 0 {
        whole.to_string()
    } else if frac.is_multiple_of(10) {
        format!("{whole}.{}", frac / 10)
    } else {
        format!("{whole}.{frac:02}")
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct DisplayResolution {
    pub width: u16,
    pub height: u16,
    pub refresh_hz: u16,
}

impl Default for DisplayResolution {
    fn default() -> Self {
        Self {
            width: 0,
            height: 0,
            refresh_hz: 60,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct CapabilitySet {
    pub encoders: Vec<VideoEncoder>,
    pub pixel_formats: Vec<PixelFormat>,
    pub resolutions: Vec<DisplayResolution>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct StreamProfile {
    pub encoder: VideoEncoder,
    pub pixel_format: PixelFormat,
    pub resolution: DisplayResolution,
}

#[must_use]
pub const fn is_stream_profile_compatible(profile: &StreamProfile) -> bool {
    is_pixel_format_compatible_with_encoder(profile.encoder, profile.pixel_format)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct DecodedStreamPrepare {
    pub profile: StreamProfile,
    pub host_capabilities: Option<HostCapabilities>,
}

// --- Input / Pen / Audio ---

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum InputKind {
    TouchDown = 1,
    #[default]
    TouchMove = 2,
    TouchUp = 3,
    TouchCancel = 4,
    Scroll = 5,
    Key = 6,
    Pen = 7,
    Mouse = 8,
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum PenPhase {
    HoverEnter = 1,
    #[default]
    HoverMove = 2,
    HoverExit = 3,
    Down = 4,
    Move = 5,
    Up = 6,
    Cancel = 7,
}

impl PenPhase {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            1 => Some(Self::HoverEnter),
            2 => Some(Self::HoverMove),
            3 => Some(Self::HoverExit),
            4 => Some(Self::Down),
            5 => Some(Self::Move),
            6 => Some(Self::Up),
            7 => Some(Self::Cancel),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct InputEvent {
    pub kind: InputKind,
    pub pointer_id: u8,
    pub flags: u16,
    pub x: f32,
    pub y: f32,
    pub dx: f32,
    pub dy: f32,
    pub keycode: u32,
    /// Monotonic client microsecond timestamp carried in `Header.timestamp_us`
    /// (not appended to the 28-byte wire payload).
    pub timestamp_us: u64,
}

/// Returns `true` for touch contact event kinds whose flags use the multi-touch
/// framing namespace (`K_INPUT_FLAG_MULTI_TOUCH_FRAME` / `K_INPUT_FLAG_FRAME_COMMIT`).
///
/// Non-touch kinds (notably `InputKind::Key`) reuse bits `0x0002` and `0x0004` for
/// unrelated flags (`K_KEY_FLAG_REPEAT`, `K_KEY_FLAG_CONSUMER_PAGE`).
#[must_use]
pub const fn is_touch_input_kind(kind: InputKind) -> bool {
    matches!(
        kind,
        InputKind::TouchDown | InputKind::TouchMove | InputKind::TouchUp | InputKind::TouchCancel
    )
}

/// Returns `true` when `ev` belongs to a multi-touch contact frame.
#[must_use]
pub const fn is_multi_touch_frame_event(ev: &InputEvent) -> bool {
    is_touch_input_kind(ev.kind) && (ev.flags & K_INPUT_FLAG_MULTI_TOUCH_FRAME) != 0
}

/// Returns `true` when `ev` commits a multi-touch contact frame.
#[must_use]
pub const fn is_multi_touch_frame_commit(ev: &InputEvent) -> bool {
    is_multi_touch_frame_event(ev) && (ev.flags & K_INPUT_FLAG_FRAME_COMMIT) != 0
}

/// Returns `true` for events whose eviction could leave a touch contact,
/// mouse button, or keyboard key/modifier stuck down on the host.
#[must_use]
pub const fn is_critical_release_input_event(ev: &InputEvent) -> bool {
    match ev.kind {
        InputKind::TouchUp | InputKind::TouchCancel => true,
        InputKind::Key => {
            (ev.flags & K_KEY_FLAG_DOWN) == 0 || (ev.flags & K_KEY_FLAG_RELEASE_ALL) != 0
        }
        InputKind::Mouse => matches!(
            ev.pointer_id,
            K_MOUSE_ACTION_BUTTON_UP | K_MOUSE_ACTION_RELEASE_ALL
        ),
        _ => false,
    }
}

/// Returns `true` for continuous motion/scroll input events that can be
/// coalesced or shed before critical press/release transitions on backlog.
#[must_use]
pub const fn is_coalescable_input_event(ev: &InputEvent) -> bool {
    match ev.kind {
        InputKind::TouchMove | InputKind::Scroll => true,
        InputKind::Mouse => {
            matches!(ev.pointer_id, K_MOUSE_ACTION_MOVE | K_MOUSE_ACTION_SCROLL)
        }
        _ => false,
    }
}

/// Attempts to fold a consecutive `next` mouse move or mouse scroll event into
/// `prev` in-place:
/// - Absolute mouse move (`!K_MOUSE_FLAG_RELATIVE`): replaces coordinates with latest.
/// - Relative mouse move (`K_MOUSE_FLAG_RELATIVE`): accumulates `dx`/`dy`.
/// - Mouse scroll (`K_MOUSE_ACTION_SCROLL`) with matching flags/buttons: accumulates `dx`/`dy`.
///
/// Returns `true` if `next` was folded into `prev`.
#[must_use]
pub fn try_coalesce_mouse_input_event(prev: &mut InputEvent, next: &InputEvent) -> bool {
    if prev.kind != InputKind::Mouse || next.kind != InputKind::Mouse {
        return false;
    }
    if prev.pointer_id != next.pointer_id
        || prev.flags != next.flags
        || prev.keycode != next.keycode
    {
        return false;
    }
    match next.pointer_id {
        K_MOUSE_ACTION_MOVE => {
            if (next.flags & K_MOUSE_FLAG_RELATIVE) != 0 {
                let sum_dx = prev.dx + next.dx;
                let sum_dy = prev.dy + next.dy;
                if !sum_dx.is_finite() || !sum_dy.is_finite() {
                    return false;
                }
                prev.dx = sum_dx;
                prev.dy = sum_dy;
                if (next.flags & K_MOUSE_FLAG_HAS_POSITION) != 0 {
                    prev.x = next.x;
                    prev.y = next.y;
                }
            } else {
                prev.x = next.x;
                prev.y = next.y;
                prev.dx = next.dx;
                prev.dy = next.dy;
            }
            prev.timestamp_us = next.timestamp_us;
            true
        }
        K_MOUSE_ACTION_SCROLL => {
            let sum_dx = prev.dx + next.dx;
            let sum_dy = prev.dy + next.dy;
            if !sum_dx.is_finite() || !sum_dy.is_finite() {
                return false;
            }
            prev.dx = sum_dx;
            prev.dy = sum_dy;
            if (next.flags & K_MOUSE_FLAG_HAS_POSITION) != 0 {
                prev.x = next.x;
                prev.y = next.y;
            }
            prev.timestamp_us = next.timestamp_us;
            true
        }
        _ => false,
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Default)]
pub struct PenInputEvent {
    pub phase: PenPhase,
    pub flags: u16,
    pub x: f32,
    pub y: f32,
    pub pressure: f32,
    pub tilt_x: f32,
    pub tilt_y: f32,
    pub twist: f32,
    /// Monotonic client microsecond timestamp carried in `Header.timestamp_us`
    /// (not appended to the 32-byte wire payload).
    pub timestamp_us: u64,
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum AudioCodec {
    #[default]
    PcmS16Le = 1,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AudioFrame {
    pub codec: AudioCodec,
    pub channels: u8,
    pub flags: u16,
    pub sample_rate_hz: u32,
    pub data: Vec<u8>,
}

impl Default for AudioFrame {
    fn default() -> Self {
        Self {
            codec: AudioCodec::PcmS16Le,
            channels: K_DEFAULT_AUDIO_CHANNELS,
            flags: 0,
            sample_rate_hz: K_DEFAULT_AUDIO_SAMPLE_RATE_HZ,
            data: Vec::new(),
        }
    }
}

// --- TouchBar types ---

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct TouchBarSubscribeMessage {
    pub flags: u8,
    pub feature_mask: u16,
    pub spectrum_hz: u8,
    pub spectrum_bands: u8,
    pub art_max_px: u8,
    pub system_stats_hz: u8,
}

impl Default for TouchBarSubscribeMessage {
    fn default() -> Self {
        Self {
            flags: 0,
            feature_mask: 0,
            spectrum_hz: 24,
            spectrum_bands: 16,
            art_max_px: 64,
            system_stats_hz: 1,
        }
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum TouchBarAppCategory {
    #[default]
    General = 0,
    Ide = 1,
    Browser = 2,
    Terminal = 3,
    Media = 4,
    Design = 5,
    Office = 6,
    Chat = 7,
}

impl TouchBarAppCategory {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            0 => Some(Self::General),
            1 => Some(Self::Ide),
            2 => Some(Self::Browser),
            3 => Some(Self::Terminal),
            4 => Some(Self::Media),
            5 => Some(Self::Design),
            6 => Some(Self::Office),
            7 => Some(Self::Chat),
            _ => None,
        }
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum TouchBarImeMode {
    #[default]
    Unknown = 0,
    Ascii = 1,
    Zh = 2,
    Ja = 3,
    Ko = 4,
    Other = 5,
}

impl TouchBarImeMode {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            0 => Some(Self::Unknown),
            1 => Some(Self::Ascii),
            2 => Some(Self::Zh),
            3 => Some(Self::Ja),
            4 => Some(Self::Ko),
            5 => Some(Self::Other),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TouchBarSystemStateMessage {
    pub app_category: TouchBarAppCategory,
    pub state_flags: u16,
    pub volume_pct: u8,
    pub brightness_pct: u8,
    pub cpu_pct: u8,
    pub mem_pct: u8,
    pub battery_pct: u8,
    pub ime_mode: TouchBarImeMode,
    pub host_epoch_ms: u64,
    pub app_id: String,
    pub app_name: String,
    pub ime_label: String,
}

impl Default for TouchBarSystemStateMessage {
    fn default() -> Self {
        Self {
            app_category: TouchBarAppCategory::General,
            state_flags: 0,
            volume_pct: K_TB_PERCENT_UNKNOWN,
            brightness_pct: K_TB_PERCENT_UNKNOWN,
            cpu_pct: 0,
            mem_pct: 0,
            battery_pct: K_TB_PERCENT_UNKNOWN,
            ime_mode: TouchBarImeMode::Unknown,
            host_epoch_ms: 0,
            app_id: String::new(),
            app_name: String::new(),
            ime_label: String::new(),
        }
    }
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum TouchBarPlaybackState {
    #[default]
    Stopped = 0,
    Playing = 1,
    Paused = 2,
    Buffering = 3,
}

impl TouchBarPlaybackState {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            0 => Some(Self::Stopped),
            1 => Some(Self::Playing),
            2 => Some(Self::Paused),
            3 => Some(Self::Buffering),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct TouchBarMediaStateMessage {
    pub playback_state: TouchBarPlaybackState,
    pub media_flags: u16,
    pub track_id: u32,
    pub duration_ms: u32,
    pub position_ms: u32,
    pub playback_rate_x1000: u16,
    pub anchor_host_us: u64,
    pub title: String,
    pub artist: String,
    pub album: String,
    pub source_app: String,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct TouchBarLyricWordSpan {
    pub offset_ms: u16,
    pub duration_x10_ms: u8,
    pub utf8_byte_len: u8,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct TouchBarLyricStateMessage {
    pub lyric_flags: u8,
    pub track_id: u32,
    pub line_index: u32,
    pub line_start_ms: u32,
    pub line_end_ms: u32,
    pub text: String,
    pub sub_text: String,
    pub next_text: String,
    pub word_spans: Vec<TouchBarLyricWordSpan>,
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum TouchBarArtFormat {
    WebP = 1,
    #[default]
    Jpeg = 2,
    Png = 3,
}

impl TouchBarArtFormat {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            1 => Some(Self::WebP),
            2 => Some(Self::Jpeg),
            3 => Some(Self::Png),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct TouchBarMediaArtMessage {
    pub image_format: TouchBarArtFormat,
    pub width: u16,
    pub height: u16,
    pub accent_r: u8,
    pub accent_g: u8,
    pub accent_b: u8,
    pub track_id: u32,
    pub image_bytes: Vec<u8>,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct TouchBarSpectrumMessage {
    pub peak_level: u8,
    pub flags: u8,
    pub frame_seq: u32,
    pub bands: Vec<u8>,
}

#[repr(u8)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum TouchBarActionKind {
    SetVolumeAbsolute = 1,
    SetBrightnessAbsolute = 2,
    #[default]
    ToggleMute = 3,
    MediaPlayPause = 4,
    MediaNext = 5,
    MediaPrev = 6,
    MediaSeekMs = 7,
    CopyTextToClipboard = 8,
    SwitchInputMethod = 9,
    LockScreen = 10,
    TriggerScreenshot = 11,
    ActivateApp = 12,
}

impl TouchBarActionKind {
    #[must_use]
    pub const fn from_u8(value: u8) -> Option<Self> {
        match value {
            1 => Some(Self::SetVolumeAbsolute),
            2 => Some(Self::SetBrightnessAbsolute),
            3 => Some(Self::ToggleMute),
            4 => Some(Self::MediaPlayPause),
            5 => Some(Self::MediaNext),
            6 => Some(Self::MediaPrev),
            7 => Some(Self::MediaSeekMs),
            8 => Some(Self::CopyTextToClipboard),
            9 => Some(Self::SwitchInputMethod),
            10 => Some(Self::LockScreen),
            11 => Some(Self::TriggerScreenshot),
            12 => Some(Self::ActivateApp),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct TouchBarActionMessage {
    pub action_kind: TouchBarActionKind,
    pub flags: u16,
    pub param_i32: i32,
    pub payload: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct TouchBarAppEntry {
    pub flags: u8,
    pub badge_count: u8,
    pub app_id: String,
    pub name: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct TouchBarAppListMessage {
    pub apps: Vec<TouchBarAppEntry>,
}

// --- ClipboardSync types ---

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ClipboardSyncChunk {
    pub encoding_version: u8,
    pub flags: u8,
    pub chunk_index: u8,
    pub chunk_total: u8,
    pub transfer_id: u32,
    pub total_utf8_bytes: u32,
    pub content_hash32: u32,
    pub utf8_chunk: Vec<u8>,
}

impl Default for ClipboardSyncChunk {
    fn default() -> Self {
        Self {
            encoding_version: K_CLIPBOARD_SYNC_ENCODING_VERSION,
            flags: 0,
            chunk_index: 0,
            chunk_total: 1,
            transfer_id: 0,
            total_utf8_bytes: 0,
            content_hash32: 0,
            utf8_chunk: Vec::new(),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct ReassembledClipboardText {
    pub transfer_id: u32,
    pub content_hash32: u32,
    pub text: String,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum ClipboardFeedStatus {
    Incomplete,
    Complete,
    Ack,
    #[default]
    Rejected,
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct ClipboardFeedResult {
    pub status: ClipboardFeedStatus,
    pub text: Option<ReassembledClipboardText>,
    pub transfer_id: u32,
    pub total_utf8_bytes: u32,
    pub content_hash32: u32,
}

/// Stateful chunk reassembler for `ClipboardSync` (0x18).
///
/// Mirrors C++ `ClipboardReassembler` identically: raw bytes are buffered across
/// chunks so multi-byte UTF-8 sequences may be split across chunk boundaries,
/// and strict RFC 3629 UTF-8 + FNV-1a 32-bit hash checks run upon completion.
#[derive(Debug, Default)]
pub struct ClipboardReassembler {
    active: bool,
    transfer_id: u32,
    chunk_total: u8,
    expected_chunk_index: u8,
    total_utf8_bytes: u32,
    content_hash32: u32,
    buffer: Vec<u8>,
}

impl ClipboardReassembler {
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    pub fn reset(&mut self) {
        self.active = false;
        self.transfer_id = 0;
        self.chunk_total = 0;
        self.expected_chunk_index = 0;
        self.total_utf8_bytes = 0;
        self.content_hash32 = 0;
        self.buffer.clear();
    }

    #[must_use]
    pub fn feed_encoded(&mut self, body: &[u8]) -> ClipboardFeedResult {
        match decode_clipboard_sync_chunk(body) {
            Ok(chunk) => self.feed(&chunk),
            Err(_) => ClipboardFeedResult::default(),
        }
    }

    #[must_use]
    pub fn feed(&mut self, chunk: &ClipboardSyncChunk) -> ClipboardFeedResult {
        if !is_valid_clipboard_chunk_shape(chunk) {
            return ClipboardFeedResult::default();
        }
        if (chunk.flags & K_CLIPBOARD_FLAG_ACK) != 0 {
            return ClipboardFeedResult {
                status: ClipboardFeedStatus::Ack,
                text: None,
                transfer_id: chunk.transfer_id,
                total_utf8_bytes: chunk.total_utf8_bytes,
                content_hash32: chunk.content_hash32,
            };
        }
        if self.active && chunk.transfer_id != self.transfer_id {
            if chunk.chunk_index != 0 {
                return ClipboardFeedResult::default();
            }
            self.reset();
        }
        if !self.active {
            if chunk.chunk_index != 0 {
                return ClipboardFeedResult::default();
            }
            self.active = true;
            self.transfer_id = chunk.transfer_id;
            self.chunk_total = chunk.chunk_total;
            self.expected_chunk_index = 0;
            self.total_utf8_bytes = chunk.total_utf8_bytes;
            self.content_hash32 = chunk.content_hash32;
            self.buffer.clear();
            self.buffer.reserve(chunk.total_utf8_bytes as usize);
        }
        if chunk.chunk_total != self.chunk_total
            || chunk.total_utf8_bytes != self.total_utf8_bytes
            || chunk.content_hash32 != self.content_hash32
            || chunk.chunk_index != self.expected_chunk_index
        {
            self.reset();
            return ClipboardFeedResult::default();
        }
        let new_size = self.buffer.len() + chunk.utf8_chunk.len();
        let is_last_chunk = (chunk.chunk_index + 1) == self.chunk_total;
        let total_expected = self.total_utf8_bytes as usize;
        if new_size > total_expected
            || (!is_last_chunk && new_size >= total_expected)
            || (is_last_chunk && new_size != total_expected)
        {
            self.reset();
            return ClipboardFeedResult::default();
        }
        self.buffer.extend_from_slice(&chunk.utf8_chunk);
        self.expected_chunk_index += 1;

        if !is_last_chunk {
            return ClipboardFeedResult {
                status: ClipboardFeedStatus::Incomplete,
                text: None,
                transfer_id: self.transfer_id,
                total_utf8_bytes: self.total_utf8_bytes,
                content_hash32: self.content_hash32,
            };
        }

        let completed = std::mem::take(&mut self.buffer);
        let tid = self.transfer_id;
        let total_bytes = self.total_utf8_bytes;
        let expected_hash = self.content_hash32;
        self.reset();

        if completed.len() != total_bytes as usize
            || fnv1a_32(&completed) != expected_hash
            || !is_valid_utf8(&completed)
        {
            return ClipboardFeedResult::default();
        }
        let Ok(text) = String::from_utf8(completed) else {
            return ClipboardFeedResult::default();
        };
        ClipboardFeedResult {
            status: ClipboardFeedStatus::Complete,
            text: Some(ReassembledClipboardText {
                transfer_id: tid,
                content_hash32: expected_hash,
                text,
            }),
            transfer_id: tid,
            total_utf8_bytes: total_bytes,
            content_hash32: expected_hash,
        }
    }
}

// --- Low-level LE helpers ---

#[inline]
fn read_u16_le(bytes: &[u8], offset: usize) -> u16 {
    u16::from_le_bytes([bytes[offset], bytes[offset + 1]])
}

#[inline]
fn read_u32_le(bytes: &[u8], offset: usize) -> u32 {
    u32::from_le_bytes([
        bytes[offset],
        bytes[offset + 1],
        bytes[offset + 2],
        bytes[offset + 3],
    ])
}

#[inline]
fn read_u64_le(bytes: &[u8], offset: usize) -> u64 {
    u64::from_le_bytes([
        bytes[offset],
        bytes[offset + 1],
        bytes[offset + 2],
        bytes[offset + 3],
        bytes[offset + 4],
        bytes[offset + 5],
        bytes[offset + 6],
        bytes[offset + 7],
    ])
}

#[inline]
fn read_f32_le(bytes: &[u8], offset: usize) -> f32 {
    f32::from_bits(read_u32_le(bytes, offset))
}

#[inline]
fn write_u16_le(bytes: &mut [u8], offset: usize, value: u16) {
    bytes[offset..offset + 2].copy_from_slice(&value.to_le_bytes());
}

#[inline]
fn write_u32_le(bytes: &mut [u8], offset: usize, value: u32) {
    bytes[offset..offset + 4].copy_from_slice(&value.to_le_bytes());
}

#[inline]
fn write_u64_le(bytes: &mut [u8], offset: usize, value: u64) {
    bytes[offset..offset + 8].copy_from_slice(&value.to_le_bytes());
}

#[inline]
fn write_f32_le(bytes: &mut [u8], offset: usize, value: f32) {
    write_u32_le(bytes, offset, value.to_bits());
}

fn append_str_u8(out: &mut Vec<u8>, value: &str, max_len: usize) -> bool {
    if value.len() > max_len || value.len() > 255 {
        return false;
    }
    out.push(value.len() as u8);
    out.extend_from_slice(value.as_bytes());
    true
}

fn append_str_u16(out: &mut Vec<u8>, value: &str, max_len: usize) -> bool {
    if value.len() > max_len || value.len() > 65535 {
        return false;
    }
    out.extend_from_slice(&(value.len() as u16).to_le_bytes());
    out.extend_from_slice(value.as_bytes());
    true
}

fn read_str_u8(body: &[u8], offset: &mut usize, max_len: usize) -> Option<String> {
    if *offset >= body.len() {
        return None;
    }
    let len = body[*offset] as usize;
    *offset += 1;
    if len > max_len || *offset + len > body.len() {
        return None;
    }
    let slice = &body[*offset..*offset + len];
    *offset += len;
    // Matches C++ std::string::assign for raw bytes in TouchBar/InputShare fields
    // where UTF-8 is expected; InputShare additionally validates ASCII.
    // For strict invalid-byte safety without panicking, reject non-UTF-8 strings
    // except ASCII check already rejects non-ASCII in InputShare.
    std::str::from_utf8(slice).ok().map(str::to_owned)
}

fn read_str_u16(body: &[u8], offset: &mut usize, max_len: usize) -> Option<String> {
    if *offset + 2 > body.len() {
        return None;
    }
    let len = read_u16_le(body, *offset) as usize;
    *offset += 2;
    if len > max_len || *offset + len > body.len() {
        return None;
    }
    let slice = &body[*offset..*offset + len];
    *offset += len;
    std::str::from_utf8(slice).ok().map(str::to_owned)
}

fn is_ascii_identity_hash(value: &[u8]) -> bool {
    value
        .iter()
        .all(|&ch| ch.is_ascii_alphanumeric() || matches!(ch, b':' | b'-' | b'_' | b'.'))
}

fn is_known_input_kind(value: u8) -> bool {
    (InputKind::TouchDown as u8..=InputKind::Key as u8).contains(&value)
        || value == InputKind::Mouse as u8
}

fn is_valid_mouse_action(action: u8) -> bool {
    (K_MOUSE_ACTION_MOVE..=K_MOUSE_ACTION_RELEASE_ALL).contains(&action)
}

fn is_valid_mouse_button(button: u32) -> bool {
    (K_MOUSE_BUTTON_LEFT..=K_MOUSE_BUTTON_FORWARD).contains(&button)
}

fn is_valid_clipboard_chunk_shape(chunk: &ClipboardSyncChunk) -> bool {
    if chunk.encoding_version != K_CLIPBOARD_SYNC_ENCODING_VERSION {
        return false;
    }
    if (chunk.flags & K_CLIPBOARD_RESERVED_FLAGS_MASK) != 0 {
        return false;
    }
    if chunk.chunk_total == 0 || chunk.chunk_total > K_CLIPBOARD_MAX_CHUNKS {
        return false;
    }
    if chunk.chunk_index >= chunk.chunk_total {
        return false;
    }
    if chunk.total_utf8_bytes == 0 || (chunk.total_utf8_bytes as usize) > K_CLIPBOARD_MAX_UTF8_BYTES
    {
        return false;
    }
    if (chunk.flags & K_CLIPBOARD_FLAG_ACK) != 0 {
        return chunk.chunk_index == 0 && chunk.chunk_total == 1 && chunk.utf8_chunk.is_empty();
    }
    !chunk.utf8_chunk.is_empty()
        && chunk.utf8_chunk.len() <= K_CLIPBOARD_MAX_CHUNK_BYTES
        && chunk.utf8_chunk.len() <= chunk.total_utf8_bytes as usize
}

// --- Message type / header validation ---

#[must_use]
pub const fn is_supported_message_type(msg_type: u8) -> bool {
    matches!(
        msg_type,
        0x01..=0x05 // Video, Audio, Input, Control, Clock
    )
}

#[must_use]
pub const fn is_session_level_message(msg_type: u8) -> bool {
    matches!(
        msg_type,
        0x04 | 0x05 | 0x02 // Control, Clock, Audio
    )
}

#[must_use]
pub fn validate_header_structure(header: &Header) -> Option<ProtocolError> {
    if header.magic != *b"DM" {
        return Some(proto_err(
            ErrorCode::InvalidMagic,
            ErrorAction::ResetStream,
            "wire magic must be the two bytes 0x44 0x4D",
        ));
    }
    if header.version != K_WIRE_VERSION {
        return Some(proto_err(
            ErrorCode::UnsupportedVersion,
            ErrorAction::ResetStream,
            "wire version is not supported",
        ));
    }
    if (header.payload_len as usize) > K_MAX_PACKET_PAYLOAD {
        return Some(proto_err(
            ErrorCode::PayloadTooLarge,
            ErrorAction::ResetStream,
            "packet payload exceeds 65536 bytes",
        ));
    }
    if header.fragment_total == 0 {
        return Some(proto_err(
            ErrorCode::InvalidFragmentation,
            ErrorAction::ResetStream,
            "fragment_total must be in the range 1..255",
        ));
    }
    if header.fragment_index >= header.fragment_total {
        return Some(proto_err(
            ErrorCode::InvalidFragmentation,
            ErrorAction::ResetStream,
            "fragment_index must be smaller than fragment_total",
        ));
    }
    if header.session_nonce == 0 {
        return Some(proto_err(
            ErrorCode::InvalidSessionNonce,
            ErrorAction::ResetStream,
            "session_nonce must be non-zero",
        ));
    }

    if !is_supported_message_type(header.msg_type) {
        return None;
    }

    if header.msg_type == MessageType::Video as u8 {
        if (header.flags & !(K_FLAG_KEY_FRAME | K_FLAG_RECOVERY_IDR)) != 0 {
            return Some(proto_err(
                ErrorCode::InvalidFlags,
                ErrorAction::ResetStream,
                "video packet contains unknown flags",
            ));
        }
        if header.payload_len == 0 {
            return Some(proto_err(
                ErrorCode::EmptyVideoFragment,
                ErrorAction::ResetStream,
                "video fragments must contain at least one byte",
            ));
        }
        if header.video_stream_id == 0 {
            return Some(proto_err(
                ErrorCode::InvalidVideoStreamId,
                ErrorAction::ResetStream,
                "video packets require a non-zero video_stream_id",
            ));
        }
        return None;
    }

    if header.fragment_total != 1 || header.fragment_index != 0 {
        return Some(proto_err(
            ErrorCode::InvalidFragmentation,
            ErrorAction::ResetStream,
            "control, input, clock, and audio packets cannot be fragmented",
        ));
    }
    if header.flags != 0 {
        return Some(proto_err(
            ErrorCode::InvalidFlags,
            ErrorAction::ResetStream,
            "non-video packets must use zero flags",
        ));
    }
    if (header.payload_len as usize) > K_MAX_NON_VIDEO_PAYLOAD {
        return Some(proto_err(
            ErrorCode::PayloadTooLarge,
            ErrorAction::ResetStream,
            "non-video payload exceeds 4096 bytes",
        ));
    }
    if header.msg_type == MessageType::Input as u8 && header.video_stream_id == 0 {
        return Some(proto_err(
            ErrorCode::InvalidVideoStreamId,
            ErrorAction::ResetStream,
            "input packets require a non-zero video_stream_id",
        ));
    }
    None
}

// --- Header / Packet / Video fragment / Control codecs ---

#[must_use]
pub fn encode_header(header: &Header) -> [u8; K_WIRE_HEADER_SIZE] {
    let mut bytes = [0u8; K_WIRE_HEADER_SIZE];
    bytes[0] = header.magic[0];
    bytes[1] = header.magic[1];
    bytes[2] = header.version;
    bytes[3] = header.msg_type;
    write_u16_le(&mut bytes, 4, header.flags);
    bytes[6] = header.fragment_index;
    bytes[7] = header.fragment_total;
    write_u32_le(&mut bytes, 8, header.session_nonce);
    write_u32_le(&mut bytes, 12, header.video_stream_id);
    write_u32_le(&mut bytes, 16, header.seq);
    write_u32_le(&mut bytes, 20, header.payload_len);
    write_u64_le(&mut bytes, 24, header.timestamp_us);
    bytes
}

pub fn decode_header(bytes: &[u8]) -> ProtocolResult<Header> {
    if bytes.len() < K_WIRE_HEADER_SIZE {
        return Err(proto_err(
            ErrorCode::TruncatedHeader,
            ErrorAction::ResetStream,
            "header is shorter than 32 bytes",
        ));
    }

    let header = Header {
        magic: [bytes[0], bytes[1]],
        version: bytes[2],
        msg_type: bytes[3],
        flags: read_u16_le(bytes, 4),
        fragment_index: bytes[6],
        fragment_total: bytes[7],
        session_nonce: read_u32_le(bytes, 8),
        video_stream_id: read_u32_le(bytes, 12),
        seq: read_u32_le(bytes, 16),
        payload_len: read_u32_le(bytes, 20),
        timestamp_us: read_u64_le(bytes, 24),
    };

    if let Some(err) = validate_header_structure(&header) {
        return Err(err);
    }
    Ok(header)
}

pub fn encode_packet(packet: &Packet) -> ProtocolResult<Vec<u8>> {
    let header = &packet.header;
    if !is_supported_message_type(header.msg_type) {
        return Err(proto_err(
            ErrorCode::UnsupportedMessageType,
            ErrorAction::RejectLocalArgument,
            "message type is not supported by this V1 implementation",
        ));
    }
    if header.payload_len as usize != packet.payload.len() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "payload_len does not match the encoded payload",
        ));
    }
    if let Some(err) = validate_header_structure(header) {
        return Err(err);
    }

    let encoded_header = encode_header(header);
    let mut bytes = Vec::with_capacity(K_WIRE_HEADER_SIZE + packet.payload.len());
    bytes.extend_from_slice(&encoded_header);
    bytes.extend_from_slice(&packet.payload);
    Ok(bytes)
}

pub fn encode_video_fragments(
    frame: &VideoFrameToSend,
    max_fragment_payload: usize,
) -> ProtocolResult<Vec<Vec<u8>>> {
    if frame.payload.is_empty() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "video frame payload must not be empty",
        ));
    }
    if frame.session_nonce == 0 || frame.video_stream_id == 0 {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "video fragments require non-zero session_nonce and video_stream_id",
        ));
    }
    if max_fragment_payload == 0 || max_fragment_payload > K_MAX_PACKET_PAYLOAD {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "fragment size must be in the range 1..65536",
        ));
    }
    if (frame.flags & !(K_FLAG_KEY_FRAME | K_FLAG_RECOVERY_IDR)) != 0 {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "video frame contains unknown flags",
        ));
    }
    if ((frame.flags & K_FLAG_RECOVERY_IDR) != 0) != frame.recovery_id.is_some() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "recovery_id and the recovery IDR flag must be provided together",
        ));
    }

    let prefix_size = if frame.recovery_id.is_some() { 4 } else { 0 };
    if frame.payload.len() > K_MAX_VIDEO_FRAME_PAYLOAD - prefix_size {
        return Err(proto_err(
            ErrorCode::PayloadTooLarge,
            ErrorAction::RejectLocalArgument,
            "video frame payload exceeds maximum frame size",
        ));
    }
    let wire_size = prefix_size + frame.payload.len();
    let fragment_total = wire_size.div_ceil(max_fragment_payload);
    if fragment_total > K_MAX_VIDEO_FRAGMENTS as usize {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "video frame requires more than 255 fragments",
        ));
    }

    let mut wire_payload = Vec::with_capacity(wire_size);
    if let Some(rid) = frame.recovery_id {
        wire_payload.extend_from_slice(&rid.to_le_bytes());
    }
    wire_payload.extend_from_slice(&frame.payload);

    let mut fragments = Vec::with_capacity(fragment_total);
    for index in 0..fragment_total {
        let begin = index * max_fragment_payload;
        let end = (begin + max_fragment_payload).min(wire_size);
        let payload = wire_payload[begin..end].to_vec();
        let packet = Packet {
            header: Header {
                magic: *b"DM",
                version: K_WIRE_VERSION,
                msg_type: MessageType::Video as u8,
                flags: frame.flags,
                fragment_index: index as u8,
                fragment_total: fragment_total as u8,
                session_nonce: frame.session_nonce,
                video_stream_id: frame.video_stream_id,
                seq: frame.seq,
                payload_len: payload.len() as u32,
                timestamp_us: frame.timestamp_us,
            },
            payload,
        };
        fragments.push(encode_packet(&packet)?);
    }
    Ok(fragments)
}

pub fn encode_control_payload(message: &ControlMessage) -> ProtocolResult<Vec<u8>> {
    let opcode = message.opcode as u8;
    if ControlOpcode::from_u8(opcode).is_none() {
        return Err(proto_err(
            ErrorCode::UnsupportedControlOpcode,
            ErrorAction::RejectLocalArgument,
            "control opcode is not defined in protocol revision 1",
        ));
    }
    if matches!(
        message.opcode,
        ControlOpcode::ClientHello | ControlOpcode::StreamPrepare
    ) && message.proto_rev == 0
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "CLIENT_HELLO and STREAM_PREPARE require a non-zero proto_rev",
        ));
    }
    if message.body.len() > K_MAX_CONTROL_BODY_BYTES {
        return Err(proto_err(
            ErrorCode::PayloadTooLarge,
            ErrorAction::RejectLocalArgument,
            "control payload exceeds 4096 bytes",
        ));
    }

    let mut payload = Vec::with_capacity(K_CONTROL_PREFIX_SIZE + message.body.len());
    payload.push(opcode);
    payload.push(0);
    payload.extend_from_slice(&message.proto_rev.to_le_bytes());
    payload.extend_from_slice(&message.config_id.to_le_bytes());
    payload.extend_from_slice(&message.body);
    Ok(payload)
}

pub fn decode_control_payload(payload: &[u8]) -> ProtocolResult<ControlMessage> {
    if payload.len() > K_MAX_NON_VIDEO_PAYLOAD {
        return Err(proto_err(
            ErrorCode::PayloadTooLarge,
            ErrorAction::DiscardMessage,
            "control payload exceeds 4096 bytes",
        ));
    }
    if payload.len() < K_CONTROL_PREFIX_SIZE {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "control payload is shorter than its fixed prefix",
        ));
    }
    if payload[1] != 0 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "reserved control byte must be zero",
        ));
    }
    let Some(opcode) = ControlOpcode::from_u8(payload[0]) else {
        return Err(proto_err(
            ErrorCode::UnsupportedControlOpcode,
            ErrorAction::DiscardMessage,
            "control opcode is not defined in protocol revision 1",
        ));
    };

    let proto_rev = read_u32_le(payload, 2);
    let config_id = read_u32_le(payload, 6);
    if matches!(
        opcode,
        ControlOpcode::ClientHello | ControlOpcode::StreamPrepare
    ) && proto_rev == 0
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "CLIENT_HELLO and STREAM_PREPARE require a non-zero proto_rev",
        ));
    }

    Ok(ControlMessage {
        opcode,
        proto_rev,
        config_id,
        body: payload[K_CONTROL_PREFIX_SIZE..].to_vec(),
    })
}

// --- Extension control message codecs ---

pub fn encode_set_work_mode(message: &SetWorkModeMessage) -> ProtocolResult<Vec<u8>> {
    let mode = message.mode as u8;
    if WorkMode::from_u8(mode).is_none() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "work mode is not defined in protocol revision 1",
        ));
    }
    Ok(vec![mode, message.flags])
}

pub fn decode_set_work_mode(body: &[u8]) -> ProtocolResult<SetWorkModeMessage> {
    if body.len() != 2 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SET_WORK_MODE body must be exactly two bytes",
        ));
    }
    let Some(mode) = WorkMode::from_u8(body[0]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SET_WORK_MODE specifies an unknown work mode",
        ));
    };
    Ok(SetWorkModeMessage {
        mode,
        flags: body[1],
    })
}

pub fn encode_stream_quality(message: &StreamQualityMessage) -> ProtocolResult<Vec<u8>> {
    let preset = message.preset as u8;
    let chroma = message.chroma_hint as u8;
    if StreamQualityPreset::from_u8(preset).is_none() || StreamChromaHint::from_u8(chroma).is_none()
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "SET_STREAM_QUALITY preset or chroma_hint out of range",
        ));
    }
    if message.max_bitrate_mbps != 0
        && (message.max_bitrate_mbps < K_STREAM_QUALITY_MIN_BITRATE_MBPS
            || message.max_bitrate_mbps > K_STREAM_QUALITY_MAX_BITRATE_MBPS)
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "SET_STREAM_QUALITY max_bitrate_mbps out of range",
        ));
    }
    let mut out = Vec::with_capacity(12);
    out.push(K_STREAM_QUALITY_ENCODING_VERSION);
    out.push(message.flags);
    out.push(preset);
    out.push(chroma);
    out.extend_from_slice(&message.max_bitrate_mbps.to_le_bytes());
    out.extend_from_slice(&0u16.to_le_bytes());
    out.extend_from_slice(&0u32.to_le_bytes());
    Ok(out)
}

pub fn decode_stream_quality(body: &[u8]) -> ProtocolResult<StreamQualityMessage> {
    if body.len() != 12 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SET_STREAM_QUALITY body must be 12 bytes",
        ));
    }
    if body[0] != K_STREAM_QUALITY_ENCODING_VERSION
        || read_u16_le(body, 6) != 0
        || read_u32_le(body, 8) != 0
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SET_STREAM_QUALITY invalid version or reserved bytes",
        ));
    }
    let Some(preset) = StreamQualityPreset::from_u8(body[2]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SET_STREAM_QUALITY unknown preset or chroma_hint",
        ));
    };
    let Some(chroma_hint) = StreamChromaHint::from_u8(body[3]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SET_STREAM_QUALITY unknown preset or chroma_hint",
        ));
    };
    let max_bitrate_mbps = read_u16_le(body, 4);
    if max_bitrate_mbps != 0
        && !(K_STREAM_QUALITY_MIN_BITRATE_MBPS..=K_STREAM_QUALITY_MAX_BITRATE_MBPS)
            .contains(&max_bitrate_mbps)
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SET_STREAM_QUALITY max_bitrate_mbps out of range",
        ));
    }
    Ok(StreamQualityMessage {
        flags: body[1],
        preset,
        chroma_hint,
        max_bitrate_mbps,
    })
}

pub fn encode_tablet_target_info(message: &TabletTargetInfoMessage) -> ProtocolResult<Vec<u8>> {
    if message.flags != 0 || message.target_width_px == 0 || message.target_height_px == 0 {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TABLET_TARGET_INFO requires non-zero dimensions and zero flags",
        ));
    }
    let mut out = Vec::with_capacity(12);
    out.push(K_TABLET_TARGET_INFO_ENCODING_VERSION);
    out.push(message.flags);
    out.extend_from_slice(&0u16.to_le_bytes());
    out.extend_from_slice(&message.target_width_px.to_le_bytes());
    out.extend_from_slice(&message.target_height_px.to_le_bytes());
    Ok(out)
}

pub fn decode_tablet_target_info(body: &[u8]) -> ProtocolResult<TabletTargetInfoMessage> {
    if body.len() != 12 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TABLET_TARGET_INFO body must be 12 bytes",
        ));
    }
    if body[0] != K_TABLET_TARGET_INFO_ENCODING_VERSION || body[1] != 0 || read_u16_le(body, 2) != 0
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TABLET_TARGET_INFO invalid version, flags, or reserved bytes",
        ));
    }
    let target_width_px = read_u32_le(body, 4);
    let target_height_px = read_u32_le(body, 8);
    if target_width_px == 0 || target_height_px == 0 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TABLET_TARGET_INFO dimensions must be non-zero",
        ));
    }
    Ok(TabletTargetInfoMessage {
        flags: body[1],
        target_width_px,
        target_height_px,
    })
}

pub fn encode_color_profile(message: &ColorProfileMessage) -> ProtocolResult<Vec<u8>> {
    let mode = message.color_mode as u8;
    if ColorProfileMode::from_u8(mode).is_none() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "SET_COLOR_PROFILE color_mode out of range",
        ));
    }
    Ok(vec![
        K_COLOR_PROFILE_ENCODING_VERSION,
        message.flags,
        mode,
        message.dynamic_range_mode.0,
    ])
}

pub fn decode_color_profile(body: &[u8]) -> ProtocolResult<ColorProfileMessage> {
    if body.len() != 4 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SET_COLOR_PROFILE body must be 4 bytes",
        ));
    }
    if body[0] != K_COLOR_PROFILE_ENCODING_VERSION {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SET_COLOR_PROFILE unsupported encoding version",
        ));
    }
    let Some(color_mode) = ColorProfileMode::from_u8(body[2]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SET_COLOR_PROFILE unknown color_mode",
        ));
    };
    // Preserve unknown flag bits (body[1]) and future dynamic_range_mode bytes (body[3]) verbatim.
    Ok(ColorProfileMessage {
        flags: body[1],
        color_mode,
        dynamic_range_mode: DynamicRangeMode(body[3]),
    })
}

pub fn encode_mic_control(message: &MicControlMessage) -> ProtocolResult<Vec<u8>> {
    let cmd = message.command as u8;
    if MicControlCommand::from_u8(cmd).is_none() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "MIC_CONTROL command out of range",
        ));
    }
    if message.channels != 1 && message.channels != 2 {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "MIC_CONTROL channels must be 1 or 2",
        ));
    }
    if message.sample_rate_hz < K_MIN_AUDIO_SAMPLE_RATE_HZ
        || message.sample_rate_hz > K_MAX_AUDIO_SAMPLE_RATE_HZ
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "MIC_CONTROL sample_rate_hz out of range",
        ));
    }
    let mut out = Vec::with_capacity(8);
    out.push(K_MIC_CONTROL_ENCODING_VERSION);
    out.push(cmd);
    out.push(message.flags);
    out.push(message.channels);
    out.extend_from_slice(&message.sample_rate_hz.to_le_bytes());
    Ok(out)
}

pub fn decode_mic_control(body: &[u8]) -> ProtocolResult<MicControlMessage> {
    if body.len() != 8 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "MIC_CONTROL body must be 8 bytes",
        ));
    }
    if body[0] != K_MIC_CONTROL_ENCODING_VERSION {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "MIC_CONTROL unsupported encoding version",
        ));
    }
    let Some(command) = MicControlCommand::from_u8(body[1]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "MIC_CONTROL unknown command",
        ));
    };
    let channels = body[3];
    if channels != 1 && channels != 2 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "MIC_CONTROL channels must be 1 or 2",
        ));
    }
    let sample_rate_hz = read_u32_le(body, 4);
    if !(K_MIN_AUDIO_SAMPLE_RATE_HZ..=K_MAX_AUDIO_SAMPLE_RATE_HZ).contains(&sample_rate_hz) {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "MIC_CONTROL sample_rate_hz out of range",
        ));
    }
    Ok(MicControlMessage {
        command,
        flags: body[2],
        channels,
        sample_rate_hz,
    })
}

pub fn encode_lan_video_config(message: &LanVideoConfigMessage) -> ProtocolResult<Vec<u8>> {
    if message.version != K_LAN_VIDEO_CONFIG_ENCODING_VERSION {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "LAN_VIDEO_CONFIG unsupported version",
        ));
    }
    let fec = message.fec_mode as u8;
    if LanFecMode::from_u8(fec).is_none() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "LAN_VIDEO_CONFIG fec_mode out of range",
        ));
    }
    let fallback_tcp = (message.flags & K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP) != 0;
    if !fallback_tcp {
        if message.udp_port == 0
            || message.max_shard_payload < K_LAN_MIN_SHARD_PAYLOAD
            || message.max_shard_payload > K_LAN_MAX_SHARD_PAYLOAD
        {
            return Err(proto_err(
                ErrorCode::InvalidLocalArgument,
                ErrorAction::RejectLocalArgument,
                "LAN_VIDEO_CONFIG requires valid udp_port and max_shard_payload",
            ));
        }
    } else if message.max_shard_payload != 0
        && (message.max_shard_payload < K_LAN_MIN_SHARD_PAYLOAD
            || message.max_shard_payload > K_LAN_MAX_SHARD_PAYLOAD)
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "LAN_VIDEO_CONFIG max_shard_payload out of range",
        ));
    }
    let mut out = Vec::with_capacity(12);
    out.push(message.version);
    out.push(message.flags);
    out.extend_from_slice(&message.udp_port.to_le_bytes());
    out.extend_from_slice(&message.max_shard_payload.to_le_bytes());
    out.push(fec);
    out.push(message.key_epoch);
    out.extend_from_slice(&message.video_stream_id.to_le_bytes());
    Ok(out)
}

pub fn decode_lan_video_config(body: &[u8]) -> ProtocolResult<LanVideoConfigMessage> {
    if body.len() != 12 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "LAN_VIDEO_CONFIG body must be 12 bytes",
        ));
    }
    if body[0] != K_LAN_VIDEO_CONFIG_ENCODING_VERSION {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "LAN_VIDEO_CONFIG unsupported version",
        ));
    }
    let flags = body[1];
    let udp_port = read_u16_le(body, 2);
    let max_shard_payload = read_u16_le(body, 4);
    let Some(fec_mode) = LanFecMode::from_u8(body[6]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "LAN_VIDEO_CONFIG unknown fec_mode",
        ));
    };
    let key_epoch = body[7];
    let video_stream_id = read_u32_le(body, 8);
    let fallback_tcp = (flags & K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP) != 0;
    if !fallback_tcp {
        if udp_port == 0
            || !(K_LAN_MIN_SHARD_PAYLOAD..=K_LAN_MAX_SHARD_PAYLOAD).contains(&max_shard_payload)
        {
            return Err(proto_err(
                ErrorCode::InvalidControlPayload,
                ErrorAction::DiscardMessage,
                "LAN_VIDEO_CONFIG invalid udp_port or max_shard_payload",
            ));
        }
    } else if max_shard_payload != 0
        && !(K_LAN_MIN_SHARD_PAYLOAD..=K_LAN_MAX_SHARD_PAYLOAD).contains(&max_shard_payload)
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "LAN_VIDEO_CONFIG max_shard_payload out of range",
        ));
    }
    Ok(LanVideoConfigMessage {
        version: body[0],
        flags,
        udp_port,
        max_shard_payload,
        fec_mode,
        key_epoch,
        video_stream_id,
    })
}

pub fn encode_lan_transport_feedback(
    message: &LanTransportFeedbackMessage,
) -> ProtocolResult<Vec<u8>> {
    if message.version != K_LAN_TRANSPORT_FEEDBACK_ENCODING_VERSION {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "LAN_TRANSPORT_FEEDBACK unsupported version",
        ));
    }
    if message.loss_ppm > K_LAN_MAX_LOSS_PPM {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "LAN_TRANSPORT_FEEDBACK loss_ppm exceeds 1,000,000",
        ));
    }
    let mut out = Vec::with_capacity(28);
    out.push(message.version);
    out.push(message.flags);
    out.extend_from_slice(&0u16.to_le_bytes());
    out.extend_from_slice(&message.rtt_us.to_le_bytes());
    out.extend_from_slice(&message.jitter_us.to_le_bytes());
    out.extend_from_slice(&message.loss_ppm.to_le_bytes());
    out.extend_from_slice(&message.fec_recovered_frames.to_le_bytes());
    out.extend_from_slice(&message.unrecoverable_frames.to_le_bytes());
    out.extend_from_slice(&message.rx_bitrate_kbps.to_le_bytes());
    Ok(out)
}

pub fn decode_lan_transport_feedback(body: &[u8]) -> ProtocolResult<LanTransportFeedbackMessage> {
    if body.len() != 28 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "LAN_TRANSPORT_FEEDBACK body must be 28 bytes",
        ));
    }
    if body[0] != K_LAN_TRANSPORT_FEEDBACK_ENCODING_VERSION || read_u16_le(body, 2) != 0 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "LAN_TRANSPORT_FEEDBACK invalid version or reserved bytes",
        ));
    }
    let loss_ppm = read_u32_le(body, 12);
    if loss_ppm > K_LAN_MAX_LOSS_PPM {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "LAN_TRANSPORT_FEEDBACK loss_ppm exceeds 1,000,000",
        ));
    }
    Ok(LanTransportFeedbackMessage {
        version: body[0],
        flags: body[1],
        rtt_us: read_u32_le(body, 4),
        jitter_us: read_u32_le(body, 8),
        loss_ppm,
        fec_recovered_frames: read_u32_le(body, 16),
        unrecoverable_frames: read_u32_le(body, 20),
        rx_bitrate_kbps: read_u32_le(body, 24),
    })
}

pub fn encode_text_input(message: &TextInputMessage) -> ProtocolResult<Vec<u8>> {
    if message.text.is_empty() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TEXT_INPUT text must not be empty",
        ));
    }
    if message.text.len() > K_MAX_TEXT_INPUT_BYTES {
        return Err(proto_err(
            ErrorCode::PayloadTooLarge,
            ErrorAction::RejectLocalArgument,
            "TEXT_INPUT text exceeds 4000 bytes",
        ));
    }
    if !is_valid_utf8(message.text.as_bytes()) {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TEXT_INPUT text is not valid UTF-8",
        ));
    }
    let mut out = Vec::with_capacity(K_TEXT_INPUT_HEADER_SIZE + message.text.len());
    out.push(K_TEXT_INPUT_ENCODING_VERSION);
    out.push(0);
    out.extend_from_slice(&(message.text.len() as u16).to_le_bytes());
    out.extend_from_slice(message.text.as_bytes());
    Ok(out)
}

pub fn decode_text_input(body: &[u8]) -> ProtocolResult<TextInputMessage> {
    if body.len() < K_TEXT_INPUT_HEADER_SIZE {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TEXT_INPUT body shorter than header",
        ));
    }
    if body[0] != K_TEXT_INPUT_ENCODING_VERSION || body[1] != 0 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TEXT_INPUT unsupported version or reserved flags",
        ));
    }
    let text_len = read_u16_le(body, 2) as usize;
    if text_len == 0 || text_len > K_MAX_TEXT_INPUT_BYTES {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TEXT_INPUT text length out of bounds",
        ));
    }
    if body.len() != K_TEXT_INPUT_HEADER_SIZE + text_len {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TEXT_INPUT body length mismatch",
        ));
    }
    let text_bytes = &body[K_TEXT_INPUT_HEADER_SIZE..];
    if !is_valid_utf8(text_bytes) {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TEXT_INPUT text is not valid UTF-8",
        ));
    }
    let text = std::str::from_utf8(text_bytes)
        .map_err(|_| {
            proto_err(
                ErrorCode::InvalidControlPayload,
                ErrorAction::DiscardMessage,
                "TEXT_INPUT text is not valid UTF-8",
            )
        })?
        .to_owned();
    Ok(TextInputMessage { text })
}

pub fn encode_session_readiness(message: &SessionReadinessMessage) -> ProtocolResult<Vec<u8>> {
    if message.version != K_SESSION_READINESS_ENCODING_VERSION {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "SESSION_READINESS unsupported version",
        ));
    }
    let mode = message.work_mode as u8;
    let stage = message.stage as u8;
    if WorkMode::from_u8(mode).is_none() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "SESSION_READINESS unknown work_mode",
        ));
    }
    if ReadinessStage::from_u8(stage).is_none() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "SESSION_READINESS unknown stage",
        ));
    }
    let mut out = Vec::with_capacity(K_SESSION_READINESS_BODY_SIZE);
    out.push(message.version);
    out.push(mode);
    out.push(stage);
    out.push(message.flags);
    out.extend_from_slice(&message.video_stream_id.to_le_bytes());
    out.extend_from_slice(&message.surface_generation.to_le_bytes());
    out.extend_from_slice(&message.config_generation.to_le_bytes());
    out.extend_from_slice(&message.reason_code.to_le_bytes());
    Ok(out)
}

pub fn decode_session_readiness(body: &[u8]) -> ProtocolResult<SessionReadinessMessage> {
    if body.len() != K_SESSION_READINESS_BODY_SIZE {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SESSION_READINESS body must be exactly 18 bytes",
        ));
    }
    if body[0] != K_SESSION_READINESS_ENCODING_VERSION {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SESSION_READINESS unsupported version",
        ));
    }
    let Some(work_mode) = WorkMode::from_u8(body[1]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SESSION_READINESS unknown work_mode",
        ));
    };
    let Some(stage) = ReadinessStage::from_u8(body[2]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "SESSION_READINESS unknown stage",
        ));
    };
    Ok(SessionReadinessMessage {
        version: body[0],
        work_mode,
        stage,
        flags: body[3],
        video_stream_id: read_u32_le(body, 4),
        surface_generation: read_u32_le(body, 8),
        config_generation: read_u32_le(body, 12),
        reason_code: read_u16_le(body, 16),
    })
}

pub fn encode_input_share_control(message: &InputShareControlMessage) -> ProtocolResult<Vec<u8>> {
    if message.version != K_INPUT_SHARE_CONTROL_ENCODING_VERSION {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "INPUT_SHARE_CONTROL unsupported version",
        ));
    }
    let action = message.action as u8;
    if InputShareAction::from_u8(action).is_none() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "INPUT_SHARE_CONTROL unknown action",
        ));
    }
    if message.host_identity_hash.len() > K_MAX_INPUT_SHARE_HOST_IDENTITY_HASH_BYTES {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "INPUT_SHARE_CONTROL host_identity_hash exceeds 64 bytes",
        ));
    }
    if !is_ascii_identity_hash(message.host_identity_hash.as_bytes()) {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "INPUT_SHARE_CONTROL host_identity_hash must be ASCII/hex safe",
        ));
    }
    let mut out = Vec::with_capacity(
        K_INPUT_SHARE_CONTROL_HEADER_SIZE + 1 + message.host_identity_hash.len(),
    );
    out.push(message.version);
    out.push(action);
    out.push(message.flags);
    out.extend_from_slice(&message.auth_generation.to_le_bytes());
    out.extend_from_slice(&message.lease_ttl_ms.to_le_bytes());
    out.extend_from_slice(&message.reason_code.to_le_bytes());
    if !append_str_u8(
        &mut out,
        &message.host_identity_hash,
        K_MAX_INPUT_SHARE_HOST_IDENTITY_HASH_BYTES,
    ) {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "INPUT_SHARE_CONTROL host_identity_hash exceeds 64 bytes",
        ));
    }
    Ok(out)
}

pub fn decode_input_share_control(body: &[u8]) -> ProtocolResult<InputShareControlMessage> {
    if body.len() < K_INPUT_SHARE_CONTROL_HEADER_SIZE + 1 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "INPUT_SHARE_CONTROL body shorter than fixed header",
        ));
    }
    if body[0] != K_INPUT_SHARE_CONTROL_ENCODING_VERSION {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "INPUT_SHARE_CONTROL unsupported version",
        ));
    }
    let Some(action) = InputShareAction::from_u8(body[1]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "INPUT_SHARE_CONTROL unknown action",
        ));
    };
    let mut offset = K_INPUT_SHARE_CONTROL_HEADER_SIZE;
    let Some(host_identity_hash) = read_str_u8(
        body,
        &mut offset,
        K_MAX_INPUT_SHARE_HOST_IDENTITY_HASH_BYTES,
    ) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "INPUT_SHARE_CONTROL malformed host_identity_hash or trailing bytes",
        ));
    };
    if offset != body.len() {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "INPUT_SHARE_CONTROL malformed host_identity_hash or trailing bytes",
        ));
    }
    if !is_ascii_identity_hash(host_identity_hash.as_bytes()) {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "INPUT_SHARE_CONTROL host_identity_hash must be ASCII/hex safe",
        ));
    }
    Ok(InputShareControlMessage {
        version: body[0],
        action,
        flags: body[2],
        auth_generation: read_u32_le(body, 3),
        lease_ttl_ms: read_u32_le(body, 7),
        reason_code: read_u16_le(body, 11),
        host_identity_hash,
    })
}

// --- TouchBar codecs (8 message types) ---

pub fn encode_touch_bar_subscribe(message: &TouchBarSubscribeMessage) -> ProtocolResult<Vec<u8>> {
    if message.spectrum_hz > 60
        || (message.spectrum_bands as usize) > K_TB_MAX_SPECTRUM_BANDS
        || message.art_max_px > 128
        || message.system_stats_hz > 10
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_SUBSCRIBE parameter out of range",
        ));
    }
    let mut out = Vec::with_capacity(12);
    out.push(K_TOUCH_BAR_ENCODING_VERSION);
    out.push(message.flags);
    out.extend_from_slice(&message.feature_mask.to_le_bytes());
    out.push(message.spectrum_hz);
    out.push(message.spectrum_bands);
    out.push(message.art_max_px);
    out.push(message.system_stats_hz);
    out.extend_from_slice(&0u32.to_le_bytes());
    Ok(out)
}

pub fn decode_touch_bar_subscribe(body: &[u8]) -> ProtocolResult<TouchBarSubscribeMessage> {
    if body.len() != 12 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_SUBSCRIBE body must be 12 bytes",
        ));
    }
    if body[0] != K_TOUCH_BAR_ENCODING_VERSION || read_u32_le(body, 8) != 0 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_SUBSCRIBE invalid version or reserved bytes",
        ));
    }
    let msg = TouchBarSubscribeMessage {
        flags: body[1],
        feature_mask: read_u16_le(body, 2),
        spectrum_hz: body[4],
        spectrum_bands: body[5],
        art_max_px: body[6],
        system_stats_hz: body[7],
    };
    if msg.spectrum_hz > 60
        || (msg.spectrum_bands as usize) > K_TB_MAX_SPECTRUM_BANDS
        || msg.art_max_px > 128
        || msg.system_stats_hz > 10
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_SUBSCRIBE parameter out of range",
        ));
    }
    Ok(msg)
}

pub fn encode_touch_bar_system_state(
    message: &TouchBarSystemStateMessage,
) -> ProtocolResult<Vec<u8>> {
    let app_category = message.app_category as u8;
    let ime_mode = message.ime_mode as u8;
    if TouchBarAppCategory::from_u8(app_category).is_none()
        || TouchBarImeMode::from_u8(ime_mode).is_none()
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_SYSTEM_STATE enum out of range",
        ));
    }
    let mut out = Vec::with_capacity(
        24 + message.app_id.len() + message.app_name.len() + message.ime_label.len(),
    );
    out.push(K_TOUCH_BAR_ENCODING_VERSION);
    out.push(app_category);
    out.extend_from_slice(&message.state_flags.to_le_bytes());
    out.push(message.volume_pct);
    out.push(message.brightness_pct);
    out.push(message.cpu_pct);
    out.push(message.mem_pct);
    out.push(message.battery_pct);
    out.push(ime_mode);
    out.extend_from_slice(&0u16.to_le_bytes());
    out.extend_from_slice(&message.host_epoch_ms.to_le_bytes());
    if !append_str_u8(&mut out, &message.app_id, 128)
        || !append_str_u8(&mut out, &message.app_name, 64)
        || !append_str_u8(&mut out, &message.ime_label, 16)
        || out.len() > K_MAX_CONTROL_BODY_BYTES
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_SYSTEM_STATE string exceeds limit",
        ));
    }
    Ok(out)
}

pub fn decode_touch_bar_system_state(body: &[u8]) -> ProtocolResult<TouchBarSystemStateMessage> {
    if body.len() < 23 || body.len() > K_MAX_CONTROL_BODY_BYTES {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_SYSTEM_STATE invalid length",
        ));
    }
    let (Some(app_category), Some(ime_mode)) = (
        TouchBarAppCategory::from_u8(body[1]),
        TouchBarImeMode::from_u8(body[9]),
    ) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_SYSTEM_STATE invalid header fields",
        ));
    };
    if body[0] != K_TOUCH_BAR_ENCODING_VERSION || read_u16_le(body, 10) != 0 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_SYSTEM_STATE invalid header fields",
        ));
    }
    let mut offset = 20;
    let (Some(app_id), Some(app_name), Some(ime_label)) = (
        read_str_u8(body, &mut offset, 128),
        read_str_u8(body, &mut offset, 64),
        read_str_u8(body, &mut offset, 16),
    ) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_SYSTEM_STATE malformed string section",
        ));
    };
    if offset != body.len() {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_SYSTEM_STATE malformed string section",
        ));
    }
    Ok(TouchBarSystemStateMessage {
        app_category,
        state_flags: read_u16_le(body, 2),
        volume_pct: body[4],
        brightness_pct: body[5],
        cpu_pct: body[6],
        mem_pct: body[7],
        battery_pct: body[8],
        ime_mode,
        host_epoch_ms: read_u64_le(body, 12),
        app_id,
        app_name,
        ime_label,
    })
}

pub fn encode_touch_bar_media_state(
    message: &TouchBarMediaStateMessage,
) -> ProtocolResult<Vec<u8>> {
    let playback_state = message.playback_state as u8;
    if TouchBarPlaybackState::from_u8(playback_state).is_none() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_MEDIA_STATE invalid playback_state",
        ));
    }
    let mut out = Vec::with_capacity(
        40 + message.title.len()
            + message.artist.len()
            + message.album.len()
            + message.source_app.len(),
    );
    out.push(K_TOUCH_BAR_ENCODING_VERSION);
    out.push(playback_state);
    out.extend_from_slice(&message.media_flags.to_le_bytes());
    out.extend_from_slice(&message.track_id.to_le_bytes());
    out.extend_from_slice(&message.duration_ms.to_le_bytes());
    out.extend_from_slice(&message.position_ms.to_le_bytes());
    out.extend_from_slice(&message.playback_rate_x1000.to_le_bytes());
    out.extend_from_slice(&0u16.to_le_bytes());
    out.extend_from_slice(&message.anchor_host_us.to_le_bytes());
    if !append_str_u16(&mut out, &message.title, 256)
        || !append_str_u16(&mut out, &message.artist, 256)
        || !append_str_u16(&mut out, &message.album, 256)
        || !append_str_u8(&mut out, &message.source_app, 64)
        || out.len() > K_MAX_CONTROL_BODY_BYTES
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_MEDIA_STATE string exceeds limit",
        ));
    }
    Ok(out)
}

pub fn decode_touch_bar_media_state(body: &[u8]) -> ProtocolResult<TouchBarMediaStateMessage> {
    if body.len() < 35 || body.len() > K_MAX_CONTROL_BODY_BYTES {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_MEDIA_STATE invalid length",
        ));
    }
    let Some(playback_state) = TouchBarPlaybackState::from_u8(body[1]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_MEDIA_STATE invalid header fields",
        ));
    };
    if body[0] != K_TOUCH_BAR_ENCODING_VERSION || read_u16_le(body, 18) != 0 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_MEDIA_STATE invalid header fields",
        ));
    }
    let mut offset = 28;
    let (Some(title), Some(artist), Some(album), Some(source_app)) = (
        read_str_u16(body, &mut offset, 256),
        read_str_u16(body, &mut offset, 256),
        read_str_u16(body, &mut offset, 256),
        read_str_u8(body, &mut offset, 64),
    ) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_MEDIA_STATE malformed string section",
        ));
    };
    if offset != body.len() {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_MEDIA_STATE malformed string section",
        ));
    }
    Ok(TouchBarMediaStateMessage {
        playback_state,
        media_flags: read_u16_le(body, 2),
        track_id: read_u32_le(body, 4),
        duration_ms: read_u32_le(body, 8),
        position_ms: read_u32_le(body, 12),
        playback_rate_x1000: read_u16_le(body, 16),
        anchor_host_us: read_u64_le(body, 20),
        title,
        artist,
        album,
        source_app,
    })
}

pub fn encode_touch_bar_lyric_state(
    message: &TouchBarLyricStateMessage,
) -> ProtocolResult<Vec<u8>> {
    if message.word_spans.len() > K_TB_MAX_LYRIC_WORD_SPANS
        || message.line_end_ms < message.line_start_ms
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_LYRIC_STATE invalid timing or word_spans count",
        ));
    }
    let mut out = Vec::with_capacity(
        28 + message.text.len()
            + message.sub_text.len()
            + message.next_text.len()
            + message.word_spans.len() * 4,
    );
    out.push(K_TOUCH_BAR_ENCODING_VERSION);
    out.push(message.lyric_flags);
    out.extend_from_slice(&(message.word_spans.len() as u16).to_le_bytes());
    out.extend_from_slice(&message.track_id.to_le_bytes());
    out.extend_from_slice(&message.line_index.to_le_bytes());
    out.extend_from_slice(&message.line_start_ms.to_le_bytes());
    out.extend_from_slice(&message.line_end_ms.to_le_bytes());
    if !append_str_u16(&mut out, &message.text, 512)
        || !append_str_u16(&mut out, &message.sub_text, 512)
        || !append_str_u16(&mut out, &message.next_text, 512)
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_LYRIC_STATE text exceeds limit",
        ));
    }
    for span in &message.word_spans {
        out.extend_from_slice(&span.offset_ms.to_le_bytes());
        out.push(span.duration_x10_ms);
        out.push(span.utf8_byte_len);
    }
    if out.len() > K_MAX_CONTROL_BODY_BYTES {
        return Err(proto_err(
            ErrorCode::PayloadTooLarge,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_LYRIC_STATE exceeds max control payload",
        ));
    }
    Ok(out)
}

pub fn decode_touch_bar_lyric_state(body: &[u8]) -> ProtocolResult<TouchBarLyricStateMessage> {
    if body.len() < 26 || body.len() > K_MAX_CONTROL_BODY_BYTES {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_LYRIC_STATE invalid length",
        ));
    }
    if body[0] != K_TOUCH_BAR_ENCODING_VERSION {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_LYRIC_STATE unsupported encoding version",
        ));
    }
    let word_count = read_u16_le(body, 2) as usize;
    if word_count > K_TB_MAX_LYRIC_WORD_SPANS {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_LYRIC_STATE word_count exceeds limit",
        ));
    }
    let line_start_ms = read_u32_le(body, 12);
    let line_end_ms = read_u32_le(body, 16);
    if line_end_ms < line_start_ms {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_LYRIC_STATE line_end_ms < line_start_ms",
        ));
    }
    let mut offset = 20;
    let (Some(text), Some(sub_text), Some(next_text)) = (
        read_str_u16(body, &mut offset, 512),
        read_str_u16(body, &mut offset, 512),
        read_str_u16(body, &mut offset, 512),
    ) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_LYRIC_STATE malformed strings or word_spans",
        ));
    };
    if offset + word_count * 4 != body.len() {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_LYRIC_STATE malformed strings or word_spans",
        ));
    }
    let mut word_spans = Vec::with_capacity(word_count);
    for _ in 0..word_count {
        word_spans.push(TouchBarLyricWordSpan {
            offset_ms: read_u16_le(body, offset),
            duration_x10_ms: body[offset + 2],
            utf8_byte_len: body[offset + 3],
        });
        offset += 4;
    }
    Ok(TouchBarLyricStateMessage {
        lyric_flags: body[1],
        track_id: read_u32_le(body, 4),
        line_index: read_u32_le(body, 8),
        line_start_ms,
        line_end_ms,
        text,
        sub_text,
        next_text,
        word_spans,
    })
}

pub fn encode_touch_bar_media_art(message: &TouchBarMediaArtMessage) -> ProtocolResult<Vec<u8>> {
    let fmt = message.image_format as u8;
    if TouchBarArtFormat::from_u8(fmt).is_none()
        || message.image_bytes.len() > K_TB_MAX_MEDIA_ART_BYTES
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_MEDIA_ART invalid format or oversized image",
        ));
    }
    let mut out = Vec::with_capacity(16 + message.image_bytes.len());
    out.push(K_TOUCH_BAR_ENCODING_VERSION);
    out.push(fmt);
    out.extend_from_slice(&message.width.to_le_bytes());
    out.extend_from_slice(&message.height.to_le_bytes());
    out.push(message.accent_r);
    out.push(message.accent_g);
    out.push(message.accent_b);
    out.push(0);
    out.extend_from_slice(&(message.image_bytes.len() as u16).to_le_bytes());
    out.extend_from_slice(&message.track_id.to_le_bytes());
    out.extend_from_slice(&message.image_bytes);
    Ok(out)
}

pub fn decode_touch_bar_media_art(body: &[u8]) -> ProtocolResult<TouchBarMediaArtMessage> {
    if body.len() < 16 || body.len() > K_MAX_CONTROL_BODY_BYTES {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_MEDIA_ART invalid length",
        ));
    }
    let Some(image_format) = TouchBarArtFormat::from_u8(body[1]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_MEDIA_ART malformed payload",
        ));
    };
    let data_len = read_u16_le(body, 10) as usize;
    if body[0] != K_TOUCH_BAR_ENCODING_VERSION
        || body[9] != 0
        || data_len > K_TB_MAX_MEDIA_ART_BYTES
        || 16 + data_len != body.len()
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_MEDIA_ART malformed payload",
        ));
    }
    Ok(TouchBarMediaArtMessage {
        image_format,
        width: read_u16_le(body, 2),
        height: read_u16_le(body, 4),
        accent_r: body[6],
        accent_g: body[7],
        accent_b: body[8],
        track_id: read_u32_le(body, 12),
        image_bytes: body[16..].to_vec(),
    })
}

pub fn encode_touch_bar_spectrum(message: &TouchBarSpectrumMessage) -> ProtocolResult<Vec<u8>> {
    if message.bands.len() > K_TB_MAX_SPECTRUM_BANDS {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_SPECTRUM bands count exceeds limit",
        ));
    }
    let mut out = Vec::with_capacity(12 + message.bands.len());
    out.push(K_TOUCH_BAR_ENCODING_VERSION);
    out.push(message.bands.len() as u8);
    out.push(message.peak_level);
    out.push(message.flags);
    out.extend_from_slice(&0u32.to_le_bytes());
    out.extend_from_slice(&message.frame_seq.to_le_bytes());
    out.extend_from_slice(&message.bands);
    Ok(out)
}

pub fn decode_touch_bar_spectrum(body: &[u8]) -> ProtocolResult<TouchBarSpectrumMessage> {
    if body.len() < 12 || body.len() > 12 + K_TB_MAX_SPECTRUM_BANDS {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_SPECTRUM invalid length",
        ));
    }
    let band_count = body[1] as usize;
    if body[0] != K_TOUCH_BAR_ENCODING_VERSION
        || read_u32_le(body, 4) != 0
        || band_count > K_TB_MAX_SPECTRUM_BANDS
        || 12 + band_count != body.len()
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_SPECTRUM malformed payload",
        ));
    }
    Ok(TouchBarSpectrumMessage {
        peak_level: body[2],
        flags: body[3],
        frame_seq: read_u32_le(body, 8),
        bands: body[12..].to_vec(),
    })
}

pub fn encode_touch_bar_action(message: &TouchBarActionMessage) -> ProtocolResult<Vec<u8>> {
    let kind = message.action_kind as u8;
    if TouchBarActionKind::from_u8(kind).is_none()
        || message.payload.len() > K_TB_MAX_ACTION_PAYLOAD_BYTES
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_ACTION invalid action_kind or payload size",
        ));
    }
    let mut out = Vec::with_capacity(12 + message.payload.len());
    out.push(K_TOUCH_BAR_ENCODING_VERSION);
    out.push(kind);
    out.extend_from_slice(&message.flags.to_le_bytes());
    out.extend_from_slice(&(message.param_i32 as u32).to_le_bytes());
    out.extend_from_slice(&(message.payload.len() as u16).to_le_bytes());
    out.extend_from_slice(&0u16.to_le_bytes());
    out.extend_from_slice(message.payload.as_bytes());
    Ok(out)
}

pub fn decode_touch_bar_action(body: &[u8]) -> ProtocolResult<TouchBarActionMessage> {
    if body.len() < 12 || body.len() > K_MAX_CONTROL_BODY_BYTES {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_ACTION invalid length",
        ));
    }
    let Some(action_kind) = TouchBarActionKind::from_u8(body[1]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_ACTION malformed payload",
        ));
    };
    let payload_len = read_u16_le(body, 8) as usize;
    if body[0] != K_TOUCH_BAR_ENCODING_VERSION
        || read_u16_le(body, 10) != 0
        || payload_len > K_TB_MAX_ACTION_PAYLOAD_BYTES
        || 12 + payload_len != body.len()
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_ACTION malformed payload",
        ));
    }
    let payload = std::str::from_utf8(&body[12..])
        .map_err(|_| {
            proto_err(
                ErrorCode::InvalidControlPayload,
                ErrorAction::DiscardMessage,
                "TOUCH_BAR_ACTION payload is not valid UTF-8",
            )
        })?
        .to_owned();
    Ok(TouchBarActionMessage {
        action_kind,
        flags: read_u16_le(body, 2),
        param_i32: read_u32_le(body, 4) as i32,
        payload,
    })
}

pub fn encode_touch_bar_app_list(message: &TouchBarAppListMessage) -> ProtocolResult<Vec<u8>> {
    if message.apps.len() > K_TB_MAX_APP_LIST_ENTRIES {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_APP_LIST exceeds max entries",
        ));
    }
    let mut out = Vec::with_capacity(64);
    out.push(K_TOUCH_BAR_ENCODING_VERSION);
    out.push(message.apps.len() as u8);
    out.extend_from_slice(&0u16.to_le_bytes());
    for entry in &message.apps {
        out.push(entry.flags);
        out.push(entry.badge_count);
        if !append_str_u8(&mut out, &entry.app_id, 128) || !append_str_u8(&mut out, &entry.name, 64)
        {
            return Err(proto_err(
                ErrorCode::InvalidLocalArgument,
                ErrorAction::RejectLocalArgument,
                "TOUCH_BAR_APP_LIST entry string exceeds limit",
            ));
        }
    }
    if out.len() > K_MAX_CONTROL_BODY_BYTES {
        return Err(proto_err(
            ErrorCode::PayloadTooLarge,
            ErrorAction::RejectLocalArgument,
            "TOUCH_BAR_APP_LIST exceeds max control payload",
        ));
    }
    Ok(out)
}

pub fn decode_touch_bar_app_list(body: &[u8]) -> ProtocolResult<TouchBarAppListMessage> {
    if body.len() < 4 || body.len() > K_MAX_CONTROL_BODY_BYTES {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_APP_LIST invalid length",
        ));
    }
    let count = body[1] as usize;
    if body[0] != K_TOUCH_BAR_ENCODING_VERSION
        || read_u16_le(body, 2) != 0
        || count > K_TB_MAX_APP_LIST_ENTRIES
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_APP_LIST invalid header",
        ));
    }
    let mut apps = Vec::with_capacity(count);
    let mut offset = 4;
    for _ in 0..count {
        if offset + 2 > body.len() {
            return Err(proto_err(
                ErrorCode::InvalidControlPayload,
                ErrorAction::DiscardMessage,
                "TOUCH_BAR_APP_LIST truncated entry",
            ));
        }
        let flags = body[offset];
        let badge_count = body[offset + 1];
        offset += 2;
        let (Some(app_id), Some(name)) = (
            read_str_u8(body, &mut offset, 128),
            read_str_u8(body, &mut offset, 64),
        ) else {
            return Err(proto_err(
                ErrorCode::InvalidControlPayload,
                ErrorAction::DiscardMessage,
                "TOUCH_BAR_APP_LIST malformed entry strings",
            ));
        };
        apps.push(TouchBarAppEntry {
            flags,
            badge_count,
            app_id,
            name,
        });
    }
    if offset != body.len() {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "TOUCH_BAR_APP_LIST trailing bytes",
        ));
    }
    Ok(TouchBarAppListMessage { apps })
}

// --- ClipboardSync helpers and codecs ---

#[must_use]
pub fn fnv1a_32(bytes: &[u8]) -> u32 {
    let mut hash: u32 = 2_166_136_261;
    for &b in bytes {
        hash ^= u32::from(b);
        hash = hash.wrapping_mul(16_777_619);
    }
    hash
}

/// Strict RFC 3629 UTF-8 validator matching C++ `deskmate::protocol::is_valid_utf8`.
#[must_use]
pub fn is_valid_utf8(bytes: &[u8]) -> bool {
    let n = bytes.len();
    let mut i = 0;
    while i < n {
        let b0 = bytes[i];
        if b0 <= 0x7F {
            i += 1;
            continue;
        }
        if (0xC2..=0xDF).contains(&b0) {
            if i + 1 >= n {
                return false;
            }
            let b1 = bytes[i + 1];
            if !(0x80..=0xBF).contains(&b1) {
                return false;
            }
            i += 2;
            continue;
        }
        if (0xE0..=0xEF).contains(&b0) {
            if i + 2 >= n {
                return false;
            }
            let b1 = bytes[i + 1];
            let b2 = bytes[i + 2];
            if !(0x80..=0xBF).contains(&b2) {
                return false;
            }
            if b0 == 0xE0 {
                if !(0xA0..=0xBF).contains(&b1) {
                    return false;
                }
            } else if b0 == 0xED {
                if !(0x80..=0x9F).contains(&b1) {
                    return false;
                }
            } else if !(0x80..=0xBF).contains(&b1) {
                return false;
            }
            i += 3;
            continue;
        }
        if (0xF0..=0xF4).contains(&b0) {
            if i + 3 >= n {
                return false;
            }
            let b1 = bytes[i + 1];
            let b2 = bytes[i + 2];
            let b3 = bytes[i + 3];
            if !(0x80..=0xBF).contains(&b2) || !(0x80..=0xBF).contains(&b3) {
                return false;
            }
            if b0 == 0xF0 {
                if !(0x90..=0xBF).contains(&b1) {
                    return false;
                }
            } else if b0 == 0xF4 {
                if !(0x80..=0x8F).contains(&b1) {
                    return false;
                }
            } else if !(0x80..=0xBF).contains(&b1) {
                return false;
            }
            i += 4;
            continue;
        }
        return false;
    }
    true
}

pub fn encode_clipboard_sync_chunk(chunk: &ClipboardSyncChunk) -> ProtocolResult<Vec<u8>> {
    if !is_valid_clipboard_chunk_shape(chunk) {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "CLIPBOARD_SYNC chunk header or payload length is invalid",
        ));
    }
    let mut out = Vec::with_capacity(K_CLIPBOARD_HEADER_SIZE + chunk.utf8_chunk.len());
    out.push(chunk.encoding_version);
    out.push(chunk.flags);
    out.push(chunk.chunk_index);
    out.push(chunk.chunk_total);
    out.extend_from_slice(&chunk.transfer_id.to_le_bytes());
    out.extend_from_slice(&chunk.total_utf8_bytes.to_le_bytes());
    out.extend_from_slice(&chunk.content_hash32.to_le_bytes());
    out.extend_from_slice(&chunk.utf8_chunk);
    Ok(out)
}

pub fn decode_clipboard_sync_chunk(body: &[u8]) -> ProtocolResult<ClipboardSyncChunk> {
    if body.len() < K_CLIPBOARD_HEADER_SIZE
        || body.len() > K_CLIPBOARD_HEADER_SIZE + K_CLIPBOARD_MAX_CHUNK_BYTES
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "CLIPBOARD_SYNC body length out of bounds",
        ));
    }
    let chunk = ClipboardSyncChunk {
        encoding_version: body[0],
        flags: body[1],
        chunk_index: body[2],
        chunk_total: body[3],
        transfer_id: read_u32_le(body, 4),
        total_utf8_bytes: read_u32_le(body, 8),
        content_hash32: read_u32_le(body, 12),
        utf8_chunk: body[K_CLIPBOARD_HEADER_SIZE..].to_vec(),
    };
    if !is_valid_clipboard_chunk_shape(&chunk) {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "CLIPBOARD_SYNC body contains invalid header fields or chunk size",
        ));
    }
    Ok(chunk)
}

pub fn split_clipboard_text(
    utf8: &[u8],
    transfer_id: u32,
) -> ProtocolResult<Vec<ClipboardSyncChunk>> {
    if utf8.is_empty() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "CLIPBOARD_SYNC text must not be empty",
        ));
    }
    if utf8.len() > K_CLIPBOARD_MAX_UTF8_BYTES {
        return Err(proto_err(
            ErrorCode::PayloadTooLarge,
            ErrorAction::RejectLocalArgument,
            "CLIPBOARD_SYNC text exceeds 65536 bytes",
        ));
    }
    if !is_valid_utf8(utf8) {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "CLIPBOARD_SYNC text is not valid UTF-8",
        ));
    }
    let total_bytes = utf8.len() as u32;
    let hash = fnv1a_32(utf8);
    let chunk_count = utf8.len().div_ceil(K_CLIPBOARD_MAX_CHUNK_BYTES);
    let mut chunks = Vec::with_capacity(chunk_count);
    for i in 0..chunk_count {
        let offset = i * K_CLIPBOARD_MAX_CHUNK_BYTES;
        let len = K_CLIPBOARD_MAX_CHUNK_BYTES.min(utf8.len() - offset);
        chunks.push(ClipboardSyncChunk {
            encoding_version: K_CLIPBOARD_SYNC_ENCODING_VERSION,
            flags: 0,
            chunk_index: i as u8,
            chunk_total: chunk_count as u8,
            transfer_id,
            total_utf8_bytes: total_bytes,
            content_hash32: hash,
            utf8_chunk: utf8[offset..offset + len].to_vec(),
        });
    }
    Ok(chunks)
}

#[must_use]
pub const fn make_clipboard_ack_chunk(
    transfer_id: u32,
    total_utf8_bytes: u32,
    content_hash32: u32,
) -> ClipboardSyncChunk {
    ClipboardSyncChunk {
        encoding_version: K_CLIPBOARD_SYNC_ENCODING_VERSION,
        flags: K_CLIPBOARD_FLAG_ACK,
        chunk_index: 0,
        chunk_total: 1,
        transfer_id,
        total_utf8_bytes,
        content_hash32,
        utf8_chunk: Vec::new(),
    }
}

// --- Audio / Input / Pen codecs ---

pub fn encode_audio_payload(frame: &AudioFrame) -> ProtocolResult<Vec<u8>> {
    if !matches!(frame.codec, AudioCodec::PcmS16Le) {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "audio codec is not supported",
        ));
    }
    if frame.channels == 0 || frame.channels > 2 {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "audio channel count must be 1 or 2",
        ));
    }
    if frame.sample_rate_hz < K_MIN_AUDIO_SAMPLE_RATE_HZ
        || frame.sample_rate_hz > K_MAX_AUDIO_SAMPLE_RATE_HZ
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "audio sample_rate_hz out of supported range",
        ));
    }
    if (frame.flags & !K_AUDIO_FLAG_VALID_MASK) != 0 {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "audio flags contain unknown bits",
        ));
    }
    if frame.data.is_empty() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "audio frame data must not be empty",
        ));
    }
    let frame_stride = (frame.channels as usize) * 2;
    if !frame.data.len().is_multiple_of(frame_stride) {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "PCM S16LE audio payload must be aligned to channel frame size",
        ));
    }
    if frame.data.len() > K_MAX_NON_VIDEO_PAYLOAD - K_AUDIO_PAYLOAD_HEADER_SIZE {
        return Err(proto_err(
            ErrorCode::PayloadTooLarge,
            ErrorAction::RejectLocalArgument,
            "audio payload exceeds 4096 bytes",
        ));
    }

    let mut payload = vec![0u8; K_AUDIO_PAYLOAD_HEADER_SIZE];
    payload[0] = frame.codec as u8;
    payload[1] = frame.channels;
    write_u16_le(&mut payload, 2, frame.flags);
    write_u32_le(&mut payload, 4, frame.sample_rate_hz);
    payload.extend_from_slice(&frame.data);
    Ok(payload)
}

pub fn decode_audio_payload(payload: &[u8]) -> ProtocolResult<AudioFrame> {
    if payload.len() > K_MAX_NON_VIDEO_PAYLOAD {
        return Err(proto_err(
            ErrorCode::PayloadTooLarge,
            ErrorAction::DiscardMessage,
            "audio payload exceeds 4096 bytes",
        ));
    }
    if payload.len() <= K_AUDIO_PAYLOAD_HEADER_SIZE {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "audio payload is shorter than header plus samples",
        ));
    }
    if payload[0] != AudioCodec::PcmS16Le as u8 {
        return Err(proto_err(
            ErrorCode::UnsupportedMessageType,
            ErrorAction::DiscardMessage,
            "audio payload uses an unsupported codec",
        ));
    }
    let channels = payload[1];
    let flags = read_u16_le(payload, 2);
    let sample_rate_hz = read_u32_le(payload, 4);
    if channels == 0
        || channels > 2
        || (flags & !K_AUDIO_FLAG_VALID_MASK) != 0
        || !(K_MIN_AUDIO_SAMPLE_RATE_HZ..=K_MAX_AUDIO_SAMPLE_RATE_HZ).contains(&sample_rate_hz)
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "audio payload header contains invalid parameters",
        ));
    }
    let data_size = payload.len() - K_AUDIO_PAYLOAD_HEADER_SIZE;
    let frame_stride = (channels as usize) * 2;
    if !data_size.is_multiple_of(frame_stride) {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "PCM S16LE audio payload is not aligned to channel frame size",
        ));
    }
    Ok(AudioFrame {
        codec: AudioCodec::PcmS16Le,
        channels,
        flags,
        sample_rate_hz,
        data: payload[K_AUDIO_PAYLOAD_HEADER_SIZE..].to_vec(),
    })
}

pub fn encode_input_payload(event: &InputEvent) -> ProtocolResult<Vec<u8>> {
    const K_INPUT_PAYLOAD_SIZE: usize = 28;
    let kind = event.kind as u8;
    if !is_known_input_kind(kind) {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "input kind is not defined in protocol revision 1",
        ));
    }
    if !event.x.is_finite()
        || !event.y.is_finite()
        || !event.dx.is_finite()
        || !event.dy.is_finite()
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "input coordinates must be finite",
        ));
    }
    if matches!(event.kind, InputKind::Key)
        && event.keycode == 0
        && (event.flags & K_KEY_FLAG_RELEASE_ALL) == 0
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "key events require a non-zero keycode unless ReleaseAll is set",
        ));
    }
    if matches!(event.kind, InputKind::Mouse) {
        if !is_valid_mouse_action(event.pointer_id) {
            return Err(proto_err(
                ErrorCode::InvalidLocalArgument,
                ErrorAction::RejectLocalArgument,
                "mouse action is not defined in protocol revision 1",
            ));
        }
        if matches!(
            event.pointer_id,
            K_MOUSE_ACTION_BUTTON_DOWN | K_MOUSE_ACTION_BUTTON_UP
        ) && !is_valid_mouse_button(event.keycode)
        {
            return Err(proto_err(
                ErrorCode::InvalidLocalArgument,
                ErrorAction::RejectLocalArgument,
                "mouse button id is not defined in protocol revision 1",
            ));
        }
    }
    let mut payload = vec![0u8; K_INPUT_PAYLOAD_SIZE];
    payload[0] = kind;
    payload[1] = event.pointer_id;
    write_u16_le(&mut payload, 2, event.flags);
    write_f32_le(&mut payload, 4, event.x);
    write_f32_le(&mut payload, 8, event.y);
    write_f32_le(&mut payload, 12, event.dx);
    write_f32_le(&mut payload, 16, event.dy);
    write_u32_le(&mut payload, 20, event.keycode);
    write_u32_le(&mut payload, 24, 0);
    Ok(payload)
}

pub fn decode_input_payload(payload: &[u8]) -> ProtocolResult<InputEvent> {
    const K_INPUT_PAYLOAD_SIZE: usize = 28;
    if payload.len() != K_INPUT_PAYLOAD_SIZE {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "input payload must be exactly 28 bytes",
        ));
    }
    let kind = match payload[0] {
        1 => InputKind::TouchDown,
        2 => InputKind::TouchMove,
        3 => InputKind::TouchUp,
        4 => InputKind::TouchCancel,
        5 => InputKind::Scroll,
        6 => InputKind::Key,
        8 => InputKind::Mouse,
        _ => {
            return Err(proto_err(
                ErrorCode::UnsupportedMessageType,
                ErrorAction::DiscardMessage,
                "input payload carries an unknown event kind",
            ));
        }
    };
    if read_u32_le(payload, 24) != 0 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "input payload reserved field must be zero",
        ));
    }
    let pointer_id = payload[1];
    let keycode = read_u32_le(payload, 20);
    if kind == InputKind::Mouse {
        if !is_valid_mouse_action(pointer_id) {
            return Err(proto_err(
                ErrorCode::InvalidControlPayload,
                ErrorAction::DiscardMessage,
                "input payload carries an invalid mouse action",
            ));
        }
        if matches!(
            pointer_id,
            K_MOUSE_ACTION_BUTTON_DOWN | K_MOUSE_ACTION_BUTTON_UP
        ) && !is_valid_mouse_button(keycode)
        {
            return Err(proto_err(
                ErrorCode::InvalidControlPayload,
                ErrorAction::DiscardMessage,
                "input payload carries an invalid mouse button id",
            ));
        }
    }
    let x = read_f32_le(payload, 4);
    let y = read_f32_le(payload, 8);
    let dx = read_f32_le(payload, 12);
    let dy = read_f32_le(payload, 16);
    if !x.is_finite() || !y.is_finite() || !dx.is_finite() || !dy.is_finite() {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "input payload carries a non-finite coordinate",
        ));
    }
    Ok(InputEvent {
        kind,
        pointer_id,
        flags: read_u16_le(payload, 2),
        x,
        y,
        dx,
        dy,
        keycode,
        timestamp_us: 0,
    })
}

#[must_use]
pub fn is_pen_input_payload(payload: &[u8]) -> bool {
    payload.first().copied() == Some(InputKind::Pen as u8)
}

fn pen_values_valid(event: &PenInputEvent) -> bool {
    event.x.is_finite()
        && event.y.is_finite()
        && event.pressure.is_finite()
        && event.tilt_x.is_finite()
        && event.tilt_y.is_finite()
        && event.twist.is_finite()
        && (0.0..=1.0).contains(&event.x)
        && (0.0..=1.0).contains(&event.y)
        && (0.0..=1.0).contains(&event.pressure)
        && (-90.0..=90.0).contains(&event.tilt_x)
        && (-90.0..=90.0).contains(&event.tilt_y)
        && (0.0..=360.0).contains(&event.twist)
}

pub fn encode_pen_input_payload(event: &PenInputEvent) -> ProtocolResult<Vec<u8>> {
    const K_PEN_PAYLOAD_SIZE: usize = 32;
    let phase = event.phase as u8;
    if PenPhase::from_u8(phase).is_none() {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "pen phase is not defined in protocol revision 1",
        ));
    }
    if (event.flags & !K_PEN_FLAG_VALID_MASK) != 0 {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "pen input flags contain unknown bits",
        ));
    }
    if !pen_values_valid(event) {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "pen input values out of valid range",
        ));
    }
    let mut payload = vec![0u8; K_PEN_PAYLOAD_SIZE];
    payload[0] = InputKind::Pen as u8;
    payload[1] = phase;
    write_u16_le(&mut payload, 2, event.flags);
    write_f32_le(&mut payload, 4, event.x);
    write_f32_le(&mut payload, 8, event.y);
    write_f32_le(&mut payload, 12, event.pressure);
    write_f32_le(&mut payload, 16, event.tilt_x);
    write_f32_le(&mut payload, 20, event.tilt_y);
    write_f32_le(&mut payload, 24, event.twist);
    write_u32_le(&mut payload, 28, 0);
    Ok(payload)
}

pub fn decode_pen_input_payload(payload: &[u8]) -> ProtocolResult<PenInputEvent> {
    const K_PEN_PAYLOAD_SIZE: usize = 32;
    if payload.len() != K_PEN_PAYLOAD_SIZE {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "pen input payload must be exactly 32 bytes",
        ));
    }
    if payload[0] != InputKind::Pen as u8 {
        return Err(proto_err(
            ErrorCode::UnsupportedMessageType,
            ErrorAction::DiscardMessage,
            "pen input payload kind must be Pen (7)",
        ));
    }
    let Some(phase) = PenPhase::from_u8(payload[1]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "pen input payload carries an unknown phase",
        ));
    };
    let flags = read_u16_le(payload, 2);
    if (flags & !K_PEN_FLAG_VALID_MASK) != 0 || read_u32_le(payload, 28) != 0 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "pen input payload flags or reserved bytes are invalid",
        ));
    }
    let event = PenInputEvent {
        phase,
        flags,
        x: read_f32_le(payload, 4),
        y: read_f32_le(payload, 8),
        pressure: read_f32_le(payload, 12),
        tilt_x: read_f32_le(payload, 16),
        tilt_y: read_f32_le(payload, 20),
        twist: read_f32_le(payload, 24),
        timestamp_us: 0,
    };
    if !pen_values_valid(&event) {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "pen input payload carries out-of-range or non-finite values",
        ));
    }
    Ok(event)
}

// --- CapabilitySet / StreamProfile / StreamPrepareBody codecs ---

fn validate_capabilities_for_encode(capabilities: &CapabilitySet) -> bool {
    capabilities.encoders.len() <= K_MAX_CAPABILITY_ITEMS
        && capabilities.pixel_formats.len() <= K_MAX_CAPABILITY_ITEMS
        && capabilities.resolutions.len() <= K_MAX_CAPABILITY_ITEMS
        && capabilities
            .encoders
            .iter()
            .all(|&e| matches!(e, VideoEncoder::H264 | VideoEncoder::Hevc))
        && capabilities.pixel_formats.iter().all(|&f| {
            matches!(
                f,
                PixelFormat::Nv12 | PixelFormat::P010 | PixelFormat::Bgra8
            )
        })
        && capabilities
            .resolutions
            .iter()
            .all(|r| r.width != 0 && r.height != 0 && r.refresh_hz != 0)
}

pub fn encode_capabilities(capabilities: &CapabilitySet) -> ProtocolResult<Vec<u8>> {
    if !validate_capabilities_for_encode(capabilities) {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "capabilities contain invalid tags or exceed eight items per category",
        ));
    }
    let mut bytes = Vec::with_capacity(
        4 + capabilities.encoders.len()
            + capabilities.pixel_formats.len()
            + capabilities.resolutions.len() * 6,
    );
    bytes.push(K_CAPABILITY_ENCODING_VERSION);
    bytes.push(capabilities.encoders.len() as u8);
    for &encoder in &capabilities.encoders {
        bytes.push(encoder as u8);
    }
    bytes.push(capabilities.pixel_formats.len() as u8);
    for &format in &capabilities.pixel_formats {
        bytes.push(format as u8);
    }
    bytes.push(capabilities.resolutions.len() as u8);
    for res in &capabilities.resolutions {
        bytes.extend_from_slice(&res.width.to_le_bytes());
        bytes.extend_from_slice(&res.height.to_le_bytes());
        bytes.extend_from_slice(&res.refresh_hz.to_le_bytes());
    }
    Ok(bytes)
}

pub fn decode_capabilities(bytes: &[u8]) -> ProtocolResult<CapabilitySet> {
    let mut offset = 0usize;
    if bytes.len() < 4 || bytes[offset] != K_CAPABILITY_ENCODING_VERSION {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "capability body has an unsupported encoding",
        ));
    }
    offset += 1;

    let encoder_count = bytes[offset] as usize;
    offset += 1;
    if encoder_count > K_MAX_CAPABILITY_ITEMS || offset + encoder_count > bytes.len() {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "capability encoder list is out of bounds",
        ));
    }
    let mut encoders = Vec::with_capacity(encoder_count);
    for _ in 0..encoder_count {
        let Some(encoder) = VideoEncoder::from_u8(bytes[offset]) else {
            return Err(proto_err(
                ErrorCode::InvalidControlPayload,
                ErrorAction::DiscardMessage,
                "capability body contains an unknown encoder",
            ));
        };
        offset += 1;
        encoders.push(encoder);
    }

    if offset >= bytes.len() {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "capability body is missing its pixel format list",
        ));
    }
    let format_count = bytes[offset] as usize;
    offset += 1;
    if format_count > K_MAX_CAPABILITY_ITEMS || offset + format_count > bytes.len() {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "capability pixel format list is out of bounds",
        ));
    }
    let mut pixel_formats = Vec::with_capacity(format_count);
    for _ in 0..format_count {
        let Some(format) = PixelFormat::from_u8(bytes[offset]) else {
            return Err(proto_err(
                ErrorCode::InvalidControlPayload,
                ErrorAction::DiscardMessage,
                "capability body contains an unknown pixel format",
            ));
        };
        offset += 1;
        pixel_formats.push(format);
    }

    if offset >= bytes.len() {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "capability body is missing its resolution list",
        ));
    }
    let resolution_count = bytes[offset] as usize;
    offset += 1;
    if resolution_count > K_MAX_CAPABILITY_ITEMS || offset + resolution_count * 6 != bytes.len() {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "capability resolution list is out of bounds",
        ));
    }
    let mut resolutions = Vec::with_capacity(resolution_count);
    for _ in 0..resolution_count {
        let width = read_u16_le(bytes, offset);
        let height = read_u16_le(bytes, offset + 2);
        let refresh_hz = read_u16_le(bytes, offset + 4);
        offset += 6;
        if width == 0 || height == 0 || refresh_hz == 0 {
            return Err(proto_err(
                ErrorCode::InvalidControlPayload,
                ErrorAction::DiscardMessage,
                "capability body contains a zero display dimension",
            ));
        }
        resolutions.push(DisplayResolution {
            width,
            height,
            refresh_hz,
        });
    }
    Ok(CapabilitySet {
        encoders,
        pixel_formats,
        resolutions,
    })
}

pub fn encode_stream_profile(profile: &StreamProfile) -> ProtocolResult<Vec<u8>> {
    if !is_stream_profile_compatible(profile) {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "stream profile P010 pixel format requires HEVC encoder",
        ));
    }
    if profile.resolution.width == 0
        || profile.resolution.height == 0
        || profile.resolution.refresh_hz == 0
    {
        return Err(proto_err(
            ErrorCode::InvalidLocalArgument,
            ErrorAction::RejectLocalArgument,
            "stream profile has a zero display dimension",
        ));
    }
    let mut bytes = Vec::with_capacity(9);
    bytes.push(K_PROFILE_ENCODING_VERSION);
    bytes.push(profile.encoder as u8);
    bytes.push(profile.pixel_format as u8);
    bytes.extend_from_slice(&profile.resolution.width.to_le_bytes());
    bytes.extend_from_slice(&profile.resolution.height.to_le_bytes());
    bytes.extend_from_slice(&profile.resolution.refresh_hz.to_le_bytes());
    Ok(bytes)
}

pub fn decode_stream_profile(bytes: &[u8]) -> ProtocolResult<StreamProfile> {
    if bytes.len() != 9 || bytes[0] != K_PROFILE_ENCODING_VERSION {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "stream profile body has an unsupported encoding",
        ));
    }
    let Some(encoder) = VideoEncoder::from_u8(bytes[1]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "stream profile contains an invalid value",
        ));
    };
    let Some(pixel_format) = PixelFormat::from_u8(bytes[2]) else {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "stream profile contains an invalid value",
        ));
    };
    let profile = StreamProfile {
        encoder,
        pixel_format,
        resolution: DisplayResolution {
            width: read_u16_le(bytes, 3),
            height: read_u16_le(bytes, 5),
            refresh_hz: read_u16_le(bytes, 7),
        },
    };
    if !is_stream_profile_compatible(&profile)
        || profile.resolution.width == 0
        || profile.resolution.height == 0
        || profile.resolution.refresh_hz == 0
    {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "stream profile contains an invalid value",
        ));
    }
    Ok(profile)
}

pub fn encode_stream_prepare_body(
    profile: &StreamProfile,
    host_capabilities: Option<&HostCapabilities>,
) -> ProtocolResult<Vec<u8>> {
    let mut base = encode_stream_profile(profile)?;
    if let Some(caps) = host_capabilities {
        base.reserve(4);
        base.push(caps.host_os as u8);
        base.push(caps.trackpad_backend as u8);
        base.extend_from_slice(&caps.input_capabilities.to_le_bytes());
    }
    Ok(base)
}

pub fn decode_stream_prepare_body(bytes: &[u8]) -> ProtocolResult<DecodedStreamPrepare> {
    if bytes.len() != 9 && bytes.len() != 13 {
        return Err(proto_err(
            ErrorCode::InvalidControlPayload,
            ErrorAction::DiscardMessage,
            "stream prepare body has an unexpected size",
        ));
    }
    let profile = decode_stream_profile(&bytes[..9])?;
    let host_capabilities = if bytes.len() == 13 {
        Some(HostCapabilities {
            host_os: HostOs::from_u8(bytes[9]),
            trackpad_backend: TrackpadBackend::from_u8(bytes[10]),
            input_capabilities: read_u16_le(bytes, 11),
        })
    } else {
        None
    };
    Ok(DecodedStreamPrepare {
        profile,
        host_capabilities,
    })
}
