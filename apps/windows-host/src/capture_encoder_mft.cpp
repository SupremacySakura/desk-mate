#include "capture_encoder_internal.hpp"
#include "deskmate/windows/color_convert.hpp"

#include <algorithm>
#include <cctype>
#include <numeric>
#include <string_view>

namespace deskmate::windows {
namespace {

constexpr std::uint32_t kVendorIntel = 0x8086U;
constexpr std::uint32_t kVendorNvidia = 0x10DEU;
constexpr std::uint32_t kVendorAmd = 0x1002U;
constexpr std::uint32_t kVendorAmdAlt = 0x1022U;
constexpr std::uint32_t kVendorMicrosoft = 0x1414U;

std::string to_lower_ascii(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (unsigned char ch : text) {
    out.push_back(static_cast<char>(std::tolower(ch)));
  }
  return out;
}

std::uint32_t normalize_gpu_vendor_id(std::uint32_t vendor_id) noexcept {
  if (vendor_id == kVendorAmdAlt) {
    return kVendorAmd;
  }
  return vendor_id;
}

bool is_known_hardware_gpu_vendor(std::uint32_t vendor_id) noexcept {
  const std::uint32_t v = normalize_gpu_vendor_id(vendor_id);
  return v == kVendorIntel || v == kVendorNvidia || v == kVendorAmd;
}

std::uint32_t parse_vendor_id_attr(std::string_view attr) noexcept {
  const std::string lower = to_lower_ascii(attr);
  std::size_t pos = lower.find("ven_");
  if (pos != std::string::npos) {
    pos += 4U;
  } else {
    pos = lower.find("0x");
    if (pos != std::string::npos) {
      pos += 2U;
    } else {
      pos = 0U;
    }
  }
  std::uint32_t value = 0;
  std::size_t digits = 0;
  while (pos < lower.size() && digits < 8U) {
    const char c = lower[pos++];
    std::uint32_t nibble = 0;
    if (c >= '0' && c <= '9') {
      nibble = static_cast<std::uint32_t>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      nibble = static_cast<std::uint32_t>(10 + (c - 'a'));
    } else {
      break;
    }
    value = (value << 4U) | nibble;
    ++digits;
  }
  return digits >= 4U ? normalize_gpu_vendor_id(value) : 0U;
}

}  // namespace

std::uint32_t infer_mft_vendor_id(const MftCandidateInfo& info) noexcept {
  if (!info.vendor_id_attr.empty()) {
    if (const std::uint32_t parsed = parse_vendor_id_attr(info.vendor_id_attr);
        parsed != 0U) {
      return parsed;
    }
  }
  const std::string name = to_lower_ascii(info.friendly_name);
  if (name.find("intel") != std::string::npos ||
      name.find("qsv") != std::string::npos) {
    return kVendorIntel;
  }
  if (name.find("nvidia") != std::string::npos ||
      name.find("nvenc") != std::string::npos) {
    return kVendorNvidia;
  }
  if (name.find("amd") != std::string::npos ||
      name.find("radeon") != std::string::npos ||
      name.find("amf") != std::string::npos) {
    return kVendorAmd;
  }
  return 0U;
}

bool is_mft_cross_vendor_mismatch(std::uint32_t adapter_vendor_id,
                                  const MftCandidateInfo& mft) noexcept {
  const std::uint32_t adapter_v = normalize_gpu_vendor_id(adapter_vendor_id);
  const std::uint32_t mft_v = infer_mft_vendor_id(mft);
  if (adapter_v == kVendorMicrosoft) {
    return false;
  }
  return is_known_hardware_gpu_vendor(adapter_v) &&
         is_known_hardware_gpu_vendor(mft_v) && adapter_v != mft_v;
}

std::vector<std::size_t> order_mft_candidate_indices(
    std::uint32_t adapter_vendor_id, bool has_adapter_luid,
    std::uint64_t adapter_luid,
    const std::vector<MftCandidateInfo>& candidates) {
  std::vector<std::size_t> indices(candidates.size());
  std::iota(indices.begin(), indices.end(), std::size_t{0});
  const std::uint32_t adapter_v = normalize_gpu_vendor_id(adapter_vendor_id);
  auto rank = [&](std::size_t idx) -> int {
    const auto& c = candidates[idx];
    if (has_adapter_luid && c.has_adapter_luid &&
        c.adapter_luid == adapter_luid) {
      return 3;
    }
    const std::uint32_t mft_v = infer_mft_vendor_id(c);
    if (is_known_hardware_gpu_vendor(adapter_v) && mft_v == adapter_v) {
      return 2;
    }
    if (is_mft_cross_vendor_mismatch(adapter_vendor_id, c)) {
      return 0;
    }
    return 1;
  };
  std::stable_sort(indices.begin(), indices.end(),
                   [&](std::size_t a, std::size_t b) {
                     return rank(a) > rank(b);
                   });
  return indices;
}

std::vector<MftActivationAttempt> plan_mft_activation_attempts(
    bool d3d_manager_available, bool p010_input, bool cross_vendor_mismatch) {
  std::vector<MftActivationAttempt> attempts;
  if (p010_input) {
    if (!d3d_manager_available || cross_vendor_mismatch) {
      return attempts;
    }
    attempts.push_back({true, true, "d3d11+pre-codecapi"});
    attempts.push_back({true, false, "d3d11-post-codecapi"});
    return attempts;
  }
  if (d3d_manager_available && !cross_vendor_mismatch) {
    attempts.push_back({true, true, "d3d11+pre-codecapi"});
    attempts.push_back({true, false, "d3d11-post-codecapi"});
    attempts.push_back({false, false, "cpu-nv12-post-codecapi"});
    return attempts;
  }
  if (cross_vendor_mismatch) {
    // Never attach a mismatched GPU's D3D11 device manager to a cross-vendor
    // hardware MFT (which causes MF_E_UNSUPPORTED_D3D_TYPE / 0xC00D6D76).
    attempts.push_back({false, false, "cpu-nv12-post-codecapi"});
    attempts.push_back({false, true, "cpu-nv12+pre-codecapi"});
    return attempts;
  }
  attempts.push_back({false, true, "cpu-nv12+pre-codecapi"});
  attempts.push_back({false, false, "cpu-nv12-post-codecapi"});
  return attempts;
}

}  // namespace deskmate::windows

#ifdef _WIN32

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <mutex>

namespace deskmate::windows {

namespace capture_detail {

using Microsoft::WRL::ComPtr;

namespace {

// Every media type the host produces is limited-range (studio swing).
// HDR10 PQ uses BT.2020 primaries / ST.2084 transfer / BT.2020-10 matrix;
// SDR (8-bit or 10-bit) uses BT.709 transfer & matrix with Display P3 or BT.709
// primaries.
constexpr UINT32 kVideoNominalRange16_235 = MFNominalRange_16_235;
constexpr UINT32 kVideoTransferMatrixBt709 = MFVideoTransferMatrix_BT709;
constexpr UINT32 kVideoPrimariesBt709 = MFVideoPrimaries_BT709;
constexpr UINT32 kVideoTransFunc709 = MFVideoTransFunc_709;

void set_limited_color_attributes(IMFMediaType* type, bool display_p3,
                                  bool hdr10_pq = false) {
  type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, kVideoNominalRange16_235);
  if (hdr10_pq) {
    type->SetUINT32(MF_MT_YUV_MATRIX, kMfVideoTransferMatrixBt2020_10);
    type->SetUINT32(MF_MT_VIDEO_PRIMARIES, kMfVideoPrimariesBt2020);
    type->SetUINT32(MF_MT_TRANSFER_FUNCTION, kMfVideoTransFunc2084);
  } else {
    type->SetUINT32(MF_MT_YUV_MATRIX, kVideoTransferMatrixBt709);
    type->SetUINT32(MF_MT_VIDEO_PRIMARIES,
                    display_p3 ? kMfVideoPrimariesDciP3 : kVideoPrimariesBt709);
    type->SetUINT32(MF_MT_TRANSFER_FUNCTION, kVideoTransFunc709);
  }
}

// Some vendor MFTs reject media types carrying extended colour metadata on
// SetOutputType / SetInputType even though the NV12/P010 pixel layout is
// identical. Clearing just the optional colour keys keeps encoder startup
// working; for HDR10 callers inspect color_meta_accepted_out so they never
// silently claim BT.2020/PQ when the MFT rejected VUI metadata.
void clear_color_attributes(IMFMediaType* type) {
  type->DeleteItem(MF_MT_VIDEO_NOMINAL_RANGE);
  type->DeleteItem(MF_MT_YUV_MATRIX);
  type->DeleteItem(MF_MT_VIDEO_PRIMARIES);
  type->DeleteItem(MF_MT_TRANSFER_FUNCTION);
}

void log_color_attribute_fallback(const char* direction, HRESULT hr) {
  std::fprintf(stderr,
               "[capture] %s SetType with limited colour metadata "
               "failed (%s); retrying fallback\n",
               direction, hex_hr(hr).c_str());
  std::fflush(stderr);
}

}  // namespace

bool try_configure_mft_types(
    IMFTransform* encoder, int width, int height, double requested_fps,
    bool hevc, UINT32 bitrate, double& chosen_fps_out, HRESULT& last_out_hr,
    HRESULT& last_in_hr, bool target_display_p3, bool* p3_accepted_out,
    bool p010_input, deskmate::protocol::DynamicRangeMode dynamic_range_mode,
    bool* color_meta_accepted_out) {
  if (p3_accepted_out != nullptr) {
    *p3_accepted_out = false;
  }
  if (color_meta_accepted_out != nullptr) {
    *color_meta_accepted_out = false;
  }
  if (p010_input && !hevc) {
    last_out_hr = E_INVALIDARG;
    last_in_hr = E_INVALIDARG;
    return false;
  }
  const bool hdr10_pq =
      p010_input &&
      dynamic_range_mode == deskmate::protocol::DynamicRangeMode::Hdr10Pq;
  const bool effective_target_p3 = !hdr10_pq && target_display_p3;
  const GUID input_subtype =
      p010_input ? kMfVideoFormatP010 : MFVideoFormat_NV12;

  double fps_candidates[5]{std::clamp(requested_fps, 1.0, 240.0), 0.0, 0.0, 0.0,
                           0.0};
  std::size_t fps_count = 1;
  if (requested_fps > 120.5) {
    fps_candidates[fps_count++] = 120.0;
  }
  if (requested_fps > 90.5) {
    fps_candidates[fps_count++] = 90.0;
  }
  if (requested_fps > 60.5) {
    fps_candidates[fps_count++] = 60.0;
  }
  if (requested_fps > 30.5) {
    fps_candidates[fps_count++] = 30.0;
  }

  const UINT32 profiles_h264[3] = {77U /*Main*/, 100U /*High*/, 0U};
  const UINT32 profiles_hevc_8bit[2] = {1U /*Main*/, 0U};
  const UINT32 profiles_hevc_main10[1] = {kHevcProfileMain10};
  const UINT32* profiles =
      hevc ? (p010_input ? profiles_hevc_main10 : profiles_hevc_8bit)
           : profiles_h264;
  const std::size_t profile_count = hevc ? (p010_input ? 1U : 2U) : 3U;

  last_out_hr = E_FAIL;
  last_in_hr = E_FAIL;

  for (std::size_t fi = 0; fi < fps_count; ++fi) {
    const double fps = std::max(1.0, fps_candidates[fi]);
    const bool is_fractional = std::abs(fps - std::round(fps)) > 0.005;
    const UINT32 fps_num = is_fractional
                               ? static_cast<UINT32>(std::llround(fps * 1000.0))
                               : static_cast<UINT32>(std::llround(fps));
    const UINT32 fps_den = is_fractional ? 1000U : 1U;
    for (std::size_t pi = 0; pi < profile_count; ++pi) {
      ComPtr<IMFMediaType> output;
      if (FAILED(MFCreateMediaType(&output)) || output == nullptr) {
        continue;
      }
      output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
      output->SetGUID(MF_MT_SUBTYPE,
                      hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264);
      output->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
      output->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
      if (profiles[pi] != 0U) {
        output->SetUINT32(kMfMtMpeg2Profile, profiles[pi]);
      }
      MFSetAttributeSize(output.Get(), MF_MT_FRAME_SIZE,
                         static_cast<UINT32>(width),
                         static_cast<UINT32>(height));
      MFSetAttributeRatio(output.Get(), MF_MT_FRAME_RATE, fps_num, fps_den);
      MFSetAttributeRatio(output.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

      bool output_p3_ok = effective_target_p3;
      bool output_color_meta_ok = true;
      set_limited_color_attributes(output.Get(), output_p3_ok, hdr10_pq);
      last_out_hr = encoder->SetOutputType(0, output.Get(), 0);
      if (FAILED(last_out_hr) && output_p3_ok) {
        log_color_attribute_fallback("output(P3)", last_out_hr);
        output_p3_ok = false;
        set_limited_color_attributes(output.Get(), false, false);
        last_out_hr = encoder->SetOutputType(0, output.Get(), 0);
      }
      if (FAILED(last_out_hr)) {
        log_color_attribute_fallback(hdr10_pq ? "output(HDR10)" : "output",
                                     last_out_hr);
        output_color_meta_ok = false;
        clear_color_attributes(output.Get());
        last_out_hr = encoder->SetOutputType(0, output.Get(), 0);
      }
      if (FAILED(last_out_hr)) {
        continue;
      }

      // Configure matching input type (P010 for Main10, NV12 for 8-bit).
      ComPtr<IMFMediaType> input;
      if (SUCCEEDED(MFCreateMediaType(&input)) && input != nullptr) {
        input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        input->SetGUID(MF_MT_SUBTYPE, input_subtype);
        input->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(input.Get(), MF_MT_FRAME_SIZE,
                           static_cast<UINT32>(width),
                           static_cast<UINT32>(height));
        MFSetAttributeRatio(input.Get(), MF_MT_FRAME_RATE, fps_num, fps_den);
        MFSetAttributeRatio(input.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        bool input_p3_ok = output_p3_ok;
        bool input_color_meta_ok = output_color_meta_ok;
        if (input_color_meta_ok) {
          set_limited_color_attributes(input.Get(), input_p3_ok, hdr10_pq);
        }
        last_in_hr = encoder->SetInputType(0, input.Get(), 0);
        if (FAILED(last_in_hr) && input_p3_ok) {
          log_color_attribute_fallback("input(P3)", last_in_hr);
          input_p3_ok = false;
          set_limited_color_attributes(input.Get(), false, false);
          last_in_hr = encoder->SetInputType(0, input.Get(), 0);
        }
        if (FAILED(last_in_hr) && input_color_meta_ok) {
          log_color_attribute_fallback(hdr10_pq ? "input(HDR10)" : "input",
                                       last_in_hr);
          input_color_meta_ok = false;
          clear_color_attributes(input.Get());
          last_in_hr = encoder->SetInputType(0, input.Get(), 0);
        }
        if (SUCCEEDED(last_in_hr)) {
          chosen_fps_out = fps;
          if (p3_accepted_out != nullptr) {
            *p3_accepted_out = output_p3_ok && input_p3_ok;
          }
          if (color_meta_accepted_out != nullptr) {
            *color_meta_accepted_out =
                output_color_meta_ok && input_color_meta_ok;
          }
          return true;
        }
      }

      for (DWORD type_idx = 0;; ++type_idx) {
        ComPtr<IMFMediaType> avail;
        const HRESULT enum_hr =
            encoder->GetInputAvailableType(0, type_idx, &avail);
        if (FAILED(enum_hr) || avail == nullptr) {
          break;
        }
        GUID subtype = GUID_NULL;
        if (FAILED(avail->GetGUID(MF_MT_SUBTYPE, &subtype)) ||
            subtype != input_subtype) {
          continue;
        }
        const int max_passes =
            hdr10_pq ? (output_color_meta_ok ? 2 : 1)
                     : (output_p3_ok ? 3 : 2);
        for (int pass = 0; pass < max_passes; ++pass) {
          ComPtr<IMFMediaType> candidate;
          if (FAILED(MFCreateMediaType(&candidate)) || candidate == nullptr) {
            break;
          }
          if (FAILED(avail->CopyAllItems(candidate.Get()))) {
            break;
          }
          candidate->SetUINT32(MF_MT_INTERLACE_MODE,
                               MFVideoInterlace_Progressive);
          MFSetAttributeSize(candidate.Get(), MF_MT_FRAME_SIZE,
                             static_cast<UINT32>(width),
                             static_cast<UINT32>(height));
          MFSetAttributeRatio(candidate.Get(), MF_MT_FRAME_RATE, fps_num,
                              fps_den);
          MFSetAttributeRatio(candidate.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
          bool pass_p3 = false;
          bool pass_color_meta = false;
          if (hdr10_pq) {
            if (output_color_meta_ok && pass == 0) {
              pass_color_meta = true;
              set_limited_color_attributes(candidate.Get(), false, true);
            } else {
              clear_color_attributes(candidate.Get());
            }
          } else if (output_p3_ok && pass == 0) {
            pass_p3 = true;
            pass_color_meta = true;
            set_limited_color_attributes(candidate.Get(), true, false);
          } else if (pass < max_passes - 1) {
            pass_color_meta = true;
            set_limited_color_attributes(candidate.Get(), false, false);
          } else {
            clear_color_attributes(candidate.Get());
          }
          last_in_hr = encoder->SetInputType(0, candidate.Get(), 0);
          if (SUCCEEDED(last_in_hr)) {
            chosen_fps_out = fps;
            if (p3_accepted_out != nullptr) {
              *p3_accepted_out = output_p3_ok && pass_p3;
            }
            if (color_meta_accepted_out != nullptr) {
              *color_meta_accepted_out =
                  output_color_meta_ok && pass_color_meta;
            }
            return true;
          }
          if (pass == 0) {
            log_color_attribute_fallback(hdr10_pq ? "input(HDR10)" : "input",
                                         last_in_hr);
          }
        }
      }
    }
  }
  return false;
}

std::string wide_to_utf8(const wchar_t* text) {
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

std::wstring utf8_to_wide(const std::string& text) {
  if (text.empty()) {
    return {};
  }
  const int needed =
      MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
  if (needed <= 1) {
    return {};
  }
  std::wstring out(static_cast<std::size_t>(needed - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, out.data(), needed);
  return out;
}

std::uint32_t stable_display_id(const std::string& device_name,
                                std::uint32_t fallback) {
  if (device_name.empty()) {
    return fallback;
  }
  std::uint32_t hash = 2166136261U;
  for (unsigned char ch : device_name) {
    hash ^= ch;
    hash *= 16777619U;
  }
  return hash == 0 ? fallback : hash;
}

std::string hex_hr(HRESULT hr) {
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "0x%08lX", static_cast<unsigned long>(hr));
  return std::string(buf);
}

void disable_thread_power_throttling() {
  struct ThreadPowerThrottling {
    ULONG version;
    ULONG control_mask;
    ULONG state_mask;
  };
  using SetThreadInfoFn = BOOL(WINAPI*)(HANDLE, UINT, PVOID, ULONG);
  static const auto set_thread_info = reinterpret_cast<SetThreadInfoFn>(
      GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadInformation"));
  if (set_thread_info == nullptr) {
    return;
  }
  // ThreadPowerThrottling (3), THREAD_POWER_THROTTLING_EXECUTION_SPEED (0x1).
  ThreadPowerThrottling state{1U, 0x1U, 0U};
  (void)set_thread_info(GetCurrentThread(), 3U, &state, sizeof(state));
}

void convert_bgra_to_nv12(const std::uint8_t* src, int src_pitch, int src_w,
                          int src_h, int dst_w, int dst_h,
                          std::vector<std::uint8_t>& dst) {
  // BT.709 limited range, identical to the GPU VideoProcessor output and the
  // VUI advertised on the MFT media types.
  convert_bgra_to_nv12_bt709_limited(src, src_pitch, src_w, src_h, dst_w,
                                     dst_h, dst);
}

bool is_standard_system_cursor(HCURSOR cursor) {
  if (cursor == nullptr) {
    return false;
  }
  static const HCURSOR kStdCursors[] = {
      LoadCursorW(nullptr, IDC_ARROW),
      LoadCursorW(nullptr, IDC_IBEAM),
      LoadCursorW(nullptr, IDC_WAIT),
      LoadCursorW(nullptr, IDC_CROSS),
      LoadCursorW(nullptr, IDC_UPARROW),
      LoadCursorW(nullptr, IDC_SIZENWSE),
      LoadCursorW(nullptr, IDC_SIZENESW),
      LoadCursorW(nullptr, IDC_SIZEWE),
      LoadCursorW(nullptr, IDC_SIZENS),
      LoadCursorW(nullptr, IDC_SIZEALL),
      LoadCursorW(nullptr, IDC_NO),
      LoadCursorW(nullptr, IDC_HAND),
      LoadCursorW(nullptr, IDC_APPSTARTING),
  };
  for (HCURSOR std_cur : kStdCursors) {
    if (std_cur != nullptr && cursor == std_cur) {
      return true;
    }
  }
  return false;
}

void build_fallback_arrow_premul(std::vector<std::uint32_t>& premul, int size,
                                 float dpi_scale) {
  premul.assign(static_cast<std::size_t>(size) * size, 0U);
  static constexpr const char* kShape[] = {
      "X...........",
      "XX..........",
      "XWX.........",
      "XWWX........",
      "XWWWX.......",
      "XWWWWX......",
      "XWWWWWX.....",
      "XWWWWWWX....",
      "XWWWWWWWX...",
      "XWWWWWWWWX..",
      "XWWWWWXXXXX.",
      "XWWXWWX.....",
      "XWX.XWWX....",
      "XX..XWWX....",
      "X....XWWX...",
      ".....XWWX...",
      "......XX....",
  };
  constexpr int kRows = static_cast<int>(std::size(kShape));
  constexpr int kCols = 12;
  const float scale = std::clamp(dpi_scale, 0.5F, 5.0F);
  const int out_h =
      std::min(size, std::max(1, static_cast<int>(std::lround(kRows * scale))));
  const int out_w =
      std::min(size, std::max(1, static_cast<int>(std::lround(kCols * scale))));
  for (int y = 0; y < out_h; ++y) {
    const int sy = std::clamp(
        static_cast<int>(std::floor(static_cast<float>(y) / scale)), 0,
        kRows - 1);
    const char* row = kShape[sy];
    for (int x = 0; x < out_w; ++x) {
      const int sx = std::clamp(
          static_cast<int>(std::floor(static_cast<float>(x) / scale)), 0,
          kCols - 1);
      if (row[sx] == 'X') {
        premul[static_cast<std::size_t>(y) * size + x] =
            (255U << 24U) | (20U << 16U) | (20U << 8U) | 20U;
      } else if (row[sx] == 'W') {
        premul[static_cast<std::size_t>(y) * size + x] =
            (255U << 24U) | (255U << 16U) | (255U << 8U) | 255U;
      }
    }
  }
}

bool ensure_media_foundation_started() {
  static std::mutex s_mf_mutex;
  static bool s_mf_started = false;
  std::lock_guard<std::mutex> lock(s_mf_mutex);
  if (s_mf_started) {
    return true;
  }
  const HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
  if (FAILED(hr)) {
    return false;
  }
  s_mf_started = true;
  return true;
}

}  // namespace capture_detail

bool probe_hevc_encoder_available() {
  using Microsoft::WRL::ComPtr;
  if (!capture_detail::ensure_media_foundation_started()) {
    return false;
  }
  MFT_REGISTER_TYPE_INFO input_type{MFMediaType_Video, MFVideoFormat_NV12};
  MFT_REGISTER_TYPE_INFO output_type{MFMediaType_Video, MFVideoFormat_HEVC};
  IMFActivate** activates = nullptr;
  UINT32 count = 0;
  const UINT32 flags = MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SYNCMFT |
                       MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER;
  const HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags, &input_type,
                               &output_type, &activates, &count);
  bool available = false;
  if (SUCCEEDED(hr) && count > 0 && activates != nullptr) {
    for (UINT32 i = 0; i < count; ++i) {
      if (!available) {
        ComPtr<IMFTransform> mft;
        if (SUCCEEDED(activates[i]->ActivateObject(IID_PPV_ARGS(&mft))) &&
            mft != nullptr) {
          ComPtr<IMFAttributes> attrs;
          UINT32 async_flag = 0;
          bool unlock_ok = true;
          if (SUCCEEDED(mft->GetAttributes(&attrs)) && attrs != nullptr &&
              SUCCEEDED(attrs->GetUINT32(MF_TRANSFORM_ASYNC, &async_flag)) &&
              async_flag != 0) {
            unlock_ok =
                SUCCEEDED(attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE));
          }
          if (unlock_ok) {
            double chosen_fps = 60.0;
            HRESULT out_hr = E_FAIL;
            HRESULT in_hr = E_FAIL;
            available = capture_detail::try_configure_mft_types(
                mft.Get(), 1920, 1080, 60.0, true, 8'000'000U, chosen_fps,
                out_hr, in_hr);
          }
          mft.Reset();
          activates[i]->ShutdownObject();
        }
      }
      activates[i]->Release();
    }
    CoTaskMemFree(activates);
  }
  return available;
}

bool probe_hevc_main10_hardware_available() {
  using Microsoft::WRL::ComPtr;
  if (!capture_detail::ensure_media_foundation_started()) {
    return false;
  }
  bool available = false;
  {
    // Create a lightweight D3D11 device + IMFDXGIDeviceManager so D3D11-aware
    // hardware HEVC Main10 MFTs accept P010 configuration during probing.
    ComPtr<ID3D11Device> d3d_device;
    ComPtr<ID3D11DeviceContext> d3d_context;
    ComPtr<IMFDXGIDeviceManager> dxgi_manager;
    UINT reset_token = 0;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1,
                                        D3D_FEATURE_LEVEL_11_0};
    const HRESULT dev_hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
        &d3d_device, nullptr, &d3d_context);
    if (SUCCEEDED(dev_hr) && d3d_device != nullptr) {
      ComPtr<ID3D10Multithread> mt;
      if (SUCCEEDED(d3d_device.As(&mt)) && mt != nullptr) {
        mt->SetMultithreadProtected(TRUE);
      }
      if (SUCCEEDED(MFCreateDXGIDeviceManager(&reset_token, &dxgi_manager)) &&
          dxgi_manager != nullptr) {
        if (FAILED(dxgi_manager->ResetDevice(d3d_device.Get(), reset_token))) {
          dxgi_manager.Reset();
        }
      }
    }

    MFT_REGISTER_TYPE_INFO input_type{MFMediaType_Video,
                                      capture_detail::kMfVideoFormatP010};
    MFT_REGISTER_TYPE_INFO output_type{MFMediaType_Video, MFVideoFormat_HEVC};
    IMFActivate** activates = nullptr;
    UINT32 count = 0;
    // Strictly hardware MFTs only — never fall back to software Main10.
    const UINT32 flags = MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER;
    const HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags, &input_type,
                                 &output_type, &activates, &count);
    if (SUCCEEDED(hr) && count > 0 && activates != nullptr) {
      for (UINT32 i = 0; i < count; ++i) {
        if (!available) {
          ComPtr<IMFTransform> mft;
          if (SUCCEEDED(activates[i]->ActivateObject(IID_PPV_ARGS(&mft))) &&
              mft != nullptr) {
            ComPtr<IMFAttributes> attrs;
            UINT32 async_flag = 0;
            UINT32 d3d11_aware = 0;
            bool setup_ok = true;
            if (SUCCEEDED(mft->GetAttributes(&attrs)) && attrs != nullptr) {
              if (SUCCEEDED(attrs->GetUINT32(MF_TRANSFORM_ASYNC, &async_flag)) &&
                  async_flag != 0) {
                setup_ok = SUCCEEDED(
                    attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE));
              }
              if (setup_ok && dxgi_manager != nullptr &&
                  SUCCEEDED(attrs->GetUINT32(MF_SA_D3D11_AWARE, &d3d11_aware)) &&
                  d3d11_aware != 0) {
                const HRESULT d3d_hr = mft->ProcessMessage(
                    MFT_MESSAGE_SET_D3D_MANAGER,
                    reinterpret_cast<ULONG_PTR>(dxgi_manager.Get()));
                if (FAILED(d3d_hr)) {
                  setup_ok = false;
                }
              }
            }
            if (setup_ok) {
              double chosen_fps = 60.0;
              HRESULT out_hr = E_FAIL;
              HRESULT in_hr = E_FAIL;
              bool color_meta_accepted = false;
              const bool ok = capture_detail::try_configure_mft_types(
                  mft.Get(), 1920, 1080, 60.0, /*hevc=*/true, 16'000'000U,
                  chosen_fps, out_hr, in_hr, /*target_display_p3=*/false,
                  /*p3_accepted_out=*/nullptr, /*p010_input=*/true,
                  deskmate::protocol::DynamicRangeMode::Hdr10Pq,
                  &color_meta_accepted);
              available = ok && color_meta_accepted;
            }
            mft.Reset();
            activates[i]->ShutdownObject();
          }
        }
        activates[i]->Release();
      }
      CoTaskMemFree(activates);
    }
  }
  return available;
}

}  // namespace deskmate::windows

#else

namespace deskmate::windows {

bool probe_hevc_encoder_available() { return false; }
bool probe_hevc_main10_hardware_available() { return false; }

}  // namespace deskmate::windows

#endif
