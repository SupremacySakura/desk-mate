#pragma once

#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/session_clock.hpp"
#include "deskmate/session_surface.hpp"
#include "deskmate/session_types.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace deskmate::protocol {

struct OrderedHostInputItem {
  std::uint64_t seq{0};
  bool is_text{false};
  InputEvent input{};
  TextInputMessage text{};
};

class HostSession {
 public:
  HostSession(ByteIo& io, MonotonicClock& clock, HostSessionConfig config,
              HostBoundary* boundary = nullptr);
  ~HostSession();

  HostSession(const HostSession&) = delete;
  HostSession& operator=(const HostSession&) = delete;

  void start();
  void pump();

  [[nodiscard]] SessionState state() const;
  [[nodiscard]] bool is_terminal() const;
  [[nodiscard]] std::optional<SessionFailure> failure() const;
  [[nodiscard]] std::string_view failure_detail() const;
  [[nodiscard]] std::uint32_t session_nonce() const;
  [[nodiscard]] const std::optional<NegotiatedStream>& negotiated_stream() const;
  [[nodiscard]] const std::optional<NegotiatedStream>& active_video_stream()
      const;
  [[nodiscard]] const std::optional<CapabilitySet>& peer_capabilities() const;
  [[nodiscard]] ClientPlatform peer_platform() const;
  [[nodiscard]] const std::optional<SchedulerIdrRequest>& pending_idr_request()
      const;
  // Marks a pending peer recovery IDR as satisfied after it was delivered
  // directly over an authenticated external transport (e.g. LAN UDP+FEC).
  [[nodiscard]] bool acknowledge_external_recovery_idr(
      std::uint32_t recovery_id);
  [[nodiscard]] const std::optional<SchedulerRecoveryCompletion>&
  last_recovery_completion() const;
  [[nodiscard]] SchedulerRecoveryStats recovery_stats() const;
  [[nodiscard]] SchedulerOutputStats output_stats() const;
  [[nodiscard]] std::size_t pending_recovery_count() const;
  [[nodiscard]] std::vector<SchedulerRecoveryRecord> recovery_records() const;
  [[nodiscard]] bool has_pending_output() const;
  [[nodiscard]] std::size_t pending_video_bytes() const;
  [[nodiscard]] bool capture_encoding_intent() const;
  [[nodiscard]] bool input_injection_intent() const;
  [[nodiscard]] bool pause_acknowledged() const;
  [[nodiscard]] bool extended_display_present() const;
  [[nodiscard]] WorkMode work_mode() const;
  void set_mirror_available(bool available);
  [[nodiscard]] bool mirror_available() const;
  void set_input_share_available(bool available);
  [[nodiscard]] bool input_share_available() const;
  [[nodiscard]] SessionCommandStatus set_work_mode(WorkMode mode);
  [[nodiscard]] StreamQualityMessage stream_quality() const;
  [[nodiscard]] std::uint64_t stream_quality_revision() const;
  void set_host_capabilities(HostCapabilities capabilities);
  [[nodiscard]] HostVideoState video_state() const;
  [[nodiscard]] HostInputState input_state() const;
  [[nodiscard]] SessionCommandStatus handle_host_event(HostEvent event);
  void request_disconnect();
  void request_stop();
  void complete_stop();
  void stop();
  [[nodiscard]] SessionCommandStatus pause();
  [[nodiscard]] SessionCommandStatus resume(const StreamProfile& profile,
                                           std::uint32_t config_id,
                                           std::uint32_t video_stream_id);
  [[nodiscard]] SessionCommandStatus reconfigure(
      const StreamProfile& profile, std::uint32_t config_id,
      std::uint32_t video_stream_id);
  // Aborts an in-flight reconfiguration that is waiting for the host's first
  // IDR (e.g. when the new hardware encoder fails to initialize), rolling both
  // host and peer back to the previous stream so the host can immediately
  // fall back or renegotiate another encoder.
  [[nodiscard]] bool cancel_pending_reconfiguration();
  [[nodiscard]] SessionCommandStatus request_clock_sync();
  [[nodiscard]] const std::optional<ReconfigurationStatus>& reconfiguration() const;
  [[nodiscard]] const std::optional<ClockEstimate>& clock_estimate() const;
  [[nodiscard]] VideoSendStatus send_video_frame(
      std::span<const std::uint8_t> payload, std::uint64_t timestamp_us,
      bool keyframe);
  [[nodiscard]] AudioSendStatus send_audio_frame(const AudioFrame& frame,
                                                 std::uint64_t timestamp_us);
  [[nodiscard]] std::vector<ReceivedAudioFrame> take_uplink_audio_frames();
  // Returns only events accepted while `Streaming` and while input injection is
  // permitted by the current Host state.
  [[nodiscard]] std::vector<InputEvent> take_input_events();
  [[nodiscard]] std::vector<PenInputEvent> take_pen_input_events();
  [[nodiscard]] std::vector<TextInputMessage> take_text_input_messages();
  [[nodiscard]] std::vector<OrderedHostInputItem> take_ordered_input_and_text();
  [[nodiscard]] std::uint64_t text_input_messages_dropped() const;
  [[nodiscard]] SessionCommandStatus send_tablet_target_info(
      const TabletTargetInfoMessage& info);
  [[nodiscard]] const std::optional<TabletTargetInfoMessage>&
  tablet_target_info() const;
  [[nodiscard]] SessionCommandStatus send_touch_bar_message(
      ControlOpcode opcode, std::span<const std::uint8_t> body);
  [[nodiscard]] std::vector<ReceivedTouchBarMessage> take_touch_bar_messages();
  [[nodiscard]] bool peer_supports_clipboard_sync() const;
  [[nodiscard]] bool clipboard_sync_negotiated() const;
  [[nodiscard]] ClipboardSendStatus send_clipboard_text(std::string_view utf8);
  [[nodiscard]] std::vector<ReceivedClipboardText> take_clipboard_texts();
  [[nodiscard]] SessionCommandStatus send_color_profile(
      const ColorProfileMessage& message);
  [[nodiscard]] std::vector<ColorProfileMessage> take_color_profile_messages();
  [[nodiscard]] ColorProfileMessage color_profile() const;
  [[nodiscard]] std::uint64_t color_profile_revision() const;
  [[nodiscard]] SessionCommandStatus send_mic_control(
      const MicControlMessage& message);
  [[nodiscard]] std::vector<MicControlMessage> take_mic_control_messages();
  [[nodiscard]] SessionCommandStatus send_lan_video_config(
      const LanVideoConfigMessage& message);
  [[nodiscard]] std::vector<LanVideoConfigMessage>
  take_lan_video_config_messages();
  [[nodiscard]] const std::optional<LanVideoConfigMessage>& lan_video_config()
      const;
  [[nodiscard]] std::uint64_t lan_video_config_revision() const;
  [[nodiscard]] SessionCommandStatus send_lan_transport_feedback(
      const LanTransportFeedbackMessage& message);
  [[nodiscard]] std::vector<LanTransportFeedbackMessage>
  take_lan_transport_feedback_messages();
  [[nodiscard]] const std::optional<LanTransportFeedbackMessage>&
  last_lan_transport_feedback() const;
  [[nodiscard]] bool peer_supports_readiness_feedback() const;
  [[nodiscard]] bool readiness_feedback_negotiated() const;
  [[nodiscard]] bool peer_supports_input_share() const;
  [[nodiscard]] bool input_share_negotiated() const;
  [[nodiscard]] SessionCommandStatus send_session_readiness(
      const SessionReadinessMessage& message);
  [[nodiscard]] std::vector<SessionReadinessMessage>
  take_session_readiness_messages();
  [[nodiscard]] SessionCommandStatus send_input_share_control(
      const InputShareControlMessage& message);
  [[nodiscard]] std::vector<InputShareControlMessage>
  take_input_share_control_messages();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class DeviceSession {
 public:
  DeviceSession(ByteIo& io, MonotonicClock& clock, DeviceSessionConfig config,
                DeviceBoundary* boundary = nullptr,
                SurfaceOwner* surface = nullptr);
  ~DeviceSession();

  DeviceSession(const DeviceSession&) = delete;
  DeviceSession& operator=(const DeviceSession&) = delete;

  void start();
  void pump();

  [[nodiscard]] SessionState state() const;
  [[nodiscard]] bool is_terminal() const;
  [[nodiscard]] std::optional<SessionFailure> failure() const;
  [[nodiscard]] std::string_view failure_detail() const;
  [[nodiscard]] std::uint32_t session_nonce() const;
  [[nodiscard]] std::uint32_t video_stream_id() const;
  [[nodiscard]] const std::optional<NegotiatedStream>& negotiated_stream() const;
  [[nodiscard]] const std::optional<ReconfigurationStatus>& reconfiguration() const;
  [[nodiscard]] std::uint64_t attach_surface();
  void invalidate_surface();
  [[nodiscard]] bool surface_available() const;
  void request_reconnect();
  void request_stop();
  void complete_stop();
  void stop();
  [[nodiscard]] std::vector<ReceivedVideoFrame> take_video_frames();
  [[nodiscard]] std::vector<ReceivedAudioFrame> take_audio_frames();
  [[nodiscard]] AudioSendStatus send_uplink_audio_frame(
      const AudioFrame& frame, std::uint64_t timestamp_us);
  [[nodiscard]] std::size_t pending_uplink_audio_packets() const;
  [[nodiscard]] SessionCommandStatus send_input(const InputEvent& event);
  [[nodiscard]] SessionCommandStatus send_pen_input(const PenInputEvent& event);
  [[nodiscard]] bool peer_supports_text_input() const;
  [[nodiscard]] Result<bool> send_text_input(std::string_view utf8);
  [[nodiscard]] SessionCommandStatus request_work_mode(WorkMode mode);
  [[nodiscard]] bool last_work_mode_rejected() const;
  [[nodiscard]] std::uint64_t work_mode_rejection_count() const;
  [[nodiscard]] std::uint64_t work_mode_ack_revision() const;
  [[nodiscard]] SessionCommandStatus request_stream_quality(
      const StreamQualityMessage& message);
  [[nodiscard]] StreamQualityMessage stream_quality() const;
  [[nodiscard]] const std::optional<TabletTargetInfoMessage>&
  tablet_target_info() const;
  [[nodiscard]] std::uint64_t tablet_target_info_revision() const;
  [[nodiscard]] SessionCommandStatus send_touch_bar_message(
      ControlOpcode opcode, std::span<const std::uint8_t> body);
  [[nodiscard]] std::vector<ReceivedTouchBarMessage> take_touch_bar_messages();
  [[nodiscard]] bool peer_supports_clipboard_sync() const;
  [[nodiscard]] bool clipboard_sync_negotiated() const;
  [[nodiscard]] ClipboardSendStatus send_clipboard_text(std::string_view utf8);
  [[nodiscard]] std::vector<ReceivedClipboardText> take_clipboard_texts();
  [[nodiscard]] SessionCommandStatus send_color_profile(
      const ColorProfileMessage& message);
  [[nodiscard]] std::vector<ColorProfileMessage> take_color_profile_messages();
  [[nodiscard]] ColorProfileMessage color_profile() const;
  [[nodiscard]] std::uint64_t color_profile_revision() const;
  [[nodiscard]] SessionCommandStatus send_mic_control(
      const MicControlMessage& message);
  [[nodiscard]] std::vector<MicControlMessage> take_mic_control_messages();
  [[nodiscard]] SessionCommandStatus send_lan_video_config(
      const LanVideoConfigMessage& message);
  [[nodiscard]] std::vector<LanVideoConfigMessage>
  take_lan_video_config_messages();
  [[nodiscard]] const std::optional<LanVideoConfigMessage>& lan_video_config()
      const;
  [[nodiscard]] std::uint64_t lan_video_config_revision() const;
  [[nodiscard]] SessionCommandStatus send_lan_transport_feedback(
      const LanTransportFeedbackMessage& message);
  [[nodiscard]] std::vector<LanTransportFeedbackMessage>
  take_lan_transport_feedback_messages();
  [[nodiscard]] const std::optional<LanTransportFeedbackMessage>&
  last_lan_transport_feedback() const;
  [[nodiscard]] bool peer_supports_readiness_feedback() const;
  [[nodiscard]] bool readiness_feedback_negotiated() const;
  [[nodiscard]] bool peer_supports_input_share() const;
  [[nodiscard]] bool input_share_negotiated() const;
  [[nodiscard]] SessionCommandStatus send_session_readiness(
      const SessionReadinessMessage& message);
  [[nodiscard]] std::vector<SessionReadinessMessage>
  take_session_readiness_messages();
  [[nodiscard]] SessionCommandStatus send_input_share_control(
      const InputShareControlMessage& message);
  [[nodiscard]] std::vector<InputShareControlMessage>
  take_input_share_control_messages();
  [[nodiscard]] WorkMode work_mode() const;
  [[nodiscard]] HostCapabilities host_capabilities() const;
  [[nodiscard]] SessionCommandStatus request_idr();
  // Clears recovery gating after an authenticated external transport
  // (e.g. LAN UDP+FEC) delivers a recovery IDR keyframe.
  [[nodiscard]] bool acknowledge_external_recovery_idr();
  [[nodiscard]] SessionCommandStatus request_clock_sync();
  [[nodiscard]] const std::optional<ClockEstimate>& clock_estimate() const;
  [[nodiscard]] bool recovery_gated() const;
  [[nodiscard]] const std::optional<std::uint32_t>& recovery_id() const;
  [[nodiscard]] const std::optional<ReceivedVideoFrame>& last_good_frame() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace deskmate::protocol
