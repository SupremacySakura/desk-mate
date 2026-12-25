#include "deskmate/windows/touchbar_coordinator.hpp"

#include "touchbar_lyrics.hpp"
#include "touchbar_spectrum.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <endpointvolume.h>
#include <imm.h>
#include <mmdeviceapi.h>
#include <oleauto.h>
#include <shlobj.h>
#include <wbemidl.h>
#include <wincodec.h>
#include <winhttp.h>
#ifndef WINHTTP_OPTION_REDIRECT_POLICY
#define WINHTTP_OPTION_REDIRECT_POLICY 88
#endif
#ifndef WINHTTP_OPTION_REDIRECT_POLICY_NEVER
#define WINHTTP_OPTION_REDIRECT_POLICY_NEVER 0
#endif
#ifndef WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP
#define WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP 1
#endif

#include "winrt_smtc_abi.hpp"
#endif

namespace deskmate::windows {

bool is_touchbar_action_allowed(deskmate::protocol::TouchBarActionKind kind,
                                const TouchBarLinkPolicy& policy) noexcept {
  if (policy.screen_locked || policy.lan_silenced) {
    return false;
  }
  if (kind == deskmate::protocol::TouchBarActionKind::CopyTextToClipboard) {
    return policy.allow_clipboard_write;
  }
  return policy.allow_input;
}

bool is_valid_qq_album_mid(std::string_view albummid) noexcept {
  if (albummid.empty() || albummid.size() > 64U) {
    return false;
  }
  for (unsigned char c : albummid) {
    const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (!ok) {
      return false;
    }
  }
  return true;
}

std::string validate_touchbar_cover_url(std::string_view url) {
  if (url.empty() || url.size() > 2048U) {
    return {};
  }
  for (unsigned char c : url) {
    if (c <= 0x20U || c == 0x7FU || c == '\\') {
      return {};
    }
  }
  std::string normalized(url);
  auto starts_with_ci = [](std::string_view sv, std::string_view prefix) {
    if (sv.size() < prefix.size()) {
      return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
      char a = sv[i];
      if (a >= 'A' && a <= 'Z') {
        a = static_cast<char>(a - 'A' + 'a');
      }
      if (a != prefix[i]) {
        return false;
      }
    }
    return true;
  };
  auto is_music_126_host = [](std::string_view host_lower) {
    constexpr std::string_view kSuffix = ".music.126.net";
    if (host_lower == "music.126.net") {
      return true;
    }
    return host_lower.size() > kSuffix.size() &&
           host_lower.compare(host_lower.size() - kSuffix.size(),
                              kSuffix.size(), kSuffix) == 0;
  };
  auto extract_host_lower = [](std::string_view after_scheme,
                               bool& valid_authority) -> std::string {
    valid_authority = false;
    const std::size_t end = after_scheme.find_first_of("/?#");
    const std::string_view authority =
        end == std::string_view::npos ? after_scheme
                                      : after_scheme.substr(0, end);
    if (authority.empty() || authority.find('@') != std::string_view::npos) {
      return {};
    }
    std::string_view host = authority;
    const std::size_t colon = authority.find(':');
    if (colon != std::string_view::npos) {
      const std::string_view port = authority.substr(colon + 1);
      if (port != "443" && port != "80") {
        return {};
      }
      host = authority.substr(0, colon);
    }
    if (host.empty()) {
      return {};
    }
    valid_authority = true;
    std::string out(host);
    for (char& ch : out) {
      if (ch >= 'A' && ch <= 'Z') {
        ch = static_cast<char>(ch - 'A' + 'a');
      }
    }
    return out;
  };

  if (starts_with_ci(normalized, "http://")) {
    bool valid_auth = false;
    const std::string_view rest = std::string_view(normalized).substr(7);
    const std::string host = extract_host_lower(rest, valid_auth);
    if (!valid_auth || !is_music_126_host(host)) {
      return {};
    }
    const std::size_t colon = rest.find(':');
    const std::size_t slash = rest.find_first_of("/?#");
    if (colon != std::string_view::npos &&
        (slash == std::string_view::npos || colon < slash)) {
      return {};
    }
    normalized = "https://" + std::string(rest);
  } else if (!starts_with_ci(normalized, "https://")) {
    return {};
  } else {
    normalized.replace(0, 8, "https://");
  }

  const std::string_view rest = std::string_view(normalized).substr(8);
  bool valid_auth = false;
  const std::string host = extract_host_lower(rest, valid_auth);
  if (!valid_auth) {
    return {};
  }
  const std::size_t end = rest.find_first_of("/?#");
  const std::string_view authority =
      end == std::string_view::npos ? rest : rest.substr(0, end);
  if (const std::size_t colon = authority.find(':');
      colon != std::string_view::npos && authority.substr(colon + 1) != "443") {
    return {};
  }
  const bool allowed = is_music_126_host(host) || host == "y.gtimg.cn";
  if (!allowed) {
    return {};
  }
  return normalized;
}

using namespace touchbar_detail;
namespace {
#if defined(__GNUC__) || defined(__clang__)
#define DM_MAYBE_UNUSED [[maybe_unused]]
#else
#define DM_MAYBE_UNUSED
#endif

using deskmate::protocol::ControlOpcode;
using deskmate::protocol::ReceivedTouchBarMessage;
using deskmate::protocol::TouchBarActionKind;
using deskmate::protocol::TouchBarActionMessage;
using deskmate::protocol::TouchBarArtFormat;
using deskmate::protocol::TouchBarImeMode;
using deskmate::protocol::TouchBarLyricStateMessage;
using deskmate::protocol::TouchBarMediaArtMessage;
using deskmate::protocol::TouchBarMediaStateMessage;
using deskmate::protocol::TouchBarPlaybackState;
using deskmate::protocol::TouchBarSubscribeMessage;
using deskmate::protocol::TouchBarSystemStateMessage;

#ifdef _WIN32

template <typename T>
class ComRef {
 public:
  ComRef() = default;
  ~ComRef() { reset(); }
  ComRef(const ComRef&) = delete;
  ComRef& operator=(const ComRef&) = delete;

  void reset() {
    if (ptr_ != nullptr) {
      ptr_->Release();
      ptr_ = nullptr;
    }
  }
  T** put() {
    reset();
    return &ptr_;
  }
  T* get() const { return ptr_; }
  T* operator->() const { return ptr_; }
  explicit operator bool() const { return ptr_ != nullptr; }

 private:
  T* ptr_{nullptr};
};

std::string wide_to_utf8(std::wstring_view w) {
  if (w.empty()) {
    return {};
  }
  const int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(),
                                         static_cast<int>(w.size()), nullptr, 0,
                                         nullptr, nullptr);
  if (needed <= 0) {
    return {};
  }
  std::string out(static_cast<std::size_t>(needed), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                      out.data(), needed, nullptr, nullptr);
  return out;
}

std::wstring utf8_to_wide(std::string_view s) {
  if (s.empty()) {
    return {};
  }
  const int needed = MultiByteToWideChar(
      CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (needed <= 0) {
    return {};
  }
  std::wstring out(static_cast<std::size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                      out.data(), needed);
  return out;
}

#ifndef LCMAP_SIMPLIFIED_CHINESE
#define LCMAP_SIMPLIFIED_CHINESE 0x02000000
#endif
#ifndef LOCALE_NAME_MAX_LENGTH
#define LOCALE_NAME_MAX_LENGTH 85
#endif

bool prefers_simplified_chinese_locale() {
  wchar_t loc[LOCALE_NAME_MAX_LENGTH]{};
  if (GetUserDefaultLocaleName(loc, LOCALE_NAME_MAX_LENGTH) > 0) {
    const std::string lower = to_lower_ascii(wide_to_utf8(loc));
    if (lower.rfind("zh-tw", 0) == 0 || lower.rfind("zh-hk", 0) == 0 ||
        lower.rfind("zh-mo", 0) == 0 ||
        lower.find("hant") != std::string::npos) {
      return false;
    }
  }
  return true;
}

std::string normalize_lyrics_script_utf8(const std::string& text) {
  if (text.empty()) {
    return text;
  }
  static const bool prefer_simplified = prefers_simplified_chinese_locale();
  if (!prefer_simplified) {
    return text;
  }
  const std::wstring wsrc = utf8_to_wide(text);
  if (wsrc.empty()) {
    return text;
  }
  const int needed =
      LCMapStringEx(L"zh-CN", LCMAP_SIMPLIFIED_CHINESE, wsrc.data(),
                    static_cast<int>(wsrc.size()), nullptr, 0, nullptr, nullptr, 0);
  if (needed <= 0) {
    return text;
  }
  std::wstring wdst(static_cast<std::size_t>(needed), L'\0');
  const int written =
      LCMapStringEx(L"zh-CN", LCMAP_SIMPLIFIED_CHINESE, wsrc.data(),
                    static_cast<int>(wsrc.size()), wdst.data(), needed, nullptr,
                    nullptr, 0);
  if (written <= 0) {
    return text;
  }
  wdst.resize(static_cast<std::size_t>(written));
  return wide_to_utf8(wdst);
}

std::filesystem::path lyrics_cache_dir() {
  PWSTR local_app_data = nullptr;
  std::filesystem::path dir;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr,
                                     &local_app_data)) &&
      local_app_data != nullptr) {
    dir = std::filesystem::path(local_app_data) / L"DeskMate" / L"lyrics";
    CoTaskMemFree(local_app_data);
  } else {
    dir = std::filesystem::temp_directory_path() / L"DeskMateLyrics";
  }
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  return dir;
}

struct HttpCancelState {
  std::atomic<bool>* stop_flag{nullptr};
  std::mutex mutex;
  std::unordered_set<HINTERNET> active_sessions;

  HINTERNET open_session() {
    if (stop_flag != nullptr && stop_flag->load(std::memory_order_acquire)) {
      return nullptr;
    }
    HINTERNET session = WinHttpOpen(
        L"DeskMate-TouchBar/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session == nullptr) {
      return nullptr;
    }
    bool abort_now = false;
    {
      std::lock_guard lock(mutex);
      if (stop_flag != nullptr && stop_flag->load(std::memory_order_acquire)) {
        abort_now = true;
      } else {
        active_sessions.insert(session);
      }
    }
    if (abort_now) {
      WinHttpCloseHandle(session);
      return nullptr;
    }
    return session;
  }

  void close_session(HINTERNET session) {
    if (session == nullptr) {
      return;
    }
    bool should_close = false;
    {
      std::lock_guard lock(mutex);
      if (active_sessions.erase(session) > 0) {
        should_close = true;
      }
    }
    if (should_close) {
      WinHttpCloseHandle(session);
    }
  }

  void abort_all() {
    std::vector<HINTERNET> to_close;
    {
      std::lock_guard lock(mutex);
      to_close.assign(active_sessions.begin(), active_sessions.end());
      active_sessions.clear();
    }
    for (HINTERNET h : to_close) {
      WinHttpCloseHandle(h);
    }
  }
};

std::string http_get_utf8(HttpCancelState& cancel, const std::wstring& host,
                          const std::wstring& path,
                          const std::wstring& extra_headers = {}) {
  std::string response;
  HINTERNET session = cancel.open_session();
  if (session == nullptr) {
    return response;
  }
  WinHttpSetTimeouts(session, 4000, 4000, 4000, 5000);
  HINTERNET connect =
      WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
  if (connect != nullptr) {
    HINTERNET request = WinHttpOpenRequest(
        connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (request != nullptr) {
      DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
      WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redir,
                       sizeof(redir));
      if (!extra_headers.empty()) {
        WinHttpAddRequestHeaders(request, extra_headers.c_str(),
                                 static_cast<DWORD>(-1),
                                 WINHTTP_ADDREQ_FLAG_ADD);
      }
      if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                             WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
          WinHttpReceiveResponse(request, nullptr)) {
        DWORD status_code = 0;
        DWORD status_size = sizeof(status_code);
        WinHttpQueryHeaders(
            request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size,
            WINHTTP_NO_HEADER_INDEX);
        if (status_code == 200) {
          DWORD avail = 0;
          while ((cancel.stop_flag == nullptr ||
                  !cancel.stop_flag->load(std::memory_order_acquire)) &&
                 WinHttpQueryDataAvailable(request, &avail) && avail > 0) {
            if (response.size() + avail > 512 * 1024) {
              break;
            }
            const std::size_t old_size = response.size();
            response.resize(old_size + avail);
            DWORD read = 0;
            if (!WinHttpReadData(request, response.data() + old_size, avail,
                                 &read) ||
                read == 0) {
              response.resize(old_size);
              break;
            }
            response.resize(old_size + read);
          }
        }
      }
      WinHttpCloseHandle(request);
    }
    WinHttpCloseHandle(connect);
  }
  cancel.close_session(session);
  return response;
}

bool http_get_url_bytes(HttpCancelState& cancel, const std::string& url,
                        std::vector<std::uint8_t>& out_bytes) {
  out_bytes.clear();
  std::string current_url = validate_touchbar_cover_url(url);
  for (int hop = 0; hop < 3 && !current_url.empty(); ++hop) {
    if (cancel.stop_flag != nullptr &&
        cancel.stop_flag->load(std::memory_order_acquire)) {
      return false;
    }
    const std::wstring wurl = utf8_to_wide(current_url);
    if (wurl.empty()) {
      return false;
    }
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[256]{};
    wchar_t path_buf[2048]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host_buf));
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path_buf));
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0,
                         &uc) ||
        uc.dwHostNameLength == 0 || uc.nScheme != INTERNET_SCHEME_HTTPS) {
      return false;
    }
    HINTERNET session = cancel.open_session();
    if (session == nullptr) {
      return false;
    }
    WinHttpSetTimeouts(session, 3000, 3000, 3000, 4000);
    std::string next_redirect;
    HINTERNET connect = WinHttpConnect(session, host_buf, uc.nPort, 0);
    if (connect != nullptr) {
      HINTERNET request = WinHttpOpenRequest(
          connect, L"GET", uc.dwUrlPathLength > 0 ? path_buf : L"/", nullptr,
          WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
          WINHTTP_FLAG_SECURE);
      if (request != nullptr) {
        DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redir,
                         sizeof(redir));
        if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                               WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(request, nullptr)) {
          DWORD status_code = 0;
          DWORD status_size = sizeof(status_code);
          WinHttpQueryHeaders(
              request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
              WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size,
              WINHTTP_NO_HEADER_INDEX);
          if (status_code == 200) {
            DWORD avail = 0;
            while ((cancel.stop_flag == nullptr ||
                    !cancel.stop_flag->load(std::memory_order_acquire)) &&
                   WinHttpQueryDataAvailable(request, &avail) && avail > 0) {
              if (out_bytes.size() + avail > 2 * 1024 * 1024) {
                break;
              }
              const std::size_t old_size = out_bytes.size();
              out_bytes.resize(old_size + avail);
              DWORD read = 0;
              if (!WinHttpReadData(request, out_bytes.data() + old_size, avail,
                                   &read) ||
                  read == 0) {
                out_bytes.resize(old_size);
                break;
              }
              out_bytes.resize(old_size + read);
            }
          } else if (status_code == 301 || status_code == 302 ||
                     status_code == 303 || status_code == 307 ||
                     status_code == 308) {
            wchar_t loc_buf[2048]{};
            DWORD loc_size = sizeof(loc_buf);
            if (WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION,
                                    WINHTTP_HEADER_NAME_BY_INDEX, loc_buf,
                                    &loc_size, WINHTTP_NO_HEADER_INDEX)) {
              next_redirect = validate_touchbar_cover_url(wide_to_utf8(loc_buf));
            }
          }
        }
        WinHttpCloseHandle(request);
      }
      WinHttpCloseHandle(connect);
    }
    cancel.close_session(session);
    if (!out_bytes.empty()) {
      return true;
    }
    current_url = std::move(next_redirect);
  }
  return !out_bytes.empty();
}

bool compress_thumbnail_to_64px_jpeg(const std::vector<std::uint8_t>& raw_bytes,
                                     std::uint16_t max_px,
                                     TouchBarMediaArtMessage& out) {
  if (raw_bytes.empty()) {
    return false;
  }
  const UINT target_px = std::clamp<UINT>(max_px == 0 ? 64U : max_px, 32U, 96U);
  ComRef<IWICImagingFactory> factory;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                              CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(factory.put())))) {
    return false;
  }
  ComRef<IWICStream> in_stream;
  if (FAILED(factory->CreateStream(in_stream.put())) ||
      FAILED(in_stream->InitializeFromMemory(
          const_cast<BYTE*>(raw_bytes.data()),
          static_cast<DWORD>(raw_bytes.size())))) {
    return false;
  }
  ComRef<IWICBitmapDecoder> decoder;
  if (FAILED(factory->CreateDecoderFromStream(
          in_stream.get(), nullptr, WICDecodeMetadataCacheOnDemand,
          decoder.put()))) {
    return false;
  }
  ComRef<IWICBitmapFrameDecode> frame;
  if (FAILED(decoder->GetFrame(0, frame.put()))) {
    return false;
  }
  ComRef<IWICBitmapScaler> scaler;
  if (FAILED(factory->CreateBitmapScaler(scaler.put())) ||
      FAILED(scaler->Initialize(frame.get(), target_px, target_px,
                                WICBitmapInterpolationModeFant))) {
    return false;
  }
  ComRef<IWICFormatConverter> conv;
  if (FAILED(factory->CreateFormatConverter(conv.put())) ||
      FAILED(conv->Initialize(scaler.get(), GUID_WICPixelFormat24bppRGB,
                              WICBitmapDitherTypeNone, nullptr, 0.0,
                              WICBitmapPaletteTypeCustom))) {
    return false;
  }

  // Extract average accent color from the scaled RGB buffer.
  const UINT stride = target_px * 3U;
  std::vector<std::uint8_t> rgb(stride * target_px, 0);
  if (SUCCEEDED(conv->CopyPixels(nullptr, stride,
                                 static_cast<UINT>(rgb.size()), rgb.data()))) {
    std::uint64_t r_sum = 0, g_sum = 0, b_sum = 0, count = 0;
    for (std::size_t i = 0; i + 2 < rgb.size(); i += 3) {
      const std::uint8_t r = rgb[i];
      const std::uint8_t g = rgb[i + 1];
      const std::uint8_t b = rgb[i + 2];
      // Favor moderately saturated mid-bright pixels for nicer accent glow.
      const int maxc = std::max({r, g, b});
      const int minc = std::min({r, g, b});
      if (maxc > 40 && (maxc - minc) > 20) {
        r_sum += r;
        g_sum += g;
        b_sum += b;
        ++count;
      }
    }
    if (count == 0) {
      for (std::size_t i = 0; i + 2 < rgb.size(); i += 3) {
        r_sum += rgb[i];
        g_sum += rgb[i + 1];
        b_sum += rgb[i + 2];
        ++count;
      }
    }
    if (count > 0) {
      out.accent_r = static_cast<std::uint8_t>(r_sum / count);
      out.accent_g = static_cast<std::uint8_t>(g_sum / count);
      out.accent_b = static_cast<std::uint8_t>(b_sum / count);
    }
  }

  // Encode JPEG with quality stepping to stay safely under kTbMaxMediaArtBytes.
  for (float quality : {0.72f, 0.55f, 0.38f}) {
    ComRef<IStream> mem_stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, mem_stream.put()))) {
      return false;
    }
    ComRef<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr,
                                      encoder.put())) ||
        FAILED(encoder->Initialize(mem_stream.get(),
                                   WICBitmapEncoderNoCache))) {
      return false;
    }
    ComRef<IWICBitmapFrameEncode> enc_frame;
    ComRef<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(enc_frame.put(), props.put()))) {
      return false;
    }
    PROPBAG2 option{};
    option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
    VARIANT var{};
    VariantInit(&var);
    var.vt = VT_R4;
    var.fltVal = quality;
    (void)props->Write(1, &option, &var);
    if (FAILED(enc_frame->Initialize(props.get())) ||
        FAILED(enc_frame->SetSize(target_px, target_px))) {
      return false;
    }
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppRGB;
    (void)enc_frame->SetPixelFormat(&fmt);
    if (FAILED(enc_frame->WriteSource(conv.get(), nullptr)) ||
        FAILED(enc_frame->Commit()) || FAILED(encoder->Commit())) {
      return false;
    }
    STATSTG stat{};
    if (SUCCEEDED(mem_stream->Stat(&stat, STATFLAG_NONAME)) &&
        stat.cbSize.QuadPart > 0 &&
        stat.cbSize.QuadPart <= deskmate::protocol::kTbMaxMediaArtBytes) {
      LARGE_INTEGER zero{};
      (void)mem_stream->Seek(zero, STREAM_SEEK_SET, nullptr);
      out.image_bytes.resize(static_cast<std::size_t>(stat.cbSize.QuadPart));
      ULONG read = 0;
      if (SUCCEEDED(mem_stream->Read(
              out.image_bytes.data(),
              static_cast<ULONG>(out.image_bytes.size()), &read)) &&
          read > 0) {
        out.image_bytes.resize(read);
        out.image_format = TouchBarArtFormat::Jpeg;
        out.width = static_cast<std::uint16_t>(target_px);
        out.height = static_cast<std::uint16_t>(target_px);
        return true;
      }
    }
  }
  return false;
}

void send_virtual_key_combo(std::initializer_list<WORD> vks) {
  std::vector<INPUT> inputs;
  inputs.reserve(vks.size() * 2);
  for (WORD vk : vks) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    inputs.push_back(in);
  }
  for (auto it = std::rbegin(vks); it != std::rend(vks); ++it) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = *it;
    in.ki.dwFlags = KEYEVENTF_KEYUP;
    inputs.push_back(in);
  }
  if (!inputs.empty()) {
    (void)SendInput(static_cast<UINT>(inputs.size()), inputs.data(),
                    sizeof(INPUT));
  }
}

void copy_utf8_to_clipboard(std::string_view text) {
  const std::wstring wide = utf8_to_wide(text);
  if (!OpenClipboard(nullptr)) {
    return;
  }
  EmptyClipboard();
  const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (mem != nullptr) {
    void* dst = GlobalLock(mem);
    if (dst != nullptr) {
      std::memcpy(dst, wide.c_str(), bytes);
      GlobalUnlock(mem);
      if (SetClipboardData(CF_UNICODETEXT, mem) == nullptr) {
        GlobalFree(mem);
      }
    } else {
      GlobalFree(mem);
    }
  }
  CloseClipboard();
}

bool read_master_volume(std::uint8_t& volume_pct, bool& muted) {
  ComRef<IMMDeviceEnumerator> enumerator;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                              CLSCTX_ALL, IID_PPV_ARGS(enumerator.put())))) {
    return false;
  }
  ComRef<IMMDevice> device;
  if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole,
                                                 device.put()))) {
    return false;
  }
  ComRef<IAudioEndpointVolume> ep;
  if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL,
                              nullptr, reinterpret_cast<void**>(ep.put())))) {
    return false;
  }
  float scalar = 0.0f;
  BOOL is_muted = FALSE;
  if (FAILED(ep->GetMasterVolumeLevelScalar(&scalar)) ||
      FAILED(ep->GetMute(&is_muted))) {
    return false;
  }
  volume_pct = static_cast<std::uint8_t>(
      std::clamp(std::lround(scalar * 100.0f), 0L, 100L));
  muted = (is_muted != FALSE);
  return true;
}

void set_master_volume_pct(std::int32_t pct) {
  const float scalar = std::clamp(static_cast<float>(pct) / 100.0f, 0.0f, 1.0f);
  ComRef<IMMDeviceEnumerator> enumerator;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                              CLSCTX_ALL, IID_PPV_ARGS(enumerator.put())))) {
    return;
  }
  ComRef<IMMDevice> device;
  if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole,
                                                 device.put()))) {
    return;
  }
  ComRef<IAudioEndpointVolume> ep;
  if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL,
                              nullptr, reinterpret_cast<void**>(ep.put())))) {
    return;
  }
  (void)ep->SetMasterVolumeLevelScalar(scalar, nullptr);
  if (pct > 0) {
    (void)ep->SetMute(FALSE, nullptr);
  }
}

void toggle_master_mute() {
  ComRef<IMMDeviceEnumerator> enumerator;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                              CLSCTX_ALL, IID_PPV_ARGS(enumerator.put())))) {
    return;
  }
  ComRef<IMMDevice> device;
  if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole,
                                                 device.put()))) {
    return;
  }
  ComRef<IAudioEndpointVolume> ep;
  if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL,
                              nullptr, reinterpret_cast<void**>(ep.put())))) {
    return;
  }
  BOOL is_muted = FALSE;
  if (SUCCEEDED(ep->GetMute(&is_muted))) {
    (void)ep->SetMute(is_muted ? FALSE : TRUE, nullptr);
  }
}

// Local WMI GUID copies so llvm-mingw portable builds do not require -lwbemuuid.
constexpr GUID kClsidWbemLocator = {
    0x4590f811, 0x1d3a, 0x11d0, {0x89, 0x1f, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};
constexpr GUID kIidWbemLocator = {
    0xdc12a687, 0x737f, 0x11cf, {0x88, 0x4d, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};

// Dynamic dxva2.dll DDC/CI brightness controller + WMI internal-panel controller.
// Runs exclusively on the background brightness thread so slow I2C/WMI calls
// never stall the USB link worker.
class WindowsBrightnessBackend {
 public:
  WindowsBrightnessBackend() = default;
  ~WindowsBrightnessBackend() { shutdown(); }

  void shutdown() {
    wmi_services_.reset();
    if (dxva2_ != nullptr) {
      FreeLibrary(dxva2_);
      dxva2_ = nullptr;
    }
    get_num_pm_ = nullptr;
    get_pm_ = nullptr;
    get_bright_ = nullptr;
    set_bright_ = nullptr;
    destroy_pm_ = nullptr;
  }

  bool read(std::uint8_t& out_pct) {
    if (read_wmi(out_pct)) {
      has_wmi_ = true;
      if (!probed_ddcci_) {
        probed_ddcci_ = true;
        std::uint8_t dummy = 0;
        has_ddcci_ = read_ddcci(dummy);
      }
      return true;
    }
    probed_ddcci_ = true;
    if (read_ddcci(out_pct)) {
      has_ddcci_ = true;
      return true;
    }
    return false;
  }

  bool set(std::uint8_t pct) {
    const std::uint8_t clamped = std::min<std::uint8_t>(100U, pct);
    bool any_ok = false;
    if (set_wmi(clamped)) {
      has_wmi_ = true;
      any_ok = true;
    }
    if (!has_wmi_ || has_ddcci_) {
      if (set_ddcci(clamped)) {
        has_ddcci_ = true;
        any_ok = true;
      }
    }
    return any_ok;
  }

 private:
  struct LocalPhysicalMonitor {
    HANDLE hPhysicalMonitor;
    WCHAR szPhysicalMonitorDescription[128];
  };

  using GetNumPmFn = BOOL(WINAPI*)(HMONITOR, LPDWORD);
  using GetPmFn = BOOL(WINAPI*)(HMONITOR, DWORD, LocalPhysicalMonitor*);
  using GetBrightFn = BOOL(WINAPI*)(HANDLE, LPDWORD, LPDWORD, LPDWORD);
  using SetBrightFn = BOOL(WINAPI*)(HANDLE, DWORD);
  using DestroyPmFn = BOOL(WINAPI*)(DWORD, LocalPhysicalMonitor*);

  struct BstrGuard {
    BSTR value{nullptr};
    explicit BstrGuard(const wchar_t* s) : value(s ? SysAllocString(s) : nullptr) {}
    ~BstrGuard() {
      if (value != nullptr) {
        SysFreeString(value);
      }
    }
    BstrGuard(const BstrGuard&) = delete;
    BstrGuard& operator=(const BstrGuard&) = delete;
  };

  bool ensure_wmi() {
    if (wmi_services_) {
      return true;
    }
    ComRef<IWbemLocator> locator;
    if (FAILED(CoCreateInstance(kClsidWbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                kIidWbemLocator,
                                reinterpret_cast<void**>(locator.put()))) ||
        !locator) {
      return false;
    }
    BstrGuard ns(L"ROOT\\WMI");
    if (ns.value == nullptr) {
      return false;
    }
    if (FAILED(locator->ConnectServer(ns.value, nullptr, nullptr, nullptr, 0,
                                      nullptr, nullptr, wmi_services_.put())) ||
        !wmi_services_) {
      return false;
    }
    (void)CoSetProxyBlanket(wmi_services_.get(), RPC_C_AUTHN_WINNT,
                            RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                            RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    return true;
  }

  bool read_wmi(std::uint8_t& out_pct) {
    if (!ensure_wmi()) {
      return false;
    }
    BstrGuard lang(L"WQL");
    BstrGuard query(
        L"SELECT CurrentBrightness FROM WmiMonitorBrightness WHERE Active=TRUE");
    ComRef<IEnumWbemClassObject> enumerator;
    const HRESULT hr = wmi_services_->ExecQuery(
        lang.value, query.value,
        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr,
        enumerator.put());
    if (FAILED(hr) || !enumerator) {
      if (hr == static_cast<HRESULT>(WBEM_E_TRANSPORT_FAILURE)) {
        wmi_services_.reset();
      }
      return false;
    }
    ComRef<IWbemClassObject> obj;
    ULONG returned = 0;
    if (enumerator->Next(1500, 1, obj.put(), &returned) == S_OK && returned > 0 &&
        obj) {
      VARIANT val;
      VariantInit(&val);
      if (SUCCEEDED(obj->Get(L"CurrentBrightness", 0, &val, nullptr, nullptr))) {
        int pct = -1;
        switch (val.vt) {
          case VT_UI1: pct = static_cast<int>(val.bVal); break;
          case VT_I2: pct = static_cast<int>(val.iVal); break;
          case VT_UI2: pct = static_cast<int>(val.uiVal); break;
          case VT_I4: pct = static_cast<int>(val.lVal); break;
          case VT_UI4: pct = static_cast<int>(val.ulVal); break;
          default: break;
        }
        VariantClear(&val);
        if (pct >= 0) {
          out_pct = static_cast<std::uint8_t>(std::clamp(pct, 0, 100));
          return true;
        }
      } else {
        VariantClear(&val);
      }
    }
    return false;
  }

  bool set_wmi(std::uint8_t pct) {
    if (!ensure_wmi()) {
      return false;
    }
    BstrGuard cls_name(L"WmiMonitorBrightnessMethods");
    BstrGuard method_name(L"WmiSetBrightness");
    ComRef<IWbemClassObject> cls;
    const HRESULT obj_hr = wmi_services_->GetObject(cls_name.value, 0, nullptr,
                                                    cls.put(), nullptr);
    if (FAILED(obj_hr) || !cls) {
      if (obj_hr == static_cast<HRESULT>(WBEM_E_TRANSPORT_FAILURE)) {
        wmi_services_.reset();
      }
      return false;
    }
    ComRef<IWbemClassObject> in_sig;
    if (FAILED(cls->GetMethod(method_name.value, 0, in_sig.put(), nullptr)) ||
        !in_sig) {
      return false;
    }
    ComRef<IWbemClassObject> in_params;
    if (FAILED(in_sig->SpawnInstance(0, in_params.put())) || !in_params) {
      return false;
    }
    VARIANT v_timeout;
    VariantInit(&v_timeout);
    v_timeout.vt = VT_I4;
    v_timeout.lVal = 0;
    (void)in_params->Put(L"Timeout", 0, &v_timeout, CIM_UINT32);
    VariantClear(&v_timeout);

    VARIANT v_bright;
    VariantInit(&v_bright);
    v_bright.vt = VT_UI1;
    v_bright.bVal = pct;
    (void)in_params->Put(L"Brightness", 0, &v_bright, CIM_UINT8);
    VariantClear(&v_bright);

    BstrGuard lang(L"WQL");
    BstrGuard query(
        L"SELECT __RELPATH FROM WmiMonitorBrightnessMethods WHERE Active=TRUE");
    ComRef<IEnumWbemClassObject> enumerator;
    if (FAILED(wmi_services_->ExecQuery(
            lang.value, query.value,
            WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr,
            enumerator.put())) ||
        !enumerator) {
      return false;
    }
    bool ok = false;
    while (true) {
      ComRef<IWbemClassObject> inst;
      ULONG returned = 0;
      if (enumerator->Next(1500, 1, inst.put(), &returned) != S_OK ||
          returned == 0 || !inst) {
        break;
      }
      VARIANT v_path;
      VariantInit(&v_path);
      if (SUCCEEDED(inst->Get(L"__RELPATH", 0, &v_path, nullptr, nullptr)) &&
          v_path.vt == VT_BSTR && v_path.bstrVal != nullptr) {
        if (SUCCEEDED(wmi_services_->ExecMethod(
                v_path.bstrVal, method_name.value, 0, nullptr, in_params.get(),
                nullptr, nullptr))) {
          ok = true;
        }
      }
      VariantClear(&v_path);
    }
    return ok;
  }

  bool ensure_dxva2() {
    if (get_bright_ != nullptr && set_bright_ != nullptr) {
      return true;
    }
    if (dxva2_attempted_) {
      return false;
    }
    dxva2_attempted_ = true;
    dxva2_ = LoadLibraryW(L"dxva2.dll");
    if (dxva2_ == nullptr) {
      return false;
    }
    get_num_pm_ = reinterpret_cast<GetNumPmFn>(
        GetProcAddress(dxva2_, "GetNumberOfPhysicalMonitorsFromHMONITOR"));
    get_pm_ = reinterpret_cast<GetPmFn>(
        GetProcAddress(dxva2_, "GetPhysicalMonitorsFromHMONITOR"));
    get_bright_ = reinterpret_cast<GetBrightFn>(
        GetProcAddress(dxva2_, "GetMonitorBrightness"));
    set_bright_ = reinterpret_cast<SetBrightFn>(
        GetProcAddress(dxva2_, "SetMonitorBrightness"));
    destroy_pm_ = reinterpret_cast<DestroyPmFn>(
        GetProcAddress(dxva2_, "DestroyPhysicalMonitors"));
    return get_num_pm_ != nullptr && get_pm_ != nullptr &&
           get_bright_ != nullptr && set_bright_ != nullptr &&
           destroy_pm_ != nullptr;
  }

  static std::vector<HMONITOR> enumerate_monitors_primary_first() {
    struct Entry {
      HMONITOR hmon;
      bool primary;
    };
    std::vector<Entry> entries;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR hmon, HDC, LPRECT, LPARAM lparam) -> BOOL {
          MONITORINFO info{};
          info.cbSize = sizeof(info);
          bool is_primary = false;
          if (GetMonitorInfoW(hmon, &info)) {
            is_primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
          }
          auto* out = reinterpret_cast<std::vector<Entry>*>(lparam);
          out->push_back(Entry{hmon, is_primary});
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&entries));
    std::stable_sort(entries.begin(), entries.end(),
                     [](const Entry& a, const Entry& b) {
                       return a.primary && !b.primary;
                     });
    std::vector<HMONITOR> result;
    result.reserve(entries.size());
    for (const auto& e : entries) {
      result.push_back(e.hmon);
    }
    return result;
  }

  bool read_ddcci(std::uint8_t& out_pct) {
    if (!ensure_dxva2()) {
      return false;
    }
    for (HMONITOR hmon : enumerate_monitors_primary_first()) {
      DWORD count = 0;
      if (!get_num_pm_(hmon, &count) || count == 0 || count > 16) {
        continue;
      }
      std::vector<LocalPhysicalMonitor> pms(count);
      if (!get_pm_(hmon, count, pms.data())) {
        continue;
      }
      bool found = false;
      for (DWORD i = 0; i < count; ++i) {
        DWORD min_b = 0, cur_b = 0, max_b = 0;
        if (get_bright_(pms[i].hPhysicalMonitor, &min_b, &cur_b, &max_b) &&
            max_b > min_b) {
          const double ratio = static_cast<double>(cur_b - min_b) /
                               static_cast<double>(max_b - min_b);
          out_pct = static_cast<std::uint8_t>(
              std::clamp(std::lround(ratio * 100.0), 0L, 100L));
          found = true;
          break;
        }
      }
      destroy_pm_(count, pms.data());
      if (found) {
        return true;
      }
    }
    return false;
  }

  bool set_ddcci(std::uint8_t pct) {
    if (!ensure_dxva2()) {
      return false;
    }
    bool any_ok = false;
    for (HMONITOR hmon : enumerate_monitors_primary_first()) {
      DWORD count = 0;
      if (!get_num_pm_(hmon, &count) || count == 0 || count > 16) {
        continue;
      }
      std::vector<LocalPhysicalMonitor> pms(count);
      if (!get_pm_(hmon, count, pms.data())) {
        continue;
      }
      for (DWORD i = 0; i < count; ++i) {
        DWORD min_b = 0, cur_b = 0, max_b = 0;
        if (get_bright_(pms[i].hPhysicalMonitor, &min_b, &cur_b, &max_b) &&
            max_b > min_b) {
          const DWORD target = static_cast<DWORD>(
              min_b + std::lround(static_cast<double>(max_b - min_b) *
                                  static_cast<double>(pct) / 100.0));
          if (set_bright_(pms[i].hPhysicalMonitor, target)) {
            any_ok = true;
          }
        }
      }
      destroy_pm_(count, pms.data());
    }
    return any_ok;
  }

  ComRef<IWbemServices> wmi_services_;
  HMODULE dxva2_{nullptr};
  bool dxva2_attempted_{false};
  bool probed_ddcci_{false};
  bool has_wmi_{false};
  bool has_ddcci_{false};
  GetNumPmFn get_num_pm_{nullptr};
  GetPmFn get_pm_{nullptr};
  GetBrightFn get_bright_{nullptr};
  SetBrightFn set_bright_{nullptr};
  DestroyPmFn destroy_pm_{nullptr};
};

#endif  // _WIN32

}  // namespace

struct TouchBarCoordinator::Impl {
  struct LinkSub {
    TouchBarSubscribeMessage config{};
    bool active{false};
    std::uint64_t last_sys_send_us{0};
    std::uint64_t last_media_send_us{0};
    std::uint64_t last_spectrum_send_us{0};
    std::uint32_t last_art_track_id{0};
    std::uint32_t last_lyric_track_id{0};
    std::uint32_t last_lyric_line_index{0xFFFFFFFFU};
    std::string last_app_id;
    std::uint8_t last_volume_pct{0xFF};
    std::uint16_t last_sys_flags{0};
    TouchBarImeMode last_ime_mode{TouchBarImeMode::Unknown};
  };

  struct SmtcAction {
    TouchBarActionKind kind{TouchBarActionKind::MediaPlayPause};
    std::int32_t param_i32{0};
  };

  struct LyricsResult {
    std::uint32_t track_id{0};
    std::vector<LyricLine> lines;
    std::uint32_t matched_duration_ms{0};
    std::string cover_url;
    bool is_plain_fallback{false};
    bool fetched{false};
  };

  Impl() {
#ifdef _WIN32
    http_cancel_.stop_flag = &stop_flag_;
#endif
  }
  ~Impl() { stop(); }

  void stop() {
    stop_flag_.store(true, std::memory_order_release);
    brightness_cv_.notify_all();
#ifdef _WIN32
    http_cancel_.abort_all();
#endif
    std::thread smtc, lyrics, brightness;
    {
      std::lock_guard lock(worker_mutex_);
      smtc = std::move(smtc_thread_);
      lyrics = std::move(lyrics_thread_);
      brightness = std::move(brightness_thread_);
    }
    if (smtc.joinable()) {
      smtc.join();
    }
    if (lyrics.joinable()) {
      lyrics.join();
    }
    if (brightness.joinable()) {
      brightness.join();
    }
    {
      std::lock_guard lock(worker_mutex_);
      workers_started_ = false;
    }
  }

  void ensure_workers_started() {
#ifdef _WIN32
    std::lock_guard lock(worker_mutex_);
    if (!workers_started_) {
      stop_flag_.store(false, std::memory_order_release);
      workers_started_ = true;
      smtc_thread_ = std::thread([this] { smtc_worker_loop(); });
      lyrics_thread_ = std::thread([this] { lyrics_worker_loop(); });
      brightness_thread_ = std::thread([this] { brightness_worker_loop(); });
    }
#endif
  }

  void recompute_subscription_flags() {
    bool any_active = false;
    bool any_spectrum = false;
    {
      std::lock_guard lock(sub_mutex_);
      for (const auto& [id, sub] : subs_) {
        (void)id;
        if (sub.active && sub.config.feature_mask != 0) {
          any_active = true;
          if ((sub.config.feature_mask & deskmate::protocol::kTbFeatSpectrum) !=
              0) {
            any_spectrum = true;
          }
        }
      }
    }
    any_subscribed_.store(any_active, std::memory_order_release);
    const bool prev_spectrum =
        wants_spectrum_.exchange(any_spectrum, std::memory_order_acq_rel);
    if (any_active) {
      ensure_workers_started();
    }
    if (prev_spectrum != any_spectrum) {
      SpectrumInterestCallback cb;
      {
        std::lock_guard lock(cb_mutex_);
        cb = spectrum_cb_;
      }
      if (cb) {
        cb();
      }
    }
  }

#ifdef _WIN32
  static bool probe_window_title_fallback(TouchBarMediaStateMessage& out_next) {
    struct PlayerProbe {
      std::string exe_name;
      std::string window_title;
    };
    std::vector<PlayerProbe> probes;
    EnumWindows(
        [](HWND hwnd, LPARAM lparam) -> BOOL {
          if (!IsWindowVisible(hwnd)) {
            return TRUE;
          }
          wchar_t title_buf[512] = {};
          const int title_len = GetWindowTextW(hwnd, title_buf, 512);
          if (title_len <= 0) {
            return TRUE;
          }
          DWORD pid = 0;
          GetWindowThreadProcessId(hwnd, &pid);
          if (pid == 0) {
            return TRUE;
          }
          HANDLE proc =
              OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
          if (proc == nullptr) {
            return TRUE;
          }
          wchar_t exe_buf[MAX_PATH] = {};
          DWORD exe_len = MAX_PATH;
          const BOOL ok = QueryFullProcessImageNameW(proc, 0, exe_buf, &exe_len);
          CloseHandle(proc);
          if (!ok || exe_len == 0) {
            return TRUE;
          }
          std::filesystem::path p(exe_buf);
          std::string exe = to_lower_ascii(wide_to_utf8(p.filename().c_str()));
          static constexpr const char* kKnownExes[] = {
              "sodamusic.exe", "cloudmusic.exe", "qqmusic.exe", "kugou.exe",
              "kwmusic.exe", "spotify.exe", "applemusic.exe", "foobar2000.exe",
              "vlc.exe", "lx-music-desktop.exe", "yesplaymusic.exe"};
          bool is_player = false;
          for (const char* known : kKnownExes) {
            if (exe == known) {
              is_player = true;
              break;
            }
          }
          if (!is_player) {
            return TRUE;
          }
          auto* out = reinterpret_cast<std::vector<PlayerProbe>*>(lparam);
          out->push_back(
              PlayerProbe{std::move(exe), trim_utf8(wide_to_utf8(title_buf))});
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&probes));

    for (const auto& probe : probes) {
      std::string cleaned = probe.window_title;
      const std::string friendly = friendly_media_source_name(probe.exe_name);
      for (const char* sep : {" - ", " \xe2\x80\x94 ", " | "}) {
        const std::string suffix = std::string(sep) + friendly;
        if (cleaned.size() > suffix.size() &&
            cleaned.compare(cleaned.size() - suffix.size(), suffix.size(),
                            suffix) == 0) {
          cleaned.resize(cleaned.size() - suffix.size());
          cleaned = trim_utf8(cleaned);
        }
      }
      if (cleaned.empty() || cleaned == friendly) {
        continue;
      }
      std::string title = cleaned;
      std::string artist;
      for (const char* sep : {" - ", " \xe2\x80\x94 ", " \xc2\xb7 "}) {
        const std::size_t pos = cleaned.find(sep);
        if (pos != std::string::npos && pos > 0) {
          title = trim_utf8(std::string_view(cleaned).substr(0, pos));
          artist = trim_utf8(
              std::string_view(cleaned).substr(pos + std::strlen(sep)));
          break;
        }
      }
      if (!title.empty()) {
        out_next = TouchBarMediaStateMessage{};
        out_next.playback_state = TouchBarPlaybackState::Playing;
        out_next.playback_rate_x1000 = 1000U;
        out_next.title = std::move(title);
        out_next.artist = std::move(artist);
        out_next.source_app = friendly;
        out_next.anchor_host_us = steady_now_us();
        out_next.track_id = fnv1a_32(out_next.title + "|" + out_next.artist + "|0");
        return true;
      }
    }
    return false;
  }

  void smtc_worker_loop() {
    (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    smtc_abi::WinRtRuntime rt;
    const bool winrt_ready = rt.load();
    smtc_abi::DmSessionManager* manager = nullptr;
    std::uint32_t last_thumb_track_id = 0;

    while (!stop_flag_.load(std::memory_order_acquire)) {
      if (!any_subscribed_.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        continue;
      }

      if (winrt_ready && manager == nullptr) {
        manager = smtc_abi::request_session_manager(rt, stop_flag_);
      }

      // Execute any queued SMTC media actions first.
      std::deque<SmtcAction> actions;
      {
        std::lock_guard lock(action_mutex_);
        actions.swap(pending_smtc_actions_);
      }

      smtc_abi::DmSession* session = nullptr;
      if (manager != nullptr) {
        if (FAILED(manager->GetCurrentSession(&session))) {
          session = nullptr;
          manager->Release();
          manager = nullptr;
        }
      }

      if (session != nullptr) {
        for (const auto& act : actions) {
          bool handled = false;
          smtc_abi::DmIAsyncOperation<unsigned char>* op = nullptr;
          HRESULT ahr = E_FAIL;
          switch (act.kind) {
            case TouchBarActionKind::MediaPlayPause:
              ahr = session->TryTogglePlayPauseAsync(&op);
              break;
            case TouchBarActionKind::MediaNext:
              ahr = session->TrySkipNextAsync(&op);
              break;
            case TouchBarActionKind::MediaPrev:
              ahr = session->TrySkipPreviousAsync(&op);
              break;
            case TouchBarActionKind::MediaSeekMs: {
              const std::int64_t ticks =
                  static_cast<std::int64_t>(std::max(0, act.param_i32)) *
                  10000LL;
              ahr = session->TryChangePlaybackPositionAsync(ticks, &op);
              break;
            }
            default:
              break;
          }
          if (SUCCEEDED(ahr) && op != nullptr) {
            unsigned char res_bool = 0;
            if (smtc_abi::await_async_operation(op, res_bool, stop_flag_,
                                                1200)) {
              handled = (res_bool != 0);
            }
            op->Release();
          }
          if (!handled) {
            execute_media_key_fallback(act.kind);
          }
        }

        TouchBarMediaStateMessage next{};
        std::string raw_src;
        {
          smtc_abi::DmHString hs = nullptr;
          if (SUCCEEDED(session->get_SourceAppUserModelId(&hs)) &&
              hs != nullptr) {
            raw_src = wide_to_utf8(rt.hstring_to_wstring_and_delete(hs));
          }
        }
        next.source_app = friendly_media_source_name(raw_src);

        // Media properties (Title, Artist, AlbumTitle, Thumbnail)
        smtc_abi::DmIRandomAccessStreamReference* thumb_ref = nullptr;
        {
          smtc_abi::DmIAsyncOperation<smtc_abi::DmSessionMediaProperties*>*
              props_op = nullptr;
          if (SUCCEEDED(session->TryGetMediaPropertiesAsync(&props_op)) &&
              props_op != nullptr) {
            smtc_abi::DmSessionMediaProperties* props = nullptr;
            if (smtc_abi::await_async_operation(props_op, props, stop_flag_,
                                                1200) &&
                props != nullptr) {
              auto read_hstr =
                  [&](HRESULT (STDMETHODCALLTYPE smtc_abi::DmSessionMediaProperties::*fn)(
                      smtc_abi::DmHString*)) -> std::string {
                smtc_abi::DmHString hs = nullptr;
                if (SUCCEEDED((props->*fn)(&hs)) && hs != nullptr) {
                  return trim_utf8(
                      wide_to_utf8(rt.hstring_to_wstring_and_delete(hs)));
                }
                return {};
              };
              next.title =
                  read_hstr(&smtc_abi::DmSessionMediaProperties::get_Title);
              next.artist =
                  read_hstr(&smtc_abi::DmSessionMediaProperties::get_Artist);
              next.album = read_hstr(
                  &smtc_abi::DmSessionMediaProperties::get_AlbumTitle);
              if (next.artist.empty()) {
                next.artist = read_hstr(
                    &smtc_abi::DmSessionMediaProperties::get_AlbumArtist);
              }
              (void)props->get_Thumbnail(&thumb_ref);
              props->Release();
            }
            props_op->Release();
          }
        }

        // Playback info (status, rate, controls)
        double rate = 1.0;
        {
          smtc_abi::DmSessionPlaybackInfo* pb = nullptr;
          if (SUCCEEDED(session->GetPlaybackInfo(&pb)) && pb != nullptr) {
            std::int32_t status = 3;
            if (SUCCEEDED(pb->get_PlaybackStatus(&status))) {
              if (status == 4) {
                next.playback_state = TouchBarPlaybackState::Playing;
              } else if (status == 5) {
                next.playback_state = TouchBarPlaybackState::Paused;
              } else if (status == 2) {
                next.playback_state = TouchBarPlaybackState::Buffering;
              } else {
                next.playback_state = TouchBarPlaybackState::Stopped;
              }
            }
            smtc_abi::DmIReferenceDouble* rate_ref = nullptr;
            if (SUCCEEDED(pb->get_PlaybackRate(&rate_ref)) &&
                rate_ref != nullptr) {
              double val = 1.0;
              if (SUCCEEDED(rate_ref->get_Value(&val)) && val > 0.01) {
                rate = val;
              }
              rate_ref->Release();
            }
            smtc_abi::DmSessionPlaybackControls* controls = nullptr;
            if (SUCCEEDED(pb->get_Controls(&controls)) && controls != nullptr) {
              unsigned char flag = 0;
              if (SUCCEEDED(controls->get_IsNextEnabled(&flag)) && flag != 0) {
                next.media_flags |= deskmate::protocol::kTbMediaFlagCanNext;
              }
              flag = 0;
              if (SUCCEEDED(controls->get_IsPreviousEnabled(&flag)) &&
                  flag != 0) {
                next.media_flags |= deskmate::protocol::kTbMediaFlagCanPrev;
              }
              flag = 0;
              if (SUCCEEDED(controls->get_IsPlaybackPositionEnabled(&flag)) &&
                  flag != 0) {
                next.media_flags |= deskmate::protocol::kTbMediaFlagCanSeek;
              }
              controls->Release();
            }
            pb->Release();
          }
        }
        next.playback_rate_x1000 =
            (next.playback_state == TouchBarPlaybackState::Playing)
                ? static_cast<std::uint16_t>(
                      std::clamp(std::lround(rate * 1000.0), 0L, 4000L))
                : 0U;

        // Timeline properties (Position, EndTime, LastUpdatedTime)
        std::int64_t end_ticks = 0;
        std::int64_t pos_ticks = 0;
        std::int64_t last_upd_ticks = 0;
        {
          smtc_abi::DmSessionTimelineProperties* tl = nullptr;
          if (SUCCEEDED(session->GetTimelineProperties(&tl)) && tl != nullptr) {
            (void)tl->get_EndTime(&end_ticks);
            (void)tl->get_Position(&pos_ticks);
            (void)tl->get_LastUpdatedTime(&last_upd_ticks);
            tl->Release();
          }
        }
        session->Release();

        const bool has_smtc_timeline = (end_ticks > 0 || pos_ticks > 0);
        const std::uint32_t duration_ms =
            end_ticks > 0 ? static_cast<std::uint32_t>(end_ticks / 10000LL)
                          : 0U;
        std::uint32_t pos_ms =
            pos_ticks > 0 ? static_cast<std::uint32_t>(pos_ticks / 10000LL)
                          : 0U;

        // Extrapolate from SMTC LastUpdatedTime (Windows FILETIME 100ns ticks).
        if (has_smtc_timeline &&
            next.playback_state == TouchBarPlaybackState::Playing &&
            last_upd_ticks > 0) {
          FILETIME now_ft{};
          GetSystemTimeAsFileTime(&now_ft);
          const std::int64_t now_ticks =
              static_cast<std::int64_t>(
                  (static_cast<std::uint64_t>(now_ft.dwHighDateTime) << 32U) |
                  static_cast<std::uint64_t>(now_ft.dwLowDateTime));
          if (now_ticks > last_upd_ticks) {
            const std::int64_t elapsed_ms = (now_ticks - last_upd_ticks) / 10000LL;
            if (elapsed_ms > 0 && elapsed_ms < 3'600'000LL) {
              pos_ms = static_cast<std::uint32_t>(
                  pos_ms +
                  static_cast<std::int64_t>(
                      std::llround(static_cast<double>(elapsed_ms) * rate)));
            }
          }
        }
        if (duration_ms > 0 && pos_ms > duration_ms) {
          pos_ms = duration_ms;
        }
        next.duration_ms = duration_ms;
        next.position_ms = pos_ms;
        next.anchor_host_us = steady_now_us();

        const std::string track_key =
            next.title + "|" + next.artist + "|" +
            std::to_string(duration_ms / 1000U);
        next.track_id = next.title.empty() ? 0U : fnv1a_32(track_key);

        // Fetch SMTC thumbnail once per track_id.
        if (thumb_ref != nullptr) {
          if (next.track_id != 0U && next.track_id != last_thumb_track_id) {
            last_thumb_track_id = next.track_id;
            std::vector<std::uint8_t> raw;
            if (smtc_abi::read_thumbnail_bytes(rt, thumb_ref, stop_flag_,
                                               raw)) {
              TouchBarMediaArtMessage art{};
              art.track_id = next.track_id;
              if (compress_thumbnail_to_64px_jpeg(raw, 64, art)) {
                std::lock_guard lock(media_mutex_);
                media_art_ = std::move(art);
              }
            }
          }
          thumb_ref->Release();
        }

        {
          std::lock_guard lock(media_mutex_);
          const bool track_changed = (media_state_.track_id != next.track_id);
          if (track_changed) {
            if (media_art_.has_value() &&
                media_art_->track_id != next.track_id) {
              media_art_.reset();
            }
            if (lyrics_.track_id != next.track_id) {
              lyrics_ = LyricsResult{};
            }
            if (next.track_id == 0U) {
              last_thumb_track_id = 0;
              pending_lyrics_track_id_ = 0;
              last_fetched_lyrics_id_ = 0;
            }
          } else if (!has_smtc_timeline && next.track_id != 0U) {
            // Sparse-timeline SMTC player fallback: preserve local clock
            // extrapolation and lyrics-matched duration.
            if (media_state_.playback_state == TouchBarPlaybackState::Playing &&
                next.playback_state == TouchBarPlaybackState::Playing &&
                media_state_.anchor_host_us > 0U &&
                next.anchor_host_us >= media_state_.anchor_host_us) {
              const std::uint64_t elapsed_ms =
                  (next.anchor_host_us - media_state_.anchor_host_us) / 1000ULL;
              const std::uint64_t est_pos =
                  static_cast<std::uint64_t>(media_state_.position_ms) +
                  elapsed_ms;
              next.position_ms =
                  media_state_.duration_ms > 0U
                      ? static_cast<std::uint32_t>(std::min<std::uint64_t>(
                            media_state_.duration_ms, est_pos))
                      : static_cast<std::uint32_t>(est_pos);
            } else {
              next.position_ms = media_state_.position_ms;
            }
            next.duration_ms = media_state_.duration_ms;
          }

          if (media_art_.has_value() &&
              media_art_->track_id == next.track_id) {
            next.media_flags |= deskmate::protocol::kTbMediaFlagHasArt;
          }
          if (lyrics_.track_id == next.track_id) {
            if (!lyrics_.lines.empty()) {
              next.media_flags |= deskmate::protocol::kTbMediaFlagHasLyrics;
            }
            if (next.duration_ms == 0U && lyrics_.matched_duration_ms > 0U) {
              next.duration_ms = lyrics_.matched_duration_ms;
            }
          }
          const bool pos_jumped =
              has_smtc_timeline &&
              std::abs(static_cast<std::int64_t>(media_state_.position_ms) -
                       static_cast<std::int64_t>(next.position_ms)) > 600;
          const bool changed =
              track_changed ||
              media_state_.playback_state != next.playback_state ||
              media_state_.media_flags != next.media_flags ||
              media_state_.duration_ms != next.duration_ms ||
              media_state_.title != next.title ||
              media_state_.artist != next.artist || pos_jumped;
          if (next.track_id != 0U && next.track_id != pending_lyrics_track_id_ &&
              next.track_id != lyrics_.track_id) {
            pending_lyrics_track_id_ = next.track_id;
            pending_lyrics_title_ = next.title;
            pending_lyrics_artist_ = next.artist;
            pending_lyrics_album_ = next.album;
            pending_lyrics_source_app_ = next.source_app;
            pending_lyrics_duration_ms_ = next.duration_ms;
          }
          media_state_ = std::move(next);
          if (changed) {
            media_version_++;
          }
        }
      } else {
        // No active SMTC session: forward media actions via VK_MEDIA_* and
        // fall back to window-title probing for legacy non-SMTC players.
        for (const auto& act : actions) {
          execute_media_key_fallback(act.kind);
        }
        TouchBarMediaStateMessage next{};
        next.playback_state = TouchBarPlaybackState::Stopped;
        const bool found = probe_window_title_fallback(next);
        {
          std::lock_guard lock(media_mutex_);
          const bool track_changed = (media_state_.track_id != next.track_id);
          if (track_changed) {
            media_art_.reset();
            lyrics_ = LyricsResult{};
            last_thumb_track_id = 0;
            if (!found) {
              pending_lyrics_track_id_ = 0;
              last_fetched_lyrics_id_ = 0;
            }
          } else if (found && next.track_id != 0U) {
            if (media_state_.playback_state == TouchBarPlaybackState::Playing &&
                media_state_.anchor_host_us > 0U &&
                next.anchor_host_us >= media_state_.anchor_host_us) {
              const std::uint64_t elapsed_ms =
                  (next.anchor_host_us - media_state_.anchor_host_us) / 1000ULL;
              const std::uint64_t est_pos =
                  static_cast<std::uint64_t>(media_state_.position_ms) +
                  elapsed_ms;
              next.position_ms =
                  media_state_.duration_ms > 0U
                      ? static_cast<std::uint32_t>(std::min<std::uint64_t>(
                            media_state_.duration_ms, est_pos))
                      : static_cast<std::uint32_t>(est_pos);
            } else {
              next.position_ms = media_state_.position_ms;
            }
            next.duration_ms = media_state_.duration_ms;
          }
          if (lyrics_.track_id == next.track_id) {
            if (!lyrics_.lines.empty()) {
              next.media_flags |= deskmate::protocol::kTbMediaFlagHasLyrics;
            }
            if (next.duration_ms == 0U && lyrics_.matched_duration_ms > 0U) {
              next.duration_ms = lyrics_.matched_duration_ms;
            }
          }
          if (media_art_.has_value() &&
              media_art_->track_id == next.track_id) {
            next.media_flags |= deskmate::protocol::kTbMediaFlagHasArt;
          }
          const bool changed =
              track_changed ||
              media_state_.playback_state != next.playback_state ||
              media_state_.media_flags != next.media_flags ||
              media_state_.duration_ms != next.duration_ms ||
              media_state_.title != next.title ||
              media_state_.artist != next.artist;
          if (found && next.track_id != 0U &&
              next.track_id != pending_lyrics_track_id_ &&
              next.track_id != lyrics_.track_id) {
            pending_lyrics_track_id_ = next.track_id;
            pending_lyrics_title_ = next.title;
            pending_lyrics_artist_ = next.artist;
            pending_lyrics_album_ = next.album;
            pending_lyrics_source_app_ = next.source_app;
            pending_lyrics_duration_ms_ = 0;
          }
          media_state_ = std::move(next);
          if (changed) {
            media_version_++;
          }
        }
      }

      std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }

    if (manager != nullptr) {
      manager->Release();
      manager = nullptr;
    }
    rt.unload();
    CoUninitialize();
  }

  void lyrics_worker_loop() {
    (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (!stop_flag_.load(std::memory_order_acquire)) {
      std::uint32_t target_id = 0;
      std::string title;
      std::string artist;
      std::string album;
      std::string source_app;
      std::uint32_t duration_ms = 0;
      {
        std::lock_guard lock(media_mutex_);
        if (pending_lyrics_track_id_ != 0 &&
            pending_lyrics_track_id_ != last_fetched_lyrics_id_) {
          target_id = pending_lyrics_track_id_;
          title = pending_lyrics_title_;
          artist = pending_lyrics_artist_;
          album = pending_lyrics_album_;
          source_app = pending_lyrics_source_app_;
          duration_ms = pending_lyrics_duration_ms_;
          last_fetched_lyrics_id_ = target_id;
        }
      }
      if (target_id == 0 || title.empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        continue;
      }

      LyricsResult result = fetch_lyrics_multi_source(
          target_id, title, artist, album, source_app, duration_ms);
      bool need_art_fallback = false;
      std::string fallback_cover_url = result.cover_url;
      {
        std::lock_guard lock(media_mutex_);
        if (media_state_.track_id == target_id) {
          if (media_state_.duration_ms == 0U && result.matched_duration_ms > 0U) {
            media_state_.duration_ms = result.matched_duration_ms;
            media_version_++;
          }
          lyrics_ = std::move(result);
          if (!lyrics_.lines.empty()) {
            media_state_.media_flags |= deskmate::protocol::kTbMediaFlagHasLyrics;
            media_version_++;
          }
          need_art_fallback = !fallback_cover_url.empty() &&
                              (!media_art_.has_value() ||
                               media_art_->track_id != target_id);
        }
      }
      if (need_art_fallback && !stop_flag_.load(std::memory_order_acquire)) {
        std::string fetch_url = validate_touchbar_cover_url(fallback_cover_url);
        if (!fetch_url.empty()) {
          if (fetch_url.find('?') == std::string::npos) {
            fetch_url += "?param=128y128";
          }
          std::vector<std::uint8_t> raw;
          if (http_get_url_bytes(http_cancel_, fetch_url, raw)) {
          TouchBarMediaArtMessage art{};
          art.track_id = target_id;
          if (compress_thumbnail_to_64px_jpeg(raw, 64, art)) {
            std::lock_guard lock(media_mutex_);
            if (media_state_.track_id == target_id &&
                (!media_art_.has_value() ||
                 media_art_->track_id != target_id)) {
              media_art_ = std::move(art);
              media_state_.media_flags |= deskmate::protocol::kTbMediaFlagHasArt;
              media_version_++;
            }
          }
        }
        }
      }
    }
    CoUninitialize();
  }

  enum class LyricSource { Lrclib, NetEase, QQMusic, KuGou };

  struct ScoredLyricCandidate {
    LyricSource source{LyricSource::Lrclib};
    int score{-10000};
    std::string main_lrc;
    std::string trans_lrc;
    std::uint32_t dur_ms{0};
    std::string cover_url;
  };

  static std::string_view extract_balanced_slice(std::string_view json,
                                                 std::size_t open_pos,
                                                 char open_ch,
                                                 char close_ch) {
    if (open_pos >= json.size() || json[open_pos] != open_ch) {
      return {};
    }
    int depth = 0;
    bool in_str = false;
    for (std::size_t i = open_pos; i < json.size(); ++i) {
      const char c = json[i];
      if (in_str) {
        if (c == '\\') {
          ++i;
        } else if (c == '"') {
          in_str = false;
        }
        continue;
      }
      if (c == '"') {
        in_str = true;
      } else if (c == open_ch) {
        ++depth;
      } else if (c == close_ch) {
        --depth;
        if (depth == 0) {
          return json.substr(open_pos, i - open_pos + 1);
        }
      }
    }
    return {};
  }

  static std::vector<std::string_view> extract_array_objects(
      std::string_view arr_json, std::size_t max_items) {
    std::vector<std::string_view> out;
    if (arr_json.empty() || arr_json.front() != '[') {
      return out;
    }
    std::size_t pos = 1;
    while (pos < arr_json.size() && out.size() < max_items) {
      const std::size_t obj_start = arr_json.find('{', pos);
      if (obj_start == std::string_view::npos) {
        break;
      }
      const std::string_view obj =
          extract_balanced_slice(arr_json, obj_start, '{', '}');
      if (obj.empty()) {
        break;
      }
      out.push_back(obj);
      pos = obj_start + obj.size();
    }
    return out;
  }

  static std::string_view extract_key_container(std::string_view json,
                                                std::string_view key,
                                                char open_ch,
                                                char close_ch) {
    const std::string needle = "\"" + std::string(key) + "\"";
    std::size_t pos = json.find(needle);
    if (pos == std::string_view::npos) {
      return {};
    }
    pos += needle.size();
    while (pos < json.size() &&
           (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' ||
            json[pos] == '\n' || json[pos] == ':')) {
      ++pos;
    }
    if (pos >= json.size() || json[pos] != open_ch) {
      return {};
    }
    return extract_balanced_slice(json, pos, open_ch, close_ch);
  }

  static std::string extract_artists_from_array(std::string_view arr_json) {
    std::string joined;
    for (std::string_view obj : extract_array_objects(arr_json, 8)) {
      if (auto name = extract_json_string(obj, "name");
          name.has_value() && !name->empty()) {
        if (!joined.empty()) joined += " / ";
        joined += *name;
      }
    }
    return joined;
  }

  static std::vector<std::uint32_t> decode_utf8_codepoints(
      std::string_view s) {
    std::vector<std::uint32_t> cps;
    cps.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
      const auto b0 = static_cast<unsigned char>(s[i]);
      if (b0 < 0x80U) {
        cps.push_back(b0);
        ++i;
      } else if ((b0 & 0xE0U) == 0xC0U && i + 1 < s.size()) {
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0 & 0x1FU)) << 6U) |
            (static_cast<unsigned char>(s[i + 1]) & 0x3FU);
        cps.push_back(cp);
        i += 2;
      } else if ((b0 & 0xF0U) == 0xE0U && i + 2 < s.size()) {
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0 & 0x0FU)) << 12U) |
            ((static_cast<std::uint32_t>(static_cast<unsigned char>(s[i + 1]) &
                                         0x3FU))
             << 6U) |
            (static_cast<unsigned char>(s[i + 2]) & 0x3FU);
        cps.push_back(cp);
        i += 3;
      } else if ((b0 & 0xF8U) == 0xF0U && i + 3 < s.size()) {
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0 & 0x07U)) << 18U) |
            ((static_cast<std::uint32_t>(static_cast<unsigned char>(s[i + 1]) &
                                         0x3FU))
             << 12U) |
            ((static_cast<std::uint32_t>(static_cast<unsigned char>(s[i + 2]) &
                                         0x3FU))
             << 6U) |
            (static_cast<unsigned char>(s[i + 3]) & 0x3FU);
        cps.push_back(cp);
        i += 4;
      } else {
        ++i;
      }
    }
    return cps;
  }

  static std::vector<std::uint32_t> normalize_for_match_cps(
      const std::string& raw) {
    const std::string simp = to_lower_ascii(normalize_lyrics_script_utf8(raw));
    const auto raw_cps = decode_utf8_codepoints(simp);
    std::vector<std::uint32_t> out;
    out.reserve(raw_cps.size());
    for (std::uint32_t cp : raw_cps) {
      if ((cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9') ||
          (cp >= 0x4E00U && cp <= 0x9FFFU) ||
          (cp >= 0x3400U && cp <= 0x4DBFU) ||
          (cp >= 0x3040U && cp <= 0x30FFU) ||
          (cp >= 0xAC00U && cp <= 0xD7AFU) ||
          (cp >= 0x00C0U && cp <= 0x024FU)) {
        out.push_back(cp);
      }
    }
    return out;
  }

  static double string_similarity_utf8(const std::string& a_raw,
                                       const std::string& b_raw) {
    const auto a = normalize_for_match_cps(a_raw);
    const auto b = normalize_for_match_cps(b_raw);
    if (a.empty() || b.empty()) return 0.0;
    if (a == b) return 1.0;

    auto contains_seq = [](const std::vector<std::uint32_t>& hay,
                           const std::vector<std::uint32_t>& needle) {
      if (needle.empty() || needle.size() > hay.size()) return false;
      return std::search(hay.begin(), hay.end(), needle.begin(), needle.end()) !=
             hay.end();
    };
    if (contains_seq(a, b) || contains_seq(b, a)) {
      const double min_len = static_cast<double>(std::min(a.size(), b.size()));
      const double max_len = static_cast<double>(std::max(a.size(), b.size()));
      const double ratio = min_len / std::max(1.0, max_len);
      if (ratio < 0.35) {
        return std::min(0.35, ratio * 0.9);
      }
      return 0.55 + 0.40 * ratio;
    }

    if (a.size() < 2 || b.size() < 2) return 0.0;
    std::unordered_map<std::uint64_t, int> a_bigrams;
    for (std::size_t i = 0; i + 1 < a.size(); ++i) {
      const std::uint64_t key =
          (static_cast<std::uint64_t>(a[i]) << 32U) | a[i + 1];
      a_bigrams[key]++;
    }
    int inter = 0;
    for (std::size_t i = 0; i + 1 < b.size(); ++i) {
      const std::uint64_t key =
          (static_cast<std::uint64_t>(b[i]) << 32U) | b[i + 1];
      auto it = a_bigrams.find(key);
      if (it != a_bigrams.end() && it->second > 0) {
        ++inter;
        --(it->second);
      }
    }
    return (2.0 * static_cast<double>(inter)) /
           static_cast<double>((a.size() - 1) + (b.size() - 1));
  }

  static std::vector<std::string> split_artists_utf8(const std::string& artist) {
    std::string s = artist;
    auto replace_all = [&](std::string_view from, std::string_view to) {
      std::size_t pos = 0;
      while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
      }
    };
    replace_all(" feat. ", " / ");
    replace_all(" ft. ", " / ");
    replace_all(" FEAT. ", " / ");
    replace_all(" FT. ", " / ");
    replace_all("\xe3\x80\x81", "/"); // 、
    replace_all("\xc3\x97", "/");     // ×
    replace_all(",", "/");
    replace_all("&", "/");

    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= s.size()) {
      const std::size_t slash = s.find('/', start);
      const std::string piece = trim_utf8(
          slash == std::string::npos
              ? std::string_view(s).substr(start)
              : std::string_view(s).substr(start, slash - start));
      if (!piece.empty()) parts.push_back(piece);
      if (slash == std::string::npos) break;
      start = slash + 1;
    }
    return parts;
  }

  static std::uint32_t extract_version_mask(const std::string& raw_title) {
    const std::string norm =
        to_lower_ascii(normalize_lyrics_script_utf8(raw_title));
    auto has_any = [&](std::initializer_list<const char*> needles) {
      for (const char* n : needles) {
        if (norm.find(n) != std::string::npos) return true;
      }
      return false;
    };
    std::uint32_t mask = 0;
    if (has_any({"(live", "\xef\xbc\x88live", "[live", "- live", " live", "\xe7\x8e\xb0\xe5\x9c\xba"})) mask |= (1U << 0U);
    if (has_any({"remix", "\xe6\xb7\xb7\xe9\x9f\xb3"})) mask |= (1U << 1U);
    if (has_any({"dj\xe7\x89\x88", "(dj", "\xef\xbc\x88" "dj", " dj", "dj "})) mask |= (1U << 2U);
    if (has_any({"cover", "\xe7\xbf\xbb\xe5\x94\xb1"})) mask |= (1U << 3U);
    if (has_any({"acoustic", "\xe6\x9c\xa8\xe5\x90\x89\xe4\xbb\x96", "\xe4\xb8\x8d\xe6\x8f\x92\xe7\x94\xb5", "unplugged"})) mask |= (1U << 4U);
    if (has_any({"instrumental", "\xe4\xbc\xb4\xe5\xa5\x8f", "\xe7\xba\xaf\xe9\x9f\xb3\xe4\xb9\x90", "off vocal", "karaoke"})) mask |= (1U << 5U);
    if (has_any({"sped up", "speed up", "nightcore", "\xe5\x8a\xa0\xe9\x80\x9f\xe7\x89\x88"})) mask |= (1U << 6U);
    if (has_any({"slowed", "\xe9\x99\x8d\xe9\x80\x9f\xe7\x89\x88"})) mask |= (1U << 7U);
    if (has_any({"(demo", "\xef\xbc\x88" "demo", " demo", "- demo"})) mask |= (1U << 8U);
    if (has_any({"\xe7\xb2\xa4\xe8\xaf\xad", "(\xe7\xb2\xa4)", "\xef\xbc\x88\xe7\xb2\xa4\xef\xbc\x89", "cantonese"})) mask |= (1U << 9U);
    if (has_any({"\xe5\x9b\xbd\xe8\xaf\xad", "(\xe5\x9b\xbd)", "\xef\xbc\x88\xe5\x9b\xbd\xef\xbc\x89", "mandarin"})) mask |= (1U << 10U);
    return mask;
  }

  static int source_affinity_bonus(LyricSource src,
                                   const std::string& source_app,
                                   bool prefer_chinese) {
    if (source_app == "\xe7\xbd\x91\xe6\x98\x93\xe4\xba\x91\xe9\x9f\xb3\xe4\xb9\x90") {
      return src == LyricSource::NetEase ? 15 : 0;
    }
    if (source_app == "QQ\xe9\x9f\xb3\xe4\xb9\x90") {
      return src == LyricSource::QQMusic ? 15 : 0;
    }
    if (source_app == "\xe9\x85\xb7\xe7\x8b\x97\xe9\x9f\xb3\xe4\xb9\x90") {
      return src == LyricSource::KuGou ? 15 : 0;
    }
    if (source_app == "Apple Music" || source_app == "Spotify" ||
        source_app == "Chrome" || source_app == "Edge" ||
        source_app == "Firefox") {
      if (!prefer_chinese) return src == LyricSource::Lrclib ? 12 : 0;
      return src == LyricSource::Lrclib ? 4 : 5;
    }
    if (prefer_chinese) {
      return src == LyricSource::Lrclib ? 0 : 5;
    }
    return src == LyricSource::Lrclib ? 6 : 0;
  }

  LyricsResult fetch_lyrics_multi_source(std::uint32_t track_id,
                                         const std::string& title,
                                         const std::string& artist,
                                         const std::string& album,
                                         const std::string& source_app,
                                         std::uint32_t duration_ms) {
    LyricsResult res;
    res.track_id = track_id;
    res.fetched = true;

    auto normalize_lines = [](std::vector<LyricLine>& lines) {
      for (auto& line : lines) {
        line.text = normalize_lyrics_script_utf8(line.text);
        if (!line.sub_text.empty()) {
          line.sub_text = normalize_lyrics_script_utf8(line.sub_text);
        }
      }
    };

    const auto cache_file =
        lyrics_cache_dir() / (L"v4_" + std::to_wstring(track_id) + L".lrc");
    // 1. Local disk cache
    {
      std::ifstream in(cache_file, std::ios::binary);
      if (in.is_open()) {
        std::ostringstream ss;
        ss << in.rdbuf();
        const std::string content = ss.str();
        const std::string sep = "\n===TLRC===\n";
        const std::size_t sep_pos = content.find(sep);
        const std::string lrc =
            sep_pos == std::string::npos ? content : content.substr(0, sep_pos);
        const std::string tlrc = sep_pos == std::string::npos
                                     ? std::string{}
                                     : content.substr(sep_pos + sep.size());
        res.lines = parse_lrc(lrc);
        if (!tlrc.empty()) {
          merge_translated_lrc(res.lines, tlrc);
        }
        normalize_lines(res.lines);
        if (res.lines.size() >= 2) {
          res.matched_duration_ms = res.lines.back().time_ms + 6000U;
          return res;
        }
        res.lines.clear();
      }
    }

    const std::string raw_title = trim_utf8(title);
    const std::string clean_title = sanitize_track_title(raw_title);
    const std::string main_artist = primary_artist(artist);
    const std::string clean_album = trim_utf8(album);
    const bool prefer_chinese =
        contains_cjk(raw_title) || contains_cjk(main_artist);
    const auto target_artists = split_artists_utf8(artist);
    const std::uint32_t target_tags = extract_version_mask(raw_title);

    auto score_candidate = [&](const std::string& cand_title,
                               const std::string& cand_artist,
                               const std::string& cand_album,
                               std::uint64_t cand_dur_ms,
                               LyricSource src) -> std::optional<int> {
      const std::string cand_clean = sanitize_track_title(cand_title);
      const double title_sim = std::max(
          string_similarity_utf8(cand_title, raw_title),
          string_similarity_utf8(cand_clean, clean_title));
      if (title_sim < 0.55) {
        return std::nullopt;
      }

      double artist_sim = 0.0;
      const auto cand_artists = split_artists_utf8(cand_artist);
      if (!target_artists.empty() && !cand_artists.empty()) {
        artist_sim = string_similarity_utf8(cand_artist, artist);
        for (const auto& ta : target_artists) {
          for (const auto& ca : cand_artists) {
            artist_sim = std::max(artist_sim, string_similarity_utf8(ca, ta));
          }
        }
        if (artist_sim < 0.45) {
          return std::nullopt;
        }
      }

      int dur_bonus = 0;
      if (duration_ms > 0 && cand_dur_ms > 0) {
        const double diff_s =
            std::abs(static_cast<double>(cand_dur_ms) -
                     static_cast<double>(duration_ms)) /
            1000.0;
        if (diff_s > 10.0) {
          return std::nullopt;
        } else if (diff_s <= 1.5) {
          dur_bonus = 45;
        } else if (diff_s <= 3.0) {
          dur_bonus = 30;
        } else if (diff_s <= 5.0) {
          dur_bonus = 10;
        } else if (diff_s <= 8.0) {
          dur_bonus = -10;
        } else {
          dur_bonus = -25;
        }
      }

      int score = static_cast<int>(std::lround(title_sim * 55.0));
      if (title_sim >= 0.98) score += 5;
      if (!target_artists.empty()) {
        score += static_cast<int>(std::lround(artist_sim * 45.0));
        if (artist_sim >= 0.98) score += 5;
      }
      score += dur_bonus;

      if (!clean_album.empty() && !cand_album.empty()) {
        const double album_sim = string_similarity_utf8(cand_album, clean_album);
        if (album_sim >= 0.95) score += 20;
        else if (album_sim >= 0.65) score += 10;
      }

      constexpr std::uint32_t kVariantBits = 0x1FFU; // bits 0..8
      const std::uint32_t cand_tags = extract_version_mask(cand_title);
      if (((cand_tags & kVariantBits) & ~target_tags) != 0U) score -= 35;
      if (((target_tags & kVariantBits) & ~cand_tags) != 0U) score -= 20;
      constexpr std::uint32_t kCantoneseBit = (1U << 9U);
      constexpr std::uint32_t kMandarinBit = (1U << 10U);
      if (((target_tags & kCantoneseBit) && (cand_tags & kMandarinBit)) ||
          ((target_tags & kMandarinBit) && (cand_tags & kCantoneseBit))) {
        score -= 35;
      }

      score += source_affinity_bonus(src, source_app, prefer_chinese);

      const int min_score = (duration_ms > 0) ? 78 : 68;
      if (score < min_score) {
        return std::nullopt;
      }
      return score;
    };

    auto query_lrclib = [&](const std::string& q_title,
                            const std::string& q_artist)
        -> std::optional<ScoredLyricCandidate> {
      const std::wstring headers =
          L"User-Agent: DeskMate/1.14 (https://github.com/SupremacySakura/desk-mate)\r\n";
      std::string q = "/api/get?track_name=" + url_encode(q_title);
      if (!q_artist.empty()) q += "&artist_name=" + url_encode(q_artist);
      if (!clean_album.empty()) q += "&album_name=" + url_encode(clean_album);
      if (duration_ms >= 1000U) {
        q += "&duration=" + std::to_string(duration_ms / 1000U);
      }
      const std::string body =
          http_get_utf8(http_cancel_, L"lrclib.net", utf8_to_wide(q), headers);
      if (!body.empty()) {
        if (auto synced = extract_json_string(body, "syncedLyrics");
            synced.has_value() && parse_lrc(*synced).size() >= 2) {
          const std::string ct =
              extract_json_string(body, "trackName").value_or(q_title);
          const std::string ca =
              extract_json_string(body, "artistName").value_or(q_artist);
          const std::string cal =
              extract_json_string(body, "albumName").value_or(clean_album);
          const std::uint64_t dur_s =
              extract_json_uint(body, "duration").value_or(duration_ms / 1000U);
          if (auto sc = score_candidate(ct, ca, cal, dur_s * 1000ULL,
                                        LyricSource::Lrclib)) {
            return ScoredLyricCandidate{LyricSource::Lrclib, *sc + 10, *synced,
                                        {}, static_cast<std::uint32_t>(dur_s * 1000ULL), {}};
          }
        }
      }

      std::vector<std::string> search_paths;
      {
        std::string sq = "/api/search?track_name=" + url_encode(q_title);
        if (!q_artist.empty()) sq += "&artist_name=" + url_encode(q_artist);
        if (!clean_album.empty()) sq += "&album_name=" + url_encode(clean_album);
        search_paths.push_back(std::move(sq));
      }
      if (!clean_album.empty()) {
        std::string sq = "/api/search?track_name=" + url_encode(q_title);
        if (!q_artist.empty()) sq += "&artist_name=" + url_encode(q_artist);
        search_paths.push_back(std::move(sq));
      }
      if (!q_artist.empty()) {
        search_paths.push_back("/api/search?q=" +
                               url_encode(q_title + " " + q_artist));
      }

      std::optional<ScoredLyricCandidate> best;
      for (const auto& spath : search_paths) {
        if (stop_flag_.load(std::memory_order_acquire)) {
          break;
        }
        const std::string sbody =
            http_get_utf8(http_cancel_, L"lrclib.net", utf8_to_wide(spath), headers);
        for (std::string_view obj : extract_array_objects(sbody, 10)) {
          auto synced = extract_json_string(obj, "syncedLyrics");
          if (!synced.has_value() || synced->empty()) continue;
          const std::string ct =
              extract_json_string(obj, "trackName").value_or("");
          const std::string ca =
              extract_json_string(obj, "artistName").value_or("");
          const std::string cal =
              extract_json_string(obj, "albumName").value_or("");
          const std::uint64_t dur_s =
              extract_json_uint(obj, "duration").value_or(0);
          auto sc = score_candidate(ct, ca, cal, dur_s * 1000ULL,
                                    LyricSource::Lrclib);
          if (!sc.has_value()) continue;
          if (!best.has_value() || *sc > best->score) {
            if (parse_lrc(*synced).size() >= 2) {
              best = ScoredLyricCandidate{
                  LyricSource::Lrclib, *sc, *synced, {},
                  static_cast<std::uint32_t>(dur_s * 1000ULL), {}};
            }
          }
        }
        if (best.has_value()) break;
      }
      return best;
    };

    auto query_netease = [&](const std::string& q_title,
                             const std::string& q_artist)
        -> std::optional<ScoredLyricCandidate> {
      const std::string query_str =
          q_artist.empty() ? q_title : (q_title + " " + q_artist);
      const std::wstring headers =
          L"Referer: https://music.163.com/\r\nUser-Agent: Mozilla/5.0\r\n";
      std::string search_body = http_get_utf8(
          http_cancel_, L"music.163.com",
          utf8_to_wide("/api/cloudsearch/pc?s=" + url_encode(query_str) +
                       "&type=1&limit=10"),
          headers);
      if (search_body.find("\"songs\"") == std::string::npos &&
          !stop_flag_.load(std::memory_order_acquire)) {
        search_body = http_get_utf8(
            http_cancel_, L"music.163.com",
            utf8_to_wide("/api/search/get?s=" + url_encode(query_str) +
                         "&type=1&limit=10"),
            headers);
      }
      const std::string_view songs_arr =
          extract_key_container(search_body, "songs", '[', ']');
      struct NetEaseCand {
        std::uint64_t id;
        int score;
        std::uint32_t dur_ms;
        std::string cover_url;
      };
      std::vector<NetEaseCand> cands;
      for (std::string_view song : extract_array_objects(songs_arr, 10)) {
        const auto song_id = extract_json_uint(song, "id");
        if (!song_id.has_value() || *song_id == 0) continue;
        const std::string ct = extract_json_string(song, "name").value_or("");
        auto dt_ms = extract_json_uint(song, "dt");
        if (!dt_ms.has_value()) dt_ms = extract_json_uint(song, "duration");
        std::string_view ar_arr = extract_key_container(song, "ar", '[', ']');
        if (ar_arr.empty()) ar_arr = extract_key_container(song, "artists", '[', ']');
        const std::string ca = extract_artists_from_array(ar_arr);
        std::string_view al_obj = extract_key_container(song, "al", '{', '}');
        if (al_obj.empty()) al_obj = extract_key_container(song, "album", '{', '}');
        const std::string cal =
            al_obj.empty() ? std::string{} : extract_json_string(al_obj, "name").value_or("");
        const std::string pic_url =
            al_obj.empty()
                ? std::string{}
                : validate_touchbar_cover_url(
                      extract_json_string(al_obj, "picUrl").value_or(""));
        auto sc = score_candidate(ct, ca, cal, dt_ms.value_or(0),
                                  LyricSource::NetEase);
        if (!sc.has_value()) continue;
        cands.push_back(NetEaseCand{*song_id, *sc,
                                    static_cast<std::uint32_t>(dt_ms.value_or(0)),
                                    pic_url});
      }
      std::sort(cands.begin(), cands.end(),
                [](const NetEaseCand& a, const NetEaseCand& b) {
                  return a.score > b.score;
                });
      for (std::size_t i = 0; i < std::min<std::size_t>(3, cands.size()); ++i) {
        if (stop_flag_.load(std::memory_order_acquire)) {
          break;
        }
        const std::string lyric_path =
            "/api/song/lyric?id=" + std::to_string(cands[i].id) + "&lv=1&tv=1";
        const std::string lyric_body =
            http_get_utf8(http_cancel_, L"music.163.com", utf8_to_wide(lyric_path), headers);
        const std::size_t lrc_pos = lyric_body.find("\"lrc\"");
        if (lrc_pos != std::string::npos) {
          if (auto lrc = extract_json_string(lyric_body, "lyric", lrc_pos);
              lrc.has_value() && parse_lrc(*lrc).size() >= 2) {
            std::string tlrc;
            const std::size_t tlrc_pos = lyric_body.find("\"tlyric\"");
            if (tlrc_pos != std::string::npos) {
              tlrc = extract_json_string(lyric_body, "lyric", tlrc_pos).value_or("");
            }
            return ScoredLyricCandidate{LyricSource::NetEase, cands[i].score,
                                        *lrc, std::move(tlrc), cands[i].dur_ms,
                                        cands[i].cover_url};
          }
        }
      }
      return std::nullopt;
    };

    auto query_qq = [&](const std::string& q_title,
                        const std::string& q_artist)
        -> std::optional<ScoredLyricCandidate> {
      const std::string query_str =
          q_artist.empty() ? q_title : (q_title + " " + q_artist);
      const std::wstring headers =
          L"Referer: https://y.qq.com/\r\nUser-Agent: Mozilla/5.0\r\n";
      const std::string sbody = http_get_utf8(
          http_cancel_, L"c.y.qq.com",
          utf8_to_wide("/soso/fcgi-bin/client_search_cp?w=" +
                       url_encode(query_str) + "&format=json&n=8"),
          headers);
      const std::string_view list_arr =
          extract_key_container(sbody, "list", '[', ']');
      struct QQCand {
        std::string mid;
        int score;
        std::uint32_t dur_ms;
        std::string cover_url;
      };
      std::vector<QQCand> cands;
      for (std::string_view item : extract_array_objects(list_arr, 8)) {
        const auto mid = extract_json_string(item, "songmid");
        if (!mid.has_value() || mid->empty()) continue;
        const std::string ct = extract_json_string(item, "songname").value_or("");
        const std::string_view singer_arr =
            extract_key_container(item, "singer", '[', ']');
        const std::string ca = extract_artists_from_array(singer_arr);
        const std::string cal = extract_json_string(item, "albumname").value_or("");
        const std::uint64_t interval_s =
            extract_json_uint(item, "interval").value_or(0);
        const std::string albummid =
            extract_json_string(item, "albummid").value_or("");
        const std::string cover =
            !is_valid_qq_album_mid(albummid)
                ? std::string{}
                : ("https://y.gtimg.cn/music/photo_new/T002R150x150M000" +
                   albummid + ".jpg");
        auto sc = score_candidate(ct, ca, cal, interval_s * 1000ULL,
                                  LyricSource::QQMusic);
        if (!sc.has_value()) continue;
        cands.push_back(QQCand{*mid, *sc,
                               static_cast<std::uint32_t>(interval_s * 1000ULL),
                               cover});
      }
      std::sort(cands.begin(), cands.end(),
                [](const QQCand& a, const QQCand& b) {
                  return a.score > b.score;
                });
      for (std::size_t i = 0; i < std::min<std::size_t>(3, cands.size()); ++i) {
        if (stop_flag_.load(std::memory_order_acquire)) {
          break;
        }
        const std::string lbody = http_get_utf8(
            http_cancel_, L"c.y.qq.com",
            utf8_to_wide("/lyric/fcgi-bin/fcg_query_lyric_new.fcg?songmid=" +
                         url_encode(cands[i].mid) + "&format=json&nobase64=1"),
            headers);
        if (auto lrc = extract_json_string(lbody, "lyric");
            lrc.has_value() && !lrc->empty()) {
          std::string unescaped = unescape_html_entities(*lrc);
          if (parse_lrc(unescaped).size() >= 2) {
            std::string tlrc;
            if (auto t = extract_json_string(lbody, "trans");
                t.has_value() && !t->empty()) {
              tlrc = unescape_html_entities(*t);
            }
            return ScoredLyricCandidate{LyricSource::QQMusic, cands[i].score,
                                        std::move(unescaped), std::move(tlrc),
                                        cands[i].dur_ms, cands[i].cover_url};
          }
        }
      }
      return std::nullopt;
    };

    auto query_kugou = [&](const std::string& q_title,
                           const std::string& q_artist)
        -> std::optional<ScoredLyricCandidate> {
      const std::string query_str =
          q_artist.empty() ? q_title : (q_title + " " + q_artist);
      std::string spath =
          "/search?ver=1&man=yes&client=pc&keyword=" + url_encode(query_str);
      if (duration_ms > 0) {
        spath += "&duration=" + std::to_string(duration_ms);
      }
      const std::string sbody =
          http_get_utf8(http_cancel_, L"lyrics.kugou.com", utf8_to_wide(spath));
      const std::string_view cands_arr =
          extract_key_container(sbody, "candidates", '[', ']');
      struct KgCand {
        std::string id;
        std::string key;
        int score;
        std::uint32_t dur_ms;
      };
      std::vector<KgCand> cands;
      for (std::string_view item : extract_array_objects(cands_arr, 8)) {
        const auto kid = extract_json_string(item, "id");
        const auto akey = extract_json_string(item, "accesskey");
        if (!kid.has_value() || !akey.has_value() || kid->empty() ||
            akey->empty()) {
          continue;
        }
        const std::string ct = extract_json_string(item, "song").value_or("");
        const std::string ca = extract_json_string(item, "singer").value_or("");
        const std::uint64_t cdur = extract_json_uint(item, "duration").value_or(0);
        auto sc = score_candidate(ct, ca, "", cdur, LyricSource::KuGou);
        if (!sc.has_value()) continue;
        cands.push_back(KgCand{*kid, *akey, *sc, static_cast<std::uint32_t>(cdur)});
      }
      std::sort(cands.begin(), cands.end(),
                [](const KgCand& a, const KgCand& b) {
                  return a.score > b.score;
                });
      for (std::size_t i = 0; i < std::min<std::size_t>(2, cands.size()); ++i) {
        if (stop_flag_.load(std::memory_order_acquire)) {
          break;
        }
        const std::string dpath =
            "/download?ver=1&client=pc&id=" + url_encode(cands[i].id) +
            "&accesskey=" + url_encode(cands[i].key) +
            "&fmt=lrc&charset=utf8";
        const std::string dbody =
            http_get_utf8(http_cancel_, L"lyrics.kugou.com", utf8_to_wide(dpath));
        if (auto b64 = extract_json_string(dbody, "content");
            b64.has_value() && !b64->empty()) {
          std::string decoded = base64_decode_utf8(*b64);
          if (parse_lrc(decoded).size() >= 2) {
            return ScoredLyricCandidate{LyricSource::KuGou, cands[i].score,
                                        std::move(decoded), {}, cands[i].dur_ms,
                                        {}};
          }
        }
      }
      return std::nullopt;
    };

    auto run_parallel_stage = [&](const std::string& q_title,
                                  const std::string& q_artist)
        -> std::optional<ScoredLyricCandidate> {
      std::array<std::optional<ScoredLyricCandidate>, 4> slot;
      std::thread t0([&] { slot[0] = query_lrclib(q_title, q_artist); });
      std::thread t1([&] { slot[1] = query_netease(q_title, q_artist); });
      std::thread t2([&] { slot[2] = query_qq(q_title, q_artist); });
      std::thread t3([&] { slot[3] = query_kugou(q_title, q_artist); });
      t0.join();
      t1.join();
      t2.join();
      t3.join();

      std::optional<ScoredLyricCandidate> best;
      for (auto& cand : slot) {
        if (cand.has_value() &&
            (!best.has_value() || cand->score > best->score)) {
          best = std::move(cand);
        }
      }
      return best;
    };

    // Stage 1: preserve raw title version qualifiers + album for exact match.
    auto winner = run_parallel_stage(raw_title, main_artist);

    // Stage 2: fallback to sanitized title only if Stage 1 had no passing match.
    if (!winner.has_value() && !stop_flag_.load(std::memory_order_acquire) &&
        to_lower_ascii(clean_title) != to_lower_ascii(raw_title)) {
      winner = run_parallel_stage(clean_title, main_artist);
    }

    if (winner.has_value() && !winner->main_lrc.empty()) {
      res.lines = parse_lrc(winner->main_lrc);
      if (!winner->trans_lrc.empty()) {
        merge_translated_lrc(res.lines, winner->trans_lrc);
      }
      normalize_lines(res.lines);
      res.matched_duration_ms = winner->dur_ms;
      if (res.matched_duration_ms == 0U && !res.lines.empty()) {
        res.matched_duration_ms = res.lines.back().time_ms + 6000U;
      }
      if (!winner->cover_url.empty()) {
        res.cover_url = winner->cover_url;
      }
      if (res.lines.size() >= 2) {
        std::ofstream out(cache_file, std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
          out << winner->main_lrc;
          if (!winner->trans_lrc.empty()) {
            out << "\n===TLRC===\n" << winner->trans_lrc;
          }
        }
      }
    }
    return res;
  }

  static void execute_media_key_fallback(TouchBarActionKind kind) {
    switch (kind) {
      case TouchBarActionKind::MediaPlayPause:
        send_virtual_key_combo({VK_MEDIA_PLAY_PAUSE});
        break;
      case TouchBarActionKind::MediaNext:
        send_virtual_key_combo({VK_MEDIA_NEXT_TRACK});
        break;
      case TouchBarActionKind::MediaPrev:
        send_virtual_key_combo({VK_MEDIA_PREV_TRACK});
        break;
      default:
        break;
    }
  }

  void brightness_worker_loop() {
    (void)CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WindowsBrightnessBackend backend;
    std::uint64_t next_poll_us = 0;

    while (!stop_flag_.load(std::memory_order_acquire)) {
      std::optional<std::uint8_t> target_pct;
      {
        std::unique_lock lock(brightness_mutex_);
        if (!has_pending_brightness_) {
          const auto wait_ms = any_subscribed_.load(std::memory_order_acquire)
                                   ? std::chrono::milliseconds(500)
                                   : std::chrono::milliseconds(1000);
          brightness_cv_.wait_for(lock, wait_ms, [this] {
            return stop_flag_.load(std::memory_order_acquire) ||
                   has_pending_brightness_;
          });
        }
        if (stop_flag_.load(std::memory_order_acquire)) {
          break;
        }
        if (has_pending_brightness_) {
          target_pct = pending_brightness_pct_;
          has_pending_brightness_ = false;
        }
      }

      if (target_pct.has_value()) {
        if (backend.set(*target_pct)) {
          cached_brightness_pct_.store(*target_pct, std::memory_order_release);
          cached_brightness_valid_.store(true, std::memory_order_release);
        }
        next_poll_us = steady_now_us() + 2'000'000ULL;
        continue;
      }

      if (!any_subscribed_.load(std::memory_order_acquire)) {
        continue;
      }
      const std::uint64_t now_us = steady_now_us();
      if (now_us >= next_poll_us &&
          now_us >= brightness_holdoff_until_us_.load(std::memory_order_acquire)) {
        std::uint8_t pct = 0;
        if (backend.read(pct)) {
          cached_brightness_pct_.store(pct, std::memory_order_release);
          cached_brightness_valid_.store(true, std::memory_order_release);
        }
        next_poll_us = steady_now_us() + 3'000'000ULL;
      }
    }

    backend.shutdown();
    CoUninitialize();
  }

  TouchBarSystemStateMessage collect_system_state() {
    const std::uint64_t sample_now_us = steady_now_us();
    {
      std::lock_guard lock(sys_state_mutex_);
      if (has_cached_sys_state_ && sample_now_us >= cached_sys_state_at_us_ &&
          (sample_now_us - cached_sys_state_at_us_) < 100'000ULL) {
        return cached_sys_state_;
      }
    }

    TouchBarSystemStateMessage msg{};
    msg.host_epoch_ms = epoch_now_ms();

    // Foreground window & process name
    HWND fg = GetForegroundWindow();
    if (fg != nullptr) {
      DWORD pid = 0;
      const DWORD tid = GetWindowThreadProcessId(fg, &pid);
      if (pid != 0) {
        HANDLE proc =
            OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (proc != nullptr) {
          wchar_t path_buf[MAX_PATH]{};
          DWORD len = MAX_PATH;
          if (QueryFullProcessImageNameW(proc, 0, path_buf, &len) && len > 0) {
            const std::filesystem::path p(path_buf);
            const std::string exe = wide_to_utf8(p.filename().wstring());
            msg.app_id = exe;
            msg.app_name = wide_to_utf8(p.stem().wstring());
            msg.app_category = classify_app_exe(exe);
          }
          CloseHandle(proc);
        }
      }
      // IME state
      const HKL hkl = GetKeyboardLayout(tid);
      const WORD lang_id = LOWORD(reinterpret_cast<std::uintptr_t>(hkl));
      const WORD primary_lang = PRIMARYLANGID(lang_id);
      if (primary_lang == LANG_CHINESE) {
        bool native_mode = true;
        HWND ime_wnd = ImmGetDefaultIMEWnd(fg);
        if (ime_wnd != nullptr) {
          DWORD_PTR open_res = 0;
          DWORD_PTR conv_res = 0;
          const bool open_ok =
              SendMessageTimeoutW(ime_wnd, WM_IME_CONTROL,
                                  0x0005 /* IMC_GETOPENSTATUS */, 0,
                                  SMTO_ABORTIFHUNG | SMTO_BLOCK, 30,
                                  &open_res) != 0;
          const bool conv_ok =
              SendMessageTimeoutW(ime_wnd, WM_IME_CONTROL,
                                  0x0001 /* IMC_GETCONVERSIONMODE */, 0,
                                  SMTO_ABORTIFHUNG | SMTO_BLOCK, 30,
                                  &conv_res) != 0;
          native_mode = open_ok && conv_ok && (open_res != 0) &&
                        ((conv_res & IME_CMODE_NATIVE) != 0);
        }
        msg.ime_mode =
            native_mode ? TouchBarImeMode::Zh : TouchBarImeMode::Ascii;
        msg.ime_label = native_mode ? "中" : "英";
      } else if (primary_lang == LANG_JAPANESE) {
        msg.ime_mode = TouchBarImeMode::Ja;
        msg.ime_label = "あ";
      } else if (primary_lang == LANG_KOREAN) {
        msg.ime_mode = TouchBarImeMode::Ko;
        msg.ime_label = "한";
      } else {
        msg.ime_mode = TouchBarImeMode::Ascii;
        msg.ime_label = "EN";
      }
    }

    if ((GetKeyState(VK_CAPITAL) & 0x0001) != 0) {
      msg.state_flags |= deskmate::protocol::kTbSysFlagCapsLock;
    }

    // CoreAudio master volume & mute
    std::uint8_t vol = 0;
    bool muted = false;
    if (read_master_volume(vol, muted)) {
      msg.volume_pct = vol;
      msg.state_flags |= deskmate::protocol::kTbSysFlagVolumeValid;
      if (muted) {
        msg.state_flags |= deskmate::protocol::kTbSysFlagMuted;
      }
    }

    // Display brightness (cached asynchronously by brightness_worker_loop)
    if (cached_brightness_valid_.load(std::memory_order_acquire)) {
      msg.brightness_pct = cached_brightness_pct_.load(std::memory_order_acquire);
      msg.state_flags |= deskmate::protocol::kTbSysFlagBrightnessValid;
    }

    // CPU usage delta
    FILETIME idle_ft{}, kernel_ft{}, user_ft{};
    if (GetSystemTimes(&idle_ft, &kernel_ft, &user_ft)) {
      auto to_u64 = [](const FILETIME& ft) -> std::uint64_t {
        return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32U) |
               static_cast<std::uint64_t>(ft.dwLowDateTime);
      };
      const std::uint64_t idle = to_u64(idle_ft);
      const std::uint64_t total = to_u64(kernel_ft) + to_u64(user_ft);
      std::lock_guard lock(sys_state_mutex_);
      if (prev_cpu_total_ > 0 && total > prev_cpu_total_) {
        const std::uint64_t d_total = total - prev_cpu_total_;
        const std::uint64_t d_idle =
            idle >= prev_cpu_idle_ ? (idle - prev_cpu_idle_) : 0ULL;
        const double busy =
            100.0 * static_cast<double>(d_total - std::min(d_total, d_idle)) /
            static_cast<double>(d_total);
        cached_cpu_pct_ = static_cast<std::uint8_t>(
            std::clamp(std::lround(busy), 0L, 100L));
      }
      prev_cpu_idle_ = idle;
      prev_cpu_total_ = total;
      msg.cpu_pct = cached_cpu_pct_;
    } else {
      std::lock_guard lock(sys_state_mutex_);
      msg.cpu_pct = cached_cpu_pct_;
    }

    // RAM usage
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
      msg.mem_pct = static_cast<std::uint8_t>(
          std::min<DWORD>(100U, mem.dwMemoryLoad));
    }

    // Battery status
    SYSTEM_POWER_STATUS pwr{};
    if (GetSystemPowerStatus(&pwr) && pwr.BatteryLifePercent <= 100 &&
        (pwr.BatteryFlag & 128) == 0) {
      msg.battery_pct = pwr.BatteryLifePercent;
      msg.state_flags |= deskmate::protocol::kTbSysFlagBatteryValid;
      if (pwr.ACLineStatus == 1) {
        msg.state_flags |= deskmate::protocol::kTbSysFlagCharging;
      }
    }

    {
      std::lock_guard lock(sys_state_mutex_);
      cached_sys_state_ = msg;
      cached_sys_state_at_us_ = sample_now_us;
      has_cached_sys_state_ = true;
    }
    return msg;
  }

  void execute_action(const TouchBarActionMessage& act,
                      const TouchBarLinkPolicy& policy) {
    if (!is_touchbar_action_allowed(act.action_kind, policy)) {
      return;
    }
    switch (act.action_kind) {
      case TouchBarActionKind::SetVolumeAbsolute:
        set_master_volume_pct(act.param_i32);
        break;
      case TouchBarActionKind::ToggleMute:
        toggle_master_mute();
        break;
      case TouchBarActionKind::MediaPlayPause:
      case TouchBarActionKind::MediaNext:
      case TouchBarActionKind::MediaPrev:
      case TouchBarActionKind::MediaSeekMs: {
        constexpr std::size_t kMaxPendingSmtcActions = 32;
        std::lock_guard lock(action_mutex_);
        if (pending_smtc_actions_.size() >= kMaxPendingSmtcActions) {
          pending_smtc_actions_.pop_front();
        }
        pending_smtc_actions_.push_back(SmtcAction{act.action_kind,
                                                   act.param_i32});
        break;
      }
      case TouchBarActionKind::CopyTextToClipboard:
        if (!act.payload.empty()) {
          ClipboardWriteCallback cb;
          {
            std::lock_guard lock(cb_mutex_);
            cb = clipboard_cb_;
          }
          if (cb) {
            cb(act.payload);
          } else {
            copy_utf8_to_clipboard(act.payload);
          }
        }
        break;
      case TouchBarActionKind::SwitchInputMethod:
        send_virtual_key_combo({VK_LWIN, VK_SPACE});
        break;
      case TouchBarActionKind::LockScreen:
        (void)LockWorkStation();
        break;
      case TouchBarActionKind::TriggerScreenshot:
        send_virtual_key_combo({VK_LWIN, VK_LSHIFT, 'S'});
        break;
      case TouchBarActionKind::SetBrightnessAbsolute: {
        const auto pct = static_cast<std::uint8_t>(
            std::clamp<std::int32_t>(act.param_i32, 0, 100));
        {
          std::lock_guard lock(brightness_mutex_);
          pending_brightness_pct_ = pct;
          has_pending_brightness_ = true;
        }
        if (cached_brightness_valid_.load(std::memory_order_acquire)) {
          cached_brightness_pct_.store(pct, std::memory_order_release);
        }
        brightness_holdoff_until_us_.store(steady_now_us() + 1'500'000ULL,
                                           std::memory_order_release);
        brightness_cv_.notify_one();
        break;
      }
      case TouchBarActionKind::ActivateApp:
      default:
        break;
    }
  }
#else
  TouchBarSystemStateMessage collect_system_state() {
    TouchBarSystemStateMessage msg{};
    msg.host_epoch_ms = epoch_now_ms();
    return msg;
  }
  void execute_action(const TouchBarActionMessage& act,
                      const TouchBarLinkPolicy& policy) {
    if (!is_touchbar_action_allowed(act.action_kind, policy)) {
      return;
    }
    if (act.action_kind == TouchBarActionKind::CopyTextToClipboard &&
        !act.payload.empty()) {
      ClipboardWriteCallback cb;
      {
        std::lock_guard lock(cb_mutex_);
        cb = clipboard_cb_;
      }
      if (cb) {
        cb(act.payload);
      }
    }
  }
#endif

  std::mutex sub_mutex_;
  std::unordered_map<std::uint64_t, LinkSub> subs_;
  std::atomic<bool> any_subscribed_{false};
  std::atomic<bool> wants_spectrum_{false};

  std::mutex cb_mutex_;
  SpectrumInterestCallback spectrum_cb_;
  ClipboardWriteCallback clipboard_cb_;

  std::mutex worker_mutex_;
  bool workers_started_{false};
  std::atomic<bool> stop_flag_{false};
#ifdef _WIN32
  HttpCancelState http_cancel_;
#endif
  std::thread smtc_thread_;
  std::thread lyrics_thread_;
  std::thread brightness_thread_;

  std::mutex brightness_mutex_;
  std::condition_variable brightness_cv_;
  bool has_pending_brightness_{false};
  std::uint8_t pending_brightness_pct_{0};
  std::atomic<bool> cached_brightness_valid_{false};
  std::atomic<std::uint8_t> cached_brightness_pct_{0xFF};
  std::atomic<std::uint64_t> brightness_holdoff_until_us_{0};

  std::mutex action_mutex_;
  std::deque<SmtcAction> pending_smtc_actions_;

  std::mutex media_mutex_;
  TouchBarMediaStateMessage media_state_{};
  std::uint64_t media_version_{0};
  std::unordered_map<std::uint64_t, std::uint64_t> link_media_version_;
  std::optional<TouchBarMediaArtMessage> media_art_;
  LyricsResult lyrics_{};
  std::uint32_t pending_lyrics_track_id_{0};
  std::uint32_t last_fetched_lyrics_id_{0};
  std::string pending_lyrics_title_;
  std::string pending_lyrics_artist_;
  std::string pending_lyrics_album_;
  std::string pending_lyrics_source_app_;
  std::uint32_t pending_lyrics_duration_ms_{0};

  AudioSpectrumAnalyzer spectrum_;
  std::mutex sys_state_mutex_;
  TouchBarSystemStateMessage cached_sys_state_{};
  std::uint64_t cached_sys_state_at_us_{0};
  bool has_cached_sys_state_{false};
  std::uint64_t prev_cpu_idle_{0};
  std::uint64_t prev_cpu_total_{0};
  std::uint8_t cached_cpu_pct_{0};
};

TouchBarCoordinator::TouchBarCoordinator() : impl_(std::make_unique<Impl>()) {}

TouchBarCoordinator::~TouchBarCoordinator() = default;

void TouchBarCoordinator::set_spectrum_interest_callback(
    SpectrumInterestCallback cb) {
  std::lock_guard lock(impl_->cb_mutex_);
  impl_->spectrum_cb_ = std::move(cb);
}

void TouchBarCoordinator::set_clipboard_write_callback(
    ClipboardWriteCallback cb) {
  std::lock_guard lock(impl_->cb_mutex_);
  impl_->clipboard_cb_ = std::move(cb);
}

void TouchBarCoordinator::handle_incoming(std::uint64_t link_id,
                                          const ReceivedTouchBarMessage& msg,
                                          const SendFn& send,
                                          const TouchBarLinkPolicy& policy) {
  if (msg.opcode == ControlOpcode::TouchBarSubscribe) {
    const auto decoded = deskmate::protocol::decode_touch_bar_subscribe(msg.body);
    if (!decoded) {
      return;
    }
    const auto& sub_msg = decoded.value();
    {
      std::lock_guard lock(impl_->sub_mutex_);
      auto& entry = impl_->subs_[link_id];
      entry.config = sub_msg;
      entry.active = (sub_msg.feature_mask != 0U);
      entry.last_sys_send_us = 0;
      entry.last_media_send_us = 0;
      entry.last_art_track_id = 0;
      entry.last_lyric_track_id = 0;
      entry.last_lyric_line_index = 0xFFFFFFFFU;
    }
    {
      std::lock_guard lock(impl_->media_mutex_);
      impl_->link_media_version_[link_id] = 0;
    }
    impl_->recompute_subscription_flags();

    if (send) {
      TouchBarSubscribeMessage ack = sub_msg;
      ack.flags |= deskmate::protocol::kTouchBarFlagAck;
      if (auto encoded = deskmate::protocol::encode_touch_bar_subscribe(ack)) {
        send(ControlOpcode::TouchBarSubscribe, std::move(encoded.value()));
      }
    }
    return;
  }

  if (msg.opcode == ControlOpcode::TouchBarAction) {
    const auto decoded = deskmate::protocol::decode_touch_bar_action(msg.body);
    if (!decoded) {
      return;
    }
    impl_->execute_action(decoded.value(), policy);
  }
}

void TouchBarCoordinator::tick(std::uint64_t link_id, const SendFn& send) {
  if (!send || !impl_->any_subscribed_.load(std::memory_order_acquire)) {
    return;
  }

  Impl::LinkSub sub_copy;
  {
    std::lock_guard lock(impl_->sub_mutex_);
    const auto it = impl_->subs_.find(link_id);
    if (it == impl_->subs_.end() || !it->second.active) {
      return;
    }
    sub_copy = it->second;
  }

  const std::uint64_t now_us = steady_now_us();

  // 1. System State (0x11)
  if ((sub_copy.config.feature_mask & deskmate::protocol::kTbFeatSystemState) !=
      0U) {
    const std::uint64_t interval_us =
        1'000'000ULL /
        std::max<std::uint64_t>(1ULL, sub_copy.config.system_stats_hz);
    const bool due = sub_copy.last_sys_send_us == 0 ||
                     (now_us >= sub_copy.last_sys_send_us &&
                      (now_us - sub_copy.last_sys_send_us) >= interval_us);
    if (due) {
      const auto sys = impl_->collect_system_state();
      if (auto encoded = deskmate::protocol::encode_touch_bar_system_state(sys)) {
        send(ControlOpcode::TouchBarSystemState, std::move(encoded.value()));
      }
      std::lock_guard lock(impl_->sub_mutex_);
      if (auto it = impl_->subs_.find(link_id); it != impl_->subs_.end()) {
        it->second.last_sys_send_us = now_us;
        it->second.last_app_id = sys.app_id;
        it->second.last_volume_pct = sys.volume_pct;
        it->second.last_sys_flags = sys.state_flags;
        it->second.last_ime_mode = sys.ime_mode;
      }
    }
  }

  // 2. Media State (0x12), Media Art (0x14), and Synced Lyrics (0x13)
  const bool want_media =
      (sub_copy.config.feature_mask & deskmate::protocol::kTbFeatMediaState) !=
      0U;
  const bool want_art =
      (sub_copy.config.feature_mask & deskmate::protocol::kTbFeatMediaArt) !=
      0U;
  const bool want_lyrics =
      (sub_copy.config.feature_mask & deskmate::protocol::kTbFeatLyrics) != 0U;

  if (want_media || want_art || want_lyrics) {
    TouchBarMediaStateMessage media_snap{};
    std::optional<TouchBarMediaArtMessage> art_snap;
    std::optional<TouchBarLyricStateMessage> lyric_snap;
    bool send_media = false;

    {
      std::lock_guard lock(impl_->media_mutex_);
      media_snap = impl_->media_state_;
      const std::uint64_t ver = impl_->media_version_;
      const auto ver_it = impl_->link_media_version_.find(link_id);
      const bool ver_changed =
          (ver_it == impl_->link_media_version_.end() || ver_it->second != ver);
      if (want_media &&
          (ver_changed || sub_copy.last_media_send_us == 0 ||
           (media_snap.playback_state == TouchBarPlaybackState::Playing &&
            now_us > sub_copy.last_media_send_us &&
            (now_us - sub_copy.last_media_send_us) >= 3'000'000ULL))) {
        send_media = true;
        impl_->link_media_version_[link_id] = ver;
      }

      if (want_art && impl_->media_art_.has_value() &&
          impl_->media_art_->track_id != 0U &&
          impl_->media_art_->track_id == media_snap.track_id &&
          sub_copy.last_art_track_id != impl_->media_art_->track_id) {
        art_snap = impl_->media_art_;
      }

      if (want_lyrics && media_snap.track_id != 0U &&
          impl_->lyrics_.track_id == media_snap.track_id &&
          !impl_->lyrics_.lines.empty()) {
        // Compute current extrapolated playback position in ms.
        std::uint32_t cur_pos_ms = media_snap.position_ms;
        if (media_snap.playback_state == TouchBarPlaybackState::Playing &&
            now_us > media_snap.anchor_host_us) {
          const double dt_ms =
              static_cast<double>(now_us - media_snap.anchor_host_us) / 1000.0;
          const double rate =
              static_cast<double>(media_snap.playback_rate_x1000) / 1000.0;
          cur_pos_ms += static_cast<std::uint32_t>(std::llround(dt_ms * rate));
        }

        const std::uint32_t eval_pos_ms =
            (media_snap.playback_state == TouchBarPlaybackState::Playing)
                ? (cur_pos_ms + 220U)
                : cur_pos_ms;

        const auto& lines = impl_->lyrics_.lines;
        auto it = std::upper_bound(
            lines.begin(), lines.end(), eval_pos_ms,
            [](std::uint32_t t, const LyricLine& line) {
              return t < line.time_ms;
            });
        if (it == lines.begin()) {
          // Intro before first lyric line: send clearing/preview packet.
          constexpr std::uint32_t kIntroIdx = 0xFFFFFFFEU;
          if (sub_copy.last_lyric_track_id != media_snap.track_id ||
              sub_copy.last_lyric_line_index != kIntroIdx) {
            TouchBarLyricStateMessage lm{};
            lm.track_id = media_snap.track_id;
            lm.line_index = kIntroIdx;
            lm.line_start_ms = 0U;
            lm.line_end_ms = lines.front().time_ms;
            lm.next_text = lines.front().text;
            lyric_snap = std::move(lm);
          }
        } else {
          const std::size_t idx = static_cast<std::size_t>((it - lines.begin()) - 1);
          if (sub_copy.last_lyric_track_id != media_snap.track_id ||
              sub_copy.last_lyric_line_index != static_cast<std::uint32_t>(idx)) {
            TouchBarLyricStateMessage lm{};
            lm.track_id = media_snap.track_id;
            lm.line_index = static_cast<std::uint32_t>(idx);
            lm.line_start_ms = lines[idx].time_ms;
            lm.line_end_ms =
                (idx + 1 < lines.size())
                    ? lines[idx + 1].time_ms
                    : std::max(media_snap.duration_ms, lines[idx].time_ms + 5000U);
            lm.text = lines[idx].text;
            if ((sub_copy.config.flags & deskmate::protocol::kTouchBarFlagPreferSub) !=
                0U) {
              lm.sub_text = lines[idx].sub_text;
            }
            if (idx + 1 < lines.size()) {
              lm.next_text = lines[idx + 1].text;
            }
            lyric_snap = std::move(lm);
          }
        }
      }
    }

    if (send_media) {
      if (auto encoded =
              deskmate::protocol::encode_touch_bar_media_state(media_snap)) {
        send(ControlOpcode::TouchBarMediaState, std::move(encoded.value()));
      }
      std::lock_guard lock(impl_->sub_mutex_);
      if (auto it = impl_->subs_.find(link_id); it != impl_->subs_.end()) {
        it->second.last_media_send_us = now_us;
      }
    }

    if (art_snap.has_value()) {
      if (auto encoded =
              deskmate::protocol::encode_touch_bar_media_art(*art_snap)) {
        send(ControlOpcode::TouchBarMediaArt, std::move(encoded.value()));
      }
      std::lock_guard lock(impl_->sub_mutex_);
      if (auto it = impl_->subs_.find(link_id); it != impl_->subs_.end()) {
        it->second.last_art_track_id = art_snap->track_id;
      }
    }

    if (lyric_snap.has_value()) {
      if (auto encoded =
              deskmate::protocol::encode_touch_bar_lyric_state(*lyric_snap)) {
        send(ControlOpcode::TouchBarLyricState, std::move(encoded.value()));
      }
      std::lock_guard lock(impl_->sub_mutex_);
      if (auto it = impl_->subs_.find(link_id); it != impl_->subs_.end()) {
        it->second.last_lyric_track_id = lyric_snap->track_id;
        it->second.last_lyric_line_index = lyric_snap->line_index;
      }
    }
  }

  // 3. Real-time 16-band Audio Spectrum (0x15)
  if ((sub_copy.config.feature_mask & deskmate::protocol::kTbFeatSpectrum) !=
      0U) {
    const std::uint64_t hz =
        std::clamp<std::uint64_t>(sub_copy.config.spectrum_hz, 5ULL, 30ULL);
    const std::uint64_t interval_us = 1'000'000ULL / hz;
    if (sub_copy.last_spectrum_send_us == 0 ||
        (now_us >= sub_copy.last_spectrum_send_us &&
         (now_us - sub_copy.last_spectrum_send_us) >= interval_us)) {
      std::uint32_t spec_track_id = 0;
      bool spec_playing = false;
      {
        std::lock_guard lock(impl_->media_mutex_);
        spec_track_id = impl_->media_state_.track_id;
        spec_playing =
            (impl_->media_state_.playback_state == TouchBarPlaybackState::Playing);
      }
      if (auto spec = impl_->spectrum_.compute_frame(
              sub_copy.config.spectrum_bands, spec_track_id, spec_playing)) {
        if (auto encoded =
                deskmate::protocol::encode_touch_bar_spectrum(*spec)) {
          send(ControlOpcode::TouchBarSpectrum, std::move(encoded.value()));
        }
      }
      std::lock_guard lock(impl_->sub_mutex_);
      if (auto it = impl_->subs_.find(link_id); it != impl_->subs_.end()) {
        it->second.last_spectrum_send_us = now_us;
      }
    }
  }
}

void TouchBarCoordinator::on_link_disconnected(std::uint64_t link_id) {
  {
    std::lock_guard lock(impl_->sub_mutex_);
    impl_->subs_.erase(link_id);
  }
  {
    std::lock_guard lock(impl_->media_mutex_);
    impl_->link_media_version_.erase(link_id);
  }
  impl_->recompute_subscription_flags();
}

void TouchBarCoordinator::stop() { impl_->stop(); }

bool TouchBarCoordinator::wants_audio_spectrum() const {
  return impl_->wants_spectrum_.load(std::memory_order_acquire);
}

void TouchBarCoordinator::ingest_audio_pcm(const std::uint8_t* pcm_s16le,
                                           std::size_t byte_count) {
  if (!wants_audio_spectrum()) {
    return;
  }
  impl_->spectrum_.ingest_pcm_s16le(pcm_s16le, byte_count);
}

}  // namespace deskmate::windows
