use std::cell::RefCell;
use std::collections::VecDeque;
use std::ffi::{c_char, c_void, CStr, CString};
use std::rc::Rc;
use std::sync::{Arc, Mutex};

use deskmate_mobile_engine::{
    escape_json_string, AudioOutputBackend, EngineApi, EngineTouchSampleC, MobileEngine,
    RenderStallDecision, TransportKind, VideoDecoderBackend, VideoDecoderConfig,
};
use deskmate_protocol::host_session::HostSession;
use deskmate_protocol::io::{ByteIo, IoResult, ManualClock};
use deskmate_protocol::protocol::{
    encode_touch_bar_lyric_state, encode_touch_bar_media_art, encode_touch_bar_media_state,
    encode_touch_bar_spectrum, encode_touch_bar_subscribe, encode_touch_bar_system_state,
    AudioCodec, AudioFrame, CapabilitySet, ColorProfileMessage, ColorProfileMode, ControlOpcode,
    DisplayResolution, DynamicRangeMode, HostCapabilities, HostOs, InputEvent, InputKind,
    MicControlCommand, MicControlMessage, PenInputEvent, PenPhase, PixelFormat,
    StreamQualityPreset, TouchBarAppCategory, TouchBarArtFormat, TouchBarImeMode,
    TouchBarLyricStateMessage, TouchBarLyricWordSpan, TouchBarMediaArtMessage,
    TouchBarMediaStateMessage, TouchBarPlaybackState, TouchBarSpectrumMessage,
    TouchBarSubscribeMessage, TouchBarSystemStateMessage, TrackpadBackend, VideoEncoder, WorkMode,
    K_COLOR_PROFILE_FLAG_FALLBACK_8BIT, K_INPUT_CAP_CANVAS_NATIVE_TOUCH,
    K_INPUT_CAP_CLIPBOARD_SYNC, K_INPUT_CAP_COLOR_PROFILE, K_INPUT_CAP_HDR10,
    K_INPUT_CAP_MIC_UPLINK, K_INPUT_CAP_MIRROR_DISPLAY, K_INPUT_CAP_STREAM_QUALITY,
    K_INPUT_CAP_STYLUS_PEN, K_INPUT_CAP_TEXT_INPUT, K_INPUT_CAP_TOUCH_BAR, K_MIC_CONTROL_FLAG_ACK,
    K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE, K_TB_SPECTRUM_FLAG_SILENT,
};
use deskmate_protocol::session::{
    AudioSendStatus, ClipboardSendStatus, DeviceSessionConfig, HostSessionConfig, NoopHostBoundary,
    SessionCommandStatus, SessionState, VideoSendStatus,
};
use deskmate_transport::clipboard_sync::ClipboardOutgoingDecision;
use deskmate_transport::input_frames::TouchSample;

#[derive(Debug, Default)]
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
struct FakeVideoDecoder {
    opened: bool,
    opens: Vec<VideoDecoderConfig>,
    surfaces: Vec<usize>,
    frames: Vec<(Vec<u8>, i64, bool)>,
    pumps: usize,
    closes: usize,
    keyframe_request: bool,
    recovery_request: bool,
}

impl VideoDecoderBackend for FakeVideoDecoder {
    unsafe fn open(
        &mut self,
        config: &VideoDecoderConfig,
        native_window: *mut c_void,
    ) -> Result<(), String> {
        self.opened = true;
        self.opens.push(config.clone());
        self.surfaces.push(native_window as usize);
        Ok(())
    }

    unsafe fn set_surface(&mut self, native_window: *mut c_void) -> Result<(), String> {
        self.surfaces.push(native_window as usize);
        if native_window.is_null() {
            self.close();
        }
        Ok(())
    }

    fn push(&mut self, access_unit: &[u8], pts_us: i64, keyframe: bool) -> bool {
        if !self.opened {
            return false;
        }
        self.frames.push((access_unit.to_vec(), pts_us, keyframe));
        true
    }

    fn pump(&mut self) {
        self.pumps += 1;
    }

    fn flush(&mut self) -> Result<(), String> {
        Ok(())
    }

    fn close(&mut self) {
        self.opened = false;
        self.closes += 1;
    }

    fn consume_keyframe_request(&mut self) -> bool {
        std::mem::take(&mut self.keyframe_request)
    }

    fn take_recovery_request(&mut self) -> bool {
        std::mem::take(&mut self.recovery_request)
    }

    fn is_open(&self) -> bool {
        self.opened
    }
}

#[derive(Default)]
struct FakeAudioOutput {
    opened: bool,
    sample_rate_hz: u32,
    channels: u8,
    pcm: Vec<u8>,
    resets: usize,
    closes: usize,
}

impl AudioOutputBackend for FakeAudioOutput {
    fn open(&mut self, sample_rate_hz: u32, channels: u8) -> bool {
        self.opened = true;
        self.sample_rate_hz = sample_rate_hz;
        self.channels = channels;
        true
    }

    fn push(&mut self, pcm_data: &[u8]) {
        self.pcm.extend_from_slice(pcm_data);
    }

    fn reset_buffer(&mut self) {
        self.pcm.clear();
        self.resets += 1;
    }

    fn close(&mut self) {
        self.opened = false;
        self.closes += 1;
    }

    fn is_open(&self) -> bool {
        self.opened
    }
}

type TestEngine = MobileEngine<DirectedIo, Arc<ManualClock>, FakeVideoDecoder, FakeAudioOutput>;
type TestHost = HostSession<DirectedIo, Arc<ManualClock>, NoopHostBoundary>;

fn capabilities() -> CapabilitySet {
    CapabilitySet {
        encoders: vec![VideoEncoder::H264],
        pixel_formats: vec![PixelFormat::Nv12],
        resolutions: vec![DisplayResolution {
            width: 1920,
            height: 1200,
            refresh_hz: 60,
        }],
    }
}

fn session_pair() -> (TestHost, TestEngine) {
    let host_to_device = Rc::new(RefCell::new(Pipe::default()));
    let device_to_host = Rc::new(RefCell::new(Pipe::default()));
    let clock = Arc::new(ManualClock::new(1_000_000_000));
    let host = HostSession::new(
        DirectedIo {
            inbound: Rc::clone(&device_to_host),
            outbound: Rc::clone(&host_to_device),
        },
        Arc::clone(&clock),
        HostSessionConfig {
            capabilities: capabilities(),
            video_stream_id: 0x1122_3344,
            ..HostSessionConfig::default()
        },
        NoopHostBoundary,
    );
    let mut engine = MobileEngine::new(
        DirectedIo {
            inbound: host_to_device,
            outbound: device_to_host,
        },
        clock,
        DeviceSessionConfig {
            session_nonce: 0xaabb_ccdd,
            capabilities: capabilities(),
            ..DeviceSessionConfig::default()
        },
        FakeVideoDecoder::default(),
        FakeAudioOutput::default(),
        None,
    );
    unsafe {
        engine.set_surface(0x1234usize as *mut c_void).unwrap();
    }
    (host, engine)
}

#[test]
fn take_recovery_request_reopens_decoder_requests_idr_and_respects_cooldown() {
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
            capabilities: capabilities(),
            video_stream_id: 0x1122_3344,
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
            session_nonce: 0xaabb_ccdd,
            capabilities: capabilities(),
            ..DeviceSessionConfig::default()
        },
        FakeVideoDecoder::default(),
        FakeAudioOutput::default(),
        None,
    );
    unsafe {
        engine.set_surface(0x1234usize as *mut c_void).unwrap();
    }
    drive_to_streaming(&mut host, &mut engine);
    assert_eq!(engine.session().state(), SessionState::Streaming);
    let initial_opens = engine.session().boundary().decoder().opens.len();
    let initial_closes = engine.session().boundary().decoder().closes;

    // Trigger backend recovery request.
    engine
        .session_mut()
        .boundary_mut()
        .decoder_mut()
        .recovery_request = true;
    engine.pump();
    engine.pump();
    host.pump();
    assert_eq!(
        engine.session().boundary().decoder().opens.len(),
        initial_opens + 1,
        "take_recovery_request must reopen the active decoder"
    );
    assert_eq!(
        engine.session().boundary().decoder().closes,
        initial_closes + 1,
        "take_recovery_request must close before reopening"
    );
    let idr1 = host
        .pending_idr_request()
        .expect("take_recovery_request must request a fresh IDR");

    // Repeat within 500ms cooldown: must NOT reopen again.
    clock.advance_ns(100_000_000);
    engine
        .session_mut()
        .boundary_mut()
        .decoder_mut()
        .recovery_request = true;
    engine.pump();
    engine.pump();
    host.pump();
    assert_eq!(
        engine.session().boundary().decoder().opens.len(),
        initial_opens + 1,
        "cooldown must suppress back-to-back reopen"
    );

    // Send recovery IDR to clear first request, then advance past 500ms cooldown.
    assert_eq!(
        host.send_video_frame(&[0xaa, 0xbb, 0xcc, 0xdd], 9_999, true),
        VideoSendStatus::Sent
    );
    host.pump();
    engine.pump();
    let last_frame = engine
        .session()
        .boundary()
        .decoder()
        .frames
        .last()
        .expect("recovery IDR must be pushed to reopened decoder");
    assert_eq!(last_frame.1, 9_999);
    assert!(last_frame.2);

    // After 500ms cooldown elapses, a new recovery request reopens and requests IDR again.
    clock.advance_ns(500_000_000);
    engine
        .session_mut()
        .boundary_mut()
        .decoder_mut()
        .recovery_request = true;
    engine.pump();
    engine.pump();
    host.pump();
    assert_eq!(
        engine.session().boundary().decoder().opens.len(),
        initial_opens + 2
    );
    let idr2 = host
        .pending_idr_request()
        .expect("second recovery after cooldown must request a fresh IDR");
    assert!(idr2.recovery_id >= idr1.recovery_id);
}

fn drive_to_streaming(host: &mut TestHost, engine: &mut TestEngine) {
    host.start();
    engine.start();
    for _ in 0..6 {
        engine.pump();
        host.pump();
    }
    assert_eq!(host.state(), SessionState::Streaming);
    assert_eq!(engine.session().state(), SessionState::AwaitingFirstIdr);
    assert_eq!(
        host.send_video_frame(&[0xde, 0xad, 0xbe, 0xef], 1_234, true),
        VideoSendStatus::Sent
    );
    host.pump();
    engine.pump();
    assert_eq!(engine.session().state(), SessionState::Streaming);
}

#[test]
fn mobile_engine_routes_real_session_video_audio_and_idr() {
    let (mut host, mut engine) = session_pair();
    drive_to_streaming(&mut host, &mut engine);

    let decoder = &engine.session().boundary().decoder();
    assert_eq!(decoder.opens.len(), 1);
    assert_eq!(decoder.opens[0].mime, "video/avc");
    assert_eq!(decoder.opens[0].width, 1920);
    assert_eq!(decoder.opens[0].height, 1200);
    assert_eq!(decoder.opens[0].frame_rate, 60.0);
    assert_eq!(decoder.surfaces, [0x1234]);
    assert_eq!(decoder.frames.len(), 1);
    assert_eq!(decoder.frames[0].0, [0xde, 0xad, 0xbe, 0xef]);
    assert_eq!(decoder.frames[0].1, 1_234);
    assert!(decoder.frames[0].2);

    let audio = AudioFrame {
        codec: AudioCodec::PcmS16Le,
        channels: 2,
        sample_rate_hz: 48_000,
        data: vec![1, 2, 3, 4],
        ..AudioFrame::default()
    };
    assert_eq!(host.send_audio_frame(&audio, 2_000), AudioSendStatus::Sent);
    host.pump();
    let stats = engine.pump();
    assert_eq!(stats.audio_frames, 1);
    assert_eq!(engine.audio().sample_rate_hz, 48_000);
    assert_eq!(engine.audio().channels, 2);
    assert_eq!(engine.audio().pcm, [1, 2, 3, 4]);
    let mono = AudioFrame {
        channels: 1,
        sample_rate_hz: 44_100,
        ..audio
    };
    assert_eq!(host.send_audio_frame(&mono, 3_000), AudioSendStatus::Sent);
    host.pump();
    engine.pump();
    assert_eq!(engine.audio().channels, 1);
    assert_eq!(engine.audio().sample_rate_hz, 44_100);

    engine
        .session_mut()
        .boundary_mut()
        .decoder_mut()
        .keyframe_request = true;
    engine.pump();
    engine.pump();
    host.pump();
    assert!(host.pending_idr_request().is_some());

    engine.set_audio_playback_enabled(false);
    assert!(engine.audio().pcm.is_empty());
    assert_eq!(engine.audio().resets, 1);
    engine.stop();
    assert!(!engine.session().boundary().decoder().is_open());
    assert!(!engine.audio().is_open());
}

#[test]
fn first_idr_of_new_stream_keeps_its_decoder_open() {
    let (mut host, mut engine) = session_pair();
    drive_to_streaming(&mut host, &mut engine);
    let profile = host.negotiated_stream().unwrap().profile;
    assert_eq!(
        host.reconfigure(profile, 2, 0x5566_7788),
        SessionCommandStatus::Ok
    );
    for _ in 0..6 {
        host.pump();
        engine.pump();
    }
    assert_eq!(engine.session().state(), SessionState::AwaitingFirstIdr);
    let keyframe = [4, 3, 2, 1];
    assert_eq!(
        host.send_video_frame(&keyframe, 2_000, true),
        VideoSendStatus::Sent
    );
    host.pump();
    assert_eq!(engine.pump().rejected_video_frames, 0);
    assert_eq!(engine.session().state(), SessionState::Streaming);
    let decoder = engine.session().boundary().decoder();
    assert!(decoder.is_open());
    assert_eq!(decoder.opens.len(), 2);
    assert_eq!(decoder.frames.last().unwrap().0, keyframe);
}

fn session_pair_with_caps() -> (TestHost, TestEngine, Arc<ManualClock>) {
    let host_to_device = Rc::new(RefCell::new(Pipe::default()));
    let device_to_host = Rc::new(RefCell::new(Pipe::default()));
    let clock = Arc::new(ManualClock::new(1_000_000_000));
    let host_caps = HostCapabilities {
        host_os: HostOs::MacOS,
        trackpad_backend: TrackpadBackend::NativeVirtualHid,
        input_capabilities: K_INPUT_CAP_TOUCH_BAR
            | K_INPUT_CAP_MIRROR_DISPLAY
            | K_INPUT_CAP_STREAM_QUALITY
            | K_INPUT_CAP_STYLUS_PEN
            | K_INPUT_CAP_CLIPBOARD_SYNC
            | K_INPUT_CAP_CANVAS_NATIVE_TOUCH
            | K_INPUT_CAP_COLOR_PROFILE
            | K_INPUT_CAP_MIC_UPLINK
            | K_INPUT_CAP_HDR10
            | K_INPUT_CAP_TEXT_INPUT,
    };
    let host = HostSession::new(
        DirectedIo {
            inbound: Rc::clone(&device_to_host),
            outbound: Rc::clone(&host_to_device),
        },
        Arc::clone(&clock),
        HostSessionConfig {
            capabilities: capabilities(),
            video_stream_id: 0x1122_3344,
            host_capabilities: host_caps,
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
            session_nonce: 0xaabb_ccdd,
            capabilities: capabilities(),
            supports_clipboard_sync: true,
            ..DeviceSessionConfig::default()
        },
        FakeVideoDecoder::default(),
        FakeAudioOutput::default(),
        None,
    );
    unsafe {
        engine.set_surface(0x1234usize as *mut c_void).unwrap();
    }
    (host, engine, clock)
}

#[test]
fn surface_reattach_reopens_decoder_and_requests_a_new_idr() {
    let (mut host, mut engine) = session_pair();
    drive_to_streaming(&mut host, &mut engine);
    unsafe {
        engine.set_surface(std::ptr::null_mut()).unwrap();
    }
    assert!(!engine.session().boundary().decoder().is_open());
    unsafe {
        engine.set_surface(0x5678usize as *mut c_void).unwrap();
    }
    let decoder = engine.session().boundary().decoder();
    assert!(decoder.is_open());
    assert_eq!(decoder.opens.len(), 2);
    assert_eq!(decoder.surfaces, [0x1234, 0, 0x5678]);
    engine.pump();
    host.pump();
    assert!(host.pending_idr_request().is_some());
}

#[test]
fn ordered_input_text_pen_and_touch_snapshot_preserve_order() {
    let (mut host, mut engine, _clock) = session_pair_with_caps();
    drive_to_streaming(&mut host, &mut engine);

    engine.set_viewport(1920, 1200);
    engine.set_touch_enabled(true);
    assert_eq!(
        engine.touch_snapshot(
            &[TouchSample {
                pointer_id: 7,
                x: 960.0,
                y: 600.0,
                pressed: true,
            }],
            false,
            true,
        ),
        1
    );
    assert!(engine.send_text_input("hello 世界"));
    assert!(engine.send_input(InputEvent {
        kind: InputKind::Key,
        keycode: 42,
        ..InputEvent::default()
    }));
    assert!(engine.send_pen_input(PenInputEvent {
        phase: PenPhase::Down,
        x: 0.25,
        y: 0.75,
        pressure: 0.8,
        tilt_x: 10.0,
        tilt_y: -5.0,
        twist: 15.0,
        ..PenInputEvent::default()
    }));
    assert!(!engine.send_text_input(""));

    engine.pump();
    host.pump();
    let ordered = host.take_ordered_input_and_text();
    assert_eq!(ordered.len(), 3);
    assert!(!ordered[0].is_text);
    assert!(ordered[1].is_text && ordered[1].text.text == "hello 世界");
    assert!(
        !ordered[2].is_text
            && ordered[2].input.kind == InputKind::Key
            && ordered[2].input.keycode == 42
    );
    let pens = host.take_pen_input_events();
    assert_eq!(pens.len(), 1);
    assert_eq!(pens[0].phase, PenPhase::Down);
    assert!((pens[0].pressure - 0.8).abs() < 1e-5);
}

#[test]
fn touchbar_subscribe_action_and_inbound_json_cache_round_trip() {
    let (mut host, mut engine, _clock) = session_pair_with_caps();
    drive_to_streaming(&mut host, &mut engine);

    assert!(engine.send_touchbar_subscribe(0x001f, 0x01, 24, 16));
    assert!(engine.send_touchbar_action(4, 0, "play"));
    engine.pump();
    host.pump();
    let outbound = host.take_touch_bar_messages();
    assert_eq!(outbound.len(), 2);
    assert_eq!(outbound[0].opcode, ControlOpcode::TouchBarSubscribe);
    assert_eq!(outbound[1].opcode, ControlOpcode::TouchBarAction);

    // Host pushes subscribe ack + system + media + lyric + art + spectrum.
    let sub_body = encode_touch_bar_subscribe(&TouchBarSubscribeMessage {
        feature_mask: 0x001f,
        ..TouchBarSubscribeMessage::default()
    })
    .unwrap();
    let sys_body = encode_touch_bar_system_state(&TouchBarSystemStateMessage {
        app_category: TouchBarAppCategory::General,
        volume_pct: 65,
        brightness_pct: 80,
        ime_mode: TouchBarImeMode::Zh,
        app_id: "com.example.app".to_owned(),
        app_name: "Quote \"App\"".to_owned(),
        ime_label: "拼".to_owned(),
        ..TouchBarSystemStateMessage::default()
    })
    .unwrap();
    let media_body = encode_touch_bar_media_state(&TouchBarMediaStateMessage {
        playback_state: TouchBarPlaybackState::Playing,
        track_id: 101,
        duration_ms: 180_000,
        position_ms: 30_000,
        title: "Track One".to_owned(),
        artist: "Artist A".to_owned(),
        ..TouchBarMediaStateMessage::default()
    })
    .unwrap();
    let lyric_body = encode_touch_bar_lyric_state(&TouchBarLyricStateMessage {
        track_id: 101,
        line_index: 2,
        text: "Line 2".to_owned(),
        word_spans: vec![TouchBarLyricWordSpan {
            offset_ms: 100,
            duration_x10_ms: 25,
            utf8_byte_len: 4,
        }],
        ..TouchBarLyricStateMessage::default()
    })
    .unwrap();
    let art_body = encode_touch_bar_media_art(&TouchBarMediaArtMessage {
        image_format: TouchBarArtFormat::Png,
        width: 1,
        height: 1,
        accent_r: 12,
        accent_g: 34,
        accent_b: 56,
        track_id: 101,
        image_bytes: vec![0x89, 0x50, 0x4e, 0x47],
    })
    .unwrap();
    let spec_body = encode_touch_bar_spectrum(&TouchBarSpectrumMessage {
        peak_level: 200,
        flags: K_TB_SPECTRUM_FLAG_SILENT,
        frame_seq: 9,
        bands: vec![10, 20, 30],
    })
    .unwrap();
    for (op, body) in [
        (ControlOpcode::TouchBarSubscribe, sub_body),
        (ControlOpcode::TouchBarSystemState, sys_body),
        (ControlOpcode::TouchBarMediaState, media_body),
        (ControlOpcode::TouchBarLyricState, lyric_body),
        (ControlOpcode::TouchBarMediaArt, art_body),
        (ControlOpcode::TouchBarSpectrum, spec_body),
    ] {
        assert_eq!(
            host.send_touch_bar_message(op, &body),
            SessionCommandStatus::Ok
        );
    }
    host.pump();
    engine.pump();
    let json = engine.touchbar_state_json();
    assert!(json.contains("\"supported\":true"));
    assert!(json.contains("\"grantedMask\":31"));
    assert!(json.contains("Quote \\\"App\\\""));
    assert!(json.contains("\"title\":\"Track One\""));
    assert!(json.contains("\"words\":[[100,25,4]]"));
    assert!(json.contains("data:image/png;base64,iVBORw=="));
    assert!(json.contains("\"bands\":[10,20,30]"));
    assert!(json.contains("\"silent\":true"));

    // Changing track_id clears stale lyric and cover art.
    let next_media = encode_touch_bar_media_state(&TouchBarMediaStateMessage {
        playback_state: TouchBarPlaybackState::Playing,
        track_id: 202,
        title: "Track Two".to_owned(),
        ..TouchBarMediaStateMessage::default()
    })
    .unwrap();
    assert_eq!(
        host.send_touch_bar_message(ControlOpcode::TouchBarMediaState, &next_media),
        SessionCommandStatus::Ok
    );
    host.pump();
    engine.pump();
    let json2 = engine.touchbar_state_json();
    assert!(json2.contains("\"trackId\":202"));
    assert!(json2.contains("\"lyric\":null"));
    assert!(json2.contains("\"art\":null"));
}

#[test]
fn clipboard_bidirectional_sync_deduplicates_and_suppresses_loops() {
    let (mut host, mut engine, clock) = session_pair_with_caps();
    drive_to_streaming(&mut host, &mut engine);

    let received = Arc::new(Mutex::new(Vec::<String>::new()));
    let received_cb = Arc::clone(&received);
    engine.set_clipboard_callback(Some(Arc::new(move |text| {
        received_cb.lock().unwrap().push(text.to_owned());
    })));

    assert_eq!(
        engine.send_clipboard_text("from-device"),
        ClipboardOutgoingDecision::Send
    );
    engine.pump();
    host.pump();
    let host_texts = host.take_clipboard_texts();
    assert_eq!(host_texts.len(), 1);
    assert_eq!(host_texts[0].text, "from-device");

    // Inbound clipboard triggers callback once and suppresses duplicate & immediate echo.
    assert_eq!(
        host.send_clipboard_text("from-host"),
        ClipboardSendStatus::Sent
    );
    host.pump();
    engine.pump();
    assert_eq!(
        host.send_clipboard_text("from-host"),
        ClipboardSendStatus::Sent
    );
    host.pump();
    engine.pump();
    assert_eq!(*received.lock().unwrap(), vec!["from-host".to_owned()]);
    assert_eq!(
        engine.send_clipboard_text("from-host"),
        ClipboardOutgoingDecision::SuppressLoop
    );
    // After suppression window expires, sending is permitted again.
    clock.advance_ns(2_000_000_000);
    assert_eq!(
        engine.send_clipboard_text("from-host"),
        ClipboardOutgoingDecision::Send
    );
}

#[test]
fn mic_orchestration_handles_standby_gate_mute_driver_unavailable_and_uplink() {
    let (mut host, mut engine, _clock) = session_pair_with_caps();
    drive_to_streaming(&mut host, &mut engine);

    // Hot standby starts muted and queues Start + Mute.
    assert!(engine.request_mic_hot_standby(true));
    assert!(engine.snapshot().mic_hot_standby);
    assert!(engine.snapshot().mic_muted);
    engine.pump();
    host.pump();
    let msgs = host.take_mic_control_messages();
    assert_eq!(msgs.len(), 2);
    assert_eq!(msgs[0].command, MicControlCommand::Start);
    assert_eq!(msgs[1].command, MicControlCommand::Mute);

    // Blocked while muted.
    let pcm = vec![0x11u8; 64];
    assert!(!engine.send_uplink_mic_pcm(&pcm, 48_000, 1, 0));

    // Unmute allows uplink PCM + RMS telemetry.
    assert!(engine.set_mic_muted(false));
    engine.set_mic_rms_level(0.75);
    assert!((engine.mic_rms_level() - 0.75).abs() < 1e-6);
    assert!(engine.send_uplink_mic_pcm(&pcm, 48_000, 1, 0));
    engine.pump();
    host.pump();
    let uplink = host.take_uplink_audio_frames();
    assert_eq!(uplink.len(), 1);
    assert_eq!(uplink[0].frame.data, pcm);

    // Host sends DriverUnavailable -> clears hot standby and mutes.
    assert_eq!(
        host.send_mic_control(&MicControlMessage {
            command: MicControlCommand::StatusReport,
            flags: K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE,
            sample_rate_hz: 48_000,
            channels: 1,
        }),
        SessionCommandStatus::Ok
    );
    host.pump();
    engine.pump();
    let snap = engine.snapshot();
    assert!(snap.mic_driver_unavailable);
    assert!(!snap.mic_hot_standby);
    assert!(snap.mic_muted);
    assert_eq!(snap.mic_rms_level, 0.0);

    // Host Start + Ack -> capture gate matches session_gen and request_gen.
    assert_eq!(
        host.send_mic_control(&MicControlMessage {
            command: MicControlCommand::StatusReport,
            flags: K_MIC_CONTROL_FLAG_ACK,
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
    let snap = engine.snapshot();
    assert!(snap.mic_host_ack);
    assert!(!snap.mic_driver_unavailable);
    assert!(snap.mic_requested);
    assert!(!engine.set_mic_capture_gate(true, snap.mic_session_gen + 99, snap.mic_request_gen));
    assert!(engine.set_mic_capture_gate(true, snap.mic_session_gen, snap.mic_request_gen));
    assert!(engine.send_uplink_mic_pcm(&pcm, 48_000, 1, 0));
    engine.pump();
    host.pump();
    assert_eq!(host.take_uplink_audio_frames().len(), 1);
}

#[test]
fn hot_switch_config_and_runtime_main10_fallback_work() {
    let (mut host, mut engine, _clock) = session_pair_with_caps();
    drive_to_streaming(&mut host, &mut engine);

    engine.set_client_hdr_capabilities(true, true, "c2.exynos.hevc.decoder");
    engine.set_client_hevc444_support(true);
    assert!(engine.can_use_hardware_main10());
    assert!(engine.set_work_mode(WorkMode::DrawingTablet));
    assert!(engine.set_stream_quality(StreamQualityPreset::TextSharp, 80));
    assert!(engine.set_color_profile(ColorProfileMode::DisplayP3));
    assert!(engine.set_dynamic_range_mode(DynamicRangeMode::HDR10_PQ));
    engine.set_preferred_codec("hevc");
    engine.set_preferred_resolution(2560, 1600);
    engine.set_preferred_refresh_hz(120);

    engine.pump();
    host.pump();
    let cp_msgs = host.take_color_profile_messages();
    assert_eq!(cp_msgs.len(), 1);
    assert_eq!(cp_msgs[0].color_mode, ColorProfileMode::DisplayP3);
    assert_eq!(cp_msgs[0].dynamic_range_mode, DynamicRangeMode::HDR10_PQ);

    // Host responds with fallback-8bit flag.
    assert_eq!(
        host.send_color_profile(&ColorProfileMessage {
            flags: K_COLOR_PROFILE_FLAG_FALLBACK_8BIT,
            color_mode: ColorProfileMode::DisplayP3,
            dynamic_range_mode: DynamicRangeMode::SDR_8_BIT,
        }),
        SessionCommandStatus::Ok
    );
    host.pump();
    engine.pump();
    let snap = engine.snapshot();
    assert!(snap.hdr_fallback_8bit);
    assert_eq!(
        snap.active_dynamic_range,
        DynamicRangeMode::SDR_8_BIT.as_u8()
    );
    assert_eq!(snap.preferred_codec, "hevc");
    assert_eq!(snap.preferred_resolution, "2560x1600");
    assert_eq!(snap.preferred_refresh_hz, 120);
    assert!(snap.client_supports_hevc_444);

    // Trigger runtime Main10 fallback.
    engine.trigger_runtime_main10_fallback();
    assert!(!engine.can_use_hardware_main10());
    assert!(engine.snapshot().runtime_main10_fallback);
}

#[test]
fn recovery_reconnect_policy_and_snapshot_json_escaping() {
    let (mut host, mut engine, _clock) = session_pair_with_caps();
    drive_to_streaming(&mut host, &mut engine);

    engine.set_transport_kind(TransportKind::LanUsbIp);
    assert!(engine.snapshot().lan_is_usb_ip);
    assert_eq!(engine.snapshot().transport, "usb_ip");

    // Seed baseline tick: 1 frame received and rendered.
    assert_eq!(engine.evaluate_render_stall(0), RenderStallDecision::None);
    // Simulate incoming video frame while decoder rejects (received increments, rendered stalls).
    assert_eq!(
        host.send_video_frame(&[1, 2, 3], 10_000, false),
        VideoSendStatus::Sent
    );
    host.pump();
    engine.session_mut().boundary_mut().decoder_mut().close();
    engine.pump();
    assert_eq!(
        engine.evaluate_render_stall(1_000),
        RenderStallDecision::None
    );
    assert_eq!(
        engine.evaluate_render_stall(2_000),
        RenderStallDecision::RecoverDecoder
    );
    assert_eq!(engine.snapshot().consecutive_render_stalls, 1);

    // Exhaust automatic reconnect attempts.
    for expected in 1..=5 {
        let d = engine.evaluate_reconnect(true, false, true, false, false, false);
        assert!(d.rebuild);
        assert_eq!(d.next_rebuilds, expected);
        assert_eq!(d.sleep_ms, 300);
    }
    let capped = engine.evaluate_reconnect(true, false, true, false, false, false);
    assert!(!capped.rebuild);
    assert!(capped.hit_limit);
    assert!(capped.enter_disconnected_hold);

    let mut escaped = String::new();
    escape_json_string(&mut escaped, "a\"b\\c\n\t\u{01}");
    assert_eq!(escaped, "\"a\\\"b\\\\c\\n\\t\\u0001\"");

    let json = engine.snapshot_json();
    assert!(json.contains("\"session\":\"streaming\""));
    assert!(json.contains("\"hostOs\":\"macos\""));
    assert!(json.contains("\"lanIsUsbIp\":true"));
    assert!(json.contains("\"reconnectAttempts\":5"));
    assert!(json.contains("\"consecutiveRenderStalls\":1"));
}

unsafe extern "C" fn cabi_clipboard_cb(user_data: *mut c_void, utf8: *const u8, len: usize) {
    let out = &*(user_data as *const Mutex<Vec<String>>);
    let slice = std::slice::from_raw_parts(utf8, len);
    out.lock()
        .unwrap()
        .push(std::str::from_utf8(slice).unwrap().to_owned());
}

#[test]
fn engine_cabi_handle_table_round_trip() {
    static API: EngineApi = EngineApi::for_engine::<TestEngine>();
    let (mut host, engine, _clock) = session_pair_with_caps();
    let handle = EngineApi::box_engine(engine);
    let clip_seen = Box::new(Mutex::new(Vec::<String>::new()));
    let clip_ptr = (&*clip_seen as *const Mutex<Vec<String>>).cast_mut().cast();

    unsafe {
        (API.set_clipboard_callback)(handle, Some(cabi_clipboard_cb), clip_ptr);
        (API.start)(handle);
        host.start();
        for _ in 0..6 {
            let _ = (API.pump)(handle);
            host.pump();
        }
        assert_eq!(
            host.send_video_frame(&[9, 8, 7], 100, true),
            VideoSendStatus::Sent
        );
        host.pump();
        let stats = (API.pump)(handle);
        assert_eq!(stats.video_frames, 1);
        assert_eq!(stats.rejected_video_frames, 0);

        (API.set_viewport)(handle, 1920, 1200);
        (API.set_touch_enabled)(handle, true);
        let sample = EngineTouchSampleC {
            pointer_id: 1,
            x: 100.0,
            y: 200.0,
            pressed: true,
        };
        assert_eq!((API.touch_snapshot)(handle, &sample, 1, false, false), 1);
        let text = b"abi-text";
        assert!((API.send_text_input)(handle, text.as_ptr(), text.len()));
        assert!((API.send_pen_input)(
            handle, 4, 0, 0.5, 0.5, 0.6, 0.0, 0.0, 0.0
        ));

        let codec = CString::new("hevc").unwrap();
        (API.set_preferred_codec)(handle, codec.as_ptr());
        (API.set_preferred_resolution)(handle, 2560, 1440);
        (API.set_preferred_refresh_hz)(handle, 90);
        assert!((API.set_work_mode)(handle, WorkMode::ExtendedDisplay as u8));
        assert!((API.set_stream_quality)(handle, 1, 60));
        assert!((API.set_color_profile)(handle, 2));
        assert!((API.set_dynamic_range_mode)(handle, 1));
        assert!((API.send_touchbar_subscribe)(handle, 0x03, 0, 24, 16));
        let payload = b"ok";
        assert!((API.send_touchbar_action)(
            handle,
            4,
            0,
            payload.as_ptr(),
            payload.len()
        ));
        let clip_out = b"cabi-out";
        assert_eq!(
            (API.send_clipboard_text)(handle, clip_out.as_ptr(), clip_out.len()),
            0
        );
        let _ = (API.pump)(handle);
        host.pump();
        assert_eq!(host.take_clipboard_texts()[0].text, "cabi-out");

        assert_eq!(
            host.send_clipboard_text("cabi-in"),
            ClipboardSendStatus::Sent
        );
        host.pump();
        let _ = (API.pump)(handle);
        assert_eq!(*clip_seen.lock().unwrap(), vec!["cabi-in".to_owned()]);

        assert!((API.request_mic_hot_standby)(handle, true));
        assert!((API.set_mic_muted)(handle, false));
        let pcm = [0u8; 32];
        assert!((API.send_uplink_mic_pcm)(
            handle,
            pcm.as_ptr(),
            pcm.len(),
            48_000,
            1,
            0
        ));
        assert!((API.send_mic_control)(handle, 5, 1, 48_000, 1));
        assert!((API.request_idr)(handle));

        let tb_len = (API.touchbar_state_json)(handle, std::ptr::null_mut(), 0);
        let mut tb_buf = vec![0 as c_char; tb_len + 1];
        (API.touchbar_state_json)(handle, tb_buf.as_mut_ptr(), tb_buf.len());
        let tb_json = CStr::from_ptr(tb_buf.as_ptr()).to_str().unwrap();
        assert!(tb_json.contains("\"supported\":true"));

        let snap_len = (API.snapshot_json)(handle, std::ptr::null_mut(), 0);
        let mut snap_buf = vec![0 as c_char; snap_len + 1];
        (API.snapshot_json)(handle, snap_buf.as_mut_ptr(), snap_buf.len());
        let snap_json = CStr::from_ptr(snap_buf.as_ptr()).to_str().unwrap();
        assert!(snap_json.contains("\"preferredCodec\":\"hevc\""));
        assert!(snap_json.contains("\"preferredResolution\":\"2560x1440\""));

        let rec = (API.evaluate_reconnect)(handle, true, false, false, false, false, false);
        assert!(rec.rebuild);
        assert_eq!(rec.next_rebuilds, 1);

        (API.stop)(handle);
        (API.destroy)(handle);
    }
}

#[test]
fn drawing_tablet_target_pen_flow_and_text_fifo() {
    use deskmate_protocol::protocol::{
        TabletTargetInfoMessage, K_PEN_FLAG_IN_RANGE, K_PEN_FLAG_TIP_DOWN,
    };
    let (mut host, mut engine, _clock) = session_pair_with_caps();
    host.set_mirror_available(true);
    drive_to_streaming(&mut host, &mut engine);

    assert!(engine.set_work_mode(WorkMode::DrawingTablet));
    for _ in 0..6 {
        engine.pump();
        host.pump();
    }
    assert_eq!(engine.snapshot().work_mode, WorkMode::DrawingTablet as u8);

    assert_eq!(
        host.send_tablet_target_info(&TabletTargetInfoMessage {
            flags: 0,
            target_width_px: 2560,
            target_height_px: 1440,
        }),
        SessionCommandStatus::Ok
    );
    host.pump();
    engine.pump();
    let snap = engine.snapshot();
    assert_eq!(snap.tablet_target_width, 2560);
    assert_eq!(snap.tablet_target_height, 1440);

    let phases = [
        PenPhase::HoverEnter,
        PenPhase::Down,
        PenPhase::Move,
        PenPhase::Up,
        PenPhase::HoverExit,
    ];
    for (idx, phase) in phases.iter().enumerate() {
        assert!(engine.send_pen_input(PenInputEvent {
            phase: *phase,
            flags: K_PEN_FLAG_IN_RANGE | K_PEN_FLAG_TIP_DOWN,
            x: 0.1 * idx as f32,
            y: 0.2 * idx as f32,
            pressure: 0.75,
            tilt_x: 12.5,
            tilt_y: -8.25,
            twist: 33.0,
            timestamp_us: 10_000 + idx as u64,
        }));
    }
    assert!(engine.send_text_input("中"));
    for _ in 0..4 {
        engine.pump();
        host.pump();
    }
    let pens: Vec<PenInputEvent> = host.take_pen_input_events();
    assert_eq!(pens.len(), phases.len());
    for (i, pen) in pens.iter().enumerate() {
        assert_eq!(pen.phase, phases[i]);
        assert!((pen.pressure - 0.75).abs() < 1e-5);
        assert!((pen.tilt_x - 12.5).abs() < 1e-5);
        assert!((pen.tilt_y + 8.25).abs() < 1e-5);
        assert!((pen.twist - 33.0).abs() < 1e-5);
    }
    let texts = host.take_text_input_messages();
    assert_eq!(texts.len(), 1);
    assert_eq!(texts[0].text, "中");

    assert!(engine.set_work_mode(WorkMode::ExtendedDisplay));
    for _ in 0..6 {
        engine.pump();
        host.pump();
    }
    assert_eq!(engine.snapshot().work_mode, WorkMode::ExtendedDisplay as u8);
}

#[test]
fn clock_sync_sent_on_streaming_and_every_second_updates_link_rtt() {
    let (mut host, mut engine, clock) = session_pair_with_caps();
    drive_to_streaming(&mut host, &mut engine);

    // Entering Streaming queued the initial clock sync request; flush it to host and receive reply.
    engine.pump();
    clock.advance_ns(5_000_000);
    host.pump();
    clock.advance_ns(5_000_000);
    engine.pump();
    let rtt1 = engine.snapshot().link_rtt_ms;
    assert!(
        rtt1 >= 0.0,
        "expected link_rtt_ms >= 0 after clock sync, got {rtt1}"
    );

    // Advance 1s to trigger periodic clock sync again with a different RTT.
    clock.advance_ns(1_000_000_000);
    engine.pump();
    engine.pump();
    clock.advance_ns(12_000_000);
    host.pump();
    clock.advance_ns(12_000_000);
    engine.pump();
    let rtt2 = engine.snapshot().link_rtt_ms;
    assert!(
        rtt2 > rtt1,
        "expected periodic clock sync to update RTT ({rtt1} -> {rtt2})"
    );
}

#[test]
fn null_surface_commit_stream_succeeds_and_lazy_set_surface_opens_decoder() {
    let (mut host, mut engine, _clock) = session_pair_with_caps();
    // Detach surface so commit_stream executes with a null native_window.
    unsafe {
        engine
            .set_surface(std::ptr::null_mut())
            .expect("clear initial surface");
    }
    host.start();
    engine.start();
    for _ in 0..6 {
        engine.pump();
        host.pump();
    }
    assert_eq!(host.state(), SessionState::Streaming);
    assert_eq!(engine.session().state(), SessionState::AwaitingFirstIdr);
    assert_eq!(engine.snapshot().decoder_opens, 0);
    assert!(!engine.session().boundary().decoder().is_open());

    // Attach surface lazily: decoder opens and IDR recovery is requested.
    let mut fake_window = 0x1234usize;
    unsafe {
        engine
            .set_surface((&mut fake_window as *mut usize).cast::<c_void>())
            .expect("lazy set_surface");
    }
    assert_eq!(engine.snapshot().decoder_opens, 1);
    assert!(engine.session().boundary().decoder().is_open());
    assert_eq!(engine.snapshot().surface, "ready");
}

#[derive(Default)]
struct StalledProgressDecoder {
    opened: bool,
    opens: usize,
    closes: usize,
    pushed: usize,
    rendered: u64,
}

impl VideoDecoderBackend for StalledProgressDecoder {
    unsafe fn open(
        &mut self,
        _config: &VideoDecoderConfig,
        _native_window: *mut c_void,
    ) -> Result<(), String> {
        self.opened = true;
        self.opens += 1;
        Ok(())
    }

    unsafe fn set_surface(&mut self, native_window: *mut c_void) -> Result<(), String> {
        if native_window.is_null() {
            self.close();
        }
        Ok(())
    }

    fn push(&mut self, _access_unit: &[u8], _pts_us: i64, _keyframe: bool) -> bool {
        if !self.opened {
            return false;
        }
        self.pushed += 1;
        true
    }

    fn flush(&mut self) -> Result<(), String> {
        Ok(())
    }

    fn close(&mut self) {
        self.opened = false;
        self.closes += 1;
    }

    fn consume_keyframe_request(&mut self) -> bool {
        false
    }

    fn progress(&self) -> Option<deskmate_mobile_engine::VideoProgress> {
        Some(deskmate_mobile_engine::VideoProgress {
            submitted: self.pushed as u64,
            decoded: 0,
            rendered: self.rendered,
            ..Default::default()
        })
    }

    fn is_open(&self) -> bool {
        self.opened
    }
}

#[test]
fn render_stall_uses_real_decoder_progress_and_rebuilds_decoder_with_idr() {
    let host_to_dev = Rc::new(RefCell::new(Pipe::default()));
    let dev_to_host = Rc::new(RefCell::new(Pipe::default()));
    let clock = Arc::new(ManualClock::new(1_000_000_000));
    let caps = CapabilitySet {
        encoders: vec![VideoEncoder::H264],
        pixel_formats: vec![PixelFormat::Nv12],
        resolutions: vec![DisplayResolution {
            width: 1920,
            height: 1200,
            refresh_hz: 60,
        }],
    };
    let mut host = HostSession::new(
        DirectedIo {
            inbound: Rc::clone(&dev_to_host),
            outbound: Rc::clone(&host_to_dev),
        },
        Arc::clone(&clock),
        HostSessionConfig {
            capabilities: caps.clone(),
            video_stream_id: 0x3344_5566,
            accept_device_resolution: true,
            ..HostSessionConfig::default()
        },
        NoopHostBoundary,
    );
    let mut engine = MobileEngine::new(
        DirectedIo {
            inbound: Rc::clone(&host_to_dev),
            outbound: Rc::clone(&dev_to_host),
        },
        Arc::clone(&clock),
        DeviceSessionConfig {
            capabilities: caps,
            session_nonce: 0x4242,
            ..DeviceSessionConfig::default()
        },
        StalledProgressDecoder::default(),
        FakeAudioOutput::default(),
        None,
    );
    let mut fake_window = 0x5678usize;
    unsafe {
        engine
            .set_surface((&mut fake_window as *mut usize).cast::<c_void>())
            .expect("set_surface");
    }

    host.start();
    engine.start();
    for _ in 0..8 {
        engine.pump();
        host.pump();
    }
    assert_eq!(host.state(), SessionState::Streaming);
    assert_eq!(
        host.send_video_frame(&[0, 0, 0, 1, 0x65, 0x88], 1000, true),
        VideoSendStatus::Sent
    );
    host.pump();
    engine.pump();
    assert_eq!(engine.session().state(), SessionState::Streaming);
    assert_eq!(engine.snapshot().decoder_opens, 1);

    // Baseline check (already reset at start_with_generation).
    let base_idr = host.pending_idr_request();
    assert!(base_idr.is_none(), "unexpected pending IDR before stall");
    assert_eq!(
        engine.evaluate_render_stall(1_100),
        RenderStallDecision::None
    );

    // Push more frames that decoder.push() accepts, while progress().rendered stays 0!
    assert_eq!(
        host.send_video_frame(&[0, 0, 0, 1, 0x41, 0x99], 2000, false),
        VideoSendStatus::Sent
    );
    host.pump();
    engine.pump();
    assert_eq!(engine.session().boundary().decoder().pushed, 2);
    assert_eq!(engine.snapshot().frames, 0);

    // Record recent RX activity, then advance past the 1500ms first-attempt threshold.
    assert_eq!(
        engine.evaluate_render_stall(1_500),
        RenderStallDecision::None
    );
    assert_eq!(
        engine.evaluate_render_stall(2_600),
        RenderStallDecision::RecoverDecoder
    );
    assert_eq!(engine.snapshot().decoder_recoveries, 1);
    assert_eq!(engine.snapshot().decoder_opens, 2);
    assert_eq!(engine.session().boundary().decoder().closes, 1);
    assert!(engine.session().boundary().decoder().is_open());

    // Flush outbound recovery IDR request to the host and confirm it arrived.
    engine.pump();
    host.pump();
    assert!(
        host.pending_idr_request().is_some(),
        "expected render-stall recovery to send IDR request to host"
    );
}

#[derive(Default)]
struct ControllableP010Decoder {
    opened: bool,
    fail_10bit_open: bool,
    reopen_on_color_change: bool,
    opens: Vec<VideoDecoderConfig>,
    color_profile_updates: Vec<(i32, i32, bool)>,
    keyframe_request: bool,
    rendered: u64,
    errors: u64,
}

impl VideoDecoderBackend for ControllableP010Decoder {
    unsafe fn open(
        &mut self,
        config: &VideoDecoderConfig,
        _native_window: *mut c_void,
    ) -> Result<(), String> {
        if config.is_10bit && self.fail_10bit_open {
            return Err("mock p010 open failure".to_owned());
        }
        self.opened = true;
        self.opens.push(config.clone());
        Ok(())
    }

    unsafe fn set_surface(&mut self, native_window: *mut c_void) -> Result<(), String> {
        if native_window.is_null() {
            self.close();
        }
        Ok(())
    }

    fn push(&mut self, _access_unit: &[u8], _pts_us: i64, _keyframe: bool) -> bool {
        self.opened
    }

    fn close(&mut self) {
        self.opened = false;
    }

    fn apply_color_profile(
        &mut self,
        color_mode: i32,
        dynamic_range_mode: i32,
        is_10bit: bool,
    ) -> bool {
        self.color_profile_updates
            .push((color_mode, dynamic_range_mode, is_10bit));
        !self.reopen_on_color_change
    }

    fn flush(&mut self) -> Result<(), String> {
        Ok(())
    }

    fn consume_keyframe_request(&mut self) -> bool {
        std::mem::take(&mut self.keyframe_request)
    }

    fn is_open(&self) -> bool {
        self.opened
    }

    fn progress(&self) -> Option<deskmate_mobile_engine::VideoProgress> {
        Some(deskmate_mobile_engine::VideoProgress {
            rendered: self.rendered,
            errors: self.errors,
            ..Default::default()
        })
    }
}

type P010TestEngine =
    MobileEngine<DirectedIo, Arc<ManualClock>, ControllableP010Decoder, FakeAudioOutput>;

fn p010_session_pair(
    host_caps_flags: u16,
    fail_10bit_open: bool,
) -> (TestHost, P010TestEngine, Arc<ManualClock>) {
    let host_to_dev = Rc::new(RefCell::new(Pipe::default()));
    let dev_to_host = Rc::new(RefCell::new(Pipe::default()));
    let clock = Arc::new(ManualClock::new(1_000_000_000));
    let caps = CapabilitySet {
        encoders: vec![VideoEncoder::Hevc],
        pixel_formats: vec![PixelFormat::P010, PixelFormat::Nv12],
        resolutions: vec![DisplayResolution {
            width: 1920,
            height: 1200,
            refresh_hz: 60,
        }],
    };
    let host = HostSession::new(
        DirectedIo {
            inbound: Rc::clone(&dev_to_host),
            outbound: Rc::clone(&host_to_dev),
        },
        Arc::clone(&clock),
        HostSessionConfig {
            capabilities: caps.clone(),
            video_stream_id: 0x7788_99aa,
            host_capabilities: HostCapabilities {
                host_os: HostOs::MacOS,
                trackpad_backend: TrackpadBackend::NativeVirtualHid,
                input_capabilities: host_caps_flags,
            },
            ..HostSessionConfig::default()
        },
        NoopHostBoundary,
    );
    let mut engine = MobileEngine::new(
        DirectedIo {
            inbound: host_to_dev,
            outbound: dev_to_host,
        },
        Arc::clone(&clock),
        DeviceSessionConfig {
            capabilities: caps,
            session_nonce: 0xbeef_1234,
            supports_clipboard_sync: true,
            ..DeviceSessionConfig::default()
        },
        ControllableP010Decoder {
            fail_10bit_open,
            ..Default::default()
        },
        FakeAudioOutput::default(),
        None,
    );
    unsafe {
        engine.set_surface(0x2222usize as *mut c_void).unwrap();
    }
    engine.set_client_hdr_capabilities(true, true, "c2.test.hevc.decoder");
    (host, engine, clock)
}

#[test]
fn p010_open_failure_triggers_runtime_main10_fallback() {
    let (mut host, mut engine, _clock) =
        p010_session_pair(K_INPUT_CAP_COLOR_PROFILE | K_INPUT_CAP_HDR10, true);
    assert!(engine.can_use_hardware_main10());
    assert!(engine.set_dynamic_range_mode(DynamicRangeMode::HDR10_PQ));

    host.start();
    engine.start();
    for _ in 0..6 {
        engine.pump();
        host.pump();
    }

    let snap = engine.snapshot();
    assert!(snap.runtime_main10_fallback);
    assert!(snap.hdr_fallback_8bit);
    assert!(!engine.can_use_hardware_main10());
    assert_eq!(
        engine
            .preferences()
            .pending_color_message_for_host(true)
            .dynamic_range_mode,
        DynamicRangeMode::SDR_8_BIT
    );
}

#[test]
fn p010_repeated_errors_and_keyframe_requests_trigger_main10_fallback() {
    // Subcase A: 3 consecutive keyframe requests with rendered == 0 trigger fallback.
    let (mut host, mut engine, _clock) =
        p010_session_pair(K_INPUT_CAP_COLOR_PROFILE | K_INPUT_CAP_HDR10, false);
    assert!(engine.set_dynamic_range_mode(DynamicRangeMode::HDR10_PQ));
    host.start();
    engine.start();
    for _ in 0..6 {
        engine.pump();
        host.pump();
    }
    assert_eq!(
        host.send_video_frame(&[0, 0, 0, 1, 0x40, 0x01], 1000, true),
        VideoSendStatus::Sent
    );
    host.pump();
    engine.pump();
    assert_eq!(engine.session().state(), SessionState::Streaming);
    // Flush and clear initial color profile request before triggering errors.
    engine.pump();
    host.pump();
    let _ = host.take_color_profile_messages();

    for attempt in 1..=3 {
        engine
            .session_mut()
            .boundary_mut()
            .decoder_mut()
            .keyframe_request = true;
        engine.pump();
        if attempt < 3 {
            assert!(!engine.snapshot().runtime_main10_fallback);
        }
    }
    assert!(engine.snapshot().runtime_main10_fallback);
    assert!(engine.snapshot().hdr_fallback_8bit);
    assert!(!engine.can_use_hardware_main10());
    // Flush the downgraded SDR_8_BIT ColorProfileMessage to Host.
    engine.pump();
    host.pump();
    let cp_msgs = host.take_color_profile_messages();
    assert_eq!(cp_msgs.len(), 1);
    assert_eq!(cp_msgs[0].dynamic_range_mode, DynamicRangeMode::SDR_8_BIT);

    // Subcase B: rendered > 0 does NOT trigger fallback even with errors >= 3.
    let (mut host2, mut engine2, _clock2) =
        p010_session_pair(K_INPUT_CAP_COLOR_PROFILE | K_INPUT_CAP_HDR10, false);
    host2.start();
    engine2.start();
    for _ in 0..6 {
        engine2.pump();
        host2.pump();
    }
    assert_eq!(
        host2.send_video_frame(&[0, 0, 0, 1, 0x40, 0x01], 1000, true),
        VideoSendStatus::Sent
    );
    host2.pump();
    engine2.pump();
    {
        let dec = engine2.session_mut().boundary_mut().decoder_mut();
        dec.rendered = 5;
        dec.errors = 4;
        dec.keyframe_request = true;
    }
    engine2.pump();
    assert!(!engine2.snapshot().runtime_main10_fallback);

    // Subcase C: rendered == 0 and progress.errors >= 3 triggers fallback directly.
    {
        let dec = engine2.session_mut().boundary_mut().decoder_mut();
        dec.rendered = 0;
        dec.errors = 3;
    }
    engine2.pump();
    assert!(engine2.snapshot().runtime_main10_fallback);
}

#[test]
fn hdr_capability_matrix_and_host_ack_syncs_decoder_color_config() {
    // Case 1: !host_supports_hdr10 -> SDR_8_BIT
    let (mut host_no_hdr, mut engine_no_hdr, _clock1) =
        p010_session_pair(K_INPUT_CAP_COLOR_PROFILE, false);
    host_no_hdr.start();
    engine_no_hdr.start();
    for _ in 0..6 {
        engine_no_hdr.pump();
        host_no_hdr.pump();
    }
    assert_eq!(
        host_no_hdr.send_video_frame(&[0, 0, 0, 1, 0x40, 0x01], 1000, true),
        VideoSendStatus::Sent
    );
    host_no_hdr.pump();
    engine_no_hdr.pump();
    engine_no_hdr.set_client_hdr_capabilities(true, true, "c2.test.hevc.decoder");
    assert!(engine_no_hdr.set_color_profile(ColorProfileMode::DisplayP3));
    assert!(engine_no_hdr.set_dynamic_range_mode(DynamicRangeMode::HDR10_PQ));
    engine_no_hdr.pump();
    host_no_hdr.pump();
    let msgs = host_no_hdr.take_color_profile_messages();
    assert_eq!(msgs.len(), 1);
    assert_eq!(msgs[0].dynamic_range_mode, DynamicRangeMode::SDR_8_BIT);
    assert_eq!(
        engine_no_hdr.session().boundary().dynamic_range_mode(),
        Some(i32::from(DynamicRangeMode::SDR_8_BIT.as_u8()))
    );

    // Case 2: host_supports_hdr10 && main10 && !hdr10_display -> SDR_10_BIT
    let (mut host, mut engine, _clock2) =
        p010_session_pair(K_INPUT_CAP_COLOR_PROFILE | K_INPUT_CAP_HDR10, false);
    host.start();
    engine.start();
    for _ in 0..6 {
        engine.pump();
        host.pump();
    }
    assert_eq!(
        host.send_video_frame(&[0, 0, 0, 1, 0x40, 0x01], 1000, true),
        VideoSendStatus::Sent
    );
    host.pump();
    engine.pump();
    engine.set_client_hdr_capabilities(true, false, "c2.test.hevc.decoder");
    assert!(engine.set_color_profile(ColorProfileMode::DisplayP3));
    assert!(engine.set_dynamic_range_mode(DynamicRangeMode::HDR10_PQ));
    engine.pump();
    host.pump();
    let msgs = host.take_color_profile_messages();
    assert_eq!(msgs.len(), 1);
    assert_eq!(msgs[0].dynamic_range_mode, DynamicRangeMode::SDR_10_BIT);

    // Host ack downgrading to SDR_8_BIT immediately syncs boundary decoder color config.
    assert_eq!(
        host.send_color_profile(&ColorProfileMessage {
            flags: K_COLOR_PROFILE_FLAG_FALLBACK_8BIT,
            color_mode: ColorProfileMode::StandardSrgb,
            dynamic_range_mode: DynamicRangeMode::SDR_8_BIT,
        }),
        SessionCommandStatus::Ok
    );
    host.pump();
    engine.pump();
    assert_eq!(
        engine.session().boundary().color_mode(),
        i32::from(ColorProfileMode::StandardSrgb as u8)
    );
    assert_eq!(
        engine.session().boundary().dynamic_range_mode(),
        Some(i32::from(DynamicRangeMode::SDR_8_BIT.as_u8()))
    );

    // Triggering a surface detach/reattach passes the synced color profile into VideoDecoderBackend::open.
    unsafe {
        engine.set_surface(std::ptr::null_mut()).unwrap();
        engine.set_surface(0x3333usize as *mut c_void).unwrap();
    }
    let last_open = engine
        .session()
        .boundary()
        .decoder()
        .opens
        .last()
        .expect("reopened config");
    assert_eq!(
        last_open.color_mode,
        i32::from(ColorProfileMode::StandardSrgb as u8)
    );
    assert_eq!(
        last_open.dynamic_range_mode,
        i32::from(DynamicRangeMode::SDR_8_BIT.as_u8())
    );
}

#[test]
fn clipboard_repeats_previous_remote_value_after_local_change() {
    let (mut host, mut engine, clock) = session_pair_with_caps();
    drive_to_streaming(&mut host, &mut engine);

    let received = Arc::new(Mutex::new(Vec::<String>::new()));
    let received_cb = Arc::clone(&received);
    engine.set_clipboard_callback(Some(Arc::new(move |text| {
        received_cb.lock().unwrap().push(text.to_owned());
    })));

    // PC -> tablet "A" (delivered)
    assert_eq!(host.send_clipboard_text("A"), ClipboardSendStatus::Sent);
    host.pump();
    engine.pump();
    assert_eq!(*received.lock().unwrap(), vec!["A".to_owned()]);

    // Tablet -> PC "B" (invalidates inbound dedup)
    assert_eq!(
        engine.send_clipboard_text("B"),
        ClipboardOutgoingDecision::Send
    );
    engine.pump();
    host.pump();

    // Advance past 1500ms echo-guard window; PC -> tablet "A" must be delivered again!
    clock.advance_ns(2_000_000_000);
    assert_eq!(host.send_clipboard_text("A"), ClipboardSendStatus::Sent);
    host.pump();
    engine.pump();
    assert_eq!(
        *received.lock().unwrap(),
        vec!["A".to_owned(), "A".to_owned()]
    );
}

#[test]
fn p1_01_hot_switch_8bit_to_main10_ignores_prior_cumulative_counters() {
    let host_to_dev = Rc::new(RefCell::new(Pipe::default()));
    let dev_to_host = Rc::new(RefCell::new(Pipe::default()));
    let clock = Arc::new(ManualClock::new(1_000_000_000));
    let caps = CapabilitySet {
        encoders: vec![VideoEncoder::Hevc],
        pixel_formats: vec![PixelFormat::Nv12, PixelFormat::P010],
        resolutions: vec![DisplayResolution {
            width: 1920,
            height: 1200,
            refresh_hz: 60,
        }],
    };
    let mut host = HostSession::new(
        DirectedIo {
            inbound: Rc::clone(&dev_to_host),
            outbound: Rc::clone(&host_to_dev),
        },
        Arc::clone(&clock),
        HostSessionConfig {
            capabilities: caps.clone(),
            video_stream_id: 0x1111_2222,
            host_capabilities: HostCapabilities {
                host_os: HostOs::MacOS,
                trackpad_backend: TrackpadBackend::NativeVirtualHid,
                input_capabilities: K_INPUT_CAP_COLOR_PROFILE | K_INPUT_CAP_HDR10,
            },
            ..HostSessionConfig::default()
        },
        NoopHostBoundary,
    );
    let mut engine = MobileEngine::new(
        DirectedIo {
            inbound: host_to_dev,
            outbound: dev_to_host,
        },
        Arc::clone(&clock),
        DeviceSessionConfig {
            capabilities: caps,
            session_nonce: 0xabcd_1001,
            supports_clipboard_sync: true,
            ..DeviceSessionConfig::default()
        },
        ControllableP010Decoder::default(),
        FakeAudioOutput::default(),
        None,
    );
    unsafe {
        engine.set_surface(0x4444usize as *mut c_void).unwrap();
    }
    engine.set_client_hdr_capabilities(true, true, "c2.test.hevc.decoder");

    host.start();
    engine.start();
    for _ in 0..6 {
        engine.pump();
        host.pump();
    }
    assert_eq!(
        host.send_video_frame(&[0, 0, 0, 1, 0x40, 0x01], 1000, true),
        VideoSendStatus::Sent
    );
    host.pump();
    engine.pump();
    assert_eq!(engine.session().state(), SessionState::Streaming);
    assert!(
        !engine
            .session()
            .boundary()
            .decoder()
            .opens
            .last()
            .unwrap()
            .is_10bit
    );

    // Simulate 8-bit session accumulating 10,000 rendered frames AND 5 prior errors
    // (like HarmonyOS VideoDecoder's cumulative lifetime counters).
    {
        let dec = engine.session_mut().boundary_mut().decoder_mut();
        dec.rendered = 10_000;
        dec.errors = 5;
    }
    engine.pump();
    assert!(!engine.snapshot().runtime_main10_fallback);

    // Hot-switch Host stream to 10-bit P010 (cumulative counters remain 10_000 / 5!).
    assert_eq!(
        host.reconfigure(
            deskmate_protocol::protocol::StreamProfile {
                pixel_format: PixelFormat::P010,
                ..host.negotiated_stream().unwrap().profile
            },
            2,
            0x1111_2223,
        ),
        SessionCommandStatus::Ok
    );
    for _ in 0..6 {
        host.pump();
        engine.pump();
    }
    assert!(
        engine
            .session()
            .boundary()
            .decoder()
            .opens
            .last()
            .unwrap()
            .is_10bit
    );

    // Prior 5 errors from 8-bit MUST NOT falsely trigger Main10 fallback immediately!
    engine.pump();
    assert!(
        !engine.snapshot().runtime_main10_fallback,
        "historical 8-bit error count must not falsely trigger Main10 fallback"
    );

    // 3 NEW errors on the 10-bit stream (with 0 new rendered frames, despite cumulative rendered=10_000)
    // MUST trigger runtime Main10 fallback!
    {
        let dec = engine.session_mut().boundary_mut().decoder_mut();
        dec.errors = 8; // +3 delta errors, +0 delta rendered
    }
    engine.pump();
    assert!(
        engine.snapshot().runtime_main10_fallback,
        "Main10 fallback must trigger when delta_rendered == 0 and delta_errors >= 3 despite prior 8-bit rendered count"
    );
}

#[test]
fn p1_02_live_color_profile_hot_switch_syncs_decoder_in_place_and_reopen() {
    // Subcase A: Backend supports in-place surface color space updates (HarmonyOS).
    let (mut host, mut engine, _clock) =
        p010_session_pair(K_INPUT_CAP_COLOR_PROFILE | K_INPUT_CAP_HDR10, false);
    host.start();
    engine.start();
    for _ in 0..6 {
        engine.pump();
        host.pump();
    }
    assert_eq!(
        host.send_video_frame(&[0, 0, 0, 1, 0x40, 0x01], 1000, true),
        VideoSendStatus::Sent
    );
    host.pump();
    engine.pump();
    let opens_before = engine.session().boundary().decoder().opens.len();

    // Host ACKs Display P3 + HDR10 PQ while streaming — NO surface detach!
    assert_eq!(
        host.send_color_profile(&ColorProfileMessage {
            flags: 0,
            color_mode: ColorProfileMode::DisplayP3,
            dynamic_range_mode: DynamicRangeMode::HDR10_PQ,
        }),
        SessionCommandStatus::Ok
    );
    host.pump();
    engine.pump();
    assert_eq!(
        engine.session().boundary().decoder().color_profile_updates,
        vec![(
            i32::from(ColorProfileMode::DisplayP3 as u8),
            i32::from(DynamicRangeMode::HDR10_PQ.as_u8()),
            true
        )]
    );
    assert_eq!(
        engine.session().boundary().decoder().opens.len(),
        opens_before,
        "in-place backend must not reopen decoder unnecessarily"
    );

    // Subcase B: Backend requires controlled reopen (Android MediaCodec).
    engine
        .session_mut()
        .boundary_mut()
        .decoder_mut()
        .reopen_on_color_change = true;
    assert_eq!(
        host.send_color_profile(&ColorProfileMessage {
            flags: 0,
            color_mode: ColorProfileMode::StandardSrgb,
            dynamic_range_mode: DynamicRangeMode::SDR_10_BIT,
        }),
        SessionCommandStatus::Ok
    );
    host.pump();
    engine.pump();
    engine.pump(); // Flush the IDR request queued while applying the profile.
    host.pump();
    assert_eq!(
        engine.session().boundary().decoder().opens.len(),
        opens_before + 1,
        "reopen-required backend must reopen decoder with updated color config"
    );
    let reopened_cfg = engine.session().boundary().decoder().opens.last().unwrap();
    assert_eq!(
        reopened_cfg.color_mode,
        i32::from(ColorProfileMode::StandardSrgb as u8)
    );
    assert_eq!(
        reopened_cfg.dynamic_range_mode,
        i32::from(DynamicRangeMode::SDR_10_BIT.as_u8())
    );
    assert!(
        host.pending_idr_request().is_some(),
        "controlled reopen on color hot-switch must request fresh IDR"
    );
}

#[test]
fn p1_08_mobile_input_backlog_protects_key_mouse_releases_coalesces_motion_and_resyncs() {
    use deskmate_mobile_engine::OrderedInputQueue;
    use deskmate_protocol::protocol::{
        K_KEY_FLAG_DOWN, K_KEY_FLAG_RELEASE_ALL, K_MOUSE_ACTION_BUTTON_DOWN,
        K_MOUSE_ACTION_BUTTON_UP, K_MOUSE_ACTION_MOVE, K_MOUSE_ACTION_RELEASE_ALL,
        K_MOUSE_ACTION_SCROLL, K_MOUSE_BUTTON_LEFT, K_MOUSE_FLAG_RELATIVE,
    };

    // 1) Coalescing consecutive mouse moves (absolute latest, relative sum) and scroll sum.
    let mut q = OrderedInputQueue::new();
    assert!(q.push_input(InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_MOVE,
        x: 0.1,
        y: 0.2,
        timestamp_us: 1,
        ..InputEvent::default()
    }));
    assert!(q.push_input(InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_MOVE,
        x: 0.8,
        y: 0.9,
        timestamp_us: 2,
        ..InputEvent::default()
    }));
    assert!(q.push_input(InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_MOVE,
        flags: K_MOUSE_FLAG_RELATIVE,
        dx: 3.0,
        dy: -2.0,
        timestamp_us: 3,
        ..InputEvent::default()
    }));
    assert!(q.push_input(InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_MOVE,
        flags: K_MOUSE_FLAG_RELATIVE,
        dx: 4.5,
        dy: 1.5,
        timestamp_us: 4,
        ..InputEvent::default()
    }));
    assert!(q.push_input(InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_SCROLL,
        dx: 1.0,
        dy: -2.0,
        timestamp_us: 5,
        ..InputEvent::default()
    }));
    assert!(q.push_input(InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_SCROLL,
        dx: 0.5,
        dy: -3.0,
        timestamp_us: 6,
        ..InputEvent::default()
    }));
    assert_eq!(q.input_queue_len(), 3);
    let drained: Vec<_> = q
        .drain_ordered()
        .into_iter()
        .map(|item| match item {
            deskmate_mobile_engine::OrderedInputItem::Input(ev) => ev,
            _ => unreachable!(),
        })
        .collect();
    assert!((drained[0].x - 0.8).abs() < 1e-5 && (drained[0].y - 0.9).abs() < 1e-5);
    assert!((drained[1].dx - 7.5).abs() < 1e-5 && (drained[1].dy + 0.5).abs() < 1e-5);
    assert!((drained[2].dx - 1.5).abs() < 1e-5 && (drained[2].dy + 5.0).abs() < 1e-5);

    let movement = InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_MOVE,
        timestamp_us: 7,
        ..InputEvent::default()
    };
    assert!(q.push_input(movement));
    assert!(q.push_text("a".to_owned()));
    assert!(q.push_input(InputEvent {
        timestamp_us: 8,
        ..movement
    }));
    assert!(matches!(
        q.drain_ordered().as_slice(),
        [
            deskmate_mobile_engine::OrderedInputItem::Input(before),
            deskmate_mobile_engine::OrderedInputItem::Text(text),
            deskmate_mobile_engine::OrderedInputItem::Input(after),
        ] if before.timestamp_us == 7 && text == "a" && after.timestamp_us == 8
    ));

    // 2) Under backlog overflow, KeyUp and MouseButtonUp are protected over KeyDown/MouseButtonDown,
    //    and evicting KeyDown/MouseButtonDown raises both key and mouse resync flags.
    let mut q2 = OrderedInputQueue::new();
    let key_up = InputEvent {
        kind: InputKind::Key,
        flags: 0,
        keycode: 0x04,
        timestamp_us: 10,
        ..InputEvent::default()
    };
    let mouse_up = InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_BUTTON_UP,
        keycode: K_MOUSE_BUTTON_LEFT,
        timestamp_us: 11,
        ..InputEvent::default()
    };
    assert!(q2.push_input(key_up));
    assert!(q2.push_input(mouse_up));
    for i in 2..deskmate_mobile_engine::engine_state::MAX_QUEUED_INPUT {
        if i % 2 == 0 {
            assert!(q2.push_input(InputEvent {
                kind: InputKind::Key,
                flags: K_KEY_FLAG_DOWN,
                keycode: 0x04 + (i as u32 % 20),
                timestamp_us: 100 + i as u64,
                ..InputEvent::default()
            }));
        } else {
            assert!(q2.push_input(InputEvent {
                kind: InputKind::Mouse,
                pointer_id: K_MOUSE_ACTION_BUTTON_DOWN,
                keycode: K_MOUSE_BUTTON_LEFT,
                timestamp_us: 100 + i as u64,
                ..InputEvent::default()
            }));
        }
    }
    // Push two more button/key events -> evicts non-terminal KeyDown and MouseButtonDown, keeping KeyUp + MouseButtonUp!
    assert!(q2.push_input(InputEvent {
        kind: InputKind::Key,
        flags: K_KEY_FLAG_DOWN,
        keycode: 0x1E,
        timestamp_us: 900,
        ..InputEvent::default()
    }));
    assert!(q2.push_input(InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_BUTTON_DOWN,
        keycode: K_MOUSE_BUTTON_LEFT,
        timestamp_us: 901,
        ..InputEvent::default()
    }));
    let flags = q2.take_input_resync_flags();
    assert!(
        flags.key,
        "evicted KeyDown must trigger key ReleaseAll resync"
    );
    assert!(
        flags.mouse,
        "evicted MouseButtonDown must trigger mouse ReleaseAll resync"
    );
    let kept: Vec<_> = q2
        .drain_ordered()
        .into_iter()
        .map(|item| match item {
            deskmate_mobile_engine::OrderedInputItem::Input(ev) => ev,
            _ => unreachable!(),
        })
        .collect();
    assert!(kept
        .iter()
        .any(|e| e.timestamp_us == 10 && e.kind == InputKind::Key));
    assert!(kept
        .iter()
        .any(|e| e.timestamp_us == 11 && e.kind == InputKind::Mouse));

    // 3) End-to-end through MobileEngine -> HostSession: key/mouse resync emits Key ReleaseAll + Mouse ReleaseAll.
    let (mut host, mut engine, _clock) = session_pair_with_caps();
    drive_to_streaming(&mut host, &mut engine);
    for i in 0..(deskmate_mobile_engine::engine_state::MAX_QUEUED_INPUT + 2) {
        engine.send_input(InputEvent {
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
                0x04
            } else {
                K_MOUSE_BUTTON_LEFT
            },
            timestamp_us: 1000 + i as u64,
            ..InputEvent::default()
        });
    }
    engine.pump();
    host.pump();
    let host_events = host.take_input_events();
    assert!(
        host_events
            .iter()
            .any(|e| e.kind == InputKind::Key && (e.flags & K_KEY_FLAG_RELEASE_ALL) != 0),
        "MobileEngine must emit Key ReleaseAll on key eviction"
    );
    assert!(
        host_events
            .iter()
            .any(|e| e.kind == InputKind::Mouse && e.pointer_id == K_MOUSE_ACTION_RELEASE_ALL),
        "MobileEngine must emit Mouse ReleaseAll on mouse eviction"
    );
}
