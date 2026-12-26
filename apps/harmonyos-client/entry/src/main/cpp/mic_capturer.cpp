#include "mic_capturer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <hilog/log.h>

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0x3210
#define LOG_TAG "DeskMateMic"

namespace deskmate::device {

MicCapturer::~MicCapturer()
{
    Close();
}

bool MicCapturer::Open(std::uint32_t sample_rate_hz, std::uint8_t channels,
                       bool aec_ns_enabled, PcmCallback callback)
{
    if (sample_rate_hz == 0 || channels == 0 || !callback) {
        return false;
    }
    Close();

    OH_AudioStreamBuilder *builder = nullptr;
    OH_AudioStream_Result res =
        OH_AudioStreamBuilder_Create(&builder, AUDIOSTREAM_TYPE_CAPTURER);
    if (res != AUDIOSTREAM_SUCCESS || builder == nullptr) {
        OH_LOG_ERROR(LOG_APP, "OH_AudioStreamBuilder_Create(CAPTURER) failed: %{public}d",
                     static_cast<int>(res));
        return false;
    }

    (void)OH_AudioStreamBuilder_SetSamplingRate(builder,
                                                static_cast<std::int32_t>(sample_rate_hz));
    (void)OH_AudioStreamBuilder_SetChannelCount(builder,
                                                static_cast<std::int32_t>(channels));
    (void)OH_AudioStreamBuilder_SetSampleFormat(builder, AUDIOSTREAM_SAMPLE_S16LE);
    (void)OH_AudioStreamBuilder_SetEncodingType(builder, AUDIOSTREAM_ENCODING_TYPE_RAW);
    // Use VOICE_COMMUNICATION when AEC/NS is requested, or raw MIC when disabled.
    const OH_AudioStream_SourceType source_type =
        aec_ns_enabled ? AUDIOSTREAM_SOURCE_TYPE_VOICE_COMMUNICATION
                       : AUDIOSTREAM_SOURCE_TYPE_MIC;
    const OH_AudioStream_Result src_res =
        OH_AudioStreamBuilder_SetCapturerInfo(builder, source_type);
    const bool effective_aec_ns =
        aec_ns_enabled && (src_res == AUDIOSTREAM_SUCCESS);
    aec_ns_enabled_ = effective_aec_ns;
    (void)OH_AudioStreamBuilder_SetLatencyMode(builder, AUDIOSTREAM_LATENCY_MODE_FAST);

    OH_AudioCapturer_Callbacks callbacks{};
    callbacks.OH_AudioCapturer_OnReadData = &MicCapturer::OnReadData;
    callbacks.OH_AudioCapturer_OnInterruptEvent = &MicCapturer::OnInterruptEvent;
    callbacks.OH_AudioCapturer_OnError = &MicCapturer::OnError;
    (void)OH_AudioStreamBuilder_SetCapturerCallback(builder, callbacks, this);

    // 20 ms chunks: 48000 Hz * 1 ch * 2 bytes * 0.02s = 1920 bytes (fits within 4096B payload).
    const std::size_t frame_bytes = static_cast<std::size_t>(channels) * sizeof(std::int16_t);
    chunk_bytes_ = std::max<std::size_t>(
        frame_bytes,
        (static_cast<std::size_t>(sample_rate_hz) / 50U) * frame_bytes);
    if (chunk_bytes_ > 3840U) {
        chunk_bytes_ = 3840U - (3840U % frame_bytes);
    }
    accum_.clear();
    accum_.reserve(chunk_bytes_ * 2U);
    callback_ = std::move(callback);
    sample_rate_hz_ = sample_rate_hz;
    channels_ = channels;

    OH_AudioCapturer *capturer = nullptr;
    res = OH_AudioStreamBuilder_GenerateCapturer(builder, &capturer);
    (void)OH_AudioStreamBuilder_Destroy(builder);
    if (res != AUDIOSTREAM_SUCCESS || capturer == nullptr) {
        OH_LOG_ERROR(LOG_APP, "OH_AudioStreamBuilder_GenerateCapturer failed: %{public}d",
                     static_cast<int>(res));
        callback_ = nullptr;
        aec_ns_enabled_ = false;
        return false;
    }

    res = OH_AudioCapturer_Start(capturer);
    if (res != AUDIOSTREAM_SUCCESS) {
        OH_LOG_ERROR(LOG_APP, "OH_AudioCapturer_Start failed: %{public}d",
                     static_cast<int>(res));
        (void)OH_AudioCapturer_Release(capturer);
        callback_ = nullptr;
        aec_ns_enabled_ = false;
        return false;
    }

    capturer_ = capturer;
    OH_LOG_INFO(LOG_APP, "OHAudio capturer started %{public}uHz %{public}uch aec=%{public}d",
                sample_rate_hz_, static_cast<unsigned>(channels_),
                aec_ns_enabled_ ? 1 : 0);
    return true;
}

void MicCapturer::StoreRmsLevel(float level) noexcept
{
    const float clamped = std::isfinite(level)
                              ? std::clamp(level, 0.0f, 1.0f)
                              : 0.0f;
    rms_level_.store(clamped, std::memory_order_release);
    std::atomic<float> *sink = rms_sink_.load(std::memory_order_acquire);
    if (sink != nullptr) {
        sink->store(clamped, std::memory_order_release);
    }
}

void MicCapturer::SetMuted(bool muted)
{
    muted_.store(muted, std::memory_order_release);
    if (muted) {
        StoreRmsLevel(0.0f);
    }
}

void MicCapturer::Close()
{
    if (capturer_ != nullptr) {
        (void)OH_AudioCapturer_Stop(capturer_);
        (void)OH_AudioCapturer_Release(capturer_);
        capturer_ = nullptr;
    }
    accum_.clear();
    callback_ = nullptr;
    aec_ns_enabled_ = false;
    muted_.store(false, std::memory_order_release);
    reset_accum_.store(false, std::memory_order_release);
    StoreRmsLevel(0.0f);
}

std::int32_t MicCapturer::OnReadData(OH_AudioCapturer *, void *user_data,
                                     void *buffer, std::int32_t length)
{
    if (buffer == nullptr || length <= 0) {
        return 0;
    }
    auto *self = static_cast<MicCapturer *>(user_data);
    if (self == nullptr || !self->callback_) {
        return 0;
    }
    if (self->reset_accum_.exchange(false, std::memory_order_acq_rel)) {
        self->accum_.clear();
    }
    if (self->muted_.load(std::memory_order_acquire)) {
        self->accum_.clear();
        self->StoreRmsLevel(0.0f);
        return 0;
    }

    const std::size_t sample_count =
        static_cast<std::size_t>(length) / sizeof(std::int16_t);
    if (sample_count > 0) {
        const auto *bytes_pcm = static_cast<const std::uint8_t *>(buffer);
        double sum_sq = 0.0;
        for (std::size_t i = 0; i < sample_count; ++i) {
            std::int16_t s = 0;
            std::memcpy(&s, bytes_pcm + i * sizeof(std::int16_t), sizeof(s));
            const double norm = static_cast<double>(s) / 32768.0;
            sum_sq += norm * norm;
        }
        const float rms = static_cast<float>(std::sqrt(sum_sq / static_cast<double>(sample_count)));
        // Scale gently so conversational speech fills ~0.35..0.90 on the UI meter.
        self->StoreRmsLevel(std::clamp(rms * 3.2f, 0.0f, 1.0f));
    }

    const auto *bytes = static_cast<const std::uint8_t *>(buffer);
    std::size_t remaining = static_cast<std::size_t>(length);
    std::size_t offset = 0;

    if (!self->accum_.empty()) {
        const std::size_t need = self->chunk_bytes_ - self->accum_.size();
        const std::size_t take = std::min(need, remaining);
        self->accum_.insert(self->accum_.end(), bytes, bytes + take);
        offset += take;
        remaining -= take;
        if (self->accum_.size() == self->chunk_bytes_) {
            self->callback_(self->accum_.data(), self->accum_.size(),
                            self->sample_rate_hz_, self->channels_);
            self->accum_.clear();
        }
    }

    while (remaining >= self->chunk_bytes_) {
        self->callback_(bytes + offset, self->chunk_bytes_,
                        self->sample_rate_hz_, self->channels_);
        offset += self->chunk_bytes_;
        remaining -= self->chunk_bytes_;
    }

    if (remaining > 0) {
        self->accum_.insert(self->accum_.end(), bytes + offset,
                            bytes + offset + remaining);
    }
    return 0;
}

std::int32_t MicCapturer::OnInterruptEvent(OH_AudioCapturer *, void *user_data,
                                           OH_AudioInterrupt_ForceType,
                                           OH_AudioInterrupt_Hint hint)
{
    auto *self = static_cast<MicCapturer *>(user_data);
    if (self == nullptr) {
        return 0;
    }
    if (hint == AUDIOSTREAM_INTERRUPT_HINT_PAUSE ||
        hint == AUDIOSTREAM_INTERRUPT_HINT_STOP) {
        self->reset_accum_.store(true, std::memory_order_release);
    }
    return 0;
}

std::int32_t MicCapturer::OnError(OH_AudioCapturer *, void *,
                                  OH_AudioStream_Result error)
{
    OH_LOG_WARN(LOG_APP, "OHAudio capturer error=%{public}d",
                static_cast<int>(error));
    return 0;
}

}  // namespace deskmate::device
