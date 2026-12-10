#pragma once

#include "deskmate/protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string_view>

namespace deskmate::platform {

inline constexpr std::uint64_t kClipboardLoopSuppressionWindowMs = 1500ULL;

enum class ClipboardOutgoingDecision {
  Send = 0,
  IgnoreEmpty = 1,
  SuppressLoop = 2,
  TooLarge = 3,
  InvalidUtf8 = 4,
};

struct ClipboardOutgoingCheck {
  ClipboardOutgoingDecision decision{ClipboardOutgoingDecision::IgnoreEmpty};
  std::uint32_t content_hash32{0};
  std::size_t utf8_bytes{0};
};

// Thread-safe anti-loop guard and pre-send validator shared by desktop Hosts.
// Records the FNV-1a 32-bit hash and monotonic millisecond timestamp of remote
// clipboard writes so local pasteboard change listeners suppress echoing the
// same payload back over USB within the 1500 ms suppression window.
class ClipboardLoopGuard {
 public:
  explicit ClipboardLoopGuard(
      std::uint64_t suppression_window_ms =
          kClipboardLoopSuppressionWindowMs) noexcept;

  ClipboardLoopGuard(const ClipboardLoopGuard&) = delete;
  ClipboardLoopGuard& operator=(const ClipboardLoopGuard&) = delete;

  void reset() noexcept;
  void record_remote_write(std::string_view utf8,
                           std::uint64_t now_ms) noexcept;
  void record_remote_write_hash(std::uint32_t content_hash32,
                                std::uint64_t now_ms) noexcept;

  [[nodiscard]] ClipboardOutgoingCheck evaluate_local_change(
      std::string_view utf8, std::uint64_t now_ms) const noexcept;

  [[nodiscard]] std::uint64_t suppression_window_ms() const noexcept {
    return suppression_window_ms_;
  }
  [[nodiscard]] std::uint32_t last_remote_hash32() const noexcept;

 private:
  const std::uint64_t suppression_window_ms_;
  mutable std::mutex mutex_;
  bool has_remote_write_{false};
  std::uint32_t last_remote_hash32_{0};
  std::uint64_t last_remote_write_ms_{0};
};

}  // namespace deskmate::platform
