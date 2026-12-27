#include "BridgeInternal.hpp"

#include <IOKit/IOBSD.h>
#include <IOKit/IOKitLib.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <pwd.h>
#include <sstream>
#include <unistd.h>

namespace deskmate::macos_bridge {

namespace {

std::string trim_and_collapse_lower(std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  bool pending_space = false;
  for (unsigned char ch : raw) {
    if (ch <= 0x7F && std::isspace(ch)) {
      if (!out.empty()) {
        pending_space = true;
      }
      continue;
    }
    if (pending_space) {
      out.push_back(' ');
      pending_space = false;
    }
    if (ch <= 0x7F) {
      out.push_back(static_cast<char>(std::tolower(ch)));
    } else {
      out.push_back(static_cast<char>(ch));
    }
  }
  return out;
}

std::string resolve_usb_stable_key(const UsbDeviceIdentity &identity,
                                   std::uint64_t link_id) {
  if (!identity.serial.empty()) {
    const std::string serial = trim_and_collapse_lower(identity.serial);
    if (!serial.empty()) {
      return "usb:serial:" + serial;
    }
  }
  if (!identity.id.empty()) {
    return "usb:id:" + identity.id;
  }
  return "usb:link:" + std::to_string(link_id);
}

std::string resolve_lan_stable_key(const deskmate::lan::LanPeerIdentity &peer,
                                   std::uint64_t link_id) {
  if (!peer.fingerprint.empty()) {
    const std::string fp = trim_and_collapse_lower(peer.fingerprint);
    if (!fp.empty()) {
      return "lan:" + fp;
    }
  }
  return "lan:link:" + std::to_string(link_id);
}

bool arbiter_key_has_other_same_transport_stable_key_locked(
    DMBridge *bridge, bool is_lan, const std::string &arbiter_key,
    const std::string &stable_key) {
  const auto &same_map = is_lan ? bridge->arbiter_lan_links_by_key
                                : bridge->arbiter_usb_links_by_key;
  const auto it = same_map.find(arbiter_key);
  if (it == same_map.end()) {
    return false;
  }
  for (const std::uint64_t id : it->second) {
    const auto rec_it = bridge->arbiter_records_by_link_id.find(id);
    if (rec_it != bridge->arbiter_records_by_link_id.end() &&
        rec_it->second.stable_key != stable_key) {
      return true;
    }
  }
  return false;
}

bool is_generic_device_name(std::string_view name) noexcept {
  return name.empty() || name.size() < 6 || name.find(' ') == std::string_view::npos ||
         name == "deskmate" || name == "deskmate 设备" ||
         name == "deskmate device" || name == "hdc device" ||
         name == "\"hdc device\"" || name == "hisilicon 设备" ||
         name == "lan device" || name == "huawei 设备" ||
         name == "usb device" || name == "harmonyos" || name == "android" ||
         name == "unknown" || name == "usb 设备" || name == "lan 设备" ||
         name == "usb ip 设备";
}

std::string lookup_arbiter_alias_locked(DMBridge *bridge,
                                        const std::string &device_id,
                                        const std::string &stable_key,
                                        const std::string &raw_id_token) {
  if (bridge == nullptr || bridge->arbiter_device_aliases.empty()) {
    return {};
  }
  const auto find_non_empty = [&](const std::string &k) -> std::string {
    if (k.empty()) {
      return {};
    }
    const auto it = bridge->arbiter_device_aliases.find(k);
    if (it != bridge->arbiter_device_aliases.end() && !it->second.empty()) {
      return it->second;
    }
    return {};
  };
  if (std::string alias = find_non_empty(trim_and_collapse_lower(device_id));
      !alias.empty()) {
    return alias;
  }
  if (std::string alias = find_non_empty(trim_and_collapse_lower(stable_key));
      !alias.empty()) {
    return alias;
  }
  if (!raw_id_token.empty()) {
    if (std::string alias = find_non_empty("usb:" + raw_id_token);
        !alias.empty()) {
      return alias;
    }
    if (std::string alias = find_non_empty("lan:" + raw_id_token);
        !alias.empty()) {
      return alias;
    }
  }
  return {};
}

std::string resolve_effective_canonical_name_locked(
    DMBridge *bridge, const std::string &raw_name,
    const std::string &device_id, const std::string &stable_key,
    const std::string &raw_id_token) {
  const std::string alias =
      lookup_arbiter_alias_locked(bridge, device_id, stable_key, raw_id_token);
  if (!is_generic_device_name(alias)) {
    return alias;
  }
  return trim_and_collapse_lower(raw_name);
}

bool platforms_compatible(std::string_view a, std::string_view b) noexcept {
  // Require both sides to report an explicit, identical client platform
  // before allowing model-name/prefix auto-merging.
  if (a.empty() || b.empty() || a == "unknown" || b == "unknown") {
    return false;
  }
  return a == b;
}

bool names_match_or_word_prefix(std::string_view a,
                                std::string_view b) noexcept {
  if (is_generic_device_name(a) || is_generic_device_name(b)) {
    return false;
  }
  if (a == b) {
    return true;
  }
  const std::string_view shorter = a.size() < b.size() ? a : b;
  const std::string_view longer = a.size() < b.size() ? b : a;
  if (longer.size() > shorter.size() &&
      longer.compare(0, shorter.size(), shorter) == 0 &&
      longer[shorter.size()] == ' ') {
    return true;
  }
  return false;
}

std::string select_arbiter_key_locked(DMBridge *bridge, bool is_lan,
                                      const std::string &stable_key,
                                      const std::string &canonical_name,
                                      const std::string &raw_id_token,
                                      const std::string &client_platform) {
  // 1. Exact stable_key already active on either transport.
  if (bridge->arbiter_usb_links_by_key.count(stable_key) > 0 ||
      bridge->arbiter_lan_links_by_key.count(stable_key) > 0) {
    return stable_key;
  }
  for (const auto &kv : bridge->arbiter_records_by_link_id) {
    if (kv.second.stable_key == stable_key) {
      return kv.second.arbiter_key;
    }
  }

  // 2. Explicit paired USB <-> LAN identity binding.
  {
    const auto &bind_map = is_lan ? bridge->arbiter_lan_to_usb_bindings
                                  : bridge->arbiter_usb_to_lan_bindings;
    const auto bind_it = bind_map.find(stable_key);
    if (bind_it != bind_map.end()) {
      const std::string &peer_stable = bind_it->second;
      for (const auto &kv : bridge->arbiter_records_by_link_id) {
        if (kv.second.is_lan != is_lan &&
            kv.second.stable_key == peer_stable) {
          return kv.second.arbiter_key;
        }
      }
      return is_lan ? stable_key : peer_stable;
    }
  }

  // 3. Exact cross-transport hardware identifier match (serial == fingerprint).
  if (!raw_id_token.empty()) {
    std::string matched_key;
    bool ambiguous = false;
    for (const auto &kv : bridge->arbiter_records_by_link_id) {
      const auto &rec = kv.second;
      if (rec.is_lan == is_lan || rec.raw_id_token.empty() ||
          rec.raw_id_token != raw_id_token) {
        continue;
      }
      if (matched_key.empty()) {
        matched_key = rec.arbiter_key;
      } else if (matched_key != rec.arbiter_key) {
        ambiguous = true;
        break;
      }
    }
    if (!ambiguous && !matched_key.empty() &&
        !arbiter_key_has_other_same_transport_stable_key_locked(
            bridge, is_lan, matched_key, stable_key)) {
      return matched_key;
    }
  }

  // 4. Unambiguous same-platform device name or word-boundary prefix match
  //    (e.g. USB "huawei matepad pro" <-> LAN "huawei matepad pro 12.2").
  //    Records bidirectional identity binding so future reconnects merge
  //    deterministically without guessing across platforms or duplicate names.
  if (!is_generic_device_name(canonical_name)) {
    std::string matched_key;
    std::string matched_peer_stable;
    bool ambiguous = false;
    for (const auto &kv : bridge->arbiter_records_by_link_id) {
      const auto &rec = kv.second;
      if (rec.is_lan == is_lan) {
        continue;
      }
      if (!platforms_compatible(client_platform, rec.client_platform)) {
        continue;
      }
      if (!names_match_or_word_prefix(canonical_name, rec.canonical_name)) {
        continue;
      }
      if (matched_key.empty()) {
        matched_key = rec.arbiter_key;
        matched_peer_stable = rec.stable_key;
      } else if (matched_key != rec.arbiter_key) {
        ambiguous = true;
        break;
      }
    }
    if (!ambiguous && !matched_key.empty() &&
        !arbiter_key_has_other_same_transport_stable_key_locked(
            bridge, is_lan, matched_key, stable_key)) {
      if (is_lan) {
        bridge->arbiter_lan_to_usb_bindings[stable_key] = matched_peer_stable;
        bridge->arbiter_usb_to_lan_bindings[matched_peer_stable] = stable_key;
      } else {
        bridge->arbiter_usb_to_lan_bindings[stable_key] = matched_peer_stable;
        bridge->arbiter_lan_to_usb_bindings[matched_peer_stable] = stable_key;
      }
      return matched_key;
    }
  }

  return stable_key;
}

void remove_arbiter_record_locked(DMBridge *bridge, std::uint64_t link_id,
                                  bool is_lan, std::string *removed_key_out,
                                  bool *key_now_empty_out) {
  if (removed_key_out != nullptr) {
    removed_key_out->clear();
  }
  if (key_now_empty_out != nullptr) {
    *key_now_empty_out = false;
  }
  const auto rec_it = bridge->arbiter_records_by_link_id.find(link_id);
  if (rec_it == bridge->arbiter_records_by_link_id.end() ||
      rec_it->second.is_lan != is_lan) {
    return;
  }
  const std::string key = rec_it->second.arbiter_key;
  bridge->arbiter_records_by_link_id.erase(rec_it);

  auto &map = is_lan ? bridge->arbiter_lan_links_by_key
                     : bridge->arbiter_usb_links_by_key;
  const auto set_it = map.find(key);
  if (set_it != map.end()) {
    set_it->second.erase(link_id);
    if (set_it->second.empty()) {
      map.erase(set_it);
      if (key_now_empty_out != nullptr) {
        *key_now_empty_out = true;
      }
    }
  }
  if (removed_key_out != nullptr) {
    *removed_key_out = key;
  }
}

struct ArbiterTransitionTarget {
  std::shared_ptr<DeviceLink> link;
  std::uint64_t generation{0};
  bool was_active{false};
  std::string key;
  std::string reason;
};

void silence_link_locked(
    const std::shared_ptr<DeviceLink> &link, const std::string &key,
    const std::string &reason, bool force_bump,
    std::vector<ArbiterTransitionTarget> *silenced_targets_out) {
  if (link == nullptr) {
    return;
  }
  const bool was_silenced = link->is_link_silenced();
  if (!force_bump && was_silenced) {
    return;
  }
  const std::uint64_t next_gen =
      link->arbiter_generation.fetch_add(1, std::memory_order_acq_rel) + 1ULL;
  if (link->is_lan_link) {
    link->lan_silenced.store(true, std::memory_order_release);
  } else {
    link->usb_silenced.store(true, std::memory_order_release);
  }
  // Lock order: lan_mutex -> links_mutex -> input_mutex.
  // Clearing inside input_mutex after setting silenced=true guarantees
  // no concurrent producer/consumer can retain or dequeue residual events.
  {
    std::lock_guard input_lock(link->input_mutex);
    link->pending_inputs.clear();
    link->pending_pen_inputs.clear();
  }
  const bool was_capture =
      link->last_dispatched_capture_intent.exchange(0) != 0;
  const bool was_input = link->last_dispatched_input_intent.exchange(0) != 0;
  if (silenced_targets_out != nullptr) {
    silenced_targets_out->push_back(ArbiterTransitionTarget{
        link, next_gen, was_capture || was_input, key, reason});
  }
}

void resume_link_locked(
    const std::shared_ptr<DeviceLink> &link, const std::string &key,
    const std::string &reason,
    std::vector<ArbiterTransitionTarget> *resumed_targets_out) {
  if (link == nullptr) {
    return;
  }
  const bool was_silenced = link->is_link_silenced();
  if (!was_silenced) {
    return;
  }
  const std::uint64_t next_gen =
      link->arbiter_generation.fetch_add(1, std::memory_order_acq_rel) + 1ULL;
  if (link->is_lan_link) {
    link->lan_silenced.store(false, std::memory_order_release);
  } else {
    link->usb_silenced.store(false, std::memory_order_release);
  }
  (void)request_bridge_keyframe(link, 0, 0);
  if (resumed_targets_out != nullptr) {
    resumed_targets_out->push_back(
        ArbiterTransitionTarget{link, next_gen, false, key, reason});
  }
}

// Reconciles all active links sharing `key` according to the priority order:
//   IP-over-USB > USB AOA > Wi-Fi LAN
void reconcile_arbiter_key_locked(
    DMBridge *bridge, const std::string &key,
    std::uint64_t newly_attached_link_id,
    std::vector<ArbiterTransitionTarget> *silenced_targets_out,
    std::vector<ArbiterTransitionTarget> *resumed_targets_out) {
  if (bridge == nullptr || key.empty()) {
    return;
  }

  bool has_usb_ip = false;
  bool has_usb_aoa = false;
  bool has_wifi_lan = false;

  bool has_attached_link = false;
  for (const auto &[id, record] : bridge->arbiter_records_by_link_id) {
    if (record.arbiter_key != key) {
      continue;
    }
    has_attached_link = true;
    if (!record.session_ready) {
      continue;
    }
    has_usb_ip |= record.is_usb_ip;
    has_usb_aoa |= !record.is_lan;
    has_wifi_lan |= record.is_lan && !record.is_usb_ip;
  }

  // Keep core DeviceTransportArbiter synchronized with effective winner.
  DMBridge::ManualTransportPreference manual_pref =
      DMBridge::ManualTransportPreference::Auto;
  if (const auto pref_it = bridge->manual_transport_prefs.find(key);
      pref_it != bridge->manual_transport_prefs.end()) {
    manual_pref = pref_it->second;
  }

  // Resolve effective active transport:
  // 1) Honor manual preference when that transport is currently online.
  // 2) Otherwise automatically fall back to priority: IP-over-USB > USB AOA > Wi-Fi LAN.
  DMBridge::ManualTransportPreference winner =
      DMBridge::ManualTransportPreference::Auto;
  const char *reason = "";
  if (manual_pref == DMBridge::ManualTransportPreference::UsbIp && has_usb_ip) {
    winner = DMBridge::ManualTransportPreference::UsbIp;
    reason = "manual IP-over-USB selected";
  } else if (manual_pref == DMBridge::ManualTransportPreference::UsbAoa &&
             has_usb_aoa) {
    winner = DMBridge::ManualTransportPreference::UsbAoa;
    reason = "manual USB AOA selected";
  } else if (manual_pref == DMBridge::ManualTransportPreference::Lan &&
             has_wifi_lan) {
    winner = DMBridge::ManualTransportPreference::Lan;
    reason = "manual Wi-Fi LAN selected";
  } else if (has_usb_ip) {
    winner = DMBridge::ManualTransportPreference::UsbIp;
    reason = "IP-over-USB active";
  } else if (has_usb_aoa) {
    winner = DMBridge::ManualTransportPreference::UsbAoa;
    reason = "USB AOA active";
  } else if (has_wifi_lan) {
    winner = DMBridge::ManualTransportPreference::Lan;
    reason = "LAN active after wired disconnect";
  }

  if (!has_attached_link) {
    bridge->manual_transport_prefs.erase(key);
  }

  const auto desired_pref =
      (winner == DMBridge::ManualTransportPreference::UsbAoa)
          ? deskmate::lan::TransportPreference::UsbFirst
          : deskmate::lan::TransportPreference::LanPreferred;
  (void)bridge->transport_arbiter.set_preference(key, desired_pref);
  if (has_usb_ip || has_wifi_lan) {
    (void)bridge->transport_arbiter.on_lan_connected(key);
  } else {
    (void)bridge->transport_arbiter.on_lan_disconnected(key);
  }
  if (has_usb_aoa) {
    (void)bridge->transport_arbiter.on_usb_connected(key);
  } else {
    (void)bridge->transport_arbiter.on_usb_disconnected(key, true);
  }

  for (const auto &pair : bridge->links) {
    const auto &other = pair.second;
    if (other == nullptr || other->arbiter_device_key != key) {
      continue;
    }
    const bool is_new = (other->link_id == newly_attached_link_id);
    const bool is_winner =
        (winner == DMBridge::ManualTransportPreference::UsbIp &&
         other->is_lan_link && other->is_usb_ip_link) ||
        (winner == DMBridge::ManualTransportPreference::UsbAoa &&
         !other->is_lan_link) ||
        (winner == DMBridge::ManualTransportPreference::Lan &&
         other->is_lan_link && !other->is_usb_ip_link);
    const auto record = bridge->arbiter_records_by_link_id.find(other->link_id);
    const bool ready = record != bridge->arbiter_records_by_link_id.end() &&
                       record->second.session_ready;
    if (winner == DMBridge::ManualTransportPreference::Auto ||
        (is_winner && ready)) {
      resume_link_locked(other, key, reason, resumed_targets_out);
    } else {
      silence_link_locked(other, key, reason, is_new, silenced_targets_out);
    }
  }
}

void register_usb_link_locked(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &usb_link,
    const UsbDeviceIdentity &identity, bool insert_into_links,
    std::string *key_out,
    std::vector<ArbiterTransitionTarget> *silenced_targets_out,
    std::vector<ArbiterTransitionTarget> *resumed_targets_out) {
  if (usb_link->link_id == 0) {
    usb_link->link_id = bridge->next_link_id++;
  }
  if (insert_into_links) {
    bridge->links.emplace(usb_link->link_id, usb_link);
  }

  // If this link_id was already registered under a previous key, detach it first.
  std::string prev_key;
  bool prev_empty = false;
  remove_arbiter_record_locked(bridge, usb_link->link_id, false, &prev_key,
                               &prev_empty);

  const std::string stable_key =
      resolve_usb_stable_key(identity, usb_link->link_id);
  const std::string raw_id_token = trim_and_collapse_lower(identity.serial);
  const std::string canonical_name = resolve_effective_canonical_name_locked(
      bridge, identity.name, identity.id, stable_key, raw_id_token);
  std::string client_platform;
  {
    std::lock_guard snap_lock(usb_link->snapshot_mutex);
    client_platform = trim_and_collapse_lower(usb_link->cached_client_platform);
  }
  const std::string key = select_arbiter_key_locked(
      bridge, false, stable_key, canonical_name, raw_id_token, client_platform);

  if (!prev_key.empty() && prev_key != key) {
    reconcile_arbiter_key_locked(bridge, prev_key, 0, silenced_targets_out,
                                 resumed_targets_out);
  }

  DMBridge::ArbiterLinkRecord rec{};
  rec.link_id = usb_link->link_id;
  rec.session_ready = usb_link->arbiter_session_ready;
  rec.is_lan = false;
  rec.is_usb_ip = false;
  rec.stable_key = stable_key;
  rec.arbiter_key = key;
  rec.canonical_name = canonical_name;
  rec.raw_id_token = raw_id_token;
  rec.client_platform = client_platform;
  bridge->arbiter_records_by_link_id[usb_link->link_id] = std::move(rec);
  bridge->arbiter_usb_links_by_key[key].insert(usb_link->link_id);
  usb_link->arbiter_stable_key = stable_key;
  usb_link->arbiter_device_key = key;

  reconcile_arbiter_key_locked(bridge, key, usb_link->link_id,
                               silenced_targets_out, resumed_targets_out);
  if (key_out != nullptr) {
    *key_out = key;
  }
}

void finalize_silenced_targets(
    DMBridge *bridge,
    const std::vector<ArbiterTransitionTarget> &silenced_targets) {
  for (const auto &target : silenced_targets) {
    const auto &other = target.link;
    if (other == nullptr) {
      continue;
    }
    publish_authoritative_link_intent(bridge, other);
    other->log(std::string(other->is_lan_link ? "[lan]" : "[usb]") +
               " silenced duplicate stream (" + target.reason + " for " +
               target.key + ")");
  }
}

void finalize_resumed_targets(
    DMBridge *bridge,
    const std::vector<ArbiterTransitionTarget> &resumed_targets) {
  for (const auto &target : resumed_targets) {
    const auto &other = target.link;
    if (other == nullptr) {
      continue;
    }
    publish_authoritative_link_intent(bridge, other);
    other->notify_wake(true);
    other->log(std::string(other->is_lan_link ? "[lan]" : "[usb]") +
               " resumed stream (" + target.reason + " for " + target.key +
               ")");
  }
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

[[nodiscard]] bool is_macos_usb_backed_interface(
    const std::string& iface_name) noexcept {
  if (iface_name.empty()) {
    return false;
  }
  CFMutableDictionaryRef matching = ::IOServiceMatching("IONetworkInterface");
  if (matching == nullptr) {
    return false;
  }
  CFStringRef bsd_name = ::CFStringCreateWithCString(
      kCFAllocatorDefault, iface_name.c_str(), kCFStringEncodingUTF8);
  if (bsd_name == nullptr) {
    ::CFRelease(matching);
    return false;
  }
  const void* keys[] = {CFSTR(kIOBSDNameKey)};
  const void* vals[] = {bsd_name};
  CFDictionaryRef prop_match = ::CFDictionaryCreate(
      kCFAllocatorDefault, keys, vals, 1, &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks);
  ::CFRelease(bsd_name);
  if (prop_match == nullptr) {
    ::CFRelease(matching);
    return false;
  }
  ::CFDictionarySetValue(matching, CFSTR(kIOPropertyMatchKey), prop_match);
  ::CFRelease(prop_match);

  // IOServiceGetMatchingService consumes one reference to `matching`.
  io_service_t service =
      ::IOServiceGetMatchingService(kIOMainPortDefault, matching);
  if (service == IO_OBJECT_NULL) {
    return false;
  }

  bool is_usb = false;
  io_registry_entry_t current = service;
  for (int depth = 0; depth < 16; ++depth) {
    if (::IOObjectConformsTo(current, "IOUSBHostInterface") ||
        ::IOObjectConformsTo(current, "IOUSBHostDevice") ||
        ::IOObjectConformsTo(current, "IOUSBInterface") ||
        ::IOObjectConformsTo(current, "IOUSBDevice") ||
        ::IOObjectConformsTo(current, "AppleUSBHostInterface")) {
      is_usb = true;
      break;
    }
    io_registry_entry_t parent = IO_OBJECT_NULL;
    const kern_return_t kr =
        ::IORegistryEntryGetParentEntry(current, kIOServicePlane, &parent);
    if (current != service) {
      ::IOObjectRelease(current);
    }
    if (kr != KERN_SUCCESS || parent == IO_OBJECT_NULL) {
      current = IO_OBJECT_NULL;
      break;
    }
    current = parent;
  }
  if (current != IO_OBJECT_NULL && current != service) {
    ::IOObjectRelease(current);
  }
  ::IOObjectRelease(service);
  return is_usb;
}

platform::LocalLanInterfaces enumerate_host_lan_ipv4() {
  auto result = platform::enumerate_local_lan_ipv4();
  for (auto& iface : result.candidates) {
    if (!iface.is_usb_tether && is_macos_usb_backed_interface(iface.name)) {
      iface.is_usb_tether = true;
      iface.priority = 250;
    }
  }
  platform::rank_local_lan_interfaces(result);
  return result;
}

std::string effective_local_lan_ip_locked(DMBridge *bridge) {
  if (bridge == nullptr) {
    return "";
  }
  if (!bridge->lan_selected_local_ip.empty()) {
    const auto &ips = bridge->lan_cached_local_ips;
    if (std::find(ips.begin(), ips.end(), bridge->lan_selected_local_ip) !=
        ips.end()) {
      bridge->lan_cached_local_ip = bridge->lan_selected_local_ip;
      return bridge->lan_cached_local_ip;
    }
    bridge->lan_selected_local_ip.clear();
  }
  if (!bridge->lan_cached_local_ips.empty()) {
    bridge->lan_cached_local_ip = bridge->lan_cached_local_ips.front();
    return bridge->lan_cached_local_ip;
  }
  bridge->lan_cached_local_ip =
      bridge->lan_allow_loopback_override ? "127.0.0.1" : "";
  return bridge->lan_cached_local_ip;
}

void apply_local_lan_interfaces_locked(
    DMBridge *bridge, const platform::LocalLanInterfaces &interfaces) {
  if (bridge == nullptr) {
    return;
  }
  bridge->lan_cached_local_interfaces = interfaces;
  bridge->lan_cached_local_ips.clear();
  bridge->lan_cached_local_ips.reserve(interfaces.candidates.size());
  std::vector<std::string> usb_ips;
  for (const auto &cand : interfaces.candidates) {
    if (!cand.ipv4.empty()) {
      bridge->lan_cached_local_ips.push_back(cand.ipv4);
      if (cand.is_usb_tether) {
        usb_ips.push_back(cand.ipv4);
      }
    }
  }
  if (bridge->lan_cached_local_ips.empty() &&
      bridge->lan_allow_loopback_override) {
    bridge->lan_cached_local_ips.push_back("127.0.0.1");
  }
  bridge->lan_discovery.set_usb_ips(std::move(usb_ips));
  (void)effective_local_lan_ip_locked(bridge);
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

  bool is_usb_ip = false;
  bool need_iface_refresh = false;
  {
    std::lock_guard lock(bridge->lan_mutex);
    if (bridge->lan_cached_local_interfaces.candidates.empty()) {
      need_iface_refresh = true;
    } else {
      is_usb_ip = deskmate::platform::is_peer_on_usb_network(
          accepted.peer_ip, bridge->lan_cached_local_interfaces);
      if (!is_usb_ip) {
        need_iface_refresh = true;
      }
    }
  }
  if (need_iface_refresh) {
    const auto interfaces = enumerate_host_lan_ipv4();
    std::lock_guard lock(bridge->lan_mutex);
    apply_local_lan_interfaces_locked(bridge, interfaces);
    is_usb_ip = deskmate::platform::is_peer_on_usb_network(
        accepted.peer_ip, bridge->lan_cached_local_interfaces);
  }

  // Evict any existing same-tier LAN link from the exact same peer fingerprint
  // before attaching the new connection so a reconnecting client never collides
  // with its own half-open/zombie link waiting on the 3 s heartbeat timeout.
  if (!accepted.peer.fingerprint.empty()) {
    std::vector<std::shared_ptr<DeviceLink>> stale_links;
    {
      std::lock_guard lock(bridge->links_mutex);
      for (const auto &pair : bridge->links) {
        const auto &existing = pair.second;
        if (existing != nullptr && existing->is_lan_link &&
            existing->is_usb_ip_link == is_usb_ip &&
            existing->lan_fingerprint == accepted.peer.fingerprint) {
          stale_links.push_back(existing);
        }
      }
    }
    for (const auto &stale : stale_links) {
      stale->stop_requested.store(true, std::memory_order_release);
      if (stale->lan_tcp_io != nullptr) {
        stale->lan_tcp_io->cancel();
      }
      stale->notify_wake(true);
      bridge->log("[lan] evicting superseded link=" +
                  std::to_string(stale->link_id) + " for reconnecting peer " +
                  accepted.peer.fingerprint);
    }
  }

  auto link = std::make_shared<DeviceLink>();
  link->bridge = bridge;
  link->is_lan_link = true;
  link->init_lan_wake_pipe();
  link->is_usb_ip_link = is_usb_ip;
  link->lan_tcp_io = std::move(accepted.tcp_io);
  link->lan_encrypted_io = std::move(accepted.encrypted_io);
  link->lan_udp_video = std::move(accepted.udp_video);
  if (is_usb_ip && link->lan_udp_video != nullptr) {
    link->lan_udp_video->set_max_bitrate_kbps(kUsbIpMaxBitrateKbps);
  }
  link->lan_peer_ip = accepted.peer_ip;
  link->lan_fingerprint = accepted.peer.fingerprint;
  link->boundary = std::make_unique<HostBoundaryImpl>(link.get());
  link->clock = std::make_unique<deskmate::protocol::SteadyClock>();

  UsbDeviceIdentity identity{};
  identity.id = device_id;
  identity.name = accepted.peer.device_name.empty()
                      ? (is_usb_ip ? "USB IP 设备" : "LAN 设备")
                      : accepted.peer.device_name;
  identity.manufacturer = is_usb_ip ? "DeskMate USB IP" : "DeskMate LAN";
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
  bool start_silenced = false;
  register_and_attach_lan_link(bridge, link, accepted.peer, &start_silenced);
  if (start_silenced) {
    {
      std::lock_guard slock(link->session_mutex);
      if (link->pending_capture_intent > 0) {
        link->pending_capture_intent = 0;
      }
      if (link->pending_input_intent > 0) {
        link->pending_input_intent = 0;
      }
    }
    link->last_dispatched_capture_intent.store(0);
    link->last_dispatched_input_intent.store(0);
  }
  bridge->log(std::string(is_usb_ip ? "[usb-ip]" : "[lan]") +
              " accepted peer " + identity.name + " (" + accepted.peer_ip +
              ", fp=" + accepted.peer.fingerprint + ", link=" +
              std::to_string(link->link_id) +
              (start_silenced ? ", silenced: higher-priority link active)" : ")"));
  link->worker = std::thread(link_worker, link);
}

void lan_worker_main(DMBridge *bridge) {
  auto next_ip_refresh = std::chrono::steady_clock::now();
  while (!bridge->lan_stop_requested.load(std::memory_order_acquire) &&
         !bridge->stop_requested.load(std::memory_order_acquire)) {
    std::vector<deskmate::platform::AcceptedLanPeer> accepted;
    {
      std::lock_guard pump_lock(bridge->lan_pump_mutex);
      if (bridge->lan_server != nullptr && bridge->lan_server->is_running()) {
        bridge->lan_server->pump();
        accepted = bridge->lan_server->take_accepted_peers();
      }
    }
    {
      std::lock_guard lock(bridge->lan_mutex);
      if (bridge->lan_discovery.is_running()) {
        (void)bridge->lan_discovery.pump();
      }
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= next_ip_refresh) {
      next_ip_refresh = now + std::chrono::seconds(3);
      // Run IOKit interface enumeration outside lan_mutex to avoid stalling callers.
      const auto interfaces = enumerate_host_lan_ipv4();
      std::lock_guard lock(bridge->lan_mutex);
      apply_local_lan_interfaces_locked(bridge, interfaces);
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
  if (home == nullptr || home[0] == '\0') {
    if (struct passwd *pw = ::getpwuid(::getuid());
        pw != nullptr && pw->pw_dir != nullptr && pw->pw_dir[0] != '\0') {
      home = pw->pw_dir;
    }
  }
  if (home != nullptr && home[0] != '\0') {
    return std::string(home) +
           "/Library/Application Support/DeskMate/lan_trust.json";
  }
  return {};
}

void start_lan_services(DMBridge *bridge) {
  if (bridge == nullptr || !bridge->lan_enabled.load(std::memory_order_acquire)) {
    return;
  }
  if (bridge->lan_worker.joinable()) {
    return;
  }

  const std::string host_name = effective_lan_host_name(bridge);
  const auto initial_interfaces = enumerate_host_lan_ipv4();
  bool started_ok = false;
  {
    std::scoped_lock lock(bridge->lan_pump_mutex, bridge->lan_mutex);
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

    apply_local_lan_interfaces_locked(bridge, initial_interfaces);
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
    std::scoped_lock lock(bridge->lan_pump_mutex, bridge->lan_mutex);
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
      link->notify_wake(true);
    }
  }
}

void update_lan_host_name(DMBridge *bridge, const std::string &host_name) {
  if (bridge == nullptr) {
    return;
  }
  std::scoped_lock lock(bridge->lan_pump_mutex, bridge->lan_mutex);
  if (bridge->lan_server != nullptr) {
    bridge->lan_server->set_host_name(host_name);
    if (bridge->lan_discovery.is_running()) {
      bridge->lan_discovery.update_advertisement(
          host_name, bridge->lan_identity_store.host_fingerprint(),
          bridge->lan_server->local_tcp_port());
    }
  }
}

void register_and_attach_lan_link(DMBridge *bridge,
                                  const std::shared_ptr<DeviceLink> &lan_link,
                                  const deskmate::lan::LanPeerIdentity &peer,
                                  bool *start_silenced_out) {
  if (bridge == nullptr || lan_link == nullptr || !lan_link->is_lan_link) {
    return;
  }
  bool start_silenced = false;
  std::string log_name;
  std::string log_platform;
  std::string log_key;
  std::uint64_t log_link_id = 0;
  std::vector<ArbiterTransitionTarget> silenced_targets;
  std::vector<ArbiterTransitionTarget> resumed_targets;
  {
    std::scoped_lock lock(bridge->lan_mutex, bridge->links_mutex);
    if (lan_link->link_id == 0) {
      lan_link->link_id = bridge->next_link_id++;
    }
    std::string prev_key;
    bool prev_empty = false;
    remove_arbiter_record_locked(bridge, lan_link->link_id, true, &prev_key,
                                 &prev_empty);

    const std::string stable_key =
        resolve_lan_stable_key(peer, lan_link->link_id);
    const std::string raw_id_token = trim_and_collapse_lower(peer.fingerprint);
    const std::string canonical_name = resolve_effective_canonical_name_locked(
        bridge, peer.device_name,
        peer.fingerprint.empty() ? std::string() : ("lan:" + peer.fingerprint),
        stable_key, raw_id_token);
    const std::string client_platform = trim_and_collapse_lower(
        deskmate::protocol::client_platform_name(peer.platform));
    const std::string arbiter_key = select_arbiter_key_locked(
        bridge, true, stable_key, canonical_name, raw_id_token,
        client_platform);

    if (!prev_key.empty() && prev_key != arbiter_key) {
      reconcile_arbiter_key_locked(bridge, prev_key, 0, &silenced_targets,
                                   &resumed_targets);
    }

    DMBridge::ArbiterLinkRecord rec{};
    rec.link_id = lan_link->link_id;
    rec.session_ready = lan_link->arbiter_session_ready;
    rec.is_lan = true;
    rec.is_usb_ip = lan_link->is_usb_ip_link;
    rec.stable_key = stable_key;
    rec.arbiter_key = arbiter_key;
    rec.canonical_name = canonical_name;
    rec.raw_id_token = raw_id_token;
    rec.client_platform = client_platform;
    bridge->arbiter_records_by_link_id[lan_link->link_id] = std::move(rec);
    bridge->arbiter_lan_links_by_key[arbiter_key].insert(lan_link->link_id);

    lan_link->arbiter_stable_key = stable_key;
    lan_link->arbiter_device_key = arbiter_key;
    bridge->links.emplace(lan_link->link_id, lan_link);

    log_link_id = lan_link->link_id;
    log_name = canonical_name;
    log_platform = client_platform;
    log_key = arbiter_key;

    reconcile_arbiter_key_locked(bridge, arbiter_key, lan_link->link_id,
                                 &silenced_targets, &resumed_targets);
    start_silenced = lan_link->lan_silenced.load(std::memory_order_acquire);
    if (!start_silenced) {
      lan_link->arbiter_generation.fetch_add(1, std::memory_order_acq_rel);
    }
  }
  bridge->log("[arbiter] link=" + std::to_string(log_link_id) +
              " is_lan=1 name=\"" + log_name + "\" platform=" + log_platform +
              " -> key=" + log_key);
  finalize_silenced_targets(bridge, silenced_targets);
  finalize_resumed_targets(bridge, resumed_targets);
  if (start_silenced_out != nullptr) {
    *start_silenced_out = start_silenced;
  }
}

void bind_arbiter_device_identity(DMBridge *bridge,
                                  const std::string &usb_stable_key,
                                  const std::string &lan_fingerprint) {
  if (bridge == nullptr || usb_stable_key.empty() || lan_fingerprint.empty()) {
    return;
  }
  const std::string lan_stable_key =
      "lan:" + trim_and_collapse_lower(lan_fingerprint);
  std::lock_guard lock(bridge->lan_mutex);
  bridge->arbiter_usb_to_lan_bindings[usb_stable_key] = lan_stable_key;
  bridge->arbiter_lan_to_usb_bindings[lan_stable_key] = usb_stable_key;
}

void register_and_attach_usb_link(DMBridge *bridge,
                                  const std::shared_ptr<DeviceLink> &usb_link) {
  if (bridge == nullptr || usb_link == nullptr || usb_link->is_lan_link) {
    return;
  }
  UsbDeviceIdentity identity{};
  bool valid = false;
  {
    std::lock_guard snap_lock(usb_link->snapshot_mutex);
    valid = usb_link->active_device_valid;
    if (valid) {
      identity = usb_link->active_device;
    }
  }
  std::string key;
  std::vector<ArbiterTransitionTarget> silenced_targets;
  std::vector<ArbiterTransitionTarget> resumed_targets;
  {
    std::scoped_lock lock(bridge->lan_mutex, bridge->links_mutex);
    if (valid) {
      register_usb_link_locked(bridge, usb_link, identity, true, &key,
                               &silenced_targets, &resumed_targets);
    } else {
      if (usb_link->link_id == 0) {
        usb_link->link_id = bridge->next_link_id++;
      }
      bridge->links.emplace(usb_link->link_id, usb_link);
    }
  }
  finalize_silenced_targets(bridge, silenced_targets);
  finalize_resumed_targets(bridge, resumed_targets);
}

void update_arbiter_usb_link_id(DMBridge *bridge,
                                const std::shared_ptr<DeviceLink> &usb_link,
                                std::uint64_t old_link_id,
                                std::uint64_t new_link_id) {
  if (bridge == nullptr || usb_link == nullptr || usb_link->is_lan_link ||
      old_link_id == new_link_id) {
    return;
  }
  std::scoped_lock lock(bridge->lan_mutex, bridge->links_mutex);
  const auto rec_it = bridge->arbiter_records_by_link_id.find(old_link_id);
  if (rec_it == bridge->arbiter_records_by_link_id.end() ||
      rec_it->second.is_lan) {
    return;
  }
  DMBridge::ArbiterLinkRecord moved = std::move(rec_it->second);
  bridge->arbiter_records_by_link_id.erase(rec_it);
  const std::string key = moved.arbiter_key;
  moved.link_id = new_link_id;
  bridge->arbiter_records_by_link_id[new_link_id] = std::move(moved);
  auto &set = bridge->arbiter_usb_links_by_key[key];
  set.erase(old_link_id);
  set.insert(new_link_id);
}

void notify_arbiter_usb_connected(DMBridge *bridge,
                                  const std::shared_ptr<DeviceLink> &usb_link) {
  if (bridge == nullptr || usb_link == nullptr || usb_link->is_lan_link) {
    return;
  }
  UsbDeviceIdentity identity{};
  std::string log_platform;
  {
    std::lock_guard snap_lock(usb_link->snapshot_mutex);
    if (!usb_link->active_device_valid) {
      return;
    }
    identity = usb_link->active_device;
    log_platform = trim_and_collapse_lower(usb_link->cached_client_platform);
  }
  std::string key;
  std::uint64_t log_link_id = 0;
  std::vector<ArbiterTransitionTarget> silenced_targets;
  std::vector<ArbiterTransitionTarget> resumed_targets;
  {
    std::scoped_lock lock(bridge->lan_mutex, bridge->links_mutex);
    register_usb_link_locked(bridge, usb_link, identity, false, &key,
                             &silenced_targets, &resumed_targets);
    log_link_id = usb_link->link_id;
  }
  bridge->log("[arbiter] link=" + std::to_string(log_link_id) +
              " is_lan=0 name=\"" + trim_and_collapse_lower(identity.name) +
              "\" platform=" + log_platform + " -> key=" + key);
  finalize_silenced_targets(bridge, silenced_targets);
  finalize_resumed_targets(bridge, resumed_targets);
}

void notify_arbiter_lan_updated(DMBridge *bridge,
                                const std::shared_ptr<DeviceLink> &lan_link) {
  if (bridge == nullptr || lan_link == nullptr || !lan_link->is_lan_link) {
    return;
  }
  std::string dev_name;
  std::string dev_id;
  std::string client_platform;
  std::string fallback_fp;
  {
    std::lock_guard snap_lock(lan_link->snapshot_mutex);
    if (lan_link->active_device_valid) {
      dev_name = lan_link->active_device.name;
      dev_id = lan_link->active_device.id;
      fallback_fp = lan_link->active_device.serial;
    }
    client_platform = trim_and_collapse_lower(lan_link->cached_client_platform);
  }
  std::string log_name;
  std::string log_key;
  std::uint64_t log_link_id = 0;
  bool updated = false;
  std::vector<ArbiterTransitionTarget> silenced_targets;
  std::vector<ArbiterTransitionTarget> resumed_targets;
  {
    std::scoped_lock lock(bridge->lan_mutex, bridge->links_mutex);
    log_link_id = lan_link->link_id;
    if (bridge->links.find(lan_link->link_id) == bridge->links.end()) {
      return;
    }
    std::string stable_key;
    std::string raw_id_token;
    std::string existing_name;
    std::string existing_platform;
    bool is_usb_ip = lan_link->is_usb_ip_link;
    if (const auto rec_it =
            bridge->arbiter_records_by_link_id.find(lan_link->link_id);
        rec_it != bridge->arbiter_records_by_link_id.end() &&
        rec_it->second.is_lan) {
      stable_key = rec_it->second.stable_key;
      raw_id_token = rec_it->second.raw_id_token;
      existing_name = rec_it->second.canonical_name;
      existing_platform = rec_it->second.client_platform;
      is_usb_ip = rec_it->second.is_usb_ip;
    } else {
      const std::string fp =
          !lan_link->lan_fingerprint.empty() ? lan_link->lan_fingerprint
                                             : fallback_fp;
      stable_key = !fp.empty() ? ("lan:" + trim_and_collapse_lower(fp))
                               : ("lan:link:" + std::to_string(lan_link->link_id));
      raw_id_token = trim_and_collapse_lower(fp);
    }

    std::string prev_key;
    bool prev_empty = false;
    remove_arbiter_record_locked(bridge, lan_link->link_id, true, &prev_key,
                                 &prev_empty);

    std::string canonical_name = resolve_effective_canonical_name_locked(
        bridge, dev_name, dev_id, stable_key, raw_id_token);
    if (canonical_name.empty()) {
      canonical_name = existing_name;
    }
    if ((client_platform.empty() || client_platform == "unknown") &&
        !existing_platform.empty() && existing_platform != "unknown") {
      client_platform = existing_platform;
    }
    const std::string arbiter_key = select_arbiter_key_locked(
        bridge, true, stable_key, canonical_name, raw_id_token,
        client_platform);

    if (!prev_key.empty() && prev_key != arbiter_key) {
      reconcile_arbiter_key_locked(bridge, prev_key, 0, &silenced_targets,
                                   &resumed_targets);
    }

    DMBridge::ArbiterLinkRecord rec{};
    rec.link_id = lan_link->link_id;
    rec.session_ready = lan_link->arbiter_session_ready;
    rec.is_lan = true;
    rec.is_usb_ip = is_usb_ip;
    rec.stable_key = stable_key;
    rec.arbiter_key = arbiter_key;
    rec.canonical_name = canonical_name;
    rec.raw_id_token = raw_id_token;
    rec.client_platform = client_platform;
    bridge->arbiter_records_by_link_id[lan_link->link_id] = std::move(rec);
    bridge->arbiter_lan_links_by_key[arbiter_key].insert(lan_link->link_id);

    lan_link->arbiter_stable_key = stable_key;
    lan_link->arbiter_device_key = arbiter_key;

    reconcile_arbiter_key_locked(bridge, arbiter_key, 0, &silenced_targets,
                                 &resumed_targets);
    log_name = canonical_name;
    log_key = arbiter_key;
    updated = true;
  }
  if (updated) {
    bridge->log("[arbiter] link=" + std::to_string(log_link_id) +
                " is_lan=1 name=\"" + log_name + "\" platform=" +
                client_platform + " -> key=" + log_key);
  }
  finalize_silenced_targets(bridge, silenced_targets);
  finalize_resumed_targets(bridge, resumed_targets);
}

void set_arbiter_device_aliases(
    DMBridge *bridge,
    std::unordered_map<std::string, std::string> aliases_by_device_id) {
  if (bridge == nullptr) {
    return;
  }
  std::unordered_map<std::string, std::string> normalized;
  normalized.reserve(aliases_by_device_id.size());
  for (const auto &kv : aliases_by_device_id) {
    const std::string key = trim_and_collapse_lower(kv.first);
    const std::string val = trim_and_collapse_lower(kv.second);
    if (!key.empty() && !val.empty()) {
      normalized[key] = val;
    }
  }
  std::vector<std::shared_ptr<DeviceLink>> links_to_refresh;
  {
    std::scoped_lock lock(bridge->lan_mutex, bridge->links_mutex);
    bridge->arbiter_device_aliases = std::move(normalized);
    links_to_refresh.reserve(bridge->links.size());
    for (const auto &kv : bridge->links) {
      if (kv.second != nullptr) {
        links_to_refresh.push_back(kv.second);
      }
    }
  }
  for (const auto &link : links_to_refresh) {
    if (link->is_lan_link) {
      notify_arbiter_lan_updated(bridge, link);
    } else {
      notify_arbiter_usb_connected(bridge, link);
    }
  }
}

void update_arbiter_session_ready(const std::shared_ptr<DeviceLink> &link,
                                  bool ready) {
  DMBridge *bridge = link->bridge;
  std::vector<ArbiterTransitionTarget> silenced_targets;
  std::vector<ArbiterTransitionTarget> resumed_targets;
  {
    std::scoped_lock lock(bridge->lan_mutex, bridge->links_mutex);
    link->arbiter_session_ready = ready;
    const auto record = bridge->arbiter_records_by_link_id.find(link->link_id);
    if (record == bridge->arbiter_records_by_link_id.end() ||
        record->second.session_ready == ready) {
      return;
    }
    record->second.session_ready = ready;
    reconcile_arbiter_key_locked(bridge, record->second.arbiter_key, 0,
                                 &silenced_targets, &resumed_targets);
  }
  finalize_silenced_targets(bridge, silenced_targets);
  finalize_resumed_targets(bridge, resumed_targets);
}

void notify_arbiter_usb_disconnected(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &usb_link) {
  if (bridge == nullptr || usb_link == nullptr || usb_link->is_lan_link) {
    return;
  }
  std::string key;
  std::vector<ArbiterTransitionTarget> silenced_targets;
  std::vector<ArbiterTransitionTarget> resumed_targets;
  {
    std::scoped_lock lock(bridge->lan_mutex, bridge->links_mutex);
    bool key_now_empty = false;
    remove_arbiter_record_locked(bridge, usb_link->link_id, false, &key,
                                 &key_now_empty);
    if (key.empty()) {
      return;
    }
    usb_link->arbiter_device_key.clear();
    usb_link->arbiter_stable_key.clear();
    reconcile_arbiter_key_locked(bridge, key, 0, &silenced_targets,
                                 &resumed_targets);
  }
  finalize_silenced_targets(bridge, silenced_targets);
  finalize_resumed_targets(bridge, resumed_targets);
}

void notify_arbiter_lan_disconnected(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &lan_link) {
  if (bridge == nullptr || lan_link == nullptr || !lan_link->is_lan_link) {
    return;
  }
  std::vector<ArbiterTransitionTarget> silenced_targets;
  std::vector<ArbiterTransitionTarget> resumed_targets;
  {
    std::scoped_lock lock(bridge->lan_mutex, bridge->links_mutex);
    std::string key;
    bool key_now_empty = false;
    remove_arbiter_record_locked(bridge, lan_link->link_id, true, &key,
                                 &key_now_empty);
    if (key.empty()) {
      return;
    }
    lan_link->arbiter_device_key.clear();
    lan_link->arbiter_stable_key.clear();
    reconcile_arbiter_key_locked(bridge, key, 0, &silenced_targets,
                                 &resumed_targets);
  }
  finalize_silenced_targets(bridge, silenced_targets);
  finalize_resumed_targets(bridge, resumed_targets);
}

const char *link_transport_kind(
    const std::shared_ptr<DeviceLink> &link) noexcept {
  if (link == nullptr) {
    return "usb_aoa";
  }
  if (!link->is_lan_link) {
    return "usb_aoa";
  }
  return link->is_usb_ip_link ? "usb_ip" : "lan";
}

const char *transport_kind_label(std::string_view kind) noexcept {
  if (kind == "usb_ip") {
    return "USB 共享网络";
  }
  if (kind == "lan") {
    return "局域网";
  }
  return "USB 有线";
}

int32_t switch_link_transport(DMBridge *bridge, std::uint64_t link_id,
                              const std::string &target_kind) {
  if (bridge == nullptr || link_id == 0) {
    return -1;
  }
  DMBridge::ManualTransportPreference target_pref =
      DMBridge::ManualTransportPreference::Auto;
  if (target_kind == "auto") {
    target_pref = DMBridge::ManualTransportPreference::Auto;
  } else if (target_kind == "usb_aoa" || target_kind == "usb") {
    target_pref = DMBridge::ManualTransportPreference::UsbAoa;
  } else if (target_kind == "usb_ip" || target_kind == "usb_net") {
    target_pref = DMBridge::ManualTransportPreference::UsbIp;
  } else if (target_kind == "lan" || target_kind == "wifi") {
    target_pref = DMBridge::ManualTransportPreference::Lan;
  } else {
    return -1;
  }

  std::vector<ArbiterTransitionTarget> silenced_targets;
  std::vector<ArbiterTransitionTarget> resumed_targets;
  {
    std::scoped_lock lock(bridge->lan_mutex, bridge->links_mutex);
    const auto link_it = bridge->links.find(link_id);
    if (link_it == bridge->links.end() || link_it->second == nullptr) {
      return -1;
    }
    const std::string key = link_it->second->arbiter_device_key;
    if (key.empty()) {
      return -1;
    }
    if (target_pref != DMBridge::ManualTransportPreference::Auto) {
      bool target_online = false;
      for (const auto &kv : bridge->links) {
        const auto &cand = kv.second;
        if (cand == nullptr || cand->arbiter_device_key != key) {
          continue;
        }
        const bool match =
            (target_pref == DMBridge::ManualTransportPreference::UsbIp &&
             cand->is_lan_link && cand->is_usb_ip_link) ||
            (target_pref == DMBridge::ManualTransportPreference::UsbAoa &&
             !cand->is_lan_link) ||
            (target_pref == DMBridge::ManualTransportPreference::Lan &&
             cand->is_lan_link && !cand->is_usb_ip_link);
        if (match) {
          target_online = true;
          break;
        }
      }
      if (!target_online) {
        return -2;
      }
      bridge->manual_transport_prefs[key] = target_pref;
    } else {
      bridge->manual_transport_prefs.erase(key);
    }
    reconcile_arbiter_key_locked(bridge, key, 0, &silenced_targets,
                                 &resumed_targets);
  }
  // Release lan_mutex & links_mutex before dispatching intent callbacks.
  finalize_silenced_targets(bridge, silenced_targets);
  finalize_resumed_targets(bridge, resumed_targets);
  return 0;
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
  bool usb_tether_device_detected = false;
  bool usb_tether_rndis_detected = false;
  {
    std::lock_guard snap_lock(bridge->snapshot_mutex);
    usb_tether_device_detected = bridge->usb_tether_device_present;
    usb_tether_rndis_detected = bridge->usb_tether_rndis_present;
  }
  bool need_iface_refresh = false;
  {
    std::lock_guard lock(bridge->lan_mutex);
    need_iface_refresh = bridge->lan_cached_local_ips.empty();
  }
  if (need_iface_refresh) {
    const auto interfaces = deskmate::macos_bridge::enumerate_host_lan_ipv4();
    std::lock_guard lock(bridge->lan_mutex);
    deskmate::macos_bridge::apply_local_lan_interfaces_locked(bridge, interfaces);
  }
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
        deskmate::macos_bridge::effective_local_lan_ip_locked(bridge);
    std::vector<std::string> local_ips = bridge->lan_cached_local_ips;
    if (local_ips.empty() && !local_ip.empty()) {
      local_ips.push_back(local_ip);
    }
    const auto &local_ifaces = bridge->lan_cached_local_interfaces.candidates;
    std::vector<std::string> usb_ips;
    for (const auto &cand : local_ifaces) {
      if (cand.is_usb_tether && !cand.ipv4.empty()) {
        usb_ips.push_back(cand.ipv4);
      }
    }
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
         << ",\"localIps\":[";
    for (std::size_t i = 0; i < local_ips.size(); ++i) {
      if (i > 0) {
        json << ",";
      }
      json << "\"" << deskmate::macos_bridge::json_escape(local_ips[i]) << "\"";
    }
    json << "]"
         << ",\"usbIps\":[";
    for (std::size_t i = 0; i < usb_ips.size(); ++i) {
      if (i > 0) {
        json << ",";
      }
      json << "\"" << deskmate::macos_bridge::json_escape(usb_ips[i]) << "\"";
    }
    json << "]"
         << ",\"localInterfaces\":[";
    bool wrote_iface = false;
    for (const auto &cand : local_ifaces) {
      if (cand.ipv4.empty()) {
        continue;
      }
      if (wrote_iface) {
        json << ",";
      }
      wrote_iface = true;
      json << "{\"name\":\""
           << deskmate::macos_bridge::json_escape(cand.name)
           << "\",\"ip\":\""
           << deskmate::macos_bridge::json_escape(cand.ipv4)
           << "\",\"isUsb\":" << (cand.is_usb_tether ? "true" : "false") << "}";
    }
    json << "]"
         << ",\"usbTetherDeviceDetected\":"
         << (usb_tether_device_detected ? "true" : "false")
         << ",\"usbTetherRndisDetected\":"
         << (usb_tether_rndis_detected ? "true" : "false")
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

int32_t dm_bridge_select_lan_ip(DMBridge *bridge, const char *ip) {
  if (bridge == nullptr) {
    return -1;
  }
  if (ip == nullptr || ip[0] == '\0') {
    std::lock_guard lock(bridge->lan_mutex);
    bridge->lan_selected_local_ip.clear();
    (void)deskmate::macos_bridge::effective_local_lan_ip_locked(bridge);
    return 0;
  }
  const std::string candidate(ip);
  bool need_refresh = false;
  {
    std::lock_guard lock(bridge->lan_mutex);
    if (deskmate::lan::validate_lan_address(
            candidate, bridge->lan_allow_loopback_override) !=
        deskmate::lan::LanPolicyError::Ok) {
      return -1;
    }
    need_refresh = bridge->lan_cached_local_ips.empty();
  }
  if (need_refresh) {
    const auto interfaces = deskmate::macos_bridge::enumerate_host_lan_ipv4();
    std::lock_guard lock(bridge->lan_mutex);
    deskmate::macos_bridge::apply_local_lan_interfaces_locked(bridge, interfaces);
  }
  std::lock_guard lock(bridge->lan_mutex);
  const auto &ips = bridge->lan_cached_local_ips;
  if (std::find(ips.begin(), ips.end(), candidate) == ips.end()) {
    return -1;
  }
  bridge->lan_selected_local_ip = candidate;
  bridge->lan_cached_local_ip = candidate;
  return 0;
}

void dm_bridge_refresh_local_network(DMBridge *bridge) {
  if (bridge == nullptr) {
    return;
  }
  const auto interfaces = deskmate::macos_bridge::enumerate_host_lan_ipv4();
  std::lock_guard lock(bridge->lan_mutex);
  deskmate::macos_bridge::apply_local_lan_interfaces_locked(bridge, interfaces);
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
        link->notify_wake(true);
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
      link->notify_wake(true);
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

int32_t dm_bridge_current_link_intent_for_link(DMBridge *bridge,
                                               uint64_t link_id,
                                               int32_t *capture_out,
                                               int32_t *input_out,
                                               uint64_t *generation_out) {
  auto link = deskmate::macos_bridge::find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  std::lock_guard intent_lock(link->intent_dispatch_mutex);
  if (capture_out != nullptr) {
    *capture_out =
        link->last_dispatched_capture_intent.load(std::memory_order_acquire);
  }
  if (input_out != nullptr) {
    *input_out =
        link->last_dispatched_input_intent.load(std::memory_order_acquire);
  }
  if (generation_out != nullptr) {
    *generation_out = link->has_dispatched_intent
                          ? link->last_dispatched_intent_gen
                          : link->arbiter_generation.load(
                                std::memory_order_acquire);
  }
  return link->has_dispatched_intent ? 1 : 0;
}

int32_t dm_bridge_is_lan_silenced_for_link(DMBridge *bridge, uint64_t link_id) {
  auto link = deskmate::macos_bridge::find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  return link->is_link_silenced() ? 1 : 0;
}

int32_t dm_bridge_switch_link_transport(DMBridge *bridge, uint64_t link_id,
                                        const char *target_transport) {
  if (bridge == nullptr || target_transport == nullptr ||
      target_transport[0] == '\0') {
    return -1;
  }
  return deskmate::macos_bridge::switch_link_transport(bridge, link_id,
                                                       target_transport);
}

uint64_t dm_bridge_arbiter_generation_for_link(DMBridge *bridge,
                                               uint64_t link_id) {
  auto link = deskmate::macos_bridge::find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  return link->arbiter_generation.load(std::memory_order_acquire);
}

int32_t dm_bridge_is_lan_input_generation_valid(DMBridge *bridge,
                                                uint64_t link_id,
                                                uint64_t generation) {
  auto link = deskmate::macos_bridge::find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  std::lock_guard lan_lock(bridge->lan_mutex);
  if (link->is_link_silenced()) {
    return 0;
  }
  return link->arbiter_generation.load(std::memory_order_acquire) == generation
             ? 1
             : 0;
}

void dm_bridge_set_device_aliases(DMBridge *bridge,
                                  const char *const *device_ids,
                                  const char *const *alias_names,
                                  int32_t count) {
  if (bridge == nullptr) {
    return;
  }
  std::unordered_map<std::string, std::string> aliases;
  if (device_ids != nullptr && alias_names != nullptr && count > 0) {
    aliases.reserve(static_cast<std::size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
      if (device_ids[i] != nullptr && alias_names[i] != nullptr &&
          device_ids[i][0] != '\0' && alias_names[i][0] != '\0') {
        aliases[device_ids[i]] = alias_names[i];
      }
    }
  }
  deskmate::macos_bridge::set_arbiter_device_aliases(bridge,
                                                     std::move(aliases));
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
