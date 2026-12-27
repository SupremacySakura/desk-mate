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

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_subscribe(const TouchBarSubscribeMessage& m) {
  const DmTouchBarSubscribeMessage c{m.flags, m.feature_mask, m.spectrum_hz,
                                     m.spectrum_bands, m.art_max_px,
                                     m.system_stats_hz};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_touch_bar_subscribe(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<TouchBarSubscribeMessage>
decode_touch_bar_subscribe(std::span<const std::uint8_t> body) {
  DmTouchBarSubscribeMessage c{};
  const DmProtoError err =
      dm_proto_decode_touch_bar_subscribe(cabi_detail::to_slice(body), &c);
  if (err.code != 0) {
    return Result<TouchBarSubscribeMessage>::failure(detail::from_c_error(err));
  }
  return Result<TouchBarSubscribeMessage>::success(TouchBarSubscribeMessage{
      c.flags, c.feature_mask, c.spectrum_hz, c.spectrum_bands, c.art_max_px,
      c.system_stats_hz});
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_system_state(const TouchBarSystemStateMessage& m) {
  const DmTouchBarSystemStateMessage c{
      static_cast<std::uint8_t>(m.app_category),
      m.state_flags,
      m.volume_pct,
      m.brightness_pct,
      m.cpu_pct,
      m.mem_pct,
      m.battery_pct,
      static_cast<std::uint8_t>(m.ime_mode),
      m.host_epoch_ms,
      cabi_detail::to_slice(m.app_id),
      cabi_detail::to_slice(m.app_name),
      cabi_detail::to_slice(m.ime_label)};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_touch_bar_system_state(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<TouchBarSystemStateMessage>
decode_touch_bar_system_state(std::span<const std::uint8_t> body) {
  TouchBarSystemStateMessage out{};
  auto cb = [](void* ctx, const DmTouchBarSystemStateMessage* m) {
    auto* d = static_cast<TouchBarSystemStateMessage*>(ctx);
    d->app_category = static_cast<TouchBarAppCategory>(m->app_category);
    d->state_flags = m->state_flags;
    d->volume_pct = m->volume_pct;
    d->brightness_pct = m->brightness_pct;
    d->cpu_pct = m->cpu_pct;
    d->mem_pct = m->mem_pct;
    d->battery_pct = m->battery_pct;
    d->ime_mode = static_cast<TouchBarImeMode>(m->ime_mode);
    d->host_epoch_ms = m->host_epoch_ms;
    d->app_id = cabi_detail::to_string(m->app_id);
    d->app_name = cabi_detail::to_string(m->app_name);
    d->ime_label = cabi_detail::to_string(m->ime_label);
  };
  const DmProtoError err = dm_proto_decode_touch_bar_system_state(
      cabi_detail::to_slice(body), &out, cb);
  if (err.code != 0) {
    return Result<TouchBarSystemStateMessage>::failure(detail::from_c_error(err));
  }
  return Result<TouchBarSystemStateMessage>::success(std::move(out));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_media_state(const TouchBarMediaStateMessage& m) {
  const DmTouchBarMediaStateMessage c{
      static_cast<std::uint8_t>(m.playback_state),
      m.media_flags,
      m.track_id,
      m.duration_ms,
      m.position_ms,
      m.playback_rate_x1000,
      m.anchor_host_us,
      cabi_detail::to_slice(m.title),
      cabi_detail::to_slice(m.artist),
      cabi_detail::to_slice(m.album),
      cabi_detail::to_slice(m.source_app)};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_touch_bar_media_state(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<TouchBarMediaStateMessage>
decode_touch_bar_media_state(std::span<const std::uint8_t> body) {
  TouchBarMediaStateMessage out{};
  auto cb = [](void* ctx, const DmTouchBarMediaStateMessage* m) {
    auto* d = static_cast<TouchBarMediaStateMessage*>(ctx);
    d->playback_state = static_cast<TouchBarPlaybackState>(m->playback_state);
    d->media_flags = m->media_flags;
    d->track_id = m->track_id;
    d->duration_ms = m->duration_ms;
    d->position_ms = m->position_ms;
    d->playback_rate_x1000 = m->playback_rate_x1000;
    d->anchor_host_us = m->anchor_host_us;
    d->title = cabi_detail::to_string(m->title);
    d->artist = cabi_detail::to_string(m->artist);
    d->album = cabi_detail::to_string(m->album);
    d->source_app = cabi_detail::to_string(m->source_app);
  };
  const DmProtoError err = dm_proto_decode_touch_bar_media_state(
      cabi_detail::to_slice(body), &out, cb);
  if (err.code != 0) {
    return Result<TouchBarMediaStateMessage>::failure(detail::from_c_error(err));
  }
  return Result<TouchBarMediaStateMessage>::success(std::move(out));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_lyric_state(const TouchBarLyricStateMessage& m) {
  std::vector<DmTouchBarLyricWordSpan> spans;
  spans.reserve(m.word_spans.size());
  for (const auto& w : m.word_spans) {
    spans.push_back(
        DmTouchBarLyricWordSpan{w.offset_ms, w.duration_x10_ms, w.utf8_byte_len});
  }
  const DmTouchBarLyricStateMessage c{
      m.lyric_flags,
      m.track_id,
      m.line_index,
      m.line_start_ms,
      m.line_end_ms,
      cabi_detail::to_slice(m.text),
      cabi_detail::to_slice(m.sub_text),
      cabi_detail::to_slice(m.next_text),
      spans.empty() ? nullptr : spans.data(),
      spans.size()};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_touch_bar_lyric_state(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<TouchBarLyricStateMessage>
decode_touch_bar_lyric_state(std::span<const std::uint8_t> body) {
  TouchBarLyricStateMessage out{};
  auto cb = [](void* ctx, const DmTouchBarLyricStateMessage* m) {
    auto* d = static_cast<TouchBarLyricStateMessage*>(ctx);
    d->lyric_flags = m->lyric_flags;
    d->track_id = m->track_id;
    d->line_index = m->line_index;
    d->line_start_ms = m->line_start_ms;
    d->line_end_ms = m->line_end_ms;
    d->text = cabi_detail::to_string(m->text);
    d->sub_text = cabi_detail::to_string(m->sub_text);
    d->next_text = cabi_detail::to_string(m->next_text);
    d->word_spans.clear();
    if (m->word_spans != nullptr && m->word_spans_len > 0) {
      d->word_spans.reserve(m->word_spans_len);
      for (std::size_t i = 0; i < m->word_spans_len; ++i) {
        const auto& w = m->word_spans[i];
        d->word_spans.push_back(
            TouchBarLyricWordSpan{w.offset_ms, w.duration_x10_ms, w.utf8_byte_len});
      }
    }
  };
  const DmProtoError err = dm_proto_decode_touch_bar_lyric_state(
      cabi_detail::to_slice(body), &out, cb);
  if (err.code != 0) {
    return Result<TouchBarLyricStateMessage>::failure(detail::from_c_error(err));
  }
  return Result<TouchBarLyricStateMessage>::success(std::move(out));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_media_art(const TouchBarMediaArtMessage& m) {
  const DmTouchBarMediaArtMessage c{
      static_cast<std::uint8_t>(m.image_format),
      m.width,
      m.height,
      m.accent_r,
      m.accent_g,
      m.accent_b,
      m.track_id,
      cabi_detail::to_slice(m.image_bytes)};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_touch_bar_media_art(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<TouchBarMediaArtMessage>
decode_touch_bar_media_art(std::span<const std::uint8_t> body) {
  TouchBarMediaArtMessage out{};
  auto cb = [](void* ctx, const DmTouchBarMediaArtMessage* m) {
    auto* d = static_cast<TouchBarMediaArtMessage*>(ctx);
    d->image_format = static_cast<TouchBarArtFormat>(m->image_format);
    d->width = m->width;
    d->height = m->height;
    d->accent_r = m->accent_r;
    d->accent_g = m->accent_g;
    d->accent_b = m->accent_b;
    d->track_id = m->track_id;
    d->image_bytes = cabi_detail::to_vector(m->image_bytes);
  };
  const DmProtoError err = dm_proto_decode_touch_bar_media_art(
      cabi_detail::to_slice(body), &out, cb);
  if (err.code != 0) {
    return Result<TouchBarMediaArtMessage>::failure(detail::from_c_error(err));
  }
  return Result<TouchBarMediaArtMessage>::success(std::move(out));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_spectrum(const TouchBarSpectrumMessage& m) {
  const DmTouchBarSpectrumMessage c{m.peak_level, m.flags, m.frame_seq,
                                    cabi_detail::to_slice(m.bands)};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_touch_bar_spectrum(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<TouchBarSpectrumMessage>
decode_touch_bar_spectrum(std::span<const std::uint8_t> body) {
  TouchBarSpectrumMessage out{};
  auto cb = [](void* ctx, const DmTouchBarSpectrumMessage* m) {
    auto* d = static_cast<TouchBarSpectrumMessage*>(ctx);
    d->peak_level = m->peak_level;
    d->flags = m->flags;
    d->frame_seq = m->frame_seq;
    d->bands = cabi_detail::to_vector(m->bands);
  };
  const DmProtoError err = dm_proto_decode_touch_bar_spectrum(
      cabi_detail::to_slice(body), &out, cb);
  if (err.code != 0) {
    return Result<TouchBarSpectrumMessage>::failure(detail::from_c_error(err));
  }
  return Result<TouchBarSpectrumMessage>::success(std::move(out));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_touch_bar_action(
    const TouchBarActionMessage& m) {
  const DmTouchBarActionMessage c{static_cast<std::uint8_t>(m.action_kind),
                                  m.flags, m.param_i32,
                                  cabi_detail::to_slice(m.payload)};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_touch_bar_action(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<TouchBarActionMessage> decode_touch_bar_action(
    std::span<const std::uint8_t> body) {
  TouchBarActionMessage out{};
  auto cb = [](void* ctx, const DmTouchBarActionMessage* m) {
    auto* d = static_cast<TouchBarActionMessage*>(ctx);
    d->action_kind = static_cast<TouchBarActionKind>(m->action_kind);
    d->flags = m->flags;
    d->param_i32 = m->param_i32;
    d->payload = cabi_detail::to_string(m->payload);
  };
  const DmProtoError err =
      dm_proto_decode_touch_bar_action(cabi_detail::to_slice(body), &out, cb);
  if (err.code != 0) {
    return Result<TouchBarActionMessage>::failure(detail::from_c_error(err));
  }
  return Result<TouchBarActionMessage>::success(std::move(out));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_touch_bar_app_list(const TouchBarAppListMessage& m) {
  std::vector<DmTouchBarAppEntry> apps;
  apps.reserve(m.apps.size());
  for (const auto& a : m.apps) {
    apps.push_back(DmTouchBarAppEntry{a.flags, a.badge_count,
                                      cabi_detail::to_slice(a.app_id),
                                      cabi_detail::to_slice(a.name)});
  }
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_touch_bar_app_list(
      apps.empty() ? nullptr : apps.data(), apps.size(), &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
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
