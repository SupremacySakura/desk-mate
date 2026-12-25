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
#include <string_view>
#include <unordered_map>
#include <vector>

namespace deskmate::windows {

struct TouchBarLinkPolicy {
  bool allow_input{true};
  bool allow_clipboard_write{true};
  bool screen_locked{false};
  bool lan_silenced{false};
};

// Pure policy check enforced before executing any Touch Bar reverse action.
[[nodiscard]] bool is_touchbar_action_allowed(
    deskmate::protocol::TouchBarActionKind kind,
    const TouchBarLinkPolicy& policy) noexcept;

// Validates and normalizes album art URLs: upgrades http://*.music.126.net to
// https://, enforces HTTPS, and restricts host to the album-art allowlist
// (music.126.net, *.music.126.net, y.gtimg.cn). Returns empty if rejected.
[[nodiscard]] std::string validate_touchbar_cover_url(std::string_view url);

// Returns true when `albummid` matches ^[A-Za-z0-9_-]{1,64}$.
[[nodiscard]] bool is_valid_qq_album_mid(std::string_view albummid) noexcept;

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
  using ClipboardWriteCallback = std::function<void(const std::string& utf8)>;

  TouchBarCoordinator();
  ~TouchBarCoordinator();

  TouchBarCoordinator(const TouchBarCoordinator&) = delete;
  TouchBarCoordinator& operator=(const TouchBarCoordinator&) = delete;

  void set_spectrum_interest_callback(SpectrumInterestCallback cb);
  void set_clipboard_write_callback(ClipboardWriteCallback cb);

  void handle_incoming(std::uint64_t link_id,
                       const deskmate::protocol::ReceivedTouchBarMessage& msg,
                       const SendFn& send,
                       const TouchBarLinkPolicy& policy = {});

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
