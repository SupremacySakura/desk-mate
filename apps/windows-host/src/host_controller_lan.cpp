#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

#include "deskmate/windows/host_controller.hpp"
#include "deskmate/windows/host_session.hpp"
#include "deskmate/windows/lan_link_transport.hpp"

#include "deskmate/platform/lan_socket.hpp"
#include "deskmate/platform/utf8_path.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <cstdio>
#include <random>
#include <unordered_set>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#include <iphlpapi.h>
#include <windns.h>
#endif

namespace deskmate::windows {

namespace {

#ifdef _WIN32
[[nodiscard]] char ascii_lower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

[[nodiscard]] bool starts_with_ci(std::string_view text,
                                  std::string_view prefix) noexcept {
  if (text.size() < prefix.size()) {
    return false;
  }
  for (std::size_t i = 0; i < prefix.size(); ++i) {
    if (ascii_lower(text[i]) != ascii_lower(prefix[i])) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] bool is_wifi_like_if_name(std::string_view if_name) noexcept {
  return starts_with_ci(if_name, "wlan") ||
         starts_with_ci(if_name, "wi-fi") || starts_with_ci(if_name, "wifi") ||
         starts_with_ci(if_name, "p2p") || starts_with_ci(if_name, "wl");
}

std::string narrow_ascii_prefix(const wchar_t* wide) {
  std::string out;
  if (wide == nullptr) {
    return out;
  }
  for (std::size_t i = 0; i < 128 && wide[i] != L'\0'; ++i) {
    const wchar_t ch = wide[i];
    out.push_back((ch >= 0 && ch <= 0x7F) ? static_cast<char>(ch) : '?');
  }
  return out;
}

bool contains_ci(std::string_view haystack, std::string_view needle) noexcept {
  if (needle.empty() || haystack.size() < needle.size()) {
    return false;
  }
  for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
    if (starts_with_ci(haystack.substr(i), needle)) {
      return true;
    }
  }
  return false;
}
#endif

platform::LocalLanInterfaces enumerate_host_lan_ipv4() {
#ifdef _WIN32
  // The native adapter names and descriptions distinguish USB NICs from Wi-Fi.
  platform::LocalLanInterfaces result;
  std::unordered_set<std::string> seen_ips;
  ULONG buf_len = 16384;
  std::vector<std::uint8_t> buffer(buf_len);
  ULONG ret = ::GetAdaptersAddresses(
      AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                   GAA_FLAG_SKIP_DNS_SERVER,
      nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()),
      &buf_len);
  if (ret == ERROR_BUFFER_OVERFLOW) {
    buffer.resize(buf_len);
    ret = ::GetAdaptersAddresses(
        AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                     GAA_FLAG_SKIP_DNS_SERVER,
        nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data()),
        &buf_len);
  }
  if (ret == NO_ERROR) {
    for (auto* adapter =
             reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
         adapter != nullptr; adapter = adapter->Next) {
      if (adapter->OperStatus != IfOperStatusUp ||
          adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
        continue;
      }
      std::string iface_name =
          adapter->AdapterName != nullptr ? adapter->AdapterName : "";
      const std::string desc_ascii = narrow_ascii_prefix(adapter->Description);
      const std::string friendly_ascii =
          narrow_ascii_prefix(adapter->FriendlyName);
      const bool is_wifi_adapter =
          (adapter->IfType == IF_TYPE_IEEE80211) ||
          is_wifi_like_if_name(friendly_ascii) ||
          is_wifi_like_if_name(desc_ascii);
      const bool win_usb_desc =
          !is_wifi_adapter &&
          (contains_ci(desc_ascii, "rndis") ||
           contains_ci(desc_ascii, "remote ndis") ||
           contains_ci(desc_ascii, "cdc ncm") ||
           contains_ci(desc_ascii, "usb ethernet") ||
           contains_ci(desc_ascii, "usb ncm") ||
           contains_ci(desc_ascii, "usb network") ||
           contains_ci(desc_ascii, "hisilicon") ||
           contains_ci(desc_ascii, "huawei mobile") ||
           contains_ci(desc_ascii, "android"));
      for (auto* unicast = adapter->FirstUnicastAddress; unicast != nullptr;
           unicast = unicast->Next) {
        if (unicast->Address.lpSockaddr == nullptr ||
            unicast->Address.lpSockaddr->sa_family != AF_INET) {
          continue;
        }
        const auto* sin =
            reinterpret_cast<const sockaddr_in*>(unicast->Address.lpSockaddr);
        char ip_buf[INET_ADDRSTRLEN]{};
        const auto& addr = sin->sin_addr.S_un.S_un_b;
        std::snprintf(ip_buf, sizeof(ip_buf), "%u.%u.%u.%u",
                      static_cast<unsigned>(addr.s_b1), static_cast<unsigned>(addr.s_b2),
                      static_cast<unsigned>(addr.s_b3), static_cast<unsigned>(addr.s_b4));
        std::string ip(ip_buf);
        int prio = platform::lan_ipv4_priority(ip);
        if (prio <= 0 || !seen_ips.insert(ip).second) {
          continue;
        }
        std::string ipv4_mask;
        const UINT8 prefix_len = unicast->OnLinkPrefixLength;
        if (prefix_len >= 1 && prefix_len <= 32) {
          const std::uint32_t mask =
              (prefix_len == 32)
                  ? 0xFFFFFFFFu
                  : (0xFFFFFFFFu << (32u - static_cast<unsigned>(prefix_len)));
          char mask_buf[INET_ADDRSTRLEN]{};
          std::snprintf(mask_buf, sizeof(mask_buf), "%u.%u.%u.%u",
                        (mask >> 24) & 0xFFu, (mask >> 16) & 0xFFu,
                        (mask >> 8) & 0xFFu, mask & 0xFFu);
          ipv4_mask.assign(mask_buf);
        }
        const bool is_usb =
            !is_wifi_adapter &&
            (platform::is_usb_network_interface(iface_name, ip) ||
             platform::is_usb_network_interface(friendly_ascii, ip) ||
             win_usb_desc);
        if (is_usb) {
          prio = 250;
        }
        result.candidates.push_back(platform::LocalLanInterface{
            iface_name, std::move(ip), prio, is_usb, std::move(ipv4_mask)});
      }
    }
  }
  platform::rank_local_lan_interfaces(result);
  return result;
#else
  return platform::enumerate_local_lan_ipv4();
#endif
}

std::string normalize_display_name_words(std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  bool prev_space = true;
  for (unsigned char ch : raw) {
    if (std::isalnum(ch) != 0 || ch == '.') {
      out.push_back(static_cast<char>(std::tolower(ch)));
      prev_space = false;
    } else if (ch >= 0x80) {
      // Preserve UTF-8 multibyte device name characters as-is.
      out.push_back(static_cast<char>(ch));
      prev_space = false;
    } else if (!prev_space) {
      out.push_back(' ');
      prev_space = true;
    }
  }
  while (!out.empty() && out.back() == ' ') {
    out.pop_back();
  }
  return out;
}

bool is_generic_device_name(std::string_view norm_name) {
  if (norm_name.empty()) {
    return true;
  }
  if (norm_name == "deskmate" || norm_name == "usb device" ||
      norm_name == "harmonyos" || norm_name == "android" ||
      norm_name == "unknown" || norm_name == "device" ||
      norm_name == "tablet" || norm_name == "phone" || norm_name == "pad" ||
      norm_name == "lan" || norm_name == "usb ip") {
    return true;
  }
  if (norm_name.rfind("lan ", 0) == 0 || norm_name.rfind("usb ip ", 0) == 0 ||
      norm_name.rfind("device ", 0) == 0 ||
      norm_name.rfind("usbdevice", 0) == 0) {
    return true;
  }
  return false;
}

bool platforms_compatible_for_merge(deskmate::protocol::ClientPlatform a,
                                    deskmate::protocol::ClientPlatform b) {
  return a == deskmate::protocol::ClientPlatform::Unknown ||
         b == deskmate::protocol::ClientPlatform::Unknown || a == b;
}

bool names_match_exact_or_word_prefix(std::string_view a, std::string_view b) {
  if (is_generic_device_name(a) || is_generic_device_name(b)) {
    return false;
  }
  if (a == b) {
    return true;
  }
  const std::string_view shorter = a.size() < b.size() ? a : b;
  const std::string_view longer = a.size() < b.size() ? b : a;
  if (shorter.size() < 6 || longer.size() <= shorter.size()) {
    return false;
  }
  return longer.compare(0, shorter.size(), shorter) == 0 &&
         longer[shorter.size()] == ' ';
}

std::uint32_t random_lan_u32() {
  std::uint32_t v = 0;
  std::uint8_t buf[4]{};
  if (deskmate::platform::fill_os_random(buf)) {
    v = static_cast<std::uint32_t>(buf[0]) |
        (static_cast<std::uint32_t>(buf[1]) << 8U) |
        (static_cast<std::uint32_t>(buf[2]) << 16U) |
        (static_cast<std::uint32_t>(buf[3]) << 24U);
  }
  return v == 0 ? 1U : v;
}

std::string default_lan_trust_path(const std::string& settings_path) {
  if (!settings_path.empty()) {
    const auto parent =
        deskmate::platform::utf8_to_fs_path(settings_path).parent_path();
    if (!parent.empty()) {
      return deskmate::platform::fs_path_to_utf8(parent / "lan_trust.json");
    }
  }
#ifdef _WIN32
  wchar_t buf[MAX_PATH]{};
  const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
  if (len > 0 && len < MAX_PATH) {
    return deskmate::platform::fs_path_to_utf8(
        std::filesystem::path(buf) / L"DeskMate" / L"lan_trust.json");
  }
#endif
  return "lan_trust.json";
}

std::string resolve_effective_lan_ip(const std::vector<std::string>& ips,
                                     const std::string& selected_ip) {
  if (!selected_ip.empty()) {
    for (const auto& ip : ips) {
      if (ip == selected_ip) {
        return selected_ip;
      }
    }
  }
  return ips.empty() ? std::string{} : ips.front();
}

std::string local_windows_host_name() {
#ifdef _WIN32
  wchar_t name[MAX_COMPUTERNAME_LENGTH + 1]{};
  DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
  if (GetComputerNameW(name, &size) && size > 0) {
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, name, static_cast<int>(size), nullptr, 0, nullptr, nullptr);
    if (needed > 0) {
      std::string utf8(static_cast<std::size_t>(needed), '\0');
      const int written =
          WideCharToMultiByte(CP_UTF8, 0, name, static_cast<int>(size),
                              utf8.data(), needed, nullptr, nullptr);
      if (written > 0) {
        utf8.resize(static_cast<std::size_t>(written));
        return utf8;
      }
    }
  }
#endif
  return "Windows PC";
}

#ifdef _WIN32
using FnDnsServiceRegister = DWORD(WINAPI*)(PDNS_SERVICE_REGISTER_REQUEST,
                                            PDNS_SERVICE_CANCEL);
using FnDnsServiceDeRegister = DWORD(WINAPI*)(PDNS_SERVICE_REGISTER_REQUEST,
                                              PDNS_SERVICE_CANCEL);
using FnDnsServiceFreeInstance = VOID(WINAPI*)(PDNS_SERVICE_INSTANCE);

struct WinMdnsState {
  HMODULE dnsapi{nullptr};
  DNS_SERVICE_INSTANCE* instance{nullptr};
  DNS_SERVICE_CANCEL cancel{};
  HANDLE register_done{nullptr};
  HANDLE deregister_done{nullptr};
  FnDnsServiceFreeInstance fn_free_instance{nullptr};
  bool registered{false};
  bool register_pending{false};
  std::wstring instance_name;
  std::wstring host_name;
  std::vector<std::wstring> keys;
  std::vector<std::wstring> values;
  std::vector<PWSTR> key_ptrs;
  std::vector<PWSTR> value_ptrs;
};

std::wstring utf8_to_wide(const std::string& s) {
  if (s.empty()) {
    return {};
  }
  const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(),
                                         static_cast<int>(s.size()), nullptr, 0);
  if (needed <= 0) {
    return {};
  }
  std::wstring out(static_cast<std::size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                      out.data(), needed);
  return out;
}

void WINAPI mdns_register_callback(DWORD /*status*/, PVOID query_context,
                                   PDNS_SERVICE_INSTANCE instance) {
  auto* state = static_cast<WinMdnsState*>(query_context);
  if (instance != nullptr && state != nullptr &&
      state->fn_free_instance != nullptr && instance != state->instance) {
    state->fn_free_instance(instance);
  }
  if (state != nullptr && state->register_done != nullptr) {
    SetEvent(state->register_done);
  }
}

void WINAPI mdns_deregister_callback(DWORD /*status*/, PVOID query_context,
                                     PDNS_SERVICE_INSTANCE instance) {
  auto* state = static_cast<WinMdnsState*>(query_context);
  if (instance != nullptr && state != nullptr &&
      state->fn_free_instance != nullptr && instance != state->instance) {
    state->fn_free_instance(instance);
  }
  if (state != nullptr && state->deregister_done != nullptr) {
    SetEvent(state->deregister_done);
  }
}
#endif

}  // namespace

void HostController::set_lan_service_enabled(bool enabled) {
  bool should_start = false;
  bool should_stop = false;
  {
    std::lock_guard lock(mutex_);
    if (lan_service_enabled_.load(std::memory_order_acquire) == enabled) {
      return;
    }
    lan_service_enabled_.store(enabled, std::memory_order_release);
    store_.prefs().lan_service_enabled = enabled;
    store_.save();
    should_start = service_running_ && enabled && !options_.dry_run;
    should_stop = !enabled;
  }
  if (should_stop) {
    stop_lan_services();
  } else if (should_start) {
    start_lan_services();
  }
}

void HostController::refresh_lan_local_ips_locked() {
  const auto ifaces = enumerate_host_lan_ipv4();
  lan_local_interfaces_ = ifaces;
  lan_local_ips_.clear();
  lan_local_ips_.reserve(ifaces.candidates.size());
  lan_usb_ips_.clear();
  for (const auto& cand : ifaces.candidates) {
    if (!cand.ipv4.empty()) {
      lan_local_ips_.push_back(cand.ipv4);
      if (cand.is_usb_tether) {
        lan_usb_ips_.push_back(cand.ipv4);
      }
    }
  }
  if (lan_discovery_ != nullptr) {
    lan_discovery_->set_usb_ips(lan_usb_ips_);
  }
  if (!lan_selected_ip_.empty()) {
    const bool still_present =
        std::find(lan_local_ips_.begin(), lan_local_ips_.end(),
                  lan_selected_ip_) != lan_local_ips_.end();
    if (!still_present) {
      lan_selected_ip_.clear();
    }
  }
  lan_local_ip_ = resolve_effective_lan_ip(lan_local_ips_, lan_selected_ip_);
  refresh_lan_firewall_status_locked(false);
}

void HostController::refresh_lan_firewall_status_locked(bool force_query) {
  if (!force_query && lan_usb_ips_ == lan_last_usb_ips_for_fw_) {
    return;
  }
  lan_last_usb_ips_for_fw_ = lan_usb_ips_;
  const std::uint16_t tcp_port =
      (lan_server_ != nullptr && lan_server_->is_running())
          ? lan_server_->local_tcp_port()
          : lan_tcp_port_;
  const auto cov = query_public_lan_firewall_coverage(
      tcp_port, deskmate::lan::kDefaultLanVideoUdpPort,
      deskmate::lan::kDefaultLanDiscoveryUdpPort);
  lan_firewall_public_ok_ = cov.all_covered();
  if (!lan_firewall_public_ok_) {
    lan_firewall_hint_ =
        "USB 共享网络默认属于 Windows「公用网络（Public）」，当前防火墙尚未放行本程序在公用网络上的 TCP " +
        std::to_string(tcp_port) + " / UDP " +
        std::to_string(deskmate::lan::kDefaultLanVideoUdpPort) + "–" +
        std::to_string(deskmate::lan::kDefaultLanDiscoveryUdpPort) +
        " 入站，可能导致平板连接超时或扫不到设备。";
  } else {
    lan_firewall_hint_ =
        "如平板无法发现或连接本机，请确保 Windows 防火墙在专用及公用/Tailscale "
        "虚拟网卡放行桌伴副屏的 TCP " +
        std::to_string(tcp_port) + " 与 UDP " +
        std::to_string(deskmate::lan::kDefaultLanVideoUdpPort) + "/" +
        std::to_string(deskmate::lan::kDefaultLanDiscoveryUdpPort) + "。";
  }
}

void HostController::fix_lan_firewall_async() {
  std::uint16_t tcp_port = deskmate::lan::kDefaultLanControlPort;
  const bool elevated = is_elevated_;
  {
    std::lock_guard llock(lan_mutex_);
    if (lan_firewall_fixing_) {
      return;
    }
    lan_firewall_fixing_ = true;
    lan_firewall_fix_message_ =
        elevated ? "正在自动放行公用网络防火墙规则…"
                 : "正在请求管理员权限并放行公用网络防火墙规则…";
    tcp_port = (lan_server_ != nullptr && lan_server_->is_running())
                   ? lan_server_->local_tcp_port()
                   : lan_tcp_port_;
  }
  std::shared_ptr<RelaunchLifecycle> lifecycle;
  {
    std::lock_guard ulock(uipi_mutex_);
    lifecycle = relaunch_lifecycle_;
  }
  append_log(elevated
                 ? "[lan] 检测到公用网络防火墙规则缺失，正在自动补全"
                 : "[lan] 用户触发一键放行公用网络防火墙规则");
  std::thread([lifecycle, elevated, tcp_port]() {
    std::string msg;
    if (elevated) {
      (void)apply_lan_firewall_rules_direct(
          tcp_port, deskmate::lan::kDefaultLanVideoUdpPort,
          deskmate::lan::kDefaultLanDiscoveryUdpPort, msg);
    } else {
      (void)ensure_lan_firewall_rules_elevated(
          tcp_port, deskmate::lan::kDefaultLanVideoUdpPort,
          deskmate::lan::kDefaultLanDiscoveryUdpPort, msg);
    }
    if (lifecycle == nullptr) {
      return;
    }
    std::lock_guard life_lock(lifecycle->mutex);
    if (!lifecycle->alive || lifecycle->owner == nullptr) {
      return;
    }
    HostController* owner = lifecycle->owner;
    {
      std::lock_guard llock(owner->lan_mutex_);
      owner->lan_firewall_fixing_ = false;
      owner->lan_firewall_fix_message_ = msg;
      owner->refresh_lan_firewall_status_locked(true);
    }
    owner->append_log("[lan] " + msg);
  }).detach();
}

void HostController::set_lan_preferred_ip(const std::string& ip) {
  if (ip.empty()) {
    std::lock_guard llock(lan_mutex_);
    lan_selected_ip_.clear();
    lan_local_ip_ =
        resolve_effective_lan_ip(lan_local_ips_, lan_selected_ip_);
    return;
  }
  if (deskmate::lan::validate_lan_address(ip, false) !=
      deskmate::lan::LanPolicyError::Ok) {
    return;
  }
  bool need_refresh = false;
  {
    std::lock_guard llock(lan_mutex_);
    need_refresh = lan_local_ips_.empty();
  }
  std::optional<platform::LocalLanInterfaces> refreshed_ifaces;
  if (need_refresh) {
    // Enumerate adapters outside lan_mutex_ to avoid stalling concurrent callers.
    refreshed_ifaces = enumerate_host_lan_ipv4();
  }
  std::lock_guard llock(lan_mutex_);
  if (refreshed_ifaces.has_value()) {
    lan_local_interfaces_ = *refreshed_ifaces;
    lan_local_ips_.clear();
    lan_local_ips_.reserve(refreshed_ifaces->candidates.size());
    lan_usb_ips_.clear();
    for (const auto& cand : refreshed_ifaces->candidates) {
      if (!cand.ipv4.empty()) {
        lan_local_ips_.push_back(cand.ipv4);
        if (cand.is_usb_tether) {
          lan_usb_ips_.push_back(cand.ipv4);
        }
      }
    }
    if (lan_discovery_ != nullptr) {
      lan_discovery_->set_usb_ips(lan_usb_ips_);
    }
    if (!lan_selected_ip_.empty() &&
        std::find(lan_local_ips_.begin(), lan_local_ips_.end(),
                  lan_selected_ip_) == lan_local_ips_.end()) {
      lan_selected_ip_.clear();
    }
    lan_local_ip_ = resolve_effective_lan_ip(lan_local_ips_, lan_selected_ip_);
    refresh_lan_firewall_status_locked(false);
  }
  if (std::find(lan_local_ips_.begin(), lan_local_ips_.end(), ip) ==
      lan_local_ips_.end()) {
    return;
  }
  lan_selected_ip_ = ip;
  lan_local_ip_ = ip;
}

void HostController::refresh_lan_pairing() {
  std::lock_guard llock(lan_mutex_);
  if (lan_pairing_ != nullptr) {
    (void)lan_pairing_->refresh_pairing();
  }
}

void HostController::revoke_lan_device(const std::string& fingerprint) {
  if (fingerprint.empty()) {
    return;
  }
  {
    std::lock_guard llock(lan_mutex_);
    if (lan_trust_store_ != nullptr) {
      (void)lan_trust_store_->revoke_device(fingerprint);
    }
  }
  std::vector<std::shared_ptr<LinkChannel>> to_disconnect;
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, ch] : channels_) {
      (void)id;
      if (ch->is_lan && ch->lan_fingerprint == fingerprint) {
        to_disconnect.push_back(ch);
      }
    }
  }
  for (auto& ch : to_disconnect) {
    ch->disconnect_requested.store(true, std::memory_order_release);
    wake_channel(ch);
  }
}

void HostController::clear_lan_trusted_devices() {
  {
    std::lock_guard llock(lan_mutex_);
    if (lan_trust_store_ != nullptr) {
      (void)lan_trust_store_->clear_trusted_devices();
    }
  }
  std::vector<std::shared_ptr<LinkChannel>> to_disconnect;
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, ch] : channels_) {
      (void)id;
      if (ch->is_lan) {
        to_disconnect.push_back(ch);
      }
    }
  }
  for (auto& ch : to_disconnect) {
    ch->disconnect_requested.store(true, std::memory_order_release);
    wake_channel(ch);
  }
}

void HostController::register_win_mdns(std::uint16_t tcp_port,
                                       const std::string& host_name,
                                       const std::string& host_fp) {
#ifdef _WIN32
  unregister_win_mdns();
  HMODULE dnsapi =
      LoadLibraryExW(L"dnsapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (dnsapi == nullptr) {
    lan_mdns_status_ = "mDNS 不可用，已启用 UDP 19822 局域网发现";
    return;
  }
  auto fn_register = reinterpret_cast<FnDnsServiceRegister>(
      GetProcAddress(dnsapi, "DnsServiceRegister"));
  if (fn_register == nullptr) {
    FreeLibrary(dnsapi);
    lan_mdns_status_ = "系统版本不支持原生 mDNS，已启用 UDP 19822 局域网发现";
    return;
  }

  auto* state = new WinMdnsState();
  state->dnsapi = dnsapi;
  state->fn_free_instance = reinterpret_cast<FnDnsServiceFreeInstance>(
      GetProcAddress(dnsapi, "DnsServiceFreeInstance"));
  state->register_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  state->deregister_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (state->register_done == nullptr || state->deregister_done == nullptr) {
    if (state->register_done != nullptr) {
      CloseHandle(state->register_done);
    }
    if (state->deregister_done != nullptr) {
      CloseHandle(state->deregister_done);
    }
    FreeLibrary(dnsapi);
    delete state;
    lan_mdns_status_ = "mDNS 初始化失败，已回退 UDP 19822 局域网发现";
    return;
  }
  state->instance_name =
      utf8_to_wide(host_name + "._deskmate._tcp.local");
  state->host_name = utf8_to_wide(host_name + ".local");

  const std::string fp16 = host_fp.size() > 16 ? host_fp.substr(0, 16) : host_fp;
  const std::vector<std::pair<std::string, std::string>> txt = {
      {"v", "2"},
      {"id", fp16},
      {"os", "win"},
      {"name", host_name},
      {"fp", fp16},
      {"port", std::to_string(tcp_port)},
  };
  state->keys.reserve(txt.size());
  state->values.reserve(txt.size());
  state->key_ptrs.reserve(txt.size());
  state->value_ptrs.reserve(txt.size());
  for (const auto& [k, v] : txt) {
    state->keys.push_back(utf8_to_wide(k));
    state->values.push_back(utf8_to_wide(v));
  }
  for (std::size_t i = 0; i < state->keys.size(); ++i) {
    state->key_ptrs.push_back(state->keys[i].data());
    state->value_ptrs.push_back(state->values[i].data());
  }

  auto* inst = new DNS_SERVICE_INSTANCE{};
  inst->pszInstanceName = state->instance_name.data();
  inst->pszHostName = state->host_name.data();
  inst->wPort = tcp_port;
  inst->dwPropertyCount = static_cast<DWORD>(state->key_ptrs.size());
  inst->keys = state->key_ptrs.data();
  inst->values = state->value_ptrs.data();
  state->instance = inst;

  DNS_SERVICE_REGISTER_REQUEST req{};
  req.Version = DNS_QUERY_REQUEST_VERSION1;
  req.pServiceInstance = inst;
  req.pRegisterCompletionCallback = mdns_register_callback;
  req.pQueryContext = state;
  req.unicastEnabled = FALSE;

  const DWORD rc = fn_register(&req, &state->cancel);
  if (rc == DNS_REQUEST_PENDING || rc == ERROR_SUCCESS) {
    state->registered = true;
    state->register_pending = (rc == DNS_REQUEST_PENDING);
    lan_mdns_handle_ = state;
    lan_mdns_status_ = "mDNS (_deskmate._tcp.local) + UDP 19822";
  } else {
    delete inst;
    CloseHandle(state->register_done);
    CloseHandle(state->deregister_done);
    FreeLibrary(dnsapi);
    delete state;
    lan_mdns_status_ = "mDNS 注册失败，已回退 UDP 19822 局域网发现";
  }
#else
  (void)tcp_port;
  (void)host_name;
  (void)host_fp;
  lan_mdns_status_ = "UDP 19822";
#endif
}

void HostController::unregister_win_mdns() {
#ifdef _WIN32
  if (lan_mdns_handle_ == nullptr) {
    return;
  }
  auto* state = static_cast<WinMdnsState*>(lan_mdns_handle_);
  lan_mdns_handle_ = nullptr;
  constexpr DWORD kMdnsWaitMs = 2000;
  bool timed_out = false;
  if (state->register_pending && state->register_done != nullptr) {
    const DWORD wait_rc = WaitForSingleObject(state->register_done, kMdnsWaitMs);
    if (wait_rc != WAIT_OBJECT_0) {
      timed_out = true;
    } else {
      state->register_pending = false;
    }
  }
  if (!timed_out && state->registered && state->dnsapi != nullptr &&
      state->instance != nullptr) {
    auto fn_deregister = reinterpret_cast<FnDnsServiceDeRegister>(
        GetProcAddress(state->dnsapi, "DnsServiceDeRegister"));
    if (fn_deregister != nullptr) {
      if (state->deregister_done != nullptr) {
        ResetEvent(state->deregister_done);
      }
      DNS_SERVICE_REGISTER_REQUEST req{};
      req.Version = DNS_QUERY_REQUEST_VERSION1;
      req.pServiceInstance = state->instance;
      req.pRegisterCompletionCallback = mdns_deregister_callback;
      req.pQueryContext = state;
      const DWORD rc = fn_deregister(&req, nullptr);
      if (rc == DNS_REQUEST_PENDING) {
        if (state->deregister_done == nullptr ||
            WaitForSingleObject(state->deregister_done, kMdnsWaitMs) !=
                WAIT_OBJECT_0) {
          timed_out = true;
        }
      }
    }
  }
  if (timed_out) {
    // An async DNS callback may still reference state/dnsapi; avoid UAF or
    // unloading the DLL underneath the in-flight callback.
    lan_mdns_status_ = "未启动";
    return;
  }
  delete state->instance;
  if (state->register_done != nullptr) {
    CloseHandle(state->register_done);
  }
  if (state->deregister_done != nullptr) {
    CloseHandle(state->deregister_done);
  }
  if (state->dnsapi != nullptr) {
    FreeLibrary(state->dnsapi);
  }
  delete state;
#endif
  lan_mdns_status_ = "未启动";
}

void HostController::start_lan_services() {
  stop_lan_services();
  bool enabled = true;
  std::uint16_t tcp_port = deskmate::lan::kDefaultLanControlPort;
  {
    std::lock_guard lock(mutex_);
    enabled = lan_service_enabled_.load(std::memory_order_acquire);
    tcp_port = lan_tcp_port_;
  }
  if (!enabled || options_.dry_run) {
    return;
  }

  const std::string trust_path = default_lan_trust_path(store_.path());
  const std::string host_name = local_windows_host_name();
  bool should_auto_fix_fw = false;

  {
    std::lock_guard llock(lan_mutex_);
    lan_error_.clear();
    lan_firewall_hint_ =
        "如平板无法发现或连接本机，请确保 Windows 防火墙在专用及公用/Tailscale "
        "虚拟网卡放行桌伴副屏的 TCP 19820 与 UDP 19821/19822。";

    lan_trust_store_ = std::make_unique<deskmate::platform::LanIdentityStore>();
    if (!lan_trust_store_->load_or_create(trust_path)) {
      const std::string detail = lan_trust_store_->last_error();
      lan_error_ = "无法初始化局域网信任存储";
      append_log("[lan] " + lan_error_ +
                 (detail.empty() ? std::string{} : (" (" + detail + ")")));
      return;
    }

    lan_pairing_ =
        std::make_unique<deskmate::platform::LanPairingSessionManager>(
            lan_clock_);
    (void)lan_pairing_->refresh_pairing();

    deskmate::platform::LanHostServerConfig cfg{};
    cfg.tcp_port = tcp_port;
    cfg.udp_video_port = deskmate::lan::kDefaultLanVideoUdpPort;
    cfg.allow_loopback = false;
    cfg.host_name = host_name;

    lan_server_ = std::make_unique<deskmate::platform::LanHostServer>(
        *lan_trust_store_, *lan_pairing_, lan_clock_);
    if (!lan_server_->start(cfg)) {
      lan_error_ = "局域网 TCP 监听启动失败";
      append_log("[lan] " + lan_error_);
      lan_server_.reset();
      return;
    }

    const std::uint16_t bound_port = lan_server_->local_tcp_port();
    const std::string host_fp = lan_trust_store_->host_fingerprint();
    refresh_lan_local_ips_locked();
    refresh_lan_firewall_status_locked(true);
    if (is_elevated_ && !lan_firewall_public_ok_ &&
        !lan_firewall_auto_fix_attempted_) {
      lan_firewall_auto_fix_attempted_ = true;
      should_auto_fix_fw = true;
    }

    lan_discovery_ =
        std::make_unique<deskmate::platform::LanDiscoveryResponder>();
    if (!lan_discovery_->start(deskmate::lan::kDefaultLanDiscoveryUdpPort,
                               host_name, host_fp, "win", bound_port, false)) {
      append_log("[lan] UDP 发现监听启动失败（不影响手动/扫码直连）");
      lan_discovery_.reset();
    } else {
      lan_discovery_->set_usb_ips(lan_usb_ips_);
    }

    register_win_mdns(bound_port, host_name, host_fp);
  }

  std::string started_ip;
  std::uint16_t started_port = tcp_port;
  {
    std::lock_guard llock(lan_mutex_);
    started_ip = lan_local_ip_;
    if (lan_server_ != nullptr) {
      started_port = lan_server_->local_tcp_port();
    }
  }
  lan_stop_.store(false, std::memory_order_release);
  lan_worker_ = std::thread([this] { lan_worker_loop(); });
  append_log("[lan] 局域网服务端已启动 (ip=" +
             (started_ip.empty() ? std::string("pending") : started_ip) +
             " port=" + std::to_string(started_port) + ")");
  if (should_auto_fix_fw) {
    fix_lan_firewall_async();
  }
}

void HostController::stop_lan_services() {
  lan_stop_.store(true, std::memory_order_release);
  if (lan_worker_.joinable()) {
    lan_worker_.join();
  }
  {
    std::lock_guard llock(lan_mutex_);
    unregister_win_mdns();
    if (lan_discovery_ != nullptr) {
      lan_discovery_->stop();
      lan_discovery_.reset();
    }
    if (lan_server_ != nullptr) {
      lan_server_->stop();
      lan_server_.reset();
    }
    lan_local_ip_.clear();
    lan_local_ips_.clear();
    lan_local_interfaces_ = {};
    lan_usb_ips_.clear();
  }

  std::vector<std::shared_ptr<LinkChannel>> active_lan;
  {
    std::lock_guard lock(mutex_);
    for (auto it = channels_.begin(); it != channels_.end();) {
      if (it->second != nullptr && it->second->is_lan) {
        active_lan.push_back(it->second);
        it = channels_.erase(it);
      } else {
        ++it;
      }
    }
    for (auto it = finished_channels_.begin(); it != finished_channels_.end();) {
      if (*it != nullptr && (*it)->is_lan) {
        active_lan.push_back(*it);
        it = finished_channels_.erase(it);
      } else {
        ++it;
      }
    }
    if (selected_link_id_ != 0 && channels_.count(selected_link_id_) == 0) {
      selected_link_id_ = channels_.empty() ? 0 : channels_.begin()->first;
    }
  }
  if (active_lan.empty()) {
    return;
  }
  for (auto& ch : active_lan) {
    ch->stop_requested.store(true, std::memory_order_release);
    ch->capture_sync.request_stop();
    wake_channel(ch);
    if (ch->session != nullptr) {
      ch->session->stop();
    }
  }
  for (auto& ch : active_lan) {
    if (ch->worker.joinable()) {
      ch->worker.join();
    }
    ch->capture_sync.stop_and_join();
    stop_capture_for_channel(ch);
    release_virtual_display_for_channel(ch);
    if (ch->session != nullptr) {
      ch->session->close_transport();
    }
    if (ch->injector != nullptr) {
      ch->injector->reset();
    }
    release_mic_ownership_for_link(ch);
    touch_bar_.on_link_disconnected(ch->link_id);
    notify_arbiter_lan_disconnected(ch);
  }
  update_power_assertion();
  sync_audio_capture();
}

void HostController::lan_worker_loop() {
  auto last_iface_refresh = std::chrono::steady_clock::now();
  while (!lan_stop_.load(std::memory_order_acquire)) {
    reap_finished_channels();
    std::vector<deskmate::platform::AcceptedLanPeer> accepted;
    {
      std::lock_guard llock(lan_mutex_);
      if (lan_discovery_ != nullptr) {
        (void)lan_discovery_->pump();
      }
      if (lan_server_ != nullptr) {
        lan_server_->pump();
        accepted = lan_server_->take_accepted_peers();
      }
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - last_iface_refresh >= std::chrono::seconds(5)) {
      last_iface_refresh = now;
      // Enumerate adapters outside lan_mutex_ to reduce lock hold time.
      const auto ifaces = enumerate_host_lan_ipv4();
      std::lock_guard llock(lan_mutex_);
      lan_local_interfaces_ = ifaces;
      lan_local_ips_.clear();
      lan_local_ips_.reserve(ifaces.candidates.size());
      lan_usb_ips_.clear();
      for (const auto& cand : ifaces.candidates) {
        if (!cand.ipv4.empty()) {
          lan_local_ips_.push_back(cand.ipv4);
          if (cand.is_usb_tether) {
            lan_usb_ips_.push_back(cand.ipv4);
          }
        }
      }
      if (lan_discovery_ != nullptr) {
        lan_discovery_->set_usb_ips(lan_usb_ips_);
      }
      if (!lan_selected_ip_.empty() &&
          std::find(lan_local_ips_.begin(), lan_local_ips_.end(),
                    lan_selected_ip_) == lan_local_ips_.end()) {
        lan_selected_ip_.clear();
      }
      lan_local_ip_ =
          resolve_effective_lan_ip(lan_local_ips_, lan_selected_ip_);
      refresh_lan_firewall_status_locked(false);
    }
    for (auto& peer : accepted) {
      attach_lan_peer(std::move(peer));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

void HostController::attach_lan_peer(deskmate::platform::AcceptedLanPeer peer) {
  if (peer.tcp_io == nullptr || peer.encrypted_io == nullptr) {
    return;
  }

  const std::string stable_lan_id =
      !peer.peer.fingerprint.empty() ? peer.peer.fingerprint : peer.peer_ip;
  const std::string device_id = "lan:" + stable_lan_id;
  bool disallowed = false;
  {
    std::lock_guard lock(mutex_);
    disallowed = !store_.is_allowed(device_id);
  }
  if (disallowed) {
    append_log("[lan] rejected blocked device " + peer.peer.device_name +
               " (" + device_id + ")");
    if (peer.udp_video != nullptr) {
      peer.udp_video->stop();
      peer.udp_video.reset();
    }
    if (peer.encrypted_io != nullptr) {
      peer.encrypted_io->cancel();
      peer.encrypted_io.reset();
    }
    if (peer.tcp_io != nullptr) {
      peer.tcp_io->cancel();
      peer.tcp_io.reset();
    }
    return;
  }

  bool is_usb_ip = false;
  bool need_iface_refresh = false;
  {
    std::lock_guard llock(lan_mutex_);
    if (lan_local_interfaces_.candidates.empty()) {
      need_iface_refresh = true;
    } else {
      is_usb_ip = deskmate::platform::is_peer_on_usb_network(
          peer.peer_ip, lan_local_interfaces_);
      if (!is_usb_ip) {
        need_iface_refresh = true;
      }
    }
  }
  if (need_iface_refresh) {
    // Enumerate adapters outside lan_mutex_ to reduce lock contention.
    const auto ifaces = enumerate_host_lan_ipv4();
    std::lock_guard llock(lan_mutex_);
    lan_local_interfaces_ = ifaces;
    lan_local_ips_.clear();
    lan_local_ips_.reserve(ifaces.candidates.size());
    lan_usb_ips_.clear();
    for (const auto& cand : ifaces.candidates) {
      if (!cand.ipv4.empty()) {
        lan_local_ips_.push_back(cand.ipv4);
        if (cand.is_usb_tether) {
          lan_usb_ips_.push_back(cand.ipv4);
        }
      }
    }
    if (lan_discovery_ != nullptr) {
      lan_discovery_->set_usb_ips(lan_usb_ips_);
    }
    if (!lan_selected_ip_.empty() &&
        std::find(lan_local_ips_.begin(), lan_local_ips_.end(),
                  lan_selected_ip_) == lan_local_ips_.end()) {
      lan_selected_ip_.clear();
    }
    lan_local_ip_ = resolve_effective_lan_ip(lan_local_ips_, lan_selected_ip_);
    refresh_lan_firewall_status_locked(false);
    is_usb_ip = deskmate::platform::is_peer_on_usb_network(
        peer.peer_ip, lan_local_interfaces_);
  }

  // Unlock full 120 Mbps USB-IP ceiling on USB-tethered links.
  if (is_usb_ip && peer.udp_video != nullptr) {
    peer.udp_video->set_max_bitrate_kbps(kUsbIpMaxBitrateKbps);
  }

  // Evict any existing same-tier LAN channel from the exact same peer
  // fingerprint so a reconnecting client never collides with its own
  // half-open link.
  if (!peer.peer.fingerprint.empty()) {
    std::vector<std::shared_ptr<LinkChannel>> stale_channels;
    {
      std::lock_guard lock(mutex_);
      for (const auto& [id, existing] : channels_) {
        (void)id;
        if (existing != nullptr && existing->is_lan &&
            existing->is_usb_ip == is_usb_ip &&
            existing->lan_fingerprint == peer.peer.fingerprint) {
          stale_channels.push_back(existing);
        }
      }
    }
    for (const auto& stale : stale_channels) {
      stale->disconnect_requested.store(true, std::memory_order_release);
      stale->stop_requested.store(true, std::memory_order_release);
      if (stale->session != nullptr) {
        stale->session->request_disconnect();
      }
      wake_channel(stale);
      append_log(std::string(is_usb_ip ? "[usb-ip]" : "[lan]") +
                 " evicting superseded link=" +
                 std::to_string(stale->link_id) + " for reconnecting peer " +
                 peer.peer.fingerprint);
    }
  }

  auto ch = std::make_shared<LinkChannel>();
  ch->is_lan = true;
  ch->is_usb_ip = is_usb_ip;
  ch->lan_fingerprint = peer.peer.fingerprint;
  ch->lan_peer_ip = peer.peer_ip;
  ch->arbiter_key = resolve_lan_arbiter_key(peer.peer, peer.peer_ip);
  ch->key = device_id;
  ch->device_id = device_id;
  ch->device_name = peer.peer.device_name.empty()
                        ? ((is_usb_ip ? "USB IP (" : "LAN (") + peer.peer_ip +
                           ")")
                        : peer.peer.device_name;
  ch->identity.manufacturer = is_usb_ip ? "USB IP" : "LAN";
  ch->identity.product = ch->device_name;
  ch->identity.serial = ch->lan_fingerprint;

  auto transport = std::make_unique<LanLinkTransport>(
      std::move(peer.tcp_io), std::move(peer.encrypted_io),
      std::move(peer.udp_video), peer.peer_ip, peer.peer.fingerprint,
      is_usb_ip);

  {
    std::lock_guard lock(mutex_);
    ch->link_id = next_link_id_++;
    ch->position =
        default_position_for_new_channel_locked(ch->device_id, ch->lan_fingerprint);
    ch->scale_preset =
        store_.scale_preset_for(ch->device_id, ch->lan_fingerprint);
    ch->scale_percent =
        store_.scale_percent_for(ch->device_id, ch->lan_fingerprint);
    ch->mirror_source_device_name =
        store_.mirror_source_for(ch->device_id, ch->lan_fingerprint);
    ch->performance_preset_override =
        store_.performance_preset_for(ch->device_id, ch->lan_fingerprint);
    ch->priority_tier =
        store_.priority_tier_for(ch->device_id, ch->lan_fingerprint);
    apply_effective_performance_preset_locked(ch, false);
    ch->last_metric_time = std::chrono::steady_clock::now();
    ch->capture_diag.reset(static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            ch->last_metric_time.time_since_epoch())
            .count()));
    ch->injector =
        std::make_unique<InputInjector>(InjectorTarget{}, nullptr, touch_mode_);
    ch->injector->set_multi_finger_gesture_mode(multi_finger_gesture_mode_);
    ch->injector->set_game_touch_multi_finger_gestures(
        game_touch_multi_finger_gestures_);
    const std::uint16_t advertise_hz =
        options_.refresh_hz_explicit ? options_.refresh_hz : 120;
    const bool accept_res = !options_.size_explicit;
    const bool stylus_pen_ok = ch->injector->pen_injection_available();
    ch->session = std::make_shared<SessionLink>(
        std::move(transport), ch->identity, ch->link_id, random_lan_u32(),
        (random_lan_u32() & 0x3FFFFFFFU) | 1U, options_.width, options_.height,
        advertise_hz, hevc_available_, accept_res, stylus_pen_ok,
        hevc_main10_available_);
    ch->session->set_mirror_available(has_physical_monitor_locked());
    std::weak_ptr<LinkChannel> weak_ch = ch;
    ch->session->set_rx_callback([weak_ch] {
      if (auto locked = weak_ch.lock()) {
        {
          std::lock_guard wlock(locked->wake_mutex);
          locked->wakeup = true;
        }
        signal_channel(locked);
      }
    });
    ch->session_generation = ch->session->session_generation();
    channels_.emplace(ch->link_id, ch);
    if (selected_link_id_ == 0) {
      selected_link_id_ = ch->link_id;
    }
  }

  {
    std::lock_guard llock(lan_mutex_);
    // 3-tier arbitration: IP-over-USB > USB AOA > Wi-Fi LAN.
    (void)lan_arbiter_.set_preference(
        ch->arbiter_key, is_usb_ip
                             ? deskmate::lan::TransportPreference::LanPreferred
                             : deskmate::lan::TransportPreference::UsbFirst);
    (void)lan_arbiter_.on_lan_connected(ch->arbiter_key);
  }
  sync_lan_silence_states();

  append_log("[link " + std::to_string(ch->link_id) +
             (is_usb_ip ? "] 已通过 USB 共享网络接入 " : "] 已通过局域网接入 ") +
             ch->device_name + " (" + ch->lan_peer_ip + ")");

  std::weak_ptr<LinkChannel> weak_cap_ch = ch;
  ch->capture_sync.start([this, weak_cap_ch] {
    if (auto locked = weak_cap_ch.lock()) {
      ensure_capture_for_channel(locked);
    }
  });
  ch->worker = std::thread([this, ch] { link_worker_loop(ch); });
}

void HostController::notify_arbiter_usb_connected(
    const std::shared_ptr<LinkChannel>& ch) {
  if (ch == nullptr || ch->is_lan) {
    return;
  }
  const std::string key =
      !ch->arbiter_key.empty() ? ch->arbiter_key : ch->device_id;
  if (key.empty()) {
    return;
  }
  {
    std::lock_guard llock(lan_mutex_);
    (void)lan_arbiter_.on_usb_connected(key);
  }
  sync_lan_silence_states();
}

void HostController::notify_arbiter_usb_disconnected(
    const std::shared_ptr<LinkChannel>& ch) {
  if (ch == nullptr || ch->is_lan) {
    return;
  }
  const std::string key =
      !ch->arbiter_key.empty() ? ch->arbiter_key : ch->device_id;
  if (key.empty()) {
    return;
  }
  {
    std::lock_guard llock(lan_mutex_);
    (void)lan_arbiter_.on_usb_disconnected(key, true);
  }
  sync_lan_silence_states();
}

void HostController::notify_arbiter_lan_disconnected(
    const std::shared_ptr<LinkChannel>& ch) {
  if (ch == nullptr || !ch->is_lan || ch->arbiter_key.empty()) {
    return;
  }
  bool other_lan_active = false;
  bool other_usb_ip_active = false;
  {
    std::lock_guard lock(mutex_);
    for (const auto& [id, other] : channels_) {
      (void)id;
      if (other != nullptr && other->link_id != ch->link_id && other->is_lan &&
          other->arbiter_key == ch->arbiter_key) {
        other_lan_active = true;
        if (other->is_usb_ip) {
          other_usb_ip_active = true;
        }
      }
    }
  }
  {
    std::lock_guard llock(lan_mutex_);
    if (ch->is_usb_ip && !other_usb_ip_active) {
      (void)lan_arbiter_.set_preference(
          ch->arbiter_key, deskmate::lan::TransportPreference::UsbFirst);
    }
    if (!other_lan_active) {
      (void)lan_arbiter_.on_lan_disconnected(ch->arbiter_key);
    }
  }
  sync_lan_silence_states();
}

void HostController::sync_lan_silence_states() {
  struct GroupPresence {
    bool has_usb_ip{false};
    bool has_usb_aoa{false};
    bool has_lan{false};
  };
  struct PendingMergeArbiterSync {
    std::string old_lan_key;
    std::string new_usb_key;
    std::uint64_t lan_link_id{0};
    std::string lan_name;
    std::string usb_name;
  };
  std::vector<std::shared_ptr<LinkChannel>> all_channels;
  std::unordered_map<std::string, GroupPresence> presence_by_key;
  std::vector<PendingMergeArbiterSync> merged_links;
  {
    std::lock_guard lock(mutex_);
    all_channels.reserve(channels_.size());
    for (auto& [id, ch] : channels_) {
      (void)id;
      if (ch == nullptr) {
        continue;
      }
      all_channels.push_back(ch);
    }

    // Unambiguous same-platform name / word-boundary prefix cross-link merge:
    // e.g. USB "HUAWEI MatePad Pro" <-> LAN "HUAWEI MatePad Pro 12.2".
    // Only merge when the match between a distinct USB key and LAN key is
    // strictly 1-to-1 and platforms are compatible (never mis-merge two
    // identically named tablets or cross-platform devices).
    auto channel_norm_name = [](const std::shared_ptr<LinkChannel>& ch) {
      return normalize_display_name_words(
          !ch->device_name.empty() ? ch->device_name : ch->identity.product);
    };
    auto channel_platform = [](const std::shared_ptr<LinkChannel>& ch) {
      auto p = ch->arbiter_peer_platform;
      if (p == deskmate::protocol::ClientPlatform::Unknown) {
        p = fallback_client_platform(ch->identity.manufacturer,
                                     ch->device_name);
      }
      return p;
    };

    std::vector<std::shared_ptr<LinkChannel>> usb_links;
    std::vector<std::shared_ptr<LinkChannel>> lan_links;
    for (const auto& ch : all_channels) {
      if (ch->is_lan) {
        lan_links.push_back(ch);
      } else {
        usb_links.push_back(ch);
      }
    }

    std::vector<std::vector<std::size_t>> lan_to_usb(lan_links.size());
    std::vector<std::unordered_set<std::string>> usb_matched_lkeys(
        usb_links.size());
    std::unordered_set<std::string> already_merged_keys;
    for (const auto& u : usb_links) {
      const std::string ukey =
          !u->arbiter_key.empty() ? u->arbiter_key : u->device_id;
      for (const auto& l : lan_links) {
        const std::string lkey =
            !l->arbiter_key.empty() ? l->arbiter_key : l->device_id;
        if (!ukey.empty() && ukey == lkey) {
          already_merged_keys.insert(ukey);
        }
      }
    }

    for (std::size_t li = 0; li < lan_links.size(); ++li) {
      const auto& l = lan_links[li];
      const std::string lkey =
          !l->arbiter_key.empty() ? l->arbiter_key : l->device_id;
      if (lkey.empty() || already_merged_keys.count(lkey) != 0) {
        continue;
      }
      const std::string lname = channel_norm_name(l);
      const auto lplat = channel_platform(l);
      for (std::size_t ui = 0; ui < usb_links.size(); ++ui) {
        const auto& u = usb_links[ui];
        const std::string ukey =
            !u->arbiter_key.empty() ? u->arbiter_key : u->device_id;
        if (ukey.empty() || ukey == lkey) {
          continue;
        }
        const auto uplat = channel_platform(u);
        if (!platforms_compatible_for_merge(uplat, lplat)) {
          continue;
        }
        const std::string uname = channel_norm_name(u);
        if (!names_match_exact_or_word_prefix(uname, lname)) {
          continue;
        }
        lan_to_usb[li].push_back(ui);
        usb_matched_lkeys[ui].insert(lkey);
      }
      if (lan_to_usb[li].size() > 1) {
        // Ambiguous: multiple USB links matched this LAN link.
        lan_to_usb[li].clear();
      }
    }

    for (std::size_t li = 0; li < lan_links.size(); ++li) {
      if (lan_to_usb[li].size() != 1) {
        continue;
      }
      const std::size_t ui = lan_to_usb[li].front();
      if (usb_matched_lkeys[ui].size() != 1) {
        // Ambiguous: multiple distinct LAN peer keys matched this USB link.
        continue;
      }
      auto& l = lan_links[li];
      const auto& u = usb_links[ui];
      const std::string old_key = l->arbiter_key;
      const std::string new_key =
          !u->arbiter_key.empty() ? u->arbiter_key : u->device_id;
      if (new_key.empty() || old_key == new_key) {
        continue;
      }
      l->arbiter_key = new_key;
      merged_links.push_back(PendingMergeArbiterSync{
          old_key, new_key, l->link_id, l->device_name, u->device_name});
    }

    for (const auto& ch : all_channels) {
      const std::string key =
          !ch->arbiter_key.empty() ? ch->arbiter_key : ch->device_id;
      if (key.empty()) {
        continue;
      }
      auto& grp = presence_by_key[key];
      if (ch->is_lan) {
        if (ch->is_usb_ip) {
          grp.has_usb_ip = true;
        } else {
          grp.has_lan = true;
        }
      } else {
        grp.has_usb_aoa = true;
      }
    }
  }

  for (const auto& m : merged_links) {
    {
      std::lock_guard llock(lan_mutex_);
      if (!m.old_lan_key.empty()) {
        (void)lan_arbiter_.on_lan_disconnected(m.old_lan_key);
      }
      (void)lan_arbiter_.on_usb_connected(m.new_usb_key);
      (void)lan_arbiter_.on_lan_connected(m.new_usb_key);
    }
    append_log("[link " + std::to_string(m.lan_link_id) +
               "] 已自动合并同平台双链路设备：" + m.usb_name + " ↔ " +
               m.lan_name);
  }

  for (auto& ch : all_channels) {
    const std::string key =
        !ch->arbiter_key.empty() ? ch->arbiter_key : ch->device_id;
    if (key.empty() || ch->session == nullptr) {
      continue;
    }
    const auto pit = presence_by_key.find(key);
    if (pit == presence_by_key.end()) {
      continue;
    }
    const GroupPresence& grp = pit->second;

    ManualTransportPreference manual_pref = ManualTransportPreference::Auto;
    bool arbiter_lan_silenced = false;
    {
      std::lock_guard llock(lan_mutex_);
      if (const auto pref_it = manual_transport_prefs_.find(key);
          pref_it != manual_transport_prefs_.end()) {
        manual_pref = pref_it->second;
      }
      arbiter_lan_silenced = lan_arbiter_.is_lan_silenced(key);
    }

    // 1) Honor manual preference when that transport is currently online.
    // 2) Otherwise fall back to automatic 3-tier priority: USB-IP > USB AOA > LAN.
    ManualTransportPreference winner = ManualTransportPreference::Auto;
    std::string reason;
    if (manual_pref == ManualTransportPreference::UsbIp && grp.has_usb_ip) {
      winner = ManualTransportPreference::UsbIp;
      reason = "已手动切换至 USB 共享网络";
    } else if (manual_pref == ManualTransportPreference::UsbAoa &&
               grp.has_usb_aoa) {
      winner = ManualTransportPreference::UsbAoa;
      reason = "已手动切换至 USB 有线";
    } else if (manual_pref == ManualTransportPreference::Lan && grp.has_lan) {
      winner = ManualTransportPreference::Lan;
      reason = "已手动切换至局域网";
    } else if (grp.has_usb_ip) {
      winner = ManualTransportPreference::UsbIp;
      reason = "检测到同设备 USB 共享网络链路已接管";
    } else if (grp.has_usb_aoa) {
      winner = ManualTransportPreference::UsbAoa;
      reason = "检测到同设备 USB 有线链路已接管";
    } else if (grp.has_lan && !arbiter_lan_silenced) {
      winner = ManualTransportPreference::Lan;
      reason = "局域网链路接管";
    }

    const bool is_this_winner =
        (winner == ManualTransportPreference::UsbIp && ch->is_lan &&
         ch->is_usb_ip) ||
        (winner == ManualTransportPreference::UsbAoa && !ch->is_lan) ||
        (winner == ManualTransportPreference::Lan && ch->is_lan &&
         !ch->is_usb_ip);
    const bool silenced =
        (winner != ManualTransportPreference::Auto) ? !is_this_winner
                                                    : (ch->is_lan &&
                                                       !ch->is_usb_ip &&
                                                       arbiter_lan_silenced);

    if (ch->session->is_lan_silenced() != silenced) {
      ch->session->set_lan_silenced(silenced);
      if (silenced) {
        stop_capture_for_channel(ch);
        if (ch->injector != nullptr) {
          std::lock_guard ilock(ch->injector_mutex);
          ch->injector->reset();
        }
        append_log("[link " + std::to_string(ch->link_id) + "] " + reason +
                   "，已静默当前备用链路");
      } else {
        ch->capture_dirty.store(true, std::memory_order_release);
        request_capture_sync(ch, true);
        {
          std::lock_guard wlock(ch->wake_mutex);
          ch->wakeup = true;
        }
        wake_channel(ch);
        append_log("[link " + std::to_string(ch->link_id) + "] " + reason +
                   "，恢复推流与输入");
      }
    }
  }
}

int HostController::switch_link_transport(std::uint64_t link_id,
                                          const std::string& target_transport) {
  if (link_id == 0 || target_transport.empty()) {
    return -1;
  }
  ManualTransportPreference target_pref = ManualTransportPreference::Auto;
  if (target_transport == "auto") {
    target_pref = ManualTransportPreference::Auto;
  } else if (target_transport == "usb_aoa" || target_transport == "usb") {
    target_pref = ManualTransportPreference::UsbAoa;
  } else if (target_transport == "usb_ip" || target_transport == "usb_net") {
    target_pref = ManualTransportPreference::UsbIp;
  } else if (target_transport == "lan" || target_transport == "wifi") {
    target_pref = ManualTransportPreference::Lan;
  } else {
    return -1;
  }

  std::string key;
  bool target_online = false;
  {
    std::lock_guard lock(mutex_);
    auto it = channels_.find(link_id);
    if (it == channels_.end() || it->second == nullptr) {
      return -1;
    }
    key = !it->second->arbiter_key.empty() ? it->second->arbiter_key
                                           : it->second->device_id;
    if (key.empty()) {
      return -1;
    }
    if (target_pref == ManualTransportPreference::Auto) {
      target_online = true;
    } else {
      for (const auto& [id, cand] : channels_) {
        (void)id;
        if (cand == nullptr) {
          continue;
        }
        const std::string cand_key =
            !cand->arbiter_key.empty() ? cand->arbiter_key : cand->device_id;
        if (cand_key != key) {
          continue;
        }
        const bool match =
            (target_pref == ManualTransportPreference::UsbIp && cand->is_lan &&
             cand->is_usb_ip) ||
            (target_pref == ManualTransportPreference::UsbAoa &&
             !cand->is_lan) ||
            (target_pref == ManualTransportPreference::Lan && cand->is_lan &&
             !cand->is_usb_ip);
        if (match) {
          target_online = true;
          break;
        }
      }
    }
  }
  if (!target_online) {
    return -2;
  }
  {
    std::lock_guard llock(lan_mutex_);
    if (target_pref == ManualTransportPreference::Auto) {
      manual_transport_prefs_.erase(key);
    } else {
      manual_transport_prefs_[key] = target_pref;
    }
  }
  sync_lan_silence_states();
  return 0;
}

void HostController::populate_lan_ui_state(HostUiState& view) const {
  std::lock_guard llock(lan_mutex_);
  view.lan_enabled = lan_service_enabled_.load(std::memory_order_acquire);
  view.lan_running = (lan_server_ != nullptr && lan_server_->is_running());
  view.lan_local_ips = lan_local_ips_;
  view.lan_usb_ips = lan_usb_ips_;
  view.lan_local_ip =
      resolve_effective_lan_ip(lan_local_ips_, lan_selected_ip_);
  if (view.lan_local_ip.empty() && !lan_local_ip_.empty()) {
    view.lan_local_ip = lan_local_ip_;
  }
  view.lan_tcp_port = view.lan_running ? lan_server_->local_tcp_port()
                                       : lan_tcp_port_;
  view.lan_mdns_status = lan_mdns_status_;
  view.lan_error = lan_error_;
  view.lan_firewall_hint = lan_firewall_hint_;
  view.lan_firewall_public_missing = !lan_firewall_public_ok_;
  view.lan_firewall_fixing = lan_firewall_fixing_;
  view.lan_firewall_fix_message = lan_firewall_fix_message_;
  if (lan_trust_store_ != nullptr) {
    view.lan_host_fingerprint = lan_trust_store_->host_fingerprint();
    view.lan_trusted_count = lan_trust_store_->trusted_count();
    view.lan_trusted_devices = lan_trust_store_->trusted_devices();
  } else {
    view.lan_host_fingerprint.clear();
    view.lan_trusted_count = 0;
    view.lan_trusted_devices.clear();
  }
  if (lan_pairing_ != nullptr && lan_trust_store_ != nullptr && view.lan_running) {
    view.lan_pin = lan_pairing_->current_pin();
    view.lan_pin_locked = lan_pairing_->is_pin_locked_out();
    view.lan_qr_remaining_seconds = lan_pairing_->qr_remaining_seconds();
    if (!view.lan_local_ip.empty()) {
      view.lan_qr_uri = lan_pairing_->build_pairing_qr_uri(
          view.lan_local_ip, view.lan_tcp_port, local_windows_host_name(),
          lan_trust_store_->host_fingerprint(), false);
    } else {
      view.lan_qr_uri.clear();
    }
  } else {
    view.lan_pin.clear();
    view.lan_pin_locked = false;
    view.lan_qr_remaining_seconds = 0;
    view.lan_qr_uri.clear();
  }
}

}  // namespace deskmate::windows
