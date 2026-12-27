#pragma once

#include "deskmate/protocol_core.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace deskmate::protocol {

enum class ClockMessageKind : std::uint8_t {
  Request = 1,
  Response = 2,
};

struct ClockMessage {
  ClockMessageKind kind{ClockMessageKind::Request};
  std::uint64_t t0_ns{};
  std::uint64_t t1_ns{};
  std::uint64_t t2_ns{};
};

struct ClockSample {
  std::uint64_t t0_host_ns{};
  std::uint64_t t1_device_ns{};
  std::uint64_t t2_device_ns{};
  std::uint64_t t3_host_ns{};
};

struct ClockEstimate {
  std::int64_t offset_ns{};
  std::uint64_t rtt_ns{};
  std::int64_t drift_ppb{};
  std::uint64_t error_bound_ns{};
  std::size_t sample_count{};
};

class ClockSyncEstimator {
 public:
  ClockSyncEstimator() : handle_(dm_clock_sync_estimator_new()) {}
  ~ClockSyncEstimator() { dm_clock_sync_estimator_free(handle_); }
  ClockSyncEstimator(const ClockSyncEstimator&) = delete;
  ClockSyncEstimator& operator=(const ClockSyncEstimator&) = delete;

  [[nodiscard]] bool observe(const ClockSample& sample) {
    const DmClockSample c{sample.t0_host_ns, sample.t1_device_ns,
                          sample.t2_device_ns, sample.t3_host_ns};
    const bool ok = dm_clock_sync_estimator_observe(handle_, &c);
    if (ok) {
      DmClockEstimate est{};
      if (dm_clock_sync_estimator_estimate(handle_, &est)) {
        estimate_ = ClockEstimate{est.offset_ns, est.rtt_ns, est.drift_ppb,
                                  est.error_bound_ns, est.sample_count};
      }
    }
    return ok;
  }

  [[nodiscard]] const std::optional<ClockEstimate>& estimate() const noexcept {
    return estimate_;
  }

 private:
  DmClockSyncEstimator* handle_{nullptr};
  std::optional<ClockEstimate> estimate_;
};

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_clock_message(
    const ClockMessage& message) {
  const DmClockMessage c{static_cast<std::uint8_t>(message.kind), message.t0_ns,
                         message.t1_ns, message.t2_ns};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_clock_message(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<ClockMessage> decode_clock_message(
    std::span<const std::uint8_t> bytes) {
  DmClockMessage c{};
  const DmProtoError err =
      dm_proto_decode_clock_message(cabi_detail::to_slice(bytes), &c);
  if (err.code != 0) {
    return Result<ClockMessage>::failure(detail::from_c_error(err));
  }
  return Result<ClockMessage>::success(
      ClockMessage{static_cast<ClockMessageKind>(c.kind), c.t0_ns, c.t1_ns,
                   c.t2_ns});
}

}  // namespace deskmate::protocol
