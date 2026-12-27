use std::cell::RefCell;
use std::rc::Rc;
use std::sync::Arc;

use deskmate_protocol::device_session::DeviceSession;
use deskmate_protocol::host_session::HostSession;
use deskmate_protocol::io::{ByteIo, IoResult, ManualClock};
use deskmate_protocol::protocol::{
    CapabilitySet, ClientPlatform, DisplayResolution, InputEvent, InputKind, PixelFormat,
    StreamProfile, VideoEncoder, K_INPUT_CAP_TEXT_INPUT,
};
use deskmate_protocol::session::{
    DeviceSessionConfig, HostSessionConfig, NoopDeviceBoundary, NoopHostBoundary,
    SessionCommandStatus, SessionFailure, SessionState, VideoSendStatus,
};

#[derive(Debug)]
struct BytePipe {
    bytes: Vec<u8>,
    read_offset: usize,
    read_chunk_size: usize,
    write_chunk_size: usize,
}

impl BytePipe {
    fn new(read_chunk_size: usize, write_chunk_size: usize) -> Self {
        Self {
            bytes: Vec::new(),
            read_offset: 0,
            read_chunk_size,
            write_chunk_size,
        }
    }

    fn read(&mut self, destination: &mut [u8]) -> IoResult {
        if self.read_offset == self.bytes.len() {
            return IoResult::would_block();
        }
        let amount = destination
            .len()
            .min(self.bytes.len() - self.read_offset)
            .min(self.read_chunk_size);
        destination[..amount]
            .copy_from_slice(&self.bytes[self.read_offset..self.read_offset + amount]);
        self.read_offset += amount;
        IoResult::ok(amount)
    }

    fn write(&mut self, source: &[u8]) -> IoResult {
        let amount = source.len().min(self.write_chunk_size);
        self.bytes.extend_from_slice(&source[..amount]);
        IoResult::ok(amount)
    }
}

#[derive(Clone)]
struct DirectedIo {
    inbound: Rc<RefCell<BytePipe>>,
    outbound: Rc<RefCell<BytePipe>>,
}

impl ByteIo for DirectedIo {
    fn read(&mut self, destination: &mut [u8]) -> IoResult {
        self.inbound.borrow_mut().read(destination)
    }

    fn write(&mut self, source: &[u8]) -> IoResult {
        self.outbound.borrow_mut().write(source)
    }
}

type TestHost = HostSession<DirectedIo, Arc<ManualClock>, NoopHostBoundary>;
type TestDevice = DeviceSession<DirectedIo, Arc<ManualClock>, NoopDeviceBoundary>;

struct SessionPair {
    host: TestHost,
    device: TestDevice,
}

impl SessionPair {
    fn new(host_config: HostSessionConfig, device_config: DeviceSessionConfig) -> Self {
        Self::with_chunk_sizes(host_config, device_config, 16 * 1024, 16 * 1024)
    }

    fn with_chunk_sizes(
        host_config: HostSessionConfig,
        device_config: DeviceSessionConfig,
        read_chunk_size: usize,
        write_chunk_size: usize,
    ) -> Self {
        let host_to_device = Rc::new(RefCell::new(BytePipe::new(
            read_chunk_size,
            write_chunk_size,
        )));
        let device_to_host = Rc::new(RefCell::new(BytePipe::new(
            read_chunk_size,
            write_chunk_size,
        )));
        let clock = Arc::new(ManualClock::default());
        let host_io = DirectedIo {
            inbound: Rc::clone(&device_to_host),
            outbound: Rc::clone(&host_to_device),
        };
        let device_io = DirectedIo {
            inbound: host_to_device,
            outbound: device_to_host,
        };
        Self {
            host: HostSession::new(host_io, Arc::clone(&clock), host_config, NoopHostBoundary),
            device: DeviceSession::new(device_io, clock, device_config, NoopDeviceBoundary, None),
        }
    }

    fn start(&mut self) {
        self.host.start();
        self.device.start();
    }

    fn pump(&mut self) {
        self.device.pump();
        self.host.pump();
    }

    fn drive_to_first_idr(&mut self) {
        self.start();
        for _ in 0..6 {
            self.pump();
        }
        assert_eq!(self.host.state(), SessionState::Streaming);
        assert_eq!(self.device.state(), SessionState::AwaitingFirstIdr);
        assert_eq!(
            self.host
                .send_video_frame(&[0xde, 0xad, 0xbe, 0xef], 1_234, true),
            VideoSendStatus::Sent
        );
        self.host.pump();
        self.device.pump();
        assert_eq!(self.device.state(), SessionState::Streaming);
    }
}

fn host_capabilities() -> CapabilitySet {
    CapabilitySet {
        encoders: vec![VideoEncoder::Hevc, VideoEncoder::H264],
        pixel_formats: vec![PixelFormat::P010, PixelFormat::Nv12],
        resolutions: vec![
            DisplayResolution {
                width: 2560,
                height: 1600,
                refresh_hz: 60,
            },
            DisplayResolution {
                width: 1920,
                height: 1200,
                refresh_hz: 60,
            },
        ],
    }
}

fn device_capabilities() -> CapabilitySet {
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

fn host_config() -> HostSessionConfig {
    HostSessionConfig {
        capabilities: host_capabilities(),
        video_stream_id: 0x1122_3344,
        ..HostSessionConfig::default()
    }
}

fn device_config() -> DeviceSessionConfig {
    DeviceSessionConfig {
        session_nonce: 0xaabb_ccdd,
        capabilities: device_capabilities(),
        client_platform: ClientPlatform::Android,
        ..DeviceSessionConfig::default()
    }
}

#[test]
fn fragmented_handshake_selects_intersection_and_delivers_first_idr() {
    let mut pair = SessionPair::with_chunk_sizes(host_config(), device_config(), 3, 2);
    pair.start();
    assert_eq!(pair.host.state(), SessionState::AwaitingClientHello);
    assert_eq!(pair.device.state(), SessionState::AwaitingPrepare);

    pair.device.pump();
    pair.host.pump();
    assert_eq!(pair.host.state(), SessionState::AwaitingReady);
    pair.device.pump();
    assert_eq!(pair.device.state(), SessionState::AwaitingCommit);
    pair.host.pump();
    assert_eq!(pair.host.state(), SessionState::AwaitingCommitted);
    pair.device.pump();
    assert_eq!(pair.device.state(), SessionState::AwaitingFirstIdr);
    pair.host.pump();
    assert_eq!(pair.host.state(), SessionState::Streaming);

    let expected = StreamProfile {
        encoder: VideoEncoder::H264,
        pixel_format: PixelFormat::Nv12,
        resolution: DisplayResolution {
            width: 1920,
            height: 1200,
            refresh_hz: 60,
        },
    };
    assert_eq!(pair.host.negotiated_stream().unwrap().profile, expected);
    assert_eq!(pair.device.negotiated_stream().unwrap().profile, expected);
    assert_eq!(
        pair.host.negotiated_stream().unwrap().video_stream_id,
        0x1122_3344
    );
    assert_eq!(
        pair.host.send_video_frame(&[0xde, 0xad], 1_234, false),
        VideoSendStatus::IdrRequired
    );
    assert_eq!(
        pair.host
            .send_video_frame(&[0xde, 0xad, 0xbe, 0xef], 1_234, true),
        VideoSendStatus::Sent
    );
    pair.host.pump();
    pair.device.pump();

    assert_eq!(pair.device.state(), SessionState::Streaming);
    let frames = pair.device.take_video_frames();
    assert_eq!(frames.len(), 1);
    assert_eq!(frames[0].payload, [0xde, 0xad, 0xbe, 0xef]);
    assert_eq!(frames[0].header.seq, 1);
    assert_eq!(frames[0].header.session_nonce, 0xaabb_ccdd);
    assert_eq!(frames[0].header.video_stream_id, 0x1122_3344);
}

#[test]
fn empty_capability_intersection_fails_both_ends_explicitly() {
    let mut host_config = host_config();
    host_config.capabilities = device_capabilities();
    let mut device_config = device_config();
    device_config.capabilities = CapabilitySet {
        encoders: vec![VideoEncoder::Hevc],
        pixel_formats: vec![PixelFormat::P010],
        resolutions: vec![DisplayResolution {
            width: 2560,
            height: 1600,
            refresh_hz: 60,
        }],
    };
    let mut pair = SessionPair::new(host_config, device_config);
    pair.start();
    pair.device.pump();
    pair.host.pump();
    assert_eq!(pair.host.state(), SessionState::Failed);
    assert_eq!(
        pair.host.failure(),
        Some(SessionFailure::NoCommonCapabilities)
    );

    pair.device.pump();
    assert_eq!(pair.device.state(), SessionState::Failed);
    assert_eq!(
        pair.device.failure(),
        Some(SessionFailure::NoCommonCapabilities)
    );
}

#[test]
fn text_and_key_input_preserve_wire_order_and_utf8() {
    let mut host_config = host_config();
    host_config.host_capabilities.input_capabilities = K_INPUT_CAP_TEXT_INPUT;
    let mut pair = SessionPair::new(host_config, device_config());
    pair.drive_to_first_idr();
    assert!(pair.device.peer_supports_text_input());

    assert_eq!(pair.device.send_text_input("中"), Ok(true));
    let input = InputEvent {
        kind: InputKind::Key,
        keycode: 0x2a,
        ..InputEvent::default()
    };
    assert_eq!(pair.device.send_input(&input), SessionCommandStatus::Ok);
    assert_eq!(pair.device.send_text_input("文🚀"), Ok(true));
    for _ in 0..6 {
        pair.pump();
    }

    let ordered = pair.host.take_ordered_input_and_text();
    assert_eq!(ordered.len(), 3);
    assert!(ordered[0].is_text);
    assert_eq!(ordered[0].text.text, "中");
    assert!(!ordered[1].is_text);
    assert_eq!(ordered[1].input.kind, InputKind::Key);
    assert_eq!(ordered[1].input.keycode, 0x2a);
    assert!(ordered[2].is_text);
    assert_eq!(ordered[2].text.text, "文🚀");
    assert!(ordered[0].seq < ordered[1].seq && ordered[1].seq < ordered[2].seq);
}

#[test]
fn text_input_requires_negotiated_capability() {
    let mut pair = SessionPair::new(host_config(), device_config());
    pair.drive_to_first_idr();
    assert!(!pair.device.peer_supports_text_input());
    assert!(pair.device.send_text_input("hello").is_err());
    pair.pump();
    assert!(pair.host.take_text_input_messages().is_empty());
    assert_eq!(pair.device.state(), SessionState::Streaming);
}
