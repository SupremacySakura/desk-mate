#pragma once

#include "deskmate/protocol.hpp"
#include "deskmate/recovery.hpp"
#include "deskmate/scheduler.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::protocol {

inline constexpr std::uint64_t kHandshakeStageTimeoutNs = 2'000'000'000ULL;
inline constexpr std::uint64_t kHeartbeatIntervalNs = 1'000'000'000ULL;
inline constexpr std::uint64_t kKeyboardTrackpadKeepaliveIntervalNs = 8'000'000ULL;
inline constexpr std::uint64_t kPeerSilenceTimeoutNs = 3'000'000'000ULL;
inline constexpr std::uint64_t kMinPauseGraceTimeoutNs = 30'000'000'000ULL;
inline constexpr std::uint64_t kMaxPauseGraceTimeoutNs = 60'000'000'000ULL;
inline constexpr std::uint64_t kDefaultPauseGraceTimeoutNs =
    kMinPauseGraceTimeoutNs;
inline constexpr std::size_t kDefaultVideoFragmentPayload = 32U * 1024U;
inline constexpr std::size_t kMaxCapabilityItems = 8;
inline constexpr std::size_t kMaxQueuedInputEvents = 256;
inline constexpr std::size_t kMaxQueuedTextInputMessages = 64;
inline constexpr std::size_t kMaxQueuedReadinessMessages = 64;
inline constexpr std::size_t kMaxQueuedInputShareControlMessages = 64;
inline constexpr std::size_t kMaxQueuedAudioFrames = 8;

enum class VideoEncoder : std::uint8_t {
  H264 = 1,
  Hevc = 2,
};

enum class PixelFormat : std::uint8_t {
  Nv12 = 1,
  P010 = 2,
  Bgra8 = 3,
};

[[nodiscard]] constexpr bool is_pixel_format_compatible_with_encoder(
    VideoEncoder encoder, PixelFormat format) noexcept {
  return format != PixelFormat::P010 || encoder == VideoEncoder::Hevc;
}

struct EffectiveDynamicRange {
  DynamicRangeMode mode{DynamicRangeMode::Sdr8Bit};
  bool fallback_8bit{false};

  friend bool operator==(const EffectiveDynamicRange&,
                         const EffectiveDynamicRange&) = default;
};

[[nodiscard]] constexpr EffectiveDynamicRange effective_dynamic_range_mode(
    DynamicRangeMode requested, bool peer_supports_hdr10,
    VideoEncoder active_encoder, PixelFormat active_pixel_format) noexcept {
  if (requested == DynamicRangeMode::Sdr8Bit) {
    return EffectiveDynamicRange{DynamicRangeMode::Sdr8Bit, false};
  }
  if (!is_known_dynamic_range_mode(requested) || !peer_supports_hdr10 ||
      active_encoder != VideoEncoder::Hevc ||
      active_pixel_format != PixelFormat::P010) {
    return EffectiveDynamicRange{DynamicRangeMode::Sdr8Bit, true};
  }
  return EffectiveDynamicRange{requested, false};
}

enum class ClientPlatform : std::uint8_t {
  Unknown = 0,
  HarmonyOS = 1,
  Android = 2,
  MacOS = 3,
  Windows = 4,
};

[[nodiscard]] inline std::string_view client_platform_name(
    ClientPlatform platform) noexcept {
  switch (platform) {
    case ClientPlatform::HarmonyOS:
      return "harmonyos";
    case ClientPlatform::Android:
      return "android";
    case ClientPlatform::MacOS:
      return "macos";
    case ClientPlatform::Windows:
      return "windows";
    case ClientPlatform::Unknown:
      return "unknown";
  }
  return "unknown";
}

inline constexpr std::uint32_t kClientConfigFlagExtendedPrepare = 0x0100U;
inline constexpr std::uint32_t kClientConfigFlagClipboardSync = 0x0200U;
inline constexpr std::uint32_t kClientConfigFlagReadinessFeedback = 0x0400U;
inline constexpr std::uint32_t kClientConfigFlagInputShare = 0x0800U;

[[nodiscard]] inline std::uint32_t encode_client_platform(
    ClientPlatform platform) noexcept {
  return static_cast<std::uint32_t>(platform);
}

[[nodiscard]] inline bool client_supports_extended_prepare(
    std::uint32_t raw) noexcept {
  return (raw & kClientConfigFlagExtendedPrepare) != 0;
}

[[nodiscard]] inline bool client_supports_clipboard_sync(
    std::uint32_t raw) noexcept {
  return (raw & kClientConfigFlagClipboardSync) != 0;
}

[[nodiscard]] inline bool client_supports_readiness_feedback(
    std::uint32_t raw) noexcept {
  return (raw & kClientConfigFlagReadinessFeedback) != 0;
}

[[nodiscard]] inline bool client_supports_input_share(
    std::uint32_t raw) noexcept {
  return (raw & kClientConfigFlagInputShare) != 0;
}

[[nodiscard]] inline ClientPlatform decode_client_platform(
    std::uint32_t raw) noexcept {
  switch (raw & 0xFFU) {
    case static_cast<std::uint32_t>(ClientPlatform::HarmonyOS):
      return ClientPlatform::HarmonyOS;
    case static_cast<std::uint32_t>(ClientPlatform::Android):
      return ClientPlatform::Android;
    case static_cast<std::uint32_t>(ClientPlatform::MacOS):
      return ClientPlatform::MacOS;
    case static_cast<std::uint32_t>(ClientPlatform::Windows):
      return ClientPlatform::Windows;
    default:
      return ClientPlatform::Unknown;
  }
}

// Wire encoding for DisplayResolution::refresh_hz (uint16_t):
// - Values < 1000 represent integer Hz (e.g. 60, 90, 120, 144).
// - Values >= 1000 represent centi-Hz (Hz * 100), e.g. 5994 -> 59.94 Hz,
//   11988 -> 119.88 Hz.
inline constexpr std::uint16_t kRefreshHzCentiThreshold = 1000;

[[nodiscard]] inline double decode_refresh_hz(std::uint16_t raw) noexcept {
  if (raw == 0) {
    return 0.0;
  }
  return raw >= kRefreshHzCentiThreshold
             ? static_cast<double>(raw) / 100.0
             : static_cast<double>(raw);
}

[[nodiscard]] inline std::uint16_t encode_refresh_hz(double hz) noexcept {
  if (!(hz > 0.0)) {
    return 0;
  }
  const double rounded_int = std::round(hz);
  if (std::fabs(hz - rounded_int) < 0.005 && rounded_int >= 1.0 &&
      rounded_int < static_cast<double>(kRefreshHzCentiThreshold)) {
    return static_cast<std::uint16_t>(rounded_int);
  }
  const double centi = std::round(hz * 100.0);
  if (centi >= static_cast<double>(kRefreshHzCentiThreshold) &&
      centi <= 65535.0) {
    return static_cast<std::uint16_t>(centi);
  }
  return static_cast<std::uint16_t>(std::clamp(rounded_int, 1.0, 999.0));
}

[[nodiscard]] inline std::string format_refresh_hz(std::uint16_t raw) {
  if (raw == 0) {
    return "0";
  }
  if (raw < kRefreshHzCentiThreshold) {
    return std::to_string(raw);
  }
  const unsigned int whole = raw / 100U;
  const unsigned int frac = raw % 100U;
  if (frac == 0U) {
    return std::to_string(whole);
  }
  char buf[32];
  if (frac % 10U == 0U) {
    std::snprintf(buf, sizeof(buf), "%u.%u", whole, frac / 10U);
  } else {
    std::snprintf(buf, sizeof(buf), "%u.%02u", whole, frac);
  }
  return std::string(buf);
}

struct DisplayResolution {
  std::uint16_t width{};
  std::uint16_t height{};
  std::uint16_t refresh_hz{60};

  friend bool operator==(const DisplayResolution&, const DisplayResolution&) = default;
};

struct CapabilitySet {
  std::vector<VideoEncoder> encoders;
  std::vector<PixelFormat> pixel_formats;
  std::vector<DisplayResolution> resolutions;
};

struct StreamProfile {
  VideoEncoder encoder{VideoEncoder::H264};
  PixelFormat pixel_format{PixelFormat::Nv12};
  DisplayResolution resolution{};

  friend bool operator==(const StreamProfile&, const StreamProfile&) = default;
};

[[nodiscard]] constexpr bool is_stream_profile_compatible(
    const StreamProfile& profile) noexcept {
  return is_pixel_format_compatible_with_encoder(profile.encoder,
                                                 profile.pixel_format);
}

struct NegotiatedStream {
  StreamProfile profile{};
  std::uint32_t config_id{};
  std::uint32_t video_stream_id{};

  friend bool operator==(const NegotiatedStream&, const NegotiatedStream&) = default;
};

struct ReceivedVideoFrame {
  Header header{};
  std::vector<std::uint8_t> payload;
  std::uint64_t surface_generation{};
  std::optional<std::uint32_t> recovery_id;
};

struct ReceivedAudioFrame {
  Header header{};
  AudioFrame frame{};
};

struct ReceivedTouchBarMessage {
  ControlOpcode opcode{ControlOpcode::TouchBarSubscribe};
  std::vector<std::uint8_t> body;
};

using ReceivedClipboardText = ReassembledClipboardText;

enum class SessionState {
  Idle,
  AwaitingClientHello,
  AwaitingPrepare,
  AwaitingReady,
  AwaitingCommit,
  AwaitingCommitted,
  AwaitingFirstIdr,
  Streaming,
  Paused,
  Reconfiguring,
  Stopping,
  Stopped,
  Failed,
};

enum class SessionFailure : std::uint8_t {
  None = 0,
  UnsupportedProtocolRevision = 1,
  NoCommonCapabilities = 2,
  InvalidConfiguration = 3,
  MalformedControlMessage = 4,
  UnexpectedMessage = 5,
  HelloTimeout = 6,
  ReadyTimeout = 7,
  CommittedTimeout = 8,
  PrepareTimeout = 9,
  CommitTimeout = 10,
  InitialIdrTimeout = 11,
  PrepareFailed = 12,
  CommitFailed = 13,
  DisplayError = 14,
  IoError = 15,
  InvalidWireData = 16,
  HeartbeatTimeout = 17,
  PauseGraceExpired = 18,
  SystemSleep = 19,
  PeerReconnect = 20,
  PeerDisconnected = 21,
};

enum class VideoSendStatus {
  Sent,
  NotStreaming,
  Paused,
  Stopping,
  VideoUnavailable,
  IdrRequired,
  EmptyPayload,
  InvalidArgument,
  SessionFailed,
};

enum class AudioSendStatus {
  Sent,
  NotStreaming,
  Paused,
  Stopping,
  EmptyPayload,
  InvalidArgument,
  SessionFailed,
};

enum class ClipboardSendStatus {
  Sent,
  NotNegotiated,
  NotStreaming,
  EmptyPayload,
  TooLarge,
  InvalidUtf8,
  SessionFailed,
};

enum class SessionCommandStatus {
  Ok,
  InvalidState,
  InvalidArgument,
  Duplicate,
  DisplayUnavailable,
};

enum class HostVideoState {
  Inactive,
  Active,
  Paused,
  ScreenLocked,
  RecordingPermissionRevoked,
  DisplayError,
  AwaitingResume,
  Sleeping,
  Stopping,
  Stopped,
};

enum class HostInputState {
  Inactive,
  Active,
  Paused,
  ScreenLocked,
  AccessibilityPermissionRevoked,
  DisplayError,
  AwaitingResume,
  Sleeping,
  Stopping,
  Stopped,
};

enum class HostEvent {
  ScreenLocked,
  ScreenUnlocked,
  WillSleep,
  ScreenRecordingPermissionRevoked,
  AccessibilityPermissionRevoked,
  DisplayError,
};

enum class ReconfigurationPhase {
  Preparing,
  AwaitingReady,
  AwaitingCommitted,
  AwaitingFirstIdr,
  Completed,
  Failed,
};

struct ReconfigurationStatus {
  std::uint32_t config_id{};
  ReconfigurationPhase phase{ReconfigurationPhase::Preparing};
  std::optional<SessionFailure> failure;
  bool resuming{};
};

enum class BoundaryResult {
  Ok,
  DisplayError,
  Failed,
};

struct SessionLimits {
  std::uint64_t stage_timeout_ns{kHandshakeStageTimeoutNs};
  // Zero falls back to `stage_timeout_ns`.
  std::uint64_t initial_idr_timeout_ns{0};
  std::uint64_t pause_grace_timeout_ns{kDefaultPauseGraceTimeoutNs};
  std::size_t video_fragment_payload{kDefaultVideoFragmentPayload};
};

struct HostSessionConfig {
  CapabilitySet capabilities;
  std::uint32_t video_stream_id{};
  std::uint32_t initial_config_id{1};
  std::uint32_t protocol_revision{kProtocolRevision};
  SessionLimits limits{};
  SendSchedulerConfig scheduler{};
  // When true, accept the peer's preferred resolution instead of requiring it
  // to appear in `capabilities.resolutions` (used when Host auto-creates a
  // virtual display sized to match the connected tablet).
  bool accept_device_resolution{false};
  HostCapabilities host_capabilities{};
};

struct DeviceSessionConfig {
  std::uint32_t session_nonce{};
  CapabilitySet capabilities;
  std::uint32_t protocol_revision{kProtocolRevision};
  ClientPlatform client_platform{ClientPlatform::Unknown};
  SessionLimits limits{};
  DeviceRecoveryConfig recovery{};
  bool supports_clipboard_sync{true};
  bool supports_readiness_feedback{false};
  bool supports_input_share{false};
};

class DeviceBoundary {
 public:
  DeviceBoundary() = default;
  DeviceBoundary(const DeviceBoundary&) = delete;
  DeviceBoundary& operator=(const DeviceBoundary&) = delete;
  virtual ~DeviceBoundary() = default;

  [[nodiscard]] virtual BoundaryResult prepare_stream(
      const StreamProfile& profile, std::uint32_t config_id) = 0;
  [[nodiscard]] virtual BoundaryResult commit_stream(
      const StreamProfile& profile, std::uint32_t config_id,
      std::uint32_t video_stream_id) = 0;
  virtual void discard_prepared_stream(std::uint32_t) {}
  virtual void rollback_stream(std::uint32_t, std::uint32_t) {}
  virtual void release_stream(std::uint32_t, std::uint32_t) {}
  virtual void drain_callbacks() {}
};

class HostBoundary {
 public:
  HostBoundary() = default;
  HostBoundary(const HostBoundary&) = delete;
  HostBoundary& operator=(const HostBoundary&) = delete;
  virtual ~HostBoundary() = default;

  virtual void set_capture_encoding_intent(bool) {}
  virtual void set_input_injection_intent(bool) {}
  virtual void destroy_extended_display() {}
  virtual void drain_callbacks() {}
};

[[nodiscard]] std::string_view session_failure_name(SessionFailure failure);
[[nodiscard]] std::string_view session_state_name(SessionState state);
[[nodiscard]] bool should_restart_session_on_same_link(
    SessionFailure failure, bool device_answered) noexcept;

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_capabilities(
    const CapabilitySet& capabilities);
[[nodiscard]] Result<CapabilitySet> decode_capabilities(
    std::span<const std::uint8_t> bytes);
[[nodiscard]] Result<std::vector<std::uint8_t>> encode_stream_profile(
    const StreamProfile& profile);
[[nodiscard]] Result<StreamProfile> decode_stream_profile(
    std::span<const std::uint8_t> bytes);

struct DecodedStreamPrepare {
  StreamProfile profile{};
  std::optional<HostCapabilities> host_capabilities;
};

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_stream_prepare_body(
    const StreamProfile& profile,
    const std::optional<HostCapabilities>& host_capabilities);
[[nodiscard]] Result<DecodedStreamPrepare> decode_stream_prepare_body(
    std::span<const std::uint8_t> bytes);

}  // namespace deskmate::protocol
