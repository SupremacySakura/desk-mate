#pragma once

#include "deskmate/lan_policy.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/platform/lan_socket.hpp"

#include <algorithm>
#include <array>
#include <optional>

namespace deskmate::platform {

inline constexpr std::uint64_t kDefaultPairingQrTtlNs = 180'000'000'000ULL;
inline constexpr std::size_t kLanUdpBindPacketSize = 24;

struct TrustedLanDevice {
  std::string fingerprint;
  std::array<std::uint8_t, lan::kEd25519PublicKeySize> ed25519_public{};
  std::string device_name;
  protocol::ClientPlatform platform{protocol::ClientPlatform::Unknown};
  std::int64_t last_seen_epoch_s{0};

  friend bool operator==(const TrustedLanDevice&, const TrustedLanDevice&) = default;
};

namespace detail {
template <typename Handle>
[[nodiscard]] std::string lan_string(Handle* handle, bool (*read)(const Handle*, DmOwnedBytes*)) {
  cabi_detail::OwnedBytesGuard bytes;
  return read(handle, &bytes.buf) ? bytes.to_string() : std::string{};
}

[[nodiscard]] inline lan::LanPeerIdentity lan_peer(const DmLanPeerIdentity& source) {
  lan::LanPeerIdentity peer;
  std::ranges::copy(source.ed25519_public, peer.ed25519_public.begin());
  peer.fingerprint = cabi_detail::to_string(source.fingerprint);
  peer.device_name = cabi_detail::to_string(source.device_name);
  peer.platform = static_cast<protocol::ClientPlatform>(source.platform);
  return peer;
}
}  // namespace detail

class LanIdentityStore {
 public:
  [[nodiscard]] bool load_or_create(std::string_view path) {
    return dm_lan_identity_store_load_or_create(handle_.get(), cabi_detail::to_slice(path));
  }

  [[nodiscard]] bool is_loaded() const noexcept {
    return dm_lan_identity_store_is_loaded(handle_.get());
  }
  [[nodiscard]] std::string last_error() const {
    return detail::lan_string(handle_.get(), dm_lan_identity_store_last_error);
  }
  [[nodiscard]] std::string host_fingerprint() const {
    return detail::lan_string(handle_.get(), dm_lan_identity_store_host_fingerprint);
  }
  [[nodiscard]] std::size_t trusted_count() const {
    return dm_lan_identity_store_trusted_count(handle_.get());
  }
  [[nodiscard]] std::vector<TrustedLanDevice> trusted_devices() const {
    std::vector<TrustedLanDevice> out;
    dm_lan_identity_store_trusted_devices(
        handle_.get(), &out, [](void* ctx, const DmTrustedLanDevice* devices, std::size_t count) {
          auto& result = *static_cast<std::vector<TrustedLanDevice>*>(ctx);
          result.reserve(count);
          for (std::size_t i = 0; i < count; ++i) {
            const auto& source = devices[i];
            auto& device = result.emplace_back();
            device.fingerprint = cabi_detail::to_string(source.fingerprint);
            std::ranges::copy(source.ed25519_public, device.ed25519_public.begin());
            device.device_name = cabi_detail::to_string(source.device_name);
            device.platform = static_cast<protocol::ClientPlatform>(source.platform);
            device.last_seen_epoch_s = source.last_seen_epoch_s;
          }
        });
    return out;
  }
  bool revoke_device(std::string_view fingerprint) {
    return dm_lan_identity_store_revoke_device(handle_.get(), cabi_detail::to_slice(fingerprint));
  }
  bool clear_trusted_devices() {
    return dm_lan_identity_store_clear_trusted_devices(handle_.get());
  }

 private:
  friend class LanHostServer;
  std::unique_ptr<DmLanIdentityStore, decltype(&dm_lan_identity_store_free)> handle_{
      dm_lan_identity_store_new(), dm_lan_identity_store_free};
};

class LanPairingSessionManager {
 public:
  explicit LanPairingSessionManager(
      protocol::MonotonicClock& clock,
      std::uint64_t qr_ttl_ns = kDefaultPairingQrTtlNs,
      std::uint32_t max_pin_failures = lan::kPinMaxConsecutiveFailures,
      std::uint64_t pin_cooldown_ns = lan::kPinCooldownNs)
      : handle_(dm_lan_pairing_manager_new(
                    protocol::detail::make_clock_vtable(clock), qr_ttl_ns,
                    max_pin_failures, pin_cooldown_ns),
                dm_lan_pairing_manager_free) {}

  [[nodiscard]] bool refresh_pairing() {
    return dm_lan_pairing_manager_refresh_pairing(handle_.get());
  }
  [[nodiscard]] std::string current_pin() const {
    return detail::lan_string(handle_.get(), dm_lan_pairing_manager_current_pin);
  }
  [[nodiscard]] bool is_pin_locked_out() const noexcept {
    return dm_lan_pairing_manager_is_pin_locked_out(handle_.get());
  }
  [[nodiscard]] std::uint64_t qr_remaining_seconds() const noexcept {
    return dm_lan_pairing_manager_qr_remaining_seconds(handle_.get());
  }
  [[nodiscard]] std::string build_pairing_qr_uri(
      std::string_view local_ip, std::uint16_t tcp_port, std::string_view host_name,
      std::string_view host_fingerprint, bool allow_loopback = false) const {
    cabi_detail::OwnedBytesGuard out;
    if (!dm_lan_pairing_manager_build_qr_uri(
            handle_.get(), cabi_detail::to_slice(local_ip), tcp_port,
            cabi_detail::to_slice(host_name), cabi_detail::to_slice(host_fingerprint),
            allow_loopback, &out.buf)) {
      return {};
    }
    return out.to_string();
  }

 private:
  friend class LanHostServer;
  std::unique_ptr<DmLanPairingSessionManager, decltype(&dm_lan_pairing_manager_free)> handle_;
};

class LanDiscoveryResponder {
 public:
  [[nodiscard]] bool start(
      std::uint16_t udp_port = lan::kDefaultLanDiscoveryUdpPort,
      std::string_view host_name = {}, std::string_view fingerprint = {},
      std::string_view os_tag = {}, std::uint16_t tcp_port = lan::kDefaultLanControlPort,
      bool allow_loopback = false, std::string_view bind_ip = {}) {
    return dm_lan_discovery_responder_start(
        handle_.get(), udp_port, cabi_detail::to_slice(host_name),
        cabi_detail::to_slice(fingerprint), cabi_detail::to_slice(os_tag),
        tcp_port, allow_loopback, cabi_detail::to_slice(bind_ip));
  }
  void stop() noexcept { dm_lan_discovery_responder_stop(handle_.get()); }
  void update_advertisement(std::string_view host_name, std::string_view fingerprint,
                            std::uint16_t tcp_port) {
    dm_lan_discovery_responder_update_advertisement(
        handle_.get(), cabi_detail::to_slice(host_name), cabi_detail::to_slice(fingerprint),
        tcp_port);
  }
  void set_usb_ips(const std::vector<std::string>& usb_ips) {
    std::vector<DmSlice> entries;
    entries.reserve(usb_ips.size());
    for (const auto& ip : usb_ips) {
      entries.push_back(cabi_detail::to_slice(ip));
    }
    dm_lan_discovery_responder_set_usb_ips(handle_.get(), entries.data(), entries.size());
  }
  std::size_t pump() { return dm_lan_discovery_responder_pump(handle_.get()); }
  [[nodiscard]] bool is_running() const noexcept {
    return dm_lan_discovery_responder_is_running(handle_.get());
  }
  [[nodiscard]] std::uint16_t local_port() const noexcept {
    return dm_lan_discovery_responder_local_port(handle_.get());
  }

 private:
  std::unique_ptr<DmLanDiscoveryResponder, decltype(&dm_lan_discovery_responder_free)> handle_{
      dm_lan_discovery_responder_new(), dm_lan_discovery_responder_free};
};

[[nodiscard]] inline std::array<std::uint8_t, kLanUdpBindPacketSize> build_udp_bind_packet(
    std::span<const std::uint8_t, lan::kAeadKeySize> key, std::uint32_t session_nonce) noexcept {
  std::array<std::uint8_t, kLanUdpBindPacketSize> packet{};
  dm_lan_build_udp_bind_packet(key.data(), session_nonce, packet.data());
  return packet;
}

enum class LanVideoSendOutcome : std::uint8_t {
  UdpSent = 0,
  FallbackToTcp = 1,
  Error = 2,
};

enum class LanUdpFallbackReason : std::uint8_t {
  None = 0,
  LocalUdpOpenFailed = 1,
  ClientFallbackTcpFlag = 2,
  HostBindTimeout = 3,
};

enum class LanUdpBindTimeoutPath : std::uint8_t {
  None = 0,
  PumpBindPackets = 1,
  SendVideoFrame = 2,
};

enum class LanUdpState : std::uint8_t {
  Idle = 0,
  UdpOpenFailed = 1,
  AwaitingBind = 2,
  UdpBound = 3,
  UdpActive = 4,
  FallbackClientFlag = 5,
  FallbackHostBindTimeout = 6,
  LateBindAfterFallback = 7,
};

struct PrevStreamLanSummary {
  bool valid{false};
  std::uint32_t stream_id{0};
  std::uint64_t udp_sent_frames{0};
  std::uint64_t udp_bytes{0};
  std::uint64_t fallback_tcp_queued{0};
  std::uint64_t fallback_frame_too_large{0};
  std::uint64_t fallback_no_bind{0};
  std::uint64_t fallback_session_gate{0};
  std::uint64_t fallback_session_pending_tcp_bytes{0};
  std::uint64_t cfg_rx{0};
  std::uint64_t bind_ok{0};
  std::int64_t first_cfg_ms{-1};
  std::int64_t bind_ms{-1};
};

struct LanLinkMetrics {
  std::uint32_t rtt_us{0};
  std::uint32_t jitter_us{0};
  std::uint32_t loss_ppm{0};
  std::uint32_t fec_recovered_frames{0};
  std::uint32_t unrecoverable_frames{0};
  std::uint32_t rx_bitrate_kbps{0};
  std::uint32_t target_bitrate_kbps{0};
  bool udp_bound{false};
  bool fallback_tcp{false};
  std::uint64_t udp_frames_sent{0};
  std::uint64_t tcp_fallback_frames{0};
  // Bytes returned by successful UDP sends. udp_bytes_sent always equals
  // udp_data_bytes_sent + udp_fec_bytes_sent, including completed shards from
  // a frame that later failed and fell back to TCP.
  std::uint64_t udp_bytes_sent{0};
  std::uint64_t udp_data_bytes_sent{0};
  std::uint64_t udp_fec_bytes_sent{0};
  std::uint64_t udp_datagrams_sent{0};
  std::uint64_t udp_frames_failed{0};
  // Bytes from the final datagram when send returned Ok with a short write.
  // Those bytes are already included in udp_bytes_sent and the data/FEC split.
  std::uint64_t udp_partial_bytes_sent{0};
  std::uint64_t fallback_no_bind_frames{0};
  std::uint64_t fallback_config_frames{0};
  std::uint64_t fallback_frame_too_large_frames{0};
  std::uint64_t fallback_session_gate_frames{0};
  std::uint64_t fallback_session_not_streaming{0};
  std::uint64_t fallback_session_pending_idr{0};
  std::uint64_t fallback_session_pending_tcp_bytes{0};
  std::uint64_t fallback_stream_mismatch_frames{0};
  std::uint64_t fallback_send_error_frames{0};
  std::uint64_t fallback_attempts{0};
  // TCP fallback frames accepted into the HostSession scheduler queue
  // (VideoSendStatus::Sent == SchedulerQueueStatus::Queued; does not imply
  // wire completion on the TCP socket).
  std::uint64_t fallback_tcp_queued_frames{0};
  // TCP fallback frames rejected by HostSession::send_video_frame
  // (e.g. IdrRequired, NotStreaming, Paused, QueueFull/Invalid).
  std::uint64_t fallback_tcp_rejected_frames{0};
  // Compatibility alias for fallback_tcp_queued_frames (scheduler-enqueued,
  // not wire-completed).
  std::uint64_t fallback_tcp_sent_frames{0};
  std::uint64_t fallback_resolved_attempts{0};

  // Observation-only UDP lifecycle & fallback diagnostics (no key/secret data).
  // `fallback_config_frames` retains its exact legacy semantics.
  bool udp_open{false};
  LanUdpState udp_state{LanUdpState::Idle};
  LanUdpFallbackReason first_fallback_reason{LanUdpFallbackReason::None};
  LanUdpFallbackReason active_fallback_reason{LanUdpFallbackReason::None};
  LanUdpFallbackReason latest_fallback_reason{LanUdpFallbackReason::None};
  LanUdpBindTimeoutPath host_bind_timeout_path{LanUdpBindTimeoutPath::None};
  std::uint64_t udp_open_failed_events{0};
  std::uint64_t client_fallback_flag_events{0};
  std::uint64_t client_fallback_flag_after_fallback_events{0};
  std::uint64_t host_bind_timeout_events{0};
  std::uint64_t late_bind_events{0};
  std::uint64_t config_received_events{0};
  std::uint64_t config_ack_events{0};
  std::uint64_t config_ack_send_failed_events{0};
  std::uint64_t bind_verified_events{0};
  std::uint64_t fallback_udp_open_failed_frames{0};
  std::uint64_t fallback_client_flag_frames{0};
  std::uint64_t fallback_host_bind_timeout_frames{0};
  bool has_diag_origin_ns{false};
  std::uint64_t diag_origin_ns{0};
  bool has_first_config_received_ns{false};
  std::uint64_t first_config_received_ns{0};
  bool has_config_received_ns{false};
  std::uint64_t last_config_received_ns{0};
  bool has_first_config_ack_generated_ns{false};
  std::uint64_t first_config_ack_generated_ns{0};
  bool has_config_ack_ns{false};
  std::uint64_t last_config_ack_ns{0};
  bool has_bind_verified_ns{false};
  std::uint64_t bind_verified_ns{0};
  bool has_late_bind_ns{false};
  std::uint64_t late_bind_ns{0};
  bool has_first_udp_sent_ns{false};
  std::uint64_t first_udp_sent_ns{0};
  bool has_first_fallback_ns{false};
  std::uint64_t first_fallback_ns{0};
  bool has_latest_fallback_ns{false};
  std::uint64_t latest_fallback_ns{0};
  bool has_host_bind_timeout_ns{false};
  std::uint64_t host_bind_timeout_ns{0};
  std::uint32_t diag_video_stream_id{1};
  std::uint8_t diag_key_epoch{0};
  PrevStreamLanSummary prev_stream{};
  bool udp_audio_active{false};
  std::uint64_t udp_audio_sent{0};
};

namespace detail {
template <typename Out, typename In>
[[nodiscard]] Out convert_lan_metrics(const In& in) noexcept {
  Out out{};
  out.rtt_us = in.rtt_us;
  out.jitter_us = in.jitter_us;
  out.loss_ppm = in.loss_ppm;
  out.fec_recovered_frames = in.fec_recovered_frames;
  out.unrecoverable_frames = in.unrecoverable_frames;
  out.rx_bitrate_kbps = in.rx_bitrate_kbps;
  out.target_bitrate_kbps = in.target_bitrate_kbps;
  out.udp_bound = in.udp_bound;
  out.fallback_tcp = in.fallback_tcp;
  out.udp_frames_sent = in.udp_frames_sent;
  out.tcp_fallback_frames = in.tcp_fallback_frames;
  out.udp_bytes_sent = in.udp_bytes_sent;
  out.udp_data_bytes_sent = in.udp_data_bytes_sent;
  out.udp_fec_bytes_sent = in.udp_fec_bytes_sent;
  out.udp_datagrams_sent = in.udp_datagrams_sent;
  out.udp_frames_failed = in.udp_frames_failed;
  out.udp_partial_bytes_sent = in.udp_partial_bytes_sent;
  out.fallback_no_bind_frames = in.fallback_no_bind_frames;
  out.fallback_config_frames = in.fallback_config_frames;
  out.fallback_frame_too_large_frames = in.fallback_frame_too_large_frames;
  out.fallback_session_gate_frames = in.fallback_session_gate_frames;
  out.fallback_session_not_streaming = in.fallback_session_not_streaming;
  out.fallback_session_pending_idr = in.fallback_session_pending_idr;
  out.fallback_session_pending_tcp_bytes = in.fallback_session_pending_tcp_bytes;
  out.fallback_stream_mismatch_frames = in.fallback_stream_mismatch_frames;
  out.fallback_send_error_frames = in.fallback_send_error_frames;
  out.fallback_attempts = in.fallback_attempts;
  out.fallback_tcp_queued_frames = in.fallback_tcp_queued_frames;
  out.fallback_tcp_rejected_frames = in.fallback_tcp_rejected_frames;
  out.fallback_tcp_sent_frames = in.fallback_tcp_sent_frames;
  out.fallback_resolved_attempts = in.fallback_resolved_attempts;
  out.udp_open = in.udp_open;
  out.udp_state = static_cast<decltype(out.udp_state)>(in.udp_state);
  out.first_fallback_reason = static_cast<decltype(out.first_fallback_reason)>(in.first_fallback_reason);
  out.active_fallback_reason = static_cast<decltype(out.active_fallback_reason)>(in.active_fallback_reason);
  out.latest_fallback_reason = static_cast<decltype(out.latest_fallback_reason)>(in.latest_fallback_reason);
  out.host_bind_timeout_path = static_cast<decltype(out.host_bind_timeout_path)>(in.host_bind_timeout_path);
  out.udp_open_failed_events = in.udp_open_failed_events;
  out.client_fallback_flag_events = in.client_fallback_flag_events;
  out.client_fallback_flag_after_fallback_events = in.client_fallback_flag_after_fallback_events;
  out.host_bind_timeout_events = in.host_bind_timeout_events;
  out.late_bind_events = in.late_bind_events;
  out.config_received_events = in.config_received_events;
  out.config_ack_events = in.config_ack_events;
  out.config_ack_send_failed_events = in.config_ack_send_failed_events;
  out.bind_verified_events = in.bind_verified_events;
  out.fallback_udp_open_failed_frames = in.fallback_udp_open_failed_frames;
  out.fallback_client_flag_frames = in.fallback_client_flag_frames;
  out.fallback_host_bind_timeout_frames = in.fallback_host_bind_timeout_frames;
  out.has_diag_origin_ns = in.has_diag_origin_ns;
  out.diag_origin_ns = in.diag_origin_ns;
  out.has_first_config_received_ns = in.has_first_config_received_ns;
  out.first_config_received_ns = in.first_config_received_ns;
  out.has_config_received_ns = in.has_config_received_ns;
  out.last_config_received_ns = in.last_config_received_ns;
  out.has_first_config_ack_generated_ns = in.has_first_config_ack_generated_ns;
  out.first_config_ack_generated_ns = in.first_config_ack_generated_ns;
  out.has_config_ack_ns = in.has_config_ack_ns;
  out.last_config_ack_ns = in.last_config_ack_ns;
  out.has_bind_verified_ns = in.has_bind_verified_ns;
  out.bind_verified_ns = in.bind_verified_ns;
  out.has_late_bind_ns = in.has_late_bind_ns;
  out.late_bind_ns = in.late_bind_ns;
  out.has_first_udp_sent_ns = in.has_first_udp_sent_ns;
  out.first_udp_sent_ns = in.first_udp_sent_ns;
  out.has_first_fallback_ns = in.has_first_fallback_ns;
  out.first_fallback_ns = in.first_fallback_ns;
  out.has_latest_fallback_ns = in.has_latest_fallback_ns;
  out.latest_fallback_ns = in.latest_fallback_ns;
  out.has_host_bind_timeout_ns = in.has_host_bind_timeout_ns;
  out.host_bind_timeout_ns = in.host_bind_timeout_ns;
  out.diag_video_stream_id = in.diag_video_stream_id;
  out.diag_key_epoch = in.diag_key_epoch;
  out.prev_stream.valid = in.prev_stream.valid;
  out.prev_stream.stream_id = in.prev_stream.stream_id;
  out.prev_stream.udp_sent_frames = in.prev_stream.udp_sent_frames;
  out.prev_stream.udp_bytes = in.prev_stream.udp_bytes;
  out.prev_stream.fallback_tcp_queued = in.prev_stream.fallback_tcp_queued;
  out.prev_stream.fallback_frame_too_large = in.prev_stream.fallback_frame_too_large;
  out.prev_stream.fallback_no_bind = in.prev_stream.fallback_no_bind;
  out.prev_stream.fallback_session_gate = in.prev_stream.fallback_session_gate;
  out.prev_stream.fallback_session_pending_tcp_bytes = in.prev_stream.fallback_session_pending_tcp_bytes;
  out.prev_stream.cfg_rx = in.prev_stream.cfg_rx;
  out.prev_stream.bind_ok = in.prev_stream.bind_ok;
  out.prev_stream.first_cfg_ms = in.prev_stream.first_cfg_ms;
  out.prev_stream.bind_ms = in.prev_stream.bind_ms;
  out.udp_audio_active = in.udp_audio_active;
  out.udp_audio_sent = in.udp_audio_sent;
  return out;
}
}  // namespace detail

[[nodiscard]] inline std::string format_lan_udp_diagnostics(
    const LanLinkMetrics& metrics, bool has_external_origin_ns = false,
    std::uint64_t external_origin_ns = 0) {
  const auto input = detail::convert_lan_metrics<DmLanLinkMetrics>(metrics);
  cabi_detail::OwnedBytesGuard output;
  if (!dm_lan_format_udp_diagnostics(&input, has_external_origin_ns, external_origin_ns,
                                     &output.buf)) {
    return {};
  }
  return output.to_string();
}

[[nodiscard]] inline std::string lan_udp_fallback_reason_name(LanUdpFallbackReason reason) {
  return cabi_detail::to_string(dm_lan_udp_fallback_reason_name(static_cast<std::uint8_t>(reason)));
}
[[nodiscard]] inline std::string lan_udp_state_name(LanUdpState state) {
  return cabi_detail::to_string(dm_lan_udp_state_name(static_cast<std::uint8_t>(state)));
}

class LanUdpVideoSender {
 public:
  using Handle = std::unique_ptr<DmLanUdpVideoSender, decltype(&dm_lan_udp_sender_free)>;

  LanUdpVideoSender(std::array<std::uint8_t, lan::kAeadKeySize> key,
                    std::uint32_t nonce, std::uint32_t initial_kbps = 24000U,
                    std::uint32_t max_kbps = 80000U, std::uint32_t min_kbps = 6000U) noexcept
      : handle_(dm_lan_udp_sender_new(key.data(), nonce, initial_kbps, max_kbps, min_kbps),
                dm_lan_udp_sender_free) {
    lan::secure_zero(key.data(), key.size());
  }
  explicit LanUdpVideoSender(Handle handle) noexcept : handle_(std::move(handle)) {}

  void stop() noexcept { dm_lan_udp_sender_stop(handle_.get()); }
  [[nodiscard]] std::uint16_t local_port() const noexcept {
    return dm_lan_udp_sender_local_port(handle_.get());
  }
  [[nodiscard]] protocol::LanVideoConfigMessage handle_video_config(
      const protocol::LanVideoConfigMessage& request, std::uint64_t now_ns) {
    const auto input = protocol::detail::to_c_lvc(request);
    DmLanVideoConfigMessage ack{};
    dm_lan_udp_sender_handle_video_config(handle_.get(), &input, now_ns, &ack);
    return protocol::detail::from_c_lvc(ack);
  }
  bool pump_bind_packets(std::uint64_t now_ns) {
    return dm_lan_udp_sender_pump_bind_packets(handle_.get(), now_ns);
  }
  [[nodiscard]] std::optional<protocol::LanVideoConfigMessage>
  take_pending_fallback_config() noexcept {
    DmLanVideoConfigMessage ack{};
    if (!dm_lan_udp_sender_take_pending_fallback_config(handle_.get(), &ack)) {
      return std::nullopt;
    }
    return protocol::detail::from_c_lvc(ack);
  }
  std::uint32_t on_transport_feedback(
      const protocol::LanTransportFeedbackMessage& feedback) noexcept {
    const auto input = protocol::detail::to_c_ltf(feedback);
    return dm_lan_udp_sender_on_transport_feedback(handle_.get(), &input);
  }
  void set_max_bitrate_kbps(std::uint32_t max_kbps) noexcept {
    dm_lan_udp_sender_set_max_bitrate_kbps(handle_.get(), max_kbps);
  }
  void set_stream_bitrate_limit_mbps(std::uint16_t max_mbps) noexcept {
    dm_lan_udp_sender_set_stream_bitrate_limit_mbps(handle_.get(), max_mbps);
  }
  [[nodiscard]] LanVideoSendOutcome try_send_session_frame(
      const protocol::HostSession& session, std::span<const std::uint8_t> bytes,
      std::uint64_t timestamp_us, bool is_keyframe, std::uint64_t now_ns) {
    return static_cast<LanVideoSendOutcome>(dm_lan_udp_sender_try_send_session_frame(
        handle_.get(), session.cabi_handle(), cabi_detail::to_slice(bytes),
        timestamp_us, is_keyframe, now_ns));
  }
  [[nodiscard]] LanVideoSendOutcome send_video_frame(
      std::span<const std::uint8_t> bytes, std::uint64_t timestamp_us,
      bool is_keyframe, bool is_recovery_idr, std::uint64_t now_ns) {
    return static_cast<LanVideoSendOutcome>(dm_lan_udp_sender_send_video_frame(
        handle_.get(), cabi_detail::to_slice(bytes), timestamp_us, is_keyframe, is_recovery_idr,
        now_ns));
  }
  [[nodiscard]] bool udp_audio_active() const noexcept {
    return dm_lan_udp_sender_udp_audio_active(handle_.get());
  }
  [[nodiscard]] bool send_audio_frame(const protocol::AudioFrame& frame,
                                      std::uint64_t timestamp_us, std::uint64_t now_ns) {
    const auto input = protocol::detail::to_c_audio(frame);
    return dm_lan_udp_sender_send_audio_frame(handle_.get(), &input, timestamp_us, now_ns);
  }
  [[nodiscard]] LanLinkMetrics metrics() const noexcept {
    DmLanLinkMetrics input{};
    if (!dm_lan_udp_sender_metrics(handle_.get(), &input)) {
      return {};
    }
    return detail::convert_lan_metrics<LanLinkMetrics>(input);
  }
  void record_config_ack_send_failed() noexcept {
    dm_lan_udp_sender_record_config_ack_send_failed(handle_.get());
  }
  void record_tcp_fallback_queued(bool queued) noexcept {
    dm_lan_udp_sender_record_tcp_fallback_queued(handle_.get(), queued);
  }

 private:
  Handle handle_;
};

struct AcceptedLanPeer {
  std::unique_ptr<TcpByteIo> tcp_io;
  std::unique_ptr<lan::EncryptedByteIo> encrypted_io;
  std::unique_ptr<LanUdpVideoSender> udp_video;
  lan::LanPeerIdentity peer;
  std::string peer_ip;
  std::uint32_t session_nonce{0};
  lan::LanHandshakeMode handshake_mode{lan::LanHandshakeMode::FirstPairPin};
};

struct LanHostServerConfig {
  std::uint16_t tcp_port{lan::kDefaultLanControlPort};
  std::uint16_t udp_video_port{lan::kDefaultLanVideoUdpPort};
  std::string host_name;
  protocol::ClientPlatform host_platform{protocol::ClientPlatform::Unknown};
  bool allow_loopback{false};
  std::string bind_ip;
  std::uint32_t pbkdf2_iterations{lan::kDefaultPinPbkdf2Iterations};
  std::uint32_t initial_bitrate_kbps{24000U};
  std::uint32_t max_bitrate_kbps{80000U};
  std::uint32_t min_bitrate_kbps{6000U};
};

class LanHostServer {
 public:
  LanHostServer(const LanIdentityStore& identity_store,
                const LanPairingSessionManager& pairing_manager, protocol::MonotonicClock& clock)
      : handle_(dm_lan_host_server_new(identity_store.handle_.get(),
                    pairing_manager.handle_.get(), protocol::detail::make_clock_vtable(clock)),
                dm_lan_host_server_free) {}

  [[nodiscard]] bool start(const LanHostServerConfig& config) {
    const DmLanHostServerConfig input{
        config.tcp_port, config.udp_video_port, cabi_detail::to_slice(config.host_name),
        static_cast<std::uint8_t>(config.host_platform), config.allow_loopback,
        cabi_detail::to_slice(config.bind_ip), config.pbkdf2_iterations,
        config.initial_bitrate_kbps, config.max_bitrate_kbps, config.min_bitrate_kbps};
    return dm_lan_host_server_start(handle_.get(), &input);
  }
  void stop() noexcept { dm_lan_host_server_stop(handle_.get()); }
  void set_host_name(std::string_view name) {
    dm_lan_host_server_set_host_name(handle_.get(), cabi_detail::to_slice(name));
  }
  void pump() { dm_lan_host_server_pump(handle_.get()); }
  [[nodiscard]] bool is_running() const noexcept {
    return dm_lan_host_server_is_running(handle_.get());
  }
  [[nodiscard]] std::uint16_t local_tcp_port() const noexcept {
    return dm_lan_host_server_local_tcp_port(handle_.get());
  }
  [[nodiscard]] std::vector<AcceptedLanPeer> take_accepted_peers() {
    std::vector<AcceptedLanPeer> out;
    dm_lan_host_server_take_accepted_peers(handle_.get(), &out,
        [](void* ctx, DmAcceptedLanPeer* source) {
          TcpByteIo::Handle tcp(source->tcp_io, dm_lan_tcp_free);
          LanUdpVideoSender::Handle udp(source->udp_video, dm_lan_udp_sender_free);
          auto& peers = *static_cast<std::vector<AcceptedLanPeer>*>(ctx);
          auto& peer = peers.emplace_back();
          peer.tcp_io = std::make_unique<TcpByteIo>(std::move(tcp));
          peer.udp_video = std::make_unique<LanUdpVideoSender>(std::move(udp));
          peer.peer = detail::lan_peer(source->peer);
          peer.peer_ip = cabi_detail::to_string(source->peer_ip);
          peer.session_nonce = source->session_nonce;
          peer.handshake_mode = static_cast<lan::LanHandshakeMode>(source->handshake_mode);

          std::array<std::uint8_t, lan::kAeadKeySize> tx_key;
          std::array<std::uint8_t, lan::kAeadKeySize> rx_key;
          std::ranges::copy(source->k_tcp_h2c, tx_key.begin());
          std::ranges::copy(source->k_tcp_c2h, rx_key.begin());
          peer.encrypted_io = std::make_unique<lan::EncryptedByteIo>(
              *peer.tcp_io, tx_key, rx_key, peer.session_nonce);
          lan::secure_zero(tx_key.data(), tx_key.size());
          lan::secure_zero(rx_key.data(), rx_key.size());
        });
    return out;
  }

 private:
  std::unique_ptr<DmLanHostServer, decltype(&dm_lan_host_server_free)> handle_;
};

}  // namespace deskmate::platform
