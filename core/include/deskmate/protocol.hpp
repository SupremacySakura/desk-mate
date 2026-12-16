#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace deskmate::protocol {

inline constexpr std::size_t kWireHeaderSize = 32;
inline constexpr std::uint8_t kWireVersion = 1;
inline constexpr std::uint32_t kProtocolRevision = 1;
inline constexpr std::size_t kMaxPacketPayload = 65536;
inline constexpr std::size_t kMaxNonVideoPayload = 4096;
inline constexpr std::uint8_t kMaxVideoFragments = 64;
inline constexpr std::size_t kMaxVideoFramePayload =
    kMaxPacketPayload * static_cast<std::size_t>(kMaxVideoFragments);

enum class MessageType : std::uint8_t {
  Video = 0x01,
  Audio = 0x02,
  Input = 0x03,
  Control = 0x04,
  Clock = 0x05,
};

enum class ControlOpcode : std::uint8_t {
  ClientHello = 0x01,
  StreamPrepare = 0x02,
  StreamReady = 0x03,
  StreamCommit = 0x04,
  StreamCommitted = 0x05,
  Pause = 0x06,
  PauseAck = 0x07,
  Resume = 0x08,
  Heartbeat = 0x09,
  RequestIdr = 0x0A,
  ProtocolError = 0x0B,
  SetWorkMode = 0x0C,
  SetStreamQuality = 0x0D,
  TabletTargetInfo = 0x0E,
  // 0x0F reserved for core stream control.
  TouchBarSubscribe = 0x10,
  TouchBarSystemState = 0x11,
  TouchBarMediaState = 0x12,
  TouchBarLyricState = 0x13,
  TouchBarMediaArt = 0x14,
  TouchBarSpectrum = 0x15,
  TouchBarAction = 0x16,
  TouchBarAppList = 0x17,
  ClipboardSync = 0x18,
  MicControl = 0x19,
  SetColorProfile = 0x1A,
  LanVideoConfig = 0x1B,
  LanTransportFeedback = 0x1C,
};

[[nodiscard]] inline bool is_touch_bar_opcode(ControlOpcode opcode) noexcept {
  const auto raw = static_cast<std::uint8_t>(opcode);
  return raw >= static_cast<std::uint8_t>(ControlOpcode::TouchBarSubscribe) &&
         raw <= static_cast<std::uint8_t>(ControlOpcode::TouchBarAppList);
}

enum class WorkMode : std::uint8_t {
  ExtendedDisplay = 1,
  KeyboardTrackpad = 2,
  MirrorDisplay = 3,
  DrawingTablet = 4,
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

inline constexpr std::uint8_t kClipboardSyncEncodingVersion = 1;
inline constexpr std::uint8_t kClipboardFlagAck = 0x01;
inline constexpr std::uint8_t kClipboardReservedFlagsMask =
    static_cast<std::uint8_t>(~kClipboardFlagAck);
inline constexpr std::size_t kClipboardMaxUtf8Bytes = 65536;
inline constexpr std::size_t kClipboardMaxChunkBytes = 3800;
inline constexpr std::uint8_t kClipboardMaxChunks = 18;
inline constexpr std::size_t kClipboardHeaderSize = 16;

struct ClipboardSyncChunk {
  std::uint8_t encoding_version{kClipboardSyncEncodingVersion};
  std::uint8_t flags{0};
  std::uint8_t chunk_index{0};
  std::uint8_t chunk_total{1};
  std::uint32_t transfer_id{0};
  std::uint32_t total_utf8_bytes{0};
  std::uint32_t content_hash32{0};
  std::string utf8_chunk;

  friend bool operator==(const ClipboardSyncChunk&,
                         const ClipboardSyncChunk&) = default;
};

struct ReassembledClipboardText {
  std::uint32_t transfer_id{};
  std::uint32_t content_hash32{};
  std::string text;

  friend bool operator==(const ReassembledClipboardText&,
                         const ReassembledClipboardText&) = default;
};

enum class ClipboardFeedStatus {
  Incomplete,
  Complete,
  Ack,
  Rejected,
};

struct ClipboardFeedResult {
  ClipboardFeedStatus status{ClipboardFeedStatus::Rejected};
  std::optional<ReassembledClipboardText> text;
  std::uint32_t transfer_id{};
  std::uint32_t total_utf8_bytes{};
  std::uint32_t content_hash32{};
};

class ClipboardReassembler {
 public:
  [[nodiscard]] ClipboardFeedResult feed(const ClipboardSyncChunk& chunk);
  [[nodiscard]] ClipboardFeedResult feed_encoded(
      std::span<const std::uint8_t> body);
  void reset() noexcept;

 private:
  bool active_{false};
  std::uint32_t transfer_id_{0};
  std::uint8_t chunk_total_{0};
  std::uint8_t expected_chunk_index_{0};
  std::uint32_t total_utf8_bytes_{0};
  std::uint32_t content_hash32_{0};
  std::string buffer_;
};

inline constexpr std::uint16_t kFlagKeyFrame = 0x0001;
inline constexpr std::uint16_t kFlagRecoveryIdr = 0x0002;

enum class ErrorCode {
  None,
  TruncatedHeader,
  InvalidMagic,
  UnsupportedVersion,
  UnsupportedMessageType,
  InvalidFlags,
  InvalidFragmentation,
  PayloadTooLarge,
  EmptyVideoFragment,
  InvalidSessionNonce,
  InvalidVideoStreamId,
  SessionMismatch,
  VideoStreamMismatch,
  DuplicateFragment,
  FragmentMetadataMismatch,
  InterleavedFrame,
  OutOfOrderFrame,
  SequenceDiscontinuity,
  RecoveryIdMissing,
  InvalidControlPayload,
  UnsupportedControlOpcode,
  InvalidLocalArgument,
};

enum class ErrorAction {
  None,
  DiscardMessage,
  RequestRecovery,
  ResetStream,
  RejectLocalArgument,
};

struct ProtocolError {
  ErrorCode code{};
  ErrorAction action{};
  std::string_view detail{};
};

template <typename T>
class Result {
 public:
  static Result success(T value) { return Result(std::move(value)); }
  static Result failure(ProtocolError error) { return Result(error); }

  [[nodiscard]] bool has_value() const { return std::holds_alternative<T>(storage_); }
  explicit operator bool() const { return has_value(); }

  [[nodiscard]] T& value() { return std::get<T>(storage_); }
  [[nodiscard]] const T& value() const { return std::get<T>(storage_); }
  [[nodiscard]] const ProtocolError& error() const { return std::get<ProtocolError>(storage_); }

 private:
  explicit Result(T value) : storage_(std::move(value)) {}
  explicit Result(ProtocolError error) : storage_(error) {}

  std::variant<T, ProtocolError> storage_;
};

struct Header {
  std::array<std::uint8_t, 2> magic{'D', 'M'};
  std::uint8_t version{kWireVersion};
  std::uint8_t type{};
  std::uint16_t flags{};
  std::uint8_t fragment_index{};
  std::uint8_t fragment_total{1};
  std::uint32_t session_nonce{};
  std::uint32_t video_stream_id{};
  std::uint32_t seq{};
  std::uint32_t payload_len{};
  std::uint64_t timestamp_us{};
};

struct Packet {
  Header header{};
  std::vector<std::uint8_t> payload;
};

struct ControlMessage {
  ControlOpcode opcode{};
  std::uint32_t proto_rev{};
  std::uint32_t config_id{};
  std::vector<std::uint8_t> body;
};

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

struct VideoFrameToSend {
  std::uint32_t session_nonce{};
  std::uint32_t video_stream_id{};
  std::uint32_t seq{};
  std::uint64_t timestamp_us{};
  std::uint16_t flags{};
  std::optional<std::uint32_t> recovery_id;
  std::vector<std::uint8_t> payload;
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

[[nodiscard]] std::array<std::uint8_t, kWireHeaderSize> encode_header(const Header& header);
[[nodiscard]] Result<Header> decode_header(std::span<const std::uint8_t> bytes);
[[nodiscard]] Result<std::vector<std::uint8_t>> encode_packet(const Packet& packet);
[[nodiscard]] Result<std::vector<std::vector<std::uint8_t>>> encode_video_fragments(
    const VideoFrameToSend& frame, std::size_t max_fragment_payload);
[[nodiscard]] Result<std::vector<std::uint8_t>> encode_control_payload(const ControlMessage& message);
[[nodiscard]] Result<ControlMessage> decode_control_payload(
    std::span<const std::uint8_t> payload);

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

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_subscribe(
    const TouchBarSubscribeMessage& message);
[[nodiscard]] Result<TouchBarSubscribeMessage> decode_touch_bar_subscribe(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_system_state(
    const TouchBarSystemStateMessage& message);
[[nodiscard]] Result<TouchBarSystemStateMessage> decode_touch_bar_system_state(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_media_state(
    const TouchBarMediaStateMessage& message);
[[nodiscard]] Result<TouchBarMediaStateMessage> decode_touch_bar_media_state(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_lyric_state(
    const TouchBarLyricStateMessage& message);
[[nodiscard]] Result<TouchBarLyricStateMessage> decode_touch_bar_lyric_state(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_media_art(
    const TouchBarMediaArtMessage& message);
[[nodiscard]] Result<TouchBarMediaArtMessage> decode_touch_bar_media_art(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_spectrum(
    const TouchBarSpectrumMessage& message);
[[nodiscard]] Result<TouchBarSpectrumMessage> decode_touch_bar_spectrum(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_action(
    const TouchBarActionMessage& message);
[[nodiscard]] Result<TouchBarActionMessage> decode_touch_bar_action(
    std::span<const std::uint8_t> body);

[[nodiscard]] Result<std::vector<std::uint8_t>> encode_touch_bar_app_list(
    const TouchBarAppListMessage& message);
[[nodiscard]] Result<TouchBarAppListMessage> decode_touch_bar_app_list(
    std::span<const std::uint8_t> body);

[[nodiscard]] std::uint32_t fnv1a_32(std::string_view text) noexcept;
[[nodiscard]] bool is_valid_utf8(std::string_view text) noexcept;
[[nodiscard]] Result<std::vector<std::uint8_t>> encode_clipboard_sync_chunk(
    const ClipboardSyncChunk& chunk);
[[nodiscard]] Result<ClipboardSyncChunk> decode_clipboard_sync_chunk(
    std::span<const std::uint8_t> body);
[[nodiscard]] Result<std::vector<ClipboardSyncChunk>> split_clipboard_text(
    std::string_view utf8, std::uint32_t transfer_id);
[[nodiscard]] ClipboardSyncChunk make_clipboard_ack_chunk(
    std::uint32_t transfer_id, std::uint32_t total_utf8_bytes,
    std::uint32_t content_hash32) noexcept;
[[nodiscard]] std::string_view work_mode_name(WorkMode mode) noexcept;
[[nodiscard]] std::string_view host_os_name(HostOs os) noexcept;
[[nodiscard]] std::string_view trackpad_backend_name(
    TrackpadBackend backend) noexcept;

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

[[nodiscard]] bool is_supported_message_type(std::uint8_t type);
[[nodiscard]] bool is_session_level_message(std::uint8_t type);
[[nodiscard]] std::optional<ProtocolError> validate_header_structure(const Header& header);

}  // namespace deskmate::protocol
