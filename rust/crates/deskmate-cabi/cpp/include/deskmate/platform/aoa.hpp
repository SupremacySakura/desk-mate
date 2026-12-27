#pragma once

#include "deskmate/detail/cabi_helpers.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::platform {

inline constexpr std::uint16_t kHdcVendorId = 0x12D1;
inline constexpr std::uint16_t kHdcProductId = 0x5000;
inline constexpr std::uint16_t kAccessoryVendorId = 0x18D1;
inline constexpr std::uint16_t kAccessoryProductIdMin = 0x2D00;
inline constexpr std::uint16_t kAccessoryProductIdMax = 0x2D05;

inline constexpr std::uint8_t kAoaGetProtocol = 51;
inline constexpr std::uint8_t kAoaSendString = 52;
inline constexpr std::uint8_t kAoaStart = 53;

inline constexpr std::uint8_t kAoaRegisterHid = 54;
inline constexpr std::uint8_t kAoaUnregisterHid = 55;
inline constexpr std::uint8_t kAoaSetHidReportDesc = 56;
inline constexpr std::uint8_t kAoaSendHidEvent = 57;
inline constexpr std::uint16_t kAoaMinHidProtocolVersion = 2;

[[nodiscard]] inline bool is_aoa_hid_protocol_supported(
    std::uint16_t protocol_version) noexcept {
  return dm_platform_is_aoa_hid_protocol_supported(protocol_version);
}

[[nodiscard]] inline bool is_aoa_accessory(std::uint16_t vendor_id,
                                           std::uint16_t product_id) noexcept {
  return dm_platform_is_aoa_accessory(vendor_id, product_id);
}

[[nodiscard]] inline bool is_aoa_hdc_candidate(
    std::uint16_t vendor_id, std::uint16_t product_id) noexcept {
  return dm_platform_is_aoa_hdc_candidate(vendor_id, product_id);
}

[[nodiscard]] inline bool is_known_mobile_vendor(
    std::uint16_t vendor_id) noexcept {
  return dm_platform_is_known_mobile_vendor(vendor_id);
}

struct AoaIdentity {
  std::uint8_t bus{};
  std::uint8_t address{};
  std::string port_path;
  std::string serial;
  std::string manufacturer;
  std::string product;
};

namespace detail {
[[nodiscard]] inline DmAoaIdentity to_c_aoa_id(const AoaIdentity& id) noexcept {
  return DmAoaIdentity{id.bus, id.address,
                       cabi_detail::to_slice(id.port_path),
                       cabi_detail::to_slice(id.serial),
                       cabi_detail::to_slice(id.manufacturer),
                       cabi_detail::to_slice(id.product)};
}
}  // namespace detail

[[nodiscard]] inline std::string aoa_device_id(const AoaIdentity& identity) {
  const DmAoaIdentity c = detail::to_c_aoa_id(identity);
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_aoa_device_id(&c, &out.buf);
  return out.to_string();
}

[[nodiscard]] inline std::string aoa_display_name(const AoaIdentity& identity) {
  const DmAoaIdentity c = detail::to_c_aoa_id(identity);
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_aoa_display_name(&c, &out.buf);
  return out.to_string();
}

[[nodiscard]] inline std::string aoa_identity_key(const AoaIdentity& identity) {
  const DmAoaIdentity c = detail::to_c_aoa_id(identity);
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_aoa_identity_key(&c, &out.buf);
  return out.to_string();
}

struct EndpointPair {
  std::uint8_t interface_number{};
  std::uint8_t endpoint_in{};
  std::uint8_t endpoint_out{};
};

struct EndpointDescriptorView {
  std::uint8_t interface_number{};
  std::uint8_t attributes{};
  std::uint8_t address{};
};

[[nodiscard]] inline bool select_bulk_endpoints(
    std::span<const EndpointDescriptorView> endpoints, EndpointPair& out) {
  std::vector<DmEndpointDescriptorView> views;
  views.reserve(endpoints.size());
  for (const auto& e : endpoints) {
    views.push_back(
        DmEndpointDescriptorView{e.interface_number, e.attributes, e.address});
  }
  DmEndpointPair pair{};
  if (!dm_platform_select_bulk_endpoints(
          views.empty() ? nullptr : views.data(), views.size(), &pair)) {
    return false;
  }
  out = EndpointPair{pair.interface_number, pair.endpoint_in, pair.endpoint_out};
  return true;
}

[[nodiscard]] inline std::vector<std::uint8_t> encode_aoa_string(
    std::string_view text) {
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_encode_aoa_string(cabi_detail::to_slice(text), &out.buf);
  return out.to_vector();
}

[[nodiscard]] inline std::string format_aoa_host_serial(
    std::string_view os_tag, std::string_view stable_machine_id) {
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_format_aoa_host_serial(cabi_detail::to_slice(os_tag),
                                           cabi_detail::to_slice(stable_machine_id),
                                           &out.buf);
  return out.to_string();
}

[[nodiscard]] inline std::string format_aoa_host_description(
    std::string_view host_name) {
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_format_aoa_host_description(cabi_detail::to_slice(host_name),
                                                &out.buf);
  return out.to_string();
}

}  // namespace deskmate::platform
