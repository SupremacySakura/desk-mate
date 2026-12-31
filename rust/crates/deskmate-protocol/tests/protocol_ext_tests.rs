use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Arc;

use deskmate_protocol::io::{ByteIo, IoResult, IoStatus, ManualClock, MonotonicClock, SteadyClock};
use deskmate_protocol::lifecycle::{
    decode_clock_message, encode_clock_message, BorrowedAccessoryFd, ClockMessage,
    ClockMessageKind, ClockSample, ClockSyncEstimator, SurfaceOwner, SurfaceReferenceOps,
};
use deskmate_protocol::message_stream::{
    MessageStreamDecoder, StreamDecoderConfig, StreamEventKind,
};
use deskmate_protocol::protocol::*;
use deskmate_protocol::recovery::{
    decode_recovery_id, encode_recovery_id, DeviceRecoveryConfig, DeviceRecoveryGate,
    RecoveryFrameAction, K_RECOVERY_RETRY_NS,
};

fn make_msg_packet(
    msg_type: MessageType,
    session_nonce: u32,
    video_stream_id: u32,
    seq: u32,
    payload: Vec<u8>,
) -> Packet {
    Packet {
        header: Header {
            magic: *b"DM",
            version: K_WIRE_VERSION,
            msg_type: msg_type as u8,
            flags: 0,
            fragment_index: 0,
            fragment_total: 1,
            session_nonce,
            video_stream_id,
            seq,
            payload_len: payload.len() as u32,
            timestamp_us: 0,
        },
        payload,
    }
}

fn make_video_packet(
    session_nonce: u32,
    video_stream_id: u32,
    seq: u32,
    payload: Vec<u8>,
    frag: (u8, u8),
    flags: u16,
    timestamp_us: u64,
) -> Packet {
    Packet {
        header: Header {
            magic: *b"DM",
            version: K_WIRE_VERSION,
            msg_type: MessageType::Video as u8,
            flags,
            fragment_index: frag.0,
            fragment_total: frag.1,
            session_nonce,
            video_stream_id,
            seq,
            payload_len: payload.len() as u32,
            timestamp_us,
        },
        payload,
    }
}

#[test]
fn header_has_explicit_little_endian_layout() {
    let header = Header {
        magic: *b"DM",
        version: 1,
        msg_type: MessageType::Video as u8,
        flags: 0x0001,
        fragment_index: 1,
        fragment_total: 2,
        session_nonce: 0x1122_3344,
        video_stream_id: 0x5566_7788,
        seq: 0x99AA_BBCC,
        payload_len: 0x0123,
        timestamp_us: 0x0102_0304_0506_0708,
    };
    let expected: [u8; 32] = [
        0x44, 0x4D, 0x01, 0x01, 0x01, 0x00, 0x01, 0x02, 0x44, 0x33, 0x22, 0x11, 0x88, 0x77, 0x66,
        0x55, 0xCC, 0xBB, 0xAA, 0x99, 0x23, 0x01, 0x00, 0x00, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03,
        0x02, 0x01,
    ];
    assert_eq!(encode_header(&header), expected);
    assert_eq!(decode_header(&expected).unwrap(), header);
    assert_eq!(
        decode_header(&expected[..31]).unwrap_err().code,
        ErrorCode::TruncatedHeader
    );
}

#[test]
fn stream_handles_split_coalesced_and_unknown_message_types() {
    let session = 0x1020_3040;
    let first = encode_packet(&make_msg_packet(
        MessageType::Control,
        session,
        0,
        7,
        vec![0x01, 0x02, 0x03],
    ))
    .unwrap();
    let second = encode_packet(&make_msg_packet(
        MessageType::Clock,
        session,
        0,
        8,
        vec![0xAA, 0xBB, 0xCC, 0xDD],
    ))
    .unwrap();

    let mut decoder = MessageStreamDecoder::new(StreamDecoderConfig {
        expected_session_nonce: session,
        expected_video_stream_id: 0,
    });
    assert!(decoder.feed(&first[..7]).is_empty());
    assert!(!decoder.failed());

    let mut rest = first[7..].to_vec();
    rest.extend_from_slice(&second);
    let events = decoder.feed(&rest);
    assert_eq!(events.len(), 2);
    assert_eq!(events[0].kind, StreamEventKind::Message);
    assert_eq!(events[0].header.seq, 7);
    assert_eq!(events[0].payload, vec![0x01, 0x02, 0x03]);
    assert_eq!(events[1].kind, StreamEventKind::Message);
    assert_eq!(events[1].header.seq, 8);
    assert_eq!(events[1].payload, vec![0xAA, 0xBB, 0xCC, 0xDD]);

    // Unknown message type is rejected and payload skipped without failing stream.
    let unknown_header = Header {
        msg_type: 0x7F,
        session_nonce: session,
        payload_len: 3,
        ..Header::default()
    };
    let evs = decoder.feed(&encode_header(&unknown_header));
    assert_eq!(evs.len(), 1);
    assert_eq!(evs[0].kind, StreamEventKind::RejectedMessage);
    assert_eq!(evs[0].error.code, ErrorCode::UnsupportedMessageType);
    assert!(!decoder.failed());

    let mut tail = vec![0x01, 0x02, 0x03];
    tail.extend_from_slice(
        &encode_packet(&make_msg_packet(
            MessageType::Control,
            session,
            0,
            9,
            vec![0x55],
        ))
        .unwrap(),
    );
    let evs = decoder.feed(&tail);
    assert_eq!(evs.len(), 1);
    assert_eq!(evs[0].kind, StreamEventKind::Message);
    assert_eq!(evs[0].payload, vec![0x55]);
}

#[test]
fn video_fragments_out_of_order_interleaved_duplicate_and_recovery_id() {
    let session = 0x1234_5678;
    let stream = 0x8765_4321;
    let ts = 0x0102_0304_0506_0708;

    let f0 = encode_packet(&make_video_packet(
        session,
        stream,
        10,
        vec![0x10, 0x11, 0x12],
        (0, 3),
        K_FLAG_KEY_FRAME,
        ts,
    ))
    .unwrap();
    let f1 = encode_packet(&make_video_packet(
        session,
        stream,
        10,
        vec![0x13, 0x14],
        (1, 3),
        K_FLAG_KEY_FRAME,
        ts,
    ))
    .unwrap();
    let f2 = encode_packet(&make_video_packet(
        session,
        stream,
        10,
        vec![0x15, 0x16, 0x17],
        (2, 3),
        K_FLAG_KEY_FRAME,
        ts,
    ))
    .unwrap();

    let mut decoder = MessageStreamDecoder::new(StreamDecoderConfig {
        expected_session_nonce: session,
        expected_video_stream_id: stream,
    });
    assert!(decoder.feed(&f2).is_empty());
    assert!(decoder.feed(&f0).is_empty());
    let events = decoder.feed(&f1);
    assert_eq!(events.len(), 1);
    assert_eq!(events[0].kind, StreamEventKind::VideoFrame);
    assert_eq!(
        events[0].payload,
        vec![0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17]
    );

    // Sequence gap detected.
    let gap = encode_packet(&make_video_packet(
        session,
        stream,
        12,
        vec![0x02],
        (0, 1),
        K_FLAG_KEY_FRAME,
        200,
    ))
    .unwrap();
    let events = decoder.feed(&gap);
    assert_eq!(events.len(), 2);
    assert_eq!(events[0].kind, StreamEventKind::RejectedMessage);
    assert_eq!(events[0].error.code, ErrorCode::SequenceDiscontinuity);
    assert_eq!(events[0].error.action, ErrorAction::RequestRecovery);
    assert_eq!(events[1].kind, StreamEventKind::VideoFrame);

    // Duplicate fragment retires frame.
    let d0 = encode_packet(&make_video_packet(
        session,
        stream,
        13,
        vec![0xAA],
        (0, 2),
        K_FLAG_KEY_FRAME,
        300,
    ))
    .unwrap();
    let d1 = encode_packet(&make_video_packet(
        session,
        stream,
        13,
        vec![0xBB],
        (1, 2),
        K_FLAG_KEY_FRAME,
        300,
    ))
    .unwrap();
    assert!(decoder.feed(&d0).is_empty());
    let dup = decoder.feed(&d0);
    assert_eq!(dup.len(), 1);
    assert_eq!(dup[0].error.code, ErrorCode::DuplicateFragment);
    assert!(decoder.feed(&d1).is_empty());

    // Interleaved newer frame retires old frame and completes new frame.
    let old0 = encode_packet(&make_video_packet(
        session,
        stream,
        20,
        vec![0x01],
        (0, 2),
        K_FLAG_KEY_FRAME,
        400,
    ))
    .unwrap();
    let new0 = encode_packet(&make_video_packet(
        session,
        stream,
        21,
        vec![0x02],
        (0, 2),
        K_FLAG_KEY_FRAME,
        500,
    ))
    .unwrap();
    let new1 = encode_packet(&make_video_packet(
        session,
        stream,
        21,
        vec![0x03],
        (1, 2),
        K_FLAG_KEY_FRAME,
        500,
    ))
    .unwrap();
    assert_eq!(decoder.feed(&old0).len(), 1); // seq gap 13->20
    let inter = decoder.feed(&new0);
    assert_eq!(inter.len(), 1);
    assert_eq!(inter[0].error.code, ErrorCode::InterleavedFrame);
    let done = decoder.feed(&new1);
    assert_eq!(done.len(), 1);
    assert_eq!(done[0].kind, StreamEventKind::VideoFrame);
    assert_eq!(done[0].header.seq, 21);
    assert_eq!(done[0].payload, vec![0x02, 0x03]);

    // Recovery IDR prefix stripped cleanly.
    let frame = VideoFrameToSend {
        session_nonce: session,
        video_stream_id: stream,
        seq: 22,
        timestamp_us: 600,
        flags: K_FLAG_KEY_FRAME | K_FLAG_RECOVERY_IDR,
        recovery_id: Some(0x1122_3344),
        payload: vec![0xDE, 0xAD, 0xBE, 0xEF, 0x99],
    };
    let frags = encode_video_fragments(&frame, 2).unwrap();
    assert_eq!(frags.len(), 5);
    let mut wire = Vec::new();
    for f in frags {
        wire.extend_from_slice(&f);
    }
    let evs = decoder.feed(&wire);
    assert_eq!(evs.len(), 1);
    assert_eq!(evs[0].kind, StreamEventKind::VideoFrame);
    assert_eq!(evs[0].recovery_id, Some(0x1122_3344));
    assert_eq!(evs[0].payload, frame.payload);

    // Recovery IDR missing 4-byte prefix -> RecoveryIdMissing.
    let missing = encode_packet(&make_video_packet(
        session,
        stream,
        23,
        vec![1, 2, 3],
        (0, 1),
        K_FLAG_KEY_FRAME | K_FLAG_RECOVERY_IDR,
        700,
    ))
    .unwrap();
    let errs = decoder.feed(&missing);
    assert_eq!(errs.len(), 1);
    assert_eq!(errs[0].error.code, ErrorCode::RecoveryIdMissing);
}

#[test]
fn retarget_video_stream_resyncs_and_preserves_control() {
    let session = 0x2222_3333;
    let old_stream = 0x4444_5555;
    let new_stream = 0x6666_7777;

    // Resync after partial candidate header.
    let mut decoder = MessageStreamDecoder::new(StreamDecoderConfig {
        expected_session_nonce: session,
        expected_video_stream_id: new_stream,
    });
    let candidate = encode_packet(&make_video_packet(
        session,
        new_stream,
        20,
        vec![0x70, 0x71],
        (0, 1),
        K_FLAG_KEY_FRAME,
        200,
    ))
    .unwrap();
    let old_pkt = encode_packet(&make_video_packet(
        session,
        old_stream,
        21,
        vec![0x72],
        (0, 1),
        K_FLAG_KEY_FRAME,
        300,
    ))
    .unwrap();
    assert!(decoder.feed(&candidate[..16]).is_empty());
    decoder.retarget_video_stream(old_stream);
    let evs = decoder.feed(&old_pkt);
    assert!(!decoder.failed());
    assert_eq!(evs.len(), 1);
    assert_eq!(evs[0].kind, StreamEventKind::VideoFrame);
    assert_eq!(evs[0].header.video_stream_id, old_stream);
    assert_eq!(evs[0].payload, vec![0x72]);

    // Preserve in-flight Control message across retarget_video_stream.
    let ctrl_payload = encode_control_payload(&ControlMessage {
        opcode: ControlOpcode::StreamCommit,
        proto_rev: 0,
        config_id: 3,
        body: vec![0x55, 0x55, 0x44, 0x44],
    })
    .unwrap();
    let ctrl_bytes = encode_packet(&make_msg_packet(
        MessageType::Control,
        session,
        0,
        10,
        ctrl_payload.clone(),
    ))
    .unwrap();
    let split = K_WIRE_HEADER_SIZE + 2;
    assert!(decoder.feed(&ctrl_bytes[..split]).is_empty());
    decoder.retarget_video_stream(new_stream);
    let evs = decoder.feed(&ctrl_bytes[split..]);
    assert_eq!(evs.len(), 1);
    assert_eq!(evs[0].kind, StreamEventKind::Message);
    assert_eq!(evs[0].payload, ctrl_payload);
}

#[test]
fn video_fragment_encoder_limits_and_255_fragments() {
    let mut frame = VideoFrameToSend {
        session_nonce: 1,
        video_stream_id: 2,
        seq: 3,
        timestamp_us: 4,
        flags: K_FLAG_KEY_FRAME,
        recovery_id: None,
        payload: vec![0xAA; 256],
    };
    assert_eq!(
        encode_video_fragments(&frame, 1).unwrap_err().code,
        ErrorCode::InvalidLocalArgument
    );

    frame.payload = vec![0xBB; 255];
    let frags = encode_video_fragments(&frame, 1).unwrap();
    assert_eq!(frags.len(), 255);
    let mut decoder = MessageStreamDecoder::new(StreamDecoderConfig {
        expected_session_nonce: 1,
        expected_video_stream_id: 2,
    });
    let mut wire = Vec::new();
    for f in frags {
        wire.extend_from_slice(&f);
    }
    let evs = decoder.feed(&wire);
    assert_eq!(evs.len(), 1);
    assert_eq!(evs[0].kind, StreamEventKind::VideoFrame);
    assert_eq!(evs[0].payload, frame.payload);
}

#[test]
fn control_opcode_0x0f_is_undefined() {
    assert!(ControlOpcode::from_u8(0x0F).is_none());
    let mut bytes = [0u8; 10];
    bytes[0] = 0x0F;
    let err = decode_control_payload(&bytes).unwrap_err();
    assert_eq!(err.code, ErrorCode::UnsupportedControlOpcode);
}

#[test]
fn input_multitouch_release_all_and_pen_round_trip() {
    let ev = InputEvent {
        kind: InputKind::TouchMove,
        pointer_id: 9,
        flags: K_INPUT_FLAG_PRIMARY_BUTTON
            | K_INPUT_FLAG_MULTI_TOUCH_FRAME
            | K_INPUT_FLAG_FRAME_COMMIT
            | ((10 << K_INPUT_FLAG_CONTACT_COUNT_SHIFT) & K_INPUT_FLAG_CONTACT_COUNT_MASK),
        x: 0.25,
        y: 0.75,
        dx: -0.0125,
        dy: 0.03125,
        keycode: 0,
        timestamp_us: 0,
    };
    let enc = encode_input_payload(&ev).unwrap();
    assert_eq!(enc.len(), 28);
    assert_eq!(decode_input_payload(&enc).unwrap(), ev);

    let rel = InputEvent {
        kind: InputKind::Key,
        flags: K_KEY_FLAG_RELEASE_ALL,
        keycode: 0,
        ..InputEvent::default()
    };
    assert_eq!(
        decode_input_payload(&encode_input_payload(&rel).unwrap()).unwrap(),
        rel
    );
    assert!(encode_input_payload(&InputEvent {
        kind: InputKind::Key,
        flags: K_KEY_FLAG_DOWN,
        keycode: 0,
        ..InputEvent::default()
    })
    .is_err());

    let pen = PenInputEvent {
        phase: PenPhase::Move,
        flags: K_PEN_FLAG_IN_RANGE
            | K_PEN_FLAG_TIP_DOWN
            | K_PEN_FLAG_ERASER
            | K_PEN_FLAG_DRAWING_TABLET_SURFACE,
        x: 0.375,
        y: 0.625,
        pressure: 0.85,
        tilt_x: -24.5,
        tilt_y: 31.25,
        twist: 120.0,
        timestamp_us: 0,
    };
    let pen_enc = encode_pen_input_payload(&pen).unwrap();
    assert_eq!(pen_enc.len(), 32);
    assert!(is_pen_input_payload(&pen_enc));
    assert!(decode_input_payload(&pen_enc).is_err());
    assert_eq!(decode_pen_input_payload(&pen_enc).unwrap(), pen);
    assert!(encode_pen_input_payload(&PenInputEvent {
        pressure: 1.1,
        ..pen
    })
    .is_err());
    assert!(encode_pen_input_payload(&PenInputEvent {
        tilt_x: -91.0,
        ..pen
    })
    .is_err());
    assert!(encode_pen_input_payload(&PenInputEvent {
        twist: 361.0,
        ..pen
    })
    .is_err());
    assert!(encode_pen_input_payload(&PenInputEvent {
        flags: 0x0040,
        ..pen
    })
    .is_err());
}

#[test]
fn touch_bar_all_8_messages_round_trip() {
    let sub = TouchBarSubscribeMessage {
        flags: K_TOUCH_BAR_FLAG_PREFER_SUB | K_TOUCH_BAR_FLAG_PREFER_WORDS,
        feature_mask: K_TB_FEAT_SYSTEM_STATE
            | K_TB_FEAT_MEDIA_STATE
            | K_TB_FEAT_LYRICS
            | K_TB_FEAT_MEDIA_ART
            | K_TB_FEAT_SPECTRUM,
        spectrum_hz: 24,
        spectrum_bands: 16,
        art_max_px: 64,
        system_stats_hz: 1,
    };
    assert_eq!(
        decode_touch_bar_subscribe(&encode_touch_bar_subscribe(&sub).unwrap()).unwrap(),
        sub
    );

    let sys = TouchBarSystemStateMessage {
        app_category: TouchBarAppCategory::Ide,
        state_flags: K_TB_SYS_FLAG_VOLUME_VALID
            | K_TB_SYS_FLAG_BRIGHTNESS_VALID
            | K_TB_SYS_FLAG_BATTERY_VALID,
        volume_pct: 68,
        brightness_pct: 82,
        cpu_pct: 25,
        mem_pct: 61,
        battery_pct: 90,
        ime_mode: TouchBarImeMode::Zh,
        host_epoch_ms: 1_796_265_000_000,
        app_id: "com.microsoft.VSCode".to_string(),
        app_name: "Visual Studio Code".to_string(),
        ime_label: "中".to_string(),
    };
    assert_eq!(
        decode_touch_bar_system_state(&encode_touch_bar_system_state(&sys).unwrap()).unwrap(),
        sys
    );

    let media = TouchBarMediaStateMessage {
        playback_state: TouchBarPlaybackState::Playing,
        media_flags: K_TB_MEDIA_FLAG_HAS_LYRICS
            | K_TB_MEDIA_FLAG_HAS_ART
            | K_TB_MEDIA_FLAG_CAN_SEEK,
        track_id: 0x1234_5678,
        duration_ms: 269_000,
        position_ms: 62_400,
        playback_rate_x1000: 1000,
        anchor_host_us: 9_876_543_210,
        title: "晴天".to_string(),
        artist: "周杰伦".to_string(),
        album: "叶惠美".to_string(),
        source_app: "网易云音乐".to_string(),
    };
    assert_eq!(
        decode_touch_bar_media_state(&encode_touch_bar_media_state(&media).unwrap()).unwrap(),
        media
    );

    let lyric = TouchBarLyricStateMessage {
        lyric_flags: K_TB_LYRIC_FLAG_HAS_WORD_TIMING,
        track_id: media.track_id,
        line_index: 14,
        line_start_ms: 62_400,
        line_end_ms: 66_100,
        text: "故事的小黄花 从出生那年就飘着".to_string(),
        sub_text: String::new(),
        next_text: "童年的荡秋千 随记忆一直晃到现在".to_string(),
        word_spans: vec![
            TouchBarLyricWordSpan {
                offset_ms: 0,
                duration_x10_ms: 60,
                utf8_byte_len: 6,
            },
            TouchBarLyricWordSpan {
                offset_ms: 650,
                duration_x10_ms: 45,
                utf8_byte_len: 3,
            },
        ],
    };
    assert_eq!(
        decode_touch_bar_lyric_state(&encode_touch_bar_lyric_state(&lyric).unwrap()).unwrap(),
        lyric
    );
    assert!(encode_touch_bar_lyric_state(&TouchBarLyricStateMessage {
        line_end_ms: 100,
        ..lyric
    })
    .is_err());

    let art = TouchBarMediaArtMessage {
        image_format: TouchBarArtFormat::WebP,
        width: 64,
        height: 64,
        accent_r: 78,
        accent_g: 162,
        accent_b: 255,
        track_id: media.track_id,
        image_bytes: vec![0x52, 0x49, 0x46, 0x46, 0x10, 0x20, 0x30],
    };
    assert_eq!(
        decode_touch_bar_media_art(&encode_touch_bar_media_art(&art).unwrap()).unwrap(),
        art
    );
    assert!(encode_touch_bar_media_art(&TouchBarMediaArtMessage {
        image_bytes: vec![0xFF; K_TB_MAX_MEDIA_ART_BYTES + 1],
        ..art
    })
    .is_err());

    let spec = TouchBarSpectrumMessage {
        peak_level: 210,
        flags: 0,
        frame_seq: 42,
        bands: vec![
            10, 30, 80, 120, 200, 180, 140, 90, 60, 40, 25, 20, 15, 10, 8, 5,
        ],
    };
    let spec_enc = encode_touch_bar_spectrum(&spec).unwrap();
    assert_eq!(spec_enc.len(), 28);
    assert_eq!(decode_touch_bar_spectrum(&spec_enc).unwrap(), spec);

    let act = TouchBarActionMessage {
        action_kind: TouchBarActionKind::CopyTextToClipboard,
        flags: 0,
        param_i32: -7,
        payload: "hello 桌伴".to_string(),
    };
    assert_eq!(
        decode_touch_bar_action(&encode_touch_bar_action(&act).unwrap()).unwrap(),
        act
    );

    let apps = TouchBarAppListMessage {
        apps: vec![
            TouchBarAppEntry {
                flags: K_TB_APP_FLAG_ACTIVE,
                badge_count: 0,
                app_id: "com.microsoft.VSCode".to_string(),
                name: "VS Code".to_string(),
            },
            TouchBarAppEntry {
                flags: K_TB_APP_FLAG_HAS_BADGE,
                badge_count: 3,
                app_id: "com.tencent.xinWeChat".to_string(),
                name: "微信".to_string(),
            },
        ],
    };
    assert_eq!(
        decode_touch_bar_app_list(&encode_touch_bar_app_list(&apps).unwrap()).unwrap(),
        apps
    );
}

#[test]
fn utf8_validation_clipboard_split_and_reassembly() {
    assert_eq!(fnv1a_32(b""), 0x811C_9DC5);
    assert_eq!(fnv1a_32(b"Hi"), 0x67EB_44BA);

    assert!(is_valid_utf8("Hello, 世界! 🚀".as_bytes()));
    assert!(is_valid_utf8(b"\xF4\x8F\xBF\xBF"));
    assert!(!is_valid_utf8(b"\xED\xA0\x80")); // lone surrogate
    assert!(!is_valid_utf8(b"\xED\xBF\xBF"));
    assert!(!is_valid_utf8(b"\xC0\xAF")); // overlong 2B
    assert!(!is_valid_utf8(b"\xC1\xBF"));
    assert!(!is_valid_utf8(b"\xE0\x80\xAF")); // overlong 3B
    assert!(!is_valid_utf8(b"\xF0\x80\x80\xAF")); // overlong 4B
    assert!(!is_valid_utf8(b"\xF4\x90\x80\x80")); // > U+10FFFF
    assert!(!is_valid_utf8(b"\xF5\x80\x80\x80"));
    assert!(!is_valid_utf8(b"\x80"));
    assert!(!is_valid_utf8(b"\xE4\xBD"));

    assert_eq!(
        split_clipboard_text(&vec![b'a'; K_CLIPBOARD_MAX_UTF8_BYTES + 1], 1)
            .unwrap_err()
            .code,
        ErrorCode::PayloadTooLarge
    );

    // 65536B (18 chunks) splitting multi-byte UTF-8 across chunk boundaries.
    let mut big = String::new();
    while big.len() + 8 <= K_CLIPBOARD_MAX_UTF8_BYTES {
        big.push('中');
    }
    big.push('🚀');
    while big.len() < K_CLIPBOARD_MAX_UTF8_BYTES {
        big.push('x');
    }
    assert_eq!(big.len(), K_CLIPBOARD_MAX_UTF8_BYTES);

    let chunks = split_clipboard_text(big.as_bytes(), 42).unwrap();
    assert_eq!(chunks.len(), K_CLIPBOARD_MAX_CHUNKS as usize);

    let mut r = ClipboardReassembler::new();
    for (i, ch) in chunks.iter().enumerate() {
        let enc = encode_clipboard_sync_chunk(ch).unwrap();
        let res = r.feed_encoded(&enc);
        if i + 1 < chunks.len() {
            assert_eq!(res.status, ClipboardFeedStatus::Incomplete);
        } else {
            assert_eq!(res.status, ClipboardFeedStatus::Complete);
            let done = res.text.unwrap();
            assert_eq!(done.transfer_id, 42);
            assert_eq!(done.content_hash32, fnv1a_32(big.as_bytes()));
            assert_eq!(done.text, big);
        }
    }

    // ACK interleaving does not disrupt reassembly.
    let two_text = "A".repeat(K_CLIPBOARD_MAX_CHUNK_BYTES + 100);
    let two = split_clipboard_text(two_text.as_bytes(), 100).unwrap();
    let ack = make_clipboard_ack_chunk(99, 123, 0xCAFE_BABE);
    let ack_enc = encode_clipboard_sync_chunk(&ack).unwrap();
    assert_eq!(r.feed(&two[0]).status, ClipboardFeedStatus::Incomplete);
    let ack_res = r.feed_encoded(&ack_enc);
    assert_eq!(ack_res.status, ClipboardFeedStatus::Ack);
    assert_eq!(ack_res.transfer_id, 99);
    let done = r.feed(&two[1]);
    assert_eq!(done.status, ClipboardFeedStatus::Complete);
    assert_eq!(done.text.unwrap().text, two_text);

    // Bad transfer_id on chunk 1 is rejected without breaking original transfer.
    assert_eq!(r.feed(&two[0]).status, ClipboardFeedStatus::Incomplete);
    let mut wrong_tid = two[1].clone();
    wrong_tid.transfer_id = 201;
    assert_eq!(r.feed(&wrong_tid).status, ClipboardFeedStatus::Rejected);
    assert_eq!(r.feed(&two[1]).status, ClipboardFeedStatus::Complete);
}

#[test]
fn color_profile_forward_compat_and_all_extension_opcodes() {
    // Unknown flags and unknown dynamic_range_mode preserved verbatim.
    let future_body = [
        K_COLOR_PROFILE_ENCODING_VERSION,
        K_COLOR_PROFILE_FLAG_ACK | K_COLOR_PROFILE_FLAG_FALLBACK_8BIT | 0x80,
        ColorProfileMode::DisplayP3 as u8,
        0x07,
    ];
    let decoded = decode_color_profile(&future_body).unwrap();
    assert_eq!(decoded.flags, future_body[1]);
    assert_eq!(decoded.color_mode, ColorProfileMode::DisplayP3);
    assert_eq!(decoded.dynamic_range_mode.as_u8(), 0x07);
    assert!(!is_known_dynamic_range_mode(decoded.dynamic_range_mode));
    assert_eq!(
        dynamic_range_mode_name(decoded.dynamic_range_mode),
        "unknown"
    );
    assert_eq!(encode_color_profile(&decoded).unwrap(), future_body);

    let hdr = ColorProfileMessage {
        flags: 0,
        color_mode: ColorProfileMode::DisplayP3,
        dynamic_range_mode: DynamicRangeMode::HDR10_PQ,
    };
    assert_eq!(
        sanitize_outgoing_color_profile(hdr, false).dynamic_range_mode,
        DynamicRangeMode::SDR_8_BIT
    );
    assert_eq!(sanitize_outgoing_color_profile(hdr, true), hdr);
    assert_eq!(
        effective_dynamic_range_mode(
            DynamicRangeMode::HDR10_PQ,
            true,
            VideoEncoder::Hevc,
            PixelFormat::P010
        ),
        EffectiveDynamicRange {
            mode: DynamicRangeMode::HDR10_PQ,
            fallback_8bit: false
        }
    );
    assert_eq!(
        effective_dynamic_range_mode(
            DynamicRangeMode::HDR10_PQ,
            true,
            VideoEncoder::H264,
            PixelFormat::Nv12
        ),
        EffectiveDynamicRange {
            mode: DynamicRangeMode::SDR_8_BIT,
            fallback_8bit: true
        }
    );

    // WorkMode 1..=5, Readiness, InputShare, LanVideoConfig, LanTransportFeedback, TextInput.
    let wm = SetWorkModeMessage {
        mode: WorkMode::InputShare,
        flags: K_WORK_MODE_FLAG_ACK,
    };
    assert_eq!(
        decode_set_work_mode(&encode_set_work_mode(&wm).unwrap()).unwrap(),
        wm
    );
    assert!(sanitize_outgoing_work_mode(WorkMode::InputShare, false).is_none());
    assert_eq!(
        sanitize_outgoing_work_mode(WorkMode::InputShare, true),
        Some(WorkMode::InputShare)
    );

    let sq = StreamQualityMessage {
        preset: StreamQualityPreset::TextSharp,
        chroma_hint: StreamChromaHint::Prefer444,
        max_bitrate_mbps: 60,
        flags: K_STREAM_QUALITY_FLAG_ACK,
    };
    assert_eq!(
        decode_stream_quality(&encode_stream_quality(&sq).unwrap()).unwrap(),
        sq
    );

    let mic = MicControlMessage {
        command: MicControlCommand::StatusReport,
        flags: K_MIC_CONTROL_FLAG_PERMISSION_DENIED | K_MIC_CONTROL_FLAG_DRIVER_UNAVAILABLE,
        channels: 2,
        sample_rate_hz: 192_000,
    };
    assert_eq!(
        decode_mic_control(&encode_mic_control(&mic).unwrap()).unwrap(),
        mic
    );

    let lan_cfg = LanVideoConfigMessage {
        version: K_LAN_VIDEO_CONFIG_ENCODING_VERSION,
        flags: K_LAN_VIDEO_CONFIG_FLAG_ACK | K_LAN_VIDEO_CONFIG_FLAG_MULTI_BLOCK_UDP,
        udp_port: 41234,
        max_shard_payload: 1200,
        fec_mode: LanFecMode::High,
        key_epoch: 3,
        video_stream_id: 99,
    };
    assert_eq!(
        decode_lan_video_config(&encode_lan_video_config(&lan_cfg).unwrap()).unwrap(),
        lan_cfg
    );

    let fb = LanTransportFeedbackMessage {
        version: K_LAN_TRANSPORT_FEEDBACK_ENCODING_VERSION,
        flags: 0,
        rtt_us: 1500,
        jitter_us: 200,
        loss_ppm: 5000,
        fec_recovered_frames: 12,
        unrecoverable_frames: 1,
        rx_bitrate_kbps: 45_000,
    };
    assert_eq!(
        decode_lan_transport_feedback(&encode_lan_transport_feedback(&fb).unwrap()).unwrap(),
        fb
    );

    let ti = TextInputMessage {
        text: "Mix 中文 + English + 🚀 end".to_string(),
    };
    assert_eq!(
        decode_text_input(&encode_text_input(&ti).unwrap()).unwrap(),
        ti
    );

    let sr = SessionReadinessMessage {
        version: K_SESSION_READINESS_ENCODING_VERSION,
        work_mode: WorkMode::InputShare,
        stage: ReadinessStage::SystemPresented,
        flags: K_READINESS_FLAG_ACK | K_READINESS_FLAG_VIDEO_MODE,
        video_stream_id: 0x1122_3344,
        surface_generation: 5,
        config_generation: 0xAABB_CCDD,
        reason_code: 0x1234,
    };
    assert_eq!(
        decode_session_readiness(&encode_session_readiness(&sr).unwrap()).unwrap(),
        sr
    );

    let isc = InputShareControlMessage {
        version: K_INPUT_SHARE_CONTROL_ENCODING_VERSION,
        action: InputShareAction::RequestConsent,
        flags: K_INPUT_SHARE_FLAG_REQUIRE_ACTIVE_USB_HID | K_INPUT_SHARE_FLAG_EDGE_CROSSING_ALLOWED,
        auth_generation: 42,
        lease_ttl_ms: 3000,
        reason_code: 0x0042,
        host_identity_hash: "sha256:0123456789abcdef_ABCDEF-01".to_string(),
    };
    assert_eq!(
        decode_input_share_control(&encode_input_share_control(&isc).unwrap()).unwrap(),
        isc
    );
    assert!(encode_input_share_control(&InputShareControlMessage {
        host_identity_hash: "Alice MacBook".to_string(),
        ..isc
    })
    .is_err());
}

#[test]
fn capabilities_stream_profile_and_prepare_body_codecs() {
    let caps = CapabilitySet {
        encoders: vec![VideoEncoder::Hevc, VideoEncoder::H264],
        pixel_formats: vec![PixelFormat::P010, PixelFormat::Nv12],
        resolutions: vec![DisplayResolution {
            width: 2560,
            height: 1600,
            refresh_hz: encode_refresh_hz(59.94),
        }],
    };
    assert_eq!(caps.resolutions[0].refresh_hz, 5994);
    assert!((decode_refresh_hz(5994) - 59.94).abs() < 1e-9);
    assert_eq!(format_refresh_hz(5994), "59.94");
    assert_eq!(format_refresh_hz(120), "120");
    assert_eq!(
        decode_capabilities(&encode_capabilities(&caps).unwrap()).unwrap(),
        caps
    );

    let profile = StreamProfile {
        encoder: VideoEncoder::Hevc,
        pixel_format: PixelFormat::P010,
        resolution: DisplayResolution {
            width: 2560,
            height: 1600,
            refresh_hz: 60,
        },
    };
    let bad_profile = StreamProfile {
        encoder: VideoEncoder::H264,
        ..profile
    };
    assert!(encode_stream_profile(&bad_profile).is_err());
    assert_eq!(
        decode_stream_profile(&encode_stream_profile(&profile).unwrap()).unwrap(),
        profile
    );

    let body9 = encode_stream_prepare_body(&profile, None).unwrap();
    assert_eq!(body9.len(), 9);
    assert_eq!(
        decode_stream_prepare_body(&body9).unwrap(),
        DecodedStreamPrepare {
            profile,
            host_capabilities: None
        }
    );

    let hcaps = HostCapabilities {
        host_os: HostOs::MacOS,
        trackpad_backend: TrackpadBackend::NativeVirtualHid,
        input_capabilities: K_INPUT_CAP_READINESS_FEEDBACK | K_INPUT_CAP_INPUT_SHARE,
    };
    let body13 = encode_stream_prepare_body(&profile, Some(&hcaps)).unwrap();
    assert_eq!(body13.len(), 13);
    assert_eq!(
        decode_stream_prepare_body(&body13).unwrap(),
        DecodedStreamPrepare {
            profile,
            host_capabilities: Some(hcaps)
        }
    );
}

#[test]
fn clock_message_and_estimator_with_i128_clamping() {
    let req = ClockMessage {
        kind: ClockMessageKind::Request,
        t0_ns: 1_234_567,
        t1_ns: 0,
        t2_ns: 0,
    };
    let enc = encode_clock_message(&req).unwrap();
    assert_eq!(enc.len(), 28);
    assert_eq!(decode_clock_message(&enc).unwrap(), req);
    assert!(encode_clock_message(&ClockMessage { t1_ns: 1, ..req }).is_err());

    let mut est = ClockSyncEstimator::new();
    assert!(!est.observe(&ClockSample {
        t0_host_ns: 100,
        t1_device_ns: 200,
        t2_device_ns: 199,
        t3_host_ns: 150,
    }));

    // First sample: offset = +1_000_000 ns, rtt = 200 ns.
    assert!(est.observe(&ClockSample {
        t0_host_ns: 1000,
        t1_device_ns: 1_001_100,
        t2_device_ns: 1_001_200,
        t3_host_ns: 1300,
    }));
    let e1 = *est.estimate().unwrap();
    assert_eq!(e1.offset_ns, 1_000_000);
    assert_eq!(e1.rtt_ns, 200);
    assert_eq!(e1.error_bound_ns, 100);
    assert_eq!(e1.drift_ppb, 0);
    assert_eq!(e1.sample_count, 1);

    // Second sample 1 second later: offset grew by 1000 ns -> +1000 ppb.
    assert!(est.observe(&ClockSample {
        t0_host_ns: 1_000_001_000,
        t1_device_ns: 1_001_002_100,
        t2_device_ns: 1_001_002_200,
        t3_host_ns: 1_000_001_300,
    }));
    let e2 = *est.estimate().unwrap();
    assert_eq!(e2.offset_ns, 1_001_000);
    assert_eq!(e2.drift_ppb, 1_000);
    assert_eq!(e2.sample_count, 2);

    // Extreme delta must saturate/clamp cleanly without i128 overflow.
    let mut extreme = ClockSyncEstimator::new();
    assert!(extreme.observe(&ClockSample {
        t0_host_ns: 0,
        t1_device_ns: 0,
        t2_device_ns: 0,
        t3_host_ns: 0,
    }));
    assert!(extreme.observe(&ClockSample {
        t0_host_ns: 2,
        t1_device_ns: u64::MAX,
        t2_device_ns: u64::MAX,
        t3_host_ns: 2,
    }));
    assert_eq!(extreme.estimate().unwrap().offset_ns, i64::MAX);
    assert_eq!(extreme.estimate().unwrap().drift_ppb, i64::MAX);
}

struct CountingOps {
    adds: AtomicUsize,
    removes: AtomicUsize,
}

impl SurfaceReferenceOps for CountingOps {
    fn add_reference(&self) {
        self.adds.fetch_add(1, Ordering::Relaxed);
    }
    fn remove_reference(&self) {
        self.removes.fetch_add(1, Ordering::Relaxed);
    }
}

#[test]
fn surface_owner_lease_and_borrowed_accessory_fd() {
    let ops = Arc::new(CountingOps {
        adds: AtomicUsize::new(0),
        removes: AtomicUsize::new(0),
    });
    let owner = SurfaceOwner::new(Some(ops.clone()));
    assert!(!owner.available());
    assert!(owner.acquire().is_none());

    let gen1 = owner.attach();
    assert_eq!(gen1, 1);
    let lease = owner.acquire().unwrap();
    assert_eq!(lease.generation(), gen1);
    assert!(lease.holds_reference());
    assert!(lease.can_render());
    assert_eq!(owner.reference_count(), 1);
    assert_eq!(ops.adds.load(Ordering::Relaxed), 1);

    let gen2 = owner.attach();
    assert_eq!(gen2, 2);
    assert!(!lease.can_render());
    assert!(owner.can_render(gen2));

    drop(lease);
    assert_eq!(owner.reference_count(), 0);
    assert_eq!(ops.removes.load(Ordering::Relaxed), 1);

    let mut fd = BorrowedAccessoryFd::new(42);
    assert!(fd.valid());
    assert_eq!(fd.borrow_fd(), 42);
    let mut moved = fd.take();
    assert!(!fd.valid());
    assert_eq!(fd.borrow_fd(), -1);
    assert_eq!(moved.borrow_fd(), 42);
    moved.invalidate();
    assert!(!moved.valid());
}

#[test]
fn device_recovery_gate_retry_isolation_and_external_ack() {
    let clock = ManualClock::new(1_000);
    let mut gate = DeviceRecoveryGate::new(&clock, DeviceRecoveryConfig::default());
    assert!(!gate.gated());
    assert_eq!(gate.observe_frame(0, None), RecoveryFrameAction::Deliver);

    assert!(gate.begin_recovery());
    assert!(!gate.begin_recovery());
    assert!(gate.gated());
    assert_eq!(gate.recovery_id(), Some(1));
    assert_eq!(gate.observe_frame(0, None), RecoveryFrameAction::Drop);
    assert_eq!(
        gate.observe_frame(K_FLAG_KEY_FRAME, Some(99)),
        RecoveryFrameAction::Drop
    );
    assert!(gate.retry_if_due().is_none());

    clock.advance_ns(K_RECOVERY_RETRY_NS);
    assert_eq!(gate.retry_if_due(), Some(1));
    assert!(gate.retry_if_due().is_none());

    // Local recovery ID with high bit 0x8000_0000 must NOT advance peer counter.
    gate.accept_unsolicited_recovery(0x8000_0123);
    assert!(!gate.gated());
    assert!(gate.begin_recovery());
    assert_eq!(gate.recovery_id(), Some(2));

    // External ack clears gate and stops retries.
    assert!(gate.acknowledge_external_recovery());
    assert!(!gate.acknowledge_external_recovery());
    assert!(!gate.gated());
    clock.advance_ns(K_RECOVERY_RETRY_NS * 2);
    assert!(gate.retry_if_due().is_none());

    assert_eq!(
        decode_recovery_id(&encode_recovery_id(0x1234_5678)).unwrap(),
        0x1234_5678
    );
    assert!(decode_recovery_id(&[0, 0, 0, 0]).is_err());
    assert!(decode_recovery_id(&[1, 2, 3]).is_err());

    // SteadyClock sanity.
    let steady = SteadyClock::new();
    let t0 = steady.now_ns();
    assert!(steady.now_ns() >= t0);
}

struct DummyIo {
    status: IoStatus,
}

impl ByteIo for DummyIo {
    fn read(&mut self, _destination: &mut [u8]) -> IoResult {
        IoResult::would_block()
    }
    fn write(&mut self, source: &[u8]) -> IoResult {
        IoResult {
            status: self.status,
            bytes: if self.status == IoStatus::Ok {
                source.len()
            } else {
                0
            },
        }
    }
}

#[test]
fn byte_io_write_with_completion_skips_would_block() {
    let mut called = 0usize;
    let mut wb = DummyIo {
        status: IoStatus::WouldBlock,
    };
    let r = wb.write_with_completion(b"abc", &mut |_| called += 1);
    assert_eq!(r.status, IoStatus::WouldBlock);
    assert_eq!(called, 0);

    let mut ok = DummyIo {
        status: IoStatus::Ok,
    };
    let r = ok.write_with_completion(b"abc", &mut |c| {
        assert_eq!(c.status, IoStatus::Ok);
        assert_eq!(c.requested_bytes, 3);
        assert_eq!(c.completed_bytes, 3);
        called += 1;
    });
    assert_eq!(r, IoResult::ok(3));
    assert_eq!(called, 1);
}

#[test]
fn input_mouse_round_trip_and_validation() {
    let move_ev = InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_MOVE,
        flags: K_MOUSE_FLAG_RELATIVE | K_MOUSE_FLAG_HAS_POSITION | K_MOUSE_FLAG_PRIMARY_SCREEN,
        x: 0.4,
        y: 0.6,
        dx: 12.5,
        dy: -3.25,
        keycode: 0x03, // held buttons bitmask on Move
        timestamp_us: 0,
    };
    assert!(!is_touch_input_kind(InputKind::Mouse));
    assert_eq!(InputKind::Mouse as u8, 8);
    let enc = encode_input_payload(&move_ev).unwrap();
    assert_eq!(enc.len(), 28);
    assert_eq!(enc[0], 8);
    assert_eq!(decode_input_payload(&enc).unwrap(), move_ev);

    let down_ev = InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_BUTTON_DOWN,
        flags: K_MOUSE_FLAG_PRIMARY_SCREEN,
        x: 0.5,
        y: 0.5,
        dx: 0.0,
        dy: 0.0,
        keycode: K_MOUSE_BUTTON_FORWARD,
        timestamp_us: 0,
    };
    assert_eq!(
        decode_input_payload(&encode_input_payload(&down_ev).unwrap()).unwrap(),
        down_ev
    );

    let scroll_ev = InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_SCROLL,
        flags: K_MOUSE_FLAG_SMOOTH_SCROLL,
        dx: 1.5,
        dy: -4.0,
        keycode: 0,
        ..InputEvent::default()
    };
    assert_eq!(
        decode_input_payload(&encode_input_payload(&scroll_ev).unwrap()).unwrap(),
        scroll_ev
    );

    let release_all_ev = InputEvent {
        kind: InputKind::Mouse,
        pointer_id: K_MOUSE_ACTION_RELEASE_ALL,
        ..InputEvent::default()
    };
    assert_eq!(
        decode_input_payload(&encode_input_payload(&release_all_ev).unwrap()).unwrap(),
        release_all_ev
    );

    // Invalid action (0 or > 5) rejected on encode and decode.
    for bad_action in [0u8, 6u8] {
        assert!(encode_input_payload(&InputEvent {
            kind: InputKind::Mouse,
            pointer_id: bad_action,
            ..InputEvent::default()
        })
        .is_err());
        let mut raw = [0u8; 28];
        raw[0] = InputKind::Mouse as u8;
        raw[1] = bad_action;
        assert!(decode_input_payload(&raw).is_err());
    }

    // Invalid button id (0 or > 5) rejected for ButtonDown/ButtonUp on encode and decode.
    for action in [K_MOUSE_ACTION_BUTTON_DOWN, K_MOUSE_ACTION_BUTTON_UP] {
        for bad_btn in [0u32, 6u32] {
            assert!(encode_input_payload(&InputEvent {
                kind: InputKind::Mouse,
                pointer_id: action,
                keycode: bad_btn,
                ..InputEvent::default()
            })
            .is_err());
            let mut raw = [0u8; 28];
            raw[0] = InputKind::Mouse as u8;
            raw[1] = action;
            raw[20..24].copy_from_slice(&bad_btn.to_le_bytes());
            assert!(decode_input_payload(&raw).is_err());
        }
    }
}
