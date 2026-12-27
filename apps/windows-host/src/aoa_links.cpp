#include "deskmate/windows/aoa_links.hpp"
#include "deskmate/windows/host_session.hpp"
#include "deskmate/windows/lan_link_transport.hpp"

#include "deskmate/clock.hpp"
#include "deskmate/platform/session_profile.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <optional>
#include <random>
#include <sstream>
#include <utility>

namespace deskmate::windows {
namespace {

const char* idr_reason_name(deskmate::protocol::IdrRequestReason reason) {
  switch (reason) {
    case deskmate::protocol::IdrRequestReason::PeerRequest:
      return "peer_request";
    case deskmate::protocol::IdrRequestReason::Congestion:
      return "congestion";
    case deskmate::protocol::IdrRequestReason::LocalModeRecovery:
      return "local_mode_recovery";
  }
  return "none";
}

}  // namespace

std::uint32_t random_nonzero_u32() {
  std::random_device device;
  std::uint32_t value = 0;
  while (value == 0) {
    value = (static_cast<std::uint32_t>(device()) << 16U) ^ device();
  }
  return value;
}

class SessionLink::Boundary final : public deskmate::protocol::HostBoundary {
 public:
  explicit Boundary(SessionLink& owner) : owner_(owner) {}

  void set_capture_encoding_intent(bool enabled) override {
    owner_.capture_intent_.store(enabled, std::memory_order_release);
  }
  void set_input_injection_intent(bool enabled) override {
    owner_.input_intent_.store(enabled, std::memory_order_release);
  }

 private:
  SessionLink& owner_;
};

SessionLink::SessionLink(std::unique_ptr<LinkTransport> transport,
                         deskmate::platform::AoaIdentity identity,
                         std::uint64_t link_id,
                         std::uint32_t video_stream_id,
                         std::uint32_t config_id, std::uint16_t width,
                         std::uint16_t height, std::uint16_t hz,
                         bool allow_hevc, bool accept_device_resolution,
                         bool stylus_pen_available, bool allow_hdr10_p010)
    : link_id_(link_id),
      identity_(std::move(identity)),
      width_(width),
      height_(height),
      hz_(hz),
      allow_hevc_(allow_hevc),
      stylus_pen_available_(stylus_pen_available),
      allow_hdr10_p010_(allow_hevc && allow_hdr10_p010),
      accept_device_resolution_(accept_device_resolution),
      transport_(std::move(transport)),
      boundary_(std::make_unique<Boundary>(*this)) {
  start_new_session(video_stream_id, config_id);
}

SessionLink::~SessionLink() = default;

std::shared_ptr<LinkTransport> SessionLink::snapshot_transport() const {
  std::lock_guard lock(session_mutex_);
  return transport_;
}

void SessionLink::start_new_session(std::uint32_t video_stream_id,
                                    std::uint32_t config_id) {
  auto local_transport = snapshot_transport();
  if (local_transport == nullptr) {
    return;
  }
  auto cfg = deskmate::platform::make_host_session_config(
      video_stream_id, config_id, width_, height_, hz_, allow_hevc_,
      accept_device_resolution_.load(std::memory_order_acquire));
  cfg.scheduler.max_video_urbs =
      std::max<std::size_t>(8U, local_transport->active_out_slots());
  std::uint16_t input_caps =
      deskmate::protocol::kInputCapHidKeyboard |
      deskmate::protocol::kInputCapConsumerKeys |
      deskmate::protocol::kInputCapTrackpadSurface |
      deskmate::protocol::kInputCapTouchBar |
      deskmate::protocol::kInputCapMirrorDisplay |
      deskmate::protocol::kInputCapStreamQuality |
      deskmate::protocol::kInputCapClipboardSync |
      deskmate::protocol::kInputCapCanvasNativeTouch |
      deskmate::protocol::kInputCapColorProfile |
      deskmate::protocol::kInputCapMicUplink |
      deskmate::protocol::kInputCapLanUdpFec |
      deskmate::protocol::kInputCapTextInput |
      deskmate::protocol::kInputCapReadinessFeedback;
  if (stylus_pen_available_) {
    input_caps = static_cast<std::uint16_t>(
        input_caps | deskmate::protocol::kInputCapStylusPen);
  }
  if (allow_hevc_ && allow_hdr10_p010_) {
    input_caps = static_cast<std::uint16_t>(
        input_caps | deskmate::protocol::kInputCapHdr10);
    cfg.capabilities.pixel_formats = {
        deskmate::protocol::PixelFormat::P010,
        deskmate::protocol::PixelFormat::Nv12,
    };
  }
  cfg.host_capabilities = deskmate::protocol::HostCapabilities{
      deskmate::protocol::HostOs::Windows,
      deskmate::protocol::TrackpadBackend::SimulatedPhysics, input_caps};
  auto next = std::make_unique<deskmate::protocol::HostSession>(
      *local_transport, clock_, std::move(cfg), boundary_.get());
  next->set_mirror_available(
      mirror_available_.load(std::memory_order_acquire));
  next->start();
  std::lock_guard lock(session_mutex_);
  if (transport_ == nullptr) {
    return;
  }
  capture_intent_.store(false, std::memory_order_release);
  input_intent_.store(false, std::memory_order_release);
  queued_video_frames_.store(0, std::memory_order_release);
  {
    std::lock_guard audio_lock(audio_mutex_);
    audio_queue_.clear();
    queued_audio_frames_.store(0, std::memory_order_release);
  }
  {
    std::lock_guard tb_lock(touch_bar_mutex_);
    touch_bar_queue_.clear();
  }
  scheduler_congested_.store(false, std::memory_order_release);
  pending_video_bytes_.store(0, std::memory_order_release);
  requested_idr_.store(0, std::memory_order_release);
  last_idr_request_ns_.store(0, std::memory_order_release);
  drop_until_keyframe_.store(false, std::memory_order_release);
  local_keyframe_pending_.store(false, std::memory_order_release);
  local_keyframe_source_.store(
      deskmate::platform::RecoveryRequestSource::Unknown,
      std::memory_order_release);
  last_local_idr_request_ns_.store(0, std::memory_order_release);
  next_config_id_ = config_id;
  idr_wait_rejects_.store(0, std::memory_order_relaxed);
  session_generation_.fetch_add(1, std::memory_order_relaxed);
  local_forced_keyframe_requests_.store(0, std::memory_order_relaxed);
  config_first_frame_requests_.store(0, std::memory_order_relaxed);
  last_config_first_frame_id_ = 0U;
  session_ = std::move(next);
}

void SessionLink::observe_config_first_frame_locked() {
  if (session_ != nullptr &&
      session_->state() == deskmate::protocol::SessionState::Reconfiguring) {
    if (const auto& reconf = session_->reconfiguration();
        reconf.has_value() &&
        reconf->phase ==
            deskmate::protocol::ReconfigurationPhase::AwaitingFirstIdr &&
        reconf->config_id != 0U) {
      if (last_config_first_frame_id_ != reconf->config_id) {
        last_config_first_frame_id_ = reconf->config_id;
        config_first_frame_requests_.fetch_add(1, std::memory_order_relaxed);
      }
      return;
    }
  }
  last_config_first_frame_id_ = 0U;
}

deskmate::protocol::SessionState SessionLink::state() const {
  std::lock_guard lock(session_mutex_);
  return session_ != nullptr ? session_->state()
                             : deskmate::protocol::SessionState::Stopped;
}

std::string SessionLink::negotiated_summary() const {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return "none";
  }
  const auto& stream = session_->active_video_stream();
  if (!stream.has_value()) {
    return "none";
  }
  std::ostringstream out;
  out << (stream->profile.encoder == deskmate::protocol::VideoEncoder::Hevc
              ? "hevc"
              : "h264")
      << ' ' << stream->profile.resolution.width << 'x'
      << stream->profile.resolution.height << '@'
      << deskmate::protocol::format_refresh_hz(
             stream->profile.resolution.refresh_hz);
  return out.str();
}

std::optional<deskmate::protocol::StreamProfile>
SessionLink::negotiated_profile() const {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return std::nullopt;
  }
  const auto& stream = session_->active_video_stream();
  if (!stream.has_value()) {
    return std::nullopt;
  }
  return stream->profile;
}

deskmate::protocol::ClientPlatform SessionLink::peer_platform() const {
  std::lock_guard lock(session_mutex_);
  return session_ != nullptr ? session_->peer_platform()
                             : deskmate::protocol::ClientPlatform::Unknown;
}

int SessionLink::max_supported_refresh_hz() const {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return 0;
  }
  const auto& stream = session_->negotiated_stream();
  if (!stream.has_value()) {
    return 0;
  }
  std::uint16_t max_raw_hz = stream->profile.resolution.refresh_hz;
  double max_fps = deskmate::protocol::decode_refresh_hz(max_raw_hz);
  if (const auto& peer = session_->peer_capabilities(); peer.has_value()) {
    for (const auto& res : peer->resolutions) {
      if (res.width == stream->profile.resolution.width &&
          res.height == stream->profile.resolution.height) {
        const double cand_fps =
            deskmate::protocol::decode_refresh_hz(res.refresh_hz);
        if (cand_fps > max_fps) {
          max_fps = cand_fps;
          max_raw_hz = res.refresh_hz;
        }
      }
    }
  }
  return static_cast<int>(max_raw_hz);
}

int SessionLink::request_refresh_hz_reconfigure(int target_hz) {
  if (target_hz <= 0) {
    return 0;
  }
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr ||
      session_->state() != deskmate::protocol::SessionState::Streaming) {
    return 0;
  }
  const auto& negotiated = session_->negotiated_stream();
  const auto& peer = session_->peer_capabilities();
  if (!negotiated.has_value() || !peer.has_value()) {
    return 0;
  }
  const auto& cur = negotiated->profile;
  if (target_hz <= static_cast<int>(cur.resolution.refresh_hz)) {
    return 0;
  }
  std::uint16_t best_hz = 0;
  for (const auto& res : peer->resolutions) {
    if (res.width == cur.resolution.width &&
        res.height == cur.resolution.height &&
        res.refresh_hz > cur.resolution.refresh_hz &&
        static_cast<int>(res.refresh_hz) <= target_hz &&
        res.refresh_hz > best_hz) {
      best_hz = res.refresh_hz;
    }
  }
  if (best_hz == 0) {
    return 0;
  }
  deskmate::protocol::StreamProfile next_profile = cur;
  next_profile.resolution.refresh_hz = best_hz;
  std::uint32_t next_stream_id = random_nonzero_u32();
  if (next_stream_id == negotiated->video_stream_id) {
    next_stream_id = (next_stream_id ^ 0x5A5A5A5AU) | 1U;
  }
  const std::uint32_t next_config_id = ++next_config_id_;
  if (session_->reconfigure(next_profile, next_config_id, next_stream_id) ==
      deskmate::protocol::SessionCommandStatus::Ok) {
    return static_cast<int>(best_hz);
  }
  return 0;
}

deskmate::protocol::WorkMode SessionLink::work_mode() const {
  std::lock_guard lock(session_mutex_);
  return session_ != nullptr ? session_->work_mode()
                             : deskmate::protocol::WorkMode::ExtendedDisplay;
}

void SessionLink::set_mirror_available(bool available) {
  mirror_available_.store(available, std::memory_order_release);
  std::lock_guard lock(session_mutex_);
  if (session_ != nullptr) {
    session_->set_mirror_available(available);
  }
}

deskmate::protocol::SessionCommandStatus SessionLink::set_work_mode(
    deskmate::protocol::WorkMode mode) {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return deskmate::protocol::SessionCommandStatus::InvalidState;
  }
  return session_->set_work_mode(mode);
}

deskmate::protocol::StreamQualityMessage SessionLink::stream_quality() const {
  std::lock_guard lock(session_mutex_);
  return session_ != nullptr ? session_->stream_quality()
                             : deskmate::protocol::StreamQualityMessage{};
}

std::uint64_t SessionLink::stream_quality_revision() const {
  std::lock_guard lock(session_mutex_);
  return session_ != nullptr ? session_->stream_quality_revision() : 0;
}

deskmate::protocol::ColorProfileMessage SessionLink::color_profile() const {
  std::lock_guard lock(session_mutex_);
  return session_ != nullptr ? session_->color_profile()
                             : deskmate::protocol::ColorProfileMessage{};
}

std::uint64_t SessionLink::color_profile_revision() const {
  std::lock_guard lock(session_mutex_);
  return session_ != nullptr ? session_->color_profile_revision() : 0;
}

bool SessionLink::is_reconfiguring() const {
  std::lock_guard lock(session_mutex_);
  return session_ != nullptr &&
         session_->state() == deskmate::protocol::SessionState::Reconfiguring;
}

bool SessionLink::is_awaiting_first_idr() const {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr ||
      session_->state() != deskmate::protocol::SessionState::Reconfiguring) {
    return false;
  }
  const auto& reconf = session_->reconfiguration();
  return reconf.has_value() &&
         reconf->phase ==
             deskmate::protocol::ReconfigurationPhase::AwaitingFirstIdr;
}

bool SessionLink::peer_supports_hdr10() const {
  if (!allow_hevc_ || !allow_hdr10_p010_) {
    return false;
  }
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return false;
  }
  const auto& peer = session_->peer_capabilities();
  if (!peer.has_value()) {
    return false;
  }
  const bool has_p010 =
      std::find(peer->pixel_formats.begin(), peer->pixel_formats.end(),
                deskmate::protocol::PixelFormat::P010) !=
      peer->pixel_formats.end();
  const bool has_hevc =
      std::find(peer->encoders.begin(), peer->encoders.end(),
                deskmate::protocol::VideoEncoder::Hevc) !=
      peer->encoders.end();
  return has_p010 && has_hevc;
}

bool SessionLink::request_pixel_format_reconfigure(
    deskmate::protocol::PixelFormat target_format) {
  bool started = false;
  {
    std::lock_guard lock(session_mutex_);
    if (session_ == nullptr ||
        session_->state() != deskmate::protocol::SessionState::Streaming) {
      return false;
    }
    const auto& negotiated = session_->negotiated_stream();
    if (!negotiated.has_value()) {
      return false;
    }
    if (negotiated->profile.pixel_format == target_format) {
      return true;
    }
    if (target_format == deskmate::protocol::PixelFormat::P010) {
      if (!allow_hevc_ || !allow_hdr10_p010_ ||
          negotiated->profile.encoder != deskmate::protocol::VideoEncoder::Hevc) {
        return false;
      }
    }
    deskmate::protocol::StreamProfile next_profile = negotiated->profile;
    next_profile.pixel_format = target_format;
    std::uint32_t next_stream_id = random_nonzero_u32();
    if (next_stream_id == negotiated->video_stream_id) {
      next_stream_id = (next_stream_id ^ 0x5A5A5A5AU) | 1U;
    }
    const std::uint32_t next_config_id = ++next_config_id_;
    started =
        session_->reconfigure(next_profile, next_config_id, next_stream_id) ==
        deskmate::protocol::SessionCommandStatus::Ok;
  }
  if (started) {
    // Flush stale frames from the previous pixel format outside session_mutex_
    // (strict lock order: never nest video_mutex_ inside session_mutex_).
    std::lock_guard vlock(video_mutex_);
    video_queue_.clear();
    queued_video_frames_.store(0, std::memory_order_release);
    scheduler_congested_.store(false, std::memory_order_release);
    pending_video_bytes_.store(0, std::memory_order_release);
    drop_until_keyframe_.store(false, std::memory_order_release);
    local_keyframe_pending_.store(false, std::memory_order_release);
    local_keyframe_source_.store(
        deskmate::platform::RecoveryRequestSource::Unknown,
        std::memory_order_release);
    last_local_idr_request_ns_.store(0, std::memory_order_release);
  }
  return started;
}

bool SessionLink::request_encoder_reconfigure(
    deskmate::protocol::VideoEncoder target_encoder) {
  bool started = false;
  {
    std::lock_guard lock(session_mutex_);
    if (session_ == nullptr) {
      return false;
    }
    const auto active = session_->active_video_stream();
    if (!active.has_value()) {
      return false;
    }
    if (active->profile.encoder == target_encoder) {
      return true;
    }
    if (target_encoder == deskmate::protocol::VideoEncoder::Hevc &&
        !allow_hevc_) {
      return false;
    }
    deskmate::protocol::StreamProfile next_profile = active->profile;
    next_profile.encoder = target_encoder;
    if (target_encoder == deskmate::protocol::VideoEncoder::H264) {
      next_profile.pixel_format = deskmate::protocol::PixelFormat::Nv12;
    }
    if (session_->state() == deskmate::protocol::SessionState::Reconfiguring) {
      const auto& reconf = session_->reconfiguration();
      if (!reconf.has_value() ||
          reconf->phase !=
              deskmate::protocol::ReconfigurationPhase::AwaitingFirstIdr) {
        return false;
      }
      if (!session_->cancel_pending_reconfiguration()) {
        return false;
      }
    }
    if (session_->state() != deskmate::protocol::SessionState::Streaming) {
      return false;
    }
    const auto& negotiated = session_->negotiated_stream();
    if (!negotiated.has_value()) {
      return false;
    }
    if (negotiated->profile == next_profile) {
      started = true;
    } else {
      std::uint32_t next_stream_id = random_nonzero_u32();
      if (next_stream_id == negotiated->video_stream_id) {
        next_stream_id = (next_stream_id ^ 0x5A5A5A5AU) | 1U;
      }
      const std::uint32_t next_config_id = ++next_config_id_;
      started =
          session_->reconfigure(next_profile, next_config_id, next_stream_id) ==
          deskmate::protocol::SessionCommandStatus::Ok;
    }
  }
  if (started) {
    // Flush stale frames outside session_mutex_ (strict lock order).
    std::lock_guard vlock(video_mutex_);
    video_queue_.clear();
    queued_video_frames_.store(0, std::memory_order_release);
    scheduler_congested_.store(false, std::memory_order_release);
    pending_video_bytes_.store(0, std::memory_order_release);
    drop_until_keyframe_.store(false, std::memory_order_release);
    local_keyframe_pending_.store(false, std::memory_order_release);
    local_keyframe_source_.store(
        deskmate::platform::RecoveryRequestSource::Unknown,
        std::memory_order_release);
    last_local_idr_request_ns_.store(0, std::memory_order_release);
  }
  return started;
}

bool SessionLink::send_color_profile_ack(
    deskmate::protocol::ColorProfileMode effective_mode,
    deskmate::protocol::DynamicRangeMode effective_dynamic_range,
    bool fallback_8bit) {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return false;
  }
  deskmate::protocol::ColorProfileMessage msg{};
  msg.flags = deskmate::protocol::kColorProfileFlagAck;
  if (fallback_8bit) {
    msg.flags = static_cast<std::uint8_t>(
        msg.flags | deskmate::protocol::kColorProfileFlagFallback8Bit);
  }
  msg.color_mode = effective_mode;
  msg.dynamic_range_mode = effective_dynamic_range;
  return session_->send_color_profile(msg) ==
         deskmate::protocol::SessionCommandStatus::Ok;
}

bool SessionLink::send_mic_control(deskmate::protocol::MicControlMessage msg) {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return false;
  }
  return session_->send_mic_control(msg) ==
         deskmate::protocol::SessionCommandStatus::Ok;
}

std::vector<deskmate::protocol::MicControlMessage>
SessionLink::take_mic_control_messages() {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return {};
  }
  return session_->take_mic_control_messages();
}

std::vector<deskmate::protocol::ReceivedAudioFrame>
SessionLink::take_uplink_audio_frames() {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return {};
  }
  return session_->take_uplink_audio_frames();
}

std::vector<deskmate::protocol::SessionReadinessMessage>
SessionLink::take_session_readiness_messages() {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return {};
  }
  return session_->take_session_readiness_messages();
}

bool SessionLink::peer_has_capabilities() const {
  std::lock_guard lock(session_mutex_);
  return session_ != nullptr && session_->peer_capabilities().has_value();
}

bool SessionLink::peer_supports_readiness_feedback() const {
  std::lock_guard lock(session_mutex_);
  return session_ != nullptr && session_->peer_supports_readiness_feedback();
}

std::uint16_t SessionLink::peer_protocol_caps() const {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr || !session_->peer_capabilities().has_value()) {
    return 0;
  }
  std::uint16_t caps = 0;
  if (session_->peer_supports_clipboard_sync()) {
    caps |= deskmate::protocol::kInputCapClipboardSync;
  }
  if (session_->peer_supports_readiness_feedback()) {
    caps |= deskmate::protocol::kInputCapReadinessFeedback;
  }
  if (session_->peer_supports_input_share()) {
    caps |= deskmate::protocol::kInputCapInputShare;
  }
  return caps;
}

std::size_t SessionLink::pending_video_frames() const {
  return queued_video_frames_.load(std::memory_order_acquire);
}

bool SessionLink::request_resolution_reconfigure(std::uint16_t width,
                                                 std::uint16_t height,
                                                 std::uint16_t refresh_hz) {
  if (width < 2 || height < 2) {
    return false;
  }
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr ||
      session_->state() != deskmate::protocol::SessionState::Streaming) {
    return false;
  }
  const auto& negotiated = session_->negotiated_stream();
  if (!negotiated.has_value()) {
    return false;
  }
  deskmate::protocol::StreamProfile next_profile = negotiated->profile;
  next_profile.resolution.width = width;
  next_profile.resolution.height = height;
  if (refresh_hz > 0) {
    next_profile.resolution.refresh_hz = refresh_hz;
  }
  if (next_profile == negotiated->profile) {
    return true;
  }
  std::uint32_t next_stream_id = random_nonzero_u32();
  if (next_stream_id == negotiated->video_stream_id) {
    next_stream_id = (next_stream_id ^ 0x5A5A5A5AU) | 1U;
  }
  const std::uint32_t next_config_id = ++next_config_id_;
  return session_->reconfigure(next_profile, next_config_id, next_stream_id) ==
         deskmate::protocol::SessionCommandStatus::Ok;
}

std::pair<std::uint16_t, std::uint16_t> SessionLink::peer_max_resolution()
    const {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return {0, 0};
  }
  std::uint16_t fallback_w = 0;
  std::uint16_t fallback_h = 0;
  if (const auto& neg = session_->negotiated_stream(); neg.has_value()) {
    fallback_w = neg->profile.resolution.width;
    fallback_h = neg->profile.resolution.height;
  }
  if (const auto& peer = session_->peer_capabilities(); peer.has_value()) {
    return select_peer_max_resolution(peer->resolutions, fallback_w,
                                      fallback_h);
  }
  return {fallback_w, fallback_h};
}

LinkStats SessionLink::stats() const {
  LinkStats stats;
  stats.frames_submitted = submitted_.load(std::memory_order_relaxed);
  stats.frames_sent = sent_.load(std::memory_order_relaxed);
  stats.frames_dropped = dropped_.load(std::memory_order_relaxed);
  stats.idr_wait_rejects = idr_wait_rejects_.load(std::memory_order_relaxed);
  stats.input_events = input_events_.load(std::memory_order_relaxed);
  std::shared_ptr<LinkTransport> local_transport;
  deskmate::protocol::SchedulerOutputStats sched_stats{};
  deskmate::protocol::SchedulerRecoveryStats recovery_stats{};
  {
    std::lock_guard lock(session_mutex_);
    local_transport = transport_;
    if (session_ != nullptr) {
      sched_stats = session_->output_stats();
      recovery_stats = session_->recovery_stats();
    }
  }
  stats.idr_recovery_generation = recovery_stats.generation;
  stats.idr_recovery_requests = recovery_stats.requests;
  stats.idr_recovery_peer_requests = recovery_stats.peer_requests;
  stats.idr_recovery_congestion_requests = recovery_stats.congestion_requests;
  stats.idr_recovery_local_mode_requests = recovery_stats.local_mode_requests;
  stats.idr_recovery_first_writes = recovery_stats.first_writes;
  stats.idr_recovery_completed = recovery_stats.completed;
  stats.idr_recovery_active_records = recovery_stats.active_records;
  stats.idr_recovery_has_last_wait = recovery_stats.has_last_wait;
  stats.idr_recovery_last_wait_ns = recovery_stats.last_wait_ns;
  stats.idr_recovery_max_wait_ns = recovery_stats.max_wait_ns;
  stats.idr_recovery_last_wait_source =
      recovery_stats.has_last_wait
          ? idr_reason_name(recovery_stats.last_wait_source)
          : "none";
  stats.idr_recovery_last_completed_source =
      recovery_stats.has_last_completion
          ? idr_reason_name(recovery_stats.last_completed_source)
          : "none";
  stats.idr_recovery_last_request_source =
      recovery_stats.has_last_request
          ? idr_reason_name(recovery_stats.last_request_source)
          : "none";
  stats.idr_recovery_last_source = recovery_stats.has_last_wait
                                       ? stats.idr_recovery_last_wait_source
                                       : stats.idr_recovery_last_request_source;
  stats.local_forced_keyframe_requests =
      local_forced_keyframe_requests_.load(std::memory_order_relaxed);
  stats.config_first_frame_requests =
      config_first_frame_requests_.load(std::memory_order_relaxed);
  stats.scheduler_video_frames_enqueued = sched_stats.video_frames_enqueued;
  stats.scheduler_video_frames_submitted = sched_stats.video_frames_submitted;
  stats.scheduler_video_frames_completed = sched_stats.video_frames_completed;
  stats.scheduler_video_frames_failed = sched_stats.video_frames_failed;
  stats.scheduler_video_frames_dropped = sched_stats.video_frames_dropped;
  stats.scheduler_video_bytes_enqueued = sched_stats.video_bytes_enqueued;
  stats.scheduler_video_bytes_submitted = sched_stats.video_bytes_submitted;
  stats.scheduler_video_bytes_partial = sched_stats.video_bytes_partial;
  stats.usb_completion_available = false;
  if (local_transport != nullptr) {
    stats.is_lan = local_transport->is_lan_transport();
    stats.rx_bytes = local_transport->rx_bytes();
    stats.tx_bytes = local_transport->tx_bytes();
    stats.bulk_errors = local_transport->bulk_errors();
    stats.write_timeouts = local_transport->write_timeouts();
    stats.usb_urb_max_us = local_transport->usb_urb_max_us();
    stats.usb_gap_max_us = local_transport->usb_gap_max_us();
    stats.usb_blocked_count = local_transport->usb_blocked_count();
    if (stats.is_lan) {
      const auto lm = local_transport->lan_metrics();
      stats.udp_frames_sent = lm.udp_frames_sent;
      stats.fallback_attempts = lm.fallback_attempts;
      stats.fallback_tcp_queued_frames = lm.fallback_tcp_queued_frames;
      stats.fallback_tcp_rejected_frames = lm.fallback_tcp_rejected_frames;
      stats.fallback_resolved_attempts = lm.fallback_resolved_attempts;
    }
  }
  stats.tcp_video_bytes_written =
      stats.is_lan ? sched_stats.video_bytes_completed : 0U;
  stats.usb_video_bytes_submit_accepted =
      stats.is_lan ? 0U : sched_stats.video_bytes_completed;
  stats.scheduler_video_bytes_completed = stats.tcp_video_bytes_written;
  return stats;
}

bool SessionLink::has_pending_output() const {
  {
    std::lock_guard lock(touch_bar_mutex_);
    if (!touch_bar_queue_.empty()) {
      return true;
    }
  }
  {
    std::lock_guard lock(audio_mutex_);
    if (!audio_queue_.empty()) {
      return true;
    }
  }
  {
    std::lock_guard lock(video_mutex_);
    if (!video_queue_.empty()) {
      return true;
    }
  }
  std::lock_guard lock(session_mutex_);
  const bool session_live_for_tx =
      session_ != nullptr &&
      (!session_->is_terminal() ||
       session_->failure() ==
           deskmate::protocol::SessionFailure::PeerDisconnected ||
       session_->failure() ==
           deskmate::protocol::SessionFailure::PeerReconnect);
  if (!session_live_for_tx) {
    return false;
  }
  if (const auto* enc_tx =
          dynamic_cast<const EncryptedTxTransport*>(transport_.get());
      enc_tx != nullptr && enc_tx->has_pending_encrypted_tx()) {
    return true;
  }
  return session_->has_pending_output();
}

bool SessionLink::video_congested() const {
  return queued_video_frames_.load(std::memory_order_relaxed) >= 4U ||
         scheduler_congested_.load(std::memory_order_relaxed);
}

std::size_t SessionLink::pending_video_bytes() const {
  return pending_video_bytes_.load(std::memory_order_relaxed);
}

bool SessionLink::is_terminal() const {
  std::lock_guard lock(session_mutex_);
  return session_ == nullptr || session_->is_terminal();
}

std::optional<deskmate::protocol::SessionFailure> SessionLink::failure() const {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return std::nullopt;
  }
  return session_->failure();
}

std::string SessionLink::failure_reason() const {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr || !session_->failure().has_value()) {
    return {};
  }
  return std::string(
      deskmate::protocol::session_failure_name(*session_->failure()));
}

std::string SessionLink::transport_last_error() const {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr ? local_transport->last_error()
                                    : std::string{};
}

std::string SessionLink::usb_speed_label() const {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr ? local_transport->usb_speed_label()
                                    : std::string("Unknown");
}

std::size_t SessionLink::active_out_slots() const {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr ? local_transport->active_out_slots() : 8U;
}

std::uint16_t SessionLink::usb_bcd() const {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr ? local_transport->usb_bcd() : 0;
}

std::uint16_t SessionLink::bulk_out_max_packet() const {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr ? local_transport->bulk_out_max_packet()
                                    : 0;
}

bool SessionLink::is_usb_high_speed_or_slower() const {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr &&
         local_transport->is_usb_high_speed_or_slower();
}

std::uint64_t SessionLink::rx_bytes() const {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr ? local_transport->rx_bytes() : 0;
}

std::uint64_t SessionLink::tx_bytes() const {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr ? local_transport->tx_bytes() : 0;
}

bool SessionLink::transport_alive() const {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr && local_transport->alive();
}

bool SessionLink::consume_write_blocked() {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr && local_transport->consume_write_blocked();
}

void SessionLink::set_stream_fps(int fps) {
  if (auto local_transport = snapshot_transport(); local_transport != nullptr) {
    local_transport->set_stream_fps(fps);
  }
}

void SessionLink::set_rx_callback(std::function<void()> callback) {
  if (auto local_transport = snapshot_transport(); local_transport != nullptr) {
    local_transport->set_rx_callback(std::move(callback));
  }
}

void SessionLink::set_accept_device_resolution(bool enabled) {
  accept_device_resolution_.store(enabled, std::memory_order_release);
}

void SessionLink::restart_session() {
  {
    std::lock_guard lock(touch_bar_mutex_);
    touch_bar_queue_.clear();
  }
  {
    std::lock_guard lock(audio_mutex_);
    audio_queue_.clear();
    queued_audio_frames_.store(0, std::memory_order_release);
  }
  {
    std::lock_guard lock(video_mutex_);
    video_queue_.clear();
    queued_video_frames_.store(0, std::memory_order_release);
  }
  scheduler_congested_.store(false, std::memory_order_release);
  pending_video_bytes_.store(0, std::memory_order_release);
  auto local_transport = snapshot_transport();
  if (local_transport == nullptr || !local_transport->rearm_after_cancel()) {
    return;
  }
  reconnects_.fetch_add(1, std::memory_order_relaxed);
  start_new_session(random_nonzero_u32(),
                    (random_nonzero_u32() & 0x3FFFFFFFU) | 1U);
}

void SessionLink::request_disconnect() {
  {
    std::lock_guard lock(touch_bar_mutex_);
    touch_bar_queue_.clear();
  }
  {
    std::lock_guard lock(audio_mutex_);
    audio_queue_.clear();
    queued_audio_frames_.store(0, std::memory_order_release);
  }
  {
    std::lock_guard lock(video_mutex_);
    video_queue_.clear();
    queued_video_frames_.store(0, std::memory_order_release);
  }
  scheduler_congested_.store(false, std::memory_order_release);
  pending_video_bytes_.store(0, std::memory_order_release);
  std::lock_guard lock(session_mutex_);
  if (session_ != nullptr) {
    session_->request_disconnect();
    session_->pump();
  }
}

bool SessionLink::transport_consume_until_client_hello() {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr &&
         local_transport->consume_until_client_hello();
}

void SessionLink::transport_drain_rx() {
  if (auto local_transport = snapshot_transport(); local_transport != nullptr) {
    local_transport->drain_rx();
  }
}

void SessionLink::enter_standby() {
  {
    std::lock_guard lock(touch_bar_mutex_);
    touch_bar_queue_.clear();
  }
  {
    std::lock_guard lock(audio_mutex_);
    audio_queue_.clear();
    queued_audio_frames_.store(0, std::memory_order_release);
  }
  {
    std::lock_guard lock(video_mutex_);
    video_queue_.clear();
    queued_video_frames_.store(0, std::memory_order_release);
  }
  capture_intent_.store(false, std::memory_order_release);
  input_intent_.store(false, std::memory_order_release);
  scheduler_congested_.store(false, std::memory_order_release);
  pending_video_bytes_.store(0, std::memory_order_release);
  std::lock_guard lock(session_mutex_);
  session_.reset();
}

void SessionLink::resume_from_standby() {
  {
    std::lock_guard lock(touch_bar_mutex_);
    touch_bar_queue_.clear();
  }
  {
    std::lock_guard lock(audio_mutex_);
    audio_queue_.clear();
    queued_audio_frames_.store(0, std::memory_order_release);
  }
  {
    std::lock_guard lock(video_mutex_);
    video_queue_.clear();
    queued_video_frames_.store(0, std::memory_order_release);
  }
  scheduler_congested_.store(false, std::memory_order_release);
  pending_video_bytes_.store(0, std::memory_order_release);
  auto local_transport = snapshot_transport();
  if (local_transport == nullptr || !local_transport->alive()) {
    return;
  }
  reconnects_.fetch_add(1, std::memory_order_relaxed);
  start_new_session(random_nonzero_u32(),
                    (random_nonzero_u32() & 0x3FFFFFFFU) | 1U);
}

deskmate::protocol::SessionCommandStatus SessionLink::handle_host_event(
    deskmate::protocol::HostEvent event) {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return deskmate::protocol::SessionCommandStatus::InvalidState;
  }
  return session_->handle_host_event(event);
}

void SessionLink::submit_video(std::vector<std::uint8_t> annex_b,
                               std::uint64_t pts_us, bool keyframe) {
  if (annex_b.empty()) {
    return;
  }
  submitted_.fetch_add(1, std::memory_order_relaxed);
  std::lock_guard lock(video_mutex_);
  // After a dropped P-frame the decoder lost its reference chain: suppress
  // every P-frame until the encoder produces the requested IDR.
  if (!keyframe &&
      drop_until_keyframe_.load(std::memory_order_acquire)) {
    dropped_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (video_queue_.size() >= kMaxPendingVideoFrames) {
    if (keyframe) {
      // A keyframe supersedes the whole backlog: nothing older can be decoded.
      dropped_.fetch_add(video_queue_.size(), std::memory_order_relaxed);
      video_queue_.clear();
    } else {
      // Keep the queued GOP intact. Removing an older P-frame while sending
      // its successors guarantees a discontinuity at the device decoder.
      // The rejected frame is the newest one, so every later P-frame would
      // reference a picture the device never received; gate them until the
      // next IDR instead of streaming a broken GOP.
      dropped_.fetch_add(1, std::memory_order_relaxed);
      if (!drop_until_keyframe_.exchange(true, std::memory_order_acq_rel)) {
        local_forced_keyframe_requests_.fetch_add(1, std::memory_order_relaxed);
      }
      local_keyframe_source_.store(
          deskmate::platform::RecoveryRequestSource::QueueOverflow,
          std::memory_order_release);
      local_keyframe_pending_.store(true, std::memory_order_release);
      return;
    }
  }
  video_queue_.push_back(
      PendingVideo{std::move(annex_b), pts_us, keyframe});
  queued_video_frames_.store(video_queue_.size(), std::memory_order_release);
}

void SessionLink::submit_audio(std::vector<std::uint8_t> pcm,
                               std::uint64_t pts_us) {
  if (pcm.empty()) {
    return;
  }
  std::lock_guard lock(audio_mutex_);
  while (audio_queue_.size() >= kMaxPendingAudioFrames) {
    audio_queue_.pop_front();
  }
  audio_queue_.push_back(PendingAudio{std::move(pcm), pts_us});
  queued_audio_frames_.store(audio_queue_.size(), std::memory_order_release);
}

void SessionLink::submit_touch_bar(deskmate::protocol::ControlOpcode opcode,
                                   std::vector<std::uint8_t> body) {
  if (!deskmate::protocol::is_touch_bar_opcode(opcode)) {
    return;
  }
  std::lock_guard lock(touch_bar_mutex_);
  if (opcode == deskmate::protocol::ControlOpcode::TouchBarSpectrum) {
    for (auto& existing : touch_bar_queue_) {
      if (existing.opcode ==
          deskmate::protocol::ControlOpcode::TouchBarSpectrum) {
        existing.body = std::move(body);
        return;
      }
    }
  }
  while (touch_bar_queue_.size() >= kMaxPendingTouchBarMessages) {
    touch_bar_queue_.pop_front();
  }
  touch_bar_queue_.push_back(PendingTouchBar{opcode, std::move(body)});
}

bool SessionLink::consume_local_keyframe_request() {
  const std::uint64_t now_ns = clock_.now_ns();
  if (local_keyframe_pending_.exchange(false, std::memory_order_acq_rel)) {
    last_local_idr_request_ns_.store(now_ns, std::memory_order_release);
    return true;
  }
  if (drop_until_keyframe_.load(std::memory_order_acquire)) {
    const std::uint64_t prev_ns =
        last_local_idr_request_ns_.load(std::memory_order_acquire);
    if (prev_ns == 0 || now_ns < prev_ns ||
        (now_ns - prev_ns) >= 250'000'000ULL) {
      last_local_idr_request_ns_.store(now_ns, std::memory_order_release);
      return true;
    }
  }
  return false;
}

deskmate::platform::RecoveryRequestSource
SessionLink::local_keyframe_request_source() const {
  return local_keyframe_source_.load(std::memory_order_acquire);
}

std::vector<deskmate::protocol::InputEvent> SessionLink::take_input() {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return {};
  }
  auto events = session_->take_input_events();
  input_events_.fetch_add(events.size(), std::memory_order_relaxed);
  return events;
}

std::vector<deskmate::protocol::PenInputEvent> SessionLink::take_pen_input() {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return {};
  }
  auto events = session_->take_pen_input_events();
  input_events_.fetch_add(events.size(), std::memory_order_relaxed);
  return events;
}

void SessionLink::send_tablet_target_info(std::uint32_t width_px,
                                          std::uint32_t height_px) {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return;
  }
  deskmate::protocol::TabletTargetInfoMessage info{};
  info.target_width_px = width_px;
  info.target_height_px = height_px;
  (void)session_->send_tablet_target_info(info);
}

std::vector<deskmate::protocol::ReceivedTouchBarMessage>
SessionLink::take_touch_bar_messages() {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return {};
  }
  return session_->take_touch_bar_messages();
}

bool SessionLink::clipboard_sync_negotiated() const {
  std::lock_guard lock(session_mutex_);
  return session_ != nullptr && session_->clipboard_sync_negotiated();
}

deskmate::protocol::ClipboardSendStatus SessionLink::send_clipboard_text(
    std::string_view utf8) {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return deskmate::protocol::ClipboardSendStatus::NotStreaming;
  }
  return session_->send_clipboard_text(utf8);
}

std::vector<deskmate::protocol::ReceivedClipboardText>
SessionLink::take_clipboard_texts() {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return {};
  }
  return session_->take_clipboard_texts();
}

std::vector<deskmate::protocol::TextInputMessage>
SessionLink::take_text_input_messages() {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return {};
  }
  auto msgs = session_->take_text_input_messages();
  if (transport_ != nullptr && transport_->is_lan_silenced()) {
    return {};
  }
  return msgs;
}

std::vector<deskmate::protocol::OrderedHostInputItem>
SessionLink::take_ordered_input_and_text() {
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return {};
  }
  auto items = session_->take_ordered_input_and_text();
  if (transport_ != nullptr && transport_->is_lan_silenced()) {
    return {};
  }
  std::uint64_t input_count = 0;
  for (const auto& item : items) {
    if (!item.is_text) {
      ++input_count;
    }
  }
  if (input_count > 0) {
    input_events_.fetch_add(input_count, std::memory_order_relaxed);
  }
  return items;
}

std::uint32_t SessionLink::take_keyframe_request() {
  std::uint32_t active_id = 0;
  {
    std::lock_guard lock(session_mutex_);
    if (session_ == nullptr) {
      requested_idr_.store(0, std::memory_order_release);
      last_idr_request_ns_.store(0, std::memory_order_release);
      last_config_first_frame_id_ = 0U;
      return 0U;
    }
    observe_config_first_frame_locked();
    if (const auto& request = session_->pending_idr_request();
        request.has_value()) {
      active_id = request->recovery_id;
    } else if (session_->state() ==
               deskmate::protocol::SessionState::Reconfiguring) {
      if (const auto& reconf = session_->reconfiguration();
          reconf.has_value() &&
          reconf->phase ==
              deskmate::protocol::ReconfigurationPhase::AwaitingFirstIdr) {
        active_id = reconf->config_id;
      }
    }
  }
  if (active_id == 0U) {
    // The core drops the request once the recovery keyframe starts sending;
    // re-arm so the next request is reported even if its id repeats.
    requested_idr_.store(0, std::memory_order_release);
    last_idr_request_ns_.store(0, std::memory_order_release);
    return 0U;
  }
  // Report each recovery id immediately on arrival and retry every 250 ms
  // while still pending so one lost/dropped IDR never wedges the stream.
  const std::uint64_t now_ns = clock_.now_ns();
  const std::uint32_t prev_id = requested_idr_.load(std::memory_order_acquire);
  const std::uint64_t prev_ns =
      last_idr_request_ns_.load(std::memory_order_acquire);
  if (prev_id != active_id || now_ns < prev_ns ||
      (now_ns - prev_ns) >= 250'000'000ULL) {
    requested_idr_.store(active_id, std::memory_order_release);
    last_idr_request_ns_.store(now_ns, std::memory_order_release);
    return active_id;
  }
  return 0U;
}

void SessionLink::pump() {
  auto local_transport = snapshot_transport();
  if (local_transport == nullptr) {
    return;
  }
  const bool transport_ok = local_transport->alive();
  std::deque<PendingTouchBar> touch_bar_batch;
  if (transport_ok) {
    std::lock_guard lock(touch_bar_mutex_);
    touch_bar_batch.swap(touch_bar_queue_);
  }
  std::deque<PendingAudio> audio_batch;
  if (transport_ok) {
    std::lock_guard lock(audio_mutex_);
    audio_batch.swap(audio_queue_);
    queued_audio_frames_.store(0, std::memory_order_release);
  }
  // Drain queued frames into the scheduler in one batch (just like Bridge.cpp)
  // so high-refresh-rate capture never falls behind a single-frame-per-wake cap.
  std::deque<PendingVideo> batch;
  if (transport_ok) {
    std::lock_guard lock(video_mutex_);
    batch.swap(video_queue_);
    queued_video_frames_.store(0, std::memory_order_release);
  }
  std::lock_guard lock(session_mutex_);
  if (session_ == nullptr) {
    return;
  }
  for (const auto& tb : touch_bar_batch) {
    (void)session_->send_touch_bar_message(tb.opcode, tb.body);
  }
  auto* lan_udp = local_transport->lan_udp_sender();
  const bool use_udp_audio =
      lan_udp != nullptr && lan_udp->udp_audio_active();
  const std::uint64_t audio_now_ns =
      (use_udp_audio && !audio_batch.empty()) ? clock_.now_ns() : 0ULL;
  bool queued_tcp_audio = false;
  for (const auto& audio : audio_batch) {
    deskmate::protocol::AudioFrame frame;
    frame.codec = deskmate::protocol::AudioCodec::PcmS16Le;
    frame.channels = deskmate::protocol::kDefaultAudioChannels;
    frame.sample_rate_hz = deskmate::protocol::kDefaultAudioSampleRateHz;
    frame.data = audio.pcm;
    if (use_udp_audio &&
        lan_udp->send_audio_frame(frame, audio.pts_us, audio_now_ns)) {
      continue;
    }
    (void)session_->send_audio_frame(frame, audio.pts_us);
    queued_tcp_audio = true;
  }
  auto* enc_tx = dynamic_cast<EncryptedTxTransport*>(local_transport.get());
  const bool has_priority_tx = queued_tcp_audio || !touch_bar_batch.empty();
  // Flush queued audio and Touch Bar messages ahead of the video loop so
  // LAN UDP RS-FEC encoding / pacing or video submission never delays audio.
  if (has_priority_tx) {
    session_->pump();
  }
  if (enc_tx != nullptr && enc_tx->has_pending_encrypted_tx()) {
    const auto flush_status = enc_tx->flush_pending_encrypted_tx();
    if ((flush_status == deskmate::protocol::IoStatus::Closed ||
         flush_status == deskmate::protocol::IoStatus::Error) &&
        !session_->is_terminal()) {
      session_->pump();
    }
  }
  const std::uint64_t now_ns = clock_.now_ns();
  if (!session_->is_terminal()) {
    if (lan_udp != nullptr) {
      (void)lan_udp->pump_bind_packets(now_ns);
    }
    const bool lan_silenced = local_transport->is_lan_silenced();
    for (const auto& frame : batch) {
      if (lan_silenced) {
        continue;
      }
      if (!frame.keyframe &&
          drop_until_keyframe_.load(std::memory_order_acquire)) {
        dropped_.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
      bool sent_via_lan_udp = false;
      bool lan_fallback_attempted = false;
      if (lan_udp != nullptr) {
        const auto& active_stream = session_->active_video_stream();
        const auto pending_idr = session_->pending_idr_request();
        const auto before_metrics = lan_udp->metrics();
        const bool target_udp_ready =
            before_metrics.udp_bound && !before_metrics.fallback_tcp;
        const bool stream_ready_for_udp =
            session_->state() == deskmate::protocol::SessionState::Streaming &&
            active_stream.has_value() && session_->pending_video_bytes() == 0 &&
            before_metrics.diag_video_stream_id != 0 &&
            active_stream->video_stream_id ==
                before_metrics.diag_video_stream_id;
        // Pure-UDP recovery IDR fast path (aligned with macOS Host): when UDP
        // is bound and healthy, drop P-frames while awaiting recovery IDR to
        // avoid TCP fallback stalls and deliver the recovery IDR directly over
        // UDP+FEC.
        if (pending_idr.has_value() && target_udp_ready &&
            stream_ready_for_udp) {
          if (!frame.keyframe) {
            idr_wait_rejects_.fetch_add(1, std::memory_order_relaxed);
            local_keyframe_source_.store(
                deskmate::platform::RecoveryRequestSource::PeerRequest,
                std::memory_order_release);
            local_keyframe_pending_.store(true, std::memory_order_release);
            continue;
          }
          const auto recovery_outcome = lan_udp->send_video_frame(
              frame.bytes, frame.pts_us, /*is_keyframe=*/true,
              /*is_recovery_idr=*/true, now_ns);
          if (recovery_outcome ==
              deskmate::platform::LanVideoSendOutcome::UdpSent) {
            (void)session_->acknowledge_external_recovery_idr(
                pending_idr->recovery_id);
            sent_via_lan_udp = true;
            sent_.fetch_add(1, std::memory_order_relaxed);
            drop_until_keyframe_.store(false, std::memory_order_release);
            last_local_idr_request_ns_.store(0, std::memory_order_release);
          } else {
            lan_fallback_attempted = true;
          }
        } else {
          const auto outcome = lan_udp->try_send_session_frame(
              *session_, frame.bytes, frame.pts_us, frame.keyframe, now_ns);
          if (outcome == deskmate::platform::LanVideoSendOutcome::UdpSent) {
            sent_via_lan_udp = true;
            sent_.fetch_add(1, std::memory_order_relaxed);
            if (frame.keyframe) {
              drop_until_keyframe_.store(false, std::memory_order_release);
              last_local_idr_request_ns_.store(0, std::memory_order_release);
            }
          } else {
            lan_fallback_attempted = true;
          }
        }
      }
      if (!sent_via_lan_udp) {
        const auto status = session_->send_video_frame(
            frame.bytes, frame.pts_us, frame.keyframe);
        if (lan_fallback_attempted && lan_udp != nullptr) {
          lan_udp->record_tcp_fallback_queued(
              status == deskmate::protocol::VideoSendStatus::Sent);
        }
        if (status == deskmate::protocol::VideoSendStatus::Sent) {
          sent_.fetch_add(1, std::memory_order_relaxed);
          if (frame.keyframe) {
            drop_until_keyframe_.store(false, std::memory_order_release);
            last_local_idr_request_ns_.store(0, std::memory_order_release);
          }
        } else if (status == deskmate::protocol::VideoSendStatus::IdrRequired) {
          idr_wait_rejects_.fetch_add(1, std::memory_order_relaxed);
        } else if (status != deskmate::protocol::VideoSendStatus::NotStreaming &&
                   status != deskmate::protocol::VideoSendStatus::Paused) {
          dropped_.fetch_add(1, std::memory_order_relaxed);
          if (!drop_until_keyframe_.exchange(true, std::memory_order_acq_rel)) {
            local_forced_keyframe_requests_.fetch_add(
                1, std::memory_order_relaxed);
          }
          local_keyframe_source_.store(
              deskmate::platform::RecoveryRequestSource::QueueOverflow,
              std::memory_order_release);
          local_keyframe_pending_.store(true, std::memory_order_release);
        }
      }
    }
    session_->pump();
  }
  if (enc_tx != nullptr && enc_tx->has_pending_encrypted_tx()) {
    const auto flush_status = enc_tx->flush_pending_encrypted_tx();
    if ((flush_status == deskmate::protocol::IoStatus::Closed ||
         flush_status == deskmate::protocol::IoStatus::Error) &&
        !session_->is_terminal()) {
      session_->pump();
    }
  }
  if (local_transport->is_lan_silenced()) {
    (void)session_->take_ordered_input_and_text();
    (void)session_->take_pen_input_events();
  }
  observe_config_first_frame_locked();
  if (lan_udp != nullptr) {
    if (local_transport->is_usb_ip_transport()) {
      const std::uint16_t req_mbps =
          session_->stream_quality().max_bitrate_mbps;
      constexpr std::uint32_t kUsbIpCapKbps = 120'000U;
      lan_udp->set_max_bitrate_kbps(
          req_mbps == 0
              ? kUsbIpCapKbps
              : std::min(kUsbIpCapKbps,
                         static_cast<std::uint32_t>(req_mbps) * 1000U));
    } else {
      lan_udp->set_stream_bitrate_limit_mbps(
          session_->stream_quality().max_bitrate_mbps);
    }
    const auto lan_cfgs = session_->take_lan_video_config_messages();
    for (const auto& cfg : lan_cfgs) {
      const auto ack = lan_udp->handle_video_config(cfg, now_ns);
      if (session_->send_lan_video_config(ack) !=
          deskmate::protocol::SessionCommandStatus::Ok) {
        lan_udp->record_config_ack_send_failed();
      }
    }
    const auto feedbacks = session_->take_lan_transport_feedback_messages();
    for (const auto& fb : feedbacks) {
      (void)lan_udp->on_transport_feedback(fb);
    }
  }
  const std::size_t pending_bytes = session_->pending_video_bytes();
  pending_video_bytes_.store(pending_bytes, std::memory_order_relaxed);
  scheduler_congested_.store(pending_bytes >= kSchedulerCongestedPendingBytes,
                             std::memory_order_relaxed);
}

void SessionLink::stop() {
  {
    std::lock_guard lock(touch_bar_mutex_);
    touch_bar_queue_.clear();
  }
  {
    std::lock_guard lock(audio_mutex_);
    audio_queue_.clear();
    queued_audio_frames_.store(0, std::memory_order_release);
  }
  {
    std::lock_guard lock(video_mutex_);
    video_queue_.clear();
    queued_video_frames_.store(0, std::memory_order_release);
  }
  scheduler_congested_.store(false, std::memory_order_release);
  pending_video_bytes_.store(0, std::memory_order_release);
  std::lock_guard lock(session_mutex_);
  if (session_ != nullptr) {
    session_->stop();
  }
}

bool SessionLink::is_lan() const {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr && local_transport->is_lan_transport();
}

bool SessionLink::is_usb_ip() const {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr && local_transport->is_usb_ip_transport();
}

deskmate::platform::LanLinkMetrics SessionLink::lan_metrics() const {
  auto local_transport = snapshot_transport();
  if (local_transport != nullptr) {
    return local_transport->lan_metrics();
  }
  return {};
}

void SessionLink::set_lan_silenced(bool silenced) {
  std::lock_guard lock(session_mutex_);
  if (transport_ != nullptr) {
    const bool changed = (transport_->is_lan_silenced() != silenced);
    transport_->set_lan_silenced(silenced);
    if (changed) {
      lan_silence_generation_.fetch_add(1, std::memory_order_acq_rel);
    }
  }
  if (silenced && session_ != nullptr) {
    (void)session_->take_ordered_input_and_text();
    (void)session_->take_pen_input_events();
  }
}

std::uint64_t SessionLink::lan_silence_generation() const {
  return lan_silence_generation_.load(std::memory_order_acquire);
}

bool SessionLink::is_lan_silenced() const {
  auto local_transport = snapshot_transport();
  return local_transport != nullptr && local_transport->is_lan_silenced();
}

void SessionLink::close_transport() {
  std::shared_ptr<LinkTransport> local_transport;
  {
    std::lock_guard lock(session_mutex_);
    session_.reset();
    local_transport = std::move(transport_);
  }
  if (local_transport != nullptr) {
    local_transport->set_rx_callback({});
    local_transport->cancel();
    local_transport.reset();
  }
}

LinkManager::LinkManager(LinkFactory& factory) : factory_(factory) {}

std::uint64_t LinkManager::add(std::unique_ptr<LinkTransport> transport,
                               deskmate::platform::AoaIdentity identity) {
  std::lock_guard lock(mutex_);
  const std::uint64_t id = next_id_++;
  auto link = factory_.attach(std::move(transport), std::move(identity), id);
  if (link == nullptr) {
    return 0;
  }
  links_.emplace(id, std::move(link));
  return id;
}

void LinkManager::pump_all() {
  std::vector<std::shared_ptr<LinkSession>> links;
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, link] : links_) {
      (void)id;
      links.push_back(link);
    }
  }
  for (auto& link : links) {
    link->pump();
  }
}

void LinkManager::submit_video_to_all(std::vector<std::uint8_t> annex_b,
                                      std::uint64_t pts_us, bool keyframe) {
  std::vector<std::shared_ptr<LinkSession>> links;
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, link] : links_) {
      (void)id;
      links.push_back(link);
    }
  }
  for (auto& link : links) {
    link->submit_video(annex_b, pts_us, keyframe);
  }
}

std::vector<std::pair<std::uint64_t, deskmate::protocol::InputEvent>>
LinkManager::drain_input() {
  std::vector<std::shared_ptr<LinkSession>> links;
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, link] : links_) {
      (void)id;
      links.push_back(link);
    }
  }
  std::vector<std::pair<std::uint64_t, deskmate::protocol::InputEvent>> out;
  for (auto& link : links) {
    for (const auto& event : link->take_input()) {
      out.emplace_back(link->id(), event);
    }
  }
  return out;
}

void LinkManager::disconnect(std::uint64_t link_id) {
  std::shared_ptr<LinkSession> link;
  {
    std::lock_guard lock(mutex_);
    const auto found = links_.find(link_id);
    if (found == links_.end()) {
      return;
    }
    link = found->second;
    links_.erase(found);
  }
  link->stop();
}

void LinkManager::stop_all() {
  std::vector<std::shared_ptr<LinkSession>> links;
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, link] : links_) {
      (void)id;
      links.push_back(link);
    }
    links_.clear();
  }
  for (auto& link : links) {
    link->stop();
  }
}

std::vector<std::uint64_t> LinkManager::live_ids() const {
  std::lock_guard lock(mutex_);
  std::vector<std::uint64_t> ids;
  ids.reserve(links_.size());
  for (const auto& [id, link] : links_) {
    if (link->state() != deskmate::protocol::SessionState::Failed &&
        link->state() != deskmate::protocol::SessionState::Stopped) {
      ids.push_back(id);
    }
  }
  return ids;
}

std::size_t LinkManager::size() const {
  std::lock_guard lock(mutex_);
  return links_.size();
}

std::vector<std::shared_ptr<LinkSession>> LinkManager::snapshot() const {
  std::lock_guard lock(mutex_);
  std::vector<std::shared_ptr<LinkSession>> links;
  links.reserve(links_.size());
  for (const auto& [id, link] : links_) {
    (void)id;
    links.push_back(link);
  }
  return links;
}

std::shared_ptr<LinkSession> LinkManager::find(std::uint64_t link_id) const {
  std::lock_guard lock(mutex_);
  const auto found = links_.find(link_id);
  return found == links_.end() ? nullptr : found->second;
}

}  // namespace deskmate::windows
