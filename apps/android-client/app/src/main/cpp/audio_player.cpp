#include "audio_player.hpp"

#include <android/log.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#define LOG_TAG "DeskMateAudio"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace deskmate::android {
namespace {

const char* sharing_mode_label(aaudio_sharing_mode_t mode) {
  return mode == AAUDIO_SHARING_MODE_EXCLUSIVE ? "EXCLUSIVE" : "SHARED";
}

const char* perf_mode_label(aaudio_performance_mode_t mode) {
  if (mode == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY) {
    return "FAST";
  }
  if (mode == AAUDIO_PERFORMANCE_MODE_POWER_SAVING) {
    return "PS";
  }
  return "NORMAL";
}

std::string format_mode_label(bool is_open, aaudio_sharing_mode_t sharing,
                              aaudio_performance_mode_t perf,
                              std::int32_t frames_per_burst,
                              std::int32_t buffer_size_frames) {
  if (!is_open) {
    return "未启用";
  }
  char buf[64]{};
  if (frames_per_burst > 0 && buffer_size_frames > 0) {
    const int bursts =
        std::max(1, (buffer_size_frames + frames_per_burst / 2) /
                        frames_per_burst);
    std::snprintf(buf, sizeof(buf), "%s %s %dx%df", sharing_mode_label(sharing),
                  perf_mode_label(perf), bursts, frames_per_burst);
  } else {
    std::snprintf(buf, sizeof(buf), "%s %s", sharing_mode_label(sharing),
                  perf_mode_label(perf));
  }
  return std::string(buf);
}

}  // namespace

AudioPlayer::~AudioPlayer() { close(); }

void AudioPlayer::set_transport_mode(bool is_lan) {
  is_lan_ = is_lan;
  ring_buffer_.set_transport_mode(is_lan);
}

bool AudioPlayer::open(std::uint32_t sample_rate_hz, std::uint8_t channels) {
  if (sample_rate_hz == 0 || channels == 0) {
    return false;
  }
  if (stream_ != nullptr && sample_rate_hz_ == sample_rate_hz &&
      channels_ == channels && !needs_reopen_.load(std::memory_order_acquire)) {
    return true;
  }
  close();

  auto try_open_stream = [&](aaudio_sharing_mode_t sharing_mode,
                             AAudioStream** out_stream) -> aaudio_result_t {
    AAudioStreamBuilder* builder = nullptr;
    aaudio_result_t res = AAudio_createStreamBuilder(&builder);
    if (res != AAUDIO_OK || builder == nullptr) {
      LOGE("AAudio_createStreamBuilder failed: %s",
           AAudio_convertResultToText(res));
      return res;
    }

    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSampleRate(builder,
                                      static_cast<std::int32_t>(sample_rate_hz));
    AAudioStreamBuilder_setChannelCount(builder,
                                        static_cast<std::int32_t>(channels));
    AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setSharingMode(builder, sharing_mode);
    AAudioStreamBuilder_setPerformanceMode(builder,
                                           AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
#if __ANDROID_API__ >= 28
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
#endif
    AAudioStreamBuilder_setDataCallback(builder, &AudioPlayer::data_callback,
                                        this);
    AAudioStreamBuilder_setErrorCallback(builder, &AudioPlayer::error_callback,
                                         this);

    res = AAudioStreamBuilder_openStream(builder, out_stream);
    AAudioStreamBuilder_delete(builder);
    return res;
  };

  AAudioStream* stream = nullptr;
  aaudio_result_t res =
      try_open_stream(AAUDIO_SHARING_MODE_EXCLUSIVE, &stream);
  if (res != AAUDIO_OK || stream == nullptr) {
    LOGW("AAudio EXCLUSIVE open failed (%s); falling back to SHARED",
         AAudio_convertResultToText(res));
    stream = nullptr;
    res = try_open_stream(AAUDIO_SHARING_MODE_SHARED, &stream);
  }
  if (res != AAUDIO_OK || stream == nullptr) {
    LOGE("AAudioStreamBuilder_openStream failed: %s",
         AAudio_convertResultToText(res));
    return false;
  }

  const std::int32_t frames_per_burst = AAudioStream_getFramesPerBurst(stream);
  const std::int32_t capacity =
      AAudioStream_getBufferCapacityInFrames(stream);
  if (frames_per_burst > 0 && capacity > 0) {
    const std::int32_t target = std::min(capacity, frames_per_burst * 2);
    const aaudio_result_t buf_res =
        AAudioStream_setBufferSizeInFrames(stream, target);
    if (buf_res < 0) {
      LOGW("AAudioStream_setBufferSizeInFrames(%d) failed: %s", target,
           AAudio_convertResultToText(buf_res));
    }
  }

  ring_buffer_.set_transport_mode(is_lan_);
  ring_buffer_.configure_format(sample_rate_hz, channels);
  needs_reopen_.store(false, std::memory_order_release);
  sample_rate_hz_ = sample_rate_hz;
  channels_ = channels;

  res = AAudioStream_requestStart(stream);
  if (res != AAUDIO_OK) {
    LOGE("AAudioStream_requestStart failed: %s",
         AAudio_convertResultToText(res));
    AAudioStream_close(stream);
    sample_rate_hz_ = 0;
    channels_ = 0;
    return false;
  }

  stream_ = stream;
  const aaudio_sharing_mode_t actual_sharing = AAudioStream_getSharingMode(stream);
  const aaudio_performance_mode_t actual_perf_mode =
      AAudioStream_getPerformanceMode(stream);
  actual_exclusive_ = (actual_sharing == AAUDIO_SHARING_MODE_EXCLUSIVE);
  actual_low_latency_ =
      (actual_perf_mode == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
  frames_per_burst_ = AAudioStream_getFramesPerBurst(stream);
  buffer_size_frames_ = AAudioStream_getBufferSizeInFrames(stream);
  buffer_capacity_frames_ = AAudioStream_getBufferCapacityInFrames(stream);
  actual_mode_ = format_mode_label(true, actual_sharing, actual_perf_mode,
                                   frames_per_burst_, buffer_size_frames_);

  LOGI("AAudio stream started %uHz %uch mode=%s burst=%d buf=%d cap=%d lan=%d",
       sample_rate_hz_, static_cast<unsigned>(channels_), actual_mode_.c_str(),
       frames_per_burst_, buffer_size_frames_, buffer_capacity_frames_,
       is_lan_ ? 1 : 0);
  return true;
}

AudioDiagnostics AudioPlayer::diagnostics() const {
  AudioDiagnostics diag{};
  diag.ring = ring_buffer_.diagnostics();
  diag.is_open = (stream_ != nullptr);
  if (diag.is_open) {
    diag.is_exclusive = actual_exclusive_;
    diag.is_low_latency = actual_low_latency_;
    diag.frames_per_burst = frames_per_burst_;
    diag.buffer_size_frames = buffer_size_frames_;
    diag.buffer_capacity_frames = buffer_capacity_frames_;
    diag.mode = actual_mode_;
  }
  return diag;
}

void AudioPlayer::push(const std::uint8_t* pcm_data, std::size_t byte_count) {
  if (pcm_data == nullptr || byte_count == 0) {
    return;
  }
  if (needs_reopen_.load(std::memory_order_acquire) && sample_rate_hz_ > 0 &&
      channels_ > 0) {
    (void)open(sample_rate_hz_, channels_);
  }
  if (stream_ == nullptr) {
    return;
  }
  (void)ring_buffer_.push(pcm_data, byte_count);
}

void AudioPlayer::reset_buffer() { ring_buffer_.reset(); }

void AudioPlayer::close() {
  if (stream_ != nullptr) {
    (void)AAudioStream_requestStop(stream_);
    (void)AAudioStream_close(stream_);
    stream_ = nullptr;
  }
  ring_buffer_.reset();
  sample_rate_hz_ = 0;
  channels_ = 0;
  actual_exclusive_ = false;
  actual_low_latency_ = false;
  frames_per_burst_ = 0;
  buffer_size_frames_ = 0;
  buffer_capacity_frames_ = 0;
  actual_mode_ = "未启用";
  needs_reopen_.store(false, std::memory_order_release);
}

aaudio_data_callback_result_t AudioPlayer::data_callback(
    AAudioStream*, void* user_data, void* audio_data,
    std::int32_t num_frames) {
  if (audio_data == nullptr || num_frames <= 0) {
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
  }
  auto* self = static_cast<AudioPlayer*>(user_data);
  if (self == nullptr || self->channels_ == 0) {
    return AAUDIO_CALLBACK_RESULT_STOP;
  }
  const std::size_t byte_count =
      static_cast<std::size_t>(num_frames) * self->channels_ * sizeof(std::int16_t);
  self->ring_buffer_.pop_or_silence(static_cast<std::uint8_t*>(audio_data),
                                    byte_count);
  return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void AudioPlayer::error_callback(AAudioStream*, void* user_data,
                                 aaudio_result_t error) {
  LOGW("AAudio stream error: %s", AAudio_convertResultToText(error));
  auto* self = static_cast<AudioPlayer*>(user_data);
  if (self != nullptr) {
    self->needs_reopen_.store(true, std::memory_order_release);
  }
}

}  // namespace deskmate::android
