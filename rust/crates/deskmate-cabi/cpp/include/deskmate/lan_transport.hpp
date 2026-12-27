#pragma once

#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/lan_crypto.hpp"
#include "deskmate/session.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace deskmate::lan {

inline constexpr std::uint8_t kLanHandshakeVersion = 3;
inline constexpr std::uint32_t kDefaultPinPbkdf2Iterations = 100000U;
inline constexpr std::uint32_t kPinMaxConsecutiveFailures = 5U;
inline constexpr std::uint64_t kPinCooldownNs = 30000000000ULL;
inline constexpr std::size_t kMaxEncryptedRecordPayload = 65568;
inline constexpr std::size_t kEncryptedRecordHeaderSize = 4;
inline constexpr std::size_t kEncryptedRecordOverhead =
    kEncryptedRecordHeaderSize + kAeadTagSize;

class PinAttemptGuard {
 public:
  explicit PinAttemptGuard(
      deskmate::protocol::MonotonicClock& clock,
      std::uint32_t max_failures = kPinMaxConsecutiveFailures,
      std::uint64_t cooldown_ns = kPinCooldownNs) noexcept
      : handle_(dm_lan_pin_guard_new(
            deskmate::protocol::detail::make_clock_vtable(clock), max_failures,
            cooldown_ns)) {}
  ~PinAttemptGuard() { dm_lan_pin_guard_free(handle_); }
  PinAttemptGuard(const PinAttemptGuard&) = delete;
  PinAttemptGuard& operator=(const PinAttemptGuard&) = delete;

  [[nodiscard]] bool can_attempt() const noexcept {
    return dm_lan_pin_guard_can_attempt(handle_);
  }
  [[nodiscard]] bool is_locked_out() const noexcept {
    return dm_lan_pin_guard_is_locked_out(handle_);
  }
  [[nodiscard]] bool pin_invalidated() const noexcept {
    return dm_lan_pin_guard_pin_invalidated(handle_);
  }
  [[nodiscard]] std::uint32_t failed_attempts() const noexcept {
    return dm_lan_pin_guard_failed_attempts(handle_);
  }
  [[nodiscard]] std::uint64_t cooldown_remaining_ns() const noexcept {
    return dm_lan_pin_guard_cooldown_remaining_ns(handle_);
  }
  bool record_failure() noexcept {
    return dm_lan_pin_guard_record_failure(handle_);
  }
  void record_success() noexcept { dm_lan_pin_guard_record_success(handle_); }
  void reset_for_new_pin() noexcept {
    dm_lan_pin_guard_reset_for_new_pin(handle_);
  }

  [[nodiscard]] const DmPinAttemptGuard* cabi_handle() const noexcept {
    return handle_;
  }

 private:
  DmPinAttemptGuard* handle_{nullptr};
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

  ~LanSessionKeys() noexcept {
    secure_zero(k_tcp_h2c.data(), k_tcp_h2c.size());
    secure_zero(k_tcp_c2h.data(), k_tcp_c2h.size());
    secure_zero(k_udp_video.data(), k_udp_video.size());
  }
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
  std::string pin;
  std::uint32_t pbkdf2_iterations{kDefaultPinPbkdf2Iterations};
  PinAttemptGuard* pin_guard{nullptr};
  std::array<std::uint8_t, 16> qr_token{};
  std::function<bool(std::span<const std::uint8_t, kEd25519PublicKeySize>)>
      trust_verifier;

  ~LanHandshakeConfig() noexcept {
    secure_zero(ed25519_seed.data(), ed25519_seed.size());
    secure_zero(ephemeral_x25519_private.data(),
                ephemeral_x25519_private.size());
    secure_zero(qr_token.data(), qr_token.size());
    if (!pin.empty()) {
      secure_zero(pin.data(), pin.size());
    }
  }
  LanHandshakeConfig() = default;
  LanHandshakeConfig(const LanHandshakeConfig&) = default;
  LanHandshakeConfig& operator=(const LanHandshakeConfig&) = default;
  LanHandshakeConfig(LanHandshakeConfig&&) noexcept = default;
  LanHandshakeConfig& operator=(LanHandshakeConfig&&) noexcept = default;
};

class LanHandshake {
 public:
  LanHandshake(deskmate::protocol::ByteIo& io, LanHandshakeConfig config)
      : trust_verifier_(std::move(config.trust_verifier)) {
    DmLanHandshakeConfig c{};
    c.role = static_cast<std::uint8_t>(config.role);
    c.mode = static_cast<std::uint8_t>(config.mode);
    for (std::size_t i = 0; i < 32; ++i) {
      c.ed25519_seed[i] = config.ed25519_seed[i];
      c.ed25519_public[i] = config.ed25519_public[i];
      c.ephemeral_x25519_private[i] = config.ephemeral_x25519_private[i];
      c.random_nonce[i] = config.random_nonce[i];
    }
    c.device_name = cabi_detail::to_slice(config.device_name);
    c.platform = static_cast<std::uint8_t>(config.platform);
    c.pin = cabi_detail::to_slice(config.pin);
    c.pbkdf2_iterations = config.pbkdf2_iterations;
    c.pin_guard =
        config.pin_guard != nullptr ? config.pin_guard->cabi_handle() : nullptr;
    for (std::size_t i = 0; i < 16; ++i) {
      c.qr_token[i] = config.qr_token[i];
    }
    if (trust_verifier_) {
      c.trust_ctx = &trust_verifier_;
      c.trust_verifier = [](void* ctx, const std::uint8_t* pub) -> bool {
        auto* fn = static_cast<std::function<bool(
            std::span<const std::uint8_t, kEd25519PublicKeySize>)>*>(ctx);
        return (*fn)(std::span<const std::uint8_t, kEd25519PublicKeySize>(
            pub, kEd25519PublicKeySize));
      };
    }
    handle_ = dm_lan_handshake_new(
        deskmate::protocol::detail::make_byte_io_vtable(io), &c);
  }
  ~LanHandshake() noexcept { dm_lan_handshake_free(handle_); }
  LanHandshake(const LanHandshake&) = delete;
  LanHandshake& operator=(const LanHandshake&) = delete;

  void start() { dm_lan_handshake_start(handle_); }
  void pump() { dm_lan_handshake_pump(handle_); }
  void abort(LanHandshakeError err = LanHandshakeError::IoError) noexcept {
    dm_lan_handshake_abort(handle_, static_cast<std::uint8_t>(err));
  }
  void cancel_pin_session() noexcept {
    dm_lan_handshake_cancel_pin_session(handle_);
  }

  [[nodiscard]] LanHandshakeState state() const noexcept {
    return static_cast<LanHandshakeState>(dm_lan_handshake_state(handle_));
  }
  [[nodiscard]] LanHandshakeError error() const noexcept {
    return static_cast<LanHandshakeError>(dm_lan_handshake_error(handle_));
  }
  [[nodiscard]] const std::optional<LanSessionKeys>& session_keys()
      const noexcept {
    LanSessionKeys keys{};
    auto cb = [](void* ctx, const DmLanSessionKeys* k) {
      auto* d = static_cast<LanSessionKeys*>(ctx);
      for (std::size_t i = 0; i < 32; ++i) {
        d->k_tcp_h2c[i] = k->k_tcp_h2c[i];
        d->k_tcp_c2h[i] = k->k_tcp_c2h[i];
        d->k_udp_video[i] = k->k_udp_video[i];
        d->peer.ed25519_public[i] = k->peer.ed25519_public[i];
      }
      d->session_nonce = k->session_nonce;
      d->peer.fingerprint = cabi_detail::to_string(k->peer.fingerprint);
      d->peer.device_name = cabi_detail::to_string(k->peer.device_name);
      d->peer.platform =
          static_cast<deskmate::protocol::ClientPlatform>(k->peer.platform);
    };
    if (dm_lan_handshake_session_keys(handle_, &keys, cb)) {
      keys_cache_ = std::move(keys);
    } else {
      keys_cache_.reset();
    }
    return keys_cache_;
  }

 private:
  std::function<bool(std::span<const std::uint8_t, kEd25519PublicKeySize>)>
      trust_verifier_;
  DmLanHandshake* handle_{nullptr};
  mutable std::optional<LanSessionKeys> keys_cache_;
};

class EncryptedByteIo final : public deskmate::protocol::ByteIo {
 public:
  EncryptedByteIo(deskmate::protocol::ByteIo& inner,
                  std::array<std::uint8_t, kAeadKeySize> tx_key,
                  std::array<std::uint8_t, kAeadKeySize> rx_key,
                  std::uint32_t session_nonce) noexcept
      : handle_(dm_lan_encrypted_io_new(
            deskmate::protocol::detail::make_byte_io_vtable(inner),
            tx_key.data(), rx_key.data(), session_nonce)) {
    secure_zero(tx_key.data(), tx_key.size());
    secure_zero(rx_key.data(), rx_key.size());
  }
  ~EncryptedByteIo() noexcept override { dm_lan_encrypted_io_free(handle_); }

  [[nodiscard]] deskmate::protocol::IoResult read(
      std::span<std::uint8_t> destination) override {
    const DmIoResult r =
        dm_lan_encrypted_io_read(handle_, destination.data(), destination.size());
    return deskmate::protocol::IoResult{
        static_cast<deskmate::protocol::IoStatus>(r.status), r.bytes};
  }
  [[nodiscard]] deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override {
    const DmIoResult r =
        dm_lan_encrypted_io_write(handle_, cabi_detail::to_slice(source));
    return deskmate::protocol::IoResult{
        static_cast<deskmate::protocol::IoStatus>(r.status), r.bytes};
  }
  [[nodiscard]] deskmate::protocol::IoResult write_with_completion(
      std::span<const std::uint8_t> source,
      std::function<void(deskmate::protocol::WriteCompletion)> on_complete)
      override {
    using Fn = std::function<void(deskmate::protocol::WriteCompletion)>;
    void* cb_ctx = nullptr;
    void (*cb_fn)(void*, DmWriteCompletion) = nullptr;
    void (*drop_fn)(void*) = nullptr;
    if (on_complete) {
      cb_ctx = new Fn(std::move(on_complete));
      cb_fn = [](void* ctx, DmWriteCompletion c) {
        (*static_cast<Fn*>(ctx))(deskmate::protocol::WriteCompletion{
            static_cast<deskmate::protocol::IoStatus>(c.status),
            c.requested_bytes, c.completed_bytes});
      };
      drop_fn = [](void* ctx) { delete static_cast<Fn*>(ctx); };
    }
    const DmIoResult r = dm_lan_encrypted_io_write_with_completion(
        handle_, cabi_detail::to_slice(source), cb_ctx, cb_fn, drop_fn);
    return deskmate::protocol::IoResult{
        static_cast<deskmate::protocol::IoStatus>(r.status), r.bytes};
  }
  void cancel() override { dm_lan_encrypted_io_cancel(handle_); }

  [[nodiscard]] deskmate::protocol::IoStatus flush_tx() {
    return static_cast<deskmate::protocol::IoStatus>(
        dm_lan_encrypted_io_flush_tx(handle_));
  }
  [[nodiscard]] deskmate::protocol::IoStatus flush_pending_tx() {
    return flush_tx();
  }
  [[nodiscard]] bool has_pending_tx() const noexcept {
    return dm_lan_encrypted_io_has_pending_tx(handle_);
  }
  [[nodiscard]] bool failed() const noexcept {
    return dm_lan_encrypted_io_failed(handle_);
  }
  [[nodiscard]] std::uint64_t tx_record_seq() const noexcept {
    return dm_lan_encrypted_io_tx_record_seq(handle_);
  }
  [[nodiscard]] std::uint64_t rx_record_seq() const noexcept {
    return dm_lan_encrypted_io_rx_record_seq(handle_);
  }

 private:
  DmEncryptedByteIo* handle_{nullptr};
};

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
  DeviceTransportArbiter() : handle_(dm_lan_arbiter_new()) {}
  ~DeviceTransportArbiter() { dm_lan_arbiter_free(handle_); }
  DeviceTransportArbiter(const DeviceTransportArbiter&) = delete;
  DeviceTransportArbiter& operator=(const DeviceTransportArbiter&) = delete;

  [[nodiscard]] ArbiterAction on_usb_connected(std::string_view device_id) {
    return static_cast<ArbiterAction>(
        dm_lan_arbiter_on_usb_connected(handle_, cabi_detail::to_slice(device_id)));
  }
  [[nodiscard]] ArbiterAction on_usb_disconnected(
      std::string_view device_id, bool auto_fallback_lan = false) {
    return static_cast<ArbiterAction>(dm_lan_arbiter_on_usb_disconnected(
        handle_, cabi_detail::to_slice(device_id), auto_fallback_lan));
  }
  [[nodiscard]] ArbiterAction on_lan_connected(std::string_view device_id) {
    return static_cast<ArbiterAction>(
        dm_lan_arbiter_on_lan_connected(handle_, cabi_detail::to_slice(device_id)));
  }
  [[nodiscard]] ArbiterAction on_lan_disconnected(std::string_view device_id) {
    return static_cast<ArbiterAction>(dm_lan_arbiter_on_lan_disconnected(
        handle_, cabi_detail::to_slice(device_id)));
  }
  [[nodiscard]] ArbiterAction set_preference(std::string_view device_id,
                                             TransportPreference preference) {
    return static_cast<ArbiterAction>(dm_lan_arbiter_set_preference(
        handle_, cabi_detail::to_slice(device_id),
        static_cast<std::uint8_t>(preference)));
  }
  [[nodiscard]] TransportKind active_transport(
      std::string_view device_id) const noexcept {
    return static_cast<TransportKind>(dm_lan_arbiter_active_transport(
        handle_, cabi_detail::to_slice(device_id)));
  }
  [[nodiscard]] bool is_lan_silenced(std::string_view device_id) const noexcept {
    return dm_lan_arbiter_is_lan_silenced(handle_,
                                          cabi_detail::to_slice(device_id));
  }
  [[nodiscard]] std::optional<DeviceLinkState> link_state(
      std::string_view device_id) const {
    DmDeviceLinkState s{};
    if (!dm_lan_arbiter_link_state(handle_, cabi_detail::to_slice(device_id),
                                   &s)) {
      return std::nullopt;
    }
    return DeviceLinkState{s.usb_connected, s.lan_connected, s.lan_silenced,
                           static_cast<TransportKind>(s.active),
                           static_cast<TransportPreference>(s.preference)};
  }

 private:
  DmDeviceTransportArbiter* handle_{nullptr};
};

}  // namespace deskmate::lan
