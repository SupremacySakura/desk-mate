#pragma once

#include "deskmate/session.hpp"

#include "deskmate/message_stream.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace deskmate::protocol::detail {

constexpr std::uint8_t kCapabilityEncodingVersion = 1;
constexpr std::uint8_t kProfileEncodingVersion = 1;
constexpr std::uint8_t kCommitAckFirstIdrStage = 2;
constexpr std::size_t kMaxPendingLowPriorityOutbound = 36;
constexpr std::size_t kMaxQueuedClipboardTexts = 32;
constexpr std::size_t kMaxQueuedV120ControlMessages = 64;

std::vector<std::uint8_t> write_u32(std::uint32_t value);
std::uint32_t read_u16(std::span<const std::uint8_t> bytes, std::size_t offset);
std::uint32_t read_u32(std::span<const std::uint8_t> bytes, std::size_t offset);
void append_u16(std::vector<std::uint8_t>& bytes, std::uint16_t value);

ProtocolError local_error(ErrorCode code, std::string_view detail);
ProtocolError wire_error(ErrorCode code, std::string_view detail);

template <typename T>
bool contains_value(const std::vector<T>& values, T target) {
  return std::find(values.begin(), values.end(), target) != values.end();
}

template <typename T>
bool has_valid_tags(const std::vector<T>& values, std::uint8_t maximum) {
  for (const T value : values) {
    if (static_cast<std::uint8_t>(value) == 0 ||
        static_cast<std::uint8_t>(value) > maximum) {
      return false;
    }
  }
  return true;
}

bool supports_profile(const CapabilitySet& capabilities,
                      const StreamProfile& profile);
bool supports_mirror_profile(const CapabilitySet& capabilities,
                             const StreamProfile& profile);
std::optional<StreamProfile> intersect_capabilities(
    const CapabilitySet& host, const CapabilitySet& device,
    bool accept_device_resolution = false);
std::optional<SessionFailure> decode_failure_body(
    const std::vector<std::uint8_t>& body);
std::optional<std::uint32_t> decode_stream_id_body(
    const std::vector<std::uint8_t>& body);
std::optional<std::uint32_t> decode_stream_id_prefix(
    const std::vector<std::uint8_t>& body);
std::vector<std::uint8_t> commit_ack_body(std::uint32_t video_stream_id,
                                          bool first_idr_confirmed);
std::uint64_t saturating_add(std::uint64_t left, std::uint64_t right);
bool validate_limits(const SessionLimits& limits);
bool validate_capabilities_for_encode(const CapabilitySet& capabilities);

class EndpointCore {
 public:
  EndpointCore(ByteIo& io, MonotonicClock& clock, SessionLimits limits,
               std::uint32_t expected_session_nonce);

  EndpointCore(const EndpointCore&) = delete;
  EndpointCore& operator=(const EndpointCore&) = delete;
  virtual ~EndpointCore() = default;

  virtual void pump();

  [[nodiscard]] SessionState state() const { return state_; }
  [[nodiscard]] bool is_terminal() const {
    return state_ == SessionState::Failed || state_ == SessionState::Stopped;
  }
  [[nodiscard]] std::optional<SessionFailure> failure() const {
    return failure_;
  }
  [[nodiscard]] std::string_view failure_detail() const {
    return failure_.has_value() ? session_failure_name(*failure_)
                                : std::string_view{};
  }
  [[nodiscard]] std::uint32_t session_nonce() const { return session_nonce_; }
  [[nodiscard]] const std::optional<NegotiatedStream>& negotiated_stream()
      const {
    return negotiated_;
  }

 protected:
  void mark_started(SessionState state, SessionFailure timeout_failure);
  [[nodiscard]] bool started() const { return started_; }
  void transition(SessionState state,
                  std::optional<SessionFailure> timeout_failure);
  void begin_liveness();
  void end_liveness() { liveness_active_ = false; }
  void mark_valid_message();
  void cancel_pending_io() { io_.cancel(); }
  void clear_outbound() noexcept;
  void record_failure(SessionFailure failure) { failure_ = failure; }
  void set_session_nonce(std::uint32_t nonce,
                         std::uint32_t video_stream_id = 0);
  void update_decoder_stream(std::uint32_t video_stream_id);
  void reset_decoder_stream(std::uint32_t video_stream_id);
  void retarget_decoder_stream(std::uint32_t video_stream_id);
  [[nodiscard]] const std::optional<Header>& active_video_header()
      const noexcept {
    return decoder_.active_video_header();
  }
  void set_negotiated_stream(NegotiatedStream stream);
  void fail_with(SessionFailure failure, bool send_wire_error);
  void queue_control(ControlOpcode opcode, std::uint32_t proto_rev,
                     std::uint32_t config_id, std::vector<std::uint8_t> body,
                     std::uint32_t header_video_stream_id);
  void queue_low_priority_control(ControlOpcode opcode, std::uint32_t proto_rev,
                                  std::uint32_t config_id,
                                  std::vector<std::uint8_t> body,
                                  std::uint32_t header_video_stream_id);
  void queue_bytes(std::vector<std::uint8_t> bytes);
  [[nodiscard]] ClipboardSendStatus send_clipboard_text_impl(
      std::string_view utf8, bool negotiated, std::uint32_t config_id);
  void handle_clipboard_sync_impl(const ControlMessage& message,
                                  bool negotiated, std::uint32_t config_id);
  [[nodiscard]] std::vector<ReceivedClipboardText> take_clipboard_texts_impl();
  void clear_clipboard_state() noexcept;
  [[nodiscard]] SessionCommandStatus send_color_profile_impl(
      const ColorProfileMessage& message, std::uint32_t config_id);
  void handle_set_color_profile_impl(const Header& header,
                                     const ControlMessage& message);
  [[nodiscard]] std::vector<ColorProfileMessage>
  take_color_profile_messages_impl();
  [[nodiscard]] ColorProfileMessage color_profile_impl() const {
    return color_profile_;
  }
  [[nodiscard]] std::uint64_t color_profile_revision_impl() const {
    return color_profile_revision_;
  }
  [[nodiscard]] SessionCommandStatus send_mic_control_impl(
      const MicControlMessage& message, std::uint32_t config_id);
  void handle_mic_control_impl(const Header& header,
                               const ControlMessage& message);
  [[nodiscard]] std::vector<MicControlMessage> take_mic_control_messages_impl();
  [[nodiscard]] SessionCommandStatus send_lan_video_config_impl(
      const LanVideoConfigMessage& message, std::uint32_t config_id);
  void handle_lan_video_config_impl(const Header& header,
                                    const ControlMessage& message);
  [[nodiscard]] std::vector<LanVideoConfigMessage>
  take_lan_video_config_messages_impl();
  [[nodiscard]] const std::optional<LanVideoConfigMessage>&
  lan_video_config_impl() const {
    return lan_video_config_;
  }
  [[nodiscard]] std::uint64_t lan_video_config_revision_impl() const {
    return lan_video_config_revision_;
  }
  [[nodiscard]] SessionCommandStatus send_lan_transport_feedback_impl(
      const LanTransportFeedbackMessage& message, std::uint32_t config_id);
  void handle_lan_transport_feedback_impl(const Header& header,
                                          const ControlMessage& message);
  [[nodiscard]] std::vector<LanTransportFeedbackMessage>
  take_lan_transport_feedback_messages_impl();
  [[nodiscard]] const std::optional<LanTransportFeedbackMessage>&
  last_lan_transport_feedback_impl() const {
    return last_lan_transport_feedback_;
  }
  void clear_v120_control_state() noexcept;
  void queue_audio_outbound(std::vector<std::uint8_t> bytes);
  [[nodiscard]] std::size_t pending_audio_outbound() const noexcept {
    return audio_outbound_.size();
  }
  [[nodiscard]] std::uint32_t next_video_seq() { return next_video_seq_++; }
  [[nodiscard]] std::uint32_t next_audio_seq() { return next_audio_seq_++; }
  void queue_clock(const ClockMessage& message, std::uint32_t seq);
  [[nodiscard]] std::uint64_t now_ns() const { return clock_.now_ns(); }
  [[nodiscard]] std::optional<SessionFailure> timeout_reason() const {
    return timeout_failure_;
  }
  [[nodiscard]] const SessionLimits& limits() const { return limits_; }

  virtual void queue_outbound(std::vector<std::uint8_t> bytes) {
    outbound_.push_back(std::move(bytes));
  }
  virtual void queue_low_priority_outbound(std::vector<std::uint8_t> bytes) {
    while (low_priority_outbound_.size() >= kMaxPendingLowPriorityOutbound) {
      low_priority_outbound_.pop_front();
    }
    low_priority_outbound_.push_back(std::move(bytes));
  }
  virtual void flush_outbound() { flush(); }
  [[nodiscard]] virtual std::uint64_t heartbeat_interval_ns() const {
    return kHeartbeatIntervalNs;
  }

  virtual void process_control(const Header& header,
                               const ControlMessage& message) = 0;
  virtual void process_clock(const Header& header,
                             std::span<const std::uint8_t> payload) = 0;
  virtual void process_recovery_event(const StreamEvent&) {}
  virtual void finish_receive_cycle() {}
  virtual void process_video(const Header& header,
                             std::vector<std::uint8_t> payload,
                             std::optional<std::uint32_t> recovery_id) = 0;
  virtual void process_input(const Header&, std::span<const std::uint8_t>) {}
  virtual void process_audio(const Header&, std::span<const std::uint8_t>) {}
  virtual void on_terminal_begin() {}
  virtual void on_terminal_failure() {}
  virtual void handle_stage_timeout();

 private:
  void arm_timeout(SessionFailure failure);
  void disarm_timeout();
  void process_event(StreamEvent event);
  void maybe_send_heartbeat();
  void flush();
  [[nodiscard]] bool write_front_packet();
  [[nodiscard]] std::optional<std::vector<std::uint8_t>> encode_control_packet(
      ControlOpcode opcode, std::uint32_t proto_rev, std::uint32_t config_id,
      std::vector<std::uint8_t> body, std::uint32_t header_video_stream_id);

  ByteIo& io_;
  MonotonicClock& clock_;
  SessionLimits limits_;
  MessageStreamDecoder decoder_;
  SessionState state_{SessionState::Idle};
  std::optional<SessionFailure> failure_;
  std::optional<SessionFailure> timeout_failure_;
  std::optional<std::uint64_t> deadline_ns_;
  std::optional<NegotiatedStream> negotiated_;
  std::deque<std::vector<std::uint8_t>> outbound_;
  std::deque<std::vector<std::uint8_t>> audio_outbound_;
  std::deque<std::vector<std::uint8_t>> low_priority_outbound_;
  std::size_t write_offset_{};
  bool outbound_front_is_low_priority_{};
  std::uint32_t session_nonce_{};
  std::uint32_t next_control_seq_{1};
  std::uint32_t next_video_seq_{1};
  std::uint32_t next_audio_seq_{1};
  std::uint32_t next_clipboard_transfer_id_{1};
  ClipboardReassembler clipboard_reassembler_;
  std::vector<ReceivedClipboardText> received_clipboard_texts_;
  ColorProfileMessage color_profile_{};
  std::uint64_t color_profile_revision_{};
  std::vector<ColorProfileMessage> received_color_profiles_;
  std::vector<MicControlMessage> received_mic_controls_;
  std::optional<LanVideoConfigMessage> lan_video_config_;
  std::uint64_t lan_video_config_revision_{};
  std::vector<LanVideoConfigMessage> received_lan_video_configs_;
  std::optional<LanTransportFeedbackMessage> last_lan_transport_feedback_;
  std::vector<LanTransportFeedbackMessage> received_lan_transport_feedbacks_;
  bool started_{};
  bool liveness_active_{};
  std::uint64_t last_valid_message_ns_{};
  std::uint64_t next_heartbeat_ns_{};
};

}  // namespace deskmate::protocol::detail
