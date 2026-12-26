#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>
#include <ohaudio/native_audiocapturer.h>
#include <ohaudio/native_audiostreambuilder.h>

namespace deskmate::device {

class MicCapturer {
public:
    using PcmCallback = std::function<void(const std::uint8_t *pcm_data,
                                           std::size_t byte_count,
                                           std::uint32_t sample_rate_hz,
                                           std::uint8_t channels)>;

    MicCapturer() = default;
    ~MicCapturer();

    MicCapturer(const MicCapturer &) = delete;
    MicCapturer &operator=(const MicCapturer &) = delete;

    bool Open(std::uint32_t sample_rate_hz, std::uint8_t channels,
              bool aec_ns_enabled, PcmCallback callback);
    void Close();

    void SetMuted(bool muted);
    void SetRmsSink(std::atomic<float> *sink) noexcept
    {
        rms_sink_.store(sink, std::memory_order_release);
    }
    [[nodiscard]] bool IsMuted() const { return muted_.load(std::memory_order_acquire); }
    [[nodiscard]] float RmsLevel() const noexcept
    {
        return rms_level_.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool IsOpen() const { return capturer_ != nullptr; }
    [[nodiscard]] bool aec_ns_enabled() const { return aec_ns_enabled_; }
    [[nodiscard]] std::uint32_t sample_rate_hz() const { return sample_rate_hz_; }
    [[nodiscard]] std::uint8_t channels() const { return channels_; }

private:
    void StoreRmsLevel(float level) noexcept;
    static std::int32_t OnReadData(OH_AudioCapturer *capturer, void *user_data,
                                   void *buffer, std::int32_t length);
    static std::int32_t OnInterruptEvent(OH_AudioCapturer *capturer,
                                         void *user_data,
                                         OH_AudioInterrupt_ForceType type,
                                         OH_AudioInterrupt_Hint hint);
    static std::int32_t OnError(OH_AudioCapturer *capturer, void *user_data,
                                OH_AudioStream_Result error);

    OH_AudioCapturer *capturer_ = nullptr;
    std::uint32_t sample_rate_hz_ = 48000;
    std::uint8_t channels_ = 1;
    std::size_t chunk_bytes_ = 1920;  // 20ms @ 48kHz mono S16LE
    bool aec_ns_enabled_ = false;
    std::atomic<bool> muted_{false};
    std::atomic<bool> reset_accum_{false};
    std::atomic<float> rms_level_{0.0f};
    std::atomic<std::atomic<float> *> rms_sink_{nullptr};
    PcmCallback callback_;
    std::vector<std::uint8_t> accum_;
};

}  // namespace deskmate::device
