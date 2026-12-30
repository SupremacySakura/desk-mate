use std::ffi::{c_char, c_int, c_void, CStr, CString};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use deskmate_mobile_engine::mic_abi::{MicState, NativeMicCapturer};
use deskmate_mobile_engine::{
    apply_update_mirror_prefix, discover_lan_hosts_json, discover_lan_hosts_on_port_json,
    forget_lan_host, get_lan_trusted_hosts_json, pack_trackpad_tuning,
    parse_and_verify_update_manifest_json, parse_lan_pairing_uri_json, probe_lan_host_json,
    verify_update_artifact_file_msg, AudioOutputBackend, ClipboardSendResult,
    DisplayTouchController, EngineTouchSampleC, LanConnectOptions, LanLinkStats,
    LanTransportConnector, LanTransportSession, MobilePerformanceDiagnostics, MobileRuntimeApi,
    MobileSessionRuntime, PcmCallback, ReceivedLanVideoFrame, RuntimeDeviceConfigC,
    SystemMonotonicClock, TransportLanConnector, VideoDecoderBackend, VideoDecoderConfig,
    MOBILE_RUNTIME_ABI_VERSION, POST_PEN_TOUCH_SUPPRESS_NS,
};
use deskmate_protocol::host_session::HostSession;
use deskmate_protocol::io::{ByteIo, IoResult};
use deskmate_protocol::protocol::{
    AudioCodec, AudioFrame, CapabilitySet, ClientPlatform, DisplayResolution, HostCapabilities,
    HostOs, InputKind, MicControlCommand, PenPhase, PixelFormat, TrackpadBackend, VideoEncoder,
    K_INPUT_CAP_CANVAS_NATIVE_TOUCH, K_INPUT_CAP_CLIPBOARD_SYNC, K_INPUT_CAP_COLOR_PROFILE,
    K_INPUT_CAP_HDR10, K_INPUT_CAP_MIC_UPLINK, K_INPUT_CAP_MIRROR_DISPLAY,
    K_INPUT_CAP_STREAM_QUALITY, K_INPUT_CAP_STYLUS_PEN, K_INPUT_CAP_TEXT_INPUT,
    K_INPUT_CAP_TOUCH_BAR,
};
use deskmate_protocol::session::{DeviceSessionConfig, HostSessionConfig, NoopHostBoundary};
use deskmate_transport::input_frames::TouchSample;
use deskmate_transport::performance_diagnostics::RecoveryRequestSource;
use deskmate_transport::update_crypto::{hex_encode, sha256};

#[derive(Default)]
struct SharedDecoderState {
    opened: bool,
    frames: Vec<(Vec<u8>, i64, bool)>,
    closes: usize,
}

#[derive(Clone, Default)]
struct MockVideoDecoder(Arc<Mutex<SharedDecoderState>>);

impl VideoDecoderBackend for MockVideoDecoder {
    unsafe fn open(
        &mut self,
        _config: &VideoDecoderConfig,
        _native_window: *mut c_void,
    ) -> Result<(), String> {
        self.0.lock().unwrap().opened = true;
        Ok(())
    }

    unsafe fn set_surface(&mut self, native_window: *mut c_void) -> Result<(), String> {
        if native_window.is_null() {
            self.close();
        }
        Ok(())
    }

    fn push(&mut self, access_unit: &[u8], pts_us: i64, keyframe: bool) -> bool {
        let mut s = self.0.lock().unwrap();
        s.frames.push((access_unit.to_vec(), pts_us, keyframe));
        true
    }

    fn flush(&mut self) -> Result<(), String> {
        Ok(())
    }

    fn close(&mut self) {
        let mut s = self.0.lock().unwrap();
        s.opened = false;
        s.closes += 1;
    }

    fn consume_keyframe_request(&mut self) -> bool {
        false
    }

    fn is_open(&self) -> bool {
        self.0.lock().unwrap().opened
    }
}

#[derive(Default)]
struct SharedAudioState {
    opened: bool,
    pcm: Vec<u8>,
    sample_rate_hz: u32,
    channels: u8,
}

#[derive(Clone, Default)]
struct MockAudioOutput(Arc<Mutex<SharedAudioState>>);

impl AudioOutputBackend for MockAudioOutput {
    fn open(&mut self, sample_rate_hz: u32, channels: u8) -> bool {
        let mut s = self.0.lock().unwrap();
        s.opened = true;
        s.sample_rate_hz = sample_rate_hz;
        s.channels = channels;
        true
    }

    fn push(&mut self, pcm_data: &[u8]) {
        self.0.lock().unwrap().pcm.extend_from_slice(pcm_data);
    }

    fn reset_buffer(&mut self) {
        self.0.lock().unwrap().pcm.clear();
    }

    fn close(&mut self) {
        self.0.lock().unwrap().opened = false;
    }

    fn is_open(&self) -> bool {
        self.0.lock().unwrap().opened
    }
}

#[derive(Default)]
struct SharedMicState {
    callback: Option<PcmCallback>,
    open: bool,
    muted: bool,
    aec_ns_enabled: bool,
}

#[derive(Clone, Default)]
struct MockMicCapturer(Arc<Mutex<SharedMicState>>);

impl NativeMicCapturer for MockMicCapturer {
    fn open_mic(
        &mut self,
        _sample_rate_hz: u32,
        _channels: u8,
        aec_ns_enabled: bool,
        callback: PcmCallback,
    ) -> bool {
        let mut s = self.0.lock().unwrap();
        s.open = true;
        s.aec_ns_enabled = aec_ns_enabled;
        s.callback = Some(callback);
        true
    }

    fn close_mic(&mut self) {
        let mut s = self.0.lock().unwrap();
        s.open = false;
        s.callback = None;
    }

    fn set_muted(&self, muted: bool) {
        self.0.lock().unwrap().muted = muted;
    }

    fn state(&self) -> MicState {
        let s = self.0.lock().unwrap();
        MicState {
            sample_rate_hz: 48_000,
            channels: 1,
            open: s.open,
            aec_ns_enabled: s.aec_ns_enabled,
            muted: s.muted,
            needs_reopen: false,
            rms_level: 0.0,
        }
    }
}

type TestRuntime = MobileSessionRuntime<MockVideoDecoder, MockAudioOutput, MockMicCapturer>;

fn assert_json_has_keys(json: &str, keys: &[&str]) {
    for key in keys {
        let needle = format!("\"{key}\":");
        assert!(
            json.contains(&needle),
            "expected key `{key}` in JSON:\n{json}"
        );
    }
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
#[test]
fn usb_socketpair_loopback_full_session_and_snapshot_parity() {
    let (host_fd, device_fd) = socket_helpers::make_socketpair();
    let dec_state = Arc::new(Mutex::new(SharedDecoderState::default()));
    let aud_state = Arc::new(Mutex::new(SharedAudioState::default()));
    let mic_state = Arc::new(Mutex::new(SharedMicState::default()));

    let rt = MobileSessionRuntime::new(
        MockVideoDecoder(Arc::clone(&dec_state)),
        MockAudioOutput(Arc::clone(&aud_state)),
        MockMicCapturer(Arc::clone(&mic_state)),
    );

    let clip_received = Arc::new(Mutex::new(Vec::<String>::new()));
    let clip_cb_ref = Arc::clone(&clip_received);
    rt.set_clipboard_callback(Some(Arc::new(move |text: &str| {
        clip_cb_ref.lock().unwrap().push(text.to_owned());
    })));

    // Pre-start configuration.
    rt.set_viewport(1920, 1200);
    rt.set_display_metrics(2800, 1840, 2.0, 120);
    rt.set_preferred_codec("hevc");
    rt.set_preferred_refresh_hz(120);
    rt.set_preferred_resolution(2560, 1600);
    rt.set_touch_enabled(true);
    let tuning = rt.set_display_trackpad_tuning(1.5, 2.0);
    assert_eq!(tuning, pack_trackpad_tuning(1.5, 2.0));
    rt.set_client_hdr_capabilities(true, true, "c2.qti.hevc.decoder");
    rt.set_client_hevc444_support(true);
    rt.note_lifecycle("foreground");
    unsafe { rt.set_surface(0xCAFEusize as *mut c_void) };

    let device_cfg = DeviceSessionConfig {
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
        supports_clipboard_sync: true,
        supports_readiness_feedback: true,
        supports_input_share: true,
        ..DeviceSessionConfig::default()
    };

    rt.start_usb(device_fd, device_cfg).expect("start_usb");
    assert!(rt.is_running());

    // Drive HostSession in background thread.
    let host_stop = Arc::new(AtomicBool::new(false));
    let host_stop_bg = Arc::clone(&host_stop);
    let host_inputs = Arc::new(AtomicUsize::new(0));
    let host_inputs_bg = Arc::clone(&host_inputs);
    let host_texts = Arc::new(Mutex::new(Vec::<String>::new()));
    let host_texts_bg = Arc::clone(&host_texts);
    let host_clips = Arc::new(Mutex::new(Vec::<String>::new()));
    let host_clips_bg = Arc::clone(&host_clips);

    let host_thread = thread::spawn(move || {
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
                | K_INPUT_CAP_STYLUS_PEN
                | K_INPUT_CAP_CANVAS_NATIVE_TOUCH
                | K_INPUT_CAP_COLOR_PROFILE
                | K_INPUT_CAP_HDR10
                | K_INPUT_CAP_CLIPBOARD_SYNC
                | K_INPUT_CAP_TEXT_INPUT
                | K_INPUT_CAP_MIC_UPLINK
                | K_INPUT_CAP_TOUCH_BAR,
        };
        let mut host = HostSession::new(
            socket_helpers::NonBlockingFdIo(host_fd),
            SystemMonotonicClock::new(),
            HostSessionConfig {
                capabilities: caps,
                host_capabilities: host_caps,
                video_stream_id: 0x0A0B_0C0D,
                ..HostSessionConfig::default()
            },
            NoopHostBoundary,
        );
        host.start();
        let mut sent_media = false;
        let deadline = Instant::now() + Duration::from_secs(3);
        while !host_stop_bg.load(Ordering::Acquire) && Instant::now() < deadline {
            host.pump();
            let evs = host.take_input_events();
            if !evs.is_empty() {
                host_inputs_bg.fetch_add(evs.len(), Ordering::Relaxed);
            }
            for txt in host.take_text_input_messages() {
                host_texts_bg.lock().unwrap().push(txt.text);
            }
            for clip in host.take_clipboard_texts() {
                host_clips_bg.lock().unwrap().push(clip.text);
            }
            if !sent_media && host.state() == deskmate_protocol::session::SessionState::Streaming {
                sent_media = true;
                let _ = host.send_video_frame(&[0, 0, 0, 1, 0x65, 0x88, 0x84], 1_000, true);
                let _ = host.send_video_frame(&[0, 0, 0, 1, 0x41, 0x9A, 0x01], 17_667, false);
                let pcm = vec![0x11u8; 960];
                let _ = host.send_audio_frame(
                    &AudioFrame {
                        codec: AudioCodec::PcmS16Le,
                        channels: 2,
                        flags: 0,
                        sample_rate_hz: 48_000,
                        data: pcm,
                    },
                    2_000,
                );
                let _ = host.send_clipboard_text("hello from host");
            }
            thread::sleep(Duration::from_millis(2));
        }
        host.stop();
        socket_helpers::close_fd(host_fd);
    });

    // Wait for streaming + media + inbound clipboard.
    let deadline = Instant::now() + Duration::from_secs(3);
    let mut streaming = false;
    while Instant::now() < deadline {
        let snap = rt.snapshot_json();
        if snap.contains("\"state\":\"streaming\"") && !dec_state.lock().unwrap().frames.is_empty()
        {
            streaming = true;
            break;
        }
        thread::sleep(Duration::from_millis(5));
    }
    assert!(
        streaming,
        "runtime did not reach streaming with video frames: frames={}, snap={}",
        dec_state.lock().unwrap().frames.len(),
        rt.snapshot_json()
    );

    // Verify video & audio received.
    {
        let ds = dec_state.lock().unwrap();
        assert!(ds.frames.len() >= 2, "expected >= 2 video frames");
        assert!(ds.frames[0].2, "first frame must be keyframe");
        assert_eq!(ds.frames[0].1, 1_000);
    }
    {
        let deadline_audio = Instant::now() + Duration::from_secs(1);
        while Instant::now() < deadline_audio && aud_state.lock().unwrap().pcm.is_empty() {
            thread::sleep(Duration::from_millis(5));
        }
        let aus = aud_state.lock().unwrap();
        assert_eq!(aus.sample_rate_hz, 48_000);
        assert_eq!(aus.channels, 2);
        assert_eq!(aus.pcm.len(), 960);
    }

    // P0-02 regression: redundant `stop_lan()` while USB is streaming (e.g. HarmonyOS
    // USB-connected callback calling `stopLan()`) must be strictly idempotent and must
    // NOT bump `session_epoch` or drop subsequent USB input/text/clipboard commands.
    rt.stop_lan();

    // Exercise input, pen, text, touch, TouchBar, clipboard, prefs, mic.
    assert!(rt.send_input(InputKind::Key as u8, 0, 0, 0.0, 0.0, 0.0, 0.0, 0x04));
    assert!(rt.send_pen_input(PenPhase::Down as u8, 0, 0.25, 0.5, 0.7, 1.0, -1.0, 0.0));
    assert!(rt.send_pen_input(PenPhase::Up as u8, 0, 0.25, 0.5, 0.0, 0.0, 0.0, 0.0));
    assert!(rt.send_text_input("你好DeskMate"));
    assert!(rt.touchbar_subscribe(0x0F, 0, 30, 16));
    assert!(rt.touchbar_action(1, 0, "play_pause"));
    assert_eq!(
        rt.send_clipboard_text("hello from device"),
        ClipboardSendResult::Queued
    );
    assert!(rt.set_work_mode(2));
    assert!(rt.set_stream_quality(1, 45));
    assert!(rt.set_color_profile(1));
    assert!(rt.set_dynamic_range_mode(0));
    assert!(rt.set_mic_capture_gate(false, 0, 0));
    assert!(rt.request_mic_hot_standby(true));
    assert!(rt.set_mic_muted(false));
    assert!(rt.send_uplink_mic_pcm(&[1u8; 320], 48_000, 1, 0));

    // Native mic start, inject PCM via callback, check RMS, stop before
    // enqueuing async stop commands (StatusReport(0) / permission denied).
    assert!(rt.start_native_mic(48_000, 1, true, false));
    assert!(rt.is_native_mic_running());
    assert!(rt.is_native_mic_aec_ns_enabled());
    {
        let cb = mic_state.lock().unwrap().callback.clone().unwrap();
        let mut loud = Vec::with_capacity(640);
        for _ in 0..320 {
            loud.extend_from_slice(&16_000i16.to_le_bytes());
        }
        cb(&loud, 48_000, 1);
    }
    assert!(rt.get_native_mic_rms_level() > 0.1);
    rt.set_native_mic_local_muted(true);
    assert_eq!(rt.get_native_mic_rms_level(), 0.0);
    assert!(rt.set_native_mic_aec_enabled(false));
    assert!(!rt.is_native_mic_aec_ns_enabled());
    rt.stop_native_mic();
    assert!(!rt.is_native_mic_running());

    assert!(rt.send_mic_control(MicControlCommand::StatusReport as u8, 0, 48_000, 1));
    rt.report_mic_permission_denied();

    // Wait for host to receive input/text/clipboard.
    let deadline_rt = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline_rt {
        let got_text = !host_texts.lock().unwrap().is_empty();
        let got_clip = !host_clips.lock().unwrap().is_empty();
        let got_in = host_inputs.load(Ordering::Relaxed) > 0;
        let got_dev_clip = !clip_received.lock().unwrap().is_empty();
        if got_text && got_clip && got_in && got_dev_clip {
            break;
        }
        thread::sleep(Duration::from_millis(5));
    }
    assert!(host_inputs.load(Ordering::Relaxed) > 0);
    assert_eq!(host_texts.lock().unwrap()[0], "你好DeskMate");
    assert_eq!(host_clips.lock().unwrap()[0], "hello from device");
    assert_eq!(clip_received.lock().unwrap()[0], "hello from host");
    assert_eq!(rt.take_clipboard_text(), "hello from host");
    assert_eq!(rt.take_clipboard_text(), "");

    // Verify full Android + HarmonyOS snapshot JSON parity!
    let json = rt.snapshot_json();
    let required_keys = [
        // Common + Android UiModels.java
        "session",
        "state",
        "failure",
        "profile",
        "codec",
        "resolution",
        "preferredCodec",
        "preferredRefreshHz",
        "preferredRefreshLabel",
        "preferredResolution",
        "displayResolution",
        "displayRefreshHz",
        "surface",
        "surface_generation",
        "error",
        "frames",
        "framesReceived",
        "framesDropped",
        "decoderRendered",
        "decoderKeyframesRendered",
        "decoderSubmitted",
        "decoderDropped",
        "decoderErrors",
        "decoderPushMaxGapMs",
        "decoderOutMinGapMs",
        "decoderOutAvgGapMs",
        "decoderOutMaxGapMs",
        "decoderFrames5s",
        "decoderPushJitter2x",
        "decoderPushJitter3x",
        "decoderOutJitter2x",
        "decoderOutJitter3x",
        "decoderWinPushJitter2x",
        "decoderWinPushJitter3x",
        "decoderWinOutJitter2x",
        "decoderWinOutJitter3x",
        "decoderRecoveries",
        "decodeAvgMs",
        "linkRttMs",
        "decoderOpens",
        "inputSent",
        "input",
        "inputRejected",
        "rxBytes",
        "rx",
        "txBytes",
        "tx",
        "workMode",
        "workModeRejectionCount",
        "workModeAckRevision",
        "streamQualityPreset",
        "maxBitrateMbps",
        "colorProfileMode",
        "activeColorProfile",
        "clientSupportsHevcMain10",
        "clientSupportsHdr10Display",
        "clientSupportsHevc444",
        "dynamicRangeMode",
        "activeDynamicRange",
        "activePixelFormat",
        "hdrFallback8Bit",
        "runtimeMain10Fallback",
        "hostSupportsMirrorDisplay",
        "hostSupportsStreamQuality",
        "hostSupportsStylusPen",
        "hostSupportsCanvasNativeTouch",
        "hostSupportsColorProfile",
        "hostSupportsHdr10",
        "hostSupportsClipboardSync",
        "hostSupportsTextInput",
        "hostSupportsMicUplink",
        "micRequested",
        "micRemoteMuted",
        "micDriverUnavailable",
        "micHostAck",
        "micHotStandby",
        "micMuted",
        "micControlSeq",
        "micSessionGen",
        "micRequestGen",
        "micRmsLevel",
        "tabletTargetWidth",
        "tabletTargetHeight",
        "hostOs",
        "trackpadBackend",
        "inputCapabilities",
        "audioActive",
        "audioFillMs",
        "audioTargetMs",
        "audioRatePpm",
        "audioUnderruns",
        "audioTrims",
        "audioMode",
        "transport",
        "lanIsUsbIp",
        "lanIp",
        "lanHostName",
        "lanFingerprint",
        "lanRttMs",
        "lanLossPct",
        "lanFecRecovered",
        "lanUnrecoverable",
        "lanBitrateKbps",
        "lanError",
        "streamId",
        "sessionGeneration",
        "clientReceiveFrames",
        "clientReceiveWindowFrames",
        "clientReceiveWindowElapsedNs",
        "clientReceiveWindowFps",
        "clientReceiveEpoch",
        "clientReceiveRollbackCount",
        "clientReceiveRollbackDetected",
        "clientSubmitFrames",
        "clientSubmitWindowFrames",
        "clientSubmitWindowElapsedNs",
        "clientSubmitWindowFps",
        "clientSubmitEpoch",
        "clientSubmitRollbackCount",
        "clientSubmitRollbackDetected",
        "clientRenderFrames",
        "clientRenderWindowFrames",
        "clientRenderWindowElapsedNs",
        "clientRenderWindowFps",
        "clientRenderEpoch",
        "clientRenderRollbackCount",
        "clientRenderRollbackDetected",
        "keyframeCount",
        "keyframeWindow",
        "keyframeEpoch",
        "keyframeRollbackCount",
        "keyframeRollbackDetected",
        "mftCongestion",
        "mftCongestionWindow",
        "idrReject",
        "idrRejectWindow",
        "idrRejectEpoch",
        "idrRejectRollbackCount",
        "idrRejectRollbackDetected",
        "unrecoverable",
        "unrecoverableWindow",
        "unrecoverableEpoch",
        "unrecoverableRollbackCount",
        "unrecoverableRollbackDetected",
        "udpBytesReceived",
        "udpDataBytesReceived",
        "udpFecBytesReceived",
        "udpBytesWindow",
        "udpDataBytesWindow",
        "udpFecBytesWindow",
        "tcpBytesReceived",
        "tcpBytesSent",
        "tcpBytesWindow",
        "tcpFallbackFrames",
        "tcpFallbackFramesWindow",
        "tcpVideoFrames",
        "tcpVideoFramesWindow",
        "measuredBitrateKbps",
        "targetBitrateKbps",
        "targetBitrateSource",
        "recoveryRequests",
        "recoveryPeerRequests",
        "recoveryCongestionRequests",
        "recoveryClientRequests",
        "recoveryCompleted",
        "recoverySuperseded",
        "recoveryPending",
        "recoveryLastWaitNs",
        "recoveryMaxWaitNs",
        "recoveryEpoch",
        "recoveryLastSource",
        "idrCooldownRejects",
        "lastDisconnectValid",
        "lastDisconnectReason",
        "lastDisconnectGeneration",
        "lastDisconnectLinkId",
        "lastDisconnectAtUnixMs",
        "reconnectAttempts",
        "reconnectCompleted",
        "reconnectLastDurationMs",
        "reconnectMaxDurationMs",
        "reconnectLastSource",
        // HarmonyOS UiModels.ets extra flat + nested performance object
        "lifecycle",
        "decoderWaitingKeyframeDrops",
        "decoderWaitingForKeyframe",
        "decoderDeferredIdrPending",
        "decoderPushAvgGapMs",
        "decoderQueueWaitAvgMs",
        "decoderQueueWaitMaxMs",
        "decoderQueueDepthMax",
        "decoderWinPushMaxGapMs",
        "decoderWinOutMinGapMs",
        "decoderWinOutAvgGapMs",
        "decoderWinOutMaxGapMs",
        "decoderWinFrames",
        "sessions",
        "workerExits",
        "micActive",
        "micAecNsEnabled",
        "micRms",
        "consecutiveRenderStalls",
        "performance",
        "clientReceive",
        "clientSubmit",
        "clientRender",
        "kf",
        "mftCong",
        "idrReject",
        "unrec",
        "udpDatagramsReceived",
        "udpDatagramsAccepted",
        "configuredMaxBitrateKbps",
        "measuredRxBitrateKbps",
        "recovery",
        "lastDisconnect",
        "reconnect",
        "mftCongApplicable",
        "decoderQueueOverflow",
        "decoderKeyframeSuperseded",
        "decoderIdrWaitRejects",
        "decoderJitter",
    ];
    assert_json_has_keys(&json, &required_keys);
    assert!(json.contains("\"hostOs\":\"macos\""));
    assert!(json.contains("\"hostSupportsStylusPen\":true"));
    assert!(json.contains("\"hostSupportsClipboardSync\":true"));

    let tb_json = rt.touchbar_state_json();
    assert_json_has_keys(&tb_json, &["version", "supported", "grantedMask"]);

    // Verify clean prompt shutdown in <200ms without deadlock.
    let stop_start = Instant::now();
    rt.request_stop();
    rt.stop();
    let stop_elapsed = stop_start.elapsed();
    assert!(
        stop_elapsed < Duration::from_millis(200),
        "stop took too long: {stop_elapsed:?}"
    );
    assert!(!rt.is_running());

    host_stop.store(true, Ordering::Release);
    host_thread.join().expect("host thread join");
    socket_helpers::close_fd(device_fd);
}

#[test]
fn touch_controller_gating_pen_suppression_and_trackpad_tuning() {
    let packed = pack_trackpad_tuning(10.0, 0.05);
    assert_eq!(packed, (4000u32 << 16) | 250u32);

    let mut tc = DisplayTouchController::new();
    tc.set_viewport(1920, 1200);
    tc.set_display_trackpad_tuning(1.5, 2.0);
    assert!(tc.set_touch_enabled(true, 1_000).is_empty());

    let two = [
        TouchSample {
            pointer_id: 1,
            x: 100.0,
            y: 200.0,
            pressed: true,
        },
        TouchSample {
            pointer_id: 2,
            x: 300.0,
            y: 400.0,
            pressed: true,
        },
    ];
    let evs = tc.process_touch_frame(&two, false, true, 1_000_000);
    assert_eq!(evs.len(), 2);
    assert_eq!(evs[0].keycode, pack_trackpad_tuning(1.5, 2.0));

    // Gesture gate releases active contacts.
    let released = tc.set_display_gesture_gate(true, 2_000);
    assert_eq!(released.len(), 2);
    assert_eq!(released[0].kind, InputKind::TouchCancel);
    tc.set_display_gesture_gate(false, 3_000);

    // 3-finger suppression.
    tc.set_display_multi_finger_config(false, true, 4_000);
    let three = [
        two[0],
        two[1],
        TouchSample {
            pointer_id: 3,
            x: 500.0,
            y: 600.0,
            pressed: true,
        },
    ];
    assert!(tc
        .process_touch_frame(&three, false, false, 5_000_000)
        .is_empty());
    // Clear suppressed state with 0 active contacts.
    let _ = tc.process_touch_frame(&[], false, false, 6_000_000);

    // Pen tip-down suppresses single and multi touch; post-pen window blocks single palm only.
    tc.note_pen_activity(PenPhase::Down, 10_000_000);
    assert!(tc
        .process_touch_frame(&two, false, false, 11_000_000)
        .is_empty());
    tc.note_pen_activity(PenPhase::Up, 20_000_000);
    let one = [two[0]];
    assert!(tc
        .process_touch_frame(
            &one,
            false,
            false,
            20_000_000 + POST_PEN_TOUCH_SUPPRESS_NS / 2
        )
        .is_empty());
    assert_eq!(
        tc.process_touch_frame(
            &two,
            false,
            false,
            20_000_000 + POST_PEN_TOUCH_SUPPRESS_NS / 2
        )
        .len(),
        2
    );
    let _ = tc.touch_single_check();
}

trait TouchSingleExt {
    fn touch_single_check(&mut self) -> usize;
}

impl TouchSingleExt for DisplayTouchController {
    fn touch_single_check(&mut self) -> usize {
        self.process_touch_single(3, 0, 0.0, 0.0, 999_000_000_000)
            .len()
    }
}

struct MockLanSession {
    interrupted: Arc<AtomicBool>,
    sent_media: bool,
}

impl LanTransportSession for MockLanSession {
    fn pump(&mut self) -> bool {
        !self.interrupted.load(Ordering::Acquire)
    }

    fn interrupt(&self) {
        self.interrupted.store(true, Ordering::Release);
    }

    fn stats(&self) -> LanLinkStats {
        LanLinkStats {
            is_usb_ip: false,
            ip: "192.168.1.42".to_owned(),
            host_name: "DeskMac".to_owned(),
            fingerprint: "deadbeef".to_owned(),
            rtt_ms: 4.5,
            loss_pct: 0.1,
            fec_recovered: 3,
            unrecoverable: 0,
            bitrate_kbps: 24_000,
            udp_active: true,
            udp_bytes_received: 500_000,
            udp_data_bytes_received: 450_000,
            udp_fec_bytes_received: 50_000,
            udp_datagrams_received: 400,
            udp_datagrams_accepted: 398,
            tcp_bytes_received: 12_000,
            tcp_bytes_sent: 4_000,
            tcp_video_bytes_received: 8_000,
            tcp_fallback_frames: 1,
            tcp_video_frames: 2,
            error: String::new(),
        }
    }

    fn take_video_frames(&mut self) -> Vec<ReceivedLanVideoFrame> {
        if self.sent_media {
            return Vec::new();
        }
        self.sent_media = true;
        vec![ReceivedLanVideoFrame {
            video_stream_id: 7,
            pts_us: 55_000,
            keyframe: true,
            payload: vec![0, 0, 0, 1, 0x65],
        }]
    }

    fn take_audio_frames(&mut self) -> Vec<AudioFrame> {
        vec![]
    }

    fn take_clipboard_texts(&mut self) -> Vec<String> {
        if self.sent_media {
            return Vec::new();
        }
        vec!["lan clip".to_owned()]
    }
}

struct MockLanConnector;

impl LanTransportConnector for MockLanConnector {
    fn connect(
        &self,
        _options: &LanConnectOptions,
        _cancel: &AtomicBool,
        _media: deskmate_mobile_engine::LanRuntimeMedia,
    ) -> Result<Box<dyn LanTransportSession>, String> {
        Ok(Box::new(MockLanSession {
            interrupted: Arc::new(AtomicBool::new(false)),
            sent_media: false,
        }))
    }
}

#[test]
fn pluggable_lan_connector_lifecycle_and_stats() {
    let dec_state = Arc::new(Mutex::new(SharedDecoderState::default()));
    let rt = MobileSessionRuntime::new(
        MockVideoDecoder(Arc::clone(&dec_state)),
        MockAudioOutput::default(),
        MockMicCapturer::default(),
    );
    rt.set_lan_connector(Some(Arc::new(MockLanConnector)));
    rt.start_lan(LanConnectOptions {
        host_ip: "192.168.1.42".to_owned(),
        ..LanConnectOptions::default()
    })
    .expect("start_lan");
    assert!(rt.is_lan_running());

    let deadline = Instant::now() + Duration::from_secs(1);
    while Instant::now() < deadline && dec_state.lock().unwrap().frames.is_empty() {
        thread::sleep(Duration::from_millis(5));
    }
    assert_eq!(dec_state.lock().unwrap().frames.len(), 1);
    let snap = rt.snapshot_json();
    assert!(snap.contains("\"lanIp\":\"192.168.1.42\""));
    assert!(snap.contains("\"udpBytesReceived\":500000"));
    assert!(snap.contains("\"udpDatagramsAccepted\":398"));

    let t0 = Instant::now();
    rt.stop_lan();
    assert!(t0.elapsed() < Duration::from_millis(200));
    assert!(!rt.is_lan_running());
}

#[test]
fn runtime_diagnostics_window_recovery_disconnect_reconnect() {
    let mut diag = MobilePerformanceDiagnostics::new(5_000_000_000);
    diag.observe_generation(2, 1_000_000_000);
    diag.observe_stream(9, 1_000_000_000);
    diag.observe_receive(10, 1_100_000_000);
    diag.observe_submit(10, 1_100_000_000);
    diag.observe_render(9, 1_100_000_000);
    diag.observe_recovery_request(RecoveryRequestSource::RenderStall, 42, 1_200_000_000);
    diag.observe_recovery_completion(42, 1_350_000_000);
    diag.note_disconnect("peer_closed", 2, 1, 1700000000000);
    diag.note_reconnect_attempt("manual", 1_400_000_000);
    diag.note_reconnect_completed(1_650_000_000);
    let json = diag.to_performance_json(2_000_000_000);
    assert_json_has_keys(
        &json,
        &[
            "streamId",
            "generation",
            "clientReceive",
            "clientSubmit",
            "clientRender",
            "recovery",
            "lastDisconnect",
            "reconnect",
            "decoderJitter",
        ],
    );
    assert!(json.contains("\"lastSource\":\"render_stall\""));
    assert!(json.contains("\"lastDurationMs\":250"));
}

#[test]
fn stateless_update_manifest_artifact_mirror_and_pairing_uri() {
    let mirrored = apply_update_mirror_prefix(
        "https://github.com/SupremacySakura/desk-mate/releases/download/v1.0.0/app.apk",
        "https://mirror.example.com",
    );
    assert_eq!(
        mirrored,
        "https://mirror.example.com/https://github.com/SupremacySakura/desk-mate/releases/download/v1.0.0/app.apk"
    );
    assert_eq!(
        apply_update_mirror_prefix("https://example.com/a.apk", "https://mirror.example.com"),
        "https://example.com/a.apk"
    );

    let uri = "deskmate://pair?v=2&ip=192.168.10.5&port=19820&fp=0123456789abcdef&tok=00112233445566778899aabbccddeeff&name=MyMac";
    let parsed = parse_lan_pairing_uri_json(uri);
    assert_json_has_keys(
        &parsed,
        &[
            "valid",
            "version",
            "ip",
            "hostIp",
            "port",
            "tcpPort",
            "fingerprint",
            "token",
            "name",
        ],
    );
    assert!(parsed.contains("\"valid\":true"));
    assert!(parse_lan_pairing_uri_json("invalid").contains("\"valid\":false"));

    assert!(parse_and_verify_update_manifest_json("", "1.0.0", "android").contains("\"ok\":false"));
    assert!(
        parse_and_verify_update_manifest_json("{bad", "1.0.0", "android").contains("\"ok\":false")
    );

    let tmp_path = std::env::temp_dir().join(format!("dm_art_test_{}.bin", std::process::id()));
    let payload = b"deskmate-artifact-payload";
    std::fs::write(&tmp_path, payload).unwrap();
    let real_sha = hex_encode(&sha256(payload));
    let bad_sig = "00".repeat(64);
    let err = verify_update_artifact_file_msg(
        tmp_path.to_str().unwrap(),
        "1.0.0",
        "android",
        &real_sha,
        payload.len() as i64,
        &bad_sig,
    );
    let _ = std::fs::remove_file(&tmp_path);
    assert!(
        err.contains("Ed25519"),
        "expected signature error after SHA-256 matched, got: {err}"
    );
}

#[test]
fn runtime_abi_table_and_null_safety() {
    let api = MobileRuntimeApi::for_runtime::<TestRuntime>();
    assert_eq!(api.abi_version, MOBILE_RUNTIME_ABI_VERSION);
    assert_eq!(
        api.struct_size as usize,
        std::mem::size_of::<MobileRuntimeApi>()
    );

    let rt = TestRuntime::new(
        MockVideoDecoder::default(),
        MockAudioOutput::default(),
        MockMicCapturer::default(),
    );
    let handle = MobileRuntimeApi::box_runtime(rt);
    let mut buf = [0u8; 8192];

    unsafe {
        assert!(!(api.is_running)(handle));
        assert!(!(api.is_lan_running)(std::ptr::null()));
        assert!(!(api.start_usb)(
            handle,
            -1,
            &RuntimeDeviceConfigC::default()
        ));
        (api.set_viewport)(handle, 1280, 720);
        (api.set_display_metrics)(handle, 1280, 720, 2.0, 60);
        let codec = CString::new("hevc").unwrap();
        (api.set_preferred_codec)(handle, codec.as_ptr());
        (api.set_preferred_refresh_hz)(handle, 90);
        (api.set_preferred_resolution)(handle, 1280, 720);
        (api.set_touch_enabled)(handle, true);
        (api.set_audio_playback_enabled)(handle, true);
        assert!((api.set_display_trackpad_tuning)(handle, 1.2, 1.5) > 0);
        (api.set_display_gesture_gate)(handle, false);
        (api.set_display_multi_finger_config)(handle, true, true);
        assert!((api.set_work_mode)(handle, 1));
        assert!((api.set_stream_quality)(handle, 0, 20));
        assert!((api.set_color_profile)(handle, 0));
        assert!((api.set_dynamic_range_mode)(handle, 0));
        (api.set_client_hdr_capabilities)(handle, false, false, std::ptr::null());
        (api.set_client_hevc444_support)(handle, false);
        let lc = CString::new("resume").unwrap();
        (api.note_lifecycle)(handle, lc.as_ptr());
        let sample = EngineTouchSampleC {
            pointer_id: 0,
            x: 100.0,
            y: 100.0,
            pressed: true,
        };
        assert_eq!((api.touch_frame)(handle, &sample, 1, false, false), 1);
        assert_eq!((api.touch_single)(handle, 3, 0, 0.0, 0.0), 1);
        let len = (api.snapshot_json)(handle, buf.as_mut_ptr().cast::<c_char>(), buf.len());
        assert!(len > 50);
        let s = CStr::from_ptr(buf.as_ptr().cast::<c_char>())
            .to_str()
            .unwrap();
        assert!(s.contains("\"performance\":"));

        let url =
            CString::new("https://github.com/SupremacySakura/desk-mate/releases/download/v1/a.apk")
                .unwrap();
        let mir = CString::new("https://m.example.com").unwrap();
        let mlen = (api.apply_update_mirror_prefix)(
            url.as_ptr(),
            mir.as_ptr(),
            buf.as_mut_ptr().cast::<c_char>(),
            buf.len(),
        );
        assert!(mlen > 0);
        let bad_uri = CString::new("not-a-uri").unwrap();
        let plen = (api.parse_lan_pairing_uri)(
            bad_uri.as_ptr(),
            buf.as_mut_ptr().cast::<c_char>(),
            buf.len(),
        );
        assert!(plen > 0);
        // LAN stateless C-ABI helpers handle nulls and public-IP rejection safely.
        let dlen = (api.discover_lan_hosts_json)(
            150,
            std::ptr::null(),
            false,
            buf.as_mut_ptr().cast::<c_char>(),
            buf.len(),
        );
        assert!(dlen >= 2);
        let pub_ip = CString::new("8.8.8.8").unwrap();
        let prlen = (api.probe_lan_host_json)(
            pub_ip.as_ptr(),
            19820,
            150,
            false,
            buf.as_mut_ptr().cast::<c_char>(),
            buf.len(),
        );
        assert_eq!(prlen, 2);
        assert_eq!(
            CStr::from_ptr(buf.as_ptr().cast::<c_char>())
                .to_str()
                .unwrap(),
            "[]"
        );
        let tlen = (api.get_lan_trusted_hosts_json)(
            std::ptr::null(),
            buf.as_mut_ptr().cast::<c_char>(),
            buf.len(),
        );
        assert_eq!(tlen, 2);
        assert!(!(api.forget_lan_host)(std::ptr::null(), std::ptr::null()));
        (api.destroy)(handle);
        (api.destroy)(std::ptr::null_mut());
    }
}

#[test]
fn real_loopback_lan_e2e_discover_probe_pair_stream_trust_and_fast_stop() {
    use deskmate_transport::lan_host_service::{LanHostConfig, LanHostService};
    use deskmate_transport::lan_socket::fill_os_random;

    let mut rnd = [0u8; 6];
    fill_os_random(&mut rnd).unwrap();
    let tag: String = rnd.iter().map(|b| format!("{b:02x}")).collect();
    let host_store = std::env::temp_dir().join(format!("dm_rt_lan_host_{tag}.json"));
    let client_store = std::env::temp_dir().join(format!("dm_rt_lan_client_{tag}.json"));
    let client_store_str = client_store.to_string_lossy().into_owned();

    let cfg = LanHostConfig {
        host_name: "LoopbackHost".to_owned(),
        host_os: "macos".to_owned(),
        tcp_port: 0,
        udp_port: 0,
        discovery_port: 0,
        identity_store_path: host_store.to_string_lossy().into_owned(),
        allow_loopback: true,
        bind_ip: "127.0.0.1".to_owned(),
        pbkdf2_iterations: 100,
        spawn_discovery_thread: true,
        ..Default::default()
    };
    let mut host = LanHostService::new(cfg);
    host.start().expect("start LanHostService");
    let status = host.status();
    let tcp_port = status.tcp_port;
    let discovery_port = status.discovery_port;
    let host_fp = status.host_fingerprint.clone();
    let qr_uri = status.pairing_qr_uri.clone();

    // 1. Discover & probe helpers emit exact Android/HarmonyOS JSON schemas.
    let disc_json =
        discover_lan_hosts_on_port_json(300, discovery_port, true, Some("127.0.0.1"), &[]);
    assert_json_has_keys(
        &disc_json,
        &[
            "ip",
            "tcpPort",
            "hostName",
            "osTag",
            "fingerprint",
            "lastSeenMs",
            "isUsbIp",
            "usbIps",
        ],
    );
    assert!(
        disc_json.contains("\"hostName\":\"LoopbackHost\""),
        "{disc_json}"
    );
    assert!(
        disc_json.contains(&format!("\"fingerprint\":\"{host_fp}\"")),
        "{disc_json}"
    );
    assert_eq!(probe_lan_host_json("8.8.8.8", tcp_port, 150, false), "[]");
    let probed_json = probe_lan_host_json("127.0.0.1", tcp_port, 500, true);
    assert_json_has_keys(
        &probed_json,
        &[
            "ip",
            "tcpPort",
            "hostName",
            "osTag",
            "fingerprint",
            "lastSeenMs",
            "isUsbIp",
            "usbIps",
        ],
    );
    assert!(
        probed_json.contains("\"ip\":\"127.0.0.1\""),
        "{probed_json}"
    );
    assert!(
        probed_json.contains(&format!("\"tcpPort\":{tcp_port}")),
        "{probed_json}"
    );
    // Ensure default-port discover helper also executes cleanly.
    let _ = discover_lan_hosts_json(150, &[], false);

    // 2. Drive host accept + encrypted HostSession + 0x1B ACK + media on background thread.
    let host_stop = Arc::new(AtomicBool::new(false));
    let host_stop_bg = Arc::clone(&host_stop);
    let host_saw_ack = Arc::new(AtomicBool::new(false));
    let host_saw_ack_bg = Arc::clone(&host_saw_ack);
    let host_thread = thread::spawn(move || {
        let mut active_session: Option<(
            HostSession<_, SystemMonotonicClock, NoopHostBoundary>,
            _,
        )> = None;
        let clock = SystemMonotonicClock::new();
        let mut sent_media = false;
        let deadline = Instant::now() + Duration::from_secs(5);
        while !host_stop_bg.load(Ordering::Acquire) && Instant::now() < deadline {
            host.pump();
            for peer in host.take_accepted_peers() {
                let (host_io, udp_sender, _, _, _, _) = peer.into_parts();
                let caps = CapabilitySet {
                    encoders: vec![VideoEncoder::H264],
                    pixel_formats: vec![PixelFormat::Nv12],
                    resolutions: vec![DisplayResolution {
                        width: 1920,
                        height: 1200,
                        refresh_hz: 60,
                    }],
                };
                let mut hs = HostSession::new(
                    host_io,
                    clock.clone(),
                    HostSessionConfig {
                        capabilities: caps,
                        video_stream_id: 42,
                        host_capabilities: HostCapabilities {
                            input_capabilities: K_INPUT_CAP_CLIPBOARD_SYNC,
                            ..HostCapabilities::default()
                        },
                        ..HostSessionConfig::default()
                    },
                    NoopHostBoundary,
                );
                hs.start();
                active_session = Some((hs, udp_sender));
            }
            if let Some((ref mut hs, ref udp_sender)) = active_session {
                hs.pump();
                for cfg_req in hs.take_lan_video_config_messages() {
                    let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns_val());
                    let _ = hs.send_lan_video_config(&ack);
                    host_saw_ack_bg.store(true, Ordering::Release);
                }
                let _ = udp_sender.pump_bind_packets(clock.now_ns_val());
                if hs.state() == deskmate_protocol::session::SessionState::Streaming && !sent_media
                {
                    sent_media = true;
                    let _ = hs.send_video_frame(&[0, 0, 0, 1, 0x65, 0x88, 0x84], 12_345, true);
                    let _ = hs.send_clipboard_text("hello over lan");
                }
            }
            thread::sleep(Duration::from_millis(2));
        }
        if let Some((mut hs, udp_sender)) = active_session {
            hs.stop();
            udp_sender.stop();
        }
        host.stop();
    });

    // 3. Connect MobileSessionRuntime with real TransportLanConnector (loopback enabled for test).
    let dec_state = Arc::new(Mutex::new(SharedDecoderState::default()));
    let rt = MobileSessionRuntime::new(
        MockVideoDecoder(Arc::clone(&dec_state)),
        MockAudioOutput::default(),
        MockMicCapturer::default(),
    );
    rt.set_lan_connector(Some(Arc::new(TransportLanConnector::with_allow_loopback(
        true,
    ))));
    rt.start_lan(LanConnectOptions {
        qr_uri,
        trust_store_path: client_store_str.clone(),
        device_name: "TestTablet".to_owned(),
        prefer_udp_video: true,
        ..LanConnectOptions::default()
    })
    .expect("start_lan with real TransportLanConnector");

    let deadline = Instant::now() + Duration::from_secs(3);
    let mut reached_streaming = false;
    while Instant::now() < deadline {
        let snap = rt.snapshot_json();
        if snap.contains("\"state\":\"streaming\"")
            && snap.contains("\"transport\":\"lan_udp_fec\"")
            && !dec_state.lock().unwrap().frames.is_empty()
        {
            reached_streaming = true;
            break;
        }
        thread::sleep(Duration::from_millis(10));
    }
    let snap = rt.snapshot_json();
    assert!(
        reached_streaming,
        "LAN runtime did not reach streaming with lan_udp_fec and video frame: frames={}, snap={snap}",
        dec_state.lock().unwrap().frames.len()
    );
    assert!(
        host_saw_ack.load(Ordering::Acquire),
        "host did not receive/ACK LAN video config for UDP FEC"
    );
    assert!(snap.contains("\"lanIp\":\"127.0.0.1\""), "{snap}");
    assert!(snap.contains("\"lanHostName\":\"LoopbackHost\""), "{snap}");
    assert!(
        snap.contains(&format!("\"lanFingerprint\":\"{host_fp}\"")),
        "{snap}"
    );
    assert_eq!(rt.take_clipboard_text(), "hello over lan");

    // 4. Verify trust store persistence & forget (case-insensitive).
    let trusted_json = get_lan_trusted_hosts_json(&client_store_str);
    assert_json_has_keys(&trusted_json, &["fingerprint", "name", "lastSeenMs"]);
    assert!(
        trusted_json.contains(&format!("\"fingerprint\":\"{host_fp}\"")),
        "{trusted_json}"
    );
    assert!(
        trusted_json.contains("\"name\":\"LoopbackHost\""),
        "{trusted_json}"
    );
    assert!(forget_lan_host(
        &client_store_str,
        &host_fp.to_ascii_uppercase()
    ));
    assert_eq!(get_lan_trusted_hosts_json(&client_store_str), "[]");
    assert!(!forget_lan_host(&client_store_str, &host_fp));

    // 5. Verify clean stop_lan() completes in <500ms.
    let stop_start = Instant::now();
    rt.stop_lan();
    let stop_elapsed = stop_start.elapsed();
    assert!(
        stop_elapsed < Duration::from_millis(500),
        "stop_lan took too long: {stop_elapsed:?}"
    );
    assert!(!rt.is_lan_running());

    host_stop.store(true, Ordering::Release);
    host_thread.join().expect("host thread join");
    let _ = std::fs::remove_file(host_store);
    let _ = std::fs::remove_file(client_store);
}

#[cfg(unix)]
#[test]
fn start_lan_preempts_usb_without_blocking_or_clobbering() {
    struct StubLanSession {
        cancelled: Arc<AtomicBool>,
        ip: String,
    }

    impl LanTransportSession for StubLanSession {
        fn pump(&mut self) -> bool {
            !self.cancelled.load(Ordering::Acquire)
        }
        fn interrupt(&self) {
            self.cancelled.store(true, Ordering::Release);
        }
        fn stats(&self) -> LanLinkStats {
            LanLinkStats {
                ip: self.ip.clone(),
                host_name: "PreemptHost".to_owned(),
                udp_active: true,
                ..LanLinkStats::default()
            }
        }
        fn is_streaming(&self) -> bool {
            true
        }
    }

    struct StubLanConnector;

    impl LanTransportConnector for StubLanConnector {
        fn connect(
            &self,
            options: &LanConnectOptions,
            _cancel: &AtomicBool,
            _media: deskmate_mobile_engine::LanRuntimeMedia,
        ) -> Result<Box<dyn LanTransportSession>, String> {
            Ok(Box::new(StubLanSession {
                cancelled: Arc::new(AtomicBool::new(false)),
                ip: options.host_ip.clone(),
            }))
        }
    }

    let (host_fd, device_fd) = socket_helpers::make_socketpair();
    let dec_state = Arc::new(Mutex::new(SharedDecoderState::default()));
    let rt = MobileSessionRuntime::new(
        MockVideoDecoder(Arc::clone(&dec_state)),
        MockAudioOutput::default(),
        MockMicCapturer::default(),
    );
    rt.set_lan_connector(Some(Arc::new(StubLanConnector)));
    let stop_handle = rt.stop_handle();

    let cfg = rt.build_session_config(RuntimeDeviceConfigC::default());
    rt.start_usb(device_fd, cfg.clone()).expect("start_usb");
    assert!(rt.is_usb_running());

    // Preempt USB with LAN while host_fd is still open (no POLLHUP).
    let start = Instant::now();
    rt.start_lan_with_config(
        LanConnectOptions {
            host_ip: "127.0.0.1".to_owned(),
            allow_preempt_usb: true,
            ..LanConnectOptions::default()
        },
        cfg,
    )
    .expect("preempt USB with LAN");
    let elapsed = start.elapsed();
    assert!(
        elapsed < Duration::from_millis(600),
        "start_lan_with_config blocked too long: {elapsed:?}"
    );
    assert!(!rt.is_usb_running());
    assert!(rt.is_lan_running());

    // Wait briefly to ensure the retiring USB worker does not clobber LAN state.
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        let snap = rt.snapshot_json();
        if snap.contains("\"state\":\"streaming\"")
            && snap.contains("\"transport\":\"lan_udp_fec\"")
        {
            break;
        }
        thread::sleep(Duration::from_millis(10));
    }
    thread::sleep(Duration::from_millis(80));
    let snap = rt.snapshot_json();
    assert!(rt.is_lan_running(), "LAN stopped unexpectedly: {snap}");
    assert!(snap.contains("\"state\":\"streaming\""), "{snap}");
    assert!(snap.contains("\"transport\":\"lan_udp_fec\""), "{snap}");

    stop_handle.request_stop();
    rt.stop();
    assert!(!rt.is_running());
    socket_helpers::close_fd(host_fd);
    socket_helpers::close_fd(device_fd);
}

struct TestLanHost {
    tcp_port: u16,
    host_fp: String,
    qr_uri: String,
    accepted_count: Arc<AtomicUsize>,
    host_stop: Arc<AtomicBool>,
    host_thread: thread::JoinHandle<()>,
    host_store: std::path::PathBuf,
}

fn spawn_test_lan_host(tag: &str, drop_first_after_stream: bool) -> TestLanHost {
    use deskmate_transport::lan_host_service::{LanHostConfig, LanHostService};

    let host_store = std::env::temp_dir().join(format!("dm_rt_lan_host_{tag}.json"));
    let cfg = LanHostConfig {
        host_name: "ReconnectHost".to_owned(),
        host_os: "macos".to_owned(),
        tcp_port: 0,
        udp_port: 0,
        discovery_port: 0,
        identity_store_path: host_store.to_string_lossy().into_owned(),
        allow_loopback: true,
        bind_ip: "127.0.0.1".to_owned(),
        pbkdf2_iterations: 100,
        spawn_discovery_thread: false,
        ..Default::default()
    };
    let mut host = LanHostService::new(cfg);
    host.start().expect("start LanHostService");
    let status = host.status();
    let tcp_port = status.tcp_port;
    let host_fp = status.host_fingerprint.clone();
    let qr_uri = status.pairing_qr_uri.clone();

    let accepted_count = Arc::new(AtomicUsize::new(0));
    let accepted_bg = Arc::clone(&accepted_count);
    let host_stop = Arc::new(AtomicBool::new(false));
    let host_stop_bg = Arc::clone(&host_stop);

    let host_thread = thread::spawn(move || {
        let mut active_session: Option<(
            HostSession<_, SystemMonotonicClock, NoopHostBoundary>,
            _,
            usize,
        )> = None;
        let clock = SystemMonotonicClock::new();
        let mut sent_frame = false;
        let deadline = Instant::now() + Duration::from_secs(10);
        while !host_stop_bg.load(Ordering::Acquire) && Instant::now() < deadline {
            host.pump();
            for peer in host.take_accepted_peers() {
                if let Some((mut prev_hs, prev_udp, _)) = active_session.take() {
                    prev_hs.stop();
                    let _ = prev_udp;
                }
                let conn_num = accepted_bg.fetch_add(1, Ordering::AcqRel) + 1;
                let (host_io, udp_sender, _, _, _, _) = peer.into_parts();
                let caps = CapabilitySet {
                    encoders: vec![VideoEncoder::H264],
                    pixel_formats: vec![PixelFormat::Nv12],
                    resolutions: vec![DisplayResolution {
                        width: 1920,
                        height: 1200,
                        refresh_hz: 60,
                    }],
                };
                let mut hs = HostSession::new(
                    host_io,
                    clock.clone(),
                    HostSessionConfig {
                        capabilities: caps,
                        video_stream_id: 100 + conn_num as u32,
                        ..HostSessionConfig::default()
                    },
                    NoopHostBoundary,
                );
                hs.start();
                sent_frame = false;
                active_session = Some((hs, udp_sender, conn_num));
            }
            let mut drop_now = false;
            if let Some((ref mut hs, ref udp_sender, conn_num)) = active_session {
                hs.pump();
                for cfg_req in hs.take_lan_video_config_messages() {
                    let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns_val());
                    let _ = hs.send_lan_video_config(&ack);
                }
                let _ = udp_sender.pump_bind_packets(clock.now_ns_val());
                if hs.state() == deskmate_protocol::session::SessionState::Streaming && !sent_frame
                {
                    sent_frame = true;
                    let _ = hs.send_video_frame(&[0, 0, 0, 1, 0x65, 0x88, 0x84], 12_345, true);
                    if drop_first_after_stream && conn_num == 1 {
                        drop_now = true;
                    }
                }
            }
            if drop_now {
                // Abruptly close TCP/UDP without sending graceful PeerDisconnected.
                if let Some((hs, udp_sender, _)) = active_session.take() {
                    drop(hs);
                    udp_sender.stop();
                }
            }
            thread::sleep(Duration::from_millis(2));
        }
        if let Some((mut hs, udp_sender, _)) = active_session {
            hs.stop();
            udp_sender.stop();
        }
        host.stop();
    });

    TestLanHost {
        tcp_port,
        host_fp,
        qr_uri,
        accepted_count,
        host_stop,
        host_thread,
        host_store,
    }
}

#[test]
fn real_loopback_lan_auto_reconnects_after_unexpected_disconnect() {
    use deskmate_transport::lan_socket::fill_os_random;

    let mut rnd = [0u8; 6];
    fill_os_random(&mut rnd).unwrap();
    let tag: String = rnd.iter().map(|b| format!("{b:02x}")).collect();
    let client_store = std::env::temp_dir().join(format!("dm_rt_lan_autorec_cli_{tag}.json"));
    let host = spawn_test_lan_host(&format!("autorec_{tag}"), true);
    assert_ne!(
        host.tcp_port,
        deskmate_protocol::lan_policy::K_DEFAULT_LAN_CONTROL_PORT
    );

    let dec_state = Arc::new(Mutex::new(SharedDecoderState::default()));
    let rt = MobileSessionRuntime::new(
        MockVideoDecoder(Arc::clone(&dec_state)),
        MockAudioOutput::default(),
        MockMicCapturer::default(),
    );
    rt.set_lan_connector(Some(Arc::new(TransportLanConnector::with_allow_loopback(
        true,
    ))));
    rt.start_lan(LanConnectOptions {
        qr_uri: host.qr_uri,
        trust_store_path: client_store.to_string_lossy().into_owned(),
        device_name: "AutoRecTablet".to_owned(),
        prefer_udp_video: true,
        ..LanConnectOptions::default()
    })
    .expect("start_lan");

    let mut saw_reconnecting = false;
    let mut reconnected_streaming = false;
    let deadline = Instant::now() + Duration::from_secs(6);
    while Instant::now() < deadline {
        let snap = rt.snapshot_json();
        if snap.contains("\"state\":\"reconnecting\"") {
            saw_reconnecting = true;
        }
        if host.accepted_count.load(Ordering::Acquire) >= 2
            && snap.contains("\"state\":\"streaming\"")
        {
            reconnected_streaming = true;
            break;
        }
        thread::sleep(Duration::from_millis(10));
    }
    let snap = rt.snapshot_json();
    assert!(
        reconnected_streaming,
        "expected auto-reconnect to reach streaming on conn #2: accepted={}, saw_reconnecting={saw_reconnecting}, snap={snap}",
        host.accepted_count.load(Ordering::Acquire)
    );
    assert!(
        saw_reconnecting,
        "expected snapshot to expose state=reconnecting during backoff: snap={snap}"
    );
    assert!(
        snap.contains(&format!("\"lanFingerprint\":\"{}\"", host.host_fp)),
        "{snap}"
    );

    rt.stop_lan();
    host.host_stop.store(true, Ordering::Release);
    host.host_thread.join().expect("host join");
    let _ = std::fs::remove_file(host.host_store);
    let _ = std::fs::remove_file(client_store);
}

#[test]
fn real_loopback_lan_reconnect_preserves_qr_non_default_port() {
    use deskmate_transport::lan_socket::fill_os_random;

    let mut rnd = [0u8; 6];
    fill_os_random(&mut rnd).unwrap();
    let tag: String = rnd.iter().map(|b| format!("{b:02x}")).collect();
    let client_store = std::env::temp_dir().join(format!("dm_rt_lan_qrport_cli_{tag}.json"));
    let host = spawn_test_lan_host(&format!("qrport_{tag}"), false);
    assert_ne!(
        host.tcp_port,
        deskmate_protocol::lan_policy::K_DEFAULT_LAN_CONTROL_PORT,
        "ephemeral host port must differ from default 19820"
    );

    let dec_state = Arc::new(Mutex::new(SharedDecoderState::default()));
    let rt = MobileSessionRuntime::new(
        MockVideoDecoder(Arc::clone(&dec_state)),
        MockAudioOutput::default(),
        MockMicCapturer::default(),
    );
    rt.set_lan_connector(Some(Arc::new(TransportLanConnector::with_allow_loopback(
        true,
    ))));
    // Deliberately leave host_ip empty and tcp_port at default 19820 so only qr_uri carries the real port.
    rt.start_lan(LanConnectOptions {
        host_ip: String::new(),
        tcp_port: deskmate_protocol::lan_policy::K_DEFAULT_LAN_CONTROL_PORT,
        qr_uri: host.qr_uri,
        trust_store_path: client_store.to_string_lossy().into_owned(),
        device_name: "QrPortTablet".to_owned(),
        prefer_udp_video: true,
        ..LanConnectOptions::default()
    })
    .expect("start_lan via qr_uri");

    let deadline = Instant::now() + Duration::from_secs(4);
    while Instant::now() < deadline {
        if host.accepted_count.load(Ordering::Acquire) >= 1
            && rt.snapshot_json().contains("\"state\":\"streaming\"")
        {
            break;
        }
        thread::sleep(Duration::from_millis(10));
    }
    assert_eq!(host.accepted_count.load(Ordering::Acquire), 1);
    assert!(rt.snapshot_json().contains("\"state\":\"streaming\""));

    assert!(rt.reconnect_session());

    let deadline = Instant::now() + Duration::from_secs(4);
    let mut reconnected = false;
    while Instant::now() < deadline {
        if host.accepted_count.load(Ordering::Acquire) >= 2
            && rt.snapshot_json().contains("\"state\":\"streaming\"")
        {
            reconnected = true;
            break;
        }
        thread::sleep(Duration::from_millis(10));
    }
    let snap = rt.snapshot_json();
    assert!(
        reconnected,
        "manual reconnect failed to preserve QR non-default port {}: accepted={}, snap={snap}",
        host.tcp_port,
        host.accepted_count.load(Ordering::Acquire)
    );

    rt.stop_lan();
    host.host_stop.store(true, Ordering::Release);
    host.host_thread.join().expect("host join");
    let _ = std::fs::remove_file(host.host_store);
    let _ = std::fs::remove_file(client_store);
}

#[test]
fn lan_auto_reconnect_clears_qr_preserves_port_and_respects_non_retryable() {
    use deskmate_protocol::session::SessionFailure;

    struct ScriptedSession {
        pumps_before_fail: usize,
        failure: Option<SessionFailure>,
        port: u16,
        streaming: bool,
        stopped: Arc<AtomicBool>,
    }

    impl LanTransportSession for ScriptedSession {
        fn pump(&mut self) -> bool {
            if self.stopped.load(Ordering::Acquire) {
                return false;
            }
            if self.pumps_before_fail == 0 {
                return false;
            }
            self.pumps_before_fail -= 1;
            true
        }
        fn interrupt(&self) {
            self.stopped.store(true, Ordering::Release);
        }
        fn stats(&self) -> LanLinkStats {
            LanLinkStats {
                ip: "127.0.0.1".to_owned(),
                host_name: "ScriptedHost".to_owned(),
                fingerprint: "deadbeef0123".to_owned(),
                udp_active: true,
                ..LanLinkStats::default()
            }
        }
        fn is_streaming(&self) -> bool {
            self.streaming
        }
        fn tcp_port(&self) -> u16 {
            self.port
        }
        fn terminal_failure(&self) -> Option<SessionFailure> {
            self.failure
        }
    }

    struct ScriptedConnector {
        seen_options: Arc<Mutex<Vec<LanConnectOptions>>>,
    }

    impl LanTransportConnector for ScriptedConnector {
        fn connect(
            &self,
            options: &LanConnectOptions,
            _cancel: &AtomicBool,
            _media: deskmate_mobile_engine::LanRuntimeMedia,
        ) -> Result<Box<dyn LanTransportSession>, String> {
            let idx = {
                let mut v = self.seen_options.lock().unwrap();
                v.push(options.clone());
                v.len()
            };
            let failure = match idx {
                1 => Some(SessionFailure::IoError),
                2 => Some(SessionFailure::HeartbeatTimeout),
                _ => Some(SessionFailure::PeerDisconnected),
            };
            Ok(Box::new(ScriptedSession {
                pumps_before_fail: 2,
                failure,
                port: 19999,
                streaming: true,
                stopped: Arc::new(AtomicBool::new(false)),
            }))
        }
    }

    let seen = Arc::new(Mutex::new(Vec::new()));
    let dec_state = Arc::new(Mutex::new(SharedDecoderState::default()));
    let rt = MobileSessionRuntime::new(
        MockVideoDecoder(Arc::clone(&dec_state)),
        MockAudioOutput::default(),
        MockMicCapturer::default(),
    );
    rt.set_lan_connector(Some(Arc::new(ScriptedConnector {
        seen_options: Arc::clone(&seen),
    })));
    rt.start_lan(LanConnectOptions {
        host_ip: String::new(),
        tcp_port: deskmate_protocol::lan_policy::K_DEFAULT_LAN_CONTROL_PORT,
        pin: "123456".to_owned(),
        qr_uri: "deskmate://pair?v=2&ip=127.0.0.1&port=19999&fp=deadbeef&tok=00112233445566778899aabbccddeeff&name=Mac".to_owned(),
        trust_store_path: "/tmp/unused.json".to_owned(),
        ..LanConnectOptions::default()
    })
    .expect("start_lan");

    let deadline = Instant::now() + Duration::from_secs(5);
    while Instant::now() < deadline && rt.is_lan_running() {
        thread::sleep(Duration::from_millis(15));
    }
    assert!(
        !rt.is_lan_running(),
        "worker should exit after PeerDisconnected"
    );

    let captured = seen.lock().unwrap();
    assert_eq!(
        captured.len(),
        3,
        "expected 2 auto-reconnects then stop on PeerDisconnected"
    );
    for opts in &captured[1..] {
        assert_eq!(opts.host_ip, "127.0.0.1");
        assert_eq!(opts.tcp_port, 19999);
        assert_eq!(opts.expected_fingerprint, "deadbeef0123");
        assert!(opts.qr_uri.is_empty());
        assert!(opts.pin.is_empty());
    }
    let snap = rt.snapshot_json();
    assert!(snap.contains("\"state\":\"disconnected\""), "{snap}");
    assert!(snap.contains("\"failure\":\"peer_disconnected\""), "{snap}");
}
