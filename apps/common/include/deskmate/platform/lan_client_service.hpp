#pragma once

#include "deskmate/lan_crypto.hpp"
#include "deskmate/lan_policy.hpp"
#include "deskmate/lan_transport.hpp"
#include "deskmate/lan_video.hpp"
#include "deskmate/platform/lan_host_service.hpp"
#include "deskmate/platform/lan_socket.hpp"
#include "deskmate/protocol.hpp"
#include "deskmate/session.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace deskmate::platform {

inline constexpr std::uint64_t kLanFeedbackIntervalUs = 250'000ULL;
inline constexpr std::uint64_t kLanUdpBindRetryDelayUs = 300'000ULL;
inline constexpr std::uint8_t kLanUdpBindMaxRetries = 3U;
inline constexpr std::uint8_t kLanUdpRenegotiateMaxAttempts = 2U;
inline constexpr std::uint64_t kLanUdpRenegotiateBaseDelayUs = 600'000ULL;
inline constexpr std::uint8_t kLanVideoConfigMaxRetries = 6U;
inline constexpr std::uint64_t kLanVideoConfigRetryBaseDelayUs = 250'000ULL;
inline constexpr std::uint64_t kLanVideoConfigRetryMaxDelayUs = 1'000'000ULL;

// Computes bounded exponential backoff for 0x1B LanVideoConfig ACK retries:
// retry 1 -> 250 ms, retry 2 -> 500 ms, retry >= 3 -> 1000 ms (capped).
[[nodiscard]] constexpr std::uint64_t lan_video_config_retry_delay_us(
    std::uint8_t retry_index) noexcept {
  if (retry_index <= 1U) {
    return kLanVideoConfigRetryBaseDelayUs;
  }
  if (retry_index == 2U) {
    return kLanVideoConfigRetryBaseDelayUs * 2ULL;
  }
  return kLanVideoConfigRetryMaxDelayUs;
}
inline constexpr int kDefaultLanConnectTimeoutMs = 3000;
inline constexpr int kTailscaleConnectTimeoutMs = 6000;

struct ResolvedLanConnectParams {
  int connect_timeout_ms{kDefaultLanConnectTimeoutMs};
  std::uint16_t max_shard_payload{
      static_cast<std::uint16_t>(deskmate::lan::kDefaultLanShardPayload)};
};

// Adapts default TCP connect timeout and UDP shard payload for CGNAT/Tailscale
// (100.64.0.0/10) while keeping RFC 1918 / link-local defaults untouched and
// respecting explicit caller overrides.
[[nodiscard]] ResolvedLanConnectParams resolve_lan_connect_params(
    std::string_view target_ip, int requested_timeout_ms,
    std::uint16_t requested_max_shard_payload) noexcept;

struct DiscoveredLanHost {
  std::string ip;
  std::uint16_t tcp_port{deskmate::lan::kDefaultLanControlPort};
  std::string host_name;
  std::string os_tag;
  std::string fingerprint;
  std::int64_t last_seen_ms{0};
  bool is_usb_ip{false};
  std::vector<std::string> advertised_usb_ips{};

  friend bool operator==(const DiscoveredLanHost&,
                         const DiscoveredLanHost&) = default;
};

// Computes the directed IPv4 subnet broadcast address for `ipv4` using `mask`
// (dotted-quad; falls back to /24 when empty or invalid). Returns empty string
// if `ipv4` is invalid or represents a /32 host route.
[[nodiscard]] std::string compute_subnet_broadcast_ipv4(
    std::string_view ipv4, std::string_view mask = {}) noexcept;

// Active UDP 19822 LAN discovery client.
// Broadcasts `DM_DISCOVER_REQ_V2` to 255.255.255.255 and every active local
// subnet broadcast address (including USB tethering interfaces), receives
// unicast `DM_DISCOVER_RESP_V2 {...}` replies, enforces `validate_lan_address`
// on every source IP, tags `is_usb_ip`, and deduplicates hosts.
class LanDiscoveryClient {
 public:
  LanDiscoveryClient() = default;

  [[nodiscard]] std::vector<DiscoveredLanHost> discover(
      std::uint32_t timeout_ms = 800,
      std::uint16_t discovery_udp_port =
          deskmate::lan::kDefaultLanDiscoveryUdpPort,
      bool allow_loopback = false,
      std::string_view explicit_target_ip = {},
      const std::vector<LocalLanInterface>& extra_local_ifaces = {}) const;

  [[nodiscard]] static std::optional<DiscoveredLanHost>
  parse_discovery_response(std::string_view payload, std::string_view source_ip,
                           bool allow_loopback = false);

  static void merge_discovered_host(std::vector<DiscoveredLanHost>& hosts,
                                    DiscoveredLanHost candidate);
};

enum class LanClientError : std::uint8_t {
  None = 0,
  InvalidAddress = 1,
  PublicAddressForbidden = 2,
  InvalidPort = 3,
  InvalidPairingUri = 4,
  ConnectFailed = 5,
  HandshakeTimeout = 6,
  HandshakeFailed = 7,
  PairingRequired = 8,
  FingerprintMismatch = 9,
  PinLockedOut = 10,
  IdentityStoreError = 11,
  IoError = 12,
  Cancelled = 13,
};

[[nodiscard]] std::string_view lan_client_error_name(
    LanClientError error) noexcept;

struct LanConnectRequest {
  std::string host_ip;
  std::uint16_t tcp_port{deskmate::lan::kDefaultLanControlPort};
  std::string pin;
  std::string qr_uri;
  std::string expected_fingerprint;
  std::string device_name;
  deskmate::protocol::ClientPlatform client_platform{
      deskmate::protocol::ClientPlatform::Unknown};
  deskmate::protocol::LanFecMode fec_mode{
      deskmate::protocol::LanFecMode::Auto};
  std::uint16_t max_shard_payload{
      static_cast<std::uint16_t>(deskmate::lan::kDefaultLanShardPayload)};
  bool allow_loopback{false};
  int connect_timeout_ms{3000};
  int handshake_timeout_ms{10000};
  std::uint32_t pbkdf2_iterations{deskmate::lan::kDefaultPinPbkdf2Iterations};
};

struct LanClientStats {
  bool connected{false};
  bool is_usb_ip{false};
  bool udp_active{false};
  bool fallback_tcp{false};
  std::string transport_label{"LAN TCP"};
  std::string host_ip;
  std::uint16_t tcp_port{0};
  std::uint16_t host_udp_port{0};
  std::uint16_t local_udp_port{0};
  std::string host_name;
  std::string host_fingerprint;
  std::uint32_t rtt_us{0};
  std::uint32_t jitter_us{0};
  std::uint32_t loss_ppm{0};
  std::uint64_t udp_frames_completed{0};
  std::uint64_t fec_recovered_frames{0};
  std::uint64_t unrecoverable_frames{0};
  std::uint64_t tcp_fallback_frames{0};
  std::uint64_t udp_bytes_received{0};
  std::uint64_t udp_data_bytes_received{0};
  std::uint64_t udp_fec_bytes_received{0};
  std::uint64_t udp_datagrams_received{0};
  std::uint64_t udp_datagrams_accepted{0};
  std::uint64_t tcp_video_frames{0};
  std::uint64_t tcp_total_bytes_received{0};
  std::uint64_t tcp_total_bytes_sent{0};
  std::uint32_t rx_bitrate_kbps{0};
  std::uint32_t udp_renegotiate_attempts{0};
  std::uint32_t udp_renegotiate_successes{0};
  bool udp_fallback_recoverable{false};
  std::uint32_t desired_video_stream_id{0};
  std::uint32_t acked_video_stream_id{0};
  std::uint8_t video_config_retries{0};
  bool video_config_acked{false};
  bool udp_audio_active{false};
  std::uint64_t udp_audio_received{0};
  std::uint64_t udp_audio_recovered{0};
  LanClientError last_error{LanClientError::None};
  std::string last_error_detail;
};

struct LanMediaPumpOutput {
  std::vector<deskmate::lan::LanReassembledFrame> udp_frames;
  bool should_request_idr{false};
  bool feedback_sent{false};
};

// Cross-platform LAN client session shared by HarmonyOS NDK and Android NDK.
// Enforces private-LAN-only connections, handles QR / 6-digit PIN / 1-RTT
// trusted reconnect, exposes EncryptedByteIo for DeviceSession, negotiates
// 0x1B LanVideoConfig + DMBD UDP bind + RS-FEC reassembly + 250ms 0x1C ABR
// feedback, and transparently falls back to encrypted TCP when UDP is blocked.
class LanClientSession {
 public:
  explicit LanClientSession(LanIdentityStore& identity_store);
  ~LanClientSession() noexcept;

  LanClientSession(const LanClientSession&) = delete;
  LanClientSession& operator=(const LanClientSession&) = delete;

  [[nodiscard]] LanClientError connect(
      const LanConnectRequest& req,
      const std::atomic<bool>* cancel_flag = nullptr);
  // Thread-safe non-destructive interrupt: sets interrupted_ and wakes blocked
  // socket I/O via shutdown(SHUT_RDWR / SD_BOTH) without destroying members.
  void interrupt() noexcept;
  void disconnect() noexcept;

  [[nodiscard]] bool is_connected() const noexcept;
  [[nodiscard]] bool is_usb_ip() const noexcept { return is_usb_ip_; }
  [[nodiscard]] NativeSocketHandle tcp_native_handle() const noexcept;
  [[nodiscard]] NativeSocketHandle udp_native_handle() const noexcept;
  // On the session thread, replace a one-time PIN/QR with the authenticated
  // endpoint. The next connect still checks the freshly loaded trust store.
  [[nodiscard]] bool prepare_trusted_reconnect(LanConnectRequest& req) const;
  [[nodiscard]] deskmate::protocol::ByteIo* byte_io() noexcept;
  [[nodiscard]] std::uint32_t session_nonce() const noexcept;
  [[nodiscard]] deskmate::lan::LanPeerIdentity peer_identity() const;
  [[nodiscard]] std::uint64_t tcp_rx_bytes() const noexcept;
  [[nodiscard]] std::uint64_t tcp_tx_bytes() const noexcept;
  [[nodiscard]] deskmate::protocol::IoStatus flush_tx();

  // Sends 0x1B LanVideoConfig over encrypted TCP once DeviceSession is active.
  [[nodiscard]] bool send_video_config(
      deskmate::protocol::DeviceSession& session,
      std::uint32_t video_stream_id, std::uint8_t key_epoch = 0);

  // Ensures the host has acknowledged 0x1B LanVideoConfig for
  // (video_stream_id, key_epoch) using bounded exponential backoff
  // (250 ms -> 500 ms -> 1000 ms cap, up to kLanVideoConfigMaxRetries retries).
  // Does not consume retry budget when session is not Streaming or stream_id==0.
  // Returns true when a 0x1B request was successfully queued on this call.
  [[nodiscard]] bool ensure_video_config(
      deskmate::protocol::DeviceSession& session,
      std::uint32_t video_stream_id, std::uint8_t key_epoch,
      std::uint64_t now_us);

  // Handles an incoming 0x1B LanVideoConfig Ack from the host.
  void handle_video_config_ack(
      const deskmate::protocol::LanVideoConfigMessage& ack,
      std::uint64_t now_us);

  // Drives incoming 0x1B acks, UDP bind retry, UDP/RS-FEC shard reception,
  // stale frame expiration (triggering IDR when needed), and 250ms 0x1C
  // LanTransportFeedback reporting.
  [[nodiscard]] LanMediaPumpOutput pump_media(
      deskmate::protocol::DeviceSession& session, std::uint64_t now_us,
      std::uint64_t target_frame_interval_us = 16'667ULL,
      std::uint32_t rtt_us = 0);

  // Starts a dedicated high-priority UDP receive thread that poll()s udp_fd
  // continuously, drains incoming datagrams immediately out of the kernel
  // buffer, runs ChaCha20 decryption + RS-FEC reassembly, and invokes
  // on_frame (if set) in steady state or queues completed frames for
  // pump_media() during recovery gating.
  // Safe to call after connect(); automatically joined by stop_udp_rx_thread()
  // and disconnect().
  void start_udp_rx_thread(
      std::function<void(deskmate::lan::LanReassembledFrame)> on_frame = {},
      std::function<void()> on_wake = {});
  void stop_udp_rx_thread() noexcept;
  [[nodiscard]] bool udp_rx_thread_running() const noexcept {
    return udp_rx_running_.load(std::memory_order_acquire);
  }

  void note_tcp_fallback_frame() noexcept;

  // Independent UDP audio channel ('D','A' wire format).
  void set_udp_audio_callback(
      std::function<void(const deskmate::protocol::ReceivedAudioFrame&)> cb);
  [[nodiscard]] std::vector<deskmate::protocol::ReceivedAudioFrame>
  take_udp_audio_frames();
  [[nodiscard]] bool udp_audio_active() const noexcept;

  [[nodiscard]] LanClientStats stats() const;

 private:
  void send_udp_bind_burst();
  void dispatch_udp_audio_frames(
      std::vector<deskmate::protocol::ReceivedAudioFrame> frames,
      std::uint64_t audio_received, std::uint64_t audio_recovered);
  void udp_rx_loop();
  void reset_stream_stats_locked() noexcept;
  void reset_udp_renegotiation_state() noexcept;
  void reset_video_config_tracking() noexcept;
  void sync_video_config_stats_locked() noexcept;
  void sync_renegotiation_stats_locked() noexcept;
  void set_error(LanClientError err, std::string detail);

  LanIdentityStore& identity_store_;

  std::unique_ptr<TcpByteIo> tcp_io_;
  std::unique_ptr<deskmate::lan::EncryptedByteIo> encrypted_io_;
  UdpSocket udp_;
  std::unique_ptr<deskmate::lan::LanVideoReassembler> reassembler_;
  std::unique_ptr<deskmate::lan::LanUdpAudioReceiver> audio_receiver_;

  std::array<std::uint8_t, deskmate::lan::kAeadKeySize> udp_key_{};
  std::uint32_t session_nonce_{0};
  deskmate::lan::LanPeerIdentity peer_{};
  std::string host_ip_;
  std::uint16_t tcp_port_{0};
  std::uint16_t host_udp_port_{0};
  deskmate::protocol::LanFecMode fec_mode_{
      deskmate::protocol::LanFecMode::Auto};
  std::uint16_t max_shard_payload_{
      static_cast<std::uint16_t>(deskmate::lan::kDefaultLanShardPayload)};
  bool allow_loopback_{false};
  bool is_usb_ip_{false};

  bool connected_{false};
  bool udp_active_{false};
  bool fallback_tcp_{false};
  bool received_any_udp_{false};
  bool recoverable_udp_fallback_{false};
  bool renegotiate_in_flight_{false};
  bool renegotiate_seen_tcp_frame_{false};
  std::uint8_t udp_renegotiate_attempts_{0};
  std::uint32_t udp_renegotiate_successes_{0};
  std::uint32_t pending_self_fallback_acks_{0};
  std::uint64_t renegotiate_earliest_us_{0};
  std::optional<std::uint32_t> last_tcp_video_seq_;
  std::optional<std::uint32_t> legacy_udp_keyframe_for_request_;
  std::uint64_t tcp_rx_baseline_{0};
  std::uint64_t tcp_tx_baseline_{0};
  std::uint8_t bind_retry_count_{0};
  std::uint32_t video_stream_id_{0};
  std::uint8_t key_epoch_{0};
  std::uint32_t desired_config_stream_id_{0};
  std::uint8_t desired_config_key_epoch_{0};
  std::uint32_t acked_config_stream_id_{0};
  std::uint8_t acked_config_key_epoch_{0};
  bool config_in_flight_{false};
  bool config_ack_received_{false};
  std::uint8_t config_retries_sent_{0};
  std::uint64_t last_config_sent_us_{0};
  std::uint64_t last_bind_sent_us_{0};
  std::uint64_t last_feedback_us_{0};
  std::uint64_t win_rx_bytes_{0};

  std::atomic<bool> interrupted_{false};
  mutable std::mutex io_interrupt_mutex_;
  NativeSocketHandle active_tcp_fd_{kInvalidNativeSocket};
  NativeSocketHandle active_udp_fd_{kInvalidNativeSocket};

  mutable std::mutex media_mutex_;
  std::deque<deskmate::lan::LanReassembledFrame> async_ready_frames_;
  bool control_draining_async_{false};
  std::size_t udp_direct_in_flight_{0};
  std::function<void(deskmate::lan::LanReassembledFrame)> udp_on_frame_;
  std::function<void()> udp_on_wake_;
  std::thread udp_rx_thread_;
  std::atomic<bool> udp_rx_running_{false};
  std::atomic<bool> udp_rx_stop_{false};
  std::atomic<bool> session_recovery_gated_{false};
  std::atomic<bool> async_idr_needed_{false};
  std::atomic<bool> udp_audio_active_{false};
  std::atomic<std::uint64_t> target_frame_interval_us_{16'667ULL};

  mutable std::mutex audio_mutex_;
  std::deque<deskmate::protocol::ReceivedAudioFrame> received_udp_audio_;
  std::function<void(const deskmate::protocol::ReceivedAudioFrame&)>
      udp_audio_callback_;

  mutable std::mutex stats_mutex_;
  LanClientStats stats_{};
};

}  // namespace deskmate::platform
