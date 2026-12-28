#pragma once

#include "deskmate/detail/cabi_helpers.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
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
inline constexpr std::uint8_t kMaxVideoFragments = 255;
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
  TextInput = 0x1D,
  SessionReadiness = 0x1E,
  InputShareControl = 0x1F,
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

struct VideoFrameToSend {
  std::uint32_t session_nonce{};
  std::uint32_t video_stream_id{};
  std::uint32_t seq{};
  std::uint64_t timestamp_us{};
  std::uint16_t flags{};
  std::optional<std::uint32_t> recovery_id;
  std::vector<std::uint8_t> payload;
};

namespace detail {
[[nodiscard]] inline dm_wire_header to_c_header(const Header& h) noexcept {
  dm_wire_header out{};
  out.magic[0] = h.magic[0];
  out.magic[1] = h.magic[1];
  out.version = h.version;
  out.type = h.type;
  out.flags = h.flags;
  out.fragment_index = h.fragment_index;
  out.fragment_total = h.fragment_total;
  out.session_nonce = h.session_nonce;
  out.video_stream_id = h.video_stream_id;
  out.seq = h.seq;
  out.payload_len = h.payload_len;
  out.timestamp_us = h.timestamp_us;
  return out;
}

[[nodiscard]] inline Header from_c_header(const dm_wire_header& h) noexcept {
  Header out{};
  out.magic = {h.magic[0], h.magic[1]};
  out.version = h.version;
  out.type = h.type;
  out.flags = h.flags;
  out.fragment_index = h.fragment_index;
  out.fragment_total = h.fragment_total;
  out.session_nonce = h.session_nonce;
  out.video_stream_id = h.video_stream_id;
  out.seq = h.seq;
  out.payload_len = h.payload_len;
  out.timestamp_us = h.timestamp_us;
  return out;
}

[[nodiscard]] inline ProtocolError from_c_error(DmProtoError e) noexcept {
  return ProtocolError{static_cast<ErrorCode>(e.code),
                       static_cast<ErrorAction>(e.action),
                       cabi_detail::to_string_view(e.detail)};
}

template <typename F, typename... Args>
[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_bytes(
    F f, Args&&... args) {
  cabi_detail::OwnedBytesGuard out;
  const DmProtoError err =
      f(std::forward<Args>(args)..., &out.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(out.to_vector());
}

template <typename T, typename C, typename F, typename Conv>
[[nodiscard]] inline Result<T> decode_value(
    std::span<const std::uint8_t> body, F f, Conv conv) {
  C c{};
  const DmProtoError err = f(cabi_detail::to_slice(body), &c);
  if (err.code != 0) {
    return Result<T>::failure(from_c_error(err));
  }
  return Result<T>::success(conv(c));
}

template <typename T, typename C, auto Conv, typename F>
[[nodiscard]] inline Result<T> decode_cb(
    std::span<const std::uint8_t> body, F f) {
  T out{};
  auto cb = [](void* ctx, const C* m) {
    *static_cast<T*>(ctx) = Conv(m);
  };
  const DmProtoError err = f(cabi_detail::to_slice(body), &out, cb);
  if (err.code != 0) {
    return Result<T>::failure(from_c_error(err));
  }
  return Result<T>::success(std::move(out));
}

template <typename Enum, typename F>
[[nodiscard]] inline std::string_view enum_name(Enum v, F f) noexcept {
  return cabi_detail::to_string_view(f(static_cast<std::uint8_t>(v)));
}
}  // namespace detail

[[nodiscard]] inline std::array<std::uint8_t, kWireHeaderSize> encode_header(
    const Header& header) {
  std::array<std::uint8_t, kWireHeaderSize> out{};
  const dm_wire_header c_hdr = detail::to_c_header(header);
  (void)dm_proto_encode_header(&c_hdr, out.data());
  return out;
}

[[nodiscard]] inline Result<Header> decode_header(
    std::span<const std::uint8_t> bytes) {
  return detail::decode_value<Header, dm_wire_header>(
      bytes, dm_proto_decode_header, detail::from_c_header);
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_packet(
    const Packet& packet) {
  const dm_wire_header c_hdr = detail::to_c_header(packet.header);
  return detail::encode_bytes(
      dm_proto_encode_packet, &c_hdr, cabi_detail::to_slice(packet.payload));
}

[[nodiscard]] inline Result<std::vector<std::vector<std::uint8_t>>>
encode_video_fragments(const VideoFrameToSend& frame,
                       std::size_t max_fragment_payload) {
  std::vector<std::vector<std::uint8_t>> out;
  auto cb = [](void* ctx, DmSlice frag) {
    auto* vec = static_cast<std::vector<std::vector<std::uint8_t>>*>(ctx);
    vec->push_back(cabi_detail::to_vector(frag));
  };
  const DmProtoError err = dm_proto_encode_video_fragments(
      frame.session_nonce, frame.video_stream_id, frame.seq, frame.timestamp_us,
      frame.flags, frame.recovery_id.has_value(),
      frame.recovery_id.value_or(0), cabi_detail::to_slice(frame.payload),
      max_fragment_payload, &out, cb);
  if (err.code != 0) {
    return Result<std::vector<std::vector<std::uint8_t>>>::failure(
        detail::from_c_error(err));
  }
  return Result<std::vector<std::vector<std::uint8_t>>>::success(std::move(out));
}

[[nodiscard]] inline Result<std::vector<std::uint8_t>> encode_control_payload(
    const ControlMessage& message) {
  cabi_detail::OwnedBytesGuard owned;
  const DmProtoError err = dm_proto_encode_control_payload(
      static_cast<std::uint8_t>(message.opcode), message.proto_rev,
      message.config_id, cabi_detail::to_slice(message.body), &owned.buf);
  if (err.code != 0) {
    return Result<std::vector<std::uint8_t>>::failure(detail::from_c_error(err));
  }
  return Result<std::vector<std::uint8_t>>::success(owned.to_vector());
}

[[nodiscard]] inline Result<ControlMessage> decode_control_payload(
    std::span<const std::uint8_t> payload) {
  std::uint8_t opcode = 0;
  std::uint32_t proto_rev = 0;
  std::uint32_t config_id = 0;
  cabi_detail::OwnedBytesGuard body;
  const DmProtoError err = dm_proto_decode_control_payload(
      cabi_detail::to_slice(payload), &opcode, &proto_rev, &config_id,
      &body.buf);
  if (err.code != 0) {
    return Result<ControlMessage>::failure(detail::from_c_error(err));
  }
  ControlMessage msg{};
  msg.opcode = static_cast<ControlOpcode>(opcode);
  msg.proto_rev = proto_rev;
  msg.config_id = config_id;
  msg.body = body.to_vector();
  return Result<ControlMessage>::success(std::move(msg));
}

[[nodiscard]] inline bool is_supported_message_type(std::uint8_t type) {
  return dm_proto_is_supported_message_type(type);
}

[[nodiscard]] inline bool is_session_level_message(std::uint8_t type) {
  return dm_proto_is_session_level_message(type);
}

[[nodiscard]] inline std::optional<ProtocolError> validate_header_structure(
    const Header& header) {
  const dm_wire_header c_hdr = detail::to_c_header(header);
  const DmProtoError err = dm_proto_validate_header_structure(&c_hdr);
  if (err.code == 0) {
    return std::nullopt;
  }
  return detail::from_c_error(err);
}

}  // namespace deskmate::protocol
