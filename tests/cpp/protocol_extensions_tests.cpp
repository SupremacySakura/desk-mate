#include "deskmate/protocol.hpp"
#include "test_macros.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

void test_input_multitouch_flags_round_trip() {
  deskmate::protocol::InputEvent event;
  event.kind = deskmate::protocol::InputKind::TouchMove;
  event.pointer_id = 9;
  event.flags = static_cast<std::uint16_t>(
      deskmate::protocol::kInputFlagPrimaryButton |
      deskmate::protocol::kInputFlagMultiTouchFrame |
      deskmate::protocol::kInputFlagFrameCommit |
      ((10U << deskmate::protocol::kInputFlagContactCountShift) &
       deskmate::protocol::kInputFlagContactCountMask));
  event.x = 0.25F;
  event.y = 0.75F;
  event.dx = -0.0125F;
  event.dy = 0.03125F;
  event.keycode = 0;

  const auto encoded = deskmate::protocol::encode_input_payload(event);
  CHECK(encoded);
  CHECK_EQ(encoded.value().size(), 28U);

  const auto decoded = deskmate::protocol::decode_input_payload(encoded.value());
  CHECK(decoded);
  CHECK_EQ(static_cast<int>(decoded.value().kind),
           static_cast<int>(deskmate::protocol::InputKind::TouchMove));
  CHECK_EQ(decoded.value().pointer_id, 9U);
  CHECK_EQ(decoded.value().flags, event.flags);
  CHECK_EQ((decoded.value().flags & deskmate::protocol::kInputFlagContactCountMask) >>
               deskmate::protocol::kInputFlagContactCountShift,
           10);
  CHECK((decoded.value().flags & deskmate::protocol::kInputFlagMultiTouchFrame) != 0U);
  CHECK((decoded.value().flags & deskmate::protocol::kInputFlagFrameCommit) != 0U);
  CHECK_EQ(decoded.value().x, 0.25F);
  CHECK_EQ(decoded.value().y, 0.75F);
  CHECK_EQ(decoded.value().dx, -0.0125F);
  CHECK_EQ(decoded.value().dy, 0.03125F);
}

void test_set_work_mode_and_release_all_round_trip() {
  using namespace deskmate::protocol;
  const SetWorkModeMessage req{WorkMode::KeyboardTrackpad, kWorkModeFlagAck};
  const auto encoded = encode_set_work_mode(req);
  CHECK(encoded);
  CHECK_EQ(encoded.value().size(), 2U);
  const auto decoded = decode_set_work_mode(encoded.value());
  CHECK(decoded);
  CHECK(decoded.value() == req);

  ControlMessage ctrl;
  ctrl.opcode = ControlOpcode::SetWorkMode;
  ctrl.proto_rev = 0;
  ctrl.config_id = 1;
  ctrl.body = encoded.value();
  const auto wire = encode_control_payload(ctrl);
  CHECK(wire);
  const auto ctrl_back = decode_control_payload(wire.value());
  CHECK(ctrl_back);
  CHECK(ctrl_back.value().opcode == ControlOpcode::SetWorkMode);
  CHECK(ctrl_back.value().body == encoded.value());

  InputEvent release_all;
  release_all.kind = InputKind::Key;
  release_all.flags = kKeyFlagReleaseAll;
  release_all.keycode = 0;
  const auto rel_encoded = encode_input_payload(release_all);
  CHECK(rel_encoded);
  const auto rel_decoded = decode_input_payload(rel_encoded.value());
  CHECK(rel_decoded);
  CHECK_EQ(rel_decoded.value().flags, kKeyFlagReleaseAll);
  CHECK_EQ(rel_decoded.value().keycode, 0U);

  InputEvent normal_zero;
  normal_zero.kind = InputKind::Key;
  normal_zero.flags = kKeyFlagDown;
  normal_zero.keycode = 0;
  CHECK(!encode_input_payload(normal_zero));

  InputEvent trackpad_ev;
  trackpad_ev.kind = InputKind::TouchMove;
  trackpad_ev.pointer_id = 1;
  trackpad_ev.flags = kInputFlagTrackpadSurface | kInputFlagMultiTouchFrame |
                      kInputFlagFrameCommit |
                      (2U << kInputFlagContactCountShift);
  trackpad_ev.x = 0.5F;
  trackpad_ev.y = 0.4F;
  trackpad_ev.dx = 1.666F;
  const auto tp_encoded = encode_input_payload(trackpad_ev);
  CHECK(tp_encoded);
  const auto tp_decoded = decode_input_payload(tp_encoded.value());
  CHECK(tp_decoded);
  CHECK((tp_decoded.value().flags & kInputFlagTrackpadSurface) != 0);
}

void test_touch_bar_protocol_messages_round_trip_and_validation() {
  using namespace deskmate::protocol;

  const TouchBarSubscribeMessage sub{
      static_cast<std::uint8_t>(kTouchBarFlagPreferSub | kTouchBarFlagPreferWords),
      static_cast<std::uint16_t>(kTbFeatSystemState | kTbFeatMediaState |
                                 kTbFeatLyrics | kTbFeatMediaArt | kTbFeatSpectrum),
      24, 16, 64, 1};
  const auto sub_enc = encode_touch_bar_subscribe(sub);
  CHECK(sub_enc);
  CHECK_EQ(sub_enc.value().size(), 12U);
  const auto sub_dec = decode_touch_bar_subscribe(sub_enc.value());
  CHECK(sub_dec);
  CHECK(sub_dec.value() == sub);

  ControlMessage ctrl;
  ctrl.opcode = ControlOpcode::TouchBarSubscribe;
  ctrl.config_id = 1;
  ctrl.body = sub_enc.value();
  const auto ctrl_wire = encode_control_payload(ctrl);
  CHECK(ctrl_wire);
  const auto ctrl_dec = decode_control_payload(ctrl_wire.value());
  CHECK(ctrl_dec);
  CHECK(ctrl_dec.value().opcode == ControlOpcode::TouchBarSubscribe);

  TouchBarSystemStateMessage sys;
  sys.app_category = TouchBarAppCategory::Ide;
  sys.state_flags = kTbSysFlagVolumeValid | kTbSysFlagBrightnessValid | kTbSysFlagBatteryValid;
  sys.volume_pct = 68;
  sys.brightness_pct = 82;
  sys.cpu_pct = 25;
  sys.mem_pct = 61;
  sys.battery_pct = 90;
  sys.ime_mode = TouchBarImeMode::Zh;
  sys.host_epoch_ms = 1796265000000ULL;
  sys.app_id = "com.microsoft.VSCode";
  sys.app_name = "Visual Studio Code";
  sys.ime_label = "中";
  const auto sys_enc = encode_touch_bar_system_state(sys);
  CHECK(sys_enc);
  const auto sys_dec = decode_touch_bar_system_state(sys_enc.value());
  CHECK(sys_dec);
  CHECK(sys_dec.value() == sys);

  TouchBarMediaStateMessage media;
  media.playback_state = TouchBarPlaybackState::Playing;
  media.media_flags = kTbMediaFlagHasLyrics | kTbMediaFlagHasArt | kTbMediaFlagCanSeek;
  media.track_id = 0x12345678U;
  media.duration_ms = 269000U;
  media.position_ms = 62400U;
  media.playback_rate_x1000 = 1000U;
  media.anchor_host_us = 9876543210ULL;
  media.title = "晴天";
  media.artist = "周杰伦";
  media.album = "叶惠美";
  media.source_app = "网易云音乐";
  const auto media_enc = encode_touch_bar_media_state(media);
  CHECK(media_enc);
  const auto media_dec = decode_touch_bar_media_state(media_enc.value());
  CHECK(media_dec);
  CHECK(media_dec.value() == media);

  TouchBarLyricStateMessage lyric;
  lyric.lyric_flags = kTbLyricFlagHasWordTiming;
  lyric.track_id = media.track_id;
  lyric.line_index = 14;
  lyric.line_start_ms = 62400;
  lyric.line_end_ms = 66100;
  lyric.text = "故事的小黄花 从出生那年就飘着";
  lyric.sub_text = "";
  lyric.next_text = "童年的荡秋千 随记忆一直晃到现在";
  lyric.word_spans = {
      TouchBarLyricWordSpan{0, 60, 6},
      TouchBarLyricWordSpan{650, 45, 3},
      TouchBarLyricWordSpan{1100, 90, 9},
  };
  const auto lyric_enc = encode_touch_bar_lyric_state(lyric);
  CHECK(lyric_enc);
  const auto lyric_dec = decode_touch_bar_lyric_state(lyric_enc.value());
  CHECK(lyric_dec);
  CHECK(lyric_dec.value() == lyric);

  TouchBarLyricStateMessage bad_lyric = lyric;
  bad_lyric.line_end_ms = 100;
  CHECK(!encode_touch_bar_lyric_state(bad_lyric));

  TouchBarMediaArtMessage art;
  art.image_format = TouchBarArtFormat::WebP;
  art.width = 64;
  art.height = 64;
  art.accent_r = 78;
  art.accent_g = 162;
  art.accent_b = 255;
  art.track_id = media.track_id;
  art.image_bytes = {0x52, 0x49, 0x46, 0x46, 0x10, 0x20, 0x30};
  const auto art_enc = encode_touch_bar_media_art(art);
  CHECK(art_enc);
  const auto art_dec = decode_touch_bar_media_art(art_enc.value());
  CHECK(art_dec);
  CHECK(art_dec.value() == art);

  TouchBarMediaArtMessage huge_art = art;
  huge_art.image_bytes.assign(kTbMaxMediaArtBytes + 1, 0xFF);
  CHECK(!encode_touch_bar_media_art(huge_art));

  TouchBarSpectrumMessage spec;
  spec.peak_level = 210;
  spec.flags = 0;
  spec.frame_seq = 42;
  spec.bands = {10, 30, 80, 120, 200, 180, 140, 90, 60, 40, 25, 20, 15, 10, 8, 5};
  const auto spec_enc = encode_touch_bar_spectrum(spec);
  CHECK(spec_enc);
  CHECK_EQ(spec_enc.value().size(), 28U);
  const auto spec_dec = decode_touch_bar_spectrum(spec_enc.value());
  CHECK(spec_dec);
  CHECK(spec_dec.value() == spec);

  TouchBarActionMessage act;
  act.action_kind = TouchBarActionKind::CopyTextToClipboard;
  act.flags = 0;
  act.param_i32 = 0;
  act.payload = lyric.text;
  const auto act_enc = encode_touch_bar_action(act);
  CHECK(act_enc);
  const auto act_dec = decode_touch_bar_action(act_enc.value());
  CHECK(act_dec);
  CHECK(act_dec.value() == act);

  TouchBarAppListMessage apps;
  apps.apps = {
      TouchBarAppEntry{kTbAppFlagActive, 0, "com.microsoft.VSCode", "VS Code"},
      TouchBarAppEntry{kTbAppFlagHasBadge, 3, "com.tencent.xinWeChat", "微信"},
  };
  const auto apps_enc = encode_touch_bar_app_list(apps);
  CHECK(apps_enc);
  const auto apps_dec = decode_touch_bar_app_list(apps_enc.value());
  CHECK(apps_dec);
  CHECK(apps_dec.value() == apps);
}

void test_stream_quality_protocol_round_trip_and_validation() {
  using deskmate::protocol::StreamChromaHint;
  using deskmate::protocol::StreamQualityMessage;
  using deskmate::protocol::StreamQualityPreset;

  const StreamQualityMessage msg{
      StreamQualityPreset::TextSharp,
      StreamChromaHint::Prefer444,
      60,
      deskmate::protocol::kStreamQualityFlagAck,
  };
  const auto encoded = deskmate::protocol::encode_stream_quality(msg);
  CHECK(encoded);
  CHECK_EQ(encoded.value().size(), 12U);
  const auto decoded = deskmate::protocol::decode_stream_quality(encoded.value());
  CHECK(decoded);
  CHECK(decoded.value() == msg);

  deskmate::protocol::ControlMessage ctrl{};
  ctrl.opcode = deskmate::protocol::ControlOpcode::SetStreamQuality;
  ctrl.config_id = 1;
  ctrl.body = encoded.value();
  const auto ctrl_bytes = deskmate::protocol::encode_control_payload(ctrl);
  CHECK(ctrl_bytes);
  const auto ctrl_back = deskmate::protocol::decode_control_payload(ctrl_bytes.value());
  CHECK(ctrl_back);
  CHECK(ctrl_back.value().opcode == deskmate::protocol::ControlOpcode::SetStreamQuality);

  // Auto bitrate (0) is valid; out-of-range bitrate (4 or 121) is rejected.
  StreamQualityMessage auto_msg{};
  auto_msg.preset = StreamQualityPreset::Standard;
  auto_msg.max_bitrate_mbps = 0;
  CHECK(deskmate::protocol::encode_stream_quality(auto_msg));
  auto_msg.max_bitrate_mbps = 4;
  CHECK(!deskmate::protocol::encode_stream_quality(auto_msg));
  auto_msg.max_bitrate_mbps = 121;
  CHECK(!deskmate::protocol::encode_stream_quality(auto_msg));

  // Corrupted version / reserved bytes / short buffer fail cleanly.
  auto bad_ver = encoded.value();
  bad_ver[0] = 9;
  CHECK(!deskmate::protocol::decode_stream_quality(bad_ver));
  auto bad_res = encoded.value();
  bad_res[6] = 1;
  CHECK(!deskmate::protocol::decode_stream_quality(bad_res));
  CHECK(!deskmate::protocol::decode_stream_quality(
      std::span<const std::uint8_t>(encoded.value()).first(11)));
}

void test_pen_input_and_tablet_target_info_round_trip_and_validation() {
  using namespace deskmate::protocol;

  const SetWorkModeMessage wm{WorkMode::DrawingTablet, kWorkModeFlagAck};
  const auto wm_enc = encode_set_work_mode(wm);
  CHECK(wm_enc);
  const auto wm_dec = decode_set_work_mode(wm_enc.value());
  CHECK(wm_dec);
  CHECK(wm_dec.value() == wm);
  CHECK_EQ(work_mode_name(WorkMode::DrawingTablet),
           std::string_view("drawing_tablet"));

  const TabletTargetInfoMessage info{0, 3840, 2160};
  const auto info_enc = encode_tablet_target_info(info);
  CHECK(info_enc);
  CHECK_EQ(info_enc.value().size(), 12U);
  const auto info_dec = decode_tablet_target_info(info_enc.value());
  CHECK(info_dec);
  CHECK(info_dec.value() == info);

  ControlMessage ctrl{};
  ctrl.opcode = ControlOpcode::TabletTargetInfo;
  ctrl.config_id = 1;
  ctrl.body = info_enc.value();
  const auto ctrl_wire = encode_control_payload(ctrl);
  CHECK(ctrl_wire);
  const auto ctrl_dec = decode_control_payload(ctrl_wire.value());
  CHECK(ctrl_dec);
  CHECK(ctrl_dec.value().opcode == ControlOpcode::TabletTargetInfo);

  CHECK(!encode_tablet_target_info(TabletTargetInfoMessage{0, 0, 1080}));
  CHECK(!encode_tablet_target_info(TabletTargetInfoMessage{1, 1920, 1080}));
  auto bad_info = info_enc.value();
  bad_info[0] = 2;
  CHECK(!decode_tablet_target_info(bad_info));
  bad_info = info_enc.value();
  bad_info[2] = 1;
  CHECK(!decode_tablet_target_info(bad_info));
  CHECK(!decode_tablet_target_info(
      std::span<const std::uint8_t>(info_enc.value()).first(11)));
  std::vector<std::uint8_t> info_13b = info_enc.value();
  info_13b.push_back(0x00);
  CHECK(!decode_tablet_target_info(info_13b));
  // Zero width / zero height on wire decode.
  auto zero_w = info_enc.value();
  zero_w[4] = zero_w[5] = zero_w[6] = zero_w[7] = 0;
  CHECK(!decode_tablet_target_info(zero_w));
  auto zero_h = info_enc.value();
  zero_h[8] = zero_h[9] = zero_h[10] = zero_h[11] = 0;
  CHECK(!decode_tablet_target_info(zero_h));

  PenInputEvent pen{};
  pen.phase = PenPhase::Move;
  pen.flags = static_cast<std::uint16_t>(kPenFlagInRange | kPenFlagTipDown |
                                         kPenFlagEraser |
                                         kPenFlagDrawingTabletSurface);
  pen.x = 0.375F;
  pen.y = 0.625F;
  pen.pressure = 0.85F;
  pen.tilt_x = -24.5F;
  pen.tilt_y = 31.25F;
  pen.twist = 120.0F;
  const auto pen_enc = encode_pen_input_payload(pen);
  CHECK(pen_enc);
  CHECK_EQ(pen_enc.value().size(), 32U);
  CHECK(is_pen_input_payload(pen_enc.value()));
  CHECK(!decode_input_payload(pen_enc.value()));
  const auto pen_dec = decode_pen_input_payload(pen_enc.value());
  CHECK(pen_dec);
  CHECK(pen_dec.value() == pen);

  PenInputEvent bad_pen = pen;
  bad_pen.pressure = 1.1F;
  CHECK(!encode_pen_input_payload(bad_pen));
  bad_pen = pen;
  bad_pen.tilt_x = -91.0F;
  CHECK(!encode_pen_input_payload(bad_pen));
  bad_pen = pen;
  bad_pen.twist = 361.0F;
  CHECK(!encode_pen_input_payload(bad_pen));
  bad_pen = pen;
  bad_pen.flags = 0x0040;
  CHECK(!encode_pen_input_payload(bad_pen));
  bad_pen = pen;
  bad_pen.x = std::numeric_limits<float>::quiet_NaN();
  CHECK(!encode_pen_input_payload(bad_pen));

  auto bad_wire = pen_enc.value();
  bad_wire[28] = 1;
  CHECK(!decode_pen_input_payload(bad_wire));
  bad_wire = pen_enc.value();
  bad_wire[1] = 0;
  CHECK(!decode_pen_input_payload(bad_wire));
  CHECK(!decode_pen_input_payload(
      std::span<const std::uint8_t>(pen_enc.value()).first(31)));
  // Decode-side out-of-range checks: length 33B, kind != 7, invalid flags mask, x > 1, y > 1.
  auto pen_33b = pen_enc.value();
  pen_33b.push_back(0x00);
  CHECK(!decode_pen_input_payload(pen_33b));
  bad_wire = pen_enc.value();
  bad_wire[0] = static_cast<std::uint8_t>(InputKind::TouchMove);
  CHECK(!decode_pen_input_payload(bad_wire));
  bad_wire = pen_enc.value();
  bad_wire[2] = 0x40;  // sets bit 6 (0x0040, outside kPenFlagValidMask)
  CHECK(!decode_pen_input_payload(bad_wire));
  auto over_pen = pen;
  over_pen.x = 1.0F;
  const auto valid_edge = encode_pen_input_payload(over_pen);
  CHECK(valid_edge);
  bad_wire = valid_edge.value();
  // Replace x (bytes 4..7) with IEEE-754 1.25f (0x3FA00000 LE: 00 00 A0 3F).
  bad_wire[4] = 0x00;
  bad_wire[5] = 0x00;
  bad_wire[6] = 0xA0;
  bad_wire[7] = 0x3F;
  CHECK(!decode_pen_input_payload(bad_wire));
  bad_wire = valid_edge.value();
  // Replace y (bytes 8..11) with IEEE-754 1.25f (0x3FA00000 LE).
  bad_wire[8] = 0x00;
  bad_wire[9] = 0x00;
  bad_wire[10] = 0xA0;
  bad_wire[11] = 0x3F;
  CHECK(!decode_pen_input_payload(bad_wire));
}

void test_clipboard_sync_codec_utf8_and_reassembler() {
  using namespace deskmate::protocol;

  CHECK(!is_touch_bar_opcode(ControlOpcode::ClipboardSync));
  CHECK_EQ(static_cast<unsigned>(ControlOpcode::ClipboardSync), 0x18U);
  CHECK_EQ(kInputCapClipboardSync, 0x0080U);

  // FNV-1a 32-bit known values.
  CHECK_EQ(fnv1a_32(""), 0x811C9DC5U);
  CHECK_EQ(fnv1a_32("Hi"), 0x67EB44BAU);

  // Strict RFC 3629 UTF-8 checks.
  CHECK(is_valid_utf8("Hello, 世界! 🚀"));
  CHECK(is_valid_utf8("\xF4\x8F\xBF\xBF"));  // U+10FFFF
  CHECK(!is_valid_utf8("\xED\xA0\x80"));     // U+D800 lone surrogate
  CHECK(!is_valid_utf8("\xED\xBF\xBF"));     // U+DFFF lone surrogate
  CHECK(!is_valid_utf8("\xC0\xAF"));         // overlong 2-byte
  CHECK(!is_valid_utf8("\xC1\xBF"));         // overlong 2-byte
  CHECK(!is_valid_utf8("\xE0\x80\xAF"));     // overlong 3-byte
  CHECK(!is_valid_utf8("\xF0\x80\x80\xAF")); // overlong 4-byte
  CHECK(!is_valid_utf8("\xF4\x90\x80\x80")); // > U+10FFFF
  CHECK(!is_valid_utf8("\xF5\x80\x80\x80")); // > U+10FFFF
  CHECK(!is_valid_utf8("\x80"));             // stray continuation
  CHECK(!is_valid_utf8("\xE4\xBD"));         // truncated 3-byte

  // Empty and oversized (> 65536 B) texts are rejected.
  CHECK(!split_clipboard_text("", 1));
  const std::string too_large(kClipboardMaxUtf8Bytes + 1U, 'a');
  const auto too_large_res = split_clipboard_text(too_large, 1);
  CHECK(!too_large_res);
  CHECK_EQ(static_cast<int>(too_large_res.error().code),
           static_cast<int>(ErrorCode::PayloadTooLarge));
  CHECK(!split_clipboard_text("bad\xED\xA0\x80utf8", 1));

  // Single-chunk round-trip with control envelope.
  {
    const std::string text = "DeskMate 跨端剪贴板测试 🚀";
    const auto chunks = split_clipboard_text(text, 7);
    CHECK(chunks);
    CHECK_EQ(chunks.value().size(), 1U);
    const auto body = encode_clipboard_sync_chunk(chunks.value()[0]);
    CHECK(body);
    CHECK_EQ(body.value().size(), kClipboardHeaderSize + text.size());

    ControlMessage ctrl{};
    ctrl.opcode = ControlOpcode::ClipboardSync;
    ctrl.config_id = 1;
    ctrl.body = body.value();
    const auto wire = encode_control_payload(ctrl);
    CHECK(wire);
    const auto ctrl_dec = decode_control_payload(wire.value());
    CHECK(ctrl_dec);
    CHECK(ctrl_dec.value().opcode == ControlOpcode::ClipboardSync);

    ClipboardReassembler reassembler;
    const auto res = reassembler.feed_encoded(ctrl_dec.value().body);
    CHECK(res.status == ClipboardFeedStatus::Complete);
    CHECK(res.text.has_value());
    CHECK_EQ(res.text->transfer_id, 7U);
    CHECK_EQ(res.text->content_hash32, fnv1a_32(text));
    CHECK_EQ(res.text->text, text);
  }

  // Max-size (65536 B = 18 chunks) with multi-byte UTF-8 crossing chunk edges.
  {
    std::string big;
    const std::string pattern = "中";  // 3 bytes; 3800 % 3 != 0 so boundary splits char!
    while (big.size() + 8U <= kClipboardMaxUtf8Bytes) {
      big += pattern;
    }
    big += "🚀";  // 4 bytes
    while (big.size() < kClipboardMaxUtf8Bytes) {
      big.push_back('x');
    }
    CHECK_EQ(big.size(), kClipboardMaxUtf8Bytes);

    const auto chunks = split_clipboard_text(big, 42);
    CHECK(chunks);
    CHECK_EQ(chunks.value().size(), static_cast<std::size_t>(kClipboardMaxChunks));

    ClipboardReassembler reassembler;
    for (std::size_t i = 0; i < chunks.value().size(); ++i) {
      const auto enc = encode_clipboard_sync_chunk(chunks.value()[i]);
      CHECK(enc);
      const auto res = reassembler.feed_encoded(enc.value());
      if (i + 1U < chunks.value().size()) {
        CHECK(res.status == ClipboardFeedStatus::Incomplete);
      } else {
        CHECK(res.status == ClipboardFeedStatus::Complete);
        CHECK(res.text.has_value());
        CHECK_EQ(res.text->transfer_id, 42U);
        CHECK_EQ(res.text->content_hash32, fnv1a_32(big));
        CHECK_EQ(res.text->text, big);
      }
    }
  }

  // ACK chunk encode/decode & does not disturb in-progress reassembly.
  {
    const auto ack = make_clipboard_ack_chunk(99, 123, 0xCAFEBABEU);
    const auto ack_enc = encode_clipboard_sync_chunk(ack);
    CHECK(ack_enc);
    CHECK_EQ(ack_enc.value().size(), kClipboardHeaderSize);
    const auto ack_dec = decode_clipboard_sync_chunk(ack_enc.value());
    CHECK(ack_dec);
    CHECK(ack_dec.value() == ack);

    ClipboardSyncChunk bad_ack = ack;
    bad_ack.utf8_chunk = "x";
    CHECK(!encode_clipboard_sync_chunk(bad_ack));

    // Start a 2-chunk transfer, interleave an ACK, then finish the transfer.
    const std::string long_text(kClipboardMaxChunkBytes + 100U, 'A');
    const auto chunks = split_clipboard_text(long_text, 100);
    CHECK(chunks);
    CHECK_EQ(chunks.value().size(), 2U);

    ClipboardReassembler reassembler;
    CHECK(reassembler.feed(chunks.value()[0]).status ==
          ClipboardFeedStatus::Incomplete);
    const auto ack_res = reassembler.feed_encoded(ack_enc.value());
    CHECK(ack_res.status == ClipboardFeedStatus::Ack);
    CHECK_EQ(ack_res.transfer_id, 99U);
    const auto done = reassembler.feed(chunks.value()[1]);
    CHECK(done.status == ClipboardFeedStatus::Complete);
    CHECK_EQ(done.text->text, long_text);
  }

  // Header & reassembly rejection cases.
  {
    const auto base_chunks = split_clipboard_text("abc", 10);
    CHECK(base_chunks);
    const auto base_wire = encode_clipboard_sync_chunk(base_chunks.value()[0]);
    CHECK(base_wire);

    // Non-zero reserved flag bit.
    auto bad = base_wire.value();
    bad[1] = 0x02;
    CHECK(!decode_clipboard_sync_chunk(bad));

    // Invalid encoding_version.
    bad = base_wire.value();
    bad[0] = 2;
    CHECK(!decode_clipboard_sync_chunk(bad));

    // chunk_total == 0 and chunk_total > 18.
    bad = base_wire.value();
    bad[3] = 0;
    CHECK(!decode_clipboard_sync_chunk(bad));
    bad = base_wire.value();
    bad[3] = 19;
    CHECK(!decode_clipboard_sync_chunk(bad));

    // chunk_index >= chunk_total.
    bad = base_wire.value();
    bad[2] = 1;
    CHECK(!decode_clipboard_sync_chunk(bad));

    // total_utf8_bytes == 0 and > 65536.
    bad = base_wire.value();
    bad[8] = bad[9] = bad[10] = bad[11] = 0;
    CHECK(!decode_clipboard_sync_chunk(bad));
    bad = base_wire.value();
    bad[8] = 0x01;
    bad[9] = 0x00;
    bad[10] = 0x01;
    bad[11] = 0x00;  // 65537 LE
    CHECK(!decode_clipboard_sync_chunk(bad));

    // Oversized chunk (> 3800 B).
    std::vector<std::uint8_t> oversized_body(
        kClipboardHeaderSize + kClipboardMaxChunkBytes + 1U, 'x');
    oversized_body[0] = kClipboardSyncEncodingVersion;
    oversized_body[1] = 0;
    oversized_body[2] = 0;
    oversized_body[3] = 1;
    oversized_body[8] = 0x00;
    oversized_body[9] = 0x10;  // 4096
    CHECK(!decode_clipboard_sync_chunk(oversized_body));

    // Length mismatch in single chunk.
    ClipboardSyncChunk len_mismatch = base_chunks.value()[0];
    len_mismatch.total_utf8_bytes = 5;
    ClipboardReassembler r;
    CHECK(r.feed(len_mismatch).status == ClipboardFeedStatus::Rejected);

    // Bad hash after reassembly.
    ClipboardSyncChunk bad_hash = base_chunks.value()[0];
    bad_hash.content_hash32 ^= 1U;
    CHECK(r.feed(bad_hash).status == ClipboardFeedStatus::Rejected);

    // Invalid UTF-8 after reassembly.
    ClipboardSyncChunk bad_utf8;
    bad_utf8.encoding_version = kClipboardSyncEncodingVersion;
    bad_utf8.chunk_index = 0;
    bad_utf8.chunk_total = 1;
    bad_utf8.transfer_id = 55;
    bad_utf8.utf8_chunk = "\xED\xA0\x80";
    bad_utf8.total_utf8_bytes = 3;
    bad_utf8.content_hash32 = fnv1a_32(bad_utf8.utf8_chunk);
    CHECK(r.feed(bad_utf8).status == ClipboardFeedStatus::Rejected);

    // Wrong transfer_id and out-of-order chunks.
    const std::string two_chunk_text(kClipboardMaxChunkBytes + 50U, 'Z');
    const auto two_chunks = split_clipboard_text(two_chunk_text, 200);
    CHECK(two_chunks);
    CHECK_EQ(two_chunks.value().size(), 2U);

    // Out-of-order: chunk 1 first.
    CHECK(r.feed(two_chunks.value()[1]).status == ClipboardFeedStatus::Rejected);

    // Wrong transfer_id on chunk 1.
    CHECK(r.feed(two_chunks.value()[0]).status ==
          ClipboardFeedStatus::Incomplete);
    ClipboardSyncChunk wrong_tid = two_chunks.value()[1];
    wrong_tid.transfer_id = 201;
    CHECK(r.feed(wrong_tid).status == ClipboardFeedStatus::Rejected);
    // Original transfer can still finish once wrong chunk is rejected.
    const auto finished = r.feed(two_chunks.value()[1]);
    CHECK(finished.status == ClipboardFeedStatus::Complete);
    CHECK_EQ(finished.text->text, two_chunk_text);

    // Duplicate chunk 0 inside same transfer is rejected as out-of-order.
    CHECK(r.feed(two_chunks.value()[0]).status ==
          ClipboardFeedStatus::Incomplete);
    CHECK(r.feed(two_chunks.value()[0]).status == ClipboardFeedStatus::Rejected);
  }
}

void test_canvas_native_touch_color_profile_mic_control_and_uplink_audio() {
  using namespace deskmate::protocol;

  // 1. Canvas native touch capability & flag bitmask separation.
  CHECK_EQ(kInputCapCanvasNativeTouch, 0x0100U);
  CHECK_EQ(kInputFlagCanvasTouch, 0x0020U);
  CHECK_EQ(static_cast<unsigned>(kInputFlagCanvasTouch &
                                 kInputFlagContactCountMask),
           0U);
  CHECK_EQ(static_cast<unsigned>(
               kInputFlagCanvasTouch &
               (kInputFlagPrimaryButton | kInputFlagMultiTouchFrame |
                kInputFlagFrameCommit | kInputFlagTrackpadSurface |
                kInputFlagTrackpadButtonEvent)),
           0U);

  InputEvent canvas_ev{};
  canvas_ev.kind = InputKind::TouchMove;
  canvas_ev.pointer_id = 3;
  canvas_ev.flags = static_cast<std::uint16_t>(
      kInputFlagCanvasTouch | kInputFlagMultiTouchFrame | kInputFlagFrameCommit |
      (2U << kInputFlagContactCountShift));
  canvas_ev.x = 0.42F;
  canvas_ev.y = 0.58F;
  const auto canvas_enc = encode_input_payload(canvas_ev);
  CHECK(canvas_enc);
  const auto canvas_dec = decode_input_payload(canvas_enc.value());
  CHECK(canvas_dec);
  CHECK((canvas_dec.value().flags & kInputFlagCanvasTouch) != 0U);
  CHECK_EQ((canvas_dec.value().flags & kInputFlagContactCountMask) >>
               kInputFlagContactCountShift,
           2);

  // 2. 0x1A SetColorProfile codec, validation, and v1.21.0 forward compatibility.
  CHECK_EQ(kInputCapColorProfile, 0x0200U);
  CHECK_EQ(static_cast<unsigned>(ControlOpcode::SetColorProfile), 0x1AU);
  CHECK(!is_touch_bar_opcode(ControlOpcode::SetColorProfile));
  CHECK_EQ(color_profile_mode_name(ColorProfileMode::Auto),
           std::string_view("auto"));
  CHECK_EQ(color_profile_mode_name(ColorProfileMode::StandardSrgb),
           std::string_view("standard_srgb"));
  CHECK_EQ(color_profile_mode_name(ColorProfileMode::DisplayP3),
           std::string_view("display_p3"));

  for (const ColorProfileMode mode :
       {ColorProfileMode::Auto, ColorProfileMode::StandardSrgb,
        ColorProfileMode::DisplayP3}) {
    const ColorProfileMessage msg{
        static_cast<std::uint8_t>(kColorProfileFlagAck |
                                  kColorProfileFlagFallback8Bit),
        mode, DynamicRangeMode::Sdr8Bit};
    const auto enc = encode_color_profile(msg);
    CHECK(enc);
    CHECK_EQ(enc.value().size(), 4U);
    CHECK_EQ(enc.value()[0], kColorProfileEncodingVersion);
    CHECK_EQ(enc.value()[3], 0U);
    const auto dec = decode_color_profile(enc.value());
    CHECK(dec);
    CHECK(dec.value() == msg);

    ControlMessage ctrl{};
    ctrl.opcode = ControlOpcode::SetColorProfile;
    ctrl.config_id = 1;
    ctrl.body = enc.value();
    const auto wire = encode_control_payload(ctrl);
    CHECK(wire);
    const auto ctrl_back = decode_control_payload(wire.value());
    CHECK(ctrl_back);
    CHECK(ctrl_back.value().opcode == ControlOpcode::SetColorProfile);
  }

  // Forward-compat: byte 3 (`reserved`, reused as `dynamic_range_mode` in v1.21.0)
  // and unknown flag bits MUST NOT be rejected and MUST be preserved verbatim.
  {
    const std::array<std::uint8_t, 4> future_v121_body{
        kColorProfileEncodingVersion,
        static_cast<std::uint8_t>(kColorProfileFlagAck |
                                  kColorProfileFlagFallback8Bit | 0x80U),
        static_cast<std::uint8_t>(ColorProfileMode::DisplayP3),
        0x07U};
    const auto decoded = decode_color_profile(future_v121_body);
    CHECK(decoded);
    CHECK_EQ(decoded.value().flags,
             static_cast<std::uint8_t>(kColorProfileFlagAck |
                                       kColorProfileFlagFallback8Bit | 0x80U));
    CHECK(decoded.value().color_mode == ColorProfileMode::DisplayP3);
    CHECK_EQ(static_cast<std::uint8_t>(decoded.value().dynamic_range_mode),
             0x07U);
    const auto reencoded = encode_color_profile(decoded.value());
    CHECK(reencoded);
    CHECK_EQ(reencoded.value(),
             std::vector<std::uint8_t>(future_v121_body.begin(),
                                       future_v121_body.end()));
  }

  // Invalid color_mode / version / length rejections.
  {
    ColorProfileMessage bad_mode{};
    bad_mode.color_mode = static_cast<ColorProfileMode>(3);
    CHECK(!encode_color_profile(bad_mode));

    CHECK(!decode_color_profile(std::array<std::uint8_t, 3>{1, 0, 0}));
    CHECK(!decode_color_profile(std::array<std::uint8_t, 5>{1, 0, 0, 0, 0}));
    CHECK(!decode_color_profile(std::array<std::uint8_t, 4>{2, 0, 0, 0}));
    CHECK(!decode_color_profile(std::array<std::uint8_t, 4>{1, 0, 3, 0}));
  }

  // 3. 0x19 MicControl codec and validation.
  CHECK_EQ(kInputCapMicUplink, 0x0400U);
  CHECK_EQ(static_cast<unsigned>(ControlOpcode::MicControl), 0x19U);
  CHECK(!is_touch_bar_opcode(ControlOpcode::MicControl));
  CHECK_EQ(mic_control_command_name(MicControlCommand::Start),
           std::string_view("start"));
  CHECK_EQ(mic_control_command_name(MicControlCommand::Stop),
           std::string_view("stop"));
  CHECK_EQ(mic_control_command_name(MicControlCommand::Mute),
           std::string_view("mute"));
  CHECK_EQ(mic_control_command_name(MicControlCommand::Unmute),
           std::string_view("unmute"));
  CHECK_EQ(mic_control_command_name(MicControlCommand::StatusReport),
           std::string_view("status_report"));

  for (const MicControlCommand cmd :
       {MicControlCommand::Start, MicControlCommand::Stop,
        MicControlCommand::Mute, MicControlCommand::Unmute,
        MicControlCommand::StatusReport}) {
    const MicControlMessage msg{
        cmd,
        static_cast<std::uint8_t>(kMicControlFlagAck |
                                  kMicControlFlagAecNsEnabled),
        1, 48000};
    const auto enc = encode_mic_control(msg);
    CHECK(enc);
    CHECK_EQ(enc.value().size(), 8U);
    const auto dec = decode_mic_control(enc.value());
    CHECK(dec);
    CHECK(dec.value() == msg);

    ControlMessage ctrl{};
    ctrl.opcode = ControlOpcode::MicControl;
    ctrl.config_id = 1;
    ctrl.body = enc.value();
    const auto wire = encode_control_payload(ctrl);
    CHECK(wire);
    const auto ctrl_back = decode_control_payload(wire.value());
    CHECK(ctrl_back);
    CHECK(ctrl_back.value().opcode == ControlOpcode::MicControl);
  }
  CHECK(encode_mic_control(
      MicControlMessage{MicControlCommand::StatusReport,
                        static_cast<std::uint8_t>(
                            kMicControlFlagPermissionDenied |
                            kMicControlFlagDriverUnavailable),
                        2, 192000}));

  // Reject invalid command / channels / sample_rate / version / length.
  CHECK(!encode_mic_control(
      MicControlMessage{static_cast<MicControlCommand>(0), 0, 1, 48000}));
  CHECK(!encode_mic_control(
      MicControlMessage{static_cast<MicControlCommand>(6), 0, 1, 48000}));
  CHECK(!encode_mic_control(
      MicControlMessage{MicControlCommand::Start, 0, 0, 48000}));
  CHECK(!encode_mic_control(
      MicControlMessage{MicControlCommand::Start, 0, 3, 48000}));
  CHECK(!encode_mic_control(
      MicControlMessage{MicControlCommand::Start, 0, 1, 7999}));
  CHECK(!encode_mic_control(
      MicControlMessage{MicControlCommand::Start, 0, 1, 192001}));

  const auto valid_mic = encode_mic_control(MicControlMessage{}).value();
  CHECK(!decode_mic_control(std::span<const std::uint8_t>(valid_mic).first(7)));
  auto mic_9b = valid_mic;
  mic_9b.push_back(0);
  CHECK(!decode_mic_control(mic_9b));
  auto bad_mic = valid_mic;
  bad_mic[0] = 2;
  CHECK(!decode_mic_control(bad_mic));
  bad_mic = valid_mic;
  bad_mic[1] = 0;
  CHECK(!decode_mic_control(bad_mic));
  bad_mic = valid_mic;
  bad_mic[1] = 6;
  CHECK(!decode_mic_control(bad_mic));
  bad_mic = valid_mic;
  bad_mic[3] = 3;
  CHECK(!decode_mic_control(bad_mic));
  bad_mic = valid_mic;
  bad_mic[4] = 0x3F;
  bad_mic[5] = 0x1F;
  bad_mic[6] = 0x00;
  bad_mic[7] = 0x00;  // 7999 Hz LE
  CHECK(!decode_mic_control(bad_mic));

  // 4. kAudioFlagUplinkMic encoding/decoding and unknown flag rejection.
  CHECK_EQ(kAudioFlagUplinkMic, 0x0001U);
  AudioFrame uplink{};
  uplink.codec = AudioCodec::PcmS16Le;
  uplink.channels = 1;
  uplink.flags = kAudioFlagUplinkMic;
  uplink.sample_rate_hz = 48000;
  uplink.data.assign(960, 0x5A);  // 10 ms mono 48 kHz S16LE
  const auto uplink_enc = encode_audio_payload(uplink);
  CHECK(uplink_enc);
  CHECK_EQ(uplink_enc.value().size(), kAudioPayloadHeaderSize + 960U);
  const auto uplink_dec = decode_audio_payload(uplink_enc.value());
  CHECK(uplink_dec);
  CHECK_EQ(uplink_dec.value().flags, kAudioFlagUplinkMic);
  CHECK_EQ(uplink_dec.value().channels, 1U);
  CHECK_EQ(uplink_dec.value().sample_rate_hz, 48000U);
  CHECK_EQ(uplink_dec.value().data, uplink.data);

  AudioFrame bad_audio_flags = uplink;
  bad_audio_flags.flags = 0x0002;
  CHECK(!encode_audio_payload(bad_audio_flags));
  auto bad_audio_wire = uplink_enc.value();
  bad_audio_wire[2] = 0x02;
  CHECK(!decode_audio_payload(bad_audio_wire));
}

void test_hdr10_capability_dynamic_range_mode_and_sanitize() {
  using namespace deskmate::protocol;

  CHECK_EQ(kInputCapHdr10, 0x0800U);
  CHECK_EQ(kColorProfileFlagFallback8Bit, 0x02U);

  CHECK_EQ(dynamic_range_mode_name(DynamicRangeMode::Sdr8Bit),
           std::string_view("sdr_8bit"));
  CHECK_EQ(dynamic_range_mode_name(DynamicRangeMode::Sdr10Bit),
           std::string_view("sdr_10bit"));
  CHECK_EQ(dynamic_range_mode_name(DynamicRangeMode::Hdr10Pq),
           std::string_view("hdr10_pq"));
  CHECK_EQ(dynamic_range_mode_name(static_cast<DynamicRangeMode>(3)),
           std::string_view("unknown"));
  CHECK(is_known_dynamic_range_mode(DynamicRangeMode::Sdr8Bit));
  CHECK(is_known_dynamic_range_mode(DynamicRangeMode::Sdr10Bit));
  CHECK(is_known_dynamic_range_mode(DynamicRangeMode::Hdr10Pq));
  CHECK(!is_known_dynamic_range_mode(static_cast<DynamicRangeMode>(3)));
  CHECK(!is_known_dynamic_range_mode(static_cast<DynamicRangeMode>(0xFF)));

  // Round-trip all ColorProfileMode x DynamicRangeMode combinations & ControlMessage envelopes.
  for (const ColorProfileMode color_mode :
       {ColorProfileMode::Auto, ColorProfileMode::StandardSrgb,
        ColorProfileMode::DisplayP3}) {
    for (const DynamicRangeMode dr_mode :
         {DynamicRangeMode::Sdr8Bit, DynamicRangeMode::Sdr10Bit,
          DynamicRangeMode::Hdr10Pq}) {
      const ColorProfileMessage msg{
          static_cast<std::uint8_t>(kColorProfileFlagAck),
          color_mode,
          dr_mode,
      };
      const auto enc = encode_color_profile(msg);
      CHECK(enc);
      CHECK_EQ(enc.value().size(), 4U);
      CHECK_EQ(enc.value()[0], kColorProfileEncodingVersion);
      CHECK_EQ(enc.value()[1], kColorProfileFlagAck);
      CHECK_EQ(enc.value()[2], static_cast<std::uint8_t>(color_mode));
      CHECK_EQ(enc.value()[3], static_cast<std::uint8_t>(dr_mode));
      const auto dec = decode_color_profile(enc.value());
      CHECK(dec);
      CHECK(dec.value() == msg);

      ControlMessage ctrl{};
      ctrl.opcode = ControlOpcode::SetColorProfile;
      ctrl.config_id = 7;
      ctrl.body = enc.value();
      const auto wire = encode_control_payload(ctrl);
      CHECK(wire);
      const auto ctrl_back = decode_control_payload(wire.value());
      CHECK(ctrl_back);
      CHECK(ctrl_back.value().opcode == ControlOpcode::SetColorProfile);
      const auto body_back = decode_color_profile(ctrl_back.value().body);
      CHECK(body_back);
      CHECK(body_back.value() == msg);
    }
  }

  // sanitize_outgoing_color_profile: downgrade to Sdr8Bit when peer lacks kInputCapHdr10.
  const ColorProfileMessage hdr_req{
      0, ColorProfileMode::DisplayP3, DynamicRangeMode::Hdr10Pq};
  const ColorProfileMessage sanitized_legacy =
      sanitize_outgoing_color_profile(hdr_req, false);
  CHECK(sanitized_legacy.color_mode == ColorProfileMode::DisplayP3);
  CHECK(sanitized_legacy.dynamic_range_mode == DynamicRangeMode::Sdr8Bit);
  CHECK_EQ(sanitized_legacy.flags, 0U);

  const ColorProfileMessage sanitized_hdr =
      sanitize_outgoing_color_profile(hdr_req, true);
  CHECK(sanitized_hdr == hdr_req);

  const ColorProfileMessage sdr10_req{
      kColorProfileFlagAck, ColorProfileMode::Auto, DynamicRangeMode::Sdr10Bit};
  CHECK(sanitize_outgoing_color_profile(sdr10_req, false).dynamic_range_mode ==
        DynamicRangeMode::Sdr8Bit);
  CHECK(sanitize_outgoing_color_profile(sdr10_req, true).dynamic_range_mode ==
        DynamicRangeMode::Sdr10Bit);
}

void test_text_input_codec_and_validation() {
  using deskmate::protocol::ControlMessage;
  using deskmate::protocol::ControlOpcode;
  using deskmate::protocol::decode_control_payload;
  using deskmate::protocol::decode_text_input;
  using deskmate::protocol::encode_control_payload;
  using deskmate::protocol::encode_text_input;
  using deskmate::protocol::is_touch_bar_opcode;
  using deskmate::protocol::kInputCapTextInput;
  using deskmate::protocol::kMaxNonVideoPayload;
  using deskmate::protocol::kMaxTextInputBytes;
  using deskmate::protocol::kTextInputHeaderSize;
  using deskmate::protocol::TextInputMessage;

  CHECK_EQ(static_cast<unsigned>(ControlOpcode::TextInput), 0x1DU);
  CHECK_EQ(kInputCapTextInput, 0x2000U);
  CHECK_EQ(kMaxTextInputBytes, 4000U);
  CHECK(kTextInputHeaderSize + kMaxTextInputBytes <= kMaxNonVideoPayload - 10U);
  CHECK(!is_touch_bar_opcode(ControlOpcode::TextInput));

  // Roundtrip ASCII, Chinese UTF-8, 4-byte Emoji, mixed, and max-size payload.
  const std::vector<std::string> valid_cases{
      "Hello, DeskMate!",
      "你好，桌伴副屏！",
      "🚀🎉🔥",
      "Mix 中文 + English + 🚀 end",
      std::string(kMaxTextInputBytes, 'a'),
  };
  for (const auto& text : valid_cases) {
    const TextInputMessage msg{text};
    const auto encoded = encode_text_input(msg);
    CHECK(encoded.has_value());
    CHECK_EQ(encoded.value().size(), kTextInputHeaderSize + text.size());

    const auto decoded = decode_text_input(encoded.value());
    CHECK(decoded.has_value());
    CHECK(decoded.value() == msg);

    ControlMessage ctrl;
    ctrl.opcode = ControlOpcode::TextInput;
    ctrl.config_id = 7;
    ctrl.body = encoded.value();
    const auto wire = encode_control_payload(ctrl);
    CHECK(wire.has_value());
    const auto ctrl_back = decode_control_payload(wire.value());
    CHECK(ctrl_back.has_value());
    CHECK(ctrl_back.value().opcode == ControlOpcode::TextInput);
    const auto body_back = decode_text_input(ctrl_back.value().body);
    CHECK(body_back.has_value());
    CHECK(body_back.value() == msg);
  }

  // Encode rejections: empty, oversized, invalid UTF-8.
  CHECK(!encode_text_input(TextInputMessage{""}));
  CHECK(!encode_text_input(
      TextInputMessage{std::string(kMaxTextInputBytes + 1U, 'x')}));
  CHECK(!encode_text_input(TextInputMessage{std::string("bad\xED\xA0\x80", 6)}));
  CHECK(!encode_text_input(TextInputMessage{std::string("\xE4\xB8", 2)}));
  CHECK(!encode_text_input(TextInputMessage{std::string("\xF0\x28\x8C\x28", 4)}));

  // Decode rejections: truncated header, bad version/flags, length=0, >max,
  // truncated body, trailing garbage, invalid UTF-8.
  CHECK(!decode_text_input(std::vector<std::uint8_t>{}));
  CHECK(!decode_text_input(std::vector<std::uint8_t>{1, 0, 1}));
  CHECK(!decode_text_input(std::vector<std::uint8_t>{2, 0, 1, 0, 'a'}));
  CHECK(!decode_text_input(std::vector<std::uint8_t>{1, 1, 1, 0, 'a'}));
  CHECK(!decode_text_input(std::vector<std::uint8_t>{1, 0, 0, 0}));
  {
    const std::uint16_t too_big = static_cast<std::uint16_t>(kMaxTextInputBytes + 1U);
    std::vector<std::uint8_t> body{
        1, 0, static_cast<std::uint8_t>(too_big & 0xFFU),
        static_cast<std::uint8_t>((too_big >> 8U) & 0xFFU)};
    body.resize(kTextInputHeaderSize + too_big, 'z');
    CHECK(!decode_text_input(body));
  }
  CHECK(!decode_text_input(std::vector<std::uint8_t>{1, 0, 5, 0, 'a', 'b'}));
  CHECK(!decode_text_input(std::vector<std::uint8_t>{1, 0, 1, 0, 'a', 'b'}));
  CHECK(!decode_text_input(
      std::vector<std::uint8_t>{1, 0, 3, 0, 0xED, 0xA0, 0x80}));
  CHECK(!decode_text_input(std::vector<std::uint8_t>{1, 0, 1, 0, 0xFF}));
}

void test_session_readiness_and_input_share_protocol_extensions() {
  using namespace deskmate::protocol;

  // Reserved 0x0F remains untouched, new opcodes sit after 0x1D.
  CHECK_EQ(static_cast<unsigned>(ControlOpcode::TextInput), 0x1DU);
  CHECK_EQ(static_cast<unsigned>(ControlOpcode::SessionReadiness), 0x1EU);
  CHECK_EQ(static_cast<unsigned>(ControlOpcode::InputShareControl), 0x1FU);
  CHECK(!is_touch_bar_opcode(ControlOpcode::SessionReadiness));
  CHECK(!is_touch_bar_opcode(ControlOpcode::InputShareControl));

  // New capability bits and negotiation helpers.
  CHECK_EQ(kInputCapReadinessFeedback, 0x4000U);
  CHECK_EQ(kInputCapInputShare, 0x8000U);
  CHECK(!supports_readiness_feedback(kInputCapReadinessFeedback, 0U));
  CHECK(!supports_readiness_feedback(0U, kInputCapReadinessFeedback));
  CHECK(supports_readiness_feedback(
      static_cast<std::uint16_t>(kInputCapReadinessFeedback | kInputCapTextInput),
      kInputCapReadinessFeedback));
  CHECK(!supports_input_share_protocol(kInputCapInputShare, 0U));
  CHECK(!supports_input_share_protocol(0U, kInputCapInputShare));
  CHECK(supports_input_share_protocol(
      kInputCapInputShare,
      static_cast<std::uint16_t>(kInputCapInputShare | kInputCapReadinessFeedback)));

  // sanitize_outgoing_work_mode blocks WorkMode::InputShare for legacy peers.
  CHECK(sanitize_outgoing_work_mode(WorkMode::ExtendedDisplay, false) ==
        WorkMode::ExtendedDisplay);
  CHECK(sanitize_outgoing_work_mode(WorkMode::KeyboardTrackpad, false) ==
        WorkMode::KeyboardTrackpad);
  CHECK(sanitize_outgoing_work_mode(WorkMode::MirrorDisplay, false) ==
        WorkMode::MirrorDisplay);
  CHECK(sanitize_outgoing_work_mode(WorkMode::DrawingTablet, false) ==
        WorkMode::DrawingTablet);
  CHECK(!sanitize_outgoing_work_mode(WorkMode::InputShare, false).has_value());
  CHECK(sanitize_outgoing_work_mode(WorkMode::InputShare, true) ==
        WorkMode::InputShare);

  // WorkMode::InputShare = 5 round-trip and name.
  CHECK_EQ(static_cast<unsigned>(WorkMode::InputShare), 5U);
  CHECK_EQ(work_mode_name(WorkMode::InputShare),
           std::string_view("input_share"));
  const SetWorkModeMessage input_share_wm{WorkMode::InputShare, kWorkModeFlagAck};
  const auto wm_enc = encode_set_work_mode(input_share_wm);
  CHECK(wm_enc);
  const auto wm_dec = decode_set_work_mode(wm_enc.value());
  CHECK(wm_dec);
  CHECK(wm_dec.value() == input_share_wm);
  CHECK(!decode_set_work_mode(std::array<std::uint8_t, 2>{6, 0}));

  // SessionReadiness (0x1E): all stages + name + control envelope round-trip.
  CHECK_EQ(kSessionReadinessBodySize, 18U);
  const std::array<std::pair<ReadinessStage, std::string_view>, 8> stages{{
      {ReadinessStage::Waiting, "waiting"},
      {ReadinessStage::PacketsReceived, "packets_received"},
      {ReadinessStage::DecodedOutput, "decoded_output"},
      {ReadinessStage::RenderCommitted, "render_committed"},
      {ReadinessStage::SystemPresented, "system_presented"},
      {ReadinessStage::InputChannelReady, "input_channel_ready"},
      {ReadinessStage::PeerUnsupported, "peer_unsupported"},
      {ReadinessStage::Failed, "failed"},
  }};
  for (const auto& [stage, name] : stages) {
    CHECK_EQ(readiness_stage_name(stage), name);
    const SessionReadinessMessage msg{
        kSessionReadinessEncodingVersion,
        WorkMode::InputShare,
        stage,
        static_cast<std::uint8_t>(kReadinessFlagAck | kReadinessFlagVideoMode),
        0x11223344U,
        5U,
        0xAABBCCDDU,
        0x1234U,
    };
    const auto enc = encode_session_readiness(msg);
    CHECK(enc);
    CHECK_EQ(enc.value().size(), 18U);
    const auto dec = decode_session_readiness(enc.value());
    CHECK(dec);
    CHECK(dec.value() == msg);

    ControlMessage ctrl{};
    ctrl.opcode = ControlOpcode::SessionReadiness;
    ctrl.config_id = 9;
    ctrl.body = enc.value();
    const auto wire = encode_control_payload(ctrl);
    CHECK(wire);
    const auto ctrl_back = decode_control_payload(wire.value());
    CHECK(ctrl_back);
    CHECK(ctrl_back.value().opcode == ControlOpcode::SessionReadiness);
    const auto decoded_body = decode_session_readiness(ctrl_back.value().body);
    CHECK(decoded_body);
    CHECK(decoded_body.value() == msg);
  }
  CHECK_EQ(readiness_stage_name(static_cast<ReadinessStage>(8)),
           std::string_view("unknown"));

  // SessionReadiness rejections: wrong version, truncated, oversized, bad mode/stage.
  const SessionReadinessMessage valid_sr{};
  const auto valid_sr_bytes = encode_session_readiness(valid_sr).value();
  {
    SessionReadinessMessage bad_ver_msg = valid_sr;
    bad_ver_msg.version = 2;
    CHECK(!encode_session_readiness(bad_ver_msg));
    SessionReadinessMessage bad_mode_msg = valid_sr;
    bad_mode_msg.work_mode = static_cast<WorkMode>(6);
    CHECK(!encode_session_readiness(bad_mode_msg));
    SessionReadinessMessage bad_stage_msg = valid_sr;
    bad_stage_msg.stage = static_cast<ReadinessStage>(8);
    CHECK(!encode_session_readiness(bad_stage_msg));

    const auto trunc = decode_session_readiness(
        std::span<const std::uint8_t>(valid_sr_bytes).first(17));
    CHECK(!trunc);
    CHECK_EQ(static_cast<int>(trunc.error().code),
             static_cast<int>(ErrorCode::InvalidControlPayload));

    auto over = valid_sr_bytes;
    over.push_back(0);
    const auto over_res = decode_session_readiness(over);
    CHECK(!over_res);
    CHECK_EQ(static_cast<int>(over_res.error().code),
             static_cast<int>(ErrorCode::InvalidControlPayload));

    auto bad_ver = valid_sr_bytes;
    bad_ver[0] = 9;
    const auto bad_ver_res = decode_session_readiness(bad_ver);
    CHECK(!bad_ver_res);
    CHECK_EQ(static_cast<int>(bad_ver_res.error().code),
             static_cast<int>(ErrorCode::InvalidControlPayload));

    auto bad_mode = valid_sr_bytes;
    bad_mode[1] = 0;
    const auto bad_mode0 = decode_session_readiness(bad_mode);
    CHECK(!bad_mode0);
    CHECK_EQ(static_cast<int>(bad_mode0.error().code),
             static_cast<int>(ErrorCode::InvalidControlPayload));
    bad_mode[1] = 6;
    const auto bad_mode6 = decode_session_readiness(bad_mode);
    CHECK(!bad_mode6);
    CHECK_EQ(static_cast<int>(bad_mode6.error().code),
             static_cast<int>(ErrorCode::InvalidControlPayload));

    auto bad_stage = valid_sr_bytes;
    bad_stage[2] = 8;
    const auto bad_stage_res = decode_session_readiness(bad_stage);
    CHECK(!bad_stage_res);
    CHECK_EQ(static_cast<int>(bad_stage_res.error().code),
             static_cast<int>(ErrorCode::InvalidControlPayload));
  }

  // InputShareControl (0x1F): all actions + name + control envelope round-trip.
  CHECK_EQ(kInputShareControlHeaderSize, 13U);
  CHECK_EQ(kMaxInputShareHostIdentityHashBytes, 64U);
  const std::array<std::pair<InputShareAction, std::string_view>, 11> actions{{
      {InputShareAction::CapabilityProbe, "capability_probe"},
      {InputShareAction::RequestConsent, "request_consent"},
      {InputShareAction::ConsentGrantOnce, "consent_grant_once"},
      {InputShareAction::ConsentGrantAlways, "consent_grant_always"},
      {InputShareAction::ConsentDeny, "consent_deny"},
      {InputShareAction::Revoke, "revoke"},
      {InputShareAction::FocusEnter, "focus_enter"},
      {InputShareAction::FocusLeave, "focus_leave"},
      {InputShareAction::EmergencyStop, "emergency_stop"},
      {InputShareAction::Heartbeat, "heartbeat"},
      {InputShareAction::StatusSync, "status_sync"},
  }};
  const std::string max_hash(64, 'a');
  for (const auto& [action, name] : actions) {
    CHECK_EQ(input_share_action_name(action), name);
    const InputShareControlMessage msg{
        kInputShareControlEncodingVersion,
        action,
        static_cast<std::uint8_t>(kInputShareFlagAck |
                                  kInputShareFlagRequireActiveUsbHid |
                                  kInputShareFlagEdgeCrossingAllowed),
        42U,
        3000U,
        0x0042U,
        (action == InputShareAction::EmergencyStop)
            ? std::string{}
            : ((action == InputShareAction::StatusSync)
                   ? max_hash
                   : std::string("sha256:0123456789abcdef_ABCDEF-01")),
    };
    const auto enc = encode_input_share_control(msg);
    CHECK(enc);
    CHECK_EQ(enc.value().size(),
             kInputShareControlHeaderSize + 1U + msg.host_identity_hash.size());
    const auto dec = decode_input_share_control(enc.value());
    CHECK(dec);
    CHECK(dec.value() == msg);

    ControlMessage ctrl{};
    ctrl.opcode = ControlOpcode::InputShareControl;
    ctrl.config_id = 11;
    ctrl.body = enc.value();
    const auto wire = encode_control_payload(ctrl);
    CHECK(wire);
    const auto ctrl_back = decode_control_payload(wire.value());
    CHECK(ctrl_back);
    CHECK(ctrl_back.value().opcode == ControlOpcode::InputShareControl);
    const auto decoded_body = decode_input_share_control(ctrl_back.value().body);
    CHECK(decoded_body);
    CHECK(decoded_body.value() == msg);
  }
  CHECK_EQ(input_share_action_name(static_cast<InputShareAction>(0)),
           std::string_view("unknown"));

  // InputShareControl rejections: wrong version, unknown action, truncated,
  // trailing bytes, >64-byte hash, and non-ASCII/PII characters.
  {
    InputShareControlMessage bad_ver_msg{};
    bad_ver_msg.version = 2;
    CHECK(!encode_input_share_control(bad_ver_msg));
    InputShareControlMessage bad_act_msg{};
    bad_act_msg.action = static_cast<InputShareAction>(0);
    CHECK(!encode_input_share_control(bad_act_msg));
    bad_act_msg.action = static_cast<InputShareAction>(12);
    CHECK(!encode_input_share_control(bad_act_msg));
    InputShareControlMessage long_hash_msg{};
    long_hash_msg.host_identity_hash.assign(65, 'f');
    CHECK(!encode_input_share_control(long_hash_msg));
    InputShareControlMessage pii_hash_msg{};
    pii_hash_msg.host_identity_hash = "Alice MacBook";
    CHECK(!encode_input_share_control(pii_hash_msg));

    const InputShareControlMessage valid_isc{
        kInputShareControlEncodingVersion,
        InputShareAction::RequestConsent,
        kInputShareFlagRequireActiveUsbHid,
        1U,
        1500U,
        0U,
        "deadbeef0123",
    };
    const auto valid_isc_bytes = encode_input_share_control(valid_isc).value();
    CHECK(!decode_input_share_control(
        std::span<const std::uint8_t>(valid_isc_bytes).first(13)));
    auto trunc_hash = valid_isc_bytes;
    trunc_hash.pop_back();
    CHECK(!decode_input_share_control(trunc_hash));
    auto trailing = valid_isc_bytes;
    trailing.push_back(0x00);
    CHECK(!decode_input_share_control(trailing));
    auto bad_ver = valid_isc_bytes;
    bad_ver[0] = 2;
    CHECK(!decode_input_share_control(bad_ver));
    auto bad_act = valid_isc_bytes;
    bad_act[1] = 12;
    CHECK(!decode_input_share_control(bad_act));
    std::vector<std::uint8_t> wire_65 = valid_isc_bytes;
    wire_65.resize(kInputShareControlHeaderSize + 1U);
    wire_65[kInputShareControlHeaderSize] = 65;
    wire_65.resize(kInputShareControlHeaderSize + 1U + 65U, 'a');
    CHECK(!decode_input_share_control(wire_65));
    auto bad_ascii = valid_isc_bytes;
    bad_ascii.back() = ' ';
    CHECK(!decode_input_share_control(bad_ascii));
  }
}

}  // namespace

int main() {
  const std::vector<deskmate::test::TestCase> tests{
      {"input multitouch flags round trip", test_input_multitouch_flags_round_trip},
      {"set work mode and release all round trip", test_set_work_mode_and_release_all_round_trip},
      {"touch bar protocol messages round trip and validation",
       test_touch_bar_protocol_messages_round_trip_and_validation},
      {"stream quality protocol round trip and validation",
       test_stream_quality_protocol_round_trip_and_validation},
      {"pen input and tablet target info round trip and validation",
       test_pen_input_and_tablet_target_info_round_trip_and_validation},
      {"clipboard sync codec utf8 and reassembler",
       test_clipboard_sync_codec_utf8_and_reassembler},
      {"canvas native touch color profile mic control and uplink audio",
       test_canvas_native_touch_color_profile_mic_control_and_uplink_audio},
      {"hdr10 capability dynamic range mode and sanitize",
       test_hdr10_capability_dynamic_range_mode_and_sanitize},
      {"text input codec and validation",
       test_text_input_codec_and_validation},
      {"session readiness and input share protocol extensions",
       test_session_readiness_and_input_share_protocol_extensions},
  };
  return deskmate::test::run_test_suite(tests,
                                        "All protocol extension tests passed");
}
