#include "deskmate/session.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <utility>

namespace deskmate::protocol {
namespace {

// Portable 128-bit signed integer for the clock estimator.
//
// The estimator needs `offset_delta * 1e9 / elapsed_host` without overflow:
// the product reaches ~2^94, so 64 bits are not enough. `__int128` is a
// compiler extension that MSVC does not provide, so the arithmetic is done on
// explicit 64-bit limbs instead — no extensions, no undefined behaviour and no
// floating point, so results stay bit-identical to the previous `__int128`
// implementation on every target (including 32-bit ones).
struct WideInt {
  std::uint64_t lo{};
  std::uint64_t hi{};  // two's complement high limb
  bool negative{};
};

constexpr bool magnitude_less(std::uint64_t a_lo, std::uint64_t a_hi,
                              std::uint64_t b_lo, std::uint64_t b_hi) {
  return a_hi != b_hi ? a_hi < b_hi : a_lo < b_lo;
}

// Exact 64x64 -> 128 unsigned multiply.
constexpr void mul_u64_u64(std::uint64_t a, std::uint64_t b,
                           std::uint64_t& out_lo, std::uint64_t& out_hi) {
  const std::uint64_t a_lo = a & 0xFFFFFFFFULL;
  const std::uint64_t a_hi = a >> 32U;
  const std::uint64_t b_lo = b & 0xFFFFFFFFULL;
  const std::uint64_t b_hi = b >> 32U;
  const std::uint64_t p0 = a_lo * b_lo;
  const std::uint64_t p1 = a_lo * b_hi;
  const std::uint64_t p2 = a_hi * b_lo;
  const std::uint64_t p3 = a_hi * b_hi;
  const std::uint64_t mid =
      (p0 >> 32U) + (p1 & 0xFFFFFFFFULL) + (p2 & 0xFFFFFFFFULL);
  out_lo = (p0 & 0xFFFFFFFFULL) | (mid << 32U);
  out_hi = p3 + (p1 >> 32U) + (p2 >> 32U) + (mid >> 32U);
}

// Unsigned 128-bit / 64-bit long division; quotient stays within 128 bits.
constexpr void divmod_u128_u64(std::uint64_t n_lo, std::uint64_t n_hi,
                               std::uint64_t divisor, std::uint64_t& q_lo,
                               std::uint64_t& q_hi, std::uint64_t& remainder) {
  q_lo = 0;
  q_hi = 0;
  std::uint64_t rem = 0;
  for (int bit = 127; bit >= 0; --bit) {
    const std::uint64_t limb = bit >= 64 ? n_hi : n_lo;
    const unsigned shift = bit >= 64 ? static_cast<unsigned>(bit - 64)
                                     : static_cast<unsigned>(bit);
    const std::uint64_t carry = rem >> 63U;
    rem = (rem << 1U) | ((limb >> shift) & 1U);
    if (carry != 0 || rem >= divisor) {
      rem -= divisor;
      std::uint64_t& quotient = bit >= 64 ? q_hi : q_lo;
      quotient |= 1ULL << shift;
    }
  }
  remainder = rem;
}

// Widens an unsigned 64-bit value; always non-negative.
constexpr WideInt widen_unsigned(std::uint64_t value) {
  return WideInt{value, 0, false};
}

// Widens a signed 64-bit value; |INT64_MIN| is taken without overflow.
constexpr WideInt widen_signed(std::int64_t value) {
  if (value >= 0) {
    return WideInt{static_cast<std::uint64_t>(value), 0, false};
  }
  return WideInt{0ULL - static_cast<std::uint64_t>(value), 0, true};
}

constexpr WideInt wide_add(WideInt a, WideInt b) {
  if (a.negative == b.negative) {
    const std::uint64_t lo = a.lo + b.lo;
    const std::uint64_t carry = lo < a.lo ? 1U : 0U;
    return WideInt{lo, a.hi + b.hi + carry, a.negative};
  }
  if (!magnitude_less(a.lo, a.hi, b.lo, b.hi)) {
    const std::uint64_t lo = a.lo - b.lo;
    const std::uint64_t borrow = a.lo < b.lo ? 1U : 0U;
    return WideInt{lo, a.hi - b.hi - borrow, a.negative};
  }
  const std::uint64_t lo = b.lo - a.lo;
  const std::uint64_t borrow = b.lo < a.lo ? 1U : 0U;
  return WideInt{lo, b.hi - a.hi - borrow, b.negative};
}

constexpr WideInt wide_sub(WideInt a, WideInt b) {
  return wide_add(a, WideInt{b.lo, b.hi, !b.negative});
}

// Exact (signed 64-bit magnitude) * (unsigned 64-bit) product.
constexpr WideInt wide_mul_u64(WideInt a, std::uint64_t factor) {
  std::uint64_t lo = 0;
  std::uint64_t hi = 0;
  mul_u64_u64(a.lo, factor, lo, hi);
  return WideInt{lo, hi, a.negative};
}

// Truncating division by a positive 64-bit divisor.
constexpr WideInt wide_div_u64(WideInt a, std::uint64_t divisor) {
  std::uint64_t q_lo = 0;
  std::uint64_t q_hi = 0;
  std::uint64_t remainder = 0;
  divmod_u128_u64(a.lo, a.hi, divisor, q_lo, q_hi, remainder);
  return WideInt{q_lo, q_hi, a.negative};
}

constexpr bool wide_less(WideInt a, WideInt b) {
  if (a.negative != b.negative) {
    return a.negative;
  }
  return a.negative ? magnitude_less(b.lo, b.hi, a.lo, a.hi)
                    : magnitude_less(a.lo, a.hi, b.lo, b.hi);
}

// Clamps a wide value into the int64 range, mirroring the previous
// `clamp_i64(__int128)` behaviour exactly.
constexpr std::int64_t clamp_i64(WideInt value) {
  constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
  constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
  if (!wide_less(widen_signed(kMin), value)) {
    return kMin;
  }
  if (wide_less(widen_signed(kMax), value)) {
    return kMax;
  }
  return value.negative ? -static_cast<std::int64_t>(value.lo)
                        : static_cast<std::int64_t>(value.lo);
}

constexpr std::uint8_t kClockEncodingVersion = 1;
constexpr std::size_t kClockPayloadSize = 28;

void write_u64(std::vector<std::uint8_t>& bytes, std::uint64_t value) {
  for (std::size_t index = 0; index < 8; ++index) {
    bytes.push_back(
        static_cast<std::uint8_t>((value >> (index * 8U)) & 0xFFU));
  }
}

std::uint64_t read_u64(std::span<const std::uint8_t> bytes,
                       std::size_t offset) {
  std::uint64_t value = 0;
  for (std::size_t index = 0; index < 8; ++index) {
    value |= static_cast<std::uint64_t>(bytes[offset + index])
             << (index * 8U);
  }
  return value;
}

ProtocolError clock_error(std::string_view detail) {
  return ProtocolError{ErrorCode::InvalidControlPayload,
                       ErrorAction::DiscardMessage, detail};
}

}  // namespace

struct SurfaceLease::State {
  mutable std::mutex mutex;
  SurfaceReferenceOps* reference_ops{};
  std::shared_ptr<SurfaceReferenceOps> owned_reference_ops;
  std::uint64_t generation{};
  bool available{};
  std::size_t reference_count{};
};

struct SurfaceOwner::State final : SurfaceLease::State {};

SurfaceLease::SurfaceLease(std::shared_ptr<State> state,
                           std::uint64_t generation)
    : state_(std::move(state)), generation_(generation), released_(false) {}

SurfaceLease::~SurfaceLease() { release(); }

SurfaceLease::SurfaceLease(SurfaceLease&& other) noexcept
    : state_(std::move(other.state_)),
      generation_(other.generation_),
      released_(other.released_) {
  other.released_ = true;
}

SurfaceLease& SurfaceLease::operator=(SurfaceLease&& other) noexcept {
  if (this == &other) {
    return *this;
  }
  release();
  state_ = std::move(other.state_);
  generation_ = other.generation_;
  released_ = other.released_;
  other.released_ = true;
  return *this;
}

void SurfaceLease::release() noexcept {
  if (released_ || !state_) {
    released_ = true;
    return;
  }
  {
    const std::lock_guard lock(state_->mutex);
    if (state_->reference_count != 0) {
      --state_->reference_count;
    }
    if (state_->reference_ops != nullptr) {
      state_->reference_ops->remove_reference();
    }
    released_ = true;
  }
  state_.reset();
}

bool SurfaceLease::holds_reference() const noexcept {
  if (released_ || !state_) {
    return false;
  }
  const std::lock_guard lock(state_->mutex);
  return state_->reference_count != 0;
}

bool SurfaceLease::can_render() const noexcept {
  if (released_ || !state_) {
    return false;
  }
  const std::lock_guard lock(state_->mutex);
  return state_->available && state_->generation == generation_;
}

SurfaceOwner::SurfaceOwner(SurfaceReferenceOps* reference_ops)
    : state_(std::make_shared<State>()) {
  state_->reference_ops = reference_ops;
}

SurfaceOwner::SurfaceOwner(std::shared_ptr<SurfaceReferenceOps> reference_ops)
    : state_(std::make_shared<State>()) {
  state_->owned_reference_ops = std::move(reference_ops);
  state_->reference_ops = state_->owned_reference_ops.get();
}

SurfaceOwner::~SurfaceOwner() {
  const std::lock_guard lock(state_->mutex);
  state_->available = false;
  if (state_->owned_reference_ops == nullptr) {
    if (state_->reference_ops != nullptr) {
      for (std::size_t index = 0; index < state_->reference_count; ++index) {
        state_->reference_ops->remove_reference();
      }
    }
    state_->reference_count = 0;
    state_->reference_ops = nullptr;
  }
}

std::uint64_t SurfaceOwner::attach() {
  const std::lock_guard lock(state_->mutex);
  ++state_->generation;
  if (state_->generation == 0) {
    ++state_->generation;
  }
  state_->available = true;
  return state_->generation;
}

void SurfaceOwner::invalidate() noexcept {
  const std::lock_guard lock(state_->mutex);
  state_->available = false;
}

bool SurfaceOwner::available() const noexcept {
  const std::lock_guard lock(state_->mutex);
  return state_->available;
}

std::uint64_t SurfaceOwner::generation() const noexcept {
  const std::lock_guard lock(state_->mutex);
  return state_->generation;
}

std::size_t SurfaceOwner::reference_count() const noexcept {
  const std::lock_guard lock(state_->mutex);
  return state_->reference_count;
}

std::optional<SurfaceLease> SurfaceOwner::acquire() {
  const std::lock_guard lock(state_->mutex);
  if (!state_->available) {
    return std::nullopt;
  }
  if (state_->reference_ops != nullptr) {
    state_->reference_ops->add_reference();
  }
  ++state_->reference_count;
  return SurfaceLease(state_, state_->generation);
}

bool SurfaceOwner::can_render(std::uint64_t generation) const noexcept {
  const std::lock_guard lock(state_->mutex);
  return state_->available && state_->generation == generation;
}

BorrowedAccessoryFd::BorrowedAccessoryFd(int descriptor) noexcept
    : descriptor_(descriptor) {}

BorrowedAccessoryFd::BorrowedAccessoryFd(BorrowedAccessoryFd&& other) noexcept
    : descriptor_(other.descriptor_) {
  other.descriptor_ = -1;
}

BorrowedAccessoryFd& BorrowedAccessoryFd::operator=(
    BorrowedAccessoryFd&& other) noexcept {
  if (this == &other) {
    return *this;
  }
  descriptor_ = other.descriptor_;
  other.descriptor_ = -1;
  return *this;
}

void BorrowedAccessoryFd::invalidate() noexcept { descriptor_ = -1; }

Result<std::vector<std::uint8_t>> encode_clock_message(
    const ClockMessage& message) {
  if (message.kind != ClockMessageKind::Request &&
      message.kind != ClockMessageKind::Response) {
    return Result<std::vector<std::uint8_t>>::failure(
        clock_error("clock message has an unknown kind"));
  }
  if (message.kind == ClockMessageKind::Request &&
      (message.t1_ns != 0 || message.t2_ns != 0)) {
    return Result<std::vector<std::uint8_t>>::failure(
        clock_error("clock requests must not contain device timestamps"));
  }

  std::vector<std::uint8_t> bytes;
  bytes.reserve(kClockPayloadSize);
  bytes.push_back(kClockEncodingVersion);
  bytes.push_back(static_cast<std::uint8_t>(message.kind));
  bytes.push_back(0);
  bytes.push_back(0);
  write_u64(bytes, message.t0_ns);
  write_u64(bytes, message.t1_ns);
  write_u64(bytes, message.t2_ns);
  return Result<std::vector<std::uint8_t>>::success(std::move(bytes));
}

Result<ClockMessage> decode_clock_message(
    std::span<const std::uint8_t> bytes) {
  if (bytes.size() != kClockPayloadSize) {
    return Result<ClockMessage>::failure(
        clock_error("clock payload must be exactly 28 bytes"));
  }
  if (bytes[0] != kClockEncodingVersion || bytes[2] != 0 || bytes[3] != 0) {
    return Result<ClockMessage>::failure(
        clock_error("clock payload has an unsupported encoding"));
  }
  ClockMessage message;
  message.kind = static_cast<ClockMessageKind>(bytes[1]);
  if (message.kind != ClockMessageKind::Request &&
      message.kind != ClockMessageKind::Response) {
    return Result<ClockMessage>::failure(
        clock_error("clock payload has an unknown kind"));
  }
  message.t0_ns = read_u64(bytes, 4);
  message.t1_ns = read_u64(bytes, 12);
  message.t2_ns = read_u64(bytes, 20);
  if (message.kind == ClockMessageKind::Request &&
      (message.t1_ns != 0 || message.t2_ns != 0)) {
    return Result<ClockMessage>::failure(
        clock_error("clock request contains device timestamps"));
  }
  return Result<ClockMessage>::success(message);
}

bool ClockSyncEstimator::observe(const ClockSample& sample) {
  if (sample.t3_host_ns < sample.t0_host_ns ||
      sample.t2_device_ns < sample.t1_device_ns) {
    return false;
  }
  const std::uint64_t host_elapsed = sample.t3_host_ns - sample.t0_host_ns;
  const std::uint64_t device_elapsed =
      sample.t2_device_ns - sample.t1_device_ns;
  if (device_elapsed > host_elapsed) {
    return false;
  }
  const std::uint64_t rtt_ns = host_elapsed - device_elapsed;

  const WideInt forward =
      wide_sub(widen_unsigned(sample.t1_device_ns),
               widen_unsigned(sample.t0_host_ns));
  const WideInt reverse =
      wide_sub(widen_unsigned(sample.t2_device_ns),
               widen_unsigned(sample.t3_host_ns));
  const std::int64_t offset_ns =
      clamp_i64(wide_div_u64(wide_add(forward, reverse), 2));
  const std::uint64_t host_midpoint_ns =
      sample.t0_host_ns + host_elapsed / 2;

  std::int64_t drift_ppb = 0;
  if (first_host_midpoint_ns_.has_value() && first_offset_ns_.has_value() &&
      host_midpoint_ns > *first_host_midpoint_ns_) {
    const WideInt elapsed_host =
        wide_sub(widen_unsigned(host_midpoint_ns),
                 widen_unsigned(*first_host_midpoint_ns_));
    const WideInt offset_delta =
        wide_sub(widen_signed(offset_ns), widen_signed(*first_offset_ns_));
    // elapsed_host is positive and fits in 64 bits because host_midpoint_ns
    // is greater than the first midpoint.
    drift_ppb = clamp_i64(wide_div_u64(
        wide_mul_u64(offset_delta, 1'000'000'000ULL), elapsed_host.lo));
  } else if (!first_host_midpoint_ns_.has_value()) {
    first_host_midpoint_ns_ = host_midpoint_ns;
    first_offset_ns_ = offset_ns;
  }

  ++sample_count_;
  estimate_ = ClockEstimate{offset_ns, rtt_ns, drift_ppb, rtt_ns / 2,
                            sample_count_};
  return true;
}

}  // namespace deskmate::protocol
