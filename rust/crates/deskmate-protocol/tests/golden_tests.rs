use std::fs;
use std::path::PathBuf;

use deskmate_protocol::message_stream::{
    MessageStreamDecoder, StreamDecoderConfig, StreamEventKind,
};
use deskmate_protocol::protocol::{
    decode_audio_payload, decode_clipboard_sync_chunk, decode_color_profile,
    decode_control_payload, decode_mic_control, decode_pen_input_payload,
    decode_tablet_target_info, fnv1a_32, is_touch_bar_opcode, ColorProfileMode, ControlOpcode,
    ErrorCode, MicControlCommand, PenPhase, K_AUDIO_FLAG_UPLINK_MIC,
    K_CLIPBOARD_SYNC_ENCODING_VERSION, K_COLOR_PROFILE_FLAG_ACK,
    K_COLOR_PROFILE_FLAG_FALLBACK_8BIT, K_MIC_CONTROL_FLAG_AEC_NS_ENABLED,
};

fn decode_hex(text: &str) -> Vec<u8> {
    if text == "-" {
        return Vec::new();
    }
    assert_eq!(
        text.len() % 2,
        0,
        "hex string must have even length: {text}"
    );
    let mut out = Vec::with_capacity(text.len() / 2);
    let bytes = text.as_bytes();
    for i in (0..bytes.len()).step_by(2) {
        let hi = (bytes[i] as char).to_digit(16).expect("valid hex digit");
        let lo = (bytes[i + 1] as char)
            .to_digit(16)
            .expect("valid hex digit");
        out.push(((hi << 4) | lo) as u8);
    }
    out
}

fn parse_error_code(name: &str) -> ErrorCode {
    match name {
        "InvalidMagic" => ErrorCode::InvalidMagic,
        "UnsupportedVersion" => ErrorCode::UnsupportedVersion,
        "InvalidFragmentation" => ErrorCode::InvalidFragmentation,
        "EmptyVideoFragment" => ErrorCode::EmptyVideoFragment,
        "InvalidVideoStreamId" => ErrorCode::InvalidVideoStreamId,
        "InvalidSessionNonce" => ErrorCode::InvalidSessionNonce,
        "InvalidFlags" => ErrorCode::InvalidFlags,
        "PayloadTooLarge" => ErrorCode::PayloadTooLarge,
        other => panic!("unexpected error code in golden manifest: {other}"),
    }
}

fn verify_vector(
    name: &str,
    expectation: &str,
    expected_payload: &[u8],
    packet: &[u8],
    byte_by_byte: bool,
) {
    let mut decoder = MessageStreamDecoder::new(StreamDecoderConfig::default());
    let events = if byte_by_byte {
        let mut all = Vec::new();
        for b in packet {
            all.extend(decoder.feed(std::slice::from_ref(b)));
        }
        all
    } else {
        decoder.feed(packet)
    };

    if expectation == "message" {
        assert!(
            !decoder.failed(),
            "{name} (byte_by_byte={byte_by_byte}) failed unexpectedly"
        );
        assert_eq!(events.len(), 1, "{name}: expected 1 event");
        assert_eq!(events[0].kind, StreamEventKind::Message, "{name}");
        assert_eq!(
            events[0].payload, expected_payload,
            "{name}: payload mismatch"
        );

        match name {
            "input_pen" => {
                let pen = decode_pen_input_payload(&events[0].payload).expect("decode pen");
                assert_eq!(pen.phase, PenPhase::Move);
                assert_eq!(pen.x, 0.5_f32);
                assert_eq!(pen.y, 0.25_f32);
                assert_eq!(pen.pressure, 0.75_f32);
                assert_eq!(pen.tilt_x, -15.0_f32);
                assert_eq!(pen.tilt_y, 20.0_f32);
                assert_eq!(pen.twist, 90.0_f32);
            }
            "control_tablet_target_info" => {
                let ctrl = decode_control_payload(&events[0].payload).expect("decode ctrl");
                assert_eq!(ctrl.opcode, ControlOpcode::TabletTargetInfo);
                let target = decode_tablet_target_info(&ctrl.body).expect("decode tablet target");
                assert_eq!(target.target_width_px, 3840);
                assert_eq!(target.target_height_px, 2160);
            }
            "control_clipboard_sync" => {
                let ctrl = decode_control_payload(&events[0].payload).expect("decode ctrl");
                assert_eq!(ctrl.opcode, ControlOpcode::ClipboardSync);
                assert!(!is_touch_bar_opcode(ctrl.opcode));
                let chunk = decode_clipboard_sync_chunk(&ctrl.body).expect("decode clipboard");
                assert_eq!(chunk.encoding_version, K_CLIPBOARD_SYNC_ENCODING_VERSION);
                assert_eq!(chunk.flags, 0);
                assert_eq!(chunk.chunk_index, 0);
                assert_eq!(chunk.chunk_total, 1);
                assert_eq!(chunk.transfer_id, 1);
                assert_eq!(chunk.total_utf8_bytes, 2);
                assert_eq!(chunk.content_hash32, fnv1a_32(b"Hi"));
                assert_eq!(chunk.utf8_chunk, b"Hi");
            }
            "control_mic_control" => {
                let ctrl = decode_control_payload(&events[0].payload).expect("decode ctrl");
                assert_eq!(ctrl.opcode, ControlOpcode::MicControl);
                assert!(!is_touch_bar_opcode(ctrl.opcode));
                let mic = decode_mic_control(&ctrl.body).expect("decode mic");
                assert_eq!(mic.command, MicControlCommand::Start);
                assert_eq!(mic.flags, K_MIC_CONTROL_FLAG_AEC_NS_ENABLED);
                assert_eq!(mic.channels, 1);
                assert_eq!(mic.sample_rate_hz, 48_000);
            }
            "control_set_color_profile" => {
                let ctrl = decode_control_payload(&events[0].payload).expect("decode ctrl");
                assert_eq!(ctrl.opcode, ControlOpcode::SetColorProfile);
                assert!(!is_touch_bar_opcode(ctrl.opcode));
                let cp = decode_color_profile(&ctrl.body).expect("decode color profile");
                assert_eq!(
                    cp.flags,
                    K_COLOR_PROFILE_FLAG_ACK | K_COLOR_PROFILE_FLAG_FALLBACK_8BIT
                );
                assert_eq!(cp.color_mode, ColorProfileMode::DisplayP3);
                assert_eq!(cp.dynamic_range_mode.as_u8(), 5);
            }
            "audio_uplink_mic" => {
                let audio = decode_audio_payload(&events[0].payload).expect("decode audio");
                assert_eq!(audio.channels, 1);
                assert_eq!(audio.flags, K_AUDIO_FLAG_UPLINK_MIC);
                assert_eq!(audio.sample_rate_hz, 48_000);
                assert_eq!(audio.data, vec![0x01, 0x02, 0x03, 0x04]);
            }
            _ => {}
        }
    } else if expectation == "video" {
        assert!(!decoder.failed(), "{name} failed unexpectedly");
        assert_eq!(events.len(), 1, "{name}: expected 1 video event");
        assert_eq!(events[0].kind, StreamEventKind::VideoFrame, "{name}");
        assert_eq!(
            events[0].payload, expected_payload,
            "{name}: video payload mismatch"
        );
    } else if expectation == "unsupported" {
        assert!(!decoder.failed(), "{name} should not fail stream");
        assert_eq!(events.len(), 1, "{name}: expected 1 rejected event");
        assert_eq!(events[0].kind, StreamEventKind::RejectedMessage, "{name}");
        assert_eq!(
            events[0].error.code,
            ErrorCode::UnsupportedMessageType,
            "{name}"
        );
    } else if expectation == "incomplete" {
        assert!(!decoder.failed(), "{name} should wait for more bytes");
        assert!(events.is_empty(), "{name}: expected no events");
    } else if let Some(err_name) = expectation.strip_prefix("error:") {
        let expected_code = parse_error_code(err_name);
        assert!(decoder.failed(), "{name}: expected stream failure");
        assert_eq!(events.len(), 1, "{name}: expected 1 error event");
        assert_eq!(events[0].kind, StreamEventKind::StreamError, "{name}");
        assert_eq!(
            events[0].error.code, expected_code,
            "{name}: error code mismatch"
        );
    } else {
        panic!("{name}: unknown expectation '{expectation}'");
    }
}

#[test]
fn all_28_golden_vectors_match_byte_for_byte_and_whole_packet() {
    let manifest_path =
        PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../../testdata/golden/manifest.txt");
    let content = fs::read_to_string(&manifest_path)
        .unwrap_or_else(|e| panic!("failed to read {}: {e}", manifest_path.display()));

    let mut vector_count = 0usize;
    for raw_line in content.lines() {
        let line = raw_line.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let fields: Vec<&str> = line.split('|').map(str::trim).collect();
        assert_eq!(fields.len(), 4, "malformed manifest line: {line}");
        let name = fields[0];
        let expectation = fields[1];
        let expected_payload = decode_hex(fields[2]);
        let packet = decode_hex(fields[3]);

        verify_vector(name, expectation, &expected_payload, &packet, true);
        verify_vector(name, expectation, &expected_payload, &packet, false);
        vector_count += 1;
    }

    assert_eq!(vector_count, 28, "expected exactly 28 golden vectors");
}
