use std::ffi::{c_int, c_void};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{mpsc, Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use deskmate_mobile_engine::mic_abi::{MicState, NativeMicCapturer};
use deskmate_mobile_engine::{
    AudioOutputBackend, ClipboardSendResult, LanConnectOptions, LanLinkStats,
    LanTransportConnector, LanTransportSession, MobileSessionRuntime, PcmCallback,
    ReceivedLanVideoFrame, RuntimeDeviceConfigC, SystemMonotonicClock, VideoDecoderBackend,
    VideoDecoderConfig, MOBILE_INITIAL_IDR_TIMEOUT_NS, MOBILE_STAGE_TIMEOUT_NS,
};
#[cfg(unix)]
use deskmate_protocol::host_session::HostSession;
#[cfg(unix)]
use deskmate_protocol::io::{ByteIo, IoResult};
use deskmate_protocol::protocol::{
    AudioFrame, CapabilitySet, ClientPlatform, DisplayResolution, PixelFormat, VideoEncoder,
    K_MAX_CAPABILITY_ITEMS,
};
#[cfg(unix)]
use deskmate_protocol::protocol::{
    HostCapabilities, HostOs, TrackpadBackend, K_INPUT_CAP_CLIPBOARD_SYNC,
    K_INPUT_CAP_COLOR_PROFILE, K_INPUT_CAP_HDR10, K_INPUT_CAP_MIRROR_DISPLAY,
    K_INPUT_CAP_STREAM_QUALITY, K_INPUT_CAP_TEXT_INPUT,
};
use deskmate_protocol::session::{DeviceSessionConfig, SessionLimits};
#[cfg(unix)]
use deskmate_protocol::session::{HostSessionConfig, NoopHostBoundary};

#[derive(Clone, Default)]
struct NullDecoder;

impl VideoDecoderBackend for NullDecoder {
    unsafe fn open(
        &mut self,
        _config: &VideoDecoderConfig,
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

    fn close(&mut self) {}

    fn consume_keyframe_request(&mut self) -> bool {
        false
    }

    fn is_open(&self) -> bool {
        false
    }
}

#[derive(Clone, Default)]
struct NullAudio;

impl AudioOutputBackend for NullAudio {
    fn open(&mut self, _sample_rate_hz: u32, _channels: u8) -> bool {
        true
    }
    fn push(&mut self, _pcm_data: &[u8]) {}
    fn reset_buffer(&mut self) {}
    fn close(&mut self) {}
    fn is_open(&self) -> bool {
        false
    }
}

#[derive(Default)]
struct MockMicCapturer;

impl NativeMicCapturer for MockMicCapturer {
    fn open_mic(
        &mut self,
        _sample_rate_hz: u32,
        _channels: u8,
        _aec_ns_enabled: bool,
        _callback: PcmCallback,
    ) -> bool {
        false
    }
    fn close_mic(&mut self) {}
    fn set_muted(&self, _muted: bool) {}
    fn state(&self) -> MicState {
        MicState {
            sample_rate_hz: 48_000,
            channels: 1,
            open: false,
            aec_ns_enabled: false,
            muted: false,
            needs_reopen: false,
            rms_level: 0.0,
        }
    }
}

type TestRuntime = MobileSessionRuntime<NullDecoder, NullAudio, MockMicCapturer>;

fn make_runtime() -> TestRuntime {
    MobileSessionRuntime::new(NullDecoder, NullAudio, MockMicCapturer)
}

fn android_base() -> RuntimeDeviceConfigC {
    RuntimeDeviceConfigC {
        width: 2800,
        height: 1840,
        refresh_hz: 120,
        client_platform: ClientPlatform::Android as u8,
        supports_hevc: true,
        supports_p010: false,
        supports_clipboard_sync: true,
        supports_readiness_feedback: true,
        supports_input_share: false,
    }
}

struct RecordingLanConnector {
    configs: Arc<Mutex<Vec<DeviceSessionConfig>>>,
    block_connect_until_cancel: bool,
}

struct StubLanSession {
    stop: Arc<AtomicBool>,
    send_clip: bool,
}

impl LanTransportSession for StubLanSession {
    fn pump(&mut self) -> bool {
        !self.stop.load(Ordering::Acquire)
    }

    fn interrupt(&self) {
        self.stop.store(true, Ordering::Release);
    }

    fn stats(&self) -> LanLinkStats {
        LanLinkStats {
            is_usb_ip: false,
            ip: "192.168.1.50".to_owned(),
            host_name: "DeskMac".to_owned(),
            fingerprint: "deadbeef".to_owned(),
            rtt_ms: 4.0,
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

    fn take_video_frames(&mut self) -> Vec<ReceivedLanVideoFrame> {
        Vec::new()
    }

    fn take_audio_frames(&mut self) -> Vec<AudioFrame> {
        Vec::new()
    }

    fn take_clipboard_texts(&mut self) -> Vec<String> {
        if self.send_clip {
            self.send_clip = false;
            vec!["clipboard-from-host".to_owned()]
        } else {
            Vec::new()
        }
    }
}

impl LanTransportConnector for RecordingLanConnector {
    fn connect(
        &self,
        _options: &LanConnectOptions,
        cancel: &AtomicBool,
        media: deskmate_mobile_engine::LanRuntimeMedia,
    ) -> Result<Box<dyn LanTransportSession>, String> {
        if self.block_connect_until_cancel {
            let deadline = Instant::now() + Duration::from_secs(2);
            while !cancel.load(Ordering::Acquire) && Instant::now() < deadline {
                thread::sleep(Duration::from_millis(2));
            }
            return Err("cancelled connect".to_owned());
        }
        self.configs.lock().unwrap().push(media.config.clone());
        Ok(Box::new(StubLanSession {
            stop: Arc::new(AtomicBool::new(false)),
            send_clip: true,
        }))
    }
}

fn lan_opts(allow_preempt: bool, usb_ip: bool) -> LanConnectOptions {
    LanConnectOptions {
        host_ip: "192.168.1.50".to_owned(),
        tcp_port: 19820,
        allow_preempt_usb: allow_preempt,
        target_is_usb_ip_hint: usb_ip,
        ..LanConnectOptions::default()
    }
}

#[test]
fn mobile_session_config_uses_20s_stage_and_10s_initial_idr_timeouts() {
    let cfg = RuntimeDeviceConfigC::default().into_session_config();
    assert_eq!(cfg.limits.stage_timeout_ns, 20_000_000_000);
    assert_eq!(cfg.limits.initial_idr_timeout_ns, 10_000_000_000);
    assert_eq!(cfg.limits.stage_timeout_ns, MOBILE_STAGE_TIMEOUT_NS);
    assert_eq!(
        cfg.limits.initial_idr_timeout_ns,
        MOBILE_INITIAL_IDR_TIMEOUT_NS
    );

    let rt = make_runtime();
    let built = rt.build_session_config(android_base());
    assert_eq!(built.limits.stage_timeout_ns, 20_000_000_000);
    assert_eq!(built.limits.initial_idr_timeout_ns, 10_000_000_000);

    // Desktop protocol defaults remain untouched.
    let desktop_default = DeviceSessionConfig::default();
    assert_eq!(desktop_default.limits.stage_timeout_ns, 2_000_000_000);
    assert_eq!(desktop_default.limits.initial_idr_timeout_ns, 0);
    assert_ne!(
        desktop_default.limits,
        SessionLimits {
            stage_timeout_ns: MOBILE_STAGE_TIMEOUT_NS,
            initial_idr_timeout_ns: MOBILE_INITIAL_IDR_TIMEOUT_NS,
            ..SessionLimits::default()
        }
    );
}

#[test]
fn mobile_session_config_encoders_follow_preferred_codec() {
    let mut rt = make_runtime();
    rt.set_preferred_codec("auto");
    assert_eq!(
        rt.build_session_config(android_base())
            .capabilities
            .encoders,
        vec![VideoEncoder::Hevc, VideoEncoder::H264]
    );

    rt.set_preferred_codec("h264");
    assert_eq!(
        rt.build_session_config(android_base())
            .capabilities
            .encoders,
        vec![VideoEncoder::H264]
    );

    rt.set_preferred_codec("hevc");
    assert_eq!(
        rt.build_session_config(android_base())
            .capabilities
            .encoders,
        vec![VideoEncoder::Hevc]
    );

    rt.set_preferred_codec("avc");
    assert_eq!(
        rt.build_session_config(android_base())
            .capabilities
            .encoders,
        vec![VideoEncoder::H264]
    );

    // Non-HEVC hardware base only advertises H.264 in auto mode.
    rt.set_preferred_codec("auto");
    let no_hevc = RuntimeDeviceConfigC {
        supports_hevc: false,
        ..android_base()
    };
    assert_eq!(
        rt.build_session_config(no_hevc).capabilities.encoders,
        vec![VideoEncoder::H264]
    );

    // Verify start_lan / start_lan_with_config pass the built config to the connector.
    let recorded = Arc::new(Mutex::new(Vec::new()));
    rt.set_lan_connector(Some(Arc::new(RecordingLanConnector {
        configs: Arc::clone(&recorded),
        block_connect_until_cancel: false,
    })));
    rt.set_preferred_codec("h264");
    let cfg = rt.build_session_config(android_base());
    rt.start_lan_with_config(lan_opts(true, false), cfg)
        .expect("start_lan_with_config");
    let deadline = Instant::now() + Duration::from_secs(1);
    while Instant::now() < deadline && recorded.lock().unwrap().is_empty() {
        thread::sleep(Duration::from_millis(2));
    }
    rt.set_preferred_codec("hevc");
    rt.start_lan(lan_opts(true, false))
        .expect("default start_lan");
    let deadline = Instant::now() + Duration::from_secs(1);
    while Instant::now() < deadline && recorded.lock().unwrap().len() < 2 {
        thread::sleep(Duration::from_millis(2));
    }
    rt.stop_lan();

    let configs = recorded.lock().unwrap();
    assert_eq!(configs.len(), 2);
    assert_eq!(configs[0].capabilities.encoders, vec![VideoEncoder::H264]);
    assert_eq!(configs[1].capabilities.encoders, vec![VideoEncoder::Hevc]);
    assert_eq!(configs[0].client_platform, ClientPlatform::Android);
    assert_eq!(configs[0].limits.stage_timeout_ns, 20_000_000_000);
}

#[test]
fn mobile_session_config_pixel_formats_follow_main10_and_dynamic_range() {
    let rt = make_runtime();
    // Default no main10 -> only Nv12 regardless of dynamic range mode.
    for mode in [0u8, 1, 2] {
        rt.set_dynamic_range_mode(mode);
        assert_eq!(
            rt.build_session_config(android_base())
                .capabilities
                .pixel_formats,
            vec![PixelFormat::Nv12]
        );
    }

    rt.set_client_hdr_capabilities(true, true, "");
    let p010_base = RuntimeDeviceConfigC {
        supports_p010: true,
        ..android_base()
    };
    rt.set_dynamic_range_mode(0);
    assert_eq!(
        rt.build_session_config(p010_base)
            .capabilities
            .pixel_formats,
        vec![PixelFormat::Nv12, PixelFormat::P010]
    );
    for hdr_like in [1u8, 2] {
        rt.set_dynamic_range_mode(hdr_like);
        assert_eq!(
            rt.build_session_config(p010_base)
                .capabilities
                .pixel_formats,
            vec![PixelFormat::P010, PixelFormat::Nv12]
        );
    }
}

#[test]
fn mobile_session_config_resolutions_include_custom_target_and_native_fallback() {
    let rt = make_runtime();
    rt.set_display_metrics(2800, 1840, 2.0, 120);
    rt.set_preferred_refresh_hz(90);
    rt.set_preferred_resolution(1920, 1200);
    let cfg = rt.build_session_config(android_base());
    let res = &cfg.capabilities.resolutions;
    assert_eq!(
        res.first().copied(),
        Some(DisplayResolution {
            width: 1920,
            height: 1200,
            refresh_hz: 90
        })
    );
    assert!(res.iter().any(|r| r.width == 2800 && r.height == 1840));
    assert!(res.contains(&DisplayResolution {
        width: 2800,
        height: 1840,
        refresh_hz: 60
    }));
    assert!(res.len() <= K_MAX_CAPABILITY_ITEMS);
    for (i, a) in res.iter().enumerate() {
        assert!(!res[i + 1..].contains(a), "duplicate resolution {a:?}");
    }

    // Portrait custom target + portrait native fallback and presets.
    rt.set_display_metrics(1200, 1920, 2.0, 60);
    rt.set_preferred_refresh_hz(0);
    rt.set_preferred_resolution(800, 1280);
    let portrait = rt.build_session_config(RuntimeDeviceConfigC {
        width: 1200,
        height: 1920,
        refresh_hz: 60,
        ..android_base()
    });
    let pres = &portrait.capabilities.resolutions;
    assert_eq!(pres[0].width, 800);
    assert_eq!(pres[0].height, 1280);
    assert!(pres.iter().any(|r| r.width == 1200 && r.height == 1920));
    assert!(pres.len() <= K_MAX_CAPABILITY_ITEMS);

    // No custom resolution -> primary is native display target.
    rt.set_preferred_resolution(0, 0);
    rt.set_preferred_refresh_hz(0);
    let auto = rt.build_session_config(android_base());
    assert_eq!(auto.capabilities.resolutions[0].width, 1200);
    assert_eq!(auto.capabilities.resolutions[0].height, 1920);
}

#[cfg(unix)]
mod socket_helpers {
    use super::*;

    const AF_UNIX: c_int = 1;
    const SOCK_STREAM: c_int = 1;
    const F_GETFL: c_int = 3;
    const F_SETFL: c_int = 4;

    #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
    const O_NONBLOCK: c_int = 0o0004000;
    #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
    const O_NONBLOCK: c_int = 0x0004;

    #[cfg(any(target_os = "linux", target_os = "android", target_env = "ohos"))]
    const EAGAIN: i32 = 11;
    #[cfg(not(any(target_os = "linux", target_os = "android", target_env = "ohos")))]
    const EAGAIN: i32 = 35;

    extern "C" {
        fn socketpair(domain: c_int, sock_type: c_int, protocol: c_int, sv: *mut c_int) -> c_int;
        fn read(fd: c_int, buf: *mut c_void, count: usize) -> isize;
        fn write(fd: c_int, buf: *const c_void, count: usize) -> isize;
        fn fcntl(fd: c_int, cmd: c_int, ...) -> c_int;
        fn close(fd: c_int) -> c_int;
    }

    pub fn make_socketpair() -> (c_int, c_int) {
        let mut fds = [-1 as c_int; 2];
        let rc = unsafe { socketpair(AF_UNIX, SOCK_STREAM, 0, fds.as_mut_ptr()) };
        assert_eq!(rc, 0, "socketpair failed");
        for &fd in &fds {
            unsafe {
                let flags = fcntl(fd, F_GETFL, 0 as c_int);
                if flags >= 0 {
                    let _ = fcntl(fd, F_SETFL, flags | O_NONBLOCK);
                }
            }
        }
        (fds[0], fds[1])
    }

    pub fn close_fd(fd: c_int) {
        if fd >= 0 {
            unsafe {
                let _ = close(fd);
            }
        }
    }

    pub struct NonBlockingFdIo(pub c_int);

    impl ByteIo for NonBlockingFdIo {
        fn read(&mut self, destination: &mut [u8]) -> IoResult {
            let n = unsafe { read(self.0, destination.as_mut_ptr().cast(), destination.len()) };
            if n > 0 {
                IoResult::ok(n as usize)
            } else if n == 0 {
                IoResult::closed()
            } else {
                let err = std::io::Error::last_os_error().raw_os_error().unwrap_or(0);
                if err == EAGAIN {
                    IoResult::would_block()
                } else {
                    IoResult::error()
                }
            }
        }

        fn write(&mut self, source: &[u8]) -> IoResult {
            let n = unsafe { write(self.0, source.as_ptr().cast(), source.len()) };
            if n >= 0 {
                IoResult::ok(n as usize)
            } else {
                let err = std::io::Error::last_os_error().raw_os_error().unwrap_or(0);
                if err == EAGAIN {
                    IoResult::would_block()
                } else {
                    IoResult::error()
                }
            }
        }
    }
}

#[cfg(unix)]
fn spawn_usb_host(host_fd: c_int, stop: Arc<AtomicBool>) -> thread::JoinHandle<()> {
    thread::spawn(move || {
        let caps = CapabilitySet {
            encoders: vec![VideoEncoder::H264],
            pixel_formats: vec![PixelFormat::Nv12],
            resolutions: vec![DisplayResolution {
                width: 1920,
                height: 1200,
                refresh_hz: 60,
            }],
        };
        let host_caps = HostCapabilities {
            host_os: HostOs::MacOS,
            trackpad_backend: TrackpadBackend::NativeVirtualHid,
            input_capabilities: K_INPUT_CAP_MIRROR_DISPLAY
                | K_INPUT_CAP_STREAM_QUALITY
                | K_INPUT_CAP_COLOR_PROFILE
                | K_INPUT_CAP_HDR10
                | K_INPUT_CAP_CLIPBOARD_SYNC
                | K_INPUT_CAP_TEXT_INPUT,
        };
        let mut host = HostSession::new(
            socket_helpers::NonBlockingFdIo(host_fd),
            SystemMonotonicClock::new(),
            HostSessionConfig {
                capabilities: caps,
                host_capabilities: host_caps,
                video_stream_id: 0x1020_3040,
                ..HostSessionConfig::default()
            },
            NoopHostBoundary,
        );
        host.start();
        while !stop.load(Ordering::Acquire) {
            host.pump();
            thread::sleep(Duration::from_millis(2));
        }
        host.stop();
        socket_helpers::close_fd(host_fd);
    })
}

#[cfg(unix)]
fn usb_test_config() -> DeviceSessionConfig {
    DeviceSessionConfig {
        session_nonce: 0x1122_3344,
        capabilities: CapabilitySet {
            encoders: vec![VideoEncoder::H264],
            pixel_formats: vec![PixelFormat::Nv12],
            resolutions: vec![DisplayResolution {
                width: 1920,
                height: 1200,
                refresh_hz: 60,
            }],
        },
        client_platform: ClientPlatform::Android,
        supports_readiness_feedback: true,
        ..DeviceSessionConfig::default()
    }
}

#[cfg(unix)]
#[test]
fn usb_streaming_rejects_non_preempt_lan_and_usb_ip_preempts_cleanly() {
    let (host_fd, device_fd) = socket_helpers::make_socketpair();
    let mut rt = make_runtime();
    let recorded = Arc::new(Mutex::new(Vec::new()));
    rt.set_lan_connector(Some(Arc::new(RecordingLanConnector {
        configs: recorded,
        block_connect_until_cancel: false,
    })));
    rt.set_touch_enabled(true);
    unsafe { rt.set_surface(0xCAFEusize as *mut c_void) };
    rt.start_usb(device_fd, usb_test_config())
        .expect("start_usb");
    let host_stop = Arc::new(AtomicBool::new(false));
    let host_thread = spawn_usb_host(host_fd, Arc::clone(&host_stop));

    let deadline = Instant::now() + Duration::from_secs(3);
    while Instant::now() < deadline && !rt.is_usb_streaming() {
        thread::sleep(Duration::from_millis(5));
    }
    assert!(
        rt.is_usb_streaming(),
        "USB session did not reach streaming: {}",
        rt.snapshot_json()
    );

    // Non-preempt LAN is rejected while USB is genuinely streaming.
    let cfg = rt.build_session_config(android_base());
    let err = rt
        .start_lan_with_config(lan_opts(false, false), cfg)
        .expect_err("expected USB active rejection");
    assert_eq!(err, "USB session is active");
    assert!(rt.is_usb_running());
    assert!(rt.is_usb_streaming());
    assert!(!rt.is_lan_running());

    // USB-IP target preempts USB cleanly and can be restarted LAN -> LAN.
    let cfg = rt.build_session_config(android_base());
    rt.start_lan_with_config(lan_opts(false, true), cfg)
        .expect("USB-IP LAN preempts USB");
    assert!(!rt.is_usb_running());
    assert!(rt.is_lan_running());

    host_stop.store(true, Ordering::Release);
    host_thread.join().expect("join host thread");

    for _ in 0..3 {
        let t0 = Instant::now();
        let cfg = rt.build_session_config(android_base());
        rt.start_lan_with_config(lan_opts(true, false), cfg)
            .expect("LAN -> LAN restart");
        assert!(t0.elapsed() < Duration::from_secs(2));
        assert!(rt.is_lan_running());
        assert!(!rt.is_usb_running());
    }
    let t_stop = Instant::now();
    rt.stop();
    assert!(t_stop.elapsed() < Duration::from_secs(2));
    assert!(!rt.is_running());
    socket_helpers::close_fd(device_fd);
}

#[cfg(unix)]
#[test]
fn non_streaming_usb_is_preempted_without_allow_flag_and_usb_preempts_lan() {
    // USB fd without host handshake traffic stays in handshake (not streaming).
    let (host_fd, device_fd) = socket_helpers::make_socketpair();
    let mut rt = make_runtime();
    rt.set_lan_connector(Some(Arc::new(RecordingLanConnector {
        configs: Arc::new(Mutex::new(Vec::new())),
        block_connect_until_cancel: false,
    })));
    rt.start_usb(device_fd, usb_test_config())
        .expect("start_usb");
    thread::sleep(Duration::from_millis(30));
    assert!(!rt.is_usb_streaming());

    let cfg = rt.build_session_config(android_base());
    rt.start_lan_with_config(lan_opts(false, false), cfg)
        .expect("non-streaming USB can be preempted");
    assert!(!rt.is_usb_running());
    assert!(rt.is_lan_running());
    socket_helpers::close_fd(host_fd);
    socket_helpers::close_fd(device_fd);

    // Wired USB start stops active LAN.
    let (host_fd2, device_fd2) = socket_helpers::make_socketpair();
    rt.start_usb(device_fd2, usb_test_config())
        .expect("USB start over LAN");
    assert!(rt.is_usb_running());
    assert!(!rt.is_lan_running());
    rt.stop();
    socket_helpers::close_fd(host_fd2);
    socket_helpers::close_fd(device_fd2);
}

#[test]
fn stop_lan_cancels_inflight_connect_and_leaves_idle_state() {
    let mut rt = make_runtime();
    rt.set_lan_connector(Some(Arc::new(RecordingLanConnector {
        configs: Arc::new(Mutex::new(Vec::new())),
        block_connect_until_cancel: true,
    })));
    let cfg = rt.build_session_config(android_base());
    rt.start_lan_with_config(lan_opts(true, false), cfg)
        .expect("start_lan_with_config");
    thread::sleep(Duration::from_millis(30));
    let t0 = Instant::now();
    rt.stop_lan();
    assert!(t0.elapsed() < Duration::from_millis(500));
    assert!(!rt.is_lan_running());
    let snap = rt.snapshot_json();
    assert!(snap.contains("\"state\":\"idle\""), "snapshot: {snap}");
    assert!(!snap.contains("cancelled connect"), "snapshot: {snap}");
}

#[test]
fn clipboard_callback_can_reenter_runtime_without_lock_deadlock() {
    let mut rt = make_runtime();
    rt.set_lan_connector(Some(Arc::new(RecordingLanConnector {
        configs: Arc::new(Mutex::new(Vec::new())),
        block_connect_until_cancel: false,
    })));
    let (tx, rx) = mpsc::channel();
    let rt_ptr = (&rt as *const TestRuntime) as usize;
    let reentered = Arc::new(AtomicBool::new(false));
    let reentered_cb = Arc::clone(&reentered);
    rt.set_clipboard_callback(Some(Arc::new(move |text: &str| {
        assert_eq!(text, "clipboard-from-host");
        if reentered_cb.swap(true, Ordering::AcqRel) {
            return;
        }
        let runtime = unsafe { &*(rt_ptr as *const TestRuntime) };
        // Reentrant calls that acquire runtime internal mutexes, including
        // replacing the clipboard callback currently being invoked.
        let json = runtime.snapshot_json();
        let inbound = runtime.take_clipboard_text();
        let send = runtime.send_clipboard_text("callback-reply");
        runtime.set_clipboard_callback(None);
        let _ = tx.send((json.contains("lanIp"), inbound, send));
    })));

    let cfg = rt.build_session_config(android_base());
    rt.start_lan_with_config(lan_opts(true, false), cfg)
        .expect("start_lan_with_config");
    let outcome = rx.recv_timeout(Duration::from_secs(2));
    match outcome {
        Ok((saw_lan, inbound, send)) => {
            assert!(saw_lan);
            assert_eq!(inbound, "clipboard-from-host");
            assert_eq!(send, ClipboardSendResult::Queued);
        }
        Err(err) => {
            // Avoid hanging in runtime Drop -> join if a regression deadlocked
            // the worker thread.
            std::mem::forget(rt);
            panic!("clipboard callback reentrancy timed out: {err}");
        }
    }
    rt.stop();
    assert!(reentered.load(Ordering::Acquire));
    assert!(!rt.is_running());
}

struct ConfigurableLanSession {
    is_usb_ip: bool,
    udp_active: bool,
    rtt_ms: f64,
    ip: String,
    fingerprint: String,
    error: String,
    pumps_before_drop: Option<usize>,
    pumps: usize,
    stop: Arc<AtomicBool>,
}

impl LanTransportSession for ConfigurableLanSession {
    fn pump(&mut self) -> bool {
        if self.stop.load(Ordering::Acquire) {
            return false;
        }
        self.pumps += 1;
        if let Some(limit) = self.pumps_before_drop {
            if self.pumps >= limit {
                return false;
            }
        }
        true
    }

    fn interrupt(&self) {
        self.stop.store(true, Ordering::Release);
    }

    fn stats(&self) -> LanLinkStats {
        LanLinkStats {
            is_usb_ip: self.is_usb_ip,
            udp_active: self.udp_active,
            ip: self.ip.clone(),
            host_name: "DeskHost".to_owned(),
            fingerprint: self.fingerprint.clone(),
            rtt_ms: self.rtt_ms,
            error: self.error.clone(),
            ..LanLinkStats::default()
        }
    }
}

struct ConfigurableLanConnector {
    is_usb_ip: bool,
    udp_active: bool,
    pumps_before_drop: Option<usize>,
    error: String,
    seen_options: Arc<Mutex<Vec<LanConnectOptions>>>,
}

impl LanTransportConnector for ConfigurableLanConnector {
    fn connect(
        &self,
        options: &LanConnectOptions,
        cancel: &AtomicBool,
        _media: deskmate_mobile_engine::LanRuntimeMedia,
    ) -> Result<Box<dyn LanTransportSession>, String> {
        self.seen_options.lock().unwrap().push(options.clone());
        if cancel.load(Ordering::Acquire) {
            return Err("cancelled".to_owned());
        }
        Ok(Box::new(ConfigurableLanSession {
            is_usb_ip: self.is_usb_ip,
            udp_active: self.udp_active,
            rtt_ms: 5.5,
            ip: "192.168.1.99".to_owned(),
            fingerprint: "abcd1234ef".to_owned(),
            error: self.error.clone(),
            pumps_before_drop: self.pumps_before_drop,
            pumps: 0,
            stop: Arc::new(AtomicBool::new(false)),
        }))
    }
}

#[test]
fn canonical_lan_transport_tags_and_unexpected_disconnect_state() {
    let cases = [
        (false, false, "lan_tcp"),
        (false, true, "lan_udp_fec"),
        (true, false, "lan_usb_ip_tcp"),
        (true, true, "lan_usb_ip_udp_fec"),
    ];
    for (is_usb_ip, udp_active, expected_tag) in cases {
        let mut rt = make_runtime();
        let seen = Arc::new(Mutex::new(Vec::new()));
        rt.set_lan_connector(Some(Arc::new(ConfigurableLanConnector {
            is_usb_ip,
            udp_active,
            pumps_before_drop: None,
            error: String::new(),
            seen_options: Arc::clone(&seen),
        })));
        rt.start_lan(lan_opts(true, is_usb_ip)).expect("start_lan");
        let deadline = Instant::now() + Duration::from_secs(1);
        let expected_field = format!("\"transport\":\"{expected_tag}\"");
        let mut matched = false;
        while Instant::now() < deadline {
            if rt.snapshot_json().contains(&expected_field) {
                matched = true;
                break;
            }
            thread::sleep(Duration::from_millis(5));
        }
        assert!(
            matched,
            "expected {expected_field} in snapshot: {}",
            rt.snapshot_json()
        );
        rt.stop_lan();
        assert!(rt.snapshot_json().contains("\"state\":\"idle\""));
    }

    // Unexpected drop must NOT overwrite state to "idle"; preserve "disconnected" + error.
    let mut rt = make_runtime();
    rt.set_lan_connector(Some(Arc::new(ConfigurableLanConnector {
        is_usb_ip: false,
        udp_active: false,
        pumps_before_drop: Some(2),
        error: "peer_reset".to_owned(),
        seen_options: Arc::new(Mutex::new(Vec::new())),
    })));
    rt.start_lan(lan_opts(true, false)).expect("start_lan");
    let deadline = Instant::now() + Duration::from_secs(1);
    while Instant::now() < deadline && rt.is_lan_running() {
        thread::sleep(Duration::from_millis(5));
    }
    let snap = rt.snapshot_json();
    assert!(
        snap.contains("\"state\":\"disconnected\""),
        "unexpected drop must keep disconnected state: {snap}"
    );
    assert!(snap.contains("\"lanError\":\"peer_reset\""), "{snap}");
    assert!(snap.contains("\"error\":\"peer_reset\""), "{snap}");
}

#[test]
fn lan_reconnect_session_rebuilds_with_expected_fingerprint_and_clears_pin() {
    let mut rt = make_runtime();
    let seen = Arc::new(Mutex::new(Vec::new()));
    rt.set_lan_connector(Some(Arc::new(ConfigurableLanConnector {
        is_usb_ip: false,
        udp_active: true,
        pumps_before_drop: None,
        error: String::new(),
        seen_options: Arc::clone(&seen),
    })));
    let mut opts = lan_opts(true, false);
    opts.pin = "123456".to_owned();
    opts.qr_uri = "deskmate://pair?v=2&ip=192.168.1.99".to_owned();
    rt.start_lan(opts).expect("start_lan");

    let deadline = Instant::now() + Duration::from_secs(1);
    while Instant::now() < deadline && seen.lock().unwrap().is_empty() {
        thread::sleep(Duration::from_millis(5));
    }
    assert!(rt.reconnect_session());

    let deadline = Instant::now() + Duration::from_secs(1);
    while Instant::now() < deadline && seen.lock().unwrap().len() < 2 {
        thread::sleep(Duration::from_millis(5));
    }
    let history = seen.lock().unwrap().clone();
    assert_eq!(
        history.len(),
        2,
        "expected reconnect to invoke connect again"
    );
    assert_eq!(history[1].expected_fingerprint, "abcd1234ef");
    assert!(
        history[1].pin.is_empty(),
        "pin should be cleared on reconnect"
    );
    assert!(
        history[1].qr_uri.is_empty(),
        "qr_uri should be cleared on reconnect"
    );
    assert!(rt.snapshot_json().contains("\"sessions\":2"));
    rt.stop_lan();
}

#[derive(Default)]
struct RecordingMicCapturer {
    open: bool,
    aec_ns_enabled: bool,
    muted: Arc<AtomicBool>,
    opens: Arc<Mutex<Vec<(u32, u8, bool)>>>,
}

impl deskmate_mobile_engine::mic_abi::NativeMicCapturer for RecordingMicCapturer {
    fn open_mic(
        &mut self,
        sample_rate_hz: u32,
        channels: u8,
        aec_ns_enabled: bool,
        callback: deskmate_mobile_engine::PcmCallback,
    ) -> bool {
        self.open = true;
        self.aec_ns_enabled = aec_ns_enabled;
        self.opens
            .lock()
            .unwrap()
            .push((sample_rate_hz, channels, aec_ns_enabled));
        // Simulate an immediate PCM callback before the caller calls `set_muted`.
        let pcm = [0x40u8, 0x01u8].repeat(16);
        callback(&pcm, sample_rate_hz, channels);
        true
    }

    fn close_mic(&mut self) {
        self.open = false;
    }

    fn set_muted(&self, muted: bool) {
        self.muted.store(muted, Ordering::Release);
    }

    fn state(&self) -> deskmate_mobile_engine::mic_abi::MicState {
        deskmate_mobile_engine::mic_abi::MicState {
            sample_rate_hz: 48_000,
            channels: 1,
            open: self.open,
            aec_ns_enabled: self.aec_ns_enabled,
            muted: self.muted.load(Ordering::Acquire),
            needs_reopen: false,
            rms_level: 0.0,
        }
    }
}

#[test]
fn native_mic_aec_reopen_preserves_local_mute_and_fail_closed() {
    let opens = Arc::new(Mutex::new(Vec::new()));
    let muted = Arc::new(AtomicBool::new(false));
    let rt = MobileSessionRuntime::new(
        NullDecoder,
        NullAudio,
        RecordingMicCapturer {
            open: false,
            aec_ns_enabled: false,
            muted: Arc::clone(&muted),
            opens: Arc::clone(&opens),
        },
    );

    assert!(rt.start_native_mic(48_000, 1, true, true));
    assert!(rt.is_native_mic_running());
    assert!(rt.is_native_mic_aec_ns_enabled());
    // Fail-closed: callback fired while start_muted=true must not record non-zero RMS.
    assert_eq!(rt.get_native_mic_rms_level(), 0.0);

    // Toggling AEC while running must reopen capturer with new AEC setting and preserve mute.
    assert!(rt.set_native_mic_aec_enabled(false));
    assert!(!rt.is_native_mic_aec_ns_enabled());
    assert!(muted.load(Ordering::Acquire));
    let recorded = opens.lock().unwrap().clone();
    assert_eq!(recorded, vec![(48_000, 1, true), (48_000, 1, false)]);
    rt.stop_native_mic();
}
