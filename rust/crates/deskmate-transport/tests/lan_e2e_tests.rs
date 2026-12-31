use std::fs;
use std::net::Ipv4Addr;
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use deskmate_protocol::device_session::DeviceSession;
use deskmate_protocol::host_session::HostSession;
use deskmate_protocol::io::{MonotonicClock, SteadyClock};
use deskmate_protocol::lan_transport::LanHandshakeMode;
use deskmate_protocol::lan_video::{LanVideoFragmenter, K_DEFAULT_LAN_SHARD_PAYLOAD};
use deskmate_protocol::protocol::{
    AudioCodec, AudioFrame, CapabilitySet, ClientPlatform, DisplayResolution, LanFecMode,
    PixelFormat, VideoEncoder, K_LAN_VIDEO_CONFIG_FLAG_ACK, K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP,
    K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP, K_LAN_VIDEO_CONFIG_FLAG_UDP_AUDIO,
};
use deskmate_protocol::session::{
    DeviceSessionConfig, HostSessionConfig, NoopDeviceBoundary, NoopHostBoundary,
    SessionCommandStatus, SessionState,
};
use deskmate_transport::lan_client_service::{
    discover_lan_hosts_on_port, parse_lan_pairing_uri, probe_lan_host, LanClientError,
    LanClientService, LanClientSession, LanClientTrustStore, LanConnectRequest,
    K_LAN_UDP_BIND_RETRY_DELAY_US, K_LAN_UDP_RENEGOTIATE_BASE_DELAY_US,
};
use deskmate_transport::lan_host_service::{
    format_lan_udp_diagnostics, AcceptedLanPeer, LanHostConfig, LanHostService, LanIdentityStore,
    LanVideoSendOutcome,
};
use deskmate_transport::lan_socket::{
    fill_os_random, is_peer_on_usb_network, is_tailscale_cgnat_ipv4, local_ipv4_interfaces,
    parse_proc_net_arp_usb_peers, LocalIpv4Interface,
};

fn temp_store_path(tag: &str) -> PathBuf {
    let mut rnd = [0u8; 6];
    fill_os_random(&mut rnd).unwrap();
    let hex: String = rnd.iter().map(|b| format!("{b:02x}")).collect();
    std::env::temp_dir().join(format!("deskmate_rs_lan_e2e_{tag}_{hex}.json"))
}

fn spawn_host_loop(
    mut host: LanHostService,
) -> (
    Arc<AtomicBool>,
    Arc<Mutex<Vec<AcceptedLanPeer>>>,
    thread::JoinHandle<()>,
) {
    let stop = Arc::new(AtomicBool::new(false));
    let accepted = Arc::new(Mutex::new(Vec::new()));
    let stop_t = Arc::clone(&stop);
    let accepted_t = Arc::clone(&accepted);
    let handle = thread::spawn(move || {
        while !stop_t.load(Ordering::Acquire) {
            host.pump();
            for peer in host.take_accepted_peers() {
                accepted_t.lock().unwrap().push(peer);
            }
            thread::sleep(Duration::from_millis(2));
        }
        host.stop();
    });
    (stop, accepted, handle)
}

fn wait_for_peer(accepted: &Mutex<Vec<AcceptedLanPeer>>, timeout: Duration) -> AcceptedLanPeer {
    let deadline = Instant::now() + timeout;
    loop {
        if let Some(peer) = accepted.lock().unwrap().pop() {
            return peer;
        }
        assert!(
            Instant::now() < deadline,
            "timed out waiting for accepted peer"
        );
        thread::sleep(Duration::from_millis(5));
    }
}

fn wait_until(mut cond: impl FnMut() -> bool, timeout: Duration, msg: &str) {
    let deadline = Instant::now() + timeout;
    while Instant::now() < deadline {
        if cond() {
            return;
        }
        thread::sleep(Duration::from_millis(5));
    }
    panic!("timed out: {msg}");
}

#[test]
fn host_start_discovery_probe_and_pairing_uri() {
    let host_store = temp_store_path("disc_host");
    let cfg = LanHostConfig {
        host_name: "Studio-Mac".to_string(),
        host_os: "macos".to_string(),
        host_platform: ClientPlatform::Unknown,
        tcp_port: 0,
        udp_port: 0,
        discovery_port: 0,
        identity_store_path: host_store.to_string_lossy().into_owned(),
        allow_loopback: true,
        bind_ip: "127.0.0.1".to_string(),
        spawn_discovery_thread: true,
        ..Default::default()
    };
    let mut host = LanHostService::new(cfg);
    host.start().unwrap();
    let status = host.status();
    assert!(status.running);
    assert_ne!(status.tcp_port, 0);
    assert_ne!(status.discovery_port, 0);
    assert_eq!(status.current_pin.len(), 6);
    assert!(!status.host_fingerprint.is_empty());

    let parsed = parse_lan_pairing_uri(&status.pairing_qr_uri, true).unwrap();
    assert_eq!(parsed.ip, "127.0.0.1");
    assert_eq!(parsed.port, status.tcp_port);
    assert_eq!(parsed.fingerprint_hex, status.host_fingerprint);
    assert_eq!(parsed.name, "Studio-Mac");

    let discovered =
        discover_lan_hosts_on_port(300, status.discovery_port, true, Some("127.0.0.1"), &[]);
    assert_eq!(discovered.len(), 1);
    assert_eq!(discovered[0].ip, "127.0.0.1");
    assert_eq!(discovered[0].tcp_port, status.tcp_port);
    assert_eq!(discovered[0].host_name, "Studio-Mac");
    assert_eq!(discovered[0].os_tag, "macos");
    assert_eq!(discovered[0].fingerprint, status.host_fingerprint);
    assert!(discovered[0].last_seen_ms > 0);

    let probed = probe_lan_host("127.0.0.1", status.tcp_port, 1000, true).unwrap();
    assert_eq!(probed.ip, "127.0.0.1");
    assert_eq!(probed.tcp_port, status.tcp_port);
    assert!(!probed.is_usb_ip);

    // Public address must be rejected by probe and pairing URI parser.
    assert!(probe_lan_host("8.8.8.8", status.tcp_port, 500, false).is_err());
    assert!(parse_lan_pairing_uri(
        "deskmate://pair?v=2&ip=8.8.8.8&port=19820&fp=0123456789abcdef&tok=00112233445566778899aabbccddeeff&name=Evil",
        false
    )
    .is_err());

    host.stop();
    let _ = fs::remove_file(host_store);
}

#[test]
fn qr_pair_persists_trust_replays_rejected_and_trusted_reconnect_succeeds() {
    let host_store = temp_store_path("qr_host");
    let client_store = temp_store_path("qr_client");

    let cfg = LanHostConfig {
        host_name: "PairHost".to_string(),
        tcp_port: 0,
        udp_port: 0,
        discovery_port: 0,
        identity_store_path: host_store.to_string_lossy().into_owned(),
        allow_loopback: true,
        bind_ip: "127.0.0.1".to_string(),
        pbkdf2_iterations: 200,
        spawn_discovery_thread: false,
        ..Default::default()
    };
    let mut host = LanHostService::new(cfg);
    host.start().unwrap();
    let tcp_port = host.tcp_port();
    let host_fp = host.host_fingerprint().to_string();
    let qr_uri = host.pairing_qr_uri();
    assert!(!qr_uri.is_empty());

    let (stop, accepted, host_thread) = spawn_host_loop(host);

    // 1. Pair with one-time QR URI.
    let mut client = LanClientService::new();
    client
        .load_or_create_trust_store(&client_store.to_string_lossy())
        .unwrap();
    let mut qr_req = LanConnectRequest {
        qr_uri: qr_uri.clone(),
        device_name: "MatePad".to_string(),
        client_platform: ClientPlatform::HarmonyOS,
        allow_loopback: true,
        handshake_timeout_ms: 3000,
        ..Default::default()
    };
    assert_eq!(client.connect(&qr_req, None), LanClientError::None);
    let peer = wait_for_peer(&accepted, Duration::from_secs(2));
    assert_eq!(peer.handshake_mode, LanHandshakeMode::FirstPairQr);
    assert_eq!(peer.peer.device_name, "MatePad");
    assert_eq!(client.stats().host_fingerprint, host_fp);

    // Prepare trusted reconnect request from active session before disconnecting.
    let mut reconnect_req = LanConnectRequest {
        allow_loopback: true,
        device_name: "MatePad".to_string(),
        client_platform: ClientPlatform::HarmonyOS,
        handshake_timeout_ms: 3000,
        ..Default::default()
    };
    assert!(client
        .session()
        .prepare_trusted_reconnect(&mut reconnect_req));
    client.disconnect();
    drop(peer);

    // 2. Replaying the same one-time QR token must fail.
    qr_req.device_name = "Replay".to_string();
    assert_ne!(client.connect(&qr_req, None), LanClientError::None);

    // 3. Reload trust store from disk and reconnect as trusted device with no PIN/QR.
    let mut reloaded = LanClientTrustStore::new();
    reloaded.load(&client_store.to_string_lossy()).unwrap();
    assert!(reloaded.find_by_fingerprint(&host_fp).is_some());
    let mut sess = LanClientSession::new();
    assert_eq!(
        sess.connect(reloaded.inner_mut(), &reconnect_req, None),
        LanClientError::None
    );
    let peer2 = wait_for_peer(&accepted, Duration::from_secs(2));
    assert_eq!(peer2.handshake_mode, LanHandshakeMode::TrustedReconnect);
    assert_eq!(peer2.peer_ip, "127.0.0.1");
    assert_eq!(tcp_port, reconnect_req.tcp_port);

    sess.disconnect();
    drop(peer2);
    stop.store(true, Ordering::Release);
    host_thread.join().unwrap();
    let _ = fs::remove_file(host_store);
    let _ = fs::remove_file(client_store);
}

#[test]
fn pin_wrong_attempts_trigger_lockout_then_refresh_succeeds() {
    let host_store = temp_store_path("pin_host");
    let client_store = temp_store_path("pin_client");

    let cfg = LanHostConfig {
        host_name: "PinHost".to_string(),
        tcp_port: 0,
        udp_port: 0,
        discovery_port: 0,
        identity_store_path: host_store.to_string_lossy().into_owned(),
        allow_loopback: true,
        bind_ip: "127.0.0.1".to_string(),
        max_pin_failures: 3,
        pin_cooldown_ns: 60_000_000_000,
        pbkdf2_iterations: 100,
        spawn_discovery_thread: false,
        ..Default::default()
    };
    let mut host = LanHostService::new(cfg);
    host.start().unwrap();
    assert!(host.refresh_pairing_with("246810".to_string(), [0x11; 16]));
    let tcp_port = host.tcp_port();

    let mut store = LanClientTrustStore::new();
    store
        .load_or_create(&client_store.to_string_lossy())
        .unwrap();

    // Drive host directly on a background thread using a channel to request PIN refresh.
    let stop = Arc::new(AtomicBool::new(false));
    let refresh_flag = Arc::new(AtomicBool::new(false));
    let locked_flag = Arc::new(AtomicBool::new(false));
    let accepted = Arc::new(Mutex::new(Vec::new()));
    let stop_t = Arc::clone(&stop);
    let refresh_t = Arc::clone(&refresh_flag);
    let locked_t = Arc::clone(&locked_flag);
    let accepted_t = Arc::clone(&accepted);
    let host_thread = thread::spawn(move || {
        while !stop_t.load(Ordering::Acquire) {
            if refresh_t.swap(false, Ordering::AcqRel) {
                let _ = host.refresh_pairing_with("135790".to_string(), [0x22; 16]);
            }
            host.pump();
            locked_t.store(host.pin_locked(), Ordering::Release);
            for p in host.take_accepted_peers() {
                accepted_t.lock().unwrap().push(p);
            }
            thread::sleep(Duration::from_millis(2));
        }
        host.stop();
    });

    let mut client = LanClientSession::new();
    let wrong_req = LanConnectRequest {
        host_ip: "127.0.0.1".to_string(),
        tcp_port,
        pin: "999999".to_string(),
        device_name: "Phone".to_string(),
        client_platform: ClientPlatform::Android,
        allow_loopback: true,
        handshake_timeout_ms: 3000,
        pbkdf2_iterations: 100,
        ..Default::default()
    };
    for _ in 0..3 {
        let err = client.connect(store.inner_mut(), &wrong_req, None);
        assert_ne!(err, LanClientError::None);
    }

    wait_until(
        || locked_flag.load(Ordering::Acquire),
        Duration::from_secs(2),
        "expected PinAttemptGuard lockout after 3 wrong PINs",
    );

    // Even the old correct PIN must be rejected while locked out.
    let old_ok_req = LanConnectRequest {
        pin: "246810".to_string(),
        ..wrong_req.clone()
    };
    assert_ne!(
        client.connect(store.inner_mut(), &old_ok_req, None),
        LanClientError::None
    );

    // Refresh PIN (note: still within cooldown in real time, so spin a second host
    // with short cooldown to verify refresh + correct PIN end-to-end).
    stop.store(true, Ordering::Release);
    host_thread.join().unwrap();

    let host_store2 = temp_store_path("pin_host2");
    let cfg2 = LanHostConfig {
        host_name: "PinHost2".to_string(),
        tcp_port: 0,
        udp_port: 0,
        discovery_port: 0,
        identity_store_path: host_store2.to_string_lossy().into_owned(),
        allow_loopback: true,
        bind_ip: "127.0.0.1".to_string(),
        pbkdf2_iterations: 100,
        spawn_discovery_thread: false,
        ..Default::default()
    };
    let mut host2 = LanHostService::new(cfg2);
    host2.start().unwrap();
    assert!(host2.refresh_pairing_with("135790".to_string(), [0x33; 16]));
    let port2 = host2.tcp_port();
    let (stop2, accepted2, th2) = spawn_host_loop(host2);

    let ok_req = LanConnectRequest {
        tcp_port: port2,
        pin: "135790".to_string(),
        ..wrong_req
    };
    assert_eq!(
        client.connect(store.inner_mut(), &ok_req, None),
        LanClientError::None
    );
    let peer = wait_for_peer(&accepted2, Duration::from_secs(2));
    assert_eq!(peer.handshake_mode, LanHandshakeMode::FirstPairPin);
    client.disconnect();
    drop(peer);
    stop2.store(true, Ordering::Release);
    th2.join().unwrap();
    let _ = fs::remove_file(host_store);
    let _ = fs::remove_file(host_store2);
    let _ = fs::remove_file(client_store);
}

#[test]
fn encrypted_session_udp_bind_fec_recovery_audio_and_clean_stop() {
    let host_store = temp_store_path("media_host");
    let client_store = temp_store_path("media_client");

    let cfg = LanHostConfig {
        host_name: "MediaHost".to_string(),
        tcp_port: 0,
        udp_port: 0,
        discovery_port: 0,
        identity_store_path: host_store.to_string_lossy().into_owned(),
        allow_loopback: true,
        bind_ip: "127.0.0.1".to_string(),
        pbkdf2_iterations: 100,
        spawn_discovery_thread: false,
        ..Default::default()
    };
    let mut host = LanHostService::new(cfg);
    host.start().unwrap();
    let qr_uri = host.pairing_qr_uri();
    let (stop, accepted, host_thread) = spawn_host_loop(host);

    let mut cstore = LanClientTrustStore::new();
    cstore
        .load_or_create(&client_store.to_string_lossy())
        .unwrap();
    let mut client = LanClientSession::new();
    let req = LanConnectRequest {
        qr_uri,
        device_name: "Tablet".to_string(),
        client_platform: ClientPlatform::HarmonyOS,
        fec_mode: LanFecMode::High,
        allow_loopback: true,
        handshake_timeout_ms: 3000,
        ..Default::default()
    };
    assert_eq!(
        client.connect(cstore.inner_mut(), &req, None),
        LanClientError::None
    );
    let peer = wait_for_peer(&accepted, Duration::from_secs(2));
    let (host_io, udp_sender, _, _, _, _) = peer.into_parts();

    // Move encrypted transports into HostSession & DeviceSession.
    let caps = CapabilitySet {
        encoders: vec![VideoEncoder::H264],
        pixel_formats: vec![PixelFormat::Nv12],
        resolutions: vec![DisplayResolution {
            width: 1920,
            height: 1080,
            refresh_hz: 60,
        }],
    };
    let host_cfg = HostSessionConfig {
        capabilities: caps.clone(),
        video_stream_id: 1,
        ..HostSessionConfig::default()
    };
    let dev_cfg = DeviceSessionConfig {
        session_nonce: client.session_nonce(),
        capabilities: caps,
        client_platform: ClientPlatform::HarmonyOS,
        ..DeviceSessionConfig::default()
    };
    let clock = SteadyClock::new();
    let mut host_session = HostSession::new(host_io, clock.clone(), host_cfg, NoopHostBoundary);
    let client_io = client.take_encrypted_io().unwrap();
    let mut device_session =
        DeviceSession::new(client_io, clock.clone(), dev_cfg, NoopDeviceBoundary, None);

    // Drive encrypted HELLO -> READY -> STREAMING negotiation + first IDR.
    host_session.start();
    device_session.start();
    let deadline = Instant::now() + Duration::from_secs(2);
    let mut sent_idr = false;
    while Instant::now() < deadline {
        host_session.pump();
        device_session.pump();
        if host_session.state() == SessionState::Streaming && !sent_idr {
            let _ = host_session.send_video_frame(&[0x00, 0x00, 0x00, 0x01, 0x65], 100, true);
            sent_idr = true;
        }
        if host_session.state() == SessionState::Streaming
            && device_session.state() == SessionState::Streaming
        {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert_eq!(host_session.state(), SessionState::Streaming);
    assert_eq!(device_session.state(), SessionState::Streaming);

    let stream_id = device_session.video_stream_id();
    assert!(stream_id > 0);

    // Negotiate 0x1B LanVideoConfig (multi-block UDP + UDP audio).
    let now_us = clock.now_ns() / 1000;
    assert!(client.ensure_video_config(&mut device_session, stream_id, 0, now_us));

    let mut ack_received = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            assert_eq!(
                cfg_req.flags
                    & (K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP | K_LAN_VIDEO_CONFIG_FLAG_UDP_AUDIO),
                K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP | K_LAN_VIDEO_CONFIG_FLAG_UDP_AUDIO
            );
            let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
            assert_ne!(ack.flags & K_LAN_VIDEO_CONFIG_FLAG_ACK, 0);
            let _ = host_session.send_lan_video_config(&ack);
        }
        for ack in device_session.take_lan_video_config_messages() {
            client.handle_video_config_ack(&ack, clock.now_ns() / 1000);
            ack_received = true;
        }
        let _ = udp_sender.pump_bind_packets(clock.now_ns());
        if ack_received && udp_sender.is_udp_bound() {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(ack_received, "0x1B ACK not received");
    assert!(udp_sender.is_udp_bound(), "host did not verify DMBD bind");
    assert!(udp_sender.udp_audio_active());
    assert!(client.udp_audio_active());

    // Start dedicated UDP RX thread and deliver a multi-shard video frame WITH shard #1 dropped!
    let frames_rx = Arc::new(Mutex::new(Vec::new()));
    let frames_rx_t = Arc::clone(&frames_rx);
    client.start_udp_rx_thread(
        Some(Arc::new(move |frame| {
            frames_rx_t.lock().unwrap().push(frame);
        })),
        None,
    );
    assert!(client.udp_rx_thread_running());

    // Build a 16 KiB synthetic Annex-B keyframe (~14 shards => FEC parity protects against drop!).
    let mut payload = vec![0x00, 0x00, 0x00, 0x01, 0x65];
    for i in 0..16_384u32 {
        payload.push((i.wrapping_mul(31).wrapping_add(7)) as u8);
    }
    let mut dropped = false;
    let outcome = udp_sender.send_video_frame_with_drop_filter(
        &payload,
        1_000,
        true,
        false,
        clock.now_ns(),
        Some(&mut |shard_idx| {
            if shard_idx == 1 {
                dropped = true;
                true
            } else {
                false
            }
        }),
    );
    assert_eq!(outcome, LanVideoSendOutcome::UdpSent);
    assert!(dropped, "expected shard #1 to be dropped");

    wait_until(
        || !frames_rx.lock().unwrap().is_empty(),
        Duration::from_secs(2),
        "FEC-recovered frame was not delivered by UDP RX thread",
    );
    let recovered = frames_rx.lock().unwrap().remove(0);
    assert_eq!(recovered.payload, payload);
    assert!(recovered.is_keyframe);
    assert!(recovered.recovered_by_fec);
    assert!(client.stats().fec_recovered_frames >= 1);

    // Deliver a second video frame so the first frame's FEC receipt retires cleanly.
    let second_payload = vec![0x00, 0x00, 0x00, 0x01, 0x41, 0x9A, 0x24, 0x6C];
    assert_eq!(
        udp_sender.send_video_frame(&second_payload, 17_667, false, false, clock.now_ns()),
        LanVideoSendOutcome::UdpSent
    );
    wait_until(
        || client.stats().udp_frames_completed >= 2,
        Duration::from_secs(2),
        "second video frame was not received",
    );

    // Deliver two UDP audio frames and verify delivery.
    let audio = AudioFrame {
        codec: AudioCodec::PcmS16Le,
        channels: 2,
        flags: 0,
        sample_rate_hz: 48_000,
        data: vec![0x42; 64],
    };
    let t0 = clock.now_ns();
    assert!(udp_sender.send_audio_frame(&audio, 2_000, t0));
    assert!(udp_sender.send_audio_frame(&audio, 12_000, t0 + 10_000_000));
    wait_until(
        || client.stats().udp_audio_received >= 1,
        Duration::from_secs(2),
        "UDP audio frame was not received",
    );

    // Allow the 30ms trailing-parity receipt window to retire on the RX thread.
    thread::sleep(Duration::from_millis(80));

    // Verify feedback generation & ABR update.
    let (_pump_out, maybe_fb) = client.pump_udp_frames(clock.now_ns() / 1000, 16_667, 500);
    let fb = maybe_fb.expect("expected 0x1C transport feedback");
    assert!(fb.fec_recovered_frames >= 1);
    let target_kbps = udp_sender.on_transport_feedback(&fb);
    assert!(target_kbps > 0);
    let diag = format_lan_udp_diagnostics(&udp_sender.metrics(), None);
    assert!(diag.contains("state=udp_active"));

    // Clean stop / interrupt without hanging threads.
    client.interrupt();
    client.disconnect();
    assert!(!client.udp_rx_thread_running());
    udp_sender.stop();
    stop.store(true, Ordering::Release);
    host_thread.join().unwrap();

    let _ = fs::remove_file(host_store);
    let _ = fs::remove_file(client_store);
}

#[test]
fn identity_store_reads_cpp_v2_json_and_socket_helpers_work() {
    let path = temp_store_path("cpp_v2");
    let cpp_json = r#"{
  "version": 2,
  "host_ed25519_seed": "0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20",
  "host_fingerprint": "0000000000000000",
  "trusted_devices": [
    {
      "fingerprint": "aabbccdd00112233",
      "ed25519_public": "101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f",
      "device_name": "HUAWEI MatePad",
      "platform": 1,
      "last_seen_epoch_s": 1700000123
    }
  ]
}
"#;
    fs::write(&path, cpp_json).unwrap();
    let mut store = LanIdentityStore::new();
    store.load(&path.to_string_lossy()).unwrap();
    assert!(store.is_loaded());
    assert_eq!(store.host_seed()[0], 0x01);
    assert_eq!(store.trusted_count(), 1);
    assert_eq!(store.trusted_devices()[0].device_name, "HUAWEI MatePad");
    assert_eq!(
        store.trusted_devices()[0].platform,
        ClientPlatform::HarmonyOS
    );
    assert_eq!(store.trusted_devices()[0].last_seen_epoch_s, 1_700_000_123);

    // local_ipv4_interfaces sanity
    let ifaces = local_ipv4_interfaces();
    assert!(ifaces.iter().any(|i| i.is_loopback) || !ifaces.is_empty());
    assert!(is_tailscale_cgnat_ipv4(Ipv4Addr::new(100, 64, 1, 2)));
    assert!(!is_tailscale_cgnat_ipv4(Ipv4Addr::new(192, 168, 1, 2)));

    // parse_proc_net_arp_usb_peers sanity
    let usb_ifaces = vec![LocalIpv4Interface {
        name: "ncm0".to_string(),
        ip: Ipv4Addr::new(192, 168, 42, 129),
        broadcast: Some(Ipv4Addr::new(192, 168, 42, 255)),
        netmask: Some(Ipv4Addr::new(255, 255, 255, 0)),
        is_usb_lan: true,
        is_tailscale_cgnat: false,
        is_loopback: false,
        priority: 250,
    }];
    assert!(is_peer_on_usb_network("192.168.42.5", &usb_ifaces));
    let arp = "\
IP address       HW type     Flags       HW address            Mask     Device
192.168.42.5     0x1         0x2         aa:bb:cc:dd:ee:ff     *        ncm0
192.168.42.6     0x1         0x0         aa:bb:cc:dd:ee:01     *        ncm0
192.168.1.10     0x1         0x2         11:22:33:44:55:66     *        wlan0
8.8.8.8          0x1         0x2         aa:bb:cc:dd:ee:02     *        ncm0
";
    assert_eq!(
        parse_proc_net_arp_usb_peers(arp, &usb_ifaces),
        vec!["192.168.42.5"]
    );

    let _ = fs::remove_file(path);
}

#[test]
fn stale_udp_fallback_notifies_host_with_fallback_tcp() {
    let host_store = temp_store_path("stale_fb_host");
    let client_store = temp_store_path("stale_fb_client");
    let clock = SteadyClock::new();

    let host_cfg = LanHostConfig {
        host_name: "StaleHost".to_string(),
        tcp_port: 0,
        udp_port: 0,
        discovery_port: 0,
        identity_store_path: host_store.to_string_lossy().into_owned(),
        allow_loopback: true,
        bind_ip: "127.0.0.1".to_string(),
        pbkdf2_iterations: 1000,
        spawn_discovery_thread: false,
        ..LanHostConfig::default()
    };

    let mut host = LanHostService::new(host_cfg);
    host.start().unwrap();
    let tcp_port = host.tcp_port();
    let qr_uri = host.pairing_qr_uri();
    let (stop, accepted, host_thread) = spawn_host_loop(host);

    let mut client_trust = LanClientTrustStore::new();
    client_trust
        .load_or_create(&client_store.to_string_lossy())
        .unwrap();
    let mut client = LanClientSession::new();
    let req = LanConnectRequest {
        qr_uri,
        device_name: "StaleClient".to_string(),
        allow_loopback: true,
        pbkdf2_iterations: 1000,
        ..LanConnectRequest::default()
    };
    assert_eq!(
        client.connect(client_trust.inner_mut(), &req, None),
        LanClientError::None
    );

    let mut peer = wait_for_peer(&accepted, Duration::from_secs(3));
    assert_eq!(tcp_port, req.tcp_port.max(tcp_port));
    let host_enc = peer.take_encrypted_io().unwrap();
    let udp_sender = Arc::clone(&peer.udp_video);
    let client_enc = client.take_encrypted_io().unwrap();

    // Verify take_encrypted_io cleared raw handle while retaining shared TCP byte counters.
    assert_eq!(
        client.tcp_raw_handle(),
        deskmate_transport::lan_socket::INVALID_RAW_SOCKET
    );
    client.interrupt(); // safe no-op after take_encrypted_io

    let caps = CapabilitySet {
        encoders: vec![VideoEncoder::H264],
        pixel_formats: vec![PixelFormat::Nv12],
        resolutions: vec![DisplayResolution {
            width: 1280,
            height: 720,
            refresh_hz: 60,
        }],
    };
    let host_cfg = HostSessionConfig {
        capabilities: caps.clone(),
        video_stream_id: 1,
        ..HostSessionConfig::default()
    };
    let dev_cfg = DeviceSessionConfig {
        session_nonce: client.session_nonce(),
        capabilities: caps,
        client_platform: ClientPlatform::HarmonyOS,
        ..DeviceSessionConfig::default()
    };
    let mut host_session = HostSession::new(host_enc, clock.clone(), host_cfg, NoopHostBoundary);
    let mut device_session =
        DeviceSession::new(client_enc, clock.clone(), dev_cfg, NoopDeviceBoundary, None);
    host_session.start();
    device_session.start();

    let mut sent_idr = false;
    let deadline = Instant::now() + Duration::from_secs(3);
    while Instant::now() < deadline {
        host_session.pump();
        device_session.pump();
        if host_session.state() == SessionState::Streaming && !sent_idr {
            let _ = host_session.send_video_frame(&[0x00, 0x00, 0x00, 0x01, 0x65], 100, true);
            sent_idr = true;
        }
        if host_session.state() == SessionState::Streaming
            && device_session.state() == SessionState::Streaming
        {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert_eq!(device_session.state(), SessionState::Streaming);
    assert!(client.stats().tcp_total_bytes_received > 0);
    assert!(client.stats().tcp_total_bytes_sent > 0);
    assert!(client.tcp_rx_bytes() > 0);
    assert!(client.tcp_tx_bytes() > 0);

    let stream_id = device_session.video_stream_id();
    let base_us = 100_000u64;
    assert!(client.ensure_video_config(&mut device_session, stream_id, 0, base_us));

    // Host ACKs UDP config, but we intentionally never pump DMBD bind on host so client receives zero UDP frames.
    let mut ack_received = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
            let _ = host_session.send_lan_video_config(&ack);
        }
        for ack in device_session.take_lan_video_config_messages() {
            client.handle_video_config_ack(&ack, base_us);
            ack_received = true;
        }
        if ack_received {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(ack_received);

    // Exhaust bind retries and hit stale fallback threshold.
    let mut fb_seen = false;
    for i in 1..=5u64 {
        let now_us = base_us + i * 350_000;
        let (_out, fb) = client.pump_udp_frames(now_us, 16_667, 1000);
        if fb.is_some() {
            fb_seen = true;
        }
    }
    assert!(
        !fb_seen,
        "must not emit empty rx_bitrate_kbps=0 feedback when no UDP frames received"
    );
    assert!(client.stats().fallback_tcp);
    assert!(!client.stats().udp_active);
    assert!(!client.stats().udp_audio_active);
    assert!(client.stats().udp_fallback_recoverable);
    assert_eq!(client.stats().transport_label, "LAN TCP");

    // Calling pump_media must immediately notify host with FALLBACK_TCP.
    let _ = client.pump_media(&mut device_session, base_us + 2_000_000, 16_667, 1000);
    let mut host_got_fallback = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            if (cfg_req.flags & deskmate_protocol::protocol::K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP)
                != 0
            {
                let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
                let _ = host_session.send_lan_video_config(&ack);
                host_got_fallback = true;
            }
        }
        if host_got_fallback {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(
        host_got_fallback,
        "host did not receive FALLBACK_TCP notification"
    );
    assert!(udp_sender.is_fallback_tcp());

    client.disconnect();
    stop.store(true, Ordering::Release);
    host_thread.join().unwrap();
    let _ = fs::remove_file(host_store);
    let _ = fs::remove_file(client_store);
}

#[test]
fn host_service_start_cleans_up_tcp_listener_when_discovery_fails() {
    let store_path = temp_store_path("disc_fail_cleanup");
    // Occupy a UDP loopback port so discovery bind fails deterministically.
    let blocker = std::net::UdpSocket::bind("127.0.0.1:0").unwrap();
    let busy_udp_port = blocker.local_addr().unwrap().port();

    let cfg = LanHostConfig {
        host_name: "CleanupHost".to_string(),
        tcp_port: 0,
        udp_port: 0,
        discovery_port: busy_udp_port,
        identity_store_path: store_path.to_string_lossy().into_owned(),
        allow_loopback: true,
        bind_ip: "127.0.0.1".to_string(),
        spawn_discovery_thread: false,
        ..LanHostConfig::default()
    };

    let mut host = LanHostService::new(cfg);
    assert!(host.start().is_err());
    assert!(!host.is_running());
    assert_eq!(host.tcp_port(), 0);

    drop(blocker);
    let _ = fs::remove_file(store_path);
}

#[allow(clippy::type_complexity)]
fn setup_streaming_lan_pair(
    tag: &str,
    start_rx_thread_before_config: bool,
) -> (
    LanClientSession,
    DeviceSession<
        deskmate_protocol::lan_transport::EncryptedByteIo<
            deskmate_transport::lan_socket::TcpByteIo,
        >,
        SteadyClock,
        NoopDeviceBoundary,
    >,
    HostSession<
        deskmate_protocol::lan_transport::EncryptedByteIo<
            deskmate_transport::lan_socket::TcpByteIo,
        >,
        SteadyClock,
        NoopHostBoundary,
    >,
    Arc<deskmate_transport::lan_host_service::LanUdpVideoSender>,
    SteadyClock,
    Arc<AtomicBool>,
    thread::JoinHandle<()>,
    PathBuf,
    PathBuf,
) {
    let host_store = temp_store_path(&format!("{tag}_host"));
    let client_store = temp_store_path(&format!("{tag}_client"));
    let clock = SteadyClock::new();

    let host_cfg = LanHostConfig {
        host_name: format!("Host-{tag}"),
        tcp_port: 0,
        udp_port: 0,
        discovery_port: 0,
        identity_store_path: host_store.to_string_lossy().into_owned(),
        allow_loopback: true,
        bind_ip: "127.0.0.1".to_string(),
        pbkdf2_iterations: 100,
        spawn_discovery_thread: false,
        ..Default::default()
    };
    let mut host = LanHostService::new(host_cfg);
    host.start().unwrap();
    let qr_uri = host.pairing_qr_uri();
    let (stop, accepted, host_thread) = spawn_host_loop(host);

    let mut cstore = LanClientTrustStore::new();
    cstore
        .load_or_create(&client_store.to_string_lossy())
        .unwrap();
    let mut client = LanClientSession::new();
    let req = LanConnectRequest {
        qr_uri,
        device_name: format!("Client-{tag}"),
        client_platform: ClientPlatform::HarmonyOS,
        fec_mode: LanFecMode::High,
        allow_loopback: true,
        handshake_timeout_ms: 3000,
        pbkdf2_iterations: 100,
        ..Default::default()
    };
    assert_eq!(
        client.connect(cstore.inner_mut(), &req, None),
        LanClientError::None
    );
    let peer = wait_for_peer(&accepted, Duration::from_secs(2));
    let (host_io, udp_sender, _, _, _, _) = peer.into_parts();
    let client_io = client.take_encrypted_io().unwrap();

    if start_rx_thread_before_config {
        // Real mobile startup order (matches runtime_lan.rs): start UDP RX thread
        // immediately after connect, BEFORE 0x1B LanVideoConfig and DMBD bind!
        client.start_udp_rx_thread(None, None);
        assert!(client.udp_rx_thread_running());
    }

    let caps = CapabilitySet {
        encoders: vec![VideoEncoder::H264],
        pixel_formats: vec![PixelFormat::Nv12],
        resolutions: vec![DisplayResolution {
            width: 1280,
            height: 720,
            refresh_hz: 60,
        }],
    };
    let host_sess_cfg = HostSessionConfig {
        capabilities: caps.clone(),
        video_stream_id: 1,
        ..HostSessionConfig::default()
    };
    let dev_sess_cfg = DeviceSessionConfig {
        session_nonce: client.session_nonce(),
        capabilities: caps,
        client_platform: ClientPlatform::HarmonyOS,
        ..DeviceSessionConfig::default()
    };
    let mut host_session =
        HostSession::new(host_io, clock.clone(), host_sess_cfg, NoopHostBoundary);
    let mut device_session = DeviceSession::new(
        client_io,
        clock.clone(),
        dev_sess_cfg,
        NoopDeviceBoundary,
        None,
    );

    host_session.start();
    device_session.start();
    let deadline = Instant::now() + Duration::from_secs(2);
    let mut sent_idr = false;
    while Instant::now() < deadline {
        host_session.pump();
        device_session.pump();
        if host_session.state() == SessionState::Streaming && !sent_idr {
            let _ = host_session.send_video_frame(&[0x00, 0x00, 0x00, 0x01, 0x65], 100, true);
            sent_idr = true;
        }
        if host_session.state() == SessionState::Streaming
            && device_session.state() == SessionState::Streaming
        {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert_eq!(host_session.state(), SessionState::Streaming);
    assert_eq!(device_session.state(), SessionState::Streaming);
    // Drain initial TCP IDR so tests start with a clean frame queue.
    let _ = device_session.take_video_frames();

    (
        client,
        device_session,
        host_session,
        udp_sender,
        clock,
        stop,
        host_thread,
        host_store,
        client_store,
    )
}

#[test]
fn start_udp_rx_thread_before_bind_keeps_udp_active_no_fallback() {
    let (
        mut client,
        mut device_session,
        mut host_session,
        udp_sender,
        clock,
        stop,
        host_thread,
        host_store,
        client_store,
    ) = setup_streaming_lan_pair("rx_before_bind", true);

    // Restarting RX thread on the live socket must also not shut it down.
    client.start_udp_rx_thread(None, None);
    assert!(client.udp_rx_thread_running());

    let stream_id = device_session.video_stream_id();
    let now_us = clock.now_ns() / 1000;
    assert!(client.ensure_video_config(&mut device_session, stream_id, 0, now_us));

    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            assert_eq!(cfg_req.flags & K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP, 0);
            let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
            assert_ne!(ack.flags & K_LAN_VIDEO_CONFIG_FLAG_ACK, 0);
            let _ = host_session.send_lan_video_config(&ack);
        }
        let _ = client.pump_media(&mut device_session, clock.now_ns() / 1000, 16_667, 500);
        let _ = udp_sender.pump_bind_packets(clock.now_ns());
        if client.stats().udp_active && udp_sender.is_udp_bound() {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }

    let st = client.stats();
    assert_eq!(
        st.udp_bind_send_errors, 0,
        "bind send must not fail with EPIPE"
    );
    assert!(udp_sender.is_udp_bound(), "host must receive DMBD bind");
    assert!(st.udp_active, "client must remain on UDP");
    assert!(!st.fallback_tcp, "client must not fall back to TCP");
    assert_eq!(st.transport_label, "LAN UDP");

    // Verify real video frame delivery over UDP with the pre-started RX thread.
    let mut payload = vec![0x00, 0x00, 0x00, 0x01, 0x65];
    payload.extend((0..8_192u32).map(|i| (i.wrapping_mul(17).wrapping_add(3)) as u8));
    assert_eq!(
        udp_sender.send_video_frame(&payload, 10_000, true, true, clock.now_ns()),
        LanVideoSendOutcome::UdpSent
    );
    let mut got_frame = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        let out = client.pump_media(&mut device_session, clock.now_ns() / 1000, 16_667, 500);
        if out.udp_frames.iter().any(|f| f.payload == payload) {
            got_frame = true;
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(
        got_frame,
        "expected UDP video frame delivered on pre-started RX thread"
    );
    assert_eq!(client.stats().udp_bind_send_errors, 0);
    assert!(client.stats().udp_active);
    assert!(!client.stats().fallback_tcp);

    client.disconnect();
    udp_sender.stop();
    stop.store(true, Ordering::Release);
    host_thread.join().unwrap();
    let _ = fs::remove_file(host_store);
    let _ = fs::remove_file(client_store);
}

#[test]
fn delayed_udp_bind_falls_back_then_auto_renegotiates_to_udp() {
    let (
        mut client,
        mut device_session,
        mut host_session,
        udp_sender,
        clock,
        stop,
        host_thread,
        host_store,
        client_store,
    ) = setup_streaming_lan_pair("auto_reneg", false);

    let stream_id = device_session.video_stream_id();
    let mut now_us = 1_000_000u64;
    assert!(client.ensure_video_config(&mut device_session, stream_id, 0, now_us));

    // Step 1: host ACKs UDP, but intentionally does NOT pump DMBD bind yet.
    let mut ack_seen = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
            let _ = host_session.send_lan_video_config(&ack);
        }
        for ack in device_session.take_lan_video_config_messages() {
            client.handle_video_config_ack(&ack, now_us);
            ack_seen = true;
        }
        if ack_seen {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(ack_seen);

    // Exhaust bind retries -> TCP fallback with recoverable_udp_fallback = true.
    for _ in 0..4 {
        now_us += K_LAN_UDP_BIND_RETRY_DELAY_US + 10_000;
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
    }
    assert!(client.stats().fallback_tcp);
    assert!(!client.stats().udp_active);
    assert!(client.stats().udp_fallback_recoverable);
    assert_eq!(client.stats().udp_renegotiate_attempts, 0);

    // Host receives FALLBACK_TCP and echoes ACK back; client must stay recoverable!
    let mut echo_done = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            assert_ne!(cfg_req.flags & K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP, 0);
            let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
            let _ = host_session.send_lan_video_config(&ack);
        }
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
        if client.stats().video_config_acked && udp_sender.is_fallback_tcp() {
            echo_done = true;
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(echo_done, "host fallback echo ACK not received");
    assert!(
        client.stats().udp_fallback_recoverable,
        "self-fallback echo must preserve recoverable_udp_fallback"
    );

    // Confirm TCP frames are streaming, verify backoff before 600ms.
    client.note_tcp_fallback_frame();
    let _ = client.pump_media(
        &mut device_session,
        now_us + K_LAN_UDP_RENEGOTIATE_BASE_DELAY_US - 10_000,
        16_667,
        500,
    );
    assert_eq!(
        client.stats().udp_renegotiate_attempts,
        0,
        "must not renegotiate before 600ms delay"
    );

    // Step 2: Advance past 600ms -> attempt #1 sends non-fallback UDP config!
    now_us += K_LAN_UDP_RENEGOTIATE_BASE_DELAY_US + 10_000;
    let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
    assert_eq!(client.stats().udp_renegotiate_attempts, 1);

    // Host receives UDP renegotiation request, ACKs, and now pumps DMBD bind!
    let mut reneg_acked = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            assert_eq!(
                cfg_req.flags & K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP,
                0,
                "renegotiation must request UDP, not FALLBACK_TCP"
            );
            let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
            let _ = host_session.send_lan_video_config(&ack);
        }
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
        let _ = udp_sender.pump_bind_packets(clock.now_ns());
        if client.stats().udp_active && udp_sender.is_udp_bound() {
            reneg_acked = true;
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(reneg_acked, "renegotiated UDP bind failed");

    // Host sends a UDP video frame -> client completes renegotiation recovery!
    let payload = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0xAA, 0xBB, 0xCC];
    assert_eq!(
        udp_sender.send_video_frame(&payload, 20_000, true, true, clock.now_ns()),
        LanVideoSendOutcome::UdpSent
    );
    let mut recovered = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        let out = client.pump_media(&mut device_session, now_us, 16_667, 500);
        if out.udp_frames.iter().any(|f| f.payload == payload) {
            recovered = true;
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(recovered, "UDP frame after renegotiation was not received");
    let st = client.stats();
    assert!(st.udp_active);
    assert!(!st.fallback_tcp);
    assert_eq!(st.transport_label, "LAN UDP");
    assert_eq!(st.udp_renegotiate_attempts, 1);
    assert_eq!(st.udp_renegotiate_successes, 1);

    client.disconnect();
    udp_sender.stop();
    stop.store(true, Ordering::Release);
    host_thread.join().unwrap();
    let _ = fs::remove_file(host_store);
    let _ = fs::remove_file(client_store);
}

#[test]
fn udp_reorder_grace_12ms_reassembles_delayed_fragment_without_idr() {
    use deskmate_protocol::lan_crypto::ed25519_derive_public_key;
    use deskmate_protocol::lan_transport::{
        EncryptedByteIo, LanHandshake, LanHandshakeConfig, LanHandshakeRole, LanHandshakeState,
    };
    use deskmate_protocol::protocol::LanVideoConfigMessage;
    use deskmate_transport::lan_socket::TcpListener;

    let client_store = temp_store_path("reorder_grace_client");
    let clock = SteadyClock::new();
    let listener = TcpListener::bind("127.0.0.1:0".parse().unwrap(), true).unwrap();
    let tcp_port = listener.local_addr().unwrap().port();
    let host_udp = std::net::UdpSocket::bind("127.0.0.1:0").unwrap();
    let host_udp_port = host_udp.local_addr().unwrap().port();

    let host_thread = thread::spawn(move || {
        let mut server_tcp = loop {
            if let Ok(Some(sock)) = listener.accept() {
                break sock;
            }
            thread::sleep(Duration::from_millis(2));
        };
        let mut host_seed = [0u8; 32];
        fill_os_random(&mut host_seed).unwrap();
        let mut host_pub = [0u8; 32];
        ed25519_derive_public_key(&host_seed, &mut host_pub);
        let mut eph_priv = [0u8; 32];
        let mut rand_nonce = [0u8; 32];
        fill_os_random(&mut eph_priv).unwrap();
        fill_os_random(&mut rand_nonce).unwrap();
        #[allow(clippy::field_reassign_with_default)]
        let mut hs_cfg = LanHandshakeConfig::default();
        hs_cfg.role = LanHandshakeRole::Host;
        hs_cfg.mode = LanHandshakeMode::FirstPairPin;
        hs_cfg.ed25519_seed = host_seed;
        hs_cfg.ed25519_public = host_pub;
        hs_cfg.ephemeral_x25519_private = eph_priv;
        hs_cfg.random_nonce = rand_nonce;
        hs_cfg.device_name = "ReorderHost".to_string();
        hs_cfg.platform = ClientPlatform::Unknown;
        hs_cfg.pin = "246810".to_string();
        hs_cfg.pbkdf2_iterations = 100;
        let mut hs = LanHandshake::new(hs_cfg);
        hs.start();
        let deadline = Instant::now() + Duration::from_secs(3);
        while hs.state() != LanHandshakeState::Completed
            && hs.state() != LanHandshakeState::Failed
            && Instant::now() < deadline
        {
            hs.pump(&mut server_tcp);
            thread::sleep(Duration::from_millis(2));
        }
        assert_eq!(hs.state(), LanHandshakeState::Completed);
        let keys = hs.session_keys().unwrap().clone();
        (server_tcp, keys)
    });

    let mut cstore = LanClientTrustStore::new();
    cstore
        .load_or_create(&client_store.to_string_lossy())
        .unwrap();
    let mut client = LanClientSession::new();
    let req = LanConnectRequest {
        host_ip: "127.0.0.1".to_string(),
        tcp_port,
        pin: "246810".to_string(),
        device_name: "ReorderClient".to_string(),
        client_platform: ClientPlatform::HarmonyOS,
        fec_mode: LanFecMode::Off,
        allow_loopback: true,
        handshake_timeout_ms: 3000,
        pbkdf2_iterations: 100,
        ..Default::default()
    };
    assert_eq!(
        client.connect(cstore.inner_mut(), &req, None),
        LanClientError::None
    );
    let (server_tcp, keys) = host_thread.join().unwrap();
    // Host TX = k_tcp_h2c, Host RX = k_tcp_c2h.
    let host_io = EncryptedByteIo::new(
        server_tcp,
        keys.k_tcp_h2c,
        keys.k_tcp_c2h,
        keys.session_nonce,
    );
    let udp_key = keys.k_udp_video;
    let session_nonce = keys.session_nonce;
    let client_io = client.take_encrypted_io().unwrap();

    let caps = CapabilitySet {
        encoders: vec![VideoEncoder::H264],
        pixel_formats: vec![PixelFormat::Nv12],
        resolutions: vec![DisplayResolution {
            width: 1280,
            height: 720,
            refresh_hz: 60,
        }],
    };
    let mut host_session = HostSession::new(
        host_io,
        clock.clone(),
        HostSessionConfig {
            capabilities: caps.clone(),
            video_stream_id: 1,
            ..HostSessionConfig::default()
        },
        NoopHostBoundary,
    );
    let mut device_session = DeviceSession::new(
        client_io,
        clock.clone(),
        DeviceSessionConfig {
            session_nonce,
            capabilities: caps,
            client_platform: ClientPlatform::HarmonyOS,
            ..DeviceSessionConfig::default()
        },
        NoopDeviceBoundary,
        None,
    );
    host_session.start();
    device_session.start();
    let mut sent_idr = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        host_session.pump();
        device_session.pump();
        if host_session.state() == SessionState::Streaming && !sent_idr {
            let _ = host_session.send_video_frame(&[0x00, 0x00, 0x00, 0x01, 0x65], 100, true);
            sent_idr = true;
        }
        if host_session.state() == SessionState::Streaming
            && device_session.state() == SessionState::Streaming
        {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert_eq!(device_session.state(), SessionState::Streaming);
    let _ = device_session.take_video_frames();

    let stream_id = device_session.video_stream_id();
    let base_us = clock.now_ns() / 1000;
    assert!(client.ensure_video_config(&mut device_session, stream_id, 0, base_us));

    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            let ack = LanVideoConfigMessage {
                flags: K_LAN_VIDEO_CONFIG_FLAG_ACK | K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP,
                udp_port: host_udp_port,
                ..cfg_req
            };
            let _ = host_session.send_lan_video_config(&ack);
        }
        let _ = client.pump_media(&mut device_session, base_us, 16_667, 500);
        if client.stats().udp_active {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(client.stats().udp_active);
    let client_udp_addr: std::net::SocketAddr =
        format!("127.0.0.1:{}", client.stats().local_udp_port)
            .parse()
            .unwrap();

    // Craft frame 1 (multi-shard) and frame 2 using the live session's UDP key.
    let mut frag = LanVideoFragmenter::new(
        udp_key,
        session_nonce,
        stream_id,
        0,
        K_DEFAULT_LAN_SHARD_PAYLOAD,
    );
    let mut f1 = vec![0x00, 0x00, 0x00, 0x01, 0x65];
    f1.extend((0..3_600u32).map(|i| (i & 0xFF) as u8));
    let f2 = vec![0x00, 0x00, 0x00, 0x01, 0x41, 0x11, 0x22, 0x33, 0x44];

    let f1_res = frag.fragment_and_encrypt(&f1, 1, 1000, true, false, 0, LanFecMode::Off);
    assert!(
        f1_res.datagrams.len() >= 3,
        "frame 1 must span multiple shards"
    );
    let f2_res = frag.fragment_and_encrypt(&f2, 2, 17_667, false, false, 0, LanFecMode::Off);
    assert_eq!(f2_res.datagrams.len(), 1);

    let (last_f1, initial_f1) = f1_res.datagrams.split_last().unwrap();
    for s in initial_f1 {
        host_udp.send_to(s, client_udp_addr).unwrap();
    }
    // Frame 2 arrives BEFORE frame 1's final fragment.
    for s in &f2_res.datagrams {
        host_udp.send_to(s, client_udp_addr).unwrap();
    }

    let t0 = base_us + 1_000;
    let out1 = client.pump_media(&mut device_session, t0, 16_667, 500);
    assert!(
        out1.udp_frames.is_empty(),
        "frame 2 must be held within 12ms reorder grace"
    );
    assert!(
        !out1.should_request_idr,
        "must not request IDR inside reorder grace"
    );
    assert_eq!(client.stats().unrecoverable_frames, 0);

    // Final fragment of frame 1 arrives 2ms later (within 12ms grace).
    host_udp.send_to(last_f1, client_udp_addr).unwrap();
    let mut collected = Vec::new();
    let deadline = Instant::now() + Duration::from_secs(1);
    while Instant::now() < deadline && collected.len() < 2 {
        let out2 = client.pump_media(&mut device_session, t0 + 2_000, 16_667, 500);
        assert!(
            !out2.should_request_idr,
            "must not request IDR when delayed fragment arrives within 12ms grace"
        );
        collected.extend(out2.udp_frames);
        if collected.len() < 2 {
            thread::sleep(Duration::from_millis(1));
        }
    }
    assert_eq!(
        collected.len(),
        2,
        "both frame 1 and held frame 2 must be released in order"
    );
    assert_eq!(collected[0].payload, f1);
    assert_eq!(collected[1].payload, f2);
    assert_eq!(client.stats().unrecoverable_frames, 0);

    // Verify timed release: frame 3 incomplete, frame 4 (P-frame) arrives and is held,
    // then after >12ms without frame 3 completing, frame 3 expires (requesting IDR),
    // drain_ready_held_frames releases frame 4, and the recovery gate drops P-frame 4!
    let mut f3 = vec![0x00, 0x00, 0x00, 0x01, 0x41];
    f3.extend((0..3_600u32).map(|i| ((i * 3) & 0xFF) as u8));
    let f4 = vec![0x00, 0x00, 0x00, 0x01, 0x41, 0x55, 0x66, 0x77];
    let f3_res = frag.fragment_and_encrypt(&f3, 3, 34_334, false, false, 0, LanFecMode::Off);
    let f4_res = frag.fragment_and_encrypt(&f4, 4, 51_000, false, false, 0, LanFecMode::Off);
    host_udp
        .send_to(&f3_res.datagrams[0], client_udp_addr)
        .unwrap();
    host_udp
        .send_to(&f4_res.datagrams[0], client_udp_addr)
        .unwrap();
    let deadline = Instant::now() + Duration::from_secs(1);
    while Instant::now() < deadline
        && client.stats().udp_datagrams_accepted < f1_res.datagrams.len() as u64 + 3
    {
        let out3 = client.pump_media(&mut device_session, t0 + 30_000, 16_667, 500);
        assert!(
            out3.udp_frames.is_empty(),
            "frame 4 should be held initially"
        );
        thread::sleep(Duration::from_millis(1));
    }
    assert_eq!(client.stats().udp_frames_completed, 3);
    assert_eq!(client.stats().unrecoverable_frames, 0);
    let out4 = client.pump_media(&mut device_session, t0 + 45_000, 16_667, 500);
    assert!(
        out4.should_request_idr,
        "expired incomplete frame 3 should request IDR"
    );
    assert_eq!(client.stats().unrecoverable_frames, 1);
    assert!(
        out4.udp_frames.is_empty(),
        "P-frame 4 released alongside IDR request must be gated while recovery_gated"
    );
    assert!(device_session.recovery_gated());

    client.disconnect();
    let _ = fs::remove_file(client_store);
}

#[test]
fn udp_recovery_idr_gate_drops_pframes_and_unlocks_device_session() {
    let (
        mut client,
        mut device_session,
        mut host_session,
        udp_sender,
        clock,
        stop,
        host_thread,
        host_store,
        client_store,
    ) = setup_streaming_lan_pair("recovery_idr_gate", false);

    let stream_id = device_session.video_stream_id();
    let base_us = clock.now_ns() / 1000;
    assert!(client.ensure_video_config(&mut device_session, stream_id, 0, base_us));

    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
            let _ = host_session.send_lan_video_config(&ack);
        }
        let _ = client.pump_media(&mut device_session, base_us, 16_667, 500);
        let _ = udp_sender.pump_bind_packets(clock.now_ns());
        if client.stats().udp_active && udp_sender.is_udp_bound() {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(client.stats().udp_active);

    // 1. Begin recovery on DeviceSession.
    assert_eq!(device_session.request_idr(), SessionCommandStatus::Ok);
    assert!(device_session.recovery_gated());
    assert_eq!(
        device_session.request_idr(),
        SessionCommandStatus::Duplicate
    );

    // 2. Non-IDR P-frame MUST be dropped while awaiting recovery IDR.
    let pframe = vec![0x00, 0x00, 0x00, 0x01, 0x41, 0x01, 0x02, 0x03];
    assert_eq!(
        udp_sender.send_video_frame(&pframe, 10_000, false, false, clock.now_ns()),
        LanVideoSendOutcome::UdpSent
    );
    let mut pumped_p = false;
    let deadline = Instant::now() + Duration::from_secs(1);
    while Instant::now() < deadline {
        let out = client.pump_media(&mut device_session, base_us + 10_000, 16_667, 500);
        assert!(
            out.udp_frames.is_empty(),
            "P-frame must be dropped while recovery_gated"
        );
        if client.stats().udp_frames_completed >= 1 {
            pumped_p = true;
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(pumped_p, "P-frame datagram was never received");
    assert!(device_session.recovery_gated());

    // 3. Recovery IDR unlocks DeviceSession via acknowledge_external_recovery_idr().
    let recovery_idr = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0xDE, 0xAD, 0xBE, 0xEF];
    assert_eq!(
        udp_sender.send_video_frame(&recovery_idr, 20_000, true, true, clock.now_ns()),
        LanVideoSendOutcome::UdpSent
    );
    let mut got_idr = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        let out = client.pump_media(&mut device_session, base_us + 20_000, 16_667, 500);
        if out.udp_frames.iter().any(|f| f.payload == recovery_idr) {
            got_idr = true;
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(got_idr, "recovery IDR must be emitted");
    assert!(
        !device_session.recovery_gated(),
        "UDP recovery IDR must unlock DeviceSession"
    );

    // 4. Subsequent IDR request must succeed (Ok, not Duplicate)!
    assert_eq!(device_session.request_idr(), SessionCommandStatus::Ok);
    assert!(device_session.recovery_gated());

    // 5. Legacy host compatibility: non-recovery keyframe restarts output for same recovery_id
    //    without clearing session.recovery_gated().
    let legacy_idr = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0x12, 0x34, 0x56];
    assert_eq!(
        udp_sender.send_video_frame(&legacy_idr, 30_000, true, false, clock.now_ns()),
        LanVideoSendOutcome::UdpSent
    );
    let mut got_legacy = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        let out = client.pump_media(&mut device_session, base_us + 30_000, 16_667, 500);
        if out.udp_frames.iter().any(|f| f.payload == legacy_idr) {
            got_legacy = true;
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(got_legacy, "legacy non-recovery keyframe should be emitted");
    assert!(
        device_session.recovery_gated(),
        "legacy keyframe without RECOVERY_IDR flag must not clear session gate"
    );
    let pframe_after_legacy = vec![0x00, 0x00, 0x00, 0x01, 0x41, 0x99, 0x88, 0x77];
    assert_eq!(
        udp_sender.send_video_frame(&pframe_after_legacy, 40_000, false, false, clock.now_ns()),
        LanVideoSendOutcome::UdpSent
    );
    let mut got_p_after_legacy = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        let out = client.pump_media(&mut device_session, base_us + 40_000, 16_667, 500);
        if out
            .udp_frames
            .iter()
            .any(|f| f.payload == pframe_after_legacy)
        {
            got_p_after_legacy = true;
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(
        got_p_after_legacy,
        "P-frame after legacy keyframe should pass"
    );

    client.disconnect();
    udp_sender.stop();
    stop.store(true, Ordering::Release);
    host_thread.join().unwrap();
    let _ = fs::remove_file(host_store);
    let _ = fs::remove_file(client_store);
}

#[test]
fn stream_switch_resets_received_any_udp_reassembler_and_stats() {
    let (
        mut client,
        mut device_session,
        mut host_session,
        udp_sender,
        clock,
        stop,
        host_thread,
        host_store,
        client_store,
    ) = setup_streaming_lan_pair("stream_switch", false);

    let stream_1 = device_session.video_stream_id();
    let mut now_us = clock.now_ns() / 1000;
    assert!(client.ensure_video_config(&mut device_session, stream_1, 0, now_us));

    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
            let _ = host_session.send_lan_video_config(&ack);
        }
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
        let _ = udp_sender.pump_bind_packets(clock.now_ns());
        if client.stats().udp_active && udp_sender.is_udp_bound() {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(client.stats().udp_active);

    // Receive one UDP frame on stream 1 so stats and received_any_udp are populated.
    let frame1 = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0x01, 0x02, 0x03];
    assert_eq!(
        udp_sender.send_video_frame(&frame1, 10_000, true, true, clock.now_ns()),
        LanVideoSendOutcome::UdpSent
    );
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
        if client.stats().udp_frames_completed >= 1 {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(client.stats().udp_frames_completed >= 1);
    assert!(client.stats().udp_datagrams_accepted >= 1);
    assert!(client.stats().udp_bytes_received > 0);

    // Switch to stream 2 (key_epoch = 1).
    let stream_2 = stream_1 + 1;
    now_us += 50_000;
    assert!(client.ensure_video_config(&mut device_session, stream_2, 1, now_us));

    let mut ack2_seen = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
            let _ = host_session.send_lan_video_config(&ack);
        }
        for ack in device_session.take_lan_video_config_messages() {
            if ack.video_stream_id == stream_2 && ack.key_epoch == 1 {
                client.handle_video_config_ack(&ack, now_us);
                ack2_seen = true;
            }
        }
        if ack2_seen {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(ack2_seen, "stream 2 ACK not received");

    let st = client.stats();
    assert_eq!(st.acked_video_stream_id, stream_2);
    assert_eq!(
        st.udp_frames_completed, 0,
        "stream switch must reset frame count"
    );
    assert_eq!(
        st.udp_datagrams_accepted, 0,
        "stream switch must reset accepted datagrams"
    );
    assert_eq!(
        st.udp_bytes_received, 0,
        "stream switch must reset received bytes"
    );
    assert!(st.udp_active);

    // Verify received_any_udp was reset: with no stream 2 UDP frames arriving,
    // advancing past bind retries must fall back to TCP.
    for _ in 0..4 {
        now_us += K_LAN_UDP_BIND_RETRY_DELAY_US + 10_000;
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
    }
    assert!(
        client.stats().fallback_tcp,
        "stream switch must reset received_any_udp so missing stream 2 UDP triggers fallback"
    );

    client.disconnect();
    udp_sender.stop();
    stop.store(true, Ordering::Release);
    host_thread.join().unwrap();
    let _ = fs::remove_file(host_store);
    let _ = fs::remove_file(client_store);
}

#[test]
fn duplicate_self_fallback_acks_preserve_recoverable_udp_fallback_and_renegotiate() {
    let (
        mut client,
        mut device_session,
        mut host_session,
        udp_sender,
        clock,
        stop,
        host_thread,
        host_store,
        client_store,
    ) = setup_streaming_lan_pair("dup_fb_ack", false);

    let stream_id = device_session.video_stream_id();
    let mut now_us = 1_000_000u64;
    assert!(client.ensure_video_config(&mut device_session, stream_id, 0, now_us));

    // Step 1: Host ACKs UDP, but intentionally does not pump DMBD bind yet.
    let mut ack_seen = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
            let _ = host_session.send_lan_video_config(&ack);
        }
        for ack in device_session.take_lan_video_config_messages() {
            client.handle_video_config_ack(&ack, now_us);
            ack_seen = true;
        }
        if ack_seen {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(ack_seen);

    // Exhaust bind retries -> recoverable TCP fallback.
    for _ in 0..4 {
        now_us += K_LAN_UDP_BIND_RETRY_DELAY_US + 10_000;
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
    }
    assert!(client.stats().fallback_tcp);
    assert!(client.stats().udp_fallback_recoverable);

    // Delay ACK past retry delay so client retransmits the FALLBACK_TCP config request.
    let mut collected_reqs = Vec::new();
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            assert_ne!(cfg_req.flags & K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP, 0);
            collected_reqs.push(cfg_req);
        }
        if collected_reqs.len() >= 2 {
            break;
        }
        now_us += 250_000;
        let _ = client.ensure_video_config(&mut device_session, stream_id, 0, now_us);
        thread::sleep(Duration::from_millis(2));
    }
    assert!(
        collected_reqs.len() >= 2,
        "expected client to retransmit fallback config request, got {}",
        collected_reqs.len()
    );

    // Host generates and sends one ACK per request (plus one extra duplicate echo).
    let mut first_ack = None;
    for req in &collected_reqs {
        let ack = udp_sender.handle_video_config(req, clock.now_ns());
        assert_ne!(ack.udp_port, 0);
        if first_ack.is_none() {
            first_ack = Some(ack);
        }
        let _ = host_session.send_lan_video_config(&ack);
    }
    if let Some(dup) = first_ack {
        let _ = host_session.send_lan_video_config(&dup);
    }

    let expected_acks = collected_reqs.len() + 1;
    let mut received_acks = 0usize;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        host_session.pump();
        device_session.pump();
        for ack in device_session.take_lan_video_config_messages() {
            client.handle_video_config_ack(&ack, now_us);
            received_acks += 1;
            assert!(
                client.stats().udp_fallback_recoverable,
                "duplicate self-fallback ACK #{received_acks} must preserve recoverable_udp_fallback"
            );
        }
        if received_acks >= expected_acks {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert_eq!(
        received_acks, expected_acks,
        "expected all duplicate self-fallback ACKs"
    );
    assert!(client.stats().udp_fallback_recoverable);
    assert!(client.stats().fallback_tcp);

    // Confirm TCP frames resumed, advance past backoff -> renegotiation fires and succeeds!
    client.note_tcp_fallback_frame();
    now_us += K_LAN_UDP_RENEGOTIATE_BASE_DELAY_US + 10_000;
    let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
    assert_eq!(client.stats().udp_renegotiate_attempts, 1);

    let mut reneg_acked = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            if (cfg_req.flags & K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP) == 0 {
                let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
                let _ = host_session.send_lan_video_config(&ack);
            }
        }
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
        let _ = udp_sender.pump_bind_packets(clock.now_ns());
        if client.stats().udp_active && udp_sender.is_udp_bound() {
            reneg_acked = true;
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(
        reneg_acked,
        "renegotiation to UDP must succeed after duplicate ACKs"
    );

    let frame = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0xaa, 0xbb, 0xcc];
    assert_eq!(
        udp_sender.send_video_frame(&frame, 20_000, true, true, clock.now_ns()),
        LanVideoSendOutcome::UdpSent
    );
    let mut got_frame = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        let out = client.pump_media(&mut device_session, now_us, 16_667, 500);
        if !out.udp_frames.is_empty() {
            got_frame = true;
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(got_frame, "UDP frame must arrive after auto-renegotiation");
    assert_eq!(client.stats().udp_renegotiate_successes, 1);

    client.disconnect();
    udp_sender.stop();
    stop.store(true, Ordering::Release);
    host_thread.join().unwrap();
    let _ = fs::remove_file(host_store);
    let _ = fs::remove_file(client_store);
}

#[test]
fn host_forced_tcp_clears_recoverable_udp_fallback() {
    let (
        mut client,
        mut device_session,
        mut host_session,
        udp_sender,
        clock,
        stop,
        host_thread,
        host_store,
        client_store,
    ) = setup_streaming_lan_pair("host_force_tcp", false);

    let stream_id = device_session.video_stream_id();
    let mut now_us = 1_000_000u64;
    assert!(client.ensure_video_config(&mut device_session, stream_id, 0, now_us));

    let mut ack_template = None;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            let ack = udp_sender.handle_video_config(&cfg_req, clock.now_ns());
            let _ = host_session.send_lan_video_config(&ack);
        }
        for ack in device_session.take_lan_video_config_messages() {
            ack_template = Some(ack);
            client.handle_video_config_ack(&ack, now_us);
        }
        if ack_template.is_some() {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    let udp_ack = ack_template.expect("initial UDP ACK");

    // Exhaust bind retries -> recoverable TCP fallback.
    for _ in 0..4 {
        now_us += K_LAN_UDP_BIND_RETRY_DELAY_US + 10_000;
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
    }
    assert!(client.stats().udp_fallback_recoverable);

    // Case A: Host forces TCP with udp_port == 0.
    let mut forced_zero_port = udp_ack;
    forced_zero_port.flags = K_LAN_VIDEO_CONFIG_FLAG_ACK | K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP;
    forced_zero_port.udp_port = 0;
    client.handle_video_config_ack(&forced_zero_port, now_us);
    assert!(
        !client.stats().udp_fallback_recoverable,
        "host-forced TCP (udp_port == 0) must clear recoverable_udp_fallback"
    );
    client.note_tcp_fallback_frame();
    now_us += K_LAN_UDP_RENEGOTIATE_BASE_DELAY_US + 10_000;
    let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
    assert_eq!(client.stats().udp_renegotiate_attempts, 0);

    // Case B: Re-establish UDP, hit bind timeout again, then receive ACK with changed flags.
    client.handle_video_config_ack(&udp_ack, now_us);
    assert!(client.stats().udp_active);
    for _ in 0..4 {
        now_us += K_LAN_UDP_BIND_RETRY_DELAY_US + 10_000;
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
    }
    assert!(client.stats().udp_fallback_recoverable);

    let mut changed_flags_ack = udp_ack;
    changed_flags_ack.flags = K_LAN_VIDEO_CONFIG_FLAG_ACK
        | K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP
        | K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP;
    client.handle_video_config_ack(&changed_flags_ack, now_us);
    assert!(
        !client.stats().udp_fallback_recoverable,
        "unexpected FALLBACK_TCP flag combination must clear recoverable_udp_fallback"
    );

    client.disconnect();
    udp_sender.stop();
    stop.store(true, Ordering::Release);
    host_thread.join().unwrap();
    let _ = fs::remove_file(host_store);
    let _ = fs::remove_file(client_store);
}

#[test]
fn runtime_udp_blackhole_falls_back_to_tcp_then_renegotiates_to_udp() {
    use deskmate_transport::lan_client_service::{
        K_LAN_FEEDBACK_INTERVAL_US, K_LAN_UDP_STALL_FEEDBACK_DELAY_US,
    };
    use deskmate_transport::lan_host_service::K_LAN_UDP_RUNTIME_STALL_TIMEOUT_NS;

    let (
        mut client,
        mut device_session,
        mut host_session,
        udp_sender,
        clock,
        stop,
        host_thread,
        host_store,
        client_store,
    ) = setup_streaming_lan_pair("runtime_udp_blackhole", false);

    let stream_id = device_session.video_stream_id();
    let mut now_us = 1_000_000u64;
    let mut now_ns = now_us * 1_000;
    assert!(client.ensure_video_config(&mut device_session, stream_id, 0, now_us));

    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            let ack = udp_sender.handle_video_config(&cfg_req, now_ns);
            let _ = host_session.send_lan_video_config(&ack);
        }
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
        let _ = udp_sender.pump_bind_packets(now_ns);
        if client.stats().udp_active && udp_sender.is_udp_bound() {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(client.stats().udp_active);
    assert!(udp_sender.is_udp_bound());

    // Step 1: Normal UDP video delivery so received_any_udp = true on client.
    let mut received_initial = 0usize;
    let sample_frame = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0x10, 0x20, 0x30];
    for i in 0..3u64 {
        now_us += 16_667;
        now_ns = now_us * 1_000;
        assert_eq!(
            udp_sender.send_video_frame(&sample_frame, now_us, i == 0, i == 0, now_ns),
            LanVideoSendOutcome::UdpSent
        );
        let step_deadline = Instant::now() + Duration::from_millis(500);
        while Instant::now() < step_deadline {
            let out = client.pump_media(&mut device_session, now_us, 16_667, 500);
            received_initial += out.udp_frames.len();
            if received_initial > i as usize {
                break;
            }
            thread::sleep(Duration::from_millis(1));
        }
    }
    assert_eq!(received_initial, 3);

    // Deliver initial healthy 0x1C feedback (rx_bitrate_kbps > 0) to host.
    now_us += K_LAN_FEEDBACK_INTERVAL_US;
    let fb_out = client.pump_media(&mut device_session, now_us, 16_667, 500);
    assert!(fb_out.feedback_sent);
    let mut saw_positive_fb = false;
    let deadline = Instant::now() + Duration::from_secs(1);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for fb in host_session.take_lan_transport_feedback_messages() {
            if fb.rx_bitrate_kbps > 0 {
                saw_positive_fb = true;
            }
            udp_sender.on_transport_feedback(&fb);
        }
        if saw_positive_fb {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(
        saw_positive_fb,
        "expected initial healthy UDP feedback with rx_bitrate_kbps > 0"
    );

    // Step 2: Simulate complete Host->Client UDP black hole while TCP stays alive
    // and Host continues sending new video frames every 200ms.
    let blackhole_start_us = now_us;
    let mut saw_zero_fb = false;
    let mut host_fallback_cfg = None;
    for _ in 0..10 {
        now_us += 200_000;
        now_ns = now_us * 1_000;
        let _ = udp_sender.send_video_frame_with_drop_filter(
            &sample_frame,
            now_us,
            false,
            false,
            now_ns,
            Some(&mut |_| true),
        );
        let _ = udp_sender.pump_bind_packets(now_ns);
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
        let drain_deadline = Instant::now() + Duration::from_millis(40);
        while Instant::now() < drain_deadline {
            device_session.pump();
            host_session.pump();
            for fb in host_session.take_lan_transport_feedback_messages() {
                if fb.rx_bitrate_kbps == 0 {
                    saw_zero_fb = true;
                }
                udp_sender.on_transport_feedback(&fb);
            }
            thread::sleep(Duration::from_millis(1));
        }
        if let Some(cfg) = udp_sender.take_pending_fallback_config() {
            host_fallback_cfg = Some(cfg);
            break;
        }
    }
    let elapsed_to_fallback_us = now_us - blackhole_start_us;
    assert!(
        now_us - blackhole_start_us >= K_LAN_UDP_STALL_FEEDBACK_DELAY_US,
        "expected elapsed >= stall feedback delay"
    );
    assert!(
        saw_zero_fb,
        "client must emit rx_bitrate_kbps=0 feedback during runtime UDP black hole"
    );
    assert!(
        elapsed_to_fallback_us <= 2_000_000,
        "host must fall back to TCP within 2s, took {}us",
        elapsed_to_fallback_us
    );
    assert!(
        elapsed_to_fallback_us * 1_000 >= K_LAN_UDP_RUNTIME_STALL_TIMEOUT_NS,
        "host must wait for stall timeout before falling back"
    );
    assert!(udp_sender.is_fallback_tcp());
    assert!(udp_sender.is_runtime_udp_stalled());
    assert_eq!(udp_sender.runtime_udp_stall_events(), 1);
    let fb_cfg = host_fallback_cfg.expect("host must emit proactive fallback LanVideoConfig");
    assert_ne!(fb_cfg.flags & K_LAN_VIDEO_CONFIG_FLAG_ACK, 0);
    assert_ne!(fb_cfg.flags & K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP, 0);
    assert_ne!(
        fb_cfg.udp_port, 0,
        "temporary runtime fallback must keep udp_port non-zero so client stays recoverable"
    );

    // Step 3: Forward host proactive fallback config over TCP -> client falls back
    // recoverably, requests recovery IDR, and recovers video over TCP.
    // A repeat in the same TCP read must leave the first fallback's IDR pending.
    for _ in 0..2 {
        assert_eq!(
            host_session.send_lan_video_config(&fb_cfg),
            SessionCommandStatus::Ok
        );
    }
    let mut client_requested_idr = false;
    let mut tcp_idr_sent = false;
    let mut client_got_tcp_frame = false;
    let tcp_recovery_payload = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0xDE, 0xAD, 0xBE, 0xEF];
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        host_session.pump();
        device_session.pump();
        let out = client.pump_media(&mut device_session, now_us, 16_667, 500);
        if out.should_request_idr {
            client_requested_idr = true;
        }
        if !tcp_idr_sent && host_session.pending_idr_request().is_some() {
            assert_eq!(
                host_session.send_video_frame(&tcp_recovery_payload, now_us, true),
                deskmate_protocol::session::VideoSendStatus::Sent
            );
            tcp_idr_sent = true;
        }
        for f in device_session.take_video_frames() {
            if f.payload == tcp_recovery_payload {
                client_got_tcp_frame = true;
            }
        }
        if client_requested_idr && tcp_idr_sent && client_got_tcp_frame {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(client.stats().fallback_tcp);
    assert!(!client.stats().udp_active);
    assert!(
        client.stats().udp_fallback_recoverable,
        "host proactive temporary TCP fallback must keep udp_fallback_recoverable=true"
    );
    assert!(
        client_requested_idr,
        "client must request recovery IDR on fallback"
    );
    assert!(
        tcp_idr_sent,
        "host must receive IDR request on TCP fallback"
    );
    assert!(
        client_got_tcp_frame,
        "client must recover video via TCP recovery IDR"
    );

    // Step 4: Restore UDP channel and advance past renegotiation backoff -> switch back to UDP.
    now_us += K_LAN_UDP_RENEGOTIATE_BASE_DELAY_US + 10_000;
    now_ns = now_us * 1_000;
    let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
    assert_eq!(client.stats().udp_renegotiate_attempts, 1);

    let mut reneg_ready = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            assert_eq!(cfg_req.flags & K_LAN_VIDEO_CONFIG_FLAG_FALLBACK_TCP, 0);
            let ack = udp_sender.handle_video_config(&cfg_req, now_ns);
            let _ = host_session.send_lan_video_config(&ack);
        }
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
        let _ = udp_sender.pump_bind_packets(now_ns);
        if client.stats().udp_active && udp_sender.is_udp_bound() {
            reneg_ready = true;
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(reneg_ready, "renegotiated UDP did not become active");
    assert!(!udp_sender.is_fallback_tcp());
    assert!(!udp_sender.is_runtime_udp_stalled());

    let recovered_udp_payload = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0xCA, 0xFE, 0xBA, 0xBE];
    assert_eq!(
        udp_sender.send_video_frame(&recovered_udp_payload, now_us, true, true, now_ns),
        LanVideoSendOutcome::UdpSent
    );
    let mut got_udp_after_restore = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        let out = client.pump_media(&mut device_session, now_us, 16_667, 500);
        if out
            .udp_frames
            .iter()
            .any(|f| f.payload == recovered_udp_payload)
        {
            got_udp_after_restore = true;
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(got_udp_after_restore);
    assert!(client.stats().udp_active);
    assert!(!client.stats().fallback_tcp);
    assert_eq!(client.stats().udp_renegotiate_successes, 1);
    assert_eq!(client.stats().transport_label, "LAN UDP");

    let _ = clock.now_ns();
    client.disconnect();
    udp_sender.stop();
    stop.store(true, Ordering::Release);
    host_thread.join().unwrap();
    let _ = fs::remove_file(host_store);
    let _ = fs::remove_file(client_store);
}

#[test]
fn static_desktop_does_not_trigger_runtime_udp_fallback() {
    use deskmate_transport::lan_client_service::K_LAN_FEEDBACK_INTERVAL_US;

    let (
        mut client,
        mut device_session,
        mut host_session,
        udp_sender,
        _clock,
        stop,
        host_thread,
        host_store,
        client_store,
    ) = setup_streaming_lan_pair("static_desktop_udp", false);

    let stream_id = device_session.video_stream_id();
    let mut now_us = 1_000_000u64;
    let mut now_ns = now_us * 1_000;
    assert!(client.ensure_video_config(&mut device_session, stream_id, 0, now_us));

    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            let ack = udp_sender.handle_video_config(&cfg_req, now_ns);
            let _ = host_session.send_lan_video_config(&ack);
        }
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
        let _ = udp_sender.pump_bind_packets(now_ns);
        if client.stats().udp_active && udp_sender.is_udp_bound() {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(client.stats().udp_active);

    // Send 3 initial frames over UDP and deliver healthy feedback.
    let sample_frame = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0x42, 0x43, 0x44];
    let mut rx_count = 0usize;
    for i in 0..3u64 {
        now_us += 16_667;
        now_ns = now_us * 1_000;
        assert_eq!(
            udp_sender.send_video_frame(&sample_frame, now_us, i == 0, i == 0, now_ns),
            LanVideoSendOutcome::UdpSent
        );
        let step_deadline = Instant::now() + Duration::from_millis(500);
        while Instant::now() < step_deadline {
            let out = client.pump_media(&mut device_session, now_us, 16_667, 500);
            rx_count += out.udp_frames.len();
            if rx_count > i as usize {
                break;
            }
            thread::sleep(Duration::from_millis(1));
        }
    }
    assert_eq!(rx_count, 3);

    // Simulate truly static desktop: host sends ZERO new video frames for 2.5s while TCP stays healthy.
    for _ in 0..10 {
        now_us += K_LAN_FEEDBACK_INTERVAL_US;
        now_ns = now_us * 1_000;
        let _ = udp_sender.pump_bind_packets(now_ns);
        let _ = client.pump_media(&mut device_session, now_us, 16_667, 500);
        let drain_deadline = Instant::now() + Duration::from_millis(25);
        while Instant::now() < drain_deadline {
            device_session.pump();
            host_session.pump();
            for fb in host_session.take_lan_transport_feedback_messages() {
                udp_sender.on_transport_feedback(&fb);
            }
            thread::sleep(Duration::from_millis(1));
        }
    }

    assert!(client.stats().udp_active, "static desktop must stay on UDP");
    assert!(!client.stats().fallback_tcp);
    assert_eq!(client.stats().transport_label, "LAN UDP");
    assert!(udp_sender.is_udp_bound());
    assert!(!udp_sender.is_fallback_tcp());
    assert!(!udp_sender.is_runtime_udp_stalled());
    assert_eq!(udp_sender.runtime_udp_stall_events(), 0);
    assert!(udp_sender.take_pending_fallback_config().is_none());

    // After 2.5s of static desktop, sending a single new frame must still go over UDP cleanly.
    now_us += 16_667;
    now_ns = now_us * 1_000;
    let resume_frame = vec![0x00, 0x00, 0x00, 0x01, 0x41, 0x77, 0x88, 0x99];
    assert_eq!(
        udp_sender.send_video_frame(&resume_frame, now_us, false, false, now_ns),
        LanVideoSendOutcome::UdpSent
    );
    assert!(!udp_sender.is_fallback_tcp());
    let mut got_resume = false;
    let deadline = Instant::now() + Duration::from_secs(1);
    while Instant::now() < deadline {
        let out = client.pump_media(&mut device_session, now_us, 16_667, 500);
        if out.udp_frames.iter().any(|f| f.payload == resume_frame) {
            got_resume = true;
            break;
        }
        thread::sleep(Duration::from_millis(1));
    }
    assert!(
        got_resume,
        "frame after static desktop must arrive over UDP"
    );

    client.disconnect();
    udp_sender.stop();
    stop.store(true, Ordering::Release);
    host_thread.join().unwrap();
    let _ = fs::remove_file(host_store);
    let _ = fs::remove_file(client_store);
}

#[test]
fn second_reference_loss_within_250ms_gates_p_frames_and_defers_idr() {
    use deskmate_protocol::lan_crypto::ed25519_derive_public_key;
    use deskmate_protocol::lan_transport::{
        EncryptedByteIo, LanHandshake, LanHandshakeConfig, LanHandshakeRole, LanHandshakeState,
    };
    use deskmate_protocol::lan_video::K_LAN_IDR_THROTTLE_US;
    use deskmate_protocol::protocol::LanVideoConfigMessage;
    use deskmate_transport::lan_socket::TcpListener;

    let client_store = temp_store_path("second_ref_loss_client");
    let clock = SteadyClock::new();
    let listener = TcpListener::bind("127.0.0.1:0".parse().unwrap(), true).unwrap();
    let tcp_port = listener.local_addr().unwrap().port();
    let host_udp = std::net::UdpSocket::bind("127.0.0.1:0").unwrap();
    let host_udp_port = host_udp.local_addr().unwrap().port();

    let host_thread = thread::spawn(move || {
        let mut server_tcp = loop {
            if let Ok(Some(sock)) = listener.accept() {
                break sock;
            }
            thread::sleep(Duration::from_millis(2));
        };
        let mut host_seed = [0u8; 32];
        fill_os_random(&mut host_seed).unwrap();
        let mut host_pub = [0u8; 32];
        ed25519_derive_public_key(&host_seed, &mut host_pub);
        let mut eph_priv = [0u8; 32];
        let mut rand_nonce = [0u8; 32];
        fill_os_random(&mut eph_priv).unwrap();
        fill_os_random(&mut rand_nonce).unwrap();
        #[allow(clippy::field_reassign_with_default)]
        let mut hs_cfg = LanHandshakeConfig::default();
        hs_cfg.role = LanHandshakeRole::Host;
        hs_cfg.mode = LanHandshakeMode::FirstPairPin;
        hs_cfg.ed25519_seed = host_seed;
        hs_cfg.ed25519_public = host_pub;
        hs_cfg.ephemeral_x25519_private = eph_priv;
        hs_cfg.random_nonce = rand_nonce;
        hs_cfg.device_name = "RefLossHost".to_string();
        hs_cfg.platform = ClientPlatform::Unknown;
        hs_cfg.pin = "135791".to_string();
        hs_cfg.pbkdf2_iterations = 100;
        let mut hs = LanHandshake::new(hs_cfg);
        hs.start();
        let deadline = Instant::now() + Duration::from_secs(3);
        while hs.state() != LanHandshakeState::Completed
            && hs.state() != LanHandshakeState::Failed
            && Instant::now() < deadline
        {
            hs.pump(&mut server_tcp);
            thread::sleep(Duration::from_millis(2));
        }
        assert_eq!(hs.state(), LanHandshakeState::Completed);
        let keys = hs.session_keys().unwrap().clone();
        (server_tcp, keys)
    });

    let mut cstore = LanClientTrustStore::new();
    cstore
        .load_or_create(&client_store.to_string_lossy())
        .unwrap();
    let mut client = LanClientSession::new();
    let req = LanConnectRequest {
        host_ip: "127.0.0.1".to_string(),
        tcp_port,
        pin: "135791".to_string(),
        device_name: "RefLossClient".to_string(),
        client_platform: ClientPlatform::HarmonyOS,
        fec_mode: LanFecMode::Off,
        allow_loopback: true,
        handshake_timeout_ms: 3000,
        pbkdf2_iterations: 100,
        ..Default::default()
    };
    assert_eq!(
        client.connect(cstore.inner_mut(), &req, None),
        LanClientError::None
    );
    let (server_tcp, keys) = host_thread.join().unwrap();
    let host_io = EncryptedByteIo::new(
        server_tcp,
        keys.k_tcp_h2c,
        keys.k_tcp_c2h,
        keys.session_nonce,
    );
    let udp_key = keys.k_udp_video;
    let session_nonce = keys.session_nonce;
    let client_io = client.take_encrypted_io().unwrap();

    let caps = CapabilitySet {
        encoders: vec![VideoEncoder::H264],
        pixel_formats: vec![PixelFormat::Nv12],
        resolutions: vec![DisplayResolution {
            width: 1280,
            height: 720,
            refresh_hz: 60,
        }],
    };
    let mut host_session = HostSession::new(
        host_io,
        clock.clone(),
        HostSessionConfig {
            capabilities: caps.clone(),
            video_stream_id: 1,
            ..HostSessionConfig::default()
        },
        NoopHostBoundary,
    );
    let mut device_session = DeviceSession::new(
        client_io,
        clock.clone(),
        DeviceSessionConfig {
            session_nonce,
            capabilities: caps,
            client_platform: ClientPlatform::HarmonyOS,
            ..DeviceSessionConfig::default()
        },
        NoopDeviceBoundary,
        None,
    );
    host_session.start();
    device_session.start();
    let mut sent_idr = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        host_session.pump();
        device_session.pump();
        if host_session.state() == SessionState::Streaming && !sent_idr {
            let _ = host_session.send_video_frame(&[0x00, 0x00, 0x00, 0x01, 0x65], 100, true);
            sent_idr = true;
        }
        if host_session.state() == SessionState::Streaming
            && device_session.state() == SessionState::Streaming
        {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert_eq!(device_session.state(), SessionState::Streaming);
    let _ = device_session.take_video_frames();

    let stream_id = device_session.video_stream_id();
    let base_us = 1_000_000u64;
    assert!(client.ensure_video_config(&mut device_session, stream_id, 0, base_us));
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline {
        device_session.pump();
        host_session.pump();
        for cfg_req in host_session.take_lan_video_config_messages() {
            let ack = LanVideoConfigMessage {
                flags: K_LAN_VIDEO_CONFIG_FLAG_ACK | K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP,
                udp_port: host_udp_port,
                ..cfg_req
            };
            let _ = host_session.send_lan_video_config(&ack);
        }
        let _ = client.pump_media(&mut device_session, base_us, 16_667, 500);
        if client.stats().udp_active {
            break;
        }
        thread::sleep(Duration::from_millis(2));
    }
    assert!(client.stats().udp_active);
    let client_udp_addr: std::net::SocketAddr =
        format!("127.0.0.1:{}", client.stats().local_udp_port)
            .parse()
            .unwrap();

    let mut frag = LanVideoFragmenter::new(
        udp_key,
        session_nonce,
        stream_id,
        0,
        K_DEFAULT_LAN_SHARD_PAYLOAD,
    );
    let wait_for_datagrams = |client: &mut LanClientSession,
                              dev: &mut DeviceSession<_, _, _>,
                              expected_accepted: u64,
                              now_us: u64| {
        let mut out_frames = Vec::new();
        let mut requested_idr = false;
        let mut saw_ref_loss = false;
        let deadline = Instant::now() + Duration::from_secs(1);
        while Instant::now() < deadline {
            let out = client.pump_media(dev, now_us, 16_667, 500);
            requested_idr |= out.should_request_idr;
            saw_ref_loss |= out.reference_loss_detected;
            out_frames.extend(out.udp_frames);
            if client.stats().udp_datagrams_accepted >= expected_accepted {
                break;
            }
            thread::sleep(Duration::from_millis(1));
        }
        assert_eq!(client.stats().udp_datagrams_accepted, expected_accepted);
        (out_frames, requested_idr, saw_ref_loss)
    };

    // Frame 1 (initial IDR).
    let f1 = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0x01];
    let d1 = frag.fragment_and_encrypt(&f1, 1, 1_000, true, false, 0, LanFecMode::Off);
    host_udp.send_to(&d1.datagrams[0], client_udp_addr).unwrap();
    let (frames, req_idr, ref_loss) =
        wait_for_datagrams(&mut client, &mut device_session, 1, base_us);
    assert_eq!(frames.len(), 1);
    assert!(!req_idr);
    assert!(!ref_loss);

    // t = 0ms: Frame 2 dropped, Frame 3 (P-frame) arrives -> Loss #1 requests IDR and gates session.
    let f3 = vec![0x00, 0x00, 0x00, 0x01, 0x41, 0x03];
    let d3 = frag.fragment_and_encrypt(&f3, 3, 17_000, false, false, 0, LanFecMode::Off);
    host_udp.send_to(&d3.datagrams[0], client_udp_addr).unwrap();
    let (frames, req_idr, ref_loss) =
        wait_for_datagrams(&mut client, &mut device_session, 2, base_us);
    assert!(frames.is_empty(), "P-frame 3 must be gated on Loss #1");
    assert!(req_idr);
    assert!(ref_loss);
    assert!(device_session.recovery_gated());

    // t = 40ms: Recovery IDR #1 (Frame 4) clears recovery gate.
    let f4 = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0x04];
    let d4 = frag.fragment_and_encrypt(&f4, 4, 40_000, true, true, 0, LanFecMode::Off);
    host_udp.send_to(&d4.datagrams[0], client_udp_addr).unwrap();
    let (frames, req_idr, ref_loss) =
        wait_for_datagrams(&mut client, &mut device_session, 3, base_us + 40_000);
    assert_eq!(frames.len(), 1);
    assert_eq!(frames[0].payload, f4);
    assert!(!req_idr);
    assert!(!ref_loss);
    assert!(!device_session.recovery_gated());

    // t = 100ms (inside 250ms cooldown): Frame 5 dropped, Frame 6 (P-frame) arrives ->
    // IDR request is throttled, but local gate MUST drop P-frame 6 immediately!
    let f6 = vec![0x00, 0x00, 0x00, 0x01, 0x41, 0x06];
    let d6 = frag.fragment_and_encrypt(&f6, 6, 100_000, false, false, 0, LanFecMode::Off);
    host_udp.send_to(&d6.datagrams[0], client_udp_addr).unwrap();
    let (frames, req_idr, ref_loss) =
        wait_for_datagrams(&mut client, &mut device_session, 4, base_us + 100_000);
    assert!(
        frames.is_empty(),
        "P-frame 6 after second loss inside 250ms MUST NOT reach decoder"
    );
    assert!(
        !req_idr,
        "network IDR request must still be throttled at 100ms"
    );
    assert!(ref_loss, "second reference loss must still be reported");
    assert!(!device_session.recovery_gated());

    // t = 108ms: Subsequent P-frame 7 depending on corrupted reference MUST ALSO be dropped!
    let f7 = vec![0x00, 0x00, 0x00, 0x01, 0x41, 0x07];
    let d7 = frag.fragment_and_encrypt(&f7, 7, 108_000, false, false, 0, LanFecMode::Off);
    host_udp.send_to(&d7.datagrams[0], client_udp_addr).unwrap();
    let (frames, req_idr, _ref_loss) =
        wait_for_datagrams(&mut client, &mut device_session, 5, base_us + 108_000);
    assert!(
        frames.is_empty(),
        "P-frame 7 depending on corrupted reference MUST be blocked by recovery gate"
    );
    assert!(
        !req_idr,
        "network IDR request must still be throttled at 108ms"
    );

    // t = 250ms: Deferred IDR MUST fire automatically and promote gate to DeviceSession!
    let out_defer = client.pump_media(
        &mut device_session,
        base_us + K_LAN_IDR_THROTTLE_US,
        16_667,
        500,
    );
    assert!(
        out_defer.should_request_idr,
        "deferred IDR must fire once 250ms cooldown expires"
    );
    assert!(
        device_session.recovery_gated(),
        "session recovery gate must activate when deferred IDR fires"
    );

    // t = 290ms: Recovery IDR #2 (Frame 8) clears gate and resumes normal output.
    let f8 = vec![0x00, 0x00, 0x00, 0x01, 0x65, 0x08];
    let d8 = frag.fragment_and_encrypt(&f8, 8, 290_000, true, true, 0, LanFecMode::Off);
    host_udp.send_to(&d8.datagrams[0], client_udp_addr).unwrap();
    let (frames, req_idr, _) =
        wait_for_datagrams(&mut client, &mut device_session, 6, base_us + 290_000);
    assert_eq!(frames.len(), 1);
    assert_eq!(frames[0].payload, f8);
    assert!(!req_idr);
    assert!(!device_session.recovery_gated());

    // t = 306ms: Subsequent P-frame 9 flows normally.
    let f9 = vec![0x00, 0x00, 0x00, 0x01, 0x41, 0x09];
    let d9 = frag.fragment_and_encrypt(&f9, 9, 306_000, false, false, 0, LanFecMode::Off);
    host_udp.send_to(&d9.datagrams[0], client_udp_addr).unwrap();
    let (frames, req_idr, _) =
        wait_for_datagrams(&mut client, &mut device_session, 7, base_us + 306_000);
    assert_eq!(frames.len(), 1);
    assert_eq!(frames[0].payload, f9);
    assert!(!req_idr);

    client.disconnect();
    let _ = fs::remove_file(client_store);
}
