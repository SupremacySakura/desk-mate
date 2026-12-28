#pragma once

#include "deskmate/windows/aoa_links.hpp"

#include "deskmate/clock.hpp"

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace deskmate::windows {

// HostSession adapter. This is the only place the Windows host binds the shared
// core to a USB transport; capture, encoding and input injection stay outside.
//
// Frames arrive on the encoder thread and are queued; `pump()` owns every
// HostSession call, so the encoder never races the USB pump. A separate mutex
// serializes HostSession access because disconnect() may stop a link while the
// pump thread is still inside pump().
class SessionLink final : public LinkSession {
 public:
  SessionLink(std::unique_ptr<LinkTransport> transport,
              deskmate::platform::AoaIdentity identity, std::uint64_t link_id,
              std::uint32_t video_stream_id, std::uint32_t config_id,
              std::uint16_t width, std::uint16_t height, std::uint16_t hz,
              bool allow_hevc, bool accept_device_resolution = true,
              bool stylus_pen_available = true,
              bool allow_hdr10_p010 = false);
  ~SessionLink() override;

  [[nodiscard]] std::uint64_t id() const override { return link_id_; }
  [[nodiscard]] const deskmate::platform::AoaIdentity& identity()
      const override {
    return identity_;
  }
  [[nodiscard]] deskmate::protocol::SessionState state() const override;
  [[nodiscard]] std::string negotiated_summary() const override;
  [[nodiscard]] LinkStats stats() const override;

  void submit_video(std::vector<std::uint8_t> annex_b, std::uint64_t pts_us,
                    bool keyframe) override;
  void submit_audio(std::vector<std::uint8_t> pcm,
                    std::uint64_t pts_us) override;
  void submit_touch_bar(deskmate::protocol::ControlOpcode opcode,
                        std::vector<std::uint8_t> body) override;
  [[nodiscard]] std::vector<deskmate::protocol::InputEvent> take_input()
      override;
  [[nodiscard]] std::vector<deskmate::protocol::PenInputEvent> take_pen_input()
      override;
  void send_tablet_target_info(std::uint32_t width_px,
                               std::uint32_t height_px) override;
  [[nodiscard]] std::vector<deskmate::protocol::ReceivedTouchBarMessage>
  take_touch_bar_messages() override;
  [[nodiscard]] bool clipboard_sync_negotiated() const override;
  [[nodiscard]] deskmate::protocol::ClipboardSendStatus send_clipboard_text(
      std::string_view utf8) override;
  [[nodiscard]] std::vector<deskmate::protocol::ReceivedClipboardText>
  take_clipboard_texts() override;
  [[nodiscard]] std::vector<deskmate::protocol::TextInputMessage>
  take_text_input_messages() override;
  [[nodiscard]] std::vector<deskmate::protocol::OrderedHostInputItem>
  take_ordered_input_and_text() override;
  [[nodiscard]] std::uint32_t take_keyframe_request() override;
  [[nodiscard]] bool consume_local_keyframe_request() override;
  [[nodiscard]] deskmate::platform::RecoveryRequestSource
  local_keyframe_request_source() const override;
  [[nodiscard]] bool capture_requested() const override {
    if (is_lan_silenced()) {
      return false;
    }
    return capture_intent_.load(std::memory_order_acquire);
  }
  [[nodiscard]] bool input_requested() const override {
    if (is_lan_silenced()) {
      return false;
    }
    return input_intent_.load(std::memory_order_acquire);
  }
  [[nodiscard]] std::optional<deskmate::protocol::StreamProfile>
  negotiated_profile() const override;
  [[nodiscard]] deskmate::protocol::ClientPlatform peer_platform()
      const override;
  [[nodiscard]] int max_supported_refresh_hz() const override;
  [[nodiscard]] int request_refresh_hz_reconfigure(int target_hz) override;
  [[nodiscard]] deskmate::protocol::WorkMode work_mode() const override;
  void set_mirror_available(bool available) override;
  [[nodiscard]] deskmate::protocol::SessionCommandStatus set_work_mode(
      deskmate::protocol::WorkMode mode) override;
  [[nodiscard]] deskmate::protocol::StreamQualityMessage stream_quality()
      const override;
  [[nodiscard]] std::uint64_t stream_quality_revision() const override;
  [[nodiscard]] deskmate::protocol::ColorProfileMessage color_profile()
      const override;
  [[nodiscard]] std::uint64_t color_profile_revision() const override;
  [[nodiscard]] bool is_reconfiguring() const override;
  [[nodiscard]] bool is_awaiting_first_idr() const override;
  [[nodiscard]] bool peer_supports_hdr10() const override;
  [[nodiscard]] bool request_pixel_format_reconfigure(
      deskmate::protocol::PixelFormat target_format) override;
  [[nodiscard]] bool request_encoder_reconfigure(
      deskmate::protocol::VideoEncoder target_encoder) override;
  bool send_color_profile_ack(
      deskmate::protocol::ColorProfileMode effective_mode,
      deskmate::protocol::DynamicRangeMode effective_dynamic_range =
          deskmate::protocol::DynamicRangeMode::Sdr8Bit,
      bool fallback_8bit = false) override;
  bool send_mic_control(deskmate::protocol::MicControlMessage msg) override;
  [[nodiscard]] std::vector<deskmate::protocol::MicControlMessage>
  take_mic_control_messages() override;
  [[nodiscard]] std::vector<deskmate::protocol::ReceivedAudioFrame>
  take_uplink_audio_frames() override;
  [[nodiscard]] std::vector<deskmate::protocol::SessionReadinessMessage>
  take_session_readiness_messages() override;
  [[nodiscard]] bool peer_has_capabilities() const override;
  [[nodiscard]] bool peer_supports_readiness_feedback() const override;
  [[nodiscard]] std::uint16_t peer_protocol_caps() const override;
  [[nodiscard]] bool request_resolution_reconfigure(
      std::uint16_t width, std::uint16_t height,
      std::uint16_t refresh_hz) override;
  [[nodiscard]] std::pair<std::uint16_t, std::uint16_t> peer_max_resolution()
      const override;

  [[nodiscard]] bool has_pending_output() const override;
  [[nodiscard]] bool video_congested() const override;
  [[nodiscard]] std::size_t pending_video_bytes() const override;
  [[nodiscard]] std::size_t pending_video_frames() const override;
  [[nodiscard]] bool is_terminal() const override;
  [[nodiscard]] std::optional<deskmate::protocol::SessionFailure> failure()
      const override;
  [[nodiscard]] std::string failure_reason() const override;
  [[nodiscard]] std::string transport_last_error() const override;
  [[nodiscard]] std::string usb_speed_label() const override;
  [[nodiscard]] std::size_t active_out_slots() const override;
  [[nodiscard]] std::uint16_t usb_bcd() const override;
  [[nodiscard]] std::uint16_t bulk_out_max_packet() const override;
  [[nodiscard]] bool is_usb_high_speed_or_slower() const override;
  [[nodiscard]] std::uint64_t reconnect_count() const override {
    return reconnects_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] std::uint64_t session_generation() const override {
    return session_generation_.load(std::memory_order_relaxed);
  }
  [[nodiscard]] std::uint64_t rx_bytes() const override;
  [[nodiscard]] std::uint64_t tx_bytes() const override;
  [[nodiscard]] bool transport_alive() const override;
  [[nodiscard]] bool consume_write_blocked() override;
  void set_stream_fps(int fps) override;
  void set_rx_callback(std::function<void()> callback) override;
  void set_accept_device_resolution(bool enabled) override;
  void restart_session() override;
  void request_disconnect() override;
  [[nodiscard]] bool transport_consume_until_client_hello() override;
  void transport_drain_rx() override;
  void enter_standby() override;
  void resume_from_standby() override;
  [[nodiscard]] deskmate::protocol::SessionCommandStatus handle_host_event(
      deskmate::protocol::HostEvent event) override;

  [[nodiscard]] bool is_lan() const override;
  [[nodiscard]] bool is_usb_ip() const override;
  [[nodiscard]] deskmate::platform::LanLinkMetrics lan_metrics()
      const override;
  void set_lan_silenced(bool silenced) override;
  [[nodiscard]] bool is_lan_silenced() const override;
  [[nodiscard]] std::uint64_t lan_silence_generation() const override;

  void pump() override;
  void stop() override;
  // Releases the USB handle. Must run after the pump loop stopped calling
  // pump(), because the reader thread owns the handle until then.
  void close_transport() override;

 private:
  class Boundary;

  [[nodiscard]] std::shared_ptr<LinkTransport> snapshot_transport() const;
  void start_new_session(std::uint32_t video_stream_id,
                         std::uint32_t config_id);
  void observe_config_first_frame_locked();
  void clear_stream_queues_for_reset();

  static constexpr std::size_t kMaxPendingVideoFrames = 16;
  static constexpr std::size_t kMaxPendingAudioFrames = 6;
  static constexpr std::size_t kMaxPendingTouchBarMessages = 32;

  std::uint64_t link_id_;
  deskmate::platform::AoaIdentity identity_;
  std::uint16_t width_;
  std::uint16_t height_;
  std::uint16_t hz_;
  bool allow_hevc_;
  bool stylus_pen_available_{true};
  bool allow_hdr10_p010_{false};
  std::atomic<bool> accept_device_resolution_;
  std::atomic<bool> mirror_available_{true};
  std::shared_ptr<LinkTransport> transport_;
  deskmate::protocol::SteadyClock clock_;
  std::unique_ptr<Boundary> boundary_;
  std::unique_ptr<deskmate::protocol::HostSession> session_;
  mutable std::mutex session_mutex_;
  std::atomic<bool> capture_intent_{false};
  std::atomic<bool> input_intent_{false};
  mutable std::mutex video_mutex_;
  std::deque<PendingVideo> video_queue_;
  std::atomic<std::size_t> queued_video_frames_{0};
  mutable std::mutex audio_mutex_;
  std::deque<PendingAudio> audio_queue_;
  std::atomic<std::size_t> queued_audio_frames_{0};
  mutable std::mutex touch_bar_mutex_;
  std::deque<PendingTouchBar> touch_bar_queue_;
  std::atomic<bool> scheduler_congested_{false};
  std::atomic<std::size_t> pending_video_bytes_{0};
  std::atomic<std::uint64_t> submitted_{0};
  std::atomic<std::uint64_t> sent_{0};
  std::atomic<std::uint64_t> dropped_{0};
  std::atomic<std::uint64_t> idr_wait_rejects_{0};
  std::atomic<std::uint64_t> input_events_{0};
  std::atomic<std::uint64_t> reconnects_{0};
  std::atomic<std::uint64_t> session_generation_{0};
  std::atomic<std::uint64_t> local_forced_keyframe_requests_{0};
  std::atomic<std::uint64_t> config_first_frame_requests_{0};
  std::uint32_t last_config_first_frame_id_{0};
  std::atomic<std::uint32_t> requested_idr_{0};
  std::atomic<std::uint64_t> last_idr_request_ns_{0};
  std::atomic<bool> drop_until_keyframe_{false};
  std::atomic<bool> local_keyframe_pending_{false};
  std::atomic<deskmate::platform::RecoveryRequestSource>
      local_keyframe_source_{deskmate::platform::RecoveryRequestSource::Unknown};
  std::atomic<std::uint64_t> last_local_idr_request_ns_{0};
  std::atomic<std::uint64_t> lan_silence_generation_{0};
  std::uint32_t next_config_id_{1};
};

}  // namespace deskmate::windows
