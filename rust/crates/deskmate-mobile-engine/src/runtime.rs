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
use deskmate_protocol::lan_policy::{parse_pairing_uri, LanPairingEndpoint, LanPolicyError};
use deskmate_protocol::lan_transport::EncryptedByteIo;
use deskmate_protocol::protocol::{
    decode_refresh_hz, is_multi_touch_frame_commit, is_multi_touch_frame_event,
    try_coalesce_mouse_input_event, AudioFrame, ClientPlatform, ColorProfileMode,
    DisplayResolution, DynamicRangeMode, InputEvent, InputKind, MicControlCommand, PenInputEvent,
    PenPhase, PixelFormat, StreamQualityPreset, VideoEncoder, WorkMode, K_CLIPBOARD_MAX_UTF8_BYTES,
    K_INPUT_FLAG_FRAME_COMMIT, K_KEY_FLAG_RELEASE_ALL, K_MAX_CAPABILITY_ITEMS,
    K_MAX_TEXT_INPUT_BYTES, K_MIC_CONTROL_FLAG_PERMISSION_DENIED, K_MOUSE_ACTION_RELEASE_ALL,
};
use deskmate_protocol::session::{
    session_failure_name, DeviceSessionConfig, SessionCommandStatus, SessionFailure, SessionState,
};
use deskmate_transport::input_frames::TouchSample;
use deskmate_transport::lan_socket::TcpByteIo;
use deskmate_transport::performance_diagnostics::RecoveryRequestSource;

use crate::engine::MobileEngine;
use crate::engine_state::{ClipboardCallback, InputResyncFlags, TransportKind};
use crate::media::{AudioOutputBackend, VideoDecoderBackend, VideoProgress};
use crate::mic_abi::{MicState, NativeMicCapturer};
use crate::mic_lifecycle::PcmCallback;
use crate::mic_pcm_ring::MicPcmRing;
use crate::reconnect_policy::{evaluate_session_rebuild, RenderStallDecision};
use crate::runtime_diag::{
    serialize_unified_snapshot_json, MobilePerformanceDiagnostics, RuntimeSnapshotFields,
};
use crate::runtime_lan::TransportLanConnector;
use crate::runtime_touch::DisplayTouchController;

#[cfg(unix)]
use crate::fd_byte_io::{
    poll_fds, PollFd, SharedFdByteIo, POLLERR, POLLHUP, POLLIN, POLLNVAL, READER_STOP_TIMEOUT,
};
#[cfg(unix)]
use std::os::fd::{AsRawFd, OwnedFd};

const MAX_CLIPBOARD_INBOUND_QUEUE: usize = 16;
const SURFACE_DETACH_WAIT_MS: u64 = 500;
const WORKER_STOP_TIMEOUT: Duration = Duration::from_millis(250);
const MIC_NONBLOCKING_CLOSE_WAIT: Duration = Duration::from_millis(25);
#[cfg(unix)]
const IDLE_POLL_TIMEOUT_MS: c_int = 15;
const LAN_IDLE_SLEEP_MS: u64 = 5;
const LAN_AUTO_RECONNECT_MAX_ATTEMPTS: i32 = 3;
// Matches pre-migration C++ (12 * 50ms) so the host finishes tearing down the prior socket.
const LAN_AUTO_RECONNECT_BACKOFF_MS: u64 = 600;

/// Lock-free stop handle that can signal an active runtime even while another
/// thread is executing `stop()` or `start_lan_with_config()`.
#[derive(Clone)]
pub struct RuntimeStopHandle {
    stop_fn: Arc<dyn Fn() + Send + Sync>,
}

impl RuntimeStopHandle {
    pub fn request_stop(&self) {
        (self.stop_fn)();
    }
}

struct ManagedWorker {
    generation: u64,
    stop: Arc<AtomicBool>,
    done: Arc<(Mutex<bool>, Condvar)>,
    handle: JoinHandle<()>,
}

struct WorkerDoneGuard(Arc<(Mutex<bool>, Condvar)>);

impl Drop for WorkerDoneGuard {
    fn drop(&mut self) {
        let (lock, cv) = &*self.0;
        let mut finished = lock.lock().unwrap_or_else(|e| e.into_inner());
        *finished = true;
        cv.notify_all();
    }
}

fn reap_finished_worker(slot: &mut Option<ManagedWorker>) {
    let is_done = slot
        .as_ref()
        .is_some_and(|w| *w.done.0.lock().unwrap_or_else(|e| e.into_inner()));
    if is_done {
        if let Some(w) = slot.take() {
            let _ = w.handle.join();
        }
    }
}

fn is_worker_alive(slot: &Option<ManagedWorker>, running: &AtomicBool) -> bool {
    if running.load(Ordering::Acquire) {
        return true;
    }
    slot.as_ref()
        .is_some_and(|w| !*w.done.0.lock().unwrap_or_else(|e| e.into_inner()))
}

fn is_lan_transport_tag(transport: &str) -> bool {
    matches!(
        transport,
        "lan"
            | "lan_connecting"
            | "lan_tcp"
            | "lan_udp_fec"
            | "lan_usb_ip_tcp"
            | "lan_usb_ip_udp_fec"
    )
}

fn stop_managed_worker(
    worker: Option<ManagedWorker>,
    state_lock: &Mutex<()>,
    active_gen: &AtomicU64,
    running: &AtomicBool,
    wake: &WakeSignal,
    timeout: Duration,
    reaper_name: &'static str,
) -> bool {
    let Some(w) = worker else {
        let _guard = state_lock.lock().unwrap_or_else(|e| e.into_inner());
        running.store(false, Ordering::Release);
        return true;
    };
    w.stop.store(true, Ordering::Release);
    wake.signal();

    let (lock, cv) = &*w.done;
    let deadline = Instant::now() + timeout;
    let finished = {
        let mut done = lock.lock().unwrap_or_else(|e| e.into_inner());
        while !*done {
            let now = Instant::now();
            if now >= deadline {
                break;
            }
            let (next, _) = cv
                .wait_timeout(done, deadline - now)
                .unwrap_or_else(|e| e.into_inner());
            done = next;
        }
        *done
    };

    if finished {
        let _ = w.handle.join();
        let _guard = state_lock.lock().unwrap_or_else(|e| e.into_inner());
        if active_gen.load(Ordering::Acquire) == w.generation {
            running.store(false, Ordering::Release);
        }
        true
    } else {
        // Bump generation under `state_lock` immediately so when the blocked worker
        // eventually unblocks and exits it cannot clobber any newly started session.
        {
            let _guard = state_lock.lock().unwrap_or_else(|e| e.into_inner());
            let _ = active_gen.compare_exchange(
                w.generation,
                w.generation.wrapping_add(1),
                Ordering::AcqRel,
                Ordering::Acquire,
            );
            running.store(false, Ordering::Release);
        }
        let handle = w.handle;
        let _ = thread::Builder::new()
            .name(reaper_name.to_owned())
            .spawn(move || {
                let _ = handle.join();
            });
        false
    }
}

#[cfg(unix)]
fn is_usb_current<V, A, M>(shared: &RuntimeShared<V, A, M>, worker_gen: u64) -> bool {
    shared.active_usb_gen.load(Ordering::Acquire) == worker_gen
}

fn is_lan_current<V, A, M>(shared: &RuntimeShared<V, A, M>, worker_gen: u64) -> bool {
    shared.active_lan_gen.load(Ordering::Acquire) == worker_gen
}

fn finish_worker_if_current<V, A, M, F>(
    shared: &RuntimeShared<V, A, M>,
    active_gen: &AtomicU64,
    worker_gen: u64,
    on_commit: F,
) -> bool
where
    M: NativeMicCapturer,
    F: FnOnce(),
{
    let still_current = {
        let _guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
        if active_gen.load(Ordering::Acquire) != worker_gen {
            false
        } else {
            let _ = shared.clear_transient_session_state();
            true
        }
    };
    if !still_current {
        return false;
    }

    // Never hold `state_lock` across potentially blocking `capturer.close_mic()`.
    shared.stop_native_mic_if_current(active_gen, worker_gen);

    // Re-verify generation under `state_lock` before committing exit state so a
    // stale worker unblocking after a timeout/restart cannot clobber a new session.
    let _guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
    if active_gen.load(Ordering::Acquire) != worker_gen {
        return false;
    }
    on_commit();
    true
}

#[cfg(test)]
fn clear_transient_if_current<V, A, M>(
    shared: &RuntimeShared<V, A, M>,
    active_gen: &AtomicU64,
    worker_gen: u64,
) -> bool
where
    M: NativeMicCapturer,
{
    finish_worker_if_current(shared, active_gen, worker_gen, || {})
}

#[cfg(unix)]
fn should_rebuild_on_terminal_failure(
    failure: Option<SessionFailure>,
    hung_up: bool,
    stop_req: bool,
) -> bool {
    if hung_up || stop_req {
        return false;
    }
    matches!(
        failure,
        Some(
            SessionFailure::HelloTimeout
                | SessionFailure::ReadyTimeout
                | SessionFailure::CommittedTimeout
                | SessionFailure::PrepareTimeout
                | SessionFailure::CommitTimeout
                | SessionFailure::InitialIdrTimeout
                | SessionFailure::HeartbeatTimeout
                | SessionFailure::PeerReconnect
                | SessionFailure::InvalidWireData
                | SessionFailure::MalformedControlMessage
                | SessionFailure::UnexpectedMessage
                | SessionFailure::IoError
                | SessionFailure::PrepareFailed
                | SessionFailure::CommitFailed
                | SessionFailure::DisplayError
        )
    )
}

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
    pub auto_reconnect: bool,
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
            auto_reconnect: true,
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
    /// Returns the resolved remote TCP control port of this session, if known.
    fn tcp_port(&self) -> u16 {
        0
    }
    /// Returns the terminal protocol failure reason when `pump()` returns `false`, if known.
    fn terminal_failure(&self) -> Option<SessionFailure> {
        None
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
    SetSurface(RuntimeSurface, u64),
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
        mic_token: u64,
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
    ReportMicPermissionDenied {
        stop_token: u64,
        expected_session_gen: u64,
        expected_request_gen: u64,
    },
    RequestIdr,
}

impl RuntimeCommand {
    const fn is_transient(&self) -> bool {
        matches!(
            self,
            Self::SendInput(_)
                | Self::SendPenInput(_)
                | Self::SendTextInput(_)
                | Self::TouchBarSubscribe { .. }
                | Self::TouchBarAction { .. }
                | Self::SendClipboardText(_)
                | Self::SetMicCaptureGate { .. }
                | Self::RequestMicHotStandby(_)
                | Self::SetMicMuted(_)
                | Self::SendUplinkMicPcm { .. }
                | Self::SendMicControl { .. }
                | Self::ReportMicPermissionDenied { .. }
                | Self::RequestIdr
        )
    }

    const fn is_droppable_on_overflow(&self) -> bool {
        match self {
            Self::SendInput(ev) => {
                crate::engine_state::is_coalescable_input(ev) && !is_multi_touch_frame_event(ev)
            }
            Self::SendPenInput(ev) => !crate::engine_state::is_critical_pen_phase(ev.phase),
            Self::SendUplinkMicPcm { .. } => true,
            _ => false,
        }
    }
}

const MAX_RUNTIME_COMMANDS: usize = 512;
const MAX_PENDING_MULTITOUCH_CONTACTS: usize = 32;
const MIC_AUTO_REOPEN_COOLDOWN_NS: u64 = 500_000_000;

struct QueuedCommand {
    session_epoch: u64,
    command: RuntimeCommand,
}

fn latest_wins_bit(cmd: &RuntimeCommand) -> Option<u32> {
    match cmd {
        RuntimeCommand::SetAudioPlaybackEnabled(_) => Some(0),
        RuntimeCommand::SetWorkMode(_) => Some(1),
        RuntimeCommand::SetStreamQuality(_, _) => Some(2),
        RuntimeCommand::SetColorProfile(_) => Some(3),
        RuntimeCommand::SetDynamicRangeMode(_) => Some(4),
        RuntimeCommand::SetPreferredCodec(_) => Some(5),
        RuntimeCommand::SetPreferredResolution(_, _) => Some(6),
        RuntimeCommand::SetPreferredRefreshHz(_) => Some(7),
        RuntimeCommand::SetClientHdrCapabilities { .. } => Some(8),
        RuntimeCommand::SetClientHevc444Support(_) => Some(9),
        RuntimeCommand::SetBackground(_) => Some(10),
        RuntimeCommand::SetViewport(_, _) => Some(11),
        RuntimeCommand::SetTouchEnabled(_) => Some(12),
        RuntimeCommand::RequestMicHotStandby(_) => Some(13),
        RuntimeCommand::SetMicMuted(_) => Some(14),
        RuntimeCommand::SetMicCaptureGate { .. } => Some(15),
        RuntimeCommand::TouchBarSubscribe { .. } => Some(16),
        RuntimeCommand::ReportMicPermissionDenied { .. } => Some(17),
        RuntimeCommand::RequestIdr => Some(18),
        _ => None,
    }
}

fn compute_latest_wins_mask(q: &VecDeque<QueuedCommand>) -> u32 {
    let mut mask = 0u32;
    for entry in q {
        if let Some(bit) = latest_wins_bit(&entry.command) {
            mask |= 1u32 << bit;
        }
    }
    mask
}

fn find_queued_input_frame_end(q: &VecDeque<QueuedCommand>, start: usize) -> usize {
    if start >= q.len() {
        return q.len();
    }
    let RuntimeCommand::SendInput(first) = &q[start].command else {
        return start + 1;
    };
    if !is_multi_touch_frame_event(first) {
        return start + 1;
    }
    let mut idx = start;
    while idx < q.len() {
        let RuntimeCommand::SendInput(ev) = &q[idx].command else {
            return idx;
        };
        if !is_multi_touch_frame_event(ev) {
            return idx;
        }
        if is_multi_touch_frame_commit(ev) {
            return idx + 1;
        }
        idx += 1;
    }
    q.len()
}

fn queued_range_is_droppable(q: &VecDeque<QueuedCommand>, start: usize, end: usize) -> bool {
    if start >= end || end > q.len() {
        return false;
    }
    (start..end).all(|idx| match &q[idx].command {
        RuntimeCommand::SendInput(ev) => crate::engine_state::is_coalescable_input(ev),
        cmd => cmd.is_droppable_on_overflow(),
    })
}

fn find_droppable_range(q: &VecDeque<QueuedCommand>) -> Option<(usize, usize)> {
    let mut pos = 0;
    while pos < q.len() {
        let end = find_queued_input_frame_end(q, pos);
        if queued_range_is_droppable(q, pos, end) {
            return Some((pos, end));
        }
        pos = end.max(pos + 1);
    }
    None
}

fn count_droppable_slots(q: &VecDeque<QueuedCommand>) -> usize {
    let mut total = 0usize;
    let mut pos = 0usize;
    while pos < q.len() {
        let end = find_queued_input_frame_end(q, pos);
        if queued_range_is_droppable(q, pos, end) {
            total += end - pos;
        }
        pos = end.max(pos + 1);
    }
    total
}

fn find_evictable_critical_range(q: &VecDeque<QueuedCommand>) -> Option<(usize, usize)> {
    // Pass 1: oldest non-terminal SendInput frame or non-terminal SendPenInput.
    let mut pos = 0usize;
    while pos < q.len() {
        let end = find_queued_input_frame_end(q, pos);
        let non_terminal_input = (pos..end).all(|idx| match &q[idx].command {
            RuntimeCommand::SendInput(ev) => !crate::engine_state::is_terminal_input_event(ev),
            RuntimeCommand::SendPenInput(pen) => {
                !crate::engine_state::is_terminal_pen_phase(pen.phase)
            }
            _ => false,
        });
        if non_terminal_input {
            return Some((pos, end));
        }
        pos = end.max(pos + 1);
    }
    // Pass 2: oldest non-input, non-surface-ack transient command.
    for (idx, entry) in q.iter().enumerate() {
        if matches!(
            entry.command,
            RuntimeCommand::SendTextInput(_)
                | RuntimeCommand::TouchBarAction { .. }
                | RuntimeCommand::SendClipboardText(_)
                | RuntimeCommand::SendMicControl { .. }
        ) {
            return Some((idx, idx + 1));
        }
    }
    // Pass 3 (last resort): oldest frame containing no acked SetSurface detach.
    let mut pos = 0usize;
    while pos < q.len() {
        let end = find_queued_input_frame_end(q, pos);
        let has_acked_surface = (pos..end)
            .any(|idx| matches!(&q[idx].command, RuntimeCommand::SetSurface(_, seq) if *seq != 0));
        if !has_acked_surface {
            return Some((pos, end));
        }
        pos = end.max(pos + 1);
    }
    None
}

fn find_input_slice_frame_end(events: &[InputEvent], start: usize) -> usize {
    if start >= events.len() {
        return events.len();
    }
    if !is_multi_touch_frame_event(&events[start]) {
        return start + 1;
    }
    let mut idx = start;
    while idx < events.len() {
        if !is_multi_touch_frame_event(&events[idx]) {
            return idx;
        }
        if is_multi_touch_frame_commit(&events[idx]) {
            return idx + 1;
        }
        idx += 1;
    }
    events.len()
}

struct CommandQueue {
    queue: VecDeque<QueuedCommand>,
    droppable_slots: usize,
    latest_wins_mask: u32,
    pending_multitouch_frame: Vec<InputEvent>,
    pending_multitouch_epoch: u64,
    input_resync: InputResyncFlags,
    pen_resync_pending: bool,
}

impl std::ops::Deref for CommandQueue {
    type Target = VecDeque<QueuedCommand>;

    fn deref(&self) -> &Self::Target {
        &self.queue
    }
}

impl CommandQueue {
    fn new() -> Self {
        Self {
            queue: VecDeque::new(),
            droppable_slots: 0,
            latest_wins_mask: 0,
            pending_multitouch_frame: Vec::new(),
            pending_multitouch_epoch: 0,
            input_resync: InputResyncFlags::default(),
            pen_resync_pending: false,
        }
    }

    fn drain_range(&mut self, start: usize, end: usize, is_droppable: bool) {
        let mut recompute_mask = false;
        for entry in self.queue.drain(start..end) {
            if is_droppable {
                self.droppable_slots = self.droppable_slots.saturating_sub(1);
            } else {
                match &entry.command {
                    RuntimeCommand::SendInput(ev) => self.input_resync.note_evicted(ev),
                    RuntimeCommand::SendPenInput(_) => self.pen_resync_pending = true,
                    other if latest_wins_bit(other).is_some() => recompute_mask = true,
                    _ => {}
                }
            }
        }
        if recompute_mask {
            self.latest_wins_mask = compute_latest_wins_mask(&self.queue);
        }
    }

    fn enqueue_frame(
        &mut self,
        session_epoch: u64,
        frame: impl IntoIterator<Item = RuntimeCommand>,
        frame_len: usize,
        frame_droppable: bool,
    ) {
        if frame_len == 0 {
            return;
        }
        if frame_droppable && self.queue.len() + frame_len > MAX_RUNTIME_COMMANDS {
            let needed = self.queue.len() + frame_len - MAX_RUNTIME_COMMANDS;
            if self.droppable_slots < needed {
                // O(1) shed when saturated with critical/non-droppable commands.
                return;
            }
        }
        while self.queue.len() + frame_len > MAX_RUNTIME_COMMANDS {
            if self.droppable_slots > 0 {
                if let Some((start, end)) = find_droppable_range(&self.queue) {
                    self.drain_range(start, end, true);
                    continue;
                }
                self.droppable_slots = 0;
            }
            if let Some((start, end)) = find_evictable_critical_range(&self.queue) {
                self.drain_range(start, end, false);
            } else {
                break;
            }
        }
        for command in frame {
            if let Some(bit) = latest_wins_bit(&command) {
                self.latest_wins_mask |= 1u32 << bit;
            }
            self.queue.push_back(QueuedCommand {
                session_epoch,
                command,
            });
        }
        if frame_droppable {
            self.droppable_slots = self.droppable_slots.saturating_add(frame_len);
        }
    }

    fn try_coalesce_latest_wins(
        &mut self,
        session_epoch: u64,
        cmd: RuntimeCommand,
    ) -> Option<RuntimeCommand> {
        if let RuntimeCommand::SendInput(ev) = &cmd {
            if ev.kind == InputKind::Mouse {
                if let Some(last) = self.queue.back_mut() {
                    if last.session_epoch == session_epoch {
                        if let RuntimeCommand::SendInput(prev) = &mut last.command {
                            if try_coalesce_mouse_input_event(prev, ev) {
                                return None;
                            }
                        }
                    }
                }
            }
        }
        if let RuntimeCommand::SetSurface(surface, 0) = cmd {
            for entry in self.queue.iter_mut().rev() {
                if let RuntimeCommand::SetSurface(_, existing_seq) = &entry.command {
                    if *existing_seq == 0 && entry.session_epoch == session_epoch {
                        entry.command = RuntimeCommand::SetSurface(surface, 0);
                        return None;
                    }
                    // Do not reorder past an acked detach or a previous session epoch.
                    break;
                }
            }
            return Some(RuntimeCommand::SetSurface(surface, 0));
        }
        let Some(bit) = latest_wins_bit(&cmd) else {
            return Some(cmd);
        };
        if (self.latest_wins_mask & (1u32 << bit)) == 0 {
            return Some(cmd);
        }
        for entry in self.queue.iter_mut().rev() {
            if entry.session_epoch == session_epoch && latest_wins_bit(&entry.command) == Some(bit)
            {
                entry.command = cmd;
                return None;
            }
        }
        Some(cmd)
    }

    fn flush_pending_multitouch(&mut self, force_commit: bool) {
        if self.pending_multitouch_frame.is_empty() {
            return;
        }
        let mut frame = std::mem::take(&mut self.pending_multitouch_frame);
        let epoch = self.pending_multitouch_epoch;
        if force_commit {
            if let Some(last) = frame.last_mut() {
                last.flags |= K_INPUT_FLAG_FRAME_COMMIT;
            }
        }
        let frame_len = frame.len();
        let frame_droppable = frame.iter().all(crate::engine_state::is_coalescable_input);
        self.enqueue_frame(
            epoch,
            frame.into_iter().map(RuntimeCommand::SendInput),
            frame_len,
            frame_droppable,
        );
    }

    fn flush_pending_multitouch_for_epoch(&mut self, current_epoch: u64, force_commit: bool) {
        if !self.pending_multitouch_frame.is_empty()
            && self.pending_multitouch_epoch != current_epoch
        {
            self.pending_multitouch_frame.clear();
            return;
        }
        self.flush_pending_multitouch(force_commit);
    }

    fn enqueue_command(&mut self, session_epoch: u64, cmd: RuntimeCommand) {
        if matches!(
            cmd,
            RuntimeCommand::SendPenInput(_) | RuntimeCommand::SendTextInput(_)
        ) || matches!(&cmd, RuntimeCommand::SetSurface(s, _) if s.address == 0)
        {
            self.flush_pending_multitouch_for_epoch(session_epoch, true);
        }
        let Some(cmd) = self.try_coalesce_latest_wins(session_epoch, cmd) else {
            return;
        };
        let droppable = match &cmd {
            RuntimeCommand::SendInput(ev) => crate::engine_state::is_coalescable_input(ev),
            other => other.is_droppable_on_overflow(),
        };
        self.enqueue_frame(session_epoch, std::iter::once(cmd), 1, droppable);
    }

    /// Stages multi-touch frame contacts until `K_INPUT_FLAG_FRAME_COMMIT` arrives
    /// so single-event callers (like HarmonyOS NAPI) never split a frame or drop
    /// only its commit marker. Returns `true` when the consumer should be woken.
    fn enqueue_single_input(&mut self, session_epoch: u64, ev: InputEvent) -> bool {
        if is_multi_touch_frame_event(&ev) {
            if !self.pending_multitouch_frame.is_empty()
                && self.pending_multitouch_epoch != session_epoch
            {
                self.pending_multitouch_frame.clear();
            }
            if self.pending_multitouch_frame.is_empty() {
                self.pending_multitouch_epoch = session_epoch;
            }
            if self.pending_multitouch_frame.len() >= MAX_PENDING_MULTITOUCH_CONTACTS {
                self.flush_pending_multitouch(true);
                self.pending_multitouch_epoch = session_epoch;
            }
            let commit = is_multi_touch_frame_commit(&ev);
            self.pending_multitouch_frame.push(ev);
            if commit {
                self.flush_pending_multitouch(false);
                return true;
            }
            return false;
        }
        self.flush_pending_multitouch_for_epoch(session_epoch, true);
        self.enqueue_command(session_epoch, RuntimeCommand::SendInput(ev));
        true
    }

    fn drain_all(&mut self) -> (Vec<QueuedCommand>, InputResyncFlags, bool) {
        let items: Vec<QueuedCommand> = self.queue.drain(..).collect();
        self.droppable_slots = 0;
        self.latest_wins_mask = 0;
        let input_resync = std::mem::take(&mut self.input_resync);
        let pen_resync = std::mem::replace(&mut self.pen_resync_pending, false);
        (items, input_resync, pen_resync)
    }

    fn clear_transient(&mut self) {
        self.queue.retain(|entry| !entry.command.is_transient());
        self.droppable_slots = count_droppable_slots(&self.queue);
        self.latest_wins_mask = compute_latest_wins_mask(&self.queue);
        self.pending_multitouch_frame.clear();
        self.pending_multitouch_epoch = 0;
        self.input_resync = InputResyncFlags::default();
        self.pen_resync_pending = false;
    }

    #[cfg(test)]
    fn input_resync_pending(&self) -> bool {
        self.input_resync.any()
    }

    #[cfg(test)]
    fn input_resync_flags(&self) -> InputResyncFlags {
        self.input_resync
    }

    #[cfg(test)]
    fn droppable_slots(&self) -> usize {
        self.droppable_slots
    }

    #[cfg(test)]
    fn pending_multitouch_len(&self) -> usize {
        self.pending_multitouch_frame.len()
    }
}

fn emit_input_resync_events(
    resync: InputResyncFlags,
    timestamp_us: u64,
    mut emit: impl FnMut(InputEvent),
) {
    if resync.touch {
        emit(InputEvent {
            kind: InputKind::TouchCancel,
            timestamp_us,
            ..InputEvent::default()
        });
    }
    if resync.key {
        emit(InputEvent {
            kind: InputKind::Key,
            flags: K_KEY_FLAG_RELEASE_ALL,
            timestamp_us,
            ..InputEvent::default()
        });
    }
    if resync.mouse {
        emit(InputEvent {
            kind: InputKind::Mouse,
            pointer_id: K_MOUSE_ACTION_RELEASE_ALL,
            timestamp_us,
            ..InputEvent::default()
        });
    }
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

struct SharedVideoDecoder<V> {
    inner: Arc<Mutex<V>>,
    active_gen: Arc<AtomicU64>,
    worker_gen: u64,
}

impl<V> SharedVideoDecoder<V> {
    fn is_active(&self) -> bool {
        self.active_gen.load(Ordering::Acquire) == self.worker_gen
    }
}

impl<V: VideoDecoderBackend> VideoDecoderBackend for SharedVideoDecoder<V> {
    unsafe fn open(
        &mut self,
        config: &crate::media::VideoDecoderConfig,
        native_window: *mut c_void,
    ) -> Result<(), String> {
        if !self.is_active() {
            return Err("worker generation superseded".to_owned());
        }
        let mut guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        unsafe { guard.open(config, native_window) }
    }

    unsafe fn set_surface(&mut self, native_window: *mut c_void) -> Result<(), String> {
        if !self.is_active() {
            return Ok(());
        }
        let mut guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        unsafe { guard.set_surface(native_window) }
    }

    fn push(&mut self, access_unit: &[u8], pts_us: i64, keyframe: bool) -> bool {
        if !self.is_active() {
            return false;
        }
        let mut guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        guard.push(access_unit, pts_us, keyframe)
    }

    fn pump(&mut self) {
        if !self.is_active() {
            return;
        }
        let mut guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        guard.pump();
    }

    fn flush(&mut self) -> Result<(), String> {
        if !self.is_active() {
            return Ok(());
        }
        let mut guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        guard.flush()
    }

    fn close(&mut self) {
        if !self.is_active() {
            return;
        }
        let mut guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        guard.close();
    }

    fn consume_keyframe_request(&mut self) -> bool {
        if !self.is_active() {
            return false;
        }
        let mut guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        guard.consume_keyframe_request()
    }

    fn take_recovery_request(&mut self) -> bool {
        if !self.is_active() {
            return false;
        }
        let mut guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        guard.take_recovery_request()
    }

    fn progress(&self) -> Option<VideoProgress> {
        if !self.is_active() {
            return None;
        }
        self.inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .progress()
    }

    fn is_open(&self) -> bool {
        if !self.is_active() {
            return false;
        }
        let guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        guard.is_open()
    }
}

struct SharedAudioOutput<A> {
    inner: Arc<Mutex<A>>,
    active_gen: Arc<AtomicU64>,
    worker_gen: u64,
}

impl<A> SharedAudioOutput<A> {
    fn is_active(&self) -> bool {
        self.active_gen.load(Ordering::Acquire) == self.worker_gen
    }
}

impl<A: AudioOutputBackend> AudioOutputBackend for SharedAudioOutput<A> {
    fn open(&mut self, sample_rate_hz: u32, channels: u8) -> bool {
        if !self.is_active() {
            return false;
        }
        let mut guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        guard.open(sample_rate_hz, channels)
    }

    fn push(&mut self, pcm_data: &[u8]) {
        if !self.is_active() {
            return;
        }
        let mut guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        guard.push(pcm_data);
    }

    fn reset_buffer(&mut self) {
        if !self.is_active() {
            return;
        }
        let mut guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        guard.reset_buffer();
    }

    fn close(&mut self) {
        if !self.is_active() {
            return;
        }
        let mut guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        guard.close();
    }

    fn set_lan_mode(&mut self, lan: bool) {
        if !self.is_active() {
            return;
        }
        self.inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .set_lan_mode(lan);
    }

    fn diagnostics(&self) -> Option<crate::audio_abi::AudioSnapshot> {
        if !self.is_active() {
            return None;
        }
        self.inner
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .diagnostics()
    }

    fn is_open(&self) -> bool {
        if !self.is_active() {
            return false;
        }
        let guard = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        guard.is_open()
    }
}

struct RuntimeBackends<V, A> {
    decoder: Arc<Mutex<V>>,
    audio: Arc<Mutex<A>>,
}

struct NativeMicState<M> {
    capturer: Mutex<M>,
    ring: Arc<MicPcmRing>,
    running: Arc<AtomicBool>,
    opening: AtomicBool,
    callback_token: Arc<AtomicU64>,
    invalidate_epoch: AtomicU64,
    close_reaper_active: AtomicBool,
    pending_close_token: AtomicU64,
    local_muted: Arc<AtomicBool>,
    aec_enabled: AtomicBool,
    hot_standby_requested: AtomicBool,
    last_engine_stop_epoch: AtomicU64,
    bound_session_gen: AtomicU64,
    bound_request_gen: AtomicU64,
    permission_denied: AtomicBool,
    last_auto_reopen_ns: AtomicU64,
    sample_rate_hz: AtomicU32,
    channels: AtomicU8,
    rms_bits: Arc<AtomicU32>,
}

impl<M: NativeMicCapturer> NativeMicState<M> {
    fn new(capturer: M) -> Self {
        Self {
            capturer: Mutex::new(capturer),
            ring: Arc::new(MicPcmRing::new()),
            running: Arc::new(AtomicBool::new(false)),
            opening: AtomicBool::new(false),
            callback_token: Arc::new(AtomicU64::new(0)),
            invalidate_epoch: AtomicU64::new(0),
            close_reaper_active: AtomicBool::new(false),
            pending_close_token: AtomicU64::new(0),
            local_muted: Arc::new(AtomicBool::new(true)),
            aec_enabled: AtomicBool::new(true),
            hot_standby_requested: AtomicBool::new(false),
            last_engine_stop_epoch: AtomicU64::new(0),
            bound_session_gen: AtomicU64::new(0),
            bound_request_gen: AtomicU64::new(0),
            permission_denied: AtomicBool::new(false),
            last_auto_reopen_ns: AtomicU64::new(0),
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

fn clear_snapshot_mic_flags(snap: &mut RuntimeSnapshotFields) {
    snap.mic_active = false;
    snap.mic_requested = false;
    snap.mic_host_ack = false;
    snap.mic_hot_standby = false;
    snap.mic_rms_level = 0.0;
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
    auto_reconnect_enabled: AtomicBool,
    stop_requested: AtomicBool,
    lan_stop_requested: AtomicBool,
    active_usb_gen: Arc<AtomicU64>,
    active_lan_gen: Arc<AtomicU64>,
    // Serializes worker generation transitions and exit state commits.
    // Never hold across blocking waits, joins, or `capturer.close_mic()`.
    state_lock: Mutex<()>,
    active_usb_stop: Mutex<Option<(u64, Arc<AtomicBool>)>>,
    reconnect_requested: AtomicBool,
    surface_generation: AtomicU32,
    surface_window: Mutex<RuntimeSurface>,
    surface_detach_req: AtomicU64,
    surface_ack_mutex: Mutex<u64>,
    surface_ack_cv: Condvar,
    session_epoch: AtomicU64,
    commands: Mutex<CommandQueue>,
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
    mic: NativeMicState<M>,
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

impl<V, A, M> RuntimeShared<V, A, M> {
    fn request_stop(&self) {
        self.stop_requested.store(true, Ordering::Release);
        self.lan_stop_requested.store(true, Ordering::Release);
        if let Some((_, stop)) = self
            .active_usb_stop
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .as_ref()
            .cloned()
        {
            stop.store(true, Ordering::Release);
        }
        if let Some(interrupt) = self
            .active_lan
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .as_ref()
            .cloned()
        {
            interrupt.interrupt();
        }
        self.wake.signal();
    }
}

impl<V, A, M> RuntimeShared<V, A, M>
where
    M: NativeMicCapturer,
{
    fn ack_surface_detach(&self, seq: u64) {
        if seq == 0 {
            return;
        }
        let mut ack = self
            .surface_ack_mutex
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        if seq > *ack {
            *ack = seq;
        }
        self.surface_ack_cv.notify_all();
    }

    fn ack_all_surface_detaches(&self) {
        let target = self.surface_detach_req.load(Ordering::Acquire);
        let mut ack = self
            .surface_ack_mutex
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        if target > *ack {
            *ack = target;
        }
        self.surface_ack_cv.notify_all();
    }

    fn enqueue_surface_command(&self, surface: RuntimeSurface, expect_ack: bool) -> Option<u64> {
        let detach_seq = {
            let mut q = self.commands.lock().unwrap_or_else(|e| e.into_inner());
            let seq = if expect_ack {
                self.surface_detach_req
                    .fetch_add(1, Ordering::AcqRel)
                    .wrapping_add(1)
            } else {
                0
            };
            let session_epoch = self.session_epoch.load(Ordering::Acquire);
            q.enqueue_command(session_epoch, RuntimeCommand::SetSurface(surface, seq));
            (seq != 0).then_some(seq)
        };
        self.wake.signal();
        detach_seq
    }

    fn enqueue_command(&self, cmd: RuntimeCommand) {
        {
            let mut q = self.commands.lock().unwrap_or_else(|e| e.into_inner());
            let session_epoch = self.session_epoch.load(Ordering::Acquire);
            q.enqueue_command(session_epoch, cmd);
        }
        self.wake.signal();
    }

    fn enqueue_single_input(&self, ev: InputEvent) {
        let should_wake = {
            let mut q = self.commands.lock().unwrap_or_else(|e| e.into_inner());
            let session_epoch = self.session_epoch.load(Ordering::Acquire);
            q.enqueue_single_input(session_epoch, ev)
        };
        if should_wake {
            self.wake.signal();
        }
    }

    fn clear_transient_session_state(&self) -> u64 {
        let next_epoch = {
            let mut q = self.commands.lock().unwrap_or_else(|e| e.into_inner());
            let next_epoch = self
                .session_epoch
                .fetch_add(1, Ordering::AcqRel)
                .wrapping_add(1);
            q.clear_transient();
            next_epoch
        };
        {
            let mut clip = self
                .clipboard_inbound
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            clip.clear();
        }
        self.mic
            .hot_standby_requested
            .store(false, Ordering::Release);
        self.mic.bound_session_gen.store(0, Ordering::Release);
        self.mic.bound_request_gen.store(0, Ordering::Release);
        self.mic.last_engine_stop_epoch.store(0, Ordering::Release);
        self.mic.invalidate_epoch.fetch_add(1, Ordering::SeqCst);
        self.mic.ring.clear();
        self.mic.set_rms(0.0);
        {
            let mut touch = self.touch.lock().unwrap_or_else(|e| e.into_inner());
            touch.reset();
        }
        next_epoch
    }

    fn invalidate_native_mic_state(&self) {
        self.mic
            .hot_standby_requested
            .store(false, Ordering::Release);
        self.mic.bound_session_gen.store(0, Ordering::Release);
        self.mic.bound_request_gen.store(0, Ordering::Release);
        self.mic.invalidate_epoch.fetch_add(1, Ordering::SeqCst);
        self.mic.callback_token.fetch_add(1, Ordering::SeqCst);
        self.mic.running.store(false, Ordering::SeqCst);
        self.mic.ring.clear();
        self.mic.set_rms(0.0);
    }

    fn stop_native_mic(&self) {
        self.stop_native_mic_inner(None);
    }

    fn stop_native_mic_if_current(&self, active_gen: &AtomicU64, worker_gen: u64) {
        self.stop_native_mic_inner(Some((active_gen, worker_gen)));
    }

    fn stop_native_mic_if_token(&self, expected_token: u64) {
        let Ok(prev) = self.mic.callback_token.compare_exchange(
            expected_token,
            expected_token.wrapping_add(1),
            Ordering::SeqCst,
            Ordering::SeqCst,
        ) else {
            return;
        };
        let stop_token = prev.wrapping_add(1);
        self.mic.bound_session_gen.store(0, Ordering::Release);
        self.mic.bound_request_gen.store(0, Ordering::Release);
        self.mic.invalidate_epoch.fetch_add(1, Ordering::SeqCst);
        self.mic.running.store(false, Ordering::SeqCst);
        self.mic.ring.clear();
        self.mic.set_rms(0.0);
        {
            let mut snap = self.snapshot.lock().unwrap_or_else(|e| e.into_inner());
            snap.mic_active = false;
            snap.mic_rms_level = 0.0;
        }
        self.close_native_mic_if_current(None, stop_token);
    }

    fn close_native_mic_if_current(&self, gen_guard: Option<(&AtomicU64, u64)>, stop_token: u64) {
        let mut capturer = self.mic.capturer.lock().unwrap_or_else(|e| e.into_inner());
        if let Some((active_gen, worker_gen)) = gen_guard {
            if active_gen.load(Ordering::Acquire) != worker_gen {
                // Superseded before acquiring the capturer lock; leave the new session's mic alone.
                return;
            }
        }
        if self.mic.callback_token.load(Ordering::SeqCst) != stop_token {
            // Superseded by a newer `start_native_mic()` or stop; do not close the new mic.
            return;
        }
        capturer.close_mic();
        self.mic.running.store(false, Ordering::SeqCst);
        self.mic.ring.clear();
        self.mic.set_rms(0.0);
        let mut snap = self.snapshot.lock().unwrap_or_else(|e| e.into_inner());
        snap.mic_active = false;
        snap.mic_rms_level = 0.0;
    }

    fn stop_native_mic_inner(&self, gen_guard: Option<(&AtomicU64, u64)>) {
        let stop_token = if let Some((active_gen, worker_gen)) = gen_guard {
            let _state_guard = self.state_lock.lock().unwrap_or_else(|e| e.into_inner());
            if active_gen.load(Ordering::Acquire) != worker_gen {
                return;
            }
            // Invalidate active callbacks and any in-flight `start_native_mic` while still
            // holding `state_lock`, before a newer generation can allocate a token.
            self.mic.bound_session_gen.store(0, Ordering::Release);
            self.mic.bound_request_gen.store(0, Ordering::Release);
            self.mic.invalidate_epoch.fetch_add(1, Ordering::SeqCst);
            let tok = self
                .mic
                .callback_token
                .fetch_add(1, Ordering::SeqCst)
                .wrapping_add(1);
            self.mic.running.store(false, Ordering::SeqCst);
            self.mic.ring.clear();
            self.mic.set_rms(0.0);
            tok
        } else {
            self.mic.bound_session_gen.store(0, Ordering::Release);
            self.mic.bound_request_gen.store(0, Ordering::Release);
            self.mic.invalidate_epoch.fetch_add(1, Ordering::SeqCst);
            let tok = self
                .mic
                .callback_token
                .fetch_add(1, Ordering::SeqCst)
                .wrapping_add(1);
            self.mic.running.store(false, Ordering::SeqCst);
            self.mic.ring.clear();
            self.mic.set_rms(0.0);
            tok
        };
        self.close_native_mic_if_current(gen_guard, stop_token);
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
            let session_epoch = self.session_epoch.load(Ordering::Acquire);
            q.flush_pending_multitouch_for_epoch(session_epoch, true);
            let mut pos = 0usize;
            while pos < events.len() {
                let end = find_input_slice_frame_end(&events, pos);
                let frame = &events[pos..end];
                let frame_droppable = frame.iter().all(crate::engine_state::is_coalescable_input);
                q.enqueue_frame(
                    session_epoch,
                    frame.iter().copied().map(RuntimeCommand::SendInput),
                    frame.len(),
                    frame_droppable,
                );
                pos = end;
            }
        }
        self.wake.signal();
        true
    }
}

struct LifecycleWorkers {
    worker: Option<ManagedWorker>,
    lan_worker: Option<ManagedWorker>,
}

/// Complete multi-threaded mobile session runtime for Android and HarmonyOS.
pub struct MobileSessionRuntime<V, A, M = NoopMicCapturer>
where
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    shared: Arc<RuntimeShared<V, A, M>>,
    lifecycle: Mutex<LifecycleWorkers>,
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
                auto_reconnect_enabled: AtomicBool::new(true),
                stop_requested: AtomicBool::new(false),
                lan_stop_requested: AtomicBool::new(false),
                active_usb_gen: Arc::new(AtomicU64::new(0)),
                active_lan_gen: Arc::new(AtomicU64::new(0)),
                state_lock: Mutex::new(()),
                active_usb_stop: Mutex::new(None),
                reconnect_requested: AtomicBool::new(false),
                surface_generation: AtomicU32::new(0),
                surface_window: Mutex::new(RuntimeSurface::default()),
                surface_detach_req: AtomicU64::new(0),
                surface_ack_mutex: Mutex::new(0),
                surface_ack_cv: Condvar::new(),
                session_epoch: AtomicU64::new(1),
                commands: Mutex::new(CommandQueue::new()),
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
                mic: NativeMicState::new(mic_capturer),
                sessions_started: AtomicU64::new(0),
                worker_exits: AtomicU64::new(0),
            }),
            lifecycle: Mutex::new(LifecycleWorkers {
                worker: None,
                lan_worker: None,
            }),
        }
    }

    #[must_use]
    pub fn stop_handle(&self) -> RuntimeStopHandle {
        let shared = Arc::clone(&self.shared);
        RuntimeStopHandle {
            stop_fn: Arc::new(move || shared.request_stop()),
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
    pub fn start_usb(&self, fd: c_int, config: DeviceSessionConfig) -> Result<(), String> {
        self.start_usb_impl(fd, None, config)
    }

    #[cfg(unix)]
    pub fn start_usb_owned(&self, fd: OwnedFd, config: DeviceSessionConfig) -> Result<(), String> {
        self.start_usb_impl(fd.as_raw_fd(), Some(fd), config)
    }

    #[cfg(unix)]
    fn start_usb_impl(
        &self,
        fd: c_int,
        owner: Option<OwnedFd>,
        config: DeviceSessionConfig,
    ) -> Result<(), String> {
        if fd < 0 {
            return Err("invalid accessory fd".to_owned());
        }
        let mut workers = self.lifecycle.lock().unwrap_or_else(|e| e.into_inner());
        if self.shared.running.load(Ordering::Acquire) {
            return Err("session already running".to_owned());
        }
        // Join or reap any previous worker thread without blocking indefinitely.
        if workers.worker.is_some() {
            stop_managed_worker(
                workers.worker.take(),
                &self.shared.state_lock,
                &self.shared.active_usb_gen,
                &self.shared.running,
                &self.shared.wake,
                WORKER_STOP_TIMEOUT,
                "dm-worker-reap",
            );
        }
        self.stop_lan_locked(&mut workers);

        let initial_epoch = self.shared.clear_transient_session_state();
        let worker_stop = Arc::new(AtomicBool::new(false));
        let worker_done = Arc::new((Mutex::new(false), Condvar::new()));
        let worker_gen = {
            let _state_guard = self
                .shared
                .state_lock
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            self.shared.stop_requested.store(false, Ordering::Release);
            self.shared
                .reconnect_requested
                .store(false, Ordering::Release);
            let worker_gen = self
                .shared
                .active_usb_gen
                .fetch_add(1, Ordering::AcqRel)
                .wrapping_add(1);
            *self
                .shared
                .active_usb_stop
                .lock()
                .unwrap_or_else(|e| e.into_inner()) = Some((worker_gen, Arc::clone(&worker_stop)));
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
                snap.failure.clear();
                snap.error.clear();
                snap.rx_bytes = 0;
                snap.tx_bytes = 0;
            }
            worker_gen
        };

        let shared = Arc::clone(&self.shared);
        let stop_for_worker = Arc::clone(&worker_stop);
        let done_for_worker = Arc::clone(&worker_done);
        let join = thread::Builder::new()
            .name("dm-mobile-usb".to_owned())
            .spawn(move || {
                let _done_guard = WorkerDoneGuard(done_for_worker);
                usb_worker_main(
                    shared,
                    worker_gen,
                    stop_for_worker,
                    fd,
                    config,
                    initial_epoch,
                    None,
                );
                drop(owner);
            })
            .map_err(|e| {
                let _state_guard = self
                    .shared
                    .state_lock
                    .lock()
                    .unwrap_or_else(|e| e.into_inner());
                if self.shared.active_usb_gen.load(Ordering::Acquire) == worker_gen {
                    self.shared.running.store(false, Ordering::Release);
                    *self
                        .shared
                        .active_usb_stop
                        .lock()
                        .unwrap_or_else(|e| e.into_inner()) = None;
                }
                format!("failed to spawn USB worker thread: {e}")
            })?;
        workers.worker = Some(ManagedWorker {
            generation: worker_gen,
            stop: worker_stop,
            done: worker_done,
            handle: join,
        });
        Ok(())
    }

    // --- Pluggable LAN session lifecycle ---

    pub fn start_lan(&self, options: LanConnectOptions) -> Result<(), String> {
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
        &self,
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

        let mut workers = self.lifecycle.lock().unwrap_or_else(|e| e.into_inner());
        // Reap any USB worker thread handle that already exited naturally so
        // subsequent LAN stop/teardown never mistakes a dead USB handle for a live owner.
        reap_finished_worker(&mut workers.worker);
        if is_worker_alive(&workers.worker, &self.shared.running) {
            if !options.allow_preempt_usb
                && !options.target_is_usb_ip_hint
                && self.is_usb_streaming()
            {
                return Err("USB session is active".to_owned());
            }
            self.stop_locked(&mut workers);
        }
        self.stop_lan_locked(&mut workers);

        let initial_epoch = self.shared.clear_transient_session_state();
        let cancel = Arc::new(AtomicBool::new(false));
        let done = Arc::new((Mutex::new(false), Condvar::new()));
        let worker_gen = {
            let _state_guard = self
                .shared
                .state_lock
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            self.shared
                .lan_stop_requested
                .store(false, Ordering::Release);
            self.shared
                .reconnect_requested
                .store(false, Ordering::Release);
            let worker_gen = self
                .shared
                .active_lan_gen
                .fetch_add(1, Ordering::AcqRel)
                .wrapping_add(1);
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
                snap.failure.clear();
                snap.error.clear();
                snap.sessions_started = sessions;
            }
            *self
                .shared
                .active_lan
                .lock()
                .unwrap_or_else(|e| e.into_inner()) =
                Some(Arc::new(ActiveLanInterrupt(Arc::clone(&cancel))));
            worker_gen
        };
        let shared = Arc::clone(&self.shared);
        let cancel_for_worker = Arc::clone(&cancel);
        let done_for_worker = Arc::clone(&done);
        let join = thread::Builder::new()
            .name("dm-mobile-lan".to_owned())
            .spawn(move || {
                let _done_guard = WorkerDoneGuard(done_for_worker);
                lan_worker_main(
                    shared,
                    worker_gen,
                    connector,
                    options,
                    config,
                    cancel_for_worker,
                    initial_epoch,
                );
            })
            .map_err(|e| {
                let _state_guard = self
                    .shared
                    .state_lock
                    .lock()
                    .unwrap_or_else(|e| e.into_inner());
                if self.shared.active_lan_gen.load(Ordering::Acquire) == worker_gen {
                    self.shared.lan_running.store(false, Ordering::Release);
                    *self
                        .shared
                        .active_lan
                        .lock()
                        .unwrap_or_else(|e| e.into_inner()) = None;
                }
                format!("failed to spawn LAN worker thread: {e}")
            })?;
        workers.lan_worker = Some(ManagedWorker {
            generation: worker_gen,
            stop: cancel,
            done,
            handle: join,
        });
        Ok(())
    }

    pub fn stop_lan(&self) {
        if let Some(interrupt) = self
            .shared
            .active_lan
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .as_ref()
            .cloned()
        {
            self.shared
                .lan_stop_requested
                .store(true, Ordering::Release);
            interrupt.interrupt();
        }
        let mut workers = self.lifecycle.lock().unwrap_or_else(|e| e.into_inner());
        self.stop_lan_locked(&mut workers);
    }

    fn stop_lan_locked(&self, workers: &mut LifecycleWorkers) {
        // Reap any already-exited USB worker handle before checking live ownership.
        reap_finished_worker(&mut workers.worker);
        let usb_live = is_worker_alive(&workers.worker, &self.shared.running);
        let lan_worker_present = workers.lan_worker.is_some();
        let lan_running = self.shared.lan_running.load(Ordering::Acquire);
        let snap_is_lan = {
            let snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            is_lan_transport_tag(&snap.transport)
        };
        let has_lan_to_stop = lan_worker_present || lan_running || (!usb_live && snap_is_lan);
        // Make redundant `stop_lan()` calls strictly idempotent: never bump
        // `session_epoch` or clear transient queues/mic owned by a live USB session.
        if !has_lan_to_stop {
            return;
        }

        let deadline = Instant::now() + WORKER_STOP_TIMEOUT;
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
        let lan_remaining = deadline.saturating_duration_since(Instant::now());
        stop_managed_worker(
            workers.lan_worker.take(),
            &self.shared.state_lock,
            &self.shared.active_lan_gen,
            &self.shared.lan_running,
            &self.shared.wake,
            lan_remaining,
            "dm-worker-reap",
        );
        *self
            .shared
            .active_lan
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = None;
        // Only tear down shared transient session state, native mic, and LAN snapshot
        // fields when no live USB session owns the runtime.
        if !usb_live {
            let mic_remaining = deadline
                .saturating_duration_since(Instant::now())
                .min(MIC_NONBLOCKING_CLOSE_WAIT);
            self.stop_native_mic_bounded(mic_remaining);
            self.shared.clear_transient_session_state();
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.mic_active = false;
            snap.mic_requested = false;
            snap.mic_host_ack = false;
            snap.mic_hot_standby = false;
            snap.mic_rms_level = 0.0;
            if is_lan_transport_tag(&snap.transport) {
                snap.transport = TransportKind::None.as_str().to_owned();
                snap.lan_is_usb_ip = false;
                if snap.state != "idle" {
                    snap.state = "idle".to_owned();
                }
            }
        }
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
        self.shared.request_stop();
    }

    pub fn stop(&self) {
        self.request_stop();
        let mut workers = self.lifecycle.lock().unwrap_or_else(|e| e.into_inner());
        self.stop_locked(&mut workers);
    }

    fn stop_locked(&self, workers: &mut LifecycleWorkers) {
        self.request_stop();
        let deadline = Instant::now() + WORKER_STOP_TIMEOUT;
        let usb_remaining = deadline.saturating_duration_since(Instant::now());
        let _usb_stopped = stop_managed_worker(
            workers.worker.take(),
            &self.shared.state_lock,
            &self.shared.active_usb_gen,
            &self.shared.running,
            &self.shared.wake,
            usb_remaining,
            "dm-worker-reap",
        );
        let lan_remaining = deadline.saturating_duration_since(Instant::now());
        let _lan_stopped = stop_managed_worker(
            workers.lan_worker.take(),
            &self.shared.state_lock,
            &self.shared.active_lan_gen,
            &self.shared.lan_running,
            &self.shared.wake,
            lan_remaining,
            "dm-worker-reap",
        );
        *self
            .shared
            .active_usb_stop
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = None;
        *self
            .shared
            .active_lan
            .lock()
            .unwrap_or_else(|e| e.into_inner()) = None;
        // Never run a potentially blocking `capturer.close_mic()` synchronously on the
        // `stop()` caller thread, and honor the overall `WORKER_STOP_TIMEOUT` deadline
        // so a timed-out worker does not pay an extra wait on top of 250 ms.
        let mic_remaining = deadline
            .saturating_duration_since(Instant::now())
            .min(MIC_NONBLOCKING_CLOSE_WAIT);
        self.stop_native_mic_bounded(mic_remaining);
        self.shared.clear_transient_session_state();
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

        let expect_ack = addr == 0 && self.is_running();
        let target_ack = self.shared.enqueue_surface_command(surface, expect_ack);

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
        let prev_nonce = config.session_nonce;
        let mut nonce = crate::runtime_abi::next_session_nonce();
        if nonce == prev_nonce {
            nonce = crate::runtime_abi::next_session_nonce();
            if nonce == prev_nonce {
                nonce = prev_nonce.wrapping_add(1).max(1);
            }
        }
        config.session_nonce = nonce;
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

    pub fn set_auto_reconnect(&self, enabled: bool) {
        self.shared
            .auto_reconnect_enabled
            .store(enabled, Ordering::Release);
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
            if is_bg {
                self.shared
                    .mic
                    .hot_standby_requested
                    .store(false, Ordering::Release);
                self.stop_native_mic_nonblocking();
            }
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
        self.shared.enqueue_single_input(event);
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

    #[must_use]
    pub fn peek_clipboard_text_len(&self) -> usize {
        self.shared
            .clipboard_inbound
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .front()
            .map_or(0, String::len)
    }

    // --- Mic Uplink & Native Mic Orchestration ---

    pub fn set_mic_capture_gate(
        &self,
        active: bool,
        expected_session_gen: u64,
        expected_request_gen: u64,
    ) -> bool {
        if active && self.is_running() {
            let snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            if snap.mic_session_gen != 0 {
                let stale_session = expected_session_gen < snap.mic_session_gen;
                let stale_request = expected_session_gen == snap.mic_session_gen
                    && (expected_request_gen < snap.mic_request_gen
                        || (expected_request_gen == snap.mic_request_gen
                            && (!snap.mic_requested || snap.mic_driver_unavailable)));
                if stale_session || stale_request {
                    return false;
                }
            }
        }
        let mic_token = self.shared.mic.callback_token.load(Ordering::Acquire);
        self.shared
            .enqueue_command(RuntimeCommand::SetMicCaptureGate {
                active,
                session_gen: expected_session_gen,
                request_gen: expected_request_gen,
                mic_token,
            });
        true
    }

    pub fn request_mic_hot_standby(&self, enabled: bool) -> bool {
        self.shared
            .mic
            .hot_standby_requested
            .store(enabled, Ordering::Release);
        self.shared
            .enqueue_command(RuntimeCommand::RequestMicHotStandby(enabled));
        true
    }

    #[must_use]
    pub fn is_mic_hot_standby_requested(&self) -> bool {
        self.shared
            .mic
            .hot_standby_requested
            .load(Ordering::Acquire)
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
        matches!(
            self.start_native_mic_detailed(sample_rate_hz, channels, aec_ns_enabled, start_muted),
            NativeMicStartOutcome::Started
        )
    }

    pub fn start_native_mic_detailed(
        &self,
        sample_rate_hz: u32,
        channels: u8,
        aec_ns_enabled: bool,
        start_muted: bool,
    ) -> NativeMicStartOutcome {
        self.shared
            .mic
            .permission_denied
            .store(false, Ordering::Release);
        self.shared
            .mic
            .last_auto_reopen_ns
            .store(0, Ordering::Release);
        start_native_mic_inner(
            &self.shared,
            sample_rate_hz,
            channels,
            aec_ns_enabled,
            Some(start_muted),
            None,
        )
    }

    pub fn stop_native_mic(&self) {
        self.shared.stop_native_mic();
    }

    fn stop_native_mic_nonblocking(&self) -> u64 {
        self.stop_native_mic_bounded(MIC_NONBLOCKING_CLOSE_WAIT)
    }

    fn stop_native_mic_bounded(&self, wait_timeout: Duration) -> u64 {
        fn store_max_token(slot: &AtomicU64, token: u64) {
            let mut cur = slot.load(Ordering::SeqCst);
            while token > cur {
                match slot.compare_exchange_weak(cur, token, Ordering::SeqCst, Ordering::SeqCst) {
                    Ok(_) => break,
                    Err(actual) => cur = actual,
                }
            }
        }

        struct DoneNotifier(Option<Arc<(Mutex<bool>, Condvar)>>);
        impl DoneNotifier {
            fn notify(&mut self) {
                if let Some(done) = self.0.take() {
                    let (lock, cv) = &*done;
                    let mut finished = lock.lock().unwrap_or_else(|e| e.into_inner());
                    *finished = true;
                    cv.notify_all();
                }
            }
        }
        impl Drop for DoneNotifier {
            fn drop(&mut self) {
                self.notify();
            }
        }

        struct ResetFlagGuard<V, A, M> {
            shared: Arc<RuntimeShared<V, A, M>>,
            armed: bool,
        }
        impl<V, A, M> Drop for ResetFlagGuard<V, A, M> {
            fn drop(&mut self) {
                if self.armed {
                    self.shared
                        .mic
                        .close_reaper_active
                        .store(false, Ordering::SeqCst);
                }
            }
        }

        let mic = &self.shared.mic;
        mic.bound_session_gen.store(0, Ordering::Release);
        mic.bound_request_gen.store(0, Ordering::Release);
        mic.invalidate_epoch.fetch_add(1, Ordering::SeqCst);
        let stop_token = mic
            .callback_token
            .fetch_add(1, Ordering::SeqCst)
            .wrapping_add(1);
        let was_running = mic.running.swap(false, Ordering::SeqCst);
        let was_opening = mic.opening.load(Ordering::SeqCst);
        mic.ring.clear();
        mic.set_rms(0.0);
        {
            let mut snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            snap.mic_active = false;
            snap.mic_rms_level = 0.0;
        }
        // If capture is neither running nor opening (and no close is already pending),
        // invalidation alone guarantees any concurrent `start_native_mic()` will abort or
        // self-close without needing to spawn a reaper thread.
        if !was_running && !was_opening && mic.pending_close_token.load(Ordering::SeqCst) == 0 {
            return stop_token;
        }
        // Always delegate `capturer.close_mic()` off the caller thread so a hung audio
        // backend cannot blow past the stop budget even when `try_lock()` would succeed.
        // Fast backends wake `done` in microseconds; blocked backends detach cleanly at
        // `wait_timeout`. The reaper re-checks `callback_token` so it never closes a mic
        // reopened by a newer `start_native_mic()`.
        store_max_token(&mic.pending_close_token, stop_token);
        if mic
            .close_reaper_active
            .compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst)
            .is_err()
        {
            return stop_token;
        }

        let done = Arc::new((Mutex::new(false), Condvar::new()));
        let done_for_thread = Arc::clone(&done);
        let shared = Arc::clone(&self.shared);
        let spawn_res = thread::Builder::new()
            .name("dm-mic-reap".to_owned())
            .spawn(move || {
                let mut notifier = DoneNotifier(Some(done_for_thread));
                let mut active_guard = ResetFlagGuard {
                    shared: Arc::clone(&shared),
                    armed: true,
                };
                loop {
                    let latest_stop = shared.mic.pending_close_token.load(Ordering::SeqCst);
                    if latest_stop == 0 {
                        notifier.notify();
                        active_guard.armed = false;
                        shared
                            .mic
                            .close_reaper_active
                            .store(false, Ordering::SeqCst);
                        if shared.mic.pending_close_token.load(Ordering::SeqCst) == 0
                            || shared
                                .mic
                                .close_reaper_active
                                .compare_exchange(false, true, Ordering::SeqCst, Ordering::SeqCst)
                                .is_err()
                        {
                            break;
                        }
                        active_guard.armed = true;
                        continue;
                    }
                    {
                        let mut capturer = shared
                            .mic
                            .capturer
                            .lock()
                            .unwrap_or_else(|e| e.into_inner());
                        let latest_stop = shared.mic.pending_close_token.load(Ordering::SeqCst);
                        if latest_stop != 0
                            && shared.mic.callback_token.load(Ordering::SeqCst) == latest_stop
                        {
                            capturer.close_mic();
                            shared.mic.running.store(false, Ordering::SeqCst);
                            shared.mic.ring.clear();
                            shared.mic.set_rms(0.0);
                            let mut snap =
                                shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                            snap.mic_active = false;
                            snap.mic_rms_level = 0.0;
                        }
                        if latest_stop != 0 {
                            let _ = shared.mic.pending_close_token.compare_exchange(
                                latest_stop,
                                0,
                                Ordering::SeqCst,
                                Ordering::SeqCst,
                            );
                        }
                    }
                    notifier.notify();
                }
            });
        if spawn_res.is_err() {
            self.shared
                .mic
                .close_reaper_active
                .store(false, Ordering::SeqCst);
            return stop_token;
        }

        if wait_timeout.is_zero() {
            return stop_token;
        }
        let deadline = Instant::now() + wait_timeout;
        let (lock, cv) = &*done;
        let mut finished = lock.lock().unwrap_or_else(|e| e.into_inner());
        while !*finished {
            let now = Instant::now();
            if now >= deadline {
                break;
            }
            let (next, _) = cv
                .wait_timeout(finished, deadline - now)
                .unwrap_or_else(|e| e.into_inner());
            finished = next;
        }
        stop_token
    }

    pub fn set_native_mic_local_muted(&self, muted: bool) {
        let mic = &self.shared.mic;
        if muted {
            mic.local_muted.store(true, Ordering::Release);
            mic.ring.clear();
            mic.set_rms(0.0);
        } else {
            // Bump ring epoch before unmuting so any pre-mute callback preempted
            // prior to muting cannot leak stale audio once unmuted.
            mic.ring.clear();
            mic.local_muted.store(false, Ordering::Release);
        }
        if let Ok(capturer) = mic.capturer.try_lock() {
            capturer.set_muted(mic.local_muted.load(Ordering::Acquire));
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
        let mic = &self.shared.mic;
        let prev = mic.aec_enabled.swap(enabled, Ordering::AcqRel);
        let running = mic.running.load(Ordering::Acquire);
        let reopen_params = if running && prev != enabled {
            Some((
                mic.sample_rate_hz.load(Ordering::Acquire),
                mic.channels.load(Ordering::Acquire),
                mic.local_muted.load(Ordering::Acquire),
            ))
        } else {
            None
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
        self.shared.mic.rms()
    }

    #[must_use]
    pub fn is_native_mic_running(&self) -> bool {
        self.shared.mic.running.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn is_native_mic_local_muted(&self) -> bool {
        self.shared.mic.local_muted.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn is_native_mic_aec_ns_enabled(&self) -> bool {
        let mic = &self.shared.mic;
        if mic.running.load(Ordering::Acquire) {
            if let Ok(capturer) = mic.capturer.try_lock() {
                return capturer.state().aec_ns_enabled;
            }
        }
        mic.aec_enabled.load(Ordering::Acquire)
    }

    #[must_use]
    pub fn native_mic_needs_reopen(&self) -> bool {
        self.shared
            .mic
            .capturer
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .state()
            .needs_reopen
    }

    pub fn report_mic_permission_denied(&self) {
        let _ = self.report_mic_permission_denied_for_request(0, 0);
    }

    /// Reports mic permission/open failure scoped to `(expected_session_gen, expected_request_gen)`.
    /// When either expected generation is non-zero and the active request has already been
    /// stopped or superseded by a newer Start, returns `false` without clearing the newer
    /// request or stopping its capture.
    pub fn report_mic_permission_denied_for_request(
        &self,
        expected_session_gen: u64,
        expected_request_gen: u64,
    ) -> bool {
        if (expected_session_gen != 0 || expected_request_gen != 0) && self.is_running() {
            let snap = self
                .shared
                .snapshot
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            if snap.mic_session_gen != 0
                && (snap.mic_session_gen != expected_session_gen
                    || snap.mic_request_gen != expected_request_gen
                    || !snap.mic_requested)
            {
                return false;
            }
        }
        self.shared
            .mic
            .permission_denied
            .store(true, Ordering::Release);
        self.shared
            .mic
            .hot_standby_requested
            .store(false, Ordering::Release);
        let stop_token = self.stop_native_mic_nonblocking();
        self.shared
            .enqueue_command(RuntimeCommand::ReportMicPermissionDenied {
                stop_token,
                expected_session_gen,
                expected_request_gen,
            });
        true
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
        8 => Some(InputKind::Mouse),
        _ => None,
    }
}

fn flush_staged_input_frame<I, D, O>(
    frame: &mut Vec<InputEvent>,
    engine: &mut MobileEngine<I, SystemMonotonicClock, D, O>,
) where
    I: ByteIo,
    D: VideoDecoderBackend,
    O: AudioOutputBackend,
{
    if frame.is_empty() {
        return;
    }
    engine.send_input_frame(frame);
    frame.clear();
}

/// Drains a command batch into `engine`, keeping every `K_INPUT_FLAG_MULTI_TOUCH_FRAME`
/// contact group intact via `MobileEngine::send_input_frame` so the second-level
/// engine queue can never accept half a multi-touch frame.
fn apply_pending_commands_to_engine<I, D, O, V, A, M>(
    pending: Vec<QueuedCommand>,
    session_epoch: u64,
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
    let mut input_frame: Vec<InputEvent> = Vec::new();
    for entry in pending {
        if entry.command.is_transient() && entry.session_epoch != session_epoch {
            continue;
        }
        match entry.command {
            RuntimeCommand::SendInput(ev) => {
                if is_multi_touch_frame_event(&ev) {
                    input_frame.push(ev);
                    if is_multi_touch_frame_commit(&ev) {
                        flush_staged_input_frame(&mut input_frame, engine);
                    }
                } else {
                    flush_staged_input_frame(&mut input_frame, engine);
                    engine.send_input(ev);
                }
            }
            other => {
                flush_staged_input_frame(&mut input_frame, engine);
                apply_command_to_engine(other, engine, shared);
            }
        }
    }
    flush_staged_input_frame(&mut input_frame, engine);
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
        RuntimeCommand::SetSurface(surface, detach_seq) => {
            let _ =
                unsafe { engine.set_surface_owned(surface.address as *mut c_void, surface.owner) };
            if surface.address == 0 {
                shared.ack_surface_detach(detach_seq);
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
            // Guard against a stale queued SetBackground(true) killing a mic
            // restarted after a newer foreground transition.
            if bg
                && shared
                    .prefs
                    .lock()
                    .unwrap_or_else(|e| e.into_inner())
                    .background
            {
                shared
                    .mic
                    .hot_standby_requested
                    .store(false, Ordering::Release);
                shared.stop_native_mic();
            }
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
            mic_token,
        } => {
            let applied = engine.set_mic_capture_gate(active, session_gen, request_gen);
            if active && applied {
                shared
                    .mic
                    .bound_session_gen
                    .store(session_gen, Ordering::Release);
                shared
                    .mic
                    .bound_request_gen
                    .store(request_gen, Ordering::Release);
                shared
                    .mic
                    .last_engine_stop_epoch
                    .store(engine.mic().stop_epoch(), Ordering::Release);
            } else if active && !applied {
                // Engine rejected a stale/invalid capture gate binding (e.g. Stop or a
                // newer Start arrived before the command ran). Tear down the mic only if
                // it still matches the token captured when the gate was requested.
                shared.stop_native_mic_if_token(mic_token);
            } else if !active {
                shared.mic.bound_session_gen.store(0, Ordering::Release);
                shared.mic.bound_request_gen.store(0, Ordering::Release);
            }
        }
        RuntimeCommand::RequestMicHotStandby(enabled) => {
            if !enabled {
                let was_standby = engine.mic().telemetry().hot_standby;
                engine.request_mic_hot_standby(false);
                if !shared.mic.hot_standby_requested.load(Ordering::Acquire)
                    && was_standby
                    && !engine.mic().telemetry().requested
                {
                    shared.stop_native_mic();
                }
            } else {
                engine.request_mic_hot_standby(true);
            }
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
        RuntimeCommand::ReportMicPermissionDenied {
            stop_token,
            expected_session_gen,
            expected_request_gen,
        } => {
            let applied = engine.send_mic_control_for_request(
                MicControlCommand::StatusReport as u8,
                K_MIC_CONTROL_FLAG_PERMISSION_DENIED,
                0,
                0,
                expected_session_gen,
                expected_request_gen,
            );
            // Only tear down if the engine confirmed this failure belongs to the current
            // request (or was unscoped) and no newer start_native_mic() superseded
            // `stop_token` while this command was in flight.
            if applied && shared.mic.permission_denied.load(Ordering::Acquire) {
                shared
                    .mic
                    .hot_standby_requested
                    .store(false, Ordering::Release);
                shared.stop_native_mic_if_token(stop_token);
            }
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
        let prev_nonce = config.session_nonce;
        let mut nonce = crate::runtime_abi::next_session_nonce();
        if nonce == prev_nonce {
            nonce = crate::runtime_abi::next_session_nonce();
            if nonce == prev_nonce {
                nonce = prev_nonce.wrapping_add(1).max(1);
            }
        }
        config.session_nonce = nonce;
        config
    }
}

#[must_use]
fn mirror_engine_snapshot<I, D, O, V, A, M>(
    engine: &MobileEngine<I, SystemMonotonicClock, D, O>,
    shared: &RuntimeShared<V, A, M>,
    now_ns: u64,
    wire_bytes: Option<(u64, u64)>,
) -> Option<u64>
where
    I: ByteIo,
    D: VideoDecoderBackend,
    O: AudioOutputBackend,
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    let es = engine.snapshot();
    let (rx_bytes, tx_bytes) = wire_bytes.unwrap_or((es.rx_bytes, es.tx_bytes));
    let decoder = engine.decoder_progress();
    let audio = engine.audio().diagnostics();
    {
        let mut diag = shared.diag.lock().unwrap_or_else(|e| e.into_inner());
        diag.observe_generation(es.session_generation, now_ns);
        diag.observe_stream(u64::from(es.stream_id), now_ns);
        diag.observe_receive(es.frames_received, now_ns);
        diag.observe_submit(decoder.map_or(es.frames, |d| d.submitted), now_ns);
        diag.observe_render(es.frames, now_ns);
        diag.observe_measured_rx_bytes(rx_bytes, now_ns);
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
    let mic_stop_token = prepare_native_mic_reconcile(engine, shared);
    let (mic_active, mic_aec, mic_rms) = (
        shared.mic.running.load(Ordering::Acquire),
        shared.mic.aec_enabled.load(Ordering::Acquire),
        shared.mic.rms(),
    );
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
    snap.rx_bytes = rx_bytes;
    snap.tx_bytes = tx_bytes;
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
    drop(snap);
    mic_stop_token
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
        if prefs.work_mode != WorkMode::ExtendedDisplay {
            engine.set_work_mode(prefs.work_mode);
        }
        if prefs.stream_quality_preset != StreamQualityPreset::Standard
            || prefs.max_bitrate_mbps != 0
        {
            engine.set_stream_quality(prefs.stream_quality_preset, prefs.max_bitrate_mbps);
        }
        if prefs.color_profile_mode != ColorProfileMode::Auto {
            engine.set_color_profile(prefs.color_profile_mode);
        }
        if prefs.dynamic_range_mode != DynamicRangeMode::SDR_8_BIT {
            engine.set_dynamic_range_mode(prefs.dynamic_range_mode);
        }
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
    shared
        .mic
        .last_engine_stop_epoch
        .store(engine.mic().stop_epoch(), Ordering::Release);
}

/// Detailed outcome of attempting to start the native microphone capturer.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum NativeMicStartOutcome {
    /// Native backend opened and capture is running.
    Started,
    /// Open was cancelled/superseded by a concurrent Stop, disconnect, background
    /// transition, or newer start attempt; caller must NOT report a permission error.
    Invalidated,
    /// Underlying backend `open_mic()` genuinely failed while the request was still valid.
    Failed,
}

fn start_native_mic_inner<V, A, M>(
    shared: &Arc<RuntimeShared<V, A, M>>,
    sample_rate_hz: u32,
    channels: u8,
    aec_ns_enabled: bool,
    explicit_muted: Option<bool>,
    expect_running_token: Option<u64>,
) -> NativeMicStartOutcome
where
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    let rate = sample_rate_hz.max(8_000);
    struct OpeningGuard<'a>(&'a AtomicBool);
    impl Drop for OpeningGuard<'_> {
        fn drop(&mut self) {
            self.0.store(false, Ordering::Release);
        }
    }

    let ch = channels.clamp(1, 2);
    let start_invalidate_epoch = shared.mic.invalidate_epoch.load(Ordering::SeqCst);
    if shared
        .prefs
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .background
    {
        return NativeMicStartOutcome::Invalidated;
    }
    let mut capturer = shared
        .mic
        .capturer
        .lock()
        .unwrap_or_else(|e| e.into_inner());
    let mic = &shared.mic;
    if let Some(expected_token) = expect_running_token {
        if !mic.running.load(Ordering::Acquire)
            || mic.permission_denied.load(Ordering::Acquire)
            || mic.callback_token.load(Ordering::Acquire) != expected_token
            || !capturer.state().needs_reopen
        {
            return NativeMicStartOutcome::Invalidated;
        }
    }
    if shared
        .prefs
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .background
        || mic.invalidate_epoch.load(Ordering::SeqCst) != start_invalidate_epoch
    {
        return NativeMicStartOutcome::Invalidated;
    }
    mic.opening.store(true, Ordering::Release);
    let _opening_guard = OpeningGuard(&mic.opening);
    capturer.close_mic();
    mic.running.store(false, Ordering::SeqCst);
    let cb_token = mic
        .callback_token
        .fetch_add(1, Ordering::SeqCst)
        .wrapping_add(1);
    mic.ring.clear();
    mic.sample_rate_hz.store(rate, Ordering::Release);
    mic.channels.store(ch, Ordering::Release);
    mic.aec_enabled.store(aec_ns_enabled, Ordering::Release);
    if let Some(start_muted) = explicit_muted {
        mic.local_muted.store(start_muted, Ordering::Release);
    }
    mic.set_rms(0.0);

    if shared
        .prefs
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .background
        || mic.invalidate_epoch.load(Ordering::SeqCst) != start_invalidate_epoch
    {
        let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
        snap.mic_active = false;
        snap.mic_rms_level = 0.0;
        return NativeMicStartOutcome::Invalidated;
    }

    let shared_weak = Arc::downgrade(shared);
    let ring = Arc::clone(&mic.ring);
    let running = Arc::clone(&mic.running);
    let callback_token = Arc::clone(&mic.callback_token);
    let local_muted = Arc::clone(&mic.local_muted);
    let rms_bits = Arc::clone(&mic.rms_bits);
    let cb: PcmCallback = Arc::new(move |pcm: &[u8], sr: u32, c: u8| {
        let start_epoch = ring.epoch();
        if !running.load(Ordering::Acquire)
            || callback_token.load(Ordering::Acquire) != cb_token
            || local_muted.load(Ordering::Acquire)
        {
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
        if !running.load(Ordering::Acquire)
            || callback_token.load(Ordering::Acquire) != cb_token
            || local_muted.load(Ordering::Acquire)
            || ring.epoch() != start_epoch
        {
            return;
        }
        rms_bits.store(clamped.to_bits(), Ordering::Release);
        let pushed = ring.push_with_epoch(pcm, sr, c, cb_token, start_epoch);
        if pushed > 0 {
            shared.wake.signal();
        }
    });

    let ok = capturer.open_mic(rate, ch, aec_ns_enabled, cb);
    let mut invalidated = mic.callback_token.load(Ordering::SeqCst) != cb_token
        || mic.invalidate_epoch.load(Ordering::SeqCst) != start_invalidate_epoch
        || shared
            .prefs
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .background;
    if ok && !invalidated {
        let effective_muted = mic.local_muted.load(Ordering::Acquire);
        capturer.set_muted(effective_muted);
        // Publish `running = true` before final SeqCst revalidation so any concurrent
        // invalidator either forces rollback here or observes `running == true` and
        // returns a `stop_token` to close the capturer.
        mic.running.store(true, Ordering::SeqCst);
        if mic.callback_token.load(Ordering::SeqCst) != cb_token
            || mic.invalidate_epoch.load(Ordering::SeqCst) != start_invalidate_epoch
        {
            invalidated = true;
            mic.running.store(false, Ordering::SeqCst);
        } else {
            let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
            if mic.running.load(Ordering::Acquire)
                && mic.callback_token.load(Ordering::Acquire) == cb_token
                && mic.invalidate_epoch.load(Ordering::Acquire) == start_invalidate_epoch
            {
                snap.mic_active = true;
                snap.mic_aec_ns_enabled = aec_ns_enabled;
                snap.mic_muted = effective_muted;
            }
            return NativeMicStartOutcome::Started;
        }
    }
    if ok && invalidated {
        // Concurrent stop/reconcile/background invalidated this open while it was running;
        // close the backend before releasing `capturer` so runtime and backend stay aligned.
        capturer.close_mic();
    }
    mic.running.store(false, Ordering::SeqCst);
    if !invalidated {
        mic.callback_token.fetch_add(1, Ordering::SeqCst);
    }
    mic.ring.clear();
    mic.set_rms(0.0);
    let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
    snap.mic_active = false;
    snap.mic_rms_level = 0.0;
    if invalidated {
        NativeMicStartOutcome::Invalidated
    } else {
        NativeMicStartOutcome::Failed
    }
}

fn maybe_reopen_native_mic<V, A, M>(shared: &Arc<RuntimeShared<V, A, M>>) -> bool
where
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    let mic = &shared.mic;
    if !mic.running.load(Ordering::Acquire) || mic.permission_denied.load(Ordering::Acquire) {
        return false;
    }
    let now_ns = shared.clock.now_ns_val();
    let last = mic.last_auto_reopen_ns.load(Ordering::Acquire);
    if last != 0 && now_ns.saturating_sub(last) < MIC_AUTO_REOPEN_COOLDOWN_NS {
        return false;
    }
    let needs_reopen = match mic.capturer.try_lock() {
        Ok(capturer) => capturer.state().needs_reopen,
        Err(_) => return false,
    };
    if !needs_reopen {
        return false;
    }
    let observed_token = mic.callback_token.load(Ordering::Acquire);
    if !mic.running.load(Ordering::Acquire) || mic.permission_denied.load(Ordering::Acquire) {
        return false;
    }
    mic.last_auto_reopen_ns
        .store(now_ns.max(1), Ordering::Release);
    let rate = mic.sample_rate_hz.load(Ordering::Acquire).max(8_000);
    let ch = mic.channels.load(Ordering::Acquire).clamp(1, 2);
    let aec = mic.aec_enabled.load(Ordering::Acquire);
    matches!(
        start_native_mic_inner(shared, rate, ch, aec, None, Some(observed_token)),
        NativeMicStartOutcome::Started
    )
}

/// Evaluates native mic reconciliation without locking `mic.capturer`.
///
/// Safe to invoke under `state_lock`. If teardown of the native audio backend is
/// required, this atomically invalidates callbacks/flags/ring/snapshot state and
/// returns `Some(stop_token)` so the caller executes `close_native_mic_if_current`
/// strictly outside `state_lock`.
#[must_use]
fn prepare_native_mic_reconcile<I, D, O, V, A, M>(
    engine: &MobileEngine<I, SystemMonotonicClock, D, O>,
    shared: &RuntimeShared<V, A, M>,
) -> Option<u64>
where
    I: ByteIo,
    D: VideoDecoderBackend,
    O: AudioOutputBackend,
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    let mic = &shared.mic;
    let tel = engine.mic().telemetry();
    let engine_stop_epoch = engine.mic().stop_epoch();
    let prev_stop_epoch = mic
        .last_engine_stop_epoch
        .swap(engine_stop_epoch, Ordering::AcqRel);
    let stop_epoch_changed = engine_stop_epoch != prev_stop_epoch;
    let bound_session_gen = mic.bound_session_gen.load(Ordering::Acquire);
    let bound_request_gen = mic.bound_request_gen.load(Ordering::Acquire);
    let bound_gen_mismatch = !tel.hot_standby
        && bound_session_gen != 0
        && (bound_session_gen != tel.session_gen || bound_request_gen != tel.request_gen);
    let is_bg = shared
        .prefs
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .background;
    let session_state = engine.session().state();
    let session_ended = matches!(
        session_state,
        SessionState::Idle | SessionState::Stopped | SessionState::Failed
    );
    let bound_unrequested = bound_session_gen != 0 && !tel.requested && !tel.hot_standby;
    let should_stop = is_bg
        || tel.driver_unavailable
        || session_ended
        || stop_epoch_changed
        || bound_gen_mismatch
        || bound_unrequested;
    if should_stop {
        if !tel.hot_standby
            && (stop_epoch_changed
                || bound_gen_mismatch
                || is_bg
                || tel.driver_unavailable
                || session_ended)
        {
            mic.hot_standby_requested.store(false, Ordering::Release);
        }
        mic.bound_session_gen.store(0, Ordering::Release);
        mic.bound_request_gen.store(0, Ordering::Release);
        // Always bump invalidation epoch and callback token even when `running == false`,
        // so an in-flight `capturer.open_mic()` cannot transition to `running = true`
        // after Stop/DriverUnavailable/background/session-end has been observed.
        mic.invalidate_epoch.fetch_add(1, Ordering::SeqCst);
        let stop_token = mic
            .callback_token
            .fetch_add(1, Ordering::SeqCst)
            .wrapping_add(1);
        if mic.running.load(Ordering::SeqCst) {
            mic.running.store(false, Ordering::SeqCst);
            mic.ring.clear();
            mic.set_rms(0.0);
            let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
            snap.mic_active = false;
            snap.mic_rms_level = 0.0;
            return Some(stop_token);
        } else if !mic.ring.is_empty() || mic.opening.load(Ordering::Acquire) {
            mic.ring.clear();
            mic.set_rms(0.0);
            let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
            snap.mic_active = false;
            snap.mic_rms_level = 0.0;
        }
    }
    None
}

#[cfg(test)]
fn reconcile_native_mic_with_engine<I, D, O, V, A, M>(
    engine: &MobileEngine<I, SystemMonotonicClock, D, O>,
    shared: &RuntimeShared<V, A, M>,
) where
    I: ByteIo,
    D: VideoDecoderBackend,
    O: AudioOutputBackend,
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    if let Some(stop_token) = prepare_native_mic_reconcile(engine, shared) {
        shared.close_native_mic_if_current(None, stop_token);
    }
}

fn drain_native_mic_if_current<I, D, O, V, A, M>(
    engine: &mut MobileEngine<I, SystemMonotonicClock, D, O>,
    shared: &Arc<RuntimeShared<V, A, M>>,
    active_gen: &AtomicU64,
    worker_gen: u64,
) where
    I: ByteIo,
    D: VideoDecoderBackend,
    O: AudioOutputBackend,
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    let stop_token = {
        let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
        if active_gen.load(Ordering::Acquire) != worker_gen {
            return;
        }
        prepare_native_mic_reconcile(engine, shared)
    };
    if let Some(tok) = stop_token {
        shared.close_native_mic_if_current(Some((active_gen, worker_gen)), tok);
    }
    if active_gen.load(Ordering::Acquire) != worker_gen {
        return;
    }
    if engine.session().state() == SessionState::Streaming {
        let _ = maybe_reopen_native_mic(shared);
    }
    let mic = &shared.mic;
    if !mic.running.load(Ordering::Acquire) || mic.local_muted.load(Ordering::Acquire) {
        if !mic.ring.is_empty() {
            mic.ring.clear();
        }
        return;
    }
    let active_token = mic.callback_token.load(Ordering::Acquire);
    let ring = Arc::clone(&mic.ring);
    while let Some(packet) = ring.pop() {
        if !mic.running.load(Ordering::Acquire)
            || mic.local_muted.load(Ordering::Acquire)
            || mic.callback_token.load(Ordering::Acquire) != active_token
            || packet.callback_token != active_token
        {
            continue;
        }
        let _ = engine.send_uplink_mic_pcm(
            &packet.data[..packet.len],
            packet.sample_rate_hz,
            packet.channels,
            0,
        );
    }
}

#[cfg(unix)]
const USB_TICK_INTERVAL_MS: u64 = 5;

/// Periodic eventfd/pipe ticker for USB AOA workers.
///
/// On HarmonyOS `/dev/usb_accessory`, `poll()` ignores its timeout parameter
/// when watching the accessory descriptor, so periodic protocol work (initial
/// `CLIENT_HELLO` flush, keepalives, clock sync, IDR recovery retries, and
/// shutdown checks) must be driven by explicit `WakeSignal` ticks.
#[cfg(unix)]
struct UsbTickTimer {
    stop_state: Arc<(Mutex<bool>, Condvar)>,
    thread: Option<JoinHandle<()>>,
}

#[cfg(unix)]
impl UsbTickTimer {
    fn start<V, A, M>(
        shared: Arc<RuntimeShared<V, A, M>>,
        worker_stop: Arc<AtomicBool>,
        worker_gen: u64,
    ) -> Self
    where
        V: VideoDecoderBackend + Send + 'static,
        A: AudioOutputBackend + Send + 'static,
        M: NativeMicCapturer + Send + 'static,
    {
        let stop_state = Arc::new((Mutex::new(false), Condvar::new()));
        let stop_clone = Arc::clone(&stop_state);
        let thread = thread::Builder::new()
            .name("dm-usb-tick".to_owned())
            .spawn(move || {
                let (lock, cv) = &*stop_clone;
                let mut stopped = lock.lock().unwrap_or_else(|e| e.into_inner());
                let interval = Duration::from_millis(USB_TICK_INTERVAL_MS);
                while !*stopped
                    && !worker_stop.load(Ordering::Acquire)
                    && is_usb_current(&shared, worker_gen)
                {
                    let (next, _) = cv
                        .wait_timeout(stopped, interval)
                        .unwrap_or_else(|e| e.into_inner());
                    stopped = next;
                    if *stopped
                        || worker_stop.load(Ordering::Acquire)
                        || !is_usb_current(&shared, worker_gen)
                    {
                        break;
                    }
                    shared.wake.signal();
                }
            })
            .ok();
        Self { stop_state, thread }
    }
}

#[cfg(unix)]
impl Drop for UsbTickTimer {
    fn drop(&mut self) {
        {
            let (lock, cv) = &*self.stop_state;
            let mut stopped = lock.lock().unwrap_or_else(|e| e.into_inner());
            *stopped = true;
            cv.notify_all();
        }
        if let Some(handle) = self.thread.take() {
            let _ = handle.join();
        }
    }
}

#[cfg(unix)]
struct SharedFdCleanup(SharedFdByteIo);

#[cfg(unix)]
impl Drop for SharedFdCleanup {
    fn drop(&mut self) {
        self.0.stop_async_reader();
    }
}

#[cfg(unix)]
fn usb_worker_main<V, A, M>(
    shared: Arc<RuntimeShared<V, A, M>>,
    worker_gen: u64,
    worker_stop: Arc<AtomicBool>,
    fd: c_int,
    config: DeviceSessionConfig,
    mut session_epoch: u64,
    injected_init_error: Option<&str>,
) where
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    let config_template = SessionConfigTemplate::from_initial(&config);
    let wake_fd = shared.wake.poll_fd();
    let _tick_timer =
        UsbTickTimer::start(Arc::clone(&shared), Arc::clone(&worker_stop), worker_gen);
    let shared_io = SharedFdByteIo::new_with_cancel(fd, Arc::clone(&worker_stop));
    #[cfg(test)]
    if let Some(err) = injected_init_error {
        shared_io.set_last_error_for_test(err.to_owned());
    }
    #[cfg(not(test))]
    let _ = injected_init_error;
    let _io_cleanup = SharedFdCleanup(shared_io.clone());

    let mut attempt: usize = 0;
    let mut reconnect_attempts: i32 = 0;
    let mut last_nonce: u32 = config.session_nonce;

    'session: loop {
        if worker_stop.load(Ordering::Acquire) || !is_usb_current(&shared, worker_gen) {
            break;
        }
        let session_config = if attempt == 0 {
            config.clone()
        } else {
            shared_io.reset_for_new_session();
            session_epoch = shared.clear_transient_session_state();
            let mut next_cfg = config_template.rebuild(&shared);
            if next_cfg.session_nonce == last_nonce {
                next_cfg.session_nonce = last_nonce.wrapping_add(1).max(1);
            }
            last_nonce = next_cfg.session_nonce;
            let sessions = shared
                .sessions_started
                .fetch_add(1, Ordering::AcqRel)
                .wrapping_add(1);
            {
                let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                if !is_usb_current(&shared, worker_gen) {
                    break 'session;
                }
                let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                snap.sessions_started = sessions;
                snap.state = "starting".to_owned();
                snap.failure.clear();
                snap.error.clear();
                snap.rx_bytes = 0;
                snap.tx_bytes = 0;
            }
            next_cfg
        };
        attempt = attempt.saturating_add(1);

        let (decoder, audio) = {
            let backends = shared.backends.lock().unwrap_or_else(|e| e.into_inner());
            (
                SharedVideoDecoder {
                    inner: Arc::clone(&backends.decoder),
                    active_gen: Arc::clone(&shared.active_usb_gen),
                    worker_gen,
                },
                SharedAudioOutput {
                    inner: Arc::clone(&backends.audio),
                    active_gen: Arc::clone(&shared.active_usb_gen),
                    worker_gen,
                },
            )
        };

        let baseline_bytes_written = shared_io.stats().bytes_written;
        let mut engine = MobileEngine::new(
            shared_io.clone(),
            shared.clock.clone(),
            session_config,
            decoder,
            audio,
            None,
        );
        engine.set_transport_kind(TransportKind::Usb);

        initialize_engine(&mut engine, &shared);
        // Do NOT abort on O_NONBLOCK fcntl failure: some USB accessory drivers
        // reject F_SETFL while still supporting poll()-gated I/O. Only surface
        // init_error as diagnostic context if a real failure occurs later.
        let init_error = engine.session().io().last_error();
        let mut fd_failure: Option<(&str, String)> = None;
        let mut first_pump = true;
        let mut hello_sent = false;
        let mut rebuild = false;
        let mut rebuild_sleep_ms: i32 = 0;
        let mut enter_disconnected_hold = false;
        let mut hold_failure = String::new();

        while fd_failure.is_none() {
            if worker_stop.load(Ordering::Acquire) || !is_usb_current(&shared, worker_gen) {
                break;
            }

            // Drain queued commands from callers, dropping stale transient
            // commands that belonged to an earlier session epoch.
            let (pending, input_resync, pen_resync) = {
                let mut q = shared.commands.lock().unwrap_or_else(|e| e.into_inner());
                q.drain_all()
            };
            let had_commands = !pending.is_empty() || input_resync.any() || pen_resync;
            let resync_ts_us = shared.clock.now_ns_val() / 1_000;
            emit_input_resync_events(input_resync, resync_ts_us, |ev| {
                engine.send_input(ev);
            });
            if pen_resync {
                engine.send_pen_input(PenInputEvent {
                    phase: PenPhase::Cancel,
                    flags: 0,
                    x: 0.0,
                    y: 0.0,
                    pressure: 0.0,
                    tilt_x: 0.0,
                    tilt_y: 0.0,
                    twist: 0.0,
                    timestamp_us: resync_ts_us,
                });
            }
            apply_pending_commands_to_engine(pending, session_epoch, &mut engine, &shared);

            drain_native_mic_if_current(&mut engine, &shared, &shared.active_usb_gen, worker_gen);

            // Handle explicit reconnect request via reconnect_policy.
            if shared.reconnect_requested.swap(false, Ordering::AcqRel) {
                let stop_req =
                    worker_stop.load(Ordering::Acquire) || !is_usb_current(&shared, worker_gen);
                let decision = evaluate_session_rebuild(
                    true,
                    false,
                    false,
                    true,
                    false,
                    stop_req,
                    reconnect_attempts,
                );
                reconnect_attempts = decision.next_rebuilds;
                if decision.rebuild {
                    engine.session_mut().request_reconnect();
                    let _ = engine.pump();
                    rebuild = true;
                    rebuild_sleep_ms = decision.sleep_ms;
                    break;
                }
            }

            let has_staged = engine.session().io().has_queued_read();
            let reader_active = engine.session().io().async_reader_active();
            if !first_pump && !has_staged {
                if reader_active {
                    // Once the async reader is active, poll ONLY `[io.wake_fd(), wake_fd]`
                    // so usb_worker_main is completely insulated from kernel poll()/read()
                    // quirks on `/dev/usb_accessory`.
                    let io_wake_fd = engine.session().io().wake_fd();
                    let mut fds = [
                        PollFd {
                            fd: io_wake_fd,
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
                    let ready = if io_wake_fd >= 0 {
                        poll_fds(&mut fds, timeout_ms)
                    } else {
                        let mut wf = [fds[1]];
                        let r = poll_fds(&mut wf, timeout_ms);
                        fds[1] = wf[0];
                        r
                    };
                    if ready < 0 {
                        let error = std::io::Error::last_os_error();
                        if error.kind() != std::io::ErrorKind::Interrupted {
                            fd_failure = Some(("io_poll_error", error.to_string()));
                            break;
                        }
                    }
                    if worker_stop.load(Ordering::Acquire) || !is_usb_current(&shared, worker_gen) {
                        break;
                    }
                    if ready > 0 {
                        if io_wake_fd >= 0 && fds[0].revents != 0 {
                            engine.session().io().drain_wake();
                        }
                        if fds[1].revents != 0 {
                            shared.wake.drain();
                        }
                    }
                } else {
                    // Before CLIENT_HELLO finishes writing (HarmonyOS ZhuoYiTong
                    // f_accessory constraint), NEVER subscribe to POLLIN or call read().
                    let mut fds = [
                        PollFd {
                            fd,
                            events: 0,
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
                    if ready < 0 {
                        let error = std::io::Error::last_os_error();
                        if error.kind() != std::io::ErrorKind::Interrupted {
                            fd_failure = Some(("io_poll_error", error.to_string()));
                            break;
                        }
                    }
                    if worker_stop.load(Ordering::Acquire) || !is_usb_current(&shared, worker_gen) {
                        break;
                    }
                    if ready > 0 {
                        if fds[1].revents != 0 {
                            shared.wake.drain();
                        }
                        if fds[0].revents != 0 {
                            let hup_mask = POLLHUP | POLLERR | POLLNVAL;
                            if (fds[0].revents & hup_mask) != 0 {
                                engine.session().io().note_poll(fds[0].revents as u32);
                                fd_failure = Some((
                                    "fd_hangup",
                                    format!("accessory poll revents={:#x}", fds[0].revents),
                                ));
                                break;
                            }
                        }
                    }
                }
            }

            if worker_stop.load(Ordering::Acquire) || !is_usb_current(&shared, worker_gen) {
                break;
            }
            let _ = engine.pump();
            let io_after = engine.session().io().stats();
            first_pump = false;
            hello_sent |= io_after.bytes_written > baseline_bytes_written
                && io_after.pending_write_bytes == 0;
            // Start the async reader immediately after the first CLIENT_HELLO is
            // fully written so blocking read() can never stall usb_worker_main.
            if hello_sent {
                engine.session_mut().io_mut().start_async_reader();
            }
            if worker_stop.load(Ordering::Acquire) || !is_usb_current(&shared, worker_gen) {
                break;
            }
            let now_ns = shared.clock.now_ns_val();
            if engine.session().state() == SessionState::Streaming {
                reconnect_attempts = 0;
                {
                    let mut diag = shared.diag.lock().unwrap_or_else(|e| e.into_inner());
                    diag.note_reconnect_completed(now_ns);
                }
                let stall_decision = engine.evaluate_render_stall((now_ns / 1_000_000) as i64);
                if stall_decision == RenderStallDecision::RecoverDecoder {
                    let mut diag = shared.diag.lock().unwrap_or_else(|e| e.into_inner());
                    diag.observe_recovery_request(RecoveryRequestSource::RenderStall, 0, now_ns);
                }
            }
            let mic_stop_token = {
                let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                if is_usb_current(&shared, worker_gen) {
                    mirror_engine_snapshot(
                        &engine,
                        &shared,
                        now_ns,
                        Some((io_after.bytes_read, io_after.bytes_written)),
                    )
                } else {
                    None
                }
            };
            if let Some(stop_token) = mic_stop_token {
                shared.close_native_mic_if_current(
                    Some((&shared.active_usb_gen, worker_gen)),
                    stop_token,
                );
            }

            if engine.session().is_terminal() {
                let stop_req =
                    worker_stop.load(Ordering::Acquire) || !is_usb_current(&shared, worker_gen);
                let failure = engine.session().failure();
                let failure_reason = engine.snapshot().failure;
                let reason = if failure_reason.is_empty() {
                    "session_terminal".to_owned()
                } else {
                    failure_reason.clone()
                };
                if !stop_req {
                    let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                    if is_usb_current(&shared, worker_gen) {
                        let mut diag = shared.diag.lock().unwrap_or_else(|e| e.into_inner());
                        let gen = engine.snapshot().session_generation;
                        diag.note_disconnect(reason, gen, fd as u64, unix_now_ms());
                    }
                }
                let hung_up = engine.session().io().hung_up();
                let requested_rebuild =
                    should_rebuild_on_terminal_failure(failure, hung_up, stop_req);
                let is_io_failure = matches!(failure, None | Some(SessionFailure::IoError));
                let enter_hold = matches!(failure, Some(SessionFailure::PeerDisconnected))
                    && !hung_up
                    && !stop_req;
                let decision = evaluate_session_rebuild(
                    requested_rebuild,
                    enter_hold,
                    is_io_failure,
                    false,
                    hung_up,
                    stop_req,
                    reconnect_attempts,
                );
                reconnect_attempts = decision.next_rebuilds;
                if decision.rebuild && !stop_req && !hung_up {
                    rebuild = true;
                    rebuild_sleep_ms = decision.sleep_ms;
                } else if decision.enter_disconnected_hold && !stop_req && !hung_up {
                    enter_disconnected_hold = true;
                    hold_failure = if failure_reason.is_empty() {
                        "peer_disconnected".to_owned()
                    } else {
                        failure_reason
                    };
                }
                break;
            }

            if engine.session().io().hung_up() && !engine.session().io().has_queued_read() {
                fd_failure = Some(("fd_hangup", "accessory async reader hangup".to_owned()));
                break;
            }
        }

        let terminal = engine.session().is_terminal();
        engine.stop();
        let mic_stop_token = {
            let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
            if is_usb_current(&shared, worker_gen) {
                let final_now = shared.clock.now_ns_val();
                let io = engine.session().io();
                let io_stats = io.stats();
                let tok = mirror_engine_snapshot(
                    &engine,
                    &shared,
                    final_now,
                    Some((io_stats.bytes_read, io_stats.bytes_written)),
                );
                if let Some((reason, mut error)) = fd_failure {
                    if !init_error.is_empty() && !error.contains(&init_error) {
                        error = format!("{error} ({init_error})");
                    }
                    let generation = engine.snapshot().session_generation;
                    shared
                        .diag
                        .lock()
                        .unwrap_or_else(|e| e.into_inner())
                        .note_disconnect(reason, generation, fd as u64, unix_now_ms());
                    let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                    snap.state = "failed".to_owned();
                    snap.failure = "io_error".to_owned();
                    snap.error = error;
                } else if terminal {
                    let error = io.last_error();
                    if !error.is_empty() {
                        shared
                            .snapshot
                            .lock()
                            .unwrap_or_else(|e| e.into_inner())
                            .error = error;
                    }
                } else {
                    let error = io.last_error();
                    if !error.is_empty() && error != init_error {
                        shared
                            .snapshot
                            .lock()
                            .unwrap_or_else(|e| e.into_inner())
                            .error = error;
                    }
                }
                tok
            } else {
                None
            }
        };
        if let Some(stop_token) = mic_stop_token {
            shared.close_native_mic_if_current(
                Some((&shared.active_usb_gen, worker_gen)),
                stop_token,
            );
        }
        drop(engine);

        if enter_disconnected_hold
            && !worker_stop.load(Ordering::Acquire)
            && !shared.stop_requested.load(Ordering::Acquire)
            && is_usb_current(&shared, worker_gen)
        {
            let _ = shared_io.pause_or_stop_reader(READER_STOP_TIMEOUT);
            if shared_io.hung_up() {
                break 'session;
            }
            let _ = shared.clear_transient_session_state();
            shared.stop_native_mic_if_current(&shared.active_usb_gen, worker_gen);
            {
                let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                if !is_usb_current(&shared, worker_gen) {
                    break 'session;
                }
                let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                snap.state = "disconnected".to_owned();
                snap.failure = hold_failure;
                snap.codec.clear();
                snap.resolution.clear();
                snap.stream_id = 0;
                snap.link_rtt_ms = -1.0;
                snap.error.clear();
            }
            shared.ack_all_surface_detaches();

            'hold: loop {
                if worker_stop.load(Ordering::Acquire)
                    || shared.stop_requested.load(Ordering::Acquire)
                    || !is_usb_current(&shared, worker_gen)
                {
                    break 'session;
                }
                let (pending, _, _) = {
                    let mut q = shared.commands.lock().unwrap_or_else(|e| e.into_inner());
                    q.drain_all()
                };
                for entry in pending {
                    if let RuntimeCommand::SetSurface(s, detach_seq) = entry.command {
                        if s.address == 0 {
                            shared.ack_surface_detach(detach_seq);
                        }
                    }
                }

                if shared.reconnect_requested.swap(false, Ordering::AcqRel) {
                    reconnect_attempts = 0;
                    {
                        let _state_guard =
                            shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                        if !is_usb_current(&shared, worker_gen) {
                            break 'session;
                        }
                        let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                        snap.failure.clear();
                        snap.error.clear();
                    }
                    break 'hold;
                }

                if shared_io.hung_up() {
                    break 'session;
                }

                if shared_io.async_reader_active() {
                    let io_wake_fd = shared_io.wake_fd();
                    let mut fds = [
                        PollFd {
                            fd: io_wake_fd,
                            events: POLLIN,
                            revents: 0,
                        },
                        PollFd {
                            fd: wake_fd,
                            events: POLLIN,
                            revents: 0,
                        },
                    ];
                    let ready = if io_wake_fd >= 0 {
                        poll_fds(&mut fds, IDLE_POLL_TIMEOUT_MS)
                    } else {
                        let mut wf = [fds[1]];
                        let r = poll_fds(&mut wf, IDLE_POLL_TIMEOUT_MS);
                        fds[1] = wf[0];
                        r
                    };
                    if ready > 0 {
                        if io_wake_fd >= 0 && fds[0].revents != 0 {
                            shared_io.drain_wake();
                        }
                        if fds[1].revents != 0 {
                            shared.wake.drain();
                        }
                    }
                } else {
                    let mut fds = [
                        PollFd {
                            fd,
                            events: 0,
                            revents: 0,
                        },
                        PollFd {
                            fd: wake_fd,
                            events: POLLIN,
                            revents: 0,
                        },
                    ];
                    let ready = poll_fds(&mut fds, IDLE_POLL_TIMEOUT_MS);
                    if ready < 0 {
                        let err = std::io::Error::last_os_error();
                        if err.kind() != std::io::ErrorKind::Interrupted {
                            break 'session;
                        }
                    }
                    if ready > 0 {
                        if fds[1].revents != 0 {
                            shared.wake.drain();
                        }
                        if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0 {
                            break 'session;
                        }
                    }
                }
            }
            continue 'session;
        }

        if rebuild && !worker_stop.load(Ordering::Acquire) && is_usb_current(&shared, worker_gen) {
            {
                let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                if !is_usb_current(&shared, worker_gen) {
                    break 'session;
                }
                let _ = shared.clear_transient_session_state();
                shared.invalidate_native_mic_state();
                let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                snap.state = "reconnecting".to_owned();
                clear_snapshot_mic_flags(&mut snap);
            }
            shared.stop_native_mic_if_current(&shared.active_usb_gen, worker_gen);
            if rebuild_sleep_ms > 0 {
                let deadline = Instant::now() + Duration::from_millis(rebuild_sleep_ms as u64);
                while Instant::now() < deadline {
                    if worker_stop.load(Ordering::Acquire) || !is_usb_current(&shared, worker_gen) {
                        break 'session;
                    }
                    let wait_ms = deadline
                        .saturating_duration_since(Instant::now())
                        .as_millis()
                        .clamp(1, 20) as c_int;
                    if wake_fd >= 0 {
                        let mut wake_pfd = [PollFd {
                            fd: wake_fd,
                            events: POLLIN,
                            revents: 0,
                        }];
                        if poll_fds(&mut wake_pfd, wait_ms) > 0 && wake_pfd[0].revents != 0 {
                            shared.wake.drain();
                        }
                    } else {
                        thread::sleep(Duration::from_millis(wait_ms as u64));
                    }
                }
            }
            continue 'session;
        }
        break 'session;
    }

    shared_io.stop_async_reader();

    finish_worker_if_current(&shared, &shared.active_usb_gen, worker_gen, || {
        // Notify any pending surface detach waiters.
        shared.ack_all_surface_detaches();

        shared.worker_exits.fetch_add(1, Ordering::AcqRel);
        {
            let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
            snap.worker_exits = shared.worker_exits.load(Ordering::Acquire);
        }
        {
            let mut slot = shared
                .active_usb_stop
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            if slot.as_ref().is_some_and(|(gen, _)| *gen == worker_gen) {
                *slot = None;
            }
        }
        shared.running.store(false, Ordering::Release);
    });
}

fn is_retryable_lan_drop(failure: Option<SessionFailure>) -> bool {
    matches!(
        failure,
        Some(
            SessionFailure::IoError
                | SessionFailure::HeartbeatTimeout
                | SessionFailure::InitialIdrTimeout
                | SessionFailure::UnexpectedMessage
        )
    )
}

fn resolve_qr_port(qr_uri: &str) -> u16 {
    if qr_uri.is_empty() {
        return 0;
    }
    let mut parsed = LanPairingEndpoint::default();
    if parse_pairing_uri(qr_uri, &mut parsed, true) == LanPolicyError::Ok {
        parsed.port
    } else {
        0
    }
}

fn split_lan_error(raw: &str) -> (&str, &str) {
    let trimmed = raw.trim();
    if trimmed.is_empty() {
        return ("", "");
    }
    if let Some((code, detail)) = trimmed.split_once(':') {
        let code = code.trim();
        let detail = detail.trim();
        if !code.is_empty() {
            if !detail.is_empty() {
                return (code, detail);
            }
            return (code, code);
        }
    }
    (trimmed, trimmed)
}

fn set_snapshot_lan_error(snap: &mut RuntimeSnapshotFields, raw: &str, also_set_error: bool) {
    let (code, detail) = split_lan_error(raw);
    if code.is_empty() {
        return;
    }
    snap.lan_error = code.to_owned();
    if also_set_error {
        snap.error = detail.to_owned();
    }
}

fn wait_lan_reconnect_backoff<V, A, M>(
    shared: &RuntimeShared<V, A, M>,
    worker_gen: u64,
    cancel: &AtomicBool,
    total_ms: u64,
    auto_reconnect_attempts: &mut i32,
) -> bool {
    let deadline = Instant::now() + Duration::from_millis(total_ms);
    loop {
        if cancel.load(Ordering::Acquire)
            || shared.lan_stop_requested.load(Ordering::Acquire)
            || shared.stop_requested.load(Ordering::Acquire)
            || !is_lan_current(shared, worker_gen)
        {
            return false;
        }
        if shared.reconnect_requested.swap(false, Ordering::AcqRel) {
            *auto_reconnect_attempts = 0;
            return true;
        }
        let now = Instant::now();
        if now >= deadline {
            return true;
        }
        let remaining_ms = deadline.duration_since(now).as_millis().min(50) as u64;
        #[cfg(unix)]
        {
            let wake_fd = shared.wake.poll_fd();
            let mut fds = [PollFd {
                fd: wake_fd,
                events: POLLIN,
                revents: 0,
            }];
            let _ = poll_fds(&mut fds, remaining_ms.max(1) as c_int);
            shared.wake.drain();
        }
        #[cfg(not(unix))]
        thread::sleep(Duration::from_millis(remaining_ms.max(1)));
    }
}

fn lan_worker_main<V, A, M>(
    shared: Arc<RuntimeShared<V, A, M>>,
    worker_gen: u64,
    connector: Arc<dyn LanTransportConnector>,
    options: LanConnectOptions,
    config: DeviceSessionConfig,
    cancel: Arc<AtomicBool>,
    mut session_epoch: u64,
) where
    V: VideoDecoderBackend + Send + 'static,
    A: AudioOutputBackend + Send + 'static,
    M: NativeMicCapturer + Send + 'static,
{
    let config_template = SessionConfigTemplate::from_initial(&config);
    let mut cur_options = options;
    let mut last_peer_fingerprint = cur_options.expected_fingerprint.clone();
    let mut last_host_ip = cur_options.host_ip.clone();
    let mut last_tcp_port = cur_options.tcp_port;
    let mut reconnect_attempts: i32 = 0;
    let mut auto_reconnect_attempts: i32 = 0;
    let mut auto_reconnect_backoff = false;
    let mut attempt: usize = 0;
    let mut fatal_error: Option<String> = None;

    'connect: loop {
        if cancel.load(Ordering::Acquire) || !is_lan_current(&shared, worker_gen) {
            break;
        }

        let session_config = if attempt == 0 {
            config.clone()
        } else {
            session_epoch = {
                let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                if !is_lan_current(&shared, worker_gen) {
                    break 'connect;
                }
                shared.clear_transient_session_state()
            };
            if !last_peer_fingerprint.is_empty() {
                cur_options.expected_fingerprint = last_peer_fingerprint.clone();
                cur_options.pin.clear();
                cur_options.qr_uri.clear();
            }
            if !last_host_ip.is_empty() {
                cur_options.host_ip = last_host_ip.clone();
            }
            if last_tcp_port > 0 {
                cur_options.tcp_port = last_tcp_port;
            }
            let sessions = shared
                .sessions_started
                .fetch_add(1, Ordering::AcqRel)
                .wrapping_add(1);
            {
                let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                if !is_lan_current(&shared, worker_gen) {
                    break 'connect;
                }
                let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                snap.sessions_started = sessions;
                snap.state = "connecting".to_owned();
                snap.transport = "lan_connecting".to_owned();
                snap.lan_error.clear();
            }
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
                decoder: Box::new(SharedVideoDecoder {
                    inner: Arc::clone(&backends.decoder),
                    active_gen: Arc::clone(&shared.active_lan_gen),
                    worker_gen,
                }),
                audio: Box::new(SharedAudioOutput {
                    inner: Arc::clone(&backends.audio),
                    active_gen: Arc::clone(&shared.active_lan_gen),
                    worker_gen,
                }),
                wake_fn: Some(wake_fn),
            }
        };
        let mut session = match connector.connect(&cur_options, &cancel, media) {
            Ok(s) => s,
            Err(err) => {
                let stop_req = cancel.load(Ordering::Acquire)
                    || shared.lan_stop_requested.load(Ordering::Acquire)
                    || shared.stop_requested.load(Ordering::Acquire)
                    || !is_lan_current(&shared, worker_gen);
                let auto_reconnect_allowed = cur_options.auto_reconnect
                    && shared.auto_reconnect_enabled.load(Ordering::Acquire);
                if auto_reconnect_attempts > 0
                    && auto_reconnect_allowed
                    && !stop_req
                    && auto_reconnect_attempts < LAN_AUTO_RECONNECT_MAX_ATTEMPTS
                {
                    auto_reconnect_attempts += 1;
                    let now_ns = shared.clock.now_ns_val();
                    {
                        let _state_guard =
                            shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                        if !is_lan_current(&shared, worker_gen) {
                            break 'connect;
                        }
                        shared
                            .diag
                            .lock()
                            .unwrap_or_else(|e| e.into_inner())
                            .note_reconnect_attempt("lan_auto_recover", now_ns);
                        let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                        snap.state = "reconnecting".to_owned();
                        clear_snapshot_mic_flags(&mut snap);
                        set_snapshot_lan_error(&mut snap, &err, true);
                    }
                    let proceed = wait_lan_reconnect_backoff(
                        &shared,
                        worker_gen,
                        &cancel,
                        LAN_AUTO_RECONNECT_BACKOFF_MS,
                        &mut auto_reconnect_attempts,
                    );
                    if !proceed {
                        break 'connect;
                    }
                    continue 'connect;
                }
                fatal_error = Some(err);
                break 'connect;
            }
        };

        if !is_lan_current(&shared, worker_gen) || cancel.load(Ordering::Acquire) {
            session.interrupt();
            drop(session);
            break 'connect;
        }

        if let Some(engine) = session.mobile_engine() {
            initialize_engine(engine, &shared);
        }
        let mut was_streaming_on_link = session.is_streaming();
        if was_streaming_on_link {
            auto_reconnect_attempts = 0;
            let now_ns = shared.clock.now_ns_val();
            shared
                .diag
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .note_reconnect_completed(now_ns);
        }
        {
            let initial_stats = session.stats();
            if !initial_stats.fingerprint.is_empty() {
                last_peer_fingerprint = initial_stats.fingerprint.clone();
            }
            if !initial_stats.ip.is_empty() {
                last_host_ip = initial_stats.ip.clone();
            }
            let resolved_port = session.tcp_port();
            if resolved_port > 0 {
                last_tcp_port = resolved_port;
            } else {
                let qr_port = resolve_qr_port(&cur_options.qr_uri);
                if qr_port > 0 {
                    last_tcp_port = qr_port;
                }
            }
            {
                let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                if !is_lan_current(&shared, worker_gen) {
                    session.interrupt();
                    drop(session);
                    break 'connect;
                }
                let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                snap.state = if was_streaming_on_link {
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
        }

        let mut rebuild = false;
        while !cancel.load(Ordering::Acquire) && is_lan_current(&shared, worker_gen) {
            let (pending, input_resync, pen_resync) = {
                let mut q = shared.commands.lock().unwrap_or_else(|e| e.into_inner());
                q.drain_all()
            };
            let resync_ts_us = shared.clock.now_ns_val() / 1_000;
            emit_input_resync_events(input_resync, resync_ts_us, |ev| {
                if let Some(engine) = session.mobile_engine() {
                    engine.send_input(ev);
                } else {
                    let _ = session.send_input(&ev);
                }
            });
            if pen_resync {
                let pen = PenInputEvent {
                    phase: PenPhase::Cancel,
                    flags: 0,
                    x: 0.0,
                    y: 0.0,
                    pressure: 0.0,
                    tilt_x: 0.0,
                    tilt_y: 0.0,
                    twist: 0.0,
                    timestamp_us: resync_ts_us,
                };
                if let Some(engine) = session.mobile_engine() {
                    engine.send_pen_input(pen);
                } else {
                    let _ = session.send_pen_input(&pen);
                }
            }
            if let Some(engine) = session.mobile_engine() {
                apply_pending_commands_to_engine(pending, session_epoch, engine, &shared);
            } else {
                for entry in pending {
                    if entry.command.is_transient() && entry.session_epoch != session_epoch {
                        continue;
                    }
                    match entry.command {
                        RuntimeCommand::SetSurface(surface, detach_seq) => {
                            let dec_arc = {
                                let backends =
                                    shared.backends.lock().unwrap_or_else(|e| e.into_inner());
                                Arc::clone(&backends.decoder)
                            };
                            let mut dec = dec_arc.lock().unwrap_or_else(|e| e.into_inner());
                            let _ = unsafe { dec.set_surface(surface.address as *mut c_void) };
                            drop(dec);
                            if surface.address == 0 {
                                shared.ack_surface_detach(detach_seq);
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
            }

            if let Some(engine) = session.mobile_engine() {
                drain_native_mic_if_current(engine, &shared, &shared.active_lan_gen, worker_gen);
            }
            if shared.reconnect_requested.swap(false, Ordering::AcqRel) {
                let stop_req = cancel.load(Ordering::Acquire)
                    || shared.lan_stop_requested.load(Ordering::Acquire)
                    || shared.stop_requested.load(Ordering::Acquire)
                    || !is_lan_current(&shared, worker_gen);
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
                    auto_reconnect_attempts = 0;
                    let st = session.stats();
                    if !st.fingerprint.is_empty() {
                        last_peer_fingerprint = st.fingerprint;
                    }
                    if !st.ip.is_empty() {
                        last_host_ip = st.ip;
                    }
                    let port = session.tcp_port();
                    if port > 0 {
                        last_tcp_port = port;
                    }
                    {
                        let _state_guard =
                            shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                        if !is_lan_current(&shared, worker_gen) {
                            break;
                        }
                        shared.invalidate_native_mic_state();
                        let mut snap = shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                        snap.state = "reconnecting".to_owned();
                        clear_snapshot_mic_flags(&mut snap);
                    }
                    rebuild = true;
                    break;
                }
            }
            if !session.pump() {
                let st = session.stats();
                if !st.fingerprint.is_empty() {
                    last_peer_fingerprint = st.fingerprint.clone();
                }
                if !st.ip.is_empty() {
                    last_host_ip = st.ip.clone();
                }
                let port = session.tcp_port();
                if port > 0 {
                    last_tcp_port = port;
                }
                let term_failure = session
                    .terminal_failure()
                    .or_else(|| session.mobile_engine().and_then(|e| e.session().failure()));
                let stop_req = cancel.load(Ordering::Acquire)
                    || shared.lan_stop_requested.load(Ordering::Acquire)
                    || shared.stop_requested.load(Ordering::Acquire)
                    || !is_lan_current(&shared, worker_gen);
                let reached_stream = was_streaming_on_link
                    || session
                        .mobile_engine()
                        .is_some_and(|e| e.session().video_stream_id() > 0);
                let have_trusted_reconnect = !last_host_ip.is_empty()
                    && !last_peer_fingerprint.is_empty()
                    && last_tcp_port > 0;
                let transient_lan_drop = reached_stream
                    && have_trusted_reconnect
                    && !stop_req
                    && is_retryable_lan_drop(term_failure);
                let auto_reconnect_allowed = cur_options.auto_reconnect
                    && shared.auto_reconnect_enabled.load(Ordering::Acquire);
                if transient_lan_drop
                    && auto_reconnect_allowed
                    && auto_reconnect_attempts < LAN_AUTO_RECONNECT_MAX_ATTEMPTS
                {
                    auto_reconnect_attempts += 1;
                    let now_ns = shared.clock.now_ns_val();
                    {
                        let _state_guard =
                            shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                        if is_lan_current(&shared, worker_gen) {
                            shared.invalidate_native_mic_state();
                            let mut diag = shared.diag.lock().unwrap_or_else(|e| e.into_inner());
                            diag.note_reconnect_attempt("lan_auto_recover", now_ns);
                            drop(diag);
                            let mut snap =
                                shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                            snap.state = "reconnecting".to_owned();
                            clear_snapshot_mic_flags(&mut snap);
                            if let Some(f) = term_failure {
                                snap.failure = session_failure_name(f).to_owned();
                            }
                            if !st.error.is_empty() {
                                set_snapshot_lan_error(&mut snap, &st.error, true);
                            }
                        }
                    }
                    rebuild = true;
                    auto_reconnect_backoff = true;
                } else {
                    if !stop_req {
                        let reason = term_failure
                            .map(|f| session_failure_name(f).to_owned())
                            .unwrap_or_else(|| "lan_session_terminal".to_owned());
                        let gen = shared.sessions_started.load(Ordering::Acquire);
                        let _state_guard =
                            shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                        if is_lan_current(&shared, worker_gen) {
                            shared
                                .diag
                                .lock()
                                .unwrap_or_else(|e| e.into_inner())
                                .note_disconnect(reason, gen, gen, unix_now_ms());
                            if let Some(f) = term_failure {
                                let mut snap =
                                    shared.snapshot.lock().unwrap_or_else(|e| e.into_inner());
                                snap.failure = session_failure_name(f).to_owned();
                            }
                        }
                    }
                    if !st.error.is_empty() {
                        fatal_error = Some(st.error);
                    }
                }
                break;
            }
            if cancel.load(Ordering::Acquire) || !is_lan_current(&shared, worker_gen) {
                break;
            }
            if session.is_streaming() && !was_streaming_on_link {
                was_streaming_on_link = true;
                auto_reconnect_attempts = 0;
                let now_ns = shared.clock.now_ns_val();
                shared
                    .diag
                    .lock()
                    .unwrap_or_else(|e| e.into_inner())
                    .note_reconnect_completed(now_ns);
            }
            if let Some(engine) = session.mobile_engine() {
                let now_ns = shared.clock.now_ns_val();
                if engine.session().state() == SessionState::Streaming {
                    let stall_decision = engine.evaluate_render_stall((now_ns / 1_000_000) as i64);
                    if stall_decision == RenderStallDecision::RecoverDecoder {
                        shared
                            .diag
                            .lock()
                            .unwrap_or_else(|e| e.into_inner())
                            .observe_recovery_request(
                                RecoveryRequestSource::RenderStall,
                                0,
                                now_ns,
                            );
                    }
                }
                let mic_stop_token = {
                    let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                    if is_lan_current(&shared, worker_gen) {
                        mirror_engine_snapshot(engine, &shared, now_ns, None)
                    } else {
                        None
                    }
                };
                if let Some(stop_token) = mic_stop_token {
                    shared.close_native_mic_if_current(
                        Some((&shared.active_lan_gen, worker_gen)),
                        stop_token,
                    );
                }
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
                    let (rx_total, rend_total) = {
                        let _state_guard =
                            shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                        if !is_lan_current(&shared, worker_gen) {
                            break;
                        }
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
                        (snap.frames_received, snap.frames)
                    };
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
            let port = session.tcp_port();
            if port > 0 {
                last_tcp_port = port;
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
                let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                if !is_lan_current(&shared, worker_gen) {
                    break;
                }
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
                    let set_err = snap.error.is_empty();
                    set_snapshot_lan_error(&mut snap, &stats.error, set_err);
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

        if rebuild && !cancel.load(Ordering::Acquire) && is_lan_current(&shared, worker_gen) {
            let still_current = {
                let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                if is_lan_current(&shared, worker_gen) {
                    let _ = shared.clear_transient_session_state();
                    true
                } else {
                    false
                }
            };
            if !still_current {
                break 'connect;
            }
            // Stop the independently held native mic outside `state_lock` before entering
            // reconnect backoff, guarded by `worker_gen` so a stale worker cannot kill a
            // newer worker's mic.
            shared.stop_native_mic_if_current(&shared.active_lan_gen, worker_gen);
            if auto_reconnect_backoff {
                auto_reconnect_backoff = false;
                let proceed = wait_lan_reconnect_backoff(
                    &shared,
                    worker_gen,
                    &cancel,
                    LAN_AUTO_RECONNECT_BACKOFF_MS,
                    &mut auto_reconnect_attempts,
                );
                if !proceed {
                    break 'connect;
                }
            }
            continue 'connect;
        }
        break 'connect;
    }

    finish_worker_if_current(&shared, &shared.active_lan_gen, worker_gen, || {
        // Notify any pending surface detach waiters.
        shared.ack_all_surface_detaches();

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
                    set_snapshot_lan_error(&mut snap, &err, true);
                }
            }
            snap.worker_exits = shared.worker_exits.load(Ordering::Acquire);
        }
        shared.lan_running.store(false, Ordering::Release);
    });
}

#[cfg(all(test, unix))]
mod tests {
    use super::*;
    use deskmate_protocol::host_session::HostSession;
    use deskmate_protocol::io::IoResult;
    use deskmate_protocol::protocol::{
        CapabilitySet, DisplayResolution, PixelFormat, VideoEncoder, K_INPUT_FLAG_MULTI_TOUCH_FRAME,
    };
    use deskmate_protocol::session::{HostSessionConfig, NoopHostBoundary};

    #[derive(Default)]
    struct TestDecoder {
        closes: Arc<std::sync::atomic::AtomicUsize>,
    }

    impl VideoDecoderBackend for TestDecoder {
        unsafe fn open(
            &mut self,
            _config: &crate::media::VideoDecoderConfig,
            _native_window: *mut c_void,
        ) -> Result<(), String> {
            Ok(())
        }
        unsafe fn set_surface(&mut self, _native_window: *mut c_void) -> Result<(), String> {
            Ok(())
        }
        fn push(&mut self, _access_unit: &[u8], _pts_us: i64, _keyframe: bool) -> bool {
            true
        }
        fn flush(&mut self) -> Result<(), String> {
            Ok(())
        }
        fn close(&mut self) {
            self.closes.fetch_add(1, Ordering::AcqRel);
        }
        fn consume_keyframe_request(&mut self) -> bool {
            false
        }
        fn is_open(&self) -> bool {
            true
        }
    }

    #[derive(Default)]
    struct TestAudio;

    impl AudioOutputBackend for TestAudio {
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

    struct RawFdIo(c_int);

    impl ByteIo for RawFdIo {
        fn read(&mut self, destination: &mut [u8]) -> IoResult {
            extern "C" {
                fn read(fd: c_int, buf: *mut c_void, count: usize) -> isize;
            }
            let n = unsafe { read(self.0, destination.as_mut_ptr().cast(), destination.len()) };
            if n > 0 {
                IoResult::ok(n as usize)
            } else if n == 0 {
                IoResult::closed()
            } else {
                let err = std::io::Error::last_os_error().raw_os_error().unwrap_or(0);
                #[cfg(target_os = "macos")]
                const EAGAIN: i32 = 35;
                #[cfg(not(target_os = "macos"))]
                const EAGAIN: i32 = 11;
                if err == EAGAIN {
                    IoResult::would_block()
                } else {
                    IoResult::error()
                }
            }
        }

        fn write(&mut self, source: &[u8]) -> IoResult {
            extern "C" {
                fn write(fd: c_int, buf: *const c_void, count: usize) -> isize;
            }
            let n = unsafe { write(self.0, source.as_ptr().cast(), source.len()) };
            if n >= 0 {
                IoResult::ok(n as usize)
            } else {
                let err = std::io::Error::last_os_error().raw_os_error().unwrap_or(0);
                #[cfg(target_os = "macos")]
                const EAGAIN: i32 = 35;
                #[cfg(not(target_os = "macos"))]
                const EAGAIN: i32 = 11;
                if err == EAGAIN {
                    IoResult::would_block()
                } else {
                    IoResult::error()
                }
            }
        }
    }

    #[test]
    fn non_fatal_o_nonblock_init_error_does_not_abort_usb_session() {
        extern "C" {
            fn socketpair(
                domain: c_int,
                sock_type: c_int,
                protocol: c_int,
                sv: *mut c_int,
            ) -> c_int;
            fn fcntl(fd: c_int, cmd: c_int, ...) -> c_int;
            fn close(fd: c_int) -> c_int;
        }
        #[cfg(target_os = "macos")]
        const O_NONBLOCK: c_int = 0x0004;
        #[cfg(not(target_os = "macos"))]
        const O_NONBLOCK: c_int = 0o4000;

        let mut fds = [-1 as c_int; 2];
        assert_eq!(unsafe { socketpair(1, 1, 0, fds.as_mut_ptr()) }, 0);
        for fd in fds {
            let flags = unsafe { fcntl(fd, 3, 0 as c_int) };
            assert!(flags >= 0);
            assert!(unsafe { fcntl(fd, 4, flags | O_NONBLOCK) } >= 0);
        }

        let host_stop = Arc::new(AtomicBool::new(false));
        let host_stop_bg = Arc::clone(&host_stop);
        let host_fd = fds[0];
        let host = thread::spawn(move || {
            let mut hs = HostSession::new(
                RawFdIo(host_fd),
                SystemMonotonicClock::new(),
                HostSessionConfig {
                    capabilities: CapabilitySet {
                        encoders: vec![VideoEncoder::H264],
                        pixel_formats: vec![PixelFormat::Nv12],
                        resolutions: vec![DisplayResolution {
                            width: 1920,
                            height: 1200,
                            refresh_hz: 60,
                        }],
                    },
                    video_stream_id: 0x2233_4455,
                    accept_device_resolution: true,
                    ..HostSessionConfig::default()
                },
                NoopHostBoundary,
            );
            hs.start();
            let mut sent_idr = false;
            while !host_stop_bg.load(Ordering::Acquire) {
                hs.pump();
                if !sent_idr && hs.state() == SessionState::Streaming {
                    let _ = hs.send_video_frame(&[0, 0, 0, 1, 0x65, 0x88], 1000, true);
                    sent_idr = true;
                }
                thread::sleep(Duration::from_millis(2));
            }
            hs.stop();
            unsafe { close(host_fd) };
        });

        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        let cfg = rt.build_session_config(crate::runtime_abi::RuntimeDeviceConfigC::default());
        let worker_gen = rt
            .shared
            .active_usb_gen
            .fetch_add(1, Ordering::AcqRel)
            .wrapping_add(1);
        let worker_stop = Arc::new(AtomicBool::new(false));
        let worker_done = Arc::new((Mutex::new(false), Condvar::new()));
        rt.shared.running.store(true, Ordering::Release);
        let shared = Arc::clone(&rt.shared);
        let stop_bg = Arc::clone(&worker_stop);
        let done_bg = Arc::clone(&worker_done);
        let device_fd = fds[1];
        let join = thread::spawn(move || {
            let _g = WorkerDoneGuard(done_bg);
            usb_worker_main(
                shared,
                worker_gen,
                stop_bg,
                device_fd,
                cfg,
                1,
                Some("F_GETFL/F_SETFL O_NONBLOCK failed: errno=22"),
            );
        });
        rt.lifecycle.lock().unwrap().worker = Some(ManagedWorker {
            generation: worker_gen,
            stop: worker_stop,
            done: worker_done,
            handle: join,
        });

        let deadline = Instant::now() + Duration::from_secs(3);
        let mut streaming = false;
        while Instant::now() < deadline {
            if rt.snapshot_json().contains("\"state\":\"streaming\"") {
                streaming = true;
                break;
            }
            thread::sleep(Duration::from_millis(5));
        }
        let snap = rt.snapshot_json();
        host_stop.store(true, Ordering::Release);
        rt.stop();
        let _ = host.join();
        unsafe { close(device_fd) };

        assert!(
            streaming,
            "session aborted on non-fatal O_NONBLOCK init_error: {snap}"
        );
        assert!(
            !snap.contains("\"txBytes\":0,"),
            "CLIENT_HELLO was not sent: {snap}"
        );
        assert!(
            !snap.contains("O_NONBLOCK"),
            "clean session should not surface benign O_NONBLOCK warning: {snap}"
        );
    }

    #[test]
    fn rebuild_decision_and_fresh_nonce_across_rebuilds() {
        for retryable in [
            SessionFailure::PrepareTimeout,
            SessionFailure::CommitTimeout,
            SessionFailure::InitialIdrTimeout,
            SessionFailure::HeartbeatTimeout,
            SessionFailure::PeerReconnect,
            SessionFailure::InvalidWireData,
            SessionFailure::MalformedControlMessage,
            SessionFailure::UnexpectedMessage,
            SessionFailure::IoError,
        ] {
            assert!(
                should_rebuild_on_terminal_failure(Some(retryable), false, false),
                "expected {retryable:?} to rebuild"
            );
            assert!(
                !should_rebuild_on_terminal_failure(Some(retryable), true, false),
                "hung_up must suppress rebuild for {retryable:?}"
            );
            assert!(
                !should_rebuild_on_terminal_failure(Some(retryable), false, true),
                "stop_req must suppress rebuild for {retryable:?}"
            );
        }
        for fatal in [
            SessionFailure::PeerDisconnected,
            SessionFailure::InvalidConfiguration,
            SessionFailure::UnsupportedProtocolRevision,
            SessionFailure::NoCommonCapabilities,
            SessionFailure::PauseGraceExpired,
            SessionFailure::SystemSleep,
        ] {
            assert!(
                !should_rebuild_on_terminal_failure(Some(fatal), false, false),
                "expected {fatal:?} NOT to rebuild"
            );
        }
        assert!(!should_rebuild_on_terminal_failure(None, false, false));

        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        let initial = rt.build_session_config(crate::runtime_abi::RuntimeDeviceConfigC::default());
        let template = SessionConfigTemplate::from_initial(&initial);
        let r1 = template.rebuild(&rt.shared);
        let r2 = template.rebuild(&rt.shared);
        assert_ne!(initial.session_nonce, 0);
        assert_ne!(r1.session_nonce, 0);
        assert_ne!(r2.session_nonce, 0);
        assert_ne!(r1.session_nonce, initial.session_nonce);
        assert_ne!(r2.session_nonce, initial.session_nonce);
        assert_ne!(r2.session_nonce, r1.session_nonce);
    }

    #[test]
    fn blocked_worker_stop_times_out_and_cannot_clobber_new_session() {
        let dec_closes = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let rt = MobileSessionRuntime::new(
            TestDecoder {
                closes: Arc::clone(&dec_closes),
            },
            TestAudio,
            NoopMicCapturer::default(),
        );

        let release = Arc::new((Mutex::new(false), Condvar::new()));
        let release_bg = Arc::clone(&release);
        let worker_gen = rt
            .shared
            .active_usb_gen
            .fetch_add(1, Ordering::AcqRel)
            .wrapping_add(1);
        let worker_stop = Arc::new(AtomicBool::new(false));
        let worker_done = Arc::new((Mutex::new(false), Condvar::new()));
        rt.shared.running.store(true, Ordering::Release);
        let shared_bg = Arc::clone(&rt.shared);
        let done_bg = Arc::clone(&worker_done);
        let mut stale_dec = SharedVideoDecoder {
            inner: Arc::clone(&rt.shared.backends.lock().unwrap().decoder),
            active_gen: Arc::clone(&rt.shared.active_usb_gen),
            worker_gen,
        };
        let exited = Arc::new(AtomicBool::new(false));
        let exited_bg = Arc::clone(&exited);

        let handle = thread::spawn(move || {
            let _g = WorkerDoneGuard(done_bg);
            // Simulate a kernel syscall stuck even after stop/wake are signaled.
            let (lock, cv) = &*release_bg;
            let mut go = lock.lock().unwrap();
            while !*go {
                go = cv.wait(go).unwrap();
            }
            // Attempt to close decoder and clobber snapshot after waking up.
            stale_dec.close();
            if is_usb_current(&shared_bg, worker_gen) {
                shared_bg.snapshot.lock().unwrap().state = "failed".to_owned();
                shared_bg.running.store(false, Ordering::Release);
            }
            exited_bg.store(true, Ordering::Release);
        });
        rt.lifecycle.lock().unwrap().worker = Some(ManagedWorker {
            generation: worker_gen,
            stop: worker_stop,
            done: worker_done,
            handle,
        });

        let start = Instant::now();
        rt.stop();
        let elapsed = start.elapsed();
        assert!(
            elapsed < Duration::from_millis(800),
            "stop() blocked on stuck worker: {elapsed:?}"
        );
        assert!(!rt.is_usb_running());
        assert_ne!(rt.shared.active_usb_gen.load(Ordering::Acquire), worker_gen);

        // Pretend a new LAN session took over immediately.
        rt.shared.lan_running.store(true, Ordering::Release);
        {
            let mut snap = rt.shared.snapshot.lock().unwrap();
            snap.state = "streaming".to_owned();
            snap.transport = "lan_udp_fec".to_owned();
        }

        // Now release the stuck retiring worker and wait for it to finish.
        {
            let (lock, cv) = &*release;
            *lock.lock().unwrap() = true;
            cv.notify_all();
        }
        let deadline = Instant::now() + Duration::from_secs(2);
        while !exited.load(Ordering::Acquire) && Instant::now() < deadline {
            thread::sleep(Duration::from_millis(5));
        }
        assert!(exited.load(Ordering::Acquire));
        assert_eq!(
            dec_closes.load(Ordering::Acquire),
            0,
            "stale worker closed active decoder"
        );
        assert!(rt.is_lan_running(), "stale worker clobbered lan_running");
        let snap = rt.shared.snapshot.lock().unwrap();
        assert_eq!(snap.state, "streaming", "stale worker clobbered state");
        assert_eq!(
            snap.transport, "lan_udp_fec",
            "stale worker clobbered transport"
        );
    }

    #[test]
    fn fd_byte_io_external_cancel_blocks_further_read_write() {
        use crate::fd_byte_io::FdByteIo;
        extern "C" {
            fn socketpair(
                domain: c_int,
                sock_type: c_int,
                protocol: c_int,
                sv: *mut c_int,
            ) -> c_int;
            fn close(fd: c_int) -> c_int;
        }
        let mut fds = [-1 as c_int; 2];
        assert_eq!(unsafe { socketpair(1, 1, 0, fds.as_mut_ptr()) }, 0);
        let cancel = Arc::new(AtomicBool::new(false));
        let mut io = FdByteIo::new_with_cancel(fds[0], Arc::clone(&cancel));
        assert_eq!(io.write(b"ok").status, deskmate_protocol::io::IoStatus::Ok);
        cancel.store(true, Ordering::Release);
        assert_eq!(
            io.write(b"blocked").status,
            deskmate_protocol::io::IoStatus::Closed
        );
        let mut buf = [0u8; 8];
        io.note_poll(POLLIN as u32);
        assert_eq!(
            io.read(&mut buf).status,
            deskmate_protocol::io::IoStatus::Closed
        );
        drop(io);
        unsafe {
            close(fds[0]);
            close(fds[1]);
        }
    }

    fn make_nonblock_socketpair() -> (c_int, c_int) {
        extern "C" {
            fn socketpair(
                domain: c_int,
                sock_type: c_int,
                protocol: c_int,
                sv: *mut c_int,
            ) -> c_int;
            fn fcntl(fd: c_int, cmd: c_int, ...) -> c_int;
        }
        #[cfg(target_os = "macos")]
        const O_NONBLOCK: c_int = 0x0004;
        #[cfg(not(target_os = "macos"))]
        const O_NONBLOCK: c_int = 0o4000;
        let mut fds = [-1 as c_int; 2];
        assert_eq!(unsafe { socketpair(1, 1, 0, fds.as_mut_ptr()) }, 0);
        for fd in fds {
            let flags = unsafe { fcntl(fd, 3, 0 as c_int) };
            assert!(flags >= 0);
            assert!(unsafe { fcntl(fd, 4, flags | O_NONBLOCK) } >= 0);
        }
        (fds[0], fds[1])
    }

    fn test_host_config() -> HostSessionConfig {
        HostSessionConfig {
            capabilities: CapabilitySet {
                encoders: vec![VideoEncoder::H264],
                pixel_formats: vec![PixelFormat::Nv12],
                resolutions: vec![DisplayResolution {
                    width: 1920,
                    height: 1200,
                    refresh_hz: 60,
                }],
            },
            video_stream_id: 0x2233_4455,
            accept_device_resolution: true,
            ..HostSessionConfig::default()
        }
    }

    /// Finding 1 regression: async reader decouples silent/blocking read() so
    /// CLIENT_HELLO is sent, PrepareTimeout fires promptly, and rebuild /
    /// reconnect_session() advances session_generation and sends a new CLIENT_HELLO.
    #[test]
    fn usb_async_reader_prepare_timeout_and_reconnect_send_new_client_hello() {
        extern "C" {
            fn read(fd: c_int, buf: *mut c_void, count: usize) -> isize;
            fn close(fd: c_int) -> c_int;
        }
        let (host_fd, device_fd) = make_nonblock_socketpair();

        let peer_stop = Arc::new(AtomicBool::new(false));
        let peer_stop_bg = Arc::clone(&peer_stop);
        let hello_frames = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let hello_frames_bg = Arc::clone(&hello_frames);
        let peer = thread::spawn(move || {
            let mut buf = [0u8; 4096];
            while !peer_stop_bg.load(Ordering::Acquire) {
                let n = unsafe { read(host_fd, buf.as_mut_ptr().cast(), buf.len()) };
                if n > 0 {
                    // Count each ClientHello message (starts with the wire magic header
                    // or arrives as a standalone frame read on the silent socketpair).
                    let data = &buf[..n as usize];
                    if data.len() >= 12 {
                        hello_frames_bg.fetch_add(1, Ordering::AcqRel);
                    }
                } else {
                    thread::sleep(Duration::from_millis(2));
                }
            }
            unsafe { close(host_fd) };
        });

        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        let mut cfg = rt.build_session_config(crate::runtime_abi::RuntimeDeviceConfigC::default());
        cfg.limits.stage_timeout_ns = 120_000_000;
        rt.start_usb(device_fd, cfg).expect("start_usb");

        let deadline = Instant::now() + Duration::from_secs(3);
        let mut initial_gen = 0u64;
        while Instant::now() < deadline {
            if hello_frames.load(Ordering::Acquire) >= 2 {
                let snap = rt.snapshot_json();
                if let Some(pos) = snap.find("\"sessionGeneration\":") {
                    let rest = &snap[pos + 20..];
                    let digits: String = rest.chars().take_while(|c| c.is_ascii_digit()).collect();
                    initial_gen = digits.parse().unwrap_or(0);
                    if initial_gen >= 2 {
                        break;
                    }
                }
            }
            thread::sleep(Duration::from_millis(5));
        }
        let count_after_timeout = hello_frames.load(Ordering::Acquire);
        assert!(
            count_after_timeout >= 2,
            "expected PrepareTimeout rebuild to send >= 2 CLIENT_HELLO frames, got {count_after_timeout}; snap={}",
            rt.snapshot_json()
        );

        assert!(rt.reconnect_session());
        let deadline2 = Instant::now() + Duration::from_secs(3);
        let mut gen_after_reconnect = 0u64;
        while Instant::now() < deadline2 {
            let count = hello_frames.load(Ordering::Acquire);
            let snap = rt.snapshot_json();
            if let Some(pos) = snap.find("\"sessionGeneration\":") {
                let rest = &snap[pos + 20..];
                let digits: String = rest.chars().take_while(|c| c.is_ascii_digit()).collect();
                gen_after_reconnect = digits.parse().unwrap_or(0);
            }
            if count > count_after_timeout && gen_after_reconnect > initial_gen {
                break;
            }
            thread::sleep(Duration::from_millis(5));
        }
        let count_final = hello_frames.load(Ordering::Acquire);
        let snap_final = rt.snapshot_json();
        peer_stop.store(true, Ordering::Release);
        rt.stop();
        let _ = peer.join();
        unsafe { close(device_fd) };

        assert!(
            count_final > count_after_timeout,
            "reconnect_session() did not send a new CLIENT_HELLO (before={count_after_timeout}, after={count_final}, snap={snap_final})"
        );
        assert!(
            gen_after_reconnect > initial_gen,
            "reconnect_session() did not advance session_generation (before={initial_gen}, after={gen_after_reconnect})"
        );
    }

    /// Finding 2 regression: transient TextInput and Clipboard queued right
    /// before disconnect must NEVER leak to the next connected host.
    #[test]
    fn transient_text_and_clipboard_do_not_leak_across_sessions() {
        extern "C" {
            fn close(fd: c_int) -> c_int;
        }
        let (host1_fd, dev1_fd) = make_nonblock_socketpair();
        let host1_stop = Arc::new(AtomicBool::new(false));
        let host1_stop_bg = Arc::clone(&host1_stop);
        let host1 = thread::spawn(move || {
            let mut hs = HostSession::new(
                RawFdIo(host1_fd),
                SystemMonotonicClock::new(),
                test_host_config(),
                NoopHostBoundary,
            );
            hs.start();
            let mut sent_idr = false;
            while !host1_stop_bg.load(Ordering::Acquire) {
                hs.pump();
                if !sent_idr && hs.state() == SessionState::Streaming {
                    let _ = hs.send_video_frame(&[0, 0, 0, 1, 0x65, 0x88], 1000, true);
                    sent_idr = true;
                }
                thread::sleep(Duration::from_millis(2));
            }
            hs.stop();
            unsafe { close(host1_fd) };
        });

        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        let cfg1 = rt.build_session_config(crate::runtime_abi::RuntimeDeviceConfigC::default());
        rt.start_usb(dev1_fd, cfg1).expect("start_usb host1");
        let d1 = Instant::now() + Duration::from_secs(3);
        while Instant::now() < d1 && !rt.is_usb_streaming() {
            thread::sleep(Duration::from_millis(5));
        }
        assert!(rt.is_usb_streaming(), "host1 did not reach streaming");

        assert!(rt.send_text_input("test-for-first"));
        assert_eq!(
            rt.send_clipboard_text("test-clipboard-for-first"),
            ClipboardSendResult::Queued
        );
        rt.stop();
        host1_stop.store(true, Ordering::Release);
        let _ = host1.join();
        unsafe { close(dev1_fd) };

        let (host2_fd, dev2_fd) = make_nonblock_socketpair();
        let host2_stop = Arc::new(AtomicBool::new(false));
        let host2_stop_bg = Arc::clone(&host2_stop);
        let host2_texts = Arc::new(Mutex::new(Vec::<String>::new()));
        let host2_clips = Arc::new(Mutex::new(Vec::<String>::new()));
        let texts_bg = Arc::clone(&host2_texts);
        let clips_bg = Arc::clone(&host2_clips);
        let host2 = thread::spawn(move || {
            let mut hs = HostSession::new(
                RawFdIo(host2_fd),
                SystemMonotonicClock::new(),
                test_host_config(),
                NoopHostBoundary,
            );
            hs.start();
            let mut sent_idr = false;
            while !host2_stop_bg.load(Ordering::Acquire) {
                hs.pump();
                if !sent_idr && hs.state() == SessionState::Streaming {
                    let _ = hs.send_video_frame(&[0, 0, 0, 1, 0x65, 0x88], 1000, true);
                    sent_idr = true;
                }
                for msg in hs.take_text_input_messages() {
                    texts_bg.lock().unwrap().push(msg.text);
                }
                for clip in hs.take_clipboard_texts() {
                    clips_bg.lock().unwrap().push(clip.text);
                }
                thread::sleep(Duration::from_millis(2));
            }
            hs.stop();
            unsafe { close(host2_fd) };
        });

        let cfg2 = rt.build_session_config(crate::runtime_abi::RuntimeDeviceConfigC::default());
        rt.start_usb(dev2_fd, cfg2).expect("start_usb host2");
        let d2 = Instant::now() + Duration::from_secs(3);
        while Instant::now() < d2 && !rt.is_usb_streaming() {
            thread::sleep(Duration::from_millis(5));
        }
        assert!(rt.is_usb_streaming(), "host2 did not reach streaming");

        assert!(rt.send_text_input("test-for-second"));
        let d3 = Instant::now() + Duration::from_secs(2);
        while Instant::now() < d3 {
            if host2_texts
                .lock()
                .unwrap()
                .iter()
                .any(|t| t == "test-for-second")
            {
                break;
            }
            thread::sleep(Duration::from_millis(5));
        }
        host2_stop.store(true, Ordering::Release);
        rt.stop();
        let _ = host2.join();
        unsafe { close(dev2_fd) };

        let got_texts = host2_texts.lock().unwrap().clone();
        let got_clips = host2_clips.lock().unwrap().clone();
        assert!(
            got_texts.iter().all(|t| t != "test-for-first"),
            "Host #1 text leaked to Host #2: {got_texts:?}"
        );
        assert!(
            got_clips.iter().all(|c| c != "test-clipboard-for-first"),
            "Host #1 clipboard leaked to Host #2: {got_clips:?}"
        );
    }

    /// Finding 3 regression: PeerDisconnected keeps the USB worker alive in
    /// disconnected-hold and reconnect_session() reconnects on the same fd.
    #[test]
    fn usb_peer_disconnected_enters_hold_and_reconnects_on_same_fd() {
        extern "C" {
            fn close(fd: c_int) -> c_int;
        }
        let (host_fd, device_fd) = make_nonblock_socketpair();
        let host_stop = Arc::new(AtomicBool::new(false));
        let host_stop_bg = Arc::clone(&host_stop);
        let do_disconnect = Arc::new(AtomicBool::new(false));
        let do_disconnect_bg = Arc::clone(&do_disconnect);
        let host_streaming_count = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let host_streaming_bg = Arc::clone(&host_streaming_count);

        let host = thread::spawn(move || {
            let mut hs = HostSession::new(
                RawFdIo(host_fd),
                SystemMonotonicClock::new(),
                test_host_config(),
                NoopHostBoundary,
            );
            hs.start();
            let mut sent_idr = false;
            let mut phase = 0u8;
            while !host_stop_bg.load(Ordering::Acquire) {
                hs.pump();
                if !sent_idr && hs.state() == SessionState::Streaming {
                    let _ = hs.send_video_frame(&[0, 0, 0, 1, 0x65, 0x88], 1000, true);
                    sent_idr = true;
                    host_streaming_bg.fetch_add(1, Ordering::AcqRel);
                }
                if phase == 0 && do_disconnect_bg.load(Ordering::Acquire) {
                    hs.request_disconnect();
                    phase = 1;
                }
                if phase == 1 && hs.is_terminal() {
                    hs.stop();
                    hs = HostSession::new(
                        RawFdIo(host_fd),
                        SystemMonotonicClock::new(),
                        test_host_config(),
                        NoopHostBoundary,
                    );
                    hs.start();
                    sent_idr = false;
                    phase = 2;
                }
                thread::sleep(Duration::from_millis(2));
            }
            hs.stop();
            unsafe { close(host_fd) };
        });

        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        let cfg = rt.build_session_config(crate::runtime_abi::RuntimeDeviceConfigC::default());
        rt.start_usb(device_fd, cfg).expect("start_usb");

        let d1 = Instant::now() + Duration::from_secs(3);
        while Instant::now() < d1
            && !(host_streaming_count.load(Ordering::Acquire) >= 1
                && rt.snapshot_json().contains("\"session\":\"streaming\""))
        {
            thread::sleep(Duration::from_millis(5));
        }
        assert!(rt.is_usb_streaming(), "initial session failed to stream");
        let initial_snap = rt.snapshot_json();
        assert!(
            host_streaming_count.load(Ordering::Acquire) >= 1
                && initial_snap.contains("\"session\":\"streaming\""),
            "initial session failed to reach strict streaming: {initial_snap}"
        );

        do_disconnect.store(true, Ordering::Release);
        let d2 = Instant::now() + Duration::from_secs(3);
        while Instant::now() < d2 {
            let snap = rt.snapshot_json();
            if snap.contains("\"session\":\"disconnected\"")
                && snap.contains("\"failure\":\"peer_disconnected\"")
            {
                break;
            }
            thread::sleep(Duration::from_millis(5));
        }
        let hold_snap = rt.snapshot_json();
        assert!(
            hold_snap.contains("\"session\":\"disconnected\""),
            "expected disconnected-hold state: {hold_snap}"
        );
        assert!(
            hold_snap.contains("\"failure\":\"peer_disconnected\""),
            "expected peer_disconnected failure: {hold_snap}"
        );
        assert!(
            rt.is_running(),
            "runtime must remain running in disconnected-hold"
        );

        assert!(rt.reconnect_session(), "reconnect_session() returned false");
        let d3 = Instant::now() + Duration::from_secs(3);
        while Instant::now() < d3 {
            let snap = rt.snapshot_json();
            if host_streaming_count.load(Ordering::Acquire) >= 2
                && snap.contains("\"session\":\"streaming\"")
            {
                break;
            }
            thread::sleep(Duration::from_millis(5));
        }
        let final_snap = rt.snapshot_json();
        let streaming_count = host_streaming_count.load(Ordering::Acquire);
        host_stop.store(true, Ordering::Release);
        rt.stop();
        let _ = host.join();
        unsafe { close(device_fd) };

        assert!(
            streaming_count >= 2 && final_snap.contains("\"session\":\"streaming\""),
            "failed to reconnect to streaming on same fd (count={streaming_count}, snap={final_snap})"
        );
    }

    #[test]
    fn exiting_stale_worker_does_not_clear_new_session_state() {
        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        let shared = Arc::clone(&rt.shared);
        shared.active_usb_gen.store(2, Ordering::Release);
        shared.active_lan_gen.store(2, Ordering::Release);

        let initial_epoch = shared.session_epoch.load(Ordering::Acquire);
        shared.enqueue_command(RuntimeCommand::SetSurface(RuntimeSurface::default(), 0));
        shared.enqueue_command(RuntimeCommand::RequestIdr);
        shared.push_inbound_clipboard("new-session-clip");
        let _ = shared.mic.ring.push(&[1, 2, 3, 4], 48_000, 1, 2);

        // Stale USB and LAN worker exits (gen 1 != current gen 2) must be no-ops.
        assert!(!clear_transient_if_current(
            &shared,
            &shared.active_usb_gen,
            1
        ));
        assert!(!clear_transient_if_current(
            &shared,
            &shared.active_lan_gen,
            1
        ));
        assert_eq!(shared.session_epoch.load(Ordering::Acquire), initial_epoch);
        assert_eq!(shared.commands.lock().unwrap().len(), 2);
        assert_eq!(shared.clipboard_inbound.lock().unwrap().len(), 1);
        assert!(!shared.mic.ring.is_empty());

        // Current generation exit (gen 2) must clear transient state and bump epoch.
        assert!(clear_transient_if_current(
            &shared,
            &shared.active_usb_gen,
            2
        ));
        assert_eq!(
            shared.session_epoch.load(Ordering::Acquire),
            initial_epoch + 1
        );
        assert_eq!(shared.commands.lock().unwrap().len(), 1); // SetSurface preserved
        assert!(shared.clipboard_inbound.lock().unwrap().is_empty());
        assert!(shared.mic.ring.is_empty());
    }

    #[derive(Clone, Default)]
    struct CapturingMic {
        callbacks: Arc<Mutex<Vec<PcmCallback>>>,
    }

    impl NativeMicCapturer for CapturingMic {
        fn open_mic(
            &mut self,
            _sample_rate_hz: u32,
            _channels: u8,
            _aec_ns_enabled: bool,
            callback: PcmCallback,
        ) -> bool {
            self.callbacks.lock().unwrap().push(callback);
            true
        }

        fn close_mic(&mut self) {}

        fn set_muted(&self, _muted: bool) {}

        fn state(&self) -> crate::mic_abi::MicState {
            crate::mic_abi::MicState::default()
        }
    }

    #[test]
    fn native_mic_rejects_stale_callbacks_after_stop_and_restart() {
        let mic = CapturingMic::default();
        let captured = Arc::clone(&mic.callbacks);
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);
        let loud_pcm: Vec<u8> = [16_000i16; 16]
            .into_iter()
            .flat_map(i16::to_le_bytes)
            .collect();

        // Generation 1: unmuted.
        assert!(rt.start_native_mic(48_000, 1, false, false));
        let cb1 = captured.lock().unwrap()[0].clone();
        rt.stop_native_mic();

        // Late callback from stopped generation 1 must be ignored.
        cb1(&loud_pcm, 48_000, 1);
        assert!(rt.shared.mic.ring.is_empty());
        assert_eq!(rt.get_native_mic_rms_level(), 0.0);

        // Generation 2: restarted unmuted; gen 1 callback still ignored, gen 2 accepted.
        assert!(rt.start_native_mic(48_000, 1, false, false));
        let cb2 = captured.lock().unwrap()[1].clone();

        cb1(&loud_pcm, 48_000, 1);
        assert!(rt.shared.mic.ring.is_empty());
        assert_eq!(rt.get_native_mic_rms_level(), 0.0);

        cb2(&loud_pcm, 48_000, 1);
        let pkt = rt.shared.mic.ring.pop().expect("gen 2 pcm accepted");
        assert!(pkt.len == loud_pcm.len());
        assert!(pkt.callback_token > 0);
        assert!(rt.get_native_mic_rms_level() > 0.0);

        rt.stop_native_mic();
        assert_eq!(rt.get_native_mic_rms_level(), 0.0);
    }

    #[test]
    fn runtime_commands_queue_bounds_input_flood_and_preserves_set_surface() {
        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        let shared = Arc::clone(&rt.shared);

        shared.enqueue_command(RuntimeCommand::SetSurface(
            RuntimeSurface {
                address: 0xDEAD,
                owner: None,
            },
            0,
        ));
        for i in 0..(MAX_RUNTIME_COMMANDS + 200) {
            shared.enqueue_command(RuntimeCommand::SendInput(InputEvent {
                x: i as f32,
                ..InputEvent::default()
            }));
        }

        let q = shared.commands.lock().unwrap();
        assert_eq!(q.len(), MAX_RUNTIME_COMMANDS);
        assert!(matches!(
            q.front().unwrap().command,
            RuntimeCommand::SetSurface(ref s, _) if s.address == 0xDEAD
        ));
        let last_x = match q.back().unwrap().command {
            RuntimeCommand::SendInput(ref ev) => ev.x,
            _ => panic!("expected trailing SendInput"),
        };
        assert_eq!(last_x, (MAX_RUNTIME_COMMANDS + 199) as f32);
    }

    #[test]
    fn surface_detach_ack_tracks_sequence_across_interleaved_detaches() {
        const { assert!(SURFACE_DETACH_WAIT_MS >= 500) };
        let rt = Arc::new(MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        ));
        let shared = Arc::clone(&rt.shared);
        shared.running.store(true, Ordering::Release);

        // Interleave T0: null (seq 1) -> T1: win2 -> T2: null (seq 2).
        let (t0_done_tx, t0_done_rx) = std::sync::mpsc::channel();
        let (t2_done_tx, t2_done_rx) = std::sync::mpsc::channel();

        let rt0 = Arc::clone(&rt);
        let t0 = thread::spawn(move || {
            unsafe {
                rt0.set_surface_owned(std::ptr::null_mut(), None);
            }
            let _ = t0_done_tx.send(());
        });
        let deadline = Instant::now() + Duration::from_secs(1);
        while shared.surface_detach_req.load(Ordering::Acquire) < 1 && Instant::now() < deadline {
            thread::yield_now();
        }
        assert_eq!(shared.surface_detach_req.load(Ordering::Acquire), 1);

        unsafe {
            rt.set_surface_owned(0x2222 as *mut c_void, None);
        }

        let rt2 = Arc::clone(&rt);
        let t2 = thread::spawn(move || {
            unsafe {
                rt2.set_surface_owned(std::ptr::null_mut(), None);
            }
            let _ = t2_done_tx.send(());
        });
        let deadline = Instant::now() + Duration::from_secs(1);
        while shared.surface_detach_req.load(Ordering::Acquire) < 2 && Instant::now() < deadline {
            thread::yield_now();
        }
        assert_eq!(shared.surface_detach_req.load(Ordering::Acquire), 2);

        // Verify queue preserves seq 1, then win2 (seq 0), then seq 2 in strict order.
        {
            let q = shared.commands.lock().unwrap();
            assert_eq!(q.len(), 3);
            assert!(matches!(
                q[0].command,
                RuntimeCommand::SetSurface(ref s, 1) if s.address == 0
            ));
            assert!(matches!(
                q[1].command,
                RuntimeCommand::SetSurface(ref s, 0) if s.address == 0x2222
            ));
            assert!(matches!(
                q[2].command,
                RuntimeCommand::SetSurface(ref s, 2) if s.address == 0
            ));
        }

        // Ack only seq 1: T0 must return while T2 stays blocked until seq 2 is acked.
        shared.ack_surface_detach(1);
        t0_done_rx
            .recv_timeout(Duration::from_millis(200))
            .expect("T0 should wake once seq 1 is acked");
        assert!(
            t2_done_rx.recv_timeout(Duration::from_millis(80)).is_err(),
            "T2 must not return when only seq 1 has been acked"
        );

        // Ack seq 2 (simulating worker completing second detach): T2 wakes cleanly.
        shared.ack_surface_detach(2);
        t2_done_rx
            .recv_timeout(Duration::from_millis(200))
            .expect("T2 should wake once seq 2 is acked");
        t0.join().unwrap();
        t2.join().unwrap();

        // Worker exit must advance ack to the highest requested sequence so waiters wake.
        let rt3 = Arc::clone(&rt);
        let (t3_done_tx, t3_done_rx) = std::sync::mpsc::channel();
        let t3 = thread::spawn(move || {
            unsafe {
                rt3.set_surface_owned(std::ptr::null_mut(), None);
            }
            let _ = t3_done_tx.send(());
        });
        let deadline = Instant::now() + Duration::from_secs(1);
        while shared.surface_detach_req.load(Ordering::Acquire) < 3 && Instant::now() < deadline {
            thread::yield_now();
        }
        assert_eq!(shared.surface_detach_req.load(Ordering::Acquire), 3);
        assert!(t3_done_rx.recv_timeout(Duration::from_millis(50)).is_err());
        shared.ack_all_surface_detaches();
        t3_done_rx
            .recv_timeout(Duration::from_millis(200))
            .expect("worker exit ack should wake pending seq 3 detach waiter");
        shared.running.store(false, Ordering::Release);
        t3.join().unwrap();
    }

    struct FlakyReconnectSession {
        streaming: bool,
        pumped: bool,
        stats: LanLinkStats,
        stop_signal: Option<Arc<AtomicBool>>,
    }

    impl LanTransportSession for FlakyReconnectSession {
        fn pump(&mut self) -> bool {
            if self.pumped {
                return false;
            }
            self.pumped = true;
            if let Some(ref flag) = self.stop_signal {
                flag.store(true, Ordering::Release);
            }
            false
        }
        fn interrupt(&self) {}
        fn stats(&self) -> LanLinkStats {
            self.stats.clone()
        }
        fn is_streaming(&self) -> bool {
            self.streaming
        }
        fn tcp_port(&self) -> u16 {
            if self.stats.ip.is_empty() {
                0
            } else {
                17555
            }
        }
        fn terminal_failure(&self) -> Option<SessionFailure> {
            Some(SessionFailure::IoError)
        }
    }

    struct FlakyReconnectConnector {
        calls: Arc<std::sync::atomic::AtomicUsize>,
        recovered: Arc<AtomicBool>,
    }

    impl LanTransportConnector for FlakyReconnectConnector {
        fn connect(
            &self,
            _options: &LanConnectOptions,
            _cancel: &AtomicBool,
            _media: LanRuntimeMedia,
        ) -> Result<Box<dyn LanTransportSession>, String> {
            let idx = self.calls.fetch_add(1, Ordering::AcqRel);
            let stats = LanLinkStats {
                ip: "127.0.0.1".to_owned(),
                fingerprint: "AA:BB:CC:DD".to_owned(),
                ..LanLinkStats::default()
            };
            match idx {
                0 => Ok(Box::new(FlakyReconnectSession {
                    streaming: true,
                    pumped: false,
                    stats,
                    stop_signal: None,
                })),
                1 => Err("transient connect refused".to_owned()),
                _ => Ok(Box::new(FlakyReconnectSession {
                    streaming: true,
                    pumped: false,
                    stats,
                    stop_signal: Some(Arc::clone(&self.recovered)),
                })),
            }
        }
    }

    #[test]
    fn lan_auto_reconnect_retries_when_connect_fails_within_budget() {
        let calls = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let recovered = Arc::new(AtomicBool::new(false));
        let connector = Arc::new(FlakyReconnectConnector {
            calls: Arc::clone(&calls),
            recovered: Arc::clone(&recovered),
        });
        let rt =
            MobileSessionRuntime::new(TestDecoder::default(), TestAudio, CapturingMic::default());
        let shared = Arc::clone(&rt.shared);
        shared.active_lan_gen.store(1, Ordering::Release);
        shared.lan_running.store(true, Ordering::Release);
        let cancel = Arc::new(AtomicBool::new(false));
        let opts = LanConnectOptions {
            host_ip: "127.0.0.1".to_owned(),
            tcp_port: 17555,
            expected_fingerprint: "AA:BB:CC:DD".to_owned(),
            ..LanConnectOptions::default()
        };

        let worker_shared = Arc::clone(&shared);
        let worker_cancel = Arc::clone(&cancel);
        let handle = thread::spawn(move || {
            lan_worker_main(
                worker_shared,
                1,
                connector,
                opts,
                DeviceSessionConfig::default(),
                worker_cancel,
                1,
            );
        });

        // Wait for recovery on 2nd reconnect attempt (call index 2), then stop worker.
        let deadline = Instant::now() + Duration::from_secs(5);
        while !recovered.load(Ordering::Acquire) && Instant::now() < deadline {
            thread::sleep(Duration::from_millis(10));
        }
        assert!(
            recovered.load(Ordering::Acquire),
            "expected LAN worker to recover after transient connect() failure"
        );
        assert!(calls.load(Ordering::Acquire) >= 3);
        cancel.store(true, Ordering::Release);
        shared.wake.signal();
        handle.join().unwrap();
    }

    #[test]
    fn unexpected_worker_exit_resets_touch_pen_down_and_stops_native_mic() {
        let rt =
            MobileSessionRuntime::new(TestDecoder::default(), TestAudio, CapturingMic::default());
        let shared = Arc::clone(&rt.shared);

        // Enable touch, set pen tip down (which suppresses touch frames), and start mic.
        {
            let mut touch = shared.touch.lock().unwrap();
            let _ = touch.set_touch_enabled(true, 1_000);
            touch.set_viewport(1920, 1200);
            touch.note_pen_activity(PenPhase::Down, 1_000_000);
            let suppressed = touch.process_touch_single(0, 1, 0.5, 0.5, 2_000_000);
            assert!(
                suppressed.is_empty(),
                "touch must be suppressed while pen tip is down"
            );
        }
        assert!(rt.start_native_mic(48_000, 1, false, false));
        assert!(rt.is_native_mic_running());

        // Simulate current-generation unexpected worker exit (gen 2).
        shared.active_usb_gen.store(2, Ordering::Release);
        assert!(clear_transient_if_current(
            &shared,
            &shared.active_usb_gen,
            2
        ));

        // Native mic must be stopped and snapshot updated.
        assert!(!rt.is_native_mic_running());
        assert!(!shared.snapshot.lock().unwrap().mic_active);
        assert!(shared.mic.ring.is_empty());

        // Touch state must be reset so the next session delivers touch frames immediately.
        let events = {
            let mut touch = shared.touch.lock().unwrap();
            touch.process_touch_single(0, 1, 0.5, 0.5, 3_000_000)
        };
        assert!(
            !events.is_empty(),
            "next session touch frame must not be suppressed"
        );
    }

    #[test]
    fn native_mic_queries_and_mute_do_not_block_behind_slow_open_mic() {
        use std::sync::mpsc;

        struct BlockingMic {
            entered_tx: Option<mpsc::Sender<()>>,
            release_rx: Option<Arc<Mutex<mpsc::Receiver<()>>>>,
            last_muted: Arc<AtomicBool>,
        }

        impl Default for BlockingMic {
            fn default() -> Self {
                Self {
                    entered_tx: None,
                    release_rx: None,
                    last_muted: Arc::new(AtomicBool::new(false)),
                }
            }
        }

        impl NativeMicCapturer for BlockingMic {
            fn open_mic(
                &mut self,
                _sample_rate_hz: u32,
                _channels: u8,
                _aec_ns_enabled: bool,
                _callback: PcmCallback,
            ) -> bool {
                if let Some(tx) = &self.entered_tx {
                    let _ = tx.send(());
                }
                if let Some(rx) = &self.release_rx {
                    let _ = rx
                        .lock()
                        .unwrap_or_else(|e| e.into_inner())
                        .recv_timeout(Duration::from_secs(5));
                }
                true
            }

            fn close_mic(&mut self) {}

            fn set_muted(&self, muted: bool) {
                self.last_muted.store(muted, Ordering::Release);
            }

            fn state(&self) -> crate::mic_abi::MicState {
                crate::mic_abi::MicState::default()
            }
        }

        let (entered_tx, entered_rx) = mpsc::channel();
        let (release_tx, release_rx) = mpsc::channel();
        let last_muted = Arc::new(AtomicBool::new(false));
        let mic = BlockingMic {
            entered_tx: Some(entered_tx),
            release_rx: Some(Arc::new(Mutex::new(release_rx))),
            last_muted: Arc::clone(&last_muted),
        };
        let rt = Arc::new(MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            mic,
        ));

        let rt_bg = Arc::clone(&rt);
        let starter = thread::spawn(move || rt_bg.start_native_mic(48_000, 1, true, false));

        // Wait until open_mic() is actively blocked while holding capturer mutex.
        entered_rx
            .recv_timeout(Duration::from_secs(2))
            .expect("open_mic entered");

        // All lock-free mic queries and local mute must return immediately without stalling.
        let t0 = Instant::now();
        assert!(!rt.is_native_mic_running());
        assert_eq!(rt.get_native_mic_rms_level(), 0.0);
        assert!(!rt.is_native_mic_local_muted());
        rt.set_native_mic_local_muted(true);
        assert!(rt.is_native_mic_local_muted());
        assert!(
            t0.elapsed() < Duration::from_millis(200),
            "mic queries/mute blocked behind open_mic: {:?}",
            t0.elapsed()
        );

        let _ = release_tx.send(());
        assert!(starter.join().unwrap());
        assert!(rt.is_native_mic_running());
        // Mute requested during open_mic must have been applied on completion.
        assert!(last_muted.load(Ordering::Acquire));
        assert!(rt.is_native_mic_local_muted());
    }

    #[test]
    fn stale_exiting_lan_worker_blocked_in_close_mic_cannot_clobber_new_session() {
        use std::sync::mpsc;

        struct CloseBlockingMic {
            entered_tx: Option<mpsc::Sender<()>>,
            release_rx: Option<Arc<Mutex<mpsc::Receiver<()>>>>,
            blocked_once: AtomicBool,
        }

        impl Default for CloseBlockingMic {
            fn default() -> Self {
                Self {
                    entered_tx: None,
                    release_rx: None,
                    blocked_once: AtomicBool::new(false),
                }
            }
        }

        impl NativeMicCapturer for CloseBlockingMic {
            fn open_mic(
                &mut self,
                _sample_rate_hz: u32,
                _channels: u8,
                _aec_ns_enabled: bool,
                _callback: PcmCallback,
            ) -> bool {
                true
            }

            fn close_mic(&mut self) {
                if !self.blocked_once.swap(true, Ordering::AcqRel) {
                    if let Some(tx) = &self.entered_tx {
                        let _ = tx.send(());
                    }
                    if let Some(rx) = &self.release_rx {
                        let _ = rx
                            .lock()
                            .unwrap_or_else(|e| e.into_inner())
                            .recv_timeout(Duration::from_secs(5));
                    }
                }
            }

            fn set_muted(&self, _muted: bool) {}

            fn state(&self) -> crate::mic_abi::MicState {
                crate::mic_abi::MicState::default()
            }
        }

        struct ImmediateFailLanConnector;

        impl LanTransportConnector for ImmediateFailLanConnector {
            fn connect(
                &self,
                _options: &LanConnectOptions,
                _cancel: &AtomicBool,
                _media: LanRuntimeMedia,
            ) -> Result<Box<dyn LanTransportSession>, String> {
                Err("fatal simulated connect failure".to_owned())
            }
        }

        struct BlockingLanConnector {
            started: Arc<AtomicBool>,
        }

        impl LanTransportConnector for BlockingLanConnector {
            fn connect(
                &self,
                _options: &LanConnectOptions,
                cancel: &AtomicBool,
                _media: LanRuntimeMedia,
            ) -> Result<Box<dyn LanTransportSession>, String> {
                self.started.store(true, Ordering::Release);
                while !cancel.load(Ordering::Acquire) {
                    thread::sleep(Duration::from_millis(5));
                }
                Err("cancelled".to_owned())
            }
        }

        let (close_entered_tx, close_entered_rx) = mpsc::channel();
        let (close_release_tx, close_release_rx) = mpsc::channel();
        let mic = CloseBlockingMic {
            entered_tx: Some(close_entered_tx),
            release_rx: Some(Arc::new(Mutex::new(close_release_rx))),
            blocked_once: AtomicBool::new(false),
        };
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);
        rt.set_lan_connector(Some(Arc::new(ImmediateFailLanConnector)));

        let opts = LanConnectOptions {
            host_ip: "127.0.0.1".to_owned(),
            tcp_port: 17556,
            expected_fingerprint: "AA:BB:CC:DD".to_owned(),
            ..LanConnectOptions::default()
        };
        rt.start_lan(opts.clone()).expect("start gen 1 LAN worker");

        // Wait until old worker exits its loop while current and blocks inside close_mic().
        close_entered_rx
            .recv_timeout(Duration::from_secs(2))
            .expect("old LAN worker entered close_mic");

        // stop_lan() waits WORKER_STOP_TIMEOUT (250ms), times out, bumps active_lan_gen, and reaps.
        let t0 = Instant::now();
        rt.stop_lan();
        assert!(
            t0.elapsed() >= Duration::from_millis(200),
            "expected stop_lan() to time out waiting on blocked worker, got {:?}",
            t0.elapsed()
        );
        let exits_before_new = rt.shared.worker_exits.load(Ordering::Acquire);

        // Start a brand-new LAN session while the old worker is still blocked in close_mic().
        let new_started = Arc::new(AtomicBool::new(false));
        rt.set_lan_connector(Some(Arc::new(BlockingLanConnector {
            started: Arc::clone(&new_started),
        })));
        rt.start_lan(opts).expect("start gen 2 LAN worker");
        let deadline = Instant::now() + Duration::from_secs(2);
        while !new_started.load(Ordering::Acquire) && Instant::now() < deadline {
            thread::sleep(Duration::from_millis(5));
        }
        assert!(new_started.load(Ordering::Acquire));
        assert!(rt.is_lan_running());
        let expected_state = rt.shared.snapshot.lock().unwrap().state.clone();
        assert_ne!(expected_state, "idle");
        assert_ne!(expected_state, "disconnected");

        // Unblock old worker's close_mic() and give it time to finish its exit path.
        let _ = close_release_tx.send(());
        thread::sleep(Duration::from_millis(80));

        assert!(
            rt.is_lan_running(),
            "stale LAN worker exit clobbered new session's lan_running"
        );
        let state_after = rt.shared.snapshot.lock().unwrap().state.clone();
        assert_ne!(
            state_after, "idle",
            "stale LAN worker exit clobbered new session's state to idle"
        );
        assert_ne!(
            state_after, "disconnected",
            "stale LAN worker exit clobbered new session's state to disconnected"
        );
        assert_eq!(
            rt.shared.worker_exits.load(Ordering::Acquire),
            exits_before_new,
            "stale LAN worker must not increment worker_exits"
        );

        rt.stop_lan();
    }

    #[test]
    fn stale_exiting_usb_worker_blocked_in_close_mic_cannot_clobber_new_session() {
        use std::sync::mpsc;

        struct CloseBlockingMic {
            entered_tx: Option<mpsc::Sender<()>>,
            release_rx: Option<Arc<Mutex<mpsc::Receiver<()>>>>,
            blocked_once: AtomicBool,
        }

        impl Default for CloseBlockingMic {
            fn default() -> Self {
                Self {
                    entered_tx: None,
                    release_rx: None,
                    blocked_once: AtomicBool::new(false),
                }
            }
        }

        impl NativeMicCapturer for CloseBlockingMic {
            fn open_mic(
                &mut self,
                _sample_rate_hz: u32,
                _channels: u8,
                _aec_ns_enabled: bool,
                _callback: PcmCallback,
            ) -> bool {
                true
            }

            fn close_mic(&mut self) {
                if !self.blocked_once.swap(true, Ordering::AcqRel) {
                    if let Some(tx) = &self.entered_tx {
                        let _ = tx.send(());
                    }
                    if let Some(rx) = &self.release_rx {
                        let _ = rx
                            .lock()
                            .unwrap_or_else(|e| e.into_inner())
                            .recv_timeout(Duration::from_secs(5));
                    }
                }
            }

            fn set_muted(&self, _muted: bool) {}

            fn state(&self) -> crate::mic_abi::MicState {
                crate::mic_abi::MicState::default()
            }
        }

        let (close_entered_tx, close_entered_rx) = mpsc::channel();
        let (close_release_tx, close_release_rx) = mpsc::channel();
        let mic = CloseBlockingMic {
            entered_tx: Some(close_entered_tx),
            release_rx: Some(Arc::new(Mutex::new(close_release_rx))),
            blocked_once: AtomicBool::new(false),
        };
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);

        // Pair 1: close peer end immediately so USB worker exits quickly into close_mic().
        use std::os::fd::FromRawFd;
        let (host_fd1, dev_fd1) = make_nonblock_socketpair();
        let (host_fd1, dev_fd1) = unsafe {
            (
                OwnedFd::from_raw_fd(host_fd1),
                OwnedFd::from_raw_fd(dev_fd1),
            )
        };
        rt.start_usb_owned(dev_fd1, DeviceSessionConfig::default())
            .expect("start gen 1 USB worker");
        drop(host_fd1);

        close_entered_rx
            .recv_timeout(Duration::from_secs(2))
            .expect("old USB worker entered close_mic");

        // stop() waits 250ms, times out, bumps active_usb_gen, and spawns reaper.
        let t0 = Instant::now();
        rt.stop();
        assert!(
            t0.elapsed() >= Duration::from_millis(200),
            "expected stop() to time out waiting on blocked USB worker, got {:?}",
            t0.elapsed()
        );
        let exits_before_new = rt.shared.worker_exits.load(Ordering::Acquire);

        // Start a brand-new USB session while old USB worker is still blocked in close_mic().
        let (host_fd2, dev_fd2) = make_nonblock_socketpair();
        let (host_fd2, dev_fd2) = unsafe {
            (
                OwnedFd::from_raw_fd(host_fd2),
                OwnedFd::from_raw_fd(dev_fd2),
            )
        };
        let cfg2 = rt.build_session_config(crate::runtime_abi::RuntimeDeviceConfigC::default());
        rt.start_usb_owned(dev_fd2, cfg2)
            .expect("start gen 2 USB worker");
        let new_gen = rt.shared.active_usb_gen.load(Ordering::Acquire);
        assert!(rt.is_usb_running());

        // Release old worker's close_mic() block and give it time to complete its exit path.
        let _ = close_release_tx.send(());
        thread::sleep(Duration::from_millis(80));

        if !rt.is_usb_running() {
            let snap = rt.shared.snapshot.lock().unwrap();
            panic!(
                "stale USB worker exit clobbered new session's running flag (new_gen={new_gen}, active_gen={}, exits_before={exits_before_new}, exits_after={}, snap_state={:?}, snap_failure={:?}, snap_error={:?})",
                rt.shared.active_usb_gen.load(Ordering::Acquire),
                rt.shared.worker_exits.load(Ordering::Acquire),
                snap.state,
                snap.failure,
                snap.error,
            );
        }
        assert_eq!(
            rt.shared
                .active_usb_stop
                .lock()
                .unwrap()
                .as_ref()
                .map(|(g, _)| *g),
            Some(new_gen),
            "stale USB worker exit cleared new session's active_usb_stop"
        );
        assert_eq!(
            rt.shared.worker_exits.load(Ordering::Acquire),
            exits_before_new,
            "stale USB worker must not increment worker_exits"
        );
        let snap_state = rt.shared.snapshot.lock().unwrap().state.clone();
        assert_ne!(
            snap_state, "idle",
            "stale USB worker exit clobbered new session's snapshot.state"
        );
        assert_ne!(
            snap_state, "disconnected",
            "stale USB worker exit clobbered new session's snapshot.state"
        );
        assert_ne!(snap_state, "failed", "unexpected gen 2 USB session failure");

        rt.stop();
        drop(host_fd2);
    }

    #[test]
    fn concurrent_start_and_stop_native_mic_preserves_running_invariant() {
        use std::sync::mpsc;

        #[derive(Default)]
        struct RacingMic {
            is_open: Arc<AtomicBool>,
            entered_tx: Mutex<Option<mpsc::Sender<()>>>,
            release_rx: Mutex<Option<mpsc::Receiver<()>>>,
        }

        impl NativeMicCapturer for RacingMic {
            fn open_mic(
                &mut self,
                _sample_rate_hz: u32,
                _channels: u8,
                _aec_ns_enabled: bool,
                _callback: PcmCallback,
            ) -> bool {
                self.is_open.store(true, Ordering::Release);
                if let Some(tx) = self.entered_tx.lock().unwrap().take() {
                    let _ = tx.send(());
                }
                if let Some(rx) = self.release_rx.lock().unwrap().take() {
                    let _ = rx.recv_timeout(Duration::from_secs(5));
                }
                true
            }

            fn close_mic(&mut self) {
                self.is_open.store(false, Ordering::Release);
            }

            fn set_muted(&self, _muted: bool) {}

            fn state(&self) -> crate::mic_abi::MicState {
                crate::mic_abi::MicState {
                    open: self.is_open.load(Ordering::Acquire),
                    ..crate::mic_abi::MicState::default()
                }
            }
        }

        for iter in 0..10 {
            let (entered_tx, entered_rx) = mpsc::channel();
            let (release_tx, release_rx) = mpsc::channel();
            let backend_open = Arc::new(AtomicBool::new(false));
            let mic = RacingMic {
                is_open: Arc::clone(&backend_open),
                entered_tx: Mutex::new(Some(entered_tx)),
                release_rx: Mutex::new(Some(release_rx)),
            };
            let rt = Arc::new(MobileSessionRuntime::new(
                TestDecoder::default(),
                TestAudio,
                mic,
            ));

            // Thread A enters open_mic() and pauses while holding capturer lock.
            let rt_start = Arc::clone(&rt);
            let starter = thread::spawn(move || rt_start.start_native_mic(48_000, 1, true, false));
            entered_rx
                .recv_timeout(Duration::from_secs(2))
                .expect("start_native_mic entered open_mic");

            // Thread B calls stop_native_mic() concurrently while open_mic() is in flight.
            let rt_stop = Arc::clone(&rt);
            let stopper = thread::spawn(move || rt_stop.stop_native_mic());

            // Give Thread B a moment to run its pre-lock invalidation and wait on capturer lock.
            thread::sleep(Duration::from_millis(15));
            let _ = release_tx.send(());

            let start_ok = starter.join().unwrap();
            stopper.join().unwrap();

            let open_after = backend_open.load(Ordering::Acquire);
            let running_after = rt.is_native_mic_running();
            let snap_active = rt.shared.snapshot.lock().unwrap().mic_active;
            assert!(
                !start_ok,
                "iter {iter}: start_native_mic must return false when invalidated by stop"
            );
            assert!(
                !open_after && !running_after && !snap_active,
                "iter {iter}: expected all false after concurrent stop (open={open_after}, running={running_after}, snap={snap_active})"
            );
        }
    }

    #[test]
    fn sync_touch_events_enforces_max_runtime_commands_bound() {
        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        let events: Vec<InputEvent> = (0..1_000u32)
            .map(|i| InputEvent {
                kind: InputKind::TouchMove,
                pointer_id: 1,
                flags: 0,
                x: i as f32,
                y: i as f32,
                dx: 0.0,
                dy: 0.0,
                keycode: 0,
                timestamp_us: u64::from(i),
            })
            .collect();
        assert!(rt.shared.sync_touch_events(events));
        let q = rt.shared.commands.lock().unwrap();
        assert!(
            q.len() <= MAX_RUNTIME_COMMANDS,
            "sync_touch_events bypassed MAX_RUNTIME_COMMANDS: len={}",
            q.len()
        );
        assert_eq!(q.len(), MAX_RUNTIME_COMMANDS);
        // Most recent move event should remain at the tail.
        let last_ts = match &q.back().unwrap().command {
            RuntimeCommand::SendInput(ev) => ev.timestamp_us,
            _ => panic!("expected SendInput at back"),
        };
        assert_eq!(last_ts, 999);
    }

    #[test]
    fn runtime_command_overflow_preserves_terminal_input_and_pen_events() {
        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        // Seed critical terminal events: PenPhase::Up, TouchUp, Key (up, flags = 0).
        assert!(rt.send_pen_input(PenPhase::Up as u8, 0, 0.2, 0.3, 0.0, 0.0, 0.0, 0.0));
        assert!(rt.send_input(InputKind::TouchUp as u8, 1, 0, 0.4, 0.5, 0.0, 0.0, 0));
        assert!(rt.send_input(InputKind::Key as u8, 0, 0, 0.0, 0.0, 0.0, 0.0, 0x04));

        // Flood with 600 PenPhase::HoverMove and 600 TouchMove events.
        for i in 0..600u32 {
            assert!(rt.send_pen_input(
                PenPhase::HoverMove as u8,
                0,
                i as f32 * 0.001,
                0.5,
                0.0,
                0.0,
                0.0,
                0.0,
            ));
        }
        let moves: Vec<InputEvent> = (0..600u32)
            .map(|i| InputEvent {
                kind: InputKind::TouchMove,
                pointer_id: 2,
                flags: 0,
                x: i as f32 * 0.001,
                y: 0.5,
                dx: 0.0,
                dy: 0.0,
                keycode: 0,
                timestamp_us: u64::from(i),
            })
            .collect();
        assert!(rt.shared.sync_touch_events(moves));

        let q = rt.shared.commands.lock().unwrap();
        assert!(q.len() <= MAX_RUNTIME_COMMANDS, "len={}", q.len());
        assert!(q.iter().any(|entry| matches!(
            entry.command,
            RuntimeCommand::SendPenInput(PenInputEvent {
                phase: PenPhase::Up,
                ..
            })
        )));
        assert!(q.iter().any(|entry| matches!(
            entry.command,
            RuntimeCommand::SendInput(InputEvent {
                kind: InputKind::TouchUp,
                ..
            })
        )));
        assert!(q.iter().any(|entry| matches!(
            entry.command,
            RuntimeCommand::SendInput(InputEvent {
                kind: InputKind::Key,
                keycode: 0x04,
                ..
            })
        )));
    }

    #[test]
    fn runtime_command_overflow_evicts_multi_touch_move_frame_atomically() {
        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        // Critical multi-touch frame (Down + Move) must never be dropped or split.
        let critical_frame = vec![
            InputEvent {
                kind: InputKind::TouchDown,
                pointer_id: 1,
                flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME,
                x: 0.1,
                y: 0.1,
                dx: 0.0,
                dy: 0.0,
                keycode: 0,
                timestamp_us: 10,
            },
            InputEvent {
                kind: InputKind::TouchMove,
                pointer_id: 2,
                flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME | K_INPUT_FLAG_FRAME_COMMIT,
                x: 0.2,
                y: 0.2,
                dx: 0.0,
                dy: 0.0,
                keycode: 0,
                timestamp_us: 10,
            },
        ];
        // Pure-move multi-touch frame (2 events) must be evicted atomically as a single unit.
        let move_frame = vec![
            InputEvent {
                kind: InputKind::TouchMove,
                pointer_id: 1,
                flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME,
                x: 0.3,
                y: 0.3,
                dx: 0.0,
                dy: 0.0,
                keycode: 0,
                timestamp_us: 20,
            },
            InputEvent {
                kind: InputKind::TouchMove,
                pointer_id: 2,
                flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME | K_INPUT_FLAG_FRAME_COMMIT,
                x: 0.4,
                y: 0.4,
                dx: 0.0,
                dy: 0.0,
                keycode: 0,
                timestamp_us: 20,
            },
        ];
        assert!(rt.shared.sync_touch_events(critical_frame));
        assert!(rt.shared.sync_touch_events(move_frame));

        // Fill the remaining capacity exactly, then push one more critical KeyUp to force eviction.
        let remaining = MAX_RUNTIME_COMMANDS - 4;
        for i in 0..remaining {
            assert!(rt.send_input(InputKind::TouchMove as u8, 3, 0, i as f32, 0.0, 0.0, 0.0, 0,));
        }
        assert_eq!(
            rt.shared.commands.lock().unwrap().len(),
            MAX_RUNTIME_COMMANDS
        );
        assert!(rt.send_input(InputKind::Key as u8, 0, 0, 0.0, 0.0, 0.0, 0.0, 0x28));

        let q = rt.shared.commands.lock().unwrap();
        assert!(q.len() <= MAX_RUNTIME_COMMANDS);
        // Critical multi-touch frame (ts == 10) must be completely intact (2 events).
        let ts10_count = q
            .iter()
            .filter(|e| matches!(e.command, RuntimeCommand::SendInput(ev) if ev.timestamp_us == 10))
            .count();
        assert_eq!(ts10_count, 2, "critical multi-touch frame was damaged");
        // Pure-move multi-touch frame (ts == 20) must be completely evicted (0 events, never 1).
        let ts20_count = q
            .iter()
            .filter(|e| matches!(e.command, RuntimeCommand::SendInput(ev) if ev.timestamp_us == 20))
            .count();
        assert_eq!(
            ts20_count, 0,
            "pure-move multi-touch frame was split instead of evicted atomically"
        );
    }

    #[test]
    fn send_input_preserves_multitouch_frame_commit_under_key_saturation() {
        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        // Exact Codex P1-01 repro: 511 non-droppable Keys, then single-event
        // TouchDown(MULTI_TOUCH_FRAME) + TouchMove(MULTI_TOUCH_FRAME | FRAME_COMMIT).
        for i in 0..511u32 {
            assert!(rt.send_input(
                InputKind::Key as u8,
                0,
                0,
                0.0,
                0.0,
                0.0,
                0.0,
                0x04 + (i % 20),
            ));
        }
        assert!(rt.send_input(
            InputKind::TouchDown as u8,
            1,
            K_INPUT_FLAG_MULTI_TOUCH_FRAME,
            0.25,
            0.35,
            0.0,
            0.0,
            0,
        ));
        {
            let q = rt.shared.commands.lock().unwrap();
            assert_eq!(q.pending_multitouch_len(), 1);
            assert_eq!(q.len(), 511);
        }
        assert!(rt.send_input(
            InputKind::TouchMove as u8,
            2,
            K_INPUT_FLAG_MULTI_TOUCH_FRAME | K_INPUT_FLAG_FRAME_COMMIT,
            0.55,
            0.65,
            0.0,
            0.0,
            0,
        ));

        let q = rt.shared.commands.lock().unwrap();
        assert_eq!(q.pending_multitouch_len(), 0);
        assert!(
            q.len() <= MAX_RUNTIME_COMMANDS,
            "queue exceeded strict bound: len={}",
            q.len()
        );
        assert_eq!(q.len(), MAX_RUNTIME_COMMANDS);
        assert!(q.input_resync_pending());
        let len = q.len();
        match (&q[len - 2].command, &q[len - 1].command) {
            (RuntimeCommand::SendInput(down), RuntimeCommand::SendInput(mv)) => {
                assert_eq!(down.kind, InputKind::TouchDown);
                assert_eq!(down.pointer_id, 1);
                assert_eq!(
                    down.flags & K_INPUT_FLAG_MULTI_TOUCH_FRAME,
                    K_INPUT_FLAG_MULTI_TOUCH_FRAME
                );
                assert_eq!(mv.kind, InputKind::TouchMove);
                assert_eq!(mv.pointer_id, 2);
                assert_ne!(mv.flags & K_INPUT_FLAG_MULTI_TOUCH_FRAME, 0);
                assert_ne!(mv.flags & K_INPUT_FLAG_FRAME_COMMIT, 0);
            }
            _ => panic!("expected atomic TouchDown + TouchMove(FRAME_COMMIT) pair at tail"),
        }
    }

    #[test]
    fn send_input_flushes_pending_multitouch_on_non_mt_cap_and_epoch_reset() {
        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        // 1) Non-multi-touch event flushes staged MT frame first with FRAME_COMMIT set.
        assert!(rt.send_input(
            InputKind::TouchDown as u8,
            1,
            K_INPUT_FLAG_MULTI_TOUCH_FRAME,
            0.1,
            0.2,
            0.0,
            0.0,
            0,
        ));
        assert!(rt.send_input(InputKind::Key as u8, 0, 0, 0.0, 0.0, 0.0, 0.0, 0x28));
        {
            let q = rt.shared.commands.lock().unwrap();
            assert_eq!(q.pending_multitouch_len(), 0);
            assert_eq!(q.len(), 2);
            match &q[0].command {
                RuntimeCommand::SendInput(ev) => {
                    assert_eq!(ev.kind, InputKind::TouchDown);
                    assert_ne!(ev.flags & K_INPUT_FLAG_FRAME_COMMIT, 0);
                }
                _ => panic!("expected flushed TouchDown first"),
            }
            assert!(matches!(
                q[1].command,
                RuntimeCommand::SendInput(InputEvent {
                    kind: InputKind::Key,
                    keycode: 0x28,
                    ..
                })
            ));
        }

        // 2) Session epoch reset drops staged MT frame without leaking across sessions.
        assert!(rt.send_input(
            InputKind::TouchDown as u8,
            3,
            K_INPUT_FLAG_MULTI_TOUCH_FRAME,
            0.3,
            0.4,
            0.0,
            0.0,
            0,
        ));
        assert_eq!(
            rt.shared.commands.lock().unwrap().pending_multitouch_len(),
            1
        );
        let _ = rt.shared.clear_transient_session_state();
        assert_eq!(
            rt.shared.commands.lock().unwrap().pending_multitouch_len(),
            0
        );
        assert_eq!(rt.shared.commands.lock().unwrap().len(), 0);

        // 3) Exceeding MAX_PENDING_MULTITOUCH_CONTACTS flushes cleanly instead of growing unbounded.
        for i in 0..(MAX_PENDING_MULTITOUCH_CONTACTS + 2) {
            assert!(rt.send_input(
                InputKind::TouchMove as u8,
                (i % 10) as u8,
                K_INPUT_FLAG_MULTI_TOUCH_FRAME,
                0.5,
                0.5,
                0.0,
                0.0,
                0,
            ));
        }
        {
            let q = rt.shared.commands.lock().unwrap();
            assert_eq!(q.len(), MAX_PENDING_MULTITOUCH_CONTACTS);
            assert_eq!(q.pending_multitouch_len(), 2);
            match &q.back().unwrap().command {
                RuntimeCommand::SendInput(ev) => {
                    assert_ne!(ev.flags & K_INPUT_FLAG_FRAME_COMMIT, 0);
                }
                _ => panic!("expected committed frame tail"),
            }
        }
    }

    #[test]
    fn command_queue_strictly_bounded_under_2000_key_flood() {
        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        for i in 0..2_000u32 {
            assert!(rt.send_input(
                InputKind::Key as u8,
                0,
                0,
                0.0,
                0.0,
                0.0,
                0.0,
                0x04 + (i % 50),
            ));
            let len = rt.shared.commands.lock().unwrap().len();
            assert!(
                len <= MAX_RUNTIME_COMMANDS,
                "key {i} pushed queue past strict bound: len={len}"
            );
        }
        assert!(rt.send_input(
            InputKind::TouchDown as u8,
            1,
            K_INPUT_FLAG_MULTI_TOUCH_FRAME,
            0.2,
            0.3,
            0.0,
            0.0,
            0,
        ));
        assert!(rt.send_input(
            InputKind::TouchMove as u8,
            2,
            K_INPUT_FLAG_MULTI_TOUCH_FRAME | K_INPUT_FLAG_FRAME_COMMIT,
            0.4,
            0.5,
            0.0,
            0.0,
            0,
        ));
        let (drained, input_resync, pen_resync) = {
            let mut q = rt.shared.commands.lock().unwrap();
            assert_eq!(q.len(), MAX_RUNTIME_COMMANDS);
            assert_eq!(q.droppable_slots(), 0);
            assert!(q.input_resync_pending());
            q.drain_all()
        };
        assert!(input_resync.any());
        assert!(!pen_resync);
        assert_eq!(drained.len(), MAX_RUNTIME_COMMANDS);
        let tail_commit = matches!(
            &drained[drained.len() - 1].command,
            RuntimeCommand::SendInput(ev)
                if ev.kind == InputKind::TouchMove
                    && (ev.flags & K_INPUT_FLAG_FRAME_COMMIT) != 0
        );
        let tail_down = matches!(
            &drained[drained.len() - 2].command,
            RuntimeCommand::SendInput(ev)
                if ev.kind == InputKind::TouchDown
                    && (ev.flags & K_INPUT_FLAG_MULTI_TOUCH_FRAME) != 0
        );
        assert!(tail_down && tail_commit, "touch frame lost at tail");
    }

    #[test]
    fn latest_wins_state_commands_coalesce_in_place() {
        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        for w in 1..=200u32 {
            rt.set_viewport(w, w + 1);
            rt.set_mic_muted(w % 2 == 0);
            let _ = rt.request_idr();
            rt.set_audio_playback_enabled(w % 3 == 0);
            rt.shared.enqueue_surface_command(
                RuntimeSurface {
                    address: w as usize,
                    owner: None,
                },
                false,
            );
        }
        // An acked detach surface must NOT be overwritten or reordered past.
        let detach_seq = rt
            .shared
            .enqueue_surface_command(RuntimeSurface::default(), true);
        assert!(detach_seq.is_some());
        let _ = rt.shared.enqueue_surface_command(
            RuntimeSurface {
                address: 0xDEAD,
                owner: None,
            },
            false,
        );

        let q = rt.shared.commands.lock().unwrap();
        assert_eq!(
            q.len(),
            7,
            "expected 4 coalesced state cmds + 1 unacked surf + 1 acked detach + 1 post-detach surf, got {}",
            q.len()
        );
        assert!(q
            .iter()
            .any(|e| matches!(e.command, RuntimeCommand::SetViewport(200, 201))));
        assert!(q
            .iter()
            .any(|e| matches!(e.command, RuntimeCommand::SetMicMuted(true))));
        assert!(q.iter().any(|e| matches!(
            e.command,
            RuntimeCommand::SetSurface(RuntimeSurface { address: 0, .. }, seq) if seq != 0
        )));
        assert!(q.iter().any(|e| matches!(
            e.command,
            RuntimeCommand::SetSurface(
                RuntimeSurface {
                    address: 0xDEAD,
                    ..
                },
                0
            )
        )));
    }

    #[test]
    fn command_queue_mixed_critical_and_droppable_multitouch_stays_bounded_and_atomic() {
        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        for frame_idx in 0..400u64 {
            let is_critical = frame_idx % 5 == 0;
            let frame = vec![
                InputEvent {
                    kind: if is_critical {
                        InputKind::TouchDown
                    } else {
                        InputKind::TouchMove
                    },
                    pointer_id: 1,
                    flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME,
                    x: frame_idx as f32,
                    y: 0.1,
                    dx: 0.0,
                    dy: 0.0,
                    keycode: 0,
                    timestamp_us: frame_idx,
                },
                InputEvent {
                    kind: InputKind::TouchMove,
                    pointer_id: 2,
                    flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME | K_INPUT_FLAG_FRAME_COMMIT,
                    x: frame_idx as f32,
                    y: 0.2,
                    dx: 0.0,
                    dy: 0.0,
                    keycode: 0,
                    timestamp_us: frame_idx,
                },
            ];
            assert!(rt.shared.sync_touch_events(frame));
            let q = rt.shared.commands.lock().unwrap();
            assert!(q.len() <= MAX_RUNTIME_COMMANDS, "len={}", q.len());
            assert_eq!(
                q.droppable_slots(),
                count_droppable_slots(&q),
                "droppable_slots drifted at frame {frame_idx}"
            );
            // Every multi-touch frame in the queue must remain strictly paired (2 events).
            assert_eq!(
                q.len() % 2,
                0,
                "multi-touch frame split at frame {frame_idx}"
            );
        }
    }

    #[test]
    fn stale_lan_worker_heartbeat_timeout_does_not_clobber_new_session_failure() {
        use std::sync::mpsc;

        struct ControlledLanSession {
            entered_tx: Option<mpsc::Sender<()>>,
            release_rx: Option<Arc<Mutex<mpsc::Receiver<()>>>>,
            terminal_failure: Option<SessionFailure>,
            streaming: bool,
            stats: LanLinkStats,
            pumped: bool,
        }

        impl LanTransportSession for ControlledLanSession {
            fn pump(&mut self) -> bool {
                if !self.pumped {
                    self.pumped = true;
                    if let Some(tx) = self.entered_tx.take() {
                        let _ = tx.send(());
                    }
                    if let Some(rx) = &self.release_rx {
                        let _ = rx
                            .lock()
                            .unwrap_or_else(|e| e.into_inner())
                            .recv_timeout(Duration::from_secs(5));
                    }
                    if self.terminal_failure.is_some() {
                        return false;
                    }
                }
                if self.terminal_failure.is_some() {
                    return false;
                }
                thread::sleep(Duration::from_millis(2));
                true
            }
            fn interrupt(&self) {}
            fn stats(&self) -> LanLinkStats {
                self.stats.clone()
            }
            fn is_streaming(&self) -> bool {
                self.streaming
            }
            fn tcp_port(&self) -> u16 {
                17555
            }
            fn terminal_failure(&self) -> Option<SessionFailure> {
                self.terminal_failure
            }
        }

        struct ControlledLanConnector {
            call: std::sync::atomic::AtomicUsize,
            old_entered_tx: Mutex<Option<mpsc::Sender<()>>>,
            old_release_rx: Arc<Mutex<mpsc::Receiver<()>>>,
        }

        impl LanTransportConnector for ControlledLanConnector {
            fn connect(
                &self,
                _options: &LanConnectOptions,
                _cancel: &AtomicBool,
                _media: LanRuntimeMedia,
            ) -> Result<Box<dyn LanTransportSession>, String> {
                let idx = self.call.fetch_add(1, Ordering::AcqRel);
                let stats = LanLinkStats {
                    ip: "127.0.0.1".to_owned(),
                    fingerprint: "AA:BB:CC:DD".to_owned(),
                    ..LanLinkStats::default()
                };
                if idx == 0 {
                    Ok(Box::new(ControlledLanSession {
                        entered_tx: self.old_entered_tx.lock().unwrap().take(),
                        release_rx: Some(Arc::clone(&self.old_release_rx)),
                        terminal_failure: Some(SessionFailure::HeartbeatTimeout),
                        streaming: false,
                        stats,
                        pumped: false,
                    }))
                } else {
                    Ok(Box::new(ControlledLanSession {
                        entered_tx: None,
                        release_rx: None,
                        terminal_failure: None,
                        streaming: true,
                        stats,
                        pumped: false,
                    }))
                }
            }
        }

        let (entered_tx, entered_rx) = mpsc::channel();
        let (release_tx, release_rx) = mpsc::channel();
        let connector = Arc::new(ControlledLanConnector {
            call: std::sync::atomic::AtomicUsize::new(0),
            old_entered_tx: Mutex::new(Some(entered_tx)),
            old_release_rx: Arc::new(Mutex::new(release_rx)),
        });

        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        rt.set_lan_connector(Some(connector));

        let opts = LanConnectOptions {
            host_ip: "127.0.0.1".to_owned(),
            tcp_port: 17555,
            expected_fingerprint: "AA:BB:CC:DD".to_owned(),
            ..LanConnectOptions::default()
        };
        rt.start_lan(opts.clone()).expect("start lan 1");
        entered_rx
            .recv_timeout(Duration::from_secs(2))
            .expect("old lan worker entered pump");

        // Stop times out while old worker is blocked in pump(), then bumps active_lan_gen.
        rt.stop_lan();

        // Start healthy new LAN session which reaches streaming.
        rt.start_lan(opts).expect("start lan 2");
        let deadline = Instant::now() + Duration::from_secs(2);
        while Instant::now() < deadline {
            if rt.shared.snapshot.lock().unwrap().state == "streaming" {
                break;
            }
            thread::sleep(Duration::from_millis(2));
        }
        assert_eq!(rt.shared.snapshot.lock().unwrap().state, "streaming");

        // Release old LAN worker so it returns false with HeartbeatTimeout.
        let _ = release_tx.send(());
        thread::sleep(Duration::from_millis(60));

        let snap = rt.shared.snapshot.lock().unwrap();
        assert_eq!(snap.state, "streaming", "stale LAN worker clobbered state");
        assert!(
            snap.failure.is_empty(),
            "stale LAN worker polluted snap.failure with {:?}",
            snap.failure
        );
        drop(snap);
        rt.stop_lan();
    }

    #[test]
    fn native_mic_auto_reopens_on_error_preserving_local_muted() {
        #[derive(Default)]
        struct ReopenableMic {
            open_calls: Arc<std::sync::atomic::AtomicUsize>,
            close_calls: Arc<std::sync::atomic::AtomicUsize>,
            is_open: Arc<AtomicBool>,
            muted: Arc<AtomicBool>,
            needs_reopen: Arc<AtomicBool>,
            last_set_muted: Arc<Mutex<Vec<bool>>>,
        }

        impl NativeMicCapturer for ReopenableMic {
            fn open_mic(
                &mut self,
                _sample_rate_hz: u32,
                _channels: u8,
                _aec_ns_enabled: bool,
                _callback: PcmCallback,
            ) -> bool {
                self.open_calls.fetch_add(1, Ordering::AcqRel);
                self.is_open.store(true, Ordering::Release);
                self.needs_reopen.store(false, Ordering::Release);
                true
            }
            fn close_mic(&mut self) {
                self.close_calls.fetch_add(1, Ordering::AcqRel);
                self.is_open.store(false, Ordering::Release);
                self.needs_reopen.store(false, Ordering::Release);
            }
            fn set_muted(&self, muted: bool) {
                self.muted.store(muted, Ordering::Release);
                self.last_set_muted.lock().unwrap().push(muted);
            }
            fn state(&self) -> crate::mic_abi::MicState {
                crate::mic_abi::MicState {
                    sample_rate_hz: 48_000,
                    channels: 1,
                    open: self.is_open.load(Ordering::Acquire),
                    aec_ns_enabled: true,
                    muted: self.muted.load(Ordering::Acquire),
                    needs_reopen: self.needs_reopen.load(Ordering::Acquire),
                    rms_level: 0.0,
                }
            }
        }

        let open_calls = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let needs_reopen = Arc::new(AtomicBool::new(false));
        let muted_flag = Arc::new(AtomicBool::new(false));
        let mic = ReopenableMic {
            open_calls: Arc::clone(&open_calls),
            close_calls: Arc::new(std::sync::atomic::AtomicUsize::new(0)),
            is_open: Arc::new(AtomicBool::new(false)),
            muted: Arc::clone(&muted_flag),
            needs_reopen: Arc::clone(&needs_reopen),
            last_set_muted: Arc::new(Mutex::new(Vec::new())),
        };
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);

        assert!(rt.start_native_mic(48_000, 1, true, true));
        assert_eq!(open_calls.load(Ordering::Acquire), 1);
        assert!(rt.is_native_mic_local_muted());
        assert!(muted_flag.load(Ordering::Acquire));

        // Simulate OH_AudioCapturer on_error() setting needs_reopen while muted.
        needs_reopen.store(true, Ordering::Release);
        assert!(rt.native_mic_needs_reopen());
        assert!(maybe_reopen_native_mic(&rt.shared));
        assert_eq!(open_calls.load(Ordering::Acquire), 2);
        assert!(!rt.native_mic_needs_reopen());
        assert!(rt.is_native_mic_running());
        assert!(
            rt.is_native_mic_local_muted(),
            "auto-reopen must preserve local_muted=true"
        );
        assert!(muted_flag.load(Ordering::Acquire));

        // Cooldown prevents immediate spin-loop reopen.
        needs_reopen.store(true, Ordering::Release);
        assert!(!maybe_reopen_native_mic(&rt.shared));
        assert_eq!(open_calls.load(Ordering::Acquire), 2);

        // Fail closed when permission was denied (even after cooldown expires).
        rt.shared
            .mic
            .last_auto_reopen_ns
            .store(0, Ordering::Release);
        rt.report_mic_permission_denied();
        assert!(!maybe_reopen_native_mic(&rt.shared));
        assert_eq!(open_calls.load(Ordering::Acquire), 2);

        // Fail closed when mic is stopped.
        rt.shared
            .mic
            .permission_denied
            .store(false, Ordering::Release);
        rt.stop_native_mic();
        needs_reopen.store(true, Ordering::Release);
        assert!(!maybe_reopen_native_mic(&rt.shared));
        assert_eq!(open_calls.load(Ordering::Acquire), 2);
    }

    #[derive(Clone, Default)]
    struct CountingMic {
        open_calls: Arc<std::sync::atomic::AtomicUsize>,
        close_calls: Arc<std::sync::atomic::AtomicUsize>,
        fail_open: Arc<AtomicBool>,
        last_muted: Arc<AtomicBool>,
        callbacks: Arc<Mutex<Vec<PcmCallback>>>,
    }

    impl NativeMicCapturer for CountingMic {
        fn open_mic(
            &mut self,
            _sample_rate_hz: u32,
            _channels: u8,
            _aec_ns_enabled: bool,
            callback: PcmCallback,
        ) -> bool {
            self.open_calls.fetch_add(1, Ordering::AcqRel);
            if self.fail_open.load(Ordering::Acquire) {
                return false;
            }
            self.callbacks.lock().unwrap().push(callback);
            true
        }

        fn close_mic(&mut self) {
            self.close_calls.fetch_add(1, Ordering::AcqRel);
        }

        fn set_muted(&self, muted: bool) {
            self.last_muted.store(muted, Ordering::Release);
        }

        fn state(&self) -> crate::mic_abi::MicState {
            crate::mic_abi::MicState::default()
        }
    }

    #[test]
    fn set_native_mic_aec_enabled_reopens_only_when_value_changes() {
        let mic = CountingMic::default();
        let opens = Arc::clone(&mic.open_calls);
        let closes = Arc::clone(&mic.close_calls);
        let fail_open = Arc::clone(&mic.fail_open);
        let last_muted = Arc::clone(&mic.last_muted);
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);

        // Stopped: toggling AEC updates preference without opening/closing capturer.
        assert!(rt.set_native_mic_aec_enabled(false));
        assert!(rt.set_native_mic_aec_enabled(true));
        assert_eq!(opens.load(Ordering::Acquire), 0);
        assert_eq!(closes.load(Ordering::Acquire), 0);

        // Start running with AEC=true, muted=true -> 1 close (pre-open cleanup) + 1 open.
        assert!(rt.start_native_mic(48_000, 1, true, true));
        assert_eq!(opens.load(Ordering::Acquire), 1);
        assert_eq!(closes.load(Ordering::Acquire), 1);

        // No-op toggle (true -> true): must NOT reopen or close capturer.
        assert!(rt.set_native_mic_aec_enabled(true));
        assert_eq!(opens.load(Ordering::Acquire), 1);
        assert_eq!(closes.load(Ordering::Acquire), 1);

        // Actual change (true -> false): exactly 1 close + 1 open, preserving muted state.
        assert!(rt.set_native_mic_aec_enabled(false));
        assert_eq!(opens.load(Ordering::Acquire), 2);
        assert_eq!(closes.load(Ordering::Acquire), 2);
        assert!(rt.is_native_mic_local_muted());
        assert!(last_muted.load(Ordering::Acquire));

        // Failure on reopen propagates false.
        fail_open.store(true, Ordering::Release);
        assert!(!rt.set_native_mic_aec_enabled(true));
        assert_eq!(opens.load(Ordering::Acquire), 3);
        assert_eq!(closes.load(Ordering::Acquire), 3);
        assert!(!rt.is_native_mic_running());
    }

    #[test]
    fn background_lifecycle_stops_native_mic_and_blocks_restart_until_foreground() {
        let mic = CountingMic::default();
        let closes = Arc::clone(&mic.close_calls);
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);

        assert!(rt.start_native_mic(48_000, 1, true, false));
        assert!(rt.is_native_mic_running());
        let closes_before_bg = closes.load(Ordering::Acquire);

        rt.note_lifecycle("background");
        assert!(!rt.is_native_mic_running());
        assert!(!rt.shared.snapshot.lock().unwrap().mic_active);
        assert!(closes.load(Ordering::Acquire) > closes_before_bg);

        // Starting capture while truly backgrounded must be rejected.
        assert!(!rt.start_native_mic(48_000, 1, true, false));
        assert!(!rt.is_native_mic_running());

        // Returning to foreground allows clean restart.
        rt.note_lifecycle("foreground");
        assert!(rt.start_native_mic(48_000, 1, true, false));
        assert!(rt.is_native_mic_running());
        rt.stop_native_mic();
    }

    #[test]
    fn mute_then_unmute_drops_pre_mute_pushed_packets_via_epoch() {
        let mic = CountingMic::default();
        let callbacks = Arc::clone(&mic.callbacks);
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);

        assert!(rt.start_native_mic(48_000, 1, true, false));
        let cb = callbacks.lock().unwrap()[0].clone();
        let loud_pcm: Vec<u8> = [12_000i16; 8]
            .into_iter()
            .flat_map(i16::to_le_bytes)
            .collect();
        let token = rt.shared.mic.callback_token.load(Ordering::Acquire);
        let pre_mute_epoch = rt.shared.mic.ring.epoch();

        // Simulate a callback captured before mute pushing right after clear/unmute.
        rt.set_native_mic_local_muted(true);
        assert_eq!(
            rt.shared
                .mic
                .ring
                .push_with_epoch(&loud_pcm, 48_000, 1, token, pre_mute_epoch),
            0
        );
        rt.set_native_mic_local_muted(false);
        assert_eq!(
            rt.shared
                .mic
                .ring
                .push_with_epoch(&loud_pcm, 48_000, 1, token, pre_mute_epoch),
            0
        );
        assert!(rt.shared.mic.ring.is_empty());

        // Post-unmute fresh callback is accepted normally.
        cb(&loud_pcm, 48_000, 1);
        assert!(rt.shared.mic.ring.pop().is_some());
        rt.stop_native_mic();
    }

    #[test]
    fn reconcile_stops_native_mic_on_host_stop_and_driver_unavailable_and_restarts_cleanly() {
        use deskmate_protocol::protocol::{
            MicControlCommand, MicControlMessage, K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE,
        };
        struct DummyIo;
        impl ByteIo for DummyIo {
            fn read(&mut self, _buf: &mut [u8]) -> IoResult {
                IoResult::would_block()
            }
            fn write(&mut self, data: &[u8]) -> IoResult {
                IoResult::ok(data.len())
            }
        }
        let mic = CountingMic::default();
        let closes = Arc::clone(&mic.close_calls);
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);
        let mut engine = MobileEngine::new(
            DummyIo,
            SystemMonotonicClock::default(),
            DeviceSessionConfig::default(),
            TestDecoder::default(),
            TestAudio,
            None,
        );
        engine.mic_mut().set_session_gen(1);

        // Start host-requested capture.
        engine.mic_mut().handle_inbound_control(MicControlMessage {
            command: MicControlCommand::Start,
            flags: 0,
            sample_rate_hz: 48_000,
            channels: 1,
        });
        assert!(rt.start_native_mic(48_000, 1, true, false));
        let prev_epoch = engine.mic().stop_epoch();
        engine.mic_mut().handle_inbound_control(MicControlMessage {
            command: MicControlCommand::Stop,
            flags: 0,
            sample_rate_hz: 0,
            channels: 0,
        });
        assert_eq!(engine.mic().stop_epoch(), prev_epoch + 1);
        let closes_before_stop = closes.load(Ordering::Acquire);
        reconcile_native_mic_with_engine(&engine, &rt.shared);
        assert!(!rt.is_native_mic_running());
        assert!(!rt.shared.snapshot.lock().unwrap().mic_active);
        assert!(closes.load(Ordering::Acquire) > closes_before_stop);

        // Verify hot_standby_requested clears on DriverUnavailable.
        assert!(rt.request_mic_hot_standby(true));
        assert!(rt.is_mic_hot_standby_requested());
        engine.mic_mut().handle_inbound_control(MicControlMessage {
            command: MicControlCommand::StatusReport,
            flags: K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE,
            sample_rate_hz: 0,
            channels: 0,
        });
        reconcile_native_mic_with_engine(&engine, &rt.shared);
        assert!(!rt.is_mic_hot_standby_requested());
        assert!(!rt.is_native_mic_running());

        // Start after Stop works cleanly again.
        assert!(rt.start_native_mic(48_000, 1, true, false));
        assert!(rt.is_native_mic_running());
        rt.stop_native_mic();
    }

    #[test]
    fn runtime_to_engine_drain_preserves_multitouch_frames_at_255_plus_2_and_under_saturation() {
        use deskmate_protocol::host_session::HostSession;
        use deskmate_protocol::io::ManualClock;
        use deskmate_protocol::protocol::{
            CapabilitySet, DisplayResolution, PixelFormat, VideoEncoder,
        };
        use deskmate_protocol::session::{HostSessionConfig, NoopHostBoundary, SessionState};
        use std::cell::RefCell;
        use std::rc::Rc;

        #[derive(Default)]
        struct SharedPipe(VecDeque<u8>);

        #[derive(Clone)]
        struct TestPipeIo {
            inbound: Rc<RefCell<SharedPipe>>,
            outbound: Rc<RefCell<SharedPipe>>,
        }

        impl ByteIo for TestPipeIo {
            fn read(&mut self, dst: &mut [u8]) -> IoResult {
                let mut rx = self.inbound.borrow_mut();
                if rx.0.is_empty() {
                    return IoResult::would_block();
                }
                let n = dst.len().min(rx.0.len());
                for slot in &mut dst[..n] {
                    *slot = rx.0.pop_front().unwrap();
                }
                IoResult::ok(n)
            }
            fn write(&mut self, src: &[u8]) -> IoResult {
                self.outbound.borrow_mut().0.extend(src);
                IoResult::ok(src.len())
            }
        }

        fn make_caps() -> CapabilitySet {
            CapabilitySet {
                encoders: vec![VideoEncoder::H264],
                pixel_formats: vec![PixelFormat::Nv12],
                resolutions: vec![DisplayResolution {
                    width: 1920,
                    height: 1080,
                    refresh_hz: 60,
                }],
            }
        }

        fn assert_wire_frames_complete(events: &[InputEvent]) {
            let mut in_mt = false;
            let mut current_ts = 0u64;
            for (idx, ev) in events.iter().enumerate() {
                let mt = (ev.flags & K_INPUT_FLAG_MULTI_TOUCH_FRAME) != 0;
                let commit = (ev.flags & K_INPUT_FLAG_FRAME_COMMIT) != 0;
                if mt {
                    if in_mt {
                        assert_eq!(
                            ev.timestamp_us, current_ts,
                            "interleaved MT frame at {idx}: expected ts={current_ts}, got {}",
                            ev.timestamp_us
                        );
                    } else {
                        in_mt = true;
                        current_ts = ev.timestamp_us;
                    }
                    if commit {
                        in_mt = false;
                    }
                } else {
                    assert!(
                        !in_mt,
                        "non-MT event {:?} split open MT frame ts={current_ts} at {idx}",
                        ev.kind
                    );
                }
            }
            assert!(!in_mt, "wire stream ended inside MT frame ts={current_ts}");
        }

        let clock = Arc::new(ManualClock::new(1_000_000));
        let h2d = Rc::new(RefCell::new(SharedPipe::default()));
        let d2h = Rc::new(RefCell::new(SharedPipe::default()));
        let mut host = HostSession::new(
            TestPipeIo {
                inbound: Rc::clone(&d2h),
                outbound: Rc::clone(&h2d),
            },
            Arc::clone(&clock),
            HostSessionConfig {
                capabilities: make_caps(),
                video_stream_id: 0x1122_3344,
                ..HostSessionConfig::default()
            },
            NoopHostBoundary,
        );
        let mut engine = MobileEngine::new(
            TestPipeIo {
                inbound: h2d,
                outbound: d2h,
            },
            SystemMonotonicClock::default(),
            DeviceSessionConfig {
                session_nonce: 0x9988_7766,
                capabilities: make_caps(),
                ..DeviceSessionConfig::default()
            },
            TestDecoder::default(),
            TestAudio,
            None,
        );
        unsafe {
            engine.set_surface(0x1234usize as *mut c_void).unwrap();
        }
        host.start();
        engine.start();
        for _ in 0..8 {
            engine.pump();
            host.pump();
            if host.state() == SessionState::Streaming
                && engine.session().state() == SessionState::AwaitingFirstIdr
            {
                break;
            }
        }
        assert_eq!(host.state(), SessionState::Streaming);
        let _ = host.send_video_frame(&[0xde, 0xad, 0xbe, 0xef], 1_234, true);
        host.pump();
        engine.pump();
        assert_eq!(engine.session().state(), SessionState::Streaming);

        let rt = MobileSessionRuntime::new(
            TestDecoder::default(),
            TestAudio,
            NoopMicCapturer::default(),
        );
        let epoch = rt.shared.session_epoch.load(Ordering::Acquire);

        // 1) Exact 255 + 2 boundary via Runtime -> drain_all -> apply_pending_commands_to_engine.
        for i in 0..255u64 {
            assert!(rt.shared.sync_touch_events(vec![InputEvent {
                kind: InputKind::TouchMove,
                pointer_id: 0,
                flags: 0,
                x: i as f32,
                y: 0.1,
                dx: 0.0,
                dy: 0.0,
                keycode: 0,
                timestamp_us: 10_000 + i,
            }]));
        }
        assert!(rt.shared.sync_touch_events(vec![
            InputEvent {
                kind: InputKind::TouchMove,
                pointer_id: 0,
                flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME,
                x: 0.2,
                y: 0.3,
                dx: 0.0,
                dy: 0.0,
                keycode: 0,
                timestamp_us: 55_555,
            },
            InputEvent {
                kind: InputKind::TouchMove,
                pointer_id: 1,
                flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME | K_INPUT_FLAG_FRAME_COMMIT,
                x: 0.4,
                y: 0.5,
                dx: 0.0,
                dy: 0.0,
                keycode: 0,
                timestamp_us: 55_555,
            },
        ]));
        let (pending, _, _) = rt.shared.commands.lock().unwrap().drain_all();
        apply_pending_commands_to_engine(pending, epoch, &mut engine, &rt.shared);
        engine.pump();
        host.pump();
        let received = host.take_input_events();
        assert_wire_frames_complete(&received);
        assert_eq!(received.len(), 255);
        assert!(received.iter().all(|e| e.timestamp_us != 55_555));

        // 2) Sustained saturation stress: mix single Keys, 2-finger TouchMove frames,
        //    and 2-finger TouchDown/TouchUp frames through Runtime -> Engine -> Host.
        let mut all_wire_events = Vec::new();
        for batch in 0..8u64 {
            for i in 0..200u64 {
                let ts = 100_000 + batch * 1000 + i;
                if i % 7 == 0 {
                    assert!(rt.send_input(InputKind::Key as u8, 0, 0, 0.0, 0.0, 0.0, 0.0, 0x04));
                } else {
                    let first_kind = match i % 5 {
                        0 => InputKind::TouchDown,
                        4 => InputKind::TouchUp,
                        _ => InputKind::TouchMove,
                    };
                    let second_kind = if i % 5 == 4 {
                        InputKind::TouchUp
                    } else {
                        InputKind::TouchMove
                    };
                    assert!(rt.shared.sync_touch_events(vec![
                        InputEvent {
                            kind: first_kind,
                            pointer_id: 0,
                            flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME,
                            x: 0.1,
                            y: 0.2,
                            dx: 0.0,
                            dy: 0.0,
                            keycode: 0,
                            timestamp_us: ts,
                        },
                        InputEvent {
                            kind: second_kind,
                            pointer_id: 1,
                            flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME | K_INPUT_FLAG_FRAME_COMMIT,
                            x: 0.3,
                            y: 0.4,
                            dx: 0.0,
                            dy: 0.0,
                            keycode: 0,
                            timestamp_us: ts,
                        },
                    ]));
                }
            }
            let (pending, resync, _) = rt.shared.commands.lock().unwrap().drain_all();
            emit_input_resync_events(resync, 900_000 + batch, |ev| {
                engine.send_input(ev);
            });
            apply_pending_commands_to_engine(pending, epoch, &mut engine, &rt.shared);
            engine.pump();
            host.pump();
            let batch_events = host.take_input_events();
            assert_wire_frames_complete(&batch_events);
            all_wire_events.extend(batch_events);
        }
        assert!(
            all_wire_events
                .iter()
                .any(|e| (e.flags & K_INPUT_FLAG_FRAME_COMMIT) != 0),
            "expected committed MT frames to traverse wire protocol"
        );
    }

    #[test]
    fn p1_01_stop_managed_worker_completes_within_timeout_when_mirror_triggers_blocking_close_mic()
    {
        use deskmate_protocol::protocol::{
            MicControlCommand, MicControlMessage, K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE,
        };
        use std::sync::mpsc;

        #[derive(Default)]
        struct BlockingCloseMic {
            entered_tx: Mutex<Option<mpsc::Sender<()>>>,
            release_rx: Mutex<Option<Arc<Mutex<mpsc::Receiver<()>>>>>,
            block_next_close: Arc<AtomicBool>,
        }

        impl NativeMicCapturer for BlockingCloseMic {
            fn open_mic(
                &mut self,
                _sample_rate_hz: u32,
                _channels: u8,
                _aec_ns_enabled: bool,
                _callback: PcmCallback,
            ) -> bool {
                true
            }
            fn close_mic(&mut self) {
                if self.block_next_close.swap(false, Ordering::AcqRel) {
                    if let Some(tx) = self.entered_tx.lock().unwrap().take() {
                        let _ = tx.send(());
                    }
                    if let Some(rx) = self.release_rx.lock().unwrap().as_ref().cloned() {
                        let _ = rx.lock().unwrap().recv_timeout(Duration::from_secs(2));
                    }
                }
            }
            fn set_muted(&self, _muted: bool) {}
            fn state(&self) -> MicState {
                MicState::default()
            }
        }

        struct DummyIo;
        impl ByteIo for DummyIo {
            fn read(&mut self, _buf: &mut [u8]) -> IoResult {
                IoResult::would_block()
            }
            fn write(&mut self, data: &[u8]) -> IoResult {
                IoResult::ok(data.len())
            }
        }

        let (entered_tx, entered_rx) = mpsc::channel();
        let (release_tx, release_rx) = mpsc::channel();
        let block_next_close = Arc::new(AtomicBool::new(false));
        let mic = BlockingCloseMic {
            entered_tx: Mutex::new(Some(entered_tx)),
            release_rx: Mutex::new(Some(Arc::new(Mutex::new(release_rx)))),
            block_next_close: Arc::clone(&block_next_close),
        };
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);
        assert!(rt.start_native_mic(48_000, 1, true, false));
        block_next_close.store(true, Ordering::Release);

        let worker_gen = 1u64;
        rt.shared
            .active_usb_gen
            .store(worker_gen, Ordering::Release);
        rt.shared.running.store(true, Ordering::Release);
        let worker_stop = Arc::new(AtomicBool::new(false));
        let worker_done = Arc::new((Mutex::new(false), Condvar::new()));
        let shared = Arc::clone(&rt.shared);
        let done_for_worker = Arc::clone(&worker_done);
        let handle = thread::spawn(move || {
            let _done_guard = WorkerDoneGuard(done_for_worker);
            let mut engine = MobileEngine::new(
                DummyIo,
                SystemMonotonicClock::default(),
                DeviceSessionConfig::default(),
                TestDecoder::default(),
                TestAudio,
                None,
            );
            engine.mic_mut().handle_inbound_control(MicControlMessage {
                command: MicControlCommand::StatusReport,
                flags: K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE,
                sample_rate_hz: 0,
                channels: 0,
            });
            let mic_stop_token = {
                let _state_guard = shared.state_lock.lock().unwrap_or_else(|e| e.into_inner());
                mirror_engine_snapshot(&engine, &shared, 0, None)
            };
            if let Some(tok) = mic_stop_token {
                shared.close_native_mic_if_current(Some((&shared.active_usb_gen, worker_gen)), tok);
            }
        });

        entered_rx
            .recv_timeout(Duration::from_secs(2))
            .expect("worker entered blocking close_mic");

        let start = Instant::now();
        let stopped = stop_managed_worker(
            Some(ManagedWorker {
                generation: worker_gen,
                stop: worker_stop,
                done: worker_done,
                handle,
            }),
            &rt.shared.state_lock,
            &rt.shared.active_usb_gen,
            &rt.shared.running,
            &rt.shared.wake,
            WORKER_STOP_TIMEOUT,
            "dm-worker-reap-test",
        );
        let elapsed = start.elapsed();

        assert!(
            !stopped,
            "expected timeout abandonment when close_mic blocks"
        );
        assert!(
            elapsed < Duration::from_millis(600),
            "stop_managed_worker blocked behind close_mic via state_lock: {elapsed:?}"
        );
        assert_eq!(rt.shared.active_usb_gen.load(Ordering::Acquire), 2);
        assert!(!rt.shared.running.load(Ordering::Acquire));

        let _ = release_tx.send(());
    }

    #[allow(clippy::type_complexity)]
    fn make_streaming_host_engine_pair<M: NativeMicCapturer + Send + 'static>(
        mic: M,
    ) -> (
        MobileSessionRuntime<TestDecoder, TestAudio, M>,
        deskmate_protocol::host_session::HostSession<
            impl ByteIo,
            SystemMonotonicClock,
            deskmate_protocol::session::NoopHostBoundary,
        >,
        MobileEngine<impl ByteIo, SystemMonotonicClock, TestDecoder, TestAudio>,
    ) {
        use deskmate_protocol::host_session::HostSession;
        use deskmate_protocol::protocol::{
            CapabilitySet, DisplayResolution, PixelFormat, VideoEncoder,
        };
        use deskmate_protocol::session::{HostSessionConfig, NoopHostBoundary, SessionState};
        use std::cell::RefCell;
        use std::rc::Rc;

        #[derive(Default)]
        struct SharedPipe(VecDeque<u8>);

        #[derive(Clone)]
        struct TestPipeIo {
            inbound: Rc<RefCell<SharedPipe>>,
            outbound: Rc<RefCell<SharedPipe>>,
        }

        impl ByteIo for TestPipeIo {
            fn read(&mut self, dst: &mut [u8]) -> IoResult {
                let mut rx = self.inbound.borrow_mut();
                if rx.0.is_empty() {
                    return IoResult::would_block();
                }
                let n = dst.len().min(rx.0.len());
                for slot in &mut dst[..n] {
                    *slot = rx.0.pop_front().unwrap();
                }
                IoResult::ok(n)
            }
            fn write(&mut self, src: &[u8]) -> IoResult {
                self.outbound.borrow_mut().0.extend(src);
                IoResult::ok(src.len())
            }
        }

        let host_to_dev = Rc::new(RefCell::new(SharedPipe::default()));
        let dev_to_host = Rc::new(RefCell::new(SharedPipe::default()));
        let caps = CapabilitySet {
            encoders: vec![VideoEncoder::H264],
            pixel_formats: vec![PixelFormat::Nv12],
            resolutions: vec![DisplayResolution {
                width: 1920,
                height: 1080,
                refresh_hz: 60,
            }],
        };
        let mut host = HostSession::new(
            TestPipeIo {
                inbound: Rc::clone(&dev_to_host),
                outbound: Rc::clone(&host_to_dev),
            },
            SystemMonotonicClock::default(),
            HostSessionConfig {
                capabilities: caps.clone(),
                video_stream_id: 0x1122_3344,
                ..HostSessionConfig::default()
            },
            NoopHostBoundary,
        );
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);
        let dev_cfg = DeviceSessionConfig {
            session_nonce: 0x9988_7766,
            capabilities: caps,
            ..DeviceSessionConfig::default()
        };
        let mut engine = MobileEngine::new(
            TestPipeIo {
                inbound: Rc::clone(&host_to_dev),
                outbound: Rc::clone(&dev_to_host),
            },
            SystemMonotonicClock::default(),
            dev_cfg,
            TestDecoder::default(),
            TestAudio,
            None,
        );
        unsafe {
            engine.set_surface(0x1234usize as *mut c_void).unwrap();
        }
        host.start();
        engine.start_with_generation(1);
        for _ in 0..8 {
            engine.pump();
            host.pump();
            if host.state() == SessionState::Streaming
                && engine.session().state() == SessionState::AwaitingFirstIdr
            {
                break;
            }
        }
        assert_eq!(host.state(), SessionState::Streaming);
        let _ = host.send_video_frame(&[0xde, 0xad, 0xbe, 0xef], 1_234, true);
        host.pump();
        engine.pump();
        assert_eq!(engine.session().state(), SessionState::Streaming);
        (rt, host, engine)
    }

    #[test]
    fn p1_02_driver_unavailable_then_start_allows_capture_and_pcm_uplink_in_same_session() {
        use deskmate_protocol::protocol::{
            MicControlCommand, MicControlMessage, K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE,
        };

        let mic = CountingMic::default();
        let callbacks = Arc::clone(&mic.callbacks);
        let (rt, mut host, mut engine) = make_streaming_host_engine_pair(mic);
        let session_gen = engine.mic().telemetry().session_gen;
        assert!(session_gen > 0);
        let worker_gen = 1u64;
        rt.shared
            .active_usb_gen
            .store(worker_gen, Ordering::Release);

        // Host reports DriverUnavailable.
        engine.mic_mut().handle_inbound_control(MicControlMessage {
            command: MicControlCommand::StatusReport,
            flags: K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE,
            sample_rate_hz: 0,
            channels: 0,
        });
        assert!(engine.mic().telemetry().driver_unavailable);
        let tok = {
            let _g = rt.shared.state_lock.lock().unwrap();
            mirror_engine_snapshot(&engine, &rt.shared, 0, None)
        };
        if let Some(t) = tok {
            rt.shared
                .close_native_mic_if_current(Some((&rt.shared.active_usb_gen, worker_gen)), t);
        }
        assert!(rt.shared.snapshot.lock().unwrap().mic_driver_unavailable);

        // After virtual mic driver recovers, host sends fresh Start in the SAME session.
        let _ = host.send_mic_control(&MicControlMessage {
            command: MicControlCommand::Start,
            flags: 0,
            sample_rate_hz: 48_000,
            channels: 1,
        });
        host.pump();
        engine.pump();

        let tel = engine.mic().telemetry();
        assert!(
            !tel.driver_unavailable,
            "Start must clear driver_unavailable"
        );
        assert!(tel.requested);

        // Mirror snapshot exposes driverUnavailable=false and requested=true.
        let tok = {
            let _g = rt.shared.state_lock.lock().unwrap();
            mirror_engine_snapshot(&engine, &rt.shared, 0, None)
        };
        assert!(tok.is_none());
        {
            let snap = rt.shared.snapshot.lock().unwrap();
            assert!(!snap.mic_driver_unavailable);
            assert!(snap.mic_requested);
        }

        // Start native capture, bind CaptureGate, verify it stays running across reconcile/mirror.
        assert!(rt.start_native_mic(48_000, 1, true, false));
        rt.set_mic_capture_gate(true, session_gen, tel.request_gen);
        let epoch = rt.shared.session_epoch.load(Ordering::Acquire);
        let (pending, _, _) = rt.shared.commands.lock().unwrap().drain_all();
        apply_pending_commands_to_engine(pending, epoch, &mut engine, &rt.shared);
        assert!(engine.mic().telemetry().capture_active);

        let tok = {
            let _g = rt.shared.state_lock.lock().unwrap();
            mirror_engine_snapshot(&engine, &rt.shared, 0, None)
        };
        assert!(tok.is_none());
        assert!(rt.is_native_mic_running());

        // Capture PCM and verify it passes upstream to host.
        let cb = callbacks.lock().unwrap().last().unwrap().clone();
        let pcm = vec![0x10u8; 640];
        cb(&pcm, 48_000, 1);
        drain_native_mic_if_current(
            &mut engine,
            &rt.shared,
            &rt.shared.active_usb_gen,
            worker_gen,
        );
        assert!(rt.is_native_mic_running());
        engine.pump();
        host.pump();
        let uplink = host.take_uplink_audio_frames();
        assert!(
            !uplink.is_empty(),
            "expected PCM uplink frame after recovery"
        );
        rt.stop_native_mic();
    }

    #[test]
    fn p1_03_same_batch_stop_and_start_stops_stale_mic_and_rebinds_new_generation() {
        use deskmate_protocol::protocol::{MicControlCommand, MicControlMessage};

        let mic = CountingMic::default();
        let closes = Arc::clone(&mic.close_calls);
        let callbacks = Arc::clone(&mic.callbacks);
        let (rt, mut host, mut engine) = make_streaming_host_engine_pair(mic);
        let session_gen = engine.mic().telemetry().session_gen;
        let worker_gen = 1u64;
        rt.shared
            .active_usb_gen
            .store(worker_gen, Ordering::Release);

        // First Start -> native mic running and CaptureGate bound.
        let _ = host.send_mic_control(&MicControlMessage {
            command: MicControlCommand::Start,
            flags: 0,
            sample_rate_hz: 48_000,
            channels: 1,
        });
        host.pump();
        engine.pump();
        let req1 = engine.mic().telemetry().request_gen;
        assert!(rt.start_native_mic(48_000, 1, true, false));
        rt.set_mic_capture_gate(true, session_gen, req1);
        let epoch = rt.shared.session_epoch.load(Ordering::Acquire);
        let (pending, _, _) = rt.shared.commands.lock().unwrap().drain_all();
        apply_pending_commands_to_engine(pending, epoch, &mut engine, &rt.shared);
        assert!(engine.mic().telemetry().capture_active);

        let closes_before_batch = closes.load(Ordering::Acquire);
        let epoch_before_batch = engine.mic().stop_epoch();

        // Host sends Stop + Start rapidly, flushing both into the wire buffer before
        // calling a SINGLE engine.pump() so both arrive in the same batch.
        assert_eq!(
            host.send_mic_control(&MicControlMessage {
                command: MicControlCommand::Stop,
                flags: 0,
                sample_rate_hz: 48_000,
                channels: 1,
            }),
            SessionCommandStatus::Ok
        );
        assert_eq!(
            host.send_mic_control(&MicControlMessage {
                command: MicControlCommand::Start,
                flags: 0,
                sample_rate_hz: 48_000,
                channels: 1,
            }),
            SessionCommandStatus::Ok
        );
        host.pump();
        host.pump();
        engine.pump();

        let tel_after = engine.mic().telemetry();
        assert!(tel_after.requested);
        assert!(!tel_after.capture_active);
        assert!(tel_after.request_gen > req1);
        assert!(engine.mic().stop_epoch() > epoch_before_batch);

        // mirror_engine_snapshot MUST tear down stale native mic so client sees micActive=false
        // alongside micRequested=true and the bumped request_gen.
        let tok = {
            let _g = rt.shared.state_lock.lock().unwrap();
            mirror_engine_snapshot(&engine, &rt.shared, 0, None)
        };
        assert!(
            tok.is_some(),
            "same-batch Stop+Start must trigger mic teardown"
        );
        rt.shared.close_native_mic_if_current(
            Some((&rt.shared.active_usb_gen, worker_gen)),
            tok.unwrap(),
        );
        assert!(!rt.is_native_mic_running());
        assert!(closes.load(Ordering::Acquire) > closes_before_batch);
        {
            let snap = rt.shared.snapshot.lock().unwrap();
            assert!(!snap.mic_active);
            assert!(snap.mic_requested);
            assert_eq!(snap.mic_request_gen, tel_after.request_gen);
        }

        // Client restarts capture and binds the new generation; PCM flows upstream again.
        assert!(rt.start_native_mic(48_000, 1, true, false));
        rt.set_mic_capture_gate(true, session_gen, tel_after.request_gen);
        let epoch = rt.shared.session_epoch.load(Ordering::Acquire);
        let (pending, _, _) = rt.shared.commands.lock().unwrap().drain_all();
        apply_pending_commands_to_engine(pending, epoch, &mut engine, &rt.shared);
        assert!(engine.mic().telemetry().capture_active);
        let tok = {
            let _g = rt.shared.state_lock.lock().unwrap();
            mirror_engine_snapshot(&engine, &rt.shared, 0, None)
        };
        assert!(tok.is_none());
        assert!(rt.is_native_mic_running());

        let cb = callbacks.lock().unwrap().last().unwrap().clone();
        cb(&vec![0x22u8; 640], 48_000, 1);
        drain_native_mic_if_current(
            &mut engine,
            &rt.shared,
            &rt.shared.active_usb_gen,
            worker_gen,
        );
        engine.pump();
        host.pump();
        assert!(!host.take_uplink_audio_frames().is_empty());

        // Back-to-back Start without Stop also invalidates stale bound generation.
        let _ = host.send_mic_control(&MicControlMessage {
            command: MicControlCommand::Start,
            flags: 0,
            sample_rate_hz: 48_000,
            channels: 1,
        });
        host.pump();
        engine.pump();
        let tok = {
            let _g = rt.shared.state_lock.lock().unwrap();
            mirror_engine_snapshot(&engine, &rt.shared, 0, None)
        };
        assert!(
            tok.is_some(),
            "bound generation mismatch must stop stale mic"
        );
        rt.shared.close_native_mic_if_current(
            Some((&rt.shared.active_usb_gen, worker_gen)),
            tok.unwrap(),
        );
        assert!(!rt.is_native_mic_running());
    }

    #[test]
    fn p1_04_lan_auto_reconnect_stops_native_mic_and_stale_gen_cannot_kill_new_mic() {
        struct DroppingLanSession {
            trigger_drop: Arc<AtomicBool>,
            streaming: bool,
            stats: LanLinkStats,
        }

        impl LanTransportSession for DroppingLanSession {
            fn pump(&mut self) -> bool {
                if self.trigger_drop.load(Ordering::Acquire) {
                    return false;
                }
                thread::sleep(Duration::from_millis(5));
                true
            }
            fn interrupt(&self) {}
            fn stats(&self) -> LanLinkStats {
                self.stats.clone()
            }
            fn is_streaming(&self) -> bool {
                self.streaming
            }
            fn tcp_port(&self) -> u16 {
                19820
            }
            fn terminal_failure(&self) -> Option<SessionFailure> {
                self.trigger_drop
                    .load(Ordering::Acquire)
                    .then_some(SessionFailure::HeartbeatTimeout)
            }
        }

        struct DroppingLanConnector {
            trigger_drop: Arc<AtomicBool>,
            attempt: std::sync::atomic::AtomicUsize,
        }

        impl LanTransportConnector for DroppingLanConnector {
            fn connect(
                &self,
                _options: &LanConnectOptions,
                _cancel: &AtomicBool,
                _media: LanRuntimeMedia,
            ) -> Result<Box<dyn LanTransportSession>, String> {
                let idx = self.attempt.fetch_add(1, Ordering::AcqRel);
                if idx == 0 {
                    Ok(Box::new(DroppingLanSession {
                        trigger_drop: Arc::clone(&self.trigger_drop),
                        streaming: true,
                        stats: LanLinkStats {
                            ip: "127.0.0.1".to_owned(),
                            fingerprint: "AA:BB:CC:DD".to_owned(),
                            ..LanLinkStats::default()
                        },
                    }))
                } else {
                    Err("temporary_unreachable".to_owned())
                }
            }
        }

        let mic = CountingMic::default();
        let closes = Arc::clone(&mic.close_calls);
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);
        let trigger_drop = Arc::new(AtomicBool::new(false));
        rt.set_lan_connector(Some(Arc::new(DroppingLanConnector {
            trigger_drop: Arc::clone(&trigger_drop),
            attempt: std::sync::atomic::AtomicUsize::new(0),
        })));
        rt.start_lan(LanConnectOptions {
            host_ip: "127.0.0.1".to_owned(),
            tcp_port: 19820,
            expected_fingerprint: "AA:BB:CC:DD".to_owned(),
            ..LanConnectOptions::default()
        })
        .expect("start_lan succeeds");

        // Wait until LAN session is streaming.
        let deadline = Instant::now() + Duration::from_secs(2);
        while rt.shared.snapshot.lock().unwrap().state != "streaming" {
            assert!(
                Instant::now() < deadline,
                "LAN session did not reach streaming"
            );
            thread::sleep(Duration::from_millis(5));
        }

        // Start native mic during active LAN stream.
        assert!(rt.start_native_mic(48_000, 1, true, false));
        {
            let mut snap = rt.shared.snapshot.lock().unwrap();
            snap.mic_requested = true;
            snap.mic_host_ack = true;
            snap.mic_rms_level = 0.5;
        }
        let closes_before_drop = closes.load(Ordering::Acquire);

        // Simulate transient LAN drop -> auto-reconnect backoff.
        trigger_drop.store(true, Ordering::Release);
        rt.shared.wake.signal();

        // Wait until worker enters `reconnecting` and tears down native mic during backoff.
        let deadline = Instant::now() + Duration::from_secs(2);
        let mut observed_reconnecting = false;
        while Instant::now() < deadline {
            let snap = rt.shared.snapshot.lock().unwrap().clone();
            if snap.state == "reconnecting" && closes.load(Ordering::Acquire) > closes_before_drop {
                observed_reconnecting = true;
                assert!(!rt.is_native_mic_running());
                assert!(!snap.mic_active);
                assert!(!snap.mic_requested);
                assert!(!snap.mic_host_ack);
                assert_eq!(snap.mic_rms_level, 0.0);
                break;
            }
            thread::sleep(Duration::from_millis(5));
        }
        assert!(
            observed_reconnecting,
            "expected native mic close during LAN auto-reconnect backoff"
        );
        rt.stop_lan();

        // Verify stale worker generation cannot kill a newer worker's mic.
        rt.shared.active_lan_gen.store(2, Ordering::Release);
        assert!(rt.start_native_mic(48_000, 1, true, false));
        let closes_before_stale = closes.load(Ordering::Acquire);
        rt.shared
            .stop_native_mic_if_current(&rt.shared.active_lan_gen, 1);
        assert!(rt.is_native_mic_running());
        assert_eq!(closes.load(Ordering::Acquire), closes_before_stale);
        rt.stop_native_mic();
    }

    #[test]
    fn p1_01_stop_during_in_flight_open_mic_prevents_capture_from_starting() {
        use deskmate_protocol::protocol::{MicControlCommand, MicControlMessage};
        use std::sync::mpsc;

        #[derive(Default)]
        struct BlockingOpenMic {
            is_open: Arc<AtomicBool>,
            open_calls: Arc<std::sync::atomic::AtomicUsize>,
            close_calls: Arc<std::sync::atomic::AtomicUsize>,
            entered_tx: Mutex<Option<mpsc::Sender<()>>>,
            release_rx: Mutex<Option<mpsc::Receiver<()>>>,
        }

        impl NativeMicCapturer for BlockingOpenMic {
            fn open_mic(
                &mut self,
                _sample_rate_hz: u32,
                _channels: u8,
                _aec_ns_enabled: bool,
                _callback: PcmCallback,
            ) -> bool {
                self.open_calls.fetch_add(1, Ordering::AcqRel);
                self.is_open.store(true, Ordering::Release);
                if let Some(tx) = self.entered_tx.lock().unwrap().take() {
                    let _ = tx.send(());
                }
                if let Some(rx) = self.release_rx.lock().unwrap().take() {
                    let _ = rx.recv_timeout(Duration::from_secs(5));
                }
                true
            }
            fn close_mic(&mut self) {
                self.close_calls.fetch_add(1, Ordering::AcqRel);
                self.is_open.store(false, Ordering::Release);
            }
            fn set_muted(&self, _muted: bool) {}
            fn state(&self) -> MicState {
                MicState {
                    open: self.is_open.load(Ordering::Acquire),
                    ..MicState::default()
                }
            }
        }

        let (entered_tx, entered_rx) = mpsc::channel();
        let (release_tx, release_rx) = mpsc::channel();
        let backend_open = Arc::new(AtomicBool::new(false));
        let open_calls = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let close_calls = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let mic = BlockingOpenMic {
            is_open: Arc::clone(&backend_open),
            open_calls: Arc::clone(&open_calls),
            close_calls: Arc::clone(&close_calls),
            entered_tx: Mutex::new(Some(entered_tx)),
            release_rx: Mutex::new(Some(release_rx)),
        };

        let (rt, mut host, mut engine) = make_streaming_host_engine_pair(mic);
        let rt = Arc::new(rt);
        let _ = host.send_mic_control(&MicControlMessage {
            command: MicControlCommand::Start,
            flags: 0,
            sample_rate_hz: 48_000,
            channels: 1,
        });
        host.pump();
        engine.pump();
        assert!(engine.mic().telemetry().requested);
        let tok = {
            let _g = rt.shared.state_lock.lock().unwrap();
            mirror_engine_snapshot(&engine, &rt.shared, 0, None)
        };
        assert!(tok.is_none());

        // Start native mic on a background thread and wait until open_mic() is in flight.
        let rt_start = Arc::clone(&rt);
        let starter = thread::spawn(move || rt_start.start_native_mic(48_000, 1, true, false));
        entered_rx
            .recv_timeout(Duration::from_secs(2))
            .expect("open_mic entered");
        assert!(!rt.is_native_mic_running());
        let closes_while_opening = close_calls.load(Ordering::Acquire);

        // Host sends Stop and worker reconciles while open_mic() is still blocked.
        assert_eq!(
            host.send_mic_control(&MicControlMessage {
                command: MicControlCommand::Stop,
                flags: 0,
                sample_rate_hz: 48_000,
                channels: 1,
            }),
            SessionCommandStatus::Ok
        );
        host.pump();
        engine.pump();
        assert!(!engine.mic().telemetry().requested);
        let stop_tok = {
            let _g = rt.shared.state_lock.lock().unwrap();
            mirror_engine_snapshot(&engine, &rt.shared, 0, None)
        };
        assert!(
            stop_tok.is_none(),
            "reconcile must not block worker waiting for in-flight open_mic"
        );

        // Unblock open_mic(): start_native_mic must detect invalidation, close backend, and return false.
        release_tx.send(()).unwrap();
        let start_ok = starter.join().unwrap();
        assert!(
            !start_ok,
            "start_native_mic must return false when Stop arrived during open_mic"
        );
        assert!(!rt.is_native_mic_running());
        assert!(!backend_open.load(Ordering::Acquire));
        assert!(
            close_calls.load(Ordering::Acquire) > closes_while_opening,
            "just-opened capturer must be closed immediately after invalidation"
        );
        assert!(!rt.shared.snapshot.lock().unwrap().mic_active);

        // Subsequent mirror/reconcile keeps mic_active=false.
        let tok_after = {
            let _g = rt.shared.state_lock.lock().unwrap();
            mirror_engine_snapshot(&engine, &rt.shared, 0, None)
        };
        assert!(tok_after.is_none());
        assert!(!rt.is_native_mic_running());
        assert!(!rt.shared.snapshot.lock().unwrap().mic_active);
    }

    #[test]
    fn p1_01_stale_set_mic_capture_gate_tears_down_native_mic() {
        use deskmate_protocol::protocol::{MicControlCommand, MicControlMessage};

        let mic = CountingMic::default();
        let closes = Arc::clone(&mic.close_calls);
        let (rt, mut host, mut engine) = make_streaming_host_engine_pair(mic);
        let session_gen = engine.mic().telemetry().session_gen;
        let _ = host.send_mic_control(&MicControlMessage {
            command: MicControlCommand::Start,
            flags: 0,
            sample_rate_hz: 48_000,
            channels: 1,
        });
        host.pump();
        engine.pump();
        let req1 = engine.mic().telemetry().request_gen;
        {
            let _g = rt.shared.state_lock.lock().unwrap();
            assert!(mirror_engine_snapshot(&engine, &rt.shared, 0, None).is_none());
        }

        // Open native mic and enqueue SetMicCaptureGate for req1 while req1 looked active.
        assert!(rt.start_native_mic(48_000, 1, true, false));
        assert!(rt.set_mic_capture_gate(true, session_gen, req1));
        let closes_before_gate_fail = closes.load(Ordering::Acquire);

        // Host sends Stop before the queued SetMicCaptureGate command is applied.
        assert_eq!(
            host.send_mic_control(&MicControlMessage {
                command: MicControlCommand::Stop,
                flags: 0,
                sample_rate_hz: 48_000,
                channels: 1,
            }),
            SessionCommandStatus::Ok
        );
        host.pump();
        engine.pump();
        let epoch = rt.shared.session_epoch.load(Ordering::Acquire);
        let (pending, _, _) = rt.shared.commands.lock().unwrap().drain_all();
        apply_pending_commands_to_engine(pending, epoch, &mut engine, &rt.shared);
        assert!(!engine.mic().telemetry().capture_active);
        assert!(!rt.is_native_mic_running());
        assert!(!rt.shared.snapshot.lock().unwrap().mic_active);
        assert!(closes.load(Ordering::Acquire) > closes_before_gate_fail);

        // Mirror updates snapshot to the stopped req2; direct set_mic_capture_gate rejects stale req1.
        rt.shared.running.store(true, Ordering::Release);
        {
            let _g = rt.shared.state_lock.lock().unwrap();
            let _ = mirror_engine_snapshot(&engine, &rt.shared, 0, None);
        }
        assert!(
            !rt.set_mic_capture_gate(true, session_gen, req1),
            "stale (session_gen, request_gen) must be rejected when session snapshot moved past it"
        );
        rt.shared.running.store(false, Ordering::Release);
    }

    #[test]
    fn p1_02_full_stop_returns_within_budget_when_worker_and_close_mic_block() {
        use std::sync::mpsc;

        #[derive(Default)]
        struct BlockingCloseMic {
            is_open: Arc<AtomicBool>,
            close_entered_tx: Mutex<Option<mpsc::Sender<()>>>,
            close_release_rx: Mutex<Option<mpsc::Receiver<()>>>,
            block_next_close: Arc<AtomicBool>,
            close_calls: Arc<std::sync::atomic::AtomicUsize>,
        }

        impl NativeMicCapturer for BlockingCloseMic {
            fn open_mic(
                &mut self,
                _sample_rate_hz: u32,
                _channels: u8,
                _aec_ns_enabled: bool,
                _callback: PcmCallback,
            ) -> bool {
                self.is_open.store(true, Ordering::Release);
                true
            }
            fn close_mic(&mut self) {
                self.close_calls.fetch_add(1, Ordering::AcqRel);
                if self.block_next_close.swap(false, Ordering::AcqRel) {
                    if let Some(tx) = self.close_entered_tx.lock().unwrap().take() {
                        let _ = tx.send(());
                    }
                    if let Some(rx) = self.close_release_rx.lock().unwrap().take() {
                        let _ = rx.recv_timeout(Duration::from_secs(3));
                    }
                }
                self.is_open.store(false, Ordering::Release);
            }
            fn set_muted(&self, _muted: bool) {}
            fn state(&self) -> MicState {
                MicState {
                    open: self.is_open.load(Ordering::Acquire),
                    ..MicState::default()
                }
            }
        }

        let (close_entered_tx, close_entered_rx) = mpsc::channel();
        let (close_release_tx, close_release_rx) = mpsc::channel();
        let (worker_release_tx, worker_release_rx) = mpsc::channel();
        let block_next_close = Arc::new(AtomicBool::new(false));
        let backend_open = Arc::new(AtomicBool::new(false));
        let close_calls = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let mic = BlockingCloseMic {
            is_open: Arc::clone(&backend_open),
            close_entered_tx: Mutex::new(Some(close_entered_tx)),
            close_release_rx: Mutex::new(Some(close_release_rx)),
            block_next_close: Arc::clone(&block_next_close),
            close_calls: Arc::clone(&close_calls),
        };
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);
        assert!(rt.start_native_mic(48_000, 1, true, false));
        block_next_close.store(true, Ordering::Release);

        // Install a worker that blocks past WORKER_STOP_TIMEOUT so stop() hits the timeout path
        // AND then runs stop_native_mic_nonblocking() against the 2-second blocking close_mic().
        let worker_gen = 1u64;
        rt.shared
            .active_usb_gen
            .store(worker_gen, Ordering::Release);
        rt.shared.running.store(true, Ordering::Release);
        let worker_stop = Arc::new(AtomicBool::new(false));
        let worker_done = Arc::new((Mutex::new(false), Condvar::new()));
        let done_for_worker = Arc::clone(&worker_done);
        let handle = thread::spawn(move || {
            let _done_guard = WorkerDoneGuard(done_for_worker);
            let _ = worker_release_rx.recv_timeout(Duration::from_secs(3));
        });
        rt.lifecycle.lock().unwrap().worker = Some(ManagedWorker {
            generation: worker_gen,
            stop: worker_stop,
            done: worker_done,
            handle,
        });

        let t0 = Instant::now();
        rt.stop();
        let elapsed = t0.elapsed();

        assert!(
            elapsed < Duration::from_millis(600),
            "rt.stop() must stay well under the 2s close_mic() block: {elapsed:?}"
        );
        assert!(!rt.is_native_mic_running());
        assert!(!rt.shared.snapshot.lock().unwrap().mic_active);

        close_entered_rx
            .recv_timeout(Duration::from_secs(2))
            .expect("detached reaper entered close_mic");

        // Unblock both close_mic() and the timed-out worker.
        let _ = close_release_tx.send(());
        let _ = worker_release_tx.send(());

        // Wait for detached reaper to finish cleanly.
        let deadline = Instant::now() + Duration::from_secs(2);
        while rt.shared.mic.close_reaper_active.load(Ordering::Acquire) {
            assert!(
                Instant::now() < deadline,
                "detached mic reaper did not exit after close_mic unblocked"
            );
            thread::sleep(Duration::from_millis(5));
        }
        assert!(!backend_open.load(Ordering::Acquire));

        // A subsequent start_native_mic() succeeds and is not clobbered by the completed reaper.
        assert!(rt.start_native_mic(48_000, 1, true, false));
        assert!(rt.is_native_mic_running());
        assert!(rt.shared.snapshot.lock().unwrap().mic_active);
        rt.stop_native_mic();
    }

    #[test]
    fn p1_02_full_stop_returns_within_budget_when_close_mic_blocks_without_worker() {
        use std::sync::mpsc;

        #[derive(Default)]
        struct BlockingCloseMic {
            entered_tx: Mutex<Option<mpsc::Sender<()>>>,
            release_rx: Mutex<Option<mpsc::Receiver<()>>>,
            block_next_close: Arc<AtomicBool>,
        }

        impl NativeMicCapturer for BlockingCloseMic {
            fn open_mic(
                &mut self,
                _sample_rate_hz: u32,
                _channels: u8,
                _aec_ns_enabled: bool,
                _callback: PcmCallback,
            ) -> bool {
                true
            }
            fn close_mic(&mut self) {
                if self.block_next_close.swap(false, Ordering::AcqRel) {
                    if let Some(tx) = self.entered_tx.lock().unwrap().take() {
                        let _ = tx.send(());
                    }
                    if let Some(rx) = self.release_rx.lock().unwrap().take() {
                        let _ = rx.recv_timeout(Duration::from_secs(3));
                    }
                }
            }
            fn set_muted(&self, _muted: bool) {}
            fn state(&self) -> MicState {
                MicState::default()
            }
        }

        let (entered_tx, entered_rx) = mpsc::channel();
        let (release_tx, release_rx) = mpsc::channel();
        let block_next_close = Arc::new(AtomicBool::new(false));
        let mic = BlockingCloseMic {
            entered_tx: Mutex::new(Some(entered_tx)),
            release_rx: Mutex::new(Some(release_rx)),
            block_next_close: Arc::clone(&block_next_close),
        };
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);
        assert!(rt.start_native_mic(48_000, 1, true, false));
        block_next_close.store(true, Ordering::Release);

        let t0 = Instant::now();
        rt.stop();
        let elapsed = t0.elapsed();
        assert!(
            elapsed < Duration::from_millis(600),
            "rt.stop() blocked synchronously inside close_mic() even without worker: {elapsed:?}"
        );
        assert!(!rt.is_native_mic_running());
        entered_rx
            .recv_timeout(Duration::from_secs(2))
            .expect("detached reaper entered close_mic");
        let _ = release_tx.send(());
    }

    #[test]
    fn p1_04_key_repeat_and_consumer_flags_not_staged_as_multitouch_frame() {
        use deskmate_protocol::protocol::{
            K_KEY_FLAG_CONSUMER_PAGE, K_KEY_FLAG_DOWN, K_KEY_FLAG_REPEAT,
        };

        let mut q = CommandQueue::new();
        let epoch = 1u64;

        // Repeat (0x0002) and ConsumerPage (0x0004) key events must wake immediately
        // and never wait inside pending_multitouch_frame.
        let key_repeat = InputEvent {
            kind: InputKind::Key,
            flags: K_KEY_FLAG_DOWN | K_KEY_FLAG_REPEAT,
            keycode: 0x04,
            timestamp_us: 100,
            ..InputEvent::default()
        };
        let key_consumer = InputEvent {
            kind: InputKind::Key,
            flags: K_KEY_FLAG_DOWN | K_KEY_FLAG_CONSUMER_PAGE,
            keycode: 0xE9,
            timestamp_us: 101,
            ..InputEvent::default()
        };
        assert!(q.enqueue_single_input(epoch, key_repeat));
        assert!(q.pending_multitouch_frame.is_empty());
        assert_eq!(q.len(), 1);
        assert!(q.enqueue_single_input(epoch, key_consumer));
        assert!(q.pending_multitouch_frame.is_empty());
        assert_eq!(q.len(), 2);

        // Interleaving with a real uncommitted MT touch contact must keep key events separate.
        let touch0 = InputEvent {
            kind: InputKind::TouchDown,
            pointer_id: 0,
            flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME,
            timestamp_us: 200,
            ..InputEvent::default()
        };
        let touch1 = InputEvent {
            kind: InputKind::TouchMove,
            pointer_id: 1,
            flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME | K_INPUT_FLAG_FRAME_COMMIT,
            timestamp_us: 200,
            ..InputEvent::default()
        };
        assert_eq!(find_queued_input_frame_end(&q.queue, 0), 1);
        assert_eq!(find_queued_input_frame_end(&q.queue, 1), 2);
        assert!(!q.enqueue_single_input(epoch, touch0));
        assert_eq!(q.pending_multitouch_frame.len(), 1);
        assert!(q.enqueue_single_input(epoch, touch1));
        assert!(q.pending_multitouch_frame.is_empty());
        assert_eq!(q.len(), 4);
        assert_eq!(find_queued_input_frame_end(&q.queue, 2), 4);
        assert_eq!(
            find_input_slice_frame_end(&[key_repeat, key_consumer, touch0, touch1], 0),
            1
        );
        assert_eq!(
            find_input_slice_frame_end(&[key_repeat, key_consumer, touch0, touch1], 1),
            2
        );
        assert_eq!(
            find_input_slice_frame_end(&[key_repeat, key_consumer, touch0, touch1], 2),
            4
        );

        // Verify draining through apply_pending_commands_to_engine delivers key_repeat,
        // key_consumer, and the committed 2-finger MT frame intact onto the wire.
        let (rt, mut host, mut engine) = make_streaming_host_engine_pair(CountingMic::default());
        let (pending, _, _) = q.drain_all();
        apply_pending_commands_to_engine(pending, epoch, &mut engine, &rt.shared);
        engine.pump();
        host.pump();
        let events = host.take_input_events();
        assert_eq!(events.len(), 4);
        assert_eq!(events[0].kind, InputKind::Key);
        assert_eq!(events[0].flags, K_KEY_FLAG_DOWN | K_KEY_FLAG_REPEAT);
        assert_eq!(events[1].kind, InputKind::Key);
        assert_eq!(events[1].flags, K_KEY_FLAG_DOWN | K_KEY_FLAG_CONSUMER_PAGE);
        assert!(is_multi_touch_frame_event(&events[2]));
        assert!(!is_multi_touch_frame_commit(&events[2]));
        assert!(is_multi_touch_frame_commit(&events[3]));
    }

    #[test]
    fn p0_01_stop_lan_timeout_reaps_native_mic_and_preserves_subsequent_usb_mic() {
        use std::sync::mpsc;

        #[derive(Default)]
        struct BlockingLanCloseMic {
            open_state: Arc<AtomicBool>,
            close_entered_tx: Mutex<Option<mpsc::Sender<()>>>,
            close_release_rx: Mutex<Option<mpsc::Receiver<()>>>,
            block_next_close: Arc<AtomicBool>,
        }
        impl NativeMicCapturer for BlockingLanCloseMic {
            fn open_mic(
                &mut self,
                _sample_rate_hz: u32,
                _channels: u8,
                _aec_ns_enabled: bool,
                _callback: PcmCallback,
            ) -> bool {
                self.open_state.store(true, Ordering::SeqCst);
                true
            }
            fn close_mic(&mut self) {
                if self.block_next_close.swap(false, Ordering::AcqRel) {
                    if let Some(tx) = self.close_entered_tx.lock().unwrap().take() {
                        let _ = tx.send(());
                    }
                    if let Some(rx) = self.close_release_rx.lock().unwrap().take() {
                        let _ = rx.recv_timeout(Duration::from_secs(3));
                    }
                }
                self.open_state.store(false, Ordering::SeqCst);
            }
            fn set_muted(&self, _muted: bool) {}
            fn state(&self) -> MicState {
                MicState::default()
            }
        }

        let open_state = Arc::new(AtomicBool::new(false));
        let (close_entered_tx, close_entered_rx) = mpsc::channel();
        let (close_release_tx, close_release_rx) = mpsc::channel();
        let block_next_close = Arc::new(AtomicBool::new(false));
        let mic = BlockingLanCloseMic {
            open_state: Arc::clone(&open_state),
            close_entered_tx: Mutex::new(Some(close_entered_tx)),
            close_release_rx: Mutex::new(Some(close_release_rx)),
            block_next_close: Arc::clone(&block_next_close),
        };
        let rt = MobileSessionRuntime::new(TestDecoder::default(), TestAudio, mic);
        assert!(rt.start_native_mic(48_000, 1, true, false));
        assert!(open_state.load(Ordering::SeqCst));

        // Simulate a hung LAN worker that blocks past WORKER_STOP_TIMEOUT.
        let (worker_release_tx, worker_release_rx) = mpsc::channel::<()>();
        let worker_done = Arc::new((Mutex::new(false), Condvar::new()));
        let worker_done_bg = Arc::clone(&worker_done);
        let shared_bg = Arc::clone(&rt.shared);
        let worker_gen = rt
            .shared
            .active_lan_gen
            .fetch_add(1, Ordering::AcqRel)
            .wrapping_add(1);
        rt.shared.lan_running.store(true, Ordering::Release);
        {
            let mut snap = rt.shared.snapshot.lock().unwrap();
            snap.transport = TransportKind::Lan.as_str().to_owned();
            snap.state = "streaming".to_owned();
            snap.mic_active = true;
            snap.mic_requested = true;
        }
        let handle = thread::spawn(move || {
            let _ = worker_release_rx.recv_timeout(Duration::from_secs(3));
            // Worker exits after timeout; stale generation must NOT commit cleanup.
            let committed =
                finish_worker_if_current(&shared_bg, &shared_bg.active_lan_gen, worker_gen, || {});
            assert!(!committed);
            let (lock, cv) = &*worker_done_bg;
            *lock.lock().unwrap() = true;
            cv.notify_all();
        });
        {
            let mut workers = rt.lifecycle.lock().unwrap();
            workers.lan_worker = Some(ManagedWorker {
                generation: worker_gen,
                stop: Arc::new(AtomicBool::new(false)),
                done: worker_done,
                handle,
            });
        }

        block_next_close.store(true, Ordering::Release);
        let t0 = Instant::now();
        rt.stop_lan();
        let elapsed = t0.elapsed();
        assert!(
            elapsed < Duration::from_millis(500),
            "stop_lan() exceeded bounded stop budget: {elapsed:?}"
        );
        assert!(
            !rt.is_native_mic_running(),
            "native mic must be invalidated immediately on stop_lan timeout"
        );
        {
            let snap = rt.shared.snapshot.lock().unwrap();
            assert!(!snap.mic_active);
            assert!(!snap.mic_requested);
            assert_eq!(snap.transport, TransportKind::None.as_str());
        }
        close_entered_rx
            .recv_timeout(Duration::from_secs(2))
            .expect("detached reaper entered close_mic for timed-out LAN stop");
        let _ = close_release_tx.send(());

        // Wait briefly for reaper to complete close_mic().
        let deadline = Instant::now() + Duration::from_secs(2);
        while open_state.load(Ordering::SeqCst) && Instant::now() < deadline {
            thread::sleep(Duration::from_millis(5));
        }
        assert!(
            !open_state.load(Ordering::SeqCst),
            "backend mic must actually close after stop_lan timeout"
        );

        // Now simulate subsequent USB session starting a new mic before the hung LAN worker exits.
        assert!(rt.start_native_mic(48_000, 1, true, false));
        assert!(rt.is_native_mic_running());
        assert!(open_state.load(Ordering::SeqCst));
        let _ = worker_release_tx.send(());
        thread::sleep(Duration::from_millis(30));
        assert!(
            rt.is_native_mic_running() && open_state.load(Ordering::SeqCst),
            "late exiting LAN worker must not disturb subsequent USB mic"
        );
    }

    #[test]
    fn p1_01_stale_open_failure_report_does_not_clear_newer_start_request() {
        use deskmate_protocol::protocol::MicControlMessage;
        use std::sync::atomic::AtomicUsize;
        use std::sync::mpsc;

        #[derive(Default)]
        struct BlockingOpenMic {
            entered_tx: Mutex<Option<mpsc::Sender<()>>>,
            release_rx: Mutex<Option<mpsc::Receiver<()>>>,
            close_calls: Arc<AtomicUsize>,
        }
        impl NativeMicCapturer for BlockingOpenMic {
            fn open_mic(
                &mut self,
                _sample_rate_hz: u32,
                _channels: u8,
                _aec_ns_enabled: bool,
                _callback: PcmCallback,
            ) -> bool {
                if let Some(tx) = self.entered_tx.lock().unwrap().take() {
                    let _ = tx.send(());
                }
                if let Some(rx) = self.release_rx.lock().unwrap().take() {
                    let _ = rx.recv_timeout(Duration::from_secs(3));
                }
                true
            }
            fn close_mic(&mut self) {
                self.close_calls.fetch_add(1, Ordering::SeqCst);
            }
            fn set_muted(&self, _muted: bool) {}
            fn state(&self) -> MicState {
                MicState::default()
            }
        }

        let (entered_tx, entered_rx) = mpsc::channel();
        let (release_tx, release_rx) = mpsc::channel();
        let close_calls = Arc::new(AtomicUsize::new(0));
        let mic = BlockingOpenMic {
            entered_tx: Mutex::new(Some(entered_tx)),
            release_rx: Mutex::new(Some(release_rx)),
            close_calls: Arc::clone(&close_calls),
        };
        let (rt, mut host, mut engine) = make_streaming_host_engine_pair(mic);
        let rt = Arc::new(rt);
        rt.shared.running.store(true, Ordering::Release);

        // 1. Host sends Start (req1).
        assert_eq!(
            host.send_mic_control(&MicControlMessage {
                command: MicControlCommand::Start,
                flags: 0,
                sample_rate_hz: 48_000,
                channels: 1,
            }),
            SessionCommandStatus::Ok
        );
        host.pump();
        engine.pump();
        let _ = mirror_engine_snapshot(&engine, &rt.shared, 0, None);
        let tel1 = engine.mic().telemetry();
        assert!(tel1.requested);
        let session_gen = tel1.session_gen;
        let req1 = tel1.request_gen;

        // 2. Start blocking open_mic() for req1 on another thread.
        let rt_bg = Arc::clone(&rt);
        let start_thread =
            thread::spawn(move || rt_bg.start_native_mic_detailed(48_000, 1, true, false));
        entered_rx
            .recv_timeout(Duration::from_secs(2))
            .expect("open_mic entered");

        // 3. Host rapidly sends Stop (req2) and a fresh Start (req3).
        assert_eq!(
            host.send_mic_control(&MicControlMessage {
                command: MicControlCommand::Stop,
                flags: 0,
                sample_rate_hz: 48_000,
                channels: 1,
            }),
            SessionCommandStatus::Ok
        );
        assert_eq!(
            host.send_mic_control(&MicControlMessage {
                command: MicControlCommand::Start,
                flags: 0,
                sample_rate_hz: 48_000,
                channels: 1,
            }),
            SessionCommandStatus::Ok
        );
        host.pump();
        engine.pump();
        let _ = mirror_engine_snapshot(&engine, &rt.shared, 0, None);
        let tel3 = engine.mic().telemetry();
        assert!(tel3.requested);
        assert!(tel3.request_gen > req1);
        let req3 = tel3.request_gen;

        // 4. Unblock open_mic() — must return Invalidated (NOT Failed) and close hardware.
        let _ = release_tx.send(());
        let outcome = start_thread.join().expect("start thread joined");
        assert_eq!(outcome, NativeMicStartOutcome::Invalidated);
        assert!(!rt.is_native_mic_running());

        // 5. Even if a platform layer still attempts to report failure for stale req1
        //    (both via runtime snapshot check and directly through engine command),
        //    the newer Start (req3) MUST stay requested with unchanged request_gen.
        assert!(
            !rt.report_mic_permission_denied_for_request(session_gen, req1),
            "runtime must reject stale req1 permission-denied report"
        );
        assert!(
            !engine.send_mic_control_for_request(
                MicControlCommand::StatusReport as u8,
                K_MIC_CONTROL_FLAG_PERMISSION_DENIED,
                0,
                0,
                session_gen,
                req1,
            ),
            "engine must reject stale req1 permission-denied control"
        );
        let tel_after = engine.mic().telemetry();
        assert!(
            tel_after.requested,
            "newer Start req3 must remain requested"
        );
        assert_eq!(
            tel_after.request_gen, req3,
            "stale req1 report must not bump request_gen past req3"
        );
        rt.shared.running.store(false, Ordering::Release);
    }

    #[test]
    fn p0_01_and_p1_03_usb_natural_exit_then_lan_timeout_reaps_mic_and_resets_all_lan_tags() {
        use std::sync::atomic::AtomicUsize;
        use std::sync::mpsc;

        #[derive(Default)]
        struct TrackingCloseMic {
            open_state: Arc<AtomicBool>,
            close_calls: Arc<AtomicUsize>,
        }
        impl NativeMicCapturer for TrackingCloseMic {
            fn open_mic(
                &mut self,
                _sample_rate_hz: u32,
                _channels: u8,
                _aec_ns_enabled: bool,
                _callback: PcmCallback,
            ) -> bool {
                self.open_state.store(true, Ordering::SeqCst);
                true
            }
            fn close_mic(&mut self) {
                self.close_calls.fetch_add(1, Ordering::SeqCst);
                self.open_state.store(false, Ordering::SeqCst);
            }
            fn set_muted(&self, _muted: bool) {}
            fn state(&self) -> MicState {
                MicState::default()
            }
        }

        for &(transport_tag, is_usb_ip) in &[
            ("lan_connecting", false),
            ("lan_tcp", false),
            ("lan_udp_fec", false),
            ("lan_usb_ip_tcp", true),
            ("lan_usb_ip_udp_fec", true),
        ] {
            let open_state = Arc::new(AtomicBool::new(false));
            let close_calls = Arc::new(AtomicUsize::new(0));
            let rt = MobileSessionRuntime::new(
                TestDecoder::default(),
                TestAudio,
                TrackingCloseMic {
                    open_state: Arc::clone(&open_state),
                    close_calls: Arc::clone(&close_calls),
                },
            );

            // Simulate a USB worker that exited naturally: `running == false`,
            // `done == true`, yet `workers.worker` still holds the finished `ManagedWorker`.
            let usb_done = Arc::new((Mutex::new(true), Condvar::new()));
            let usb_handle = thread::spawn(|| {});
            {
                let mut workers = rt.lifecycle.lock().unwrap();
                workers.worker = Some(ManagedWorker {
                    generation: 1,
                    stop: Arc::new(AtomicBool::new(false)),
                    done: usb_done,
                    handle: usb_handle,
                });
            }
            rt.shared.running.store(false, Ordering::Release);

            // Start native mic for LAN session and install a hung LAN worker.
            assert!(rt.start_native_mic(48_000, 1, true, false));
            assert!(open_state.load(Ordering::SeqCst));
            let (release_tx, release_rx) = mpsc::channel::<()>();
            let lan_done = Arc::new((Mutex::new(false), Condvar::new()));
            let lan_done_bg = Arc::clone(&lan_done);
            let lan_gen = rt
                .shared
                .active_lan_gen
                .fetch_add(1, Ordering::AcqRel)
                .wrapping_add(1);
            rt.shared.lan_running.store(true, Ordering::Release);
            {
                let mut snap = rt.shared.snapshot.lock().unwrap();
                snap.transport = transport_tag.to_owned();
                snap.lan_is_usb_ip = is_usb_ip;
                snap.state = "streaming".to_owned();
                snap.mic_active = true;
                snap.mic_requested = true;
            }
            let lan_handle = thread::spawn(move || {
                let _ = release_rx.recv_timeout(Duration::from_secs(3));
                let (lock, cv) = &*lan_done_bg;
                *lock.lock().unwrap() = true;
                cv.notify_all();
            });
            {
                let mut workers = rt.lifecycle.lock().unwrap();
                workers.lan_worker = Some(ManagedWorker {
                    generation: lan_gen,
                    stop: Arc::new(AtomicBool::new(false)),
                    done: lan_done,
                    handle: lan_handle,
                });
            }

            rt.stop_lan();
            assert!(
                !rt.is_native_mic_running(),
                "{transport_tag}: finished USB handle must NOT skip LAN mic teardown"
            );
            let deadline = Instant::now() + Duration::from_secs(2);
            while open_state.load(Ordering::SeqCst) && Instant::now() < deadline {
                thread::sleep(Duration::from_millis(5));
            }
            assert!(
                !open_state.load(Ordering::SeqCst),
                "{transport_tag}: backend mic must close after stop_lan timeout"
            );
            {
                let snap = rt.shared.snapshot.lock().unwrap();
                assert!(
                    !snap.mic_active,
                    "{transport_tag}: mic_active must be false"
                );
                assert!(
                    !snap.mic_requested,
                    "{transport_tag}: mic_requested must be false"
                );
                assert_eq!(
                    snap.transport,
                    TransportKind::None.as_str(),
                    "{transport_tag}: transport tag must reset to none"
                );
                assert!(
                    !snap.lan_is_usb_ip,
                    "{transport_tag}: lan_is_usb_ip must reset"
                );
                assert_eq!(
                    snap.state, "idle",
                    "{transport_tag}: state must reset to idle"
                );
            }
            let _ = release_tx.send(());
        }
    }

    #[test]
    fn p1_04_auto_reconnect_control_and_manual_reconnect() {
        struct ControlledDropSession {
            trigger_drop: Arc<AtomicBool>,
            streaming: bool,
            stats: LanLinkStats,
            work_modes: Arc<Mutex<Vec<WorkMode>>>,
        }

        impl LanTransportSession for ControlledDropSession {
            fn pump(&mut self) -> bool {
                if self.trigger_drop.load(Ordering::Acquire) {
                    return false;
                }
                thread::sleep(Duration::from_millis(5));
                true
            }
            fn interrupt(&self) {}
            fn stats(&self) -> LanLinkStats {
                self.stats.clone()
            }
            fn is_streaming(&self) -> bool {
                self.streaming
            }
            fn tcp_port(&self) -> u16 {
                19820
            }
            fn terminal_failure(&self) -> Option<SessionFailure> {
                self.trigger_drop
                    .load(Ordering::Acquire)
                    .then_some(SessionFailure::HeartbeatTimeout)
            }
            fn set_work_mode(&mut self, mode: WorkMode) -> bool {
                self.work_modes.lock().unwrap().push(mode);
                true
            }
        }

        struct ControlledDropConnector {
            trigger_drop: Arc<AtomicBool>,
            calls: Arc<std::sync::atomic::AtomicUsize>,
            error_msg: String,
            work_modes: Arc<Mutex<Vec<WorkMode>>>,
        }

        impl LanTransportConnector for ControlledDropConnector {
            fn connect(
                &self,
                _options: &LanConnectOptions,
                _cancel: &AtomicBool,
                _media: LanRuntimeMedia,
            ) -> Result<Box<dyn LanTransportSession>, String> {
                let idx = self.calls.fetch_add(1, Ordering::AcqRel);
                if idx == 0 {
                    Ok(Box::new(ControlledDropSession {
                        trigger_drop: Arc::clone(&self.trigger_drop),
                        streaming: true,
                        stats: LanLinkStats {
                            ip: "127.0.0.1".to_owned(),
                            fingerprint: "AA:BB:CC:DD".to_owned(),
                            error: self.error_msg.clone(),
                            ..LanLinkStats::default()
                        },
                        work_modes: Arc::clone(&self.work_modes),
                    }))
                } else {
                    Ok(Box::new(ControlledDropSession {
                        trigger_drop: Arc::new(AtomicBool::new(false)),
                        streaming: true,
                        stats: LanLinkStats {
                            ip: "127.0.0.1".to_owned(),
                            fingerprint: "AA:BB:CC:DD".to_owned(),
                            ..LanLinkStats::default()
                        },
                        work_modes: Arc::clone(&self.work_modes),
                    }))
                }
            }
        }

        let wait_state = |rt: &MobileSessionRuntime<TestDecoder, TestAudio, CapturingMic>,
                          expected: &str| {
            let deadline = Instant::now() + Duration::from_secs(2);
            while rt.shared.snapshot.lock().unwrap().state != expected {
                assert!(
                    Instant::now() < deadline,
                    "timed out waiting for state={expected}, last={}",
                    rt.shared.snapshot.lock().unwrap().state
                );
                thread::sleep(Duration::from_millis(5));
            }
        };

        // Case 1: options.auto_reconnect == false disables automatic reconnect after drop.
        {
            let rt = MobileSessionRuntime::new(
                TestDecoder::default(),
                TestAudio,
                CapturingMic::default(),
            );
            let drop_flag = Arc::new(AtomicBool::new(false));
            let calls = Arc::new(std::sync::atomic::AtomicUsize::new(0));
            rt.set_lan_connector(Some(Arc::new(ControlledDropConnector {
                trigger_drop: Arc::clone(&drop_flag),
                calls: Arc::clone(&calls),
                error_msg: "connect_failed: connect_timeout".to_owned(),
                work_modes: Arc::new(Mutex::new(Vec::new())),
            })));
            rt.start_lan(LanConnectOptions {
                host_ip: "127.0.0.1".to_owned(),
                tcp_port: 19820,
                expected_fingerprint: "AA:BB:CC:DD".to_owned(),
                auto_reconnect: false,
                ..LanConnectOptions::default()
            })
            .unwrap();
            wait_state(&rt, "streaming");
            drop_flag.store(true, Ordering::Release);
            wait_state(&rt, "disconnected");
            assert_eq!(
                calls.load(Ordering::Acquire),
                1,
                "auto_reconnect=false option must prevent retry"
            );
            let snap = rt.snapshot_json();
            assert!(
                snap.contains(r#""lanError":"connect_failed""#),
                "expected structured lanError, got {snap}"
            );
            assert!(
                snap.contains(r#""error":"connect_timeout""#),
                "expected detailed error, got {snap}"
            );
        }

        // Case 2: set_auto_reconnect(false) is NOT overwritten by start_lan(auto_reconnect: true).
        {
            let rt = MobileSessionRuntime::new(
                TestDecoder::default(),
                TestAudio,
                CapturingMic::default(),
            );
            rt.set_auto_reconnect(false);
            let drop_flag = Arc::new(AtomicBool::new(false));
            let calls = Arc::new(std::sync::atomic::AtomicUsize::new(0));
            rt.set_lan_connector(Some(Arc::new(ControlledDropConnector {
                trigger_drop: Arc::clone(&drop_flag),
                calls: Arc::clone(&calls),
                error_msg: String::new(),
                work_modes: Arc::new(Mutex::new(Vec::new())),
            })));
            rt.start_lan(LanConnectOptions {
                host_ip: "127.0.0.1".to_owned(),
                tcp_port: 19820,
                expected_fingerprint: "AA:BB:CC:DD".to_owned(),
                auto_reconnect: true,
                ..LanConnectOptions::default()
            })
            .unwrap();
            wait_state(&rt, "streaming");
            drop_flag.store(true, Ordering::Release);
            wait_state(&rt, "disconnected");
            assert_eq!(
                calls.load(Ordering::Acquire),
                1,
                "runtime set_auto_reconnect(false) must persist across start_lan"
            );
        }

        // Case 3: default auto_reconnect=true still automatically reconnects.
        {
            let rt = MobileSessionRuntime::new(
                TestDecoder::default(),
                TestAudio,
                CapturingMic::default(),
            );
            let drop_flag = Arc::new(AtomicBool::new(false));
            let calls = Arc::new(std::sync::atomic::AtomicUsize::new(0));
            rt.set_lan_connector(Some(Arc::new(ControlledDropConnector {
                trigger_drop: Arc::clone(&drop_flag),
                calls: Arc::clone(&calls),
                error_msg: String::new(),
                work_modes: Arc::new(Mutex::new(Vec::new())),
            })));
            rt.start_lan(LanConnectOptions {
                host_ip: "127.0.0.1".to_owned(),
                tcp_port: 19820,
                expected_fingerprint: "AA:BB:CC:DD".to_owned(),
                ..LanConnectOptions::default()
            })
            .unwrap();
            wait_state(&rt, "streaming");
            drop_flag.store(true, Ordering::Release);
            let deadline = Instant::now() + Duration::from_secs(3);
            while calls.load(Ordering::Acquire) < 2 {
                assert!(
                    Instant::now() < deadline,
                    "auto_reconnect=true must retry after transient drop"
                );
                thread::sleep(Duration::from_millis(10));
            }
            wait_state(&rt, "streaming");
            rt.stop_lan();
        }

        // Case 4: manual reconnect_session() works even when auto_reconnect is disabled.
        {
            let rt = MobileSessionRuntime::new(
                TestDecoder::default(),
                TestAudio,
                CapturingMic::default(),
            );
            rt.set_auto_reconnect(false);
            let drop_flag = Arc::new(AtomicBool::new(false));
            let calls = Arc::new(std::sync::atomic::AtomicUsize::new(0));
            rt.set_lan_connector(Some(Arc::new(ControlledDropConnector {
                trigger_drop: Arc::clone(&drop_flag),
                calls: Arc::clone(&calls),
                error_msg: String::new(),
                work_modes: Arc::new(Mutex::new(Vec::new())),
            })));
            rt.start_lan(LanConnectOptions {
                host_ip: "127.0.0.1".to_owned(),
                tcp_port: 19820,
                expected_fingerprint: "AA:BB:CC:DD".to_owned(),
                auto_reconnect: false,
                ..LanConnectOptions::default()
            })
            .unwrap();
            wait_state(&rt, "streaming");
            assert!(rt.reconnect_session());
            let deadline = Instant::now() + Duration::from_secs(2);
            while calls.load(Ordering::Acquire) < 2 {
                assert!(
                    Instant::now() < deadline,
                    "manual reconnect must not be blocked by auto_reconnect=false"
                );
                thread::sleep(Duration::from_millis(10));
            }
            wait_state(&rt, "streaming");
            rt.stop_lan();
        }
    }

    #[test]
    fn p1_05_lan_error_splits_code_and_detail_in_json_snapshot() {
        assert_eq!(split_lan_error(""), ("", ""));
        assert_eq!(
            split_lan_error("connect_failed: connect_timeout"),
            ("connect_failed", "connect_timeout")
        );
        assert_eq!(
            split_lan_error("handshake_timeout"),
            ("handshake_timeout", "handshake_timeout")
        );
        assert_eq!(
            split_lan_error("identity_store_error: permission denied: /x"),
            ("identity_store_error", "permission denied: /x")
        );
        assert_eq!(
            split_lan_error("pin_required: "),
            ("pin_required", "pin_required")
        );

        struct FailingLanConnector;
        impl LanTransportConnector for FailingLanConnector {
            fn connect(
                &self,
                _options: &LanConnectOptions,
                _cancel: &AtomicBool,
                _media: LanRuntimeMedia,
            ) -> Result<Box<dyn LanTransportSession>, String> {
                Err("connect_failed: connect_timeout".to_owned())
            }
        }

        let rt =
            MobileSessionRuntime::new(TestDecoder::default(), TestAudio, CapturingMic::default());
        rt.set_lan_connector(Some(Arc::new(FailingLanConnector)));
        rt.start_lan(LanConnectOptions {
            host_ip: "127.0.0.1".to_owned(),
            tcp_port: 19820,
            ..LanConnectOptions::default()
        })
        .unwrap();
        let deadline = Instant::now() + Duration::from_secs(2);
        while rt.shared.snapshot.lock().unwrap().state != "disconnected" {
            assert!(Instant::now() < deadline);
            thread::sleep(Duration::from_millis(5));
        }
        let json = rt.snapshot_json();
        assert!(
            json.contains(r#""lanError":"connect_failed""#),
            "expected pure code lanError, got {json}"
        );
        assert!(
            json.contains(r#""error":"connect_timeout""#),
            "expected detail error, got {json}"
        );
    }

    #[test]
    fn p1_08_command_queue_protects_key_mouse_releases_coalesces_mouse_and_emits_resync() {
        use deskmate_protocol::protocol::{
            K_KEY_FLAG_DOWN, K_MOUSE_ACTION_BUTTON_DOWN, K_MOUSE_ACTION_BUTTON_UP,
            K_MOUSE_ACTION_MOVE, K_MOUSE_BUTTON_LEFT, K_MOUSE_FLAG_RELATIVE,
        };

        let mut q = CommandQueue::new();
        // Consecutive relative mouse moves coalesce in-place by summing deltas.
        q.enqueue_single_input(
            1,
            InputEvent {
                kind: InputKind::Mouse,
                pointer_id: K_MOUSE_ACTION_MOVE,
                flags: K_MOUSE_FLAG_RELATIVE,
                dx: 2.0,
                dy: -3.0,
                timestamp_us: 1,
                ..InputEvent::default()
            },
        );
        q.enqueue_single_input(
            1,
            InputEvent {
                kind: InputKind::Mouse,
                pointer_id: K_MOUSE_ACTION_MOVE,
                flags: K_MOUSE_FLAG_RELATIVE,
                dx: 5.5,
                dy: 1.5,
                timestamp_us: 2,
                ..InputEvent::default()
            },
        );
        assert_eq!(q.len(), 1);
        let (items, resync, _) = q.drain_all();
        assert!(!resync.any());
        match items[0].command {
            RuntimeCommand::SendInput(ev) => {
                assert!((ev.dx - 7.5).abs() < 1e-5 && (ev.dy + 1.5).abs() < 1e-5);
            }
            _ => panic!("expected SendInput"),
        }

        // Fill CommandQueue with KeyUp + MouseButtonUp at head, followed by KeyDown + MouseButtonDown.
        q.enqueue_single_input(
            1,
            InputEvent {
                kind: InputKind::Key,
                flags: 0,
                keycode: 0x04,
                timestamp_us: 10,
                ..InputEvent::default()
            },
        );
        q.enqueue_single_input(
            1,
            InputEvent {
                kind: InputKind::Mouse,
                pointer_id: K_MOUSE_ACTION_BUTTON_UP,
                keycode: K_MOUSE_BUTTON_LEFT,
                timestamp_us: 11,
                ..InputEvent::default()
            },
        );
        for i in 2..(MAX_RUNTIME_COMMANDS + 2) {
            q.enqueue_single_input(
                1,
                InputEvent {
                    kind: if i % 2 == 0 {
                        InputKind::Key
                    } else {
                        InputKind::Mouse
                    },
                    pointer_id: if i % 2 == 0 {
                        0
                    } else {
                        K_MOUSE_ACTION_BUTTON_DOWN
                    },
                    flags: if i % 2 == 0 { K_KEY_FLAG_DOWN } else { 0 },
                    keycode: if i % 2 == 0 {
                        0x05
                    } else {
                        K_MOUSE_BUTTON_LEFT
                    },
                    timestamp_us: 100 + i as u64,
                    ..InputEvent::default()
                },
            );
        }
        let flags = q.input_resync_flags();
        assert!(flags.key && flags.mouse);
        let (drained, drained_flags, _) = q.drain_all();
        assert!(drained_flags.key && drained_flags.mouse);
        assert!(drained
            .iter()
            .any(|e| matches!(e.command, RuntimeCommand::SendInput(ev) if ev.timestamp_us == 10)));
        assert!(drained
            .iter()
            .any(|e| matches!(e.command, RuntimeCommand::SendInput(ev) if ev.timestamp_us == 11)));
    }
}
