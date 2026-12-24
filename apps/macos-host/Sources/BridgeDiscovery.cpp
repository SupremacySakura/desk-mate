#include "BridgeInternal.hpp"

#ifdef __APPLE__
#include <libproc.h>
#include <pthread/qos.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>
#include <string_view>

namespace deskmate::macos_bridge {

namespace {

std::string trim_ascii(std::string value) {
  auto keep = [](unsigned char ch) { return ch >= 0x20 && ch != 0x7F; };
  std::string cleaned;
  cleaned.reserve(value.size());
  for (unsigned char ch : value) {
    if (keep(ch)) {
      cleaned.push_back(static_cast<char>(ch));
    }
  }
  const auto start = cleaned.find_first_not_of(" \t");
  if (start == std::string::npos) {
    return "";
  }
  const auto end = cleaned.find_last_not_of(" \t");
  return cleaned.substr(start, end - start + 1);
}

std::string read_usb_string(libusb_device_handle *handle, std::uint8_t index) {
  if (handle == nullptr || index == 0) {
    return "";
  }
  unsigned char buffer[256] = {};
  const int rc = libusb_get_string_descriptor_ascii(
      handle, index, buffer, static_cast<int>(sizeof(buffer) - 1));
  if (rc <= 0) {
    return "";
  }
  return trim_ascii(std::string(reinterpret_cast<const char *>(buffer),
                                static_cast<std::size_t>(rc)));
}

bool is_generic_device_name(const std::string &name) {
  return name.empty() || name == "Android" || name == "Accessory" ||
         name == "AOA" || name == "DeskMate" ||
         name == "DeskMate Extended Display" ||
         name == "DeskMate accessory" || name == "DeskMate device" ||
         name == "HarmonyOS 设备" || name == "HarmonyOS / Android 设备" ||
         name == "DeskMate 设备";
}

std::string format_usb_fallback_id(std::uint16_t vendor_id,
                                   std::uint16_t product_id) {
  char buf[32] = {};
  std::snprintf(buf, sizeof(buf), "usb:%04x:%04x", vendor_id, product_id);
  return std::string(buf);
}

std::string format_port_path(libusb_device *device, std::uint8_t bus) {
  if (device == nullptr) {
    return "";
  }
  std::array<std::uint8_t, 8> ports{};
  const int count = libusb_get_port_numbers(
      device, ports.data(), static_cast<int>(ports.size()));
  if (count <= 0) {
    return "";
  }
  std::ostringstream out;
  out << static_cast<unsigned>(bus) << ":";
  for (int index = 0; index < count; ++index) {
    if (index > 0) {
      out << ".";
    }
    out << static_cast<unsigned>(ports[static_cast<std::size_t>(index)]);
  }
  return out.str();
}

}  // namespace

std::string format_device_instance_key(std::uint8_t bus, std::uint8_t address,
                                       std::uint16_t vendor_id,
                                       std::uint16_t product_id) {
  char buf[48] = {};
  std::snprintf(buf, sizeof(buf), "addr:%u:%u:%04x:%04x",
                static_cast<unsigned>(bus), static_cast<unsigned>(address),
                vendor_id, product_id);
  return std::string(buf);
}

void resolve_device_identity(DMBridge *bridge, UsbDeviceIdentity &identity) {
  if (!identity.in_accessory_mode) {
    if (!identity.serial.empty()) {
      identity.id = "usb:" + identity.serial;
    } else if (!identity.port_path.empty()) {
      identity.id = "usb:port:" + identity.port_path;
    } else {
      identity.id =
          format_usb_fallback_id(identity.vendor_id, identity.product_id);
    }
    if (is_generic_device_name(identity.name)) {
      identity.name = !identity.manufacturer.empty()
                          ? (identity.manufacturer + " 设备")
                          : "HarmonyOS / Android 设备";
    }
    if (bridge != nullptr) {
      std::lock_guard lock(bridge->device_policy_mutex);
      if (!identity.serial.empty()) {
        bridge->hdc_identity_cache[identity.id] = identity;
      }
      if (!identity.port_path.empty()) {
        bridge->hdc_identity_by_port[identity.port_path] = identity;
      }
      bridge->last_hdc_identity = identity;
      bridge->has_last_hdc_identity = true;
      bridge->last_hdc_seen_at = std::chrono::steady_clock::now();
    }
    return;
  }

  if (bridge != nullptr) {
    std::lock_guard lock(bridge->device_policy_mutex);
    if (!identity.serial.empty()) {
      auto it = bridge->hdc_identity_cache.find("usb:" + identity.serial);
      if (it != bridge->hdc_identity_cache.end()) {
        identity.id = it->second.id;
        if (is_generic_device_name(identity.name)) {
          identity.name = it->second.name;
        }
        if (identity.manufacturer.empty()) {
          identity.manufacturer = it->second.manufacturer;
        }
        return;
      }
    }
    if (!identity.port_path.empty()) {
      auto it = bridge->hdc_identity_by_port.find(identity.port_path);
      if (it != bridge->hdc_identity_by_port.end()) {
        identity.id = it->second.id;
        if (identity.serial.empty()) {
          identity.serial = it->second.serial;
        }
        if (is_generic_device_name(identity.name)) {
          identity.name = it->second.name;
        }
        if (identity.manufacturer.empty()) {
          identity.manufacturer = it->second.manufacturer;
        }
        return;
      }
    }
    if (identity.serial.empty() && bridge->has_last_hdc_identity &&
        (std::chrono::steady_clock::now() - bridge->last_hdc_seen_at) <=
            std::chrono::seconds(20) &&
        (identity.port_path.empty() ||
         bridge->last_hdc_identity.port_path == identity.port_path)) {
      identity.id = bridge->last_hdc_identity.id;
      identity.serial = bridge->last_hdc_identity.serial;
      if (is_generic_device_name(identity.name)) {
        identity.name = bridge->last_hdc_identity.name;
      }
      if (identity.manufacturer.empty()) {
        identity.manufacturer = bridge->last_hdc_identity.manufacturer;
      }
      return;
    }
  }

  if (!identity.serial.empty()) {
    identity.id = "usb:" + identity.serial;
  } else if (!identity.port_path.empty()) {
    identity.id = "usb:port:" + identity.port_path;
  } else {
    identity.id =
        format_usb_fallback_id(identity.vendor_id, identity.product_id);
  }
  if (is_generic_device_name(identity.name)) {
    identity.name = !identity.manufacturer.empty()
                        ? (identity.manufacturer + " 设备")
                        : "DeskMate 设备";
  }
}

void inspect_usb_device(DMBridge *bridge, libusb_device *device,
                        const libusb_device_descriptor &desc,
                        libusb_device_handle *existing_handle, bool try_open,
                        UsbDeviceIdentity &identity) {
  identity = {};
  identity.vendor_id = desc.idVendor;
  identity.product_id = desc.idProduct;
  identity.bus = libusb_get_bus_number(device);
  identity.address = libusb_get_device_address(device);
  identity.port_path = format_port_path(device, identity.bus);
  identity.in_accessory_mode = is_accessory_device(device, desc);

  if (bridge != nullptr) {
    const auto current_links = snapshot_links(bridge);
    for (const auto &link : current_links) {
      std::lock_guard snap_lock(link->snapshot_mutex);
      if (link->active_device_valid && link->active_bus == identity.bus &&
          link->active_address == identity.address) {
        identity = link->active_device;
        return;
      }
    }
  }

  libusb_device_handle *opened = nullptr;
  libusb_device_handle *handle = existing_handle;
  if (handle == nullptr && try_open) {
    if (libusb_open(device, &opened) == LIBUSB_SUCCESS && opened != nullptr) {
      handle = opened;
    }
  }
  if (handle != nullptr) {
    identity.manufacturer = read_usb_string(handle, desc.iManufacturer);
    identity.name = read_usb_string(handle, desc.iProduct);
    identity.serial = read_usb_string(handle, desc.iSerialNumber);
  }
  if (opened != nullptr) {
    libusb_close(opened);
  }
  resolve_device_identity(bridge, identity);
}

bool is_device_blocked(DMBridge *bridge, const std::string &device_id) {
  if (bridge == nullptr || device_id.empty()) {
    return false;
  }
  std::lock_guard lock(bridge->device_policy_mutex);
  return bridge->blocked_device_ids.count(device_id) > 0;
}

bool is_device_manually_disconnected(DMBridge *bridge,
                                     const std::string &device_id) {
  if (bridge == nullptr || device_id.empty()) {
    return false;
  }
  std::lock_guard lock(bridge->device_policy_mutex);
  return bridge->manually_disconnected_ids.count(device_id) > 0;
}

void merge_expected_identity(UsbDeviceIdentity &target,
                             const UsbDeviceIdentity &expected) {
  if (expected.id.empty()) {
    return;
  }
  if (target.serial.empty() && !expected.serial.empty()) {
    target.id = expected.id;
    target.serial = expected.serial;
  } else if (target.id.rfind("usb:18d1:", 0) == 0 &&
             expected.id.rfind("usb:port:", 0) == 0) {
    target.id = expected.id;
  }
  if (target.port_path.empty() && !expected.port_path.empty()) {
    target.port_path = expected.port_path;
  }
  if (is_generic_device_name(target.name) && !expected.name.empty()) {
    target.name = expected.name;
  }
  if (target.manufacturer.empty() && !expected.manufacturer.empty()) {
    target.manufacturer = expected.manufacturer;
  }
}

std::string fnv1a_64_hex(std::string_view input) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (const char ch : input) {
    hash ^= static_cast<std::uint64_t>(static_cast<unsigned char>(ch));
    hash *= 1099511628211ULL;
  }
  constexpr char kHexDigits[] = "0123456789abcdef";
  std::string out;
  out.reserve(16);
  for (int shift = 60; shift >= 0; shift -= 4) {
    out.push_back(kHexDigits[(hash >> static_cast<unsigned>(shift)) & 0x0FULL]);
  }
  return out;
}

std::string local_macos_hostname() {
#ifdef __APPLE__
  char buf[256] = {};
  if (::gethostname(buf, sizeof(buf) - 1) == 0) {
    std::string host = trim_ascii(buf);
    constexpr std::string_view kLocalSuffix = ".local";
    if (host.size() > kLocalSuffix.size() &&
        host.compare(host.size() - kLocalSuffix.size(), kLocalSuffix.size(),
                     kLocalSuffix) == 0) {
      host.resize(host.size() - kLocalSuffix.size());
    }
    return trim_ascii(std::move(host));
  }
#endif
  return "";
}

std::string local_macos_machine_id() {
#ifdef __APPLE__
  uuid_t uuid{};
  const struct timespec timeout = {1, 0};
  if (::gethostuuid(uuid, &timeout) == 0) {
    constexpr char kHexDigits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(32);
    for (int i = 0; i < 16; ++i) {
      const unsigned char b = static_cast<unsigned char>(uuid[i]);
      hex.push_back(kHexDigits[(b >> 4U) & 0x0FU]);
      hex.push_back(kHexDigits[b & 0x0FU]);
    }
    return hex;
  }
#endif
  return local_macos_hostname();
}

const std::string &local_macos_aoa_serial() {
  static const std::string cached = []() -> std::string {
    const std::string machine_id = local_macos_machine_id();
    if (machine_id.empty()) {
      return "";
    }
    return "dm:v1:macos:" + fnv1a_64_hex("macos:" + machine_id);
  }();
  return cached;
}

std::string local_macos_aoa_description(DMBridge *bridge) {
  std::string raw_name;
  if (bridge != nullptr) {
    std::lock_guard lock(bridge->host_identity_mutex);
    raw_name = bridge->host_display_name;
  }
  raw_name = trim_ascii(std::move(raw_name));
  if (raw_name.empty()) {
    raw_name = local_macos_hostname();
  }
  if (raw_name.empty()) {
    return "Wired extended display for HarmonyOS devices";
  }
  constexpr std::string_view kPrefix = "DeskMate · ";
  constexpr std::size_t kMaxDescriptionBytes = 96;
  const std::size_t max_name_bytes = kMaxDescriptionBytes - kPrefix.size();
  if (raw_name.size() > max_name_bytes) {
    std::size_t cut = max_name_bytes;
    while (cut > 0 &&
           (static_cast<unsigned char>(raw_name[cut]) & 0xC0U) == 0x80U) {
      --cut;
    }
    raw_name.resize(cut);
    raw_name = trim_ascii(std::move(raw_name));
  }
  if (raw_name.empty()) {
    return "Wired extended display for HarmonyOS devices";
  }
  return std::string(kPrefix) + raw_name;
}

bool trigger_aoa_switch(DMBridge *bridge, libusb_device *candidate_device,
                        const UsbDeviceIdentity &identity, std::string &error,
                        bool &unsupported_out, bool &open_failed_out,
                        bool &busy_out) {
  unsupported_out = false;
  open_failed_out = false;
  busy_out = false;
  libusb_device_handle *handle = nullptr;
  const int open_rc = libusb_open(candidate_device, &handle);
  if (open_rc != LIBUSB_SUCCESS || handle == nullptr) {
    open_failed_out = true;
    busy_out = (open_rc == LIBUSB_ERROR_BUSY);
    error = "libusb_open failed: " + libusb_text(open_rc);
    return false;
  }

  std::uint8_t protocol_bytes[2] = {0, 0};
  const int protocol_rc = libusb_control_transfer(
      handle,
      LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE | LIBUSB_ENDPOINT_IN,
      51, 0, 0, protocol_bytes, sizeof(protocol_bytes), kControlTimeoutMs);
  if (protocol_rc < 0) {
    busy_out = (protocol_rc == LIBUSB_ERROR_BUSY);
    unsupported_out = !busy_out &&
                      (protocol_rc == LIBUSB_ERROR_PIPE ||
                       protocol_rc == LIBUSB_ERROR_NOT_SUPPORTED);
    error = "AOA GET_PROTOCOL failed: " + libusb_text(protocol_rc) +
            " (device may not implement AOA)";
    libusb_close(handle);
    return false;
  }
  const std::uint16_t protocol = static_cast<std::uint16_t>(protocol_bytes[0]) |
                                 static_cast<std::uint16_t>(protocol_bytes[1])
                                     << 8;
  if (protocol < 1) {
    unsupported_out = true;
    error = "AOA GET_PROTOCOL returned version 0";
    libusb_close(handle);
    return false;
  }

  const std::string description = local_macos_aoa_description(bridge);
  const char *strings[4] = {"DeskMate", "DeskMate Extended Display",
                            description.c_str(), "1.0"};
  for (std::uint16_t index = 0; index < 4; ++index) {
    if (!send_aoa_string(handle, index, strings[index], error)) {
      libusb_close(handle);
      return false;
    }
  }
  std::string optional_err;
  if (!send_aoa_string(handle, 4, "https://github.com/SupremacySakura/desk-mate",
                       optional_err) &&
      bridge != nullptr) {
    bridge->log("[discovery] optional AOA URI string failed: " + optional_err);
  }
  const std::string &serial = local_macos_aoa_serial();
  if (!serial.empty()) {
    optional_err.clear();
    if (!send_aoa_string(handle, 5, serial, optional_err) &&
        bridge != nullptr) {
      bridge->log("[discovery] optional AOA serial string failed: " +
                  optional_err);
    }
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  std::uint8_t no_data = 0;
  const int start_rc = libusb_control_transfer(
      handle,
      LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE |
          LIBUSB_ENDPOINT_OUT,
      53, 0, 0, &no_data, 0, kControlTimeoutMs);
  libusb_close(handle);
  // Devices may immediately reset/drop off the bus on AOA START before
  // completing the control status stage, returning NO_DEVICE, IO, or PIPE on
  // success.
  if (start_rc < 0 && start_rc != LIBUSB_ERROR_NO_DEVICE &&
      start_rc != LIBUSB_ERROR_IO && start_rc != LIBUSB_ERROR_PIPE) {
    error = "AOA START failed: " + libusb_text(start_rc);
    return false;
  }

  if (bridge != nullptr) {
    char vid_pid[24] = {};
    std::snprintf(vid_pid, sizeof(vid_pid), "%04x:%04x", identity.vendor_id,
                  identity.product_id);
    bridge->log("[discovery] sent AOA START to " + identity.name + " (" +
                vid_pid + ", port=" + identity.port_path + ")");
    if (!identity.port_path.empty()) {
      std::lock_guard lock(bridge->device_policy_mutex);
      bridge->expected_identity_by_port[identity.port_path] = {
          identity, std::chrono::steady_clock::now() + kExpectedIdentityTtl};
    }
  }
  return true;
}

void reap_finished_links(DMBridge *bridge) {
  std::vector<std::shared_ptr<DeviceLink>> finished;
  {
    std::lock_guard lock(bridge->links_mutex);
    if (bridge->finished_links.empty()) {
      return;
    }
    finished.swap(bridge->finished_links);
  }
  for (const auto &link : finished) {
    if (link->worker.joinable() &&
        link->worker.get_id() != std::this_thread::get_id()) {
      link->worker.join();
    }
  }
}

void attach_accessory_link(DMBridge *bridge, libusb_device *device,
                           const libusb_device_descriptor &desc,
                           UsbDeviceIdentity identity, bool *busy_out) {
  if (busy_out != nullptr) {
    *busy_out = false;
  }
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    if (!identity.port_path.empty()) {
      auto it = bridge->expected_identity_by_port.find(identity.port_path);
      if (it != bridge->expected_identity_by_port.end()) {
        if (std::chrono::steady_clock::now() <= it->second.expires_at) {
          merge_expected_identity(identity, it->second.identity);
        } else {
          bridge->expected_identity_by_port.erase(it);
        }
      }
    }
  }

  if (is_device_blocked(bridge, identity.id) ||
      is_device_manually_disconnected(bridge, identity.id)) {
    return;
  }

  {
    const auto active = snapshot_links(bridge);
    for (const auto &existing : active) {
      std::lock_guard snap_lock(existing->snapshot_mutex);
      if (existing->active_device_valid &&
          ((existing->active_bus == identity.bus &&
            existing->active_address == identity.address) ||
           (!identity.id.empty() && existing->active_device.id == identity.id &&
            identity.id.rfind("usb:18d1:", 0) != 0))) {
        return;
      }
    }
  }

  libusb_device_handle *handle = nullptr;
  const int open_rc = libusb_open(device, &handle);
  if (open_rc != LIBUSB_SUCCESS || handle == nullptr) {
    if (open_rc == LIBUSB_ERROR_BUSY) {
      if (busy_out != nullptr) {
        *busy_out = true;
      }
      std::lock_guard snap_lock(bridge->snapshot_mutex);
      bridge->port_busy_error = true;
    }
    bridge->set_discovery_error("cannot open accessory: " +
                                libusb_text(open_rc));
    return;
  }

  BulkEndpoints endpoints;
  std::string error;
  if (!find_bulk_endpoints(device, endpoints, error)) {
    libusb_close(handle);
    bridge->set_discovery_error(error);
    return;
  }

  UsbDeviceIdentity refreshed;
  inspect_usb_device(bridge, device, desc, handle, false, refreshed);
  merge_expected_identity(refreshed, identity);
  identity = std::move(refreshed);

  if (is_device_blocked(bridge, identity.id) ||
      is_device_manually_disconnected(bridge, identity.id)) {
    libusb_close(handle);
    return;
  }

  const int claim_rc =
      libusb_claim_interface(handle, endpoints.interface_number);
  if (claim_rc != LIBUSB_SUCCESS) {
    libusb_close(handle);
    // On macOS IOKit, exclusive interface ownership can surface as either
    // LIBUSB_ERROR_BUSY or LIBUSB_ERROR_ACCESS (kIOReturnExclusiveAccess).
    if (claim_rc == LIBUSB_ERROR_BUSY || claim_rc == LIBUSB_ERROR_ACCESS) {
      if (busy_out != nullptr) {
        *busy_out = true;
      }
      std::lock_guard snap_lock(bridge->snapshot_mutex);
      bridge->port_busy_error = true;
    }
    bridge->set_discovery_error("libusb_claim_interface failed: " +
                                libusb_text(claim_rc));
    return;
  }

  auto link = std::make_shared<DeviceLink>();
  link->bridge = bridge;
  {
    std::lock_guard lock(bridge->links_mutex);
    link->link_id = bridge->next_link_id++;
  }
  link->handle = handle;
  link->interface_number = endpoints.interface_number;
  link->endpoint_in = endpoints.endpoint_in;
  link->endpoint_out = endpoints.endpoint_out;
  link->interface_claimed = true;
  link->boundary = std::make_unique<HostBoundaryImpl>(link.get());

  {
    std::lock_guard snap_lock(link->snapshot_mutex);
    link->active_device = identity;
    link->active_device_valid = true;
    link->active_bus = identity.bus;
    link->active_address = identity.address;
    link->cached_state = "starting";
  }

  recreate_link_io(link);

  {
    std::ostringstream line;
    line << "[link " << link->link_id << "] claimed interface "
         << endpoints.interface_number << " in=0x" << std::hex
         << static_cast<int>(endpoints.endpoint_in) << " out=0x"
         << static_cast<int>(endpoints.endpoint_out) << std::dec
         << " device=" << identity.name << " (" << identity.id << ")";
    link->log(line.str());
  }
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    bridge->passively_disconnected_reasons.erase(identity.id);
    const std::string instance_key = format_device_instance_key(
        identity.bus, identity.address, identity.vendor_id, identity.product_id);
    bridge->aoa_protocol_failure_counts.erase(instance_key);
    bridge->aoa_unsupported_until.erase(instance_key);
  }
  {
    std::lock_guard snap_lock(bridge->snapshot_mutex);
    bridge->port_busy_error = false;
    bridge->consecutive_aoa_protocol_failures = 0;
    bridge->suspected_non_aoa_label.clear();
    bridge->waiting_since = {};
  }
  bridge->clear_discovery_error();
  link->clock = std::make_unique<deskmate::protocol::SteadyClock>();
  start_session(link);

  register_and_attach_usb_link(bridge, link);
  link->worker = std::thread(link_worker, link);
}

void discovery_main(DMBridge *bridge) {
#ifdef __APPLE__
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0);
#endif
  if (bridge->context == nullptr) {
    bridge->set_discovery_error("libusb_init failed");
    return;
  }
  std::unordered_set<std::string> logged_usb_tether_instances;

  while (!bridge->stop_requested.load()) {
    reap_finished_links(bridge);

    if (bridge->system_sleeping.load()) {
      bool timed_out = false;
      {
        std::lock_guard policy_lock(bridge->device_policy_mutex);
        if (bridge->sleep_started_at !=
                std::chrono::steady_clock::time_point{} &&
            std::chrono::steady_clock::now() - bridge->sleep_started_at >
                std::chrono::seconds(20)) {
          timed_out = true;
          bridge->sleep_started_at = {};
        }
      }
      if (timed_out) {
        bridge->system_sleeping.store(false);
        bridge->log(
            "[discovery] system sleep guard timed out after 20s; resuming scan");
      } else {
        {
          std::lock_guard snap_lock(bridge->snapshot_mutex);
          bridge->waiting_since = {};
        }
        std::unique_lock lock(bridge->discovery_mutex);
        bridge->discovery_cv.wait_for(
            lock, std::chrono::milliseconds(250), [bridge] {
              return bridge->stop_requested.load() ||
                     bridge->discovery_wakeup ||
                     !bridge->system_sleeping.load();
            });
        bridge->discovery_wakeup = false;
        continue;
      }
    }

    if (bridge->wake_recovery_pending.exchange(false)) {
      if (bridge->context != nullptr) {
        const auto active_for_wake = snapshot_links(bridge);
        for (const auto &link : active_for_wake) {
          if (link == nullptr || link->is_lan_link) {
            continue;
          }
          std::uint8_t bus = 0;
          std::uint8_t addr = 0;
          bool valid = false;
          {
            std::lock_guard snap_lock(link->snapshot_mutex);
            valid = link->active_device_valid;
            bus = link->active_bus;
            addr = link->active_address;
          }
          if (valid && !is_accessory_present_at(bridge->context, bus, addr)) {
            link->log("[link " + std::to_string(link->link_id) +
                      "] retiring absent USB handle after system wake");
            link->stop_requested.store(true);
            {
              std::lock_guard vlock(link->video_mutex);
              link->rx_wakeup = true;
            }
            link->notify_wake(true);
          }
        }
      }
      reap_finished_links(bridge);
    }

    if (bridge->discovery_reload_requested.load()) {
      bool safe_to_reload = false;
      {
        std::lock_guard lock(bridge->links_mutex);
        safe_to_reload =
            bridge->links.empty() && bridge->standby_links.empty();
      }
      if (safe_to_reload && bridge->discovery_reload_requested.exchange(false)) {
        if (bridge->context != nullptr) {
          libusb_exit(bridge->context);
          bridge->context = nullptr;
        }
        if (libusb_init(&bridge->context) != LIBUSB_SUCCESS) {
          bridge->context = nullptr;
          bridge->set_discovery_error("libusb_init failed after wake");
        } else {
          bridge->log("[discovery] reloaded libusb context after system wake");
        }
      }
    }
    if (bridge->context == nullptr) {
      std::unique_lock lock(bridge->discovery_mutex);
      bridge->discovery_cv.wait_for(lock, std::chrono::milliseconds(400),
                                    [bridge] {
                                      return bridge->stop_requested.load() ||
                                             bridge->discovery_wakeup;
                                    });
      bridge->discovery_wakeup = false;
      continue;
    }

    libusb_device **devices = nullptr;
    const ssize_t count = libusb_get_device_list(bridge->context, &devices);
    if (count < 0) {
      std::unique_lock lock(bridge->discovery_mutex);
      bridge->discovery_cv.wait_for(lock, std::chrono::milliseconds(400),
                                    [bridge] {
                                      return bridge->stop_requested.load() ||
                                             bridge->discovery_wakeup;
                                    });
      bridge->discovery_wakeup = false;
      continue;
    }

    const auto current_links = snapshot_links(bridge);
    std::vector<std::shared_ptr<DeviceLink>> current_standby;
    {
      std::lock_guard lock(bridge->links_mutex);
      current_standby = bridge->standby_links;
    }
    std::unordered_set<std::uint16_t> owned_bus_addr;
    std::unordered_set<std::string> connected_ids;
    for (const auto &link : current_links) {
      std::lock_guard snap_lock(link->snapshot_mutex);
      if (link->active_device_valid) {
        owned_bus_addr.insert(
            static_cast<std::uint16_t>((link->active_bus << 8) |
                                       link->active_address));
        if (!link->active_device.id.empty() &&
            link->active_device.id.rfind("usb:18d1:", 0) != 0) {
          connected_ids.insert(link->active_device.id);
        }
      }
    }

    std::vector<std::string> blocked_names;
    std::vector<PendingConnectDevice> pending_devices;
    std::vector<std::string> manual_ids;
    std::vector<std::string> manual_names;
    std::vector<std::string> passive_ids;
    std::vector<std::string> passive_names;
    std::string passive_error;
    std::unordered_set<std::string> seen_ids = connected_ids;
    const auto scan_now = std::chrono::steady_clock::now();
    const bool auto_connect_enabled = bridge->auto_connect_on_plug.load();
    for (const auto &link : current_standby) {
      std::lock_guard snap_lock(link->snapshot_mutex);
      if (link->active_device_valid) {
        owned_bus_addr.insert(
            static_cast<std::uint16_t>((link->active_bus << 8) |
                                       link->active_address));
        const std::string &id = link->active_device.id;
        if (!id.empty()) {
          seen_ids.insert(id);
          if (is_device_manually_disconnected(bridge, id)) {
            manual_ids.push_back(id);
            std::string label = link->active_device.name;
            {
              std::lock_guard policy_lock(bridge->device_policy_mutex);
              auto it = bridge->manually_disconnected_names.find(id);
              if (it != bridge->manually_disconnected_names.end() &&
                  !it->second.empty()) {
                label = it->second;
              }
            }
            manual_names.push_back(label.empty() ? id : label);
          }
        }
      }
    }
    struct Candidate {
      libusb_device *device = nullptr;
      libusb_device_descriptor desc{};
      UsbDeviceIdentity identity;
      bool accessory = false;
    };
    std::vector<Candidate> candidates;
    bool saw_mobile_or_accessory = !current_links.empty() || !current_standby.empty();
    bool saw_usb_tether_device = false;
    bool saw_usb_tether_rndis = false;
    std::unordered_set<std::string> seen_instance_keys;
    std::unordered_set<std::string> current_usb_tether_instances;

    for (ssize_t index = 0; index < count; ++index) {
      libusb_device *dev = devices[index];
      libusb_device_descriptor desc{};
      if (libusb_get_device_descriptor(dev, &desc) != LIBUSB_SUCCESS) {
        continue;
      }
      const auto ifaces = read_interface_infos(dev);
      const bool usb_net = has_usb_network_interface_info(ifaces);
      if (usb_net &&
          (is_accessory(desc.idVendor, desc.idProduct) ||
           is_hdc_device(desc.idVendor, desc.idProduct) ||
           has_adb_or_hdc_interface_info(ifaces) ||
           is_known_mobile_vendor(desc.idVendor))) {
        saw_usb_tether_device = true;
        const bool is_rndis = has_rndis_interface_info(ifaces);
        saw_usb_tether_rndis = saw_usb_tether_rndis || is_rndis;
        const std::uint8_t bus = libusb_get_bus_number(dev);
        const std::uint8_t addr = libusb_get_device_address(dev);
        const std::string instance_key = format_device_instance_key(
            bus, addr, desc.idVendor, desc.idProduct);
        current_usb_tether_instances.insert(instance_key);
        if (logged_usb_tether_instances.insert(instance_key).second) {
          bridge->log(
              "[discovery] skipping AOA for USB-tethered device " +
              instance_key + (is_rndis ? " (RNDIS)" : ""));
        }
        continue;
      }
      const bool accessory =
          is_accessory_info(desc.idVendor, desc.idProduct, ifaces);
      const bool switch_candidate =
          !accessory && is_aoa_switch_candidate_info(
                            desc.idVendor, desc.idProduct, desc.bDeviceClass,
                            ifaces);
      if (!accessory && !switch_candidate) {
        continue;
      }
      saw_mobile_or_accessory = true;
      const std::uint8_t bus = libusb_get_bus_number(dev);
      const std::uint8_t addr = libusb_get_device_address(dev);
      const std::uint16_t key = static_cast<std::uint16_t>((bus << 8) | addr);
      if (owned_bus_addr.count(key) > 0) {
        continue;
      }

      const bool has_manual_disconnects = [bridge]() {
        std::lock_guard policy_lock(bridge->device_policy_mutex);
        return !bridge->manually_disconnected_ids.empty();
      }();
      UsbDeviceIdentity identity;
      inspect_usb_device(bridge, dev, desc, nullptr, !has_manual_disconnects,
                         identity);
      if (!identity.id.empty()) {
        seen_ids.insert(identity.id);
      }
      if (is_device_blocked(bridge, identity.id)) {
        blocked_names.push_back(identity.name.empty() ? identity.id
                                                      : identity.name);
        continue;
      }
      if (is_device_manually_disconnected(bridge, identity.id)) {
        manual_ids.push_back(identity.id);
        std::string label = identity.name;
        {
          std::lock_guard policy_lock(bridge->device_policy_mutex);
          auto it = bridge->manually_disconnected_names.find(identity.id);
          if (it != bridge->manually_disconnected_names.end() &&
              !it->second.empty()) {
            label = it->second;
          }
        }
        manual_names.push_back(label.empty() ? identity.id : label);
        continue;
      }
      if (!identity.id.empty() && connected_ids.count(identity.id) > 0) {
        continue;
      }
      bool hold_pending = false;
      {
        std::lock_guard policy_lock(bridge->device_policy_mutex);
        for (auto it = bridge->manual_connect_allow_until.begin();
             it != bridge->manual_connect_allow_until.end();) {
          if (scan_now >= it->second) {
            it = bridge->manual_connect_allow_until.erase(it);
          } else {
            ++it;
          }
        }
        const bool device_manual_only =
            !identity.id.empty() &&
            bridge->manual_connect_device_ids.count(identity.id) > 0;
        auto has_grant_key = [&](const std::string &key) {
          if (key.empty()) {
            return false;
          }
          auto git = bridge->manual_connect_allow_until.find(key);
          return git != bridge->manual_connect_allow_until.end() &&
                 scan_now < git->second;
        };
        const bool has_active_grant =
            has_grant_key("*") || has_grant_key(identity.id) ||
            (!identity.port_path.empty() &&
             has_grant_key("port:" + identity.port_path));
        hold_pending = should_hold_device_pending(
            auto_connect_enabled, device_manual_only, has_active_grant);
        if (!hold_pending && has_active_grant && !identity.port_path.empty()) {
          bridge->manual_connect_allow_until["port:" + identity.port_path] =
              scan_now + kExpectedIdentityTtl;
        }
      }
      if (hold_pending) {
        PendingConnectDevice pending;
        pending.id = identity.id;
        pending.name = identity.name.empty() ? identity.id : identity.name;
        pending.manufacturer = identity.manufacturer;
        pending.serial = identity.serial;
        pending.port_path = identity.port_path;
        pending.in_accessory_mode = accessory;
        pending_devices.push_back(std::move(pending));
        continue;
      }
      {
        std::lock_guard policy_lock(bridge->device_policy_mutex);
        auto pit = bridge->passively_disconnected_reasons.find(identity.id);
        if (pit != bridge->passively_disconnected_reasons.end()) {
          passive_ids.push_back(identity.id);
          passive_names.push_back(identity.name.empty() ? identity.id
                                                        : identity.name);
          if (passive_error.empty()) {
            passive_error = pit->second;
          }
        }
      }
      libusb_ref_device(dev);
      candidates.push_back({dev, desc, std::move(identity), accessory});
    }
    libusb_free_device_list(devices, 1);

    for (auto it = logged_usb_tether_instances.begin();
         it != logged_usb_tether_instances.end();) {
      if (current_usb_tether_instances.count(*it) == 0) {
        it = logged_usb_tether_instances.erase(it);
      } else {
        ++it;
      }
    }

    {
      std::lock_guard policy_lock(bridge->device_policy_mutex);
      for (auto it = bridge->manually_disconnected_ids.begin();
           it != bridge->manually_disconnected_ids.end();) {
        if (seen_ids.count(*it) == 0) {
          bridge->manually_disconnected_names.erase(*it);
          it = bridge->manually_disconnected_ids.erase(it);
        } else {
          ++it;
        }
      }
      for (auto it = bridge->passively_disconnected_reasons.begin();
           it != bridge->passively_disconnected_reasons.end();) {
        if (seen_ids.count(it->first) == 0) {
          it = bridge->passively_disconnected_reasons.erase(it);
        } else {
          ++it;
        }
      }
    }

    const auto now = std::chrono::steady_clock::now();
    bool port_busy_observed = false;
    bool had_probe_failure = false;
    for (const auto &candidate : candidates) {
      if (bridge->stop_requested.load() || bridge->system_sleeping.load()) {
        break;
      }
      if (candidate.accessory) {
        bool accessory_busy = false;
        attach_accessory_link(bridge, candidate.device, candidate.desc,
                              candidate.identity, &accessory_busy);
        if (accessory_busy) {
          port_busy_observed = true;
          had_probe_failure = true;
        }
      } else {
        const std::string cooldown_key =
            !candidate.identity.port_path.empty()
                ? ("port:" + candidate.identity.port_path)
                : candidate.identity.id;
        const std::string instance_key = format_device_instance_key(
            candidate.identity.bus, candidate.identity.address,
            candidate.desc.idVendor, candidate.desc.idProduct);
        seen_instance_keys.insert(instance_key);
        bool in_cooldown = false;
        {
          std::lock_guard lock(bridge->device_policy_mutex);
          auto it = bridge->aoa_switch_cooldown.find(cooldown_key);
          if (it != bridge->aoa_switch_cooldown.end() && now < it->second) {
            in_cooldown = true;
          }
          auto unsup = bridge->aoa_unsupported_until.find(instance_key);
          if (unsup != bridge->aoa_unsupported_until.end() &&
              now < unsup->second) {
            in_cooldown = true;
          }
        }
        if (!in_cooldown) {
          std::string error;
          bool unsupported = false;
          bool open_failed = false;
          bool busy = false;
          if (trigger_aoa_switch(bridge, candidate.device, candidate.identity,
                                 error, unsupported, open_failed, busy)) {
            std::lock_guard lock(bridge->device_policy_mutex);
            bridge->aoa_switch_cooldown[cooldown_key] = now + kAoaSwitchCooldown;
            bridge->aoa_unsupported_until.erase(instance_key);
            bridge->aoa_protocol_failure_counts.erase(instance_key);
            bridge->clear_discovery_error();
          } else {
            had_probe_failure = true;
            if (busy) {
              port_busy_observed = true;
            }
            const bool is_hdc = is_hdc_device(candidate.desc.idVendor,
                                              candidate.desc.idProduct);
            if (busy || is_hdc || (!unsupported && !open_failed)) {
              if (!error.empty()) {
                bridge->set_discovery_error(error);
              }
              std::lock_guard lock(bridge->device_policy_mutex);
              bridge->aoa_switch_cooldown[cooldown_key] =
                  now + std::chrono::seconds(2);
            } else if (unsupported) {
              std::uint32_t failures = 0;
              {
                std::lock_guard lock(bridge->device_policy_mutex);
                failures = ++bridge->aoa_protocol_failure_counts[instance_key];
                const auto backoff = (failures < 2)
                                         ? std::chrono::milliseconds(1500)
                                         : std::chrono::seconds(30);
                bridge->aoa_unsupported_until[instance_key] = now + backoff;
              }
              bridge->log("[discovery] AOA GET_PROTOCOL unsupported for " +
                          candidate.identity.name + " (" + instance_key +
                          ", attempt " + std::to_string(failures) +
                          "): " + error);
            } else {
              bridge->log("[discovery] cannot probe candidate " +
                          candidate.identity.name + " (" + instance_key +
                          "): " + error);
              std::lock_guard lock(bridge->device_policy_mutex);
              bridge->aoa_unsupported_until[instance_key] =
                  now + std::chrono::seconds(10);
            }
          }
        }
      }
    }

    // Aggregate consecutive GET_PROTOCOL failure attribution across attached
    // candidates and prune detached instances.
    std::uint32_t max_aoa_failures = 0;
    std::string suspected_label;
    {
      std::lock_guard lock(bridge->device_policy_mutex);
      for (auto it = bridge->aoa_protocol_failure_counts.begin();
           it != bridge->aoa_protocol_failure_counts.end();) {
        if (seen_instance_keys.count(it->first) == 0) {
          bridge->aoa_unsupported_until.erase(it->first);
          it = bridge->aoa_protocol_failure_counts.erase(it);
        } else {
          ++it;
        }
      }
      for (const auto &candidate : candidates) {
        if (candidate.accessory) {
          continue;
        }
        const std::string instance_key = format_device_instance_key(
            candidate.identity.bus, candidate.identity.address,
            candidate.desc.idVendor, candidate.desc.idProduct);
        auto it = bridge->aoa_protocol_failure_counts.find(instance_key);
        if (it != bridge->aoa_protocol_failure_counts.end() &&
            it->second > max_aoa_failures) {
          max_aoa_failures = it->second;
          char vid_pid[16] = {};
          std::snprintf(vid_pid, sizeof(vid_pid), "%04x:%04x",
                        candidate.desc.idVendor, candidate.desc.idProduct);
          const std::string base = candidate.identity.name.empty()
                                       ? "USB 移动设备"
                                       : candidate.identity.name;
          suspected_label = base + " (" + vid_pid + ")";
        }
      }
    }

    // Throttled conflict process scan (~2s, or immediately on BUSY/probe error).
    if (had_probe_failure || port_busy_observed || saw_mobile_or_accessory ||
        bridge->last_conflict_scan_at ==
            std::chrono::steady_clock::time_point{} ||
        now - bridge->last_conflict_scan_at >= std::chrono::seconds(2)) {
      bridge->last_conflict_scan_at = now;
      auto conflicts = detect_occupying_processes();
      std::lock_guard snap_lock(bridge->snapshot_mutex);
      bridge->occupying_processes = std::move(conflicts);
    }

    {
      std::lock_guard snap_lock(bridge->snapshot_mutex);
      bridge->blocked_device_present = !blocked_names.empty();
      bridge->blocked_device_name =
          blocked_names.empty() ? "" : blocked_names.front();
      bridge->blocked_device_names = std::move(blocked_names);
      bridge->pending_connect_devices = std::move(pending_devices);
      bridge->manually_disconnected_device_ids = std::move(manual_ids);
      bridge->manually_disconnected_device_names = std::move(manual_names);
      bridge->passively_disconnected_device_ids = std::move(passive_ids);
      bridge->passively_disconnected_device_names = std::move(passive_names);
      bridge->last_passive_disconnect_error = std::move(passive_error);
      bridge->has_enumerated_mobile_or_accessory = saw_mobile_or_accessory;
      bridge->usb_tether_device_present = saw_usb_tether_device;
      bridge->usb_tether_rndis_present = saw_usb_tether_rndis;
      bridge->port_busy_error = port_busy_observed;
      bridge->consecutive_aoa_protocol_failures = max_aoa_failures;
      bridge->suspected_non_aoa_label = std::move(suspected_label);
      const bool should_reset_wait =
          !current_links.empty() || !current_standby.empty() ||
          saw_mobile_or_accessory || saw_usb_tether_device ||
          bridge->blocked_device_present ||
          !bridge->pending_connect_devices.empty() ||
          !bridge->manually_disconnected_device_ids.empty() ||
          bridge->system_sleeping.load();
      if (should_reset_wait) {
        bridge->waiting_since = {};
      } else if (bridge->waiting_since ==
                 std::chrono::steady_clock::time_point{}) {
        bridge->waiting_since = now;
      }
    }
    for (auto &candidate : candidates) {
      if (candidate.device != nullptr) {
        libusb_unref_device(candidate.device);
      }
    }

    std::unique_lock lock(bridge->discovery_mutex);
    bridge->discovery_cv.wait_for(lock, std::chrono::milliseconds(400),
                                  [bridge] {
                                    return bridge->stop_requested.load() ||
                                           bridge->discovery_wakeup;
                                  });
    bridge->discovery_wakeup = false;
  }

  reap_finished_links(bridge);
}

std::vector<std::string> detect_occupying_processes() {
  std::vector<std::string> found;
#ifdef __APPLE__
  int capacity = proc_listallpids(nullptr, 0);
  if (capacity <= 0) {
    return found;
  }
  capacity += 64;
  std::vector<pid_t> pids(static_cast<std::size_t>(capacity), 0);
  const int count = proc_listallpids(
      pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
  if (count <= 0) {
    return found;
  }
  const pid_t self_pid = getpid();
  bool has_adb = false;
  bool has_hdc = false;
  bool has_hisuite = false;
  bool has_aft = false;
  bool has_scrcpy = false;
  for (int i = 0; i < count && i < static_cast<int>(pids.size()); ++i) {
    const pid_t pid = pids[static_cast<std::size_t>(i)];
    if (pid <= 0 || pid == self_pid) {
      continue;
    }
    char name_buf[256] = {};
    if (proc_name(pid, name_buf, static_cast<std::uint32_t>(sizeof(name_buf))) <=
        0) {
      continue;
    }
    std::string lower(name_buf);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char ch) {
                     return static_cast<char>(std::tolower(ch));
                   });
    if (lower == "adb") {
      has_adb = true;
    } else if (lower == "hdc" || lower == "hdc_std") {
      has_hdc = true;
    } else if (lower.find("hisuite") != std::string::npos) {
      has_hisuite = true;
    } else if (lower.find("android file transfer") != std::string::npos) {
      has_aft = true;
    } else if (lower == "scrcpy") {
      has_scrcpy = true;
    }
  }
  if (has_adb) found.emplace_back("adb");
  if (has_hdc) found.emplace_back("hdc");
  if (has_hisuite) found.emplace_back("HiSuite");
  if (has_aft) found.emplace_back("Android File Transfer");
  if (has_scrcpy) found.emplace_back("scrcpy");
#endif
  return found;
}

}  // namespace deskmate::macos_bridge
