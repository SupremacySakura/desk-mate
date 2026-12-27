#include "video_decoder.hpp"

#include <android/log.h>
#if defined(__ANDROID__)
#include <dlfcn.h>
#endif
#include <pthread.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <time.h>

#define LOG_TAG "DeskMateDecoder"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

#if !defined(__ANDROID__)
extern "C" AMediaCodec* AMediaCodec_createCodecByName(const char* name);
#endif

namespace deskmate::android {
namespace {

constexpr std::size_t kMaxQueued = 32;
constexpr std::int64_t kMinIdrRequestIntervalNs = 2'000'000'000LL;

std::int64_t monotonic_now_ns() {
  struct timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return static_cast<std::int64_t>(ts.tv_sec) * 1'000'000'000LL +
         static_cast<std::int64_t>(ts.tv_nsec);
}

void set_thread_name(const char* name) {
#if defined(__APPLE__)
  (void)pthread_setname_np(name);
#else
  (void)pthread_setname_np(pthread_self(), name);
#endif
}

void apply_window_frame_rate(ANativeWindow* window, double frame_rate) {
#if defined(__ANDROID__)
  if (window == nullptr) {
    return;
  }
  using SetFrameRateFn = int32_t (*)(ANativeWindow*, float, int8_t);
  static SetFrameRateFn fn = reinterpret_cast<SetFrameRateFn>(
      dlsym(RTLD_DEFAULT, "ANativeWindow_setFrameRate"));
  if (fn == nullptr) {
    return;
  }
  const float hz =
      static_cast<float>(std::clamp(std::lround(frame_rate), 60L, 144L));
  // ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE = 1 (API 30+).
  constexpr int8_t kCompatibilityFixedSource = 1;
  const int32_t rc = fn(window, hz, kCompatibilityFixedSource);
  LOGI("ANativeWindow_setFrameRate(%.0f, FIXED_SOURCE) rc=%d", hz, rc);
#else
  (void)window;
  (void)frame_rate;
#endif
}

AMediaFormat* build_format(const DecoderConfig& config,
                           bool low_latency_hints) {
  AMediaFormat* format = AMediaFormat_new();
  AMediaFormat_setString(format, AMEDIAFORMAT_KEY_MIME, config.mime.c_str());
  AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_WIDTH, config.width);
  AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_HEIGHT, config.height);
  // Cap the decoder input buffer size at 4 MiB even though the protocol allows
  // kMaxVideoFragments = 255 (~16 MiB) so MediaCodec does not over-allocate
  // its input buffer pool on mobile devices.
  constexpr std::size_t kMaxCodecInputSize = 4U * 1024U * 1024U;
  const std::int32_t max_input_size = static_cast<std::int32_t>(
      std::min(deskmate::protocol::kMaxVideoFramePayload, kMaxCodecInputSize));
  AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, max_input_size);
  const std::int32_t rounded_fps =
      std::max<std::int32_t>(1, static_cast<std::int32_t>(std::lround(config.frame_rate)));
  const std::int32_t operating_fps =
      std::max<std::int32_t>(1, static_cast<std::int32_t>(std::ceil(config.frame_rate)));
  AMediaFormat_setInt32(format, AMEDIAFORMAT_KEY_FRAME_RATE, rounded_fps);
  // Always signal limited range (COLOR_RANGE_LIMITED = 2).
  AMediaFormat_setInt32(format, "color-range", 2);
  if (config.is_10bit &&
      config.dynamic_range_mode ==
          static_cast<int>(deskmate::protocol::DynamicRangeMode::Hdr10Pq)) {
    // HDR10 PQ: COLOR_STANDARD_BT2020 (6) + COLOR_TRANSFER_ST2084 (6).
    AMediaFormat_setInt32(format, "color-standard", 6);
    AMediaFormat_setInt32(format, "color-transfer", 6);
  } else {
    // SDR (8-bit or 10-bit SDR): COLOR_TRANSFER_SDR_VIDEO (3); lock BT.709 (1)
    // in StandardSrgb mode and let bitstream VUI drive primaries in Auto/P3.
    AMediaFormat_setInt32(format, "color-transfer", 3);
    if (config.color_mode ==
        static_cast<int>(deskmate::protocol::ColorProfileMode::StandardSrgb)) {
      AMediaFormat_setInt32(format, "color-standard", 1);
    }
  }
  if (low_latency_hints) {
    AMediaFormat_setInt32(format, "low-latency", 1);
    AMediaFormat_setInt32(format, "priority", 0);
    AMediaFormat_setInt32(format, "operating-rate", operating_fps);
  }
  return format;
}

}  // namespace

VideoDecoder::VideoDecoder(int wake_fd)
    : wake_fd_(wake_fd), counters_(std::make_shared<Counters>()) {}

VideoDecoder::~VideoDecoder() { close(); }

void VideoDecoder::set_error(std::string message) {
  std::lock_guard lock(error_mutex_);
  error_ = std::move(message);
}

void VideoDecoder::request_keyframe_if_cooled(std::int64_t now_ns,
                                              KeyframeRequestReason reason) {
  const std::int64_t stamp = std::max<std::int64_t>(1, now_ns);
  std::int64_t last = last_idr_request_ns_.load(std::memory_order_relaxed);
  for (;;) {
    if (last != 0 && stamp - last < kMinIdrRequestIntervalNs) {
      counters_->idr_cooldown_rejects.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    if (last_idr_request_ns_.compare_exchange_weak(
            last, stamp, std::memory_order_acq_rel,
            std::memory_order_relaxed)) {
      pending_keyframe_reason_.store(static_cast<int>(reason),
                                     std::memory_order_release);
      needs_keyframe_request_.store(true, std::memory_order_release);
      if (wake_fd_ >= 0) {
        const std::uint64_t value = 1;
        const ssize_t written = ::write(wake_fd_, &value, sizeof(value));
        (void)written;
      }
      return;
    }
  }
}

bool VideoDecoder::open(const DecoderConfig& config, ANativeWindow* window,
                        std::string& error,
                        std::shared_ptr<Counters> external_counters) {
  close();
  counters_ = external_counters ? std::move(external_counters)
                                : std::make_shared<Counters>();
  if (window == nullptr) {
    error = "decoder surface is not available";
    return false;
  }
  if (!configure(config, window, error)) {
    return false;
  }
  awaiting_keyframe_.store(true, std::memory_order_release);
  needs_keyframe_request_.store(false, std::memory_order_release);
  pending_keyframe_reason_.store(0, std::memory_order_release);
  last_idr_request_ns_.store(0, std::memory_order_release);
  stop_.store(false, std::memory_order_release);
  open_.store(true, std::memory_order_release);
  input_thread_ = std::thread([this] { input_loop(); });
  output_thread_ = std::thread([this] { output_loop(); });
  return true;
}

bool VideoDecoder::configure(const DecoderConfig& config, ANativeWindow* window,
                             std::string& error) {
  auto create_codec = [&config]() -> AMediaCodec* {
    if (config.is_10bit && !config.preferred_codec_name.empty()) {
      AMediaCodec* named =
          AMediaCodec_createCodecByName(config.preferred_codec_name.c_str());
      if (named != nullptr) {
        LOGI("created 10-bit HW decoder by name=%s",
             config.preferred_codec_name.c_str());
        return named;
      }
      LOGW("AMediaCodec_createCodecByName(%s) returned null, falling back to mime",
           config.preferred_codec_name.c_str());
    }
    return AMediaCodec_createDecoderByType(config.mime.c_str());
  };
  codec_ = create_codec();
  if (codec_ == nullptr) {
    error = "AMediaCodec_createDecoderByType failed for " + config.mime;
    return false;
  }

  AMediaFormat* format = build_format(config, true);
  media_status_t status =
      AMediaCodec_configure(codec_, format, window, nullptr, 0);
  AMediaFormat_delete(format);

  if (status != AMEDIA_OK) {
    LOGW("AMediaCodec_configure with low-latency hints failed (%d), retrying baseline",
         static_cast<int>(status));
    AMediaCodec_delete(codec_);
    codec_ = create_codec();
    if (codec_ == nullptr) {
      error = "AMediaCodec_createDecoderByType failed for " + config.mime;
      return false;
    }
    AMediaFormat* baseline = build_format(config, false);
    status = AMediaCodec_configure(codec_, baseline, window, nullptr, 0);
    AMediaFormat_delete(baseline);
  }

  if (status != AMEDIA_OK) {
    error = "AMediaCodec_configure failed: " + std::to_string(status);
    AMediaCodec_delete(codec_);
    codec_ = nullptr;
    return false;
  }
  const media_status_t started = AMediaCodec_start(codec_);
  if (started != AMEDIA_OK) {
    error = "AMediaCodec_start failed: " + std::to_string(started);
    AMediaCodec_delete(codec_);
    codec_ = nullptr;
    return false;
  }
  window_ = window;
  config_ = config;
  apply_window_frame_rate(window_, config_.frame_rate);
  frame_pacer_.Reset();
  queued_depth_.store(0, std::memory_order_relaxed);
  last_push_ns_.store(0, std::memory_order_relaxed);
  win_push_max_ns_.store(0, std::memory_order_relaxed);
  {
    std::lock_guard lock(jitter_mutex_);
    jitter_tracker_.Reset(config.frame_rate);
  }
  needs_keyframe_request_.store(false, std::memory_order_release);
  pending_keyframe_reason_.store(0, std::memory_order_release);
  last_idr_request_ns_.store(0, std::memory_order_release);
  {
    std::lock_guard lock(timing_mutex_);
    inflight_pts_ns_.clear();
    pending_keyframe_pts_us_.clear();
  }
  if (counters_ != nullptr) {
    counters_->decode_avg_us.store(-1, std::memory_order_relaxed);
    counters_->win_push_jitter_2x.store(0, std::memory_order_relaxed);
    counters_->win_push_jitter_3x.store(0, std::memory_order_relaxed);
    counters_->win_out_jitter_2x.store(0, std::memory_order_relaxed);
    counters_->win_out_jitter_3x.store(0, std::memory_order_relaxed);
  }
  width_.store(config.width, std::memory_order_relaxed);
  height_.store(config.height, std::memory_order_relaxed);
  set_error({});
  LOGI("decoder open %s %dx%d@%.2f", config.mime.c_str(), config.width,
       config.height, config.frame_rate);
  return true;
}

void VideoDecoder::close() {
  open_.store(false, std::memory_order_release);
  stop_.store(true, std::memory_order_release);
  {
    std::lock_guard lock(mutex_);
    queued_.clear();
    queued_depth_.store(0, std::memory_order_relaxed);
  }
  {
    std::lock_guard lock(timing_mutex_);
    inflight_pts_ns_.clear();
    pending_keyframe_pts_us_.clear();
  }
  cv_.notify_all();
  if (input_thread_.joinable()) {
    input_thread_.join();
  }
  if (output_thread_.joinable()) {
    output_thread_.join();
  }
  if (codec_ != nullptr) {
    (void)AMediaCodec_stop(codec_);
    (void)AMediaCodec_delete(codec_);
    codec_ = nullptr;
  }
  window_ = nullptr;
  frame_pacer_.Reset();
  needs_keyframe_request_.store(false, std::memory_order_release);
  pending_keyframe_reason_.store(0, std::memory_order_release);
  last_idr_request_ns_.store(0, std::memory_order_release);
}

bool VideoDecoder::push(std::vector<std::uint8_t> access_unit,
                        std::int64_t pts_us, bool keyframe) {
  if (!open_.load(std::memory_order_acquire) || access_unit.empty()) {
    return false;
  }
  const std::int64_t now_ns = monotonic_now_ns();
  {
    const std::int64_t prev = last_push_ns_.exchange(now_ns, std::memory_order_relaxed);
    if (prev > 0 && now_ns > prev) {
      const std::int64_t gap = now_ns - prev;
      std::int64_t cur_max = win_push_max_ns_.load(std::memory_order_relaxed);
      while (gap > cur_max &&
             !win_push_max_ns_.compare_exchange_weak(cur_max, gap, std::memory_order_relaxed)) {
      }
    }
    std::lock_guard lock(jitter_mutex_);
    jitter_tracker_.OnPush(now_ns);
    const auto jsnap = jitter_tracker_.snapshot();
    counters_->win_push_jitter_2x.store(jsnap.win_push_jitter_2x_frames,
                                        std::memory_order_relaxed);
    counters_->win_push_jitter_3x.store(jsnap.win_push_jitter_3x_frames,
                                        std::memory_order_relaxed);
  }
  if (!keyframe && awaiting_keyframe_.load(std::memory_order_acquire)) {
    // Feeding a P-frame before the first IDR produces no output and can
    // wedge some decoders; drop it instead.
    if (last_idr_request_ns_.load(std::memory_order_relaxed) != 0) {
      request_keyframe_if_cooled(now_ns, KeyframeRequestReason::FirstFrame);
    }
    counters_->dropped.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  {
    std::lock_guard lock(mutex_);
    if (!open_.load(std::memory_order_acquire)) {
      return false;
    }
    if (!keyframe && awaiting_keyframe_.load(std::memory_order_acquire)) {
      if (last_idr_request_ns_.load(std::memory_order_relaxed) != 0) {
        request_keyframe_if_cooled(now_ns, KeyframeRequestReason::FirstFrame);
      }
      counters_->dropped.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    if (keyframe) {
      const bool was_awaiting =
          awaiting_keyframe_.exchange(false, std::memory_order_acq_rel);
      needs_keyframe_request_.store(false, std::memory_order_release);
      if (queued_.size() > 2 || (was_awaiting && !queued_.empty())) {
        // A fresh keyframe supersedes stale queued frames without breaking
        // GOP reference order.
        counters_->dropped.fetch_add(queued_.size(), std::memory_order_relaxed);
        queued_.clear();
      }
    } else if (queued_.size() >= kMaxQueued) {
      // Never pop from the front of an active GOP: dropping a reference
      // frame breaks all subsequent P-frames. Drop incoming P-frames and
      // request a recovery IDR with a cooldown so long-GOP streams recover
      // quickly without triggering an IDR storm.
      awaiting_keyframe_.store(true, std::memory_order_release);
      request_keyframe_if_cooled(now_ns, KeyframeRequestReason::QueueOverflow);
      counters_->dropped.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    queued_.push_back(Pending{std::move(access_unit), pts_us, keyframe});
    queued_depth_.store(queued_.size(), std::memory_order_relaxed);
  }
  counters_->submitted.fetch_add(1, std::memory_order_relaxed);
  cv_.notify_one();
  return true;
}

void VideoDecoder::input_loop() {
  set_thread_name("dm-dec-in");
  (void)setpriority(PRIO_PROCESS, 0, -8);

  for (;;) {
    Pending frame;
    {
      std::unique_lock lock(mutex_);
      cv_.wait(lock, [this] {
        return stop_.load(std::memory_order_acquire) || !queued_.empty();
      });
      if (stop_.load(std::memory_order_acquire)) {
        return;
      }
      frame = std::move(queued_.front());
      queued_.pop_front();
      queued_depth_.store(queued_.size(), std::memory_order_relaxed);
    }
    if (codec_ == nullptr) {
      return;
    }

    while (!stop_.load(std::memory_order_acquire)) {
      const ssize_t index = AMediaCodec_dequeueInputBuffer(codec_, 5000);
      if (index >= 0) {
        std::size_t capacity = 0;
        std::uint8_t* buffer = AMediaCodec_getInputBuffer(
            codec_, static_cast<std::size_t>(index), &capacity);
        if (buffer != nullptr && capacity >= frame.bytes.size()) {
          std::memcpy(buffer, frame.bytes.data(), frame.bytes.size());
          const std::uint32_t flags =
              frame.keyframe ? AMEDIACODEC_BUFFER_FLAG_KEY_FRAME : 0;
          const std::int64_t push_ns = monotonic_now_ns();
          const media_status_t queued = AMediaCodec_queueInputBuffer(
              codec_, static_cast<std::size_t>(index), 0, frame.bytes.size(),
              static_cast<std::uint64_t>(frame.pts_us), flags);
          if (queued != AMEDIA_OK) {
            counters_->errors.fetch_add(1, std::memory_order_relaxed);
            counters_->dropped.fetch_add(1, std::memory_order_relaxed);
            awaiting_keyframe_.store(true, std::memory_order_release);
            request_keyframe_if_cooled(push_ns,
                                       KeyframeRequestReason::DecoderError);
            set_error("AMediaCodec_queueInputBuffer failed: " +
                      std::to_string(queued));
          } else {
            std::lock_guard lock(timing_mutex_);
            if (inflight_pts_ns_.size() >= 64) {
              inflight_pts_ns_.pop_front();
            }
            inflight_pts_ns_.emplace_back(frame.pts_us, push_ns);
            if (frame.keyframe) {
              if (pending_keyframe_pts_us_.size() >= 32) {
                pending_keyframe_pts_us_.pop_front();
              }
              pending_keyframe_pts_us_.push_back(frame.pts_us);
            }
          }
        } else {
          (void)AMediaCodec_queueInputBuffer(
              codec_, static_cast<std::size_t>(index), 0, 0, 0, 0);
          counters_->errors.fetch_add(1, std::memory_order_relaxed);
          counters_->dropped.fetch_add(1, std::memory_order_relaxed);
          awaiting_keyframe_.store(true, std::memory_order_release);
          request_keyframe_if_cooled(monotonic_now_ns(),
                                     KeyframeRequestReason::InputFailure);
          set_error("decoder input buffer unavailable or too small");
        }
        break;
      }
      if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
        continue;
      }
      counters_->errors.fetch_add(1, std::memory_order_relaxed);
      counters_->dropped.fetch_add(1, std::memory_order_relaxed);
      awaiting_keyframe_.store(true, std::memory_order_release);
      request_keyframe_if_cooled(monotonic_now_ns(),
                                 KeyframeRequestReason::InputFailure);
      set_error("AMediaCodec_dequeueInputBuffer failed: " +
                std::to_string(index));
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      break;
    }
  }
}

void VideoDecoder::output_loop() {
  set_thread_name("dm-dec-out");
  (void)setpriority(PRIO_PROCESS, 0, -8);

  std::int64_t win_start_ns = 0;
  std::int64_t last_out_ns = 0;
  std::int64_t win_out_min_ns = 0;
  std::int64_t win_out_max_ns = 0;
  std::int64_t win_out_sum_ns = 0;
  std::uint64_t win_frames = 0;
  double decode_ema_us = -1.0;

  while (!stop_.load(std::memory_order_acquire)) {
    if (codec_ == nullptr) {
      return;
    }
    AMediaCodecBufferInfo info{};
    const ssize_t output =
        AMediaCodec_dequeueOutputBuffer(codec_, &info, 10000);
    if (output >= 0) {
      if ((info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) == 0) {
        const std::int64_t now_ns = monotonic_now_ns();
        const std::size_t q_depth =
            queued_depth_.load(std::memory_order_relaxed);
        const std::int64_t target_ns = frame_pacer_.NextRenderTargetNs(
            now_ns, config_.frame_rate, config_.lan_mode, q_depth);
        counters_->decoded.fetch_add(1, std::memory_order_relaxed);
        const media_status_t release_status =
            AMediaCodec_releaseOutputBufferAtTime(
                codec_, static_cast<std::size_t>(output), target_ns);
        if (release_status != AMEDIA_OK) {
          counters_->errors.fetch_add(1, std::memory_order_relaxed);
          set_error("AMediaCodec_releaseOutputBufferAtTime failed: " +
                    std::to_string(release_status));
          continue;
        }
        const std::uint64_t rendered =
            counters_->rendered.fetch_add(1, std::memory_order_relaxed) + 1;
        {
          std::lock_guard lock(timing_mutex_);
          if (!pending_keyframe_pts_us_.empty() &&
              info.presentationTimeUs >= pending_keyframe_pts_us_.front()) {
            while (!pending_keyframe_pts_us_.empty() &&
                   pending_keyframe_pts_us_.front() <= info.presentationTimeUs) {
              pending_keyframe_pts_us_.pop_front();
            }
            counters_->keyframes_rendered.fetch_add(1,
                                                    std::memory_order_relaxed);
          }
          for (auto it = inflight_pts_ns_.begin(); it != inflight_pts_ns_.end();
               ++it) {
            if (it->first == info.presentationTimeUs) {
              const double sample_us =
                  static_cast<double>(now_ns - it->second) / 1000.0;
              if (sample_us >= 0.0 && sample_us < 500'000.0) {
                decode_ema_us = (decode_ema_us < 0.0)
                                    ? sample_us
                                    : (decode_ema_us * 0.8 + sample_us * 0.2);
                counters_->decode_avg_us.store(
                    static_cast<std::int64_t>(std::llround(decode_ema_us)),
                    std::memory_order_relaxed);
              }
              inflight_pts_ns_.erase(inflight_pts_ns_.begin(), std::next(it));
              break;
            }
          }
        }
        bool jitter_window_rolled = false;
        DecoderJitterSnapshot jsnap{};
        {
          std::lock_guard lock(jitter_mutex_);
          jitter_window_rolled = jitter_tracker_.OnOutput(now_ns);
          jsnap = jitter_tracker_.snapshot();
        }
        counters_->win_push_jitter_2x.store(jsnap.win_push_jitter_2x_frames,
                                            std::memory_order_relaxed);
        counters_->win_push_jitter_3x.store(jsnap.win_push_jitter_3x_frames,
                                            std::memory_order_relaxed);
        counters_->win_out_jitter_2x.store(jsnap.win_out_jitter_2x_frames,
                                           std::memory_order_relaxed);
        counters_->win_out_jitter_3x.store(jsnap.win_out_jitter_3x_frames,
                                           std::memory_order_relaxed);
        if (jitter_window_rolled) {
          counters_->push_jitter_2x.store(jsnap.push_jitter_2x_frames,
                                          std::memory_order_relaxed);
          counters_->push_jitter_3x.store(jsnap.push_jitter_3x_frames,
                                          std::memory_order_relaxed);
          counters_->out_jitter_2x.store(jsnap.out_jitter_2x_frames,
                                         std::memory_order_relaxed);
          counters_->out_jitter_3x.store(jsnap.out_jitter_3x_frames,
                                         std::memory_order_relaxed);
        }
        if (win_start_ns == 0) {
          win_start_ns = now_ns;
        }
        if (last_out_ns > 0 && now_ns > last_out_ns) {
          const std::int64_t gap = now_ns - last_out_ns;
          win_out_sum_ns += gap;
          if (win_out_min_ns == 0 || gap < win_out_min_ns) {
            win_out_min_ns = gap;
          }
          if (gap > win_out_max_ns) {
            win_out_max_ns = gap;
          }
        }
        last_out_ns = now_ns;
        ++win_frames;
        const std::int64_t elapsed_ns = now_ns - win_start_ns;
        if (elapsed_ns >= 5'000'000'000LL) {
          const std::int64_t push_max_ns =
              win_push_max_ns_.exchange(0, std::memory_order_relaxed);
          const double fps_5s = static_cast<double>(win_frames) *
                                1'000'000'000.0 /
                                static_cast<double>(elapsed_ns);
          const std::uint64_t push_max_us = static_cast<std::uint64_t>(push_max_ns / 1000);
          const std::uint64_t out_min_us = static_cast<std::uint64_t>(win_out_min_ns / 1000);
          const std::uint64_t out_avg_us =
              win_frames > 0
                  ? static_cast<std::uint64_t>((win_out_sum_ns / static_cast<std::int64_t>(win_frames)) / 1000)
                  : 0U;
          const std::uint64_t out_max_us = static_cast<std::uint64_t>(win_out_max_ns / 1000);
          counters_->push_max_gap_us.store(push_max_us, std::memory_order_relaxed);
          counters_->out_min_gap_us.store(out_min_us, std::memory_order_relaxed);
          counters_->out_avg_gap_us.store(out_avg_us, std::memory_order_relaxed);
          counters_->out_max_gap_us.store(out_max_us, std::memory_order_relaxed);
          counters_->frames_5s.store(win_frames, std::memory_order_relaxed);
          LOGI("jitter5s fps=%.2f target=%.2f pushMax=%.2fms out(min=%.2f avg=%.2f max=%.2f)ms rendered=%llu dropped=%llu err=%llu",
               fps_5s, config_.frame_rate, static_cast<double>(push_max_us) / 1000.0,
               static_cast<double>(out_min_us) / 1000.0,
               static_cast<double>(out_avg_us) / 1000.0,
               static_cast<double>(out_max_us) / 1000.0,
               static_cast<unsigned long long>(rendered),
               static_cast<unsigned long long>(counters_->dropped.load(std::memory_order_relaxed)),
               static_cast<unsigned long long>(counters_->errors.load(std::memory_order_relaxed)));
          win_start_ns = now_ns;
          win_out_min_ns = 0;
          win_out_max_ns = 0;
          win_out_sum_ns = 0;
          win_frames = 0;
        }
      } else {
        AMediaCodec_releaseOutputBuffer(
            codec_, static_cast<std::size_t>(output), false);
        awaiting_keyframe_.store(true, std::memory_order_release);
      }
      continue;
    }
    if (output == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
      AMediaFormat* format = AMediaCodec_getOutputFormat(codec_);
      if (format != nullptr) {
        std::int32_t width = 0;
        std::int32_t height = 0;
        (void)AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_WIDTH, &width);
        (void)AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_HEIGHT, &height);
        AMediaFormat_delete(format);
        if (width > 0) {
          width_.store(width, std::memory_order_relaxed);
        }
        if (height > 0) {
          height_.store(height, std::memory_order_relaxed);
        }
      }
      continue;
    }
    if (output == AMEDIACODEC_INFO_TRY_AGAIN_LATER ||
        output == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
      continue;
    }
    counters_->errors.fetch_add(1, std::memory_order_relaxed);
    set_error("AMediaCodec_dequeueOutputBuffer failed: " +
              std::to_string(output));
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}

VideoDecoder::Stats VideoDecoder::stats() const {
  Stats copy;
  copy.submitted = counters_->submitted.load(std::memory_order_relaxed);
  copy.decoded = counters_->decoded.load(std::memory_order_relaxed);
  copy.rendered = counters_->rendered.load(std::memory_order_relaxed);
  copy.keyframes_rendered =
      counters_->keyframes_rendered.load(std::memory_order_relaxed);
  copy.dropped = counters_->dropped.load(std::memory_order_relaxed);
  copy.errors = counters_->errors.load(std::memory_order_relaxed);
  copy.idr_cooldown_rejects =
      counters_->idr_cooldown_rejects.load(std::memory_order_relaxed);
  copy.width = width_.load(std::memory_order_relaxed);
  copy.height = height_.load(std::memory_order_relaxed);
  copy.push_max_gap_ms = static_cast<double>(counters_->push_max_gap_us.load(std::memory_order_relaxed)) / 1000.0;
  copy.out_min_gap_ms = static_cast<double>(counters_->out_min_gap_us.load(std::memory_order_relaxed)) / 1000.0;
  copy.out_avg_gap_ms = static_cast<double>(counters_->out_avg_gap_us.load(std::memory_order_relaxed)) / 1000.0;
  copy.out_max_gap_ms = static_cast<double>(counters_->out_max_gap_us.load(std::memory_order_relaxed)) / 1000.0;
  copy.frames_5s = counters_->frames_5s.load(std::memory_order_relaxed);
  copy.push_jitter_2x = counters_->push_jitter_2x.load(std::memory_order_relaxed);
  copy.push_jitter_3x = counters_->push_jitter_3x.load(std::memory_order_relaxed);
  copy.out_jitter_2x = counters_->out_jitter_2x.load(std::memory_order_relaxed);
  copy.out_jitter_3x = counters_->out_jitter_3x.load(std::memory_order_relaxed);
  copy.win_push_jitter_2x = counters_->win_push_jitter_2x.load(std::memory_order_relaxed);
  copy.win_push_jitter_3x = counters_->win_push_jitter_3x.load(std::memory_order_relaxed);
  copy.win_out_jitter_2x = counters_->win_out_jitter_2x.load(std::memory_order_relaxed);
  copy.win_out_jitter_3x = counters_->win_out_jitter_3x.load(std::memory_order_relaxed);
  const std::int64_t decode_us = counters_->decode_avg_us.load(std::memory_order_relaxed);
  copy.decode_avg_ms = decode_us >= 0 ? static_cast<double>(decode_us) / 1000.0 : -1.0;
  return copy;
}

std::string VideoDecoder::last_error() const {
  std::lock_guard lock(error_mutex_);
  return error_;
}

}  // namespace deskmate::android
