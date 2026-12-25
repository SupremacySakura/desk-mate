#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace deskmate::android::jni_helpers {

inline constexpr std::int32_t kMaxQrWidth = 16384;
inline constexpr std::int32_t kMaxQrHeight = 16384;
inline constexpr std::int32_t kMaxQrRowStride = 32768;

// Decodes standard UTF-8 (including 4-byte supplementary code points and
// embedded NUL bytes) into UTF-16 suitable for JNIEnv::NewString.
// Overlong encodings, UTF-16 surrogate code points, out-of-range code points,
// and malformed/truncated byte sequences are replaced with U+FFFD.
inline std::u16string utf8_to_utf16(std::string_view utf8) {
  std::u16string out;
  out.reserve(utf8.size());

  const std::size_t n = utf8.size();
  std::size_t i = 0;
  auto is_cont = [&](std::size_t idx) -> bool {
    return idx < n &&
           (static_cast<std::uint8_t>(utf8[idx]) & 0xC0U) == 0x80U;
  };
  auto append_cp = [&](std::uint32_t cp) {
    if (cp <= 0xFFFFU) {
      out.push_back(static_cast<char16_t>(cp));
    } else {
      const std::uint32_t adj = cp - 0x10000U;
      out.push_back(static_cast<char16_t>(0xD800U | (adj >> 10U)));
      out.push_back(static_cast<char16_t>(0xDC00U | (adj & 0x3FFU)));
    }
  };

  while (i < n) {
    const std::uint8_t b0 = static_cast<std::uint8_t>(utf8[i]);
    if (b0 < 0x80U) {
      out.push_back(static_cast<char16_t>(b0));
      ++i;
      continue;
    }
    if (b0 >= 0xC2U && b0 <= 0xDFU) {
      if (is_cont(i + 1)) {
        const std::uint8_t b1 = static_cast<std::uint8_t>(utf8[i + 1]);
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0) & 0x1FU) << 6U) |
            (static_cast<std::uint32_t>(b1) & 0x3FU);
        append_cp(cp);
        i += 2;
      } else {
        out.push_back(static_cast<char16_t>(0xFFFD));
        ++i;
      }
      continue;
    }
    if (b0 >= 0xE0U && b0 <= 0xEFU) {
      if (is_cont(i + 1) && is_cont(i + 2)) {
        const std::uint8_t b1 = static_cast<std::uint8_t>(utf8[i + 1]);
        const std::uint8_t b2 = static_cast<std::uint8_t>(utf8[i + 2]);
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0) & 0x0FU) << 12U) |
            ((static_cast<std::uint32_t>(b1) & 0x3FU) << 6U) |
            (static_cast<std::uint32_t>(b2) & 0x3FU);
        const bool overlong = (cp < 0x0800U);
        const bool surrogate = (cp >= 0xD800U && cp <= 0xDFFFU);
        if (!overlong && !surrogate) {
          append_cp(cp);
          i += 3;
          continue;
        }
      }
      out.push_back(static_cast<char16_t>(0xFFFD));
      ++i;
      continue;
    }
    if (b0 >= 0xF0U && b0 <= 0xF4U) {
      if (is_cont(i + 1) && is_cont(i + 2) && is_cont(i + 3)) {
        const std::uint8_t b1 = static_cast<std::uint8_t>(utf8[i + 1]);
        const std::uint8_t b2 = static_cast<std::uint8_t>(utf8[i + 2]);
        const std::uint8_t b3 = static_cast<std::uint8_t>(utf8[i + 3]);
        const std::uint32_t cp =
            ((static_cast<std::uint32_t>(b0) & 0x07U) << 18U) |
            ((static_cast<std::uint32_t>(b1) & 0x3FU) << 12U) |
            ((static_cast<std::uint32_t>(b2) & 0x3FU) << 6U) |
            (static_cast<std::uint32_t>(b3) & 0x3FU);
        if (cp >= 0x10000U && cp <= 0x10FFFFU) {
          append_cp(cp);
          i += 4;
          continue;
        }
      }
      out.push_back(static_cast<char16_t>(0xFFFD));
      ++i;
      continue;
    }
    // Invalid lead byte (0x80..0xC1, 0xF5..0xFF).
    out.push_back(static_cast<char16_t>(0xFFFD));
    ++i;
  }

  return out;
}

inline bool validate_qr_luma_bounds(std::int32_t width, std::int32_t height,
                                    std::int32_t row_stride,
                                    std::int64_t buffer_len) {
  if (width < 21 || height < 21 || row_stride < width ||
      width > kMaxQrWidth || height > kMaxQrHeight ||
      row_stride > kMaxQrRowStride || buffer_len < 0) {
    return false;
  }
  const std::int64_t required =
      static_cast<std::int64_t>(height - 1) *
          static_cast<std::int64_t>(row_stride) +
      static_cast<std::int64_t>(width);
  return buffer_len >= required;
}

}  // namespace deskmate::android::jni_helpers
