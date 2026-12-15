#include "libusb_aoa_internal.hpp"

#include "deskmate/platform/aoa.hpp"
#include "deskmate/windows/usb_onboarding.hpp"

#if DESKMATE_HAVE_LIBUSB

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <thread>

namespace deskmate::windows {
namespace {

constexpr unsigned kControlTimeoutMs = 3000;
constexpr auto kAoaSwitchCooldown = std::chrono::seconds(8);
constexpr auto kExpectedIdentityTtl = std::chrono::seconds(20);
constexpr auto kPnpSettleGrace = std::chrono::seconds(3);

constexpr std::uint8_t kAoaOutRequest =
    static_cast<std::uint8_t>(LIBUSB_REQUEST_TYPE_VENDOR) |
    static_cast<std::uint8_t>(LIBUSB_RECIPIENT_DEVICE) |
    static_cast<std::uint8_t>(LIBUSB_ENDPOINT_OUT);
constexpr std::uint8_t kAoaInRequest =
    static_cast<std::uint8_t>(LIBUSB_REQUEST_TYPE_VENDOR) |
    static_cast<std::uint8_t>(LIBUSB_RECIPIENT_DEVICE) |
    static_cast<std::uint8_t>(LIBUSB_ENDPOINT_IN);

UsbLinkSpeed map_libusb_speed(int raw_speed) noexcept {
  switch (raw_speed) {
    case LIBUSB_SPEED_LOW:
      return UsbLinkSpeed::Low;
    case LIBUSB_SPEED_FULL:
      return UsbLinkSpeed::Full;
    case LIBUSB_SPEED_HIGH:
      return UsbLinkSpeed::High;
    case LIBUSB_SPEED_SUPER:
      return UsbLinkSpeed::Super;
    case LIBUSB_SPEED_SUPER_PLUS:
      return UsbLinkSpeed::SuperPlus;
#ifdef LIBUSB_SPEED_SUPER_PLUS_X2
    case LIBUSB_SPEED_SUPER_PLUS_X2:
      return UsbLinkSpeed::SuperPlusX2;
#endif
    default:
      return UsbLinkSpeed::Unknown;
  }
}

std::string trim_ascii(std::string value) {
  std::string cleaned;
  cleaned.reserve(value.size());
  for (unsigned char ch : value) {
    if (ch >= 0x20 && ch != 0x7F) {
      cleaned.push_back(static_cast<char>(ch));
    }
  }
  const auto start = cleaned.find_first_not_of(" \t");
  if (start == std::string::npos) {
    return {};
  }
  const auto end = cleaned.find_last_not_of(" \t");
  return cleaned.substr(start, end - start + 1);
}

std::string read_string_descriptor(libusb_device_handle* handle,
                                   std::uint8_t index) {
  if (handle == nullptr || index == 0) {
    return {};
  }
  std::array<unsigned char, 256> buffer{};
  const int length = libusb_get_string_descriptor_ascii(
      handle, index, buffer.data(), static_cast<int>(buffer.size() - 1));
  if (length <= 0) {
    return {};
  }
  return trim_ascii(std::string(reinterpret_cast<char*>(buffer.data()),
                                static_cast<std::size_t>(length)));
}

std::string port_path_for(libusb_device* device, std::uint8_t bus) {
  if (device == nullptr) {
    return {};
  }
  std::array<std::uint8_t, 8> path{};
  const int count = libusb_get_port_numbers(device, path.data(),
                                            static_cast<int>(path.size()));
  if (count <= 0) {
    return {};
  }
  std::ostringstream out;
  out << static_cast<unsigned>(bus) << ':';
  for (int index = 0; index < count; ++index) {
    if (index > 0) {
      out << '.';
    }
    out << static_cast<unsigned>(path[static_cast<std::size_t>(index)]);
  }
  return out.str();
}

bool is_generic_name(const std::string& name) {
  const std::string t = trim_ascii(name);
  return t.empty() || t == "Android" || t == "Accessory" || t == "AOA" ||
         t == "DeskMate" || t == "DeskMate Extended Display" ||
         t == "DeskMate accessory" || t == "DeskMate device" ||
         t == "HarmonyOS 设备" || t == "DeskMate 设备";
}

bool is_known_mobile_vendor(std::uint16_t vid) noexcept {
  return deskmate::platform::is_known_mobile_vendor(vid);
}

bool has_adb_or_hdc_interface(libusb_device* device) {
  libusb_config_descriptor* config = nullptr;
  int rc = libusb_get_active_config_descriptor(device, &config);
  if (rc != LIBUSB_SUCCESS) {
    rc = libusb_get_config_descriptor(device, 0, &config);
  }
  if (rc != LIBUSB_SUCCESS || config == nullptr) {
    return false;
  }
  bool matched = false;
  for (std::uint8_t i = 0; i < config->bNumInterfaces && !matched; ++i) {
    const auto& iface = config->interface[i];
    for (int alt = 0; alt < iface.num_altsetting; ++alt) {
      const auto& d = iface.altsetting[alt];
      // ADB: FF/42/01, HDC: FF/50/01, Fastboot: FF/42/03
      if (d.bInterfaceClass == 0xFF &&
          ((d.bInterfaceSubClass == 0x42 &&
            (d.bInterfaceProtocol == 0x01 || d.bInterfaceProtocol == 0x03)) ||
           (d.bInterfaceSubClass == 0x50 && d.bInterfaceProtocol == 0x01))) {
        matched = true;
        break;
      }
    }
  }
  libusb_free_config_descriptor(config);
  return matched;
}

bool is_hid_or_hub_only(libusb_device* device,
                        const libusb_device_descriptor& desc) {
  if (desc.bDeviceClass == LIBUSB_CLASS_HUB) {
    return true;
  }
  libusb_config_descriptor* config = nullptr;
  int rc = libusb_get_active_config_descriptor(device, &config);
  if (rc != LIBUSB_SUCCESS) {
    rc = libusb_get_config_descriptor(device, 0, &config);
  }
  if (rc != LIBUSB_SUCCESS || config == nullptr) {
    return false;
  }
  bool any_non_hid = false;
  for (std::uint8_t i = 0; i < config->bNumInterfaces; ++i) {
    const auto& iface = config->interface[i];
    for (int alt = 0; alt < iface.num_altsetting; ++alt) {
      const auto cls = iface.altsetting[alt].bInterfaceClass;
      if (cls != LIBUSB_CLASS_HID && cls != LIBUSB_CLASS_HUB) {
        any_non_hid = true;
        break;
      }
    }
  }
  libusb_free_config_descriptor(config);
  return !any_non_hid;
}

bool has_aoa_bulk_interface(libusb_device* device) {
  libusb_config_descriptor* config = nullptr;
  int rc = libusb_get_active_config_descriptor(device, &config);
  if (rc != LIBUSB_SUCCESS) {
    rc = libusb_get_config_descriptor(device, 0, &config);
  }
  if (rc != LIBUSB_SUCCESS || config == nullptr) {
    return false;
  }
  bool matched = false;
  for (std::uint8_t i = 0; i < config->bNumInterfaces && !matched; ++i) {
    const auto& iface = config->interface[i];
    for (int alt = 0; alt < iface.num_altsetting; ++alt) {
      const auto& d = iface.altsetting[alt];
      if (d.bInterfaceClass != 0xFF || d.bInterfaceSubClass != 0xFF ||
          d.bInterfaceProtocol != 0x00) {
        continue;
      }
      bool has_in = false;
      bool has_out = false;
      for (std::uint8_t ep = 0; ep < d.bNumEndpoints; ++ep) {
        const auto& e = d.endpoint[ep];
        if ((e.bmAttributes & 0x03U) == 0x02U) {
          if ((e.bEndpointAddress & 0x80U) != 0) {
            has_in = true;
          } else {
            has_out = true;
          }
        }
      }
      if (has_in && has_out) {
        matched = true;
        break;
      }
    }
  }
  libusb_free_config_descriptor(config);
  return matched;
}

std::string describe_interfaces(libusb_device* device) {
  libusb_config_descriptor* config = nullptr;
  int rc = libusb_get_active_config_descriptor(device, &config);
  if (rc != LIBUSB_SUCCESS) {
    rc = libusb_get_config_descriptor(device, 0, &config);
  }
  if (rc != LIBUSB_SUCCESS || config == nullptr) {
    return {};
  }
  std::ostringstream out;
  bool first = true;
  for (std::uint8_t i = 0; i < config->bNumInterfaces; ++i) {
    const auto& iface = config->interface[i];
    if (iface.num_altsetting <= 0) {
      continue;
    }
    const auto& d = iface.altsetting[0];
    if (!first) {
      out << ',';
    }
    first = false;
    char buf[40]{};
    std::snprintf(buf, sizeof(buf), "if%u=%02x/%02x/%02x",
                  static_cast<unsigned>(d.bInterfaceNumber),
                  static_cast<unsigned>(d.bInterfaceClass),
                  static_cast<unsigned>(d.bInterfaceSubClass),
                  static_cast<unsigned>(d.bInterfaceProtocol));
    out << buf;
  }
  libusb_free_config_descriptor(config);
  return out.str();
}

bool select_aoa_bulk_endpoints(libusb_device_handle* handle,
                               deskmate::platform::EndpointPair& out,
                               std::uint16_t* bulk_out_max_packet_out = nullptr) {
  if (bulk_out_max_packet_out != nullptr) {
    *bulk_out_max_packet_out = 0;
  }
  libusb_device* dev = libusb_get_device(handle);
  libusb_config_descriptor* config = nullptr;
  int rc = libusb_get_active_config_descriptor(dev, &config);
  if (rc != LIBUSB_SUCCESS) {
    rc = libusb_get_config_descriptor(dev, 0, &config);
  }
  if (rc != LIBUSB_SUCCESS || config == nullptr) {
    return false;
  }
  bool found_preferred = false;
  std::uint16_t preferred_out_max_packet = 0;
  struct EndpointMaxPacketRecord {
    std::uint8_t interface_number;
    std::uint8_t endpoint_address;
    std::uint16_t max_packet;
  };
  std::vector<EndpointMaxPacketRecord> max_packet_records;
  std::vector<deskmate::platform::EndpointDescriptorView> all_views;
  for (std::uint8_t i = 0; i < config->bNumInterfaces; ++i) {
    const auto& iface = config->interface[i];
    for (int alt = 0; alt < iface.num_altsetting; ++alt) {
      const auto& d = iface.altsetting[alt];
      int pref_in = -1;
      int pref_out = -1;
      std::uint16_t pref_out_max_pkt = 0;
      const bool is_aoa_class =
          (d.bInterfaceClass == 0xFF && d.bInterfaceSubClass == 0xFF &&
           d.bInterfaceProtocol == 0x00);
      for (std::uint8_t ep_idx = 0; ep_idx < d.bNumEndpoints; ++ep_idx) {
        const auto& ep = d.endpoint[ep_idx];
        const std::uint16_t max_pkt =
            static_cast<std::uint16_t>(ep.wMaxPacketSize & 0x07FFU);
        all_views.push_back(deskmate::platform::EndpointDescriptorView{
            d.bInterfaceNumber, ep.bmAttributes, ep.bEndpointAddress});
        max_packet_records.push_back(
            EndpointMaxPacketRecord{d.bInterfaceNumber, ep.bEndpointAddress,
                                    max_pkt});
        if (is_aoa_class && (ep.bmAttributes & 0x03U) == 0x02U) {
          if ((ep.bEndpointAddress & 0x80U) != 0) {
            if (pref_in < 0) pref_in = ep.bEndpointAddress;
          } else if (pref_out < 0) {
            pref_out = ep.bEndpointAddress;
            pref_out_max_pkt = max_pkt;
          }
        }
      }
      if (!found_preferred && is_aoa_class && pref_in >= 0 && pref_out >= 0) {
        out.interface_number = d.bInterfaceNumber;
        out.endpoint_in = static_cast<std::uint8_t>(pref_in);
        out.endpoint_out = static_cast<std::uint8_t>(pref_out);
        preferred_out_max_packet = pref_out_max_pkt;
        found_preferred = true;
      }
    }
  }
  libusb_free_config_descriptor(config);
  if (found_preferred) {
    if (bulk_out_max_packet_out != nullptr) {
      *bulk_out_max_packet_out = preferred_out_max_packet;
    }
    return true;
  }
  if (!deskmate::platform::select_bulk_endpoints(all_views, out)) {
    return false;
  }
  if (bulk_out_max_packet_out != nullptr) {
    for (const auto& rec : max_packet_records) {
      if (rec.interface_number == out.interface_number &&
          rec.endpoint_address == out.endpoint_out) {
        *bulk_out_max_packet_out = rec.max_packet;
        break;
      }
    }
  }
  return true;
}

bool is_aoa_switch_candidate(libusb_device* device,
                             const libusb_device_descriptor& desc) {
  if (deskmate::platform::is_aoa_accessory(desc.idVendor, desc.idProduct)) {
    return false;
  }
  if (desc.idVendor == deskmate::platform::kHdcVendorId &&
      has_aoa_bulk_interface(device)) {
    return false;
  }
  if (deskmate::platform::is_aoa_hdc_candidate(desc.idVendor, desc.idProduct)) {
    return true;
  }
  if (is_hid_or_hub_only(device, desc)) {
    return false;
  }
  if (has_adb_or_hdc_interface(device)) {
    return true;
  }
  return is_known_mobile_vendor(desc.idVendor);
}

bool send_aoa_string(libusb_device_handle* handle, std::uint16_t index,
                     std::string_view text, std::string& error) {
  const auto bytes = deskmate::platform::encode_aoa_string(text);
  const int rc = libusb_control_transfer(
      handle, kAoaOutRequest, deskmate::platform::kAoaSendString, 0, index,
      const_cast<unsigned char*>(bytes.data()),
      static_cast<std::uint16_t>(bytes.size()), kControlTimeoutMs);
  if (rc < 0) {
    error = "AOA SEND_STRING(" + std::to_string(index) +
            ") failed: " + detail::libusb_text(rc);
    return false;
  }
  return true;
}

// On Windows composite USB devices (WinUSB / UsbDk), EP0 vendor control
// transfers sometimes require claiming an interface first (or fall back
// cleanly if the composite parent handles EP0 directly).
int claim_any_interface_for_control(libusb_device_handle* handle) {
  libusb_device* dev = libusb_get_device(handle);
  libusb_config_descriptor* config = nullptr;
  int rc = libusb_get_active_config_descriptor(dev, &config);
  if (rc != LIBUSB_SUCCESS) {
    rc = libusb_get_config_descriptor(dev, 0, &config);
  }
  if (rc != LIBUSB_SUCCESS || config == nullptr) {
    return -1;
  }
  int claimed = -1;
  for (std::uint8_t i = 0; i < config->bNumInterfaces; ++i) {
    if (config->interface[i].num_altsetting == 0) {
      continue;
    }
    const int ifnum = config->interface[i].altsetting[0].bInterfaceNumber;
    if (libusb_claim_interface(handle, ifnum) == LIBUSB_SUCCESS) {
      claimed = ifnum;
      break;
    }
  }
  libusb_free_config_descriptor(config);
  return claimed;
}

void read_local_windows_host_identity(std::string& machine_id_out,
                                      std::string& host_name_out) {
  machine_id_out.clear();
  host_name_out.clear();
#ifdef _WIN32
  const auto wide_to_utf8 = [](const wchar_t* wide, int len) -> std::string {
    if (wide == nullptr || len <= 0) {
      return "";
    }
    const int needed =
        WideCharToMultiByte(CP_UTF8, 0, wide, len, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
      return "";
    }
    std::string utf8(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, len, utf8.data(), needed, nullptr,
                        nullptr);
    while (!utf8.empty() && utf8.back() == '\0') {
      utf8.pop_back();
    }
    return utf8;
  };

  wchar_t guid_buf[128]{};
  DWORD guid_bytes = sizeof(guid_buf);
  if (RegGetValueW(HKEY_LOCAL_MACHINE,
                   L"SOFTWARE\\Microsoft\\Cryptography", L"MachineGuid",
                   RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, guid_buf,
                   &guid_bytes) == ERROR_SUCCESS) {
    const int wchar_len = static_cast<int>(guid_bytes / sizeof(wchar_t));
    machine_id_out = wide_to_utf8(guid_buf, wchar_len);
  }

  wchar_t name_buf[256]{};
  DWORD name_len = static_cast<DWORD>(std::size(name_buf));
  if (GetComputerNameExW(ComputerNameDnsHostname, name_buf, &name_len) &&
      name_len > 0) {
    host_name_out = wide_to_utf8(name_buf, static_cast<int>(name_len));
  } else {
    DWORD netbios_len = static_cast<DWORD>(std::size(name_buf));
    if (GetComputerNameW(name_buf, &netbios_len) && netbios_len > 0) {
      host_name_out = wide_to_utf8(name_buf, static_cast<int>(netbios_len));
    }
  }
  if (machine_id_out.empty()) {
    machine_id_out = host_name_out;
  }
#endif
}

bool switch_to_aoa_control(libusb_device_handle* handle, std::string& error,
                           bool& unsupported_out, bool* busy_out = nullptr) {
  unsupported_out = false;
  if (busy_out != nullptr) {
    *busy_out = false;
  }
  std::uint8_t protocol[2]{};
  int claimed_if = -1;
  int rc = libusb_control_transfer(
      handle, kAoaInRequest, deskmate::platform::kAoaGetProtocol, 0, 0,
      protocol, static_cast<std::uint16_t>(sizeof(protocol)), kControlTimeoutMs);
  if (rc == LIBUSB_ERROR_ACCESS || rc == LIBUSB_ERROR_NOT_FOUND ||
      rc == LIBUSB_ERROR_NOT_SUPPORTED) {
    claimed_if = claim_any_interface_for_control(handle);
    if (claimed_if >= 0) {
      rc = libusb_control_transfer(
          handle, kAoaInRequest, deskmate::platform::kAoaGetProtocol, 0, 0,
          protocol, static_cast<std::uint16_t>(sizeof(protocol)),
          kControlTimeoutMs);
    }
  }

  auto release_claimed = [&] {
    if (claimed_if >= 0) {
      libusb_release_interface(handle, claimed_if);
      claimed_if = -1;
    }
  };

  if (rc < 0) {
    if (rc == LIBUSB_ERROR_BUSY) {
      if (busy_out != nullptr) {
        *busy_out = true;
      }
    } else if (rc == LIBUSB_ERROR_PIPE || rc == LIBUSB_ERROR_NOT_SUPPORTED) {
      unsupported_out = true;
    }
    error = "AOA GET_PROTOCOL failed: " + detail::libusb_text(rc);
    release_claimed();
    return false;
  }
  const std::uint16_t version =
      static_cast<std::uint16_t>(protocol[0]) |
      (static_cast<std::uint16_t>(protocol[1]) << 8U);
  if (version < 1) {
    unsupported_out = true;
    error = "AOA GET_PROTOCOL returned version 0";
    release_claimed();
    return false;
  }

  // Send standard AOA identification strings matching accessory_filter.xml and
  // HarmonyOS AccessoryLink expectations (null-terminated UTF-8).
  std::string machine_id;
  std::string host_name;
  read_local_windows_host_identity(machine_id, host_name);
  const std::string description =
      deskmate::platform::format_aoa_host_description(host_name);
  const std::string serial =
      deskmate::platform::format_aoa_host_serial("windows", machine_id);

  const std::array<std::string, 4> strings{
      "DeskMate", "DeskMate Extended Display", description, "1.0"};
  for (std::size_t index = 0; index < strings.size(); ++index) {
    if (!send_aoa_string(handle, static_cast<std::uint16_t>(index),
                         strings[index], error)) {
      release_claimed();
      return false;
    }
  }
  std::string optional_err;
  (void)send_aoa_string(handle, 4,
                        "https://github.com/SupremacySakura/desk-mate",
                        optional_err);
  if (!serial.empty()) {
    optional_err.clear();
    (void)send_aoa_string(handle, 5, serial, optional_err);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(10));
  std::uint8_t no_data = 0;
  rc = libusb_control_transfer(
      handle, kAoaOutRequest, deskmate::platform::kAoaStart, 0, 0, &no_data, 0,
      kControlTimeoutMs);
  release_claimed();
  // On some Windows USB stacks, the device immediately drops the bus upon
  // receiving AOA START, causing LIBUSB_ERROR_NO_DEVICE, LIBUSB_ERROR_IO, or
  // LIBUSB_ERROR_PIPE on the status stage even though the switch succeeded.
  if (rc < 0 && rc != LIBUSB_ERROR_NO_DEVICE && rc != LIBUSB_ERROR_IO &&
      rc != LIBUSB_ERROR_PIPE) {
    error = "AOA START failed: " + detail::libusb_text(rc);
    return false;
  }
  return true;
}

std::string cooldown_key_for(const ScannedUsbDevice& candidate) {
  if (!candidate.identity.port_path.empty()) {
    return "port:" + candidate.identity.port_path;
  }
  return deskmate::platform::aoa_device_id(candidate.identity);
}

#ifdef _WIN32
std::string wide_to_utf8_usb(const wchar_t* text) {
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

std::string ascii_lower(std::string s) {
  for (char& ch : s) {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return s;
}

bool is_supported_winusb_service(const std::string& lower_service) {
  return lower_service == "winusb" || lower_service == "libusbk" ||
         lower_service == "libusb0" || lower_service == "usbdk";
}

void probe_windows_pnp_aoa(std::string& summary_out, bool& driver_missing_out,
                           std::string& driver_hint_out) {
  summary_out.clear();
  driver_missing_out = false;
  driver_hint_out.clear();

  HDEVINFO dev_info_set = SetupDiGetClassDevsW(
      nullptr, L"USB", nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
  if (dev_info_set == INVALID_HANDLE_VALUE) {
    return;
  }

  std::ostringstream summary;
  bool first = true;
  SP_DEVINFO_DATA dev_info{};
  dev_info.cbSize = sizeof(dev_info);
  for (DWORD idx = 0; SetupDiEnumDeviceInfo(dev_info_set, idx, &dev_info);
       ++idx) {
    wchar_t instance_id[512]{};
    if (!SetupDiGetDeviceInstanceIdW(
            dev_info_set, &dev_info, instance_id,
            static_cast<DWORD>(std::size(instance_id)), nullptr)) {
      continue;
    }
    const std::string id_utf8 = wide_to_utf8_usb(instance_id);
    const std::string id_low = ascii_lower(id_utf8);
    const bool is_aoa_18d1 =
        (id_low.find("vid_18d1&pid_2d0") != std::string::npos);
    const bool is_hdc_12d1 = (id_low.find("vid_12d1") != std::string::npos);
    if (!is_aoa_18d1 && !is_hdc_12d1) {
      continue;
    }

    wchar_t service_buf[128]{};
    DWORD reg_type = 0;
    std::string service;
    if (SetupDiGetDeviceRegistryPropertyW(
            dev_info_set, &dev_info, SPDRP_SERVICE, &reg_type,
            reinterpret_cast<BYTE*>(service_buf), sizeof(service_buf),
            nullptr)) {
      service = wide_to_utf8_usb(service_buf);
    }
    const std::string service_low = ascii_lower(service);

    ULONG dev_status = 0;
    ULONG problem_code = 0;
    const CONFIGRET cr =
        CM_Get_DevNode_Status(&dev_status, &problem_code, dev_info.DevInst, 0);
    if (cr != CR_SUCCESS) {
      problem_code = 0;
    }

    if (!first) {
      summary << "; ";
    }
    first = false;
    summary << id_utf8 << " [svc=" << (service.empty() ? "none" : service)
            << ",prob=" << problem_code << "]";

    if (is_aoa_18d1) {
      const bool has_mi = (id_low.find("&mi_") != std::string::npos);
      const bool is_mi_00 = (id_low.find("&mi_00") != std::string::npos);
      if (has_mi) {
        if (is_mi_00 &&
            (!is_supported_winusb_service(service_low) || problem_code != 0)) {
          driver_missing_out = true;
        }
      } else {
        // Standalone 18D1:2D0x, or composite parent (service=usbccgp is
        // normal).
        if (service_low != "usbccgp" &&
            (!is_supported_winusb_service(service_low) || problem_code != 0)) {
          driver_missing_out = true;
        }
      }
      if (driver_missing_out && driver_hint_out.empty()) {
        driver_hint_out =
            "检测到 Windows USB 配件节点 " + id_utf8 + "（当前驱动：" +
            (service.empty() ? "未安装" : service) + "，错误码 " +
            std::to_string(problem_code) +
            "），libusb 无法直接读写。请用 Zadig 为 Android Accessory "
            "(18D1:2D0x / Interface 0) 安装 WinUSB 驱动，或安装 UsbDk 后点击重试。";
      }
    }
  }
  SetupDiDestroyDeviceInfoList(dev_info_set);
  summary_out = summary.str();
}
#endif  // _WIN32

}  // namespace

LibusbAoaDiscovery::LibusbAoaDiscovery() {
  if (libusb_init(&context_) != LIBUSB_SUCCESS) {
    context_ = nullptr;
    last_error_ = "libusb_init failed";
    return;
  }
#ifdef _WIN32
  // Keep the primary discovery context on the native WinUSB backend so
  // devices that already have WinUSB (HarmonyOS HDC, Android ADB/AOA) are
  // never detached/reset by UsbDk_StartRedirect. UsbDk is used strictly as a
  // one-shot fallback inside trigger_aoa_switch() when WinUSB cannot open a
  // non-WinUSB candidate (e.g. Android in MTP/MIDI/Charging mode).
  using_usbdk_ = is_usbdk_installed();
#endif
}

LibusbAoaDiscovery::~LibusbAoaDiscovery() {
  if (context_ != nullptr) {
    libusb_exit(context_);
    context_ = nullptr;
  }
}

void LibusbAoaDiscovery::set_log_callback(
    std::function<void(std::string)> callback) {
  std::lock_guard lock(log_mutex_);
  log_callback_ = std::move(callback);
}

void LibusbAoaDiscovery::emit_log(const std::string& message) const {
  std::function<void(std::string)> cb;
  {
    std::lock_guard lock(log_mutex_);
    cb = log_callback_;
  }
  if (cb) {
    cb(message);
  }
}

void LibusbAoaDiscovery::remember_pre_switch_identity(
    const deskmate::platform::AoaIdentity& identity,
    const std::string& cooldown_key) {
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard lock(cache_mutex_);
  if (!identity.serial.empty()) {
    hdc_identity_by_serial_[identity.serial] = identity;
  }
  if (!identity.port_path.empty()) {
    hdc_identity_by_port_[identity.port_path] = identity;
  }
  last_switched_identity_ = {identity, now + kExpectedIdentityTtl};
  has_last_switched_ = true;
  last_aoa_start_at_ = now;
  aoa_switch_cooldown_[cooldown_key] = now + kAoaSwitchCooldown;
}

void LibusbAoaDiscovery::resolve_accessory_identity(
    deskmate::platform::AoaIdentity& identity) const {
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard lock(cache_mutex_);
  if (!identity.serial.empty()) {
    const auto it = hdc_identity_by_serial_.find(identity.serial);
    if (it != hdc_identity_by_serial_.end()) {
      if (is_generic_name(identity.product) &&
          !is_generic_name(it->second.product)) {
        identity.product = it->second.product;
      }
      if (identity.manufacturer.empty()) {
        identity.manufacturer = it->second.manufacturer;
      }
      return;
    }
  }
  if (!identity.port_path.empty()) {
    const auto it = hdc_identity_by_port_.find(identity.port_path);
    if (it != hdc_identity_by_port_.end()) {
      if (identity.serial.empty()) {
        identity.serial = it->second.serial;
      }
      if (is_generic_name(identity.product) &&
          !is_generic_name(it->second.product)) {
        identity.product = it->second.product;
      }
      if (identity.manufacturer.empty()) {
        identity.manufacturer = it->second.manufacturer;
      }
      return;
    }
  }
  if (has_last_switched_ && now <= last_switched_identity_.expires_at) {
    if (identity.serial.empty()) {
      identity.serial = last_switched_identity_.identity.serial;
    }
    if (is_generic_name(identity.product) &&
        !is_generic_name(last_switched_identity_.identity.product)) {
      identity.product = last_switched_identity_.identity.product;
    }
    if (identity.manufacturer.empty()) {
      identity.manufacturer = last_switched_identity_.identity.manufacturer;
    }
  }
}

bool LibusbAoaDiscovery::is_in_switch_cooldown(
    const ScannedUsbDevice& candidate) const {
  const auto now = std::chrono::steady_clock::now();
  const std::string key = cooldown_key_for(candidate);
  std::lock_guard lock(cache_mutex_);
  const auto it = aoa_switch_cooldown_.find(key);
  if (it != aoa_switch_cooldown_.end() && now < it->second) {
    return true;
  }
  const auto uit = aoa_unsupported_until_.find(key);
  return uit != aoa_unsupported_until_.end() && now < uit->second;
}

void LibusbAoaDiscovery::prune_protocol_failures(
    const std::vector<ScannedUsbDevice>& active_devices) {
  std::unordered_set<std::string> active_keys;
  active_keys.reserve(active_devices.size());
  for (const auto& d : active_devices) {
    if (!d.in_accessory_mode) {
      active_keys.insert(cooldown_key_for(d));
    }
  }
  std::lock_guard lock(cache_mutex_);
  for (auto it = aoa_protocol_failure_counts_.begin();
       it != aoa_protocol_failure_counts_.end();) {
    if (active_keys.count(it->first) == 0) {
      aoa_unsupported_until_.erase(it->first);
      aoa_suspected_labels_.erase(it->first);
      it = aoa_protocol_failure_counts_.erase(it);
    } else {
      ++it;
    }
  }
}

std::pair<std::uint32_t, std::string>
LibusbAoaDiscovery::max_protocol_failure_info() const {
  std::lock_guard lock(cache_mutex_);
  std::uint32_t best_count = 0;
  std::string best_label;
  for (const auto& [key, count] : aoa_protocol_failure_counts_) {
    if (count > best_count) {
      best_count = count;
      const auto lit = aoa_suspected_labels_.find(key);
      if (lit != aoa_suspected_labels_.end()) {
        best_label = lit->second;
      }
    }
  }
  return {best_count, best_label};
}

void LibusbAoaDiscovery::clear_cooldowns() {
  std::lock_guard lock(cache_mutex_);
  aoa_switch_cooldown_.clear();
  aoa_unsupported_until_.clear();
  aoa_protocol_failure_counts_.clear();
  aoa_suspected_labels_.clear();
}

std::vector<ScannedUsbDevice> LibusbAoaDiscovery::scan_all_devices(
    const std::unordered_set<std::uint16_t>& owned_bus_addrs) {
  std::vector<ScannedUsbDevice> results;
  if (context_ == nullptr) {
    return results;
  }
  libusb_device** devices = nullptr;
  const ssize_t count = libusb_get_device_list(context_, &devices);
  if (count < 0) {
    return results;
  }
  for (ssize_t index = 0; index < count; ++index) {
    libusb_device* device = devices[index];
    libusb_device_descriptor descriptor{};
    if (libusb_get_device_descriptor(device, &descriptor) != LIBUSB_SUCCESS) {
      continue;
    }
    const bool accessory =
        deskmate::platform::is_aoa_accessory(descriptor.idVendor,
                                             descriptor.idProduct) ||
        (descriptor.idVendor == deskmate::platform::kHdcVendorId &&
         has_aoa_bulk_interface(device));
    const bool candidate =
        !accessory && is_aoa_switch_candidate(device, descriptor);
    if (!accessory && !candidate) {
      continue;
    }
    ScannedUsbDevice entry;
    entry.vendor_id = descriptor.idVendor;
    entry.product_id = descriptor.idProduct;
    entry.in_accessory_mode = accessory;
    entry.identity.bus = libusb_get_bus_number(device);
    entry.identity.address = libusb_get_device_address(device);
    entry.identity.port_path = port_path_for(device, entry.identity.bus);
    entry.interfaces_summary = describe_interfaces(device);

    const std::uint16_t bus_addr = static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(entry.identity.bus) << 8U) |
        static_cast<std::uint16_t>(entry.identity.address));
    const bool already_owned = owned_bus_addrs.count(bus_addr) != 0;

    // context_ always uses the native WinUSB backend (never UsbDk), so probing
    // string descriptors on unowned WinUSB devices never triggers UsbDk resets.
    if (!already_owned) {
      libusb_device_handle* handle = nullptr;
      if (libusb_open(device, &handle) == LIBUSB_SUCCESS && handle != nullptr) {
        entry.identity.serial =
            read_string_descriptor(handle, descriptor.iSerialNumber);
        entry.identity.manufacturer =
            read_string_descriptor(handle, descriptor.iManufacturer);
        entry.identity.product =
            read_string_descriptor(handle, descriptor.iProduct);
        libusb_close(handle);
      }
    }

    if (accessory) {
      resolve_accessory_identity(entry.identity);
      if (is_generic_name(entry.identity.product)) {
        entry.identity.product =
            !entry.identity.manufacturer.empty()
                ? (entry.identity.manufacturer + " 设备")
                : "HarmonyOS / Android 设备";
      }
      if (!already_owned && !entry.identity.serial.empty()) {
        std::lock_guard lock(cache_mutex_);
        hdc_identity_by_serial_[entry.identity.serial] = entry.identity;
        if (!entry.identity.port_path.empty()) {
          hdc_identity_by_port_[entry.identity.port_path] = entry.identity;
        }
      }
    } else {
      if (entry.identity.serial.empty() && !entry.identity.port_path.empty()) {
        std::lock_guard lock(cache_mutex_);
        const auto it = hdc_identity_by_port_.find(entry.identity.port_path);
        if (it != hdc_identity_by_port_.end()) {
          entry.identity.serial = it->second.serial;
          if (entry.identity.manufacturer.empty()) {
            entry.identity.manufacturer = it->second.manufacturer;
          }
          if (is_generic_name(entry.identity.product) &&
              !is_generic_name(it->second.product)) {
            entry.identity.product = it->second.product;
          }
        }
      }
      if (is_generic_name(entry.identity.product)) {
        entry.identity.product =
            !entry.identity.manufacturer.empty()
                ? (entry.identity.manufacturer + " 设备")
                : "HarmonyOS / Android 设备";
      }
      if (!already_owned && !entry.identity.serial.empty()) {
        std::lock_guard lock(cache_mutex_);
        hdc_identity_by_serial_[entry.identity.serial] = entry.identity;
        if (!entry.identity.port_path.empty()) {
          hdc_identity_by_port_[entry.identity.port_path] = entry.identity;
        }
      }
    }
    results.push_back(std::move(entry));
  }
  libusb_free_device_list(devices, 1);

  // Deduplicate composite Windows USB nodes that expose the same physical
  // device multiple times in one scan pass (e.g. same port_path or serial).
  std::vector<ScannedUsbDevice> deduped;
  deduped.reserve(results.size());
  std::unordered_set<std::string> seen_ports;
  std::unordered_set<std::string> seen_serials;
  for (auto& item : results) {
    if (!item.in_accessory_mode) {
      if (!item.identity.port_path.empty() &&
          !seen_ports.insert(item.identity.port_path).second) {
        continue;
      }
      if (!item.identity.serial.empty() &&
          !seen_serials.insert(item.identity.serial).second) {
        continue;
      }
    }
    deduped.push_back(std::move(item));
  }
  return deduped;
}

bool LibusbAoaDiscovery::trigger_aoa_switch(
    const ScannedUsbDevice& candidate, std::string& error,
    bool& driver_missing_out, bool* protocol_unsupported_out,
    bool* port_busy_out) {
  driver_missing_out = false;
  if (protocol_unsupported_out != nullptr) {
    *protocol_unsupported_out = false;
  }
  if (port_busy_out != nullptr) {
    *port_busy_out = false;
  }
  if (context_ == nullptr) {
    error = "libusb context is not initialized";
    return false;
  }

  const std::string key = cooldown_key_for(candidate);
  auto is_driver_open_error = [](int rc) -> bool {
    return rc == LIBUSB_ERROR_NOT_SUPPORTED || rc == LIBUSB_ERROR_ACCESS ||
           rc == LIBUSB_ERROR_NOT_FOUND;
  };

  auto try_switch_with_ctx =
      [&](libusb_context* ctx, const char* backend_tag,
          bool allow_vidpid_fallback, int& open_rc_out, bool& found_out,
          bool& unsupported_out, bool& busy_out,
          std::string& err_out) -> bool {
    open_rc_out = LIBUSB_SUCCESS;
    found_out = false;
    unsupported_out = false;
    busy_out = false;
    err_out.clear();

    libusb_device** devices = nullptr;
    const ssize_t count = libusb_get_device_list(ctx, &devices);
    if (count < 0) {
      err_out = "libusb_get_device_list failed";
      return false;
    }
    auto port_suffix = [](const std::string& p) -> std::string {
      const auto pos = p.find(':');
      return (pos != std::string::npos) ? p.substr(pos + 1) : std::string{};
    };
    const std::string cand_suffix = port_suffix(candidate.identity.port_path);

    libusb_device* target = nullptr;
    libusb_device_descriptor target_desc{};
    libusb_device* suffix_fallback = nullptr;
    libusb_device_descriptor suffix_desc{};
    libusb_device* vidpid_fallback = nullptr;
    libusb_device_descriptor vidpid_desc{};

    for (ssize_t index = 0; index < count; ++index) {
      libusb_device* device = devices[index];
      libusb_device_descriptor desc{};
      if (libusb_get_device_descriptor(device, &desc) != LIBUSB_SUCCESS ||
          desc.idVendor != candidate.vendor_id ||
          desc.idProduct != candidate.product_id) {
        continue;
      }
      const std::uint8_t bus = libusb_get_bus_number(device);
      const std::uint8_t addr = libusb_get_device_address(device);
      const std::string path = port_path_for(device, bus);
      const bool match_addr =
          (bus == candidate.identity.bus && addr == candidate.identity.address);
      const bool match_port = (!candidate.identity.port_path.empty() &&
                               path == candidate.identity.port_path);
      if (match_addr || match_port) {
        target = device;
        target_desc = desc;
        break;
      }
      if (allow_vidpid_fallback) {
        if (suffix_fallback == nullptr && !cand_suffix.empty() &&
            port_suffix(path) == cand_suffix) {
          suffix_fallback = device;
          suffix_desc = desc;
        }
        if (vidpid_fallback == nullptr) {
          vidpid_fallback = device;
          vidpid_desc = desc;
        }
      }
    }
    if (target == nullptr && allow_vidpid_fallback) {
      if (suffix_fallback != nullptr) {
        target = suffix_fallback;
        target_desc = suffix_desc;
      } else if (vidpid_fallback != nullptr) {
        target = vidpid_fallback;
        target_desc = vidpid_desc;
      }
    }
    if (target == nullptr) {
      libusb_free_device_list(devices, 1);
      err_out = "device disappeared before AOA switch";
      return false;
    }
    found_out = true;

    libusb_device_handle* handle = nullptr;
    open_rc_out = libusb_open(target, &handle);
    libusb_free_device_list(devices, 1);
    if (open_rc_out != LIBUSB_SUCCESS || handle == nullptr) {
      busy_out = (open_rc_out == LIBUSB_ERROR_BUSY);
      err_out = "libusb_open failed: " + detail::libusb_text(open_rc_out);
      return false;
    }

    deskmate::platform::AoaIdentity enriched = candidate.identity;
    if (enriched.serial.empty()) {
      enriched.serial =
          read_string_descriptor(handle, target_desc.iSerialNumber);
    }
    if (enriched.manufacturer.empty()) {
      enriched.manufacturer =
          read_string_descriptor(handle, target_desc.iManufacturer);
    }
    if (is_generic_name(enriched.product)) {
      const std::string prod =
          read_string_descriptor(handle, target_desc.iProduct);
      if (!prod.empty()) {
        enriched.product = prod;
      }
    }

    const bool ok =
        switch_to_aoa_control(handle, err_out, unsupported_out, &busy_out);
    libusb_close(handle);
    if (ok) {
      remember_pre_switch_identity(enriched, key);
      char vid_pid[32]{};
      std::snprintf(vid_pid, sizeof(vid_pid), "%04x:%04x", candidate.vendor_id,
                    candidate.product_id);
      emit_log("[discovery] sent AOA START to " + enriched.product + " (" +
               vid_pid + ", port=" + enriched.port_path + ", via=" +
               backend_tag + ")");
      return true;
    }
    return false;
  };

  // 1. Always try native WinUSB first (no UsbDk redirect/reset for HarmonyOS
  //    HDC or Android with USB debugging).
  int open_rc = LIBUSB_SUCCESS;
  bool found = false;
  bool unsupported = false;
  bool busy = false;
  if (try_switch_with_ctx(context_, "WinUSB", /*allow_vidpid_fallback=*/false,
                          open_rc, found, unsupported, busy, error)) {
    std::lock_guard lock(cache_mutex_);
    aoa_unsupported_until_.erase(key);
    aoa_protocol_failure_counts_.erase(key);
    aoa_suspected_labels_.erase(key);
    return true;
  }
  if (!found) {
    std::lock_guard lock(cache_mutex_);
    aoa_switch_cooldown_[key] =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    return false;
  }

#ifdef _WIN32
  // 2. Fall back to a one-shot UsbDk context ONLY when WinUSB could not open
  //    or send EP0 control transfers (e.g. Android in MTP/MIDI/Charging mode
  //    without USB debugging, whose Windows function driver is active/prob=0).
  //    UsbDk assigns different bus numbers than WinUSB, so allow matching by
  //    VID:PID (+ port suffix) across backends.
  if (!busy && (is_driver_open_error(open_rc) || unsupported) && using_usbdk_) {
    libusb_context* usbdk_ctx = nullptr;
    if (libusb_init(&usbdk_ctx) == LIBUSB_SUCCESS && usbdk_ctx != nullptr) {
      if (libusb_set_option(usbdk_ctx, LIBUSB_OPTION_USE_USBDK) ==
          LIBUSB_SUCCESS) {
        int usbdk_open_rc = LIBUSB_SUCCESS;
        bool usbdk_found = false;
        bool usbdk_unsupported = false;
        bool usbdk_busy = false;
        std::string usbdk_err;
        const bool ok = try_switch_with_ctx(
            usbdk_ctx, "UsbDk", /*allow_vidpid_fallback=*/true, usbdk_open_rc,
            usbdk_found, usbdk_unsupported, usbdk_busy, usbdk_err);
        libusb_exit(usbdk_ctx);
        if (ok) {
          std::lock_guard lock(cache_mutex_);
          aoa_unsupported_until_.erase(key);
          aoa_protocol_failure_counts_.erase(key);
          aoa_suspected_labels_.erase(key);
          return true;
        }
        if (!usbdk_err.empty()) {
          error = usbdk_err;
        }
        open_rc = usbdk_open_rc;
        unsupported = usbdk_unsupported;
        busy = busy || usbdk_busy;
      } else {
        libusb_exit(usbdk_ctx);
      }
    }
  }
#endif

  if (busy) {
    if (port_busy_out != nullptr) {
      *port_busy_out = true;
    }
    std::lock_guard lock(cache_mutex_);
    aoa_switch_cooldown_[key] =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    return false;
  }

  if (is_driver_open_error(open_rc)) {
    driver_missing_out = true;
    error = "无法打开待切换 USB 设备（" + detail::libusb_text(open_rc) +
            "）：请在手机上开启「USB 调试」并切回传输文件/仅充电，或一键安装 UsbDk 驱动实现免调试连接";
    std::lock_guard lock(cache_mutex_);
    aoa_switch_cooldown_[key] =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    return false;
  }

  if (unsupported) {
    if (protocol_unsupported_out != nullptr) {
      *protocol_unsupported_out = true;
    }
    char vid_pid[24]{};
    std::snprintf(vid_pid, sizeof(vid_pid), "%04x:%04x", candidate.vendor_id,
                  candidate.product_id);
    const std::string dev_name =
        deskmate::platform::aoa_display_name(candidate.identity);
    const std::string label =
        (dev_name.empty() ? std::string("USB 移动设备") : dev_name) + " (" +
        vid_pid + ")";
    std::lock_guard lock(cache_mutex_);
    const std::uint32_t failures = ++aoa_protocol_failure_counts_[key];
    aoa_suspected_labels_[key] = label;
    const auto backoff = (failures < 2) ? std::chrono::milliseconds(1500)
                                        : std::chrono::seconds(30);
    aoa_unsupported_until_[key] = std::chrono::steady_clock::now() + backoff;
    return false;
  }

  std::lock_guard lock(cache_mutex_);
  aoa_switch_cooldown_[key] =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  return false;
}

std::unique_ptr<LinkTransport> LibusbAoaDiscovery::open_accessory(
    const ScannedUsbDevice& accessory, std::string& error,
    bool& driver_missing_out,
    deskmate::platform::AoaIdentity* resolved_identity, bool* port_busy_out) {
  driver_missing_out = false;
  if (port_busy_out != nullptr) {
    *port_busy_out = false;
  }
  // Use a dedicated libusb_context for each streaming transport so discovery
  // scans (libusb_get_device_list / SetupAPI walks) on context_ never stall
  // the transport's async Bulk OUT event loop.
  // Always use native WinUSB for AOA Bulk streaming: UsbDk_StartRedirect hangs
  // for 120 s on driverless AOA nodes (svc=none, prob=28) and resets active
  // HarmonyOS/Android AOA permission sessions.
  libusb_context* transport_ctx = nullptr;
  if (libusb_init(&transport_ctx) != LIBUSB_SUCCESS ||
      transport_ctx == nullptr) {
    error = "libusb_init for transport failed";
    return nullptr;
  }
  auto close_transport_ctx = [&transport_ctx]() {
    if (transport_ctx != nullptr) {
      libusb_exit(transport_ctx);
      transport_ctx = nullptr;
    }
  };
  libusb_device** devices = nullptr;
  const ssize_t count = libusb_get_device_list(transport_ctx, &devices);
  if (count < 0) {
    close_transport_ctx();
    error = "libusb_get_device_list failed";
    return nullptr;
  }

  libusb_device* target = nullptr;
  libusb_device_descriptor target_desc{};
  std::uint16_t found_vid = accessory.vendor_id;
  std::uint16_t found_pid = accessory.product_id;
  for (ssize_t index = 0; index < count; ++index) {
    libusb_device* device = devices[index];
    const std::uint8_t bus = libusb_get_bus_number(device);
    const std::uint8_t addr = libusb_get_device_address(device);
    const std::string path = port_path_for(device, bus);
    libusb_device_descriptor desc{};
    if (libusb_get_device_descriptor(device, &desc) != LIBUSB_SUCCESS) {
      continue;
    }
    const bool is_acc =
        deskmate::platform::is_aoa_accessory(desc.idVendor, desc.idProduct) ||
        (desc.idVendor == deskmate::platform::kHdcVendorId &&
         has_aoa_bulk_interface(device));
    if (!is_acc) {
      continue;
    }
    const bool match_addr =
        (bus == accessory.identity.bus && addr == accessory.identity.address);
    const bool match_port = (!accessory.identity.port_path.empty() &&
                             path == accessory.identity.port_path);
    if (match_addr || match_port) {
      target = device;
      target_desc = desc;
      found_vid = desc.idVendor;
      found_pid = desc.idProduct;
      break;
    }
  }
  if (target == nullptr) {
    libusb_free_device_list(devices, 1);
    close_transport_ctx();
    error = "AOA accessory disappeared before open";
    return nullptr;
  }

  auto in_pnp_grace = [this]() -> bool {
    std::lock_guard lock(cache_mutex_);
    return last_aoa_start_at_.time_since_epoch().count() > 0 &&
           (std::chrono::steady_clock::now() - last_aoa_start_at_) <
               kPnpSettleGrace;
  };
  char vid_pid_buf[32]{};
  std::snprintf(vid_pid_buf, sizeof(vid_pid_buf), "%04x:%04x", found_vid,
                found_pid);
  const std::string vid_pid(vid_pid_buf);

  libusb_device_handle* handle = nullptr;
  const int open_rc = libusb_open(target, &handle);
  libusb_free_device_list(devices, 1);
  if (open_rc != LIBUSB_SUCCESS || handle == nullptr) {
    close_transport_ctx();
    if (open_rc == LIBUSB_ERROR_BUSY) {
      if (port_busy_out != nullptr) {
        *port_busy_out = true;
      }
      error = "AOA accessory (" + vid_pid + ") BUSY: 接口被其他软件占用";
    } else if (open_rc == LIBUSB_ERROR_NOT_SUPPORTED ||
               open_rc == LIBUSB_ERROR_ACCESS ||
               open_rc == LIBUSB_ERROR_NOT_FOUND) {
      if (!in_pnp_grace()) {
        driver_missing_out = true;
      }
      error = "Windows 尚未为 AOA 配件 (" + vid_pid + ") 绑定 WinUSB 驱动（" +
              detail::libusb_text(open_rc) +
              "）。请使用 Zadig 为 Google/Android Accessory 接口安装 "
              "WinUSB，或安装 UsbDk。";
    } else {
      error = "libusb_open accessory (" + vid_pid +
              ") failed: " + detail::libusb_text(open_rc);
    }
    return nullptr;
  }

  deskmate::platform::AoaIdentity enriched = accessory.identity;
  if (enriched.serial.empty()) {
    enriched.serial = read_string_descriptor(handle, target_desc.iSerialNumber);
  }
  if (enriched.manufacturer.empty()) {
    enriched.manufacturer =
        read_string_descriptor(handle, target_desc.iManufacturer);
  }
  if (is_generic_name(enriched.product)) {
    const std::string prod =
        read_string_descriptor(handle, target_desc.iProduct);
    if (!prod.empty()) {
      enriched.product = prod;
    }
  }
  resolve_accessory_identity(enriched);
  if (is_generic_name(enriched.product)) {
    enriched.product = !enriched.manufacturer.empty()
                           ? (enriched.manufacturer + " 设备")
                           : "HarmonyOS / Android 设备";
  }
  if (!enriched.serial.empty()) {
    std::lock_guard lock(cache_mutex_);
    hdc_identity_by_serial_[enriched.serial] = enriched;
    if (!enriched.port_path.empty()) {
      hdc_identity_by_port_[enriched.port_path] = enriched;
    }
  }
  if (resolved_identity != nullptr) {
    *resolved_identity = enriched;
  }

  deskmate::platform::EndpointPair pair;
  std::uint16_t bulk_out_max_packet = 0;
  if (!select_aoa_bulk_endpoints(handle, pair, &bulk_out_max_packet)) {
    libusb_close(handle);
    close_transport_ctx();
    error = "accessory (" + vid_pid + ") has no paired bulk IN/OUT endpoints";
    return nullptr;
  }
  const int claim = libusb_claim_interface(handle, pair.interface_number);
  if (claim != LIBUSB_SUCCESS) {
    libusb_close(handle);
    close_transport_ctx();
    if (claim == LIBUSB_ERROR_BUSY) {
      if (port_busy_out != nullptr) {
        *port_busy_out = true;
      }
      error = "AOA interface (" + vid_pid +
              " if=" + std::to_string(pair.interface_number) +
              ") BUSY: 接口被其他软件占用";
    } else if (claim == LIBUSB_ERROR_NOT_SUPPORTED ||
               claim == LIBUSB_ERROR_ACCESS ||
               claim == LIBUSB_ERROR_NOT_FOUND) {
      if (!in_pnp_grace()) {
        driver_missing_out = true;
      }
      error = "Windows 无法认领 AOA 接口 (" + vid_pid +
              " if=" + std::to_string(pair.interface_number) + ", " +
              detail::libusb_text(claim) +
              ")：请用 Zadig 为该接口安装 WinUSB 驱动或安装 UsbDk。";
    } else {
      error = "libusb_claim_interface(" + vid_pid +
              " if=" + std::to_string(pair.interface_number) +
              ") failed: " + detail::libusb_text(claim);
    }
    return nullptr;
  }
  const UsbLinkSpeed reported_speed =
      map_libusb_speed(libusb_get_device_speed(libusb_get_device(handle)));
  const std::uint16_t usb_bcd = target_desc.bcdUSB;
  const UsbLinkSpeed link_speed = resolve_effective_usb_link_speed(
      reported_speed, usb_bcd, bulk_out_max_packet);
  const std::string dev_id = deskmate::platform::aoa_device_id(enriched);
  bool stall_fallback_latched = false;
  if (!dev_id.empty() && degraded_out_slots_ != nullptr) {
    std::lock_guard lock(degraded_out_slots_->mutex);
    stall_fallback_latched = degraded_out_slots_->device_ids.count(dev_id) != 0;
  }
  const std::size_t initial_out_slots =
      select_bulk_out_slot_count(link_speed, stall_fallback_latched);
  {
    char msg[360]{};
    std::snprintf(msg, sizeof(msg),
                  "[discovery] opened AOA %s bus=%u addr=%u port=%s if=%u "
                  "in=0x%02x out=0x%02x usbSpeed=%s bcdUSB=0x%04x maxPkt=%u "
                  "outSlots=%u",
                  vid_pid.c_str(), static_cast<unsigned>(enriched.bus),
                  static_cast<unsigned>(enriched.address),
                  enriched.port_path.c_str(),
                  static_cast<unsigned>(pair.interface_number),
                  static_cast<unsigned>(pair.endpoint_in),
                  static_cast<unsigned>(pair.endpoint_out),
                  usb_link_speed_label(link_speed),
                  static_cast<unsigned>(usb_bcd),
                  static_cast<unsigned>(bulk_out_max_packet),
                  static_cast<unsigned>(initial_out_slots));
    emit_log(msg);
  }
  auto registry = degraded_out_slots_;
  return std::make_unique<LibusbBulkTransport>(
      handle, pair.endpoint_in, pair.endpoint_out, dev_id,
      static_cast<int>(pair.interface_number), transport_ctx,
      /*owns_context=*/true, link_speed, initial_out_slots,
      [registry, dev_id]() {
        if (!dev_id.empty() && registry != nullptr) {
          std::lock_guard lock(registry->mutex);
          registry->device_ids.insert(dev_id);
        }
      },
      usb_bcd, bulk_out_max_packet);
}

bool LibusbAoaDiscovery::is_accessory_present(std::uint8_t bus,
                                              std::uint8_t address) const {
  deskmate::platform::AoaIdentity id;
  id.bus = bus;
  id.address = address;
  return is_accessory_present(id);
}

bool LibusbAoaDiscovery::is_accessory_present(
    const deskmate::platform::AoaIdentity& identity) const {
  if (context_ == nullptr ||
      (identity.bus == 0 && identity.address == 0 &&
       identity.port_path.empty())) {
    return false;
  }
  libusb_device** devices = nullptr;
  const ssize_t count = libusb_get_device_list(context_, &devices);
  if (count < 0) {
    return false;
  }
  bool found = false;
  for (ssize_t index = 0; index < count; ++index) {
    libusb_device* dev = devices[index];
    const std::uint8_t bus = libusb_get_bus_number(dev);
    const std::uint8_t addr = libusb_get_device_address(dev);
    const std::string path = port_path_for(dev, bus);
    const bool match_addr = (identity.address != 0 && bus == identity.bus &&
                             addr == identity.address);
    const bool match_port =
        (!identity.port_path.empty() && path == identity.port_path);
    if (!match_addr && !match_port) {
      continue;
    }
    libusb_device_descriptor desc{};
    if (libusb_get_device_descriptor(dev, &desc) == LIBUSB_SUCCESS &&
        (deskmate::platform::is_aoa_accessory(desc.idVendor, desc.idProduct) ||
         (desc.idVendor == deskmate::platform::kHdcVendorId &&
          has_aoa_bulk_interface(dev)))) {
      found = true;
      break;
    }
  }
  libusb_free_device_list(devices, 1);
  return found;
}

void LibusbAoaDiscovery::probe_pnp_aoa_status(
    std::string& summary_out, bool& driver_missing_out,
    std::string& driver_hint_out) const {
#ifdef _WIN32
  probe_windows_pnp_aoa(summary_out, driver_missing_out, driver_hint_out);
#else
  summary_out.clear();
  driver_missing_out = false;
  driver_hint_out.clear();
#endif
}

std::vector<deskmate::platform::AoaIdentity>
LibusbAoaDiscovery::list_candidates() {
  std::vector<deskmate::platform::AoaIdentity> out;
  for (auto& dev : scan_all_devices()) {
    out.push_back(std::move(dev.identity));
  }
  return out;
}

std::unique_ptr<LinkTransport> LibusbAoaDiscovery::attach(
    const deskmate::platform::AoaIdentity& identity, std::string& error) {
  auto devices = scan_all_devices();
  const auto matches = [&](const ScannedUsbDevice& d) {
    if (!identity.port_path.empty() &&
        d.identity.port_path == identity.port_path) {
      return true;
    }
    return d.identity.bus == identity.bus &&
           d.identity.address == identity.address;
  };
  for (const auto& d : devices) {
    if (matches(d) && d.in_accessory_mode) {
      bool missing = false;
      return open_accessory(d, error, missing);
    }
  }
  for (const auto& d : devices) {
    if (matches(d) && !d.in_accessory_mode) {
      bool missing = false;
      if (!trigger_aoa_switch(d, error, missing)) {
        return nullptr;
      }
      // Poll up to 10s across ALL ports (including USB 3.0 -> USB 2.0
      // companion port re-enumeration) when called synchronously.
      for (int attempt = 0; attempt < 40; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        for (const auto& refreshed : scan_all_devices()) {
          if (!refreshed.in_accessory_mode) {
            continue;
          }
          if ((!identity.serial.empty() &&
               refreshed.identity.serial == identity.serial) ||
              refreshed.identity.port_path == identity.port_path ||
              devices.size() == 1) {
            auto transport = open_accessory(refreshed, error, missing);
            if (transport != nullptr) {
              return transport;
            }
          }
        }
      }
      if (error.empty()) {
        error = "accessory did not re-enumerate after AOA START";
      }
      return nullptr;
    }
  }
  error = "device disappeared before attach";
  return nullptr;
}

}  // namespace deskmate::windows

#else  // !DESKMATE_HAVE_LIBUSB

namespace deskmate::windows {

LibusbAoaDiscovery::LibusbAoaDiscovery()
    : last_error_(
          "libusb-1.0 was not found at configure time; install it with vcpkg") {}

LibusbAoaDiscovery::~LibusbAoaDiscovery() = default;

void LibusbAoaDiscovery::set_log_callback(std::function<void(std::string)>) {}

std::vector<deskmate::platform::AoaIdentity>
LibusbAoaDiscovery::list_candidates() {
  return {};
}

std::unique_ptr<LinkTransport> LibusbAoaDiscovery::attach(
    const deskmate::platform::AoaIdentity&, std::string& error) {
  error = last_error_;
  return nullptr;
}

std::vector<ScannedUsbDevice> LibusbAoaDiscovery::scan_all_devices(
    const std::unordered_set<std::uint16_t>&) {
  return {};
}

bool LibusbAoaDiscovery::trigger_aoa_switch(const ScannedUsbDevice&,
                                            std::string& error,
                                            bool& driver_missing_out,
                                            bool* protocol_unsupported_out,
                                            bool* port_busy_out) {
  driver_missing_out = false;
  if (protocol_unsupported_out != nullptr) {
    *protocol_unsupported_out = false;
  }
  if (port_busy_out != nullptr) {
    *port_busy_out = false;
  }
  error = last_error_;
  return false;
}

std::unique_ptr<LinkTransport> LibusbAoaDiscovery::open_accessory(
    const ScannedUsbDevice&, std::string& error, bool& driver_missing_out,
    deskmate::platform::AoaIdentity*, bool* port_busy_out) {
  driver_missing_out = false;
  if (port_busy_out != nullptr) {
    *port_busy_out = false;
  }
  error = last_error_;
  return nullptr;
}

bool LibusbAoaDiscovery::is_accessory_present(std::uint8_t,
                                              std::uint8_t) const {
  return false;
}

bool LibusbAoaDiscovery::is_accessory_present(
    const deskmate::platform::AoaIdentity&) const {
  return false;
}

bool LibusbAoaDiscovery::is_in_switch_cooldown(const ScannedUsbDevice&) const {
  return false;
}

void LibusbAoaDiscovery::prune_protocol_failures(
    const std::vector<ScannedUsbDevice>&) {}

std::pair<std::uint32_t, std::string>
LibusbAoaDiscovery::max_protocol_failure_info() const {
  return {0, {}};
}

void LibusbAoaDiscovery::clear_cooldowns() {}

void LibusbAoaDiscovery::probe_pnp_aoa_status(
    std::string& summary_out, bool& driver_missing_out,
    std::string& driver_hint_out) const {
  summary_out.clear();
  driver_missing_out = false;
  driver_hint_out.clear();
}

void LibusbAoaDiscovery::emit_log(const std::string&) const {}
void LibusbAoaDiscovery::remember_pre_switch_identity(
    const deskmate::platform::AoaIdentity&, const std::string&) {}
void LibusbAoaDiscovery::resolve_accessory_identity(
    deskmate::platform::AoaIdentity&) const {}

}  // namespace deskmate::windows

#endif  // DESKMATE_HAVE_LIBUSB
