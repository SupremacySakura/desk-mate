#![cfg(unix)]

use std::collections::VecDeque;
use std::ffi::{c_int, c_void};
use std::io::Read;
use std::os::unix::net::UnixStream;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use deskmate_mobile_engine::{
    AudioOutputBackend, MobileSessionRuntime, NoopMicCapturer, RuntimeDeviceConfigC,
    SystemMonotonicClock, VideoDecoderBackend, VideoDecoderConfig,
};
use deskmate_protocol::host_session::HostSession;
use deskmate_protocol::io::{ByteIo, IoResult};
use deskmate_protocol::protocol::{
    CapabilitySet, ClientPlatform, DisplayResolution, HostCapabilities, PixelFormat, VideoEncoder,
};
use deskmate_protocol::session::{
    HostSessionConfig, NoopHostBoundary, SessionState, VideoSendStatus,
};

const AF_UNIX: c_int = 1;
const SOCK_DGRAM: c_int = 2;
const F_GETFL: c_int = 3;
const F_SETFL: c_int = 4;
#[cfg(target_os = "macos")]
const O_NONBLOCK: c_int = 4;
#[cfg(not(target_os = "macos"))]
const O_NONBLOCK: c_int = 0o4000;
#[cfg(target_os = "macos")]
const EAGAIN: c_int = 35;
#[cfg(not(target_os = "macos"))]
const EAGAIN: c_int = 11;
#[cfg(target_os = "macos")]
const ENOBUFS: c_int = 55;
#[cfg(not(target_os = "macos"))]
const ENOBUFS: c_int = 105;

extern "C" {
    fn socketpair(domain: c_int, kind: c_int, protocol: c_int, fds: *mut c_int) -> c_int;
    fn fcntl(fd: c_int, cmd: c_int, ...) -> c_int;
    fn recv(fd: c_int, buf: *mut c_void, len: usize, flags: c_int) -> isize;
    fn send(fd: c_int, buf: *const c_void, len: usize, flags: c_int) -> isize;
    fn close(fd: c_int) -> c_int;
}

#[derive(Default)]
struct NullDecoder {
    frames: Arc<Mutex<Vec<usize>>>,
}

impl VideoDecoderBackend for NullDecoder {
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

    fn push(&mut self, data: &[u8], _pts_us: i64, _keyframe: bool) -> bool {
        self.frames
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .push(data.len());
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
        true
    }
}

#[derive(Default)]
struct NullAudio;

impl AudioOutputBackend for NullAudio {
    fn open(&mut self, _sample_rate_hz: u32, _channels: u8) -> bool {
        true
    }

    fn push(&mut self, _data: &[u8]) {}

    fn reset_buffer(&mut self) {}

    fn close(&mut self) {}

    fn is_open(&self) -> bool {
        true
    }
}

struct DatagramHostIo {
    fd: c_int,
    rx: VecDeque<u8>,
}

impl DatagramHostIo {
    fn chunk_len(len: usize) -> usize {
        let mut chunk = len.min(2048);
        if chunk >= 512 && chunk % 512 == 0 {
            chunk -= 64;
        }
        chunk
    }
}

impl ByteIo for DatagramHostIo {
    fn read(&mut self, destination: &mut [u8]) -> IoResult {
        if self.rx.is_empty() {
            let mut buffer = [0u8; 16 * 1024];
            let n = unsafe { recv(self.fd, buffer.as_mut_ptr().cast(), buffer.len(), 0) };
            if n > 0 {
                self.rx.extend(&buffer[..n as usize]);
            } else if n == 0 {
                return IoResult::closed();
            } else {
                let err = std::io::Error::last_os_error().raw_os_error().unwrap_or(0);
                return if err == EAGAIN {
                    IoResult::would_block()
                } else {
                    IoResult::error()
                };
            }
        }
        let take = destination.len().min(self.rx.len());
        for slot in &mut destination[..take] {
            *slot = self.rx.pop_front().unwrap();
        }
        IoResult::ok(take)
    }

    fn write(&mut self, source: &[u8]) -> IoResult {
        let chunk = Self::chunk_len(source.len());
        let n = unsafe { send(self.fd, source.as_ptr().cast(), chunk, 0) };
        if n >= 0 {
            IoResult::ok(n as usize)
        } else {
            let err = std::io::Error::last_os_error().raw_os_error().unwrap_or(0);
            if err == EAGAIN || err == ENOBUFS {
                IoResult::would_block()
            } else {
                IoResult::error()
            }
        }
    }
}

#[test]
fn aoa_datagram_real_mobile_config_reaches_streaming() {
    let mut fds = [-1; 2];
    assert_eq!(
        unsafe { socketpair(AF_UNIX, SOCK_DGRAM, 0, fds.as_mut_ptr()) },
        0
    );
    for fd in fds {
        let flags = unsafe { fcntl(fd, F_GETFL, 0) };
        assert!(flags >= 0);
        assert!(unsafe { fcntl(fd, F_SETFL, flags | O_NONBLOCK) } >= 0);
    }

    let stop = Arc::new(AtomicBool::new(false));
    let host_stop = Arc::clone(&stop);
    let host_fd = fds[0];
    let host = thread::spawn(move || {
        const IDR_LEN: usize = 40 * 1024;
        let mut host = HostSession::new(
            DatagramHostIo {
                fd: host_fd,
                rx: VecDeque::new(),
            },
            SystemMonotonicClock::new(),
            HostSessionConfig {
                capabilities: CapabilitySet {
                    encoders: vec![VideoEncoder::Hevc, VideoEncoder::H264],
                    pixel_formats: vec![PixelFormat::Nv12],
                    resolutions: vec![DisplayResolution {
                        width: 2800,
                        height: 1840,
                        refresh_hz: 120,
                    }],
                },
                video_stream_id: 0x1020_3040,
                initial_config_id: 0x1020_3041,
                accept_device_resolution: true,
                host_capabilities: HostCapabilities::default(),
                limits: deskmate_protocol::session::SessionLimits {
                    video_fragment_payload: 12 * 1024,
                    ..deskmate_protocol::session::SessionLimits::default()
                },
                ..HostSessionConfig::default()
            },
            NoopHostBoundary,
        );
        host.start();
        let mut sent_idr = false;
        while !host_stop.load(Ordering::Acquire) {
            if !sent_idr && host.state() == SessionState::Streaming {
                assert_eq!(
                    host.send_video_frame(&vec![0x26; IDR_LEN], 1_000, true),
                    VideoSendStatus::Sent
                );
                sent_idr = true;
            }
            host.pump();
            thread::sleep(Duration::from_millis(2));
        }
        let failure = host.failure();
        host.stop();
        unsafe { close(host_fd) };
        failure
    });

    let decoder_frames = Arc::new(Mutex::new(Vec::new()));
    let mut runtime = MobileSessionRuntime::new(
        NullDecoder {
            frames: Arc::clone(&decoder_frames),
        },
        NullAudio,
        NoopMicCapturer::default(),
    );
    let config = runtime.build_session_config(RuntimeDeviceConfigC {
        width: 2800,
        height: 1840,
        refresh_hz: 120,
        client_platform: ClientPlatform::Android as u8,
        supports_hevc: true,
        supports_p010: false,
        supports_clipboard_sync: true,
        supports_readiness_feedback: true,
        supports_input_share: false,
    });
    runtime.start_usb(fds[1], config).expect("start_usb");
    let deadline = Instant::now() + Duration::from_secs(4);
    while Instant::now() < deadline {
        let snapshot = runtime.snapshot_json();
        if snapshot.contains("\"session\":\"streaming\"")
            && !decoder_frames
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .is_empty()
        {
            break;
        }
        thread::sleep(Duration::from_millis(5));
    }
    let snapshot = runtime.snapshot_json();
    stop.store(true, Ordering::Release);
    runtime.stop();
    let host_failure = host.join().expect("host thread");
    unsafe { close(fds[1]) };
    assert_eq!(host_failure, None);
    assert!(
        snapshot.contains("\"session\":\"streaming\""),
        "AOA handshake or first IDR stalled: {snapshot}"
    );
    assert!(!snapshot.contains("\"txBytes\":0,"), "{snapshot}");
    assert_eq!(
        decoder_frames
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .as_slice(),
        &[40 * 1024]
    );
}

#[test]
fn usb_disconnect_after_hello_reports_io_failure() {
    let (mut host, device) = UnixStream::pair().expect("USB socket pair");
    host.set_read_timeout(Some(Duration::from_secs(2)))
        .expect("set read timeout");
    let mut runtime = MobileSessionRuntime::new(
        NullDecoder::default(),
        NullAudio,
        NoopMicCapturer::default(),
    );
    let config = runtime.build_session_config(RuntimeDeviceConfigC::default());
    runtime
        .start_usb_owned(device.into(), config)
        .expect("start USB");
    let mut header = [0; 32];
    host.read_exact(&mut header).expect("read client hello");
    assert_eq!(&header[..2], b"DM");
    drop(host);

    let deadline = Instant::now() + Duration::from_secs(2);
    while runtime.is_usb_running() && Instant::now() < deadline {
        thread::sleep(Duration::from_millis(5));
    }
    assert!(!runtime.is_usb_running(), "USB worker did not exit");
    let snapshot = runtime.snapshot_json();
    assert!(snapshot.contains("\"failure\":\"io_error\""), "{snapshot}");
    assert!(!snapshot.contains("\"txBytes\":0,"), "{snapshot}");
}

#[test]
fn usb_auto_rebuilds_with_fresh_nonce_after_peer_reconnect() {
    let mut fds = [-1; 2];
    assert_eq!(
        unsafe { socketpair(AF_UNIX, SOCK_DGRAM, 0, fds.as_mut_ptr()) },
        0
    );
    for fd in fds {
        let flags = unsafe { fcntl(fd, F_GETFL, 0) };
        assert!(flags >= 0);
        assert!(unsafe { fcntl(fd, F_SETFL, flags | O_NONBLOCK) } >= 0);
    }

    let stop = Arc::new(AtomicBool::new(false));
    let host_stop = Arc::clone(&stop);
    let host_fd = fds[0];
    let seen_nonces = Arc::new(Mutex::new(Vec::<u32>::new()));
    let seen_nonces_bg = Arc::clone(&seen_nonces);

    let host = thread::spawn(move || {
        let make_host = |fd: c_int| {
            HostSession::new(
                DatagramHostIo {
                    fd,
                    rx: VecDeque::new(),
                },
                SystemMonotonicClock::new(),
                HostSessionConfig {
                    capabilities: CapabilitySet {
                        encoders: vec![VideoEncoder::Hevc, VideoEncoder::H264],
                        pixel_formats: vec![PixelFormat::Nv12],
                        resolutions: vec![DisplayResolution {
                            width: 1920,
                            height: 1200,
                            refresh_hz: 60,
                        }],
                    },
                    video_stream_id: 0x3344_5566,
                    initial_config_id: 0x3344_5567,
                    accept_device_resolution: true,
                    host_capabilities: HostCapabilities::default(),
                    ..HostSessionConfig::default()
                },
                NoopHostBoundary,
            )
        };

        let mut host = make_host(host_fd);
        host.start();
        let mut first_nonce_recorded = false;
        let mut triggered_reconnect = false;
        let mut sent_idr = false;
        let mut second_nonce_recorded = false;

        while !host_stop.load(Ordering::Acquire) {
            host.pump();
            if !triggered_reconnect && host.session_nonce() != 0 {
                if !first_nonce_recorded {
                    seen_nonces_bg
                        .lock()
                        .unwrap_or_else(|e| e.into_inner())
                        .push(host.session_nonce());
                    first_nonce_recorded = true;
                }
                if host.state() == SessionState::Streaming {
                    // Send a recoverable non-hangup PeerReconnect error frame to force rebuild.
                    let nonce = host.session_nonce();
                    let ctrl = deskmate_protocol::protocol::ControlMessage {
                        opcode: deskmate_protocol::protocol::ControlOpcode::ProtocolError,
                        proto_rev: deskmate_protocol::protocol::K_PROTOCOL_REVISION,
                        config_id: 0,
                        body: vec![deskmate_protocol::session::SessionFailure::PeerReconnect as u8],
                    };
                    let payload = deskmate_protocol::protocol::encode_control_payload(&ctrl)
                        .expect("encode PeerReconnect control");
                    let header = deskmate_protocol::protocol::Header {
                        magic: *b"DM",
                        version: deskmate_protocol::protocol::K_WIRE_VERSION,
                        msg_type: deskmate_protocol::protocol::MessageType::Control as u8,
                        flags: 0,
                        fragment_index: 0,
                        fragment_total: 1,
                        session_nonce: nonce,
                        video_stream_id: 0,
                        seq: 9999,
                        payload_len: payload.len() as u32,
                        timestamp_us: 0,
                    };
                    let hdr_bytes = deskmate_protocol::protocol::encode_header(&header);
                    let mut wire = Vec::with_capacity(hdr_bytes.len() + payload.len());
                    wire.extend_from_slice(&hdr_bytes);
                    wire.extend_from_slice(&payload);
                    host.stop();
                    let _ = unsafe { send(host_fd, wire.as_ptr().cast(), wire.len(), 0) };
                    triggered_reconnect = true;
                    host = make_host(host_fd);
                    host.start();
                    continue;
                }
            } else if triggered_reconnect && host.session_nonce() != 0 {
                if !second_nonce_recorded {
                    seen_nonces_bg
                        .lock()
                        .unwrap_or_else(|e| e.into_inner())
                        .push(host.session_nonce());
                    second_nonce_recorded = true;
                }
                if !sent_idr && host.state() == SessionState::Streaming {
                    let _ = host.send_video_frame(&vec![0x26; 4096], 2_000, true);
                    sent_idr = true;
                }
            }
            thread::sleep(Duration::from_millis(2));
        }
        host.stop();
        unsafe { close(host_fd) };
    });

    let decoder_frames = Arc::new(Mutex::new(Vec::new()));
    let mut runtime = MobileSessionRuntime::new(
        NullDecoder {
            frames: Arc::clone(&decoder_frames),
        },
        NullAudio,
        NoopMicCapturer::default(),
    );
    let config = runtime.build_session_config(RuntimeDeviceConfigC {
        width: 1920,
        height: 1200,
        refresh_hz: 60,
        client_platform: ClientPlatform::Android as u8,
        supports_hevc: true,
        supports_p010: false,
        supports_clipboard_sync: true,
        supports_readiness_feedback: true,
        supports_input_share: false,
    });
    runtime.start_usb(fds[1], config).expect("start_usb");

    let deadline = Instant::now() + Duration::from_secs(5);
    while Instant::now() < deadline {
        let nonces_len = seen_nonces.lock().unwrap_or_else(|e| e.into_inner()).len();
        let frames_len = decoder_frames
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .len();
        if nonces_len >= 2 && frames_len >= 1 {
            break;
        }
        thread::sleep(Duration::from_millis(10));
    }

    let snapshot = runtime.snapshot_json();
    stop.store(true, Ordering::Release);
    runtime.stop();
    host.join().expect("host thread");
    unsafe { close(fds[1]) };

    let nonces = seen_nonces
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .clone();
    assert!(
        nonces.len() >= 2,
        "expected automatic USB rebuild after PeerReconnect, got nonces={nonces:?}, snap={snapshot}"
    );
    assert_ne!(nonces[0], 0);
    assert_ne!(nonces[1], 0);
    assert_ne!(
        nonces[0], nonces[1],
        "expected fresh session_nonce across rebuild: {nonces:?}"
    );
    assert!(
        !decoder_frames
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .is_empty(),
        "rebuilt USB session did not deliver video frame: {snapshot}"
    );
}
