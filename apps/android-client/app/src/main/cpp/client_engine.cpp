#include "client_engine.hpp"

#include "deskmate/clock.hpp"
#include "deskmate/platform/performance_diagnostics.hpp"
#include "deskmate/platform/session_profile.hpp"

#include <android/log.h>
#include <poll.h>
#include <pthread.h>
#ifdef __linux__
#include <sys/eventfd.h>
#endif
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <sstream>
#include <tuple>

#define LOG_TAG "DeskMateClient"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace deskmate::android {
namespace {

constexpr std::size_t kMaxQueuedInput = 256;
constexpr std::size_t kMaxQueuedTextInput = 64;

bool is_terminal_touch_kind(deskmate::protocol::InputKind kind) {
  return kind == deskmate::protocol::InputKind::TouchUp ||
         kind == deskmate::protocol::InputKind::TouchCancel;
}

std::size_t find_input_frame_end(
    const std::deque<deskmate::protocol::InputEvent>& queue,
    std::size_t start) {
  if (start >= queue.size()) {
    return queue.size();
  }
  if ((queue[start].flags & deskmate::protocol::kInputFlagMultiTouchFrame) ==
      0U) {
    return start + 1;
  }
  std::size_t idx = start;
  while (idx < queue.size()) {
    if ((queue[idx].flags & deskmate::protocol::kInputFlagFrameCommit) != 0U) {
      return idx + 1;
    }
    ++idx;
  }
  return queue.size();
}

bool frame_is_move_only(
    const std::deque<deskmate::protocol::InputEvent>& queue, std::size_t start,
    std::size_t end) {
  if (start >= end || end > queue.size()) {
    return false;
  }
  for (std::size_t i = start; i < end; ++i) {
    if (queue[i].kind != deskmate::protocol::InputKind::TouchMove) {
      return false;
    }
  }
  return true;
}

bool frame_has_terminal_touch(
    const std::deque<deskmate::protocol::InputEvent>& queue, std::size_t start,
    std::size_t end) {
  for (std::size_t i = start; i < end && i < queue.size(); ++i) {
    if (is_terminal_touch_kind(queue[i].kind)) {
      return true;
    }
  }
  return false;
}

void evict_input_range(std::deque<deskmate::protocol::InputEvent>& queue,
                       std::deque<std::uint64_t>& seq_queue, std::size_t start,
                       std::size_t end,
                       std::atomic<std::uint64_t>& rejected_counter) {
  const auto q_begin = queue.begin() + static_cast<std::ptrdiff_t>(start);
  const auto q_end = queue.begin() + static_cast<std::ptrdiff_t>(end);
  queue.erase(q_begin, q_end);
  if (seq_queue.size() >= end) {
    const auto s_begin = seq_queue.begin() + static_cast<std::ptrdiff_t>(start);
    const auto s_end = seq_queue.begin() + static_cast<std::ptrdiff_t>(end);
    seq_queue.erase(s_begin, s_end);
  } else {
    while (seq_queue.size() > queue.size()) {
      seq_queue.pop_front();
    }
  }
  rejected_counter.fetch_add(end - start, std::memory_order_relaxed);
}

bool enqueue_input_frame_locked(
    std::deque<deskmate::protocol::InputEvent>& queue,
    std::deque<std::uint64_t>& seq_queue, std::uint64_t& next_seq,
    std::span<const deskmate::protocol::InputEvent> frame,
    std::size_t max_queued, std::atomic<std::uint64_t>& rejected_counter) {
  if (frame.empty()) {
    return false;
  }
  bool incoming_move_only = true;
  bool incoming_terminal = false;
  for (const auto& ev : frame) {
    if (ev.kind != deskmate::protocol::InputKind::TouchMove) {
      incoming_move_only = false;
    }
    if (is_terminal_touch_kind(ev.kind)) {
      incoming_terminal = true;
    }
  }

  while (queue.size() + frame.size() > max_queued) {
    // Pass 1: evict the oldest complete move-only frame without splitting.
    bool evicted = false;
    std::size_t pos = 0;
    while (pos < queue.size()) {
      const std::size_t end = find_input_frame_end(queue, pos);
      if (frame_is_move_only(queue, pos, end)) {
        evict_input_range(queue, seq_queue, pos, end, rejected_counter);
        evicted = true;
        break;
      }
      pos = end;
    }
    if (evicted) {
      continue;
    }
    // Pass 2: never evict non-move frames for an incoming move-only frame.
    if (incoming_move_only) {
      rejected_counter.fetch_add(frame.size(), std::memory_order_relaxed);
      return false;
    }
    // For terminal or key/down frames, evict oldest complete non-terminal frame.
    pos = 0;
    while (pos < queue.size()) {
      const std::size_t end = find_input_frame_end(queue, pos);
      if (!frame_has_terminal_touch(queue, pos, end)) {
        evict_input_range(queue, seq_queue, pos, end, rejected_counter);
        evicted = true;
        break;
      }
      pos = end;
    }
    if (evicted) {
      continue;
    }
    // All queued frames are terminal; preserve incoming terminal frames.
    if (incoming_terminal) {
      break;
    }
    const std::size_t first_end = find_input_frame_end(queue, 0);
    evict_input_range(queue, seq_queue, 0, first_end, rejected_counter);
  }

  for (const auto& ev : frame) {
    queue.push_back(ev);
    seq_queue.push_back(++next_seq);
  }
  return true;
}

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

std::string json_escape(std::string_view input) {
  std::string out;
  out.reserve(input.size() + 8);
  for (unsigned char ch : input) {
    switch (ch) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (ch < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", ch);
          out += buf;
        } else {
          out.push_back(static_cast<char>(ch));
        }
        break;
    }
  }
  return out;
}

std::string base64_encode(std::span<const std::uint8_t> data) {
  static constexpr char kTable[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((data.size() + 2) / 3) * 4);
  std::size_t i = 0;
  while (i + 2 < data.size()) {
    const std::uint32_t n = (static_cast<std::uint32_t>(data[i]) << 16U) |
                            (static_cast<std::uint32_t>(data[i + 1]) << 8U) |
                            static_cast<std::uint32_t>(data[i + 2]);
    out.push_back(kTable[(n >> 18U) & 0x3FU]);
    out.push_back(kTable[(n >> 12U) & 0x3FU]);
    out.push_back(kTable[(n >> 6U) & 0x3FU]);
    out.push_back(kTable[n & 0x3FU]);
    i += 3;
  }
  if (i < data.size()) {
    std::uint32_t n = static_cast<std::uint32_t>(data[i]) << 16U;
    out.push_back(kTable[(n >> 18U) & 0x3FU]);
    if (i + 1 < data.size()) {
      n |= static_cast<std::uint32_t>(data[i + 1]) << 8U;
      out.push_back(kTable[(n >> 12U) & 0x3FU]);
      out.push_back(kTable[(n >> 6U) & 0x3FU]);
      out.push_back('=');
    } else {
      out.push_back(kTable[(n >> 12U) & 0x3FU]);
      out.push_back('=');
      out.push_back('=');
    }
  }
  return out;
}

std::uint64_t steady_now_us() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

std::uint64_t steady_now_ns() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

std::uint64_t unix_now_ms() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
}

deskmate::platform::RecoveryRequestSource recovery_source_from_decoder_reason(
    VideoDecoder::KeyframeRequestReason reason) {
  switch (reason) {
    case VideoDecoder::KeyframeRequestReason::FirstFrame:
      return deskmate::platform::RecoveryRequestSource::FirstFrame;
    case VideoDecoder::KeyframeRequestReason::QueueOverflow:
      return deskmate::platform::RecoveryRequestSource::QueueOverflow;
    case VideoDecoder::KeyframeRequestReason::InputFailure:
      return deskmate::platform::RecoveryRequestSource::InputFailure;
    case VideoDecoder::KeyframeRequestReason::DecoderError:
      return deskmate::platform::RecoveryRequestSource::DecoderError;
    case VideoDecoder::KeyframeRequestReason::None:
      return deskmate::platform::RecoveryRequestSource::Unknown;
  }
  return deskmate::platform::RecoveryRequestSource::Unknown;
}

}  // namespace

class ClientEngine::Boundary final : public deskmate::protocol::DeviceBoundary {
 public:
  explicit Boundary(ClientEngine& owner) : owner_(owner) {}

  deskmate::protocol::BoundaryResult prepare_stream(
      const deskmate::protocol::StreamProfile& profile,
      std::uint32_t) override {
    if (profile.resolution.width == 0 || profile.resolution.height == 0) {
      return deskmate::protocol::BoundaryResult::Failed;
    }
    if (profile.pixel_format == deskmate::protocol::PixelFormat::Nv12) {
      return deskmate::protocol::BoundaryResult::Ok;
    }
    if (profile.pixel_format == deskmate::protocol::PixelFormat::P010) {
      if (profile.encoder == deskmate::protocol::VideoEncoder::Hevc &&
          owner_.can_use_hardware_main10()) {
        return deskmate::protocol::BoundaryResult::Ok;
      }
      return deskmate::protocol::BoundaryResult::Failed;
    }
    return deskmate::protocol::BoundaryResult::Failed;
  }

  deskmate::protocol::BoundaryResult commit_stream(
      const deskmate::protocol::StreamProfile& profile, std::uint32_t config_id,
      std::uint32_t video_stream_id) override {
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
      if (owner_.active_stream_.has_value() &&
          (owner_.active_stream_->config_id != config_id ||
           owner_.active_stream_->video_stream_id != video_stream_id)) {
        owner_.previous_stream_ = owner_.active_stream_;
      }
      owner_.active_stream_ = deskmate::protocol::NegotiatedStream{
          profile, config_id, video_stream_id};
      owner_.profile_ = prof_label;
      owner_.active_codec_ = codec_label;
      owner_.active_resolution_ = res_label;
      owner_.decoder_config_ = profile;
      owner_.reset_readiness_state_locked();
    }
    owner_.note_diagnostic_stream_change(video_stream_id);
    owner_.decoder_release_.store(false, std::memory_order_release);
    owner_.decoder_dirty_.store(true, std::memory_order_release);
    return deskmate::protocol::BoundaryResult::Ok;
  }

  void rollback_stream(std::uint32_t config_id,
                       std::uint32_t video_stream_id) override {
    bool restore_previous = false;
    std::uint32_t restored_stream_id = 0;
    {
      std::lock_guard lock(owner_.mutex_);
      if (!owner_.active_stream_.has_value() ||
          owner_.active_stream_->config_id != config_id ||
          owner_.active_stream_->video_stream_id != video_stream_id) {
        return;
      }
      if (owner_.previous_stream_.has_value()) {
        owner_.active_stream_ = owner_.previous_stream_;
        owner_.previous_stream_.reset();
        const auto& prev = owner_.active_stream_->profile;
        const std::string codec_label =
            prev.encoder == deskmate::protocol::VideoEncoder::Hevc ? "HEVC"
                                                                   : "H.264";
        const std::string res_label =
            std::to_string(prev.resolution.width) + "x" +
            std::to_string(prev.resolution.height) + "@" +
            deskmate::protocol::format_refresh_hz(prev.resolution.refresh_hz);
        owner_.profile_ =
            (prev.encoder == deskmate::protocol::VideoEncoder::Hevc ? "hevc "
                                                                    : "h264 ") +
            res_label;
        owner_.active_codec_ = codec_label;
        owner_.active_resolution_ = res_label;
        owner_.decoder_config_ = prev;
        owner_.reset_readiness_state_locked();
        restore_previous = true;
        restored_stream_id = owner_.active_stream_->video_stream_id;
      } else {
        owner_.active_stream_.reset();
        owner_.decoder_config_.reset();
        owner_.reset_readiness_state_locked();
      }
    }
    owner_.note_diagnostic_stream_change(restored_stream_id);
    if (restore_previous) {
      owner_.decoder_release_.store(false, std::memory_order_release);
      owner_.decoder_dirty_.store(true, std::memory_order_release);
    } else {
      owner_.decoder_release_.store(true, std::memory_order_release);
    }
  }

  void release_stream(std::uint32_t config_id,
                      std::uint32_t video_stream_id) override {
    {
      std::lock_guard lock(owner_.mutex_);
      if (owner_.previous_stream_.has_value() &&
          owner_.previous_stream_->config_id == config_id &&
          owner_.previous_stream_->video_stream_id == video_stream_id) {
        owner_.previous_stream_.reset();
      }
      if (owner_.active_stream_.has_value() &&
          (owner_.active_stream_->config_id != config_id ||
           owner_.active_stream_->video_stream_id != video_stream_id)) {
        LOGI("ignoring superseded release_stream config=%u stream=%u (active config=%u stream=%u)",
             config_id, video_stream_id, owner_.active_stream_->config_id,
             owner_.active_stream_->video_stream_id);
        return;
      }
      owner_.active_stream_.reset();
      owner_.previous_stream_.reset();
      owner_.decoder_config_.reset();
      owner_.reset_readiness_state_locked();
    }
    owner_.note_diagnostic_stream_change(0U);
    owner_.decoder_release_.store(true, std::memory_order_release);
  }

 private:
  ClientEngine& owner_;
};

ClientEngine::ClientEngine()
    : boundary_(std::make_unique<Boundary>(*this)),
      decoder_counters_(std::make_shared<VideoDecoder::Counters>()) {
#ifdef __linux__
  wake_fd_.store(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC),
                 std::memory_order_release);
#endif
}

ClientEngine::~ClientEngine() {
  stop();
  const int fd = wake_fd_.exchange(-1, std::memory_order_acq_rel);
  if (fd >= 0) {
    ::close(fd);
  }
}

void ClientEngine::drain_wake_fd() {
  const int fd = wake_fd_.load(std::memory_order_acquire);
  if (fd < 0) {
    return;
  }
  std::uint64_t value = 0;
  while (::read(fd, &value, sizeof(value)) > 0) {
  }
}

void ClientEngine::wake_worker() {
  const int fd = wake_fd_.load(std::memory_order_acquire);
  if (fd >= 0) {
    const std::uint64_t value = 1;
    const ssize_t written = ::write(fd, &value, sizeof(value));
    (void)written;
  }
#ifndef __linux__
  std::lock_guard lock(io_mutex_);
  if (io_ != nullptr) {
    io_->wake();
  }
#endif
}

deskmate::protocol::SessionCommandStatus ClientEngine::request_recovery(
    deskmate::platform::RecoveryRequestSource source) {
  if (session_ == nullptr) {
    return deskmate::protocol::SessionCommandStatus::InvalidState;
  }
  const auto status = session_->request_idr();
  const std::uint64_t now_ns = steady_now_ns();
  if (status == deskmate::protocol::SessionCommandStatus::Ok) {
    if (session_->recovery_id().has_value()) {
      const std::uint32_t recovery_id = *session_->recovery_id();
      std::lock_guard lock(diagnostics_mutex_);
      diagnostics_.recovery.observe_request(source, recovery_id, now_ns);
      diagnostics_.last_recovery_id = recovery_id;
      diagnostics_.pending_recovery_id = recovery_id;
      diagnostics_.has_pending_recovery = true;
    }
  } else if (status == deskmate::protocol::SessionCommandStatus::Duplicate ||
             status == deskmate::protocol::SessionCommandStatus::InvalidState) {
    session_idr_rejects_.fetch_add(1, std::memory_order_relaxed);
  }
  return status;
}

void ClientEngine::observe_auto_recovery(
    deskmate::platform::RecoveryRequestSource source) {
  if (session_ == nullptr || !session_->recovery_id().has_value()) {
    return;
  }
  const std::uint32_t recovery_id = *session_->recovery_id();
  const std::uint64_t now_ns = steady_now_ns();
  std::lock_guard lock(diagnostics_mutex_);
  if (recovery_id == diagnostics_.last_recovery_id) {
    return;
  }
  diagnostics_.recovery.observe_request(source, recovery_id, now_ns);
  diagnostics_.last_recovery_id = recovery_id;
  diagnostics_.pending_recovery_id = recovery_id;
  diagnostics_.has_pending_recovery = true;
}

void ClientEngine::observe_recovery_completion(std::uint32_t recovery_id,
                                                std::uint64_t now_ns) {
  std::lock_guard lock(diagnostics_mutex_);
  diagnostics_.recovery.observe_completion(recovery_id, now_ns);
  if (diagnostics_.has_pending_recovery &&
      diagnostics_.pending_recovery_id == recovery_id) {
    diagnostics_.has_pending_recovery = false;
  }
}

void ClientEngine::reset_diagnostics_for_session() {
  const std::uint64_t now_ns = steady_now_ns();
  std::lock_guard lock(diagnostics_mutex_);
  diagnostics_.needs_rebase = true;
  diagnostics_.stream_id = 0;
  ++diagnostics_.generation;
  diagnostics_.recovery.reset(now_ns);
  diagnostics_.last_recovery_id = 0;
  diagnostics_.has_pending_recovery = false;
  diagnostics_.pending_recovery_id = 0;
}

void ClientEngine::note_diagnostic_stream_change(std::uint32_t stream_id) {
  const std::uint64_t now_ns = steady_now_ns();
  std::lock_guard lock(diagnostics_mutex_);
  if (diagnostics_.stream_id == stream_id) {
    return;
  }
  diagnostics_.stream_id = stream_id;
  diagnostics_.needs_rebase = true;
  const std::uint64_t received =
      frames_received_.load(std::memory_order_relaxed);
  diagnostics_.receive_window.rebase(received, now_ns);
  diagnostics_.recovery.reset(now_ns);
  diagnostics_.last_recovery_id = 0;
  diagnostics_.has_pending_recovery = false;
  diagnostics_.pending_recovery_id = 0;
}

void ClientEngine::note_disconnect(const std::string& reason) {
  std::lock_guard lock(diagnostics_mutex_);
  diagnostics_.last_disconnect.valid = true;
  diagnostics_.last_disconnect.reason = reason;
  diagnostics_.last_disconnect.generation = diagnostics_.generation;
  diagnostics_.last_disconnect.link_id =
      static_cast<std::uint64_t>(diagnostics_.generation);
  diagnostics_.last_disconnect.at_unix_ms = unix_now_ms();
}

void ClientEngine::note_reconnect_attempt(const std::string& source) {
  std::lock_guard lock(diagnostics_mutex_);
  diagnostics_.reconnect_in_progress = true;
  diagnostics_.reconnect_started_ns = steady_now_ns();
  ++diagnostics_.reconnect.attempts;
  diagnostics_.reconnect.last_source = source;
}

void ClientEngine::note_reconnect_completed(const std::string& source) {
  std::lock_guard lock(diagnostics_mutex_);
  if (!diagnostics_.reconnect_in_progress) {
    return;
  }
  const std::uint64_t now_ns = steady_now_ns();
  const std::uint64_t elapsed_ms =
      now_ns >= diagnostics_.reconnect_started_ns
          ? (now_ns - diagnostics_.reconnect_started_ns) / 1'000'000ULL
          : 0ULL;
  ++diagnostics_.reconnect.completed;
  diagnostics_.reconnect.last_duration_ms = elapsed_ms;
  diagnostics_.reconnect.max_duration_ms =
      std::max(diagnostics_.reconnect.max_duration_ms, elapsed_ms);
  if (diagnostics_.reconnect.last_source.empty() && !source.empty()) {
    diagnostics_.reconnect.last_source = source;
  }
  diagnostics_.reconnect_in_progress = false;
}

bool ClientEngine::start(int accessory_fd, ANativeWindow* window, int width,
                         int height, int refresh_hz, std::string& error) {
  if (accessory_fd <= 0) {
    if (window != nullptr) {
      ANativeWindow_release(window);
    }
    error = "invalid accessory descriptor";
    return false;
  }
  if (running_.load(std::memory_order_acquire)) {
    if (window != nullptr) {
      ANativeWindow_release(window);
    }
    return true;
  }
  // USB wired-first preemption: if a high-speed USB-IP session or an explicit
  // user-initiated LAN session is active, ignore unsolicited AOA attach so it
  // never degrades/interrupts the user's chosen LAN session.
  if (lan_running_.load(std::memory_order_acquire)) {
    bool ignore_aoa = false;
    bool is_usb_ip = false;
    {
      std::lock_guard lock(mutex_);
      if (lan_is_usb_ip_ || lan_user_initiated_) {
        ignore_aoa = true;
        is_usb_ip = lan_is_usb_ip_;
      }
    }
    if (ignore_aoa) {
      if (window != nullptr) {
        ANativeWindow_release(window);
      }
      error = is_usb_ip ? "usb_ip_active" : "lan_user_active";
      LOGI("Ignoring USB AOA attach while %s session is active",
           is_usb_ip ? "USB-IP" : "user-initiated LAN");
      return false;
    }
  }
  // Wired USB takes priority over an active LAN session.
  if (lan_running_.load(std::memory_order_acquire) || lan_worker_.joinable()) {
    LOGI("USB attached while LAN session active; stopping LAN session");
    stop_lan();
  }
  if (worker_.joinable()) {
    worker_.join();
  }
  accessory_fd_ = accessory_fd;
  if (window != nullptr) {
    bool bump_gen = false;
    {
      std::lock_guard lock(surface_mutex_);
      if (pending_window_ != nullptr) {
        if (window != pending_window_ && window != active_window_) {
          bump_gen = true;
        }
        ANativeWindow_release(pending_window_);
      } else if (window != active_window_) {
        bump_gen = true;
      }
      pending_window_ = window;
    }
    if (bump_gen) {
      surface_generation_.fetch_add(1U, std::memory_order_acq_rel);
      std::lock_guard lock(mutex_);
      reset_readiness_state_locked();
    }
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
    std::scoped_lock lock(mutex_, input_mutex_);
    touches_.set_viewport(static_cast<std::uint32_t>(safe_w),
                          static_cast<std::uint32_t>(safe_h));
    input_queue_.clear();
    input_seq_queue_.clear();
    text_input_outbound_queue_.clear();
    text_input_seq_queue_.clear();
    next_outbound_input_seq_ = 0;
    pen_input_queue_.clear();
  }
  has_pending_input_.store(false, std::memory_order_release);
  has_pending_text_input_.store(false, std::memory_order_release);
  has_pending_pen_input_.store(false, std::memory_order_release);
  has_pending_touchbar_.store(false, std::memory_order_release);
  has_pending_clipboard_.store(false, std::memory_order_release);
  has_pending_mic_control_.store(false, std::memory_order_release);
  has_pending_mic_uplink_.store(false, std::memory_order_release);
  {
    std::lock_guard lock(mic_mutex_);
    mic_control_outbound_queue_.clear();
    mic_uplink_queue_.clear();
    mic_requested_ = false;
    mic_remote_muted_ = false;
    mic_hot_standby_ = false;
    mic_muted_ = true;
    mic_driver_unavailable_ = false;
    mic_host_ack_ = false;
    mic_capture_active_ = false;
    mic_active_session_gen_ = 0;
    mic_active_request_gen_ = 0;
    ++mic_request_gen_;
  }
  surface_attached_.store(false, std::memory_order_release);
  frames_.store(0, std::memory_order_relaxed);
  frames_received_.store(0, std::memory_order_relaxed);
  frames_dropped_.store(0, std::memory_order_relaxed);
  decoder_opens_.store(0, std::memory_order_relaxed);
  decoder_recoveries_.store(0, std::memory_order_relaxed);
  input_events_.store(0, std::memory_order_relaxed);
  input_rejected_.store(0, std::memory_order_relaxed);
  rx_bytes_.store(0, std::memory_order_relaxed);
  tx_bytes_.store(0, std::memory_order_relaxed);
  session_idr_rejects_.store(0, std::memory_order_relaxed);
  link_rtt_us_.store(-1, std::memory_order_relaxed);
  clock_offset_us_.store(0, std::memory_order_relaxed);
  reset_diagnostics_for_session();
  {
    std::lock_guard lock(mutex_);
    decoder_counters_ = std::make_shared<VideoDecoder::Counters>();
    failure_.clear();
    last_error_.clear();
    profile_ = "none";
    active_codec_.clear();
    active_resolution_.clear();
    decoder_config_.reset();
    active_stream_.reset();
    previous_stream_.reset();
    decoder_stream_id_ = 0;
    work_mode_ = 1;
    work_mode_rejection_count_ = 0;
    work_mode_ack_revision_ = 0;
    host_capabilities_ = deskmate::protocol::HostCapabilities{};
    tablet_target_info_ = deskmate::protocol::TabletTargetInfoMessage{};
    audio_active_ = false;
    audio_diag_ = AudioDiagnostics{};
    clipboard_sync_negotiated_ = false;
    clipboard_outbound_queue_.clear();
    touchbar_outbound_queue_.clear();
    touchbar_granted_mask_ = 0;
    tb_system_.reset();
    tb_media_.reset();
    tb_media_rx_us_ = 0;
    tb_lyric_.reset();
    tb_art_.reset();
    tb_art_base64_.clear();
    tb_spectrum_.reset();
    ++tb_media_version_;
    ++tb_art_version_;
    ++tb_spectrum_version_;
    ++touchbar_version_;
    active_transport_ = "usb";
    lan_is_usb_ip_ = false;
    lan_user_initiated_ = false;
    lan_ip_.clear();
    lan_host_name_.clear();
    lan_fingerprint_.clear();
    lan_rtt_ms_ = -1.0;
    lan_loss_pct_ = 0.0;
    lan_fec_recovered_ = 0;
    lan_unrecoverable_ = 0;
    lan_bitrate_kbps_ = 0;
    lan_udp_bytes_received_ = 0;
    lan_udp_data_bytes_received_ = 0;
    lan_udp_fec_bytes_received_ = 0;
    lan_tcp_total_bytes_received_ = 0;
    lan_tcp_total_bytes_sent_ = 0;
    lan_tcp_fallback_frames_ = 0;
    lan_tcp_video_frames_ = 0;
    lan_error_.clear();
  }
  desired_work_mode_.store(1, std::memory_order_release);
  pending_work_mode_.store(0, std::memory_order_release);
  audio_is_lan_.store(false, std::memory_order_release);
  stop_requested_.store(false, std::memory_order_release);
  reconnect_requested_.store(false, std::memory_order_release);
  running_.store(true, std::memory_order_release);
  worker_ = std::thread([this] { worker_main(); });
  return true;
}

bool ClientEngine::start_lan(const deskmate::platform::LanConnectRequest& req,
                             const std::string& trust_store_path,
                             ANativeWindow* window, int width, int height,
                             int refresh_hz, std::string& error,
                             bool allow_preempt_usb,
                             bool target_is_usb_ip_hint) {
  std::string target_ip = req.host_ip;
  if (!req.qr_uri.empty()) {
    deskmate::lan::LanPairingEndpoint parsed;
    if (deskmate::lan::parse_pairing_uri(req.qr_uri, parsed, false) !=
        deskmate::lan::LanPolicyError::Ok) {
      if (window != nullptr) {
        ANativeWindow_release(window);
      }
      error = "invalid_pairing_uri";
      std::lock_guard lock(mutex_);
      lan_error_ = error;
      last_error_ = error;
      return false;
    }
    target_ip = parsed.ip;
  } else {
    const auto addr_check =
        deskmate::lan::validate_lan_address(req.host_ip, false);
    if (addr_check != deskmate::lan::LanPolicyError::Ok) {
      if (window != nullptr) {
        ANativeWindow_release(window);
      }
      error = (addr_check ==
               deskmate::lan::LanPolicyError::PublicAddressForbidden)
                  ? "public_address_forbidden"
                  : "invalid_address";
      std::lock_guard lock(mutex_);
      lan_error_ = error;
      last_error_ = error;
      return false;
    }
  }

  const bool target_is_usb_ip =
      target_is_usb_ip_hint ||
      deskmate::platform::is_peer_on_usb_network(
          target_ip, deskmate::platform::enumerate_local_lan_ipv4());

  {
    bool reject_usb_active = false;
    {
      std::lock_guard lock(mutex_);
      const bool usb_genuinely_active =
          running_.load(std::memory_order_acquire) &&
          (state_ == "streaming" || state_ == "paused" ||
           state_ == "reconfiguring" || state_ == "awaiting_first_idr");
      if (usb_genuinely_active && !target_is_usb_ip && !allow_preempt_usb) {
        reject_usb_active = true;
        lan_error_ = "usb_active";
      }
    }
    if (reject_usb_active) {
      if (window != nullptr) {
        ANativeWindow_release(window);
      }
      error = "usb_active";
      return false;
    }
  }

  // Cleanly stop any existing USB session without releasing an existing
  // active_window_ if the caller passes window == nullptr.
  if (running_.load(std::memory_order_acquire) || worker_.joinable()) {
    LOGI("Stopping existing USB session to start LAN/USB-IP target=%s usb_ip=%d allow_preempt=%d",
         target_ip.c_str(), target_is_usb_ip ? 1 : 0,
         allow_preempt_usb ? 1 : 0);
    stop_requested_.store(true, std::memory_order_release);
    {
      std::lock_guard lock(io_mutex_);
      if (io_ != nullptr) {
        io_->cancel();
      }
    }
    wake_worker();
    if (worker_.joinable()) {
      worker_.join();
    }
    running_.store(false, std::memory_order_release);
    close_and_reset_decoder();
    if (audio_player_ != nullptr) {
      audio_player_->close();
      audio_player_.reset();
    }
    last_audio_frame_at_ = {};
    decoder_open_profile_.reset();
    surface_attached_.store(false, std::memory_order_release);
    session_.reset();
    {
      std::lock_guard lock(io_mutex_);
      io_.reset();
    }
  }

  stop_lan();

  if (window != nullptr) {
    bool bump_gen = false;
    {
      std::lock_guard lock(surface_mutex_);
      if (pending_window_ != nullptr) {
        if (window != pending_window_ && window != active_window_) {
          bump_gen = true;
        }
        ANativeWindow_release(pending_window_);
      } else if (window != active_window_) {
        bump_gen = true;
      }
      pending_window_ = window;
    }
    if (bump_gen) {
      surface_generation_.fetch_add(1U, std::memory_order_acq_rel);
      std::lock_guard lock(mutex_);
      reset_readiness_state_locked();
    }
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
  }
  reset_lan_state(req);
  {
    std::lock_guard lock(mutex_);
    lan_is_usb_ip_ = target_is_usb_ip;
    lan_user_initiated_ = allow_preempt_usb;
    lan_ip_ = target_ip;
  }
  desired_work_mode_.store(1, std::memory_order_release);
  pending_work_mode_.store(0, std::memory_order_release);
  audio_is_lan_.store(true, std::memory_order_release);
  stop_requested_.store(false, std::memory_order_release);
  lan_stop_requested_.store(false, std::memory_order_release);
  reconnect_requested_.store(false, std::memory_order_release);
  lan_running_.store(true, std::memory_order_release);
  deskmate::platform::LanConnectRequest safe_req = req;
  safe_req.allow_loopback = false;
  safe_req.client_platform = deskmate::protocol::ClientPlatform::Android;
  lan_worker_ = std::thread(
      [this, req_copy = std::move(safe_req), path = trust_store_path]() mutable {
        lan_worker_main(std::move(req_copy), std::move(path));
      });
  return true;
}

void ClientEngine::reset_lan_state(
    const deskmate::platform::LanConnectRequest& req) {
  {
    std::scoped_lock lock(mutex_, input_mutex_);
    input_queue_.clear();
    input_seq_queue_.clear();
    text_input_outbound_queue_.clear();
    text_input_seq_queue_.clear();
    next_outbound_input_seq_ = 0;
    pen_input_queue_.clear();
  }
  has_pending_input_.store(false, std::memory_order_release);
  has_pending_text_input_.store(false, std::memory_order_release);
  has_pending_pen_input_.store(false, std::memory_order_release);
  has_pending_touchbar_.store(false, std::memory_order_release);
  has_pending_clipboard_.store(false, std::memory_order_release);
  has_pending_mic_control_.store(false, std::memory_order_release);
  has_pending_mic_uplink_.store(false, std::memory_order_release);
  {
    std::lock_guard lock(mic_mutex_);
    mic_control_outbound_queue_.clear();
    mic_uplink_queue_.clear();
    mic_requested_ = false;
    mic_remote_muted_ = false;
    mic_hot_standby_ = false;
    mic_muted_ = true;
    mic_driver_unavailable_ = false;
    mic_host_ack_ = false;
    mic_capture_active_ = false;
    mic_active_session_gen_ = 0;
    mic_active_request_gen_ = 0;
    ++mic_request_gen_;
  }
  surface_attached_.store(false, std::memory_order_release);
  frames_.store(0, std::memory_order_relaxed);
  frames_received_.store(0, std::memory_order_relaxed);
  frames_dropped_.store(0, std::memory_order_relaxed);
  decoder_opens_.store(0, std::memory_order_relaxed);
  decoder_recoveries_.store(0, std::memory_order_relaxed);
  input_events_.store(0, std::memory_order_relaxed);
  input_rejected_.store(0, std::memory_order_relaxed);
  rx_bytes_.store(0, std::memory_order_relaxed);
  tx_bytes_.store(0, std::memory_order_relaxed);
  session_idr_rejects_.store(0, std::memory_order_relaxed);
  link_rtt_us_.store(-1, std::memory_order_relaxed);
  clock_offset_us_.store(0, std::memory_order_relaxed);
  reset_diagnostics_for_session();
  {
    std::lock_guard lock(mutex_);
    decoder_counters_ = std::make_shared<VideoDecoder::Counters>();
    state_ = "connecting";
    failure_.clear();
    last_error_.clear();
    profile_ = "none";
    active_codec_.clear();
    active_resolution_.clear();
    decoder_config_.reset();
    active_stream_.reset();
    previous_stream_.reset();
    decoder_stream_id_ = 0;
    work_mode_ = 1;
    work_mode_rejection_count_ = 0;
    work_mode_ack_revision_ = 0;
    host_capabilities_ = deskmate::protocol::HostCapabilities{};
    tablet_target_info_ = deskmate::protocol::TabletTargetInfoMessage{};
    audio_active_ = false;
    audio_diag_ = AudioDiagnostics{};
    clipboard_sync_negotiated_ = false;
    clipboard_outbound_queue_.clear();
    touchbar_outbound_queue_.clear();
    touchbar_granted_mask_ = 0;
    tb_system_.reset();
    tb_media_.reset();
    tb_media_rx_us_ = 0;
    tb_lyric_.reset();
    tb_art_.reset();
    tb_art_base64_.clear();
    tb_spectrum_.reset();
    ++tb_media_version_;
    ++tb_art_version_;
    ++tb_spectrum_version_;
    ++touchbar_version_;
    active_transport_ = "lan_connecting";
    lan_ip_ = req.host_ip;
    lan_host_name_.clear();
    lan_fingerprint_ = req.expected_fingerprint;
    lan_rtt_ms_ = -1.0;
    lan_loss_pct_ = 0.0;
    lan_fec_recovered_ = 0;
    lan_unrecoverable_ = 0;
    lan_bitrate_kbps_ = 0;
    lan_udp_bytes_received_ = 0;
    lan_udp_data_bytes_received_ = 0;
    lan_udp_fec_bytes_received_ = 0;
    lan_tcp_total_bytes_received_ = 0;
    lan_tcp_total_bytes_sent_ = 0;
    lan_tcp_fallback_frames_ = 0;
    lan_tcp_video_frames_ = 0;
    lan_error_.clear();
  }
}

void ClientEngine::stop_lan() {
  lan_stop_requested_.store(true, std::memory_order_release);
  {
    std::lock_guard lock(lan_session_mutex_);
    if (active_lan_session_ != nullptr) {
      active_lan_session_->interrupt();
    }
  }
  wake_worker();
  if (lan_worker_.joinable()) {
    lan_worker_.join();
  }
  lan_running_.store(false, std::memory_order_release);
  if (!running_.load(std::memory_order_acquire)) {
    clear_queues_and_state_for_teardown("idle", /*clear_codecs=*/true);
    {
      std::lock_guard lock(mutex_);
      lan_is_usb_ip_ = false;
      lan_user_initiated_ = false;
      if (active_transport_.rfind("lan_", 0) == 0) {
        active_transport_ = "none";
      }
    }
    close_and_reset_decoder();
    if (audio_player_ != nullptr) {
      audio_player_->close();
      audio_player_.reset();
    }
    last_audio_frame_at_ = {};
    decoder_open_profile_.reset();
    surface_attached_.store(false, std::memory_order_release);
    session_.reset();
  }
}

namespace {

std::string extract_json_string_field(const std::string& json,
                                      std::string_view key) {
  const std::string needle = "\"" + std::string(key) + "\"";
  const std::size_t kpos = json.find(needle);
  if (kpos == std::string::npos) {
    return {};
  }
  const std::size_t colon = json.find(':', kpos + needle.size());
  if (colon == std::string::npos) {
    return {};
  }
  const std::size_t q1 = json.find('"', colon + 1);
  if (q1 == std::string::npos) {
    return {};
  }
  std::string out;
  for (std::size_t i = q1 + 1; i < json.size(); ++i) {
    const char c = json[i];
    if (c == '\\' && i + 1 < json.size()) {
      out.push_back(json[++i]);
    } else if (c == '"') {
      return out;
    } else {
      out.push_back(c);
    }
  }
  return {};
}

std::vector<deskmate::platform::LocalLanInterface> parse_extra_local_ifaces_json(
    const std::string& json) {
  std::vector<deskmate::platform::LocalLanInterface> out;
  if (json.empty()) {
    return out;
  }
  std::size_t pos = json.find('[');
  if (pos == std::string::npos) {
    return out;
  }
  ++pos;
  while (pos < json.size()) {
    const std::size_t obj_start = json.find('{', pos);
    if (obj_start == std::string::npos) {
      break;
    }
    bool in_string = false;
    bool escaped = false;
    int depth = 0;
    std::size_t obj_end = std::string::npos;
    for (std::size_t i = obj_start; i < json.size(); ++i) {
      const char c = json[i];
      if (in_string) {
        if (escaped) {
          escaped = false;
        } else if (c == '\\') {
          escaped = true;
        } else if (c == '"') {
          in_string = false;
        }
        continue;
      }
      if (c == '"') {
        in_string = true;
      } else if (c == '{') {
        ++depth;
      } else if (c == '}') {
        --depth;
        if (depth == 0) {
          obj_end = i;
          break;
        }
      }
    }
    if (obj_end == std::string::npos) {
      break;
    }
    const std::string obj = json.substr(obj_start, obj_end - obj_start + 1);
    pos = obj_end + 1;

    std::string name = extract_json_string_field(obj, "name");
    std::string ip = extract_json_string_field(obj, "ip");
    std::string mask = extract_json_string_field(obj, "mask");
    if (ip.empty() ||
        deskmate::lan::validate_lan_address(ip, false) !=
            deskmate::lan::LanPolicyError::Ok) {
      continue;
    }
    const bool is_usb = deskmate::platform::is_usb_network_interface(name, ip);
    const int prio = is_usb ? 250 : deskmate::platform::lan_ipv4_priority(ip);
    if (prio <= 0) {
      continue;
    }
    out.push_back(deskmate::platform::LocalLanInterface{
        std::move(name), std::move(ip), prio, is_usb, std::move(mask)});
  }
  return out;
}

std::string format_discovered_hosts_json(
    const std::vector<deskmate::platform::DiscoveredLanHost>& hosts) {
  std::ostringstream json;
  json << '[';
  for (std::size_t i = 0; i < hosts.size(); ++i) {
    if (i > 0) {
      json << ',';
    }
    const auto& h = hosts[i];
    json << '{'
         << "\"ip\":\"" << json_escape(h.ip) << "\","
         << "\"tcpPort\":" << h.tcp_port << ','
         << "\"hostName\":\"" << json_escape(h.host_name) << "\","
         << "\"osTag\":\"" << json_escape(h.os_tag) << "\","
         << "\"fingerprint\":\"" << json_escape(h.fingerprint) << "\","
         << "\"lastSeenMs\":" << h.last_seen_ms << ','
         << "\"isUsbIp\":" << (h.is_usb_ip ? "true" : "false") << ','
         << "\"usbIps\":[";
    for (std::size_t j = 0; j < h.advertised_usb_ips.size(); ++j) {
      if (j > 0) {
        json << ',';
      }
      json << '"' << json_escape(h.advertised_usb_ips[j]) << '"';
    }
    json << "]}";
  }
  json << ']';
  return json.str();
}

}  // namespace

std::string ClientEngine::discover_lan_hosts_json(
    int timeout_ms, const std::string& extra_ifaces_json) {
  const auto clamped =
      static_cast<std::uint32_t>(std::clamp(timeout_ms, 150, 3000));
  const auto extra_ifaces = parse_extra_local_ifaces_json(extra_ifaces_json);
  deskmate::platform::LanDiscoveryClient client;
  const auto hosts = client.discover(clamped,
                                     deskmate::lan::kDefaultLanDiscoveryUdpPort,
                                     false, {}, extra_ifaces);
  return format_discovered_hosts_json(hosts);
}

std::string ClientEngine::probe_lan_host_json(const std::string& target_ip,
                                              int timeout_ms) {
  if (deskmate::lan::validate_lan_address(target_ip, false) !=
      deskmate::lan::LanPolicyError::Ok) {
    return "[]";
  }
  const auto clamped = static_cast<std::uint32_t>(std::clamp(timeout_ms, 150, 3000));
  deskmate::platform::LanDiscoveryClient client;
  const auto hosts = client.discover(clamped,
                                     deskmate::lan::kDefaultLanDiscoveryUdpPort,
                                     false, target_ip);
  return format_discovered_hosts_json(hosts);
}

std::string ClientEngine::get_lan_trusted_hosts_json(
    const std::string& trust_store_path) {
  if (trust_store_path.empty()) {
    return "[]";
  }
  deskmate::platform::LanIdentityStore store;
  if (!store.load_or_create(trust_store_path)) {
    return "[]";
  }
  const auto peers = store.trusted_devices();
  std::ostringstream json;
  json << '[';
  for (std::size_t i = 0; i < peers.size(); ++i) {
    if (i > 0) {
      json << ',';
    }
    const auto& p = peers[i];
    json << '{'
         << "\"fingerprint\":\"" << json_escape(p.fingerprint) << "\","
         << "\"name\":\"" << json_escape(p.device_name) << "\","
         << "\"lastSeenMs\":" << (p.last_seen_epoch_s * 1000LL)
         << '}';
  }
  json << ']';
  return json.str();
}

bool ClientEngine::forget_lan_host(const std::string& trust_store_path,
                                   const std::string& fingerprint) {
  if (trust_store_path.empty() || fingerprint.empty()) {
    return false;
  }
  deskmate::platform::LanIdentityStore store;
  if (!store.load_or_create(trust_store_path)) {
    return false;
  }
  return store.revoke_device(fingerprint);
}

std::string ClientEngine::parse_lan_pairing_uri_json(const std::string& uri) {
  deskmate::lan::LanPairingEndpoint parsed;
  if (deskmate::lan::parse_pairing_uri(uri, parsed, false) !=
      deskmate::lan::LanPolicyError::Ok) {
    return "{\"valid\":false,\"error\":\"invalid_or_non_private_uri\"}";
  }
  std::ostringstream json;
  json << "{\"valid\":true,"
       << "\"ip\":\"" << json_escape(parsed.ip) << "\","
       << "\"port\":" << parsed.port << ','
       << "\"fingerprint\":\"" << json_escape(parsed.fingerprint_hex) << "\","
       << "\"token\":\"" << json_escape(deskmate::lan::hex_encode(parsed.token))
       << "\","
       << "\"name\":\"" << json_escape(parsed.name) << "\"}";
  return json.str();
}

bool ClientEngine::reconnect_session() {
  if (!running()) {
    return false;
  }
  reconnect_requested_.store(true, std::memory_order_release);
  wake_worker();
  LOGI("session soft reconnect requested");
  return true;
}

void ClientEngine::request_stop() {
  stop_requested_.store(true, std::memory_order_release);
  lan_stop_requested_.store(true, std::memory_order_release);
  {
    std::lock_guard lock(io_mutex_);
    if (io_ != nullptr) {
      io_->cancel();
    }
  }
  {
    std::lock_guard lock(lan_session_mutex_);
    if (active_lan_session_ != nullptr) {
      active_lan_session_->interrupt();
    }
  }
  wake_worker();
}

void ClientEngine::stop() {
  request_stop();
  if (worker_.joinable()) {
    worker_.join();
  }
  if (lan_worker_.joinable()) {
    lan_worker_.join();
  }
  running_.store(false, std::memory_order_release);
  lan_running_.store(false, std::memory_order_release);
  clear_queues_and_state_for_teardown("idle", /*clear_codecs=*/true);
  {
    std::lock_guard lock(mutex_);
    active_transport_ = "none";
    lan_is_usb_ip_ = false;
    lan_user_initiated_ = false;
  }
  close_and_reset_decoder();
  if (audio_player_ != nullptr) {
    audio_player_->close();
    audio_player_.reset();
  }
  last_audio_frame_at_ = {};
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
  {
    std::lock_guard lock(io_mutex_);
    io_.reset();
  }
  {
    std::lock_guard lock(mic_mutex_);
    mic_control_outbound_queue_.clear();
    mic_uplink_queue_.clear();
    has_pending_mic_control_.store(false, std::memory_order_release);
    has_pending_mic_uplink_.store(false, std::memory_order_release);
    mic_capture_active_ = false;
    mic_active_session_gen_ = 0;
    mic_active_request_gen_ = 0;
    if (mic_requested_ || mic_remote_muted_ || mic_hot_standby_ ||
        mic_driver_unavailable_ || mic_host_ack_) {
      mic_requested_ = false;
      mic_remote_muted_ = false;
      mic_hot_standby_ = false;
      mic_muted_ = true;
      mic_driver_unavailable_ = false;
      mic_host_ack_ = false;
      ++mic_control_seq_;
    }
    ++mic_request_gen_;
  }
}

void ClientEngine::set_surface(ANativeWindow* window) {
  ANativeWindow* previous = nullptr;
  std::uint64_t target_ack = 0;
  bool should_bump_surface_gen = false;
  bool should_reset_readiness = false;
  {
    std::lock_guard lock(surface_mutex_);
    previous = pending_window_;
    pending_window_ = window;
    if (window == nullptr) {
      target_ack = surface_detach_ack_ + 1;
      surface_detached_.store(true, std::memory_order_release);
      should_reset_readiness = true;
    } else {
      surface_changed_.store(true, std::memory_order_release);
      if (window != active_window_ && window != previous) {
        should_bump_surface_gen = true;
        should_reset_readiness = true;
      }
    }
  }
  if (should_bump_surface_gen) {
    surface_generation_.fetch_add(1U, std::memory_order_acq_rel);
  }
  if (should_reset_readiness) {
    std::lock_guard lock(mutex_);
    reset_readiness_state_locked();
  }
  // Java transferred a reference to us; drop the superseded one only after the
  // swap so the decoder never sees a window that is already released.
  if (previous != nullptr) {
    ANativeWindow_release(previous);
  }
  decoder_dirty_.store(true, std::memory_order_release);
  if (window != nullptr) {
    wake_worker();
    return;
  }

  // Synchronous detach for surfaceDestroyed(): guarantee the decoder is closed
  // and active_window_ is released before returning to Java.
  if (!running()) {
    ANativeWindow* retired = nullptr;
    {
      std::lock_guard lifecycle_lock(decoder_lifecycle_mutex_);
      (void)surface_detached_.exchange(false, std::memory_order_acq_rel);
      close_and_reset_decoder();
      decoder_open_profile_.reset();
      surface_attached_.store(false, std::memory_order_release);
      std::lock_guard lock(surface_mutex_);
      retired = active_window_;
      active_window_ = nullptr;
      ++surface_detach_ack_;
    }
    surface_cv_.notify_all();
    if (retired != nullptr) {
      ANativeWindow_release(retired);
    }
    return;
  }

  wake_worker();
  {
    std::unique_lock lock(surface_mutex_);
    surface_cv_.wait_for(lock, std::chrono::milliseconds(150), [&] {
      return surface_detach_ack_ >= target_ack || !running();
    });
  }
  // Ensure teardown is complete even if the worker timed out or is inside
  // ensure_decoder() when surfaceDestroyed() returned.
  ANativeWindow* retired = nullptr;
  bool notified = false;
  {
    std::lock_guard lifecycle_lock(decoder_lifecycle_mutex_);
    if (surface_detached_.exchange(false, std::memory_order_acq_rel)) {
      close_and_reset_decoder();
      decoder_open_profile_.reset();
      surface_attached_.store(false, std::memory_order_release);
      {
        std::lock_guard lock(surface_mutex_);
        retired = active_window_;
        active_window_ = nullptr;
        ++surface_detach_ack_;
      }
      notified = true;
    }
  }
  if (notified) {
    surface_cv_.notify_all();
  }
  if (retired != nullptr) {
    ANativeWindow_release(retired);
  }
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

void ClientEngine::set_audio_playback_enabled(bool enabled) {
  const bool prev =
      audio_playback_enabled_.exchange(enabled, std::memory_order_acq_rel);
  if (!enabled) {
    {
      std::lock_guard lock(mutex_);
      audio_active_ = false;
      audio_diag_ = AudioDiagnostics{};
    }
    wake_worker();
  } else if (!prev) {
    wake_worker();
  }
}

void ClientEngine::set_display_trackpad_tuning(float pointer_speed,
                                               float scroll_speed) {
  const double clamped_ptr =
      std::clamp(static_cast<double>(pointer_speed), 0.4, 4.0);
  const double clamped_scroll =
      std::clamp(static_cast<double>(scroll_speed), 0.25, 4.0);
  const auto ptr_u16 =
      static_cast<std::uint32_t>(std::lround(clamped_ptr * 1000.0));
  const auto scroll_u16 =
      static_cast<std::uint32_t>(std::lround(clamped_scroll * 1000.0));
  display_trackpad_tuning_.store((ptr_u16 << 16U) | (scroll_u16 & 0xFFFFU),
                                 std::memory_order_relaxed);
}

bool ClientEngine::set_work_mode(int mode) {
  if (mode != static_cast<int>(deskmate::protocol::WorkMode::ExtendedDisplay) &&
      mode !=
          static_cast<int>(deskmate::protocol::WorkMode::KeyboardTrackpad) &&
      mode != static_cast<int>(deskmate::protocol::WorkMode::MirrorDisplay) &&
      mode != static_cast<int>(deskmate::protocol::WorkMode::DrawingTablet)) {
    return false;
  }
  desired_work_mode_.store(mode, std::memory_order_release);
  pending_work_mode_.store(mode, std::memory_order_release);
  {
    std::lock_guard lock(mutex_);
    if (work_mode_ != mode) {
      work_mode_ = mode;
      reset_readiness_state_locked();
    }
  }
  wake_worker();
  LOGI("requested work mode=%d", mode);
  return true;
}

bool ClientEngine::set_stream_quality(int preset, int max_bitrate_mbps) {
  const int normalized_preset = (preset == 1) ? 1 : 0;
  const int normalized_bitrate =
      max_bitrate_mbps <= 0 ? 0 : std::clamp(max_bitrate_mbps, 5, 120);
  desired_quality_preset_.store(normalized_preset, std::memory_order_release);
  desired_max_bitrate_mbps_.store(normalized_bitrate,
                                  std::memory_order_release);
  pending_stream_quality_.store(true, std::memory_order_release);
  wake_worker();
  LOGI("requested stream quality preset=%d max_bitrate_mbps=%d",
       normalized_preset, normalized_bitrate);
  return true;
}

bool ClientEngine::set_color_profile(int color_mode) {
  const int normalized = (color_mode >= 0 && color_mode <= 2) ? color_mode : 0;
  desired_color_profile_.store(normalized, std::memory_order_release);
  pending_color_profile_.store(true, std::memory_order_release);
  wake_worker();
  LOGI("requested color profile mode=%d", normalized);
  return true;
}

bool ClientEngine::set_dynamic_range_mode(int dynamic_range_mode) {
  const int normalized =
      (dynamic_range_mode == 1 || dynamic_range_mode == 2) ? dynamic_range_mode
                                                           : 0;
  desired_dynamic_range_.store(normalized, std::memory_order_release);
  pending_color_profile_.store(true, std::memory_order_release);
  wake_worker();
  LOGI("requested dynamic range mode=%d", normalized);
  return true;
}

void ClientEngine::set_client_hdr_capabilities(
    bool supports_hevc_main10, bool supports_hdr10_display,
    const std::string& hevc_hw_codec_name) {
  client_supports_hevc_main10_.store(supports_hevc_main10,
                                     std::memory_order_release);
  client_supports_hdr10_display_.store(supports_hdr10_display,
                                       std::memory_order_release);
  {
    std::lock_guard lock(mutex_);
    hevc_hw_codec_name_ = hevc_hw_codec_name;
  }
  LOGI("client HDR caps main10=%d hdr10_display=%d codec=%s",
       supports_hevc_main10 ? 1 : 0, supports_hdr10_display ? 1 : 0,
       hevc_hw_codec_name.c_str());
}

void ClientEngine::set_client_hevc444_support(bool supported) {
  client_supports_hevc_444_.store(supported, std::memory_order_release);
  LOGI("client HEVC 4:4:4 support=%d", supported ? 1 : 0);
}

bool ClientEngine::can_use_hardware_main10() const {
  return client_supports_hevc_main10_.load(std::memory_order_acquire) &&
         !runtime_main10_fallback_.load(std::memory_order_acquire);
}

void ClientEngine::trigger_runtime_main10_fallback(const char* reason) {
  const bool already =
      runtime_main10_fallback_.exchange(true, std::memory_order_acq_rel);
  hdr_fallback_8bit_.store(true, std::memory_order_release);
  pending_color_profile_.store(true, std::memory_order_release);
  wake_worker();
  if (!already) {
    LOGE("runtime P010 Main10 fallback latched (%s); requesting 8-bit NV12",
         reason != nullptr ? reason : "unknown");
  }
}

bool ClientEngine::send_input(std::uint8_t kind, std::uint8_t pointer_id,
                              std::uint16_t flags, float x, float y, float dx,
                              float dy, std::uint32_t keycode) {
  bool queued = false;
  {
    std::scoped_lock lock(mutex_, input_mutex_);
    deskmate::protocol::InputEvent event;
    event.kind = static_cast<deskmate::protocol::InputKind>(kind);
    event.pointer_id = pointer_id;
    event.flags = flags;
    event.x = x;
    event.y = y;
    event.dx = dx;
    event.dy = dy;
    event.keycode = keycode;
    event.timestamp_us = steady_now_us();
    queued = enqueue_input_frame_locked(
        input_queue_, input_seq_queue_, next_outbound_input_seq_,
        std::span<const deskmate::protocol::InputEvent>(&event, 1),
        kMaxQueuedInput, input_rejected_);
  }
  if (queued) {
    has_pending_input_.store(true, std::memory_order_release);
    wake_worker();
  }
  return queued;
}

bool ClientEngine::send_text_input(const std::string& utf8) {
  if (utf8.empty() || utf8.size() > deskmate::protocol::kMaxTextInputBytes ||
      !deskmate::protocol::is_valid_utf8(utf8)) {
    return false;
  }
  {
    std::scoped_lock lock(mutex_, input_mutex_);
    if (!running() || state_ != "streaming" ||
        (host_capabilities_.input_capabilities &
         deskmate::protocol::kInputCapTextInput) == 0) {
      return false;
    }
    if (text_input_outbound_queue_.size() >= kMaxQueuedTextInput) {
      text_input_outbound_queue_.pop_front();
      if (!text_input_seq_queue_.empty()) {
        text_input_seq_queue_.pop_front();
      }
    }
    text_input_outbound_queue_.push_back(utf8);
    text_input_seq_queue_.push_back(++next_outbound_input_seq_);
    has_pending_text_input_.store(true, std::memory_order_release);
  }
  wake_worker();
  return true;
}

bool ClientEngine::send_pen_input(std::uint8_t phase, std::uint16_t flags,
                                  float x, float y, float pressure,
                                  float tilt_x, float tilt_y, float twist) {
  {
    std::lock_guard lock(input_mutex_);
    if (pen_input_queue_.size() >= kMaxQueuedInput) {
      pen_input_queue_.pop_front();
      input_rejected_.fetch_add(1, std::memory_order_relaxed);
    }
    deskmate::protocol::PenInputEvent event;
    event.phase = static_cast<deskmate::protocol::PenPhase>(phase);
    event.flags = flags;
    event.x = x;
    event.y = y;
    event.pressure = pressure;
    event.tilt_x = tilt_x;
    event.tilt_y = tilt_y;
    event.twist = twist;
    event.timestamp_us = steady_now_us();
    pen_input_queue_.push_back(event);
  }
  has_pending_pen_input_.store(true, std::memory_order_release);
  wake_worker();
  return true;
}

bool ClientEngine::send_touchbar_subscribe(std::uint16_t feature_mask,
                                           std::uint8_t flags,
                                           std::uint8_t spectrum_hz,
                                           std::uint8_t spectrum_bands) {
  deskmate::protocol::TouchBarSubscribeMessage msg;
  msg.flags = flags;
  msg.feature_mask = feature_mask;
  msg.spectrum_hz = spectrum_hz;
  msg.spectrum_bands = spectrum_bands;
  msg.art_max_px = 64;
  msg.system_stats_hz = 1;
  const auto encoded = deskmate::protocol::encode_touch_bar_subscribe(msg);
  if (!encoded) {
    return false;
  }
  {
    std::lock_guard lock(mutex_);
    if (touchbar_outbound_queue_.size() >= 32) {
      touchbar_outbound_queue_.pop_front();
    }
    touchbar_outbound_queue_.push_back(
        deskmate::protocol::ReceivedTouchBarMessage{
            deskmate::protocol::ControlOpcode::TouchBarSubscribe,
            encoded.value()});
    has_pending_touchbar_.store(true, std::memory_order_release);
  }
  wake_worker();
  return true;
}

bool ClientEngine::send_touchbar_action(std::uint8_t action_kind,
                                        std::int32_t param_i32,
                                        const std::string& payload) {
  deskmate::protocol::TouchBarActionMessage msg;
  msg.action_kind =
      static_cast<deskmate::protocol::TouchBarActionKind>(action_kind);
  msg.flags = 0;
  msg.param_i32 = param_i32;
  msg.payload = payload;
  const auto encoded = deskmate::protocol::encode_touch_bar_action(msg);
  if (!encoded) {
    return false;
  }
  {
    std::lock_guard lock(mutex_);
    if (touchbar_outbound_queue_.size() >= 32) {
      touchbar_outbound_queue_.pop_front();
    }
    touchbar_outbound_queue_.push_back(
        deskmate::protocol::ReceivedTouchBarMessage{
            deskmate::protocol::ControlOpcode::TouchBarAction,
            encoded.value()});
    has_pending_touchbar_.store(true, std::memory_order_release);
  }
  wake_worker();
  return true;
}

ClientEngine::ClipboardSendStatus ClientEngine::send_clipboard_text(
    const std::string& utf8) {
  if (utf8.empty()) {
    return ClipboardSendStatus::EmptyPayload;
  }
  if (utf8.size() > deskmate::protocol::kClipboardMaxUtf8Bytes) {
    return ClipboardSendStatus::TooLarge;
  }
  if (!deskmate::protocol::is_valid_utf8(utf8)) {
    return ClipboardSendStatus::InvalidUtf8;
  }
  {
    std::lock_guard lock(mutex_);
    if (!running() ||
        state_ != "streaming" || !clipboard_sync_negotiated_) {
      return ClipboardSendStatus::NotNegotiated;
    }
    if (clipboard_outbound_queue_.size() >= 16) {
      clipboard_outbound_queue_.pop_front();
    }
    clipboard_outbound_queue_.push_back(utf8);
    has_pending_clipboard_.store(true, std::memory_order_release);
  }
  wake_worker();
  return ClipboardSendStatus::Queued;
}

void ClientEngine::set_clipboard_callback(ClipboardCallback callback) {
  std::lock_guard lock(clipboard_cb_mutex_);
  clipboard_callback_ = std::move(callback);
}

bool ClientEngine::set_mic_capture_gate(bool active,
                                        std::uint64_t expected_session_gen,
                                        std::uint64_t expected_request_gen) {
  if (!active) {
    std::lock_guard lock(mic_mutex_);
    mic_capture_active_ = false;
    mic_active_session_gen_ = 0;
    mic_active_request_gen_ = 0;
    mic_uplink_queue_.clear();
    has_pending_mic_uplink_.store(false, std::memory_order_release);
    return true;
  }
  if (!running()) {
    return false;
  }
  bool is_streaming = false;
  {
    std::lock_guard state_lock(mutex_);
    is_streaming = (state_ == "streaming");
  }
  std::lock_guard lock(mic_mutex_);
  if (!is_streaming || !mic_requested_ || mic_session_gen_ == 0 ||
      expected_session_gen != mic_session_gen_ ||
      expected_request_gen != mic_request_gen_) {
    mic_capture_active_ = false;
    mic_active_session_gen_ = 0;
    mic_active_request_gen_ = 0;
    mic_uplink_queue_.clear();
    has_pending_mic_uplink_.store(false, std::memory_order_release);
    return false;
  }
  mic_capture_active_ = true;
  mic_active_session_gen_ = expected_session_gen;
  mic_active_request_gen_ = expected_request_gen;
  return true;
}

bool ClientEngine::request_mic_hot_standby(bool enabled) {
  if (enabled) {
    if (!running()) {
      return false;
    }
    bool is_streaming = false;
    {
      std::lock_guard state_lock(mutex_);
      is_streaming = (state_ == "streaming");
    }
    if (!is_streaming) {
      return false;
    }
    {
      std::lock_guard lock(mic_mutex_);
      mic_driver_unavailable_ = false;
      mic_host_ack_ = false;
      mic_hot_standby_ = true;
      mic_muted_ = true;
      mic_uplink_queue_.clear();
      has_pending_mic_uplink_.store(false, std::memory_order_release);

      deskmate::protocol::MicControlMessage start_msg;
      start_msg.command = deskmate::protocol::MicControlCommand::Start;
      start_msg.flags = 0;
      start_msg.sample_rate_hz = deskmate::protocol::kDefaultMicSampleRateHz;
      start_msg.channels = deskmate::protocol::kDefaultMicChannels;

      deskmate::protocol::MicControlMessage mute_msg;
      mute_msg.command = deskmate::protocol::MicControlCommand::Mute;
      mute_msg.flags = 0;
      mute_msg.sample_rate_hz = deskmate::protocol::kDefaultMicSampleRateHz;
      mute_msg.channels = deskmate::protocol::kDefaultMicChannels;

      while (mic_control_outbound_queue_.size() > 14) {
        mic_control_outbound_queue_.pop_front();
      }
      mic_control_outbound_queue_.push_back(start_msg);
      mic_control_outbound_queue_.push_back(mute_msg);
      has_pending_mic_control_.store(true, std::memory_order_release);
      ++mic_control_seq_;
    }
    wake_worker();
    return true;
  }

  {
    std::lock_guard lock(mic_mutex_);
    const bool was_standby = mic_hot_standby_;
    mic_hot_standby_ = false;
    mic_muted_ = true;
    mic_uplink_queue_.clear();
    has_pending_mic_uplink_.store(false, std::memory_order_release);
    if (was_standby && running()) {
      deskmate::protocol::MicControlMessage stop_msg;
      stop_msg.command = deskmate::protocol::MicControlCommand::Stop;
      stop_msg.flags = 0;
      stop_msg.sample_rate_hz = deskmate::protocol::kDefaultMicSampleRateHz;
      stop_msg.channels = deskmate::protocol::kDefaultMicChannels;
      if (mic_control_outbound_queue_.size() >= 16) {
        mic_control_outbound_queue_.pop_front();
      }
      mic_control_outbound_queue_.push_back(stop_msg);
      has_pending_mic_control_.store(true, std::memory_order_release);
    }
    ++mic_control_seq_;
  }
  if (running()) {
    wake_worker();
  }
  return true;
}

bool ClientEngine::set_mic_muted(bool muted) {
  bool should_wake = false;
  {
    std::lock_guard lock(mic_mutex_);
    mic_muted_ = muted;
    if (muted) {
      mic_uplink_queue_.clear();
      has_pending_mic_uplink_.store(false, std::memory_order_release);
    }
    if (running() && (mic_hot_standby_ || mic_requested_ || mic_capture_active_)) {
      deskmate::protocol::MicControlMessage msg;
      msg.command = muted ? deskmate::protocol::MicControlCommand::Mute
                          : deskmate::protocol::MicControlCommand::Unmute;
      msg.flags = 0;
      msg.sample_rate_hz = deskmate::protocol::kDefaultMicSampleRateHz;
      msg.channels = deskmate::protocol::kDefaultMicChannels;
      if (mic_control_outbound_queue_.size() >= 16) {
        mic_control_outbound_queue_.pop_front();
      }
      mic_control_outbound_queue_.push_back(msg);
      has_pending_mic_control_.store(true, std::memory_order_release);
      should_wake = true;
    }
    ++mic_control_seq_;
  }
  if (should_wake) {
    wake_worker();
  }
  return true;
}

bool ClientEngine::send_uplink_mic_pcm(const std::uint8_t* pcm,
                                       std::size_t bytes,
                                       std::uint32_t sample_rate_hz,
                                       std::uint8_t channels,
                                       std::uint16_t flags) {
  if (pcm == nullptr || bytes == 0 || !running()) {
    return false;
  }
  deskmate::protocol::AudioFrame frame;
  frame.codec = deskmate::protocol::AudioCodec::PcmS16Le;
  frame.channels = channels > 0 ? channels : 1;
  frame.sample_rate_hz = sample_rate_hz > 0 ? sample_rate_hz : 48000;
  frame.flags = static_cast<std::uint16_t>(
      flags | deskmate::protocol::kAudioFlagUplinkMic);
  frame.data.assign(pcm, pcm + bytes);
  {
    std::lock_guard lock(mic_mutex_);
    const bool host_gate_ok =
        mic_capture_active_ && mic_requested_ && !mic_remote_muted_ &&
        !mic_muted_ && mic_session_gen_ != 0 &&
        mic_active_session_gen_ == mic_session_gen_ &&
        mic_active_request_gen_ == mic_request_gen_;
    const bool standby_gate_ok =
        mic_hot_standby_ && !mic_driver_unavailable_ && !mic_remote_muted_ &&
        !mic_muted_ && mic_session_gen_ != 0;
    if (!host_gate_ok && !standby_gate_ok) {
      return false;
    }
    if (mic_uplink_queue_.size() >= 8) {
      mic_uplink_queue_.pop_front();
    }
    mic_uplink_queue_.push_back(std::move(frame));
    has_pending_mic_uplink_.store(true, std::memory_order_release);
  }
  wake_worker();
  return true;
}

bool ClientEngine::send_mic_control(std::uint8_t command, std::uint8_t flags,
                                    std::uint32_t sample_rate_hz,
                                    std::uint8_t channels) {
  if (!running()) {
    return false;
  }
  deskmate::protocol::MicControlMessage msg;
  msg.command = static_cast<deskmate::protocol::MicControlCommand>(command);
  msg.flags = flags;
  msg.sample_rate_hz = sample_rate_hz;
  msg.channels = channels;
  {
    std::lock_guard lock(mic_mutex_);
    if (msg.command == deskmate::protocol::MicControlCommand::StatusReport &&
        (flags & deskmate::protocol::kMicControlFlagAck) == 0) {
      mic_requested_ = false;
      mic_remote_muted_ = false;
      mic_capture_active_ = false;
      mic_active_session_gen_ = 0;
      mic_active_request_gen_ = 0;
      mic_uplink_queue_.clear();
      has_pending_mic_uplink_.store(false, std::memory_order_release);
      ++mic_request_gen_;
      ++mic_control_seq_;
    }
    if (mic_control_outbound_queue_.size() >= 16) {
      mic_control_outbound_queue_.pop_front();
    }
    mic_control_outbound_queue_.push_back(msg);
    has_pending_mic_control_.store(true, std::memory_order_release);
  }
  wake_worker();
  return true;
}

void ClientEngine::touch_snapshot(
    std::span<const deskmate::platform::TouchSample> samples, bool cancel,
    bool canvas_touch) {
  if (!touch_enabled_.load(std::memory_order_acquire) && !cancel) {
    return;
  }
  const std::uint32_t tuning =
      display_trackpad_tuning_.load(std::memory_order_relaxed);
  const std::uint64_t now_us = steady_now_us();
  bool queued = false;
  {
    std::scoped_lock lock(mutex_, input_mutex_);
    auto events = touches_.update(samples, cancel);
    for (auto& event : events) {
      if (canvas_touch) {
        event.flags = static_cast<std::uint16_t>(
            event.flags | deskmate::protocol::kInputFlagCanvasTouch);
      }
      event.keycode = tuning;
      event.timestamp_us = now_us;
    }
    queued = enqueue_input_frame_locked(
        input_queue_, input_seq_queue_, next_outbound_input_seq_, events,
        kMaxQueuedInput, input_rejected_);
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
  const std::uint32_t tuning =
      display_trackpad_tuning_.load(std::memory_order_relaxed);
  const std::uint64_t now_us = steady_now_us();
  bool queued = false;
  {
    std::scoped_lock lock(mutex_, input_mutex_);
    auto events = touches_.release_all(true);
    for (auto& event : events) {
      event.keycode = tuning;
      event.timestamp_us = now_us;
    }
    queued = enqueue_input_frame_locked(
        input_queue_, input_seq_queue_, next_outbound_input_seq_, events,
        kMaxQueuedInput, input_rejected_);
  }
  if (queued) {
    has_pending_input_.store(true, std::memory_order_release);
    wake_worker();
  }
}

ClientEngine::InputQueueDebugState ClientEngine::input_queue_debug_state()
    const {
  std::scoped_lock lock(const_cast<std::mutex&>(input_mutex_));
  InputQueueDebugState out;
  out.events.assign(input_queue_.begin(), input_queue_.end());
  out.seqs.assign(input_seq_queue_.begin(), input_seq_queue_.end());
  return out;
}

void ClientEngine::drain_ordered_input_and_text() {
  std::deque<deskmate::protocol::InputEvent> pending_input;
  std::deque<std::uint64_t> pending_input_seqs;
  std::deque<std::string> pending_text;
  std::deque<std::uint64_t> pending_text_seqs;
  {
    std::scoped_lock lock(mutex_, input_mutex_);
    has_pending_input_.store(false, std::memory_order_release);
    has_pending_text_input_.store(false, std::memory_order_release);
    pending_input.swap(input_queue_);
    pending_input_seqs.swap(input_seq_queue_);
    pending_text.swap(text_input_outbound_queue_);
    pending_text_seqs.swap(text_input_seq_queue_);
  }
  if ((pending_input.empty() && pending_text.empty()) || session_ == nullptr) {
    return;
  }
  std::uint64_t sent = 0;
  std::uint64_t rejected = 0;
  std::size_t in_idx = 0;
  std::size_t tx_idx = 0;
  while (in_idx < pending_input.size() && tx_idx < pending_text.size()) {
    const std::uint64_t in_seq =
        in_idx < pending_input_seqs.size() ? pending_input_seqs[in_idx] : 0;
    const std::uint64_t tx_seq =
        tx_idx < pending_text_seqs.size() ? pending_text_seqs[tx_idx] : 0;
    if (in_seq <= tx_seq) {
      if (session_->send_input(pending_input[in_idx++]) ==
          deskmate::protocol::SessionCommandStatus::Ok) {
        ++sent;
      } else {
        ++rejected;
      }
    } else {
      (void)session_->send_text_input(pending_text[tx_idx++]);
    }
  }
  while (in_idx < pending_input.size()) {
    if (session_->send_input(pending_input[in_idx++]) ==
        deskmate::protocol::SessionCommandStatus::Ok) {
      ++sent;
    } else {
      ++rejected;
    }
  }
  while (tx_idx < pending_text.size()) {
    (void)session_->send_text_input(pending_text[tx_idx++]);
  }
  if (sent > 0) {
    input_events_.fetch_add(sent, std::memory_order_relaxed);
  }
  if (rejected > 0) {
    input_rejected_.fetch_add(rejected, std::memory_order_relaxed);
  }
}

void ClientEngine::clear_queues_and_state_for_teardown(const char* next_state,
                                                       bool clear_codecs) {
  {
    std::scoped_lock lock(mutex_, input_mutex_);
    state_ = next_state;
    audio_active_ = false;
    audio_diag_ = AudioDiagnostics{};
    host_capabilities_ = deskmate::protocol::HostCapabilities{};
    reset_readiness_state_locked();
    clipboard_sync_negotiated_ = false;
    clipboard_outbound_queue_.clear();
    touchbar_outbound_queue_.clear();
    input_queue_.clear();
    input_seq_queue_.clear();
    text_input_outbound_queue_.clear();
    text_input_seq_queue_.clear();
    pen_input_queue_.clear();
    next_outbound_input_seq_ = 0;
    if (clear_codecs) {
      active_codec_.clear();
      active_resolution_.clear();
    }
  }
  has_pending_input_.store(false, std::memory_order_release);
  has_pending_text_input_.store(false, std::memory_order_release);
  has_pending_pen_input_.store(false, std::memory_order_release);
  has_pending_touchbar_.store(false, std::memory_order_release);
  has_pending_clipboard_.store(false, std::memory_order_release);
}

void ClientEngine::close_and_reset_decoder() {
  std::shared_ptr<VideoDecoder> old_decoder;
  {
    std::lock_guard lock(mutex_);
    old_decoder = std::move(decoder_);
  }
  if (old_decoder != nullptr) {
    old_decoder->close();
  }
}

void ClientEngine::recover_decoder(const char* reason) {
  if (session_ == nullptr ||
      session_->state() != deskmate::protocol::SessionState::Streaming) {
    return;
  }
  bool has_profile = false;
  {
    std::lock_guard lock(mutex_);
    has_profile = decoder_config_.has_value();
  }
  bool has_window = false;
  {
    std::lock_guard lock(surface_mutex_);
    has_window = (active_window_ != nullptr || pending_window_ != nullptr);
  }
  if (!has_profile || !has_window) {
    return;
  }
  LOGI("recovering decoder reason=%s", reason != nullptr ? reason : "unknown");
  if (decoder_ != nullptr) {
    close_and_reset_decoder();
    decoder_open_profile_.reset();
    surface_attached_.store(false, std::memory_order_release);
  }
  decoder_recoveries_.fetch_add(1, std::memory_order_relaxed);
  if (ensure_decoder() && session_ != nullptr &&
      session_->state() == deskmate::protocol::SessionState::Streaming) {
    (void)request_recovery(
        deskmate::platform::RecoveryRequestSource::DecoderError);
  }
}

void ClientEngine::flush_pen_input() {
  std::deque<deskmate::protocol::PenInputEvent> pending;
  {
    std::lock_guard lock(input_mutex_);
    pending.swap(pen_input_queue_);
  }
  if (pending.empty() || session_ == nullptr) {
    return;
  }
  std::uint64_t sent = 0;
  std::uint64_t rejected = 0;
  for (const auto& event : pending) {
    if (session_->send_pen_input(event) ==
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

void ClientEngine::flush_touchbar() {
  std::deque<deskmate::protocol::ReceivedTouchBarMessage> pending;
  {
    std::lock_guard lock(mutex_);
    pending.swap(touchbar_outbound_queue_);
  }
  if (pending.empty() || session_ == nullptr) {
    return;
  }
  for (const auto& msg : pending) {
    (void)session_->send_touch_bar_message(msg.opcode, msg.body);
  }
}

void ClientEngine::flush_clipboard() {
  std::deque<std::string> pending;
  {
    std::lock_guard lock(mutex_);
    pending.swap(clipboard_outbound_queue_);
  }
  if (pending.empty() || session_ == nullptr) {
    return;
  }
  for (const auto& utf8 : pending) {
    (void)session_->send_clipboard_text(utf8);
  }
}

void ClientEngine::flush_mic_control() {
  std::deque<deskmate::protocol::MicControlMessage> pending;
  {
    std::lock_guard lock(mic_mutex_);
    pending.swap(mic_control_outbound_queue_);
  }
  if (pending.empty() || session_ == nullptr) {
    return;
  }
  for (const auto& msg : pending) {
    (void)session_->send_mic_control(msg);
  }
}

void ClientEngine::flush_mic_uplink() {
  std::deque<deskmate::protocol::AudioFrame> pending;
  bool allowed = false;
  {
    std::lock_guard lock(mic_mutex_);
    const bool host_gate_ok =
        mic_capture_active_ && mic_requested_ && !mic_remote_muted_ &&
        !mic_muted_ && mic_session_gen_ != 0 &&
        mic_active_session_gen_ == mic_session_gen_ &&
        mic_active_request_gen_ == mic_request_gen_;
    const bool standby_gate_ok =
        mic_hot_standby_ && !mic_driver_unavailable_ && !mic_remote_muted_ &&
        !mic_muted_ && mic_session_gen_ != 0;
    allowed = host_gate_ok || standby_gate_ok;
    if (allowed) {
      pending.swap(mic_uplink_queue_);
    } else {
      mic_uplink_queue_.clear();
    }
  }
  if (!allowed || pending.empty() || session_ == nullptr ||
      session_->state() != deskmate::protocol::SessionState::Streaming) {
    return;
  }
  const std::uint64_t now_us = steady_now_us();
  for (auto& frame : pending) {
    (void)session_->send_uplink_audio_frame(frame, now_us);
  }
}

bool ClientEngine::ensure_decoder() {
  std::lock_guard lifecycle_lock(decoder_lifecycle_mutex_);
  std::optional<deskmate::protocol::StreamProfile> profile;
  std::uint32_t target_stream_id = 0;
  std::shared_ptr<VideoDecoder::Counters> counters;
  {
    std::lock_guard lock(mutex_);
    profile = decoder_config_;
    target_stream_id =
        active_stream_.has_value() ? active_stream_->video_stream_id : 0;
    counters = decoder_counters_;
  }
  if (surface_detached_.exchange(false, std::memory_order_acq_rel)) {
    close_and_reset_decoder();
    decoder_open_profile_.reset();
    surface_attached_.store(false, std::memory_order_release);
    ANativeWindow* retired = nullptr;
    {
      std::lock_guard lock(surface_mutex_);
      retired = active_window_;
      active_window_ = nullptr;
      ++surface_detach_ack_;
    }
    surface_cv_.notify_all();
    if (retired != nullptr) {
      ANativeWindow_release(retired);
    }
  }
  ANativeWindow* retired = nullptr;
  ANativeWindow* redundant = nullptr;
  ANativeWindow* window = nullptr;
  std::uint32_t window_surface_gen = 0;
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
    window_surface_gen = surface_generation_.load(std::memory_order_acquire);
  }
  if (redundant != nullptr) {
    ANativeWindow_release(redundant);
  }
  if (retired != nullptr) {
    close_and_reset_decoder();
    decoder_open_profile_.reset();
    surface_attached_.store(false, std::memory_order_release);
    ANativeWindow_release(retired);
  }
  if (!profile.has_value() || window == nullptr) {
    surface_attached_.store(false, std::memory_order_release);
    return false;
  }
  const int active_color_mode =
      active_color_profile_.load(std::memory_order_acquire);
  const int active_dr = active_dynamic_range_.load(std::memory_order_acquire);
  const bool is_10bit =
      (profile->pixel_format == deskmate::protocol::PixelFormat::P010);
  const int effective_decoder_dynamic_range = is_10bit ? active_dr : 0;
  const bool is_lan_mode = lan_running_.load(std::memory_order_acquire);
  // A renegotiation can change codec, resolution, pixel format, or color/HDR
  // profile; a decoder built for the old profile must be torn down.
  if (decoder_ != nullptr && decoder_->open() &&
      decoder_open_profile_ == profile &&
      decoder_open_color_mode_ == active_color_mode &&
      decoder_open_dynamic_range_ == effective_decoder_dynamic_range &&
      decoder_open_lan_mode_ == is_lan_mode) {
    {
      std::lock_guard lock(mutex_);
      decoder_stream_id_ = target_stream_id;
      decoder_surface_generation_ = window_surface_gen;
    }
    surface_attached_.store(true, std::memory_order_release);
    return true;
  }
  const bool replacing_existing = (decoder_ != nullptr);
  if (decoder_ != nullptr) {
    close_and_reset_decoder();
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
  config.color_mode = active_color_mode;
  config.is_10bit = is_10bit;
  config.dynamic_range_mode = effective_decoder_dynamic_range;
  config.lan_mode = is_lan_mode;
  {
    std::lock_guard lock(mutex_);
    config.preferred_codec_name = hevc_hw_codec_name_;
  }
  auto new_decoder = std::make_shared<VideoDecoder>(
      wake_fd_.load(std::memory_order_acquire));
  std::string error;
  if (!new_decoder->open(config, window, error, std::move(counters))) {
    LOGE("decoder open failed: %s", error.c_str());
    {
      std::lock_guard lock(mutex_);
      last_error_ = error;
    }
    surface_attached_.store(false, std::memory_order_release);
    if (config.is_10bit) {
      trigger_runtime_main10_fallback("p010_decoder_open_failed");
    }
    return false;
  }
  decoder_opens_.fetch_add(1, std::memory_order_relaxed);
  {
    std::lock_guard lock(mutex_);
    decoder_ = std::move(new_decoder);
    decoder_stream_id_ = target_stream_id;
    decoder_surface_generation_ = window_surface_gen;
    active_pixel_format_ = config.is_10bit ? "p010" : "nv12";
    last_error_.clear();
  }
  decoder_open_profile_ = profile;
  decoder_open_color_mode_ = active_color_mode;
  decoder_open_dynamic_range_ = effective_decoder_dynamic_range;
  decoder_open_lan_mode_ = is_lan_mode;
  surface_attached_.store(true, std::memory_order_release);
  if (replacing_existing && session_ != nullptr &&
      session_->state() == deskmate::protocol::SessionState::Streaming) {
    (void)request_recovery(
        deskmate::platform::RecoveryRequestSource::StreamChange);
  }
  return true;
}

void ClientEngine::reset_readiness_state_locked() {
  readiness_work_mode_ = 0;
  readiness_stream_id_ = 0;
  readiness_surface_generation_ = 0;
  readiness_packets_received_ = false;
  readiness_decoded_baseline_ =
      decoder_counters_ != nullptr
          ? decoder_counters_->decoded.load(std::memory_order_relaxed)
          : 0ULL;
  readiness_rendered_baseline_ =
      decoder_counters_ != nullptr
          ? decoder_counters_->rendered.load(std::memory_order_relaxed)
          : 0ULL;
  readiness_highest_stage_ = 0;
  readiness_has_emitted_ = false;
}

void ClientEngine::note_readiness_packet_received(std::uint32_t stream_id) {
  std::lock_guard lock(mutex_);
  if (!active_stream_.has_value() ||
      active_stream_->video_stream_id != stream_id) {
    return;
  }
  if (work_mode_ !=
          static_cast<int>(deskmate::protocol::WorkMode::ExtendedDisplay) &&
      work_mode_ !=
          static_cast<int>(deskmate::protocol::WorkMode::MirrorDisplay)) {
    return;
  }
  const std::uint32_t cur_surface_gen =
      surface_generation_.load(std::memory_order_acquire);
  if (readiness_work_mode_ != work_mode_ ||
      readiness_stream_id_ != stream_id ||
      readiness_surface_generation_ != cur_surface_gen) {
    reset_readiness_state_locked();
    readiness_work_mode_ = work_mode_;
    readiness_stream_id_ = stream_id;
    readiness_surface_generation_ = cur_surface_gen;
  }
  readiness_packets_received_ = true;
}

void ClientEngine::update_session_readiness() {
  if (session_ == nullptr || !session_->readiness_feedback_negotiated() ||
      session_->state() != deskmate::protocol::SessionState::Streaming ||
      !session_->negotiated_stream().has_value()) {
    return;
  }
  const deskmate::protocol::WorkMode wm = session_->work_mode();
  const int wm_int = static_cast<int>(wm);
  const bool is_video_mode =
      wm == deskmate::protocol::WorkMode::ExtendedDisplay ||
      wm == deskmate::protocol::WorkMode::MirrorDisplay;
  const bool is_input_mode =
      wm == deskmate::protocol::WorkMode::KeyboardTrackpad ||
      wm == deskmate::protocol::WorkMode::DrawingTablet;
  if (!is_video_mode && !is_input_mode) {
    return;
  }
  const auto neg = *session_->negotiated_stream();
  const std::uint32_t cur_surface_gen =
      surface_generation_.load(std::memory_order_acquire);
  const bool surface_attached =
      surface_attached_.load(std::memory_order_acquire);

  std::vector<deskmate::protocol::SessionReadinessMessage> pending;
  {
    std::lock_guard lock(mutex_);
    const std::uint32_t expected_stream_id =
        is_video_mode
            ? (active_stream_.has_value() ? active_stream_->video_stream_id
                                          : neg.video_stream_id)
            : 0U;
    if (readiness_work_mode_ != wm_int ||
        readiness_stream_id_ != expected_stream_id ||
        readiness_surface_generation_ != cur_surface_gen) {
      reset_readiness_state_locked();
      readiness_work_mode_ = wm_int;
      readiness_stream_id_ = expected_stream_id;
      readiness_surface_generation_ = cur_surface_gen;
    }
    auto maybe_queue = [&](deskmate::protocol::ReadinessStage stage,
                           std::uint8_t flags, std::uint8_t current_highest,
                           bool current_emitted) {
      const std::uint8_t stage_val = static_cast<std::uint8_t>(stage);
      if (current_emitted && stage_val <= current_highest) {
        return std::pair<std::uint8_t, bool>{current_highest, current_emitted};
      }
      deskmate::protocol::SessionReadinessMessage msg;
      msg.version = deskmate::protocol::kSessionReadinessEncodingVersion;
      msg.work_mode = wm;
      msg.stage = stage;
      msg.flags = flags;
      msg.video_stream_id = expected_stream_id;
      msg.surface_generation = cur_surface_gen;
      msg.config_generation = neg.config_id;
      msg.reason_code = 0;
      pending.push_back(msg);
      return std::pair<std::uint8_t, bool>{stage_val, true};
    };

    std::uint8_t highest = readiness_highest_stage_;
    bool emitted = readiness_has_emitted_;
    if (is_input_mode) {
      std::tie(highest, emitted) = maybe_queue(
          deskmate::protocol::ReadinessStage::InputChannelReady, 0U, highest,
          emitted);
    } else {
      const bool decoder_matches =
          decoder_ != nullptr && surface_attached &&
          decoder_stream_id_ == expected_stream_id &&
          decoder_surface_generation_ == cur_surface_gen;
      const std::uint64_t decoded_now =
          decoder_counters_ != nullptr
              ? decoder_counters_->decoded.load(std::memory_order_relaxed)
              : 0ULL;
      const std::uint64_t rendered_now =
          decoder_counters_ != nullptr
              ? decoder_counters_->rendered.load(std::memory_order_relaxed)
              : 0ULL;
      const bool saw_rendered =
          decoder_matches && rendered_now > readiness_rendered_baseline_;
      const bool saw_decoded =
          decoder_matches &&
          (decoded_now > readiness_decoded_baseline_ || saw_rendered);
      const bool saw_packets = readiness_packets_received_ || saw_decoded;
      if (saw_packets) {
        std::tie(highest, emitted) = maybe_queue(
            deskmate::protocol::ReadinessStage::PacketsReceived,
            deskmate::protocol::kReadinessFlagVideoMode, highest, emitted);
      }
      if (saw_decoded) {
        std::tie(highest, emitted) = maybe_queue(
            deskmate::protocol::ReadinessStage::DecodedOutput,
            deskmate::protocol::kReadinessFlagVideoMode, highest, emitted);
      }
      if (saw_rendered) {
        std::tie(highest, emitted) = maybe_queue(
            deskmate::protocol::ReadinessStage::RenderCommitted,
            deskmate::protocol::kReadinessFlagVideoMode, highest, emitted);
      }
    }
  }

  for (const auto& msg : pending) {
    if (session_->send_session_readiness(msg) !=
        deskmate::protocol::SessionCommandStatus::Ok) {
      break;
    }
    std::lock_guard lock(mutex_);
    if (readiness_work_mode_ == wm_int &&
        readiness_surface_generation_ == cur_surface_gen &&
        readiness_stream_id_ == msg.video_stream_id) {
      const std::uint8_t stage_val = static_cast<std::uint8_t>(msg.stage);
      if (!readiness_has_emitted_ || stage_val > readiness_highest_stage_) {
        readiness_highest_stage_ = stage_val;
        readiness_has_emitted_ = true;
      }
    }
  }
}

void ClientEngine::drain_video() {
  if (session_ == nullptr) {
    return;
  }
  const bool paused =
      session_->state() == deskmate::protocol::SessionState::Paused;
  if (lan_running_.load(std::memory_order_acquire)) {
    lan_session_paused_.store(paused, std::memory_order_release);
  }
  auto frames = session_->take_video_frames();
  if (!frames.empty()) {
    std::shared_ptr<VideoDecoder> dec;
    std::uint32_t expected_stream_id = 0;
    {
      std::lock_guard lock(mutex_);
      dec = decoder_;
      expected_stream_id = decoder_stream_id_;
    }
    std::uint64_t received = 0;
    std::uint64_t pre_dropped = 0;
    std::uint64_t pushed = 0;

    for (auto& frame : frames) {
      ++received;
      if (paused || dec == nullptr ||
          (expected_stream_id != 0 &&
           frame.header.video_stream_id != expected_stream_id)) {
        ++pre_dropped;
        continue;
      }
      note_readiness_packet_received(frame.header.video_stream_id);
      const bool keyframe =
          (frame.header.flags & deskmate::protocol::kFlagKeyFrame) != 0;
      // VideoDecoder::push counts decoder-side drops in its own counters.
      if (dec->push(std::move(frame.payload),
                    static_cast<std::int64_t>(frame.header.timestamp_us),
                    keyframe)) {
        ++pushed;
        if (frame.recovery_id.has_value()) {
          observe_recovery_completion(*frame.recovery_id, steady_now_ns());
        }
      }
    }
    if (received > 0 && lan_running_.load(std::memory_order_acquire)) {
      std::lock_guard lock(lan_session_mutex_);
      if (active_lan_session_ != nullptr) {
        for (std::uint64_t i = 0; i < received; ++i) {
          active_lan_session_->note_tcp_fallback_frame();
        }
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
  if (decoder_ != nullptr &&
      session_ != nullptr &&
      session_->state() == deskmate::protocol::SessionState::Streaming &&
      session_->work_mode() !=
          deskmate::protocol::WorkMode::KeyboardTrackpad &&
      session_->work_mode() != deskmate::protocol::WorkMode::DrawingTablet) {
    VideoDecoder::KeyframeRequestReason reason =
        VideoDecoder::KeyframeRequestReason::None;
    if (decoder_->consume_keyframe_request_with_reason(reason) &&
        request_recovery(recovery_source_from_decoder_reason(reason)) ==
        deskmate::protocol::SessionCommandStatus::Ok) {
      wake_worker();
    }
  }
}

void ClientEngine::drain_audio(
    deskmate::platform::LanClientSession* lan_session) {
  if (session_ == nullptr) {
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  const bool is_lan = audio_is_lan_.load(std::memory_order_acquire);
  const bool udp_audio_active =
      lan_session != nullptr && lan_session->udp_audio_active();
  auto apply_transport_suffix = [&](AudioDiagnostics& diag) {
    if (is_lan && lan_session != nullptr && diag.is_open &&
        !diag.mode.empty()) {
      diag.mode += udp_audio_active ? " · UDP" : " · TCP";
    }
  };
  auto frames = session_->take_audio_frames();
  if (lan_session != nullptr) {
    auto udp_frames = lan_session->take_udp_audio_frames();
    if (!udp_frames.empty()) {
      if (frames.empty()) {
        frames = std::move(udp_frames);
      } else {
        frames.reserve(frames.size() + udp_frames.size());
        for (auto& frame : udp_frames) {
          frames.push_back(std::move(frame));
        }
      }
    }
  }
  if (!audio_playback_enabled_.load(std::memory_order_acquire)) {
    if (audio_player_ != nullptr) {
      audio_player_->close();
      audio_player_.reset();
    }
    last_audio_frame_at_ = {};
    std::lock_guard lock(mutex_);
    audio_active_ = false;
    audio_diag_ = AudioDiagnostics{};
    return;
  }
  if (session_->state() == deskmate::protocol::SessionState::Paused) {
    if (audio_player_ != nullptr) {
      audio_player_->close();
      audio_player_.reset();
    }
    last_audio_frame_at_ = {};
    std::lock_guard lock(mutex_);
    audio_active_ = false;
    audio_diag_ = AudioDiagnostics{};
    return;
  }
  if (frames.empty()) {
    if (audio_player_ != nullptr && audio_player_->is_open() &&
        last_audio_frame_at_.time_since_epoch().count() != 0 &&
        (now - last_audio_frame_at_) >= std::chrono::milliseconds(5000)) {
      audio_player_->close();
      audio_player_.reset();
      last_audio_frame_at_ = {};
      std::lock_guard lock(mutex_);
      audio_active_ = false;
      audio_diag_ = AudioDiagnostics{};
      return;
    }
    if (audio_player_ != nullptr) {
      audio_player_->set_transport_mode(is_lan);
      auto diag = audio_player_->diagnostics();
      apply_transport_suffix(diag);
      std::lock_guard lock(mutex_);
      audio_diag_ = diag;
    }
    return;
  }
  bool pushed_any = false;
  for (const auto& received : frames) {
    if (received.frame.codec != deskmate::protocol::AudioCodec::PcmS16Le ||
        received.frame.data.empty()) {
      continue;
    }
    if (audio_player_ == nullptr) {
      audio_player_ = std::make_unique<AudioPlayer>();
    }
    audio_player_->set_transport_mode(is_lan);
    if (!audio_player_->is_open() || audio_player_->needs_reopen() ||
        audio_player_->sample_rate_hz() != received.frame.sample_rate_hz ||
        audio_player_->channels() != received.frame.channels) {
      if (!audio_player_->open(received.frame.sample_rate_hz,
                               received.frame.channels)) {
        continue;
      }
    }
    audio_player_->push(received.frame.data.data(), received.frame.data.size());
    pushed_any = true;
  }
  if (audio_player_ != nullptr) {
    auto diag = audio_player_->diagnostics();
    apply_transport_suffix(diag);
    std::lock_guard lock(mutex_);
    audio_diag_ = diag;
    if (pushed_any) {
      last_audio_frame_at_ = now;
      audio_active_ = true;
    }
  }
}

void ClientEngine::drain_touchbar() {
  if (session_ == nullptr) {
    return;
  }
  auto messages = session_->take_touch_bar_messages();
  if (messages.empty()) {
    return;
  }
  std::lock_guard lock(mutex_);
  for (const auto& msg : messages) {
    switch (msg.opcode) {
      case deskmate::protocol::ControlOpcode::TouchBarSubscribe: {
        const auto dec =
            deskmate::protocol::decode_touch_bar_subscribe(msg.body);
        if (dec) {
          touchbar_granted_mask_ = dec.value().feature_mask;
          ++touchbar_version_;
        }
        break;
      }
      case deskmate::protocol::ControlOpcode::TouchBarSystemState: {
        const auto dec =
            deskmate::protocol::decode_touch_bar_system_state(msg.body);
        if (dec) {
          tb_system_ = dec.value();
          ++touchbar_version_;
        }
        break;
      }
      case deskmate::protocol::ControlOpcode::TouchBarMediaState: {
        const auto dec =
            deskmate::protocol::decode_touch_bar_media_state(msg.body);
        if (dec) {
          if (tb_media_.has_value() &&
              tb_media_->track_id != dec.value().track_id) {
            tb_lyric_.reset();
            tb_art_.reset();
            tb_art_base64_.clear();
            ++tb_art_version_;
          }
          tb_media_ = dec.value();
          tb_media_rx_us_ = steady_now_us();
          ++tb_media_version_;
          ++touchbar_version_;
        }
        break;
      }
      case deskmate::protocol::ControlOpcode::TouchBarLyricState: {
        const auto dec =
            deskmate::protocol::decode_touch_bar_lyric_state(msg.body);
        if (dec) {
          tb_lyric_ = dec.value();
          ++touchbar_version_;
        }
        break;
      }
      case deskmate::protocol::ControlOpcode::TouchBarMediaArt: {
        const auto dec =
            deskmate::protocol::decode_touch_bar_media_art(msg.body);
        if (dec) {
          if (!tb_media_.has_value() || tb_media_->track_id == 0 ||
              tb_media_->track_id == dec.value().track_id) {
            if (dec.value().image_bytes.empty()) {
              tb_art_.reset();
              tb_art_base64_.clear();
            } else {
              tb_art_base64_ = base64_encode(dec.value().image_bytes);
              tb_art_ = dec.value();
            }
            ++tb_art_version_;
            ++touchbar_version_;
          }
        }
        break;
      }
      case deskmate::protocol::ControlOpcode::TouchBarSpectrum: {
        const auto dec =
            deskmate::protocol::decode_touch_bar_spectrum(msg.body);
        if (dec) {
          tb_spectrum_ = dec.value();
          ++tb_spectrum_version_;
          ++touchbar_version_;
        }
        break;
      }
      default:
        break;
    }
  }
}

void ClientEngine::drain_clipboard() {
  if (session_ == nullptr) {
    return;
  }
  auto texts = session_->take_clipboard_texts();
  if (texts.empty()) {
    return;
  }
  ClipboardCallback cb;
  {
    std::lock_guard lock(clipboard_cb_mutex_);
    cb = clipboard_callback_;
  }
  if (!cb) {
    return;
  }
  for (const auto& item : texts) {
    if (!item.text.empty()) {
      cb(item.text);
    }
  }
}

void ClientEngine::drain_mic_control() {
  if (session_ == nullptr) {
    return;
  }
  auto messages = session_->take_mic_control_messages();
  if (messages.empty()) {
    return;
  }
  std::lock_guard lock(mic_mutex_);
  for (const auto& msg : messages) {
    switch (msg.command) {
      case deskmate::protocol::MicControlCommand::Start:
        mic_requested_ = true;
        mic_remote_muted_ = false;
        if (!mic_hot_standby_) {
          mic_muted_ = false;
        }
        ++mic_request_gen_;
        ++mic_control_seq_;
        break;
      case deskmate::protocol::MicControlCommand::Stop:
        mic_requested_ = false;
        mic_hot_standby_ = false;
        mic_remote_muted_ = false;
        mic_muted_ = true;
        mic_capture_active_ = false;
        mic_active_session_gen_ = 0;
        mic_active_request_gen_ = 0;
        mic_uplink_queue_.clear();
        has_pending_mic_uplink_.store(false, std::memory_order_release);
        ++mic_request_gen_;
        ++mic_control_seq_;
        break;
      case deskmate::protocol::MicControlCommand::Mute:
        mic_remote_muted_ = true;
        mic_uplink_queue_.clear();
        has_pending_mic_uplink_.store(false, std::memory_order_release);
        ++mic_control_seq_;
        break;
      case deskmate::protocol::MicControlCommand::Unmute:
        mic_remote_muted_ = false;
        ++mic_control_seq_;
        break;
      case deskmate::protocol::MicControlCommand::StatusReport:
        if ((msg.flags & deskmate::protocol::kMicControlFlagDriverUnavailable) !=
            0) {
          mic_driver_unavailable_ = true;
          mic_host_ack_ = false;
          mic_hot_standby_ = false;
          mic_muted_ = true;
          mic_uplink_queue_.clear();
          has_pending_mic_uplink_.store(false, std::memory_order_release);
          ++mic_control_seq_;
        } else if ((msg.flags & deskmate::protocol::kMicControlFlagAck) != 0) {
          mic_host_ack_ = true;
          mic_driver_unavailable_ = false;
          ++mic_control_seq_;
        }
        break;
      default:
        break;
    }
  }
}

void ClientEngine::pump_session_step(
    deskmate::platform::LanClientSession* lan_session) {
  if (has_pending_input_.load(std::memory_order_acquire) ||
      has_pending_text_input_.load(std::memory_order_acquire)) {
    drain_ordered_input_and_text();
  }
  if (has_pending_pen_input_.exchange(false, std::memory_order_acq_rel)) {
    flush_pen_input();
  }
  const int pending_wm = pending_work_mode_.load(std::memory_order_acquire);
  if (pending_wm != 0 && session_ != nullptr &&
      session_->state() == deskmate::protocol::SessionState::Streaming) {
    const auto target_wm =
        static_cast<deskmate::protocol::WorkMode>(pending_wm);
    if (session_->request_work_mode(target_wm) ==
        deskmate::protocol::SessionCommandStatus::Ok) {
      pending_work_mode_.store(0, std::memory_order_release);
      if (target_wm == deskmate::protocol::WorkMode::ExtendedDisplay ||
          target_wm == deskmate::protocol::WorkMode::MirrorDisplay) {
        const std::int64_t mode_now_ms =
            static_cast<std::int64_t>(steady_now_us() / 1000ULL);
        const std::uint64_t rendered_now =
            decoder_ != nullptr ? decoder_->stats().rendered : 0ULL;
        render_stall_policy_.Reset(
            mode_now_ms,
            frames_received_.load(std::memory_order_relaxed),
            rendered_now,
            /*reset_consecutive=*/true);
      }
    }
  }
  if (pending_stream_quality_.load(std::memory_order_acquire) &&
      session_ != nullptr &&
      session_->state() == deskmate::protocol::SessionState::Streaming) {
    const bool host_supports_quality =
        (session_->host_capabilities().input_capabilities &
         deskmate::protocol::kInputCapStreamQuality) != 0;
    if (!host_supports_quality) {
      pending_stream_quality_.store(false, std::memory_order_release);
    } else {
      deskmate::protocol::StreamQualityMessage quality;
      quality.preset =
          desired_quality_preset_.load(std::memory_order_acquire) == 1
              ? deskmate::protocol::StreamQualityPreset::TextSharp
              : deskmate::protocol::StreamQualityPreset::Standard;
      quality.chroma_hint = deskmate::protocol::StreamChromaHint::Auto420;
      quality.max_bitrate_mbps = static_cast<std::uint16_t>(
          desired_max_bitrate_mbps_.load(std::memory_order_acquire));
      if (session_->request_stream_quality(quality) ==
          deskmate::protocol::SessionCommandStatus::Ok) {
        pending_stream_quality_.store(false, std::memory_order_release);
      }
    }
  }
  if (pending_color_profile_.load(std::memory_order_acquire) &&
      session_ != nullptr &&
      session_->state() == deskmate::protocol::SessionState::Streaming) {
    const auto host_cap_flags =
        session_->host_capabilities().input_capabilities;
    const bool host_supports_color =
        (host_cap_flags & deskmate::protocol::kInputCapColorProfile) != 0;
    const bool host_supports_hdr10 =
        (host_cap_flags & deskmate::protocol::kInputCapHdr10) != 0;
    if (!host_supports_color) {
      pending_color_profile_.store(false, std::memory_order_release);
      active_color_profile_.store(0, std::memory_order_release);
      active_dynamic_range_.store(0, std::memory_order_release);
    } else {
      int effective_dr = desired_dynamic_range_.load(std::memory_order_acquire);
      if (!host_supports_hdr10 || !can_use_hardware_main10()) {
        effective_dr = 0;
      } else if (effective_dr == 2 &&
                 !client_supports_hdr10_display_.load(
                     std::memory_order_acquire)) {
        effective_dr = 1;
      }
      deskmate::protocol::ColorProfileMessage msg;
      msg.flags = 0;
      msg.color_mode = static_cast<deskmate::protocol::ColorProfileMode>(
          desired_color_profile_.load(std::memory_order_acquire));
      msg.dynamic_range_mode =
          static_cast<deskmate::protocol::DynamicRangeMode>(effective_dr);
      msg = deskmate::protocol::sanitize_outgoing_color_profile(
          msg, host_supports_hdr10);
      if (session_->send_color_profile(msg) ==
          deskmate::protocol::SessionCommandStatus::Ok) {
        pending_color_profile_.store(false, std::memory_order_release);
        if (!host_supports_hdr10) {
          active_dynamic_range_.store(0, std::memory_order_release);
        }
      }
    }
  }
  if (has_pending_touchbar_.exchange(false, std::memory_order_acq_rel)) {
    flush_touchbar();
  }
  if (has_pending_clipboard_.exchange(false, std::memory_order_acq_rel)) {
    flush_clipboard();
  }
  if (has_pending_mic_control_.exchange(false, std::memory_order_acq_rel)) {
    flush_mic_control();
  }
  if (has_pending_mic_uplink_.exchange(false, std::memory_order_acq_rel)) {
    flush_mic_uplink();
  }
  session_->pump();
  if (decoder_release_.exchange(false, std::memory_order_acq_rel)) {
    if (decoder_ != nullptr) {
      close_and_reset_decoder();
      decoder_open_profile_.reset();
      surface_attached_.store(false, std::memory_order_release);
      std::lock_guard lock(mutex_);
      decoder_stream_id_ = 0;
    }
  }
  if (decoder_dirty_.exchange(false, std::memory_order_acq_rel)) {
    (void)ensure_decoder();
  }
  drain_audio(lan_session);
  observe_auto_recovery();
  drain_video();
  observe_auto_recovery();
  update_session_readiness();
  drain_touchbar();
  drain_clipboard();
  drain_mic_control();
}

void ClientEngine::worker_main() {
#ifdef __APPLE__
  (void)pthread_setname_np("dm-usb-worker");
#else
  (void)pthread_setname_np(pthread_self(), "dm-usb-worker");
#endif
  (void)setpriority(PRIO_PROCESS, 0, -8);
  audio_is_lan_.store(false, std::memory_order_release);
  if (audio_player_ != nullptr) {
    audio_player_->set_transport_mode(false);
  }

  {
    std::lock_guard lock(io_mutex_);
    io_ = std::make_unique<AccessoryIo>(accessory_fd_);
  }
  drain_wake_fd();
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
      active_stream_.reset();
      previous_stream_.reset();
      decoder_stream_id_ = 0;
      work_mode_ = 1;
      work_mode_rejection_count_ = 0;
      work_mode_ack_revision_ = 0;
      host_capabilities_ = deskmate::protocol::HostCapabilities{};
      tablet_target_info_ = deskmate::protocol::TabletTargetInfoMessage{};
      clipboard_sync_negotiated_ = false;
      clipboard_outbound_queue_.clear();
      has_pending_clipboard_.store(false, std::memory_order_release);
      touchbar_granted_mask_ = 0;
      tb_system_.reset();
      tb_media_.reset();
      tb_media_rx_us_ = 0;
      tb_lyric_.reset();
      tb_art_.reset();
      tb_art_base64_.clear();
      tb_spectrum_.reset();
      ++tb_media_version_;
      ++tb_art_version_;
      ++tb_spectrum_version_;
      ++touchbar_version_;
    }
    {
      std::scoped_lock lock(mutex_, input_mutex_);
      input_queue_.clear();
      input_seq_queue_.clear();
      text_input_outbound_queue_.clear();
      text_input_seq_queue_.clear();
      next_outbound_input_seq_ = 0;
      pen_input_queue_.clear();
    }
    has_pending_input_.store(false, std::memory_order_release);
    has_pending_text_input_.store(false, std::memory_order_release);
    has_pending_pen_input_.store(false, std::memory_order_release);
    const int desired_wm = desired_work_mode_.load(std::memory_order_acquire);
    if (desired_wm ==
            static_cast<int>(deskmate::protocol::WorkMode::KeyboardTrackpad) ||
        desired_wm ==
            static_cast<int>(deskmate::protocol::WorkMode::MirrorDisplay) ||
        desired_wm ==
            static_cast<int>(deskmate::protocol::WorkMode::DrawingTablet)) {
      pending_work_mode_.store(desired_wm, std::memory_order_release);
    } else {
      pending_work_mode_.store(0, std::memory_order_release);
    }
    if (desired_quality_preset_.load(std::memory_order_acquire) != 0 ||
        desired_max_bitrate_mbps_.load(std::memory_order_acquire) != 0) {
      pending_stream_quality_.store(true, std::memory_order_release);
    }
    last_color_profile_rev_ = 0;
    active_color_profile_.store(0, std::memory_order_release);
    active_dynamic_range_.store(0, std::memory_order_release);
    hdr_fallback_8bit_.store(false, std::memory_order_release);
    runtime_main10_fallback_.store(false, std::memory_order_release);
    decoder_open_dynamic_range_ = 0;
    {
      std::lock_guard lock(mutex_);
      active_pixel_format_.clear();
    }
    pending_color_profile_.store(
        desired_color_profile_.load(std::memory_order_acquire) != 0 ||
            desired_dynamic_range_.load(std::memory_order_acquire) != 0,
        std::memory_order_release);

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
    config.supports_clipboard_sync = true;
    config.supports_readiness_feedback = true;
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
    if (can_use_hardware_main10()) {
      const int dr_mode = desired_dynamic_range_.load(std::memory_order_acquire);
      if (dr_mode == 1 || dr_mode == 2) {
        config.capabilities.pixel_formats = {
            deskmate::protocol::PixelFormat::P010,
            deskmate::protocol::PixelFormat::Nv12};
      } else {
        config.capabilities.pixel_formats = {
            deskmate::protocol::PixelFormat::Nv12,
            deskmate::protocol::PixelFormat::P010};
      }
    } else {
      config.capabilities.pixel_formats = {
          deskmate::protocol::PixelFormat::Nv12};
    }

    {
      std::lock_guard mic_lock(mic_mutex_);
      ++mic_session_gen_;
      ++mic_request_gen_;
      mic_requested_ = false;
      mic_remote_muted_ = false;
      mic_capture_active_ = false;
      mic_active_session_gen_ = 0;
      mic_active_request_gen_ = 0;
      mic_uplink_queue_.clear();
      mic_control_outbound_queue_.clear();
      has_pending_mic_uplink_.store(false, std::memory_order_release);
      has_pending_mic_control_.store(false, std::memory_order_release);
    }
    session_ = std::make_unique<deskmate::protocol::DeviceSession>(
        *io_, clock, std::move(config), boundary_.get());
    session_->start();
    // Ensure the first loop iteration flushes CLIENT_HELLO immediately even on
    // drivers whose poll() sleeps until inbound data arrives.
    io_->wake();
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
    bool user_initiated_reconnect = false;
    bool was_streaming_on_link = false;
    bool enter_disconnected_hold = false;
    std::chrono::steady_clock::time_point last_clock_sync{};
    link_rtt_us_.store(-1, std::memory_order_relaxed);
    clock_offset_us_.store(0, std::memory_order_relaxed);
    render_stall_policy_.Reset(
        static_cast<std::int64_t>(steady_now_us() / 1000ULL),
        frames_received_.load(std::memory_order_relaxed),
        0ULL,
        /*reset_consecutive=*/true);

    while (!stop_requested_.load(std::memory_order_acquire)) {
      // Single-threaded sequential model aligned with HarmonyOS DeviceEngine:
      // /dev/usb_accessory has no .poll handler and always reports POLLIN, so
      // an async reader thread calling ::read() before CLIENT_HELLO is sent
      // interlocks ::write() in Huawei ZhuoYiTong / HarmonyOS f_accessory.
      // Poll accessory_fd_ for POLLIN + hangup/error and wake_fd_ for instant
      // input/control wakeups, grant at most 1 read permit per poll, and run
      // one pump_session_step() (which flushes outbound before reading once).
      const auto cur_poll_wm = session_->work_mode();
      const bool low_latency_input_mode =
          cur_poll_wm == deskmate::protocol::WorkMode::KeyboardTrackpad ||
          cur_poll_wm == deskmate::protocol::WorkMode::DrawingTablet;
      const int persistent_wake_fd = wake_fd_.load(std::memory_order_acquire);
      pollfd fds[3] = {
          {accessory_fd_, POLLIN, 0},
          {io_->wake_fd(), POLLIN, 0},
          {persistent_wake_fd, POLLIN, 0},
      };
      const nfds_t nfds = persistent_wake_fd >= 0 ? 3 : 2;
      const int ready = ::poll(fds, nfds, low_latency_input_mode ? 8 : 16);
      if (stop_requested_.load(std::memory_order_acquire)) {
        break;
      }
      if (ready < 0 && errno != EINTR) {
        if (!stop_requested_.load(std::memory_order_acquire)) {
          note_disconnect("io_poll_error");
        }
        is_io_failure = true;
        break;
      }
      if ((fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0 ||
          io_->hung_up()) {
        io_->note_poll(fds[0].revents);
        if (!stop_requested_.load(std::memory_order_acquire)) {
          note_disconnect("usb_hung_up");
        }
        is_io_failure = true;
        break;
      }
      io_->note_poll(fds[0].revents);
      if ((fds[1].revents & POLLIN) != 0) {
        std::uint64_t value = 0;
        while (::read(fds[1].fd, &value, sizeof(value)) > 0) {
        }
      }
      if (nfds == 3 && (fds[2].revents & POLLIN) != 0) {
        drain_wake_fd();
      }

      if (reconnect_requested_.exchange(false, std::memory_order_acq_rel)) {
        note_reconnect_attempt("usb_user");
        if (session_ != nullptr) {
          session_->request_reconnect();
        }
        LOGI("sent soft reconnect notice to host; rebuilding session");
        is_io_failure = false;
        user_initiated_reconnect = true;
        rebuild = true;
        break;
      }

      const auto io_before = io_->stats();
      // Single pass per poll(): EndpointCore::pump() calls flush_outbound()
      // first, then at most one permit-gated io_->read(). Never loop multiple
      // passes here without a fresh poll() permit.
      pump_session_step();

      const auto io_stats = io_->stats();
      rx_bytes_.store(io_stats.bytes_read, std::memory_order_relaxed);
      tx_bytes_.store(io_stats.bytes_written, std::memory_order_relaxed);

      const auto current_state = session_->state();
      if (current_state == deskmate::protocol::SessionState::Streaming) {
        if (!was_streaming_on_link) {
          note_reconnect_completed("usb_streaming");
        }
        was_streaming_on_link = true;
        rebuilds = 0;
        const auto sync_now = std::chrono::steady_clock::now();
        const auto cur_sync_wm = session_->work_mode();
        const auto sync_interval =
            (cur_sync_wm == deskmate::protocol::WorkMode::KeyboardTrackpad ||
             cur_sync_wm == deskmate::protocol::WorkMode::DrawingTablet)
                ? std::chrono::milliseconds(250)
                : std::chrono::milliseconds(1000);
        if (last_clock_sync.time_since_epoch().count() == 0 ||
            sync_now - last_clock_sync >= sync_interval) {
          (void)session_->request_clock_sync();
          last_clock_sync = sync_now;
        }
      }
      if (const auto& clock_est = session_->clock_estimate();
          clock_est.has_value()) {
        link_rtt_us_.store(
            static_cast<std::int64_t>(clock_est->rtt_ns / 1000ULL),
            std::memory_order_relaxed);
        clock_offset_us_.store(clock_est->offset_ns / 1000LL,
                               std::memory_order_relaxed);
      }
      const auto host_caps = session_->host_capabilities();
      const auto target_info = session_->tablet_target_info();
      const int cur_wm = static_cast<int>(session_->work_mode());
      const std::uint64_t wm_rej = session_->work_mode_rejection_count();
      const std::uint64_t wm_ack_rev = session_->work_mode_ack_revision();
      const bool clip_negotiated = session_->clipboard_sync_negotiated();
      const std::uint64_t color_rev = session_->color_profile_revision();
      if (color_rev != last_color_profile_rev_) {
        last_color_profile_rev_ = color_rev;
        const auto ack = session_->color_profile();
        const int ack_mode = static_cast<int>(ack.color_mode);
        const int ack_dr = static_cast<int>(ack.dynamic_range_mode);
        const bool fallback_8bit =
            ((ack.flags & deskmate::protocol::kColorProfileFlagFallback8Bit) != 0) ||
            runtime_main10_fallback_.load(std::memory_order_acquire);
        active_color_profile_.store(ack_mode, std::memory_order_release);
        active_dynamic_range_.store(ack_dr, std::memory_order_release);
        hdr_fallback_8bit_.store(fallback_8bit, std::memory_order_release);
        const bool open_is_10bit =
            decoder_open_profile_.has_value() &&
            decoder_open_profile_->pixel_format ==
                deskmate::protocol::PixelFormat::P010;
        const int effective_ack_dr = open_is_10bit ? ack_dr : 0;
        if (decoder_ != nullptr &&
            (decoder_open_color_mode_ != ack_mode ||
             decoder_open_dynamic_range_ != effective_ack_dr)) {
          decoder_dirty_.store(true, std::memory_order_release);
        }
      }
      if (decoder_ != nullptr && decoder_open_profile_.has_value() &&
          decoder_open_profile_->pixel_format ==
              deskmate::protocol::PixelFormat::P010 &&
          !runtime_main10_fallback_.load(std::memory_order_acquire)) {
        const auto st = decoder_->stats();
        if (st.errors >= 3 && st.rendered == 0) {
          trigger_runtime_main10_fallback("p010_decode_errors");
        }
      }
      {
        const std::int64_t watchdog_now_ms =
            static_cast<std::int64_t>(steady_now_us() / 1000ULL);
        const std::uint64_t rx_now =
            frames_received_.load(std::memory_order_relaxed);
        const std::uint64_t rendered_now =
            decoder_ != nullptr ? decoder_->stats().rendered : 0ULL;
        const auto poll_wm = session_->work_mode();
        if (current_state == deskmate::protocol::SessionState::Streaming &&
            poll_wm != deskmate::protocol::WorkMode::KeyboardTrackpad &&
            poll_wm != deskmate::protocol::WorkMode::DrawingTablet &&
            decoder_ != nullptr &&
            surface_attached_.load(std::memory_order_acquire)) {
          const RenderStallDecision stall_decision =
              render_stall_policy_.Evaluate(watchdog_now_ms, rx_now,
                                            rendered_now);
          if (stall_decision == RenderStallDecision::RecoverDecoder) {
            recover_decoder("render_stall");
            const std::uint64_t rendered_after =
                decoder_ != nullptr ? decoder_->stats().rendered : 0ULL;
            render_stall_policy_.NoteRecoveryTriggered(watchdog_now_ms, rx_now,
                                                       rendered_after);
          } else if (stall_decision == RenderStallDecision::LimitReached) {
            LOGE("render_stall local recovery limit reached (%d); deferring to upper reconnect policy",
                 kMaxConsecutiveRenderStallRecoveries);
          }
        } else {
          render_stall_policy_.Reset(watchdog_now_ms, rx_now, rendered_now,
                                     /*reset_consecutive=*/false);
        }
      }
      {
        std::lock_guard lock(mutex_);
        if (work_mode_ != cur_wm) {
          reset_readiness_state_locked();
        }
        work_mode_ = cur_wm;
        work_mode_rejection_count_ = wm_rej;
        work_mode_ack_revision_ = wm_ack_rev;
        host_capabilities_ = host_caps;
        clipboard_sync_negotiated_ = clip_negotiated;
        if (target_info.has_value()) {
          tablet_target_info_ = *target_info;
        }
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
        if (!stop_requested_.load(std::memory_order_acquire)) {
          note_disconnect(
              failure.has_value()
                  ? std::string(deskmate::protocol::session_failure_name(
                        *failure))
                  : std::string("session_terminal"));
        }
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

      // When /dev/usb_accessory returns false POLLIN and obeys O_NONBLOCK
      // (EAGAIN with zero bytes read and zero bytes written), yield briefly on
      // wake_fd_ to prevent 100% CPU spinning while still waking immediately
      // on touch/input/control events.
      if ((fds[0].revents & POLLIN) != 0 &&
          io_stats.bytes_read == io_before.bytes_read &&
          io_stats.bytes_written == io_before.bytes_written &&
          io_stats.read_would_block > io_before.read_would_block &&
          !io_->has_queued_read() &&
          !has_pending_input_.load(std::memory_order_acquire) &&
          !has_pending_text_input_.load(std::memory_order_acquire) &&
          !has_pending_pen_input_.load(std::memory_order_acquire) &&
          !has_pending_touchbar_.load(std::memory_order_acquire) &&
          !has_pending_clipboard_.load(std::memory_order_acquire) &&
          !has_pending_mic_control_.load(std::memory_order_acquire) &&
          !has_pending_mic_uplink_.load(std::memory_order_acquire) &&
          !reconnect_requested_.load(std::memory_order_acquire) &&
          !stop_requested_.load(std::memory_order_acquire)) {
        pollfd wake_pfd{io_->wake_fd(), POLLIN, 0};
        (void)::poll(&wake_pfd, 1, 2);
      }
    }

    const bool hung_up = io_->hung_up();
    const bool stop_now = stop_requested_.load(std::memory_order_acquire);
    const SessionRebuildDecision rebuild_decision = EvaluateSessionRebuild(
        rebuild, enter_disconnected_hold, is_io_failure,
        user_initiated_reconnect, hung_up, stop_now, rebuilds,
        kMaxSessionRebuilds);
    if (rebuild_decision.hit_limit) {
      std::lock_guard lock(mutex_);
      last_error_ = "session rebuild limit reached";
    }
    enter_disconnected_hold = rebuild_decision.enter_disconnected_hold;
    rebuild = rebuild_decision.rebuild;
    const char* teardown_state =
        (rebuild && !hung_up && !stop_now) ? "reconnecting" : "disconnected";
    // Atomically flip session state, clear host capabilities, and drain all
    // outbound input/text queues BEFORE releasing media resources or session_.
    clear_queues_and_state_for_teardown(teardown_state,
                                        /*clear_codecs=*/!rebuild);
    if (decoder_ != nullptr) {
      close_and_reset_decoder();
      decoder_open_profile_.reset();
    }
    if (audio_player_ != nullptr) {
      audio_player_->close();
      audio_player_->reset_buffer();
    }
    last_audio_frame_at_ = {};
    {
      std::lock_guard lock(mic_mutex_);
      mic_control_outbound_queue_.clear();
      mic_uplink_queue_.clear();
      has_pending_mic_control_.store(false, std::memory_order_release);
      has_pending_mic_uplink_.store(false, std::memory_order_release);
      mic_capture_active_ = false;
      mic_active_session_gen_ = 0;
      mic_active_request_gen_ = 0;
      if (mic_requested_ || mic_remote_muted_ || mic_hot_standby_ ||
          mic_driver_unavailable_ || mic_host_ack_) {
        mic_requested_ = false;
        mic_remote_muted_ = false;
        mic_hot_standby_ = false;
        mic_muted_ = true;
        mic_driver_unavailable_ = false;
        mic_host_ack_ = false;
        ++mic_control_seq_;
      }
      ++mic_request_gen_;
    }
    surface_attached_.store(false, std::memory_order_release);
    session_.reset();
    if (enter_disconnected_hold && !hung_up && !stop_now) {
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
          note_reconnect_attempt("usb_hold");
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
    if (!user_initiated_reconnect) {
      note_reconnect_attempt(is_io_failure ? "usb_io_failure"
                                           : "usb_peer_reconnect");
    }
    rebuilds = rebuild_decision.next_rebuilds;
    if (rebuild_decision.sleep_ms > 0) {
      std::this_thread::sleep_for(
          std::chrono::milliseconds(rebuild_decision.sleep_ms));
    }
  }

  clear_queues_and_state_for_teardown("stopped", /*clear_codecs=*/true);
  if (decoder_ != nullptr) {
    close_and_reset_decoder();
    decoder_open_profile_.reset();
  }
  if (audio_player_ != nullptr) {
    audio_player_->close();
    audio_player_->reset_buffer();
  }
  last_audio_frame_at_ = {};
  surface_attached_.store(false, std::memory_order_release);
  session_.reset();
  running_.store(false, std::memory_order_release);
}

bool ClientEngine::push_lan_udp_frame(
    deskmate::lan::LanReassembledFrame&& frame) {
  std::shared_ptr<VideoDecoder> dec;
  std::uint32_t expected_stream_id = 0;
  {
    std::lock_guard lock(mutex_);
    dec = decoder_;
    expected_stream_id = decoder_stream_id_;
  }
  const bool paused = lan_session_paused_.load(std::memory_order_acquire);
  frames_received_.fetch_add(1, std::memory_order_relaxed);
  if (paused || dec == nullptr ||
      (expected_stream_id != 0 &&
       frame.video_stream_id != expected_stream_id)) {
    frames_dropped_.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  note_readiness_packet_received(frame.video_stream_id);
  const bool pushed = dec->push(
      std::move(frame.payload),
      static_cast<std::int64_t>(frame.timestamp_us), frame.is_keyframe);
  if (pushed) {
    frames_.fetch_add(1, std::memory_order_relaxed);
  }
  return pushed;
}

void ClientEngine::drain_lan_video(
    deskmate::platform::LanClientSession& lan_session,
    std::vector<deskmate::lan::LanReassembledFrame>& frames) {
  (void)lan_session;
  if (frames.empty() || session_ == nullptr) {
    return;
  }
  std::shared_ptr<VideoDecoder> dec;
  std::uint32_t expected_stream_id = 0;
  {
    std::lock_guard lock(mutex_);
    dec = decoder_;
    expected_stream_id = decoder_stream_id_;
  }
  const bool paused =
      session_->state() == deskmate::protocol::SessionState::Paused;
  lan_session_paused_.store(paused, std::memory_order_release);
  std::uint64_t received = 0;
  std::uint64_t pre_dropped = 0;
  std::uint64_t pushed = 0;
  for (auto& frame : frames) {
    ++received;
    if (paused || dec == nullptr ||
        (expected_stream_id != 0 &&
         frame.video_stream_id != expected_stream_id)) {
      ++pre_dropped;
      continue;
    }
    note_readiness_packet_received(frame.video_stream_id);
    const bool keyframe = frame.is_keyframe;
    if (dec->push(std::move(frame.payload),
                  static_cast<std::int64_t>(frame.timestamp_us), keyframe)) {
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

void ClientEngine::lan_worker_main(deskmate::platform::LanConnectRequest req,
                                   std::string trust_store_path) {
#ifdef __APPLE__
  (void)pthread_setname_np("dm-lan-worker");
#else
  (void)pthread_setname_np(pthread_self(), "dm-lan-worker");
#endif
  (void)setpriority(PRIO_PROCESS, 0, -8);
  audio_is_lan_.store(true, std::memory_order_release);
  if (audio_player_ != nullptr) {
    audio_player_->set_transport_mode(true);
  }

  lan_auto_reconnect_attempts_ = 0;
  while (!lan_stop_requested_.load(std::memory_order_acquire) &&
         !stop_requested_.load(std::memory_order_acquire) &&
         run_lan_connection(req, trust_store_path)) {
    if (lan_auto_reconnect_attempts_ > 0 &&
        !lan_stop_requested_.load(std::memory_order_acquire) &&
        !stop_requested_.load(std::memory_order_acquire)) {
      // Brief backoff before auto-reconnecting so the host finishes tearing
      // down the previous socket cleanly.
      for (int step = 0;
           step < 12 &&
               !lan_stop_requested_.load(std::memory_order_acquire) &&
               !stop_requested_.load(std::memory_order_acquire);
           ++step) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
    }
    if (lan_stop_requested_.load(std::memory_order_acquire) ||
        stop_requested_.load(std::memory_order_acquire)) {
      break;
    }
    reset_lan_state(req);
    const int mode = desired_work_mode_.load(std::memory_order_acquire);
    pending_work_mode_.store(mode == 1 ? 0 : mode, std::memory_order_release);
  }
  lan_running_.store(false, std::memory_order_release);
}

bool ClientEngine::run_lan_connection(
    deskmate::platform::LanConnectRequest& req,
    const std::string& trust_store_path) {
  drain_wake_fd();
  audio_is_lan_.store(true, std::memory_order_release);
  if (audio_player_ != nullptr) {
    audio_player_->set_transport_mode(true);
  }
  const int local_wake_fd = wake_fd_.load(std::memory_order_acquire);

  deskmate::platform::LanIdentityStore store;
  if (!store.load_or_create(trust_store_path)) {
    LOGE("LAN identity store load failed: %s", trust_store_path.c_str());
    {
      std::lock_guard lock(mutex_);
      state_ = "disconnected";
      failure_ = "identity_store_error";
      lan_error_ = "identity_store_error";
      last_error_ = "failed to load LAN identity store";
      lan_is_usb_ip_ = false;
      lan_user_initiated_ = false;
      if (active_transport_.rfind("lan_", 0) == 0) {
        active_transport_ = "none";
      }
    }
    if (!stop_requested_.load(std::memory_order_acquire) &&
        !lan_stop_requested_.load(std::memory_order_acquire)) {
      note_disconnect("identity_store_error");
    }
    return false;
  }

  deskmate::platform::LanClientSession lan_session(store);
  {
    std::lock_guard lock(lan_session_mutex_);
    active_lan_session_ = &lan_session;
  }
  auto clear_lan_ptr = [this]() {
    std::lock_guard lock(lan_session_mutex_);
    active_lan_session_ = nullptr;
  };

  const auto connect_err = lan_session.connect(req, &lan_stop_requested_);
  if (connect_err != deskmate::platform::LanClientError::None) {
    const auto st = lan_session.stats();
    const std::string err_code(
        deskmate::platform::lan_client_error_name(connect_err));
    LOGE("LAN connect failed: %s (%s)", err_code.c_str(),
         st.last_error_detail.c_str());
    {
      std::lock_guard lock(mutex_);
      state_ = "disconnected";
      failure_ = err_code;
      lan_error_ = err_code;
      last_error_ =
          st.last_error_detail.empty() ? err_code : st.last_error_detail;
      lan_is_usb_ip_ = false;
      lan_user_initiated_ = false;
      if (active_transport_.rfind("lan_", 0) == 0) {
        active_transport_ = "none";
      }
    }
    if (!stop_requested_.load(std::memory_order_acquire) &&
        !lan_stop_requested_.load(std::memory_order_acquire)) {
      note_disconnect(err_code);
    }
    clear_lan_ptr();
    return false;
  }

  deskmate::platform::LanConnectRequest trusted_reconnect_req = req;
  const bool have_trusted_reconnect_req =
      lan_session.prepare_trusted_reconnect(trusted_reconnect_req);
  {
    const auto st = lan_session.stats();
    std::lock_guard lock(mutex_);
    lan_is_usb_ip_ = lan_is_usb_ip_ || st.is_usb_ip;
    lan_ip_ = st.host_ip;
    lan_host_name_ = st.host_name;
    lan_fingerprint_ = st.host_fingerprint;
    if (lan_is_usb_ip_) {
      active_transport_ =
          st.udp_active ? "lan_usb_ip_udp_fec" : "lan_usb_ip_tcp";
    } else {
      active_transport_ = st.udp_active ? "lan_udp_fec" : "lan_tcp";
    }
    lan_error_.clear();
  }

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
  config.supports_clipboard_sync = true;
  config.supports_readiness_feedback = true;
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
  if (can_use_hardware_main10()) {
    const int dr_mode = desired_dynamic_range_.load(std::memory_order_acquire);
    if (dr_mode == 1 || dr_mode == 2) {
      config.capabilities.pixel_formats = {
          deskmate::protocol::PixelFormat::P010,
          deskmate::protocol::PixelFormat::Nv12};
    } else {
      config.capabilities.pixel_formats = {
          deskmate::protocol::PixelFormat::Nv12,
          deskmate::protocol::PixelFormat::P010};
    }
  } else {
    config.capabilities.pixel_formats = {
        deskmate::protocol::PixelFormat::Nv12};
  }

  {
    std::lock_guard mic_lock(mic_mutex_);
    ++mic_session_gen_;
    ++mic_request_gen_;
    mic_requested_ = false;
    mic_remote_muted_ = false;
    mic_hot_standby_ = false;
    mic_muted_ = true;
    mic_driver_unavailable_ = false;
    mic_host_ack_ = false;
    mic_capture_active_ = false;
    mic_active_session_gen_ = 0;
    mic_active_request_gen_ = 0;
    mic_uplink_queue_.clear();
    mic_control_outbound_queue_.clear();
    has_pending_mic_uplink_.store(false, std::memory_order_release);
    has_pending_mic_control_.store(false, std::memory_order_release);
  }

  deskmate::protocol::SteadyClock clock;
  last_color_profile_rev_ = 0;
  pending_stream_quality_.store(true, std::memory_order_release);
  pending_color_profile_.store(true, std::memory_order_release);
  session_ = std::make_unique<deskmate::protocol::DeviceSession>(
      *lan_session.byte_io(), clock, std::move(config), boundary_.get());
  session_->start();
  lan_session_paused_.store(false, std::memory_order_release);
  lan_session.set_udp_audio_callback(
      [local_wake_fd](const deskmate::protocol::ReceivedAudioFrame&) {
        if (local_wake_fd >= 0) {
          const std::uint64_t one = 1;
          const ssize_t written = ::write(local_wake_fd, &one, sizeof(one));
          (void)written;
        }
      });
  lan_session.start_udp_rx_thread(
      [this](deskmate::lan::LanReassembledFrame frame) {
        (void)push_lan_udp_frame(std::move(frame));
      },
      [this]() { wake_worker(); });

  deskmate::protocol::SessionState last_state = session_->state();
  {
    std::lock_guard lock(mutex_);
    state_ = std::string(deskmate::protocol::session_state_name(last_state));
    failure_.clear();
  }
  (void)ensure_decoder();

  std::chrono::steady_clock::time_point last_clock_sync{};
  bool reconnect = false;
  bool was_streaming_on_link = false;
  render_stall_policy_.Reset(
      static_cast<std::int64_t>(steady_now_us() / 1000ULL),
      frames_received_.load(std::memory_order_relaxed),
      0ULL,
      /*reset_consecutive=*/true);

  while (!lan_stop_requested_.load(std::memory_order_acquire) &&
         !stop_requested_.load(std::memory_order_acquire)) {
    if (reconnect_requested_.exchange(false, std::memory_order_acq_rel) &&
        (lan_session.prepare_trusted_reconnect(req) ||
         have_trusted_reconnect_req)) {
      if (req.host_ip.empty() && have_trusted_reconnect_req) {
        req = trusted_reconnect_req;
      }
      lan_auto_reconnect_attempts_ = 0;
      note_reconnect_attempt("lan_user");
      reconnect = true;
      break;
    }
    pollfd pfds[3]{};
    nfds_t nfds = 0;
    int wake_idx = -1;
    if (local_wake_fd >= 0) {
      wake_idx = static_cast<int>(nfds);
      pfds[nfds++] = pollfd{local_wake_fd, POLLIN, 0};
    }
    const int tcp_fd = static_cast<int>(lan_session.tcp_native_handle());
    if (tcp_fd >= 0) {
      pfds[nfds++] = pollfd{tcp_fd, POLLIN, 0};
    }
    // When the dedicated UDP RX thread is running, do not poll udp_fd on the
    // control thread to avoid thundering-herd wakeups.
    if (!lan_session.udp_rx_thread_running()) {
      const int udp_fd = static_cast<int>(lan_session.udp_native_handle());
      if (udp_fd >= 0) {
        pfds[nfds++] = pollfd{udp_fd, POLLIN, 0};
      }
    }
    const int poll_timeout_ms =
        (session_->state() == deskmate::protocol::SessionState::Streaming)
            ? 10
            : 20;
    if (nfds > 0) {
      const int ready = ::poll(pfds, nfds, poll_timeout_ms);
      if (ready > 0) {
        if (wake_idx >= 0 && (pfds[wake_idx].revents & POLLIN) != 0) {
          std::uint64_t val = 0;
          while (::read(local_wake_fd, &val, sizeof(val)) > 0) {
          }
        }
        bool socket_nval = false;
        for (nfds_t i = 0; i < nfds; ++i) {
          if (static_cast<int>(i) != wake_idx &&
              (pfds[i].revents & POLLNVAL) != 0) {
            socket_nval = true;
          }
        }
        if (socket_nval) {
          std::this_thread::yield();
        }
      }
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    pump_session_step(&lan_session);

    const std::uint64_t now_us = steady_now_us();
    std::uint32_t active_sid = 0;
    std::uint64_t frame_interval_us = 16'667ULL;
    {
      std::lock_guard lock(mutex_);
      if (active_stream_.has_value()) {
        active_sid = active_stream_->video_stream_id;
        const double hz = deskmate::protocol::decode_refresh_hz(
            active_stream_->profile.resolution.refresh_hz);
        if (hz > 1.0) {
          frame_interval_us =
              static_cast<std::uint64_t>(1'000'000.0 / hz);
        }
      }
    }
    if (session_->state() == deskmate::protocol::SessionState::Streaming &&
        active_sid != 0) {
      (void)lan_session.ensure_video_config(*session_, active_sid, 0, now_us);
    }

    const std::int64_t rtt_i64 = link_rtt_us_.load(std::memory_order_relaxed);
    const std::uint32_t rtt_u32 =
        rtt_i64 > 0 ? static_cast<std::uint32_t>(rtt_i64) : 0U;
    auto media = lan_session.pump_media(*session_, now_us, frame_interval_us,
                                        rtt_u32);
    if (!media.udp_frames.empty()) {
      drain_lan_video(lan_session, media.udp_frames);
    }
    (void)lan_session.flush_tx();
    observe_auto_recovery(
        media.should_request_idr
            ? deskmate::platform::RecoveryRequestSource::Congestion
            : deskmate::platform::RecoveryRequestSource::Unknown);

    rx_bytes_.store(lan_session.tcp_rx_bytes(), std::memory_order_relaxed);
    tx_bytes_.store(lan_session.tcp_tx_bytes(), std::memory_order_relaxed);

    const auto current_state = session_->state();
    lan_session_paused_.store(
        current_state == deskmate::protocol::SessionState::Paused,
        std::memory_order_release);
    if (current_state == deskmate::protocol::SessionState::Streaming) {
      if (!was_streaming_on_link) {
        lan_auto_reconnect_attempts_ = 0;
        note_reconnect_completed("lan_streaming");
      }
      was_streaming_on_link = true;
      const auto sync_now = std::chrono::steady_clock::now();
      if (last_clock_sync.time_since_epoch().count() == 0 ||
          sync_now - last_clock_sync >= std::chrono::milliseconds(500)) {
        (void)session_->request_clock_sync();
        last_clock_sync = sync_now;
      }
    }
    if (const auto& clock_est = session_->clock_estimate();
        clock_est.has_value()) {
      link_rtt_us_.store(
          static_cast<std::int64_t>(clock_est->rtt_ns / 1000ULL),
          std::memory_order_relaxed);
      clock_offset_us_.store(clock_est->offset_ns / 1000LL,
                             std::memory_order_relaxed);
    }

    const auto host_caps = session_->host_capabilities();
    const auto target_info = session_->tablet_target_info();
    const int cur_wm = static_cast<int>(session_->work_mode());
    const std::uint64_t wm_rej = session_->work_mode_rejection_count();
    const std::uint64_t wm_ack_rev = session_->work_mode_ack_revision();
    const bool clip_negotiated = session_->clipboard_sync_negotiated();
    const std::uint64_t color_rev = session_->color_profile_revision();
    if (color_rev != last_color_profile_rev_) {
      last_color_profile_rev_ = color_rev;
      const auto ack = session_->color_profile();
      const int ack_mode = static_cast<int>(ack.color_mode);
      const int ack_dr = static_cast<int>(ack.dynamic_range_mode);
      const bool fallback_8bit =
          ((ack.flags & deskmate::protocol::kColorProfileFlagFallback8Bit) != 0) ||
          runtime_main10_fallback_.load(std::memory_order_acquire);
      active_color_profile_.store(ack_mode, std::memory_order_release);
      active_dynamic_range_.store(ack_dr, std::memory_order_release);
      hdr_fallback_8bit_.store(fallback_8bit, std::memory_order_release);
      const bool open_is_10bit =
          decoder_open_profile_.has_value() &&
          decoder_open_profile_->pixel_format ==
              deskmate::protocol::PixelFormat::P010;
      const int effective_ack_dr = open_is_10bit ? ack_dr : 0;
      if (decoder_ != nullptr &&
          (decoder_open_color_mode_ != ack_mode ||
           decoder_open_dynamic_range_ != effective_ack_dr)) {
        decoder_dirty_.store(true, std::memory_order_release);
      }
    }
    if (decoder_ != nullptr && decoder_open_profile_.has_value() &&
        decoder_open_profile_->pixel_format ==
            deskmate::protocol::PixelFormat::P010 &&
        !runtime_main10_fallback_.load(std::memory_order_acquire)) {
      const auto st = decoder_->stats();
      if (st.errors >= 3 && st.rendered == 0) {
        trigger_runtime_main10_fallback("p010_decode_errors");
      }
    }

    const auto lan_st = lan_session.stats();
    const bool terminal = session_->is_terminal();
    if (!terminal) {
      const std::int64_t watchdog_now_ms =
          static_cast<std::int64_t>(steady_now_us() / 1000ULL);
      const std::uint64_t rx_now =
          frames_received_.load(std::memory_order_relaxed);
      const std::uint64_t rendered_now =
          decoder_ != nullptr ? decoder_->stats().rendered : 0ULL;
      const auto poll_wm = session_->work_mode();
      if (current_state == deskmate::protocol::SessionState::Streaming &&
          poll_wm != deskmate::protocol::WorkMode::KeyboardTrackpad &&
          poll_wm != deskmate::protocol::WorkMode::DrawingTablet &&
          decoder_ != nullptr &&
          surface_attached_.load(std::memory_order_acquire)) {
        const RenderStallDecision stall_decision =
            render_stall_policy_.Evaluate(watchdog_now_ms, rx_now,
                                          rendered_now);
        if (stall_decision == RenderStallDecision::RecoverDecoder) {
          recover_decoder("render_stall");
          const std::uint64_t rendered_after =
              decoder_ != nullptr ? decoder_->stats().rendered : 0ULL;
          render_stall_policy_.NoteRecoveryTriggered(watchdog_now_ms, rx_now,
                                                     rendered_after);
        } else if (stall_decision == RenderStallDecision::LimitReached) {
          LOGE("LAN render_stall local recovery limit reached (%d); deferring to upper reconnect policy",
               kMaxConsecutiveRenderStallRecoveries);
        }
      } else {
        render_stall_policy_.Reset(watchdog_now_ms, rx_now, rendered_now,
                                   /*reset_consecutive=*/false);
      }
    }
    const std::string dec_error =
        decoder_ != nullptr ? decoder_->last_error() : std::string{};
    {
      std::lock_guard lock(mutex_);
      if (work_mode_ != cur_wm) {
        reset_readiness_state_locked();
      }
      work_mode_ = cur_wm;
      work_mode_rejection_count_ = wm_rej;
      work_mode_ack_revision_ = wm_ack_rev;
      host_capabilities_ = host_caps;
      clipboard_sync_negotiated_ = clip_negotiated;
      if (target_info.has_value()) {
        tablet_target_info_ = *target_info;
      }
      lan_is_usb_ip_ = lan_is_usb_ip_ || lan_st.is_usb_ip;
      if (lan_is_usb_ip_) {
        active_transport_ =
            lan_st.udp_active ? "lan_usb_ip_udp_fec" : "lan_usb_ip_tcp";
      } else {
        active_transport_ = lan_st.udp_active ? "lan_udp_fec" : "lan_tcp";
      }
      lan_ip_ = lan_st.host_ip;
      lan_host_name_ = lan_st.host_name;
      lan_fingerprint_ = lan_st.host_fingerprint;
      lan_rtt_ms_ = lan_st.rtt_us > 0
                        ? static_cast<double>(lan_st.rtt_us) / 1000.0
                        : (rtt_i64 >= 0 ? static_cast<double>(rtt_i64) / 1000.0
                                        : -1.0);
      lan_loss_pct_ = static_cast<double>(lan_st.loss_ppm) / 10000.0;
      lan_fec_recovered_ = lan_st.fec_recovered_frames;
      lan_unrecoverable_ = lan_st.unrecoverable_frames;
      lan_bitrate_kbps_ = lan_st.rx_bitrate_kbps;
      lan_udp_bytes_received_ = lan_st.udp_bytes_received;
      lan_udp_data_bytes_received_ = lan_st.udp_data_bytes_received;
      lan_udp_fec_bytes_received_ = lan_st.udp_fec_bytes_received;
      lan_tcp_total_bytes_received_ = lan_st.tcp_total_bytes_received;
      lan_tcp_total_bytes_sent_ = lan_st.tcp_total_bytes_sent;
      lan_tcp_fallback_frames_ = lan_st.tcp_fallback_frames;
      lan_tcp_video_frames_ = lan_st.tcp_video_frames;
      if (terminal || current_state != last_state || !dec_error.empty()) {
        last_state = current_state;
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
    }
    if (terminal) {
      const auto term_failure = session_->failure();
      const bool transient_lan_drop =
          was_streaming_on_link && have_trusted_reconnect_req &&
          !lan_stop_requested_.load(std::memory_order_acquire) &&
          !stop_requested_.load(std::memory_order_acquire) &&
          term_failure.has_value() &&
          (*term_failure == deskmate::protocol::SessionFailure::IoError ||
           *term_failure ==
               deskmate::protocol::SessionFailure::HeartbeatTimeout ||
           *term_failure ==
               deskmate::protocol::SessionFailure::InitialIdrTimeout ||
           *term_failure ==
               deskmate::protocol::SessionFailure::UnexpectedMessage);
      if (transient_lan_drop && lan_auto_reconnect_attempts_ < 3) {
        ++lan_auto_reconnect_attempts_;
        req = trusted_reconnect_req;
        {
          std::lock_guard lock(mutex_);
          state_ = "reconnecting";
        }
        note_reconnect_attempt("lan_auto_recover");
        LOGI("LAN transient failure=%s; scheduling trusted auto-reconnect %d/3",
             deskmate::protocol::session_failure_name(*term_failure).data(),
             lan_auto_reconnect_attempts_);
        reconnect = true;
        break;
      }
      if (!lan_stop_requested_.load(std::memory_order_acquire) &&
          !stop_requested_.load(std::memory_order_acquire)) {
        note_disconnect(
            term_failure.has_value()
                ? std::string(deskmate::protocol::session_failure_name(
                      *term_failure))
                : std::string("session_terminal"));
      }
      break;
    }
  }

  // Stop the dedicated UDP RX thread and clear audio callback first so no
  // callback runs during teardown.
  lan_session.set_udp_audio_callback(nullptr);
  lan_session.stop_udp_rx_thread();

  if (!running_.load(std::memory_order_acquire)) {
    clear_queues_and_state_for_teardown(reconnect ? "reconnecting"
                                                  : "disconnected",
                                        /*clear_codecs=*/!reconnect);
  }
  if (!reconnect) {
    std::lock_guard lock(mutex_);
    lan_is_usb_ip_ = false;
    lan_user_initiated_ = false;
  }
  if (decoder_ != nullptr) {
    close_and_reset_decoder();
    decoder_open_profile_.reset();
  }
  if (audio_player_ != nullptr) {
    audio_player_->close();
    audio_player_->reset_buffer();
  }
  last_audio_frame_at_ = {};
  {
    std::lock_guard lock(mic_mutex_);
    mic_control_outbound_queue_.clear();
    mic_uplink_queue_.clear();
    has_pending_mic_control_.store(false, std::memory_order_release);
    has_pending_mic_uplink_.store(false, std::memory_order_release);
    mic_capture_active_ = false;
    mic_active_session_gen_ = 0;
    mic_active_request_gen_ = 0;
    if (mic_requested_ || mic_remote_muted_ || mic_hot_standby_ ||
        mic_driver_unavailable_ || mic_host_ack_) {
      mic_requested_ = false;
      mic_remote_muted_ = false;
      mic_hot_standby_ = false;
      mic_muted_ = true;
      mic_driver_unavailable_ = false;
      mic_host_ack_ = false;
      ++mic_control_seq_;
    }
    ++mic_request_gen_;
  }
  surface_attached_.store(false, std::memory_order_release);
  session_.reset();
  clear_lan_ptr();
  lan_session.disconnect();
  return reconnect;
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
    copy.work_mode = work_mode_;
    copy.work_mode_rejection_count = work_mode_rejection_count_;
    copy.work_mode_ack_revision = work_mode_ack_revision_;
    copy.stream_quality_preset =
        desired_quality_preset_.load(std::memory_order_acquire);
    copy.max_bitrate_mbps =
        desired_max_bitrate_mbps_.load(std::memory_order_acquire);
    copy.color_profile_mode =
        desired_color_profile_.load(std::memory_order_acquire);
    copy.active_color_profile =
        active_color_profile_.load(std::memory_order_acquire);
    copy.client_supports_hevc_main10 =
        client_supports_hevc_main10_.load(std::memory_order_acquire);
    copy.client_supports_hdr10_display =
        client_supports_hdr10_display_.load(std::memory_order_acquire);
    copy.client_supports_hevc_444 =
        client_supports_hevc_444_.load(std::memory_order_acquire);
    copy.dynamic_range_mode =
        desired_dynamic_range_.load(std::memory_order_acquire);
    copy.active_dynamic_range =
        active_dynamic_range_.load(std::memory_order_acquire);
    copy.active_pixel_format = active_pixel_format_;
    copy.hdr_fallback_8bit =
        hdr_fallback_8bit_.load(std::memory_order_acquire);
    copy.host_supports_mirror_display =
        (host_capabilities_.input_capabilities &
         deskmate::protocol::kInputCapMirrorDisplay) != 0;
    copy.host_supports_stream_quality =
        (host_capabilities_.input_capabilities &
         deskmate::protocol::kInputCapStreamQuality) != 0;
    copy.host_supports_stylus_pen =
        (host_capabilities_.input_capabilities &
         deskmate::protocol::kInputCapStylusPen) != 0;
    copy.host_supports_canvas_native_touch =
        (host_capabilities_.input_capabilities &
         deskmate::protocol::kInputCapCanvasNativeTouch) != 0;
    copy.host_supports_color_profile =
        (host_capabilities_.input_capabilities &
         deskmate::protocol::kInputCapColorProfile) != 0;
    copy.host_supports_hdr10 =
        (host_capabilities_.input_capabilities &
         deskmate::protocol::kInputCapHdr10) != 0;
    copy.host_supports_clipboard_sync = clipboard_sync_negotiated_;
    copy.host_supports_text_input =
        (host_capabilities_.input_capabilities &
         deskmate::protocol::kInputCapTextInput) != 0;
    copy.host_supports_mic_uplink =
        (host_capabilities_.input_capabilities &
         deskmate::protocol::kInputCapMicUplink) != 0;
    copy.tablet_target_width = tablet_target_info_.target_width_px;
    copy.tablet_target_height = tablet_target_info_.target_height_px;
    copy.host_os =
        std::string(deskmate::protocol::host_os_name(host_capabilities_.host_os));
    copy.trackpad_backend = std::string(
        deskmate::protocol::trackpad_backend_name(
            host_capabilities_.trackpad_backend));
    copy.input_capabilities = host_capabilities_.input_capabilities;
    copy.audio_active = audio_active_;
    copy.audio_fill_ms = audio_diag_.ring.fill_ms;
    copy.audio_target_ms = audio_diag_.ring.target_ms;
    copy.audio_rate_ppm = audio_diag_.ring.rate_ppm;
    copy.audio_underruns = audio_diag_.ring.underrun_count;
    copy.audio_trims = audio_diag_.ring.trim_count;
    copy.audio_mode = audio_diag_.mode;
    copy.transport = active_transport_;
    copy.lan_is_usb_ip = lan_is_usb_ip_;
    copy.lan_ip = lan_ip_;
    copy.lan_host_name = lan_host_name_;
    copy.lan_fingerprint = lan_fingerprint_;
    copy.lan_rtt_ms = lan_rtt_ms_;
    copy.lan_loss_pct = lan_loss_pct_;
    copy.lan_fec_recovered = lan_fec_recovered_;
    copy.lan_unrecoverable = lan_unrecoverable_;
    copy.lan_bitrate_kbps = lan_bitrate_kbps_;
    copy.lan_error = lan_error_;
    copy.udp_bytes_received = lan_udp_bytes_received_;
    copy.udp_data_bytes_received = lan_udp_data_bytes_received_;
    copy.udp_fec_bytes_received = lan_udp_fec_bytes_received_;
    copy.tcp_bytes_received = lan_tcp_total_bytes_received_;
    copy.tcp_bytes_sent = lan_tcp_total_bytes_sent_;
    copy.tcp_fallback_frames = lan_tcp_fallback_frames_;
    copy.tcp_video_frames = lan_tcp_video_frames_;
    copy.unrecoverable = lan_unrecoverable_;
    copy.target_bitrate_kbps = static_cast<std::uint64_t>(
        std::max(0, desired_max_bitrate_mbps_.load(
                        std::memory_order_acquire))) *
        1000ULL;
    counters = decoder_counters_;
  }
  {
    std::lock_guard mic_lock(mic_mutex_);
    copy.mic_requested = mic_requested_;
    copy.mic_remote_muted = mic_remote_muted_;
    copy.mic_driver_unavailable = mic_driver_unavailable_;
    copy.mic_host_ack = mic_host_ack_;
    copy.mic_hot_standby = mic_hot_standby_;
    copy.mic_muted = mic_muted_ || mic_remote_muted_;
    copy.mic_control_seq = mic_control_seq_;
    copy.mic_session_gen = mic_session_gen_;
    copy.mic_request_gen = mic_request_gen_;
  }
  copy.surface =
      surface_attached_.load(std::memory_order_acquire) ? "attached" : "none";
  copy.surface_generation =
      surface_generation_.load(std::memory_order_acquire);
  copy.frames = frames_.load(std::memory_order_relaxed);
  copy.frames_received = frames_received_.load(std::memory_order_relaxed);
  copy.frames_dropped = frames_dropped_.load(std::memory_order_relaxed);
  if (counters != nullptr) {
    copy.decoder_rendered = counters->rendered.load(std::memory_order_relaxed);
    copy.decoder_keyframes_rendered =
        counters->keyframes_rendered.load(std::memory_order_relaxed);
    copy.decoder_submitted =
        counters->submitted.load(std::memory_order_relaxed);
    copy.decoder_dropped = counters->dropped.load(std::memory_order_relaxed);
    copy.decoder_errors = counters->errors.load(std::memory_order_relaxed);
    copy.idr_cooldown_rejects =
        counters->idr_cooldown_rejects.load(std::memory_order_relaxed);
    copy.decoder_push_max_gap_ms =
        static_cast<double>(
            counters->push_max_gap_us.load(std::memory_order_relaxed)) /
        1000.0;
    copy.decoder_out_min_gap_ms =
        static_cast<double>(
            counters->out_min_gap_us.load(std::memory_order_relaxed)) /
        1000.0;
    copy.decoder_out_avg_gap_ms =
        static_cast<double>(
            counters->out_avg_gap_us.load(std::memory_order_relaxed)) /
        1000.0;
    copy.decoder_out_max_gap_ms =
        static_cast<double>(
            counters->out_max_gap_us.load(std::memory_order_relaxed)) /
        1000.0;
    copy.decoder_frames_5s = counters->frames_5s.load(std::memory_order_relaxed);
    copy.decoder_push_jitter_2x =
        counters->push_jitter_2x.load(std::memory_order_relaxed);
    copy.decoder_push_jitter_3x =
        counters->push_jitter_3x.load(std::memory_order_relaxed);
    copy.decoder_out_jitter_2x =
        counters->out_jitter_2x.load(std::memory_order_relaxed);
    copy.decoder_out_jitter_3x =
        counters->out_jitter_3x.load(std::memory_order_relaxed);
    copy.decoder_win_push_jitter_2x =
        counters->win_push_jitter_2x.load(std::memory_order_relaxed);
    copy.decoder_win_push_jitter_3x =
        counters->win_push_jitter_3x.load(std::memory_order_relaxed);
    copy.decoder_win_out_jitter_2x =
        counters->win_out_jitter_2x.load(std::memory_order_relaxed);
    copy.decoder_win_out_jitter_3x =
        counters->win_out_jitter_3x.load(std::memory_order_relaxed);
    const std::int64_t decode_us =
        counters->decode_avg_us.load(std::memory_order_relaxed);
    copy.decode_avg_ms =
        decode_us >= 0 ? static_cast<double>(decode_us) / 1000.0 : -1.0;
  }
  copy.decoder_recoveries =
      decoder_recoveries_.load(std::memory_order_relaxed);
  const std::int64_t rtt_us = link_rtt_us_.load(std::memory_order_relaxed);
  copy.link_rtt_ms = rtt_us >= 0 ? static_cast<double>(rtt_us) / 1000.0 : -1.0;
  copy.decoder_opens = decoder_opens_.load(std::memory_order_relaxed);
  copy.input_events = input_events_.load(std::memory_order_relaxed);
  copy.input_rejected = input_rejected_.load(std::memory_order_relaxed);
  copy.rx_bytes = rx_bytes_.load(std::memory_order_relaxed);
  copy.tx_bytes = tx_bytes_.load(std::memory_order_relaxed);
  const std::uint64_t now_ns = steady_now_ns();
  {
    std::lock_guard lock(diagnostics_mutex_);
    auto& diagnostics = diagnostics_;
    if (diagnostics.needs_rebase) {
      diagnostics.receive_window.rebase(copy.frames_received, now_ns);
      diagnostics.submit_window.rebase(copy.decoder_submitted, now_ns);
      diagnostics.render_window.rebase(copy.decoder_rendered, now_ns);
      diagnostics.keyframe_window.rebase(copy.decoder_keyframes_rendered,
                                         now_ns);
      diagnostics.idr_reject_window.rebase(
          session_idr_rejects_.load(std::memory_order_relaxed) +
              copy.idr_cooldown_rejects,
          now_ns);
      diagnostics.unrecoverable_window.rebase(copy.unrecoverable, now_ns);
      diagnostics.udp_bytes_window.rebase(copy.udp_bytes_received, now_ns);
      diagnostics.udp_data_bytes_window.rebase(copy.udp_data_bytes_received,
                                               now_ns);
      diagnostics.udp_fec_bytes_window.rebase(copy.udp_fec_bytes_received,
                                              now_ns);
      diagnostics.tcp_rx_window.rebase(copy.tcp_bytes_received, now_ns);
      diagnostics.tcp_tx_window.rebase(copy.tcp_bytes_sent, now_ns);
      diagnostics.tcp_fallback_window.rebase(copy.tcp_fallback_frames, now_ns);
      diagnostics.tcp_video_window.rebase(copy.tcp_video_frames, now_ns);
      diagnostics.measured_rx_window.rebase(
          copy.rx_bytes + copy.udp_bytes_received, now_ns);
      diagnostics.needs_rebase = false;
    }
    const auto receive = diagnostics.receive_window.observe(
        copy.frames_received, now_ns);
    const auto submit =
        diagnostics.submit_window.observe(copy.decoder_submitted, now_ns);
    const auto render =
        diagnostics.render_window.observe(copy.decoder_rendered, now_ns);
    const auto keyframe = diagnostics.keyframe_window.observe(
        copy.decoder_keyframes_rendered, now_ns);
    const std::uint64_t idr_reject_total =
        session_idr_rejects_.load(std::memory_order_relaxed) +
        copy.idr_cooldown_rejects;
    const auto idr_reject =
        diagnostics.idr_reject_window.observe(idr_reject_total, now_ns);
    const auto unrecoverable =
        diagnostics.unrecoverable_window.observe(copy.unrecoverable, now_ns);
    const auto udp_bytes =
        diagnostics.udp_bytes_window.observe(copy.udp_bytes_received, now_ns);
    const auto udp_data = diagnostics.udp_data_bytes_window.observe(
        copy.udp_data_bytes_received, now_ns);
    const auto udp_fec = diagnostics.udp_fec_bytes_window.observe(
        copy.udp_fec_bytes_received, now_ns);
    const auto tcp_rx =
        diagnostics.tcp_rx_window.observe(copy.tcp_bytes_received, now_ns);
    const auto tcp_tx =
        diagnostics.tcp_tx_window.observe(copy.tcp_bytes_sent, now_ns);
    const auto tcp_fallback = diagnostics.tcp_fallback_window.observe(
        copy.tcp_fallback_frames, now_ns);
    const auto tcp_video = diagnostics.tcp_video_window.observe(
        copy.tcp_video_frames, now_ns);
    const auto measured_rx = diagnostics.measured_rx_window.observe(
        copy.rx_bytes + copy.udp_bytes_received, now_ns);
    const auto& recovery = diagnostics.recovery;
    const auto recovery_snapshot = recovery.snapshot();
    const auto& last_disconnect = diagnostics.last_disconnect;
    const auto& reconnect = diagnostics.reconnect;
    copy.stream_id = diagnostics.stream_id;
    copy.session_generation = diagnostics.generation;
    copy.target_bitrate_kbps = static_cast<std::uint64_t>(
        std::max(0, copy.max_bitrate_mbps)) *
        1000ULL;
    copy.client_receive_frames = receive.cumulative;
    copy.client_receive_window_frames = receive.window_delta;
    copy.client_receive_window_elapsed_ns = receive.window_elapsed_ns;
    copy.client_receive_window_fps = deskmate::platform::compute_window_fps(
        receive.window_delta, receive.window_elapsed_ns);
    copy.client_receive_epoch = receive.epoch;
    copy.client_receive_rollback_count = receive.rollback_count;
    copy.client_receive_rollback_detected = receive.rollback_detected;
    copy.client_submit_frames = submit.cumulative;
    copy.client_submit_window_frames = submit.window_delta;
    copy.client_submit_window_elapsed_ns = submit.window_elapsed_ns;
    copy.client_submit_window_fps = deskmate::platform::compute_window_fps(
        submit.window_delta, submit.window_elapsed_ns);
    copy.client_submit_epoch = submit.epoch;
    copy.client_submit_rollback_count = submit.rollback_count;
    copy.client_submit_rollback_detected = submit.rollback_detected;
    copy.client_render_frames = render.cumulative;
    copy.client_render_window_frames = render.window_delta;
    copy.client_render_window_elapsed_ns = render.window_elapsed_ns;
    copy.client_render_window_fps = deskmate::platform::compute_window_fps(
        render.window_delta, render.window_elapsed_ns);
    copy.client_render_epoch = render.epoch;
    copy.client_render_rollback_count = render.rollback_count;
    copy.client_render_rollback_detected = render.rollback_detected;
    copy.keyframe_count = keyframe.cumulative;
    copy.keyframe_window = keyframe.window_delta;
    copy.keyframe_epoch = keyframe.epoch;
    copy.keyframe_rollback_count = keyframe.rollback_count;
    copy.keyframe_rollback_detected = keyframe.rollback_detected;
    copy.mft_congestion = 0;
    copy.mft_congestion_window = 0;
    copy.idr_reject = idr_reject.cumulative;
    copy.idr_reject_window = idr_reject.window_delta;
    copy.idr_reject_epoch = idr_reject.epoch;
    copy.idr_reject_rollback_count = idr_reject.rollback_count;
    copy.idr_reject_rollback_detected = idr_reject.rollback_detected;
    copy.unrecoverable = unrecoverable.cumulative;
    copy.unrecoverable_window = unrecoverable.window_delta;
    copy.unrecoverable_epoch = unrecoverable.epoch;
    copy.unrecoverable_rollback_count = unrecoverable.rollback_count;
    copy.unrecoverable_rollback_detected = unrecoverable.rollback_detected;
    copy.udp_bytes_window = udp_bytes.window_delta;
    copy.udp_data_bytes_window = udp_data.window_delta;
    copy.udp_fec_bytes_window = udp_fec.window_delta;
    copy.tcp_bytes_window = tcp_rx.window_delta;
    copy.tcp_fallback_frames_window = tcp_fallback.window_delta;
    copy.tcp_video_frames_window = tcp_video.window_delta;
    const double measured_bytes =
        static_cast<double>(measured_rx.window_delta);
    copy.measured_bitrate_kbps =
        measured_rx.window_elapsed_ns > 0
            ? measured_bytes * 8'000'000'000.0 /
                  static_cast<double>(measured_rx.window_elapsed_ns) /
                  1000.0
            : 0.0;
    copy.recovery_requests = recovery_snapshot.requests;
    copy.recovery_peer_requests = recovery_snapshot.peer_requests;
    copy.recovery_congestion_requests = recovery_snapshot.congestion_requests;
    copy.recovery_client_requests = recovery_snapshot.client_requests;
    copy.recovery_completed = recovery_snapshot.completed;
    copy.recovery_superseded = recovery_snapshot.superseded;
    copy.recovery_pending = recovery_snapshot.pending;
    copy.recovery_last_wait_ns = recovery_snapshot.last_wait_ns;
    copy.recovery_max_wait_ns = recovery_snapshot.max_wait_ns;
    copy.recovery_epoch = recovery_snapshot.epoch;
    copy.recovery_last_source = recovery_snapshot.last_source;
    copy.last_disconnect_valid = last_disconnect.valid;
    copy.last_disconnect_reason = last_disconnect.reason;
    copy.last_disconnect_generation = last_disconnect.generation;
    copy.last_disconnect_link_id = last_disconnect.link_id;
    copy.last_disconnect_at_unix_ms = last_disconnect.at_unix_ms;
    copy.reconnect_attempts = reconnect.attempts;
    copy.reconnect_completed = reconnect.completed;
    copy.reconnect_last_duration_ms = reconnect.last_duration_ms;
    copy.reconnect_max_duration_ms = reconnect.max_duration_ms;
    copy.reconnect_last_source = reconnect.last_source;
    copy.udp_bytes_received = udp_bytes.cumulative;
    copy.udp_data_bytes_received = udp_data.cumulative;
    copy.udp_fec_bytes_received = udp_fec.cumulative;
    copy.tcp_bytes_received = tcp_rx.cumulative;
    copy.tcp_bytes_sent = tcp_tx.cumulative;
    copy.tcp_fallback_frames = tcp_fallback.cumulative;
    copy.tcp_video_frames = tcp_video.cumulative;
  }
  return copy;
}

std::string ClientEngine::touchbar_state_json() const {
  std::lock_guard lock(mutex_);
  const std::uint64_t now_us = steady_now_us();
  const std::int64_t clock_offset_us =
      clock_offset_us_.load(std::memory_order_relaxed);
  std::ostringstream json;
  json << "{"
       << "\"version\":" << touchbar_version_ << ","
       << "\"mediaVersion\":" << tb_media_version_ << ","
       << "\"artVersion\":" << tb_art_version_ << ","
       << "\"spectrumVersion\":" << tb_spectrum_version_ << ","
       << "\"supported\":"
       << ((host_capabilities_.input_capabilities &
            deskmate::protocol::kInputCapTouchBar) != 0
               ? "true"
               : "false")
       << ","
       << "\"grantedMask\":" << touchbar_granted_mask_ << ","
       << "\"deviceNowUs\":" << now_us << ","
       << "\"clockOffsetUs\":" << clock_offset_us << ",";

  if (tb_system_.has_value()) {
    const auto& s = *tb_system_;
    json << "\"system\":{"
         << "\"appCategory\":" << static_cast<int>(s.app_category) << ","
         << "\"stateFlags\":" << s.state_flags << ","
         << "\"volumePct\":" << static_cast<int>(s.volume_pct) << ","
         << "\"brightnessPct\":" << static_cast<int>(s.brightness_pct) << ","
         << "\"cpuPct\":" << static_cast<int>(s.cpu_pct) << ","
         << "\"memPct\":" << static_cast<int>(s.mem_pct) << ","
         << "\"batteryPct\":" << static_cast<int>(s.battery_pct) << ","
         << "\"imeMode\":" << static_cast<int>(s.ime_mode) << ","
         << "\"hostEpochMs\":" << s.host_epoch_ms << ","
         << "\"appId\":\"" << json_escape(s.app_id) << "\","
         << "\"appName\":\"" << json_escape(s.app_name) << "\","
         << "\"imeLabel\":\"" << json_escape(s.ime_label) << "\""
         << "},";
  } else {
    json << "\"system\":null,";
  }

  if (tb_media_.has_value()) {
    const auto& m = *tb_media_;
    json << "\"media\":{"
         << "\"version\":" << tb_media_version_ << ","
         << "\"playbackState\":" << static_cast<int>(m.playback_state) << ","
         << "\"mediaFlags\":" << m.media_flags << ","
         << "\"trackId\":" << m.track_id << ","
         << "\"durationMs\":" << m.duration_ms << ","
         << "\"positionMs\":" << m.position_ms << ","
         << "\"playbackRateX1000\":" << m.playback_rate_x1000 << ","
         << "\"anchorHostUs\":" << m.anchor_host_us << ","
         << "\"rxDeviceUs\":" << tb_media_rx_us_ << ","
         << "\"title\":\"" << json_escape(m.title) << "\","
         << "\"artist\":\"" << json_escape(m.artist) << "\","
         << "\"album\":\"" << json_escape(m.album) << "\","
         << "\"sourceApp\":\"" << json_escape(m.source_app) << "\""
         << "},";
  } else {
    json << "\"media\":null,";
  }

  if (tb_lyric_.has_value()) {
    const auto& l = *tb_lyric_;
    json << "\"lyric\":{"
         << "\"flags\":" << static_cast<int>(l.lyric_flags) << ","
         << "\"trackId\":" << l.track_id << ","
         << "\"lineIndex\":" << l.line_index << ","
         << "\"startMs\":" << l.line_start_ms << ","
         << "\"endMs\":" << l.line_end_ms << ","
         << "\"text\":\"" << json_escape(l.text) << "\","
         << "\"sub\":\"" << json_escape(l.sub_text) << "\","
         << "\"next\":\"" << json_escape(l.next_text) << "\","
         << "\"words\":[";
    for (std::size_t i = 0; i < l.word_spans.size(); ++i) {
      if (i > 0) json << ",";
      json << "[" << l.word_spans[i].offset_ms << ","
           << static_cast<int>(l.word_spans[i].duration_x10_ms) << ","
           << static_cast<int>(l.word_spans[i].utf8_byte_len) << "]";
    }
    json << "]},";
  } else {
    json << "\"lyric\":null,";
  }

  if (tb_art_.has_value()) {
    const auto& a = *tb_art_;
    const char* mime =
        a.image_format == deskmate::protocol::TouchBarArtFormat::WebP
            ? "image/webp"
            : (a.image_format == deskmate::protocol::TouchBarArtFormat::Png
                   ? "image/png"
                   : "image/jpeg");
    json << "\"art\":{"
         << "\"version\":" << tb_art_version_ << ","
         << "\"trackId\":" << a.track_id << ","
         << "\"r\":" << static_cast<int>(a.accent_r) << ","
         << "\"g\":" << static_cast<int>(a.accent_g) << ","
         << "\"b\":" << static_cast<int>(a.accent_b) << ","
         << "\"dataUri\":\"data:" << mime << ";base64," << tb_art_base64_
         << "\""
         << "},";
  } else {
    json << "\"art\":null,";
  }

  if (tb_spectrum_.has_value()) {
    const auto& sp = *tb_spectrum_;
    json << "\"spectrum\":{"
         << "\"version\":" << tb_spectrum_version_ << ","
         << "\"seq\":" << sp.frame_seq << ","
         << "\"peak\":" << static_cast<int>(sp.peak_level) << ","
         << "\"silent\":"
         << ((sp.flags & deskmate::protocol::kTbSpectrumFlagSilent) != 0
                 ? "true"
                 : "false")
         << ","
         << "\"bands\":[";
    for (std::size_t i = 0; i < sp.bands.size(); ++i) {
      if (i > 0) json << ",";
      json << static_cast<int>(sp.bands[i]);
    }
    json << "]}";
  } else {
    json << "\"spectrum\":null";
  }

  json << "}";
  return json.str();
}

}  // namespace deskmate::android
