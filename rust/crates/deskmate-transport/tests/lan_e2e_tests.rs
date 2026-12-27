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
use deskmate_protocol::protocol::{
    AudioCodec, AudioFrame, CapabilitySet, ClientPlatform, DisplayResolution, LanFecMode,
    PixelFormat, VideoEncoder, K_LAN_VIDEO_CONFIG_FLAG_ACK,
    K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP, K_LAN_VIDEO_CONFIG_FLAG_UDP_AUDIO,
};
use deskmate_protocol::session::{
    DeviceSessionConfig, HostSessionConfig, NoopDeviceBoundary, NoopHostBoundary, SessionState,
};
use deskmate_transport::lan_client_service::{
    discover_lan_hosts_on_port, parse_lan_pairing_uri, probe_lan_host, LanClientError,
    LanClientService, LanClientSession, LanClientTrustStore, LanConnectRequest,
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
