#pragma once

#include "deskmate/detail/cabi_helpers.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace deskmate::platform {

struct NalUnit {
  std::size_t offset{};
  std::size_t size{};
};

[[nodiscard]] inline bool looks_like_annex_b(
    std::span<const std::uint8_t> bytes) {
  return dm_platform_looks_like_annex_b(cabi_detail::to_slice(bytes));
}

[[nodiscard]] inline std::vector<NalUnit> split_annex_b(
    std::span<const std::uint8_t> bytes) {
  std::vector<NalUnit> out;
  auto cb = [](void* ctx, DmNalUnit u) {
    static_cast<std::vector<NalUnit>*>(ctx)->push_back(
        NalUnit{u.offset, u.size});
  };
  dm_platform_split_annex_b(cabi_detail::to_slice(bytes), &out, cb);
  return out;
}

[[nodiscard]] inline std::vector<std::uint8_t> collect_parameter_sets(
    std::span<const std::uint8_t> annex_b, bool hevc) {
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_collect_parameter_sets(cabi_detail::to_slice(annex_b), hevc,
                                           &out.buf);
  return out.to_vector();
}

[[nodiscard]] inline std::vector<std::uint8_t> to_annex_b(
    std::span<const std::uint8_t> bytes, bool hevc) {
  cabi_detail::OwnedBytesGuard out;
  (void)dm_platform_to_annex_b(cabi_detail::to_slice(bytes), hevc, &out.buf);
  return out.to_vector();
}

[[nodiscard]] inline bool is_parameter_set(std::uint8_t nal_header, bool hevc) {
  return dm_platform_is_parameter_set(nal_header, hevc);
}

[[nodiscard]] inline bool is_keyframe_nal(std::uint8_t nal_header, bool hevc) {
  return dm_platform_is_keyframe_nal(nal_header, hevc);
}

}  // namespace deskmate::platform
