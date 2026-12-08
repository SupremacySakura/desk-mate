#pragma once

#include <cstdint>
#include <vector>

namespace deskmate::windows {

// Converts a BGRA (sRGB, full-range 0-255) desktop frame into NV12 using the
// BT.709 limited-range ("studio") matrix that the Windows Host advertises in
// the encoded VUI: Y in [16, 235], U/V in [16, 240]. The CPU fallback path and
// the D3D11 VideoProcessor path must produce identical colour, otherwise a
// capture that drops from GPU to CPU shifts brightness/contrast.
void convert_bgra_to_nv12_bt709_limited(const std::uint8_t* src,
                                        int src_pitch, int src_w, int src_h,
                                        int dst_w, int dst_h,
                                        std::vector<std::uint8_t>& dst);

}  // namespace deskmate::windows
