#include "session_internal.hpp"

namespace deskmate::protocol {

using namespace detail;

struct HostSession::Impl final : EndpointCore {
  Impl(ByteIo& io, MonotonicClock& clock, HostSessionConfig config,
       HostBoundary* boundary)
      : EndpointCore(io, clock, config.limits, 0),
        config_(std::move(config)),
        boundary_(boundary),
        host_capabilities_(config_.host_capabilities),
        scheduler_(io, clock, config_.scheduler) {
    highest_config_id_ = config_.initial_config_id;
  }

  void start() {
    if (started()) {
      return;
    }
    if (!validate_limits(config_.limits) || config_.video_stream_id == 0 ||
        config_.initial_config_id == 0 || config_.protocol_revision == 0 ||
        !encode_capabilities(config_.capabilities)) {
      fail_with(SessionFailure::InvalidConfiguration, false);
      return;
    }
    mark_started(SessionState::AwaitingClientHello, SessionFailure::HelloTimeout);
  }

  void pump() override {
    if (pause_deadline_ns_.has_value() && now_ns() >= *pause_deadline_ns_) {
      expire_pause_grace();
      return;
    }
    retry_reconfiguration_commit_if_due();
    EndpointCore::pump();
    if (is_terminal() || state() == SessionState::Stopping ||
        state() == SessionState::Stopped) {
      if (state() == SessionState::Failed &&
          (failure() == SessionFailure::PeerDisconnected ||
           failure() == SessionFailure::PeerReconnect)) {
        // Keep priority outbound queue alive so PeerDisconnected/PeerReconnect
        // can finish flushing while USB OUT slots drain.
      } else {
        scheduler_.begin_stopping();
      }
    } else {
      scheduler_.pump();
      if (scheduler_.stopping()) {
        fail_with(SessionFailure::IoError, false);
      }
    }
  }

  void queue_outbound(std::vector<std::uint8_t> bytes) override {
    scheduler_.enqueue_priority(std::move(bytes));
  }

  void queue_low_priority_outbound(std::vector<std::uint8_t> bytes) override {
    scheduler_.enqueue_low_priority(std::move(bytes));
  }

  void flush_outbound() override { scheduler_.pump_priority(); }

  [[nodiscard]] static bool is_video_paused_work_mode(WorkMode mode) noexcept {
    return mode == WorkMode::KeyboardTrackpad ||
           mode == WorkMode::DrawingTablet;
  }

  [[nodiscard]] std::uint64_t heartbeat_interval_ns() const override {
    if (state() == SessionState::Streaming &&
        is_video_paused_work_mode(work_mode_)) {
      return kKeyboardTrackpadKeepaliveIntervalNs;
    }
    return kHeartbeatIntervalNs;
  }

  void process_control(const Header& header,
                       const ControlMessage& message) override {
    if (message.opcode == ControlOpcode::ProtocolError) {
      const auto failure = decode_failure_body(message.body);
      if (!failure.has_value()) {
        fail_with(SessionFailure::MalformedControlMessage, false);
      } else if (*failure == SessionFailure::PeerReconnect ||
                 *failure == SessionFailure::PeerDisconnected) {
        fail_with(*failure, false);
      } else if (state() == SessionState::Reconfiguring) {
        abort_reconfiguration(*failure, false);
      } else if (reconfiguration_.has_value() &&
                 reconfiguration_->phase == ReconfigurationPhase::Failed &&
                 message.config_id == reconfiguration_->config_id) {
        return;
      } else {
        fail_with(*failure, false);
      }
      return;
    }

    if (message.opcode == ControlOpcode::Heartbeat) {
      return;
    }
    if (message.opcode == ControlOpcode::PauseAck) {
      const auto active = negotiated_stream();
      if (state() == SessionState::Paused && active.has_value() &&
          message.config_id == active->config_id) {
        pause_acknowledged_ = true;
        return;
      }
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    if (message.opcode == ControlOpcode::SetWorkMode) {
      handle_set_work_mode(header, message);
      return;
    }
    if (message.opcode == ControlOpcode::SetStreamQuality) {
      handle_set_stream_quality(header, message);
      return;
    }
    if (is_touch_bar_opcode(message.opcode)) {
      handle_touch_bar_control(message);
      return;
    }
    if (message.opcode == ControlOpcode::ClipboardSync) {
      handle_clipboard_sync(message);
      return;
    }
    if (message.opcode == ControlOpcode::MicControl) {
      handle_mic_control_impl(header, message);
      return;
    }
    if (message.opcode == ControlOpcode::SetColorProfile) {
      handle_set_color_profile_impl(header, message);
      return;
    }
    if (message.opcode == ControlOpcode::LanVideoConfig) {
      handle_lan_video_config_impl(header, message);
      return;
    }
    if (message.opcode == ControlOpcode::LanTransportFeedback) {
      handle_lan_transport_feedback_impl(header, message);
      return;
    }
    if (message.opcode == ControlOpcode::TextInput) {
      handle_text_input(message);
      return;
    }
    if (message.opcode == ControlOpcode::SessionReadiness) {
      handle_session_readiness(header, message);
      return;
    }
    if (message.opcode == ControlOpcode::InputShareControl) {
      handle_input_share_control(header, message);
      return;
    }
    if (message.opcode == ControlOpcode::RequestIdr) {
      const auto recovery_id = decode_recovery_id(message.body);
      const auto stream = negotiated_stream();
      if (!recovery_id || header.video_stream_id == 0) {
        fail_with(SessionFailure::UnexpectedMessage, true);
        return;
      }
      const bool matches_current =
          stream.has_value() &&
          header.video_stream_id == stream->video_stream_id;
      const bool matches_retired =
          retired_video_stream_ids_.count(header.video_stream_id) != 0;
      const bool matches_pending =
          pending_video_stream_id_.has_value() &&
          header.video_stream_id == *pending_video_stream_id_;
      // In-flight RequestIdr arriving while the Host is reconfiguring (e.g.
      // NV12 -> P010 color profile switch over LAN), paused, or right after
      // switching to a newer video_stream_id must be ignored instead of
      // tearing down the session with UnexpectedMessage: the reconfiguration
      // or resume path will emit a fresh IDR for the active stream.
      if (state() == SessionState::Reconfiguring ||
          state() == SessionState::Paused) {
        if (matches_current || matches_retired || matches_pending) {
          return;
        }
        fail_with(SessionFailure::UnexpectedMessage, true);
        return;
      }
      if (state() == SessionState::Streaming && matches_retired) {
        return;
      }
      if (state() != SessionState::Streaming || !matches_current) {
        fail_with(SessionFailure::UnexpectedMessage, true);
        return;
      }
      scheduler_.request_idr_from_peer(recovery_id.value());
      return;
    }
    if (message.opcode == ControlOpcode::StreamCommitted &&
        negotiated_stream().has_value() &&
        message.config_id == negotiated_stream()->config_id &&
        header.video_stream_id == negotiated_stream()->video_stream_id) {
      const auto duplicate_stream_id = decode_stream_id_prefix(message.body);
      if (duplicate_stream_id.has_value() &&
          *duplicate_stream_id == negotiated_stream()->video_stream_id) {
        return;
      }
    }
    if (reconfiguration_.has_value() &&
        reconfiguration_->phase == ReconfigurationPhase::Failed &&
        message.config_id == reconfiguration_->config_id &&
        (message.opcode == ControlOpcode::StreamReady ||
         message.opcode == ControlOpcode::StreamCommitted)) {
      return;
    }
    if (reconfiguration_.has_value() &&
        reconfiguration_->phase == ReconfigurationPhase::Completed &&
        message.config_id == reconfiguration_->config_id &&
        message.opcode == ControlOpcode::StreamReady) {
      return;
    }

    if (message.opcode == ControlOpcode::StreamReady &&
        state() == SessionState::AwaitingCommitted) {
      const auto ready_profile = decode_stream_profile(message.body);
      if (header.video_stream_id != 0 ||
          message.config_id != config_.initial_config_id ||
          !prepared_profile_.has_value() || !ready_profile ||
          !(ready_profile.value() == *prepared_profile_)) {
        fail_with(SessionFailure::UnexpectedMessage, true);
      }
      return;
    }
    if (state() == SessionState::Reconfiguring) {
      if (message.opcode == ControlOpcode::StreamReady) {
        handle_reconfiguration_ready(header, message);
      } else if (message.opcode == ControlOpcode::StreamCommitted) {
        handle_reconfiguration_committed(header, message);
      } else {
        fail_with(SessionFailure::UnexpectedMessage, true);
      }
      return;
    }

    switch (state()) {
      case SessionState::AwaitingClientHello:
        handle_client_hello(header, message);
        return;
      case SessionState::AwaitingReady:
        handle_stream_ready(header, message);
        return;
      case SessionState::AwaitingCommitted:
        handle_stream_committed(header, message);
        return;
      default:
        fail_with(SessionFailure::UnexpectedMessage, true);
        return;
    }
  }

  void process_video(const Header&, std::vector<std::uint8_t>,
                     std::optional<std::uint32_t>) override {
    fail_with(SessionFailure::UnexpectedMessage, true);
  }

  void process_input(const Header& header,
                     std::span<const std::uint8_t> payload) override {
    if (state() != SessionState::Streaming) {
      return;
    }
    if (!negotiated_stream().has_value() ||
        header.video_stream_id != negotiated_stream()->video_stream_id) {
      return;
    }
    if (!input_injection_intent_) {
      return;
    }
    if (is_pen_input_payload(payload)) {
      const auto decoded = decode_pen_input_payload(payload);
      if (!decoded) {
        return;
      }
      PenInputEvent event = decoded.value();
      event.timestamp_us = header.timestamp_us;
      pen_input_events_.push_back(event);
      if (pen_input_events_.size() > kMaxQueuedInputEvents) {
        pen_input_events_.erase(pen_input_events_.begin());
        ++pen_input_events_dropped_;
      }
      return;
    }
    const auto decoded = decode_input_payload(payload);
    if (!decoded) {
      return;
    }
    InputEvent event = decoded.value();
    event.timestamp_us = header.timestamp_us;
    input_events_.push_back(event);
    input_event_seqs_.push_back(++next_input_rx_seq_);
    if (input_events_.size() > kMaxQueuedInputEvents) {
      input_events_.erase(input_events_.begin());
      input_event_seqs_.erase(input_event_seqs_.begin());
      ++input_events_dropped_;
    }
  }

  std::vector<InputEvent> take_input_events() {
    std::vector<InputEvent> events;
    events.swap(input_events_);
    input_event_seqs_.clear();
    return events;
  }

  std::vector<PenInputEvent> take_pen_input_events() {
    std::vector<PenInputEvent> events;
    events.swap(pen_input_events_);
    return events;
  }

  SessionCommandStatus send_tablet_target_info(
      const TabletTargetInfoMessage& info) {
    if (is_terminal() || state() != SessionState::Streaming ||
        !negotiated_stream().has_value()) {
      return SessionCommandStatus::InvalidState;
    }
    const auto body = encode_tablet_target_info(info);
    if (!body) {
      return SessionCommandStatus::InvalidArgument;
    }
    tablet_target_info_ = info;
    queue_control(ControlOpcode::TabletTargetInfo, 0,
                  negotiated_stream()->config_id, body.value(), 0);
    return SessionCommandStatus::Ok;
  }

  [[nodiscard]] const std::optional<TabletTargetInfoMessage>&
  tablet_target_info() const {
    return tablet_target_info_;
  }

  void handle_touch_bar_control(const ControlMessage& message) {
    if (state() != SessionState::Streaming) {
      return;
    }
    constexpr std::size_t kMaxQueuedTouchBarMessages = 64;
    if (received_touch_bar_messages_.size() >= kMaxQueuedTouchBarMessages) {
      received_touch_bar_messages_.erase(received_touch_bar_messages_.begin());
    }
    received_touch_bar_messages_.push_back(
        ReceivedTouchBarMessage{message.opcode, message.body});
  }

  SessionCommandStatus send_touch_bar_message(
      ControlOpcode opcode, std::span<const std::uint8_t> body) {
    if (is_terminal() || state() != SessionState::Streaming ||
        !negotiated_stream().has_value()) {
      return SessionCommandStatus::InvalidState;
    }
    if (!is_touch_bar_opcode(opcode) || body.size() > kMaxNonVideoPayload - 10) {
      return SessionCommandStatus::InvalidArgument;
    }
    queue_control(opcode, 0, negotiated_stream()->config_id,
                  std::vector<std::uint8_t>(body.begin(), body.end()), 0);
    return SessionCommandStatus::Ok;
  }

  std::vector<ReceivedTouchBarMessage> take_touch_bar_messages() {
    std::vector<ReceivedTouchBarMessage> messages;
    messages.swap(received_touch_bar_messages_);
    return messages;
  }

  [[nodiscard]] bool peer_supports_clipboard_sync() const {
    return peer_supports_clipboard_sync_;
  }

  [[nodiscard]] bool clipboard_sync_negotiated() const {
    return peer_supports_clipboard_sync_ &&
           ((host_capabilities_.input_capabilities & kInputCapClipboardSync) !=
            0);
  }

  void handle_text_input(const ControlMessage& message) {
    if (state() != SessionState::Streaming || !input_injection_intent_ ||
        (host_capabilities_.input_capabilities & kInputCapTextInput) == 0) {
      return;
    }
    auto decoded = decode_text_input(message.body);
    if (!decoded) {
      return;
    }
    if (text_input_messages_.size() >= kMaxQueuedTextInputMessages) {
      text_input_messages_.erase(text_input_messages_.begin());
      text_input_seqs_.erase(text_input_seqs_.begin());
      ++text_input_messages_dropped_;
    }
    text_input_messages_.push_back(std::move(decoded.value()));
    text_input_seqs_.push_back(++next_input_rx_seq_);
  }

  std::vector<TextInputMessage> take_text_input_messages() {
    text_input_seqs_.clear();
    return std::exchange(text_input_messages_, {});
  }

  std::vector<OrderedHostInputItem> take_ordered_input_and_text() {
    std::vector<OrderedHostInputItem> out;
    out.reserve(input_events_.size() + text_input_messages_.size());
    std::size_t in_idx = 0;
    std::size_t tx_idx = 0;
    while (in_idx < input_events_.size() && tx_idx < text_input_messages_.size()) {
      const std::uint64_t in_seq =
          in_idx < input_event_seqs_.size() ? input_event_seqs_[in_idx] : 0;
      const std::uint64_t tx_seq =
          tx_idx < text_input_seqs_.size() ? text_input_seqs_[tx_idx] : 0;
      OrderedHostInputItem item{};
      if (in_seq <= tx_seq) {
        item.seq = in_seq;
        item.is_text = false;
        item.input = input_events_[in_idx++];
      } else {
        item.seq = tx_seq;
        item.is_text = true;
        item.text = std::move(text_input_messages_[tx_idx++]);
      }
      out.push_back(std::move(item));
    }
    while (in_idx < input_events_.size()) {
      OrderedHostInputItem item{};
      item.seq = in_idx < input_event_seqs_.size() ? input_event_seqs_[in_idx] : 0;
      item.is_text = false;
      item.input = input_events_[in_idx++];
      out.push_back(std::move(item));
    }
    while (tx_idx < text_input_messages_.size()) {
      OrderedHostInputItem item{};
      item.seq = tx_idx < text_input_seqs_.size() ? text_input_seqs_[tx_idx] : 0;
      item.is_text = true;
      item.text = std::move(text_input_messages_[tx_idx++]);
      out.push_back(std::move(item));
    }
    input_events_.clear();
    input_event_seqs_.clear();
    text_input_messages_.clear();
    text_input_seqs_.clear();
    return out;
  }

  [[nodiscard]] std::uint64_t text_input_messages_dropped() const {
    return text_input_messages_dropped_;
  }

  [[nodiscard]] bool peer_supports_readiness_feedback() const {
    return peer_supports_readiness_feedback_;
  }

  [[nodiscard]] bool readiness_feedback_negotiated() const {
    return peer_supports_readiness_feedback_ &&
           (host_capabilities_.input_capabilities &
            kInputCapReadinessFeedback) != 0;
  }

  [[nodiscard]] bool peer_supports_input_share() const {
    return peer_supports_input_share_;
  }

  [[nodiscard]] bool input_share_negotiated() const {
    return peer_supports_input_share_ &&
           (host_capabilities_.input_capabilities & kInputCapInputShare) != 0;
  }

  void handle_session_readiness(const Header& header,
                                const ControlMessage& message) {
    if (header.video_stream_id != 0 || !readiness_feedback_negotiated()) {
      return;
    }
    auto decoded = decode_session_readiness(message.body);
    if (!decoded) {
      return;
    }
    if (readiness_messages_.size() >= kMaxQueuedReadinessMessages) {
      readiness_messages_.erase(readiness_messages_.begin());
    }
    readiness_messages_.push_back(std::move(decoded.value()));
  }

  SessionCommandStatus send_session_readiness(
      const SessionReadinessMessage& message) {
    if (is_terminal() || !negotiated_stream().has_value() ||
        !readiness_feedback_negotiated()) {
      return SessionCommandStatus::InvalidState;
    }
    if (state() != SessionState::Streaming &&
        state() != SessionState::AwaitingFirstIdr &&
        state() != SessionState::Reconfiguring &&
        state() != SessionState::Paused) {
      return SessionCommandStatus::InvalidState;
    }
    const auto encoded = encode_session_readiness(message);
    if (!encoded) {
      return SessionCommandStatus::InvalidArgument;
    }
    queue_control(ControlOpcode::SessionReadiness, 0,
                  negotiated_stream()->config_id, encoded.value(), 0);
    return SessionCommandStatus::Ok;
  }

  std::vector<SessionReadinessMessage> take_session_readiness_messages() {
    return std::exchange(readiness_messages_, {});
  }

  void handle_input_share_control(const Header& header,
                                  const ControlMessage& message) {
    if (header.video_stream_id != 0 || !input_share_negotiated()) {
      return;
    }
    auto decoded = decode_input_share_control(message.body);
    if (!decoded) {
      return;
    }
    if (input_share_control_messages_.size() >=
        kMaxQueuedInputShareControlMessages) {
      input_share_control_messages_.erase(
          input_share_control_messages_.begin());
    }
    input_share_control_messages_.push_back(std::move(decoded.value()));
  }

  SessionCommandStatus send_input_share_control(
      const InputShareControlMessage& message) {
    if (is_terminal() || !negotiated_stream().has_value() ||
        !input_share_negotiated()) {
      return SessionCommandStatus::InvalidState;
    }
    if (state() != SessionState::Streaming &&
        state() != SessionState::AwaitingFirstIdr &&
        state() != SessionState::Reconfiguring &&
        state() != SessionState::Paused) {
      return SessionCommandStatus::InvalidState;
    }
    const auto encoded = encode_input_share_control(message);
    if (!encoded) {
      return SessionCommandStatus::InvalidArgument;
    }
    queue_control(ControlOpcode::InputShareControl, 0,
                  negotiated_stream()->config_id, encoded.value(), 0);
    return SessionCommandStatus::Ok;
  }

  std::vector<InputShareControlMessage> take_input_share_control_messages() {
    return std::exchange(input_share_control_messages_, {});
  }

  void handle_clipboard_sync(const ControlMessage& message) {
    const std::uint32_t config_id =
        negotiated_stream().has_value() ? negotiated_stream()->config_id : 0;
    handle_clipboard_sync_impl(message, clipboard_sync_negotiated(), config_id);
  }

  ClipboardSendStatus send_clipboard_text(std::string_view utf8) {
    const std::uint32_t config_id =
        negotiated_stream().has_value() ? negotiated_stream()->config_id : 0;
    return send_clipboard_text_impl(utf8, clipboard_sync_negotiated(),
                                    config_id);
  }

  std::vector<ReceivedClipboardText> take_clipboard_texts() {
    return take_clipboard_texts_impl();
  }

  SessionCommandStatus send_color_profile(const ColorProfileMessage& message) {
    const std::uint32_t config_id =
        negotiated_stream().has_value() ? negotiated_stream()->config_id : 0;
    return send_color_profile_impl(message, config_id);
  }

  std::vector<ColorProfileMessage> take_color_profile_messages() {
    return take_color_profile_messages_impl();
  }

  [[nodiscard]] ColorProfileMessage color_profile() const {
    return color_profile_impl();
  }

  [[nodiscard]] std::uint64_t color_profile_revision() const {
    return color_profile_revision_impl();
  }

  SessionCommandStatus send_mic_control(const MicControlMessage& message) {
    const std::uint32_t config_id =
        negotiated_stream().has_value() ? negotiated_stream()->config_id : 0;
    return send_mic_control_impl(message, config_id);
  }

  std::vector<MicControlMessage> take_mic_control_messages() {
    return take_mic_control_messages_impl();
  }

  SessionCommandStatus send_lan_video_config(
      const LanVideoConfigMessage& message) {
    const std::uint32_t config_id =
        negotiated_stream().has_value() ? negotiated_stream()->config_id : 0;
    return send_lan_video_config_impl(message, config_id);
  }

  std::vector<LanVideoConfigMessage> take_lan_video_config_messages() {
    return take_lan_video_config_messages_impl();
  }

  [[nodiscard]] const std::optional<LanVideoConfigMessage>& lan_video_config()
      const {
    return lan_video_config_impl();
  }

  [[nodiscard]] std::uint64_t lan_video_config_revision() const {
    return lan_video_config_revision_impl();
  }

  SessionCommandStatus send_lan_transport_feedback(
      const LanTransportFeedbackMessage& message) {
    const std::uint32_t config_id =
        negotiated_stream().has_value() ? negotiated_stream()->config_id : 0;
    return send_lan_transport_feedback_impl(message, config_id);
  }

  std::vector<LanTransportFeedbackMessage>
  take_lan_transport_feedback_messages() {
    return take_lan_transport_feedback_messages_impl();
  }

  [[nodiscard]] const std::optional<LanTransportFeedbackMessage>&
  last_lan_transport_feedback() const {
    return last_lan_transport_feedback_impl();
  }

  void process_audio(const Header& header,
                     std::span<const std::uint8_t> payload) override {
    if (state() != SessionState::Streaming &&
        state() != SessionState::Reconfiguring) {
      return;
    }
    if (session_nonce() == 0 || header.session_nonce != session_nonce()) {
      return;
    }
    const auto decoded = decode_audio_payload(payload);
    if (!decoded || (decoded.value().flags & kAudioFlagUplinkMic) == 0) {
      return;
    }
    if (received_uplink_audio_frames_.size() >= kMaxQueuedAudioFrames) {
      received_uplink_audio_frames_.erase(received_uplink_audio_frames_.begin());
    }
    received_uplink_audio_frames_.push_back(
        ReceivedAudioFrame{header, std::move(decoded.value())});
  }

  std::vector<ReceivedAudioFrame> take_uplink_audio_frames() {
    return std::exchange(received_uplink_audio_frames_, {});
  }

  void process_clock(const Header& header,
                     std::span<const std::uint8_t> payload) override {
    const auto message = decode_clock_message(payload);
    if (!message) {
      return;
    }
    if (message.value().kind == ClockMessageKind::Request) {
      const std::uint64_t t1_ns = now_ns();
      const std::uint64_t t2_ns = now_ns();
      queue_clock(
          ClockMessage{ClockMessageKind::Response, message.value().t0_ns, t1_ns,
                       t2_ns},
          header.seq);
      return;
    }
    if (message.value().kind != ClockMessageKind::Response) {
      return;
    }
    const auto pending = std::find_if(
        pending_clock_requests_.begin(), pending_clock_requests_.end(),
        [&header](const PendingClockRequest& request) {
          return request.seq == header.seq;
        });
    if (pending == pending_clock_requests_.end()) {
      return;
    }
    const bool observed = clock_estimator_.observe(ClockSample{
        pending->t0_ns, message.value().t1_ns, message.value().t2_ns,
        now_ns()});
    (void)observed;
    pending_clock_requests_.erase(pending);
  }

  VideoSendStatus send_video_frame(std::span<const std::uint8_t> payload,
                                   std::uint64_t timestamp_us, bool keyframe) {
    if (is_terminal()) {
      return VideoSendStatus::SessionFailed;
    }
    if (state() == SessionState::Stopping) {
      return VideoSendStatus::Stopping;
    }
    if (video_state_ == HostVideoState::RecordingPermissionRevoked ||
        video_state_ == HostVideoState::DisplayError ||
        video_state_ == HostVideoState::Sleeping) {
      return VideoSendStatus::VideoUnavailable;
    }
    if (state() == SessionState::Paused ||
        is_video_paused_work_mode(work_mode_)) {
      return VideoSendStatus::Paused;
    }
    if (pause_after_reconfiguration_) {
      return VideoSendStatus::Paused;
    }
    if (state() == SessionState::Reconfiguring && resuming_ &&
        !pending_committed_stream_.has_value()) {
      return VideoSendStatus::Paused;
    }
    if ((state() != SessionState::Streaming &&
         state() != SessionState::Reconfiguring) ||
        !negotiated_stream().has_value()) {
      return VideoSendStatus::NotStreaming;
    }
    if (payload.empty()) {
      return VideoSendStatus::EmptyPayload;
    }
    if (!sent_initial_idr_ && !keyframe) {
      return VideoSendStatus::IdrRequired;
    }

    VideoFrameToSend frame;
    frame.session_nonce = session_nonce();
    frame.video_stream_id =
        pending_committed_stream_.has_value()
            ? pending_committed_stream_->video_stream_id
            : negotiated_stream()->video_stream_id;
    frame.seq = next_video_seq();
    frame.timestamp_us = timestamp_us;
    frame.flags = keyframe ? kFlagKeyFrame : 0;
    frame.payload.assign(payload.begin(), payload.end());
    const SchedulerQueueStatus queued = scheduler_.enqueue_video_frame(
        std::move(frame), config_.limits.video_fragment_payload);
    switch (queued) {
      case SchedulerQueueStatus::Queued:
        if (keyframe) {
          sent_initial_idr_ = true;
        }
        return VideoSendStatus::Sent;
      case SchedulerQueueStatus::IdrRequired:
        return VideoSendStatus::IdrRequired;
      case SchedulerQueueStatus::InvalidArgument:
        return VideoSendStatus::InvalidArgument;
      case SchedulerQueueStatus::Stopped:
        return state() == SessionState::Stopping
                   ? VideoSendStatus::Stopping
                   : VideoSendStatus::SessionFailed;
    }
    return VideoSendStatus::InvalidArgument;
  }

  AudioSendStatus send_audio_frame(const AudioFrame& frame,
                                   std::uint64_t timestamp_us) {
    if (is_terminal()) {
      return AudioSendStatus::SessionFailed;
    }
    if (state() == SessionState::Stopping) {
      return AudioSendStatus::Stopping;
    }
    if (state() == SessionState::Paused) {
      return AudioSendStatus::Paused;
    }
    if ((state() != SessionState::Streaming &&
         state() != SessionState::Reconfiguring) ||
        session_nonce() == 0) {
      return AudioSendStatus::NotStreaming;
    }
    if (frame.data.empty()) {
      return AudioSendStatus::EmptyPayload;
    }
    if ((frame.flags & kAudioFlagUplinkMic) != 0) {
      return AudioSendStatus::InvalidArgument;
    }
    const auto payload = encode_audio_payload(frame);
    if (!payload) {
      return AudioSendStatus::InvalidArgument;
    }
    Packet packet;
    packet.header.type = static_cast<std::uint8_t>(MessageType::Audio);
    packet.header.session_nonce = session_nonce();
    packet.header.video_stream_id = 0;
    packet.header.seq = next_audio_seq();
    packet.header.timestamp_us = timestamp_us;
    packet.header.payload_len =
        static_cast<std::uint32_t>(payload.value().size());
    packet.payload = payload.value();
    const auto encoded = encode_packet(packet);
    if (!encoded) {
      return AudioSendStatus::InvalidArgument;
    }
    scheduler_.enqueue_audio_packet(std::move(encoded.value()));
    return AudioSendStatus::Sent;
  }

  [[nodiscard]] const std::optional<SchedulerIdrRequest>& pending_idr_request()
      const {
    return scheduler_.idr_request();
  }
  [[nodiscard]] bool acknowledge_external_recovery_idr(
      std::uint32_t recovery_id) {
    if (is_terminal() || state() != SessionState::Streaming) {
      return false;
    }
    return scheduler_.acknowledge_external_idr(recovery_id);
  }
  [[nodiscard]] const std::optional<SchedulerRecoveryCompletion>&
  last_recovery_completion() const {
    return scheduler_.last_recovery_completion();
  }
  [[nodiscard]] SchedulerRecoveryStats recovery_stats() const {
    return scheduler_.recovery_stats();
  }
  [[nodiscard]] SchedulerOutputStats output_stats() const {
    return scheduler_.output_stats();
  }
  [[nodiscard]] std::size_t pending_recovery_count() const {
    return scheduler_.pending_recovery_count();
  }
  [[nodiscard]] std::vector<SchedulerRecoveryRecord> recovery_records() const {
    return scheduler_.recovery_records();
  }

  [[nodiscard]] bool has_pending_output() const { return !scheduler_.idle(); }

  [[nodiscard]] std::size_t pending_video_bytes() const {
    return scheduler_.pending_video_bytes();
  }

  SessionCommandStatus pause() {
    if (state() != SessionState::Streaming || !negotiated_stream().has_value()) {
      if (state() == SessionState::Paused) {
        return SessionCommandStatus::Duplicate;
      }
      return SessionCommandStatus::InvalidState;
    }
    begin_pause(true);
    return SessionCommandStatus::Ok;
  }

  SessionCommandStatus resume(const StreamProfile& profile,
                              std::uint32_t config_id,
                              std::uint32_t video_stream_id) {
    if (reconfiguration_.has_value() &&
        reconfiguration_->config_id == config_id) {
      if (last_attempt_profile_.has_value() &&
          *last_attempt_profile_ == profile &&
          last_attempt_video_stream_id_ == video_stream_id) {
        return SessionCommandStatus::Duplicate;
      }
      return SessionCommandStatus::InvalidArgument;
    }
    if (state() != SessionState::Paused || !negotiated_stream().has_value()) {
      return SessionCommandStatus::InvalidState;
    }
    if (display_error_ || screen_locked_ ||
        video_state_ == HostVideoState::RecordingPermissionRevoked ||
        video_state_ == HostVideoState::Sleeping) {
      return SessionCommandStatus::DisplayUnavailable;
    }
    if (config_id == 0 || video_stream_id == 0 ||
        config_id <= highest_config_id_ ||
        video_stream_id == negotiated_stream()->video_stream_id ||
        !host_allows_profile(profile)) {
      return SessionCommandStatus::InvalidArgument;
    }

    pending_profile_ = profile;
    pending_config_id_ = config_id;
    pending_video_stream_id_ = video_stream_id;
    scheduler_.clear_started_video_streams();
    reconfiguration_ack_retry_ns_.reset();
    last_attempt_profile_ = profile;
    last_attempt_video_stream_id_ = video_stream_id;
    resuming_ = true;
    pause_after_reconfiguration_ = false;
    reconfiguration_return_state_ = SessionState::Paused;
    pause_acknowledged_ = false;
    highest_config_id_ = config_id;
    reconfiguration_ = ReconfigurationStatus{
        config_id, ReconfigurationPhase::AwaitingReady, std::nullopt, true};
    transition(SessionState::Reconfiguring, SessionFailure::ReadyTimeout);
    queue_control(ControlOpcode::Resume, 0, config_id, {}, 0);
    const auto body = encode_stream_profile(profile);
    if (!body) {
      fail_with(SessionFailure::InvalidConfiguration, true);
      return SessionCommandStatus::InvalidArgument;
    }
    queue_control(ControlOpcode::StreamPrepare, config_.protocol_revision,
                  config_id, body.value(), 0);
    return SessionCommandStatus::Ok;
  }

  SessionCommandStatus handle_host_event(HostEvent event) {
    switch (event) {
      case HostEvent::ScreenLocked:
        if (screen_locked_) {
          return SessionCommandStatus::Duplicate;
        }
        screen_locked_ = true;
        pause_deadline_ns_.reset();
        set_capture_intent(false);
        set_input_intent(false);
        begin_pause(false);
        refresh_states();
        return SessionCommandStatus::Ok;
      case HostEvent::ScreenUnlocked:
        if (!screen_locked_) {
          return SessionCommandStatus::Duplicate;
        }
        screen_locked_ = false;
        resume_required_ = state() == SessionState::Paused;
        refresh_states();
        return SessionCommandStatus::Ok;
      case HostEvent::AccessibilityPermissionRevoked:
        if (accessibility_revoked_) {
          return SessionCommandStatus::Duplicate;
        }
        accessibility_revoked_ = true;
        set_input_intent(false);
        refresh_states();
        return SessionCommandStatus::Ok;
      case HostEvent::ScreenRecordingPermissionRevoked:
        if (screen_recording_revoked_) {
          return SessionCommandStatus::Duplicate;
        }
        screen_recording_revoked_ = true;
        set_capture_intent(false);
        refresh_states();
        return SessionCommandStatus::Ok;
      case HostEvent::DisplayError:
        if (display_error_) {
          return SessionCommandStatus::Duplicate;
        }
        display_error_ = true;
        pause_deadline_ns_.reset();
        set_capture_intent(false);
        set_input_intent(false);
        destroy_extended_display();
        if (state() == SessionState::Streaming ||
            state() == SessionState::Reconfiguring) {
          if (state() == SessionState::Reconfiguring) {
            if (can_defer_reconfiguration_pause()) {
              pause_after_reconfiguration_ = true;
              scheduler_.discard_unstarted_video_frames();
              refresh_states();
            } else {
              abort_reconfiguration(SessionFailure::DisplayError, false);
            }
          }
          if (state() == SessionState::Streaming &&
              negotiated_stream().has_value()) {
            begin_pause(false);
          }
        }
        refresh_states();
        return SessionCommandStatus::Ok;
      case HostEvent::WillSleep:
        if (sleeping_) {
          return SessionCommandStatus::Duplicate;
        }
        sleeping_ = true;
        pause_deadline_ns_.reset();
        set_capture_intent(false);
        set_input_intent(false);
        refresh_states();
        request_stop();
        complete_stop();
        record_failure(SessionFailure::SystemSleep);
        return SessionCommandStatus::Ok;
    }
    return SessionCommandStatus::InvalidArgument;
  }

  [[nodiscard]] HostVideoState video_state() const { return video_state_; }
  [[nodiscard]] HostInputState input_state() const { return input_state_; }
  [[nodiscard]] bool extended_display_present() const {
    return extended_display_present_;
  }

  void request_disconnect() {
    if (is_terminal() || state() == SessionState::Stopping) {
      return;
    }
    received_uplink_audio_frames_.clear();
    clear_v120_control_state();
    scheduler_.discard_pending_video_frames();
    scheduler_.discard_pending_audio_packets();
    scheduler_.discard_pending_low_priority_packets();
    fail_with(SessionFailure::PeerDisconnected, true);
  }

  void request_stop() {
    if (is_terminal() || state() == SessionState::Stopping) {
      return;
    }
    transition(SessionState::Stopping, std::nullopt);
    end_liveness();
    pause_deadline_ns_.reset();
    reconfiguration_ack_retry_ns_.reset();
    set_capture_intent(false);
    set_input_intent(false);
    scheduler_.begin_stopping();
    cancel_pending_io();
    refresh_states();
  }

  void complete_stop() {
    if (state() != SessionState::Stopping) {
      return;
    }
    if (boundary_ != nullptr) {
      boundary_->drain_callbacks();
    }
    if (pending_config_id_.has_value()) {
      reconfiguration_ = ReconfigurationStatus{
          *pending_config_id_, ReconfigurationPhase::Failed,
          SessionFailure::UnexpectedMessage, resuming_};
      pending_config_id_.reset();
      pending_video_stream_id_.reset();
      pending_profile_.reset();
      resuming_ = false;
    }
    reconfiguration_ack_retry_ns_.reset();
    destroy_extended_display();
    received_uplink_audio_frames_.clear();
    clear_clipboard_state();
    clear_v120_control_state();
    transition(SessionState::Stopped, std::nullopt);
    refresh_states();
  }

  SessionCommandStatus reconfigure(const StreamProfile& profile,
                                   std::uint32_t config_id,
                                   std::uint32_t video_stream_id) {
    if (reconfiguration_.has_value() &&
        reconfiguration_->config_id == config_id) {
      if (last_attempt_profile_.has_value() &&
          *last_attempt_profile_ == profile &&
          last_attempt_video_stream_id_ == video_stream_id) {
        return SessionCommandStatus::Duplicate;
      }
      return SessionCommandStatus::InvalidArgument;
    }
    if (state() == SessionState::Reconfiguring) {
      if (pending_config_id_ == config_id &&
          pending_video_stream_id_ == video_stream_id &&
          pending_profile_.has_value() && *pending_profile_ == profile) {
        return SessionCommandStatus::Duplicate;
      }
      return SessionCommandStatus::InvalidState;
    }
    if (state() != SessionState::Streaming || !negotiated_stream().has_value()) {
      return SessionCommandStatus::InvalidState;
    }
    if (config_id == negotiated_stream()->config_id &&
        video_stream_id == negotiated_stream()->video_stream_id &&
        profile == negotiated_stream()->profile) {
      return SessionCommandStatus::Duplicate;
    }
    if (config_id == 0 || video_stream_id == 0 ||
        config_id <= highest_config_id_ ||
        video_stream_id == negotiated_stream()->video_stream_id ||
        !host_allows_profile(profile)) {
      return SessionCommandStatus::InvalidArgument;
    }

    pending_profile_ = profile;
    pending_config_id_ = config_id;
    pending_video_stream_id_ = video_stream_id;
    scheduler_.clear_started_video_streams();
    reconfiguration_ack_retry_ns_.reset();
    last_attempt_profile_ = profile;
    last_attempt_video_stream_id_ = video_stream_id;
    resuming_ = false;
    pause_after_reconfiguration_ = false;
    reconfiguration_return_state_ = SessionState::Streaming;
    highest_config_id_ = config_id;
    reconfiguration_ = ReconfigurationStatus{
        config_id, ReconfigurationPhase::AwaitingReady, std::nullopt, false};
    transition(SessionState::Reconfiguring, SessionFailure::ReadyTimeout);
    const auto body = encode_stream_profile(profile);
    if (!body) {
      abort_reconfiguration(SessionFailure::InvalidConfiguration, false);
      return SessionCommandStatus::InvalidArgument;
    }
    queue_control(ControlOpcode::StreamPrepare, config_.protocol_revision,
                  config_id, body.value(), 0);
    return SessionCommandStatus::Ok;
  }

  [[nodiscard]] bool cancel_pending_reconfiguration() {
    if (state() != SessionState::Reconfiguring || !reconfiguration_.has_value() ||
        reconfiguration_->phase != ReconfigurationPhase::AwaitingFirstIdr ||
        !pending_config_id_.has_value()) {
      return false;
    }
    abort_reconfiguration(SessionFailure::PrepareFailed, true);
    return state() == SessionState::Streaming;
  }

  [[nodiscard]] const std::optional<ReconfigurationStatus>& reconfiguration()
      const {
    return reconfiguration_;
  }

  [[nodiscard]] bool capture_encoding_intent() const {
    return capture_encoding_intent_;
  }
  [[nodiscard]] bool input_injection_intent() const {
    return input_injection_intent_;
  }
  [[nodiscard]] bool pause_acknowledged() const { return pause_acknowledged_; }

  SessionCommandStatus request_clock_sync() {
    if (session_nonce() == 0 || is_terminal() ||
        state() == SessionState::Stopping || state() == SessionState::Idle ||
        state() == SessionState::AwaitingClientHello) {
      return SessionCommandStatus::InvalidState;
    }
    if (pending_clock_requests_.size() >= 8) {
      pending_clock_requests_.erase(pending_clock_requests_.begin());
    }
    const std::uint64_t t0_ns = now_ns();
    const std::uint32_t seq = next_clock_seq_++;
    pending_clock_requests_.push_back(PendingClockRequest{seq, t0_ns});
    queue_clock(ClockMessage{ClockMessageKind::Request, t0_ns, 0, 0}, seq);
    return SessionCommandStatus::Ok;
  }

  [[nodiscard]] const std::optional<ClockEstimate>& clock_estimate() const {
    return clock_estimator_.estimate();
  }

  void handle_client_hello(const Header& header,
                           const ControlMessage& message) {
    if (message.opcode != ControlOpcode::ClientHello ||
        header.video_stream_id != 0) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    if (message.proto_rev != config_.protocol_revision) {
      set_session_nonce(header.session_nonce);
      fail_with(SessionFailure::UnsupportedProtocolRevision, true);
      return;
    }
    const auto device_capabilities = decode_capabilities(message.body);
    if (!device_capabilities) {
      set_session_nonce(header.session_nonce);
      fail_with(SessionFailure::MalformedControlMessage, true);
      return;
    }
    peer_capabilities_ = device_capabilities.value();
    peer_platform_ = decode_client_platform(message.config_id);
    peer_supports_extended_prepare_ =
        client_supports_extended_prepare(message.config_id);
    peer_supports_clipboard_sync_ =
        client_supports_clipboard_sync(message.config_id);
    peer_supports_readiness_feedback_ =
        client_supports_readiness_feedback(message.config_id);
    peer_supports_input_share_ =
        client_supports_input_share(message.config_id);
    const auto selected = intersect_capabilities(
        config_.capabilities, device_capabilities.value(),
        config_.accept_device_resolution);
    set_session_nonce(header.session_nonce);
    if (!selected.has_value()) {
      fail_with(SessionFailure::NoCommonCapabilities, true);
      return;
    }

    prepared_profile_ = *selected;
    const bool attach_caps =
        peer_supports_extended_prepare_ &&
        (host_capabilities_.host_os != HostOs::Unknown ||
         host_capabilities_.trackpad_backend != TrackpadBackend::Unknown ||
         host_capabilities_.input_capabilities != 0);
    const auto body = encode_stream_prepare_body(
        *selected, attach_caps ? std::optional<HostCapabilities>{host_capabilities_}
                               : std::nullopt);
    if (!body) {
      fail_with(SessionFailure::InvalidConfiguration, true);
      return;
    }
    transition(SessionState::AwaitingReady, SessionFailure::ReadyTimeout);
    queue_control(ControlOpcode::StreamPrepare, config_.protocol_revision,
                  config_.initial_config_id, body.value(), 0);
  }

  void handle_stream_ready(const Header& header,
                           const ControlMessage& message) {
    if (message.opcode != ControlOpcode::StreamReady ||
        header.video_stream_id != 0 ||
        message.config_id != config_.initial_config_id) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    const auto ready_profile = decode_stream_profile(message.body);
    if (!ready_profile || !prepared_profile_.has_value() ||
        !(ready_profile.value() == *prepared_profile_)) {
      fail_with(SessionFailure::MalformedControlMessage, true);
      return;
    }

    transition(SessionState::AwaitingCommitted,
               SessionFailure::CommittedTimeout);
    queue_control(ControlOpcode::StreamCommit, 0, config_.initial_config_id,
                  write_u32(config_.video_stream_id), config_.video_stream_id);
  }

  void handle_stream_committed(const Header& header,
                               const ControlMessage& message) {
    const auto stream_id = decode_stream_id_body(message.body);
    if (message.opcode != ControlOpcode::StreamCommitted ||
        message.config_id != config_.initial_config_id ||
        header.video_stream_id != config_.video_stream_id ||
        !stream_id.has_value() || *stream_id != config_.video_stream_id ||
        !prepared_profile_.has_value()) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }

    set_negotiated_stream(NegotiatedStream{
        *prepared_profile_, config_.initial_config_id, config_.video_stream_id});
    update_decoder_stream(config_.video_stream_id);
    transition(SessionState::Streaming, std::nullopt);
    begin_liveness();
    pause_deadline_ns_.reset();
    resume_required_ = false;
    if (screen_locked_) {
      begin_pause(false);
    } else {
      set_capture_intent(!screen_recording_revoked_ && !display_error_ &&
                         !is_video_paused_work_mode(work_mode_));
      set_input_intent(!accessibility_revoked_ && !display_error_);
      refresh_states();
    }
  }

  void apply_work_mode_transition(WorkMode next_mode) {
    const WorkMode prev_mode = work_mode_;
    work_mode_ = next_mode;
    if (is_video_paused_work_mode(next_mode)) {
      set_capture_intent(false);
      scheduler_.discard_unstarted_video_frames();
    } else if (next_mode != prev_mode) {
      sent_initial_idr_ = false;
      scheduler_.discard_unstarted_video_frames();
      scheduler_.request_idr_local_mode_recovery();
      set_capture_intent(!screen_recording_revoked_ && !display_error_);
    }
  }

  void handle_set_work_mode(const Header& header,
                            const ControlMessage& message) {
    if (header.video_stream_id != 0) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    const auto decoded = decode_set_work_mode(message.body);
    if (!decoded) {
      if (message.body.size() == 2 && state() == SessionState::Streaming &&
          negotiated_stream().has_value()) {
        // Unknown future WorkMode value: preserve current mode and reject
        // gracefully instead of terminating an active session.
        const auto rejected = encode_set_work_mode(SetWorkModeMessage{
            work_mode_,
            static_cast<std::uint8_t>(kWorkModeFlagAck | kWorkModeFlagRejected)});
        if (rejected) {
          queue_control(ControlOpcode::SetWorkMode, 0,
                        negotiated_stream()->config_id, rejected.value(), 0);
        }
        return;
      }
      fail_with(SessionFailure::MalformedControlMessage, true);
      return;
    }
    if (state() != SessionState::Streaming || !negotiated_stream().has_value()) {
      if (state() == SessionState::Paused ||
          state() == SessionState::Reconfiguring) {
        return;
      }
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    const WorkMode next_mode = decoded.value().mode;
    const bool needs_physical_display =
        next_mode == WorkMode::MirrorDisplay ||
        next_mode == WorkMode::DrawingTablet;
    const bool needs_input_share = next_mode == WorkMode::InputShare;
    if ((needs_physical_display && !mirror_available_) ||
        (needs_input_share &&
         !(input_share_available_ && input_share_negotiated()))) {
      const auto rejected = encode_set_work_mode(SetWorkModeMessage{
          work_mode_,
          static_cast<std::uint8_t>(kWorkModeFlagAck | kWorkModeFlagRejected)});
      if (rejected) {
        queue_control(ControlOpcode::SetWorkMode, 0,
                      negotiated_stream()->config_id, rejected.value(), 0);
      }
      return;
    }
    apply_work_mode_transition(next_mode);
    const auto ack =
        encode_set_work_mode(SetWorkModeMessage{work_mode_, kWorkModeFlagAck});
    if (ack) {
      queue_control(ControlOpcode::SetWorkMode, 0,
                    negotiated_stream()->config_id, ack.value(), 0);
    }
  }

  SessionCommandStatus set_work_mode(WorkMode mode) {
    if (is_terminal() || state() != SessionState::Streaming ||
        !negotiated_stream().has_value()) {
      return SessionCommandStatus::InvalidState;
    }
    if (mode != WorkMode::ExtendedDisplay &&
        mode != WorkMode::KeyboardTrackpad &&
        mode != WorkMode::MirrorDisplay &&
        mode != WorkMode::DrawingTablet &&
        mode != WorkMode::InputShare) {
      return SessionCommandStatus::InvalidArgument;
    }
    if ((mode == WorkMode::MirrorDisplay ||
         mode == WorkMode::DrawingTablet) &&
        !mirror_available_) {
      return SessionCommandStatus::DisplayUnavailable;
    }
    if (mode == WorkMode::InputShare &&
        !(input_share_available_ && input_share_negotiated())) {
      return SessionCommandStatus::InvalidState;
    }
    if (mode == work_mode_) {
      return SessionCommandStatus::Duplicate;
    }
    apply_work_mode_transition(mode);
    const auto ack =
        encode_set_work_mode(SetWorkModeMessage{work_mode_, kWorkModeFlagAck});
    if (ack) {
      queue_control(ControlOpcode::SetWorkMode, 0,
                    negotiated_stream()->config_id, ack.value(), 0);
    }
    return SessionCommandStatus::Ok;
  }

  void handle_set_stream_quality(const Header& header,
                                 const ControlMessage& message) {
    if (header.video_stream_id != 0 || state() != SessionState::Streaming ||
        !negotiated_stream().has_value()) {
      return;
    }
    const auto decoded = decode_stream_quality(message.body);
    if (!decoded) {
      return;
    }
    StreamQualityMessage next = decoded.value();
    next.flags = 0;
    if (!(next == stream_quality_)) {
      stream_quality_ = next;
      ++stream_quality_revision_;
    }
    StreamQualityMessage ack = stream_quality_;
    ack.flags = kStreamQualityFlagAck;
    const auto encoded = encode_stream_quality(ack);
    if (encoded) {
      queue_control(ControlOpcode::SetStreamQuality, 0,
                    negotiated_stream()->config_id, encoded.value(), 0);
    }
  }

  [[nodiscard]] WorkMode work_mode() const { return work_mode_; }
  void set_mirror_available(bool available) { mirror_available_ = available; }
  [[nodiscard]] bool mirror_available() const { return mirror_available_; }
  void set_input_share_available(bool available) {
    input_share_available_ = available;
  }
  [[nodiscard]] bool input_share_available() const {
    return input_share_available_;
  }
  [[nodiscard]] StreamQualityMessage stream_quality() const {
    return stream_quality_;
  }
  [[nodiscard]] std::uint64_t stream_quality_revision() const {
    return stream_quality_revision_;
  }

  void set_host_capabilities(HostCapabilities capabilities) {
    host_capabilities_ = capabilities;
  }

  void handle_reconfiguration_ready(const Header& header,
                                    const ControlMessage& message) {
    if (message.opcode == ControlOpcode::StreamReady &&
        reconfiguration_.has_value() &&
        reconfiguration_->config_id == message.config_id &&
        (reconfiguration_->phase == ReconfigurationPhase::AwaitingFirstIdr ||
         reconfiguration_->phase == ReconfigurationPhase::Completed)) {
      // A retransmitted STREAM_READY for a configuration that already advanced
      // past AwaitingCommitted is stale; ignore it instead of regressing the
      // Host state machine back to AwaitingCommitted.
      return;
    }
    if (message.opcode != ControlOpcode::StreamReady ||
        header.video_stream_id != 0 || !pending_config_id_.has_value() ||
        message.config_id != *pending_config_id_ ||
        !pending_profile_.has_value()) {
      if (retired_config_ids_.count(message.config_id) != 0) {
        return;
      }
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    const auto ready_profile = decode_stream_profile(message.body);
    if (!ready_profile || !(ready_profile.value() == *pending_profile_)) {
      fail_with(SessionFailure::MalformedControlMessage, true);
      return;
    }
    transition(SessionState::Reconfiguring, SessionFailure::CommittedTimeout);
    reconfiguration_->phase = ReconfigurationPhase::AwaitingCommitted;
    queue_control(ControlOpcode::StreamCommit, 0, *pending_config_id_,
                  write_u32(*pending_video_stream_id_),
                  *pending_video_stream_id_);
    schedule_reconfiguration_commit_retry();
  }

  void handle_reconfiguration_committed(const Header& header,
                                        const ControlMessage& message) {
    const auto stream_id = decode_stream_id_prefix(message.body);
    if (retired_config_ids_.count(message.config_id) != 0) {
      return;
    }
    if (message.opcode != ControlOpcode::StreamCommitted ||
        !pending_config_id_.has_value() ||
        !pending_video_stream_id_.has_value() ||
        !pending_profile_.has_value() || !reconfiguration_.has_value() ||
        message.config_id != *pending_config_id_ ||
        header.video_stream_id != *pending_video_stream_id_ ||
        !stream_id.has_value() || *stream_id != *pending_video_stream_id_) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    if (reconfiguration_->phase == ReconfigurationPhase::AwaitingFirstIdr) {
      if (message.body.size() == 4) {
        return;
      }
      if (message.body.size() != 5 ||
          message.body[4] != kCommitAckFirstIdrStage) {
        fail_with(SessionFailure::UnexpectedMessage, true);
        return;
      }
      const bool pause_after =
          std::exchange(pause_after_reconfiguration_, false);
      if (negotiated_stream().has_value() &&
          negotiated_stream()->video_stream_id !=
              pending_committed_stream_->video_stream_id) {
        retired_video_stream_ids_.insert(negotiated_stream()->video_stream_id);
      }
      set_negotiated_stream(*pending_committed_stream_);
      update_decoder_stream(*pending_video_stream_id_);
      transition(SessionState::Streaming, std::nullopt);
      begin_liveness();
      pause_deadline_ns_.reset();
      resume_required_ = false;
      if (screen_locked_ || pause_after) {
        begin_pause(false);
      } else {
        set_capture_intent(!screen_recording_revoked_ && !display_error_ &&
                           !is_video_paused_work_mode(work_mode_));
        set_input_intent(!accessibility_revoked_ && !display_error_);
        refresh_states();
      }
      const bool was_resuming = resuming_;
      reconfiguration_ = ReconfigurationStatus{
          *pending_config_id_, ReconfigurationPhase::Completed, std::nullopt,
          was_resuming};
      resuming_ = false;
      highest_config_id_ = *pending_config_id_;
      pending_config_id_.reset();
      pending_video_stream_id_.reset();
      pending_profile_.reset();
      pending_committed_stream_.reset();
      reconfiguration_ack_retry_ns_.reset();
      return;
    }
    if (reconfiguration_->phase != ReconfigurationPhase::AwaitingCommitted ||
        message.body.size() != 4) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }

    pending_committed_stream_ = NegotiatedStream{
        *pending_profile_, *pending_config_id_, *pending_video_stream_id_};
    reconfiguration_->phase = ReconfigurationPhase::AwaitingFirstIdr;
    sent_initial_idr_ = false;
    transition(SessionState::Reconfiguring, std::nullopt);
    schedule_reconfiguration_commit_retry();
    refresh_states();
  }

  void schedule_reconfiguration_commit_retry() {
    const std::uint64_t retry_ns =
        std::max<std::uint64_t>(1, config_.scheduler.recovery_retry_ns);
    reconfiguration_ack_retry_ns_ = saturating_add(now_ns(), retry_ns);
  }

  void retry_reconfiguration_commit_if_due() {
    if (!reconfiguration_ack_retry_ns_.has_value() ||
        state() != SessionState::Reconfiguring ||
        !pending_config_id_.has_value() ||
        !pending_video_stream_id_.has_value() ||
        !reconfiguration_.has_value()) {
      return;
    }
    if (reconfiguration_->phase != ReconfigurationPhase::AwaitingCommitted &&
        reconfiguration_->phase != ReconfigurationPhase::AwaitingFirstIdr) {
      return;
    }
    if (now_ns() < *reconfiguration_ack_retry_ns_) {
      return;
    }
    queue_control(ControlOpcode::StreamCommit, 0, *pending_config_id_,
                  write_u32(*pending_video_stream_id_),
                  *pending_video_stream_id_);
    schedule_reconfiguration_commit_retry();
  }

  void abort_reconfiguration(SessionFailure failure, bool notify_peer) {
    reconfiguration_ack_retry_ns_.reset();
    if (!pending_config_id_.has_value()) {
      if (state() != SessionState::Failed) {
        fail_with(failure, false);
      }
      return;
    }
    const std::uint32_t failed_config_id = *pending_config_id_;
    const auto failed_stream_id = pending_video_stream_id_;
    retired_config_ids_.insert(failed_config_id);
    const bool was_resuming = resuming_;
    const bool pause_after = std::exchange(pause_after_reconfiguration_, false);
    reconfiguration_ = ReconfigurationStatus{
        failed_config_id, ReconfigurationPhase::Failed, failure, was_resuming};
    resuming_ = false;
    pending_config_id_.reset();
    pending_video_stream_id_.reset();
    pending_profile_.reset();
    pending_committed_stream_.reset();
    scheduler_.discard_pending_video_frames();
    if (negotiated_stream().has_value()) {
      update_decoder_stream(negotiated_stream()->video_stream_id);
      sent_initial_idr_ = false;
    }
    transition(reconfiguration_return_state_, std::nullopt);
    if (reconfiguration_return_state_ == SessionState::Paused) {
      set_capture_intent(false);
      set_input_intent(false);
    }
    refresh_states();
    if (notify_peer) {
      queue_control(ControlOpcode::ProtocolError, 0, failed_config_id,
                    {static_cast<std::uint8_t>(failure)}, 0);
    }
    if (state() == SessionState::Streaming && (screen_locked_ || pause_after)) {
      begin_pause(false);
    }
    (void)failed_stream_id;
  }

  void handle_stage_timeout() override {
    const auto failure =
        timeout_reason().value_or(SessionFailure::UnexpectedMessage);
    if (state() == SessionState::Reconfiguring &&
        pending_config_id_.has_value()) {
      abort_reconfiguration(failure, true);
      return;
    }
    EndpointCore::handle_stage_timeout();
  }

  void on_terminal_begin() override {
    end_liveness();
    pause_deadline_ns_.reset();
    reconfiguration_ack_retry_ns_.reset();
    set_capture_intent(false);
    set_input_intent(false);
    received_uplink_audio_frames_.clear();
    if (failure() != SessionFailure::PeerDisconnected) {
      scheduler_.begin_stopping();
    }
  }

  void on_terminal_failure() override {
    if (boundary_ != nullptr) {
      boundary_->drain_callbacks();
    }
    destroy_extended_display();
    received_uplink_audio_frames_.clear();
    clear_clipboard_state();
    clear_v120_control_state();
    refresh_states();
  }

  void begin_pause(bool with_grace) {
    if (state() == SessionState::Reconfiguring) {
      if (can_defer_reconfiguration_pause()) {
        pause_after_reconfiguration_ = true;
        set_capture_intent(false);
        set_input_intent(false);
        scheduler_.discard_unstarted_video_frames();
        refresh_states();
        return;
      }
      abort_reconfiguration(SessionFailure::UnexpectedMessage, true);
    }
    if (state() != SessionState::Streaming || !negotiated_stream().has_value()) {
      return;
    }
    set_capture_intent(false);
    set_input_intent(false);
    received_uplink_audio_frames_.clear();
    pause_acknowledged_ = false;
    resume_required_ = false;
    transition(SessionState::Paused, std::nullopt);
    queue_control(ControlOpcode::Pause, 0, negotiated_stream()->config_id, {},
                  0);
    if (with_grace) {
      pause_deadline_ns_ =
          saturating_add(now_ns(), config_.limits.pause_grace_timeout_ns);
    } else {
      pause_deadline_ns_.reset();
    }
    refresh_states();
  }

  [[nodiscard]] bool can_defer_reconfiguration_pause() const {
    return reconfiguration_.has_value() &&
           reconfiguration_->phase == ReconfigurationPhase::AwaitingFirstIdr &&
           pending_video_stream_id_.has_value() &&
           scheduler_.has_started_video_stream(*pending_video_stream_id_);
  }

  void refresh_states() {
    if (sleeping_) {
      video_state_ = HostVideoState::Sleeping;
      input_state_ = HostInputState::Sleeping;
      return;
    }
    if (state() == SessionState::Stopping) {
      video_state_ = HostVideoState::Stopping;
      input_state_ = HostInputState::Stopping;
      return;
    }
    if (state() == SessionState::Stopped) {
      video_state_ = HostVideoState::Stopped;
      input_state_ = HostInputState::Stopped;
      return;
    }
    if (screen_locked_) {
      video_state_ = HostVideoState::ScreenLocked;
      input_state_ = HostInputState::ScreenLocked;
      return;
    }
    if (display_error_) {
      video_state_ = HostVideoState::DisplayError;
      input_state_ = HostInputState::DisplayError;
      return;
    }
    if (state() == SessionState::Paused) {
      video_state_ = screen_recording_revoked_
                         ? HostVideoState::RecordingPermissionRevoked
                         : (resume_required_ ? HostVideoState::AwaitingResume
                                             : HostVideoState::Paused);
      input_state_ = accessibility_revoked_
                         ? HostInputState::AccessibilityPermissionRevoked
                         : (resume_required_ ? HostInputState::AwaitingResume
                                             : HostInputState::Paused);
      return;
    }
    if (screen_recording_revoked_) {
      video_state_ = HostVideoState::RecordingPermissionRevoked;
    } else if (state() == SessionState::Streaming ||
               state() == SessionState::Reconfiguring) {
      video_state_ = HostVideoState::Active;
    } else {
      video_state_ = HostVideoState::Inactive;
    }

    if (accessibility_revoked_) {
      input_state_ = HostInputState::AccessibilityPermissionRevoked;
    } else if (state() == SessionState::Streaming ||
               state() == SessionState::Reconfiguring) {
      input_state_ = HostInputState::Active;
    } else {
      input_state_ = HostInputState::Inactive;
    }
  }

  void destroy_extended_display() {
    if (!extended_display_present_) {
      return;
    }
    extended_display_present_ = false;
    if (boundary_ != nullptr) {
      boundary_->destroy_extended_display();
    }
  }

  void expire_pause_grace() {
    if (is_terminal()) {
      return;
    }
    pause_deadline_ns_.reset();
    set_capture_intent(false);
    set_input_intent(false);
    destroy_extended_display();
    fail_with(SessionFailure::PauseGraceExpired, true);
    refresh_states();
  }

  void set_capture_intent(bool enabled) {
    enabled = enabled && !screen_locked_;
    if (capture_encoding_intent_ == enabled) {
      return;
    }
    capture_encoding_intent_ = enabled;
    if (boundary_ != nullptr) {
      boundary_->set_capture_encoding_intent(enabled);
    }
  }

  void set_input_intent(bool enabled) {
    enabled = enabled && !screen_locked_;
    if (input_injection_intent_ == enabled) {
      return;
    }
    input_injection_intent_ = enabled;
    // Input that arrived before the intent was withdrawn must never be
    // injected after the screen locks, the session pauses, or the stream is
    // replaced.
    input_events_.clear();
    input_event_seqs_.clear();
    pen_input_events_.clear();
    text_input_messages_.clear();
    text_input_seqs_.clear();
    if (boundary_ != nullptr) {
      boundary_->set_input_injection_intent(enabled);
    }
  }

  [[nodiscard]] const std::optional<NegotiatedStream>& active_video_stream()
      const {
    return pending_committed_stream_.has_value() ? pending_committed_stream_
                                                 : negotiated_stream();
  }

  [[nodiscard]] const std::optional<CapabilitySet>& peer_capabilities() const {
    return peer_capabilities_;
  }

  [[nodiscard]] ClientPlatform peer_platform() const { return peer_platform_; }

 private:
  [[nodiscard]] bool host_allows_profile(const StreamProfile& profile) const {
    if (!is_stream_profile_compatible(profile)) {
      return false;
    }
    if (!config_.accept_device_resolution) {
      if (work_mode_ == WorkMode::MirrorDisplay) {
        return supports_mirror_profile(config_.capabilities, profile);
      }
      return supports_profile(config_.capabilities, profile);
    }
    if (!contains_value(config_.capabilities.encoders, profile.encoder) ||
        !contains_value(config_.capabilities.pixel_formats,
                        profile.pixel_format) ||
        profile.resolution.width == 0 || profile.resolution.height == 0 ||
        profile.resolution.refresh_hz == 0) {
      return false;
    }
    if (peer_capabilities_.has_value()) {
      if (work_mode_ == WorkMode::MirrorDisplay) {
        return supports_mirror_profile(*peer_capabilities_, profile);
      }
      return supports_profile(*peer_capabilities_, profile);
    }
    return true;
  }

  HostSessionConfig config_;
  HostBoundary* boundary_;
  HostCapabilities host_capabilities_{};
  bool peer_supports_extended_prepare_{};
  bool peer_supports_clipboard_sync_{};
  bool peer_supports_readiness_feedback_{};
  bool peer_supports_input_share_{};
  WorkMode work_mode_{WorkMode::ExtendedDisplay};
  bool mirror_available_{true};
  bool input_share_available_{false};
  StreamQualityMessage stream_quality_{};
  std::uint64_t stream_quality_revision_{};
  std::optional<CapabilitySet> peer_capabilities_;
  ClientPlatform peer_platform_{ClientPlatform::Unknown};
  std::optional<StreamProfile> prepared_profile_;
  std::optional<StreamProfile> pending_profile_;
  std::optional<std::uint32_t> pending_config_id_;
  std::optional<std::uint32_t> pending_video_stream_id_;
  std::optional<StreamProfile> last_attempt_profile_;
  std::uint32_t last_attempt_video_stream_id_{};
  std::optional<ReconfigurationStatus> reconfiguration_;
  std::optional<NegotiatedStream> pending_committed_stream_;
  struct PendingClockRequest {
    std::uint32_t seq{};
    std::uint64_t t0_ns{};
  };
  std::vector<PendingClockRequest> pending_clock_requests_;
  ClockSyncEstimator clock_estimator_;
  std::uint32_t next_clock_seq_{1};
  std::uint32_t highest_config_id_{};
  bool sent_initial_idr_{};
  bool capture_encoding_intent_{};
  bool input_injection_intent_{};
  bool pause_acknowledged_{};
  bool resuming_{};
  SessionState reconfiguration_return_state_{SessionState::Streaming};
  HostVideoState video_state_{HostVideoState::Inactive};
  HostInputState input_state_{HostInputState::Inactive};
  std::optional<std::uint64_t> pause_deadline_ns_;
  bool extended_display_present_{true};
  bool screen_locked_{};
  bool screen_recording_revoked_{};
  bool accessibility_revoked_{};
  bool display_error_{};
  bool sleeping_{};
  bool resume_required_{};
  bool pause_after_reconfiguration_{};
  std::optional<std::uint64_t> reconfiguration_ack_retry_ns_;
  std::set<std::uint32_t> retired_config_ids_;
  std::set<std::uint32_t> retired_video_stream_ids_;
  std::uint64_t next_input_rx_seq_{0};
  std::vector<InputEvent> input_events_;
  std::vector<std::uint64_t> input_event_seqs_;
  std::uint64_t input_events_dropped_{};
  std::vector<PenInputEvent> pen_input_events_;
  std::uint64_t pen_input_events_dropped_{};
  std::vector<TextInputMessage> text_input_messages_;
  std::vector<std::uint64_t> text_input_seqs_;
  std::uint64_t text_input_messages_dropped_{};
  std::vector<SessionReadinessMessage> readiness_messages_;
  std::vector<InputShareControlMessage> input_share_control_messages_;
  std::optional<TabletTargetInfoMessage> tablet_target_info_;
  std::vector<ReceivedTouchBarMessage> received_touch_bar_messages_;
  std::vector<ReceivedAudioFrame> received_uplink_audio_frames_;
  HostSendScheduler scheduler_;
};

HostSession::HostSession(ByteIo& io, MonotonicClock& clock,
                         HostSessionConfig config, HostBoundary* boundary)
    : impl_(std::make_unique<Impl>(io, clock, std::move(config), boundary)) {}

HostSession::~HostSession() = default;

void HostSession::start() { impl_->start(); }
void HostSession::pump() { impl_->pump(); }

SessionState HostSession::state() const { return impl_->state(); }
bool HostSession::is_terminal() const { return impl_->is_terminal(); }
std::optional<SessionFailure> HostSession::failure() const {
  return impl_->failure();
}
std::string_view HostSession::failure_detail() const {
  return impl_->failure_detail();
}
std::uint32_t HostSession::session_nonce() const {
  return impl_->session_nonce();
}
const std::optional<NegotiatedStream>& HostSession::negotiated_stream() const {
  return impl_->negotiated_stream();
}
const std::optional<NegotiatedStream>& HostSession::active_video_stream()
    const {
  return impl_->active_video_stream();
}
const std::optional<CapabilitySet>& HostSession::peer_capabilities() const {
  return impl_->peer_capabilities();
}
ClientPlatform HostSession::peer_platform() const {
  return impl_->peer_platform();
}
const std::optional<SchedulerIdrRequest>& HostSession::pending_idr_request()
    const {
  return impl_->pending_idr_request();
}
bool HostSession::acknowledge_external_recovery_idr(
    std::uint32_t recovery_id) {
  return impl_->acknowledge_external_recovery_idr(recovery_id);
}
const std::optional<SchedulerRecoveryCompletion>&
HostSession::last_recovery_completion() const {
  return impl_->last_recovery_completion();
}
SchedulerRecoveryStats HostSession::recovery_stats() const {
  return impl_->recovery_stats();
}
SchedulerOutputStats HostSession::output_stats() const {
  return impl_->output_stats();
}
std::size_t HostSession::pending_recovery_count() const {
  return impl_->pending_recovery_count();
}
std::vector<SchedulerRecoveryRecord> HostSession::recovery_records() const {
  return impl_->recovery_records();
}
bool HostSession::has_pending_output() const {
  return impl_->has_pending_output();
}
std::size_t HostSession::pending_video_bytes() const {
  return impl_->pending_video_bytes();
}
bool HostSession::capture_encoding_intent() const {
  return impl_->capture_encoding_intent();
}
bool HostSession::input_injection_intent() const {
  return impl_->input_injection_intent();
}
bool HostSession::pause_acknowledged() const {
  return impl_->pause_acknowledged();
}
bool HostSession::extended_display_present() const {
  return impl_->extended_display_present();
}
WorkMode HostSession::work_mode() const { return impl_->work_mode(); }
void HostSession::set_mirror_available(bool available) {
  impl_->set_mirror_available(available);
}
bool HostSession::mirror_available() const { return impl_->mirror_available(); }
void HostSession::set_input_share_available(bool available) {
  impl_->set_input_share_available(available);
}
bool HostSession::input_share_available() const {
  return impl_->input_share_available();
}
SessionCommandStatus HostSession::set_work_mode(WorkMode mode) {
  return impl_->set_work_mode(mode);
}
StreamQualityMessage HostSession::stream_quality() const {
  return impl_->stream_quality();
}
std::uint64_t HostSession::stream_quality_revision() const {
  return impl_->stream_quality_revision();
}
void HostSession::set_host_capabilities(HostCapabilities capabilities) {
  impl_->set_host_capabilities(capabilities);
}
HostVideoState HostSession::video_state() const { return impl_->video_state(); }
HostInputState HostSession::input_state() const { return impl_->input_state(); }
SessionCommandStatus HostSession::handle_host_event(HostEvent event) {
  return impl_->handle_host_event(event);
}
void HostSession::request_disconnect() { impl_->request_disconnect(); }
void HostSession::request_stop() { impl_->request_stop(); }
void HostSession::complete_stop() { impl_->complete_stop(); }
void HostSession::stop() {
  request_stop();
  complete_stop();
}
SessionCommandStatus HostSession::pause() { return impl_->pause(); }
SessionCommandStatus HostSession::resume(const StreamProfile& profile,
                                         std::uint32_t config_id,
                                         std::uint32_t video_stream_id) {
  return impl_->resume(profile, config_id, video_stream_id);
}
SessionCommandStatus HostSession::reconfigure(const StreamProfile& profile,
                                              std::uint32_t config_id,
                                              std::uint32_t video_stream_id) {
  return impl_->reconfigure(profile, config_id, video_stream_id);
}
bool HostSession::cancel_pending_reconfiguration() {
  return impl_->cancel_pending_reconfiguration();
}
SessionCommandStatus HostSession::request_clock_sync() {
  return impl_->request_clock_sync();
}
const std::optional<ReconfigurationStatus>& HostSession::reconfiguration()
    const {
  return impl_->reconfiguration();
}
const std::optional<ClockEstimate>& HostSession::clock_estimate() const {
  return impl_->clock_estimate();
}
VideoSendStatus HostSession::send_video_frame(
    std::span<const std::uint8_t> payload, std::uint64_t timestamp_us,
    bool keyframe) {
  return impl_->send_video_frame(payload, timestamp_us, keyframe);
}
AudioSendStatus HostSession::send_audio_frame(const AudioFrame& frame,
                                              std::uint64_t timestamp_us) {
  return impl_->send_audio_frame(frame, timestamp_us);
}
std::vector<ReceivedAudioFrame> HostSession::take_uplink_audio_frames() {
  return impl_->take_uplink_audio_frames();
}
std::vector<InputEvent> HostSession::take_input_events() {
  return impl_->take_input_events();
}
std::vector<PenInputEvent> HostSession::take_pen_input_events() {
  return impl_->take_pen_input_events();
}
std::vector<TextInputMessage> HostSession::take_text_input_messages() {
  return impl_->take_text_input_messages();
}
std::vector<OrderedHostInputItem> HostSession::take_ordered_input_and_text() {
  return impl_->take_ordered_input_and_text();
}
std::uint64_t HostSession::text_input_messages_dropped() const {
  return impl_->text_input_messages_dropped();
}
SessionCommandStatus HostSession::send_tablet_target_info(
    const TabletTargetInfoMessage& info) {
  return impl_->send_tablet_target_info(info);
}
const std::optional<TabletTargetInfoMessage>&
HostSession::tablet_target_info() const {
  return impl_->tablet_target_info();
}
SessionCommandStatus HostSession::send_touch_bar_message(
    ControlOpcode opcode, std::span<const std::uint8_t> body) {
  return impl_->send_touch_bar_message(opcode, body);
}
std::vector<ReceivedTouchBarMessage> HostSession::take_touch_bar_messages() {
  return impl_->take_touch_bar_messages();
}
bool HostSession::peer_supports_clipboard_sync() const {
  return impl_->peer_supports_clipboard_sync();
}
bool HostSession::clipboard_sync_negotiated() const {
  return impl_->clipboard_sync_negotiated();
}
ClipboardSendStatus HostSession::send_clipboard_text(std::string_view utf8) {
  return impl_->send_clipboard_text(utf8);
}
std::vector<ReceivedClipboardText> HostSession::take_clipboard_texts() {
  return impl_->take_clipboard_texts();
}
SessionCommandStatus HostSession::send_color_profile(
    const ColorProfileMessage& message) {
  return impl_->send_color_profile(message);
}
std::vector<ColorProfileMessage> HostSession::take_color_profile_messages() {
  return impl_->take_color_profile_messages();
}
ColorProfileMessage HostSession::color_profile() const {
  return impl_->color_profile();
}
std::uint64_t HostSession::color_profile_revision() const {
  return impl_->color_profile_revision();
}
SessionCommandStatus HostSession::send_mic_control(
    const MicControlMessage& message) {
  return impl_->send_mic_control(message);
}
std::vector<MicControlMessage> HostSession::take_mic_control_messages() {
  return impl_->take_mic_control_messages();
}
SessionCommandStatus HostSession::send_lan_video_config(
    const LanVideoConfigMessage& message) {
  return impl_->send_lan_video_config(message);
}
std::vector<LanVideoConfigMessage>
HostSession::take_lan_video_config_messages() {
  return impl_->take_lan_video_config_messages();
}
const std::optional<LanVideoConfigMessage>& HostSession::lan_video_config()
    const {
  return impl_->lan_video_config();
}
std::uint64_t HostSession::lan_video_config_revision() const {
  return impl_->lan_video_config_revision();
}
SessionCommandStatus HostSession::send_lan_transport_feedback(
    const LanTransportFeedbackMessage& message) {
  return impl_->send_lan_transport_feedback(message);
}
std::vector<LanTransportFeedbackMessage>
HostSession::take_lan_transport_feedback_messages() {
  return impl_->take_lan_transport_feedback_messages();
}
const std::optional<LanTransportFeedbackMessage>&
HostSession::last_lan_transport_feedback() const {
  return impl_->last_lan_transport_feedback();
}
bool HostSession::peer_supports_readiness_feedback() const {
  return impl_->peer_supports_readiness_feedback();
}
bool HostSession::readiness_feedback_negotiated() const {
  return impl_->readiness_feedback_negotiated();
}
bool HostSession::peer_supports_input_share() const {
  return impl_->peer_supports_input_share();
}
bool HostSession::input_share_negotiated() const {
  return impl_->input_share_negotiated();
}
SessionCommandStatus HostSession::send_session_readiness(
    const SessionReadinessMessage& message) {
  return impl_->send_session_readiness(message);
}
std::vector<SessionReadinessMessage>
HostSession::take_session_readiness_messages() {
  return impl_->take_session_readiness_messages();
}
SessionCommandStatus HostSession::send_input_share_control(
    const InputShareControlMessage& message) {
  return impl_->send_input_share_control(message);
}
std::vector<InputShareControlMessage>
HostSession::take_input_share_control_messages() {
  return impl_->take_input_share_control_messages();
}

}  // namespace deskmate::protocol
