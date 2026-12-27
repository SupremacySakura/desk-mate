#include "session_test_support.hpp"

namespace {
using namespace deskmate::test_session;

void test_mirror_display_work_mode_rejection_and_proportional_reconfigure() {
  using deskmate::protocol::WorkMode;

  HostSessionConfig host_cfg = default_host_config();
  host_cfg.accept_device_resolution = true;
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapMirrorDisplay |
      deskmate::protocol::kInputCapStreamQuality;
  SessionPair pair(host_cfg, default_device_config());
  drive_to_streaming_with_first_idr(pair);

  // Headless host rejects MirrorDisplay cleanly without terminating.
  pair.host.set_mirror_available(false);
  CHECK_EQ(static_cast<int>(pair.device.request_work_mode(WorkMode::MirrorDisplay)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK(pair.host.work_mode() == WorkMode::ExtendedDisplay);
  CHECK(pair.device.work_mode() == WorkMode::ExtendedDisplay);
  CHECK(pair.device.last_work_mode_rejected());
  CHECK_EQ(pair.device.work_mode_rejection_count(), 1U);
  CHECK_EQ(static_cast<int>(pair.host.set_work_mode(WorkMode::MirrorDisplay)),
           static_cast<int>(SessionCommandStatus::DisplayUnavailable));

  // Enable mirror availability and switch to MirrorDisplay.
  pair.host.set_mirror_available(true);
  CHECK_EQ(static_cast<int>(pair.device.request_work_mode(WorkMode::MirrorDisplay)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(pair.host.work_mode() == WorkMode::MirrorDisplay);
  CHECK(pair.device.work_mode() == WorkMode::MirrorDisplay);
  CHECK(!pair.device.last_work_mode_rejected());
  CHECK(pair.host.capture_encoding_intent());

  // Reconfigure to a proportional 16:9 mirror size (1600x900) inside 1920x1200.
  const StreamProfile mirror_profile{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1600, 900, 60}};
  drive_to_reconfiguration_pending_idr(pair, mirror_profile, 2, 0x55AA0001);
  // Before the first IDR is confirmed, active_video_stream() must already expose
  // the newly committed mirror target resolution so Host encoders match the
  // Device decoder immediately.
  CHECK(pair.host.active_video_stream().has_value());
  CHECK_EQ(pair.host.active_video_stream()->profile.resolution,
           (DisplayResolution{1600, 900, 60}));
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x65}, 9000, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.host.negotiated_stream()->profile.resolution,
           (DisplayResolution{1600, 900, 60}));
  CHECK_EQ(pair.device.negotiated_stream()->profile.resolution,
           (DisplayResolution{1600, 900, 60}));
  CHECK((pair.device.host_capabilities().input_capabilities &
         (deskmate::protocol::kInputCapMirrorDisplay |
          deskmate::protocol::kInputCapStreamQuality)) ==
        (deskmate::protocol::kInputCapMirrorDisplay |
         deskmate::protocol::kInputCapStreamQuality));

  // Host-initiated switch back to ExtendedDisplay syncs Device cleanly.
  CHECK_EQ(static_cast<int>(pair.host.set_work_mode(WorkMode::ExtendedDisplay)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 6; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  CHECK(pair.host.work_mode() == WorkMode::ExtendedDisplay);
  CHECK(pair.device.work_mode() == WorkMode::ExtendedDisplay);
}

void test_stream_quality_hot_update_over_session() {
  using deskmate::protocol::StreamChromaHint;
  using deskmate::protocol::StreamQualityMessage;
  using deskmate::protocol::StreamQualityPreset;

  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  CHECK_EQ(pair.host.stream_quality_revision(), 0U);

  StreamQualityMessage req{};
  req.preset = StreamQualityPreset::TextSharp;
  req.chroma_hint = StreamChromaHint::Auto420;
  req.max_bitrate_mbps = 60;
  CHECK_EQ(static_cast<int>(pair.device.request_stream_quality(req)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(pair.host.stream_quality_revision(), 1U);
  CHECK(pair.host.stream_quality().preset == StreamQualityPreset::TextSharp);
  CHECK_EQ(pair.host.stream_quality().max_bitrate_mbps, 60U);
  CHECK(pair.device.stream_quality().preset == StreamQualityPreset::TextSharp);
  CHECK_EQ(pair.device.stream_quality().max_bitrate_mbps, 60U);
}

void test_drawing_tablet_mode_pen_input_and_target_info_over_session() {
  using deskmate::protocol::PenInputEvent;
  using deskmate::protocol::PenPhase;
  using deskmate::protocol::TabletTargetInfoMessage;
  using deskmate::protocol::WorkMode;

  HostSessionConfig host_cfg = default_host_config();
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapHidKeyboard |
      deskmate::protocol::kInputCapStylusPen;
  SessionPair pair(host_cfg, default_device_config());
  drive_to_streaming_with_first_idr(pair);
  CHECK((pair.device.host_capabilities().input_capabilities &
         deskmate::protocol::kInputCapStylusPen) != 0);

  // Headless host rejects DrawingTablet cleanly.
  pair.host.set_mirror_available(false);
  CHECK_EQ(static_cast<int>(pair.device.request_work_mode(WorkMode::DrawingTablet)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(!pair.host.is_terminal());
  CHECK(pair.host.work_mode() == deskmate::protocol::WorkMode::ExtendedDisplay);
  CHECK(pair.device.work_mode() == deskmate::protocol::WorkMode::ExtendedDisplay);
  CHECK(pair.device.last_work_mode_rejected());

  // Enable physical monitor and switch to DrawingTablet.
  pair.host.set_mirror_available(true);
  CHECK_EQ(static_cast<int>(pair.device.request_work_mode(WorkMode::DrawingTablet)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(pair.host.work_mode() == WorkMode::DrawingTablet);
  CHECK(pair.device.work_mode() == WorkMode::DrawingTablet);
  CHECK(!pair.host.capture_encoding_intent());
  CHECK(pair.host.input_injection_intent());
  CHECK_EQ(static_cast<int>(pair.host.send_video_frame(
               std::vector<std::uint8_t>{0x01, 0x02}, 1000ULL, false)),
           static_cast<int>(VideoSendStatus::Paused));

  // Host sends TabletTargetInfo to Device.
  const TabletTargetInfoMessage target{0, 2560, 1440};
  CHECK_EQ(static_cast<int>(pair.host.send_tablet_target_info(target)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 6; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  CHECK(pair.device.tablet_target_info().has_value());
  CHECK(*pair.device.tablet_target_info() == target);
  CHECK_EQ(pair.device.tablet_target_info_revision(), 1U);

  // Device sends PenInputEvent + ExpressKey HID InputEvent.
  PenInputEvent pen{};
  pen.phase = PenPhase::Down;
  pen.flags = static_cast<std::uint16_t>(
      deskmate::protocol::kPenFlagInRange | deskmate::protocol::kPenFlagTipDown |
      deskmate::protocol::kPenFlagDrawingTabletSurface);
  pen.x = 0.5F;
  pen.y = 0.25F;
  pen.pressure = 0.72F;
  pen.tilt_x = 12.0F;
  pen.tilt_y = -18.5F;
  pen.timestamp_us = 12345678ULL;
  CHECK_EQ(static_cast<int>(pair.device.send_pen_input(pen)),
           static_cast<int>(SessionCommandStatus::Ok));

  InputEvent key{};
  key.kind = InputKind::Key;
  key.flags = deskmate::protocol::kKeyFlagDown;
  key.keycode = 0x1D;  // HID Z
  key.timestamp_us = 12345999ULL;
  CHECK_EQ(static_cast<int>(pair.device.send_input(key)),
           static_cast<int>(SessionCommandStatus::Ok));

  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  const auto pens = pair.host.take_pen_input_events();
  CHECK_EQ(pens.size(), 1U);
  CHECK(pens[0] == pen);
  const auto inputs = pair.host.take_input_events();
  CHECK_EQ(inputs.size(), 1U);
  CHECK_EQ(inputs[0].keycode, 0x1DU);

  // Switching back to ExtendedDisplay restores capture intent and requires IDR.
  CHECK_EQ(static_cast<int>(pair.device.request_work_mode(WorkMode::ExtendedDisplay)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(pair.host.work_mode() == WorkMode::ExtendedDisplay);
  CHECK(pair.host.capture_encoding_intent());
  CHECK(pair.host.pending_idr_request().has_value());
}

void test_unknown_work_mode_rejects_without_terminating_and_bad_len_fails() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  // Unnegotiated WorkMode::InputShare (5) is rejected gracefully without terminating.
  CHECK(!pair.host.input_share_available());
  CHECK(!pair.host.input_share_negotiated());
  CHECK(pair.host.set_work_mode(deskmate::protocol::WorkMode::InputShare) ==
        SessionCommandStatus::InvalidState);
  CHECK(pair.device.request_work_mode(deskmate::protocol::WorkMode::InputShare) ==
        SessionCommandStatus::InvalidState);
  ControlMessage unnegotiated_mode_ctrl{};
  unnegotiated_mode_ctrl.opcode = ControlOpcode::SetWorkMode;
  unnegotiated_mode_ctrl.config_id = pair.host.negotiated_stream()->config_id;
  unnegotiated_mode_ctrl.body = {5, 0};
  const auto unneg_wire =
      deskmate::protocol::encode_control_payload(unnegotiated_mode_ctrl);
  CHECK(unneg_wire);
  append_packet(pair.device_to_host, 0x88888888, 0, 100,
                deskmate::protocol::MessageType::Control, unneg_wire.value());
  for (int i = 0; i < 4; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  CHECK(!pair.host.is_terminal());
  CHECK(pair.host.work_mode() == deskmate::protocol::WorkMode::ExtendedDisplay);
  CHECK(pair.device.work_mode() == deskmate::protocol::WorkMode::ExtendedDisplay);
  CHECK(pair.device.last_work_mode_rejected());

  // Send a 2-byte SET_WORK_MODE with an unknown future mode (6).
  ControlMessage unknown_mode_ctrl{};
  unknown_mode_ctrl.opcode = ControlOpcode::SetWorkMode;
  unknown_mode_ctrl.config_id = pair.host.negotiated_stream()->config_id;
  unknown_mode_ctrl.body = {6, 0};
  const auto wire = deskmate::protocol::encode_control_payload(unknown_mode_ctrl);
  CHECK(wire);
  append_packet(pair.device_to_host, 0x88888888, 0, 101,
                deskmate::protocol::MessageType::Control, wire.value());
  for (int i = 0; i < 4; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  CHECK(!pair.host.is_terminal());
  CHECK(pair.host.work_mode() == deskmate::protocol::WorkMode::ExtendedDisplay);
  CHECK(pair.device.work_mode() == deskmate::protocol::WorkMode::ExtendedDisplay);
  CHECK(pair.device.last_work_mode_rejected());

  // A truncated 1-byte SET_WORK_MODE body still fails with MalformedControlMessage.
  ControlMessage malformed_ctrl = unknown_mode_ctrl;
  malformed_ctrl.body = {6};
  const auto bad_wire = deskmate::protocol::encode_control_payload(malformed_ctrl);
  CHECK(bad_wire);
  append_packet(pair.device_to_host, 0x88888888, 0, 102,
                deskmate::protocol::MessageType::Control, bad_wire.value());
  pair.host.pump();
  CHECK(pair.host.is_terminal());
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::MalformedControlMessage));
}

void test_coalesced_outbound_flush_preserves_three_or_more_small_packets() {
  using deskmate::protocol::PenInputEvent;
  using deskmate::protocol::PenPhase;

  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  const std::vector<PenPhase> phases = {
      PenPhase::HoverEnter, PenPhase::Down, PenPhase::Move,
      PenPhase::Up,         PenPhase::HoverExit,
  };
  for (std::size_t i = 0; i < phases.size(); ++i) {
    PenInputEvent pen{};
    pen.phase = phases[i];
    pen.flags = deskmate::protocol::kPenFlagInRange;
    if (phases[i] == PenPhase::Down || phases[i] == PenPhase::Move) {
      pen.flags |= deskmate::protocol::kPenFlagTipDown;
      pen.pressure = 0.5F + 0.1F * static_cast<float>(i);
    }
    pen.x = 0.1F * static_cast<float>(i + 1);
    pen.y = 0.2F * static_cast<float>(i + 1);
    pen.timestamp_us = 1000ULL + i;
    CHECK_EQ(static_cast<int>(pair.device.send_pen_input(pen)),
             static_cast<int>(SessionCommandStatus::Ok));
  }

  InputEvent key{};
  key.kind = InputKind::Key;
  key.flags = deskmate::protocol::kKeyFlagDown;
  key.keycode = 0x1DU;
  key.timestamp_us = 2000ULL;
  CHECK_EQ(static_cast<int>(pair.device.send_input(key)),
           static_cast<int>(SessionCommandStatus::Ok));

  // Flush all 6 queued outbound packets in a single pump before pumping host.
  pair.device.pump();
  pair.host.pump();

  const auto pens = pair.host.take_pen_input_events();
  CHECK_EQ(pens.size(), phases.size());
  for (std::size_t i = 0; i < phases.size() && i < pens.size(); ++i) {
    CHECK_EQ(static_cast<int>(pens[i].phase), static_cast<int>(phases[i]));
  }
  const auto inputs = pair.host.take_input_events();
  CHECK_EQ(inputs.size(), 1U);
  CHECK_EQ(inputs[0].keycode, 0x1DU);
}

void test_buffered_peer_heartbeat_survives_eight_second_pump_stall() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  // Device emits its periodic heartbeat after 1s into the receive buffer while
  // the host is stalled (e.g., synchronous capture/VDD setup).
  pair.clock.advance_ns(deskmate::protocol::kHeartbeatIntervalNs);
  pair.device.pump();

  // Host resumes pumping 8s later (> 3s kPeerSilenceTimeoutNs).
  pair.clock.advance_ns(7'000'000'000ULL);
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(!pair.host.failure().has_value());

  // Device also consumes the heartbeat host just flushed and stays Streaming.
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(!pair.device.failure().has_value());

  // Host consumes device's t=8s heartbeat, then 3s silence with no further
  // device messages still triggers HeartbeatTimeout cleanly.
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  pair.clock.advance_ns(deskmate::protocol::kPeerSilenceTimeoutNs);
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::HeartbeatTimeout));
}

void test_eight_second_stall_without_peer_messages_fails_with_heartbeat_timeout() {
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_streaming_with_first_idr(pair);
    pair.clock.advance_ns(8'000'000'000ULL);
    pair.host.pump();
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Failed));
    CHECK_EQ(static_cast<int>(*pair.host.failure()),
             static_cast<int>(SessionFailure::HeartbeatTimeout));
  }
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_streaming_with_first_idr(pair);
    pair.clock.advance_ns(8'000'000'000ULL);
    pair.device.pump();
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::Failed));
    CHECK_EQ(static_cast<int>(*pair.device.failure()),
             static_cast<int>(SessionFailure::HeartbeatTimeout));
  }
}

void test_buffered_handshake_reply_survives_stage_deadline_stall() {
  SessionPair pair(default_host_config(), default_device_config());
  pair.start();
  pair.device.pump();  // Device queues ClientHello into device_to_host.

  // Host stalls past the 2s stage_timeout_ns before pumping.
  pair.clock.advance_ns(default_host_config().limits.stage_timeout_ns + 1);
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::AwaitingReady));
  CHECK(!pair.host.failure().has_value());
}

void test_clipboard_sync_negotiation_bidirectional_and_ack() {
  using deskmate::protocol::ClipboardSendStatus;

  HostSessionConfig host_cfg = default_host_config();
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapHidKeyboard |
      deskmate::protocol::kInputCapClipboardSync;
  DeviceSessionConfig dev_cfg = default_device_config();
  dev_cfg.supports_clipboard_sync = true;

  SessionPair pair(host_cfg, dev_cfg);
  drive_to_streaming_with_first_idr(pair);

  CHECK(pair.host.peer_supports_clipboard_sync());
  CHECK(pair.host.clipboard_sync_negotiated());
  CHECK(pair.device.peer_supports_clipboard_sync());
  CHECK(pair.device.clipboard_sync_negotiated());

  // Local validation limits on active negotiated session.
  CHECK_EQ(static_cast<int>(pair.host.send_clipboard_text("")),
           static_cast<int>(ClipboardSendStatus::EmptyPayload));
  CHECK_EQ(static_cast<int>(pair.host.send_clipboard_text(
               std::string(deskmate::protocol::kClipboardMaxUtf8Bytes + 1U, 'a'))),
           static_cast<int>(ClipboardSendStatus::TooLarge));
  CHECK_EQ(static_cast<int>(pair.host.send_clipboard_text("bad\xED\xA0\x80")),
           static_cast<int>(ClipboardSendStatus::InvalidUtf8));

  // Host -> Device multi-chunk (~64 KiB Chinese + Emoji) text sync + ACK.
  std::string big_text;
  while (big_text.size() + 8U <= deskmate::protocol::kClipboardMaxUtf8Bytes) {
    big_text += "中";
  }
  big_text += "🚀";
  while (big_text.size() < deskmate::protocol::kClipboardMaxUtf8Bytes) {
    big_text.push_back('!');
  }
  CHECK_EQ(static_cast<int>(pair.host.send_clipboard_text(big_text)),
           static_cast<int>(ClipboardSendStatus::Sent));

  for (int i = 0; i < 30; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  const auto dev_received = pair.device.take_clipboard_texts();
  CHECK_EQ(dev_received.size(), 1U);
  CHECK_EQ(dev_received[0].transfer_id, 1U);
  CHECK_EQ(dev_received[0].content_hash32,
           deskmate::protocol::fnv1a_32(big_text));
  CHECK_EQ(dev_received[0].text, big_text);

  // ACK must have reached Host without triggering text delivery or ACK loop.
  CHECK(pair.host.take_clipboard_texts().empty());
  const auto dev_controls = decode_controls(pair.device_to_host);
  bool saw_ack = false;
  for (const auto& ctrl : dev_controls) {
    if (ctrl.opcode == ControlOpcode::ClipboardSync) {
      const auto chunk = deskmate::protocol::decode_clipboard_sync_chunk(ctrl.body);
      CHECK(chunk);
      CHECK((chunk.value().flags & deskmate::protocol::kClipboardFlagAck) != 0);
      CHECK(chunk.value().utf8_chunk.empty());
      CHECK_EQ(chunk.value().transfer_id, 1U);
      CHECK_EQ(chunk.value().content_hash32,
               deskmate::protocol::fnv1a_32(big_text));
      saw_ack = true;
    }
  }
  CHECK(saw_ack);

  // Device -> Host text sync + ACK.
  const std::string reply_text = "回复剪贴板内容 🎉";
  CHECK_EQ(static_cast<int>(pair.device.send_clipboard_text(reply_text)),
           static_cast<int>(ClipboardSendStatus::Sent));
  for (int i = 0; i < 8; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  const auto host_received = pair.host.take_clipboard_texts();
  CHECK_EQ(host_received.size(), 1U);
  CHECK_EQ(host_received[0].transfer_id, 1U);
  CHECK_EQ(host_received[0].content_hash32,
           deskmate::protocol::fnv1a_32(reply_text));
  CHECK_EQ(host_received[0].text, reply_text);
  CHECK(pair.device.take_clipboard_texts().empty());
}

void test_clipboard_sync_silent_downgrade_for_legacy_peers() {
  using deskmate::protocol::ClipboardSendStatus;

  // Case 1: Legacy client (supports_clipboard_sync = false).
  {
    HostSessionConfig host_cfg = default_host_config();
    host_cfg.host_capabilities.input_capabilities =
        deskmate::protocol::kInputCapClipboardSync;
    DeviceSessionConfig dev_cfg = default_device_config();
    dev_cfg.supports_clipboard_sync = false;

    SessionPair pair(host_cfg, dev_cfg);
    drive_to_streaming_with_first_idr(pair);

    CHECK(!pair.host.peer_supports_clipboard_sync());
    CHECK(!pair.host.clipboard_sync_negotiated());
    CHECK(!pair.device.clipboard_sync_negotiated());

    const std::size_t host_bytes_before = pair.host_to_device.bytes().size();
    const std::size_t dev_bytes_before = pair.device_to_host.bytes().size();
    CHECK_EQ(static_cast<int>(pair.host.send_clipboard_text("skip-me")),
             static_cast<int>(ClipboardSendStatus::NotNegotiated));
    CHECK_EQ(static_cast<int>(pair.device.send_clipboard_text("skip-me")),
             static_cast<int>(ClipboardSendStatus::NotNegotiated));
    pair.host.pump();
    pair.device.pump();
    CHECK(!pair.host.is_terminal());
    CHECK(!pair.device.is_terminal());
    CHECK_EQ(pair.host_to_device.bytes().size(), host_bytes_before);
    CHECK_EQ(pair.device_to_host.bytes().size(), dev_bytes_before);
  }

  // Case 2: Legacy host (kInputCapClipboardSync not set).
  {
    HostSessionConfig host_cfg = default_host_config();
    host_cfg.host_capabilities.input_capabilities =
        deskmate::protocol::kInputCapHidKeyboard;
    DeviceSessionConfig dev_cfg = default_device_config();
    dev_cfg.supports_clipboard_sync = true;

    SessionPair pair(host_cfg, dev_cfg);
    drive_to_streaming_with_first_idr(pair);

    CHECK(pair.host.peer_supports_clipboard_sync());
    CHECK(!pair.host.clipboard_sync_negotiated());
    CHECK(!pair.device.peer_supports_clipboard_sync());
    CHECK(!pair.device.clipboard_sync_negotiated());

    const std::size_t host_bytes_before = pair.host_to_device.bytes().size();
    const std::size_t dev_bytes_before = pair.device_to_host.bytes().size();
    CHECK_EQ(static_cast<int>(pair.host.send_clipboard_text("skip-me")),
             static_cast<int>(ClipboardSendStatus::NotNegotiated));
    CHECK_EQ(static_cast<int>(pair.device.send_clipboard_text("skip-me")),
             static_cast<int>(ClipboardSendStatus::NotNegotiated));
    pair.host.pump();
    pair.device.pump();
    CHECK(!pair.host.is_terminal());
    CHECK(!pair.device.is_terminal());
    CHECK_EQ(pair.host_to_device.bytes().size(), host_bytes_before);
    CHECK_EQ(pair.device_to_host.bytes().size(), dev_bytes_before);

    // Even if an unexpected 0x18 arrives on a non-negotiated session, it is
    // silently ignored without failing the session.
    const auto chunks = deskmate::protocol::split_clipboard_text("stray", 1);
    CHECK(chunks);
    const auto body = deskmate::protocol::encode_clipboard_sync_chunk(chunks.value()[0]);
    CHECK(body);
    ControlMessage stray{};
    stray.opcode = ControlOpcode::ClipboardSync;
    stray.config_id = pair.host.negotiated_stream()->config_id;
    stray.body = body.value();
    const auto wire = deskmate::protocol::encode_control_payload(stray);
    CHECK(wire);
    append_packet(pair.device_to_host, 0x88888888, 0, 100,
                  deskmate::protocol::MessageType::Control, wire.value());
    pair.host.pump();
    CHECK(!pair.host.is_terminal());
    CHECK(pair.host.take_clipboard_texts().empty());
  }
}

void test_device_clipboard_does_not_block_input_or_request_idr() {
  using deskmate::protocol::ClipboardSendStatus;

  HostSessionConfig host_cfg = default_host_config();
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapClipboardSync;
  DeviceSessionConfig dev_cfg = default_device_config();
  dev_cfg.supports_clipboard_sync = true;

  SessionPair pair(host_cfg, dev_cfg);
  drive_to_streaming_with_first_idr(pair);

  // Queue a 3-chunk clipboard payload on Device, then queue Input and RequestIdr.
  const std::string three_chunks(
      deskmate::protocol::kClipboardMaxChunkBytes * 2U + 100U, 'K');
  CHECK_EQ(static_cast<int>(pair.device.send_clipboard_text(three_chunks)),
           static_cast<int>(ClipboardSendStatus::Sent));

  InputEvent ev{};
  ev.kind = InputKind::TouchDown;
  ev.pointer_id = 1;
  ev.x = 0.5F;
  ev.y = 0.5F;
  CHECK_EQ(static_cast<int>(pair.device.send_input(ev)),
           static_cast<int>(SessionCommandStatus::Ok));
  CHECK_EQ(static_cast<int>(pair.device.request_idr()),
           static_cast<int>(SessionCommandStatus::Ok));

  const std::size_t offset_before = pair.device_to_host.bytes().size();
  pair.device.pump();

  // Inspect the packets written to device_to_host during this pump:
  // Input and RequestIdr (primary outbound_) MUST appear before any ClipboardSync!
  std::vector<std::pair<deskmate::protocol::MessageType, std::optional<ControlOpcode>>>
      emitted;
  std::size_t offset = offset_before;
  while (offset + deskmate::protocol::kWireHeaderSize <=
         pair.device_to_host.bytes().size()) {
    const auto hdr = deskmate::protocol::decode_header(
        std::span<const std::uint8_t>(pair.device_to_host.bytes()).subspan(offset));
    CHECK(hdr);
    offset += deskmate::protocol::kWireHeaderSize;
    const auto payload = std::span<const std::uint8_t>(pair.device_to_host.bytes())
                             .subspan(offset, hdr.value().payload_len);
    offset += hdr.value().payload_len;
    const auto msg_type = static_cast<deskmate::protocol::MessageType>(hdr.value().type);
    std::optional<ControlOpcode> opcode;
    if (msg_type == deskmate::protocol::MessageType::Control) {
      const auto ctrl = deskmate::protocol::decode_control_payload(payload);
      CHECK(ctrl);
      opcode = ctrl.value().opcode;
    }
    emitted.emplace_back(msg_type, opcode);
  }

  // Primary outbound (Input + RequestIdr) must precede any ClipboardSync,
  // and at most 1 ClipboardSync chunk is flushed per flush() call (up to 2
  // flush() calls in one pump()).
  CHECK(emitted.size() >= 3U);
  CHECK(emitted[0].first == deskmate::protocol::MessageType::Input);
  CHECK(emitted[1].first == deskmate::protocol::MessageType::Control);
  CHECK(emitted[1].second == ControlOpcode::RequestIdr);
  CHECK(emitted[2].first == deskmate::protocol::MessageType::Control);
  CHECK(emitted[2].second == ControlOpcode::ClipboardSync);

  // Pump Host and remaining chunks so everything settles cleanly.
  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK_EQ(pair.host.take_input_events().size(), 1U);
  CHECK(pair.host.pending_idr_request().has_value());
  const auto clips = pair.host.take_clipboard_texts();
  CHECK_EQ(clips.size(), 1U);
  CHECK_EQ(clips[0].text, three_chunks);
}

void test_v120_capability_advertisement_color_profile_and_mic_control_over_session() {
  using deskmate::protocol::ColorProfileMessage;
  using deskmate::protocol::ColorProfileMode;
  using deskmate::protocol::MicControlCommand;
  using deskmate::protocol::MicControlMessage;

  HostSessionConfig host_cfg = default_host_config();
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapHidKeyboard |
      deskmate::protocol::kInputCapCanvasNativeTouch |
      deskmate::protocol::kInputCapColorProfile |
      deskmate::protocol::kInputCapMicUplink;

  SessionPair pair(host_cfg, default_device_config());

  // Pre-streaming calls must fail cleanly with InvalidState.
  CHECK_EQ(static_cast<int>(pair.device.send_color_profile(ColorProfileMessage{})),
           static_cast<int>(SessionCommandStatus::InvalidState));
  CHECK_EQ(static_cast<int>(pair.host.send_mic_control(MicControlMessage{})),
           static_cast<int>(SessionCommandStatus::InvalidState));

  drive_to_streaming_with_first_idr(pair);

  const std::uint16_t expected_caps =
      deskmate::protocol::kInputCapHidKeyboard |
      deskmate::protocol::kInputCapCanvasNativeTouch |
      deskmate::protocol::kInputCapColorProfile |
      deskmate::protocol::kInputCapMicUplink;
  CHECK_EQ(pair.device.host_capabilities().input_capabilities & expected_caps,
           expected_caps);

  // Device -> Host SetColorProfile (DisplayP3) + forward-compat non-zero byte 3.
  ColorProfileMessage req{};
  req.flags = 0;
  req.color_mode = ColorProfileMode::DisplayP3;
  req.dynamic_range_mode =
      static_cast<deskmate::protocol::DynamicRangeMode>(0x09);
  CHECK_EQ(static_cast<int>(pair.device.send_color_profile(req)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 4; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(pair.host.color_profile_revision(), 1U);
  CHECK(pair.host.color_profile().color_mode == ColorProfileMode::DisplayP3);
  CHECK_EQ(static_cast<std::uint8_t>(pair.host.color_profile().dynamic_range_mode),
           0x09U);
  const auto host_cp_msgs = pair.host.take_color_profile_messages();
  CHECK_EQ(host_cp_msgs.size(), 1U);
  CHECK(host_cp_msgs[0] == req);
  CHECK(pair.host.take_color_profile_messages().empty());

  // Host -> Device SetColorProfile ACK with v1.21.0 fallback bit.
  ColorProfileMessage ack{};
  ack.flags = static_cast<std::uint8_t>(
      deskmate::protocol::kColorProfileFlagAck |
      deskmate::protocol::kColorProfileFlagFallback8Bit);
  ack.color_mode = ColorProfileMode::StandardSrgb;
  ack.dynamic_range_mode = deskmate::protocol::DynamicRangeMode::Hdr10Pq;
  CHECK_EQ(static_cast<int>(pair.host.send_color_profile(ack)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 4; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  CHECK_EQ(pair.device.color_profile_revision(), 1U);
  CHECK(pair.device.color_profile().color_mode == ColorProfileMode::StandardSrgb);
  CHECK_EQ(pair.device.color_profile().flags,
           deskmate::protocol::kColorProfileFlagFallback8Bit);
  CHECK(pair.device.color_profile().dynamic_range_mode ==
        deskmate::protocol::DynamicRangeMode::Hdr10Pq);
  const auto dev_cp_msgs = pair.device.take_color_profile_messages();
  CHECK_EQ(dev_cp_msgs.size(), 1U);
  CHECK(dev_cp_msgs[0] == ack);

  // Invalid SetColorProfile / MicControl arguments are rejected locally.
  ColorProfileMessage bad_cp{};
  bad_cp.color_mode = static_cast<ColorProfileMode>(99);
  CHECK_EQ(static_cast<int>(pair.device.send_color_profile(bad_cp)),
           static_cast<int>(SessionCommandStatus::InvalidArgument));
  MicControlMessage bad_mic{};
  bad_mic.channels = 4;
  CHECK_EQ(static_cast<int>(pair.host.send_mic_control(bad_mic)),
           static_cast<int>(SessionCommandStatus::InvalidArgument));

  // Host -> Device MicControl Start & Mute; Device -> Host StatusReport.
  const MicControlMessage start_mic{
      MicControlCommand::Start, deskmate::protocol::kMicControlFlagAecNsEnabled,
      1, 48000};
  CHECK_EQ(static_cast<int>(pair.host.send_mic_control(start_mic)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 4; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  const auto dev_mic_msgs = pair.device.take_mic_control_messages();
  CHECK_EQ(dev_mic_msgs.size(), 1U);
  CHECK(dev_mic_msgs[0] == start_mic);

  const MicControlMessage status_report{
      MicControlCommand::StatusReport,
      static_cast<std::uint8_t>(
          deskmate::protocol::kMicControlFlagAck |
          deskmate::protocol::kMicControlFlagPermissionDenied),
      1, 48000};
  CHECK_EQ(static_cast<int>(pair.device.send_mic_control(status_report)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 4; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  const auto host_mic_msgs = pair.host.take_mic_control_messages();
  CHECK_EQ(host_mic_msgs.size(), 1U);
  CHECK(host_mic_msgs[0] == status_report);
}

void test_device_to_host_uplink_mic_audio_end_to_end_and_isolation() {
  using deskmate::protocol::AudioCodec;
  using deskmate::protocol::AudioFrame;
  using deskmate::protocol::AudioSendStatus;

  HostSessionConfig host_cfg = default_host_config();
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapMicUplink;
  SessionPair pair(host_cfg, default_device_config());

  AudioFrame mic_frame{};
  mic_frame.codec = AudioCodec::PcmS16Le;
  mic_frame.channels = 1;
  mic_frame.flags = 0;  // DeviceSession must set kAudioFlagUplinkMic automatically.
  mic_frame.sample_rate_hz = 48000;
  mic_frame.data.assign(960, 0x3C);

  CHECK_EQ(static_cast<int>(pair.device.send_uplink_audio_frame(mic_frame, 1000ULL)),
           static_cast<int>(AudioSendStatus::NotStreaming));

  drive_to_streaming_with_first_idr(pair);

  // Empty and oversized (> kMaxNonVideoPayload) frames are rejected cleanly.
  AudioFrame empty_frame = mic_frame;
  empty_frame.data.clear();
  CHECK_EQ(static_cast<int>(pair.device.send_uplink_audio_frame(empty_frame, 1000ULL)),
           static_cast<int>(AudioSendStatus::EmptyPayload));

  AudioFrame huge_frame = mic_frame;
  huge_frame.data.assign(
      deskmate::protocol::kMaxNonVideoPayload -
          deskmate::protocol::kAudioPayloadHeaderSize + 2U,
      0x11);
  CHECK_EQ(static_cast<int>(pair.device.send_uplink_audio_frame(huge_frame, 1000ULL)),
           static_cast<int>(AudioSendStatus::InvalidArgument));

  // Host downlink send_audio_frame must reject uplink-flagged frames.
  AudioFrame bad_downlink = mic_frame;
  bad_downlink.flags = deskmate::protocol::kAudioFlagUplinkMic;
  CHECK_EQ(static_cast<int>(pair.host.send_audio_frame(bad_downlink, 1000ULL)),
           static_cast<int>(AudioSendStatus::InvalidArgument));

  // Full-duplex: simultaneous Host -> Device downlink and Device -> Host uplink.
  AudioFrame downlink_frame{};
  downlink_frame.codec = AudioCodec::PcmS16Le;
  downlink_frame.channels = 2;
  downlink_frame.flags = 0;
  downlink_frame.sample_rate_hz = 48000;
  downlink_frame.data.assign(1920, 0x7E);
  CHECK_EQ(static_cast<int>(pair.host.send_audio_frame(downlink_frame, 5555ULL)),
           static_cast<int>(AudioSendStatus::Sent));
  CHECK_EQ(static_cast<int>(pair.device.send_uplink_audio_frame(mic_frame, 7777ULL)),
           static_cast<int>(AudioSendStatus::Sent));

  for (int i = 0; i < 4; ++i) {
    pair.host.pump();
    pair.device.pump();
  }

  const auto downlink_rx = pair.device.take_audio_frames();
  CHECK_EQ(downlink_rx.size(), 1U);
  CHECK_EQ(downlink_rx[0].header.video_stream_id, 0U);
  CHECK_EQ(downlink_rx[0].header.timestamp_us, 5555ULL);
  CHECK_EQ(downlink_rx[0].frame.flags, 0U);
  CHECK_EQ(downlink_rx[0].frame.data, downlink_frame.data);

  const auto uplink_rx = pair.host.take_uplink_audio_frames();
  CHECK_EQ(uplink_rx.size(), 1U);
  CHECK_EQ(uplink_rx[0].header.video_stream_id, 0U);
  CHECK_EQ(uplink_rx[0].header.timestamp_us, 7777ULL);
  CHECK_EQ(uplink_rx[0].frame.flags, deskmate::protocol::kAudioFlagUplinkMic);
  CHECK_EQ(uplink_rx[0].frame.channels, 1U);
  CHECK_EQ(uplink_rx[0].frame.sample_rate_hz, 48000U);
  CHECK_EQ(uplink_rx[0].frame.data, mic_frame.data);

  // Stray non-uplink audio packet sent to Host must be ignored.
  const auto stray_payload = deskmate::protocol::encode_audio_payload(downlink_frame);
  CHECK(stray_payload);
  append_packet(pair.device_to_host, 0x88888888, 0, 999,
                deskmate::protocol::MessageType::Audio, stray_payload.value());
  pair.host.pump();
  CHECK(!pair.host.is_terminal());
  CHECK(pair.host.take_uplink_audio_frames().empty());
}

void test_uplink_audio_bounded_queue_drops_oldest_and_outranks_clipboard() {
  using deskmate::protocol::AudioCodec;
  using deskmate::protocol::AudioFrame;
  using deskmate::protocol::AudioSendStatus;
  using deskmate::protocol::ClipboardSendStatus;

  HostSessionConfig host_cfg = default_host_config();
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapClipboardSync |
      deskmate::protocol::kInputCapMicUplink;
  DeviceSessionConfig dev_cfg = default_device_config();
  dev_cfg.supports_clipboard_sync = true;

  SessionPair pair(host_cfg, dev_cfg);
  drive_to_streaming_with_first_idr(pair);

  // 1. Outbound bounded queue drop-oldest when USB write blocks.
  pair.device_to_host.writes_until_block = 0;
  const std::size_t total_queued = deskmate::protocol::kMaxQueuedAudioFrames + 5U;
  for (std::size_t i = 0; i < total_queued; ++i) {
    AudioFrame f{};
    f.codec = AudioCodec::PcmS16Le;
    f.channels = 1;
    f.sample_rate_hz = 48000;
    f.data = {static_cast<std::uint8_t>(i), 0x00, 0x01, 0x02};
    CHECK_EQ(static_cast<int>(pair.device.send_uplink_audio_frame(f, 100ULL + i)),
             static_cast<int>(AudioSendStatus::Sent));
  }
  CHECK_EQ(pair.device.pending_uplink_audio_packets(),
           deskmate::protocol::kMaxQueuedAudioFrames);

  // Unblock and deliver to Host.
  pair.device_to_host.writes_until_block = std::numeric_limits<std::size_t>::max();
  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK_EQ(pair.device.pending_uplink_audio_packets(), 0U);
  auto rx = pair.host.take_uplink_audio_frames();
  CHECK_EQ(rx.size(), deskmate::protocol::kMaxQueuedAudioFrames);
  // Oldest 5 (indices 0..4) must have been dropped; first remaining is 5.
  for (std::size_t i = 0; i < rx.size(); ++i) {
    CHECK_EQ(rx[i].frame.data[0], static_cast<std::uint8_t>(i + 5U));
    CHECK_EQ(rx[i].header.timestamp_us, 100ULL + i + 5U);
  }

  // 2. Host inbound bounded queue also drops oldest when caller lags.
  const std::size_t host_overflow = deskmate::protocol::kMaxQueuedAudioFrames + 4U;
  for (std::size_t i = 0; i < host_overflow; ++i) {
    AudioFrame f{};
    f.codec = AudioCodec::PcmS16Le;
    f.channels = 1;
    f.sample_rate_hz = 48000;
    f.data = {static_cast<std::uint8_t>(50U + i), 0x00};
    CHECK_EQ(static_cast<int>(pair.device.send_uplink_audio_frame(f, 2000ULL + i)),
             static_cast<int>(AudioSendStatus::Sent));
    pair.device.pump();
  }
  pair.host.pump();
  rx = pair.host.take_uplink_audio_frames();
  CHECK_EQ(rx.size(), deskmate::protocol::kMaxQueuedAudioFrames);
  for (std::size_t i = 0; i < rx.size(); ++i) {
    CHECK_EQ(rx[i].frame.data[0], static_cast<std::uint8_t>(50U + 4U + i));
  }

  // 3. Priority order: Input/RequestIdr > Uplink Audio > ClipboardSync.
  const std::string clip_text(
      deskmate::protocol::kClipboardMaxChunkBytes * 2U + 50U, 'P');
  CHECK_EQ(static_cast<int>(pair.device.send_clipboard_text(clip_text)),
           static_cast<int>(ClipboardSendStatus::Sent));

  AudioFrame priority_audio{};
  priority_audio.codec = AudioCodec::PcmS16Le;
  priority_audio.channels = 1;
  priority_audio.sample_rate_hz = 48000;
  priority_audio.data.assign(16, 0xAA);
  CHECK_EQ(static_cast<int>(pair.device.send_uplink_audio_frame(priority_audio, 9001ULL)),
           static_cast<int>(AudioSendStatus::Sent));
  CHECK_EQ(static_cast<int>(pair.device.send_uplink_audio_frame(priority_audio, 9002ULL)),
           static_cast<int>(AudioSendStatus::Sent));

  InputEvent ev{};
  ev.kind = InputKind::TouchDown;
  ev.pointer_id = 1;
  ev.x = 0.5F;
  ev.y = 0.5F;
  CHECK_EQ(static_cast<int>(pair.device.send_input(ev)),
           static_cast<int>(SessionCommandStatus::Ok));
  CHECK_EQ(static_cast<int>(pair.device.request_idr()),
           static_cast<int>(SessionCommandStatus::Ok));

  const std::size_t offset_before = pair.device_to_host.bytes().size();
  pair.device.pump();

  std::vector<std::pair<deskmate::protocol::MessageType, std::optional<ControlOpcode>>>
      emitted;
  std::size_t offset = offset_before;
  while (offset + deskmate::protocol::kWireHeaderSize <=
         pair.device_to_host.bytes().size()) {
    const auto hdr = deskmate::protocol::decode_header(
        std::span<const std::uint8_t>(pair.device_to_host.bytes()).subspan(offset));
    CHECK(hdr);
    offset += deskmate::protocol::kWireHeaderSize;
    const auto payload = std::span<const std::uint8_t>(pair.device_to_host.bytes())
                             .subspan(offset, hdr.value().payload_len);
    offset += hdr.value().payload_len;
    const auto msg_type = static_cast<deskmate::protocol::MessageType>(hdr.value().type);
    std::optional<ControlOpcode> opcode;
    if (msg_type == deskmate::protocol::MessageType::Control) {
      const auto ctrl = deskmate::protocol::decode_control_payload(payload);
      CHECK(ctrl);
      opcode = ctrl.value().opcode;
    }
    emitted.emplace_back(msg_type, opcode);
  }

  CHECK(emitted.size() >= 5U);
  CHECK(emitted[0].first == deskmate::protocol::MessageType::Input);
  CHECK(emitted[1].first == deskmate::protocol::MessageType::Control);
  CHECK(emitted[1].second == ControlOpcode::RequestIdr);
  CHECK(emitted[2].first == deskmate::protocol::MessageType::Audio);
  CHECK(emitted[3].first == deskmate::protocol::MessageType::Audio);
  CHECK(emitted[4].first == deskmate::protocol::MessageType::Control);
  CHECK(emitted[4].second == ControlOpcode::ClipboardSync);
}

void test_uplink_audio_and_v120_controls_drain_on_disconnect_pause_and_reconnect() {
  using deskmate::protocol::AudioCodec;
  using deskmate::protocol::AudioFrame;
  using deskmate::protocol::AudioSendStatus;
  using deskmate::protocol::ColorProfileMessage;
  using deskmate::protocol::ColorProfileMode;
  using deskmate::protocol::MicControlCommand;
  using deskmate::protocol::MicControlMessage;

  auto populate_host_queues = [](SessionPair& pair) {
    AudioFrame f{};
    f.codec = AudioCodec::PcmS16Le;
    f.channels = 1;
    f.sample_rate_hz = 48000;
    f.data.assign(32, 0x42);
    CHECK_EQ(static_cast<int>(pair.device.send_uplink_audio_frame(f, 1234ULL)),
             static_cast<int>(AudioSendStatus::Sent));
    CHECK_EQ(static_cast<int>(pair.device.send_color_profile(
                 ColorProfileMessage{0, ColorProfileMode::DisplayP3,
                                     deskmate::protocol::DynamicRangeMode::Sdr8Bit})),
             static_cast<int>(SessionCommandStatus::Ok));
    CHECK_EQ(static_cast<int>(pair.device.send_mic_control(
                 MicControlMessage{MicControlCommand::Start, 0, 1, 48000})),
             static_cast<int>(SessionCommandStatus::Ok));
    pair.device.pump();
    pair.host.pump();
  };

  // Case 1: Host request_disconnect() drains uplink audio and control queues.
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_streaming_with_first_idr(pair);
    populate_host_queues(pair);
    pair.host.request_disconnect();
    CHECK(pair.host.take_uplink_audio_frames().empty());
    CHECK(pair.host.take_color_profile_messages().empty());
    CHECK(pair.host.take_mic_control_messages().empty());
  }

  // Case 2: Host pause() drains buffered uplink audio and returns Paused to Device.
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_streaming_with_first_idr(pair);
    populate_host_queues(pair);
    CHECK_EQ(static_cast<int>(pair.host.pause()),
             static_cast<int>(SessionCommandStatus::Ok));
    CHECK(pair.host.take_uplink_audio_frames().empty());
    for (int i = 0; i < 4; ++i) {
      pair.host.pump();
      pair.device.pump();
    }
    AudioFrame f{};
    f.codec = AudioCodec::PcmS16Le;
    f.channels = 1;
    f.sample_rate_hz = 48000;
    f.data.assign(32, 0x42);
    CHECK_EQ(static_cast<int>(pair.device.send_uplink_audio_frame(f, 5678ULL)),
             static_cast<int>(AudioSendStatus::Paused));
  }

  // Case 3: Device request_reconnect() drops queued outbound uplink audio and clears queues.
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_streaming_with_first_idr(pair);
    pair.device_to_host.writes_until_block = 0;
    AudioFrame f{};
    f.codec = AudioCodec::PcmS16Le;
    f.channels = 1;
    f.sample_rate_hz = 48000;
    f.data.assign(32, 0x42);
    CHECK_EQ(static_cast<int>(pair.device.send_uplink_audio_frame(f, 7777ULL)),
             static_cast<int>(AudioSendStatus::Sent));
    CHECK_EQ(pair.device.pending_uplink_audio_packets(), 1U);
    pair.device.request_reconnect();
    CHECK_EQ(pair.device.pending_uplink_audio_packets(), 0U);
    CHECK(pair.device.take_color_profile_messages().empty());
    CHECK(pair.device.take_mic_control_messages().empty());
  }

  // Case 4: Host stop() drains everything.
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_streaming_with_first_idr(pair);
    populate_host_queues(pair);
    pair.host.stop();
    CHECK(pair.host.take_uplink_audio_frames().empty());
    CHECK(pair.host.take_color_profile_messages().empty());
    CHECK(pair.host.take_mic_control_messages().empty());
  }
}

void test_v120_legacy_peer_downgrade_compatibility() {
  // Legacy Host: does not advertise v1.20 capability bits.
  {
    HostSessionConfig host_cfg = default_host_config();
    host_cfg.host_capabilities.input_capabilities =
        deskmate::protocol::kInputCapHidKeyboard;
    SessionPair pair(host_cfg, default_device_config());
    drive_to_streaming_with_first_idr(pair);

    const std::uint16_t caps = pair.device.host_capabilities().input_capabilities;
    CHECK_EQ(static_cast<unsigned>(
                 caps & (deskmate::protocol::kInputCapCanvasNativeTouch |
                         deskmate::protocol::kInputCapColorProfile |
                         deskmate::protocol::kInputCapMicUplink)),
             0U);

    // Unknown future control opcode (0x1B) or malformed 0x19/0x1A body must be
    // discarded cleanly without terminating the active session.
    ControlMessage unknown_ctrl{};
    unknown_ctrl.opcode = static_cast<ControlOpcode>(0x1B);
    unknown_ctrl.config_id = pair.host.negotiated_stream()->config_id;
    unknown_ctrl.body = {0x01, 0x02};
    std::vector<std::uint8_t> raw_ctrl(10 + unknown_ctrl.body.size(), 0);
    raw_ctrl[0] = 0x1BU;
    raw_ctrl[6] = static_cast<std::uint8_t>(unknown_ctrl.config_id & 0xFFU);
    raw_ctrl[10] = 0x01U;
    raw_ctrl[11] = 0x02U;
    append_packet(pair.device_to_host, 0x88888888, 0, 200,
                  deskmate::protocol::MessageType::Control, raw_ctrl);

    ControlMessage bad_cp{};
    bad_cp.opcode = ControlOpcode::SetColorProfile;
    bad_cp.config_id = pair.host.negotiated_stream()->config_id;
    bad_cp.body = {0x01, 0x00, 0x7F, 0x00};  // invalid color_mode 0x7F
    const auto bad_cp_wire = deskmate::protocol::encode_control_payload(bad_cp);
    CHECK(bad_cp_wire);
    append_packet(pair.device_to_host, 0x88888888, 0, 201,
                  deskmate::protocol::MessageType::Control, bad_cp_wire.value());

    pair.host.pump();
    CHECK(!pair.host.is_terminal());
    CHECK(pair.host.take_color_profile_messages().empty());
  }

  // Legacy Client: omits kClientConfigFlagExtendedPrepare -> Host sends 9B STREAM_PREPARE.
  {
    HostSessionConfig host_cfg = default_host_config();
    host_cfg.host_capabilities.input_capabilities =
        deskmate::protocol::kInputCapCanvasNativeTouch |
        deskmate::protocol::kInputCapColorProfile |
        deskmate::protocol::kInputCapMicUplink;
    BytePipe host_to_dev;
    BytePipe dev_to_host;
    DirectedIo host_io(dev_to_host, host_to_dev);
    ManualClock clock;
    HostSession host(host_io, clock, host_cfg);
    host.start();

    const auto caps =
        deskmate::protocol::encode_capabilities(default_device_config().capabilities);
    CHECK(caps);
    ControlMessage legacy_hello{};
    legacy_hello.opcode = ControlOpcode::ClientHello;
    legacy_hello.proto_rev = deskmate::protocol::kProtocolRevision;
    legacy_hello.config_id = 0;  // Legacy: no ExtendedPrepare flag.
    legacy_hello.body = caps.value();
    const auto hello_wire = deskmate::protocol::encode_control_payload(legacy_hello);
    CHECK(hello_wire);
    append_packet(dev_to_host, 0x11223344, 0, 1,
                  deskmate::protocol::MessageType::Control, hello_wire.value());
    host.pump();
    CHECK_EQ(static_cast<int>(host.state()),
             static_cast<int>(SessionState::AwaitingReady));
    const auto controls = decode_controls(host_to_dev);
    CHECK_EQ(controls.size(), 1U);
    CHECK(controls[0].opcode == ControlOpcode::StreamPrepare);
    CHECK_EQ(controls[0].body.size(), 9U);
  }
}

void test_hdr10_p010_encoder_compatibility_and_effective_dynamic_range() {
  using deskmate::protocol::DynamicRangeMode;
  using deskmate::protocol::effective_dynamic_range_mode;
  using deskmate::protocol::is_pixel_format_compatible_with_encoder;
  using deskmate::protocol::is_stream_profile_compatible;

  CHECK(is_pixel_format_compatible_with_encoder(VideoEncoder::Hevc,
                                                PixelFormat::P010));
  CHECK(is_pixel_format_compatible_with_encoder(VideoEncoder::Hevc,
                                                PixelFormat::Nv12));
  CHECK(is_pixel_format_compatible_with_encoder(VideoEncoder::Hevc,
                                                PixelFormat::Bgra8));
  CHECK(!is_pixel_format_compatible_with_encoder(VideoEncoder::H264,
                                                 PixelFormat::P010));
  CHECK(is_pixel_format_compatible_with_encoder(VideoEncoder::H264,
                                                PixelFormat::Nv12));
  CHECK(is_pixel_format_compatible_with_encoder(VideoEncoder::H264,
                                                PixelFormat::Bgra8));

  CHECK(is_stream_profile_compatible(
      StreamProfile{VideoEncoder::Hevc, PixelFormat::P010, {1920, 1200, 60}}));
  CHECK(!is_stream_profile_compatible(
      StreamProfile{VideoEncoder::H264, PixelFormat::P010, {1920, 1200, 60}}));

  // Sdr8Bit never flags fallback.
  {
    const auto res = effective_dynamic_range_mode(
        DynamicRangeMode::Sdr8Bit, false, VideoEncoder::H264, PixelFormat::Nv12);
    CHECK(res.mode == DynamicRangeMode::Sdr8Bit);
    CHECK(!res.fallback_8bit);
  }
  // Requesting Hdr10Pq/Sdr10Bit without peer kInputCapHdr10 falls back to Sdr8Bit.
  {
    const auto res = effective_dynamic_range_mode(
        DynamicRangeMode::Hdr10Pq, false, VideoEncoder::Hevc, PixelFormat::P010);
    CHECK(res.mode == DynamicRangeMode::Sdr8Bit);
    CHECK(res.fallback_8bit);
  }
  // Requesting Hdr10Pq/Sdr10Bit on H264 or Nv12 falls back to Sdr8Bit + fallback flag.
  {
    const auto on_h264 = effective_dynamic_range_mode(
        DynamicRangeMode::Hdr10Pq, true, VideoEncoder::H264, PixelFormat::Nv12);
    CHECK(on_h264.mode == DynamicRangeMode::Sdr8Bit);
    CHECK(on_h264.fallback_8bit);

    const auto on_nv12 = effective_dynamic_range_mode(
        DynamicRangeMode::Sdr10Bit, true, VideoEncoder::Hevc, PixelFormat::Nv12);
    CHECK(on_nv12.mode == DynamicRangeMode::Sdr8Bit);
    CHECK(on_nv12.fallback_8bit);
  }
  // Active HEVC + P010 with peer kInputCapHdr10 preserves Sdr10Bit / Hdr10Pq.
  {
    const auto sdr10 = effective_dynamic_range_mode(
        DynamicRangeMode::Sdr10Bit, true, VideoEncoder::Hevc, PixelFormat::P010);
    CHECK(sdr10.mode == DynamicRangeMode::Sdr10Bit);
    CHECK(!sdr10.fallback_8bit);

    const auto hdr10 = effective_dynamic_range_mode(
        DynamicRangeMode::Hdr10Pq, true, VideoEncoder::Hevc, PixelFormat::P010);
    CHECK(hdr10.mode == DynamicRangeMode::Hdr10Pq);
    CHECK(!hdr10.fallback_8bit);
  }
}

void test_p010_hevc_linked_negotiation_and_fallbacks() {
  // 1. Both HEVC + client {P010, Nv12} + host {P010, Nv12} -> (Hevc, P010) + first IDR.
  {
    HostSessionConfig host_cfg = default_host_config();
    host_cfg.capabilities = CapabilitySet{
        {VideoEncoder::Hevc, VideoEncoder::H264},
        {PixelFormat::P010, PixelFormat::Nv12},
        {{1920, 1200, 60}},
    };
    DeviceSessionConfig dev_cfg = default_device_config();
    dev_cfg.capabilities = CapabilitySet{
        {VideoEncoder::Hevc, VideoEncoder::H264},
        {PixelFormat::P010, PixelFormat::Nv12},
        {{1920, 1200, 60}},
    };
    SessionPair pair(host_cfg, dev_cfg);
    drive_to_streaming_with_first_idr(pair);
    CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.encoder),
             static_cast<int>(VideoEncoder::Hevc));
    CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.pixel_format),
             static_cast<int>(PixelFormat::P010));
    CHECK_EQ(static_cast<int>(pair.device.negotiated_stream()->profile.pixel_format),
             static_cast<int>(PixelFormat::P010));
  }

  // 2. Host {P010, Nv12}, client prefers 8-bit ({Nv12, P010} or {Nv12}) -> (Hevc, Nv12).
  for (const std::vector<PixelFormat>& client_formats :
       {std::vector<PixelFormat>{PixelFormat::Nv12, PixelFormat::P010},
        std::vector<PixelFormat>{PixelFormat::Nv12}}) {
    HostSessionConfig host_cfg = default_host_config();
    host_cfg.capabilities = CapabilitySet{
        {VideoEncoder::Hevc, VideoEncoder::H264},
        {PixelFormat::P010, PixelFormat::Nv12},
        {{1920, 1200, 60}},
    };
    DeviceSessionConfig dev_cfg = default_device_config();
    dev_cfg.capabilities = CapabilitySet{
        {VideoEncoder::Hevc, VideoEncoder::H264},
        client_formats,
        {{1920, 1200, 60}},
    };
    SessionPair pair(host_cfg, dev_cfg);
    drive_to_streaming_with_first_idr(pair);
    CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.encoder),
             static_cast<int>(VideoEncoder::Hevc));
    CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.pixel_format),
             static_cast<int>(PixelFormat::Nv12));
  }

  // 3. Common encoder only H264, both have {P010, Nv12} -> skip P010, select (H264, Nv12).
  {
    HostSessionConfig host_cfg = default_host_config();
    host_cfg.capabilities = CapabilitySet{
        {VideoEncoder::H264},
        {PixelFormat::P010, PixelFormat::Nv12},
        {{1920, 1200, 60}},
    };
    DeviceSessionConfig dev_cfg = default_device_config();
    dev_cfg.capabilities = CapabilitySet{
        {VideoEncoder::Hevc, VideoEncoder::H264},
        {PixelFormat::P010, PixelFormat::Nv12},
        {{1920, 1200, 60}},
    };
    SessionPair pair(host_cfg, dev_cfg);
    drive_to_streaming_with_first_idr(pair);
    CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.encoder),
             static_cast<int>(VideoEncoder::H264));
    CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.pixel_format),
             static_cast<int>(PixelFormat::Nv12));
  }

  // 4. Common encoder only H264 and pixel format intersection only {P010} -> NoCommonCapabilities.
  {
    HostSessionConfig host_cfg = default_host_config();
    host_cfg.capabilities = CapabilitySet{
        {VideoEncoder::H264},
        {PixelFormat::P010},
        {{1920, 1200, 60}},
    };
    DeviceSessionConfig dev_cfg = default_device_config();
    dev_cfg.capabilities = CapabilitySet{
        {VideoEncoder::H264},
        {PixelFormat::P010},
        {{1920, 1200, 60}},
    };
    SessionPair pair(host_cfg, dev_cfg);
    pair.start();
    pair.device.pump();
    pair.host.pump();
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Failed));
    CHECK(pair.host.failure().has_value());
    CHECK_EQ(static_cast<int>(*pair.host.failure()),
             static_cast<int>(SessionFailure::NoCommonCapabilities));
    pair.device.pump();
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::Failed));
    CHECK(pair.device.failure().has_value());
    CHECK_EQ(static_cast<int>(*pair.device.failure()),
             static_cast<int>(SessionFailure::NoCommonCapabilities));
  }

  // 5. Host encoders = {H264, Hevc}, pixel format intersection only {P010} -> skip H264, pick (Hevc, P010).
  {
    HostSessionConfig host_cfg = default_host_config();
    host_cfg.capabilities = CapabilitySet{
        {VideoEncoder::H264, VideoEncoder::Hevc},
        {PixelFormat::P010},
        {{1920, 1200, 60}},
    };
    DeviceSessionConfig dev_cfg = default_device_config();
    dev_cfg.capabilities = CapabilitySet{
        {VideoEncoder::H264, VideoEncoder::Hevc},
        {PixelFormat::P010},
        {{1920, 1200, 60}},
    };
    SessionPair pair(host_cfg, dev_cfg);
    drive_to_streaming_with_first_idr(pair);
    CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.encoder),
             static_cast<int>(VideoEncoder::Hevc));
    CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.pixel_format),
             static_cast<int>(PixelFormat::P010));
  }
}

void test_stream_profile_codec_and_reconfigure_enforce_p010_hevc_constraint() {
  // encode_stream_profile & decode_stream_profile reject (H264, P010).
  const StreamProfile illegal_profile{
      VideoEncoder::H264, PixelFormat::P010, DisplayResolution{1920, 1200, 60}};
  CHECK(!deskmate::protocol::encode_stream_profile(illegal_profile));
  const std::vector<std::uint8_t> raw_illegal_wire{
      1, 1, 2, 0x80, 0x07, 0xB0, 0x04, 0x3C, 0x00};
  CHECK(!deskmate::protocol::decode_stream_profile(raw_illegal_wire));

  // Same-link hot reconfigure rejects (H264, P010) and succeeds for (Hevc, Nv12) <-> (Hevc, P010).
  HostSessionConfig host_cfg = default_host_config();
  host_cfg.capabilities = CapabilitySet{
      {VideoEncoder::Hevc, VideoEncoder::H264},
      {PixelFormat::P010, PixelFormat::Nv12},
      {{1920, 1200, 60}},
  };
  DeviceSessionConfig dev_cfg = default_device_config();
  dev_cfg.capabilities = CapabilitySet{
      {VideoEncoder::Hevc, VideoEncoder::H264},
      {PixelFormat::Nv12, PixelFormat::P010},
      {{1920, 1200, 60}},
  };
  SessionPair pair(host_cfg, dev_cfg);
  drive_to_streaming_with_first_idr(pair);
  CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.encoder),
           static_cast<int>(VideoEncoder::Hevc));
  CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.pixel_format),
           static_cast<int>(PixelFormat::Nv12));

  // Reject illegal (H264, P010) reconfigure.
  CHECK_EQ(static_cast<int>(pair.host.reconfigure(illegal_profile, 2, 0x51000001)),
           static_cast<int>(SessionCommandStatus::InvalidArgument));
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));

  // Hot reconfigure (Hevc, Nv12) -> (Hevc, P010).
  const StreamProfile p010_profile{
      VideoEncoder::Hevc, PixelFormat::P010, DisplayResolution{1920, 1200, 60}};
  drive_to_reconfiguration_pending_idr(pair, p010_profile, 2, 0x51000002);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0xAA}, 2, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.pixel_format),
           static_cast<int>(PixelFormat::P010));
  CHECK_EQ(static_cast<int>(pair.device.negotiated_stream()->profile.pixel_format),
           static_cast<int>(PixelFormat::P010));
  CHECK_EQ(pair.device.take_video_frames().size(), 1U);

  // Hot reconfigure back (Hevc, P010) -> (Hevc, Nv12).
  const StreamProfile nv12_profile{
      VideoEncoder::Hevc, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  drive_to_reconfiguration_pending_idr(pair, nv12_profile, 3, 0x51000003);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0xBB}, 3, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.pixel_format),
           static_cast<int>(PixelFormat::Nv12));
  CHECK_EQ(static_cast<int>(pair.device.negotiated_stream()->profile.pixel_format),
           static_cast<int>(PixelFormat::Nv12));
}

void test_hdr10_capability_and_dynamic_range_color_profile_over_session() {
  using deskmate::protocol::ColorProfileMessage;
  using deskmate::protocol::ColorProfileMode;
  using deskmate::protocol::DynamicRangeMode;

  HostSessionConfig host_cfg = default_host_config();
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapColorProfile |
      deskmate::protocol::kInputCapHdr10;
  SessionPair pair(host_cfg, default_device_config());
  drive_to_streaming_with_first_idr(pair);

  CHECK((pair.device.host_capabilities().input_capabilities &
         deskmate::protocol::kInputCapHdr10) != 0U);

  // Device requests DisplayP3 + Hdr10Pq.
  const ColorProfileMessage req{
      0, ColorProfileMode::DisplayP3, DynamicRangeMode::Hdr10Pq};
  CHECK_EQ(static_cast<int>(pair.device.send_color_profile(req)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 4; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK_EQ(pair.host.color_profile_revision(), 1U);
  CHECK(pair.host.color_profile().color_mode == ColorProfileMode::DisplayP3);
  CHECK(pair.host.color_profile().dynamic_range_mode ==
        DynamicRangeMode::Hdr10Pq);

  // Host replies with Ack | Fallback8Bit and effective Sdr8Bit.
  const ColorProfileMessage ack{
      static_cast<std::uint8_t>(
          deskmate::protocol::kColorProfileFlagAck |
          deskmate::protocol::kColorProfileFlagFallback8Bit),
      ColorProfileMode::DisplayP3,
      DynamicRangeMode::Sdr8Bit,
  };
  CHECK_EQ(static_cast<int>(pair.host.send_color_profile(ack)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 4; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  CHECK_EQ(pair.device.color_profile_revision(), 1U);
  CHECK(pair.device.color_profile().color_mode == ColorProfileMode::DisplayP3);
  CHECK(pair.device.color_profile().dynamic_range_mode ==
        DynamicRangeMode::Sdr8Bit);
  CHECK_EQ(pair.device.color_profile().flags,
           deskmate::protocol::kColorProfileFlagFallback8Bit);
  const auto dev_msgs = pair.device.take_color_profile_messages();
  CHECK_EQ(dev_msgs.size(), 1U);
  CHECK(dev_msgs[0] == ack);
}

void test_device_work_mode_ack_revision_tracks_host_acks_only() {
  using deskmate::protocol::HostCapabilities;
  using deskmate::protocol::HostOs;
  using deskmate::protocol::TrackpadBackend;
  using deskmate::protocol::WorkMode;

  HostSessionConfig host_cfg = default_host_config();
  host_cfg.host_capabilities = HostCapabilities{
      HostOs::Windows,
      TrackpadBackend::NativeVirtualHid,
      deskmate::protocol::kInputCapMirrorDisplay};
  DeviceSessionConfig dev_cfg = default_device_config();
  SessionPair pair(host_cfg, dev_cfg);
  drive_to_streaming_with_first_idr(pair);

  CHECK_EQ(pair.device.work_mode_ack_revision(), 0U);

  // Local request_work_mode() must NOT increment work_mode_ack_revision().
  CHECK_EQ(static_cast<int>(pair.device.request_work_mode(WorkMode::MirrorDisplay)),
           static_cast<int>(SessionCommandStatus::Ok));
  CHECK_EQ(pair.device.work_mode_ack_revision(), 0U);

  // After host processes and ACKs SetWorkMode, revision increments by 1.
  for (int i = 0; i < 8; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(pair.device.work_mode() == WorkMode::MirrorDisplay);
  CHECK_EQ(pair.device.work_mode_ack_revision(), 1U);

  // Rejected work mode (host disables mirror) also increments ACK revision.
  pair.host.set_mirror_available(false);
  CHECK_EQ(static_cast<int>(pair.device.request_work_mode(WorkMode::ExtendedDisplay)),
           static_cast<int>(SessionCommandStatus::Ok));
  CHECK_EQ(pair.device.work_mode_ack_revision(), 1U);
  for (int i = 0; i < 8; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(pair.device.work_mode() == WorkMode::ExtendedDisplay);
  CHECK_EQ(pair.device.work_mode_ack_revision(), 2U);

  CHECK_EQ(static_cast<int>(pair.device.request_work_mode(WorkMode::MirrorDisplay)),
           static_cast<int>(SessionCommandStatus::Ok));
  CHECK_EQ(pair.device.work_mode_ack_revision(), 2U);
  for (int i = 0; i < 8; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(pair.device.work_mode() == WorkMode::ExtendedDisplay);
  CHECK_EQ(pair.device.work_mode_ack_revision(), 3U);
}

void test_text_input_session_roundtrip_capability_gate_and_queue_bound() {
  // Case 1: Legacy host without kInputCapTextInput (0x2000).
  {
    HostSessionConfig host_cfg = default_host_config();
    host_cfg.host_capabilities.input_capabilities =
        deskmate::protocol::kInputCapHidKeyboard |
        deskmate::protocol::kInputCapClipboardSync;
    DeviceSessionConfig dev_cfg = default_device_config();
    SessionPair pair(host_cfg, dev_cfg);
    drive_to_streaming_with_first_idr(pair);

    CHECK(!pair.device.peer_supports_text_input());
    const auto res = pair.device.send_text_input("hello");
    CHECK(!res.has_value());
    CHECK(res.error().code ==
          deskmate::protocol::ErrorCode::UnsupportedControlOpcode);
    for (int i = 0; i < 6; ++i) {
      pair.device.pump();
      pair.host.pump();
    }
    CHECK(pair.host.take_text_input_messages().empty());
  }

  // Case 2: Negotiated host with kInputCapTextInput (0x2000).
  HostSessionConfig host_cfg = default_host_config();
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapHidKeyboard |
      deskmate::protocol::kInputCapTextInput;
  DeviceSessionConfig dev_cfg = default_device_config();
  SessionPair pair(host_cfg, dev_cfg);

  // Reject before Streaming.
  CHECK(!pair.device.send_text_input("early").has_value());

  drive_to_streaming_with_first_idr(pair);
  CHECK(pair.device.peer_supports_text_input());

  // Invalid payloads rejected locally without failing session.
  CHECK(!pair.device.send_text_input("").has_value());
  CHECK(!pair.device.send_text_input(
             std::string(deskmate::protocol::kMaxTextInputBytes + 1U, 'a'))
             .has_value());
  CHECK(!pair.device.send_text_input(std::string("bad\xED\xA0\x80", 6))
             .has_value());
  CHECK(pair.device.state() == SessionState::Streaming);

  // Roundtrip ASCII, Chinese, and Emoji.
  const std::vector<std::string> samples{"Hello", "你好世界", "🚀🎉"};
  for (const auto& s : samples) {
    const auto sent = pair.device.send_text_input(s);
    CHECK(sent.has_value() && sent.value());
  }
  for (int i = 0; i < 10; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  const auto received = pair.host.take_text_input_messages();
  CHECK_EQ(received.size(), samples.size());
  for (std::size_t i = 0; i < samples.size(); ++i) {
    CHECK_EQ(received[i].text, samples[i]);
  }

  // Bounded queue (64): sending 70 keeps latest 64 and counts 6 dropped.
  for (int idx = 0; idx < 70; ++idx) {
    CHECK(pair.device.send_text_input("msg-" + std::to_string(idx)).has_value());
  }
  for (int i = 0; i < 20; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK_EQ(pair.host.text_input_messages_dropped(), 6U);
  const auto bounded = pair.host.take_text_input_messages();
  CHECK_EQ(bounded.size(), deskmate::protocol::kMaxQueuedTextInputMessages);
  CHECK_EQ(bounded.front().text, std::string("msg-6"));
  CHECK_EQ(bounded.back().text, std::string("msg-69"));

  // Mixed ordered FIFO regression: "中" (0x1D) -> Backspace (Input) -> "文" (0x1D).
  CHECK(pair.host.input_injection_intent());
  CHECK(pair.device.send_text_input("中").has_value());
  deskmate::protocol::InputEvent bs_ev{};
  bs_ev.kind = deskmate::protocol::InputKind::Key;
  bs_ev.flags = deskmate::protocol::kKeyFlagDown;
  bs_ev.keycode = 0x2A;
  CHECK(pair.device.send_input(bs_ev) == SessionCommandStatus::Ok);
  CHECK(pair.device.send_text_input("文").has_value());
  for (int i = 0; i < 10; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  const auto ordered = pair.host.take_ordered_input_and_text();
  CHECK_EQ(ordered.size(), 3U);
  CHECK(ordered[0].is_text && ordered[0].text.text == "中");
  CHECK(!ordered[1].is_text &&
        ordered[1].input.kind == deskmate::protocol::InputKind::Key &&
        ordered[1].input.keycode == 0x2AU);
  CHECK(ordered[2].is_text && ordered[2].text.text == "文");
  CHECK(ordered[0].seq < ordered[1].seq && ordered[1].seq < ordered[2].seq);
  CHECK(pair.host.take_ordered_input_and_text().empty());

  // Drop when host input injection intent is withdrawn (ScreenLocked).
  CHECK_EQ(static_cast<int>(pair.host.handle_host_event(HostEvent::ScreenLocked)),
           static_cast<int>(SessionCommandStatus::Ok));
  CHECK(!pair.host.input_injection_intent());
  CHECK(pair.device.send_text_input("blocked-by-lock").has_value());
  for (int i = 0; i < 8; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(pair.host.take_text_input_messages().empty());
}

void test_session_readiness_and_input_share_session_roundtrip_and_gating() {
  using namespace deskmate::protocol;

  HostSessionConfig host_cfg = default_host_config();
  host_cfg.host_capabilities.input_capabilities =
      static_cast<std::uint16_t>(kInputCapReadinessFeedback |
                                 kInputCapInputShare);
  DeviceSessionConfig dev_cfg = default_device_config();
  dev_cfg.supports_readiness_feedback = true;
  dev_cfg.supports_input_share = true;

  SessionPair pair(host_cfg, dev_cfg);
  drive_to_streaming_with_first_idr(pair);

  CHECK(pair.host.readiness_feedback_negotiated());
  CHECK(pair.device.readiness_feedback_negotiated());
  CHECK(pair.host.input_share_negotiated());
  CHECK(pair.device.input_share_negotiated());
  CHECK(!pair.host.input_share_available());

  // Even when negotiated, WorkMode::InputShare (5) stays rejected until host
  // explicitly enables input_share_available(true).
  CHECK(pair.host.set_work_mode(WorkMode::InputShare) ==
        SessionCommandStatus::InvalidState);
  CHECK(pair.device.request_work_mode(WorkMode::InputShare) ==
        SessionCommandStatus::Ok);
  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(!pair.host.is_terminal());
  CHECK(pair.host.work_mode() == WorkMode::ExtendedDisplay);
  CHECK(pair.device.work_mode() == WorkMode::ExtendedDisplay);
  CHECK(pair.device.last_work_mode_rejected());

  // Round-trip SessionReadiness (0x1E) both directions.
  const SessionReadinessMessage dev_readiness{
      kSessionReadinessEncodingVersion,
      WorkMode::ExtendedDisplay,
      ReadinessStage::RenderCommitted,
      static_cast<std::uint8_t>(kReadinessFlagAck | kReadinessFlagVideoMode),
      pair.host.negotiated_stream()->video_stream_id,
      5U,
      pair.host.negotiated_stream()->config_id,
      0U,
  };
  CHECK(pair.device.send_session_readiness(dev_readiness) ==
        SessionCommandStatus::Ok);
  const SessionReadinessMessage host_readiness{
      kSessionReadinessEncodingVersion,
      WorkMode::ExtendedDisplay,
      ReadinessStage::Waiting,
      kReadinessFlagVideoMode,
      pair.host.negotiated_stream()->video_stream_id,
      5U,
      pair.host.negotiated_stream()->config_id,
      0U,
  };
  CHECK(pair.host.send_session_readiness(host_readiness) ==
        SessionCommandStatus::Ok);
  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  const auto rx_host_r = pair.host.take_session_readiness_messages();
  CHECK_EQ(rx_host_r.size(), 1U);
  CHECK(rx_host_r[0] == dev_readiness);
  const auto rx_dev_r = pair.device.take_session_readiness_messages();
  CHECK_EQ(rx_dev_r.size(), 1U);
  CHECK(rx_dev_r[0] == host_readiness);

  // Round-trip InputShareControl (0x1F) both directions.
  const InputShareControlMessage host_isc{
      kInputShareControlEncodingVersion,
      InputShareAction::RequestConsent,
      kInputShareFlagRequireActiveUsbHid,
      3U,
      2500U,
      0U,
      "sha256:0123456789abcdef",
  };
  const InputShareControlMessage dev_isc{
      kInputShareControlEncodingVersion,
      InputShareAction::ConsentGrantOnce,
      kInputShareFlagAck,
      3U,
      2500U,
      0U,
      "sha256:0123456789abcdef",
  };
  CHECK(pair.host.send_input_share_control(host_isc) ==
        SessionCommandStatus::Ok);
  CHECK(pair.device.send_input_share_control(dev_isc) ==
        SessionCommandStatus::Ok);
  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  const auto rx_dev_isc = pair.device.take_input_share_control_messages();
  CHECK_EQ(rx_dev_isc.size(), 1U);
  CHECK(rx_dev_isc[0] == host_isc);
  const auto rx_host_isc = pair.host.take_input_share_control_messages();
  CHECK_EQ(rx_host_isc.size(), 1U);
  CHECK(rx_host_isc[0] == dev_isc);

  // Malformed 0x1E / 0x1F bodies are discarded cleanly without terminating.
  ControlMessage bad_sr{};
  bad_sr.opcode = ControlOpcode::SessionReadiness;
  bad_sr.config_id = pair.host.negotiated_stream()->config_id;
  bad_sr.body = {1, 2, 3};
  const auto bad_sr_wire = encode_control_payload(bad_sr);
  CHECK(bad_sr_wire);
  append_packet(pair.device_to_host, 0x88888888, 0, 200, MessageType::Control,
                bad_sr_wire.value());
  ControlMessage bad_isc{};
  bad_isc.opcode = ControlOpcode::InputShareControl;
  bad_isc.config_id = pair.host.negotiated_stream()->config_id;
  bad_isc.body = {9, 9};
  const auto bad_isc_wire = encode_control_payload(bad_isc);
  CHECK(bad_isc_wire);
  append_packet(pair.device_to_host, 0x88888888, 0, 201, MessageType::Control,
                bad_isc_wire.value());
  for (int i = 0; i < 4; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  CHECK(!pair.host.is_terminal());
  CHECK(pair.host.take_session_readiness_messages().empty());
  CHECK(pair.host.take_input_share_control_messages().empty());

  // Once host explicitly enables input_share_available(true), mode 5 succeeds.
  pair.host.set_input_share_available(true);
  CHECK(pair.device.request_work_mode(WorkMode::InputShare) ==
        SessionCommandStatus::Ok);
  for (int i = 0; i < 6; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(!pair.host.is_terminal());
  CHECK(pair.host.work_mode() == WorkMode::InputShare);
  CHECK(pair.device.work_mode() == WorkMode::InputShare);
  CHECK(!pair.device.last_work_mode_rejected());
}

}  // namespace

int main() {
  const std::vector<deskmate::test::TestCase> tests{
      {"mirror display work mode rejection and proportional reconfigure", test_mirror_display_work_mode_rejection_and_proportional_reconfigure},
      {"stream quality hot update over session", test_stream_quality_hot_update_over_session},
      {"drawing tablet mode pen input and target info over session", test_drawing_tablet_mode_pen_input_and_target_info_over_session},
      {"unknown work mode rejects without terminating and bad len fails", test_unknown_work_mode_rejects_without_terminating_and_bad_len_fails},
      {"coalesced outbound flush preserves three or more small packets", test_coalesced_outbound_flush_preserves_three_or_more_small_packets},
      {"buffered peer heartbeat survives eight second pump stall", test_buffered_peer_heartbeat_survives_eight_second_pump_stall},
      {"eight second stall without peer messages fails with heartbeat timeout", test_eight_second_stall_without_peer_messages_fails_with_heartbeat_timeout},
      {"buffered handshake reply survives stage deadline stall", test_buffered_handshake_reply_survives_stage_deadline_stall},
      {"clipboard sync negotiation bidirectional and ack", test_clipboard_sync_negotiation_bidirectional_and_ack},
      {"clipboard sync silent downgrade for legacy peers", test_clipboard_sync_silent_downgrade_for_legacy_peers},
      {"device clipboard does not block input or request idr", test_device_clipboard_does_not_block_input_or_request_idr},
      {"v120 capability advertisement color profile and mic control over session", test_v120_capability_advertisement_color_profile_and_mic_control_over_session},
      {"device to host uplink mic audio end to end and isolation", test_device_to_host_uplink_mic_audio_end_to_end_and_isolation},
      {"uplink audio bounded queue drops oldest and outranks clipboard", test_uplink_audio_bounded_queue_drops_oldest_and_outranks_clipboard},
      {"uplink audio and v120 controls drain on disconnect pause and reconnect", test_uplink_audio_and_v120_controls_drain_on_disconnect_pause_and_reconnect},
      {"v120 legacy peer downgrade compatibility", test_v120_legacy_peer_downgrade_compatibility},
      {"hdr10 p010 encoder compatibility and effective dynamic range", test_hdr10_p010_encoder_compatibility_and_effective_dynamic_range},
      {"p010 hevc linked negotiation and fallbacks", test_p010_hevc_linked_negotiation_and_fallbacks},
      {"stream profile codec and reconfigure enforce p010 hevc constraint", test_stream_profile_codec_and_reconfigure_enforce_p010_hevc_constraint},
      {"hdr10 capability and dynamic range color profile over session", test_hdr10_capability_and_dynamic_range_color_profile_over_session},
      {"device work mode ack revision tracks host acks only", test_device_work_mode_ack_revision_tracks_host_acks_only},
      {"text input session roundtrip capability gate and queue bound",
       test_text_input_session_roundtrip_capability_gate_and_queue_bound},
      {"session readiness and input share session roundtrip and gating",
       test_session_readiness_and_input_share_session_roundtrip_and_gating},
  };
  return deskmate::test::run_test_suite(tests, "All session extension tests passed");
}
