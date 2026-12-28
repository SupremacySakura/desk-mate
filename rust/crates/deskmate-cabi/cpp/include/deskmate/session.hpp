#pragma once

#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/session_clock.hpp"
#include "deskmate/session_surface.hpp"
#include "deskmate/session_types.hpp"

#include <cstddef>
#include <cstdint>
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

namespace detail {
[[nodiscard]] inline NegotiatedStream from_c_neg(DmNegotiatedStream n) noexcept {
  return NegotiatedStream{from_c_profile(n.profile), n.config_id,
                          n.video_stream_id};
}

[[nodiscard]] inline ReconfigurationStatus from_c_reconfig(
    DmReconfigurationStatus r) noexcept {
  ReconfigurationStatus out{};
  out.config_id = r.config_id;
  out.phase = static_cast<ReconfigurationPhase>(r.phase);
  if (r.has_failure) {
    out.failure = static_cast<SessionFailure>(r.failure);
  }
  out.resuming = r.resuming;
  return out;
}

[[nodiscard]] inline ClockEstimate from_c_clock_est(DmClockEstimate e) noexcept {
  return ClockEstimate{e.offset_ns, e.rtt_ns, e.drift_ppb, e.error_bound_ns,
                       e.sample_count};
}
[[nodiscard]] inline ReceivedTouchBarMessage from_c_tb_msg(
    const DmReceivedTouchBarMessage& m) {
  return ReceivedTouchBarMessage{
      static_cast<ControlOpcode>(m.opcode), cabi_detail::to_vector(m.body)};
}
[[nodiscard]] inline ReceivedClipboardText from_c_clip_text(
    const DmReceivedClipboardText& m) {
  return ReceivedClipboardText{m.transfer_id, m.content_hash32,
                               cabi_detail::to_string(m.text)};
}
[[nodiscard]] inline InputShareControlMessage from_c_isc(
    const DmInputShareControlMessage& m) {
  return InputShareControlMessage{
      m.version, static_cast<InputShareAction>(m.action), m.flags,
      m.auth_generation, m.lease_ttl_ms, m.reason_code,
      cabi_detail::to_string(m.host_identity_hash)};
}
}  // namespace detail

#define DESKMATE_HOST_SESSION_CALL(name) dm_host_session_##name
#define DESKMATE_DEVICE_SESSION_CALL(name) dm_device_session_##name
#define DESKMATE_SESSION_COMMON_METHODS(CALL) \
  void start() { CALL(start)(handle_); } \
  void pump() { CALL(pump)(handle_); } \
  [[nodiscard]] SessionState state() const { \
    return static_cast<SessionState>(CALL(state)(handle_)); \
  } \
  [[nodiscard]] bool is_terminal() const { \
    return CALL(is_terminal)(handle_); \
  } \
  [[nodiscard]] std::optional<SessionFailure> failure() const { \
    std::uint8_t f = 0; \
    if (CALL(failure)(handle_, &f)) { \
      return static_cast<SessionFailure>(f); \
    } \
    return std::nullopt; \
  } \
  [[nodiscard]] std::string_view failure_detail() const { \
    return cabi_detail::to_string_view(CALL(failure_detail)(handle_)); \
  } \
  [[nodiscard]] std::uint32_t session_nonce() const { \
    return CALL(session_nonce)(handle_); \
  } \
  [[nodiscard]] const std::optional<NegotiatedStream>& negotiated_stream() const { \
    return cabi_detail::optional_cache<NegotiatedStream, DmNegotiatedStream>( \
    negotiated_cache_, CALL(negotiated_stream), detail::from_c_neg, handle_); \
  } \
  [[nodiscard]] WorkMode work_mode() const { \
    return static_cast<WorkMode>(CALL(work_mode)(handle_)); \
  } \
  [[nodiscard]] StreamQualityMessage stream_quality() const { \
    return detail::from_c_sq(CALL(stream_quality)(handle_)); \
  } \
  void request_stop() { CALL(request_stop)(handle_); } \
  void complete_stop() { CALL(complete_stop)(handle_); } \
  void stop() { CALL(stop)(handle_); } \
  [[nodiscard]] SessionCommandStatus request_clock_sync() { \
    return static_cast<SessionCommandStatus>( \
    CALL(request_clock_sync)(handle_)); \
  } \
  [[nodiscard]] const std::optional<ReconfigurationStatus>& reconfiguration() const { \
    return cabi_detail::optional_cache<ReconfigurationStatus, DmReconfigurationStatus>( \
    reconfig_cache_, CALL(reconfiguration), detail::from_c_reconfig, handle_); \
  } \
  [[nodiscard]] const std::optional<ClockEstimate>& clock_estimate() const { \
    return cabi_detail::optional_cache<ClockEstimate, DmClockEstimate>( \
    clock_cache_, CALL(clock_estimate), detail::from_c_clock_est, handle_); \
  } \
  [[nodiscard]] const std::optional<TabletTargetInfoMessage>& \
  tablet_target_info() const { \
    return cabi_detail::optional_cache<TabletTargetInfoMessage, DmTabletTargetInfoMessage>( \
    tablet_cache_, CALL(tablet_target_info), detail::from_c_tti, handle_); \
  } \
  [[nodiscard]] SessionCommandStatus send_touch_bar_message( \
  ControlOpcode opcode, std::span<const std::uint8_t> body) { \
    return static_cast<SessionCommandStatus>( \
    CALL(send_touch_bar_message)( \
    handle_, static_cast<std::uint8_t>(opcode), \
    cabi_detail::to_slice(body))); \
  } \
  [[nodiscard]] std::vector<ReceivedTouchBarMessage> take_touch_bar_messages() { \
    return cabi_detail::collect_vec<ReceivedTouchBarMessage, DmReceivedTouchBarMessage, \
    detail::from_c_tb_msg>(CALL(take_touch_bar_messages), handle_); \
  } \
  [[nodiscard]] bool peer_supports_clipboard_sync() const { \
    return CALL(peer_supports_clipboard_sync)(handle_); \
  } \
  [[nodiscard]] bool clipboard_sync_negotiated() const { \
    return CALL(clipboard_sync_negotiated)(handle_); \
  } \
  [[nodiscard]] ClipboardSendStatus send_clipboard_text(std::string_view utf8) { \
    return static_cast<ClipboardSendStatus>(CALL(send_clipboard_text)( \
    handle_, cabi_detail::to_slice(utf8))); \
  } \
  [[nodiscard]] std::vector<ReceivedClipboardText> take_clipboard_texts() { \
    return cabi_detail::collect_vec<ReceivedClipboardText, DmReceivedClipboardText, \
    detail::from_c_clip_text>(CALL(take_clipboard_texts), handle_); \
  } \
  [[nodiscard]] SessionCommandStatus send_color_profile( \
  const ColorProfileMessage& message) { \
    const DmColorProfileMessage c = detail::to_c_cp(message); \
    return static_cast<SessionCommandStatus>( \
    CALL(send_color_profile)(handle_, &c)); \
  } \
  [[nodiscard]] std::vector<ColorProfileMessage> take_color_profile_messages() { \
    return cabi_detail::collect_vec<ColorProfileMessage, DmColorProfileMessage, \
    detail::from_c_cp>(CALL(take_color_profile_messages), handle_); \
  } \
  [[nodiscard]] ColorProfileMessage color_profile() const { \
    return detail::from_c_cp(CALL(color_profile)(handle_)); \
  } \
  [[nodiscard]] std::uint64_t color_profile_revision() const { \
    return CALL(color_profile_revision)(handle_); \
  } \
  [[nodiscard]] SessionCommandStatus send_mic_control( \
  const MicControlMessage& message) { \
    const DmMicControlMessage c = detail::to_c_mic(message); \
    return static_cast<SessionCommandStatus>( \
    CALL(send_mic_control)(handle_, &c)); \
  } \
  [[nodiscard]] std::vector<MicControlMessage> take_mic_control_messages() { \
    return cabi_detail::collect_vec<MicControlMessage, DmMicControlMessage, \
    detail::from_c_mic>(CALL(take_mic_control_messages), handle_); \
  } \
  [[nodiscard]] SessionCommandStatus send_lan_video_config( \
  const LanVideoConfigMessage& message) { \
    const DmLanVideoConfigMessage c = detail::to_c_lvc(message); \
    return static_cast<SessionCommandStatus>( \
    CALL(send_lan_video_config)(handle_, &c)); \
  } \
  [[nodiscard]] std::vector<LanVideoConfigMessage> \
  take_lan_video_config_messages() { \
    return cabi_detail::collect_vec<LanVideoConfigMessage, DmLanVideoConfigMessage, \
    detail::from_c_lvc>(CALL(take_lan_video_config_messages), handle_); \
  } \
  [[nodiscard]] const std::optional<LanVideoConfigMessage>& lan_video_config() const { \
    return cabi_detail::optional_cache<LanVideoConfigMessage, DmLanVideoConfigMessage>( \
    lan_cfg_cache_, CALL(lan_video_config), detail::from_c_lvc, handle_); \
  } \
  [[nodiscard]] std::uint64_t lan_video_config_revision() const { \
    return CALL(lan_video_config_revision)(handle_); \
  } \
  [[nodiscard]] SessionCommandStatus send_lan_transport_feedback( \
  const LanTransportFeedbackMessage& message) { \
    const DmLanTransportFeedbackMessage c = detail::to_c_ltf(message); \
    return static_cast<SessionCommandStatus>( \
    CALL(send_lan_transport_feedback)(handle_, &c)); \
  } \
  [[nodiscard]] std::vector<LanTransportFeedbackMessage> \
  take_lan_transport_feedback_messages() { \
    return cabi_detail::collect_vec<LanTransportFeedbackMessage, DmLanTransportFeedbackMessage, \
    detail::from_c_ltf>(CALL(take_lan_transport_feedback_messages), handle_); \
  } \
  [[nodiscard]] const std::optional<LanTransportFeedbackMessage>& \
  last_lan_transport_feedback() const { \
    return cabi_detail::optional_cache<LanTransportFeedbackMessage, DmLanTransportFeedbackMessage>( \
    lan_fb_cache_, CALL(last_lan_transport_feedback), detail::from_c_ltf, handle_); \
  } \
  [[nodiscard]] bool peer_supports_readiness_feedback() const { \
    return CALL(peer_supports_readiness_feedback)(handle_); \
  } \
  [[nodiscard]] bool readiness_feedback_negotiated() const { \
    return CALL(readiness_feedback_negotiated)(handle_); \
  } \
  [[nodiscard]] bool peer_supports_input_share() const { \
    return CALL(peer_supports_input_share)(handle_); \
  } \
  [[nodiscard]] bool input_share_negotiated() const { \
    return CALL(input_share_negotiated)(handle_); \
  } \
  [[nodiscard]] SessionCommandStatus send_session_readiness( \
  const SessionReadinessMessage& message) { \
    const DmSessionReadinessMessage c = detail::to_c_sr(message); \
    return static_cast<SessionCommandStatus>( \
    CALL(send_session_readiness)(handle_, &c)); \
  } \
  [[nodiscard]] std::vector<SessionReadinessMessage> \
  take_session_readiness_messages() { \
    return cabi_detail::collect_vec<SessionReadinessMessage, DmSessionReadinessMessage, \
    detail::from_c_sr>(CALL(take_session_readiness_messages), handle_); \
  } \
  [[nodiscard]] SessionCommandStatus send_input_share_control( \
  const InputShareControlMessage& message) { \
    const DmInputShareControlMessage c{ \
      message.version, \
      static_cast<std::uint8_t>(message.action), \
      message.flags, \
      message.auth_generation, \
      message.lease_ttl_ms, \
      message.reason_code, \
      cabi_detail::to_slice(message.host_identity_hash)}; \
    return static_cast<SessionCommandStatus>( \
    CALL(send_input_share_control)(handle_, &c)); \
  } \
  [[nodiscard]] std::vector<InputShareControlMessage> \
  take_input_share_control_messages() { \
    return cabi_detail::collect_vec<InputShareControlMessage, \
    DmInputShareControlMessage, detail::from_c_isc>( \
    CALL(take_input_share_control_messages), handle_); \
  }

class HostSession {
 public:
  HostSession(ByteIo& io, MonotonicClock& clock, HostSessionConfig config,
              HostBoundary* boundary = nullptr) {
    detail::CapsBuffers caps(config.capabilities);
    DmHostSessionConfig cfg{};
    cfg.capabilities = caps.view();
    cfg.video_stream_id = config.video_stream_id;
    cfg.initial_config_id = config.initial_config_id;
    cfg.protocol_revision = config.protocol_revision;
    cfg.limits = DmSessionLimits{config.limits.stage_timeout_ns,
                                 config.limits.initial_idr_timeout_ns,
                                 config.limits.pause_grace_timeout_ns,
                                 config.limits.video_fragment_payload};
    cfg.scheduler = DmSendSchedulerConfig{
        config.scheduler.max_video_urbs,
        config.scheduler.max_pending_video_bytes,
        config.scheduler.max_pending_audio_packets,
        config.scheduler.max_oldest_unsent_frame_age_ns,
        config.scheduler.recovery_retry_ns,
        config.scheduler.max_pending_low_priority_packets};
    cfg.accept_device_resolution = config.accept_device_resolution;
    cfg.host_capabilities = detail::to_c_host_caps(config.host_capabilities);

    DmHostBoundaryVTable bvt{};
    if (boundary != nullptr) {
      bvt.ctx = boundary;
      bvt.set_capture_encoding_intent = [](void* ctx, bool e) {
        static_cast<HostBoundary*>(ctx)->set_capture_encoding_intent(e);
      };
      bvt.set_input_injection_intent = [](void* ctx, bool e) {
        static_cast<HostBoundary*>(ctx)->set_input_injection_intent(e);
      };
      bvt.destroy_extended_display = [](void* ctx) {
        static_cast<HostBoundary*>(ctx)->destroy_extended_display();
      };
      bvt.drain_callbacks = [](void* ctx) {
        static_cast<HostBoundary*>(ctx)->drain_callbacks();
      };
    }

    handle_ = dm_host_session_new(detail::make_byte_io_vtable(io),
                                  detail::make_clock_vtable(clock), &cfg, bvt);
  }

  ~HostSession() {
    if (handle_ != nullptr) {
      dm_host_session_free(handle_);
    }
  }

  HostSession(const HostSession&) = delete;
  HostSession& operator=(const HostSession&) = delete;
  DESKMATE_SESSION_COMMON_METHODS(DESKMATE_HOST_SESSION_CALL)

  [[nodiscard]] const std::optional<NegotiatedStream>& active_video_stream() const {
    return cabi_detail::optional_cache<NegotiatedStream, DmNegotiatedStream>(
        active_video_cache_, dm_host_session_active_video_stream,
        detail::from_c_neg, handle_);
  }
  [[nodiscard]] const std::optional<CapabilitySet>& peer_capabilities() const {
    CapabilitySet caps{};
    auto cb = [](void* ctx, DmCapabilitySetView v) {
      detail::copy_caps_from_view(v, *static_cast<CapabilitySet*>(ctx));
    };
    if (dm_host_session_peer_capabilities(handle_, &caps, cb)) {
      peer_caps_cache_ = std::move(caps);
    } else {
      peer_caps_cache_.reset();
    }
    return peer_caps_cache_;
  }
  [[nodiscard]] ClientPlatform peer_platform() const {
    return static_cast<ClientPlatform>(dm_host_session_peer_platform(handle_));
  }
  [[nodiscard]] const std::optional<SchedulerIdrRequest>& pending_idr_request() const {
    DmSchedulerIdrRequest r{};
    if (dm_host_session_pending_idr_request(handle_, &r)) {
      idr_cache_ = SchedulerIdrRequest{
          r.recovery_id, static_cast<IdrRequestReason>(r.reason),
          r.requested_at_ns};
    } else {
      idr_cache_.reset();
    }
    return idr_cache_;
  }
  [[nodiscard]] bool acknowledge_external_recovery_idr(
      std::uint32_t recovery_id) {
    return dm_host_session_acknowledge_external_recovery_idr(handle_,
                                                             recovery_id);
  }
  [[nodiscard]] const std::optional<SchedulerRecoveryCompletion>&
  last_recovery_completion() const {
    DmSchedulerRecoveryCompletion c{};
    if (dm_host_session_last_recovery_completion(handle_, &c)) {
      completion_cache_ = SchedulerRecoveryCompletion{
          c.recovery_id, static_cast<IdrRequestReason>(c.reason),
          c.requested_at_ns, c.first_write_at_ns, c.completed_at_ns,
          c.generation, c.sequence_id, c.has_first_write, c.has_completed};
    } else {
      completion_cache_.reset();
    }
    return completion_cache_;
  }
  [[nodiscard]] SchedulerRecoveryStats recovery_stats() const {
    const DmSchedulerRecoveryStats s = dm_host_session_recovery_stats(handle_);
    return SchedulerRecoveryStats{
        s.generation, s.requests, s.peer_requests, s.congestion_requests,
        s.local_mode_requests, s.first_writes, s.completed, s.active_records,
        s.has_last_wait, s.last_wait_ns, s.max_wait_ns,
        static_cast<IdrRequestReason>(s.last_wait_source),
        s.last_wait_recovery_id, s.last_wait_sequence_id,
        s.has_last_completion, s.last_completed_wait_ns,
        s.last_completed_at_ns,
        static_cast<IdrRequestReason>(s.last_completed_source),
        s.last_completed_recovery_id, s.last_completed_sequence_id,
        s.has_last_request,
        static_cast<IdrRequestReason>(s.last_request_source),
        s.last_request_recovery_id, s.last_request_sequence_id};
  }
  [[nodiscard]] SchedulerOutputStats output_stats() const {
    const DmSchedulerOutputStats s = dm_host_session_output_stats(handle_);
    return SchedulerOutputStats{
        s.video_frames_enqueued, s.video_frames_submitted,
        s.video_frames_completed, s.video_frames_failed, s.video_frames_dropped,
        s.video_bytes_enqueued, s.video_bytes_submitted,
        s.video_bytes_completed, s.video_bytes_partial};
  }
  [[nodiscard]] std::size_t pending_recovery_count() const {
    return dm_host_session_pending_recovery_count(handle_);
  }
  [[nodiscard]] std::vector<SchedulerRecoveryRecord> recovery_records() const {
    std::vector<SchedulerRecoveryRecord> out;
    auto cb = [](void* ctx, const DmSchedulerRecoveryRecord* r) {
      static_cast<std::vector<SchedulerRecoveryRecord>*>(ctx)->push_back(
          SchedulerRecoveryRecord{
              r->recovery_id, static_cast<IdrRequestReason>(r->reason),
              r->requested_at_ns, r->first_write_at_ns, r->in_flight,
              r->generation, r->sequence_id, r->has_first_write});
    };
    dm_host_session_recovery_records(handle_, &out, cb);
    return out;
  }
  [[nodiscard]] bool has_pending_output() const {
    return dm_host_session_has_pending_output(handle_);
  }
  [[nodiscard]] std::size_t pending_video_bytes() const {
    return dm_host_session_pending_video_bytes(handle_);
  }
  [[nodiscard]] bool capture_encoding_intent() const {
    return dm_host_session_capture_encoding_intent(handle_);
  }
  [[nodiscard]] bool input_injection_intent() const {
    return dm_host_session_input_injection_intent(handle_);
  }
  [[nodiscard]] bool pause_acknowledged() const {
    return dm_host_session_pause_acknowledged(handle_);
  }
  [[nodiscard]] bool extended_display_present() const {
    return dm_host_session_extended_display_present(handle_);
  }
  void set_mirror_available(bool available) {
    dm_host_session_set_mirror_available(handle_, available);
  }
  [[nodiscard]] bool mirror_available() const {
    return dm_host_session_mirror_available(handle_);
  }
  void set_input_share_available(bool available) {
    dm_host_session_set_input_share_available(handle_, available);
  }
  [[nodiscard]] bool input_share_available() const {
    return dm_host_session_input_share_available(handle_);
  }
  [[nodiscard]] SessionCommandStatus set_work_mode(WorkMode mode) {
    return static_cast<SessionCommandStatus>(
        dm_host_session_set_work_mode(handle_, static_cast<std::uint8_t>(mode)));
  }
  [[nodiscard]] std::uint64_t stream_quality_revision() const {
    return dm_host_session_stream_quality_revision(handle_);
  }
  void set_host_capabilities(HostCapabilities capabilities) {
    dm_host_session_set_host_capabilities(handle_,
                                          detail::to_c_host_caps(capabilities));
  }
  [[nodiscard]] HostVideoState video_state() const {
    return static_cast<HostVideoState>(dm_host_session_video_state(handle_));
  }
  [[nodiscard]] HostInputState input_state() const {
    return static_cast<HostInputState>(dm_host_session_input_state(handle_));
  }
  [[nodiscard]] SessionCommandStatus handle_host_event(HostEvent event) {
    return static_cast<SessionCommandStatus>(dm_host_session_handle_host_event(
        handle_, static_cast<std::uint8_t>(event)));
  }
  void request_disconnect() { dm_host_session_request_disconnect(handle_); }
  [[nodiscard]] SessionCommandStatus pause() {
    return static_cast<SessionCommandStatus>(dm_host_session_pause(handle_));
  }
  [[nodiscard]] SessionCommandStatus resume(const StreamProfile& profile,
                                            std::uint32_t config_id,
                                            std::uint32_t video_stream_id) {
    const DmStreamProfile p = detail::to_c_profile(profile);
    return static_cast<SessionCommandStatus>(
        dm_host_session_resume(handle_, &p, config_id, video_stream_id));
  }
  [[nodiscard]] SessionCommandStatus reconfigure(
      const StreamProfile& profile, std::uint32_t config_id,
      std::uint32_t video_stream_id) {
    const DmStreamProfile p = detail::to_c_profile(profile);
    return static_cast<SessionCommandStatus>(
        dm_host_session_reconfigure(handle_, &p, config_id, video_stream_id));
  }
  [[nodiscard]] bool cancel_pending_reconfiguration() {
    return dm_host_session_cancel_pending_reconfiguration(handle_);
  }
  [[nodiscard]] VideoSendStatus send_video_frame(
      std::span<const std::uint8_t> payload, std::uint64_t timestamp_us,
      bool keyframe) {
    return static_cast<VideoSendStatus>(dm_host_session_send_video_frame(
        handle_, cabi_detail::to_slice(payload), timestamp_us, keyframe));
  }
  [[nodiscard]] AudioSendStatus send_audio_frame(const AudioFrame& frame,
                                                 std::uint64_t timestamp_us) {
    const DmAudioFrame c = detail::to_c_audio(frame);
    return static_cast<AudioSendStatus>(
        dm_host_session_send_audio_frame(handle_, &c, timestamp_us));
  }
  [[nodiscard]] std::vector<ReceivedAudioFrame> take_uplink_audio_frames() {
    std::vector<ReceivedAudioFrame> out;
    auto cb = [](void* ctx, const DmReceivedAudioFrame* item) {
      static_cast<std::vector<ReceivedAudioFrame>*>(ctx)->push_back(
          ReceivedAudioFrame{detail::from_c_header(item->header),
                             detail::from_c_audio(item->frame)});
    };
    dm_host_session_take_uplink_audio_frames(handle_, &out, cb);
    return out;
  }
  [[nodiscard]] std::vector<InputEvent> take_input_events() {
    std::vector<InputEvent> out;
    auto cb = [](void* ctx, const DmInputEvent* ev) {
      static_cast<std::vector<InputEvent>*>(ctx)->push_back(
          detail::from_c_input(*ev));
    };
    dm_host_session_take_input_events(handle_, &out, cb);
    return out;
  }
  [[nodiscard]] std::vector<PenInputEvent> take_pen_input_events() {
    std::vector<PenInputEvent> out;
    auto cb = [](void* ctx, const DmPenInputEvent* ev) {
      static_cast<std::vector<PenInputEvent>*>(ctx)->push_back(
          detail::from_c_pen(*ev));
    };
    dm_host_session_take_pen_input_events(handle_, &out, cb);
    return out;
  }
  [[nodiscard]] std::vector<TextInputMessage> take_text_input_messages() {
    std::vector<TextInputMessage> out;
    auto cb = [](void* ctx, DmSlice text) {
      static_cast<std::vector<TextInputMessage>*>(ctx)->push_back(
          TextInputMessage{cabi_detail::to_string(text)});
    };
    dm_host_session_take_text_input_messages(handle_, &out, cb);
    return out;
  }
  [[nodiscard]] std::vector<OrderedHostInputItem> take_ordered_input_and_text() {
    std::vector<OrderedHostInputItem> out;
    auto cb = [](void* ctx, const DmOrderedHostInputItem* item) {
      static_cast<std::vector<OrderedHostInputItem>*>(ctx)->push_back(
          OrderedHostInputItem{item->seq, item->is_text,
                               detail::from_c_input(item->input),
                               TextInputMessage{cabi_detail::to_string(item->text)}});
    };
    dm_host_session_take_ordered_input_and_text(handle_, &out, cb);
    return out;
  }
  [[nodiscard]] std::uint64_t text_input_messages_dropped() const {
    return dm_host_session_text_input_messages_dropped(handle_);
  }
  [[nodiscard]] SessionCommandStatus send_tablet_target_info(
      const TabletTargetInfoMessage& info) {
    const DmTabletTargetInfoMessage c{info.flags, info.target_width_px,
                                      info.target_height_px};
    return static_cast<SessionCommandStatus>(
        dm_host_session_send_tablet_target_info(handle_, &c));
  }

  [[nodiscard]] const DmHostSession* cabi_handle() const noexcept { return handle_; }

 private:
  DmHostSession* handle_{nullptr};
  mutable std::optional<NegotiatedStream> negotiated_cache_;
  mutable std::optional<NegotiatedStream> active_video_cache_;
  mutable std::optional<CapabilitySet> peer_caps_cache_;
  mutable std::optional<SchedulerIdrRequest> idr_cache_;
  mutable std::optional<SchedulerRecoveryCompletion> completion_cache_;
  mutable std::optional<ReconfigurationStatus> reconfig_cache_;
  mutable std::optional<ClockEstimate> clock_cache_;
  mutable std::optional<TabletTargetInfoMessage> tablet_cache_;
  mutable std::optional<LanVideoConfigMessage> lan_cfg_cache_;
  mutable std::optional<LanTransportFeedbackMessage> lan_fb_cache_;
};

class DeviceSession {
 public:
  DeviceSession(ByteIo& io, MonotonicClock& clock, DeviceSessionConfig config,
                DeviceBoundary* boundary = nullptr,
                SurfaceOwner* surface = nullptr) {
    detail::CapsBuffers caps(config.capabilities);
    DmDeviceSessionConfig cfg{};
    cfg.session_nonce = config.session_nonce;
    cfg.capabilities = caps.view();
    cfg.protocol_revision = config.protocol_revision;
    cfg.client_platform = static_cast<std::uint8_t>(config.client_platform);
    cfg.limits = DmSessionLimits{config.limits.stage_timeout_ns,
                                 config.limits.initial_idr_timeout_ns,
                                 config.limits.pause_grace_timeout_ns,
                                 config.limits.video_fragment_payload};
    cfg.recovery_retry_ns = config.recovery.retry_ns;
    cfg.supports_clipboard_sync = config.supports_clipboard_sync;
    cfg.supports_readiness_feedback = config.supports_readiness_feedback;
    cfg.supports_input_share = config.supports_input_share;

    DmDeviceBoundaryVTable bvt{};
    if (boundary != nullptr) {
      bvt.ctx = boundary;
      bvt.prepare_stream = [](void* ctx, const DmStreamProfile* p,
                              std::uint32_t cid) -> std::uint8_t {
        return static_cast<std::uint8_t>(
            static_cast<DeviceBoundary*>(ctx)->prepare_stream(
                detail::from_c_profile(*p), cid));
      };
      bvt.commit_stream = [](void* ctx, const DmStreamProfile* p,
                             std::uint32_t cid,
                             std::uint32_t sid) -> std::uint8_t {
        return static_cast<std::uint8_t>(
            static_cast<DeviceBoundary*>(ctx)->commit_stream(
                detail::from_c_profile(*p), cid, sid));
      };
      bvt.discard_prepared_stream = [](void* ctx, std::uint32_t cid) {
        static_cast<DeviceBoundary*>(ctx)->discard_prepared_stream(cid);
      };
      bvt.rollback_stream = [](void* ctx, std::uint32_t cid, std::uint32_t sid) {
        static_cast<DeviceBoundary*>(ctx)->rollback_stream(cid, sid);
      };
      bvt.release_stream = [](void* ctx, std::uint32_t cid, std::uint32_t sid) {
        static_cast<DeviceBoundary*>(ctx)->release_stream(cid, sid);
      };
      bvt.drain_callbacks = [](void* ctx) {
        static_cast<DeviceBoundary*>(ctx)->drain_callbacks();
      };
    }

    handle_ = dm_device_session_new(
        detail::make_byte_io_vtable(io), detail::make_clock_vtable(clock), &cfg,
        bvt, surface != nullptr ? surface->cabi_handle() : nullptr);
  }

  ~DeviceSession() {
    if (handle_ != nullptr) {
      dm_device_session_free(handle_);
    }
  }

  DeviceSession(const DeviceSession&) = delete;
  DeviceSession& operator=(const DeviceSession&) = delete;
  DESKMATE_SESSION_COMMON_METHODS(DESKMATE_DEVICE_SESSION_CALL)

  [[nodiscard]] std::uint32_t video_stream_id() const {
    return dm_device_session_video_stream_id(handle_);
  }
  [[nodiscard]] std::uint64_t attach_surface() {
    return dm_device_session_attach_surface(handle_);
  }
  void invalidate_surface() { dm_device_session_invalidate_surface(handle_); }
  [[nodiscard]] bool surface_available() const {
    return dm_device_session_surface_available(handle_);
  }
  void request_reconnect() { dm_device_session_request_reconnect(handle_); }
  [[nodiscard]] std::vector<ReceivedVideoFrame> take_video_frames() {
    std::vector<ReceivedVideoFrame> out;
    auto cb = [](void* ctx, const DmReceivedVideoFrame* f) {
      std::optional<std::uint32_t> rid;
      if (f->has_recovery_id) {
        rid = f->recovery_id;
      }
      static_cast<std::vector<ReceivedVideoFrame>*>(ctx)->push_back(
          ReceivedVideoFrame{detail::from_c_header(f->header),
                             cabi_detail::to_vector(f->payload),
                             f->surface_generation, rid});
    };
    dm_device_session_take_video_frames(handle_, &out, cb);
    return out;
  }
  [[nodiscard]] std::vector<ReceivedAudioFrame> take_audio_frames() {
    std::vector<ReceivedAudioFrame> out;
    auto cb = [](void* ctx, const DmReceivedAudioFrame* item) {
      static_cast<std::vector<ReceivedAudioFrame>*>(ctx)->push_back(
          ReceivedAudioFrame{detail::from_c_header(item->header),
                             detail::from_c_audio(item->frame)});
    };
    dm_device_session_take_audio_frames(handle_, &out, cb);
    return out;
  }
  [[nodiscard]] AudioSendStatus send_uplink_audio_frame(
      const AudioFrame& frame, std::uint64_t timestamp_us) {
    const DmAudioFrame c = detail::to_c_audio(frame);
    return static_cast<AudioSendStatus>(
        dm_device_session_send_uplink_audio_frame(handle_, &c, timestamp_us));
  }
  [[nodiscard]] std::size_t pending_uplink_audio_packets() const {
    return dm_device_session_pending_uplink_audio_packets(handle_);
  }
  [[nodiscard]] SessionCommandStatus send_input(const InputEvent& event) {
    const DmInputEvent c = detail::to_c_input(event);
    return static_cast<SessionCommandStatus>(
        dm_device_session_send_input(handle_, &c));
  }
  [[nodiscard]] SessionCommandStatus send_pen_input(const PenInputEvent& event) {
    const DmPenInputEvent c = detail::to_c_pen(event);
    return static_cast<SessionCommandStatus>(
        dm_device_session_send_pen_input(handle_, &c));
  }
  [[nodiscard]] bool peer_supports_text_input() const {
    return dm_device_session_peer_supports_text_input(handle_);
  }
  [[nodiscard]] Result<bool> send_text_input(std::string_view utf8) {
    bool sent = false;
    const DmProtoError err = dm_device_session_send_text_input(
        handle_, cabi_detail::to_slice(utf8), &sent);
    if (err.code != 0) {
      return Result<bool>::failure(detail::from_c_error(err));
    }
    return Result<bool>::success(sent);
  }
  [[nodiscard]] SessionCommandStatus request_work_mode(WorkMode mode) {
    return static_cast<SessionCommandStatus>(dm_device_session_request_work_mode(
        handle_, static_cast<std::uint8_t>(mode)));
  }
  [[nodiscard]] bool last_work_mode_rejected() const {
    return dm_device_session_last_work_mode_rejected(handle_);
  }
  [[nodiscard]] std::uint64_t work_mode_rejection_count() const {
    return dm_device_session_work_mode_rejection_count(handle_);
  }
  [[nodiscard]] std::uint64_t work_mode_ack_revision() const {
    return dm_device_session_work_mode_ack_revision(handle_);
  }
  [[nodiscard]] SessionCommandStatus request_stream_quality(
      const StreamQualityMessage& message) {
    const DmStreamQualityMessage c = detail::to_c_sq(message);
    return static_cast<SessionCommandStatus>(
        dm_device_session_request_stream_quality(handle_, &c));
  }
  [[nodiscard]] std::uint64_t tablet_target_info_revision() const {
    return dm_device_session_tablet_target_info_revision(handle_);
  }
  [[nodiscard]] HostCapabilities host_capabilities() const {
    return detail::from_c_host_caps(
        dm_device_session_host_capabilities(handle_));
  }
  [[nodiscard]] SessionCommandStatus request_idr() {
    return static_cast<SessionCommandStatus>(
        dm_device_session_request_idr(handle_));
  }
  [[nodiscard]] bool acknowledge_external_recovery_idr() {
    return dm_device_session_acknowledge_external_recovery_idr(handle_);
  }
  [[nodiscard]] bool recovery_gated() const {
    return dm_device_session_recovery_gated(handle_);
  }
  [[nodiscard]] const std::optional<std::uint32_t>& recovery_id() const {
    std::uint32_t id = 0;
    if (dm_device_session_recovery_id(handle_, &id)) {
      recovery_id_cache_ = id;
    } else {
      recovery_id_cache_.reset();
    }
    return recovery_id_cache_;
  }
  [[nodiscard]] const std::optional<ReceivedVideoFrame>& last_good_frame() const {
    ReceivedVideoFrame frame{};
    auto cb = [](void* ctx, const DmReceivedVideoFrame* f) {
      auto* dst = static_cast<ReceivedVideoFrame*>(ctx);
      dst->header = detail::from_c_header(f->header);
      dst->payload = cabi_detail::to_vector(f->payload);
      dst->surface_generation = f->surface_generation;
      if (f->has_recovery_id) {
        dst->recovery_id = f->recovery_id;
      } else {
        dst->recovery_id.reset();
      }
    };
    if (dm_device_session_last_good_frame(handle_, &frame, cb)) {
      last_good_frame_cache_ = std::move(frame);
    } else {
      last_good_frame_cache_.reset();
    }
    return last_good_frame_cache_;
  }

 private:
  DmDeviceSession* handle_{nullptr};
  mutable std::optional<NegotiatedStream> negotiated_cache_;
  mutable std::optional<ReconfigurationStatus> reconfig_cache_;
  mutable std::optional<TabletTargetInfoMessage> tablet_cache_;
  mutable std::optional<LanVideoConfigMessage> lan_cfg_cache_;
  mutable std::optional<LanTransportFeedbackMessage> lan_fb_cache_;
  mutable std::optional<ClockEstimate> clock_cache_;
  mutable std::optional<std::uint32_t> recovery_id_cache_;
  mutable std::optional<ReceivedVideoFrame> last_good_frame_cache_;
};

#undef DESKMATE_SESSION_COMMON_METHODS
#undef DESKMATE_DEVICE_SESSION_CALL
#undef DESKMATE_HOST_SESSION_CALL

}  // namespace deskmate::protocol
