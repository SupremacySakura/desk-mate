#pragma once

#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/lan_crypto.hpp"
#include "deskmate/session.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace deskmate::lan {

inline constexpr std::uint8_t kLanHandshakeVersion = 3;
inline constexpr std::uint32_t kDefaultPinPbkdf2Iterations = 100'000U;
inline constexpr std::uint32_t kPinMaxConsecutiveFailures = 5U;
inline constexpr std::uint64_t kPinCooldownNs = 30'000'000'000ULL;
inline constexpr std::size_t kMaxEncryptedRecordPayload = 65568;
inline constexpr std::size_t kEncryptedRecordHeaderSize = 4;
inline constexpr std::size_t kEncryptedRecordOverhead =
    kEncryptedRecordHeaderSize + kAeadTagSize;

// Tracks consecutive PIN verification failures and enforces a 30s cooldown
// after 5 failures (invalidating the current PIN).
class PinAttemptGuard {
 public:
  explicit PinAttemptGuard(deskmate::protocol::MonotonicClock& clock,
                           std::uint32_t max_failures = kPinMaxConsecutiveFailures,
                           std::uint64_t cooldown_ns = kPinCooldownNs) noexcept;

  [[nodiscard]] bool can_attempt() const noexcept;
  [[nodiscard]] bool is_locked_out() const noexcept;
  [[nodiscard]] bool pin_invalidated() const noexcept;
  [[nodiscard]] std::uint32_t failed_attempts() const noexcept;
  [[nodiscard]] std::uint64_t cooldown_remaining_ns() const noexcept;

  // Returns true if this failure triggered lockout / PIN invalidation.
  bool record_failure() noexcept;
  void record_success() noexcept;
  void reset_for_new_pin() noexcept;

 private:
  mutable std::mutex mutex_;
  deskmate::protocol::MonotonicClock& clock_;
  std::uint32_t max_failures_;
  std::uint64_t cooldown_ns_;
  std::uint32_t failed_attempts_{0};
  bool pin_invalidated_{false};
  std::optional<std::uint64_t> lockout_until_ns_;
};

enum class LanHandshakeRole : std::uint8_t {
  Host = 1,
  Device = 2,
};

enum class LanHandshakeMode : std::uint8_t {
  FirstPairPin = 1,
  FirstPairQr = 2,
  TrustedReconnect = 3,
};

enum class LanHandshakeState : std::uint8_t {
  Idle = 0,
  InProgress = 1,
  Completed = 2,
  Failed = 3,
};

enum class LanHandshakeError : std::uint8_t {
  None = 0,
  InvalidConfiguration = 1,
  IoError = 2,
  MalformedMessage = 3,
  ModeMismatch = 4,
  KeyExchangeFailed = 5,
  AuthenticationFailed = 6,
  UntrustedPeer = 7,
  PinLockedOut = 8,
  Timeout = 9,
};

struct LanPeerIdentity {
  std::array<std::uint8_t, kEd25519PublicKeySize> ed25519_public{};
  std::string fingerprint;
  std::string device_name;
  deskmate::protocol::ClientPlatform platform{
      deskmate::protocol::ClientPlatform::Unknown};

  friend bool operator==(const LanPeerIdentity&,
                         const LanPeerIdentity&) = default;
};

struct LanSessionKeys {
  std::array<std::uint8_t, kAeadKeySize> k_tcp_h2c{};
  std::array<std::uint8_t, kAeadKeySize> k_tcp_c2h{};
  std::array<std::uint8_t, kAeadKeySize> k_udp_video{};
  std::uint32_t session_nonce{0};
  LanPeerIdentity peer;

  ~LanSessionKeys() noexcept;
  LanSessionKeys() = default;
  LanSessionKeys(const LanSessionKeys&) = default;
  LanSessionKeys& operator=(const LanSessionKeys&) = default;
  LanSessionKeys(LanSessionKeys&&) noexcept = default;
  LanSessionKeys& operator=(LanSessionKeys&&) noexcept = default;
};

struct LanHandshakeConfig {
  LanHandshakeRole role{LanHandshakeRole::Host};
  LanHandshakeMode mode{LanHandshakeMode::FirstPairPin};

  std::array<std::uint8_t, kEd25519SeedSize> ed25519_seed{};
  std::array<std::uint8_t, kEd25519PublicKeySize> ed25519_public{};
  std::array<std::uint8_t, kX25519KeySize> ephemeral_x25519_private{};
  std::array<std::uint8_t, 32> random_nonce{};

  std::string device_name;
  deskmate::protocol::ClientPlatform platform{
      deskmate::protocol::ClientPlatform::Unknown};

  // Mode FirstPairPin:
  std::string pin;
  std::uint32_t pbkdf2_iterations{kDefaultPinPbkdf2Iterations};
  PinAttemptGuard* pin_guard{nullptr};

  // Mode FirstPairQr:
  std::array<std::uint8_t, 16> qr_token{};

  // Mode TrustedReconnect:
  std::function<bool(std::span<const std::uint8_t, kEd25519PublicKeySize>)>
      trust_verifier;

  ~LanHandshakeConfig() noexcept;
  LanHandshakeConfig() = default;
  LanHandshakeConfig(const LanHandshakeConfig&) = default;
  LanHandshakeConfig& operator=(const LanHandshakeConfig&) = default;
  LanHandshakeConfig(LanHandshakeConfig&&) noexcept = default;
  LanHandshakeConfig& operator=(LanHandshakeConfig&&) noexcept = default;
};

// Pure ByteIo-driven, non-blocking mutual-authentication handshake state machine.
class LanHandshake {
 public:
  LanHandshake(deskmate::protocol::ByteIo& io, LanHandshakeConfig config);
  ~LanHandshake() noexcept;

  LanHandshake(const LanHandshake&) = delete;
  LanHandshake& operator=(const LanHandshake&) = delete;

  void start();
  void pump();
  // Explicitly aborts an in-progress handshake (e.g. server-side timeout).
  // For Host FirstPairPin after PairHello was sent, this charges PinAttemptGuard
  // once unless already settled or cancelled for PIN refresh.
  void abort(LanHandshakeError err = LanHandshakeError::IoError) noexcept;
  // Cancels an in-progress FirstPairPin handshake due to a host-side PIN
  // refresh without charging the new PIN's PinAttemptGuard.
  void cancel_pin_session() noexcept;

  [[nodiscard]] LanHandshakeState state() const noexcept { return state_; }
  [[nodiscard]] LanHandshakeError error() const noexcept { return error_; }
  [[nodiscard]] const std::optional<LanSessionKeys>& session_keys()
      const noexcept {
    return result_;
  }

 private:
  enum class Step : std::uint8_t {
    Idle,
    WaitPeerHello,
    WaitPeerProof,
    WaitReconnectHello,
    WaitReconnectAck,
    WaitReconnectConfirm,
    FlushFinalTx,
    Done,
  };

  bool queue_frame(std::uint8_t msg_type,
                   std::span<const std::uint8_t> body);
  bool queue_local_pair_proof();
  bool flush_tx();
  bool read_next_frame(std::uint8_t& out_type, std::vector<std::uint8_t>& out_body);
  void fail(LanHandshakeError err) noexcept;

  void begin_first_pair_device();
  void handle_first_pair_hello(std::span<const std::uint8_t> body);
  void handle_first_pair_proof(std::span<const std::uint8_t> body);
  void begin_reconnect_device();
  void handle_reconnect_hello(std::span<const std::uint8_t> body);
  void handle_reconnect_ack(std::span<const std::uint8_t> body);
  void handle_reconnect_confirm(std::span<const std::uint8_t> body);

  bool compute_first_pair_k_auth(
      std::span<const std::uint8_t, kX25519KeySize> shared,
      std::span<const std::uint8_t, kSha256DigestSize> th1,
      std::array<std::uint8_t, kAeadKeySize>& out_k_auth) const noexcept;
  void derive_session_keys(
      std::span<const std::uint8_t, kX25519KeySize> shared,
      std::span<const std::uint8_t, kSha256DigestSize> transcript_hash,
      LanPeerIdentity peer);

  deskmate::protocol::ByteIo& io_;
  LanHandshakeConfig config_;
  LanHandshakeState state_{LanHandshakeState::Idle};
  LanHandshakeError error_{LanHandshakeError::None};
  Step step_{Step::Idle};
  bool host_pair_hello_sent_{false};
  bool pin_attempt_settled_{false};

  std::array<std::uint8_t, kX25519KeySize> local_eph_pub_{};
  std::array<std::uint8_t, kX25519KeySize> peer_eph_pub_{};
  std::array<std::uint8_t, 32> peer_nonce_{};
  std::array<std::uint8_t, kX25519KeySize> shared_secret_{};
  std::array<std::uint8_t, kSha256DigestSize> th1_{};
  std::array<std::uint8_t, kAeadKeySize> k_auth_{};
  std::array<std::uint8_t, kSha256DigestSize> pending_reconnect_th_{};
  std::array<std::uint8_t, kSha256DigestSize> expected_confirm_tag_{};
  std::optional<LanPeerIdentity> pending_reconnect_peer_;

  std::vector<std::uint8_t> tx_buf_;
  std::size_t tx_offset_{0};
  std::vector<std::uint8_t> rx_buf_;

  std::optional<LanSessionKeys> pending_result_;
  std::optional<LanSessionKeys> result_;
};

// AEAD-encrypted ByteIo wrapper for HostSession / DeviceSession over LAN TCP.
// Record wire format: [u32_le ciphertext_len (<= 65568)] [16B Poly1305 tag] [ciphertext]
// Nonce (12B):        [u32_le session_nonce] [u64_le record_seq]
class EncryptedByteIo final : public deskmate::protocol::ByteIo {
 public:
  EncryptedByteIo(deskmate::protocol::ByteIo& inner,
                  std::array<std::uint8_t, kAeadKeySize> tx_key,
                  std::array<std::uint8_t, kAeadKeySize> rx_key,
                  std::uint32_t session_nonce) noexcept;
  ~EncryptedByteIo() noexcept override;

  [[nodiscard]] deskmate::protocol::IoResult read(
      std::span<std::uint8_t> destination) override;
  [[nodiscard]] deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override;
  [[nodiscard]] deskmate::protocol::IoResult write_with_completion(
      std::span<const std::uint8_t> source,
      std::function<void(deskmate::protocol::WriteCompletion)> on_complete)
      override;
  void cancel() override;

  // Attempts to flush any partially-written encrypted record to `inner_`.
  [[nodiscard]] deskmate::protocol::IoStatus flush_tx();
  [[nodiscard]] deskmate::protocol::IoStatus flush_pending_tx() {
    return flush_tx();
  }
  [[nodiscard]] bool has_pending_tx() const noexcept {
    return tx_offset_ < tx_buf_.size();
  }
  [[nodiscard]] bool failed() const noexcept { return failed_; }
  [[nodiscard]] std::uint64_t tx_record_seq() const noexcept { return tx_seq_; }
  [[nodiscard]] std::uint64_t rx_record_seq() const noexcept { return rx_seq_; }

 private:
  static void make_record_nonce(std::uint32_t session_nonce,
                                std::uint64_t record_seq,
                                std::uint8_t out[kAeadNonceSize]) noexcept;
  void notify_tx_completion(deskmate::protocol::IoStatus status,
                            std::size_t completed_bytes) noexcept;
  void lock_error(deskmate::protocol::IoStatus tx_status =
                      deskmate::protocol::IoStatus::Error) noexcept;

  deskmate::protocol::ByteIo& inner_;
  std::array<std::uint8_t, kAeadKeySize> tx_key_{};
  std::array<std::uint8_t, kAeadKeySize> rx_key_{};
  std::uint32_t session_nonce_{0};
  std::uint64_t tx_seq_{0};
  std::uint64_t rx_seq_{0};
  bool failed_{false};

  std::vector<std::uint8_t> tx_buf_;
  std::size_t tx_offset_{0};
  std::function<void(deskmate::protocol::WriteCompletion)> tx_completion_;
  std::size_t tx_completion_requested_bytes_{0};

  std::vector<std::uint8_t> rx_wire_buf_;
  std::vector<std::uint8_t> rx_plain_buf_;
  std::size_t rx_plain_offset_{0};
};

// Arbitrates USB vs LAN transport for the same logical device_id.
// Default policy: USB wired-first deduplication.
enum class TransportKind : std::uint8_t {
  None = 0,
  Usb = 1,
  Lan = 2,
};

enum class TransportPreference : std::uint8_t {
  UsbFirst = 0,
  LanPreferred = 1,
  UsbOnly = 2,
  LanOnly = 3,
};

enum class ArbiterAction : std::uint8_t {
  NoChange = 0,
  ActivateUsb = 1,
  ActivateLan = 2,
  SwitchLanToUsb = 3,
  SwitchUsbToLan = 4,
  Disconnect = 5,
};

struct DeviceLinkState {
  bool usb_connected{false};
  bool lan_connected{false};
  bool lan_silenced{false};
  TransportKind active{TransportKind::None};
  TransportPreference preference{TransportPreference::UsbFirst};
};

class DeviceTransportArbiter {
 public:
  [[nodiscard]] ArbiterAction on_usb_connected(std::string_view device_id);
  [[nodiscard]] ArbiterAction on_usb_disconnected(
      std::string_view device_id, bool auto_fallback_lan = false);
  [[nodiscard]] ArbiterAction on_lan_connected(std::string_view device_id);
  [[nodiscard]] ArbiterAction on_lan_disconnected(std::string_view device_id);
  [[nodiscard]] ArbiterAction set_preference(std::string_view device_id,
                                             TransportPreference preference);

  [[nodiscard]] TransportKind active_transport(
      std::string_view device_id) const noexcept;
  [[nodiscard]] bool is_lan_silenced(std::string_view device_id) const noexcept;
  [[nodiscard]] std::optional<DeviceLinkState> link_state(
      std::string_view device_id) const;

 private:
  ArbiterAction reconcile(DeviceLinkState& entry,
                          bool allow_lan_fallback) noexcept;

  std::unordered_map<std::string, DeviceLinkState> devices_;
};

}  // namespace deskmate::lan
