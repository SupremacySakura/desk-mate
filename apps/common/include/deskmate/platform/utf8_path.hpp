#pragma once

#include <filesystem>
#include <limits>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace deskmate::platform {

// Converts a UTF-8 file path string into std::filesystem::path without going
// through the Windows active ANSI code page (e.g. CP936). On Windows, falls
// back to CP_ACP only if the input is not valid UTF-8.
[[nodiscard]] inline std::filesystem::path utf8_to_fs_path(
    std::string_view path) {
  if (path.empty()) {
    return {};
  }
#ifdef _WIN32
  if (path.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return {};
  }
  const int src_len = static_cast<int>(path.size());
  int wide_len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(),
                                     src_len, nullptr, 0);
  UINT codepage = CP_UTF8;
  DWORD flags = MB_ERR_INVALID_CHARS;
  if (wide_len <= 0) {
    codepage = CP_ACP;
    flags = 0;
    wide_len = MultiByteToWideChar(codepage, flags, path.data(), src_len,
                                   nullptr, 0);
    if (wide_len <= 0) {
      return {};
    }
  }
  std::wstring wide(static_cast<std::size_t>(wide_len), L'\0');
  const int written = MultiByteToWideChar(codepage, flags, path.data(), src_len,
                                          wide.data(), wide_len);
  if (written <= 0) {
    return {};
  }
  wide.resize(static_cast<std::size_t>(written));
  return std::filesystem::path(std::move(wide));
#else
  return std::filesystem::path(path);
#endif
}

// Converts std::filesystem::path into a UTF-8 std::string without going
// through the Windows active ANSI code page (std::filesystem::path::string()
// converts via CP_ACP and can mangle or throw on non-ASCII paths).
[[nodiscard]] inline std::string fs_path_to_utf8(
    const std::filesystem::path& path) {
  if (path.empty()) {
    return {};
  }
#ifdef _WIN32
  const std::wstring& wide = path.native();
  if (wide.empty() ||
      wide.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return {};
  }
  const int src_len = static_cast<int>(wide.size());
  const int utf8_len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), src_len,
                                           nullptr, 0, nullptr, nullptr);
  if (utf8_len <= 0) {
    return {};
  }
  std::string utf8(static_cast<std::size_t>(utf8_len), '\0');
  const int written = WideCharToMultiByte(
      CP_UTF8, 0, wide.data(), src_len, utf8.data(), utf8_len, nullptr, nullptr);
  if (written <= 0) {
    return {};
  }
  utf8.resize(static_cast<std::size_t>(written));
  return utf8;
#else
  return path.string();
#endif
}

// Appends a UTF-8 / ASCII suffix (such as ".tmp") to a filesystem path
// without round-tripping through std::filesystem::path::string().
[[nodiscard]] inline std::filesystem::path append_fs_suffix(
    const std::filesystem::path& path, std::string_view suffix) {
  std::filesystem::path out = path;
  out += utf8_to_fs_path(suffix);
  return out;
}

}  // namespace deskmate::platform
