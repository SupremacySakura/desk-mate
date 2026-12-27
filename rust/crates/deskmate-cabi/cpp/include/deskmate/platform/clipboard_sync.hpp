#pragma once

#include "deskmate/protocol.hpp"

#include <cstddef>
#include <cstdint>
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

class ClipboardLoopGuard {
 public:
  explicit ClipboardLoopGuard(
      std::uint64_t suppression_window_ms =
          kClipboardLoopSuppressionWindowMs) noexcept
      : handle_(dm_platform_clipboard_guard_new(suppression_window_ms)) {}
  ~ClipboardLoopGuard() { dm_platform_clipboard_guard_free(handle_); }

  ClipboardLoopGuard(const ClipboardLoopGuard&) = delete;
  ClipboardLoopGuard& operator=(const ClipboardLoopGuard&) = delete;

  void reset() noexcept { dm_platform_clipboard_guard_reset(handle_); }
  void record_remote_write(std::string_view utf8,
                           std::uint64_t now_ms) noexcept {
    dm_platform_clipboard_guard_record_remote_write(
        handle_, cabi_detail::to_slice(utf8), now_ms);
  }
  void record_remote_write_hash(std::uint32_t content_hash32,
                                std::uint64_t now_ms) noexcept {
    dm_platform_clipboard_guard_record_remote_write_hash(
        handle_, content_hash32, now_ms);
  }
  [[nodiscard]] ClipboardOutgoingCheck evaluate_local_change(
      std::string_view utf8, std::uint64_t now_ms) const noexcept {
    const DmClipboardOutgoingCheck c =
        dm_platform_clipboard_guard_evaluate_local_change(
            handle_, cabi_detail::to_slice(utf8), now_ms);
    return ClipboardOutgoingCheck{
        static_cast<ClipboardOutgoingDecision>(c.decision), c.content_hash32,
        c.utf8_bytes};
  }
  [[nodiscard]] std::uint64_t suppression_window_ms() const noexcept {
    return dm_platform_clipboard_guard_suppression_window_ms(handle_);
  }
  [[nodiscard]] std::uint32_t last_remote_hash32() const noexcept {
    return dm_platform_clipboard_guard_last_remote_hash32(handle_);
  }

 private:
  DmClipboardLoopGuard* handle_{nullptr};
};

}  // namespace deskmate::platform
