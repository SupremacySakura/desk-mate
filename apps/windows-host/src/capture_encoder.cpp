#include "deskmate/windows/capture_encoder.hpp"
#include "deskmate/platform/annex_b.hpp"
#include "deskmate/windows/virtual_display.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <mutex>
#include <memory>
#include <thread>
#include <unordered_map>

namespace deskmate::windows {

double resolve_effective_refresh_hz(double negotiated_hz,
                                    double fallback_hz) noexcept {
  if (negotiated_hz > 0.0) {
    return std::clamp(negotiated_hz, 1.0, 240.0);
  }
  return fallback_hz > 0.0 ? std::clamp(fallback_hz, 1.0, 240.0) : 60.0;
}

int resolve_advertised_refresh_hz(bool explicit_fallback,
                                  int fallback_hz) noexcept {
  if (explicit_fallback) {
    return fallback_hz > 0 ? fallback_hz : 60;
  }
  return 144;
}

double resolve_idle_keepalive_hz(double effective_hz) noexcept {
  return std::clamp(effective_hz, 1.0, 240.0);
}

std::uint32_t compute_idle_acquire_wait_ms(std::int64_t now_us,
                                           std::int64_t next_idle_deadline_us,
                                           bool urgent_retry) noexcept {
  if (urgent_retry) {
    return 4U;
  }
  if (next_idle_deadline_us <= 0) {
    return 8U;
  }
  const std::int64_t remaining_us = next_idle_deadline_us - now_us;
  // Once inside the final ~4.5 ms before the deadline, let capture_loop()
  // finish the sleep on CREATE_WAITABLE_TIMER_HIGH_RESOLUTION and call
  // AcquireNextFrame(0), avoiding Windows 11 15.6 ms background coalescing.
  constexpr std::int64_t kHighResTailUs = 4'500;
  if (remaining_us <= kHighResTailUs) {
    return 0U;
  }
  return static_cast<std::uint32_t>(
      std::clamp<std::int64_t>((remaining_us - 3'500) / 1000, 1, 8));
}

FramePacer::FramePacer(double fps)
    : period_us_(std::llround(1'000'000.0 / std::clamp(fps, 1.0, 240.0))) {}

std::int64_t FramePacer::next_deadline_us(
    std::int64_t submitted_at_us) noexcept {
  if (next_deadline_us_ < 0 ||
      submitted_at_us - next_deadline_us_ >= period_us_) {
    next_deadline_us_ = submitted_at_us;
  }
  next_deadline_us_ += period_us_;
  return next_deadline_us_;
}

std::uint32_t compute_target_bitrate_bps(int width, int height, int fps,
                                         bool hevc) noexcept {
  const double safe_w = static_cast<double>(std::max(1, width));
  const double safe_h = static_cast<double>(std::max(1, height));
  const double clamped_fps = static_cast<double>(std::clamp(fps, 1, 144));
  // Match macOS VideoEncoder sublinear FPS scaling and USB 2.0 headroom so
  // periodic keyframes stay well under the 64 x 12 KiB = 768 KiB cap.
  const double effective_fps =
      clamped_fps <= 60.0 ? clamped_fps : (60.0 + (clamped_fps - 60.0) * 0.5);
  const double bpp = hevc ? 0.065 : 0.09;
  const double raw = safe_w * safe_h * effective_fps * bpp;
  // Clamp to [8M, 24M] so high-refresh streams stay well inside the USB 2.0
  // AOA budget without bursty oversized IDR/P-frames saturating the scheduler.
  return static_cast<std::uint32_t>(
      std::clamp<std::int64_t>(std::llround(raw), 8'000'000LL, 24'000'000LL));
}

bool annex_b_has_vcl_nal(std::span<const std::uint8_t> annex_b,
                         bool hevc) noexcept {
  for (const auto& unit : deskmate::platform::split_annex_b(annex_b)) {
    if (unit.size == 0) {
      continue;
    }
    const std::uint8_t header = annex_b[unit.offset];
    if (hevc) {
      const std::uint8_t type = static_cast<std::uint8_t>((header >> 1U) & 0x3FU);
      if (type <= 31U) {
        return true;
      }
    } else {
      const std::uint8_t type = static_cast<std::uint8_t>(header & 0x1FU);
      if (type >= 1U && type <= 5U) {
        return true;
      }
    }
  }
  return false;
}

}  // namespace deskmate::windows

#ifdef _WIN32
#include <windows.h>
#include <avrt.h>
#include <d3d10.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfobjects.h>
#include <mfidl.h>
#include <mftransform.h>
#include <objbase.h>
#include <strmif.h>  // ICodecAPI (codecapi.h only declares GUIDs)
#include <wrl/client.h>

#ifdef _MSC_VER
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "avrt.lib")
#endif

// ICodecAPI lives in strmif.h without a DECLSPEC_UUID attribute, so MSVC finds
// its IID through strmif's own __declspec(uuid) and llvm-mingw needs the
// template specialization that backs its __uuidof emulation.
#if defined(__GNUC__) && !defined(_MSC_VER)
__CRT_UUID_DECL(ICodecAPI, 0x901db4c7, 0x31ce, 0x41a2,
                0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda)
#endif

namespace deskmate::windows {
namespace {

using Microsoft::WRL::ComPtr;

// Define CodecAPI GUIDs locally so both MSVC and llvm-mingw compile/link
// without extra strmiids/uuid dependencies.
constexpr GUID kCodecApiCommonRateControlMode = {
    0x1c0608e9,
    0x370c,
    0x4710,
    {0x8a, 0x58, 0xcb, 0x61, 0x81, 0xc4, 0x24, 0x23}};
constexpr GUID kCodecApiCommonLowLatency = {
    0x9d3ecd55,
    0x89e8,
    0x490a,
    {0x97, 0x0a, 0x0c, 0x95, 0x48, 0xd5, 0xa5, 0x6e}};
constexpr GUID kCodecApiVideoForceKeyFrame = {
    0x398c1b98,
    0x8353,
    0x475a,
    {0x9e, 0xf2, 0x8f, 0x26, 0x5d, 0x26, 0x03, 0x45}};
constexpr GUID kCodecApiMPVDefaultBPictureCount = {
    0x8d390aac,
    0xdc5c,
    0x4200,
    {0xb5, 0x7f, 0x81, 0x4d, 0x04, 0xba, 0xba, 0xb2}};
constexpr GUID kCodecApiMPVGOPSize = {
    0x95f31b26,
    0x95a4,
    0x41aa,
    {0x93, 0x03, 0x24, 0x6a, 0x7f, 0xc6, 0xee, 0xf1}};
constexpr GUID kCodecApiCommonQualityVsSpeed = {
    0x98332df8,
    0x03cd,
    0x476b,
    {0x89, 0xfa, 0x3f, 0x9e, 0x44, 0x2d, 0xec, 0x9f}};
constexpr GUID kCodecApiCommonMaxBitRate = {
    0x9651eae4,
    0x39b9,
    0x4ebf,
    {0x85, 0xef, 0xd7, 0xf4, 0x44, 0xec, 0x74, 0x65}};
constexpr GUID kCodecApiCommonBufferSize = {
    0x0db96574,
    0xb6a4,
    0x4c8b,
    {0x81, 0x06, 0x37, 0x73, 0xde, 0x03, 0x10, 0xcd}};
constexpr GUID kCodecApiCommonRealTime = {
    0x143a0ff6,
    0xa131,
    0x43da,
    {0xb8, 0x1e, 0x98, 0xfb, 0xb8, 0xec, 0x37, 0x8e}};
constexpr GUID kCodecApiVideoMaxNumRefFrame = {
    0x964829ed,
    0x94f9,
    0x43b4,
    {0xb7, 0x4d, 0xef, 0x40, 0x94, 0x4b, 0x69, 0xa0}};
constexpr GUID kMftFriendlyNameAttr = {
    0x314ffbae,
    0x5b41,
    0x4c95,
    {0x9c, 0x19, 0x4e, 0x7d, 0x58, 0x6f, 0xac, 0xe3}};
constexpr GUID kMfMtMpeg2Profile = {
    0xad76a80b,
    0x2d5c,
    0x4e0b,
    {0xb3, 0x75, 0x64, 0xe5, 0x20, 0x13, 0x70, 0x36}};
constexpr GUID kMfLowLatencyAttr = {
    0x9c27891a,
    0xed7a,
    0x40e1,
    {0x88, 0xe8, 0xb2, 0x27, 0x27, 0xa0, 0x24, 0xee}};

bool try_configure_mft_types(IMFTransform* encoder, int width, int height,
                             double requested_fps, bool hevc, UINT32 bitrate,
                             double& chosen_fps_out, HRESULT& last_out_hr,
                             HRESULT& last_in_hr) {
  double fps_candidates[5]{std::clamp(requested_fps, 1.0, 240.0), 0.0, 0.0, 0.0, 0.0};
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

      last_out_hr = encoder->SetOutputType(0, output.Get(), 0);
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
        last_in_hr = encoder->SetInputType(0, input.Get(), 0);
        if (SUCCEEDED(last_in_hr)) {
          chosen_fps_out = fps;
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
        avail->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(avail.Get(), MF_MT_FRAME_SIZE,
                           static_cast<UINT32>(width),
                           static_cast<UINT32>(height));
        MFSetAttributeRatio(avail.Get(), MF_MT_FRAME_RATE,
                            static_cast<UINT32>(fps), 1);
        MFSetAttributeRatio(avail.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        last_in_hr = encoder->SetInputType(0, avail.Get(), 0);
        if (SUCCEEDED(last_in_hr)) {
          chosen_fps_out = fps;
          return true;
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
  dst.resize(static_cast<std::size_t>(dst_w) * static_cast<std::size_t>(dst_h) *
             3U / 2U);
  std::uint8_t* y_plane = dst.data();
  std::uint8_t* uv_plane = dst.data() + static_cast<std::size_t>(dst_w) * dst_h;

  // BT.601 limited-range integer matrix matching MF NV12 expectations.
  for (int y = 0; y < dst_h; ++y) {
    const int sy = (y * src_h) / std::max(1, dst_h);
    const std::uint8_t* row = src + static_cast<std::size_t>(sy) * src_pitch;
    std::uint8_t* y_row = y_plane + static_cast<std::size_t>(y) * dst_w;
    for (int x = 0; x < dst_w; ++x) {
      const int sx = (x * src_w) / std::max(1, dst_w);
      const std::uint8_t* px = row + static_cast<std::size_t>(sx) * 4U;
      const int b = px[0];
      const int g = px[1];
      const int r = px[2];
      const int luma = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
      y_row[x] = static_cast<std::uint8_t>(std::clamp(luma, 0, 255));
    }
  }

  for (int y = 0; y < dst_h; y += 2) {
    const int sy = (y * src_h) / std::max(1, dst_h);
    const std::uint8_t* row = src + static_cast<std::size_t>(sy) * src_pitch;
    std::uint8_t* uv_row =
        uv_plane + static_cast<std::size_t>(y / 2) * dst_w;
    for (int x = 0; x < dst_w; x += 2) {
      const int sx = (x * src_w) / std::max(1, dst_w);
      const std::uint8_t* px = row + static_cast<std::size_t>(sx) * 4U;
      const int b = px[0];
      const int g = px[1];
      const int r = px[2];
      const int u = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128;
      const int v = ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128;
      uv_row[x] = static_cast<std::uint8_t>(std::clamp(u, 0, 255));
      uv_row[x + 1] = static_cast<std::uint8_t>(std::clamp(v, 0, 255));
    }
  }
}

#ifndef CURSOR_SUPPRESSED
#define CURSOR_SUPPRESSED 0x00000002
#endif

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

void build_fallback_arrow_premul(std::vector<std::uint32_t>& premul, int size) {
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
  for (int y = 0; y < kRows && y < size; ++y) {
    const char* row = kShape[y];
    for (int x = 0; row[x] != '\0' && x < size; ++x) {
      if (row[x] == 'X') {
        premul[static_cast<std::size_t>(y) * size + x] =
            (255U << 24U) | (20U << 16U) | (20U << 8U) | 20U;
      } else if (row[x] == 'W') {
        premul[static_cast<std::size_t>(y) * size + x] =
            (255U << 24U) | (255U << 16U) | (255U << 8U) | 255U;
      }
    }
  }
}

class DxgiCaptureEncoder final : public CaptureEncoder {
  struct PendingFrame {
    Microsoft::WRL::ComPtr<IMFSample> sample;
    std::uint64_t timestamp_us{};
    bool is_gpu_sample{false};
    int pool_slot{-1};
  };

  // The MFT invokes IMFAsyncCallback on its own worker thread. The bridge is
  // shared with the callback so a late notification can never dereference a
  // destroyed encoder; `alive` gates every access to the encoder's event.
  struct EventBridge {
    std::atomic<bool> alive{true};
    // Non-owning: points at the encoder's auto-reset work_event_.
    HANDLE event{nullptr};
    std::mutex mutex;
    // Queue, not a single slot: if the MFT posts a second notification before
    // the encoder thread calls EndGetEvent(), replacing the older result would
    // drop a NeedInput/HaveOutput event and stall the pipeline.
    std::deque<IMFAsyncResult*> results;

    ~EventBridge() {
      for (auto* result : results) {
        if (result != nullptr) {
          result->Release();
        }
      }
    }
  };

  class MftEventCallback final : public IMFAsyncCallback {
   public:
    explicit MftEventCallback(std::shared_ptr<EventBridge> bridge)
        : bridge_(std::move(bridge)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid,
                                             void** object) override {
      if (object == nullptr) {
        return E_POINTER;
      }
      if (riid == IID_IUnknown || riid == IID_IMFAsyncCallback) {
        *object = static_cast<IMFAsyncCallback*>(this);
        AddRef();
        return S_OK;
      }
      *object = nullptr;
      return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
      return static_cast<ULONG>(++refs_);
    }

    ULONG STDMETHODCALLTYPE Release() override {
      const auto remaining = static_cast<ULONG>(--refs_);
      if (remaining == 0) {
        delete this;
      }
      return remaining;
    }

    HRESULT STDMETHODCALLTYPE GetParameters(DWORD* flags,
                                            DWORD* queue) override {
      if (flags == nullptr || queue == nullptr) {
        return E_POINTER;
      }
      *flags = 0;
      *queue = MFASYNC_CALLBACK_QUEUE_MULTITHREADED;
      return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult* result) override {
      if (result == nullptr ||
          !bridge_->alive.load(std::memory_order_acquire)) {
        return S_OK;
      }
      result->AddRef();
      {
        std::lock_guard lock(bridge_->mutex);
        if (!bridge_->alive.load(std::memory_order_acquire)) {
          result->Release();
          return S_OK;
        }
        bridge_->results.push_back(result);
      }
      (void)SetEvent(bridge_->event);
      return S_OK;
    }

   private:
    ~MftEventCallback() = default;

    std::atomic<long> refs_{1};
    std::shared_ptr<EventBridge> bridge_;
  };

 public:
  ~DxgiCaptureEncoder() override { stop(); }

  bool start(const CaptureOptions& options, FrameCallback on_frame,
             FailureCallback on_failure, std::string& error) override {
    stop();
    options_ = options;
    // Video encoders require even dimensions for NV12.
    options_.width =
        static_cast<std::uint16_t>(std::max<int>(2, options_.width & ~1));
    options_.height =
        static_cast<std::uint16_t>(std::max<int>(2, options_.height & ~1));
    options_.refresh_hz =
        static_cast<std::uint16_t>(std::max<int>(1, options_.refresh_hz));

    on_frame_ = std::move(on_frame);
    on_failure_ = std::move(on_failure);
    encoded_frames_.store(0, std::memory_order_relaxed);
    received_frames_.store(0, std::memory_order_relaxed);
    dropped_frames_.store(0, std::memory_order_relaxed);
    pool_forced_reuse_.store(0, std::memory_order_relaxed);
    usb_cong_skips_.store(0, std::memory_order_relaxed);
    mft_cong_skips_.store(0, std::memory_order_relaxed);
    dupl_lost_count_.store(0, std::memory_order_relaxed);
    cache_fail_count_.store(0, std::memory_order_relaxed);
    dupl_null_.store(false, std::memory_order_relaxed);
    gdi_active_.store(false, std::memory_order_relaxed);
    wait_max_us_.store(0, std::memory_order_relaxed);
    loop_max_us_.store(0, std::memory_order_relaxed);
    wait_win_start_us_ = 0;
    wait_win_max_us_ = 0;
    loop_win_start_us_ = 0;
    loop_win_max_us_ = 0;
    submitted_frames_ = 0;
    first_submit_time_ = {};
    consecutive_process_input_errors_ = 0;
    sync_fallback_attempted_ = false;
    gdi_fallback_mode_ = false;
    gpu_processor_failed_ = false;
    vp_zero_frames_ = 0;
    last_duplication_retry_ = {};
    reopen_now_.store(false, std::memory_order_release);
    access_denied_streak_ = 0;
    last_idr_retry_ = {};
    last_encode_error_.clear();
    force_keyframe_.store(true, std::memory_order_release);
    cached_param_sets_.clear();
    last_nv12_.clear();
    last_cursor_pos_ = {std::numeric_limits<LONG>::min(),
                        std::numeric_limits<LONG>::min()};
    last_cursor_on_monitor_ = false;
    last_polled_cursor_handle_ = nullptr;
    last_monitor_rect_check_ = {};
    cached_cursor_handle_ = nullptr;
    cached_cursor_hotspot_ = {};
    cached_cursor_valid_ = false;
    fallback_cursor_uploaded_ = false;
    last_cursor_retry_ = {};
    has_valid_vp_input_ = false;
    vp_frame_unencoded_ = false;
    has_latest_nv12_ = false;
    latest_nv12_dirty_ = false;
    last_rendered_slot_ = -1;
    encode_pts_index_ = 0;
    submitted_timestamps_us_.clear();
    last_emitted_timestamp_us_ = 0;
    need_input_count_.store(0, std::memory_order_release);
    prev_cursor_patch_rect_ = {};
    has_prev_cursor_patch_ = false;
    target_device_name_w_.clear();

    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
      error = "MFStartup failed";
      return false;
    }
    mf_started_ = true;
    if (!create_device_and_duplication(error) ||
        !create_encoder(error, false)) {
      cleanup_resources();
      return false;
    }
    if (work_event_ == nullptr) {
      work_event_.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    }
    if (capture_wait_event_ == nullptr) {
      // Auto-reset and only raised by stop(): pacing uses its own high
      // resolution timer, so a capture wake can never leak into the frame
      // limiter and turn every wait into a 0 ms no-op.
      capture_wait_event_.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    }
    if (work_event_ == nullptr || capture_wait_event_ == nullptr) {
      cleanup_resources();
      error = "CreateEvent failed";
      return false;
    }
    // stop() raises capture_wait_event_ to break the pacing wait; clear it
    // before restarting or every wait_until_us() returns immediately and the
    // capture loop spins at 100% CPU.
    (void)ResetEvent(capture_wait_event_.get());
    if (pacing_timer_ == nullptr) {
      pacing_timer_.reset(CreateWaitableTimerExW(
          nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
          TIMER_ALL_ACCESS));
      if (pacing_timer_ == nullptr) {
        pacing_timer_.reset(CreateWaitableTimerW(nullptr, FALSE, nullptr));
      }
    }
    running_.store(true, std::memory_order_release);
    encoder_thread_ = std::thread([this] { encoder_loop(); });
    capture_thread_ = std::thread([this] { capture_loop(); });
    return true;
  }

  void request_keyframe() override {
    force_keyframe_.store(true, std::memory_order_release);
    signal_work();
  }

  void notify_desktop_resumed() override {
    reopen_now_.store(true, std::memory_order_release);
    request_keyframe();
  }

  void set_congestion_probe(std::function<bool()> is_congested) override {
    is_congested_ = std::move(is_congested);
  }

  void set_cursor_fallback_probe(std::function<bool()> probe) override {
    cursor_fallback_probe_ = std::move(probe);
  }

  void stop() override {
    running_.store(false, std::memory_order_release);
    if (capture_wait_event_ != nullptr) {
      (void)SetEvent(capture_wait_event_.get());
    }
    signal_work();
    if (capture_thread_.joinable()) {
      capture_thread_.join();
    }
    if (encoder_thread_.joinable()) {
      encoder_thread_.join();
    }
    pending_frames_.discard();
    cleanup_resources();
  }

  [[nodiscard]] bool running() const override {
    return running_.load(std::memory_order_acquire);
  }

  [[nodiscard]] std::uint64_t encoded_frame_count() const override {
    return encoded_frames_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t received_frame_count() const override {
    return received_frames_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t dropped_frame_count() const override {
    return dropped_frames_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::string status_summary() const override {
    std::lock_guard lock(name_mutex_);
    const auto forced = pool_forced_reuse_.load(std::memory_order_relaxed);
    if (forced == 0) {
      return encoder_name_;
    }
    // Only shown once the NV12 pool had to break its "never reuse a texture
    // the encoder still holds" rule, which points at a driver/MFT stall.
    return encoder_name_ + " poolReuse=" + std::to_string(forced);
  }

  [[nodiscard]] std::string jitter_summary() const override {
    const double cap_ms =
        static_cast<double>(cap_gap_max_us_.load(std::memory_order_relaxed)) /
        1000.0;
    const double enc_ms =
        static_cast<double>(enc_gap_max_us_.load(std::memory_order_relaxed)) /
        1000.0;
    const double wait_ms =
        static_cast<double>(wait_max_us_.load(std::memory_order_relaxed)) /
        1000.0;
    const double loop_ms =
        static_cast<double>(loop_max_us_.load(std::memory_order_relaxed)) /
        1000.0;
    const auto kf = keyframe_count_.load(std::memory_order_relaxed);
    const auto max_kb =
        (max_frame_bytes_.load(std::memory_order_relaxed) + 512U) / 1024U;
    const auto usb_cong = usb_cong_skips_.load(std::memory_order_relaxed);
    const auto mft_cong = mft_cong_skips_.load(std::memory_order_relaxed);
    const auto dupl_lost = dupl_lost_count_.load(std::memory_order_relaxed);
    const auto cache_fail = cache_fail_count_.load(std::memory_order_relaxed);
    const int need_in = need_input_count_.load(std::memory_order_relaxed);
    const int dupl_null = dupl_null_.load(std::memory_order_relaxed) ? 1 : 0;
    const int gdi = gdi_active_.load(std::memory_order_relaxed) ? 1 : 0;
    std::string gop;
    {
      std::lock_guard lock(name_mutex_);
      gop = gop_status_;
    }
    char buf[320]{};
    std::snprintf(
        buf, sizeof(buf),
        "kf=%llu capGapMax=%.1fms encGapMax=%.1fms maxKB=%llu "
        "waitMax=%.1fms loopMax=%.1fms usbCong=%llu mftCong=%llu needIn=%d "
        "duplLost=%llu duplNull=%d gdi=%d cacheFail=%llu",
        static_cast<unsigned long long>(kf), cap_ms, enc_ms,
        static_cast<unsigned long long>(max_kb), wait_ms, loop_ms,
        static_cast<unsigned long long>(usb_cong),
        static_cast<unsigned long long>(mft_cong), need_in,
        static_cast<unsigned long long>(dupl_lost), dupl_null, gdi,
        static_cast<unsigned long long>(cache_fail));
    if (!gop.empty()) {
      return std::string(buf) + " " + gop;
    }
    return std::string(buf);
  }

 private:
  void cleanup_resources() {
    shutdown_encoder_only();
    duplication_.Reset();
    output_.Reset();
    bgra_staging_.Reset();
    readback_.Reset();
    vp_input_view_.Reset();
    vp_input_rtv_.Reset();
    vp_input_.Reset();
    has_valid_vp_input_ = false;
    cursor_backup_.Reset();
    cursor_sprite_srv_.Reset();
    cursor_sprite_.Reset();
    cursor_vs_.Reset();
    cursor_ps_.Reset();
    cursor_blend_.Reset();
    cursor_sampler_.Reset();
    cursor_raster_.Reset();
    cursor_cb_.Reset();
    cursor_shader_failed_ = false;
    cached_cursor_handle_ = nullptr;
    cached_cursor_hotspot_ = {};
    cached_cursor_valid_ = false;
    fallback_cursor_uploaded_ = false;
    last_cursor_retry_ = {};
    prev_cursor_patch_rect_ = {};
    has_prev_cursor_patch_ = false;
    {
      std::lock_guard lock(pool_mutex_);
      nv12_pool_.clear();
      submitted_slots_.clear();
      unretired_outputs_ = 0;
      cached_slot_ = -1;
      pool_starved_since_ = {};
      pool_ready_ = false;
    }
    latest_nv12_.Reset();
    has_latest_nv12_ = false;
    latest_nv12_dirty_ = false;
    last_rendered_slot_ = -1;
    vp_frame_unencoded_ = false;
    transient_gpu_texture_.Reset();
    processor_.Reset();
    enumerator_.Reset();
    video_context_.Reset();
    video_device_.Reset();
    dxgi_manager_.Reset();
    dxgi_reset_token_ = 0;
    device_context_.Reset();
    device_.Reset();
    target_monitor_ = nullptr;
    target_device_name_w_.clear();
    monitor_refresh_hz_ = 0;
    processor_format_ = DXGI_FORMAT_UNKNOWN;
    vp_verified_ = false;
    vp_zero_frames_ = 0;
    disable_d3d11_encoder_ = false;
    if (mf_started_) {
      MFShutdown();
      mf_started_ = false;
    }
  }

  bool create_device_and_duplication(std::string& error) {
    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
      error = "CreateDXGIFactory1 failed: " + hex_hr(hr);
      return false;
    }

    const HMONITOR target =
        options_.monitor_handle != 0
            ? reinterpret_cast<HMONITOR>(options_.monitor_handle)
            : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    target_device_name_w_ = utf8_to_wide(options_.monitor_device_name);
    if (target_device_name_w_.empty() && target != nullptr) {
      MONITORINFOEXW mi{};
      mi.cbSize = sizeof(mi);
      if (GetMonitorInfoW(target, &mi) != FALSE) {
        target_device_name_w_ = mi.szDevice;
      }
    }

    ComPtr<IDXGIAdapter1> matched_adapter;
    ComPtr<IDXGIOutput> matched_output;
    DXGI_OUTPUT_DESC matched_desc{};
    auto search_output = [&](bool by_name) {
      for (UINT adapter_idx = 0;; ++adapter_idx) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(adapter_idx, &adapter) ==
            DXGI_ERROR_NOT_FOUND) {
          break;
        }
        for (UINT out_idx = 0;; ++out_idx) {
          ComPtr<IDXGIOutput> output;
          if (adapter->EnumOutputs(out_idx, &output) == DXGI_ERROR_NOT_FOUND) {
            break;
          }
          DXGI_OUTPUT_DESC desc{};
          if (SUCCEEDED(output->GetDesc(&desc))) {
            const bool match =
                by_name
                    ? (!target_device_name_w_.empty() &&
                       _wcsicmp(desc.DeviceName,
                                target_device_name_w_.c_str()) == 0)
                    : (desc.Monitor == target);
            if (match) {
              matched_adapter = adapter;
              matched_output = output;
              matched_desc = desc;
              return true;
            }
          }
        }
      }
      return false;
    };

    if (!search_output(true)) {
      (void)search_output(false);
    }

    if (matched_adapter == nullptr || matched_output == nullptr) {
      error = "target monitor is not exposed by DXGI";
      return false;
    }
    target_device_name_w_ = matched_desc.DeviceName;
    monitor_rect_ = matched_desc.DesktopCoordinates;
    DEVMODEW mon_mode{};
    mon_mode.dmSize = sizeof(mon_mode);
    if (EnumDisplaySettingsW(matched_desc.DeviceName, ENUM_CURRENT_SETTINGS,
                             &mon_mode) != 0 &&
        mon_mode.dmDisplayFrequency > 1) {
      monitor_refresh_hz_ = static_cast<int>(mon_mode.dmDisplayFrequency);
    } else {
      monitor_refresh_hz_ = 60;
    }

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1,
                                        D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL selected{};
    // Create the D3D11 device on the exact adapter that owns the target
    // output (required for hybrid laptops and IddCx virtual display drivers).
    hr = D3D11CreateDevice(
        matched_adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
        levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
        &device_, &selected, &device_context_);
    if (FAILED(hr)) {
      hr = D3D11CreateDevice(matched_adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN,
                             nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                             static_cast<UINT>(std::size(levels)),
                             D3D11_SDK_VERSION, &device_, &selected,
                             &device_context_);
    }
    if (FAILED(hr)) {
      error = "D3D11CreateDevice failed: " + hex_hr(hr);
      return false;
    }

    ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(device_.As(&multithread)) && multithread != nullptr) {
      multithread->SetMultithreadProtected(TRUE);
    }
    dxgi_manager_.Reset();
    dxgi_reset_token_ = 0;
    if (SUCCEEDED(
            MFCreateDXGIDeviceManager(&dxgi_reset_token_, &dxgi_manager_)) &&
        dxgi_manager_ != nullptr) {
      if (FAILED(
              dxgi_manager_->ResetDevice(device_.Get(), dxgi_reset_token_))) {
        dxgi_manager_.Reset();
      }
    }

    ComPtr<IDXGIOutput1> output1;
    hr = matched_output.As(&output1);
    if (FAILED(hr)) {
      error = "IDXGIOutput1 query failed: " + hex_hr(hr);
      return false;
    }
    hr = output1->DuplicateOutput(device_.Get(), &duplication_);
    if (FAILED(hr)) {
      // Hybrid GPUs / remote desktop / certain IddCx drivers return
      // DXGI_ERROR_UNSUPPORTED or E_ACCESSDENIED for DXGI duplication; fall
      // back to GDI BitBlt capture instead of failing stream startup.
      duplication_.Reset();
      gdi_fallback_mode_ = true;
      gdi_active_.store(true, std::memory_order_relaxed);
    }
    dupl_null_.store(duplication_ == nullptr, std::memory_order_relaxed);
    output_ = matched_output;
    target_monitor_ =
        matched_desc.Monitor != nullptr ? matched_desc.Monitor : target;
    return true;
  }

  // DXGI_ERROR_ACCESS_LOST (display mode change, secure desktop, driver reset)
  // drops the duplication while the D3D device stays usable. Retry on the
  // existing output first; if that fails (stale IDXGIOutput after a virtual
  // display add/move), re-enumerate DXGI outputs by device name and retry.
  void reopen_duplication() {
    const bool force_now = reopen_now_.exchange(false, std::memory_order_acq_rel);
    if (force_now) {
      access_denied_streak_ = 0;
    }
    const auto now = std::chrono::steady_clock::now();
    const auto retry_interval = access_denied_streak_ >= 3
                                    ? std::chrono::milliseconds(1000)
                                    : std::chrono::milliseconds(250);
    if (!force_now && (now - last_duplication_retry_) < retry_interval) {
      return;
    }
    last_duplication_retry_ = now;
    if (device_ == nullptr) {
      dupl_null_.store(true, std::memory_order_relaxed);
      return;
    }
    auto try_dup = [&](IDXGIOutput* out, HRESULT& dup_hr) -> bool {
      dup_hr = E_FAIL;
      if (out == nullptr) {
        return false;
      }
      DXGI_OUTPUT_DESC desc{};
      if (SUCCEEDED(out->GetDesc(&desc))) {
        monitor_rect_ = desc.DesktopCoordinates;
        if (desc.Monitor != nullptr) {
          target_monitor_ = desc.Monitor;
        }
      }
      ComPtr<IDXGIOutput1> output1;
      dup_hr = out->QueryInterface(IID_PPV_ARGS(&output1));
      if (FAILED(dup_hr) || output1 == nullptr) {
        return false;
      }
      ComPtr<IDXGIOutputDuplication> next_dup;
      dup_hr = output1->DuplicateOutput(device_.Get(), &next_dup);
      if (FAILED(dup_hr) || next_dup == nullptr) {
        return false;
      }
      duplication_ = std::move(next_dup);
      access_denied_streak_ = 0;
      dupl_null_.store(false, std::memory_order_relaxed);
      force_keyframe_.store(true, std::memory_order_release);
      signal_work();
      return true;
    };
    HRESULT first_hr = E_FAIL;
    if (try_dup(output_.Get(), first_hr)) {
      return;
    }
    if (first_hr == E_ACCESSDENIED) {
      // On Windows Secure Desktop (lock screen / UAC), DuplicateOutput returns
      // E_ACCESSDENIED for non-SYSTEM processes. Back off after brief retries
      // and skip full factory/adapter enumeration until unlock wakes us.
      if (access_denied_streak_ < 3) {
        ++access_denied_streak_;
      }
      duplication_.Reset();
      dupl_null_.store(true, std::memory_order_relaxed);
      return;
    }
    access_denied_streak_ = 0;
    ComPtr<IDXGIFactory1> factory;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
        factory != nullptr) {
      ComPtr<IDXGIOutput> refreshed;
      for (UINT ai = 0; refreshed == nullptr; ++ai) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(ai, &adapter) == DXGI_ERROR_NOT_FOUND) {
          break;
        }
        for (UINT oi = 0;; ++oi) {
          ComPtr<IDXGIOutput> out;
          if (adapter->EnumOutputs(oi, &out) == DXGI_ERROR_NOT_FOUND) {
            break;
          }
          DXGI_OUTPUT_DESC desc{};
          if (SUCCEEDED(out->GetDesc(&desc))) {
            const bool name_match =
                !target_device_name_w_.empty() &&
                _wcsicmp(desc.DeviceName, target_device_name_w_.c_str()) == 0;
            const bool mon_match =
                target_monitor_ != nullptr && desc.Monitor == target_monitor_;
            if (name_match || mon_match) {
              refreshed = out;
              break;
            }
          }
        }
      }
      if (refreshed != nullptr) {
        output_ = refreshed;
        HRESULT second_hr = E_FAIL;
        if (try_dup(output_.Get(), second_hr)) {
          return;
        }
        if (second_hr == E_ACCESSDENIED && access_denied_streak_ < 3) {
          ++access_denied_streak_;
        }
      }
    }
    duplication_.Reset();
    dupl_null_.store(true, std::memory_order_relaxed);
  }

  void shutdown_encoder_only() {
    release_async_event_bridge();
    if (encoder_ != nullptr) {
      encoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
      encoder_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    }
    event_gen_.Reset();
    codec_api_.Reset();
    encoder_.Reset();
    is_async_mft_ = false;
    d3d11_encoder_aware_.store(false, std::memory_order_release);
    capture_gpu_enabled_.store(false, std::memory_order_release);
    need_input_count_.store(0, std::memory_order_release);
    encode_pts_index_ = 0;
    submitted_timestamps_us_.clear();
    awaiting_forced_idr_ = false;
    forced_idr_submitted_at_ = {};
  }

  bool try_activate_encoder(IMFActivate* activate, std::string& error) {
    shutdown_encoder_only();

    std::string mft_name = "MF-MFT";
    wchar_t* fname = nullptr;
    UINT32 flen = 0;
    if (SUCCEEDED(activate->GetAllocatedString(kMftFriendlyNameAttr, &fname,
                                               &flen)) &&
        fname != nullptr) {
      const std::string parsed = wide_to_utf8(fname);
      if (!parsed.empty()) {
        mft_name = parsed;
      }
      CoTaskMemFree(fname);
    }

    HRESULT hr = activate->ActivateObject(IID_PPV_ARGS(&encoder_));
    if (FAILED(hr) || encoder_ == nullptr) {
      error = mft_name + " activation failed: " + hex_hr(hr);
      return false;
    }

    auto abort_activate = [&](std::string msg) {
      error = std::move(msg);
      shutdown_encoder_only();
      activate->ShutdownObject();
      return false;
    };

    const UINT32 bitrate = compute_target_bitrate_bps(
        options_.width, options_.height, options_.refresh_hz, options_.hevc);

    ComPtr<IMFAttributes> attrs;
    if (SUCCEEDED(encoder_->GetAttributes(&attrs)) && attrs != nullptr) {
      UINT32 async_flag = 0;
      if (SUCCEEDED(attrs->GetUINT32(MF_TRANSFORM_ASYNC, &async_flag)) &&
          async_flag != 0) {
        if (FAILED(attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE))) {
          return abort_activate(mft_name + " MF_TRANSFORM_ASYNC_UNLOCK failed");
        }
        is_async_mft_ = true;
        encoder_.As(&event_gen_);
        if (event_gen_ == nullptr) {
          return abort_activate(mft_name +
                                " async MFT missing IMFMediaEventGenerator");
        }
      }
      // Enable low-latency mode before media types are locked so hardware MFTs
      // disable lookahead / B-frame reorder buffers at initialization time.
      (void)attrs->SetUINT32(kMfLowLatencyAttr, TRUE);
      if (!disable_d3d11_encoder_ && dxgi_manager_ != nullptr) {
        UINT32 d3d11_aware = 0;
        if (SUCCEEDED(attrs->GetUINT32(MF_SA_D3D11_AWARE, &d3d11_aware)) &&
            d3d11_aware != 0) {
          if (SUCCEEDED(encoder_->ProcessMessage(
                  MFT_MESSAGE_SET_D3D_MANAGER,
                  reinterpret_cast<ULONG_PTR>(dxgi_manager_.Get())))) {
            d3d11_encoder_aware_.store(true, std::memory_order_release);
            capture_gpu_enabled_.store(true, std::memory_order_release);
          }
        }
      }
    }

    auto apply_codec_api_pre_type = [&](UINT32 target_bitrate) {
      if (codec_api_ == nullptr) {
        (void)encoder_.As(&codec_api_);
      }
      if (codec_api_ == nullptr) {
        return;
      }
      VARIANT v{};
      VariantInit(&v);
      v.vt = VT_BOOL;
      v.boolVal = VARIANT_TRUE;
      (void)codec_api_->SetValue(&kCodecApiCommonLowLatency, &v);

      VariantInit(&v);
      v.vt = VT_UI4;
      v.ulVal = 0;
      (void)codec_api_->SetValue(&kCodecApiMPVDefaultBPictureCount, &v);

      // Prefer PeakConstrainedVBR (1) so MaxBitRate (1.3x) and BufferSize
      // (0.25s leaky bucket) are actually honored by hardware MFTs; fall back
      // to CBR (0) if the driver rejects PeakConstrainedVBR.
      VariantInit(&v);
      v.vt = VT_UI4;
      v.ulVal = 1;  // eAVEncCommonRateControlMode_PeakConstrainedVBR
      if (FAILED(codec_api_->SetValue(&kCodecApiCommonRateControlMode, &v))) {
        VariantInit(&v);
        v.vt = VT_UI4;
        v.ulVal = 0;  // eAVEncCommonRateControlMode_CBR
        (void)codec_api_->SetValue(&kCodecApiCommonRateControlMode, &v);
      }

      VariantInit(&v);
      v.vt = VT_UI4;
      v.ulVal = 0;
      (void)codec_api_->SetValue(&kCodecApiCommonQualityVsSpeed, &v);

      VariantInit(&v);
      v.vt = VT_UI4;
      v.ulVal = static_cast<ULONG>(
          static_cast<std::uint64_t>(target_bitrate) * 130ULL / 100ULL);
      (void)codec_api_->SetValue(&kCodecApiCommonMaxBitRate, &v);

      VariantInit(&v);
      v.vt = VT_UI4;
      v.ulVal = static_cast<ULONG>(
          static_cast<std::uint64_t>(target_bitrate) / 32ULL);
      (void)codec_api_->SetValue(&kCodecApiCommonBufferSize, &v);

      VariantInit(&v);
      v.vt = VT_BOOL;
      v.boolVal = VARIANT_TRUE;
      (void)codec_api_->SetValue(&kCodecApiCommonRealTime, &v);

      VariantInit(&v);
      v.vt = VT_UI4;
      v.ulVal = 1;
      (void)codec_api_->SetValue(&kCodecApiVideoMaxNumRefFrame, &v);
    };

    auto apply_long_gop = [&](int fps_hint) {
      if (codec_api_ == nullptr) {
        return;
      }
      ULONG target_gop = static_cast<ULONG>(std::max(1, fps_hint) * 600);
      VARIANT min_v{}, max_v{}, step_v{};
      VariantInit(&min_v);
      VariantInit(&max_v);
      VariantInit(&step_v);
      auto variant_u32 = [](const VARIANT& var, ULONG fallback) -> ULONG {
        if (var.vt == VT_UI4) return var.ulVal;
        if (var.vt == VT_I4 && var.lVal >= 0) return static_cast<ULONG>(var.lVal);
        return fallback;
      };
      if (SUCCEEDED(codec_api_->GetParameterRange(&kCodecApiMPVGOPSize, &min_v,
                                                  &max_v, &step_v))) {
        const ULONG lo = variant_u32(min_v, 1U);
        const ULONG hi = variant_u32(max_v, target_gop);
        if (hi > 0 && hi >= lo) {
          target_gop = std::clamp(target_gop, lo, hi);
        }
      }
      VariantClear(&min_v);
      VariantClear(&max_v);
      VariantClear(&step_v);

      VARIANT v{};
      VariantInit(&v);
      v.vt = VT_UI4;
      v.ulVal = target_gop;
      HRESULT gop_hr = codec_api_->SetValue(&kCodecApiMPVGOPSize, &v);
      if (FAILED(gop_hr)) {
        // Some NVIDIA MFT builds reject large GOP values; retry with 0
        // (infinite GOP) or 65535 before giving up.
        v.ulVal = 0;
        gop_hr = codec_api_->SetValue(&kCodecApiMPVGOPSize, &v);
        if (SUCCEEDED(gop_hr)) {
          target_gop = 0;
        } else {
          v.ulVal = 65535;
          gop_hr = codec_api_->SetValue(&kCodecApiMPVGOPSize, &v);
          if (SUCCEEDED(gop_hr)) {
            target_gop = 65535;
          }
        }
      }
      std::lock_guard nlock(name_mutex_);
      gop_status_ = SUCCEEDED(gop_hr)
                        ? ("gop=" + std::to_string(target_gop))
                        : ("gopErr=" + hex_hr(gop_hr));
    };

    apply_codec_api_pre_type(bitrate);
    apply_long_gop(static_cast<int>(std::lround(std::max(1.0, options_.refresh_hz))));

    double chosen_fps = std::max(1.0, options_.refresh_hz);
    HRESULT out_hr = E_FAIL;
    HRESULT in_hr = E_FAIL;
    bool configured = try_configure_mft_types(
        encoder_.Get(), options_.width, options_.height, options_.refresh_hz,
        options_.hevc, bitrate, chosen_fps, out_hr, in_hr);
    if (!configured && d3d11_encoder_aware_.load(std::memory_order_acquire)) {
      (void)encoder_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
      d3d11_encoder_aware_.store(false, std::memory_order_release);
      capture_gpu_enabled_.store(false, std::memory_order_release);
      configured = try_configure_mft_types(
          encoder_.Get(), options_.width, options_.height, options_.refresh_hz,
          options_.hevc, bitrate, chosen_fps, out_hr, in_hr);
    }
    if (!configured) {
      if (FAILED(out_hr)) {
        return abort_activate(mft_name + " SetOutputType failed: " +
                              hex_hr(out_hr));
      }
      return abort_activate(mft_name + " SetInputType failed: " +
                            hex_hr(in_hr));
    }
    const int rounded_chosen_fps = std::max(1, static_cast<int>(std::lround(chosen_fps)));
    encoder_fps_.store(rounded_chosen_fps, std::memory_order_release);

    apply_codec_api_pre_type(bitrate);
    apply_long_gop(rounded_chosen_fps);

    hr = encoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    if (FAILED(hr) && hr != E_NOTIMPL) {
      return abort_activate(mft_name + " BEGIN_STREAMING failed: " +
                            hex_hr(hr));
    }
    hr = encoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    if (FAILED(hr) && hr != E_NOTIMPL) {
      return abort_activate(mft_name + " START_OF_STREAM failed: " +
                            hex_hr(hr));
    }
    {
      std::lock_guard nlock(name_mutex_);
      encoder_name_ =
          mft_name + (is_async_mft_ ? " [async]" : " [sync]") +
          (d3d11_encoder_aware_.load(std::memory_order_acquire) ? " [d3d11-zc]"
                                                                 : " [cpu-nv12]") +
          " @" + std::to_string(encoder_fps_.load(std::memory_order_acquire)) +
          "Hz";
    }
    return true;
  }

  bool create_encoder(std::string& error, bool sync_only) {
    MFT_REGISTER_TYPE_INFO input_type{MFMediaType_Video, MFVideoFormat_NV12};
    MFT_REGISTER_TYPE_INFO output_type{
        MFMediaType_Video,
        options_.hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264};

    const UINT32 all_flags[] = {
        MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
        MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
    };
    const UINT32 sync_flags[] = {
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
    };
    const UINT32* search_flags = sync_only ? sync_flags : all_flags;
    const std::size_t search_count = sync_only ? 1U : 3U;

    for (std::size_t fi = 0; fi < search_count; ++fi) {
      IMFActivate** activates = nullptr;
      UINT32 count = 0;
      const HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, search_flags[fi],
                                   &input_type, &output_type, &activates, &count);
      if (FAILED(hr) || count == 0 || activates == nullptr) {
        continue;
      }
      for (UINT32 i = 0; i < count; ++i) {
        std::string attempt_error;
        const bool ok = try_activate_encoder(activates[i], attempt_error);
        if (ok) {
          for (UINT32 j = i; j < count; ++j) {
            activates[j]->Release();
          }
          CoTaskMemFree(activates);
          return true;
        }
        error = attempt_error;
        activates[i]->Release();
      }
      CoTaskMemFree(activates);
    }
    if (error.empty()) {
      error = options_.hevc ? "no usable HEVC Media Foundation encoder"
                            : "no usable H.264 Media Foundation encoder";
    }
    return false;
  }

  void capture_loop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    DWORD task_index = 0;
    const HANDLE mmcs = AvSetMmThreadCharacteristicsW(L"Capture", &task_index);
    if (mmcs != nullptr) {
      (void)AvSetMmThreadPriority(mmcs, AVRT_PRIORITY_HIGH);
    }
    disable_thread_power_throttling();
    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_owned = SUCCEEDED(com_hr);

    const double effective_hz =
        std::max(1.0, std::min(
                          options_.refresh_hz,
                          static_cast<double>(
                              encoder_fps_.load(std::memory_order_acquire))));
    const double paced_hz =
        std::clamp(resolve_idle_keepalive_hz(effective_hz), 1.0, 240.0);
    FramePacer pacer(paced_hz);
    const std::int64_t frame_period_us = std::llround(1'000'000.0 / paced_hz);
    const std::int64_t min_frame_interval_us = (frame_period_us * 92) / 100;
    std::int64_t next_tick_us = 0;
    std::int64_t last_submit_us = 0;
    bool cursor_dirty = false;

    auto record_window_max = [](std::uint64_t now_us, std::uint64_t val_us,
                                std::uint64_t& win_start_us,
                                std::uint64_t& win_max_us,
                                std::atomic<std::uint64_t>& out_max_us) {
      if (win_start_us == 0 || (now_us - win_start_us) >= 5'000'000ULL) {
        out_max_us.store(std::max(win_max_us, val_us),
                         std::memory_order_relaxed);
        win_start_us = now_us;
        win_max_us = val_us;
      } else if (val_us > win_max_us) {
        win_max_us = val_us;
        if (val_us > out_max_us.load(std::memory_order_relaxed)) {
          out_max_us.store(val_us, std::memory_order_relaxed);
        }
      }
    };

    while (running_.load(std::memory_order_acquire)) {
      if (next_tick_us > 0) {
        const auto wait_start_us = current_time_us();
        wait_until_us(next_tick_us);
        const auto wait_end_us = current_time_us();
        if (wait_end_us >= wait_start_us) {
          record_window_max(wait_end_us, wait_end_us - wait_start_us,
                            wait_win_start_us_, wait_win_max_us_, wait_max_us_);
        }
        if (!running_.load(std::memory_order_acquire)) {
          break;
        }
      }

      const auto now_us = current_time_us();
      struct LoopBodyTimer {
        DxgiCaptureEncoder* self;
        std::uint64_t start_us;
        decltype(record_window_max)& recorder;
        ~LoopBodyTimer() {
          const auto end_us = current_time_us();
          if (end_us >= start_us) {
            recorder(end_us, end_us - start_us, self->loop_win_start_us_,
                     self->loop_win_max_us_, self->loop_max_us_);
          }
        }
      } loop_timer{this, now_us, record_window_max};

      const auto now_i64 = static_cast<std::int64_t>(now_us);
      next_tick_us = pacer.next_deadline_us(now_i64);

      const bool need_immediate =
          encoded_frames_.load(std::memory_order_relaxed) == 0 ||
          force_keyframe_.load(std::memory_order_acquire);
      const bool spacing_ok =
          last_submit_us == 0 ||
          (now_i64 - last_submit_us) >= min_frame_interval_us;
      const bool usb_congested = (is_congested_ && is_congested_());
      const bool mft_congested =
          is_async_mft_ &&
          need_input_count_.load(std::memory_order_acquire) <= 0 &&
          !pending_frames_.empty();
      const bool congested =
          !need_immediate && (usb_congested || mft_congested);
      if (congested && spacing_ok) {
        if (usb_congested) {
          usb_cong_skips_.fetch_add(1, std::memory_order_relaxed);
        } else if (mft_congested) {
          mft_cong_skips_.fetch_add(1, std::memory_order_relaxed);
        }
      }

      if (gdi_fallback_mode_) {
        // Periodically try to recover DXGI duplication so a transient startup
        // or mode-switch error never permanently traps the stream in ~20 FPS
        // CPU GDI BitBlt + NV12 conversion.
        if (duplication_ == nullptr) {
          (void)reopen_duplication();
          if (duplication_ != nullptr) {
            gdi_fallback_mode_ = false;
            gdi_active_.store(false, std::memory_order_relaxed);
          }
        }
      }
      if (gdi_fallback_mode_) {
        capture_gdi_fallback();
        if (!last_nv12_.empty() && !congested &&
            (need_immediate || spacing_ok)) {
          received_frames_.fetch_add(1, std::memory_order_relaxed);
          submit_nv12(last_nv12_, now_us);
          last_submit_us = now_i64;
        }
        continue;
      }

      if (duplication_ == nullptr) {
        (void)reopen_duplication();
        if (duplication_ == nullptr) {
          if (!congested && (need_immediate || spacing_ok)) {
            if (submit_cached_frame(now_us)) {
              last_submit_us = now_i64;
            } else {
              cache_fail_count_.fetch_add(1, std::memory_order_relaxed);
            }
          }
          continue;
        }
      }

      const bool no_cached_frame =
          (!capture_gpu_enabled_.load(std::memory_order_acquire) ||
           (!has_valid_vp_input_ && !has_latest_nv12_ && !has_cached_slot())) &&
          last_nv12_.empty();
      const UINT wait_ms =
          (encoded_frames_.load(std::memory_order_relaxed) == 0 &&
           no_cached_frame)
              ? 4U
              : 0U;

      DXGI_OUTDUPL_FRAME_INFO info{};
      ComPtr<IDXGIResource> resource;
      HRESULT hr = duplication_->AcquireNextFrame(wait_ms, &info, &resource);
      bool got_image = false;
      if (SUCCEEDED(hr)) {
        got_image =
            (info.LastPresentTime.QuadPart != 0 || info.AccumulatedFrames > 0);
        if (!got_image) {
          if (poll_cursor_changed()) {
            cursor_dirty = true;
          }
          resource.Reset();
          duplication_->ReleaseFrame();
          info = {};
          hr = duplication_->AcquireNextFrame(0U, &info, &resource);
          if (SUCCEEDED(hr)) {
            got_image = (info.LastPresentTime.QuadPart != 0 ||
                         info.AccumulatedFrames > 0);
            if (!got_image) {
              if (poll_cursor_changed()) {
                cursor_dirty = true;
              }
              resource.Reset();
              duplication_->ReleaseFrame();
            }
          }
        }
      }

      if (FAILED(hr) && hr != DXGI_ERROR_WAIT_TIMEOUT) {
        // Treat any mid-stream AcquireNextFrame failure (ACCESS_LOST,
        // INVALID_CALL, SESSION_DISCONNECTED, etc. during virtual display
        // add/move/mode changes) as a recoverable duplication loss: reopen
        // DXGI duplication and keep streaming cached GPU frames at full rate
        // instead of permanently falling back to slow CPU GDI capture.
        dupl_lost_count_.fetch_add(1, std::memory_order_relaxed);
        duplication_.Reset();
        dupl_null_.store(true, std::memory_order_relaxed);
        (void)reopen_duplication();
        if (!congested && (need_immediate || spacing_ok)) {
          if (submit_cached_frame(now_us)) {
            last_submit_us = now_i64;
          } else {
            cache_fail_count_.fetch_add(1, std::memory_order_relaxed);
          }
        }
        continue;
      }

      if (got_image) {
        if (poll_cursor_changed()) {
          cursor_dirty = true;
        }
        ComPtr<ID3D11Texture2D> texture;
        D3D11_TEXTURE2D_DESC src_desc{};
        bool used_gpu_vp = false;
        bool copied = false;
        if (SUCCEEDED(resource.As(&texture)) && texture != nullptr) {
          received_frames_.fetch_add(1, std::memory_order_relaxed);
          copied = copy_source_for_readback(texture.Get(), src_desc, used_gpu_vp);
        }
        // Release the DXGI frame immediately after the GPU CopyResource so DWM is
        // never stalled while we run VideoProcessorBlt, readback Map, or MFT encode.
        texture.Reset();
        resource.Reset();
        duplication_->ReleaseFrame();

        if (copied) {
          if (!congested && (need_immediate || spacing_ok)) {
            if (encode_copied_frame(src_desc, used_gpu_vp, now_us)) {
              vp_frame_unencoded_ = false;
              cursor_dirty = false;
              last_submit_us = now_i64;
            } else if (used_gpu_vp) {
              vp_frame_unencoded_ = true;
            }
          } else if (used_gpu_vp) {
            vp_frame_unencoded_ = true;
          }
        }
        continue;
      }

      if (poll_cursor_changed()) {
        cursor_dirty = true;
      }
      if (!congested && (need_immediate || spacing_ok)) {
        if (vp_frame_unencoded_ && has_valid_vp_input_) {
          if (cursor_dirty) {
            restore_prev_cursor_patch();
            draw_cursor_on_vp_input();
          }
          if (encode_copied_frame(last_vp_src_desc_, true, now_us)) {
            vp_frame_unencoded_ = false;
            cursor_dirty = false;
            last_submit_us = now_i64;
          }
        } else if (cursor_dirty && encode_cursor_only_frame(now_us)) {
          cursor_dirty = false;
          last_submit_us = now_i64;
        } else if (submit_cached_frame(now_us)) {
          last_submit_us = now_i64;
        } else {
          cache_fail_count_.fetch_add(1, std::memory_order_relaxed);
        }
      }
    }

    if (com_owned) {
      CoUninitialize();
    }
    if (mmcs != nullptr) {
      (void)AvRevertMmThreadCharacteristics(mmcs);
    }
  }

  static std::uint64_t current_time_us() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
  }

  void wait_until_us(std::int64_t deadline_us) {
    constexpr std::int64_t kSpinLeadUs = 350;
    const auto now_us = static_cast<std::int64_t>(current_time_us());
    const auto remaining_us = deadline_us - now_us;
    if (remaining_us <= 0) {
      return;
    }
    const auto sleep_us = remaining_us - kSpinLeadUs;
    if (sleep_us > 0) {
      if (pacing_timer_ == nullptr) {
        std::this_thread::sleep_for(std::chrono::microseconds(sleep_us));
      } else {
        LARGE_INTEGER due{};
        due.QuadPart = -static_cast<LONGLONG>(sleep_us * 10);
        if (!SetWaitableTimer(pacing_timer_.get(), &due, 0, nullptr, nullptr,
                              FALSE)) {
          std::this_thread::sleep_for(std::chrono::microseconds(sleep_us));
        } else {
          HANDLE handles[2]{pacing_timer_.get(), capture_wait_event_.get()};
          const DWORD wait_rc = WaitForMultipleObjects(
              2, handles, FALSE,
              static_cast<DWORD>((sleep_us + 999) / 1000 + 2));
          if (wait_rc == WAIT_OBJECT_0 + 1 ||
              !running_.load(std::memory_order_acquire)) {
            return;
          }
        }
      }
    }
    while (running_.load(std::memory_order_relaxed) &&
           static_cast<std::int64_t>(current_time_us()) < deadline_us) {
      YieldProcessor();
    }
  }

  void signal_work() {
    if (work_event_ != nullptr) {
      (void)SetEvent(work_event_.get());
    }
  }

  bool wait_for_encoder(DWORD timeout_ms) {
    if (!running_.load(std::memory_order_acquire)) {
      return false;
    }
    return WaitForSingleObject(work_event_.get(), timeout_ms) == WAIT_OBJECT_0 &&
           running_.load(std::memory_order_acquire);
  }

  bool wait_for_capture(DWORD timeout_ms) {
    if (!running_.load(std::memory_order_acquire)) {
      return false;
    }
    return WaitForSingleObject(capture_wait_event_.get(), timeout_ms) ==
               WAIT_OBJECT_0 &&
           running_.load(std::memory_order_acquire);
  }

  void encoder_loop() {
    DWORD task_index = 0;
    const HANDLE mmcs = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_index);
    if (mmcs != nullptr) {
      (void)AvSetMmThreadPriority(mmcs, AVRT_PRIORITY_HIGH);
    }
    disable_thread_power_throttling();
    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_owned = SUCCEEDED(com_hr);
    while (running_.load(std::memory_order_acquire)) {
      auto pending = pending_frames_.take();
      if (!pending.has_value()) {
        pump_async_events(0);
        if (!pending_frames_.empty()) {
          continue;
        }
        // No work queued: sleep until a frame, an IDR request, an async MFT
        // event or shutdown actually arrives. The previous unconditional
        // 4 ms sleep burned half the 120 Hz frame budget every iteration.
        // A 50 ms watchdog (instead of INFINITE) keeps a lost BeginGetEvent()
        // notification from wedging the encoder for the rest of the session
        // while still costing no wakeups in steady state.
        (void)wait_for_encoder(50);
        continue;
      }
      const std::uint64_t timestamp_us = pending->timestamp_us;
      const bool submitted = submit_sample(
          pending->sample.Get(), pending->timestamp_us, pending->is_gpu_sample,
          pending->pool_slot);
      if (!submitted) {
        // Keep the slot reserved while the frame goes back to the queue: the
        // texture must not be reused before the MFT actually accepts it.
        const int slot = pending->pool_slot;
        if (!pending_frames_.restore_front(std::move(*pending)) &&
            slot >= 0) {
          rollback_slot(slot);
        }
      }
      // Drain whatever the MFT produced without blocking the capture thread.
      const bool drained = pump_async_events(timestamp_us);
      // The MFT rejected the input (no NeedInput credit yet) and no event was
      // ready: park on the wake handle instead of spinning, but keep a short
      // watchdog so a lost notification can never wedge the encoder.
      if (!submitted && !drained) {
        (void)wait_for_encoder(5);
      }
    }
    if (com_owned) {
      CoUninitialize();
    }
    if (mmcs != nullptr) {
      (void)AvRevertMmThreadCharacteristics(mmcs);
    }
  }

  bool queue_frame(ComPtr<IMFSample> sample, std::uint64_t timestamp_us,
                   bool is_gpu_sample, int pool_slot = -1) {
    if (sample == nullptr || !running_.load(std::memory_order_acquire)) {
      return false;
    }
    const std::uint64_t now_us = current_time_us();
    if (last_cap_submit_us_ > 0 && now_us >= last_cap_submit_us_) {
      const std::uint64_t gap_us = now_us - last_cap_submit_us_;
      if (cap_win_start_us_ == 0 || (now_us - cap_win_start_us_) >= 5'000'000ULL) {
        cap_gap_max_us_.store(std::max(cap_win_max_us_, gap_us),
                              std::memory_order_relaxed);
        cap_win_start_us_ = now_us;
        cap_win_max_us_ = gap_us;
      } else if (gap_us > cap_win_max_us_) {
        cap_win_max_us_ = gap_us;
        if (gap_us > cap_gap_max_us_.load(std::memory_order_relaxed)) {
          cap_gap_max_us_.store(gap_us, std::memory_order_relaxed);
        }
      }
    }
    last_cap_submit_us_ = now_us;
    auto evicted = pending_frames_.replace(PendingFrame{
        std::move(sample), timestamp_us, is_gpu_sample, pool_slot});
    if (evicted.has_value()) {
      dropped_frames_.fetch_add(1, std::memory_order_relaxed);
      const int evicted_slot = evicted->pool_slot;
      // Release the sample (and its texture reference) before the slot can be
      // handed out again.
      evicted.reset();
      rollback_slot(evicted_slot);
    }
    signal_work();
    return true;
  }

  void capture_gdi_fallback() {
    if (target_monitor_ != nullptr) {
      MONITORINFOEXW mi{};
      mi.cbSize = sizeof(mi);
      if (GetMonitorInfoW(target_monitor_, &mi)) {
        monitor_rect_ = mi.rcMonitor;
      }
    }
    const int src_w = std::max(1, static_cast<int>(monitor_rect_.right -
                                                   monitor_rect_.left));
    const int src_h = std::max(1, static_cast<int>(monitor_rect_.bottom -
                                                   monitor_rect_.top));
    HDC screen_dc = GetDC(nullptr);
    if (screen_dc == nullptr) {
      return;
    }
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    if (mem_dc == nullptr) {
      ReleaseDC(nullptr, screen_dc);
      return;
    }
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = src_w;
    bmi.bmiHeader.biHeight = -src_h;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp != nullptr && bits != nullptr) {
      HGDIOBJ prev = SelectObject(mem_dc, bmp);
      if (BitBlt(mem_dc, 0, 0, src_w, src_h, screen_dc, monitor_rect_.left,
                 monitor_rect_.top, SRCCOPY | CAPTUREBLT)) {
        POINT cur_pos{};
        HCURSOR cur_handle = nullptr;
        if (query_effective_cursor(cur_pos, cur_handle)) {
          ICONINFO ii{};
          if (GetIconInfo(cur_handle, &ii)) {
            const int cx =
                cur_pos.x - monitor_rect_.left - static_cast<int>(ii.xHotspot);
            const int cy =
                cur_pos.y - monitor_rect_.top - static_cast<int>(ii.yHotspot);
            (void)DrawIconEx(mem_dc, cx, cy, cur_handle, 0, 0, 0, nullptr,
                             DI_NORMAL);
            if (ii.hbmMask != nullptr) DeleteObject(ii.hbmMask);
            if (ii.hbmColor != nullptr) DeleteObject(ii.hbmColor);
          }
        }
        convert_bgra_to_nv12(static_cast<const std::uint8_t*>(bits), src_w * 4,
                             src_w, src_h, options_.width, options_.height,
                             last_nv12_);
      }
      SelectObject(mem_dc, prev);
      DeleteObject(bmp);
    }
    DeleteDC(mem_dc);
    ReleaseDC(nullptr, screen_dc);
  }

  bool ensure_processor(const D3D11_TEXTURE2D_DESC& desc) {
    const UINT out_width = options_.width;
    const UINT out_height = options_.height;
    if (processor_ != nullptr && vp_input_ != nullptr &&
        processor_width_ == desc.Width && processor_height_ == desc.Height &&
        processor_format_ == desc.Format &&
        output_width_ == out_width && output_height_ == out_height) {
      return true;
    }
    processor_.Reset();
    enumerator_.Reset();
    vp_input_view_.Reset();
    vp_input_rtv_.Reset();
    vp_input_.Reset();
    has_valid_vp_input_ = false;
    cursor_backup_.Reset();
    cursor_sprite_srv_.Reset();
    cursor_sprite_.Reset();
    cursor_vs_.Reset();
    cursor_ps_.Reset();
    cursor_blend_.Reset();
    cursor_sampler_.Reset();
    cursor_raster_.Reset();
    cursor_cb_.Reset();
    cursor_shader_failed_ = false;
    cached_cursor_handle_ = nullptr;
    cached_cursor_hotspot_ = {};
    cached_cursor_valid_ = false;
    fallback_cursor_uploaded_ = false;
    last_cursor_retry_ = {};
    prev_cursor_patch_rect_ = {};
    has_prev_cursor_patch_ = false;
    {
      std::lock_guard lock(pool_mutex_);
      nv12_pool_.clear();
      submitted_slots_.clear();
      unretired_outputs_ = 0;
      nv12_next_ = 0;
      cached_slot_ = -1;
      pool_starved_since_ = {};
      pool_ready_ = false;
    }
    latest_nv12_.Reset();
    has_latest_nv12_ = false;
    latest_nv12_dirty_ = false;
    last_rendered_slot_ = -1;
    vp_frame_unencoded_ = false;
    transient_gpu_texture_.Reset();
    readback_.Reset();
    vp_verified_ = false;
    vp_zero_frames_ = 0;

    ComPtr<ID3D11VideoDevice> video_device;
    ComPtr<ID3D11VideoContext> video_context;
    device_.As(&video_device);
    device_context_.As(&video_context);
    if (video_device == nullptr || video_context == nullptr) {
      return false;
    }
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
    content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content.InputWidth = desc.Width;
    content.InputHeight = desc.Height;
    content.OutputWidth = out_width;
    content.OutputHeight = out_height;
    content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    if (FAILED(video_device->CreateVideoProcessorEnumerator(
            &content, &enumerator_)) ||
        FAILED(video_device->CreateVideoProcessor(enumerator_.Get(), 0,
                                                  &processor_))) {
      return false;
    }
    video_device_ = video_device;
    video_context_ = video_context;
    processor_width_ = desc.Width;
    processor_height_ = desc.Height;
    processor_format_ = desc.Format;
    output_width_ = out_width;
    output_height_ = out_height;

    const RECT src_rc{0, 0, static_cast<LONG>(desc.Width),
                      static_cast<LONG>(desc.Height)};
    const RECT dst_rc{0, 0, static_cast<LONG>(out_width),
                      static_cast<LONG>(out_height)};
    video_context_->VideoProcessorSetStreamSourceRect(processor_.Get(), 0, TRUE,
                                                      &src_rc);
    video_context_->VideoProcessorSetStreamDestRect(processor_.Get(), 0, TRUE,
                                                    &dst_rc);
    video_context_->VideoProcessorSetOutputTargetRect(processor_.Get(), TRUE,
                                                      &dst_rc);

    D3D11_TEXTURE2D_DESC in_desc{};
    in_desc.Width = desc.Width;
    in_desc.Height = desc.Height;
    in_desc.MipLevels = 1;
    in_desc.ArraySize = 1;
    in_desc.Format = desc.Format;
    in_desc.SampleDesc.Count = 1;
    in_desc.SampleDesc.Quality = 0;
    in_desc.Usage = D3D11_USAGE_DEFAULT;
    in_desc.MiscFlags = 0;
    in_desc.BindFlags =
        D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (FAILED(device_->CreateTexture2D(&in_desc, nullptr, &vp_input_))) {
      in_desc.BindFlags = D3D11_BIND_RENDER_TARGET;
      if (FAILED(device_->CreateTexture2D(&in_desc, nullptr, &vp_input_))) {
        in_desc.BindFlags = 0;
        if (FAILED(device_->CreateTexture2D(&in_desc, nullptr, &vp_input_))) {
          processor_.Reset();
          return false;
        }
      }
    }

    D3D11_TEXTURE2D_DESC backup_desc{};
    backup_desc.Width = kCursorPatchSize;
    backup_desc.Height = kCursorPatchSize;
    backup_desc.MipLevels = 1;
    backup_desc.ArraySize = 1;
    backup_desc.Format = desc.Format;
    backup_desc.SampleDesc.Count = 1;
    backup_desc.SampleDesc.Quality = 0;
    backup_desc.Usage = D3D11_USAGE_DEFAULT;
    backup_desc.BindFlags = 0;
    backup_desc.MiscFlags = 0;
    if (SUCCEEDED(device_->CreateTexture2D(&backup_desc, nullptr,
                                           &cursor_backup_)) &&
        SUCCEEDED(device_->CreateRenderTargetView(vp_input_.Get(), nullptr,
                                                  &vp_input_rtv_))) {
      (void)ensure_cursor_pipeline();
    } else {
      cursor_backup_.Reset();
      vp_input_rtv_.Reset();
    }

    D3D11_TEXTURE2D_DESC target{};
    target.Width = out_width;
    target.Height = out_height;
    target.MipLevels = 1;
    target.ArraySize = 1;
    target.Format = DXGI_FORMAT_NV12;
    target.SampleDesc.Count = 1;
    target.SampleDesc.Quality = 0;
    target.Usage = D3D11_USAGE_DEFAULT;
    target.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    target.Usage = D3D11_USAGE_STAGING;
    target.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    target.BindFlags = 0;
    if (FAILED(device_->CreateTexture2D(&target, nullptr, &readback_))) {
      processor_.Reset();
      cursor_backup_.Reset();
      vp_input_rtv_.Reset();
      vp_input_.Reset();
      return false;
    }

    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC input_desc{};
    input_desc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    if (FAILED(video_device_->CreateVideoProcessorInputView(
            vp_input_.Get(), enumerator_.Get(), &input_desc,
            &vp_input_view_))) {
      vp_input_view_.Reset();
      processor_.Reset();
      cursor_backup_.Reset();
      vp_input_rtv_.Reset();
      vp_input_.Reset();
      readback_.Reset();
      return false;
    }
    D3D11_TEXTURE2D_DESC latest_desc{};
    latest_desc.Width = out_width;
    latest_desc.Height = out_height;
    latest_desc.MipLevels = 1;
    latest_desc.ArraySize = 1;
    latest_desc.Format = DXGI_FORMAT_NV12;
    latest_desc.SampleDesc.Count = 1;
    latest_desc.Usage = D3D11_USAGE_DEFAULT;
    latest_desc.BindFlags = 0;
    if (FAILED(device_->CreateTexture2D(&latest_desc, nullptr, &latest_nv12_))) {
      latest_nv12_.Reset();
    }
    has_latest_nv12_ = false;
    create_nv12_pool();
    return true;
  }

  // Reusing a small ring of NV12 render targets removes the per-frame VRAM
  // allocation + output-view creation that cost 120 driver round trips per
  // second at high refresh rates. The ring is only rotated while fewer than
  // kPoolSize - 2 inputs are still inside the MFT, so a slot handed back out
  // can never still be read by the encoder.
  void create_nv12_pool() {
    D3D11_TEXTURE2D_DESC target{};
    target.Width = options_.width;
    target.Height = options_.height;
    target.MipLevels = 1;
    target.ArraySize = 1;
    target.Format = DXGI_FORMAT_NV12;
    target.SampleDesc.Count = 1;
    target.Usage = D3D11_USAGE_DEFAULT;
    target.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    std::vector<Nv12Slot> pool;
    pool.reserve(kNv12PoolSize);
    for (std::size_t i = 0; i < kNv12PoolSize; ++i) {
      Nv12Slot slot;
      if (FAILED(device_->CreateTexture2D(&target, nullptr, &slot.texture))) {
        target.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device_->CreateTexture2D(&target, nullptr,
                                            &slot.texture))) {
          std::lock_guard lock(pool_mutex_);
          nv12_pool_.clear();
          pool_ready_ = false;
          return;
        }
      }
      D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC view_desc{};
      view_desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
      if (FAILED(video_device_->CreateVideoProcessorOutputView(
              slot.texture.Get(), enumerator_.Get(), &view_desc,
              &slot.view))) {
        std::lock_guard lock(pool_mutex_);
        nv12_pool_.clear();
        pool_ready_ = false;
        return;
      }
      // Baseline: the pool plus the output view. Every extra reference means
      // a sample or the MFT is still reading the texture.
      slot.idle_refcount = slot.texture->AddRef();
      (void)slot.texture->Release();
      slot.idle_refcount -= 1U;
      pool.push_back(std::move(slot));
    }
    {
      std::lock_guard lock(pool_mutex_);
      nv12_pool_ = std::move(pool);
      nv12_next_ = 0;
      submitted_slots_.clear();
      unretired_outputs_ = 0;
      cached_slot_ = -1;
      pool_starved_since_ = {};
      pool_ready_ = true;
    }
  }

  // A slot is free exactly when nothing outside the pool holds a reference to
  // its texture. Counting ProcessInput/METransformHaveOutput pairs instead
  // leaks the whole pool as soon as the MFT drops a frame internally or
  // reports MF_E_TRANSFORM_STREAM_CHANGE; the COM refcount cannot desync.
  [[nodiscard]] ULONG slot_refcount_locked(std::size_t index) const {
    auto* texture = nv12_pool_[index].texture.Get();
    if (texture == nullptr) {
      return 0;
    }
    const ULONG with_probe = texture->AddRef();
    (void)texture->Release();
    return with_probe;
  }

  [[nodiscard]] bool slot_idle_locked(std::size_t index) const {
    // +1 for the temporary probe reference taken by slot_refcount_locked().
    return slot_refcount_locked(index) == nv12_pool_[index].idle_refcount + 1U;
  }

  // A texture may only be reused when the encoder dropped its reference *and*
  // the matching HaveOutput has retired it. Some MFTs release the DXGI surface
  // inside ProcessInput while the GPU is still encoding, so the refcount alone
  // is not proof; the two signals together are.
  [[nodiscard]] bool slot_reusable_locked(std::size_t index) const {
    if (!slot_idle_locked(index)) {
      return false;
    }
    return std::find(submitted_slots_.begin(), submitted_slots_.end(),
                     static_cast<int>(index)) == submitted_slots_.end();
  }

  void sweep_retired_slots_locked() {
    for (auto it = submitted_slots_.begin();
         it != submitted_slots_.end() && unretired_outputs_ > 0;) {
      const int index = *it;
      if (index >= 0 && static_cast<std::size_t>(index) < nv12_pool_.size() &&
          slot_idle_locked(static_cast<std::size_t>(index))) {
        cached_slot_ = index;
        it = submitted_slots_.erase(it);
        --unretired_outputs_;
      } else {
        ++it;
      }
    }
    if (submitted_slots_.empty()) {
      unretired_outputs_ = 0;
    }
  }

  // Returns -1 when every slot is still held by the encoder; the caller then
  // leaves the frame queued instead of overwriting a texture in flight.
  int acquire_nv12_slot() {
    std::lock_guard lock(pool_mutex_);
    if (!pool_ready_ || nv12_pool_.empty()) {
      return -1;
    }
    sweep_retired_slots_locked();
    const std::size_t count = nv12_pool_.size();
    // First pass: rotate through slots that are not retained for static-screen
    // repeats, so a live frame never clobbers the last encoded picture.
    for (std::size_t attempt = 0; attempt < nv12_pool_.size(); ++attempt) {
      const std::size_t index = (nv12_next_ + attempt) % count;
      if (cached_slot_ >= 0 &&
          static_cast<std::size_t>(cached_slot_) == index) {
        continue;
      }
      if (!slot_reusable_locked(index)) {
        continue;
      }
      nv12_next_ = (index + 1) % count;
      pool_starved_since_ = {};
      return static_cast<int>(index);
    }
    // Second pass: the retained static-screen slot may be recycled once every
    // other slot is genuinely in flight.
    if (cached_slot_ >= 0 &&
        static_cast<std::size_t>(cached_slot_) < count &&
        slot_reusable_locked(static_cast<std::size_t>(cached_slot_))) {
      const int index = cached_slot_;
      cached_slot_ = -1;
      nv12_next_ = (static_cast<std::size_t>(index) + 1) % count;
      pool_starved_since_ = {};
      return index;
    }
    // Every slot reports a live reference. If that lasts for a full second the
    // encoder is wedged (or a driver leaks refs); reuse the oldest submission
    // rather than freezing the picture forever, and surface it in the status.
    const auto now = std::chrono::steady_clock::now();
    if (pool_starved_since_.time_since_epoch().count() == 0) {
      pool_starved_since_ = now;
      return -1;
    }
    if (now - pool_starved_since_ < std::chrono::milliseconds(250)) {
      return -1;
    }
    if (submitted_slots_.empty()) {
      // Nothing was ever submitted through the pool: the reference count is
      // stuck for another reason, so re-baseline instead of stalling.
      for (std::size_t i = 0; i < count; ++i) {
        nv12_pool_[i].idle_refcount = slot_refcount_locked(i) - 1U;
      }
      pool_starved_since_ = {};
      return -1;
    }
    const int index = submitted_slots_.front();
    submitted_slots_.pop_front();
    if (unretired_outputs_ > 0) {
      --unretired_outputs_;
    }
    if (cached_slot_ == index) {
      cached_slot_ = -1;
    }
    pool_forced_reuse_.fetch_add(1, std::memory_order_relaxed);
    pool_starved_since_ = {};
    return index;
  }

  void commit_inflight_slot(int index) {
    std::lock_guard lock(pool_mutex_);
    if (index < 0 || static_cast<std::size_t>(index) >= nv12_pool_.size()) {
      return;
    }
    // A static-screen repeat resubmits the cached slot; never register the
    // same texture twice, or one HaveOutput would look like two retirements.
    if (std::find(submitted_slots_.begin(), submitted_slots_.end(), index) !=
        submitted_slots_.end()) {
      return;
    }
    submitted_slots_.push_back(index);
  }

  void release_inflight_slot() {
    std::lock_guard lock(pool_mutex_);
    if (submitted_slots_.empty()) {
      unretired_outputs_ = 0;
      return;
    }
    ++unretired_outputs_;
    sweep_retired_slots_locked();
    if (unretired_outputs_ > nv12_pool_.size() * 2 &&
        !submitted_slots_.empty()) {
      const int last_retired = submitted_slots_.front();
      submitted_slots_.pop_front();
      --unretired_outputs_;
      if (last_retired >= 0 &&
          static_cast<std::size_t>(last_retired) < nv12_pool_.size() &&
          slot_idle_locked(static_cast<std::size_t>(last_retired))) {
        cached_slot_ = last_retired;
      }
    }
  }

  // A frame the encoder never accepted must give its slot straight back.
  void rollback_slot(int index) {
    std::lock_guard lock(pool_mutex_);
    if (index < 0) {
      return;
    }
    if (static_cast<std::size_t>(index) >= nv12_pool_.size()) {
      return;
    }
    submitted_slots_.erase(
        std::remove(submitted_slots_.begin(), submitted_slots_.end(), index),
        submitted_slots_.end());
    // Deliberately keep cached_slot_: the retained texture still holds the
    // last encoded picture, and it is only reused once the pool can prove the
    // encoder released it.
  }

  // Drops all in-flight bookkeeping. Only safe once the MFT has been torn
  // down, because at that point nothing can still be reading a pool texture.
  void reset_slot_bookkeeping() {
    std::lock_guard lock(pool_mutex_);
    submitted_slots_.clear();
    unretired_outputs_ = 0;
    cached_slot_ = -1;
    pool_starved_since_ = {};
    pool_ready_ = !nv12_pool_.empty();
  }

  [[nodiscard]] bool has_cached_slot() const {
    std::lock_guard lock(pool_mutex_);
    return cached_slot_ >= 0;
  }

  // Claims the retained static-screen texture for a repeat submission.
  int take_cached_slot() {
    std::lock_guard lock(pool_mutex_);
    if (cached_slot_ < 0 ||
        static_cast<std::size_t>(cached_slot_) >= nv12_pool_.size()) {
      return -1;
    }
    if (!slot_reusable_locked(static_cast<std::size_t>(cached_slot_))) {
      // The previous repeat is still inside the MFT; resubmitting now would
      // feed the encoder a texture it is concurrently reading.
      return -1;
    }
    // Keep the slot marked as the static-screen source: while the repeat sits
    // in the MFT its buffer reference keeps acquire() away from the texture.
    return cached_slot_;
  }

  bool query_effective_cursor(POINT& pos_out, HCURSOR& cursor_out) {
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (GetCursorInfo(&ci) != FALSE && (ci.flags & CURSOR_SHOWING) != 0 &&
        ci.hCursor != nullptr) {
      pos_out = ci.ptScreenPos;
      cursor_out = ci.hCursor;
      return PtInRect(&monitor_rect_, pos_out) != FALSE;
    }
    const bool suppressed = ((ci.flags & CURSOR_SUPPRESSED) != 0);
    const bool no_mouse = (GetSystemMetrics(SM_MOUSEPRESENT) == 0);
    if ((suppressed || no_mouse) && cursor_fallback_probe_ &&
        cursor_fallback_probe_()) {
      if (GetCursorPos(&pos_out) == FALSE) {
        return false;
      }
      static const HCURSOR kArrow = LoadCursorW(nullptr, IDC_ARROW);
      cursor_out = ci.hCursor != nullptr ? ci.hCursor : kArrow;
      return cursor_out != nullptr &&
             PtInRect(&monitor_rect_, pos_out) != FALSE;
    }
    return false;
  }

  void restore_prev_cursor_patch() {
    if (!has_prev_cursor_patch_ || cursor_backup_ == nullptr ||
        vp_input_ == nullptr) {
      return;
    }
    const UINT pw = static_cast<UINT>(prev_cursor_patch_rect_.right -
                                      prev_cursor_patch_rect_.left);
    const UINT ph = static_cast<UINT>(prev_cursor_patch_rect_.bottom -
                                      prev_cursor_patch_rect_.top);
    if (pw > 0 && ph > 0) {
      const D3D11_BOX restore_box{0, 0, 0, pw, ph, 1};
      device_context_->CopySubresourceRegion(
          vp_input_.Get(), 0,
          static_cast<UINT>(prev_cursor_patch_rect_.left),
          static_cast<UINT>(prev_cursor_patch_rect_.top), 0,
          cursor_backup_.Get(), 0, &restore_box);
    }
    has_prev_cursor_patch_ = false;
  }

  bool poll_cursor_changed() {
    const auto now = std::chrono::steady_clock::now();
    if (last_monitor_rect_check_.time_since_epoch().count() == 0 ||
        (now - last_monitor_rect_check_) >= std::chrono::milliseconds(250)) {
      last_monitor_rect_check_ = now;
      bool rect_ok = false;
      if (target_monitor_ != nullptr) {
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(target_monitor_, &mi) != FALSE &&
            (target_device_name_w_.empty() ||
             _wcsicmp(mi.szDevice, target_device_name_w_.c_str()) == 0)) {
          monitor_rect_ = mi.rcMonitor;
          rect_ok = true;
        }
      }
      if (!rect_ok && !target_device_name_w_.empty()) {
        struct SearchCtx {
          const wchar_t* name;
          HMONITOR handle{};
          RECT rect{};
          bool found{false};
        } ctx{target_device_name_w_.c_str()};
        EnumDisplayMonitors(
            nullptr, nullptr,
            [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
              auto* s = reinterpret_cast<SearchCtx*>(lp);
              MONITORINFOEXW mi{};
              mi.cbSize = sizeof(mi);
              if (GetMonitorInfoW(mon, &mi) != FALSE &&
                  _wcsicmp(mi.szDevice, s->name) == 0) {
                s->handle = mon;
                s->rect = mi.rcMonitor;
                s->found = true;
                return FALSE;
              }
              return TRUE;
            },
            reinterpret_cast<LPARAM>(&ctx));
        if (ctx.found) {
          target_monitor_ = ctx.handle;
          monitor_rect_ = ctx.rect;
        }
      }
    }

    POINT pos{};
    HCURSOR cur = nullptr;
    const bool on_monitor = query_effective_cursor(pos, cur);
    const bool changed =
        (on_monitor != last_cursor_on_monitor_) ||
        (on_monitor &&
         (pos.x != last_cursor_pos_.x || pos.y != last_cursor_pos_.y ||
          cur != last_polled_cursor_handle_));
    last_cursor_on_monitor_ = on_monitor;
    last_polled_cursor_handle_ = on_monitor ? cur : nullptr;
    last_cursor_pos_ =
        on_monitor ? pos
                   : POINT{std::numeric_limits<LONG>::min(),
                           std::numeric_limits<LONG>::min()};
    return changed;
  }

  bool ensure_cursor_pipeline() {
    if (cursor_shader_failed_) {
      return false;
    }
    if (cursor_vs_ != nullptr && cursor_ps_ != nullptr &&
        cursor_blend_ != nullptr && cursor_sampler_ != nullptr &&
        cursor_raster_ != nullptr && cursor_cb_ != nullptr &&
        cursor_sprite_ != nullptr && cursor_sprite_srv_ != nullptr) {
      return true;
    }

    static constexpr char kCursorHlsl[] = R"(
cbuffer Params : register(b0) { float4 uv_rect; float4 color_params; };
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut main_vs(uint id : SV_VertexID) {
  float2 p = float2((id & 1u) ? 1.0 : 0.0, (id & 2u) ? 1.0 : 0.0);
  VSOut o;
  o.pos = float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
  o.uv = uv_rect.xy + p * uv_rect.zw;
  return o;
}
Texture2D spriteTex : register(t0);
SamplerState samp : register(s0);
float4 main_ps(VSOut i) : SV_Target {
  float4 c = spriteTex.Sample(samp, i.uv);
  if (color_params.x > 0.5 && c.a > 0.0001) {
    float3 unpremul = saturate(c.rgb / c.a);
    float3 lin = pow(max(unpremul, float3(0.00001, 0.00001, 0.00001)), 2.2) * color_params.y;
    return float4(lin * c.a, c.a);
  }
  return c;
}
)";
    ComPtr<ID3DBlob> vs_blob;
    ComPtr<ID3DBlob> ps_blob;
    if (FAILED(D3DCompile(kCursorHlsl, sizeof(kCursorHlsl) - 1, nullptr, nullptr,
                          nullptr, "main_vs", "vs_4_0", 0, 0, &vs_blob,
                          nullptr)) ||
        FAILED(D3DCompile(kCursorHlsl, sizeof(kCursorHlsl) - 1, nullptr, nullptr,
                          nullptr, "main_ps", "ps_4_0", 0, 0, &ps_blob,
                          nullptr))) {
      cursor_shader_failed_ = true;
      return false;
    }
    if (FAILED(device_->CreateVertexShader(vs_blob->GetBufferPointer(),
                                           vs_blob->GetBufferSize(), nullptr,
                                           &cursor_vs_)) ||
        FAILED(device_->CreatePixelShader(ps_blob->GetBufferPointer(),
                                          ps_blob->GetBufferSize(), nullptr,
                                          &cursor_ps_))) {
      cursor_shader_failed_ = true;
      return false;
    }

    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device_->CreateBlendState(&blend, &cursor_blend_))) {
      cursor_shader_failed_ = true;
      return false;
    }

    D3D11_SAMPLER_DESC samp{};
    samp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    samp.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(device_->CreateSamplerState(&samp, &cursor_sampler_))) {
      cursor_shader_failed_ = true;
      return false;
    }

    D3D11_RASTERIZER_DESC rast{};
    rast.FillMode = D3D11_FILL_SOLID;
    rast.CullMode = D3D11_CULL_NONE;
    if (FAILED(device_->CreateRasterizerState(&rast, &cursor_raster_))) {
      cursor_shader_failed_ = true;
      return false;
    }

    D3D11_BUFFER_DESC cb_desc{};
    cb_desc.ByteWidth = 32;
    cb_desc.Usage = D3D11_USAGE_DYNAMIC;
    cb_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device_->CreateBuffer(&cb_desc, nullptr, &cursor_cb_))) {
      cursor_shader_failed_ = true;
      return false;
    }

    D3D11_TEXTURE2D_DESC sprite_desc{};
    sprite_desc.Width = kCursorPatchSize;
    sprite_desc.Height = kCursorPatchSize;
    sprite_desc.MipLevels = 1;
    sprite_desc.ArraySize = 1;
    sprite_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sprite_desc.SampleDesc.Count = 1;
    sprite_desc.Usage = D3D11_USAGE_DEFAULT;
    sprite_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device_->CreateTexture2D(&sprite_desc, nullptr,
                                        &cursor_sprite_)) ||
        FAILED(device_->CreateShaderResourceView(cursor_sprite_.Get(), nullptr,
                                                 &cursor_sprite_srv_))) {
      cursor_shader_failed_ = true;
      return false;
    }
    return true;
  }

  bool update_cursor_sprite(HCURSOR cursor) {
    if (cursor == nullptr || cursor_sprite_ == nullptr) {
      return false;
    }
    if (cursor == cached_cursor_handle_ && cached_cursor_valid_) {
      return true;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!cached_cursor_valid_ && fallback_cursor_uploaded_ &&
        (now - last_cursor_retry_) < std::chrono::milliseconds(250)) {
      return true;
    }

    constexpr int kSize = static_cast<int>(kCursorPatchSize);
    cursor_premul_buf_.assign(static_cast<std::size_t>(kSize) * kSize, 0U);
    LONG hotspot_x = 0;
    LONG hotspot_y = 0;

    ICONINFO ii{};
    const bool ii_ok = (GetIconInfo(cursor, &ii) != FALSE);
    if (ii_ok) {
      hotspot_x = static_cast<LONG>(ii.xHotspot);
      hotspot_y = static_cast<LONG>(ii.yHotspot);
      if (ii.hbmMask != nullptr) DeleteObject(ii.hbmMask);
      if (ii.hbmColor != nullptr) DeleteObject(ii.hbmColor);
    }

    bool draw_ok = false;
    bool any_visible = false;
    if (ii_ok) {
      BITMAPINFO bmi{};
      bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
      bmi.bmiHeader.biWidth = kSize;
      bmi.bmiHeader.biHeight = -kSize;  // top-down
      bmi.bmiHeader.biPlanes = 1;
      bmi.bmiHeader.biBitCount = 32;
      bmi.bmiHeader.biCompression = BI_RGB;

      HDC screen_dc = GetDC(nullptr);
      if (screen_dc != nullptr) {
        HDC black_dc = CreateCompatibleDC(screen_dc);
        HDC white_dc = CreateCompatibleDC(screen_dc);
        void* black_bits = nullptr;
        void* white_bits = nullptr;
        HBITMAP black_bmp =
            black_dc != nullptr
                ? CreateDIBSection(black_dc, &bmi, DIB_RGB_COLORS, &black_bits,
                                   nullptr, 0)
                : nullptr;
        HBITMAP white_bmp =
            white_dc != nullptr
                ? CreateDIBSection(white_dc, &bmi, DIB_RGB_COLORS, &white_bits,
                                   nullptr, 0)
                : nullptr;

        if (black_dc != nullptr && white_dc != nullptr &&
            black_bmp != nullptr && white_bmp != nullptr &&
            black_bits != nullptr && white_bits != nullptr) {
          const HGDIOBJ old_b = SelectObject(black_dc, black_bmp);
          const HGDIOBJ old_w = SelectObject(white_dc, white_bmp);
          const std::size_t pixel_count =
              static_cast<std::size_t>(kSize) * kSize;
          std::memset(black_bits, 0x00, pixel_count * 4U);
          std::memset(white_bits, 0xFF, pixel_count * 4U);
          const BOOL d_black = DrawIconEx(black_dc, 0, 0, cursor, 0, 0, 0,
                                          nullptr, DI_NORMAL);
          const BOOL d_white = DrawIconEx(white_dc, 0, 0, cursor, 0, 0, 0,
                                          nullptr, DI_NORMAL);
          GdiFlush();

          if (d_black != FALSE && d_white != FALSE) {
            const auto* b_px = static_cast<const std::uint8_t*>(black_bits);
            const auto* w_px = static_cast<const std::uint8_t*>(white_bits);
            for (std::size_t i = 0; i < pixel_count; ++i) {
              const std::size_t off = i * 4U;
              const int bb = b_px[off + 0];
              const int bg = b_px[off + 1];
              const int br = b_px[off + 2];
              const int ba = b_px[off + 3];
              const int wb = w_px[off + 0];
              const int wg = w_px[off + 1];
              const int wr = w_px[off + 2];

              if (wb < bb || wg < bg || wr < br) {
                // Inverted XOR mask (e.g. I-beam): render a high-contrast dark
                // cursor stroke with soft alpha so it stays visible on light & dark.
                cursor_premul_buf_[i] =
                    (230U << 24U) | (22U << 16U) | (22U << 8U) | 22U;
                any_visible = true;
              } else if (ba > 0) {
                cursor_premul_buf_[i] =
                    (static_cast<std::uint32_t>(ba) << 24U) |
                    (static_cast<std::uint32_t>(br) << 16U) |
                    (static_cast<std::uint32_t>(bg) << 8U) |
                    static_cast<std::uint32_t>(bb);
                any_visible = true;
              } else {
                const int diff = ((wb - bb) + (wg - bg) + (wr - br)) / 3;
                const int alpha = std::clamp(255 - diff, 0, 255);
                if (alpha == 0) {
                  cursor_premul_buf_[i] = 0U;
                } else {
                  cursor_premul_buf_[i] =
                      (static_cast<std::uint32_t>(alpha) << 24U) |
                      (static_cast<std::uint32_t>(std::min(br, alpha)) << 16U) |
                      (static_cast<std::uint32_t>(std::min(bg, alpha)) << 8U) |
                      static_cast<std::uint32_t>(std::min(bb, alpha));
                  any_visible = true;
                }
              }
            }
            draw_ok = true;
          }
          SelectObject(black_dc, old_b);
          SelectObject(white_dc, old_w);
        }

        if (black_bmp != nullptr) DeleteObject(black_bmp);
        if (white_bmp != nullptr) DeleteObject(white_bmp);
        if (black_dc != nullptr) DeleteDC(black_dc);
        if (white_dc != nullptr) DeleteDC(white_dc);
        ReleaseDC(nullptr, screen_dc);
      }
    }

    if (!draw_ok || (!any_visible && is_standard_system_cursor(cursor))) {
      last_cursor_retry_ = now;
      if (!fallback_cursor_uploaded_) {
        build_fallback_arrow_premul(cursor_premul_buf_, kSize);
        device_context_->UpdateSubresource(cursor_sprite_.Get(), 0, nullptr,
                                           cursor_premul_buf_.data(),
                                           kSize * 4U, 0);
        fallback_cursor_uploaded_ = true;
      }
      cached_cursor_hotspot_ = {0, 0};
      cached_cursor_handle_ = nullptr;
      cached_cursor_valid_ = false;
      return true;
    }

    device_context_->UpdateSubresource(cursor_sprite_.Get(), 0, nullptr,
                                       cursor_premul_buf_.data(), kSize * 4U,
                                       0);
    cached_cursor_handle_ = cursor;
    cached_cursor_hotspot_ = {hotspot_x, hotspot_y};
    cached_cursor_valid_ = true;
    fallback_cursor_uploaded_ = false;
    return true;
  }

  void draw_cursor_on_vp_input() {
    if (cursor_backup_ == nullptr || vp_input_ == nullptr ||
        vp_input_rtv_ == nullptr || processor_width_ == 0 ||
        processor_height_ == 0 || !ensure_cursor_pipeline()) {
      return;
    }
    POINT cur_pos{};
    HCURSOR cur_handle = nullptr;
    if (!query_effective_cursor(cur_pos, cur_handle)) {
      return;
    }
    if (!update_cursor_sprite(cur_handle)) {
      return;
    }
    const int cx = cur_pos.x - monitor_rect_.left -
                   static_cast<int>(cached_cursor_hotspot_.x);
    const int cy = cur_pos.y - monitor_rect_.top -
                   static_cast<int>(cached_cursor_hotspot_.y);
    const int tex_w = static_cast<int>(processor_width_);
    const int tex_h = static_cast<int>(processor_height_);
    const int patch_x = std::max(0, cx);
    const int patch_y = std::max(0, cy);
    const int patch_right =
        std::min(tex_w, cx + static_cast<int>(kCursorPatchSize));
    const int patch_bottom =
        std::min(tex_h, cy + static_cast<int>(kCursorPatchSize));
    const int patch_w = patch_right - patch_x;
    const int patch_h = patch_bottom - patch_y;
    if (patch_w <= 0 || patch_h <= 0) {
      return;
    }

    const D3D11_BOX src_box{
        static_cast<UINT>(patch_x),
        static_cast<UINT>(patch_y),
        0,
        static_cast<UINT>(patch_x + patch_w),
        static_cast<UINT>(patch_y + patch_h),
        1,
    };
    device_context_->CopySubresourceRegion(cursor_backup_.Get(), 0, 0, 0, 0,
                                           vp_input_.Get(), 0, &src_box);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(device_context_->Map(cursor_cb_.Get(), 0,
                                       D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
      auto* params = static_cast<float*>(mapped.pData);
      constexpr float kInvSize = 1.0F / static_cast<float>(kCursorPatchSize);
      params[0] = static_cast<float>(patch_x - cx) * kInvSize;
      params[1] = static_cast<float>(patch_y - cy) * kInvSize;
      params[2] = static_cast<float>(patch_w) * kInvSize;
      params[3] = static_cast<float>(patch_h) * kInvSize;
      params[4] =
          (processor_format_ == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 1.0F : 0.0F;
      params[5] = 2.0F;
      params[6] = 0.0F;
      params[7] = 0.0F;
      device_context_->Unmap(cursor_cb_.Get(), 0);
    }

    ID3D11RenderTargetView* rtv = vp_input_rtv_.Get();
    ID3D11ShaderResourceView* srv = cursor_sprite_srv_.Get();
    ID3D11Buffer* cb = cursor_cb_.Get();
    ID3D11SamplerState* samp = cursor_sampler_.Get();
    D3D11_VIEWPORT vp{
        static_cast<FLOAT>(patch_x),
        static_cast<FLOAT>(patch_y),
        static_cast<FLOAT>(patch_w),
        static_cast<FLOAT>(patch_h),
        0.0F,
        1.0F,
    };
    const float blend_factor[4]{0.0F, 0.0F, 0.0F, 0.0F};
    device_context_->IASetInputLayout(nullptr);
    device_context_->IASetPrimitiveTopology(
        D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    device_context_->VSSetShader(cursor_vs_.Get(), nullptr, 0);
    device_context_->VSSetConstantBuffers(0, 1, &cb);
    device_context_->RSSetViewports(1, &vp);
    device_context_->RSSetState(cursor_raster_.Get());
    device_context_->PSSetShader(cursor_ps_.Get(), nullptr, 0);
    device_context_->PSSetConstantBuffers(0, 1, &cb);
    device_context_->PSSetShaderResources(0, 1, &srv);
    device_context_->PSSetSamplers(0, 1, &samp);
    device_context_->OMSetRenderTargets(1, &rtv, nullptr);
    device_context_->OMSetBlendState(cursor_blend_.Get(), blend_factor,
                                     0xFFFFFFFFU);
    device_context_->Draw(4, 0);

    // Unbind RTV and SRV immediately so VideoProcessorBlt never encounters a
    // D3D11 resource hazard when binding vp_input_view_.
    ID3D11RenderTargetView* null_rtv = nullptr;
    ID3D11ShaderResourceView* null_srv = nullptr;
    device_context_->OMSetRenderTargets(1, &null_rtv, nullptr);
    device_context_->PSSetShaderResources(0, 1, &null_srv);

    prev_cursor_patch_rect_ =
        RECT{patch_x, patch_y, patch_x + patch_w, patch_y + patch_h};
    has_prev_cursor_patch_ = true;
  }

  bool encode_cursor_only_frame(std::uint64_t now_us) {
    if (cursor_backup_ == nullptr || !has_valid_vp_input_ ||
        vp_input_ == nullptr || gpu_processor_failed_) {
      return false;
    }
    restore_prev_cursor_patch();
    draw_cursor_on_vp_input();
    received_frames_.fetch_add(1, std::memory_order_relaxed);
    return encode_copied_frame(last_vp_src_desc_, true, now_us);
  }

  bool copy_source_for_readback(ID3D11Texture2D* source,
                                D3D11_TEXTURE2D_DESC& desc_out,
                                bool& used_gpu_vp) {
    source->GetDesc(&desc_out);
    if (!gpu_processor_failed_ && ensure_processor(desc_out)) {
      device_context_->CopyResource(vp_input_.Get(), source);
      last_vp_src_desc_ = desc_out;
      has_valid_vp_input_ = true;
      has_prev_cursor_patch_ = false;
      draw_cursor_on_vp_input();
      used_gpu_vp = true;
      return true;
    }

    used_gpu_vp = false;
    if (bgra_staging_ == nullptr || bgra_w_ != desc_out.Width ||
        bgra_h_ != desc_out.Height) {
      bgra_staging_.Reset();
      D3D11_TEXTURE2D_DESC staging{};
      staging.Width = desc_out.Width;
      staging.Height = desc_out.Height;
      staging.MipLevels = 1;
      staging.ArraySize = 1;
      staging.Format = desc_out.Format;
      staging.SampleDesc.Count = 1;
      staging.Usage = D3D11_USAGE_STAGING;
      staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      if (FAILED(device_->CreateTexture2D(&staging, nullptr, &bgra_staging_))) {
        return false;
      }
      bgra_w_ = desc_out.Width;
      bgra_h_ = desc_out.Height;
    }
    device_context_->CopyResource(bgra_staging_.Get(), source);
    return true;
  }

  bool readback_nv12_to_cpu(ID3D11Texture2D* tex,
                            std::vector<std::uint8_t>& out) {
    device_context_->CopyResource(readback_.Get(), tex);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(device_context_->Map(readback_.Get(), 0, D3D11_MAP_READ, 0,
                                    &mapped))) {
      return false;
    }
    const std::size_t width = output_width_;
    const std::size_t height = output_height_;
    out.resize(width * height * 3U / 2U);
    for (std::size_t row = 0; row < height; ++row) {
      std::memcpy(
          out.data() + row * width,
          static_cast<const BYTE*>(mapped.pData) + row * mapped.RowPitch,
          width);
    }
    const std::size_t chroma_offset = width * height;
    const BYTE* chroma_source =
        static_cast<const BYTE*>(mapped.pData) + height * mapped.RowPitch;
    for (std::size_t row = 0; row < height / 2; ++row) {
      std::memcpy(out.data() + chroma_offset + row * width,
                  chroma_source + row * mapped.RowPitch, width);
    }
    device_context_->Unmap(readback_.Get(), 0);
    return true;
  }

  bool verify_nv12_nonzero(const std::vector<std::uint8_t>& out,
                           DXGI_FORMAT src_format) {
    if (vp_verified_ || (src_format != DXGI_FORMAT_B8G8R8A8_UNORM &&
                         src_format != DXGI_FORMAT_B8G8R8X8_UNORM)) {
      vp_verified_ = true;
      vp_zero_frames_ = 0;
      return true;
    }
    const std::size_t y_bytes =
        static_cast<std::size_t>(output_width_) * output_height_;
    const std::size_t uv_bytes = y_bytes / 2U;
    bool any_nonzero = false;
    const std::size_t step = std::max<std::size_t>(1, y_bytes / 32U);
    for (std::size_t pos = 0; pos < y_bytes; pos += step) {
      if (out[pos] != 0U) {
        any_nonzero = true;
        break;
      }
    }
    if (!any_nonzero && out.size() >= y_bytes + uv_bytes) {
      const std::size_t uv_step = std::max<std::size_t>(1, uv_bytes / 32U);
      for (std::size_t pos = y_bytes; pos < y_bytes + uv_bytes;
           pos += uv_step) {
        if (out[pos] != 0U) {
          any_nonzero = true;
          break;
        }
      }
    }
    if (any_nonzero) {
      vp_verified_ = true;
      vp_zero_frames_ = 0;
      return true;
    }
    // Newly attached virtual displays often output black frames for a moment
    // before DWM paints; only disable GPU VP after 30 consecutive all-zero
    // frames instead of permanently falling back on frame 1.
    ++vp_zero_frames_;
    if (vp_zero_frames_ >= 30) {
      gpu_processor_failed_ = true;
      return false;
    }
    return true;
  }

  bool encode_copied_frame(const D3D11_TEXTURE2D_DESC& desc, bool used_gpu_vp,
                           std::uint64_t timestamp_us) {
    const bool direct_gpu = capture_gpu_enabled_.load(std::memory_order_acquire);
    if (used_gpu_vp && !gpu_processor_failed_ && processor_ != nullptr &&
        vp_input_view_ != nullptr) {
      const int slot_index = acquire_nv12_slot();
      ComPtr<ID3D11Texture2D> transient_texture;
      ComPtr<ID3D11VideoProcessorOutputView> transient_view;
      ID3D11Texture2D* nv12 = nullptr;
      ID3D11VideoProcessorOutputView* output_view = nullptr;
      bool pool_ready = false;
      {
        std::lock_guard lock(pool_mutex_);
        pool_ready = pool_ready_;
      }
      if (slot_index >= 0) {
        // Take strong references instead of holding the pool lock: the
        // VideoProcessorBlt must not run under the bookkeeping mutex, and the
        // extra refs keep acquire_nv12_slot() from handing this texture out
        // again until the sample (and its buffer) is released.
        std::lock_guard lock(pool_mutex_);
        transient_texture =
            nv12_pool_[static_cast<std::size_t>(slot_index)].texture;
        transient_view = nv12_pool_[static_cast<std::size_t>(slot_index)].view;
        nv12 = transient_texture.Get();
        output_view = transient_view.Get();
      } else if (!pool_ready) {
        // Pool creation failed on this adapter: fall back to the old per-frame
        // allocation so streaming still works, just without the VRAM savings.
        D3D11_TEXTURE2D_DESC target{};
        target.Width = options_.width;
        target.Height = options_.height;
        target.MipLevels = 1;
        target.ArraySize = 1;
        target.Format = DXGI_FORMAT_NV12;
        target.SampleDesc.Count = 1;
        target.Usage = D3D11_USAGE_DEFAULT;
        target.BindFlags =
            D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device_->CreateTexture2D(&target, nullptr,
                                            &transient_texture))) {
          target.BindFlags = D3D11_BIND_RENDER_TARGET;
          if (FAILED(device_->CreateTexture2D(&target, nullptr,
                                              &transient_texture))) {
            return false;
          }
        }
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC view_desc{};
        view_desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        if (FAILED(video_device_->CreateVideoProcessorOutputView(
                transient_texture.Get(), enumerator_.Get(), &view_desc,
                &transient_view))) {
          return false;
        }
        nv12 = transient_texture.Get();
        output_view = transient_view.Get();
      } else {
        // Every pooled target is still inside the MFT: leave this frame queued
        // rather than clobber an in-flight input.
        dropped_frames_.fetch_add(1, std::memory_order_relaxed);
        return false;
      }
      D3D11_VIDEO_PROCESSOR_STREAM stream{};
      stream.Enable = TRUE;
      stream.pInputSurface = vp_input_view_.Get();
      if (SUCCEEDED(video_context_->VideoProcessorBlt(
              processor_.Get(), output_view, 0, 1, &stream))) {
        if (!vp_verified_) {
          if (!readback_nv12_to_cpu(nv12, last_nv12_) ||
              !verify_nv12_nonzero(last_nv12_, desc.Format)) {
            if (slot_index >= 0) {
              rollback_slot(slot_index);
            }
            return false;
          }
          if (!direct_gpu) {
            if (slot_index >= 0) {
              rollback_slot(slot_index);
            }
            submit_nv12(last_nv12_, timestamp_us);
            return true;
          }
        }
        if (direct_gpu) {
          // Defer copying into latest_nv12_ until an idle tick actually needs
          // it, avoiding an extra full-frame VRAM copy + lock contention on
          // every active frame.
          if (slot_index >= 0) {
            last_rendered_slot_ = slot_index;
            latest_nv12_dirty_ = true;
          } else if (latest_nv12_ != nullptr) {
            device_context_->CopyResource(latest_nv12_.Get(), nv12);
            has_latest_nv12_ = true;
            latest_nv12_dirty_ = false;
          }
          // Dispatch the GPU VideoProcessorBlt immediately before the MFT
          // worker thread consumes the NV12 surface on a separate thread.
          device_context_->Flush();
          // Only a non-pooled fallback texture needs a retained reference; a
          // pooled slot is pinned by the in-flight FIFO instead.
          transient_gpu_texture_ =
              slot_index >= 0 ? nullptr : transient_texture;
          const bool queued = submit_gpu_nv12(nv12, timestamp_us, slot_index);
          if (!queued && slot_index >= 0) {
            rollback_slot(slot_index);
          }
          return queued;
        }
        if (readback_nv12_to_cpu(nv12, last_nv12_)) {
          if (slot_index >= 0) {
            rollback_slot(slot_index);
          }
          submit_nv12(last_nv12_, timestamp_us);
          return true;
        }
      }
      if (slot_index >= 0) {
        rollback_slot(slot_index);
      }
      gpu_processor_failed_ = true;
      return false;
    }

    if (bgra_staging_ == nullptr) {
      return false;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(device_context_->Map(bgra_staging_.Get(), 0, D3D11_MAP_READ, 0,
                                    &mapped))) {
      return false;
    }
    convert_bgra_to_nv12(static_cast<const std::uint8_t*>(mapped.pData),
                         static_cast<int>(mapped.RowPitch),
                         static_cast<int>(desc.Width),
                         static_cast<int>(desc.Height), options_.width,
                         options_.height, last_nv12_);
    device_context_->Unmap(bgra_staging_.Get(), 0);
    submit_nv12(last_nv12_, timestamp_us);
    return true;
  }

  bool pump_async_events(std::uint64_t timestamp_us) {
    if (!is_async_mft_ || event_gen_ == nullptr) {
      return false;
    }
    if (event_bridge_ == nullptr) {
      event_bridge_ = std::make_shared<EventBridge>();
      event_bridge_->event = work_event_.get();
    }
    if (!async_event_armed_) {
      if (event_callback_ == nullptr) {
        event_callback_.Attach(new MftEventCallback(event_bridge_));
      }
      const HRESULT arm_hr =
          event_gen_->BeginGetEvent(event_callback_.Get(), nullptr);
      if (FAILED(arm_hr)) {
        return false;
      }
      async_event_armed_ = true;
    }
    bool processed = false;
    while (running_.load(std::memory_order_acquire)) {
      IMFAsyncResult* pending_result = nullptr;
      {
        std::lock_guard lock(event_bridge_->mutex);
        if (event_bridge_->results.empty()) {
          break;
        }
        pending_result = event_bridge_->results.front();
        event_bridge_->results.pop_front();
      }
      ComPtr<IMFAsyncResult> result;
      result.Attach(pending_result);
      ComPtr<IMFMediaEvent> event;
      const HRESULT hr = event_gen_->EndGetEvent(result.Get(), &event);
      async_event_armed_ = false;
      // Re-arm immediately: the MFT stops posting notifications (and the
      // stream stalls) until BeginGetEvent is called again.
      if (running_.load(std::memory_order_acquire) &&
          SUCCEEDED(event_gen_->BeginGetEvent(event_callback_.Get(), nullptr))) {
        async_event_armed_ = true;
      }
      if (!running_.load(std::memory_order_acquire)) {
        // stop() is waiting for this thread: hand the async result back so the
        // callback object can be released cleanly.
        break;
      }
      if (FAILED(hr) || event == nullptr) {
        break;
      }
      processed = true;
      MediaEventType type = MEUnknown;
      if (SUCCEEDED(event->GetType(&type))) {
        if (type == METransformNeedInput) {
          need_input_count_.fetch_add(1, std::memory_order_acq_rel);
        } else if (type == METransformHaveOutput) {
          // Drain first, retire second: the input texture is only guaranteed
          // to be free once ProcessOutput has handed the encoded sample back.
          // Retiring before the drain let the capture thread reuse a texture
          // the GPU was still reading.
          if (drain_output(timestamp_us)) {
            release_inflight_slot();
          }
        } else if (type == MEError) {
          HRESULT ev_hr = E_FAIL;
          (void)event->GetStatus(&ev_hr);
          last_encode_error_ = "async MFT MEError: " + hex_hr(ev_hr);
          ++consecutive_process_input_errors_;
          if (encoded_frames_.load(std::memory_order_relaxed) == 0 &&
              consecutive_process_input_errors_ >= 5) {
            (void)fallback_to_sync_encoder();
          }
          return processed;
        }
      }
    }
    return processed;
  }

  void release_async_event_bridge() {
    if (event_bridge_ != nullptr) {
      event_bridge_->alive.store(false, std::memory_order_release);
      if (event_bridge_->event != nullptr) {
        (void)SetEvent(event_bridge_->event);
      }
      std::lock_guard lock(event_bridge_->mutex);
      for (auto* result : event_bridge_->results) {
        if (result != nullptr) {
          result->Release();
        }
      }
      event_bridge_->results.clear();
    }
    async_event_armed_ = false;
    event_callback_.Reset();
    event_bridge_.reset();
  }

  bool fallback_to_sync_encoder() {
    if (sync_fallback_attempted_ || !is_async_mft_) {
      return false;
    }
    sync_fallback_attempted_ = true;
    const std::string stalled_name = status_summary();
    std::string fb_error;
    if (!create_encoder(fb_error, true)) {
      if (on_failure_) {
        on_failure_("异步编码器未出帧 (" + stalled_name +
                    ")，且同步回退失败: " + fb_error);
      }
      return false;
    }
    submitted_frames_ = 0;
    first_submit_time_ = {};
    consecutive_process_input_errors_ = 0;
    encode_pts_index_ = 0;
    submitted_timestamps_us_.clear();
    reset_slot_bookkeeping();
    transient_gpu_texture_.Reset();
    force_keyframe_.store(true, std::memory_order_release);
    return true;
  }

  bool submit_cached_frame(std::uint64_t now_us) {
    if (capture_gpu_enabled_.load(std::memory_order_acquire) &&
        !gpu_processor_failed_ && latest_nv12_dirty_ &&
        latest_nv12_ != nullptr && last_rendered_slot_ >= 0) {
      ComPtr<ID3D11Texture2D> src_tex;
      {
        std::lock_guard lock(pool_mutex_);
        if (static_cast<std::size_t>(last_rendered_slot_) < nv12_pool_.size()) {
          src_tex =
              nv12_pool_[static_cast<std::size_t>(last_rendered_slot_)].texture;
        }
      }
      if (src_tex != nullptr) {
        device_context_->CopyResource(latest_nv12_.Get(), src_tex.Get());
        has_latest_nv12_ = true;
      }
      latest_nv12_dirty_ = false;
    }
    if (capture_gpu_enabled_.load(std::memory_order_acquire) &&
        !gpu_processor_failed_ && has_latest_nv12_ && latest_nv12_ != nullptr) {
      const int slot = acquire_nv12_slot();
      if (slot >= 0) {
        ComPtr<ID3D11Texture2D> dst;
        {
          std::lock_guard lock(pool_mutex_);
          if (static_cast<std::size_t>(slot) < nv12_pool_.size()) {
            dst = nv12_pool_[static_cast<std::size_t>(slot)].texture;
          }
        }
        if (dst != nullptr) {
          device_context_->CopyResource(dst.Get(), latest_nv12_.Get());
          device_context_->Flush();
          const bool queued = submit_gpu_nv12(dst.Get(), now_us, slot);
          if (!queued) {
            rollback_slot(slot);
          }
          return queued;
        }
      }
    }
    if (capture_gpu_enabled_.load(std::memory_order_acquire) &&
        !gpu_processor_failed_ && has_cached_slot()) {
      const int slot = take_cached_slot();
      if (slot < 0) {
        return false;
      }
      ComPtr<ID3D11Texture2D> texture;
      {
        std::lock_guard lock(pool_mutex_);
        if (static_cast<std::size_t>(slot) < nv12_pool_.size()) {
          texture = nv12_pool_[static_cast<std::size_t>(slot)].texture;
        }
      }
      if (texture == nullptr) {
        return false;
      }
      // Track the repeat like any other submission so the pool will not hand
      // this texture out again until its HaveOutput retires it.
      const bool queued = submit_gpu_nv12(texture.Get(), now_us, slot);
      if (!queued) {
        rollback_slot(slot);
      }
      return queued;
    }
    if (capture_gpu_enabled_.load(std::memory_order_acquire) &&
        !gpu_processor_failed_ && transient_gpu_texture_ != nullptr) {
      return submit_gpu_nv12(transient_gpu_texture_.Get(), now_us);
    }
    if (last_nv12_.empty()) {
      capture_gdi_fallback();
    }
    if (!last_nv12_.empty()) {
      submit_nv12(last_nv12_, now_us);
      return true;
    }
    return false;
  }

  bool submit_gpu_nv12(ID3D11Texture2D* nv12, std::uint64_t timestamp_us,
                       int pool_slot = -1) {
    if (nv12 == nullptr || encoder_ == nullptr) {
      return false;
    }
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D),
                                          nv12, 0, FALSE,
                                          &buffer)) ||
        buffer == nullptr) {
      return false;
    }
    ComPtr<IMF2DBuffer> buf2d;
    DWORD contiguous_len = 0;
    if (SUCCEEDED(buffer.As(&buf2d)) && buf2d != nullptr &&
        SUCCEEDED(buf2d->GetContiguousLength(&contiguous_len)) &&
        contiguous_len > 0) {
      (void)buffer->SetCurrentLength(contiguous_len);
    }
    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample)) || sample == nullptr) {
      return false;
    }
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(static_cast<LONGLONG>(timestamp_us) * 10);
    sample->SetSampleDuration(
        10'000'000LL /
        std::max<int>(1, encoder_fps_.load(std::memory_order_acquire)));
    return queue_frame(std::move(sample), timestamp_us, true, pool_slot);
  }

  void submit_nv12(const std::vector<std::uint8_t>& nv12,
                   std::uint64_t timestamp_us) {
    if (nv12.empty() || encoder_ == nullptr) {
      return;
    }
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(nv12.size()), &buffer))) {
      return;
    }
    BYTE* dst = nullptr;
    if (FAILED(buffer->Lock(&dst, nullptr, nullptr))) {
      return;
    }
    std::memcpy(dst, nv12.data(), nv12.size());
    buffer->Unlock();
    buffer->SetCurrentLength(static_cast<DWORD>(nv12.size()));

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) {
      return;
    }
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(static_cast<LONGLONG>(timestamp_us) * 10);
    sample->SetSampleDuration(
        10'000'000LL /
        std::max<int>(1, encoder_fps_.load(std::memory_order_acquire)));
    (void)queue_frame(std::move(sample), timestamp_us, false);
  }

  bool submit_sample(IMFSample* sample, std::uint64_t timestamp_us,
                     bool is_gpu_sample, int pool_slot = -1) {
    if (sample == nullptr || encoder_ == nullptr) {
      return false;
    }
    const auto now = std::chrono::steady_clock::now();
    if (first_submit_time_.time_since_epoch().count() == 0) {
      first_submit_time_ = now;
    }

    if (is_async_mft_) {
      pump_async_events(timestamp_us);
      if (need_input_count_.load(std::memory_order_acquire) <= 0) {
        if (force_keyframe_.load(std::memory_order_acquire) &&
            now - last_idr_retry_ >= std::chrono::milliseconds(120)) {
          last_idr_retry_ = now;
          if (codec_api_ != nullptr) {
            VARIANT v{};
            VariantInit(&v);
            v.vt = VT_UI4;
            v.ulVal = 1;
            (void)codec_api_->SetValue(&kCodecApiVideoForceKeyFrame, &v);
          }
        }
        if (encoded_frames_.load(std::memory_order_relaxed) == 0 &&
            now - first_submit_time_ >= std::chrono::milliseconds(1500)) {
          (void)fallback_to_sync_encoder();
        }
        return false;
      }
    }

    const bool want_keyframe =
        force_keyframe_.load(std::memory_order_acquire);
    if (want_keyframe) {
      sample->SetUINT32(MFSampleExtension_CleanPoint, 1);
      if (codec_api_ != nullptr) {
        VARIANT v{};
        VariantInit(&v);
        v.vt = VT_UI4;
        v.ulVal = 1;
        (void)codec_api_->SetValue(&kCodecApiVideoForceKeyFrame, &v);
      }
    }

    // Feed uniform synthetic 100ns SampleTime/Duration to the MFT so its rate
    // controller / VBV leaky bucket never sees acquisition timer jitter, while
    // keeping true capture timestamps in submitted_timestamps_us_ for the wire.
    const int enc_fps =
        std::max<int>(1, encoder_fps_.load(std::memory_order_acquire));
    const LONGLONG dur_100ns = 10'000'000LL / enc_fps;
    (void)sample->SetSampleTime(
        static_cast<LONGLONG>(encode_pts_index_) * dur_100ns);
    (void)sample->SetSampleDuration(dur_100ns);

    const HRESULT hr = encoder_->ProcessInput(0, sample, 0);
    if (FAILED(hr)) {
      last_encode_error_ = "ProcessInput failed: " + hex_hr(hr);
      if (hr == MF_E_NOTACCEPTING) {
        return false;
      }
      ++consecutive_process_input_errors_;
      if (is_gpu_sample &&
          d3d11_encoder_aware_.load(std::memory_order_acquire) &&
          encoded_frames_.load(std::memory_order_relaxed) == 0 &&
          consecutive_process_input_errors_ >= 3) {
        disable_d3d11_encoder_ = true;
        std::string fb_error;
        if (create_encoder(fb_error, false)) {
          submitted_frames_ = 0;
          first_submit_time_ = {};
          consecutive_process_input_errors_ = 0;
          force_keyframe_.store(true, std::memory_order_release);
        } else if (on_failure_) {
          on_failure_("D3D11 零拷贝编码失败，回退失败: " + fb_error);
        }
      } else if (is_async_mft_ &&
                 encoded_frames_.load(std::memory_order_relaxed) == 0 &&
                 consecutive_process_input_errors_ >= 5) {
        (void)fallback_to_sync_encoder();
      } else if (consecutive_process_input_errors_ == 15 && on_failure_) {
        on_failure_(last_encode_error_);
      }
      return false;
    }
    if (want_keyframe) {
      force_keyframe_.store(false, std::memory_order_release);
      awaiting_forced_idr_ = true;
      forced_idr_submitted_at_ = now;
    }
    consecutive_process_input_errors_ = 0;
    ++submitted_frames_;
    ++encode_pts_index_;
    if (submitted_timestamps_us_.size() >= 32U) {
      submitted_timestamps_us_.pop_front();
    }
    submitted_timestamps_us_.push_back(timestamp_us);
    if (is_async_mft_) {
      commit_inflight_slot(pool_slot);
    } else if (pool_slot >= 0) {
      rollback_slot(pool_slot);
    }

    if (is_async_mft_) {
      int cur_need = need_input_count_.load(std::memory_order_acquire);
      while (cur_need > 0 &&
             !need_input_count_.compare_exchange_weak(
                 cur_need, cur_need - 1, std::memory_order_acq_rel)) {
      }
      pump_async_events(timestamp_us);
      if (encoded_frames_.load(std::memory_order_relaxed) == 0 &&
          (submitted_frames_ >= 20 ||
           (now - first_submit_time_) >= std::chrono::milliseconds(1500))) {
        (void)fallback_to_sync_encoder();
      }
    } else {
      (void)drain_output(timestamp_us);
    }
    return true;
  }

  bool drain_output(std::uint64_t timestamp_us) {
    int stream_changes = 0;
    bool produced_vcl = false;
    for (;;) {
      MFT_OUTPUT_STREAM_INFO info{};
      if (FAILED(encoder_->GetOutputStreamInfo(0, &info))) {
        return produced_vcl;
      }
      const bool mft_provides_samples =
          (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;
      ComPtr<IMFSample> sample;
      if (!mft_provides_samples) {
        if (FAILED(MFCreateSample(&sample)) || sample == nullptr) {
          return produced_vcl;
        }
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(MFCreateMemoryBuffer(
                std::max<DWORD>(info.cbSize, 64U * 1024U), &buffer)) ||
            buffer == nullptr) {
          return produced_vcl;
        }
        sample->AddBuffer(buffer.Get());
      }
      MFT_OUTPUT_DATA_BUFFER output{};
      output.dwStreamID = 0;
      output.pSample = sample.Get();
      DWORD status = 0;
      const HRESULT hr = encoder_->ProcessOutput(0, 1, &output, &status);
      if (output.pEvents != nullptr) {
        output.pEvents->Release();
      }
      if (hr == MF_E_TRANSFORM_STREAM_CHANGE ||
          (output.dwStatus & MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE) != 0) {
        if (mft_provides_samples && output.pSample != nullptr) {
          output.pSample->Release();
          output.pSample = nullptr;
        }
        if (++stream_changes < 4) {
          ComPtr<IMFMediaType> next_type;
          if (SUCCEEDED(encoder_->GetOutputAvailableType(0, 0, &next_type)) &&
              next_type != nullptr) {
            (void)encoder_->SetOutputType(0, next_type.Get(), 0);
          }
          continue;
        }
        return produced_vcl;
      }
      if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
        return produced_vcl;
      }
      if (FAILED(hr)) {
        last_encode_error_ = "ProcessOutput failed: " + hex_hr(hr);
        return produced_vcl;
      }
      ComPtr<IMFSample> produced;
      if (mft_provides_samples) {
        if (output.pSample != nullptr) {
          produced.Attach(output.pSample);
          output.pSample = nullptr;
        }
      } else {
        produced = sample;
      }
      if (produced == nullptr) {
        return produced_vcl;
      }
      ComPtr<IMFMediaBuffer> contiguous;
      produced->ConvertToContiguousBuffer(&contiguous);
      BYTE* data = nullptr;
      DWORD length = 0;
      if (contiguous == nullptr ||
          FAILED(contiguous->Lock(&data, nullptr, &length))) {
        return produced_vcl;
      }
      std::vector<std::uint8_t> raw(data, data + length);
      contiguous->Unlock();

      auto annex_b = deskmate::platform::to_annex_b(raw, options_.hevc);
      const auto inline_sets =
          deskmate::platform::collect_parameter_sets(annex_b, options_.hevc);
      if (!inline_sets.empty()) {
        cached_param_sets_ = inline_sets;
      }
      if (!annex_b_has_vcl_nal(annex_b, options_.hevc)) {
        if (is_async_mft_) {
          return produced_vcl;
        }
        continue;
      }

      bool keyframe = false;
      for (const auto& unit : deskmate::platform::split_annex_b(annex_b)) {
        if (unit.size > 0 &&
            deskmate::platform::is_keyframe_nal(annex_b[unit.offset],
                                                options_.hevc)) {
          keyframe = true;
          break;
        }
      }
      if (keyframe) {
        awaiting_forced_idr_ = false;
      } else if (awaiting_forced_idr_ &&
                 (std::chrono::steady_clock::now() - forced_idr_submitted_at_) >=
                     std::chrono::milliseconds(50)) {
        awaiting_forced_idr_ = false;
        force_keyframe_.store(true, std::memory_order_release);
      }
      // Only prepend cached parameter sets when the MFT did not already emit
      // them inline with this IDR frame (prevents duplicate SPS/PPS).
      if (keyframe && inline_sets.empty() && !cached_param_sets_.empty()) {
        annex_b.insert(annex_b.begin(), cached_param_sets_.begin(),
                       cached_param_sets_.end());
      }

      std::uint64_t out_timestamp_us = timestamp_us;
      if (!submitted_timestamps_us_.empty()) {
        out_timestamp_us = submitted_timestamps_us_.front();
        submitted_timestamps_us_.pop_front();
      } else if (out_timestamp_us == 0) {
        out_timestamp_us = current_time_us();
      }
      if (out_timestamp_us <= last_emitted_timestamp_us_) {
        out_timestamp_us = last_emitted_timestamp_us_ + 1U;
      }
      last_emitted_timestamp_us_ = out_timestamp_us;

      encoded_frames_.fetch_add(1, std::memory_order_relaxed);
      if (keyframe) {
        keyframe_count_.fetch_add(1, std::memory_order_relaxed);
      }
      {
        const std::uint64_t emit_now_us = current_time_us();
        const std::uint64_t frame_bytes = annex_b.size();
        const std::uint64_t gap_us =
            (last_enc_emit_us_ > 0 && emit_now_us >= last_enc_emit_us_)
                ? (emit_now_us - last_enc_emit_us_)
                : 0ULL;
        last_enc_emit_us_ = emit_now_us;
        if (enc_win_start_us_ == 0 ||
            (emit_now_us - enc_win_start_us_) >= 5'000'000ULL) {
          enc_gap_max_us_.store(std::max(enc_win_gap_max_us_, gap_us),
                                std::memory_order_relaxed);
          max_frame_bytes_.store(std::max(enc_win_max_bytes_, frame_bytes),
                                 std::memory_order_relaxed);
          enc_win_start_us_ = emit_now_us;
          enc_win_gap_max_us_ = gap_us;
          enc_win_max_bytes_ = frame_bytes;
        } else {
          if (gap_us > enc_win_gap_max_us_) {
            enc_win_gap_max_us_ = gap_us;
            if (gap_us > enc_gap_max_us_.load(std::memory_order_relaxed)) {
              enc_gap_max_us_.store(gap_us, std::memory_order_relaxed);
            }
          }
          if (frame_bytes > enc_win_max_bytes_) {
            enc_win_max_bytes_ = frame_bytes;
            if (frame_bytes > max_frame_bytes_.load(std::memory_order_relaxed)) {
              max_frame_bytes_.store(frame_bytes, std::memory_order_relaxed);
            }
          }
        }
      }
      produced_vcl = true;
      EncodedAccessUnit unit;
      unit.annex_b = std::move(annex_b);
      unit.timestamp_us = out_timestamp_us;
      unit.keyframe = keyframe;
      if (on_frame_) {
        on_frame_(std::move(unit));
      }
      if (is_async_mft_) {
        // Async MFT emits one METransformHaveOutput per output sample.
        return produced_vcl;
      }
    }
  }

  CaptureOptions options_{};
  FrameCallback on_frame_;
  FailureCallback on_failure_;
  std::function<bool()> is_congested_;
  std::function<bool()> cursor_fallback_probe_;
  std::atomic<bool> running_{false};
  std::atomic<bool> force_keyframe_{true};
  std::atomic<std::uint64_t> encoded_frames_{0};
  std::atomic<std::uint64_t> received_frames_{0};
  std::atomic<std::uint64_t> dropped_frames_{0};
  std::atomic<std::uint64_t> keyframe_count_{0};
  std::atomic<std::uint64_t> pool_forced_reuse_{0};
  std::atomic<std::uint64_t> usb_cong_skips_{0};
  std::atomic<std::uint64_t> mft_cong_skips_{0};
  std::atomic<std::uint64_t> dupl_lost_count_{0};
  std::atomic<std::uint64_t> cache_fail_count_{0};
  std::atomic<bool> dupl_null_{false};
  std::atomic<bool> gdi_active_{false};
  std::atomic<std::uint64_t> cap_gap_max_us_{0};
  std::atomic<std::uint64_t> enc_gap_max_us_{0};
  std::atomic<std::uint64_t> max_frame_bytes_{0};
  std::atomic<std::uint64_t> wait_max_us_{0};
  std::atomic<std::uint64_t> loop_max_us_{0};
  std::uint64_t wait_win_start_us_{0};
  std::uint64_t wait_win_max_us_{0};
  std::uint64_t loop_win_start_us_{0};
  std::uint64_t loop_win_max_us_{0};
  std::uint64_t last_cap_submit_us_{0};
  std::uint64_t cap_win_start_us_{0};
  std::uint64_t cap_win_max_us_{0};
  std::uint64_t last_enc_emit_us_{0};
  std::uint64_t enc_win_start_us_{0};
  std::uint64_t enc_win_gap_max_us_{0};
  std::uint64_t enc_win_max_bytes_{0};
  bool mf_started_{false};
  bool is_async_mft_{false};
  std::atomic<bool> d3d11_encoder_aware_{false};
  std::atomic<bool> capture_gpu_enabled_{false};
  bool disable_d3d11_encoder_{false};
  bool gpu_processor_failed_{false};
  bool vp_verified_{false};
  int vp_zero_frames_{0};
  bool gdi_fallback_mode_{false};
  bool sync_fallback_attempted_{false};
  std::atomic<int> need_input_count_{0};
  std::atomic<int> encoder_fps_{60};
  [[maybe_unused]] int monitor_refresh_hz_{0};
  int submitted_frames_{0};
  int consecutive_process_input_errors_{0};
  std::chrono::steady_clock::time_point first_submit_time_{};
  std::uint64_t encode_pts_index_{0};
  std::deque<std::uint64_t> submitted_timestamps_us_;
  std::uint64_t last_emitted_timestamp_us_{0};
  mutable std::mutex name_mutex_;
  std::string encoder_name_;
  std::string gop_status_;
  std::string last_encode_error_;
  HMONITOR target_monitor_{nullptr};
  std::wstring target_device_name_w_;
  RECT monitor_rect_{};
  std::thread capture_thread_;
  std::thread encoder_thread_;
  LatestFrameQueue<PendingFrame, 1> pending_frames_;
  struct EventHandleDeleter {
    void operator()(void* handle) const {
      if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
        (void)CloseHandle(handle);
      }
    }
  };
  std::unique_ptr<void, EventHandleDeleter> work_event_;
  std::unique_ptr<void, EventHandleDeleter> capture_wait_event_;
  std::unique_ptr<void, EventHandleDeleter> pacing_timer_;
  std::shared_ptr<EventBridge> event_bridge_;
  ComPtr<IMFAsyncCallback> event_callback_;
  bool async_event_armed_{false};
  std::chrono::steady_clock::time_point last_duplication_retry_{};
  std::atomic<bool> reopen_now_{false};
  int access_denied_streak_{0};
  std::chrono::steady_clock::time_point last_idr_retry_{};
  bool awaiting_forced_idr_{false};
  std::chrono::steady_clock::time_point forced_idr_submitted_at_{};

  ComPtr<ID3D11Device> device_;
  ComPtr<ID3D11DeviceContext> device_context_;
  ComPtr<IMFDXGIDeviceManager> dxgi_manager_;
  UINT dxgi_reset_token_{0};
  ComPtr<IDXGIOutput> output_;
  ComPtr<IDXGIOutputDuplication> duplication_;
  ComPtr<ID3D11VideoDevice> video_device_;
  ComPtr<ID3D11VideoContext> video_context_;
  ComPtr<ID3D11VideoProcessorEnumerator> enumerator_;
  ComPtr<ID3D11VideoProcessor> processor_;
  ComPtr<ID3D11VideoProcessorInputView> vp_input_view_;
  ComPtr<ID3D11RenderTargetView> vp_input_rtv_;
  ComPtr<ID3D11Texture2D> vp_input_;
  D3D11_TEXTURE2D_DESC last_vp_src_desc_{};
  bool has_valid_vp_input_{false};
  bool vp_frame_unencoded_{false};
  static constexpr UINT kCursorPatchSize = 128;
  ComPtr<ID3D11Texture2D> cursor_backup_;
  ComPtr<ID3D11Texture2D> cursor_sprite_;
  ComPtr<ID3D11ShaderResourceView> cursor_sprite_srv_;
  ComPtr<ID3D11VertexShader> cursor_vs_;
  ComPtr<ID3D11PixelShader> cursor_ps_;
  ComPtr<ID3D11BlendState> cursor_blend_;
  ComPtr<ID3D11SamplerState> cursor_sampler_;
  ComPtr<ID3D11RasterizerState> cursor_raster_;
  ComPtr<ID3D11Buffer> cursor_cb_;
  bool cursor_shader_failed_{false};
  HCURSOR cached_cursor_handle_{nullptr};
  POINT cached_cursor_hotspot_{};
  bool cached_cursor_valid_{false};
  bool fallback_cursor_uploaded_{false};
  std::chrono::steady_clock::time_point last_cursor_retry_{};
  std::vector<std::uint32_t> cursor_premul_buf_;
  RECT prev_cursor_patch_rect_{};
  bool has_prev_cursor_patch_{false};
  std::chrono::steady_clock::time_point last_monitor_rect_check_{};
  POINT last_cursor_pos_{std::numeric_limits<LONG>::min(),
                         std::numeric_limits<LONG>::min()};
  bool last_cursor_on_monitor_{false};
  HCURSOR last_polled_cursor_handle_{nullptr};
  struct Nv12Slot {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11VideoProcessorOutputView> view;
    // Texture refcount when nothing but the pool and its output view hold it.
    // Comparing against this tells us the MFT has released the input.
    ULONG idle_refcount{};
  };
  static constexpr std::size_t kNv12PoolSize = 12;
  mutable std::mutex pool_mutex_;
  std::vector<Nv12Slot> nv12_pool_;
  std::deque<int> submitted_slots_;
  std::size_t unretired_outputs_{0};
  std::size_t nv12_next_{0};
  int cached_slot_{-1};
  std::chrono::steady_clock::time_point pool_starved_since_{};
  ComPtr<ID3D11Texture2D> latest_nv12_;
  bool has_latest_nv12_{false};
  bool latest_nv12_dirty_{false};
  int last_rendered_slot_{-1};
  ComPtr<ID3D11Texture2D> transient_gpu_texture_;
  bool pool_ready_{false};
  ComPtr<ID3D11Texture2D> readback_;
  ComPtr<ID3D11Texture2D> bgra_staging_;
  UINT processor_width_{};
  UINT processor_height_{};
  DXGI_FORMAT processor_format_{DXGI_FORMAT_UNKNOWN};
  UINT output_width_{};
  UINT output_height_{};
  UINT bgra_w_{};
  UINT bgra_h_{};

  ComPtr<IMFTransform> encoder_;
  ComPtr<IMFMediaEventGenerator> event_gen_;
  ComPtr<ICodecAPI> codec_api_;
  std::vector<std::uint8_t> cached_param_sets_;
  std::vector<std::uint8_t> last_nv12_;
};

}  // namespace

std::unique_ptr<CaptureEncoder> make_capture_encoder() {
  return std::make_unique<DxgiCaptureEncoder>();
}

std::vector<MonitorInfo> enumerate_monitors() {
  std::vector<MonitorInfo> monitors;
  EnumDisplayMonitors(
      nullptr, nullptr,
      [](HMONITOR monitor, HDC, LPRECT, LPARAM context) -> BOOL {
        auto* out = reinterpret_cast<std::vector<MonitorInfo>*>(context);
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info)) {
          MonitorInfo entry;
          entry.handle = reinterpret_cast<std::uintptr_t>(monitor);
          entry.name = wide_to_utf8(info.szDevice);
          entry.display_id = stable_display_id(
              entry.name, static_cast<std::uint32_t>(out->size() + 1));

          std::string adapter_name;
          std::string adapter_id;
          DISPLAY_DEVICEW adapter_dd{};
          adapter_dd.cb = sizeof(adapter_dd);
          for (DWORD dev_idx = 0;
               EnumDisplayDevicesW(nullptr, dev_idx, &adapter_dd, 0);
               ++dev_idx) {
            if (_wcsicmp(adapter_dd.DeviceName, info.szDevice) == 0) {
              adapter_name = wide_to_utf8(adapter_dd.DeviceString);
              adapter_id = wide_to_utf8(adapter_dd.DeviceID);
              break;
            }
            ZeroMemory(&adapter_dd, sizeof(adapter_dd));
            adapter_dd.cb = sizeof(adapter_dd);
          }

          std::string monitor_name;
          std::string monitor_id;
          DISPLAY_DEVICEW mon_dd{};
          mon_dd.cb = sizeof(mon_dd);
          if (EnumDisplayDevicesW(info.szDevice, 0, &mon_dd, 0)) {
            monitor_name = wide_to_utf8(mon_dd.DeviceString);
            monitor_id = wide_to_utf8(mon_dd.DeviceID);
          }

          entry.is_virtual = is_virtual_display_adapter_name(adapter_name) ||
                             is_virtual_display_adapter_name(adapter_id) ||
                             is_virtual_display_adapter_name(monitor_name) ||
                             is_virtual_display_adapter_name(monitor_id);
          if (entry.is_virtual && !adapter_name.empty()) {
            entry.friendly_name = adapter_name;
          } else if (!monitor_name.empty()) {
            entry.friendly_name = monitor_name;
          } else if (!adapter_name.empty()) {
            entry.friendly_name = adapter_name;
          } else {
            entry.friendly_name = entry.name;
          }

          entry.left = info.rcMonitor.left;
          entry.top = info.rcMonitor.top;
          entry.width = info.rcMonitor.right - info.rcMonitor.left;
          entry.height = info.rcMonitor.bottom - info.rcMonitor.top;
          DEVMODEW mode{};
          mode.dmSize = sizeof(mode);
          if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS,
                                   &mode) != 0 &&
              mode.dmDisplayFrequency > 1) {
            entry.refresh_hz = static_cast<int>(mode.dmDisplayFrequency);
          } else {
            entry.refresh_hz = 60;
          }
          entry.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
          out->push_back(std::move(entry));
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&monitors));
  return monitors;
}

std::vector<std::string> list_monitors() {
  std::vector<std::string> monitors;
  std::size_t index = 0;
  for (const auto& monitor : enumerate_monitors()) {
    char line[512]{};
    std::snprintf(line, sizeof(line), "%zu|%s|%dx%d@%d%s", index++,
                  monitor.name.c_str(), monitor.width, monitor.height,
                  monitor.refresh_hz, monitor.primary ? "|primary" : "");
    monitors.emplace_back(line);
  }
  return monitors;
}

bool probe_hevc_encoder_available() {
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
            available = try_configure_mft_types(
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

bool arrange_extended_monitors(
    const std::vector<std::pair<std::uintptr_t, int>>& monitor_positions) {
  if (monitor_positions.empty()) {
    return false;
  }
  const auto monitors = enumerate_monitors();
  const MonitorInfo* primary = nullptr;
  for (const auto& m : monitors) {
    if (m.primary) {
      primary = &m;
      break;
    }
  }
  if (primary == nullptr && !monitors.empty()) {
    primary = &monitors.front();
  }
  if (primary == nullptr) {
    return false;
  }

  auto find_monitor = [&](std::uintptr_t handle) -> const MonitorInfo* {
    for (const auto& m : monitors) {
      if (m.handle == handle && !m.primary) {
        return &m;
      }
    }
    return nullptr;
  };

  struct Placement {
    const MonitorInfo* info;
    int x;
    int y;
  };
  std::vector<Placement> placements;

  std::vector<const MonitorInfo*> right_list, left_list, top_list, bottom_list;
  for (const auto& [handle, pos] : monitor_positions) {
    const auto* info = find_monitor(handle);
    if (info == nullptr) {
      continue;
    }
    switch (pos) {
      case 0:
        right_list.push_back(info);
        break;
      case 1:
        left_list.push_back(info);
        break;
      case 2:
        top_list.push_back(info);
        break;
      case 3:
        bottom_list.push_back(info);
        break;
      default:
        right_list.push_back(info);
        break;
    }
  }

  // Compute the bounding box of all fixed monitors not managed by this
  // arrangement (primary + any existing physical secondary monitors) so new
  // virtual displays are placed outside them without overlapping.
  int fixed_left = primary->left;
  int fixed_top = primary->top;
  int fixed_right = primary->left + primary->width;
  int fixed_bottom = primary->top + primary->height;
  for (const auto& m : monitors) {
    bool managed = false;
    for (const auto& [handle, pos] : monitor_positions) {
      (void)pos;
      if (m.handle == handle && !m.primary) {
        managed = true;
        break;
      }
    }
    if (!managed) {
      fixed_left = std::min(fixed_left, m.left);
      fixed_top = std::min(fixed_top, m.top);
      fixed_right = std::max(fixed_right, m.left + m.width);
      fixed_bottom = std::max(fixed_bottom, m.top + m.height);
    }
  }

  const int p_top = primary->top;
  const int p_mid_x = fixed_left + (fixed_right - fixed_left) / 2;

  int cursor_x = fixed_right;
  for (const auto* info : right_list) {
    const int y = p_top + (primary->height - info->height) / 2;
    placements.push_back({info, cursor_x, y});
    cursor_x += info->width;
  }

  int left_edge = fixed_left;
  for (const auto* info : left_list) {
    const int x = left_edge - info->width;
    const int y = p_top + (primary->height - info->height) / 2;
    placements.push_back({info, x, y});
    left_edge = x;
  }

  if (!top_list.empty()) {
    int total_w = 0;
    for (const auto* info : top_list) {
      total_w += info->width;
    }
    int x = p_mid_x - total_w / 2;
    int top_edge = fixed_top;
    for (const auto* info : top_list) {
      placements.push_back({info, x, top_edge - info->height});
      x += info->width;
    }
  }

  if (!bottom_list.empty()) {
    int total_w = 0;
    for (const auto* info : bottom_list) {
      total_w += info->width;
    }
    int x = p_mid_x - total_w / 2;
    for (const auto* info : bottom_list) {
      placements.push_back({info, x, fixed_bottom});
      x += info->width;
    }
  }

  if (placements.empty()) {
    return false;
  }

  bool any_changed = false;
  for (const auto& item : placements) {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(reinterpret_cast<HMONITOR>(item.info->handle), &mi)) {
      continue;
    }
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) {
      continue;
    }
    if (dm.dmPosition.x == item.x && dm.dmPosition.y == item.y) {
      continue;
    }
    dm.dmFields = DM_POSITION;
    dm.dmPosition.x = item.x;
    dm.dmPosition.y = item.y;
    const LONG res = ChangeDisplaySettingsExW(
        mi.szDevice, &dm, nullptr, CDS_UPDATEREGISTRY | CDS_NORESET, nullptr);
    if (res == DISP_CHANGE_SUCCESSFUL) {
      any_changed = true;
    }
  }
  if (!any_changed) {
    return true;
  }
  return ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr) ==
         DISP_CHANGE_SUCCESSFUL;
}

bool apply_monitor_layout(const std::vector<MonitorPlacement>& placements) {
  if (placements.empty()) {
    return false;
  }
  const auto monitors = enumerate_monitors();
  bool any_changed = false;
  for (const auto& p : placements) {
    std::wstring dev_name_w;
    if (!p.device_name.empty()) {
      dev_name_w = utf8_to_wide(p.device_name);
    } else if (p.handle != 0) {
      MONITORINFOEXW mi{};
      mi.cbSize = sizeof(mi);
      if (GetMonitorInfoW(reinterpret_cast<HMONITOR>(p.handle), &mi)) {
        dev_name_w = mi.szDevice;
      }
    }
    if (dev_name_w.empty()) {
      for (const auto& m : monitors) {
        if (m.handle == p.handle && !m.name.empty()) {
          dev_name_w = utf8_to_wide(m.name);
          break;
        }
      }
    }
    if (dev_name_w.empty()) {
      continue;
    }
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(dev_name_w.c_str(), ENUM_CURRENT_SETTINGS, &dm)) {
      continue;
    }
    if (dm.dmPosition.x == p.left && dm.dmPosition.y == p.top) {
      continue;
    }
    dm.dmFields = DM_POSITION;
    dm.dmPosition.x = p.left;
    dm.dmPosition.y = p.top;
    const LONG res = ChangeDisplaySettingsExW(
        dev_name_w.c_str(), &dm, nullptr, CDS_UPDATEREGISTRY | CDS_NORESET,
        nullptr);
    if (res == DISP_CHANGE_SUCCESSFUL) {
      any_changed = true;
    }
  }
  if (!any_changed) {
    return true;
  }
  return ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr) ==
         DISP_CHANGE_SUCCESSFUL;
}

}  // namespace deskmate::windows

#else

namespace deskmate::windows {

std::unique_ptr<CaptureEncoder> make_capture_encoder() {
  class Unsupported final : public CaptureEncoder {
   public:
    bool start(const CaptureOptions&, FrameCallback, FailureCallback,
               std::string& error) override {
      error = "Windows capture is only available in a Windows build";
      return false;
    }
    void request_keyframe() override {}
    void stop() override {}
    [[nodiscard]] bool running() const override { return false; }
  };
  return std::make_unique<Unsupported>();
}

std::vector<MonitorInfo> enumerate_monitors() { return {}; }

std::vector<std::string> list_monitors() { return {}; }

bool probe_hevc_encoder_available() { return false; }

bool arrange_extended_monitors(
    const std::vector<std::pair<std::uintptr_t, int>>&) {
  return false;
}

bool apply_monitor_layout(const std::vector<MonitorPlacement>&) {
  return false;
}

}  // namespace deskmate::windows

#endif
