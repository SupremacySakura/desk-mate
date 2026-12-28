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


namespace detail {
[[nodiscard]] inline DmTouchBarSubscribeMessage to_c_tbs(
    const TouchBarSubscribeMessage& m) noexcept {
  return DmTouchBarSubscribeMessage{m.flags, m.feature_mask, m.spectrum_hz,
                                    m.spectrum_bands, m.art_max_px,
                                    m.system_stats_hz};
}
[[nodiscard]] inline TouchBarSubscribeMessage from_c_tbs(
    const DmTouchBarSubscribeMessage& m) noexcept {
  return TouchBarSubscribeMessage{m.flags, m.feature_mask, m.spectrum_hz,
                                  m.spectrum_bands, m.art_max_px,
                                  m.system_stats_hz};
}
[[nodiscard]] inline DmTouchBarSystemStateMessage to_c_tbsys(
    const TouchBarSystemStateMessage& m) noexcept {
  return DmTouchBarSystemStateMessage{
      static_cast<std::uint8_t>(m.app_category), m.state_flags, m.volume_pct,
      m.brightness_pct, m.cpu_pct, m.mem_pct, m.battery_pct,
      static_cast<std::uint8_t>(m.ime_mode), m.host_epoch_ms,
      cabi_detail::to_slice(m.app_id), cabi_detail::to_slice(m.app_name),
      cabi_detail::to_slice(m.ime_label)};
}
[[nodiscard]] inline TouchBarSystemStateMessage from_c_tbsys(
    const DmTouchBarSystemStateMessage* m) {
  return TouchBarSystemStateMessage{
      static_cast<TouchBarAppCategory>(m->app_category),
      m->state_flags, m->volume_pct, m->brightness_pct, m->cpu_pct, m->mem_pct,
      m->battery_pct, static_cast<TouchBarImeMode>(m->ime_mode), m->host_epoch_ms,
      cabi_detail::to_string(m->app_id), cabi_detail::to_string(m->app_name),
      cabi_detail::to_string(m->ime_label)};
}
[[nodiscard]] inline DmTouchBarMediaStateMessage to_c_tbm(
    const TouchBarMediaStateMessage& m) noexcept {
  return DmTouchBarMediaStateMessage{
      static_cast<std::uint8_t>(m.playback_state), m.media_flags, m.track_id,
      m.duration_ms, m.position_ms, m.playback_rate_x1000, m.anchor_host_us,
      cabi_detail::to_slice(m.title), cabi_detail::to_slice(m.artist),
      cabi_detail::to_slice(m.album), cabi_detail::to_slice(m.source_app)};
}
[[nodiscard]] inline TouchBarMediaStateMessage from_c_tbm(
    const DmTouchBarMediaStateMessage* m) {
  return TouchBarMediaStateMessage{
      static_cast<TouchBarPlaybackState>(m->playback_state), m->media_flags,
      m->track_id, m->duration_ms, m->position_ms, m->playback_rate_x1000,
      m->anchor_host_us, cabi_detail::to_string(m->title),
      cabi_detail::to_string(m->artist), cabi_detail::to_string(m->album),
      cabi_detail::to_string(m->source_app)};
}
[[nodiscard]] inline TouchBarLyricStateMessage from_c_tbl(
    const DmTouchBarLyricStateMessage* m) {
  TouchBarLyricStateMessage out{
      m->lyric_flags, m->track_id, m->line_index, m->line_start_ms,
      m->line_end_ms, cabi_detail::to_string(m->text),
      cabi_detail::to_string(m->sub_text), cabi_detail::to_string(m->next_text),
      {}};
  if (m->word_spans != nullptr && m->word_spans_len > 0) {
    out.word_spans.reserve(m->word_spans_len);
    for (std::size_t i = 0; i < m->word_spans_len; ++i) {
      const auto& w = m->word_spans[i];
      out.word_spans.push_back(TouchBarLyricWordSpan{
          w.offset_ms, w.duration_x10_ms, w.utf8_byte_len});
    }
  }
  return out;
}
[[nodiscard]] inline DmTouchBarMediaArtMessage to_c_tba(
    const TouchBarMediaArtMessage& m) noexcept {
  return DmTouchBarMediaArtMessage{
      static_cast<std::uint8_t>(m.image_format), m.width, m.height, m.accent_r,
      m.accent_g, m.accent_b, m.track_id, cabi_detail::to_slice(m.image_bytes)};
}
[[nodiscard]] inline TouchBarMediaArtMessage from_c_tba(
    const DmTouchBarMediaArtMessage* m) {
  return TouchBarMediaArtMessage{
      static_cast<TouchBarArtFormat>(m->image_format), m->width, m->height,
      m->accent_r, m->accent_g, m->accent_b, m->track_id,
      cabi_detail::to_vector(m->image_bytes)};
}
[[nodiscard]] inline DmTouchBarSpectrumMessage to_c_tbsp(
    const TouchBarSpectrumMessage& m) noexcept {
  return DmTouchBarSpectrumMessage{
      m.peak_level, m.flags, m.frame_seq, cabi_detail::to_slice(m.bands)};
}
[[nodiscard]] inline TouchBarSpectrumMessage from_c_tbsp(
    const DmTouchBarSpectrumMessage* m) {
  return TouchBarSpectrumMessage{
      m->peak_level, m->flags, m->frame_seq, cabi_detail::to_vector(m->bands)};
}
[[nodiscard]] inline DmTouchBarActionMessage to_c_tbact(
    const TouchBarActionMessage& m) noexcept {
  return DmTouchBarActionMessage{
      static_cast<std::uint8_t>(m.action_kind), m.flags, m.param_i32,
      cabi_detail::to_slice(m.payload)};
}
[[nodiscard]] inline TouchBarActionMessage from_c_tbact(
    const DmTouchBarActionMessage* m) {
  return TouchBarActionMessage{
      static_cast<TouchBarActionKind>(m->action_kind), m->flags, m->param_i32,
      cabi_detail::to_string(m->payload)};
}
}  // namespace detail

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_subscribe(const TouchBarSubscribeMessage& m)  {
  const DmTouchBarSubscribeMessage c = detail::to_c_tbs(m);
  return detail::encode_bytes(dm_proto_encode_touch_bar_subscribe, &c);
}

[[nodiscard]] inline Result<TouchBarSubscribeMessage>
decode_touch_bar_subscribe(std::span<const std::uint8_t> body)  {
  return detail::decode_value<TouchBarSubscribeMessage, DmTouchBarSubscribeMessage>(
      body, dm_proto_decode_touch_bar_subscribe,
      detail::from_c_tbs);
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_system_state(const TouchBarSystemStateMessage& m)  {
  const DmTouchBarSystemStateMessage c = detail::to_c_tbsys(m);
  return detail::encode_bytes(dm_proto_encode_touch_bar_system_state, &c);
}

[[nodiscard]] inline Result<TouchBarSystemStateMessage>
decode_touch_bar_system_state(std::span<const std::uint8_t> body)  {
  return detail::decode_cb<TouchBarSystemStateMessage, DmTouchBarSystemStateMessage, detail::from_c_tbsys>(
      body, dm_proto_decode_touch_bar_system_state);
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_media_state(const TouchBarMediaStateMessage& m)  {
  const DmTouchBarMediaStateMessage c = detail::to_c_tbm(m);
  return detail::encode_bytes(dm_proto_encode_touch_bar_media_state, &c);
}

[[nodiscard]] inline Result<TouchBarMediaStateMessage>
decode_touch_bar_media_state(std::span<const std::uint8_t> body)  {
  return detail::decode_cb<TouchBarMediaStateMessage, DmTouchBarMediaStateMessage, detail::from_c_tbm>(
      body, dm_proto_decode_touch_bar_media_state);
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_lyric_state(const TouchBarLyricStateMessage& m)  {
  std::vector<DmTouchBarLyricWordSpan> spans;
  spans.reserve(m.word_spans.size());
  for (const auto& w : m.word_spans) {
    spans.push_back(
        DmTouchBarLyricWordSpan{w.offset_ms, w.duration_x10_ms, w.utf8_byte_len});
  }
  const DmTouchBarLyricStateMessage c{
      m.lyric_flags, m.track_id, m.line_index, m.line_start_ms, m.line_end_ms,
      cabi_detail::to_slice(m.text), cabi_detail::to_slice(m.sub_text),
      cabi_detail::to_slice(m.next_text),
      spans.empty() ? nullptr : spans.data(), spans.size()};
  return detail::encode_bytes(dm_proto_encode_touch_bar_lyric_state, &c);
}

[[nodiscard]] inline Result<TouchBarLyricStateMessage>
decode_touch_bar_lyric_state(std::span<const std::uint8_t> body)  {
  return detail::decode_cb<TouchBarLyricStateMessage, DmTouchBarLyricStateMessage, detail::from_c_tbl>(
      body, dm_proto_decode_touch_bar_lyric_state);
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_media_art(const TouchBarMediaArtMessage& m)  {
  const DmTouchBarMediaArtMessage c = detail::to_c_tba(m);
  return detail::encode_bytes(dm_proto_encode_touch_bar_media_art, &c);
}

[[nodiscard]] inline Result<TouchBarMediaArtMessage>
decode_touch_bar_media_art(std::span<const std::uint8_t> body)  {
  return detail::decode_cb<TouchBarMediaArtMessage, DmTouchBarMediaArtMessage, detail::from_c_tba>(
      body, dm_proto_decode_touch_bar_media_art);
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_spectrum(const TouchBarSpectrumMessage& m)  {
  const DmTouchBarSpectrumMessage c = detail::to_c_tbsp(m);
  return detail::encode_bytes(dm_proto_encode_touch_bar_spectrum, &c);
}

[[nodiscard]] inline Result<TouchBarSpectrumMessage>
decode_touch_bar_spectrum(std::span<const std::uint8_t> body)  {
  return detail::decode_cb<TouchBarSpectrumMessage, DmTouchBarSpectrumMessage, detail::from_c_tbsp>(
      body, dm_proto_decode_touch_bar_spectrum);
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_touch_bar_action(
    const TouchBarActionMessage& m)  {
  const DmTouchBarActionMessage c = detail::to_c_tbact(m);
  return detail::encode_bytes(dm_proto_encode_touch_bar_action, &c);
}

[[nodiscard]] inline Result<TouchBarActionMessage> decode_touch_bar_action(
    std::span<const std::uint8_t> body)  {
  return detail::decode_cb<TouchBarActionMessage, DmTouchBarActionMessage, detail::from_c_tbact>(
      body, dm_proto_decode_touch_bar_action);
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_app_list(const TouchBarAppListMessage& m)  {
  std::vector<DmTouchBarAppEntry> apps;
  apps.reserve(m.apps.size());
  for (const auto& a : m.apps) {
    apps.push_back(DmTouchBarAppEntry{a.flags, a.badge_count,
                                      cabi_detail::to_slice(a.app_id),
                                      cabi_detail::to_slice(a.name)});
  }
  return detail::encode_bytes(dm_proto_encode_touch_bar_app_list, apps.empty() ? nullptr : apps.data(), apps.size());
}

[[nodiscard]] inline Result<TouchBarAppListMessage> decode_touch_bar_app_list(
    std::span<const std::uint8_t> body) {
  TouchBarAppListMessage out{};
  auto cb = [](void* ctx, const DmTouchBarAppEntry* a) {
    auto* d = static_cast<TouchBarAppListMessage*>(ctx);
    d->apps.push_back(TouchBarAppEntry{a->flags, a->badge_count,
                                       cabi_detail::to_string(a->app_id),
                                       cabi_detail::to_string(a->name)});
  };
  const DmProtoError err = dm_proto_decode_touch_bar_app_list(
      cabi_detail::to_slice(body), &out, cb);
  if (err.code != 0) {
    return Result<TouchBarAppListMessage>::failure(detail::from_c_error(err));
  }
  return Result<TouchBarAppListMessage>::success(std::move(out));
}

}  // namespace deskmate::protocol
