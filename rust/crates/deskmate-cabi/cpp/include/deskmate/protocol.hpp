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
inline constexpr std::uint8_t kColorProfileFlagFallback8Bit = 0x02;

enum class ColorProfileMode : std::uint8_t {
  Auto = 0,
  StandardSrgb = 1,
  DisplayP3 = 2,
};

enum class DynamicRangeMode : std::uint8_t {
  Sdr8Bit = 0,
  Sdr10Bit = 1,
  Hdr10Pq = 2,
};

[[nodiscard]] constexpr bool is_known_dynamic_range_mode(
    DynamicRangeMode mode) noexcept {
  return static_cast<std::uint8_t>(mode) <=
         static_cast<std::uint8_t>(DynamicRangeMode::Hdr10Pq);
}

struct ColorProfileMessage {
  std::uint8_t flags{0};
  ColorProfileMode color_mode{ColorProfileMode::Auto};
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
inline constexpr std::uint32_t kLanMaxLossPpm = 1000000U;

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

namespace detail {
[[nodiscard]] inline DmHostCapabilities to_c_host_caps(const HostCapabilities& c) noexcept {
  return DmHostCapabilities{static_cast<std::uint8_t>(c.host_os),
                            static_cast<std::uint8_t>(c.trackpad_backend),
                            c.input_capabilities};
}
[[nodiscard]] inline HostCapabilities from_c_host_caps(DmHostCapabilities c) noexcept {
  return HostCapabilities{static_cast<HostOs>(c.host_os),
                          static_cast<TrackpadBackend>(c.trackpad_backend),
                          c.input_capabilities};
}
[[nodiscard]] inline DmStreamQualityMessage to_c_sq(const StreamQualityMessage& m) noexcept {
  return DmStreamQualityMessage{static_cast<std::uint8_t>(m.preset),
                                static_cast<std::uint8_t>(m.chroma_hint),
                                m.max_bitrate_mbps, m.flags};
}
[[nodiscard]] inline StreamQualityMessage from_c_sq(DmStreamQualityMessage m) noexcept {
  return StreamQualityMessage{static_cast<StreamQualityPreset>(m.preset),
                              static_cast<StreamChromaHint>(m.chroma_hint),
                              m.max_bitrate_mbps, m.flags};
}
[[nodiscard]] inline DmColorProfileMessage to_c_cp(const ColorProfileMessage& m) noexcept {
  return DmColorProfileMessage{m.flags, static_cast<std::uint8_t>(m.color_mode),
                               static_cast<std::uint8_t>(m.dynamic_range_mode)};
}
[[nodiscard]] inline ColorProfileMessage from_c_cp(DmColorProfileMessage m) noexcept {
  return ColorProfileMessage{m.flags, static_cast<ColorProfileMode>(m.color_mode),
                             static_cast<DynamicRangeMode>(m.dynamic_range_mode)};
}
[[nodiscard]] inline DmMicControlMessage to_c_mic(const MicControlMessage& m) noexcept {
  return DmMicControlMessage{static_cast<std::uint8_t>(m.command), m.flags,
                             m.channels, m.sample_rate_hz};
}
[[nodiscard]] inline MicControlMessage from_c_mic(DmMicControlMessage m) noexcept {
  return MicControlMessage{static_cast<MicControlCommand>(m.command), m.flags,
                           m.channels, m.sample_rate_hz};
}
[[nodiscard]] inline DmLanVideoConfigMessage to_c_lvc(const LanVideoConfigMessage& m) noexcept {
  return DmLanVideoConfigMessage{m.version, m.flags, m.udp_port,
                                 m.max_shard_payload,
                                 static_cast<std::uint8_t>(m.fec_mode),
                                 m.key_epoch, m.video_stream_id};
}
[[nodiscard]] inline LanVideoConfigMessage from_c_lvc(DmLanVideoConfigMessage m) noexcept {
  return LanVideoConfigMessage{m.version, m.flags, m.udp_port,
                               m.max_shard_payload,
                               static_cast<LanFecMode>(m.fec_mode),
                               m.key_epoch, m.video_stream_id};
}
[[nodiscard]] inline DmLanTransportFeedbackMessage to_c_ltf(
    const LanTransportFeedbackMessage& m) noexcept {
  return DmLanTransportFeedbackMessage{
      m.version, m.flags, m.rtt_us, m.jitter_us, m.loss_ppm,
      m.fec_recovered_frames, m.unrecoverable_frames, m.rx_bitrate_kbps};
}
[[nodiscard]] inline LanTransportFeedbackMessage from_c_ltf(
    DmLanTransportFeedbackMessage m) noexcept {
  return LanTransportFeedbackMessage{
      m.version, m.flags, m.rtt_us, m.jitter_us, m.loss_ppm,
      m.fec_recovered_frames, m.unrecoverable_frames, m.rx_bitrate_kbps};
}
[[nodiscard]] inline DmSessionReadinessMessage to_c_sr(
    const SessionReadinessMessage& m) noexcept {
  return DmSessionReadinessMessage{
      m.version, static_cast<std::uint8_t>(m.work_mode),
      static_cast<std::uint8_t>(m.stage), m.flags, m.video_stream_id,
      m.surface_generation, m.config_generation, m.reason_code};
}
[[nodiscard]] inline SessionReadinessMessage from_c_sr(
    DmSessionReadinessMessage m) noexcept {
  return SessionReadinessMessage{
      m.version, static_cast<WorkMode>(m.work_mode),
      static_cast<ReadinessStage>(m.stage), m.flags, m.video_stream_id,
      m.surface_generation, m.config_generation, m.reason_code};
}
}  // namespace detail

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_set_work_mode(
    const SetWorkModeMessage& message) {
  const DmSetWorkModeMessage c{static_cast<std::uint8_t>(message.mode),
                               message.flags};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_set_work_mode(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<SetWorkModeMessage> decode_set_work_mode(
    std::span<const std::uint8_t> body) {
  DmSetWorkModeMessage c{};
  const DmProtoError err =
      dm_proto_decode_set_work_mode(cabi_detail::to_slice(body), &c);
  if (err.code != 0) {
    return Result<SetWorkModeMessage>::failure(detail::from_c_error(err));
  }
  return Result<SetWorkModeMessage>::success(
      SetWorkModeMessage{static_cast<WorkMode>(c.mode), c.flags});
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_stream_quality(
    const StreamQualityMessage& message) {
  const DmStreamQualityMessage c = detail::to_c_sq(message);
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_stream_quality(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<StreamQualityMessage> decode_stream_quality(
    std::span<const std::uint8_t> body) {
  DmStreamQualityMessage c{};
  const DmProtoError err =
      dm_proto_decode_stream_quality(cabi_detail::to_slice(body), &c);
  if (err.code != 0) {
    return Result<StreamQualityMessage>::failure(detail::from_c_error(err));
  }
  return Result<StreamQualityMessage>::success(detail::from_c_sq(c));
}

[[nodiscard]] inline std::string_view stream_quality_preset_name(
    StreamQualityPreset preset) noexcept {
  return cabi_detail::to_string_view(
      dm_proto_stream_quality_preset_name(static_cast<std::uint8_t>(preset)));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_tablet_target_info(
    const TabletTargetInfoMessage& message) {
  const DmTabletTargetInfoMessage c{message.flags, message.target_width_px,
                                    message.target_height_px};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_tablet_target_info(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<TabletTargetInfoMessage> decode_tablet_target_info(
    std::span<const std::uint8_t> body) {
  DmTabletTargetInfoMessage c{};
  const DmProtoError err =
      dm_proto_decode_tablet_target_info(cabi_detail::to_slice(body), &c);
  if (err.code != 0) {
    return Result<TabletTargetInfoMessage>::failure(detail::from_c_error(err));
  }
  return Result<TabletTargetInfoMessage>::success(
      TabletTargetInfoMessage{c.flags, c.target_width_px, c.target_height_px});
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_color_profile(
    const ColorProfileMessage& message) {
  const DmColorProfileMessage c = detail::to_c_cp(message);
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_color_profile(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<ColorProfileMessage> decode_color_profile(
    std::span<const std::uint8_t> body) {
  DmColorProfileMessage c{};
  const DmProtoError err =
      dm_proto_decode_color_profile(cabi_detail::to_slice(body), &c);
  if (err.code != 0) {
    return Result<ColorProfileMessage>::failure(detail::from_c_error(err));
  }
  return Result<ColorProfileMessage>::success(detail::from_c_cp(c));
}

[[nodiscard]] inline std::string_view color_profile_mode_name(
    ColorProfileMode mode) noexcept {
  return cabi_detail::to_string_view(
      dm_proto_color_profile_mode_name(static_cast<std::uint8_t>(mode)));
}

[[nodiscard]] inline std::string_view dynamic_range_mode_name(
    DynamicRangeMode mode) noexcept {
  return cabi_detail::to_string_view(
      dm_proto_dynamic_range_mode_name(static_cast<std::uint8_t>(mode)));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_mic_control(
    const MicControlMessage& message) {
  const DmMicControlMessage c = detail::to_c_mic(message);
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_mic_control(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<MicControlMessage> decode_mic_control(
    std::span<const std::uint8_t> body) {
  DmMicControlMessage c{};
  const DmProtoError err =
      dm_proto_decode_mic_control(cabi_detail::to_slice(body), &c);
  if (err.code != 0) {
    return Result<MicControlMessage>::failure(detail::from_c_error(err));
  }
  return Result<MicControlMessage>::success(detail::from_c_mic(c));
}

[[nodiscard]] inline std::string_view mic_control_command_name(
    MicControlCommand command) noexcept {
  return cabi_detail::to_string_view(
      dm_proto_mic_control_command_name(static_cast<std::uint8_t>(command)));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_lan_video_config(
    const LanVideoConfigMessage& message) {
  const DmLanVideoConfigMessage c = detail::to_c_lvc(message);
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_lan_video_config(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<LanVideoConfigMessage> decode_lan_video_config(
    std::span<const std::uint8_t> body) {
  DmLanVideoConfigMessage c{};
  const DmProtoError err =
      dm_proto_decode_lan_video_config(cabi_detail::to_slice(body), &c);
  if (err.code != 0) {
    return Result<LanVideoConfigMessage>::failure(detail::from_c_error(err));
  }
  return Result<LanVideoConfigMessage>::success(detail::from_c_lvc(c));
}

[[nodiscard]] inline std::string_view lan_fec_mode_name(
    LanFecMode mode) noexcept {
  return cabi_detail::to_string_view(
      dm_proto_lan_fec_mode_name(static_cast<std::uint8_t>(mode)));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_lan_transport_feedback(const LanTransportFeedbackMessage& message) {
  const DmLanTransportFeedbackMessage c = detail::to_c_ltf(message);
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_lan_transport_feedback(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<LanTransportFeedbackMessage>
decode_lan_transport_feedback(std::span<const std::uint8_t> body) {
  DmLanTransportFeedbackMessage c{};
  const DmProtoError err =
      dm_proto_decode_lan_transport_feedback(cabi_detail::to_slice(body), &c);
  if (err.code != 0) {
    return Result<LanTransportFeedbackMessage>::failure(
        detail::from_c_error(err));
  }
  return Result<LanTransportFeedbackMessage>::success(detail::from_c_ltf(c));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_text_input(
    const TextInputMessage& message) {
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err =
      dm_proto_encode_text_input(cabi_detail::to_slice(message.text), &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<TextInputMessage> decode_text_input(
    std::span<const std::uint8_t> body) {
  cabi_detail::OwnedBytesGuard text;
  const DmProtoError err =
      dm_proto_decode_text_input(cabi_detail::to_slice(body), &text.buf);
  if (err.code != 0) {
    return Result<TextInputMessage>::failure(detail::from_c_error(err));
  }
  return Result<TextInputMessage>::success(TextInputMessage{text.to_string()});
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_session_readiness(
    const SessionReadinessMessage& message) {
  const DmSessionReadinessMessage c = detail::to_c_sr(message);
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_session_readiness(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<SessionReadinessMessage> decode_session_readiness(
    std::span<const std::uint8_t> body) {
  DmSessionReadinessMessage c{};
  const DmProtoError err =
      dm_proto_decode_session_readiness(cabi_detail::to_slice(body), &c);
  if (err.code != 0) {
    return Result<SessionReadinessMessage>::failure(detail::from_c_error(err));
  }
  return Result<SessionReadinessMessage>::success(detail::from_c_sr(c));
}

[[nodiscard]] inline std::string_view readiness_stage_name(
    ReadinessStage stage) noexcept {
  return cabi_detail::to_string_view(
      dm_proto_readiness_stage_name(static_cast<std::uint8_t>(stage)));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_input_share_control(const InputShareControlMessage& message) {
  const DmInputShareControlMessage c{
      message.version,
      static_cast<std::uint8_t>(message.action),
      message.flags,
      message.auth_generation,
      message.lease_ttl_ms,
      message.reason_code,
      cabi_detail::to_slice(message.host_identity_hash)};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_input_share_control(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<InputShareControlMessage>
decode_input_share_control(std::span<const std::uint8_t> body) {
  DmInputShareControlMessage c{};
  cabi_detail::OwnedBytesGuard hash;
  const DmProtoError err = dm_proto_decode_input_share_control(
      cabi_detail::to_slice(body), &c, &hash.buf);
  if (err.code != 0) {
    return Result<InputShareControlMessage>::failure(detail::from_c_error(err));
  }
  return Result<InputShareControlMessage>::success(InputShareControlMessage{
      c.version, static_cast<InputShareAction>(c.action), c.flags,
      c.auth_generation, c.lease_ttl_ms, c.reason_code, hash.to_string()});
}

[[nodiscard]] inline std::string_view input_share_action_name(
    InputShareAction action) noexcept {
  return cabi_detail::to_string_view(
      dm_proto_input_share_action_name(static_cast<std::uint8_t>(action)));
}

[[nodiscard]] inline std::string_view work_mode_name(WorkMode mode) noexcept {
  return cabi_detail::to_string_view(
      dm_proto_work_mode_name(static_cast<std::uint8_t>(mode)));
}

[[nodiscard]] inline std::string_view host_os_name(HostOs os) noexcept {
  return cabi_detail::to_string_view(
      dm_proto_host_os_name(static_cast<std::uint8_t>(os)));
}

[[nodiscard]] inline std::string_view trackpad_backend_name(
    TrackpadBackend backend) noexcept {
  return cabi_detail::to_string_view(
      dm_proto_trackpad_backend_name(static_cast<std::uint8_t>(backend)));
}

}  // namespace deskmate::protocol
