#pragma once

#include "deskmate/protocol.hpp"
#include "deskmate/session.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace deskmate::windows {

// Coordinates Windows-side Touch Bar collectors (SMTC universal media watcher,
// multi-source synced lyrics, 64x64 album art + accent color, foreground app +
// IME + CoreAudio volume + CPU/RAM/Battery, and 16-band logarithmic FFT audio
// spectrum) as well as reverse TouchBarAction execution.
//
// Strictly subscription-driven: when no connected link has an active Touch Bar
// subscription, background SMTC/lyrics collectors idle with zero CPU cost and
// wants_audio_spectrum() returns false.
class TouchBarCoordinator {
 public:
  using SendFn = std::function<void(deskmate::protocol::ControlOpcode,
                                    std::vector<std::uint8_t>)>;
  using SpectrumInterestCallback = std::function<void()>;

  TouchBarCoordinator();
  ~TouchBarCoordinator();

  TouchBarCoordinator(const TouchBarCoordinator&) = delete;
  TouchBarCoordinator& operator=(const TouchBarCoordinator&) = delete;

  void set_spectrum_interest_callback(SpectrumInterestCallback cb);

  void handle_incoming(std::uint64_t link_id,
                       const deskmate::protocol::ReceivedTouchBarMessage& msg,
                       const SendFn& send);

  void tick(std::uint64_t link_id, const SendFn& send);

  void on_link_disconnected(std::uint64_t link_id);

  void stop();

  // True when at least one subscribed link requests kTbFeatSpectrum.
  [[nodiscard]] bool wants_audio_spectrum() const;

  // Ingest 48kHz stereo S16LE PCM from WASAPI loopback capture.
  void ingest_audio_pcm(const std::uint8_t* pcm_s16le, std::size_t byte_count);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace deskmate::windows
