#pragma once

#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/protocol.hpp"
#include "deskmate/recovery.hpp"
#include "deskmate/scheduler.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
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
inline constexpr std::size_t kMaxQueuedAudioFrames = 16;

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

class SurfaceReferenceOps {
 public:
  SurfaceReferenceOps() = default;
  SurfaceReferenceOps(const SurfaceReferenceOps&) = delete;
  SurfaceReferenceOps& operator=(const SurfaceReferenceOps&) = delete;
  virtual ~SurfaceReferenceOps() = default;

  virtual void add_reference() = 0;
  virtual void remove_reference() = 0;
};

class SurfaceOwner;

class SurfaceLease {
 public:
  SurfaceLease() = default;
  ~SurfaceLease();
  SurfaceLease(const SurfaceLease&) = delete;
  SurfaceLease& operator=(const SurfaceLease&) = delete;
  SurfaceLease(SurfaceLease&& other) noexcept;
  SurfaceLease& operator=(SurfaceLease&& other) noexcept;

  void release() noexcept;
  [[nodiscard]] bool holds_reference() const noexcept;
  [[nodiscard]] bool can_render() const noexcept;
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }

 private:
  friend class SurfaceOwner;
  struct State;
  SurfaceLease(std::shared_ptr<State> state, std::uint64_t generation);

  std::shared_ptr<State> state_;
  std::uint64_t generation_{};
  bool released_{true};
};

class SurfaceOwner {
 public:
  explicit SurfaceOwner(SurfaceReferenceOps* reference_ops = nullptr);
  explicit SurfaceOwner(std::shared_ptr<SurfaceReferenceOps> reference_ops);
  ~SurfaceOwner();
  SurfaceOwner(const SurfaceOwner&) = delete;
  SurfaceOwner& operator=(const SurfaceOwner&) = delete;

  [[nodiscard]] std::uint64_t attach();
  void invalidate() noexcept;
  [[nodiscard]] bool available() const noexcept;
  [[nodiscard]] std::uint64_t generation() const noexcept;
  [[nodiscard]] std::size_t reference_count() const noexcept;
  [[nodiscard]] std::optional<SurfaceLease> acquire();
  [[nodiscard]] bool can_render(std::uint64_t generation) const noexcept;

 private:
  struct State;
  std::shared_ptr<State> state_;
};

// ArkTS owns the USBAccessoryHandle; C++ only borrows the descriptor for the
// lifetime of a session and must never close it (ADR 0004). This type therefore
// has no close path: it can be invalidated but never releases the descriptor.
class BorrowedAccessoryFd {
 public:
  explicit BorrowedAccessoryFd(int descriptor) noexcept;
  ~BorrowedAccessoryFd() = default;
  BorrowedAccessoryFd(const BorrowedAccessoryFd&) = delete;
  BorrowedAccessoryFd& operator=(const BorrowedAccessoryFd&) = delete;
  BorrowedAccessoryFd(BorrowedAccessoryFd&& other) noexcept;
  BorrowedAccessoryFd& operator=(BorrowedAccessoryFd&& other) noexcept;

  // Stops lending the descriptor without closing it; the owner is untouched.
  void invalidate() noexcept;
  [[nodiscard]] int borrow_fd() const noexcept { return descriptor_; }
  [[nodiscard]] bool valid() const noexcept { return descriptor_ >= 0; }

 private:
  int descriptor_{-1};
};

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

enum class ClockMessageKind : std::uint8_t {
  Request = 1,
  Response = 2,
};

struct ClockMessage {
  ClockMessageKind kind{ClockMessageKind::Request};
  std::uint64_t t0_ns{};
  std::uint64_t t1_ns{};
  std::uint64_t t2_ns{};
};

struct ClockSample {
  std::uint64_t t0_host_ns{};
  std::uint64_t t1_device_ns{};
  std::uint64_t t2_device_ns{};
  std::uint64_t t3_host_ns{};
};

struct ClockEstimate {
  std::int64_t offset_ns{};
  std::uint64_t rtt_ns{};
  std::int64_t drift_ppb{};
  std::uint64_t error_bound_ns{};
  std::size_t sample_count{};
};

class ClockSyncEstimator {
 public:
  [[nodiscard]] bool observe(const ClockSample& sample);
  [[nodiscard]] const std::optional<ClockEstimate>& estimate() const {
    return estimate_;
  }

 private:
  std::optional<ClockEstimate> estimate_;
  std::optional<std::uint64_t> first_host_midpoint_ns_;
  std::optional<std::int64_t> first_offset_ns_;
  std::size_t sample_count_{};
};

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_clock_message(
    const ClockMessage& message);
[[nodiscard]] Result<ClockMessage> decode_clock_message(
    std::span<const std::uint8_t> bytes);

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

class HostSession {
 public:
  HostSession(ByteIo& io, MonotonicClock& clock, HostSessionConfig config,
              HostBoundary* boundary = nullptr);
  ~HostSession();

  HostSession(const HostSession&) = delete;
  HostSession& operator=(const HostSession&) = delete;

  void start();
  void pump();

  [[nodiscard]] SessionState state() const;
  [[nodiscard]] bool is_terminal() const;
  [[nodiscard]] std::optional<SessionFailure> failure() const;
  [[nodiscard]] std::string_view failure_detail() const;
  [[nodiscard]] std::uint32_t session_nonce() const;
  [[nodiscard]] const std::optional<NegotiatedStream>& negotiated_stream() const;
  [[nodiscard]] const std::optional<NegotiatedStream>& active_video_stream()
      const;
  [[nodiscard]] const std::optional<CapabilitySet>& peer_capabilities() const;
  [[nodiscard]] ClientPlatform peer_platform() const;
  [[nodiscard]] const std::optional<SchedulerIdrRequest>& pending_idr_request()
      const;
  [[nodiscard]] bool has_pending_output() const;
  [[nodiscard]] std::size_t pending_video_bytes() const;
  [[nodiscard]] bool capture_encoding_intent() const;
  [[nodiscard]] bool input_injection_intent() const;
  [[nodiscard]] bool pause_acknowledged() const;
  [[nodiscard]] bool extended_display_present() const;
  [[nodiscard]] WorkMode work_mode() const;
  void set_mirror_available(bool available);
  [[nodiscard]] bool mirror_available() const;
  [[nodiscard]] SessionCommandStatus set_work_mode(WorkMode mode);
  [[nodiscard]] StreamQualityMessage stream_quality() const;
  [[nodiscard]] std::uint64_t stream_quality_revision() const;
  void set_host_capabilities(HostCapabilities capabilities);
  [[nodiscard]] HostVideoState video_state() const;
  [[nodiscard]] HostInputState input_state() const;
  [[nodiscard]] SessionCommandStatus handle_host_event(HostEvent event);
  void request_disconnect();
  void request_stop();
  void complete_stop();
  void stop();
  [[nodiscard]] SessionCommandStatus pause();
  [[nodiscard]] SessionCommandStatus resume(const StreamProfile& profile,
                                           std::uint32_t config_id,
                                           std::uint32_t video_stream_id);
  [[nodiscard]] SessionCommandStatus reconfigure(
      const StreamProfile& profile, std::uint32_t config_id,
      std::uint32_t video_stream_id);
  [[nodiscard]] SessionCommandStatus request_clock_sync();
  [[nodiscard]] const std::optional<ReconfigurationStatus>& reconfiguration() const;
  [[nodiscard]] const std::optional<ClockEstimate>& clock_estimate() const;
  [[nodiscard]] VideoSendStatus send_video_frame(
      std::span<const std::uint8_t> payload, std::uint64_t timestamp_us,
      bool keyframe);
  [[nodiscard]] AudioSendStatus send_audio_frame(const AudioFrame& frame,
                                                 std::uint64_t timestamp_us);
  [[nodiscard]] std::vector<ReceivedAudioFrame> take_uplink_audio_frames();
  // Returns only events accepted while `Streaming` and while input injection is
  // permitted by the current Host state.
  [[nodiscard]] std::vector<InputEvent> take_input_events();
  [[nodiscard]] std::vector<PenInputEvent> take_pen_input_events();
  [[nodiscard]] SessionCommandStatus send_tablet_target_info(
      const TabletTargetInfoMessage& info);
  [[nodiscard]] const std::optional<TabletTargetInfoMessage>&
  tablet_target_info() const;
  [[nodiscard]] SessionCommandStatus send_touch_bar_message(
      ControlOpcode opcode, std::span<const std::uint8_t> body);
  [[nodiscard]] std::vector<ReceivedTouchBarMessage> take_touch_bar_messages();
  [[nodiscard]] bool peer_supports_clipboard_sync() const;
  [[nodiscard]] bool clipboard_sync_negotiated() const;
  [[nodiscard]] ClipboardSendStatus send_clipboard_text(std::string_view utf8);
  [[nodiscard]] std::vector<ReceivedClipboardText> take_clipboard_texts();
  [[nodiscard]] SessionCommandStatus send_color_profile(
      const ColorProfileMessage& message);
  [[nodiscard]] std::vector<ColorProfileMessage> take_color_profile_messages();
  [[nodiscard]] ColorProfileMessage color_profile() const;
  [[nodiscard]] std::uint64_t color_profile_revision() const;
  [[nodiscard]] SessionCommandStatus send_mic_control(
      const MicControlMessage& message);
  [[nodiscard]] std::vector<MicControlMessage> take_mic_control_messages();
  [[nodiscard]] SessionCommandStatus send_lan_video_config(
      const LanVideoConfigMessage& message);
  [[nodiscard]] std::vector<LanVideoConfigMessage>
  take_lan_video_config_messages();
  [[nodiscard]] const std::optional<LanVideoConfigMessage>& lan_video_config()
      const;
  [[nodiscard]] std::uint64_t lan_video_config_revision() const;
  [[nodiscard]] SessionCommandStatus send_lan_transport_feedback(
      const LanTransportFeedbackMessage& message);
  [[nodiscard]] std::vector<LanTransportFeedbackMessage>
  take_lan_transport_feedback_messages();
  [[nodiscard]] const std::optional<LanTransportFeedbackMessage>&
  last_lan_transport_feedback() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

class DeviceSession {
 public:
  DeviceSession(ByteIo& io, MonotonicClock& clock, DeviceSessionConfig config,
                DeviceBoundary* boundary = nullptr,
                SurfaceOwner* surface = nullptr);
  ~DeviceSession();

  DeviceSession(const DeviceSession&) = delete;
  DeviceSession& operator=(const DeviceSession&) = delete;

  void start();
  void pump();

  [[nodiscard]] SessionState state() const;
  [[nodiscard]] bool is_terminal() const;
  [[nodiscard]] std::optional<SessionFailure> failure() const;
  [[nodiscard]] std::string_view failure_detail() const;
  [[nodiscard]] std::uint32_t session_nonce() const;
  [[nodiscard]] std::uint32_t video_stream_id() const;
  [[nodiscard]] const std::optional<NegotiatedStream>& negotiated_stream() const;
  [[nodiscard]] const std::optional<ReconfigurationStatus>& reconfiguration() const;
  [[nodiscard]] std::uint64_t attach_surface();
  void invalidate_surface();
  [[nodiscard]] bool surface_available() const;
  void request_reconnect();
  void request_stop();
  void complete_stop();
  void stop();
  [[nodiscard]] std::vector<ReceivedVideoFrame> take_video_frames();
  [[nodiscard]] std::vector<ReceivedAudioFrame> take_audio_frames();
  [[nodiscard]] AudioSendStatus send_uplink_audio_frame(
      const AudioFrame& frame, std::uint64_t timestamp_us);
  [[nodiscard]] std::size_t pending_uplink_audio_packets() const;
  [[nodiscard]] SessionCommandStatus send_input(const InputEvent& event);
  [[nodiscard]] SessionCommandStatus send_pen_input(const PenInputEvent& event);
  [[nodiscard]] SessionCommandStatus request_work_mode(WorkMode mode);
  [[nodiscard]] bool last_work_mode_rejected() const;
  [[nodiscard]] std::uint64_t work_mode_rejection_count() const;
  [[nodiscard]] std::uint64_t work_mode_ack_revision() const;
  [[nodiscard]] SessionCommandStatus request_stream_quality(
      const StreamQualityMessage& message);
  [[nodiscard]] StreamQualityMessage stream_quality() const;
  [[nodiscard]] const std::optional<TabletTargetInfoMessage>&
  tablet_target_info() const;
  [[nodiscard]] std::uint64_t tablet_target_info_revision() const;
  [[nodiscard]] SessionCommandStatus send_touch_bar_message(
      ControlOpcode opcode, std::span<const std::uint8_t> body);
  [[nodiscard]] std::vector<ReceivedTouchBarMessage> take_touch_bar_messages();
  [[nodiscard]] bool peer_supports_clipboard_sync() const;
  [[nodiscard]] bool clipboard_sync_negotiated() const;
  [[nodiscard]] ClipboardSendStatus send_clipboard_text(std::string_view utf8);
  [[nodiscard]] std::vector<ReceivedClipboardText> take_clipboard_texts();
  [[nodiscard]] SessionCommandStatus send_color_profile(
      const ColorProfileMessage& message);
  [[nodiscard]] std::vector<ColorProfileMessage> take_color_profile_messages();
  [[nodiscard]] ColorProfileMessage color_profile() const;
  [[nodiscard]] std::uint64_t color_profile_revision() const;
  [[nodiscard]] SessionCommandStatus send_mic_control(
      const MicControlMessage& message);
  [[nodiscard]] std::vector<MicControlMessage> take_mic_control_messages();
  [[nodiscard]] SessionCommandStatus send_lan_video_config(
      const LanVideoConfigMessage& message);
  [[nodiscard]] std::vector<LanVideoConfigMessage>
  take_lan_video_config_messages();
  [[nodiscard]] const std::optional<LanVideoConfigMessage>& lan_video_config()
      const;
  [[nodiscard]] std::uint64_t lan_video_config_revision() const;
  [[nodiscard]] SessionCommandStatus send_lan_transport_feedback(
      const LanTransportFeedbackMessage& message);
  [[nodiscard]] std::vector<LanTransportFeedbackMessage>
  take_lan_transport_feedback_messages();
  [[nodiscard]] const std::optional<LanTransportFeedbackMessage>&
  last_lan_transport_feedback() const;
  [[nodiscard]] WorkMode work_mode() const;
  [[nodiscard]] HostCapabilities host_capabilities() const;
  [[nodiscard]] SessionCommandStatus request_idr();
  [[nodiscard]] SessionCommandStatus request_clock_sync();
  [[nodiscard]] const std::optional<ClockEstimate>& clock_estimate() const;
  [[nodiscard]] bool recovery_gated() const;
  [[nodiscard]] const std::optional<std::uint32_t>& recovery_id() const;
  [[nodiscard]] const std::optional<ReceivedVideoFrame>& last_good_frame() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace deskmate::protocol
