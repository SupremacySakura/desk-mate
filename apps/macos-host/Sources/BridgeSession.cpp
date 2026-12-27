#include "BridgeInternal.hpp"

#ifdef __APPLE__
#include <pthread/qos.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <optional>
#include <poll.h>
#include <sstream>
#include <unistd.h>

DeviceLink::~DeviceLink() {
  for (int i = 0; i < 2; ++i) {
    if (lan_wake_pipe[i] >= 0) {
      ::close(lan_wake_pipe[i]);
      lan_wake_pipe[i] = -1;
    }
  }
}

void DeviceLink::init_lan_wake_pipe() noexcept {
  if (lan_wake_pipe[0] >= 0 || lan_wake_pipe[1] >= 0) {
    return;
  }
  int fds[2] = {-1, -1};
  if (::pipe(fds) != 0) {
    return;
  }
  for (int i = 0; i < 2; ++i) {
    const int flags = ::fcntl(fds[i], F_GETFL, 0);
    if (flags >= 0) {
      ::fcntl(fds[i], F_SETFL, flags | O_NONBLOCK);
    }
    const int fd_flags = ::fcntl(fds[i], F_GETFD, 0);
    if (fd_flags >= 0) {
      ::fcntl(fds[i], F_SETFD, fd_flags | FD_CLOEXEC);
    }
  }
  lan_wake_pipe[0] = fds[0];
  lan_wake_pipe[1] = fds[1];
}

void DeviceLink::notify_wake(bool all) noexcept {
  if (all) {
    wake_cv.notify_all();
  } else {
    wake_cv.notify_one();
  }
  const int write_fd = lan_wake_pipe[1];
  if (write_fd >= 0) {
    const unsigned char byte = 1;
    ssize_t rc;
    do {
      rc = ::write(write_fd, &byte, 1);
    } while (rc < 0 && errno == EINTR);
  }
}

void DeviceLink::log(const std::string &message) {
  if (bridge != nullptr) {
    bridge->log(message);
  }
}

namespace deskmate::macos_bridge {

std::uint32_t random_nonzero_u32() {
  std::uint32_t value = 0;
  while (value == 0) {
    arc4random_buf(&value, sizeof(value));
  }
  return value;
}

std::string state_name(deskmate::protocol::SessionState state) {
  return std::string(deskmate::protocol::session_state_name(state));
}

std::string json_escape(const std::string &value) {
  std::string out;
  out.reserve(value.size() + 8);
  for (const char character : value) {
    switch (character) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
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
        if (static_cast<unsigned char>(character) < 0x20) {
          char buffer[8] = {};
          std::snprintf(buffer, sizeof(buffer), "\\u%04x",
                        static_cast<unsigned char>(character));
          out += buffer;
        } else {
          out += character;
        }
        break;
    }
  }
  return out;
}

std::vector<std::shared_ptr<DeviceLink>> snapshot_links(DMBridge *bridge) {
  std::vector<std::shared_ptr<DeviceLink>> out;
  if (bridge == nullptr) {
    return out;
  }
  std::lock_guard lock(bridge->links_mutex);
  out.reserve(bridge->links.size());
  for (const auto &pair : bridge->links) {
    out.push_back(pair.second);
  }
  std::sort(out.begin(), out.end(),
            [](const std::shared_ptr<DeviceLink> &a,
               const std::shared_ptr<DeviceLink> &b) {
              return a->link_id < b->link_id;
            });
  return out;
}

std::shared_ptr<DeviceLink> find_link(DMBridge *bridge, std::uint64_t link_id) {
  if (bridge == nullptr || link_id == 0) {
    return nullptr;
  }
  std::lock_guard lock(bridge->links_mutex);
  auto it = bridge->links.find(link_id);
  return it != bridge->links.end() ? it->second : nullptr;
}

std::shared_ptr<DeviceLink> first_link(DMBridge *bridge) {
  if (bridge == nullptr) {
    return nullptr;
  }
  std::lock_guard lock(bridge->links_mutex);
  std::shared_ptr<DeviceLink> best;
  for (const auto &pair : bridge->links) {
    if (best == nullptr || pair.first < best->link_id) {
      best = pair.second;
    }
  }
  return best;
}

void dispatch_intent(DMBridge *bridge, std::uint64_t link_id, int32_t capture,
                     int32_t input) {
  if (bridge == nullptr) {
    return;
  }
  if (bridge->link_intent_callback != nullptr) {
    bridge->link_intent_callback(link_id, capture, input,
                                 bridge->link_intent_context);
  } else if (bridge->intent_callback != nullptr) {
    bridge->intent_callback(capture, input, bridge->intent_context);
  }
}

void publish_authoritative_link_intent(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &link,
    bool force_disable) {
  if (bridge == nullptr || link == nullptr) {
    return;
  }
  // Lock order invariant: intent_dispatch_mutex -> lan_mutex -> session_mutex.
  // All intent callbacks for a given link are strictly serialized here so an
  // older silence can never be delivered after a newer resume.
  std::lock_guard intent_lock(link->intent_dispatch_mutex);
  int32_t want_cap = 0;
  int32_t want_inp = 0;
  std::uint64_t gen = 0;
  {
    std::lock_guard lan_lock(bridge->lan_mutex);
    const bool silenced =
        force_disable || link->is_link_silenced();
    gen = link->arbiter_generation.load(std::memory_order_acquire);
    std::lock_guard session_lock(link->session_mutex);
    if (!silenced && link->session != nullptr && !link->session->is_terminal()) {
      want_cap = link->session->capture_encoding_intent() ? 1 : 0;
      want_inp = link->session->input_injection_intent() ? 1 : 0;
    } else {
      want_cap = 0;
      want_inp = 0;
    }
  }
  const int32_t prev_cap =
      link->last_dispatched_capture_intent.load(std::memory_order_acquire);
  const int32_t prev_inp =
      link->last_dispatched_input_intent.load(std::memory_order_acquire);
  if (link->has_dispatched_intent && prev_cap == want_cap &&
      prev_inp == want_inp && link->last_dispatched_intent_gen == gen) {
    return;
  }
  link->has_dispatched_intent = true;
  link->last_dispatched_intent_gen = gen;
  link->last_dispatched_capture_intent.store(want_cap,
                                             std::memory_order_release);
  link->last_dispatched_input_intent.store(want_inp, std::memory_order_release);
  dispatch_intent(bridge, link->link_id, want_cap, want_inp);
}

void dispatch_input(DMBridge *bridge, std::uint64_t link_id) {
  if (bridge == nullptr) {
    return;
  }
  if (bridge->link_input_callback != nullptr) {
    bridge->link_input_callback(link_id, bridge->link_input_context);
  } else if (bridge->input_callback != nullptr) {
    bridge->input_callback(bridge->input_context);
  }
}

void dispatch_clipboard(DMBridge *bridge, std::uint64_t link_id,
                        const std::string &text) {
  if (bridge == nullptr || bridge->link_clipboard_callback == nullptr ||
      text.empty()) {
    return;
  }
  bridge->link_clipboard_callback(link_id, text.c_str(), text.size(),
                                  bridge->link_clipboard_context);
}

void dispatch_text_input(DMBridge *bridge, std::uint64_t link_id,
                         const std::string &text, std::uint64_t arbiter_gen) {
  if (bridge == nullptr || bridge->link_text_input_callback == nullptr ||
      text.empty()) {
    return;
  }
  bridge->link_text_input_callback(link_id, text.c_str(), text.size(),
                                   arbiter_gen,
                                   bridge->link_text_input_context);
}

bool gate_and_dispatch_text_inputs(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &link,
    const std::vector<deskmate::protocol::TextInputMessage> &batch,
    bool silenced_before_pump, std::uint64_t gen_before_pump) {
  if (bridge == nullptr || link == nullptr || batch.empty()) {
    return false;
  }
  std::uint64_t dispatch_gen = 0;
  {
    std::lock_guard lan_lock(bridge->lan_mutex);
    const bool link_silenced = link->is_link_silenced();
    const std::uint64_t current_gen =
        link->arbiter_generation.load(std::memory_order_acquire);
    const bool valid_gen =
        (!silenced_before_pump && !link_silenced &&
         current_gen == gen_before_pump);
    if (!valid_gen) {
      return false;
    }
    dispatch_gen = gen_before_pump;
  }
  for (const auto &msg : batch) {
    dispatch_text_input(bridge, link->link_id, msg.text, dispatch_gen);
  }
  return true;
}

bool request_bridge_keyframe(const std::shared_ptr<DeviceLink> &link,
                             std::uint64_t now_ns,
                             std::uint64_t min_interval_ns) {
  if (link == nullptr) {
    return false;
  }
  if (min_interval_ns > 0) {
    std::uint64_t prev_ns =
        link->last_force_keyframe_ns.load(std::memory_order_acquire);
    while (true) {
      if (prev_ns != 0 && now_ns >= prev_ns &&
          (now_ns - prev_ns) < min_interval_ns) {
        return false;
      }
      if (link->last_force_keyframe_ns.compare_exchange_weak(
              prev_ns, now_ns == 0 ? 1ULL : now_ns,
              std::memory_order_acq_rel, std::memory_order_acquire)) {
        break;
      }
    }
  } else {
    link->last_force_keyframe_ns.store(now_ns == 0 ? 1ULL : now_ns,
                                       std::memory_order_release);
  }
  std::uint32_t seq =
      link->force_keyframe_seq.fetch_add(1, std::memory_order_relaxed) + 1U;
  if (seq == 0) {
    seq = 1U;
  }
  link->force_keyframe_pending.store(true, std::memory_order_release);
  link->needs_keyframe.store(true, std::memory_order_release);
  link->keyframe_request_id.store(0x80000000U | (seq & 0x3FFFFFFFU),
                                  std::memory_order_release);
  link->notify_wake();
  return true;
}

void signal_link_tx_wakeup(const std::shared_ptr<DeviceLink> &link) {
  if (link == nullptr) {
    return;
  }
  {
    std::lock_guard vlock(link->video_mutex);
    link->tx_wakeup = true;
  }
  link->notify_wake();
}

bool should_backoff_lan_tcp_write(bool has_pending_output,
                                  std::uint64_t before_tx_bytes,
                                  std::uint64_t after_tx_bytes,
                                  std::uint64_t before_rx_bytes,
                                  std::uint64_t after_rx_bytes,
                                  bool made_progress) noexcept {
  return has_pending_output && after_tx_bytes == before_tx_bytes &&
         after_rx_bytes == before_rx_bytes && !made_progress;
}

void recreate_link_io(const std::shared_ptr<DeviceLink> &link) {
  {
    std::lock_guard lock(link->session_mutex);
    link->session.reset();
  }
  link->io.reset();
  std::weak_ptr<DeviceLink> weak_link = link;
  link->io = std::make_unique<UsbByteIo>(
      link->handle, link->endpoint_in, link->endpoint_out, &link->rx_bytes,
      &link->tx_bytes, &link->bulk_errors, &link->perf_write_timeouts,
      &link->perf_write_timeout_bytes,
      [weak_link] {
        if (auto locked = weak_link.lock()) {
          {
            std::lock_guard lock(locked->video_mutex);
            locked->rx_wakeup = true;
          }
          locked->notify_wake();
        }
      },
      link->bridge->context);
}

void start_session(const std::shared_ptr<DeviceLink> &link) {
  DMBridge *bridge = link->bridge;
  deskmate::protocol::HostSessionConfig session_config;
  session_config.video_stream_id = random_nonzero_u32();
  /* A fresh config id per session: reusing 1 makes a stale device session
     answer with the previous attempt's StreamReady/StreamCommitted. Keep bit 30
     clear so subsequent live reconfigurations can increment monotonically. */
  session_config.initial_config_id = (random_nonzero_u32() & 0x3FFFFFFFU) | 1U;
  session_config.limits.stage_timeout_ns = kHandshakeStageTimeoutNs;
  session_config.scheduler.max_video_urbs = kHostSchedulerMaxVideoUrbs;
  session_config.scheduler.max_pending_video_bytes =
      kHostSchedulerMaxPendingVideoBytes;
  session_config.scheduler.max_oldest_unsent_frame_age_ns =
      kHostSchedulerMaxUnsentFrameAgeNs;
  if (bridge->perf_trace) {
    const char *frame_age_ms = std::getenv("DESKMATE_PERF_FRAME_AGE_MS");
    if (frame_age_ms != nullptr) {
      const long parsed = std::strtol(frame_age_ms, nullptr, 10);
      if (parsed > 0) {
        session_config.scheduler.max_oldest_unsent_frame_age_ns =
            static_cast<std::uint64_t>(parsed) * 1'000'000ULL;
      }
    }
    std::fprintf(stderr, "[DEBUG-dm-fps] link=%llu frame_age_limit_ns=%llu\n",
                 static_cast<unsigned long long>(link->link_id),
                 static_cast<unsigned long long>(
                     session_config.scheduler.max_oldest_unsent_frame_age_ns));
  }
  session_config.limits.video_fragment_payload = kVideoFragmentPayload;
  const bool allow_hdr10_p010 = (bridge->config.prefer_hevc != 0 &&
                                 bridge->config.supports_hdr10_p010 != 0);
  if (bridge->config.prefer_hevc != 0) {
    session_config.capabilities.encoders = {
        deskmate::protocol::VideoEncoder::Hevc,
        deskmate::protocol::VideoEncoder::H264};
  } else {
    session_config.capabilities.encoders = {
        deskmate::protocol::VideoEncoder::H264};
  }
  if (allow_hdr10_p010) {
    session_config.capabilities.pixel_formats = {
        deskmate::protocol::PixelFormat::P010,
        deskmate::protocol::PixelFormat::Nv12};
  } else {
    session_config.capabilities.pixel_formats = {
        deskmate::protocol::PixelFormat::Nv12};
  }
  const auto width = static_cast<std::uint16_t>(bridge->config.width);
  const auto height = static_cast<std::uint16_t>(bridge->config.height);
  const auto target_hz = static_cast<std::uint16_t>(
      bridge->config.refresh_hz > 0 ? bridge->config.refresh_hz : 144);
  const double target_fps = deskmate::protocol::decode_refresh_hz(target_hz);
  session_config.capabilities.resolutions.push_back(
      deskmate::protocol::DisplayResolution{width, height, target_hz});
  if (target_fps > 120.5) {
    session_config.capabilities.resolutions.push_back(
        deskmate::protocol::DisplayResolution{width, height, 120});
  }
  if (target_fps > 90.5) {
    session_config.capabilities.resolutions.push_back(
        deskmate::protocol::DisplayResolution{width, height, 90});
  }
  if (target_fps > 60.5) {
    session_config.capabilities.resolutions.push_back(
        deskmate::protocol::DisplayResolution{width, height, 60});
  }

  session_config.accept_device_resolution =
      bridge->auto_match_resolution.load();
  {
    std::lock_guard lock(bridge->host_identity_mutex);
    session_config.host_capabilities = bridge->host_capabilities;
  }
  if (allow_hdr10_p010) {
    session_config.host_capabilities.input_capabilities |=
        deskmate::protocol::kInputCapHdr10;
  } else {
    session_config.host_capabilities.input_capabilities &=
        static_cast<std::uint16_t>(~deskmate::protocol::kInputCapHdr10);
  }
  auto *active_io = link->active_byte_io();
  if (active_io == nullptr) {
    return;
  }
  auto session = std::make_unique<deskmate::protocol::HostSession>(
      *active_io, *link->clock, session_config, link->boundary.get());
  session->set_mirror_available(bridge->mirror_available.load());
  session->start();
  {
    std::lock_guard video_lock(link->video_mutex);
    link->video_queue.clear();
    link->audio_queue.clear();
  }
  std::lock_guard lock(link->session_mutex);
  link->negotiated_width.store(0);
  link->negotiated_height.store(0);
  link->negotiated_refresh_hz.store(0);
  link->negotiated_codec.store(0);
  link->negotiated_pixel_format.store(0);
  {
    std::lock_guard snap_lock(link->snapshot_mutex);
    link->cached_color_profile_mode = 0;
    link->cached_dynamic_range_mode = 0;
    link->cached_color_profile_revision = 0;
  }
  link->max_supported_refresh_hz.store(0);
  link->cached_readiness_stage.store(0, std::memory_order_relaxed);
  link->cached_surface_generation.store(0, std::memory_order_relaxed);
  link->cached_peer_protocol_caps.store(0, std::memory_order_relaxed);
  link->cached_peer_is_legacy.store(false, std::memory_order_relaxed);
  link->next_config_id = session_config.initial_config_id;
  link->keyframe_request_id.store(0);
  link->needs_keyframe.store(false);
  link->pending_capture_intent = -1;
  link->pending_input_intent = -1;
  link->session_generation.store(
      bridge->next_session_generation.fetch_add(1, std::memory_order_relaxed),
      std::memory_order_relaxed);
  link->config_first_frame_requests.store(0, std::memory_order_relaxed);
  link->last_config_first_frame_id = 0;
  {
    std::lock_guard diag_lock(link->idr_diag_mutex);
    link->idr_recovery_stats = session->recovery_stats();
  }
  link->scheduler_video_frames_enqueued.store(0, std::memory_order_relaxed);
  link->scheduler_video_frames_submitted.store(0, std::memory_order_relaxed);
  link->scheduler_video_frames_completed.store(0, std::memory_order_relaxed);
  link->scheduler_video_frames_failed.store(0, std::memory_order_relaxed);
  link->scheduler_video_frames_dropped.store(0, std::memory_order_relaxed);
  link->scheduler_video_bytes_enqueued.store(0, std::memory_order_relaxed);
  link->scheduler_video_bytes_submitted.store(0, std::memory_order_relaxed);
  link->scheduler_video_bytes_completed.store(0, std::memory_order_relaxed);
  link->scheduler_video_bytes_partial.store(0, std::memory_order_relaxed);
  {
    std::lock_guard perf_lock(link->performance_window_mutex);
    const std::uint64_t now_ns =
        link->clock != nullptr ? link->clock->now_ns() : 0;
    // Most link counters are persistent across USB session restarts. Rebase
    // rather than zero so a new generation never inherits or drops historical
    // cumulative totals, while its delta window begins empty.
    link->send_window.rebase(
        link->frames_sent.load(std::memory_order_relaxed), now_ns);
    link->lan_udp_frames_window.rebase(
        link->lan_udp_frames_sent.load(std::memory_order_relaxed), now_ns);
    link->tcp_frames_written_window.rebase(0, now_ns);
    link->usb_submit_accepted_window.rebase(0, now_ns);
    link->scheduler_enqueued_window.rebase(0, now_ns);
    link->lan_udp_bytes_window.rebase(
        link->lan_udp_bytes_sent.load(std::memory_order_relaxed), now_ns);
    link->lan_tcp_bytes_window.rebase(
        link->is_lan_link ? link->tx_bytes.load(std::memory_order_relaxed) : 0U,
        now_ns);
    link->lan_fec_window.rebase(
        link->lan_fec_recovered_frames.load(std::memory_order_relaxed), now_ns);
    link->lan_unrecoverable_window.rebase(
        link->lan_unrecoverable_frames.load(std::memory_order_relaxed), now_ns);
    link->idr_reject_window.rebase(
        link->perf_idr_wait.load(std::memory_order_relaxed), now_ns);
  }
  link->session = std::move(session);
}

void wait_stop_or_link(const std::shared_ptr<DeviceLink> &link,
                       std::chrono::milliseconds duration) {
  std::unique_lock video_lock(link->video_mutex);
  link->wake_cv.wait_for(video_lock, duration, [&link] {
    return link->stop_requested.load() || link->disconnect_requested.load() ||
           link->bridge->stop_requested.load();
  });
}

void teardown_link(const std::shared_ptr<DeviceLink> &link) {
  {
    std::lock_guard lock(link->session_mutex);
    link->needs_keyframe.store(false);
    link->keyframe_request_id.store(0);
    link->negotiated_width.store(0);
    link->negotiated_height.store(0);
    link->negotiated_refresh_hz.store(0);
    link->negotiated_codec.store(0);
    link->negotiated_pixel_format.store(0);
    {
      std::lock_guard snap_lock(link->snapshot_mutex);
      link->cached_color_profile_mode = 0;
      link->cached_dynamic_range_mode = 0;
      link->cached_color_profile_revision = 0;
    }
    link->max_supported_refresh_hz.store(0);
    link->pending_capture_intent = -1;
    link->pending_input_intent = -1;
    link->mic_enabled.store(false, std::memory_order_release);
    link->mic_muted.store(false, std::memory_order_release);
    link->mic_permission_denied.store(false, std::memory_order_release);
    link->mic_rms_level.store(0.0F, std::memory_order_release);
    link->mic_last_frame_ns.store(0ULL, std::memory_order_release);
    link->session.reset();
  }
  clear_mic_owner_if_matches(link->bridge, link->link_id);
  publish_authoritative_link_intent(link->bridge, link,
                                    /*force_disable=*/true);
  {
    std::lock_guard lock(link->input_mutex);
    link->pending_inputs.clear();
    link->pending_pen_inputs.clear();
  }
  {
    std::lock_guard lock(link->touch_bar_mutex);
    link->pending_touch_bar_tx.clear();
    link->pending_touch_bar_rx.clear();
  }
  {
    std::lock_guard lock(link->video_mutex);
    link->video_queue.clear();
    link->audio_queue.clear();
  }
  {
    std::lock_guard lock(link->snapshot_mutex);
    link->cached_state = "idle";
    link->cached_negotiated = "none";
    link->cached_client_platform = "unknown";
    link->cached_input_enabled = false;
    link->cached_clipboard_sync_negotiated = false;
    link->active_device_valid = false;
    link->active_bus = 0;
    link->active_address = 0;
    link->active_device = {};
  }
  if (link->is_lan_link) {
    notify_arbiter_lan_disconnected(link->bridge, link);
  } else {
    notify_arbiter_usb_disconnected(link->bridge, link);
  }
  if (link->lan_udp_video != nullptr) {
    link->lan_udp_video->stop();
    link->lan_udp_video.reset();
  }
  link->lan_encrypted_io.reset();
  if (link->lan_tcp_io != nullptr) {
    link->lan_tcp_io->cancel();
    link->lan_tcp_io.reset();
  }
  link->io.reset();
  link->clock.reset();
  if (link->handle != nullptr) {
    if (link->interface_claimed) {
      libusb_release_interface(link->handle, link->interface_number);
      link->interface_claimed = false;
    }
    libusb_close(link->handle);
    link->handle = nullptr;
  }
}

// Called by the link worker while it still owns the session and USB handle.
static void notify_peer_disconnect(const std::shared_ptr<DeviceLink> &link) {
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(250);
  {
    std::lock_guard lock(link->session_mutex);
    if (!link->session || link->session->is_terminal()) {
      return;
    }
    link->session->request_disconnect();
  }
  for (;;) {
    bool queued;
    {
      std::lock_guard lock(link->session_mutex);
      link->session->pump();
      queued = link->session->has_pending_output();
    }
    // A successful async write only submits the transfer. Teardown cancels
    // busy slots, so also wait for the libusb completion callback.
    if (!queued && (!link->io || !link->io->has_pending_writes())) {
      return;
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      link->log("USB disconnect notification drain timed out");
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}

void handle_mic_control_message_locked(
    const std::shared_ptr<DeviceLink> &link,
    const deskmate::protocol::MicControlMessage &mmsg) {
  if (link == nullptr || link->bridge == nullptr) {
    return;
  }
  auto clear_mic_state = [&link]() {
    link->mic_enabled.store(false, std::memory_order_release);
    link->mic_muted.store(false, std::memory_order_release);
    link->mic_aec_ns_enabled.store(false, std::memory_order_release);
    link->mic_rms_level.store(0.0F, std::memory_order_release);
    link->mic_last_frame_ns.store(0ULL, std::memory_order_release);
    clear_mic_owner_if_matches(link->bridge, link->link_id);
  };

  if (mmsg.command == deskmate::protocol::MicControlCommand::Start) {
    const std::uint32_t eff_rate =
        mmsg.sample_rate_hz > 0 ? mmsg.sample_rate_hz : 48000U;
    const std::uint8_t eff_channels = mmsg.channels > 0 ? mmsg.channels : 1U;
    cleanup_legacy_virtual_mic_shm(link->bridge);
    std::string shm_error;
    bool shm_ready = false;
    {
      std::lock_guard mic_lock(link->bridge->virtual_mic_mutex);
      shm_ready = ensure_virtual_mic_shm_open_locked(link->bridge, &shm_error);
    }
    if (!shm_ready) {
      link->log("[virtual-mic] mobile Start rejected; shared ring unavailable: " +
                shm_error);
      clear_mic_state();
      bool sent_unavailable = false;
      {
        std::lock_guard lock(link->session_mutex);
        if (link->session != nullptr) {
          deskmate::protocol::MicControlMessage reply{};
          reply.command = deskmate::protocol::MicControlCommand::StatusReport;
          reply.flags = deskmate::protocol::kMicControlFlagDriverUnavailable;
          reply.sample_rate_hz = eff_rate;
          reply.channels = eff_channels;
          sent_unavailable =
              link->session->send_mic_control(reply) ==
              deskmate::protocol::SessionCommandStatus::Ok;
        }
      }
      if (sent_unavailable) {
        signal_link_tx_wakeup(link);
      }
      return;
    }

    std::vector<std::shared_ptr<DeviceLink>> stopped_links;
    bool ack_sent = false;
    {
      std::lock_guard owner_lock(link->bridge->mic_owner_mutex);
      stop_other_active_mic_links_locked(link->bridge, link->link_id, eff_rate,
                                         eff_channels, stopped_links);
      const std::uint64_t my_gen = ++link->bridge->mic_owner_gen;
      link->bridge->active_mic_link_id.store(link->link_id,
                                             std::memory_order_release);

      if (link->bridge->active_mic_link_id.load(std::memory_order_acquire) !=
              link->link_id ||
          link->bridge->mic_owner_gen != my_gen) {
        // Superseded before ACK: stay disabled and suppress ACK.
        link->mic_enabled.store(false, std::memory_order_release);
        link->mic_muted.store(false, std::memory_order_release);
        link->mic_aec_ns_enabled.store(false, std::memory_order_release);
        link->mic_rms_level.store(0.0F, std::memory_order_release);
        link->mic_last_frame_ns.store(0ULL, std::memory_order_release);
      } else {
        {
          std::lock_guard lock(link->session_mutex);
          if (link->session != nullptr) {
            deskmate::protocol::MicControlMessage ack{};
            ack.command = deskmate::protocol::MicControlCommand::StatusReport;
            ack.flags = deskmate::protocol::kMicControlFlagAck;
            ack.sample_rate_hz = eff_rate;
            ack.channels = eff_channels;
            ack_sent = link->session->send_mic_control(ack) ==
                       deskmate::protocol::SessionCommandStatus::Ok;
          }
        }
        if (!ack_sent) {
          link->mic_enabled.store(false, std::memory_order_release);
          link->mic_muted.store(false, std::memory_order_release);
          link->mic_aec_ns_enabled.store(false, std::memory_order_release);
          link->mic_rms_level.store(0.0F, std::memory_order_release);
          link->mic_last_frame_ns.store(0ULL, std::memory_order_release);
          if (link->bridge->active_mic_link_id.load(
                  std::memory_order_acquire) == link->link_id &&
              link->bridge->mic_owner_gen == my_gen) {
            link->bridge->active_mic_link_id.store(0ULL,
                                                   std::memory_order_release);
            std::lock_guard mic_lock(link->bridge->virtual_mic_mutex);
            link->bridge->virtual_mic_shm.reset_silence();
          }
        } else {
          link->mic_enabled.store(true, std::memory_order_release);
          link->mic_muted.store(false, std::memory_order_release);
          link->mic_permission_denied.store(false, std::memory_order_release);
          link->mic_aec_ns_enabled.store(
              (mmsg.flags & deskmate::protocol::kMicControlFlagAecNsEnabled) !=
                  0,
              std::memory_order_release);
          std::lock_guard mic_lock(link->bridge->virtual_mic_mutex);
          link->bridge->virtual_mic_shm.set_active(true);
          link->bridge->virtual_mic_shm.set_muted(false);
        }
      }
    }
    for (const auto &other : stopped_links) {
      signal_link_tx_wakeup(other);
    }
    if (ack_sent) {
      signal_link_tx_wakeup(link);
    }
  } else if (mmsg.command == deskmate::protocol::MicControlCommand::StatusReport) {
    if ((mmsg.flags & deskmate::protocol::kMicControlFlagPermissionDenied) !=
        0) {
      link->mic_permission_denied.store(true, std::memory_order_release);
      clear_mic_state();
    } else if ((mmsg.flags & deskmate::protocol::kMicControlFlagAck) == 0) {
      // Explicit stopped/rejected report (e.g. mobile background stop, rejected
      // background Start, or capture startup failure): clear owner/UI/RMS
      // without emitting any ACK back to avoid loops.
      clear_mic_state();
    } else {
      link->mic_aec_ns_enabled.store(
          (mmsg.flags & deskmate::protocol::kMicControlFlagAecNsEnabled) != 0,
          std::memory_order_release);
    }
  } else if (mmsg.command == deskmate::protocol::MicControlCommand::Mute) {
    std::lock_guard owner_lock(link->bridge->mic_owner_mutex);
    link->mic_muted.store(true, std::memory_order_release);
    link->mic_rms_level.store(0.0F, std::memory_order_release);
    if (link->bridge->active_mic_link_id.load(std::memory_order_acquire) ==
        link->link_id) {
      std::lock_guard mic_lock(link->bridge->virtual_mic_mutex);
      link->bridge->virtual_mic_shm.set_muted(true);
    }
  } else if (mmsg.command == deskmate::protocol::MicControlCommand::Unmute) {
    std::lock_guard owner_lock(link->bridge->mic_owner_mutex);
    link->mic_muted.store(false, std::memory_order_release);
    if (link->bridge->active_mic_link_id.load(std::memory_order_acquire) ==
        link->link_id) {
      std::lock_guard mic_lock(link->bridge->virtual_mic_mutex);
      link->bridge->virtual_mic_shm.set_muted(false);
    }
  } else if (mmsg.command == deskmate::protocol::MicControlCommand::Stop) {
    clear_mic_state();
  }
}

void link_worker(std::shared_ptr<DeviceLink> link) {
#ifdef __APPLE__
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
  DMBridge *bridge = link->bridge;
  int handshake_failures = 0;
  std::uint64_t reconnect_attempts = 0;
  std::uint64_t link_rx_start = link->rx_bytes.load();
  link->running.store(true);
  link->log(
      link->is_lan_link
          ? "lan link up; waiting for ClientHello over encrypted TCP"
          : "usb link up; waiting for the tablet to allow the USB accessory and send "
            "ClientHello");

  while (!link->stop_requested.load() && !bridge->stop_requested.load()) {
    std::optional<deskmate::protocol::SessionFailure> failure_code;
    std::string failure;
    bool stopped = false;
    bool disconnected_by_policy = false;
    auto next_status_log = std::chrono::steady_clock::now();
    auto next_perf_log = next_status_log;
    // Persisted across ticks so 600ms bind timeouts inside pump_bind_packets
    // never overwrite the transition comparison baseline.
    bool have_prev_lan_metrics = false;
    bool prev_fallback_tcp = false;
    bool prev_udp_active = false;
    deskmate::platform::LanUdpFallbackReason prev_active_fb =
        deskmate::platform::LanUdpFallbackReason::None;
    std::uint32_t prev_stream_id = 0;
    std::uint8_t prev_key_epoch = 0;

    bool last_session_ready = false;
    for (;;) {
      if (link->stop_requested.load() || bridge->stop_requested.load()) {
        stopped = true;
        break;
      }
      if (link->disconnect_requested.exchange(false)) {
        notify_peer_disconnect(link);
        disconnected_by_policy = true;
        break;
      }
      bool terminal = false;
      bool has_pending_output = false;
      bool write_blocked = false;
      std::uint64_t input_arbiter_gen = 0;
      std::uint64_t gen_before_pump = 0;
      bool silenced_before_pump = false;
      std::vector<deskmate::protocol::OrderedHostInputItem> ordered_input_batch;
      std::vector<deskmate::protocol::PenInputEvent> pending_pen_batch;
      std::vector<deskmate::protocol::ReceivedClipboardText> clipboard_rx_batch;
      std::vector<deskmate::protocol::MicControlMessage> mic_ctrl_batch;
      std::vector<deskmate::protocol::ReceivedAudioFrame> uplink_batch;
      bool need_publish_intent = false;
      bool platform_became_known = false;
      bool session_ready = false;
      {
        std::unique_lock<std::mutex> lock(link->session_mutex);
        if (link->session == nullptr) {
          terminal = true;
        } else {
          std::deque<DeviceLink::PendingVideo> batch;
          std::deque<DeviceLink::PendingAudio> audio_batch;
          {
            std::lock_guard video_lock(link->video_mutex);
            batch.swap(link->video_queue);
            audio_batch.swap(link->audio_queue);
            link->rx_wakeup = false;
            link->tx_wakeup = false;
          }
          std::deque<deskmate::protocol::ReceivedTouchBarMessage> tb_tx_batch;
          {
            std::lock_guard tb_lock(link->touch_bar_mutex);
            tb_tx_batch.swap(link->pending_touch_bar_tx);
          }
          for (const auto &tb_msg : tb_tx_batch) {
            (void)link->session->send_touch_bar_message(tb_msg.opcode,
                                                        tb_msg.body);
          }
          const std::uint64_t now_ns =
              link->clock != nullptr ? link->clock->now_ns() : 0ULL;
          const bool use_udp_audio =
              link->is_lan_link && link->lan_udp_video != nullptr &&
              link->lan_udp_video->udp_audio_active();
          bool queued_tcp_audio = false;
          for (const DeviceLink::PendingAudio &audio : audio_batch) {
            if (use_udp_audio &&
                link->lan_udp_video->send_audio_frame(audio.frame, audio.pts_us,
                                                      now_ns)) {
              continue;
            }
            (void)link->session->send_audio_frame(audio.frame, audio.pts_us);
            queued_tcp_audio = true;
          }
          const std::uint64_t before_lan_tx_bytes =
              (link->is_lan_link && link->lan_tcp_io != nullptr)
                  ? link->lan_tcp_io->tx_bytes()
                  : 0ULL;
          const std::uint64_t before_lan_rx_bytes =
              (link->is_lan_link && link->lan_tcp_io != nullptr)
                  ? link->lan_tcp_io->rx_bytes()
                  : 0ULL;
          bool lan_made_progress = queued_tcp_audio || !tb_tx_batch.empty();
          silenced_before_pump = link->is_link_silenced();
          gen_before_pump =
              link->arbiter_generation.load(std::memory_order_acquire);
          // Flush queued audio and Touch Bar messages immediately before
          // entering the synchronous video loop (which may run LAN UDP
          // RS-FEC encoding, ChaCha20 encryption, and burst-pacing sleeps).
          if (lan_made_progress) {
            link->session->pump();
          }
          if (link->is_lan_link && link->lan_encrypted_io != nullptr &&
              link->lan_encrypted_io->has_pending_tx()) {
            const auto flush_status =
                link->lan_encrypted_io->flush_pending_tx();
            if ((flush_status == deskmate::protocol::IoStatus::Closed ||
                 flush_status == deskmate::protocol::IoStatus::Error) &&
                !link->session->is_terminal()) {
              link->log("[link " + std::to_string(link->link_id) +
                        "] encrypted TCP flush failed before video (" +
                        (flush_status == deskmate::protocol::IoStatus::Closed
                             ? "closed"
                             : "error") +
                        ")");
              link->session->pump();
            }
          }
          terminal = link->session->is_terminal();
          deskmate::platform::LanLinkMetrics before_cfg_metrics{};
          std::uint32_t orig_stream_id = 0;
          std::uint8_t orig_key_epoch = 0;
          if (!terminal && link->is_lan_link &&
              link->lan_udp_video != nullptr) {
            const auto pre_pump_metrics = link->lan_udp_video->metrics();
            orig_stream_id = have_prev_lan_metrics
                                 ? prev_stream_id
                                 : pre_pump_metrics.diag_video_stream_id;
            orig_key_epoch = have_prev_lan_metrics
                                 ? prev_key_epoch
                                 : pre_pump_metrics.diag_key_epoch;
            const bool prev_udp_bound =
                link->lan_last_udp_bound.load(std::memory_order_acquire) ||
                pre_pump_metrics.udp_bound;
            (void)link->lan_udp_video->pump_bind_packets(now_ns);
            before_cfg_metrics = link->lan_udp_video->metrics();
            link->lan_last_udp_bound.store(before_cfg_metrics.udp_bound,
                                           std::memory_order_release);
            // Minor M3: if pump_bind_packets triggered a 600ms fallback timeout,
            // converge pending Udp IDR -> Tcp BEFORE sending this tick's video
            // batch so a TCP IDR queued in the same tick clears pending cleanly
            // without requesting a redundant extra IDR.
            if (link->pending_lan_idr_channel.load(std::memory_order_acquire) ==
                    static_cast<std::uint8_t>(
                        DeviceLink::PendingLanIdrChannel::Udp) &&
                (before_cfg_metrics.fallback_tcp ||
                 before_cfg_metrics.active_fallback_reason !=
                     deskmate::platform::LanUdpFallbackReason::None)) {
              link->pending_lan_idr_channel.store(
                  static_cast<std::uint8_t>(
                      DeviceLink::PendingLanIdrChannel::Tcp),
                  std::memory_order_release);
              if (request_bridge_keyframe(link, now_ns, 0)) {
                link->transport_switch_keyframe_requests.fetch_add(
                    1, std::memory_order_relaxed);
                link->log("[link " + std::to_string(link->link_id) +
                          "] converged pending IDR from UDP to TCP before send");
              }
            }
            // Delayed bind completion: if we owe an IDR on UDP, trigger it now.
            if (!prev_udp_bound && before_cfg_metrics.udp_bound &&
                !before_cfg_metrics.fallback_tcp) {
              const auto pending_ch =
                  static_cast<DeviceLink::PendingLanIdrChannel>(
                      link->pending_lan_idr_channel.load(
                          std::memory_order_acquire));
              if (pending_ch == DeviceLink::PendingLanIdrChannel::Udp ||
                  pending_ch == DeviceLink::PendingLanIdrChannel::None) {
                link->pending_lan_idr_channel.store(
                    static_cast<std::uint8_t>(
                        DeviceLink::PendingLanIdrChannel::Udp),
                    std::memory_order_release);
                if (request_bridge_keyframe(link, now_ns, 0)) {
                  link->transport_switch_keyframe_requests.fetch_add(
                      1, std::memory_order_relaxed);
                  link->log("[link " + std::to_string(link->link_id) +
                            "] requested IDR after delayed LAN UDP bind");
                }
              }
            }
          }
          if (!terminal) {
            for (const DeviceLink::PendingVideo &frame : batch) {
            if (link->is_link_silenced()) {
              link->perf_inactive.fetch_add(1, std::memory_order_relaxed);
              continue;
            }
            const auto pending_ch =
                static_cast<DeviceLink::PendingLanIdrChannel>(
                    link->pending_lan_idr_channel.load(
                        std::memory_order_acquire));
            const bool target_udp_ready =
                link->is_lan_link && link->lan_udp_video != nullptr &&
                before_cfg_metrics.udp_open && before_cfg_metrics.udp_bound &&
                !before_cfg_metrics.fallback_tcp &&
                before_cfg_metrics.active_fallback_reason ==
                    deskmate::platform::LanUdpFallbackReason::None;
            // Guarantee first decodable frame on a newly bound/switched UDP
            // channel is an IDR (never let a stale P-frame go out first).
            if (target_udp_ready && !frame.keyframe &&
                pending_ch == DeviceLink::PendingLanIdrChannel::Udp) {
              link->perf_idr_wait.fetch_add(1, std::memory_order_relaxed);
              link->frames_rejected.fetch_add(1, std::memory_order_relaxed);
              if (request_bridge_keyframe(link, now_ns, 100'000'000ULL)) {
                link->idr_required_recovery_requests.fetch_add(
                    1, std::memory_order_relaxed);
              }
              continue;
            }
            bool sent_via_lan_udp = false;
            bool lan_fallback_attempted = false;
            if (link->is_lan_link && link->lan_udp_video != nullptr) {
              const auto &active_stream = link->session->active_video_stream();
              const auto pending_idr = link->session->pending_idr_request();
              const bool stream_ready_for_udp =
                  link->session->state() ==
                      deskmate::protocol::SessionState::Streaming &&
                  active_stream.has_value() &&
                  link->session->pending_video_bytes() == 0 &&
                  before_cfg_metrics.diag_video_stream_id != 0 &&
                  active_stream->video_stream_id ==
                      before_cfg_metrics.diag_video_stream_id;
              // Pure-UDP Recovery IDR fast path: when UDP is healthy and bound,
              // drop P-frames while awaiting an IDR (avoiding TCP fallback
              // stalls) and send the recovery IDR directly over UDP+FEC.
              if (pending_idr.has_value() && target_udp_ready &&
                  stream_ready_for_udp) {
                if (!frame.keyframe) {
                  link->perf_idr_wait.fetch_add(1, std::memory_order_relaxed);
                  link->frames_rejected.fetch_add(1, std::memory_order_relaxed);
                  if (request_bridge_keyframe(link, now_ns, 100'000'000ULL)) {
                    link->idr_required_recovery_requests.fetch_add(
                        1, std::memory_order_relaxed);
                  }
                  continue;
                }
                lock.unlock();
                const auto recovery_outcome =
                    link->lan_udp_video->send_video_frame(
                        frame.bytes, frame.pts_us, /*is_keyframe=*/true,
                        /*is_recovery_idr=*/true, now_ns);
                lock.lock();
                if (link->session == nullptr) {
                  terminal = true;
                  break;
                }
                if (recovery_outcome ==
                    deskmate::platform::LanVideoSendOutcome::UdpSent) {
                  if (link->session->acknowledge_external_recovery_idr(
                          pending_idr->recovery_id)) {
                    link->log("[link " + std::to_string(link->link_id) +
                              "] delivered recovery IDR " +
                              std::to_string(pending_idr->recovery_id) +
                              " via pure UDP+FEC");
                  }
                  sent_via_lan_udp = true;
                  lan_made_progress = true;
                  link->frames_sent.fetch_add(1, std::memory_order_relaxed);
                  if (pending_ch == DeviceLink::PendingLanIdrChannel::Udp) {
                    link->pending_lan_idr_channel.store(
                        static_cast<std::uint8_t>(
                            DeviceLink::PendingLanIdrChannel::None),
                        std::memory_order_release);
                  }
                  link->force_keyframe_pending.store(
                      false, std::memory_order_release);
                } else {
                  lan_fallback_attempted = true;
                }
              } else {
                const bool session_gate_ok =
                    stream_ready_for_udp && !pending_idr.has_value();
                deskmate::platform::LanVideoSendOutcome outcome =
                    deskmate::platform::LanVideoSendOutcome::FallbackToTcp;
                if (session_gate_ok) {
                  // Release session_mutex across fragmentation, ChaCha20
                  // encryption, RS-FEC encoding, and UDP burst pacing so
                  // snapshot polling and control updates do not stall behind
                  // outbound UDP packets. link_worker is the sole thread that
                  // tears down link->lan_udp_video (after this loop exits).
                  lock.unlock();
                  outcome = link->lan_udp_video->send_video_frame(
                      frame.bytes, frame.pts_us, frame.keyframe, false, now_ns);
                  lock.lock();
                  if (link->session == nullptr) {
                    terminal = true;
                    break;
                  }
                } else {
                  // Fast-path fallback: records exact LanUdpVideoSender gate /
                  // stream-mismatch counters without releasing session_mutex.
                  outcome = link->lan_udp_video->try_send_session_frame(
                      *link->session, frame.bytes, frame.pts_us, frame.keyframe,
                      now_ns);
                }
                if (outcome == deskmate::platform::LanVideoSendOutcome::UdpSent) {
                  sent_via_lan_udp = true;
                  lan_made_progress = true;
                  link->frames_sent.fetch_add(1, std::memory_order_relaxed);
                  if (frame.keyframe &&
                      pending_ch == DeviceLink::PendingLanIdrChannel::Udp) {
                    link->pending_lan_idr_channel.store(
                        static_cast<std::uint8_t>(
                            DeviceLink::PendingLanIdrChannel::None),
                        std::memory_order_release);
                    link->force_keyframe_pending.store(
                        false, std::memory_order_release);
                  } else if (frame.keyframe &&
                             pending_ch ==
                                 DeviceLink::PendingLanIdrChannel::None) {
                    link->force_keyframe_pending.store(
                        false, std::memory_order_release);
                  }
                } else {
                  lan_fallback_attempted = true;
                }
              }
            }
            if (!sent_via_lan_udp) {
              // Guarantee first decodable frame after falling back to TCP is
              // an IDR (never send a stale P-frame while awaiting TCP IDR).
              if (link->is_lan_link && !frame.keyframe &&
                  pending_ch == DeviceLink::PendingLanIdrChannel::Tcp) {
                if (lan_fallback_attempted && link->lan_udp_video != nullptr) {
                  link->lan_udp_video->record_tcp_fallback_queued(false);
                }
                link->perf_idr_wait.fetch_add(1, std::memory_order_relaxed);
                link->frames_rejected.fetch_add(1, std::memory_order_relaxed);
                if (request_bridge_keyframe(link, now_ns, 100'000'000ULL)) {
                  link->idr_required_recovery_requests.fetch_add(
                      1, std::memory_order_relaxed);
                }
                continue;
              }
              // VideoSendStatus::Sent only means SchedulerQueueStatus::Queued.
              const auto status = link->session->send_video_frame(
                  std::span<const std::uint8_t>(frame.bytes), frame.pts_us,
                  frame.keyframe);
              if (lan_fallback_attempted && link->lan_udp_video != nullptr) {
                link->lan_udp_video->record_tcp_fallback_queued(
                    status == deskmate::protocol::VideoSendStatus::Sent);
              }
              using Status = deskmate::protocol::VideoSendStatus;
              switch (status) {
                case Status::Sent:
                  // Compatibility counter (UDP sent + scheduler-enqueued).
                  link->frames_sent.fetch_add(1, std::memory_order_relaxed);
                  if (frame.keyframe) {
                    // TCP IDR MUST NOT clear PendingLanIdrChannel::Udp (delayed bind).
                    if (pending_ch == DeviceLink::PendingLanIdrChannel::Tcp) {
                      link->pending_lan_idr_channel.store(
                          static_cast<std::uint8_t>(
                              DeviceLink::PendingLanIdrChannel::None),
                          std::memory_order_release);
                      link->force_keyframe_pending.store(
                          false, std::memory_order_release);
                    } else if (pending_ch ==
                               DeviceLink::PendingLanIdrChannel::None) {
                      link->force_keyframe_pending.store(
                          false, std::memory_order_release);
                    }
                  }
                  break;
                case Status::NotStreaming:
                case Status::Paused:
                  link->perf_inactive.fetch_add(1, std::memory_order_relaxed);
                  break;
                case Status::IdrRequired:
                  link->perf_idr_wait.fetch_add(1, std::memory_order_relaxed);
                  link->frames_rejected.fetch_add(1, std::memory_order_relaxed);
                  // Keep Udp pending if delayed bind is still waiting; otherwise require Tcp IDR.
                  if (pending_ch != DeviceLink::PendingLanIdrChannel::Udp) {
                    link->pending_lan_idr_channel.store(
                        static_cast<std::uint8_t>(
                            DeviceLink::PendingLanIdrChannel::Tcp),
                        std::memory_order_release);
                  }
                  if (request_bridge_keyframe(link, now_ns,
                                              100'000'000ULL)) {
                    link->idr_required_recovery_requests.fetch_add(
                        1, std::memory_order_relaxed);
                    link->log("[link " + std::to_string(link->link_id) +
                              "] requested IDR recovery after IdrRequired reject");
                  }
                  break;
                case Status::InvalidArgument:
                case Status::EmptyPayload:
                  link->perf_invalid.fetch_add(1, std::memory_order_relaxed);
                  link->frames_rejected.fetch_add(1, std::memory_order_relaxed);
                  break;
                default:
                  link->perf_other_rejected.fetch_add(
                      1, std::memory_order_relaxed);
                  link->frames_rejected.fetch_add(1, std::memory_order_relaxed);
                  break;
              }
            }
          }
          }
          if (link->session == nullptr) {
            terminal = true;
            break;
          }
          bool lan_tx_pending = false;
          bool lan_tx_would_block = false;
          if (!terminal) {
            link->session->pump();
          }
          if (link->is_lan_link && link->lan_encrypted_io != nullptr &&
              link->lan_encrypted_io->has_pending_tx()) {
            const auto flush_status =
                link->lan_encrypted_io->flush_pending_tx();
            if (flush_status == deskmate::protocol::IoStatus::Closed ||
                flush_status == deskmate::protocol::IoStatus::Error) {
              link->log("[link " + std::to_string(link->link_id) +
                        "] encrypted TCP flush failed (" +
                        (flush_status == deskmate::protocol::IoStatus::Closed
                             ? "closed"
                             : "error") +
                        ")");
              if (!link->session->is_terminal()) {
                link->session->pump();
              }
            } else {
              lan_tx_pending = link->lan_encrypted_io->has_pending_tx();
              lan_tx_would_block =
                  lan_tx_pending &&
                  flush_status == deskmate::protocol::IoStatus::WouldBlock;
            }
          }
          if (link->session->state() ==
                  deskmate::protocol::SessionState::Streaming &&
              link->reconnect_started_at !=
                  std::chrono::steady_clock::time_point{}) {
            const auto reconnect_wait = std::chrono::duration_cast<
                std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                           link->reconnect_started_at);
            link->last_reconnect_duration_ms.store(
                static_cast<std::uint64_t>(std::max<std::int64_t>(
                    0, reconnect_wait.count())),
                std::memory_order_relaxed);
            link->reconnect_started_at = {};
          }
          {
            const auto rec_stats = link->session->recovery_stats();
            std::lock_guard diag_lock(link->idr_diag_mutex);
            link->idr_recovery_stats = rec_stats;
          }
          bool lan_stream_switched = false;
          deskmate::platform::LanLinkMetrics latest_lan_metrics{};
          if (link->is_lan_link && link->lan_udp_video != nullptr) {
            // Refresh before_cfg_metrics strictly to preserve tail UDP bytes
            // sent before lan_cfgs; do NOT overwrite persisted prev_* baseline.
            before_cfg_metrics = link->lan_udp_video->metrics();
            if (link->is_usb_ip_link) {
              const std::uint16_t req_mbps =
                  link->session->stream_quality().max_bitrate_mbps;
              link->lan_udp_video->set_max_bitrate_kbps(
                  req_mbps == 0
                      ? kUsbIpMaxBitrateKbps
                      : std::min(kUsbIpMaxBitrateKbps,
                                 static_cast<std::uint32_t>(req_mbps) * 1000U));
            } else {
              link->lan_udp_video->set_stream_bitrate_limit_mbps(
                  link->session->stream_quality().max_bitrate_mbps);
            }
            const auto lan_cfgs =
                link->session->take_lan_video_config_messages();
            if (!lan_cfgs.empty()) {
              lan_made_progress = true;
            }
            for (const auto &cfg : lan_cfgs) {
              const auto ack =
                  link->lan_udp_video->handle_video_config(cfg, now_ns);
              if (link->session->send_lan_video_config(ack) !=
                  deskmate::protocol::SessionCommandStatus::Ok) {
                link->lan_udp_video->record_config_ack_send_failed();
              }
              const auto step_m = link->lan_udp_video->metrics();
              const bool next_fallback_tcp = step_m.fallback_tcp;
              const bool next_udp_requested =
                  !step_m.fallback_tcp && step_m.udp_open;
              const bool switched_to_tcp =
                  have_prev_lan_metrics && !prev_fallback_tcp &&
                  next_fallback_tcp;
              const bool switched_to_udp =
                  have_prev_lan_metrics &&
                  (prev_fallback_tcp ||
                   prev_active_fb !=
                       deskmate::platform::LanUdpFallbackReason::None) &&
                  next_udp_requested;
              const bool stream_changed =
                  have_prev_lan_metrics &&
                  ((prev_stream_id != 0 && step_m.diag_video_stream_id != 0 &&
                    prev_stream_id != step_m.diag_video_stream_id) ||
                   prev_key_epoch != step_m.diag_key_epoch);
              if (switched_to_tcp) {
                link->pending_lan_idr_channel.store(
                    static_cast<std::uint8_t>(
                        DeviceLink::PendingLanIdrChannel::Tcp),
                    std::memory_order_release);
                if (request_bridge_keyframe(link, now_ns, 0)) {
                  link->transport_switch_keyframe_requests.fetch_add(
                      1, std::memory_order_relaxed);
                  link->log("[link " + std::to_string(link->link_id) +
                            "] requested IDR after switch to LAN TCP");
                }
              } else if (switched_to_udp) {
                link->pending_lan_idr_channel.store(
                    static_cast<std::uint8_t>(
                        DeviceLink::PendingLanIdrChannel::Udp),
                    std::memory_order_release);
                // Only request immediately if UDP is already bound; for delayed
                // bind, wait for the false->true udp_bound transition.
                if (step_m.udp_bound) {
                  if (request_bridge_keyframe(link, now_ns, 0)) {
                    link->transport_switch_keyframe_requests.fetch_add(
                        1, std::memory_order_relaxed);
                    link->log("[link " + std::to_string(link->link_id) +
                              "] requested IDR after switch to bound LAN UDP");
                  }
                } else {
                  link->force_keyframe_pending.store(
                      false, std::memory_order_release);
                }
              } else if (stream_changed) {
                const auto target_ch =
                    (!step_m.fallback_tcp && step_m.udp_open)
                        ? DeviceLink::PendingLanIdrChannel::Udp
                        : DeviceLink::PendingLanIdrChannel::Tcp;
                link->pending_lan_idr_channel.store(
                    static_cast<std::uint8_t>(target_ch),
                    std::memory_order_release);
                if (target_ch == DeviceLink::PendingLanIdrChannel::Tcp ||
                    step_m.udp_bound) {
                  if (request_bridge_keyframe(link, now_ns, 0)) {
                    link->transport_switch_keyframe_requests.fetch_add(
                        1, std::memory_order_relaxed);
                    link->log("[link " + std::to_string(link->link_id) +
                              "] requested IDR after LAN stream/epoch change");
                  }
                } else {
                  link->force_keyframe_pending.store(
                      false, std::memory_order_release);
                }
              } else if (have_prev_lan_metrics && prev_udp_active &&
                         !step_m.udp_bound) {
                const auto target_ch =
                    (!step_m.fallback_tcp && step_m.udp_open)
                        ? DeviceLink::PendingLanIdrChannel::Udp
                        : DeviceLink::PendingLanIdrChannel::Tcp;
                link->pending_lan_idr_channel.store(
                    static_cast<std::uint8_t>(target_ch),
                    std::memory_order_release);
                if (target_ch == DeviceLink::PendingLanIdrChannel::Tcp) {
                  if (request_bridge_keyframe(link, now_ns, 0)) {
                    link->transport_switch_keyframe_requests.fetch_add(
                        1, std::memory_order_relaxed);
                  }
                }
              }
              have_prev_lan_metrics = true;
              prev_fallback_tcp = next_fallback_tcp;
              prev_udp_active =
                  step_m.udp_open && step_m.udp_bound && !step_m.fallback_tcp &&
                  step_m.active_fallback_reason ==
                      deskmate::platform::LanUdpFallbackReason::None;
              prev_active_fb = step_m.active_fallback_reason;
              prev_stream_id = step_m.diag_video_stream_id;
              prev_key_epoch = step_m.diag_key_epoch;
            }
            const auto feedbacks =
                link->session->take_lan_transport_feedback_messages();
            if (!feedbacks.empty()) {
              lan_made_progress = true;
            }
            for (const auto &fb : feedbacks) {
              (void)link->lan_udp_video->on_transport_feedback(fb);
            }
            const auto m = link->lan_udp_video->metrics();
            latest_lan_metrics = m;
            link->lan_last_udp_bound.store(m.udp_bound,
                                           std::memory_order_release);
            // Compare against orig_stream_id / orig_key_epoch captured BEFORE
            // the cfg loop so resets actually trigger on stream/epoch changes.
            lan_stream_switched =
                have_prev_lan_metrics &&
                ((orig_stream_id != 0 && m.diag_video_stream_id != 0 &&
                  orig_stream_id != m.diag_video_stream_id) ||
                 orig_key_epoch != m.diag_key_epoch);
            const auto cur_pending_ch =
                static_cast<DeviceLink::PendingLanIdrChannel>(
                    link->pending_lan_idr_channel.load(
                        std::memory_order_acquire));
            const bool fallback_changed =
                have_prev_lan_metrics &&
                prev_active_fb != m.active_fallback_reason &&
                m.active_fallback_reason !=
                    deskmate::platform::LanUdpFallbackReason::None;
            const bool pending_udp_fell_back =
                cur_pending_ch == DeviceLink::PendingLanIdrChannel::Udp &&
                (m.fallback_tcp ||
                 m.active_fallback_reason !=
                     deskmate::platform::LanUdpFallbackReason::None);
            if (fallback_changed || pending_udp_fell_back) {
              // Unconditionally converge pending UDP IDR to TCP on fallback
              // (including 600ms bind timeout) to prevent 100ms IDR storms.
              link->pending_lan_idr_channel.store(
                  static_cast<std::uint8_t>(
                      DeviceLink::PendingLanIdrChannel::Tcp),
                  std::memory_order_release);
              if (request_bridge_keyframe(link, now_ns, 0)) {
                link->transport_switch_keyframe_requests.fetch_add(
                    1, std::memory_order_relaxed);
                link->log("[link " + std::to_string(link->link_id) +
                          "] requested IDR after LAN fallback convergence to TCP");
              }
            }
            have_prev_lan_metrics = true;
            prev_fallback_tcp = m.fallback_tcp;
            prev_udp_active =
                m.udp_open && m.udp_bound && !m.fallback_tcp &&
                m.active_fallback_reason ==
                    deskmate::platform::LanUdpFallbackReason::None;
            prev_active_fb = m.active_fallback_reason;
            prev_stream_id = m.diag_video_stream_id;
            prev_key_epoch = m.diag_key_epoch;
            // Single-writer accumulation preserving tail UDP bytes from before
            // lan_cfgs, published as ONE atomic value to eliminate double-count
            // or rollback races during snapshot reads.
            if (lan_stream_switched ||
                m.udp_bytes_sent < before_cfg_metrics.udp_bytes_sent) {
              link->lan_udp_bytes_prev_streams +=
                  before_cfg_metrics.udp_bytes_sent;
            }
            link->lan_udp_bytes_total.store(
                link->lan_udp_bytes_prev_streams + m.udp_bytes_sent,
                std::memory_order_release);
            link->lan_udp_bound.store(m.udp_bound, std::memory_order_relaxed);
            link->lan_fallback_tcp.store(m.fallback_tcp,
                                         std::memory_order_relaxed);
            link->lan_udp_open.store(m.udp_open, std::memory_order_relaxed);
            link->lan_udp_state.store(static_cast<std::uint8_t>(m.udp_state),
                                      std::memory_order_relaxed);
            link->lan_first_fallback_reason.store(
                static_cast<std::uint8_t>(m.first_fallback_reason),
                std::memory_order_relaxed);
            link->lan_active_fallback_reason.store(
                static_cast<std::uint8_t>(m.active_fallback_reason),
                std::memory_order_relaxed);
            link->lan_latest_fallback_reason.store(
                static_cast<std::uint8_t>(m.latest_fallback_reason),
                std::memory_order_relaxed);
            link->lan_has_diag_origin_ns.store(m.has_diag_origin_ns,
                                               std::memory_order_relaxed);
            link->lan_diag_origin_ns.store(m.diag_origin_ns,
                                           std::memory_order_relaxed);
            link->lan_diag_video_stream_id.store(m.diag_video_stream_id,
                                                 std::memory_order_relaxed);
            link->lan_diag_key_epoch.store(m.diag_key_epoch,
                                           std::memory_order_relaxed);
            link->lan_rtt_us.store(m.rtt_us, std::memory_order_relaxed);
            link->lan_jitter_us.store(m.jitter_us, std::memory_order_relaxed);
            link->lan_loss_ppm.store(m.loss_ppm, std::memory_order_relaxed);
            link->lan_fec_recovered_frames.store(m.fec_recovered_frames,
                                                 std::memory_order_relaxed);
            link->lan_unrecoverable_frames.store(m.unrecoverable_frames,
                                                 std::memory_order_relaxed);
            link->lan_target_bitrate_kbps.store(m.target_bitrate_kbps,
                                                std::memory_order_relaxed);
            link->lan_udp_frames_sent.store(m.udp_frames_sent,
                                            std::memory_order_relaxed);
            link->lan_tcp_fallback_frames.store(m.tcp_fallback_frames,
                                                std::memory_order_relaxed);
            link->lan_udp_bytes_sent.store(m.udp_bytes_sent,
                                           std::memory_order_relaxed);
            link->lan_udp_data_bytes_sent.store(
                m.udp_data_bytes_sent, std::memory_order_relaxed);
            link->lan_udp_fec_bytes_sent.store(m.udp_fec_bytes_sent,
                                               std::memory_order_relaxed);
            link->lan_udp_datagrams_sent.store(m.udp_datagrams_sent,
                                               std::memory_order_relaxed);
            link->lan_udp_frames_failed.store(m.udp_frames_failed,
                                              std::memory_order_relaxed);
            link->lan_udp_partial_bytes_sent.store(
                m.udp_partial_bytes_sent, std::memory_order_relaxed);
            link->lan_fallback_no_bind_frames.store(
                m.fallback_no_bind_frames, std::memory_order_relaxed);
            link->lan_fallback_config_frames.store(
                m.fallback_config_frames, std::memory_order_relaxed);
            link->lan_fallback_frame_too_large_frames.store(
                m.fallback_frame_too_large_frames,
                std::memory_order_relaxed);
            link->lan_fallback_session_gate_frames.store(
                m.fallback_session_gate_frames, std::memory_order_relaxed);
            link->lan_fallback_stream_mismatch_frames.store(
                m.fallback_stream_mismatch_frames,
                std::memory_order_relaxed);
            link->lan_fallback_send_error_frames.store(
                m.fallback_send_error_frames, std::memory_order_relaxed);
            link->lan_fallback_attempts.store(m.fallback_attempts,
                                              std::memory_order_relaxed);
            link->lan_fallback_tcp_queued_frames.store(
                m.fallback_tcp_queued_frames, std::memory_order_relaxed);
            link->lan_fallback_tcp_rejected_frames.store(
                m.fallback_tcp_rejected_frames, std::memory_order_relaxed);
            link->lan_fallback_resolved_attempts.store(
                m.fallback_resolved_attempts, std::memory_order_relaxed);
          }
          const auto sched_out = link->session->output_stats();
          link->scheduler_video_frames_enqueued.store(
              sched_out.video_frames_enqueued, std::memory_order_relaxed);
          link->scheduler_video_frames_submitted.store(
              sched_out.video_frames_submitted, std::memory_order_relaxed);
          link->scheduler_video_frames_completed.store(
              sched_out.video_frames_completed, std::memory_order_relaxed);
          link->scheduler_video_frames_failed.store(
              sched_out.video_frames_failed, std::memory_order_relaxed);
          link->scheduler_video_frames_dropped.store(
              sched_out.video_frames_dropped, std::memory_order_relaxed);
          link->scheduler_video_bytes_enqueued.store(
              sched_out.video_bytes_enqueued, std::memory_order_relaxed);
          link->scheduler_video_bytes_submitted.store(
              sched_out.video_bytes_submitted, std::memory_order_relaxed);
          link->scheduler_video_bytes_completed.store(
              sched_out.video_bytes_completed, std::memory_order_relaxed);
          link->scheduler_video_bytes_partial.store(
              sched_out.video_bytes_partial, std::memory_order_relaxed);
          std::uint64_t lan_tcp_tx_bytes = 0;
          std::uint64_t lan_tcp_rx_bytes = 0;
          if (link->is_lan_link && link->lan_tcp_io != nullptr) {
            lan_tcp_rx_bytes = link->lan_tcp_io->rx_bytes();
            lan_tcp_tx_bytes = link->lan_tcp_io->tx_bytes();
            const std::uint64_t monotonic_udp_bytes =
                link->lan_udp_bytes_total.load(std::memory_order_acquire);
            const std::uint64_t total_lan_tx_bytes =
                lan_tcp_tx_bytes + monotonic_udp_bytes;
            link->rx_bytes.store(lan_tcp_rx_bytes, std::memory_order_relaxed);
            link->lan_tcp_bytes_sent.store(lan_tcp_tx_bytes,
                                           std::memory_order_relaxed);
            link->tx_bytes.store(total_lan_tx_bytes, std::memory_order_relaxed);
          }
          {
            const std::uint64_t perf_now_ns =
                link->clock != nullptr ? link->clock->now_ns() : 0ULL;
            std::lock_guard perf_lock(link->performance_window_mutex);
            if (lan_stream_switched) {
              link->lan_udp_frames_window.reset(perf_now_ns);
              link->lan_udp_bytes_window.reset(perf_now_ns);
              link->lan_fec_window.reset(perf_now_ns);
              link->lan_unrecoverable_window.reset(perf_now_ns);
              link->lan_tcp_bytes_window.rebase(lan_tcp_tx_bytes, perf_now_ns);
              link->tcp_frames_written_window.rebase(
                  sched_out.video_frames_completed, perf_now_ns);
              link->send_window.rebase(
                  link->frames_sent.load(std::memory_order_relaxed),
                  perf_now_ns);
              link->idr_reject_window.rebase(
                  link->perf_idr_wait.load(std::memory_order_relaxed),
                  perf_now_ns);
            }
            (void)link->send_window.observe(
                link->frames_sent.load(std::memory_order_relaxed), perf_now_ns);
            (void)link->lan_udp_frames_window.observe(
                link->lan_udp_frames_sent.load(std::memory_order_relaxed),
                perf_now_ns);
            (void)link->tcp_frames_written_window.observe(
                link->is_lan_link ? sched_out.video_frames_completed : 0U,
                perf_now_ns);
            (void)link->usb_submit_accepted_window.observe(
                !link->is_lan_link ? sched_out.video_frames_completed : 0U,
                perf_now_ns);
            (void)link->scheduler_enqueued_window.observe(
                sched_out.video_frames_enqueued, perf_now_ns);
            (void)link->lan_udp_bytes_window.observe(
                link->lan_udp_bytes_sent.load(std::memory_order_relaxed),
                perf_now_ns);
            (void)link->lan_tcp_bytes_window.observe(
                link->is_lan_link ? lan_tcp_tx_bytes : 0U,
                perf_now_ns);
            (void)link->lan_fec_window.observe(
                link->lan_fec_recovered_frames.load(
                    std::memory_order_relaxed),
                perf_now_ns);
            (void)link->lan_unrecoverable_window.observe(
                link->lan_unrecoverable_frames.load(
                    std::memory_order_relaxed),
                perf_now_ns);
          }
          terminal = link->session->is_terminal();
          has_pending_output =
              !terminal &&
              (link->session->has_pending_output() || lan_tx_pending);
          if (link->io != nullptr) {
            write_blocked = link->io->consume_write_blocked();
          }
          if (!terminal && lan_tx_would_block) {
            write_blocked = true;
          }
          // B1 lock order fix: only extract input/pen batches while holding
          // session_mutex; validate generation and enqueue under
          // lan_mutex -> input_mutex AFTER session_mutex is released.
          ordered_input_batch = link->session->take_ordered_input_and_text();
          pending_pen_batch = link->session->take_pen_input_events();
          if (!ordered_input_batch.empty() || !pending_pen_batch.empty()) {
            lan_made_progress = true;
          }
          auto tb_rx_batch = link->session->take_touch_bar_messages();
          if (!tb_rx_batch.empty()) {
            lan_made_progress = true;
            std::lock_guard tb_lock(link->touch_bar_mutex);
            for (auto &tb_msg : tb_rx_batch) {
              if (link->pending_touch_bar_rx.size() >= 64) {
                link->pending_touch_bar_rx.pop_front();
              }
              link->pending_touch_bar_rx.push_back(std::move(tb_msg));
            }
          }
          clipboard_rx_batch = link->session->take_clipboard_texts();
          if (!clipboard_rx_batch.empty()) {
            lan_made_progress = true;
          }
          if (link->is_lan_link && link->lan_tcp_io != nullptr &&
              should_backoff_lan_tcp_write(
                  has_pending_output, before_lan_tx_bytes, lan_tcp_tx_bytes,
                  before_lan_rx_bytes, lan_tcp_rx_bytes, lan_made_progress)) {
            write_blocked = true;
            link->lan_write_backpressure_waits.fetch_add(
                1, std::memory_order_relaxed);
          }
          if (!terminal) {
            std::uint32_t keyframe_id = 0;
            bool awaiting_config_first_idr = false;
            if (const auto &idr = link->session->pending_idr_request();
                idr.has_value()) {
              keyframe_id = idr->recovery_id;
            } else if (link->session->state() ==
                       deskmate::protocol::SessionState::Reconfiguring) {
              if (const auto &reconf = link->session->reconfiguration();
                  reconf.has_value() &&
                  reconf->phase == deskmate::protocol::ReconfigurationPhase::
                                       AwaitingFirstIdr) {
                keyframe_id = reconf->config_id;
                awaiting_config_first_idr = true;
              }
            }
            if (awaiting_config_first_idr && keyframe_id != 0) {
              if (link->last_config_first_frame_id != keyframe_id) {
                link->last_config_first_frame_id = keyframe_id;
                link->config_first_frame_requests.fetch_add(
                    1, std::memory_order_relaxed);
              }
            } else {
              link->last_config_first_frame_id = 0;
            }
            const auto pending_idr_ch =
                static_cast<DeviceLink::PendingLanIdrChannel>(
                    link->pending_lan_idr_channel.load(
                        std::memory_order_acquire));
            const bool channel_needs_kf =
                link->force_keyframe_pending.load(std::memory_order_acquire) ||
                pending_idr_ch == DeviceLink::PendingLanIdrChannel::Tcp ||
                (pending_idr_ch == DeviceLink::PendingLanIdrChannel::Udp &&
                 latest_lan_metrics.udp_bound &&
                 !latest_lan_metrics.fallback_tcp);
            if (keyframe_id != 0) {
              link->needs_keyframe.store(true);
              link->keyframe_request_id.store(keyframe_id);
            } else if (channel_needs_kf) {
              const std::uint32_t seq =
                  link->force_keyframe_seq.load(std::memory_order_acquire);
              link->needs_keyframe.store(true);
              link->keyframe_request_id.store(0x80000000U |
                                              (seq & 0x3FFFFFFFU));
            } else {
              link->needs_keyframe.store(false);
              link->keyframe_request_id.store(0);
            }
            session_ready = link->session->negotiated_stream().has_value();
            std::string snap_state = state_name(link->session->state());
            std::string snap_negotiated = "none";
            if (const auto &stream = link->session->active_video_stream();
                stream.has_value()) {
              link->negotiated_width.store(
                  static_cast<std::int32_t>(stream->profile.resolution.width));
              link->negotiated_height.store(
                  static_cast<std::int32_t>(stream->profile.resolution.height));
              link->negotiated_refresh_hz.store(static_cast<std::int32_t>(
                  stream->profile.resolution.refresh_hz));
              link->negotiated_codec.store(
                  stream->profile.encoder ==
                          deskmate::protocol::VideoEncoder::Hevc
                      ? 2
                      : 1);
              link->negotiated_pixel_format.store(
                  static_cast<std::int32_t>(stream->profile.pixel_format));
              std::uint16_t max_raw_hz = stream->profile.resolution.refresh_hz;
              double max_fps =
                  deskmate::protocol::decode_refresh_hz(max_raw_hz);
              if (const auto &peer = link->session->peer_capabilities();
                  peer.has_value()) {
                for (const auto &res : peer->resolutions) {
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
              link->max_supported_refresh_hz.store(
                  static_cast<std::int32_t>(max_raw_hz));
              std::ostringstream summary;
              summary << (stream->profile.encoder ==
                                  deskmate::protocol::VideoEncoder::Hevc
                              ? "hevc"
                              : "h264")
                      << " " << stream->profile.resolution.width << "x"
                      << stream->profile.resolution.height << "@"
                      << deskmate::protocol::format_refresh_hz(
                             stream->profile.resolution.refresh_hz);
              if (stream->profile.pixel_format ==
                  deskmate::protocol::PixelFormat::P010) {
                summary << " 10bit";
              }
              snap_negotiated = summary.str();
            }
            link->pending_video_bytes.store(
                static_cast<std::uint64_t>(
                    link->session->pending_video_bytes()),
                std::memory_order_relaxed);
            const bool snap_input = link->session->input_injection_intent();
            const bool snap_clipboard =
                link->session->clipboard_sync_negotiated();
            link->cached_work_mode.store(
                static_cast<std::int32_t>(link->session->work_mode()),
                std::memory_order_relaxed);
            const auto quality = link->session->stream_quality();
            const auto quality_rev = link->session->stream_quality_revision();
            (void)link->session->take_color_profile_messages();
            const auto color_profile = link->session->color_profile();
            const auto color_rev = link->session->color_profile_revision();
            {
              std::lock_guard snap_lock(link->snapshot_mutex);
              link->cached_quality_preset =
                  static_cast<std::int32_t>(quality.preset);
              link->cached_max_bitrate_mbps =
                  static_cast<std::int32_t>(quality.max_bitrate_mbps);
              link->cached_quality_revision = quality_rev;
              link->cached_color_profile_mode =
                  static_cast<std::int32_t>(color_profile.color_mode);
              link->cached_dynamic_range_mode =
                  static_cast<std::int32_t>(color_profile.dynamic_range_mode);
              link->cached_color_profile_revision = color_rev;
            }
            mic_ctrl_batch = link->session->take_mic_control_messages();
            uplink_batch = link->session->take_uplink_audio_frames();
            const auto readiness_batch =
                link->session->take_session_readiness_messages();
            for (const auto &rmsg : readiness_batch) {
              link->cached_readiness_stage.store(
                  static_cast<std::uint8_t>(rmsg.stage),
                  std::memory_order_relaxed);
              link->cached_surface_generation.store(rmsg.surface_generation,
                                                    std::memory_order_relaxed);
              if ((rmsg.flags & deskmate::protocol::kReadinessFlagLegacyPeer) !=
                  0) {
                link->cached_peer_is_legacy.store(true,
                                                  std::memory_order_relaxed);
              }
            }
            if (link->session->peer_capabilities().has_value()) {
              std::uint16_t peer_caps = 0;
              if (link->session->peer_supports_clipboard_sync()) {
                peer_caps |= deskmate::protocol::kInputCapClipboardSync;
              }
              if (link->session->peer_supports_readiness_feedback()) {
                peer_caps |= deskmate::protocol::kInputCapReadinessFeedback;
              }
              if (link->session->peer_supports_input_share()) {
                peer_caps |= deskmate::protocol::kInputCapInputShare;
              }
              link->cached_peer_protocol_caps.store(peer_caps,
                                                    std::memory_order_relaxed);
              if (!link->session->peer_supports_readiness_feedback()) {
                link->cached_peer_is_legacy.store(true,
                                                  std::memory_order_relaxed);
              }
            }
            std::string snap_platform(
                deskmate::protocol::client_platform_name(
                    link->session->peer_platform()));
            {
              std::lock_guard snap_lock(link->snapshot_mutex);
              const auto hello_now = std::chrono::steady_clock::now();
              if (snap_state == "awaiting_client_hello") {
                if (!link->awaiting_client_hello_active) {
                  link->awaiting_client_hello_active = true;
                  link->awaiting_client_hello_since = hello_now;
                }
              } else if (snap_state != "starting" && snap_state != "idle") {
                link->awaiting_client_hello_active = false;
                link->awaiting_client_hello_since = {};
              }
              link->cached_state = std::move(snap_state);
              link->cached_negotiated = std::move(snap_negotiated);
              const bool prev_known =
                  !link->cached_client_platform.empty() &&
                  link->cached_client_platform != "unknown";
              const bool next_known =
                  !snap_platform.empty() && snap_platform != "unknown";
              if (next_known &&
                  (!prev_known ||
                   link->cached_client_platform != snap_platform)) {
                platform_became_known = true;
              }
              link->cached_client_platform = std::move(snap_platform);
              link->cached_input_enabled = snap_input;
              link->cached_clipboard_sync_negotiated = snap_clipboard;
            }
          } else {
            link->needs_keyframe.store(false);
            link->keyframe_request_id.store(0);
          }
          if (terminal && link->session->failure().has_value()) {
            failure_code = link->session->failure();
            failure = std::string(
                deskmate::protocol::session_failure_name(*failure_code));
          }
          need_publish_intent =
              (link->pending_capture_intent >= 0 ||
               link->pending_input_intent >= 0);
          link->pending_capture_intent = -1;
          link->pending_input_intent = -1;
        }
      }
      // Handle mic control messages and uplink PCM outside session_mutex so
      // single-owner arbitration can safely lock other links without ABBA
      // deadlock while preserving exact FIFO ordering (e.g. Start -> Mute).
      for (const auto &mmsg : mic_ctrl_batch) {
        handle_mic_control_message_locked(link, mmsg);
      }
      if (!uplink_batch.empty()) {
        const bool active_owner =
            link->mic_enabled.load(std::memory_order_acquire) &&
            !link->mic_muted.load(std::memory_order_acquire) &&
            link->bridge->active_mic_link_id.load(std::memory_order_acquire) ==
                link->link_id;
        if (active_owner) {
          std::string shm_error;
          bool shm_ok = false;
          float peak_rms = 0.0F;
          {
            std::lock_guard mic_lock(link->bridge->virtual_mic_mutex);
            shm_ok = ensure_virtual_mic_shm_open_locked(link->bridge,
                                                        &shm_error);
            if (shm_ok) {
              for (const auto &received : uplink_batch) {
                if (received.frame.codec !=
                        deskmate::protocol::AudioCodec::PcmS16Le ||
                    received.frame.data.empty()) {
                  continue;
                }
                const float rms =
                    link->bridge->virtual_mic_shm.write_pcm_s16le(
                        received.frame.data.data(), received.frame.data.size(),
                        received.frame.sample_rate_hz,
                        received.frame.channels);
                if (rms > peak_rms) peak_rms = rms;
              }
            }
          }
          if (!shm_ok) {
            link->log("[virtual-mic] runtime shm open failed: " + shm_error +
                      "; stopping active mic source");
            bool sent_stop = false;
            {
              std::lock_guard owner_lock(link->bridge->mic_owner_mutex);
              if (link->bridge->active_mic_link_id.load(
                      std::memory_order_acquire) == link->link_id) {
                {
                  std::lock_guard lock(link->session_mutex);
                  if (link->session != nullptr) {
                    deskmate::protocol::MicControlMessage stop_msg{};
                    stop_msg.command =
                        deskmate::protocol::MicControlCommand::Stop;
                    stop_msg.flags = 0;
                    stop_msg.sample_rate_hz = 48000U;
                    stop_msg.channels = 1U;
                    sent_stop = link->session->send_mic_control(stop_msg) ==
                                deskmate::protocol::SessionCommandStatus::Ok;
                  }
                }
                link->mic_enabled.store(false, std::memory_order_release);
                link->mic_muted.store(false, std::memory_order_release);
                link->mic_aec_ns_enabled.store(false,
                                               std::memory_order_release);
                link->mic_rms_level.store(0.0F, std::memory_order_release);
                link->mic_last_frame_ns.store(0ULL, std::memory_order_release);
                link->bridge->active_mic_link_id.store(
                    0ULL, std::memory_order_release);
                ++link->bridge->mic_owner_gen;
                std::lock_guard mic_lock(link->bridge->virtual_mic_mutex);
                link->bridge->virtual_mic_shm.reset_silence();
              }
            }
            if (sent_stop) {
              signal_link_tx_wakeup(link);
            }
          } else {
            const float prev =
                link->mic_rms_level.load(std::memory_order_relaxed);
            const float smoothed = std::max(peak_rms, prev * 0.65F);
            link->mic_rms_level.store(smoothed, std::memory_order_relaxed);
            link->mic_last_frame_ns.store(
                deskmate::macos_mic::monotonic_now_ns(),
                std::memory_order_relaxed);
          }
        }
      } else if (link->mic_enabled.load(std::memory_order_relaxed)) {
        const auto last_ns =
            link->mic_last_frame_ns.load(std::memory_order_relaxed);
        const auto now_ns = deskmate::macos_mic::monotonic_now_ns();
        if (last_ns > 0ULL && now_ns > last_ns &&
            (now_ns - last_ns) > 120'000'000ULL) {
          const float prev =
              link->mic_rms_level.load(std::memory_order_relaxed);
          link->mic_rms_level.store(prev * 0.7F, std::memory_order_relaxed);
        }
      }
      // B1 & M1: session_mutex is released; validate against generation and
      // silenced state captured BEFORE session->pump() under
      // lan_mutex -> input_mutex.
      bool should_dispatch_input = false;
      if (!ordered_input_batch.empty() || !pending_pen_batch.empty()) {
        std::lock_guard lan_lock(bridge->lan_mutex);
        std::lock_guard input_lock(link->input_mutex);
        const bool link_silenced = link->is_link_silenced();
        const std::uint64_t current_gen =
            link->arbiter_generation.load(std::memory_order_acquire);
        const bool valid_gen =
            (!silenced_before_pump && !link_silenced &&
             current_gen == gen_before_pump);
        if (valid_gen) {
          input_arbiter_gen = gen_before_pump;
          for (const auto &item : ordered_input_batch) {
            if (link->pending_inputs.size() >= 512) {
              link->pending_inputs.pop_front();
            }
            if (item.is_text) {
              link->pending_inputs.push_back(DeviceLink::QueuedInputItem{
                  {}, gen_before_pump, true, item.text.text});
            } else {
              link->pending_inputs.push_back(DeviceLink::QueuedInputItem{
                  item.input, gen_before_pump, false, {}});
            }
          }
          for (const auto &pen : pending_pen_batch) {
            if (link->pending_pen_inputs.size() >= 512) {
              link->pending_pen_inputs.pop_front();
            }
            link->pending_pen_inputs.push_back(
                DeviceLink::QueuedPenInputItem{pen, gen_before_pump});
          }
          should_dispatch_input = true;
        }
      }
      if (session_ready != last_session_ready) {
        update_arbiter_session_ready(link, session_ready);
        last_session_ready = session_ready;
      }
      if (platform_became_known) {
        if (link->is_lan_link) {
          notify_arbiter_lan_updated(bridge, link);
        } else {
          notify_arbiter_usb_connected(bridge, link);
        }
      }
      if (need_publish_intent) {
        publish_authoritative_link_intent(bridge, link);
      }
      if (should_dispatch_input) {
        std::lock_guard lan_lock(bridge->lan_mutex);
        const bool link_silenced = link->is_link_silenced();
        const std::uint64_t current_gen =
            link->arbiter_generation.load(std::memory_order_acquire);
        if (link_silenced || current_gen != input_arbiter_gen) {
          should_dispatch_input = false;
        }
      }
      if (should_dispatch_input) {
        dispatch_input(bridge, link->link_id);
      }
      if (!clipboard_rx_batch.empty()) {
        for (const auto &clip : clipboard_rx_batch) {
          dispatch_clipboard(bridge, link->link_id, clip.text);
        }
      }
      const auto now = std::chrono::steady_clock::now();
      if (bridge->perf_trace && (now >= next_perf_log || terminal)) {
        next_perf_log = now + std::chrono::seconds(1);
        const auto timestamp_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count();
        std::fprintf(
            stderr,
            "[DEBUG-dm-fps] link=%llu wall_ms=%lld submitted=%llu queued=%llu "
            "idr_wait=%llu invalid=%llu other=%llu inactive=%llu backlog=%llu "
            "usb_bytes=%llu usb_timeouts=%llu usb_timeout_bytes=%llu "
            "bulk_errors=%llu terminal=%d\n",
            static_cast<unsigned long long>(link->link_id),
            static_cast<long long>(timestamp_ms),
            static_cast<unsigned long long>(link->frames_submitted.load()),
            static_cast<unsigned long long>(link->frames_sent.load()),
            static_cast<unsigned long long>(link->perf_idr_wait.load()),
            static_cast<unsigned long long>(link->perf_invalid.load()),
            static_cast<unsigned long long>(link->perf_other_rejected.load()),
            static_cast<unsigned long long>(link->perf_inactive.load()),
            static_cast<unsigned long long>(
                link->frames_dropped_backlog.load()),
            static_cast<unsigned long long>(link->tx_bytes.load()),
            static_cast<unsigned long long>(link->perf_write_timeouts.load()),
            static_cast<unsigned long long>(
                link->perf_write_timeout_bytes.load()),
            static_cast<unsigned long long>(link->bulk_errors.load()),
            terminal);
      }
      if (terminal) {
        break;
      }

      if (now >= next_status_log) {
        next_status_log = now + std::chrono::seconds(5);
        std::string state;
        std::string negotiated;
        {
          std::lock_guard lock(link->session_mutex);
          if (link->session != nullptr) {
            state = state_name(link->session->state());
            if (const auto &stream = link->session->active_video_stream();
                stream.has_value()) {
              std::ostringstream summary;
              summary << (stream->profile.encoder ==
                                  deskmate::protocol::VideoEncoder::Hevc
                              ? "hevc"
                              : "h264")
                      << " " << stream->profile.resolution.width << "x"
                      << stream->profile.resolution.height << "@"
                      << deskmate::protocol::format_refresh_hz(
                             stream->profile.resolution.refresh_hz);
              negotiated = summary.str();
            }
          }
        }
        if (state == "streaming") {
          handshake_failures = 0;
          link->clear_error();
        }
        std::string line =
            "[link " + std::to_string(link->link_id) + "] state=" + state +
            " rx=" + std::to_string(link->rx_bytes.load()) +
            "B tx=" + std::to_string(link->tx_bytes.load()) +
            "B sent=" + std::to_string(link->frames_sent.load()) + "/" +
            std::to_string(link->frames_submitted.load()) +
            " rej=" + std::to_string(link->frames_rejected.load()) +
            "(idr=" + std::to_string(link->perf_idr_wait.load()) +
            " inv=" + std::to_string(link->perf_invalid.load()) +
            " oth=" + std::to_string(link->perf_other_rejected.load()) +
            ") backlog=" +
            std::to_string(link->frames_dropped_backlog.load()) +
            " usbTimeout=" + std::to_string(link->perf_write_timeouts.load()) +
            " pending=" + std::to_string(link->pending_video_bytes.load()) +
            "B bulkErrors=" + std::to_string(link->bulk_errors.load());
        if (!negotiated.empty()) {
          line += " profile=" + negotiated;
        }
        if (state == "awaiting_client_hello") {
          line +=
              " (waiting for the device to allow the USB accessory, attempt " +
              std::to_string(handshake_failures + 1) + ")";
        }
        link->log(line);
      }
      if (!has_pending_output || write_blocked) {
        if (link->is_lan_link && link->lan_tcp_io != nullptr &&
            link->lan_wake_pipe[0] >= 0) {
          bool already_ready = false;
          {
            std::lock_guard video_lock(link->video_mutex);
            already_ready = link->stop_requested.load() ||
                            link->disconnect_requested.load() ||
                            link->bridge->stop_requested.load() ||
                            !link->video_queue.empty() ||
                            !link->audio_queue.empty() || link->rx_wakeup ||
                            link->tx_wakeup;
          }
          if (!already_ready) {
            struct pollfd pfds[2]{};
            nfds_t nfds = 0;
            pfds[nfds].fd = link->lan_wake_pipe[0];
            pfds[nfds].events = POLLIN;
            const nfds_t wake_idx = nfds++;
            const int tcp_fd = link->lan_tcp_io->native_handle();
            if (tcp_fd >= 0) {
              pfds[nfds].fd = tcp_fd;
              pfds[nfds].events = POLLIN | (write_blocked ? POLLOUT : 0);
              ++nfds;
            }
            const int timeout_ms = has_pending_output ? 2 : 5;
            const int rc = ::poll(pfds, nfds, timeout_ms);
            if (rc > 0 && (pfds[wake_idx].revents & POLLIN) != 0) {
              char drain_buf[64];
              for (int i = 0; i < 16; ++i) {
                const ssize_t n = ::read(link->lan_wake_pipe[0], drain_buf,
                                         sizeof(drain_buf));
                if (n <= 0) {
                  break;
                }
              }
            }
          }
        } else {
          const auto wait_duration =
              has_pending_output
                  ? (link->is_lan_link ? std::chrono::milliseconds(2)
                                       : std::chrono::milliseconds(1))
                  : std::chrono::milliseconds(5);
          std::unique_lock video_lock(link->video_mutex);
          link->wake_cv.wait_for(video_lock, wait_duration, [&link] {
            return link->stop_requested.load() ||
                   link->disconnect_requested.load() ||
                   link->bridge->stop_requested.load() ||
                   !link->video_queue.empty() || !link->audio_queue.empty() ||
                   link->rx_wakeup || link->tx_wakeup;
          });
        }
      }
    }

    update_arbiter_session_ready(link, false);
    if (stopped) {
      link->clear_error();
      break;
    }
    if (disconnected_by_policy) {
      link->clear_error();
      std::string dev_id;
      std::uint8_t bus = 0;
      std::uint8_t address = 0;
      {
        std::lock_guard snap_lock(link->snapshot_mutex);
        if (link->active_device_valid) {
          dev_id = link->active_device.id;
          bus = link->active_bus;
          address = link->active_address;
        }
      }
      const bool enter_standby =
          !dev_id.empty() && !is_device_blocked(bridge, dev_id) &&
          is_device_manually_disconnected(bridge, dev_id) &&
          link->handle != nullptr && link->io != nullptr;
      if (!enter_standby) {
        std::string skip_reason =
            dev_id.empty()
                ? "skipped:no_id"
                : (is_device_blocked(bridge, dev_id)
                       ? "skipped:blocked"
                       : (!is_device_manually_disconnected(bridge, dev_id)
                              ? "skipped:not_manual"
                              : "skipped:no_io"));
        {
          std::lock_guard snap_lock(bridge->snapshot_mutex);
          bridge->last_standby_status = skip_reason;
        }
        link->log("[link " + std::to_string(link->link_id) +
                  "] disconnected device by host policy (" + skip_reason + ")");
        break;
      }

      {
        std::lock_guard snap_lock(bridge->snapshot_mutex);
        bridge->last_standby_status = "active";
        bridge->last_recent_disconnect.valid = true;
        bridge->last_recent_disconnect.reason = "host_disconnect";
        bridge->last_recent_disconnect.generation =
            link->session_generation.load(std::memory_order_relaxed);
        bridge->last_recent_disconnect.link_id = link->link_id;
        bridge->last_recent_disconnect.at_unix_ms =
            static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count());
      }
      link->log(
          "[link " + std::to_string(link->link_id) +
          "] disconnected by host policy; keeping USB standby for "
          "device-initiated reconnect");
      publish_authoritative_link_intent(bridge, link, /*force_disable=*/true);
      {
        std::lock_guard lock(link->session_mutex);
        link->needs_keyframe.store(false);
        link->keyframe_request_id.store(0);
        link->negotiated_width.store(0);
        link->negotiated_height.store(0);
        link->negotiated_refresh_hz.store(0);
        link->negotiated_codec.store(0);
        link->negotiated_pixel_format.store(0);
      {
        std::lock_guard snap_lock(link->snapshot_mutex);
        link->cached_color_profile_mode = 0;
        link->cached_dynamic_range_mode = 0;
        link->cached_color_profile_revision = 0;
      }
        link->max_supported_refresh_hz.store(0);
        link->pending_capture_intent = -1;
        link->pending_input_intent = -1;
        link->mic_enabled.store(false, std::memory_order_release);
        link->mic_muted.store(false, std::memory_order_release);
        link->mic_permission_denied.store(false, std::memory_order_release);
        link->mic_aec_ns_enabled.store(false, std::memory_order_release);
        link->mic_rms_level.store(0.0F, std::memory_order_release);
        link->mic_last_frame_ns.store(0ULL, std::memory_order_release);
        link->session.reset();
      }
      clear_mic_owner_if_matches(bridge, link->link_id);
      {
        std::lock_guard lock(link->input_mutex);
        link->pending_inputs.clear();
        link->pending_pen_inputs.clear();
      }
      {
        std::lock_guard lock(link->video_mutex);
        link->video_queue.clear();
        link->audio_queue.clear();
      }
      {
        std::lock_guard lock(link->snapshot_mutex);
        link->cached_state = "disconnected";
        link->cached_negotiated = "none";
        link->cached_client_platform = "unknown";
        link->cached_input_enabled = false;
        link->cached_clipboard_sync_negotiated = false;
      }
      {
        std::lock_guard lock(bridge->links_mutex);
        bridge->links.erase(link->link_id);
        bridge->standby_links.push_back(link);
      }
      {
        std::lock_guard lock(bridge->discovery_mutex);
        bridge->discovery_wakeup = true;
      }
      bridge->discovery_cv.notify_one();

      wait_stop_or_link(link, std::chrono::milliseconds(200));
      if (link->io != nullptr) {
        link->io->drain_rx();
      }

      bool resume_from_standby = false;
      int standby_io_rebuilds = 0;
      const char *standby_exit_reason = "stopped";
      while (!link->stop_requested.load() && !bridge->stop_requested.load() &&
             !is_device_blocked(bridge, dev_id)) {
        if (link->io == nullptr || link->io->is_device_gone()) {
          standby_exit_reason = "io_gone";
          break;
        }
        if (link->reconnect_requested.exchange(false) ||
            link->io->consume_until_client_hello()) {
          resume_from_standby = true;
          break;
        }
        if (link->io->is_in_failed()) {
          if (!is_accessory_present_at(bridge->context, bus, address)) {
            standby_exit_reason = "accessory_absent";
            break;
          }
          if (standby_io_rebuilds >= 3) {
            standby_exit_reason = "io_in_failed_limit";
            break;
          }
          ++standby_io_rebuilds;
          link->log("[link " + std::to_string(link->link_id) +
                    "] standby Bulk IN failed; re-arming Bulk IN (" +
                    std::to_string(standby_io_rebuilds) + "/3)");
          recreate_link_io(link);
          continue;
        }
        std::unique_lock video_lock(link->video_mutex);
        link->wake_cv.wait_for(video_lock, std::chrono::milliseconds(150),
                               [&link] {
                                 return link->stop_requested.load() ||
                                        link->bridge->stop_requested.load() ||
                                        link->reconnect_requested.load() ||
                                        link->rx_wakeup;
                               });
        link->rx_wakeup = false;
      }

      if (!resume_from_standby) {
        if (is_device_blocked(bridge, dev_id)) {
          standby_exit_reason = "blocked";
        }
        {
          std::lock_guard snap_lock(bridge->snapshot_mutex);
          bridge->last_standby_status =
              std::string("ended:") + standby_exit_reason;
          bridge->last_recent_disconnect.valid = true;
          bridge->last_recent_disconnect.reason = standby_exit_reason;
          bridge->last_recent_disconnect.generation =
              link->session_generation.load(std::memory_order_relaxed);
          bridge->last_recent_disconnect.link_id = link->link_id;
          bridge->last_recent_disconnect.at_unix_ms =
              static_cast<std::uint64_t>(
                  std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::system_clock::now().time_since_epoch())
                      .count());
        }
        link->log("[link " + std::to_string(link->link_id) +
                  "] standby ended (" + std::string(standby_exit_reason) + ")");
        break;
      }
      link->reconnect_started_at = std::chrono::steady_clock::now();
      {
        std::lock_guard snap_lock(bridge->snapshot_mutex);
        bridge->last_standby_status = "resumed";
        bridge->last_reconnect_source = "standby_resume";
      }

      std::uint64_t old_id = link->link_id;
      std::uint64_t next_id = 0;
      {
        std::lock_guard lock(bridge->links_mutex);
        bridge->standby_links.erase(
            std::remove(bridge->standby_links.begin(),
                        bridge->standby_links.end(), link),
            bridge->standby_links.end());
        next_id = bridge->next_link_id++;
        link->link_id = next_id;
        bridge->links.emplace(next_id, link);
      }
      update_arbiter_usb_link_id(bridge, link, old_id, next_id);
      {
        std::lock_guard lock(bridge->device_policy_mutex);
        bridge->manually_disconnected_ids.erase(dev_id);
        bridge->manually_disconnected_names.erase(dev_id);
        bridge->passively_disconnected_reasons.erase(dev_id);
      }
      {
        std::lock_guard snap_lock(bridge->snapshot_mutex);
        auto erase_pair = [&dev_id](std::vector<std::string> &ids,
                                    std::vector<std::string> &names) {
          for (std::size_t i = ids.size(); i > 0; --i) {
            if (ids[i - 1] == dev_id) {
              ids.erase(ids.begin() + static_cast<std::ptrdiff_t>(i - 1));
              if (i - 1 < names.size()) {
                names.erase(names.begin() + static_cast<std::ptrdiff_t>(i - 1));
              }
            }
          }
        };
        erase_pair(bridge->manually_disconnected_device_ids,
                   bridge->manually_disconnected_device_names);
      }
      {
        std::lock_guard lock(bridge->discovery_mutex);
        bridge->discovery_wakeup = true;
      }
      bridge->discovery_cv.notify_one();

      if (link->io != nullptr) {
        link->io->clear_out_failure();
      }
      link->clear_error();
      link->reconnects.fetch_add(1);
      ++reconnect_attempts;
      link->last_reconnect_attempts.store(reconnect_attempts,
                                          std::memory_order_relaxed);
      {
        std::lock_guard snap_lock(bridge->snapshot_mutex);
        bridge->last_reconnect_attempts = reconnect_attempts;
        bridge->last_reconnect_source = "standby_resume";
      }
      link->log("[link " + std::to_string(next_id) +
                "] resuming from USB standby (device or host reconnect)");
      link_rx_start = link->rx_bytes.load();
      handshake_failures = 0;
      start_session(link);
      continue;
    }

    const bool is_system_sleep =
        (failure_code.has_value() &&
         *failure_code == deskmate::protocol::SessionFailure::SystemSleep) ||
        bridge->system_sleeping.load();
    const bool device_answered = link->rx_bytes.load() > link_rx_start;
    const bool same_link_restart =
        link->handle != nullptr && failure_code.has_value() &&
        deskmate::protocol::should_restart_session_on_same_link(
            *failure_code, device_answered);
    const bool handshake_retry =
        same_link_restart && !device_answered &&
        *failure_code != deskmate::protocol::SessionFailure::PeerReconnect;

    if (!is_system_sleep && same_link_restart) {
      std::uint8_t bus = 0;
      std::uint8_t address = 0;
      {
        std::lock_guard snap_lock(link->snapshot_mutex);
        bus = link->active_bus;
        address = link->active_address;
      }
      if (!is_accessory_present_at(bridge->context, bus, address)) {
        link->clear_error();
        link->log("[link " + std::to_string(link->link_id) +
                  "] accessory detached during session restart");
        break;
      }
      if (handshake_retry) {
        ++handshake_failures;
      } else {
        handshake_failures = 0;
      }
      link->reconnects.fetch_add(1);
      ++reconnect_attempts;
      link->last_reconnect_attempts.store(reconnect_attempts,
                                          std::memory_order_relaxed);
      {
        std::lock_guard snap_lock(bridge->snapshot_mutex);
        bridge->last_reconnect_attempts = reconnect_attempts;
        bridge->last_reconnect_source =
            failure.empty() ? "session_restart" : failure;
      }
      link->reconnect_started_at = std::chrono::steady_clock::now();
      {
        std::lock_guard snap_lock(bridge->snapshot_mutex);
        bridge->last_recent_disconnect.valid = true;
        bridge->last_recent_disconnect.reason =
            failure.empty() ? "session_terminated" : failure;
        bridge->last_recent_disconnect.generation =
            link->session_generation.load(std::memory_order_relaxed);
        bridge->last_recent_disconnect.link_id = link->link_id;
        bridge->last_recent_disconnect.at_unix_ms =
            static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count());
      }
      if (handshake_retry) {
        link->set_error(failure +
                        " (retrying the session, device has not answered)");
      } else {
        link->clear_error();
      }
      link->log("[link " + std::to_string(link->link_id) + "] session ended (" +
                failure + "); restarting handshake on the same USB link");
      link_rx_start = link->rx_bytes.load();
      recreate_link_io(link);
      start_session(link);
      wait_stop_or_link(link, std::chrono::milliseconds(200));
      continue;
    }

    if (is_system_sleep) {
      link->clear_error();
      link->log("[link " + std::to_string(link->link_id) +
                "] session stopped for system sleep");
      break;
    }

    const std::string passive_reason =
        failure.empty() ? "session terminated" : failure;
    {
      std::lock_guard snap_lock(bridge->snapshot_mutex);
      bridge->last_recent_disconnect.valid = true;
      bridge->last_recent_disconnect.reason = passive_reason;
      bridge->last_recent_disconnect.generation =
          link->session_generation.load(std::memory_order_relaxed);
      bridge->last_recent_disconnect.link_id = link->link_id;
      bridge->last_recent_disconnect.at_unix_ms =
          static_cast<std::uint64_t>(
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::system_clock::now().time_since_epoch())
                  .count());
    }
    {
      std::string dev_id;
      {
        std::lock_guard snap_lock(link->snapshot_mutex);
        if (link->active_device_valid) {
          dev_id = link->active_device.id;
        }
      }
      if (!dev_id.empty() && !is_device_blocked(bridge, dev_id) &&
          !is_device_manually_disconnected(bridge, dev_id)) {
        std::lock_guard lock(bridge->device_policy_mutex);
        bridge->passively_disconnected_reasons[dev_id] = passive_reason;
      }
    }
    link->set_error(passive_reason);
    break;
  }

  if (bridge->stop_requested.load()) {
    notify_peer_disconnect(link);
  }
  link->running.store(false);
  teardown_link(link);

  if (!bridge->stop_requested.load()) {
    {
      std::lock_guard lock(bridge->links_mutex);
      bridge->links.erase(link->link_id);
      bridge->standby_links.erase(
          std::remove(bridge->standby_links.begin(),
                      bridge->standby_links.end(), link),
          bridge->standby_links.end());
      bridge->finished_links.push_back(link);
    }
    {
      std::lock_guard lock(bridge->discovery_mutex);
      bridge->discovery_wakeup = true;
    }
    bridge->discovery_cv.notify_one();
  }
}

}  // namespace deskmate::macos_bridge
