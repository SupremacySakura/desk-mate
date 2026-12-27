#pragma once

#include "deskmate/byte_io.hpp"
#include "deskmate/platform/aoa.hpp"
#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/platform/performance_diagnostics.hpp"
#include "deskmate/protocol.hpp"
#include "deskmate/session.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace deskmate::windows {

// Back-pressure congestion probe threshold for SessionLink::pump().
// Underlying core scheduler caps pending video bytes at 2 MiB; using 1 MiB
// (50% watermark) prevents high-motion 120Hz frames (~279 KB) from falsely
// tripping congestion and halving FPS to 60Hz while preserving backlog safety.
inline constexpr std::size_t kSchedulerCongestedPendingBytes = 1024U * 1024U;

struct LinkStats {
  std::uint64_t rx_bytes{};
  std::uint64_t tx_bytes{};
  std::uint64_t frames_submitted{};
  std::uint64_t frames_sent{};
  std::uint64_t frames_dropped{};
  std::uint64_t idr_wait_rejects{};
  std::uint64_t write_timeouts{};
  std::uint64_t input_events{};
  std::uint64_t bulk_errors{};
  std::uint64_t usb_urb_max_us{};
  std::uint64_t usb_gap_max_us{};
  std::uint64_t usb_blocked_count{};
  std::uint64_t idr_recovery_generation{1};
  std::uint64_t idr_recovery_requests{};
  std::uint64_t idr_recovery_peer_requests{};
  std::uint64_t idr_recovery_congestion_requests{};
  std::uint64_t idr_recovery_local_mode_requests{};
  std::uint64_t idr_recovery_first_writes{};
  std::uint64_t idr_recovery_completed{};
  std::uint64_t idr_recovery_active_records{};
  bool idr_recovery_has_last_wait{false};
  std::uint64_t idr_recovery_last_wait_ns{};
  std::uint64_t idr_recovery_max_wait_ns{};
  std::string idr_recovery_last_source{"none"};
  std::string idr_recovery_last_wait_source{"none"};
  std::string idr_recovery_last_completed_source{"none"};
  std::string idr_recovery_last_request_source{"none"};
  std::uint64_t local_forced_keyframe_requests{};
  std::uint64_t config_first_frame_requests{};
  bool is_lan{false};
  bool usb_completion_available{false};
  std::uint64_t udp_frames_sent{};
  std::uint64_t fallback_attempts{};
  std::uint64_t fallback_tcp_queued_frames{};
  std::uint64_t fallback_tcp_rejected_frames{};
  std::uint64_t fallback_resolved_attempts{};
  std::uint64_t scheduler_video_frames_enqueued{};
  std::uint64_t scheduler_video_frames_submitted{};
  std::uint64_t scheduler_video_frames_completed{};
  std::uint64_t scheduler_video_frames_failed{};
  std::uint64_t scheduler_video_frames_dropped{};
  std::uint64_t scheduler_video_bytes_enqueued{};
  std::uint64_t scheduler_video_bytes_submitted{};
  std::uint64_t scheduler_video_bytes_completed{};
  std::uint64_t tcp_video_bytes_written{};
  std::uint64_t usb_video_bytes_submit_accepted{};
  std::uint64_t scheduler_video_bytes_partial{};
};

// One independent AOA link. The transport is injected so the session pump,
// frame routing and 12 KiB fragment policy can be exercised on any host.
class LinkTransport : public deskmate::protocol::ByteIo {
 public:
  ~LinkTransport() override = default;
  [[nodiscard]] virtual bool alive() const = 0;
  [[nodiscard]] virtual bool rearm_after_cancel() { return alive(); }
  [[nodiscard]] virtual std::uint64_t rx_bytes() const { return 0; }
  [[nodiscard]] virtual std::uint64_t tx_bytes() const { return 0; }
  [[nodiscard]] virtual std::uint64_t bulk_errors() const { return 0; }
  [[nodiscard]] virtual std::uint64_t write_timeouts() const { return 0; }
  [[nodiscard]] virtual std::uint64_t usb_urb_max_us() const { return 0; }
  [[nodiscard]] virtual std::uint64_t usb_gap_max_us() const { return 0; }
  [[nodiscard]] virtual std::uint64_t usb_blocked_count() const { return 0; }
  [[nodiscard]] virtual std::string last_error() const { return {}; }
  [[nodiscard]] virtual std::string usb_speed_label() const { return "Unknown"; }
  [[nodiscard]] virtual std::size_t active_out_slots() const { return 8U; }
  [[nodiscard]] virtual std::uint16_t usb_bcd() const { return 0; }
  [[nodiscard]] virtual std::uint16_t bulk_out_max_packet() const { return 0; }
  [[nodiscard]] virtual bool is_usb_high_speed_or_slower() const { return false; }
  virtual void set_rx_callback(std::function<void()>) {}
  [[nodiscard]] virtual bool consume_until_client_hello() { return false; }
  virtual void drain_rx() {}
  [[nodiscard]] virtual bool consume_write_blocked() noexcept { return false; }
  // Hint the transport about the active video stream frame rate so write
  // timeout and back-off can scale with the per-frame budget. Default no-op.
  virtual void set_stream_fps(int fps) { (void)fps; }
  [[nodiscard]] virtual bool is_lan_transport() const { return false; }
  [[nodiscard]] virtual bool is_usb_ip_transport() const { return false; }
  [[nodiscard]] virtual deskmate::platform::LanUdpVideoSender* lan_udp_sender() {
    return nullptr;
  }
  [[nodiscard]] virtual const deskmate::platform::LanUdpVideoSender*
  lan_udp_sender() const {
    return nullptr;
  }
  [[nodiscard]] virtual deskmate::platform::LanLinkMetrics lan_metrics()
      const {
    return {};
  }
  virtual void set_lan_silenced(bool silenced) { (void)silenced; }
  [[nodiscard]] virtual bool is_lan_silenced() const { return false; }
  [[nodiscard]] virtual std::uint64_t lan_silence_generation() const {
    return 0;
  }
};

struct PendingVideo {
  std::vector<std::uint8_t> bytes;
  std::uint64_t pts_us{};
  bool keyframe{};
};

struct PendingAudio {
  std::vector<std::uint8_t> pcm;
  std::uint64_t pts_us{};
};

struct PendingTouchBar {
  deskmate::protocol::ControlOpcode opcode{
      deskmate::protocol::ControlOpcode::TouchBarSystemState};
  std::vector<std::uint8_t> body;
};

class LinkSession {
 public:
  virtual ~LinkSession() = default;

  [[nodiscard]] virtual std::uint64_t id() const = 0;
  [[nodiscard]] virtual const deskmate::platform::AoaIdentity& identity()
      const = 0;
  [[nodiscard]] virtual deskmate::protocol::SessionState state() const = 0;
  [[nodiscard]] virtual std::string negotiated_summary() const = 0;
  [[nodiscard]] virtual LinkStats stats() const = 0;

  virtual void submit_video(std::vector<std::uint8_t> annex_b,
                            std::uint64_t pts_us, bool keyframe) = 0;
  virtual void submit_audio(std::vector<std::uint8_t> pcm,
                            std::uint64_t pts_us) {
    (void)pcm;
    (void)pts_us;
  }
  virtual void submit_touch_bar(deskmate::protocol::ControlOpcode opcode,
                                std::vector<std::uint8_t> body) {
    (void)opcode;
    (void)body;
  }
  [[nodiscard]] virtual std::vector<deskmate::protocol::InputEvent>
  take_input() = 0;
  [[nodiscard]] virtual std::vector<deskmate::protocol::PenInputEvent>
  take_pen_input() {
    return {};
  }
  virtual void send_tablet_target_info(std::uint32_t width_px,
                                       std::uint32_t height_px) {
    (void)width_px;
    (void)height_px;
  }
  [[nodiscard]] virtual std::vector<deskmate::protocol::ReceivedTouchBarMessage>
  take_touch_bar_messages() {
    return {};
  }
  [[nodiscard]] virtual bool clipboard_sync_negotiated() const { return false; }
  [[nodiscard]] virtual deskmate::protocol::ClipboardSendStatus
  send_clipboard_text(std::string_view utf8) {
    (void)utf8;
    return deskmate::protocol::ClipboardSendStatus::NotNegotiated;
  }
  [[nodiscard]] virtual std::vector<deskmate::protocol::ReceivedClipboardText>
  take_clipboard_texts() {
    return {};
  }
  [[nodiscard]] virtual std::vector<deskmate::protocol::TextInputMessage>
  take_text_input_messages() {
    return {};
  }
  [[nodiscard]] virtual std::vector<deskmate::protocol::OrderedHostInputItem>
  take_ordered_input_and_text() {
    return {};
  }
  [[nodiscard]] virtual std::uint32_t take_keyframe_request() = 0;
  // True when a frame was dropped mid-GOP and the capture side must emit a
  // fresh IDR before any further P-frame can be decoded by the device.
  [[nodiscard]] virtual bool consume_local_keyframe_request() { return false; }
  [[nodiscard]] virtual deskmate::platform::RecoveryRequestSource
  local_keyframe_request_source() const {
    return deskmate::platform::RecoveryRequestSource::Unknown;
  }
  // True once the session negotiated STREAM_COMMITTED and the Host state
  // permits capture/encoding. The capture pipeline starts only then, so it
  // encodes at the negotiated codec and resolution instead of the CLI default.
  [[nodiscard]] virtual bool capture_requested() const = 0;
  [[nodiscard]] virtual bool input_requested() const = 0;
  [[nodiscard]] virtual std::optional<deskmate::protocol::StreamProfile>
  negotiated_profile() const = 0;
  [[nodiscard]] virtual deskmate::protocol::ClientPlatform peer_platform()
      const {
    return deskmate::protocol::ClientPlatform::Unknown;
  }
  [[nodiscard]] virtual int max_supported_refresh_hz() const { return 0; }
  [[nodiscard]] virtual int request_refresh_hz_reconfigure(int target_hz) {
    (void)target_hz;
    return 0;
  }
  [[nodiscard]] virtual deskmate::protocol::WorkMode work_mode() const {
    return deskmate::protocol::WorkMode::ExtendedDisplay;
  }
  virtual void set_mirror_available(bool available) { (void)available; }
  [[nodiscard]] virtual deskmate::protocol::SessionCommandStatus set_work_mode(
      deskmate::protocol::WorkMode mode) {
    (void)mode;
    return deskmate::protocol::SessionCommandStatus::InvalidState;
  }
  [[nodiscard]] virtual deskmate::protocol::StreamQualityMessage
  stream_quality() const {
    return {};
  }
  [[nodiscard]] virtual std::uint64_t stream_quality_revision() const {
    return 0;
  }
  [[nodiscard]] virtual deskmate::protocol::ColorProfileMessage color_profile()
      const {
    return {};
  }
  [[nodiscard]] virtual std::uint64_t color_profile_revision() const {
    return 0;
  }
  [[nodiscard]] virtual bool is_reconfiguring() const { return false; }
  [[nodiscard]] virtual bool is_awaiting_first_idr() const { return false; }
  [[nodiscard]] virtual bool peer_supports_hdr10() const { return false; }
  [[nodiscard]] virtual bool request_pixel_format_reconfigure(
      deskmate::protocol::PixelFormat target_format) {
    (void)target_format;
    return false;
  }
  [[nodiscard]] virtual bool request_encoder_reconfigure(
      deskmate::protocol::VideoEncoder target_encoder) {
    (void)target_encoder;
    return false;
  }
  virtual bool send_color_profile_ack(
      deskmate::protocol::ColorProfileMode effective_mode,
      deskmate::protocol::DynamicRangeMode effective_dynamic_range =
          deskmate::protocol::DynamicRangeMode::Sdr8Bit,
      bool fallback_8bit = false) {
    (void)effective_mode;
    (void)effective_dynamic_range;
    (void)fallback_8bit;
    return false;
  }
  virtual bool send_mic_control(deskmate::protocol::MicControlMessage msg) {
    (void)msg;
    return false;
  }
  [[nodiscard]] virtual std::vector<deskmate::protocol::MicControlMessage>
  take_mic_control_messages() {
    return {};
  }
  [[nodiscard]] virtual std::vector<deskmate::protocol::ReceivedAudioFrame>
  take_uplink_audio_frames() {
    return {};
  }
  [[nodiscard]] virtual std::vector<deskmate::protocol::SessionReadinessMessage>
  take_session_readiness_messages() {
    return {};
  }
  [[nodiscard]] virtual bool peer_has_capabilities() const { return false; }
  [[nodiscard]] virtual bool peer_supports_readiness_feedback() const {
    return false;
  }
  [[nodiscard]] virtual std::uint16_t peer_protocol_caps() const { return 0; }
  [[nodiscard]] virtual bool request_resolution_reconfigure(
      std::uint16_t width, std::uint16_t height, std::uint16_t refresh_hz) {
    (void)width;
    (void)height;
    (void)refresh_hz;
    return false;
  }
  [[nodiscard]] virtual std::pair<std::uint16_t, std::uint16_t>
  peer_max_resolution() const {
    return {0, 0};
  }

  [[nodiscard]] virtual bool has_pending_output() const { return false; }
  [[nodiscard]] virtual bool video_congested() const { return false; }
  [[nodiscard]] virtual std::size_t pending_video_bytes() const { return 0; }
  [[nodiscard]] virtual std::size_t pending_video_frames() const { return 0; }
  [[nodiscard]] virtual bool is_terminal() const { return false; }
  [[nodiscard]] virtual std::optional<deskmate::protocol::SessionFailure>
  failure() const {
    return std::nullopt;
  }
  [[nodiscard]] virtual std::string failure_reason() const { return {}; }
  [[nodiscard]] virtual std::string transport_last_error() const { return {}; }
  [[nodiscard]] virtual std::string usb_speed_label() const { return "Unknown"; }
  [[nodiscard]] virtual std::size_t active_out_slots() const { return 8U; }
  [[nodiscard]] virtual std::uint16_t usb_bcd() const { return 0; }
  [[nodiscard]] virtual std::uint16_t bulk_out_max_packet() const { return 0; }
  [[nodiscard]] virtual bool is_usb_high_speed_or_slower() const { return false; }
  [[nodiscard]] virtual std::uint64_t reconnect_count() const { return 0; }
  [[nodiscard]] virtual std::uint64_t session_generation() const { return 0; }
  [[nodiscard]] virtual std::uint64_t rx_bytes() const { return stats().rx_bytes; }
  [[nodiscard]] virtual std::uint64_t tx_bytes() const { return stats().tx_bytes; }
  [[nodiscard]] virtual bool transport_alive() const { return true; }
  [[nodiscard]] virtual bool consume_write_blocked() { return false; }
  // Forward a stream fps hint to the underlying transport so it can tune
  // USB write timeout / back-off for the per-frame budget. Default no-op.
  virtual void set_stream_fps(int fps) { (void)fps; }
  virtual void set_rx_callback(std::function<void()>) {}
  virtual void set_accept_device_resolution(bool) {}
  virtual void restart_session() {}
  virtual void request_disconnect() {}
  [[nodiscard]] virtual bool transport_consume_until_client_hello() { return false; }
  virtual void transport_drain_rx() {}
  virtual void enter_standby() {}
  virtual void resume_from_standby() {}
  [[nodiscard]] virtual deskmate::protocol::SessionCommandStatus
  handle_host_event(deskmate::protocol::HostEvent) {
    return deskmate::protocol::SessionCommandStatus::InvalidState;
  }

  [[nodiscard]] virtual bool is_lan() const { return false; }
  [[nodiscard]] virtual bool is_usb_ip() const { return false; }
  [[nodiscard]] virtual deskmate::platform::LanLinkMetrics lan_metrics()
      const {
    return {};
  }
  virtual void set_lan_silenced(bool silenced) { (void)silenced; }
  [[nodiscard]] virtual bool is_lan_silenced() const { return false; }
  [[nodiscard]] virtual std::uint64_t lan_silence_generation() const {
    return 0;
  }

  virtual void pump() = 0;
  virtual void stop() = 0;
  // Releases the USB handle after the pump loop has exited. Keeping this
  // separate from stop() avoids tearing the handle down while pump() is still
  // running on the pump thread.
  virtual void close_transport() {}
};

class LinkFactory {
 public:
  virtual ~LinkFactory() = default;
  [[nodiscard]] virtual std::unique_ptr<LinkSession> attach(
      std::unique_ptr<LinkTransport> transport,
      deskmate::platform::AoaIdentity identity, std::uint64_t link_id) = 0;
};

// Owns all concurrently connected devices. Each link keeps its own session,
// video queue and input queue; one slow device never blocks another.
class LinkManager {
 public:
  explicit LinkManager(LinkFactory& factory);

  [[nodiscard]] std::uint64_t add(std::unique_ptr<LinkTransport> transport,
                                  deskmate::platform::AoaIdentity identity);
  void pump_all();
  void submit_video_to_all(std::vector<std::uint8_t> annex_b,
                           std::uint64_t pts_us, bool keyframe);
  [[nodiscard]] std::vector<std::pair<std::uint64_t,
                                      deskmate::protocol::InputEvent>>
  drain_input();
  void disconnect(std::uint64_t link_id);
  void stop_all();

  [[nodiscard]] std::vector<std::uint64_t> live_ids() const;
  [[nodiscard]] std::size_t size() const;
  [[nodiscard]] std::vector<std::shared_ptr<LinkSession>> snapshot() const;
  // Returns the link with `link_id`, or nullptr when it is gone. Used to route
  // an encoder callback to exactly one device instead of broadcasting.
  [[nodiscard]] std::shared_ptr<LinkSession> find(std::uint64_t link_id) const;

 private:
  LinkFactory& factory_;
  mutable std::mutex mutex_;
  std::uint64_t next_id_{1};
  std::unordered_map<std::uint64_t, std::shared_ptr<LinkSession>> links_;
};

[[nodiscard]] std::uint32_t random_nonzero_u32();

[[nodiscard]] inline std::pair<std::uint16_t, std::uint16_t>
select_peer_max_resolution(
    const std::vector<deskmate::protocol::DisplayResolution>& resolutions,
    std::uint16_t fallback_w = 0, std::uint16_t fallback_h = 0) noexcept {
  std::uint16_t best_w = 0;
  std::uint16_t best_h = 0;
  std::uint64_t best_area = 0;
  for (const auto& res : resolutions) {
    if (res.width == 0 || res.height == 0) {
      continue;
    }
    const std::uint64_t area =
        static_cast<std::uint64_t>(res.width) *
        static_cast<std::uint64_t>(res.height);
    if (area > best_area) {
      best_area = area;
      best_w = res.width;
      best_h = res.height;
    }
  }
  if (best_w == 0 || best_h == 0) {
    return {fallback_w, fallback_h};
  }
  return {best_w, best_h};
}

// Real libusb implementation used on Windows. Discovery is split from attach so
// the AOA control handshake can be unit-tested with a fake backend.
class AoaDiscovery {
 public:
  virtual ~AoaDiscovery() = default;
  [[nodiscard]] virtual std::vector<deskmate::platform::AoaIdentity>
  list_candidates() = 0;
  [[nodiscard]] virtual std::unique_ptr<LinkTransport> attach(
      const deskmate::platform::AoaIdentity& identity, std::string& error) = 0;
};

}  // namespace deskmate::windows
