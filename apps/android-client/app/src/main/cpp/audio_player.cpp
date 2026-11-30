#include "audio_player.hpp"

#include <android/log.h>

#include <cstring>

#define LOG_TAG "DeskMateAudio"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace deskmate::android {

AudioPlayer::~AudioPlayer() { close(); }

bool AudioPlayer::open(std::uint32_t sample_rate_hz, std::uint8_t channels) {
  if (sample_rate_hz == 0 || channels == 0) {
    return false;
  }
  if (stream_ != nullptr && sample_rate_hz_ == sample_rate_hz &&
      channels_ == channels && !needs_reopen_.load(std::memory_order_acquire)) {
    return true;
  }
  close();

  AAudioStreamBuilder* builder = nullptr;
  aaudio_result_t res = AAudio_createStreamBuilder(&builder);
  if (res != AAUDIO_OK || builder == nullptr) {
    LOGE("AAudio_createStreamBuilder failed: %s", AAudio_convertResultToText(res));
    return false;
  }

  AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
  AAudioStreamBuilder_setSampleRate(builder,
                                    static_cast<std::int32_t>(sample_rate_hz));
  AAudioStreamBuilder_setChannelCount(builder,
                                      static_cast<std::int32_t>(channels));
  AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
  AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
  AAudioStreamBuilder_setPerformanceMode(builder,
                                         AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
#if __ANDROID_API__ >= 28
  AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_MEDIA);
#endif
  AAudioStreamBuilder_setDataCallback(builder, &AudioPlayer::data_callback,
                                      this);
  AAudioStreamBuilder_setErrorCallback(builder, &AudioPlayer::error_callback,
                                       this);

  AAudioStream* stream = nullptr;
  res = AAudioStreamBuilder_openStream(builder, &stream);
  AAudioStreamBuilder_delete(builder);
  if (res != AAUDIO_OK || stream == nullptr) {
    LOGE("AAudioStreamBuilder_openStream failed: %s",
         AAudio_convertResultToText(res));
    return false;
  }

  ring_buffer_.reset();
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
  LOGI("AAudio stream started %uHz %uch", sample_rate_hz_,
       static_cast<unsigned>(channels_));
  return true;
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
