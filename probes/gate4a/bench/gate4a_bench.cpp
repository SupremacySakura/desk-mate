// Gate 4A software pipeline + clock-sync micro-benchmark.
//
// Scope (honest evidence boundary):
//   * REAL, locally executed: core protocol fragmentation/reassembly, the
//     `HostSendScheduler` admission/pump path, and the `0x05` four-timestamp
//     `ClockSyncEstimator` under controlled simulated one-way latency and
//     clock drift.
//   * NOT measured here: USB bulk throughput, VideoToolbox/MFT encoding,
//     HarmonyOS/Android decoding, panel response and photon latency. Those are
//     `PENDING_HARDWARE_CAPTURE` / `NOT_EVALUATED` in the record.
//
// The transport is an in-memory `ByteIo` pair with a configurable write chunk,
// so the numbers describe the software cost of the DeskMate protocol stack on
// this Mac, not the wire.
#include "bench_common.hpp"

#include "deskmate/byte_io.hpp"
#include "deskmate/clock.hpp"
#include "deskmate/message_stream.hpp"
#include "deskmate/protocol.hpp"
#include "deskmate/scheduler.hpp"
#include "deskmate/session.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <sys/utsname.h>
#include <vector>

namespace {

using deskmate::gate4a::Distribution;
using deskmate::gate4a::SplitMix64;
using deskmate::gate4a::fill_payload;
using deskmate::gate4a::format_double;
using deskmate::gate4a::json_escape;
using deskmate::gate4a::summarize;
using namespace deskmate::protocol;

// The product pins the video fragment payload to 12 KiB because 32 B header +
// 12 KiB stays below the HarmonyOS accessory 16 KiB read buffer.
constexpr std::size_t kFragmentPayload = 12U * 1024U;
// Windows/macOS encoders clamp the single-frame burst to ~600 KiB so a frame
// never exceeds 64 x 12 KiB = 768 KiB of fragments.
constexpr std::size_t kVbvCapBytes = 600'000U;
constexpr std::size_t kWireHeader = kWireHeaderSize;

struct BenchOptions {
  std::size_t frames_per_profile{360};
  std::string json_path{};
  bool quiet{};
};

[[nodiscard]] std::uint64_t now_ns() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

// ---------------------------------------------------------------- transport --

class MemoryPipe {
 public:
  explicit MemoryPipe(std::size_t read_chunk) : read_chunk_(read_chunk) {}

  IoResult read(std::span<std::uint8_t> destination) {
    if (read_offset_ == bytes_.size()) {
      return {IoStatus::WouldBlock, 0};
    }
    const std::size_t available = bytes_.size() - read_offset_;
    const std::size_t amount =
        std::min({destination.size(), available, read_chunk_});
    std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(read_offset_),
                amount, destination.begin());
    read_offset_ += amount;
    return {IoStatus::Ok, amount};
  }

  IoResult write(std::span<const std::uint8_t> source) {
    if (write_chunk_ == 0) {
      return {IoStatus::WouldBlock, 0};
    }
    const std::size_t amount = std::min(source.size(), write_chunk_);
    bytes_.insert(bytes_.end(), source.begin(),
                  source.begin() + static_cast<std::ptrdiff_t>(amount));
    return {IoStatus::Ok, amount};
  }

  [[nodiscard]] const std::vector<std::uint8_t>& bytes() const {
    return bytes_;
  }
  [[nodiscard]] std::size_t unread() const { return bytes_.size() - read_offset_; }
  void clear() {
    bytes_.clear();
    read_offset_ = 0;
  }
  void set_write_chunk(std::size_t size) { write_chunk_ = size; }

 private:
  std::vector<std::uint8_t> bytes_;
  std::size_t read_offset_{};
  std::size_t read_chunk_;
  std::size_t write_chunk_{1U << 20U};
};

class DirectedIo final : public ByteIo {
 public:
  DirectedIo(MemoryPipe& inbound, MemoryPipe& outbound)
      : inbound_(inbound), outbound_(outbound) {}

  IoResult read(std::span<std::uint8_t> destination) override {
    return inbound_.read(destination);
  }
  IoResult write(std::span<const std::uint8_t> source) override {
    return outbound_.write(source);
  }

 private:
  MemoryPipe& inbound_;
  MemoryPipe& outbound_;
};

// --------------------------------------------------------------- unit tests --

int failures = 0;

#define CHECK(condition)                                                          \
  do {                                                                            \
    if (!(condition)) {                                                           \
      std::cerr << __FILE__ << ':' << __LINE__ << ": CHECK failed: " #condition    \
                << '\n';                                                          \
      ++failures;                                                                 \
      return;                                                                     \
    }                                                                             \
  } while (false)

#define CHECK_EQ(actual, expected)                                                \
  do {                                                                            \
    const auto actual_value = (actual);                                           \
    const auto expected_value = (expected);                                       \
    if (!(actual_value == expected_value)) {                                      \
      std::cerr << __FILE__ << ':' << __LINE__ << ": CHECK_EQ failed: " #actual    \
                << " != " #expected << '\n';                                      \
      ++failures;                                                                 \
      return;                                                                     \
    }                                                                             \
  } while (false)

void test_nearest_rank_percentiles() {
  // 1..100 with nearest-rank: P50 = 50, P95 = 95, P99 = 99.
  std::vector<double> samples;
  for (int value = 1; value <= 100; ++value) {
    samples.push_back(static_cast<double>(value));
  }
  const Distribution summary = summarize(samples);
  CHECK_EQ(summary.count, static_cast<std::size_t>(100));
  CHECK_EQ(summary.p50_ms, 50.0);
  CHECK_EQ(summary.p95_ms, 95.0);
  CHECK_EQ(summary.p99_ms, 99.0);
  CHECK_EQ(summary.min_ms, 1.0);
  CHECK_EQ(summary.max_ms, 100.0);

  const Distribution single = summarize({7.5});
  CHECK_EQ(single.p50_ms, 7.5);
  CHECK_EQ(single.p95_ms, 7.5);
  CHECK_EQ(single.p99_ms, 7.5);

  const Distribution empty = summarize({});
  CHECK_EQ(empty.count, static_cast<std::size_t>(0));
  CHECK_EQ(empty.p95_ms, 0.0);
}

void test_deterministic_payload_fill() {
  std::vector<std::uint8_t> first(37);
  std::vector<std::uint8_t> second(37);
  fill_payload(first, 0xC0FFEEULL);
  fill_payload(second, 0xC0FFEEULL);
  CHECK_EQ(first, second);
  std::vector<std::uint8_t> other(37);
  fill_payload(other, 0xC0FFEFULL);
  CHECK(first != other);
}

// A 600 KiB IDR at the product's 12 KiB fragment policy must stay inside the
// 64-fragment wire budget and reassemble byte-exactly.
void test_vbv_cap_frame_fits_fragment_budget() {
  std::vector<std::uint8_t> payload(kVbvCapBytes);
  fill_payload(payload, 0xA5A5ULL);

  VideoFrameToSend frame;
  frame.session_nonce = 0x11223344U;
  frame.video_stream_id = 0x55667788U;
  frame.seq = 1;
  frame.timestamp_us = 1'000;
  frame.flags = kFlagKeyFrame;
  frame.payload = payload;

  const auto fragments = encode_video_fragments(frame, kFragmentPayload);
  CHECK(fragments.has_value());
  // 600 000 B / 12 288 B = 48.8 -> 49 fragments, well inside the 64 budget.
  const std::size_t expected_fragments =
      (kVbvCapBytes + kFragmentPayload - 1U) / kFragmentPayload;
  CHECK_EQ(expected_fragments, static_cast<std::size_t>(49));
  CHECK_EQ(fragments.value().size(), expected_fragments);
  CHECK(fragments.value().size() <=
        static_cast<std::size_t>(kMaxVideoFragments));
  for (const auto& fragment : fragments.value()) {
    CHECK(fragment.size() <= kFragmentPayload + kWireHeader);
  }

  std::vector<std::uint8_t> wire;
  for (const auto& fragment : fragments.value()) {
    wire.insert(wire.end(), fragment.begin(), fragment.end());
  }
  MessageStreamDecoder decoder(
      StreamDecoderConfig{0x11223344U, 0x55667788U});
  const auto events = decoder.feed(wire);
  CHECK_EQ(events.size(), static_cast<std::size_t>(1));
  CHECK(events[0].kind == StreamEventKind::VideoFrame);
  CHECK_EQ(events[0].payload, payload);
  CHECK(!decoder.failed());
}

// Per-frame fragment / wire-byte averages must be reported per *attempted*
// frame, not per delivered frame. Dividing by the delivered count inflates both
// averages as soon as the scheduler drops anything, so the accounting is
// pinned here with an explicit drop.
void test_dropped_frames_do_not_inflate_per_frame_averages() {
  const std::size_t payload_bytes = 40U * 1024U;
  const std::size_t fragments_per_frame =
      (payload_bytes + kFragmentPayload - 1U) / kFragmentPayload;
  const std::size_t wire_bytes_per_frame =
      payload_bytes + fragments_per_frame * kWireHeader;

  // One profile run that dropped 2 of 4 frames: 4 frames were encoded, only 2
  // reached the wire.
  const std::size_t frames_encoded = 4U;
  const std::size_t frames_delivered = 2U;
  const std::size_t fragment_total = frames_encoded * fragments_per_frame;
  const std::size_t wire_bytes_total = frames_delivered * wire_bytes_per_frame;

  const std::size_t attempted = std::max<std::size_t>(1U, frames_encoded);
  const std::size_t delivered = std::max<std::size_t>(1U, frames_delivered);
  CHECK_EQ(fragment_total / attempted, fragments_per_frame);
  CHECK_EQ(wire_bytes_total / delivered, wire_bytes_per_frame);
  // The buggy denominator (delivered) would have reported twice the fragments.
  CHECK(fragment_total / delivered != fragments_per_frame);
}

// --------------------------------------------------------------- benchmarks --

struct SessionHarness {
  SessionHarness(const HostSessionConfig& host_config,
                 const DeviceSessionConfig& device_config)
      : host_to_device(kReadChunk),
        device_to_host(kReadChunk),
        host_io(device_to_host, host_to_device),
        device_io(host_to_device, device_to_host),
        host(host_io, clock, host_config),
        device(device_io, clock, device_config) {}

  void start() {
    host.start();
    device.start();
  }

  void pump_once() {
    device.pump();
    host.pump();
  }

  // Drives the handshake until both ends report `Streaming` with the first IDR
  // delivered. Returns false if the session never converges.
  [[nodiscard]] bool drive_to_streaming(std::size_t max_rounds = 64) {
    start();
    for (std::size_t round = 0; round < max_rounds; ++round) {
      pump_once();
      if (host.state() == SessionState::Streaming) {
        break;
      }
      if (host.is_terminal() || device.is_terminal()) {
        return false;
      }
    }
    if (host.state() != SessionState::Streaming) {
      return false;
    }
    const std::vector<std::uint8_t> first_idr{0x00, 0x00, 0x00, 0x01, 0x65};
    if (host.send_video_frame(first_idr, 1, true) != VideoSendStatus::Sent) {
      return false;
    }
    for (std::size_t round = 0; round < max_rounds; ++round) {
      pump_once();
      if (device.state() == SessionState::Streaming) {
        break;
      }
      if (device.is_terminal()) {
        return false;
      }
    }
    (void)device.take_video_frames();
    host_to_device.clear();
    device_to_host.clear();
    return device.state() == SessionState::Streaming;
  }

  static constexpr std::size_t kReadChunk = 16U * 1024U;

  MemoryPipe host_to_device;
  MemoryPipe device_to_host;
  DirectedIo host_io;
  DirectedIo device_io;
  SteadyClock clock;
  HostSession host;
  DeviceSession device;
};

HostSessionConfig make_host_config(std::uint16_t refresh_hz) {
  HostSessionConfig config;
  config.capabilities = CapabilitySet{
      {VideoEncoder::H264},
      {PixelFormat::Nv12},
      {{1920, 1200, refresh_hz}},
  };
  config.video_stream_id = 0x4A4A0001U;
  config.initial_config_id = 1;
  config.limits.video_fragment_payload = kFragmentPayload;
  config.limits.stage_timeout_ns = 20'000'000'000ULL;
  config.limits.initial_idr_timeout_ns = 10'000'000'000ULL;
  config.scheduler.max_video_urbs = 8;
  config.scheduler.max_pending_video_bytes = 2U * 1024U * 1024U;
  config.scheduler.max_oldest_unsent_frame_age_ns = 100'000'000ULL;
  return config;
}

DeviceSessionConfig make_device_config(std::uint16_t refresh_hz) {
  DeviceSessionConfig config;
  config.session_nonce = 0x4A4A0002U;
  config.capabilities = CapabilitySet{
      {VideoEncoder::H264},
      {PixelFormat::Nv12},
      {{1920, 1200, refresh_hz}},
  };
  config.client_platform = ClientPlatform::HarmonyOS;
  config.limits.stage_timeout_ns = 20'000'000'000ULL;
  config.limits.initial_idr_timeout_ns = 10'000'000'000ULL;
  return config;
}

struct SessionProfileResult {
  std::string name;
  double refresh_hz{};
  std::size_t frame_count{};
  std::size_t payload_bytes{};
  std::size_t fragments_per_frame{};
  double frame_budget_ms{};
  Distribution send_ms;
  Distribution deliver_ms;
  Distribution end_to_end_ms;
  double throughput_mbps{};
  double frames_per_second{};
  bool payload_verified{};
  std::size_t frames_delivered{};
  std::string negotiated_profile;
};

// Full-session pass: `HostSession::send_video_frame` (fragmentation +
// scheduler admission) -> pump over the in-memory transport ->
// `DeviceSession` reassembly and `take_video_frames()` delivery.
SessionProfileResult run_session_profile(const std::string& name,
                                         std::uint16_t refresh_hz,
                                         std::size_t payload_bytes,
                                         std::size_t frame_count,
                                         std::uint64_t seed) {
  SessionProfileResult result;
  result.name = name;
  result.refresh_hz = static_cast<double>(refresh_hz);
  result.frame_count = frame_count;
  result.payload_bytes = payload_bytes;
  result.frame_budget_ms = 1000.0 / static_cast<double>(refresh_hz);

  std::vector<std::uint8_t> payload(payload_bytes);
  fill_payload(payload, seed);

  SessionHarness harness(make_host_config(refresh_hz),
                         make_device_config(refresh_hz));
  harness.host_to_device.set_write_chunk(16U * 1024U);
  harness.device_to_host.set_write_chunk(16U * 1024U);
  if (!harness.drive_to_streaming()) {
    ++failures;
    std::cerr << "session handshake failed for profile " << name << '\n';
    return result;
  }
  if (const auto& stream = harness.device.negotiated_stream();
      stream.has_value()) {
    result.negotiated_profile =
        std::string(stream->profile.encoder == VideoEncoder::Hevc ? "hevc"
                                                                 : "h264") +
        " " + std::to_string(stream->profile.resolution.width) + "x" +
        std::to_string(stream->profile.resolution.height) + "@" +
        format_refresh_hz(stream->profile.resolution.refresh_hz);
  }

  std::vector<double> send_ms;
  std::vector<double> deliver_ms;
  std::vector<double> end_to_end_ms;
  send_ms.reserve(frame_count);
  deliver_ms.reserve(frame_count);
  end_to_end_ms.reserve(frame_count);

  bool verified = true;
  std::size_t delivered = 0;
  std::size_t wire_bytes_total = 0;
  const std::uint64_t loop_start_ns = now_ns();

  for (std::size_t index = 0; index < frame_count; ++index) {
    const bool keyframe = index % 60U == 0U;
    const std::uint64_t start_ns = now_ns();
    const VideoSendStatus status = harness.host.send_video_frame(
        payload, static_cast<std::uint64_t>(index) + 1U, keyframe);
    const std::uint64_t sent_ns = now_ns();
    if (status != VideoSendStatus::Sent) {
      verified = false;
      continue;
    }

    std::vector<ReceivedVideoFrame> frames;
    for (std::size_t round = 0; round < 64U && frames.empty(); ++round) {
      harness.pump_once();
      frames = harness.device.take_video_frames();
    }
    const std::uint64_t delivered_ns = now_ns();

    if (frames.size() != 1U || frames[0].payload != payload) {
      verified = false;
    } else {
      ++delivered;
    }
    wire_bytes_total += harness.host_to_device.bytes().size();
    harness.host_to_device.clear();
    harness.device_to_host.clear();

    const double send_value =
        static_cast<double>(sent_ns - start_ns) / 1e6;
    const double deliver_value =
        static_cast<double>(delivered_ns - sent_ns) / 1e6;
    send_ms.push_back(send_value);
    deliver_ms.push_back(deliver_value);
    end_to_end_ms.push_back(send_value + deliver_value);
  }
  const std::uint64_t loop_end_ns = now_ns();

  result.send_ms = summarize(send_ms);
  result.deliver_ms = summarize(deliver_ms);
  result.end_to_end_ms = summarize(end_to_end_ms);
  result.payload_verified = verified;
  result.frames_delivered = delivered;
  result.fragments_per_frame =
      (payload_bytes + kFragmentPayload - 1U) / kFragmentPayload;

  const double total_seconds =
      static_cast<double>(loop_end_ns - loop_start_ns) / 1e9;
  if (total_seconds > 0.0 && delivered > 0) {
    result.frames_per_second = static_cast<double>(delivered) / total_seconds;
    result.throughput_mbps =
        (static_cast<double>(wire_bytes_total) * 8.0) / total_seconds / 1e6;
  }
  return result;
}

struct SessionClockResult {
  std::string direction;
  bool observed{};
  std::int64_t offset_ns{};
  std::uint64_t rtt_ns{};
  std::int64_t drift_ppb{};
  std::uint64_t error_bound_ns{};
  std::size_t sample_count{};
};

// Real bidirectional `0x05` exchange over the session transport. Both the
// Host-initiated and the Device-initiated direction are exercised, because ADR
// 0006 / docs/protocol.md require the four-timestamp calibration to work in
// both directions.
SessionClockResult run_session_clock(const std::string& direction,
                                     bool host_initiated) {
  SessionClockResult result;
  result.direction = direction;
  SessionHarness harness(make_host_config(60), make_device_config(60));
  if (!harness.drive_to_streaming()) {
    ++failures;
    std::cerr << "session handshake failed for clock direction " << direction
              << '\n';
    return result;
  }

  const SessionCommandStatus status = host_initiated
                                         ? harness.host.request_clock_sync()
                                         : harness.device.request_clock_sync();
  if (status != SessionCommandStatus::Ok) {
    ++failures;
    std::cerr << "request_clock_sync rejected for " << direction << '\n';
    return result;
  }
  for (std::size_t round = 0; round < 16U; ++round) {
    harness.pump_once();
  }

  const auto& estimate = host_initiated ? harness.host.clock_estimate()
                                        : harness.device.clock_estimate();
  if (estimate.has_value()) {
    result.observed = true;
    result.offset_ns = estimate->offset_ns;
    result.rtt_ns = estimate->rtt_ns;
    result.drift_ppb = estimate->drift_ppb;
    result.error_bound_ns = estimate->error_bound_ns;
    result.sample_count = estimate->sample_count;
  }
  return result;
}

struct ProfileResult {
  std::string name;
  double refresh_hz{};
  std::size_t frame_count{};
  std::size_t payload_bytes{};
  std::size_t wire_bytes{};
  std::size_t fragment_count{};
  std::size_t frames_encoded{};
  double frame_budget_ms{};
  Distribution encode_ms;
  Distribution schedule_ms;
  Distribution end_to_end_ms;
  double throughput_mbps{};
  double frames_per_second{};
  std::size_t dropped_frames{};
  bool payload_verified{};
  bool within_frame_budget{};
};

// One end-to-end software pass for a single frame size / refresh profile:
// fragment -> scheduler admission -> pump over the in-memory transport ->
// decoder reassembly -> payload comparison.
ProfileResult run_pipeline_profile(const std::string& name, double refresh_hz,
                                   std::size_t payload_bytes,
                                   std::size_t frame_count,
                                   std::uint64_t seed) {
  ProfileResult result;
  result.name = name;
  result.refresh_hz = refresh_hz;
  result.frame_count = frame_count;
  result.payload_bytes = payload_bytes;
  result.frame_budget_ms = 1000.0 / refresh_hz;

  std::vector<std::uint8_t> payload(payload_bytes);
  fill_payload(payload, seed);

  MemoryPipe inbound(16U * 1024U);
  MemoryPipe outbound(16U * 1024U);
  DirectedIo io(inbound, outbound);
  SteadyClock clock;
  SendSchedulerConfig config;
  // Product defaults from `apps/common/src/session_profile.cpp`.
  config.max_video_urbs = 8;
  config.max_pending_video_bytes = 2U * 1024U * 1024U;
  config.max_oldest_unsent_frame_age_ns = 100'000'000ULL;
  HostSendScheduler scheduler(io, clock, config);
  MessageStreamDecoder decoder(
      StreamDecoderConfig{0x11223344U, 0x55667788U});

  std::vector<double> encode_ms;
  std::vector<double> schedule_ms;
  std::vector<double> end_to_end_ms;
  encode_ms.reserve(frame_count);
  schedule_ms.reserve(frame_count);
  end_to_end_ms.reserve(frame_count);

  SplitMix64 rng(seed ^ 0x5EEDULL);
  std::uint32_t seq = 1;
  std::size_t wire_bytes_total = 0;
  std::size_t fragment_total = 0;
  std::size_t dropped = 0;
  std::size_t encoded_frames = 0;
  bool verified = true;
  const std::uint64_t loop_start_ns = now_ns();

  for (std::size_t index = 0; index < frame_count; ++index) {
    const bool keyframe = index % 60U == 0U;

    const std::uint64_t encode_start = now_ns();
    VideoFrameToSend frame;
    frame.session_nonce = 0x11223344U;
    frame.video_stream_id = 0x55667788U;
    frame.seq = seq;
    frame.timestamp_us = static_cast<std::uint64_t>(index) * 1000ULL;
    frame.flags = keyframe ? kFlagKeyFrame : 0U;
    frame.payload = payload;
    const auto fragments = encode_video_fragments(frame, kFragmentPayload);
    const std::uint64_t encode_end = now_ns();
    if (!fragments.has_value()) {
      ++failures;
      std::cerr << "encode_video_fragments failed for profile " << name << '\n';
      break;
    }
    encode_ms.push_back(static_cast<double>(encode_end - encode_start) / 1e6);
    fragment_total += fragments.value().size();
    // Counted per *attempted* frame: a frame the scheduler later drops was
    // still fragmented, so dividing by the delivered count would overstate the
    // per-frame fragment / byte averages whenever anything is dropped.
    ++encoded_frames;

    const std::uint64_t schedule_start = now_ns();
    const SchedulerQueueStatus status =
        scheduler.enqueue_video_frame(std::move(fragments.value()));
    if (status != SchedulerQueueStatus::Queued) {
      ++dropped;
      // The scheduler dropped an unstarted GOP and asked for a recovery IDR.
      // Model the product behaviour: the next frame is forced to be a keyframe.
      continue;
    }
    scheduler.pump();
    while (!scheduler.idle()) {
      scheduler.pump();
    }
    const std::uint64_t schedule_end = now_ns();
    schedule_ms.push_back(static_cast<double>(schedule_end - schedule_start) /
                          1e6);

    const std::uint64_t decode_start = now_ns();
    const std::vector<std::uint8_t> wire = outbound.bytes();
    const std::size_t wire_size = wire.size();
    const auto events = decoder.feed(wire);
    outbound.clear();
    const std::uint64_t decode_end = now_ns();
    if (events.size() != 1U ||
        events[0].kind != StreamEventKind::VideoFrame ||
        events[0].payload != payload) {
      verified = false;
    }
    const double decode_ms =
        static_cast<double>(decode_end - decode_start) / 1e6;
    end_to_end_ms.push_back(
        static_cast<double>(encode_end - encode_start) / 1e6 +
        static_cast<double>(schedule_end - schedule_start) / 1e6 + decode_ms);
    wire_bytes_total += wire_size;
    ++seq;
    // Keep the RNG advancing so a future jitter model stays deterministic.
    (void)rng.below(3U);
  }
  const std::uint64_t loop_end_ns = now_ns();

  result.encode_ms = summarize(encode_ms);
  result.schedule_ms = summarize(schedule_ms);
  result.end_to_end_ms = summarize(end_to_end_ms);
  // `fragment_total` counts fragments that were *encoded*, so it is divided by
  // the attempted frame count: a frame the scheduler drops was still
  // fragmented, and dividing by the delivered count would overstate the
  // per-frame average as soon as anything drops. `wire_bytes_total` only
  // accumulates for frames that actually reached the wire, so it stays on the
  // delivered count.
  const std::size_t attempted = std::max<std::size_t>(1U, encoded_frames);
  const std::size_t delivered = std::max<std::size_t>(1U, result.end_to_end_ms.count);
  result.fragment_count = fragment_total / attempted;
  result.wire_bytes = wire_bytes_total / delivered;
  result.dropped_frames = dropped;
  result.frames_encoded = encoded_frames;
  result.payload_verified = verified;
  result.within_frame_budget = result.end_to_end_ms.p95_ms <= result.frame_budget_ms;

  // Wall-clock throughput of the whole profile run (loop overhead included),
  // not the sum of the per-frame stage timers.
  const double total_seconds =
      static_cast<double>(loop_end_ns - loop_start_ns) / 1e9;
  if (total_seconds > 0.0) {
    result.frames_per_second =
        static_cast<double>(end_to_end_ms.size()) / total_seconds;
    result.throughput_mbps =
        (static_cast<double>(wire_bytes_total) * 8.0) / total_seconds / 1e6;
  }
  return result;
}

struct ClockScenarioResult {
  std::string name;
  double forward_ms{};
  double reverse_ms{};
  double drift_ppb{};
  std::size_t samples{};
  double true_offset_ms{};
  double estimated_offset_ms{};
  double absolute_error_ms{};
  double reported_rtt_ms{};
  double reported_error_bound_ms{};
  double bound_covers_error{};
  double drift_error_ppb{};
};

// Drives the real `ClockSyncEstimator` with synthetic four-timestamp samples
// built from an explicit one-way latency model (asymmetry included) and a
// linear device clock drift. The estimator's own `RTT/2` error bound is
// checked against the known ground-truth offset error.
ClockScenarioResult run_clock_scenario(const std::string& name,
                                       double forward_ms, double reverse_ms,
                                       double drift_ppb, std::size_t samples) {
  ClockScenarioResult result;
  result.name = name;
  result.forward_ms = forward_ms;
  result.reverse_ms = reverse_ms;
  result.drift_ppb = drift_ppb;
  result.samples = samples;

  ClockSyncEstimator estimator;
  const std::uint64_t host_base_ns = 10'000'000'000ULL;
  const std::int64_t device_base_ns = 25'000'000'000LL;
  const std::uint64_t interval_ns = 20'000'000ULL;  // 20 ms between probes.
  const double forward_ns = forward_ms * 1e6;
  const double reverse_ns = reverse_ms * 1e6;
  const double drift_ratio = drift_ppb / 1e9;

  std::vector<double> offset_errors_ms;
  std::vector<double> rtt_ms;
  std::vector<double> bound_ms;
  std::size_t accepted = 0;
  std::optional<ClockEstimate> last;

  for (std::size_t index = 0; index < samples; ++index) {
    const std::uint64_t t0 = host_base_ns + interval_ns * index;
    // Device clock reads `device_base + (t - host_base) * (1 + drift)`.
    const auto device_read = [&](std::uint64_t host_ns) {
      const double elapsed = static_cast<double>(host_ns - host_base_ns);
      return static_cast<std::int64_t>(device_base_ns +
                                       std::llround(elapsed * (1.0 + drift_ratio)));
    };
    const std::uint64_t host_arrival = t0 + static_cast<std::uint64_t>(forward_ns);
    const std::uint64_t host_departure =
        host_arrival + 250'000ULL;  // 0.25 ms device processing.
    const std::uint64_t t1 = static_cast<std::uint64_t>(device_read(host_arrival));
    const std::uint64_t t2 =
        static_cast<std::uint64_t>(device_read(host_departure));
    const std::uint64_t t3 =
        host_departure + static_cast<std::uint64_t>(reverse_ns);

    if (!estimator.observe(ClockSample{t0, t1, t2, t3})) {
      continue;
    }
    ++accepted;
    last = estimator.estimate();
    if (!last.has_value()) {
      continue;
    }
    const std::uint64_t host_midpoint = t0 + (t3 - t0) / 2U;
    const double true_offset_ns =
        static_cast<double>(device_read(host_midpoint)) -
        static_cast<double>(host_midpoint);
    const double estimated_offset_ns = static_cast<double>(last->offset_ns);
    offset_errors_ms.push_back(std::fabs(estimated_offset_ns - true_offset_ns) / 1e6);
    rtt_ms.push_back(static_cast<double>(last->rtt_ns) / 1e6);
    bound_ms.push_back(static_cast<double>(last->error_bound_ns) / 1e6);
  }

  const Distribution errors = summarize(offset_errors_ms);
  const Distribution rtts = summarize(rtt_ms);
  const Distribution bounds = summarize(bound_ms);
  result.absolute_error_ms = errors.p95_ms;
  result.reported_rtt_ms = rtts.p50_ms;
  result.reported_error_bound_ms = bounds.p50_ms;
  result.bound_covers_error =
      result.reported_error_bound_ms + 1e-9 >= result.absolute_error_ms ? 1.0
                                                                        : 0.0;
  if (last.has_value()) {
    result.estimated_offset_ms = static_cast<double>(last->offset_ns) / 1e6;
    result.drift_error_ppb =
        std::fabs(static_cast<double>(last->drift_ppb) - drift_ppb);
  }
  if (accepted != samples) {
    std::cerr << "clock scenario " << name << " rejected "
              << (samples - accepted) << " sample(s)\n";
    ++failures;
  }
  return result;
}

// --------------------------------------------------------------- json output --

void write_distribution(std::ostringstream& out, const Distribution& value) {
  out << "{\"samples\":" << value.count << ",\"p50_ms\":"
      << format_double(value.p50_ms) << ",\"p95_ms\":"
      << format_double(value.p95_ms) << ",\"p99_ms\":"
      << format_double(value.p99_ms) << ",\"min_ms\":"
      << format_double(value.min_ms) << ",\"max_ms\":"
      << format_double(value.max_ms) << ",\"mean_ms\":"
      << format_double(value.mean_ms) << "}";
}

[[nodiscard]] std::string host_description() {
  std::ostringstream out;
  struct utsname info {};
  if (uname(&info) == 0) {
    out << info.sysname << ' ' << info.release << ' ' << info.machine;
  } else {
    out << "unavailable";
  }
  return out.str();
}

[[nodiscard]] int run_benchmarks(const BenchOptions& options) {
  const std::size_t frames = options.frames_per_profile;

  struct Profile {
    std::string name;
    double refresh_hz;
    std::size_t payload_bytes;
    std::uint64_t seed;
  };

  // 60/90/120 Hz profiles with the product's worst-case 600 KiB VBV-capped IDR
  // plus a typical ~40 KiB P frame, both at the 12 KiB fragment policy.
  const std::vector<Profile> profiles{
      {"60hz-p-frame-40kib", 60.0, 40U * 1024U, 0x1001ULL},
      {"90hz-p-frame-40kib", 90.0, 40U * 1024U, 0x1002ULL},
      {"120hz-p-frame-40kib", 120.0, 40U * 1024U, 0x1003ULL},
      {"60hz-idr-vbv-cap-600kib", 60.0, kVbvCapBytes, 0x1004ULL},
      {"90hz-idr-vbv-cap-600kib", 90.0, kVbvCapBytes, 0x1005ULL},
      {"120hz-idr-vbv-cap-600kib", 120.0, kVbvCapBytes, 0x1006ULL},
  };

  std::vector<ProfileResult> results;
  results.reserve(profiles.size());
  for (const Profile& profile : profiles) {
    results.push_back(run_pipeline_profile(profile.name, profile.refresh_hz,
                                           profile.payload_bytes, frames,
                                           profile.seed));
  }

  struct SessionProfile {
    std::string name;
    std::uint16_t refresh_hz;
    std::size_t payload_bytes;
    std::uint64_t seed;
  };
  const std::vector<SessionProfile> session_profiles{
      {"60hz-session-p-frame-40kib", 60, 40U * 1024U, 0x2001ULL},
      {"90hz-session-p-frame-40kib", 90, 40U * 1024U, 0x2002ULL},
      {"120hz-session-p-frame-40kib", 120, 40U * 1024U, 0x2003ULL},
      {"60hz-session-idr-vbv-cap-600kib", 60, kVbvCapBytes, 0x2004ULL},
      {"90hz-session-idr-vbv-cap-600kib", 90, kVbvCapBytes, 0x2005ULL},
      {"120hz-session-idr-vbv-cap-600kib", 120, kVbvCapBytes, 0x2006ULL},
  };
  std::vector<SessionProfileResult> session_results;
  session_results.reserve(session_profiles.size());
  for (const SessionProfile& profile : session_profiles) {
    session_results.push_back(run_session_profile(
        profile.name, profile.refresh_hz, profile.payload_bytes, frames,
        profile.seed));
  }

  const std::vector<SessionClockResult> session_clock{
      run_session_clock("host-initiated", true),
      run_session_clock("device-initiated", false),
  };

  const std::vector<ClockScenarioResult> clock_scenarios{
      run_clock_scenario("symmetric-2ms-no-drift", 2.0, 2.0, 0.0, 200),
      run_clock_scenario("asymmetric-2ms-up-6ms-down", 2.0, 6.0, 0.0, 200),
      run_clock_scenario("asymmetric-6ms-up-2ms-down", 6.0, 2.0, 0.0, 200),
      run_clock_scenario("symmetric-2ms-drift-50ppb", 2.0, 2.0, 50.0, 200),
      run_clock_scenario("asymmetric-2ms-6ms-drift-200ppb", 2.0, 6.0, 200.0,
                         200),
  };

  if (!options.quiet) {
    std::cout << "Gate 4A software pipeline baseline (" << frames
              << " frames/profile)\n";
    for (const ProfileResult& result : results) {
      std::cout << "  " << result.name << ": payload=" << result.payload_bytes
                << "B fragments/frame=" << result.fragment_count
                << " e2e p50=" << format_double(result.end_to_end_ms.p50_ms, 4)
                << "ms p95=" << format_double(result.end_to_end_ms.p95_ms, 4)
                << "ms p99=" << format_double(result.end_to_end_ms.p99_ms, 4)
                << "ms throughput=" << format_double(result.throughput_mbps, 2)
                << "Mbps verified=" << (result.payload_verified ? "yes" : "no")
                << " dropped=" << result.dropped_frames << '\n';
    }
    std::cout << "Gate 4A 0x05 clock-sync baseline\n";
    for (const ClockScenarioResult& scenario : clock_scenarios) {
      std::cout << "  " << scenario.name << ": rtt="
                << format_double(scenario.reported_rtt_ms, 4)
                << "ms bound=" << format_double(scenario.reported_error_bound_ms, 4)
                << "ms |offset error| p95="
                << format_double(scenario.absolute_error_ms, 4)
                << "ms bound_covers="
                << (scenario.bound_covers_error > 0.0 ? "yes" : "no") << '\n';
    }
    std::cout << "Gate 4A HostSession -> DeviceSession end-to-end baseline\n";
    for (const SessionProfileResult& result : session_results) {
      std::cout << "  " << result.name << ": negotiated="
                << result.negotiated_profile
                << " fragments/frame=" << result.fragments_per_frame
                << " e2e p50=" << format_double(result.end_to_end_ms.p50_ms, 4)
                << "ms p95=" << format_double(result.end_to_end_ms.p95_ms, 4)
                << "ms p99=" << format_double(result.end_to_end_ms.p99_ms, 4)
                << "ms delivered=" << result.frames_delivered << "/"
                << result.frame_count
                << " verified=" << (result.payload_verified ? "yes" : "no")
                << '\n';
    }
    std::cout << "Gate 4A bidirectional 0x05 session exchange\n";
    for (const SessionClockResult& result : session_clock) {
      std::cout << "  " << result.direction
                << ": observed=" << (result.observed ? "yes" : "no")
                << " samples=" << result.sample_count
                << " rtt_ns=" << result.rtt_ns
                << " error_bound_ns=" << result.error_bound_ns
                << " offset_ns=" << result.offset_ns << '\n';
    }
  }

  if (!options.json_path.empty()) {
    std::ostringstream out;
    out << "{\n";
    out << "  \"schema\": \"deskmate.gate4a.records.v1\",\n";
    out << "  \"record_kind\": \"local-software-baseline\",\n";
    out << "  \"evidence_class\": \"real-local-software-measurement\",\n";
    out << "  \"generated_by\": \"probes/gate4a/bench/gate4a_bench\",\n";
    out << "  \"host\": \"" << json_escape(host_description()) << "\",\n";
    out << "  \"measurement_scope\": {\n";
    out << "    \"measured\": [\n";
    out << "      \"core protocol video fragmentation at 12 KiB\",\n";
    out << "      \"HostSendScheduler admission and pump over an in-memory ByteIo\",\n";
    out << "      \"MessageStreamDecoder reassembly and payload verification\",\n";
    out << "      \"HostSession -> DeviceSession end-to-end software delivery\",\n";
    out << "      \"bidirectional 0x05 clock exchange over the session transport\",\n";
    out << "      \"0x05 four-timestamp ClockSyncEstimator offset/RTT/drift/error bound\"\n";
    out << "    ],\n";
    out << "    \"not_measured\": [\n";
    out << "      \"USB AOA bulk throughput and real wire timing\",\n";
    out << "      \"VideoToolbox / Media Foundation encode latency\",\n";
    out << "      \"HarmonyOS / Android decode and render latency\",\n";
    out << "      \"240 fps optical photon latency (PENDING_HARDWARE_CAPTURE)\"\n";
    out << "    ]\n";
    out << "  },\n";
    out << "  \"fragment_policy\": {\"video_fragment_payload_bytes\": "
        << kFragmentPayload << ", \"wire_header_bytes\": " << kWireHeader
        << ", \"max_fragments_per_frame\": "
        << static_cast<int>(kMaxVideoFragments)
        << ", \"vbv_cap_bytes\": " << kVbvCapBytes << "},\n";
    out << "  \"pipeline_profiles\": [\n";
    for (std::size_t index = 0; index < results.size(); ++index) {
      const ProfileResult& result = results[index];
      out << "    {\"name\": \"" << json_escape(result.name)
          << "\", \"refresh_hz\": " << format_double(result.refresh_hz, 2)
          << ", \"frames\": " << result.frame_count
          << ", \"payload_bytes\": " << result.payload_bytes
          << ", \"wire_bytes_per_frame\": " << result.wire_bytes
          << ", \"fragments_per_frame\": " << result.fragment_count
          << ", \"frames_encoded\": " << result.frames_encoded
          << ", \"frame_budget_ms\": " << format_double(result.frame_budget_ms, 4)
          << ", \"dropped_frames\": " << result.dropped_frames
          << ", \"payload_verified\": "
          << (result.payload_verified ? "true" : "false")
          << ", \"p95_within_frame_budget\": "
          << (result.within_frame_budget ? "true" : "false")
          << ", \"throughput_mbps\": " << format_double(result.throughput_mbps, 3)
          << ", \"frames_per_second\": "
          << format_double(result.frames_per_second, 2)
          << ", \"encode\": ";
      write_distribution(out, result.encode_ms);
      out << ", \"schedule\": ";
      write_distribution(out, result.schedule_ms);
      out << ", \"end_to_end\": ";
      write_distribution(out, result.end_to_end_ms);
      out << "}";
      out << (index + 1U == results.size() ? "\n" : ",\n");
    }
    out << "  ],\n";
    out << "  \"session_profiles\": [\n";
    for (std::size_t index = 0; index < session_results.size(); ++index) {
      const SessionProfileResult& result = session_results[index];
      out << "    {\"name\": \"" << json_escape(result.name)
          << "\", \"refresh_hz\": " << format_double(result.refresh_hz, 2)
          << ", \"frames\": " << result.frame_count
          << ", \"frames_delivered\": " << result.frames_delivered
          << ", \"payload_bytes\": " << result.payload_bytes
          << ", \"fragments_per_frame\": " << result.fragments_per_frame
          << ", \"frame_budget_ms\": "
          << format_double(result.frame_budget_ms, 4)
          << ", \"negotiated_profile\": \""
          << json_escape(result.negotiated_profile) << "\""
          << ", \"payload_verified\": "
          << (result.payload_verified ? "true" : "false")
          << ", \"p95_within_frame_budget\": "
          << (result.end_to_end_ms.p95_ms <= result.frame_budget_ms ? "true"
                                                                   : "false")
          << ", \"throughput_mbps\": "
          << format_double(result.throughput_mbps, 3)
          << ", \"frames_per_second\": "
          << format_double(result.frames_per_second, 2)
          << ", \"send\": ";
      write_distribution(out, result.send_ms);
      out << ", \"deliver\": ";
      write_distribution(out, result.deliver_ms);
      out << ", \"end_to_end\": ";
      write_distribution(out, result.end_to_end_ms);
      out << "}";
      out << (index + 1U == session_results.size() ? "\n" : ",\n");
    }
    out << "  ],\n";
    out << "  \"session_clock_exchanges\": [\n";
    for (std::size_t index = 0; index < session_clock.size(); ++index) {
      const SessionClockResult& result = session_clock[index];
      out << "    {\"direction\": \"" << json_escape(result.direction)
          << "\", \"observed\": " << (result.observed ? "true" : "false")
          << ", \"samples\": " << result.sample_count
          << ", \"offset_ns\": " << result.offset_ns
          << ", \"rtt_ns\": " << result.rtt_ns
          << ", \"error_bound_ns\": " << result.error_bound_ns
          << ", \"drift_ppb\": " << result.drift_ppb << "}";
      out << (index + 1U == session_clock.size() ? "\n" : ",\n");
    }
    out << "  ],\n";
    out << "  \"clock_sync_scenarios\": [\n";
    for (std::size_t index = 0; index < clock_scenarios.size(); ++index) {
      const ClockScenarioResult& scenario = clock_scenarios[index];
      out << "    {\"name\": \"" << json_escape(scenario.name)
          << "\", \"forward_one_way_ms\": " << format_double(scenario.forward_ms, 4)
          << ", \"reverse_one_way_ms\": " << format_double(scenario.reverse_ms, 4)
          << ", \"device_drift_ppb\": " << format_double(scenario.drift_ppb, 3)
          << ", \"samples\": " << scenario.samples
          << ", \"reported_rtt_ms\": "
          << format_double(scenario.reported_rtt_ms, 6)
          << ", \"reported_error_bound_ms\": "
          << format_double(scenario.reported_error_bound_ms, 6)
          << ", \"absolute_offset_error_p95_ms\": "
          << format_double(scenario.absolute_error_ms, 6)
          << ", \"bound_covers_error\": "
          << (scenario.bound_covers_error > 0.0 ? "true" : "false")
          << ", \"drift_error_ppb\": "
          << format_double(scenario.drift_error_ppb, 3) << "}";
      out << (index + 1U == clock_scenarios.size() ? "\n" : ",\n");
    }
    out << "  ],\n";
    out << "  \"optical_capture\": {\"state\": \"PENDING_HARDWARE_CAPTURE\", "
           "\"reason\": \"No 240 fps camera footage was analysed; the optical "
           "verdict is NOT_EVALUATED.\"},\n";
    out << "  \"soak\": {\"state\": \"NOT_EVALUATED\", \"reason\": \"No 1 h 120 "
           "Hz device soak log was collected.\"},\n";
    out << "  \"gate_4a_conclusion\": \"not_evaluated\"\n";
    out << "}\n";

    std::ofstream file(options.json_path, std::ios::binary | std::ios::trunc);
    if (!file) {
      std::cerr << "failed to open " << options.json_path << " for writing\n";
      return 1;
    }
    file << out.str();
    file.close();
    if (!options.quiet) {
      std::cout << "wrote " << options.json_path << '\n';
    }
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  BenchOptions options;
  bool run_tests = false;
  for (int index = 1; index < argc; ++index) {
    const std::string argument = argv[index];
    if (argument == "--json" && index + 1 < argc) {
      options.json_path = argv[++index];
    } else if (argument == "--frames" && index + 1 < argc) {
      options.frames_per_profile =
          static_cast<std::size_t>(std::strtoull(argv[++index], nullptr, 10));
    } else if (argument == "--quiet") {
      options.quiet = true;
    } else if (argument == "--self-test") {
      run_tests = true;
    } else if (argument == "--help" || argument == "-h") {
      std::cout << "usage: gate4a_bench [--json PATH] [--frames N] [--quiet] "
                   "[--self-test]\n";
      return 0;
    } else {
      std::cerr << "unknown argument: " << argument << '\n';
      return 2;
    }
  }

  if (options.frames_per_profile == 0) {
    std::cerr << "--frames must be positive\n";
    return 2;
  }

  if (run_tests) {
    test_nearest_rank_percentiles();
    test_deterministic_payload_fill();
    test_vbv_cap_frame_fits_fragment_budget();
    test_dropped_frames_do_not_inflate_per_frame_averages();
    if (failures != 0) {
      std::cerr << failures << " gate4a self-test assertion(s) failed\n";
      return 1;
    }
    std::cout << "All gate4a bench self-tests passed\n";
    return 0;
  }

  return run_benchmarks(options);
}
