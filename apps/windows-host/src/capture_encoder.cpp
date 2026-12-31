#include "capture_encoder_internal.hpp"
#include "capture_encoder_async.hpp"
#include "winrt_wgc_abi.hpp"
#include "deskmate/platform/annex_b.hpp"
#include "deskmate/windows/color_convert.hpp"
#include "deskmate/windows/host_state.hpp"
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
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

#ifdef _WIN32
#include <avrt.h>

#ifdef _MSC_VER
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "avrt.lib")
#endif

namespace deskmate::windows {
namespace {

using Microsoft::WRL::ComPtr;
using namespace capture_detail;

UINT query_system_dpi() {
  using GetDpiForSystemFn = UINT(WINAPI*)();
  static const auto fn = reinterpret_cast<GetDpiForSystemFn>(
      GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem"));
  if (fn != nullptr) {
    const UINT dpi = fn();
    if (dpi >= 48U && dpi <= 576U) {
      return dpi;
    }
  }
  return 96U;
}

UINT query_monitor_effective_dpi(HMONITOR monitor) {
  if (monitor == nullptr) {
    return 96U;
  }
  using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
  static const auto fn = []() -> GetDpiForMonitorFn {
    HMODULE mod = LoadLibraryW(L"Shcore.dll");
    if (mod == nullptr) {
      return nullptr;
    }
    return reinterpret_cast<GetDpiForMonitorFn>(
        GetProcAddress(mod, "GetDpiForMonitor"));
  }();
  if (fn != nullptr) {
    UINT dpi_x = 96U;
    UINT dpi_y = 96U;
    // MDT_EFFECTIVE_DPI == 0
    if (SUCCEEDED(fn(monitor, 0, &dpi_x, &dpi_y)) && dpi_x >= 48U &&
        dpi_x <= 576U) {
      return dpi_x;
    }
  }
  return 96U;
}

struct OutputColorState {
  DXGI_COLOR_SPACE_TYPE color_space{DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709};
  float sdr_white_nits{80.0F};
  bool advanced_color_enabled{false};
};

bool resolve_display_config_target(const std::wstring& device_name_w,
                                   std::uint32_t hint_adapter_low,
                                   std::int32_t hint_adapter_high,
                                   std::uint32_t hint_target_id,
                                   LUID& adapter_out, UINT32& target_out) {
  if (hint_target_id != 0U) {
    adapter_out.LowPart = static_cast<DWORD>(hint_adapter_low);
    adapter_out.HighPart = hint_adapter_high;
    target_out = hint_target_id;
    return true;
  }
  if (device_name_w.empty()) {
    return false;
  }
  for (int attempt = 0; attempt < 3; ++attempt) {
    UINT32 path_count = 0;
    UINT32 mode_count = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count,
                                    &mode_count) != ERROR_SUCCESS ||
        path_count == 0) {
      return false;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
    const LONG rc = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count,
                                       paths.data(), &mode_count, modes.data(),
                                       nullptr);
    if (rc == ERROR_INSUFFICIENT_BUFFER) {
      continue;
    }
    if (rc != ERROR_SUCCESS) {
      return false;
    }
    for (UINT32 i = 0; i < path_count; ++i) {
      DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
      src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
      src_name.header.size = sizeof(src_name);
      src_name.header.adapterId = paths[i].sourceInfo.adapterId;
      src_name.header.id = paths[i].sourceInfo.id;
      if (DisplayConfigGetDeviceInfo(&src_name.header) == ERROR_SUCCESS &&
          _wcsicmp(src_name.viewGdiDeviceName, device_name_w.c_str()) == 0) {
        adapter_out = paths[i].targetInfo.adapterId;
        target_out = paths[i].targetInfo.id;
        return true;
      }
    }
    return false;
  }
  return false;
}

OutputColorState query_output_color_state(IDXGIOutput* output,
                                          const std::wstring& device_name_w,
                                          std::uint32_t hint_adapter_low,
                                          std::int32_t hint_adapter_high,
                                          std::uint32_t hint_target_id) {
  OutputColorState state{};
  if (output != nullptr) {
    ComPtr<IDXGIOutput6> output6;
    if (SUCCEEDED(output->QueryInterface(IID_PPV_ARGS(&output6))) &&
        output6 != nullptr) {
      DXGI_OUTPUT_DESC1 desc1{};
      if (SUCCEEDED(output6->GetDesc1(&desc1))) {
        state.color_space = desc1.ColorSpace;
      }
    }
  }
  LUID adapter_id{};
  UINT32 target_id = 0;
  if (resolve_display_config_target(device_name_w, hint_adapter_low,
                                    hint_adapter_high, hint_target_id,
                                    adapter_id, target_id)) {
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO aci{};
    aci.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
    aci.header.size = sizeof(aci);
    aci.header.adapterId = adapter_id;
    aci.header.id = target_id;
    if (DisplayConfigGetDeviceInfo(&aci.header) == ERROR_SUCCESS) {
      state.advanced_color_enabled = (aci.advancedColorEnabled != 0U);
    }

    DISPLAYCONFIG_SDR_WHITE_LEVEL sdr{};
    sdr.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
    sdr.header.size = sizeof(sdr);
    sdr.header.adapterId = adapter_id;
    sdr.header.id = target_id;
    if (DisplayConfigGetDeviceInfo(&sdr.header) == ERROR_SUCCESS) {
      state.sdr_white_nits =
          sdr_white_level_nits_from_raw(static_cast<std::uint32_t>(sdr.SDRWhiteLevel));
    }
  }
  return state;
}

std::string format_color_tag(CaptureTransferMode mode, float sdr_white_nits,
                             bool apply_tonemap) {
  if (mode == CaptureTransferMode::SdrSrgb) {
    return {};
  }
  const int nits = static_cast<int>(std::lround(sdr_white_nits));
  if (mode == CaptureTransferMode::ScRgbLinear) {
    return apply_tonemap ? (" [scRGB sdr=" + std::to_string(nits) + "]")
                         : " [WCG-scRGB]";
  }
  if (mode == CaptureTransferMode::Pq2020) {
    return " [PQ2020 sdr=" + std::to_string(nits) + "]";
  }
  return " [WCG-2020]";
}

class DxgiCaptureEncoder final : public CaptureEncoder {
  struct PendingFrame {
    Microsoft::WRL::ComPtr<IMFSample> sample;
    std::uint64_t timestamp_us{};
    bool is_gpu_sample{false};
    int pool_slot{-1};
  };

  // One self-owned lifetime for the async MFT event subscription. Both COM
  // interfaces are held by the callback state until every Invoke() has exited
  // and the lifecycle barrier has drained; EndGetEvent() is always completed
  // on the RTWorkQ callback thread. Processed event counts are the only data
  // handed to the encoder thread; raw IMFAsyncResult pointers never cross
  // threads.
  struct MftEventState {
    MftEventState(IMFMediaEventGenerator* generator, IMFTransform* transform,
                  IMFDXGIDeviceManager* manager)
        : event_gen(generator), transform(transform), dxgi_manager(manager) {
      wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }

    ~MftEventState() {
      if (wake_event != nullptr) {
        (void)CloseHandle(wake_event);
      }
    }

    ComPtr<IMFMediaEventGenerator> event_gen;
    ComPtr<IMFTransform> transform;
    ComPtr<IMFDXGIDeviceManager> dxgi_manager;
    MftEventLifecycle lifecycle;
    std::atomic<int> need_input_events{0};
    std::atomic<int> have_output_events{0};
    std::atomic<int> error_events{0};
    std::atomic<long> last_error_hr{0};
    HANDLE wake_event{nullptr};
  };

  class MftEventCallback final : public IMFAsyncCallback {
   public:
    explicit MftEventCallback(std::shared_ptr<MftEventState> state)
        : state_(std::move(state)) {}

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
      auto state = state_;
      if (result == nullptr || state == nullptr) {
        return S_OK;
      }
      (void)invoke_mft_event_callback<ComPtr<IMFMediaEvent>>(
          state->lifecycle,
          [&]() -> std::optional<ComPtr<IMFMediaEvent>> {
            ComPtr<IMFMediaEvent> event;
            const HRESULT hr =
                state->event_gen != nullptr
                    ? state->event_gen->EndGetEvent(result, &event)
                    : MF_E_SHUTDOWN;
            if (FAILED(hr) || event == nullptr) {
              return std::nullopt;
            }
            return event;
          },
          [&](ComPtr<IMFMediaEvent>& event) {
            MediaEventType type = MEUnknown;
            if (SUCCEEDED(event->GetType(&type))) {
              if (type == METransformNeedInput) {
                state->need_input_events.fetch_add(1,
                                                   std::memory_order_acq_rel);
              } else if (type == METransformHaveOutput) {
                state->have_output_events.fetch_add(1,
                                                    std::memory_order_acq_rel);
              } else if (type == MEError) {
                HRESULT ev_hr = E_FAIL;
                (void)event->GetStatus(&ev_hr);
                state->last_error_hr.store(static_cast<long>(ev_hr),
                                           std::memory_order_release);
                state->error_events.fetch_add(1, std::memory_order_acq_rel);
              }
            }
            return true;
          },
          [&]() {
            return state->event_gen != nullptr &&
                   SUCCEEDED(state->event_gen->BeginGetEvent(this, nullptr));
          },
          [&]() { signal_win32_encoder_event(state->wake_event); });
      return S_OK;
    }

   private:
    ~MftEventCallback() = default;

    std::atomic<long> refs_{1};
    std::shared_ptr<MftEventState> state_;
  };

  // The reaper owns this bundle independently of the capture session.
  struct RetiredMftResources {
    std::shared_ptr<MftEventState> event_state;
    ComPtr<IMFAsyncCallback> event_callback;
    ComPtr<IMFTransform> encoder;
    ComPtr<IMFActivate> encoder_activate;
    ComPtr<IMFMediaEventGenerator> event_gen;
    ComPtr<ICodecAPI> codec_api;
    ComPtr<IMFDXGIDeviceManager> dxgi_manager;
  };

  template <typename ReleaseCodec, typename ReleaseEventState>
  static void shutdown_encoder_resources(
      ComPtr<IMFTransform>& encoder, ComPtr<IMFAsyncCallback>& event_callback,
      ComPtr<IMFActivate>& encoder_activate,
      ComPtr<IMFMediaEventGenerator>& event_gen,
      ReleaseCodec&& release_codec, ReleaseEventState&& release_event_state) {
    shutdown_mft_resources(
        encoder, event_callback, encoder_activate,
        [&] {
          (void)encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
          (void)encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
          (void)encoder->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        },
        [&] {
          event_gen.Reset();
          release_codec();
        },
        [&] {
          ComPtr<IMFShutdown> shutdown;
          (void)encoder.As(&shutdown);
          return shutdown;
        },
        release_event_state);
  }

 public:
  explicit DxgiCaptureEncoder(std::shared_ptr<MftReaper> reaper)
      : reaper_(std::move(reaper)) {}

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
    options_.refresh_hz = std::isfinite(options_.refresh_hz)
                              ? std::clamp(options_.refresh_hz, 1.0, 240.0)
                              : 60.0;
    idle_fps_policy_enabled_.store(options_.idle_fps_policy_enabled,
                                   std::memory_order_relaxed);
    idle_fps_.store(options_.idle_fps, std::memory_order_relaxed);

    on_frame_ = std::move(on_frame);
    on_failure_ = std::move(on_failure);
    encoded_frames_.store(0, std::memory_order_relaxed);
    received_frames_.store(0, std::memory_order_relaxed);
    idle_repeat_frames_.store(0, std::memory_order_relaxed);
    is_idle_paced_.store(false, std::memory_order_relaxed);
    last_encode_us_.store(-1, std::memory_order_relaxed);
    last_activity_us_.store(static_cast<std::int64_t>(current_time_us()),
                            std::memory_order_relaxed);
    dropped_frames_.store(0, std::memory_order_relaxed);
    pool_forced_reuse_.store(0, std::memory_order_relaxed);
    usb_cong_skips_.store(0, std::memory_order_relaxed);
    mft_cong_skips_.store(0, std::memory_order_relaxed);
    dupl_lost_count_.store(0, std::memory_order_relaxed);
    duplication_attempts_.store(0, std::memory_order_relaxed);
    cache_fail_count_.store(0, std::memory_order_relaxed);
    dupl_null_.store(false, std::memory_order_relaxed);
    gdi_active_.store(false, std::memory_order_relaxed);
    wgc_active_.store(false, std::memory_order_relaxed);
    active_backend_.store(options_.prefer_wgc_for_test ? CaptureBackend::Wgc
                                                       : CaptureBackend::Dxgi1,
                          std::memory_order_release);
    last_acquire_hr_.store(0, std::memory_order_release);
    on_non_primary_adapter_.store(false, std::memory_order_release);
    pause_encoder_for_rebind_.store(false, std::memory_order_release);
    encoder_paused_ = false;
    escalation_policy_.reset(options_.strict_virtual_target.has_value(),
                             options_.prefer_wgc_for_test
                                 ? CaptureBackend::Wgc
                                 : CaptureBackend::Dxgi1);
    wgc_target_handle_ = 0;
    wgc_target_device_name_.clear();
    last_wgc_guard_check_ = {};
    {
      std::lock_guard lock(name_mutex_);
      acquire_fail_counts_.reset();
      wgc_adapter_name_.clear();
      dxgi_adapters_summary_.clear();
    }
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
    strict_reopen_attempts_ = 0;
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
    cached_cursor_dpi_ = 0U;
    cached_cursor_hotspot_ = {};
    cached_cursor_valid_ = false;
    fallback_cursor_uploaded_ = false;
    monitor_dpi_ = 96U;
    last_cursor_retry_ = {};
    pending_capture_state_.reset();
    last_cpu_src_desc_ = {};
    last_vp_src_desc_ = {};
    pending_dynamic_bitrate_kbps_.store(0U, std::memory_order_release);
    {
      std::lock_guard lock(codec_api_mutex_);
      dynamic_bitrate_policy_ = {};
      last_activated_bitrate_bps_ = 0U;
    }
    has_latest_nv12_ = false;
    latest_nv12_dirty_ = false;
    last_rendered_slot_ = -1;
    encode_pts_index_ = 0;
    submitted_timestamps_us_.clear();
    submitted_start_us_.clear();
    last_emitted_timestamp_us_ = 0;
    need_input_count_.store(0, std::memory_order_release);
    prev_cursor_patch_rect_ = {};
    has_prev_cursor_patch_ = false;
    output_rotation_ = DXGI_MODE_ROTATION_IDENTITY;
    target_device_name_w_.clear();
    output_color_space_ = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    sdr_white_nits_ = 80.0F;
    advanced_color_enabled_ = false;
    last_color_poll_ = {};
    capture_color_tag_.clear();
    bgra_format_ = DXGI_FORMAT_UNKNOWN;
    active_p010_ =
        (options_.pixel_format == deskmate::protocol::PixelFormat::P010 &&
         options_.hevc);
    active_pixel_format_.store(
        active_p010_ ? deskmate::protocol::PixelFormat::P010
                     : deskmate::protocol::PixelFormat::Nv12,
        std::memory_order_release);
    effective_dynamic_range_.store(
        deskmate::protocol::DynamicRangeMode::Sdr8Bit,
        std::memory_order_release);
    fallback_8bit_.store(false, std::memory_order_release);
    runtime_main10_fallback_.store(false, std::memory_order_release);
    runtime_hevc_fallback_.store(false, std::memory_order_release);
    parsec_vdd_hdr_limited_.store(false, std::memory_order_release);

    {
      std::lock_guard lock(startup_timings_mutex_);
      startup_timings_ = {};
    }
    start_return_ns_ = 0;
    first_capture_frame_recorded_.store(false, std::memory_order_release);
    first_capture_frame_ns_.store(0, std::memory_order_release);
    const std::uint64_t start_total_begin_ns = steady_now_ns();
    auto finalize_startup_timings = [&](bool mark_return) {
      const std::uint64_t end_ns = steady_now_ns();
      std::lock_guard lock(startup_timings_mutex_);
      startup_timings_.valid = true;
      startup_timings_.capture_start_total_ns =
          end_ns >= start_total_begin_ns ? (end_ns - start_total_begin_ns) : 0U;
      if (mark_return) {
        start_return_ns_ = end_ns;
      }
    };

    const std::uint64_t mf_begin_ns = steady_now_ns();
    const bool mf_ok = capture_detail::ensure_media_foundation_started();
    const std::uint64_t mf_end_ns = steady_now_ns();
    {
      std::lock_guard lock(startup_timings_mutex_);
      startup_timings_.mf_startup_ns =
          mf_end_ns >= mf_begin_ns ? (mf_end_ns - mf_begin_ns) : 0U;
    }
    if (!mf_ok) {
      finalize_startup_timings(false);
      error = "MFStartup failed";
      return false;
    }
    const std::uint64_t d3d_begin_ns = steady_now_ns();
    const bool d3d_ok = options_.prefer_wgc_for_test
                            ? start_wgc_backend(error, /*prefer_primary=*/true)
                            : create_device_and_duplication(error);
    const std::uint64_t d3d_end_ns = steady_now_ns();
    {
      std::lock_guard lock(startup_timings_mutex_);
      startup_timings_.d3d_duplication_ns =
          d3d_end_ns >= d3d_begin_ns ? (d3d_end_ns - d3d_begin_ns) : 0U;
    }
    if (!d3d_ok) {
      finalize_startup_timings(false);
      cleanup_resources();
      return false;
    }
    if (active_p010_) {
      const std::uint64_t p010_begin_ns = steady_now_ns();
      const bool p010_ok = probe_p010_gpu_rtv_support(error);
      const std::uint64_t p010_end_ns = steady_now_ns();
      {
        std::lock_guard lock(startup_timings_mutex_);
        startup_timings_.p010_probe_ns =
            p010_end_ns >= p010_begin_ns ? (p010_end_ns - p010_begin_ns) : 0U;
      }
      if (!p010_ok) {
        runtime_main10_fallback_.store(true, std::memory_order_release);
        fallback_8bit_.store(true, std::memory_order_release);
        active_pixel_format_.store(deskmate::protocol::PixelFormat::Nv12,
                                   std::memory_order_release);
        finalize_startup_timings(false);
        cleanup_resources();
        return false;
      }
    }
    const std::uint64_t enc_begin_ns = steady_now_ns();
    const bool enc_ok = create_encoder(error, false);
    const std::uint64_t enc_end_ns = steady_now_ns();
    {
      std::lock_guard lock(startup_timings_mutex_);
      startup_timings_.encoder_create_ns =
          enc_end_ns >= enc_begin_ns ? (enc_end_ns - enc_begin_ns) : 0U;
    }
    if (!enc_ok) {
      if (active_p010_) {
        runtime_main10_fallback_.store(true, std::memory_order_release);
        fallback_8bit_.store(true, std::memory_order_release);
        active_pixel_format_.store(deskmate::protocol::PixelFormat::Nv12,
                                   std::memory_order_release);
      } else if (options_.hevc) {
        runtime_hevc_fallback_.store(true, std::memory_order_release);
      }
      finalize_startup_timings(false);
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
      finalize_startup_timings(false);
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
    finalize_startup_timings(true);
    running_.store(true, std::memory_order_release);
    stall_watchdog_.reset(steady_now_ms(), 0);
    last_reopen_log_ms_ = 0;
    {
      std::lock_guard lock(name_mutex_);
      dup_fail_not_available_ = 0;
      dup_fail_access_denied_ = 0;
      dup_fail_access_lost_ = 0;
      dup_fail_unsupported_ = 0;
      dup_fail_other_ = 0;
      last_dup_hr_ = 0;
      last_dup_error_.clear();
    }
    dupl_not_available_.store(false, std::memory_order_release);
    acquire_timeout_count_.store(0, std::memory_order_relaxed);
    pointer_only_count_.store(0, std::memory_order_relaxed);
    encoder_thread_ = std::thread([this] { encoder_loop(); });
    capture_thread_ = std::thread([this] { capture_loop(); });
    return true;
  }

  void request_keyframe() override {
    force_keyframe_.store(true, std::memory_order_release);
    last_activity_us_.store(static_cast<std::int64_t>(current_time_us()),
                            std::memory_order_release);
    is_idle_paced_.store(false, std::memory_order_release);
    signal_work();
  }

  void notify_activity() override {
    last_activity_us_.store(static_cast<std::int64_t>(current_time_us()),
                            std::memory_order_release);
    is_idle_paced_.store(false, std::memory_order_release);
    signal_work();
  }

  void set_idle_fps_policy(bool enabled, int idle_fps) override {
    const int normalized = normalize_idle_fps_value(enabled, idle_fps);
    idle_fps_policy_enabled_.store(enabled, std::memory_order_release);
    idle_fps_.store(normalized, std::memory_order_release);
    if (normalized != kIdleFpsModeAuto) {
      is_idle_paced_.store(false, std::memory_order_release);
    } else {
      last_activity_us_.store(static_cast<std::int64_t>(current_time_us()),
                              std::memory_order_release);
    }
    signal_work();
  }

  void set_dynamic_bitrate_kbps(std::uint32_t kbps) override {
    const std::uint32_t clamped =
        std::clamp<std::uint32_t>(kbps, kMinDynamicBitrateKbps,
                                  kMaxDynamicBitrateKbps);
    pending_dynamic_bitrate_kbps_.store(clamped, std::memory_order_release);
    signal_work();
  }

  [[nodiscard]] std::uint32_t last_applied_dynamic_bitrate_kbps()
      const override {
    std::lock_guard lock(codec_api_mutex_);
    return dynamic_bitrate_policy_.last_applied_kbps;
  }

  bool apply_quality_live(deskmate::protocol::StreamQualityPreset preset,
                          std::uint16_t max_bitrate_mbps) override {
    if (!running_.load(std::memory_order_acquire)) {
      return false;
    }
    std::lock_guard lock(codec_api_mutex_);
    if (!running_.load(std::memory_order_acquire) || codec_api_ == nullptr) {
      return false;
    }
    const UINT32 target_bps = compute_target_bitrate_bps(
        options_.width, options_.height,
        static_cast<int>(std::lround(options_.refresh_hz)), options_.hevc,
        preset, max_bitrate_mbps, options_.usb_high_speed_cap);
    const bool text_sharp =
        preset == deskmate::protocol::StreamQualityPreset::TextSharp;
    const bool high_fps = options_.refresh_hz > 65.0;
    const ULONG cur_qvs =
        (options_.quality_preset ==
             deskmate::protocol::StreamQualityPreset::TextSharp &&
         !high_fps)
            ? 20U
            : 0U;
    const ULONG new_qvs = (text_sharp && !high_fps) ? 20U : 0U;

    if (new_qvs != cur_qvs) {
      VARIANT qv{};
      VariantInit(&qv);
      qv.vt = VT_UI4;
      qv.ulVal = new_qvs;
      if (FAILED(codec_api_->SetValue(&kCodecApiCommonQualityVsSpeed, &qv))) {
        return false;
      }
    }

    VARIANT bv{};
    VariantInit(&bv);
    bv.vt = VT_UI4;
    bv.ulVal = target_bps;
    if (FAILED(codec_api_->SetValue(&kCodecApiCommonMeanBitRate, &bv))) {
      return false;
    }

    // Attempt PeakConstrainedVBR bounds and VBV buffer size, but do not fail
    // the live update when a driver in CBR mode returns E_NOTIMPL or ignores
    // optional VBV properties while MeanBitRate succeeds.
    VariantInit(&bv);
    bv.vt = VT_UI4;
    bv.ulVal = static_cast<ULONG>(
        static_cast<std::uint64_t>(target_bps) *
        (text_sharp ? 135ULL : 130ULL) / 100ULL);
    (void)codec_api_->SetValue(&kCodecApiCommonMaxBitRate, &bv);

    VariantInit(&bv);
    bv.vt = VT_UI4;
    bv.ulVal = static_cast<ULONG>(
        compute_vbv_buffer_bytes(target_bps, options_.usb_high_speed_cap));
    (void)codec_api_->SetValue(&kCodecApiCommonBufferSize, &bv);

    options_.quality_preset = preset;
    options_.max_bitrate_mbps = max_bitrate_mbps;
    // Clear any stale queued LAN ABR target and sync the applied baseline so
    // an older ABR update does not overwrite the new quality preset.
    pending_dynamic_bitrate_kbps_.store(0, std::memory_order_release);
    last_activated_bitrate_bps_ = target_bps;
    dynamic_bitrate_policy_.sync_applied(target_bps / 1000U);
    return true;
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
    pause_encoder_for_rebind_.store(false, std::memory_order_release);
    rebind_cv_.notify_all();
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

  [[nodiscard]] std::uint64_t new_captured_frame_count() const override {
    return received_frames_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t idle_repeat_frame_count() const override {
    return idle_repeat_frames_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] double last_encode_duration_ms() const override {
    const std::int64_t us = last_encode_us_.load(std::memory_order_relaxed);
    return us >= 0 ? (static_cast<double>(us) / 1000.0) : -1.0;
  }

  [[nodiscard]] bool is_idle_paced() const override {
    return is_idle_paced_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t duplication_attempt_count() const override {
    return duplication_attempts_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t duplication_lost_count() const override {
    return dupl_lost_count_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] bool duplication_null() const override {
    return dupl_null_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] bool gdi_fallback_active() const override {
    return gdi_active_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] bool wgc_active() const override {
    return wgc_active_.load(std::memory_order_acquire);
  }

  [[nodiscard]] std::string capture_backend_label() const override {
    return capture_backend_name(
        active_backend_.load(std::memory_order_acquire));
  }

  [[nodiscard]] std::uint32_t last_acquire_hr() const override {
    return last_acquire_hr_.load(std::memory_order_acquire);
  }

  [[nodiscard]] AcquireFailureCounts acquire_fail_counts() const override {
    std::lock_guard lock(name_mutex_);
    return acquire_fail_counts_;
  }

  [[nodiscard]] std::string wgc_adapter_name() const override {
    std::lock_guard lock(name_mutex_);
    return wgc_adapter_name_;
  }

  [[nodiscard]] bool capture_on_non_primary_adapter() const override {
    return on_non_primary_adapter_.load(std::memory_order_acquire);
  }

  [[nodiscard]] bool dupl_not_currently_available() const override {
    return dupl_not_available_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t acquire_timeout_count() const override {
    return acquire_timeout_count_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t pointer_only_count() const override {
    return pointer_only_count_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::string last_duplication_error() const override {
    std::lock_guard lock(name_mutex_);
    return last_dup_error_;
  }

  [[nodiscard]] std::string diagnostic_snapshot() const override {
    std::string out_name;
    std::string adapter_name;
    std::string wgc_ad_name;
    std::string adapters_sum;
    std::string dup_err;
    AcquireFailureCounts acq_counts{};
    std::uint64_t f_na = 0, f_ad = 0, f_al = 0, f_un = 0, f_ot = 0;
    {
      std::lock_guard lock(name_mutex_);
      out_name = matched_output_name_;
      adapter_name = matched_adapter_name_;
      wgc_ad_name = wgc_adapter_name_;
      adapters_sum = dxgi_adapters_summary_;
      dup_err = last_dup_error_;
      acq_counts = acquire_fail_counts_;
      f_na = dup_fail_not_available_;
      f_ad = dup_fail_access_denied_;
      f_al = dup_fail_access_lost_;
      f_un = dup_fail_unsupported_;
      f_ot = dup_fail_other_;
    }
    const auto backend = active_backend_.load(std::memory_order_acquire);
    const auto last_acq_hr = last_acquire_hr_.load(std::memory_order_acquire);
    const auto dupl_lost = dupl_lost_count_.load(std::memory_order_relaxed);
    const bool dupl_null = dupl_null_.load(std::memory_order_relaxed);
    const bool gdi_on = gdi_active_.load(std::memory_order_relaxed);
    const bool wgc_on = wgc_active_.load(std::memory_order_acquire);
    std::string mode_str = "unknown";
    if (!target_device_name_w_.empty()) {
      DEVMODEW dm{};
      dm.dmSize = sizeof(dm);
      if (EnumDisplaySettingsW(target_device_name_w_.c_str(),
                               ENUM_CURRENT_SETTINGS, &dm) != FALSE) {
        char mbuf[96]{};
        std::snprintf(mbuf, sizeof(mbuf), "%lux%lu@%luHz orient=%lu",
                      static_cast<unsigned long>(dm.dmPelsWidth),
                      static_cast<unsigned long>(dm.dmPelsHeight),
                      static_cast<unsigned long>(dm.dmDisplayFrequency),
                      static_cast<unsigned long>(dm.dmDisplayOrientation));
        mode_str = mbuf;
      }
    }
    char rect_buf[96]{};
    std::snprintf(rect_buf, sizeof(rect_buf), "(%ld,%ld,%ld,%ld)",
                  static_cast<long>(monitor_rect_.left),
                  static_cast<long>(monitor_rect_.top),
                  static_cast<long>(monitor_rect_.right),
                  static_cast<long>(monitor_rect_.bottom));
    std::string snap =
        format_acquire_diagnostics(backend, last_acq_hr, acq_counts) +
        " dxgiOut=" + (out_name.empty() ? std::string("none") : out_name) +
        " adapter=\"" +
        (adapter_name.empty() ? std::string("none") : adapter_name) + "\"" +
        (wgc_ad_name.empty() ? std::string{}
                             : (" wgcAdapter=\"" + wgc_ad_name + "\"")) +
        " desktopRect=" + rect_buf + " curMode=\"" + mode_str +
        "\" duplAttempts=" +
        std::to_string(duplication_attempts_.load(std::memory_order_relaxed)) +
        " duplLost=" + std::to_string(dupl_lost) +
        " duplNull=" + std::to_string(dupl_null ? 1 : 0) +
        " gdi=" + std::to_string(gdi_on ? 1 : 0) +
        " wgc=" + std::to_string(wgc_on ? 1 : 0) +
        " acquireTimeouts=" +
        std::to_string(acquire_timeout_count_.load(std::memory_order_relaxed)) +
        " pointerOnly=" +
        std::to_string(pointer_only_count_.load(std::memory_order_relaxed)) +
        " dupFail{na=" + std::to_string(f_na) +
        ",ad=" + std::to_string(f_ad) + ",al=" + std::to_string(f_al) +
        ",un=" + std::to_string(f_un) + ",ot=" + std::to_string(f_ot) + "}";
    if (!dup_err.empty()) {
      snap += " lastDupErr=\"" + dup_err + "\"";
    }
    if ((dupl_lost > 0 || gdi_on || wgc_on || dupl_null) &&
        !adapters_sum.empty()) {
      snap += " " + adapters_sum;
    }
    return snap;
  }

  std::vector<std::string> drain_diagnostic_logs() override {
    std::lock_guard lock(diag_log_mutex_);
    std::vector<std::string> out;
    out.reserve(pending_diag_logs_.size());
    while (!pending_diag_logs_.empty()) {
      out.push_back(std::move(pending_diag_logs_.front()));
      pending_diag_logs_.pop_front();
    }
    return out;
  }

  void request_reopen_duplication() override {
    reopen_now_.store(true, std::memory_order_release);
    signal_work();
  }

  [[nodiscard]] std::uint64_t dropped_frame_count() const override {
    return dropped_frames_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t keyframe_count() const override {
    return keyframe_count_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t mft_congestion_skips() const override {
    return mft_cong_skips_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t usb_congestion_skips() const override {
    return usb_cong_skips_.load(std::memory_order_relaxed);
  }

  [[nodiscard]] EffectiveColorSpace effective_color_space() const override {
    return effective_color_space_.load(std::memory_order_acquire);
  }

  [[nodiscard]] deskmate::protocol::PixelFormat active_pixel_format()
      const override {
    return active_pixel_format_.load(std::memory_order_acquire);
  }

  [[nodiscard]] deskmate::protocol::DynamicRangeMode
  effective_dynamic_range() const override {
    return effective_dynamic_range_.load(std::memory_order_acquire);
  }

  [[nodiscard]] bool fallback_8bit() const override {
    return fallback_8bit_.load(std::memory_order_acquire);
  }

  [[nodiscard]] bool runtime_main10_fallback() const override {
    return runtime_main10_fallback_.load(std::memory_order_acquire);
  }

  [[nodiscard]] bool runtime_hevc_fallback() const override {
    return runtime_hevc_fallback_.load(std::memory_order_acquire);
  }

  [[nodiscard]] bool parsec_vdd_hdr_limited() const override {
    return parsec_vdd_hdr_limited_.load(std::memory_order_acquire);
  }

  [[nodiscard]] std::string status_summary() const override {
    std::lock_guard lock(name_mutex_);
    std::string out = encoder_name_ + capture_color_tag_;
    const auto forced = pool_forced_reuse_.load(std::memory_order_relaxed);
    if (forced == 0) {
      return out;
    }
    // Only shown once the NV12 pool had to break its "never reuse a texture
    // the encoder still holds" rule, which points at a driver/MFT stall.
    return out + " poolReuse=" + std::to_string(forced);
  }

  [[nodiscard]] CaptureStartupTimings startup_timings() const override {
    CaptureStartupTimings copy{};
    {
      std::lock_guard lock(startup_timings_mutex_);
      copy = startup_timings_;
    }
    if (first_capture_frame_recorded_.load(std::memory_order_acquire)) {
      copy.has_first_capture_frame = true;
      copy.first_capture_frame_ns =
          first_capture_frame_ns_.load(std::memory_order_acquire);
    }
    return copy;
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
    const auto acq_to = acquire_timeout_count_.load(std::memory_order_relaxed);
    const auto ptr_only = pointer_only_count_.load(std::memory_order_relaxed);
    const auto cache_fail = cache_fail_count_.load(std::memory_order_relaxed);
    const int need_in = need_input_count_.load(std::memory_order_relaxed);
    const int dupl_null = dupl_null_.load(std::memory_order_relaxed) ? 1 : 0;
    const int gdi = gdi_active_.load(std::memory_order_relaxed) ? 1 : 0;
    std::string gop;
    {
      std::lock_guard lock(name_mutex_);
      gop = gop_status_;
    }
    char buf[384]{};
    std::snprintf(
        buf, sizeof(buf),
        "kf=%llu capGapMax=%.1fms encGapMax=%.1fms maxKB=%llu "
        "waitMax=%.1fms loopMax=%.1fms usbCong=%llu mftCong=%llu needIn=%d "
        "duplAttempts=%llu duplLost=%llu duplNull=%d gdi=%d "
        "acquireTimeouts=%llu pointerOnly=%llu cacheFail=%llu",
        static_cast<unsigned long long>(kf), cap_ms, enc_ms,
        static_cast<unsigned long long>(max_kb), wait_ms, loop_ms,
        static_cast<unsigned long long>(usb_cong),
        static_cast<unsigned long long>(mft_cong), need_in,
        static_cast<unsigned long long>(
            duplication_attempts_.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(dupl_lost), dupl_null, gdi,
        static_cast<unsigned long long>(acq_to),
        static_cast<unsigned long long>(ptr_only),
        static_cast<unsigned long long>(cache_fail));
    if (!gop.empty()) {
      return std::string(buf) + " " + gop;
    }
    return std::string(buf);
  }

 private:
  void cleanup_resources() {
    (void)shutdown_encoder_only();
    wgc_.stop();
    wgc_active_.store(false, std::memory_order_release);
    duplication_.Reset();
    output_.Reset();
    factory_.Reset();
    bgra_staging_.Reset();
    bgra_format_ = DXGI_FORMAT_UNKNOWN;
    readback_.Reset();
    vp_input_view_.Reset();
    vp_input_srv_.Reset();
    vp_input_rtv_.Reset();
    vp_input_.Reset();
    pending_capture_state_.reset();
    last_cpu_src_desc_ = {};
    last_vp_src_desc_ = {};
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
    preprocess_vs_.Reset();
    preprocess_ps_.Reset();
    preprocess_raster_.Reset();
    preprocess_cb_.Reset();
    preprocess_src_srv_.Reset();
    preprocess_src_tex_.Reset();
    preprocess_shader_failed_ = false;
    p010_preprocess_ps_.Reset();
    p010_y_ps_.Reset();
    p010_uv_ps_.Reset();
    p010_cb_.Reset();
    p010_shader_failed_ = false;
    output_rotation_ = DXGI_MODE_ROTATION_IDENTITY;
    output_color_space_ = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    sdr_white_nits_ = 80.0F;
    advanced_color_enabled_ = false;
    last_color_poll_ = {};
    capture_color_tag_.clear();
    cached_cursor_handle_ = nullptr;
    cached_cursor_dpi_ = 0U;
    cached_cursor_hotspot_ = {};
    cached_cursor_valid_ = false;
    fallback_cursor_uploaded_ = false;
    monitor_dpi_ = 96U;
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
    pending_capture_state_.reset();
    last_cpu_src_desc_ = {};
    last_vp_src_desc_ = {};
    {
      std::lock_guard lock(pool_mutex_);
      transient_gpu_texture_.Reset();
    }
    processor_.Reset();
    enumerator_.Reset();
    video_context_.Reset();
    video_device_.Reset();
    dxgi_manager_.Reset();
    dxgi_reset_token_ = 0;
    adapter_vendor_id_ = 0;
    adapter_luid_ = 0;
    has_adapter_luid_ = false;
    device_context_.Reset();
    device_.Reset();
    target_monitor_ = nullptr;
    target_device_name_w_.clear();
    monitor_refresh_hz_ = 0;
    processor_src_width_ = 0;
    processor_src_height_ = 0;
    processor_src_format_ = DXGI_FORMAT_UNKNOWN;
    vp_verified_ = false;
    vp_zero_frames_ = 0;
    disable_d3d11_encoder_ = false;
  }

  bool matches_strict_output(const MonitorInfo& source,
                             const DXGI_OUTPUT_DESC& desc) const {
    return desc.AttachedToDesktop != FALSE &&
           reinterpret_cast<std::uintptr_t>(desc.Monitor) == source.handle &&
           _wcsicmp(desc.DeviceName, utf8_to_wide(source.name).c_str()) == 0;
  }

  bool strict_output_is_current(IDXGIOutput* output) const {
    if (output == nullptr || factory_ == nullptr || !factory_->IsCurrent()) {
      return false;
    }
    const auto monitors = enumerate_monitors();
    const auto* source = resolve_strict_virtual_capture_source(
        monitors, *options_.strict_virtual_target);
    DXGI_OUTPUT_DESC desc{};
    return source != nullptr && SUCCEEDED(output->GetDesc(&desc)) &&
           matches_strict_output(*source, desc) && factory_->IsCurrent();
  }

  bool find_strict_output(IDXGIFactory1* factory,
                          ComPtr<IDXGIAdapter1>& matched_adapter,
                          ComPtr<IDXGIOutput>& matched_output,
                          DXGI_OUTPUT_DESC& matched_desc) const {
    const auto monitors = enumerate_monitors();
    const auto* source = resolve_strict_virtual_capture_source(
        monitors, *options_.strict_virtual_target);
    if (source == nullptr || !factory->IsCurrent()) {
      return false;
    }
    // IddCx can expose the verified desktop source on a different render
    // adapter in DXGI. Match both current GDI name and HMONITOR across all
    // adapters, then use the adapter owning the unique matching output.
    for (UINT ai = 0;; ++ai) {
      ComPtr<IDXGIAdapter1> adapter;
      const HRESULT adapter_hr = factory->EnumAdapters1(ai, &adapter);
      if (adapter_hr == DXGI_ERROR_NOT_FOUND) {
        break;
      }
      if (FAILED(adapter_hr) || !adapter) {
        return false;
      }
      for (UINT oi = 0;; ++oi) {
        ComPtr<IDXGIOutput> output;
        const HRESULT output_hr = adapter->EnumOutputs(oi, &output);
        if (output_hr == DXGI_ERROR_NOT_FOUND) {
          break;
        }
        if (FAILED(output_hr) || !output) {
          return false;
        }
        DXGI_OUTPUT_DESC desc{};
        if (SUCCEEDED(output->GetDesc(&desc)) &&
            matches_strict_output(*source, desc)) {
          if (matched_output != nullptr) {
            return false;
          }
          matched_adapter = adapter;
          matched_output = output;
          matched_desc = desc;
        }
      }
    }
    return matched_output != nullptr && factory->IsCurrent();
  }

  static std::uint64_t pack_luid(const LUID& luid) noexcept {
    return (static_cast<std::uint64_t>(
                static_cast<std::uint32_t>(luid.HighPart))
            << 32U) |
           static_cast<std::uint64_t>(luid.LowPart);
  }

  // Enumerates all DXGI adapters, detects the adapter owning the primary
  // monitor, and returns a concise single-line summary for diagnostics.
  static std::string enumerate_dxgi_adapters_summary(
      IDXGIFactory1* factory, ComPtr<IDXGIAdapter1>& primary_adapter_out,
      std::uint64_t& primary_luid_out, bool& has_primary_luid_out,
      std::string& primary_adapter_name_out) {
    primary_adapter_out.Reset();
    primary_luid_out = 0;
    has_primary_luid_out = false;
    primary_adapter_name_out.clear();
    if (factory == nullptr) {
      return {};
    }
    HMONITOR primary_mon =
        MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    std::string out = "adapters=[";
    bool first = true;
    for (UINT ai = 0;; ++ai) {
      ComPtr<IDXGIAdapter1> adapter;
      const HRESULT adapter_hr = factory->EnumAdapters1(ai, &adapter);
      if (FAILED(adapter_hr) || !adapter) {
        break;
      }
      DXGI_ADAPTER_DESC1 ad{};
      if (FAILED(adapter->GetDesc1(&ad))) {
        continue;
      }
      bool is_primary = false;
      for (UINT oi = 0;; ++oi) {
        ComPtr<IDXGIOutput> output;
        const HRESULT output_hr = adapter->EnumOutputs(oi, &output);
        if (FAILED(output_hr) || !output) {
          break;
        }
        DXGI_OUTPUT_DESC od{};
        if (SUCCEEDED(output->GetDesc(&od)) && od.AttachedToDesktop != FALSE) {
          if ((primary_mon != nullptr && od.Monitor == primary_mon) ||
              (od.DesktopCoordinates.left <= 0 &&
               od.DesktopCoordinates.right > 0 &&
               od.DesktopCoordinates.top <= 0 &&
               od.DesktopCoordinates.bottom > 0)) {
            is_primary = true;
            break;
          }
        }
      }
      const std::string ad_name = wide_to_utf8(ad.Description);
      if (is_primary && primary_adapter_out == nullptr) {
        primary_adapter_out = adapter;
        primary_luid_out = pack_luid(ad.AdapterLuid);
        has_primary_luid_out = true;
        primary_adapter_name_out = ad_name;
      }
      char entry[256]{};
      std::snprintf(
          entry, sizeof(entry),
          "%s{name=\"%s\" ven=0x%04X luid=%lu:%ld primary=%d}",
          first ? "" : ", ", ad_name.c_str(),
          static_cast<unsigned>(ad.VendorId),
          static_cast<unsigned long>(ad.AdapterLuid.LowPart),
          static_cast<long>(ad.AdapterLuid.HighPart), is_primary ? 1 : 0);
      out += entry;
      first = false;
    }
    out += "]";
    return out;
  }

  bool init_d3d_device_on_adapter(IDXGIAdapter1* adapter,
                                  std::string& adapter_name_out,
                                  std::string& error) {
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1,
                                        D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL selected{};
    adapter_vendor_id_ = 0;
    adapter_luid_ = 0;
    has_adapter_luid_ = false;
    adapter_name_out.clear();
    if (adapter != nullptr) {
      DXGI_ADAPTER_DESC1 desc{};
      if (SUCCEEDED(adapter->GetDesc1(&desc))) {
        adapter_vendor_id_ = desc.VendorId;
        adapter_luid_ = pack_luid(desc.AdapterLuid);
        has_adapter_luid_ = true;
        adapter_name_out = wide_to_utf8(desc.Description);
      }
    }
    const D3D_DRIVER_TYPE driver_type =
        adapter != nullptr ? D3D_DRIVER_TYPE_UNKNOWN
                           : D3D_DRIVER_TYPE_HARDWARE;
    HRESULT hr = D3D11CreateDevice(
        adapter, driver_type, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
        levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
        &device_, &selected, &device_context_);
    if (FAILED(hr)) {
      hr = D3D11CreateDevice(adapter, driver_type, nullptr,
                             D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                             static_cast<UINT>(std::size(levels)),
                             D3D11_SDK_VERSION, &device_, &selected,
                             &device_context_);
    }
    if (FAILED(hr) || device_ == nullptr) {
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
    return true;
  }

  // Starts Windows.Graphics.Capture after strict virtual-target validation.
  // When `prefer_primary` is true (e.g. escalating from a secondary discrete
  // GPU like MX130), creates the D3D11 device on the primary iGPU adapter so
  // WGC textures and Intel QSV MFT share the same healthy adapter.
  bool start_wgc_backend(std::string& error, bool prefer_primary) {
    const auto monitors = enumerate_monitors();
    HMONITOR target_hmon = nullptr;
    std::string target_name;
    RECT target_rect{};
    int target_hz = 60;
    if (options_.strict_virtual_target) {
      const auto* source = resolve_strict_virtual_capture_source(
          monitors, *options_.strict_virtual_target);
      if (source == nullptr || !source->independent_virtual_source ||
          source->handle == 0) {
        error = "strict virtual target unavailable for WGC";
        return false;
      }
      target_hmon = reinterpret_cast<HMONITOR>(source->handle);
      target_name = source->name;
      target_rect = RECT{source->left, source->top, source->left + source->width,
                         source->top + source->height};
      target_hz = source->refresh_hz > 1 ? source->refresh_hz : 60;
    } else {
      const MonitorInfo* resolved = nullptr;
      if (options_.monitor_target_id != 0) {
        resolved = find_monitor_by_identity(
            monitors, options_.monitor_adapter_low,
            options_.monitor_adapter_high, options_.monitor_target_id,
            options_.monitor_device_name, options_.monitor_handle);
      }
      if (resolved == nullptr && options_.monitor_handle != 0) {
        for (const auto& m : monitors) {
          if (m.handle == options_.monitor_handle) {
            resolved = &m;
            break;
          }
        }
      }
      if (resolved == nullptr) {
        for (const auto& m : monitors) {
          if (m.primary) {
            resolved = &m;
            break;
          }
        }
      }
      if (resolved != nullptr && resolved->handle != 0) {
        target_hmon = reinterpret_cast<HMONITOR>(resolved->handle);
        target_name = resolved->name;
        target_rect =
            RECT{resolved->left, resolved->top, resolved->left + resolved->width,
                 resolved->top + resolved->height};
        target_hz = resolved->refresh_hz > 1 ? resolved->refresh_hz : 60;
      } else {
        target_hmon =
            options_.monitor_handle != 0
                ? reinterpret_cast<HMONITOR>(options_.monitor_handle)
                : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (target_hmon == nullptr || GetMonitorInfoW(target_hmon, &mi) == 0) {
          error = "wgc: target monitor not found";
          return false;
        }
        target_name = wide_to_utf8(mi.szDevice);
        target_rect = mi.rcMonitor;
      }
    }

    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr) || factory == nullptr) {
      error = "wgc: CreateDXGIFactory1 failed: " + hex_hr(hr);
      return false;
    }
    ComPtr<IDXGIAdapter1> primary_adapter;
    std::uint64_t primary_luid = 0;
    bool has_primary_luid = false;
    std::string primary_adapter_name;
    const std::string adapters_summary = enumerate_dxgi_adapters_summary(
        factory.Get(), primary_adapter, primary_luid, has_primary_luid,
        primary_adapter_name);

    ComPtr<IDXGIAdapter1> chosen_adapter =
        prefer_primary ? primary_adapter : ComPtr<IDXGIAdapter1>{};
    std::string dev_adapter_name;
    std::string dev_err;
    if (!init_d3d_device_on_adapter(chosen_adapter.Get(), dev_adapter_name,
                                    dev_err)) {
      if (chosen_adapter != nullptr) {
        if (!init_d3d_device_on_adapter(nullptr, dev_adapter_name, dev_err)) {
          error = "wgc: " + dev_err;
          return false;
        }
      } else {
        error = "wgc: " + dev_err;
        return false;
      }
    }

    // Re-verify strict virtual target immediately before CreateForMonitor.
    if (options_.strict_virtual_target &&
        !validate_strict_wgc_target(
            enumerate_monitors(), options_.strict_virtual_target,
            reinterpret_cast<std::uintptr_t>(target_hmon), target_name,
            false)) {
      error = std::string(kStrictVirtualOutputUnavailable);
      return false;
    }

    if (!wgc_.start_for_monitor(device_.Get(), target_hmon, error)) {
      {
        std::lock_guard lock(name_mutex_);
        dxgi_adapters_summary_ = adapters_summary;
      }
      return false;
    }

    factory_ = factory;
    target_monitor_ = target_hmon;
    target_device_name_w_ = utf8_to_wide(target_name);
    monitor_rect_ = target_rect;
    monitor_refresh_hz_ = target_hz;
    monitor_dpi_ = query_monitor_effective_dpi(target_monitor_);
    output_rotation_ = DXGI_MODE_ROTATION_IDENTITY;
    wgc_target_handle_ = reinterpret_cast<std::uintptr_t>(target_hmon);
    wgc_target_device_name_ = target_name;
    last_wgc_guard_check_ = std::chrono::steady_clock::now();
    gdi_fallback_mode_ = false;
    gdi_active_.store(false, std::memory_order_relaxed);
    dupl_null_.store(false, std::memory_order_relaxed);
    dupl_not_available_.store(false, std::memory_order_release);
    wgc_active_.store(true, std::memory_order_release);
    active_backend_.store(CaptureBackend::Wgc, std::memory_order_release);
    on_non_primary_adapter_.store(
        has_primary_luid && has_adapter_luid_ &&
            adapter_luid_ != primary_luid,
        std::memory_order_release);
    {
      std::lock_guard lock(name_mutex_);
      wgc_adapter_name_ = dev_adapter_name;
      dxgi_adapters_summary_ = adapters_summary;
      if (matched_output_name_.empty()) {
        matched_output_name_ = target_name;
      }
      if (matched_adapter_name_.empty()) {
        matched_adapter_name_ = dev_adapter_name;
      }
    }
    push_diag_log("WGC 采集已启动 (output=" + target_name +
                  " wgcAdapter=\"" + dev_adapter_name +
                  "\" cursorCap=" +
                  std::to_string(wgc_.cursor_capture_enabled ? 1 : 0) +
                  " borderOff=" +
                  std::to_string(wgc_.border_disabled ? 1 : 0) + ") " +
                  adapters_summary);
    return true;
  }

  bool pause_encoder_and_discard_pending() {
    pause_encoder_for_rebind_.store(true, std::memory_order_release);
    signal_work();
    bool proceed = false;
    {
      std::unique_lock rlock(rebind_mutex_);
      const bool woke =
          rebind_cv_.wait_for(rlock, std::chrono::seconds(2), [&] {
            return encoder_paused_ ||
                   !running_.load(std::memory_order_acquire);
          });
      proceed = evaluate_rebind_pause_result(
                    woke, encoder_paused_,
                    running_.load(std::memory_order_acquire)) ==
                RebindPauseDecision::Proceed;
    }
    if (!proceed) {
      return false;
    }
    pending_frames_.discard();
    return true;
  }

  void resume_encoder_after_rebind() {
    pause_encoder_for_rebind_.store(false, std::memory_order_release);
    rebind_cv_.notify_all();
    signal_work();
  }

  bool escalate_to_dxgi0_in_capture_loop(HRESULT trigger_hr) {
    std::string adapters_sum;
    {
      std::lock_guard lock(name_mutex_);
      adapters_sum = dxgi_adapters_summary_;
    }
    push_diag_log(
        "DXGI DuplicateOutput1 连续 3 次 AcquireNextFrame 失败 (cap=0, lastHr=" +
        hex_hr(trigger_hr) + ")，降级至经典 DuplicateOutput 并重建 D3D11Device " +
        adapters_sum);
    if (!pause_encoder_and_discard_pending()) {
      push_diag_log(
          "降级至 dxgi0 中止：编码线程在 2s 内未进入暂停态或正在停止，"
          "交由外层销毁流程安全回收资源");
      resume_encoder_after_rebind();
      running_.store(false, std::memory_order_release);
      signal_work();
      if (on_failure_) {
        on_failure_("encoder_pause_timeout_during_rebind");
      }
      return false;
    }
    cleanup_resources();
    std::string err;
    const bool dup_ok = create_device_and_duplication(err);
    if (!dup_ok) {
      resume_encoder_after_rebind();
      if (options_.strict_virtual_target) {
        push_diag_log("降级至 dxgi0 失败，严格目标不可用: " + err);
        running_.store(false, std::memory_order_release);
        signal_work();
        if (on_failure_) {
          on_failure_(std::string(kStrictVirtualOutputUnavailable));
        }
      }
      return false;
    }
    std::string enc_err;
    if (!create_encoder(enc_err, false)) {
      resume_encoder_after_rebind();
      push_diag_log("降级至 dxgi0 后重建编码器失败: " + enc_err);
      running_.store(false, std::memory_order_release);
      signal_work();
      if (on_failure_) {
        on_failure_("dxgi0_encoder_recreate_failed: " + enc_err);
      }
      return false;
    }
    reset_encoder_runtime_state();
    strict_reopen_attempts_ = 0;
    access_denied_streak_ = 0;
    resume_encoder_after_rebind();
    return true;
  }

  bool escalate_to_wgc_in_capture_loop(HRESULT trigger_hr) {
    std::string adapters_sum;
    {
      std::lock_guard lock(name_mutex_);
      adapters_sum = dxgi_adapters_summary_;
    }
    push_diag_log(
        "经典 DXGI DuplicateOutput 仍连续 3 次 AcquireNextFrame 失败 "
        "(cap=0, lastHr=" +
        hex_hr(trigger_hr) + ")，切换至 Windows.Graphics.Capture (WGC) 兜底 " +
        adapters_sum);
    if (options_.strict_virtual_target) {
      const auto monitors = enumerate_monitors();
      const auto* source = resolve_strict_virtual_capture_source(
          monitors, *options_.strict_virtual_target);
      if (source == nullptr || !source->independent_virtual_source ||
          source->handle == 0) {
        push_diag_log("WGC 兜底中止：严格虚拟目标已失效，拒绝回退物理屏");
        running_.store(false, std::memory_order_release);
        signal_work();
        if (on_failure_) {
          on_failure_(std::string(kStrictVirtualOutputUnavailable));
        }
        return false;
      }
    }
    if (!pause_encoder_and_discard_pending()) {
      push_diag_log(
          "切换至 WGC 中止：编码线程在 2s 内未进入暂停态或正在停止，"
          "交由外层销毁流程安全回收资源");
      resume_encoder_after_rebind();
      running_.store(false, std::memory_order_release);
      signal_work();
      if (on_failure_) {
        on_failure_("encoder_pause_timeout_during_rebind");
      }
      return false;
    }
    cleanup_resources();
    std::string wgc_err;
    const bool wgc_ok = start_wgc_backend(wgc_err, /*prefer_primary=*/true);
    if (!wgc_ok) {
      push_diag_log("WGC 启动失败: " + wgc_err);
      if (options_.strict_virtual_target) {
        resume_encoder_after_rebind();
        running_.store(false, std::memory_order_release);
        signal_work();
        if (on_failure_) {
          on_failure_(std::string(kStrictVirtualOutputUnavailable));
        }
        return false;
      }
      // Non-strict mode: fall back to GDI if WGC is unavailable.
      (void)escalation_policy_.on_wgc_unavailable();
      std::string dev_name;
      std::string dev_err;
      if (!init_d3d_device_on_adapter(nullptr, dev_name, dev_err)) {
        resume_encoder_after_rebind();
        running_.store(false, std::memory_order_release);
        signal_work();
        if (on_failure_) {
          on_failure_("wgc_and_gdi_fallback_failed: " + dev_err);
        }
        return false;
      }
      gdi_fallback_mode_ = true;
      gdi_active_.store(true, std::memory_order_relaxed);
      active_backend_.store(CaptureBackend::Gdi, std::memory_order_release);
    }
    std::string enc_err;
    if (!create_encoder(enc_err, false)) {
      resume_encoder_after_rebind();
      push_diag_log("WGC 切换后重建编码器失败: " + enc_err);
      running_.store(false, std::memory_order_release);
      signal_work();
      if (on_failure_) {
        on_failure_("wgc_encoder_recreate_failed: " + enc_err);
      }
      return false;
    }
    reset_encoder_runtime_state();
    resume_encoder_after_rebind();
    return true;
  }

  bool create_device_and_duplication(std::string& error) {
    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
      error = "CreateDXGIFactory1 failed: " + hex_hr(hr);
      return false;
    }
    factory_ = factory;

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
    // Match in order of decreasing reliability:
    //   1. stable DisplayConfig (adapterLuid, targetId) -> DXGI output device
    //      name, because both HMONITOR and \\.\DISPLAYn are re-assigned by
    //      SetDisplayConfig / ChangeDisplaySettingsEx;
    //   2. GDI device name (\\.\DISPLAYn);
    //   3. HMONITOR (only valid if the topology has not changed since);
    //   4. adapter LUID + desktop rectangle, as a last resort for virtual
    //      displays whose device name was renumbered.
    auto search_output = [&](int strategy) {
      for (UINT adapter_idx = 0;; ++adapter_idx) {
        ComPtr<IDXGIAdapter1> adapter;
        const HRESULT adapter_hr = factory->EnumAdapters1(adapter_idx, &adapter);
        if (FAILED(adapter_hr) || !adapter) {
          break;
        }
        DXGI_ADAPTER_DESC1 adapter_desc{};
        const bool have_adapter_desc =
            SUCCEEDED(adapter->GetDesc1(&adapter_desc));
        for (UINT out_idx = 0;; ++out_idx) {
          ComPtr<IDXGIOutput> output;
          const HRESULT output_hr = adapter->EnumOutputs(out_idx, &output);
          if (FAILED(output_hr) || !output) {
            break;
          }
          DXGI_OUTPUT_DESC desc{};
          if (SUCCEEDED(output->GetDesc(&desc))) {
            bool match = false;
            switch (strategy) {
              case 0:
                match = !resolved_device_name_w_.empty() &&
                        _wcsicmp(desc.DeviceName,
                                 resolved_device_name_w_.c_str()) == 0;
                break;
              case 1:
                match = !target_device_name_w_.empty() &&
                        _wcsicmp(desc.DeviceName,
                                 target_device_name_w_.c_str()) == 0;
                break;
              case 2:
                match = desc.Monitor != nullptr && desc.Monitor == target;
                break;
              case 3:
                match = options_.monitor_target_id != 0 && have_adapter_desc &&
                        adapter_desc.AdapterLuid.LowPart ==
                            static_cast<DWORD>(
                                options_.monitor_adapter_low) &&
                        adapter_desc.AdapterLuid.HighPart ==
                            options_.monitor_adapter_high &&
                        desc.DesktopCoordinates.left == monitor_rect_hint_.left &&
                        desc.DesktopCoordinates.top == monitor_rect_hint_.top;
                break;
              default:
                break;
            }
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

    // Resolve the stable identity to a *current* GDI name first. Doing this
    // before touching DXGI means a display that was renumbered by the just
    // applied topology still matches by target id.
    resolved_device_name_w_.clear();
    if (!options_.strict_virtual_target && options_.monitor_target_id != 0) {
      auto monitors = enumerate_monitors();
      if (const MonitorInfo* resolved = find_monitor_by_identity(
              monitors, options_.monitor_adapter_low,
              options_.monitor_adapter_high, options_.monitor_target_id,
              options_.monitor_device_name, options_.monitor_handle);
          resolved != nullptr) {
        resolved_device_name_w_ = utf8_to_wide(resolved->name);
        monitor_rect_hint_ = RECT{resolved->left, resolved->top,
                                  resolved->left + resolved->width,
                                  resolved->top + resolved->height};
      }
    }

    bool found = false;
    if (options_.strict_virtual_target) {
      found = find_strict_output(factory.Get(), matched_adapter, matched_output,
                                 matched_desc);
    } else {
      for (int strategy = 0; strategy < 4 && !found; ++strategy) {
        if (strategy == 3 && options_.monitor_target_id == 0) {
          break;
        }
        found = search_output(strategy);
      }
    }

    if (!found) {
      error = "target monitor is not exposed by DXGI (name=" +
              std::string(target_device_name_w_.empty()
                              ? "<unknown>"
                              : wide_to_utf8(target_device_name_w_.c_str())) +
              ", target=" +
              std::to_string(options_.monitor_target_id) + ")";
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

    ComPtr<IDXGIAdapter1> primary_adapter;
    std::uint64_t primary_luid = 0;
    bool has_primary_luid = false;
    std::string primary_adapter_name;
    const std::string adapters_summary = enumerate_dxgi_adapters_summary(
        factory.Get(), primary_adapter, primary_luid, has_primary_luid,
        primary_adapter_name);

    std::string matched_adapter_name;
    std::string dev_err;
    if (!init_d3d_device_on_adapter(matched_adapter.Get(), matched_adapter_name,
                                    dev_err)) {
      error = dev_err;
      return false;
    }
    on_non_primary_adapter_.store(
        has_primary_luid && has_adapter_luid_ &&
            adapter_luid_ != primary_luid,
        std::memory_order_release);
    {
      std::lock_guard lock(name_mutex_);
      matched_adapter_name_ = matched_adapter_name;
      matched_output_name_ = wide_to_utf8(matched_desc.DeviceName);
      dxgi_adapters_summary_ = adapters_summary;
    }

    hr = duplicate_output_for_capture(matched_output.Get(), duplication_);
    output_rotation_ = matched_desc.Rotation;
    if (FAILED(hr)) {
      duplication_.Reset();
      record_duplication_failure(hr, false);
      if (options_.strict_virtual_target) {
        gdi_fallback_mode_ = false;
        gdi_active_.store(false, std::memory_order_relaxed);
        dupl_null_.store(true, std::memory_order_relaxed);
        error = "strict virtual output duplication failed: " + hex_hr(hr);
        return false;
      }
      // Non-strict mirror mode: prefer WGC (GPU 60 fps) before CPU GDI BitBlt.
      std::string out_n, ad_n;
      {
        std::lock_guard lock(name_mutex_);
        out_n = matched_output_name_;
        ad_n = matched_adapter_name_;
      }
      const std::string reason =
          format_duplication_failure_reason(static_cast<std::uint32_t>(hr));
      if (escalation_policy_.on_initial_duplication_failure() ==
          CaptureEscalationAction::EscalateToWgc) {
        ComPtr<IDXGIFactory1> saved_factory = factory_;
        std::string wgc_err;
        push_diag_log("DXGI 初始复制失败，优先尝试 WGC (hr=" + hex_hr(hr) +
                      " reason=" + reason + " output=" + out_n +
                      " adapter=\"" + ad_n + "\") " + adapters_summary);
        cleanup_resources();
        if (start_wgc_backend(wgc_err, /*prefer_primary=*/true)) {
          return true;
        }
        push_diag_log("WGC 不可用，回退至 GDI: " + wgc_err);
        (void)escalation_policy_.on_wgc_unavailable();
        // Restore a basic D3D11 device for preprocessing/encoder if possible.
        std::string restore_name;
        std::string restore_err;
        (void)init_d3d_device_on_adapter(nullptr, restore_name, restore_err);
        factory_ = saved_factory;
        target_device_name_w_ = matched_desc.DeviceName;
        monitor_rect_ = matched_desc.DesktopCoordinates;
        // Never assign a cross-adapter IDXGIOutput onto the recreated default
        // D3D11 device. Re-match on the adapter owning device_, or leave
        // output_ null if the target monitor lives on another adapter.
        matched_output.Reset();
        if (device_ != nullptr) {
          ComPtr<IDXGIDevice> dxgi_device;
          ComPtr<IDXGIAdapter> device_adapter;
          if (SUCCEEDED(device_.As(&dxgi_device)) && dxgi_device != nullptr &&
              SUCCEEDED(dxgi_device->GetAdapter(&device_adapter)) &&
              device_adapter != nullptr) {
            matched_output = find_matching_output_on_adapter(
                device_adapter.Get(), matched_desc,
                matched_desc.Monitor != nullptr ? matched_desc.Monitor
                                                : target);
          }
        }
        {
          std::lock_guard lock(name_mutex_);
          matched_output_name_ = out_n;
          matched_adapter_name_ = ad_n;
          dxgi_adapters_summary_ = adapters_summary;
        }
      }
      // Hybrid GPUs, Remote Desktop and IddCx can reject duplication.
      // Explicitly selected monitors can use the legacy GDI fallback.
      gdi_fallback_mode_ = true;
      gdi_active_.store(true, std::memory_order_relaxed);
      active_backend_.store(CaptureBackend::Gdi, std::memory_order_release);
      std::string msg = "DXGI 桌面复制失败，已进入 GDI 回退 (hr=" + hex_hr(hr) +
                        " reason=" + reason + " output=" + out_n +
                        " adapter=\"" + ad_n + "\") " + adapters_summary;
      if (hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE) {
        msg += std::string("：") + kDxgiNotAvailableHint;
      }
      push_diag_log(std::move(msg));
    } else if (duplication_ != nullptr) {
      dupl_not_available_.store(false, std::memory_order_release);
      DXGI_OUTDUPL_DESC dupl_desc{};
      duplication_->GetDesc(&dupl_desc);
      if (dupl_desc.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED) {
        output_rotation_ = dupl_desc.Rotation;
      }
    }
    dupl_null_.store(duplication_ == nullptr, std::memory_order_relaxed);
    output_ = matched_output;
    target_monitor_ =
        matched_desc.Monitor != nullptr ? matched_desc.Monitor : target;
    monitor_dpi_ = query_monitor_effective_dpi(target_monitor_);
    refresh_output_color_state(output_.Get());
    return true;
  }

  HRESULT duplicate_output_for_capture(IDXGIOutput* out,
                                       ComPtr<IDXGIOutputDuplication>& dup_out) {
    dup_out.Reset();
    if (out == nullptr || device_ == nullptr) {
      return E_POINTER;
    }
    // Prefer IDXGIOutput5::DuplicateOutput1 so Windows HDR / ACM physical
    // monitors deliver native scRGB FP16 or 10-bit PQ instead of DWM's
    // clamped/washed-out 8-bit fallback. Skipped once downgraded to dxgi0.
    if (!escalation_policy_.duplicate_output1_disabled()) {
      ComPtr<IDXGIOutput5> output5;
      if (SUCCEEDED(out->QueryInterface(IID_PPV_ARGS(&output5))) &&
          output5 != nullptr) {
        static constexpr DXGI_FORMAT kFormats[] = {
            DXGI_FORMAT_R16G16B16A16_FLOAT,
            DXGI_FORMAT_R10G10B10A2_UNORM,
            DXGI_FORMAT_B8G8R8A8_UNORM,
        };
        if (options_.strict_virtual_target && !strict_output_is_current(out)) {
          return DXGI_ERROR_ACCESS_LOST;
        }
        duplication_attempts_.fetch_add(1, std::memory_order_relaxed);
        const HRESULT hr1 = output5->DuplicateOutput1(
            device_.Get(), 0U, static_cast<UINT>(std::size(kFormats)), kFormats,
            &dup_out);
        if (SUCCEEDED(hr1) && dup_out != nullptr) {
          if (options_.strict_virtual_target &&
              !strict_output_is_current(out)) {
            dup_out.Reset();
            return DXGI_ERROR_ACCESS_LOST;
          }
          active_backend_.store(CaptureBackend::Dxgi1,
                                std::memory_order_release);
          return hr1;
        }
        dup_out.Reset();
      }
    }
    ComPtr<IDXGIOutput1> output1;
    HRESULT hr = out->QueryInterface(IID_PPV_ARGS(&output1));
    if (FAILED(hr) || output1 == nullptr) {
      return FAILED(hr) ? hr : E_NOINTERFACE;
    }
    if (options_.strict_virtual_target && !strict_output_is_current(out)) {
      return DXGI_ERROR_ACCESS_LOST;
    }
    duplication_attempts_.fetch_add(1, std::memory_order_relaxed);
    hr = output1->DuplicateOutput(device_.Get(), &dup_out);
    if (SUCCEEDED(hr) && options_.strict_virtual_target &&
        !strict_output_is_current(out)) {
      dup_out.Reset();
      return DXGI_ERROR_ACCESS_LOST;
    }
    if (SUCCEEDED(hr) && dup_out != nullptr) {
      active_backend_.store(CaptureBackend::Dxgi0, std::memory_order_release);
    }
    return hr;
  }

  void refresh_output_color_state(IDXGIOutput* out) {
    const auto state = query_output_color_state(
        out, target_device_name_w_, options_.monitor_adapter_low,
        options_.monitor_adapter_high, options_.monitor_target_id);
    output_color_space_ = state.color_space;
    sdr_white_nits_ = state.sdr_white_nits;
    advanced_color_enabled_ = state.advanced_color_enabled;
  }

  ComPtr<IDXGIOutput> find_matching_output_on_adapter(
      IDXGIAdapter* adapter, const DXGI_OUTPUT_DESC& hint_desc,
      HMONITOR hint_monitor) const {
    if (adapter == nullptr) {
      return nullptr;
    }
    for (UINT oi = 0;; ++oi) {
      ComPtr<IDXGIOutput> out;
      const HRESULT output_hr = adapter->EnumOutputs(oi, &out);
      if (FAILED(output_hr) || !out) {
        break;
      }
      DXGI_OUTPUT_DESC desc{};
      if (SUCCEEDED(out->GetDesc(&desc))) {
        const bool name_match =
            hint_desc.DeviceName[0] != L'\0' &&
            _wcsicmp(desc.DeviceName, hint_desc.DeviceName) == 0;
        const bool mon_match =
            hint_monitor != nullptr && desc.Monitor == hint_monitor;
        if (name_match || mon_match) {
          return out;
        }
      }
    }
    return nullptr;
  }

  ComPtr<IDXGIOutput> find_matching_output_from_factory(
      IDXGIFactory1* factory) const {
    if (factory == nullptr) {
      return nullptr;
    }
    for (UINT ai = 0;; ++ai) {
      ComPtr<IDXGIAdapter1> adapter;
      const HRESULT adapter_hr = factory->EnumAdapters1(ai, &adapter);
      if (FAILED(adapter_hr) || !adapter) {
        break;
      }
      for (UINT oi = 0;; ++oi) {
        ComPtr<IDXGIOutput> out;
        const HRESULT output_hr = adapter->EnumOutputs(oi, &out);
        if (FAILED(output_hr) || !out) {
          break;
        }
        DXGI_OUTPUT_DESC desc{};
        if (SUCCEEDED(out->GetDesc(&desc))) {
          const bool name_match =
              !target_device_name_w_.empty() &&
              _wcsicmp(desc.DeviceName, target_device_name_w_.c_str()) == 0;
          const bool resolved_name_match =
              !resolved_device_name_w_.empty() &&
              _wcsicmp(desc.DeviceName, resolved_device_name_w_.c_str()) == 0;
          const bool mon_match =
              target_monitor_ != nullptr && desc.Monitor == target_monitor_;
          if (name_match || resolved_name_match || mon_match) {
            return out;
          }
        }
      }
    }
    return nullptr;
  }

  // DXGI_ERROR_ACCESS_LOST (display mode change, secure desktop, driver reset)
  // drops the duplication while the D3D device stays usable. Retry on the
  // existing output first; if that fails (stale IDXGIOutput after a virtual
  // display add/move or HDR toggle), re-enumerate DXGI outputs and retry.
  void reopen_duplication() {
    const bool force_now =
        reopen_now_.exchange(false, std::memory_order_acq_rel);
    if (force_now) {
      access_denied_streak_ = 0;
      strict_reopen_attempts_ = 0;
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
          monitor_dpi_ = query_monitor_effective_dpi(target_monitor_);
        }
      }
      ComPtr<IDXGIOutputDuplication> next_dup;
      dup_hr = duplicate_output_for_capture(out, next_dup);
      if (FAILED(dup_hr) || next_dup == nullptr) {
        return false;
      }
      DXGI_OUTDUPL_DESC dupl_desc{};
      next_dup->GetDesc(&dupl_desc);
      if (dupl_desc.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED) {
        output_rotation_ = dupl_desc.Rotation;
      } else if (desc.Rotation != DXGI_MODE_ROTATION_UNSPECIFIED) {
        output_rotation_ = desc.Rotation;
      }
      duplication_ = std::move(next_dup);
      refresh_output_color_state(out);
      access_denied_streak_ = 0;
      dupl_null_.store(false, std::memory_order_relaxed);
      dupl_not_available_.store(false, std::memory_order_release);
      if (check_hdr_mode_flip_and_notify()) {
        return true;
      }
      force_keyframe_.store(true, std::memory_order_release);
      signal_work();
      return true;
    };

    if (options_.strict_virtual_target) {
      duplication_.Reset();
      output_.Reset();
      dupl_null_.store(true, std::memory_order_relaxed);
      ComPtr<IDXGIFactory1> factory;
      ComPtr<IDXGIAdapter1> adapter;
      ComPtr<IDXGIOutput> output;
      DXGI_OUTPUT_DESC desc{};
      HRESULT hr = E_FAIL;
      if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
          find_strict_output(factory.Get(), adapter, output, desc)) {
        factory_ = std::move(factory);
        output_ = std::move(output);
        target_device_name_w_ = desc.DeviceName;
        if (try_dup(output_.Get(), hr)) {
          strict_reopen_attempts_ = 0;
          return;
        }
        output_.Reset();
      }
      if (hr == E_ACCESSDENIED && access_denied_streak_ < 3) {
        ++access_denied_streak_;
      }
      constexpr unsigned kMaxStrictReopenAttempts = 8;
      if (++strict_reopen_attempts_ >= kMaxStrictReopenAttempts) {
        running_.store(false, std::memory_order_release);
        signal_work();
        if (on_failure_) {
          on_failure_(std::string(kStrictVirtualOutputUnavailable));
        }
      }
      return;
    }

    // Refresh the factory/output first if DXGI marked the topology stale (e.g.
    // mid-stream HDR toggle), so GetDesc1() reflects the new ColorSpace.
    if (factory_ == nullptr || !factory_->IsCurrent()) {
      ComPtr<IDXGIFactory1> fresh_factory;
      if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&fresh_factory))) &&
          fresh_factory != nullptr) {
        factory_ = fresh_factory;
        if (ComPtr<IDXGIOutput> refreshed =
                find_matching_output_from_factory(factory_.Get());
            refreshed != nullptr) {
          output_ = refreshed;
        }
      }
    }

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
      record_duplication_failure(first_hr, true);
      duplication_.Reset();
      dupl_null_.store(true, std::memory_order_relaxed);
      return;
    }
    access_denied_streak_ = 0;
    HRESULT last_hr = first_hr;
    ComPtr<IDXGIFactory1> factory;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
        factory != nullptr) {
      factory_ = factory;
      if (ComPtr<IDXGIOutput> refreshed =
              find_matching_output_from_factory(factory_.Get());
          refreshed != nullptr) {
        output_ = refreshed;
        HRESULT second_hr = E_FAIL;
        if (try_dup(output_.Get(), second_hr)) {
          return;
        }
        last_hr = second_hr;
        if (second_hr == E_ACCESSDENIED && access_denied_streak_ < 3) {
          ++access_denied_streak_;
        }
      }
    }
    record_duplication_failure(last_hr, true);
    duplication_.Reset();
    dupl_null_.store(true, std::memory_order_relaxed);
  }

  void poll_display_color_changed() {
    if (gdi_fallback_mode_ || duplication_ == nullptr) {
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (last_color_poll_.time_since_epoch().count() != 0 &&
        (now - last_color_poll_) < std::chrono::milliseconds(250)) {
      return;
    }
    last_color_poll_ = now;

    const bool factory_stale = (factory_ != nullptr && !factory_->IsCurrent());
    if (options_.strict_virtual_target &&
        (factory_stale || !strict_output_is_current(output_.Get()))) {
      duplication_.Reset();
      dupl_null_.store(true, std::memory_order_relaxed);
      reopen_duplication();
      return;
    }

    if (factory_stale) {
      ComPtr<IDXGIFactory1> fresh_factory;
      if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&fresh_factory))) &&
          fresh_factory != nullptr) {
        factory_ = fresh_factory;
        if (ComPtr<IDXGIOutput> refreshed =
                find_matching_output_from_factory(factory_.Get());
            refreshed != nullptr) {
          output_ = refreshed;
        }
      }
    }

    const auto next_state = query_output_color_state(
        output_.Get(), target_device_name_w_, options_.monitor_adapter_low,
        options_.monitor_adapter_high, options_.monitor_target_id);
    const bool sdr_changed =
        std::abs(next_state.sdr_white_nits - sdr_white_nits_) > 0.5F;
    const bool color_mode_changed =
        (next_state.color_space != output_color_space_) ||
        (next_state.advanced_color_enabled != advanced_color_enabled_);
    sdr_white_nits_ = next_state.sdr_white_nits;
    if (color_mode_changed || factory_stale) {
      output_color_space_ = next_state.color_space;
      advanced_color_enabled_ = next_state.advanced_color_enabled;
    }
    if (check_hdr_mode_flip_and_notify()) {
      return;
    }
    if (color_mode_changed) {
      reopen_now_.store(true, std::memory_order_release);
      reopen_duplication();
      force_keyframe_.store(true, std::memory_order_release);
      signal_work();
    } else if (sdr_changed) {
      force_keyframe_.store(true, std::memory_order_release);
    }
  }

  [[nodiscard]] bool current_source_is_hdr() const {
    return advanced_color_enabled_ &&
           (output_color_space_ ==
                DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 ||
            output_color_space_ == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
  }

  bool check_hdr_mode_flip_and_notify() {
    if (!active_p010_ ||
        options_.dynamic_range_mode !=
            deskmate::protocol::DynamicRangeMode::Hdr10Pq) {
      return false;
    }
    if (options_.is_virtual_display &&
        options_.vdd_backend == VirtualDisplayBackend::ParsecVdd) {
      return false;
    }
    const bool source_is_hdr = current_source_is_hdr();
    const auto cur_dr =
        effective_dynamic_range_.load(std::memory_order_acquire);
    const bool hdr_state_flipped =
        (source_is_hdr &&
         cur_dr != deskmate::protocol::DynamicRangeMode::Hdr10Pq) ||
        (!source_is_hdr &&
         cur_dr == deskmate::protocol::DynamicRangeMode::Hdr10Pq);
    if (hdr_state_flipped && on_failure_) {
      on_failure_("display_hdr_mode_changed");
      return true;
    }
    return false;
  }

  bool shutdown_encoder_only() {
    encoder_ready_.store(false, std::memory_order_release);
    auto* lifecycle = event_state_ ? &event_state_->lifecycle : nullptr;
    if (!finish_retired_mft_resources(
            lifecycle, kForegroundMftDrainTimeout, [&] {
              shutdown_encoder_resources(
                  encoder_, event_callback_, encoder_activate_, event_gen_,
                  [&] {
                    std::lock_guard lock(codec_api_mutex_);
                    codec_api_.Reset();
                    dynamic_bitrate_policy_.reset_applied();
                  },
                  [&] {
                    std::lock_guard lock(event_state_mutex_);
                    event_state_.reset();
                  });
            })) {
      retire_async_event_bridge();
      return false;
    }
    is_async_mft_.store(false, std::memory_order_release);
    d3d11_encoder_aware_.store(false, std::memory_order_release);
    capture_gpu_enabled_.store(false, std::memory_order_release);
    need_input_count_.store(0, std::memory_order_release);
    encode_pts_index_ = 0;
    submitted_timestamps_us_.clear();
    submitted_start_us_.clear();
    awaiting_forced_idr_ = false;
    forced_idr_submitted_at_ = {};
    return true;
  }

  MftCandidateInfo read_mft_candidate_info(IMFActivate* activate) const {
    MftCandidateInfo info;
    if (activate == nullptr) {
      return info;
    }
    wchar_t* fname = nullptr;
    UINT32 flen = 0;
    if (SUCCEEDED(activate->GetAllocatedString(kMftFriendlyNameAttr, &fname,
                                               &flen)) &&
        fname != nullptr) {
      info.friendly_name = wide_to_utf8(fname);
      CoTaskMemFree(fname);
    }
    wchar_t* vid = nullptr;
    UINT32 vlen = 0;
    if (SUCCEEDED(activate->GetAllocatedString(kMftEnumHardwareVendorIdAttr,
                                               &vid, &vlen)) &&
        vid != nullptr) {
      info.vendor_id_attr = wide_to_utf8(vid);
      CoTaskMemFree(vid);
    }
    UINT64 luid_val = 0;
    if (SUCCEEDED(activate->GetUINT64(kMftEnumAdapterLuidAttr, &luid_val))) {
      info.has_adapter_luid = true;
      info.adapter_luid = static_cast<std::uint64_t>(luid_val);
    }
    return info;
  }

  bool try_activate_encoder_once(IMFActivate* activate,
                                 const std::string& mft_name,
                                 const MftActivationAttempt& attempt,
                                 bool& mft_d3d11_aware_out,
                                 std::string& error) {
    mft_d3d11_aware_out = false;
    if (!shutdown_encoder_only()) {
      error = "previous async MFT callback still draining";
      return false;
    }

    const bool record_startup_mft = !running_.load(std::memory_order_acquire);
    const std::uint64_t act_begin_ns =
        record_startup_mft ? steady_now_ns() : 0U;
    HRESULT hr = activate->ActivateObject(IID_PPV_ARGS(&encoder_));
    if (record_startup_mft) {
      const std::uint64_t act_end_ns = steady_now_ns();
      std::lock_guard lock(startup_timings_mutex_);
      startup_timings_.mft_activate_ns +=
          act_end_ns >= act_begin_ns ? (act_end_ns - act_begin_ns) : 0U;
    }
    if (FAILED(hr) || encoder_ == nullptr) {
      error = mft_name + " activation failed: " + hex_hr(hr);
      return false;
    }
    encoder_activate_ = activate;

    auto abort_activate = [&](std::string msg) {
      error = std::move(msg);
      const bool activate_owned = (encoder_activate_.Get() == activate);
      (void)shutdown_encoder_only();
      if (!activate_owned && activate != nullptr) {
        (void)activate->ShutdownObject();
      }
      return false;
    };

    deskmate::protocol::StreamQualityPreset quality_preset{};
    std::uint16_t max_bitrate_mbps = 0;
    std::uint32_t requested_dynamic_kbps = 0U;
    {
      std::lock_guard lock(codec_api_mutex_);
      quality_preset = options_.quality_preset;
      max_bitrate_mbps = options_.max_bitrate_mbps;
      requested_dynamic_kbps = dynamic_bitrate_policy_.requested_kbps;
    }
    const std::uint32_t user_max_kbps = resolve_user_max_bitrate_kbps(
        quality_preset, max_bitrate_mbps, options_.usb_high_speed_cap);
    UINT32 bitrate = compute_target_bitrate_bps(
        options_.width, options_.height,
        static_cast<int>(std::lround(options_.refresh_hz)), options_.hevc,
        quality_preset, max_bitrate_mbps, options_.usb_high_speed_cap);
    if (requested_dynamic_kbps > 0U) {
      bitrate = compute_constrained_bitrate_kbps(BitrateConstraintInput{
                    user_max_kbps,
                    requested_dynamic_kbps,
                    0U,
                    kMinDynamicBitrateKbps,
                    kMaxDynamicBitrateKbps,
                }) *
                1000U;
    }

    ComPtr<IMFAttributes> attrs;
    if (SUCCEEDED(encoder_->GetAttributes(&attrs)) && attrs != nullptr) {
      UINT32 async_flag = 0;
      if (SUCCEEDED(attrs->GetUINT32(MF_TRANSFORM_ASYNC, &async_flag)) &&
          async_flag != 0) {
        if (FAILED(attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE))) {
          return abort_activate(mft_name + " MF_TRANSFORM_ASYNC_UNLOCK failed");
        }
        is_async_mft_.store(true, std::memory_order_release);
        encoder_.As(&event_gen_);
        if (event_gen_ == nullptr) {
          return abort_activate(mft_name +
                                " async MFT missing IMFMediaEventGenerator");
        }
      }
      if (attempt.apply_pre_type_codec_api) {
        // Enable low-latency mode before media types are locked so hardware
        // MFTs disable lookahead / B-frame reorder buffers at init time.
        (void)attrs->SetUINT32(kMfLowLatencyAttr, TRUE);
      }
      UINT32 d3d11_aware = 0;
      if (SUCCEEDED(attrs->GetUINT32(MF_SA_D3D11_AWARE, &d3d11_aware)) &&
          d3d11_aware != 0) {
        mft_d3d11_aware_out = true;
        if (attempt.attach_d3d_manager && !disable_d3d11_encoder_ &&
            dxgi_manager_ != nullptr) {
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
      std::lock_guard lock(codec_api_mutex_);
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

      const bool text_sharp =
          options_.quality_preset ==
          deskmate::protocol::StreamQualityPreset::TextSharp;
      const bool high_fps = options_.refresh_hz > 65.0;
      VariantInit(&v);
      v.vt = VT_UI4;
      // Keep speed-priority at >60 Hz so TextSharp never drops high-refresh FPS.
      v.ulVal = (text_sharp && !high_fps) ? 20U : 0U;
      (void)codec_api_->SetValue(&kCodecApiCommonQualityVsSpeed, &v);

      VariantInit(&v);
      v.vt = VT_UI4;
      v.ulVal = static_cast<ULONG>(
          static_cast<std::uint64_t>(target_bitrate) *
          (text_sharp ? 135ULL : 130ULL) / 100ULL);
      (void)codec_api_->SetValue(&kCodecApiCommonMaxBitRate, &v);

      VariantInit(&v);
      v.vt = VT_UI4;
      v.ulVal = static_cast<ULONG>(
          compute_vbv_buffer_bytes(target_bitrate, options_.usb_high_speed_cap));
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
      ULONG target_gop = static_cast<ULONG>(std::max(1, fps_hint) * 600);
      HRESULT gop_hr = E_FAIL;
      {
        std::lock_guard lock(codec_api_mutex_);
        if (codec_api_ == nullptr) {
          return;
        }
        VARIANT min_v{}, max_v{}, step_v{};
        VariantInit(&min_v);
        VariantInit(&max_v);
        VariantInit(&step_v);
        auto variant_u32 = [](const VARIANT& var, ULONG fallback) -> ULONG {
          if (var.vt == VT_UI4) return var.ulVal;
          if (var.vt == VT_I4 && var.lVal >= 0)
            return static_cast<ULONG>(var.lVal);
          return fallback;
        };
        if (SUCCEEDED(codec_api_->GetParameterRange(&kCodecApiMPVGOPSize,
                                                    &min_v, &max_v, &step_v))) {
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
        gop_hr = codec_api_->SetValue(&kCodecApiMPVGOPSize, &v);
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
      }
      std::lock_guard nlock(name_mutex_);
      gop_status_ = SUCCEEDED(gop_hr) ? ("gop=" + std::to_string(target_gop))
                                      : ("gopErr=" + hex_hr(gop_hr));
    };

    if (attempt.apply_pre_type_codec_api) {
      apply_codec_api_pre_type(bitrate);
      apply_long_gop(
          static_cast<int>(std::lround(std::max(1.0, options_.refresh_hz))));
    }

    const bool source_wide_gamut =
        advanced_color_enabled_ ||
        output_color_space_ != DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    const bool source_is_hdr = current_source_is_hdr();
    const std::uint8_t req_dr_raw =
        options_.requested_dynamic_range_raw != 0U
            ? options_.requested_dynamic_range_raw
            : static_cast<std::uint8_t>(options_.dynamic_range_mode);
    const auto resolved_cfg = resolve_windows_color_config(
        options_.color_profile_mode, req_dr_raw,
        options_.peer_supports_hdr10 || active_p010_, options_.hevc,
        options_.pixel_format,
        options_.hardware_main10_available || active_p010_, source_is_hdr,
        source_wide_gamut, options_.is_virtual_display, options_.vdd_backend,
        options_.force_fallback_8bit);
    EffectiveColorSpace resolved_color = resolved_cfg.effective_color_space;
    const bool want_display_p3 =
        (resolved_color == EffectiveColorSpace::DisplayP3);
    const bool want_hdr10_pq =
        (active_p010_ &&
         resolved_cfg.effective_dynamic_range ==
             deskmate::protocol::DynamicRangeMode::Hdr10Pq);
    bool p3_accepted = want_display_p3;
    bool color_meta_accepted = want_hdr10_pq;

    double chosen_fps = std::max(1.0, options_.refresh_hz);
    HRESULT out_hr = E_FAIL;
    HRESULT in_hr = E_FAIL;
    const std::uint64_t type_begin_ns =
        record_startup_mft ? steady_now_ns() : 0U;
    const bool configured = try_configure_mft_types(
        encoder_.Get(), options_.width, options_.height, options_.refresh_hz,
        options_.hevc, bitrate, chosen_fps, out_hr, in_hr, want_display_p3,
        &p3_accepted, active_p010_, resolved_cfg.effective_dynamic_range,
        &color_meta_accepted);
    if (record_startup_mft) {
      const std::uint64_t type_end_ns = steady_now_ns();
      std::lock_guard lock(startup_timings_mutex_);
      startup_timings_.mft_type_config_ns +=
          type_end_ns >= type_begin_ns ? (type_end_ns - type_begin_ns) : 0U;
    }
    if (!configured) {
      if (FAILED(out_hr)) {
        return abort_activate(mft_name +
                              " SetOutputType failed: " + hex_hr(out_hr));
      }
      return abort_activate(mft_name +
                            " SetInputType failed: " + hex_hr(in_hr));
    }
    if (want_hdr10_pq && !color_meta_accepted) {
      return abort_activate(mft_name +
                            " rejected BT.2020/ST.2084 HDR10 VUI metadata");
    }
    if (!want_hdr10_pq && want_display_p3 && !p3_accepted) {
      resolved_color = EffectiveColorSpace::Bt709;
    }
    effective_color_space_.store(resolved_color, std::memory_order_release);
    active_pixel_format_.store(
        active_p010_ ? deskmate::protocol::PixelFormat::P010
                     : deskmate::protocol::PixelFormat::Nv12,
        std::memory_order_release);
    effective_dynamic_range_.store(resolved_cfg.effective_dynamic_range,
                                   std::memory_order_release);
    fallback_8bit_.store(resolved_cfg.fallback_8bit, std::memory_order_release);
    parsec_vdd_hdr_limited_.store(resolved_cfg.parsec_vdd_hdr_limited,
                                  std::memory_order_release);
    const int rounded_chosen_fps =
        std::max(1, static_cast<int>(std::lround(chosen_fps)));
    encoder_fps_.store(rounded_chosen_fps, std::memory_order_release);

    if (!attempt.apply_pre_type_codec_api && attrs != nullptr) {
      (void)attrs->SetUINT32(kMfLowLatencyAttr, TRUE);
    }
    apply_codec_api_pre_type(bitrate);
    apply_long_gop(rounded_chosen_fps);

    hr = encoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    if (FAILED(hr) && hr != E_NOTIMPL) {
      return abort_activate(mft_name +
                            " BEGIN_STREAMING failed: " + hex_hr(hr));
    }
    hr = encoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    if (FAILED(hr) && hr != E_NOTIMPL) {
      return abort_activate(mft_name +
                            " START_OF_STREAM failed: " + hex_hr(hr));
    }
    {
      std::lock_guard nlock(name_mutex_);
      encoder_name_ =
          mft_name +
          (is_async_mft_.load(std::memory_order_acquire) ? " [async]"
                                                         : " [sync]") +
          (active_p010_ ? " [p010-main10]" : " [nv12]") +
          (d3d11_encoder_aware_.load(std::memory_order_acquire)
               ? " [d3d11-zc]"
               : (active_p010_ ? " [cpu-p010]" : " [cpu-nv12]")) +
          " @" + std::to_string(encoder_fps_.load(std::memory_order_acquire)) +
          "Hz";
    }
    {
      std::lock_guard lock(codec_api_mutex_);
      last_activated_bitrate_bps_ = bitrate;
      dynamic_bitrate_policy_.last_applied_kbps = bitrate / 1000U;
    }
    encoder_ready_.store(true, std::memory_order_release);
    return true;
  }

  bool try_activate_encoder(IMFActivate* activate,
                            const MftCandidateInfo& info,
                            bool cross_vendor_mismatch, std::string& error) {
    const std::string mft_name =
        info.friendly_name.empty() ? std::string("MF-MFT") : info.friendly_name;
    const bool d3d_available =
        (!disable_d3d11_encoder_ && dxgi_manager_ != nullptr);
    const auto attempts = plan_mft_activation_attempts(
        d3d_available, active_p010_, cross_vendor_mismatch);
    if (attempts.empty()) {
      error = mft_name + " skipped (cross-vendor D3D11 mismatch)";
      return false;
    }

    bool known_not_d3d11_aware = false;
    bool tried_cpu_post_codecapi = false;
    for (const auto& attempt : attempts) {
      if (known_not_d3d11_aware && !attempt.attach_d3d_manager &&
          !attempt.apply_pre_type_codec_api && tried_cpu_post_codecapi) {
        continue;
      }
      bool d3d11_aware = false;
      std::string attempt_err;
      if (try_activate_encoder_once(activate, mft_name, attempt, d3d11_aware,
                                    attempt_err)) {
        return true;
      }
      error = attempt_err;
      if (attempt.attach_d3d_manager && !d3d11_aware) {
        known_not_d3d11_aware = true;
        if (!attempt.apply_pre_type_codec_api) {
          tried_cpu_post_codecapi = true;
        }
      }
    }
    return false;
  }

  bool create_encoder(std::string& error, bool sync_only,
                      bool software_only = false) {
    if (active_p010_ && (sync_only || software_only)) {
      error = "HEVC Main10 (P010) does not allow software sync fallback";
      return false;
    }
    MFT_REGISTER_TYPE_INFO input_type{
        MFMediaType_Video,
        active_p010_ ? kMfVideoFormatP010 : MFVideoFormat_NV12};
    MFT_REGISTER_TYPE_INFO output_type{
        MFMediaType_Video,
        options_.hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264};

    const UINT32 hw_only_flags[] = {
        MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
    };
    const UINT32 all_flags[] = {
        MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
        MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
    };
    const UINT32 sync_flags[] = {
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
    };
    const UINT32* search_flags =
        active_p010_
            ? hw_only_flags
            : ((sync_only || software_only) ? sync_flags : all_flags);
    const std::size_t search_count =
        active_p010_ ? 1U : ((sync_only || software_only) ? 1U : 3U);

    const bool prev_disable_d3d11 = disable_d3d11_encoder_;
    if (software_only) {
      disable_d3d11_encoder_ = true;
    }
    struct RestoreD3dFlag {
      bool& flag;
      bool prev;
      bool keep{false};
      ~RestoreD3dFlag() {
        if (!keep) {
          flag = prev;
        }
      }
    } restore_d3d{disable_d3d11_encoder_, prev_disable_d3d11, false};

    for (std::size_t fi = 0; fi < search_count; ++fi) {
      IMFActivate** activates = nullptr;
      UINT32 count = 0;
      const bool record_startup_mft = !running_.load(std::memory_order_acquire);
      const std::uint64_t enum_begin_ns =
          record_startup_mft ? steady_now_ns() : 0U;
      const HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, search_flags[fi],
                                   &input_type, &output_type, &activates, &count);
      if (record_startup_mft) {
        const std::uint64_t enum_end_ns = steady_now_ns();
        std::lock_guard lock(startup_timings_mutex_);
        startup_timings_.mft_enum_ns +=
            enum_end_ns >= enum_begin_ns ? (enum_end_ns - enum_begin_ns) : 0U;
      }
      if (FAILED(hr) || count == 0 || activates == nullptr) {
        continue;
      }
      const bool is_hw_pass = (search_flags[fi] & MFT_ENUM_FLAG_HARDWARE) != 0;
      std::vector<MftCandidateInfo> candidates;
      candidates.reserve(count);
      for (UINT32 i = 0; i < count; ++i) {
        candidates.push_back(read_mft_candidate_info(activates[i]));
      }
      std::vector<std::size_t> order;
      if (is_hw_pass) {
        order = order_mft_candidate_indices(adapter_vendor_id_,
                                            has_adapter_luid_, adapter_luid_,
                                            candidates);
      } else {
        order.resize(count);
        for (UINT32 i = 0; i < count; ++i) {
          order[i] = i;
        }
      }
      auto release_all = [&]() {
        for (UINT32 j = 0; j < count; ++j) {
          if (activates[j] != nullptr) {
            activates[j]->Release();
          }
        }
        CoTaskMemFree(activates);
      };
      for (std::size_t idx : order) {
        if (software_only && (candidates[idx].has_adapter_luid ||
                              !candidates[idx].vendor_id_attr.empty())) {
          continue;
        }
        const bool cross_vendor =
            is_hw_pass &&
            is_mft_cross_vendor_mismatch(adapter_vendor_id_, candidates[idx]);
        std::string attempt_error;
        const bool ok = try_activate_encoder(activates[idx], candidates[idx],
                                             cross_vendor, attempt_error);
        if (ok) {
          if (software_only) {
            restore_d3d.keep = true;
          }
          release_all();
          return true;
        }
        error = attempt_error;
      }
      release_all();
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

    const double effective_hz = std::max(
        1.0,
        std::min(options_.refresh_hz,
                 static_cast<double>(
                     encoder_fps_.load(std::memory_order_acquire))));
    FramePacer pacer(effective_hz);
    const std::int64_t min_frame_interval_us =
        compute_min_frame_interval_us(effective_hz);
    std::int64_t next_tick_us = 0;
    std::int64_t last_submit_us = 0;
    std::int64_t last_idle_submit_us = 0;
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

    auto submit_cached_frame_if_due = [&](std::uint64_t frame_now_us,
                                          std::int64_t frame_now_i64,
                                          bool immediate) {
      const bool policy_enabled =
          idle_fps_policy_enabled_.load(std::memory_order_acquire);
      const int policy_idle_fps = idle_fps_.load(std::memory_order_acquire);
      const std::int64_t last_act =
          last_activity_us_.load(std::memory_order_acquire);
      const std::int64_t idle_elapsed_us =
          (last_act > 0 && frame_now_i64 >= last_act)
              ? (frame_now_i64 - last_act)
              : 0LL;
      const double idle_hz = resolve_smart_idle_keepalive_hz(
          effective_hz, policy_enabled, policy_idle_fps, idle_elapsed_us);
      const bool smart_paced =
          !immediate && policy_enabled &&
          policy_idle_fps == kIdleFpsModeAuto &&
          idle_elapsed_us >= 1'000'000LL &&
          idle_hz > 0.0 && idle_hz < (effective_hz - 0.01);
      is_idle_paced_.store(smart_paced, std::memory_order_release);
      if (!immediate &&
          (idle_hz <= 0.0 ||
           !is_capture_min_interval_satisfied(
               frame_now_i64, last_idle_submit_us,
               compute_min_frame_interval_us(idle_hz)))) {
        return;
      }
      const bool submitted = submit_cached_frame(frame_now_us);
      if (submitted) {
        last_idle_submit_us = frame_now_i64;
        if (!immediate) {
          idle_repeat_frames_.fetch_add(1, std::memory_order_relaxed);
        }
      }
      if (!record_capture_submit_result(last_submit_us, frame_now_i64,
                                        submitted)) {
        cache_fail_count_.fetch_add(1, std::memory_order_relaxed);
      }
    };

    while (running_.load(std::memory_order_acquire)) {
      const bool need_immediate_before_wait =
          encoded_frames_.load(std::memory_order_relaxed) == 0 ||
          force_keyframe_.load(std::memory_order_acquire);
      const CapturePacingWaitDecision wait_plan =
          resolve_capture_wait_deadline_us(next_tick_us, last_submit_us,
                                           min_frame_interval_us,
                                           need_immediate_before_wait);
      if (wait_plan.wait_deadline_us > 0) {
        const auto wait_start_us = current_time_us();
        wait_until_us(wait_plan.wait_deadline_us);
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
      const bool spacing_ok = is_capture_min_interval_satisfied(
          now_i64, last_submit_us, min_frame_interval_us);
      const bool usb_congested = (is_congested_ && is_congested_());
      const bool mft_congested =
          is_async_mft_.load(std::memory_order_acquire) &&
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

      if (wgc_active_.load(std::memory_order_acquire)) {
        auto abort_wgc_strict = [&]() {
          push_diag_log("严格 WGC 保护触发：虚拟目标关闭、漂移或不再独立，立即停止");
          pending_frames_.discard();
          wgc_.stop();
          wgc_active_.store(false, std::memory_order_release);
          running_.store(false, std::memory_order_release);
          signal_work();
          if (on_failure_) {
            on_failure_(std::string(kStrictVirtualOutputUnavailable));
          }
        };
        if (options_.strict_virtual_target) {
          if (wgc_.is_item_closed()) {
            abort_wgc_strict();
            break;
          }
          const auto now_tp = std::chrono::steady_clock::now();
          if (last_wgc_guard_check_.time_since_epoch().count() == 0 ||
              (now_tp - last_wgc_guard_check_) >=
                  std::chrono::milliseconds(250)) {
            last_wgc_guard_check_ = now_tp;
            const auto monitors = enumerate_monitors();
            if (!validate_strict_wgc_target(
                    monitors, options_.strict_virtual_target,
                    wgc_target_handle_, wgc_target_device_name_,
                    wgc_.is_item_closed())) {
              abort_wgc_strict();
              break;
            }
            if (const auto* source = resolve_strict_virtual_capture_source(
                    monitors, *options_.strict_virtual_target);
                source != nullptr) {
              monitor_rect_ = RECT{source->left, source->top,
                                   source->left + source->width,
                                   source->top + source->height};
              monitor_dpi_ = query_monitor_effective_dpi(
                  reinterpret_cast<HMONITOR>(source->handle));
            }
          }
        }
        const bool no_cached_frame_wgc =
            (!capture_gpu_enabled_.load(std::memory_order_acquire) ||
             (!pending_capture_state_.has_valid_vp_input &&
              !has_latest_nv12_ && !has_cached_slot())) &&
            !pending_capture_state_.vp_frame_unencoded &&
            !pending_capture_state_.cpu_frame_unencoded && last_nv12_.empty();
        const std::uint32_t wgc_wait_ms =
            (encoded_frames_.load(std::memory_order_relaxed) == 0 &&
             no_cached_frame_wgc)
                ? 8U
                : 0U;
        ComPtr<ID3D11Texture2D> wgc_tex;
        bool pool_recreated = false;
        const bool got_wgc_frame =
            wgc_.try_acquire_frame(wgc_tex, pool_recreated, wgc_wait_ms);
        if (options_.strict_virtual_target && wgc_.is_item_closed()) {
          abort_wgc_strict();
          break;
        }
        if (pool_recreated) {
          if (options_.strict_virtual_target) {
            const auto monitors = enumerate_monitors();
            if (!validate_strict_wgc_target(
                    monitors, options_.strict_virtual_target,
                    wgc_target_handle_, wgc_target_device_name_,
                    wgc_.is_item_closed())) {
              abort_wgc_strict();
              break;
            }
            if (const auto* source = resolve_strict_virtual_capture_source(
                    monitors, *options_.strict_virtual_target);
                source != nullptr) {
              monitor_rect_ = RECT{source->left, source->top,
                                   source->left + source->width,
                                   source->top + source->height};
              monitor_dpi_ = query_monitor_effective_dpi(
                  reinterpret_cast<HMONITOR>(source->handle));
            }
          }
          continue;
        }
        if (got_wgc_frame && wgc_tex != nullptr) {
          if (options_.strict_virtual_target) {
            const auto monitors = enumerate_monitors();
            if (!validate_strict_wgc_target(
                    monitors, options_.strict_virtual_target,
                    wgc_target_handle_, wgc_target_device_name_,
                    wgc_.is_item_closed())) {
              wgc_tex.Reset();
              abort_wgc_strict();
              break;
            }
          }
          output_rotation_ = DXGI_MODE_ROTATION_IDENTITY;
          D3D11_TEXTURE2D_DESC src_desc{};
          bool used_gpu_vp = false;
          const bool copied =
              copy_source_for_readback(wgc_tex.Get(), src_desc, used_gpu_vp);
          wgc_tex.Reset();
          if (copied) {
            escalation_policy_.on_frame_received();
            received_frames_.fetch_add(1, std::memory_order_relaxed);
            last_activity_us_.store(now_i64, std::memory_order_release);
            is_idle_paced_.store(false, std::memory_order_release);
            record_first_capture_frame();
            if (!congested && (need_immediate || spacing_ok)) {
              const bool submitted = record_capture_submit_result(
                  last_submit_us, now_i64,
                  encode_copied_frame(src_desc, used_gpu_vp, now_us));
              pending_capture_state_.on_encode_submitted(used_gpu_vp,
                                                         submitted);
              if (submitted) {
                cursor_dirty = false;
              }
            } else {
              pending_capture_state_.on_encode_submitted(used_gpu_vp, false);
            }
          }
          continue;
        }
        if (!wgc_.cursor_capture_enabled && poll_cursor_changed()) {
          cursor_dirty = true;
          last_activity_us_.store(now_i64, std::memory_order_release);
          is_idle_paced_.store(false, std::memory_order_release);
        }
        switch (pending_capture_state_.choose_idle_action(
            congested, (need_immediate || spacing_ok),
            !wgc_.cursor_capture_enabled && cursor_dirty)) {
          case IdleCaptureRetryAction::SubmitPendingVpFrame: {
            if (!wgc_.cursor_capture_enabled && cursor_dirty) {
              restore_prev_cursor_patch();
              draw_cursor_on_vp_input();
            }
            const bool submitted = record_capture_submit_result(
                last_submit_us, now_i64,
                encode_copied_frame(last_vp_src_desc_, true, now_us));
            pending_capture_state_.on_encode_submitted(true, submitted);
            if (submitted) {
              cursor_dirty = false;
            }
            break;
          }
          case IdleCaptureRetryAction::SubmitPendingCpuFrame: {
            const bool submitted = record_capture_submit_result(
                last_submit_us, now_i64,
                encode_copied_frame(last_cpu_src_desc_, false, now_us));
            pending_capture_state_.on_encode_submitted(false, submitted);
            if (submitted) {
              cursor_dirty = false;
            }
            break;
          }
          case IdleCaptureRetryAction::SubmitCursorOnlyFrame:
            if (record_capture_submit_result(
                    last_submit_us, now_i64,
                    encode_cursor_only_frame(now_us))) {
              cursor_dirty = false;
            }
            break;
          case IdleCaptureRetryAction::SubmitCachedFrameIfDue:
            submit_cached_frame_if_due(now_us, now_i64, need_immediate);
            break;
          case IdleCaptureRetryAction::None:
            break;
        }
        continue;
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
        pending_capture_state_.reset_cpu();
        if (!last_nv12_.empty()) {
          record_first_capture_frame();
        }
        if (!last_nv12_.empty() && !congested &&
            (need_immediate || spacing_ok)) {
          received_frames_.fetch_add(1, std::memory_order_relaxed);
          last_activity_us_.store(now_i64, std::memory_order_release);
          is_idle_paced_.store(false, std::memory_order_release);
          (void)record_capture_submit_result(
              last_submit_us, now_i64, submit_nv12(last_nv12_, now_us));
        }
        continue;
      }

      if (duplication_ == nullptr) {
        (void)reopen_duplication();
        if (duplication_ == nullptr) {
          if (!options_.strict_virtual_target && !congested &&
              (need_immediate || spacing_ok)) {
            submit_cached_frame_if_due(now_us, now_i64, need_immediate);
          }
          continue;
        }
      }
      if (options_.strict_virtual_target && !factory_->IsCurrent()) {
        duplication_.Reset();
        dupl_null_.store(true, std::memory_order_relaxed);
        continue;
      }
      poll_display_color_changed();
      if (duplication_ == nullptr) {
        continue;
      }

      const bool no_cached_frame =
          (!capture_gpu_enabled_.load(std::memory_order_acquire) ||
           (!pending_capture_state_.has_valid_vp_input && !has_latest_nv12_ &&
            !has_cached_slot())) &&
          !pending_capture_state_.vp_frame_unencoded &&
          !pending_capture_state_.cpu_frame_unencoded && last_nv12_.empty();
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
          pointer_only_count_.fetch_add(1, std::memory_order_relaxed);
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
              pointer_only_count_.fetch_add(1, std::memory_order_relaxed);
              if (poll_cursor_changed()) {
                cursor_dirty = true;
              }
              resource.Reset();
              duplication_->ReleaseFrame();
            }
          }
        }
      }
      if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        acquire_timeout_count_.fetch_add(1, std::memory_order_relaxed);
      }

      if (FAILED(hr) && hr != DXGI_ERROR_WAIT_TIMEOUT) {
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
            (device_ != nullptr && device_->GetDeviceRemovedReason() != S_OK)) {
          running_.store(false, std::memory_order_release);
          signal_work();
          if (on_failure_) {
            on_failure_("dxgi_device_removed");
          }
          break;
        }
        // Treat any mid-stream AcquireNextFrame failure (ACCESS_LOST,
        // INVALID_CALL, SESSION_DISCONNECTED, etc. during virtual display
        // add/move/mode changes) as a recoverable duplication loss: record the
        // exact HRESULT and escalate dxgi1 -> dxgi0 (recreate device) -> wgc
        // when cap=0 keeps looping on hybrid-GPU laptops.
        const std::uint32_t hr_u = static_cast<std::uint32_t>(hr);
        last_acquire_hr_.store(hr_u, std::memory_order_release);
        {
          std::lock_guard lock(name_mutex_);
          acquire_fail_counts_.record(hr_u);
        }
        dupl_lost_count_.fetch_add(1, std::memory_order_relaxed);
        duplication_.Reset();
        dupl_null_.store(true, std::memory_order_relaxed);
        const auto esc_action = escalation_policy_.on_acquire_fatal_failure(
            received_frames_.load(std::memory_order_relaxed));
        if (esc_action ==
            CaptureEscalationAction::DowngradeToDxgi0AndRecreateDevice) {
          (void)escalate_to_dxgi0_in_capture_loop(hr);
          continue;
        }
        if (esc_action == CaptureEscalationAction::EscalateToWgc) {
          (void)escalate_to_wgc_in_capture_loop(hr);
          continue;
        }
        (void)reopen_duplication();
        if (device_ != nullptr && device_->GetDeviceRemovedReason() != S_OK) {
          running_.store(false, std::memory_order_release);
          signal_work();
          if (on_failure_) {
            on_failure_("dxgi_device_removed");
          }
          break;
        }
        if (!options_.strict_virtual_target && !congested &&
            (need_immediate || spacing_ok)) {
          submit_cached_frame_if_due(now_us, now_i64, need_immediate);
        }
        continue;
      }

      if (got_image) {
        escalation_policy_.on_frame_received();
        if (poll_cursor_changed()) {
          cursor_dirty = true;
        }
        ComPtr<ID3D11Texture2D> texture;
        D3D11_TEXTURE2D_DESC src_desc{};
        bool used_gpu_vp = false;
        bool copied = false;
        if (SUCCEEDED(resource.As(&texture)) && texture != nullptr) {
          received_frames_.fetch_add(1, std::memory_order_relaxed);
          last_activity_us_.store(now_i64, std::memory_order_release);
          is_idle_paced_.store(false, std::memory_order_release);
          copied = copy_source_for_readback(texture.Get(), src_desc, used_gpu_vp);
        }
        // Release the DXGI frame immediately after the GPU CopyResource so DWM
        // is never stalled while we run VideoProcessorBlt, readback Map, or MFT
        // encode.
        texture.Reset();
        resource.Reset();
        duplication_->ReleaseFrame();

        if (copied) {
          record_first_capture_frame();
          if (!congested && (need_immediate || spacing_ok)) {
            const bool submitted = record_capture_submit_result(
                last_submit_us, now_i64,
                encode_copied_frame(src_desc, used_gpu_vp, now_us));
            pending_capture_state_.on_encode_submitted(used_gpu_vp, submitted);
            if (submitted) {
              cursor_dirty = false;
            }
          } else {
            pending_capture_state_.on_encode_submitted(used_gpu_vp, false);
          }
        }
        continue;
      }

      if (poll_cursor_changed()) {
        cursor_dirty = true;
        last_activity_us_.store(now_i64, std::memory_order_release);
        is_idle_paced_.store(false, std::memory_order_release);
      }
      switch (pending_capture_state_.choose_idle_action(
          congested, (need_immediate || spacing_ok), cursor_dirty)) {
        case IdleCaptureRetryAction::SubmitPendingVpFrame: {
          if (cursor_dirty) {
            restore_prev_cursor_patch();
            draw_cursor_on_vp_input();
          }
          const bool submitted = record_capture_submit_result(
              last_submit_us, now_i64,
              encode_copied_frame(last_vp_src_desc_, true, now_us));
          pending_capture_state_.on_encode_submitted(true, submitted);
          if (submitted) {
            cursor_dirty = false;
          }
          break;
        }
        case IdleCaptureRetryAction::SubmitPendingCpuFrame: {
          const bool submitted = record_capture_submit_result(
              last_submit_us, now_i64,
              encode_copied_frame(last_cpu_src_desc_, false, now_us));
          pending_capture_state_.on_encode_submitted(false, submitted);
          if (submitted) {
            cursor_dirty = false;
          }
          break;
        }
        case IdleCaptureRetryAction::SubmitCursorOnlyFrame:
          if (record_capture_submit_result(
                  last_submit_us, now_i64,
                  encode_cursor_only_frame(now_us))) {
            cursor_dirty = false;
          }
          break;
        case IdleCaptureRetryAction::SubmitCachedFrameIfDue:
          submit_cached_frame_if_due(now_us, now_i64, need_immediate);
          break;
        case IdleCaptureRetryAction::None:
          break;
      }
    }

    if (com_owned) {
      CoUninitialize();
    }
    if (mmcs != nullptr) {
      (void)AvRevertMmThreadCharacteristics(mmcs);
    }
  }

  static std::uint64_t steady_now_ns() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
  }

  void record_first_capture_frame() {
    if (!first_capture_frame_recorded_.load(std::memory_order_relaxed)) {
      bool expected = false;
      if (first_capture_frame_recorded_.compare_exchange_strong(
              expected, true, std::memory_order_acq_rel)) {
        const std::uint64_t now_ns = steady_now_ns();
        const std::uint64_t delay_ns =
            (start_return_ns_ > 0 && now_ns >= start_return_ns_)
                ? (now_ns - start_return_ns_)
                : 0U;
        first_capture_frame_ns_.store(delay_ns, std::memory_order_release);
      }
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
    std::shared_ptr<MftEventState> state;
    { std::lock_guard lock(event_state_mutex_); state = event_state_; }
    return wait_for_encoder_events(
        running_, work_event_.get(), state ? state->wake_event : nullptr,
        timeout_ms, wait_for_win32_encoder_events);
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
      if (pause_encoder_for_rebind_.load(std::memory_order_acquire)) {
        std::unique_lock rlock(rebind_mutex_);
        encoder_paused_ = true;
        rebind_cv_.notify_all();
        rebind_cv_.wait(rlock, [&] {
          return !pause_encoder_for_rebind_.load(std::memory_order_acquire) ||
                 !running_.load(std::memory_order_acquire);
        });
        encoder_paused_ = false;
        continue;
      }
      auto pending = pending_frames_.take();
      if (!pending.has_value()) {
        pump_async_events(0);
        if (is_async_mft_.load(std::memory_order_acquire) &&
            running_.load(std::memory_order_acquire)) {
          const bool has_inflight =
              static_cast<std::uint64_t>(submitted_frames_) >
              encoded_frames_.load(std::memory_order_relaxed);
          if (has_inflight) {
            (void)check_async_mft_stall(true);
          }
        }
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
        if (!pending_frames_.restore_front(std::move(*pending)) && slot >= 0) {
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
      if (cap_win_start_us_ == 0 ||
          (now_us - cap_win_start_us_) >= 5'000'000ULL) {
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
    if (options_.strict_virtual_target) {
      return;
    }
    if (target_monitor_ != nullptr) {
      MONITORINFOEXW mi{};
      mi.cbSize = sizeof(mi);
      if (GetMonitorInfoW(target_monitor_, &mi)) {
        monitor_rect_ = mi.rcMonitor;
      }
    }
    const int src_w = std::max(
        1, static_cast<int>(monitor_rect_.right - monitor_rect_.left));
    const int src_h = std::max(
        1, static_cast<int>(monitor_rect_.bottom - monitor_rect_.top));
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
    HBITMAP bmp =
        CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp != nullptr && bits != nullptr) {
      HGDIOBJ prev = SelectObject(mem_dc, bmp);
      if (BitBlt(mem_dc, 0, 0, src_w, src_h, screen_dc, monitor_rect_.left,
                 monitor_rect_.top, SRCCOPY | CAPTUREBLT)) {
        POINT cur_pos{};
        HCURSOR cur_handle = nullptr;
        if (query_effective_cursor(cur_pos, cur_handle)) {
          ICONINFO ii{};
          if (GetIconInfo(cur_handle, &ii)) {
            int icon_w = GetSystemMetrics(SM_CXCURSOR);
            int icon_h = GetSystemMetrics(SM_CYCURSOR);
            BITMAP bm{};
            if (ii.hbmColor != nullptr &&
                GetObjectW(ii.hbmColor, sizeof(bm), &bm) > 0 && bm.bmWidth > 0 &&
                bm.bmHeight != 0) {
              icon_w = bm.bmWidth;
              icon_h = std::abs(bm.bmHeight);
            } else if (ii.hbmMask != nullptr &&
                       GetObjectW(ii.hbmMask, sizeof(bm), &bm) > 0 &&
                       bm.bmWidth > 0 && bm.bmHeight != 0) {
              icon_w = bm.bmWidth;
              icon_h =
                  std::max(1, static_cast<int>(std::abs(bm.bmHeight)) / 2);
            }
            if (ii.hbmMask != nullptr) DeleteObject(ii.hbmMask);
            if (ii.hbmColor != nullptr) DeleteObject(ii.hbmColor);
            monitor_dpi_ = query_monitor_effective_dpi(target_monitor_);
            const auto metrics = compute_scaled_cursor_metrics(
                icon_w, icon_h, static_cast<int>(ii.xHotspot),
                static_cast<int>(ii.yHotspot),
                static_cast<int>(query_system_dpi()),
                static_cast<int>(monitor_dpi_),
                static_cast<int>(kCursorPatchSize));
            const int cx = cur_pos.x - monitor_rect_.left - metrics.hotspot_x;
            const int cy = cur_pos.y - monitor_rect_.top - metrics.hotspot_y;
            (void)DrawIconEx(mem_dc, cx, cy, cur_handle, metrics.draw_width,
                             metrics.draw_height, 0, nullptr, DI_NORMAL);
          }
        }
        if (active_p010_) {
          convert_bgra_to_p010_bt709_limited(
              static_cast<const std::uint8_t*>(bits), src_w * 4, src_w, src_h,
              options_.width, options_.height, last_nv12_);
        } else {
          convert_bgra_to_nv12_bt709_limited(
              static_cast<const std::uint8_t*>(bits), src_w * 4, src_w, src_h,
              options_.width, options_.height, last_nv12_);
        }
      }
      SelectObject(mem_dc, prev);
      DeleteObject(bmp);
    }
    DeleteDC(mem_dc);
    ReleaseDC(nullptr, screen_dc);
  }

  bool ensure_processor(const D3D11_TEXTURE2D_DESC& upright_desc) {
    const UINT out_width = options_.width;
    const UINT out_height = options_.height;
    const bool ready =
        active_p010_
            ? (vp_input_ != nullptr && vp_input_srv_ != nullptr &&
               p010_preprocess_ps_ != nullptr && p010_y_ps_ != nullptr &&
               p010_uv_ps_ != nullptr)
            : (processor_ != nullptr && vp_input_ != nullptr);
    if (ready && processor_src_width_ == upright_desc.Width &&
        processor_src_height_ == upright_desc.Height &&
        processor_src_format_ == upright_desc.Format &&
        output_width_ == out_width && output_height_ == out_height) {
      return true;
    }
    processor_.Reset();
    enumerator_.Reset();
    vp_input_view_.Reset();
    vp_input_srv_.Reset();
    vp_input_rtv_.Reset();
    vp_input_.Reset();
    pending_capture_state_.reset_vp();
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
    cached_cursor_dpi_ = 0U;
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
    pending_capture_state_.reset_vp();
    {
      std::lock_guard lock(pool_mutex_);
      transient_gpu_texture_.Reset();
    }
    readback_.Reset();
    vp_verified_ = false;
    vp_zero_frames_ = 0;

    processor_src_width_ = upright_desc.Width;
    processor_src_height_ = upright_desc.Height;
    processor_src_format_ = upright_desc.Format;
    output_width_ = out_width;
    output_height_ = out_height;

    if (active_p010_) {
      if (!ensure_p010_pipeline()) {
        return false;
      }
      D3D11_TEXTURE2D_DESC in_desc{};
      in_desc.Width = out_width;
      in_desc.Height = out_height;
      in_desc.MipLevels = 1;
      in_desc.ArraySize = 1;
      in_desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
      in_desc.SampleDesc.Count = 1;
      in_desc.SampleDesc.Quality = 0;
      in_desc.Usage = D3D11_USAGE_DEFAULT;
      in_desc.MiscFlags = 0;
      in_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
      if (FAILED(device_->CreateTexture2D(&in_desc, nullptr, &vp_input_)) ||
          FAILED(device_->CreateRenderTargetView(vp_input_.Get(), nullptr,
                                                 &vp_input_rtv_)) ||
          FAILED(device_->CreateShaderResourceView(vp_input_.Get(), nullptr,
                                                   &vp_input_srv_))) {
        vp_input_srv_.Reset();
        vp_input_rtv_.Reset();
        vp_input_.Reset();
        return false;
      }
      D3D11_TEXTURE2D_DESC backup_desc{};
      backup_desc.Width = kCursorPatchSize;
      backup_desc.Height = kCursorPatchSize;
      backup_desc.MipLevels = 1;
      backup_desc.ArraySize = 1;
      backup_desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
      backup_desc.SampleDesc.Count = 1;
      backup_desc.SampleDesc.Quality = 0;
      backup_desc.Usage = D3D11_USAGE_DEFAULT;
      backup_desc.BindFlags = 0;
      backup_desc.MiscFlags = 0;
      if (SUCCEEDED(device_->CreateTexture2D(&backup_desc, nullptr,
                                             &cursor_backup_))) {
        (void)ensure_cursor_pipeline();
      } else {
        cursor_backup_.Reset();
      }
      D3D11_TEXTURE2D_DESC target{};
      target.Width = out_width;
      target.Height = out_height;
      target.MipLevels = 1;
      target.ArraySize = 1;
      target.Format = DXGI_FORMAT_P010;
      target.SampleDesc.Count = 1;
      target.SampleDesc.Quality = 0;
      target.Usage = D3D11_USAGE_STAGING;
      target.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      target.BindFlags = 0;
      if (FAILED(device_->CreateTexture2D(&target, nullptr, &readback_))) {
        cursor_backup_.Reset();
        vp_input_srv_.Reset();
        vp_input_rtv_.Reset();
        vp_input_.Reset();
        return false;
      }
      D3D11_TEXTURE2D_DESC latest_desc{};
      latest_desc.Width = out_width;
      latest_desc.Height = out_height;
      latest_desc.MipLevels = 1;
      latest_desc.ArraySize = 1;
      latest_desc.Format = DXGI_FORMAT_P010;
      latest_desc.SampleDesc.Count = 1;
      latest_desc.Usage = D3D11_USAGE_DEFAULT;
      latest_desc.BindFlags = 0;
      if (FAILED(
              device_->CreateTexture2D(&latest_desc, nullptr, &latest_nv12_))) {
        latest_nv12_.Reset();
      }
      has_latest_nv12_ = false;
      if (!create_nv12_pool()) {
        latest_nv12_.Reset();
        readback_.Reset();
        cursor_backup_.Reset();
        vp_input_srv_.Reset();
        vp_input_rtv_.Reset();
        vp_input_.Reset();
        return false;
      }
      return true;
    }

    ComPtr<ID3D11VideoDevice> video_device;
    ComPtr<ID3D11VideoContext> video_context;
    device_.As(&video_device);
    device_context_.As(&video_context);
    if (video_device == nullptr || video_context == nullptr) {
      return false;
    }
    // The preprocessing pass normalizes HDR/WCG, rotation, and downscaling
    // into 8-bit sRGB BGRA at the exact output dimensions so VideoProcessorBlt
    // only performs a deterministic 1:1 sRGB -> BT.709 limited NV12 pass.
    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
    content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content.InputWidth = out_width;
    content.InputHeight = out_height;
    content.OutputWidth = out_width;
    content.OutputHeight = out_height;
    content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    if (FAILED(video_device->CreateVideoProcessorEnumerator(&content,
                                                            &enumerator_)) ||
        FAILED(video_device->CreateVideoProcessor(enumerator_.Get(), 0,
                                                  &processor_))) {
      return false;
    }
    video_device_ = video_device;
    video_context_ = video_context;

    const RECT dst_rc{0, 0, static_cast<LONG>(out_width),
                      static_cast<LONG>(out_height)};
    video_context_->VideoProcessorSetStreamSourceRect(processor_.Get(), 0, TRUE,
                                                      &dst_rc);
    video_context_->VideoProcessorSetStreamDestRect(processor_.Get(), 0, TRUE,
                                                    &dst_rc);
    video_context_->VideoProcessorSetOutputTargetRect(processor_.Get(), TRUE,
                                                      &dst_rc);
    // Disable driver auto-processing (dynamic contrast, noise reduction,
    // edge smoothing) so crisp desktop UI text is never softened or washed out.
    video_context_->VideoProcessorSetStreamAutoProcessingMode(processor_.Get(),
                                                             0, FALSE);

    // Desktop BGRA is full-range sRGB (BT.709 primaries) and the NV12 output is
    // consumed as BT.709 limited ("studio") range. Without these calls the
    // VideoProcessor keeps driver-default ranges, so the encoder receives
    // full-range samples and the decoder expands them a second time - the
    // washed-out / lifted-black Windows picture.
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE input_color_space{};
    input_color_space.Usage = 0;         // playback
    input_color_space.RGB_Range = 0;     // full 0-255 RGB input
    input_color_space.YCbCr_Matrix = 1;  // BT.709
    input_color_space.YCbCr_xvYCC = 0;
    input_color_space.Nominal_Range =
        D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
    video_context_->VideoProcessorSetStreamColorSpace(processor_.Get(), 0,
                                                      &input_color_space);

    D3D11_VIDEO_PROCESSOR_COLOR_SPACE output_color_space{};
    output_color_space.Usage = 0;
    output_color_space.RGB_Range = 0;
    output_color_space.YCbCr_Matrix = 1;  // BT.709
    output_color_space.YCbCr_xvYCC = 0;
    output_color_space.Nominal_Range =
        D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
    video_context_->VideoProcessorSetOutputColorSpace(processor_.Get(),
                                                      &output_color_space);

    // Prefer the typed DXGI colour-space API (Win10 1703+) because it also
    // pins the transfer function; fall back silently on older drivers.
    ComPtr<ID3D11VideoContext1> video_context1;
    if (SUCCEEDED(video_context_.As(&video_context1)) &&
        video_context1 != nullptr) {
      video_context1->VideoProcessorSetStreamColorSpace1(
          processor_.Get(), 0, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
      video_context1->VideoProcessorSetOutputColorSpace1(
          processor_.Get(), DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709);
    }

    D3D11_TEXTURE2D_DESC in_desc{};
    in_desc.Width = out_width;
    in_desc.Height = out_height;
    in_desc.MipLevels = 1;
    in_desc.ArraySize = 1;
    in_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    in_desc.SampleDesc.Count = 1;
    in_desc.SampleDesc.Quality = 0;
    in_desc.Usage = D3D11_USAGE_DEFAULT;
    in_desc.MiscFlags = 0;
    in_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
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
    backup_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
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
  bool probe_p010_gpu_rtv_support(std::string& error) {
    if (device_ == nullptr) {
      error = "main10_hw_p010_rtv_unsupported: device missing";
      return false;
    }
    UINT fmt_support = 0;
    constexpr UINT kRequiredSupport =
        D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_RENDER_TARGET;
    if (FAILED(device_->CheckFormatSupport(DXGI_FORMAT_P010, &fmt_support)) ||
        (fmt_support & kRequiredSupport) != kRequiredSupport) {
      error = "main10_hw_p010_rtv_unsupported: CheckFormatSupport(P010)=" +
              hex_hr(static_cast<HRESULT>(fmt_support));
      return false;
    }
    if (!ensure_p010_pipeline()) {
      error = "main10_hw_p010_rtv_unsupported: P010 shader pipeline failed";
      return false;
    }
    D3D11_TEXTURE2D_DESC probe_desc{};
    probe_desc.Width = 4;
    probe_desc.Height = 4;
    probe_desc.MipLevels = 1;
    probe_desc.ArraySize = 1;
    probe_desc.Format = DXGI_FORMAT_P010;
    probe_desc.SampleDesc.Count = 1;
    probe_desc.Usage = D3D11_USAGE_DEFAULT;
    probe_desc.BindFlags =
        D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> probe_tex;
    if (FAILED(device_->CreateTexture2D(&probe_desc, nullptr, &probe_tex))) {
      probe_desc.BindFlags = D3D11_BIND_RENDER_TARGET;
      if (FAILED(device_->CreateTexture2D(&probe_desc, nullptr, &probe_tex))) {
        error = "main10_hw_p010_rtv_unsupported: P010 probe texture failed";
        return false;
      }
    }
    D3D11_RENDER_TARGET_VIEW_DESC y_desc{};
    y_desc.Format = DXGI_FORMAT_R16_UNORM;
    y_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    y_desc.Texture2D.MipSlice = 0;
    D3D11_RENDER_TARGET_VIEW_DESC uv_desc{};
    uv_desc.Format = DXGI_FORMAT_R16G16_UNORM;
    uv_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    uv_desc.Texture2D.MipSlice = 0;
    ComPtr<ID3D11RenderTargetView> probe_y_rtv;
    ComPtr<ID3D11RenderTargetView> probe_uv_rtv;
    if (FAILED(device_->CreateRenderTargetView(probe_tex.Get(), &y_desc,
                                               &probe_y_rtv)) ||
        FAILED(device_->CreateRenderTargetView(probe_tex.Get(), &uv_desc,
                                               &probe_uv_rtv))) {
      error = "main10_hw_p010_rtv_unsupported: R16/R16G16 RTV failed";
      return false;
    }
    return true;
  }

  bool create_nv12_pool() {
    D3D11_TEXTURE2D_DESC target{};
    target.Width = options_.width;
    target.Height = options_.height;
    target.MipLevels = 1;
    target.ArraySize = 1;
    target.Format = active_p010_ ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
    target.SampleDesc.Count = 1;
    target.Usage = D3D11_USAGE_DEFAULT;
    target.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    std::vector<Nv12Slot> pool;
    pool.reserve(kNv12PoolSize);
    for (std::size_t i = 0; i < kNv12PoolSize; ++i) {
      Nv12Slot slot;
      if (FAILED(device_->CreateTexture2D(&target, nullptr, &slot.texture))) {
        target.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device_->CreateTexture2D(&target, nullptr, &slot.texture))) {
          std::lock_guard lock(pool_mutex_);
          nv12_pool_.clear();
          pool_ready_ = false;
          return false;
        }
      }
      if (active_p010_) {
        D3D11_RENDER_TARGET_VIEW_DESC y_desc{};
        y_desc.Format = DXGI_FORMAT_R16_UNORM;
        y_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        y_desc.Texture2D.MipSlice = 0;
        D3D11_RENDER_TARGET_VIEW_DESC uv_desc{};
        uv_desc.Format = DXGI_FORMAT_R16G16_UNORM;
        uv_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        uv_desc.Texture2D.MipSlice = 0;
        if (FAILED(device_->CreateRenderTargetView(slot.texture.Get(), &y_desc,
                                                   &slot.p010_y_rtv)) ||
            FAILED(device_->CreateRenderTargetView(slot.texture.Get(), &uv_desc,
                                                   &slot.p010_uv_rtv))) {
          std::lock_guard lock(pool_mutex_);
          nv12_pool_.clear();
          pool_ready_ = false;
          return false;
        }
      } else {
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC view_desc{};
        view_desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        if (FAILED(video_device_->CreateVideoProcessorOutputView(
                slot.texture.Get(), enumerator_.Get(), &view_desc,
                &slot.view))) {
          std::lock_guard lock(pool_mutex_);
          nv12_pool_.clear();
          pool_ready_ = false;
          return false;
        }
      }
      // Baseline: the pool plus the output view(s). Every extra reference means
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
    return true;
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
    if (cached_slot_ >= 0 && static_cast<std::size_t>(cached_slot_) < count &&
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
    bool dpi_changed = false;
    if (last_monitor_rect_check_.time_since_epoch().count() == 0 ||
        (now - last_monitor_rect_check_) >= std::chrono::milliseconds(250)) {
      last_monitor_rect_check_ = now;
      bool rect_ok = false;
      if (options_.strict_virtual_target) {
        const auto monitors = enumerate_monitors();
        if (const auto* source = resolve_strict_virtual_capture_source(
                monitors, *options_.strict_virtual_target);
            source != nullptr &&
            reinterpret_cast<HMONITOR>(source->handle) == target_monitor_ &&
            _wcsicmp(utf8_to_wide(source->name).c_str(),
                     target_device_name_w_.c_str()) == 0) {
          monitor_rect_ = RECT{source->left, source->top,
                               source->left + source->width,
                               source->top + source->height};
          rect_ok = true;
        }
      } else {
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
      const UINT next_dpi = query_monitor_effective_dpi(target_monitor_);
      if (next_dpi != monitor_dpi_) {
        monitor_dpi_ = next_dpi;
        cached_cursor_valid_ = false;
        fallback_cursor_uploaded_ = false;
        dpi_changed = true;
      }
    }

    POINT pos{};
    HCURSOR cur = nullptr;
    const bool on_monitor = query_effective_cursor(pos, cur);
    const bool changed =
        (on_monitor != last_cursor_on_monitor_) ||
        (on_monitor &&
         (dpi_changed || pos.x != last_cursor_pos_.x ||
          pos.y != last_cursor_pos_.y ||
          cur != last_polled_cursor_handle_));
    last_cursor_on_monitor_ = on_monitor;
    last_polled_cursor_handle_ = on_monitor ? cur : nullptr;
    last_cursor_pos_ = on_monitor
                           ? pos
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
float3 srgb_to_linear(float3 c) {
  c = saturate(c);
  float3 lo = c / 12.92;
  float3 hi = pow(max((c + 0.055) / 1.055, 1e-6), 2.4);
  return (c <= 0.04045) ? lo : hi;
}
float3 linear_to_srgb(float3 c) {
  c = saturate(c);
  float3 lo = 12.92 * c;
  float3 hi = 1.055 * pow(max(c, 0.0031308), 1.0 / 2.4) - 0.055;
  return (c <= 0.0031308) ? lo : hi;
}
float3 bt709_to_bt2020(float3 c) {
  return float3(
      0.62740390 * c.r + 0.32928304 * c.g + 0.04331307 * c.b,
      0.06909729 * c.r + 0.91954040 * c.g + 0.01136232 * c.b,
      0.01639144 * c.r + 0.08801331 * c.g + 0.89559525 * c.b);
}
float3 bt709_to_display_p3(float3 c) {
  return float3(
      0.82246197 * c.r + 0.17753803 * c.g,
      0.03319420 * c.r + 0.96680580 * c.g,
      0.01708263 * c.r + 0.07239744 * c.g + 0.91051993 * c.b);
}
Texture2D spriteTex : register(t0);
SamplerState samp : register(s0);
float4 main_ps(VSOut i) : SV_Target {
  float4 c = spriteTex.Sample(samp, i.uv);
  int mode = (int)(color_params.x + 0.5);
  if (mode > 0 && c.a > 0.0001) {
    float3 lin = srgb_to_linear(saturate(c.rgb / c.a));
    float3 out_rgb = lin;
    if (mode == 1) {
      out_rgb = max(bt709_to_bt2020(lin), 0.0) * color_params.y;
    } else if (mode == 2) {
      out_rgb = max(bt709_to_display_p3(lin), 0.0);
    } else if (mode == 3) {
      out_rgb = lin;
    } else if (mode == 4) {
      out_rgb = linear_to_srgb(max(bt709_to_display_p3(lin), 0.0));
    }
    return float4(out_rgb * c.a, c.a);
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
    samp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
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
    if (cursor == cached_cursor_handle_ && cached_cursor_dpi_ == monitor_dpi_ &&
        cached_cursor_valid_) {
      return true;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!cached_cursor_valid_ && fallback_cursor_uploaded_ &&
        cached_cursor_dpi_ == monitor_dpi_ &&
        (now - last_cursor_retry_) < std::chrono::milliseconds(250)) {
      return true;
    }

    constexpr int kSize = static_cast<int>(kCursorPatchSize);
    cursor_premul_buf_.assign(static_cast<std::size_t>(kSize) * kSize, 0U);
    ScaledCursorMetrics scaled_metrics{};

    ICONINFO ii{};
    const bool ii_ok = (GetIconInfo(cursor, &ii) != FALSE);
    if (ii_ok) {
      int icon_w = GetSystemMetrics(SM_CXCURSOR);
      int icon_h = GetSystemMetrics(SM_CYCURSOR);
      BITMAP bm{};
      if (ii.hbmColor != nullptr &&
          GetObjectW(ii.hbmColor, sizeof(bm), &bm) > 0 && bm.bmWidth > 0 &&
          bm.bmHeight != 0) {
        icon_w = bm.bmWidth;
        icon_h = std::abs(bm.bmHeight);
      } else if (ii.hbmMask != nullptr &&
                 GetObjectW(ii.hbmMask, sizeof(bm), &bm) > 0 &&
                 bm.bmWidth > 0 && bm.bmHeight != 0) {
        icon_w = bm.bmWidth;
        icon_h = std::max(1, static_cast<int>(std::abs(bm.bmHeight)) / 2);
      }
      if (ii.hbmMask != nullptr) DeleteObject(ii.hbmMask);
      if (ii.hbmColor != nullptr) DeleteObject(ii.hbmColor);
      scaled_metrics = compute_scaled_cursor_metrics(
          icon_w, icon_h, static_cast<int>(ii.xHotspot),
          static_cast<int>(ii.yHotspot), static_cast<int>(query_system_dpi()),
          static_cast<int>(monitor_dpi_), kSize);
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
          // Pass explicit target dimensions scaled to target_monitor_'s DPI so
          // Windows selects the matching multi-resolution cursor frame instead
          // of drawing at the primary monitor's system DPI.
          const BOOL d_black = DrawIconEx(
              black_dc, 0, 0, cursor, scaled_metrics.draw_width,
              scaled_metrics.draw_height, 0, nullptr, DI_NORMAL);
          const BOOL d_white = DrawIconEx(
              white_dc, 0, 0, cursor, scaled_metrics.draw_width,
              scaled_metrics.draw_height, 0, nullptr, DI_NORMAL);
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
                // cursor stroke with soft alpha so it stays visible on light &
                // dark.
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
      if (!fallback_cursor_uploaded_ || cached_cursor_dpi_ != monitor_dpi_) {
        build_fallback_arrow_premul(
            cursor_premul_buf_, kSize,
            static_cast<float>(monitor_dpi_) / 96.0F);
        device_context_->UpdateSubresource(cursor_sprite_.Get(), 0, nullptr,
                                           cursor_premul_buf_.data(),
                                           kSize * 4U, 0);
        fallback_cursor_uploaded_ = true;
        cached_cursor_dpi_ = monitor_dpi_;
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
    cached_cursor_dpi_ = monitor_dpi_;
    cached_cursor_hotspot_ =
        POINT{static_cast<LONG>(scaled_metrics.hotspot_x),
              static_cast<LONG>(scaled_metrics.hotspot_y)};
    cached_cursor_valid_ = true;
    fallback_cursor_uploaded_ = false;
    return true;
  }

  void draw_cursor_on_vp_input() {
    if (wgc_active_.load(std::memory_order_acquire) &&
        wgc_.cursor_capture_enabled) {
      return;
    }
    if (cursor_backup_ == nullptr || vp_input_ == nullptr ||
        vp_input_rtv_ == nullptr || output_width_ == 0 ||
        output_height_ == 0 || !ensure_cursor_pipeline()) {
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
    const int mon_w = std::max(
        1, static_cast<int>(monitor_rect_.right - monitor_rect_.left));
    const int mon_h = std::max(
        1, static_cast<int>(monitor_rect_.bottom - monitor_rect_.top));
    const float scale_x =
        static_cast<float>(output_width_) / static_cast<float>(mon_w);
    const float scale_y =
        static_cast<float>(output_height_) / static_cast<float>(mon_h);
    const float raw_cx =
        static_cast<float>(cur_pos.x - monitor_rect_.left -
                           static_cast<int>(cached_cursor_hotspot_.x)) *
        scale_x;
    const float raw_cy =
        static_cast<float>(cur_pos.y - monitor_rect_.top -
                           static_cast<int>(cached_cursor_hotspot_.y)) *
        scale_y;
    const float draw_patch_w =
        std::max(1.0F, static_cast<float>(kCursorPatchSize) * scale_x);
    const float draw_patch_h =
        std::max(1.0F, static_cast<float>(kCursorPatchSize) * scale_y);
    const int tex_w = static_cast<int>(output_width_);
    const int tex_h = static_cast<int>(output_height_);
    const int patch_x = std::max(0, static_cast<int>(std::floor(raw_cx)));
    const int patch_y = std::max(0, static_cast<int>(std::floor(raw_cy)));
    const int patch_right = std::min(
        {tex_w, patch_x + static_cast<int>(kCursorPatchSize),
         static_cast<int>(std::ceil(raw_cx + draw_patch_w))});
    const int patch_bottom = std::min(
        {tex_h, patch_y + static_cast<int>(kCursorPatchSize),
         static_cast<int>(std::ceil(raw_cy + draw_patch_h))});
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
      params[0] = (static_cast<float>(patch_x) - raw_cx) / draw_patch_w;
      params[1] = (static_cast<float>(patch_y) - raw_cy) / draw_patch_h;
      params[2] = static_cast<float>(patch_w) / draw_patch_w;
      params[3] = static_cast<float>(patch_h) / draw_patch_h;
      // In NV12 mode vp_input_ is sRGB B8G8R8A8_UNORM; in P010 mode vp_input_
      // is linear R16G16B16A16_FLOAT (where 1.0 = 10,000 nits for HDR10 PQ or
      // 1.0 = SDR white for SDR 10-bit) before p010_y_ps/p010_uv_ps applies
      // the final PQ/sRGB OETF. Convert the sRGB cursor into the target gamut.
      const bool target_p3 =
          (effective_color_space_.load(std::memory_order_acquire) ==
           EffectiveColorSpace::DisplayP3);
      if (active_p010_) {
        const bool is_hdr10 =
            (effective_dynamic_range_.load(std::memory_order_acquire) ==
             deskmate::protocol::DynamicRangeMode::Hdr10Pq);
        if (is_hdr10) {
          params[4] = 1.0F;
          params[5] = std::clamp(sdr_white_nits_, 80.0F, 1000.0F) / 10000.0F;
        } else {
          params[4] = target_p3 ? 2.0F : 3.0F;
          params[5] = 1.0F;
        }
      } else {
        params[4] = target_p3 ? 4.0F : 0.0F;
        params[5] = 1.0F;
      }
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
    if (cursor_backup_ == nullptr || !pending_capture_state_.has_valid_vp_input ||
        vp_input_ == nullptr || gpu_processor_failed_) {
      return false;
    }
    restore_prev_cursor_patch();
    draw_cursor_on_vp_input();
    received_frames_.fetch_add(1, std::memory_order_relaxed);
    return encode_copied_frame(last_vp_src_desc_, true, now_us);
  }

  bool ensure_preprocess_pipeline() {
    if (preprocess_shader_failed_) {
      return false;
    }
    if (preprocess_vs_ != nullptr && preprocess_ps_ != nullptr &&
        preprocess_raster_ != nullptr && preprocess_cb_ != nullptr) {
      return true;
    }
    static constexpr char kPreprocessHlsl[] = R"(
cbuffer PreprocessParams : register(b0) {
  uint rot_mode;
  uint transfer_mode;
  uint use_lanczos;
  uint apply_tonemap;
  float sdr_scale;
  float src_width;
  float src_height;
  float dst_width;
  float dst_height;
  float upright_width;
  float upright_height;
  uint target_p3;
};
struct VSOut { float4 pos : SV_Position; };
VSOut main_vs(uint id : SV_VertexID) {
  float2 p = float2((id & 1u) ? 1.0 : 0.0, (id & 2u) ? 1.0 : 0.0);
  VSOut o;
  o.pos = float4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
  return o;
}
Texture2D srcTex : register(t0);

int2 map_upright_to_src(int2 p) {
  int uw = max(1, int(upright_width));
  int uh = max(1, int(upright_height));
  int sw = max(1, int(src_width));
  int sh = max(1, int(src_height));
  p = clamp(p, int2(0, 0), int2(uw - 1, uh - 1));
  int2 sp;
  if (rot_mode == 1u) {
    sp = int2(p.y, sh - 1 - p.x);
  } else if (rot_mode == 2u) {
    sp = int2(sw - 1 - p.x, sh - 1 - p.y);
  } else if (rot_mode == 3u) {
    sp = int2(sw - 1 - p.y, p.x);
  } else {
    sp = p;
  }
  return clamp(sp, int2(0, 0), int2(sw - 1, sh - 1));
}

float3 srgb_to_linear(float3 c) {
  c = saturate(c);
  float3 lo = c / 12.92;
  float3 hi = pow(max((c + 0.055) / 1.055, 1e-6), 2.4);
  return (c <= 0.04045) ? lo : hi;
}

float3 linear_to_srgb(float3 c) {
  c = saturate(c);
  float3 lo = 12.92 * c;
  float3 hi = 1.055 * pow(max(c, 0.0031308), 1.0 / 2.4) - 0.055;
  return (c <= 0.0031308) ? lo : hi;
}

float3 pq_to_linear_norm(float3 v) {
  v = saturate(v);
  float3 p = pow(max(v, 1e-6), 1.0 / 78.84375);
  float3 num = max(p - 0.8359375, 0.0);
  float3 den = max(18.8515625 - 18.6875 * p, 1e-6);
  float3 res = pow(max(num / den, 1e-7), 1.0 / 0.1593017578125);
  return (num > 0.0) ? res : float3(0.0, 0.0, 0.0);
}

float3 bt2020_to_bt709(float3 c) {
  return float3(
      1.6604910 * c.r - 0.5876411 * c.g - 0.0728499 * c.b,
     -0.1245505 * c.r + 1.1328999 * c.g - 0.0083494 * c.b,
     -0.0181508 * c.r - 0.1005789 * c.g + 1.1187297 * c.b);
}

float3 bt2020_to_display_p3(float3 c) {
  return float3(
      1.34357825 * c.r - 0.28217967 * c.g - 0.06139858 * c.b,
     -0.06529745 * c.r + 1.07578792 * c.g - 0.01049046 * c.b,
      0.00282179 * c.r - 0.01959849 * c.g + 1.01677671 * c.b);
}

float3 bt709_to_display_p3(float3 c) {
  return float3(
      0.82246197 * c.r + 0.17753803 * c.g,
      0.03319420 * c.r + 0.96680580 * c.g,
      0.01708263 * c.r + 0.07239744 * c.g + 0.91051993 * c.b);
}

float3 sample_linear_rgb(int2 upright_px) {
  float3 c = srcTex.Load(int3(map_upright_to_src(upright_px), 0)).rgb;
  if (transfer_mode == 1u) {
    float3 lin = c * sdr_scale;
    return max((target_p3 == 1u) ? bt709_to_display_p3(lin) : lin, 0.0);
  }
  if (transfer_mode == 2u) {
    float3 lin2020 = pq_to_linear_norm(c) * sdr_scale;
    float3 mapped = (target_p3 == 1u) ? bt2020_to_display_p3(lin2020)
                                      : bt2020_to_bt709(lin2020);
    return max(mapped, 0.0);
  }
  if (transfer_mode == 3u) {
    float3 lin2020 = pow(max(saturate(c), 1e-6), 2.2);
    lin2020 = (c > 0.0) ? lin2020 : float3(0.0, 0.0, 0.0);
    float3 mapped = (target_p3 == 1u) ? bt2020_to_display_p3(lin2020)
                                      : bt2020_to_bt709(lin2020);
    return max(mapped, 0.0);
  }
  float3 srgb_lin = srgb_to_linear(c);
  return (target_p3 == 1u) ? max(bt709_to_display_p3(srgb_lin), 0.0) : srgb_lin;
}

float lanczos2(float x) {
  x = abs(x);
  if (x < 1e-4) return 1.0;
  if (x >= 2.0) return 0.0;
  float px = 3.14159265 * x;
  return (sin(px) / px) * (sin(px * 0.5) / (px * 0.5));
}

float3 tonemap_hdr(float3 rgb) {
  rgb = max(rgb, 0.0);
  if (apply_tonemap == 0u) {
    return saturate(rgb);
  }
  float peak = max(rgb.r, max(rgb.g, rgb.b));
  if (peak <= 1e-6) {
    return float3(0.0, 0.0, 0.0);
  }
  const float kKnee = 0.85;
  const float kHeadroom = 0.15;
  if (peak <= kKnee) {
    return rgb;
  }
  float t = peak - kKnee;
  float mapped_peak = kKnee + kHeadroom * (t / (t + kHeadroom));
  return saturate(rgb * (mapped_peak / peak));
}

float4 main_ps(VSOut i) : SV_Target {
  if (use_lanczos == 0u && transfer_mode == 0u && target_p3 == 0u) {
    int2 px = int2(floor(i.pos.xy));
    return float4(saturate(srcTex.Load(int3(map_upright_to_src(px), 0)).rgb), 1.0);
  }
  float3 lin;
  if (use_lanczos == 0u) {
    int2 px = int2(floor(i.pos.xy));
    lin = sample_linear_rgb(px);
  } else {
    float2 scale_ratio = float2(upright_width / dst_width, upright_height / dst_height);
    float2 src_pos = i.pos.xy * scale_ratio - 0.5;
    int2 base_px = int2(floor(src_pos));
    float2 frac_px = src_pos - float2(base_px);
    float2 k = clamp(1.0 / scale_ratio, 0.4, 1.0);
    float3 acc = float3(0.0, 0.0, 0.0);
    float wsum = 0.0;
    [unroll]
    for (int dy = -2; dy <= 2; ++dy) {
      float wy = lanczos2((float(dy) - frac_px.y) * k.y);
      [unroll]
      for (int dx = -2; dx <= 2; ++dx) {
        float wx = lanczos2((float(dx) - frac_px.x) * k.x);
        float w = wx * wy;
        acc += sample_linear_rgb(base_px + int2(dx, dy)) * w;
        wsum += w;
      }
    }
    lin = (wsum > 1e-6) ? (acc / wsum) : sample_linear_rgb(base_px);
  }
  return float4(linear_to_srgb(tonemap_hdr(lin)), 1.0);
}
)";
    ComPtr<ID3DBlob> vs_blob;
    ComPtr<ID3DBlob> ps_blob;
    if (FAILED(D3DCompile(kPreprocessHlsl, sizeof(kPreprocessHlsl) - 1, nullptr,
                          nullptr, nullptr, "main_vs", "vs_4_0", 0, 0,
                          &vs_blob, nullptr)) ||
        FAILED(D3DCompile(kPreprocessHlsl, sizeof(kPreprocessHlsl) - 1, nullptr,
                          nullptr, nullptr, "main_ps", "ps_4_0", 0, 0,
                          &ps_blob, nullptr))) {
      preprocess_shader_failed_ = true;
      return false;
    }
    if (FAILED(device_->CreateVertexShader(vs_blob->GetBufferPointer(),
                                           vs_blob->GetBufferSize(), nullptr,
                                           &preprocess_vs_)) ||
        FAILED(device_->CreatePixelShader(ps_blob->GetBufferPointer(),
                                          ps_blob->GetBufferSize(), nullptr,
                                          &preprocess_ps_))) {
      preprocess_shader_failed_ = true;
      return false;
    }
    D3D11_RASTERIZER_DESC rast{};
    rast.FillMode = D3D11_FILL_SOLID;
    rast.CullMode = D3D11_CULL_NONE;
    if (FAILED(device_->CreateRasterizerState(&rast, &preprocess_raster_))) {
      preprocess_shader_failed_ = true;
      return false;
    }
    D3D11_BUFFER_DESC cb_desc{};
    cb_desc.ByteWidth = 48;
    cb_desc.Usage = D3D11_USAGE_DYNAMIC;
    cb_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device_->CreateBuffer(&cb_desc, nullptr, &preprocess_cb_))) {
      preprocess_shader_failed_ = true;
      return false;
    }
    return true;
  }

  bool blit_preprocessed_to_vp_input(ID3D11Texture2D* source,
                                     const D3D11_TEXTURE2D_DESC& src_desc,
                                     const D3D11_TEXTURE2D_DESC& upright_desc,
                                     CaptureTransferMode transfer_mode,
                                     bool apply_tonemap) {
    if (vp_input_rtv_ == nullptr || !ensure_preprocess_pipeline()) {
      return false;
    }
    ComPtr<ID3D11ShaderResourceView> src_srv;
    if (!resolve_preprocess_src_srv(source, src_desc, src_srv)) {
      return false;
    }

    UINT rot_mode = 0U;
    if (output_rotation_ == DXGI_MODE_ROTATION_ROTATE90) {
      rot_mode = 1U;
    } else if (output_rotation_ == DXGI_MODE_ROTATION_ROTATE180) {
      rot_mode = 2U;
    } else if (output_rotation_ == DXGI_MODE_ROTATION_ROTATE270) {
      rot_mode = 3U;
    }
    const bool use_lanczos = (upright_desc.Width != output_width_ ||
                              upright_desc.Height != output_height_);
    const float safe_nits = std::clamp(sdr_white_nits_, 80.0F, 1000.0F);
    float sdr_scale = 1.0F;
    if (transfer_mode == CaptureTransferMode::ScRgbLinear) {
      sdr_scale = 80.0F / safe_nits;
    } else if (transfer_mode == CaptureTransferMode::Pq2020) {
      sdr_scale = 10000.0F / safe_nits;
    }

    struct PreprocessCbData {
      UINT rot_mode;
      UINT transfer_mode;
      UINT use_lanczos;
      UINT apply_tonemap;
      float sdr_scale;
      float src_width;
      float src_height;
      float dst_width;
      float dst_height;
      float upright_width;
      float upright_height;
      UINT target_p3;
    };
    const bool target_display_p3 =
        (effective_color_space_.load(std::memory_order_acquire) ==
         EffectiveColorSpace::DisplayP3);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(device_context_->Map(preprocess_cb_.Get(), 0,
                                       D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
      auto* cb = static_cast<PreprocessCbData*>(mapped.pData);
      cb->rot_mode = rot_mode;
      cb->transfer_mode = static_cast<UINT>(transfer_mode);
      cb->use_lanczos = use_lanczos ? 1U : 0U;
      cb->apply_tonemap = apply_tonemap ? 1U : 0U;
      cb->sdr_scale = sdr_scale;
      cb->src_width = static_cast<float>(src_desc.Width);
      cb->src_height = static_cast<float>(src_desc.Height);
      cb->dst_width = static_cast<float>(output_width_);
      cb->dst_height = static_cast<float>(output_height_);
      cb->upright_width = static_cast<float>(upright_desc.Width);
      cb->upright_height = static_cast<float>(upright_desc.Height);
      cb->target_p3 = target_display_p3 ? 1U : 0U;
      device_context_->Unmap(preprocess_cb_.Get(), 0);
    }

    ID3D11RenderTargetView* rtv = vp_input_rtv_.Get();
    ID3D11ShaderResourceView* srv = src_srv.Get();
    ID3D11Buffer* cb = preprocess_cb_.Get();
    D3D11_VIEWPORT vp{
        0.0F,
        0.0F,
        static_cast<FLOAT>(output_width_),
        static_cast<FLOAT>(output_height_),
        0.0F,
        1.0F,
    };
    const float blend_factor[4]{0.0F, 0.0F, 0.0F, 0.0F};
    device_context_->IASetInputLayout(nullptr);
    device_context_->IASetPrimitiveTopology(
        D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    device_context_->VSSetShader(preprocess_vs_.Get(), nullptr, 0);
    device_context_->RSSetViewports(1, &vp);
    device_context_->RSSetState(preprocess_raster_.Get());
    device_context_->PSSetShader(preprocess_ps_.Get(), nullptr, 0);
    device_context_->PSSetConstantBuffers(0, 1, &cb);
    device_context_->PSSetShaderResources(0, 1, &srv);
    device_context_->OMSetRenderTargets(1, &rtv, nullptr);
    device_context_->OMSetBlendState(nullptr, blend_factor, 0xFFFFFFFFU);
    device_context_->Draw(4, 0);

    ID3D11RenderTargetView* null_rtv = nullptr;
    ID3D11ShaderResourceView* null_srv = nullptr;
    device_context_->OMSetRenderTargets(1, &null_rtv, nullptr);
    device_context_->PSSetShaderResources(0, 1, &null_srv);
    return true;
  }

  bool resolve_preprocess_src_srv(
      ID3D11Texture2D* source, const D3D11_TEXTURE2D_DESC& src_desc,
      ComPtr<ID3D11ShaderResourceView>& src_srv) {
    src_srv.Reset();
    if (FAILED(device_->CreateShaderResourceView(source, nullptr, &src_srv)) ||
        src_srv == nullptr) {
      bool need_alloc =
          (preprocess_src_tex_ == nullptr || preprocess_src_srv_ == nullptr);
      if (!need_alloc) {
        D3D11_TEXTURE2D_DESC cached_desc{};
        preprocess_src_tex_->GetDesc(&cached_desc);
        need_alloc = (cached_desc.Width != src_desc.Width ||
                      cached_desc.Height != src_desc.Height ||
                      cached_desc.Format != src_desc.Format);
      }
      if (need_alloc) {
        preprocess_src_tex_.Reset();
        preprocess_src_srv_.Reset();
        D3D11_TEXTURE2D_DESC copy_desc = src_desc;
        copy_desc.Usage = D3D11_USAGE_DEFAULT;
        copy_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        copy_desc.CPUAccessFlags = 0;
        copy_desc.MiscFlags = 0;
        if (FAILED(device_->CreateTexture2D(&copy_desc, nullptr,
                                            &preprocess_src_tex_)) ||
            FAILED(device_->CreateShaderResourceView(
                preprocess_src_tex_.Get(), nullptr, &preprocess_src_srv_))) {
          preprocess_src_tex_.Reset();
          preprocess_src_srv_.Reset();
          return false;
        }
      }
      device_context_->CopyResource(preprocess_src_tex_.Get(), source);
      src_srv = preprocess_src_srv_;
    }
    return true;
  }

  bool ensure_p010_pipeline() {
    if (p010_shader_failed_) {
      return false;
    }
    if (!ensure_preprocess_pipeline()) {
      p010_shader_failed_ = true;
      return false;
    }
    if (p010_preprocess_ps_ != nullptr && p010_y_ps_ != nullptr &&
        p010_uv_ps_ != nullptr && p010_cb_ != nullptr) {
      return true;
    }
    static constexpr char kP010Hlsl[] = R"(
cbuffer P010Params : register(b0) {
  uint rot_mode;
  uint transfer_mode;
  uint use_lanczos;
  uint hdr10_pq;
  float sdr_white_nits;
  float src_width;
  float src_height;
  float dst_width;
  float dst_height;
  float upright_width;
  float upright_height;
  uint target_p3;
};
struct VSOut { float4 pos : SV_Position; };
Texture2D srcTex : register(t0);

int2 map_upright_to_src(int2 p) {
  int uw = max(1, int(upright_width));
  int uh = max(1, int(upright_height));
  int sw = max(1, int(src_width));
  int sh = max(1, int(src_height));
  p = clamp(p, int2(0, 0), int2(uw - 1, uh - 1));
  int2 sp;
  if (rot_mode == 1u) {
    sp = int2(p.y, sh - 1 - p.x);
  } else if (rot_mode == 2u) {
    sp = int2(sw - 1 - p.x, sh - 1 - p.y);
  } else if (rot_mode == 3u) {
    sp = int2(sw - 1 - p.y, p.x);
  } else {
    sp = p;
  }
  return clamp(sp, int2(0, 0), int2(sw - 1, sh - 1));
}

float3 srgb_to_linear(float3 c) {
  c = saturate(c);
  float3 lo = c / 12.92;
  float3 hi = pow(max((c + 0.055) / 1.055, 1e-6), 2.4);
  return (c <= 0.04045) ? lo : hi;
}

float3 linear_to_srgb(float3 c) {
  c = saturate(c);
  float3 lo = 12.92 * c;
  float3 hi = 1.055 * pow(max(c, 0.0031308), 1.0 / 2.4) - 0.055;
  return (c <= 0.0031308) ? lo : hi;
}

float3 pq_to_linear_norm(float3 v) {
  v = saturate(v);
  float3 p = pow(max(v, 1e-6), 1.0 / 78.84375);
  float3 num = max(p - 0.8359375, 0.0);
  float3 den = max(18.8515625 - 18.6875 * p, 1e-6);
  float3 res = pow(max(num / den, 1e-7), 1.0 / 0.1593017578125);
  return (num > 0.0) ? res : float3(0.0, 0.0, 0.0);
}

float3 linear_norm_to_pq(float3 y) {
  y = saturate(y);
  float3 ym = pow(max(y, 1e-12), 0.1593017578125);
  float3 num = 0.8359375 + 18.8515625 * ym;
  float3 den = 1.0 + 18.6875 * ym;
  float3 res = pow(max(num / den, 0.0), 78.84375);
  return (y > 0.0) ? res : float3(0.0, 0.0, 0.0);
}

float3 bt709_to_bt2020(float3 c) {
  return float3(
      0.62740390 * c.r + 0.32928304 * c.g + 0.04331307 * c.b,
      0.06909729 * c.r + 0.91954040 * c.g + 0.01136232 * c.b,
      0.01639144 * c.r + 0.08801331 * c.g + 0.89559525 * c.b);
}

float3 bt2020_to_bt709(float3 c) {
  return float3(
      1.6604910 * c.r - 0.5876411 * c.g - 0.0728499 * c.b,
     -0.1245505 * c.r + 1.1328999 * c.g - 0.0083494 * c.b,
     -0.0181508 * c.r - 0.1005789 * c.g + 1.1187297 * c.b);
}

float3 bt2020_to_display_p3(float3 c) {
  return float3(
      1.34357825 * c.r - 0.28217967 * c.g - 0.06139858 * c.b,
     -0.06529745 * c.r + 1.07578792 * c.g - 0.01049046 * c.b,
      0.00282179 * c.r - 0.01959849 * c.g + 1.01677671 * c.b);
}

float3 bt709_to_display_p3(float3 c) {
  return float3(
      0.82246197 * c.r + 0.17753803 * c.g,
      0.03319420 * c.r + 0.96680580 * c.g,
      0.01708263 * c.r + 0.07239744 * c.g + 0.91051993 * c.b);
}

float lanczos2(float x) {
  x = abs(x);
  if (x < 1e-4) return 1.0;
  if (x >= 2.0) return 0.0;
  float px = 3.14159265 * x;
  return (sin(px) / px) * (sin(px * 0.5) / (px * 0.5));
}

float3 sample_linear_target(int2 upright_px) {
  float3 c = srcTex.Load(int3(map_upright_to_src(upright_px), 0)).rgb;
  if (hdr10_pq != 0u) {
    if (transfer_mode == 1u) {
      float3 lin709_norm = max(c, 0.0) * (80.0 / 10000.0);
      return saturate(bt709_to_bt2020(lin709_norm));
    }
    if (transfer_mode == 2u) {
      return saturate(pq_to_linear_norm(c));
    }
    if (transfer_mode == 3u) {
      float3 lin2020 = pow(max(saturate(c), 1e-6), 2.2) * (sdr_white_nits / 10000.0);
      return (c > 0.0) ? saturate(lin2020) : float3(0.0, 0.0, 0.0);
    }
    float3 lin709 = srgb_to_linear(c) * (sdr_white_nits / 10000.0);
    return saturate(bt709_to_bt2020(lin709));
  }
  float safe_nits = max(sdr_white_nits, 80.0);
  if (transfer_mode == 1u) {
    float3 lin = max(c, 0.0) * (80.0 / safe_nits);
    return saturate((target_p3 != 0u) ? bt709_to_display_p3(lin) : lin);
  }
  if (transfer_mode == 2u) {
    float3 lin2020 = pq_to_linear_norm(c) * (10000.0 / safe_nits);
    float3 mapped = (target_p3 != 0u) ? bt2020_to_display_p3(lin2020) : bt2020_to_bt709(lin2020);
    return saturate(mapped);
  }
  if (transfer_mode == 3u) {
    float3 lin2020 = pow(max(saturate(c), 1e-6), 2.2);
    lin2020 = (c > 0.0) ? lin2020 : float3(0.0, 0.0, 0.0);
    float3 mapped = (target_p3 != 0u) ? bt2020_to_display_p3(lin2020) : bt2020_to_bt709(lin2020);
    return saturate(mapped);
  }
  float3 srgb_lin = srgb_to_linear(c);
  return saturate((target_p3 != 0u) ? bt709_to_display_p3(srgb_lin) : srgb_lin);
}

float4 p010_preprocess_ps(VSOut i) : SV_Target {
  float3 lin;
  if (use_lanczos == 0u) {
    int2 px = int2(floor(i.pos.xy));
    lin = sample_linear_target(px);
  } else {
    float2 scale_ratio = float2(upright_width / dst_width, upright_height / dst_height);
    float2 src_pos = i.pos.xy * scale_ratio - 0.5;
    int2 base_px = int2(floor(src_pos));
    float2 frac_px = src_pos - float2(base_px);
    float2 k = clamp(1.0 / scale_ratio, 0.4, 1.0);
    float3 acc = float3(0.0, 0.0, 0.0);
    float wsum = 0.0;
    [unroll]
    for (int dy = -2; dy <= 2; ++dy) {
      float wy = lanczos2((float(dy) - frac_px.y) * k.y);
      [unroll]
      for (int dx = -2; dx <= 2; ++dx) {
        float wx = lanczos2((float(dx) - frac_px.x) * k.x);
        float w = wx * wy;
        acc += sample_linear_target(base_px + int2(dx, dy)) * w;
        wsum += w;
      }
    }
    lin = (wsum > 1e-6) ? (acc / wsum) : sample_linear_target(base_px);
  }
  return float4(max(lin, 0.0), 1.0);
}

float pack_p010_unorm(float code10) {
  uint q = uint(clamp(floor(code10 + 0.5), 0.0, 1023.0));
  return float(q * 64u) / 65535.0;
}

float3 encode_oetf(float3 lin) {
  return (hdr10_pq != 0u) ? linear_norm_to_pq(lin) : linear_to_srgb(lin);
}

float p010_y_ps(VSOut i) : SV_Target {
  int2 px = int2(floor(i.pos.xy));
  float3 rgb = encode_oetf(srcTex.Load(int3(px, 0)).rgb);
  float y = (hdr10_pq != 0u)
                ? (0.2627 * rgb.r + 0.6780 * rgb.g + 0.0593 * rgb.b)
                : (0.2126 * rgb.r + 0.7152 * rgb.g + 0.0722 * rgb.b);
  float y10 = 64.0 + 876.0 * saturate(y);
  return pack_p010_unorm(y10);
}

float2 p010_uv_ps(VSOut i) : SV_Target {
  int2 uv_px = int2(floor(i.pos.xy));
  int2 base = uv_px * 2;
  int max_x = max(0, int(dst_width) - 1);
  int max_y = max(0, int(dst_height) - 1);
  float3 c00 = srcTex.Load(int3(clamp(base + int2(0, 0), int2(0, 0), int2(max_x, max_y)), 0)).rgb;
  float3 c10 = srcTex.Load(int3(clamp(base + int2(1, 0), int2(0, 0), int2(max_x, max_y)), 0)).rgb;
  float3 c01 = srcTex.Load(int3(clamp(base + int2(0, 1), int2(0, 0), int2(max_x, max_y)), 0)).rgb;
  float3 c11 = srcTex.Load(int3(clamp(base + int2(1, 1), int2(0, 0), int2(max_x, max_y)), 0)).rgb;
  float3 rgb = encode_oetf(0.25 * (c00 + c10 + c01 + c11));
  float kr = (hdr10_pq != 0u) ? 0.2627 : 0.2126;
  float kg = (hdr10_pq != 0u) ? 0.6780 : 0.7152;
  float kb = (hdr10_pq != 0u) ? 0.0593 : 0.0722;
  float y = kr * rgb.r + kg * rgb.g + kb * rgb.b;
  float cb = (rgb.b - y) / (2.0 * (1.0 - kb));
  float cr = (rgb.r - y) / (2.0 * (1.0 - kr));
  float u10 = 512.0 + 896.0 * clamp(cb, -0.5, 0.5);
  float v10 = 512.0 + 896.0 * clamp(cr, -0.5, 0.5);
  return float2(pack_p010_unorm(u10), pack_p010_unorm(v10));
}
)";
    ComPtr<ID3DBlob> pre_blob;
    ComPtr<ID3DBlob> y_blob;
    ComPtr<ID3DBlob> uv_blob;
    if (FAILED(D3DCompile(kP010Hlsl, sizeof(kP010Hlsl) - 1, nullptr, nullptr,
                          nullptr, "p010_preprocess_ps", "ps_4_0", 0, 0,
                          &pre_blob, nullptr)) ||
        FAILED(D3DCompile(kP010Hlsl, sizeof(kP010Hlsl) - 1, nullptr, nullptr,
                          nullptr, "p010_y_ps", "ps_4_0", 0, 0, &y_blob,
                          nullptr)) ||
        FAILED(D3DCompile(kP010Hlsl, sizeof(kP010Hlsl) - 1, nullptr, nullptr,
                          nullptr, "p010_uv_ps", "ps_4_0", 0, 0, &uv_blob,
                          nullptr))) {
      p010_shader_failed_ = true;
      return false;
    }
    if (FAILED(device_->CreatePixelShader(pre_blob->GetBufferPointer(),
                                          pre_blob->GetBufferSize(), nullptr,
                                          &p010_preprocess_ps_)) ||
        FAILED(device_->CreatePixelShader(y_blob->GetBufferPointer(),
                                          y_blob->GetBufferSize(), nullptr,
                                          &p010_y_ps_)) ||
        FAILED(device_->CreatePixelShader(uv_blob->GetBufferPointer(),
                                          uv_blob->GetBufferSize(), nullptr,
                                          &p010_uv_ps_))) {
      p010_shader_failed_ = true;
      return false;
    }
    D3D11_BUFFER_DESC cb_desc{};
    cb_desc.ByteWidth = 48;
    cb_desc.Usage = D3D11_USAGE_DYNAMIC;
    cb_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(device_->CreateBuffer(&cb_desc, nullptr, &p010_cb_))) {
      p010_shader_failed_ = true;
      return false;
    }
    return true;
  }

  bool blit_p010_preprocess(ID3D11Texture2D* source,
                            const D3D11_TEXTURE2D_DESC& src_desc,
                            const D3D11_TEXTURE2D_DESC& upright_desc,
                            CaptureTransferMode transfer_mode) {
    if (vp_input_rtv_ == nullptr || !ensure_p010_pipeline()) {
      return false;
    }
    ComPtr<ID3D11ShaderResourceView> src_srv;
    if (!resolve_preprocess_src_srv(source, src_desc, src_srv)) {
      return false;
    }
    UINT rot_mode = 0U;
    if (output_rotation_ == DXGI_MODE_ROTATION_ROTATE90) {
      rot_mode = 1U;
    } else if (output_rotation_ == DXGI_MODE_ROTATION_ROTATE180) {
      rot_mode = 2U;
    } else if (output_rotation_ == DXGI_MODE_ROTATION_ROTATE270) {
      rot_mode = 3U;
    }
    const bool use_lanczos = (upright_desc.Width != output_width_ ||
                              upright_desc.Height != output_height_);
    const bool is_hdr10 =
        (effective_dynamic_range_.load(std::memory_order_acquire) ==
         deskmate::protocol::DynamicRangeMode::Hdr10Pq);
    const bool target_p3 =
        (effective_color_space_.load(std::memory_order_acquire) ==
         EffectiveColorSpace::DisplayP3);
    struct P010CbData {
      UINT rot_mode;
      UINT transfer_mode;
      UINT use_lanczos;
      UINT hdr10_pq;
      float sdr_white_nits;
      float src_width;
      float src_height;
      float dst_width;
      float dst_height;
      float upright_width;
      float upright_height;
      UINT target_p3;
    };
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(device_context_->Map(p010_cb_.Get(), 0,
                                       D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
      auto* cb = static_cast<P010CbData*>(mapped.pData);
      cb->rot_mode = rot_mode;
      cb->transfer_mode = static_cast<UINT>(transfer_mode);
      cb->use_lanczos = use_lanczos ? 1U : 0U;
      cb->hdr10_pq = is_hdr10 ? 1U : 0U;
      cb->sdr_white_nits = std::clamp(sdr_white_nits_, 80.0F, 1000.0F);
      cb->src_width = static_cast<float>(src_desc.Width);
      cb->src_height = static_cast<float>(src_desc.Height);
      cb->dst_width = static_cast<float>(output_width_);
      cb->dst_height = static_cast<float>(output_height_);
      cb->upright_width = static_cast<float>(upright_desc.Width);
      cb->upright_height = static_cast<float>(upright_desc.Height);
      cb->target_p3 = target_p3 ? 1U : 0U;
      device_context_->Unmap(p010_cb_.Get(), 0);
    }
    ID3D11RenderTargetView* rtv = vp_input_rtv_.Get();
    ID3D11ShaderResourceView* srv = src_srv.Get();
    ID3D11Buffer* cb = p010_cb_.Get();
    D3D11_VIEWPORT vp{0.0F,
                      0.0F,
                      static_cast<FLOAT>(output_width_),
                      static_cast<FLOAT>(output_height_),
                      0.0F,
                      1.0F};
    const float blend_factor[4]{0.0F, 0.0F, 0.0F, 0.0F};
    device_context_->IASetInputLayout(nullptr);
    device_context_->IASetPrimitiveTopology(
        D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    device_context_->VSSetShader(preprocess_vs_.Get(), nullptr, 0);
    device_context_->RSSetViewports(1, &vp);
    device_context_->RSSetState(preprocess_raster_.Get());
    device_context_->PSSetShader(p010_preprocess_ps_.Get(), nullptr, 0);
    device_context_->PSSetConstantBuffers(0, 1, &cb);
    device_context_->PSSetShaderResources(0, 1, &srv);
    device_context_->OMSetRenderTargets(1, &rtv, nullptr);
    device_context_->OMSetBlendState(nullptr, blend_factor, 0xFFFFFFFFU);
    device_context_->Draw(4, 0);
    ID3D11RenderTargetView* null_rtv = nullptr;
    ID3D11ShaderResourceView* null_srv = nullptr;
    device_context_->OMSetRenderTargets(1, &null_rtv, nullptr);
    device_context_->PSSetShaderResources(0, 1, &null_srv);
    return true;
  }

  bool render_p010_planes(ID3D11RenderTargetView* y_rtv,
                          ID3D11RenderTargetView* uv_rtv) {
    if (y_rtv == nullptr || uv_rtv == nullptr || vp_input_srv_ == nullptr ||
        !ensure_p010_pipeline()) {
      return false;
    }
    ID3D11ShaderResourceView* srv = vp_input_srv_.Get();
    ID3D11Buffer* cb = p010_cb_.Get();
    const float blend_factor[4]{0.0F, 0.0F, 0.0F, 0.0F};
    device_context_->IASetInputLayout(nullptr);
    device_context_->IASetPrimitiveTopology(
        D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    device_context_->VSSetShader(preprocess_vs_.Get(), nullptr, 0);
    device_context_->RSSetState(preprocess_raster_.Get());
    device_context_->PSSetConstantBuffers(0, 1, &cb);
    device_context_->PSSetShaderResources(0, 1, &srv);
    device_context_->OMSetBlendState(nullptr, blend_factor, 0xFFFFFFFFU);

    D3D11_VIEWPORT y_vp{0.0F,
                        0.0F,
                        static_cast<FLOAT>(output_width_),
                        static_cast<FLOAT>(output_height_),
                        0.0F,
                        1.0F};
    device_context_->RSSetViewports(1, &y_vp);
    device_context_->PSSetShader(p010_y_ps_.Get(), nullptr, 0);
    device_context_->OMSetRenderTargets(1, &y_rtv, nullptr);
    device_context_->Draw(4, 0);

    D3D11_VIEWPORT uv_vp{0.0F,
                         0.0F,
                         static_cast<FLOAT>(output_width_ / 2U),
                         static_cast<FLOAT>(output_height_ / 2U),
                         0.0F,
                         1.0F};
    device_context_->RSSetViewports(1, &uv_vp);
    device_context_->PSSetShader(p010_uv_ps_.Get(), nullptr, 0);
    device_context_->OMSetRenderTargets(1, &uv_rtv, nullptr);
    device_context_->Draw(4, 0);

    ID3D11RenderTargetView* null_rtv = nullptr;
    ID3D11ShaderResourceView* null_srv = nullptr;
    device_context_->OMSetRenderTargets(1, &null_rtv, nullptr);
    device_context_->PSSetShaderResources(0, 1, &null_srv);
    return true;
  }

  bool copy_source_for_readback(ID3D11Texture2D* source,
                                D3D11_TEXTURE2D_DESC& desc_out,
                                bool& used_gpu_vp) {
    source->GetDesc(&desc_out);
    const LONG mon_w = monitor_rect_.right - monitor_rect_.left;
    const LONG mon_h = monitor_rect_.bottom - monitor_rect_.top;
    const bool mon_portrait = (mon_w > 0 && mon_h > 0 && mon_h > mon_w);
    const bool src_portrait = (desc_out.Height > desc_out.Width);
    const bool need_90_270_rot =
        (output_rotation_ == DXGI_MODE_ROTATION_ROTATE90 ||
         output_rotation_ == DXGI_MODE_ROTATION_ROTATE270) &&
        (mon_w <= 0 || mon_h <= 0 || mon_portrait != src_portrait);
    const bool is_rotated =
        need_90_270_rot || (output_rotation_ == DXGI_MODE_ROTATION_ROTATE180);
    D3D11_TEXTURE2D_DESC upright_desc = desc_out;
    if (need_90_270_rot) {
      std::swap(upright_desc.Width, upright_desc.Height);
    }
    const CaptureTransferMode transfer_mode = classify_capture_transfer_mode(
        static_cast<std::uint32_t>(desc_out.Format),
        static_cast<std::uint32_t>(output_color_space_));
    const bool apply_tonemap = should_apply_hdr_tonemap(
        transfer_mode, static_cast<std::uint32_t>(output_color_space_),
        advanced_color_enabled_, sdr_white_nits_);
    {
      const std::string tag =
          format_color_tag(transfer_mode, sdr_white_nits_, apply_tonemap);
      std::lock_guard lock(name_mutex_);
      capture_color_tag_ = tag;
    }

    if (!gpu_processor_failed_ && ensure_processor(upright_desc)) {
      bool copied = false;
      if (active_p010_) {
        copied =
            blit_p010_preprocess(source, desc_out, upright_desc, transfer_mode);
      } else {
        const bool target_display_p3 =
            (effective_color_space_.load(std::memory_order_acquire) ==
             EffectiveColorSpace::DisplayP3);
        const bool fast_copy =
            !is_rotated && !target_display_p3 &&
            transfer_mode == CaptureTransferMode::SdrSrgb &&
            desc_out.Format == DXGI_FORMAT_B8G8R8A8_UNORM &&
            upright_desc.Width == output_width_ &&
            upright_desc.Height == output_height_;
        if (fast_copy) {
          device_context_->CopyResource(vp_input_.Get(), source);
          copied = true;
        } else {
          copied = blit_preprocessed_to_vp_input(
              source, desc_out, upright_desc, transfer_mode, apply_tonemap);
        }
      }
      if (copied) {
        desc_out = upright_desc;
        last_vp_src_desc_ = upright_desc;
        pending_capture_state_.on_vp_frame_copied();
        has_prev_cursor_patch_ = false;
        draw_cursor_on_vp_input();
        used_gpu_vp = true;
        return true;
      }
    }

    used_gpu_vp = false;
    if (bgra_staging_ == nullptr || bgra_w_ != desc_out.Width ||
        bgra_h_ != desc_out.Height || bgra_format_ != desc_out.Format) {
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
      bgra_format_ = desc_out.Format;
    }
    device_context_->CopyResource(bgra_staging_.Get(), source);
    last_cpu_src_desc_ = desc_out;
    pending_capture_state_.on_cpu_frame_copied();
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
    const std::size_t row_bytes = active_p010_ ? (width * 2U) : width;
    out.resize(row_bytes * height * 3U / 2U);
    for (std::size_t row = 0; row < height; ++row) {
      std::memcpy(
          out.data() + row * row_bytes,
          static_cast<const BYTE*>(mapped.pData) + row * mapped.RowPitch,
          row_bytes);
    }
    const std::size_t chroma_offset = row_bytes * height;
    const BYTE* chroma_source =
        static_cast<const BYTE*>(mapped.pData) + height * mapped.RowPitch;
    for (std::size_t row = 0; row < height / 2; ++row) {
      std::memcpy(out.data() + chroma_offset + row * row_bytes,
                  chroma_source + row * mapped.RowPitch, row_bytes);
    }
    device_context_->Unmap(readback_.Get(), 0);
    return true;
  }

  bool verify_nv12_nonzero(const std::vector<std::uint8_t>& out,
                           DXGI_FORMAT src_format) {
    (void)src_format;
    if (vp_verified_) {
      vp_zero_frames_ = 0;
      return true;
    }
    const std::size_t row_bytes =
        active_p010_ ? (static_cast<std::size_t>(output_width_) * 2U)
                     : static_cast<std::size_t>(output_width_);
    const std::size_t y_bytes = row_bytes * output_height_;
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
    const bool direct_gpu =
        capture_gpu_enabled_.load(std::memory_order_acquire);
    const bool gpu_ready =
        active_p010_
            ? (vp_input_srv_ != nullptr && p010_y_ps_ != nullptr &&
               p010_uv_ps_ != nullptr)
            : (processor_ != nullptr && vp_input_view_ != nullptr);
    if (used_gpu_vp && !gpu_processor_failed_ && gpu_ready) {
      const int slot_index = acquire_nv12_slot();
      ComPtr<ID3D11Texture2D> transient_texture;
      ComPtr<ID3D11VideoProcessorOutputView> transient_view;
      ComPtr<ID3D11RenderTargetView> transient_y_rtv;
      ComPtr<ID3D11RenderTargetView> transient_uv_rtv;
      ID3D11Texture2D* nv12 = nullptr;
      ID3D11VideoProcessorOutputView* output_view = nullptr;
      ID3D11RenderTargetView* y_rtv = nullptr;
      ID3D11RenderTargetView* uv_rtv = nullptr;
      bool pool_ready = false;
      {
        std::lock_guard lock(pool_mutex_);
        pool_ready = pool_ready_;
      }
      if (slot_index >= 0) {
        std::lock_guard lock(pool_mutex_);
        auto& slot = nv12_pool_[static_cast<std::size_t>(slot_index)];
        transient_texture = slot.texture;
        transient_view = slot.view;
        transient_y_rtv = slot.p010_y_rtv;
        transient_uv_rtv = slot.p010_uv_rtv;
        nv12 = transient_texture.Get();
        output_view = transient_view.Get();
        y_rtv = transient_y_rtv.Get();
        uv_rtv = transient_uv_rtv.Get();
      } else if (!pool_ready) {
        auto fail_transient_target = [&]() -> bool {
          gpu_processor_failed_ = true;
          if (active_p010_ && direct_gpu) {
            runtime_main10_fallback_.store(true, std::memory_order_release);
            fallback_8bit_.store(true, std::memory_order_release);
            if (on_failure_) {
              on_failure_("main10_hw_p010_rtv_failed");
            }
          }
          return false;
        };
        D3D11_TEXTURE2D_DESC target{};
        target.Width = options_.width;
        target.Height = options_.height;
        target.MipLevels = 1;
        target.ArraySize = 1;
        target.Format = active_p010_ ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
        target.SampleDesc.Count = 1;
        target.Usage = D3D11_USAGE_DEFAULT;
        target.BindFlags =
            D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device_->CreateTexture2D(&target, nullptr,
                                            &transient_texture))) {
          target.BindFlags = D3D11_BIND_RENDER_TARGET;
          if (FAILED(device_->CreateTexture2D(&target, nullptr,
                                              &transient_texture))) {
            return fail_transient_target();
          }
        }
        if (active_p010_) {
          D3D11_RENDER_TARGET_VIEW_DESC y_desc{};
          y_desc.Format = DXGI_FORMAT_R16_UNORM;
          y_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
          D3D11_RENDER_TARGET_VIEW_DESC uv_desc{};
          uv_desc.Format = DXGI_FORMAT_R16G16_UNORM;
          uv_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
          if (FAILED(device_->CreateRenderTargetView(
                  transient_texture.Get(), &y_desc, &transient_y_rtv)) ||
              FAILED(device_->CreateRenderTargetView(
                  transient_texture.Get(), &uv_desc, &transient_uv_rtv))) {
            return fail_transient_target();
          }
          y_rtv = transient_y_rtv.Get();
          uv_rtv = transient_uv_rtv.Get();
        } else {
          D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC view_desc{};
          view_desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
          if (FAILED(video_device_->CreateVideoProcessorOutputView(
                  transient_texture.Get(), enumerator_.Get(), &view_desc,
                  &transient_view))) {
            return fail_transient_target();
          }
          output_view = transient_view.Get();
        }
        nv12 = transient_texture.Get();
      } else {
        dropped_frames_.fetch_add(1, std::memory_order_relaxed);
        return false;
      }
      bool gpu_rendered = false;
      if (active_p010_) {
        gpu_rendered = render_p010_planes(y_rtv, uv_rtv);
      } else {
        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable = TRUE;
        stream.pInputSurface = vp_input_view_.Get();
        gpu_rendered = SUCCEEDED(video_context_->VideoProcessorBlt(
            processor_.Get(), output_view, 0, 1, &stream));
      }
      if (gpu_rendered) {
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
            return submit_nv12(last_nv12_, timestamp_us);
          }
        }
        if (direct_gpu) {
          if (slot_index >= 0) {
            last_rendered_slot_ = slot_index;
            latest_nv12_dirty_ = true;
          } else if (latest_nv12_ != nullptr) {
            device_context_->CopyResource(latest_nv12_.Get(), nv12);
            has_latest_nv12_ = true;
            latest_nv12_dirty_ = false;
          }
          device_context_->Flush();
          {
            std::lock_guard lock(pool_mutex_);
            transient_gpu_texture_ =
                slot_index >= 0 ? nullptr : transient_texture;
          }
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
          return submit_nv12(last_nv12_, timestamp_us);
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
    const CaptureTransferMode transfer_mode = classify_capture_transfer_mode(
        static_cast<std::uint32_t>(desc.Format),
        static_cast<std::uint32_t>(output_color_space_));
    const bool apply_tonemap = should_apply_hdr_tonemap(
        transfer_mode, static_cast<std::uint32_t>(output_color_space_),
        advanced_color_enabled_, sdr_white_nits_);
    const bool target_display_p3 =
        (effective_color_space_.load(std::memory_order_acquire) ==
         EffectiveColorSpace::DisplayP3);
    if (active_p010_) {
      const bool is_hdr10 =
          (effective_dynamic_range_.load(std::memory_order_acquire) ==
           deskmate::protocol::DynamicRangeMode::Hdr10Pq);
      if (is_hdr10 && desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        convert_scrgb_fp16_to_p010_bt2020_pq(
            static_cast<const std::uint8_t*>(mapped.pData),
            static_cast<int>(mapped.RowPitch), static_cast<int>(desc.Width),
            static_cast<int>(desc.Height), options_.width, options_.height,
            last_nv12_);
      } else if (is_hdr10 && desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM &&
                 transfer_mode == CaptureTransferMode::Pq2020) {
        convert_r10g10b10a2_pq_to_p010_bt2020_pq(
            static_cast<const std::uint8_t*>(mapped.pData),
            static_cast<int>(mapped.RowPitch), static_cast<int>(desc.Width),
            static_cast<int>(desc.Height), options_.width, options_.height,
            last_nv12_);
      } else if (desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM) {
        convert_r10g10b10a2_to_p010_sdr10(
            static_cast<const std::uint8_t*>(mapped.pData),
            static_cast<int>(mapped.RowPitch), static_cast<int>(desc.Width),
            static_cast<int>(desc.Height), options_.width, options_.height,
            transfer_mode, sdr_white_nits_, apply_tonemap, target_display_p3,
            last_nv12_);
      } else if (!is_hdr10 && desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        convert_scrgb_fp16_to_p010_sdr10(
            static_cast<const std::uint8_t*>(mapped.pData),
            static_cast<int>(mapped.RowPitch), static_cast<int>(desc.Width),
            static_cast<int>(desc.Height), options_.width, options_.height,
            sdr_white_nits_, apply_tonemap, target_display_p3, last_nv12_);
      } else {
        convert_bgra_to_p010_bt709_limited(
            static_cast<const std::uint8_t*>(mapped.pData),
            static_cast<int>(mapped.RowPitch), static_cast<int>(desc.Width),
            static_cast<int>(desc.Height), options_.width, options_.height,
            last_nv12_);
      }
    } else if (desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
      convert_scrgb_fp16_to_nv12_bt709_limited(
          static_cast<const std::uint8_t*>(mapped.pData),
          static_cast<int>(mapped.RowPitch), static_cast<int>(desc.Width),
          static_cast<int>(desc.Height), options_.width, options_.height,
          sdr_white_nits_, apply_tonemap, last_nv12_, target_display_p3);
    } else if (desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM) {
      convert_r10g10b10a2_to_nv12_bt709_limited(
          static_cast<const std::uint8_t*>(mapped.pData),
          static_cast<int>(mapped.RowPitch), static_cast<int>(desc.Width),
          static_cast<int>(desc.Height), options_.width, options_.height,
          transfer_mode, sdr_white_nits_, apply_tonemap, last_nv12_,
          target_display_p3);
    } else {
      convert_bgra_to_nv12_bt709_limited(
          static_cast<const std::uint8_t*>(mapped.pData),
          static_cast<int>(mapped.RowPitch), static_cast<int>(desc.Width),
          static_cast<int>(desc.Height), options_.width, options_.height,
          last_nv12_);
    }
    device_context_->Unmap(bgra_staging_.Get(), 0);
    return submit_nv12(last_nv12_, timestamp_us);
  }

  bool pump_async_events(std::uint64_t timestamp_us) {
    if (!is_async_mft_.load(std::memory_order_acquire) ||
        event_gen_ == nullptr) {
      return false;
    }
    if (event_state_ == nullptr) {
      auto state = std::make_shared<MftEventState>(
          event_gen_.Get(), encoder_.Get(), dxgi_manager_.Get());
      if (state->wake_event == nullptr) {
        return false;
      }
      { std::lock_guard lock(event_state_mutex_); event_state_ = std::move(state); }
    }
    if (event_callback_ == nullptr) {
      event_callback_.Attach(new MftEventCallback(event_state_));
    }
    const auto begin_result = event_state_->lifecycle.begin([&]() {
      return SUCCEEDED(event_gen_->BeginGetEvent(event_callback_.Get(), nullptr));
    });
    if (begin_result == MftEventLifecycle::BeginResult::Closed ||
        begin_result == MftEventLifecycle::BeginResult::BeginFailed) {
      return false;
    }
    bool processed = false;
    int need = event_state_->need_input_events.exchange(
        0, std::memory_order_acq_rel);
    if (need > 0) {
      need_input_count_.fetch_add(need, std::memory_order_acq_rel);
      processed = true;
    }
    int outputs = event_state_->have_output_events.exchange(
        0, std::memory_order_acq_rel);
    while (outputs-- > 0 && running_.load(std::memory_order_acquire)) {
      // Drain first, retire second: the input texture is only guaranteed to
      // be free once ProcessOutput has handed the encoded sample back.
      if (drain_output(timestamp_us)) {
        release_inflight_slot();
      }
      processed = true;
    }
    const int errors =
        event_state_->error_events.exchange(0, std::memory_order_acq_rel);
    if (errors > 0) {
      const HRESULT ev_hr = static_cast<HRESULT>(
          event_state_->last_error_hr.load(std::memory_order_acquire));
      last_encode_error_ = "async MFT MEError: " + hex_hr(ev_hr);
      consecutive_process_input_errors_ += errors;
      if (encoded_frames_.load(std::memory_order_relaxed) == 0 &&
          consecutive_process_input_errors_ >= 5) {
        (void)fallback_to_sync_encoder();
      }
      processed = true;
    }
    return processed;
  }

  void retire_async_event_bridge() {
    encoder_ready_.store(false, std::memory_order_release);
    // A callback or BeginGetEvent is still running. Transfer ownership and
    // let the reaper finish the same shutdown sequence after the drain.
    auto retired = std::make_shared<RetiredMftResources>();
    {
      std::lock_guard lock(event_state_mutex_);
      retired->event_state = std::move(event_state_);
    }
    retired->event_callback = std::move(event_callback_);
    retired->encoder = std::move(encoder_);
    retired->encoder_activate = std::move(encoder_activate_);
    retired->event_gen = std::move(event_gen_);
    retired->dxgi_manager = std::move(dxgi_manager_);
    {
      std::lock_guard lock(codec_api_mutex_);
      retired->codec_api = std::move(codec_api_);
      dynamic_bitrate_policy_.reset_applied();
    }
    dxgi_reset_token_ = 0;
    {
      std::lock_guard lock(pool_mutex_);
      submitted_slots_.clear();
      unretired_outputs_ = 0;
      cached_slot_ = -1;
      pool_starved_since_ = {};
      pool_ready_ = false;
    }
    is_async_mft_.store(false, std::memory_order_release);
    d3d11_encoder_aware_.store(false, std::memory_order_release);
    capture_gpu_enabled_.store(false, std::memory_order_release);
    need_input_count_.store(0, std::memory_order_release);
    encode_pts_index_ = 0;
    submitted_timestamps_us_.clear();
    submitted_start_us_.clear();
    awaiting_forced_idr_ = false;
    forced_idr_submitted_at_ = {};
    auto lifecycle = std::shared_ptr<MftEventLifecycle>(
        retired->event_state, &retired->event_state->lifecycle);
    reaper_->retire(std::move(lifecycle), [retired] {
      shutdown_encoder_resources(
          retired->encoder, retired->event_callback,
          retired->encoder_activate, retired->event_gen,
          [&] { retired->codec_api.Reset(); },
          [&] { retired->event_state.reset(); });
    });
    const auto stats = reaper_->stats();
    if (stats.pending_count > 1 || stats.abandoned_count > 0) {
      push_diag_log("[capture] MftReaper queue depth: pending=" +
                    std::to_string(stats.pending_count) +
                    " abandoned=" + std::to_string(stats.abandoned_count) +
                    " reaped=" + std::to_string(stats.reaped_count));
    }
  }

  static std::int64_t steady_now_ms() {
    return static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
  }

  void push_diag_log(std::string line) {
    if (line.empty()) {
      return;
    }
    std::lock_guard lock(diag_log_mutex_);
    if (pending_diag_logs_.size() >= 16U) {
      pending_diag_logs_.pop_front();
    }
    pending_diag_logs_.push_back(std::move(line));
  }

  void record_duplication_failure(HRESULT hr, bool throttled_log) {
    const std::uint32_t hr_u = static_cast<std::uint32_t>(hr);
    const std::string reason = format_duplication_failure_reason(hr_u);
    std::string out_n, ad_n;
    std::uint64_t count = 0;
    {
      std::lock_guard lock(name_mutex_);
      last_dup_hr_ = hr_u;
      last_dup_error_ = hex_hr(hr) + " (" + reason + ")";
      if (hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE) {
        count = ++dup_fail_not_available_;
      } else if (hr == E_ACCESSDENIED) {
        count = ++dup_fail_access_denied_;
      } else if (hr == DXGI_ERROR_ACCESS_LOST) {
        count = ++dup_fail_access_lost_;
      } else if (hr == DXGI_ERROR_UNSUPPORTED) {
        count = ++dup_fail_unsupported_;
      } else {
        count = ++dup_fail_other_;
      }
      out_n = matched_output_name_;
      ad_n = matched_adapter_name_;
    }
    if (hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE) {
      dupl_not_available_.store(true, std::memory_order_release);
    }
    if (throttled_log) {
      const std::int64_t now_ms = steady_now_ms();
      if (last_reopen_log_ms_ == 0 || (now_ms - last_reopen_log_ms_) >= 10000) {
        last_reopen_log_ms_ = now_ms;
        std::string msg = "DXGI 桌面复制重开失败 (hr=" + hex_hr(hr) +
                          " reason=" + reason + " count=" +
                          std::to_string(count) + " output=" + out_n +
                          " adapter=\"" + ad_n + "\")";
        if (hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE) {
          msg += std::string("：") + kDxgiNotAvailableHint;
        }
        push_diag_log(std::move(msg));
      }
    }
  }

  void reset_encoder_runtime_state() {
    submitted_frames_ = 0;
    first_submit_time_ = {};
    consecutive_process_input_errors_ = 0;
    encode_pts_index_ = 0;
    submitted_timestamps_us_.clear();
    submitted_start_us_.clear();
    reset_slot_bookkeeping();
    {
      std::lock_guard lock(pool_mutex_);
      transient_gpu_texture_.Reset();
    }
    force_keyframe_.store(true, std::memory_order_release);
    stall_watchdog_.reset_timer(
        steady_now_ms(), encoded_frames_.load(std::memory_order_relaxed));
  }

  // P5: Bounded 3-tier recovery for mid-stream async MFT stalls (2s without
  // output while input is pending or in-flight). Never loops indefinitely.
  bool check_async_mft_stall(bool has_pending_or_inflight) {
    if (!is_async_mft_.load(std::memory_order_acquire) ||
        !running_.load(std::memory_order_acquire)) {
      return false;
    }
    const std::int64_t now_ms = steady_now_ms();
    const std::uint64_t encoded =
        encoded_frames_.load(std::memory_order_relaxed);
    AsyncMftStallAction action =
        stall_watchdog_.evaluate(now_ms, has_pending_or_inflight, encoded);
    while (action != AsyncMftStallAction::None) {
      const std::string stalled_name = status_summary();
      if (action == AsyncMftStallAction::ForceKeyframeAndRecreate) {
        push_diag_log("异步编码器停摆超过 2s (encoded=" +
                      std::to_string(encoded) + "，MFT=" + stalled_name +
                      ")，第 1 步：强制关键帧并重建当前 MFT");
        force_keyframe_.store(true, std::memory_order_release);
        std::string err;
        if (create_encoder(err, false, false)) {
          reset_encoder_runtime_state();
          push_diag_log("异步编码器第 1 步重建成功：" + status_summary());
          return true;
        }
        push_diag_log("异步编码器第 1 步重建失败: " + err);
        if (active_p010_) {
          runtime_main10_fallback_.store(true, std::memory_order_release);
          fallback_8bit_.store(true, std::memory_order_release);
          running_.store(false, std::memory_order_release);
          if (on_failure_) {
            on_failure_("main10_hw_encoder_stalled: " + stalled_name);
          }
          return false;
        }
        stall_watchdog_.recovery_stage = 2;
        action = AsyncMftStallAction::FallbackToSyncMft;
        continue;
      }
      if (action == AsyncMftStallAction::FallbackToSyncMft) {
        push_diag_log("异步编码器停摆 (encoded=" + std::to_string(encoded) +
                      "，MFT=" + stalled_name + ")，第 2 步：回退同步 MFT");
        if (active_p010_) {
          runtime_main10_fallback_.store(true, std::memory_order_release);
          fallback_8bit_.store(true, std::memory_order_release);
          running_.store(false, std::memory_order_release);
          if (on_failure_) {
            on_failure_("main10_hw_encoder_stalled: " + stalled_name);
          }
          return false;
        }
        std::string err;
        if (create_encoder(err, true, false)) {
          sync_fallback_attempted_ = true;
          reset_encoder_runtime_state();
          push_diag_log("异步编码器第 2 步同步 MFT 回退成功：" +
                        status_summary());
          return true;
        }
        push_diag_log("异步编码器第 2 步同步 MFT 回退失败: " + err);
        stall_watchdog_.recovery_stage = 3;
        action = AsyncMftStallAction::FallbackToSoftwareEncoder;
        continue;
      }
      if (action == AsyncMftStallAction::FallbackToSoftwareEncoder) {
        push_diag_log("异步编码器停摆 (encoded=" + std::to_string(encoded) +
                      "，MFT=" + stalled_name + ")，第 3 步：切换软件编码器");
        std::string err;
        if (create_encoder(err, true, true)) {
          sync_fallback_attempted_ = true;
          reset_encoder_runtime_state();
          push_diag_log("异步编码器第 3 步软件编码器切换成功：" +
                        status_summary());
          return true;
        }
        push_diag_log("异步编码器第 3 步软件编码器切换失败: " + err);
        stall_watchdog_.recovery_stage = 4;
        action = AsyncMftStallAction::FailEncoderStalled;
        continue;
      }
      if (action == AsyncMftStallAction::FailEncoderStalled) {
        last_encode_error_ = std::string(kEncoderStalled) +
                             " (encoded=" + std::to_string(encoded) +
                             ", mft=" + stalled_name + ")";
        push_diag_log("编码器 3 级恢复均失败，上报 " +
                      std::string(kEncoderStalled) + " 以允许客户端重连");
        running_.store(false, std::memory_order_release);
        signal_work();
        if (on_failure_) {
          on_failure_(std::string(kEncoderStalled));
        }
        return false;
      }
      break;
    }
    return false;
  }

  bool fallback_to_sync_encoder() {
    if (!is_async_mft_.load(std::memory_order_acquire)) {
      return false;
    }
    if (sync_fallback_attempted_) {
      return check_async_mft_stall(true);
    }
    sync_fallback_attempted_ = true;
    const std::string stalled_name = status_summary();
    if (active_p010_) {
      runtime_main10_fallback_.store(true, std::memory_order_release);
      fallback_8bit_.store(true, std::memory_order_release);
      if (on_failure_) {
        on_failure_("main10_hw_encoder_stalled: " + stalled_name);
      }
      return false;
    }
    std::string fb_error;
    if (!create_encoder(fb_error, true, false)) {
      push_diag_log("异步编码器启动阶段同步回退失败 (" + stalled_name +
                    "): " + fb_error);
      stall_watchdog_.recovery_stage = 2;
      return check_async_mft_stall(true);
    }
    stall_watchdog_.recovery_stage = std::max(stall_watchdog_.recovery_stage, 2);
    reset_encoder_runtime_state();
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
        !gpu_processor_failed_) {
      ComPtr<ID3D11Texture2D> transient;
      {
        std::lock_guard lock(pool_mutex_);
        transient = transient_gpu_texture_;
      }
      if (transient != nullptr) {
        return submit_gpu_nv12(transient.Get(), now_us);
      }
    }
    if (last_nv12_.empty() && !options_.strict_virtual_target) {
      capture_gdi_fallback();
    }
    if (!last_nv12_.empty()) {
      return submit_nv12(last_nv12_, now_us);
    }
    return false;
  }

  bool submit_gpu_nv12(ID3D11Texture2D* nv12, std::uint64_t timestamp_us,
                       int pool_slot = -1) {
    if (nv12 == nullptr || !encoder_ready_.load(std::memory_order_acquire)) {
      return false;
    }
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), nv12, 0,
                                         FALSE, &buffer)) ||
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

  bool submit_nv12(const std::vector<std::uint8_t>& nv12,
                   std::uint64_t timestamp_us) {
    if (nv12.empty() || !encoder_ready_.load(std::memory_order_acquire) ||
        nv12.size() > (std::numeric_limits<DWORD>::max)()) {
      return false;
    }
    const DWORD byte_len = static_cast<DWORD>(nv12.size());
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(byte_len, &buffer)) || buffer == nullptr) {
      return false;
    }
    BYTE* dst = nullptr;
    DWORD max_len = 0;
    if (FAILED(buffer->Lock(&dst, &max_len, nullptr))) {
      return false;
    }
    if (dst == nullptr || max_len < byte_len) {
      (void)buffer->Unlock();
      return false;
    }
    std::memcpy(dst, nv12.data(), nv12.size());
    if (FAILED(buffer->Unlock())) {
      return false;
    }
    if (FAILED(buffer->SetCurrentLength(byte_len))) {
      return false;
    }

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample)) || sample == nullptr) {
      return false;
    }
    if (FAILED(sample->AddBuffer(buffer.Get())) ||
        FAILED(sample->SetSampleTime(static_cast<LONGLONG>(timestamp_us) * 10)) ||
        FAILED(sample->SetSampleDuration(
            10'000'000LL /
            std::max<int>(1, encoder_fps_.load(std::memory_order_acquire))))) {
      return false;
    }
    return queue_frame(std::move(sample), timestamp_us, false);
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

    if (is_async_mft_.load(std::memory_order_acquire)) {
      pump_async_events(timestamp_us);
      if (need_input_count_.load(std::memory_order_acquire) <= 0) {
        if (force_keyframe_.load(std::memory_order_acquire) &&
            now - last_idr_retry_ >= std::chrono::milliseconds(120)) {
          last_idr_retry_ = now;
          std::lock_guard lock(codec_api_mutex_);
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
        } else {
          (void)check_async_mft_stall(true);
        }
        return false;
      }
    }

    bool recreate_for_bitrate = false;
    {
      const std::int64_t now_ms = steady_now_ms();
      std::lock_guard lock(codec_api_mutex_);
      const std::uint32_t incoming_kbps =
          pending_dynamic_bitrate_kbps_.exchange(0U, std::memory_order_acq_rel);
      if (incoming_kbps > 0U) {
        const std::uint32_t user_max_kbps = resolve_user_max_bitrate_kbps(
            options_.quality_preset, options_.max_bitrate_mbps,
            options_.usb_high_speed_cap);
        const std::uint32_t constrained_kbps = compute_constrained_bitrate_kbps(
            BitrateConstraintInput{
                user_max_kbps,
                incoming_kbps,
                0U,
                kMinDynamicBitrateKbps,
                kMaxDynamicBitrateKbps,
            });
        dynamic_bitrate_policy_.request(constrained_kbps);
      }
      const auto bitrate_action = dynamic_bitrate_policy_.evaluate(now_ms);
      if (bitrate_action == DynamicBitrateAction::RecreateEncoder) {
        recreate_for_bitrate = true;
      } else if (bitrate_action == DynamicBitrateAction::ApplyNow &&
                 codec_api_ != nullptr) {
        const std::uint32_t target_kbps =
            dynamic_bitrate_policy_.requested_kbps;
        const UINT32 target_bps = target_kbps * 1000U;
        const bool text_sharp =
            options_.quality_preset ==
            deskmate::protocol::StreamQualityPreset::TextSharp;
        VARIANT bv{};
        VariantInit(&bv);
        bv.vt = VT_UI4;
        bv.ulVal = target_bps;
        const HRESULT mean_hr =
            codec_api_->SetValue(&kCodecApiCommonMeanBitRate, &bv);
        if (SUCCEEDED(mean_hr)) {
          VariantInit(&bv);
          bv.vt = VT_UI4;
          bv.ulVal = static_cast<ULONG>(
              static_cast<std::uint64_t>(target_bps) *
              (text_sharp ? 135ULL : 130ULL) / 100ULL);
          (void)codec_api_->SetValue(&kCodecApiCommonMaxBitRate, &bv);

          VariantInit(&bv);
          bv.vt = VT_UI4;
          bv.ulVal = static_cast<ULONG>(
              compute_vbv_buffer_bytes(target_bps, options_.usb_high_speed_cap));
          (void)codec_api_->SetValue(&kCodecApiCommonBufferSize, &bv);
          dynamic_bitrate_policy_.record_success(target_kbps);
        } else {
          const bool need_recreate =
              dynamic_bitrate_policy_.record_failure(now_ms);
          const std::uint32_t fail_count =
              dynamic_bitrate_policy_.consecutive_failures;
          push_diag_log("动态码率设置失败 (target=" +
                        std::to_string(target_kbps) + "kbps, applied=" +
                        std::to_string(dynamic_bitrate_policy_.last_applied_kbps) +
                        "kbps, hr=" + hex_hr(mean_hr) +
                        ", fails=" + std::to_string(fail_count) + ")" +
                        (need_recreate ? "，达到阈值将在关键帧边界重建编码器"
                                       : "，将退避后重试"));
          if (need_recreate) {
            force_keyframe_.store(true, std::memory_order_release);
            recreate_for_bitrate = true;
          }
        }
      }
    }
    if (recreate_for_bitrate && running_.load(std::memory_order_acquire)) {
      std::uint32_t target_kbps = 0U;
      {
        std::lock_guard lock(codec_api_mutex_);
        target_kbps = dynamic_bitrate_policy_.requested_kbps;
      }
      std::string recreate_err;
      const bool recreated =
          create_encoder(recreate_err, sync_fallback_attempted_, false);
      std::uint32_t applied_kbps = 0U;
      {
        std::lock_guard lock(codec_api_mutex_);
        applied_kbps = last_activated_bitrate_bps_ / 1000U;
        dynamic_bitrate_policy_.record_recreate_result(recreated, applied_kbps,
                                                       steady_now_ms());
      }
      if (recreated) {
        reset_encoder_runtime_state();
        push_diag_log("动态码率重建编码器成功 (target=" +
                      std::to_string(target_kbps) + "kbps, applied=" +
                      std::to_string(applied_kbps) + "kbps)");
      } else {
        push_diag_log("动态码率重建编码器失败 (target=" +
                      std::to_string(target_kbps) + "kbps): " + recreate_err);
        if (encoder_ == nullptr) {
          return false;
        }
      }
    }

    const bool want_keyframe = force_keyframe_.load(std::memory_order_acquire);
    if (want_keyframe) {
      sample->SetUINT32(MFSampleExtension_CleanPoint, 1);
      std::lock_guard lock(codec_api_mutex_);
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
    (void)sample->SetSampleTime(static_cast<LONGLONG>(encode_pts_index_) *
                                dur_100ns);
    (void)sample->SetSampleDuration(dur_100ns);

    const std::uint64_t process_input_start_us = current_time_us();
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
          if (active_p010_) {
            runtime_main10_fallback_.store(true, std::memory_order_release);
            fallback_8bit_.store(true, std::memory_order_release);
          }
          on_failure_("D3D11 零拷贝编码失败，回退失败: " + fb_error);
        }
      } else if (is_async_mft_.load(std::memory_order_acquire) &&
                 encoded_frames_.load(std::memory_order_relaxed) == 0 &&
                 consecutive_process_input_errors_ >= 5) {
        (void)fallback_to_sync_encoder();
      } else if (consecutive_process_input_errors_ == 15 && on_failure_) {
        if (active_p010_) {
          runtime_main10_fallback_.store(true, std::memory_order_release);
          fallback_8bit_.store(true, std::memory_order_release);
        }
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
    if (submitted_start_us_.size() >= 32U) {
      submitted_start_us_.pop_front();
    }
    submitted_start_us_.push_back(process_input_start_us);
    if (is_async_mft_.load(std::memory_order_acquire)) {
      commit_inflight_slot(pool_slot);
    } else if (pool_slot >= 0) {
      rollback_slot(pool_slot);
    }

    if (is_async_mft_.load(std::memory_order_acquire)) {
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
      } else {
        (void)check_async_mft_stall(true);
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
        if (is_async_mft_.load(std::memory_order_acquire)) {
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
                 (std::chrono::steady_clock::now() -
                  forced_idr_submitted_at_) >= std::chrono::milliseconds(50)) {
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
      const std::uint64_t emit_wall_us = current_time_us();
      if (!submitted_start_us_.empty()) {
        const std::uint64_t submit_start_us = submitted_start_us_.front();
        submitted_start_us_.pop_front();
        if (emit_wall_us >= submit_start_us) {
          last_encode_us_.store(
              static_cast<std::int64_t>(emit_wall_us - submit_start_us),
              std::memory_order_relaxed);
        }
      }
      if (out_timestamp_us <= last_emitted_timestamp_us_) {
        out_timestamp_us = last_emitted_timestamp_us_ + 1U;
      }
      last_emitted_timestamp_us_ = out_timestamp_us;

      const std::uint64_t new_enc_count =
          encoded_frames_.fetch_add(1, std::memory_order_relaxed) + 1U;
      stall_watchdog_.on_output(steady_now_ms(), new_enc_count);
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
            if (frame_bytes >
                max_frame_bytes_.load(std::memory_order_relaxed)) {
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
      if (is_async_mft_.load(std::memory_order_acquire)) {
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
  std::atomic<bool> idle_fps_policy_enabled_{true};
  std::atomic<int> idle_fps_{15};
  std::atomic<std::uint32_t> pending_dynamic_bitrate_kbps_{0};
  DynamicBitratePolicy dynamic_bitrate_policy_{};
  std::uint32_t last_activated_bitrate_bps_{0};
  std::atomic<std::uint64_t> encoded_frames_{0};
  std::atomic<std::uint64_t> received_frames_{0};
  std::atomic<std::uint64_t> idle_repeat_frames_{0};
  std::atomic<bool> is_idle_paced_{false};
  std::atomic<std::int64_t> last_encode_us_{-1};
  std::atomic<std::int64_t> last_activity_us_{0};
  std::atomic<std::uint64_t> dropped_frames_{0};
  std::atomic<std::uint64_t> keyframe_count_{0};
  std::atomic<std::uint64_t> pool_forced_reuse_{0};
  std::atomic<std::uint64_t> usb_cong_skips_{0};
  std::atomic<std::uint64_t> mft_cong_skips_{0};
  std::atomic<std::uint64_t> duplication_attempts_{0};
  std::atomic<std::uint64_t> dupl_lost_count_{0};
  std::atomic<std::uint64_t> acquire_timeout_count_{0};
  std::atomic<std::uint64_t> pointer_only_count_{0};
  std::atomic<std::uint64_t> cache_fail_count_{0};
  std::atomic<bool> dupl_null_{false};
  std::atomic<bool> gdi_active_{false};
  std::atomic<bool> wgc_active_{false};
  std::atomic<CaptureBackend> active_backend_{CaptureBackend::Dxgi1};
  std::atomic<std::uint32_t> last_acquire_hr_{0};
  std::atomic<bool> on_non_primary_adapter_{false};
  std::atomic<bool> dupl_not_available_{false};
  DxgiCaptureEscalationPolicy escalation_policy_{};
  wgc_abi::WgcCaptureSession wgc_{};
  std::uintptr_t wgc_target_handle_{0};
  std::string wgc_target_device_name_;
  std::chrono::steady_clock::time_point last_wgc_guard_check_{};
  std::atomic<bool> pause_encoder_for_rebind_{false};
  std::mutex rebind_mutex_;
  std::condition_variable rebind_cv_;
  bool encoder_paused_{false};
  AsyncMftStallWatchdog stall_watchdog_{};
  std::int64_t last_reopen_log_ms_{0};
  std::uint32_t last_dup_hr_{0};
  std::string last_dup_error_;
  std::string matched_adapter_name_;
  std::string matched_output_name_;
  std::string wgc_adapter_name_;
  std::string dxgi_adapters_summary_;
  AcquireFailureCounts acquire_fail_counts_{};
  std::uint64_t dup_fail_not_available_{0};
  std::uint64_t dup_fail_access_denied_{0};
  std::uint64_t dup_fail_access_lost_{0};
  std::uint64_t dup_fail_unsupported_{0};
  std::uint64_t dup_fail_other_{0};
  mutable std::mutex diag_log_mutex_;
  std::deque<std::string> pending_diag_logs_;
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
  std::atomic<bool> is_async_mft_{false};
  std::atomic<bool> d3d11_encoder_aware_{false};
  std::atomic<bool> encoder_ready_{false};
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
  std::deque<std::uint64_t> submitted_start_us_;
  std::uint64_t last_emitted_timestamp_us_{0};
  mutable std::mutex name_mutex_;
  std::string encoder_name_;
  std::string capture_color_tag_;
  std::string gop_status_;
  std::string last_encode_error_;
  HMONITOR target_monitor_{nullptr};
  std::wstring target_device_name_w_;
  std::wstring resolved_device_name_w_;
  RECT monitor_rect_hint_{};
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
  const std::shared_ptr<MftReaper> reaper_;
  std::mutex event_state_mutex_;
  std::shared_ptr<MftEventState> event_state_;
  ComPtr<IMFAsyncCallback> event_callback_;
  std::chrono::steady_clock::time_point last_duplication_retry_{};
  std::atomic<bool> reopen_now_{false};
  int access_denied_streak_{0};
  unsigned strict_reopen_attempts_{0};
  std::chrono::steady_clock::time_point last_idr_retry_{};
  bool awaiting_forced_idr_{false};
  std::chrono::steady_clock::time_point forced_idr_submitted_at_{};

  ComPtr<ID3D11Device> device_;
  ComPtr<ID3D11DeviceContext> device_context_;
  ComPtr<IMFDXGIDeviceManager> dxgi_manager_;
  UINT dxgi_reset_token_{0};
  std::uint32_t adapter_vendor_id_{0};
  std::uint64_t adapter_luid_{0};
  bool has_adapter_luid_{false};
  ComPtr<IDXGIFactory1> factory_;
  ComPtr<IDXGIOutput> output_;
  ComPtr<IDXGIOutputDuplication> duplication_;
  DXGI_COLOR_SPACE_TYPE output_color_space_{
      DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709};
  float sdr_white_nits_{80.0F};
  bool advanced_color_enabled_{false};
  std::atomic<EffectiveColorSpace> effective_color_space_{
      EffectiveColorSpace::Bt709};
  bool active_p010_{false};
  std::atomic<deskmate::protocol::PixelFormat> active_pixel_format_{
      deskmate::protocol::PixelFormat::Nv12};
  std::atomic<deskmate::protocol::DynamicRangeMode> effective_dynamic_range_{
      deskmate::protocol::DynamicRangeMode::Sdr8Bit};
  std::atomic<bool> fallback_8bit_{false};
  std::atomic<bool> runtime_main10_fallback_{false};
  std::atomic<bool> runtime_hevc_fallback_{false};
  std::atomic<bool> parsec_vdd_hdr_limited_{false};
  std::chrono::steady_clock::time_point last_color_poll_{};
  ComPtr<ID3D11VideoDevice> video_device_;
  ComPtr<ID3D11VideoContext> video_context_;
  ComPtr<ID3D11VideoProcessorEnumerator> enumerator_;
  ComPtr<ID3D11VideoProcessor> processor_;
  ComPtr<ID3D11VideoProcessorInputView> vp_input_view_;
  ComPtr<ID3D11ShaderResourceView> vp_input_srv_;
  ComPtr<ID3D11RenderTargetView> vp_input_rtv_;
  ComPtr<ID3D11Texture2D> vp_input_;
  D3D11_TEXTURE2D_DESC last_vp_src_desc_{};
  D3D11_TEXTURE2D_DESC last_cpu_src_desc_{};
  PendingCaptureFrameState pending_capture_state_{};
  static constexpr UINT kCursorPatchSize = 192;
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
  DXGI_MODE_ROTATION output_rotation_{DXGI_MODE_ROTATION_IDENTITY};
  ComPtr<ID3D11VertexShader> preprocess_vs_;
  ComPtr<ID3D11PixelShader> preprocess_ps_;
  ComPtr<ID3D11RasterizerState> preprocess_raster_;
  ComPtr<ID3D11Buffer> preprocess_cb_;
  ComPtr<ID3D11Texture2D> preprocess_src_tex_;
  ComPtr<ID3D11ShaderResourceView> preprocess_src_srv_;
  bool preprocess_shader_failed_{false};
  ComPtr<ID3D11PixelShader> p010_preprocess_ps_;
  ComPtr<ID3D11PixelShader> p010_y_ps_;
  ComPtr<ID3D11PixelShader> p010_uv_ps_;
  ComPtr<ID3D11Buffer> p010_cb_;
  bool p010_shader_failed_{false};
  UINT monitor_dpi_{96U};
  UINT cached_cursor_dpi_{0U};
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
    ComPtr<ID3D11RenderTargetView> p010_y_rtv;
    ComPtr<ID3D11RenderTargetView> p010_uv_rtv;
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
  UINT processor_src_width_{};
  UINT processor_src_height_{};
  DXGI_FORMAT processor_src_format_{DXGI_FORMAT_UNKNOWN};
  UINT output_width_{};
  UINT output_height_{};
  UINT bgra_w_{};
  UINT bgra_h_{};
  DXGI_FORMAT bgra_format_{DXGI_FORMAT_UNKNOWN};

  ComPtr<IMFTransform> encoder_;
  ComPtr<IMFActivate> encoder_activate_;
  ComPtr<IMFMediaEventGenerator> event_gen_;
  mutable std::mutex codec_api_mutex_;
  mutable std::mutex startup_timings_mutex_;
  CaptureStartupTimings startup_timings_{};
  std::uint64_t start_return_ns_{0};
  std::atomic<bool> first_capture_frame_recorded_{false};
  std::atomic<std::uint64_t> first_capture_frame_ns_{0};
  ComPtr<ICodecAPI> codec_api_;
  std::vector<std::uint8_t> cached_param_sets_;
  std::vector<std::uint8_t> last_nv12_;
};

}  // namespace

std::unique_ptr<CaptureEncoder> make_capture_encoder() {
  // Each capture owns the reaper through its destructor, even if the static
  // owner has already been destroyed during process teardown.
  return std::make_unique<DxgiCaptureEncoder>(
      capture_detail::shared_global_mft_reaper());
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

}  // namespace deskmate::windows

#endif
