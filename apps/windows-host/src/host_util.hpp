#pragma once

#include "deskmate/windows/multi_finger_gesture.hpp"
#include "deskmate_desktop_core.h"

#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#endif

namespace deskmate::windows::host_util {

inline std::string_view trim_sv(std::string_view sv) noexcept {
  while (!sv.empty() &&
         std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() &&
         std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
    sv.remove_suffix(1);
  }
  return sv;
}

inline std::int32_t to_dm_mode(MultiFingerGestureMode mode) noexcept {
  switch (mode) {
    case MultiFingerGestureMode::ThreeOrFourFingers:
      return DM_GESTURE_MODE_THREE_OR_FOUR;
    case MultiFingerGestureMode::ThreeFingers:
      return DM_GESTURE_MODE_THREE_ONLY;
    case MultiFingerGestureMode::FourFingers:
      return DM_GESTURE_MODE_FOUR_ONLY;
  }
  return DM_GESTURE_MODE_THREE_OR_FOUR;
}

inline std::uint64_t seconds_to_us(double seconds) noexcept {
  if (!std::isfinite(seconds) || seconds <= 0.0) {
    return 0;
  }
  return static_cast<std::uint64_t>(std::llround(seconds * 1.0e6));
}

#ifdef _WIN32
inline std::string wide_to_utf8_cstr(const wchar_t* text) {
  if (text == nullptr || text[0] == L'\0') {
    return {};
  }
  const int needed =
      WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  if (needed <= 1) {
    return {};
  }
  std::string out(static_cast<std::size_t>(needed - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), needed, nullptr,
                      nullptr);
  return out;
}

inline std::wstring utf8_to_wide_cstr(const std::string& text) {
  if (text.empty()) {
    return {};
  }
  const int needed =
      MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
  if (needed <= 1) {
    return {};
  }
  std::wstring out(static_cast<std::size_t>(needed - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, out.data(), needed);
  return out;
}
#endif

}  // namespace deskmate::windows::host_util
