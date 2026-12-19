#include "BridgeInternal.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <unistd.h>

namespace deskmate::macos_bridge {

namespace {

std::string normalize_device_key(const std::string &raw) {
  std::string out;
  out.reserve(raw.size());
  for (unsigned char ch : raw) {
    if (std::isalnum(ch)) {
      out.push_back(static_cast<char>(std::tolower(ch)));
    }
  }
  return out;
}

std::string resolve_usb_arbiter_key(const UsbDeviceIdentity &identity) {
  if (!identity.name.empty()) {
    const std::string norm = normalize_device_key(identity.name);
    if (!norm.empty()) {
      return norm;
    }
  }
  if (!identity.serial.empty()) {
    return "serial:" + normalize_device_key(identity.serial);
  }
  return identity.id;
}

std::string resolve_lan_arbiter_key(const deskmate::lan::LanPeerIdentity &peer) {
  if (!peer.device_name.empty()) {
    const std::string norm = normalize_device_key(peer.device_name);
    if (!norm.empty()) {
      return norm;
    }
  }
  return "lan:" + peer.fingerprint;
}

std::string effective_lan_host_name(DMBridge *bridge) {
  std::string name;
  if (bridge != nullptr) {
    std::lock_guard lock(bridge->host_identity_mutex);
    name = bridge->host_display_name;
  }
  if (name.empty()) {
    char buf[256] = {};
    if (::gethostname(buf, sizeof(buf) - 1) == 0) {
      name = buf;
      constexpr std::string_view kLocalSuffix = ".local";
      if (name.size() > kLocalSuffix.size() &&
          name.compare(name.size() - kLocalSuffix.size(), kLocalSuffix.size(),
                       kLocalSuffix) == 0) {
        name.resize(name.size() - kLocalSuffix.size());
      }
    }
  }
  if (name.empty()) {
    name = "Mac";
  }
  return name;
}

std::string resolve_local_lan_ip(bool allow_loopback) {
  const auto interfaces = deskmate::platform::enumerate_local_lan_ipv4();
  if (!interfaces.preferred_ipv4.empty()) {
    return interfaces.preferred_ipv4;
  }
  if (allow_loopback) {
    return "127.0.0.1";
  }
  return "";
}

void ensure_lan_identity_and_pairing_locked(DMBridge *bridge) {
  if (!bridge->lan_identity_store.is_loaded()) {
    const std::string path = bridge->lan_trust_store_path_override.empty()
                                 ? default_lan_trust_store_path()
                                 : bridge->lan_trust_store_path_override;
    if (!bridge->lan_identity_store.load_or_create(path)) {
      bridge->lan_last_error = "failed to load/create lan_trust.json at " + path;
      bridge->log("[lan] " + bridge->lan_last_error);
    }
  }
  if (bridge->lan_pairing == nullptr) {
    bridge->lan_pairing =
        std::make_unique<deskmate::platform::LanPairingSessionManager>(
            bridge->lan_clock);
    (void)bridge->lan_pairing->refresh_pairing();
  }
}

void attach_lan_peer(DMBridge *bridge,
                     deskmate::platform::AcceptedLanPeer &&accepted) {
  if (bridge == nullptr || accepted.encrypted_io == nullptr ||
      accepted.tcp_io == nullptr) {
    return;
  }

  const std::string device_id = "lan:" + accepted.peer.fingerprint;
  if (is_device_blocked(bridge, device_id)) {
    bridge->log("[lan] rejected blocked device " + accepted.peer.device_name +
                " (" + device_id + ")");
    return;
  }

  {
    std::lock_guard lock(bridge->device_policy_mutex);
    bridge->manually_disconnected_ids.erase(device_id);
    bridge->manually_disconnected_names.erase(device_id);
    bridge->passively_disconnected_reasons.erase(device_id);
  }
  {
    std::lock_guard snap_lock(bridge->snapshot_mutex);
    auto erase_pair = [&device_id](std::vector<std::string> &ids,
                                   std::vector<std::string> &names) {
      for (std::size_t i = ids.size(); i > 0; --i) {
        if (ids[i - 1] == device_id) {
          ids.erase(ids.begin() + static_cast<std::ptrdiff_t>(i - 1));
          if (i - 1 < names.size()) {
            names.erase(names.begin() + static_cast<std::ptrdiff_t>(i - 1));
          }
        }
      }
    };
    erase_pair(bridge->manually_disconnected_device_ids,
               bridge->manually_disconnected_device_names);
    erase_pair(bridge->passively_disconnected_device_ids,
               bridge->passively_disconnected_device_names);
  }

  const std::string arbiter_key = resolve_lan_arbiter_key(accepted.peer);
  bool start_silenced = false;
  {
    std::lock_guard lock(bridge->lan_mutex);
    (void)bridge->transport_arbiter.on_lan_connected(arbiter_key);
    start_silenced = bridge->transport_arbiter.is_lan_silenced(arbiter_key);
  }

  auto link = std::make_shared<DeviceLink>();
  link->bridge = bridge;
  link->is_lan_link = true;
  {
    std::lock_guard lock(bridge->links_mutex);
    link->link_id = bridge->next_link_id++;
  }
  link->lan_tcp_io = std::move(accepted.tcp_io);
  link->lan_encrypted_io = std::move(accepted.encrypted_io);
  link->lan_udp_video = std::move(accepted.udp_video);
  link->lan_peer_ip = accepted.peer_ip;
  link->lan_fingerprint = accepted.peer.fingerprint;
  link->arbiter_device_key = arbiter_key;
  link->lan_silenced.store(start_silenced, std::memory_order_release);
  link->boundary = std::make_unique<HostBoundaryImpl>(link.get());
  link->clock = std::make_unique<deskmate::protocol::SteadyClock>();

  UsbDeviceIdentity identity{};
  identity.id = device_id;
  identity.name = accepted.peer.device_name.empty() ? "LAN 设备"
                                                    : accepted.peer.device_name;
  identity.manufacturer = "DeskMate LAN";
  identity.serial = accepted.peer.fingerprint;
  identity.in_accessory_mode = false;
  {
    std::lock_guard snap_lock(link->snapshot_mutex);
    link->active_device = identity;
    link->active_device_valid = true;
    link->cached_state = "starting";
    link->cached_client_platform =
        std::string(deskmate::protocol::client_platform_name(
            accepted.peer.platform));
  }

  start_session(link);
  {
    std::lock_guard lock(bridge->links_mutex);
    bridge->links.emplace(link->link_id, link);
  }
  bridge->log("[lan] accepted peer " + identity.name + " (" + accepted.peer_ip +
              ", fp=" + accepted.peer.fingerprint + ", link=" +
              std::to_string(link->link_id) +
              (start_silenced ? ", silenced: USB active)" : ")"));
  link->worker = std::thread(link_worker, link);
}

void lan_worker_main(DMBridge *bridge) {
  auto next_ip_refresh = std::chrono::steady_clock::now();
  while (!bridge->lan_stop_requested.load(std::memory_order_acquire) &&
         !bridge->stop_requested.load(std::memory_order_acquire)) {
    std::vector<deskmate::platform::AcceptedLanPeer> accepted;
    {
      std::lock_guard lock(bridge->lan_mutex);
      if (bridge->lan_server != nullptr && bridge->lan_server->is_running()) {
        bridge->lan_server->pump();
        accepted = bridge->lan_server->take_accepted_peers();
      }
      if (bridge->lan_discovery.is_running()) {
        (void)bridge->lan_discovery.pump();
      }
      const auto now = std::chrono::steady_clock::now();
      if (now >= next_ip_refresh) {
        next_ip_refresh = now + std::chrono::seconds(3);
        bridge->lan_cached_local_ip =
            resolve_local_lan_ip(bridge->lan_allow_loopback_override);
      }
    }
    for (auto &peer : accepted) {
      attach_lan_peer(bridge, std::move(peer));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

}  // namespace

std::string default_lan_trust_store_path() {
  const char *home = std::getenv("HOME");
  if (home != nullptr && home[0] != '\0') {
    return std::string(home) +
           "/Library/Application Support/DeskMate/lan_trust.json";
  }
  return "/tmp/deskmate_lan_trust.json";
}

void start_lan_services(DMBridge *bridge) {
  if (bridge == nullptr || !bridge->lan_enabled.load(std::memory_order_acquire)) {
    return;
  }
  if (bridge->lan_worker.joinable()) {
    return;
  }

  const std::string host_name = effective_lan_host_name(bridge);
  bool started_ok = false;
  {
    std::lock_guard lock(bridge->lan_mutex);
    ensure_lan_identity_and_pairing_locked(bridge);
    bridge->lan_last_error.clear();

    if (bridge->lan_server == nullptr) {
      bridge->lan_server = std::make_unique<deskmate::platform::LanHostServer>(
          bridge->lan_identity_store, *bridge->lan_pairing, bridge->lan_clock);
    }

    deskmate::platform::LanHostServerConfig cfg;
    cfg.tcp_port = bridge->lan_tcp_port_override;
    cfg.udp_video_port = bridge->lan_udp_video_port_override;
    cfg.host_name = host_name;
    cfg.host_platform = deskmate::protocol::ClientPlatform::Unknown;
    cfg.allow_loopback = bridge->lan_allow_loopback_override;
    cfg.bind_ip = cfg.allow_loopback ? "127.0.0.1" : "";
    cfg.pbkdf2_iterations = bridge->lan_pbkdf2_iterations_override;

    if (!bridge->lan_server->start(cfg)) {
      bridge->lan_last_error = "LAN TCP server failed to bind port " +
                               std::to_string(cfg.tcp_port);
      bridge->log("[lan] " + bridge->lan_last_error);
      return;
    }

    const std::uint16_t bound_tcp_port = bridge->lan_server->local_tcp_port();
    if (!bridge->lan_discovery.start(
            bridge->lan_discovery_udp_port_override, host_name,
            bridge->lan_identity_store.host_fingerprint(), "mac",
            bound_tcp_port, bridge->lan_allow_loopback_override,
            bridge->lan_allow_loopback_override ? "127.0.0.1" : "")) {
      bridge->log("[lan] discovery UDP responder failed to bind port " +
                  std::to_string(bridge->lan_discovery_udp_port_override));
    }

    bridge->lan_cached_local_ip =
        resolve_local_lan_ip(bridge->lan_allow_loopback_override);
    bridge->log("[lan] server started on tcp=" + std::to_string(bound_tcp_port) +
                " discovery_udp=" +
                std::to_string(bridge->lan_discovery.local_port()) + " ip=" +
                bridge->lan_cached_local_ip);
    started_ok = true;
  }

  if (started_ok) {
    bridge->lan_stop_requested.store(false, std::memory_order_release);
    bridge->lan_worker = std::thread(lan_worker_main, bridge);
  }
}

void stop_lan_services(DMBridge *bridge) {
  if (bridge == nullptr) {
    return;
  }
  bridge->lan_stop_requested.store(true, std::memory_order_release);
  if (bridge->lan_worker.joinable()) {
    bridge->lan_worker.join();
  }
  {
    std::lock_guard lock(bridge->lan_mutex);
    if (bridge->lan_server != nullptr) {
      bridge->lan_server->stop();
    }
    bridge->lan_discovery.stop();
  }

  // Stop any active LAN links cleanly without disturbing USB links.
  const auto current_links = snapshot_links(bridge);
  for (const auto &link : current_links) {
    if (link != nullptr && link->is_lan_link) {
      link->stop_requested.store(true);
      link->wake_cv.notify_all();
    }
  }
}

void update_lan_host_name(DMBridge *bridge, const std::string &host_name) {
  if (bridge == nullptr) {
    return;
  }
  std::lock_guard lock(bridge->lan_mutex);
  if (bridge->lan_server != nullptr) {
    bridge->lan_server->set_host_name(host_name);
    if (bridge->lan_discovery.is_running()) {
      bridge->lan_discovery.update_advertisement(
          host_name, bridge->lan_identity_store.host_fingerprint(),
          bridge->lan_server->local_tcp_port());
    }
  }
}

void notify_arbiter_usb_connected(DMBridge *bridge,
                                  const std::shared_ptr<DeviceLink> &usb_link) {
  if (bridge == nullptr || usb_link == nullptr || usb_link->is_lan_link) {
    return;
  }
  UsbDeviceIdentity identity{};
  {
    std::lock_guard snap_lock(usb_link->snapshot_mutex);
    if (!usb_link->active_device_valid) {
      return;
    }
    identity = usb_link->active_device;
  }
  const std::string key = resolve_usb_arbiter_key(identity);
  usb_link->arbiter_device_key = key;

  deskmate::lan::ArbiterAction action = deskmate::lan::ArbiterAction::NoChange;
  bool lan_silenced_now = false;
  {
    std::lock_guard lock(bridge->lan_mutex);
    action = bridge->transport_arbiter.on_usb_connected(key);
    lan_silenced_now = bridge->transport_arbiter.is_lan_silenced(key);
  }
  if (action == deskmate::lan::ArbiterAction::SwitchLanToUsb ||
      lan_silenced_now) {
    const auto links = snapshot_links(bridge);
    for (const auto &other : links) {
      if (other != nullptr && other->is_lan_link &&
          other->arbiter_device_key == key) {
        other->lan_silenced.store(true, std::memory_order_release);
        if (other->last_dispatched_capture_intent.exchange(0) != 0) {
          dispatch_intent(bridge, other->link_id, 0, 0);
        }
        other->log("[lan] silenced duplicate LAN stream (USB wired link active for " +
                   key + ")");
      }
    }
  }
}

void notify_arbiter_usb_disconnected(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &usb_link) {
  if (bridge == nullptr || usb_link == nullptr || usb_link->is_lan_link ||
      usb_link->arbiter_device_key.empty()) {
    return;
  }
  const std::string key = usb_link->arbiter_device_key;
  deskmate::lan::ArbiterAction action = deskmate::lan::ArbiterAction::NoChange;
  {
    std::lock_guard lock(bridge->lan_mutex);
    action = bridge->transport_arbiter.on_usb_disconnected(key, true);
  }
  if (action == deskmate::lan::ArbiterAction::SwitchUsbToLan ||
      action == deskmate::lan::ArbiterAction::ActivateLan) {
    const auto links = snapshot_links(bridge);
    for (const auto &other : links) {
      if (other != nullptr && other->is_lan_link &&
          other->arbiter_device_key == key) {
        other->lan_silenced.store(false, std::memory_order_release);
        other->needs_keyframe.store(true, std::memory_order_release);
        bool capture_wanted = false;
        bool input_wanted = false;
        {
          std::lock_guard slock(other->session_mutex);
          if (other->session != nullptr && !other->session->is_terminal()) {
            capture_wanted = other->session->capture_encoding_intent();
            input_wanted = other->session->input_injection_intent();
          }
        }
        const int32_t capture_int = capture_wanted ? 1 : 0;
        const int32_t input_int = input_wanted ? 1 : 0;
        other->last_dispatched_capture_intent.store(capture_int);
        dispatch_intent(bridge, other->link_id, capture_int, input_int);
        other->wake_cv.notify_all();
        other->log("[lan] resumed LAN stream after USB disconnect for " + key);
      }
    }
  }
}

void notify_arbiter_lan_disconnected(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &lan_link) {
  if (bridge == nullptr || lan_link == nullptr || !lan_link->is_lan_link ||
      lan_link->arbiter_device_key.empty()) {
    return;
  }
  std::lock_guard lock(bridge->lan_mutex);
  (void)bridge->transport_arbiter.on_lan_disconnected(
      lan_link->arbiter_device_key);
}

}  // namespace deskmate::macos_bridge

extern "C" {

int32_t dm_bridge_set_lan_enabled(DMBridge *bridge, int32_t enabled) {
  if (bridge == nullptr) {
    return -1;
  }
  const bool next = enabled != 0;
  bridge->lan_enabled.store(next, std::memory_order_release);
  if (next) {
    if (!bridge->stop_requested.load(std::memory_order_acquire)) {
      deskmate::macos_bridge::start_lan_services(bridge);
    }
  } else {
    deskmate::macos_bridge::stop_lan_services(bridge);
  }
  return 0;
}

int32_t dm_bridge_get_lan_enabled(DMBridge *bridge) {
  if (bridge == nullptr) {
    return 0;
  }
  return bridge->lan_enabled.load(std::memory_order_acquire) ? 1 : 0;
}

char *dm_bridge_lan_status_json(DMBridge *bridge) {
  if (bridge == nullptr) {
    return nullptr;
  }
  const std::string host_name =
      deskmate::macos_bridge::effective_lan_host_name(bridge);
  std::ostringstream json;
  {
    std::lock_guard lock(bridge->lan_mutex);
    deskmate::macos_bridge::ensure_lan_identity_and_pairing_locked(bridge);
    const bool enabled = bridge->lan_enabled.load(std::memory_order_acquire);
    const bool running =
        bridge->lan_server != nullptr && bridge->lan_server->is_running();
    const std::uint16_t tcp_port =
        running ? bridge->lan_server->local_tcp_port()
                : bridge->lan_tcp_port_override;
    const std::uint16_t discovery_port =
        bridge->lan_discovery.is_running()
            ? bridge->lan_discovery.local_port()
            : bridge->lan_discovery_udp_port_override;
    const std::string local_ip =
        bridge->lan_cached_local_ip.empty()
            ? deskmate::macos_bridge::resolve_local_lan_ip(
                  bridge->lan_allow_loopback_override)
            : bridge->lan_cached_local_ip;
    const std::string host_fp = bridge->lan_identity_store.host_fingerprint();
    const std::string pin =
        bridge->lan_pairing != nullptr ? bridge->lan_pairing->current_pin() : "";
    const bool pin_locked = bridge->lan_pairing != nullptr &&
                            bridge->lan_pairing->is_pin_locked_out();
    const std::uint64_t qr_remaining_s =
        bridge->lan_pairing != nullptr
            ? bridge->lan_pairing->qr_remaining_seconds()
            : 0;
    const std::string qr_uri =
        (bridge->lan_pairing != nullptr && !local_ip.empty() && tcp_port > 0)
            ? bridge->lan_pairing->build_pairing_qr_uri(
                  local_ip, tcp_port, host_name, host_fp,
                  bridge->lan_allow_loopback_override)
            : "";
    const auto trusted = bridge->lan_identity_store.trusted_devices();

    json << "{\"enabled\":" << (enabled ? "true" : "false")
         << ",\"running\":" << (running ? "true" : "false")
         << ",\"tcpPort\":" << tcp_port
         << ",\"discoveryPort\":" << discovery_port
         << ",\"localIp\":\"" << deskmate::macos_bridge::json_escape(local_ip)
         << "\""
         << ",\"hostName\":\""
         << deskmate::macos_bridge::json_escape(host_name) << "\""
         << ",\"hostFingerprint\":\""
         << deskmate::macos_bridge::json_escape(host_fp) << "\""
         << ",\"pin\":\"" << deskmate::macos_bridge::json_escape(pin) << "\""
         << ",\"pinLocked\":" << (pin_locked ? "true" : "false")
         << ",\"qrRemainingSeconds\":" << qr_remaining_s
         << ",\"qrUri\":\"" << deskmate::macos_bridge::json_escape(qr_uri)
         << "\""
         << ",\"trustedCount\":" << trusted.size()
         << ",\"trustedDevices\":[";
    for (std::size_t i = 0; i < trusted.size(); ++i) {
      if (i > 0) {
        json << ",";
      }
      json << "{\"fingerprint\":\""
           << deskmate::macos_bridge::json_escape(trusted[i].fingerprint)
           << "\",\"name\":\""
           << deskmate::macos_bridge::json_escape(trusted[i].device_name)
           << "\",\"lastSeenEpochS\":" << trusted[i].last_seen_epoch_s << "}";
    }
    json << "],\"error\":\""
         << deskmate::macos_bridge::json_escape(bridge->lan_last_error)
         << "\"}";
  }

  const std::string text = json.str();
  auto *buffer = static_cast<char *>(std::malloc(text.size() + 1));
  if (buffer == nullptr) {
    return nullptr;
  }
  std::memcpy(buffer, text.c_str(), text.size() + 1);
  return buffer;
}

int32_t dm_bridge_lan_refresh_pairing(DMBridge *bridge) {
  if (bridge == nullptr) {
    return -1;
  }
  std::lock_guard lock(bridge->lan_mutex);
  deskmate::macos_bridge::ensure_lan_identity_and_pairing_locked(bridge);
  return bridge->lan_pairing->refresh_pairing() ? 0 : -1;
}

int32_t dm_bridge_lan_revoke_device(DMBridge *bridge, const char *fingerprint) {
  if (bridge == nullptr || fingerprint == nullptr || fingerprint[0] == '\0') {
    return -1;
  }
  bool revoked = false;
  {
    std::lock_guard lock(bridge->lan_mutex);
    deskmate::macos_bridge::ensure_lan_identity_and_pairing_locked(bridge);
    revoked = bridge->lan_identity_store.revoke_device(fingerprint);
  }
  if (revoked) {
    const auto links = deskmate::macos_bridge::snapshot_links(bridge);
    for (const auto &link : links) {
      if (link != nullptr && link->is_lan_link &&
          link->lan_fingerprint == fingerprint) {
        link->disconnect_requested.store(true);
        link->wake_cv.notify_all();
      }
    }
  }
  return revoked ? 0 : -1;
}

int32_t dm_bridge_lan_clear_trusted_devices(DMBridge *bridge) {
  if (bridge == nullptr) {
    return -1;
  }
  bool ok = false;
  {
    std::lock_guard lock(bridge->lan_mutex);
    deskmate::macos_bridge::ensure_lan_identity_and_pairing_locked(bridge);
    ok = bridge->lan_identity_store.clear_trusted_devices();
  }
  const auto links = deskmate::macos_bridge::snapshot_links(bridge);
  for (const auto &link : links) {
    if (link != nullptr && link->is_lan_link) {
      link->disconnect_requested.store(true);
      link->wake_cv.notify_all();
    }
  }
  return ok ? 0 : -1;
}

int32_t dm_bridge_link_lan_metrics(DMBridge *bridge, uint64_t link_id,
                                   DMLanLinkMetrics *out) {
  if (bridge == nullptr || out == nullptr) {
    return 0;
  }
  auto link = deskmate::macos_bridge::find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  std::memset(out, 0, sizeof(*out));
  out->is_lan = link->is_lan_link ? 1 : 0;
  out->udp_active =
      (link->is_lan_link && link->lan_udp_bound.load(std::memory_order_relaxed) &&
       !link->lan_fallback_tcp.load(std::memory_order_relaxed))
          ? 1
          : 0;
  out->fallback_tcp =
      (link->is_lan_link &&
       link->lan_fallback_tcp.load(std::memory_order_relaxed))
          ? 1
          : 0;
  out->silenced_by_usb =
      (link->is_lan_link && link->lan_silenced.load(std::memory_order_relaxed))
          ? 1
          : 0;
  out->rtt_us = link->lan_rtt_us.load(std::memory_order_relaxed);
  out->jitter_us = link->lan_jitter_us.load(std::memory_order_relaxed);
  out->loss_ppm = link->lan_loss_ppm.load(std::memory_order_relaxed);
  out->fec_recovered_frames =
      link->lan_fec_recovered_frames.load(std::memory_order_relaxed);
  out->unrecoverable_frames =
      link->lan_unrecoverable_frames.load(std::memory_order_relaxed);
  out->target_bitrate_kbps =
      link->lan_target_bitrate_kbps.load(std::memory_order_relaxed);
  out->udp_frames_sent =
      link->lan_udp_frames_sent.load(std::memory_order_relaxed);
  out->tcp_fallback_frames =
      link->lan_tcp_fallback_frames.load(std::memory_order_relaxed);
  out->udp_bytes_sent =
      link->lan_udp_bytes_sent.load(std::memory_order_relaxed);
  out->udp_data_bytes_sent =
      link->lan_udp_data_bytes_sent.load(std::memory_order_relaxed);
  out->udp_fec_bytes_sent =
      link->lan_udp_fec_bytes_sent.load(std::memory_order_relaxed);
  out->udp_datagrams_sent =
      link->lan_udp_datagrams_sent.load(std::memory_order_relaxed);
  out->udp_frames_failed =
      link->lan_udp_frames_failed.load(std::memory_order_relaxed);
  out->udp_partial_bytes_sent =
      link->lan_udp_partial_bytes_sent.load(std::memory_order_relaxed);
  out->fallback_no_bind_frames =
      link->lan_fallback_no_bind_frames.load(std::memory_order_relaxed);
  out->fallback_config_frames =
      link->lan_fallback_config_frames.load(std::memory_order_relaxed);
  out->fallback_frame_too_large_frames =
      link->lan_fallback_frame_too_large_frames.load(std::memory_order_relaxed);
  out->fallback_session_gate_frames =
      link->lan_fallback_session_gate_frames.load(std::memory_order_relaxed);
  out->fallback_stream_mismatch_frames =
      link->lan_fallback_stream_mismatch_frames.load(std::memory_order_relaxed);
  out->fallback_send_error_frames =
      link->lan_fallback_send_error_frames.load(std::memory_order_relaxed);
  out->fallback_attempts =
      link->lan_fallback_attempts.load(std::memory_order_relaxed);
  out->fallback_tcp_queued_frames =
      link->lan_fallback_tcp_queued_frames.load(std::memory_order_relaxed);
  out->fallback_tcp_rejected_frames =
      link->lan_fallback_tcp_rejected_frames.load(std::memory_order_relaxed);
  out->fallback_resolved_attempts =
      link->lan_fallback_resolved_attempts.load(std::memory_order_relaxed);
  return 1;
}

void dm_bridge_set_lan_test_config(DMBridge *bridge,
                                   const char *trust_store_path,
                                   uint16_t tcp_port, uint16_t udp_video_port,
                                   uint16_t discovery_udp_port,
                                   int32_t allow_loopback,
                                   uint32_t pbkdf2_iterations) {
  if (bridge == nullptr) {
    return;
  }
  std::lock_guard lock(bridge->lan_mutex);
  if (trust_store_path != nullptr && trust_store_path[0] != '\0') {
    bridge->lan_trust_store_path_override = trust_store_path;
  }
  bridge->lan_tcp_port_override = tcp_port;
  bridge->lan_udp_video_port_override = udp_video_port;
  bridge->lan_discovery_udp_port_override = discovery_udp_port;
  bridge->lan_allow_loopback_override = (allow_loopback != 0);
  if (pbkdf2_iterations > 0) {
    bridge->lan_pbkdf2_iterations_override = pbkdf2_iterations;
  }
}

}  // extern "C"
