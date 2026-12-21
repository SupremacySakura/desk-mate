#pragma once

#include <cstdint>
#include <string>

namespace deskmate::android::qr {

// Decodes a QR code (ISO/IEC 18004, Versions 1..16, ECC L/M/Q/H) from an
// 8-bit grayscale luma image buffer. Returns the decoded payload string, or an
// empty string if no valid QR code was detected.
std::string decode_qr_luma(const std::uint8_t* luma, int width, int height,
                           int row_stride);

}  // namespace deskmate::android::qr
