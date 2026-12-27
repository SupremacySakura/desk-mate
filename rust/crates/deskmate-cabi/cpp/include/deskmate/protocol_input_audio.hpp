#pragma once

#include "deskmate/protocol_core.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace deskmate::protocol {

enum class InputKind : std::uint8_t {
  TouchDown = 1,
  TouchMove = 2,
  TouchUp = 3,
  TouchCancel = 4,
  Scroll = 5,
  Key = 6,
  Pen = 7,
};

enum class PenPhase : std::uint8_t {
  HoverEnter = 1,
  HoverMove = 2,
  HoverExit = 3,
  Down = 4,
  Move = 5,
  Up = 6,
  Cancel = 7,
};

inline constexpr std::uint16_t kPenFlagInRange = 0x0001;
inline constexpr std::uint16_t kPenFlagTipDown = 0x0002;
inline constexpr std::uint16_t kPenFlagBarrelPrimary = 0x0004;
inline constexpr std::uint16_t kPenFlagBarrelSecondary = 0x0008;
inline constexpr std::uint16_t kPenFlagEraser = 0x0010;
inline constexpr std::uint16_t kPenFlagDrawingTabletSurface = 0x0020;
inline constexpr std::uint16_t kPenFlagValidMask = 0x003F;

inline constexpr std::uint16_t kInputFlagPrimaryButton = 0x0001;
inline constexpr std::uint16_t kInputFlagMultiTouchFrame = 0x0002;
inline constexpr std::uint16_t kInputFlagFrameCommit = 0x0004;
inline constexpr std::uint16_t kInputFlagTrackpadSurface = 0x0008;
inline constexpr std::uint16_t kInputFlagTrackpadButtonEvent = 0x0010;
inline constexpr std::uint16_t kInputFlagCanvasTouch = 0x0020;
inline constexpr std::uint16_t kInputFlagContactCountMask = 0x0F00;
inline constexpr std::uint16_t kInputFlagContactCountShift = 8;

inline constexpr std::uint16_t kKeyFlagDown = 0x0001;
inline constexpr std::uint16_t kKeyFlagRepeat = 0x0002;
inline constexpr std::uint16_t kKeyFlagConsumerPage = 0x0004;
inline constexpr std::uint16_t kKeyFlagReleaseAll = 0x0008;
inline constexpr std::uint16_t kKeyModShift = 0x0010;
inline constexpr std::uint16_t kKeyModCtrl = 0x0020;
inline constexpr std::uint16_t kKeyModAlt = 0x0040;
inline constexpr std::uint16_t kKeyModMeta = 0x0080;
inline constexpr std::uint16_t kKeyModMask = 0x00F0;

struct InputEvent {
  InputKind kind{InputKind::TouchMove};
  std::uint8_t pointer_id{};
  std::uint16_t flags{};
  float x{};
  float y{};
  float dx{};
  float dy{};
  std::uint32_t keycode{};
  std::uint64_t timestamp_us{};
};

struct PenInputEvent {
  PenPhase phase{PenPhase::HoverMove};
  std::uint16_t flags{};
  float x{};
  float y{};
  float pressure{};
  float tilt_x{};
  float tilt_y{};
  float twist{};
  std::uint64_t timestamp_us{};

  friend bool operator==(const PenInputEvent&, const PenInputEvent&) = default;
};

inline constexpr std::size_t kAudioPayloadHeaderSize = 8;
inline constexpr std::uint32_t kDefaultAudioSampleRateHz = 48000;
inline constexpr std::uint8_t kDefaultAudioChannels = 2;
inline constexpr std::uint16_t kAudioFlagUplinkMic = 0x0001;
inline constexpr std::uint16_t kAudioFlagValidMask = kAudioFlagUplinkMic;

enum class AudioCodec : std::uint8_t {
  PcmS16Le = 1,
};

struct AudioFrame {
  AudioCodec codec{AudioCodec::PcmS16Le};
  std::uint8_t channels{kDefaultAudioChannels};
  std::uint16_t flags{};
  std::uint32_t sample_rate_hz{kDefaultAudioSampleRateHz};
  std::vector<std::uint8_t> data;
};

namespace detail {
[[nodiscard]] inline DmInputEvent to_c_input(const InputEvent& e) noexcept {
  return DmInputEvent{static_cast<std::uint8_t>(e.kind), e.pointer_id, e.flags,
                      e.x, e.y, e.dx, e.dy, e.keycode, e.timestamp_us};
}
[[nodiscard]] inline InputEvent from_c_input(const DmInputEvent& e) noexcept {
  return InputEvent{static_cast<InputKind>(e.kind), e.pointer_id, e.flags,
                    e.x, e.y, e.dx, e.dy, e.keycode, e.timestamp_us};
}
[[nodiscard]] inline DmPenInputEvent to_c_pen(const PenInputEvent& e) noexcept {
  return DmPenInputEvent{static_cast<std::uint8_t>(e.phase), e.flags, e.x, e.y,
                         e.pressure, e.tilt_x, e.tilt_y, e.twist,
                         e.timestamp_us};
}
[[nodiscard]] inline PenInputEvent from_c_pen(const DmPenInputEvent& e) noexcept {
  return PenInputEvent{static_cast<PenPhase>(e.phase), e.flags, e.x, e.y,
                       e.pressure, e.tilt_x, e.tilt_y, e.twist,
                       e.timestamp_us};
}
[[nodiscard]] inline DmAudioFrame to_c_audio(const AudioFrame& f) noexcept {
  return DmAudioFrame{static_cast<std::uint8_t>(f.codec), f.channels, f.flags,
                      f.sample_rate_hz, cabi_detail::to_slice(f.data)};
}
[[nodiscard]] inline AudioFrame from_c_audio(const DmAudioFrame& f) {
  return AudioFrame{static_cast<AudioCodec>(f.codec), f.channels, f.flags,
                    f.sample_rate_hz, cabi_detail::to_vector(f.data)};
}
}  // namespace detail

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_input_payload(
    const InputEvent& event) {
  const DmInputEvent c = detail::to_c_input(event);
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_input_payload(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<InputEvent> decode_input_payload(
    std::span<const std::uint8_t> payload) {
  DmInputEvent c{};
  const DmProtoError err =
      dm_proto_decode_input_payload(cabi_detail::to_slice(payload), &c);
  if (err.code != 0) {
    return Result<InputEvent>::failure(detail::from_c_error(err));
  }
  return Result<InputEvent>::success(detail::from_c_input(c));
}

[[nodiscard]] inline bool is_pen_input_payload(
    std::span<const std::uint8_t> payload) noexcept {
  return dm_proto_is_pen_input_payload(cabi_detail::to_slice(payload));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_pen_input_payload(
    const PenInputEvent& event) {
  const DmPenInputEvent c = detail::to_c_pen(event);
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_pen_input_payload(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<PenInputEvent> decode_pen_input_payload(
    std::span<const std::uint8_t> payload) {
  DmPenInputEvent c{};
  const DmProtoError err =
      dm_proto_decode_pen_input_payload(cabi_detail::to_slice(payload), &c);
  if (err.code != 0) {
    return Result<PenInputEvent>::failure(detail::from_c_error(err));
  }
  return Result<PenInputEvent>::success(detail::from_c_pen(c));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_audio_payload(
    const AudioFrame& frame) {
  const DmAudioFrame c = detail::to_c_audio(frame);
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_audio_payload(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<AudioFrame> decode_audio_payload(
    std::span<const std::uint8_t> payload) {
  std::uint8_t codec = 0;
  std::uint8_t channels = 0;
  std::uint16_t flags = 0;
  std::uint32_t sample_rate_hz = 0;
  cabi_detail::OwnedBytesGuard data;
  const DmProtoError err = dm_proto_decode_audio_payload(
      cabi_detail::to_slice(payload), &codec, &channels, &flags,
      &sample_rate_hz, &data.buf);
  if (err.code != 0) {
    return Result<AudioFrame>::failure(detail::from_c_error(err));
  }
  return Result<AudioFrame>::success(
      AudioFrame{static_cast<AudioCodec>(codec), channels, flags,
                 sample_rate_hz, data.to_vector()});
}

}  // namespace deskmate::protocol
