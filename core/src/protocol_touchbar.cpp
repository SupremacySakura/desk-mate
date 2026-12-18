#include "deskmate/protocol.hpp"
#include "protocol_wire.hpp"

#include <utility>

namespace deskmate::protocol {

using namespace detail;

Result<std::vector<std::uint8_t>> encode_touch_bar_subscribe(
    const TouchBarSubscribeMessage& message) {
  if (message.spectrum_hz > 60 || message.spectrum_bands > kTbMaxSpectrumBands ||
      message.art_max_px > 128 || message.system_stats_hz > 10) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_SUBSCRIBE parameter out of range"));
  }
  std::vector<std::uint8_t> out;
  out.reserve(12);
  out.push_back(kTouchBarEncodingVersion);
  out.push_back(message.flags);
  append_u16(out, message.feature_mask);
  out.push_back(message.spectrum_hz);
  out.push_back(message.spectrum_bands);
  out.push_back(message.art_max_px);
  out.push_back(message.system_stats_hz);
  append_u32(out, 0);
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

Result<TouchBarSubscribeMessage> decode_touch_bar_subscribe(
    std::span<const std::uint8_t> body) {
  if (body.size() != 12) {
    return Result<TouchBarSubscribeMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_SUBSCRIBE body must be 12 bytes"));
  }
  if (body[0] != kTouchBarEncodingVersion || read_u32(body, 8) != 0) {
    return Result<TouchBarSubscribeMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_SUBSCRIBE invalid version or reserved bytes"));
  }
  TouchBarSubscribeMessage msg;
  msg.flags = body[1];
  msg.feature_mask = read_u16(body, 2);
  msg.spectrum_hz = body[4];
  msg.spectrum_bands = body[5];
  msg.art_max_px = body[6];
  msg.system_stats_hz = body[7];
  if (msg.spectrum_hz > 60 || msg.spectrum_bands > kTbMaxSpectrumBands ||
      msg.art_max_px > 128 || msg.system_stats_hz > 10) {
    return Result<TouchBarSubscribeMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_SUBSCRIBE parameter out of range"));
  }
  return Result<TouchBarSubscribeMessage>::success(msg);
}

Result<std::vector<std::uint8_t>> encode_touch_bar_system_state(
    const TouchBarSystemStateMessage& message) {
  if (static_cast<std::uint8_t>(message.app_category) >
          static_cast<std::uint8_t>(TouchBarAppCategory::Chat) ||
      static_cast<std::uint8_t>(message.ime_mode) >
          static_cast<std::uint8_t>(TouchBarImeMode::Other)) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_SYSTEM_STATE enum out of range"));
  }
  std::vector<std::uint8_t> out;
  out.reserve(24 + message.app_id.size() + message.app_name.size() +
              message.ime_label.size());
  out.push_back(kTouchBarEncodingVersion);
  out.push_back(static_cast<std::uint8_t>(message.app_category));
  append_u16(out, message.state_flags);
  out.push_back(message.volume_pct);
  out.push_back(message.brightness_pct);
  out.push_back(message.cpu_pct);
  out.push_back(message.mem_pct);
  out.push_back(message.battery_pct);
  out.push_back(static_cast<std::uint8_t>(message.ime_mode));
  append_u16(out, 0);
  append_u64(out, message.host_epoch_ms);
  if (!append_str_u8(out, message.app_id, 128) ||
      !append_str_u8(out, message.app_name, 64) ||
      !append_str_u8(out, message.ime_label, 16) ||
      out.size() > kMaxControlBodyBytes) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_SYSTEM_STATE string exceeds limit"));
  }
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

Result<TouchBarSystemStateMessage> decode_touch_bar_system_state(
    std::span<const std::uint8_t> body) {
  if (body.size() < 23 || body.size() > kMaxControlBodyBytes) {
    return Result<TouchBarSystemStateMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_SYSTEM_STATE invalid length"));
  }
  if (body[0] != kTouchBarEncodingVersion || read_u16(body, 10) != 0 ||
      body[1] > static_cast<std::uint8_t>(TouchBarAppCategory::Chat) ||
      body[9] > static_cast<std::uint8_t>(TouchBarImeMode::Other)) {
    return Result<TouchBarSystemStateMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_SYSTEM_STATE invalid header fields"));
  }
  TouchBarSystemStateMessage msg;
  msg.app_category = static_cast<TouchBarAppCategory>(body[1]);
  msg.state_flags = read_u16(body, 2);
  msg.volume_pct = body[4];
  msg.brightness_pct = body[5];
  msg.cpu_pct = body[6];
  msg.mem_pct = body[7];
  msg.battery_pct = body[8];
  msg.ime_mode = static_cast<TouchBarImeMode>(body[9]);
  msg.host_epoch_ms = read_u64(body, 12);
  std::size_t offset = 20;
  if (!read_str_u8(body, offset, 128, msg.app_id) ||
      !read_str_u8(body, offset, 64, msg.app_name) ||
      !read_str_u8(body, offset, 16, msg.ime_label) ||
      offset != body.size()) {
    return Result<TouchBarSystemStateMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_SYSTEM_STATE malformed string section"));
  }
  return Result<TouchBarSystemStateMessage>::success(std::move(msg));
}

Result<std::vector<std::uint8_t>> encode_touch_bar_media_state(
    const TouchBarMediaStateMessage& message) {
  if (static_cast<std::uint8_t>(message.playback_state) >
      static_cast<std::uint8_t>(TouchBarPlaybackState::Buffering)) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_MEDIA_STATE invalid playback_state"));
  }
  std::vector<std::uint8_t> out;
  out.reserve(40 + message.title.size() + message.artist.size() +
              message.album.size() + message.source_app.size());
  out.push_back(kTouchBarEncodingVersion);
  out.push_back(static_cast<std::uint8_t>(message.playback_state));
  append_u16(out, message.media_flags);
  append_u32(out, message.track_id);
  append_u32(out, message.duration_ms);
  append_u32(out, message.position_ms);
  append_u16(out, message.playback_rate_x1000);
  append_u16(out, 0);
  append_u64(out, message.anchor_host_us);
  if (!append_str_u16(out, message.title, 256) ||
      !append_str_u16(out, message.artist, 256) ||
      !append_str_u16(out, message.album, 256) ||
      !append_str_u8(out, message.source_app, 64) ||
      out.size() > kMaxControlBodyBytes) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_MEDIA_STATE string exceeds limit"));
  }
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

Result<TouchBarMediaStateMessage> decode_touch_bar_media_state(
    std::span<const std::uint8_t> body) {
  if (body.size() < 35 || body.size() > kMaxControlBodyBytes) {
    return Result<TouchBarMediaStateMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_MEDIA_STATE invalid length"));
  }
  if (body[0] != kTouchBarEncodingVersion || read_u16(body, 18) != 0 ||
      body[1] > static_cast<std::uint8_t>(TouchBarPlaybackState::Buffering)) {
    return Result<TouchBarMediaStateMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_MEDIA_STATE invalid header fields"));
  }
  TouchBarMediaStateMessage msg;
  msg.playback_state = static_cast<TouchBarPlaybackState>(body[1]);
  msg.media_flags = read_u16(body, 2);
  msg.track_id = read_u32(body, 4);
  msg.duration_ms = read_u32(body, 8);
  msg.position_ms = read_u32(body, 12);
  msg.playback_rate_x1000 = read_u16(body, 16);
  msg.anchor_host_us = read_u64(body, 20);
  std::size_t offset = 28;
  if (!read_str_u16(body, offset, 256, msg.title) ||
      !read_str_u16(body, offset, 256, msg.artist) ||
      !read_str_u16(body, offset, 256, msg.album) ||
      !read_str_u8(body, offset, 64, msg.source_app) ||
      offset != body.size()) {
    return Result<TouchBarMediaStateMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_MEDIA_STATE malformed string section"));
  }
  return Result<TouchBarMediaStateMessage>::success(std::move(msg));
}

Result<std::vector<std::uint8_t>> encode_touch_bar_lyric_state(
    const TouchBarLyricStateMessage& message) {
  if (message.word_spans.size() > kTbMaxLyricWordSpans ||
      message.line_end_ms < message.line_start_ms) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_LYRIC_STATE invalid timing or word_spans count"));
  }
  std::vector<std::uint8_t> out;
  out.reserve(28 + message.text.size() + message.sub_text.size() +
              message.next_text.size() + message.word_spans.size() * 4);
  out.push_back(kTouchBarEncodingVersion);
  out.push_back(message.lyric_flags);
  append_u16(out, static_cast<std::uint16_t>(message.word_spans.size()));
  append_u32(out, message.track_id);
  append_u32(out, message.line_index);
  append_u32(out, message.line_start_ms);
  append_u32(out, message.line_end_ms);
  if (!append_str_u16(out, message.text, 512) ||
      !append_str_u16(out, message.sub_text, 512) ||
      !append_str_u16(out, message.next_text, 512)) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_LYRIC_STATE text exceeds limit"));
  }
  for (const auto& span : message.word_spans) {
    append_u16(out, span.offset_ms);
    out.push_back(span.duration_x10_ms);
    out.push_back(span.utf8_byte_len);
  }
  if (out.size() > kMaxControlBodyBytes) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::PayloadTooLarge, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_LYRIC_STATE exceeds max control payload"));
  }
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

Result<TouchBarLyricStateMessage> decode_touch_bar_lyric_state(
    std::span<const std::uint8_t> body) {
  if (body.size() < 26 || body.size() > kMaxControlBodyBytes) {
    return Result<TouchBarLyricStateMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_LYRIC_STATE invalid length"));
  }
  if (body[0] != kTouchBarEncodingVersion) {
    return Result<TouchBarLyricStateMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_LYRIC_STATE unsupported encoding version"));
  }
  const std::uint16_t word_count = read_u16(body, 2);
  if (word_count > kTbMaxLyricWordSpans) {
    return Result<TouchBarLyricStateMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_LYRIC_STATE word_count exceeds limit"));
  }
  TouchBarLyricStateMessage msg;
  msg.lyric_flags = body[1];
  msg.track_id = read_u32(body, 4);
  msg.line_index = read_u32(body, 8);
  msg.line_start_ms = read_u32(body, 12);
  msg.line_end_ms = read_u32(body, 16);
  if (msg.line_end_ms < msg.line_start_ms) {
    return Result<TouchBarLyricStateMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_LYRIC_STATE line_end_ms < line_start_ms"));
  }
  std::size_t offset = 20;
  if (!read_str_u16(body, offset, 512, msg.text) ||
      !read_str_u16(body, offset, 512, msg.sub_text) ||
      !read_str_u16(body, offset, 512, msg.next_text) ||
      offset + static_cast<std::size_t>(word_count) * 4U != body.size()) {
    return Result<TouchBarLyricStateMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_LYRIC_STATE malformed strings or word_spans"));
  }
  msg.word_spans.reserve(word_count);
  for (std::uint16_t i = 0; i < word_count; ++i) {
    TouchBarLyricWordSpan span;
    span.offset_ms = read_u16(body, offset);
    span.duration_x10_ms = body[offset + 2];
    span.utf8_byte_len = body[offset + 3];
    offset += 4;
    msg.word_spans.push_back(span);
  }
  return Result<TouchBarLyricStateMessage>::success(std::move(msg));
}

Result<std::vector<std::uint8_t>> encode_touch_bar_media_art(
    const TouchBarMediaArtMessage& message) {
  const auto fmt = static_cast<std::uint8_t>(message.image_format);
  if (fmt < static_cast<std::uint8_t>(TouchBarArtFormat::WebP) ||
      fmt > static_cast<std::uint8_t>(TouchBarArtFormat::Png) ||
      message.image_bytes.size() > kTbMaxMediaArtBytes) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_MEDIA_ART invalid format or oversized image"));
  }
  std::vector<std::uint8_t> out;
  out.reserve(16 + message.image_bytes.size());
  out.push_back(kTouchBarEncodingVersion);
  out.push_back(fmt);
  append_u16(out, message.width);
  append_u16(out, message.height);
  out.push_back(message.accent_r);
  out.push_back(message.accent_g);
  out.push_back(message.accent_b);
  out.push_back(0);
  append_u16(out, static_cast<std::uint16_t>(message.image_bytes.size()));
  append_u32(out, message.track_id);
  out.insert(out.end(), message.image_bytes.begin(), message.image_bytes.end());
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

Result<TouchBarMediaArtMessage> decode_touch_bar_media_art(
    std::span<const std::uint8_t> body) {
  if (body.size() < 16 || body.size() > kMaxControlBodyBytes) {
    return Result<TouchBarMediaArtMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_MEDIA_ART invalid length"));
  }
  const std::uint8_t fmt = body[1];
  const std::uint16_t data_len = read_u16(body, 10);
  if (body[0] != kTouchBarEncodingVersion || body[9] != 0 ||
      fmt < static_cast<std::uint8_t>(TouchBarArtFormat::WebP) ||
      fmt > static_cast<std::uint8_t>(TouchBarArtFormat::Png) ||
      data_len > kTbMaxMediaArtBytes ||
      16U + static_cast<std::size_t>(data_len) != body.size()) {
    return Result<TouchBarMediaArtMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_MEDIA_ART malformed payload"));
  }
  TouchBarMediaArtMessage msg;
  msg.image_format = static_cast<TouchBarArtFormat>(fmt);
  msg.width = read_u16(body, 2);
  msg.height = read_u16(body, 4);
  msg.accent_r = body[6];
  msg.accent_g = body[7];
  msg.accent_b = body[8];
  msg.track_id = read_u32(body, 12);
  msg.image_bytes.assign(body.begin() + 16, body.end());
  return Result<TouchBarMediaArtMessage>::success(std::move(msg));
}

Result<std::vector<std::uint8_t>> encode_touch_bar_spectrum(
    const TouchBarSpectrumMessage& message) {
  if (message.bands.size() > kTbMaxSpectrumBands) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_SPECTRUM bands count exceeds limit"));
  }
  std::vector<std::uint8_t> out;
  out.reserve(12 + message.bands.size());
  out.push_back(kTouchBarEncodingVersion);
  out.push_back(static_cast<std::uint8_t>(message.bands.size()));
  out.push_back(message.peak_level);
  out.push_back(message.flags);
  append_u32(out, 0);
  append_u32(out, message.frame_seq);
  out.insert(out.end(), message.bands.begin(), message.bands.end());
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

Result<TouchBarSpectrumMessage> decode_touch_bar_spectrum(
    std::span<const std::uint8_t> body) {
  if (body.size() < 12 || body.size() > 12 + kTbMaxSpectrumBands) {
    return Result<TouchBarSpectrumMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_SPECTRUM invalid length"));
  }
  const std::uint8_t band_count = body[1];
  if (body[0] != kTouchBarEncodingVersion || read_u32(body, 4) != 0 ||
      band_count > kTbMaxSpectrumBands ||
      12U + static_cast<std::size_t>(band_count) != body.size()) {
    return Result<TouchBarSpectrumMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_SPECTRUM malformed payload"));
  }
  TouchBarSpectrumMessage msg;
  msg.peak_level = body[2];
  msg.flags = body[3];
  msg.frame_seq = read_u32(body, 8);
  msg.bands.assign(body.begin() + 12, body.end());
  return Result<TouchBarSpectrumMessage>::success(std::move(msg));
}

Result<std::vector<std::uint8_t>> encode_touch_bar_action(
    const TouchBarActionMessage& message) {
  const auto kind = static_cast<std::uint8_t>(message.action_kind);
  if (kind < static_cast<std::uint8_t>(TouchBarActionKind::SetVolumeAbsolute) ||
      kind > static_cast<std::uint8_t>(TouchBarActionKind::ActivateApp) ||
      message.payload.size() > kTbMaxActionPayloadBytes) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_ACTION invalid action_kind or payload size"));
  }
  std::vector<std::uint8_t> out;
  out.reserve(12 + message.payload.size());
  out.push_back(kTouchBarEncodingVersion);
  out.push_back(kind);
  append_u16(out, message.flags);
  append_u32(out, static_cast<std::uint32_t>(message.param_i32));
  append_u16(out, static_cast<std::uint16_t>(message.payload.size()));
  append_u16(out, 0);
  out.insert(out.end(), message.payload.begin(), message.payload.end());
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

Result<TouchBarActionMessage> decode_touch_bar_action(
    std::span<const std::uint8_t> body) {
  if (body.size() < 12 || body.size() > kMaxControlBodyBytes) {
    return Result<TouchBarActionMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_ACTION invalid length"));
  }
  const std::uint8_t kind = body[1];
  const std::uint16_t payload_len = read_u16(body, 8);
  if (body[0] != kTouchBarEncodingVersion || read_u16(body, 10) != 0 ||
      kind < static_cast<std::uint8_t>(TouchBarActionKind::SetVolumeAbsolute) ||
      kind > static_cast<std::uint8_t>(TouchBarActionKind::ActivateApp) ||
      payload_len > kTbMaxActionPayloadBytes ||
      12U + static_cast<std::size_t>(payload_len) != body.size()) {
    return Result<TouchBarActionMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_ACTION malformed payload"));
  }
  TouchBarActionMessage msg;
  msg.action_kind = static_cast<TouchBarActionKind>(kind);
  msg.flags = read_u16(body, 2);
  msg.param_i32 = static_cast<std::int32_t>(read_u32(body, 4));
  msg.payload.assign(reinterpret_cast<const char*>(body.data() + 12),
                     payload_len);
  return Result<TouchBarActionMessage>::success(std::move(msg));
}

Result<std::vector<std::uint8_t>> encode_touch_bar_app_list(
    const TouchBarAppListMessage& message) {
  if (message.apps.size() > kTbMaxAppListEntries) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_APP_LIST exceeds max entries"));
  }
  std::vector<std::uint8_t> out;
  out.reserve(64);
  out.push_back(kTouchBarEncodingVersion);
  out.push_back(static_cast<std::uint8_t>(message.apps.size()));
  append_u16(out, 0);
  for (const auto& entry : message.apps) {
    out.push_back(entry.flags);
    out.push_back(entry.badge_count);
    if (!append_str_u8(out, entry.app_id, 128) ||
        !append_str_u8(out, entry.name, 64)) {
      return Result<std::vector<std::uint8_t>>::failure(error(
          ErrorCode::InvalidLocalArgument, ErrorAction::RejectLocalArgument,
          "TOUCH_BAR_APP_LIST entry string exceeds limit"));
    }
  }
  if (out.size() > kMaxControlBodyBytes) {
    return Result<std::vector<std::uint8_t>>::failure(error(
        ErrorCode::PayloadTooLarge, ErrorAction::RejectLocalArgument,
        "TOUCH_BAR_APP_LIST exceeds max control payload"));
  }
  return Result<std::vector<std::uint8_t>>::success(std::move(out));
}

Result<TouchBarAppListMessage> decode_touch_bar_app_list(
    std::span<const std::uint8_t> body) {
  if (body.size() < 4 || body.size() > kMaxControlBodyBytes) {
    return Result<TouchBarAppListMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_APP_LIST invalid length"));
  }
  const std::uint8_t count = body[1];
  if (body[0] != kTouchBarEncodingVersion || read_u16(body, 2) != 0 ||
      count > kTbMaxAppListEntries) {
    return Result<TouchBarAppListMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_APP_LIST invalid header"));
  }
  TouchBarAppListMessage msg;
  msg.apps.reserve(count);
  std::size_t offset = 4;
  for (std::uint8_t i = 0; i < count; ++i) {
    if (offset + 2 > body.size()) {
      return Result<TouchBarAppListMessage>::failure(error(
          ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
          "TOUCH_BAR_APP_LIST truncated entry"));
    }
    TouchBarAppEntry entry;
    entry.flags = body[offset++];
    entry.badge_count = body[offset++];
    if (!read_str_u8(body, offset, 128, entry.app_id) ||
        !read_str_u8(body, offset, 64, entry.name)) {
      return Result<TouchBarAppListMessage>::failure(error(
          ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
          "TOUCH_BAR_APP_LIST malformed entry strings"));
    }
    msg.apps.push_back(std::move(entry));
  }
  if (offset != body.size()) {
    return Result<TouchBarAppListMessage>::failure(error(
        ErrorCode::InvalidControlPayload, ErrorAction::DiscardMessage,
        "TOUCH_BAR_APP_LIST trailing bytes"));
  }
  return Result<TouchBarAppListMessage>::success(std::move(msg));
}

}  // namespace deskmate::protocol
