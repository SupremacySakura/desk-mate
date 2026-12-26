#include "audio_player.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <hilog/log.h>

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x3210
#define LOG_TAG "DeskMateAudio"

namespace deskmate::device {
namespace {

std::string FormatModeLabel(bool is_open, bool latency_mode_fast,
                            std::int32_t callback_frames)
{
    if (!is_open) {
        return "未启用";
    }
    const char *mode = latency_mode_fast ? "FAST" : "NORMAL";
    char buf[48]{};
    if (callback_frames > 0) {
        std::snprintf(buf, sizeof(buf), "%s %df", mode, callback_frames);
    } else {
        std::snprintf(buf, sizeof(buf), "%s", mode);
    }
    return std::string(buf);
}

}  // namespace

AudioPlayer::~AudioPlayer()
{
    Close();
}

void AudioPlayer::SetTransportMode(bool is_lan)
{
    is_lan_ = is_lan;
    ring_buffer_.set_transport_mode(is_lan);
}

bool AudioPlayer::Open(std::uint32_t sample_rate_hz, std::uint8_t channels)
{
    if (sample_rate_hz == 0 || channels == 0) {
        return false;
    }
    if (renderer_ != nullptr && sample_rate_hz_ == sample_rate_hz &&
        channels_ == channels && !needs_restart_.load(std::memory_order_acquire)) {
        return true;
    }
    Close();

    OH_AudioStreamBuilder *builder = nullptr;
    OH_AudioStream_Result res =
        OH_AudioStreamBuilder_Create(&builder, AUDIOSTREAM_TYPE_RENDERER);
    if (res != AUDIOSTREAM_SUCCESS || builder == nullptr) {
        OH_LOG_ERROR(LOG_APP, "OH_AudioStreamBuilder_Create failed: %{public}d",
                     static_cast<int>(res));
        return false;
    }

    (void)OH_AudioStreamBuilder_SetSamplingRate(builder,
                                                static_cast<std::int32_t>(sample_rate_hz));
    (void)OH_AudioStreamBuilder_SetChannelCount(builder,
                                                static_cast<std::int32_t>(channels));
    (void)OH_AudioStreamBuilder_SetSampleFormat(builder, AUDIOSTREAM_SAMPLE_S16LE);
    (void)OH_AudioStreamBuilder_SetEncodingType(builder, AUDIOSTREAM_ENCODING_TYPE_RAW);
    (void)OH_AudioStreamBuilder_SetRendererInfo(builder, AUDIOSTREAM_USAGE_GAME);
    (void)OH_AudioStreamBuilder_SetLatencyMode(builder, AUDIOSTREAM_LATENCY_MODE_FAST);
    const std::int32_t requested_frame_size = std::max<std::int32_t>(
        64, static_cast<std::int32_t>(sample_rate_hz / 200U));
    const OH_AudioStream_Result frame_size_res =
        OH_AudioStreamBuilder_SetFrameSizeInCallback(builder, requested_frame_size);
    if (frame_size_res != AUDIOSTREAM_SUCCESS) {
        OH_LOG_WARN(LOG_APP,
                    "OH_AudioStreamBuilder_SetFrameSizeInCallback(%{public}d) returned %{public}d",
                    requested_frame_size, static_cast<int>(frame_size_res));
    }

    OH_AudioRenderer_Callbacks callbacks{};
    callbacks.OH_AudioRenderer_OnWriteData = &AudioPlayer::OnWriteData;
    callbacks.OH_AudioRenderer_OnInterruptEvent = &AudioPlayer::OnInterruptEvent;
    callbacks.OH_AudioRenderer_OnError = &AudioPlayer::OnError;
    (void)OH_AudioStreamBuilder_SetRendererCallback(builder, callbacks, this);

    OH_AudioRenderer *renderer = nullptr;
    res = OH_AudioStreamBuilder_GenerateRenderer(builder, &renderer);
    (void)OH_AudioStreamBuilder_Destroy(builder);
    if (res != AUDIOSTREAM_SUCCESS || renderer == nullptr) {
        OH_LOG_ERROR(LOG_APP, "OH_AudioStreamBuilder_GenerateRenderer failed: %{public}d",
                     static_cast<int>(res));
        return false;
    }

    OH_AudioStream_LatencyMode actual_mode = AUDIOSTREAM_LATENCY_MODE_NORMAL;
    const OH_AudioStream_Result mode_res =
        OH_AudioRenderer_GetLatencyMode(renderer, &actual_mode);
    const bool is_fast = (mode_res == AUDIOSTREAM_SUCCESS &&
                          actual_mode == AUDIOSTREAM_LATENCY_MODE_FAST);

    std::int32_t actual_frame_size = 0;
    const OH_AudioStream_Result actual_fs_res =
        OH_AudioRenderer_GetFrameSizeInCallback(renderer, &actual_frame_size);
    if (actual_fs_res != AUDIOSTREAM_SUCCESS) {
        actual_frame_size = 0;
    }

    ring_buffer_.set_transport_mode(is_lan_);
    ring_buffer_.configure_format(sample_rate_hz, channels);
    needs_restart_.store(false, std::memory_order_release);
    res = OH_AudioRenderer_Start(renderer);
    if (res != AUDIOSTREAM_SUCCESS) {
        OH_LOG_ERROR(LOG_APP, "OH_AudioRenderer_Start failed: %{public}d",
                     static_cast<int>(res));
        (void)OH_AudioRenderer_Release(renderer);
        return false;
    }

    renderer_ = renderer;
    sample_rate_hz_ = sample_rate_hz;
    channels_ = channels;
    latency_mode_fast_ = is_fast;
    callback_frames_ = actual_frame_size;
    OH_LOG_INFO(LOG_APP,
                "OHAudio renderer started %{public}uHz %{public}uch mode=%{public}s callbackFrames=%{public}d lan=%{public}d",
                sample_rate_hz_, static_cast<unsigned>(channels_),
                is_fast ? "FAST" : "NORMAL", actual_frame_size,
                is_lan_ ? 1 : 0);
    return true;
}

AudioDiagnostics AudioPlayer::Diagnostics() const
{
    AudioDiagnostics diag{};
    diag.ring = ring_buffer_.diagnostics();
    diag.is_open = (renderer_ != nullptr);
    if (diag.is_open) {
        diag.latency_mode_fast = latency_mode_fast_;
        diag.callback_frames = callback_frames_;
        diag.mode = FormatModeLabel(true, latency_mode_fast_, callback_frames_);
    }
    return diag;
}

void AudioPlayer::Push(const std::uint8_t *pcm_data, std::size_t byte_count)
{
    if (pcm_data == nullptr || byte_count == 0) {
        return;
    }
    if (needs_restart_.load(std::memory_order_acquire) && sample_rate_hz_ > 0 &&
        channels_ > 0) {
        (void)Open(sample_rate_hz_, channels_);
    }
    if (renderer_ == nullptr) {
        return;
    }
    (void)ring_buffer_.push(pcm_data, byte_count);
}

void AudioPlayer::ResetBuffer()
{
    ring_buffer_.reset();
}

void AudioPlayer::Close()
{
    if (renderer_ != nullptr) {
        (void)OH_AudioRenderer_Stop(renderer_);
        (void)OH_AudioRenderer_Release(renderer_);
        renderer_ = nullptr;
    }
    ring_buffer_.reset();
    sample_rate_hz_ = 0;
    channels_ = 0;
    latency_mode_fast_ = false;
    callback_frames_ = 0;
    needs_restart_.store(false, std::memory_order_release);
}

std::int32_t AudioPlayer::OnWriteData(OH_AudioRenderer *, void *user_data,
                                      void *buffer, std::int32_t length)
{
    if (buffer == nullptr || length <= 0) {
        return 0;
    }
    auto *self = static_cast<AudioPlayer *>(user_data);
    if (self == nullptr) {
        std::memset(buffer, 0, static_cast<std::size_t>(length));
        return 0;
    }
    self->ring_buffer_.pop_or_silence(static_cast<std::uint8_t *>(buffer),
                                      static_cast<std::size_t>(length));
    return 0;
}

std::int32_t AudioPlayer::OnInterruptEvent(OH_AudioRenderer *, void *user_data,
                                           OH_AudioInterrupt_ForceType,
                                           OH_AudioInterrupt_Hint hint)
{
    auto *self = static_cast<AudioPlayer *>(user_data);
    if (self == nullptr) {
        return 0;
    }
    if (hint == AUDIOSTREAM_INTERRUPT_HINT_PAUSE ||
        hint == AUDIOSTREAM_INTERRUPT_HINT_STOP) {
        self->ring_buffer_.request_reset();
    } else if (hint == AUDIOSTREAM_INTERRUPT_HINT_RESUME) {
        self->needs_restart_.store(true, std::memory_order_release);
    }
    return 0;
}

std::int32_t AudioPlayer::OnError(OH_AudioRenderer *, void *user_data,
                                  OH_AudioStream_Result error)
{
    auto *self = static_cast<AudioPlayer *>(user_data);
    OH_LOG_WARN(LOG_APP, "OHAudio renderer error=%{public}d",
                static_cast<int>(error));
    if (self != nullptr) {
        self->needs_restart_.store(true, std::memory_order_release);
    }
    return 0;
}

}  // namespace deskmate::device
