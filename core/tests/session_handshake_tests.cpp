#include "session_test_support.hpp"

namespace {
using namespace deskmate::test_session;

void test_handshake_selects_capability_intersection_and_accepts_first_idr() {
  ManualClock clock;
  BytePipe host_to_device(3, 2);
  BytePipe device_to_host(5, 4);
  DirectedIo host_io(device_to_host, host_to_device);
  DirectedIo device_io(host_to_device, device_to_host);

  HostSessionConfig host_config;
  host_config.capabilities = host_capabilities();
  host_config.video_stream_id = 0x11223344;
  DeviceSessionConfig device_config;
  device_config.session_nonce = 0xAABBCCDD;
  device_config.capabilities = device_capabilities();

  HostSession host(host_io, clock, host_config);
  DeviceSession device(device_io, clock, device_config);
  host.start();
  device.start();
  CHECK_EQ(static_cast<int>(host.state()), static_cast<int>(SessionState::AwaitingClientHello));
  CHECK_EQ(static_cast<int>(device.state()), static_cast<int>(SessionState::AwaitingPrepare));

  device.pump();
  host.pump();
  CHECK_EQ(static_cast<int>(host.state()), static_cast<int>(SessionState::AwaitingReady));
  device.pump();
  CHECK_EQ(static_cast<int>(device.state()), static_cast<int>(SessionState::AwaitingCommit));
  host.pump();
  CHECK_EQ(static_cast<int>(host.state()), static_cast<int>(SessionState::AwaitingCommitted));
  device.pump();
  CHECK_EQ(static_cast<int>(device.state()),
           static_cast<int>(SessionState::AwaitingFirstIdr));
  host.pump();
  CHECK_EQ(static_cast<int>(host.state()), static_cast<int>(SessionState::Streaming));

  const auto host_controls = decode_controls(host_to_device);
  CHECK_EQ(host_controls.size(), 2U);
  CHECK_EQ(static_cast<int>(host_controls[0].opcode),
           static_cast<int>(ControlOpcode::StreamPrepare));
  CHECK_EQ(static_cast<int>(host_controls[1].opcode),
           static_cast<int>(ControlOpcode::StreamCommit));
  CHECK_EQ(host_controls[1].body,
           std::vector<std::uint8_t>({0x44, 0x33, 0x22, 0x11}));
  const auto prepare_profile =
      deskmate::protocol::decode_stream_profile(host_controls[0].body);
  CHECK(prepare_profile);
  CHECK_EQ(static_cast<int>(prepare_profile.value().encoder),
           static_cast<int>(VideoEncoder::H264));
  CHECK_EQ(static_cast<int>(prepare_profile.value().pixel_format),
           static_cast<int>(PixelFormat::Nv12));
  CHECK_EQ(prepare_profile.value().resolution, (DisplayResolution{1920, 1200, 60}));

  const auto device_controls = decode_controls(device_to_host);
  CHECK_EQ(device_controls.size(), 3U);
  CHECK_EQ(static_cast<int>(device_controls[0].opcode),
           static_cast<int>(ControlOpcode::ClientHello));
  CHECK_EQ(static_cast<int>(device_controls[1].opcode),
           static_cast<int>(ControlOpcode::StreamReady));
  CHECK_EQ(static_cast<int>(device_controls[2].opcode),
           static_cast<int>(ControlOpcode::StreamCommitted));
  CHECK_EQ(device_controls[2].body,
           std::vector<std::uint8_t>({0x44, 0x33, 0x22, 0x11}));

  CHECK_EQ(host.send_video_frame(std::vector<std::uint8_t>{0xDE, 0xAD}, 1234, false),
           VideoSendStatus::IdrRequired);
  CHECK(host_to_device.bytes().size() < 300U);

  CHECK_EQ(host.send_video_frame(std::vector<std::uint8_t>{0xDE, 0xAD, 0xBE, 0xEF},
                                 1234, true),
           VideoSendStatus::Sent);
  host.pump();
  device.pump();
  CHECK_EQ(static_cast<int>(device.state()), static_cast<int>(SessionState::Streaming));
  const auto frames = device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].payload,
           std::vector<std::uint8_t>({0xDE, 0xAD, 0xBE, 0xEF}));
  CHECK_EQ(frames[0].header.seq, 1U);
  CHECK_EQ(frames[0].header.session_nonce, device_config.session_nonce);
  CHECK_EQ(frames[0].header.video_stream_id, host_config.video_stream_id);

  const auto host_stream = host.negotiated_stream();
  const auto device_stream = device.negotiated_stream();
  CHECK(host_stream.has_value());
  CHECK(device_stream.has_value());
  CHECK_EQ(host_stream->config_id, device_stream->config_id);
  CHECK_EQ(host_stream->video_stream_id, host_config.video_stream_id);
  CHECK_EQ(host_stream->profile.encoder, VideoEncoder::H264);
  CHECK_EQ(host_stream->profile.pixel_format, PixelFormat::Nv12);
  CHECK_EQ(host_stream->profile.resolution, (DisplayResolution{1920, 1200, 60}));
}

void test_empty_capability_intersection_fails_both_ends_with_protocol_error() {
  ManualClock clock;
  BytePipe host_to_device;
  BytePipe device_to_host;
  DirectedIo host_io(device_to_host, host_to_device);
  DirectedIo device_io(host_to_device, device_to_host);

  HostSessionConfig host_config;
  host_config.capabilities = CapabilitySet{
      {VideoEncoder::H264},
      {PixelFormat::Nv12},
      {{1920, 1200, 60}},
  };
  host_config.video_stream_id = 0x11111111;
  DeviceSessionConfig device_config;
  device_config.session_nonce = 0x22222222;
  device_config.capabilities = CapabilitySet{
      {VideoEncoder::Hevc},
      {PixelFormat::P010},
      {{2560, 1600, 60}},
  };

  HostSession host(host_io, clock, host_config);
  DeviceSession device(device_io, clock, device_config);
  host.start();
  device.start();
  device.pump();
  host.pump();

  CHECK_EQ(static_cast<int>(host.state()), static_cast<int>(SessionState::Failed));
  CHECK(host.failure().has_value());
  CHECK_EQ(static_cast<int>(*host.failure()),
           static_cast<int>(SessionFailure::NoCommonCapabilities));
  const auto error_controls = decode_controls(host_to_device);
  CHECK_EQ(error_controls.size(), 1U);
  CHECK_EQ(static_cast<int>(error_controls[0].opcode),
           static_cast<int>(ControlOpcode::ProtocolError));
  CHECK_EQ(error_controls[0].body,
           std::vector<std::uint8_t>{static_cast<std::uint8_t>(
               SessionFailure::NoCommonCapabilities)});

  device.pump();
  CHECK_EQ(static_cast<int>(device.state()), static_cast<int>(SessionState::Failed));
  CHECK(device.failure().has_value());
  CHECK_EQ(static_cast<int>(*device.failure()),
           static_cast<int>(SessionFailure::NoCommonCapabilities));
}

void test_protocol_revision_mismatch_fails_both_ends_explicitly() {
  ManualClock clock;
  BytePipe host_to_device;
  BytePipe device_to_host;
  DirectedIo host_io(device_to_host, host_to_device);
  DirectedIo device_io(host_to_device, device_to_host);

  HostSessionConfig host_config;
  host_config.capabilities = host_capabilities();
  host_config.video_stream_id = 0x33333333;
  host_config.protocol_revision = 1;
  DeviceSessionConfig device_config;
  device_config.session_nonce = 0x44444444;
  device_config.capabilities = device_capabilities();
  device_config.protocol_revision = 2;

  HostSession host(host_io, clock, host_config);
  DeviceSession device(device_io, clock, device_config);
  host.start();
  device.start();
  device.pump();
  host.pump();

  CHECK(host.failure().has_value());
  CHECK_EQ(static_cast<int>(*host.failure()),
           static_cast<int>(SessionFailure::UnsupportedProtocolRevision));
  const auto error_controls = decode_controls(host_to_device);
  CHECK_EQ(error_controls.size(), 1U);
  CHECK_EQ(static_cast<int>(error_controls[0].opcode),
           static_cast<int>(ControlOpcode::ProtocolError));
  CHECK_EQ(error_controls[0].body,
           std::vector<std::uint8_t>{static_cast<std::uint8_t>(
               SessionFailure::UnsupportedProtocolRevision)});

  device.pump();
  CHECK(device.failure().has_value());
  CHECK_EQ(static_cast<int>(*device.failure()),
           static_cast<int>(SessionFailure::UnsupportedProtocolRevision));
}

void test_host_cannot_send_new_stream_video_before_committed() {
  ManualClock clock;
  BytePipe host_to_device;
  BytePipe device_to_host;
  DirectedIo host_io(device_to_host, host_to_device);
  DirectedIo device_io(host_to_device, device_to_host);

  HostSessionConfig host_config;
  host_config.capabilities = host_capabilities();
  host_config.video_stream_id = 0x55555555;
  DeviceSessionConfig device_config;
  device_config.session_nonce = 0x66666666;
  device_config.capabilities = device_capabilities();

  HostSession host(host_io, clock, host_config);
  DeviceSession device(device_io, clock, device_config);
  host.start();
  device.start();
  device.pump();
  host.pump();
  CHECK_EQ(static_cast<int>(host.state()), static_cast<int>(SessionState::AwaitingReady));
  CHECK_EQ(host.send_video_frame(std::vector<std::uint8_t>{0x01}, 1, true),
           VideoSendStatus::NotStreaming);

  device.pump();
  host.pump();
  CHECK_EQ(static_cast<int>(host.state()),
           static_cast<int>(SessionState::AwaitingCommitted));
  CHECK_EQ(host.send_video_frame(std::vector<std::uint8_t>{0x02}, 2, true),
           VideoSendStatus::NotStreaming);

  const auto types = decode_message_types(host_to_device);
  CHECK_EQ(std::count(types.begin(), types.end(),
                      deskmate::protocol::MessageType::Video),
           0);
}

void test_duplicate_prepare_is_idempotent_and_non_destructive() {
  RecordingBoundary boundary;
  SessionPair pair(default_host_config(), default_device_config(), &boundary);
  drive_to_host_awaiting_ready(pair);
  pair.device.pump();
  CHECK_EQ(boundary.prepare_calls, 1);
  CHECK_EQ(boundary.commit_calls, 0);
  CHECK(!boundary.stream_active);
  CHECK(!pair.device.negotiated_stream().has_value());
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingCommit));

  ControlMessage duplicate;
  duplicate.opcode = ControlOpcode::StreamPrepare;
  duplicate.proto_rev = deskmate::protocol::kProtocolRevision;
  duplicate.config_id = 1;
  const auto body = deskmate::protocol::encode_stream_profile(StreamProfile{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}});
  CHECK(body);
  duplicate.body = body.value();
  append_control(pair.host_to_device, 0x88888888, 0, 90, duplicate);

  pair.device.pump();
  CHECK_EQ(boundary.prepare_calls, 1);
  CHECK_EQ(boundary.commit_calls, 0);
  CHECK(!boundary.stream_active);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingCommit));
  const auto controls = decode_controls(pair.device_to_host);
  CHECK_EQ(controls.size(), 3U);
  CHECK_EQ(static_cast<int>(controls[1].opcode),
           static_cast<int>(ControlOpcode::StreamReady));
  CHECK_EQ(static_cast<int>(controls[2].opcode),
           static_cast<int>(ControlOpcode::StreamReady));

  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::AwaitingCommitted));
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingFirstIdr));
  CHECK_EQ(boundary.commit_calls, 1);
  CHECK(boundary.stream_active);
  CHECK_EQ(boundary.committed_config_id, 1U);
  CHECK_EQ(boundary.committed_stream_id, 0x77777777U);
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
}

void test_commit_failure_is_explicit_and_never_sends_committed() {
  RecordingBoundary boundary;
  boundary.commit_result = BoundaryResult::Failed;
  SessionPair pair(default_host_config(), default_device_config(), &boundary);
  drive_to_committed(pair);

  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::CommitFailed));
  CHECK_EQ(boundary.commit_calls, 1);
  CHECK(!pair.device.negotiated_stream().has_value());
  const auto device_controls = decode_controls(pair.device_to_host);
  CHECK(std::none_of(device_controls.begin(), device_controls.end(),
                     [](const ControlMessage& control) {
                       return control.opcode == ControlOpcode::StreamCommitted;
                     }));
  CHECK_EQ(static_cast<int>(device_controls.back().opcode),
           static_cast<int>(ControlOpcode::ProtocolError));
  CHECK_EQ(device_controls.back().body,
           std::vector<std::uint8_t>{
               static_cast<std::uint8_t>(SessionFailure::CommitFailed)});

  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::CommitFailed));
}

void test_display_error_during_prepare_is_explicit_and_terminates() {
  RecordingBoundary boundary;
  boundary.prepare_result = BoundaryResult::DisplayError;
  SessionPair pair(default_host_config(), default_device_config(), &boundary);
  drive_to_host_awaiting_ready(pair);
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::DisplayError));
  CHECK_EQ(boundary.prepare_calls, 1);
  CHECK_EQ(boundary.commit_calls, 0);
  CHECK(!boundary.stream_active);
  CHECK(!pair.device.negotiated_stream().has_value());

  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::DisplayError));
}

void test_device_ignores_p_frames_until_matching_stream_keyframe() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_committed(pair);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingFirstIdr));

  append_video(pair.host_to_device, 0x88888888, 0x77777777, 1, {0x10, 0x11}, 0);
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingFirstIdr));
  CHECK(pair.device.take_video_frames().empty());

  pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs - 1);
  append_video(pair.host_to_device, 0x88888888, 0x77777777, 2,
               {0x20, 0x21, 0x22}, deskmate::protocol::kFlagKeyFrame);
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 2U);
  CHECK_EQ(frames[0].payload,
           std::vector<std::uint8_t>({0x20, 0x21, 0x22}));
}

void test_device_discards_stale_nonce_and_stream_video() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_committed(pair);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x30}, 1, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(pair.device.take_video_frames().size(), 1U);

  append_video(pair.host_to_device, 0x99999999, 0x77777777, 2, {0x40},
               deskmate::protocol::kFlagKeyFrame);
  append_video(pair.host_to_device, 0x88888888, 0xAAAAAAAA, 3, {0x50},
               deskmate::protocol::kFlagKeyFrame);
  append_video(pair.host_to_device, 0x88888888, 0x77777777, 2, {0x60}, 0);
  pair.device.pump();

  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 2U);
  CHECK_EQ(frames[0].payload, std::vector<std::uint8_t>({0x60}));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
}

void test_device_gates_old_recovery_epoch_and_retries_same_id() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_committed(pair);

  CHECK_EQ(pair.host.send_video_frame(
               std::vector<std::uint8_t>{0x10, 0x11}, 1, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 1U);
  CHECK(pair.device.last_good_frame().has_value());
  CHECK_EQ(pair.device.last_good_frame()->header.seq, 1U);
  CHECK(!pair.device.recovery_gated());

  const auto controls_before =
      decode_controls(pair.device_to_host).size();
  append_video(pair.host_to_device, 0x88888888, 0x77777777, 3, {0x30}, 0);
  pair.device.pump();
  CHECK(pair.device.take_video_frames().empty());
  CHECK(pair.device.recovery_gated());
  CHECK(pair.device.recovery_id().has_value());
  CHECK_EQ(*pair.device.recovery_id(), 1U);
  CHECK_EQ(pair.device.last_good_frame()->header.seq, 1U);

  auto controls = decode_controls(pair.device_to_host);
  CHECK_EQ(controls.size(), controls_before + 1U);
  CHECK_EQ(static_cast<int>(controls.back().opcode),
           static_cast<int>(ControlOpcode::RequestIdr));
  CHECK_EQ(controls.back().body,
           std::vector<std::uint8_t>({0x01, 0x00, 0x00, 0x00}));

  pair.clock.advance_ns(deskmate::protocol::kDefaultRecoveryRetryNs - 1);
  pair.device.pump();
  CHECK_EQ(decode_controls(pair.device_to_host).size(),
           controls_before + 1U);
  pair.clock.advance_ns(1);
  pair.device.pump();
  controls = decode_controls(pair.device_to_host);
  CHECK_EQ(controls.size(), controls_before + 2U);
  CHECK_EQ(static_cast<int>(controls.back().opcode),
           static_cast<int>(ControlOpcode::RequestIdr));
  CHECK_EQ(controls.back().body,
           std::vector<std::uint8_t>({0x01, 0x00, 0x00, 0x00}));

  pair.host.pump();
  CHECK(pair.host.pending_idr_request().has_value());
  CHECK_EQ(pair.host.pending_idr_request()->recovery_id, 1U);

  append_recovery_video(pair.host_to_device, 0x88888888, 0x77777777, 4,
                        {0x40}, 2);
  pair.device.pump();
  CHECK(pair.device.take_video_frames().empty());
  CHECK(pair.device.recovery_gated());
  CHECK_EQ(pair.device.last_good_frame()->header.seq, 1U);

  append_recovery_video(pair.host_to_device, 0x88888888, 0x77777777, 5,
                        {0x50, 0x51}, 1);
  pair.device.pump();
  frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 5U);
  CHECK_EQ(frames[0].payload,
           std::vector<std::uint8_t>({0x50, 0x51}));
  CHECK(!pair.device.recovery_gated());
  CHECK(pair.device.last_good_frame().has_value());
  CHECK_EQ(pair.device.last_good_frame()->header.seq, 5U);

  append_video(pair.host_to_device, 0x88888888, 0x77777777, 7, {0x70}, 0);
  pair.device.pump();
  CHECK(pair.device.recovery_gated());
  CHECK(pair.device.recovery_id().has_value());
  CHECK_EQ(*pair.device.recovery_id(), 2U);
  CHECK_EQ(pair.device.last_good_frame()->header.seq, 5U);
  controls = decode_controls(pair.device_to_host);
  CHECK_EQ(static_cast<int>(controls.back().opcode),
           static_cast<int>(ControlOpcode::RequestIdr));
  CHECK_EQ(controls.back().body,
           std::vector<std::uint8_t>({0x02, 0x00, 0x00, 0x00}));

  append_recovery_video(pair.host_to_device, 0x88888888, 0x77777777, 8,
                        {0x80}, 2);
  pair.device.pump();
  frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 8U);
  CHECK(!pair.device.recovery_gated());
}

void test_host_recovery_idr_resumes_gated_device() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_committed(pair);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x10}, 1, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(pair.device.take_video_frames().size(), 1U);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x20}, 2, false),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.host_to_device.clear();
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x30}, 3, false),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK(pair.device.recovery_gated());
  CHECK(pair.device.take_video_frames().empty());

  pair.host.pump();
  CHECK(pair.host.pending_idr_request().has_value());
  CHECK_EQ(pair.host.pending_idr_request()->recovery_id, 1U);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x40, 0x41}, 4,
                                      true),
           VideoSendStatus::Sent);
  pair.host.pump();
  CHECK(!pair.host.pending_idr_request().has_value());
  pair.device.pump();
  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 4U);
  CHECK(frames[0].recovery_id.has_value());
  CHECK_EQ(*frames[0].recovery_id, 1U);
  CHECK_EQ(frames[0].payload,
           std::vector<std::uint8_t>({0x40, 0x41}));
  CHECK(!pair.device.recovery_gated());
  CHECK_EQ(pair.device.last_good_frame()->header.seq, 4U);
}

void test_recovery_idr_in_same_batch_suppresses_idle_request() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_committed(pair);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x10}, 1, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(pair.device.take_video_frames().size(), 1U);
  const auto controls_before = decode_controls(pair.device_to_host).size();

  append_video(pair.host_to_device, 0x88888888, 0x77777777, 3, {0x30}, 0);
  append_recovery_video(pair.host_to_device, 0x88888888, 0x77777777, 4,
                        {0x40}, 1);
  pair.device.pump();

  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 4U);
  CHECK(!pair.device.recovery_gated());
  CHECK_EQ(decode_controls(pair.device_to_host).size(), controls_before);
}

void test_host_congestion_drops_unstarted_gop_and_recovers_with_new_idr() {
  HostSessionConfig host_config = default_host_config();
  host_config.limits.video_fragment_payload = 2;
  host_config.scheduler.max_video_urbs = 1;
  host_config.scheduler.max_pending_video_bytes = 80;
  SessionPair pair(host_config, default_device_config());
  drive_to_committed(pair);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x10}, 1, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(pair.device.take_video_frames().size(), 1U);

  CHECK_EQ(pair.host.send_video_frame(
               std::vector<std::uint8_t>{0x20, 0x21, 0x22, 0x23}, 2, false),
           VideoSendStatus::Sent);
  pair.host.pump();
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x30, 0x31}, 3,
                                      false),
           VideoSendStatus::Sent);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x40, 0x41}, 4,
                                      false),
           VideoSendStatus::IdrRequired);
  CHECK(pair.host.pending_idr_request().has_value());
  CHECK_EQ(pair.host.pending_idr_request()->recovery_id, 1U);

  pair.host.pump();
  pair.device.pump();
  auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 2U);
  CHECK_EQ(pair.device.last_good_frame()->header.seq, 2U);
  CHECK(!pair.device.recovery_gated());

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x50, 0x51}, 5,
                                      true),
           VideoSendStatus::Sent);
  pair.host.pump();
  CHECK(!pair.host.pending_idr_request().has_value());
  pair.host.pump();
  pair.host.pump();
  pair.device.pump();
  frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 5U);
  CHECK(frames[0].recovery_id.has_value());
  CHECK_EQ(*frames[0].recovery_id, 1U);
  CHECK(!pair.device.recovery_gated());
  CHECK_EQ(pair.device.last_good_frame()->header.seq, 5U);
}

void test_host_oldest_unsent_frame_age_triggers_recovery() {
  HostSessionConfig host_config = default_host_config();
  host_config.limits.video_fragment_payload = 2;
  host_config.scheduler.max_video_urbs = 1;
  host_config.scheduler.max_pending_video_bytes = 1'000'000;
  host_config.scheduler.max_oldest_unsent_frame_age_ns = 10'000'000;
  SessionPair pair(host_config, default_device_config());
  drive_to_committed(pair);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x10}, 1, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(pair.device.take_video_frames().size(), 1U);

  CHECK_EQ(pair.host.send_video_frame(
               std::vector<std::uint8_t>{0x20, 0x21, 0x22, 0x23}, 2, false),
           VideoSendStatus::Sent);
  pair.host.pump();
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x30, 0x31}, 3,
                                      false),
           VideoSendStatus::Sent);
  CHECK(!pair.host.pending_idr_request().has_value());

  pair.clock.advance_ns(10'000'000);
  pair.host.pump();
  CHECK(pair.host.pending_idr_request().has_value());
  CHECK_EQ(pair.host.pending_idr_request()->recovery_id, 1U);
  pair.device.pump();
  auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 2U);
  CHECK(!pair.device.recovery_gated());

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x40, 0x41}, 4,
                                      true),
           VideoSendStatus::Sent);
  pair.host.pump();
  CHECK(!pair.host.pending_idr_request().has_value());
  pair.host.pump();
  pair.host.pump();
  pair.device.pump();
  frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 4U);
  CHECK(frames[0].recovery_id.has_value());
  CHECK_EQ(*frames[0].recovery_id, 1U);
  CHECK(!pair.device.recovery_gated());
  CHECK_EQ(pair.device.last_good_frame()->header.seq, 4U);
}

void test_multifragment_congestion_idr_delivered_one_fragment_per_pump_does_not_loop() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_committed(pair);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x10}, 1, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(pair.device.take_video_frames().size(), 1U);

  const auto controls_before = decode_controls(pair.device_to_host).size();

  // Build a 4-fragment Host congestion recovery IDR with a seq gap (seq=5 after
  // seq=1) and a Host-side recovery_id (3) that differs from Device's next id (1).
  deskmate::protocol::VideoFrameToSend idr;
  idr.session_nonce = 0x88888888;
  idr.video_stream_id = 0x77777777;
  idr.seq = 5;
  idr.timestamp_us = 5000;
  idr.flags = deskmate::protocol::kFlagKeyFrame |
              deskmate::protocol::kFlagRecoveryIdr;
  idr.recovery_id = 3;
  idr.payload = {0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8};
  auto fragments = deskmate::protocol::encode_video_fragments(idr, 4);
  CHECK(fragments);
  CHECK(fragments.value().size() >= 3U);

  // Deliver exactly one fragment per device.pump() (matching FdByteIo's 1-permit
  // poll loop on the tablet). Fragment 0 must NOT emit a premature RequestIdr.
  for (std::size_t index = 0; index + 1 < fragments.value().size(); ++index) {
    pair.host_to_device.append(fragments.value()[index]);
    pair.device.pump();
    CHECK(pair.device.take_video_frames().empty());
    CHECK_EQ(decode_controls(pair.device_to_host).size(), controls_before);
  }

  // Final fragment completes the unsolicited recovery IDR, ungates cleanly, and
  // still emits zero RequestIdr controls.
  pair.host_to_device.append(fragments.value().back());
  pair.device.pump();
  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.seq, 5U);
  CHECK_EQ(frames[0].payload, idr.payload);
  CHECK(!pair.device.recovery_gated());
  CHECK_EQ(decode_controls(pair.device_to_host).size(), controls_before);

  // Subsequent P-frame continues seamlessly without recovery.
  append_video(pair.host_to_device, 0x88888888, 0x77777777, 6, {0xB1, 0xB2}, 0);
  pair.device.pump();
  const auto next_frames = pair.device.take_video_frames();
  CHECK_EQ(next_frames.size(), 1U);
  CHECK_EQ(next_frames[0].header.seq, 6U);
  CHECK(!pair.device.recovery_gated());
  CHECK_EQ(decode_controls(pair.device_to_host).size(), controls_before);

  // If a multi-fragment unsolicited recovery IDR is interrupted mid-frame by a
  // newer frame, the device MUST emit RequestIdr (strictly above recovery_id 3).
  deskmate::protocol::VideoFrameToSend broken_idr = idr;
  broken_idr.seq = 10;
  broken_idr.recovery_id = 4;
  auto broken_fragments = deskmate::protocol::encode_video_fragments(broken_idr, 4);
  CHECK(broken_fragments);
  pair.host_to_device.append(broken_fragments.value()[0]);
  pair.device.pump();
  CHECK_EQ(decode_controls(pair.device_to_host).size(), controls_before);
  append_video(pair.host_to_device, 0x88888888, 0x77777777, 11, {0xC1}, 0);
  pair.device.pump();
  CHECK(pair.device.recovery_gated());
  const auto controls_after = decode_controls(pair.device_to_host);
  CHECK_EQ(controls_after.size(), controls_before + 1U);
  CHECK_EQ(static_cast<int>(controls_after.back().opcode),
           static_cast<int>(ControlOpcode::RequestIdr));
  CHECK(pair.device.recovery_id().has_value());
  CHECK(*pair.device.recovery_id() > 3U);
}

void test_external_recovery_idr_acknowledgement() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_committed(pair);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x10}, 1, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(pair.device.take_video_frames().size(), 1U);

  // Client requests IDR -> enters recovery gating; Host sees pending IDR.
  CHECK_EQ(static_cast<int>(pair.device.request_idr()),
           static_cast<int>(SessionCommandStatus::Ok));
  CHECK(pair.device.recovery_gated());
  CHECK(pair.device.recovery_id().has_value());
  const std::uint32_t id = *pair.device.recovery_id();

  pair.device.pump();
  pair.host.pump();
  CHECK(pair.host.pending_idr_request().has_value());
  CHECK_EQ(pair.host.pending_idr_request()->recovery_id, id);

  // Wrong recovery id must not clear Host pending IDR.
  CHECK(!pair.host.acknowledge_external_recovery_idr(id + 1U));
  CHECK(pair.host.pending_idr_request().has_value());

  // Matching external (e.g. LAN UDP+FEC) recovery IDR clears pending IDR and
  // records completion metrics cleanly.
  pair.clock.advance_ns(2'000'000ULL);
  CHECK(pair.host.acknowledge_external_recovery_idr(id));
  CHECK(!pair.host.pending_idr_request().has_value());
  CHECK_EQ(pair.host.pending_recovery_count(), 0U);
  const auto completion = pair.host.last_recovery_completion();
  CHECK(completion.has_value());
  CHECK_EQ(completion->recovery_id, id);
  CHECK(completion->has_completed);
  CHECK_EQ(completion->first_write_at_ns - completion->requested_at_ns,
           2'000'000ULL);
  // Idempotent second call returns false.
  CHECK(!pair.host.acknowledge_external_recovery_idr(id));

  // Client acknowledges external UDP recovery IDR -> clears recovery gate and
  // stops redundant RequestIdr retries.
  const auto controls_before = decode_controls(pair.device_to_host).size();
  CHECK(pair.device.acknowledge_external_recovery_idr());
  CHECK(!pair.device.recovery_gated());
  CHECK(!pair.device.acknowledge_external_recovery_idr());
  pair.clock.advance_ns(deskmate::protocol::kRecoveryRetryNs * 2U);
  pair.device.pump();
  CHECK_EQ(decode_controls(pair.device_to_host).size(), controls_before);
}

void test_device_rejects_prepare_revision_mismatch() {
  ManualClock clock;
  BytePipe host_to_device;
  BytePipe device_to_host;
  DirectedIo device_io(host_to_device, device_to_host);
  DeviceSessionConfig device_config = default_device_config();
  DeviceSession device(device_io, clock, device_config);
  device.start();

  ControlMessage prepare;
  prepare.opcode = ControlOpcode::StreamPrepare;
  prepare.proto_rev = deskmate::protocol::kProtocolRevision + 1;
  prepare.config_id = 1;
  const auto body = deskmate::protocol::encode_stream_profile(StreamProfile{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}});
  CHECK(body);
  prepare.body = body.value();
  append_control(host_to_device, device_config.session_nonce, 0, 1, prepare);
  device.pump();

  CHECK_EQ(static_cast<int>(device.state()), static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*device.failure()),
           static_cast<int>(SessionFailure::UnsupportedProtocolRevision));
  const auto controls = decode_controls(device_to_host);
  CHECK(!controls.empty());
  CHECK_EQ(static_cast<int>(controls.back().opcode),
           static_cast<int>(ControlOpcode::ProtocolError));
  CHECK_EQ(controls.back().body,
           std::vector<std::uint8_t>{static_cast<std::uint8_t>(
               SessionFailure::UnsupportedProtocolRevision)});
}

void test_different_config_id_does_not_repeat_prepare_or_switch_stream() {
  RecordingBoundary boundary;
  SessionPair pair(default_host_config(), default_device_config(), &boundary);
  drive_to_host_awaiting_ready(pair);
  pair.device.pump();
  CHECK_EQ(boundary.prepare_calls, 1);

  ControlMessage replacement = ControlMessage{
      ControlOpcode::StreamPrepare,
      deskmate::protocol::kProtocolRevision,
      2,
      {},
  };
  const auto body = deskmate::protocol::encode_stream_profile(StreamProfile{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}});
  CHECK(body);
  replacement.body = body.value();
  append_control(pair.host_to_device, 0x88888888, 0, 91, replacement);
  pair.device.pump();

  CHECK_EQ(boundary.prepare_calls, 1);
  CHECK_EQ(boundary.commit_calls, 0);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::UnexpectedMessage));
  CHECK(!pair.device.negotiated_stream().has_value());
}

void test_display_error_during_commit_is_explicit() {
  RecordingBoundary boundary;
  boundary.commit_result = BoundaryResult::DisplayError;
  SessionPair pair(default_host_config(), default_device_config(), &boundary);
  drive_to_committed(pair);

  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.device.failure()),
           static_cast<int>(SessionFailure::DisplayError));
  CHECK_EQ(boundary.commit_calls, 1);
  CHECK(!boundary.stream_active);
  const auto controls = decode_controls(pair.device_to_host);
  CHECK(std::none_of(controls.begin(), controls.end(),
                     [](const ControlMessage& control) {
                       return control.opcode == ControlOpcode::StreamCommitted;
                     }));
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Failed));
  CHECK_EQ(static_cast<int>(*pair.host.failure()),
           static_cast<int>(SessionFailure::DisplayError));
}

void test_session_payload_helpers_round_trip_and_reject_bad_encodings() {
  const CapabilitySet capabilities = host_capabilities();
  const auto encoded = deskmate::protocol::encode_capabilities(capabilities);
  CHECK(encoded);
  const auto device_encoded =
      deskmate::protocol::encode_capabilities(device_capabilities());
  CHECK(device_encoded);
  CHECK_EQ(device_encoded.value(),
           std::vector<std::uint8_t>({1, 1, 1, 1, 1, 1, 0x80, 0x07, 0xB0, 0x04,
                                      0x3C, 0x00}));
  const auto decoded = deskmate::protocol::decode_capabilities(encoded.value());
  CHECK(decoded);
  CHECK_EQ(decoded.value().encoders, capabilities.encoders);
  CHECK_EQ(decoded.value().pixel_formats, capabilities.pixel_formats);
  CHECK_EQ(decoded.value().resolutions, capabilities.resolutions);

  CHECK(!deskmate::protocol::decode_capabilities(
      std::span<const std::uint8_t>(encoded.value()).first(3)));
  std::vector<std::uint8_t> too_many = encoded.value();
  too_many[1] = 9;
  CHECK(!deskmate::protocol::decode_capabilities(too_many));
  std::vector<std::uint8_t> wrong_version = encoded.value();
  wrong_version[0] = 2;
  CHECK(!deskmate::protocol::decode_capabilities(wrong_version));

  const StreamProfile profile{
      VideoEncoder::Hevc, PixelFormat::P010, DisplayResolution{2560, 1600, 60}};
  const auto profile_body = deskmate::protocol::encode_stream_profile(profile);
  CHECK(profile_body);
  CHECK_EQ(profile_body.value(),
           std::vector<std::uint8_t>({1, 2, 2, 0x00, 0x0A, 0x40, 0x06, 0x3C, 0x00}));
  const auto profile_decoded =
      deskmate::protocol::decode_stream_profile(profile_body.value());
  CHECK(profile_decoded);
  CHECK(profile_decoded.value() == profile);
  CHECK(!deskmate::protocol::decode_stream_profile(
      std::span<const std::uint8_t>(profile_body.value()).first(8)));
  std::vector<std::uint8_t> zero_resolution = profile_body.value();
  zero_resolution[3] = 0;
  zero_resolution[4] = 0;
  CHECK(!deskmate::protocol::decode_stream_profile(zero_resolution));
}

void test_pause_acks_immediately_stops_host_intent_and_resume_renegotiates() {
  RecordingBoundary boundary;
  RecordingHostBoundary host_boundary;
  SessionPair pair(default_host_config(), default_device_config(), &boundary,
                   &host_boundary);
  drive_to_committed(pair);
  CHECK(host_boundary.capture_encoding_intent);
  CHECK(host_boundary.input_injection_intent);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x10}, 1, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.device.take_video_frames().size(), 1U);

  CHECK_EQ(pair.host.pause(), SessionCommandStatus::Ok);
  CHECK_EQ(static_cast<int>(pair.host.state()), static_cast<int>(SessionState::Paused));
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x11}, 2, false),
           VideoSendStatus::Paused);

  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()), static_cast<int>(SessionState::Paused));
  const auto device_controls = decode_controls(pair.device_to_host);
  CHECK(!device_controls.empty());
  CHECK_EQ(static_cast<int>(device_controls.back().opcode),
           static_cast<int>(ControlOpcode::PauseAck));
  pair.host.pump();
  CHECK(pair.host.pause_acknowledged());

  const StreamProfile resumed_profile{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  CHECK_EQ(pair.host.resume(resumed_profile, 2, 0x99999999),
           SessionCommandStatus::Ok);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();

  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingFirstIdr));
  CHECK(!host_boundary.capture_encoding_intent);
  CHECK(!host_boundary.input_injection_intent);
  CHECK(pair.host.negotiated_stream().has_value());
  CHECK_EQ(pair.host.negotiated_stream()->config_id, 1U);

  const auto host_controls = decode_controls(pair.host_to_device);
  CHECK(std::any_of(host_controls.begin(), host_controls.end(),
                    [](const ControlMessage& control) {
                      return control.opcode == ControlOpcode::Resume;
                    }));
  CHECK(std::any_of(host_controls.begin(), host_controls.end(),
                    [](const ControlMessage& control) {
                      return control.opcode == ControlOpcode::StreamPrepare &&
                             control.config_id == 2;
                    }));
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x12}, 3, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(host_boundary.capture_encoding_intent);
  CHECK(host_boundary.input_injection_intent);
  CHECK_EQ(pair.host.negotiated_stream()->config_id, 2U);
  CHECK_EQ(pair.host.negotiated_stream()->video_stream_id, 0x99999999U);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.device.take_video_frames().size(), 1U);
}

void test_heartbeat_emits_each_second_and_three_second_silence_fails() {
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_committed(pair);
    pair.clock.advance_ns(deskmate::protocol::kHeartbeatIntervalNs);
    pair.host.pump();
    const auto controls = decode_controls(pair.host_to_device);
    CHECK(std::count_if(controls.begin(), controls.end(),
                        [](const ControlMessage& control) {
                          return control.opcode == ControlOpcode::Heartbeat;
                        }) == 1);
  }
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_committed(pair);
    pair.clock.advance_ns(deskmate::protocol::kPeerSilenceTimeoutNs);
    pair.host.pump();
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Failed));
    CHECK_EQ(static_cast<int>(*pair.host.failure()),
             static_cast<int>(SessionFailure::HeartbeatTimeout));
  }
}

void test_streaming_reconfiguration_keeps_old_until_committed_and_is_idempotent() {
  RecordingBoundary boundary;
  SessionPair pair(default_host_config(), default_device_config(), &boundary);
  drive_to_streaming_with_first_idr(pair);
  CHECK(pair.host.negotiated_stream().has_value());
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();

  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  CHECK_EQ(pair.host.reconfigure(replacement, 2, 0xABCDEF01),
           SessionCommandStatus::Ok);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK(pair.host.negotiated_stream().has_value());
  CHECK(*pair.host.negotiated_stream() == old_stream);
  CHECK_EQ(pair.host.reconfigure(replacement, 2, 0xABCDEF01),
           SessionCommandStatus::Duplicate);
  CHECK_EQ(boundary.prepare_calls, 1);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x02}, 2, false),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(boundary.prepare_calls, 2);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK(pair.device.negotiated_stream().has_value());
  CHECK(*pair.device.negotiated_stream() == old_stream);

  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK_EQ(pair.host.negotiated_stream()->video_stream_id, old_stream.video_stream_id);
  CHECK_EQ(pair.host.negotiated_stream()->config_id, old_stream.config_id);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingFirstIdr));
  CHECK(pair.device.negotiated_stream().has_value());
  CHECK(*pair.device.negotiated_stream() == old_stream);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x03}, 3, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.host.negotiated_stream()->video_stream_id, 0xABCDEF01U);
  CHECK_EQ(pair.host.negotiated_stream()->config_id, 2U);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.device.negotiated_stream()->config_id, 2U);
  CHECK_EQ(pair.device.negotiated_stream()->video_stream_id, 0xABCDEF01U);

  CHECK_EQ(pair.host.reconfigure(replacement, 2, 0xABCDEF01),
           SessionCommandStatus::Duplicate);
  CHECK_EQ(boundary.prepare_calls, 2);
  CHECK_EQ(boundary.commit_calls, 2);
  CHECK_EQ(boundary.discard_calls, 0);
  CHECK_EQ(boundary.rollback_calls, 0);
}

void test_reconfiguration_failure_keeps_old_stream() {
  RecordingBoundary boundary;
  SessionPair pair(default_host_config(), default_device_config(), &boundary);
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  boundary.prepare_result = BoundaryResult::Failed;

  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  CHECK_EQ(pair.host.reconfigure(replacement, 2, 0x12345678),
           SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();

  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(pair.device.negotiated_stream().has_value());
  CHECK(*pair.device.negotiated_stream() == old_stream);
  CHECK_EQ(boundary.prepare_calls, 2);
  CHECK_EQ(boundary.discard_calls, 0);

  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(pair.host.reconfiguration().has_value());
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::Failed));
  CHECK(pair.host.negotiated_stream().has_value());
  CHECK(*pair.host.negotiated_stream() == old_stream);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x04}, 4, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.video_stream_id, old_stream.video_stream_id);
}

void test_device_does_not_final_ack_a_rolled_back_candidate() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateConfigId = 2;
  constexpr std::uint32_t kCandidateStreamId = 0x60000025;

  drive_to_reconfiguration_pending_idr(pair, replacement, kCandidateConfigId,
                                       kCandidateStreamId);
  pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(*pair.device.negotiated_stream() == old_stream);

  const auto final_ack_count = [&pair] {
    const auto controls = decode_controls(pair.device_to_host);
    return std::count_if(
        controls.begin(), controls.end(),
        [](const ControlMessage& control) {
          return control.opcode == ControlOpcode::StreamCommitted &&
                 control.config_id == 2U && control.body.size() == 5;
        });
  };
  const auto before = final_ack_count();

  // The Host retransmits the candidate commit after the Device already rolled
  // back. The Device must not answer with a final (5-byte) ACK for a stream it
  // is no longer switching to.
  ControlMessage stale_commit;
  stale_commit.opcode = ControlOpcode::StreamCommit;
  stale_commit.config_id = kCandidateConfigId;
  stale_commit.body = {0x25, 0x00, 0x00, 0x60};
  append_control(pair.host_to_device, 0x88888888, kCandidateStreamId, 520,
                 stale_commit);
  pair.device.pump();
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(final_ack_count(), before);
}

void test_device_initial_idr_timeout_rolls_back_without_terminating_host() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};

  drive_to_reconfiguration_pending_idr(pair, replacement, 2, 0x60000001);
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingFirstIdr));
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));

  pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
  pair.device.pump();
  pair.host.pump();

  CHECK(!pair.device.is_terminal());
  CHECK(!pair.host.is_terminal());
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(pair.device.negotiated_stream().has_value());
  CHECK(pair.host.negotiated_stream().has_value());
  CHECK(*pair.device.negotiated_stream() == old_stream);
  CHECK(*pair.host.negotiated_stream() == old_stream);
  CHECK(pair.host.reconfiguration().has_value());
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::Failed));
  CHECK_EQ(static_cast<int>(*pair.host.reconfiguration()->failure),
           static_cast<int>(SessionFailure::InitialIdrTimeout));

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x61}, 61, false),
           VideoSendStatus::IdrRequired);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x61}, 61, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(!pair.device.failure().has_value());
  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.video_stream_id, old_stream.video_stream_id);
}

void test_host_waits_for_device_idr_timeout_before_rollback() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};

  drive_to_reconfiguration_pending_idr(pair, replacement, 2, 0x60000002);
  pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
  pair.host.pump();

  CHECK(!pair.host.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK(*pair.host.negotiated_stream() == old_stream);

  pair.device.pump();
  pair.host.pump();

  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(*pair.host.negotiated_stream() == old_stream);
  CHECK(*pair.device.negotiated_stream() == old_stream);
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::Failed));
  CHECK_EQ(static_cast<int>(*pair.host.reconfiguration()->failure),
           static_cast<int>(SessionFailure::InitialIdrTimeout));

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x62}, 62, false),
           VideoSendStatus::IdrRequired);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x62}, 62, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.video_stream_id, old_stream.video_stream_id);
}

void test_candidate_frames_are_discarded_when_reconfiguration_times_out() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};

  drive_to_reconfiguration_pending_idr(pair, replacement, 2, 0x60000005);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x63}, 63, true),
           VideoSendStatus::Sent);
  CHECK_EQ(count_video_packets_for_stream(pair.host_to_device, 0x60000005), 0U);

  pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
  pair.device.pump();
  pair.host.pump();

  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(count_video_packets_for_stream(pair.host_to_device, 0x60000005), 0U);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x64}, 64, false),
           VideoSendStatus::IdrRequired);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x64}, 64, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  const auto frames = pair.device.take_video_frames();
  CHECK_EQ(frames.size(), 1U);
  CHECK_EQ(frames[0].header.video_stream_id, old_stream.video_stream_id);
}

void test_duplicate_commit_before_first_idr_does_not_confirm_switch() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateConfigId = 2;
  constexpr std::uint32_t kCandidateStreamId = 0x60000006;

  drive_to_reconfiguration_pending_idr(pair, replacement, kCandidateConfigId,
                                       kCandidateStreamId);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingFirstIdr));

  ControlMessage duplicate_commit;
  duplicate_commit.opcode = ControlOpcode::StreamCommit;
  duplicate_commit.config_id = kCandidateConfigId;
  duplicate_commit.body = {0x06, 0x00, 0x00, 0x60};
  append_control(pair.host_to_device, 0x88888888, kCandidateStreamId, 401,
                 duplicate_commit);
  pair.device.pump();
  pair.host.pump();

  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::AwaitingFirstIdr));
  CHECK_EQ(pair.host.negotiated_stream()->config_id, 1U);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x65}, 65, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.host.negotiated_stream()->config_id, kCandidateConfigId);
  CHECK_EQ(pair.device.negotiated_stream()->video_stream_id, kCandidateStreamId);
}

void test_late_ack_from_failed_configuration_is_ignored() {
  RecordingBoundary boundary;
  SessionPair pair(default_host_config(), default_device_config(), &boundary);
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kFailedConfigId = 2;
  constexpr std::uint32_t kFailedStreamId = 0x60000020;
  constexpr std::uint32_t kNewConfigId = 3;
  constexpr std::uint32_t kNewStreamId = 0x60000021;

  boundary.prepare_result = BoundaryResult::Failed;
  CHECK_EQ(pair.host.reconfigure(replacement, kFailedConfigId, kFailedStreamId),
           SessionCommandStatus::Ok);
  for (int cycle = 0; cycle < 3; ++cycle) {
    pair.host.pump();
    pair.device.pump();
    pair.host.pump();
  }
  CHECK(!pair.host.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK(*pair.host.negotiated_stream() == old_stream);
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::Failed));
  CHECK_EQ(pair.host.reconfiguration()->config_id, kFailedConfigId);

  boundary.prepare_result = BoundaryResult::Ok;
  CHECK_EQ(pair.host.reconfigure(replacement, kNewConfigId, kNewStreamId),
           SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->config_id),
           static_cast<int>(kNewConfigId));

  // A stale ACK for the failed candidate must not be mistaken for the ACK of
  // the running configuration.
  append_commit_ack(pair.device_to_host, 0x88888888, kFailedConfigId,
                    kFailedStreamId, 500, false);
  append_commit_ack(pair.device_to_host, 0x88888888, kFailedConfigId,
                    kFailedStreamId, 501, true);
  pair.host.pump();
  CHECK(!pair.host.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::AwaitingFirstIdr));
  CHECK_EQ(pair.host.reconfiguration()->config_id, kNewConfigId);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x69}, 69, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.host.negotiated_stream()->config_id, kNewConfigId);
  CHECK_EQ(pair.host.negotiated_stream()->video_stream_id, kNewStreamId);
}

void test_duplicate_committed_after_switch_is_idempotent() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateConfigId = 2;
  constexpr std::uint32_t kCandidateStreamId = 0x60000007;

  drive_to_reconfiguration_pending_idr(pair, replacement, kCandidateConfigId,
                                       kCandidateStreamId);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x66}, 66, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));

  ControlMessage duplicate_commit;
  duplicate_commit.opcode = ControlOpcode::StreamCommit;
  duplicate_commit.config_id = kCandidateConfigId;
  duplicate_commit.body = {0x07, 0x00, 0x00, 0x60};
  append_control(pair.host_to_device, 0x88888888, kCandidateStreamId, 402,
                 duplicate_commit);
  pair.device.pump();
  pair.host.pump();

  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.host.negotiated_stream()->video_stream_id, kCandidateStreamId);
}

void test_duplicate_stream_ready_while_awaiting_first_idr_is_idempotent() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateConfigId = 2;
  constexpr std::uint32_t kCandidateStreamId = 0x60000022;

  drive_to_reconfiguration_pending_idr(pair, replacement, kCandidateConfigId,
                                       kCandidateStreamId);
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::AwaitingFirstIdr));

  // A duplicate STREAM_READY from the Device (e.g. a retransmission) must not
  // push the Host back to AwaitingCommitted while the Device already accepted
  // the commit.
  ControlMessage duplicate_ready;
  duplicate_ready.opcode = ControlOpcode::StreamReady;
  duplicate_ready.proto_rev = deskmate::protocol::kProtocolRevision;
  duplicate_ready.config_id = kCandidateConfigId;
  const auto profile_body =
      deskmate::protocol::encode_stream_profile(replacement);
  CHECK(profile_body);
  duplicate_ready.body = profile_body.value();
  append_control(pair.device_to_host, 0x88888888, 0, 510, duplicate_ready);
  pair.host.pump();

  CHECK(!pair.host.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::AwaitingFirstIdr));

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x6A}, 70, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.host.negotiated_stream()->video_stream_id, kCandidateStreamId);
}

void test_duplicate_first_commit_ack_does_not_complete_reconfiguration() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const NegotiatedStream old_stream = *pair.host.negotiated_stream();
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateConfigId = 2;
  constexpr std::uint32_t kCandidateStreamId = 0x60000009;

  drive_to_reconfiguration_pending_idr(pair, replacement, kCandidateConfigId,
                                       kCandidateStreamId);
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::AwaitingFirstIdr));

  append_commit_ack(pair.device_to_host, 0x88888888, kCandidateConfigId,
                    kCandidateStreamId, 403, false);
  pair.host.pump();

  CHECK(!pair.host.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK(*pair.host.negotiated_stream() == old_stream);

  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x68}, 68, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.host.negotiated_stream()->video_stream_id, kCandidateStreamId);
  CHECK_EQ(pair.device.negotiated_stream()->video_stream_id, kCandidateStreamId);
}

void test_lost_first_commit_ack_is_retried_without_terminating() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateConfigId = 2;
  constexpr std::uint32_t kCandidateStreamId = 0x6000000A;

  CHECK_EQ(pair.host.reconfigure(replacement, kCandidateConfigId,
                                 kCandidateStreamId),
           SessionCommandStatus::Ok);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::AwaitingCommitted));

  pair.device_to_host.clear();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::AwaitingCommitted));

  pair.clock.advance_ns(default_host_config().scheduler.recovery_retry_ns);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();

  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
           static_cast<int>(ReconfigurationPhase::AwaitingFirstIdr));
  CHECK_EQ(static_cast<int>(pair.host.negotiated_stream()->config_id), 1);
}

void test_lost_final_commit_ack_is_retried_until_switch_is_confirmed() {
  SessionPair pair(default_host_config(), default_device_config());
  drive_to_streaming_with_first_idr(pair);
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  constexpr std::uint32_t kCandidateConfigId = 2;
  constexpr std::uint32_t kCandidateStreamId = 0x6000000B;

  drive_to_reconfiguration_pending_idr(pair, replacement, kCandidateConfigId,
                                       kCandidateStreamId);
  CHECK_EQ(pair.host.send_video_frame(std::vector<std::uint8_t>{0x69}, 69, true),
           VideoSendStatus::Sent);
  pair.host.pump();
  pair.device.pump();
  CHECK_EQ(static_cast<int>(pair.device.state()),
           static_cast<int>(SessionState::Streaming));

  pair.device_to_host.clear();
  pair.host.pump();
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Reconfiguring));

  pair.clock.advance_ns(default_host_config().scheduler.recovery_retry_ns);
  pair.host.pump();
  pair.device.pump();
  pair.host.pump();

  CHECK(!pair.host.is_terminal());
  CHECK(!pair.device.is_terminal());
  CHECK_EQ(static_cast<int>(pair.host.state()),
           static_cast<int>(SessionState::Streaming));
  CHECK_EQ(pair.host.negotiated_stream()->config_id, kCandidateConfigId);
  CHECK_EQ(pair.host.negotiated_stream()->video_stream_id, kCandidateStreamId);
}

void test_each_running_reconfiguration_stage_timeout_or_failure_preserves_old_stream() {
  const StreamProfile replacement{
      VideoEncoder::H264, PixelFormat::Nv12, DisplayResolution{1920, 1200, 60}};
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_streaming_with_first_idr(pair);
    CHECK_EQ(pair.host.reconfigure(replacement, 2, 0x20000001),
             SessionCommandStatus::Ok);
    pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
    pair.host.pump();
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Streaming));
    CHECK_EQ(pair.host.negotiated_stream()->config_id, 1U);
    CHECK_EQ(static_cast<int>(pair.host.reconfiguration()->phase),
             static_cast<int>(ReconfigurationPhase::Failed));
    CHECK_EQ(static_cast<int>(*pair.host.reconfiguration()->failure),
             static_cast<int>(SessionFailure::ReadyTimeout));
  }
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_streaming_with_first_idr(pair);
    CHECK_EQ(pair.host.reconfigure(replacement, 2, 0x20000002),
             SessionCommandStatus::Ok);
    pair.host.pump();
    pair.device.pump();
    pair.host.pump();
    pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
    pair.host.pump();
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Streaming));
    CHECK_EQ(pair.host.negotiated_stream()->config_id, 1U);
    CHECK_EQ(static_cast<int>(*pair.host.reconfiguration()->failure),
             static_cast<int>(SessionFailure::CommittedTimeout));
  }
  {
    RecordingBoundary boundary;
    SessionPair pair(default_host_config(), default_device_config(), &boundary);
    drive_to_streaming_with_first_idr(pair);
    boundary.commit_result = BoundaryResult::Failed;
    CHECK_EQ(pair.host.reconfigure(replacement, 2, 0x20000003),
             SessionCommandStatus::Ok);
    pair.host.pump();
    pair.device.pump();
    pair.host.pump();
    pair.device.pump();
    pair.host.pump();
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::Streaming));
    CHECK_EQ(pair.device.negotiated_stream()->config_id, 1U);
    CHECK_EQ(boundary.discard_calls, 1);
    CHECK_EQ(static_cast<int>(pair.host.state()),
             static_cast<int>(SessionState::Streaming));
    CHECK_EQ(pair.host.negotiated_stream()->config_id, 1U);
  }
  {
    SessionPair pair(default_host_config(), default_device_config());
    drive_to_streaming_with_first_idr(pair);
    CHECK_EQ(pair.host.reconfigure(replacement, 2, 0x20000004),
             SessionCommandStatus::Ok);
    pair.host.pump();
    pair.device.pump();
    pair.clock.advance_ns(deskmate::protocol::kHandshakeStageTimeoutNs);
    pair.device.pump();
    CHECK_EQ(static_cast<int>(pair.device.state()),
             static_cast<int>(SessionState::Streaming));
    CHECK_EQ(pair.device.negotiated_stream()->config_id, 1U);
  }
}

}  // namespace

int main() {
  const std::vector<deskmate::test::TestCase> tests{
      {"handshake selects capability intersection and accepts first IDR", test_handshake_selects_capability_intersection_and_accepts_first_idr},
      {"empty capability intersection fails both ends with protocol error", test_empty_capability_intersection_fails_both_ends_with_protocol_error},
      {"protocol revision mismatch fails both ends explicitly", test_protocol_revision_mismatch_fails_both_ends_explicitly},
      {"host cannot send new stream video before committed", test_host_cannot_send_new_stream_video_before_committed},
      {"duplicate prepare is idempotent and non-destructive", test_duplicate_prepare_is_idempotent_and_non_destructive},
      {"commit failure is explicit and never sends committed", test_commit_failure_is_explicit_and_never_sends_committed},
      {"display error during prepare is explicit and terminates", test_display_error_during_prepare_is_explicit_and_terminates},
      {"device ignores P frames until matching stream keyframe", test_device_ignores_p_frames_until_matching_stream_keyframe},
      {"device discards stale nonce and stream video", test_device_discards_stale_nonce_and_stream_video},
      {"device gates old recovery epoch and retries same id", test_device_gates_old_recovery_epoch_and_retries_same_id},
      {"host recovery IDR resumes gated device", test_host_recovery_idr_resumes_gated_device},
      {"recovery IDR in same batch suppresses idle request", test_recovery_idr_in_same_batch_suppresses_idle_request},
      {"host congestion drops unstarted GOP and recovers with new IDR", test_host_congestion_drops_unstarted_gop_and_recovers_with_new_idr},
      {"host oldest unsent frame age triggers recovery", test_host_oldest_unsent_frame_age_triggers_recovery},
      {"multifragment congestion IDR delivered one fragment per pump does not loop", test_multifragment_congestion_idr_delivered_one_fragment_per_pump_does_not_loop},
      {"external recovery IDR acknowledgement clears host and device gates", test_external_recovery_idr_acknowledgement},
      {"device rejects prepare revision mismatch", test_device_rejects_prepare_revision_mismatch},
      {"different config id does not repeat prepare or switch stream", test_different_config_id_does_not_repeat_prepare_or_switch_stream},
      {"display error during commit is explicit", test_display_error_during_commit_is_explicit},
      {"session payload helpers round trip and reject bad encodings", test_session_payload_helpers_round_trip_and_reject_bad_encodings},
      {"pause acks immediately stops host intent and resume renegotiates", test_pause_acks_immediately_stops_host_intent_and_resume_renegotiates},
      {"heartbeat emits each second and three second silence fails", test_heartbeat_emits_each_second_and_three_second_silence_fails},
      {"streaming reconfiguration keeps old until committed and is idempotent", test_streaming_reconfiguration_keeps_old_until_committed_and_is_idempotent},
      {"reconfiguration failure keeps old stream", test_reconfiguration_failure_keeps_old_stream},
      {"device does not final ack a rolled back candidate", test_device_does_not_final_ack_a_rolled_back_candidate},
      {"device initial idr timeout rolls back without terminating host", test_device_initial_idr_timeout_rolls_back_without_terminating_host},
      {"host waits for device idr timeout before rollback", test_host_waits_for_device_idr_timeout_before_rollback},
      {"candidate frames are discarded when reconfiguration times out", test_candidate_frames_are_discarded_when_reconfiguration_times_out},
      {"duplicate commit before first idr does not confirm switch", test_duplicate_commit_before_first_idr_does_not_confirm_switch},
      {"late ack from failed configuration is ignored", test_late_ack_from_failed_configuration_is_ignored},
      {"duplicate committed after switch is idempotent", test_duplicate_committed_after_switch_is_idempotent},
      {"duplicate stream ready while awaiting first idr is idempotent", test_duplicate_stream_ready_while_awaiting_first_idr_is_idempotent},
      {"duplicate first commit ack does not complete reconfiguration", test_duplicate_first_commit_ack_does_not_complete_reconfiguration},
      {"lost first commit ack is retried without terminating", test_lost_first_commit_ack_is_retried_without_terminating},
      {"lost final commit ack is retried until switch is confirmed", test_lost_final_commit_ack_is_retried_until_switch_is_confirmed},
      {"each running reconfiguration stage timeout or failure preserves old stream", test_each_running_reconfiguration_stage_timeout_or_failure_preserves_old_stream},
  };
  return deskmate::test::run_test_suite(tests, "All session handshake tests passed");
}
