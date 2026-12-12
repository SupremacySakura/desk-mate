#include "capture_encoder_internal.hpp"
#include "deskmate/windows/color_convert.hpp"

#ifdef _WIN32

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace deskmate::windows {

namespace capture_detail {

using Microsoft::WRL::ComPtr;

namespace {

// Every media type the host produces is limited-range (studio swing) with
// BT.709 transfer & matrix; primaries are Display P3 (DCI-P3 = 11) when
// Display P3 passthrough is active, or BT.709 otherwise.
constexpr UINT32 kVideoNominalRange16_235 = MFNominalRange_16_235;
constexpr UINT32 kVideoTransferMatrixBt709 = MFVideoTransferMatrix_BT709;
constexpr UINT32 kVideoPrimariesBt709 = MFVideoPrimaries_BT709;
// MFVideoPrimaries_DCI_P3 (11) — numeric constant for MinGW / older SDK compat.
constexpr UINT32 kVideoPrimariesDisplayP3 = 11U;
constexpr UINT32 kVideoTransFunc709 = MFVideoTransFunc_709;

void set_limited_color_attributes(IMFMediaType* type, bool display_p3) {
  type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, kVideoNominalRange16_235);
  type->SetUINT32(MF_MT_YUV_MATRIX, kVideoTransferMatrixBt709);
  type->SetUINT32(MF_MT_VIDEO_PRIMARIES,
                  display_p3 ? kVideoPrimariesDisplayP3 : kVideoPrimariesBt709);
  type->SetUINT32(MF_MT_TRANSFER_FUNCTION, kVideoTransFunc709);
}

// Some vendor MFTs reject media types carrying extended colour metadata on
// SetOutputType / SetInputType even though the NV12 pixel layout is identical.
// Clearing just the optional colour keys keeps encoder startup working; the
// stream is still encoded from BT.709 limited NV12, only the in-band VUI hint
// is lost, so log it loudly instead of silently degrading.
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

bool try_configure_mft_types(IMFTransform* encoder, int width, int height,
                             double requested_fps, bool hevc, UINT32 bitrate,
                             double& chosen_fps_out, HRESULT& last_out_hr,
                             HRESULT& last_in_hr, bool target_display_p3,
                             bool* p3_accepted_out) {
  if (p3_accepted_out != nullptr) {
    *p3_accepted_out = false;
  }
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
  const UINT32 profiles_hevc[2] = {1U /*Main*/, 0U};
  const UINT32* profiles = hevc ? profiles_hevc : profiles_h264;
  const std::size_t profile_count = hevc ? 2U : 3U;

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

      bool output_p3_ok = target_display_p3;
      set_limited_color_attributes(output.Get(), output_p3_ok);
      last_out_hr = encoder->SetOutputType(0, output.Get(), 0);
      if (FAILED(last_out_hr) && output_p3_ok) {
        log_color_attribute_fallback("output(P3)", last_out_hr);
        output_p3_ok = false;
        set_limited_color_attributes(output.Get(), false);
        last_out_hr = encoder->SetOutputType(0, output.Get(), 0);
      }
      if (FAILED(last_out_hr)) {
        log_color_attribute_fallback("output", last_out_hr);
        clear_color_attributes(output.Get());
        last_out_hr = encoder->SetOutputType(0, output.Get(), 0);
      }
      if (FAILED(last_out_hr)) {
        continue;
      }

      // Configure matching NV12 input type (try direct construct first, then
      // enumerated NV12 available types).
      ComPtr<IMFMediaType> input;
      if (SUCCEEDED(MFCreateMediaType(&input)) && input != nullptr) {
        input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        input->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(input.Get(), MF_MT_FRAME_SIZE,
                           static_cast<UINT32>(width),
                           static_cast<UINT32>(height));
        MFSetAttributeRatio(input.Get(), MF_MT_FRAME_RATE, fps_num, fps_den);
        MFSetAttributeRatio(input.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        bool input_p3_ok = output_p3_ok;
        set_limited_color_attributes(input.Get(), input_p3_ok);
        last_in_hr = encoder->SetInputType(0, input.Get(), 0);
        if (FAILED(last_in_hr) && input_p3_ok) {
          log_color_attribute_fallback("input(P3)", last_in_hr);
          input_p3_ok = false;
          set_limited_color_attributes(input.Get(), false);
          last_in_hr = encoder->SetInputType(0, input.Get(), 0);
        }
        if (FAILED(last_in_hr)) {
          log_color_attribute_fallback("input", last_in_hr);
          clear_color_attributes(input.Get());
          last_in_hr = encoder->SetInputType(0, input.Get(), 0);
        }
        if (SUCCEEDED(last_in_hr)) {
          chosen_fps_out = fps;
          if (p3_accepted_out != nullptr) {
            *p3_accepted_out = output_p3_ok && input_p3_ok;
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
            subtype != MFVideoFormat_NV12) {
          continue;
        }
        const int max_passes = output_p3_ok ? 3 : 2;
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
          MFSetAttributeRatio(candidate.Get(), MF_MT_FRAME_RATE,
                              static_cast<UINT32>(fps), 1);
          MFSetAttributeRatio(candidate.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
          bool pass_p3 = false;
          if (output_p3_ok && pass == 0) {
            pass_p3 = true;
            set_limited_color_attributes(candidate.Get(), true);
          } else if (pass < max_passes - 1) {
            set_limited_color_attributes(candidate.Get(), false);
          } else {
            clear_color_attributes(candidate.Get());
          }
          last_in_hr = encoder->SetInputType(0, candidate.Get(), 0);
          if (SUCCEEDED(last_in_hr)) {
            chosen_fps_out = fps;
            if (p3_accepted_out != nullptr) {
              *p3_accepted_out = output_p3_ok && pass_p3;
            }
            return true;
          }
          if (pass == 0) {
            log_color_attribute_fallback("input", last_in_hr);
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

}  // namespace capture_detail

bool probe_hevc_encoder_available() {
  using Microsoft::WRL::ComPtr;
  const HRESULT mf_hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
  if (FAILED(mf_hr)) {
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
  MFShutdown();
  return available;
}

}  // namespace deskmate::windows

#else

namespace deskmate::windows {

bool probe_hevc_encoder_available() { return false; }

}  // namespace deskmate::windows

#endif
