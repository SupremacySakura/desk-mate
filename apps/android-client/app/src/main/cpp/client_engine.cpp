#include "client_engine.hpp"

#include "deskmate/clock.hpp"
#include "deskmate/platform/session_profile.hpp"

#include <android/log.h>
#include <poll.h>
#include <pthread.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <random>

#define LOG_TAG "DeskMateClient"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace deskmate::android {
namespace {

constexpr int kMaxSessionRebuilds = 5;

std::uint32_t random_nonzero_u32() {
  std::random_device device;
  std::uint32_t value = 0;
  while (value == 0) {
    value = (static_cast<std::uint32_t>(device()) << 16U) ^ device();
  }
  return value;
}

std::string normalize_codec_preference(const std::string& codec) {
  if (codec == "hevc" || codec == "h264") {
    return codec;
  }
  return "auto";
}

}  // namespace

class ClientEngine::Boundary final : public deskmate::protocol::DeviceBoundary {
 public:
  explicit Boundary(ClientEngine& owner) : owner_(owner) {}

  deskmate::protocol::BoundaryResult prepare_stream(
      const deskmate::protocol::StreamProfile& profile,
      std::uint32_t) override {
    if (profile.pixel_format != deskmate::protocol::PixelFormat::Nv12 ||
        profile.resolution.width == 0 || profile.resolution.height == 0) {
      return deskmate::protocol::BoundaryResult::Failed;
    }
    return deskmate::protocol::BoundaryResult::Ok;
  }

  deskmate::protocol::BoundaryResult commit_stream(
      const deskmate::protocol::StreamProfile& profile, std::uint32_t,
      std::uint32_t) override {
    const std::string codec_label =
        profile.encoder == deskmate::protocol::VideoEncoder::Hevc ? "HEVC"
                                                                  : "H.264";
    const std::string res_label =
        std::to_string(profile.resolution.width) + "x" +
        std::to_string(profile.resolution.height) + "@" +
        deskmate::protocol::format_refresh_hz(profile.resolution.refresh_hz);
    const std::string prof_label =
        (profile.encoder == deskmate::protocol::VideoEncoder::Hevc ? "hevc "
                                                                   : "h264 ") +
        res_label;
    {
      std::lock_guard lock(owner_.mutex_);
      owner_.profile_ = prof_label;
      owner_.active_codec_ = codec_label;
      owner_.active_resolution_ = res_label;
      owner_.decoder_config_ = profile;
    }
    owner_.decoder_dirty_.store(true, std::memory_order_release);
    return deskmate::protocol::BoundaryResult::Ok;
  }

  void release_stream(std::uint32_t, std::uint32_t) override {
    owner_.decoder_release_.store(true, std::memory_order_release);
  }

 private:
  ClientEngine& owner_;
};

ClientEngine::ClientEngine()
    : boundary_(std::make_unique<Boundary>(*this)),
      decoder_counters_(std::make_shared<VideoDecoder::Counters>()) {}

ClientEngine::~ClientEngine() { stop(); }

void ClientEngine::wake_worker() {
  const int fd = wake_fd_.load(std::memory_order_acquire);
  if (fd >= 0) {
    const std::uint64_t value = 1;
    const ssize_t written = ::write(fd, &value, sizeof(value));
    (void)written;
  }
}

bool ClientEngine::start(int accessory_fd, ANativeWindow* window, int width,
                         int height, int refresh_hz, std::string& error) {
  if (accessory_fd <= 0) {
    error = "invalid accessory descriptor";
    return false;
  }
  if (running_.load(std::memory_order_acquire)) {
    return true;
  }
  if (worker_.joinable()) {
    worker_.join();
  }
  accessory_fd_ = accessory_fd;
  if (window != nullptr) {
    std::lock_guard lock(surface_mutex_);
    if (pending_window_ != nullptr) {
      ANativeWindow_release(pending_window_);
    }
    pending_window_ = window;
  }
  const int safe_w = width > 0 ? width : 1920;
  const int safe_h = height > 0 ? height : 1200;
  const bool portrait = safe_h > safe_w;
  const int long_edge = std::max(640, std::max(safe_w, safe_h) & ~1);
  const int short_edge = std::max(480, std::min(safe_w, safe_h) & ~1);
  {
    std::lock_guard lock(mutex_);
    width_ = portrait ? short_edge : long_edge;
    height_ = portrait ? long_edge : short_edge;
    refresh_hz_ = refresh_hz > 0 ? refresh_hz : 60;
  }
  {
    std::lock_guard lock(input_mutex_);
    touches_.set_viewport(static_cast<std::uint32_t>(safe_w),
                          static_cast<std::uint32_t>(safe_h));
    input_queue_.clear();
  }
  has_pending_input_.store(false, std::memory_order_release);
  surface_attached_.store(false, std::memory_order_release);
  frames_.store(0, std::memory_order_relaxed);
  frames_received_.store(0, std::memory_order_relaxed);
  frames_dropped_.store(0, std::memory_order_relaxed);
  decoder_opens_.store(0, std::memory_order_relaxed);
  input_events_.store(0, std::memory_order_relaxed);
  input_rejected_.store(0, std::memory_order_relaxed);
  rx_bytes_.store(0, std::memory_order_relaxed);
  tx_bytes_.store(0, std::memory_order_relaxed);
  link_rtt_us_.store(-1, std::memory_order_relaxed);
  {
    std::lock_guard lock(mutex_);
    decoder_counters_ = std::make_shared<VideoDecoder::Counters>();
    failure_.clear();
    last_error_.clear();
    profile_ = "none";
    active_codec_.clear();
    active_resolution_.clear();
    decoder_config_.reset();
  }
  stop_requested_.store(false, std::memory_order_release);
  reconnect_requested_.store(false, std::memory_order_release);
  running_.store(true, std::memory_order_release);
  worker_ = std::thread([this] { worker_main(); });
  return true;
}

bool ClientEngine::reconnect_session() {
  if (!running_.load(std::memory_order_acquire)) {
    return false;
  }
  reconnect_requested_.store(true, std::memory_order_release);
  wake_worker();
  LOGI("session soft reconnect requested");
  return true;
}

void ClientEngine::request_stop() {
  stop_requested_.store(true, std::memory_order_release);
  {
    std::lock_guard lock(io_mutex_);
    if (io_ != nullptr) {
      io_->cancel();
    }
  }
  wake_worker();
}

void ClientEngine::stop() {
  request_stop();
  if (worker_.joinable()) {
    worker_.join();
  }
  running_.store(false, std::memory_order_release);
  if (decoder_ != nullptr) {
    decoder_->close();
    decoder_.reset();
  }
  if (audio_player_ != nullptr) {
    audio_player_->close();
    audio_player_.reset();
  }
  decoder_open_profile_.reset();
  surface_attached_.store(false, std::memory_order_release);
  {
    // The worker is joined, so the active window can be released safely now.
    std::lock_guard lock(surface_mutex_);
    if (active_window_ != nullptr) {
      ANativeWindow_release(active_window_);
      active_window_ = nullptr;
    }
    if (pending_window_ != nullptr) {
      ANativeWindow_release(pending_window_);
      pending_window_ = nullptr;
    }
  }
  session_.reset();
  wake_fd_.store(-1, std::memory_order_release);
  {
    std::lock_guard lock(io_mutex_);
    io_.reset();
  }
  {
    std::lock_guard lock(mutex_);
    state_ = "idle";
  }
}

void ClientEngine::set_surface(ANativeWindow* window) {
  ANativeWindow* previous = nullptr;
  {
    std::lock_guard lock(surface_mutex_);
    previous = pending_window_;
    pending_window_ = window;
  }
  // Java transferred a reference to us; drop the superseded one only after the
  // swap so the decoder never sees a window that is already released.
  if (previous != nullptr) {
    ANativeWindow_release(previous);
  }
  if (window == nullptr) {
    surface_detached_.store(true, std::memory_order_release);
  } else {
    surface_changed_.store(true, std::memory_order_release);
  }
  decoder_dirty_.store(true, std::memory_order_release);
  wake_worker();
}

void ClientEngine::set_viewport(int width, int height) {
  if (width <= 0 || height <= 0) {
    return;
  }
  std::lock_guard lock(input_mutex_);
  touches_.set_viewport(static_cast<std::uint32_t>(width),
                        static_cast<std::uint32_t>(height));
}

void ClientEngine::set_display_metrics(int width, int height, int refresh_hz) {
  if (width <= 0 || height <= 0) {
    return;
  }
  const bool portrait = height > width;
  const int long_edge = std::max(640, std::max(width, height) & ~1);
  const int short_edge = std::max(480, std::min(width, height) & ~1);
  std::lock_guard lock(mutex_);
  width_ = portrait ? short_edge : long_edge;
  height_ = portrait ? long_edge : short_edge;
  if (refresh_hz > 0) {
    refresh_hz_ = refresh_hz;
  }
}

void ClientEngine::set_preferred_codec(const std::string& codec) {
  std::lock_guard lock(mutex_);
  preferred_codec_ = normalize_codec_preference(codec);
}

void ClientEngine::set_preferred_refresh_hz(int encoded_hz) {
  int normalized = 0;
  switch (encoded_hz) {
    case 60:
    case 5994:
    case 90:
    case 120:
    case 11988:
    case 144:
      normalized = encoded_hz;
      break;
    default:
      normalized = 0;
      break;
  }
  std::lock_guard lock(mutex_);
  preferred_refresh_hz_ = normalized;
  LOGI("preferred refresh set to %s (raw=%d)",
       normalized > 0
           ? deskmate::protocol::format_refresh_hz(
                 static_cast<std::uint16_t>(normalized))
                 .c_str()
           : "auto",
       normalized);
}

void ClientEngine::set_preferred_resolution(int width, int height) {
  int norm_w = 0;
  int norm_h = 0;
  if (width > 0 && height > 0) {
    const bool portrait = height > width;
    const int long_edge = std::clamp(std::max(width, height), 640, 3840) & ~1;
    const int short_edge = std::clamp(std::min(width, height), 480, 2160) & ~1;
    if (short_edge > 0 &&
        static_cast<double>(long_edge) / static_cast<double>(short_edge) <= 3.5) {
      norm_w = portrait ? short_edge : long_edge;
      norm_h = portrait ? long_edge : short_edge;
    }
  }
  std::lock_guard lock(mutex_);
  preferred_width_ = norm_w;
  preferred_height_ = norm_h;
  LOGI("preferred resolution set to %dx%d", norm_w, norm_h);
}

void ClientEngine::set_touch_enabled(bool enabled) {
  const bool was_enabled =
      touch_enabled_.exchange(enabled, std::memory_order_acq_rel);
  if (was_enabled && !enabled) {
    touch_cancel();
  }
}

void ClientEngine::touch_snapshot(
    std::span<const deskmate::platform::TouchSample> samples, bool cancel) {
  if (!touch_enabled_.load(std::memory_order_acquire) && !cancel) {
    return;
  }
  bool queued = false;
  {
    std::lock_guard lock(input_mutex_);
    for (auto& event : touches_.update(samples, cancel)) {
      input_queue_.push_back(event);
      queued = true;
    }
  }
  if (queued) {
    has_pending_input_.store(true, std::memory_order_release);
    wake_worker();
  }
}

void ClientEngine::touch_down(int pointer_id, float x, float y) {
  const std::array<deskmate::platform::TouchSample, 1> sample{{
      {pointer_id, x, y, true},
  }};
  touch_snapshot(sample, false);
}

void ClientEngine::touch_move(int pointer_id, float x, float y) {
  touch_down(pointer_id, x, y);
}

void ClientEngine::touch_up(int pointer_id, float x, float y) {
  const std::array<deskmate::platform::TouchSample, 1> sample{{
      {pointer_id, x, y, false},
  }};
  touch_snapshot(sample, false);
}

void ClientEngine::touch_cancel() {
  bool queued = false;
  {
    std::lock_guard lock(input_mutex_);
    for (auto& event : touches_.release_all(true)) {
      input_queue_.push_back(event);
      queued = true;
    }
  }
  if (queued) {
    has_pending_input_.store(true, std::memory_order_release);
    wake_worker();
  }
}

void ClientEngine::flush_input() {
  std::deque<deskmate::protocol::InputEvent> pending;
  {
    std::lock_guard lock(input_mutex_);
    pending.swap(input_queue_);
  }
  if (pending.empty() || session_ == nullptr) {
    return;
  }
  std::uint64_t sent = 0;
  std::uint64_t rejected = 0;
  for (const auto& event : pending) {
    if (session_->send_input(event) ==
        deskmate::protocol::SessionCommandStatus::Ok) {
      ++sent;
    } else {
      ++rejected;
    }
  }
  if (sent > 0) {
    input_events_.fetch_add(sent, std::memory_order_relaxed);
  }
  if (rejected > 0) {
    input_rejected_.fetch_add(rejected, std::memory_order_relaxed);
  }
}

bool ClientEngine::ensure_decoder() {
  std::optional<deskmate::protocol::StreamProfile> profile;
  std::shared_ptr<VideoDecoder::Counters> counters;
  {
    std::lock_guard lock(mutex_);
    profile = decoder_config_;
    counters = decoder_counters_;
  }
  if (surface_detached_.exchange(false, std::memory_order_acq_rel)) {
    if (decoder_ != nullptr) {
      decoder_->close();
      decoder_.reset();
    }
    decoder_open_profile_.reset();
    surface_attached_.store(false, std::memory_order_release);
    ANativeWindow* retired = nullptr;
    {
      std::lock_guard lock(surface_mutex_);
      retired = active_window_;
      active_window_ = nullptr;
    }
    if (retired != nullptr) {
      ANativeWindow_release(retired);
    }
  }
  ANativeWindow* retired = nullptr;
  ANativeWindow* redundant = nullptr;
  ANativeWindow* window = nullptr;
  (void)surface_changed_.exchange(false, std::memory_order_acq_rel);
  {
    std::lock_guard lock(surface_mutex_);
    // Adopt a newly supplied Surface on the worker thread. If it points to
    // the already-active ANativeWindow, drop the duplicate reference instead
    // of tearing down MediaCodec.
    if (pending_window_ != nullptr) {
      if (pending_window_ == active_window_) {
        redundant = pending_window_;
        pending_window_ = nullptr;
      } else {
        retired = active_window_;
        active_window_ = pending_window_;
        pending_window_ = nullptr;
      }
    }
    window = active_window_;
  }
  if (redundant != nullptr) {
    ANativeWindow_release(redundant);
  }
  if (retired != nullptr) {
    if (decoder_ != nullptr) {
      decoder_->close();
      decoder_.reset();
    }
    decoder_open_profile_.reset();
    surface_attached_.store(false, std::memory_order_release);
    ANativeWindow_release(retired);
  }
  if (!profile.has_value() || window == nullptr) {
    surface_attached_.store(false, std::memory_order_release);
    return false;
  }
  // A renegotiation can change codec or resolution; a decoder built for the old
  // profile must be torn down instead of silently decoding the new bitstream.
  if (decoder_ != nullptr && decoder_->open() &&
      decoder_open_profile_ == profile) {
    surface_attached_.store(true, std::memory_order_release);
    return true;
  }
  if (decoder_ != nullptr) {
    decoder_->close();
    decoder_.reset();
    decoder_open_profile_.reset();
    surface_attached_.store(false, std::memory_order_release);
  }
  DecoderConfig config;
  config.mime = profile->encoder == deskmate::protocol::VideoEncoder::Hevc
                    ? "video/hevc"
                    : "video/avc";
  config.width = profile->resolution.width;
  config.height = profile->resolution.height;
  config.frame_rate =
      deskmate::protocol::decode_refresh_hz(profile->resolution.refresh_hz);
  decoder_ = std::make_unique<VideoDecoder>();
  std::string error;
  if (!decoder_->open(config, window, error, std::move(counters))) {
    LOGE("decoder open failed: %s", error.c_str());
    {
      std::lock_guard lock(mutex_);
      last_error_ = error;
    }
    decoder_.reset();
    surface_attached_.store(false, std::memory_order_release);
    return false;
  }
  decoder_opens_.fetch_add(1, std::memory_order_relaxed);
  {
    std::lock_guard lock(mutex_);
    last_error_.clear();
  }
  decoder_open_profile_ = profile;
  surface_attached_.store(true, std::memory_order_release);
  return true;
}

void ClientEngine::drain_video() {
  if (session_ == nullptr) {
    return;
  }
  auto frames = session_->take_video_frames();
  if (frames.empty()) {
    return;
  }
  const bool paused =
      session_->state() == deskmate::protocol::SessionState::Paused;
  std::uint64_t received = 0;
  std::uint64_t pre_dropped = 0;
  std::uint64_t pushed = 0;

  for (auto& frame : frames) {
    ++received;
    if (paused || decoder_ == nullptr) {
      ++pre_dropped;
      continue;
    }
    const bool keyframe =
        (frame.header.flags & deskmate::protocol::kFlagKeyFrame) != 0;
    // VideoDecoder::push counts decoder-side drops in its own counters.
    if (decoder_->push(std::move(frame.payload),
                       static_cast<std::int64_t>(frame.header.timestamp_us),
                       keyframe)) {
      ++pushed;
    }
  }
  frames_received_.fetch_add(received, std::memory_order_relaxed);
  if (pre_dropped > 0) {
    frames_dropped_.fetch_add(pre_dropped, std::memory_order_relaxed);
  }
  if (pushed > 0) {
    frames_.fetch_add(pushed, std::memory_order_relaxed);
  }
}

void ClientEngine::drain_audio() {
  if (session_ == nullptr) {
    return;
  }
  auto frames = session_->take_audio_frames();
  if (frames.empty()) {
    return;
  }
  if (session_->state() == deskmate::protocol::SessionState::Paused) {
    if (audio_player_ != nullptr) {
      audio_player_->reset_buffer();
    }
    return;
  }
  for (const auto& received : frames) {
    if (received.frame.codec != deskmate::protocol::AudioCodec::PcmS16Le ||
        received.frame.data.empty()) {
      continue;
    }
    if (audio_player_ == nullptr) {
      audio_player_ = std::make_unique<AudioPlayer>();
    }
    if (!audio_player_->is_open() || audio_player_->needs_reopen() ||
        audio_player_->sample_rate_hz() != received.frame.sample_rate_hz ||
        audio_player_->channels() != received.frame.channels) {
      if (!audio_player_->open(received.frame.sample_rate_hz,
                               received.frame.channels)) {
        continue;
      }
    }
    audio_player_->push(received.frame.data.data(), received.frame.data.size());
  }
}

void ClientEngine::pump_session_step() {
  if (has_pending_input_.exchange(false, std::memory_order_acq_rel)) {
    flush_input();
  }
  session_->pump();
  if (decoder_release_.exchange(false, std::memory_order_acq_rel)) {
    if (decoder_ != nullptr) {
      decoder_->close();
      decoder_.reset();
      decoder_open_profile_.reset();
      surface_attached_.store(false, std::memory_order_release);
    }
  }
  if (decoder_dirty_.exchange(false, std::memory_order_acq_rel)) {
    (void)ensure_decoder();
  }
  drain_video();
  drain_audio();
}

void ClientEngine::worker_main() {
  (void)pthread_setname_np(pthread_self(), "dm-usb-worker");
  (void)setpriority(PRIO_PROCESS, 0, -8);

  {
    std::lock_guard lock(io_mutex_);
    io_ = std::make_unique<AccessoryIo>(accessory_fd_);
  }
  wake_fd_.store(io_->wake_fd(), std::memory_order_release);
  deskmate::protocol::SteadyClock clock;
  int rebuilds = 0;

  while (!stop_requested_.load(std::memory_order_acquire)) {
    io_->reset_for_new_session();
    std::string codec_pref;
    int preferred_hz = 0;
    int pref_w = 0;
    int pref_h = 0;
    int disp_w = 1920;
    int disp_h = 1200;
    int disp_hz = 60;
    {
      std::lock_guard lock(mutex_);
      codec_pref = preferred_codec_;
      preferred_hz = preferred_refresh_hz_;
      pref_w = preferred_width_;
      pref_h = preferred_height_;
      disp_w = width_;
      disp_h = height_;
      disp_hz = refresh_hz_;
      decoder_config_.reset();
    }
    const bool prefer_hevc = (codec_pref != "h264");
    const std::uint16_t target_hz = static_cast<std::uint16_t>(
        preferred_hz > 0 ? preferred_hz : std::clamp(disp_hz, 60, 144));
    const bool has_custom_res = (pref_w > 0 && pref_h > 0);
    const std::uint16_t target_w =
        static_cast<std::uint16_t>(has_custom_res ? pref_w : disp_w);
    const std::uint16_t target_h =
        static_cast<std::uint16_t>(has_custom_res ? pref_h : disp_h);
    auto config = deskmate::platform::make_device_session_config(
        random_nonzero_u32(), target_w, target_h, target_hz, prefer_hevc,
        deskmate::protocol::ClientPlatform::Android);
    if (has_custom_res && (disp_w != pref_w || disp_h != pref_h) &&
        config.capabilities.resolutions.size() <
            deskmate::protocol::kMaxCapabilityItems) {
      const deskmate::protocol::DisplayResolution native_fallback{
          static_cast<std::uint16_t>(disp_w),
          static_cast<std::uint16_t>(disp_h), target_hz};
      if (std::find(config.capabilities.resolutions.begin(),
                    config.capabilities.resolutions.end(),
                    native_fallback) == config.capabilities.resolutions.end()) {
        config.capabilities.resolutions.push_back(native_fallback);
      }
    }
    if (codec_pref == "hevc") {
      config.capabilities.encoders = {deskmate::protocol::VideoEncoder::Hevc};
    }

    session_ = std::make_unique<deskmate::protocol::DeviceSession>(
        *io_, clock, std::move(config), boundary_.get());
    session_->start();
    deskmate::protocol::SessionState last_state = session_->state();
    {
      std::lock_guard lock(mutex_);
      state_ = std::string(deskmate::protocol::session_state_name(last_state));
      failure_.clear();
    }
    LOGI("session state -> %s",
         deskmate::protocol::session_state_name(last_state).data());
    (void)ensure_decoder();

    bool rebuild = false;
    bool is_io_failure = false;
    bool was_streaming_on_link = false;
    bool enter_disconnected_hold = false;
    std::chrono::steady_clock::time_point last_clock_sync{};
    link_rtt_us_.store(-1, std::memory_order_relaxed);

    while (!stop_requested_.load(std::memory_order_acquire)) {
      pollfd fds[2] = {
          {accessory_fd_, POLLIN, 0},
          {io_->wake_fd(), POLLIN, 0},
      };
      const int ready = ::poll(fds, 2, 16);
      if (ready < 0 && errno != EINTR) {
        is_io_failure = true;
        break;
      }
      if ((fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
        io_->note_poll(fds[0].revents);
        is_io_failure = true;
        break;
      }
      io_->note_poll(fds[0].revents);
      if ((fds[1].revents & POLLIN) != 0) {
        std::uint64_t value = 0;
        while (::read(fds[1].fd, &value, sizeof(value)) > 0) {
        }
      }

      if (reconnect_requested_.exchange(false, std::memory_order_acq_rel)) {
        if (session_ != nullptr) {
          session_->request_reconnect();
        }
        LOGI("sent soft reconnect notice to host; rebuilding session");
        is_io_failure = false;
        rebuild = true;
        break;
      }

      // Single pass per poll(): /dev/usb_accessory has no .poll handler and
      // always reports POLLIN, so zero-timeout burst polling would call read()
      // synchronously with no message staged and block inside the kernel.
      pump_session_step();

      const auto io_stats = io_->stats();
      rx_bytes_.store(io_stats.bytes_read, std::memory_order_relaxed);
      tx_bytes_.store(io_stats.bytes_written, std::memory_order_relaxed);

      const auto current_state = session_->state();
      if (current_state == deskmate::protocol::SessionState::Streaming) {
        was_streaming_on_link = true;
        rebuilds = 0;
        const auto sync_now = std::chrono::steady_clock::now();
        if (last_clock_sync.time_since_epoch().count() == 0 ||
            sync_now - last_clock_sync >= std::chrono::seconds(1)) {
          (void)session_->request_clock_sync();
          last_clock_sync = sync_now;
        }
      }
      if (const auto& clock_est = session_->clock_estimate();
          clock_est.has_value()) {
        link_rtt_us_.store(
            static_cast<std::int64_t>(clock_est->rtt_ns / 1000ULL),
            std::memory_order_relaxed);
      }
      const bool terminal = session_->is_terminal();
      const std::string dec_error =
          decoder_ != nullptr ? decoder_->last_error() : std::string{};
      if (current_state != last_state) {
        LOGI("session state -> %s failure=%s",
             deskmate::protocol::session_state_name(current_state).data(),
             session_->failure().has_value()
                 ? deskmate::protocol::session_failure_name(
                       *session_->failure())
                       .data()
                 : "none");
      }
      if (terminal || current_state != last_state || !dec_error.empty()) {
        last_state = current_state;
        std::lock_guard lock(mutex_);
        state_ = std::string(
            deskmate::protocol::session_state_name(current_state));
        if (session_->failure().has_value()) {
          failure_ = std::string(deskmate::protocol::session_failure_name(
              *session_->failure()));
        }
        if (!dec_error.empty()) {
          last_error_ = dec_error;
        } else if (current_state ==
                   deskmate::protocol::SessionState::Streaming) {
          last_error_.clear();
        }
      }
      if (terminal) {
        const auto failure = session_->failure();
        const bool peer_disconnected =
            failure.has_value() &&
            *failure == deskmate::protocol::SessionFailure::PeerDisconnected;
        const bool peer_reconnect =
            failure.has_value() &&
            *failure == deskmate::protocol::SessionFailure::PeerReconnect;
        is_io_failure =
            !failure.has_value() ||
            *failure == deskmate::protocol::SessionFailure::IoError;
        if (peer_disconnected) {
          enter_disconnected_hold = !io_->hung_up() && !stop_requested_.load();
          rebuild = false;
        } else if (!peer_reconnect && was_streaming_on_link &&
                   !io_->hung_up() && !stop_requested_.load()) {
          enter_disconnected_hold = true;
          rebuild = false;
        } else {
          rebuild = !io_->hung_up() && !stop_requested_.load();
        }
        break;
      }
    }

    if (decoder_ != nullptr) {
      decoder_->close();
      decoder_.reset();
      decoder_open_profile_.reset();
    }
    if (audio_player_ != nullptr) {
      audio_player_->close();
      audio_player_->reset_buffer();
    }
    surface_attached_.store(false, std::memory_order_release);
    session_.reset();
    if (rebuild && is_io_failure && (rebuilds + 1 > kMaxSessionRebuilds) &&
        !io_->hung_up() && !stop_requested_.load(std::memory_order_acquire)) {
      {
        std::lock_guard lock(mutex_);
        last_error_ = "session rebuild limit reached";
      }
      enter_disconnected_hold = true;
      rebuild = false;
    }
    if (enter_disconnected_hold && !io_->hung_up() &&
        !stop_requested_.load(std::memory_order_acquire)) {
      {
        std::lock_guard lock(mutex_);
        state_ = "disconnected";
        active_codec_.clear();
        active_resolution_.clear();
      }
      link_rtt_us_.store(-1, std::memory_order_relaxed);
      LOGI("session disconnected; holding link for user reconnect or USB unplug");
      bool resume_from_hold = false;
      while (!stop_requested_.load(std::memory_order_acquire)) {
        pollfd fds[2] = {
            {accessory_fd_, 0, 0},
            {io_->wake_fd(), POLLIN, 0},
        };
        const int ready = ::poll(fds, 2, 250);
        if (ready < 0 && errno != EINTR) {
          break;
        }
        if ((fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
          io_->note_poll(fds[0].revents);
          break;
        }
        if ((fds[1].revents & POLLIN) != 0) {
          std::uint64_t value = 0;
          while (::read(fds[1].fd, &value, sizeof(value)) > 0) {
          }
        }
        if (reconnect_requested_.exchange(false, std::memory_order_acq_rel)) {
          {
            std::lock_guard lock(mutex_);
            failure_.clear();
            last_error_.clear();
            state_ = "starting";
          }
          rebuilds = 0;
          resume_from_hold = true;
          LOGI("resuming session from disconnected hold");
          break;
        }
      }
      if (resume_from_hold &&
          !stop_requested_.load(std::memory_order_acquire)) {
        continue;
      }
      break;
    }
    if (!rebuild || stop_requested_.load(std::memory_order_acquire) ||
        io_->hung_up()) {
      break;
    }
    if (is_io_failure) {
      ++rebuilds;
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
    } else {
      rebuilds = 0;
      std::this_thread::sleep_for(std::chrono::milliseconds(400));
    }
  }

  if (decoder_ != nullptr) {
    decoder_->close();
    decoder_.reset();
    decoder_open_profile_.reset();
  }
  if (audio_player_ != nullptr) {
    audio_player_->close();
    audio_player_->reset_buffer();
  }
  surface_attached_.store(false, std::memory_order_release);
  session_.reset();
  wake_fd_.store(-1, std::memory_order_release);
  {
    std::lock_guard lock(mutex_);
    state_ = "stopped";
  }
  running_.store(false, std::memory_order_release);
}

ClientEngine::Snapshot ClientEngine::snapshot() const {
  Snapshot copy;
  std::shared_ptr<VideoDecoder::Counters> counters;
  {
    std::lock_guard lock(mutex_);
    copy.state = state_;
    copy.failure = failure_;
    copy.profile = profile_;
    copy.codec = active_codec_;
    copy.resolution = active_resolution_;
    copy.preferred_codec = preferred_codec_;
    copy.preferred_refresh_hz = preferred_refresh_hz_;
    copy.preferred_refresh_label =
        preferred_refresh_hz_ > 0
            ? (deskmate::protocol::format_refresh_hz(
                   static_cast<std::uint16_t>(preferred_refresh_hz_)) +
               " Hz")
            : "自动";
    copy.preferred_resolution =
        (preferred_width_ > 0 && preferred_height_ > 0)
            ? (std::to_string(preferred_width_) + "x" +
               std::to_string(preferred_height_))
            : "auto";
    copy.display_resolution =
        std::to_string(width_) + "x" + std::to_string(height_);
    copy.display_refresh_hz = refresh_hz_;
    copy.error = last_error_;
    counters = decoder_counters_;
  }
  copy.surface =
      surface_attached_.load(std::memory_order_acquire) ? "attached" : "none";
  copy.frames = frames_.load(std::memory_order_relaxed);
  copy.frames_received = frames_received_.load(std::memory_order_relaxed);
  copy.frames_dropped = frames_dropped_.load(std::memory_order_relaxed);
  if (counters != nullptr) {
    copy.decoder_rendered = counters->rendered.load(std::memory_order_relaxed);
    copy.decoder_submitted =
        counters->submitted.load(std::memory_order_relaxed);
    copy.decoder_dropped = counters->dropped.load(std::memory_order_relaxed);
    copy.decoder_errors = counters->errors.load(std::memory_order_relaxed);
    copy.decoder_push_max_gap_ms =
        static_cast<double>(counters->push_max_gap_us.load(std::memory_order_relaxed)) / 1000.0;
    copy.decoder_out_min_gap_ms =
        static_cast<double>(counters->out_min_gap_us.load(std::memory_order_relaxed)) / 1000.0;
    copy.decoder_out_avg_gap_ms =
        static_cast<double>(counters->out_avg_gap_us.load(std::memory_order_relaxed)) / 1000.0;
    copy.decoder_out_max_gap_ms =
        static_cast<double>(counters->out_max_gap_us.load(std::memory_order_relaxed)) / 1000.0;
    copy.decoder_frames_5s = counters->frames_5s.load(std::memory_order_relaxed);
    const std::int64_t decode_us = counters->decode_avg_us.load(std::memory_order_relaxed);
    copy.decode_avg_ms = decode_us >= 0 ? static_cast<double>(decode_us) / 1000.0 : -1.0;
  }
  const std::int64_t rtt_us = link_rtt_us_.load(std::memory_order_relaxed);
  copy.link_rtt_ms = rtt_us >= 0 ? static_cast<double>(rtt_us) / 1000.0 : -1.0;
  copy.decoder_opens = decoder_opens_.load(std::memory_order_relaxed);
  copy.input_events = input_events_.load(std::memory_order_relaxed);
  copy.input_rejected = input_rejected_.load(std::memory_order_relaxed);
  copy.rx_bytes = rx_bytes_.load(std::memory_order_relaxed);
  copy.tx_bytes = tx_bytes_.load(std::memory_order_relaxed);
  return copy;
}

}  // namespace deskmate::android
