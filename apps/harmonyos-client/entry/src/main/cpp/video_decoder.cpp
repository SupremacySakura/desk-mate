#include "video_decoder.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <sstream>
#include <unistd.h>

#include <multimedia/player_framework/native_avformat.h>
#if __has_include(<multimedia/player_framework/native_avcapability.h>)
#include <multimedia/player_framework/native_avcapability.h>
#endif
#include <native_window/external_window.h>
#if __has_include(<native_buffer/buffer_common.h>)
#include <native_buffer/buffer_common.h>
#endif

// OH_LOG_* expands LOG_DOMAIN / LOG_TAG; hilog/log.h defaults them to 0 / NULL.
// They must be defined before the include for the macros to pick them up.
#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x3210
#define LOG_TAG "DeskMateDecoder"

#include <hilog/log.h>

namespace deskmate::device {
namespace {

std::int32_t RetainNativeWindow(void *window)
{
#if defined(__OHOS__) && __has_include(<native_window/external_window.h>)
    if (window == nullptr) {
        return 0;
    }
    return OH_NativeWindow_NativeObjectReference(window);
#else
    (void)window;
    return 0;
#endif
}

std::int32_t ReleaseNativeWindow(void *window)
{
#if defined(__OHOS__) && __has_include(<native_window/external_window.h>)
    if (window == nullptr) {
        return 0;
    }
    return OH_NativeWindow_NativeObjectUnreference(window);
#else
    (void)window;
    return 0;
#endif
}

const char *ErrorName(OH_AVErrCode code)
{
    switch (code) {
        case AV_ERR_OK:
            return "AV_ERR_OK";
        case AV_ERR_NO_MEMORY:
            return "AV_ERR_NO_MEMORY";
        case AV_ERR_OPERATE_NOT_PERMIT:
            return "AV_ERR_OPERATE_NOT_PERMIT";
        case AV_ERR_INVALID_VAL:
            return "AV_ERR_INVALID_VAL";
        case AV_ERR_IO:
            return "AV_ERR_IO";
        case AV_ERR_TIMEOUT:
            return "AV_ERR_TIMEOUT";
        case AV_ERR_UNKNOWN:
            return "AV_ERR_UNKNOWN";
        case AV_ERR_SERVICE_DIED:
            return "AV_ERR_SERVICE_DIED";
        case AV_ERR_INVALID_STATE:
            return "AV_ERR_INVALID_STATE";
        case AV_ERR_UNSUPPORT:
            return "AV_ERR_UNSUPPORT";
        case AV_ERR_TRY_AGAIN_LATER:
            return "AV_ERR_TRY_AGAIN_LATER";
        default:
            return "AV_ERR_OTHER";
    }
}


constexpr std::uint32_t kMaxConsecutiveErrors = 3;

std::int64_t NowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

}  // namespace

VideoDecoder::VideoDecoder(int wake_fd) : wake_fd_(wake_fd) {}

VideoDecoder::~VideoDecoder()
{
    Close();
}

void VideoDecoder::SetError(std::string message)
{
    std::lock_guard lock(mutex_);
    last_error_ = std::move(message);
}

void VideoDecoder::NoteResult(const char *operation, OH_AVErrCode result)
{
    if (result == AV_ERR_OK) {
        return;
    }
    std::ostringstream message;
    message << operation << " failed: " << ErrorName(result) << " ("
            << static_cast<int>(result) << ")";
    SetError(message.str());
    OH_LOG_ERROR(LOG_APP, "%{public}s", message.str().c_str());
}

void VideoDecoder::MarkRecoveryNeeded(const char *reason)
{
    if (!needs_recovery_.exchange(true, std::memory_order_acq_rel)) {
        OH_LOG_WARN(LOG_APP, "decoder recovery requested: %{public}s",
                    reason != nullptr ? reason : "unknown");
    }
    if (wake_fd_ >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(wake_fd_, &value, sizeof(value));
        (void)written;
    }
}

void VideoDecoder::Wake()
{
    control_cv_.notify_one();
}

void VideoDecoder::Enqueue(Event event, bool count_input, bool count_output)
{
    {
        std::lock_guard lock(mutex_);
        if (count_input) {
            ++stats_.input_callbacks;
        }
        if (count_output) {
            ++stats_.output_callbacks;
        }
        if (events_.size() > 256) {
            events_.pop_front();
            ++stats_.stale_callbacks;
        }
        events_.push_back(event);
    }
    control_cv_.notify_one();
}

void VideoDecoder::OnError(OH_AVCodec *, std::int32_t error_code, void *user_data)
{
    auto *self = static_cast<VideoDecoder *>(user_data);
    if (self == nullptr) {
        return;
    }
    Event event;
    event.kind = Event::Kind::Error;
    event.code = error_code;
    self->Enqueue(event);
}

void VideoDecoder::OnStreamChanged(OH_AVCodec *, OH_AVFormat *format,
                                   void *user_data)
{
    auto *self = static_cast<VideoDecoder *>(user_data);
    if (self == nullptr || format == nullptr) {
        return;
    }
    Event event;
    event.kind = Event::Kind::StreamChanged;
    (void)OH_AVFormat_GetIntValue(format, OH_MD_KEY_VIDEO_PIC_WIDTH,
                                  &event.width);
    (void)OH_AVFormat_GetIntValue(format, OH_MD_KEY_VIDEO_PIC_HEIGHT,
                                  &event.height);
    if (event.width == 0) {
        (void)OH_AVFormat_GetIntValue(format, OH_MD_KEY_WIDTH, &event.width);
    }
    if (event.height == 0) {
        (void)OH_AVFormat_GetIntValue(format, OH_MD_KEY_HEIGHT, &event.height);
    }
    (void)OH_AVFormat_GetIntValue(format, OH_MD_KEY_PIXEL_FORMAT,
                                  &event.pixel_format);
    self->Enqueue(event);
}

void VideoDecoder::OnNeedInputBuffer(OH_AVCodec *, std::uint32_t index,
                                     OH_AVBuffer *buffer, void *user_data)
{
    auto *self = static_cast<VideoDecoder *>(user_data);
    if (self == nullptr) {
        return;
    }
    Event event;
    event.kind = Event::Kind::InputReady;
    event.index = index;
    event.buffer = buffer;
    self->Enqueue(event, /*count_input=*/true, /*count_output=*/false);
}

void VideoDecoder::OnNewOutputBuffer(OH_AVCodec *, std::uint32_t index,
                                     OH_AVBuffer *buffer, void *user_data)
{
    auto *self = static_cast<VideoDecoder *>(user_data);
    if (self == nullptr) {
        return;
    }
    Event event;
    event.kind = Event::Kind::OutputReady;
    event.index = index;
    event.ready_ns = NowNs();
    if (buffer != nullptr) {
        OH_AVCodecBufferAttr attr{};
        if (OH_AVBuffer_GetBufferAttr(buffer, &attr) == AV_ERR_OK) {
            event.pts_us = attr.pts;
        }
    }
    self->Enqueue(event, /*count_input=*/false, /*count_output=*/true);
}

const HardwareCapabilities &VideoDecoder::ProbeHardwareCapabilities()
{
    static const HardwareCapabilities cached = []() {
        HardwareCapabilities caps{};
#if __has_include(<multimedia/player_framework/native_avcapability.h>)
        OH_AVCapability *cap = OH_AVCodec_GetCapabilityByCategory(
            OH_AVCODEC_MIMETYPE_VIDEO_HEVC, false, HARDWARE);
        if (cap != nullptr) {
            const char *name = OH_AVCapability_GetName(cap);
            if (name != nullptr) {
                caps.hevc_hw_codec_name = name;
            }
            const int32_t *profiles = nullptr;
            uint32_t profile_num = 0;
            bool has_main10 = false;
            bool has_hdr10_profile = false;
            bool has_hevc_444 = false;
            if (OH_AVCapability_GetSupportedProfiles(cap, &profiles, &profile_num) == AV_ERR_OK &&
                profiles != nullptr) {
                for (uint32_t i = 0; i < profile_num; ++i) {
                    if (profiles[i] == HEVC_PROFILE_MAIN_10) {
                        has_main10 = true;
                    }
                    if (profiles[i] == HEVC_PROFILE_MAIN_10_HDR10) {
                        has_main10 = true;
                        has_hdr10_profile = true;
                    }
#ifdef HEVC_PROFILE_MAIN_444
                    if (profiles[i] == HEVC_PROFILE_MAIN_444) {
                        has_hevc_444 = true;
                    }
#endif
                }
            }
            if (!has_main10) {
                has_main10 = OH_AVCapability_AreProfileAndLevelSupported(
                    cap, HEVC_PROFILE_MAIN_10, HEVC_LEVEL_41);
            }
#ifdef HEVC_PROFILE_MAIN_444
            if (!has_hevc_444) {
                has_hevc_444 = OH_AVCapability_AreProfileAndLevelSupported(
                    cap, HEVC_PROFILE_MAIN_444, HEVC_LEVEL_41);
            }
#endif
            caps.supports_hevc_main10 = has_main10;
            caps.supports_hdr10 = has_hdr10_profile || has_main10;
            caps.supports_hevc_444 = has_hevc_444;
            OH_LOG_INFO(LOG_APP,
                        "probed HW HEVC decoder name=%{public}s main10=%{public}d hdr10=%{public}d main444=%{public}d profiles=%{public}u",
                        caps.hevc_hw_codec_name.c_str(),
                        caps.supports_hevc_main10 ? 1 : 0,
                        caps.supports_hdr10 ? 1 : 0,
                        caps.supports_hevc_444 ? 1 : 0,
                        profile_num);
        } else {
            OH_LOG_WARN(LOG_APP, "no hardware HEVC decoder capability found");
        }
#endif
        return caps;
    }();
    return cached;
}

bool VideoDecoder::CreateCodec(const DecoderConfig &config)
{
    if (config.is_10bit) {
        const auto &hw_caps = ProbeHardwareCapabilities();
        if (!hw_caps.hevc_hw_codec_name.empty()) {
            codec_ = OH_VideoDecoder_CreateByName(hw_caps.hevc_hw_codec_name.c_str());
            if (codec_ != nullptr) {
                OH_LOG_INFO(LOG_APP, "created 10-bit HW decoder by name=%{public}s",
                            hw_caps.hevc_hw_codec_name.c_str());
            }
        }
    }
    if (codec_ == nullptr) {
        codec_ = OH_VideoDecoder_CreateByMime(config.mime.c_str());
    }
    if (codec_ == nullptr) {
        SetError("OH_VideoDecoder_CreateByMime returned null for " + config.mime);
        return false;
    }

    OH_AVCodecCallback callbacks{
        &VideoDecoder::OnError,
        &VideoDecoder::OnStreamChanged,
        &VideoDecoder::OnNeedInputBuffer,
        &VideoDecoder::OnNewOutputBuffer,
    };
    OH_AVErrCode result =
        OH_VideoDecoder_RegisterCallback(codec_, callbacks, static_cast<void *>(this));
    if (result != AV_ERR_OK) {
        NoteResult("OH_VideoDecoder_RegisterCallback", result);
        (void)OH_VideoDecoder_Destroy(codec_);
        codec_ = nullptr;
        return false;
    }

    OH_AVFormat *format = OH_AVFormat_CreateVideoFormat(
        config.mime.c_str(), config.width, config.height);
    if (format == nullptr) {
        SetError("OH_AVFormat_CreateVideoFormat returned null");
        (void)OH_VideoDecoder_Destroy(codec_);
        codec_ = nullptr;
        return false;
    }
    (void)OH_AVFormat_SetIntValue(format, OH_MD_KEY_VIDEO_ENABLE_LOW_LATENCY, 1);
    (void)OH_AVFormat_SetIntValue(format, OH_MD_KEY_PIXEL_FORMAT,
                                  AV_PIXEL_FORMAT_SURFACE_FORMAT);
    // OH_MD_KEY_FRAME_RATE is typed as double in OH_AVFormat; SetIntValue is
    // ignored by the platform decoder and leaves operating rate at default.
    (void)OH_AVFormat_SetDoubleValue(format, OH_MD_KEY_FRAME_RATE,
                                     config.frame_rate);
    (void)OH_AVFormat_SetIntValue(format, OH_MD_KEY_MAX_INPUT_SIZE, 2 * 1024 * 1024);

    result = OH_VideoDecoder_Configure(codec_, format);
    OH_AVFormat_Destroy(format);
    if (result != AV_ERR_OK) {
        NoteResult("OH_VideoDecoder_Configure", result);
        (void)OH_VideoDecoder_Destroy(codec_);
        codec_ = nullptr;
        return false;
    }
    config_ = config;
    return true;
}

bool VideoDecoder::DestroyCodec()
{
    if (codec_ == nullptr) {
        return true;
    }
    const OH_AVErrCode result = OH_VideoDecoder_Destroy(codec_);
    NoteResult("OH_VideoDecoder_Destroy", result);
    codec_ = nullptr;
    needs_recovery_.store(false, std::memory_order_release);
    consecutive_errors_ = 0;
    surface_set_ = false;
    {
        // Only unreference the leased OHNativeWindow strictly after
        // OH_VideoDecoder_Stop / Destroy has finished unbinding it, serialized
        // under window_mutex_ so ApplySurfaceColorSpace can never use a freed window.
        std::lock_guard wlock(window_mutex_);
        attached_window_.store(nullptr, std::memory_order_release);
        native_window_ = nullptr;
        if (leased_window_ != nullptr) {
            (void)ReleaseNativeWindow(leased_window_);
            leased_window_ = nullptr;
        }
    }
    frame_pacer_.Reset();
    {
        std::lock_guard lock(mutex_);
        queued_.clear();
        recovery_policy_.Reset(false, 0, lan_mode_);
        push_counters_.waiting_for_keyframe = false;
        push_counters_.deferred_idr_pending = false;
        stats_.waiting_for_keyframe = false;
        stats_.deferred_idr_pending = false;
        input_ready_.clear();
        events_.clear();
        inflight_pts_ns_.clear();
        pending_keyframe_pts_us_.clear();
        decode_ema_ms_ = -1.0;
        stats_.decode_avg_ms = -1.0;
    }
    return result == AV_ERR_OK;
}

bool VideoDecoder::Open(const DecoderConfig &config, void *native_window, bool lan_mode)
{
    Close();
    const int norm_dr = (config.dynamic_range_mode == 1 || config.dynamic_range_mode == 2)
                            ? config.dynamic_range_mode
                            : 0;
    is_10bit_.store(config.is_10bit, std::memory_order_release);
    dynamic_range_mode_.store(norm_dr, std::memory_order_release);
    if (!CreateCodec(config)) {
        return false;
    }
    ++generation_;
    if (native_window != nullptr) {
        SetSurface(native_window);
    }
    OH_AVErrCode result = OH_VideoDecoder_Prepare(codec_);
    if (result != AV_ERR_OK) {
        NoteResult("OH_VideoDecoder_Prepare", result);
        (void)DestroyCodec();
        return false;
    }
    result = OH_VideoDecoder_Start(codec_);
    if (result != AV_ERR_OK) {
        NoteResult("OH_VideoDecoder_Start", result);
        (void)DestroyCodec();
        return false;
    }
    {
        const std::int64_t open_now_ns = NowNs();
        std::lock_guard lock(mutex_);
        queued_.clear();
        stats_.width = config.width;
        stats_.height = config.height;
        last_error_.clear();
        stop_control_ = false;
        lan_mode_ = lan_mode;
        recovery_policy_.Reset(/*initial_waiting_for_keyframe=*/true,
                               /*initial_idr_request_ns=*/lan_mode ? open_now_ns : 0,
                               /*lan_mode=*/lan_mode,
                               platform::RecoveryRequestSource::FirstFrame);
        push_counters_.waiting_for_keyframe = true;
        push_counters_.deferred_idr_pending = false;
        stats_.waiting_for_keyframe = true;
        stats_.deferred_idr_pending = false;
        consecutive_errors_ = 0;
        needs_recovery_.store(false, std::memory_order_release);
        frame_pacer_.Reset();
        jitter_tracker_.Reset(config.frame_rate);
        inflight_pts_ns_.clear();
        pending_keyframe_pts_us_.clear();
        decode_ema_ms_ = -1.0;
        stats_.decode_avg_ms = -1.0;
    }
    open_.store(true, std::memory_order_release);
    control_thread_ = std::thread([this] { ControlLoop(); });
    return true;
}

bool VideoDecoder::Reconfigure(const DecoderConfig &config)
{
    void *window = nullptr;
    {
        std::lock_guard wlock(window_mutex_);
        if (leased_window_ != nullptr) {
            window = leased_window_;
            (void)RetainNativeWindow(window);
        } else {
            window = native_window_;
        }
    }
    const bool lan_mode = lan_mode_;
    Close();
    const bool ok = Open(config, window, lan_mode);
    {
        std::lock_guard wlock(window_mutex_);
        if (window != nullptr) {
            (void)ReleaseNativeWindow(window);
        }
    }
    return ok;
}

void VideoDecoder::Close()
{
    open_.store(false, std::memory_order_release);
    {
        std::lock_guard lock(mutex_);
        stop_control_ = true;
    }
    control_cv_.notify_all();
    if (control_thread_.joinable()) {
        control_thread_.join();
    }
    if (codec_ == nullptr) {
        return;
    }
    (void)OH_VideoDecoder_Stop(codec_);
    (void)DestroyCodec();
}

void VideoDecoder::ApplySurfaceColorSpace(void *native_window)
{
    if (native_window == nullptr) {
        return;
    }
#if __has_include(<native_buffer/buffer_common.h>)
    const int mode = color_mode_.load(std::memory_order_acquire);
    const int dr = dynamic_range_mode_.load(std::memory_order_acquire);
    const bool is_10bit = is_10bit_.load(std::memory_order_acquire);
    const OH_NativeBuffer_ColorSpace sdr_cs =
        (mode == 2) ? OH_COLORSPACE_P3_LIMIT
                    : OH_COLORSPACE_BT709_LIMIT;
    auto *window = static_cast<OHNativeWindow *>(native_window);
    if (is_10bit && dr == 2) {
        const std::int32_t pq_res = OH_NativeWindow_SetColorSpace(
            window, OH_COLORSPACE_BT2020_PQ_LIMIT);
        OH_LOG_INFO(LOG_APP,
                    "surface colorSpace HDR10-PQ mode=%{public}d dr=%{public}d res=%{public}d",
                    mode, dr, pq_res);
        if (pq_res == 0) {
            return;
        }
        OH_LOG_WARN(LOG_APP,
                    "BT2020_PQ_LIMIT unsupported on window (res=%{public}d), falling back to SDR cs=%{public}d",
                    pq_res, static_cast<std::int32_t>(sdr_cs));
    }
    const std::int32_t cs_res = OH_NativeWindow_SetColorSpace(window, sdr_cs);
    OH_LOG_INFO(LOG_APP,
                "surface colorSpace mode=%{public}d dr=%{public}d is10=%{public}d cs=%{public}d res=%{public}d",
                mode, dr, is_10bit ? 1 : 0, static_cast<std::int32_t>(sdr_cs), cs_res);
#else
    (void)native_window;
#endif
}

void VideoDecoder::ApplySurfaceColorSpaceOnLeasedWindow()
{
    std::lock_guard wlock(window_mutex_);
    if (leased_window_ != nullptr) {
        ApplySurfaceColorSpace(leased_window_);
    }
}

void VideoDecoder::SetColorMode(int color_mode)
{
    const int normalized = (color_mode == 1 || color_mode == 2) ? color_mode : 0;
    const int prev = color_mode_.exchange(normalized, std::memory_order_acq_rel);
    if (prev == normalized) {
        return;
    }
    ApplySurfaceColorSpaceOnLeasedWindow();
}

void VideoDecoder::SetDynamicRangeMode(int dynamic_range_mode)
{
    const int normalized = (dynamic_range_mode == 1 || dynamic_range_mode == 2) ? dynamic_range_mode : 0;
    const int prev = dynamic_range_mode_.exchange(normalized, std::memory_order_acq_rel);
    if (prev == normalized) {
        return;
    }
    ApplySurfaceColorSpaceOnLeasedWindow();
}

void VideoDecoder::SetColorProfileState(int color_mode, int dynamic_range_mode, bool is_10bit)
{
    const int norm_color = (color_mode == 1 || color_mode == 2) ? color_mode : 0;
    const int norm_dr = (dynamic_range_mode == 1 || dynamic_range_mode == 2) ? dynamic_range_mode : 0;
    const int prev_color = color_mode_.exchange(norm_color, std::memory_order_acq_rel);
    const int prev_dr = dynamic_range_mode_.exchange(norm_dr, std::memory_order_acq_rel);
    const bool prev_10bit = is_10bit_.exchange(is_10bit, std::memory_order_acq_rel);
    if (prev_color == norm_color && prev_dr == norm_dr && prev_10bit == is_10bit) {
        return;
    }
    ApplySurfaceColorSpaceOnLeasedWindow();
}

void VideoDecoder::SetSurface(void *native_window)
{
    if (codec_ == nullptr || native_window == nullptr) {
        return;
    }
    std::lock_guard wlock(window_mutex_);
    if (native_window != leased_window_) {
        (void)RetainNativeWindow(native_window);
    }
    const std::int32_t geometry = OH_NativeWindow_NativeWindowHandleOpt(
        static_cast<OHNativeWindow *>(native_window), SET_BUFFER_GEOMETRY,
        config_.width, config_.height);
    if (geometry != 0) {
        std::ostringstream message;
        message << "SET_BUFFER_GEOMETRY failed: " << geometry;
        SetError(message.str());
        OH_LOG_ERROR(LOG_APP, "%{public}s", message.str().c_str());
    }
    ApplySurfaceColorSpace(native_window);
    const OH_AVErrCode result =
        OH_VideoDecoder_SetSurface(codec_, static_cast<OHNativeWindow *>(native_window));
    NoteResult("OH_VideoDecoder_SetSurface", result);
    surface_set_ = result == AV_ERR_OK;
    if (surface_set_) {
        if (native_window != leased_window_) {
            void *previous = leased_window_;
            leased_window_ = native_window;
            native_window_ = native_window;
            attached_window_.store(native_window, std::memory_order_release);
            if (previous != nullptr) {
                (void)ReleaseNativeWindow(previous);
            }
        }
    } else if (native_window != leased_window_) {
        (void)ReleaseNativeWindow(native_window);
    }
    OH_LOG_INFO(LOG_APP,
                "surface set %{public}dx%{public}d geometry=%{public}d "
                "result=%{public}d",
                config_.width, config_.height, geometry,
                static_cast<std::int32_t>(result));
}

bool VideoDecoder::Push(std::vector<std::uint8_t> access_unit,
                        std::int64_t pts_us, bool keyframe)
{
    if (!open_.load(std::memory_order_acquire)) {
        return false;
    }
    const std::int64_t push_now_ns = NowNs();
    {
        std::lock_guard lock(mutex_);
        if (!open_.load(std::memory_order_acquire)) {
            return false;
        }
        const VideoPushOutcome outcome = ApplyVideoDecoderPush(
            recovery_policy_, push_counters_, queued_.size(), push_now_ns,
            keyframe, lan_mode_);
        stats_.frames_received = push_counters_.frames_received;
        stats_.frames_submitted = push_counters_.frames_submitted;
        stats_.frames_dropped = push_counters_.frames_dropped;
        stats_.idr_wait_rejects = push_counters_.idr_wait_rejects;
        stats_.idr_cooldown_rejects = push_counters_.idr_cooldown_rejects;
        stats_.queue_overflow_drops = push_counters_.queue_overflow_drops;
        stats_.keyframe_superseded_drops =
            push_counters_.keyframe_superseded_drops;
        stats_.frames_dropped_waiting_keyframe =
            push_counters_.frames_dropped_waiting_keyframe;
        stats_.waiting_for_keyframe = push_counters_.waiting_for_keyframe;
        stats_.deferred_idr_pending = push_counters_.deferred_idr_pending;
        if (outcome.clear_stale_queue && !queued_.empty()) {
            // A fresh keyframe supersedes stale queued frames without
            // breaking GOP reference order.
            queued_.clear();
        }
        if (outcome.decision != VideoPushDecision::Enqueue) {
            jitter_tracker_.OnPush(push_now_ns, queued_.size());
            return true;
        }
        queued_.push_back(PendingFrame{std::move(access_unit), pts_us, push_now_ns, keyframe});
        jitter_tracker_.OnPush(push_now_ns, queued_.size());
    }
    // Wake the dedicated decoder control thread immediately without blocking
    // the USB I/O thread on OH_VideoDecoder or SurfaceFlinger calls.
    control_cv_.notify_one();
    return true;
}

bool VideoDecoder::consume_keyframe_request()
{
    std::lock_guard lock(mutex_);
    const bool requested = recovery_policy_.ConsumeKeyframeRequest(NowNs());
    const VideoQueueRecoveryStats policy_stats = recovery_policy_.stats();
    push_counters_.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
    push_counters_.deferred_idr_pending = policy_stats.deferred_idr_pending;
    stats_.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
    stats_.deferred_idr_pending = policy_stats.deferred_idr_pending;
    return requested;
}

void VideoDecoder::sync_idr_throttle_anchor(std::int64_t anchor_ns)
{
    std::lock_guard lock(mutex_);
    recovery_policy_.SyncThrottleAnchor(anchor_ns);
    const VideoQueueRecoveryStats policy_stats = recovery_policy_.stats();
    push_counters_.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
    push_counters_.deferred_idr_pending = policy_stats.deferred_idr_pending;
    stats_.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
    stats_.deferred_idr_pending = policy_stats.deferred_idr_pending;
}

bool VideoDecoder::has_pending_keyframe_request(
    std::int64_t now_ns, std::int64_t external_last_idr_ns) const
{
    std::lock_guard lock(mutex_);
    return recovery_policy_.HasPendingKeyframeRequest(now_ns,
                                                      external_last_idr_ns);
}

platform::RecoveryRequestSource
VideoDecoder::pending_keyframe_request_source() const
{
    std::lock_guard lock(mutex_);
    return recovery_policy_.PendingKeyframeRequestSource();
}

void VideoDecoder::complete_keyframe_request(
    std::int64_t now_ns, IdrRequestResult result,
    platform::RecoveryRequestSource source)
{
    std::lock_guard lock(mutex_);
    recovery_policy_.CompleteKeyframeRequest(now_ns, result, source);
    const VideoQueueRecoveryStats policy_stats = recovery_policy_.stats();
    push_counters_.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
    push_counters_.deferred_idr_pending = policy_stats.deferred_idr_pending;
    stats_.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
    stats_.deferred_idr_pending = policy_stats.deferred_idr_pending;
}

bool VideoDecoder::PushOne(const PendingFrame &frame, std::uint32_t index,
                           OH_AVBuffer *buffer)
{
    if (buffer == nullptr) {
        std::lock_guard lock(mutex_);
        ++stats_.stale_callbacks;
        return false;
    }
    const std::int32_t capacity = OH_AVBuffer_GetCapacity(buffer);
    if (capacity < 0 ||
        frame.bytes.size() > static_cast<std::size_t>(capacity)) {
        SetError("input buffer capacity is smaller than the access unit");
        const std::int64_t now_ns = NowNs();
        std::lock_guard lock(mutex_);
        // Return the unused input buffer slot so the decoder pool never shrinks.
        input_ready_.emplace_front(index, buffer);
        ++stats_.output_errors;
        if (frame.keyframe) {
            recovery_policy_.EnterWaitingForKeyframe(
                now_ns, platform::RecoveryRequestSource::InputFailure);
            const VideoQueueRecoveryStats policy_stats = recovery_policy_.stats();
            push_counters_.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
            push_counters_.deferred_idr_pending = policy_stats.deferred_idr_pending;
            stats_.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
            stats_.deferred_idr_pending = policy_stats.deferred_idr_pending;
        }
        return false;
    }
    std::uint8_t *destination = OH_AVBuffer_GetAddr(buffer);
    if (destination == nullptr) {
        SetError("OH_AVBuffer_GetAddr returned null for input");
        const std::int64_t now_ns = NowNs();
        std::lock_guard lock(mutex_);
        input_ready_.emplace_front(index, buffer);
        ++stats_.output_errors;
        if (frame.keyframe) {
            recovery_policy_.EnterWaitingForKeyframe(
                now_ns, platform::RecoveryRequestSource::InputFailure);
            const VideoQueueRecoveryStats policy_stats = recovery_policy_.stats();
            push_counters_.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
            push_counters_.deferred_idr_pending = policy_stats.deferred_idr_pending;
            stats_.waiting_for_keyframe = policy_stats.waiting_for_keyframe;
            stats_.deferred_idr_pending = policy_stats.deferred_idr_pending;
        }
        return false;
    }
    std::memcpy(destination, frame.bytes.data(), frame.bytes.size());

    OH_AVCodecBufferAttr attr{};
    attr.pts = frame.pts_us;
    attr.size = static_cast<std::int32_t>(frame.bytes.size());
    attr.offset = 0;
    attr.flags = frame.keyframe ? AVCODEC_BUFFER_FLAGS_SYNC_FRAME
                                : AVCODEC_BUFFER_FLAGS_NONE;
    OH_AVErrCode result = OH_AVBuffer_SetBufferAttr(buffer, &attr);
    if (result != AV_ERR_OK) {
        NoteResult("OH_AVBuffer_SetBufferAttr(input)", result);
        bool trigger_recovery = false;
        {
            std::lock_guard lock(mutex_);
            ++stats_.output_errors;
            ++consecutive_errors_;
            trigger_recovery =
                result == AV_ERR_SERVICE_DIED ||
                result == AV_ERR_INVALID_STATE ||
                consecutive_errors_ >= kMaxConsecutiveErrors;
        }
        if (trigger_recovery) {
            MarkRecoveryNeeded("set buffer attr failed");
        }
        return false;
    }
    result = OH_VideoDecoder_PushInputBuffer(codec_, index);
    if (result != AV_ERR_OK) {
        NoteResult("OH_VideoDecoder_PushInputBuffer", result);
        bool trigger_recovery = false;
        {
            std::lock_guard lock(mutex_);
            ++stats_.output_errors;
            ++consecutive_errors_;
            trigger_recovery =
                result == AV_ERR_SERVICE_DIED ||
                result == AV_ERR_INVALID_STATE ||
                consecutive_errors_ >= kMaxConsecutiveErrors;
        }
        if (trigger_recovery) {
            MarkRecoveryNeeded("push input failed");
        }
        return false;
    }
    const std::int64_t pushed_ns = NowNs();
    std::lock_guard lock(mutex_);
    consecutive_errors_ = 0;
    ++stats_.input_buffers;
    if (inflight_pts_ns_.size() >= 64) {
        inflight_pts_ns_.pop_front();
    }
    inflight_pts_ns_.emplace_back(frame.pts_us, pushed_ns);
    if (frame.keyframe) {
        if (pending_keyframe_pts_us_.size() >= 32) {
            pending_keyframe_pts_us_.pop_front();
        }
        pending_keyframe_pts_us_.push_back(frame.pts_us);
    }
    return true;
}

void VideoDecoder::ProcessEvents()
{
    // Events and frame submission are handled directly on control_thread_.
}

void VideoDecoder::ControlLoop()
{
    for (;;) {
        {
            std::unique_lock lock(mutex_);
            control_cv_.wait(lock, [this] {
                return stop_control_ || !events_.empty() ||
                       (!queued_.empty() && !input_ready_.empty());
            });
            if (stop_control_) {
                return;
            }
        }
        DrainEventsAndPump();
    }
}

void VideoDecoder::DrainEventsAndPump()
{
    std::deque<Event> events;
    bool has_input_ready = false;
    bool has_error = false;
    {
        std::lock_guard lock(mutex_);
        events.swap(events_);
        for (const Event &event : events) {
            if (event.kind == Event::Kind::InputReady) {
                if (input_ready_.size() > 32) {
                    input_ready_.pop_front();
                    ++stats_.stale_callbacks;
                }
                input_ready_.emplace_back(event.index, event.buffer);
                has_input_ready = true;
            } else if (event.kind == Event::Kind::Error) {
                has_error = true;
            }
        }
    }
    // Feed queued access units immediately before blocking on output rendering
    // so the hardware decoder pipeline does not stall behind SurfaceFlinger calls.
    if (has_input_ready && !has_error &&
        codec_ != nullptr && open_.load(std::memory_order_acquire)) {
        PumpFrames();
    }
    std::size_t remaining_output_events = 0;
    for (const Event &e : events) {
        if (e.kind == Event::Kind::OutputReady) {
            ++remaining_output_events;
        }
    }
    for (const Event &event : events) {
        if (codec_ == nullptr || !open_.load(std::memory_order_acquire)) {
            return;
        }
        switch (event.kind) {
            case Event::Kind::InputReady:
                break;
            case Event::Kind::OutputReady: {
                if (remaining_output_events > 0) {
                    --remaining_output_events;
                }
                std::size_t queued_depth = remaining_output_events;
                bool lan_mode = false;
                {
                    std::lock_guard lock(mutex_);
                    queued_depth += queued_.size();
                    lan_mode = lan_mode_;
                }
                // USB keeps 30% anti-collapse spacing; LAN uses jitter-aware
                // pacing (75% smooth step <= 1 period ahead, 45% catch-up at
                // depth >= 3) to absorb Wi-Fi bursts without adding steady lag.
                const std::int64_t now_ns = NowNs();
                const std::int64_t target_ns = frame_pacer_.NextRenderTargetNs(
                    now_ns, config_.frame_rate, lan_mode, queued_depth);
                const OH_AVErrCode result =
                    OH_VideoDecoder_RenderOutputBufferAtTime(
                        codec_, event.index, target_ns);
                if (result != AV_ERR_OK) {
                    NoteResult("OH_VideoDecoder_RenderOutputBufferAtTime", result);
                    bool trigger_recovery = false;
                    {
                        std::lock_guard lock(mutex_);
                        ++stats_.output_errors;
                        ++consecutive_errors_;
                        trigger_recovery =
                            result == AV_ERR_SERVICE_DIED ||
                            result == AV_ERR_INVALID_STATE ||
                            consecutive_errors_ >= kMaxConsecutiveErrors;
                    }
                    if (trigger_recovery) {
                        MarkRecoveryNeeded("render output failed");
                    }
                } else {
                    bool log_window = false;
                    DecoderJitterSnapshot jitter_snap{};
                    std::uint64_t rendered = 0;
                    std::uint64_t dropped = 0;
                    std::uint64_t errors = 0;
                    {
                        std::lock_guard lock(mutex_);
                        consecutive_errors_ = 0;
                        ++stats_.frames_rendered;
                        recovery_policy_.OnFrameRendered();
                        if (!pending_keyframe_pts_us_.empty() &&
                            event.pts_us >= pending_keyframe_pts_us_.front()) {
                            while (!pending_keyframe_pts_us_.empty() &&
                                   pending_keyframe_pts_us_.front() <= event.pts_us) {
                                pending_keyframe_pts_us_.pop_front();
                            }
                            ++stats_.keyframes_rendered;
                        }
                        if (event.ready_ns > 0 && !inflight_pts_ns_.empty()) {
                            for (auto it = inflight_pts_ns_.begin();
                                 it != inflight_pts_ns_.end(); ++it) {
                                if (it->first == event.pts_us) {
                                    const double sample_ms =
                                        static_cast<double>(event.ready_ns - it->second) /
                                        1'000'000.0;
                                    if (sample_ms >= 0.0 && sample_ms < 500.0) {
                                        decode_ema_ms_ = (decode_ema_ms_ < 0.0)
                                                             ? sample_ms
                                                             : (decode_ema_ms_ * 0.8 +
                                                                sample_ms * 0.2);
                                        stats_.decode_avg_ms = decode_ema_ms_;
                                    }
                                    inflight_pts_ns_.erase(inflight_pts_ns_.begin(),
                                                           std::next(it));
                                    break;
                                }
                            }
                        }
                        if (jitter_tracker_.OnOutput(now_ns)) {
                            jitter_snap = jitter_tracker_.snapshot();
                            rendered = stats_.frames_rendered;
                            dropped = stats_.frames_dropped;
                            errors = stats_.output_errors;
                            log_window = true;
                        }
                    }
                    if (log_window) {
                        OH_LOG_INFO(LOG_APP,
                                    "jitter5s fps=%{public}.2f target=%{public}.2f "
                                    "push(avg=%{public}.2f max=%{public}.2f j2=%{public}llu j3=%{public}llu) "
                                    "out(min=%{public}.2f avg=%{public}.2f max=%{public}.2f j2=%{public}llu j3=%{public}llu) "
                                    "qWait(avg=%{public}.2f max=%{public}.2f depthMax=%{public}u) "
                                    "rendered=%{public}llu dropped=%{public}llu "
                                    "err=%{public}llu",
                                    jitter_snap.fps_5s, config_.frame_rate,
                                    jitter_snap.push_avg_gap_ms,
                                    jitter_snap.push_max_gap_ms,
                                    static_cast<unsigned long long>(jitter_snap.push_jitter_2x_frames),
                                    static_cast<unsigned long long>(jitter_snap.push_jitter_3x_frames),
                                    jitter_snap.out_min_gap_ms,
                                    jitter_snap.out_avg_gap_ms,
                                    jitter_snap.out_max_gap_ms,
                                    static_cast<unsigned long long>(jitter_snap.out_jitter_2x_frames),
                                    static_cast<unsigned long long>(jitter_snap.out_jitter_3x_frames),
                                    jitter_snap.queue_wait_avg_ms,
                                    jitter_snap.queue_wait_max_ms,
                                    jitter_snap.queue_depth_max,
                                    static_cast<unsigned long long>(rendered),
                                    static_cast<unsigned long long>(dropped),
                                    static_cast<unsigned long long>(errors));
                    }
                }
                break;
            }
            case Event::Kind::Error: {
                std::ostringstream message;
                message << "decoder error: " << event.code;
                SetError(message.str());
                OH_LOG_ERROR(LOG_APP, "decoder error %{public}d", event.code);
                MarkRecoveryNeeded("OH_AVCodec OnError");
                break;
            }
            case Event::Kind::StreamChanged: {
                std::int32_t log_w = 0;
                std::int32_t log_h = 0;
                std::int32_t log_fmt = 0;
                {
                    std::lock_guard lock(mutex_);
                    ++stats_.stream_changes;
                    if (event.width > 0) {
                        stats_.width = event.width;
                    }
                    if (event.height > 0) {
                        stats_.height = event.height;
                    }
                    stats_.pixel_format = event.pixel_format;
                    log_w = stats_.width;
                    log_h = stats_.height;
                    log_fmt = stats_.pixel_format;
                }
                OH_LOG_INFO(LOG_APP,
                            "stream changed %{public}dx%{public}d format=%{public}d",
                            log_w, log_h, log_fmt);
                break;
            }
        }
    }
    if (codec_ != nullptr && open_.load(std::memory_order_acquire)) {
        PumpFrames();
    }
}

void VideoDecoder::PumpFrames()
{
    for (;;) {
        PendingFrame frame;
        std::uint32_t index = 0;
        OH_AVBuffer *buffer = nullptr;
        {
            std::lock_guard lock(mutex_);
            if (queued_.empty() || input_ready_.empty()) {
                return;
            }
            frame = std::move(queued_.front());
            queued_.pop_front();
            jitter_tracker_.OnQueuePop(frame.enqueued_ns, NowNs());
            index = input_ready_.front().first;
            buffer = input_ready_.front().second;
            input_ready_.pop_front();
        }
        if (!PushOne(frame, index, buffer)) {
            return;
        }
    }
}

VideoDecoder::Stats VideoDecoder::stats() const
{
    std::lock_guard lock(mutex_);
    Stats out = stats_;
    const DecoderJitterSnapshot jitter = jitter_tracker_.snapshot();
    out.push_max_gap_ms = jitter.push_max_gap_ms;
    out.push_avg_gap_ms = jitter.push_avg_gap_ms;
    out.out_min_gap_ms = jitter.out_min_gap_ms;
    out.out_avg_gap_ms = jitter.out_avg_gap_ms;
    out.out_max_gap_ms = jitter.out_max_gap_ms;
    out.frames_5s = jitter.frames_5s;
    out.push_jitter_2x_frames = jitter.push_jitter_2x_frames;
    out.push_jitter_3x_frames = jitter.push_jitter_3x_frames;
    out.out_jitter_2x_frames = jitter.out_jitter_2x_frames;
    out.out_jitter_3x_frames = jitter.out_jitter_3x_frames;
    out.queue_wait_avg_ms = jitter.queue_wait_avg_ms;
    out.queue_wait_max_ms = jitter.queue_wait_max_ms;
    out.queue_depth_max = jitter.queue_depth_max;
    out.win_push_max_gap_ms = jitter.win_push_max_gap_ms;
    out.win_out_min_gap_ms = jitter.win_out_min_gap_ms;
    out.win_out_avg_gap_ms = jitter.win_out_avg_gap_ms;
    out.win_out_max_gap_ms = jitter.win_out_max_gap_ms;
    out.win_frames = jitter.win_frames;
    out.win_push_jitter_2x_frames = jitter.win_push_jitter_2x_frames;
    out.win_push_jitter_3x_frames = jitter.win_push_jitter_3x_frames;
    out.win_out_jitter_2x_frames = jitter.win_out_jitter_2x_frames;
    out.win_out_jitter_3x_frames = jitter.win_out_jitter_3x_frames;
    out.win_queue_wait_max_ms = jitter.win_queue_wait_max_ms;
    return out;
}

std::string VideoDecoder::last_error() const
{
    std::lock_guard lock(mutex_);
    return last_error_;
}

}  // namespace deskmate::device
