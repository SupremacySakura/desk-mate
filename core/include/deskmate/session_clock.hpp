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
  [[nodiscard]] bool observe(const ClockSample& sample);
  [[nodiscard]] const std::optional<ClockEstimate>& estimate() const {
    return estimate_;
  }

 private:
  std::optional<ClockEstimate> estimate_;
  std::optional<std::uint64_t> first_host_midpoint_ns_;
  std::optional<std::int64_t> first_offset_ns_;
  std::size_t sample_count_{};
};

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_clock_message(
    const ClockMessage& message);
[[nodiscard]] Result<ClockMessage> decode_clock_message(
    std::span<const std::uint8_t> bytes);

}  // namespace deskmate::protocol
