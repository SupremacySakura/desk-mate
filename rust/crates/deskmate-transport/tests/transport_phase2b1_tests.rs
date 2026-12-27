//! Integration tests for Phase 2B-1 modules migrated from `apps/common/`:
//! `clipboard_sync`, `input_frames`, `session_profile`, `input_share`,
//! `update_crypto`, and `update_manifest`.

use std::cmp::Ordering;
use std::collections::BTreeMap;
use std::fs;
use std::sync::{Arc, Mutex};

use deskmate_protocol::protocol::{
    decode_input_payload, encode_input_payload, fnv1a_32, ClientPlatform, InputKind,
    K_CLIPBOARD_MAX_UTF8_BYTES, K_INPUT_FLAG_CONTACT_COUNT_MASK, K_INPUT_FLAG_CONTACT_COUNT_SHIFT,
    K_INPUT_FLAG_FRAME_COMMIT, K_INPUT_FLAG_PRIMARY_BUTTON, K_MAX_CAPABILITY_ITEMS,
};
use deskmate_transport::aoa::{
    AOA_GET_PROTOCOL, AOA_REGISTER_HID, AOA_SEND_HID_EVENT, AOA_SET_HID_REPORT_DESC,
    AOA_UNREGISTER_HID,
};
use deskmate_transport::aoa_hid::{
    AoaHidController, KeyboardHidReport, MouseHidReport, UsbControlTransport, AOA_HID_KEYBOARD_ID,
    AOA_HID_MOUSE_ID, USB_ERR_IO, USB_ERR_NO_DEVICE, USB_ERR_PIPE, USB_ERR_TIMEOUT,
};
use deskmate_transport::clipboard_sync::{
    ClipboardLoopGuard, ClipboardOutgoingDecision, K_CLIPBOARD_LOOP_SUPPRESSION_WINDOW_MS,
};
use deskmate_transport::input_frames::{TouchSample, TouchTracker};
use deskmate_transport::input_share::{
    evaluate_input_share_entry_gates, input_share_gate_reason_name, input_share_state_name,
    ConsentChoice, DiagnosticSnapshot, InputShareEngine, InputShareEntryConfig,
    InputShareForwardStatus, InputShareGateReason, InputShareHostOs, InputShareHotkey,
    InputShareShortcutMode, InputShareState, ResourceDirective, HID_KEY_A, HID_KEY_C,
    HID_KEY_DELETE_FORWARD, HID_KEY_ESCAPE, HID_KEY_F, HID_KEY_L, HID_KEY_Q, HID_KEY_V, HID_KEY_X,
    HID_KEY_Z, HID_MOD_LEFT_ALT, HID_MOD_LEFT_CTRL, HID_MOD_LEFT_GUI, HID_MOD_LEFT_SHIFT,
    HID_MOD_RIGHT_CTRL, HID_MOD_RIGHT_GUI,
};
use deskmate_transport::session_profile::{
    make_device_session_config, make_host_session_config, K_AOA_HANDSHAKE_TIMEOUT_NS,
    K_VIDEO_FRAGMENT_PAYLOAD,
};
use deskmate_transport::update_crypto::{
    ed25519_verify, hex_decode, hex_encode, sha256, sha256_file, sha512,
};
use deskmate_transport::update_manifest::{
    apply_mirror_prefix, compare_semver, is_newer_version, parse_semver, parse_update_manifest,
    verify_artifact_signature, SemVer, DEFAULT_RELEASES_URL, UPDATE_PUBLIC_KEY_HEX,
};

// ============================================================================
// clipboard_sync tests (from platform_tests.cpp)
// ============================================================================

#[test]
fn test_clipboard_loop_guard_and_utf8_limits() {
    let guard = ClipboardLoopGuard::default();
    assert_eq!(
        guard.suppression_window_ms(),
        K_CLIPBOARD_LOOP_SUPPRESSION_WINDOW_MS
    );
    assert_eq!(guard.suppression_window_ms(), 1500);

    // Empty string is ignored.
    let res = guard.evaluate_local_change(b"", 1000);
    assert_eq!(res.decision, ClipboardOutgoingDecision::IgnoreEmpty);
    assert_eq!(res.utf8_bytes, 0);

    // Chinese + 4-byte Emoji UTF-8 FNV-1a consistency and loop suppression window.
    let text_zh_emoji = "\u{684C}\u{4F34}\u{526F}\u{5C4F} \u{1F680}\u{1F3A8}".as_bytes(); // "桌伴副屏 🚀🎨"
    let expected_hash = fnv1a_32(text_zh_emoji);
    assert_ne!(expected_hash, 0);

    // Normal send before any remote write.
    let res = guard.evaluate_local_change(text_zh_emoji, 1000);
    assert_eq!(res.decision, ClipboardOutgoingDecision::Send);
    assert_eq!(res.content_hash32, expected_hash);
    assert_eq!(res.utf8_bytes, text_zh_emoji.len());

    // Record remote write at t=2000: same hash suppressed within < 1500 ms.
    guard.record_remote_write(text_zh_emoji, 2000);
    assert_eq!(guard.last_remote_hash32(), expected_hash);
    assert_eq!(
        guard.evaluate_local_change(text_zh_emoji, 2000).decision,
        ClipboardOutgoingDecision::SuppressLoop
    );
    assert_eq!(
        guard.evaluate_local_change(text_zh_emoji, 3499).decision,
        ClipboardOutgoingDecision::SuppressLoop
    );

    // Different content hash is allowed even inside the 1500 ms window.
    let other = "hello DeskMate \u{1F600}".as_bytes();
    let res = guard.evaluate_local_change(other, 2500);
    assert_eq!(res.decision, ClipboardOutgoingDecision::Send);
    assert_eq!(res.content_hash32, fnv1a_32(other));

    // Same hash is allowed once the 1500 ms window expires (>= 3500 ms).
    let res = guard.evaluate_local_change(text_zh_emoji, 3500);
    assert_eq!(res.decision, ClipboardOutgoingDecision::Send);
    assert_eq!(res.content_hash32, expected_hash);

    // Exactly 64 KiB (65536 bytes) is allowed; 65537 bytes returns TooLarge.
    let max_ok = vec![b'a'; K_CLIPBOARD_MAX_UTF8_BYTES];
    let res = guard.evaluate_local_change(&max_ok, 5000);
    assert_eq!(res.decision, ClipboardOutgoingDecision::Send);
    assert_eq!(res.utf8_bytes, K_CLIPBOARD_MAX_UTF8_BYTES);
    assert_eq!(res.content_hash32, fnv1a_32(&max_ok));

    let too_large = vec![b'a'; K_CLIPBOARD_MAX_UTF8_BYTES + 1];
    let res = guard.evaluate_local_change(&too_large, 5000);
    assert_eq!(res.decision, ClipboardOutgoingDecision::TooLarge);
    assert_eq!(res.utf8_bytes, K_CLIPBOARD_MAX_UTF8_BYTES + 1);

    // Invalid UTF-8 bytes are rejected.
    let bad_utf8: [u8; 3] = [0xFF, 0xFE, 0x80];
    assert_eq!(
        guard.evaluate_local_change(&bad_utf8, 5000).decision,
        ClipboardOutgoingDecision::InvalidUtf8
    );

    // Reset clears suppression state.
    guard.record_remote_write(text_zh_emoji, 6000);
    assert_eq!(
        guard.evaluate_local_change(text_zh_emoji, 6100).decision,
        ClipboardOutgoingDecision::SuppressLoop
    );
    guard.reset();
    assert_eq!(
        guard.evaluate_local_change(text_zh_emoji, 6100).decision,
        ClipboardOutgoingDecision::Send
    );
}

// ============================================================================
// session_profile tests (from platform_tests.cpp)
// ============================================================================

#[test]
fn test_host_profile_keeps_12k_fragment_budget() {
    let config = make_host_session_config(0x11223344, 7, 2800, 1840, 120, true, true);
    assert_eq!(
        config.limits.video_fragment_payload,
        K_VIDEO_FRAGMENT_PAYLOAD
    );
    assert_eq!(config.limits.video_fragment_payload, 12 * 1024);
    assert_eq!(config.limits.stage_timeout_ns, K_AOA_HANDSHAKE_TIMEOUT_NS);
    assert_eq!(config.capabilities.encoders.len(), 2);
    assert_eq!(config.capabilities.resolutions[0].width, 2800);
    assert!(config.accept_device_resolution);

    let device =
        make_device_session_config(0x55667788, 2800, 1840, 120, true, ClientPlatform::Unknown);
    assert_eq!(device.capabilities.encoders.len(), 2);
    assert!(device.capabilities.resolutions.len() <= K_MAX_CAPABILITY_ITEMS);
    assert_eq!(device.capabilities.resolutions[0].width, 2800);
    assert_eq!(device.capabilities.resolutions[0].height, 1840);

    let portrait =
        make_device_session_config(0x55667789, 1260, 2600, 120, true, ClientPlatform::Unknown);
    assert!(!portrait.capabilities.resolutions.is_empty());
    assert_eq!(portrait.capabilities.resolutions[0].width, 1260);
    assert_eq!(portrait.capabilities.resolutions[0].height, 2600);
    for res in &portrait.capabilities.resolutions {
        assert!(res.height > res.width);
    }
}

// ============================================================================
// input_frames tests (from platform_tests.cpp)
// ============================================================================

#[test]
fn test_touch_tracker_emits_committed_multitouch_frames() {
    let mut tracker = TouchTracker::default();
    tracker.set_viewport(1000, 500);
    let down = [TouchSample {
        pointer_id: 11,
        x: 250.0,
        y: 125.0,
        pressed: true,
    }];
    let events = tracker.update(&down, false);
    assert_eq!(events.len(), 1);
    assert_eq!(events[0].kind, InputKind::TouchDown);
    assert_eq!(events[0].pointer_id, 0);
    assert!((events[0].x - 0.25).abs() < 0.0001);
    assert!((events[0].y - 0.25).abs() < 0.0001);
    assert_ne!(events[0].flags & K_INPUT_FLAG_FRAME_COMMIT, 0);
    assert_ne!(events[0].flags & K_INPUT_FLAG_PRIMARY_BUTTON, 0);
    assert_eq!(
        (events[0].flags & K_INPUT_FLAG_CONTACT_COUNT_MASK) >> K_INPUT_FLAG_CONTACT_COUNT_SHIFT,
        1
    );

    let both = [
        TouchSample {
            pointer_id: 11,
            x: 500.0,
            y: 250.0,
            pressed: true,
        },
        TouchSample {
            pointer_id: 12,
            x: 750.0,
            y: 400.0,
            pressed: true,
        },
    ];
    let events = tracker.update(&both, false);
    assert_eq!(events.len(), 2);
    assert_eq!(events[0].kind, InputKind::TouchMove);
    assert_eq!(events[1].kind, InputKind::TouchDown);
    assert_ne!(events.last().unwrap().flags & K_INPUT_FLAG_FRAME_COMMIT, 0);
    assert_eq!(
        (events.last().unwrap().flags & K_INPUT_FLAG_CONTACT_COUNT_MASK)
            >> K_INPUT_FLAG_CONTACT_COUNT_SHIFT,
        2
    );

    let one_left = [TouchSample {
        pointer_id: 11,
        x: 500.0,
        y: 250.0,
        pressed: true,
    }];
    let events = tracker.update(&one_left, false);
    assert_eq!(events.len(), 1);
    assert_eq!(events[0].kind, InputKind::TouchUp);
    assert_eq!(events[0].pointer_id, 1);

    let release = tracker.release_all(true);
    assert_eq!(release.len(), 1);
    assert_eq!(release[0].kind, InputKind::TouchCancel);
    assert_eq!(tracker.active_contacts(), 0);
}

#[test]
fn test_touch_tracker_round_trips_wire_payload() {
    let mut tracker = TouchTracker::default();
    tracker.set_viewport(1920, 1080);
    let sample = [TouchSample {
        pointer_id: 3,
        x: 960.0,
        y: 540.0,
        pressed: true,
    }];
    let events = tracker.update(&sample, false);
    assert_eq!(events.len(), 1);
    let payload = encode_input_payload(&events[0]).expect("encode_input_payload");
    assert_eq!(payload.len(), 28);
    let decoded = decode_input_payload(&payload).expect("decode_input_payload");
    assert_eq!(decoded.flags, events[0].flags);
    assert!((decoded.x - 0.5).abs() < 0.0001);
}

#[test]
fn test_touch_tracker_keeps_other_contacts_across_a_move() {
    let mut tracker = TouchTracker::default();
    tracker.set_viewport(1000, 1000);

    let two_down = [
        TouchSample {
            pointer_id: 0,
            x: 100.0,
            y: 100.0,
            pressed: true,
        },
        TouchSample {
            pointer_id: 1,
            x: 900.0,
            y: 900.0,
            pressed: true,
        },
    ];
    let events = tracker.update(&two_down, false);
    assert_eq!(events.len(), 2);
    assert_eq!(tracker.active_contacts(), 2);

    let one_moved = [
        TouchSample {
            pointer_id: 0,
            x: 200.0,
            y: 200.0,
            pressed: true,
        },
        TouchSample {
            pointer_id: 1,
            x: 900.0,
            y: 900.0,
            pressed: true,
        },
    ];
    let events = tracker.update(&one_moved, false);
    assert_eq!(events.len(), 1);
    assert_eq!(events[0].kind, InputKind::TouchMove);
    assert_eq!(events[0].pointer_id, 0);
    assert_eq!(tracker.active_contacts(), 2);

    let only_second = [TouchSample {
        pointer_id: 1,
        x: 900.0,
        y: 900.0,
        pressed: true,
    }];
    let events = tracker.update(&only_second, false);
    assert_eq!(events.len(), 1);
    assert_eq!(events[0].kind, InputKind::TouchUp);
    assert_eq!(events[0].pointer_id, 0);
    assert_eq!(tracker.active_contacts(), 1);
}

#[test]
fn test_touch_tracker_unpressed_sample_emits_touch_up() {
    let mut tracker = TouchTracker::default();
    tracker.set_viewport(1000, 500);

    let down = [TouchSample {
        pointer_id: 7,
        x: 200.0,
        y: 100.0,
        pressed: true,
    }];
    let down_events = tracker.update(&down, false);
    assert_eq!(down_events.len(), 1);
    assert_eq!(down_events[0].kind, InputKind::TouchDown);

    let up = [TouchSample {
        pointer_id: 7,
        x: 300.0,
        y: 250.0,
        pressed: false,
    }];
    let up_events = tracker.update(&up, false);
    assert_eq!(up_events.len(), 1);
    assert_eq!(up_events[0].kind, InputKind::TouchUp);
    assert!((up_events[0].x - 0.3).abs() < 1e-4);
    assert!((up_events[0].y - 0.5).abs() < 1e-4);

    assert!(tracker.release_all(false).is_empty());
}

// ============================================================================
// update_crypto & update_manifest tests (from update_tests.cpp)
// ============================================================================

fn decode_or_die(hex: &str) -> Vec<u8> {
    let mut out = Vec::new();
    assert!(hex_decode(hex, &mut out));
    out
}

#[test]
fn test_sha256_and_sha512() {
    let empty256 = sha256(&[]);
    assert_eq!(
        hex_encode(&empty256),
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
    );

    let abc256 = sha256(b"abc");
    assert_eq!(
        hex_encode(&abc256),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
    );

    let empty512 = sha512(&[]);
    assert_eq!(
        hex_encode(&empty512),
        "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce\
         47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e"
    );

    let abc512 = sha512(b"abc");
    assert_eq!(
        hex_encode(&abc512),
        "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a\
         2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"
    );

    // File hashing check
    let pid = std::process::id();
    let tmp = std::env::temp_dir().join(format!("deskmate_update_sha_test_{pid}.bin"));
    fs::write(&tmp, b"abc").expect("write temp file");
    let (fh, fsize) = sha256_file(&tmp).expect("sha256_file");
    assert_eq!(fsize, 3);
    assert_eq!(fh, abc256);
    let _ = fs::remove_file(&tmp);

    // Chinese / non-ASCII UTF-8 file path hashing check
    let cn_dir = std::env::temp_dir().join(format!("deskmate_中文目录_更新测试_{pid}"));
    let _ = fs::remove_dir_all(&cn_dir);
    fs::create_dir_all(&cn_dir).expect("create cn dir");
    let cn_file = cn_dir.join("桌伴副屏安装包.zip");
    fs::write(&cn_file, b"abc").expect("write cn file");
    let (fh_cn, fsize_cn) = sha256_file(&cn_file).expect("sha256_file cn");
    assert_eq!(fsize_cn, 3);
    assert_eq!(fh_cn, abc256);
    let _ = fs::remove_dir_all(&cn_dir);
}

#[test]
fn test_ed25519_rfc8032_vectors() {
    let vecs = [
        (
            "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
            "",
            "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155\
             5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
        ),
        (
            "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c",
            "72",
            "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da\
             085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00",
        ),
        (
            "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025",
            "af82",
            "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac\
             18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a",
        ),
    ];

    for (pk_hex, msg_hex, sig_hex) in vecs {
        let pk_vec = decode_or_die(pk_hex);
        let msg = decode_or_die(msg_hex);
        let sig_vec = decode_or_die(sig_hex);
        let pk: [u8; 32] = pk_vec.try_into().unwrap();
        let sig: [u8; 64] = sig_vec.try_into().unwrap();

        assert!(ed25519_verify(&pk, &msg, &sig));

        let mut bad_sig = sig;
        bad_sig[10] ^= 0x80;
        assert!(!ed25519_verify(&pk, &msg, &bad_sig));

        let mut bad_pk = pk;
        bad_pk[0] ^= 0x01;
        assert!(!ed25519_verify(&bad_pk, &msg, &sig));

        let mut bad_msg = msg.clone();
        bad_msg.push(0x42);
        assert!(!ed25519_verify(&pk, &bad_msg, &sig));

        // Non-canonical S >= L (set top bit of S) must fail even before curve math
        let mut non_canon_s = sig;
        non_canon_s[63] |= 0x20;
        assert!(!ed25519_verify(&pk, &msg, &non_canon_s));
    }
}

#[test]
fn test_semver() {
    let a = parse_semver("1.2.0").unwrap();
    assert_eq!(a.major, 1);
    assert_eq!(a.minor, 2);
    assert_eq!(a.patch, 0);
    assert!(a.prerelease.is_empty());

    let a = parse_semver("v1.10.2-beta.1").unwrap();
    assert_eq!(a.major, 1);
    assert_eq!(a.minor, 10);
    assert_eq!(a.patch, 2);
    assert_eq!(a.prerelease, "beta.1");

    assert!(parse_semver("1.2").is_none());
    assert!(parse_semver("01.2.0").is_none());
    assert!(parse_semver("1.2.0-").is_none());
    assert!(parse_semver("abc").is_none());

    assert!(is_newer_version("1.2.1", "1.2.0"));
    assert!(is_newer_version("v1.10.0", "1.2.9"));
    assert!(is_newer_version("1.3.0", "1.3.0-beta.1"));
    assert!(!is_newer_version("1.2.0", "1.2.0"));
    assert!(!is_newer_version("1.1.9", "1.2.0"));
    assert!(!is_newer_version("1.3.0-beta.1", "1.3.0"));
    assert_eq!(
        compare_semver(
            &SemVer {
                major: 1,
                minor: 2,
                patch: 0,
                prerelease: String::new(),
            },
            &SemVer {
                major: 1,
                minor: 2,
                patch: 0,
                prerelease: String::new(),
            }
        ),
        Ordering::Equal
    );

    // SemVer 2.0.0 §11.4 prerelease precedence regression checks.
    assert!(is_newer_version("2.4.0-beta.10", "2.4.0-beta.2"));
    assert!(!is_newer_version("2.4.0-beta.2", "2.4.0-beta.10"));
    assert!(is_newer_version("2.4.0-alpha.10", "2.4.0-alpha.2"));
    assert!(!is_newer_version("2.4.0-alpha.2", "2.4.0-alpha.10"));
    assert!(is_newer_version("1.0.0-alpha", "1.0.0-1"));
    assert!(!is_newer_version("1.0.0-1", "1.0.0-alpha"));

    let spec_order = [
        "1.0.0-alpha",
        "1.0.0-alpha.1",
        "1.0.0-alpha.beta",
        "1.0.0-beta",
        "1.0.0-beta.2",
        "1.0.0-beta.11",
        "1.0.0-rc.1",
        "1.0.0",
    ];
    for i in 0..spec_order.len() {
        let vi = parse_semver(spec_order[i]).unwrap();
        assert_eq!(compare_semver(&vi, &vi), Ordering::Equal);
        for j in (i + 1)..spec_order.len() {
            let vj = parse_semver(spec_order[j]).unwrap();
            assert_eq!(compare_semver(&vi, &vj), Ordering::Less);
            assert_eq!(compare_semver(&vj, &vi), Ordering::Greater);
            assert!(is_newer_version(spec_order[j], spec_order[i]));
            assert!(!is_newer_version(spec_order[i], spec_order[j]));
        }
    }

    // Overflow-free comparison for arbitrarily long numeric identifiers.
    assert!(is_newer_version(
        "1.0.0-beta.999999999999999999999999999999",
        "1.0.0-beta.999999999999999999999999999998"
    ));
    assert!(is_newer_version(
        "1.0.0-beta.1000000000000000000000000000000",
        "1.0.0-beta.999999999999999999999999999999"
    ));
    assert!(!is_newer_version(
        "1.0.0-beta.999999999999999999999999999998",
        "1.0.0-beta.999999999999999999999999999999"
    ));

    let sv = |pre: &str| SemVer {
        major: 1,
        minor: 0,
        patch: 0,
        prerelease: pre.to_string(),
    };
    assert_eq!(compare_semver(&sv("0001"), &sv("1")), Ordering::Equal);
    assert_eq!(compare_semver(&sv("0002"), &sv("10")), Ordering::Less);
    assert_eq!(compare_semver(&sv("12a"), &sv("12")), Ordering::Greater);
    assert_eq!(
        compare_semver(&sv("alpha.1"), &sv("alpha.1.0")),
        Ordering::Less
    );
    assert_eq!(
        compare_semver(&sv("alpha-1"), &sv("alpha-2")),
        Ordering::Less
    );
    assert_eq!(compare_semver(&sv("alpha"), &sv("beta")), Ordering::Less);
}

#[test]
fn test_manifest_and_mirror() {
    let manifest_json = r#"{
      "schema": 1,
      "version": "1.3.0",
      "tag": "v1.3.0",
      "published_at": "2026-11-26T00:00:00Z",
      "release_url": "https://github.com/SupremacySakura/desk-mate/releases/tag/v1.3.0",
      "notes": "Auto updater & stability fixes",
      "artifacts": {
        "windows-x64": {
          "url": "https://github.com/SupremacySakura/desk-mate/releases/download/v1.3.0/DeskMate-v1.3.0-windows-x64.zip",
          "sha256": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "size": 1024000,
          "signature": "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
        }
      }
    }"#;

    let m = parse_update_manifest(manifest_json, "windows-x64").expect("parse manifest");
    assert_eq!(m.schema, 1);
    assert_eq!(m.version, "1.3.0");
    let art = m.artifact.expect("windows-x64 artifact");
    assert_eq!(art.size, 1_024_000);
    assert!(!verify_artifact_signature(
        &m.version,
        "windows-x64",
        &art,
        UPDATE_PUBLIC_KEY_HEX
    ));

    // Missing platform is valid manifest with empty optional artifact.
    let m2 = parse_update_manifest(manifest_json, "macos-arm64").expect("parse manifest macos");
    assert!(m2.artifact.is_none());

    // Mirror prefix safety checks.
    let gh =
        "https://github.com/SupremacySakura/desk-mate/releases/latest/download/update-manifest.json";
    assert_eq!(apply_mirror_prefix(gh, ""), gh);
    assert_eq!(
        apply_mirror_prefix(gh, "  https://ghfast.top  "),
        format!("https://ghfast.top/{gh}")
    );
    assert_eq!(
        apply_mirror_prefix(&format!("https://ghfast.top/{gh}"), "https://ghfast.top/"),
        format!("https://ghfast.top/{gh}")
    );
    assert_eq!(apply_mirror_prefix(gh, "http://insecure.example"), gh);
    assert_eq!(apply_mirror_prefix(gh, "https://evil.example/\r\nX: 1"), gh);
    assert_eq!(apply_mirror_prefix(gh, "javascript:alert(1)"), gh);

    // Non-canonical release_url must fall back to DEFAULT_RELEASES_URL.
    let evil_rel = r#"{
      "schema": 1,
      "version": "1.3.0",
      "release_url": "https://evil.example/phish",
      "artifacts": {}
    }"#;
    let m_rel = parse_update_manifest(evil_rel, "windows-x64").expect("evil_rel valid");
    assert_eq!(m_rel.release_url, DEFAULT_RELEASES_URL);

    // Control chars/whitespace in artifact URL must fail.
    let ctrl_url = r#"{
      "schema": 1,
      "version": "1.3.0",
      "artifacts": {
        "windows-x64": {
          "url": "https://github.com/SupremacySakura/desk-mate/a b.zip",
          "sha256": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "size": 100,
          "signature": "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
        }
      }
    }"#;
    assert!(parse_update_manifest(ctrl_url, "windows-x64").is_err());
}

#[test]
fn test_manifest_json_hardening() {
    // Deeply nested JSON (> 32) must be rejected.
    let mut deep = String::new();
    for _ in 0..40 {
        deep.push_str("{\"a\":");
    }
    deep.push('1');
    for _ in 0..40 {
        deep.push('}');
    }
    assert!(parse_update_manifest(&deep, "windows-x64").is_err());

    // Duplicate keys must be rejected.
    let dup = r#"{"schema":1,"schema":1,"version":"1.3.0","artifacts":{}}"#;
    assert!(parse_update_manifest(dup, "windows-x64").is_err());

    // \u0000 must be rejected.
    let nul = r#"{"schema":1,"version":"1.3.0","notes":"a\u0000b","artifacts":{}}"#;
    assert!(parse_update_manifest(nul, "windows-x64").is_err());

    // Lone high and low UTF-16 surrogates must be rejected.
    let lone_hi = r#"{"schema":1,"version":"1.3.0","notes":"\uD83D","artifacts":{}}"#;
    let lone_lo = r#"{"schema":1,"version":"1.3.0","notes":"\uDE00","artifacts":{}}"#;
    let bad_pair = r#"{"schema":1,"version":"1.3.0","notes":"\uD83D\u0041","artifacts":{}}"#;
    assert!(parse_update_manifest(lone_hi, "windows-x64").is_err());
    assert!(parse_update_manifest(lone_lo, "windows-x64").is_err());
    assert!(parse_update_manifest(bad_pair, "windows-x64").is_err());

    // Valid surrogate pair must succeed.
    let good_pair = r#"{"schema":1,"version":"1.3.0","notes":"\uD83D\uDE00","artifacts":{}}"#;
    let m = parse_update_manifest(good_pair, "windows-x64").expect("valid surrogate pair");
    assert_eq!(m.notes.as_bytes(), b"\xF0\x9F\x98\x80");
}

// ============================================================================
// input_share tests (from input_share_tests.cpp)
// ============================================================================

type OutInterceptor = Box<dyn FnMut(u8, u16, u16, &[u8]) -> i32 + Send>;

#[derive(Default)]
struct FakeUsbState {
    protocol_version: u16,
    transfer_count: i32,
    out_interceptor: Option<OutInterceptor>,
    descriptors: BTreeMap<u16, Vec<u8>>,
    registered: BTreeMap<u16, bool>,
    events: Vec<(u16, Vec<u8>)>,
}

struct FakeUsbControlTransport {
    state: Mutex<FakeUsbState>,
}

impl FakeUsbControlTransport {
    fn new() -> Arc<Self> {
        Arc::new(Self {
            state: Mutex::new(FakeUsbState {
                protocol_version: 2,
                ..FakeUsbState::default()
            }),
        })
    }

    fn set_interceptor<F>(&self, f: F)
    where
        F: FnMut(u8, u16, u16, &[u8]) -> i32 + Send + 'static,
    {
        self.state.lock().unwrap().out_interceptor = Some(Box::new(f));
    }

    fn clear_interceptor(&self) {
        self.state.lock().unwrap().out_interceptor = None;
    }

    fn transfer_count(&self) -> i32 {
        self.state.lock().unwrap().transfer_count
    }

    fn any_registered(&self) -> bool {
        self.state
            .lock()
            .unwrap()
            .registered
            .values()
            .any(|&active| active)
    }

    fn last_event_for(&self, id: u16) -> Vec<u8> {
        self.state
            .lock()
            .unwrap()
            .events
            .iter()
            .rev()
            .find(|(ev_id, _)| *ev_id == id)
            .map(|(_, data)| data.clone())
            .unwrap_or_default()
    }

    fn keyboard_event_count(&self) -> usize {
        self.state
            .lock()
            .unwrap()
            .events
            .iter()
            .filter(|(id, _)| *id == AOA_HID_KEYBOARD_ID)
            .count()
    }
}

impl UsbControlTransport for FakeUsbControlTransport {
    fn control_in(&self, request: u8, _value: u16, _index: u16, data: &mut [u8]) -> i32 {
        let st = self.state.lock().unwrap();
        let pv = st.protocol_version;
        drop(st);
        self.state.lock().unwrap().transfer_count += 1;
        if request == AOA_GET_PROTOCOL && data.len() >= 2 {
            data[0] = (pv & 0xFF) as u8;
            data[1] = ((pv >> 8) & 0xFF) as u8;
            return 2;
        }
        USB_ERR_PIPE
    }

    fn control_out(&self, request: u8, value: u16, index: u16, data: &[u8]) -> i32 {
        let mut st = self.state.lock().unwrap();
        st.transfer_count += 1;
        if let Some(ref mut interceptor) = st.out_interceptor {
            let rc = interceptor(request, value, index, data);
            if rc != 0 {
                return rc;
            }
        }
        match request {
            AOA_REGISTER_HID => {
                st.descriptors.insert(value, vec![0; index as usize]);
                st.registered.insert(value, true);
                0
            }
            AOA_SET_HID_REPORT_DESC => {
                let offset = index as usize;
                let Some(desc) = st.descriptors.get_mut(&value) else {
                    return USB_ERR_IO;
                };
                if offset + data.len() > desc.len() {
                    return USB_ERR_IO;
                }
                desc[offset..offset + data.len()].copy_from_slice(data);
                data.len() as i32
            }
            AOA_SEND_HID_EVENT => {
                if !st.registered.get(&value).copied().unwrap_or(false) {
                    return USB_ERR_PIPE;
                }
                st.events.push((value, data.to_vec()));
                data.len() as i32
            }
            AOA_UNREGISTER_HID => {
                st.registered.insert(value, false);
                0
            }
            _ => USB_ERR_PIPE,
        }
    }
}

fn verified_config(os: InputShareHostOs) -> InputShareEntryConfig {
    InputShareEntryConfig {
        host_os: os,
        combination_verified: true,
        aoa_protocol_version: 2,
        is_usb_aoa_transport: true,
        hotkey_reclaim_available: true,
        identity_verified_stable: true,
        lease_ttl_ms: 3000,
        consent_timeout_ms: 10000,
        shortcut_mode: InputShareShortcutMode::StandardEditTranslation,
        ..InputShareEntryConfig::default()
    }
}

fn enter_active_session(
    engine: &InputShareEngine<'_>,
    cfg: &InputShareEntryConfig,
    now_ms: u64,
    choice: ConsentChoice,
) -> bool {
    if engine.begin_request(cfg, now_ms) != InputShareGateReason::Ok {
        return false;
    }
    if engine.apply_consent_decision(choice, now_ms) != InputShareGateReason::Ok {
        return false;
    }
    if engine.commit_standby(now_ms) != InputShareGateReason::Ok {
        return false;
    }
    engine.enter_controlling(now_ms, Some(engine.auth_generation())) == InputShareGateReason::Ok
}

#[test]
fn test_entry_gates_and_default_unverified_blocked() {
    let default_cfg = InputShareEntryConfig::default();
    assert!(!default_cfg.combination_verified);
    assert_eq!(
        evaluate_input_share_entry_gates(&default_cfg),
        InputShareGateReason::UnverifiedPlatformCombination
    );

    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        let mut cfg = verified_config(InputShareHostOs::MacOS);
        cfg.combination_verified = false;
        assert_eq!(
            engine.begin_request(&cfg, 100),
            InputShareGateReason::UnverifiedPlatformCombination
        );
        assert_eq!(engine.state(), InputShareState::Idle);
        assert_eq!(
            engine.gate_reason(),
            InputShareGateReason::UnverifiedPlatformCombination
        );
        assert_eq!(usb.transfer_count(), 0);
        assert_eq!(engine.resource_directive(), ResourceDirective::default());
    }

    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        let mut cfg = verified_config(InputShareHostOs::MacOS);
        cfg.is_usb_aoa_transport = false;
        assert_eq!(
            engine.begin_request(&cfg, 100),
            InputShareGateReason::NotUsbAoaTransport
        );
        assert_eq!(engine.state(), InputShareState::Idle);
        assert_eq!(usb.transfer_count(), 0);
        assert_eq!(engine.resource_directive(), ResourceDirective::default());
    }

    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        let mut cfg = verified_config(InputShareHostOs::MacOS);
        cfg.aoa_protocol_version = 1;
        assert_eq!(
            engine.begin_request(&cfg, 100),
            InputShareGateReason::ProtocolUnsupported
        );
        assert_eq!(engine.state(), InputShareState::Idle);
        assert_eq!(usb.transfer_count(), 0);
    }

    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        let mut cfg = verified_config(InputShareHostOs::MacOS);
        cfg.hotkey_reclaim_available = false;
        assert_eq!(
            engine.begin_request(&cfg, 100),
            InputShareGateReason::HotkeyReclaimUnavailable
        );
        assert_eq!(engine.state(), InputShareState::Idle);
        assert_eq!(usb.transfer_count(), 0);
    }
}

#[test]
fn test_consent_deny_timeout_cancel_and_weak_identity() {
    // Denied
    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        let cfg = verified_config(InputShareHostOs::MacOS);
        assert_eq!(engine.begin_request(&cfg, 0), InputShareGateReason::Ok);
        assert_eq!(engine.state(), InputShareState::AwaitingConsent);
        assert_eq!(
            engine.commit_standby(0),
            InputShareGateReason::ConsentRequired
        );
        assert_eq!(
            engine.apply_consent_decision(ConsentChoice::Denied, 100),
            InputShareGateReason::ConsentDeniedOrTimedOut
        );
        assert_eq!(engine.state(), InputShareState::RevokedOrStopped);
        assert!(!hid.is_registered());
        assert_eq!(usb.transfer_count(), 0);
        assert!(!engine.is_forwarding_allowed());
    }

    // Timeout via tick()
    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        let mut cfg = verified_config(InputShareHostOs::MacOS);
        cfg.consent_timeout_ms = 5000;
        assert_eq!(engine.begin_request(&cfg, 1000), InputShareGateReason::Ok);
        assert_eq!(engine.tick(5999), InputShareState::AwaitingConsent);
        assert_eq!(engine.tick(6000), InputShareState::RevokedOrStopped);
        assert_eq!(
            engine.gate_reason(),
            InputShareGateReason::ConsentDeniedOrTimedOut
        );
        assert_eq!(usb.transfer_count(), 0);
        assert!(!engine.is_forwarding_allowed());
    }

    // Cancel resolves to Denied
    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        assert_eq!(
            engine.begin_request(&verified_config(InputShareHostOs::MacOS), 0),
            InputShareGateReason::Ok
        );
        engine.cancel_request();
        assert_eq!(engine.state(), InputShareState::RevokedOrStopped);
        assert_eq!(
            engine.gate_reason(),
            InputShareGateReason::ConsentDeniedOrTimedOut
        );
        assert_eq!(usb.transfer_count(), 0);
    }

    // GrantAlways rejected on weak identity, GrantOnce still permitted
    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        let mut cfg = verified_config(InputShareHostOs::MacOS);
        cfg.identity_verified_stable = false;
        assert_eq!(engine.begin_request(&cfg, 0), InputShareGateReason::Ok);
        assert_eq!(
            engine.apply_consent_decision(ConsentChoice::GrantAlways, 10),
            InputShareGateReason::WeakIdentityForAlways
        );
        assert_eq!(engine.state(), InputShareState::AwaitingConsent);
        assert!(!hid.is_registered());
        assert_eq!(usb.transfer_count(), 0);
        assert!(!engine.has_permanent_grant());

        assert_eq!(
            engine.apply_consent_decision(ConsentChoice::GrantOnce, 20),
            InputShareGateReason::Ok
        );
        assert_eq!(engine.state(), InputShareState::ReadyStandby);
        assert!(!engine.has_permanent_grant());
        assert!(hid.is_registered());

        let dir = engine.resource_directive();
        assert!(dir.stop_video_pipeline);
        assert!(dir.release_virtual_display);
        assert!(dir.keep_control_heartbeat);
        assert!(dir.preserve_independent_capabilities);
        assert!(!dir.restore_prior_mode_on_rollback);
        assert!(!dir.enable_clipboard);
        assert!(!dir.enable_microphone);
    }

    // GrantAlways accepted on verified stable identity and cleared on revoke
    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        let mut cfg = verified_config(InputShareHostOs::MacOS);
        cfg.identity_verified_stable = true;
        assert!(enter_active_session(
            &engine,
            &cfg,
            0,
            ConsentChoice::GrantAlways
        ));
        assert!(engine.has_permanent_grant());
        let old_gen = engine.auth_generation();

        engine.on_remote_stop_or_revoke();
        assert_eq!(engine.state(), InputShareState::RevokedOrStopped);
        assert!(!engine.has_permanent_grant());
        assert!(engine.auth_generation() > old_gen);
        assert!(!usb.any_registered());
        assert_eq!(
            engine.forward_keyboard_event(&KeyboardHidReport::default(), old_gen, 10),
            InputShareForwardStatus::RejectedNotControlling
        );
    }
}

#[test]
fn test_hid_register_failure_atomic_rollback() {
    let usb = FakeUsbControlTransport::new();
    usb.set_interceptor(|req, val, _idx, _data| {
        if req == AOA_SET_HID_REPORT_DESC && val == AOA_HID_MOUSE_ID {
            return USB_ERR_IO;
        }
        0
    });

    let hid = AoaHidController::new(usb.clone());
    let engine = InputShareEngine::new(&hid);
    assert_eq!(
        engine.begin_request(&verified_config(InputShareHostOs::MacOS), 0),
        InputShareGateReason::Ok
    );
    assert_eq!(
        engine.apply_consent_decision(ConsentChoice::GrantOnce, 10),
        InputShareGateReason::HidRegisterFailed
    );
    assert_eq!(engine.state(), InputShareState::ErrorRollback);
    assert_eq!(
        engine.gate_reason(),
        InputShareGateReason::HidRegisterFailed
    );
    assert!(engine.resource_directive().restore_prior_mode_on_rollback);
    assert!(!engine.resource_directive().stop_video_pipeline);
    assert!(!engine.resource_directive().release_virtual_display);
    assert!(!engine.resource_directive().enable_clipboard);
    assert!(!engine.resource_directive().enable_microphone);
    assert!(!hid.is_registered());
    assert!(!usb.any_registered());
    assert!(!engine.is_forwarding_allowed());
}

#[test]
fn test_control_lease_watchdog_stops_forwarding_even_if_hid_writable() {
    let usb = FakeUsbControlTransport::new();
    let hid = AoaHidController::new(usb.clone());
    let engine = InputShareEngine::new(&hid);
    let mut cfg = verified_config(InputShareHostOs::MacOS);
    cfg.lease_ttl_ms = 3000;

    assert!(enter_active_session(
        &engine,
        &cfg,
        1000,
        ConsentChoice::GrantOnce
    ));
    let gen = engine.auth_generation();

    let kb = KeyboardHidReport {
        modifiers: HID_MOD_LEFT_SHIFT,
        keys: [HID_KEY_A, 0, 0, 0, 0, 0],
    };
    assert_eq!(
        engine.forward_keyboard_event(&kb, gen, 1500),
        InputShareForwardStatus::Forwarded
    );
    let mouse = MouseHidReport {
        buttons: 0x01,
        dx: 10,
        ..MouseHidReport::default()
    };
    assert_eq!(
        engine.forward_mouse_event(&mouse, gen, 1600),
        InputShareForwardStatus::Forwarded
    );

    assert!(!engine.on_control_heartbeat(2000, Some(gen + 99)));
    assert!(engine.on_control_heartbeat(2000, Some(gen)));
    assert_eq!(engine.tick(4999), InputShareState::Controlling);
    assert!(engine.is_forwarding_allowed());

    assert_eq!(engine.tick(5000), InputShareState::RevokedOrStopped);
    assert_eq!(
        engine.gate_reason(),
        InputShareGateReason::ControlLeaseExpired
    );
    assert!(!engine.is_forwarding_allowed());
    assert!(engine.auth_generation() > gen);
    assert!(!usb.any_registered());

    assert_eq!(usb.last_event_for(AOA_HID_KEYBOARD_ID), vec![0u8; 8]);
    assert_eq!(usb.last_event_for(AOA_HID_MOUSE_ID), vec![0u8; 5]);

    assert!(!engine.on_control_heartbeat(5100, Some(gen)));
    assert_eq!(
        engine.forward_keyboard_event(&kb, gen, 5100),
        InputShareForwardStatus::RejectedNotControlling
    );
    assert_eq!(
        engine.forward_mouse_event(&mouse, gen, 5100),
        InputShareForwardStatus::RejectedNotControlling
    );
}

#[test]
fn test_emergency_reclaim_succeeds_locally_on_transport_error() {
    let usb = FakeUsbControlTransport::new();
    let hid = AoaHidController::new(usb.clone());
    let engine = InputShareEngine::new(&hid);
    assert!(enter_active_session(
        &engine,
        &verified_config(InputShareHostOs::MacOS),
        0,
        ConsentChoice::GrantOnce
    ));
    let gen = engine.auth_generation();

    let kb = KeyboardHidReport {
        modifiers: HID_MOD_LEFT_CTRL,
        keys: [HID_KEY_A, 0, 0, 0, 0, 0],
    };
    assert_eq!(
        engine.forward_keyboard_event(&kb, gen, 10),
        InputShareForwardStatus::Forwarded
    );

    let release_attempts = Arc::new(Mutex::new(0i32));
    let attempts_clone = release_attempts.clone();
    usb.set_interceptor(move |req, _val, _idx, _data| {
        if req == AOA_SEND_HID_EVENT {
            *attempts_clone.lock().unwrap() += 1;
            return USB_ERR_TIMEOUT;
        }
        0
    });

    assert_eq!(
        engine.emergency_reclaim_local(InputShareGateReason::Ok),
        InputShareState::ReadyStandby
    );
    assert!(!engine.is_forwarding_allowed());
    assert!(*release_attempts.lock().unwrap() >= 1);
    assert_eq!(engine.diagnostic_snapshot().reclaim_count, 1);

    usb.clear_interceptor();
    assert_eq!(
        engine.enter_controlling(100, Some(gen)),
        InputShareGateReason::Ok
    );
    usb.set_interceptor(|req, _val, _idx, _data| {
        if req == AOA_SEND_HID_EVENT {
            USB_ERR_NO_DEVICE
        } else {
            0
        }
    });
    assert_eq!(
        engine.emergency_reclaim_local(InputShareGateReason::Ok),
        InputShareState::RevokedOrStopped
    );
    assert_eq!(
        engine.gate_reason(),
        InputShareGateReason::TransportDisconnected
    );
    assert!(engine.auth_generation() > gen);
    assert_eq!(engine.diagnostic_snapshot().reclaim_count, 2);
}

#[test]
fn test_held_inputs_released_on_lock_and_disconnect() {
    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        assert!(enter_active_session(
            &engine,
            &verified_config(InputShareHostOs::MacOS),
            0,
            ConsentChoice::GrantOnce
        ));
        let gen = engine.auth_generation();

        let kb = KeyboardHidReport {
            modifiers: HID_MOD_LEFT_ALT,
            keys: [HID_KEY_C, 0, 0, 0, 0, 0],
        };
        assert_eq!(
            engine.forward_keyboard_event(&kb, gen, 10),
            InputShareForwardStatus::Forwarded
        );
        let mouse = MouseHidReport {
            buttons: 0x02,
            ..MouseHidReport::default()
        };
        assert_eq!(
            engine.forward_mouse_event(&mouse, gen, 10),
            InputShareForwardStatus::Forwarded
        );

        engine.on_host_lock_or_sleep();
        assert_eq!(engine.state(), InputShareState::RevokedOrStopped);
        assert!(engine.auth_generation() > gen);
        assert!(!usb.any_registered());
        assert_eq!(usb.last_event_for(AOA_HID_KEYBOARD_ID), vec![0u8; 8]);
        assert_eq!(usb.last_event_for(AOA_HID_MOUSE_ID), vec![0u8; 5]);
    }

    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        assert!(enter_active_session(
            &engine,
            &verified_config(InputShareHostOs::MacOS),
            0,
            ConsentChoice::GrantOnce
        ));
        let gen = engine.auth_generation();
        let transfers_before = usb.transfer_count();

        engine.on_transport_disconnected();
        assert_eq!(engine.state(), InputShareState::RevokedOrStopped);
        assert_eq!(
            engine.gate_reason(),
            InputShareGateReason::TransportDisconnected
        );
        assert!(engine.auth_generation() > gen);
        assert_eq!(usb.transfer_count(), transfers_before);
        assert_eq!(
            engine.forward_keyboard_event(&KeyboardHidReport::default(), gen, 20),
            InputShareForwardStatus::RejectedNotControlling
        );
    }
}

#[test]
fn test_preexisting_host_key_suppression() {
    let usb = FakeUsbControlTransport::new();
    let hid = AoaHidController::new(usb.clone());
    let engine = InputShareEngine::new(&hid);

    engine.seed_preexisting_host_keys(HID_MOD_LEFT_SHIFT, &[HID_KEY_A]);
    assert!(enter_active_session(
        &engine,
        &verified_config(InputShareHostOs::MacOS),
        0,
        ConsentChoice::GrantOnce
    ));
    let gen = engine.auth_generation();

    let r1 = KeyboardHidReport {
        modifiers: HID_MOD_LEFT_SHIFT,
        keys: [HID_KEY_A, 0, 0, 0, 0, 0],
    };
    assert_eq!(
        engine.forward_keyboard_event(&r1, gen, 10),
        InputShareForwardStatus::SuppressedPreexisting
    );
    assert_eq!(usb.keyboard_event_count(), 0);

    assert_eq!(
        engine.forward_keyboard_event(&KeyboardHidReport::default(), gen, 20),
        InputShareForwardStatus::SuppressedPreexisting
    );
    assert_eq!(usb.keyboard_event_count(), 0);

    let r2 = KeyboardHidReport {
        modifiers: 0,
        keys: [HID_KEY_A, 0, 0, 0, 0, 0],
    };
    assert_eq!(
        engine.forward_keyboard_event(&r2, gen, 30),
        InputShareForwardStatus::Forwarded
    );
    assert_eq!(usb.keyboard_event_count(), 1);
    assert_eq!(
        usb.last_event_for(AOA_HID_KEYBOARD_ID),
        vec![0x00, 0x00, HID_KEY_A, 0, 0, 0, 0, 0]
    );
}

#[test]
fn test_macos_edit_shortcut_translation_and_raw_passthrough() {
    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        assert!(enter_active_session(
            &engine,
            &verified_config(InputShareHostOs::MacOS),
            0,
            ConsentChoice::GrantOnce
        ));
        let gen = engine.auth_generation();

        let edit_keys = [
            HID_KEY_C, HID_KEY_V, HID_KEY_X, HID_KEY_A, HID_KEY_Z, HID_KEY_F,
        ];
        let mut t = 10u64;
        for (i, &key) in edit_keys.iter().enumerate() {
            let gui = if i % 2 == 0 {
                HID_MOD_LEFT_GUI
            } else {
                HID_MOD_RIGHT_GUI
            };

            let down = KeyboardHidReport {
                modifiers: gui,
                keys: [key, 0, 0, 0, 0, 0],
            };
            assert_eq!(
                engine.forward_keyboard_event(&down, gen, t),
                InputShareForwardStatus::Forwarded
            );
            t += 1;
            assert_eq!(
                usb.last_event_for(AOA_HID_KEYBOARD_ID),
                vec![HID_MOD_LEFT_CTRL, 0, key, 0, 0, 0, 0, 0]
            );

            assert_eq!(
                engine.forward_keyboard_event(&down, gen, t),
                InputShareForwardStatus::SuppressedDuplicate
            );
            t += 1;

            let key_up = KeyboardHidReport {
                modifiers: gui,
                keys: [0; 6],
            };
            assert_eq!(
                engine.forward_keyboard_event(&key_up, gen, t),
                InputShareForwardStatus::Forwarded
            );
            t += 1;
            assert_eq!(
                usb.last_event_for(AOA_HID_KEYBOARD_ID),
                vec![HID_MOD_LEFT_CTRL, 0, 0, 0, 0, 0, 0, 0]
            );

            assert_eq!(
                engine.forward_keyboard_event(&KeyboardHidReport::default(), gen, t),
                InputShareForwardStatus::Forwarded
            );
            t += 1;
            assert_eq!(usb.last_event_for(AOA_HID_KEYBOARD_ID), vec![0u8; 8]);
        }

        // Cmd+Shift+Z -> Ctrl+Shift+Z
        let redo = KeyboardHidReport {
            modifiers: HID_MOD_LEFT_GUI | HID_MOD_LEFT_SHIFT,
            keys: [HID_KEY_Z, 0, 0, 0, 0, 0],
        };
        assert_eq!(
            engine.forward_keyboard_event(&redo, gen, t),
            InputShareForwardStatus::Forwarded
        );
        t += 1;
        assert_eq!(
            usb.last_event_for(AOA_HID_KEYBOARD_ID),
            vec![
                HID_MOD_LEFT_CTRL | HID_MOD_LEFT_SHIFT,
                0,
                HID_KEY_Z,
                0,
                0,
                0,
                0,
                0
            ]
        );

        // Gui+Ctrl+C is NOT translated.
        let gui_ctrl_c = KeyboardHidReport {
            modifiers: HID_MOD_LEFT_GUI | HID_MOD_LEFT_CTRL,
            keys: [HID_KEY_C, 0, 0, 0, 0, 0],
        };
        assert_eq!(
            engine.forward_keyboard_event(&gui_ctrl_c, gen, t),
            InputShareForwardStatus::Forwarded
        );
        assert_eq!(
            usb.last_event_for(AOA_HID_KEYBOARD_ID),
            vec![
                HID_MOD_LEFT_GUI | HID_MOD_LEFT_CTRL,
                0,
                HID_KEY_C,
                0,
                0,
                0,
                0,
                0
            ]
        );
    }

    // RawKeyPassThrough sends Gui+C verbatim.
    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        let mut cfg = verified_config(InputShareHostOs::MacOS);
        cfg.shortcut_mode = InputShareShortcutMode::RawKeyPassThrough;
        assert!(enter_active_session(
            &engine,
            &cfg,
            0,
            ConsentChoice::GrantOnce
        ));
        let gen = engine.auth_generation();

        let cmd_c = KeyboardHidReport {
            modifiers: HID_MOD_LEFT_GUI,
            keys: [HID_KEY_C, 0, 0, 0, 0, 0],
        };
        assert_eq!(
            engine.forward_keyboard_event(&cmd_c, gen, 10),
            InputShareForwardStatus::Forwarded
        );
        assert_eq!(
            usb.last_event_for(AOA_HID_KEYBOARD_ID),
            vec![HID_MOD_LEFT_GUI, 0, HID_KEY_C, 0, 0, 0, 0, 0]
        );
    }

    // Windows host sends raw modifiers/keycodes untouched.
    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        assert!(enter_active_session(
            &engine,
            &verified_config(InputShareHostOs::Windows),
            0,
            ConsentChoice::GrantOnce
        ));
        let gen = engine.auth_generation();

        let win_c = KeyboardHidReport {
            modifiers: HID_MOD_LEFT_GUI,
            keys: [HID_KEY_C, 0, 0, 0, 0, 0],
        };
        assert_eq!(
            engine.forward_keyboard_event(&win_c, gen, 10),
            InputShareForwardStatus::Forwarded
        );
        assert_eq!(
            usb.last_event_for(AOA_HID_KEYBOARD_ID),
            vec![HID_MOD_LEFT_GUI, 0, HID_KEY_C, 0, 0, 0, 0, 0]
        );
    }
}

#[test]
fn test_reserved_local_shortcuts_blocked_and_diagnostics_privacy() {
    // DiagnosticSnapshot is Copy + Eq with only aggregate state & counters.
    let _snap: DiagnosticSnapshot = DiagnosticSnapshot::default();

    // macOS reserved shortcuts
    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        let mut cfg = verified_config(InputShareHostOs::MacOS);
        cfg.reclaim_hotkey = InputShareHotkey {
            modifiers: HID_MOD_LEFT_CTRL | HID_MOD_LEFT_ALT,
            key: HID_KEY_ESCAPE,
        };
        assert!(enter_active_session(
            &engine,
            &cfg,
            0,
            ConsentChoice::GrantOnce
        ));
        let gen = engine.auth_generation();

        let mac_lock = KeyboardHidReport {
            modifiers: HID_MOD_LEFT_GUI | HID_MOD_LEFT_CTRL,
            keys: [HID_KEY_Q, 0, 0, 0, 0, 0],
        };
        assert_eq!(
            engine.forward_keyboard_event(&mac_lock, gen, 10),
            InputShareForwardStatus::BlockedReservedShortcut
        );

        let mac_force_quit = KeyboardHidReport {
            modifiers: HID_MOD_LEFT_GUI | HID_MOD_LEFT_ALT,
            keys: [HID_KEY_ESCAPE, 0, 0, 0, 0, 0],
        };
        assert_eq!(
            engine.forward_keyboard_event(&mac_force_quit, gen, 20),
            InputShareForwardStatus::BlockedReservedShortcut
        );

        let reclaim = KeyboardHidReport {
            modifiers: HID_MOD_RIGHT_CTRL | HID_MOD_LEFT_ALT,
            keys: [HID_KEY_ESCAPE, 0, 0, 0, 0, 0],
        };
        assert_eq!(
            engine.forward_keyboard_event(&reclaim, gen, 30),
            InputShareForwardStatus::BlockedReservedShortcut
        );

        assert_eq!(usb.keyboard_event_count(), 0);
        assert_eq!(engine.diagnostic_snapshot().forwarded_key_events_count, 0);

        let normal = KeyboardHidReport {
            modifiers: 0,
            keys: [HID_KEY_A, 0, 0, 0, 0, 0],
        };
        assert_eq!(
            engine.forward_keyboard_event(&normal, gen, 40),
            InputShareForwardStatus::Forwarded
        );
        assert_eq!(engine.diagnostic_snapshot().forwarded_key_events_count, 1);
    }

    // Windows reserved shortcuts
    {
        let usb = FakeUsbControlTransport::new();
        let hid = AoaHidController::new(usb.clone());
        let engine = InputShareEngine::new(&hid);
        assert!(enter_active_session(
            &engine,
            &verified_config(InputShareHostOs::Windows),
            0,
            ConsentChoice::GrantOnce
        ));
        let gen = engine.auth_generation();

        let win_lock = KeyboardHidReport {
            modifiers: HID_MOD_LEFT_GUI,
            keys: [HID_KEY_L, 0, 0, 0, 0, 0],
        };
        assert_eq!(
            engine.forward_keyboard_event(&win_lock, gen, 10),
            InputShareForwardStatus::BlockedReservedShortcut
        );

        let cad = KeyboardHidReport {
            modifiers: HID_MOD_LEFT_CTRL | HID_MOD_LEFT_ALT,
            keys: [HID_KEY_DELETE_FORWARD, 0, 0, 0, 0, 0],
        };
        assert_eq!(
            engine.forward_keyboard_event(&cad, gen, 20),
            InputShareForwardStatus::BlockedReservedShortcut
        );

        assert_eq!(usb.keyboard_event_count(), 0);
        let snap = engine.diagnostic_snapshot();
        assert_eq!(snap.state, InputShareState::Controlling);
        assert_eq!(snap.gate_reason, InputShareGateReason::Ok);
        assert_eq!(snap.auth_generation, gen);
        assert_eq!(snap.forwarded_key_events_count, 0);
        assert_eq!(snap.forwarded_mouse_events_count, 0);
        assert_eq!(snap.reclaim_count, 0);
    }
}

#[test]
fn test_name_helpers() {
    assert_eq!(input_share_state_name(InputShareState::Idle), "idle");
    assert_eq!(
        input_share_state_name(InputShareState::AwaitingConsent),
        "awaiting_consent"
    );
    assert_eq!(
        input_share_state_name(InputShareState::ReadyStandby),
        "ready_standby"
    );
    assert_eq!(
        input_share_state_name(InputShareState::Controlling),
        "controlling"
    );
    assert_eq!(
        input_share_state_name(InputShareState::RevokedOrStopped),
        "revoked_or_stopped"
    );
    assert_eq!(
        input_share_state_name(InputShareState::ErrorRollback),
        "error_rollback"
    );

    assert_eq!(input_share_gate_reason_name(InputShareGateReason::Ok), "ok");
    assert_eq!(
        input_share_gate_reason_name(InputShareGateReason::UnverifiedPlatformCombination),
        "unverified_platform_combination"
    );
    assert_eq!(
        input_share_gate_reason_name(InputShareGateReason::ControlLeaseExpired),
        "control_lease_expired"
    );
    assert_eq!(
        input_share_gate_reason_name(InputShareGateReason::WeakIdentityForAlways),
        "weak_identity_for_always"
    );
}
