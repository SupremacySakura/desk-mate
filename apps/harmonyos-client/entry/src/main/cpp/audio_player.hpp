#pragma once

#include "deskmate/platform/audio_ring_buffer.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <ohaudio/native_audiorenderer.h>
#include <ohaudio/native_audiostreambuilder.h>
#include <string>

namespace deskmate::device {

struct AudioDiagnostics {
    deskmate::platform::AudioRingDiagnostics ring{};
    bool is_open{false};
    bool latency_mode_fast{false};
    std::int32_t callback_frames{0};
    std::string mode{"未启用"};
};

class AudioPlayer {
public:
    AudioPlayer() = default;
    ~AudioPlayer();

    AudioPlayer(const AudioPlayer &) = delete;
    AudioPlayer &operator=(const AudioPlayer &) = delete;

    bool Open(std::uint32_t sample_rate_hz, std::uint8_t channels);
    void SetTransportMode(bool is_lan);
    void Push(const std::uint8_t *pcm_data, std::size_t byte_count);
    void ResetBuffer();
    void Close();

    [[nodiscard]] bool IsOpen() const { return renderer_ != nullptr; }
    [[nodiscard]] std::uint32_t sample_rate_hz() const { return sample_rate_hz_; }
    [[nodiscard]] std::uint8_t channels() const { return channels_; }
    [[nodiscard]] AudioDiagnostics Diagnostics() const;

private:
    static std::int32_t OnWriteData(OH_AudioRenderer *renderer, void *user_data,
                                    void *buffer, std::int32_t length);
    static std::int32_t OnInterruptEvent(OH_AudioRenderer *renderer,
                                         void *user_data,
                                         OH_AudioInterrupt_ForceType type,
                                         OH_AudioInterrupt_Hint hint);
    static std::int32_t OnError(OH_AudioRenderer *renderer, void *user_data,
                                OH_AudioStream_Result error);

    OH_AudioRenderer *renderer_ = nullptr;
    std::uint32_t sample_rate_hz_ = 0;
    std::uint8_t channels_ = 0;
    bool is_lan_ = false;
    bool latency_mode_fast_ = false;
    std::int32_t callback_frames_ = 0;
    std::atomic<bool> needs_restart_{false};
    deskmate::platform::AudioPcmRingBuffer ring_buffer_;
};

}  // namespace deskmate::device
