//! Multi-threaded mobile session runtime unifying Android (`client_engine.cpp`)
//! and HarmonyOS (`device_engine.cpp`) on top of [`crate::MobileEngine`],
//! [`crate::FdByteIo`], [`crate::runtime_touch`], and [`crate::runtime_diag`].

use std::collections::VecDeque;
#[cfg(unix)]
use std::ffi::c_short;
use std::ffi::{c_int, c_void};
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, AtomicU8, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use deskmate_protocol::io::{ByteIo, MonotonicClock};
use deskmate_protocol::lan_transport::EncryptedByteIo;
use deskmate_protocol::protocol::{
    decode_refresh_hz, AudioFrame, ClientPlatform, ColorProfileMode, DisplayResolution,
    DynamicRangeMode, InputEvent, InputKind, MicControlCommand, PenInputEvent, PenPhase,
    PixelFormat, StreamQualityPreset, VideoEncoder, WorkMode, K_CLIPBOARD_MAX_UTF8_BYTES,
    K_MAX_CAPABILITY_ITEMS, K_MAX_TEXT_INPUT_BYTES, K_MIC_CONTROL_FLAG_PERMISSION_DENIED,
};
use deskmate_protocol::session::{DeviceSessionConfig, SessionCommandStatus, SessionState};
use deskmate_transport::input_frames::TouchSample;
use deskmate_transport::lan_socket::TcpByteIo;
use deskmate_transport::performance_diagnostics::RecoveryRequestSource;

use crate::engine::MobileEngine;
use crate::engine_state::{ClipboardCallback, TransportKind};
use crate::media::{AudioOutputBackend, VideoDecoderBackend, VideoProgress};
use crate::mic_abi::{MicState, NativeMicCapturer};
use crate::mic_lifecycle::PcmCallback;
use crate::mic_pcm_ring::MicPcmRing;
use crate::reconnect_policy::evaluate_session_rebuild;
use crate::runtime_diag::{
    serialize_unified_snapshot_json, MobilePerformanceDiagnostics, RuntimeSnapshotFields,
};
use crate::runtime_lan::TransportLanConnector;
use crate::runtime_touch::DisplayTouchController;

#[cfg(unix)]
use crate::fd_byte_io::{poll_fds, FdByteIo, PollFd, POLLERR, POLLHUP, POLLIN, POLLNVAL};
#[cfg(unix)]
use std::os::fd::{AsRawFd, OwnedFd};

const MAX_CLIPBOARD_INBOUND_QUEUE: usize = 16;
const SURFACE_DETACH_WAIT_MS: u64 = 150;
#[cfg(unix)]
const IDLE_POLL_TIMEOUT_MS: c_int = 15;
const LAN_IDLE_SLEEP_MS: u64 = 5;

/// Clipboard submission status matching both Android and HarmonyOS integer codes.
#[repr(i32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum ClipboardSendResult {
    Queued = 0,
    TooLarge = 1,
    #[default]
    NotNegotiated = 2,
    EmptyPayload = 3,
    InvalidUtf8 = 4,
}

/// Process-local monotonic clock backed by [`std::time::Instant`].
#[derive(Clone, Debug)]
pub struct SystemMonotonicClock {
    origin: Arc<Instant>,
}

impl Default for SystemMonotonicClock {
    fn default() -> Self {
        Self::new()
    }
}

impl SystemMonotonicClock {
    #[must_use]
    pub fn new() -> Self {
        Self {
            origin: Arc::new(Instant::now()),
        }
    }

    #[must_use]
    pub fn now_ns_val(&self) -> u64 {
        self.origin.elapsed().as_nanos().min(u128::from(u64::MAX)) as u64
    }
}

impl MonotonicClock for SystemMonotonicClock {
    fn now_ns(&self) -> u64 {
        self.now_ns_val()
    }
}

fn unix_now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map_or(0, |d| d.as_millis().min(u128::from(u64::MAX)) as u64)
}

/// Default no-op microphone capturer for hosts/tests without native audio capture.
#[derive(Default)]
pub struct NoopMicCapturer {
    state: MicState,
}

impl NativeMicCapturer for NoopMicCapturer {
    fn open_mic(
        &mut self,
        sample_rate_hz: u32,
        channels: u8,
        aec_ns_enabled: bool,
        _callback: PcmCallback,
    ) -> bool {
        self.state = MicState {
            sample_rate_hz,
            channels,
            open: true,
            aec_ns_enabled,
            muted: false,
            needs_reopen: false,
            rms_level: 0.0,
        };
        true
    }

    fn close_mic(&mut self) {
        self.state.open = false;
    }

    fn set_muted(&self, _muted: bool) {}

    fn state(&self) -> MicState {
        self.state
    }
}

/// Options passed to [`MobileSessionRuntime::start_lan`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LanConnectOptions {
    pub host_ip: String,
    pub tcp_port: u16,
    pub pin: String,
    pub qr_uri: String,
    pub expected_fingerprint: String,
    pub trust_store_path: String,
    pub device_name: String,
    pub fec_mode: u8,
    pub prefer_udp_video: bool,
    pub allow_preempt_usb: bool,
    pub target_is_usb_ip_hint: bool,
}

impl Default for LanConnectOptions {
    fn default() -> Self {
        Self {
            host_ip: String::new(),
            tcp_port: deskmate_protocol::lan_policy::K_DEFAULT_LAN_CONTROL_PORT,
            pin: String::new(),
            qr_uri: String::new(),
            expected_fingerprint: String::new(),
            trust_store_path: String::new(),
            device_name: String::new(),
            fec_mode: 0,
            prefer_udp_video: true,
            allow_preempt_usb: false,
            target_is_usb_ip_hint: false,
        }
    }
}

/// Snapshot of live LAN transport statistics reported by a [`LanTransportSession`].
#[derive(Debug, Clone, PartialEq)]
pub struct LanLinkStats {
    pub is_usb_ip: bool,
    pub ip: String,
    pub host_name: String,
    pub fingerprint: String,
    pub rtt_ms: f64,
    pub loss_pct: f64,
    pub fec_recovered: u64,
    pub unrecoverable: u64,
    pub bitrate_kbps: u32,
    pub udp_active: bool,
    pub udp_bytes_received: u64,
    pub udp_data_bytes_received: u64,
    pub udp_fec_bytes_received: u64,
    pub udp_datagrams_received: u64,
    pub udp_datagrams_accepted: u64,
    pub tcp_bytes_received: u64,
    pub tcp_bytes_sent: u64,
    pub tcp_video_bytes_received: u64,
    pub tcp_fallback_frames: u64,
    pub tcp_video_frames: u64,
    pub error: String,
}

impl Default for LanLinkStats {
    fn default() -> Self {
        Self {
            is_usb_ip: false,
            ip: String::new(),
            host_name: String::new(),
            fingerprint: String::new(),
            rtt_ms: -1.0,
            loss_pct: 0.0,
            fec_recovered: 0,
            unrecoverable: 0,
            bitrate_kbps: 0,
            udp_active: false,
            udp_bytes_received: 0,
            udp_data_bytes_received: 0,
            udp_fec_bytes_received: 0,
            udp_datagrams_received: 0,
            udp_datagrams_accepted: 0,
            tcp_bytes_received: 0,
            tcp_bytes_sent: 0,
            tcp_video_bytes_received: 0,
            tcp_fallback_frames: 0,
            tcp_video_frames: 0,
            error: String::new(),
        }
    }
}

/// Reassembled LAN video frame handed from [`LanTransportSession`] to the runtime.
#[derive(Debug, Clone)]
pub struct ReceivedLanVideoFrame {
    pub video_stream_id: u32,
    pub pts_us: i64,
    pub keyframe: bool,
    pub payload: Vec<u8>,
}

pub type LanMobileEngine = MobileEngine<
    EncryptedByteIo<TcpByteIo>,
    SystemMonotonicClock,
    Box<dyn VideoDecoderBackend + Send>,
    Box<dyn AudioOutputBackend + Send>,
>;

pub struct LanRuntimeMedia {
    pub config: DeviceSessionConfig,
    pub clock: SystemMonotonicClock,
    pub decoder: Box<dyn VideoDecoderBackend + Send>,
    pub audio: Box<dyn AudioOutputBackend + Send>,
    pub wake_fn: Option<Arc<dyn Fn() + Send + Sync>>,
}

/// Active LAN session abstraction allowing Wave 2 to plug in `LanClientService`
/// without modifying the runtime core loop.
// Constructed and owned entirely by the LAN worker. Only its interrupt signal
// crosses threads, so the session can also hold thread-local transport callbacks.
pub trait LanTransportSession: 'static {
    /// Drives one I/O tick. Returns `false` when the connection ended cleanly or fatally.
    fn pump(&mut self) -> bool;
    /// Non-blocking interrupt invoked by `request_stop()` / `stop_lan()`.
    fn interrupt(&self);
    /// Returns current transport statistics.
    fn stats(&self) -> LanLinkStats;
    fn mobile_engine(&mut self) -> Option<&mut LanMobileEngine> {
        None
    }
    /// Returns `true` when the session is actively streaming.
    fn is_streaming(&self) -> bool {
        true
    }
    /// Returns the underlying TCP socket fd on Unix so the worker can poll it directly.
    #[cfg(unix)]
    fn tcp_poll_fd(&self) -> Option<c_int> {
        None
    }
    /// Returns `true` when encrypted outbound TCP bytes are waiting to flush.
    fn has_pending_tx(&self) -> bool {
        false
    }
    /// Drains any reassembled video frames.
    fn take_video_frames(&mut self) -> Vec<ReceivedLanVideoFrame> {
        Vec::new()
    }
    /// Drains any received downlink audio frames.
    fn take_audio_frames(&mut self) -> Vec<AudioFrame> {
        Vec::new()
    }
    /// Drains any received inbound clipboard texts.
    fn take_clipboard_texts(&mut self) -> Vec<String> {
        Vec::new()
    }
    fn send_input(&mut self, _event: &InputEvent) -> bool {
        false
    }
    fn send_pen_input(&mut self, _event: &PenInputEvent) -> bool {
        false
    }
    fn send_text_input(&mut self, _utf8: &str) -> bool {
        false
    }
    fn send_clipboard_text(&mut self, _utf8: &str) -> bool {
        false
    }
    fn request_idr(&mut self) -> bool {
        false
    }
    fn set_work_mode(&mut self, _mode: WorkMode) -> bool {
        false
    }
    fn set_stream_quality(&mut self, _preset: StreamQualityPreset, _max_bitrate_mbps: u16) -> bool {
        false
    }
    fn set_color_profile(&mut self, _mode: ColorProfileMode, _dr: DynamicRangeMode) -> bool {
        false
    }
}

/// Pluggable connector factory for LAN sessions (Wave 2 plugs in `LanClientService`).
pub trait LanTransportConnector: Send + Sync + 'static {
    fn connect(
        &self,
        options: &LanConnectOptions,
        cancel: &AtomicBool,
        media: LanRuntimeMedia,
    ) -> Result<Box<dyn LanTransportSession>, String>;
}

// --- Wake signal (eventfd on Linux/Android/OHOS, pipe on macOS/BSD, condvar fallback) ---

#[cfg(unix)]
mod wake_impl {
    use std::ffi::{c_int, c_void};

    #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
    const F_SETFD: c_int = 2;
    #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
    const F_GETFL: c_int = 3;
    #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
    const F_SETFL: c_int = 4;
    #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
    const FD_CLOEXEC: c_int = 1;
    #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
    const O_NONBLOCK: c_int = 0x0004;
    #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
    const EFD_NONBLOCK: c_int = 0o0004000;
    #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
    const EFD_CLOEXEC: c_int = 0o2000000;

    extern "C" {
        fn read(fd: c_int, buf: *mut c_void, count: usize) -> isize;
        fn write(fd: c_int, buf: *const c_void, count: usize) -> isize;
        #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
        fn pipe(fds: *mut c_int) -> c_int;
        #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
        fn fcntl(fd: c_int, cmd: c_int, ...) -> c_int;
        fn close(fd: c_int) -> c_int;
        #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
        fn eventfd(initval: std::ffi::c_uint, flags: c_int) -> c_int;
    }

    pub struct WakeSignal {
        read_fd: c_int,
        write_fd: c_int,
    }

    impl WakeSignal {
        pub fn new() -> Self {
            #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
            {
                let fd = unsafe { eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC) };
                Self {
                    read_fd: fd,
                    write_fd: -1,
                }
            }
            #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
            {
                let mut fds = [-1 as c_int; 2];
                if unsafe { pipe(fds.as_mut_ptr()) } == 0 {
                    for &fd in &fds {
                        unsafe {
                            let flags = fcntl(fd, F_GETFL, 0 as c_int);
                            if flags >= 0 {
                                let _ = fcntl(fd, F_SETFL, flags | O_NONBLOCK);
                            }
                            let _ = fcntl(fd, F_SETFD, FD_CLOEXEC);
                        }
                    }
                    Self {
                        read_fd: fds[0],
                        write_fd: fds[1],
                    }
                } else {
                    Self {
                        read_fd: -1,
                        write_fd: -1,
                    }
                }
            }
        }

        pub fn signal(&self) {
            let target = if self.write_fd >= 0 {
                self.write_fd
            } else {
                self.read_fd
            };
            if target >= 0 {
                let val: u64 = 1;
                let bytes = val.to_ne_bytes();
                unsafe {
                    let _ = write(target, bytes.as_ptr().cast::<c_void>(), bytes.len());
                }
            }
        }

        pub fn drain(&self) {
            if self.read_fd < 0 {
                return;
            }
            let mut buf = [0u8; 64];
            while unsafe { read(self.read_fd, buf.as_mut_ptr().cast::<c_void>(), buf.len()) } > 0 {}
        }

        pub fn poll_fd(&self) -> c_int {
            self.read_fd
        }
    }

    impl Drop for WakeSignal {
        fn drop(&mut self) {
            if self.read_fd >= 0 {
                unsafe {
                    let _ = close(self.read_fd);
                }
            }
            if self.write_fd >= 0 {
                unsafe {
                    let _ = close(self.write_fd);
                }
            }
        }
    }
}

#[cfg(not(unix))]
mod wake_impl {
    use std::ffi::c_int;
    pub struct WakeSignal;
    impl WakeSignal {
        pub fn new() -> Self {
            Self
        }
        pub fn signal(&self) {}
        pub fn drain(&self) {}
        pub fn poll_fd(&self) -> c_int {
            -1
        }
    }
}

use wake_impl::WakeSignal;

enum RuntimeCommand {
    SetSurface(RuntimeSurface),
    SetAudioPlaybackEnabled(bool),
    SetWorkMode(WorkMode),
    SetStreamQuality(StreamQualityPreset, u16),
    SetColorProfile(ColorProfileMode),
    SetDynamicRangeMode(DynamicRangeMode),
    SetPreferredCodec(String),
    SetPreferredResolution(u32, u32),
    SetPreferredRefreshHz(u32),
    SetClientHdrCapabilities {
        supports_hevc_main10: bool,
        supports_hdr10_display: bool,
        hevc_hw_codec_name: String,
    },
    SetClientHevc444Support(bool),
    SetBackground(bool),
    SetViewport(u32, u32),
    SetTouchEnabled(bool),
    SendInput(InputEvent),
    SendPenInput(PenInputEvent),
    SendTextInput(String),
    TouchBarSubscribe {
        feature_mask: u16,
        flags: u8,
        spectrum_hz: u8,
        spectrum_bands: u8,
    },
    TouchBarAction {
        action_kind: u8,
        param_i32: i32,
        payload: String,
    },
    SendClipboardText(String),
    SetMicCaptureGate {
        active: bool,
        session_gen: u64,
        request_gen: u64,
    },
    RequestMicHotStandby(bool),
    SetMicMuted(bool),
    SendUplinkMicPcm {
        pcm: Vec<u8>,
        sample_rate_hz: u32,
        channels: u8,
        flags: u16,
    },
    SendMicControl {
        command: u8,
        flags: u8,
        sample_rate_hz: u32,
        channels: u8,
    },
    ReportMicPermissionDenied,
    RequestIdr,
}

#[derive(Debug, Clone)]
struct MirroredPreferences {
    work_mode: WorkMode,
    stream_quality_preset: StreamQualityPreset,
    max_bitrate_mbps: u16,
    color_profile_mode: ColorProfileMode,
    dynamic_range_mode: DynamicRangeMode,
    preferred_codec: String,
    preferred_width: u32,
    preferred_height: u32,
    preferred_refresh_hz: u32,
    audio_enabled: bool,
    background: bool,
    client_supports_hevc_main10: bool,
    client_supports_hdr10_display: bool,
    client_supports_hevc_444: bool,
    hevc_hw_codec_name: String,
    viewport_width: u32,
    viewport_height: u32,
}

impl Default for MirroredPreferences {
    fn default() -> Self {
        Self {
            work_mode: WorkMode::ExtendedDisplay,
            stream_quality_preset: StreamQualityPreset::Standard,
            max_bitrate_mbps: 0,
            color_profile_mode: ColorProfileMode::Auto,
            dynamic_range_mode: DynamicRangeMode::SDR_8_BIT,
            preferred_codec: "auto".to_owned(),
            preferred_width: 0,
            preferred_height: 0,
            preferred_refresh_hz: 0,
            audio_enabled: true,
            background: false,
            client_supports_hevc_main10: false,
            client_supports_hdr10_display: false,
            client_supports_hevc_444: false,
            hevc_hw_codec_name: String::new(),
            viewport_width: 0,
            viewport_height: 0,
        }
    }
}

struct SharedVideoDecoder<V>(Arc<Mutex<V>>);

impl<V: VideoDecoderBackend> VideoDecoderBackend for SharedVideoDecoder<V> {
    unsafe fn open(
        &mut self,
        config: &crate::media::VideoDecoderConfig,
        native_window: *mut c_void,
    ) -> Result<(), String> {
        let mut guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        unsafe { guard.open(config, native_window) }
    }

    unsafe fn set_surface(&mut self, native_window: *mut c_void) -> Result<(), String> {
        let mut guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        unsafe { guard.set_surface(native_window) }
    }

    fn push(&mut self, access_unit: &[u8], pts_us: i64, keyframe: bool) -> bool {
        let mut guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        guard.push(access_unit, pts_us, keyframe)
    }

    fn pump(&mut self) {
        let mut guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        guard.pump();
    }

    fn flush(&mut self) -> Result<(), String> {
        let mut guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        guard.flush()
    }

    fn close(&mut self) {
        let mut guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        guard.close();
    }

    fn consume_keyframe_request(&mut self) -> bool {
        let mut guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        guard.consume_keyframe_request()
    }

    fn progress(&self) -> Option<VideoProgress> {
        self.0.lock().unwrap_or_else(|e| e.into_inner()).progress()
    }

    fn is_open(&self) -> bool {
        let guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        guard.is_open()
    }
}

struct SharedAudioOutput<A>(Arc<Mutex<A>>);

impl<A: AudioOutputBackend> AudioOutputBackend for SharedAudioOutput<A> {
    fn open(&mut self, sample_rate_hz: u32, channels: u8) -> bool {
        let mut guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        guard.open(sample_rate_hz, channels)
    }

    fn push(&mut self, pcm_data: &[u8]) {
        let mut guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        guard.push(pcm_data);
    }

    fn reset_buffer(&mut self) {
        let mut guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        guard.reset_buffer();
    }

    fn close(&mut self) {
        let mut guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        guard.close();
    }

    fn set_lan_mode(&mut self, lan: bool) {
        self.0
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .set_lan_mode(lan);
    }

    fn diagnostics(&self) -> Option<crate::audio_abi::AudioSnapshot> {
        self.0
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .diagnostics()
    }

    fn is_open(&self) -> bool {
        let guard = self.0.lock().unwrap_or_else(|e| e.into_inner());
        guard.is_open()
    }
}

struct RuntimeBackends<V, A> {
    decoder: Arc<Mutex<V>>,
    audio: Arc<Mutex<A>>,
}

struct NativeMicState<M> {
    capturer: M,
    ring: Arc<MicPcmRing>,
    running: AtomicBool,
    local_muted: Arc<AtomicBool>,
    aec_enabled: AtomicBool,
    sample_rate_hz: AtomicU32,
    channels: AtomicU8,
    rms_bits: Arc<AtomicU32>,
}

impl<M: NativeMicCapturer> NativeMicState<M> {
    fn new(capturer: M) -> Self {
        Self {
            capturer,
            ring: Arc::new(MicPcmRing::new()),
            running: AtomicBool::new(false),
            local_muted: Arc::new(AtomicBool::new(true)),
            aec_enabled: AtomicBool::new(true),
            sample_rate_hz: AtomicU32::new(48_000),
            channels: AtomicU8::new(1),
            rms_bits: Arc::new(AtomicU32::new(0.0f32.to_bits())),
        }
    }

    fn set_rms(&self, rms: f32) {
        let val = if rms.is_finite() {
            rms.clamp(0.0, 1.0)
        } else {
            0.0
        };
        self.rms_bits.store(val.to_bits(), Ordering::Release);
    }

    fn rms(&self) -> f32 {
        f32::from_bits(self.rms_bits.load(Ordering::Acquire))
    }
}

fn compute_pcm16_rms(pcm: &[u8]) -> f32 {
    if pcm.len() < 2 {
        return 0.0;
    }
    let samples = pcm.len() / 2;
    let mut sum_sq = 0.0f64;
    for chunk in pcm.as_chunks::<2>().0 {
        let s = f64::from(i16::from_le_bytes(*chunk)) / 32768.0;
        sum_sq += s * s;
    }
    (sum_sq / samples as f64).sqrt().clamp(0.0, 1.0) as f32
}

struct RuntimeShared<V, A, M> {
    clock: SystemMonotonicClock,
    wake: WakeSignal,
    running: AtomicBool,
    lan_running: AtomicBool,
    stop_requested: AtomicBool,
    lan_stop_requested: AtomicBool,
    reconnect_requested: AtomicBool,
    surface_generation: AtomicU32,
    surface_window: Mutex<RuntimeSurface>,
    surface_ack_mutex: Mutex<u64>,
    surface_ack_cv: Condvar,
    commands: Mutex<VecDeque<RuntimeCommand>>,
    prefs: Mutex<MirroredPreferences>,
    touch: Mutex<DisplayTouchController>,
    snapshot: Mutex<RuntimeSnapshotFields>,
    diag: Mutex<MobilePerformanceDiagnostics>,
    touchbar_json: Mutex<String>,
    clipboard_cb: Mutex<Option<ClipboardCallback>>,
    clipboard_inbound: Mutex<VecDeque<String>>,
    lan_connector: Mutex<Option<Arc<dyn LanTransportConnector>>>,
    active_lan: Mutex<Option<Arc<dyn LanInterruptHandle>>>,
    backends: Mutex<RuntimeBackends<V, A>>,
    mic: Mutex<NativeMicState<M>>,
    sessions_started: AtomicU64,
    worker_exits: AtomicU64,
}

trait LanInterruptHandle: Send + Sync {
    fn interrupt(&self);
}

struct ActiveLanInterrupt(Arc<AtomicBool>);

#[derive(Clone, Default)]
struct RuntimeSurface {
    address: usize,
    // Keep a platform reference through queued updates and the current attachment.
    owner: Option<Arc<dyn Send + Sync>>,
}

impl LanInterruptHandle for ActiveLanInterrupt {
    fn interrupt(&self) {
        self.0.store(true, Ordering::Release);
    }
}

impl<V, A, M> RuntimeShared<V, A, M>
where
    M: NativeMicCapturer,
{
    fn enqueue_command(&self, cmd: RuntimeCommand) {
        {
            let mut q = self.commands.lock().unwrap_or_else(|e| e.into_inner());
            q.push_back(cmd);
        }
        self.wake.signal();
    }

    fn push_inbound_clipboard(&self, text: &str) {
        if text.is_empty() {
            return;
        }
        {
            let mut q = self
                .clipboard_inbound
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            if q.len() >= MAX_CLIPBOARD_INBOUND_QUEUE {
                let _ = q.pop_front();
            }
            q.push_back(text.to_owned());
        }
        let cb = self
            .clipboard_cb
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone();
        if let Some(callback) = cb {
            callback(text);
        }
    }

    fn sync_touch_events(&self, events: Vec<InputEvent>) -> bool {
        if events.is_empty() {
            return false;
        }
        {
            let mut q = self.commands.lock().unwrap_or_else(|e| e.into_inner());
            for ev in events {
                q.push_back(RuntimeCommand::SendInput(ev));
            }
        }
        self.wake.signal();
        true
    }
}

/// Complete multi-threaded mobile session runtime for Android and HarmonyOS.
pub struct MobileSessionRuntime<V, A, M = NoopMicCapturer>
where
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    shared: Arc<RuntimeShared<V, A, M>>,
    worker: Option<JoinHandle<()>>,
    lan_worker: Option<JoinHandle<()>>,
}

impl<V, A, M> MobileSessionRuntime<V, A, M>
where
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    #[must_use]
    pub fn new(decoder: V, audio: A, mic_capturer: M) -> Self {
        let clock = SystemMonotonicClock::new();
        Self {
            shared: Arc::new(RuntimeShared {
                clock,
                wake: WakeSignal::new(),
                running: AtomicBool::new(false),
                lan_running: AtomicBool::new(false),
                stop_requested: AtomicBool::new(false),
                lan_stop_requested: AtomicBool::new(false),
                reconnect_requested: AtomicBool::new(false),
                surface_generation: AtomicU32::new(0),
                surface_window: Mutex::new(RuntimeSurface::default()),
                surface_ack_mutex: Mutex::new(0),
                surface_ack_cv: Condvar::new(),
                commands: Mutex::new(VecDeque::new()),
                prefs: Mutex::new(MirroredPreferences::default()),
                touch: Mutex::new(DisplayTouchController::new()),
                snapshot: Mutex::new(RuntimeSnapshotFields::default()),
                diag: Mutex::new(MobilePerformanceDiagnostics::default()),
                touchbar_json: Mutex::new("{}".to_owned()),
                clipboard_cb: Mutex::new(None),
                clipboard_inbound: Mutex::new(VecDeque::new()),
                lan_connector: Mutex::new(Some(Arc::new(TransportLanConnector::new()))),
                active_lan: Mutex::new(None),
                backends: Mutex::new(RuntimeBackends {
                    decoder: Arc::new(Mutex::new(decoder)),
                    audio: Arc::new(Mutex::new(audio)),
                }),
                mic: Mutex::new(NativeMicState::new(mic_capturer)),
                sessions_started: AtomicU64::new(0),
                worker_exits: AtomicU64::new(0),
            }),
            worker: None,
            lan_worker: None,
        }
    }

    pub fn set_lan_connector(&self, connector: Option<Arc<dyn LanTransportConnector>>) {
        *self
            .shared
            .lan_connector
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = connector;
    }

    // --- USB AOA fd session lifecycle ---

    #[cfg(unix)]
    pub fn start_usb(&mut self, fd: c_int, config: DeviceSessionConfig) -> Result<(), String> {
        self.start_usb_impl(fd, None, config)
    }

    #[cfg(unix)]
    pub fn start_usb_owned(
        &mut self,
        fd: OwnedFd,
        config: DeviceSessionConfig,
    ) -> Result<(), String> {
        self.start_usb_impl(fd.as_raw_fd(), Some(fd), config)
    }

    #[cfg(unix)]
    fn start_usb_impl(
        &mut self,
        fd: c_int,
        owner: Option<OwnedFd>,
        config: DeviceSessionConfig,
    ) -> Result<(), String> {
        if fd < 0 {
            return Err("invalid accessory fd".to_owned());
        }
        if self.shared.running.load(Ordering::Acquire) {
            return Err("session already running".to_owned());
        }
        // Join any completed previous worker thread.
        if let Some(handle) = self.worker.take() {
            let _ = handle.join();
        }
        self.stop_lan();

        self.shared.stop_requested.store(false, Ordering::Release);
        self.shared
            .reconnect_requested
            .store(false, Ordering::Release);
        self.shared.running.store(true, Ordering::Release);
        let sessions = self
            .shared
            .sessions_started
            .fetch_add(1, Ordering::AcqRel)
            .wrapping_add(1);
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.state = "starting".to_owned();
            snap.transport = TransportKind::Usb.as_str().to_owned();
            snap.sessions_started = sessions;
            snap.error.clear();
        }

        let shared = Arc::clone(&self.shared);
        let join = thread::Builder::new()
            .name("dm-mobile-usb".to_owned())
            .spawn(move || {
                usb_worker_main(shared, fd, config);
                drop(owner);
            })
            .map_err(|e| {
                self.shared.running.store(false, Ordering::Release);
                format!("failed to spawn USB worker thread: {e}")
            })?;
        self.worker = Some(join);
        Ok(())
    }

    // --- Pluggable LAN session lifecycle ---

    pub fn start_lan(&mut self, options: LanConnectOptions) -> Result<(), String> {
        let config = self.build_session_config(crate::runtime_abi::RuntimeDeviceConfigC {
            client_platform: default_mobile_client_platform() as u8,
            supports_hevc: true,
            supports_clipboard_sync: true,
            supports_readiness_feedback: true,
            ..Default::default()
        });
        self.start_lan_with_config(options, config)
    }

    pub fn start_lan_with_config(
        &mut self,
        options: LanConnectOptions,
        config: DeviceSessionConfig,
    ) -> Result<(), String> {
        let connector = self
            .shared
            .lan_connector
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone()
            .ok_or_else(|| "no LAN transport connector registered".to_owned())?;

        if self.shared.running.load(Ordering::Acquire) {
            if !options.allow_preempt_usb
                && !options.target_is_usb_ip_hint
                && self.is_usb_streaming()
            {
                return Err("USB session is active".to_owned());
            }
            self.stop();
        }
        self.stop_lan();

        self.shared
            .lan_stop_requested
            .store(false, Ordering::Release);
        self.shared
            .reconnect_requested
            .store(false, Ordering::Release);
        self.shared.lan_running.store(true, Ordering::Release);
        let sessions = self
            .shared
            .sessions_started
            .fetch_add(1, Ordering::AcqRel)
            .wrapping_add(1);
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.state = "connecting".to_owned();
            snap.transport = "lan_connecting".to_owned();
            snap.lan_is_usb_ip = options.target_is_usb_ip_hint;
            snap.lan_ip = options.host_ip.clone();
            snap.lan_error.clear();
            snap.sessions_started = sessions;
        }

        let cancel = Arc::new(AtomicBool::new(false));
        *self
            .shared
            .active_lan
            .lock()
            .unwrap_or_else(|e| e.into_inner()) =
            Some(Arc::new(ActiveLanInterrupt(Arc::clone(&cancel))));
        let shared = Arc::clone(&self.shared);
        let join = thread::Builder::new()
            .name("dm-mobile-lan".to_owned())
            .spawn(move || lan_worker_main(shared, connector, options, config, cancel))
            .map_err(|e| {
                self.shared.lan_running.store(false, Ordering::Release);
                format!("failed to spawn LAN worker thread: {e}")
            })?;
        self.lan_worker = Some(join);
        Ok(())
    }

    pub fn stop_lan(&mut self) {
        self.shared
            .lan_stop_requested
            .store(true, Ordering::Release);
        if let Some(interrupt) = self
            .shared
            .active_lan
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .as_ref()
            .cloned()
        {
            interrupt.interrupt();
        }
        self.shared.wake.signal();
        if let Some(handle) = self.lan_worker.take() {
            let _ = handle.join();
        }
        self.shared.lan_running.store(false, Ordering::Release);
        *self
            .shared
            .active_lan
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = None;
    }

    pub fn reconnect_session(&self) -> bool {
        if !self.is_running() {
            return false;
        }
        self.shared
            .reconnect_requested
            .store(true, Ordering::Release);
        {
            let mut diag = self.shared.diag.lock().unwrap_or_else(|e| e.into_inner());
            diag.note_reconnect_attempt("manual", self.shared.clock.now_ns_val());
        }
        self.shared.wake.signal();
        true
    }

    pub fn request_stop(&self) {
        self.shared.stop_requested.store(true, Ordering::Release);
        self.shared
            .lan_stop_requested
            .store(true, Ordering::Release);
        if let Some(interrupt) = self
            .shared
            .active_lan
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .as_ref()
            .cloned()
        {
            interrupt.interrupt();
        }
        self.shared.wake.signal();
    }

    pub fn stop(&mut self) {
        self.request_stop();
        if let Some(handle) = self.worker.take() {
            let _ = handle.join();
        }
        if let Some(handle) = self.lan_worker.take() {
            let _ = handle.join();
        }
        self.shared.running.store(false, Ordering::Release);
        self.shared.lan_running.store(false, Ordering::Release);
        *self
            .shared
            .active_lan
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = None;
        self.stop_native_mic();
        let mut snap = self
            .shared
            .snapshot
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        snap.transport = TransportKind::None.as_str().to_owned();
        snap.lan_is_usb_ip = false;
        if snap.state != "idle" {
            snap.state = "idle".to_owned();
        }
    }

    #[must_use]
    pub fn is_running(&self) -> bool {
        self.shared.running.load(Ordering::Acquire)
            || self.shared.lan_running.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn is_usb_running(&self) -> bool {
        self.shared.running.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn is_usb_streaming(&self) -> bool {
        self.is_usb_running()
            && matches!(
                self.shared
                    .snapshot
                    .lock()
                    .unwrap_or_else(|e| e.into_inner())
                    .state
                    .as_str(),
                "streaming" | "paused" | "reconfiguring" | "awaiting_first_idr"
            )
    }

    #[must_use]
    pub fn is_lan_running(&self) -> bool {
        self.shared.lan_running.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn lan_is_usb_ip(&self) -> bool {
        self.shared
            .snapshot
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .lan_is_usb_ip
    }

    // --- Display & Stream Preferences ---

    /// # Safety
    /// A non-null `window` must remain valid until detached via `set_surface(null)` or `stop()`.
    pub unsafe fn set_surface(&self, window: *mut c_void) {
        unsafe { self.set_surface_owned(window, None) };
    }

    /// # Safety
    /// The owner must keep the associated window valid while references to it exist.
    /// When no owner is supplied, the caller remains responsible for its lifetime.
    pub unsafe fn set_surface_owned(
        &self,
        window: *mut c_void,
        owner: Option<Arc<dyn Send + Sync>>,
    ) {
        let addr = window as usize;
        let surface = RuntimeSurface {
            address: addr,
            owner,
        };
        let prev = {
            let mut slot = self
                .shared
                .surface_window
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            let prev = slot.address;
            *slot = surface.clone();
            prev
        };
        if addr != 0 && addr != prev {
            let gen = self
                .shared
                .surface_generation
                .fetch_add(1, Ordering::AcqRel)
                .wrapping_add(1);
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.surface = "attached".to_owned();
            snap.surface_generation = gen;
        } else if addr == 0 {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.surface = "none".to_owned();
        }

        let target_ack = if addr == 0 && self.is_running() {
            let ack = self
                .shared
                .surface_ack_mutex
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            Some(*ack + 1)
        } else {
            None
        };

        self.shared
            .enqueue_command(RuntimeCommand::SetSurface(surface));

        if let Some(target) = target_ack {
            let guard = self
                .shared
                .surface_ack_mutex
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            let deadline = Instant::now() + Duration::from_millis(SURFACE_DETACH_WAIT_MS);
            let mut cur = guard;
            while *cur < target && self.is_running() {
                let rem = deadline.saturating_duration_since(Instant::now());
                if rem.is_zero() {
                    break;
                }
                let (next, _) = self
                    .shared
                    .surface_ack_cv
                    .wait_timeout(cur, rem)
                    .unwrap_or_else(|e| e.into_inner());
                cur = next;
            }
        }
    }

    pub fn set_viewport(&self, width: u32, height: u32) {
        {
            let mut touch = self.shared.touch.lock().unwrap_or_else(|e| e.into_inner());
            touch.set_viewport(width, height);
        }
        {
            let mut prefs = self.shared.prefs.lock().unwrap_or_else(|e| e.into_inner());
            prefs.viewport_width = width;
            prefs.viewport_height = height;
        }
        self.shared
            .enqueue_command(RuntimeCommand::SetViewport(width, height));
    }

    pub fn set_display_metrics(&self, width: u32, height: u32, density: f32, refresh_hz: u32) {
        let mut touch = self.shared.touch.lock().unwrap_or_else(|e| e.into_inner());
        touch.set_display_metrics(width, height, density, refresh_hz);
        let mut snap = self
            .shared
            .snapshot
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        snap.display_resolution = format!("{}x{}", touch.display_width(), touch.display_height());
        snap.display_refresh_hz = touch.display_refresh_hz();
    }

    /// Builds a session config matching legacy Android / HarmonyOS capability
    /// assembly on top of mirrored runtime preferences and display metrics:
    /// preferred codec encoder list, main10 pixel-format priority by dynamic
    /// range mode, custom target resolution plus native fallback, and standard
    /// orientation presets within `K_MAX_CAPABILITY_ITEMS`.
    #[must_use]
    pub fn build_session_config(
        &self,
        base: crate::runtime_abi::RuntimeDeviceConfigC,
    ) -> DeviceSessionConfig {
        let prefs = self
            .shared
            .prefs
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone();
        let (disp_w, disp_h, disp_hz) = {
            let touch = self.shared.touch.lock().unwrap_or_else(|e| e.into_inner());
            (
                touch.display_width(),
                touch.display_height(),
                touch.display_refresh_hz(),
            )
        };
        let mut config = base.into_session_config();
        config.capabilities.encoders = match prefs.preferred_codec.as_str() {
            "hevc" => vec![VideoEncoder::Hevc],
            "h264" => vec![VideoEncoder::H264],
            _ if base.supports_hevc => vec![VideoEncoder::Hevc, VideoEncoder::H264],
            _ => vec![VideoEncoder::H264],
        };
        let supports_main10 = base.supports_p010 || prefs.client_supports_hevc_main10;
        let dr = prefs.dynamic_range_mode.as_u8();
        config.capabilities.pixel_formats = if !supports_main10 {
            vec![PixelFormat::Nv12]
        } else if dr == DynamicRangeMode::SDR_10_BIT.as_u8()
            || dr == DynamicRangeMode::HDR10_PQ.as_u8()
        {
            vec![PixelFormat::P010, PixelFormat::Nv12]
        } else {
            vec![PixelFormat::Nv12, PixelFormat::P010]
        };

        let fallback_w = if base.width > 0 { base.width } else { 1920 };
        let fallback_h = if base.height > 0 { base.height } else { 1200 };
        let native_w = u16::try_from(disp_w)
            .ok()
            .filter(|&v| v > 0)
            .unwrap_or(fallback_w);
        let native_h = u16::try_from(disp_h)
            .ok()
            .filter(|&v| v > 0)
            .unwrap_or(fallback_h);
        let native_hz = if disp_hz > 0 {
            u16::try_from(disp_hz).unwrap_or(60)
        } else if base.refresh_hz > 0 {
            base.refresh_hz
        } else {
            60
        };
        let fallback_hz = if base.refresh_hz > 0 {
            base.refresh_hz
        } else {
            native_hz
        };
        let primary_hz = u16::try_from(prefs.preferred_refresh_hz)
            .ok()
            .filter(|&v| v > 0)
            .unwrap_or(fallback_hz);
        let pref_w = u16::try_from(prefs.preferred_width).ok().filter(|&v| v > 0);
        let pref_h = u16::try_from(prefs.preferred_height)
            .ok()
            .filter(|&v| v > 0);
        let has_custom = pref_w.is_some() && pref_h.is_some();
        let (target_w, target_h) = if let (Some(w), Some(h)) = (pref_w, pref_h) {
            (w, h)
        } else {
            (native_w, native_h)
        };

        let mut resolutions = Vec::with_capacity(K_MAX_CAPABILITY_ITEMS);
        append_unique_resolution(&mut resolutions, target_w, target_h, primary_hz);
        let fps = decode_refresh_hz(primary_hz);
        if fps > 120.5 {
            append_unique_resolution(&mut resolutions, target_w, target_h, 120);
        }
        if fps > 90.5 {
            append_unique_resolution(&mut resolutions, target_w, target_h, 90);
        }
        if fps > 60.5 {
            append_unique_resolution(&mut resolutions, target_w, target_h, 60);
        }
        if has_custom && (native_w != target_w || native_h != target_h) {
            append_unique_resolution(&mut resolutions, native_w, native_h, primary_hz);
            append_unique_resolution(&mut resolutions, native_w, native_h, 60);
        }
        let presets: [(u16, u16, u16); 4] = if target_h > target_w {
            [
                (1840, 2800, 120),
                (1840, 2800, 60),
                (1200, 1920, 60),
                (800, 1280, 60),
            ]
        } else {
            [
                (2800, 1840, 120),
                (2800, 1840, 60),
                (1920, 1200, 60),
                (1280, 800, 60),
            ]
        };
        for (w, h, hz) in presets {
            append_unique_resolution(&mut resolutions, w, h, hz);
        }
        config.capabilities.resolutions = resolutions;
        config
    }

    pub fn set_preferred_codec(&self, codec: &str) {
        let normalized = match codec {
            "h264" | "avc" => "h264",
            "hevc" | "h265" => "hevc",
            _ => "auto",
        }
        .to_owned();
        {
            let mut prefs = self.shared.prefs.lock().unwrap_or_else(|e| e.into_inner());
            prefs.preferred_codec = normalized.clone();
        }
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.preferred_codec = normalized.clone();
        }
        self.shared
            .enqueue_command(RuntimeCommand::SetPreferredCodec(normalized));
    }

    pub fn set_preferred_refresh_hz(&self, refresh_hz: u32) {
        {
            let mut prefs = self.shared.prefs.lock().unwrap_or_else(|e| e.into_inner());
            prefs.preferred_refresh_hz = refresh_hz;
        }
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.preferred_refresh_hz = refresh_hz;
            snap.preferred_refresh_label = if refresh_hz == 0 {
                "自动".to_owned()
            } else {
                format!("{refresh_hz} Hz")
            };
        }
        self.shared
            .enqueue_command(RuntimeCommand::SetPreferredRefreshHz(refresh_hz));
    }

    pub fn set_preferred_resolution(&self, width: u32, height: u32) {
        {
            let mut prefs = self.shared.prefs.lock().unwrap_or_else(|e| e.into_inner());
            prefs.preferred_width = width;
            prefs.preferred_height = height;
        }
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.preferred_resolution = if width == 0 || height == 0 {
                "auto".to_owned()
            } else {
                format!("{width}x{height}")
            };
        }
        self.shared
            .enqueue_command(RuntimeCommand::SetPreferredResolution(width, height));
    }

    pub fn set_touch_enabled(&self, enabled: bool) {
        let now_us = self.shared.clock.now_ns_val() / 1_000;
        let release = {
            let mut touch = self.shared.touch.lock().unwrap_or_else(|e| e.into_inner());
            touch.set_touch_enabled(enabled, now_us)
        };
        let _ = self.shared.sync_touch_events(release);
        self.shared
            .enqueue_command(RuntimeCommand::SetTouchEnabled(enabled));
    }

    pub fn set_audio_playback_enabled(&self, enabled: bool) {
        {
            let mut prefs = self.shared.prefs.lock().unwrap_or_else(|e| e.into_inner());
            prefs.audio_enabled = enabled;
        }
        self.shared
            .enqueue_command(RuntimeCommand::SetAudioPlaybackEnabled(enabled));
    }

    pub fn set_display_trackpad_tuning(&self, pointer_speed: f32, scroll_speed: f32) -> u32 {
        let mut touch = self.shared.touch.lock().unwrap_or_else(|e| e.into_inner());
        touch.set_display_trackpad_tuning(pointer_speed, scroll_speed)
    }

    pub fn set_display_gesture_gate(&self, gated: bool) {
        let now_us = self.shared.clock.now_ns_val() / 1_000;
        let release = {
            let mut touch = self.shared.touch.lock().unwrap_or_else(|e| e.into_inner());
            touch.set_display_gesture_gate(gated, now_us)
        };
        let _ = self.shared.sync_touch_events(release);
    }

    pub fn set_display_multi_finger_config(&self, three_enabled: bool, four_enabled: bool) {
        let now_us = self.shared.clock.now_ns_val() / 1_000;
        let release = {
            let mut touch = self.shared.touch.lock().unwrap_or_else(|e| e.into_inner());
            touch.set_display_multi_finger_config(three_enabled, four_enabled, now_us)
        };
        let _ = self.shared.sync_touch_events(release);
    }

    pub fn set_work_mode(&self, mode: u8) -> bool {
        let Some(wm) = WorkMode::from_u8(mode) else {
            return false;
        };
        {
            let mut prefs = self.shared.prefs.lock().unwrap_or_else(|e| e.into_inner());
            prefs.work_mode = wm;
        }
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.work_mode = mode;
        }
        self.shared.enqueue_command(RuntimeCommand::SetWorkMode(wm));
        true
    }

    pub fn set_stream_quality(&self, preset: u8, max_bitrate_mbps: u16) -> bool {
        let Some(p) = StreamQualityPreset::from_u8(preset) else {
            return false;
        };
        {
            let mut prefs = self.shared.prefs.lock().unwrap_or_else(|e| e.into_inner());
            prefs.stream_quality_preset = p;
            prefs.max_bitrate_mbps = max_bitrate_mbps;
        }
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.stream_quality_preset = preset;
            snap.max_bitrate_mbps = max_bitrate_mbps;
        }
        {
            let mut diag = self.shared.diag.lock().unwrap_or_else(|e| e.into_inner());
            diag.observe_target_bitrate_kbps(u32::from(max_bitrate_mbps) * 1000);
        }
        self.shared
            .enqueue_command(RuntimeCommand::SetStreamQuality(p, max_bitrate_mbps));
        true
    }

    pub fn set_color_profile(&self, color_mode: u8) -> bool {
        let Some(mode) = ColorProfileMode::from_u8(color_mode) else {
            return false;
        };
        {
            let mut prefs = self.shared.prefs.lock().unwrap_or_else(|e| e.into_inner());
            prefs.color_profile_mode = mode;
        }
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.color_profile_mode = color_mode;
        }
        self.shared
            .enqueue_command(RuntimeCommand::SetColorProfile(mode));
        true
    }

    pub fn set_dynamic_range_mode(&self, mode: u8) -> bool {
        let dr = DynamicRangeMode::from_u8(mode);
        {
            let mut prefs = self.shared.prefs.lock().unwrap_or_else(|e| e.into_inner());
            prefs.dynamic_range_mode = dr;
        }
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.dynamic_range_mode = dr.as_u8();
        }
        self.shared
            .enqueue_command(RuntimeCommand::SetDynamicRangeMode(dr));
        true
    }

    pub fn set_client_hdr_capabilities(
        &self,
        supports_hevc_main10: bool,
        supports_hdr10_display: bool,
        hevc_hw_codec_name: impl Into<String>,
    ) {
        let name = hevc_hw_codec_name.into();
        {
            let mut prefs = self.shared.prefs.lock().unwrap_or_else(|e| e.into_inner());
            prefs.client_supports_hevc_main10 = supports_hevc_main10;
            prefs.client_supports_hdr10_display = supports_hdr10_display;
            prefs.hevc_hw_codec_name = name.clone();
        }
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.client_supports_hevc_main10 = supports_hevc_main10;
            snap.client_supports_hdr10_display = supports_hdr10_display;
        }
        self.shared
            .enqueue_command(RuntimeCommand::SetClientHdrCapabilities {
                supports_hevc_main10,
                supports_hdr10_display,
                hevc_hw_codec_name: name,
            });
    }

    pub fn set_client_hevc444_support(&self, supported: bool) {
        {
            let mut prefs = self.shared.prefs.lock().unwrap_or_else(|e| e.into_inner());
            prefs.client_supports_hevc_444 = supported;
        }
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.client_supports_hevc_444 = supported;
        }
        self.shared
            .enqueue_command(RuntimeCommand::SetClientHevc444Support(supported));
    }

    pub fn note_lifecycle(&self, event: &str) {
        let lower = event.to_ascii_lowercase();
        let bg = match lower.as_str() {
            "background" | "pause" | "paused" | "hide" | "hidden" | "stop" => Some(true),
            "foreground" | "resume" | "resumed" | "show" | "shown" | "active" => Some(false),
            _ => None,
        };
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.lifecycle = event.to_owned();
        }
        if let Some(is_bg) = bg {
            self.shared
                .prefs
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .background = is_bg;
            self.shared
                .enqueue_command(RuntimeCommand::SetBackground(is_bg));
        }
    }

    // --- Input / Touch / Pen / Text ---

    #[allow(clippy::too_many_arguments)]
    pub fn send_input(
        &self,
        kind: u8,
        pointer_id: u8,
        flags: u16,
        x: f32,
        y: f32,
        dx: f32,
        dy: f32,
        keycode: u32,
    ) -> bool {
        let Some(kind_enum) = input_kind_from_u8(kind) else {
            return false;
        };
        let event = InputEvent {
            kind: kind_enum,
            pointer_id,
            flags,
            x,
            y,
            dx,
            dy,
            keycode,
            timestamp_us: self.shared.clock.now_ns_val() / 1_000,
        };
        self.shared
            .enqueue_command(RuntimeCommand::SendInput(event));
        true
    }

    #[allow(clippy::too_many_arguments)]
    pub fn send_pen_input(
        &self,
        phase: u8,
        flags: u16,
        x: f32,
        y: f32,
        pressure: f32,
        tilt_x: f32,
        tilt_y: f32,
        twist: f32,
    ) -> bool {
        let Some(phase_enum) = PenPhase::from_u8(phase) else {
            return false;
        };
        let now_ns = self.shared.clock.now_ns_val();
        {
            let mut touch = self.shared.touch.lock().unwrap_or_else(|e| e.into_inner());
            touch.note_pen_activity(phase_enum, now_ns);
        }
        let event = PenInputEvent {
            phase: phase_enum,
            flags,
            x,
            y,
            pressure,
            tilt_x,
            tilt_y,
            twist,
            timestamp_us: now_ns / 1_000,
        };
        self.shared
            .enqueue_command(RuntimeCommand::SendPenInput(event));
        true
    }

    pub fn send_text_input(&self, utf8: &str) -> bool {
        if utf8.is_empty() || utf8.len() > K_MAX_TEXT_INPUT_BYTES {
            return false;
        }
        self.shared
            .enqueue_command(RuntimeCommand::SendTextInput(utf8.to_owned()));
        true
    }

    pub fn touch_single(&self, action: i32, pointer_id: i32, x: f32, y: f32) -> usize {
        let now_ns = self.shared.clock.now_ns_val();
        let events = {
            let mut touch = self.shared.touch.lock().unwrap_or_else(|e| e.into_inner());
            touch.process_touch_single(action, pointer_id, x, y, now_ns)
        };
        let count = events.len();
        let _ = self.shared.sync_touch_events(events);
        count
    }

    pub fn touch_frame(&self, samples: &[TouchSample], cancel: bool) -> usize {
        self.touch_frame_with_options(samples, cancel, false)
    }

    pub fn touch_frame_with_options(
        &self,
        samples: &[TouchSample],
        cancel: bool,
        canvas_touch: bool,
    ) -> usize {
        let now_ns = self.shared.clock.now_ns_val();
        let events = {
            let mut touch = self.shared.touch.lock().unwrap_or_else(|e| e.into_inner());
            touch.process_touch_frame(samples, cancel, canvas_touch, now_ns)
        };
        let count = events.len();
        let _ = self.shared.sync_touch_events(events);
        count
    }

    // --- TouchBar & Clipboard ---

    pub fn touchbar_subscribe(
        &self,
        feature_mask: u16,
        flags: u8,
        spectrum_hz: u8,
        spectrum_bands: u8,
    ) -> bool {
        self.shared
            .enqueue_command(RuntimeCommand::TouchBarSubscribe {
                feature_mask,
                flags,
                spectrum_hz,
                spectrum_bands,
            });
        true
    }

    pub fn touchbar_action(&self, action_kind: u8, param_i32: i32, payload: &str) -> bool {
        self.shared.enqueue_command(RuntimeCommand::TouchBarAction {
            action_kind,
            param_i32,
            payload: payload.to_owned(),
        });
        true
    }

    #[must_use]
    pub fn touchbar_state_json(&self) -> String {
        self.shared
            .touchbar_json
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone()
    }

    pub fn send_clipboard_text(&self, utf8: &str) -> ClipboardSendResult {
        if utf8.is_empty() {
            return ClipboardSendResult::EmptyPayload;
        }
        if utf8.len() > K_CLIPBOARD_MAX_UTF8_BYTES {
            return ClipboardSendResult::TooLarge;
        }
        self.shared
            .enqueue_command(RuntimeCommand::SendClipboardText(utf8.to_owned()));
        ClipboardSendResult::Queued
    }

    pub fn set_clipboard_callback(&self, callback: Option<ClipboardCallback>) {
        *self
            .shared
            .clipboard_cb
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = callback;
    }

    pub fn take_clipboard_text(&self) -> String {
        self.shared
            .clipboard_inbound
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .pop_front()
            .unwrap_or_default()
    }

    // --- Mic Uplink & Native Mic Orchestration ---

    pub fn set_mic_capture_gate(
        &self,
        active: bool,
        expected_session_gen: u64,
        expected_request_gen: u64,
    ) -> bool {
        self.shared
            .enqueue_command(RuntimeCommand::SetMicCaptureGate {
                active,
                session_gen: expected_session_gen,
                request_gen: expected_request_gen,
            });
        true
    }

    pub fn request_mic_hot_standby(&self, enabled: bool) -> bool {
        self.shared
            .enqueue_command(RuntimeCommand::RequestMicHotStandby(enabled));
        true
    }

    pub fn set_mic_muted(&self, muted: bool) -> bool {
        self.shared
            .enqueue_command(RuntimeCommand::SetMicMuted(muted));
        true
    }

    pub fn send_uplink_mic_pcm(
        &self,
        pcm: &[u8],
        sample_rate_hz: u32,
        channels: u8,
        flags: u16,
    ) -> bool {
        if pcm.is_empty() {
            return false;
        }
        self.shared
            .enqueue_command(RuntimeCommand::SendUplinkMicPcm {
                pcm: pcm.to_vec(),
                sample_rate_hz,
                channels,
                flags,
            });
        true
    }

    pub fn send_mic_control(
        &self,
        command: u8,
        flags: u8,
        sample_rate_hz: u32,
        channels: u8,
    ) -> bool {
        if MicControlCommand::from_u8(command).is_none() {
            return false;
        }
        self.shared.enqueue_command(RuntimeCommand::SendMicControl {
            command,
            flags,
            sample_rate_hz,
            channels,
        });
        true
    }

    pub fn start_native_mic(
        &self,
        sample_rate_hz: u32,
        channels: u8,
        aec_ns_enabled: bool,
        start_muted: bool,
    ) -> bool {
        let rate = sample_rate_hz.max(8_000);
        let ch = channels.clamp(1, 2);
        let mut mic = self.shared.mic.lock().unwrap_or_else(|e| e.into_inner());
        mic.capturer.close_mic();
        mic.ring.clear();
        mic.sample_rate_hz.store(rate, Ordering::Release);
        mic.channels.store(ch, Ordering::Release);
        mic.aec_enabled.store(aec_ns_enabled, Ordering::Release);
        mic.local_muted.store(start_muted, Ordering::Release);
        mic.set_rms(0.0);

        let shared_weak = Arc::downgrade(&self.shared);
        let ring = Arc::clone(&mic.ring);
        let local_muted = Arc::clone(&mic.local_muted);
        let rms_bits = Arc::clone(&mic.rms_bits);
        let cb: PcmCallback = Arc::new(move |pcm: &[u8], sr: u32, c: u8| {
            if local_muted.load(Ordering::Acquire) {
                return;
            }
            let Some(shared) = shared_weak.upgrade() else {
                return;
            };
            let rms = compute_pcm16_rms(pcm);
            let clamped = if rms.is_finite() {
                rms.clamp(0.0, 1.0)
            } else {
                0.0
            };
            rms_bits.store(clamped.to_bits(), Ordering::Release);
            let _ = ring.push(pcm, sr, c, 0);
            shared.wake.signal();
        });

        let ok = mic.capturer.open_mic(rate, ch, aec_ns_enabled, cb);
        if ok {
            mic.capturer.set_muted(start_muted);
            mic.running.store(true, Ordering::Release);
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.mic_active = true;
            snap.mic_aec_ns_enabled = aec_ns_enabled;
            snap.mic_muted = start_muted;
        } else {
            mic.running.store(false, Ordering::Release);
        }
        ok
    }

    pub fn stop_native_mic(&self) {
        let mut mic = self.shared.mic.lock().unwrap_or_else(|e| e.into_inner());
        mic.capturer.close_mic();
        mic.ring.clear();
        mic.running.store(false, Ordering::Release);
        mic.set_rms(0.0);
        let mut snap = self
            .shared
            .snapshot
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        snap.mic_active = false;
        snap.mic_rms_level = 0.0;
    }

    pub fn set_native_mic_local_muted(&self, muted: bool) {
        {
            let mic = self.shared.mic.lock().unwrap_or_else(|e| e.into_inner());
            mic.local_muted.store(muted, Ordering::Release);
            mic.capturer.set_muted(muted);
            if muted {
                mic.ring.clear();
                mic.set_rms(0.0);
            }
        }
        let mut snap = self
            .shared
            .snapshot
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        snap.mic_muted = muted;
        if muted {
            snap.mic_rms_level = 0.0;
        }
    }

    pub fn set_native_mic_aec_enabled(&self, enabled: bool) -> bool {
        let reopen_params = {
            let mic = self.shared.mic.lock().unwrap_or_else(|e| e.into_inner());
            let prev = mic.aec_enabled.swap(enabled, Ordering::AcqRel);
            let running = mic.running.load(Ordering::Acquire);
            if running && prev != enabled {
                Some((
                    mic.sample_rate_hz.load(Ordering::Acquire),
                    mic.channels.load(Ordering::Acquire),
                    mic.local_muted.load(Ordering::Acquire),
                ))
            } else {
                None
            }
        };
        if let Some((rate, ch, muted)) = reopen_params {
            return self.start_native_mic(rate, ch, enabled, muted);
        }
        let mut snap = self
            .shared
            .snapshot
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        snap.mic_aec_ns_enabled = enabled;
        true
    }

    #[must_use]
    pub fn get_native_mic_rms_level(&self) -> f32 {
        self.shared
            .mic
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .rms()
    }

    #[must_use]
    pub fn is_native_mic_running(&self) -> bool {
        self.shared
            .mic
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .running
            .load(Ordering::Acquire)
    }

    #[must_use]
    pub fn is_native_mic_aec_ns_enabled(&self) -> bool {
        let mic = self.shared.mic.lock().unwrap_or_else(|e| e.into_inner());
        if mic.running.load(Ordering::Acquire) {
            mic.capturer.state().aec_ns_enabled
        } else {
            mic.aec_enabled.load(Ordering::Acquire)
        }
    }

    #[must_use]
    pub fn native_mic_needs_reopen(&self) -> bool {
        self.shared
            .mic
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .capturer
            .state()
            .needs_reopen
    }

    pub fn report_mic_permission_denied(&self) {
        self.shared
            .enqueue_command(RuntimeCommand::ReportMicPermissionDenied);
    }

    // --- Diagnostics & Control ---

    pub fn request_idr(&self) -> bool {
        self.shared.enqueue_command(RuntimeCommand::RequestIdr);
        true
    }

    #[must_use]
    pub fn snapshot_json(&self) -> String {
        let now_ns = self.shared.clock.now_ns_val();
        let fields = self
            .shared
            .snapshot
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone();
        let diag = self
            .shared
            .diag
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone();
        serialize_unified_snapshot_json(&fields, &diag, now_ns)
    }
}

impl<V, A, M> Drop for MobileSessionRuntime<V, A, M>
where
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    fn drop(&mut self) {
        self.stop();
    }
}

fn append_unique_resolution(
    resolutions: &mut Vec<DisplayResolution>,
    width: u16,
    height: u16,
    refresh_hz: u16,
) {
    if width == 0 || height == 0 || refresh_hz == 0 || resolutions.len() >= K_MAX_CAPABILITY_ITEMS {
        return;
    }
    let candidate = DisplayResolution {
        width,
        height,
        refresh_hz,
    };
    if !resolutions.contains(&candidate) {
        resolutions.push(candidate);
    }
}

const fn default_mobile_client_platform() -> ClientPlatform {
    if cfg!(target_os = "android") {
        ClientPlatform::Android
    } else if cfg!(target_env = "ohos") {
        ClientPlatform::HarmonyOS
    } else {
        ClientPlatform::Unknown
    }
}

fn input_kind_from_u8(kind: u8) -> Option<InputKind> {
    match kind {
        1 => Some(InputKind::TouchDown),
        2 => Some(InputKind::TouchMove),
        3 => Some(InputKind::TouchUp),
        4 => Some(InputKind::TouchCancel),
        5 => Some(InputKind::Scroll),
        6 => Some(InputKind::Key),
        7 => Some(InputKind::Pen),
        _ => None,
    }
}

fn apply_command_to_engine<I, D, O, V, A, M>(
    cmd: RuntimeCommand,
    engine: &mut MobileEngine<I, SystemMonotonicClock, D, O>,
    shared: &RuntimeShared<V, A, M>,
) where
    I: ByteIo,
    D: VideoDecoderBackend,
    O: AudioOutputBackend,
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    match cmd {
        RuntimeCommand::SetSurface(surface) => {
            let _ =
                unsafe { engine.set_surface_owned(surface.address as *mut c_void, surface.owner) };
            if surface.address == 0 {
                let mut ack = shared
                    .surface_ack_mutex
                    .lock()
                    .unwrap_or_else(|e| e.into_inner());
                *ack = ack.wrapping_add(1);
                shared.surface_ack_cv.notify_all();
            }
        }
        RuntimeCommand::SetAudioPlaybackEnabled(enabled) => {
            engine.set_audio_playback_enabled(enabled);
        }
        RuntimeCommand::SetWorkMode(mode) => {
            engine.set_work_mode(mode);
        }
        RuntimeCommand::SetStreamQuality(preset, max_mbps) => {
            engine.set_stream_quality(preset, max_mbps);
        }
        RuntimeCommand::SetColorProfile(mode) => {
            engine.set_color_profile(mode);
        }
        RuntimeCommand::SetDynamicRangeMode(mode) => {
            engine.set_dynamic_range_mode(mode);
        }
        RuntimeCommand::SetPreferredCodec(codec) => {
            engine.set_preferred_codec(&codec);
        }
        RuntimeCommand::SetPreferredResolution(w, h) => {
            engine.set_preferred_resolution(w, h);
        }
        RuntimeCommand::SetPreferredRefreshHz(hz) => {
            engine.set_preferred_refresh_hz(hz);
        }
        RuntimeCommand::SetClientHdrCapabilities {
            supports_hevc_main10,
            supports_hdr10_display,
            hevc_hw_codec_name,
        } => {
            engine.set_client_hdr_capabilities(
                supports_hevc_main10,
                supports_hdr10_display,
                hevc_hw_codec_name,
            );
        }
        RuntimeCommand::SetClientHevc444Support(supported) => {
            engine.set_client_hevc444_support(supported);
        }
        RuntimeCommand::SetBackground(bg) => {
            engine.set_background(bg);
        }
        RuntimeCommand::SetViewport(w, h) => {
            engine.set_viewport(w, h);
        }
        RuntimeCommand::SetTouchEnabled(enabled) => {
            engine.set_touch_enabled(enabled);
        }
        RuntimeCommand::SendInput(ev) => {
            engine.send_input(ev);
        }
        RuntimeCommand::SendPenInput(pen) => {
            engine.send_pen_input(pen);
        }
        RuntimeCommand::SendTextInput(text) => {
            engine.send_text_input(&text);
        }
        RuntimeCommand::TouchBarSubscribe {
            feature_mask,
            flags,
            spectrum_hz,
            spectrum_bands,
        } => {
            engine.send_touchbar_subscribe(feature_mask, flags, spectrum_hz, spectrum_bands);
        }
        RuntimeCommand::TouchBarAction {
            action_kind,
            param_i32,
            payload,
        } => {
            engine.send_touchbar_action(action_kind, param_i32, &payload);
        }
        RuntimeCommand::SendClipboardText(text) => {
            let _ = engine.send_clipboard_text(&text);
        }
        RuntimeCommand::SetMicCaptureGate {
            active,
            session_gen,
            request_gen,
        } => {
            engine.set_mic_capture_gate(active, session_gen, request_gen);
        }
        RuntimeCommand::RequestMicHotStandby(enabled) => {
            engine.request_mic_hot_standby(enabled);
        }
        RuntimeCommand::SetMicMuted(muted) => {
            engine.set_mic_muted(muted);
        }
        RuntimeCommand::SendUplinkMicPcm {
            pcm,
            sample_rate_hz,
            channels,
            flags,
        } => {
            engine.send_uplink_mic_pcm(&pcm, sample_rate_hz, channels, flags);
        }
        RuntimeCommand::SendMicControl {
            command,
            flags,
            sample_rate_hz,
            channels,
        } => {
            engine.send_mic_control(command, flags, sample_rate_hz, channels);
        }
        RuntimeCommand::ReportMicPermissionDenied => {
            let _ = engine.send_mic_control(
                MicControlCommand::StatusReport as u8,
                K_MIC_CONTROL_FLAG_PERMISSION_DENIED,
                0,
                0,
            );
        }
        RuntimeCommand::RequestIdr => {
            if engine.request_idr() == SessionCommandStatus::Ok {
                let mut diag = shared.diag.lock().unwrap_or_else(|e| e.into_inner());
                diag.observe_recovery_request(
                    RecoveryRequestSource::PeerRequest,
                    0,
                    shared.clock.now_ns_val(),
                );
            }
        }
    }
}

fn canonical_lan_transport_tag(stats: &LanLinkStats) -> &'static str {
    if stats.is_usb_ip {
        if stats.udp_active {
            "lan_usb_ip_udp_fec"
        } else {
            "lan_usb_ip_tcp"
        }
    } else if stats.udp_active {
        "lan_udp_fec"
    } else {
        "lan_tcp"
    }
}

struct SessionConfigTemplate {
    base: DeviceSessionConfig,
    supports_hevc: bool,
    supports_p010: bool,
    width: u16,
    height: u16,
    refresh_hz: u16,
}

impl SessionConfigTemplate {
    fn from_initial(config: &DeviceSessionConfig) -> Self {
        let first_res = config.capabilities.resolutions.first().copied();
        Self {
            base: config.clone(),
            supports_hevc: config.capabilities.encoders.contains(&VideoEncoder::Hevc),
            supports_p010: config
                .capabilities
                .pixel_formats
                .contains(&PixelFormat::P010),
            width: first_res.map_or(1920, |r| r.width),
            height: first_res.map_or(1200, |r| r.height),
            refresh_hz: first_res.map_or(60, |r| r.refresh_hz),
        }
    }

    fn rebuild<V, A, M>(&self, shared: &RuntimeShared<V, A, M>) -> DeviceSessionConfig {
        let prefs = shared
            .prefs
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone();
        let (disp_w, disp_h, disp_hz) = {
            let touch = shared.touch.lock().unwrap_or_else(|e| e.into_inner());
            (
                touch.display_width(),
                touch.display_height(),
                touch.display_refresh_hz(),
            )
        };
        let mut config = self.base.clone();
        config.capabilities.encoders = match prefs.preferred_codec.as_str() {
            "hevc" => vec![VideoEncoder::Hevc],
            "h264" => vec![VideoEncoder::H264],
            _ if self.supports_hevc => vec![VideoEncoder::Hevc, VideoEncoder::H264],
            _ => vec![VideoEncoder::H264],
        };
        let supports_main10 = self.supports_p010 || prefs.client_supports_hevc_main10;
        let dr = prefs.dynamic_range_mode.as_u8();
        config.capabilities.pixel_formats = if !supports_main10 {
            vec![PixelFormat::Nv12]
        } else if dr == DynamicRangeMode::SDR_10_BIT.as_u8()
            || dr == DynamicRangeMode::HDR10_PQ.as_u8()
        {
            vec![PixelFormat::P010, PixelFormat::Nv12]
        } else {
            vec![PixelFormat::Nv12, PixelFormat::P010]
        };

        let fallback_w = if self.width > 0 { self.width } else { 1920 };
        let fallback_h = if self.height > 0 { self.height } else { 1200 };
        let native_w = u16::try_from(disp_w)
            .ok()
            .filter(|&v| v > 0)
            .unwrap_or(fallback_w);
        let native_h = u16::try_from(disp_h)
            .ok()
            .filter(|&v| v > 0)
            .unwrap_or(fallback_h);
        let native_hz = if disp_hz > 0 {
            u16::try_from(disp_hz).unwrap_or(60)
        } else if self.refresh_hz > 0 {
            self.refresh_hz
        } else {
            60
        };
        let fallback_hz = if self.refresh_hz > 0 {
            self.refresh_hz
        } else {
            native_hz
        };
        let primary_hz = u16::try_from(prefs.preferred_refresh_hz)
            .ok()
            .filter(|&v| v > 0)
            .unwrap_or(fallback_hz);
        let pref_w = u16::try_from(prefs.preferred_width).ok().filter(|&v| v > 0);
        let pref_h = u16::try_from(prefs.preferred_height)
            .ok()
            .filter(|&v| v > 0);
        let has_custom = pref_w.is_some() && pref_h.is_some();
        let (target_w, target_h) = if let (Some(w), Some(h)) = (pref_w, pref_h) {
            (w, h)
        } else {
            (native_w, native_h)
        };

        let mut resolutions = Vec::with_capacity(K_MAX_CAPABILITY_ITEMS);
        append_unique_resolution(&mut resolutions, target_w, target_h, primary_hz);
        let fps = decode_refresh_hz(primary_hz);
        if fps > 120.5 {
            append_unique_resolution(&mut resolutions, target_w, target_h, 120);
        }
        if fps > 90.5 {
            append_unique_resolution(&mut resolutions, target_w, target_h, 90);
        }
        if fps > 60.5 {
            append_unique_resolution(&mut resolutions, target_w, target_h, 60);
        }
        if has_custom && (native_w != target_w || native_h != target_h) {
            append_unique_resolution(&mut resolutions, native_w, native_h, primary_hz);
            append_unique_resolution(&mut resolutions, native_w, native_h, 60);
        }
        let presets: [(u16, u16, u16); 4] = if target_h > target_w {
            [
                (1840, 2800, 120),
                (1840, 2800, 60),
                (1200, 1920, 60),
                (800, 1280, 60),
            ]
        } else {
            [
                (2800, 1840, 120),
                (2800, 1840, 60),
                (1920, 1200, 60),
                (1280, 800, 60),
            ]
        };
        for (w, h, hz) in presets {
            append_unique_resolution(&mut resolutions, w, h, hz);
        }
        config.capabilities.resolutions = resolutions;
        config
    }
}

fn mirror_engine_snapshot<I, D, O, V, A, M>(
    engine: &MobileEngine<I, SystemMonotonicClock, D, O>,
    shared: &RuntimeShared<V, A, M>,
    now_ns: u64,
) where
    I: ByteIo,
    D: VideoDecoderBackend,
    O: AudioOutputBackend,
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    let es = engine.snapshot();
    let decoder = engine.decoder_progress();
    let audio = engine.audio().diagnostics();
    {
        let mut diag = shared.diag.lock().unwrap_or_else(|e| e.into_inner());
        diag.observe_generation(es.session_generation, now_ns);
        diag.observe_stream(u64::from(es.stream_id), now_ns);
        diag.observe_receive(es.frames_received, now_ns);
        diag.observe_submit(decoder.map_or(es.frames, |d| d.submitted), now_ns);
        diag.observe_render(es.frames, now_ns);
        diag.observe_measured_rx_bytes(es.rx_bytes, now_ns);
        if let Some(d) = decoder {
            diag.observe_keyframes(d.keyframes_rendered, now_ns);
            diag.observe_idr_reject(d.idr_cooldown_rejects, now_ns);
            diag.observe_decoder_observation_counters(
                d.waiting_keyframe_drops,
                d.queue_overflow_drops,
                d.keyframe_superseded_drops,
                now_ns,
            );
            diag.observe_decoder_jitter(d.jitter);
            diag.observe_decoder_queue_metrics(
                d.queue_wait_avg_ms,
                d.queue_wait_max_ms,
                d.queue_depth_max,
                d.win_queue_wait_max_ms,
            );
        }
    }
    let (display_res, display_hz) = {
        let touch = shared.touch.lock().unwrap_or_else(|e| e.into_inner());
        (
            format!("{}x{}", touch.display_width(), touch.display_height()),
            touch.display_refresh_hz(),
        )
    };
    let (mic_active, mic_aec, mic_rms) = {
        let mic = shared.mic.lock().unwrap_or_else(|e| e.into_inner());
        (
            mic.running.load(Ordering::Acquire),
            mic.aec_enabled.load(Ordering::Acquire),
            mic.rms(),
        )
    };
    let tb_json = engine.touchbar_state_json();
    *shared
        .touchbar_json
        .lock()
        .unwrap_or_else(|e| e.into_inner()) = tb_json;

    let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
    snap.state = es.state;
    snap.failure = es.failure;
    snap.profile = es.profile;
    snap.codec = es.codec;
    snap.resolution = es.resolution;
    snap.preferred_codec = es.preferred_codec;
    snap.preferred_refresh_hz = es.preferred_refresh_hz;
    snap.preferred_refresh_label = es.preferred_refresh_label;
    snap.preferred_resolution = es.preferred_resolution;
    snap.display_resolution = display_res;
    snap.display_refresh_hz = display_hz;
    snap.surface = if es.surface == "none" {
        "none".to_owned()
    } else {
        "attached".to_owned()
    };
    snap.surface_generation = shared.surface_generation.load(Ordering::Acquire);
    snap.error = es.error;
    snap.frames = es.frames;
    snap.frames_received = es.frames_received;
    snap.frames_dropped = es.frames_dropped;
    snap.decoder_rendered = es.frames;
    snap.decoder_submitted = decoder.map_or(es.frames, |d| d.submitted);
    snap.decoder_dropped = decoder.map_or(es.frames_dropped, |d| d.dropped);
    snap.decoder_keyframes_rendered = decoder.map_or(0, |d| d.keyframes_rendered);
    snap.decoder_errors = decoder.map_or(0, |d| d.errors);
    if let Some(d) = decoder {
        snap.decode_avg_ms = d.decode_avg_ms;
        snap.decoder_waiting_for_keyframe = d.waiting_for_keyframe;
        snap.decoder_deferred_idr_pending = d.deferred_idr_pending;
        snap.decoder_waiting_keyframe_drops = d.waiting_keyframe_drops;
    }
    snap.decoder_opens = es.decoder_opens;
    snap.decoder_recoveries = es.decoder_recoveries;
    snap.input_events = es.input_events;
    snap.input_rejected = es.input_rejected;
    snap.rx_bytes = es.rx_bytes;
    snap.tx_bytes = es.tx_bytes;
    snap.work_mode = es.work_mode;
    snap.work_mode_rejection_count = es.work_mode_rejection_count;
    snap.work_mode_ack_revision = es.work_mode_ack_revision;
    snap.stream_quality_preset = es.stream_quality_preset;
    snap.max_bitrate_mbps = es.max_bitrate_mbps;
    snap.color_profile_mode = es.color_profile_mode;
    snap.active_color_profile = es.active_color_profile;
    snap.client_supports_hevc_main10 = es.client_supports_hevc_main10;
    snap.client_supports_hdr10_display = es.client_supports_hdr10_display;
    snap.client_supports_hevc_444 = es.client_supports_hevc_444;
    snap.dynamic_range_mode = es.dynamic_range_mode;
    snap.active_dynamic_range = es.active_dynamic_range;
    snap.active_pixel_format = es.active_pixel_format;
    snap.hdr_fallback_8bit = es.hdr_fallback_8bit;
    snap.runtime_main10_fallback = es.runtime_main10_fallback;
    snap.host_supports_mirror_display = es.host_supports_mirror_display;
    snap.host_supports_stream_quality = es.host_supports_stream_quality;
    snap.host_supports_stylus_pen = es.host_supports_stylus_pen;
    snap.host_supports_canvas_native_touch = es.host_supports_canvas_native_touch;
    snap.host_supports_color_profile = es.host_supports_color_profile;
    snap.host_supports_hdr10 = es.host_supports_hdr10;
    snap.host_supports_clipboard_sync = es.host_supports_clipboard_sync;
    snap.host_supports_text_input = es.host_supports_text_input;
    snap.host_supports_mic_uplink = es.host_supports_mic_uplink;
    snap.mic_requested = es.mic_requested;
    snap.mic_active = mic_active;
    snap.mic_remote_muted = es.mic_remote_muted;
    snap.mic_driver_unavailable = es.mic_driver_unavailable;
    snap.mic_host_ack = es.mic_host_ack;
    snap.mic_hot_standby = es.mic_hot_standby;
    snap.mic_muted = es.mic_muted;
    snap.mic_aec_ns_enabled = mic_aec;
    snap.mic_control_seq = es.mic_control_seq;
    snap.mic_session_gen = es.mic_session_gen;
    snap.mic_request_gen = es.mic_request_gen;
    snap.mic_rms_level = if mic_rms > 0.0 {
        mic_rms
    } else {
        es.mic_rms_level
    };
    snap.tablet_target_width = es.tablet_target_width;
    snap.tablet_target_height = es.tablet_target_height;
    snap.host_os = es.host_os;
    snap.trackpad_backend = es.trackpad_backend;
    snap.input_capabilities = es.input_capabilities;
    snap.audio_active = es.audio_active;
    snap.audio_mode = es.audio_mode;
    if let Some(audio) = audio {
        snap.audio_fill_ms = audio.ring.fill_ms;
        snap.audio_target_ms = audio.ring.target_ms;
        snap.audio_rate_ppm = audio.ring.rate_ppm;
        snap.audio_underruns = audio.ring.underrun_count;
        snap.audio_trims = audio.ring.trim_count;
        let mode = audio
            .mode
            .split(|&byte| byte == 0)
            .next()
            .unwrap_or_default();
        if !mode.is_empty() {
            snap.audio_mode = String::from_utf8_lossy(mode).into_owned();
        }
    }
    let keep_detailed_lan = (es.transport == "lan" || es.transport == "usb_ip")
        && matches!(
            snap.transport.as_str(),
            "lan_connecting" | "lan_tcp" | "lan_udp_fec" | "lan_usb_ip_tcp" | "lan_usb_ip_udp_fec"
        );
    if !keep_detailed_lan {
        snap.transport = es.transport;
    }
    snap.lan_is_usb_ip = es.lan_is_usb_ip;
    snap.stream_id = u64::from(es.stream_id);
    snap.session_generation = es.session_generation;
    snap.consecutive_render_stalls = es.consecutive_render_stalls;
    snap.link_rtt_ms = es.link_rtt_ms;
}

fn initialize_engine<I, D, O, V, A, M>(
    engine: &mut MobileEngine<I, SystemMonotonicClock, D, O>,
    shared: &Arc<RuntimeShared<V, A, M>>,
) where
    I: ByteIo,
    D: VideoDecoderBackend,
    O: AudioOutputBackend,
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    // Wire unified clipboard callback (both push callback + pull queue).
    let shared_for_clip = Arc::downgrade(shared);
    engine.set_clipboard_callback(Some(Arc::new(move |text: &str| {
        if let Some(s) = shared_for_clip.upgrade() {
            s.push_inbound_clipboard(text);
        }
    })));

    // Apply mirrored preferences before starting session.
    {
        let prefs = shared
            .prefs
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone();
        engine.set_preferred_codec(&prefs.preferred_codec);
        engine.set_preferred_resolution(prefs.preferred_width, prefs.preferred_height);
        engine.set_preferred_refresh_hz(prefs.preferred_refresh_hz);
        engine.set_work_mode(prefs.work_mode);
        engine.set_stream_quality(prefs.stream_quality_preset, prefs.max_bitrate_mbps);
        engine.set_color_profile(prefs.color_profile_mode);
        engine.set_dynamic_range_mode(prefs.dynamic_range_mode);
        engine.set_client_hdr_capabilities(
            prefs.client_supports_hevc_main10,
            prefs.client_supports_hdr10_display,
            prefs.hevc_hw_codec_name,
        );
        engine.set_client_hevc444_support(prefs.client_supports_hevc_444);
        engine.set_audio_playback_enabled(prefs.audio_enabled);
        engine.set_background(prefs.background);
        engine.set_viewport(prefs.viewport_width, prefs.viewport_height);
    }
    {
        let touch_enabled = shared
            .touch
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .touch_enabled();
        engine.set_touch_enabled(touch_enabled);
    }
    {
        let win = shared
            .surface_window
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone();
        if win.address != 0 {
            let _ = unsafe { engine.set_surface_owned(win.address as *mut c_void, win.owner) };
        }
    }

    engine.start_with_generation(shared.sessions_started.load(Ordering::Acquire));
}

fn drain_native_mic<I, D, O, V, A, M>(
    engine: &mut MobileEngine<I, SystemMonotonicClock, D, O>,
    shared: &RuntimeShared<V, A, M>,
) where
    I: ByteIo,
    D: VideoDecoderBackend,
    O: AudioOutputBackend,
{
    let ring = {
        let mic = shared.mic.lock().unwrap_or_else(|e| e.into_inner());
        Arc::clone(&mic.ring)
    };
    while let Some(packet) = ring.pop() {
        let _ = engine.send_uplink_mic_pcm(
            &packet.data[..packet.len],
            packet.sample_rate_hz,
            packet.channels,
            0,
        );
    }
}

#[cfg(unix)]
fn usb_worker_main<V, A, M>(
    shared: Arc<RuntimeShared<V, A, M>>,
    fd: c_int,
    config: DeviceSessionConfig,
) where
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    let config_template = SessionConfigTemplate::from_initial(&config);
    let wake_fd = shared.wake.poll_fd();
    let mut attempt: usize = 0;

    'session: loop {
        if shared.stop_requested.load(Ordering::Acquire) {
            break;
        }
        let session_config = if attempt == 0 {
            config.clone()
        } else {
            let sessions = shared
                .sessions_started
                .fetch_add(1, Ordering::AcqRel)
                .wrapping_add(1);
            let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
            snap.sessions_started = sessions;
            snap.state = "starting".to_owned();
            snap.error.clear();
            drop(snap);
            config_template.rebuild(&shared)
        };
        attempt = attempt.saturating_add(1);

        let (decoder, audio) = {
            let backends = shared.backends.lock().unwrap_or_else(|e| e.into_inner());
            (
                SharedVideoDecoder(Arc::clone(&backends.decoder)),
                SharedAudioOutput(Arc::clone(&backends.audio)),
            )
        };

        let io = FdByteIo::new(fd);
        let mut engine = MobileEngine::new(
            io,
            shared.clock.clone(),
            session_config,
            decoder,
            audio,
            None,
        );
        engine.set_transport_kind(TransportKind::Usb);

        initialize_engine(&mut engine, &shared);

        let mut rebuild = false;
        let mut hung_up = false;

        loop {
            if shared.stop_requested.load(Ordering::Acquire) {
                break;
            }

            // Drain queued commands from callers.
            let pending: Vec<RuntimeCommand> = {
                let mut q = shared.commands.lock().unwrap_or_else(|e| e.into_inner());
                q.drain(..).collect()
            };
            let had_commands = !pending.is_empty();
            for cmd in pending {
                apply_command_to_engine(cmd, &mut engine, &shared);
            }

            drain_native_mic(&mut engine, &shared);

            // Handle explicit reconnect request via reconnect_policy.
            if shared.reconnect_requested.swap(false, Ordering::AcqRel) {
                let decision = engine.evaluate_reconnect(
                    true,
                    false,
                    false,
                    true,
                    false,
                    shared.stop_requested.load(Ordering::Acquire),
                );
                if decision.rebuild {
                    engine.session_mut().request_reconnect();
                    let _ = engine.pump();
                    rebuild = true;
                    break;
                }
            }

            // Perform an initial poll if sync reader needs a read permit.
            let mut fds = [
                PollFd {
                    fd,
                    events: POLLIN,
                    revents: 0,
                },
                PollFd {
                    fd: wake_fd,
                    events: POLLIN,
                    revents: 0,
                },
            ];
            let timeout_ms = if had_commands {
                0
            } else {
                IDLE_POLL_TIMEOUT_MS
            };
            let ready = poll_fds(&mut fds, timeout_ms);
            if shared.stop_requested.load(Ordering::Acquire) {
                break;
            }
            if ready > 0 {
                if fds[1].revents != 0 {
                    shared.wake.drain();
                }
                if fds[0].revents != 0 {
                    engine
                        .session_mut()
                        .io_mut()
                        .note_poll(fds[0].revents as u32);
                    let hup_mask = POLLHUP | POLLERR | POLLNVAL;
                    if (fds[0].revents & hup_mask) != 0 {
                        let mut diag = shared.diag.lock().unwrap_or_else(|e| e.into_inner());
                        let gen = engine.snapshot().session_generation;
                        diag.note_disconnect("fd_hangup", gen, fd as u64, unix_now_ms());
                        hung_up = true;
                        break;
                    }
                }
            }

            let stats = engine.pump();
            let now_ns = shared.clock.now_ns_val();
            if engine.session().state() == SessionState::Streaming {
                let mut diag = shared.diag.lock().unwrap_or_else(|e| e.into_inner());
                diag.note_reconnect_completed(now_ns);
            }
            mirror_engine_snapshot(&engine, &shared, now_ns);

            if engine.session().is_terminal() {
                let stop_req = shared.stop_requested.load(Ordering::Acquire);
                let failure_reason = engine.snapshot().failure;
                let reason = if failure_reason.is_empty() {
                    "session_terminal".to_owned()
                } else {
                    failure_reason
                };
                {
                    let mut diag = shared.diag.lock().unwrap_or_else(|e| e.into_inner());
                    let gen = engine.snapshot().session_generation;
                    diag.note_disconnect(reason, gen, fd as u64, unix_now_ms());
                }
                let decision =
                    engine.evaluate_reconnect(false, false, false, false, hung_up, stop_req);
                if decision.rebuild && !stop_req && !hung_up {
                    rebuild = true;
                }
                break;
            }

            if stats.video_frames > 0 || stats.audio_frames > 0 {
                // Immediately loop to drain any remaining frames queued on the fd.
                let mut quick = [PollFd {
                    fd,
                    events: POLLIN,
                    revents: 0,
                }];
                if poll_fds(&mut quick, 0) > 0 && (quick[0].revents & POLLIN) != 0 {
                    engine
                        .session_mut()
                        .io_mut()
                        .note_poll(quick[0].revents as u32);
                }
            }
        }

        engine.stop();
        let final_now = shared.clock.now_ns_val();
        mirror_engine_snapshot(&engine, &shared, final_now);
        drop(engine);

        if rebuild && !hung_up && !shared.stop_requested.load(Ordering::Acquire) {
            continue 'session;
        }
        break 'session;
    }

    // Notify any pending surface detach waiters.
    {
        let mut ack = shared
            .surface_ack_mutex
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        *ack = ack.wrapping_add(1);
        shared.surface_ack_cv.notify_all();
    }

    shared.worker_exits.fetch_add(1, Ordering::AcqRel);
    {
        let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
        snap.worker_exits = shared.worker_exits.load(Ordering::Acquire);
    }
    shared.running.store(false, Ordering::Release);
}

fn lan_worker_main<V, A, M>(
    shared: Arc<RuntimeShared<V, A, M>>,
    connector: Arc<dyn LanTransportConnector>,
    options: LanConnectOptions,
    config: DeviceSessionConfig,
    cancel: Arc<AtomicBool>,
) where
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    let config_template = SessionConfigTemplate::from_initial(&config);
    let mut cur_options = options;
    let mut last_peer_fingerprint = cur_options.expected_fingerprint.clone();
    let mut last_host_ip = cur_options.host_ip.clone();
    let mut reconnect_attempts: i32 = 0;
    let mut attempt: usize = 0;
    let mut fatal_error: Option<String> = None;

    'connect: loop {
        if shared.lan_stop_requested.load(Ordering::Acquire) || cancel.load(Ordering::Acquire) {
            break;
        }

        let session_config = if attempt == 0 {
            config.clone()
        } else {
            if !last_peer_fingerprint.is_empty() {
                cur_options.expected_fingerprint = last_peer_fingerprint.clone();
                cur_options.pin.clear();
                cur_options.qr_uri.clear();
            }
            if !last_host_ip.is_empty() {
                cur_options.host_ip = last_host_ip.clone();
            }
            let sessions = shared
                .sessions_started
                .fetch_add(1, Ordering::AcqRel)
                .wrapping_add(1);
            let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
            snap.sessions_started = sessions;
            snap.state = "connecting".to_owned();
            snap.transport = "lan_connecting".to_owned();
            snap.lan_error.clear();
            drop(snap);
            config_template.rebuild(&shared)
        };
        attempt = attempt.saturating_add(1);

        let wake_shared = Arc::downgrade(&shared);
        let wake_fn: Arc<dyn Fn() + Send + Sync> = Arc::new(move || {
            if let Some(s) = wake_shared.upgrade() {
                s.wake.signal();
            }
        });
        let media = {
            let backends = shared.backends.lock().unwrap_or_else(|e| e.into_inner());
            LanRuntimeMedia {
                config: session_config,
                clock: shared.clock.clone(),
                decoder: Box::new(SharedVideoDecoder(Arc::clone(&backends.decoder))),
                audio: Box::new(SharedAudioOutput(Arc::clone(&backends.audio))),
                wake_fn: Some(wake_fn),
            }
        };
        let mut session = match connector.connect(&cur_options, &cancel, media) {
            Ok(s) => s,
            Err(err) => {
                fatal_error = Some(err);
                break 'connect;
            }
        };

        if let Some(engine) = session.mobile_engine() {
            initialize_engine(engine, &shared);
        }
        {
            let initial_stats = session.stats();
            if !initial_stats.fingerprint.is_empty() {
                last_peer_fingerprint = initial_stats.fingerprint.clone();
            }
            if !initial_stats.ip.is_empty() {
                last_host_ip = initial_stats.ip.clone();
            }
            let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
            snap.state = if session.is_streaming() {
                "streaming".to_owned()
            } else {
                "connecting".to_owned()
            };
            if !initial_stats.ip.is_empty() {
                snap.lan_ip = initial_stats.ip.clone();
            }
            if !initial_stats.host_name.is_empty() {
                snap.lan_host_name = initial_stats.host_name.clone();
            }
            if !initial_stats.fingerprint.is_empty() {
                snap.lan_fingerprint = initial_stats.fingerprint.clone();
            }
            snap.lan_is_usb_ip = initial_stats.is_usb_ip;
            snap.transport = canonical_lan_transport_tag(&initial_stats).to_owned();
        }

        let mut rebuild = false;
        while !shared.lan_stop_requested.load(Ordering::Acquire) && !cancel.load(Ordering::Acquire)
        {
            let pending: Vec<RuntimeCommand> = {
                let mut q = shared.commands.lock().unwrap_or_else(|e| e.into_inner());
                q.drain(..).collect()
            };
            for cmd in pending {
                if let Some(engine) = session.mobile_engine() {
                    apply_command_to_engine(cmd, engine, &shared);
                    continue;
                }
                match cmd {
                    RuntimeCommand::SetSurface(surface) => {
                        let dec_arc = {
                            let backends =
                                shared.backends.lock().unwrap_or_else(|e| e.into_inner());
                            Arc::clone(&backends.decoder)
                        };
                        let mut dec = dec_arc.lock().unwrap_or_else(|e| e.into_inner());
                        let _ = unsafe { dec.set_surface(surface.address as *mut c_void) };
                        drop(dec);
                        if surface.address == 0 {
                            let mut ack = shared
                                .surface_ack_mutex
                                .lock()
                                .unwrap_or_else(|e| e.into_inner());
                            *ack = ack.wrapping_add(1);
                            shared.surface_ack_cv.notify_all();
                        }
                    }
                    RuntimeCommand::SetAudioPlaybackEnabled(enabled) => {
                        if !enabled {
                            let aud_arc = {
                                let backends =
                                    shared.backends.lock().unwrap_or_else(|e| e.into_inner());
                                Arc::clone(&backends.audio)
                            };
                            let mut aud = aud_arc.lock().unwrap_or_else(|e| e.into_inner());
                            aud.reset_buffer();
                        }
                    }
                    RuntimeCommand::SendInput(ev) => {
                        let _ = session.send_input(&ev);
                    }
                    RuntimeCommand::SendPenInput(pen) => {
                        let _ = session.send_pen_input(&pen);
                    }
                    RuntimeCommand::SendTextInput(text) => {
                        let _ = session.send_text_input(&text);
                    }
                    RuntimeCommand::SendClipboardText(text) => {
                        let _ = session.send_clipboard_text(&text);
                    }
                    RuntimeCommand::RequestIdr => {
                        let _ = session.request_idr();
                    }
                    RuntimeCommand::SetWorkMode(mode) => {
                        let _ = session.set_work_mode(mode);
                    }
                    RuntimeCommand::SetStreamQuality(preset, max_mbps) => {
                        let _ = session.set_stream_quality(preset, max_mbps);
                    }
                    RuntimeCommand::SetColorProfile(mode) => {
                        let dr = shared
                            .prefs
                            .lock()
                            .unwrap_or_else(|e| e.into_inner())
                            .dynamic_range_mode;
                        let _ = session.set_color_profile(mode, dr);
                    }
                    RuntimeCommand::SetDynamicRangeMode(dr) => {
                        let mode = shared
                            .prefs
                            .lock()
                            .unwrap_or_else(|e| e.into_inner())
                            .color_profile_mode;
                        let _ = session.set_color_profile(mode, dr);
                    }
                    _ => {}
                }
            }

            if let Some(engine) = session.mobile_engine() {
                drain_native_mic(engine, &shared);
            }
            if shared.reconnect_requested.swap(false, Ordering::AcqRel) {
                let stop_req = shared.lan_stop_requested.load(Ordering::Acquire)
                    || cancel.load(Ordering::Acquire);
                let decision = if let Some(engine) = session.mobile_engine() {
                    engine.evaluate_reconnect(true, false, false, true, false, stop_req)
                } else {
                    evaluate_session_rebuild(
                        true,
                        false,
                        false,
                        true,
                        false,
                        stop_req,
                        reconnect_attempts,
                    )
                };
                reconnect_attempts = decision.next_rebuilds;
                if decision.rebuild && !stop_req {
                    if let Some(engine) = session.mobile_engine() {
                        engine.session_mut().request_reconnect();
                        let _ = engine.session_mut().io_mut().flush_tx();
                    }
                    let st = session.stats();
                    if !st.fingerprint.is_empty() {
                        last_peer_fingerprint = st.fingerprint;
                    }
                    if !st.ip.is_empty() {
                        last_host_ip = st.ip;
                    }
                    rebuild = true;
                    break;
                }
            }
            if !session.pump() {
                let st = session.stats();
                if !st.error.is_empty() {
                    fatal_error = Some(st.error);
                }
                break;
            }
            if let Some(engine) = session.mobile_engine() {
                let now_ns = shared.clock.now_ns_val();
                if engine.session().state() == SessionState::Streaming {
                    shared
                        .diag
                        .lock()
                        .unwrap_or_else(|e| e.into_inner())
                        .note_reconnect_completed(now_ns);
                }
                mirror_engine_snapshot(engine, &shared, now_ns);
            }
            let lan_video = session.take_video_frames();
            let lan_audio = session.take_audio_frames();
            if !lan_video.is_empty() || !lan_audio.is_empty() {
                let (dec_arc, aud_arc) = {
                    let backends = shared.backends.lock().unwrap_or_else(|e| e.into_inner());
                    (Arc::clone(&backends.decoder), Arc::clone(&backends.audio))
                };
                if !lan_video.is_empty() {
                    let mut dec = dec_arc.lock().unwrap_or_else(|e| e.into_inner());
                    let mut rendered = 0u64;
                    let mut dropped = 0u64;
                    for frame in &lan_video {
                        if dec.push(&frame.payload, frame.pts_us, frame.keyframe) {
                            rendered = rendered.saturating_add(1);
                        } else {
                            dropped = dropped.saturating_add(1);
                        }
                    }
                    dec.pump();
                    let progress = dec.progress();
                    drop(dec);
                    let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                    snap.frames_received =
                        snap.frames_received.saturating_add(lan_video.len() as u64);
                    snap.frames = snap.frames.saturating_add(rendered);
                    snap.decoder_rendered = snap.decoder_rendered.saturating_add(rendered);
                    snap.decoder_submitted = snap.decoder_submitted.saturating_add(rendered);
                    snap.frames_dropped = snap.frames_dropped.saturating_add(dropped);
                    snap.decoder_dropped = snap.decoder_dropped.saturating_add(dropped);
                    if let Some(d) = progress {
                        snap.decode_avg_ms = d.decode_avg_ms;
                        snap.decoder_keyframes_rendered = d.keyframes_rendered;
                        snap.decoder_waiting_for_keyframe = d.waiting_for_keyframe;
                        snap.decoder_deferred_idr_pending = d.deferred_idr_pending;
                        snap.decoder_waiting_keyframe_drops = d.waiting_keyframe_drops;
                    }
                    let (rx_total, rend_total) = (snap.frames_received, snap.frames);
                    drop(snap);
                    let now = shared.clock.now_ns_val();
                    let mut diag = shared.diag.lock().unwrap_or_else(|e| e.into_inner());
                    diag.observe_receive(rx_total, now);
                    diag.observe_submit(rend_total, now);
                    diag.observe_render(rend_total, now);
                    if let Some(d) = progress {
                        diag.observe_keyframes(d.keyframes_rendered, now);
                        diag.observe_idr_reject(d.idr_cooldown_rejects, now);
                        diag.observe_decoder_observation_counters(
                            d.waiting_keyframe_drops,
                            d.queue_overflow_drops,
                            d.keyframe_superseded_drops,
                            now,
                        );
                        diag.observe_decoder_jitter(d.jitter);
                        diag.observe_decoder_queue_metrics(
                            d.queue_wait_avg_ms,
                            d.queue_wait_max_ms,
                            d.queue_depth_max,
                            d.win_queue_wait_max_ms,
                        );
                    }
                }
                if !lan_audio.is_empty() {
                    let audio_enabled = shared
                        .prefs
                        .lock()
                        .unwrap_or_else(|e| e.into_inner())
                        .audio_enabled;
                    if audio_enabled {
                        let mut aud = aud_arc.lock().unwrap_or_else(|e| e.into_inner());
                        for frame in &lan_audio {
                            if aud.open(frame.sample_rate_hz, frame.channels) {
                                aud.push(&frame.data);
                            }
                        }
                    }
                }
            }
            for text in session.take_clipboard_texts() {
                shared.push_inbound_clipboard(&text);
            }
            let stats = session.stats();
            if !stats.fingerprint.is_empty() {
                last_peer_fingerprint = stats.fingerprint.clone();
            }
            if !stats.ip.is_empty() {
                last_host_ip = stats.ip.clone();
            }
            let now_ns = shared.clock.now_ns_val();
            {
                let mut diag = shared.diag.lock().unwrap_or_else(|e| e.into_inner());
                diag.observe_udp_bytes(
                    stats.udp_bytes_received,
                    stats.udp_data_bytes_received,
                    stats.udp_fec_bytes_received,
                    now_ns,
                );
                diag.observe_udp_datagrams(
                    stats.udp_datagrams_received,
                    stats.udp_datagrams_accepted,
                );
                diag.observe_tcp_bytes(
                    stats.tcp_video_bytes_received,
                    stats.tcp_bytes_received,
                    stats.tcp_fallback_frames,
                    now_ns,
                );
                diag.observe_tcp_extra(stats.tcp_bytes_sent, stats.tcp_video_frames, now_ns);
                diag.observe_lan_bitrate_kbps(stats.bitrate_kbps);
                diag.observe_unrecoverable(stats.unrecoverable, now_ns);
            }
            {
                let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                if session.is_streaming() {
                    snap.state = "streaming".to_owned();
                }
                snap.transport = canonical_lan_transport_tag(&stats).to_owned();
                snap.lan_is_usb_ip = stats.is_usb_ip;
                snap.lan_ip = stats.ip;
                snap.lan_host_name = stats.host_name;
                snap.lan_fingerprint = stats.fingerprint;
                snap.lan_rtt_ms = if stats.rtt_ms >= 0.0 {
                    stats.rtt_ms
                } else if snap.link_rtt_ms >= 0.0 {
                    snap.link_rtt_ms
                } else {
                    -1.0
                };
                snap.lan_loss_pct = stats.loss_pct;
                snap.lan_fec_recovered = stats.fec_recovered;
                snap.lan_unrecoverable = stats.unrecoverable;
                snap.lan_bitrate_kbps = stats.bitrate_kbps;
                if !stats.error.is_empty() {
                    snap.lan_error = stats.error;
                }
            }
            #[cfg(unix)]
            {
                const POLLOUT: c_short = 0x0004;
                let wake_fd = shared.wake.poll_fd();
                let tcp_fd = session.tcp_poll_fd().unwrap_or(-1);
                let pending_tx = session.has_pending_tx();
                let mut fds = [
                    PollFd {
                        fd: wake_fd,
                        events: POLLIN,
                        revents: 0,
                    },
                    PollFd {
                        fd: tcp_fd,
                        events: POLLIN | if pending_tx { POLLOUT } else { 0 },
                        revents: 0,
                    },
                ];
                let nfds = if tcp_fd >= 0 { 2 } else { 1 };
                let timeout_ms = if pending_tx {
                    1
                } else {
                    LAN_IDLE_SLEEP_MS as c_int
                };
                let _ = poll_fds(&mut fds[..nfds], timeout_ms);
                shared.wake.drain();
            }
            #[cfg(not(unix))]
            thread::sleep(Duration::from_millis(LAN_IDLE_SLEEP_MS));
        }

        session.interrupt();
        drop(session);

        if rebuild
            && !shared.lan_stop_requested.load(Ordering::Acquire)
            && !cancel.load(Ordering::Acquire)
        {
            continue 'connect;
        }
        break 'connect;
    }

    // Notify any pending surface detach waiters.
    {
        let mut ack = shared
            .surface_ack_mutex
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        *ack = ack.wrapping_add(1);
        shared.surface_ack_cv.notify_all();
    }

    let stopped_by_user =
        shared.lan_stop_requested.load(Ordering::Acquire) || cancel.load(Ordering::Acquire);
    shared.worker_exits.fetch_add(1, Ordering::AcqRel);
    {
        let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
        if stopped_by_user {
            snap.state = "idle".to_owned();
            snap.transport = TransportKind::None.as_str().to_owned();
            snap.lan_is_usb_ip = false;
        } else {
            if snap.state != "failed" {
                snap.state = "disconnected".to_owned();
            }
            if let Some(err) = fatal_error {
                snap.lan_error = err.clone();
                snap.error = err;
            }
        }
        snap.worker_exits = shared.worker_exits.load(Ordering::Acquire);
    }
    shared.lan_running.store(false, Ordering::Release);
}
