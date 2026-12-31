use std::cell::RefCell;
use std::collections::VecDeque;
use std::ffi::c_void;
use std::rc::Rc;
use std::sync::Arc;

use deskmate_mobile_engine::engine_state::MAX_QUEUED_INPUT;
use deskmate_mobile_engine::{
    AudioOutputBackend, MobileEngine, OrderedInputItem, OrderedInputQueue, VideoDecoderBackend,
    VideoDecoderConfig,
};
use deskmate_protocol::host_session::HostSession;
use deskmate_protocol::io::{ByteIo, IoResult, ManualClock};
use deskmate_protocol::protocol::{
    CapabilitySet, DisplayResolution, InputEvent, InputKind, PixelFormat, VideoEncoder,
    K_INPUT_FLAG_FRAME_COMMIT, K_INPUT_FLAG_MULTI_TOUCH_FRAME, K_KEY_FLAG_DOWN,
    K_KEY_FLAG_RELEASE_ALL,
};
use deskmate_protocol::session::{
    DeviceSessionConfig, HostSessionConfig, NoopHostBoundary, SessionState,
};

#[derive(Debug, Default)]
struct Pipe {
    bytes: VecDeque<u8>,
}

#[derive(Clone)]
struct DirectedIo {
    inbound: Rc<RefCell<Pipe>>,
    outbound: Rc<RefCell<Pipe>>,
    max_read: Option<usize>,
}

impl DirectedIo {
    fn new(inbound: Rc<RefCell<Pipe>>, outbound: Rc<RefCell<Pipe>>) -> Self {
        Self {
            inbound,
            outbound,
            max_read: None,
        }
    }
}

impl ByteIo for DirectedIo {
    fn read(&mut self, destination: &mut [u8]) -> IoResult {
        let mut pipe = self.inbound.borrow_mut();
        if pipe.bytes.is_empty() {
            return IoResult::would_block();
        }
        let cap = self.max_read.unwrap_or(destination.len());
        let amount = destination.len().min(pipe.bytes.len()).min(cap);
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
struct NoopDecoder;

impl VideoDecoderBackend for NoopDecoder {
    unsafe fn open(
        &mut self,
        _config: &VideoDecoderConfig,
        _window: *mut c_void,
    ) -> Result<(), String> {
        Ok(())
    }
    unsafe fn set_surface(&mut self, _window: *mut c_void) -> Result<(), String> {
        Ok(())
    }
    fn push(&mut self, _access_unit: &[u8], _pts_us: i64, _keyframe: bool) -> bool {
        true
    }
    fn pump(&mut self) {}
    fn flush(&mut self) -> Result<(), String> {
        Ok(())
    }
    fn close(&mut self) {}
    fn consume_keyframe_request(&mut self) -> bool {
        false
    }
    fn is_open(&self) -> bool {
        true
    }
}

#[derive(Default)]
struct NoopAudio;

impl AudioOutputBackend for NoopAudio {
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

fn capabilities() -> CapabilitySet {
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

fn drive_to_streaming(
    host: &mut HostSession<DirectedIo, Arc<ManualClock>, NoopHostBoundary>,
    engine: &mut MobileEngine<DirectedIo, Arc<ManualClock>, NoopDecoder, NoopAudio>,
) {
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
}

fn make_mt_pair(kind0: InputKind, kind1: InputKind, ts: u64) -> [InputEvent; 2] {
    [
        InputEvent {
            kind: kind0,
            pointer_id: 0,
            flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME,
            x: 0.2,
            y: 0.3,
            timestamp_us: ts,
            ..InputEvent::default()
        },
        InputEvent {
            kind: kind1,
            pointer_id: 1,
            flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME | K_INPUT_FLAG_FRAME_COMMIT,
            x: 0.6,
            y: 0.7,
            timestamp_us: ts,
            ..InputEvent::default()
        },
    ]
}

fn assert_no_split_multitouch_frames(events: &[InputEvent]) {
    let mut in_mt_frame = false;
    let mut frame_ts = 0u64;
    for (idx, ev) in events.iter().enumerate() {
        let is_mt = (ev.flags & K_INPUT_FLAG_MULTI_TOUCH_FRAME) != 0;
        let is_commit = (ev.flags & K_INPUT_FLAG_FRAME_COMMIT) != 0;
        if is_mt {
            if in_mt_frame {
                assert_eq!(
                    ev.timestamp_us, frame_ts,
                    "interleaved MT frame at index {idx}: expected ts={frame_ts}, got {}",
                    ev.timestamp_us
                );
            } else {
                in_mt_frame = true;
                frame_ts = ev.timestamp_us;
            }
            if is_commit {
                in_mt_frame = false;
            }
        } else {
            assert!(
                !in_mt_frame,
                "non-MT event ({:?}) arrived before FRAME_COMMIT for ts={frame_ts} at index {idx}",
                ev.kind
            );
        }
    }
    assert!(
        !in_mt_frame,
        "stream ended mid multi-touch frame (ts={frame_ts}) without FRAME_COMMIT"
    );
}

#[test]
fn push_input_frame_exact_255_plus_2_boundary_never_splits() {
    // Case 1: Coalescable 2-event MT frame at 255/256 -> rejected whole, never split.
    let mut q = OrderedInputQueue::new();
    for i in 0..255u64 {
        assert!(q.push_input(InputEvent {
            kind: InputKind::TouchMove,
            x: i as f32,
            timestamp_us: 1000 + i,
            ..InputEvent::default()
        }));
    }
    assert_eq!(q.input_queue_len(), MAX_QUEUED_INPUT - 1);
    let move_pair = make_mt_pair(InputKind::TouchMove, InputKind::TouchMove, 9999);
    assert_eq!(q.push_input_frame(&move_pair), 0);
    assert_eq!(q.input_queue_len(), MAX_QUEUED_INPUT - 1);
    assert_eq!(q.input_rejected(), 2);
    assert!(!q.take_input_resync_pending());
    let drained: Vec<InputEvent> = q
        .drain_ordered()
        .into_iter()
        .map(|item| match item {
            OrderedInputItem::Input(ev) => ev,
            OrderedInputItem::Text(t) => panic!("unexpected text {t}"),
        })
        .collect();
    assert_no_split_multitouch_frames(&drained);
    assert!(drained.iter().all(|e| e.timestamp_us != 9999));

    // Case 2: Critical 2-event [TouchDown, TouchMove+COMMIT] over 255 TouchMove ->
    // evicts oldest coalescable event(s), inserts whole frame, no resync required.
    let mut q2 = OrderedInputQueue::new();
    for i in 0..255u64 {
        assert!(q2.push_input(InputEvent {
            kind: InputKind::TouchMove,
            x: i as f32,
            timestamp_us: 2000 + i,
            ..InputEvent::default()
        }));
    }
    let crit_pair = make_mt_pair(InputKind::TouchDown, InputKind::TouchMove, 8888);
    assert_eq!(q2.push_input_frame(&crit_pair), 2);
    assert_eq!(q2.input_queue_len(), MAX_QUEUED_INPUT);
    assert!(!q2.take_input_resync_pending());
    let drained2: Vec<InputEvent> = q2
        .drain_ordered()
        .into_iter()
        .map(|item| match item {
            OrderedInputItem::Input(ev) => ev,
            OrderedInputItem::Text(t) => panic!("unexpected text {t}"),
        })
        .collect();
    assert_no_split_multitouch_frames(&drained2);
    let added: Vec<_> = drained2.iter().filter(|e| e.timestamp_us == 8888).collect();
    assert_eq!(added.len(), 2);

    // Case 3: Critical 2-event frame over 255 non-coalescable Keys -> evicts oldest Key,
    // marks input_resync_pending, inserts whole frame atomically.
    let mut q3 = OrderedInputQueue::new();
    for i in 0..255u64 {
        assert!(q3.push_input(InputEvent {
            kind: InputKind::Key,
            flags: K_KEY_FLAG_DOWN,
            keycode: 0x04 + (i as u32 % 20),
            timestamp_us: 3000 + i,
            ..InputEvent::default()
        }));
    }
    assert_eq!(q3.push_input_frame(&crit_pair), 2);
    assert_eq!(q3.input_queue_len(), MAX_QUEUED_INPUT);
    assert!(q3.take_input_resync_pending());
    assert!(!q3.take_input_resync_pending());
    let drained3: Vec<InputEvent> = q3
        .drain_ordered()
        .into_iter()
        .map(|item| match item {
            OrderedInputItem::Input(ev) => ev,
            OrderedInputItem::Text(t) => panic!("unexpected text {t}"),
        })
        .collect();
    assert_no_split_multitouch_frames(&drained3);
    assert_eq!(
        drained3.iter().filter(|e| e.timestamp_us == 8888).count(),
        2
    );
}

#[test]
fn push_input_frame_unterminated_mt_does_not_swallow_following_non_mt() {
    let mut q = OrderedInputQueue::new();
    // Inject a single unterminated MT event followed by a critical Key, then fill with moves.
    assert!(q.push_input(InputEvent {
        kind: InputKind::TouchMove,
        pointer_id: 0,
        flags: K_INPUT_FLAG_MULTI_TOUCH_FRAME,
        timestamp_us: 10,
        ..InputEvent::default()
    }));
    assert!(q.push_input(InputEvent {
        kind: InputKind::Key,
        keycode: 0x28,
        timestamp_us: 20,
        ..InputEvent::default()
    }));
    for i in 0..254u64 {
        assert!(q.push_input(InputEvent {
            kind: InputKind::TouchMove,
            timestamp_us: 100 + i,
            ..InputEvent::default()
        }));
    }
    assert_eq!(q.input_queue_len(), MAX_QUEUED_INPUT);
    // Incoming TouchUp evicts the oldest coalescable MT frame (ts=10), NOT the Key (ts=20).
    assert!(q.push_input(InputEvent {
        kind: InputKind::TouchUp,
        pointer_id: 0,
        timestamp_us: 999,
        ..InputEvent::default()
    }));
    let drained: Vec<InputEvent> = q
        .drain_ordered()
        .into_iter()
        .map(|item| match item {
            OrderedInputItem::Input(ev) => ev,
            OrderedInputItem::Text(t) => panic!("unexpected text {t}"),
        })
        .collect();
    assert!(drained.iter().all(|e| e.timestamp_us != 10));
    assert!(drained
        .iter()
        .any(|e| e.timestamp_us == 20 && e.kind == InputKind::Key));
    assert!(drained
        .iter()
        .any(|e| e.timestamp_us == 999 && e.kind == InputKind::TouchUp));
}

#[test]
fn engine_send_input_frame_emits_resync_and_complete_wire_frames() {
    let clock = Arc::new(ManualClock::new(1_000_000));
    let host_to_device = Rc::new(RefCell::new(Pipe::default()));
    let device_to_host = Rc::new(RefCell::new(Pipe::default()));

    let mut host = HostSession::new(
        DirectedIo {
            inbound: Rc::clone(&device_to_host),
            outbound: Rc::clone(&host_to_device),
            max_read: Some(64),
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
        DirectedIo::new(host_to_device, Rc::clone(&device_to_host)),
        Arc::clone(&clock),
        DeviceSessionConfig {
            session_nonce: 0x5566_7788,
            capabilities: capabilities(),
            ..DeviceSessionConfig::default()
        },
        NoopDecoder,
        NoopAudio,
        None,
    );
    unsafe {
        engine.set_surface(0x1234usize as *mut c_void).unwrap();
    }
    drive_to_streaming(&mut host, &mut engine);

    // Fill engine queue with 255 Keys, then push a 2-event critical MT frame.
    for i in 0..255u64 {
        assert!(engine.send_input(InputEvent {
            kind: InputKind::Key,
            flags: K_KEY_FLAG_DOWN,
            keycode: 0x04 + (i as u32 % 16),
            timestamp_us: 100 + i,
            ..InputEvent::default()
        }));
    }
    let crit_pair = make_mt_pair(InputKind::TouchDown, InputKind::TouchMove, 7777);
    assert_eq!(engine.send_input_frame(&crit_pair), 2);

    // Overflowing coalescable 2-event frame must be rejected cleanly without splitting.
    let overflow_move = make_mt_pair(InputKind::TouchMove, InputKind::TouchMove, 6666);
    assert_eq!(engine.send_input_frame(&overflow_move), 0);

    // Pump engine until both the deferred resync tick and the 256 queued events flush.
    let mut received = Vec::new();
    for _ in 0..4 {
        engine.pump();
        for _ in 0..256 {
            host.pump();
            received.extend(host.take_input_events());
            if device_to_host.borrow().bytes.is_empty() {
                break;
            }
        }
    }
    assert!(
        device_to_host.borrow().bytes.is_empty(),
        "expected all outbound wire bytes drained"
    );
    assert_eq!(received.len(), 257);
    assert_eq!(
        received[0].kind,
        InputKind::Key,
        "evicting a keyboard event must reset keys before replay"
    );
    assert_ne!(received[0].flags & K_KEY_FLAG_RELEASE_ALL, 0);
    assert_no_split_multitouch_frames(&received);
    assert!(received.iter().all(|e| e.timestamp_us != 6666));
    assert_eq!(
        received.iter().filter(|e| e.timestamp_us == 7777).count(),
        2
    );
}
