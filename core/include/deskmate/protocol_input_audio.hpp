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

// Bit 0 of `flags` is the primary-button state for pointer events. `x` and `y`
// are normalized to the Device display (0..1); `dx`/`dy` carry scroll deltas in
// display widths/heights. A `keycode` is only meaningful for `InputKind::Key`.
inline constexpr std::uint16_t kInputFlagPrimaryButton = 0x0001;
inline constexpr std::uint16_t kInputFlagMultiTouchFrame = 0x0002;
inline constexpr std::uint16_t kInputFlagFrameCommit = 0x0004;
inline constexpr std::uint16_t kInputFlagTrackpadSurface = 0x0008;
inline constexpr std::uint16_t kInputFlagTrackpadButtonEvent = 0x0010;
inline constexpr std::uint16_t kInputFlagCanvasTouch = 0x0020;
inline constexpr std::uint16_t kInputFlagContactCountMask = 0x0F00;
inline constexpr std::uint16_t kInputFlagContactCountShift = 8;

// Keyboard flags when `kind == InputKind::Key`.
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
  // Monotonic client microsecond timestamp carried in `Header.timestamp_us`
  // (not appended to the 28-byte wire payload).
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
  // Monotonic client microsecond timestamp carried in `Header.timestamp_us`
  // (not appended to the 32-byte wire payload).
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

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_input_payload(
    const InputEvent& event);
[[nodiscard]] Result<InputEvent> decode_input_payload(
    std::span<const std::uint8_t> payload);

[[nodiscard]] bool is_pen_input_payload(
    std::span<const std::uint8_t> payload) noexcept;
[[nodiscard]] Result<std::vector<std::uint8_t>> encode_pen_input_payload(
    const PenInputEvent& event);
[[nodiscard]] Result<PenInputEvent> decode_pen_input_payload(
    std::span<const std::uint8_t> payload);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_audio_payload(
    const AudioFrame& frame);
[[nodiscard]] Result<AudioFrame> decode_audio_payload(
    std::span<const std::uint8_t> payload);

}  // namespace deskmate::protocol
