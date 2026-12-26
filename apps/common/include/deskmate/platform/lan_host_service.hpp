#pragma once

#include "deskmate/clock.hpp"
#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_policy.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/lan_video.hpp"
#include "deskmate/platform/lan_socket.hpp"
#include "deskmate/protocol.hpp"
#include "deskmate/session.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::platform {

inline constexpr std::uint64_t kDefaultPairingQrTtlNs = 180'000'000'000ULL;
inline constexpr std::uint64_t kLanUdpBindTimeoutNs = 600'000'000ULL;
inline constexpr std::uint64_t kLanHandshakeTimeoutNs = 10'000'000'000ULL;
inline constexpr std::size_t kMaxPendingLanHandshakes = 32;
inline constexpr std::size_t kLanUdpBindPacketSize = 24;
inline constexpr std::string_view kLanDiscoveryRequestPrefix =
    "DM_DISCOVER_REQ_V2";
inline constexpr std::string_view kLanDiscoveryResponsePrefix =
    "DM_DISCOVER_RESP_V2 ";

struct TrustedLanDevice {
  std::string fingerprint;
  std::array<std::uint8_t, deskmate::lan::kEd25519PublicKeySize>
      ed25519_public{};
  std::string device_name;
  deskmate::protocol::ClientPlatform platform{
      deskmate::protocol::ClientPlatform::Unknown};
  std::int64_t last_seen_epoch_s{0};

  friend bool operator==(const TrustedLanDevice&,
                         const TrustedLanDevice&) = default;
};

// Persists the host's long-term Ed25519 seed (32B, chmod 0600 on POSIX) and
// the list of paired trusted devices as JSON.
class LanIdentityStore {
 public:
  LanIdentityStore() = default;
  ~LanIdentityStore() noexcept;

  LanIdentityStore(const LanIdentityStore&) = delete;
  LanIdentityStore& operator=(const LanIdentityStore&) = delete;

  // Loads existing identity/trust JSON from `path`, or generates a new Ed25519
  // identity using OS CSPRNG and persists it.
  [[nodiscard]] bool load_or_create(const std::string& path);
  [[nodiscard]] bool save() const;

  [[nodiscard]] bool is_loaded() const noexcept;
  [[nodiscard]] std::string storage_path() const;
  [[nodiscard]] std::string last_error() const;

  [[nodiscard]] std::array<std::uint8_t, deskmate::lan::kEd25519SeedSize>
  host_seed() const;
  [[nodiscard]] std::array<std::uint8_t, deskmate::lan::kEd25519PublicKeySize>
  host_public_key() const;
  [[nodiscard]] std::string host_fingerprint() const;

  [[nodiscard]] bool is_trusted(
      std::span<const std::uint8_t, deskmate::lan::kEd25519PublicKeySize>
          ed25519_pub) const;
  [[nodiscard]] std::vector<TrustedLanDevice> trusted_devices() const;
  [[nodiscard]] std::size_t trusted_count() const;

  bool trust_device(const deskmate::lan::LanPeerIdentity& peer,
                    std::int64_t last_seen_epoch_s = 0);
  bool revoke_device(std::string_view fingerprint);
  bool clear_trusted_devices();

 private:
  bool save_locked() const;

  mutable std::mutex mutex_;
  std::string path_;
  bool loaded_{false};
  std::array<std::uint8_t, deskmate::lan::kEd25519SeedSize> host_seed_{};
  std::array<std::uint8_t, deskmate::lan::kEd25519PublicKeySize>
      host_public_{};
  std::string host_fingerprint_;
  std::vector<TrustedLanDevice> trusted_devices_;
  mutable std::string last_error_;
};

// Manages 6-digit one-time PIN (with 5-attempt lockout) and 128-bit one-time
// QR token (180s TTL, immediately invalidated after successful pairing).
class LanPairingSessionManager {
 public:
  explicit LanPairingSessionManager(
      deskmate::protocol::MonotonicClock& clock,
      std::uint64_t qr_ttl_ns = kDefaultPairingQrTtlNs,
      std::uint32_t max_pin_failures = deskmate::lan::kPinMaxConsecutiveFailures,
      std::uint64_t pin_cooldown_ns = deskmate::lan::kPinCooldownNs);
  ~LanPairingSessionManager() noexcept;

  LanPairingSessionManager(const LanPairingSessionManager&) = delete;
  LanPairingSessionManager& operator=(const LanPairingSessionManager&) = delete;

  // Generates a fresh 6-digit PIN and a fresh 128-bit one-time QR token.
  [[nodiscard]] bool refresh_pairing();

  [[nodiscard]] std::string current_pin() const;
  [[nodiscard]] bool current_pin_if_valid(
      std::string& out_pin, std::uint64_t& out_generation) const;
  [[nodiscard]] std::uint64_t pairing_generation() const noexcept;
  [[nodiscard]] std::array<std::uint8_t, 16> current_qr_token() const;
  [[nodiscard]] std::string current_qr_token_hex() const;

  [[nodiscard]] bool is_pin_valid() const noexcept;
  [[nodiscard]] bool is_pin_locked_out() const noexcept;
  [[nodiscard]] std::uint64_t pin_cooldown_remaining_ns() const noexcept;

  [[nodiscard]] bool is_qr_token_valid() const noexcept;
  [[nodiscard]] std::uint64_t qr_remaining_seconds() const noexcept;
  [[nodiscard]] bool try_acquire_qr_token(
      std::array<std::uint8_t, 16>& out_token) noexcept;
  [[nodiscard]] bool try_acquire_qr_token(
      std::array<std::uint8_t, 16>& out_token,
      std::uint64_t& out_generation) noexcept;
  void release_qr_token() noexcept;
  void release_qr_token(std::uint64_t generation) noexcept;
  void consume_qr_token() noexcept;
  void consume_qr_token(std::uint64_t generation) noexcept;

  [[nodiscard]] deskmate::lan::PinAttemptGuard& pin_guard() noexcept {
    return pin_guard_;
  }
  [[nodiscard]] const deskmate::lan::PinAttemptGuard& pin_guard()
      const noexcept {
    return pin_guard_;
  }

  [[nodiscard]] std::string build_pairing_qr_uri(
      std::string_view local_ip, std::uint16_t tcp_port,
      std::string_view host_name, std::string_view host_fingerprint,
      bool allow_loopback = false) const;

 private:
  mutable std::mutex mutex_;
  deskmate::protocol::MonotonicClock& clock_;
  std::uint64_t qr_ttl_ns_;
  deskmate::lan::PinAttemptGuard pin_guard_;
  std::string pin_;
  std::array<std::uint8_t, 16> qr_token_{};
  std::uint64_t qr_created_ns_{0};
  std::uint64_t pairing_generation_{0};
  bool qr_valid_{false};
  bool qr_in_flight_{false};
};

// UDP 19822 LAN discovery fallback responder.
// Responds to `DM_DISCOVER_REQ_V2` from validated private LAN addresses with
// unicast `DM_DISCOVER_RESP_V2 {"v":2,"id":...,"os":...,"name":...,"fp":...,"port":...}`.
class LanDiscoveryResponder {
 public:
  LanDiscoveryResponder() = default;
  ~LanDiscoveryResponder() noexcept;

  LanDiscoveryResponder(const LanDiscoveryResponder&) = delete;
  LanDiscoveryResponder& operator=(const LanDiscoveryResponder&) = delete;

  [[nodiscard]] bool start(
      std::uint16_t udp_port = deskmate::lan::kDefaultLanDiscoveryUdpPort,
      std::string host_name = {}, std::string fingerprint = {},
      std::string os_tag = {},
      std::uint16_t tcp_port = deskmate::lan::kDefaultLanControlPort,
      bool allow_loopback = false, std::string_view bind_ip = {});
  void stop() noexcept;

  void update_advertisement(std::string host_name, std::string fingerprint,
                            std::uint16_t tcp_port);
  void set_usb_ips(std::vector<std::string> usb_ips);

  // Processes all pending discovery requests without blocking.
  // Returns the number of unicast responses sent.
  std::size_t pump();

  [[nodiscard]] bool is_running() const noexcept;
  [[nodiscard]] std::uint16_t local_port() const noexcept;

 private:
  std::string build_response_payload() const;

  mutable std::mutex mutex_;
  UdpSocket udp_;
  std::string host_name_;
  std::string fingerprint_;
  std::string os_tag_;
  std::uint16_t tcp_port_{deskmate::lan::kDefaultLanControlPort};
  bool allow_loopback_{false};
  std::vector<std::string> usb_ips_;
};

// Builds a 24-byte authenticated UDP binding packet:
// [4B "DMBD"][4B session_nonce LE][16B HMAC-SHA256(k_udp_video, "DMBD"||nonce)[0..15]]
[[nodiscard]] std::array<std::uint8_t, kLanUdpBindPacketSize>
build_udp_bind_packet(
    std::span<const std::uint8_t, deskmate::lan::kAeadKeySize> udp_video_key,
    std::uint32_t session_nonce) noexcept;

[[nodiscard]] bool verify_udp_bind_packet(
    std::span<const std::uint8_t, deskmate::lan::kAeadKeySize> udp_video_key,
    std::uint32_t session_nonce,
    std::span<const std::uint8_t> datagram) noexcept;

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

[[nodiscard]] const char* lan_udp_fallback_reason_name(
    LanUdpFallbackReason reason) noexcept;
[[nodiscard]] const char* lan_udp_bind_timeout_path_name(
    LanUdpBindTimeoutPath path) noexcept;
[[nodiscard]] const char* lan_udp_state_name(LanUdpState state) noexcept;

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

// Formats observation-only UDP lifecycle & fallback diagnostics for Host logs
// and diagnostic summaries. Never includes keys, nonces, or sensitive data.
// When `has_external_origin_ns` is true, all relative timestamps use the
// caller-supplied steady_clock connection origin instead of `diag_origin_ns`.
[[nodiscard]] std::string format_lan_udp_diagnostics(
    const LanLinkMetrics& metrics, bool has_external_origin_ns = false,
    std::uint64_t external_origin_ns = 0);

// Pure accounting state for a single fragmented UDP video frame send loop.
struct LanUdpFrameSendAccounting {
  std::uint64_t sent_bytes{0};
  std::uint64_t sent_data_bytes{0};
  std::uint64_t sent_fec_bytes{0};
  std::uint64_t sent_datagrams{0};
  std::uint64_t partial_bytes{0};
  std::size_t failed_shard_index{0};
  bool failed{false};
  bool has_failed_is_parity{false};
  bool failed_is_parity{false};
};

// Returns whether a DV shard datagram carries the FEC parity flag in its
// header. Returns std::nullopt for non-DV / truncated synthetic buffers so
// callers can fall back to `shard_index >= data_shards`.
[[nodiscard]] constexpr std::optional<bool> lan_udp_datagram_is_parity(
    std::span<const std::uint8_t> datagram) noexcept {
  if (datagram.size() > 3U && datagram[0] == 'D' && datagram[1] == 'V') {
    return (datagram[3] & deskmate::lan::kLanVideoShardFlagFecParity) != 0;
  }
  return std::nullopt;
}

// Records one shard send result into `acc`. Returns true when the full shard
// succeeded so the caller can continue, or false on send error / short write.
[[nodiscard]] bool record_lan_udp_shard_result(
    LanUdpFrameSendAccounting& acc, std::size_t shard_index,
    std::size_t data_shards, std::size_t datagram_size,
    deskmate::protocol::IoResult result) noexcept;

// Overload that inspects the datagram's DV header `kLanVideoShardFlagFecParity`
// bit so interleaved multi-block v2 parity shards are accounted accurately.
// Falls back to `shard_index >= data_shards` for synthetic non-DV buffers.
[[nodiscard]] bool record_lan_udp_shard_result(
    LanUdpFrameSendAccounting& acc, std::size_t shard_index,
    std::size_t data_shards, std::span<const std::uint8_t> datagram,
    deskmate::protocol::IoResult result) noexcept;

// Commits `acc` into `metrics` and returns UdpSent on full-frame success or
// FallbackToTcp when a shard failed/short-wrote.
[[nodiscard]] LanVideoSendOutcome finalize_lan_udp_frame_send_accounting(
    LanLinkMetrics& metrics, const LanUdpFrameSendAccounting& acc,
    std::size_t data_shards) noexcept;

inline constexpr std::uint32_t kLanPacingMaxIntervalUs = 250U;

using LanPacingTimePoint = std::chrono::steady_clock::time_point;

struct LanUdpPacingPlan {
  bool enabled{false};
  std::uint32_t interval_us{0};
};

[[nodiscard]] LanUdpPacingPlan compute_lan_udp_pacing_plan(
    std::size_t total_shards, std::uint32_t pacing_interval_us) noexcept;

[[nodiscard]] LanPacingTimePoint compute_lan_udp_shard_deadline(
    LanPacingTimePoint anchor, std::size_t shard_index,
    const LanUdpPacingPlan& plan) noexcept;

// Sends a frame's prepared UDP datagrams using absolute per-frame steady-clock
// deadlines when pacing is enabled, or a direct fast path otherwise.
template <typename SendFn, typename NowFn, typename SleepUntilFn>
[[nodiscard]] LanUdpFrameSendAccounting send_lan_udp_paced_shards(
    std::span<const std::vector<std::uint8_t>> datagrams,
    std::size_t data_shards, std::uint32_t pacing_interval_us,
    SendFn&& send_shard, NowFn&& now, SleepUntilFn&& sleep_until) {
  LanUdpFrameSendAccounting acc{};
  if (datagrams.empty()) {
    return acc;
  }
  const LanUdpPacingPlan plan =
      compute_lan_udp_pacing_plan(datagrams.size(), pacing_interval_us);
  if (!plan.enabled) {
    for (std::size_t i = 0; i < datagrams.size(); ++i) {
      const auto dgram = std::span<const std::uint8_t>(datagrams[i]);
      const auto res = send_shard(i, dgram);
      if (!record_lan_udp_shard_result(acc, i, data_shards, dgram, res)) {
        break;
      }
    }
    return acc;
  }

  const LanPacingTimePoint anchor = now();
  for (std::size_t i = 0; i < datagrams.size(); ++i) {
    if (i > 0U) {
      const LanPacingTimePoint deadline =
          compute_lan_udp_shard_deadline(anchor, i, plan);
      if (now() < deadline) {
        sleep_until(deadline);
      }
    }
    const auto dgram = std::span<const std::uint8_t>(datagrams[i]);
    const auto res = send_shard(i, dgram);
    if (!record_lan_udp_shard_result(acc, i, data_shards, dgram, res)) {
      break;
    }
  }
  return acc;
}

// Sends a frame's prepared UDP datagrams in micro-bursts of `burst_size`
// shards, sleeping only between bursts within `kLanPacingMaxSpreadUs`.
// This avoids piling up OS timer wake latency on 120Hz streams while still
// smoothing large IDR frames.
template <typename SendFn, typename NowFn, typename SleepUntilFn>
[[nodiscard]] LanUdpFrameSendAccounting send_lan_udp_burst_paced_shards(
    std::span<const std::vector<std::uint8_t>> datagrams,
    std::size_t data_shards, std::uint32_t pacing_interval_us,
    std::size_t burst_size, SendFn&& send_shard, NowFn&& now,
    SleepUntilFn&& sleep_until) {
  LanUdpFrameSendAccounting acc{};
  if (datagrams.empty()) {
    return acc;
  }
  const LanUdpPacingPlan plan =
      compute_lan_udp_pacing_plan(datagrams.size(), pacing_interval_us);
  const std::size_t effective_burst =
      burst_size == 0U ? deskmate::lan::kLanPacingBurstSize : burst_size;
  if (!plan.enabled) {
    for (std::size_t i = 0; i < datagrams.size(); ++i) {
      const auto dgram = std::span<const std::uint8_t>(datagrams[i]);
      const auto res = send_shard(i, dgram);
      if (!record_lan_udp_shard_result(acc, i, data_shards, dgram, res)) {
        break;
      }
    }
    return acc;
  }

  const LanPacingTimePoint anchor = now();
  for (std::size_t i = 0; i < datagrams.size(); ++i) {
    if (i > 0U && (i % effective_burst) == 0U) {
      const LanPacingTimePoint deadline =
          compute_lan_udp_shard_deadline(anchor, i, plan);
      if (now() < deadline) {
        sleep_until(deadline);
      }
    }
    const auto dgram = std::span<const std::uint8_t>(datagrams[i]);
    const auto res = send_shard(i, dgram);
    if (!record_lan_udp_shard_result(acc, i, data_shards, dgram, res)) {
      break;
    }
  }
  return acc;
}

// Per-session UDP/RS-FEC video sender with DMBD bind authentication, >240KB
// automatic TCP fallback, and 0x1C LanTransportFeedback AIMD bitrate control.
class LanUdpVideoSender {
 public:
  LanUdpVideoSender(
      std::array<std::uint8_t, deskmate::lan::kAeadKeySize> udp_video_key,
      std::uint32_t session_nonce, std::uint32_t initial_bitrate_kbps = 24000U,
      std::uint32_t max_bitrate_kbps = 80000U,
      std::uint32_t min_bitrate_kbps = 6000U) noexcept;
  ~LanUdpVideoSender() noexcept;

  LanUdpVideoSender(const LanUdpVideoSender&) = delete;
  LanUdpVideoSender& operator=(const LanUdpVideoSender&) = delete;

  [[nodiscard]] bool start(
      std::uint16_t preferred_udp_port =
          deskmate::lan::kDefaultLanVideoUdpPort,
      bool allow_loopback = false, std::string_view bind_ip = {});
  void stop() noexcept;

  [[nodiscard]] bool is_open() const noexcept;
  [[nodiscard]] std::uint16_t local_port() const noexcept;

  // Constrains DMBD bind packets to the authenticated TCP peer IP.
  void set_expected_peer_ip(std::string peer_ip);
  // Clears any existing UDP binding so a subsequent authenticated DMBD can
  // bind a new endpoint (e.g. after explicit renegotiation).
  void reset_binding() noexcept;

  // Handles an incoming 0x1B LanVideoConfig message from the client and
  // returns the Ack message to send back over encrypted TCP.
  [[nodiscard]] deskmate::protocol::LanVideoConfigMessage handle_video_config(
      const deskmate::protocol::LanVideoConfigMessage& request,
      std::uint64_t now_ns);

  // Drains incoming DMBD bind packets on the UDP socket. Returns true if a
  // newly authenticated peer UDP endpoint was bound.
  bool pump_bind_packets(std::uint64_t now_ns);

  // Processes 0x1C LanTransportFeedback and returns the updated ABR target
  // bitrate in kbps.
  std::uint32_t on_transport_feedback(
      const deskmate::protocol::LanTransportFeedbackMessage& feedback) noexcept;

  void set_max_bitrate_kbps(std::uint32_t max_bitrate_kbps) noexcept;
  // A client limit of zero restores the configured LAN ceiling.
  void set_stream_bitrate_limit_mbps(std::uint16_t max_mbps) noexcept;

  // Both hosts must let HostSession schedule requested IDRs (and gate deltas).
  // The UDP recovery flag alone cannot carry the matching recovery ID.
  [[nodiscard]] LanVideoSendOutcome try_send_session_frame(
      const deskmate::protocol::HostSession& session,
      std::span<const std::uint8_t> annex_b_frame, std::uint64_t timestamp_us,
      bool is_keyframe, std::uint64_t now_ns);

  // Sends an Annex-B video frame via UDP/RS-FEC if bound and within UDP block
  // limits; otherwise returns `FallbackToTcp` so the caller sends via
  // `HostSession::send_video_frame(...)`.
  [[nodiscard]] LanVideoSendOutcome send_video_frame(
      std::span<const std::uint8_t> annex_b_frame, std::uint64_t timestamp_us,
      bool is_keyframe, bool is_recovery_idr, std::uint64_t now_ns);

  // Independent UDP audio channel ('D','A' wire format with 1-frame forward
  // redundancy). Active only when both peers negotiated
  // kLanVideoConfigFlagUdpAudio and the UDP socket is bound and healthy.
  [[nodiscard]] bool udp_audio_active() const noexcept;
  [[nodiscard]] bool send_audio_frame(
      const deskmate::protocol::AudioFrame& frame, std::uint64_t timestamp_us,
      std::uint64_t now_ns);

  [[nodiscard]] bool is_udp_bound() const noexcept;
  [[nodiscard]] bool is_fallback_tcp() const noexcept;
  [[nodiscard]] LanLinkMetrics metrics() const noexcept;
  void reset_stream_metrics() noexcept;
  // Records when enqueueing a 0x1B LanVideoConfig ACK failed (e.g. session
  // transitioned out of Streaming in the same pump batch).
  void record_config_ack_send_failed() noexcept;
  // Records the outcome of attempting to enqueue a TCP fallback frame into
  // HostSession::send_video_frame (VideoSendStatus::Sent means Queued only).
  void record_tcp_fallback_queued(bool queued) noexcept;
  // Compatibility wrapper forwarding to record_tcp_fallback_queued().
  void record_tcp_fallback_sent(bool sent) noexcept;

 private:
  mutable std::mutex mutex_;
  std::condition_variable send_done_cv_;
  std::size_t in_flight_sends_{0};
  bool stopping_{false};
  std::atomic<bool> stopping_flag_{false};
  std::array<std::uint8_t, deskmate::lan::kAeadKeySize> udp_key_{};
  std::uint32_t session_nonce_{0};
  UdpSocket udp_;
  bool allow_loopback_{false};
  std::string expected_peer_ip_;

  deskmate::lan::LanVideoFragmenter fragmenter_;
  deskmate::lan::LanAbrController abr_;
  const std::uint32_t configured_max_bitrate_kbps_;
  void reset_stream_metrics_locked(bool stream_changed) noexcept;
  void anchor_diag_origin_locked(std::uint64_t now_ns) noexcept;
  void record_fallback_locked(LanUdpFallbackReason reason,
                              std::uint64_t now_ns) noexcept;
  void refresh_udp_state_locked() noexcept;
  void check_bind_timeout_locked(std::uint64_t now_ns,
                                 LanUdpBindTimeoutPath path) noexcept;

  deskmate::protocol::LanFecMode fec_mode_{
      deskmate::protocol::LanFecMode::Auto};
  std::uint32_t video_stream_id_{1};
  std::uint8_t key_epoch_{0};
  std::uint32_t frame_seq_{0};

  bool fallback_tcp_{false};
  bool udp_bound_{false};
  bool udp_audio_negotiated_{false};
  bool local_udp_open_failed_{false};
  bool host_bind_timeout_latched_{false};
  bool late_bind_recorded_{false};
  LanUdpFallbackReason current_fallback_reason_{LanUdpFallbackReason::None};
  std::string bound_peer_ip_;
  std::uint16_t bound_peer_port_{0};
  std::optional<std::uint64_t> config_ack_ns_;

  std::uint32_t audio_seq_{0};
  bool has_prev_audio_{false};
  std::uint8_t prev_audio_key_epoch_{0};
  std::uint32_t prev_audio_seq_{0};
  std::uint64_t prev_audio_ts_us_{0};
  std::uint64_t prev_audio_sent_ns_{0};
  deskmate::protocol::AudioFrame prev_audio_frame_{};

  LanLinkMetrics metrics_{};
};

struct AcceptedLanPeer {
  std::unique_ptr<TcpByteIo> tcp_io;
  std::unique_ptr<deskmate::lan::EncryptedByteIo> encrypted_io;
  std::unique_ptr<LanUdpVideoSender> udp_video;
  deskmate::lan::LanPeerIdentity peer;
  std::string peer_ip;
  std::uint32_t session_nonce{0};
  deskmate::lan::LanHandshakeMode handshake_mode{
      deskmate::lan::LanHandshakeMode::FirstPairPin};
};

struct LanHostServerConfig {
  std::uint16_t tcp_port{deskmate::lan::kDefaultLanControlPort};
  std::uint16_t udp_video_port{deskmate::lan::kDefaultLanVideoUdpPort};
  std::string host_name;
  deskmate::protocol::ClientPlatform host_platform{
      deskmate::protocol::ClientPlatform::Unknown};
  bool allow_loopback{false};
  std::string bind_ip;
  std::uint32_t pbkdf2_iterations{deskmate::lan::kDefaultPinPbkdf2Iterations};
  std::uint32_t initial_bitrate_kbps{24000U};
  std::uint32_t max_bitrate_kbps{80000U};
  std::uint32_t min_bitrate_kbps{6000U};
};

// Single-port TCP LAN host server that automatically routes incoming
// connections between FirstPairPin (0x01/1), FirstPairQr (0x01/2), and
// TrustedReconnect (0x03), persists newly paired peers, and produces
// `AcceptedLanPeer` objects ready for `HostSession`.
class LanHostServer {
 public:
  LanHostServer(LanIdentityStore& identity_store,
                LanPairingSessionManager& pairing_manager,
                deskmate::protocol::MonotonicClock& clock);
  ~LanHostServer() noexcept;

  LanHostServer(const LanHostServer&) = delete;
  LanHostServer& operator=(const LanHostServer&) = delete;

  [[nodiscard]] bool start(const LanHostServerConfig& config);
  void stop() noexcept;

  void set_host_name(std::string host_name);

  // Accepts new LAN TCP connections and advances all in-flight handshakes.
  void pump();

  [[nodiscard]] bool is_running() const noexcept {
    return listener_.is_open();
  }
  [[nodiscard]] std::uint16_t local_tcp_port() const noexcept {
    return listener_.local_port();
  }
  [[nodiscard]] std::size_t pending_handshake_count() const noexcept;

  [[nodiscard]] std::vector<AcceptedLanPeer> take_accepted_peers();

 private:
  class PrefixedByteIo;
  struct PendingConnection;

  void pump_pending(PendingConnection& conn, std::uint64_t now_ns);
  bool try_initialize_handshake(PendingConnection& conn);

  LanIdentityStore& identity_store_;
  LanPairingSessionManager& pairing_manager_;
  deskmate::protocol::MonotonicClock& clock_;

  LanHostServerConfig config_{};
  TcpListener listener_;
  std::vector<std::unique_ptr<PendingConnection>> pending_;
  std::vector<AcceptedLanPeer> accepted_;
};

}  // namespace deskmate::platform
