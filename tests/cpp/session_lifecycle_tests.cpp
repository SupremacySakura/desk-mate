#include "session_test_support.hpp"

namespace {
using namespace deskmate::test_session;

void test_four_timestamp_clock_estimator_reports_offset_rtt_drift_and_bound() {
  ClockSyncEstimator estimator;
  CHECK(estimator.observe(
      ClockSample{1'000, 2'100, 2'600, 1'700}));
  CHECK(estimator.estimate().has_value());
  ClockEstimate estimate = *estimator.estimate();
  CHECK_EQ(estimate.offset_ns, 1'000);
  CHECK_EQ(estimate.rtt_ns, 200U);
  CHECK_EQ(estimate.error_bound_ns, 100U);
  CHECK_EQ(estimate.drift_ppb, 0);
  CHECK_EQ(estimate.sample_count, 1U);

  CHECK(estimator.observe(ClockSample{
      1'000'001'000, 1'000'003'100, 1'000'003'600, 1'000'001'700}));
  estimate = *estimator.estimate();
  CHECK_EQ(estimate.offset_ns, 2'000);
  CHECK_EQ(estimate.rtt_ns, 200U);
  CHECK_EQ(estimate.error_bound_ns, 100U);
  CHECK_EQ(estimate.drift_ppb, 1'000);
  CHECK_EQ(estimate.sample_count, 2U);

  CHECK(!estimator.observe(ClockSample{100, 200, 150, 300}));
  const auto encoded = deskmate::protocol::encode_clock_message(
      ClockMessage{ClockMessageKind::Response, 1, 2, 3});
  CHECK(encoded);
  CHECK_EQ(encoded.value().size(), 28U);
  const auto decoded =
      deskmate::protocol::decode_clock_message(encoded.value());
  CHECK(decoded);
  CHECK(decoded.value().kind == ClockMessageKind::Response);
  CHECK_EQ(decoded.value().t0_ns, 1U);
  CHECK_EQ(decoded.value().t1_ns, 2U);
  CHECK_EQ(decoded.value().t2_ns, 3U);
}

// The clock estimator used to rely on __int128; it now runs portable 128-bit
// limb arithmetic. These cases pin the exact values at the boundaries where
// 64-bit math would overflow or silently lose precision.

void test_clock_estimator_wide_arithmetic_boundaries() {
  const std::uint64_t kU64Max = std::numeric_limits<std::uint64_t>::max();
  const std::int64_t kI64Max = std::numeric_limits<std::int64_t>::max();
  const std::int64_t kI64Min = std::numeric_limits<std::int64_t>::min();

  // Large 64-bit host/device timestamps stay exact.
  {
    ClockSyncEstimator estimator;
    CHECK(estimator.observe(
        ClockSample{kU64Max - 1000, kU64Max - 500, kU64Max - 400, kU64Max - 200}));
    CHECK_EQ(estimator.estimate()->offset_ns, 150);
  }

  // Negative offsets survive the widening.
  {
    ClockSyncEstimator estimator;
    CHECK(estimator.observe(ClockSample{1000, 500, 600, 1100}));
    CHECK_EQ(estimator.estimate()->offset_ns, -500);
  }

  // Offset clamps to INT64_MAX / INT64_MIN instead of wrapping.
  {
    ClockSyncEstimator estimator;
    CHECK(estimator.observe(ClockSample{0, kU64Max, kU64Max, kU64Max}));
    CHECK_EQ(estimator.estimate()->offset_ns, kI64Max);
  }
  {
    ClockSyncEstimator estimator;
    CHECK(estimator.observe(ClockSample{kU64Max, 0, 0, kU64Max}));
    CHECK_EQ(estimator.estimate()->offset_ns, kI64Min);
  }

  // drift_ppb computes `offset_delta * 1e9 / elapsed_host`. The helpers below
  // build a first sample with offset `delta` at midpoint 1 and a second sample
  // with offset 0 at midpoint `midpoint`, so the expected drift is exactly
  // `-delta * 1e9 / (midpoint - 1)`.
  const auto expect_drift = [](std::int64_t delta, std::uint64_t midpoint,
                               std::int64_t expected) {
    ClockSyncEstimator estimator;
    const std::uint64_t t1 = static_cast<std::uint64_t>(delta) + 1;
    CHECK(estimator.observe(ClockSample{0, t1, t1, 2}));
    CHECK_EQ(estimator.estimate()->offset_ns, delta);
    CHECK(estimator.observe(
        ClockSample{midpoint - 1, midpoint, midpoint, midpoint + 1}));
    CHECK_EQ(estimator.estimate()->offset_ns, 0);
    CHECK_EQ(estimator.estimate()->drift_ppb, expected);
  };

  // Small delta over a large span: exact division.
  expect_drift(1'000, 1'000'000'001ULL, -1'000);
  expect_drift(1'000'000'000LL, 1'000'000'001ULL, -1'000'000'000LL);
  // delta * 1e9 already exceeds 64 bits here (2^40 * 1e9 ~ 2^70).
  expect_drift(1'099'511'627'776LL, 1'073'741'825ULL, -1'024'000'000'000LL);
  // delta * 1e9 needs ~92 bits: only a real 128-bit product stays exact.
  expect_drift(4'611'686'018'427'387'904LL, 1'073'741'825ULL,
               -4'294'967'296'000'000'000LL);

  // A saturated offset delta over a tiny span clamps instead of wrapping.
  {
    ClockSyncEstimator estimator;
    CHECK(estimator.observe(ClockSample{0, kU64Max - 1, kU64Max - 1, 2}));
    CHECK_EQ(estimator.estimate()->offset_ns, kI64Max);
    CHECK(estimator.observe(ClockSample{10, 10, 10, 10}));
    CHECK_EQ(estimator.estimate()->drift_ppb, kI64Min);
  }
  {
    ClockSyncEstimator estimator;
    CHECK(estimator.observe(ClockSample{0, kU64Max - 1, kU64Max - 1, 2}));
    CHECK_EQ(estimator.estimate()->offset_ns, kI64Max);
    CHECK(estimator.observe(ClockSample{10, 9, 9, 10}));
    CHECK_EQ(estimator.estimate()->drift_ppb, kI64Min);
  }
  // Exact INT64_MIN offset boundary (no signed negation UB under UBSan).
  {
    ClockSyncEstimator estimator;
    const std::uint64_t kExactMinBase =
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) +
        1ULL;
    CHECK(estimator.observe(ClockSample{kExactMinBase, 0, 0, kExactMinBase}));
    CHECK_EQ(estimator.estimate()->offset_ns, kI64Min);
  }
}

void test_clock_exchange_over_session_messages_produces_estimate() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const std::size_t before = pair.host_to_device.bytes().size();

  CHECK_EQ(pair.host.request_clock_sync(), SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();

  CHECK(pair.host.clock_estimate().has_value());
  CHECK_EQ(pair.host.clock_estimate()->offset_ns, 0);
  CHECK_EQ(pair.host.clock_estimate()->rtt_ns, 0U);
  CHECK_EQ(pair.host.clock_estimate()->sample_count, 1U);

  std::size_t offset = before;
  std::size_t clock_packets = 0;
  while (offset + deskmate::protocol::kWireHeaderSize <=
         pair.host_to_device.bytes().size()) {
    const auto header = deskmate::protocol::decode_header(
        std::span<const std::uint8_t>(pair.host_to_device.bytes()).subspan(offset));
    CHECK(header);
    offset += deskmate::protocol::kWireHeaderSize + header.value().payload_len;
    if (header.value().type ==
        static_cast<std::uint8_t>(deskmate::protocol::MessageType::Clock)) {
      ++clock_packets;
    }
  }
  CHECK_EQ(clock_packets, 1U);

  offset = 0;
  std::size_t device_clock_packets = 0;
  while (offset + deskmate::protocol::kWireHeaderSize <=
         pair.device_to_host.bytes().size()) {
    const auto header = deskmate::protocol::decode_header(
        std::span<const std::uint8_t>(pair.device_to_host.bytes()).subspan(offset));
    CHECK(header);
    offset += deskmate::protocol::kWireHeaderSize + header.value().payload_len;
    if (header.value().type ==
        static_cast<std::uint8_t>(deskmate::protocol::MessageType::Clock)) {
      ++device_clock_packets;
    }
  }
  CHECK_EQ(device_clock_packets, 1U);
}

void test_device_initiated_clock_sync_reports_rtt() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  CHECK_EQ(pair.device.request_clock_sync(), SessionCommandStatus::Ok);
  pair.device.pump();
  pair.clock.advance_ns(500'000ULL);
  pair.host.pump();
  pair.clock.advance_ns(700'000ULL);
  pair.device.pump();

  CHECK(pair.device.clock_estimate().has_value());
  CHECK_EQ(pair.device.clock_estimate()->rtt_ns, 1'200'000ULL);
  CHECK_EQ(pair.device.clock_estimate()->sample_count, 1U);
}

void test_lock_and_unlock_publish_distinct_states_and_require_resume() {
  RecordingHostBoundary host_boundary;
  SessionPair pair(default_host_config(), default_device_config(), nullptr,
                   &host_boundary);
  drive_to_streaming_with_first_idr(pair);

  CHECK_EQ(pair.host.handle_host_event(HostEvent::ScreenLocked),
           SessionCommandStatus::Ok);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.host.video_state()),
           static_cast<int>(HostVideoState::ScreenLocked));
  CHECK_EQ(static_cast<int>(pair.host.input_state()),
           static_cast<int>(HostInputState::ScreenLocked));
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
  CHECK(pair.host.extended_display_present());

  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK(pair.host.pause_acknowledged());

  CHECK_EQ(pair.host.handle_host_event(HostEvent::ScreenUnlocked),
           SessionCommandStatus::Ok);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.host.video_state()),
           static_cast<int>(HostVideoState::AwaitingResume));
  CHECK_EQ(static_cast<int>(pair.host.input_state()),
           static_cast<int>(HostInputState::AwaitingResume));
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x20}, 20, false),
           VideoSendStatus::Paused);

  const StreamProfile profile{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  CHECK_EQ(pair.host.resume(profile, 2, 0x11112222),
           SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x24}, 24, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(static_cast<int>(pair.host.video_state()),
           static_cast<int>(HostVideoState::Active));
  CHECK_EQ(static_cast<int>(pair.host.input_state()),
           static_cast<int>(HostInputState::Active));
}

void test_lock_during_handshake_stays_paused_and_blocks_resume() {
  RecordingHostBoundary host_boundary;
  SessionPair pair(default_host_config(), default_device_config(), nullptr,
                   &host_boundary);
  drive_to_host_awaiting_committed(pair);

  CHECK_EQ(pair.host.handle_host_event(HostEvent::ScreenLocked),
           SessionCommandStatus::Ok);
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);

  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.host.video_state()),
           static_cast<int>(HostVideoState::ScreenLocked));
  CHECK_EQ(static_cast<int>(pair.host.input_state()),
           static_cast<int>(HostInputState::ScreenLocked));
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);

  // The Device must observe the Pause instead of failing the fresh session.
  pair.device.pump();
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));

  const StreamProfile profile{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  CHECK_EQ(pair.host.resume(profile, 2, 0x10101010),
           SessionCommandStatus::DisplayUnavailable);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);

  CHECK_EQ(pair.host.handle_host_event(HostEvent::ScreenUnlocked),
           SessionCommandStatus::Ok);
  CHECK_EQ(pair.host.resume(profile, 2, 0x10101010),
           SessionCommandStatus::Ok);
}

void test_lock_during_reconfiguration_keeps_old_stream_and_pauses() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};

  CHECK_EQ(pair.host.reconfigure(replacement, 2, 0x60000003),
           SessionCommandStatus::Ok);
  CHECK_EQ(pair.host.handle_host_event(HostEvent::ScreenLocked),
           SessionCommandStatus::Ok);
  CHECK(!pair.host.capture_encoding_intent());
  CHECK(!pair.host.input_injection_intent());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));

  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));
  CHECK(pair.host.negotiated_stream().has_value());
  CHECK(pair.device.negotiated_stream().has_value());
  CHECK(*pair.host.negotiated_stream() == old_stream);
  CHECK(*pair.device.negotiated_stream() == old_stream);
  CHECK(!pair.host.capture_encoding_intent());
  CHECK(!pair.host.input_injection_intent());
}

void test_lock_after_candidate_idr_waits_for_reconfiguration_verdict() {
  RecordingHostBoundary host_boundary;
  SessionPair pair(default_host_config(), default_device_config(), nullptr,
                   &host_boundary);
  drive_to_streaming_with_first_idr(pair);
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};

  drive_to_reconfiguration_pending_idr(pair, replacement, 2, 0x60000008);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x67}, 67, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));

  CHECK_EQ(pair.host.handle_host_event(HostEvent::ScreenLocked),
           SessionCommandStatus::Ok);
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
  CHECK_EQ(static_cast<int>(pair.host.video_state()),
           static_cast<int>(HostVideoState::ScreenLocked));

  pair.device.pump();
  pair.host.pump();
  pair.device.pump();

  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));
  CHECK(pair.host.negotiated_stream().has_value());
  CHECK(pair.device.negotiated_stream().has_value());
  CHECK_EQ(pair.host.negotiated_stream()->video_stream_id, 0x60000008U);
  CHECK_EQ(pair.device.negotiated_stream()->video_stream_id, 0x60000008U);
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
}

void test_lock_after_candidate_idr_started_preserves_it_until_final_ack() {
  HostSessionConfig host_config = default_host_config();
  host_config.limits.video_fragment_payload = 32;
  host_config.scheduler.max_video_urbs = 2;
  RecordingHostBoundary host_boundary;
  SessionPair pair(host_config, default_device_config(), nullptr,
                   &host_boundary);
  drive_to_streaming_with_first_idr(pair);
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateStreamId = 0x6000000C;

  drive_to_reconfiguration_pending_idr(pair, replacement, 2,
                                       kCandidateStreamId);
  pair.host_to_device.set_write_chunk_size(16);
  pair.host_to_device.writes_until_block = 1;
  const std::vector<std::uint8_t> candidate_payload(80, 0x42);
  CHECK_EQ(pair.host.send_video_frame(candidate_payload, 70, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));

  CHECK_EQ(pair.host.handle_host_event(HostEvent::ScreenLocked),
           SessionCommandStatus::Ok);
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
  CHECK_EQ(static_cast<int>(pair.host.video_state()),
           static_cast<int>(HostVideoState::ScreenLocked));
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));

  pair.host_to_device.writes_until_block =
      std::numeric_limits<std::size_t>::max();
  pair.host_to_device.set_write_chunk_size(1024);
  for (int cycle = 0; cycle < 6; ++cycle) {
    pair.host.pump();
    pair.device.pump();
    pair.host.pump();
  }

  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(pair.host.negotiated_stream()->video_stream_id,
           kCandidateStreamId);
  CHECK_EQ(pair.device.negotiated_stream()->video_stream_id,
           kCandidateStreamId);
  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.video_stream_id, kCandidateStreamId);
  CHECK_EQ(frames[0].payload, candidate_payload);
}

void test_lock_before_candidate_idr_starts_aborts_reconfiguration() {
  HostSessionConfig host_config = default_host_config();
  host_config.limits.video_fragment_payload = 32;
  RecordingHostBoundary host_boundary;
  SessionPair pair(host_config, default_device_config(), nullptr,
                   &host_boundary);
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateStreamId = 0x6000000D;

  drive_to_reconfiguration_pending_idr(pair, replacement, 2,
                                       kCandidateStreamId);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>(80, 0x43), 71,
                                      true),
           VideoSendStatus::Sent);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));

  CHECK_EQ(pair.host.handle_host_event(HostEvent::ScreenLocked),
           SessionCommandStatus::Ok);
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::Failed));

  for (int cycle = 0; cycle < 3; ++cycle) {
    pair.host.pump();
    pair.device.pump();
  }
  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));
  CHECK(*pair.host.negotiated_stream() == old_stream);
  CHECK(*pair.device.negotiated_stream() == old_stream);
  CHECK_EQ(count_video_packets_for_stream(pair.host_to_device,
                                          kCandidateStreamId),
           0U);
}

void test_display_error_before_candidate_idr_keeps_both_ends_paused() {
  RecordingHostBoundary host_boundary;
  SessionPair pair(default_host_config(), default_device_config(), nullptr,
                   &host_boundary);
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateStreamId = 0x60000011;

  drive_to_reconfiguration_pending_idr(pair, replacement, 2,
                                       kCandidateStreamId);
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::AwaitingFirstIdr));

  CHECK_EQ(pair.host.handle_host_event(HostEvent::DisplayError),
           SessionCommandStatus::Ok);
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
  CHECK_EQ(static_cast<int>(pair.host.video_state()),
           static_cast<int>(HostVideoState::DisplayError));

  for (int cycle = 0; cycle < 4; ++cycle) {
    pair.host.pump();
    pair.device.pump();
  }

  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK(!pair.host.failure().has_value());
  CHECK(!pair.device.failure().has_value());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));
  CHECK(*pair.host.negotiated_stream() == old_stream);
  CHECK(*pair.device.negotiated_stream() == old_stream);
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
}

void test_display_error_after_candidate_idr_started_preserves_it() {
  HostSessionConfig host_config = default_host_config();
  host_config.limits.video_fragment_payload = 32;
  RecordingHostBoundary host_boundary;
  SessionPair pair(host_config, default_device_config(), nullptr,
                   &host_boundary);
  drive_to_streaming_with_first_idr(pair);
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateStreamId = 0x60000010;

  drive_to_reconfiguration_pending_idr(pair, replacement, 2,
                                       kCandidateStreamId);
  pair.host_to_device.set_write_chunk_size(16);
  pair.host_to_device.writes_until_block = 1;
  const std::vector<std::uint8_t> candidate_payload(80, 0x46);
  CHECK_EQ(pair.host.send_video_frame(candidate_payload, 74, true),
           VideoSendStatus::Sent);
  pair.host.pump();

  CHECK_EQ(pair.host.handle_host_event(HostEvent::DisplayError),
           SessionCommandStatus::Ok);
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK_EQ(static_cast<int>(pair.host.video_state()),
           static_cast<int>(HostVideoState::DisplayError));
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));

  pair.host_to_device.writes_until_block =
      std::numeric_limits<std::size_t>::max();
  pair.host_to_device.set_write_chunk_size(1024);
  for (int cycle = 0; cycle < 6; ++cycle) {
    pair.host.pump();
    pair.device.pump();
    pair.host.pump();
  }

  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(pair.host.negotiated_stream()->video_stream_id,
           kCandidateStreamId);
  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].payload, candidate_payload);
}

void test_rollback_discards_active_candidate_packet_before_old_stream() {
  HostSessionConfig host_config = default_host_config();
  host_config.limits.video_fragment_payload = 32;
  SessionPair pair(host_config, default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateStreamId = 0x6000000E;

  drive_to_reconfiguration_pending_idr(pair, replacement, 2,
                                       kCandidateStreamId);
  pair.host_to_device.set_write_chunk_size(16);
  pair.host_to_device.writes_until_block = 1;
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>(64, 0x44), 72,
                                      true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingFirstIdr));

  pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
  pair.device.pump();
  pair.host.pump();
  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(*pair.host.negotiated_stream() == old_stream);

  pair.host_to_device.writes_until_block =
      std::numeric_limits<std::size_t>::max();
  pair.host_to_device.set_write_chunk_size(1024);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x45}, 73, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();

  CHECK(!pair.device.is_terminal());
  CHECK(!pair.device.failure().has_value());
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.video_stream_id, old_stream.video_stream_id);
  CHECK_EQ(frames[0].payload, std::vector<std::uint8_t>({0x45}));
}

void test_rollback_waits_for_old_stream_keyframe_before_p_frames() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateStreamId = 0x6000000F;

  drive_to_reconfiguration_pending_idr(pair, replacement, 2,
                                       kCandidateStreamId);
  pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(*pair.device.negotiated_stream() == old_stream);

  append_video(pair.host_to_device, 0x88888888,
               old_stream.video_stream_id, 500, {0x50}, 0);
  pair.device.pump();
  CHECK(pair.device.take_video_frames().empty());
  CHECK(!pair.device.is_terminal());

  append_video(pair.host_to_device, 0x88888888,
               old_stream.video_stream_id, 501, {0x51},
               deskmate::protocol::kFlagKeyFrame);
  pair.device.pump();
  auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].payload, std::vector<std::uint8_t>({0x51}));

  append_video(pair.host_to_device, 0x88888888,
               old_stream.video_stream_id, 502, {0x52}, 0);
  pair.device.pump();
  frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].payload, std::vector<std::uint8_t>({0x52}));
}

void test_screen_recording_and_accessibility_revocations_degrade_independently() {
  RecordingHostBoundary host_boundary;
  SessionPair pair(default_host_config(), default_device_config(), nullptr,
                   &host_boundary);
  drive_to_streaming_with_first_idr(pair);

  CHECK_EQ(pair.host.handle_host_event(
               HostEvent::AccessibilityPermissionRevoked),
           SessionCommandStatus::Ok);
  CHECK_EQ(static_cast<int>(pair.host.video_state()),
           static_cast<int>(HostVideoState::Active));
  CHECK_EQ(static_cast<int>(pair.host.input_state()),
           static_cast<int>(HostInputState::AccessibilityPermissionRevoked));
  CHECK(host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x21}, 21, false),
           VideoSendStatus::Sent);

  CHECK_EQ(pair.host.handle_host_event(
               HostEvent::ScreenRecordingPermissionRevoked),
           SessionCommandStatus::Ok);
  CHECK_EQ(static_cast<int>(pair.host.video_state()),
           static_cast<int>(HostVideoState::RecordingPermissionRevoked));
  CHECK_EQ(static_cast<int>(pair.host.input_state()),
           static_cast<int>(HostInputState::AccessibilityPermissionRevoked));
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x22}, 22, false),
           VideoSendStatus::VideoUnavailable);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
}

void test_display_error_is_a_control_preserving_degraded_state() {
  RecordingHostBoundary host_boundary;
  SessionPair pair(default_host_config(), default_device_config(), nullptr,
                   &host_boundary);
  drive_to_streaming_with_first_idr(pair);

  CHECK_EQ(pair.host.handle_host_event(HostEvent::DisplayError),
           SessionCommandStatus::Ok);
  CHECK_EQ(static_cast<int>(pair.host.video_state()),
           static_cast<int>(HostVideoState::DisplayError));
  CHECK_EQ(static_cast<int>(pair.host.input_state()),
           static_cast<int>(HostInputState::DisplayError));
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
  CHECK(!pair.host.extended_display_present());
  CHECK_EQ(host_boundary.display_destroy_calls, 1);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK(!pair.host.is_terminal());
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x23}, 23, false),
           VideoSendStatus::VideoUnavailable);

  CHECK_EQ(pair.host.handle_host_event(HostEvent::DisplayError),
           SessionCommandStatus::Duplicate);
  CHECK_EQ(host_boundary.display_destroy_calls, 1);
}

void test_pause_grace_timeout_destroys_display_once() {
  RecordingHostBoundary host_boundary;
  SessionPair pair(default_host_config(), default_device_config(), nullptr,
                   &host_boundary);
  drive_to_streaming_with_first_idr(pair);
  CHECK_EQ(pair.host.pause(), SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(host_boundary.display_destroy_calls, 0);

  for (std::uint64_t second = 0; second < 30; ++second) {
    pair.clock.advance_ns(deskmate::protocol::kHeartbeatIntervalNs);
    pair.device.pump();
    pair.host.pump();
    if (pair.host.is_terminal()) {
      break;
    }
  }
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::PauseGraceExpired));
  CHECK_EQ(host_boundary.display_destroy_calls, 1);
  CHECK(!pair.host.extended_display_present());
  pair.host.pump();
  CHECK_EQ(host_boundary.display_destroy_calls, 1);
}

void test_pause_grace_timeout_must_be_between_thirty_and_sixty_seconds() {
  {
    SessionPair pair(default_host_config(), default_device_config());
    pair.host.start();
    CHECK(!pair.host.is_terminal());
  }
  {
    HostSessionConfig config = default_host_config();
    config.limits.pause_grace_timeout_ns =
        deskmate::protocol::kMinPauseGraceTimeoutNs - 1;
    SessionPair pair(config, default_device_config());
    pair.host.start();
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Failed));
    CHECK_EQ(static_cast<int>(*pair.host.failure()),
             static_cast<int>(SessionFailure::InvalidConfiguration));
  }
  {
    HostSessionConfig config = default_host_config();
    config.limits.pause_grace_timeout_ns =
        deskmate::protocol::kMaxPauseGraceTimeoutNs;
    SessionPair pair(config, default_device_config());
    pair.host.start();
    CHECK(!pair.host.is_terminal());
  }
}

void test_surface_lease_tracks_generation_references_and_destruction() {
  RecordingSurfaceOps ops;
  SurfaceOwner owner(&ops);
  const std::uint64_t generation = owner.attach();
  CHECK(generation != 0);
  CHECK(owner.available());
  CHECK_EQ(owner.generation(), generation);

  auto lease = owner.acquire();
  CHECK(lease.has_value());
  CHECK_EQ(lease->generation(), generation);
  CHECK(lease->can_render());
  CHECK_EQ(owner.reference_count(), 1U);
  CHECK_EQ(ops.add_calls, 1);

  owner.invalidate();
  CHECK(!owner.available());
  CHECK(!lease->can_render());
  CHECK(!owner.acquire().has_value());
  CHECK_EQ(owner.reference_count(), 1U);

  lease->release();
  lease->release();
  CHECK_EQ(owner.reference_count(), 0U);
  CHECK_EQ(ops.remove_calls, 1);

  const std::uint64_t next_generation = owner.attach();
  CHECK(next_generation > generation);
  auto next_lease = owner.acquire();
  CHECK(next_lease.has_value());
  CHECK(next_lease->can_render());
  CHECK_EQ(owner.reference_count(), 1U);
  next_lease->release();
  CHECK_EQ(ops.add_calls, 2);
  CHECK_EQ(ops.remove_calls, 2);
}

void test_surface_lease_outlives_owner_with_shared_reference_ops() {
  auto ops = std::make_shared<RecordingSurfaceOps>();
  std::optional<SurfaceLease> lease;
  {
    SurfaceOwner owner(ops);
    const std::uint64_t generation = owner.attach();
    CHECK(generation != 0);
    lease = owner.acquire();
    CHECK(lease.has_value());
    CHECK(lease->can_render());
    CHECK_EQ(ops->add_calls, 1);
  }

  CHECK(!lease->can_render());
  CHECK(lease->holds_reference());
  lease->release();
  CHECK_EQ(ops->remove_calls, 1);
  CHECK(!lease->holds_reference());
}

void test_surface_lease_invalidates_raw_ops_when_owner_is_destroyed() {
  RecordingSurfaceOps ops;
  std::optional<SurfaceLease> lease;
  {
    SurfaceOwner owner(&ops);
    const std::uint64_t generation = owner.attach();
    CHECK(generation != 0);
    lease = owner.acquire();
    CHECK(lease.has_value());
    CHECK(lease->can_render());
  }

  CHECK(!lease->can_render());
  // C ABI SurfaceLease keeps its Rust handle reference until release(); owner teardown invalidates rendering.
  CHECK(lease->holds_reference());
  lease->release();
  CHECK(!lease->holds_reference());
  CHECK_EQ(ops.add_calls, 1);
  CHECK_EQ(ops.remove_calls, 1);
  lease->release();
  CHECK_EQ(ops.remove_calls, 1);
}

void test_borrowed_accessory_fd_never_closes_on_destruction() {
  {
    BorrowedAccessoryFd owner(9);
    CHECK(owner.valid());
    CHECK_EQ(owner.borrow_fd(), 9);
    BorrowedAccessoryFd moved(std::move(owner));
    CHECK(!owner.valid());
    CHECK(moved.valid());
    CHECK_EQ(moved.borrow_fd(), 9);
    moved.invalidate();
    CHECK(!moved.valid());
    CHECK_EQ(moved.borrow_fd(), -1);
  }
}

void test_input_payload_round_trips_and_rejects_malformed_bodies() {
  InputEvent event;
  event.kind = InputKind::TouchMove;
  event.pointer_id = 2;
  event.flags = deskmate::protocol::kInputFlagPrimaryButton;
  event.x = 0.25F;
  event.y = 0.75F;
  event.dx = -0.5F;
  event.dy = 1.5F;

  const auto encoded = deskmate::protocol::encode_input_payload(event);
  CHECK(encoded);
  CHECK_EQ(encoded.value().size(), 28U);
  const auto decoded = deskmate::protocol::decode_input_payload(encoded.value());
  CHECK(decoded);
  CHECK_EQ(static_cast<int>(decoded.value().kind),
           static_cast<int>(InputKind::TouchMove));
  CHECK_EQ(decoded.value().pointer_id, 2U);
  CHECK_EQ(decoded.value().flags,
           deskmate::protocol::kInputFlagPrimaryButton);
  CHECK(decoded.value().x == 0.25F);
  CHECK(decoded.value().y == 0.75F);
  CHECK(decoded.value().dx == -0.5F);
  CHECK(decoded.value().dy == 1.5F);

  CHECK(!deskmate::protocol::decode_input_payload(
      std::span<const std::uint8_t>(encoded.value()).first(27)));

  auto bad_reserved = encoded.value();
  bad_reserved[24] = 1;
  CHECK(!deskmate::protocol::decode_input_payload(bad_reserved));

  auto bad_kind = encoded.value();
  bad_kind[0] = 0x7F;
  CHECK(!deskmate::protocol::decode_input_payload(bad_kind));

  InputEvent nan_event;
  nan_event.kind = InputKind::TouchDown;
  nan_event.x = std::numeric_limits<float>::quiet_NaN();
  CHECK(!deskmate::protocol::encode_input_payload(nan_event));

  InputEvent key_without_code;
  key_without_code.kind = InputKind::Key;
  CHECK(!deskmate::protocol::encode_input_payload(key_without_code));
}

void test_device_input_reaches_host_only_while_streaming_and_permitted() {
  RecordingBoundary boundary;
  SessionPair pair(default_host_config(), default_device_config(), &boundary);
  pair.start();

  InputEvent early;
  early.kind = InputKind::TouchDown;
  CHECK_EQ(static_cast<int>(pair.device.send_input(early)),
           static_cast<int>(SessionCommandStatus::InvalidState));

  drive_to_streaming_with_first_idr(pair);
  CHECK(pair.host.input_injection_intent());

  InputEvent down;
  down.kind = InputKind::TouchDown;
  down.pointer_id = 1;
  down.flags = deskmate::protocol::kInputFlagPrimaryButton;
  down.x = 0.4F;
  down.y = 0.6F;
  CHECK_EQ(static_cast<int>(pair.device.send_input(down)),
           static_cast<int>(SessionCommandStatus::Ok));
  pair.device.pump();
  pair.host.pump();

  const auto events = pair.host.take_input_events();
  CHECK_EQ(events.size(), 1U);
  CHECK_EQ(static_cast<int>(events[0].kind),
           static_cast<int>(InputKind::TouchDown));
  CHECK_EQ(events[0].pointer_id, 1U);
  CHECK(events[0].x == 0.4F);
  CHECK(events[0].y == 0.6F);
  CHECK(pair.host.take_input_events().empty());

  CHECK_EQ(static_cast<int>(pair.host.handle_host_event(HostEvent::ScreenLocked)),
           static_cast<int>(SessionCommandStatus::Ok));
  CHECK(!pair.host.input_injection_intent());
  pair.host.pump();
  pair.device.pump();
  // Locking pauses the stream, so the Device refuses new input outright.
  CHECK_EQ(static_cast<int>(pair.device.send_input(down)),
           static_cast<int>(SessionCommandStatus::InvalidState));
  pair.device.pump();
  pair.host.pump();
  CHECK(pair.host.take_input_events().empty());
}

void test_input_from_a_stale_stream_generation_is_dropped() {
  RecordingBoundary boundary;
  SessionPair pair(default_host_config(), default_device_config(), &boundary);
  pair.start();
  drive_to_streaming_with_first_idr(pair);

  const auto negotiated = pair.device.negotiated_stream();
  CHECK(negotiated.has_value());
  deskmate::protocol::InputEvent event;
  event.kind = InputKind::Scroll;
  event.dx = 0.0F;
  event.dy = -0.1F;
  const auto payload = deskmate::protocol::encode_input_payload(event);
  CHECK(payload);

  deskmate::protocol::Packet packet;
  packet.header.type = static_cast<std::uint8_t>(
      deskmate::protocol::MessageType::Input);
  packet.header.session_nonce = negotiated->video_stream_id == 0
                                    ? 1U
                                    : pair.device.session_nonce();
  packet.header.video_stream_id = negotiated->video_stream_id + 1U;
  packet.header.seq = 1;
  packet.header.payload_len = static_cast<std::uint32_t>(payload.value().size());
  packet.payload = payload.value();
  const auto encoded = deskmate::protocol::encode_packet(packet);
  CHECK(encoded);
  pair.device_to_host.append(encoded.value());
  pair.host.pump();
  CHECK(pair.host.take_input_events().empty());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
}

void test_device_stops_output_after_surface_destroy_and_uses_new_generation() {
  RecordingSurfaceOps ops;
  SurfaceOwner surface(&ops);
  RecordingBoundary boundary;
  SessionPair pair(default_host_config(), default_device_config(), &boundary,
                   nullptr, &surface);
  const std::uint64_t first_generation = pair.device.attach_surface();
  CHECK(first_generation != 0);
  drive_to_streaming_with_first_idr(pair);
  CHECK(pair.device.surface_available());

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x31}, 31, false),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].surface_generation, first_generation);

  pair.device.invalidate_surface();
  CHECK(!surface.available());
  CHECK(!pair.device.surface_available());
  CHECK(pair.device.take_video_frames().empty());
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x32}, 32, false),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK(pair.device.take_video_frames().empty());
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));

  const std::uint64_t second_generation = pair.device.attach_surface();
  CHECK(second_generation > first_generation);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x33}, 33, false),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].surface_generation, second_generation);
}

void test_stopping_rejects_work_then_cancels_drains_and_releases_in_order() {
  std::vector<std::string> events;
  RecordingBoundary boundary;
  RecordingHostBoundary host_boundary;
  boundary.events = &events;
  host_boundary.events = &events;
  SessionPair pair(default_host_config(), default_device_config(), &boundary,
                   &host_boundary, nullptr, &events);
  drive_to_streaming_with_first_idr(pair);
  events.clear();

  pair.host.request_stop();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Stopping));
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x40}, 40, false),
           VideoSendStatus::Stopping);
  CHECK_EQ(pair.host.pause(), SessionCommandStatus::InvalidState);
  CHECK_EQ(events,
           std::vector<std::string>({"host.capture_off", "host.input_off",
                                     "host.io.cancel"}));

  pair.host.complete_stop();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Stopped));
  CHECK(pair.host.is_terminal());
  CHECK_EQ(events,
           std::vector<std::string>({"host.capture_off", "host.input_off",
                                     "host.io.cancel", "host.drain",
                                     "host.destroy"}));
  pair.host.complete_stop();
  CHECK_EQ(host_boundary.drain_calls, 1);
  CHECK_EQ(host_boundary.display_destroy_calls, 1);

  pair.device.request_stop();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Stopping));
  pair.device.complete_stop();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Stopped));
  CHECK_EQ(boundary.drain_calls, 1);
  CHECK_EQ(boundary.release_calls, 1);
  CHECK_EQ(boundary.released_config_id, 1U);
  CHECK_EQ(boundary.released_stream_id, 0x77777777U);
  pair.device.complete_stop();
  CHECK_EQ(boundary.release_calls, 1);
}

void test_stopping_discards_inflight_video_work_without_waiting() {
  std::vector<std::string> events;
  RecordingHostBoundary host_boundary;
  host_boundary.events = &events;
  SessionPair pair(default_host_config(), default_device_config(), nullptr,
                   &host_boundary, nullptr, &events);
  drive_to_streaming_with_first_idr(pair);
  events.clear();

  CHECK_EQ(pair.host.send_video_frame(
               std::vector<std::uint8_t>(64U * 1024U, 0x41), 70, false),
           VideoSendStatus::Sent);
  pair.host.pump();
  const std::size_t bytes_before_stop = pair.host_to_device.bytes().size();
  CHECK(bytes_before_stop > 0);

  pair.host.request_stop();
  pair.host.pump();
  CHECK_EQ(pair.host_to_device.bytes().size(), bytes_before_stop);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Stopping));
  CHECK_EQ(events,
           std::vector<std::string>({"host.capture_off", "host.input_off",
                                     "host.io.cancel"}));
}

void test_stopping_does_not_flush_queued_outbound_control() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  const std::size_t bytes_before =
      pair.device_to_host.bytes().size();
  pair.device_to_host.writes_until_block = 0;
  ControlMessage pause;
  pause.opcode = ControlOpcode::Pause;
  pause.config_id = 1;
  append_control(pair.host_to_device, 0x88888888, 0, 330, pause);
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(pair.device_to_host.bytes().size(), bytes_before);

  pair.device_to_host.writes_until_block =
      std::numeric_limits<std::size_t>::max();
  pair.device.request_stop();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Stopping));
  pair.device.pump();

  CHECK_EQ(pair.device_to_host.bytes().size(), bytes_before);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Stopping));
  pair.device.complete_stop();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Stopped));
}

void test_sleep_uses_stop_order_and_never_closes_borrowed_fd() {
  std::vector<std::string> events;
  RecordingBoundary boundary;
  RecordingHostBoundary host_boundary;
  boundary.events = &events;
  host_boundary.events = &events;
  SessionPair pair(default_host_config(), default_device_config(), &boundary,
                   &host_boundary, nullptr, &events);
  drive_to_streaming_with_first_idr(pair);
  BorrowedAccessoryFd fd_owner(11);
  events.clear();

  CHECK_EQ(pair.host.handle_host_event(HostEvent::WillSleep),
           SessionCommandStatus::Ok);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Stopped));
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::SystemSleep));
  CHECK_EQ(static_cast<int>(pair.host.video_state()),
           static_cast<int>(HostVideoState::Sleeping));
  CHECK_EQ(static_cast<int>(pair.host.input_state()),
           static_cast<int>(HostInputState::Sleeping));
  CHECK_EQ(host_boundary.display_destroy_calls, 1);
  CHECK_EQ(host_boundary.drain_calls, 1);
  CHECK(fd_owner.valid());
  CHECK_EQ(fd_owner.borrow_fd(), 11);
}

void test_heartbeat_timeout_releases_established_session_resources() {
  RecordingSurfaceOps ops;
  SurfaceOwner surface(&ops);
  RecordingBoundary boundary;
  RecordingHostBoundary host_boundary;
  SessionPair pair(default_host_config(), default_device_config(), &boundary,
                   &host_boundary, &surface);
  CHECK(pair.device.attach_surface() != 0);
  drive_to_streaming_with_first_idr(pair);

  pair.clock.advance_ns(deskmate::protocol::kPeerSilenceTimeoutNs);
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::HeartbeatTimeout));
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
  CHECK_EQ(host_boundary.display_destroy_calls, 1);
  CHECK_EQ(host_boundary.drain_calls, 1);

  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::HeartbeatTimeout));
  CHECK_EQ(boundary.drain_calls, 1);
  CHECK_EQ(boundary.release_calls, 1);
  CHECK(!pair.device.surface_available());
  CHECK_EQ(surface.reference_count(), 0U);
}

void test_fatal_timeout_cancels_io_before_drain_and_release() {
  std::vector<std::string> events;
  RecordingBoundary boundary;
  RecordingHostBoundary host_boundary;
  boundary.events = &events;
  host_boundary.events = &events;
  SessionPair pair(default_host_config(), default_device_config(), &boundary,
                   &host_boundary, nullptr, &events);
  drive_to_streaming_with_first_idr(pair);
  events.clear();

  pair.clock.advance_ns(deskmate::protocol::kPeerSilenceTimeoutNs);
  pair.host.pump();
  CHECK_EQ(events,
           std::vector<std::string>({"host.capture_off", "host.input_off",
                                     "host.io.cancel", "host.drain",
                                     "host.destroy"}));

  events.clear();
  pair.device.pump();
  CHECK_EQ(events,
           std::vector<std::string>({"device.io.cancel", "device.drain",
                                     "device.release"}));
}

void test_host_write_failure_uses_terminal_cleanup_and_cancels_io() {
  std::vector<std::string> events;
  RecordingHostBoundary host_boundary;
  host_boundary.events = &events;
  SessionPair pair(default_host_config(), default_device_config(), nullptr,
                   &host_boundary, nullptr, &events);
  drive_to_streaming_with_first_idr(pair);
  events.clear();

  pair.host_to_device.fail_writes = true;
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x31}, 31, false),
           VideoSendStatus::Sent);
  pair.host.pump();

  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::IoError));
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
  CHECK_EQ(host_boundary.drain_calls, 1);
  CHECK_EQ(host_boundary.display_destroy_calls, 1);
  CHECK_EQ(events,
           std::vector<std::string>({"host.capture_off", "host.input_off",
                                     "host.io.cancel", "host.drain",
                                     "host.destroy"}));
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x32}, 32, false),
           VideoSendStatus::SessionFailed);
}

void test_device_write_failure_uses_terminal_cleanup_and_cancels_io() {
  std::vector<std::string> events;
  RecordingBoundary boundary;
  boundary.events = &events;
  SessionPair pair(default_host_config(), default_device_config(), &boundary,
                   nullptr, nullptr, &events);
  drive_to_streaming_with_first_idr(pair);
  events.clear();

  pair.device_to_host.fail_writes = true;
  ControlMessage pause;
  pause.opcode = ControlOpcode::Pause;
  pause.config_id = 1;
  append_control(pair.host_to_device, 0x88888888, 0, 300, pause);
  pair.device.pump();

  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::IoError));
  CHECK_EQ(boundary.release_calls, 1);
  CHECK_EQ(boundary.drain_calls, 1);
  CHECK_EQ(events,
           std::vector<std::string>({"device.io.cancel", "device.drain",
                                     "device.release"}));
}

void test_device_replays_config_status_without_repeating_callbacks() {
  RecordingBoundary boundary;
  SessionPair pair(default_host_config(), default_device_config(), &boundary);
  drive_to_streaming_with_first_idr(pair);
  CHECK_EQ(boundary.prepare_calls, 1);
  CHECK_EQ(boundary.commit_calls, 1);
  const StreamProfile profile{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};

  ControlMessage duplicate_prepare;
  duplicate_prepare.opcode = ControlOpcode::StreamPrepare;
  duplicate_prepare.proto_rev = deskmate::protocol::kProtocolRevision;
  duplicate_prepare.config_id = 1;
  const auto profile_body =
      deskmate::protocol::encode_stream_profile(profile);
  CHECK(profile_body);
  duplicate_prepare.body = profile_body.value();
  append_control(pair.host_to_device, 0x88888888, 0, 200, duplicate_prepare);
  pair.device.pump();
  CHECK_EQ(boundary.prepare_calls, 1);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));

  ControlMessage duplicate_commit;
  duplicate_commit.opcode = ControlOpcode::StreamCommit;
  duplicate_commit.config_id = 1;
  duplicate_commit.body = {0x77, 0x77, 0x77, 0x77};
  append_control(pair.host_to_device, 0x88888888, 0x77777777, 201,
                 duplicate_commit);
  pair.device.pump();
  CHECK_EQ(boundary.commit_calls, 1);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));

  boundary.prepare_result = BoundaryResult::Failed;
  ControlMessage failed_prepare = duplicate_prepare;
  failed_prepare.config_id = 2;
  append_control(pair.host_to_device, 0x88888888, 0, 202, failed_prepare);
  pair.device.pump();
  CHECK_EQ(boundary.prepare_calls, 2);
  CHECK_EQ(boundary.discard_calls, 0);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));

  append_control(pair.host_to_device, 0x88888888, 0, 203, failed_prepare);
  pair.device.pump();
  CHECK_EQ(boundary.prepare_calls, 2);
  CHECK_EQ(boundary.discard_calls, 0);
  CHECK_EQ(boundary.rollback_calls, 0);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
}

void test_duplicate_commit_requires_matching_header_stream() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const auto count_committed = [&pair] {
    const auto controls = decode_controls(pair.device_to_host);
    return std::count_if(controls.begin(), controls.end(),
                         [](const ControlMessage& control) {
                           return control.opcode ==
                                  ControlOpcode::StreamCommitted;
                         });
  };
  const auto committed_before = count_committed();

  ControlMessage duplicate_commit;
  duplicate_commit.opcode = ControlOpcode::StreamCommit;
  duplicate_commit.config_id = 1;
  duplicate_commit.body = {0x77, 0x77, 0x77, 0x77};
  append_control(pair.host_to_device, 0x88888888, 0, 310, duplicate_commit);
  pair.device.pump();

  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::UnexpectedMessage));
  const auto controls = decode_controls(pair.device_to_host);
  CHECK_EQ(count_committed(), committed_before);
}

void test_duplicate_commit_rejects_config_generation_rollback() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  ControlMessage prepare;
  prepare.opcode = ControlOpcode::StreamPrepare;
  prepare.proto_rev = deskmate::protocol::kProtocolRevision;
  prepare.config_id = 2;
  const auto body = deskmate::protocol::encode_stream_profile(StreamProfile{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}});
  CHECK(body);
  prepare.body = body.value();
  append_control(pair.host_to_device, 0x88888888, 0, 311, prepare);
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Reconfiguring));
  const auto count_committed = [&pair] {
    const auto controls = decode_controls(pair.device_to_host);
    return std::count_if(controls.begin(), controls.end(),
                         [](const ControlMessage& control) {
                           return control.opcode ==
                                  ControlOpcode::StreamCommitted;
                         });
  };
  const auto committed_before = count_committed();

  ControlMessage old_commit;
  old_commit.opcode = ControlOpcode::StreamCommit;
  old_commit.config_id = 1;
  old_commit.body = {0x77, 0x77, 0x77, 0x77};
  append_control(pair.host_to_device, 0x88888888, 0x77777777, 312, old_commit);
  pair.device.pump();

  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::UnexpectedMessage));
  CHECK_EQ(count_committed(), committed_before);
}

void test_reconfiguration_decoder_rejects_old_stream_p_frames() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  ControlMessage prepare;
  prepare.opcode = ControlOpcode::StreamPrepare;
  prepare.proto_rev = deskmate::protocol::kProtocolRevision;
  prepare.config_id = 2;
  const auto profile_body =
      deskmate::protocol::encode_stream_profile(replacement);
  CHECK(profile_body);
  prepare.body = profile_body.value();
  append_control(pair.host_to_device, 0x88888888, 0, 320, prepare);
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Reconfiguring));

  ControlMessage commit;
  commit.opcode = ControlOpcode::StreamCommit;
  commit.config_id = 2;
  commit.body = {0x01, 0xEF, 0xCD, 0xAB};
  append_control(pair.host_to_device, 0x88888888, 0xABCDEF01, 321, commit);
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingFirstIdr));

  append_video(pair.host_to_device, 0x88888888, 0xABCDEF01, 2,
               {0x20, 0x21}, deskmate::protocol::kFlagKeyFrame);
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.device.take_video_frames().size(), 1U);

  append_video(pair.host_to_device, 0x88888888, 0x77777777, 3, {0x30}, 0);
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(!pair.device.is_terminal());
  CHECK(pair.device.take_video_frames().empty());
  CHECK(pair.device.last_good_frame().has_value());
  CHECK_EQ(pair.device.last_good_frame()->header.seq, 2U);

  append_video(pair.host_to_device, 0x88888888, 0xABCDEF01, 3, {0x40}, 0);
  pair.device.pump();
  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 3U);
  CHECK_EQ(frames[0].payload, std::vector<std::uint8_t>({0x40}));
}

void test_unknown_control_opcode_is_discarded_without_terminating() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  std::vector<std::uint8_t> unknown_control(10, 0);
  unknown_control[0] = 0x7F;
  append_packet(pair.host_to_device, 0x88888888, 0, 2,
                deskmate::protocol::MessageType::Control,
                std::move(unknown_control));
  append_video(pair.host_to_device, 0x88888888, 0x77777777, 2, {0x51}, 0);
  pair.device.pump();

  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].payload, std::vector<std::uint8_t>({0x51}));
}

void test_malformed_control_payload_terminates_session() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  append_packet(pair.host_to_device, 0x88888888, 0, 2,
                deskmate::protocol::MessageType::Control,
                std::vector<std::uint8_t>(9, 0));
  pair.device.pump();

  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::MalformedControlMessage));
}

void test_paused_resume_rollback_keeps_both_ends_paused_and_resumable() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  CHECK_EQ(pair.host.pause(), SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));

  const StreamProfile profile{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateConfigId = 2;
  constexpr std::uint32_t kCandidateStreamId = 0x60000023;
  CHECK_EQ(pair.host.resume(profile, kCandidateConfigId, kCandidateStreamId),
           SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingFirstIdr));

  // No candidate IDR: the Device times out and rolls back. The Host must roll
  // back to Paused as well, because the resume started from Paused.
  pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
  for (int cycle = 0; cycle < 4; ++cycle) {
    pair.host.pump();
    pair.device.pump();
  }

  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));
  CHECK(*pair.host.negotiated_stream() == old_stream);
  CHECK(*pair.device.negotiated_stream() == old_stream);

  // A second resume from the rolled-back Paused state must be accepted by both
  // ends.
  CHECK_EQ(pair.host.resume(profile, 3, 0x60000024),
           SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK(!pair.device.failure().has_value());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK(pair.device.state() == SessionState::Reconfiguring ||
        pair.device.state() == SessionState::AwaitingFirstIdr);
}

void test_device_resume_before_prepare_rolls_back_to_paused() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.device.negotiated_stream();
  CHECK_EQ(pair.host.pause(), SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));

  // Inject Resume without a following StreamPrepare -> PrepareTimeout.
  ControlMessage resume_msg;
  resume_msg.opcode = ControlOpcode::Resume;
  resume_msg.config_id = old_stream.config_id;
  const auto resume_payload =
      deskmate::protocol::encode_control_payload(resume_msg);
  CHECK(resume_payload);
  deskmate::protocol::Packet resume_pkt;
  resume_pkt.header.type =
      static_cast<std::uint8_t>(deskmate::protocol::MessageType::Control);
  resume_pkt.header.session_nonce = pair.device.session_nonce();
  resume_pkt.header.seq = 9001;
  resume_pkt.header.payload_len =
      static_cast<std::uint32_t>(resume_payload.value().size());
  resume_pkt.payload = resume_payload.value();
  const auto resume_bytes = deskmate::protocol::encode_packet(resume_pkt);
  CHECK(resume_bytes);
  pair.host_to_device.append(resume_bytes.value());
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Reconfiguring));

  pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
  pair.device.pump();
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));
  CHECK(*pair.device.negotiated_stream() == old_stream);

  // Inject Resume followed immediately by Pause (before StreamPrepare).
  resume_pkt.header.seq = 9002;
  const auto resume_bytes2 = deskmate::protocol::encode_packet(resume_pkt);
  CHECK(resume_bytes2);
  pair.host_to_device.append(resume_bytes2.value());
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Reconfiguring));

  ControlMessage pause_msg;
  pause_msg.opcode = ControlOpcode::Pause;
  pause_msg.config_id = old_stream.config_id;
  const auto pause_payload =
      deskmate::protocol::encode_control_payload(pause_msg);
  CHECK(pause_payload);
  deskmate::protocol::Packet pause_pkt;
  pause_pkt.header.type =
      static_cast<std::uint8_t>(deskmate::protocol::MessageType::Control);
  pause_pkt.header.session_nonce = pair.device.session_nonce();
  pause_pkt.header.seq = 9003;
  pause_pkt.header.payload_len =
      static_cast<std::uint32_t>(pause_payload.value().size());
  pause_pkt.payload = pause_payload.value();
  const auto pause_bytes = deskmate::protocol::encode_packet(pause_pkt);
  CHECK(pause_bytes);
  pair.host_to_device.append(pause_bytes.value());
  pair.device.pump();
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));
  CHECK(*pair.device.negotiated_stream() == old_stream);
}

void test_mid_stream_commit_coalesced_with_next_frame_prefix() {
  // Single read() delivers StreamCommit concatenated with a truncated prefix
  // of the first video frame; DeviceSession must NOT lose framing.
  {
    SessionPair pair(default_host_config(), default_device_config());
    pair.device.start();
    pair.host.start();
    pair.device.pump();
    pair.host.pump();
    pair.device.pump();
    // Host sends StreamCommit into host_to_device.
    pair.host.pump();

    deskmate::protocol::Packet video_pkt;
    video_pkt.header.type =
        static_cast<std::uint8_t>(deskmate::protocol::MessageType::Video);
    video_pkt.header.session_nonce = pair.device.session_nonce();
    video_pkt.header.video_stream_id = default_host_config().video_stream_id;
    video_pkt.header.seq = 1;
    video_pkt.header.fragment_index = 0;
    video_pkt.header.fragment_total = 1;
    video_pkt.header.flags = deskmate::protocol::kFlagKeyFrame;
    video_pkt.header.timestamp_us = 12345;
    video_pkt.payload = {0x00, 0x00, 0x00, 0x01, 0x65, 0xAB};
    video_pkt.header.payload_len =
        static_cast<std::uint32_t>(video_pkt.payload.size());
    const auto video_bytes = deskmate::protocol::encode_packet(video_pkt);
    CHECK(video_bytes);

    constexpr std::size_t kPrefixLen = 14;
    pair.host_to_device.append(
        std::span<const std::uint8_t>(video_bytes.value()).first(kPrefixLen));
    pair.device.pump();
    CHECK(!pair.device.is_terminal());
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::AwaitingFirstIdr));

    pair.host_to_device.append(
        std::span<const std::uint8_t>(video_bytes.value()).subspan(kPrefixLen));
    pair.device.pump();
    CHECK(!pair.device.is_terminal());
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::Streaming));
    const auto frames = pair.device.take_video_frames();
    CHECK_EQ(frames.size(), 1U);
    CHECK_EQ(frames[0].payload, video_pkt.payload);
  }

  // Same check for HostSession receiving StreamCommitted coalesced with a
  // truncated prefix of a Clock frame.
  {
    SessionPair pair(default_host_config(), default_device_config());
    pair.device.start();
    pair.host.start();
    pair.device.pump();
    pair.host.pump();
    pair.device.pump();
    pair.host.pump();
    // Device sends StreamCommitted into device_to_host.
    pair.device.pump();

    const auto clock_payload = deskmate::protocol::encode_clock_message(
        ClockMessage{ClockMessageKind::Request, 100, 0, 0});
    CHECK(clock_payload);
    deskmate::protocol::Packet clock_pkt;
    clock_pkt.header.type =
        static_cast<std::uint8_t>(deskmate::protocol::MessageType::Clock);
    clock_pkt.header.session_nonce = pair.host.session_nonce();
    clock_pkt.header.seq = 500;
    clock_pkt.header.payload_len =
        static_cast<std::uint32_t>(clock_payload.value().size());
    clock_pkt.payload = clock_payload.value();
    const auto clock_bytes = deskmate::protocol::encode_packet(clock_pkt);
    CHECK(clock_bytes);

    constexpr std::size_t kPrefixLen = 10;
    pair.device_to_host.append(
        std::span<const std::uint8_t>(clock_bytes.value()).first(kPrefixLen));
    pair.host.pump();
    CHECK(!pair.host.is_terminal());
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Streaming));

    pair.device_to_host.append(
        std::span<const std::uint8_t>(clock_bytes.value()).subspan(kPrefixLen));
    pair.host.pump();
    CHECK(!pair.host.is_terminal());
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Streaming));
  }
}

void test_resume_failure_returns_to_paused_and_preserves_grace_and_old_stream() {
  RecordingBoundary boundary;
  RecordingHostBoundary host_boundary;
  SessionPair pair(default_host_config(), default_device_config(), &boundary,
                   &host_boundary);
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  CHECK_EQ(pair.host.pause(), SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK(pair.host.pause_acknowledged());

  boundary.prepare_result = BoundaryResult::Failed;
  const StreamProfile profile{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  CHECK_EQ(pair.host.resume(profile, 2, 0x33334444),
           SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();

  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Paused));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Paused));
  CHECK(pair.host.negotiated_stream().has_value());
  CHECK(*pair.host.negotiated_stream() == old_stream);
  CHECK(pair.device.negotiated_stream().has_value());
  CHECK(*pair.device.negotiated_stream() == old_stream);
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::Failed));

  pair.clock.advance_ns(deskmate::protocol::kMinPauseGraceTimeoutNs);
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::PauseGraceExpired));
}

void test_each_handshake_stage_times_out_after_two_seconds() {
  {
    SessionPair pair(default_host_config(), default_device_config());
    pair.host.start();
    pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
    pair.host.pump();
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Failed));
    CHECK_EQ(static_cast<int>(*pair.host.failure()),
             static_cast<int>(SessionFailure::HelloTimeout));
    CHECK_EQ(decode_controls(pair.host_to_device).size(), 0U);
  }
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_host_awaiting_ready(pair);
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::AwaitingReady));
    pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
    pair.host.pump();
    CHECK_EQ(static_cast<int>(*pair.host.failure()),
             static_cast<int>(SessionFailure::ReadyTimeout));
    const auto errors = decode_controls(pair.host_to_device);
    CHECK(!errors.empty());
    CHECK_EQ(static_cast<int>(errors.back().opcode),
             static_cast<int>(ControlOpcode::ProtocolError));
  }
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_host_awaiting_committed(pair);
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::AwaitingCommitted));
    pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
    pair.host.pump();
    CHECK_EQ(static_cast<int>(*pair.host.failure()),
             static_cast<int>(SessionFailure::CommittedTimeout));
  }
  {
    SessionPair pair(default_host_config(), default_device_config());
    pair.start();
    pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
    pair.device.pump();
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::Failed));
    CHECK_EQ(static_cast<int>(*pair.device.failure()),
             static_cast<int>(SessionFailure::PrepareTimeout));
    const auto errors = decode_controls(pair.device_to_host);
    CHECK(!errors.empty());
    CHECK_EQ(static_cast<int>(errors.back().opcode),
             static_cast<int>(ControlOpcode::ProtocolError));
  }
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_device_awaiting_commit(pair);
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::AwaitingCommit));
    pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
    pair.device.pump();
    CHECK_EQ(static_cast<int>(*pair.device.failure()),
             static_cast<int>(SessionFailure::CommitTimeout));
  }
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_committed(pair);
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::AwaitingFirstIdr));
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Streaming));
    pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
    pair.device.pump();
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::Failed));
    CHECK_EQ(static_cast<int>(*pair.device.failure()),
             static_cast<int>(SessionFailure::InitialIdrTimeout));
    pair.host.pump();
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Failed));
    CHECK_EQ(static_cast<int>(*pair.host.failure()),
             static_cast<int>(SessionFailure::InitialIdrTimeout));
  }
}

void test_host_accepts_device_native_resolution_and_codec_preference() {
  HostSessionConfig host_config = default_host_config();
  host_config.accept_device_resolution = true;
  host_config.capabilities = CapabilitySet{
      {VideoEncoder::Hevc, VideoEncoder::H264},
      {PixelFormat::Nv12},
      {{1920, 1200, 60}},
  };

  DeviceSessionConfig device_config = default_device_config();
  device_config.capabilities = CapabilitySet{
      {VideoEncoder::H264},
      {PixelFormat::Nv12},
      {{3120, 2080, 120}, {2800, 1840, 60}},
  };

  SessionPair pair(host_config, device_config);
  drive_to_committed(pair);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  const auto negotiated = pair.host.negotiated_stream();
  CHECK(negotiated.has_value());
  CHECK_EQ(static_cast<int>(negotiated->profile.encoder),
           static_cast<int>(VideoEncoder::H264));
  CHECK_EQ(negotiated->profile.resolution, (DisplayResolution{3120, 2080, 120}));
}

void test_host_reconfigures_device_native_refresh_rate_using_peer_capabilities() {
  HostSessionConfig host_config = default_host_config();
  host_config.accept_device_resolution = true;
  host_config.capabilities = CapabilitySet{
      {VideoEncoder::Hevc, VideoEncoder::H264},
      {PixelFormat::Nv12},
      {{1920, 1200, 120}, {1920, 1200, 60}},
  };

  DeviceSessionConfig device_config = default_device_config();
  device_config.capabilities = CapabilitySet{
      {VideoEncoder::Hevc, VideoEncoder::H264},
      {PixelFormat::Nv12},
      {{2800, 1840, 60}, {2800, 1840, 120}},
  };

  SessionPair pair(host_config, device_config);
  drive_to_streaming_with_first_idr(pair);
  CHECK(pair.host.peer_capabilities().has_value());
  CHECK_EQ(pair.host.negotiated_stream()->profile.resolution,
           (DisplayResolution{2800, 1840, 60}));

  // Refresh rates not advertised by the peer must still be rejected.
  const StreamProfile unsupported_rate{
      VideoEncoder::Hevc, PixelFormat::Nv12, DisplayResolution{2800, 1840, 90}};
  CHECK_EQ(pair.host.reconfigure(unsupported_rate, 2, 0x33330001),
           SessionCommandStatus::InvalidArgument);

  // Upgrading the device-native resolution to a peer-supported 120 Hz succeeds.
  const StreamProfile upgraded_rate{
      VideoEncoder::Hevc, PixelFormat::Nv12, DisplayResolution{2800, 1840, 120}};
  drive_to_reconfiguration_pending_idr(pair, upgraded_rate, 2, 0x33330002);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0xAA}, 2, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.host.negotiated_stream()->profile.resolution,
           (DisplayResolution{2800, 1840, 120}));
}

void test_custom_initial_idr_timeout_outlives_stage_timeout() {
  {
    DeviceSessionConfig device_config = default_device_config();
    device_config.limits.stage_timeout_ns = 2'000'000'000ULL;
    device_config.limits.initial_idr_timeout_ns = 10'000'000'000ULL;

    SessionPair pair(default_host_config(), device_config);
    drive_to_committed(pair);
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::AwaitingFirstIdr));

    for (int second = 0; second < 5; ++second) {
      pair.clock.advance_ns(1'000'000'000ULL);
      pair.pump();
    }
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Streaming));
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::AwaitingFirstIdr));

    CHECK_EQ(pair.host.send_video_frame(
                 std::vector<std::uint8_t>{0xDE, 0xAD, 0xBE, 0xEF}, 5000, true),
             VideoSendStatus::Sent);
    pair.host.pump();
    pair.device.pump();
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::Streaming));
    CHECK_EQ(pair.device.take_video_frames().size(), 1U);
  }
  {
    DeviceSessionConfig device_config = default_device_config();
    device_config.limits.stage_timeout_ns = 2'000'000'000ULL;
    device_config.limits.initial_idr_timeout_ns = 10'000'000'000ULL;

    SessionPair pair(default_host_config(), device_config);
    drive_to_committed(pair);
    for (int second = 0; second < 9; ++second) {
      pair.clock.advance_ns(1'000'000'000ULL);
      pair.pump();
    }
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::AwaitingFirstIdr));

    pair.clock.advance_ns(1'000'000'000ULL);
    pair.device.pump();
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::Failed));
    CHECK(pair.device.failure().has_value());
    CHECK_EQ(static_cast<int>(*pair.device.failure()),
             static_cast<int>(SessionFailure::InitialIdrTimeout));
  }
}

void test_device_request_reconnect_notifies_host() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  pair.device.request_reconnect();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK(pair.device.failure().has_value());
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::PeerReconnect));
  CHECK_EQ(pair.device.failure_detail(), std::string_view("peer_reconnect"));

  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK(pair.host.failure().has_value());
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::PeerReconnect));
  CHECK(deskmate::protocol::should_restart_session_on_same_link(
      *pair.host.failure(), true));
}

void test_same_link_restart_policy() {
  using deskmate::protocol::should_restart_session_on_same_link;
  CHECK(should_restart_session_on_same_link(SessionFailure::PeerReconnect, true));
  CHECK(should_restart_session_on_same_link(SessionFailure::PeerReconnect, false));
  CHECK(should_restart_session_on_same_link(SessionFailure::HeartbeatTimeout, true));
  CHECK(should_restart_session_on_same_link(SessionFailure::UnexpectedMessage, true));
  CHECK(should_restart_session_on_same_link(SessionFailure::HelloTimeout, false));
  CHECK(!should_restart_session_on_same_link(SessionFailure::HelloTimeout, true));
  CHECK(should_restart_session_on_same_link(SessionFailure::ReadyTimeout, false));
  CHECK(!should_restart_session_on_same_link(SessionFailure::ReadyTimeout, true));
  CHECK(!should_restart_session_on_same_link(SessionFailure::IoError, false));
  CHECK(!should_restart_session_on_same_link(SessionFailure::IoError, true));
  CHECK(!should_restart_session_on_same_link(SessionFailure::SystemSleep, false));
}

void test_peer_reconnect_wire_value_and_reconfiguration_priority() {
  CHECK_EQ(static_cast<std::uint8_t>(SessionFailure::PeerReconnect), 20U);

  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};

  // Host in Reconfiguring must fail with PeerReconnect instead of rolling back.
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_streaming_with_first_idr(pair);
    drive_to_reconfiguration_pending_idr(pair, replacement, 2, 0x60000101);
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Reconfiguring));

    pair.device.request_reconnect();
    pair.host.pump();
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Failed));
    CHECK(pair.host.failure().has_value());
    CHECK_EQ(static_cast<int>(*pair.host.failure()),
             static_cast<int>(SessionFailure::PeerReconnect));
  }

  // Device in Reconfiguring must fail with PeerReconnect instead of rolling back.
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_streaming_with_first_idr(pair);
    CHECK_EQ(pair.host.reconfigure(replacement, 2, 0x60000102),
             SessionCommandStatus::Ok);
    pair.host.pump();
    pair.device.pump();
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::Reconfiguring));

    ControlMessage peer_reconnect;
    peer_reconnect.opcode = ControlOpcode::ProtocolError;
    peer_reconnect.body = {static_cast<std::uint8_t>(SessionFailure::PeerReconnect)};
    append_control(pair.host_to_device, 0x88888888, 0, 900, peer_reconnect);
    pair.device.pump();
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::Failed));
    CHECK(pair.device.failure().has_value());
    CHECK_EQ(static_cast<int>(*pair.device.failure()),
             static_cast<int>(SessionFailure::PeerReconnect));
  }

  // Device in AwaitingFirstIdr during reconfiguration must also honor PeerReconnect.
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_streaming_with_first_idr(pair);
    drive_to_reconfiguration_pending_idr(pair, replacement, 2, 0x60000103);
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::AwaitingFirstIdr));

    ControlMessage peer_reconnect;
    peer_reconnect.opcode = ControlOpcode::ProtocolError;
    peer_reconnect.body = {static_cast<std::uint8_t>(SessionFailure::PeerReconnect)};
    append_control(pair.host_to_device, 0x88888888, 0, 901, peer_reconnect);
    pair.device.pump();
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::Failed));
    CHECK(pair.device.failure().has_value());
    CHECK_EQ(static_cast<int>(*pair.device.failure()),
             static_cast<int>(SessionFailure::PeerReconnect));
  }
}

void test_device_request_reconnect_would_block_preserves_failure_and_falls_back() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  pair.device_to_host.writes_until_block = 0;
  pair.device.request_reconnect();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK(pair.device.failure().has_value());
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::PeerReconnect));

  // Host did not receive the blocked PeerReconnect, but still recovers via HeartbeatTimeout.
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  pair.clock.advance_ns(deskmate::protocol::kPeerSilenceTimeoutNs);
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK(pair.host.failure().has_value());
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::HeartbeatTimeout));
  CHECK(deskmate::protocol::should_restart_session_on_same_link(
      *pair.host.failure(), true));
}

void test_device_request_reconnect_drops_stale_queued_input() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  pair.device_to_host.writes_until_block = 0;
  InputEvent move;
  move.kind = InputKind::TouchMove;
  move.x = 0.5F;
  move.y = 0.5F;
  CHECK_EQ(static_cast<int>(pair.device.send_input(move)),
           static_cast<int>(SessionCommandStatus::Ok));
  CHECK_EQ(static_cast<int>(pair.device.send_input(move)),
           static_cast<int>(SessionCommandStatus::Ok));

  pair.device_to_host.writes_until_block = std::numeric_limits<std::size_t>::max();
  pair.device.request_reconnect();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK(pair.host.failure().has_value());
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::PeerReconnect));
  CHECK(pair.host.take_input_events().empty());
}

void test_host_request_disconnect_notifies_device_and_does_not_auto_restart() {
  CHECK_EQ(static_cast<std::uint8_t>(SessionFailure::PeerDisconnected), 21U);
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);

  pair.host.request_disconnect();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK(pair.host.failure().has_value());
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::PeerDisconnected));
  CHECK_EQ(pair.host.failure_detail(), std::string_view("peer_disconnected"));
  CHECK(!deskmate::protocol::should_restart_session_on_same_link(
      *pair.host.failure(), true));

  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK(pair.device.failure().has_value());
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::PeerDisconnected));
  CHECK_EQ(pair.device.failure_detail(), std::string_view("peer_disconnected"));
}

void test_host_request_disconnect_discards_audio_and_low_priority_queues() {
  HostSessionConfig host_cfg = default_host_config();
  host_cfg.host_capabilities.input_capabilities =
      deskmate::protocol::kInputCapHidKeyboard |
      deskmate::protocol::kInputCapClipboardSync;
  DeviceSessionConfig dev_cfg = default_device_config();
  dev_cfg.supports_clipboard_sync = true;

  SessionPair pair(host_cfg, dev_cfg);
  drive_to_streaming_with_first_idr(pair);
  pair.host.pump();
  pair.device.pump();
  CHECK(!pair.host.has_pending_output());

  const std::size_t baseline_bytes = pair.host_to_device.bytes().size();
  pair.host_to_device.writes_until_block = 0;

  deskmate::protocol::AudioFrame audio_frame{};
  audio_frame.codec = deskmate::protocol::AudioCodec::PcmS16Le;
  audio_frame.channels = deskmate::protocol::kDefaultAudioChannels;
  audio_frame.sample_rate_hz = deskmate::protocol::kDefaultAudioSampleRateHz;
  audio_frame.data = {0x11, 0x22, 0x33, 0x44};
  CHECK_EQ(static_cast<int>(pair.host.send_audio_frame(audio_frame, 2000ULL)),
           static_cast<int>(deskmate::protocol::AudioSendStatus::Sent));
  CHECK_EQ(static_cast<int>(pair.host.send_clipboard_text("drop-on-disconnect")),
           static_cast<int>(deskmate::protocol::ClipboardSendStatus::Sent));
  CHECK(pair.host.has_pending_output());

  pair.host.request_disconnect();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK(pair.host.failure().has_value());
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::PeerDisconnected));
  CHECK(pair.host.has_pending_output());

  pair.host_to_device.writes_until_block = std::numeric_limits<std::size_t>::max();
  pair.host.pump();
  CHECK(!pair.host.has_pending_output());

  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK(pair.device.failure().has_value());
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::PeerDisconnected));
  CHECK(pair.device.take_clipboard_texts().empty());

  const auto emitted = std::span<const std::uint8_t>(pair.host_to_device.bytes())
                           .subspan(baseline_bytes);
  std::size_t offset = 0;
  bool saw_disconnect = false;
  while (offset + deskmate::protocol::kWireHeaderSize <= emitted.size()) {
    const auto header = deskmate::protocol::decode_header(emitted.subspan(offset));
    CHECK(header);
    offset += deskmate::protocol::kWireHeaderSize;
    CHECK(offset + header.value().payload_len <= emitted.size());
    const auto payload = emitted.subspan(offset, header.value().payload_len);
    offset += header.value().payload_len;
    CHECK(header.value().type !=
          static_cast<std::uint8_t>(deskmate::protocol::MessageType::Audio));
    if (header.value().type ==
        static_cast<std::uint8_t>(deskmate::protocol::MessageType::Control)) {
      const auto ctrl = deskmate::protocol::decode_control_payload(payload);
      CHECK(ctrl);
      CHECK(ctrl.value().opcode != ControlOpcode::ClipboardSync);
      if (ctrl.value().opcode == ControlOpcode::ProtocolError) {
        saw_disconnect = true;
      }
    }
  }
  CHECK_EQ(offset, emitted.size());
  CHECK(saw_disconnect);
}

void test_client_hello_reports_client_platform_and_defaults_to_unknown() {
  using deskmate::protocol::ClientPlatform;
  {
    DeviceSessionConfig dev_cfg = default_device_config();
    dev_cfg.client_platform = ClientPlatform::HarmonyOS;
    SessionPair pair(default_host_config(), dev_cfg);
    drive_to_committed(pair);
    CHECK_EQ(static_cast<int>(pair.host.peer_platform()),
             static_cast<int>(ClientPlatform::HarmonyOS));
  }
  {
    DeviceSessionConfig dev_cfg = default_device_config();
    dev_cfg.client_platform = ClientPlatform::Android;
    SessionPair pair(default_host_config(), dev_cfg);
    drive_to_committed(pair);
    CHECK_EQ(static_cast<int>(pair.host.peer_platform()),
             static_cast<int>(ClientPlatform::Android));
  }
  {
    DeviceSessionConfig dev_cfg = default_device_config();
    SessionPair pair(default_host_config(), dev_cfg);
    drive_to_committed(pair);
    CHECK_EQ(static_cast<int>(pair.host.peer_platform()),
             static_cast<int>(ClientPlatform::Unknown));
  }
}

void test_host_capabilities_and_hot_work_mode_switch() {
  using deskmate::protocol::HostCapabilities;
  using deskmate::protocol::HostOs;
  using deskmate::protocol::TrackpadBackend;
  using deskmate::protocol::WorkMode;

  HostSessionConfig host_cfg = default_host_config();
  host_cfg.host_capabilities = HostCapabilities{
      HostOs::MacOS,
      TrackpadBackend::NativeVirtualHid,
      deskmate::protocol::kInputCapHidKeyboard |
          deskmate::protocol::kInputCapConsumerKeys |
          deskmate::protocol::kInputCapTrackpadSurface};
  DeviceSessionConfig dev_cfg = default_device_config();
  dev_cfg.client_platform = deskmate::protocol::ClientPlatform::HarmonyOS;
  SessionPair pair(host_cfg, dev_cfg);
  drive_to_streaming_with_first_idr(pair);

  CHECK(pair.device.host_capabilities() == host_cfg.host_capabilities);
  CHECK(pair.host.work_mode() == WorkMode::ExtendedDisplay);
  CHECK(pair.device.work_mode() == WorkMode::ExtendedDisplay);
  CHECK(pair.host.capture_encoding_intent());
  CHECK(pair.host.input_injection_intent());

  // Switch to Keyboard & Trackpad mode without disconnecting.
  CHECK_EQ(static_cast<int>(pair.device.request_work_mode(WorkMode::KeyboardTrackpad)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 8; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(pair.host.work_mode() == WorkMode::KeyboardTrackpad);
  CHECK(pair.device.work_mode() == WorkMode::KeyboardTrackpad);
  CHECK(!pair.host.capture_encoding_intent());
  CHECK(pair.host.input_injection_intent());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(static_cast<int>(pair.host.send_video_frame(
               std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x41}, 1234ULL, false)),
           static_cast<int>(VideoSendStatus::Paused));

  // Verify audio continues streaming in KeyboardTrackpad mode (consistent with ExtendedDisplay).
  deskmate::protocol::AudioFrame audio_frame{};
  audio_frame.codec = deskmate::protocol::AudioCodec::PcmS16Le;
  audio_frame.channels = deskmate::protocol::kDefaultAudioChannels;
  audio_frame.sample_rate_hz = deskmate::protocol::kDefaultAudioSampleRateHz;
  audio_frame.data = {0x11, 0x22, 0x33, 0x44};
  CHECK_EQ(static_cast<int>(pair.host.send_audio_frame(audio_frame, 1235ULL)),
           static_cast<int>(deskmate::protocol::AudioSendStatus::Sent));
  for (int i = 0; i < 4; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  const auto received_audio = pair.device.take_audio_frames();
  CHECK_EQ(received_audio.size(), 1U);
  CHECK_EQ(received_audio[0].frame.data, audio_frame.data);

  // Verify timestamp_us and Key ReleaseAll propagate in KeyboardTrackpad mode.
  InputEvent tp{};
  tp.kind = InputKind::TouchMove;
  tp.pointer_id = 1;
  tp.flags = deskmate::protocol::kInputFlagTrackpadSurface |
             deskmate::protocol::kInputFlagFrameCommit;
  tp.x = 0.4F;
  tp.y = 0.6F;
  tp.timestamp_us = 987654321ULL;
  CHECK_EQ(static_cast<int>(pair.device.send_input(tp)),
           static_cast<int>(SessionCommandStatus::Ok));

  InputEvent rel{};
  rel.kind = InputKind::Key;
  rel.flags = deskmate::protocol::kKeyFlagReleaseAll;
  rel.keycode = 0;
  rel.timestamp_us = 987654999ULL;
  CHECK_EQ(static_cast<int>(pair.device.send_input(rel)),
           static_cast<int>(SessionCommandStatus::Ok));

  for (int i = 0; i < 8; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  const auto received = pair.host.take_input_events();
  CHECK_EQ(received.size(), 2U);
  CHECK_EQ(received[0].timestamp_us, 987654321ULL);
  CHECK_EQ(received[1].timestamp_us, 987654999ULL);
  CHECK((received[1].flags & deskmate::protocol::kKeyFlagReleaseAll) != 0);

  // Switch back to ExtendedDisplay: requires IDR first, restores capture intent.
  CHECK_EQ(static_cast<int>(pair.device.request_work_mode(WorkMode::ExtendedDisplay)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 8; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(pair.host.work_mode() == WorkMode::ExtendedDisplay);
  CHECK(pair.host.capture_encoding_intent());
  CHECK(pair.host.pending_idr_request().has_value());
  CHECK_EQ(static_cast<int>(pair.host.send_video_frame(
               std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x41}, 2000ULL, false)),
           static_cast<int>(VideoSendStatus::IdrRequired));
  CHECK_EQ(static_cast<int>(pair.host.send_video_frame(
               std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x65}, 2016ULL, true)),
           static_cast<int>(VideoSendStatus::Sent));
}

void test_stale_request_idr_during_reconfigure_and_after_stream_switch_is_ignored() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const auto initial_stream = pair.host.negotiated_stream();
  CHECK(initial_stream.has_value());
  const std::uint32_t old_stream_id = initial_stream->video_stream_id;

  // Start reconfiguration to a new stream_id (mirrors LAN NV12 -> P010 switch).
  const StreamProfile next_profile{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  CHECK_EQ(static_cast<int>(pair.host.reconfigure(next_profile, 2, 0x22223333)),
           static_cast<int>(SessionCommandStatus::Ok));
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));

  // Inject an in-flight RequestIdr for the old stream while Host is Reconfiguring.
  ControlMessage stale_idr;
  stale_idr.opcode = ControlOpcode::RequestIdr;
  stale_idr.body = {0x01, 0x00, 0x00, 0x00};
  append_control(pair.device_to_host, pair.host.session_nonce(), old_stream_id,
                 400, stale_idr);
  pair.host.pump();
  CHECK(!pair.host.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));

  // Complete reconfiguration to the new stream_id.
  for (int i = 0; i < 8; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK_EQ(static_cast<int>(pair.host.send_video_frame(
               std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x65}, 5000ULL, true)),
           static_cast<int>(VideoSendStatus::Sent));
  for (int i = 0; i < 8; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.host.negotiated_stream()->video_stream_id, 0x22223333U);

  // Inject a late RequestIdr for the retired old_stream_id after switch completes.
  append_control(pair.device_to_host, pair.host.session_nonce(), old_stream_id,
                 401, stale_idr);
  pair.host.pump();
  CHECK(!pair.host.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(!pair.host.pending_idr_request().has_value());

  // Bogus unknown stream_id must still be rejected as UnexpectedMessage.
  append_control(pair.device_to_host, pair.host.session_nonce(), 0xDEADBEEFU,
                 402, stale_idr);
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::UnexpectedMessage));
}

void test_cancel_pending_reconfiguration_in_awaiting_first_idr_allows_h264_fallback() {
  HostSessionConfig host_cfg = default_host_config();
  host_cfg.accept_device_resolution = true;
  host_cfg.capabilities.encoders = {VideoEncoder::Hevc, VideoEncoder::H264};
  DeviceSessionConfig dev_cfg = default_device_config();
  dev_cfg.capabilities.encoders = {VideoEncoder::Hevc, VideoEncoder::H264};
  dev_cfg.capabilities.resolutions = {DisplayResolution{1920, 1080, 60},
                                      DisplayResolution{2000, 1200, 60}};

  SessionPair pair(host_cfg, dev_cfg);
  drive_to_streaming_with_first_idr(pair);
  CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.encoder),
           static_cast<int>(VideoEncoder::Hevc));
  // Cannot cancel when no reconfiguration is in flight.
  CHECK(!pair.host.cancel_pending_reconfiguration());

  // Start reconfiguration to HEVC 2000x1200@60 and advance to AwaitingFirstIdr.
  const StreamProfile hevc_2k{
      VideoEncoder::Hevc, PixelFormat::Nv12, DisplayResolution{2000, 1200, 60}};
  CHECK_EQ(static_cast<int>(pair.host.reconfigure(hevc_2k, 2, 0x33330001)),
           static_cast<int>(SessionCommandStatus::Ok));
  // Still AwaitingReady -> must not cancel yet.
  CHECK(!pair.host.cancel_pending_reconfiguration());

  for (int i = 0; i < 8; ++i) {
    pair.device.pump();
    pair.host.pump();
  }
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK(pair.host.reconfiguration().has_value());
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::AwaitingFirstIdr));

  // Simulate HEVC encoder startup failure: abort AwaitingFirstIdr and
  // immediately renegotiate H.264 2000x1200@60 without disconnecting.
  CHECK(pair.host.cancel_pending_reconfiguration());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));

  const StreamProfile h264_2k{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{2000, 1200, 60}};
  CHECK_EQ(static_cast<int>(pair.host.reconfigure(h264_2k, 3, 0x33330002)),
           static_cast<int>(SessionCommandStatus::Ok));
  for (int i = 0; i < 8; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::AwaitingFirstIdr));
  CHECK_EQ(static_cast<int>(pair.host.send_video_frame(
               std::vector<std::uint8_t>{0x00, 0x00, 0x00, 0x01, 0x65}, 8000ULL, true)),
           static_cast<int>(VideoSendStatus::Sent));
  for (int i = 0; i < 8; ++i) {
    pair.host.pump();
    pair.device.pump();
  }
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(pair.host.negotiated_stream().has_value());
  CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->profile.encoder),
           static_cast<int>(VideoEncoder::H264));
  CHECK_EQ(pair.host.negotiated_stream()->profile.resolution.width, 2000U);
  CHECK_EQ(pair.host.negotiated_stream()->profile.resolution.height, 1200U);
}

}  // namespace

int main() {
  const std::vector<deskmate::test::TestCase> tests{
      {"four timestamp clock estimator reports offset rtt drift and bound", test_four_timestamp_clock_estimator_reports_offset_rtt_drift_and_bound},
      {"clock estimator wide arithmetic boundaries", test_clock_estimator_wide_arithmetic_boundaries},
      {"clock exchange over session messages produces estimate", test_clock_exchange_over_session_messages_produces_estimate},
      {"device initiated clock sync reports rtt", test_device_initiated_clock_sync_reports_rtt},
      {"lock and unlock publish distinct states and require resume", test_lock_and_unlock_publish_distinct_states_and_require_resume},
      {"lock during handshake stays paused and blocks resume", test_lock_during_handshake_stays_paused_and_blocks_resume},
      {"lock during reconfiguration keeps old stream and pauses", test_lock_during_reconfiguration_keeps_old_stream_and_pauses},
      {"lock after candidate idr waits for reconfiguration verdict", test_lock_after_candidate_idr_waits_for_reconfiguration_verdict},
      {"lock after candidate idr started preserves it until final ack", test_lock_after_candidate_idr_started_preserves_it_until_final_ack},
      {"lock before candidate idr starts aborts reconfiguration", test_lock_before_candidate_idr_starts_aborts_reconfiguration},
      {"display error before candidate idr keeps both ends paused", test_display_error_before_candidate_idr_keeps_both_ends_paused},
      {"display error after candidate idr started preserves it", test_display_error_after_candidate_idr_started_preserves_it},
      {"rollback discards active candidate packet before old stream", test_rollback_discards_active_candidate_packet_before_old_stream},
      {"rollback waits for old stream keyframe before p frames", test_rollback_waits_for_old_stream_keyframe_before_p_frames},
      {"screen recording and accessibility revocations degrade independently", test_screen_recording_and_accessibility_revocations_degrade_independently},
      {"display error is a control preserving degraded state", test_display_error_is_a_control_preserving_degraded_state},
      {"pause grace timeout destroys display once", test_pause_grace_timeout_destroys_display_once},
      {"pause grace timeout must be between thirty and sixty seconds", test_pause_grace_timeout_must_be_between_thirty_and_sixty_seconds},
      {"surface lease tracks generation references and destruction", test_surface_lease_tracks_generation_references_and_destruction},
      {"surface lease outlives owner with shared reference ops", test_surface_lease_outlives_owner_with_shared_reference_ops},
      {"surface lease invalidates raw ops when owner is destroyed", test_surface_lease_invalidates_raw_ops_when_owner_is_destroyed},
      {"borrowed accessory fd never closes on destruction", test_borrowed_accessory_fd_never_closes_on_destruction},
      {"input payload round trips and rejects malformed bodies", test_input_payload_round_trips_and_rejects_malformed_bodies},
      {"device input reaches host only while streaming and permitted", test_device_input_reaches_host_only_while_streaming_and_permitted},
      {"input from a stale stream generation is dropped", test_input_from_a_stale_stream_generation_is_dropped},
      {"device stops output after surface destroy and uses new generation", test_device_stops_output_after_surface_destroy_and_uses_new_generation},
      {"stopping rejects work then cancels drains and releases in order", test_stopping_rejects_work_then_cancels_drains_and_releases_in_order},
      {"stopping discards inflight video work without waiting", test_stopping_discards_inflight_video_work_without_waiting},
      {"stopping does not flush queued outbound control", test_stopping_does_not_flush_queued_outbound_control},
      {"sleep uses stop order and never closes borrowed fd", test_sleep_uses_stop_order_and_never_closes_borrowed_fd},
      {"heartbeat timeout releases established session resources", test_heartbeat_timeout_releases_established_session_resources},
      {"fatal timeout cancels io before drain and release", test_fatal_timeout_cancels_io_before_drain_and_release},
      {"host write failure uses terminal cleanup and cancels io", test_host_write_failure_uses_terminal_cleanup_and_cancels_io},
      {"device write failure uses terminal cleanup and cancels io", test_device_write_failure_uses_terminal_cleanup_and_cancels_io},
      {"device replays config status without repeating callbacks", test_device_replays_config_status_without_repeating_callbacks},
      {"duplicate commit requires matching header stream", test_duplicate_commit_requires_matching_header_stream},
      {"duplicate commit rejects config generation rollback", test_duplicate_commit_rejects_config_generation_rollback},
      {"reconfiguration decoder rejects old stream p frames", test_reconfiguration_decoder_rejects_old_stream_p_frames},
      {"unknown control opcode is discarded without terminating", test_unknown_control_opcode_is_discarded_without_terminating},
      {"malformed control payload terminates session", test_malformed_control_payload_terminates_session},
      {"paused resume rollback keeps both ends paused and resumable", test_paused_resume_rollback_keeps_both_ends_paused_and_resumable},
      {"device resume before prepare rolls back to paused", test_device_resume_before_prepare_rolls_back_to_paused},
      {"mid stream commit coalesced with next frame prefix", test_mid_stream_commit_coalesced_with_next_frame_prefix},
      {"resume failure returns to paused and preserves grace and old stream", test_resume_failure_returns_to_paused_and_preserves_grace_and_old_stream},
      {"each handshake stage times out after two seconds", test_each_handshake_stage_times_out_after_two_seconds},
      {"host accepts device native resolution and codec preference", test_host_accepts_device_native_resolution_and_codec_preference},
      {"host reconfigures device native refresh rate using peer capabilities", test_host_reconfigures_device_native_refresh_rate_using_peer_capabilities},
      {"custom initial idr timeout outlives stage timeout", test_custom_initial_idr_timeout_outlives_stage_timeout},
      {"device request reconnect notifies host", test_device_request_reconnect_notifies_host},
      {"same link restart policy", test_same_link_restart_policy},
      {"peer reconnect wire value and reconfiguration priority", test_peer_reconnect_wire_value_and_reconfiguration_priority},
      {"device request reconnect would block preserves failure and falls back", test_device_request_reconnect_would_block_preserves_failure_and_falls_back},
      {"device request reconnect drops stale queued input", test_device_request_reconnect_drops_stale_queued_input},
      {"host request disconnect notifies device and does not auto restart", test_host_request_disconnect_notifies_device_and_does_not_auto_restart},
      {"host request disconnect discards audio and low priority queues", test_host_request_disconnect_discards_audio_and_low_priority_queues},
      {"client hello reports client platform and defaults to unknown", test_client_hello_reports_client_platform_and_defaults_to_unknown},
      {"host capabilities and hot work mode switch", test_host_capabilities_and_hot_work_mode_switch},
      {"stale request idr during reconfigure and after stream switch is ignored", test_stale_request_idr_during_reconfigure_and_after_stream_switch_is_ignored},
      {"cancel pending reconfiguration in awaiting first idr allows h264 fallback", test_cancel_pending_reconfiguration_in_awaiting_first_idr_allows_h264_fallback},
  };
  return deskmate::test::run_test_suite(tests, "All session lifecycle tests passed");
}
