#pragma once

#include "deskmate/clock.hpp"
#include "deskmate/protocol.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace deskmate::protocol {

inline constexpr std::uint64_t kRecoveryRetryNs = 150000000ULL;

struct DeviceRecoveryConfig {
  std::uint64_t retry_ns{kRecoveryRetryNs};
};

enum class RecoveryFrameAction {
  Deliver,
  Drop,
};

[[nodiscard]] inline std::vector<std::uint8_t> encode_recovery_id(
    std::uint32_t recovery_id) {
  cabi_detail::OwnedBytesGuard out;
  (void)dm_proto_encode_recovery_id(recovery_id, &out.buf);
  return out.to_vector();
}

[[nodiscard]] inline Result<std::uint32_t> decode_recovery_id(
    std::span<const std::uint8_t> bytes) {
  std::uint32_t id = 0;
  const DmProtoError err =
      dm_proto_decode_recovery_id(cabi_detail::to_slice(bytes), &id);
  if (err.code != 0) {
    return Result<std::uint32_t>::failure(detail::from_c_error(err));
  }
  return Result<std::uint32_t>::success(id);
}

}  // namespace deskmate::protocol
