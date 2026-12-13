#include "deskmate/byte_io.hpp"
#include "deskmate/message_stream.hpp"
#include "deskmate/protocol.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

int failures = 0;

#define CHECK(condition)                                                                  \
  do {                                                                                    \
    if (!(condition)) {                                                                   \
      std::cerr << __FILE__ << ':' << __LINE__ << ": CHECK failed: " #condition << '\n'; \
      ++failures;                                                                         \
      return;                                                                             \
    }                                                                                     \
  } while (false)

#define CHECK_EQ(actual, expected)                                                       \
  do {                                                                                   \
    const auto& actual_value = (actual);                                                 \
    const auto& expected_value = (expected);                                             \
    if (!(actual_value == expected_value)) {                                             \
      std::cerr << __FILE__ << ':' << __LINE__ << ": CHECK_EQ failed: " #actual          \
                << " != " #expected << '\n';                                             \
      ++failures;                                                                        \
      return;                                                                            \
    }                                                                                    \
  } while (false)

using deskmate::protocol::ErrorAction;
using deskmate::protocol::ErrorCode;
using deskmate::protocol::Header;
using deskmate::protocol::IoResult;
using deskmate::protocol::IoStatus;
using deskmate::protocol::MessageStreamDecoder;
using deskmate::protocol::MessageType;
using deskmate::protocol::Packet;
using deskmate::protocol::ProtocolError;
using deskmate::protocol::StreamDecoderConfig;
using deskmate::protocol::StreamEventKind;

std::string golden_directory{"testdata/golden"};

std::vector<std::uint8_t> encode_or_fail(const Packet& packet) {
  const auto encoded = deskmate::protocol::encode_packet(packet);
  if (!encoded) {
    std::cerr << "encode_packet failed: " << encoded.error().detail << '\n';
    return {};
  }
  return encoded.value();
}

Packet make_packet(MessageType type, std::uint32_t session_nonce,
                   std::uint32_t video_stream_id, std::uint32_t seq,
                   std::vector<std::uint8_t> payload, std::uint8_t fragment_index = 0,
                   std::uint8_t fragment_total = 1, std::uint16_t flags = 0,
                   std::uint64_t timestamp_us = 0) {
  Packet packet;
  packet.header.type = static_cast<std::uint8_t>(type);
  packet.header.flags = flags;
  packet.header.fragment_index = fragment_index;
  packet.header.fragment_total = fragment_total;
  packet.header.session_nonce = session_nonce;
  packet.header.video_stream_id = video_stream_id;
  packet.header.seq = seq;
  packet.header.timestamp_us = timestamp_us;
  packet.header.payload_len = static_cast<std::uint32_t>(payload.size());
  packet.payload = std::move(payload);
  return packet;
}

std::vector<std::uint8_t> concat(std::initializer_list<std::vector<std::uint8_t>> parts) {
  std::vector<std::uint8_t> result;
  for (const auto& part : parts) {
    result.insert(result.end(), part.begin(), part.end());
  }
  return result;
}

std::string_view trim(std::string_view value) {
  while (!value.empty() &&
         std::isspace(static_cast<unsigned char>(value.front())) != 0) {
    value.remove_prefix(1);
  }
  while (!value.empty() &&
         std::isspace(static_cast<unsigned char>(value.back())) != 0) {
    value.remove_suffix(1);
  }
  return value;
}

int hex_nibble(char value) {
  if (value >= '0' && value <= '9') {
    return value - '0';
  }
  if (value >= 'a' && value <= 'f') {
    return value - 'a' + 10;
  }
  if (value >= 'A' && value <= 'F') {
    return value - 'A' + 10;
  }
  return -1;
}

bool decode_hex(std::string_view text, std::vector<std::uint8_t>& output) {
  output.clear();
  if (text == "-") {
    return true;
  }
  if (text.size() % 2 != 0) {
    return false;
  }
  output.reserve(text.size() / 2);
  for (std::size_t index = 0; index < text.size(); index += 2) {
    const int high = hex_nibble(text[index]);
    const int low = hex_nibble(text[index + 1]);
    if (high < 0 || low < 0) {
      return false;
    }
    output.push_back(static_cast<std::uint8_t>((high << 4) | low));
  }
  return true;
}

std::optional<ErrorCode> parse_error_code(std::string_view name) {
  if (name == "InvalidMagic") {
    return ErrorCode::InvalidMagic;
  }
  if (name == "UnsupportedVersion") {
    return ErrorCode::UnsupportedVersion;
  }
  if (name == "InvalidFragmentation") {
    return ErrorCode::InvalidFragmentation;
  }
  if (name == "EmptyVideoFragment") {
    return ErrorCode::EmptyVideoFragment;
  }
  if (name == "InvalidVideoStreamId") {
    return ErrorCode::InvalidVideoStreamId;
  }
  if (name == "InvalidSessionNonce") {
    return ErrorCode::InvalidSessionNonce;
  }
  if (name == "InvalidFlags") {
    return ErrorCode::InvalidFlags;
  }
  if (name == "PayloadTooLarge") {
    return ErrorCode::PayloadTooLarge;
  }
  return std::nullopt;
}

class BytePipe {
 public:
  explicit BytePipe(std::size_t read_chunk_size = 1024, std::size_t write_chunk_size = 1024)
      : read_chunk_size_(read_chunk_size), write_chunk_size_(write_chunk_size) {}

  IoResult read(std::span<std::uint8_t> destination) {
    if (read_offset_ == bytes_.size()) {
      bytes_.clear();
      read_offset_ = 0;
      return {closed_ ? IoStatus::Closed : IoStatus::WouldBlock, 0};
    }
    const std::size_t available = bytes_.size() - read_offset_;
    const std::size_t amount = std::min({destination.size(), available, read_chunk_size_});
    std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(read_offset_), amount,
                destination.begin());
    read_offset_ += amount;
    return {IoStatus::Ok, amount};
  }

  IoResult write(std::span<const std::uint8_t> source) {
    const std::size_t amount = std::min(source.size(), write_chunk_size_);
    bytes_.insert(bytes_.end(), source.begin(),
                  source.begin() + static_cast<std::ptrdiff_t>(amount));
    return {IoStatus::Ok, amount};
  }

  void close() { closed_ = true; }

 private:
  std::vector<std::uint8_t> bytes_;
  std::size_t read_offset_{};
  std::size_t read_chunk_size_;
  std::size_t write_chunk_size_;
  bool closed_{};
};

class SimplexByteIo final : public deskmate::protocol::ByteIo {
 public:
  SimplexByteIo(BytePipe& inbound, BytePipe& outbound) : inbound_(inbound), outbound_(outbound) {}

  IoResult read(std::span<std::uint8_t> destination) override {
    return inbound_.read(destination);
  }
  IoResult write(std::span<const std::uint8_t> source) override {
    return outbound_.write(source);
  }

 private:
  BytePipe& inbound_;
  BytePipe& outbound_;
};

bool write_all(deskmate::protocol::ByteIo& io, std::span<const std::uint8_t> bytes) {
  while (!bytes.empty()) {
    const IoResult result = io.write(bytes);
    if (result.status != IoStatus::Ok || result.bytes == 0 || result.bytes > bytes.size()) {
      return false;
    }
    bytes = bytes.subspan(result.bytes);
  }
  return true;
}

struct EchoHost {
  explicit EchoHost(deskmate::protocol::ByteIo& io, StreamDecoderConfig config,
                    std::size_t read_chunk = 64)
      : io(io), decoder(config), read_chunk_size(read_chunk) {}

  bool send_control(const deskmate::protocol::ControlMessage& message) {
    const auto payload = deskmate::protocol::encode_control_payload(message);
    if (!payload) {
      return false;
    }
    Packet packet;
    packet.header.type = static_cast<std::uint8_t>(MessageType::Control);
    packet.header.session_nonce = decoder.config().expected_session_nonce;
    packet.header.seq = next_seq++;
    packet.header.payload_len = static_cast<std::uint32_t>(payload.value().size());
    packet.payload = payload.value();
    const auto encoded = deskmate::protocol::encode_packet(packet);
    return encoded &&
           write_all(io, std::span<const std::uint8_t>(encoded.value()));
  }

  bool send_video(std::span<const std::uint8_t> frame, std::uint32_t seq,
                  std::uint64_t timestamp_us, std::size_t fragment_size) {
    if (fragment_size == 0 || frame.empty()) {
      return false;
    }
    const std::size_t fragment_total =
        (frame.size() + fragment_size - 1) / fragment_size;
    if (fragment_total > deskmate::protocol::kMaxVideoFragments) {
      return false;
    }
    for (std::size_t index = 0; index < fragment_total; ++index) {
      const std::size_t begin = index * fragment_size;
      const std::size_t end = std::min(frame.size(), begin + fragment_size);
      Packet packet;
      packet.header.type = static_cast<std::uint8_t>(MessageType::Video);
      packet.header.flags = deskmate::protocol::kFlagKeyFrame;
      packet.header.fragment_index = static_cast<std::uint8_t>(index);
      packet.header.fragment_total = static_cast<std::uint8_t>(fragment_total);
      packet.header.session_nonce = decoder.config().expected_session_nonce;
      packet.header.video_stream_id = decoder.config().expected_video_stream_id;
      packet.header.seq = seq;
      packet.header.timestamp_us = timestamp_us;
      packet.payload.assign(frame.begin() + static_cast<std::ptrdiff_t>(begin),
                            frame.begin() + static_cast<std::ptrdiff_t>(end));
      packet.header.payload_len = static_cast<std::uint32_t>(packet.payload.size());
      const auto encoded = deskmate::protocol::encode_packet(packet);
      if (!encoded || !write_all(io, std::span<const std::uint8_t>(encoded.value()))) {
        return false;
      }
    }
    return true;
  }

  void pump() {
    std::vector<std::uint8_t> buffer(read_chunk_size);
    while (true) {
      const IoResult result = io.read(buffer);
      if (result.status != IoStatus::Ok || result.bytes == 0) {
        return;
      }
      auto events =
          decoder.feed(std::span<const std::uint8_t>(buffer.data(), result.bytes));
      for (auto& event : events) {
        if (event.kind == StreamEventKind::Message &&
            event.header.type == static_cast<std::uint8_t>(MessageType::Control)) {
          echo_headers.push_back(event.header);
          echo_payloads.push_back(std::move(event.payload));
        } else if (event.kind == StreamEventKind::RejectedMessage ||
                   event.kind == StreamEventKind::StreamError) {
          errors.push_back(event.error);
        }
      }
    }
  }

  deskmate::protocol::ByteIo& io;
  MessageStreamDecoder decoder;
  std::size_t read_chunk_size;
  std::uint32_t next_seq{1};
  std::vector<Header> echo_headers;
  std::vector<std::vector<std::uint8_t>> echo_payloads;
  std::vector<ProtocolError> errors;
};

struct EchoDevice {
  explicit EchoDevice(deskmate::protocol::ByteIo& io, StreamDecoderConfig config,
                      std::size_t read_chunk = 64)
      : io(io), decoder(config), read_chunk_size(read_chunk) {}

  void pump() {
    std::vector<std::uint8_t> buffer(read_chunk_size);
    while (true) {
      const IoResult result = io.read(buffer);
      if (result.status != IoStatus::Ok || result.bytes == 0) {
        return;
      }
      auto events =
          decoder.feed(std::span<const std::uint8_t>(buffer.data(), result.bytes));
      for (auto& event : events) {
        if (event.kind == StreamEventKind::Message &&
            event.header.type == static_cast<std::uint8_t>(MessageType::Control)) {
          Packet echo;
          echo.header = event.header;
          echo.payload = std::move(event.payload);
          const auto encoded = deskmate::protocol::encode_packet(echo);
          if (!encoded ||
              !write_all(io, std::span<const std::uint8_t>(encoded.value()))) {
            io_failed = true;
          }
        } else if (event.kind == StreamEventKind::VideoFrame) {
          video_headers.push_back(event.header);
          video_payloads.push_back(std::move(event.payload));
        } else if (event.kind == StreamEventKind::RejectedMessage ||
                   event.kind == StreamEventKind::StreamError) {
          errors.push_back(event.error);
        }
      }
    }
  }

  deskmate::protocol::ByteIo& io;
  MessageStreamDecoder decoder;
  std::size_t read_chunk_size;
  bool io_failed{};
  std::vector<Header> video_headers;
  std::vector<std::vector<std::uint8_t>> video_payloads;
  std::vector<ProtocolError> errors;
};

void test_header_has_explicit_little_endian_layout() {
  Header header;
  header.version = 1;
  header.type = static_cast<std::uint8_t>(MessageType::Video);
  header.flags = 0x0001;
  header.fragment_index = 1;
  header.fragment_total = 2;
  header.session_nonce = 0x11223344;
  header.video_stream_id = 0x55667788;
  header.seq = 0x99AABBCC;
  header.payload_len = 0x123;
  header.timestamp_us = 0x0102030405060708;

  const std::array<std::uint8_t, 32> expected{
      0x44, 0x4D, 0x01, 0x01, 0x01, 0x00, 0x01, 0x02,
      0x44, 0x33, 0x22, 0x11, 0x88, 0x77, 0x66, 0x55,
      0xCC, 0xBB, 0xAA, 0x99, 0x23, 0x01, 0x00, 0x00,
      0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01,
  };

  CHECK_EQ(deskmate::protocol::encode_header(header), expected);
}

void test_stream_handles_split_and_coalesced_messages() {
  constexpr std::uint32_t kSession = 0x10203040;
  const auto first = encode_or_fail(
      make_packet(MessageType::Control, kSession, 0, 7, {0x01, 0x02, 0x03}));
  const auto second = encode_or_fail(
      make_packet(MessageType::Clock, kSession, 0, 8, {0xAA, 0xBB, 0xCC, 0xDD}));
  CHECK(!first.empty());
  CHECK(!second.empty());

  MessageStreamDecoder decoder(StreamDecoderConfig{kSession, 0});
  auto events = decoder.feed(std::span<const std::uint8_t>(first).first(7));
  CHECK(events.empty());
  CHECK(!decoder.failed());

  const auto rest_and_second = concat(
      {std::vector<std::uint8_t>(first.begin() + 7, first.end()), second});
  events = decoder.feed(rest_and_second);
  CHECK_EQ(events.size(), 2U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::Message));
  CHECK_EQ(events[0].header.seq, 7U);
  CHECK_EQ(events[0].payload, std::vector<std::uint8_t>({0x01, 0x02, 0x03}));
  CHECK_EQ(static_cast<int>(events[1].kind), static_cast<int>(StreamEventKind::Message));
  CHECK_EQ(events[1].header.seq, 8U);
  CHECK_EQ(events[1].payload, std::vector<std::uint8_t>({0xAA, 0xBB, 0xCC, 0xDD}));
}

void test_audio_payload_round_trip_and_stream_delivery() {
  constexpr std::uint32_t kSession = 0x55667788;
  deskmate::protocol::AudioFrame frame;
  frame.codec = deskmate::protocol::AudioCodec::PcmS16Le;
  frame.channels = 2;
  frame.sample_rate_hz = 48000;
  frame.data = {0x01, 0x02, 0x03, 0x04, 0x10, 0x20, 0x30, 0x40};

  const auto encoded_payload = deskmate::protocol::encode_audio_payload(frame);
  CHECK(encoded_payload);
  CHECK_EQ(encoded_payload.value().size(), 16U);

  const auto audio = encode_or_fail(make_packet(
      MessageType::Audio, kSession, 0, 1, encoded_payload.value(), 0, 1, 0, 999));
  const auto control = encode_or_fail(
      make_packet(MessageType::Control, kSession, 0, 2, {0x44, 0x55}));
  MessageStreamDecoder decoder(StreamDecoderConfig{kSession, 0});
  const auto events = decoder.feed(concat({audio, control}));
  CHECK(!decoder.failed());
  CHECK_EQ(events.size(), 2U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::Message));
  CHECK_EQ(events[0].header.type, static_cast<std::uint8_t>(MessageType::Audio));
  CHECK_EQ(events[0].header.timestamp_us, 999U);
  const auto decoded = deskmate::protocol::decode_audio_payload(events[0].payload);
  CHECK(decoded);
  CHECK_EQ(decoded.value().channels, 2U);
  CHECK_EQ(decoded.value().sample_rate_hz, 48000U);
  CHECK_EQ(decoded.value().data, frame.data);
  CHECK_EQ(static_cast<int>(events[1].kind), static_cast<int>(StreamEventKind::Message));
  CHECK_EQ(events[1].payload, std::vector<std::uint8_t>({0x44, 0x55}));
}

void test_invalid_header_is_rejected_before_payload_arrives() {
  Header invalid_magic;
  invalid_magic.magic = {'D', 'X'};
  invalid_magic.type = static_cast<std::uint8_t>(MessageType::Video);
  invalid_magic.session_nonce = 1;
  invalid_magic.video_stream_id = 1;
  invalid_magic.payload_len = 60000;

  MessageStreamDecoder decoder;
  auto events = decoder.feed(deskmate::protocol::encode_header(invalid_magic));
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::StreamError));
  CHECK_EQ(static_cast<int>(events[0].error.code),
           static_cast<int>(ErrorCode::InvalidMagic));
  CHECK(decoder.failed());

  Header oversized;
  oversized.type = static_cast<std::uint8_t>(MessageType::Video);
  oversized.session_nonce = 1;
  oversized.video_stream_id = 1;
  oversized.payload_len = 65537;
  MessageStreamDecoder second_decoder;
  events = second_decoder.feed(deskmate::protocol::encode_header(oversized));
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::StreamError));
  CHECK_EQ(static_cast<int>(events[0].error.code),
           static_cast<int>(ErrorCode::PayloadTooLarge));
  CHECK(second_decoder.failed());
}

void test_video_fragments_reassemble_out_of_order() {
  constexpr std::uint32_t kSession = 0x12345678;
  constexpr std::uint32_t kStream = 0x87654321;
  constexpr std::uint64_t kTimestamp = 0x0102030405060708;
  const std::vector<std::uint8_t> frame{0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17};

  const auto fragment_0 = encode_or_fail(make_packet(
      MessageType::Video, kSession, kStream, 10, {0x10, 0x11, 0x12}, 0, 3,
      deskmate::protocol::kFlagKeyFrame, kTimestamp));
  const auto fragment_1 = encode_or_fail(make_packet(
      MessageType::Video, kSession, kStream, 10, {0x13, 0x14}, 1, 3,
      deskmate::protocol::kFlagKeyFrame, kTimestamp));
  const auto fragment_2 = encode_or_fail(make_packet(
      MessageType::Video, kSession, kStream, 10, {0x15, 0x16, 0x17}, 2, 3,
      deskmate::protocol::kFlagKeyFrame, kTimestamp));

  MessageStreamDecoder decoder(StreamDecoderConfig{kSession, kStream});
  auto events = decoder.feed(fragment_2);
  CHECK(events.empty());
  events = decoder.feed(fragment_0);
  CHECK(events.empty());
  events = decoder.feed(fragment_1);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::VideoFrame));
  CHECK_EQ(events[0].header.seq, 10U);
  CHECK_EQ(events[0].header.timestamp_us, kTimestamp);
  CHECK_EQ(events[0].payload, frame);
  CHECK(!decoder.failed());
}

void test_video_sequence_gap_is_detected() {
  constexpr std::uint32_t kSession = 0x22223333;
  constexpr std::uint32_t kStream = 0x44445555;
  MessageStreamDecoder decoder(StreamDecoderConfig{kSession, kStream});

  auto events = decoder.feed(encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 10, {0x01}, 0, 1,
                  deskmate::protocol::kFlagKeyFrame, 100)));
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::VideoFrame));

  events = decoder.feed(encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 12, {0x02}, 0, 1,
                  deskmate::protocol::kFlagKeyFrame, 200)));
  CHECK_EQ(events.size(), 2U);
  CHECK_EQ(static_cast<int>(events[0].kind),
           static_cast<int>(StreamEventKind::RejectedMessage));
  CHECK_EQ(static_cast<int>(events[0].error.code),
           static_cast<int>(ErrorCode::SequenceDiscontinuity));
  CHECK_EQ(static_cast<int>(events[0].error.action),
           static_cast<int>(ErrorAction::RequestRecovery));
  CHECK_EQ(static_cast<int>(events[1].kind), static_cast<int>(StreamEventKind::VideoFrame));
}

void test_retarget_video_stream_drains_partial_candidate_packet() {
  constexpr std::uint32_t kSession = 0x22223333;
  constexpr std::uint32_t kOldStream = 0x44445555;
  constexpr std::uint32_t kNewStream = 0x66667777;
  MessageStreamDecoder decoder(StreamDecoderConfig{kSession, kNewStream});

  const auto candidate_fragment = encode_or_fail(
      make_packet(MessageType::Video, kSession, kNewStream, 20, {0x70, 0x71}, 0,
                  1, deskmate::protocol::kFlagKeyFrame, 200));
  const auto old_fragment = encode_or_fail(
      make_packet(MessageType::Video, kSession, kOldStream, 21, {0x72}, 0, 1,
                  deskmate::protocol::kFlagKeyFrame, 300));
  const auto old_next_fragment = encode_or_fail(
      make_packet(MessageType::Video, kSession, kOldStream, 22, {0x73}, 0, 1,
                  deskmate::protocol::kFlagKeyFrame, 400));

  auto events = decoder.feed(std::span<const std::uint8_t>(candidate_fragment)
                                 .first(16));
  CHECK(events.empty());
  CHECK(!decoder.failed());

  // The candidate is abandoned while only part of its header has arrived. Its
  // remaining bytes never come; the next bytes on the wire already belong to
  // the old stream. The decoder must resynchronize instead of splicing the
  // leftover candidate header onto the old keyframe.
  decoder.retarget_video_stream(kOldStream);
  events = decoder.feed(old_fragment);

  CHECK(!decoder.failed());
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(events[0].kind, StreamEventKind::VideoFrame);
  CHECK_EQ(events[0].header.video_stream_id, kOldStream);
  CHECK_EQ(events[0].header.seq, 21U);
  CHECK_EQ(events[0].header.timestamp_us, 300U);
  CHECK_EQ(events[0].payload, std::vector<std::uint8_t>({0x72}));

  events = decoder.feed(old_next_fragment);
  CHECK(!decoder.failed());
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(events[0].kind, StreamEventKind::VideoFrame);
  CHECK_EQ(events[0].header.seq, 22U);
  CHECK_EQ(events[0].payload, std::vector<std::uint8_t>({0x73}));
}

void test_host_and_device_exchange_control_echo_over_fragmented_byte_io() {
  constexpr std::uint32_t kSession = 0xA1B2C3D4;
  constexpr std::uint32_t kStream = 0x01020304;
  const std::array<std::uint8_t, 2> magic{'D', 'M'};
  BytePipe host_to_device(3, 2);
  BytePipe device_to_host(5, 1);
  SimplexByteIo host_io(device_to_host, host_to_device);
  SimplexByteIo device_io(host_to_device, device_to_host);
  EchoHost host(host_io, StreamDecoderConfig{kSession, kStream}, 3);
  EchoDevice device(device_io, StreamDecoderConfig{kSession, kStream}, 7);

  CHECK(host.send_control(
      deskmate::protocol::ControlMessage{deskmate::protocol::ControlOpcode::ClientHello,
                                         deskmate::protocol::kProtocolRevision, 0, {0xCA, 0xFE}}));
  CHECK(host.send_control(
      deskmate::protocol::ControlMessage{deskmate::protocol::ControlOpcode::Heartbeat, 0, 0,
                                         {0x01}}));
  device.pump();
  host.pump();

  CHECK(device.errors.empty());
  CHECK(host.errors.empty());
  CHECK_EQ(host.echo_payloads.size(), 2U);
  CHECK_EQ(host.echo_headers[0].magic, magic);
  CHECK_EQ(host.echo_headers[0].version, 1U);
  CHECK_EQ(host.echo_headers[0].session_nonce, kSession);
  CHECK_EQ(host.echo_headers[0].seq, 1U);
  CHECK_EQ(host.echo_headers[1].seq, 2U);
  const auto first_control =
      deskmate::protocol::decode_control_payload(host.echo_payloads[0]);
  CHECK(first_control);
  CHECK_EQ(static_cast<int>(first_control.value().opcode),
           static_cast<int>(deskmate::protocol::ControlOpcode::ClientHello));
  CHECK_EQ(first_control.value().proto_rev, deskmate::protocol::kProtocolRevision);
}

void test_test_video_payload_is_reassembled_end_to_end() {
  constexpr std::uint32_t kSession = 0x10293847;
  constexpr std::uint32_t kStream = 0x56473829;
  constexpr std::uint64_t kTimestamp = 0x0102030405060708;
  const std::array<std::uint8_t, 2> magic{'D', 'M'};
  const std::vector<std::uint8_t> frame{
      0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
  };
  BytePipe host_to_device(2, 3);
  BytePipe device_to_host(4, 2);
  SimplexByteIo host_io(device_to_host, host_to_device);
  SimplexByteIo device_io(host_to_device, device_to_host);
  EchoHost host(host_io, StreamDecoderConfig{kSession, kStream}, 2);
  EchoDevice device(device_io, StreamDecoderConfig{kSession, kStream}, 3);

  CHECK(host.send_video(frame, 42, kTimestamp, 3));
  device.pump();
  host.pump();

  CHECK(device.errors.empty());
  CHECK(host.errors.empty());
  CHECK_EQ(device.video_payloads.size(), 1U);
  CHECK_EQ(device.video_headers[0].magic, magic);
  CHECK_EQ(device.video_headers[0].session_nonce, kSession);
  CHECK_EQ(device.video_headers[0].video_stream_id, kStream);
  CHECK_EQ(device.video_headers[0].seq, 42U);
  CHECK_EQ(device.video_headers[0].timestamp_us, kTimestamp);
  CHECK_EQ(device.video_payloads[0], frame);
}

void test_header_boundaries_are_rejected_before_payload_arrives() {
  auto make_header = [](MessageType type, std::uint32_t payload_len) {
    Header header;
    header.type = static_cast<std::uint8_t>(type);
    header.session_nonce = 1;
    header.video_stream_id =
        type == MessageType::Video || type == MessageType::Input ? 2 : 0;
    header.payload_len = payload_len;
    return header;
  };

  std::vector<std::pair<Header, ErrorCode>> cases;
  {
    Header header = make_header(MessageType::Control, 0);
    header.fragment_total = 0;
    cases.emplace_back(header, ErrorCode::InvalidFragmentation);
  }
  {
    Header header = make_header(MessageType::Control, 0);
    header.fragment_index = 1;
    header.fragment_total = 1;
    cases.emplace_back(header, ErrorCode::InvalidFragmentation);
  }
  {
    Header header = make_header(MessageType::Video, 1);
    header.fragment_total = 65;
    cases.emplace_back(header, ErrorCode::InvalidFragmentation);
  }
  {
    Header header = make_header(MessageType::Control, 0);
    header.fragment_total = 2;
    cases.emplace_back(header, ErrorCode::InvalidFragmentation);
  }
  {
    Header header = make_header(MessageType::Input, 1);
    header.fragment_total = 2;
    cases.emplace_back(header, ErrorCode::InvalidFragmentation);
  }
  {
    Header header = make_header(MessageType::Clock, 32);
    header.fragment_total = 2;
    cases.emplace_back(header, ErrorCode::InvalidFragmentation);
  }
  cases.emplace_back(make_header(MessageType::Video, 0), ErrorCode::EmptyVideoFragment);
  {
    Header header = make_header(MessageType::Video, 1);
    header.video_stream_id = 0;
    cases.emplace_back(header, ErrorCode::InvalidVideoStreamId);
  }
  {
    Header header = make_header(MessageType::Input, 1);
    header.video_stream_id = 0;
    cases.emplace_back(header, ErrorCode::InvalidVideoStreamId);
  }
  {
    Header header = make_header(MessageType::Control, 0);
    header.session_nonce = 0;
    cases.emplace_back(header, ErrorCode::InvalidSessionNonce);
  }
  {
    Header header = make_header(MessageType::Video, 1);
    header.flags = 0x0004;
    cases.emplace_back(header, ErrorCode::InvalidFlags);
  }
  {
    Header header = make_header(MessageType::Control, 0);
    header.flags = deskmate::protocol::kFlagKeyFrame;
    cases.emplace_back(header, ErrorCode::InvalidFlags);
  }
  cases.emplace_back(make_header(MessageType::Control, 4097), ErrorCode::PayloadTooLarge);
  cases.emplace_back(make_header(MessageType::Video, 65537), ErrorCode::PayloadTooLarge);

  for (const auto& [header, expected] : cases) {
    MessageStreamDecoder decoder;
    const auto events = decoder.feed(deskmate::protocol::encode_header(header));
    CHECK_EQ(events.size(), 1U);
    CHECK_EQ(static_cast<int>(events[0].kind),
             static_cast<int>(StreamEventKind::StreamError));
    CHECK_EQ(static_cast<int>(events[0].error.code), static_cast<int>(expected));
    CHECK(decoder.failed());
  }
}

void test_truncated_header_waits_for_more_bytes() {
  Header header;
  header.type = static_cast<std::uint8_t>(MessageType::Control);
  header.session_nonce = 0x01020304;
  header.seq = 3;
  header.payload_len = 2;
  const auto header_bytes = deskmate::protocol::encode_header(header);
  const std::vector<std::uint8_t> packet =
      concat({std::vector<std::uint8_t>(header_bytes.begin(), header_bytes.end()),
              {0xAA, 0xBB}});

  MessageStreamDecoder decoder(StreamDecoderConfig{0x01020304, 0});
  auto events = decoder.feed(std::span<const std::uint8_t>(packet).first(31));
  CHECK(events.empty());
  CHECK(!decoder.failed());
  events = decoder.feed(std::span<const std::uint8_t>(packet).subspan(31));
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::Message));
  CHECK_EQ(events[0].payload, std::vector<std::uint8_t>({0xAA, 0xBB}));

  const auto short_header = deskmate::protocol::decode_header(
      std::span<const std::uint8_t>(header_bytes).first(31));
  CHECK(!short_header);
  CHECK_EQ(static_cast<int>(short_header.error().code),
           static_cast<int>(ErrorCode::TruncatedHeader));
}

void test_stale_session_and_stream_are_discarded_without_disconnect() {
  constexpr std::uint32_t kSession = 0x11112222;
  constexpr std::uint32_t kStream = 0x33334444;
  MessageStreamDecoder decoder(StreamDecoderConfig{kSession, kStream});

  const auto wrong_session = encode_or_fail(
      make_packet(MessageType::Control, 0x99998888, 0, 1, {0x01}));
  auto events = decoder.feed(wrong_session);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind),
           static_cast<int>(StreamEventKind::RejectedMessage));
  CHECK_EQ(static_cast<int>(events[0].error.code),
           static_cast<int>(ErrorCode::SessionMismatch));
  CHECK(!decoder.failed());

  const auto wrong_stream = encode_or_fail(
      make_packet(MessageType::Video, kSession, 0xAAAAAAAA, 7, {0x02}, 0, 1,
                  deskmate::protocol::kFlagKeyFrame, 10));
  events = decoder.feed(wrong_stream);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].error.code),
           static_cast<int>(ErrorCode::VideoStreamMismatch));
  CHECK(!decoder.failed());

  events = decoder.feed(encode_or_fail(
      make_packet(MessageType::Input, kSession, 0xBBBBBBBB, 3, {0x05})));
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].error.code),
           static_cast<int>(ErrorCode::VideoStreamMismatch));
  CHECK(!decoder.failed());

  events = decoder.feed(encode_or_fail(
      make_packet(MessageType::Control, kSession, 0, 2, {0x03})));
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::Message));

  events = decoder.feed(encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 8, {0x04}, 0, 1,
                  deskmate::protocol::kFlagKeyFrame, 20)));
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::VideoFrame));
}

void test_unknown_message_type_is_discarded_and_stream_continues() {
  constexpr std::uint32_t kSession = 0xABCDEF01;
  Header unknown;
  unknown.type = 0x7F;
  unknown.session_nonce = kSession;
  unknown.payload_len = 3;
  MessageStreamDecoder decoder(StreamDecoderConfig{kSession, 0});
  auto events = decoder.feed(deskmate::protocol::encode_header(unknown));
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].error.code),
           static_cast<int>(ErrorCode::UnsupportedMessageType));
  CHECK(!decoder.failed());

  std::vector<std::uint8_t> rest{0x01, 0x02, 0x03};
  const auto message = encode_or_fail(
      make_packet(MessageType::Control, kSession, 0, 9, {0x55}));
  rest.insert(rest.end(), message.begin(), message.end());
  events = decoder.feed(rest);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::Message));
  CHECK_EQ(events[0].payload, std::vector<std::uint8_t>({0x55}));
}

void test_control_message_can_interleave_between_video_fragments() {
  constexpr std::uint32_t kSession = 0x0A0B0C0D;
  constexpr std::uint32_t kStream = 0x0E0F1011;
  MessageStreamDecoder decoder(StreamDecoderConfig{kSession, kStream});
  const auto fragment_0 = encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 50, {0x10, 0x11}, 0, 2,
                  deskmate::protocol::kFlagKeyFrame, 1000));
  const auto control = encode_or_fail(
      make_packet(MessageType::Control, kSession, 0, 4, {0x20}));
  const auto fragment_1 = encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 50, {0x12}, 1, 2,
                  deskmate::protocol::kFlagKeyFrame, 1000));

  auto events = decoder.feed(fragment_0);
  CHECK(events.empty());
  const auto control_and_fragment = concat({control, fragment_1});
  events = decoder.feed(control_and_fragment);
  CHECK_EQ(events.size(), 2U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::Message));
  CHECK_EQ(events[0].payload, std::vector<std::uint8_t>({0x20}));
  CHECK_EQ(static_cast<int>(events[1].kind), static_cast<int>(StreamEventKind::VideoFrame));
  CHECK_EQ(events[1].payload, std::vector<std::uint8_t>({0x10, 0x11, 0x12}));
}

void test_video_fragment_anomalies_are_detected_and_retired() {
  constexpr std::uint32_t kSession = 0xCAFEBABE;
  constexpr std::uint32_t kStream = 0x0BADF00D;
  MessageStreamDecoder decoder(StreamDecoderConfig{kSession, kStream});

  const auto fragment_0 = encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 10, {0x10}, 0, 2,
                  deskmate::protocol::kFlagKeyFrame, 100));
  const auto fragment_1 = encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 10, {0x11}, 1, 2,
                  deskmate::protocol::kFlagKeyFrame, 100));
  auto events = decoder.feed(fragment_0);
  CHECK(events.empty());
  events = decoder.feed(fragment_0);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].error.code),
           static_cast<int>(ErrorCode::DuplicateFragment));
  events = decoder.feed(fragment_1);
  CHECK(events.empty());

  const auto metadata_mismatch = encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 11, {0x12}, 0, 2,
                  deskmate::protocol::kFlagKeyFrame, 200));
  const auto metadata_mismatch_2 = encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 11, {0x13}, 1, 2,
                  deskmate::protocol::kFlagKeyFrame, 201));
  const auto metadata_mismatch_retry = encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 11, {0x14}, 1, 2,
                  deskmate::protocol::kFlagKeyFrame, 200));
  events = decoder.feed(metadata_mismatch);
  CHECK(events.empty());
  events = decoder.feed(metadata_mismatch_2);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].error.code),
           static_cast<int>(ErrorCode::FragmentMetadataMismatch));
  events = decoder.feed(metadata_mismatch_retry);
  CHECK(events.empty());
}

void test_interleaved_frame_is_detected_and_new_frame_can_complete() {
  constexpr std::uint32_t kSession = 0x10101010;
  constexpr std::uint32_t kStream = 0x20202020;
  MessageStreamDecoder decoder(StreamDecoderConfig{kSession, kStream});

  const auto old_0 = encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 20, {0x01}, 0, 2,
                  deskmate::protocol::kFlagKeyFrame, 100));
  const auto new_0 = encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 21, {0x02}, 0, 2,
                  deskmate::protocol::kFlagKeyFrame, 200));
  const auto new_1 = encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 21, {0x03}, 1, 2,
                  deskmate::protocol::kFlagKeyFrame, 200));

  auto events = decoder.feed(old_0);
  CHECK(events.empty());
  events = decoder.feed(new_0);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].error.code),
           static_cast<int>(ErrorCode::InterleavedFrame));
  events = decoder.feed(new_1);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::VideoFrame));
  CHECK_EQ(events[0].header.seq, 21U);
  CHECK_EQ(events[0].payload, std::vector<std::uint8_t>({0x02, 0x03}));
}

void test_recovery_idr_prefix_is_validated_and_stripped() {
  constexpr std::uint32_t kSession = 0x31415926;
  constexpr std::uint32_t kStream = 0x27182818;
  deskmate::protocol::VideoFrameToSend frame;
  frame.session_nonce = kSession;
  frame.video_stream_id = kStream;
  frame.seq = 30;
  frame.timestamp_us = 123456;
  frame.flags = deskmate::protocol::kFlagKeyFrame |
                deskmate::protocol::kFlagRecoveryIdr;
  frame.recovery_id = 0x11223344;
  frame.payload = {0xDE, 0xAD, 0xBE, 0xEF, 0x99};
  const auto fragments = deskmate::protocol::encode_video_fragments(frame, 2);
  CHECK(fragments);
  CHECK_EQ(fragments.value().size(), 5U);

  MessageStreamDecoder decoder(StreamDecoderConfig{kSession, kStream});
  std::vector<std::uint8_t> encoded;
  for (const auto& fragment : fragments.value()) {
    encoded.insert(encoded.end(), fragment.begin(), fragment.end());
  }
  const auto events = decoder.feed(encoded);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::VideoFrame));
  CHECK(events[0].recovery_id.has_value());
  CHECK_EQ(*events[0].recovery_id, 0x11223344U);
  CHECK_EQ(events[0].payload, frame.payload);

  const auto missing_prefix = encode_or_fail(
      make_packet(MessageType::Video, kSession, kStream, 31, {0x01, 0x02, 0x03}, 0, 1,
                  deskmate::protocol::kFlagKeyFrame |
                      deskmate::protocol::kFlagRecoveryIdr,
                  123));
  MessageStreamDecoder second_decoder(StreamDecoderConfig{kSession, kStream});
  const auto errors = second_decoder.feed(missing_prefix);
  CHECK_EQ(errors.size(), 1U);
  CHECK_EQ(static_cast<int>(errors[0].error.code),
           static_cast<int>(ErrorCode::RecoveryIdMissing));
}

void test_video_fragment_encoder_enforces_protocol_limits() {
  deskmate::protocol::VideoFrameToSend frame;
  frame.session_nonce = 1;
  frame.video_stream_id = 2;
  frame.seq = 3;
  frame.timestamp_us = 4;
  frame.flags = deskmate::protocol::kFlagKeyFrame;
  frame.payload = std::vector<std::uint8_t>(65, 0xAA);
  auto fragments = deskmate::protocol::encode_video_fragments(frame, 1);
  CHECK(!fragments);
  CHECK_EQ(static_cast<int>(fragments.error().code),
           static_cast<int>(ErrorCode::InvalidLocalArgument));

  frame.payload = std::vector<std::uint8_t>(64, 0xBB);
  fragments = deskmate::protocol::encode_video_fragments(frame, 1);
  CHECK(fragments);
  CHECK_EQ(fragments.value().size(), 64U);
  MessageStreamDecoder decoder(StreamDecoderConfig{1, 2});
  std::vector<std::uint8_t> encoded;
  for (const auto& fragment : fragments.value()) {
    const auto decoded = deskmate::protocol::decode_header(fragment);
    CHECK(decoded);
    CHECK_EQ(static_cast<unsigned>(decoded.value().fragment_total), 64U);
    encoded.insert(encoded.end(), fragment.begin(), fragment.end());
  }
  const auto events = decoder.feed(encoded);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::VideoFrame));
  CHECK_EQ(events[0].payload, frame.payload);

  frame.payload = {};
  CHECK(!deskmate::protocol::encode_video_fragments(frame, 1));
  frame.payload = {0x01};
  frame.video_stream_id = 0;
  CHECK(!deskmate::protocol::encode_video_fragments(frame, 1));
  frame.video_stream_id = 2;
  CHECK(!deskmate::protocol::encode_video_fragments(frame, 0));
  frame.flags = deskmate::protocol::kFlagRecoveryIdr;
  CHECK(!deskmate::protocol::encode_video_fragments(frame, 1));
  frame.recovery_id = 7;
  frame.flags = deskmate::protocol::kFlagKeyFrame;
  CHECK(!deskmate::protocol::encode_video_fragments(frame, 1));
}

void test_control_payload_round_trip_and_validation() {
  const std::array<deskmate::protocol::ControlOpcode, 11> opcodes{
      deskmate::protocol::ControlOpcode::ClientHello,
      deskmate::protocol::ControlOpcode::StreamPrepare,
      deskmate::protocol::ControlOpcode::StreamReady,
      deskmate::protocol::ControlOpcode::StreamCommit,
      deskmate::protocol::ControlOpcode::StreamCommitted,
      deskmate::protocol::ControlOpcode::Pause,
      deskmate::protocol::ControlOpcode::PauseAck,
      deskmate::protocol::ControlOpcode::Resume,
      deskmate::protocol::ControlOpcode::Heartbeat,
      deskmate::protocol::ControlOpcode::RequestIdr,
      deskmate::protocol::ControlOpcode::ProtocolError,
  };
  for (const auto opcode : opcodes) {
    deskmate::protocol::ControlMessage message;
    message.opcode = opcode;
    message.proto_rev = opcode == deskmate::protocol::ControlOpcode::ClientHello ||
                                opcode == deskmate::protocol::ControlOpcode::StreamPrepare
                            ? 9
                            : 0;
    message.config_id = 42;
    message.body = {0x01, 0x02, 0x03};
    const auto payload = deskmate::protocol::encode_control_payload(message);
    CHECK(payload);
    const auto decoded = deskmate::protocol::decode_control_payload(payload.value());
    CHECK(decoded);
    CHECK_EQ(static_cast<int>(decoded.value().opcode), static_cast<int>(opcode));
    CHECK_EQ(decoded.value().proto_rev, message.proto_rev);
    CHECK_EQ(decoded.value().config_id, message.config_id);
    CHECK_EQ(decoded.value().body, message.body);
  }

  deskmate::protocol::ControlMessage hello;
  hello.opcode = deskmate::protocol::ControlOpcode::ClientHello;
  hello.proto_rev = 0;
  CHECK(!deskmate::protocol::encode_control_payload(hello));

  hello.proto_rev = 1;
  auto encoded = deskmate::protocol::encode_control_payload(hello);
  CHECK(encoded);
  encoded.value()[1] = 1;
  const auto reserved = deskmate::protocol::decode_control_payload(encoded.value());
  CHECK(!reserved);
  CHECK_EQ(static_cast<int>(reserved.error().code),
           static_cast<int>(ErrorCode::InvalidControlPayload));

  std::vector<std::uint8_t> unknown_opcode(10, 0);
  unknown_opcode[0] = 0x7F;
  const auto unknown = deskmate::protocol::decode_control_payload(unknown_opcode);
  CHECK(!unknown);
  CHECK_EQ(static_cast<int>(unknown.error().code),
           static_cast<int>(ErrorCode::UnsupportedControlOpcode));

  hello.body.assign(4086, 0x5A);
  CHECK(deskmate::protocol::encode_control_payload(hello));
  hello.body.push_back(0x5A);
  CHECK(!deskmate::protocol::encode_control_payload(hello));

  const std::vector<std::uint8_t> oversized_payload(4097, 0);
  const auto oversized =
      deskmate::protocol::decode_control_payload(oversized_payload);
  CHECK(!oversized);
  CHECK_EQ(static_cast<int>(oversized.error().code),
           static_cast<int>(ErrorCode::PayloadTooLarge));
}

void test_payload_and_frame_length_boundaries() {
  constexpr std::uint32_t kSession = 0x12345678;
  constexpr std::uint32_t kStream = 0x87654321;

  std::vector<std::uint8_t> maximum_control(4096, 0x5A);
  const auto control_packet =
      encode_or_fail(make_packet(MessageType::Control, kSession, 0, 1, maximum_control));
  MessageStreamDecoder decoder(StreamDecoderConfig{kSession, kStream});
  auto events = decoder.feed(control_packet);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::Message));
  CHECK_EQ(events[0].payload.size(), 4096U);

  Packet oversized_control =
      make_packet(MessageType::Control, kSession, 0, 2,
                  std::vector<std::uint8_t>(4097, 0));
  const auto rejected_control = deskmate::protocol::encode_packet(oversized_control);
  CHECK(!rejected_control);
  CHECK_EQ(static_cast<int>(rejected_control.error().code),
           static_cast<int>(ErrorCode::PayloadTooLarge));

  constexpr std::size_t kMaximumFrame = 64U * 65536U;
  std::vector<std::uint8_t> maximum_frame(kMaximumFrame);
  for (std::size_t block = 0; block < 64; ++block) {
    std::fill_n(maximum_frame.begin() + static_cast<std::ptrdiff_t>(block * 65536U),
                65536U, static_cast<std::uint8_t>(block));
  }
  deskmate::protocol::VideoFrameToSend frame;
  frame.session_nonce = kSession;
  frame.video_stream_id = kStream;
  frame.seq = 3;
  frame.timestamp_us = 9;
  frame.flags = deskmate::protocol::kFlagKeyFrame;
  frame.payload = maximum_frame;
  const auto fragments = deskmate::protocol::encode_video_fragments(frame, 65536);
  CHECK(fragments);
  CHECK_EQ(fragments.value().size(), 64U);

  MessageStreamDecoder frame_decoder(StreamDecoderConfig{kSession, kStream});
  std::vector<std::uint8_t> encoded;
  encoded.reserve(kMaximumFrame + fragments.value().size() * 32U);
  for (const auto& fragment : fragments.value()) {
    encoded.insert(encoded.end(), fragment.begin(), fragment.end());
  }
  events = frame_decoder.feed(encoded);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind), static_cast<int>(StreamEventKind::VideoFrame));
  CHECK_EQ(events[0].payload.size(), kMaximumFrame);
  CHECK_EQ(events[0].payload.front(), 0U);
  CHECK_EQ(events[0].payload.back(), 63U);

  frame.payload.push_back(0);
  const auto too_large = deskmate::protocol::encode_video_fragments(frame, 65536);
  CHECK(!too_large);
  CHECK_EQ(static_cast<int>(too_large.error().code),
           static_cast<int>(ErrorCode::PayloadTooLarge));
}

void test_golden_vectors() {
  std::ifstream manifest(golden_directory + "/manifest.txt");
  CHECK(manifest.is_open());

  std::size_t vector_count = 0;
  std::string line;
  while (std::getline(manifest, line)) {
    const std::string_view trimmed = trim(line);
    if (trimmed.empty() || trimmed.front() == '#') {
      continue;
    }

    std::array<std::string_view, 4> fields{};
    std::size_t field_index = 0;
    std::size_t field_start = 0;
    while (field_index < fields.size()) {
      const std::size_t separator = trimmed.find('|', field_start);
      if (separator == std::string_view::npos) {
        fields[field_index++] = trim(trimmed.substr(field_start));
        break;
      }
      fields[field_index++] = trim(trimmed.substr(field_start, separator - field_start));
      field_start = separator + 1;
    }
    CHECK_EQ(field_index, fields.size());

    std::vector<std::uint8_t> packet;
    std::vector<std::uint8_t> expected_payload;
    CHECK(decode_hex(fields[3], packet));
    CHECK(decode_hex(fields[2], expected_payload));

    MessageStreamDecoder decoder;
    std::vector<deskmate::protocol::StreamEvent> events;
    for (const std::uint8_t byte : packet) {
      auto received = decoder.feed(std::span<const std::uint8_t>(&byte, 1));
      for (auto& event : received) {
        events.push_back(std::move(event));
      }
    }

    ++vector_count;
    const std::string_view expectation = fields[1];
    if (expectation == "message") {
      CHECK(!decoder.failed());
      CHECK_EQ(events.size(), 1U);
      CHECK_EQ(static_cast<int>(events[0].kind),
               static_cast<int>(StreamEventKind::Message));
      CHECK_EQ(events[0].payload, expected_payload);
      if (fields[0] == "input_pen") {
        const auto pen = deskmate::protocol::decode_pen_input_payload(
            events[0].payload);
        CHECK(pen);
        CHECK(pen.value().phase == deskmate::protocol::PenPhase::Move);
        CHECK_EQ(pen.value().x, 0.5F);
        CHECK_EQ(pen.value().y, 0.25F);
        CHECK_EQ(pen.value().pressure, 0.75F);
        CHECK_EQ(pen.value().tilt_x, -15.0F);
        CHECK_EQ(pen.value().tilt_y, 20.0F);
        CHECK_EQ(pen.value().twist, 90.0F);
      } else if (fields[0] == "control_tablet_target_info") {
        const auto ctrl = deskmate::protocol::decode_control_payload(
            events[0].payload);
        CHECK(ctrl);
        CHECK(ctrl.value().opcode ==
              deskmate::protocol::ControlOpcode::TabletTargetInfo);
        const auto target = deskmate::protocol::decode_tablet_target_info(
            ctrl.value().body);
        CHECK(target);
        CHECK_EQ(target.value().target_width_px, 3840U);
        CHECK_EQ(target.value().target_height_px, 2160U);
      } else if (fields[0] == "control_clipboard_sync") {
        const auto ctrl = deskmate::protocol::decode_control_payload(
            events[0].payload);
        CHECK(ctrl);
        CHECK(ctrl.value().opcode ==
              deskmate::protocol::ControlOpcode::ClipboardSync);
        CHECK(!deskmate::protocol::is_touch_bar_opcode(ctrl.value().opcode));
        const auto chunk = deskmate::protocol::decode_clipboard_sync_chunk(
            ctrl.value().body);
        CHECK(chunk);
        CHECK_EQ(chunk.value().encoding_version,
                 deskmate::protocol::kClipboardSyncEncodingVersion);
        CHECK_EQ(chunk.value().flags, 0U);
        CHECK_EQ(chunk.value().chunk_index, 0U);
        CHECK_EQ(chunk.value().chunk_total, 1U);
        CHECK_EQ(chunk.value().transfer_id, 1U);
        CHECK_EQ(chunk.value().total_utf8_bytes, 2U);
        CHECK_EQ(chunk.value().content_hash32,
                 deskmate::protocol::fnv1a_32("Hi"));
        CHECK_EQ(chunk.value().utf8_chunk, std::string("Hi"));
      } else if (fields[0] == "control_mic_control") {
        const auto ctrl = deskmate::protocol::decode_control_payload(
            events[0].payload);
        CHECK(ctrl);
        CHECK(ctrl.value().opcode ==
              deskmate::protocol::ControlOpcode::MicControl);
        CHECK(!deskmate::protocol::is_touch_bar_opcode(ctrl.value().opcode));
        const auto mic = deskmate::protocol::decode_mic_control(ctrl.value().body);
        CHECK(mic);
        CHECK(mic.value().command ==
              deskmate::protocol::MicControlCommand::Start);
        CHECK_EQ(mic.value().flags,
                 deskmate::protocol::kMicControlFlagAecNsEnabled);
        CHECK_EQ(mic.value().channels, 1U);
        CHECK_EQ(mic.value().sample_rate_hz, 48000U);
      } else if (fields[0] == "control_set_color_profile") {
        const auto ctrl = deskmate::protocol::decode_control_payload(
            events[0].payload);
        CHECK(ctrl);
        CHECK(ctrl.value().opcode ==
              deskmate::protocol::ControlOpcode::SetColorProfile);
        CHECK(!deskmate::protocol::is_touch_bar_opcode(ctrl.value().opcode));
        const auto cp = deskmate::protocol::decode_color_profile(ctrl.value().body);
        CHECK(cp);
        CHECK_EQ(cp.value().flags,
                 static_cast<std::uint8_t>(
                     deskmate::protocol::kColorProfileFlagAck |
                     deskmate::protocol::kColorProfileFlagFallback8Bit));
        CHECK(cp.value().color_mode ==
              deskmate::protocol::ColorProfileMode::DisplayP3);
        CHECK_EQ(static_cast<std::uint8_t>(cp.value().dynamic_range_mode), 5U);
      } else if (fields[0] == "audio_uplink_mic") {
        const auto audio = deskmate::protocol::decode_audio_payload(
            events[0].payload);
        CHECK(audio);
        CHECK_EQ(audio.value().channels, 1U);
        CHECK_EQ(audio.value().flags, deskmate::protocol::kAudioFlagUplinkMic);
        CHECK_EQ(audio.value().sample_rate_hz, 48000U);
        CHECK_EQ(audio.value().data,
                 std::vector<std::uint8_t>({0x01, 0x02, 0x03, 0x04}));
      }
    } else if (expectation == "video") {
      CHECK(!decoder.failed());
      CHECK_EQ(events.size(), 1U);
      CHECK_EQ(static_cast<int>(events[0].kind),
               static_cast<int>(StreamEventKind::VideoFrame));
      CHECK_EQ(events[0].payload, expected_payload);
    } else if (expectation == "unsupported") {
      CHECK(!decoder.failed());
      CHECK_EQ(events.size(), 1U);
      CHECK_EQ(static_cast<int>(events[0].kind),
               static_cast<int>(StreamEventKind::RejectedMessage));
      CHECK_EQ(static_cast<int>(events[0].error.code),
               static_cast<int>(ErrorCode::UnsupportedMessageType));
    } else if (expectation == "incomplete") {
      CHECK(!decoder.failed());
      CHECK(events.empty());
    } else if (expectation.starts_with("error:")) {
      const auto expected_code = parse_error_code(expectation.substr(6));
      CHECK(expected_code.has_value());
      CHECK(decoder.failed());
      CHECK_EQ(events.size(), 1U);
      CHECK_EQ(static_cast<int>(events[0].kind),
               static_cast<int>(StreamEventKind::StreamError));
      CHECK_EQ(static_cast<int>(events[0].error.code),
               static_cast<int>(*expected_code));
    } else {
      CHECK(false);
    }
  }
  CHECK(vector_count >= 20U);
}

void test_input_multitouch_flags_round_trip() {
  deskmate::protocol::InputEvent event;
  event.kind = deskmate::protocol::InputKind::TouchMove;
  event.pointer_id = 9;
  event.flags = static_cast<std::uint16_t>(
      deskmate::protocol::kInputFlagPrimaryButton |
      deskmate::protocol::kInputFlagMultiTouchFrame |
      deskmate::protocol::kInputFlagFrameCommit |
      ((10U << deskmate::protocol::kInputFlagContactCountShift) &
       deskmate::protocol::kInputFlagContactCountMask));
  event.x = 0.25F;
  event.y = 0.75F;
  event.dx = -0.0125F;
  event.dy = 0.03125F;
  event.keycode = 0;

  const auto encoded = deskmate::protocol::encode_input_payload(event);
  CHECK(encoded);
  CHECK_EQ(encoded.value().size(), 28U);

  const auto decoded = deskmate::protocol::decode_input_payload(encoded.value());
  CHECK(decoded);
  CHECK_EQ(static_cast<int>(decoded.value().kind),
           static_cast<int>(deskmate::protocol::InputKind::TouchMove));
  CHECK_EQ(decoded.value().pointer_id, 9U);
  CHECK_EQ(decoded.value().flags, event.flags);
  CHECK_EQ((decoded.value().flags & deskmate::protocol::kInputFlagContactCountMask) >>
               deskmate::protocol::kInputFlagContactCountShift,
           10);
  CHECK((decoded.value().flags & deskmate::protocol::kInputFlagMultiTouchFrame) != 0U);
  CHECK((decoded.value().flags & deskmate::protocol::kInputFlagFrameCommit) != 0U);
  CHECK_EQ(decoded.value().x, 0.25F);
  CHECK_EQ(decoded.value().y, 0.75F);
  CHECK_EQ(decoded.value().dx, -0.0125F);
  CHECK_EQ(decoded.value().dy, 0.03125F);
}

void test_set_work_mode_and_release_all_round_trip() {
  using namespace deskmate::protocol;
  const SetWorkModeMessage req{WorkMode::KeyboardTrackpad, kWorkModeFlagAck};
  const auto encoded = encode_set_work_mode(req);
  CHECK(encoded);
  CHECK_EQ(encoded.value().size(), 2U);
  const auto decoded = decode_set_work_mode(encoded.value());
  CHECK(decoded);
  CHECK(decoded.value() == req);

  ControlMessage ctrl;
  ctrl.opcode = ControlOpcode::SetWorkMode;
  ctrl.proto_rev = 0;
  ctrl.config_id = 1;
  ctrl.body = encoded.value();
  const auto wire = encode_control_payload(ctrl);
  CHECK(wire);
  const auto ctrl_back = decode_control_payload(wire.value());
  CHECK(ctrl_back);
  CHECK(ctrl_back.value().opcode == ControlOpcode::SetWorkMode);
  CHECK(ctrl_back.value().body == encoded.value());

  InputEvent release_all;
  release_all.kind = InputKind::Key;
  release_all.flags = kKeyFlagReleaseAll;
  release_all.keycode = 0;
  const auto rel_encoded = encode_input_payload(release_all);
  CHECK(rel_encoded);
  const auto rel_decoded = decode_input_payload(rel_encoded.value());
  CHECK(rel_decoded);
  CHECK_EQ(rel_decoded.value().flags, kKeyFlagReleaseAll);
  CHECK_EQ(rel_decoded.value().keycode, 0U);

  InputEvent normal_zero;
  normal_zero.kind = InputKind::Key;
  normal_zero.flags = kKeyFlagDown;
  normal_zero.keycode = 0;
  CHECK(!encode_input_payload(normal_zero));

  InputEvent trackpad_ev;
  trackpad_ev.kind = InputKind::TouchMove;
  trackpad_ev.pointer_id = 1;
  trackpad_ev.flags = kInputFlagTrackpadSurface | kInputFlagMultiTouchFrame |
                      kInputFlagFrameCommit |
                      (2U << kInputFlagContactCountShift);
  trackpad_ev.x = 0.5F;
  trackpad_ev.y = 0.4F;
  trackpad_ev.dx = 1.666F;
  const auto tp_encoded = encode_input_payload(trackpad_ev);
  CHECK(tp_encoded);
  const auto tp_decoded = decode_input_payload(tp_encoded.value());
  CHECK(tp_decoded);
  CHECK((tp_decoded.value().flags & kInputFlagTrackpadSurface) != 0);
}

void test_touch_bar_protocol_messages_round_trip_and_validation() {
  using namespace deskmate::protocol;

  const TouchBarSubscribeMessage sub{
      static_cast<std::uint8_t>(kTouchBarFlagPreferSub | kTouchBarFlagPreferWords),
      static_cast<std::uint16_t>(kTbFeatSystemState | kTbFeatMediaState |
                                 kTbFeatLyrics | kTbFeatMediaArt | kTbFeatSpectrum),
      24, 16, 64, 1};
  const auto sub_enc = encode_touch_bar_subscribe(sub);
  CHECK(sub_enc);
  CHECK_EQ(sub_enc.value().size(), 12U);
  const auto sub_dec = decode_touch_bar_subscribe(sub_enc.value());
  CHECK(sub_dec);
  CHECK(sub_dec.value() == sub);

  ControlMessage ctrl;
  ctrl.opcode = ControlOpcode::TouchBarSubscribe;
  ctrl.config_id = 1;
  ctrl.body = sub_enc.value();
  const auto ctrl_wire = encode_control_payload(ctrl);
  CHECK(ctrl_wire);
  const auto ctrl_dec = decode_control_payload(ctrl_wire.value());
  CHECK(ctrl_dec);
  CHECK(ctrl_dec.value().opcode == ControlOpcode::TouchBarSubscribe);

  TouchBarSystemStateMessage sys;
  sys.app_category = TouchBarAppCategory::Ide;
  sys.state_flags = kTbSysFlagVolumeValid | kTbSysFlagBrightnessValid | kTbSysFlagBatteryValid;
  sys.volume_pct = 68;
  sys.brightness_pct = 82;
  sys.cpu_pct = 25;
  sys.mem_pct = 61;
  sys.battery_pct = 90;
  sys.ime_mode = TouchBarImeMode::Zh;
  sys.host_epoch_ms = 1796265000000ULL;
  sys.app_id = "com.microsoft.VSCode";
  sys.app_name = "Visual Studio Code";
  sys.ime_label = "中";
  const auto sys_enc = encode_touch_bar_system_state(sys);
  CHECK(sys_enc);
  const auto sys_dec = decode_touch_bar_system_state(sys_enc.value());
  CHECK(sys_dec);
  CHECK(sys_dec.value() == sys);

  TouchBarMediaStateMessage media;
  media.playback_state = TouchBarPlaybackState::Playing;
  media.media_flags = kTbMediaFlagHasLyrics | kTbMediaFlagHasArt | kTbMediaFlagCanSeek;
  media.track_id = 0x12345678U;
  media.duration_ms = 269000U;
  media.position_ms = 62400U;
  media.playback_rate_x1000 = 1000U;
  media.anchor_host_us = 9876543210ULL;
  media.title = "晴天";
  media.artist = "周杰伦";
  media.album = "叶惠美";
  media.source_app = "网易云音乐";
  const auto media_enc = encode_touch_bar_media_state(media);
  CHECK(media_enc);
  const auto media_dec = decode_touch_bar_media_state(media_enc.value());
  CHECK(media_dec);
  CHECK(media_dec.value() == media);

  TouchBarLyricStateMessage lyric;
  lyric.lyric_flags = kTbLyricFlagHasWordTiming;
  lyric.track_id = media.track_id;
  lyric.line_index = 14;
  lyric.line_start_ms = 62400;
  lyric.line_end_ms = 66100;
  lyric.text = "故事的小黄花 从出生那年就飘着";
  lyric.sub_text = "";
  lyric.next_text = "童年的荡秋千 随记忆一直晃到现在";
  lyric.word_spans = {
      TouchBarLyricWordSpan{0, 60, 6},
      TouchBarLyricWordSpan{650, 45, 3},
      TouchBarLyricWordSpan{1100, 90, 9},
  };
  const auto lyric_enc = encode_touch_bar_lyric_state(lyric);
  CHECK(lyric_enc);
  const auto lyric_dec = decode_touch_bar_lyric_state(lyric_enc.value());
  CHECK(lyric_dec);
  CHECK(lyric_dec.value() == lyric);

  TouchBarLyricStateMessage bad_lyric = lyric;
  bad_lyric.line_end_ms = 100;
  CHECK(!encode_touch_bar_lyric_state(bad_lyric));

  TouchBarMediaArtMessage art;
  art.image_format = TouchBarArtFormat::WebP;
  art.width = 64;
  art.height = 64;
  art.accent_r = 78;
  art.accent_g = 162;
  art.accent_b = 255;
  art.track_id = media.track_id;
  art.image_bytes = {0x52, 0x49, 0x46, 0x46, 0x10, 0x20, 0x30};
  const auto art_enc = encode_touch_bar_media_art(art);
  CHECK(art_enc);
  const auto art_dec = decode_touch_bar_media_art(art_enc.value());
  CHECK(art_dec);
  CHECK(art_dec.value() == art);

  TouchBarMediaArtMessage huge_art = art;
  huge_art.image_bytes.assign(kTbMaxMediaArtBytes + 1, 0xFF);
  CHECK(!encode_touch_bar_media_art(huge_art));

  TouchBarSpectrumMessage spec;
  spec.peak_level = 210;
  spec.flags = 0;
  spec.frame_seq = 42;
  spec.bands = {10, 30, 80, 120, 200, 180, 140, 90, 60, 40, 25, 20, 15, 10, 8, 5};
  const auto spec_enc = encode_touch_bar_spectrum(spec);
  CHECK(spec_enc);
  CHECK_EQ(spec_enc.value().size(), 28U);
  const auto spec_dec = decode_touch_bar_spectrum(spec_enc.value());
  CHECK(spec_dec);
  CHECK(spec_dec.value() == spec);

  TouchBarActionMessage act;
  act.action_kind = TouchBarActionKind::CopyTextToClipboard;
  act.flags = 0;
  act.param_i32 = 0;
  act.payload = lyric.text;
  const auto act_enc = encode_touch_bar_action(act);
  CHECK(act_enc);
  const auto act_dec = decode_touch_bar_action(act_enc.value());
  CHECK(act_dec);
  CHECK(act_dec.value() == act);

  TouchBarAppListMessage apps;
  apps.apps = {
      TouchBarAppEntry{kTbAppFlagActive, 0, "com.microsoft.VSCode", "VS Code"},
      TouchBarAppEntry{kTbAppFlagHasBadge, 3, "com.tencent.xinWeChat", "微信"},
  };
  const auto apps_enc = encode_touch_bar_app_list(apps);
  CHECK(apps_enc);
  const auto apps_dec = decode_touch_bar_app_list(apps_enc.value());
  CHECK(apps_dec);
  CHECK(apps_dec.value() == apps);
}

struct TestCase {
  const char* name;
  void (*run)();
};

void test_stream_quality_protocol_round_trip_and_validation() {
  using deskmate::protocol::StreamChromaHint;
  using deskmate::protocol::StreamQualityMessage;
  using deskmate::protocol::StreamQualityPreset;

  const StreamQualityMessage msg{
      StreamQualityPreset::TextSharp,
      StreamChromaHint::Prefer444,
      60,
      deskmate::protocol::kStreamQualityFlagAck,
  };
  const auto encoded = deskmate::protocol::encode_stream_quality(msg);
  CHECK(encoded);
  CHECK_EQ(encoded.value().size(), 12U);
  const auto decoded = deskmate::protocol::decode_stream_quality(encoded.value());
  CHECK(decoded);
  CHECK(decoded.value() == msg);

  deskmate::protocol::ControlMessage ctrl{};
  ctrl.opcode = deskmate::protocol::ControlOpcode::SetStreamQuality;
  ctrl.config_id = 1;
  ctrl.body = encoded.value();
  const auto ctrl_bytes = deskmate::protocol::encode_control_payload(ctrl);
  CHECK(ctrl_bytes);
  const auto ctrl_back = deskmate::protocol::decode_control_payload(ctrl_bytes.value());
  CHECK(ctrl_back);
  CHECK(ctrl_back.value().opcode == deskmate::protocol::ControlOpcode::SetStreamQuality);

  // Auto bitrate (0) is valid; out-of-range bitrate (4 or 121) is rejected.
  StreamQualityMessage auto_msg{};
  auto_msg.preset = StreamQualityPreset::Standard;
  auto_msg.max_bitrate_mbps = 0;
  CHECK(deskmate::protocol::encode_stream_quality(auto_msg));
  auto_msg.max_bitrate_mbps = 4;
  CHECK(!deskmate::protocol::encode_stream_quality(auto_msg));
  auto_msg.max_bitrate_mbps = 121;
  CHECK(!deskmate::protocol::encode_stream_quality(auto_msg));

  // Corrupted version / reserved bytes / short buffer fail cleanly.
  auto bad_ver = encoded.value();
  bad_ver[0] = 9;
  CHECK(!deskmate::protocol::decode_stream_quality(bad_ver));
  auto bad_res = encoded.value();
  bad_res[6] = 1;
  CHECK(!deskmate::protocol::decode_stream_quality(bad_res));
  CHECK(!deskmate::protocol::decode_stream_quality(
      std::span<const std::uint8_t>(encoded.value()).first(11)));
}

void test_pen_input_and_tablet_target_info_round_trip_and_validation() {
  using namespace deskmate::protocol;

  const SetWorkModeMessage wm{WorkMode::DrawingTablet, kWorkModeFlagAck};
  const auto wm_enc = encode_set_work_mode(wm);
  CHECK(wm_enc);
  const auto wm_dec = decode_set_work_mode(wm_enc.value());
  CHECK(wm_dec);
  CHECK(wm_dec.value() == wm);
  CHECK_EQ(work_mode_name(WorkMode::DrawingTablet),
           std::string_view("drawing_tablet"));

  const TabletTargetInfoMessage info{0, 3840, 2160};
  const auto info_enc = encode_tablet_target_info(info);
  CHECK(info_enc);
  CHECK_EQ(info_enc.value().size(), 12U);
  const auto info_dec = decode_tablet_target_info(info_enc.value());
  CHECK(info_dec);
  CHECK(info_dec.value() == info);

  ControlMessage ctrl{};
  ctrl.opcode = ControlOpcode::TabletTargetInfo;
  ctrl.config_id = 1;
  ctrl.body = info_enc.value();
  const auto ctrl_wire = encode_control_payload(ctrl);
  CHECK(ctrl_wire);
  const auto ctrl_dec = decode_control_payload(ctrl_wire.value());
  CHECK(ctrl_dec);
  CHECK(ctrl_dec.value().opcode == ControlOpcode::TabletTargetInfo);

  CHECK(!encode_tablet_target_info(TabletTargetInfoMessage{0, 0, 1080}));
  CHECK(!encode_tablet_target_info(TabletTargetInfoMessage{1, 1920, 1080}));
  auto bad_info = info_enc.value();
  bad_info[0] = 2;
  CHECK(!decode_tablet_target_info(bad_info));
  bad_info = info_enc.value();
  bad_info[2] = 1;
  CHECK(!decode_tablet_target_info(bad_info));
  CHECK(!decode_tablet_target_info(
      std::span<const std::uint8_t>(info_enc.value()).first(11)));
  std::vector<std::uint8_t> info_13b = info_enc.value();
  info_13b.push_back(0x00);
  CHECK(!decode_tablet_target_info(info_13b));
  // Zero width / zero height on wire decode.
  auto zero_w = info_enc.value();
  zero_w[4] = zero_w[5] = zero_w[6] = zero_w[7] = 0;
  CHECK(!decode_tablet_target_info(zero_w));
  auto zero_h = info_enc.value();
  zero_h[8] = zero_h[9] = zero_h[10] = zero_h[11] = 0;
  CHECK(!decode_tablet_target_info(zero_h));

  PenInputEvent pen{};
  pen.phase = PenPhase::Move;
  pen.flags = static_cast<std::uint16_t>(kPenFlagInRange | kPenFlagTipDown |
                                         kPenFlagEraser |
                                         kPenFlagDrawingTabletSurface);
  pen.x = 0.375F;
  pen.y = 0.625F;
  pen.pressure = 0.85F;
  pen.tilt_x = -24.5F;
  pen.tilt_y = 31.25F;
  pen.twist = 120.0F;
  const auto pen_enc = encode_pen_input_payload(pen);
  CHECK(pen_enc);
  CHECK_EQ(pen_enc.value().size(), 32U);
  CHECK(is_pen_input_payload(pen_enc.value()));
  CHECK(!decode_input_payload(pen_enc.value()));
  const auto pen_dec = decode_pen_input_payload(pen_enc.value());
  CHECK(pen_dec);
  CHECK(pen_dec.value() == pen);

  PenInputEvent bad_pen = pen;
  bad_pen.pressure = 1.1F;
  CHECK(!encode_pen_input_payload(bad_pen));
  bad_pen = pen;
  bad_pen.tilt_x = -91.0F;
  CHECK(!encode_pen_input_payload(bad_pen));
  bad_pen = pen;
  bad_pen.twist = 361.0F;
  CHECK(!encode_pen_input_payload(bad_pen));
  bad_pen = pen;
  bad_pen.flags = 0x0040;
  CHECK(!encode_pen_input_payload(bad_pen));
  bad_pen = pen;
  bad_pen.x = std::numeric_limits<float>::quiet_NaN();
  CHECK(!encode_pen_input_payload(bad_pen));

  auto bad_wire = pen_enc.value();
  bad_wire[28] = 1;
  CHECK(!decode_pen_input_payload(bad_wire));
  bad_wire = pen_enc.value();
  bad_wire[1] = 0;
  CHECK(!decode_pen_input_payload(bad_wire));
  CHECK(!decode_pen_input_payload(
      std::span<const std::uint8_t>(pen_enc.value()).first(31)));
  // Decode-side out-of-range checks: length 33B, kind != 7, invalid flags mask, x > 1, y > 1.
  auto pen_33b = pen_enc.value();
  pen_33b.push_back(0x00);
  CHECK(!decode_pen_input_payload(pen_33b));
  bad_wire = pen_enc.value();
  bad_wire[0] = static_cast<std::uint8_t>(InputKind::TouchMove);
  CHECK(!decode_pen_input_payload(bad_wire));
  bad_wire = pen_enc.value();
  bad_wire[2] = 0x40;  // sets bit 6 (0x0040, outside kPenFlagValidMask)
  CHECK(!decode_pen_input_payload(bad_wire));
  auto over_pen = pen;
  over_pen.x = 1.0F;
  const auto valid_edge = encode_pen_input_payload(over_pen);
  CHECK(valid_edge);
  bad_wire = valid_edge.value();
  // Replace x (bytes 4..7) with IEEE-754 1.25f (0x3FA00000 LE: 00 00 A0 3F).
  bad_wire[4] = 0x00;
  bad_wire[5] = 0x00;
  bad_wire[6] = 0xA0;
  bad_wire[7] = 0x3F;
  CHECK(!decode_pen_input_payload(bad_wire));
  bad_wire = valid_edge.value();
  // Replace y (bytes 8..11) with IEEE-754 1.25f (0x3FA00000 LE).
  bad_wire[8] = 0x00;
  bad_wire[9] = 0x00;
  bad_wire[10] = 0xA0;
  bad_wire[11] = 0x3F;
  CHECK(!decode_pen_input_payload(bad_wire));
}

void test_clipboard_sync_codec_utf8_and_reassembler() {
  using namespace deskmate::protocol;

  CHECK(!is_touch_bar_opcode(ControlOpcode::ClipboardSync));
  CHECK_EQ(static_cast<unsigned>(ControlOpcode::ClipboardSync), 0x18U);
  CHECK_EQ(kInputCapClipboardSync, 0x0080U);

  // FNV-1a 32-bit known values.
  CHECK_EQ(fnv1a_32(""), 0x811C9DC5U);
  CHECK_EQ(fnv1a_32("Hi"), 0x67EB44BAU);

  // Strict RFC 3629 UTF-8 checks.
  CHECK(is_valid_utf8("Hello, 世界! 🚀"));
  CHECK(is_valid_utf8("\xF4\x8F\xBF\xBF"));  // U+10FFFF
  CHECK(!is_valid_utf8("\xED\xA0\x80"));     // U+D800 lone surrogate
  CHECK(!is_valid_utf8("\xED\xBF\xBF"));     // U+DFFF lone surrogate
  CHECK(!is_valid_utf8("\xC0\xAF"));         // overlong 2-byte
  CHECK(!is_valid_utf8("\xC1\xBF"));         // overlong 2-byte
  CHECK(!is_valid_utf8("\xE0\x80\xAF"));     // overlong 3-byte
  CHECK(!is_valid_utf8("\xF0\x80\x80\xAF")); // overlong 4-byte
  CHECK(!is_valid_utf8("\xF4\x90\x80\x80")); // > U+10FFFF
  CHECK(!is_valid_utf8("\xF5\x80\x80\x80")); // > U+10FFFF
  CHECK(!is_valid_utf8("\x80"));             // stray continuation
  CHECK(!is_valid_utf8("\xE4\xBD"));         // truncated 3-byte

  // Empty and oversized (> 65536 B) texts are rejected.
  CHECK(!split_clipboard_text("", 1));
  const std::string too_large(kClipboardMaxUtf8Bytes + 1U, 'a');
  const auto too_large_res = split_clipboard_text(too_large, 1);
  CHECK(!too_large_res);
  CHECK_EQ(static_cast<int>(too_large_res.error().code),
           static_cast<int>(ErrorCode::PayloadTooLarge));
  CHECK(!split_clipboard_text("bad\xED\xA0\x80utf8", 1));

  // Single-chunk round-trip with control envelope.
  {
    const std::string text = "DeskMate 跨端剪贴板测试 🚀";
    const auto chunks = split_clipboard_text(text, 7);
    CHECK(chunks);
    CHECK_EQ(chunks.value().size(), 1U);
    const auto body = encode_clipboard_sync_chunk(chunks.value()[0]);
    CHECK(body);
    CHECK_EQ(body.value().size(), kClipboardHeaderSize + text.size());

    ControlMessage ctrl{};
    ctrl.opcode = ControlOpcode::ClipboardSync;
    ctrl.config_id = 1;
    ctrl.body = body.value();
    const auto wire = encode_control_payload(ctrl);
    CHECK(wire);
    const auto ctrl_dec = decode_control_payload(wire.value());
    CHECK(ctrl_dec);
    CHECK(ctrl_dec.value().opcode == ControlOpcode::ClipboardSync);

    ClipboardReassembler reassembler;
    const auto res = reassembler.feed_encoded(ctrl_dec.value().body);
    CHECK(res.status == ClipboardFeedStatus::Complete);
    CHECK(res.text.has_value());
    CHECK_EQ(res.text->transfer_id, 7U);
    CHECK_EQ(res.text->content_hash32, fnv1a_32(text));
    CHECK_EQ(res.text->text, text);
  }

  // Max-size (65536 B = 18 chunks) with multi-byte UTF-8 crossing chunk edges.
  {
    std::string big;
    const std::string pattern = "中";  // 3 bytes; 3800 % 3 != 0 so boundary splits char!
    while (big.size() + 8U <= kClipboardMaxUtf8Bytes) {
      big += pattern;
    }
    big += "🚀";  // 4 bytes
    while (big.size() < kClipboardMaxUtf8Bytes) {
      big.push_back('x');
    }
    CHECK_EQ(big.size(), kClipboardMaxUtf8Bytes);

    const auto chunks = split_clipboard_text(big, 42);
    CHECK(chunks);
    CHECK_EQ(chunks.value().size(), static_cast<std::size_t>(kClipboardMaxChunks));

    ClipboardReassembler reassembler;
    for (std::size_t i = 0; i < chunks.value().size(); ++i) {
      const auto enc = encode_clipboard_sync_chunk(chunks.value()[i]);
      CHECK(enc);
      const auto res = reassembler.feed_encoded(enc.value());
      if (i + 1U < chunks.value().size()) {
        CHECK(res.status == ClipboardFeedStatus::Incomplete);
      } else {
        CHECK(res.status == ClipboardFeedStatus::Complete);
        CHECK(res.text.has_value());
        CHECK_EQ(res.text->transfer_id, 42U);
        CHECK_EQ(res.text->content_hash32, fnv1a_32(big));
        CHECK_EQ(res.text->text, big);
      }
    }
  }

  // ACK chunk encode/decode & does not disturb in-progress reassembly.
  {
    const auto ack = make_clipboard_ack_chunk(99, 123, 0xCAFEBABEU);
    const auto ack_enc = encode_clipboard_sync_chunk(ack);
    CHECK(ack_enc);
    CHECK_EQ(ack_enc.value().size(), kClipboardHeaderSize);
    const auto ack_dec = decode_clipboard_sync_chunk(ack_enc.value());
    CHECK(ack_dec);
    CHECK(ack_dec.value() == ack);

    ClipboardSyncChunk bad_ack = ack;
    bad_ack.utf8_chunk = "x";
    CHECK(!encode_clipboard_sync_chunk(bad_ack));

    // Start a 2-chunk transfer, interleave an ACK, then finish the transfer.
    const std::string long_text(kClipboardMaxChunkBytes + 100U, 'A');
    const auto chunks = split_clipboard_text(long_text, 100);
    CHECK(chunks);
    CHECK_EQ(chunks.value().size(), 2U);

    ClipboardReassembler reassembler;
    CHECK(reassembler.feed(chunks.value()[0]).status ==
          ClipboardFeedStatus::Incomplete);
    const auto ack_res = reassembler.feed_encoded(ack_enc.value());
    CHECK(ack_res.status == ClipboardFeedStatus::Ack);
    CHECK_EQ(ack_res.transfer_id, 99U);
    const auto done = reassembler.feed(chunks.value()[1]);
    CHECK(done.status == ClipboardFeedStatus::Complete);
    CHECK_EQ(done.text->text, long_text);
  }

  // Header & reassembly rejection cases.
  {
    const auto base_chunks = split_clipboard_text("abc", 10);
    CHECK(base_chunks);
    const auto base_wire = encode_clipboard_sync_chunk(base_chunks.value()[0]);
    CHECK(base_wire);

    // Non-zero reserved flag bit.
    auto bad = base_wire.value();
    bad[1] = 0x02;
    CHECK(!decode_clipboard_sync_chunk(bad));

    // Invalid encoding_version.
    bad = base_wire.value();
    bad[0] = 2;
    CHECK(!decode_clipboard_sync_chunk(bad));

    // chunk_total == 0 and chunk_total > 18.
    bad = base_wire.value();
    bad[3] = 0;
    CHECK(!decode_clipboard_sync_chunk(bad));
    bad = base_wire.value();
    bad[3] = 19;
    CHECK(!decode_clipboard_sync_chunk(bad));

    // chunk_index >= chunk_total.
    bad = base_wire.value();
    bad[2] = 1;
    CHECK(!decode_clipboard_sync_chunk(bad));

    // total_utf8_bytes == 0 and > 65536.
    bad = base_wire.value();
    bad[8] = bad[9] = bad[10] = bad[11] = 0;
    CHECK(!decode_clipboard_sync_chunk(bad));
    bad = base_wire.value();
    bad[8] = 0x01;
    bad[9] = 0x00;
    bad[10] = 0x01;
    bad[11] = 0x00;  // 65537 LE
    CHECK(!decode_clipboard_sync_chunk(bad));

    // Oversized chunk (> 3800 B).
    std::vector<std::uint8_t> oversized_body(
        kClipboardHeaderSize + kClipboardMaxChunkBytes + 1U, 'x');
    oversized_body[0] = kClipboardSyncEncodingVersion;
    oversized_body[1] = 0;
    oversized_body[2] = 0;
    oversized_body[3] = 1;
    oversized_body[8] = 0x00;
    oversized_body[9] = 0x10;  // 4096
    CHECK(!decode_clipboard_sync_chunk(oversized_body));

    // Length mismatch in single chunk.
    ClipboardSyncChunk len_mismatch = base_chunks.value()[0];
    len_mismatch.total_utf8_bytes = 5;
    ClipboardReassembler r;
    CHECK(r.feed(len_mismatch).status == ClipboardFeedStatus::Rejected);

    // Bad hash after reassembly.
    ClipboardSyncChunk bad_hash = base_chunks.value()[0];
    bad_hash.content_hash32 ^= 1U;
    CHECK(r.feed(bad_hash).status == ClipboardFeedStatus::Rejected);

    // Invalid UTF-8 after reassembly.
    ClipboardSyncChunk bad_utf8;
    bad_utf8.encoding_version = kClipboardSyncEncodingVersion;
    bad_utf8.chunk_index = 0;
    bad_utf8.chunk_total = 1;
    bad_utf8.transfer_id = 55;
    bad_utf8.utf8_chunk = "\xED\xA0\x80";
    bad_utf8.total_utf8_bytes = 3;
    bad_utf8.content_hash32 = fnv1a_32(bad_utf8.utf8_chunk);
    CHECK(r.feed(bad_utf8).status == ClipboardFeedStatus::Rejected);

    // Wrong transfer_id and out-of-order chunks.
    const std::string two_chunk_text(kClipboardMaxChunkBytes + 50U, 'Z');
    const auto two_chunks = split_clipboard_text(two_chunk_text, 200);
    CHECK(two_chunks);
    CHECK_EQ(two_chunks.value().size(), 2U);

    // Out-of-order: chunk 1 first.
    CHECK(r.feed(two_chunks.value()[1]).status == ClipboardFeedStatus::Rejected);

    // Wrong transfer_id on chunk 1.
    CHECK(r.feed(two_chunks.value()[0]).status ==
          ClipboardFeedStatus::Incomplete);
    ClipboardSyncChunk wrong_tid = two_chunks.value()[1];
    wrong_tid.transfer_id = 201;
    CHECK(r.feed(wrong_tid).status == ClipboardFeedStatus::Rejected);
    // Original transfer can still finish once wrong chunk is rejected.
    const auto finished = r.feed(two_chunks.value()[1]);
    CHECK(finished.status == ClipboardFeedStatus::Complete);
    CHECK_EQ(finished.text->text, two_chunk_text);

    // Duplicate chunk 0 inside same transfer is rejected as out-of-order.
    CHECK(r.feed(two_chunks.value()[0]).status ==
          ClipboardFeedStatus::Incomplete);
    CHECK(r.feed(two_chunks.value()[0]).status == ClipboardFeedStatus::Rejected);
  }
}

void test_canvas_native_touch_color_profile_mic_control_and_uplink_audio() {
  using namespace deskmate::protocol;

  // 1. Canvas native touch capability & flag bitmask separation.
  CHECK_EQ(kInputCapCanvasNativeTouch, 0x0100U);
  CHECK_EQ(kInputFlagCanvasTouch, 0x0020U);
  CHECK_EQ(static_cast<unsigned>(kInputFlagCanvasTouch &
                                 kInputFlagContactCountMask),
           0U);
  CHECK_EQ(static_cast<unsigned>(
               kInputFlagCanvasTouch &
               (kInputFlagPrimaryButton | kInputFlagMultiTouchFrame |
                kInputFlagFrameCommit | kInputFlagTrackpadSurface |
                kInputFlagTrackpadButtonEvent)),
           0U);

  InputEvent canvas_ev{};
  canvas_ev.kind = InputKind::TouchMove;
  canvas_ev.pointer_id = 3;
  canvas_ev.flags = static_cast<std::uint16_t>(
      kInputFlagCanvasTouch | kInputFlagMultiTouchFrame | kInputFlagFrameCommit |
      (2U << kInputFlagContactCountShift));
  canvas_ev.x = 0.42F;
  canvas_ev.y = 0.58F;
  const auto canvas_enc = encode_input_payload(canvas_ev);
  CHECK(canvas_enc);
  const auto canvas_dec = decode_input_payload(canvas_enc.value());
  CHECK(canvas_dec);
  CHECK((canvas_dec.value().flags & kInputFlagCanvasTouch) != 0U);
  CHECK_EQ((canvas_dec.value().flags & kInputFlagContactCountMask) >>
               kInputFlagContactCountShift,
           2);

  // 2. 0x1A SetColorProfile codec, validation, and v1.21.0 forward compatibility.
  CHECK_EQ(kInputCapColorProfile, 0x0200U);
  CHECK_EQ(static_cast<unsigned>(ControlOpcode::SetColorProfile), 0x1AU);
  CHECK(!is_touch_bar_opcode(ControlOpcode::SetColorProfile));
  CHECK_EQ(color_profile_mode_name(ColorProfileMode::Auto),
           std::string_view("auto"));
  CHECK_EQ(color_profile_mode_name(ColorProfileMode::StandardSrgb),
           std::string_view("standard_srgb"));
  CHECK_EQ(color_profile_mode_name(ColorProfileMode::DisplayP3),
           std::string_view("display_p3"));

  for (const ColorProfileMode mode :
       {ColorProfileMode::Auto, ColorProfileMode::StandardSrgb,
        ColorProfileMode::DisplayP3}) {
    const ColorProfileMessage msg{
        static_cast<std::uint8_t>(kColorProfileFlagAck |
                                  kColorProfileFlagFallback8Bit),
        mode, DynamicRangeMode::Sdr8Bit};
    const auto enc = encode_color_profile(msg);
    CHECK(enc);
    CHECK_EQ(enc.value().size(), 4U);
    CHECK_EQ(enc.value()[0], kColorProfileEncodingVersion);
    CHECK_EQ(enc.value()[3], 0U);
    const auto dec = decode_color_profile(enc.value());
    CHECK(dec);
    CHECK(dec.value() == msg);

    ControlMessage ctrl{};
    ctrl.opcode = ControlOpcode::SetColorProfile;
    ctrl.config_id = 1;
    ctrl.body = enc.value();
    const auto wire = encode_control_payload(ctrl);
    CHECK(wire);
    const auto ctrl_back = decode_control_payload(wire.value());
    CHECK(ctrl_back);
    CHECK(ctrl_back.value().opcode == ControlOpcode::SetColorProfile);
  }

  // Forward-compat: byte 3 (`reserved`, reused as `dynamic_range_mode` in v1.21.0)
  // and unknown flag bits MUST NOT be rejected and MUST be preserved verbatim.
  {
    const std::array<std::uint8_t, 4> future_v121_body{
        kColorProfileEncodingVersion,
        static_cast<std::uint8_t>(kColorProfileFlagAck |
                                  kColorProfileFlagFallback8Bit | 0x80U),
        static_cast<std::uint8_t>(ColorProfileMode::DisplayP3),
        0x07U};
    const auto decoded = decode_color_profile(future_v121_body);
    CHECK(decoded);
    CHECK_EQ(decoded.value().flags,
             static_cast<std::uint8_t>(kColorProfileFlagAck |
                                       kColorProfileFlagFallback8Bit | 0x80U));
    CHECK(decoded.value().color_mode == ColorProfileMode::DisplayP3);
    CHECK_EQ(static_cast<std::uint8_t>(decoded.value().dynamic_range_mode),
             0x07U);
    const auto reencoded = encode_color_profile(decoded.value());
    CHECK(reencoded);
    CHECK_EQ(reencoded.value(),
             std::vector<std::uint8_t>(future_v121_body.begin(),
                                       future_v121_body.end()));
  }

  // Invalid color_mode / version / length rejections.
  {
    ColorProfileMessage bad_mode{};
    bad_mode.color_mode = static_cast<ColorProfileMode>(3);
    CHECK(!encode_color_profile(bad_mode));

    CHECK(!decode_color_profile(std::array<std::uint8_t, 3>{1, 0, 0}));
    CHECK(!decode_color_profile(std::array<std::uint8_t, 5>{1, 0, 0, 0, 0}));
    CHECK(!decode_color_profile(std::array<std::uint8_t, 4>{2, 0, 0, 0}));
    CHECK(!decode_color_profile(std::array<std::uint8_t, 4>{1, 0, 3, 0}));
  }

  // 3. 0x19 MicControl codec and validation.
  CHECK_EQ(kInputCapMicUplink, 0x0400U);
  CHECK_EQ(static_cast<unsigned>(ControlOpcode::MicControl), 0x19U);
  CHECK(!is_touch_bar_opcode(ControlOpcode::MicControl));
  CHECK_EQ(mic_control_command_name(MicControlCommand::Start),
           std::string_view("start"));
  CHECK_EQ(mic_control_command_name(MicControlCommand::Stop),
           std::string_view("stop"));
  CHECK_EQ(mic_control_command_name(MicControlCommand::Mute),
           std::string_view("mute"));
  CHECK_EQ(mic_control_command_name(MicControlCommand::Unmute),
           std::string_view("unmute"));
  CHECK_EQ(mic_control_command_name(MicControlCommand::StatusReport),
           std::string_view("status_report"));

  for (const MicControlCommand cmd :
       {MicControlCommand::Start, MicControlCommand::Stop,
        MicControlCommand::Mute, MicControlCommand::Unmute,
        MicControlCommand::StatusReport}) {
    const MicControlMessage msg{
        cmd,
        static_cast<std::uint8_t>(kMicControlFlagAck |
                                  kMicControlFlagAecNsEnabled),
        1, 48000};
    const auto enc = encode_mic_control(msg);
    CHECK(enc);
    CHECK_EQ(enc.value().size(), 8U);
    const auto dec = decode_mic_control(enc.value());
    CHECK(dec);
    CHECK(dec.value() == msg);

    ControlMessage ctrl{};
    ctrl.opcode = ControlOpcode::MicControl;
    ctrl.config_id = 1;
    ctrl.body = enc.value();
    const auto wire = encode_control_payload(ctrl);
    CHECK(wire);
    const auto ctrl_back = decode_control_payload(wire.value());
    CHECK(ctrl_back);
    CHECK(ctrl_back.value().opcode == ControlOpcode::MicControl);
  }
  CHECK(encode_mic_control(
      MicControlMessage{MicControlCommand::StatusReport,
                        static_cast<std::uint8_t>(
                            kMicControlFlagPermissionDenied |
                            kMicControlFlagDriverUnavailable),
                        2, 192000}));

  // Reject invalid command / channels / sample_rate / version / length.
  CHECK(!encode_mic_control(
      MicControlMessage{static_cast<MicControlCommand>(0), 0, 1, 48000}));
  CHECK(!encode_mic_control(
      MicControlMessage{static_cast<MicControlCommand>(6), 0, 1, 48000}));
  CHECK(!encode_mic_control(
      MicControlMessage{MicControlCommand::Start, 0, 0, 48000}));
  CHECK(!encode_mic_control(
      MicControlMessage{MicControlCommand::Start, 0, 3, 48000}));
  CHECK(!encode_mic_control(
      MicControlMessage{MicControlCommand::Start, 0, 1, 7999}));
  CHECK(!encode_mic_control(
      MicControlMessage{MicControlCommand::Start, 0, 1, 192001}));

  const auto valid_mic = encode_mic_control(MicControlMessage{}).value();
  CHECK(!decode_mic_control(std::span<const std::uint8_t>(valid_mic).first(7)));
  auto mic_9b = valid_mic;
  mic_9b.push_back(0);
  CHECK(!decode_mic_control(mic_9b));
  auto bad_mic = valid_mic;
  bad_mic[0] = 2;
  CHECK(!decode_mic_control(bad_mic));
  bad_mic = valid_mic;
  bad_mic[1] = 0;
  CHECK(!decode_mic_control(bad_mic));
  bad_mic = valid_mic;
  bad_mic[1] = 6;
  CHECK(!decode_mic_control(bad_mic));
  bad_mic = valid_mic;
  bad_mic[3] = 3;
  CHECK(!decode_mic_control(bad_mic));
  bad_mic = valid_mic;
  bad_mic[4] = 0x3F;
  bad_mic[5] = 0x1F;
  bad_mic[6] = 0x00;
  bad_mic[7] = 0x00;  // 7999 Hz LE
  CHECK(!decode_mic_control(bad_mic));

  // 4. kAudioFlagUplinkMic encoding/decoding and unknown flag rejection.
  CHECK_EQ(kAudioFlagUplinkMic, 0x0001U);
  AudioFrame uplink{};
  uplink.codec = AudioCodec::PcmS16Le;
  uplink.channels = 1;
  uplink.flags = kAudioFlagUplinkMic;
  uplink.sample_rate_hz = 48000;
  uplink.data.assign(960, 0x5A);  // 10 ms mono 48 kHz S16LE
  const auto uplink_enc = encode_audio_payload(uplink);
  CHECK(uplink_enc);
  CHECK_EQ(uplink_enc.value().size(), kAudioPayloadHeaderSize + 960U);
  const auto uplink_dec = decode_audio_payload(uplink_enc.value());
  CHECK(uplink_dec);
  CHECK_EQ(uplink_dec.value().flags, kAudioFlagUplinkMic);
  CHECK_EQ(uplink_dec.value().channels, 1U);
  CHECK_EQ(uplink_dec.value().sample_rate_hz, 48000U);
  CHECK_EQ(uplink_dec.value().data, uplink.data);

  AudioFrame bad_audio_flags = uplink;
  bad_audio_flags.flags = 0x0002;
  CHECK(!encode_audio_payload(bad_audio_flags));
  auto bad_audio_wire = uplink_enc.value();
  bad_audio_wire[2] = 0x02;
  CHECK(!decode_audio_payload(bad_audio_wire));
}

void test_hdr10_capability_dynamic_range_mode_and_sanitize() {
  using namespace deskmate::protocol;

  CHECK_EQ(kInputCapHdr10, 0x0800U);
  CHECK_EQ(kColorProfileFlagFallback8Bit, 0x02U);

  CHECK_EQ(dynamic_range_mode_name(DynamicRangeMode::Sdr8Bit),
           std::string_view("sdr_8bit"));
  CHECK_EQ(dynamic_range_mode_name(DynamicRangeMode::Sdr10Bit),
           std::string_view("sdr_10bit"));
  CHECK_EQ(dynamic_range_mode_name(DynamicRangeMode::Hdr10Pq),
           std::string_view("hdr10_pq"));
  CHECK_EQ(dynamic_range_mode_name(static_cast<DynamicRangeMode>(3)),
           std::string_view("unknown"));
  CHECK(is_known_dynamic_range_mode(DynamicRangeMode::Sdr8Bit));
  CHECK(is_known_dynamic_range_mode(DynamicRangeMode::Sdr10Bit));
  CHECK(is_known_dynamic_range_mode(DynamicRangeMode::Hdr10Pq));
  CHECK(!is_known_dynamic_range_mode(static_cast<DynamicRangeMode>(3)));
  CHECK(!is_known_dynamic_range_mode(static_cast<DynamicRangeMode>(0xFF)));

  // Round-trip all ColorProfileMode x DynamicRangeMode combinations & ControlMessage envelopes.
  for (const ColorProfileMode color_mode :
       {ColorProfileMode::Auto, ColorProfileMode::StandardSrgb,
        ColorProfileMode::DisplayP3}) {
    for (const DynamicRangeMode dr_mode :
         {DynamicRangeMode::Sdr8Bit, DynamicRangeMode::Sdr10Bit,
          DynamicRangeMode::Hdr10Pq}) {
      const ColorProfileMessage msg{
          static_cast<std::uint8_t>(kColorProfileFlagAck),
          color_mode,
          dr_mode,
      };
      const auto enc = encode_color_profile(msg);
      CHECK(enc);
      CHECK_EQ(enc.value().size(), 4U);
      CHECK_EQ(enc.value()[0], kColorProfileEncodingVersion);
      CHECK_EQ(enc.value()[1], kColorProfileFlagAck);
      CHECK_EQ(enc.value()[2], static_cast<std::uint8_t>(color_mode));
      CHECK_EQ(enc.value()[3], static_cast<std::uint8_t>(dr_mode));
      const auto dec = decode_color_profile(enc.value());
      CHECK(dec);
      CHECK(dec.value() == msg);

      ControlMessage ctrl{};
      ctrl.opcode = ControlOpcode::SetColorProfile;
      ctrl.config_id = 7;
      ctrl.body = enc.value();
      const auto wire = encode_control_payload(ctrl);
      CHECK(wire);
      const auto ctrl_back = decode_control_payload(wire.value());
      CHECK(ctrl_back);
      CHECK(ctrl_back.value().opcode == ControlOpcode::SetColorProfile);
      const auto body_back = decode_color_profile(ctrl_back.value().body);
      CHECK(body_back);
      CHECK(body_back.value() == msg);
    }
  }

  // sanitize_outgoing_color_profile: downgrade to Sdr8Bit when peer lacks kInputCapHdr10.
  const ColorProfileMessage hdr_req{
      0, ColorProfileMode::DisplayP3, DynamicRangeMode::Hdr10Pq};
  const ColorProfileMessage sanitized_legacy =
      sanitize_outgoing_color_profile(hdr_req, false);
  CHECK(sanitized_legacy.color_mode == ColorProfileMode::DisplayP3);
  CHECK(sanitized_legacy.dynamic_range_mode == DynamicRangeMode::Sdr8Bit);
  CHECK_EQ(sanitized_legacy.flags, 0U);

  const ColorProfileMessage sanitized_hdr =
      sanitize_outgoing_color_profile(hdr_req, true);
  CHECK(sanitized_hdr == hdr_req);

  const ColorProfileMessage sdr10_req{
      kColorProfileFlagAck, ColorProfileMode::Auto, DynamicRangeMode::Sdr10Bit};
  CHECK(sanitize_outgoing_color_profile(sdr10_req, false).dynamic_range_mode ==
        DynamicRangeMode::Sdr8Bit);
  CHECK(sanitize_outgoing_color_profile(sdr10_req, true).dynamic_range_mode ==
        DynamicRangeMode::Sdr10Bit);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1) {
    golden_directory = argv[1];
  }
  const std::vector<TestCase> tests{
      {"header has explicit little-endian layout", test_header_has_explicit_little_endian_layout},
      {"stream handles split and coalesced messages", test_stream_handles_split_and_coalesced_messages},
      {"audio payload round trip and stream delivery",
       test_audio_payload_round_trip_and_stream_delivery},
      {"invalid header is rejected before payload arrives",
       test_invalid_header_is_rejected_before_payload_arrives},
      {"video fragments reassemble out of order", test_video_fragments_reassemble_out_of_order},
      {"video sequence gap is detected", test_video_sequence_gap_is_detected},
      {"retarget video stream drains partial candidate packet",
       test_retarget_video_stream_drains_partial_candidate_packet},
      {"host and device exchange control echo over fragmented byte I/O",
       test_host_and_device_exchange_control_echo_over_fragmented_byte_io},
      {"test video payload is reassembled end to end",
       test_test_video_payload_is_reassembled_end_to_end},
      {"header boundaries are rejected before payload arrives",
       test_header_boundaries_are_rejected_before_payload_arrives},
      {"truncated header waits for more bytes", test_truncated_header_waits_for_more_bytes},
      {"stale session and stream are discarded without disconnect",
       test_stale_session_and_stream_are_discarded_without_disconnect},
      {"control message can interleave between video fragments",
       test_control_message_can_interleave_between_video_fragments},
      {"unknown message type is discarded and stream continues",
       test_unknown_message_type_is_discarded_and_stream_continues},
      {"video fragment anomalies are detected and retired",
       test_video_fragment_anomalies_are_detected_and_retired},
      {"interleaved frame is detected and new frame can complete",
       test_interleaved_frame_is_detected_and_new_frame_can_complete},
      {"recovery IDR prefix is validated and stripped",
       test_recovery_idr_prefix_is_validated_and_stripped},
      {"video fragment encoder enforces protocol limits",
       test_video_fragment_encoder_enforces_protocol_limits},
      {"control payload round trip and validation",
       test_control_payload_round_trip_and_validation},
      {"payload and frame length boundaries", test_payload_and_frame_length_boundaries},
      {"golden vectors", test_golden_vectors},
      {"input multitouch flags round trip", test_input_multitouch_flags_round_trip},
      {"set work mode and release all round trip", test_set_work_mode_and_release_all_round_trip},
      {"touch bar protocol messages round trip and validation",
       test_touch_bar_protocol_messages_round_trip_and_validation},
      {"stream quality protocol round trip and validation",
       test_stream_quality_protocol_round_trip_and_validation},
      {"pen input and tablet target info round trip and validation",
       test_pen_input_and_tablet_target_info_round_trip_and_validation},
      {"clipboard sync codec utf8 and reassembler",
       test_clipboard_sync_codec_utf8_and_reassembler},
      {"canvas native touch color profile mic control and uplink audio",
       test_canvas_native_touch_color_profile_mic_control_and_uplink_audio},
      {"hdr10 capability dynamic range mode and sanitize",
       test_hdr10_capability_dynamic_range_mode_and_sanitize},
  };

  for (const auto& test : tests) {
    const int before = failures;
    test.run();
    std::cout << (failures == before ? "PASS " : "FAIL ") << test.name << '\n';
  }

  if (failures != 0) {
    std::cerr << failures << " test assertion(s) failed\n";
    return 1;
  }
  std::cout << "All tests passed\n";
  return 0;
}
