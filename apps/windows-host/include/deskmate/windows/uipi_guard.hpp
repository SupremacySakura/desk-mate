#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>

namespace deskmate::windows {

struct UipiPromptView {
  bool visible{false};
  std::string title;
  std::string detail;
  std::string target_name;
};

namespace detail {

[[nodiscard]] inline std::string ascii_lower(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (unsigned char ch : input) {
    out.push_back(static_cast<char>(std::tolower(ch)));
  }
  return out;
}

[[nodiscard]] inline std::string trim_ascii(std::string_view input) {
  std::size_t begin = 0;
  while (begin < input.size() &&
         std::isspace(static_cast<unsigned char>(input[begin])) != 0) {
    ++begin;
  }
  std::size_t end = input.size();
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(input[end - 1])) != 0) {
    --end;
  }
  return std::string(input.substr(begin, end - begin));
}

}  // namespace detail

// Returns true for benign Windows desktop/taskbar shell window classes that
// should never trigger an elevated-window UIPI warning banner.
[[nodiscard]] inline bool is_harmless_shell_window_class(
    std::string_view class_name) noexcept {
  constexpr std::array<std::string_view, 5> kHarmlessClasses = {
      "Progman",
      "WorkerW",
      "Shell_TrayWnd",
      "Shell_SecondaryTrayWnd",
      "NotifyIconOverflowWindow",
  };
  for (std::string_view candidate : kHarmlessClasses) {
    if (candidate.size() != class_name.size()) {
      continue;
    }
    bool match = true;
    for (std::size_t i = 0; i < candidate.size(); ++i) {
      if (std::tolower(static_cast<unsigned char>(candidate[i])) !=
          std::tolower(static_cast<unsigned char>(class_name[i]))) {
        match = false;
        break;
      }
    }
    if (match) {
      return true;
    }
  }
  return false;
}

// Pure C++ state machine managing UIPI elevated-window prompt visibility,
// probing throttle, session-scoped dismissal, and auto-expiration.
class UipiPromptState {
 public:
  static constexpr std::int64_t kDefaultProbeIntervalMs = 500;
  static constexpr std::int64_t kDefaultAutoExpireMs = 15000;
  static constexpr std::int64_t kDefaultNormalInputGraceMs = 4000;

  explicit UipiPromptState(
      bool self_elevated = false,
      std::int64_t probe_interval_ms = kDefaultProbeIntervalMs,
      std::int64_t auto_expire_ms = kDefaultAutoExpireMs,
      std::int64_t normal_input_grace_ms = kDefaultNormalInputGraceMs) noexcept
      : self_elevated_(self_elevated),
        probe_interval_ms_(probe_interval_ms > 0 ? probe_interval_ms
                                                 : kDefaultProbeIntervalMs),
        auto_expire_ms_(auto_expire_ms > 0 ? auto_expire_ms
                                           : kDefaultAutoExpireMs),
        normal_input_grace_ms_(normal_input_grace_ms >= 0
                                   ? normal_input_grace_ms
                                   : kDefaultNormalInputGraceMs) {}

  void set_self_elevated(bool elevated) noexcept {
    self_elevated_ = elevated;
    if (self_elevated_) {
      active_ = false;
      target_name_.clear();
    }
  }

  [[nodiscard]] bool self_elevated() const noexcept { return self_elevated_; }

  [[nodiscard]] bool should_probe_target(std::int64_t now_ms) noexcept {
    if (self_elevated_) {
      return false;
    }
    if (has_last_probe_ && now_ms >= last_probe_ms_ &&
        (now_ms - last_probe_ms_) < probe_interval_ms_) {
      return false;
    }
    has_last_probe_ = true;
    last_probe_ms_ = now_ms;
    return true;
  }

  bool report_blocked(std::string_view target_name, std::int64_t now_ms) {
    if (self_elevated_) {
      return false;
    }
    std::string normalized = detail::trim_ascii(target_name);
    std::string dismiss_key = detail::ascii_lower(normalized);
    if (dismissed_targets_.count(dismiss_key) > 0) {
      return false;
    }
    active_ = true;
    target_name_ = std::move(normalized);
    last_blocked_ms_ = now_ms;
    return true;
  }

  bool report_normal_input(std::int64_t now_ms) noexcept {
    if (!active_) {
      return false;
    }
    if (now_ms < last_blocked_ms_ ||
        (now_ms - last_blocked_ms_) < normal_input_grace_ms_) {
      return false;
    }
    active_ = false;
    target_name_.clear();
    return true;
  }

  bool tick(std::int64_t now_ms) noexcept {
    if (!active_) {
      return false;
    }
    if (now_ms >= last_blocked_ms_ &&
        (now_ms - last_blocked_ms_) >= auto_expire_ms_) {
      active_ = false;
      target_name_.clear();
      return true;
    }
    return false;
  }

  void dismiss() {
    if (!active_) {
      return;
    }
    dismissed_targets_.insert(detail::ascii_lower(target_name_));
    active_ = false;
    target_name_.clear();
  }

  void reset_session() {
    active_ = false;
    target_name_.clear();
    dismissed_targets_.clear();
    has_last_probe_ = false;
    last_probe_ms_ = 0;
    last_blocked_ms_ = 0;
  }

  [[nodiscard]] bool active() const noexcept {
    return active_ && !self_elevated_;
  }

  [[nodiscard]] std::string blocked_target() const {
    return active() ? target_name_ : std::string{};
  }

  [[nodiscard]] UipiPromptView view() const {
    UipiPromptView out;
    if (!active()) {
      return out;
    }
    out.visible = true;
    out.target_name = target_name_;
    if (!target_name_.empty()) {
      out.title = "「" + target_name_ +
                  "」以管理员身份运行，触控/键鼠输入被系统拦截";
    } else {
      out.title = "检测到管理员权限窗口拦截触控 / 键鼠输入";
    }
    out.detail =
        "Windows UIPI 限制普通程序向管理员窗口注入输入，"
        "以管理员身份重启桌伴副屏即可恢复操作。";
    return out;
  }

 private:
  bool self_elevated_{false};
  std::int64_t probe_interval_ms_{kDefaultProbeIntervalMs};
  std::int64_t auto_expire_ms_{kDefaultAutoExpireMs};
  std::int64_t normal_input_grace_ms_{kDefaultNormalInputGraceMs};
  bool active_{false};
  std::string target_name_;
  std::int64_t last_blocked_ms_{0};
  bool has_last_probe_{false};
  std::int64_t last_probe_ms_{0};
  std::set<std::string> dismissed_targets_;
};

// Queries whether the current Windows process token is elevated.
// Always returns false on non-Windows hosts.
[[nodiscard]] bool is_current_process_elevated() noexcept;

}  // namespace deskmate::windows
