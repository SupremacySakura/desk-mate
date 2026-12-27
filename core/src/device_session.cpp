#include "session_internal.hpp"

namespace deskmate::protocol {

using namespace detail;

struct DeviceSession::Impl final : EndpointCore {
  Impl(ByteIo& io, MonotonicClock& clock, DeviceSessionConfig config,
       DeviceBoundary* boundary, SurfaceOwner* surface)
      : EndpointCore(io, clock, config.limits, config.session_nonce),
        config_(std::move(config)),
        boundary_(boundary),
        surface_(surface),
        recovery_gate_(clock, config_.recovery) {}

  void start() {
    if (started()) {
      return;
    }
    if (!validate_limits(config_.limits) || config_.session_nonce == 0 ||
        config_.protocol_revision == 0 ||
        !encode_capabilities(config_.capabilities)) {
      fail_with(SessionFailure::InvalidConfiguration, false);
      return;
    }
    const auto capabilities = encode_capabilities(config_.capabilities);
    if (!capabilities) {
      fail_with(SessionFailure::InvalidConfiguration, false);
      return;
    }
    set_session_nonce(config_.session_nonce);
    mark_started(SessionState::AwaitingPrepare, SessionFailure::PrepareTimeout);
    std::uint32_t client_config_flags =
        encode_client_platform(config_.client_platform) |
        kClientConfigFlagExtendedPrepare;
    if (config_.supports_clipboard_sync) {
      client_config_flags |= kClientConfigFlagClipboardSync;
    }
    if (config_.supports_readiness_feedback) {
      client_config_flags |= kClientConfigFlagReadinessFeedback;
    }
    if (config_.supports_input_share) {
      client_config_flags |= kClientConfigFlagInputShare;
    }
    queue_control(ControlOpcode::ClientHello, config_.protocol_revision,
                  client_config_flags, capabilities.value(), 0);
  }

  void pump() override {
    queue_recovery_retry_if_due();
    EndpointCore::pump();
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
      } else if (state() == SessionState::Reconfiguring ||
                 (state() == SessionState::AwaitingFirstIdr &&
                  previous_stream_.has_value())) {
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
    if (message.opcode == ControlOpcode::Pause) {
      handle_pause(header, message);
      return;
    }
    if (message.opcode == ControlOpcode::Resume) {
      handle_resume(header, message);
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
    if (message.opcode == ControlOpcode::TabletTargetInfo) {
      handle_tablet_target_info(header, message);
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
    if (message.opcode == ControlOpcode::SessionReadiness) {
      handle_session_readiness(header, message);
      return;
    }
    if (message.opcode == ControlOpcode::InputShareControl) {
      handle_input_share_control(header, message);
      return;
    }
    if (message.opcode == ControlOpcode::StreamPrepare) {
      handle_stream_prepare(header, message);
      return;
    }
    if (message.opcode == ControlOpcode::StreamCommit) {
      const auto stream_id = decode_stream_id_body(message.body);
      if (rolled_back_config_ids_.count(message.config_id) != 0) {
        return;
      }
      if (last_commit_succeeded_ &&
          last_committed_config_id_ == message.config_id &&
          stream_id.has_value() && last_committed_stream_id_ == *stream_id) {
        if (header.video_stream_id != *stream_id ||
            message.config_id < highest_config_id_) {
          fail_with(SessionFailure::UnexpectedMessage, true);
          return;
        }
        if (state() == SessionState::AwaitingFirstIdr) {
          queue_commit_ack(*last_committed_config_id_, *stream_id, false);
          return;
        }
        if (state() == SessionState::Streaming &&
            last_commit_was_reconfiguration_) {
          queue_commit_ack(*last_committed_config_id_, *stream_id, true);
          return;
        }
        queue_commit_ack(*last_committed_config_id_, *stream_id, false);
        return;
      }
      if (state() != SessionState::AwaitingCommit &&
          state() != SessionState::Reconfiguring) {
        fail_with(SessionFailure::UnexpectedMessage, true);
        return;
      }
      handle_stream_commit(header, message);
      return;
    }
    fail_with(SessionFailure::UnexpectedMessage, true);
  }

  void process_recovery_event(const StreamEvent& event) override {
    if (state() != SessionState::Streaming ||
        !committed_stream_id_.has_value() ||
        event.header.video_stream_id != *committed_stream_id_) {
      return;
    }
    const bool was_gated = recovery_gate_.gated();
    const bool is_unsolicited_recovery_idr_gap =
        !was_gated &&
        event.error.code == ErrorCode::SequenceDiscontinuity &&
        (event.header.flags & (kFlagKeyFrame | kFlagRecoveryIdr)) ==
            (kFlagKeyFrame | kFlagRecoveryIdr);
    if (recovery_gate_.begin_recovery()) {
      if (is_unsolicited_recovery_idr_gap) {
        pending_unsolicited_recovery_seq_ = event.header.seq;
      } else {
        pending_unsolicited_recovery_seq_.reset();
      }
    }
  }

  void finish_receive_cycle() override {
    if (state() != SessionState::Streaming || !recovery_gate_.gated() ||
        !recovery_gate_.recovery_id().has_value()) {
      pending_unsolicited_recovery_seq_.reset();
      return;
    }
    // Wait for a Host-initiated multi-fragment recovery IDR to finish
    // reassembling before emitting RequestIdr. Firing RequestIdr on fragment 0
    // reaches the Host after the IDR finishes transmitting and restarts
    // recovery in an infinite loop.
    if (pending_unsolicited_recovery_seq_.has_value()) {
      const auto& active = active_video_header();
      if (active.has_value() &&
          active->seq == *pending_unsolicited_recovery_seq_ &&
          (active->flags & (kFlagKeyFrame | kFlagRecoveryIdr)) ==
              (kFlagKeyFrame | kFlagRecoveryIdr)) {
        return;
      }
      pending_unsolicited_recovery_seq_.reset();
    }
    const std::uint32_t recovery_id = *recovery_gate_.recovery_id();
    if (requested_recovery_id_.has_value() &&
        *requested_recovery_id_ == recovery_id) {
      return;
    }
    queue_recovery_request(recovery_id);
    requested_recovery_id_ = recovery_id;
  }

  void process_video(const Header& header, std::vector<std::uint8_t> payload,
                     std::optional<std::uint32_t> recovery_id) override {
    if (state() == SessionState::Paused) {
      return;
    }
    if (header.session_nonce != config_.session_nonce) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    if (surface_ != nullptr && !surface_available()) {
      return;
    }
    const bool is_new_stream = committed_stream_id_.has_value() &&
                               header.video_stream_id == *committed_stream_id_;
    const bool is_retained_old_stream =
        previous_stream_.has_value() &&
        header.video_stream_id == previous_stream_->video_stream_id;
    if (!is_new_stream && !is_retained_old_stream) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    if (is_retained_old_stream && state() != SessionState::Reconfiguring &&
        state() != SessionState::AwaitingFirstIdr) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    if (state() == SessionState::AwaitingFirstIdr) {
      if (is_retained_old_stream) {
        received_frames_.push_back(ReceivedVideoFrame{
            header, std::move(payload), surface_generation_, std::nullopt});
        last_good_frame_ = received_frames_.back();
        return;
      }
      if ((header.flags & kFlagKeyFrame) == 0) {
        return;
      }
      if (previous_stream_.has_value()) {
        if (!released_previous_stream_) {
          if (boundary_ != nullptr) {
            boundary_->release_stream(previous_stream_->config_id,
                                      previous_stream_->video_stream_id);
          }
          released_previous_stream_ = true;
        }
        previous_stream_.reset();
      }
      if (pending_committed_stream_.has_value()) {
        set_negotiated_stream(*pending_committed_stream_);
        pending_committed_stream_.reset();
        reconfiguration_ = ReconfigurationStatus{
            negotiated_stream()->config_id, ReconfigurationPhase::Completed,
            std::nullopt, false};
      }
      transition(SessionState::Streaming, std::nullopt);
      begin_liveness();
      awaiting_rollback_idr_ = false;
      if (awaiting_reconfiguration_idr_) {
        awaiting_reconfiguration_idr_ = false;
        queue_commit_ack(negotiated_stream()->config_id,
                         negotiated_stream()->video_stream_id, true);
      }
    } else if (state() == SessionState::Reconfiguring) {
      received_frames_.push_back(ReceivedVideoFrame{
          header, std::move(payload), surface_generation_, std::nullopt});
      last_good_frame_ = received_frames_.back();
      return;
    } else if (state() != SessionState::Streaming) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    if (awaiting_rollback_idr_) {
      if ((header.flags & kFlagKeyFrame) == 0) {
        return;
      }
      awaiting_rollback_idr_ = false;
    }
    if (pending_unsolicited_recovery_seq_.has_value()) {
      const std::uint32_t expected_seq = *pending_unsolicited_recovery_seq_;
      pending_unsolicited_recovery_seq_.reset();
      if (header.seq == expected_seq &&
          (header.flags & (kFlagKeyFrame | kFlagRecoveryIdr)) ==
              (kFlagKeyFrame | kFlagRecoveryIdr) &&
          recovery_id.has_value() && !requested_recovery_id_.has_value()) {
        recovery_gate_.accept_unsolicited_recovery(*recovery_id);
      }
    }
    if (recovery_gate_.observe_frame(header.flags, recovery_id) ==
        RecoveryFrameAction::Drop) {
      return;
    }
    requested_recovery_id_.reset();
    ReceivedVideoFrame frame{header, std::move(payload), surface_generation_,
                             std::move(recovery_id)};
    last_good_frame_ = frame;
    received_frames_.push_back(std::move(frame));
  }

  void queue_recovery_retry_if_due() {
    if (state() != SessionState::Streaming ||
        !committed_stream_id_.has_value()) {
      return;
    }
    const auto recovery_id = recovery_gate_.retry_if_due();
    if (!recovery_id.has_value()) {
      return;
    }
    queue_recovery_request(*recovery_id);
    requested_recovery_id_ = *recovery_id;
  }

  void queue_recovery_request(std::uint32_t recovery_id) {
    queue_control(ControlOpcode::RequestIdr, 0, 0,
                  encode_recovery_id(recovery_id), *committed_stream_id_);
  }

  SessionCommandStatus request_clock_sync() {
    if (session_nonce() == 0 || is_terminal() ||
        state() != SessionState::Streaming) {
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

  void handle_stream_prepare(const Header& header,
                             const ControlMessage& message) {
    if (message.opcode != ControlOpcode::StreamPrepare ||
        header.video_stream_id != 0 || message.config_id == 0) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    if (message.proto_rev != config_.protocol_revision) {
      fail_with(SessionFailure::UnsupportedProtocolRevision, true);
      return;
    }
    const auto prepared = decode_stream_prepare_body(message.body);
    const bool profile_supported =
        prepared &&
        (supports_profile(config_.capabilities, prepared.value().profile) ||
         (work_mode_ == WorkMode::MirrorDisplay &&
          supports_mirror_profile(config_.capabilities,
                                  prepared.value().profile)));
    if (!profile_supported) {
      fail_with(SessionFailure::NoCommonCapabilities, true);
      return;
    }
    if (prepared.value().host_capabilities.has_value()) {
      host_capabilities_ = *prepared.value().host_capabilities;
    }
    const auto profile = Result<StreamProfile>::success(prepared.value().profile);

    if (last_failed_config_id_ == message.config_id) {
      queue_control(ControlOpcode::ProtocolError, 0, message.config_id,
                    {static_cast<std::uint8_t>(last_failed_reason_.value_or(
                        SessionFailure::PrepareFailed))},
                    0);
      return;
    }
    if (last_commit_succeeded_ &&
        message.config_id == last_committed_config_id_ &&
        last_committed_profile_.has_value() &&
        *last_committed_profile_ == profile.value()) {
      queue_profile_control(ControlOpcode::StreamReady, message.config_id,
                            *last_committed_profile_);
      return;
    }

    if (prepared_config_id_.has_value()) {
      if ((state() != SessionState::AwaitingCommit &&
           state() != SessionState::Reconfiguring) ||
          *prepared_config_id_ != message.config_id ||
          !prepared_profile_.has_value() ||
          !(*prepared_profile_ == profile.value())) {
        fail_with(SessionFailure::UnexpectedMessage, true);
        return;
      }
      queue_profile_control(ControlOpcode::StreamReady, *prepared_config_id_,
                            *prepared_profile_);
      return;
    }

    const bool reconfiguring_existing_stream =
        negotiated_stream().has_value() &&
        state() != SessionState::AwaitingPrepare;
    if (reconfiguring_existing_stream) {
      if (state() != SessionState::Reconfiguring) {
        reconfiguration_previous_state_ = state();
      }
    }

    if (surface_ != nullptr && !surface_available()) {
      const SessionFailure failure = SessionFailure::PrepareFailed;
      if (reconfiguring_existing_stream) {
        last_failed_config_id_ = message.config_id;
        last_failed_reason_ = failure;
        reconfiguration_ = ReconfigurationStatus{
            message.config_id, ReconfigurationPhase::Failed, failure, false};
        const SessionState return_state =
            reconfiguration_previous_state_.value_or(SessionState::Streaming);
        transition(return_state, std::nullopt);
        queue_control(ControlOpcode::ProtocolError, 0, message.config_id,
                      {static_cast<std::uint8_t>(failure)}, 0);
      } else {
        fail_with(failure, true);
      }
      return;
    }

    if (boundary_ != nullptr) {
      const BoundaryResult result =
          boundary_->prepare_stream(profile.value(), message.config_id);
      if (result != BoundaryResult::Ok) {
        const SessionFailure failure =
            result == BoundaryResult::DisplayError
                ? SessionFailure::DisplayError
                : SessionFailure::PrepareFailed;
        if (reconfiguring_existing_stream) {
          last_failed_config_id_ = message.config_id;
          last_failed_reason_ = failure;
          reconfiguration_ = ReconfigurationStatus{
              message.config_id, ReconfigurationPhase::Failed, failure, false};
          const SessionState return_state =
              reconfiguration_previous_state_.value_or(SessionState::Streaming);
          transition(return_state == SessionState::Paused
                         ? SessionState::Paused
                         : SessionState::Streaming,
                     std::nullopt);
          if (return_state != SessionState::Paused &&
              negotiated_stream().has_value()) {
            update_decoder_stream(negotiated_stream()->video_stream_id);
          }
          queue_control(ControlOpcode::ProtocolError, 0, message.config_id,
                        {static_cast<std::uint8_t>(failure)}, 0);
        } else {
          fail_with(failure, true);
        }
        return;
      }
    }

    prepared_config_id_ = message.config_id;
    prepared_profile_ = profile.value();
    prepared_stream_id_.reset();
    discard_called_ = false;
    rollback_called_ = false;
    highest_config_id_ = std::max(highest_config_id_, message.config_id);
    last_failed_config_id_.reset();
    last_failed_reason_.reset();
    reconfiguration_ = ReconfigurationStatus{
        message.config_id, ReconfigurationPhase::AwaitingCommitted,
        std::nullopt, false};
    transition(reconfiguring_existing_stream ? SessionState::Reconfiguring
                                             : SessionState::AwaitingCommit,
               SessionFailure::CommitTimeout);
    queue_profile_control(ControlOpcode::StreamReady, message.config_id,
                          *prepared_profile_);
  }

  void handle_pause(const Header& header, const ControlMessage& message) {
    if (header.video_stream_id != 0 || message.config_id == 0) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    if (state() == SessionState::Paused) {
      queue_control(ControlOpcode::PauseAck, 0, message.config_id, {}, 0);
      return;
    }
    if (state() == SessionState::Reconfiguring ||
        (state() == SessionState::AwaitingFirstIdr &&
         previous_stream_.has_value())) {
      // The Host may pause before the candidate stream's first IDR (lock screen
      // or display error). Roll the unconfirmed candidate back first, then
      // honor the pause on the retained stream instead of failing the session.
      abort_reconfiguration(SessionFailure::UnexpectedMessage, false);
      if (is_terminal()) {
        return;
      }
      if (state() == SessionState::Paused) {
        queue_control(ControlOpcode::PauseAck, 0, message.config_id, {}, 0);
        return;
      }
    }
    if (state() == SessionState::AwaitingFirstIdr &&
        !previous_stream_.has_value()) {
      // The initial handshake committed but no IDR has arrived yet. Honor the
      // pause instead of terminating the freshly established session.
      if (!negotiated_stream().has_value() ||
          message.config_id != negotiated_stream()->config_id) {
        fail_with(SessionFailure::UnexpectedMessage, true);
        return;
      }
      awaiting_reconfiguration_idr_ = false;
      transition(SessionState::Paused, std::nullopt);
      queue_control(ControlOpcode::PauseAck, 0, message.config_id, {}, 0);
      return;
    }
    if (state() != SessionState::Streaming || !negotiated_stream().has_value() ||
        message.config_id != negotiated_stream()->config_id) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    transition(SessionState::Paused, std::nullopt);
    queue_control(ControlOpcode::PauseAck, 0, message.config_id, {}, 0);
  }

  void handle_resume(const Header& header, const ControlMessage& message) {
    if (header.video_stream_id != 0 || message.config_id == 0) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    if (state() == SessionState::Reconfiguring) {
      return;
    }
    if (state() != SessionState::Paused) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    reconfiguration_previous_state_ = SessionState::Paused;
    transition(SessionState::Reconfiguring, SessionFailure::PrepareTimeout);
  }

  void handle_set_work_mode(const Header& header,
                            const ControlMessage& message) {
    if (header.video_stream_id != 0) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    const auto decoded = decode_set_work_mode(message.body);
    if (!decoded) {
      fail_with(SessionFailure::MalformedControlMessage, true);
      return;
    }
    work_mode_ = decoded.value().mode;
    ++work_mode_ack_revision_;
    if ((decoded.value().flags & kWorkModeFlagRejected) != 0) {
      last_work_mode_rejected_ = true;
      ++work_mode_rejection_count_;
    } else {
      last_work_mode_rejected_ = false;
    }
  }

  void handle_set_stream_quality(const Header& header,
                                 const ControlMessage& message) {
    if (header.video_stream_id != 0) {
      return;
    }
    const auto decoded = decode_stream_quality(message.body);
    if (!decoded) {
      return;
    }
    StreamQualityMessage ack = decoded.value();
    ack.flags = 0;
    stream_quality_ = ack;
  }

  void handle_tablet_target_info(const Header& header,
                                 const ControlMessage& message) {
    if (header.video_stream_id != 0) {
      return;
    }
    const auto decoded = decode_tablet_target_info(message.body);
    if (!decoded) {
      return;
    }
    if (!tablet_target_info_.has_value() ||
        !(*tablet_target_info_ == decoded.value())) {
      tablet_target_info_ = decoded.value();
      ++tablet_target_info_revision_;
    }
  }

  void handle_stream_commit(const Header& header,
                            const ControlMessage& message) {
    const auto stream_id = decode_stream_id_body(message.body);
    if (message.opcode != ControlOpcode::StreamCommit ||
        !prepared_config_id_.has_value() ||
        message.config_id != *prepared_config_id_ || !stream_id.has_value() ||
        header.video_stream_id != *stream_id) {
      fail_with(SessionFailure::UnexpectedMessage, true);
      return;
    }
    prepared_stream_id_ = *stream_id;
    rollback_called_ = false;

    if (boundary_ != nullptr) {
      const BoundaryResult result = boundary_->commit_stream(
          *prepared_profile_, *prepared_config_id_, *stream_id);
      if (result != BoundaryResult::Ok) {
        const SessionFailure failure =
            result == BoundaryResult::DisplayError
                ? SessionFailure::DisplayError
                : SessionFailure::CommitFailed;
        if (negotiated_stream().has_value()) {
          abort_prepared_configuration(*prepared_config_id_, failure, true,
                                       false);
        } else {
          fail_with(failure, true);
        }
        return;
      }
    }

    const std::uint32_t committed_config_id = *prepared_config_id_;
    const StreamProfile committed_profile = *prepared_profile_;
    const bool had_active_stream = negotiated_stream().has_value();
    last_commit_was_reconfiguration_ = had_active_stream;
    set_commit_history(committed_config_id, committed_profile, *stream_id);
    if (had_active_stream) {
      previous_stream_ = negotiated_stream();
      pending_committed_stream_ =
          NegotiatedStream{committed_profile, committed_config_id, *stream_id};
      released_previous_stream_ = false;
      awaiting_reconfiguration_idr_ = true;
      update_decoder_stream(*stream_id);
      reconfiguration_ = ReconfigurationStatus{
          committed_config_id, ReconfigurationPhase::AwaitingFirstIdr,
          std::nullopt, false};
    } else {
      set_negotiated_stream(
          NegotiatedStream{committed_profile, committed_config_id, *stream_id});
      update_decoder_stream(*stream_id);
      reconfiguration_ = ReconfigurationStatus{
          committed_config_id, ReconfigurationPhase::AwaitingFirstIdr,
          std::nullopt, false};
    }
    committed_stream_id_ = *stream_id;
    prepared_config_id_.reset();
    prepared_profile_.reset();
    prepared_stream_id_.reset();
    recovery_gate_.reset();
    requested_recovery_id_.reset();
    pending_unsolicited_recovery_seq_.reset();
    transition(SessionState::AwaitingFirstIdr,
               SessionFailure::InitialIdrTimeout);
    begin_liveness();
    queue_commit_ack(committed_config_id, *stream_id, false);
  }

  void queue_commit_ack(std::uint32_t config_id, std::uint32_t video_stream_id,
                        bool first_idr_confirmed) {
    queue_control(ControlOpcode::StreamCommitted, 0, config_id,
                  commit_ack_body(video_stream_id, first_idr_confirmed),
                  video_stream_id);
  }

  void queue_profile_control(ControlOpcode opcode, std::uint32_t config_id,
                             const StreamProfile& profile) {
    const auto body = encode_stream_profile(profile);
    if (!body) {
      fail_with(SessionFailure::InvalidConfiguration, false);
      return;
    }
    queue_control(opcode, 0, config_id, body.value(), 0);
  }

  void process_audio(const Header& header,
                     std::span<const std::uint8_t> payload) override {
    if (state() != SessionState::Streaming &&
        state() != SessionState::Reconfiguring &&
        state() != SessionState::AwaitingFirstIdr) {
      return;
    }
    if (header.session_nonce != config_.session_nonce) {
      return;
    }
    const auto decoded = decode_audio_payload(payload);
    if (!decoded || (decoded.value().flags & kAudioFlagUplinkMic) != 0) {
      return;
    }
    if (received_audio_frames_.size() >= kMaxQueuedAudioFrames) {
      received_audio_frames_.erase(received_audio_frames_.begin());
    }
    received_audio_frames_.push_back(
        ReceivedAudioFrame{header, std::move(decoded.value())});
  }

  std::vector<ReceivedVideoFrame> take_video_frames() {
    if (surface_ != nullptr && !surface_available()) {
      received_frames_.clear();
    }
    return std::exchange(received_frames_, {});
  }

  std::vector<ReceivedAudioFrame> take_audio_frames() {
    return std::exchange(received_audio_frames_, {});
  }

  AudioSendStatus send_uplink_audio_frame(const AudioFrame& frame,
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
    AudioFrame uplink = frame;
    uplink.flags = static_cast<std::uint16_t>(uplink.flags | kAudioFlagUplinkMic);
    const auto payload = encode_audio_payload(uplink);
    if (!payload) {
      return AudioSendStatus::InvalidArgument;
    }
    Packet packet;
    packet.header.type = static_cast<std::uint8_t>(MessageType::Audio);
    packet.header.session_nonce = config_.session_nonce;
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
    queue_audio_outbound(std::move(encoded.value()));
    return AudioSendStatus::Sent;
  }

  [[nodiscard]] std::size_t pending_uplink_audio_packets() const noexcept {
    return pending_audio_outbound();
  }

  SessionCommandStatus send_input(const InputEvent& event) {
    if (is_terminal()) {
      return SessionCommandStatus::InvalidState;
    }
    if (state() != SessionState::Streaming ||
        !committed_stream_id_.has_value()) {
      return SessionCommandStatus::InvalidState;
    }
    const auto payload = encode_input_payload(event);
    if (!payload) {
      return SessionCommandStatus::InvalidArgument;
    }
    Packet packet;
    packet.header.type = static_cast<std::uint8_t>(MessageType::Input);
    packet.header.session_nonce = config_.session_nonce;
    packet.header.video_stream_id = *committed_stream_id_;
    packet.header.seq = next_input_seq_++;
    packet.header.timestamp_us =
        event.timestamp_us != 0 ? event.timestamp_us : (now_ns() / 1000ULL);
    packet.header.payload_len =
        static_cast<std::uint32_t>(payload.value().size());
    packet.payload = payload.value();
    const auto encoded = encode_packet(packet);
    if (!encoded) {
      return SessionCommandStatus::InvalidArgument;
    }
    queue_outbound(std::move(encoded.value()));
    ++input_events_sent_;
    return SessionCommandStatus::Ok;
  }

  SessionCommandStatus send_pen_input(const PenInputEvent& event) {
    if (is_terminal()) {
      return SessionCommandStatus::InvalidState;
    }
    if (state() != SessionState::Streaming ||
        !committed_stream_id_.has_value()) {
      return SessionCommandStatus::InvalidState;
    }
    const auto payload = encode_pen_input_payload(event);
    if (!payload) {
      return SessionCommandStatus::InvalidArgument;
    }
    Packet packet;
    packet.header.type = static_cast<std::uint8_t>(MessageType::Input);
    packet.header.session_nonce = config_.session_nonce;
    packet.header.video_stream_id = *committed_stream_id_;
    packet.header.seq = next_input_seq_++;
    packet.header.timestamp_us =
        event.timestamp_us != 0 ? event.timestamp_us : (now_ns() / 1000ULL);
    packet.header.payload_len =
        static_cast<std::uint32_t>(payload.value().size());
    packet.payload = payload.value();
    const auto encoded = encode_packet(packet);
    if (!encoded) {
      return SessionCommandStatus::InvalidArgument;
    }
    queue_outbound(std::move(encoded.value()));
    ++input_events_sent_;
    return SessionCommandStatus::Ok;
  }

  SessionCommandStatus request_work_mode(WorkMode mode) {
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
    if (mode == WorkMode::InputShare && !input_share_negotiated()) {
      return SessionCommandStatus::InvalidState;
    }
    const auto body = encode_set_work_mode(SetWorkModeMessage{mode, 0});
    if (!body) {
      return SessionCommandStatus::InvalidArgument;
    }
    last_work_mode_rejected_ = false;
    work_mode_ = mode;
    queue_control(ControlOpcode::SetWorkMode, 0, negotiated_stream()->config_id,
                  body.value(), 0);
    return SessionCommandStatus::Ok;
  }

  [[nodiscard]] bool last_work_mode_rejected() const {
    return last_work_mode_rejected_;
  }
  [[nodiscard]] std::uint64_t work_mode_rejection_count() const {
    return work_mode_rejection_count_;
  }
  [[nodiscard]] std::uint64_t work_mode_ack_revision() const {
    return work_mode_ack_revision_;
  }

  SessionCommandStatus request_stream_quality(
      const StreamQualityMessage& message) {
    if (is_terminal() || state() != SessionState::Streaming ||
        !negotiated_stream().has_value()) {
      return SessionCommandStatus::InvalidState;
    }
    StreamQualityMessage req = message;
    req.flags = 0;
    const auto body = encode_stream_quality(req);
    if (!body) {
      return SessionCommandStatus::InvalidArgument;
    }
    stream_quality_ = req;
    queue_control(ControlOpcode::SetStreamQuality, 0,
                  negotiated_stream()->config_id, body.value(), 0);
    return SessionCommandStatus::Ok;
  }

  [[nodiscard]] StreamQualityMessage stream_quality() const {
    return stream_quality_;
  }
  [[nodiscard]] const std::optional<TabletTargetInfoMessage>&
  tablet_target_info() const {
    return tablet_target_info_;
  }
  [[nodiscard]] std::uint64_t tablet_target_info_revision() const {
    return tablet_target_info_revision_;
  }

  [[nodiscard]] WorkMode work_mode() const { return work_mode_; }
  [[nodiscard]] HostCapabilities host_capabilities() const {
    return host_capabilities_;
  }

  void handle_touch_bar_control(const ControlMessage& message) {
    if (state() != SessionState::Streaming) {
      return;
    }
    if (message.opcode == ControlOpcode::TouchBarSpectrum) {
      for (auto& existing : received_touch_bar_messages_) {
        if (existing.opcode == ControlOpcode::TouchBarSpectrum) {
          existing.body = message.body;
          return;
        }
      }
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
    return std::exchange(received_touch_bar_messages_, {});
  }

  [[nodiscard]] bool peer_supports_text_input() const {
    return (host_capabilities_.input_capabilities & kInputCapTextInput) != 0;
  }

  [[nodiscard]] Result<bool> send_text_input(std::string_view utf8) {
    if (is_terminal() || state() != SessionState::Streaming ||
        !negotiated_stream().has_value()) {
      return Result<bool>::failure(ProtocolError{
          ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
          "TEXT_INPUT requires an active Streaming session"});
    }
    if (!peer_supports_text_input()) {
      return Result<bool>::failure(ProtocolError{
          ErrorCode::UnsupportedControlOpcode, ErrorAction::RejectLocalArgument,
          "peer does not advertise kInputCapTextInput"});
    }
    auto encoded = encode_text_input(TextInputMessage{std::string(utf8)});
    if (!encoded) {
      return Result<bool>::failure(encoded.error());
    }
    queue_control(ControlOpcode::TextInput, 0, negotiated_stream()->config_id,
                  std::move(encoded.value()), 0);
    return Result<bool>::success(true);
  }

  [[nodiscard]] bool peer_supports_clipboard_sync() const {
    return (host_capabilities_.input_capabilities & kInputCapClipboardSync) !=
           0;
  }

  [[nodiscard]] bool clipboard_sync_negotiated() const {
    return config_.supports_clipboard_sync && peer_supports_clipboard_sync();
  }

  [[nodiscard]] bool peer_supports_readiness_feedback() const {
    return (host_capabilities_.input_capabilities &
            kInputCapReadinessFeedback) != 0;
  }

  [[nodiscard]] bool readiness_feedback_negotiated() const {
    return config_.supports_readiness_feedback &&
           peer_supports_readiness_feedback();
  }

  [[nodiscard]] bool peer_supports_input_share() const {
    return (host_capabilities_.input_capabilities & kInputCapInputShare) != 0;
  }

  [[nodiscard]] bool input_share_negotiated() const {
    return config_.supports_input_share && peer_supports_input_share();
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

  std::uint64_t attach_surface() {
    if (surface_ == nullptr) {
      return 0;
    }
    surface_lease_.release();
    surface_generation_ = surface_->attach();
    auto lease = surface_->acquire();
    if (!lease.has_value()) {
      surface_generation_ = 0;
      return 0;
    }
    surface_lease_ = std::move(lease.value());
    return surface_generation_;
  }

  void invalidate_surface() {
    if (surface_ == nullptr) {
      return;
    }
    surface_->invalidate();
    surface_lease_.release();
    surface_generation_ = 0;
    received_frames_.clear();
  }

  [[nodiscard]] bool surface_available() const {
    if (surface_ == nullptr) {
      return true;
    }
    return surface_lease_.holds_reference() && surface_lease_.can_render() &&
           surface_->can_render(surface_generation_);
  }

  SessionCommandStatus request_idr() {
    if (is_terminal() || state() != SessionState::Streaming ||
        !committed_stream_id_.has_value()) {
      return SessionCommandStatus::InvalidState;
    }
    if (!recovery_gate_.begin_recovery()) {
      return SessionCommandStatus::Duplicate;
    }
    pending_unsolicited_recovery_seq_.reset();
    if (recovery_gate_.recovery_id().has_value()) {
      const std::uint32_t id = *recovery_gate_.recovery_id();
      queue_recovery_request(id);
      requested_recovery_id_ = id;
    }
    return SessionCommandStatus::Ok;
  }

  [[nodiscard]] bool acknowledge_external_recovery_idr() {
    if (is_terminal() || state() != SessionState::Streaming) {
      return false;
    }
    if (!recovery_gate_.acknowledge_external_recovery()) {
      return false;
    }
    requested_recovery_id_.reset();
    pending_unsolicited_recovery_seq_.reset();
    return true;
  }

  [[nodiscard]] bool recovery_gated() const { return recovery_gate_.gated(); }
  [[nodiscard]] const std::optional<std::uint32_t>& recovery_id() const {
    return recovery_gate_.recovery_id();
  }
  [[nodiscard]] const std::optional<ReceivedVideoFrame>& last_good_frame()
      const {
    return last_good_frame_;
  }

  void request_reconnect() {
    if (is_terminal() || state() == SessionState::Stopping) {
      return;
    }
    fail_with(SessionFailure::PeerReconnect, true);
  }

  void request_stop() {
    if (is_terminal() || state() == SessionState::Stopping) {
      return;
    }
    transition(SessionState::Stopping, std::nullopt);
    end_liveness();
    clear_outbound();
    cancel_pending_io();
  }

  void complete_stop() {
    if (state() != SessionState::Stopping) {
      return;
    }
    if (boundary_ != nullptr) {
      boundary_->drain_callbacks();
    }
    if (prepared_config_id_.has_value() && boundary_ != nullptr &&
        !discard_called_) {
      boundary_->discard_prepared_stream(*prepared_config_id_);
      discard_called_ = true;
    }
    if (pending_committed_stream_.has_value() && boundary_ != nullptr &&
        !rollback_called_) {
      boundary_->rollback_stream(pending_committed_stream_->config_id,
                                 pending_committed_stream_->video_stream_id);
      rollback_called_ = true;
    }
    release_active_stream_once();
    invalidate_surface();
    prepared_config_id_.reset();
    prepared_profile_.reset();
    prepared_stream_id_.reset();
    pending_committed_stream_.reset();
    previous_stream_.reset();
    received_frames_.clear();
    received_audio_frames_.clear();
    clear_clipboard_state();
    clear_v120_control_state();
    transition(SessionState::Stopped, std::nullopt);
  }

  void release_active_stream_once() {
    if (!negotiated_stream().has_value() || active_stream_released_ ||
        boundary_ == nullptr) {
      return;
    }
    boundary_->release_stream(negotiated_stream()->config_id,
                              negotiated_stream()->video_stream_id);
    active_stream_released_ = true;
  }

  [[nodiscard]] const std::optional<ReconfigurationStatus>& reconfiguration()
      const {
    return reconfiguration_;
  }

  void set_commit_history(std::uint32_t config_id, const StreamProfile& profile,
                          std::uint32_t stream_id) {
    last_committed_config_id_ = config_id;
    last_committed_profile_ = profile;
    last_committed_stream_id_ = stream_id;
    last_commit_succeeded_ = true;
    highest_config_id_ = std::max(highest_config_id_, config_id);
  }

  void abort_prepared_configuration(std::uint32_t config_id,
                                    SessionFailure failure, bool notify_peer,
                                    bool commit_was_attempted) {
    if (!prepared_config_id_.has_value() || *prepared_config_id_ != config_id) {
      return;
    }
    const auto stream_id = prepared_stream_id_;
    if (boundary_ != nullptr) {
      if (commit_was_attempted && stream_id.has_value()) {
        if (!rollback_called_) {
          boundary_->rollback_stream(config_id, *stream_id);
          rollback_called_ = true;
        }
      } else if (!discard_called_) {
        boundary_->discard_prepared_stream(config_id);
        discard_called_ = true;
      }
    }
    last_failed_config_id_ = config_id;
    last_failed_reason_ = failure;
    reconfiguration_ = ReconfigurationStatus{
        config_id, ReconfigurationPhase::Failed, failure, false};
    prepared_config_id_.reset();
    prepared_profile_.reset();
    prepared_stream_id_.reset();
    awaiting_reconfiguration_idr_ = false;
    const SessionState rollback_state =
        reconfiguration_previous_state_.value_or(SessionState::Streaming);
    if (previous_stream_.has_value()) {
      const std::uint32_t previous_stream_id =
          previous_stream_->video_stream_id;
      committed_stream_id_ = previous_stream_id;
      if (commit_was_attempted) {
        retarget_decoder_stream(previous_stream_id);
        awaiting_rollback_idr_ = true;
      }
      transition(rollback_state, std::nullopt);
    } else {
      transition(rollback_state, std::nullopt);
    }
    if (notify_peer) {
      queue_control(ControlOpcode::ProtocolError, 0, config_id,
                    {static_cast<std::uint8_t>(failure)}, 0);
    }
  }

  void abort_reconfiguration(SessionFailure failure, bool notify_peer) {
    if (prepared_config_id_.has_value()) {
      abort_prepared_configuration(*prepared_config_id_, failure, notify_peer,
                                   pending_committed_stream_.has_value());
      return;
    }
    if (pending_committed_stream_.has_value() && previous_stream_.has_value()) {
      const std::uint32_t failed_config_id =
          pending_committed_stream_->config_id;
      const std::uint32_t failed_stream_id =
          pending_committed_stream_->video_stream_id;
      if (boundary_ != nullptr && !rollback_called_) {
        boundary_->rollback_stream(failed_config_id, failed_stream_id);
        rollback_called_ = true;
      }
      reconfiguration_ = ReconfigurationStatus{
          failed_config_id, ReconfigurationPhase::Failed, failure, false};
      pending_committed_stream_.reset();
      awaiting_reconfiguration_idr_ = false;
      committed_stream_id_ = previous_stream_->video_stream_id;
      retarget_decoder_stream(*committed_stream_id_);
      awaiting_rollback_idr_ = true;
      rolled_back_config_ids_.insert(failed_config_id);
      previous_stream_.reset();
      transition(
          reconfiguration_previous_state_.value_or(SessionState::Streaming),
          std::nullopt);
      if (notify_peer) {
        queue_control(ControlOpcode::ProtocolError, 0, failed_config_id,
                      {static_cast<std::uint8_t>(failure)}, 0);
      }
      return;
    }
    if (reconfiguration_previous_state_.has_value() &&
        negotiated_stream().has_value()) {
      const SessionState rollback_state = *reconfiguration_previous_state_;
      reconfiguration_previous_state_.reset();
      const std::uint32_t config_id = negotiated_stream()->config_id;
      last_failed_config_id_ = config_id;
      last_failed_reason_ = failure;
      reconfiguration_ = ReconfigurationStatus{
          config_id, ReconfigurationPhase::Failed, failure, false};
      transition(rollback_state, std::nullopt);
      if (notify_peer) {
        queue_control(ControlOpcode::ProtocolError, 0, config_id,
                      {static_cast<std::uint8_t>(failure)}, 0);
      }
      return;
    }
    fail_with(failure, notify_peer);
  }

  void handle_stage_timeout() override {
    const auto failure =
        timeout_reason().value_or(SessionFailure::UnexpectedMessage);
    if (state() == SessionState::Reconfiguring) {
      abort_reconfiguration(failure, true);
      return;
    }
    if (state() == SessionState::AwaitingFirstIdr &&
        previous_stream_.has_value()) {
      abort_reconfiguration(failure, true);
      return;
    }
    EndpointCore::handle_stage_timeout();
  }

  void on_terminal_failure() override {
    end_liveness();
    if (boundary_ != nullptr) {
      boundary_->drain_callbacks();
    }
    if (prepared_config_id_.has_value() && boundary_ != nullptr &&
        !discard_called_) {
      boundary_->discard_prepared_stream(*prepared_config_id_);
      discard_called_ = true;
    }
    if (pending_committed_stream_.has_value() && boundary_ != nullptr &&
        !rollback_called_) {
      boundary_->rollback_stream(pending_committed_stream_->config_id,
                                 pending_committed_stream_->video_stream_id);
      rollback_called_ = true;
    }
    release_active_stream_once();
    invalidate_surface();
    received_frames_.clear();
    received_audio_frames_.clear();
    clear_clipboard_state();
    clear_v120_control_state();
  }

  DeviceSessionConfig config_;
  DeviceBoundary* boundary_;
  std::optional<std::uint32_t> prepared_config_id_;
  std::optional<StreamProfile> prepared_profile_;
  std::optional<std::uint32_t> committed_stream_id_;
  std::optional<SessionState> reconfiguration_previous_state_;
  std::optional<std::uint32_t> prepared_stream_id_;
  std::optional<NegotiatedStream> previous_stream_;
  std::optional<NegotiatedStream> pending_committed_stream_;
  std::optional<ReconfigurationStatus> reconfiguration_;
  std::optional<std::uint32_t> last_failed_config_id_;
  std::optional<SessionFailure> last_failed_reason_;
  std::optional<std::uint32_t> last_committed_config_id_;
  std::optional<StreamProfile> last_committed_profile_;
  std::optional<std::uint32_t> last_committed_stream_id_;
  std::uint32_t highest_config_id_{};
  SurfaceOwner* surface_;
  SurfaceLease surface_lease_;
  std::uint64_t surface_generation_{};
  bool last_commit_succeeded_{};
  bool last_commit_was_reconfiguration_{};
  std::set<std::uint32_t> rolled_back_config_ids_;
  bool discard_called_{};
  bool rollback_called_{};
  bool released_previous_stream_{};
  bool active_stream_released_{};
  bool awaiting_reconfiguration_idr_{};
  bool awaiting_rollback_idr_{};
  std::vector<ReceivedVideoFrame> received_frames_;
  std::vector<ReceivedAudioFrame> received_audio_frames_;
  DeviceRecoveryGate recovery_gate_;
  std::optional<ReceivedVideoFrame> last_good_frame_;
  std::optional<std::uint32_t> requested_recovery_id_;
  std::optional<std::uint32_t> pending_unsolicited_recovery_seq_;
  struct PendingClockRequest {
    std::uint32_t seq{};
    std::uint64_t t0_ns{};
  };
  std::vector<PendingClockRequest> pending_clock_requests_;
  ClockSyncEstimator clock_estimator_;
  std::uint32_t next_clock_seq_{1};
  std::uint32_t next_input_seq_{1};
  std::uint64_t input_events_sent_{};
  WorkMode work_mode_{WorkMode::ExtendedDisplay};
  bool last_work_mode_rejected_{};
  std::uint64_t work_mode_rejection_count_{};
  std::uint64_t work_mode_ack_revision_{};
  StreamQualityMessage stream_quality_{};
  std::optional<TabletTargetInfoMessage> tablet_target_info_;
  std::uint64_t tablet_target_info_revision_{};
  HostCapabilities host_capabilities_{};
  std::vector<ReceivedTouchBarMessage> received_touch_bar_messages_;
  std::vector<SessionReadinessMessage> readiness_messages_;
  std::vector<InputShareControlMessage> input_share_control_messages_;
};

DeviceSession::DeviceSession(ByteIo& io, MonotonicClock& clock,
                             DeviceSessionConfig config,
                             DeviceBoundary* boundary, SurfaceOwner* surface)
    : impl_(std::make_unique<Impl>(io, clock, std::move(config), boundary,
                                   surface)) {}

DeviceSession::~DeviceSession() = default;

void DeviceSession::start() { impl_->start(); }
void DeviceSession::pump() { impl_->pump(); }

SessionState DeviceSession::state() const { return impl_->state(); }
bool DeviceSession::is_terminal() const { return impl_->is_terminal(); }
std::optional<SessionFailure> DeviceSession::failure() const {
  return impl_->failure();
}
std::string_view DeviceSession::failure_detail() const {
  return impl_->failure_detail();
}
std::uint32_t DeviceSession::session_nonce() const {
  return impl_->session_nonce();
}
std::uint32_t DeviceSession::video_stream_id() const {
  return impl_->negotiated_stream().has_value()
             ? impl_->negotiated_stream()->video_stream_id
             : 0;
}
const std::optional<NegotiatedStream>& DeviceSession::negotiated_stream()
    const {
  return impl_->negotiated_stream();
}
const std::optional<ReconfigurationStatus>& DeviceSession::reconfiguration()
    const {
  return impl_->reconfiguration();
}
std::uint64_t DeviceSession::attach_surface() { return impl_->attach_surface(); }
void DeviceSession::invalidate_surface() { impl_->invalidate_surface(); }
bool DeviceSession::surface_available() const {
  return impl_->surface_available();
}
void DeviceSession::request_reconnect() { impl_->request_reconnect(); }
void DeviceSession::request_stop() { impl_->request_stop(); }
void DeviceSession::complete_stop() { impl_->complete_stop(); }
void DeviceSession::stop() {
  request_stop();
  complete_stop();
}
std::vector<ReceivedVideoFrame> DeviceSession::take_video_frames() {
  return impl_->take_video_frames();
}
std::vector<ReceivedAudioFrame> DeviceSession::take_audio_frames() {
  return impl_->take_audio_frames();
}
AudioSendStatus DeviceSession::send_uplink_audio_frame(
    const AudioFrame& frame, std::uint64_t timestamp_us) {
  return impl_->send_uplink_audio_frame(frame, timestamp_us);
}
std::size_t DeviceSession::pending_uplink_audio_packets() const {
  return impl_->pending_uplink_audio_packets();
}
SessionCommandStatus DeviceSession::send_input(const InputEvent& event) {
  return impl_->send_input(event);
}
SessionCommandStatus DeviceSession::send_pen_input(const PenInputEvent& event) {
  return impl_->send_pen_input(event);
}
SessionCommandStatus DeviceSession::request_work_mode(WorkMode mode) {
  return impl_->request_work_mode(mode);
}
bool DeviceSession::last_work_mode_rejected() const {
  return impl_->last_work_mode_rejected();
}
std::uint64_t DeviceSession::work_mode_rejection_count() const {
  return impl_->work_mode_rejection_count();
}
std::uint64_t DeviceSession::work_mode_ack_revision() const {
  return impl_->work_mode_ack_revision();
}
SessionCommandStatus DeviceSession::request_stream_quality(
    const StreamQualityMessage& message) {
  return impl_->request_stream_quality(message);
}
StreamQualityMessage DeviceSession::stream_quality() const {
  return impl_->stream_quality();
}
const std::optional<TabletTargetInfoMessage>&
DeviceSession::tablet_target_info() const {
  return impl_->tablet_target_info();
}
std::uint64_t DeviceSession::tablet_target_info_revision() const {
  return impl_->tablet_target_info_revision();
}
SessionCommandStatus DeviceSession::send_touch_bar_message(
    ControlOpcode opcode, std::span<const std::uint8_t> body) {
  return impl_->send_touch_bar_message(opcode, body);
}
std::vector<ReceivedTouchBarMessage> DeviceSession::take_touch_bar_messages() {
  return impl_->take_touch_bar_messages();
}
bool DeviceSession::peer_supports_text_input() const {
  return impl_->peer_supports_text_input();
}
Result<bool> DeviceSession::send_text_input(std::string_view utf8) {
  return impl_->send_text_input(utf8);
}
bool DeviceSession::peer_supports_clipboard_sync() const {
  return impl_->peer_supports_clipboard_sync();
}
bool DeviceSession::clipboard_sync_negotiated() const {
  return impl_->clipboard_sync_negotiated();
}
ClipboardSendStatus DeviceSession::send_clipboard_text(std::string_view utf8) {
  return impl_->send_clipboard_text(utf8);
}
std::vector<ReceivedClipboardText> DeviceSession::take_clipboard_texts() {
  return impl_->take_clipboard_texts();
}
SessionCommandStatus DeviceSession::send_color_profile(
    const ColorProfileMessage& message) {
  return impl_->send_color_profile(message);
}
std::vector<ColorProfileMessage> DeviceSession::take_color_profile_messages() {
  return impl_->take_color_profile_messages();
}
ColorProfileMessage DeviceSession::color_profile() const {
  return impl_->color_profile();
}
std::uint64_t DeviceSession::color_profile_revision() const {
  return impl_->color_profile_revision();
}
SessionCommandStatus DeviceSession::send_mic_control(
    const MicControlMessage& message) {
  return impl_->send_mic_control(message);
}
std::vector<MicControlMessage> DeviceSession::take_mic_control_messages() {
  return impl_->take_mic_control_messages();
}
SessionCommandStatus DeviceSession::send_lan_video_config(
    const LanVideoConfigMessage& message) {
  return impl_->send_lan_video_config(message);
}
std::vector<LanVideoConfigMessage>
DeviceSession::take_lan_video_config_messages() {
  return impl_->take_lan_video_config_messages();
}
const std::optional<LanVideoConfigMessage>& DeviceSession::lan_video_config()
    const {
  return impl_->lan_video_config();
}
std::uint64_t DeviceSession::lan_video_config_revision() const {
  return impl_->lan_video_config_revision();
}
SessionCommandStatus DeviceSession::send_lan_transport_feedback(
    const LanTransportFeedbackMessage& message) {
  return impl_->send_lan_transport_feedback(message);
}
std::vector<LanTransportFeedbackMessage>
DeviceSession::take_lan_transport_feedback_messages() {
  return impl_->take_lan_transport_feedback_messages();
}
const std::optional<LanTransportFeedbackMessage>&
DeviceSession::last_lan_transport_feedback() const {
  return impl_->last_lan_transport_feedback();
}
bool DeviceSession::peer_supports_readiness_feedback() const {
  return impl_->peer_supports_readiness_feedback();
}
bool DeviceSession::readiness_feedback_negotiated() const {
  return impl_->readiness_feedback_negotiated();
}
bool DeviceSession::peer_supports_input_share() const {
  return impl_->peer_supports_input_share();
}
bool DeviceSession::input_share_negotiated() const {
  return impl_->input_share_negotiated();
}
SessionCommandStatus DeviceSession::send_session_readiness(
    const SessionReadinessMessage& message) {
  return impl_->send_session_readiness(message);
}
std::vector<SessionReadinessMessage>
DeviceSession::take_session_readiness_messages() {
  return impl_->take_session_readiness_messages();
}
SessionCommandStatus DeviceSession::send_input_share_control(
    const InputShareControlMessage& message) {
  return impl_->send_input_share_control(message);
}
std::vector<InputShareControlMessage>
DeviceSession::take_input_share_control_messages() {
  return impl_->take_input_share_control_messages();
}
WorkMode DeviceSession::work_mode() const { return impl_->work_mode(); }
HostCapabilities DeviceSession::host_capabilities() const {
  return impl_->host_capabilities();
}
SessionCommandStatus DeviceSession::request_idr() {
  return impl_->request_idr();
}
bool DeviceSession::acknowledge_external_recovery_idr() {
  return impl_->acknowledge_external_recovery_idr();
}
SessionCommandStatus DeviceSession::request_clock_sync() {
  return impl_->request_clock_sync();
}
const std::optional<ClockEstimate>& DeviceSession::clock_estimate() const {
  return impl_->clock_estimate();
}
bool DeviceSession::recovery_gated() const { return impl_->recovery_gated(); }
const std::optional<std::uint32_t>& DeviceSession::recovery_id() const {
  return impl_->recovery_id();
}
const std::optional<ReceivedVideoFrame>& DeviceSession::last_good_frame()
    const {
  return impl_->last_good_frame();
}

}  // namespace deskmate::protocol
