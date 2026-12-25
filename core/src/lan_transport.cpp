#include "deskmate/lan_transport.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace deskmate::lan {
namespace {

inline constexpr std::uint8_t kMsgTypePairHello = 0x01;
inline constexpr std::uint8_t kMsgTypePairProof = 0x02;
inline constexpr std::uint8_t kMsgTypeReconnectHello = 0x03;
inline constexpr std::uint8_t kMsgTypeReconnectAck = 0x04;
inline constexpr std::uint8_t kMsgTypeReconnectConfirm = 0x05;
inline constexpr std::size_t kMaxHandshakeBodyBytes = 1024;
inline constexpr std::size_t kMaxDeviceNameBytes = 128;

void write_le16(std::uint8_t* p, std::uint16_t v) noexcept {
  p[0] = static_cast<std::uint8_t>(v & 0xffu);
  p[1] = static_cast<std::uint8_t>((v >> 8) & 0xffu);
}

void write_le32(std::uint8_t* p, std::uint32_t v) noexcept {
  for (int i = 0; i < 4; ++i) {
    p[i] = static_cast<std::uint8_t>((v >> (i * 8)) & 0xffu);
  }
}

void write_le64(std::uint8_t* p, std::uint64_t v) noexcept {
  for (int i = 0; i < 8; ++i) {
    p[i] = static_cast<std::uint8_t>((v >> (i * 8)) & 0xffu);
  }
}

std::uint16_t read_le16(const std::uint8_t* p) noexcept {
  return static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(p[0]) |
      (static_cast<std::uint16_t>(p[1]) << 8));
}

std::uint32_t read_le32(const std::uint8_t* p) noexcept {
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i) {
    v |= static_cast<std::uint32_t>(p[i]) << (i * 8);
  }
  return v;
}

std::span<const std::uint8_t> as_bytes(std::string_view sv) noexcept {
  return std::span<const std::uint8_t>(
      reinterpret_cast<const std::uint8_t*>(sv.data()), sv.size());
}

std::array<std::uint8_t, kAeadNonceSize> proof_nonce_for_role(
    LanHandshakeRole role) noexcept {
  std::array<std::uint8_t, kAeadNonceSize> nonce{};
  nonce[0] = 'P';
  nonce[1] = 'R';
  nonce[2] = 'O';
  nonce[3] = 'F';
  nonce[11] = (role == LanHandshakeRole::Host) ? 0x01u : 0x02u;
  return nonce;
}

std::vector<std::uint8_t> build_proof_sig_input(
    LanHandshakeRole role,
    std::span<const std::uint8_t, kSha256DigestSize> th1) {
  static constexpr std::string_view kDomain = "DeskMate-LAN-v2-Proof";
  std::vector<std::uint8_t> out;
  out.reserve(kDomain.size() + 1 + th1.size());
  out.insert(out.end(), kDomain.begin(), kDomain.end());
  out.push_back(static_cast<std::uint8_t>(role));
  out.insert(out.end(), th1.begin(), th1.end());
  return out;
}

std::array<std::uint8_t, kSha256DigestSize> compute_hello_transcript(
    LanHandshakeMode mode,
    std::span<const std::uint8_t, kX25519KeySize> device_eph_pub,
    std::span<const std::uint8_t, 32> device_nonce,
    std::span<const std::uint8_t, kX25519KeySize> host_eph_pub,
    std::span<const std::uint8_t, 32> host_nonce) noexcept {
  Sha256 h;
  h.update(as_bytes("DeskMate-LAN-v2-Hello"));
  const std::uint8_t mode_byte = static_cast<std::uint8_t>(mode);
  h.update(std::span<const std::uint8_t>(&mode_byte, 1));
  h.update(device_eph_pub);
  h.update(device_nonce);
  h.update(host_eph_pub);
  h.update(host_nonce);
  return h.finalize();
}

std::vector<std::uint8_t> build_reconnect_client_sig_input(
    std::span<const std::uint8_t, kX25519KeySize> client_eph_pub,
    std::span<const std::uint8_t, 32> client_nonce,
    std::uint8_t client_platform,
    std::string_view client_device_name) {
  static constexpr std::string_view kDomain = "DeskMate-LAN-v3-Reconnect-C";
  std::vector<std::uint8_t> out;
  out.reserve(kDomain.size() + 64 + 2 + client_device_name.size());
  out.insert(out.end(), kDomain.begin(), kDomain.end());
  out.insert(out.end(), client_eph_pub.begin(), client_eph_pub.end());
  out.insert(out.end(), client_nonce.begin(), client_nonce.end());
  out.push_back(client_platform);
  out.push_back(static_cast<std::uint8_t>(client_device_name.size()));
  out.insert(out.end(), client_device_name.begin(), client_device_name.end());
  return out;
}

std::vector<std::uint8_t> build_reconnect_host_sig_input(
    std::span<const std::uint8_t, kX25519KeySize> client_eph_pub,
    std::span<const std::uint8_t, 32> client_nonce,
    std::span<const std::uint8_t, kX25519KeySize> host_eph_pub,
    std::span<const std::uint8_t, 32> host_nonce,
    std::span<const std::uint8_t, kEd25519PublicKeySize> client_ed25519_pub,
    std::uint8_t client_platform,
    std::string_view client_device_name,
    std::uint8_t host_platform,
    std::string_view host_device_name) {
  static constexpr std::string_view kDomain = "DeskMate-LAN-v3-Reconnect-H";
  std::vector<std::uint8_t> out;
  out.reserve(kDomain.size() + 160 + 4 + client_device_name.size() +
              host_device_name.size());
  out.insert(out.end(), kDomain.begin(), kDomain.end());
  out.insert(out.end(), client_eph_pub.begin(), client_eph_pub.end());
  out.insert(out.end(), client_nonce.begin(), client_nonce.end());
  out.insert(out.end(), host_eph_pub.begin(), host_eph_pub.end());
  out.insert(out.end(), host_nonce.begin(), host_nonce.end());
  out.insert(out.end(), client_ed25519_pub.begin(), client_ed25519_pub.end());
  out.push_back(client_platform);
  out.push_back(static_cast<std::uint8_t>(client_device_name.size()));
  out.insert(out.end(), client_device_name.begin(), client_device_name.end());
  out.push_back(host_platform);
  out.push_back(static_cast<std::uint8_t>(host_device_name.size()));
  out.insert(out.end(), host_device_name.begin(), host_device_name.end());
  return out;
}

std::array<std::uint8_t, kSha256DigestSize> compute_reconnect_transcript(
    std::span<const std::uint8_t, kX25519KeySize> client_eph_pub,
    std::span<const std::uint8_t, 32> client_nonce,
    std::span<const std::uint8_t, kX25519KeySize> host_eph_pub,
    std::span<const std::uint8_t, 32> host_nonce,
    std::span<const std::uint8_t, kEd25519PublicKeySize> client_ed25519_pub,
    std::span<const std::uint8_t, kEd25519PublicKeySize> host_ed25519_pub,
    std::uint8_t client_platform,
    std::string_view client_device_name,
    std::uint8_t host_platform,
    std::string_view host_device_name) noexcept {
  Sha256 h;
  h.update(as_bytes("DeskMate-LAN-v3-Reconnect"));
  h.update(client_eph_pub);
  h.update(client_nonce);
  h.update(host_eph_pub);
  h.update(host_nonce);
  h.update(client_ed25519_pub);
  h.update(host_ed25519_pub);
  h.update(std::span<const std::uint8_t>(&client_platform, 1));
  const std::uint8_t client_name_len =
      static_cast<std::uint8_t>(client_device_name.size());
  h.update(std::span<const std::uint8_t>(&client_name_len, 1));
  h.update(as_bytes(client_device_name));
  h.update(std::span<const std::uint8_t>(&host_platform, 1));
  const std::uint8_t host_name_len =
      static_cast<std::uint8_t>(host_device_name.size());
  h.update(std::span<const std::uint8_t>(&host_name_len, 1));
  h.update(as_bytes(host_device_name));
  return h.finalize();
}

std::array<std::uint8_t, kSha256DigestSize> compute_reconnect_confirm_tag(
    std::span<const std::uint8_t, kX25519KeySize> shared,
    std::span<const std::uint8_t, kSha256DigestSize> th) noexcept {
  std::array<std::uint8_t, 32> k_confirm{};
  (void)hkdf_sha256(th, shared, as_bytes("deskmate-v3-reconnect-confirm"),
                    k_confirm);
  static constexpr std::string_view kDomain =
      "DeskMate-LAN-v3-Reconnect-Confirm";
  std::vector<std::uint8_t> msg;
  msg.reserve(kDomain.size() + th.size());
  msg.insert(msg.end(), kDomain.begin(), kDomain.end());
  msg.insert(msg.end(), th.begin(), th.end());
  const auto tag = hmac_sha256(k_confirm, msg);
  secure_zero(k_confirm.data(), k_confirm.size());
  return tag;
}

std::uint64_t saturating_add_u64(std::uint64_t a, std::uint64_t b) noexcept {
  if (b > std::numeric_limits<std::uint64_t>::max() - a) {
    return std::numeric_limits<std::uint64_t>::max();
  }
  return a + b;
}

}  // namespace

// --- PinAttemptGuard ---

PinAttemptGuard::PinAttemptGuard(deskmate::protocol::MonotonicClock& clock,
                                 std::uint32_t max_failures,
                                 std::uint64_t cooldown_ns) noexcept
    : clock_(clock),
      max_failures_(max_failures == 0 ? 1u : max_failures),
      cooldown_ns_(cooldown_ns) {}

bool PinAttemptGuard::is_locked_out() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!lockout_until_ns_.has_value()) {
    return false;
  }
  return clock_.now_ns() < *lockout_until_ns_;
}

bool PinAttemptGuard::can_attempt() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  const bool locked =
      lockout_until_ns_.has_value() && clock_.now_ns() < *lockout_until_ns_;
  return !locked && !pin_invalidated_;
}

bool PinAttemptGuard::pin_invalidated() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return pin_invalidated_;
}

std::uint32_t PinAttemptGuard::failed_attempts() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  return failed_attempts_;
}

std::uint64_t PinAttemptGuard::cooldown_remaining_ns() const noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!lockout_until_ns_.has_value()) {
    return 0;
  }
  const std::uint64_t now = clock_.now_ns();
  return now < *lockout_until_ns_ ? (*lockout_until_ns_ - now) : 0ULL;
}

bool PinAttemptGuard::record_failure() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  ++failed_attempts_;
  if (failed_attempts_ >= max_failures_) {
    pin_invalidated_ = true;
    lockout_until_ns_ = saturating_add_u64(clock_.now_ns(), cooldown_ns_);
    return true;
  }
  return false;
}

void PinAttemptGuard::record_success() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  failed_attempts_ = 0;
  pin_invalidated_ = false;
  lockout_until_ns_.reset();
}

void PinAttemptGuard::reset_for_new_pin() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  failed_attempts_ = 0;
  pin_invalidated_ = false;
  if (lockout_until_ns_.has_value() && clock_.now_ns() >= *lockout_until_ns_) {
    lockout_until_ns_.reset();
  }
}

// --- LanSessionKeys ---

LanSessionKeys::~LanSessionKeys() noexcept {
  secure_zero(k_tcp_h2c.data(), k_tcp_h2c.size());
  secure_zero(k_tcp_c2h.data(), k_tcp_c2h.size());
  secure_zero(k_udp_video.data(), k_udp_video.size());
}

// --- LanHandshakeConfig ---

LanHandshakeConfig::~LanHandshakeConfig() noexcept {
  secure_zero(ed25519_seed.data(), ed25519_seed.size());
  secure_zero(ephemeral_x25519_private.data(),
              ephemeral_x25519_private.size());
  secure_zero(qr_token.data(), qr_token.size());
  if (!pin.empty()) {
    secure_zero(pin.data(), pin.size());
  }
}

// --- LanHandshake ---

LanHandshake::LanHandshake(deskmate::protocol::ByteIo& io,
                           LanHandshakeConfig config)
    : io_(io), config_(std::move(config)) {}

LanHandshake::~LanHandshake() noexcept {
  secure_zero(shared_secret_.data(), shared_secret_.size());
  secure_zero(k_auth_.data(), k_auth_.size());
  secure_zero(expected_confirm_tag_.data(), expected_confirm_tag_.size());
  pending_reconnect_peer_.reset();
}

void LanHandshake::abort(LanHandshakeError err) noexcept {
  if (state_ == LanHandshakeState::InProgress) {
    fail(err);
  }
}

void LanHandshake::cancel_pin_session() noexcept {
  pin_attempt_settled_ = true;
  if (state_ == LanHandshakeState::InProgress) {
    fail(LanHandshakeError::AuthenticationFailed);
  }
}

void LanHandshake::fail(LanHandshakeError err) noexcept {
  if (config_.role == LanHandshakeRole::Host &&
      config_.mode == LanHandshakeMode::FirstPairPin &&
      config_.pin_guard != nullptr && host_pair_hello_sent_ &&
      !pin_attempt_settled_) {
    pin_attempt_settled_ = true;
    if (err != LanHandshakeError::PinLockedOut) {
      config_.pin_guard->record_failure();
    }
  }
  state_ = LanHandshakeState::Failed;
  error_ = err;
  step_ = Step::Done;
  tx_buf_.clear();
  tx_offset_ = 0;
  rx_buf_.clear();
  secure_zero(expected_confirm_tag_.data(), expected_confirm_tag_.size());
  pending_reconnect_peer_.reset();
  pending_result_.reset();
}

bool LanHandshake::queue_frame(std::uint8_t msg_type,
                               std::span<const std::uint8_t> body) {
  if (body.size() > kMaxHandshakeBodyBytes) {
    fail(LanHandshakeError::InvalidConfiguration);
    return false;
  }
  const std::uint16_t payload_len = static_cast<std::uint16_t>(1u + body.size());
  const std::size_t prev = tx_buf_.size();
  tx_buf_.resize(prev + 3u + body.size());
  write_le16(tx_buf_.data() + prev, payload_len);
  tx_buf_[prev + 2] = msg_type;
  if (!body.empty()) {
    std::memcpy(tx_buf_.data() + prev + 3, body.data(), body.size());
  }
  return true;
}

bool LanHandshake::flush_tx() {
  while (tx_offset_ < tx_buf_.size()) {
    const std::span<const std::uint8_t> rem(
        tx_buf_.data() + tx_offset_, tx_buf_.size() - tx_offset_);
    const auto res = io_.write(rem);
    if (res.status == deskmate::protocol::IoStatus::WouldBlock) {
      return true;
    }
    if (res.status != deskmate::protocol::IoStatus::Ok || res.bytes == 0 ||
        res.bytes > rem.size()) {
      fail(LanHandshakeError::IoError);
      return false;
    }
    tx_offset_ += res.bytes;
  }
  tx_buf_.clear();
  tx_offset_ = 0;
  return true;
}

bool LanHandshake::read_next_frame(std::uint8_t& out_type,
                                   std::vector<std::uint8_t>& out_body) {
  // Drain available bytes from ByteIo into rx_buf_ up to frame boundary.
  while (true) {
    if (rx_buf_.size() >= 2) {
      const std::uint16_t len = read_le16(rx_buf_.data());
      if (len == 0 || len > kMaxHandshakeBodyBytes + 1u) {
        fail(LanHandshakeError::MalformedMessage);
        return false;
      }
      if (rx_buf_.size() >= 2u + len) {
        out_type = rx_buf_[2];
        out_body.assign(rx_buf_.begin() + 3, rx_buf_.begin() + 2 + len);
        rx_buf_.erase(rx_buf_.begin(), rx_buf_.begin() + 2 + len);
        return true;
      }
    }

    std::size_t want = 2u;
    if (rx_buf_.size() >= 2) {
      const std::uint16_t len = read_le16(rx_buf_.data());
      want = 2u + len - rx_buf_.size();
    } else {
      want = 2u - rx_buf_.size();
    }
    std::array<std::uint8_t, 512> tmp{};
    const std::size_t to_read = std::min(want, tmp.size());
    const auto res =
        io_.read(std::span<std::uint8_t>(tmp.data(), to_read));
    if (res.status == deskmate::protocol::IoStatus::WouldBlock) {
      return false;
    }
    if (res.status != deskmate::protocol::IoStatus::Ok || res.bytes == 0 ||
        res.bytes > to_read) {
      fail(LanHandshakeError::IoError);
      return false;
    }
    rx_buf_.insert(rx_buf_.end(), tmp.data(), tmp.data() + res.bytes);
  }
}

void LanHandshake::start() {
  if (state_ != LanHandshakeState::Idle) {
    return;
  }
  if (config_.device_name.size() > kMaxDeviceNameBytes) {
    fail(LanHandshakeError::InvalidConfiguration);
    return;
  }
  if (config_.mode == LanHandshakeMode::FirstPairPin) {
    if (config_.pin.empty() || config_.pbkdf2_iterations == 0) {
      fail(LanHandshakeError::InvalidConfiguration);
      return;
    }
    if (config_.pin_guard != nullptr && !config_.pin_guard->can_attempt()) {
      fail(LanHandshakeError::PinLockedOut);
      return;
    }
  } else if (config_.mode == LanHandshakeMode::TrustedReconnect) {
    if (!config_.trust_verifier) {
      fail(LanHandshakeError::InvalidConfiguration);
      return;
    }
  }

  x25519_public_key(config_.ephemeral_x25519_private, local_eph_pub_);
  state_ = LanHandshakeState::InProgress;

  if (config_.mode == LanHandshakeMode::TrustedReconnect) {
    if (config_.role == LanHandshakeRole::Device) {
      begin_reconnect_device();
    } else {
      step_ = Step::WaitReconnectHello;
    }
  } else {
    if (config_.role == LanHandshakeRole::Device) {
      begin_first_pair_device();
    } else {
      step_ = Step::WaitPeerHello;
    }
  }
}

void LanHandshake::begin_first_pair_device() {
  std::vector<std::uint8_t> body;
  body.reserve(66);
  body.push_back(kLanHandshakeVersion);
  body.push_back(static_cast<std::uint8_t>(config_.mode));
  body.insert(body.end(), local_eph_pub_.begin(), local_eph_pub_.end());
  body.insert(body.end(), config_.random_nonce.begin(),
              config_.random_nonce.end());
  if (!queue_frame(kMsgTypePairHello, body)) {
    return;
  }
  step_ = Step::WaitPeerHello;
}

void LanHandshake::begin_reconnect_device() {
  const auto local_platform_byte =
      static_cast<std::uint8_t>(config_.platform);
  const auto sig_input = build_reconnect_client_sig_input(
      local_eph_pub_, config_.random_nonce, local_platform_byte,
      config_.device_name);
  std::array<std::uint8_t, kEd25519SignatureSize> sig{};
  ed25519_sign(config_.ed25519_seed, config_.ed25519_public, sig_input, sig);

  std::vector<std::uint8_t> body;
  body.reserve(1 + 32 + 32 + 32 + 64 + 2 + config_.device_name.size());
  body.push_back(kLanHandshakeVersion);
  body.insert(body.end(), local_eph_pub_.begin(), local_eph_pub_.end());
  body.insert(body.end(), config_.random_nonce.begin(),
              config_.random_nonce.end());
  body.insert(body.end(), config_.ed25519_public.begin(),
              config_.ed25519_public.end());
  body.insert(body.end(), sig.begin(), sig.end());
  body.push_back(local_platform_byte);
  body.push_back(static_cast<std::uint8_t>(config_.device_name.size()));
  body.insert(body.end(), config_.device_name.begin(),
              config_.device_name.end());

  if (!queue_frame(kMsgTypeReconnectHello, body)) {
    return;
  }
  step_ = Step::WaitReconnectAck;
}

bool LanHandshake::compute_first_pair_k_auth(
    std::span<const std::uint8_t, kX25519KeySize> shared,
    std::span<const std::uint8_t, kSha256DigestSize> th1,
    std::array<std::uint8_t, kAeadKeySize>& out_k_auth) const noexcept {
  if (config_.mode == LanHandshakeMode::FirstPairPin) {
    std::array<std::uint8_t, 32> pin_key{};
    if (!pbkdf2_hmac_sha256(as_bytes(config_.pin), th1,
                            config_.pbkdf2_iterations, pin_key)) {
      return false;
    }
    std::array<std::uint8_t, 64> ikm{};
    std::memcpy(ikm.data(), shared.data(), 32);
    std::memcpy(ikm.data() + 32, pin_key.data(), 32);
    const bool ok =
        hkdf_sha256(th1, ikm, as_bytes("deskmate-v2-pair-auth"), out_k_auth);
    secure_zero(pin_key.data(), pin_key.size());
    secure_zero(ikm.data(), ikm.size());
    return ok;
  }

  std::array<std::uint8_t, 48> ikm{};
  std::memcpy(ikm.data(), shared.data(), 32);
  std::memcpy(ikm.data() + 32, config_.qr_token.data(), 16);
  const bool ok =
      hkdf_sha256(th1, ikm, as_bytes("deskmate-v2-pair-auth"), out_k_auth);
  secure_zero(ikm.data(), ikm.size());
  return ok;
}

void LanHandshake::derive_session_keys(
    std::span<const std::uint8_t, kX25519KeySize> shared,
    std::span<const std::uint8_t, kSha256DigestSize> transcript_hash,
    LanPeerIdentity peer) {
  LanSessionKeys keys;
  (void)hkdf_sha256(transcript_hash, shared, as_bytes("deskmate-v2-tcp-h2c"),
                    keys.k_tcp_h2c);
  (void)hkdf_sha256(transcript_hash, shared, as_bytes("deskmate-v2-tcp-c2h"),
                    keys.k_tcp_c2h);
  (void)hkdf_sha256(transcript_hash, shared, as_bytes("deskmate-v2-udp-video"),
                    keys.k_udp_video);
  std::array<std::uint8_t, 4> nonce_bytes{};
  (void)hkdf_sha256(transcript_hash, shared,
                    as_bytes("deskmate-v2-session-nonce"), nonce_bytes);
  keys.session_nonce = read_le32(nonce_bytes.data());
  if (keys.session_nonce == 0) {
    keys.session_nonce = 1;
  }
  keys.peer = std::move(peer);
  pending_result_ = std::move(keys);
  if (!flush_tx()) {
    return;
  }
  if (tx_offset_ < tx_buf_.size()) {
    state_ = LanHandshakeState::InProgress;
    step_ = Step::FlushFinalTx;
    return;
  }
  result_ = std::move(pending_result_);
  pending_result_.reset();
  state_ = LanHandshakeState::Completed;
  step_ = Step::Done;
}

bool LanHandshake::queue_local_pair_proof() {
  const auto sig_input = build_proof_sig_input(config_.role, th1_);
  std::array<std::uint8_t, kEd25519SignatureSize> sig{};
  ed25519_sign(config_.ed25519_seed, config_.ed25519_public, sig_input, sig);

  std::vector<std::uint8_t> plain;
  plain.reserve(32 + 64 + 2 + config_.device_name.size());
  plain.insert(plain.end(), config_.ed25519_public.begin(),
               config_.ed25519_public.end());
  plain.insert(plain.end(), sig.begin(), sig.end());
  plain.push_back(static_cast<std::uint8_t>(config_.platform));
  plain.push_back(static_cast<std::uint8_t>(config_.device_name.size()));
  plain.insert(plain.end(), config_.device_name.begin(),
               config_.device_name.end());

  std::vector<std::uint8_t> wire_proof(kAeadTagSize + plain.size());
  const auto nonce = proof_nonce_for_role(config_.role);
  aead_seal(k_auth_, nonce, th1_, plain,
            std::span<std::uint8_t>(wire_proof.data() + kAeadTagSize,
                                    plain.size()),
            std::span<std::uint8_t, kAeadTagSize>(wire_proof.data(),
                                                  kAeadTagSize));
  secure_zero(plain.data(), plain.size());

  return queue_frame(kMsgTypePairProof, wire_proof);
}

void LanHandshake::handle_first_pair_hello(std::span<const std::uint8_t> body) {
  if (body.size() != 66 || body[0] != kLanHandshakeVersion) {
    fail(LanHandshakeError::MalformedMessage);
    return;
  }
  if (body[1] != static_cast<std::uint8_t>(config_.mode)) {
    fail(LanHandshakeError::ModeMismatch);
    return;
  }
  std::memcpy(peer_eph_pub_.data(), body.data() + 2, 32);
  std::memcpy(peer_nonce_.data(), body.data() + 34, 32);

  if (!x25519(config_.ephemeral_x25519_private, peer_eph_pub_,
              shared_secret_)) {
    fail(LanHandshakeError::KeyExchangeFailed);
    return;
  }

  if (config_.role == LanHandshakeRole::Host) {
    // Reply with Host Hello ONLY. Defer PBKDF2, k_auth_, and Host PairProof
    // until Client proves knowledge of the PIN/QR token first.
    std::vector<std::uint8_t> hello;
    hello.reserve(66);
    hello.push_back(kLanHandshakeVersion);
    hello.push_back(static_cast<std::uint8_t>(config_.mode));
    hello.insert(hello.end(), local_eph_pub_.begin(), local_eph_pub_.end());
    hello.insert(hello.end(), config_.random_nonce.begin(),
                 config_.random_nonce.end());
    if (!queue_frame(kMsgTypePairHello, hello)) {
      return;
    }
    th1_ = compute_hello_transcript(config_.mode, peer_eph_pub_, peer_nonce_,
                                    local_eph_pub_, config_.random_nonce);
    host_pair_hello_sent_ = true;
    step_ = Step::WaitPeerProof;
    return;
  }

  th1_ = compute_hello_transcript(config_.mode, local_eph_pub_,
                                  config_.random_nonce, peer_eph_pub_,
                                  peer_nonce_);
  if (!compute_first_pair_k_auth(shared_secret_, th1_, k_auth_)) {
    fail(LanHandshakeError::AuthenticationFailed);
    return;
  }
  if (!queue_local_pair_proof()) {
    return;
  }
  step_ = Step::WaitPeerProof;
}

void LanHandshake::handle_first_pair_proof(std::span<const std::uint8_t> body) {
  if (config_.role == LanHandshakeRole::Host &&
      config_.mode == LanHandshakeMode::FirstPairPin &&
      config_.pin_guard != nullptr && !config_.pin_guard->can_attempt()) {
    fail(LanHandshakeError::PinLockedOut);
    return;
  }
  if (body.size() < kAeadTagSize + 98u ||
      body.size() > kAeadTagSize + 98u + kMaxDeviceNameBytes) {
    fail(LanHandshakeError::MalformedMessage);
    return;
  }
  if (config_.role == LanHandshakeRole::Host) {
    if (!compute_first_pair_k_auth(shared_secret_, th1_, k_auth_)) {
      fail(LanHandshakeError::AuthenticationFailed);
      return;
    }
  }

  const std::size_t plain_len = body.size() - kAeadTagSize;
  std::vector<std::uint8_t> plain(plain_len);
  const LanHandshakeRole peer_role = (config_.role == LanHandshakeRole::Host)
                                         ? LanHandshakeRole::Device
                                         : LanHandshakeRole::Host;
  const auto nonce = proof_nonce_for_role(peer_role);
  if (!aead_open(k_auth_, nonce, th1_, body.subspan(kAeadTagSize),
                 std::span<const std::uint8_t, kAeadTagSize>(body.data(),
                                                             kAeadTagSize),
                 plain)) {
    fail(LanHandshakeError::AuthenticationFailed);
    return;
  }

  std::array<std::uint8_t, kEd25519PublicKeySize> peer_ed_pub{};
  std::array<std::uint8_t, kEd25519SignatureSize> peer_sig{};
  std::memcpy(peer_ed_pub.data(), plain.data(), 32);
  std::memcpy(peer_sig.data(), plain.data() + 32, 64);
  const auto peer_platform =
      deskmate::protocol::decode_client_platform(plain[96]);
  const std::size_t name_len = plain[97];
  if (name_len > kMaxDeviceNameBytes || 98u + name_len != plain.size()) {
    secure_zero(plain.data(), plain.size());
    fail(LanHandshakeError::MalformedMessage);
    return;
  }
  std::string peer_name(reinterpret_cast<const char*>(plain.data() + 98),
                        name_len);
  secure_zero(plain.data(), plain.size());

  const auto sig_input = build_proof_sig_input(peer_role, th1_);
  if (!ed25519_verify(peer_ed_pub, sig_input, peer_sig)) {
    fail(LanHandshakeError::AuthenticationFailed);
    return;
  }

  if (config_.role == LanHandshakeRole::Host) {
    if (config_.mode == LanHandshakeMode::FirstPairPin &&
        config_.pin_guard != nullptr) {
      config_.pin_guard->record_success();
      pin_attempt_settled_ = true;
    }
    if (!queue_local_pair_proof()) {
      return;
    }
  }

  Sha256 th2_hash;
  th2_hash.update(th1_);
  if (config_.role == LanHandshakeRole::Host) {
    th2_hash.update(peer_ed_pub);
    th2_hash.update(config_.ed25519_public);
  } else {
    th2_hash.update(config_.ed25519_public);
    th2_hash.update(peer_ed_pub);
  }
  const auto th2 = th2_hash.finalize();

  LanPeerIdentity peer;
  peer.ed25519_public = peer_ed_pub;
  peer.fingerprint = compute_device_fingerprint(peer_ed_pub);
  peer.device_name = std::move(peer_name);
  peer.platform = peer_platform;

  derive_session_keys(shared_secret_, th2, std::move(peer));
}

void LanHandshake::handle_reconnect_hello(std::span<const std::uint8_t> body) {
  if (body.size() < 163u || body[0] != kLanHandshakeVersion) {
    fail(LanHandshakeError::MalformedMessage);
    return;
  }
  std::memcpy(peer_eph_pub_.data(), body.data() + 1, 32);
  std::memcpy(peer_nonce_.data(), body.data() + 33, 32);
  std::array<std::uint8_t, kEd25519PublicKeySize> client_ed_pub{};
  std::array<std::uint8_t, kEd25519SignatureSize> client_sig{};
  std::memcpy(client_ed_pub.data(), body.data() + 65, 32);
  std::memcpy(client_sig.data(), body.data() + 97, 64);
  const std::uint8_t client_platform_byte = body[161];
  const auto peer_platform =
      deskmate::protocol::decode_client_platform(client_platform_byte);
  const std::size_t name_len = body[162];
  if (name_len > kMaxDeviceNameBytes || 163u + name_len != body.size()) {
    fail(LanHandshakeError::MalformedMessage);
    return;
  }
  std::string peer_name(reinterpret_cast<const char*>(body.data() + 163),
                        name_len);

  if (!config_.trust_verifier(client_ed_pub)) {
    fail(LanHandshakeError::UntrustedPeer);
    return;
  }
  const auto client_sig_input = build_reconnect_client_sig_input(
      peer_eph_pub_, peer_nonce_, client_platform_byte, peer_name);
  if (!ed25519_verify(client_ed_pub, client_sig_input, client_sig)) {
    fail(LanHandshakeError::AuthenticationFailed);
    return;
  }
  if (!x25519(config_.ephemeral_x25519_private, peer_eph_pub_,
              shared_secret_)) {
    fail(LanHandshakeError::KeyExchangeFailed);
    return;
  }

  const auto host_platform_byte = static_cast<std::uint8_t>(config_.platform);
  const auto host_sig_input = build_reconnect_host_sig_input(
      peer_eph_pub_, peer_nonce_, local_eph_pub_, config_.random_nonce,
      client_ed_pub, client_platform_byte, peer_name, host_platform_byte,
      config_.device_name);
  std::array<std::uint8_t, kEd25519SignatureSize> host_sig{};
  ed25519_sign(config_.ed25519_seed, config_.ed25519_public, host_sig_input,
               host_sig);

  std::vector<std::uint8_t> ack;
  ack.reserve(163u + config_.device_name.size());
  ack.push_back(kLanHandshakeVersion);
  ack.insert(ack.end(), local_eph_pub_.begin(), local_eph_pub_.end());
  ack.insert(ack.end(), config_.random_nonce.begin(),
             config_.random_nonce.end());
  ack.insert(ack.end(), config_.ed25519_public.begin(),
             config_.ed25519_public.end());
  ack.insert(ack.end(), host_sig.begin(), host_sig.end());
  ack.push_back(host_platform_byte);
  ack.push_back(static_cast<std::uint8_t>(config_.device_name.size()));
  ack.insert(ack.end(), config_.device_name.begin(), config_.device_name.end());

  if (!queue_frame(kMsgTypeReconnectAck, ack)) {
    return;
  }

  pending_reconnect_th_ = compute_reconnect_transcript(
      peer_eph_pub_, peer_nonce_, local_eph_pub_, config_.random_nonce,
      client_ed_pub, config_.ed25519_public, client_platform_byte, peer_name,
      host_platform_byte, config_.device_name);
  expected_confirm_tag_ =
      compute_reconnect_confirm_tag(shared_secret_, pending_reconnect_th_);

  LanPeerIdentity peer;
  peer.ed25519_public = client_ed_pub;
  peer.fingerprint = compute_device_fingerprint(client_ed_pub);
  peer.device_name = std::move(peer_name);
  peer.platform = peer_platform;
  pending_reconnect_peer_ = std::move(peer);
  step_ = Step::WaitReconnectConfirm;
}

void LanHandshake::handle_reconnect_ack(std::span<const std::uint8_t> body) {
  if (body.size() < 163u || body[0] != kLanHandshakeVersion) {
    fail(LanHandshakeError::MalformedMessage);
    return;
  }
  std::memcpy(peer_eph_pub_.data(), body.data() + 1, 32);
  std::memcpy(peer_nonce_.data(), body.data() + 33, 32);
  std::array<std::uint8_t, kEd25519PublicKeySize> host_ed_pub{};
  std::array<std::uint8_t, kEd25519SignatureSize> host_sig{};
  std::memcpy(host_ed_pub.data(), body.data() + 65, 32);
  std::memcpy(host_sig.data(), body.data() + 97, 64);
  const std::uint8_t host_platform_byte = body[161];
  const auto peer_platform =
      deskmate::protocol::decode_client_platform(host_platform_byte);
  const std::size_t name_len = body[162];
  if (name_len > kMaxDeviceNameBytes || 163u + name_len != body.size()) {
    fail(LanHandshakeError::MalformedMessage);
    return;
  }
  std::string peer_name(reinterpret_cast<const char*>(body.data() + 163),
                        name_len);

  if (!config_.trust_verifier(host_ed_pub)) {
    fail(LanHandshakeError::UntrustedPeer);
    return;
  }
  const auto client_platform_byte =
      static_cast<std::uint8_t>(config_.platform);
  const auto host_sig_input = build_reconnect_host_sig_input(
      local_eph_pub_, config_.random_nonce, peer_eph_pub_, peer_nonce_,
      config_.ed25519_public, client_platform_byte, config_.device_name,
      host_platform_byte, peer_name);
  if (!ed25519_verify(host_ed_pub, host_sig_input, host_sig)) {
    fail(LanHandshakeError::AuthenticationFailed);
    return;
  }
  if (!x25519(config_.ephemeral_x25519_private, peer_eph_pub_,
              shared_secret_)) {
    fail(LanHandshakeError::KeyExchangeFailed);
    return;
  }

  const auto th = compute_reconnect_transcript(
      local_eph_pub_, config_.random_nonce, peer_eph_pub_, peer_nonce_,
      config_.ed25519_public, host_ed_pub, client_platform_byte,
      config_.device_name, host_platform_byte, peer_name);
  const auto confirm_tag = compute_reconnect_confirm_tag(shared_secret_, th);

  std::array<std::uint8_t, 1u + kSha256DigestSize> confirm{};
  confirm[0] = kLanHandshakeVersion;
  std::memcpy(confirm.data() + 1, confirm_tag.data(), confirm_tag.size());
  if (!queue_frame(kMsgTypeReconnectConfirm, confirm)) {
    return;
  }

  LanPeerIdentity peer;
  peer.ed25519_public = host_ed_pub;
  peer.fingerprint = compute_device_fingerprint(host_ed_pub);
  peer.device_name = std::move(peer_name);
  peer.platform = peer_platform;

  derive_session_keys(shared_secret_, th, std::move(peer));
}

void LanHandshake::handle_reconnect_confirm(
    std::span<const std::uint8_t> body) {
  if (body.size() != 1u + kSha256DigestSize ||
      body[0] != kLanHandshakeVersion ||
      !pending_reconnect_peer_.has_value()) {
    fail(LanHandshakeError::MalformedMessage);
    return;
  }
  const bool ok = constant_time_equal(body.subspan(1, kSha256DigestSize),
                                      expected_confirm_tag_);
  secure_zero(expected_confirm_tag_.data(), expected_confirm_tag_.size());
  if (!ok) {
    fail(LanHandshakeError::AuthenticationFailed);
    return;
  }
  LanPeerIdentity peer = std::move(*pending_reconnect_peer_);
  pending_reconnect_peer_.reset();
  derive_session_keys(shared_secret_, pending_reconnect_th_, std::move(peer));
}

void LanHandshake::pump() {
  if (state_ == LanHandshakeState::Idle ||
      state_ == LanHandshakeState::Failed ||
      state_ == LanHandshakeState::Completed) {
    return;
  }
  if (!flush_tx()) {
    return;
  }
  if (step_ == Step::FlushFinalTx) {
    if (tx_offset_ == tx_buf_.size()) {
      result_ = std::move(pending_result_);
      pending_result_.reset();
      state_ = LanHandshakeState::Completed;
      step_ = Step::Done;
    }
    return;
  }

  std::uint8_t msg_type = 0;
  std::vector<std::uint8_t> body;
  while (state_ == LanHandshakeState::InProgress &&
         step_ != Step::FlushFinalTx &&
         read_next_frame(msg_type, body)) {
    switch (step_) {
      case Step::WaitPeerHello:
        if (msg_type != kMsgTypePairHello) {
          fail(LanHandshakeError::MalformedMessage);
          return;
        }
        handle_first_pair_hello(body);
        break;
      case Step::WaitPeerProof:
        if (msg_type != kMsgTypePairProof) {
          fail(LanHandshakeError::MalformedMessage);
          return;
        }
        handle_first_pair_proof(body);
        break;
      case Step::WaitReconnectHello:
        if (msg_type != kMsgTypeReconnectHello) {
          fail(LanHandshakeError::MalformedMessage);
          return;
        }
        handle_reconnect_hello(body);
        break;
      case Step::WaitReconnectAck:
        if (msg_type != kMsgTypeReconnectAck) {
          fail(LanHandshakeError::MalformedMessage);
          return;
        }
        handle_reconnect_ack(body);
        break;
      case Step::WaitReconnectConfirm:
        if (msg_type != kMsgTypeReconnectConfirm) {
          fail(LanHandshakeError::MalformedMessage);
          return;
        }
        handle_reconnect_confirm(body);
        break;
      case Step::FlushFinalTx:
      case Step::Idle:
      case Step::Done:
        return;
    }
    if (state_ == LanHandshakeState::Failed ||
        state_ == LanHandshakeState::Completed ||
        step_ == Step::FlushFinalTx) {
      return;
    }
    if (!flush_tx()) {
      return;
    }
  }
}

// --- EncryptedByteIo ---

EncryptedByteIo::EncryptedByteIo(
    deskmate::protocol::ByteIo& inner,
    std::array<std::uint8_t, kAeadKeySize> tx_key,
    std::array<std::uint8_t, kAeadKeySize> rx_key,
    std::uint32_t session_nonce) noexcept
    : inner_(inner),
      tx_key_(tx_key),
      rx_key_(rx_key),
      session_nonce_(session_nonce) {}

EncryptedByteIo::~EncryptedByteIo() noexcept {
  tx_completion_ = {};
  secure_zero(tx_key_.data(), tx_key_.size());
  secure_zero(rx_key_.data(), rx_key_.size());
  if (!rx_plain_buf_.empty()) {
    secure_zero(rx_plain_buf_.data(), rx_plain_buf_.size());
  }
}

void EncryptedByteIo::make_record_nonce(
    std::uint32_t session_nonce, std::uint64_t record_seq,
    std::uint8_t out[kAeadNonceSize]) noexcept {
  write_le32(out, session_nonce);
  write_le64(out + 4, record_seq);
}

void EncryptedByteIo::notify_tx_completion(
    deskmate::protocol::IoStatus status,
    std::size_t completed_bytes) noexcept {
  if (!tx_completion_) {
    return;
  }
  auto callback = std::move(tx_completion_);
  tx_completion_ = {};
  const std::size_t requested = tx_completion_requested_bytes_;
  tx_completion_requested_bytes_ = 0;
  callback(deskmate::protocol::WriteCompletion{
      status, requested, completed_bytes});
}

void EncryptedByteIo::lock_error(
    deskmate::protocol::IoStatus tx_status) noexcept {
  notify_tx_completion(tx_status, 0);
  failed_ = true;
  tx_buf_.clear();
  tx_offset_ = 0;
  rx_wire_buf_.clear();
  if (!rx_plain_buf_.empty()) {
    secure_zero(rx_plain_buf_.data(), rx_plain_buf_.size());
    rx_plain_buf_.clear();
  }
  rx_plain_offset_ = 0;
}

deskmate::protocol::IoStatus EncryptedByteIo::flush_tx() {
  if (failed_) {
    return deskmate::protocol::IoStatus::Error;
  }
  while (tx_offset_ < tx_buf_.size()) {
    const std::span<const std::uint8_t> rem(
        tx_buf_.data() + tx_offset_, tx_buf_.size() - tx_offset_);
    const auto res = inner_.write(rem);
    if (res.status == deskmate::protocol::IoStatus::WouldBlock) {
      return deskmate::protocol::IoStatus::WouldBlock;
    }
    if (res.status == deskmate::protocol::IoStatus::Closed) {
      lock_error(deskmate::protocol::IoStatus::Closed);
      return deskmate::protocol::IoStatus::Closed;
    }
    if (res.status != deskmate::protocol::IoStatus::Ok || res.bytes == 0 ||
        res.bytes > rem.size()) {
      lock_error(deskmate::protocol::IoStatus::Error);
      return deskmate::protocol::IoStatus::Error;
    }
    tx_offset_ += res.bytes;
  }
  tx_buf_.clear();
  tx_offset_ = 0;
  notify_tx_completion(deskmate::protocol::IoStatus::Ok,
                       tx_completion_requested_bytes_);
  return deskmate::protocol::IoStatus::Ok;
}

deskmate::protocol::IoResult EncryptedByteIo::write(
    std::span<const std::uint8_t> source) {
  return write_with_completion(source, {});
}

deskmate::protocol::IoResult EncryptedByteIo::write_with_completion(
    std::span<const std::uint8_t> source,
    std::function<void(deskmate::protocol::WriteCompletion)> on_complete) {
  if (failed_) {
    if (on_complete) {
      on_complete(deskmate::protocol::WriteCompletion{
          deskmate::protocol::IoStatus::Error, source.size(), 0});
    }
    return {deskmate::protocol::IoStatus::Error, 0};
  }
  if (source.empty()) {
    if (on_complete) {
      on_complete(deskmate::protocol::WriteCompletion{
          deskmate::protocol::IoStatus::Ok, 0, 0});
    }
    return {deskmate::protocol::IoStatus::Ok, 0};
  }
  if (tx_offset_ < tx_buf_.size()) {
    const auto st = flush_tx();
    if (st != deskmate::protocol::IoStatus::Ok) {
      if (st == deskmate::protocol::IoStatus::WouldBlock) {
        return {st, 0};
      }
      if (on_complete) {
        on_complete(deskmate::protocol::WriteCompletion{st, source.size(), 0});
      }
      return {st, 0};
    }
  }
  if (tx_seq_ == std::numeric_limits<std::uint64_t>::max()) {
    lock_error(deskmate::protocol::IoStatus::Error);
    if (on_complete) {
      on_complete(deskmate::protocol::WriteCompletion{
          deskmate::protocol::IoStatus::Error, source.size(), 0});
    }
    return {deskmate::protocol::IoStatus::Error, 0};
  }

  const std::size_t chunk_len =
      std::min<std::size_t>(source.size(), kMaxEncryptedRecordPayload);
  tx_buf_.resize(kEncryptedRecordOverhead + chunk_len);
  tx_offset_ = 0;
  write_le32(tx_buf_.data(), static_cast<std::uint32_t>(chunk_len));

  std::array<std::uint8_t, kAeadNonceSize> nonce{};
  make_record_nonce(session_nonce_, tx_seq_++, nonce.data());

  const std::span<const std::uint8_t> aad(tx_buf_.data(),
                                          kEncryptedRecordHeaderSize);
  aead_seal(tx_key_, nonce, aad, source.first(chunk_len),
            std::span<std::uint8_t>(tx_buf_.data() + kEncryptedRecordOverhead,
                                    chunk_len),
            std::span<std::uint8_t, kAeadTagSize>(
                tx_buf_.data() + kEncryptedRecordHeaderSize, kAeadTagSize));

  const auto st = flush_tx();
  if (st == deskmate::protocol::IoStatus::Error ||
      st == deskmate::protocol::IoStatus::Closed) {
    if (on_complete) {
      on_complete(deskmate::protocol::WriteCompletion{st, source.size(), 0});
    }
    return {st, 0};
  }
  if (st == deskmate::protocol::IoStatus::WouldBlock) {
    tx_completion_ = std::move(on_complete);
    tx_completion_requested_bytes_ = chunk_len;
  } else if (on_complete) {
    on_complete(deskmate::protocol::WriteCompletion{
        deskmate::protocol::IoStatus::Ok, chunk_len, chunk_len});
  }
  // Plaintext chunk is encrypted and owned by tx_buf_; any remaining ciphertext
  // bytes will be flushed on subsequent write()/read()/flush_tx() calls.
  return {deskmate::protocol::IoStatus::Ok, chunk_len};
}

deskmate::protocol::IoResult EncryptedByteIo::read(
    std::span<std::uint8_t> destination) {
  if (failed_) {
    return {deskmate::protocol::IoStatus::Error, 0};
  }
  if (tx_offset_ < tx_buf_.size()) {
    const auto st = flush_tx();
    if (st == deskmate::protocol::IoStatus::Error ||
        st == deskmate::protocol::IoStatus::Closed) {
      return {st, 0};
    }
  }
  if (destination.empty()) {
    return {deskmate::protocol::IoStatus::Ok, 0};
  }

  if (rx_plain_offset_ < rx_plain_buf_.size()) {
    const std::size_t avail = rx_plain_buf_.size() - rx_plain_offset_;
    const std::size_t take = std::min(avail, destination.size());
    std::memcpy(destination.data(), rx_plain_buf_.data() + rx_plain_offset_,
                take);
    rx_plain_offset_ += take;
    if (rx_plain_offset_ == rx_plain_buf_.size()) {
      secure_zero(rx_plain_buf_.data(), rx_plain_buf_.size());
      rx_plain_buf_.clear();
      rx_plain_offset_ = 0;
    }
    return {deskmate::protocol::IoStatus::Ok, take};
  }

  while (true) {
    if (rx_wire_buf_.size() >= kEncryptedRecordHeaderSize) {
      const std::uint32_t ct_len = read_le32(rx_wire_buf_.data());
      if (ct_len == 0 || ct_len > kMaxEncryptedRecordPayload) {
        lock_error();
        return {deskmate::protocol::IoStatus::Error, 0};
      }
      const std::size_t record_size = kEncryptedRecordOverhead + ct_len;
      if (rx_wire_buf_.size() >= record_size) {
        if (rx_seq_ == std::numeric_limits<std::uint64_t>::max()) {
          lock_error();
          return {deskmate::protocol::IoStatus::Error, 0};
        }
        std::array<std::uint8_t, kAeadNonceSize> nonce{};
        make_record_nonce(session_nonce_, rx_seq_++, nonce.data());

        rx_plain_buf_.resize(ct_len);
        rx_plain_offset_ = 0;
        const std::span<const std::uint8_t> aad(rx_wire_buf_.data(),
                                                kEncryptedRecordHeaderSize);
        const std::span<const std::uint8_t, kAeadTagSize> tag(
            rx_wire_buf_.data() + kEncryptedRecordHeaderSize, kAeadTagSize);
        const std::span<const std::uint8_t> ct(
            rx_wire_buf_.data() + kEncryptedRecordOverhead, ct_len);

        const bool ok =
            aead_open(rx_key_, nonce, aad, ct, tag, rx_plain_buf_);
        rx_wire_buf_.erase(
            rx_wire_buf_.begin(),
            rx_wire_buf_.begin() + static_cast<std::ptrdiff_t>(record_size));
        if (!ok) {
          lock_error();
          return {deskmate::protocol::IoStatus::Error, 0};
        }

        const std::size_t take =
            std::min(rx_plain_buf_.size(), destination.size());
        std::memcpy(destination.data(), rx_plain_buf_.data(), take);
        rx_plain_offset_ = take;
        if (rx_plain_offset_ == rx_plain_buf_.size()) {
          secure_zero(rx_plain_buf_.data(), rx_plain_buf_.size());
          rx_plain_buf_.clear();
          rx_plain_offset_ = 0;
        }
        return {deskmate::protocol::IoStatus::Ok, take};
      }
    }

    std::size_t want = kEncryptedRecordHeaderSize;
    if (rx_wire_buf_.size() >= kEncryptedRecordHeaderSize) {
      const std::uint32_t ct_len = read_le32(rx_wire_buf_.data());
      if (ct_len == 0 || ct_len > kMaxEncryptedRecordPayload) {
        lock_error();
        return {deskmate::protocol::IoStatus::Error, 0};
      }
      want = kEncryptedRecordOverhead + ct_len - rx_wire_buf_.size();
    } else {
      want = kEncryptedRecordHeaderSize - rx_wire_buf_.size();
    }

    std::array<std::uint8_t, 4096> tmp{};
    const std::size_t to_read = std::min(want, tmp.size());
    const auto res =
        inner_.read(std::span<std::uint8_t>(tmp.data(), to_read));
    if (res.status == deskmate::protocol::IoStatus::WouldBlock) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    if (res.status == deskmate::protocol::IoStatus::Closed) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    if (res.status != deskmate::protocol::IoStatus::Ok || res.bytes == 0 ||
        res.bytes > to_read) {
      lock_error();
      return {deskmate::protocol::IoStatus::Error, 0};
    }
    rx_wire_buf_.insert(rx_wire_buf_.end(), tmp.data(), tmp.data() + res.bytes);
  }
}

void EncryptedByteIo::cancel() {
  notify_tx_completion(deskmate::protocol::IoStatus::Closed, 0);
  inner_.cancel();
}

// --- DeviceTransportArbiter ---

ArbiterAction DeviceTransportArbiter::reconcile(
    DeviceLinkState& entry, bool allow_lan_fallback) noexcept {
  const TransportKind prev = entry.active;
  TransportKind desired = TransportKind::None;

  switch (entry.preference) {
    case TransportPreference::UsbFirst:
      if (entry.usb_connected) {
        desired = TransportKind::Usb;
      } else if (entry.lan_connected) {
        if (prev == TransportKind::Usb && !allow_lan_fallback) {
          desired = TransportKind::None;
        } else {
          desired = TransportKind::Lan;
        }
      }
      break;
    case TransportPreference::LanPreferred:
      if (entry.lan_connected) {
        desired = TransportKind::Lan;
      } else if (entry.usb_connected) {
        desired = TransportKind::Usb;
      }
      break;
    case TransportPreference::UsbOnly:
      if (entry.usb_connected) {
        desired = TransportKind::Usb;
      }
      break;
    case TransportPreference::LanOnly:
      if (entry.lan_connected) {
        desired = TransportKind::Lan;
      }
      break;
  }

  entry.active = desired;
  entry.lan_silenced = entry.lan_connected && (desired != TransportKind::Lan);

  if (desired == prev) {
    return ArbiterAction::NoChange;
  }
  if (desired == TransportKind::None) {
    return ArbiterAction::Disconnect;
  }
  if (prev == TransportKind::Lan && desired == TransportKind::Usb) {
    return ArbiterAction::SwitchLanToUsb;
  }
  if (prev == TransportKind::Usb && desired == TransportKind::Lan) {
    return ArbiterAction::SwitchUsbToLan;
  }
  return desired == TransportKind::Usb ? ArbiterAction::ActivateUsb
                                       : ArbiterAction::ActivateLan;
}

ArbiterAction DeviceTransportArbiter::on_usb_connected(
    std::string_view device_id) {
  auto& entry = devices_[std::string(device_id)];
  entry.usb_connected = true;
  return reconcile(entry, true);
}

ArbiterAction DeviceTransportArbiter::on_usb_disconnected(
    std::string_view device_id, bool auto_fallback_lan) {
  auto it = devices_.find(std::string(device_id));
  if (it == devices_.end()) {
    return ArbiterAction::NoChange;
  }
  it->second.usb_connected = false;
  return reconcile(it->second, auto_fallback_lan);
}

ArbiterAction DeviceTransportArbiter::on_lan_connected(
    std::string_view device_id) {
  auto& entry = devices_[std::string(device_id)];
  entry.lan_connected = true;
  return reconcile(entry, true);
}

ArbiterAction DeviceTransportArbiter::on_lan_disconnected(
    std::string_view device_id) {
  auto it = devices_.find(std::string(device_id));
  if (it == devices_.end()) {
    return ArbiterAction::NoChange;
  }
  it->second.lan_connected = false;
  return reconcile(it->second, false);
}

ArbiterAction DeviceTransportArbiter::set_preference(
    std::string_view device_id, TransportPreference preference) {
  auto& entry = devices_[std::string(device_id)];
  entry.preference = preference;
  return reconcile(entry, true);
}

TransportKind DeviceTransportArbiter::active_transport(
    std::string_view device_id) const noexcept {
  const auto it = devices_.find(std::string(device_id));
  return it != devices_.end() ? it->second.active : TransportKind::None;
}

bool DeviceTransportArbiter::is_lan_silenced(
    std::string_view device_id) const noexcept {
  const auto it = devices_.find(std::string(device_id));
  return it != devices_.end() ? it->second.lan_silenced : false;
}

std::optional<DeviceLinkState> DeviceTransportArbiter::link_state(
    std::string_view device_id) const {
  const auto it = devices_.find(std::string(device_id));
  if (it == devices_.end()) {
    return std::nullopt;
  }
  return it->second;
}

}  // namespace deskmate::lan
