#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/message_stream.hpp"
#include "deskmate/scheduler.hpp"
#include "deskmate/session.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <span>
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

class CaptureIo final : public deskmate::protocol::ByteIo {
 public:
  explicit CaptureIo(std::size_t write_chunk_size = 1024)
      : write_chunk_size_(write_chunk_size) {}

  deskmate::protocol::IoResult read(
      std::span<std::uint8_t>) override {
    return {deskmate::protocol::IoStatus::WouldBlock, 0};
  }

  deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override {
    if (remaining_writes == 0) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    if (remaining_writes != std::numeric_limits<std::size_t>::max()) {
      --remaining_writes;
    }
    const std::size_t amount = std::min(source.size(), write_chunk_size_);
    bytes.insert(bytes.end(), source.begin(),
                 source.begin() + static_cast<std::ptrdiff_t>(amount));
    return {deskmate::protocol::IoStatus::Ok, amount};
  }

  std::vector<std::uint8_t> bytes;
  std::size_t remaining_writes{std::numeric_limits<std::size_t>::max()};

 private:
  std::size_t write_chunk_size_;
};

class DeferredIo final : public deskmate::protocol::ByteIo {
 public:
  deskmate::protocol::IoResult read(std::span<std::uint8_t>) override {
    return {deskmate::protocol::IoStatus::WouldBlock, 0};
  }

  deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override {
    return write_with_completion(source, {});
  }

  deskmate::protocol::IoResult write_with_completion(
      std::span<const std::uint8_t> source,
      std::function<void(deskmate::protocol::WriteCompletion)> on_complete)
      override {
    if (blocked) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    const std::size_t amount = std::min(source.size(), write_chunk_size);
    pending.push_back(PendingWrite{amount, std::move(on_complete)});
    return {deskmate::protocol::IoStatus::Ok, amount};
  }

  void complete_next(deskmate::protocol::IoStatus status =
                         deskmate::protocol::IoStatus::Ok,
                     std::optional<std::size_t> completed = std::nullopt) {
    auto write = std::move(pending.front());
    pending.pop_front();
    if (write.on_complete) {
      write.on_complete(deskmate::protocol::WriteCompletion{
          status, write.requested_bytes,
          completed.value_or(status == deskmate::protocol::IoStatus::Ok
                                 ? write.requested_bytes
                                 : 0)});
    }
  }

  struct PendingWrite {
    std::size_t requested_bytes{};
    std::function<void(deskmate::protocol::WriteCompletion)> on_complete;
  };

  std::deque<PendingWrite> pending;
  std::size_t write_chunk_size{std::numeric_limits<std::size_t>::max()};
  bool blocked{false};
};

std::vector<std::vector<std::uint8_t>> encoded_video_frame(
    std::uint32_t seq, std::vector<std::uint8_t> payload,
    std::uint16_t flags = 0,
    std::optional<std::uint32_t> recovery_id = std::nullopt) {
  deskmate::protocol::VideoFrameToSend frame;
  frame.session_nonce = 0x11223344;
  frame.video_stream_id = 0x55667788;
  frame.seq = seq;
  frame.timestamp_us = 1000 + seq;
  frame.flags = flags;
  frame.recovery_id = recovery_id;
  if (recovery_id.has_value()) {
    frame.flags |= deskmate::protocol::kFlagRecoveryIdr;
  }
  frame.payload = std::move(payload);
  auto fragments = deskmate::protocol::encode_video_fragments(frame, 32);
  if (!fragments) {
    std::cerr << "failed to encode test video frame\n";
    std::abort();
  }
  return std::move(fragments.value());
}

std::vector<std::vector<std::uint8_t>> encoded_keyframe(
    std::uint32_t seq, std::vector<std::uint8_t> payload) {
  return encoded_video_frame(seq, std::move(payload),
                             deskmate::protocol::kFlagKeyFrame);
}

void check_encoded_keyframe(const std::vector<std::uint8_t>& bytes,
                            std::vector<std::uint8_t> payload,
                            std::uint32_t recovery_id) {
  deskmate::protocol::MessageStreamDecoder decoder(
      deskmate::protocol::StreamDecoderConfig{0x11223344, 0x55667788});
  const auto events = decoder.feed(bytes);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind),
           static_cast<int>(deskmate::protocol::StreamEventKind::VideoFrame));
  CHECK(events[0].recovery_id.has_value());
  CHECK_EQ(*events[0].recovery_id, recovery_id);
  CHECK_EQ(events[0].payload, payload);
}

void test_priority_message_jumps_between_video_fragments() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock, deskmate::protocol::SendSchedulerConfig{.max_video_urbs = 2});

  CHECK_EQ(scheduler.enqueue_video_frame(
               {{0x10}, {0x11}, {0x12}, {0x13}, {0x14}}),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  scheduler.pump();
  CHECK_EQ(io.bytes, std::vector<std::uint8_t>({0x10, 0x11}));

  scheduler.enqueue_priority({0xE0, 0xE1});
  scheduler.pump();
  CHECK_EQ(io.bytes,
           std::vector<std::uint8_t>({0x10, 0x11, 0xE0, 0xE1, 0x12, 0x13}));
}

void test_pending_bytes_drop_only_unstarted_frames_and_request_idr() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock,
      deskmate::protocol::SendSchedulerConfig{
          .max_video_urbs = 1,
          .max_pending_video_bytes = 20,
      });

  CHECK_EQ(scheduler.enqueue_video_frame(
               deskmate::protocol::ScheduledVideoFrame{
                   .fragments = {{0x10, 0x11, 0x12, 0x13},
                                 {0x20, 0x21, 0x22, 0x23},
                                 {0x30, 0x31, 0x32, 0x33}},
                   .keyframe = true,
                   .recovery_id = std::nullopt,
               }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  scheduler.pump();
  CHECK_EQ(io.bytes,
           std::vector<std::uint8_t>({0x10, 0x11, 0x12, 0x13}));
  CHECK(!scheduler.idr_request().has_value());

  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x40, 0x41, 0x42, 0x43},
                             {0x50, 0x51, 0x52, 0x53}},
               .recovery_id = std::nullopt}),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x60, 0x61, 0x62, 0x63},
                             {0x70, 0x71, 0x72, 0x73}},
               .recovery_id = std::nullopt}),
           deskmate::protocol::SchedulerQueueStatus::IdrRequired);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 1U);

  scheduler.pump();
  scheduler.pump();
  CHECK_EQ(io.bytes,
           std::vector<std::uint8_t>({0x10, 0x11, 0x12, 0x13,
                                      0x20, 0x21, 0x22, 0x23,
                                      0x30, 0x31, 0x32, 0x33}));
  const auto keyframe = encoded_keyframe(99, {0x80, 0x81});
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = keyframe,
               .keyframe = true,
               .recovery_id = std::nullopt,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  CHECK(scheduler.idr_request().has_value());
  const std::size_t bytes_before_keyframe = io.bytes.size();
  scheduler.pump();
  CHECK(!scheduler.idr_request().has_value());
  CHECK_EQ(bytes_before_keyframe, 12U);
  check_encoded_keyframe(
      std::vector<std::uint8_t>(io.bytes.begin() +
                                    static_cast<std::ptrdiff_t>(bytes_before_keyframe),
                                io.bytes.end()),
      {0x80, 0x81}, 1);
}

void test_oldest_unsent_frame_age_drops_unstarted_frames() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock,
      deskmate::protocol::SendSchedulerConfig{
          .max_video_urbs = 1,
          .max_oldest_unsent_frame_age_ns = 10'000'000,
      });

  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x10}, {0x11}},
               .keyframe = true,
               .recovery_id = std::nullopt,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  scheduler.pump();
  CHECK_EQ(io.bytes, std::vector<std::uint8_t>({0x10}));
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x20}, {0x21}},
               .recovery_id = std::nullopt,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);

  clock.advance_ns(10'000'000);
  scheduler.pump();
  CHECK_EQ(io.bytes, std::vector<std::uint8_t>({0x10, 0x11}));
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 1U);

  scheduler.pump();
  CHECK_EQ(io.bytes, std::vector<std::uint8_t>({0x10, 0x11}));
}

void test_recovery_id_is_stable_within_a_cycle_and_increments_after_idr() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock,
      deskmate::protocol::SendSchedulerConfig{
          .max_video_urbs = 1,
          .max_pending_video_bytes = 0,
      });

  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x10}},
               .recovery_id = std::nullopt}),
           deskmate::protocol::SchedulerQueueStatus::IdrRequired);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 1U);

  clock.advance_ns(deskmate::protocol::kDefaultRecoveryRetryNs);
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x20}},
               .recovery_id = std::nullopt}),
           deskmate::protocol::SchedulerQueueStatus::IdrRequired);
  CHECK_EQ(scheduler.idr_request()->recovery_id, 1U);

  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = encoded_keyframe(100, {0x30}),
               .keyframe = true,
               .recovery_id = std::nullopt,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  CHECK(scheduler.idr_request().has_value());
  scheduler.pump();
  CHECK(!scheduler.idr_request().has_value());

  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x40}},
               .recovery_id = std::nullopt}),
           deskmate::protocol::SchedulerQueueStatus::IdrRequired);
  CHECK_EQ(scheduler.idr_request()->recovery_id, 2U);

  scheduler.request_idr_from_peer(7);
  CHECK_EQ(scheduler.idr_request()->recovery_id, 7U);
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = encoded_keyframe(101, {0x50}),
               .keyframe = true,
               .recovery_id = std::nullopt,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  CHECK(scheduler.idr_request().has_value());
  scheduler.pump();
  CHECK(!scheduler.idr_request().has_value());

  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x60}},
               .recovery_id = std::nullopt}),
           deskmate::protocol::SchedulerQueueStatus::IdrRequired);
  CHECK_EQ(scheduler.idr_request()->recovery_id, 8U);
}

void test_priority_flush_finishes_active_fragment_without_starting_video() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io(2);
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock, deskmate::protocol::SendSchedulerConfig{.max_video_urbs = 2});

  io.remaining_writes = 1;
  CHECK_EQ(scheduler.enqueue_video_frame(
               {{0x10, 0x11, 0x12, 0x13}, {0x20}}),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  scheduler.pump();
  CHECK_EQ(io.bytes, std::vector<std::uint8_t>({0x10, 0x11}));

  io.remaining_writes = std::numeric_limits<std::size_t>::max();
  scheduler.enqueue_priority({0xE0});
  scheduler.pump_priority();
  CHECK_EQ(io.bytes,
           std::vector<std::uint8_t>({0x10, 0x11, 0x12, 0x13, 0xE0}));
  scheduler.pump();
  CHECK_EQ(io.bytes,
           std::vector<std::uint8_t>({0x10, 0x11, 0x12, 0x13, 0xE0, 0x20}));
}

void test_stopping_discards_active_and_queued_work_immediately() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io(2);
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock, deskmate::protocol::SendSchedulerConfig{.max_video_urbs = 2});

  io.remaining_writes = 1;
  CHECK_EQ(scheduler.enqueue_video_frame(
               {{0x10, 0x11, 0x12}, {0x20, 0x21}}),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  scheduler.pump();
  CHECK_EQ(io.bytes, std::vector<std::uint8_t>({0x10, 0x11}));

  scheduler.begin_stopping();
  CHECK(scheduler.stopping());
  CHECK(scheduler.idle());
  scheduler.pump();
  CHECK_EQ(io.bytes, std::vector<std::uint8_t>({0x10, 0x11}));

  scheduler.enqueue_priority({0xE0});
  CHECK_EQ(scheduler.enqueue_video_frame({{0x30}}),
           deskmate::protocol::SchedulerQueueStatus::Stopped);
  scheduler.pump();
  CHECK_EQ(io.bytes, std::vector<std::uint8_t>({0x10, 0x11}));
}

void test_scheduled_recovery_keyframe_marks_wire_before_clearing_request() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock, deskmate::protocol::SendSchedulerConfig{.max_video_urbs = 2});

  deskmate::protocol::VideoFrameToSend encoded;
  encoded.session_nonce = 0x11223344;
  encoded.video_stream_id = 0x55667788;
  encoded.seq = 9;
  encoded.timestamp_us = 1234;
  encoded.flags = deskmate::protocol::kFlagKeyFrame;
  encoded.payload = {0xAA, 0xBB, 0xCC};
  const auto fragments =
      deskmate::protocol::encode_video_fragments(encoded, 32);
  CHECK(fragments);

  scheduler.request_idr_from_peer(7);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = fragments.value(),
               .keyframe = true,
               .recovery_id = std::nullopt,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 7U);

  scheduler.pump();
  deskmate::protocol::MessageStreamDecoder decoder(
      deskmate::protocol::StreamDecoderConfig{encoded.session_nonce,
                                              encoded.video_stream_id});
  const auto events = decoder.feed(io.bytes);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind),
           static_cast<int>(deskmate::protocol::StreamEventKind::VideoFrame));
  CHECK(events[0].recovery_id.has_value());
  CHECK_EQ(*events[0].recovery_id, 7U);
  CHECK_EQ(events[0].payload, encoded.payload);
  CHECK((events[0].header.flags & deskmate::protocol::kFlagRecoveryIdr) != 0);
  CHECK(!scheduler.idr_request().has_value());
}

void test_peer_retry_does_not_restart_in_flight_recovery() {
  using namespace deskmate::protocol;
  ManualClock clock;
  CaptureIo io;
  HostSendScheduler scheduler(io, clock, SendSchedulerConfig{.max_video_urbs = 1});
  scheduler.request_idr_from_peer(7);
  CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = encoded_keyframe(1, std::vector<std::uint8_t>(70, 0xAA)),
               .keyframe = true,
               .recovery_id = std::nullopt,
           }), SchedulerQueueStatus::Queued);
  scheduler.pump();
  CHECK(!scheduler.idr_request().has_value());
  scheduler.request_idr_from_peer(7);
  CHECK(!scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = encoded_video_frame(2, {0xBB}),
               .recovery_id = std::nullopt,
           }), SchedulerQueueStatus::Queued);
  scheduler.pump();
  scheduler.pump();
  scheduler.pump();
  MessageStreamDecoder decoder(StreamDecoderConfig{0x11223344, 0x55667788});
  const auto events = decoder.feed(io.bytes);
  CHECK_EQ(events.size(), 2U);
  CHECK_EQ(events[1].header.seq, 2U);
  scheduler.request_idr_from_peer(7);
  CHECK(scheduler.idr_request().has_value());
}

void test_recovery_request_marks_already_queued_keyframe() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock, deskmate::protocol::SendSchedulerConfig{.max_video_urbs = 4});

  std::vector<std::uint8_t> payload(70);
  for (std::size_t index = 0; index < payload.size(); ++index) {
    payload[index] = static_cast<std::uint8_t>(index);
  }
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = encoded_keyframe(77, payload),
               .keyframe = true,
               .recovery_id = std::nullopt,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  CHECK(!scheduler.idr_request().has_value());

  scheduler.request_idr_from_peer(7);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 7U);
  CHECK(io.bytes.empty());

  scheduler.pump();
  deskmate::protocol::MessageStreamDecoder decoder(
      deskmate::protocol::StreamDecoderConfig{0x11223344, 0x55667788});
  const auto events = decoder.feed(io.bytes);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind),
           static_cast<int>(deskmate::protocol::StreamEventKind::VideoFrame));
  CHECK_EQ(events[0].payload, payload);
  CHECK(events[0].recovery_id.has_value());
  CHECK_EQ(*events[0].recovery_id, 7U);
  CHECK((events[0].header.flags & deskmate::protocol::kFlagRecoveryIdr) != 0);
  CHECK(!scheduler.idr_request().has_value());

  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x99}},
               .recovery_id = std::nullopt,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
}

void test_recovery_request_drops_unstarted_p_frames() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock, deskmate::protocol::SendSchedulerConfig{.max_video_urbs = 2});

  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = encoded_video_frame(50, {0x40, 0x41}),
               .recovery_id = std::nullopt,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  scheduler.request_idr_from_peer(7);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 7U);

  const std::vector<std::uint8_t> payload{0x50, 0x51};
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = encoded_keyframe(51, payload),
               .keyframe = true,
               .recovery_id = std::nullopt,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  CHECK(scheduler.idr_request().has_value());

  scheduler.pump();
  deskmate::protocol::MessageStreamDecoder decoder(
      deskmate::protocol::StreamDecoderConfig{0x11223344, 0x55667788});
  const auto events = decoder.feed(io.bytes);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(events[0].payload, payload);
  CHECK(events[0].recovery_id.has_value());
  CHECK_EQ(*events[0].recovery_id, 7U);
  CHECK(!scheduler.idr_request().has_value());
}

void test_unmarkable_scheduled_keyframes_keep_recovery_request() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock, deskmate::protocol::SendSchedulerConfig{.max_video_urbs = 2});

  scheduler.request_idr_from_peer(7);
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = encoded_video_frame(
                   70, {0x70, 0x71},
                   deskmate::protocol::kFlagKeyFrame, 5),
               .keyframe = true,
               .recovery_id = 5,
           }),
           deskmate::protocol::SchedulerQueueStatus::InvalidArgument);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 7U);
  scheduler.pump();
  CHECK(io.bytes.empty());

  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x80}},
           }),
           deskmate::protocol::SchedulerQueueStatus::IdrRequired);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 7U);
}

void test_invalid_queued_keyframe_is_discarded_on_recovery() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock, deskmate::protocol::SendSchedulerConfig{.max_video_urbs = 2});

  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = encoded_video_frame(71, {0x71, 0x72}),
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x73}, {0x74}},
               .keyframe = true,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = encoded_video_frame(72, {0x75, 0x76}),
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);

  scheduler.request_idr_from_peer(7);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 7U);
  scheduler.pump();
  CHECK(io.bytes.empty());
  CHECK(scheduler.idr_request().has_value());

  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x77}},
           }),
           deskmate::protocol::SchedulerQueueStatus::IdrRequired);
}

void test_recovery_request_does_not_drop_started_frame_fragments() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock, deskmate::protocol::SendSchedulerConfig{.max_video_urbs = 1});

  std::vector<std::uint8_t> payload(70);
  for (std::size_t index = 0; index < payload.size(); ++index) {
    payload[index] = static_cast<std::uint8_t>(0x80U + index);
  }
  const auto fragments = encoded_video_frame(73, payload);
  CHECK_EQ(fragments.size(), 3U);
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = fragments,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  scheduler.pump();
  CHECK_EQ(io.bytes, fragments[0]);

  scheduler.request_idr_from_peer(7);
  CHECK(scheduler.idr_request().has_value());
  scheduler.pump();
  scheduler.pump();

  std::vector<std::uint8_t> expected;
  for (const auto& fragment : fragments) {
    expected.insert(expected.end(), fragment.begin(), fragment.end());
  }
  CHECK_EQ(io.bytes, expected);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 7U);
}

void test_video_frame_enqueue_keeps_request_until_pump() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock, deskmate::protocol::SendSchedulerConfig{.max_video_urbs = 2});

  scheduler.request_idr_from_peer(7);
  CHECK(scheduler.idr_request().has_value());

  deskmate::protocol::VideoFrameToSend frame;
  frame.session_nonce = 0x11223344;
  frame.video_stream_id = 0x55667788;
  frame.seq = 80;
  frame.timestamp_us = 5000;
  frame.flags = deskmate::protocol::kFlagKeyFrame;
  frame.payload = {0x90, 0x91};
  CHECK_EQ(scheduler.enqueue_video_frame(std::move(frame), 32),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 7U);
  CHECK(io.bytes.empty());

  scheduler.pump();
  deskmate::protocol::MessageStreamDecoder decoder(
      deskmate::protocol::StreamDecoderConfig{0x11223344, 0x55667788});
  const auto events = decoder.feed(io.bytes);
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(events[0].payload, std::vector<std::uint8_t>({0x90, 0x91}));
  CHECK(events[0].recovery_id.has_value());
  CHECK_EQ(*events[0].recovery_id, 7U);
  CHECK(!scheduler.idr_request().has_value());
}

void test_video_frame_with_other_recovery_id_keeps_request() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock, deskmate::protocol::SendSchedulerConfig{.max_video_urbs = 2});

  scheduler.request_idr_from_peer(7);
  CHECK(scheduler.idr_request().has_value());

  deskmate::protocol::VideoFrameToSend frame;
  frame.session_nonce = 0x11223344;
  frame.video_stream_id = 0x55667788;
  frame.seq = 81;
  frame.timestamp_us = 5001;
  frame.flags =
      deskmate::protocol::kFlagKeyFrame | deskmate::protocol::kFlagRecoveryIdr;
  frame.recovery_id = 5;
  frame.payload = {0x92};
  CHECK_EQ(scheduler.enqueue_video_frame(std::move(frame), 32),
           deskmate::protocol::SchedulerQueueStatus::InvalidArgument);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 7U);

  scheduler.pump();
  CHECK(io.bytes.empty());
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = {{0x93}},
           }),
           deskmate::protocol::SchedulerQueueStatus::IdrRequired);
}

void test_congestion_keeps_new_unstarted_gop_and_drops_old_unstarted_frames() {
  deskmate::protocol::ManualClock clock;
  CaptureIo io;
  deskmate::protocol::HostSendScheduler scheduler(
      io, clock,
      deskmate::protocol::SendSchedulerConfig{
          .max_video_urbs = 1,
          .max_pending_video_bytes = 80,
      });

  const std::vector<std::uint8_t> payload_a{0xA0, 0xA1};
  const std::vector<std::uint8_t> payload_c{0xC0, 0xC1};
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = encoded_keyframe(60, payload_a),
               .keyframe = true,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  scheduler.pump();
  CHECK_EQ(io.bytes.size(), 34U);

  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = encoded_video_frame(61, {0xB0, 0xB1}),
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = encoded_keyframe(62, payload_c),
               .keyframe = true,
           }),
           deskmate::protocol::SchedulerQueueStatus::Queued);
  CHECK_EQ(scheduler.enqueue_video_frame(deskmate::protocol::ScheduledVideoFrame{
               .fragments = encoded_video_frame(63, {0xD0, 0xD1}),
           }),
           deskmate::protocol::SchedulerQueueStatus::IdrRequired);
  CHECK(scheduler.idr_request().has_value());

  scheduler.pump();
  deskmate::protocol::MessageStreamDecoder decoder(
      deskmate::protocol::StreamDecoderConfig{0x11223344, 0x55667788});
  const auto events = decoder.feed(io.bytes);
  CHECK_EQ(events.size(), 3U);
  CHECK_EQ(events[0].payload, payload_a);
  CHECK(!events[0].recovery_id.has_value());
  CHECK_EQ(static_cast<int>(events[1].kind),
           static_cast<int>(deskmate::protocol::StreamEventKind::RejectedMessage));
  CHECK_EQ(static_cast<int>(events[1].error.code),
           static_cast<int>(deskmate::protocol::ErrorCode::SequenceDiscontinuity));
  CHECK_EQ(events[2].payload, payload_c);
  CHECK(events[2].recovery_id.has_value());
  CHECK_EQ(*events[2].recovery_id, 1U);
}

void test_low_priority_never_preempts_and_yields_after_one_packet() {
  using namespace deskmate::protocol;
  ManualClock clock;
  CaptureIo io;
  HostSendScheduler scheduler(
      io, clock,
      SendSchedulerConfig{
          .max_video_urbs = 1,
          .max_pending_video_bytes = 200,
      });

  scheduler.enqueue_low_priority({0xC0});
  scheduler.enqueue_low_priority({0xC1});
  scheduler.enqueue_low_priority({0xC2});
  CHECK(!scheduler.idle());
  CHECK_EQ(scheduler.pending_low_priority_packets(), 3U);

  // Priority, audio, and video all precede low_priority.
  scheduler.enqueue_priority({0xA0});
  scheduler.enqueue_audio_packet({0xB0});
  CHECK_EQ(scheduler.enqueue_video_frame(
               ScheduledVideoFrame{
                   .fragments = {{0xD0}, {0xD1}},
                   .keyframe = true,
               }),
           SchedulerQueueStatus::Queued);

  // Pump 1: priority + audio + 1 video fragment (video still has 0xD1 left).
  scheduler.pump();
  CHECK_EQ(io.bytes, std::vector<std::uint8_t>({0xA0, 0xB0, 0xD0}));
  CHECK_EQ(scheduler.pending_low_priority_packets(), 3U);

  // Pump 2: remaining video fragment 0xD1, and now video is empty so 1
  // low_priority packet (0xC0) is sent and then scheduler yields.
  scheduler.pump();
  CHECK_EQ(io.bytes, std::vector<std::uint8_t>({0xA0, 0xB0, 0xD0, 0xD1, 0xC0}));
  CHECK_EQ(scheduler.pending_low_priority_packets(), 2U);

  // When an IDR recovery request is active, low_priority must NOT be sent.
  scheduler.request_idr_from_peer(9);
  CHECK(scheduler.idr_request().has_value());
  scheduler.pump();
  CHECK_EQ(io.bytes, std::vector<std::uint8_t>({0xA0, 0xB0, 0xD0, 0xD1, 0xC0}));
  CHECK_EQ(scheduler.pending_low_priority_packets(), 2U);

  // Fulfill the IDR request, then each pump sends strictly 1 low_priority.
  CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = encoded_keyframe(10, {0x55}),
               .keyframe = true,
           }),
           SchedulerQueueStatus::Queued);
  const std::size_t before_idr = io.bytes.size();
  scheduler.pump();
  CHECK(!scheduler.idr_request().has_value());
  CHECK(io.bytes.size() > before_idr);
  // Keyframe was only 1 fragment, so 0xC1 also fits as the 1 low_priority pkt.
  CHECK_EQ(io.bytes.back(), 0xC1U);
  CHECK_EQ(scheduler.pending_low_priority_packets(), 1U);

  scheduler.pump();
  CHECK_EQ(io.bytes.back(), 0xC2U);
  CHECK(scheduler.idle());
}

void test_low_priority_queue_is_bounded_and_does_not_inflate_video_bytes() {
  using namespace deskmate::protocol;
  ManualClock clock;
  CaptureIo io(2);
  HostSendScheduler scheduler(
      io, clock,
      SendSchedulerConfig{
          .max_video_urbs = 1,
          .max_pending_video_bytes = 20,
          .max_pending_low_priority_packets = 4,
      });

  for (std::uint8_t i = 1; i <= 6; ++i) {
    scheduler.enqueue_low_priority({i, i, i, i});
  }
  CHECK_EQ(scheduler.pending_low_priority_packets(), 4U);

  // Start writing a low-priority packet that blocks halfway through.
  io.remaining_writes = 1;
  scheduler.pump();
  CHECK_EQ(io.bytes, std::vector<std::uint8_t>({3, 3}));
  // Active low-priority packet must not count against pending_video_bytes().
  CHECK_EQ(scheduler.pending_video_bytes(), 0U);
  CHECK(!scheduler.idle());

  // Beginning to stop discards remaining low-priority packets too.
  scheduler.begin_stopping();
  CHECK(scheduler.idle());
  CHECK_EQ(scheduler.pending_low_priority_packets(), 0U);
}

void test_recovery_completion_preserves_source_and_queue_timestamp() {
  using namespace deskmate::protocol;
  ManualClock clock;
  CaptureIo io;
  HostSendScheduler scheduler(
      io, clock, SendSchedulerConfig{.max_video_urbs = 2});

  clock.advance_ns(1'000);
  scheduler.request_idr_from_peer(7);
  clock.advance_ns(2'000);
  CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = encoded_keyframe(1, {0x11, 0x22}),
               .keyframe = true,
           }),
           SchedulerQueueStatus::Queued);
  // Queueing an IDR is not completion; the first fragment must actually start
  // writing before the wait is settled.
  CHECK(!scheduler.last_recovery_completion().has_value());
  clock.advance_ns(1'000);
  scheduler.pump();
  CHECK(scheduler.last_recovery_completion().has_value());
  CHECK_EQ(scheduler.last_recovery_completion()->recovery_id, 7U);
  CHECK_EQ(static_cast<int>(scheduler.last_recovery_completion()->reason),
           static_cast<int>(IdrRequestReason::PeerRequest));
  CHECK_EQ(scheduler.last_recovery_completion()->requested_at_ns, 1'000U);
  CHECK_EQ(scheduler.last_recovery_completion()->completed_at_ns, 4'000U);

  // A recovery request that marks an already queued keyframe must settle when
  // that frame begins sending, not remain pending forever.
  ManualClock queued_clock;
  CaptureIo queued_io;
  HostSendScheduler queued_scheduler(
      queued_io, queued_clock,
      SendSchedulerConfig{.max_video_urbs = 1});
  CHECK_EQ(queued_scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = encoded_keyframe(2, {0x20, 0x21}),
               .keyframe = true,
           }),
           SchedulerQueueStatus::Queued);
  queued_clock.advance_ns(500);
  queued_scheduler.request_idr_from_peer(9);
  CHECK(!queued_scheduler.last_recovery_completion().has_value());
  queued_clock.advance_ns(500);
  queued_scheduler.pump();
  CHECK(queued_scheduler.last_recovery_completion().has_value());
  CHECK_EQ(queued_scheduler.last_recovery_completion()->recovery_id, 9U);
  CHECK_EQ(queued_scheduler.last_recovery_completion()->requested_at_ns, 500U);
  CHECK_EQ(queued_scheduler.last_recovery_completion()->completed_at_ns,
           1'000U);

  // A congestion request triggered by the oldest-frame age limit must retain
  // its own reason and timestamp rather than being reported as a peer request.
  HostSendScheduler congestion_scheduler(
      io, clock,
      SendSchedulerConfig{
          .max_video_urbs = 1,
          .max_pending_video_bytes = 1024,
          .max_oldest_unsent_frame_age_ns = 50,
          .recovery_retry_ns = 50,
      });
  io.remaining_writes = 0;
  CHECK_EQ(congestion_scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = {{0x30}, {0x31}},
               .keyframe = true,
           }),
           SchedulerQueueStatus::Queued);
  clock.advance_ns(100);
  congestion_scheduler.pump();
  // The first fragment is active and the second remains queued long enough to
  // trigger the oldest-unsent-frame congestion recovery path.
  clock.advance_ns(100);
  congestion_scheduler.pump();
  CHECK(congestion_scheduler.idr_request().has_value());
  CHECK_EQ(congestion_scheduler.idr_request()->recovery_id, 1U);
  CHECK_EQ(static_cast<int>(congestion_scheduler.idr_request()->reason),
           static_cast<int>(IdrRequestReason::Congestion));
  const auto congestion_requested_at =
      congestion_scheduler.idr_request()->requested_at_ns;
  clock.advance_ns(200);
  io.remaining_writes = std::numeric_limits<std::size_t>::max();
  CHECK_EQ(congestion_scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = encoded_keyframe(3, {0x44}),
               .keyframe = true,
           }),
           SchedulerQueueStatus::Queued);
  CHECK(!congestion_scheduler.last_recovery_completion().has_value());
  congestion_scheduler.pump();
  CHECK(congestion_scheduler.last_recovery_completion().has_value());
  CHECK_EQ(congestion_scheduler.last_recovery_completion()->recovery_id, 1U);
  CHECK_EQ(
      static_cast<int>(congestion_scheduler.last_recovery_completion()->reason),
      static_cast<int>(IdrRequestReason::Congestion));
  CHECK_EQ(congestion_scheduler.last_recovery_completion()->requested_at_ns,
           congestion_requested_at);
  CHECK_EQ(congestion_scheduler.last_recovery_completion()->completed_at_ns,
           clock.now_ns());
}

void test_output_stats_distinguish_enqueue_submit_complete_and_failure() {
  using namespace deskmate::protocol;
  ManualClock clock;
  DeferredIo io;
  HostSendScheduler scheduler(io, clock, SendSchedulerConfig{.max_video_urbs = 4});
  std::vector<std::uint8_t> payload(70, 0x5A);
  const auto fragments = encoded_keyframe(10, payload);
  CHECK_EQ(fragments.size(), 3U);

  CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = fragments,
               .keyframe = true,
           }),
           SchedulerQueueStatus::Queued);
  auto stats = scheduler.output_stats();
  CHECK_EQ(stats.video_frames_enqueued, 1U);
  CHECK_EQ(stats.video_frames_submitted, 0U);
  CHECK_EQ(stats.video_frames_completed, 0U);
  CHECK_EQ(stats.video_bytes_enqueued, fragments[0].size() +
                                            fragments[1].size() +
                                            fragments[2].size());

  scheduler.pump();
  CHECK_EQ(io.pending.size(), 3U);
  stats = scheduler.output_stats();
  CHECK_EQ(stats.video_frames_enqueued, 1U);
  CHECK_EQ(stats.video_frames_submitted, 1U);
  CHECK_EQ(stats.video_frames_completed, 0U);
  CHECK_EQ(stats.video_bytes_submitted, stats.video_bytes_enqueued);
  CHECK_EQ(stats.video_bytes_completed, 0U);

  clock.advance_ns(100);
  io.complete_next();
  stats = scheduler.output_stats();
  CHECK_EQ(stats.video_frames_completed, 0U);
  CHECK_EQ(stats.video_bytes_completed, 0U);
  CHECK_EQ(stats.video_bytes_submitted, stats.video_bytes_enqueued);
  clock.advance_ns(100);
  io.complete_next();
  CHECK_EQ(scheduler.output_stats().video_frames_completed, 0U);
  clock.advance_ns(100);
  io.complete_next();
  stats = scheduler.output_stats();
  CHECK_EQ(stats.video_frames_completed, 1U);
  CHECK_EQ(stats.video_frames_failed, 0U);
  CHECK_EQ(stats.video_bytes_completed, stats.video_bytes_enqueued);

  const auto failing_fragments = encoded_keyframe(11, payload);
  CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = failing_fragments,
               .keyframe = true,
           }),
           SchedulerQueueStatus::Queued);
  scheduler.pump();
  CHECK_EQ(io.pending.size(), 3U);
  io.complete_next(IoStatus::Ok, failing_fragments[0].size() - 1U);
  stats = scheduler.output_stats();
  CHECK_EQ(stats.video_frames_enqueued, 2U);
  CHECK_EQ(stats.video_frames_submitted, 2U);
  CHECK_EQ(stats.video_frames_completed, 1U);
  CHECK_EQ(stats.video_frames_failed, 1U);
  CHECK_EQ(stats.video_bytes_completed, stats.video_bytes_enqueued -
                                            failing_fragments[0].size() -
                                            failing_fragments[1].size() -
                                            failing_fragments[2].size());
  CHECK_EQ(stats.video_bytes_partial, failing_fragments[0].size() - 1U);
  CHECK_EQ(scheduler.pending_recovery_count(), 0U);
}

void test_would_block_and_interruption_are_not_complete_sends() {
  using namespace deskmate::protocol;
  ManualClock clock;
  DeferredIo io;
  io.blocked = true;
  HostSendScheduler scheduler(io, clock, SendSchedulerConfig{.max_video_urbs = 1});
  scheduler.request_idr_from_peer(7);
  CHECK_EQ(scheduler.pending_recovery_count(), 1U);
  const auto initial_records = scheduler.recovery_records();
  CHECK_EQ(initial_records.size(), 1U);
  CHECK(!initial_records[0].in_flight);
  CHECK_EQ(initial_records[0].requested_at_ns, 0U);

  CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = encoded_keyframe(20, std::vector<std::uint8_t>(70, 0x33)),
               .keyframe = true,
           }),
           SchedulerQueueStatus::Queued);
  scheduler.pump();
  auto stats = scheduler.output_stats();
  CHECK_EQ(stats.video_frames_enqueued, 1U);
  CHECK_EQ(stats.video_frames_submitted, 0U);
  CHECK_EQ(stats.video_frames_completed, 0U);
  CHECK_EQ(scheduler.pending_recovery_count(), 1U);
  CHECK(!scheduler.last_recovery_completion().has_value());

  clock.advance_ns(50);
  io.blocked = false;
  scheduler.pump();
  stats = scheduler.output_stats();
  CHECK_EQ(stats.video_frames_submitted, 1U);
  CHECK_EQ(stats.video_frames_completed, 0U);
  const auto blocked_records = scheduler.recovery_records();
  CHECK_EQ(blocked_records.size(), 1U);
  CHECK(blocked_records[0].in_flight);
  CHECK_EQ(blocked_records[0].first_write_at_ns, 0U);

  clock.advance_ns(50);
  io.complete_next(IoStatus::Ok, 0);
  stats = scheduler.output_stats();
  CHECK_EQ(stats.video_frames_completed, 0U);
  CHECK_EQ(stats.video_frames_failed, 1U);
  CHECK(!scheduler.last_recovery_completion().has_value());
  CHECK_EQ(scheduler.pending_recovery_count(), 0U);
}

void test_recovery_records_are_bounded_and_keep_inflight_source() {
  using namespace deskmate::protocol;
  ManualClock clock;
  DeferredIo io;
  HostSendScheduler scheduler(io, clock, SendSchedulerConfig{.max_video_urbs = 2});

  for (std::uint32_t id = 1; id <= 32; ++id) {
    clock.advance_ns(10);
    scheduler.request_idr_from_peer(id);
    CHECK_EQ(scheduler.pending_recovery_count(), 1U);
    const auto records = scheduler.recovery_records();
    CHECK_EQ(records.size(), 1U);
    CHECK_EQ(records[0].recovery_id, id);
  }

  clock.advance_ns(10);
  scheduler.request_idr_from_peer(100);
  CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = encoded_keyframe(30, std::vector<std::uint8_t>(70, 0x44)),
               .keyframe = true,
           }),
           SchedulerQueueStatus::Queued);
  scheduler.pump();
  CHECK_EQ(io.pending.size(), 2U);
  const auto in_flight_records = scheduler.recovery_records();
  CHECK_EQ(in_flight_records.size(), 1U);
  CHECK_EQ(in_flight_records[0].recovery_id, 100U);
  CHECK(in_flight_records[0].in_flight);
  const std::uint64_t requested_at = in_flight_records[0].requested_at_ns;

  clock.advance_ns(100);
  io.complete_next();
  const auto after_first = scheduler.recovery_records();
  CHECK_EQ(after_first.size(), 1U);
  CHECK_EQ(after_first[0].first_write_at_ns, clock.now_ns());
  CHECK_EQ(after_first[0].requested_at_ns, requested_at);

  clock.advance_ns(100);
  scheduler.request_idr_from_peer(101);
  const auto both = scheduler.recovery_records();
  CHECK_EQ(both.size(), 2U);
  CHECK_EQ(both[0].recovery_id, 100U);
  CHECK(both[0].in_flight);
  CHECK_EQ(both[1].recovery_id, 101U);
  CHECK(!both[1].in_flight);

  scheduler.begin_stopping();
  CHECK_EQ(scheduler.pending_recovery_count(), 0U);
  CHECK(!scheduler.last_recovery_completion().has_value());
}

void test_recovery_completion_waits_for_all_fragments_actual_write() {
  using namespace deskmate::protocol;
  ManualClock clock;
  DeferredIo io;
  HostSendScheduler scheduler(io, clock, SendSchedulerConfig{.max_video_urbs = 4});

  clock.advance_ns(1'000);
  scheduler.request_idr_from_peer(77);
  CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = encoded_keyframe(40, std::vector<std::uint8_t>(70, 0x55)),
               .keyframe = true,
           }),
           SchedulerQueueStatus::Queued);
  clock.advance_ns(1'000);
  scheduler.pump();
  CHECK_EQ(io.pending.size(), 3U);
  CHECK(!scheduler.last_recovery_completion().has_value());

  clock.advance_ns(1'000);
  io.complete_next();
  const auto records = scheduler.recovery_records();
  CHECK_EQ(records.size(), 1U);
  CHECK_EQ(records[0].first_write_at_ns, 3'000U);
  CHECK(!scheduler.last_recovery_completion().has_value());

  clock.advance_ns(1'000);
  io.complete_next();
  CHECK(!scheduler.last_recovery_completion().has_value());

  clock.advance_ns(1'000);
  io.complete_next();
  CHECK(scheduler.last_recovery_completion().has_value());
  CHECK_EQ(scheduler.last_recovery_completion()->recovery_id, 77U);
  CHECK_EQ(scheduler.last_recovery_completion()->requested_at_ns, 1'000U);
  CHECK_EQ(scheduler.last_recovery_completion()->first_write_at_ns, 3'000U);
  CHECK_EQ(scheduler.last_recovery_completion()->completed_at_ns, 5'000U);
  CHECK_EQ(scheduler.pending_recovery_count(), 0U);
}

void test_recovery_timing_t0_and_late_read_invariants() {
  using namespace deskmate::protocol;
  // Scenario A: request@1000ns, first_write@3000ns, last_frag@5000ns, read@9000ns.
  {
    ManualClock clock;
    DeferredIo io;
    HostSendScheduler scheduler(io, clock,
                                SendSchedulerConfig{.max_video_urbs = 4});
    clock.advance_ns(1'000);
    scheduler.request_idr_from_peer(77);
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(1, std::vector<std::uint8_t>(70, 0x55)),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    clock.advance_ns(1'000);  // t=2000
    scheduler.pump();
    CHECK_EQ(io.pending.size(), 3U);
    auto st = scheduler.recovery_stats();
    CHECK_EQ(st.requests, 1U);
    CHECK_EQ(st.peer_requests, 1U);
    CHECK_EQ(st.first_writes, 0U);
    CHECK_EQ(st.completed, 0U);
    CHECK(!st.has_last_wait);

    clock.advance_ns(1'000);  // t=3000: first fragment completes
    io.complete_next();
    st = scheduler.recovery_stats();
    CHECK_EQ(st.first_writes, 1U);
    CHECK_EQ(st.completed, 0U);
    CHECK(st.has_last_wait);
    CHECK_EQ(st.last_wait_ns, 2'000U);
    CHECK_EQ(st.max_wait_ns, 2'000U);
    CHECK_EQ(static_cast<int>(st.last_wait_source),
             static_cast<int>(IdrRequestReason::PeerRequest));

    clock.advance_ns(1'000);  // t=4000
    io.complete_next();
    CHECK_EQ(scheduler.recovery_stats().completed, 0U);

    clock.advance_ns(1'000);  // t=5000: last fragment completes
    io.complete_next();
    clock.advance_ns(4'000);  // t=9000: read much later
    const auto s1 = scheduler.recovery_stats();
    clock.advance_ns(3'000);  // t=12000: second read must be identical
    const auto s2 = scheduler.recovery_stats();
    CHECK_EQ(s1.requests, 1U);
    CHECK_EQ(s1.first_writes, 1U);
    CHECK_EQ(s1.completed, 1U);
    CHECK_EQ(s1.active_records, 0U);
    CHECK(s1.has_last_wait);
    CHECK_EQ(s1.last_wait_ns, 2'000U);
    CHECK_EQ(s1.max_wait_ns, 2'000U);
    CHECK_EQ(s2.requests, s1.requests);
    CHECK_EQ(s2.first_writes, s1.first_writes);
    CHECK_EQ(s2.completed, s1.completed);
    CHECK_EQ(s2.last_wait_ns, s1.last_wait_ns);
    CHECK_EQ(s2.max_wait_ns, s1.max_wait_ns);
  }

  // Scenario B: request@0ns, first_write@0ns (valid timestamp 0, never overwritten),
  // plus partial write followed by begin_stopping() -> no completion.
  {
    ManualClock clock;
    DeferredIo io;
    HostSendScheduler scheduler(io, clock,
                                SendSchedulerConfig{.max_video_urbs = 4});
    scheduler.request_idr_from_peer(1);
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(2, std::vector<std::uint8_t>(70, 0x22)),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    scheduler.pump();
    CHECK_EQ(io.pending.size(), 3U);
    io.complete_next();  // t=0ns
    auto st = scheduler.recovery_stats();
    CHECK_EQ(st.first_writes, 1U);
    CHECK_EQ(st.completed, 0U);
    CHECK(st.has_last_wait);
    CHECK_EQ(st.last_wait_ns, 0U);

    clock.advance_ns(500);
    io.complete_next();  // second fragment at t=500 must NOT overwrite first_write@0
    const auto recs = scheduler.recovery_records();
    CHECK_EQ(recs.size(), 1U);
    CHECK(recs[0].has_first_write);
    CHECK_EQ(recs[0].first_write_at_ns, 0U);

    // Stop before final fragment -> must NOT count as completed.
    scheduler.begin_stopping();
    st = scheduler.recovery_stats();
    CHECK_EQ(st.first_writes, 1U);
    CHECK_EQ(st.completed, 0U);
    CHECK_EQ(st.active_records, 0U);
    CHECK(!scheduler.last_recovery_completion().has_value());
  }
}

void test_recovery_concurrency_reuse_supersede_and_generation_isolation() {
  using namespace deskmate::protocol;
  // 1. Queued keyframe marked & written in 1 pump (even if outer never sees pending).
  {
    ManualClock clock;
    CaptureIo io;
    HostSendScheduler scheduler(io, clock,
                                SendSchedulerConfig{.max_video_urbs = 4});
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(1, {0x11, 0x22}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    clock.advance_ns(100);
    scheduler.request_idr_from_peer(5);
    clock.advance_ns(250);
    scheduler.pump();
    CHECK(!scheduler.idr_request().has_value());
    const auto st = scheduler.recovery_stats();
    CHECK_EQ(st.requests, 1U);
    CHECK_EQ(st.first_writes, 1U);
    CHECK_EQ(st.completed, 1U);
    CHECK_EQ(st.last_wait_ns, 250U);
  }

  // 2. Two completions before read + same numeric ID reuse.
  {
    ManualClock clock;
    CaptureIo io;
    HostSendScheduler scheduler(io, clock,
                                SendSchedulerConfig{.max_video_urbs = 4});
    clock.advance_ns(100);
    scheduler.request_idr_from_peer(7);
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(10, {0x10}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    clock.advance_ns(300);
    scheduler.pump();

    clock.advance_ns(100);
    scheduler.request_idr_from_peer(7);  // same numeric ID reused
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(11, {0x11}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    clock.advance_ns(500);
    scheduler.pump();

    const auto st = scheduler.recovery_stats();
    CHECK_EQ(st.requests, 2U);
    CHECK_EQ(st.peer_requests, 2U);
    CHECK_EQ(st.first_writes, 2U);
    CHECK_EQ(st.completed, 2U);
    CHECK_EQ(st.last_wait_ns, 500U);
    CHECK_EQ(st.max_wait_ns, 500U);
  }

  // 3. A in flight while B arrives, out-of-order callback completion, paired sources.
  {
    ManualClock clock;
    DeferredIo io;
    HostSendScheduler scheduler(io, clock,
                                SendSchedulerConfig{.max_video_urbs = 4});
    clock.advance_ns(1'000);
    scheduler.request_idr_from_peer(10);
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(20, {0xAA}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    scheduler.pump();
    CHECK_EQ(io.pending.size(), 1U);
    auto cb_a = std::move(io.pending.front());
    io.pending.pop_front();

    clock.advance_ns(1'000);  // t=2000: B arrives as LocalModeRecovery while A is in-flight
    scheduler.request_idr_local_mode_recovery(11);
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(21, {0xBB}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    scheduler.pump();
    CHECK_EQ(io.pending.size(), 1U);
    auto cb_b = std::move(io.pending.front());
    io.pending.pop_front();
    CHECK_EQ(scheduler.recovery_records().size(), 2U);

    // B completes first at t=2500 (wait=500ns, LocalModeRecovery).
    clock.advance_ns(500);
    cb_b.on_complete(WriteCompletion{IoStatus::Ok, cb_b.requested_bytes,
                                     cb_b.requested_bytes});
    auto st = scheduler.recovery_stats();
    CHECK_EQ(st.completed, 1U);
    CHECK_EQ(st.last_wait_ns, 500U);
    CHECK_EQ(static_cast<int>(st.last_wait_source),
             static_cast<int>(IdrRequestReason::LocalModeRecovery));
    CHECK_EQ(static_cast<int>(st.last_completed_source),
             static_cast<int>(IdrRequestReason::LocalModeRecovery));

    // A completes second at t=4000 (wait=3000ns, PeerRequest).
    clock.advance_ns(1'500);
    cb_a.on_complete(WriteCompletion{IoStatus::Ok, cb_a.requested_bytes,
                                     cb_a.requested_bytes});
    st = scheduler.recovery_stats();
    CHECK_EQ(st.requests, 2U);
    CHECK_EQ(st.peer_requests, 1U);
    CHECK_EQ(st.local_mode_requests, 1U);
    CHECK_EQ(st.first_writes, 2U);
    CHECK_EQ(st.completed, 2U);
    CHECK_EQ(st.active_records, 0U);
    CHECK_EQ(st.last_wait_ns, 3'000U);
    CHECK_EQ(st.max_wait_ns, 3'000U);
    CHECK_EQ(static_cast<int>(st.last_wait_source),
             static_cast<int>(IdrRequestReason::PeerRequest));
    CHECK_EQ(static_cast<int>(st.last_completed_source),
             static_cast<int>(IdrRequestReason::PeerRequest));
  }

  // 3b. Multiple frames for the same request must not overwrite first result or double-count.
  {
    ManualClock clock;
    DeferredIo io;
    HostSendScheduler scheduler(io, clock,
                                SendSchedulerConfig{.max_video_urbs = 4});
    clock.advance_ns(1'000);
    scheduler.request_idr_from_peer(42);
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(25, {0x01, 0x02}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(26, {0x03, 0x04}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    scheduler.pump();
    CHECK_EQ(io.pending.size(), 2U);
    clock.advance_ns(200);  // t=1200: first frame completes (wait=200)
    io.complete_next();
    clock.advance_ns(800);  // t=2000: second frame completes
    io.complete_next();
    const auto st = scheduler.recovery_stats();
    CHECK_EQ(st.requests, 1U);
    CHECK_EQ(st.first_writes, 1U);
    CHECK_EQ(st.completed, 1U);
    CHECK_EQ(st.active_records, 0U);
    CHECK_EQ(st.last_wait_ns, 200U);
    CHECK_EQ(st.max_wait_ns, 200U);
  }

  // 4. 1000 consecutive superseding requests -> bounded active records, only last pending.
  {
    ManualClock clock;
    DeferredIo io;
    HostSendScheduler scheduler(io, clock,
                                SendSchedulerConfig{.max_video_urbs = 2});
    for (std::uint32_t id = 1; id <= 1000; ++id) {
      clock.advance_ns(10);
      scheduler.request_idr_from_peer(id);
    }
    const auto st = scheduler.recovery_stats();
    CHECK_EQ(st.requests, 1000U);
    CHECK_EQ(st.active_records, 1U);
    CHECK_EQ(scheduler.pending_recovery_count(), 1U);
    CHECK(scheduler.idr_request().has_value());
    CHECK_EQ(scheduler.idr_request()->recovery_id, 1000U);
  }

  // 5. Late callback after reset_stream() must NOT pollute new generation.
  {
    ManualClock clock;
    DeferredIo io;
    HostSendScheduler scheduler(io, clock,
                                SendSchedulerConfig{.max_video_urbs = 2});
    clock.advance_ns(100);
    scheduler.request_idr_from_peer(50);
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(30, {0xCC}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    scheduler.pump();
    CHECK_EQ(io.pending.size(), 1U);
    auto stale_cb = std::move(io.pending.front());
    io.pending.pop_front();
    const auto old_gen = scheduler.recovery_stats().generation;

    scheduler.clear_started_video_streams();
    const auto new_gen = scheduler.recovery_stats().generation;
    CHECK(new_gen > old_gen);
    CHECK_EQ(scheduler.recovery_stats().requests, 0U);

    // Fire late callback from previous generation.
    clock.advance_ns(5'000);
    stale_cb.on_complete(WriteCompletion{IoStatus::Ok, stale_cb.requested_bytes,
                                         stale_cb.requested_bytes});
    const auto st = scheduler.recovery_stats();
    CHECK_EQ(st.generation, new_gen);
    CHECK_EQ(st.requests, 0U);
    CHECK_EQ(st.first_writes, 0U);
    CHECK_EQ(st.completed, 0U);
    CHECK(!st.has_last_wait);
  }
}

void test_host_session_local_mode_recovery_distinguishes_reason() {
  using namespace deskmate::protocol;
  struct Pipe {
    std::vector<std::uint8_t> bytes;
    std::size_t offset{0};
    IoResult read(std::span<std::uint8_t> dst) {
      if (offset >= bytes.size()) return {IoStatus::WouldBlock, 0};
      const std::size_t n = std::min(dst.size(), bytes.size() - offset);
      std::copy_n(bytes.begin() + static_cast<std::ptrdiff_t>(offset), n,
                  dst.begin());
      offset += n;
      return {IoStatus::Ok, n};
    }
    IoResult write(std::span<const std::uint8_t> src) {
      bytes.insert(bytes.end(), src.begin(), src.end());
      return {IoStatus::Ok, src.size()};
    }
  };
  struct PipeIo final : ByteIo {
    Pipe& rx;
    Pipe& tx;
    PipeIo(Pipe& r, Pipe& t) : rx(r), tx(t) {}
    IoResult read(std::span<std::uint8_t> d) override { return rx.read(d); }
    IoResult write(std::span<const std::uint8_t> s) override {
      return tx.write(s);
    }
  };

  Pipe h2d, d2h;
  PipeIo host_io(d2h, h2d), dev_io(h2d, d2h);
  ManualClock clock;
  HostSessionConfig hcfg;
  hcfg.video_stream_id = 10U;
  hcfg.capabilities.encoders = {VideoEncoder::H264};
  hcfg.capabilities.pixel_formats = {PixelFormat::Nv12};
  hcfg.capabilities.resolutions = {{1920, 1080, 60}};
  hcfg.host_capabilities = HostCapabilities{
      HostOs::MacOS, TrackpadBackend::SimulatedPhysics,
      kInputCapMirrorDisplay};
  DeviceSessionConfig dcfg;
  dcfg.session_nonce = 0xCAFEBABEU;
  dcfg.capabilities = hcfg.capabilities;

  HostSession host(host_io, clock, hcfg, nullptr);
  DeviceSession dev(dev_io, clock, dcfg, nullptr);
  host.set_mirror_available(true);
  host.start();
  dev.start();
  for (int i = 0; i < 16; ++i) {
    dev.pump();
    host.pump();
  }
  CHECK_EQ(static_cast<int>(host.state()), static_cast<int>(SessionState::Streaming));
  CHECK_EQ(host.send_video_frame(std::vector<std::uint8_t>{0x65}, 1U, true),
           VideoSendStatus::Sent);
  host.pump();
  dev.pump();

  clock.advance_ns(1'000);
  CHECK_EQ(static_cast<int>(host.set_work_mode(WorkMode::MirrorDisplay)),
           static_cast<int>(SessionCommandStatus::Ok));
  auto st = host.recovery_stats();
  CHECK_EQ(st.requests, 1U);
  CHECK_EQ(st.local_mode_requests, 1U);
  CHECK_EQ(st.peer_requests, 0U);
  CHECK_EQ(st.congestion_requests, 0U);
  CHECK_EQ(static_cast<int>(st.last_request_source),
           static_cast<int>(IdrRequestReason::LocalModeRecovery));

  clock.advance_ns(2'500);
  CHECK_EQ(host.send_video_frame(std::vector<std::uint8_t>{0x65}, 2U, true),
           VideoSendStatus::Sent);
  host.pump();
  st = host.recovery_stats();
  CHECK_EQ(st.first_writes, 1U);
  CHECK_EQ(st.completed, 1U);
  CHECK_EQ(st.last_wait_ns, 2'500U);
  CHECK_EQ(static_cast<int>(st.last_wait_source),
           static_cast<int>(IdrRequestReason::LocalModeRecovery));
  CHECK_EQ(static_cast<int>(st.last_completed_source),
           static_cast<int>(IdrRequestReason::LocalModeRecovery));
}

void test_recovery_id_compat_and_same_id_dedup_between_local_mode_and_peer() {
  using namespace deskmate::protocol;
  // 1a. LocalModeRecovery(0x80000001) + same-ID PeerRequest while pending ->
  //     single acceptance preserving LocalModeRecovery; after completion, first
  //     congestion advances wire recovery_id and keyframe prefix to 0x80000002.
  {
    ManualClock clock;
    CaptureIo io;
    HostSendScheduler scheduler(
        io, clock,
        SendSchedulerConfig{
            .max_video_urbs = 4,
            .max_pending_video_bytes = 0,
        });
    clock.advance_ns(1'000);
    scheduler.request_idr_local_mode_recovery(0x80000001U);
    clock.advance_ns(500);
    scheduler.request_idr_from_peer(0x80000001U);

    auto st = scheduler.recovery_stats();
    CHECK_EQ(st.requests, 1U);
    CHECK_EQ(st.local_mode_requests, 1U);
    CHECK_EQ(st.peer_requests, 0U);
    CHECK(scheduler.idr_request().has_value());
    CHECK_EQ(scheduler.idr_request()->recovery_id, 0x80000001U);
    CHECK_EQ(static_cast<int>(scheduler.idr_request()->reason),
             static_cast<int>(IdrRequestReason::LocalModeRecovery));

    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(1, {0x11, 0x22}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    clock.advance_ns(500);
    scheduler.pump();
    CHECK(!scheduler.idr_request().has_value());
    st = scheduler.recovery_stats();
    CHECK_EQ(st.first_writes, 1U);
    CHECK_EQ(st.completed, 1U);
    CHECK_EQ(static_cast<int>(st.last_completed_source),
             static_cast<int>(IdrRequestReason::LocalModeRecovery));

    // Trigger first congestion via queue bytes threshold (max_pending_video_bytes = 0).
    io.bytes.clear();
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_video_frame(2, {0x33}),
             }),
             SchedulerQueueStatus::IdrRequired);
    CHECK(scheduler.idr_request().has_value());
    CHECK_EQ(scheduler.idr_request()->recovery_id, 0x80000002U);
    CHECK_EQ(static_cast<int>(scheduler.idr_request()->reason),
             static_cast<int>(IdrRequestReason::Congestion));

    const std::vector<std::uint8_t> cong_payload{0x44, 0x55};
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(3, cong_payload),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    scheduler.pump();
    check_encoded_keyframe(io.bytes, cong_payload, 0x80000002U);
  }

  // 1b. LocalModeRecovery(0x80000001) alone (without any peer call) also
  //     advances last_recovery_id_ so next congestion uses 0x80000002.
  {
    ManualClock clock;
    CaptureIo io;
    HostSendScheduler scheduler(
        io, clock,
        SendSchedulerConfig{
            .max_video_urbs = 4,
            .max_pending_video_bytes = 0,
        });
    scheduler.request_idr_local_mode_recovery(0x80000001U);
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(1, {0xAA}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    scheduler.pump();
    io.bytes.clear();
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_video_frame(2, {0xBB}),
             }),
             SchedulerQueueStatus::IdrRequired);
    CHECK(scheduler.idr_request().has_value());
    CHECK_EQ(scheduler.idr_request()->recovery_id, 0x80000002U);
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(3, {0xCC}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    scheduler.pump();
    check_encoded_keyframe(io.bytes, {0xCC}, 0x80000002U);
  }

  // 1c. Reverse same-ID dedup: PeerRequest(0x80000001) then
  //     LocalModeRecovery(0x80000001) while pending -> still 1 acceptance,
  //     preserves PeerRequest.
  {
    ManualClock clock;
    CaptureIo io;
    HostSendScheduler scheduler(io, clock,
                                SendSchedulerConfig{.max_video_urbs = 4});
    scheduler.request_idr_from_peer(0x80000001U);
    scheduler.request_idr_local_mode_recovery(0x80000001U);
    const auto st = scheduler.recovery_stats();
    CHECK_EQ(st.requests, 1U);
    CHECK_EQ(st.peer_requests, 1U);
    CHECK_EQ(st.local_mode_requests, 0U);
    CHECK(scheduler.idr_request().has_value());
    CHECK_EQ(scheduler.idr_request()->recovery_id, 0x80000001U);
    CHECK_EQ(static_cast<int>(scheduler.idr_request()->reason),
             static_cast<int>(IdrRequestReason::PeerRequest));
  }
}

void test_same_id_rebind_queued_keyframe_and_preserve_started_frame() {
  using namespace deskmate::protocol;
  // 2a. Congestion ID 1 (via queue bytes threshold) -> enqueue valid keyframe
  //     without pump -> PeerRequest(1) supersedes -> pump & complete:
  //     2 accepted instances, 1 first_write, 1 completed, seq & source belong
  //     to PeerRequest, wait from PeerRequest acceptance, ending active == 0.
  {
    ManualClock clock;
    DeferredIo io;
    HostSendScheduler scheduler(
        io, clock,
        SendSchedulerConfig{
            .max_video_urbs = 4,
            .max_pending_video_bytes = 0,
        });
    clock.advance_ns(1'000);  // t=1000: trigger congestion ID 1
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_video_frame(1, {0x10}),
             }),
             SchedulerQueueStatus::IdrRequired);
    CHECK(scheduler.idr_request().has_value());
    CHECK_EQ(scheduler.idr_request()->recovery_id, 1U);
    CHECK_EQ(static_cast<int>(scheduler.idr_request()->reason),
             static_cast<int>(IdrRequestReason::Congestion));

    // Enqueue valid keyframe without pumping.
    clock.advance_ns(1'000);  // t=2000
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(2, {0x20, 0x21}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    CHECK_EQ(scheduler.pending_recovery_count(), 1U);

    // Later accept PeerRequest(1) before pump -> rebind queued unstarted keyframe.
    clock.advance_ns(1'000);  // t=3000
    scheduler.request_idr_from_peer(1U);
    CHECK(scheduler.idr_request().has_value());
    CHECK_EQ(scheduler.idr_request()->recovery_id, 1U);
    CHECK_EQ(static_cast<int>(scheduler.idr_request()->reason),
             static_cast<int>(IdrRequestReason::PeerRequest));
    CHECK_EQ(scheduler.pending_recovery_count(), 1U);

    // Pump pops first fragment & clears pending without losing the new instance.
    clock.advance_ns(500);  // t=3500
    scheduler.pump();
    CHECK(!scheduler.idr_request().has_value());
    CHECK_EQ(io.pending.size(), 1U);
    CHECK_EQ(scheduler.pending_recovery_count(), 1U);
    CHECK_EQ(scheduler.recovery_stats().active_records, 1U);

    // Complete at t=4500 -> wait = 4500 - 3000 = 1500ns, seq=2, PeerRequest.
    clock.advance_ns(1'000);  // t=4500
    io.complete_next();
    const auto st = scheduler.recovery_stats();
    CHECK_EQ(st.requests, 2U);
    CHECK_EQ(st.congestion_requests, 1U);
    CHECK_EQ(st.peer_requests, 1U);
    CHECK_EQ(st.first_writes, 1U);
    CHECK_EQ(st.completed, 1U);
    CHECK(st.has_last_wait);
    CHECK_EQ(st.last_wait_sequence_id, 2U);
    CHECK_EQ(static_cast<int>(st.last_wait_source),
             static_cast<int>(IdrRequestReason::PeerRequest));
    CHECK_EQ(st.last_wait_ns, 1'500U);
    CHECK(st.has_last_completion);
    CHECK_EQ(st.last_completed_sequence_id, 2U);
    CHECK_EQ(static_cast<int>(st.last_completed_source),
             static_cast<int>(IdrRequestReason::PeerRequest));
    CHECK_EQ(st.last_completed_wait_ns, 1'500U);
    CHECK_EQ(st.active_records, 0U);
    CHECK_EQ(scheduler.pending_recovery_count(), 0U);
  }

  // 2b. Counterexample: already-started frame waiting for callback must keep
  //     its original Congestion ownership even when same-ID PeerRequest arrives.
  {
    ManualClock clock;
    DeferredIo io;
    HostSendScheduler scheduler(
        io, clock,
        SendSchedulerConfig{
            .max_video_urbs = 4,
            .max_pending_video_bytes = 0,
        });
    clock.advance_ns(1'000);  // t=1000: congestion ID 1
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_video_frame(1, {0x10}),
             }),
             SchedulerQueueStatus::IdrRequired);
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(2, {0x20, 0x21}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    // Pump starts writing the congestion frame; callback is deferred in DeferredIo.
    clock.advance_ns(500);  // t=1500
    scheduler.pump();
    CHECK_EQ(io.pending.size(), 1U);
    CHECK(!scheduler.idr_request().has_value());

    // Same-ID PeerRequest(1) arrives while old frame is already in-flight waiting
    // for callback -> creates seq=2 without rebinding the started old frame.
    clock.advance_ns(1'000);  // t=2500
    scheduler.request_idr_from_peer(1U);
    CHECK_EQ(scheduler.recovery_stats().requests, 2U);
    CHECK_EQ(scheduler.pending_recovery_count(), 2U);

    // Complete the old frame at t=3000 -> must report seq=1 (Congestion, wait=2000ns).
    clock.advance_ns(500);  // t=3000
    io.complete_next();
    auto st = scheduler.recovery_stats();
    CHECK_EQ(st.first_writes, 1U);
    CHECK_EQ(st.completed, 1U);
    CHECK_EQ(st.last_wait_sequence_id, 1U);
    CHECK_EQ(static_cast<int>(st.last_wait_source),
             static_cast<int>(IdrRequestReason::Congestion));
    CHECK_EQ(st.last_wait_ns, 2'000U);
    CHECK_EQ(st.last_completed_sequence_id, 1U);
    CHECK_EQ(static_cast<int>(st.last_completed_source),
             static_cast<int>(IdrRequestReason::Congestion));
    CHECK_EQ(st.active_records, 1U);  // PeerRequest(1) still pending

    // Enqueue & complete PeerRequest(1) frame at t=3600 -> seq=2, wait=1100ns.
    CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                 .fragments = encoded_keyframe(3, {0x30}),
                 .keyframe = true,
             }),
             SchedulerQueueStatus::Queued);
    scheduler.pump();
    clock.advance_ns(600);  // t=3600
    io.complete_next();
    st = scheduler.recovery_stats();
    CHECK_EQ(st.first_writes, 2U);
    CHECK_EQ(st.completed, 2U);
    CHECK_EQ(st.last_completed_sequence_id, 2U);
    CHECK_EQ(static_cast<int>(st.last_completed_source),
             static_cast<int>(IdrRequestReason::PeerRequest));
    CHECK_EQ(st.last_completed_wait_ns, 1'100U);
    CHECK_EQ(st.active_records, 0U);
    CHECK_EQ(scheduler.pending_recovery_count(), 0U);
  }
}

void test_deferred_65_inflight_reverse_completion_and_invalidation_isolation() {
  using namespace deskmate::protocol;
  // 3a. 65 distinct requests each submit a frame; DeferredIo holds all 65
  //     callbacks and completes them in reverse order.
  {
    ManualClock clock;
    DeferredIo io;
    HostSendScheduler scheduler(io, clock,
                                SendSchedulerConfig{.max_video_urbs = 4});
    for (std::uint32_t i = 1; i <= 65; ++i) {
      clock.advance_ns(100);
      scheduler.request_idr_from_peer(i);
      CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                   .fragments = encoded_keyframe(i, {0x55}),
                   .keyframe = true,
               }),
               SchedulerQueueStatus::Queued);
      scheduler.pump();
    }
    CHECK_EQ(io.pending.size(), 65U);
    CHECK_EQ(scheduler.recovery_stats().active_records, 65U);
    CHECK_EQ(scheduler.pending_recovery_count(), 65U);
    CHECK_EQ(scheduler.recovery_records().size(), 64U);

    // Complete all 65 callbacks in reverse order.
    while (!io.pending.empty()) {
      clock.advance_ns(10);
      auto cb = std::move(io.pending.back());
      io.pending.pop_back();
      cb.on_complete(WriteCompletion{IoStatus::Ok, cb.requested_bytes,
                                     cb.requested_bytes});
    }
    const auto st = scheduler.recovery_stats();
    CHECK_EQ(st.requests, 65U);
    CHECK_EQ(st.first_writes, 65U);
    CHECK_EQ(st.completed, 65U);
    CHECK_EQ(st.active_records, 0U);
    CHECK_EQ(scheduler.pending_recovery_count(), 0U);
    CHECK(scheduler.recovery_records().empty());
  }

  // 3b/3c/3d. 65 in-flight requests followed by stream switch, stop, and
  //           discard invalidation -> late old callbacks must not pollute stats.
  auto run_invalidation_case = [](int mode) {
    ManualClock clock;
    DeferredIo io;
    HostSendScheduler scheduler(io, clock,
                                SendSchedulerConfig{.max_video_urbs = 4});
    for (std::uint32_t i = 1; i <= 65; ++i) {
      clock.advance_ns(100);
      scheduler.request_idr_from_peer(i);
      CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
                   .fragments = encoded_keyframe(i, {0x55}),
                   .keyframe = true,
               }),
               SchedulerQueueStatus::Queued);
      scheduler.pump();
    }
    CHECK_EQ(io.pending.size(), 65U);
    CHECK_EQ(scheduler.pending_recovery_count(), 65U);
    CHECK_EQ(scheduler.recovery_records().size(), 64U);

    if (mode == 0) {
      scheduler.clear_started_video_streams();
    } else if (mode == 1) {
      scheduler.begin_stopping();
    } else {
      scheduler.discard_pending_video_frames();
    }

    while (!io.pending.empty()) {
      clock.advance_ns(10);
      auto cb = std::move(io.pending.back());
      io.pending.pop_back();
      cb.on_complete(WriteCompletion{IoStatus::Ok, cb.requested_bytes,
                                     cb.requested_bytes});
    }
    const auto st = scheduler.recovery_stats();
    CHECK_EQ(st.requests, mode == 0 ? 0U : 65U);
    CHECK_EQ(st.first_writes, 0U);
    CHECK_EQ(st.completed, 0U);
    CHECK_EQ(st.active_records, 0U);
    CHECK_EQ(scheduler.pending_recovery_count(), 0U);
    CHECK(!st.has_last_wait);
    CHECK(!st.has_last_completion);
    CHECK(!scheduler.last_recovery_completion().has_value());
  };
  run_invalidation_case(0);  // stream switch
  run_invalidation_case(1);  // stop
  run_invalidation_case(2);  // discard
}

void test_deferred_completion_after_scheduler_destroy_has_no_uaf() {
  using namespace deskmate::protocol;
  DeferredIo io;
  {
    ManualClock clock;
    HostSendScheduler scheduler(io, clock, SendSchedulerConfig{});
    ScheduledVideoFrame frame;
    frame.fragments = encoded_keyframe(1, {0x55});
    frame.keyframe = true;
    CHECK_EQ(scheduler.enqueue_video_frame(std::move(frame)),
             SchedulerQueueStatus::Queued);
    scheduler.pump();
    CHECK_EQ(io.pending.size(), 1U);
    // `clock` and `scheduler` are both destroyed at scope exit.
  }
  // Firing the completion callback after scheduler+clock destruction must not
  // dereference the destroyed MonotonicClock pointer (checked under ASan).
  io.pending.front().on_complete(
      WriteCompletion{IoStatus::Ok, io.pending.front().requested_bytes,
                      io.pending.front().requested_bytes});
}

void test_scheduled_keyframe_congestion_stamps_recovery_id_after_admission() {
  using namespace deskmate::protocol;
  ManualClock clock;
  CaptureIo io;
  SendSchedulerConfig config;
  config.max_pending_video_bytes = 64;
  HostSendScheduler scheduler(io, clock, config);

  // Queue a large keyframe that triggers congestion inside admit_video_frame().
  ScheduledVideoFrame frame;
  frame.fragments = encoded_keyframe(1, std::vector<std::uint8_t>(128, 0xAA));
  frame.keyframe = true;
  CHECK(!scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.enqueue_video_frame(std::move(frame)),
           SchedulerQueueStatus::Queued);
  CHECK(scheduler.idr_request().has_value());

  // Pumping must emit a recovery-marked IDR and clear the congestion request.
  scheduler.pump();
  CHECK(!scheduler.idr_request().has_value());
  CHECK(io.bytes.size() >= kWireHeaderSize);
  const auto header = decode_header(io.bytes);
  CHECK(header);
  CHECK((header.value().flags & kFlagRecoveryIdr) != 0);
}

void test_local_mode_recovery_auto_id_avoids_collision() {
  using namespace deskmate::protocol;
  ManualClock clock;
  CaptureIo io;
  HostSendScheduler scheduler(
      io, clock,
      SendSchedulerConfig{
          .max_video_urbs = 4,
          .max_pending_video_bytes = 0,
      });

  // Mode switch #1 allocates 0x80000001 (distinct from peer ID 1).
  scheduler.request_idr_local_mode_recovery();
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 0x80000001U);
  CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = encoded_keyframe(1, {0x11}),
               .keyframe = true,
           }),
           SchedulerQueueStatus::Queued);
  scheduler.pump();

  // Congestion advances to 0x80000002.
  CHECK_EQ(scheduler.enqueue_video_frame(ScheduledVideoFrame{
               .fragments = encoded_video_frame(2, {0x22}),
           }),
           SchedulerQueueStatus::IdrRequired);
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 0x80000002U);

  // Mode switch #2 must advance past 0x80000002 (no collision with congestion).
  scheduler.request_idr_local_mode_recovery();
  CHECK(scheduler.idr_request().has_value());
  CHECK_EQ(scheduler.idr_request()->recovery_id, 0x80000003U);
  CHECK_EQ(static_cast<int>(scheduler.idr_request()->reason),
           static_cast<int>(IdrRequestReason::LocalModeRecovery));
}

struct TestCase {
  const char* name;
  void (*run)();
};

}  // namespace

int main() {
  const std::vector<TestCase> tests{
      {"priority message jumps between video fragments",
       test_priority_message_jumps_between_video_fragments},
      {"pending bytes drop only unstarted frames and request IDR",
       test_pending_bytes_drop_only_unstarted_frames_and_request_idr},
      {"oldest unsent frame age drops unstarted frames",
       test_oldest_unsent_frame_age_drops_unstarted_frames},
      {"recovery id stays stable per cycle and increments after IDR",
       test_recovery_id_is_stable_within_a_cycle_and_increments_after_idr},
      {"priority flush finishes active fragment without starting video",
       test_priority_flush_finishes_active_fragment_without_starting_video},
      {"stopping discards active and queued work immediately",
       test_stopping_discards_active_and_queued_work_immediately},
      {"scheduled recovery keyframe marks wire before clearing request",
       test_scheduled_recovery_keyframe_marks_wire_before_clearing_request},
      {"recovery request marks already queued keyframe",
       test_recovery_request_marks_already_queued_keyframe},
      {"peer retry does not restart in-flight recovery",
       test_peer_retry_does_not_restart_in_flight_recovery},
      {"recovery request drops unstarted P frames",
       test_recovery_request_drops_unstarted_p_frames},
      {"unmarkable scheduled keyframes keep recovery request",
       test_unmarkable_scheduled_keyframes_keep_recovery_request},
      {"invalid queued keyframe is discarded on recovery",
       test_invalid_queued_keyframe_is_discarded_on_recovery},
      {"recovery request does not drop started frame fragments",
       test_recovery_request_does_not_drop_started_frame_fragments},
      {"video frame enqueue keeps request until pump",
       test_video_frame_enqueue_keeps_request_until_pump},
      {"video frame with other recovery id keeps request",
       test_video_frame_with_other_recovery_id_keeps_request},
      {"congestion keeps new unstarted GOP and drops old unstarted frames",
       test_congestion_keeps_new_unstarted_gop_and_drops_old_unstarted_frames},
      {"low priority never preempts and yields after one packet",
       test_low_priority_never_preempts_and_yields_after_one_packet},
      {"low priority queue is bounded and does not inflate video bytes",
       test_low_priority_queue_is_bounded_and_does_not_inflate_video_bytes},
      {"recovery completion preserves source and queue timestamp",
       test_recovery_completion_preserves_source_and_queue_timestamp},
      {"output stats distinguish enqueue submit complete and failure",
       test_output_stats_distinguish_enqueue_submit_complete_and_failure},
      {"would block and interruption are not complete sends",
       test_would_block_and_interruption_are_not_complete_sends},
      {"recovery records are bounded and keep inflight source",
       test_recovery_records_are_bounded_and_keep_inflight_source},
      {"recovery completion waits for all fragments actual write",
       test_recovery_completion_waits_for_all_fragments_actual_write},
      {"recovery timing t0 and late read invariants",
       test_recovery_timing_t0_and_late_read_invariants},
      {"recovery concurrency reuse supersede and generation isolation",
       test_recovery_concurrency_reuse_supersede_and_generation_isolation},
      {"host session local mode recovery distinguishes reason",
       test_host_session_local_mode_recovery_distinguishes_reason},
      {"recovery id compat and same-id dedup between local mode and peer",
       test_recovery_id_compat_and_same_id_dedup_between_local_mode_and_peer},
      {"same-id rebind queued keyframe and preserve started frame",
       test_same_id_rebind_queued_keyframe_and_preserve_started_frame},
      {"deferred 65 inflight reverse completion and invalidation isolation",
       test_deferred_65_inflight_reverse_completion_and_invalidation_isolation},
      {"deferred completion after scheduler destroy has no UAF",
       test_deferred_completion_after_scheduler_destroy_has_no_uaf},
      {"scheduled keyframe congestion stamps recovery id after admission",
       test_scheduled_keyframe_congestion_stamps_recovery_id_after_admission},
      {"local mode recovery auto id avoids collision",
       test_local_mode_recovery_auto_id_avoids_collision},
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
  std::cout << "All scheduling tests passed\n";
  return 0;
}
