#include "deskmate/windows/updater.hpp"

#include "deskmate/platform/update_crypto.hpp"
#include "deskmate/platform/update_manifest.hpp"
#include "deskmate/platform/utf8_path.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
#ifndef WINHTTP_OPTION_REDIRECT_POLICY
#define WINHTTP_OPTION_REDIRECT_POLICY 88
#endif
#ifndef WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS
#define WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS 2
#endif
#else
#include <cerrno>
#include <csignal>
#endif

namespace deskmate::windows {
namespace {

std::string to_lower_ascii_str(std::string s) {
  for (char& ch : s) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return s;
}

#ifndef _WIN32
bool starts_with_str(const std::string& s, const char* prefix) {
  const std::size_t len = std::strlen(prefix);
  return s.size() >= len && s.compare(0, len, prefix) == 0;
}
#endif

bool ends_with_str(const std::string& s, const char* suffix) {
  const std::size_t len = std::strlen(suffix);
  return s.size() >= len && s.compare(s.size() - len, len, suffix) == 0;
}

#ifdef _WIN32
std::string wide_to_utf8_early(const std::wstring& text) {
  if (text.empty()) {
    return {};
  }
  const int needed = WideCharToMultiByte(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
      nullptr, nullptr);
  if (needed <= 0) {
    return {};
  }
  std::string out(static_cast<std::size_t>(needed), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), needed, nullptr, nullptr);
  return out;
}

std::wstring to_lower_ascii_wstr(std::wstring s) {
  for (wchar_t& ch : s) {
    if (ch >= L'A' && ch <= L'Z') {
      ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
  }
  return s;
}

bool starts_with_wstr(std::wstring_view s, std::wstring_view prefix) {
  return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

bool ends_with_wstr(std::wstring_view s, std::wstring_view suffix) {
  return s.size() >= suffix.size() &&
         s.substr(s.size() - suffix.size()) == suffix;
}

bool is_legacy_app_dir_filename(const std::filesystem::path& filename) {
  const std::wstring lower_name = to_lower_ascii_wstr(filename.native());
  if ((starts_with_wstr(lower_name, L"deskmate") ||
       starts_with_wstr(lower_name, L"\u684C\u4F34\u526F\u5C4F")) &&
      (ends_with_wstr(lower_name, L".old") ||
       ends_with_wstr(lower_name, L".bak"))) {
    return true;
  }
  if (starts_with_wstr(lower_name, L"deskmatehost-v") &&
      ends_with_wstr(lower_name, L".exe")) {
    return true;
  }
  if ((starts_with_wstr(lower_name, L"deskmate-v") &&
       lower_name.find(L"-windows-") != std::wstring::npos &&
       ends_with_wstr(lower_name, L".zip")) ||
      (starts_with_wstr(lower_name, L"deskmate-windows-host-") &&
       ends_with_wstr(lower_name, L".zip"))) {
    return true;
  }
  return false;
}

bool parse_update_temp_dir_pid(const std::filesystem::path& filename,
                               std::uint32_t& pid_out) {
  pid_out = 0;
  constexpr std::wstring_view kPrefix = L"DeskMateUpdate-";
  const std::wstring& native_name = filename.native();
  if (!starts_with_wstr(native_name, kPrefix)) {
    return false;
  }
  const std::wstring_view suffix =
      std::wstring_view(native_name).substr(kPrefix.size());
  // Only accept a non-empty pure decimal non-zero uint32 PID; empty,
  // non-numeric, zero, or overflowing suffixes must never be deleted.
  if (suffix.empty()) {
    return false;
  }
  std::uint64_t parsed = 0;
  for (wchar_t ch : suffix) {
    if (ch < L'0' || ch > L'9') {
      return false;
    }
    parsed = parsed * 10ULL + static_cast<std::uint64_t>(ch - L'0');
    if (parsed > std::numeric_limits<std::uint32_t>::max()) {
      return false;
    }
  }
  if (parsed == 0) {
    return false;
  }
  pid_out = static_cast<std::uint32_t>(parsed);
  return true;
}

std::string path_to_utf8(const std::filesystem::path& path) {
  return wide_to_utf8_early(path.native());
}
#else
bool is_legacy_app_dir_filename(const std::filesystem::path& filename) {
  const std::string lower_name = to_lower_ascii_str(filename.string());
  if ((starts_with_str(lower_name, "deskmate") ||
       starts_with_str(lower_name, "桌伴副屏")) &&
      (ends_with_str(lower_name, ".old") || ends_with_str(lower_name, ".bak"))) {
    return true;
  }
  if (starts_with_str(lower_name, "deskmatehost-v") &&
      ends_with_str(lower_name, ".exe")) {
    return true;
  }
  if ((starts_with_str(lower_name, "deskmate-v") &&
       lower_name.find("-windows-") != std::string::npos &&
       ends_with_str(lower_name, ".zip")) ||
      (starts_with_str(lower_name, "deskmate-windows-host-") &&
       ends_with_str(lower_name, ".zip"))) {
    return true;
  }
  return false;
}

bool parse_update_temp_dir_pid(const std::filesystem::path& filename,
                               std::uint32_t& pid_out) {
  pid_out = 0;
  constexpr std::string_view kPrefix = "DeskMateUpdate-";
  const std::string fname = filename.string();
  if (fname.size() < kPrefix.size() ||
      fname.compare(0, kPrefix.size(), kPrefix) != 0) {
    return false;
  }
  const std::string_view suffix =
      std::string_view(fname).substr(kPrefix.size());
  if (suffix.empty()) {
    return false;
  }
  std::uint64_t parsed = 0;
  for (char ch : suffix) {
    if (ch < '0' || ch > '9') {
      return false;
    }
    parsed = parsed * 10ULL + static_cast<std::uint64_t>(ch - '0');
    if (parsed > std::numeric_limits<std::uint32_t>::max()) {
      return false;
    }
  }
  if (parsed == 0) {
    return false;
  }
  pid_out = static_cast<std::uint32_t>(parsed);
  return true;
}

std::string path_to_utf8(const std::filesystem::path& path) {
  return path.string();
}
#endif

std::uint64_t directory_size_bytes(const std::filesystem::path& dir) {
  std::uint64_t total = 0;
  try {
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(
        dir, std::filesystem::directory_options::skip_permission_denied, ec);
    const std::filesystem::recursive_directory_iterator end;
    if (ec) {
      return 0;
    }
    while (it != end) {
      std::error_code entry_ec;
      if (it->is_regular_file(entry_ec) && !entry_ec) {
        const auto sz = it->file_size(entry_ec);
        if (!entry_ec) {
          total += sz;
        }
      }
      it.increment(ec);
      if (ec) {
        break;
      }
    }
  } catch (const std::exception&) {
    return total;
  }
  return total;
}

UpdateProcessState query_process_state_os(std::uint32_t pid) {
  if (pid == 0) {
    return UpdateProcessState::Unknown;
  }
#ifdef _WIN32
  HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (proc == nullptr) {
    // Only ERROR_INVALID_PARAMETER confirms the PID no longer exists; access
    // denied or any other error leaves liveness unknown and must skip deletion.
    return GetLastError() == ERROR_INVALID_PARAMETER
               ? UpdateProcessState::Exited
               : UpdateProcessState::Unknown;
  }
  const DWORD wait = WaitForSingleObject(proc, 0);
  CloseHandle(proc);
  if (wait == WAIT_OBJECT_0) {
    return UpdateProcessState::Exited;
  }
  if (wait == WAIT_TIMEOUT) {
    return UpdateProcessState::Alive;
  }
  return UpdateProcessState::Unknown;
#else
  if (::kill(static_cast<pid_t>(pid), 0) == 0) {
    return UpdateProcessState::Alive;
  }
  return errno == ESRCH ? UpdateProcessState::Exited
                        : UpdateProcessState::Unknown;
#endif
}

std::string format_bytes_human(std::uint64_t bytes) {
  char buf[32]{};
  if (bytes >= 1024ULL * 1024ULL) {
    std::snprintf(buf, sizeof(buf), "%.1f MB",
                  static_cast<double>(bytes) / (1024.0 * 1024.0));
  } else if (bytes >= 1024ULL) {
    std::snprintf(buf, sizeof(buf), "%.1f KB",
                  static_cast<double>(bytes) / 1024.0);
  } else {
    std::snprintf(buf, sizeof(buf), "%llu B",
                  static_cast<unsigned long long>(bytes));
  }
  return std::string(buf);
}

#ifdef _WIN32

inline constexpr const char* kWindowsPlatformKey = "windows-x64";

std::wstring utf8_to_wide(const std::string& text) {
  if (text.empty()) {
    return {};
  }
  const int needed = MultiByteToWideChar(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  if (needed <= 0) {
    return {};
  }
  std::wstring out(static_cast<std::size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), needed);
  return out;
}

std::string wide_to_utf8(const std::wstring& text) {
  if (text.empty()) {
    return {};
  }
  const int needed = WideCharToMultiByte(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
      nullptr, nullptr);
  if (needed <= 0) {
    return {};
  }
  std::string out(static_cast<std::size_t>(needed), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), needed, nullptr, nullptr);
  return out;
}

struct ScopedHInternet {
  HINTERNET handle{nullptr};
  ScopedHInternet() = default;
  explicit ScopedHInternet(HINTERNET h) : handle(h) {}
  ~ScopedHInternet() {
    if (handle != nullptr) {
      WinHttpCloseHandle(handle);
    }
  }
  ScopedHInternet(const ScopedHInternet&) = delete;
  ScopedHInternet& operator=(const ScopedHInternet&) = delete;
};

bool winhttp_get(
    const std::string& url_utf8,
    const std::function<bool(const std::uint8_t*, std::size_t, std::uint64_t)>&
        on_chunk,
    std::string& error) {
  const std::wstring url_w = utf8_to_wide(url_utf8);
  if (url_w.empty()) {
    error = "更新地址无效";
    return false;
  }

  URL_COMPONENTS uc{};
  uc.dwStructSize = sizeof(uc);
  wchar_t host[256]{};
  wchar_t path[2048]{};
  uc.lpszHostName = host;
  uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
  uc.lpszUrlPath = path;
  uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
  if (!WinHttpCrackUrl(url_w.c_str(), static_cast<DWORD>(url_w.size()), 0,
                       &uc)) {
    error = "无法解析更新 URL (err=" + std::to_string(GetLastError()) + ")";
    return false;
  }

  const std::wstring ua =
      utf8_to_wide(std::string("DeskMate-Windows-Host/") + kWindowsHostVersion);
  ScopedHInternet session(WinHttpOpen(
      ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
      WINHTTP_NO_PROXY_BYPASS, 0));
  if (session.handle == nullptr) {
    session.handle = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                 WINHTTP_NO_PROXY_NAME,
                                 WINHTTP_NO_PROXY_BYPASS, 0);
  }
  if (session.handle == nullptr) {
    error = "初始化 WinHTTP 会话失败 (err=" + std::to_string(GetLastError()) +
            ")";
    return false;
  }

  WinHttpSetTimeouts(session.handle, 15000, 15000, 15000, 30000);

  ScopedHInternet connect(
      WinHttpConnect(session.handle, host, uc.nPort, 0));
  if (connect.handle == nullptr) {
    error = "连接服务器失败 (err=" + std::to_string(GetLastError()) + ")";
    return false;
  }

  const DWORD flags =
      (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
  ScopedHInternet request(WinHttpOpenRequest(
      connect.handle, L"GET", path[0] != L'\0' ? path : L"/", nullptr,
      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
  if (request.handle == nullptr) {
    error = "创建 HTTP 请求失败 (err=" + std::to_string(GetLastError()) + ")";
    return false;
  }

  DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
  WinHttpSetOption(request.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redir,
                   sizeof(redir));

  if (!WinHttpSendRequest(request.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                          WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(request.handle, nullptr)) {
    error = "请求 GitHub 失败 (err=" + std::to_string(GetLastError()) + ")";
    return false;
  }

  DWORD status_code = 0;
  DWORD status_size = sizeof(status_code);
  WinHttpQueryHeaders(
      request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
      WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size,
      WINHTTP_NO_HEADER_INDEX);
  if (status_code < 200 || status_code >= 300) {
    error = "服务器返回 HTTP " + std::to_string(status_code);
    return false;
  }

  std::uint64_t content_len = 0;
  wchar_t cl_buf[64]{};
  DWORD cl_size = sizeof(cl_buf);
  if (WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_CONTENT_LENGTH,
                          WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_size,
                          WINHTTP_NO_HEADER_INDEX)) {
    content_len = std::wcstoull(cl_buf, nullptr, 10);
  }

  std::array<std::uint8_t, 65536> buf{};
  for (;;) {
    DWORD avail = 0;
    if (!WinHttpQueryDataAvailable(request.handle, &avail)) {
      error = "读取网络响应失败 (err=" + std::to_string(GetLastError()) + ")";
      return false;
    }
    if (avail == 0) {
      break;
    }
    DWORD want =
        static_cast<DWORD>(std::min<std::size_t>(avail, buf.size()));
    DWORD read = 0;
    if (!WinHttpReadData(request.handle, buf.data(), want, &read)) {
      error = "下载数据中断 (err=" + std::to_string(GetLastError()) + ")";
      return false;
    }
    if (read == 0) {
      break;
    }
    if (!on_chunk(buf.data(), static_cast<std::size_t>(read), content_len)) {
      if (error.empty()) {
        error = "下载处理被中止";
      }
      return false;
    }
  }
  return true;
}

bool run_hidden_command(const std::wstring& cmdline, DWORD& exit_code) {
  std::wstring mutable_cmd = cmdline;
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
    return false;
  }
  WaitForSingleObject(pi.hProcess, 120000);
  GetExitCodeProcess(pi.hProcess, &exit_code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
}

std::wstring quote_arg(const std::wstring& arg) {
  std::wstring out = L"\"";
  std::size_t pending_backslashes = 0;
  for (wchar_t ch : arg) {
    if (ch == L'\\') {
      ++pending_backslashes;
    } else if (ch == L'"') {
      out.append(pending_backslashes * 2 + 1, L'\\');
      out.push_back(L'"');
      pending_backslashes = 0;
    } else {
      out.append(pending_backslashes, L'\\');
      out.push_back(ch);
      pending_backslashes = 0;
    }
  }
  out.append(pending_backslashes * 2, L'\\');
  out.push_back(L'"');
  return out;
}

bool extract_zip_archive(const std::filesystem::path& zip_path,
                         const std::filesystem::path& dest_dir,
                         std::string& error) {
  std::error_code ec;
  std::filesystem::create_directories(dest_dir, ec);

  wchar_t sys_dir[MAX_PATH]{};
  GetSystemDirectoryW(sys_dir, MAX_PATH);
  const std::filesystem::path tar_exe =
      std::filesystem::path(sys_dir) / L"tar.exe";

  DWORD exit_code = 1;
  if (std::filesystem::exists(tar_exe, ec)) {
    const std::wstring cmd = quote_arg(tar_exe.wstring()) + L" -xf " +
                             quote_arg(zip_path.wstring()) + L" -C " +
                             quote_arg(dest_dir.wstring());
    if (run_hidden_command(cmd, exit_code) && exit_code == 0) {
      return true;
    }
  }

  // Fallback to PowerShell Expand-Archive on older Windows 10 builds.
  const std::wstring ps_cmd =
      L"powershell.exe -NoProfile -NonInteractive -WindowStyle Hidden "
      L"-Command \"Expand-Archive -LiteralPath '" +
      zip_path.wstring() + L"' -DestinationPath '" + dest_dir.wstring() +
      L"' -Force\"";
  if (run_hidden_command(ps_cmd, exit_code) && exit_code == 0) {
    return true;
  }

  error = "解压更新压缩包失败 (exit=" + std::to_string(exit_code) + ")";
  return false;
}

std::filesystem::path find_extracted_exe(const std::filesystem::path& dir) {
  std::error_code ec;
  for (const wchar_t* name : {L"桌伴副屏.exe", L"DeskMateHost.exe"}) {
    const auto direct = dir / name;
    if (std::filesystem::is_regular_file(direct, ec)) {
      return direct;
    }
  }
  for (const auto& entry :
       std::filesystem::recursive_directory_iterator(dir, ec)) {
    if (!entry.is_regular_file(ec)) {
      continue;
    }
    const auto fname = entry.path().filename();
    if (fname == L"桌伴副屏.exe" || fname == L"DeskMateHost.exe") {
      return entry.path();
    }
  }
  return {};
}

bool validate_pe_executable(const std::filesystem::path& exe_path) {
  std::error_code ec;
  const auto sz = std::filesystem::file_size(exe_path, ec);
  if (ec || sz < 100ULL * 1024ULL) {
    return false;
  }
  std::ifstream in(exe_path, std::ios::binary);
  if (!in.is_open()) {
    return false;
  }
  char hdr[2]{};
  in.read(hdr, 2);
  return in.gcount() == 2 && hdr[0] == 'M' && hdr[1] == 'Z';
}

bool apply_extracted_update_to_dir(const std::filesystem::path& extract_dir,
                                   const std::filesystem::path& new_exe,
                                   const std::filesystem::path& install_dir,
                                   const std::filesystem::path& target_exe,
                                   const std::string& version,
                                   bool schedule_reboot_delete_backup,
                                   std::string& error_out) {
  const std::filesystem::path backup_exe(target_exe.wstring() + L".old");

  DeleteFileW(backup_exe.c_str());
  if (!MoveFileExW(target_exe.c_str(), backup_exe.c_str(),
                   MOVEFILE_REPLACE_EXISTING)) {
    error_out = "重命名当前程序失败 (err=" + std::to_string(GetLastError()) +
                ")；若位于系统受保护目录，请确认管理员权限。";
    return false;
  }
  if (!MoveFileExW(new_exe.c_str(), target_exe.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
    const DWORD move_err = GetLastError();
    MoveFileExW(backup_exe.c_str(), target_exe.c_str(),
                MOVEFILE_REPLACE_EXISTING);
    error_out = "写入新版 桌伴副屏.exe 失败 (err=" +
                std::to_string(move_err) + ")，已自动恢复原版本。";
    return false;
  }

  if (schedule_reboot_delete_backup) {
    (void)MoveFileExW(backup_exe.c_str(), nullptr,
                      MOVEFILE_DELAY_UNTIL_REBOOT);
  }

  // Best-effort sync of bundled third-party driver utilities (drivers/) so
  // in-place auto-updates also carry updated Parsec VDD / wdi-bind / Zadig.
  std::error_code drv_ec;
  const auto bundled_drivers = extract_dir / L"drivers";
  if (std::filesystem::is_directory(bundled_drivers, drv_ec)) {
    const auto target_drivers = install_dir / L"drivers";
    std::filesystem::create_directories(target_drivers, drv_ec);
    std::filesystem::copy(
        bundled_drivers, target_drivers,
        std::filesystem::copy_options::overwrite_existing |
            std::filesystem::copy_options::recursive,
        drv_ec);
  }

  (void)sync_installer_display_version(install_dir, version);
  return true;
}

std::string read_utf8_file_trimmed(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in.is_open()) {
    return {};
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  std::string text = ss.str();
  while (!text.empty() &&
         std::isspace(static_cast<unsigned char>(text.back())) != 0) {
    text.pop_back();
  }
  while (!text.empty() &&
         std::isspace(static_cast<unsigned char>(text.front())) != 0) {
    text.erase(text.begin());
  }
  return text;
}

void write_utf8_file_best_effort(const std::filesystem::path& path,
                                 const std::string& content) {
  if (path.empty()) {
    return;
  }
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (out.is_open()) {
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
  }
}

#endif  // _WIN32

}  // namespace

UpdateManager::~UpdateManager() = default;

void UpdateManager::set_preferences(bool auto_check,
                                    std::string mirror_prefix) {
  std::lock_guard lock(mutex_);
  state_.auto_check_updates = auto_check;
  state_.mirror_prefix = std::move(mirror_prefix);
}

UpdateUiState UpdateManager::snapshot() const {
  std::lock_guard lock(mutex_);
  return state_;
}

void UpdateManager::check_for_updates(bool manual) {
  std::string mirror;
  {
    std::lock_guard lock(mutex_);
    if (state_.phase == UpdatePhase::Checking ||
        state_.phase == UpdatePhase::Downloading ||
        state_.phase == UpdatePhase::Verifying ||
        state_.phase == UpdatePhase::Installing) {
      return;
    }
    state_.phase = UpdatePhase::Checking;
    state_.error_message.clear();
    state_.status_text = "正在从 GitHub 检查最新版本...";
    mirror = state_.mirror_prefix;
  }

  std::thread([this, manual, mirror]() {
#ifndef _WIN32
    (void)mirror;
    std::lock_guard lock(mutex_);
    if (!manual) {
      state_.phase = UpdatePhase::Idle;
      state_.status_text = "点击检查更新以获取最新版本";
    } else {
      state_.phase = UpdatePhase::UpToDate;
      state_.status_text =
          std::string("已是最新版本 (v") + kWindowsHostVersion + ")";
    }
#else
    const std::string manifest_url = deskmate::platform::apply_mirror_prefix(
        deskmate::platform::kDefaultUpdateManifestUrl, mirror);
    std::string body;
    std::string err;
    constexpr std::size_t kMaxManifestBytes = 1024U * 1024U;
    const bool ok = winhttp_get(
        manifest_url,
        [&](const std::uint8_t* data, std::size_t len, std::uint64_t) {
          if (body.size() + len > kMaxManifestBytes) {
            err = "更新清单体积过大";
            return false;
          }
          body.append(reinterpret_cast<const char*>(data), len);
          return true;
        },
        err);

    if (!ok) {
      std::lock_guard lock(mutex_);
      if (!manual && state_.phase == UpdatePhase::Checking) {
        state_.phase = UpdatePhase::Idle;
        state_.status_text = "自动检查失败，可稍后手动重试";
        state_.error_message.clear();
      } else {
        state_.phase = UpdatePhase::Failed;
        state_.status_text = "检查更新失败";
        state_.error_message = err;
      }
      return;
    }

    deskmate::platform::UpdateManifest manifest;
    std::string parse_err;
    if (!deskmate::platform::parse_update_manifest(body, kWindowsPlatformKey,
                                                   manifest, parse_err)) {
      std::lock_guard lock(mutex_);
      state_.phase = manual ? UpdatePhase::Failed : UpdatePhase::Idle;
      state_.status_text = manual ? "解析更新清单失败" : "点击检查更新以获取最新版本";
      state_.error_message = manual ? parse_err : std::string{};
      return;
    }

    if (!deskmate::platform::is_newer_version(manifest.version,
                                              kWindowsHostVersion)) {
      std::lock_guard lock(mutex_);
      pending_url_.clear();
      pending_sha256_.clear();
      pending_size_ = 0;
      pending_signature_.clear();
      state_.phase = UpdatePhase::UpToDate;
      state_.available_version.clear();
      state_.release_notes.clear();
      state_.release_url = manifest.release_url;
      state_.status_text =
          std::string("已是最新版本 (v") + kWindowsHostVersion + ")";
      state_.error_message.clear();
      return;
    }

    if (!manifest.artifact.has_value()) {
      std::lock_guard lock(mutex_);
      state_.phase = UpdatePhase::UpToDate;
      state_.available_version = manifest.version;
      state_.release_url = manifest.release_url;
      state_.status_text =
          "发现 v" + manifest.version + "，但暂未包含 windows-x64 安装包";
      state_.error_message.clear();
      return;
    }

    if (!deskmate::platform::verify_artifact_signature(
            manifest.version, kWindowsPlatformKey, *manifest.artifact)) {
      std::lock_guard lock(mutex_);
      state_.phase = UpdatePhase::Failed;
      state_.status_text = "更新清单签名校验失败";
      state_.error_message = "Ed25519 数字签名校验不通过，已拒绝此更新";
      return;
    }

    std::lock_guard lock(mutex_);
    pending_url_ = manifest.artifact->url;
    pending_sha256_ = manifest.artifact->sha256;
    pending_size_ = manifest.artifact->size;
    pending_signature_ = manifest.artifact->signature;
    state_.phase = UpdatePhase::Available;
    state_.available_version = manifest.version;
    state_.release_notes = manifest.notes;
    state_.release_url = manifest.release_url;
    state_.downloaded_bytes = 0;
    state_.total_bytes = manifest.artifact->size;
    state_.progress = 0.0;
    state_.status_text = "发现新版本 v" + manifest.version;
    state_.error_message.clear();
#endif
  }).detach();
}

void UpdateManager::download_and_install(
    std::function<void()> before_restart) {
  std::string version;
  std::string raw_url;
  std::string expected_sha;
  std::uint64_t expected_size = 0;
  std::string signature;
  std::string mirror;
  {
    std::lock_guard lock(mutex_);
    if (pending_url_.empty() || state_.available_version.empty() ||
        state_.phase == UpdatePhase::Downloading ||
        state_.phase == UpdatePhase::Verifying ||
        state_.phase == UpdatePhase::Installing) {
      return;
    }
    version = state_.available_version;
    raw_url = pending_url_;
    expected_sha = pending_sha256_;
    expected_size = pending_size_;
    signature = pending_signature_;
    mirror = state_.mirror_prefix;

    state_.phase = UpdatePhase::Downloading;
    state_.downloaded_bytes = 0;
    state_.total_bytes = expected_size;
    state_.progress = 0.0;
    state_.error_message.clear();
    state_.status_text = "正在下载 v" + version + "...";
  }

  std::thread([this, version, raw_url, expected_sha, expected_size, signature,
               mirror, before_restart = std::move(before_restart)]() {
#ifndef _WIN32
    (void)version;
    (void)raw_url;
    (void)expected_sha;
    (void)expected_size;
    (void)signature;
    (void)mirror;
    (void)before_restart;
    std::lock_guard lock(mutex_);
    state_.phase = UpdatePhase::Failed;
    state_.status_text = "仅 Windows 端支持原地更新";
#else
    std::error_code ec;
    const std::filesystem::path work_dir =
        std::filesystem::temp_directory_path(ec) /
        (L"DeskMateUpdate-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::remove_all(work_dir, ec);
    std::filesystem::create_directories(work_dir, ec);

    const auto fail_with = [&](const std::string& msg) {
      std::error_code rm_ec;
      std::filesystem::remove_all(work_dir, rm_ec);
      std::lock_guard lock(mutex_);
      state_.phase = UpdatePhase::Failed;
      state_.status_text = "安装更新失败";
      state_.error_message = msg;
    };

    const std::filesystem::path zip_path = work_dir / L"update.zip";
    std::ofstream out_file(zip_path, std::ios::binary | std::ios::trunc);
    if (!out_file.is_open()) {
      fail_with("无法在临时目录创建更新文件");
      return;
    }

    const std::string dl_url =
        deskmate::platform::apply_mirror_prefix(raw_url, mirror);
    std::string err;
    std::uint64_t written = 0;
    auto last_ui = std::chrono::steady_clock::now();
    const bool dl_ok = winhttp_get(
        dl_url,
        [&](const std::uint8_t* data, std::size_t len,
            std::uint64_t content_len) {
          if (written + len > deskmate::platform::kMaxUpdateArtifactBytes) {
            err = "安装包大小超过安全限制";
            return false;
          }
          out_file.write(reinterpret_cast<const char*>(data),
                         static_cast<std::streamsize>(len));
          if (!out_file.good()) {
            err = "写入更新临时文件失败";
            return false;
          }
          written += static_cast<std::uint64_t>(len);
          const auto now = std::chrono::steady_clock::now();
          if (now - last_ui >= std::chrono::milliseconds(100)) {
            last_ui = now;
            const std::uint64_t total =
                expected_size > 0 ? expected_size : content_len;
            const double prog =
                total > 0
                    ? std::min(1.0, static_cast<double>(written) /
                                        static_cast<double>(total))
                    : 0.0;
            const int pct = static_cast<int>(std::lround(prog * 100.0));
            std::lock_guard lock(mutex_);
            state_.downloaded_bytes = written;
            state_.total_bytes = total;
            state_.progress = prog;
            state_.status_text = "正在下载更新 (" + std::to_string(pct) + "%)...";
          }
          return true;
        },
        err);
    out_file.close();
    if (!dl_ok) {
      fail_with(err);
      return;
    }

    {
      std::lock_guard lock(mutex_);
      state_.phase = UpdatePhase::Verifying;
      state_.progress = 1.0;
      state_.downloaded_bytes = written;
      state_.status_text = "正在校验 SHA-256 与 Ed25519 签名...";
    }

    std::array<std::uint8_t, 32> actual_hash{};
    std::uint64_t actual_size = 0;
    if (!deskmate::platform::sha256_file(wide_to_utf8(zip_path.wstring()),
                                         actual_hash, actual_size)) {
      fail_with("读取已下载安装包计算哈希失败");
      return;
    }
    const std::string actual_sha_hex =
        deskmate::platform::hex_encode(actual_hash);
    deskmate::platform::UpdateArtifact downloaded_art{
        raw_url, expected_sha, expected_size, signature};
    if (actual_size != expected_size || actual_sha_hex != expected_sha ||
        !deskmate::platform::verify_artifact_signature(
            version, kWindowsPlatformKey, downloaded_art)) {
      fail_with("下载文件 SHA-256 或 Ed25519 数字签名校验失败，已中止替换");
      return;
    }

    {
      std::lock_guard lock(mutex_);
      state_.phase = UpdatePhase::Installing;
      state_.status_text = "正在解压并原地替换程序...";
    }

    const std::filesystem::path extract_dir = work_dir / L"extracted";
    if (!extract_zip_archive(zip_path, extract_dir, err)) {
      fail_with(err);
      return;
    }
    const std::filesystem::path new_exe = find_extracted_exe(extract_dir);
    if (new_exe.empty() || !validate_pe_executable(new_exe)) {
      fail_with("更新包中未找到有效的 桌伴副屏.exe");
      return;
    }

    wchar_t exe_buf[MAX_PATH]{};
    const DWORD exe_len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    if (exe_len == 0 || exe_len >= MAX_PATH) {
      fail_with("获取当前可执行文件路径失败");
      return;
    }
    const std::filesystem::path current_exe(exe_buf);
    const std::filesystem::path install_dir = current_exe.parent_path();
    const std::filesystem::path backup_exe(std::wstring(exe_buf) + L".old");
    const bool dir_writable = is_directory_writable(install_dir);
    const bool registry_needs_elevation =
        installer_registry_requires_elevation(install_dir, version);
    const bool need_elevation = !dir_writable || registry_needs_elevation;

    if (!need_elevation) {
      // Gracefully release USB links & Parsec VDD virtual displays before swap.
      if (before_restart) {
        before_restart();
      }
      std::string swap_err;
      if (!apply_extracted_update_to_dir(extract_dir, new_exe, install_dir,
                                         current_exe, version, false,
                                         swap_err)) {
        fail_with(swap_err);
        return;
      }
    } else {
      {
        std::lock_guard lock(mutex_);
        state_.status_text =
            dir_writable ? "正在请求管理员权限以同步系统应用版本号..."
                         : "正在请求管理员权限以更新安装目录...";
      }
      const std::filesystem::path error_file = work_dir / L"apply-error.txt";
      std::filesystem::remove(error_file, ec);

      const std::wstring params =
          L"--apply-update --src " + quote_arg(extract_dir.wstring()) +
          L" --dst " + quote_arg(install_dir.wstring()) + L" --version " +
          quote_arg(utf8_to_wide(version)) + L" --wait-pid 0 --error-file " +
          quote_arg(error_file.wstring());

      SHELLEXECUTEINFOW sei{};
      sei.cbSize = sizeof(sei);
      sei.fMask = SEE_MASK_NOCLOSEPROCESS;
      sei.lpVerb = L"runas";
      sei.lpFile = current_exe.c_str();
      sei.lpParameters = params.c_str();
      sei.lpDirectory = install_dir.c_str();
      sei.nShow = SW_HIDE;

      if (!ShellExecuteExW(&sei)) {
        const DWORD shell_err = GetLastError();
        if (shell_err == ERROR_CANCELLED) {
          fail_with(
              dir_writable
                  ? "已取消管理员权限授权，无法同步系统应用版本号，当前版本保持不变；如需完成更新，请重新点击「立即更新」并允许授权。"
                  : "已取消管理员权限授权，当前版本保持不变；如需完成更新，请重新点击「立即更新」并允许授权。");
        } else {
          fail_with(
              (dir_writable ? "无法请求管理员权限以同步系统应用版本号 (err="
                            : "无法请求管理员权限以更新受保护目录 (err=") +
              std::to_string(shell_err) + ")，当前版本保持不变。");
        }
        return;
      }

      DWORD child_exit = 1;
      if (sei.hProcess != nullptr) {
        const DWORD wait_rc = WaitForSingleObject(sei.hProcess, 120000);
        if (wait_rc == WAIT_TIMEOUT) {
          TerminateProcess(sei.hProcess, 1);
          CloseHandle(sei.hProcess);
          fail_with("提权更新进程超时，当前版本未完整替换，请重试或使用安装器覆盖安装。");
          return;
        }
        (void)GetExitCodeProcess(sei.hProcess, &child_exit);
        CloseHandle(sei.hProcess);
      }

      if (child_exit != 0) {
        const std::string child_err = read_utf8_file_trimmed(error_file);
        fail_with(child_err.empty()
                      ? ("提权更新失败 (exit=" + std::to_string(child_exit) +
                         ")，当前版本保持不变。")
                      : child_err);
        return;
      }

      // Only release USB links & Parsec VDD virtual displays once the
      // elevated child succeeded, right before launching the updated binary.
      if (before_restart) {
        before_restart();
      }
    }

    // Launch the updated executable from the UN-ELEVATED original process so
    // the restarted GUI keeps standard user privileges.
    const std::wstring self_pid_str = std::to_wstring(GetCurrentProcessId());
    const std::wstring relaunch_cmd =
        quote_arg(current_exe.wstring()) + L" --wait-for-pid " + self_pid_str +
        L" --cleanup-old " + quote_arg(backup_exe.wstring()) +
        L" --cleanup-pid " + self_pid_str;
    std::wstring mutable_relaunch = relaunch_cmd;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(current_exe.c_str(), mutable_relaunch.data(), nullptr,
                        nullptr, FALSE, 0, nullptr,
                        current_exe.parent_path().c_str(), &si, &pi)) {
      const DWORD launch_err = GetLastError();
      fail_with("已替换至 v" + version + "，但自动重启失败 (err=" +
                std::to_string(launch_err) + ")，请手动双击打开 桌伴副屏.exe。");
      return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    std::filesystem::remove_all(work_dir, ec);
    {
      std::lock_guard lock(mutex_);
      state_.status_text = "正在重启进入新版本...";
      state_.restart_requested = true;
    }
#endif
  }).detach();
}

void cleanup_old_executable_if_present(const std::string& explicit_old_path,
                                       std::uint32_t wait_pid,
                                       std::function<void()> on_done) {
#ifdef _WIN32
  std::wstring target = utf8_to_wide(explicit_old_path);
  wchar_t exe_buf[MAX_PATH]{};
  const DWORD len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
  const std::filesystem::path current_exe =
      (len > 0 && len < MAX_PATH) ? std::filesystem::path(exe_buf)
                                  : std::filesystem::path{};
  if (target.empty() && !current_exe.empty()) {
    target = current_exe.wstring() + L".old";
  }

  std::thread([target, current_exe, wait_pid,
               on_done = std::move(on_done)]() {
    try {
      if (wait_pid != 0) {
        HANDLE old_proc = OpenProcess(SYNCHRONIZE, FALSE, wait_pid);
        if (old_proc != nullptr) {
          WaitForSingleObject(old_proc, 15000);
          CloseHandle(old_proc);
        }
      }
      if (!target.empty()) {
        std::error_code ec;
        if (std::filesystem::exists(target, ec) && !ec) {
          for (int i = 0; i < 60; ++i) {
            if (DeleteFileW(target.c_str()) != FALSE) {
              break;
            }
            if (GetLastError() == ERROR_ACCESS_DENIED) {
              break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
          }
        }
      }
      if (!current_exe.empty()) {
        std::error_code ec;
        auto tmp = std::filesystem::temp_directory_path(ec);
        if (ec) {
          tmp.clear();
        }
        (void)cleanup_legacy_update_files_in_dirs(
            current_exe.parent_path(), current_exe, tmp, GetCurrentProcessId());
      }
    } catch (const std::exception& ex) {
      std::fprintf(stderr, "cleanup_old_executable_if_present failed: %s\n",
                   ex.what());
    } catch (...) {
      std::fprintf(stderr,
                   "cleanup_old_executable_if_present failed: unknown error\n");
    }
    if (on_done) {
      try {
        on_done();
      } catch (...) {
      }
    }
  }).detach();
#else
  (void)explicit_old_path;
  (void)wait_pid;
  if (on_done) {
    on_done();
  }
#endif
}

std::vector<LegacyUpdateArtifact> scan_legacy_update_files_in_dirs(
    const std::filesystem::path& app_dir,
    const std::filesystem::path& current_exe_path,
    const std::filesystem::path& temp_dir, std::uint32_t current_pid,
    const ProcessStateQueryFn& process_state_query) {
  std::vector<LegacyUpdateArtifact> found;
  try {
    std::error_code ec;

    std::filesystem::path canonical_cur;
    if (!current_exe_path.empty()) {
      canonical_cur = std::filesystem::weakly_canonical(current_exe_path, ec);
      if (ec) {
        canonical_cur = current_exe_path;
        ec.clear();
      }
    }

    if (!app_dir.empty() && std::filesystem::is_directory(app_dir, ec) && !ec) {
      std::filesystem::directory_iterator it(
          app_dir, std::filesystem::directory_options::skip_permission_denied,
          ec);
      const std::filesystem::directory_iterator end;
      while (!ec && it != end) {
        try {
          std::error_code entry_ec;
          const auto& entry_path = it->path();
          if (it->is_regular_file(entry_ec) && !entry_ec) {
            bool is_current = false;
            if (!canonical_cur.empty()) {
              std::error_code cmp_ec;
              auto cand = std::filesystem::weakly_canonical(entry_path, cmp_ec);
              if (cmp_ec) {
                cand = entry_path;
              }
              is_current = (cand == canonical_cur);
            }
            if (!is_current &&
                is_legacy_app_dir_filename(entry_path.filename())) {
              std::error_code sz_ec;
              const auto sz = it->file_size(sz_ec);
              found.push_back({entry_path, sz_ec ? 0ULL : sz, false});
            }
          }
        } catch (const std::exception&) {
          // Skip unreadable or vanishing entries without aborting the scan.
        }
        it.increment(ec);
      }
    }

    ec.clear();
    if (!temp_dir.empty() && std::filesystem::is_directory(temp_dir, ec) &&
        !ec) {
      std::filesystem::directory_iterator it(
          temp_dir, std::filesystem::directory_options::skip_permission_denied,
          ec);
      const std::filesystem::directory_iterator end;
      while (!ec && it != end) {
        try {
          std::error_code entry_ec;
          const auto& entry_path = it->path();
          if (it->is_directory(entry_ec) && !entry_ec) {
            std::uint32_t dir_pid = 0;
            if (parse_update_temp_dir_pid(entry_path.filename(), dir_pid)) {
              const bool is_self = (current_pid != 0 && dir_pid == current_pid);
              const UpdateProcessState proc_state =
                  is_self ? UpdateProcessState::Alive
                          : (process_state_query
                                 ? process_state_query(dir_pid)
                                 : query_process_state_os(dir_pid));
              if (proc_state == UpdateProcessState::Exited) {
                found.push_back(
                    {entry_path, directory_size_bytes(entry_path), true});
              }
            }
          }
        } catch (const std::exception&) {
          // Skip unreadable or vanishing entries without aborting the scan.
        }
        it.increment(ec);
      }
    }
  } catch (const std::exception& ex) {
    std::fprintf(stderr, "scan_legacy_update_files_in_dirs failed: %s\n",
                 ex.what());
  }

  return found;
}

LegacyCleanupSummary cleanup_legacy_update_files_in_dirs(
    const std::filesystem::path& app_dir,
    const std::filesystem::path& current_exe_path,
    const std::filesystem::path& temp_dir, std::uint32_t current_pid,
    const ProcessStateQueryFn& process_state_query) {
  LegacyCleanupSummary summary;
  try {
    const auto artifacts = scan_legacy_update_files_in_dirs(
        app_dir, current_exe_path, temp_dir, current_pid, process_state_query);
    summary.scanned_count = artifacts.size();
    for (const auto& item : artifacts) {
      summary.scanned_bytes += item.size_bytes;
      try {
        std::error_code ec;
        if (item.is_directory) {
          std::filesystem::remove_all(item.path, ec);
        } else {
          std::filesystem::remove(item.path, ec);
        }
        if (!ec) {
          ++summary.deleted_count;
          summary.freed_bytes += item.size_bytes;
        } else {
          ++summary.failed_count;
        }
      } catch (const std::exception&) {
        ++summary.failed_count;
      }
    }
  } catch (const std::exception& ex) {
    ++summary.failed_count;
    summary.message =
        std::string("清理旧文件时发生异常：") + ex.what();
    return summary;
  }
  if (summary.scanned_count == 0) {
    summary.message = "未发现旧版本或临时更新残留";
  } else if (summary.failed_count == 0) {
    summary.message = "已清理 " + std::to_string(summary.deleted_count) +
                      " 个旧文件，释放 " +
                      format_bytes_human(summary.freed_bytes);
  } else {
    summary.message = "已清理 " + std::to_string(summary.deleted_count) +
                      " 个，仍有 " + std::to_string(summary.failed_count) +
                      " 个被系统占用（可稍后重试）";
  }
  return summary;
}

void UpdateManager::refresh_legacy_artifacts() {
#ifdef _WIN32
  try {
    wchar_t exe_buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
      return;
    }
    const std::filesystem::path current_exe(exe_buf);
    std::error_code ec;
    auto tmp = std::filesystem::temp_directory_path(ec);
    if (ec) {
      tmp.clear();
    }
    const auto items = scan_legacy_update_files_in_dirs(
        current_exe.parent_path(), current_exe, tmp, GetCurrentProcessId());
    std::uint64_t total = 0;
    for (const auto& it : items) {
      total += it.size_bytes;
    }
    std::lock_guard lock(mutex_);
    state_.legacy_file_count = items.size();
    state_.legacy_total_bytes = total;
  } catch (const std::exception& ex) {
    std::lock_guard lock(mutex_);
    state_.legacy_file_count = 0;
    state_.legacy_total_bytes = 0;
    state_.legacy_cleanup_message =
        std::string("扫描旧文件时发生异常：") + ex.what();
  }
#endif
}

LegacyCleanupSummary UpdateManager::cleanup_legacy_artifacts() {
  LegacyCleanupSummary summary;
#ifdef _WIN32
  try {
    wchar_t exe_buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
      const std::filesystem::path current_exe(exe_buf);
      std::error_code ec;
      auto tmp = std::filesystem::temp_directory_path(ec);
      if (ec) {
        tmp.clear();
      }
      summary = cleanup_legacy_update_files_in_dirs(
          current_exe.parent_path(), current_exe, tmp, GetCurrentProcessId());
    }
  } catch (const std::exception& ex) {
    ++summary.failed_count;
    summary.message = std::string("清理旧文件时发生异常：") + ex.what();
  }
#else
  summary.message = "仅 Windows 端支持本地旧版本文件清理";
#endif
  refresh_legacy_artifacts();
  {
    std::lock_guard lock(mutex_);
    state_.legacy_cleanup_message = summary.message;
  }
  return summary;
}

std::string normalize_install_path_for_match(std::string_view path) {
  auto trim_ws = [](std::string_view sv) {
    while (!sv.empty() &&
           std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
      sv.remove_prefix(1);
    }
    while (!sv.empty() &&
           std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
      sv.remove_suffix(1);
    }
    return sv;
  };

  path = trim_ws(path);
  if (path.size() >= 2 && path.front() == '"' && path.back() == '"') {
    path.remove_prefix(1);
    path.remove_suffix(1);
    path = trim_ws(path);
  }
  if (path.empty()) {
    return {};
  }

  std::string normalized;
  normalized.reserve(path.size());
  const bool is_unc =
      path.size() >= 2 && (path[0] == '\\' || path[0] == '/') &&
      (path[1] == '\\' || path[1] == '/');
  for (std::size_t i = 0; i < path.size(); ++i) {
    char ch = path[i];
    if (ch == '/') {
      ch = '\\';
    }
    if (ch == '\\' && !normalized.empty() && normalized.back() == '\\') {
      if (!(is_unc && normalized.size() == 1)) {
        continue;
      }
    }
    if (ch >= 'A' && ch <= 'Z') {
      ch = static_cast<char>(ch - 'A' + 'a');
    }
    normalized.push_back(ch);
  }

  // Strip Windows extended-length prefixes (\\?\C:\... and \\?\UNC\server\...).
  if (normalized.size() >= 8 &&
      normalized.compare(0, 8, "\\\\?\\unc\\") == 0) {
    normalized.erase(2, 6);
  } else if (normalized.size() >= 6 &&
             normalized.compare(0, 4, "\\\\?\\") == 0 &&
             std::isalpha(static_cast<unsigned char>(normalized[4])) != 0 &&
             normalized[5] == ':' &&
             (normalized.size() == 6 || normalized[6] == '\\')) {
    normalized.erase(0, 4);
  }

  const bool norm_is_unc =
      normalized.size() >= 2 && normalized[0] == '\\' && normalized[1] == '\\';
  auto is_drive_root = [](const std::string& s) {
    return s.size() == 3 &&
           std::isalpha(static_cast<unsigned char>(s[0])) != 0 &&
           s[1] == ':' && s[2] == '\\';
  };
  while (normalized.size() > 1 && normalized.back() == '\\' &&
         !is_drive_root(normalized)) {
    if (norm_is_unc && normalized.size() == 2) {
      break;
    }
    normalized.pop_back();
  }
  return normalized;
}

bool install_locations_match(std::string_view lhs, std::string_view rhs) {
  const std::string norm_l = normalize_install_path_for_match(lhs);
  const std::string norm_r = normalize_install_path_for_match(rhs);
  return !norm_l.empty() && norm_l == norm_r;
}

std::vector<std::string> build_inno_uninstall_registry_subkeys(
    std::string_view app_id) {
  while (!app_id.empty() &&
         std::isspace(static_cast<unsigned char>(app_id.front())) != 0) {
    app_id.remove_prefix(1);
  }
  while (!app_id.empty() &&
         std::isspace(static_cast<unsigned char>(app_id.back())) != 0) {
    app_id.remove_suffix(1);
  }
  if (app_id.empty()) {
    return {};
  }
  std::string key_name(app_id);
  const std::string lower = to_lower_ascii_str(key_name);
  if (!ends_with_str(lower, "_is1")) {
    key_name += "_is1";
  }
  return {
      "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" + key_name,
      "Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" +
          key_name,
  };
}

bool is_valid_update_version_string(std::string_view version) {
  if (version.empty() || version.size() > 64U) {
    return false;
  }
  if (version.front() < '0' || version.front() > '9') {
    return false;
  }
  if (version.find("..") != std::string_view::npos) {
    return false;
  }
  for (char ch : version) {
    const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') ||
                    (ch >= 'A' && ch <= 'Z') || ch == '.' || ch == '-' ||
                    ch == '+' || ch == '_';
    if (!ok) {
      return false;
    }
  }
  return true;
}

bool parse_major_minor_version(std::string_view version,
                               std::uint32_t& major_out,
                               std::uint32_t& minor_out) {
  major_out = 0;
  minor_out = 0;
  if (!is_valid_update_version_string(version)) {
    return false;
  }

  auto parse_part = [](std::string_view sv, std::size_t& pos,
                       std::uint32_t& out) -> bool {
    const std::size_t start = pos;
    std::uint64_t val = 0;
    while (pos < sv.size() && sv[pos] >= '0' && sv[pos] <= '9') {
      val = val * 10ULL + static_cast<std::uint64_t>(sv[pos] - '0');
      if (val > static_cast<std::uint64_t>(
                    std::numeric_limits<std::uint32_t>::max())) {
        return false;
      }
      ++pos;
    }
    if (pos == start) {
      return false;
    }
    out = static_cast<std::uint32_t>(val);
    return true;
  };

  std::size_t pos = 0;
  std::uint32_t major = 0;
  if (!parse_part(version, pos, major) || pos >= version.size() ||
      version[pos] != '.') {
    return false;
  }
  ++pos;
  std::uint32_t minor = 0;
  if (!parse_part(version, pos, minor)) {
    return false;
  }
  if (pos < version.size() && version[pos] != '.' && version[pos] != '-' &&
      version[pos] != '+') {
    return false;
  }
  major_out = major;
  minor_out = minor;
  return true;
}

bool should_quit_for_restart(bool update_restart_requested,
                             bool elevated_restart_requested,
                             bool already_quitting) {
  return (update_restart_requested || elevated_restart_requested) &&
         !already_quitting;
}

namespace {

bool parse_uint32_strict(std::string_view text, std::uint32_t& out) {
  out = 0;
  if (text.empty()) {
    return false;
  }
  std::uint64_t val = 0;
  for (char ch : text) {
    if (ch < '0' || ch > '9') {
      return false;
    }
    val = val * 10ULL + static_cast<std::uint64_t>(ch - '0');
    if (val > static_cast<std::uint64_t>(
                  std::numeric_limits<std::uint32_t>::max())) {
      return false;
    }
  }
  out = static_cast<std::uint32_t>(val);
  return true;
}

}  // namespace

bool parse_sync_installer_version_args(int argc, const char* const* argv,
                                       SyncInstallerVersionArgs& out,
                                       std::string& error_out) {
  out = SyncInstallerVersionArgs{};
  error_out.clear();
  if (argc <= 1 || argv == nullptr) {
    error_out = "缺少 --sync-installer-version 参数";
    return false;
  }

  bool seen_mode = false;
  for (int i = 1; i < argc; ++i) {
    if (argv[i] == nullptr) {
      error_out = "存在空命令行参数";
      return false;
    }
    const std::string_view arg(argv[i]);
    if (arg == "--sync-installer-version") {
      seen_mode = true;
    } else if (arg == "--dst") {
      if (i + 1 >= argc || argv[i + 1] == nullptr) {
        error_out = "缺少 --dst 目录参数";
        return false;
      }
      out.dst_dir = deskmate::platform::utf8_to_fs_path(argv[++i]);
    } else if (arg == "--version") {
      if (i + 1 >= argc || argv[i + 1] == nullptr) {
        error_out = "缺少 --version 参数";
        return false;
      }
      out.version = argv[++i];
    } else if (arg == "--error-file") {
      if (i + 1 >= argc || argv[i + 1] == nullptr) {
        error_out = "缺少 --error-file 参数";
        return false;
      }
      out.error_file = deskmate::platform::utf8_to_fs_path(argv[++i]);
    } else {
      error_out = "不支持的参数: " + std::string(arg);
      return false;
    }
  }

  if (!seen_mode) {
    error_out = "缺少 --sync-installer-version 标志";
    return false;
  }
  if (out.dst_dir.empty()) {
    error_out = "--dst 不能为空";
    return false;
  }
  if (!is_valid_update_version_string(out.version)) {
    error_out = "更新版本号格式无效";
    return false;
  }
  return true;
}

StartupUpdateArgs parse_startup_update_args(int argc,
                                            const char* const* argv) {
  StartupUpdateArgs out;
  if (argc <= 1 || argv == nullptr) {
    return out;
  }
  for (int i = 1; i < argc; ++i) {
    if (argv[i] == nullptr) {
      continue;
    }
    const std::string_view arg(argv[i]);
    if (arg == "--cleanup-old" && i + 1 < argc && argv[i + 1] != nullptr) {
      out.launched_by_updater = true;
      out.cleanup_old_path = argv[++i];
    } else if (arg == "--cleanup-pid" && i + 1 < argc &&
               argv[i + 1] != nullptr) {
      out.launched_by_updater = true;
      std::uint32_t parsed = 0;
      if (parse_uint32_strict(argv[++i], parsed) && parsed != 0) {
        out.cleanup_pid = parsed;
      }
    } else if (arg == "--wait-for-pid" && i + 1 < argc &&
               argv[i + 1] != nullptr) {
      std::uint32_t parsed = 0;
      if (parse_uint32_strict(argv[++i], parsed) && parsed != 0) {
        out.wait_for_pid = parsed;
      }
    }
  }
  return out;
}

void wait_for_previous_instance_to_exit(std::uint32_t wait_pid,
                                        bool explicit_wait) {
#ifdef _WIN32
  if (wait_pid == 0 || wait_pid == GetCurrentProcessId()) {
    return;
  }
  HANDLE prev = OpenProcess(SYNCHRONIZE, FALSE, wait_pid);
  if (prev == nullptr) {
    return;
  }
  const DWORD initial_wait_ms = explicit_wait ? 8000U : 2000U;
  const DWORD wait_rc = WaitForSingleObject(prev, initial_wait_ms);
  if (wait_rc == WAIT_TIMEOUT) {
    // Only send WM_QUIT after confirming the PID owns a DeskMate studio main
    // window, so a reused or unrelated PID is never disturbed.
    struct EnumCtx {
      DWORD target_pid;
      std::vector<DWORD> thread_ids;
    } ctx{wait_pid, {}};
    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
          auto* c = reinterpret_cast<EnumCtx*>(lp);
          DWORD wnd_pid = 0;
          const DWORD tid = GetWindowThreadProcessId(hwnd, &wnd_pid);
          if (tid == 0 || wnd_pid != c->target_pid) {
            return TRUE;
          }
          wchar_t cls[128]{};
          const int cls_len = GetClassNameW(hwnd, cls, 128);
          if (cls_len > 0) {
            const std::wstring_view cls_sv(cls,
                                           static_cast<std::size_t>(cls_len));
            if (cls_sv == kStudioMainWindowClass ||
                cls_sv == kLegacyStudioMainWindowClass) {
              if (std::find(c->thread_ids.begin(), c->thread_ids.end(), tid) ==
                  c->thread_ids.end()) {
                c->thread_ids.push_back(tid);
              }
            }
          }
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    if (!ctx.thread_ids.empty()) {
      for (DWORD tid : ctx.thread_ids) {
        (void)PostThreadMessageW(tid, WM_QUIT, 0, 0);
      }
      (void)WaitForSingleObject(prev, 4000U);
    }
  }
  CloseHandle(prev);
#else
  (void)wait_pid;
  (void)explicit_wait;
#endif
}

void ensure_installer_version_synced_on_startup(bool allow_elevation_fallback) {
#ifdef _WIN32
  wchar_t exe_buf[MAX_PATH]{};
  const DWORD len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) {
    return;
  }
  const std::filesystem::path current_exe(exe_buf);
  const std::filesystem::path install_dir = current_exe.parent_path();

  // Always try a silent, non-elevated sync first (heals drift when already
  // running elevated or when registered under HKCU).
  (void)sync_installer_display_version(install_dir, kWindowsHostVersion);

  if (!allow_elevation_fallback ||
      !installer_registry_requires_elevation(install_dir,
                                             kWindowsHostVersion)) {
    return;
  }

  // Fallback for upgrading from v2.0.0–v2.2.0 builds that replaced the exe in
  // a writable directory without elevating to update HKLM Uninstall entries.
  const std::wstring params =
      L"--sync-installer-version --dst " + quote_arg(install_dir.wstring()) +
      L" --version " + quote_arg(utf8_to_wide(kWindowsHostVersion));
  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof(sei);
  sei.fMask = SEE_MASK_NOCLOSEPROCESS;
  sei.lpVerb = L"runas";
  sei.lpFile = current_exe.c_str();
  sei.lpParameters = params.c_str();
  sei.lpDirectory = install_dir.c_str();
  sei.nShow = SW_HIDE;
  if (ShellExecuteExW(&sei) && sei.hProcess != nullptr) {
    (void)WaitForSingleObject(sei.hProcess, 30000U);
    CloseHandle(sei.hProcess);
  }
#else
  (void)allow_elevation_fallback;
#endif
}

bool parse_apply_update_args(int argc, const char* const* argv,
                             ApplyUpdateArgs& out, std::string& error_out) {
  out = ApplyUpdateArgs{};
  error_out.clear();
  if (argc <= 1 || argv == nullptr) {
    error_out = "缺少 --apply-update 参数";
    return false;
  }

  bool seen_mode = false;
  for (int i = 1; i < argc; ++i) {
    if (argv[i] == nullptr) {
      error_out = "存在空命令行参数";
      return false;
    }
    const std::string_view arg(argv[i]);
    if (arg == "--apply-update") {
      seen_mode = true;
    } else if (arg == "--src") {
      if (i + 1 >= argc || argv[i + 1] == nullptr) {
        error_out = "缺少 --src 目录参数";
        return false;
      }
      out.src_dir = deskmate::platform::utf8_to_fs_path(argv[++i]);
    } else if (arg == "--dst") {
      if (i + 1 >= argc || argv[i + 1] == nullptr) {
        error_out = "缺少 --dst 目录参数";
        return false;
      }
      out.dst_dir = deskmate::platform::utf8_to_fs_path(argv[++i]);
    } else if (arg == "--version") {
      if (i + 1 >= argc || argv[i + 1] == nullptr) {
        error_out = "缺少 --version 参数";
        return false;
      }
      out.version = argv[++i];
    } else if (arg == "--wait-pid") {
      if (i + 1 >= argc || argv[i + 1] == nullptr) {
        error_out = "缺少 --wait-pid 参数";
        return false;
      }
      const std::string_view pid_str(argv[++i]);
      if (pid_str.empty()) {
        error_out = "--wait-pid 不能为空";
        return false;
      }
      std::uint64_t val = 0;
      for (char ch : pid_str) {
        if (ch < '0' || ch > '9') {
          error_out = "--wait-pid 必须是非负整数";
          return false;
        }
        val = val * 10ULL + static_cast<std::uint64_t>(ch - '0');
        if (val > static_cast<std::uint64_t>(
                      std::numeric_limits<std::uint32_t>::max())) {
          error_out = "--wait-pid 超出范围";
          return false;
        }
      }
      out.wait_pid = static_cast<std::uint32_t>(val);
    } else if (arg == "--error-file") {
      if (i + 1 >= argc || argv[i + 1] == nullptr) {
        error_out = "缺少 --error-file 参数";
        return false;
      }
      out.error_file = deskmate::platform::utf8_to_fs_path(argv[++i]);
    } else {
      error_out = "不支持的参数: " + std::string(arg);
      return false;
    }
  }

  if (!seen_mode) {
    error_out = "缺少 --apply-update 标志";
    return false;
  }
  if (out.src_dir.empty() || out.dst_dir.empty()) {
    error_out = "--src 与 --dst 均不能为空";
    return false;
  }
  if (!is_valid_update_version_string(out.version)) {
    error_out = "更新版本号格式无效";
    return false;
  }
  if (install_locations_match(path_to_utf8(out.src_dir),
                              path_to_utf8(out.dst_dir))) {
    error_out = "--src 与 --dst 不能指向同一目录";
    return false;
  }
  return true;
}

bool is_directory_writable(const std::filesystem::path& dir) {
  std::error_code ec;
  if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
    return false;
  }

  static std::atomic<std::uint64_t> probe_seq{0};
  const std::uint64_t seq =
      probe_seq.fetch_add(1ULL, std::memory_order_relaxed);
  const auto ticks = static_cast<std::uint64_t>(
      std::chrono::steady_clock::now().time_since_epoch().count());
  const std::filesystem::path probe_path =
      dir / (".deskmate-write-probe-" + std::to_string(ticks) + "-" +
             std::to_string(seq) + ".tmp");

  bool writable = false;
  {
    std::ofstream out(probe_path, std::ios::binary | std::ios::trunc);
    if (out.is_open()) {
      const char byte = '1';
      out.write(&byte, 1);
      out.flush();
      writable = out.good();
    }
  }
  std::filesystem::remove(probe_path, ec);
  return writable;
}

#ifdef _WIN32
namespace {

bool read_registry_string_value(HKEY rkey, const wchar_t* value_name,
                                std::wstring& out, bool expand_env) {
  out.clear();
  DWORD type = 0;
  DWORD byte_len = 0;
  LONG rc =
      RegQueryValueExW(rkey, value_name, nullptr, &type, nullptr, &byte_len);
  if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) ||
      byte_len == 0 || byte_len > 65536U) {
    return false;
  }
  const std::size_t char_cap = (byte_len / sizeof(wchar_t)) + 2U;
  std::vector<wchar_t> buf(char_cap, L'\0');
  DWORD actual_bytes = byte_len;
  rc = RegQueryValueExW(rkey, value_name, nullptr, &type,
                        reinterpret_cast<BYTE*>(buf.data()), &actual_bytes);
  if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
    return false;
  }
  const std::size_t written_chars =
      std::min<std::size_t>(actual_bytes / sizeof(wchar_t), char_cap - 1U);
  buf[written_chars] = L'\0';
  buf.back() = L'\0';
  std::size_t len = 0;
  while (len < written_chars && buf[len] != L'\0') {
    ++len;
  }
  if (len == 0) {
    return false;
  }
  out.assign(buf.data(), len);
  if (expand_env && type == REG_EXPAND_SZ) {
    const DWORD needed = ExpandEnvironmentStringsW(out.c_str(), nullptr, 0);
    if (needed > 0 && needed <= 32768U) {
      std::vector<wchar_t> expanded(needed, L'\0');
      const DWORD copied =
          ExpandEnvironmentStringsW(out.c_str(), expanded.data(), needed);
      if (copied > 0 && copied <= needed) {
        expanded.back() = L'\0';
        std::size_t elen = 0;
        while (elen < expanded.size() && expanded[elen] != L'\0') {
          ++elen;
        }
        out.assign(expanded.data(), elen);
      }
    }
  }
  return !out.empty();
}

bool read_registry_install_location(HKEY rkey, std::wstring& out) {
  if (read_registry_string_value(rkey, L"InstallLocation", out, true)) {
    return true;
  }
  return read_registry_string_value(rkey, L"Inno Setup: App Path", out, true);
}

bool read_registry_dword(HKEY rkey, const wchar_t* value_name, DWORD& out) {
  out = 0;
  DWORD type = 0;
  DWORD sz = sizeof(DWORD);
  const LONG rc = RegQueryValueExW(rkey, value_name, nullptr, &type,
                                   reinterpret_cast<BYTE*>(&out), &sz);
  return rc == ERROR_SUCCESS && type == REG_DWORD && sz == sizeof(DWORD);
}

std::wstring canonicalize_windows_path_for_match(std::wstring raw_path) {
  while (!raw_path.empty() &&
         (raw_path.front() == L' ' || raw_path.front() == L'\t' ||
          raw_path.front() == L'\r' || raw_path.front() == L'\n')) {
    raw_path.erase(raw_path.begin());
  }
  while (!raw_path.empty() &&
         (raw_path.back() == L' ' || raw_path.back() == L'\t' ||
          raw_path.back() == L'\r' || raw_path.back() == L'\n')) {
    raw_path.pop_back();
  }
  if (raw_path.size() >= 2 && raw_path.front() == L'"' &&
      raw_path.back() == L'"') {
    raw_path = raw_path.substr(1, raw_path.size() - 2);
  }
  if (raw_path.empty()) {
    return {};
  }
  const DWORD needed = GetLongPathNameW(raw_path.c_str(), nullptr, 0);
  if (needed > 0 && needed <= 32768U) {
    std::vector<wchar_t> buf(needed, L'\0');
    const DWORD copied = GetLongPathNameW(raw_path.c_str(), buf.data(), needed);
    if (copied > 0 && copied < needed) {
      return std::wstring(buf.data(), copied);
    }
  }
  return raw_path;
}

bool registry_version_values_match(HKEY rkey,
                                   const std::wstring& target_version_w,
                                   bool has_mm, std::uint32_t major,
                                   std::uint32_t minor) {
  std::wstring cur_version;
  if (!read_registry_string_value(rkey, L"DisplayVersion", cur_version,
                                  false) ||
      cur_version != target_version_w) {
    return false;
  }
  if (has_mm) {
    DWORD val = 0;
    if (read_registry_dword(rkey, L"MajorVersion", val) && val != major) {
      return false;
    }
    if (read_registry_dword(rkey, L"MinorVersion", val) && val != minor) {
      return false;
    }
    if (read_registry_dword(rkey, L"VersionMajor", val) && val != major) {
      return false;
    }
    if (read_registry_dword(rkey, L"VersionMinor", val) && val != minor) {
      return false;
    }
  }
  return true;
}

}  // namespace
#endif

bool installer_registry_requires_elevation(
    const std::filesystem::path& install_dir,
    const std::string& target_version) {
#ifndef _WIN32
  (void)install_dir;
  (void)target_version;
  return false;
#else
  if (install_dir.empty() || !is_valid_update_version_string(target_version)) {
    return false;
  }
  const std::string target_dir_utf8 =
      wide_to_utf8(canonicalize_windows_path_for_match(install_dir.wstring()));
  if (target_dir_utf8.empty()) {
    return false;
  }
  const std::wstring target_version_w = utf8_to_wide(target_version);
  if (target_version_w.empty()) {
    return false;
  }
  std::uint32_t major = 0;
  std::uint32_t minor = 0;
  const bool has_mm = parse_major_minor_version(target_version, major, minor);

  const auto subkeys =
      build_inno_uninstall_registry_subkeys(kWindowsInstallerAppId);
  const HKEY roots[2] = {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER};
  const REGSAM views[2] = {KEY_WOW64_64KEY, KEY_WOW64_32KEY};

  for (HKEY root : roots) {
    for (const std::string& subkey_utf8 : subkeys) {
      const std::wstring subkey_w = utf8_to_wide(subkey_utf8);
      for (REGSAM view : views) {
        HKEY rkey = nullptr;
        if (RegOpenKeyExW(root, subkey_w.c_str(), 0, KEY_QUERY_VALUE | view,
                          &rkey) != ERROR_SUCCESS ||
            rkey == nullptr) {
          continue;
        }
        std::wstring loc;
        const bool has_loc = read_registry_install_location(rkey, loc);
        if (!has_loc ||
            !install_locations_match(
                wide_to_utf8(canonicalize_windows_path_for_match(loc)),
                target_dir_utf8)) {
          RegCloseKey(rkey);
          continue;
        }
        const bool already_matches = registry_version_values_match(
            rkey, target_version_w, has_mm, major, minor);
        RegCloseKey(rkey);
        if (already_matches) {
          continue;
        }

        HKEY wkey = nullptr;
        const LONG open_rc =
            RegOpenKeyExW(root, subkey_w.c_str(), 0, KEY_SET_VALUE | view,
                          &wkey);
        if (open_rc == ERROR_SUCCESS && wkey != nullptr) {
          RegCloseKey(wkey);
          continue;
        }
        return true;
      }
    }
  }
  return false;
#endif
}

bool sync_installer_display_version(const std::filesystem::path& install_dir,
                                    const std::string& new_version) {
#ifndef _WIN32
  (void)install_dir;
  (void)new_version;
  return false;
#else
  if (install_dir.empty() || !is_valid_update_version_string(new_version)) {
    return false;
  }
  const std::string target_dir_utf8 =
      wide_to_utf8(canonicalize_windows_path_for_match(install_dir.wstring()));
  if (target_dir_utf8.empty()) {
    return false;
  }

  const auto subkeys =
      build_inno_uninstall_registry_subkeys(kWindowsInstallerAppId);
  const std::wstring version_w = utf8_to_wide(new_version);
  if (version_w.empty()) {
    return false;
  }
  const DWORD version_bytes =
      static_cast<DWORD>((version_w.size() + 1) * sizeof(wchar_t));
  std::uint32_t major = 0;
  std::uint32_t minor = 0;
  const bool has_mm = parse_major_minor_version(new_version, major, minor);

  const HKEY roots[2] = {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER};
  const REGSAM views[2] = {KEY_WOW64_64KEY, KEY_WOW64_32KEY};

  bool any_synced = false;
  for (HKEY root : roots) {
    for (const std::string& subkey_utf8 : subkeys) {
      const std::wstring subkey_w = utf8_to_wide(subkey_utf8);
      for (REGSAM view : views) {
        HKEY rkey = nullptr;
        if (RegOpenKeyExW(root, subkey_w.c_str(), 0, KEY_QUERY_VALUE | view,
                          &rkey) != ERROR_SUCCESS ||
            rkey == nullptr) {
          continue;
        }
        std::wstring loc;
        const bool has_loc = read_registry_install_location(rkey, loc);
        if (!has_loc ||
            !install_locations_match(
                wide_to_utf8(canonicalize_windows_path_for_match(loc)),
                target_dir_utf8)) {
          RegCloseKey(rkey);
          continue;
        }
        if (registry_version_values_match(rkey, version_w, has_mm, major,
                                          minor)) {
          RegCloseKey(rkey);
          any_synced = true;
          continue;
        }
        DWORD dummy = 0;
        const bool has_version_major =
            read_registry_dword(rkey, L"VersionMajor", dummy);
        const bool has_version_minor =
            read_registry_dword(rkey, L"VersionMinor", dummy);
        RegCloseKey(rkey);

        HKEY wkey = nullptr;
        if (RegOpenKeyExW(root, subkey_w.c_str(), 0, KEY_SET_VALUE | view,
                          &wkey) == ERROR_SUCCESS &&
            wkey != nullptr) {
          if (RegSetValueExW(
                  wkey, L"DisplayVersion", 0, REG_SZ,
                  reinterpret_cast<const BYTE*>(version_w.c_str()),
                  version_bytes) == ERROR_SUCCESS) {
            any_synced = true;
          }
          if (has_mm) {
            const DWORD maj_dw = static_cast<DWORD>(major);
            const DWORD min_dw = static_cast<DWORD>(minor);
            (void)RegSetValueExW(wkey, L"MajorVersion", 0, REG_DWORD,
                                 reinterpret_cast<const BYTE*>(&maj_dw),
                                 sizeof(maj_dw));
            (void)RegSetValueExW(wkey, L"MinorVersion", 0, REG_DWORD,
                                 reinterpret_cast<const BYTE*>(&min_dw),
                                 sizeof(min_dw));
            if (has_version_major) {
              (void)RegSetValueExW(wkey, L"VersionMajor", 0, REG_DWORD,
                                   reinterpret_cast<const BYTE*>(&maj_dw),
                                   sizeof(maj_dw));
            }
            if (has_version_minor) {
              (void)RegSetValueExW(wkey, L"VersionMinor", 0, REG_DWORD,
                                   reinterpret_cast<const BYTE*>(&min_dw),
                                   sizeof(min_dw));
            }
          }
          RegCloseKey(wkey);
        }
      }
    }
  }
  return any_synced;
#endif
}

int run_elevated_sync_installer_version_cli(int argc, char** argv) {
#ifndef _WIN32
  (void)argc;
  (void)argv;
  return 1;
#else
  SyncInstallerVersionArgs args;
  std::string err;
  if (!parse_sync_installer_version_args(argc, argv, args, err)) {
    write_utf8_file_best_effort(args.error_file, err);
    return 1;
  }

  std::error_code ec;
  if (!std::filesystem::is_directory(args.dst_dir, ec)) {
    write_utf8_file_best_effort(args.error_file, "目标安装目录不存在");
    return 1;
  }

  if (!sync_installer_display_version(args.dst_dir, args.version) &&
      installer_registry_requires_elevation(args.dst_dir, args.version)) {
    write_utf8_file_best_effort(args.error_file,
                                "无法写入 HKLM 卸载注册表版本号");
    return 1;
  }
  return 0;
#endif
}

int run_elevated_apply_update_cli(int argc, char** argv) {
#ifndef _WIN32
  (void)argc;
  (void)argv;
  return 1;
#else
  ApplyUpdateArgs args;
  std::string err;
  if (!parse_apply_update_args(argc, argv, args, err)) {
    write_utf8_file_best_effort(args.error_file, err);
    return 1;
  }

  const auto fail_apply = [&](const std::string& msg) -> int {
    write_utf8_file_best_effort(args.error_file, msg);
    return 1;
  };

  std::error_code ec;
  if (!std::filesystem::is_directory(args.src_dir, ec) ||
      !std::filesystem::is_directory(args.dst_dir, ec)) {
    return fail_apply("更新源目录或目标安装目录不存在");
  }

  if (args.wait_pid != 0 && args.wait_pid != GetCurrentProcessId()) {
    HANDLE proc = OpenProcess(SYNCHRONIZE, FALSE, args.wait_pid);
    if (proc != nullptr) {
      (void)WaitForSingleObject(proc, 15000);
      CloseHandle(proc);
    }
  }

  const std::filesystem::path new_exe = find_extracted_exe(args.src_dir);
  if (new_exe.empty() || !validate_pe_executable(new_exe)) {
    return fail_apply("更新目录中未找到有效的 桌伴副屏.exe");
  }

  std::filesystem::path target_exe;
  for (const wchar_t* name : {L"桌伴副屏.exe", L"DeskMateHost.exe"}) {
    const auto cand = args.dst_dir / name;
    if (std::filesystem::is_regular_file(cand, ec)) {
      target_exe = cand;
      break;
    }
  }
  if (target_exe.empty()) {
    return fail_apply("目标目录中未找到已安装的 桌伴副屏.exe");
  }

  std::string swap_err;
  if (!apply_extracted_update_to_dir(args.src_dir, new_exe, args.dst_dir,
                                     target_exe, args.version, true,
                                     swap_err)) {
    return fail_apply(swap_err);
  }
  return 0;
#endif
}

}  // namespace deskmate::windows
