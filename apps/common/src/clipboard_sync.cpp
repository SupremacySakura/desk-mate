#include "deskmate/platform/clipboard_sync.hpp"

namespace deskmate::platform {

ClipboardLoopGuard::ClipboardLoopGuard(
    std::uint64_t suppression_window_ms) noexcept
    : suppression_window_ms_(suppression_window_ms) {}

void ClipboardLoopGuard::reset() noexcept {
  std::lock_guard lock(mutex_);
  has_remote_write_ = false;
  last_remote_hash32_ = 0;
  last_remote_write_ms_ = 0;
}

void ClipboardLoopGuard::record_remote_write(std::string_view utf8,
                                             std::uint64_t now_ms) noexcept {
  if (utf8.empty()) {
    return;
  }
  record_remote_write_hash(deskmate::protocol::fnv1a_32(utf8), now_ms);
}

void ClipboardLoopGuard::record_remote_write_hash(
    std::uint32_t content_hash32, std::uint64_t now_ms) noexcept {
  std::lock_guard lock(mutex_);
  has_remote_write_ = true;
  last_remote_hash32_ = content_hash32;
  last_remote_write_ms_ = now_ms;
}

ClipboardOutgoingCheck ClipboardLoopGuard::evaluate_local_change(
    std::string_view utf8, std::uint64_t now_ms) const noexcept {
  ClipboardOutgoingCheck result{};
  result.utf8_bytes = utf8.size();
  if (utf8.empty()) {
    result.decision = ClipboardOutgoingDecision::IgnoreEmpty;
    return result;
  }
  if (utf8.size() > deskmate::protocol::kClipboardMaxUtf8Bytes) {
    result.decision = ClipboardOutgoingDecision::TooLarge;
    return result;
  }
  if (!deskmate::protocol::is_valid_utf8(utf8)) {
    result.decision = ClipboardOutgoingDecision::InvalidUtf8;
    return result;
  }

  const std::uint32_t hash = deskmate::protocol::fnv1a_32(utf8);
  result.content_hash32 = hash;

  std::lock_guard lock(mutex_);
  if (has_remote_write_ && hash == last_remote_hash32_ &&
      now_ms >= last_remote_write_ms_ &&
      (now_ms - last_remote_write_ms_) < suppression_window_ms_) {
    result.decision = ClipboardOutgoingDecision::SuppressLoop;
    return result;
  }

  result.decision = ClipboardOutgoingDecision::Send;
  return result;
}

std::uint32_t ClipboardLoopGuard::last_remote_hash32() const noexcept {
  std::lock_guard lock(mutex_);
  return last_remote_hash32_;
}

}  // namespace deskmate::platform
