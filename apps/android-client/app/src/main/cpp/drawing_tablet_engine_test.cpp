// Host-side contract test for Android ClientEngine DrawingTablet work mode,
// TabletTargetInfo snapshot exposure, and PenInputEvent queuing / delivery.
// Compiled with stub NDK headers by apps/common/tests/run_android_io_test.sh.

#include "client_engine.hpp"

#include "deskmate/clock.hpp"
#include "deskmate/session.hpp"

#include <android/native_window.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

struct ANativeWindow {
  int dummy{0};
};

extern "C" void ANativeWindow_release(ANativeWindow*) {}

namespace deskmate::android {

AudioPlayer::~AudioPlayer() = default;
bool AudioPlayer::open(std::uint32_t sample_rate_hz, std::uint8_t channels) {
  sample_rate_hz_ = sample_rate_hz;
  channels_ = channels;
  return true;
}
void AudioPlayer::set_transport_mode(bool is_lan) {
  is_lan_ = is_lan;
  ring_buffer_.set_transport_mode(is_lan);
}
void AudioPlayer::push(const std::uint8_t*, std::size_t) {}
void AudioPlayer::reset_buffer() {}
void AudioPlayer::close() {}
AudioDiagnostics AudioPlayer::diagnostics() const { return AudioDiagnostics{}; }

VideoDecoder::VideoDecoder(int wake_fd) : wake_fd_(wake_fd) {}
VideoDecoder::~VideoDecoder() = default;
bool VideoDecoder::open(const DecoderConfig& config, ANativeWindow* window,
                        std::string&, std::shared_ptr<Counters> counters) {
  config_ = config;
  window_ = window;
  counters_ = std::move(counters);
  width_.store(config.width, std::memory_order_relaxed);
  height_.store(config.height, std::memory_order_relaxed);
  open_.store(true, std::memory_order_release);
  return true;
}
void VideoDecoder::close() {
  open_.store(false, std::memory_order_release);
  window_ = nullptr;
}
bool VideoDecoder::push(std::vector<std::uint8_t>, std::int64_t, bool keyframe) {
  if (counters_ != nullptr) {
    counters_->submitted.fetch_add(1, std::memory_order_relaxed);
    if (keyframe || awaiting_keyframe_.load(std::memory_order_acquire)) {
      awaiting_keyframe_.store(false, std::memory_order_release);
      counters_->rendered.fetch_add(1, std::memory_order_relaxed);
    }
  }
  return true;
}
VideoDecoder::Stats VideoDecoder::stats() const {
  Stats s;
  s.width = width_.load(std::memory_order_relaxed);
  s.height = height_.load(std::memory_order_relaxed);
  if (counters_ != nullptr) {
    s.submitted = counters_->submitted.load(std::memory_order_relaxed);
    s.rendered = counters_->rendered.load(std::memory_order_relaxed);
    s.dropped = counters_->dropped.load(std::memory_order_relaxed);
    s.errors = counters_->errors.load(std::memory_order_relaxed);
  }
  return s;
}
std::string VideoDecoder::last_error() const { return {}; }

}  // namespace deskmate::android

namespace {

int failures = 0;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,    \
                   #condition);                                                \
      ++failures;                                                              \
      return;                                                                  \
    }                                                                          \
  } while (false)

class NonBlockingSocketIo final : public deskmate::protocol::ByteIo {
 public:
  explicit NonBlockingSocketIo(int fd) : fd_(fd) {
    const int flags = ::fcntl(fd_, F_GETFL, 0);
    if (flags >= 0) {
      (void)::fcntl(fd_, F_SETFL, flags | O_NONBLOCK);
    }
  }

  deskmate::protocol::IoResult read(
      std::span<std::uint8_t> destination) override {
    if (cancelled_.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    const ssize_t n = ::read(fd_, destination.data(), destination.size());
    if (n > 0) {
      const std::size_t count = static_cast<std::size_t>(n);
      if (capture_rx_) {
        captured_rx_.insert(captured_rx_.end(), destination.data(),
                            destination.data() + count);
      }
      return {deskmate::protocol::IoStatus::Ok, count};
    }
    if (n == 0) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    return {deskmate::protocol::IoStatus::Error, 0};
  }

  void start_capture_rx() {
    captured_rx_.clear();
    capture_rx_ = true;
  }

  const std::vector<std::uint8_t>& captured_rx() const { return captured_rx_; }

  deskmate::protocol::IoResult write(
      std::span<const std::uint8_t> source) override {
    if (cancelled_.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    const ssize_t n = ::write(fd_, source.data(), source.size());
    if (n >= 0) {
      return {deskmate::protocol::IoStatus::Ok, static_cast<std::size_t>(n)};
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    return {deskmate::protocol::IoStatus::Error, 0};
  }

  void cancel() override { cancelled_.store(true, std::memory_order_release); }

 private:
  int fd_{-1};
  std::atomic<bool> cancelled_{false};
  bool capture_rx_{false};
  std::vector<std::uint8_t> captured_rx_;
};

bool approx(float a, float b, float eps = 1e-4F) {
  return std::fabs(a - b) <= eps;
}

template <typename Pred>
bool pump_until(deskmate::protocol::HostSession& host, Pred&& pred,
                int timeout_ms = 3000) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    host.pump();
    if (pred()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return pred();
}

void test_work_mode_validation() {
  deskmate::android::ClientEngine engine;
  CHECK(!engine.set_work_mode(0));
  CHECK(!engine.set_work_mode(5));
  CHECK(!engine.set_work_mode(-1));
  CHECK(engine.set_work_mode(1));
  CHECK(engine.set_work_mode(2));
  CHECK(engine.set_work_mode(3));
  CHECK(engine.set_work_mode(4));
}

void test_pen_queue_overflow_accounting() {
  deskmate::android::ClientEngine engine;
  for (int i = 0; i < 260; ++i) {
    const float coord = static_cast<float>(i) / 260.0F;
    CHECK(engine.send_pen_input(
        static_cast<std::uint8_t>(deskmate::protocol::PenPhase::Move),
        static_cast<std::uint16_t>(deskmate::protocol::kPenFlagInRange |
                                   deskmate::protocol::kPenFlagTipDown),
        coord, coord, 0.5F, 5.0F, -5.0F, 0.0F));
  }
  const auto snap = engine.snapshot();
  CHECK(snap.input_rejected == 4ULL);
  CHECK(snap.input_events == 0ULL);
}

void test_diagnostic_bitrate_separation_and_reset() {
  deskmate::android::ClientEngine engine;
  engine.set_stream_quality(0, 25);
  auto snap = engine.snapshot();
  CHECK(snap.target_bitrate_kbps == 25000ULL);
  CHECK(snap.target_bitrate_source == "client_max_cap");
  CHECK(snap.measured_bitrate_kbps == 0.0);
  CHECK(snap.mft_congestion == 0ULL);
  CHECK(snap.mft_congestion_window == 0ULL);

  engine.set_stream_quality(0, 0);
  snap = engine.snapshot();
  CHECK(snap.target_bitrate_kbps == 0ULL);
}

void test_live_engine_drawing_tablet_and_pen_flow() {
  int sv[2]{-1, -1};
  CHECK(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
  CHECK(sv[0] > 0 && sv[1] > 0);
  const int cflags = ::fcntl(sv[0], F_GETFL, 0);
  CHECK(cflags >= 0);
  CHECK(::fcntl(sv[0], F_SETFL, cflags | O_NONBLOCK) == 0);

  NonBlockingSocketIo host_io(sv[1]);
  deskmate::protocol::SteadyClock clock;
  deskmate::protocol::HostSessionConfig host_cfg;
  host_cfg.video_stream_id = 1;
  host_cfg.accept_device_resolution = true;
  host_cfg.capabilities.encoders = {deskmate::protocol::VideoEncoder::H264};
  host_cfg.capabilities.pixel_formats = {deskmate::protocol::PixelFormat::Nv12};
  host_cfg.capabilities.resolutions = {{1920, 1200, 60}};
  host_cfg.host_capabilities = deskmate::protocol::HostCapabilities{
      deskmate::protocol::HostOs::MacOS,
      deskmate::protocol::TrackpadBackend::NativeVirtualHid,
      static_cast<std::uint16_t>(
          deskmate::protocol::kInputCapHidKeyboard |
          deskmate::protocol::kInputCapMirrorDisplay |
          deskmate::protocol::kInputCapStylusPen |
          deskmate::protocol::kInputCapCanvasNativeTouch |
          deskmate::protocol::kInputCapClipboardSync |
          deskmate::protocol::kInputCapTextInput)};

  deskmate::protocol::HostSession host(host_io, clock, host_cfg);
  host.set_mirror_available(true);
  host.start();

  ANativeWindow fake_window;
  deskmate::android::ClientEngine engine;
  std::mutex cb_mutex;
  std::vector<std::string> cb_received;
  engine.set_clipboard_callback([&](const std::string& utf8) {
    std::lock_guard lock(cb_mutex);
    cb_received.push_back(utf8);
  });
  std::string start_err;
  CHECK(engine.start(sv[0], &fake_window, 1920, 1200, 60, start_err));

  // Drive handshake to AwaitingInitialIdr / Streaming.
  bool sent_idr = false;
  const bool streaming = pump_until(host, [&]() {
    if (!sent_idr &&
        host.state() == deskmate::protocol::SessionState::Streaming) {
      const std::array<std::uint8_t, 8> idr{0x00, 0x00, 0x00, 0x01,
                                            0x65, 0x88, 0x80, 0x20};
      (void)host.send_video_frame(idr, 1000ULL, true);
      sent_idr = true;
    }
    return host.state() == deskmate::protocol::SessionState::Streaming &&
           engine.snapshot().state == "streaming";
  });
  CHECK(streaming);
  CHECK(host.peer_platform() == deskmate::protocol::ClientPlatform::Android);

  const auto initial_snap = engine.snapshot();
  CHECK(initial_snap.host_supports_stylus_pen);
  CHECK(initial_snap.host_supports_canvas_native_touch);
  CHECK(initial_snap.host_supports_mirror_display);
  CHECK(initial_snap.host_supports_clipboard_sync);
  CHECK(initial_snap.host_supports_text_input);
  CHECK((initial_snap.input_capabilities &
         deskmate::protocol::kInputCapStylusPen) != 0U);
  CHECK((initial_snap.input_capabilities &
         deskmate::protocol::kInputCapCanvasNativeTouch) != 0U);
  CHECK(initial_snap.host_os == "macos");
  CHECK(initial_snap.session_generation > 0ULL);
  CHECK(initial_snap.client_receive_frames >= 1ULL);
  CHECK(initial_snap.client_submit_frames >= 1ULL);
  CHECK(initial_snap.client_render_frames >= 1ULL);
  CHECK(initial_snap.recovery_requests == 0ULL);
  CHECK(initial_snap.recovery_completed == 0ULL);
  CHECK(!initial_snap.last_disconnect_valid);

  // Verify ClientEngine touch_snapshot canvas_touch flag passthrough & legacy omission.
  engine.set_viewport(1200, 800);
  engine.set_touch_enabled(true);
  const std::array<deskmate::platform::TouchSample, 2> canvas_samples{{
      {10, 400.0F, 300.0F, true},
      {11, 520.0F, 300.0F, true},
  }};
  engine.touch_snapshot(canvas_samples, false, true);
  std::vector<deskmate::protocol::InputEvent> host_touches;
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_input_events();
    host_touches.insert(host_touches.end(), batch.begin(), batch.end());
    return host_touches.size() >= 2;
  }));
  CHECK((host_touches[0].flags & deskmate::protocol::kInputFlagCanvasTouch) != 0U);
  CHECK((host_touches[1].flags & deskmate::protocol::kInputFlagCanvasTouch) != 0U);
  engine.touch_snapshot({}, false, true);
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_input_events();
    host_touches.insert(host_touches.end(), batch.begin(), batch.end());
    return host_touches.size() >= 4;
  }));
  CHECK((host_touches[2].flags & deskmate::protocol::kInputFlagCanvasTouch) != 0U);
  CHECK((host_touches[3].flags & deskmate::protocol::kInputFlagCanvasTouch) != 0U);

  // Legacy path (canvas_touch=false) must omit kInputFlagCanvasTouch for backward compatibility.
  engine.touch_snapshot(canvas_samples, false, false);
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_input_events();
    host_touches.insert(host_touches.end(), batch.begin(), batch.end());
    return host_touches.size() >= 6;
  }));
  CHECK((host_touches[4].flags & deskmate::protocol::kInputFlagCanvasTouch) == 0U);
  CHECK((host_touches[5].flags & deskmate::protocol::kInputFlagCanvasTouch) == 0U);
  engine.touch_snapshot({}, true, false);
  engine.set_touch_enabled(false);

  // Verify ClientEngine clipboard send validation and bidirectional UTF-8 flow.
  CHECK(engine.send_clipboard_text("") ==
        deskmate::android::ClientEngine::ClipboardSendStatus::EmptyPayload);
  CHECK(engine.send_clipboard_text(
            std::string(deskmate::protocol::kClipboardMaxUtf8Bytes + 1U, 'a')) ==
        deskmate::android::ClientEngine::ClipboardSendStatus::TooLarge);
  CHECK(engine.send_clipboard_text("bad\xED\xA0\x80") ==
        deskmate::android::ClientEngine::ClipboardSendStatus::InvalidUtf8);

  const std::string host_clip = "Hello from Host 👋🚀 中文测试";
  CHECK(host.send_clipboard_text(host_clip) ==
        deskmate::protocol::ClipboardSendStatus::Sent);
  CHECK(pump_until(host, [&]() {
    std::lock_guard lock(cb_mutex);
    return !cb_received.empty();
  }));
  {
    std::lock_guard lock(cb_mutex);
    CHECK(cb_received.size() == 1U);
    CHECK(cb_received[0] == host_clip);
  }

  const std::string device_clip = "Reply from Android 📋✨";
  CHECK(engine.send_clipboard_text(device_clip) ==
        deskmate::android::ClientEngine::ClipboardSendStatus::Queued);
  std::vector<deskmate::protocol::ReceivedClipboardText> host_clips;
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_clipboard_texts();
    host_clips.insert(host_clips.end(), batch.begin(), batch.end());
    return !host_clips.empty();
  }));
  CHECK(host_clips.size() == 1U);
  CHECK(host_clips[0].text == device_clip);
  CHECK(host_clips[0].content_hash32 == deskmate::protocol::fnv1a_32(device_clip));

  // Host publishes target physical display dimensions for DrawingTablet mapping.
  CHECK(host.send_tablet_target_info({0, 2560U, 1440U}) ==
        deskmate::protocol::SessionCommandStatus::Ok);
  CHECK(pump_until(host, [&]() {
    const auto s = engine.snapshot();
    return s.tablet_target_width == 2560U && s.tablet_target_height == 1440U;
  }));

  // Client switches into WorkMode::DrawingTablet (4).
  CHECK(engine.set_work_mode(4));
  CHECK(pump_until(host, [&]() {
    return host.work_mode() == deskmate::protocol::WorkMode::DrawingTablet &&
           engine.snapshot().work_mode == 4;
  }));
  CHECK(!host.capture_encoding_intent());

  // Send a full pen lifecycle: HoverEnter -> Down -> Move -> Up -> HoverExit.
  const std::uint16_t kHoverFlags = deskmate::protocol::kPenFlagInRange |
                                    deskmate::protocol::kPenFlagDrawingTabletSurface;
  const std::uint16_t kDrawFlags = kHoverFlags |
                                   deskmate::protocol::kPenFlagTipDown |
                                   deskmate::protocol::kPenFlagBarrelSecondary;
  CHECK(engine.send_pen_input(
      static_cast<std::uint8_t>(deskmate::protocol::PenPhase::HoverEnter),
      kHoverFlags, 0.25F, 0.50F, 0.0F, 0.0F, 0.0F, 0.0F));
  CHECK(engine.send_pen_input(
      static_cast<std::uint8_t>(deskmate::protocol::PenPhase::Down),
      kDrawFlags, 0.30F, 0.55F, 0.75F, 15.5F, -12.0F, 45.0F));
  CHECK(engine.send_pen_input(
      static_cast<std::uint8_t>(deskmate::protocol::PenPhase::Move),
      kDrawFlags, 0.60F, 0.65F, 0.90F, 20.0F, -8.5F, 90.0F));
  CHECK(engine.send_pen_input(
      static_cast<std::uint8_t>(deskmate::protocol::PenPhase::Up),
      kHoverFlags, 0.60F, 0.65F, 0.0F, 0.0F, 0.0F, 0.0F));
  CHECK(engine.send_pen_input(
      static_cast<std::uint8_t>(deskmate::protocol::PenPhase::HoverExit),
      deskmate::protocol::kPenFlagDrawingTabletSurface, 0.60F, 0.65F, 0.0F,
      0.0F, 0.0F, 0.0F));

  std::vector<deskmate::protocol::PenInputEvent> received;
  const bool got_all = pump_until(host, [&]() {
    auto batch = host.take_pen_input_events();
    received.insert(received.end(), batch.begin(), batch.end());
    return received.size() >= 5;
  });
  CHECK(got_all);
  CHECK(received.size() == 5U);
  CHECK(received[0].phase == deskmate::protocol::PenPhase::HoverEnter);
  CHECK(received[0].flags == kHoverFlags);
  CHECK(approx(received[0].x, 0.25F) && approx(received[0].y, 0.50F));

  CHECK(received[1].phase == deskmate::protocol::PenPhase::Down);
  CHECK(received[1].flags == kDrawFlags);
  CHECK(approx(received[1].pressure, 0.75F));
  CHECK(approx(received[1].tilt_x, 15.5F));
  CHECK(approx(received[1].tilt_y, -12.0F));
  CHECK(approx(received[1].twist, 45.0F));

  CHECK(received[2].phase == deskmate::protocol::PenPhase::Move);
  CHECK(approx(received[2].pressure, 0.90F));
  CHECK(received[3].phase == deskmate::protocol::PenPhase::Up);
  CHECK(received[4].phase == deskmate::protocol::PenPhase::HoverExit);
  CHECK(engine.snapshot().input_events >= 5ULL);

  // Switch back to ExtendedDisplay.
  CHECK(engine.set_work_mode(1));
  CHECK(pump_until(host, [&]() {
    return host.work_mode() == deskmate::protocol::WorkMode::ExtendedDisplay &&
           engine.snapshot().work_mode == 1;
  }));

  engine.request_stop();
  host_io.cancel();
  ::shutdown(sv[0], SHUT_RDWR);
  ::shutdown(sv[1], SHUT_RDWR);
  engine.stop();
  host.stop();
  ::close(sv[0]);
  ::close(sv[1]);
}

void test_live_engine_mic_uplink_generation_gate() {
  int sv[2]{-1, -1};
  CHECK(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
  CHECK(sv[0] > 0 && sv[1] > 0);
  const int cflags = ::fcntl(sv[0], F_GETFL, 0);
  CHECK(cflags >= 0);
  CHECK(::fcntl(sv[0], F_SETFL, cflags | O_NONBLOCK) == 0);

  NonBlockingSocketIo host_io(sv[1]);
  deskmate::protocol::SteadyClock clock;
  deskmate::protocol::HostSessionConfig host_cfg;
  host_cfg.video_stream_id = 1;
  host_cfg.accept_device_resolution = true;
  host_cfg.capabilities.encoders = {deskmate::protocol::VideoEncoder::H264};
  host_cfg.capabilities.pixel_formats = {deskmate::protocol::PixelFormat::Nv12};
  host_cfg.capabilities.resolutions = {{1920, 1200, 60}};
  host_cfg.host_capabilities = deskmate::protocol::HostCapabilities{
      deskmate::protocol::HostOs::MacOS,
      deskmate::protocol::TrackpadBackend::NativeVirtualHid,
      static_cast<std::uint16_t>(deskmate::protocol::kInputCapMicUplink)};

  deskmate::protocol::HostSession host(host_io, clock, host_cfg);
  host.start();

  ANativeWindow fake_window;
  deskmate::android::ClientEngine engine;
  std::string start_err;
  CHECK(engine.start(sv[0], &fake_window, 1920, 1200, 60, start_err));

  bool sent_idr = false;
  const bool streaming = pump_until(host, [&]() {
    if (!sent_idr &&
        host.state() == deskmate::protocol::SessionState::Streaming) {
      const std::array<std::uint8_t, 8> idr{0x00, 0x00, 0x00, 0x01,
                                            0x65, 0x88, 0x80, 0x20};
      (void)host.send_video_frame(idr, 1000ULL, true);
      sent_idr = true;
    }
    return host.state() == deskmate::protocol::SessionState::Streaming &&
           engine.snapshot().state == "streaming";
  });
  CHECK(streaming);

  const std::array<std::uint8_t, 320> pcm_chunk{};
  auto make_mic_ctrl = [](deskmate::protocol::MicControlCommand cmd) {
    deskmate::protocol::MicControlMessage m{};
    m.command = cmd;
    m.sample_rate_hz = 48000;
    m.channels = 1;
    return m;
  };

  // 1) Start -> Stop -> stale Grant must be rejected and upload 0 frames.
  CHECK(host.send_mic_control(
            make_mic_ctrl(deskmate::protocol::MicControlCommand::Start)) ==
        deskmate::protocol::SessionCommandStatus::Ok);
  CHECK(pump_until(host, [&]() { return engine.snapshot().mic_requested; }));
  const auto snap_start1 = engine.snapshot();
  CHECK(snap_start1.mic_session_gen > 0 && snap_start1.mic_request_gen > 0);

  CHECK(host.send_mic_control(
            make_mic_ctrl(deskmate::protocol::MicControlCommand::Stop)) ==
        deskmate::protocol::SessionCommandStatus::Ok);
  CHECK(pump_until(host, [&]() {
    const auto s = engine.snapshot();
    return !s.mic_requested && s.mic_request_gen > snap_start1.mic_request_gen;
  }));
  CHECK(!engine.set_mic_capture_gate(true, snap_start1.mic_session_gen,
                                     snap_start1.mic_request_gen));
  CHECK(!engine.send_uplink_mic_pcm(pcm_chunk.data(), pcm_chunk.size(), 48000,
                                    1, deskmate::protocol::kAudioFlagUplinkMic));

  // 2) Normal Start -> Grant must succeed and deliver PCM to host.
  CHECK(host.send_mic_control(
            make_mic_ctrl(deskmate::protocol::MicControlCommand::Start)) ==
        deskmate::protocol::SessionCommandStatus::Ok);
  CHECK(pump_until(host, [&]() { return engine.snapshot().mic_requested; }));
  const auto snap_start2 = engine.snapshot();
  CHECK(snap_start2.mic_request_gen > snap_start1.mic_request_gen);
  CHECK(engine.set_mic_capture_gate(true, snap_start2.mic_session_gen,
                                    snap_start2.mic_request_gen));
  CHECK(engine.send_uplink_mic_pcm(pcm_chunk.data(), pcm_chunk.size(), 48000, 1,
                                   deskmate::protocol::kAudioFlagUplinkMic));
  std::vector<deskmate::protocol::ReceivedAudioFrame> host_uplink;
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_uplink_audio_frames();
    host_uplink.insert(host_uplink.end(), batch.begin(), batch.end());
    return !host_uplink.empty();
  }));
  CHECK(host_uplink.size() == 1U);
  CHECK((host_uplink[0].frame.flags & deskmate::protocol::kAudioFlagUplinkMic) !=
        0U);

  // 3) True background gate close flushes queue and blocks subsequent PCM.
  CHECK(engine.set_mic_capture_gate(false, 0, 0));
  CHECK(!engine.send_uplink_mic_pcm(pcm_chunk.data(), pcm_chunk.size(), 48000,
                                    1, deskmate::protocol::kAudioFlagUplinkMic));

  // 4) Rapid Start -> Stop -> Start: stale request_gen rejected, latest accepted.
  const std::uint64_t stale_req_gen = snap_start2.mic_request_gen;
  CHECK(host.send_mic_control(
            make_mic_ctrl(deskmate::protocol::MicControlCommand::Stop)) ==
        deskmate::protocol::SessionCommandStatus::Ok);
  CHECK(pump_until(host, [&]() { return !engine.snapshot().mic_requested; }));
  CHECK(host.send_mic_control(
            make_mic_ctrl(deskmate::protocol::MicControlCommand::Start)) ==
        deskmate::protocol::SessionCommandStatus::Ok);
  CHECK(pump_until(host, [&]() {
    const auto s = engine.snapshot();
    return s.mic_requested && s.mic_request_gen > stale_req_gen;
  }));
  const auto snap_start3 = engine.snapshot();
  CHECK(!engine.set_mic_capture_gate(true, snap_start2.mic_session_gen,
                                     stale_req_gen));
  CHECK(engine.set_mic_capture_gate(true, snap_start3.mic_session_gen,
                                    snap_start3.mic_request_gen));
  CHECK(engine.send_uplink_mic_pcm(pcm_chunk.data(), pcm_chunk.size(), 48000, 1,
                                   deskmate::protocol::kAudioFlagUplinkMic));
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_uplink_audio_frames();
    host_uplink.insert(host_uplink.end(), batch.begin(), batch.end());
    return host_uplink.size() >= 2U;
  }));

  // 4b) StatusReport with Ack flag keeps mic_requested_ == true;
  //     StatusReport without Ack (flags=0, e.g. background stop / reject / deny)
  //     must reset mic_requested_ / mic_remote_muted_ / capture gate / queue,
  //     increment mic_request_gen_ & mic_control_seq_, and deliver StatusReport(0)
  //     to host without host needing to send Stop; a subsequent host Start must
  //     re-enable mic_requested_ cleanly.
  CHECK(engine.send_mic_control(
      static_cast<std::uint8_t>(deskmate::protocol::MicControlCommand::StatusReport),
      deskmate::protocol::kMicControlFlagAck, 48000, 1));
  {
    const auto snap_after_ack = engine.snapshot();
    CHECK(snap_after_ack.mic_requested);
    CHECK(snap_after_ack.mic_request_gen == snap_start3.mic_request_gen);
  }
  std::vector<deskmate::protocol::MicControlMessage> host_mic_ctrls;
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_mic_control_messages();
    host_mic_ctrls.insert(host_mic_ctrls.end(), batch.begin(), batch.end());
    return !host_mic_ctrls.empty();
  }));
  CHECK(host_mic_ctrls.back().command ==
            deskmate::protocol::MicControlCommand::StatusReport &&
        (host_mic_ctrls.back().flags & deskmate::protocol::kMicControlFlagAck) !=
            0U);

  const auto snap_before_stop_report = engine.snapshot();
  CHECK(engine.send_mic_control(
      static_cast<std::uint8_t>(deskmate::protocol::MicControlCommand::StatusReport),
      0U, 48000, 1));
  const auto snap_after_stop_report = engine.snapshot();
  CHECK(!snap_after_stop_report.mic_requested);
  CHECK(!snap_after_stop_report.mic_remote_muted);
  CHECK(snap_after_stop_report.mic_request_gen >
        snap_before_stop_report.mic_request_gen);
  CHECK(snap_after_stop_report.mic_control_seq >
        snap_before_stop_report.mic_control_seq);
  CHECK(!engine.send_uplink_mic_pcm(pcm_chunk.data(), pcm_chunk.size(), 48000,
                                    1, deskmate::protocol::kAudioFlagUplinkMic));
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_mic_control_messages();
    host_mic_ctrls.insert(host_mic_ctrls.end(), batch.begin(), batch.end());
    return host_mic_ctrls.size() >= 2U;
  }));
  CHECK(host_mic_ctrls.back().command ==
            deskmate::protocol::MicControlCommand::StatusReport &&
        host_mic_ctrls.back().flags == 0U);

  // Subsequent explicit host Start after StatusReport(0) re-enables mic_requested_.
  CHECK(host.send_mic_control(
            make_mic_ctrl(deskmate::protocol::MicControlCommand::Start)) ==
        deskmate::protocol::SessionCommandStatus::Ok);
  CHECK(pump_until(host, [&]() {
    const auto s = engine.snapshot();
    return s.mic_requested &&
           s.mic_request_gen > snap_after_stop_report.mic_request_gen;
  }));
  const auto snap_start4 = engine.snapshot();
  CHECK(engine.set_mic_capture_gate(true, snap_start4.mic_session_gen,
                                    snap_start4.mic_request_gen));
  CHECK(engine.send_uplink_mic_pcm(pcm_chunk.data(), pcm_chunk.size(), 48000, 1,
                                   deskmate::protocol::kAudioFlagUplinkMic));
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_uplink_audio_frames();
    host_uplink.insert(host_uplink.end(), batch.begin(), batch.end());
    return host_uplink.size() >= 3U;
  }));

  // 5) Disconnect invalidates active gate and rejects stale Grant / PCM.
  engine.request_stop();
  host_io.cancel();
  ::shutdown(sv[0], SHUT_RDWR);
  ::shutdown(sv[1], SHUT_RDWR);
  engine.stop();
  host.stop();
  ::close(sv[0]);
  ::close(sv[1]);

  CHECK(!engine.set_mic_capture_gate(true, snap_start4.mic_session_gen,
                                     snap_start4.mic_request_gen));
  CHECK(!engine.send_uplink_mic_pcm(pcm_chunk.data(), pcm_chunk.size(), 48000,
                                    1, deskmate::protocol::kAudioFlagUplinkMic));
}

void test_live_engine_text_input_fifo_and_teardown() {
  int sv[2]{-1, -1};
  CHECK(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
  const int cflags = ::fcntl(sv[0], F_GETFL, 0);
  CHECK(cflags >= 0);
  CHECK(::fcntl(sv[0], F_SETFL, cflags | O_NONBLOCK) == 0);

  NonBlockingSocketIo host_io(sv[1]);
  deskmate::protocol::SteadyClock clock;
  deskmate::protocol::HostSessionConfig host_cfg;
  host_cfg.video_stream_id = 1;
  host_cfg.accept_device_resolution = true;
  host_cfg.capabilities.encoders = {deskmate::protocol::VideoEncoder::H264};
  host_cfg.capabilities.pixel_formats = {deskmate::protocol::PixelFormat::Nv12};
  host_cfg.capabilities.resolutions = {{1920, 1200, 60}};
  host_cfg.host_capabilities = deskmate::protocol::HostCapabilities{
      deskmate::protocol::HostOs::MacOS,
      deskmate::protocol::TrackpadBackend::NativeVirtualHid,
      static_cast<std::uint16_t>(deskmate::protocol::kInputCapHidKeyboard |
                                 deskmate::protocol::kInputCapTextInput)};

  deskmate::protocol::HostSession host(host_io, clock, host_cfg);
  host.start();

  ANativeWindow fake_window;
  deskmate::android::ClientEngine engine;
  std::string start_err;
  CHECK(engine.start(sv[0], &fake_window, 1920, 1200, 60, start_err));

  bool sent_idr = false;
  const bool streaming = pump_until(host, [&]() {
    if (!sent_idr &&
        host.state() == deskmate::protocol::SessionState::Streaming) {
      const std::array<std::uint8_t, 8> idr{0x00, 0x00, 0x00, 0x01,
                                            0x65, 0x88, 0x80, 0x20};
      (void)host.send_video_frame(idr, 1000ULL, true);
      sent_idr = true;
    }
    return host.state() == deskmate::protocol::SessionState::Streaming &&
           engine.snapshot().state == "streaming";
  });
  CHECK(streaming);
  CHECK(engine.snapshot().host_supports_text_input);

  // Validation rejects empty, invalid UTF-8, and oversized payloads.
  CHECK(!engine.send_text_input(""));
  CHECK(!engine.send_text_input("bad\xED\xA0\x80"));
  CHECK(!engine.send_text_input(
      std::string(deskmate::protocol::kMaxTextInputBytes + 1U, 'x')));

  // Interleave HID key1 -> TextInput("你好") -> HID key2 and assert strict
  // wire frame ordering directly from captured socket bytes AND HostSession.
  struct WireEvent {
    bool is_text{false};
    deskmate::protocol::InputKind kind{deskmate::protocol::InputKind::TouchMove};
    std::uint32_t keycode{0};
    std::uint16_t flags{0};
    std::string text;
  };
  auto decode_wire_events = [](const std::vector<std::uint8_t>& bytes) {
    std::vector<WireEvent> events;
    std::size_t offset = 0;
    while (bytes.size() - offset >= deskmate::protocol::kWireHeaderSize) {
      const auto hdr = deskmate::protocol::decode_header(
          std::span<const std::uint8_t>(bytes.data() + offset,
                                        deskmate::protocol::kWireHeaderSize));
      if (!hdr.has_value()) {
        break;
      }
      const std::size_t frame_len =
          deskmate::protocol::kWireHeaderSize + hdr.value().payload_len;
      if (bytes.size() - offset < frame_len) {
        break;
      }
      const std::span<const std::uint8_t> payload(
          bytes.data() + offset + deskmate::protocol::kWireHeaderSize,
          hdr.value().payload_len);
      if (hdr.value().type ==
          static_cast<std::uint8_t>(deskmate::protocol::MessageType::Input)) {
        const auto ev = deskmate::protocol::decode_input_payload(payload);
        if (ev.has_value()) {
          events.push_back(
              {false, ev.value().kind, ev.value().keycode, ev.value().flags, {}});
        }
      } else if (hdr.value().type ==
                 static_cast<std::uint8_t>(
                     deskmate::protocol::MessageType::Control)) {
        const auto ctrl = deskmate::protocol::decode_control_payload(payload);
        if (ctrl.has_value() &&
            ctrl.value().opcode == deskmate::protocol::ControlOpcode::TextInput) {
          const auto txt =
              deskmate::protocol::decode_text_input(ctrl.value().body);
          if (txt.has_value()) {
            events.push_back({true, deskmate::protocol::InputKind::TouchMove,
                              0U, 0U, txt.value().text});
          }
        }
      }
      offset += frame_len;
    }
    return events;
  };

  host_io.start_capture_rx();
  CHECK(engine.send_input(
      static_cast<std::uint8_t>(deskmate::protocol::InputKind::Key), 0, 1,
      0.0F, 0.0F, 0.0F, 0.0F, 0x04U));
  CHECK(engine.send_text_input("你好"));
  CHECK(engine.send_input(
      static_cast<std::uint8_t>(deskmate::protocol::InputKind::Key), 0, 0,
      0.0F, 0.0F, 0.0F, 0.0F, 0x04U));

  std::vector<deskmate::protocol::OrderedHostInputItem> ordered;
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_ordered_input_and_text();
    ordered.insert(ordered.end(), batch.begin(), batch.end());
    return ordered.size() >= 3U;
  }));
  CHECK(ordered.size() == 3U);
  CHECK(!ordered[0].is_text &&
        ordered[0].input.kind == deskmate::protocol::InputKind::Key &&
        ordered[0].input.keycode == 0x04U && ordered[0].input.flags == 1U);
  CHECK(ordered[1].is_text && ordered[1].text.text == "你好");
  CHECK(!ordered[2].is_text &&
        ordered[2].input.kind == deskmate::protocol::InputKind::Key &&
        ordered[2].input.keycode == 0x04U && ordered[2].input.flags == 0U);

  const auto wire_events = decode_wire_events(host_io.captured_rx());
  CHECK(wire_events.size() == 3U);
  CHECK(!wire_events[0].is_text &&
        wire_events[0].kind == deskmate::protocol::InputKind::Key &&
        wire_events[0].keycode == 0x04U && wire_events[0].flags == 1U);
  CHECK(wire_events[1].is_text && wire_events[1].text == "你好");
  CHECK(!wire_events[2].is_text &&
        wire_events[2].kind == deskmate::protocol::InputKind::Key &&
        wire_events[2].keycode == 0x04U && wire_events[2].flags == 0U);

  // Also confirm 4-byte emoji UTF-8 TextInput delivery.
  CHECK(engine.send_text_input("你好🚀"));
  std::vector<deskmate::protocol::TextInputMessage> emoji_texts;
  CHECK(pump_until(host, [&]() {
    auto tb = host.take_text_input_messages();
    emoji_texts.insert(emoji_texts.end(), tb.begin(), tb.end());
    return !emoji_texts.empty();
  }));
  CHECK(emoji_texts[0].text == "你好🚀");

  // Teardown must clear host capabilities and reject subsequent text input.
  engine.request_stop();
  host_io.cancel();
  ::shutdown(sv[0], SHUT_RDWR);
  ::shutdown(sv[1], SHUT_RDWR);
  engine.stop();
  host.stop();
  ::close(sv[0]);
  ::close(sv[1]);

  CHECK(!engine.snapshot().host_supports_text_input);
  CHECK(!engine.send_text_input("after_stop"));
}

void test_hevc444_discovery_and_three_tier_arbitration() {
  deskmate::android::ClientEngine engine;
  CHECK(!engine.snapshot().client_supports_hevc_444);
  engine.set_client_hevc444_support(true);
  CHECK(engine.snapshot().client_supports_hevc_444);
  engine.set_client_hevc444_support(false);
  CHECK(!engine.snapshot().client_supports_hevc_444);

  // Discovery JSON with extra_ifaces_json (private USB interface + ignored public IP).
  const std::string disc = deskmate::android::ClientEngine::discover_lan_hosts_json(
      150,
      "[{\"name\":\"rndis0\",\"ip\":\"192.168.42.129\",\"mask\":\"255.255.255.0\"},"
      "{\"name\":\"wan0\",\"ip\":\"8.8.8.8\",\"mask\":\"255.255.255.0\"}]");
  CHECK(!disc.empty() && disc.front() == '[' && disc.back() == ']');

  // Spin up an active streaming USB session to test 3-tier arbitration.
  int sv[2]{-1, -1};
  CHECK(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
  const int cflags = ::fcntl(sv[0], F_GETFL, 0);
  CHECK(cflags >= 0);
  CHECK(::fcntl(sv[0], F_SETFL, cflags | O_NONBLOCK) == 0);

  NonBlockingSocketIo host_io(sv[1]);
  deskmate::protocol::SteadyClock clock;
  deskmate::protocol::HostSessionConfig host_cfg;
  host_cfg.video_stream_id = 1;
  host_cfg.accept_device_resolution = true;
  host_cfg.capabilities.encoders = {deskmate::protocol::VideoEncoder::H264};
  host_cfg.capabilities.pixel_formats = {deskmate::protocol::PixelFormat::Nv12};
  host_cfg.capabilities.resolutions = {{1920, 1200, 60}};
  deskmate::protocol::HostSession host(host_io, clock, host_cfg);
  host.start();

  ANativeWindow fake_window;
  std::string err;
  CHECK(engine.start(sv[0], &fake_window, 1920, 1200, 60, err));

  bool sent_idr = false;
  const bool streaming = pump_until(host, [&]() {
    if (!sent_idr &&
        host.state() == deskmate::protocol::SessionState::Streaming) {
      const std::array<std::uint8_t, 8> idr{0x00, 0x00, 0x00, 0x01,
                                            0x65, 0x88, 0x80, 0x20};
      (void)host.send_video_frame(idr, 1000ULL, true);
      sent_idr = true;
    }
    return host.state() == deskmate::protocol::SessionState::Streaming &&
           engine.snapshot().state == "streaming";
  });
  CHECK(streaming);

  // Tier 1: Background/non-preempting Wi-Fi LAN must be rejected with usb_active.
  deskmate::platform::LanConnectRequest lan_req{};
  lan_req.host_ip = "192.168.250.250";
  lan_req.tcp_port = 19820;
  lan_req.connect_timeout_ms = 200;
  err.clear();
  CHECK(!engine.start_lan(lan_req, "", &fake_window, 1920, 1200, 60, err,
                          /*allow_preempt_usb=*/false,
                          /*target_is_usb_ip_hint=*/false));
  CHECK(err == "usb_active");
  CHECK(engine.snapshot().lan_error == "usb_active");
  CHECK(engine.running());

  // Tier 2: Explicit user-initiated LAN (allow_preempt_usb=true) preempts USB,
  // and protects against unsolicited USB AOA attach while active.
  host_io.cancel();
  ::shutdown(sv[1], SHUT_RDWR);
  err.clear();
  // Use a local non-routable private IP with a longer connect timeout so the
  // LAN worker stays active long enough to verify unsolicited AOA rejection.
  lan_req.host_ip = "10.255.255.1";
  lan_req.connect_timeout_ms = 2000;
  CHECK(engine.start_lan(lan_req, "/tmp/deskmate_test_id_nonexistent_dir/id.json",
                         &fake_window, 1920, 1200, 60, err,
                         /*allow_preempt_usb=*/true,
                         /*target_is_usb_ip_hint=*/false));
  // Note: if store.load_or_create fails fast on missing dir, use /tmp file.
  engine.stop_lan();

  const std::string store_path =
      "/tmp/deskmate_android_arb_test_" + std::to_string(::getpid()) + ".json";
  lan_req.host_ip = "10.255.255.1";
  lan_req.connect_timeout_ms = 3000;
  err.clear();
  CHECK(engine.start_lan(lan_req, store_path, &fake_window, 1920, 1200, 60, err,
                         /*allow_preempt_usb=*/true,
                         /*target_is_usb_ip_hint=*/true));
  CHECK(engine.lan_running());
  CHECK(engine.snapshot().lan_is_usb_ip);

  // Unsolicited AOA attach while USB-IP / user-initiated LAN is active must be rejected.
  err.clear();
  CHECK(!engine.start(sv[0], &fake_window, 1920, 1200, 60, err));
  CHECK(err == "usb_ip_active");
  CHECK(engine.lan_running());

  engine.stop_lan();
  CHECK(!engine.lan_running());
  CHECK(!engine.snapshot().lan_is_usb_ip);
  CHECK(engine.snapshot().transport == "none");

  host.stop();
  ::close(sv[0]);
  ::close(sv[1]);
  ::unlink(store_path.c_str());
}

void test_live_engine_mic_hot_standby_and_driver_fallback() {
  int sv[2]{-1, -1};
  CHECK(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
  const int cflags = ::fcntl(sv[0], F_GETFL, 0);
  CHECK(cflags >= 0);
  CHECK(::fcntl(sv[0], F_SETFL, cflags | O_NONBLOCK) == 0);

  NonBlockingSocketIo host_io(sv[1]);
  deskmate::protocol::SteadyClock clock;
  deskmate::protocol::HostSessionConfig host_cfg;
  host_cfg.video_stream_id = 1;
  host_cfg.accept_device_resolution = true;
  host_cfg.capabilities.encoders = {deskmate::protocol::VideoEncoder::H264};
  host_cfg.capabilities.pixel_formats = {deskmate::protocol::PixelFormat::Nv12};
  host_cfg.capabilities.resolutions = {{1920, 1200, 60}};
  host_cfg.host_capabilities = deskmate::protocol::HostCapabilities{
      deskmate::protocol::HostOs::MacOS,
      deskmate::protocol::TrackpadBackend::NativeVirtualHid,
      static_cast<std::uint16_t>(deskmate::protocol::kInputCapHidKeyboard |
                                 deskmate::protocol::kInputCapMicUplink |
                                 deskmate::protocol::kInputCapTextInput)};

  deskmate::protocol::HostSession host(host_io, clock, host_cfg);
  host.start();

  ANativeWindow fake_window;
  deskmate::android::ClientEngine engine;
  std::string start_err;
  CHECK(engine.start(sv[0], &fake_window, 1920, 1200, 60, start_err));

  bool sent_idr = false;
  CHECK(pump_until(host, [&]() {
    if (!sent_idr &&
        host.state() == deskmate::protocol::SessionState::Streaming) {
      const std::array<std::uint8_t, 8> idr{0x00, 0x00, 0x00, 0x01,
                                            0x65, 0x88, 0x80, 0x20};
      (void)host.send_video_frame(idr, 1000ULL, true);
      sent_idr = true;
    }
    return host.state() == deskmate::protocol::SessionState::Streaming &&
           engine.snapshot().state == "streaming";
  }));

  // 1) Hot-standby starts muted and sends Start + Mute immediately.
  CHECK(engine.request_mic_hot_standby(true));
  auto snap = engine.snapshot();
  CHECK(snap.mic_hot_standby);
  CHECK(snap.mic_muted);
  CHECK(!snap.mic_driver_unavailable);
  CHECK(!snap.mic_host_ack);

  std::vector<deskmate::protocol::MicControlMessage> host_msgs;
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_mic_control_messages();
    host_msgs.insert(host_msgs.end(), batch.begin(), batch.end());
    return host_msgs.size() >= 2U;
  }));
  CHECK(host_msgs[0].command == deskmate::protocol::MicControlCommand::Start);
  CHECK(host_msgs[0].sample_rate_hz == 48000U);
  CHECK(host_msgs[0].channels == 1U);
  CHECK(host_msgs[1].command == deskmate::protocol::MicControlCommand::Mute);

  // While muted in hot-standby, uplink PCM is suppressed.
  const std::array<std::uint8_t, 320> pcm{};
  CHECK(!engine.send_uplink_mic_pcm(pcm.data(), pcm.size(), 48000, 1,
                                    deskmate::protocol::kAudioFlagUplinkMic));

  // 2) Host Ack sets mic_host_ack.
  deskmate::protocol::MicControlMessage ack_msg{};
  ack_msg.command = deskmate::protocol::MicControlCommand::StatusReport;
  ack_msg.flags = deskmate::protocol::kMicControlFlagAck;
  ack_msg.sample_rate_hz = 48000;
  ack_msg.channels = 1;
  CHECK(host.send_mic_control(ack_msg) ==
        deskmate::protocol::SessionCommandStatus::Ok);
  CHECK(pump_until(host, [&]() { return engine.snapshot().mic_host_ack; }));

  // 3) Unmute enables immediate uplink PCM and sends Unmute command.
  CHECK(engine.set_mic_muted(false));
  CHECK(!engine.snapshot().mic_muted);
  CHECK(engine.send_uplink_mic_pcm(pcm.data(), pcm.size(), 48000, 1,
                                   deskmate::protocol::kAudioFlagUplinkMic));
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_mic_control_messages();
    host_msgs.insert(host_msgs.end(), batch.begin(), batch.end());
    return !host.take_uplink_audio_frames().empty() &&
           host_msgs.back().command ==
               deskmate::protocol::MicControlCommand::Unmute;
  }));

  // 4) DriverUnavailable tears down hot-standby cleanly and mutes.
  deskmate::protocol::MicControlMessage unavail_msg{};
  unavail_msg.command = deskmate::protocol::MicControlCommand::StatusReport;
  unavail_msg.flags = deskmate::protocol::kMicControlFlagDriverUnavailable;
  unavail_msg.sample_rate_hz = 48000;
  unavail_msg.channels = 1;
  CHECK(host.send_mic_control(unavail_msg) ==
        deskmate::protocol::SessionCommandStatus::Ok);
  CHECK(pump_until(host, [&]() {
    const auto s = engine.snapshot();
    return s.mic_driver_unavailable && !s.mic_host_ack && !s.mic_hot_standby &&
           s.mic_muted;
  }));
  CHECK(!engine.send_uplink_mic_pcm(pcm.data(), pcm.size(), 48000, 1,
                                    deskmate::protocol::kAudioFlagUplinkMic));

  // 5) Re-enabling and then disabling hot-standby sends Stop.
  CHECK(engine.request_mic_hot_standby(true));
  CHECK(engine.request_mic_hot_standby(false));
  CHECK(!engine.snapshot().mic_hot_standby);
  CHECK(pump_until(host, [&]() {
    auto batch = host.take_mic_control_messages();
    host_msgs.insert(host_msgs.end(), batch.begin(), batch.end());
    return !host_msgs.empty() &&
           host_msgs.back().command ==
               deskmate::protocol::MicControlCommand::Stop;
  }));

  engine.request_stop();
  host_io.cancel();
  ::shutdown(sv[0], SHUT_RDWR);
  ::shutdown(sv[1], SHUT_RDWR);
  engine.stop();
  host.stop();
  ::close(sv[0]);
  ::close(sv[1]);
}

void test_touch_snapshot_queue_bounded_whole_frames() {
  deskmate::android::ClientEngine engine;
  engine.set_viewport(1200, 800);
  engine.set_touch_enabled(true);

  const std::array<deskmate::platform::TouchSample, 2> down{{
      {1, 200.0F, 200.0F, true},
      {2, 400.0F, 200.0F, true},
  }};
  engine.touch_snapshot(down, false, true);

  for (int i = 0; i < 1000; ++i) {
    const float offset = static_cast<float>(i % 200);
    const std::array<deskmate::platform::TouchSample, 2> move{{
        {1, 200.0F + offset, 200.0F, true},
        {2, 400.0F + offset, 200.0F, true},
    }};
    engine.touch_snapshot(move, false, true);
  }

  // Terminal Up frame must be preserved while keeping queue bounded <= 256.
  engine.touch_snapshot({}, false, true);
  const auto up_state = engine.input_queue_debug_state();
  CHECK(up_state.events.size() <= 256U);
  CHECK(up_state.events.size() == up_state.seqs.size());
  CHECK(!up_state.events.empty());
  // Every multi-touch frame must end cleanly on kInputFlagFrameCommit.
  for (std::size_t i = 0; i < up_state.events.size(); ++i) {
    const auto& ev = up_state.events[i];
    if ((ev.flags & deskmate::protocol::kInputFlagMultiTouchFrame) != 0U) {
      std::size_t j = i;
      bool saw_commit = false;
      while (j < up_state.events.size()) {
        if ((up_state.events[j].flags &
             deskmate::protocol::kInputFlagFrameCommit) != 0U) {
          saw_commit = true;
          break;
        }
        ++j;
      }
      CHECK(saw_commit);
      i = j;
    }
  }
  CHECK(up_state.events.front().kind == deskmate::protocol::InputKind::TouchDown);
  CHECK(up_state.events.back().kind == deskmate::protocol::InputKind::TouchUp);

  // Also verify touch_cancel() terminal frame preservation under overflow.
  engine.touch_snapshot(down, false, true);
  for (int i = 0; i < 1000; ++i) {
    const float offset = static_cast<float>(i % 200);
    const std::array<deskmate::platform::TouchSample, 2> move{{
        {1, 200.0F + offset, 250.0F, true},
        {2, 400.0F + offset, 250.0F, true},
    }};
    engine.touch_snapshot(move, false, true);
  }
  engine.touch_cancel();
  const auto cancel_state = engine.input_queue_debug_state();
  CHECK(cancel_state.events.size() <= 256U);
  CHECK(cancel_state.events.size() == cancel_state.seqs.size());
  CHECK(!cancel_state.events.empty());
  CHECK(cancel_state.events.back().kind ==
        deskmate::protocol::InputKind::TouchCancel);
  CHECK((cancel_state.events.back().flags &
         deskmate::protocol::kInputFlagFrameCommit) != 0U);
}

}  // namespace

int main() {
  test_work_mode_validation();
  test_pen_queue_overflow_accounting();
  test_touch_snapshot_queue_bounded_whole_frames();
  test_diagnostic_bitrate_separation_and_reset();
  test_live_engine_drawing_tablet_and_pen_flow();
  test_live_engine_mic_uplink_generation_gate();
  test_live_engine_mic_hot_standby_and_driver_fallback();
  test_live_engine_text_input_fifo_and_teardown();
  test_hevc444_discovery_and_three_tier_arbitration();
  if (failures != 0) {
    std::fprintf(stderr, "%d Android drawing tablet engine test(s) failed\n",
                 failures);
    return 1;
  }
  std::puts("all Android drawing tablet engine tests passed");
  return 0;
}
