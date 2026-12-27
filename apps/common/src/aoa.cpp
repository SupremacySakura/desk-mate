#include "deskmate/platform/aoa.hpp"

#include <algorithm>
#include <cctype>

namespace deskmate::platform {
namespace {

std::string trim(std::string value) {
  const auto is_space = [](unsigned char ch) { return std::isspace(ch) != 0; };
  value.erase(value.begin(),
              std::find_if(value.begin(), value.end(),
                           [&](unsigned char ch) { return !is_space(ch); }));
  value.erase(std::find_if(value.rbegin(), value.rend(),
                           [&](unsigned char ch) { return !is_space(ch); })
                  .base(),
              value.end());
  return value;
}

std::string hex_byte(std::uint8_t value) {
  constexpr char kDigits[] = "0123456789abcdef";
  std::string text;
  text.push_back(kDigits[(value >> 4U) & 0x0FU]);
  text.push_back(kDigits[value & 0x0FU]);
  return text;
}

}  // namespace

bool is_aoa_hid_protocol_supported(std::uint16_t protocol_version) noexcept {
  return protocol_version >= kAoaMinHidProtocolVersion;
}

bool is_aoa_accessory(std::uint16_t vendor_id,
                      std::uint16_t product_id) noexcept {
  return vendor_id == kAccessoryVendorId &&
         product_id >= kAccessoryProductIdMin &&
         product_id <= kAccessoryProductIdMax;
}

bool is_aoa_hdc_candidate(std::uint16_t vendor_id,
                          std::uint16_t product_id) noexcept {
  return vendor_id == kHdcVendorId && product_id == kHdcProductId;
}

bool is_known_mobile_vendor(std::uint16_t vendor_id) noexcept {
  switch (vendor_id) {
    case 0x12D1:  // Huawei / Honor (HDC / HiSuite / MTP)
    case 0x18D1:  // Google / Android
    case 0x04E8:  // Samsung
    case 0x2717:  // Xiaomi
    case 0x22D9:  // OPPO / Realme
    case 0x2A70:  // OnePlus
    case 0x2D95:  // vivo
    case 0x3511:  // Honor
    case 0x22B8:  // Motorola
    case 0x0FCE:  // Sony
    case 0x2970:  // ZUK / Lenovo mobile
    case 0x2A45:  // Meizu
    case 0x17EF:  // Lenovo
    case 0x0B05:  // ASUS
    case 0x19D2:  // ZTE
    case 0x0E8D:  // MediaTek Android
    case 0x05C6:  // Qualcomm Android
    case 0x1004:  // LG
    case 0x0BB4:  // HTC
    case 0x1949:  // Amazon
    case 0x2AE5:  // Fairphone
    case 0x29A9:  // Smartisan
      return true;
    default:
      return false;
  }
}

std::string aoa_device_id(const AoaIdentity& identity) {
  const std::string serial = trim(identity.serial);
  if (!serial.empty()) {
    return "usb:" + serial;
  }
  if (!identity.port_path.empty()) {
    return "usb:port:" + identity.port_path;
  }
  return "usb:" + hex_byte(identity.bus) + ":" + hex_byte(identity.address);
}

std::string aoa_display_name(const AoaIdentity& identity) {
  const std::string product = trim(identity.product);
  if (!product.empty()) {
    return product;
  }
  const std::string serial = trim(identity.serial);
  if (!serial.empty()) {
    return serial;
  }
  return "DeskMate device";
}

std::string aoa_identity_key(const AoaIdentity& identity) {
  if (!identity.port_path.empty()) {
    return "port:" + identity.port_path;
  }
  return aoa_device_id(identity);
}

bool select_bulk_endpoints(std::span<const EndpointDescriptorView> endpoints,
                           EndpointPair& out) {
  constexpr std::uint8_t kBulkMask = 0x03U;
  constexpr std::uint8_t kBulkType = 0x02U;
  constexpr std::uint8_t kDirectionMask = 0x80U;
  for (const auto& descriptor : endpoints) {
    if ((descriptor.attributes & kBulkMask) != kBulkType) {
      continue;
    }
    const std::uint8_t interface_number = descriptor.interface_number;
    int candidate_in = -1;
    int candidate_out = -1;
    for (const auto& candidate : endpoints) {
      if (candidate.interface_number != interface_number ||
          (candidate.attributes & kBulkMask) != kBulkType) {
        continue;
      }
      if ((candidate.address & kDirectionMask) != 0) {
        if (candidate_in < 0) {
          candidate_in = candidate.address;
        }
      } else if (candidate_out < 0) {
        candidate_out = candidate.address;
      }
    }
    if (candidate_in >= 0 && candidate_out >= 0) {
      out.interface_number = interface_number;
      out.endpoint_in = static_cast<std::uint8_t>(candidate_in);
      out.endpoint_out = static_cast<std::uint8_t>(candidate_out);
      return true;
    }
  }
  return false;
}

std::vector<std::uint8_t> encode_aoa_string(std::string_view text) {
  std::vector<std::uint8_t> bytes;
  bytes.reserve(text.size() + 1);
  for (const char ch : text) {
    bytes.push_back(static_cast<std::uint8_t>(ch));
  }
  bytes.push_back(0);
  return bytes;
}

std::string format_aoa_host_serial(std::string_view os_tag,
                                  std::string_view stable_machine_id) {
  const std::string trimmed_id = trim(std::string(stable_machine_id));
  if (trimmed_id.empty()) {
    return "";
  }
  const std::string trimmed_os = trim(std::string(os_tag));
  std::string normalized_os = "desktop";
  if (trimmed_os == "macos" || trimmed_os == "windows") {
    normalized_os = trimmed_os;
  }

  std::uint64_t hash = 14695981039346656037ULL;
  const auto mix_byte = [&](unsigned char ch) {
    hash ^= static_cast<std::uint64_t>(ch);
    hash *= 1099511628211ULL;
  };
  for (const char ch : normalized_os) {
    mix_byte(static_cast<unsigned char>(ch));
  }
  mix_byte(static_cast<unsigned char>(':'));
  for (const char ch : trimmed_id) {
    mix_byte(static_cast<unsigned char>(ch));
  }

  std::string hex;
  hex.reserve(16);
  for (int shift = 60; shift >= 0; shift -= 4) {
    constexpr char kHexDigits[] = "0123456789abcdef";
    hex.push_back(kHexDigits[(hash >> static_cast<unsigned>(shift)) & 0x0FULL]);
  }
  return "dm:v1:" + normalized_os + ":" + hex;
}

std::string format_aoa_host_description(std::string_view host_name) {
  std::string cleaned;
  cleaned.reserve(host_name.size());
  for (const char raw : host_name) {
    const unsigned char ch = static_cast<unsigned char>(raw);
    if (ch < 0x20U || ch == 0x7FU) {
      continue;
    }
    cleaned.push_back(static_cast<char>(ch));
  }
  cleaned = trim(std::move(cleaned));
  if (cleaned.empty()) {
    return "Wired extended display for HarmonyOS devices";
  }

  constexpr std::string_view kPrefix = "DeskMate · ";
  constexpr std::size_t kMaxDescriptionBytes = 96;
  const std::size_t max_name_bytes = kMaxDescriptionBytes - kPrefix.size();
  if (cleaned.size() > max_name_bytes) {
    std::size_t cut = max_name_bytes;
    while (cut > 0 &&
           (static_cast<unsigned char>(cleaned[cut]) & 0xC0U) == 0x80U) {
      --cut;
    }
    cleaned.resize(cut);
    cleaned = trim(std::move(cleaned));
  }
  if (cleaned.empty()) {
    return "Wired extended display for HarmonyOS devices";
  }
  return std::string(kPrefix) + cleaned;
}

}  // namespace deskmate::platform
