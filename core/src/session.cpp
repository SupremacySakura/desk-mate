#include "session_internal.hpp"

namespace deskmate::protocol::detail {

std::vector<std::uint8_t> write_u32(std::uint32_t value) {
  std::vector<std::uint8_t> bytes(4);
  for (std::size_t index = 0; index < 4; ++index) {
    bytes[index] = static_cast<std::uint8_t>((value >> (index * 8U)) & 0xFFU);
  }
  return bytes;
}

std::uint32_t read_u16(std::span<const std::uint8_t> bytes,
                       std::size_t offset) {
  return static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(bytes[offset]) |
      (static_cast<std::uint16_t>(bytes[offset + 1]) << 8U));
}

std::uint32_t read_u32(std::span<const std::uint8_t> bytes,
                       std::size_t offset) {
  std::uint32_t value = 0;
  for (std::size_t index = 0; index < 4; ++index) {
    value |= static_cast<std::uint32_t>(bytes[offset + index]) << (index * 8U);
  }
  return value;
}

void append_u16(std::vector<std::uint8_t>& bytes, std::uint16_t value) {
  bytes.push_back(static_cast<std::uint8_t>(value & 0xFFU));
  bytes.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
}

ProtocolError local_error(ErrorCode code, std::string_view detail) {
  return ProtocolError{code, ErrorAction::RejectLocalArgument, detail};
}

ProtocolError wire_error(ErrorCode code, std::string_view detail) {
  return ProtocolError{code, ErrorAction::DiscardMessage, detail};
}

bool supports_profile(const CapabilitySet& capabilities,
                      const StreamProfile& profile) {
  return is_stream_profile_compatible(profile) &&
         contains_value(capabilities.encoders, profile.encoder) &&
         contains_value(capabilities.pixel_formats, profile.pixel_format) &&
         contains_value(capabilities.resolutions, profile.resolution);
}

bool supports_mirror_profile(const CapabilitySet& capabilities,
                             const StreamProfile& profile) {
  if (!is_stream_profile_compatible(profile) ||
      !contains_value(capabilities.encoders, profile.encoder) ||
      !contains_value(capabilities.pixel_formats, profile.pixel_format) ||
      profile.resolution.width < 320 || profile.resolution.height < 240 ||
      profile.resolution.refresh_hz == 0 || capabilities.resolutions.empty()) {
    return false;
  }
  std::uint16_t max_w = 0;
  std::uint16_t max_h = 0;
  bool refresh_supported = false;
  for (const auto& res : capabilities.resolutions) {
    max_w = std::max(max_w, res.width);
    max_h = std::max(max_h, res.height);
    if (res.refresh_hz == profile.resolution.refresh_hz) {
      refresh_supported = true;
    }
  }
  if (!refresh_supported) {
    return false;
  }
  const std::uint16_t max_dim = std::max(max_w, max_h);
  return profile.resolution.width <= max_dim &&
         profile.resolution.height <= max_dim;
}

std::optional<StreamProfile> intersect_capabilities(
    const CapabilitySet& host, const CapabilitySet& device,
    bool accept_device_resolution) {
  StreamProfile selected;
  bool have_encoder_and_format = false;
  bool have_resolution = false;

  for (const VideoEncoder encoder : host.encoders) {
    if (!contains_value(device.encoders, encoder)) {
      continue;
    }
    for (const PixelFormat format : device.pixel_formats) {
      if (is_pixel_format_compatible_with_encoder(encoder, format) &&
          contains_value(host.pixel_formats, format)) {
        selected.encoder = encoder;
        selected.pixel_format = format;
        have_encoder_and_format = true;
        break;
      }
    }
    if (have_encoder_and_format) {
      break;
    }
  }
  if (accept_device_resolution && !device.resolutions.empty()) {
    selected.resolution = device.resolutions.front();
    have_resolution = true;
  } else {
    for (const DisplayResolution& resolution : host.resolutions) {
      if (contains_value(device.resolutions, resolution)) {
        selected.resolution = resolution;
        have_resolution = true;
        break;
      }
    }
  }
  if (!have_encoder_and_format || !have_resolution) {
    return std::nullopt;
  }
  return selected;
}

std::optional<SessionFailure> decode_failure_body(
    const std::vector<std::uint8_t>& body) {
  if (body.size() != 1) {
    return std::nullopt;
  }
  const auto raw = static_cast<SessionFailure>(body[0]);
  if (raw < SessionFailure::UnsupportedProtocolRevision ||
      raw > SessionFailure::PeerDisconnected) {
    return std::nullopt;
  }
  return raw;
}

std::optional<std::uint32_t> decode_stream_id_body(
    const std::vector<std::uint8_t>& body) {
  if (body.size() != 4) {
    return std::nullopt;
  }
  const std::uint32_t value = read_u32(body, 0);
  if (value == 0) {
    return std::nullopt;
  }
  return value;
}

std::optional<std::uint32_t> decode_stream_id_prefix(
    const std::vector<std::uint8_t>& body) {
  if (body.size() != 4 && body.size() != 5) {
    return std::nullopt;
  }
  const std::uint32_t value = read_u32(body, 0);
  if (value == 0) {
    return std::nullopt;
  }
  return value;
}

std::vector<std::uint8_t> commit_ack_body(std::uint32_t video_stream_id,
                                          bool first_idr_confirmed) {
  auto body = write_u32(video_stream_id);
  if (first_idr_confirmed) {
    body.push_back(kCommitAckFirstIdrStage);
  }
  return body;
}

std::uint64_t saturating_add(std::uint64_t left, std::uint64_t right) {
  if (right > std::numeric_limits<std::uint64_t>::max() - left) {
    return std::numeric_limits<std::uint64_t>::max();
  }
  return left + right;
}

bool validate_limits(const SessionLimits& limits) {
  return limits.stage_timeout_ns != 0 && limits.video_fragment_payload != 0 &&
         limits.video_fragment_payload <= kMaxPacketPayload &&
         limits.pause_grace_timeout_ns >= kMinPauseGraceTimeoutNs &&
         limits.pause_grace_timeout_ns <= kMaxPauseGraceTimeoutNs;
}

bool validate_capabilities_for_encode(const CapabilitySet& capabilities) {
  return capabilities.encoders.size() <= kMaxCapabilityItems &&
         capabilities.pixel_formats.size() <= kMaxCapabilityItems &&
         capabilities.resolutions.size() <= kMaxCapabilityItems &&
         has_valid_tags(capabilities.encoders,
                        static_cast<std::uint8_t>(VideoEncoder::Hevc)) &&
         has_valid_tags(capabilities.pixel_formats,
                        static_cast<std::uint8_t>(PixelFormat::Bgra8)) &&
         std::all_of(capabilities.resolutions.begin(),
                     capabilities.resolutions.end(),
                     [](const DisplayResolution& resolution) {
                       return resolution.width != 0 && resolution.height != 0 &&
                              resolution.refresh_hz != 0;
                     });
}

EndpointCore::EndpointCore(ByteIo& io, MonotonicClock& clock,
                           SessionLimits limits,
                           std::uint32_t expected_session_nonce)
    : io_(io),
      clock_(clock),
      limits_(limits),
      decoder_(StreamDecoderConfig{expected_session_nonce, 0}) {}

void EndpointCore::pump() {
  if (!started_ && state_ == SessionState::Idle) {
    return;
  }
  if (state_ == SessionState::Failed || state_ == SessionState::Stopping ||
      state_ == SessionState::Stopped) {
    if (state_ == SessionState::Failed &&
        (failure_ == SessionFailure::PeerDisconnected ||
         failure_ == SessionFailure::PeerReconnect)) {
      flush_outbound();
    } else {
      clear_outbound();
    }
    return;
  }
  flush_outbound();
  if (state_ == SessionState::Failed || state_ == SessionState::Stopping ||
      state_ == SessionState::Stopped) {
    clear_outbound();
    return;
  }

  std::array<std::uint8_t, 16384> buffer{};
  while (state_ != SessionState::Failed) {
    const IoResult result = io_.read(buffer);
    if (result.status == IoStatus::WouldBlock) {
      break;
    }
    if (result.status == IoStatus::Closed) {
      fail_with(SessionFailure::IoError, false);
      break;
    }
    if (result.status == IoStatus::Error || result.bytes == 0 ||
        result.bytes > buffer.size()) {
      fail_with(SessionFailure::IoError, false);
      break;
    }

    auto events = decoder_.feed(
        std::span<const std::uint8_t>(buffer.data(), result.bytes));
    for (auto& event : events) {
      if (state_ == SessionState::Failed) {
        break;
      }
      process_event(std::move(event));
    }
  }
  finish_receive_cycle();
  if (state_ == SessionState::Failed || state_ == SessionState::Stopping ||
      state_ == SessionState::Stopped) {
    clear_outbound();
    return;
  }

  if (deadline_ns_.has_value() && clock_.now_ns() >= *deadline_ns_) {
    handle_stage_timeout();
    flush_outbound();
    if (state_ == SessionState::Failed || state_ == SessionState::Stopping ||
        state_ == SessionState::Stopped) {
      clear_outbound();
      return;
    }
  }
  if (liveness_active_ &&
      clock_.now_ns() >=
          saturating_add(last_valid_message_ns_, kPeerSilenceTimeoutNs)) {
    fail_with(SessionFailure::HeartbeatTimeout, false);
    return;
  }

  maybe_send_heartbeat();
  flush_outbound();
}

void EndpointCore::mark_started(SessionState state,
                                SessionFailure timeout_failure) {
  if (started_ || state_ != SessionState::Idle) {
    return;
  }
  started_ = true;
  state_ = state;
  arm_timeout(timeout_failure);
}

void EndpointCore::transition(SessionState state,
                              std::optional<SessionFailure> timeout_failure) {
  state_ = state;
  if (timeout_failure.has_value()) {
    arm_timeout(*timeout_failure);
  } else {
    disarm_timeout();
  }
}

void EndpointCore::begin_liveness() {
  liveness_active_ = true;
  last_valid_message_ns_ = clock_.now_ns();
  next_heartbeat_ns_ =
      saturating_add(last_valid_message_ns_, kHeartbeatIntervalNs);
}

void EndpointCore::mark_valid_message() {
  if (liveness_active_) {
    last_valid_message_ns_ = clock_.now_ns();
  }
}

void EndpointCore::clear_outbound() noexcept {
  outbound_.clear();
  audio_outbound_.clear();
  low_priority_outbound_.clear();
  write_offset_ = 0;
  outbound_front_is_low_priority_ = false;
}

void EndpointCore::set_session_nonce(std::uint32_t nonce,
                                     std::uint32_t video_stream_id) {
  session_nonce_ = nonce;
  decoder_.update_stream_filter(nonce, video_stream_id);
}

void EndpointCore::update_decoder_stream(std::uint32_t video_stream_id) {
  decoder_.update_stream_filter(session_nonce_, video_stream_id);
}

void EndpointCore::reset_decoder_stream(std::uint32_t video_stream_id) {
  decoder_.reset(StreamDecoderConfig{session_nonce_, video_stream_id});
}

void EndpointCore::retarget_decoder_stream(std::uint32_t video_stream_id) {
  decoder_.retarget_video_stream(video_stream_id);
}

void EndpointCore::set_negotiated_stream(NegotiatedStream stream) {
  negotiated_ = std::move(stream);
}

void EndpointCore::fail_with(SessionFailure failure, bool send_wire_error) {
  if (is_terminal() || state_ == SessionState::Stopping) {
    clear_outbound();
    return;
  }
  state_ = SessionState::Failed;
  failure_ = failure;
  disarm_timeout();
  if (send_wire_error && session_nonce_ != 0) {
    if (failure == SessionFailure::PeerReconnect ||
        failure == SessionFailure::PeerDisconnected) {
      audio_outbound_.clear();
      low_priority_outbound_.clear();
      if (write_offset_ == 0) {
        clear_outbound();
      } else if (outbound_.size() > 1) {
        outbound_.resize(1);
      }
    }
    queue_control(ControlOpcode::ProtocolError, 0, 0,
                  {static_cast<std::uint8_t>(failure)}, 0);
    flush_outbound();
    for (int attempt = 0; attempt < 3 && !outbound_.empty(); ++attempt) {
      const std::size_t prev_size = outbound_.size();
      const std::size_t prev_offset = write_offset_;
      flush_outbound();
      if (outbound_.size() == prev_size && write_offset_ == prev_offset) {
        break;
      }
    }
  }
  on_terminal_begin();
  if (!(send_wire_error && failure == SessionFailure::PeerDisconnected)) {
    cancel_pending_io();
  }
  on_terminal_failure();
}

std::optional<std::vector<std::uint8_t>> EndpointCore::encode_control_packet(
    ControlOpcode opcode, std::uint32_t proto_rev, std::uint32_t config_id,
    std::vector<std::uint8_t> body, std::uint32_t header_video_stream_id) {
  ControlMessage message;
  message.opcode = opcode;
  message.proto_rev = proto_rev;
  message.config_id = config_id;
  message.body = std::move(body);
  const auto payload = encode_control_payload(message);
  if (!payload) {
    fail_with(SessionFailure::InvalidConfiguration, false);
    return std::nullopt;
  }

  Packet packet;
  packet.header.type = static_cast<std::uint8_t>(MessageType::Control);
  packet.header.session_nonce = session_nonce_;
  packet.header.video_stream_id = header_video_stream_id;
  packet.header.seq = next_control_seq_++;
  packet.header.payload_len =
      static_cast<std::uint32_t>(payload.value().size());
  packet.payload = payload.value();
  const auto encoded = encode_packet(packet);
  if (!encoded) {
    fail_with(SessionFailure::InvalidConfiguration, false);
    return std::nullopt;
  }
  return encoded.value();
}

void EndpointCore::queue_control(ControlOpcode opcode, std::uint32_t proto_rev,
                                 std::uint32_t config_id,
                                 std::vector<std::uint8_t> body,
                                 std::uint32_t header_video_stream_id) {
  auto encoded = encode_control_packet(opcode, proto_rev, config_id,
                                       std::move(body), header_video_stream_id);
  if (encoded.has_value()) {
    queue_bytes(std::move(*encoded));
  }
}

void EndpointCore::queue_low_priority_control(
    ControlOpcode opcode, std::uint32_t proto_rev, std::uint32_t config_id,
    std::vector<std::uint8_t> body, std::uint32_t header_video_stream_id) {
  auto encoded = encode_control_packet(opcode, proto_rev, config_id,
                                       std::move(body), header_video_stream_id);
  if (encoded.has_value() && !encoded->empty()) {
    queue_low_priority_outbound(std::move(*encoded));
  }
}

ClipboardSendStatus EndpointCore::send_clipboard_text_impl(
    std::string_view utf8, bool negotiated, std::uint32_t config_id) {
  if (is_terminal()) {
    return ClipboardSendStatus::SessionFailed;
  }
  if (state_ != SessionState::Streaming || !negotiated_.has_value()) {
    return ClipboardSendStatus::NotStreaming;
  }
  if (!negotiated) {
    return ClipboardSendStatus::NotNegotiated;
  }
  if (utf8.empty()) {
    return ClipboardSendStatus::EmptyPayload;
  }
  if (utf8.size() > kClipboardMaxUtf8Bytes) {
    return ClipboardSendStatus::TooLarge;
  }
  if (!is_valid_utf8(utf8)) {
    return ClipboardSendStatus::InvalidUtf8;
  }

  const std::uint32_t transfer_id = next_clipboard_transfer_id_++;
  if (next_clipboard_transfer_id_ == 0) {
    next_clipboard_transfer_id_ = 1;
  }
  const auto chunks = split_clipboard_text(utf8, transfer_id);
  if (!chunks) {
    return ClipboardSendStatus::InvalidUtf8;
  }
  std::vector<std::vector<std::uint8_t>> encoded_bodies;
  encoded_bodies.reserve(chunks.value().size());
  for (const auto& chunk : chunks.value()) {
    const auto body = encode_clipboard_sync_chunk(chunk);
    if (!body) {
      return ClipboardSendStatus::InvalidUtf8;
    }
    encoded_bodies.push_back(body.value());
  }
  for (auto& body : encoded_bodies) {
    queue_low_priority_control(ControlOpcode::ClipboardSync, 0, config_id,
                               std::move(body), 0);
  }
  return ClipboardSendStatus::Sent;
}

void EndpointCore::handle_clipboard_sync_impl(const ControlMessage& message,
                                              bool negotiated,
                                              std::uint32_t config_id) {
  if (state_ != SessionState::Streaming || !negotiated) {
    return;
  }
  auto result = clipboard_reassembler_.feed_encoded(message.body);
  if (result.status != ClipboardFeedStatus::Complete ||
      !result.text.has_value()) {
    return;
  }
  const std::uint32_t transfer_id = result.text->transfer_id;
  const std::uint32_t total_bytes =
      static_cast<std::uint32_t>(result.text->text.size());
  const std::uint32_t content_hash32 = result.text->content_hash32;

  if (received_clipboard_texts_.size() >= kMaxQueuedClipboardTexts) {
    received_clipboard_texts_.erase(received_clipboard_texts_.begin());
  }
  received_clipboard_texts_.push_back(std::move(*result.text));

  const auto ack_chunk =
      make_clipboard_ack_chunk(transfer_id, total_bytes, content_hash32);
  const auto ack_body = encode_clipboard_sync_chunk(ack_chunk);
  if (ack_body) {
    queue_low_priority_control(ControlOpcode::ClipboardSync, 0, config_id,
                               ack_body.value(), 0);
  }
}

std::vector<ReceivedClipboardText> EndpointCore::take_clipboard_texts_impl() {
  return std::exchange(received_clipboard_texts_, {});
}

void EndpointCore::clear_clipboard_state() noexcept {
  clipboard_reassembler_.reset();
  received_clipboard_texts_.clear();
}

SessionCommandStatus EndpointCore::send_color_profile_impl(
    const ColorProfileMessage& message, std::uint32_t config_id) {
  if (is_terminal() || state_ != SessionState::Streaming ||
      !negotiated_.has_value()) {
    return SessionCommandStatus::InvalidState;
  }
  const auto body = encode_color_profile(message);
  if (!body) {
    return SessionCommandStatus::InvalidArgument;
  }
  queue_control(ControlOpcode::SetColorProfile, 0, config_id, body.value(), 0);
  return SessionCommandStatus::Ok;
}

void EndpointCore::handle_set_color_profile_impl(
    const Header& header, const ControlMessage& message) {
  if (header.video_stream_id != 0 || state_ != SessionState::Streaming ||
      !negotiated_.has_value()) {
    return;
  }
  const auto decoded = decode_color_profile(message.body);
  if (!decoded) {
    return;
  }
  ColorProfileMessage next = decoded.value();
  next.flags = static_cast<std::uint8_t>(next.flags & ~kColorProfileFlagAck);
  if (!(next == color_profile_)) {
    color_profile_ = next;
    ++color_profile_revision_;
  }
  if (received_color_profiles_.size() >= kMaxQueuedV120ControlMessages) {
    received_color_profiles_.erase(received_color_profiles_.begin());
  }
  received_color_profiles_.push_back(decoded.value());
}

std::vector<ColorProfileMessage>
EndpointCore::take_color_profile_messages_impl() {
  return std::exchange(received_color_profiles_, {});
}

SessionCommandStatus EndpointCore::send_mic_control_impl(
    const MicControlMessage& message, std::uint32_t config_id) {
  if (is_terminal() || state_ != SessionState::Streaming ||
      !negotiated_.has_value()) {
    return SessionCommandStatus::InvalidState;
  }
  const auto body = encode_mic_control(message);
  if (!body) {
    return SessionCommandStatus::InvalidArgument;
  }
  queue_control(ControlOpcode::MicControl, 0, config_id, body.value(), 0);
  return SessionCommandStatus::Ok;
}

void EndpointCore::handle_mic_control_impl(const Header& header,
                                           const ControlMessage& message) {
  if (header.video_stream_id != 0 || state_ != SessionState::Streaming ||
      !negotiated_.has_value()) {
    return;
  }
  const auto decoded = decode_mic_control(message.body);
  if (!decoded) {
    return;
  }
  if (received_mic_controls_.size() >= kMaxQueuedV120ControlMessages) {
    received_mic_controls_.erase(received_mic_controls_.begin());
  }
  received_mic_controls_.push_back(decoded.value());
}

std::vector<MicControlMessage> EndpointCore::take_mic_control_messages_impl() {
  return std::exchange(received_mic_controls_, {});
}

SessionCommandStatus EndpointCore::send_lan_video_config_impl(
    const LanVideoConfigMessage& message, std::uint32_t config_id) {
  if (is_terminal() || state_ != SessionState::Streaming ||
      !negotiated_.has_value()) {
    return SessionCommandStatus::InvalidState;
  }
  const auto body = encode_lan_video_config(message);
  if (!body) {
    return SessionCommandStatus::InvalidArgument;
  }
  queue_control(ControlOpcode::LanVideoConfig, 0, config_id, body.value(), 0);
  return SessionCommandStatus::Ok;
}

void EndpointCore::handle_lan_video_config_impl(const Header& header,
                                                const ControlMessage& message) {
  if (header.video_stream_id != 0 || state_ != SessionState::Streaming ||
      !negotiated_.has_value()) {
    return;
  }
  const auto decoded = decode_lan_video_config(message.body);
  if (!decoded) {
    return;
  }
  LanVideoConfigMessage next = decoded.value();
  next.flags = static_cast<std::uint8_t>(next.flags & ~kLanVideoConfigFlagAck);
  if (!lan_video_config_.has_value() || !(*lan_video_config_ == next)) {
    lan_video_config_ = next;
    ++lan_video_config_revision_;
  }
  if (received_lan_video_configs_.size() >= kMaxQueuedV120ControlMessages) {
    received_lan_video_configs_.erase(received_lan_video_configs_.begin());
  }
  received_lan_video_configs_.push_back(decoded.value());
}

std::vector<LanVideoConfigMessage>
EndpointCore::take_lan_video_config_messages_impl() {
  return std::exchange(received_lan_video_configs_, {});
}

SessionCommandStatus EndpointCore::send_lan_transport_feedback_impl(
    const LanTransportFeedbackMessage& message, std::uint32_t config_id) {
  if (is_terminal() || state_ != SessionState::Streaming ||
      !negotiated_.has_value()) {
    return SessionCommandStatus::InvalidState;
  }
  const auto body = encode_lan_transport_feedback(message);
  if (!body) {
    return SessionCommandStatus::InvalidArgument;
  }
  queue_control(ControlOpcode::LanTransportFeedback, 0, config_id, body.value(),
                0);
  return SessionCommandStatus::Ok;
}

void EndpointCore::handle_lan_transport_feedback_impl(
    const Header& header, const ControlMessage& message) {
  if (header.video_stream_id != 0 || state_ != SessionState::Streaming ||
      !negotiated_.has_value()) {
    return;
  }
  const auto decoded = decode_lan_transport_feedback(message.body);
  if (!decoded) {
    return;
  }
  last_lan_transport_feedback_ = decoded.value();
  if (received_lan_transport_feedbacks_.size() >=
      kMaxQueuedV120ControlMessages) {
    received_lan_transport_feedbacks_.erase(
        received_lan_transport_feedbacks_.begin());
  }
  received_lan_transport_feedbacks_.push_back(decoded.value());
}

std::vector<LanTransportFeedbackMessage>
EndpointCore::take_lan_transport_feedback_messages_impl() {
  return std::exchange(received_lan_transport_feedbacks_, {});
}

void EndpointCore::clear_v120_control_state() noexcept {
  received_color_profiles_.clear();
  received_mic_controls_.clear();
  received_lan_video_configs_.clear();
  received_lan_transport_feedbacks_.clear();
}

void EndpointCore::queue_audio_outbound(std::vector<std::uint8_t> bytes) {
  if (bytes.empty()) {
    return;
  }
  while (audio_outbound_.size() >= kMaxQueuedAudioFrames) {
    audio_outbound_.pop_front();
  }
  audio_outbound_.push_back(std::move(bytes));
}

void EndpointCore::queue_bytes(std::vector<std::uint8_t> bytes) {
  if (!bytes.empty()) {
    queue_outbound(std::move(bytes));
  }
}

void EndpointCore::queue_clock(const ClockMessage& message, std::uint32_t seq) {
  const auto payload = encode_clock_message(message);
  if (!payload) {
    fail_with(SessionFailure::InvalidConfiguration, false);
    return;
  }
  Packet packet;
  packet.header.type = static_cast<std::uint8_t>(MessageType::Clock);
  packet.header.session_nonce = session_nonce_;
  packet.header.seq = seq;
  packet.header.payload_len =
      static_cast<std::uint32_t>(payload.value().size());
  packet.header.timestamp_us = message.t0_ns / 1'000U;
  packet.payload = payload.value();
  const auto encoded = encode_packet(packet);
  if (!encoded) {
    fail_with(SessionFailure::InvalidConfiguration, false);
    return;
  }
  queue_bytes(encoded.value());
}

void EndpointCore::handle_stage_timeout() {
  if (timeout_failure_.has_value()) {
    fail_with(*timeout_failure_, true);
  }
}

void EndpointCore::arm_timeout(SessionFailure failure) {
  timeout_failure_ = failure;
  const std::uint64_t timeout_ns =
      (failure == SessionFailure::InitialIdrTimeout &&
       limits_.initial_idr_timeout_ns != 0)
          ? limits_.initial_idr_timeout_ns
          : limits_.stage_timeout_ns;
  deadline_ns_ = saturating_add(clock_.now_ns(), timeout_ns);
}

void EndpointCore::disarm_timeout() {
  deadline_ns_.reset();
  timeout_failure_.reset();
}

void EndpointCore::process_event(StreamEvent event) {
  if (event.kind == StreamEventKind::StreamError) {
    fail_with(SessionFailure::InvalidWireData, false);
    return;
  }
  if (event.kind == StreamEventKind::RejectedMessage) {
    if (event.error.action == ErrorAction::RequestRecovery) {
      process_recovery_event(event);
    }
    return;
  }
  if (event.kind == StreamEventKind::VideoFrame) {
    if (session_nonce_ != 0 && event.header.session_nonce != session_nonce_) {
      return;
    }
    mark_valid_message();
    process_video(event.header, std::move(event.payload),
                  std::move(event.recovery_id));
    return;
  }
  if (event.kind != StreamEventKind::Message) {
    return;
  }
  if (session_nonce_ != 0 && event.header.session_nonce != session_nonce_) {
    return;
  }
  if (event.header.type == static_cast<std::uint8_t>(MessageType::Clock)) {
    mark_valid_message();
    process_clock(event.header, event.payload);
    return;
  }
  if (event.header.type == static_cast<std::uint8_t>(MessageType::Input)) {
    mark_valid_message();
    process_input(event.header, event.payload);
    return;
  }
  if (event.header.type == static_cast<std::uint8_t>(MessageType::Audio)) {
    mark_valid_message();
    process_audio(event.header, event.payload);
    return;
  }
  if (event.header.type != static_cast<std::uint8_t>(MessageType::Control)) {
    return;
  }

  const auto decoded = decode_control_payload(event.payload);
  if (!decoded) {
    if (decoded.error().code == ErrorCode::UnsupportedControlOpcode &&
        decoded.error().action == ErrorAction::DiscardMessage) {
      mark_valid_message();
      return;
    }
    fail_with(SessionFailure::MalformedControlMessage, true);
    return;
  }
  mark_valid_message();
  process_control(event.header, decoded.value());
}

void EndpointCore::maybe_send_heartbeat() {
  if (!liveness_active_ || state_ == SessionState::Stopping ||
      state_ == SessionState::Stopped) {
    return;
  }
  const std::uint64_t now = clock_.now_ns();
  const std::uint64_t interval = heartbeat_interval_ns();
  const std::uint64_t max_next = saturating_add(now, interval);
  if (next_heartbeat_ns_ > max_next) {
    next_heartbeat_ns_ = max_next;
  }
  if (now < next_heartbeat_ns_) {
    return;
  }
  queue_control(ControlOpcode::Heartbeat, 0, 0, {}, 0);
  next_heartbeat_ns_ = saturating_add(now, interval);
}

bool EndpointCore::write_front_packet() {
  auto& packet = outbound_.front();
  const std::span<const std::uint8_t> remaining(
      packet.data() + write_offset_, packet.size() - write_offset_);
  const IoResult result = io_.write(remaining);
  if (result.status == IoStatus::WouldBlock) {
    return false;
  }
  if (result.status != IoStatus::Ok || result.bytes == 0 ||
      result.bytes > remaining.size()) {
    clear_outbound();
    fail_with(SessionFailure::IoError, false);
    return false;
  }
  write_offset_ += result.bytes;
  if (write_offset_ == packet.size()) {
    outbound_.pop_front();
    write_offset_ = 0;
  }
  return true;
}

void EndpointCore::flush() {
  bool sent_low_priority_this_flush = false;
  while (true) {
    while (!outbound_.empty()) {
      if (write_offset_ == 0 && outbound_.size() >= 2 &&
          outbound_.front().size() < 4096U) {
        constexpr std::size_t kMaxCoalescedWriteBytes = 4096U;
        auto coalesced = std::move(outbound_.front());
        outbound_.pop_front();
        while (!outbound_.empty() &&
               coalesced.size() + outbound_.front().size() <=
                   kMaxCoalescedWriteBytes) {
          coalesced.insert(coalesced.end(), outbound_.front().begin(),
                           outbound_.front().end());
          outbound_.pop_front();
        }
        outbound_.push_front(std::move(coalesced));
      }
      if (!write_front_packet()) {
        return;
      }
      if (write_offset_ == 0 && outbound_front_is_low_priority_) {
        outbound_front_is_low_priority_ = false;
        sent_low_priority_this_flush = true;
      }
    }
    if (!audio_outbound_.empty()) {
      outbound_.push_back(std::move(audio_outbound_.front()));
      audio_outbound_.pop_front();
      outbound_front_is_low_priority_ = false;
      continue;
    }
    break;
  }

  if (sent_low_priority_this_flush || low_priority_outbound_.empty()) {
    return;
  }

  outbound_.push_back(std::move(low_priority_outbound_.front()));
  low_priority_outbound_.pop_front();
  outbound_front_is_low_priority_ = true;
  while (!outbound_.empty()) {
    if (!write_front_packet()) {
      return;
    }
    if (write_offset_ == 0 && outbound_front_is_low_priority_) {
      outbound_front_is_low_priority_ = false;
      return;
    }
  }
}

}  // namespace deskmate::protocol::detail

namespace deskmate::protocol {

std::string_view session_failure_name(SessionFailure failure) {
  switch (failure) {
    case SessionFailure::None:
      return "none";
    case SessionFailure::UnsupportedProtocolRevision:
      return "unsupported_protocol_revision";
    case SessionFailure::NoCommonCapabilities:
      return "no_common_capabilities";
    case SessionFailure::InvalidConfiguration:
      return "invalid_configuration";
    case SessionFailure::MalformedControlMessage:
      return "malformed_control_message";
    case SessionFailure::UnexpectedMessage:
      return "unexpected_message";
    case SessionFailure::HelloTimeout:
      return "hello_timeout";
    case SessionFailure::ReadyTimeout:
      return "ready_timeout";
    case SessionFailure::CommittedTimeout:
      return "committed_timeout";
    case SessionFailure::PrepareTimeout:
      return "prepare_timeout";
    case SessionFailure::CommitTimeout:
      return "commit_timeout";
    case SessionFailure::InitialIdrTimeout:
      return "initial_idr_timeout";
    case SessionFailure::PrepareFailed:
      return "prepare_failed";
    case SessionFailure::CommitFailed:
      return "commit_failed";
    case SessionFailure::DisplayError:
      return "display_error";
    case SessionFailure::IoError:
      return "io_error";
    case SessionFailure::InvalidWireData:
      return "invalid_wire_data";
    case SessionFailure::HeartbeatTimeout:
      return "heartbeat_timeout";
    case SessionFailure::PauseGraceExpired:
      return "pause_grace_expired";
    case SessionFailure::SystemSleep:
      return "system_sleep";
    case SessionFailure::PeerReconnect:
      return "peer_reconnect";
    case SessionFailure::PeerDisconnected:
      return "peer_disconnected";
  }
  return "unknown";
}

bool should_restart_session_on_same_link(SessionFailure failure,
                                         bool device_answered) noexcept {
  switch (failure) {
    case SessionFailure::PeerReconnect:
    case SessionFailure::HeartbeatTimeout:
    case SessionFailure::UnexpectedMessage:
      return true;
    case SessionFailure::HelloTimeout:
    case SessionFailure::ReadyTimeout:
    case SessionFailure::CommittedTimeout:
    case SessionFailure::CommitTimeout:
      return !device_answered;
    default:
      return false;
  }
}

std::string_view session_state_name(SessionState state) {
  switch (state) {
    case SessionState::Idle:
      return "idle";
    case SessionState::AwaitingClientHello:
      return "awaiting_client_hello";
    case SessionState::AwaitingPrepare:
      return "awaiting_prepare";
    case SessionState::AwaitingReady:
      return "awaiting_ready";
    case SessionState::AwaitingCommit:
      return "awaiting_commit";
    case SessionState::AwaitingCommitted:
      return "awaiting_committed";
    case SessionState::AwaitingFirstIdr:
      return "awaiting_first_idr";
    case SessionState::Streaming:
      return "streaming";
    case SessionState::Paused:
      return "paused";
    case SessionState::Reconfiguring:
      return "reconfiguring";
    case SessionState::Stopping:
      return "stopping";
    case SessionState::Stopped:
      return "stopped";
    case SessionState::Failed:
      return "failed";
  }
  return "unknown";
}

Result<std::vector<std::uint8_t>> encode_capabilities(
    const CapabilitySet& capabilities) {
  if (!detail::validate_capabilities_for_encode(capabilities)) {
    return Result<std::vector<std::uint8_t>>::failure(detail::local_error(
        ErrorCode::InvalidLocalArgument,
        "capabilities contain invalid tags or exceed eight items per category"));
  }

  std::vector<std::uint8_t> bytes;
  bytes.reserve(4 + capabilities.encoders.size() +
                capabilities.pixel_formats.size() +
                capabilities.resolutions.size() * 6);
  bytes.push_back(detail::kCapabilityEncodingVersion);
  bytes.push_back(static_cast<std::uint8_t>(capabilities.encoders.size()));
  for (const VideoEncoder encoder : capabilities.encoders) {
    bytes.push_back(static_cast<std::uint8_t>(encoder));
  }
  bytes.push_back(static_cast<std::uint8_t>(capabilities.pixel_formats.size()));
  for (const PixelFormat format : capabilities.pixel_formats) {
    bytes.push_back(static_cast<std::uint8_t>(format));
  }
  bytes.push_back(static_cast<std::uint8_t>(capabilities.resolutions.size()));
  for (const DisplayResolution& resolution : capabilities.resolutions) {
    detail::append_u16(bytes, resolution.width);
    detail::append_u16(bytes, resolution.height);
    detail::append_u16(bytes, resolution.refresh_hz);
  }
  return Result<std::vector<std::uint8_t>>::success(std::move(bytes));
}

Result<CapabilitySet> decode_capabilities(std::span<const std::uint8_t> bytes) {
  std::size_t offset = 0;
  if (bytes.size() < 4 ||
      bytes[offset++] != detail::kCapabilityEncodingVersion) {
    return Result<CapabilitySet>::failure(
        detail::wire_error(ErrorCode::InvalidControlPayload,
                           "capability body has an unsupported encoding"));
  }

  const std::uint8_t encoder_count = bytes[offset++];
  if (encoder_count > kMaxCapabilityItems ||
      offset + encoder_count > bytes.size()) {
    return Result<CapabilitySet>::failure(
        detail::wire_error(ErrorCode::InvalidControlPayload,
                           "capability encoder list is out of bounds"));
  }
  CapabilitySet capabilities;
  for (std::size_t index = 0; index < encoder_count; ++index) {
    const auto encoder = static_cast<VideoEncoder>(bytes[offset++]);
    if (!detail::has_valid_tags(std::vector<VideoEncoder>{encoder},
                                static_cast<std::uint8_t>(VideoEncoder::Hevc))) {
      return Result<CapabilitySet>::failure(
          detail::wire_error(ErrorCode::InvalidControlPayload,
                             "capability body contains an unknown encoder"));
    }
    capabilities.encoders.push_back(encoder);
  }

  if (offset >= bytes.size()) {
    return Result<CapabilitySet>::failure(
        detail::wire_error(ErrorCode::InvalidControlPayload,
                           "capability body is missing its pixel format list"));
  }
  const std::uint8_t format_count = bytes[offset++];
  if (format_count > kMaxCapabilityItems ||
      offset + format_count > bytes.size()) {
    return Result<CapabilitySet>::failure(
        detail::wire_error(ErrorCode::InvalidControlPayload,
                           "capability pixel format list is out of bounds"));
  }
  for (std::size_t index = 0; index < format_count; ++index) {
    const auto format = static_cast<PixelFormat>(bytes[offset++]);
    if (!detail::has_valid_tags(std::vector<PixelFormat>{format},
                                static_cast<std::uint8_t>(PixelFormat::Bgra8))) {
      return Result<CapabilitySet>::failure(detail::wire_error(
          ErrorCode::InvalidControlPayload,
          "capability body contains an unknown pixel format"));
    }
    capabilities.pixel_formats.push_back(format);
  }

  if (offset >= bytes.size()) {
    return Result<CapabilitySet>::failure(
        detail::wire_error(ErrorCode::InvalidControlPayload,
                           "capability body is missing its resolution list"));
  }
  const std::uint8_t resolution_count = bytes[offset++];
  if (resolution_count > kMaxCapabilityItems ||
      offset + resolution_count * 6U != bytes.size()) {
    return Result<CapabilitySet>::failure(
        detail::wire_error(ErrorCode::InvalidControlPayload,
                           "capability resolution list is out of bounds"));
  }
  for (std::size_t index = 0; index < resolution_count; ++index) {
    DisplayResolution resolution;
    resolution.width =
        static_cast<std::uint16_t>(detail::read_u16(bytes, offset));
    resolution.height =
        static_cast<std::uint16_t>(detail::read_u16(bytes, offset + 2));
    resolution.refresh_hz =
        static_cast<std::uint16_t>(detail::read_u16(bytes, offset + 4));
    offset += 6;
    if (resolution.width == 0 || resolution.height == 0 ||
        resolution.refresh_hz == 0) {
      return Result<CapabilitySet>::failure(detail::wire_error(
          ErrorCode::InvalidControlPayload,
          "capability body contains a zero display dimension"));
    }
    capabilities.resolutions.push_back(resolution);
  }
  return Result<CapabilitySet>::success(std::move(capabilities));
}

Result<std::vector<std::uint8_t>> encode_stream_profile(
    const StreamProfile& profile) {
  if (profile.encoder != VideoEncoder::H264 &&
      profile.encoder != VideoEncoder::Hevc) {
    return Result<std::vector<std::uint8_t>>::failure(
        detail::local_error(ErrorCode::InvalidLocalArgument,
                            "stream profile has an unknown encoder"));
  }
  if (profile.pixel_format != PixelFormat::Nv12 &&
      profile.pixel_format != PixelFormat::P010 &&
      profile.pixel_format != PixelFormat::Bgra8) {
    return Result<std::vector<std::uint8_t>>::failure(
        detail::local_error(ErrorCode::InvalidLocalArgument,
                            "stream profile has an unknown pixel format"));
  }
  if (!is_stream_profile_compatible(profile)) {
    return Result<std::vector<std::uint8_t>>::failure(detail::local_error(
        ErrorCode::InvalidLocalArgument,
        "stream profile P010 pixel format requires HEVC encoder"));
  }
  if (profile.resolution.width == 0 || profile.resolution.height == 0 ||
      profile.resolution.refresh_hz == 0) {
    return Result<std::vector<std::uint8_t>>::failure(
        detail::local_error(ErrorCode::InvalidLocalArgument,
                            "stream profile has a zero display dimension"));
  }

  std::vector<std::uint8_t> bytes;
  bytes.reserve(9);
  bytes.push_back(detail::kProfileEncodingVersion);
  bytes.push_back(static_cast<std::uint8_t>(profile.encoder));
  bytes.push_back(static_cast<std::uint8_t>(profile.pixel_format));
  detail::append_u16(bytes, profile.resolution.width);
  detail::append_u16(bytes, profile.resolution.height);
  detail::append_u16(bytes, profile.resolution.refresh_hz);
  return Result<std::vector<std::uint8_t>>::success(std::move(bytes));
}

Result<StreamProfile> decode_stream_profile(
    std::span<const std::uint8_t> bytes) {
  if (bytes.size() != 9 || bytes[0] != detail::kProfileEncodingVersion) {
    return Result<StreamProfile>::failure(
        detail::wire_error(ErrorCode::InvalidControlPayload,
                           "stream profile body has an unsupported encoding"));
  }
  StreamProfile profile;
  profile.encoder = static_cast<VideoEncoder>(bytes[1]);
  profile.pixel_format = static_cast<PixelFormat>(bytes[2]);
  profile.resolution.width =
      static_cast<std::uint16_t>(detail::read_u16(bytes, 3));
  profile.resolution.height =
      static_cast<std::uint16_t>(detail::read_u16(bytes, 5));
  profile.resolution.refresh_hz =
      static_cast<std::uint16_t>(detail::read_u16(bytes, 7));
  if ((profile.encoder != VideoEncoder::H264 &&
       profile.encoder != VideoEncoder::Hevc) ||
      (profile.pixel_format != PixelFormat::Nv12 &&
       profile.pixel_format != PixelFormat::P010 &&
       profile.pixel_format != PixelFormat::Bgra8) ||
      !is_stream_profile_compatible(profile) ||
      profile.resolution.width == 0 || profile.resolution.height == 0 ||
      profile.resolution.refresh_hz == 0) {
    return Result<StreamProfile>::failure(
        detail::wire_error(ErrorCode::InvalidControlPayload,
                           "stream profile contains an invalid value"));
  }
  return Result<StreamProfile>::success(profile);
}

Result<std::vector<std::uint8_t>> encode_stream_prepare_body(
    const StreamProfile& profile,
    const std::optional<HostCapabilities>& host_capabilities) {
  auto base = encode_stream_profile(profile);
  if (!base) {
    return base;
  }
  if (host_capabilities.has_value()) {
    auto& bytes = base.value();
    bytes.reserve(13);
    bytes.push_back(static_cast<std::uint8_t>(host_capabilities->host_os));
    bytes.push_back(
        static_cast<std::uint8_t>(host_capabilities->trackpad_backend));
    detail::append_u16(bytes, host_capabilities->input_capabilities);
  }
  return base;
}

Result<DecodedStreamPrepare> decode_stream_prepare_body(
    std::span<const std::uint8_t> bytes) {
  if (bytes.size() != 9 && bytes.size() != 13) {
    return Result<DecodedStreamPrepare>::failure(
        detail::wire_error(ErrorCode::InvalidControlPayload,
                           "stream prepare body has an unexpected size"));
  }
  const auto profile = decode_stream_profile(bytes.first(9));
  if (!profile) {
    return Result<DecodedStreamPrepare>::failure(profile.error());
  }
  DecodedStreamPrepare decoded;
  decoded.profile = profile.value();
  if (bytes.size() == 13) {
    HostCapabilities caps;
    caps.host_os = static_cast<HostOs>(bytes[9]);
    caps.trackpad_backend = static_cast<TrackpadBackend>(bytes[10]);
    caps.input_capabilities =
        static_cast<std::uint16_t>(detail::read_u16(bytes, 11));
    decoded.host_capabilities = caps;
  }
  return Result<DecodedStreamPrepare>::success(std::move(decoded));
}

}  // namespace deskmate::protocol
