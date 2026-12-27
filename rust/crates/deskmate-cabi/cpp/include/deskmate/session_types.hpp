#pragma once

#include "deskmate/protocol.hpp"
#include "deskmate/recovery.hpp"
#include "deskmate/scheduler.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deskmate::protocol {

inline constexpr std::uint64_t kHandshakeStageTimeoutNs = 2000000000ULL;
inline constexpr std::uint64_t kHeartbeatIntervalNs = 1000000000ULL;
inline constexpr std::uint64_t kKeyboardTrackpadKeepaliveIntervalNs = 8000000ULL;
inline constexpr std::uint64_t kPeerSilenceTimeoutNs = 3000000000ULL;
inline constexpr std::uint64_t kMinPauseGraceTimeoutNs = 30000000000ULL;
inline constexpr std::uint64_t kMaxPauseGraceTimeoutNs = 60000000000ULL;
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

[[nodiscard]] constexpr std::uint32_t encode_client_platform(
    ClientPlatform platform) noexcept {
  return static_cast<std::uint32_t>(platform);
}
[[nodiscard]] constexpr bool client_supports_extended_prepare(
    std::uint32_t raw) noexcept {
  return (raw & kClientConfigFlagExtendedPrepare) != 0;
}
[[nodiscard]] constexpr bool client_supports_clipboard_sync(
    std::uint32_t raw) noexcept {
  return (raw & kClientConfigFlagClipboardSync) != 0;
}
[[nodiscard]] constexpr bool client_supports_readiness_feedback(
    std::uint32_t raw) noexcept {
  return (raw & kClientConfigFlagReadinessFeedback) != 0;
}
[[nodiscard]] constexpr bool client_supports_input_share(
    std::uint32_t raw) noexcept {
  return (raw & kClientConfigFlagInputShare) != 0;
}
[[nodiscard]] constexpr ClientPlatform decode_client_platform(
    std::uint32_t raw) noexcept {
  const std::uint32_t p = raw & 0xFFU;
  return (p >= 1U && p <= 4U) ? static_cast<ClientPlatform>(p)
                              : ClientPlatform::Unknown;
}

inline constexpr std::uint16_t kRefreshHzCentiThreshold = 1000;

[[nodiscard]] inline double decode_refresh_hz(std::uint16_t raw) noexcept {
  return dm_proto_decode_refresh_hz(raw);
}
[[nodiscard]] inline std::uint16_t encode_refresh_hz(double hz) noexcept {
  return dm_proto_encode_refresh_hz(hz);
}
[[nodiscard]] inline std::string format_refresh_hz(std::uint16_t raw) {
  cabi_detail::OwnedBytesGuard out;
  (void)dm_proto_format_refresh_hz(raw, &out.buf);
  return out.to_string();
}

struct DisplayResolution {
  std::uint16_t width{};
  std::uint16_t height{};
  std::uint16_t refresh_hz{60};

  friend bool operator==(const DisplayResolution&,
                         const DisplayResolution&) = default;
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

  friend bool operator==(const NegotiatedStream&,
                         const NegotiatedStream&) = default;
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

namespace detail {
[[nodiscard]] inline DmStreamProfile to_c_profile(const StreamProfile& p) noexcept {
  return DmStreamProfile{static_cast<std::uint8_t>(p.encoder),
                         static_cast<std::uint8_t>(p.pixel_format),
                         DmDisplayResolution{p.resolution.width,
                                             p.resolution.height,
                                             p.resolution.refresh_hz}};
}
[[nodiscard]] inline StreamProfile from_c_profile(DmStreamProfile p) noexcept {
  return StreamProfile{static_cast<VideoEncoder>(p.encoder),
                       static_cast<PixelFormat>(p.pixel_format),
                       DisplayResolution{p.resolution.width,
                                         p.resolution.height,
                                         p.resolution.refresh_hz}};
}
struct CapsBuffers {
  std::vector<std::uint8_t> encoders;
  std::vector<std::uint8_t> pixel_formats;
  std::vector<DmDisplayResolution> resolutions;
  explicit CapsBuffers(const CapabilitySet& c) {
    encoders.reserve(c.encoders.size());
    for (auto e : c.encoders) encoders.push_back(static_cast<std::uint8_t>(e));
    pixel_formats.reserve(c.pixel_formats.size());
    for (auto p : c.pixel_formats)
      pixel_formats.push_back(static_cast<std::uint8_t>(p));
    resolutions.reserve(c.resolutions.size());
    for (const auto& r : c.resolutions) {
      resolutions.push_back(DmDisplayResolution{r.width, r.height, r.refresh_hz});
    }
  }
  [[nodiscard]] DmCapabilitySetView view() const noexcept {
    return DmCapabilitySetView{
        encoders.empty() ? nullptr : encoders.data(), encoders.size(),
        pixel_formats.empty() ? nullptr : pixel_formats.data(),
        pixel_formats.size(),
        resolutions.empty() ? nullptr : resolutions.data(), resolutions.size()};
  }
};
inline void copy_caps_from_view(DmCapabilitySetView v, CapabilitySet& out) {
  out.encoders.clear();
  if (v.encoders != nullptr) {
    out.encoders.reserve(v.encoders_len);
    for (std::size_t i = 0; i < v.encoders_len; ++i) {
      out.encoders.push_back(static_cast<VideoEncoder>(v.encoders[i]));
    }
  }
  out.pixel_formats.clear();
  if (v.pixel_formats != nullptr) {
    out.pixel_formats.reserve(v.pixel_formats_len);
    for (std::size_t i = 0; i < v.pixel_formats_len; ++i) {
      out.pixel_formats.push_back(static_cast<PixelFormat>(v.pixel_formats[i]));
    }
  }
  out.resolutions.clear();
  if (v.resolutions != nullptr) {
    out.resolutions.reserve(v.resolutions_len);
    for (std::size_t i = 0; i < v.resolutions_len; ++i) {
      const auto& r = v.resolutions[i];
      out.resolutions.push_back(
          DisplayResolution{r.width, r.height, r.refresh_hz});
    }
  }
}
}  // namespace detail

[[nodiscard]] inline std::string_view session_failure_name(
    SessionFailure failure) {
  return cabi_detail::to_string_view(
      dm_proto_session_failure_name(static_cast<std::uint8_t>(failure)));
}

[[nodiscard]] inline std::string_view session_state_name(SessionState state) {
  return cabi_detail::to_string_view(
      dm_proto_session_state_name(static_cast<std::uint8_t>(state)));
}

[[nodiscard]] inline bool should_restart_session_on_same_link(
    SessionFailure failure, bool device_answered) noexcept {
  return dm_proto_should_restart_session_on_same_link(
      static_cast<std::uint8_t>(failure), device_answered);
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_capabilities(
    const CapabilitySet& capabilities) {
  const detail::CapsBuffers bufs(capabilities);
  const DmCapabilitySetView view = bufs.view();
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_capabilities(&view, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<CapabilitySet> decode_capabilities(
    std::span<const std::uint8_t> bytes) {
  CapabilitySet out{};
  auto cb = [](void* ctx, DmCapabilitySetView view) {
    detail::copy_caps_from_view(view, *static_cast<CapabilitySet*>(ctx));
  };
  const DmProtoError err =
      dm_proto_decode_capabilities(cabi_detail::to_slice(bytes), &out, cb);
  if (err.code != 0) {
    return Result<CapabilitySet>::failure(detail::from_c_error(err));
  }
  return Result<CapabilitySet>::success(std::move(out));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_stream_profile(
    const StreamProfile& profile) {
  const DmStreamProfile c = detail::to_c_profile(profile);
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_stream_profile(&c, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<StreamProfile> decode_stream_profile(
    std::span<const std::uint8_t> bytes) {
  DmStreamProfile c{};
  const DmProtoError err =
      dm_proto_decode_stream_profile(cabi_detail::to_slice(bytes), &c);
  if (err.code != 0) {
    return Result<StreamProfile>::failure(detail::from_c_error(err));
  }
  return Result<StreamProfile>::success(detail::from_c_profile(c));
}

struct DecodedStreamPrepare {
  StreamProfile profile{};
  std::optional<HostCapabilities> host_capabilities;
};

[[nodiscard]] inline Result<std::vector<std::uint8_t>>
encode_stream_prepare_body(
    const StreamProfile& profile,
    const std::optional<HostCapabilities>& host_capabilities) {
  const DmStreamProfile cp = detail::to_c_profile(profile);
  const DmHostCapabilities hc =
      host_capabilities ? detail::to_c_host_caps(*host_capabilities)
                        : DmHostCapabilities{};
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err = dm_proto_encode_stream_prepare_body(
      &cp, host_capabilities.has_value(),
      host_capabilities.has_value() ? &hc : nullptr, &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

[[nodiscard]] inline Result<DecodedStreamPrepare> decode_stream_prepare_body(
    std::span<const std::uint8_t> bytes) {
  DmStreamProfile cp{};
  bool has_hc = false;
  DmHostCapabilities hc{};
  const DmProtoError err = dm_proto_decode_stream_prepare_body(
      cabi_detail::to_slice(bytes), &cp, &has_hc, &hc);
  if (err.code != 0) {
    return Result<DecodedStreamPrepare>::failure(detail::from_c_error(err));
  }
  DecodedStreamPrepare out{};
  out.profile = detail::from_c_profile(cp);
  if (has_hc) {
    out.host_capabilities = detail::from_c_host_caps(hc);
  }
  return Result<DecodedStreamPrepare>::success(out);
}

}  // namespace deskmate::protocol
