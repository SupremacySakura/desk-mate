#pragma once

#include "deskmate/protocol_clipboard.hpp"
#include "deskmate/protocol_core.hpp"
#include "deskmate/protocol_input_audio.hpp"
#include "deskmate/protocol_touchbar.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::protocol {

enum class WorkMode : std::uint8_t {
  ExtendedDisplay = 1,
  KeyboardTrackpad = 2,
  MirrorDisplay = 3,
  DrawingTablet = 4,
  InputShare = 5,
};

enum class HostOs : std::uint8_t {
  Unknown = 0,
  MacOS = 1,
  Windows = 2,
};

enum class TrackpadBackend : std::uint8_t {
  Unknown = 0,
  NativeVirtualHid = 1,
  QuartzCompatible = 2,
  SimulatedPhysics = 3,
};

inline constexpr std::uint16_t kInputCapHidKeyboard = 0x0001;
inline constexpr std::uint16_t kInputCapConsumerKeys = 0x0002;
inline constexpr std::uint16_t kInputCapTrackpadSurface = 0x0004;
inline constexpr std::uint16_t kInputCapTouchBar = 0x0008;
inline constexpr std::uint16_t kInputCapMirrorDisplay = 0x0010;
inline constexpr std::uint16_t kInputCapStreamQuality = 0x0020;
inline constexpr std::uint16_t kInputCapStylusPen = 0x0040;
inline constexpr std::uint16_t kInputCapClipboardSync = 0x0080;
inline constexpr std::uint16_t kInputCapCanvasNativeTouch = 0x0100;
inline constexpr std::uint16_t kInputCapColorProfile = 0x0200;
inline constexpr std::uint16_t kInputCapMicUplink = 0x0400;
inline constexpr std::uint16_t kInputCapHdr10 = 0x0800;
inline constexpr std::uint16_t kInputCapLanUdpFec = 0x1000;
inline constexpr std::uint16_t kInputCapTextInput = 0x2000;
inline constexpr std::uint16_t kInputCapReadinessFeedback = 0x4000;
inline constexpr std::uint16_t kInputCapInputShare = 0x8000;

[[nodiscard]] constexpr bool supports_readiness_feedback(
    std::uint16_t host_caps, std::uint16_t peer_caps) noexcept {
  return (host_caps & kInputCapReadinessFeedback) != 0 &&
         (peer_caps & kInputCapReadinessFeedback) != 0;
}

[[nodiscard]] constexpr bool supports_input_share_protocol(
    std::uint16_t host_caps, std::uint16_t peer_caps) noexcept {
  return (host_caps & kInputCapInputShare) != 0 &&
         (peer_caps & kInputCapInputShare) != 0;
}

[[nodiscard]] constexpr std::optional<WorkMode> sanitize_outgoing_work_mode(
    WorkMode mode, bool peer_supports_input_share) noexcept {
  if (mode == WorkMode::InputShare && !peer_supports_input_share) {
    return std::nullopt;
  }
  return mode;
}

struct HostCapabilities {
  HostOs host_os{HostOs::Unknown};
  TrackpadBackend trackpad_backend{TrackpadBackend::Unknown};
  std::uint16_t input_capabilities{};

  friend bool operator==(const HostCapabilities&, const HostCapabilities&) = default;
};

struct SetWorkModeMessage {
  WorkMode mode{WorkMode::ExtendedDisplay};
  std::uint8_t flags{};

  friend bool operator==(const SetWorkModeMessage&, const SetWorkModeMessage&) = default;
};

inline constexpr std::uint8_t kWorkModeFlagAck = 0x01;
inline constexpr std::uint8_t kWorkModeFlagRejected = 0x02;

inline constexpr std::uint8_t kStreamQualityEncodingVersion = 1;
inline constexpr std::uint8_t kStreamQualityFlagAck = 0x01;
inline constexpr std::uint16_t kStreamQualityMinBitrateMbps = 5;
inline constexpr std::uint16_t kStreamQualityMaxBitrateMbps = 120;

enum class StreamQualityPreset : std::uint8_t {
  Standard = 0,
  TextSharp = 1,
};

enum class StreamChromaHint : std::uint8_t {
  Auto420 = 0,
  Prefer444 = 1,
};

struct StreamQualityMessage {
  StreamQualityPreset preset{StreamQualityPreset::Standard};
  StreamChromaHint chroma_hint{StreamChromaHint::Auto420};
  std::uint16_t max_bitrate_mbps{0};
  std::uint8_t flags{0};

  friend bool operator==(const StreamQualityMessage&, const StreamQualityMessage&) = default;
};

inline constexpr std::uint8_t kTabletTargetInfoEncodingVersion = 1;

struct TabletTargetInfoMessage {
  std::uint8_t flags{0};
  std::uint32_t target_width_px{0};
  std::uint32_t target_height_px{0};

  friend bool operator==(const TabletTargetInfoMessage&,
                         const TabletTargetInfoMessage&) = default;
};

inline constexpr std::uint8_t kColorProfileEncodingVersion = 1;
inline constexpr std::uint8_t kColorProfileFlagAck = 0x01;
// Signals that 10-bit/HDR could not be engaged and the stream fell back to
// 8-bit SDR.
inline constexpr std::uint8_t kColorProfileFlagFallback8Bit = 0x02;

enum class ColorProfileMode : std::uint8_t {
  Auto = 0,
  StandardSrgb = 1,
  DisplayP3 = 2,
};

enum class DynamicRangeMode : std::uint8_t {
  Sdr8Bit = 0,   // 8-bit SDR (default)
  Sdr10Bit = 1,  // 10-bit SDR (P010)
  Hdr10Pq = 2,   // True HDR10 (BT.2020 + ST.2084 PQ)
};

[[nodiscard]] constexpr bool is_known_dynamic_range_mode(
    DynamicRangeMode mode) noexcept {
  return static_cast<std::uint8_t>(mode) <=
         static_cast<std::uint8_t>(DynamicRangeMode::Hdr10Pq);
}

struct ColorProfileMessage {
  std::uint8_t flags{0};
  ColorProfileMode color_mode{ColorProfileMode::Auto};
  // Wire offset 3: DynamicRangeMode (0=Sdr8Bit, 1=Sdr10Bit, 2=Hdr10Pq).
  // For forward/backward compatibility with v1.20.0 and future revisions,
  // decode_color_profile() and encode_color_profile() preserve unknown byte
  // values verbatim.
  DynamicRangeMode dynamic_range_mode{DynamicRangeMode::Sdr8Bit};

  friend bool operator==(const ColorProfileMessage&,
                         const ColorProfileMessage&) = default;
};

[[nodiscard]] constexpr ColorProfileMessage sanitize_outgoing_color_profile(
    ColorProfileMessage message, bool peer_supports_hdr10) noexcept {
  if (!peer_supports_hdr10) {
    message.dynamic_range_mode = DynamicRangeMode::Sdr8Bit;
  }
  return message;
}

inline constexpr std::uint8_t kMicControlEncodingVersion = 1;
inline constexpr std::uint8_t kMicControlFlagAck = 0x01;
inline constexpr std::uint8_t kMicControlFlagAecNsEnabled = 0x02;
inline constexpr std::uint8_t kMicControlFlagPermissionDenied = 0x04;
inline constexpr std::uint8_t kMicControlFlagDriverUnavailable = 0x08;
inline constexpr std::uint8_t kDefaultMicChannels = 1;
inline constexpr std::uint32_t kDefaultMicSampleRateHz = 48000;
inline constexpr std::uint32_t kMinAudioSampleRateHz = 8000;
inline constexpr std::uint32_t kMaxAudioSampleRateHz = 192000;

enum class MicControlCommand : std::uint8_t {
  Start = 1,
  Stop = 2,
  Mute = 3,
  Unmute = 4,
  StatusReport = 5,
};

struct MicControlMessage {
  MicControlCommand command{MicControlCommand::Start};
  std::uint8_t flags{0};
  std::uint8_t channels{kDefaultMicChannels};
  std::uint32_t sample_rate_hz{kDefaultMicSampleRateHz};

  friend bool operator==(const MicControlMessage&,
                         const MicControlMessage&) = default;
};

inline constexpr std::uint8_t kLanVideoConfigEncodingVersion = 1;
inline constexpr std::uint8_t kLanVideoConfigFlagAck = 0x01;
inline constexpr std::uint8_t kLanVideoConfigFlagFallbackTcp = 0x02;
inline constexpr std::uint8_t kLanVideoConfigFlagMultiBlockUdp = 0x04;
inline constexpr std::uint8_t kLanVideoConfigFlagUdpAudio = 0x08;
inline constexpr std::uint8_t kLanVideoConfigValidFlagsMask =
    kLanVideoConfigFlagAck | kLanVideoConfigFlagFallbackTcp |
    kLanVideoConfigFlagMultiBlockUdp | kLanVideoConfigFlagUdpAudio;
inline constexpr std::uint16_t kLanMinShardPayload = 256;
inline constexpr std::uint16_t kLanMaxShardPayload = 1400;

enum class LanFecMode : std::uint8_t {
  Auto = 0,
  Off = 1,
  High = 2,
};

struct LanVideoConfigMessage {
  std::uint8_t version{kLanVideoConfigEncodingVersion};
  std::uint8_t flags{0};
  std::uint16_t udp_port{0};
  std::uint16_t max_shard_payload{1200};
  LanFecMode fec_mode{LanFecMode::Auto};
  std::uint8_t key_epoch{0};
  std::uint32_t video_stream_id{0};

  friend bool operator==(const LanVideoConfigMessage&,
                         const LanVideoConfigMessage&) = default;
};

inline constexpr std::uint8_t kLanTransportFeedbackEncodingVersion = 1;
inline constexpr std::uint32_t kLanMaxLossPpm = 1'000'000U;

struct LanTransportFeedbackMessage {
  std::uint8_t version{kLanTransportFeedbackEncodingVersion};
  std::uint8_t flags{0};
  std::uint32_t rtt_us{0};
  std::uint32_t jitter_us{0};
  std::uint32_t loss_ppm{0};
  std::uint32_t fec_recovered_frames{0};
  std::uint32_t unrecoverable_frames{0};
  std::uint32_t rx_bitrate_kbps{0};

  friend bool operator==(const LanTransportFeedbackMessage&,
                         const LanTransportFeedbackMessage&) = default;
};

inline constexpr std::uint8_t kTextInputEncodingVersion = 1;
inline constexpr std::size_t kTextInputHeaderSize = 4;
inline constexpr std::size_t kMaxTextInputBytes = 4000;

struct TextInputMessage {
  std::string text;

  friend bool operator==(const TextInputMessage&,
                         const TextInputMessage&) = default;
};

inline constexpr std::uint8_t kSessionReadinessEncodingVersion = 1;
inline constexpr std::size_t kSessionReadinessBodySize = 18;
inline constexpr std::uint8_t kReadinessFlagAck = 0x01;
inline constexpr std::uint8_t kReadinessFlagVideoMode = 0x02;
inline constexpr std::uint8_t kReadinessFlagLegacyPeer = 0x04;

enum class ReadinessStage : std::uint8_t {
  Waiting = 0,
  PacketsReceived = 1,
  DecodedOutput = 2,
  RenderCommitted = 3,
  SystemPresented = 4,
  InputChannelReady = 5,
  PeerUnsupported = 6,
  Failed = 7,
};

struct SessionReadinessMessage {
  std::uint8_t version{kSessionReadinessEncodingVersion};
  WorkMode work_mode{WorkMode::ExtendedDisplay};
  ReadinessStage stage{ReadinessStage::Waiting};
  std::uint8_t flags{0};
  std::uint32_t video_stream_id{0};
  std::uint32_t surface_generation{0};
  std::uint32_t config_generation{0};
  std::uint16_t reason_code{0};

  friend bool operator==(const SessionReadinessMessage&,
                         const SessionReadinessMessage&) = default;
};

inline constexpr std::uint8_t kInputShareControlEncodingVersion = 1;
inline constexpr std::size_t kInputShareControlHeaderSize = 13;
inline constexpr std::size_t kMaxInputShareHostIdentityHashBytes = 64;
inline constexpr std::uint8_t kInputShareFlagAck = 0x01;
inline constexpr std::uint8_t kInputShareFlagRequireActiveUsbHid = 0x02;
inline constexpr std::uint8_t kInputShareFlagEdgeCrossingAllowed = 0x04;

enum class InputShareAction : std::uint8_t {
  CapabilityProbe = 1,
  RequestConsent = 2,
  ConsentGrantOnce = 3,
  ConsentGrantAlways = 4,
  ConsentDeny = 5,
  Revoke = 6,
  FocusEnter = 7,
  FocusLeave = 8,
  EmergencyStop = 9,
  Heartbeat = 10,
  StatusSync = 11,
};

struct InputShareControlMessage {
  std::uint8_t version{kInputShareControlEncodingVersion};
  InputShareAction action{InputShareAction::CapabilityProbe};
  std::uint8_t flags{0};
  std::uint32_t auth_generation{0};
  std::uint32_t lease_ttl_ms{0};
  std::uint16_t reason_code{0};
  std::string host_identity_hash;

  friend bool operator==(const InputShareControlMessage&,
                         const InputShareControlMessage&) = default;
};

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_set_work_mode(
    const SetWorkModeMessage& message);
[[nodiscard]] Result<SetWorkModeMessage> decode_set_work_mode(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_stream_quality(
    const StreamQualityMessage& message);
[[nodiscard]] Result<StreamQualityMessage> decode_stream_quality(
    std::span<const std::uint8_t> body);
[[nodiscard]] std::string_view stream_quality_preset_name(
    StreamQualityPreset preset) noexcept;

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_tablet_target_info(
    const TabletTargetInfoMessage& message);
[[nodiscard]] Result<TabletTargetInfoMessage> decode_tablet_target_info(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_color_profile(
    const ColorProfileMessage& message);
[[nodiscard]] Result<ColorProfileMessage> decode_color_profile(
    std::span<const std::uint8_t> body);
[[nodiscard]] std::string_view color_profile_mode_name(
    ColorProfileMode mode) noexcept;
[[nodiscard]] std::string_view dynamic_range_mode_name(
    DynamicRangeMode mode) noexcept;

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_mic_control(
    const MicControlMessage& message);
[[nodiscard]] Result<MicControlMessage> decode_mic_control(
    std::span<const std::uint8_t> body);
[[nodiscard]] std::string_view mic_control_command_name(
    MicControlCommand command) noexcept;

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_lan_video_config(
    const LanVideoConfigMessage& message);
[[nodiscard]] Result<LanVideoConfigMessage> decode_lan_video_config(
    std::span<const std::uint8_t> body);
[[nodiscard]] std::string_view lan_fec_mode_name(LanFecMode mode) noexcept;

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_lan_transport_feedback(
    const LanTransportFeedbackMessage& message);
[[nodiscard]] Result<LanTransportFeedbackMessage> decode_lan_transport_feedback(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_text_input(
    const TextInputMessage& message);
[[nodiscard]] Result<TextInputMessage> decode_text_input(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_session_readiness(
    const SessionReadinessMessage& message);
[[nodiscard]] Result<SessionReadinessMessage> decode_session_readiness(
    std::span<const std::uint8_t> body);
[[nodiscard]] std::string_view readiness_stage_name(
    ReadinessStage stage) noexcept;

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_input_share_control(
    const InputShareControlMessage& message);
[[nodiscard]] Result<InputShareControlMessage> decode_input_share_control(
    std::span<const std::uint8_t> body);
[[nodiscard]] std::string_view input_share_action_name(
    InputShareAction action) noexcept;

[[nodiscard]] std::string_view work_mode_name(WorkMode mode) noexcept;
[[nodiscard]] std::string_view host_os_name(HostOs os) noexcept;
[[nodiscard]] std::string_view trackpad_backend_name(
    TrackpadBackend backend) noexcept;

}  // namespace deskmate::protocol
