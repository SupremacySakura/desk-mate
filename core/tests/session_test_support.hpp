#pragma once

#include "test_macros.hpp"
#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/protocol.hpp"
#include "deskmate/session.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deskmate::test_session {
using deskmate::protocol::CapabilitySet;
using deskmate::protocol::ClockEstimate;
using deskmate::protocol::ClockMessage;
using deskmate::protocol::ClockMessageKind;
using deskmate::protocol::ClockSample;
using deskmate::protocol::ClockSyncEstimator;
using deskmate::protocol::ControlMessage;
using deskmate::protocol::ControlOpcode;
using deskmate::protocol::DeviceSession;
using deskmate::protocol::DeviceSessionConfig;
using deskmate::protocol::DisplayResolution;
using deskmate::protocol::BoundaryResult;
using deskmate::protocol::BorrowedAccessoryFd;
using deskmate::protocol::DeviceBoundary;
using deskmate::protocol::Header;
using deskmate::protocol::HostSession;
using deskmate::protocol::HostSessionConfig;
using deskmate::protocol::HostEvent;
using deskmate::protocol::HostInputState;
using deskmate::protocol::HostVideoState;
using deskmate::protocol::InputEvent;
using deskmate::protocol::InputKind;
using deskmate::protocol::SurfaceLease;
using deskmate::protocol::SurfaceOwner;
using deskmate::protocol::SurfaceReferenceOps;
using deskmate::protocol::IoResult;
using deskmate::protocol::IoStatus;
using deskmate::protocol::ManualClock;
using deskmate::protocol::NegotiatedStream;
using deskmate::protocol::PixelFormat;
using deskmate::protocol::ReconfigurationPhase;
using deskmate::protocol::StreamProfile;
using deskmate::protocol::SessionFailure;
using deskmate::protocol::SessionState;
using deskmate::protocol::SessionCommandStatus;
using deskmate::protocol::VideoEncoder;
using deskmate::protocol::VideoSendStatus;

class BytePipe {
 public:
  explicit BytePipe(std::size_t read_chunk_size = 1024, std::size_t write_chunk_size = 1024)
      : read_chunk_size_(read_chunk_size), write_chunk_size_(write_chunk_size) {}

  IoResult read(std::span<std::uint8_t> destination) {
    if (read_offset_ == bytes_.size()) {
      return {IoStatus::WouldBlock, 0};
    }
    const std::size_t available = bytes_.size() - read_offset_;
    const std::size_t amount = std::min({destination.size(), available, read_chunk_size_});
    std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(read_offset_), amount,
                destination.begin());
    read_offset_ += amount;
    return {IoStatus::Ok, amount};
  }

  IoResult write(std::span<const std::uint8_t> source) {
    if (fail_writes) {
      return {IoStatus::Error, 0};
    }
    if (writes_until_block == 0) {
      return {IoStatus::WouldBlock, 0};
    }
    if (writes_until_block != std::numeric_limits<std::size_t>::max()) {
      --writes_until_block;
    }
    const std::size_t amount = std::min(source.size(), write_chunk_size_);
    bytes_.insert(bytes_.end(), source.begin(),
                  source.begin() + static_cast<std::ptrdiff_t>(amount));
    return {IoStatus::Ok, amount};
  }

  [[nodiscard]] const std::vector<std::uint8_t>& bytes() const { return bytes_; }
  void append(std::span<const std::uint8_t> bytes) {
    bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
  }
  void clear() {
    bytes_.clear();
    read_offset_ = 0;
  }
  void set_write_chunk_size(std::size_t size) { write_chunk_size_ = size; }

 private:
  std::vector<std::uint8_t> bytes_;
  std::size_t read_offset_{};
  std::size_t read_chunk_size_;
  std::size_t write_chunk_size_;

 public:
  bool fail_writes{};
  std::size_t writes_until_block{std::numeric_limits<std::size_t>::max()};
};

class DirectedIo final : public deskmate::protocol::ByteIo {
 public:
  DirectedIo(BytePipe& inbound, BytePipe& outbound,
             std::vector<std::string>* events = nullptr,
             std::string label = {})
      : inbound_(inbound),
        outbound_(outbound),
        events_(events),
        label_(std::move(label)) {}

  IoResult read(std::span<std::uint8_t> destination) override {
    return inbound_.read(destination);
  }
  IoResult write(std::span<const std::uint8_t> source) override {
    return outbound_.write(source);
  }
  void cancel() override {
    if (events_ != nullptr) {
      events_->push_back(label_ + ".io.cancel");
    }
  }

 private:
  BytePipe& inbound_;
  BytePipe& outbound_;
  std::vector<std::string>* events_;
  std::string label_;
};

std::vector<ControlMessage> decode_controls(const BytePipe& pipe) {
  std::vector<ControlMessage> controls;
  std::size_t offset = 0;
  while (offset + deskmate::protocol::kWireHeaderSize <= pipe.bytes().size()) {
    const auto header = deskmate::protocol::decode_header(
        std::span<const std::uint8_t>(pipe.bytes()).subspan(offset));
    if (!header) {
      break;
    }
    offset += deskmate::protocol::kWireHeaderSize;
    if (offset + header.value().payload_len > pipe.bytes().size()) {
      break;
    }
    const auto payload = std::span<const std::uint8_t>(pipe.bytes())
                             .subspan(offset, header.value().payload_len);
    offset += header.value().payload_len;
    if (header.value().type != static_cast<std::uint8_t>(
                                   deskmate::protocol::MessageType::Control)) {
      continue;
    }
    const auto decoded = deskmate::protocol::decode_control_payload(payload);
    if (decoded) {
      controls.push_back(decoded.value());
    }
  }
  return controls;
}

std::vector<deskmate::protocol::MessageType> decode_message_types(const BytePipe& pipe) {
  std::vector<deskmate::protocol::MessageType> types;
  std::size_t offset = 0;
  while (offset + deskmate::protocol::kWireHeaderSize <= pipe.bytes().size()) {
    const auto header = deskmate::protocol::decode_header(
        std::span<const std::uint8_t>(pipe.bytes()).subspan(offset));
    if (!header) {
      break;
    }
    offset += deskmate::protocol::kWireHeaderSize;
    if (offset + header.value().payload_len > pipe.bytes().size()) {
      break;
    }
    offset += header.value().payload_len;
    types.push_back(static_cast<deskmate::protocol::MessageType>(header.value().type));
  }
  return types;
}

inline std::size_t count_video_packets_for_stream(const BytePipe& pipe,
                                           std::uint32_t video_stream_id) {
  std::size_t count = 0;
  std::size_t offset = 0;
  while (offset + deskmate::protocol::kWireHeaderSize <= pipe.bytes().size()) {
    const auto header = deskmate::protocol::decode_header(
        std::span<const std::uint8_t>(pipe.bytes()).subspan(offset));
    if (!header) {
      break;
    }
    offset += deskmate::protocol::kWireHeaderSize;
    if (offset + header.value().payload_len > pipe.bytes().size()) {
      break;
    }
    offset += header.value().payload_len;
    if (header.value().type ==
            static_cast<std::uint8_t>(
                deskmate::protocol::MessageType::Video) &&
        header.value().video_stream_id == video_stream_id) {
      ++count;
    }
  }
  return count;
}

inline CapabilitySet host_capabilities() {
  return CapabilitySet{
      {VideoEncoder::Hevc, VideoEncoder::H264},
      {PixelFormat::P010, PixelFormat::Nv12},
      {{2560, 1600, 60}, {1920, 1200, 60}},
  };
}

inline CapabilitySet device_capabilities() {
  return CapabilitySet{
      {VideoEncoder::H264},
      {PixelFormat::Nv12},
      {{1920, 1200, 60}},
  };
}

struct SessionPair {
  SessionPair(HostSessionConfig host_config, DeviceSessionConfig device_config,
              deskmate::protocol::DeviceBoundary* boundary = nullptr,
              deskmate::protocol::HostBoundary* host_boundary = nullptr,
              SurfaceOwner* surface = nullptr,
              std::vector<std::string>* events = nullptr)
      : host_io(device_to_host, host_to_device, events, "host"),
        device_io(host_to_device, device_to_host, events, "device"),
        host(host_io, clock, host_config, host_boundary),
        device(device_io, clock, device_config, boundary, surface) {}

  void start() {
    host.start();
    device.start();
  }

  void pump() {
    device.pump();
    host.pump();
  }

  ManualClock clock;
  BytePipe host_to_device;
  BytePipe device_to_host;
  DirectedIo host_io;
  DirectedIo device_io;
  HostSession host;
  DeviceSession device;
};

inline HostSessionConfig default_host_config() {
  HostSessionConfig config;
  config.capabilities = host_capabilities();
  config.video_stream_id = 0x77777777;
  return config;
}

inline DeviceSessionConfig default_device_config() {
  DeviceSessionConfig config;
  config.session_nonce = 0x88888888;
  config.capabilities = device_capabilities();
  return config;
}

inline void drive_to_host_awaiting_ready(SessionPair& pair) {
  pair.start();
  pair.device.pump();
  pair.host.pump();
}

inline void drive_to_host_awaiting_committed(SessionPair& pair) {
  drive_to_host_awaiting_ready(pair);
  pair.device.pump();
  pair.host.pump();
}

inline void drive_to_device_awaiting_commit(SessionPair& pair) {
  drive_to_host_awaiting_ready(pair);
  pair.device.pump();
}

inline void drive_to_committed(SessionPair& pair) {
  drive_to_host_awaiting_committed(pair);
  pair.device.pump();
  pair.host.pump();
}

class RecordingBoundary final : public DeviceBoundary {
 public:
  BoundaryResult prepare_stream(const StreamProfile& profile,
                                std::uint32_t config_id) override {
    ++prepare_calls;
    prepared_profile = profile;
    prepared_config_id = config_id;
    return prepare_result;
  }

  BoundaryResult commit_stream(const StreamProfile& profile,
                               std::uint32_t config_id,
                               std::uint32_t video_stream_id) override {
    ++commit_calls;
    committed_profile = profile;
    committed_config_id = config_id;
    committed_stream_id = video_stream_id;
    if (commit_result == BoundaryResult::Ok) {
      stream_active = true;
    }
    return commit_result;
  }

  void discard_prepared_stream(std::uint32_t config_id) override {
    ++discard_calls;
    discarded_config_id = config_id;
    record("discard");
  }

  void rollback_stream(std::uint32_t config_id,
                       std::uint32_t video_stream_id) override {
    ++rollback_calls;
    rolled_back_config_id = config_id;
    rolled_back_stream_id = video_stream_id;
    record("rollback");
  }

  void release_stream(std::uint32_t config_id,
                      std::uint32_t video_stream_id) override {
    ++release_calls;
    released_config_id = config_id;
    released_stream_id = video_stream_id;
    record("release");
  }

  void drain_callbacks() override {
    ++drain_calls;
    record("drain");
  }

  void record(std::string event) {
    if (events != nullptr) {
      events->push_back("device." + std::move(event));
    }
  }

  BoundaryResult prepare_result{BoundaryResult::Ok};
  BoundaryResult commit_result{BoundaryResult::Ok};
  int prepare_calls{};
  int commit_calls{};
  int discard_calls{};
  int rollback_calls{};
  int release_calls{};
  int drain_calls{};
  bool stream_active{};
  std::optional<StreamProfile> prepared_profile;
  std::optional<std::uint32_t> prepared_config_id;
  std::optional<StreamProfile> committed_profile;
  std::optional<std::uint32_t> committed_config_id;
  std::optional<std::uint32_t> committed_stream_id;
  std::optional<std::uint32_t> discarded_config_id;
  std::optional<std::uint32_t> rolled_back_config_id;
  std::optional<std::uint32_t> rolled_back_stream_id;
  std::optional<std::uint32_t> released_config_id;
  std::optional<std::uint32_t> released_stream_id;
  std::vector<std::string>* events{};
};

class RecordingHostBoundary final : public deskmate::protocol::HostBoundary {
 public:
  void set_capture_encoding_intent(bool enabled) override {
    capture_encoding_intent = enabled;
    record(enabled ? "capture_on" : "capture_off");
  }

  void set_input_injection_intent(bool enabled) override {
    input_injection_intent = enabled;
    record(enabled ? "input_on" : "input_off");
  }

  void destroy_extended_display() override {
    ++display_destroy_calls;
    record("destroy");
  }

  void drain_callbacks() override {
    ++drain_calls;
    record("drain");
  }

  void record(std::string event) {
    if (events != nullptr) {
      events->push_back("host." + std::move(event));
    }
  }

  bool capture_encoding_intent{};
  bool input_injection_intent{};
  int display_destroy_calls{};
  int drain_calls{};
  std::vector<std::string>* events{};
};

inline void append_packet(BytePipe& pipe, std::uint32_t session_nonce,
                   std::uint32_t video_stream_id, std::uint32_t seq,
                   deskmate::protocol::MessageType type,
                   std::vector<std::uint8_t> payload, std::uint16_t flags = 0,
                   std::uint8_t fragment_index = 0,
                   std::uint8_t fragment_total = 1) {
  deskmate::protocol::Packet packet;
  packet.header.type = static_cast<std::uint8_t>(type);
  packet.header.flags = flags;
  packet.header.fragment_index = fragment_index;
  packet.header.fragment_total = fragment_total;
  packet.header.session_nonce = session_nonce;
  packet.header.video_stream_id = video_stream_id;
  packet.header.seq = seq;
  packet.header.payload_len = static_cast<std::uint32_t>(payload.size());
  packet.payload = std::move(payload);
  const auto encoded = deskmate::protocol::encode_packet(packet);
  if (encoded) {
    pipe.append(encoded.value());
  }
}

inline void append_control(BytePipe& pipe, std::uint32_t session_nonce,
                    std::uint32_t video_stream_id, std::uint32_t seq,
                    const ControlMessage& message) {
  const auto payload = deskmate::protocol::encode_control_payload(message);
  if (payload) {
    append_packet(pipe, session_nonce, video_stream_id, seq,
                  deskmate::protocol::MessageType::Control, payload.value());
  }
}

std::vector<std::uint8_t> commit_ack_body(std::uint32_t video_stream_id,
                                          bool final_ack) {
  std::vector<std::uint8_t> body{
      static_cast<std::uint8_t>(video_stream_id & 0xFFU),
      static_cast<std::uint8_t>((video_stream_id >> 8U) & 0xFFU),
      static_cast<std::uint8_t>((video_stream_id >> 16U) & 0xFFU),
      static_cast<std::uint8_t>((video_stream_id >> 24U) & 0xFFU)};
  if (final_ack) {
    body.push_back(2);
  }
  return body;
}

inline void append_commit_ack(BytePipe& pipe, std::uint32_t session_nonce,
                       std::uint32_t config_id, std::uint32_t video_stream_id,
                       std::uint32_t seq, bool final_ack) {
  ControlMessage ack;
  ack.opcode = ControlOpcode::StreamCommitted;
  ack.config_id = config_id;
  ack.body = commit_ack_body(video_stream_id, final_ack);
  append_control(pipe, session_nonce, video_stream_id, seq, ack);
}

inline void append_video(BytePipe& pipe, std::uint32_t session_nonce,
                  std::uint32_t video_stream_id, std::uint32_t seq,
                  std::vector<std::uint8_t> payload, std::uint16_t flags) {
  deskmate::protocol::VideoFrameToSend frame;
  frame.session_nonce = session_nonce;
  frame.video_stream_id = video_stream_id;
  frame.seq = seq;
  frame.timestamp_us = seq * 100;
  frame.flags = flags;
  frame.payload = std::move(payload);
  const auto fragments = deskmate::protocol::encode_video_fragments(frame, 32);
  if (!fragments) {
    return;
  }
  for (const auto& fragment : fragments.value()) {
    pipe.append(fragment);
  }
}

inline void append_recovery_video(BytePipe& pipe, std::uint32_t session_nonce,
                           std::uint32_t video_stream_id, std::uint32_t seq,
                           std::vector<std::uint8_t> payload,
                           std::uint32_t recovery_id) {
  deskmate::protocol::VideoFrameToSend frame;
  frame.session_nonce = session_nonce;
  frame.video_stream_id = video_stream_id;
  frame.seq = seq;
  frame.timestamp_us = seq * 100;
  frame.flags =
      deskmate::protocol::kFlagKeyFrame | deskmate::protocol::kFlagRecoveryIdr;
  frame.recovery_id = recovery_id;
  frame.payload = std::move(payload);
  const auto fragments = deskmate::protocol::encode_video_fragments(frame, 32);
  if (!fragments) {
    return;
  }
  for (const auto& fragment : fragments.value()) {
    pipe.append(fragment);
  }
}

inline void drive_to_streaming_with_first_idr(SessionPair& pair) {
  drive_to_committed(pair);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x01}, 1, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.device.take_video_frames().size(), 1U);
}

inline void drive_to_reconfiguration_pending_idr(SessionPair& pair,
                                          const StreamProfile& profile,
                                          std::uint32_t config_id,
                                          std::uint32_t video_stream_id) {
  CHECK_EQ(pair.host.reconfigure(profile, config_id, video_stream_id),
           SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
}

class RecordingSurfaceOps final : public SurfaceReferenceOps {
 public:
  void add_reference() override { ++add_calls; }
  void remove_reference() override { ++remove_calls; }
  int add_calls{};
  int remove_calls{};
};

}  // namespace deskmate::test_session
