#pragma once

#include "deskmate/protocol_core.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace deskmate::protocol {

[[nodiscard]] inline bool is_touch_bar_opcode(ControlOpcode opcode) noexcept {
  const auto raw = static_cast<std::uint8_t>(opcode);
  return raw >= static_cast<std::uint8_t>(ControlOpcode::TouchBarSubscribe) &&
         raw <= static_cast<std::uint8_t>(ControlOpcode::TouchBarAppList);
}

inline constexpr std::uint8_t kTouchBarEncodingVersion = 1;
inline constexpr std::uint8_t kTouchBarFlagAck = 0x01;
inline constexpr std::uint8_t kTouchBarFlagPreferSub = 0x02;
inline constexpr std::uint8_t kTouchBarFlagPreferWords = 0x04;

inline constexpr std::uint16_t kTbFeatSystemState = 0x0001;
inline constexpr std::uint16_t kTbFeatMediaState = 0x0002;
inline constexpr std::uint16_t kTbFeatLyrics = 0x0004;
inline constexpr std::uint16_t kTbFeatMediaArt = 0x0008;
inline constexpr std::uint16_t kTbFeatSpectrum = 0x0010;
inline constexpr std::uint16_t kTbFeatAppList = 0x0020;

struct TouchBarSubscribeMessage {
  std::uint8_t flags{};
  std::uint16_t feature_mask{};
  std::uint8_t spectrum_hz{24};
  std::uint8_t spectrum_bands{16};
  std::uint8_t art_max_px{64};
  std::uint8_t system_stats_hz{1};

  friend bool operator==(const TouchBarSubscribeMessage&,
                         const TouchBarSubscribeMessage&) = default;
};

enum class TouchBarAppCategory : std::uint8_t {
  General = 0,
  Ide = 1,
  Browser = 2,
  Terminal = 3,
  Media = 4,
  Design = 5,
  Office = 6,
  Chat = 7,
};

enum class TouchBarImeMode : std::uint8_t {
  Unknown = 0,
  Ascii = 1,
  Zh = 2,
  Ja = 3,
  Ko = 4,
  Other = 5,
};

inline constexpr std::uint16_t kTbSysFlagMuted = 0x0001;
inline constexpr std::uint16_t kTbSysFlagCharging = 0x0002;
inline constexpr std::uint16_t kTbSysFlagCapsLock = 0x0004;
inline constexpr std::uint16_t kTbSysFlagBatteryValid = 0x0008;
inline constexpr std::uint16_t kTbSysFlagBrightnessValid = 0x0010;
inline constexpr std::uint16_t kTbSysFlagVolumeValid = 0x0020;
inline constexpr std::uint8_t kTbPercentUnknown = 0xFF;

struct TouchBarSystemStateMessage {
  TouchBarAppCategory app_category{TouchBarAppCategory::General};
  std::uint16_t state_flags{};
  std::uint8_t volume_pct{kTbPercentUnknown};
  std::uint8_t brightness_pct{kTbPercentUnknown};
  std::uint8_t cpu_pct{};
  std::uint8_t mem_pct{};
  std::uint8_t battery_pct{kTbPercentUnknown};
  TouchBarImeMode ime_mode{TouchBarImeMode::Unknown};
  std::uint64_t host_epoch_ms{};
  std::string app_id;
  std::string app_name;
  std::string ime_label;

  friend bool operator==(const TouchBarSystemStateMessage&,
                         const TouchBarSystemStateMessage&) = default;
};

enum class TouchBarPlaybackState : std::uint8_t {
  Stopped = 0,
  Playing = 1,
  Paused = 2,
  Buffering = 3,
};

inline constexpr std::uint16_t kTbMediaFlagHasLyrics = 0x0001;
inline constexpr std::uint16_t kTbMediaFlagHasArt = 0x0002;
inline constexpr std::uint16_t kTbMediaFlagCanSeek = 0x0004;
inline constexpr std::uint16_t kTbMediaFlagCanNext = 0x0008;
inline constexpr std::uint16_t kTbMediaFlagCanPrev = 0x0010;
inline constexpr std::uint16_t kTbMediaFlagIsLiveStream = 0x0020;

struct TouchBarMediaStateMessage {
  TouchBarPlaybackState playback_state{TouchBarPlaybackState::Stopped};
  std::uint16_t media_flags{};
  std::uint32_t track_id{};
  std::uint32_t duration_ms{};
  std::uint32_t position_ms{};
  std::uint16_t playback_rate_x1000{};
  std::uint64_t anchor_host_us{};
  std::string title;
  std::string artist;
  std::string album;
  std::string source_app;

  friend bool operator==(const TouchBarMediaStateMessage&,
                         const TouchBarMediaStateMessage&) = default;
};

inline constexpr std::uint8_t kTbLyricFlagHasWordTiming = 0x01;
inline constexpr std::uint8_t kTbLyricFlagIsInstrumental = 0x02;
inline constexpr std::uint8_t kTbLyricFlagIsPlainFallback = 0x04;
inline constexpr std::size_t kTbMaxLyricWordSpans = 128;

struct TouchBarLyricWordSpan {
  std::uint16_t offset_ms{};
  std::uint8_t duration_x10_ms{};
  std::uint8_t utf8_byte_len{};

  friend bool operator==(const TouchBarLyricWordSpan&,
                         const TouchBarLyricWordSpan&) = default;
};

struct TouchBarLyricStateMessage {
  std::uint8_t lyric_flags{};
  std::uint32_t track_id{};
  std::uint32_t line_index{};
  std::uint32_t line_start_ms{};
  std::uint32_t line_end_ms{};
  std::string text;
  std::string sub_text;
  std::string next_text;
  std::vector<TouchBarLyricWordSpan> word_spans;

  friend bool operator==(const TouchBarLyricStateMessage&,
                         const TouchBarLyricStateMessage&) = default;
};

enum class TouchBarArtFormat : std::uint8_t {
  WebP = 1,
  Jpeg = 2,
  Png = 3,
};

inline constexpr std::size_t kTbMaxMediaArtBytes = 3800;

struct TouchBarMediaArtMessage {
  TouchBarArtFormat image_format{TouchBarArtFormat::Jpeg};
  std::uint16_t width{};
  std::uint16_t height{};
  std::uint8_t accent_r{};
  std::uint8_t accent_g{};
  std::uint8_t accent_b{};
  std::uint32_t track_id{};
  std::vector<std::uint8_t> image_bytes;

  friend bool operator==(const TouchBarMediaArtMessage&,
                         const TouchBarMediaArtMessage&) = default;
};

inline constexpr std::uint8_t kTbSpectrumFlagSilent = 0x01;
inline constexpr std::size_t kTbMaxSpectrumBands = 32;

struct TouchBarSpectrumMessage {
  std::uint8_t peak_level{};
  std::uint8_t flags{};
  std::uint32_t frame_seq{};
  std::vector<std::uint8_t> bands;

  friend bool operator==(const TouchBarSpectrumMessage&,
                         const TouchBarSpectrumMessage&) = default;
};

enum class TouchBarActionKind : std::uint8_t {
  SetVolumeAbsolute = 1,
  SetBrightnessAbsolute = 2,
  ToggleMute = 3,
  MediaPlayPause = 4,
  MediaNext = 5,
  MediaPrev = 6,
  MediaSeekMs = 7,
  CopyTextToClipboard = 8,
  SwitchInputMethod = 9,
  LockScreen = 10,
  TriggerScreenshot = 11,
  ActivateApp = 12,
};

inline constexpr std::size_t kTbMaxActionPayloadBytes = 1024;

struct TouchBarActionMessage {
  TouchBarActionKind action_kind{TouchBarActionKind::ToggleMute};
  std::uint16_t flags{};
  std::int32_t param_i32{};
  std::string payload;

  friend bool operator==(const TouchBarActionMessage&,
                         const TouchBarActionMessage&) = default;
};

inline constexpr std::size_t kTbMaxAppListEntries = 12;
inline constexpr std::uint8_t kTbAppFlagActive = 0x01;
inline constexpr std::uint8_t kTbAppFlagHasBadge = 0x02;

struct TouchBarAppEntry {
  std::uint8_t flags{};
  std::uint8_t badge_count{};
  std::string app_id;
  std::string name;

  friend bool operator==(const TouchBarAppEntry&,
                         const TouchBarAppEntry&) = default;
};

struct TouchBarAppListMessage {
  std::vector<TouchBarAppEntry> apps;

  friend bool operator==(const TouchBarAppListMessage&,
                         const TouchBarAppListMessage&) = default;
};

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_subscribe(
    const TouchBarSubscribeMessage& message);
[[nodiscard]] Result<TouchBarSubscribeMessage> decode_touch_bar_subscribe(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_system_state(
    const TouchBarSystemStateMessage& message);
[[nodiscard]] Result<TouchBarSystemStateMessage> decode_touch_bar_system_state(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_media_state(
    const TouchBarMediaStateMessage& message);
[[nodiscard]] Result<TouchBarMediaStateMessage> decode_touch_bar_media_state(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_lyric_state(
    const TouchBarLyricStateMessage& message);
[[nodiscard]] Result<TouchBarLyricStateMessage> decode_touch_bar_lyric_state(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_media_art(
    const TouchBarMediaArtMessage& message);
[[nodiscard]] Result<TouchBarMediaArtMessage> decode_touch_bar_media_art(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_spectrum(
    const TouchBarSpectrumMessage& message);
[[nodiscard]] Result<TouchBarSpectrumMessage> decode_touch_bar_spectrum(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_action(
    const TouchBarActionMessage& message);
[[nodiscard]] Result<TouchBarActionMessage> decode_touch_bar_action(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_app_list(
    const TouchBarAppListMessage& message);
[[nodiscard]] Result<TouchBarAppListMessage> decode_touch_bar_app_list(
    std::span<const std::uint8_t> body);

}  // namespace deskmate::protocol
