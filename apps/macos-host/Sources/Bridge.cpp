#include "BridgeInternal.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <sstream>

using namespace deskmate::macos_bridge;

namespace deskmate::macos_bridge {

void cleanup_legacy_virtual_mic_shm(DMBridge *bridge) {
  if (bridge == nullptr) {
    return;
  }
  std::string path_override;
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    path_override = bridge->legacy_mic_shm_path_override;
  }
  const char *target = path_override.empty()
                           ? deskmate::macos_mic::kLegacyMicShmPath
                           : path_override.c_str();
  const auto res = deskmate::macos_mic::cleanup_legacy_shm_file_detailed(target);
  if (!res.ok) {
    bridge->log(std::string("[virtual-mic] failed to remove legacy shm (") +
                target + "): errno=" + std::to_string(res.err_no) + " (" +
                std::strerror(res.err_no) + ")");
  } else if (res.removed) {
    bridge->log(std::string("[virtual-mic] removed legacy shm: ") + target);
  }
}

bool ensure_virtual_mic_shm_open_locked(DMBridge *bridge,
                                        std::string *error_out) {
  if (bridge == nullptr) {
    if (error_out != nullptr) {
      *error_out = "bridge_null";
    }
    return false;
  }
  const char *override_path = bridge->virtual_mic_shm_path_override.empty()
                                  ? nullptr
                                  : bridge->virtual_mic_shm_path_override.c_str();
  if (bridge->virtual_mic_shm.is_open()) {
    if (bridge->virtual_mic_shm.matches_path_inode(override_path)) {
      return true;
    }
    bridge->virtual_mic_shm.close();
  }
  if (bridge->virtual_mic_shm.open(/*create_if_missing=*/false, override_path)) {
    bridge->virtual_mic_last_error.clear();
    return true;
  }
  const auto err = bridge->virtual_mic_shm.last_error();
  const int err_no = bridge->virtual_mic_shm.last_errno();
  std::string detail =
      std::string(deskmate::macos_mic::shm_open_error_name(err));
  if (err_no != 0) {
    detail += " (errno=" + std::to_string(err_no) + ": " +
              std::strerror(err_no) + ")";
  }
  bridge->virtual_mic_last_error = detail;
  if (error_out != nullptr) {
    *error_out = detail;
  }
  return false;
}

void clear_virtual_mic_owner_and_silence_locked(DMBridge *bridge,
                                                std::uint64_t cleared_gen) {
  if (bridge == nullptr) {
    return;
  }
  bridge->virtual_mic_owner_link_id = 0ULL;
  bridge->virtual_mic_owner_gen = cleared_gen;
  bridge->virtual_mic_shm.reset_silence();
  bridge->virtual_mic_shm.set_muted(false);
}

void activate_virtual_mic_owner_locked(DMBridge *bridge, std::uint64_t link_id,
                                       std::uint64_t owner_gen) {
  if (bridge == nullptr) {
    return;
  }
  bridge->virtual_mic_shm.reset_silence();
  bridge->virtual_mic_owner_link_id = link_id;
  bridge->virtual_mic_owner_gen = owner_gen;
  bridge->virtual_mic_shm.set_active(true);
  bridge->virtual_mic_shm.set_muted(false);
}

bool write_uplink_pcm_batch_if_owner(
    const std::shared_ptr<DeviceLink> &link, std::uint64_t expected_gen,
    const std::vector<deskmate::protocol::ReceivedAudioFrame> &uplink_batch,
    bool *shm_ok_out, std::string *shm_error_out) {
  if (shm_ok_out != nullptr) {
    *shm_ok_out = true;
  }
  if (link == nullptr || link->bridge == nullptr || expected_gen == 0ULL ||
      uplink_batch.empty()) {
    return false;
  }
  DMBridge *bridge = link->bridge;
  std::lock_guard mic_lock(bridge->virtual_mic_mutex);
  const auto is_still_owner = [&]() noexcept {
    return bridge->virtual_mic_owner_link_id == link->link_id &&
           bridge->virtual_mic_owner_gen == expected_gen &&
           link->mic_enabled.load(std::memory_order_acquire) &&
           !link->mic_muted.load(std::memory_order_acquire) &&
           link->mic_owner_gen.load(std::memory_order_acquire) == expected_gen;
  };
  if (!is_still_owner()) {
    return false;
  }
  std::string local_err;
  const bool shm_ok = ensure_virtual_mic_shm_open_locked(
      bridge, shm_error_out != nullptr ? shm_error_out : &local_err);
  if (shm_ok_out != nullptr) {
    *shm_ok_out = shm_ok;
  }
  if (!shm_ok) {
    return true;
  }
  float peak_rms = 0.0F;
  bool wrote_any = false;
  for (const auto &received : uplink_batch) {
    if (!is_still_owner()) {
      return false;
    }
    if (received.frame.codec != deskmate::protocol::AudioCodec::PcmS16Le ||
        received.frame.data.empty()) {
      continue;
    }
    const float rms = bridge->virtual_mic_shm.write_pcm_s16le(
        received.frame.data.data(), received.frame.data.size(),
        received.frame.sample_rate_hz, received.frame.channels);
    wrote_any = true;
    if (rms > peak_rms) {
      peak_rms = rms;
    }
  }
  if (wrote_any && is_still_owner()) {
    const float prev = link->mic_rms_level.load(std::memory_order_relaxed);
    const float smoothed = std::max(peak_rms, prev * 0.65F);
    link->mic_rms_level.store(smoothed, std::memory_order_relaxed);
    link->mic_last_frame_ns.store(deskmate::macos_mic::monotonic_now_ns(),
                                  std::memory_order_relaxed);
  }
  return true;
}

bool is_session_alive_for_deferred_mic_stop(
    const deskmate::protocol::HostSession *session) noexcept {
  if (session == nullptr || session->is_terminal()) {
    return false;
  }
  const auto st = session->state();
  return st != deskmate::protocol::SessionState::Idle &&
         st != deskmate::protocol::SessionState::Stopping &&
         st != deskmate::protocol::SessionState::Stopped &&
         st != deskmate::protocol::SessionState::Failed;
}

void stop_other_active_mic_links_locked(
    DMBridge *bridge, std::uint64_t keep_link_id, std::uint32_t eff_rate,
    std::uint8_t eff_channels,
    std::vector<std::shared_ptr<DeviceLink>> &stopped_links_out) {
  if (bridge == nullptr) {
    return;
  }
  // Caller must hold bridge->mic_owner_mutex and must NOT hold links_mutex,
  // any link->session_mutex, or virtual_mic_mutex.
  // Enforce single active mic source: before starting a new device, explicitly
  // send Stop to any other active link, clear its UI/RMS state, and zero the
  // HAL shared ring so no stale PCM leaks across device switches.
  const std::uint64_t prev_owner =
      bridge->active_mic_link_id.load(std::memory_order_acquire);
  const bool switching_source =
      (prev_owner != 0ULL && prev_owner != keep_link_id);
  const auto all_links = snapshot_links(bridge);
  bool stopped_any_other = false;
  for (const auto &other : all_links) {
    if (other == nullptr || other->link_id == keep_link_id) {
      continue;
    }
    const bool was_other_active =
        other->link_id == prev_owner ||
        other->mic_enabled.load(std::memory_order_acquire);
    if (!was_other_active) {
      continue;
    }
    stopped_any_other = true;
    bool stop_sent = false;
    bool defer_stop = false;
    {
      std::lock_guard lock(other->session_mutex);
      if (other->session != nullptr) {
        deskmate::protocol::MicControlMessage stop_msg{};
        stop_msg.command = deskmate::protocol::MicControlCommand::Stop;
        stop_msg.flags = 0;
        stop_msg.sample_rate_hz = eff_rate;
        stop_msg.channels = eff_channels;
        stop_sent = other->session->send_mic_control(stop_msg) ==
                    deskmate::protocol::SessionCommandStatus::Ok;
        if (!stop_sent &&
            is_session_alive_for_deferred_mic_stop(other->session.get())) {
          defer_stop = true;
        }
      }
    }
    other->mic_stop_pending.store(defer_stop && !stop_sent,
                                  std::memory_order_release);
    store_link_mic_off_fields(*other);
    stopped_links_out.push_back(other);
  }
  if (switching_source || stopped_any_other) {
    const std::uint64_t cleared_gen = ++bridge->mic_owner_gen;
    bridge->active_mic_link_id.store(0ULL, std::memory_order_release);
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    clear_virtual_mic_owner_and_silence_locked(bridge, cleared_gen);
  }
}

void stop_other_active_mic_links(DMBridge *bridge, std::uint64_t keep_link_id,
                                 std::uint32_t eff_rate,
                                 std::uint8_t eff_channels) {
  if (bridge == nullptr) {
    return;
  }
  std::vector<std::shared_ptr<DeviceLink>> stopped_links;
  {
    std::lock_guard owner_lock(bridge->mic_owner_mutex);
    stop_other_active_mic_links_locked(bridge, keep_link_id, eff_rate,
                                       eff_channels, stopped_links);
  }
  for (const auto &other : stopped_links) {
    signal_link_tx_wakeup(other);
  }
}

void clear_mic_owner_if_matches(DMBridge *bridge, std::uint64_t link_id) {
  if (bridge == nullptr) {
    return;
  }
  std::lock_guard owner_lock(bridge->mic_owner_mutex);
  if (bridge->active_mic_link_id.load(std::memory_order_acquire) == link_id) {
    const std::uint64_t cleared_gen = ++bridge->mic_owner_gen;
    bridge->active_mic_link_id.store(0ULL, std::memory_order_release);
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    clear_virtual_mic_owner_and_silence_locked(bridge, cleared_gen);
  }
}

}  // namespace deskmate::macos_bridge

namespace {

void publish_taken_intents(
    DMBridge *bridge, const std::shared_ptr<DeviceLink> &link,
    std::pair<int32_t, int32_t> intents) {
  if (intents.first >= 0 || intents.second >= 0) {
    publish_authoritative_link_intent(bridge, link);
  }
}

int32_t send_stream_reconfigure_locked(
    const std::shared_ptr<DeviceLink> &link,
    const deskmate::protocol::StreamProfile &profile,
    std::uint32_t current_video_stream_id, int32_t success_value) {
  std::uint32_t next_stream_id = random_nonzero_u32();
  if (next_stream_id == current_video_stream_id) {
    next_stream_id = (next_stream_id ^ 0x5A5A5A5AU) | 1U;
  }
  const std::uint32_t next_config_id = ++link->next_config_id;
  if (link->session->reconfigure(profile, next_config_id, next_stream_id) !=
      deskmate::protocol::SessionCommandStatus::Ok) {
    return 0;
  }
  return success_value;
}

int32_t load_negotiated_field_for_link(
    DMBridge *bridge, uint64_t link_id,
    const std::atomic<int32_t> DeviceLink::*field) {
  auto link = find_link(bridge, link_id);
  return link != nullptr ? (link.get()->*field).load() : 0;
}

bool bridge_hdr10_p010_enabled(const DMBridge *bridge) noexcept {
  return bridge != nullptr && bridge->config.prefer_hevc != 0 &&
         bridge->config.supports_hdr10_p010 != 0;
}

uint16_t apply_hdr10_capability_gate(const DMBridge *bridge,
                                     uint16_t input_capabilities) noexcept {
  if (bridge_hdr10_p010_enabled(bridge)) {
    return static_cast<uint16_t>(input_capabilities |
                                 deskmate::protocol::kInputCapHdr10);
  }
  return static_cast<uint16_t>(
      input_capabilities &
      static_cast<uint16_t>(~deskmate::protocol::kInputCapHdr10));
}

const char *idr_reason_name(
    deskmate::protocol::IdrRequestReason reason) noexcept {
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

namespace {
template <typename Cb, typename CbMember, typename CtxMember>
void store_callback_pair(DMBridge *bridge, CbMember cb_member,
                         CtxMember ctx_member, Cb callback, void *context) {
  if (bridge == nullptr) {
    return;
  }
  (bridge->*cb_member) = callback;
  (bridge->*ctx_member) = context;
}
}  // namespace

namespace {
int32_t load_negotiated_field_first(
    DMBridge *bridge, std::atomic<int32_t> DeviceLink::*field) {
  auto link = first_link(bridge);
  return link != nullptr ? (link.get()->*field).load() : 0;
}
}  // namespace

extern "C" {

DMBridge *dm_bridge_create(const DMBridgeConfig *config) {
  auto *bridge = new DMBridge();
  if (config != nullptr) {
    bridge->config = *config;
  }
  bridge->auto_match_resolution.store(
      bridge->config.auto_match_device_resolution != 0);
  if (bridge->config.width <= 0) {
    bridge->config.width = 2800;
  }
  if (bridge->config.height <= 0) {
    bridge->config.height = 1840;
  }
  if (bridge->config.refresh_hz <= 0) {
    bridge->config.refresh_hz = 60;
  }
  bridge->host_capabilities.input_capabilities = apply_hdr10_capability_gate(
      bridge, bridge->host_capabilities.input_capabilities);
  if (libusb_init(&bridge->context) != LIBUSB_SUCCESS) {
    bridge->context = nullptr;
  }
  cleanup_legacy_virtual_mic_shm(bridge);
  return bridge;
}

void dm_bridge_set_auto_match_resolution(DMBridge *bridge, int32_t enabled) {
  if (bridge == nullptr) {
    return;
  }
  bridge->auto_match_resolution.store(enabled != 0);
}

void dm_bridge_set_host_name(DMBridge *bridge, const char *host_name) {
  if (bridge == nullptr) {
    return;
  }
  const std::string next_name = host_name != nullptr ? host_name : "";
  {
    std::lock_guard lock(bridge->host_identity_mutex);
    bridge->host_display_name = next_name;
  }
  update_lan_host_name(bridge, next_name);
}

void dm_bridge_set_host_capabilities(DMBridge *bridge, uint8_t host_os,
                                     uint8_t trackpad_backend,
                                     uint16_t input_capabilities) {
  if (bridge == nullptr) {
    return;
  }
  deskmate::protocol::HostCapabilities caps;
  caps.host_os = static_cast<deskmate::protocol::HostOs>(host_os);
  caps.trackpad_backend =
      static_cast<deskmate::protocol::TrackpadBackend>(trackpad_backend);
  caps.input_capabilities =
      apply_hdr10_capability_gate(bridge, input_capabilities);
  {
    std::lock_guard lock(bridge->host_identity_mutex);
    bridge->host_capabilities = caps;
  }
  const auto links = snapshot_links(bridge);
  for (const auto &link : links) {
    std::lock_guard lock(link->session_mutex);
    if (link->session != nullptr) {
      link->session->set_host_capabilities(caps);
    }
  }
}

void dm_bridge_set_mirror_available(DMBridge *bridge, int32_t available) {
  if (bridge == nullptr) {
    return;
  }
  const bool next = available != 0;
  bridge->mirror_available.store(next);
  const auto links = snapshot_links(bridge);
  for (const auto &link : links) {
    std::lock_guard lock(link->session_mutex);
    if (link->session != nullptr) {
      link->session->set_mirror_available(next);
    }
  }
}

int32_t dm_bridge_link_work_mode(DMBridge *bridge, uint64_t link_id) {
  auto link = find_link(bridge, link_id);
  return link != nullptr ? link->cached_work_mode.load() : 1;
}

int32_t dm_bridge_set_link_work_mode(DMBridge *bridge, uint64_t link_id,
                                     int32_t mode) {
  auto link = find_link(bridge, link_id);
  if (link == nullptr || mode < 1 || mode > 4) {
    return -1;
  }
  int32_t result = -1;
  std::pair<int32_t, int32_t> dispatch_intents = {-1, -1};
  {
    std::lock_guard lock(link->session_mutex);
    if (link->session == nullptr) {
      return -1;
    }
    const auto status = link->session->set_work_mode(
        static_cast<deskmate::protocol::WorkMode>(mode));
    if (status == deskmate::protocol::SessionCommandStatus::Ok) {
      link->cached_work_mode.store(mode, std::memory_order_relaxed);
      result = 0;
    } else if (status == deskmate::protocol::SessionCommandStatus::Duplicate) {
      result = 1;
    } else if (status ==
               deskmate::protocol::SessionCommandStatus::DisplayUnavailable) {
      result = -2;
    }
    dispatch_intents = take_pending_intents_locked(*link);
  }
  publish_taken_intents(bridge, link, dispatch_intents);
  if (result == 0) {
    signal_link_tx_wakeup(link);
  }
  return result;
}

int32_t dm_bridge_send_tablet_target_info_for_link(DMBridge *bridge,
                                                   uint64_t link_id,
                                                   uint32_t target_width_px,
                                                   uint32_t target_height_px) {
  auto link = find_link(bridge, link_id);
  if (link == nullptr || target_width_px == 0 || target_height_px == 0) {
    return -1;
  }
  int32_t result = -1;
  {
    std::lock_guard lock(link->session_mutex);
    if (link->session == nullptr) {
      return -1;
    }
    deskmate::protocol::TabletTargetInfoMessage info{};
    info.flags = 0;
    info.target_width_px = target_width_px;
    info.target_height_px = target_height_px;
    if (link->session->send_tablet_target_info(info) ==
        deskmate::protocol::SessionCommandStatus::Ok) {
      result = 0;
    }
  }
  if (result == 0) {
    signal_link_tx_wakeup(link);
  }
  return result;
}

int32_t dm_bridge_link_stream_quality(DMBridge *bridge, uint64_t link_id,
                                      int32_t *preset_out,
                                      int32_t *max_bitrate_mbps_out,
                                      uint64_t *revision_out) {
  return dm_bridge_quality_state_for_link(bridge, link_id, preset_out,
                                          max_bitrate_mbps_out, revision_out);
}

int32_t dm_bridge_quality_state_for_link(DMBridge *bridge, uint64_t link_id,
                                         int32_t *preset_out,
                                         int32_t *max_bitrate_mbps_out,
                                         uint64_t *revision_out) {
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  std::lock_guard snap_lock(link->snapshot_mutex);
  if (preset_out != nullptr) {
    *preset_out = link->cached_quality_preset;
  }
  if (max_bitrate_mbps_out != nullptr) {
    *max_bitrate_mbps_out = link->cached_max_bitrate_mbps;
  }
  if (revision_out != nullptr) {
    *revision_out = link->cached_quality_revision;
  }
  return 1;
}

int32_t dm_bridge_link_color_profile(DMBridge *bridge, uint64_t link_id,
                                     int32_t *mode_out,
                                     uint64_t *revision_out) {
  return dm_bridge_color_profile_state_for_link(bridge, link_id, mode_out,
                                                nullptr, revision_out);
}

int32_t dm_bridge_link_color_profile_ex(DMBridge *bridge, uint64_t link_id,
                                        int32_t *mode_out,
                                        int32_t *dynamic_range_mode_out,
                                        uint64_t *revision_out) {
  return dm_bridge_color_profile_state_for_link(
      bridge, link_id, mode_out, dynamic_range_mode_out, revision_out);
}

int32_t dm_bridge_color_profile_state_for_link(DMBridge *bridge,
                                               uint64_t link_id,
                                               int32_t *mode_out,
                                               int32_t *dynamic_range_raw_out,
                                               uint64_t *revision_out) {
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  std::lock_guard snap_lock(link->snapshot_mutex);
  if (mode_out != nullptr) {
    *mode_out = link->cached_color_profile_mode;
  }
  if (dynamic_range_raw_out != nullptr) {
    *dynamic_range_raw_out = link->cached_dynamic_range_mode;
  }
  if (revision_out != nullptr) {
    *revision_out = link->cached_color_profile_revision;
  }
  return 1;
}

int32_t dm_bridge_send_color_profile_ack_for_link(DMBridge *bridge,
                                                  uint64_t link_id,
                                                  int32_t effective_mode) {
  return dm_bridge_send_color_profile_ack_ex_for_link(
      bridge, link_id, effective_mode, 0, 0);
}

int32_t dm_bridge_send_color_profile_ack_ex_for_link(
    DMBridge *bridge, uint64_t link_id, int32_t effective_mode,
    int32_t effective_dynamic_range_mode, int32_t fallback_8bit) {
  auto link = find_link(bridge, link_id);
  if (link == nullptr || effective_mode < 0 || effective_mode > 2 ||
      effective_dynamic_range_mode < 0 || effective_dynamic_range_mode > 2) {
    return -1;
  }
  int32_t result = -1;
  {
    std::lock_guard lock(link->session_mutex);
    if (link->session == nullptr) {
      return -1;
    }
    deskmate::protocol::ColorProfileMessage ack{};
    ack.flags = static_cast<std::uint8_t>(
        deskmate::protocol::kColorProfileFlagAck |
        (fallback_8bit != 0 ? deskmate::protocol::kColorProfileFlagFallback8Bit
                            : 0U));
    ack.color_mode =
        static_cast<deskmate::protocol::ColorProfileMode>(effective_mode);
    ack.dynamic_range_mode = static_cast<deskmate::protocol::DynamicRangeMode>(
        effective_dynamic_range_mode);
    if (link->session->send_color_profile(ack) ==
        deskmate::protocol::SessionCommandStatus::Ok) {
      result = 0;
    }
  }
  if (result == 0) {
    signal_link_tx_wakeup(link);
  }
  return result;
}

int32_t dm_bridge_send_mic_control_for_link(DMBridge *bridge, uint64_t link_id,
                                            uint8_t command, uint8_t flags,
                                            uint32_t sample_rate_hz,
                                            uint8_t channels) {
  if (bridge == nullptr) {
    return -1;
  }
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return -1;
  }
  const auto cmd = static_cast<deskmate::protocol::MicControlCommand>(command);
  const std::uint32_t eff_rate = sample_rate_hz > 0 ? sample_rate_hz : 48000U;
  const std::uint8_t eff_channels = channels > 0 ? channels : 1U;

  // Before sending Start to mobile, clean up any legacy /tmp shm file and
  // strictly validate/open the least-privilege HAL shared ring. If SHM cannot
  // be opened, abort before sending Start, clear active owner/UI/RMS, and
  // return -2 so the UI prompts the user to reinstall or repair the driver.
  if (cmd == deskmate::protocol::MicControlCommand::Start) {
    cleanup_legacy_virtual_mic_shm(bridge);
    std::string shm_error;
    bool shm_ready = false;
    {
      std::lock_guard mic_lock(bridge->virtual_mic_mutex);
      shm_ready = ensure_virtual_mic_shm_open_locked(bridge, &shm_error);
    }
    if (!shm_ready) {
      bridge->log("[virtual-mic] cannot open shared ring before Start: " +
                  shm_error);
      dm_bridge_silence_virtual_mic(bridge);
      store_link_mic_off_fields(*link);
      return -2;
    }

    std::vector<std::shared_ptr<DeviceLink>> stopped_links;
    int32_t result = -1;
    {
      std::lock_guard owner_lock(bridge->mic_owner_mutex);
      stop_other_active_mic_links_locked(bridge, link_id, eff_rate,
                                         eff_channels, stopped_links);
      const std::uint64_t my_gen = ++bridge->mic_owner_gen;
      bridge->active_mic_link_id.store(link_id, std::memory_order_release);
      bool session_missing = false;
      {
        std::lock_guard lock(link->session_mutex);
        if (link->session == nullptr) {
          session_missing = true;
        } else {
          deskmate::protocol::MicControlMessage msg{};
          msg.command = cmd;
          msg.flags = flags;
          msg.sample_rate_hz = eff_rate;
          msg.channels = eff_channels;
          if (link->session->send_mic_control(msg) ==
              deskmate::protocol::SessionCommandStatus::Ok) {
            result = 0;
          }
        }
      }
      if (result == 0 &&
          bridge->active_mic_link_id.load(std::memory_order_acquire) ==
              link_id &&
          bridge->mic_owner_gen == my_gen) {
        {
          std::lock_guard mic_lock(bridge->virtual_mic_mutex);
          activate_virtual_mic_owner_locked(bridge, link_id, my_gen);
        }
        link->mic_stop_pending.store(false, std::memory_order_release);
        link->mic_owner_gen.store(my_gen, std::memory_order_release);
        link->mic_muted.store(false, std::memory_order_release);
        link->mic_permission_denied.store(false, std::memory_order_release);
        link->mic_enabled.store(true, std::memory_order_release);
      } else {
        // Roll back cleanly if starting the target link failed or was missing.
        store_link_mic_off_fields(*link);
        if (bridge->active_mic_link_id.load(std::memory_order_acquire) ==
                link_id &&
            bridge->mic_owner_gen == my_gen) {
          const std::uint64_t cleared_gen = ++bridge->mic_owner_gen;
          bridge->active_mic_link_id.store(0ULL, std::memory_order_release);
          std::lock_guard mic_lock(bridge->virtual_mic_mutex);
          clear_virtual_mic_owner_and_silence_locked(bridge, cleared_gen);
        }
        if (session_missing) {
          result = -1;
        }
      }
    }
    for (const auto &other : stopped_links) {
      signal_link_tx_wakeup(other);
    }
    if (result == 0) {
      signal_link_tx_wakeup(link);
    }
    return result;
  }

  // Stop always releases local ownership and silences the virtual mic
  // immediately. Return codes:
  //   0  -> Stop sent to device immediately
  //   1  -> Stop deferred (session alive but non-Streaming; latched
  //         mic_stop_pending to flush once session returns to Streaming)
  //  -1  -> Stop could not be sent (session missing or terminal)
  if (cmd == deskmate::protocol::MicControlCommand::Stop) {
    int32_t result = -1;
    bool sent_stop = false;
    bool defer_stop = false;
    {
      std::lock_guard owner_lock(bridge->mic_owner_mutex);
      {
        std::lock_guard lock(link->session_mutex);
        if (link->session != nullptr) {
          deskmate::protocol::MicControlMessage msg{};
          msg.command = cmd;
          msg.flags = flags;
          msg.sample_rate_hz = eff_rate;
          msg.channels = eff_channels;
          if (link->session->send_mic_control(msg) ==
              deskmate::protocol::SessionCommandStatus::Ok) {
            sent_stop = true;
            result = 0;
          } else if (is_session_alive_for_deferred_mic_stop(
                         link->session.get())) {
            defer_stop = true;
            result = 1;
          } else {
            result = -1;
          }
        }
      }
      link->mic_stop_pending.store(defer_stop && !sent_stop,
                                   std::memory_order_release);
      store_link_mic_off_fields(*link);
      if (bridge->active_mic_link_id.load(std::memory_order_acquire) ==
          link_id) {
        const std::uint64_t cleared_gen = ++bridge->mic_owner_gen;
        bridge->active_mic_link_id.store(0ULL, std::memory_order_release);
        std::lock_guard mic_lock(bridge->virtual_mic_mutex);
        clear_virtual_mic_owner_and_silence_locked(bridge, cleared_gen);
      }
    }
    if (sent_stop || defer_stop) {
      signal_link_tx_wakeup(link);
    }
    return result;
  }

  int32_t result = -1;
  {
    std::lock_guard owner_lock(bridge->mic_owner_mutex);
    {
      std::lock_guard lock(link->session_mutex);
      if (link->session == nullptr) {
        return -1;
      }
      deskmate::protocol::MicControlMessage msg{};
      msg.command = cmd;
      msg.flags = flags;
      msg.sample_rate_hz = eff_rate;
      msg.channels = eff_channels;
      if (link->session->send_mic_control(msg) ==
          deskmate::protocol::SessionCommandStatus::Ok) {
        result = 0;
      }
    }
    if (result == 0) {
      if (cmd == deskmate::protocol::MicControlCommand::Mute) {
        link->mic_muted.store(true, std::memory_order_release);
        link->mic_rms_level.store(0.0F, std::memory_order_release);
        if (bridge->active_mic_link_id.load(std::memory_order_acquire) ==
            link_id) {
          std::lock_guard mic_lock(bridge->virtual_mic_mutex);
          if (bridge->virtual_mic_owner_link_id == link_id &&
              bridge->virtual_mic_owner_gen == bridge->mic_owner_gen) {
            bridge->virtual_mic_shm.set_muted(true);
          }
        }
      } else if (cmd == deskmate::protocol::MicControlCommand::Unmute) {
        link->mic_muted.store(false, std::memory_order_release);
        if (bridge->active_mic_link_id.load(std::memory_order_acquire) ==
                link_id &&
            link->mic_enabled.load(std::memory_order_acquire)) {
          std::lock_guard mic_lock(bridge->virtual_mic_mutex);
          if (bridge->virtual_mic_owner_link_id == link_id &&
              bridge->virtual_mic_owner_gen == bridge->mic_owner_gen) {
            bridge->virtual_mic_shm.set_muted(false);
          }
        }
      }
    }
  }
  if (result == 0) {
    signal_link_tx_wakeup(link);
  }
  return result;
}

int32_t dm_bridge_take_mic_error(DMBridge *bridge, char *buf, size_t buf_cap) {
  if (bridge == nullptr) {
    return 0;
  }
  std::string err;
  {
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    err.swap(bridge->virtual_mic_last_error);
  }
  if (err.empty()) {
    if (buf != nullptr && buf_cap > 0) {
      buf[0] = '\0';
    }
    return 0;
  }
  if (buf != nullptr && buf_cap > 0) {
    const std::size_t n = std::min(err.size(), buf_cap - 1);
    std::memcpy(buf, err.data(), n);
    buf[n] = '\0';
    return static_cast<int32_t>(n);
  }
  return static_cast<int32_t>(err.size());
}

int32_t dm_bridge_link_mic_state(DMBridge *bridge, uint64_t link_id,
                                 int32_t *enabled_out, int32_t *muted_out,
                                 int32_t *permission_denied_out,
                                 float *rms_out) {
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  if (enabled_out != nullptr) {
    *enabled_out = link->mic_enabled.load(std::memory_order_relaxed) ? 1 : 0;
  }
  if (muted_out != nullptr) {
    *muted_out = link->mic_muted.load(std::memory_order_relaxed) ? 1 : 0;
  }
  if (permission_denied_out != nullptr) {
    *permission_denied_out =
        link->mic_permission_denied.load(std::memory_order_relaxed) ? 1 : 0;
  }
  if (rms_out != nullptr) {
    *rms_out = link->mic_rms_level.load(std::memory_order_relaxed);
  }
  return 1;
}

int32_t dm_bridge_link_readiness_state(DMBridge *bridge, uint64_t link_id,
                                       uint8_t *readiness_stage_out,
                                       uint32_t *surface_generation_out,
                                       uint16_t *peer_protocol_caps_out,
                                       int32_t *peer_is_legacy_out) {
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  if (readiness_stage_out != nullptr) {
    *readiness_stage_out =
        link->cached_readiness_stage.load(std::memory_order_relaxed);
  }
  if (surface_generation_out != nullptr) {
    *surface_generation_out =
        link->cached_surface_generation.load(std::memory_order_relaxed);
  }
  if (peer_protocol_caps_out != nullptr) {
    *peer_protocol_caps_out =
        link->cached_peer_protocol_caps.load(std::memory_order_relaxed);
  }
  if (peer_is_legacy_out != nullptr) {
    *peer_is_legacy_out =
        link->cached_peer_is_legacy.load(std::memory_order_relaxed) ? 1 : 0;
  }
  return 1;
}

void dm_bridge_silence_virtual_mic(DMBridge *bridge) {
  if (bridge == nullptr) {
    return;
  }
  std::vector<std::shared_ptr<DeviceLink>> stopped_links;
  {
    std::lock_guard owner_lock(bridge->mic_owner_mutex);
    const std::uint64_t prev_owner =
        bridge->active_mic_link_id.load(std::memory_order_acquire);
    const auto all_links = snapshot_links(bridge);
    for (const auto &link : all_links) {
      if (link == nullptr) {
        continue;
      }
      const bool was_enabled =
          link->mic_enabled.exchange(false, std::memory_order_acq_rel);
      if (was_enabled || link->link_id == prev_owner) {
        bool sent_stop = false;
        bool defer_stop = false;
        {
          std::lock_guard lock(link->session_mutex);
          if (link->session != nullptr) {
            deskmate::protocol::MicControlMessage stop_msg{};
            stop_msg.command = deskmate::protocol::MicControlCommand::Stop;
            stop_msg.flags = 0;
            stop_msg.sample_rate_hz = 48000U;
            stop_msg.channels = 1U;
            sent_stop = link->session->send_mic_control(stop_msg) ==
                        deskmate::protocol::SessionCommandStatus::Ok;
            if (!sent_stop &&
                is_session_alive_for_deferred_mic_stop(link->session.get())) {
              defer_stop = true;
            }
          }
        }
        link->mic_stop_pending.store(defer_stop && !sent_stop,
                                     std::memory_order_release);
        if (sent_stop) {
          stopped_links.push_back(link);
        }
      }
      link->mic_muted.store(false, std::memory_order_release);
      link->mic_owner_gen.store(0ULL, std::memory_order_release);
      link->mic_aec_ns_enabled.store(false, std::memory_order_release);
      link->mic_rms_level.store(0.0F, std::memory_order_release);
      link->mic_last_frame_ns.store(0ULL, std::memory_order_release);
    }
    const std::uint64_t cleared_gen = ++bridge->mic_owner_gen;
    bridge->active_mic_link_id.store(0ULL, std::memory_order_release);
    std::lock_guard mic_lock(bridge->virtual_mic_mutex);
    clear_virtual_mic_owner_and_silence_locked(bridge, cleared_gen);
  }
  for (const auto &link : stopped_links) {
    signal_link_tx_wakeup(link);
  }
}

void dm_bridge_close_virtual_mic(DMBridge *bridge) {
  if (bridge == nullptr) {
    return;
  }
  dm_bridge_silence_virtual_mic(bridge);
  std::lock_guard mic_lock(bridge->virtual_mic_mutex);
  bridge->virtual_mic_shm.close();
  bridge->virtual_mic_last_error.clear();
}

int32_t dm_bridge_request_resolution_for_link(DMBridge *bridge,
                                              uint64_t link_id, int32_t width,
                                              int32_t height,
                                              int32_t refresh_hz) {
  auto link = find_link(bridge, link_id);
  if (link == nullptr || width <= 0 || height <= 0) {
    return 0;
  }
  int32_t initiated = 0;
  {
    std::lock_guard lock(link->session_mutex);
    if (link->session == nullptr ||
        link->session->state() != deskmate::protocol::SessionState::Streaming) {
      return 0;
    }
    const auto &negotiated = link->session->negotiated_stream();
    if (!negotiated.has_value()) {
      return 0;
    }
    deskmate::protocol::StreamProfile next_profile = negotiated->profile;
    next_profile.resolution.width = static_cast<std::uint16_t>(width);
    next_profile.resolution.height = static_cast<std::uint16_t>(height);
    if (refresh_hz > 0) {
      next_profile.resolution.refresh_hz =
          static_cast<std::uint16_t>(refresh_hz);
    }
    if (next_profile.resolution == negotiated->profile.resolution) {
      return 0;
    }
    initiated = send_stream_reconfigure_locked(
        link, next_profile, negotiated->video_stream_id, 1);
  }
  if (initiated != 0) {
    signal_link_tx_wakeup(link);
  }
  return initiated;
}

void dm_bridge_set_log(DMBridge *bridge, DMLogCallback callback, void *context) {
  store_callback_pair(bridge, &DMBridge::log_callback,
                      &DMBridge::log_context, callback, context);
}

void dm_bridge_set_intent_callback(DMBridge *bridge, DMIntentCallback callback,
                                   void *context) {
  store_callback_pair(bridge, &DMBridge::intent_callback,
                      &DMBridge::intent_context, callback, context);
}

void dm_bridge_set_input_callback(DMBridge *bridge, DMInputCallback callback,
                                  void *context) {
  store_callback_pair(bridge, &DMBridge::input_callback,
                      &DMBridge::input_context, callback, context);
}

void dm_bridge_set_link_intent_callback(DMBridge *bridge,
                                        DMLinkIntentCallback callback,
                                        void *context) {
  store_callback_pair(bridge, &DMBridge::link_intent_callback,
                      &DMBridge::link_intent_context, callback, context);
}

void dm_bridge_set_link_input_callback(DMBridge *bridge,
                                       DMLinkInputCallback callback,
                                       void *context) {
  store_callback_pair(bridge, &DMBridge::link_input_callback,
                      &DMBridge::link_input_context, callback, context);
}

void dm_bridge_set_link_clipboard_callback(DMBridge *bridge,
                                           DMLinkClipboardCallback callback,
                                           void *context) {
  store_callback_pair(bridge, &DMBridge::link_clipboard_callback,
                      &DMBridge::link_clipboard_context, callback, context);
}

void dm_bridge_set_link_text_input_callback(DMBridge *bridge,
                                            DMLinkTextInputCallback callback,
                                            void *context) {
  store_callback_pair(bridge, &DMBridge::link_text_input_callback,
                      &DMBridge::link_text_input_context, callback, context);
}

int32_t dm_bridge_start(DMBridge *bridge) {
  if (bridge == nullptr || bridge->discovery_worker.joinable()) {
    return -1;
  }
  cleanup_legacy_virtual_mic_shm(bridge);
  {
    std::lock_guard snap_lock(bridge->snapshot_mutex);
    bridge->port_busy_error = false;
    bridge->consecutive_aoa_protocol_failures = 0;
    bridge->suspected_non_aoa_label.clear();
    bridge->waiting_since = {};
  }
  bridge->clear_discovery_error();
  bridge->stop_requested.store(false);
  bridge->discovery_worker = std::thread(discovery_main, bridge);
  start_lan_services(bridge);
  return 0;
}

void dm_bridge_stop(DMBridge *bridge) {
  if (bridge == nullptr) {
    return;
  }
  dm_bridge_silence_virtual_mic(bridge);
  bridge->stop_requested.store(true);
  stop_lan_services(bridge);
  signal_discovery_wakeup(bridge);

  if (bridge->discovery_worker.joinable()) {
    bridge->discovery_worker.join();
  }

  std::vector<std::shared_ptr<DeviceLink>> all_links;
  {
    std::lock_guard lock(bridge->links_mutex);
    all_links.reserve(bridge->links.size() + bridge->standby_links.size() +
                      bridge->finished_links.size());
    for (const auto &pair : bridge->links) {
      all_links.push_back(pair.second);
    }
    for (const auto &standby : bridge->standby_links) {
      all_links.push_back(standby);
    }
    for (const auto &finished : bridge->finished_links) {
      all_links.push_back(finished);
    }
    bridge->links.clear();
    bridge->standby_links.clear();
    bridge->finished_links.clear();
  }

  for (const auto &link : all_links) {
    link->stop_requested.store(true);
    link->notify_wake(true);
  }
  for (const auto &link : all_links) {
    if (link->worker.joinable()) {
      link->worker.join();
    }
    teardown_link(link);
  }
  {
    std::lock_guard snap_lock(bridge->snapshot_mutex);
    bridge->port_busy_error = false;
    bridge->consecutive_aoa_protocol_failures = 0;
    bridge->suspected_non_aoa_label.clear();
    bridge->waiting_since = {};
    bridge->has_enumerated_mobile_or_accessory = false;
  }
  bridge->clear_discovery_error();
}

void dm_bridge_destroy(DMBridge *bridge) {
  if (bridge == nullptr) {
    return;
  }
  dm_bridge_stop(bridge);
  if (bridge->context != nullptr) {
    libusb_exit(bridge->context);
    bridge->context = nullptr;
  }
  delete bridge;
}

int32_t dm_bridge_submit_video_for_link(DMBridge *bridge, uint64_t link_id,
                                        const std::uint8_t *data, size_t size,
                                        std::uint64_t pts_us,
                                        int32_t keyframe) {
  if (bridge == nullptr || data == nullptr || size == 0) {
    return -1;
  }
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return -1;
  }
  link->frames_submitted.fetch_add(1);
  {
    std::lock_guard lock(link->video_mutex);
    if (link->video_queue.size() >= kMaxPendingVideoFrames) {
      if (keyframe == 0) {
        link->frames_dropped_backlog.fetch_add(1);
        link->frames_rejected.fetch_add(1);
        const std::uint64_t now_ns =
            static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch())
                    .count());
        if (request_bridge_keyframe(link, now_ns, 100'000'000ULL)) {
          link->backlog_drop_keyframe_requests.fetch_add(
              1, std::memory_order_relaxed);
        }
        return -2;
      }
      /* A keyframe supersedes the whole backlog: nothing older can be decoded.
       */
      link->frames_dropped_backlog.fetch_add(link->video_queue.size());
      link->video_queue.clear();
    }
    DeviceLink::PendingVideo pending;
    pending.bytes.assign(data, data + size);
    pending.pts_us = pts_us;
    pending.keyframe = keyframe != 0;
    link->video_queue.push_back(std::move(pending));
  }
  link->notify_wake();
  return 0;
}

int32_t dm_bridge_submit_video(DMBridge *bridge, const std::uint8_t *data,
                               size_t size, std::uint64_t pts_us,
                               int32_t keyframe) {
  auto link = first_link(bridge);
  if (link == nullptr) {
    return -1;
  }
  return dm_bridge_submit_video_for_link(bridge, link->link_id, data, size,
                                         pts_us, keyframe);
}

int32_t dm_bridge_submit_audio_for_link(DMBridge *bridge, uint64_t link_id,
                                        const uint8_t *pcm_data, size_t size,
                                        uint32_t sample_rate_hz,
                                        uint8_t channels, uint64_t pts_us) {
  if (bridge == nullptr || pcm_data == nullptr || size == 0) {
    return -1;
  }
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return -1;
  }
  {
    std::lock_guard lock(link->video_mutex);
    constexpr std::size_t kMaxPendingAudio = 6;
    while (link->audio_queue.size() >= kMaxPendingAudio) {
      link->audio_queue.pop_front();
    }
    DeviceLink::PendingAudio pending;
    pending.frame.codec = deskmate::protocol::AudioCodec::PcmS16Le;
    pending.frame.channels = channels;
    pending.frame.sample_rate_hz = sample_rate_hz;
    pending.frame.data.assign(pcm_data, pcm_data + size);
    pending.pts_us = pts_us;
    link->audio_queue.push_back(std::move(pending));
  }
  link->notify_wake();
  return 0;
}

int32_t dm_bridge_take_input_with_gen_for_link(DMBridge *bridge, uint64_t link_id,
                                               DMInputEvent *out,
                                               int32_t capacity,
                                               uint64_t *generation_out) {
  if (generation_out != nullptr) {
    *generation_out = 0;
  }
  if (bridge == nullptr || out == nullptr || capacity <= 0) {
    return 0;
  }
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  int32_t count = 0;
  std::string pending_text;
  std::uint64_t pending_text_gen = 0;
  {
    // Lock order: lan_mutex -> input_mutex.
    std::lock_guard lan_lock(bridge->lan_mutex);
    std::lock_guard lock(link->input_mutex);
    if (link->is_link_silenced()) {
      link->pending_inputs.clear();
      link->pending_pen_inputs.clear();
      return 0;
    }
    const std::uint64_t current_gen =
        link->arbiter_generation.load(std::memory_order_acquire);
    if (link->is_lan_link) {
      while (!link->pending_inputs.empty() &&
             link->pending_inputs.front().arbiter_gen != current_gen) {
        link->pending_inputs.pop_front();
      }
    }
    while (count < capacity && !link->pending_inputs.empty()) {
      const auto &item = link->pending_inputs.front();
      if (link->is_lan_link && item.arbiter_gen != current_gen) {
        link->pending_inputs.pop_front();
        continue;
      }
      if (item.is_text) {
        if (count > 0) {
          // Stop before the text barrier so preceding inputs run first.
          break;
        }
        pending_text = item.text;
        pending_text_gen = current_gen;
        link->pending_inputs.pop_front();
        break;
      }
      const auto &event = item.event;
      out[count].kind = static_cast<int32_t>(event.kind);
      out[count].pointer_id = event.pointer_id;
      out[count].flags = event.flags;
      out[count].x = event.x;
      out[count].y = event.y;
      out[count].dx = event.dx;
      out[count].dy = event.dy;
      out[count].keycode = event.keycode;
      out[count].timestamp_us = event.timestamp_us;
      link->pending_inputs.pop_front();
      ++count;
    }
    if (count > 0) {
      link->input_events.fetch_add(static_cast<std::uint64_t>(count));
      if (generation_out != nullptr) {
        *generation_out = current_gen;
      }
    }
  }
  if (count == 0 && !pending_text.empty()) {
    // Dispatch text outside lan_mutex/input_mutex, then let caller drain next input.
    deskmate::macos_bridge::dispatch_text_input(bridge, link_id, pending_text,
                                                pending_text_gen);
    return dm_bridge_take_input_with_gen_for_link(bridge, link_id, out,
                                                  capacity, generation_out);
  }
  return count;
}

int32_t dm_bridge_take_ordered_input_or_text_for_link(
    DMBridge *bridge, uint64_t link_id, DMInputEvent *event_out,
    int32_t *is_text_out, char *text_buf, size_t text_cap,
    size_t *text_len_out, uint64_t *generation_out) {
  if (is_text_out != nullptr) {
    *is_text_out = 0;
  }
  if (text_len_out != nullptr) {
    *text_len_out = 0;
  }
  if (generation_out != nullptr) {
    *generation_out = 0;
  }
  if (bridge == nullptr || event_out == nullptr || is_text_out == nullptr) {
    return 0;
  }
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  // Lock order: lan_mutex -> input_mutex.
  std::lock_guard lan_lock(bridge->lan_mutex);
  std::lock_guard lock(link->input_mutex);
  if (link->is_link_silenced()) {
    link->pending_inputs.clear();
    link->pending_pen_inputs.clear();
    return -1;
  }
  const std::uint64_t current_gen =
      link->arbiter_generation.load(std::memory_order_acquire);
  while (!link->pending_inputs.empty()) {
    auto item = link->pending_inputs.front();
    if (link->is_lan_link && item.arbiter_gen != current_gen) {
      link->pending_inputs.pop_front();
      continue;
    }
    link->pending_inputs.pop_front();
    if (generation_out != nullptr) {
      *generation_out = current_gen;
    }
    if (item.is_text) {
      *is_text_out = 1;
      const size_t copy_len =
          (text_buf != nullptr && text_cap > 0)
              ? std::min(item.text.size(), text_cap)
              : 0;
      if (copy_len > 0) {
        std::memcpy(text_buf, item.text.data(), copy_len);
      }
      if (text_len_out != nullptr) {
        *text_len_out = copy_len;
      }
      return 1;
    }
    *is_text_out = 0;
    const auto &event = item.event;
    event_out->kind = static_cast<int32_t>(event.kind);
    event_out->pointer_id = event.pointer_id;
    event_out->flags = event.flags;
    event_out->x = event.x;
    event_out->y = event.y;
    event_out->dx = event.dx;
    event_out->dy = event.dy;
    event_out->keycode = event.keycode;
    event_out->timestamp_us = event.timestamp_us;
    link->input_events.fetch_add(1);
    return 1;
  }
  return 0;
}

int32_t dm_bridge_take_input_for_link(DMBridge *bridge, uint64_t link_id,
                                      DMInputEvent *out, int32_t capacity) {
  return dm_bridge_take_input_with_gen_for_link(bridge, link_id, out, capacity,
                                                nullptr);
}

int32_t dm_bridge_take_input(DMBridge *bridge, DMInputEvent *out,
                             int32_t capacity) {
  auto link = first_link(bridge);
  if (link == nullptr) {
    return 0;
  }
  return dm_bridge_take_input_for_link(bridge, link->link_id, out, capacity);
}

int32_t dm_bridge_take_pen_input_with_gen_for_link(DMBridge *bridge,
                                                   uint64_t link_id,
                                                   DMPenInputEvent *out,
                                                   int32_t capacity,
                                                   uint64_t *generation_out) {
  if (generation_out != nullptr) {
    *generation_out = 0;
  }
  if (bridge == nullptr || out == nullptr || capacity <= 0) {
    return 0;
  }
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  // Lock order: lan_mutex -> input_mutex.
  std::lock_guard lan_lock(bridge->lan_mutex);
  std::lock_guard lock(link->input_mutex);
  if (link->is_link_silenced()) {
    link->pending_inputs.clear();
    link->pending_pen_inputs.clear();
    return 0;
  }
  const std::uint64_t current_gen =
      link->arbiter_generation.load(std::memory_order_acquire);
  if (link->is_lan_link) {
    while (!link->pending_pen_inputs.empty() &&
           link->pending_pen_inputs.front().arbiter_gen != current_gen) {
      link->pending_pen_inputs.pop_front();
    }
  }
  int32_t count = 0;
  while (count < capacity && !link->pending_pen_inputs.empty()) {
    const auto &item = link->pending_pen_inputs.front();
    if (link->is_lan_link && item.arbiter_gen != current_gen) {
      link->pending_pen_inputs.pop_front();
      continue;
    }
    const auto &pen = item.event;
    out[count].phase = static_cast<int32_t>(pen.phase);
    out[count].flags = pen.flags;
    out[count].x = pen.x;
    out[count].y = pen.y;
    out[count].pressure = pen.pressure;
    out[count].tilt_x = pen.tilt_x;
    out[count].tilt_y = pen.tilt_y;
    out[count].twist = pen.twist;
    out[count].timestamp_us = pen.timestamp_us;
    link->pending_pen_inputs.pop_front();
    ++count;
  }
  if (count > 0) {
    link->input_events.fetch_add(static_cast<std::uint64_t>(count));
    if (generation_out != nullptr) {
      *generation_out = current_gen;
    }
  }
  return count;
}

int32_t dm_bridge_take_pen_input_for_link(DMBridge *bridge, uint64_t link_id,
                                          DMPenInputEvent *out,
                                          int32_t capacity) {
  return dm_bridge_take_pen_input_with_gen_for_link(bridge, link_id, out,
                                                    capacity, nullptr);
}

int32_t dm_bridge_send_touch_bar_for_link(DMBridge *bridge, uint64_t link_id,
                                          uint8_t opcode, const uint8_t *body,
                                          size_t body_len) {
  if (bridge == nullptr || body_len > deskmate::protocol::kMaxNonVideoPayload - 10) {
    return -1;
  }
  const auto op = static_cast<deskmate::protocol::ControlOpcode>(opcode);
  if (!deskmate::protocol::is_touch_bar_opcode(op)) {
    return -1;
  }
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return -1;
  }
  {
    std::lock_guard lock(link->touch_bar_mutex);
    if (op == deskmate::protocol::ControlOpcode::TouchBarSpectrum) {
      for (auto &existing : link->pending_touch_bar_tx) {
        if (existing.opcode == op) {
          existing.body.assign(body, body + body_len);
          signal_link_tx_wakeup(link);
          return 0;
        }
      }
    }
    if (link->pending_touch_bar_tx.size() >= 64) {
      link->pending_touch_bar_tx.pop_front();
    }
    deskmate::protocol::ReceivedTouchBarMessage msg;
    msg.opcode = op;
    if (body != nullptr && body_len > 0) {
      msg.body.assign(body, body + body_len);
    }
    link->pending_touch_bar_tx.push_back(std::move(msg));
  }
  signal_link_tx_wakeup(link);
  return 0;
}

int32_t dm_bridge_take_touch_bar_for_link(DMBridge *bridge, uint64_t link_id,
                                          uint8_t *opcode_out,
                                          uint8_t *body_out, size_t body_cap,
                                          size_t *body_len_out) {
  if (bridge == nullptr || opcode_out == nullptr || body_len_out == nullptr) {
    return 0;
  }
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  std::lock_guard lock(link->touch_bar_mutex);
  if (link->pending_touch_bar_rx.empty()) {
    return 0;
  }
  const auto msg = std::move(link->pending_touch_bar_rx.front());
  link->pending_touch_bar_rx.pop_front();
  *opcode_out = static_cast<uint8_t>(msg.opcode);
  const size_t copy_len = std::min(body_cap, msg.body.size());
  if (body_out != nullptr && copy_len > 0) {
    std::memcpy(body_out, msg.body.data(), copy_len);
  }
  *body_len_out = copy_len;
  return 1;
}

namespace {

int32_t map_clipboard_send_status(
    deskmate::protocol::ClipboardSendStatus status) noexcept {
  using S = deskmate::protocol::ClipboardSendStatus;
  switch (status) {
    case S::Sent:
      return 0;
    case S::NotNegotiated:
      return -2;
    case S::NotStreaming:
      return -3;
    case S::TooLarge:
      return -4;
    case S::InvalidUtf8:
      return -5;
    case S::EmptyPayload:
    case S::SessionFailed:
      return -6;
  }
  return -1;
}

std::uint64_t monotonic_now_ms() noexcept {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

}  // namespace

int32_t dm_bridge_send_clipboard_for_link(DMBridge *bridge, uint64_t link_id,
                                          const char *utf8_text,
                                          size_t utf8_len) {
  if (bridge == nullptr || utf8_text == nullptr || utf8_len == 0) {
    return -1;
  }
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return -1;
  }
  int32_t result = -1;
  {
    std::lock_guard lock(link->session_mutex);
    if (link->session == nullptr) {
      return -3;
    }
    const auto status = link->session->send_clipboard_text(
        std::string_view(utf8_text, utf8_len));
    result = map_clipboard_send_status(status);
  }
  if (result == 0) {
    signal_link_tx_wakeup(link);
  }
  return result;
}

int32_t dm_bridge_broadcast_clipboard(DMBridge *bridge, const char *utf8_text,
                                      size_t utf8_len) {
  if (bridge == nullptr || utf8_text == nullptr || utf8_len == 0) {
    return -1;
  }
  if (utf8_len > deskmate::protocol::kClipboardMaxUtf8Bytes) {
    return -4;
  }
  const std::string_view text(utf8_text, utf8_len);
  if (!deskmate::protocol::is_valid_utf8(text)) {
    return -5;
  }
  const auto links = snapshot_links(bridge);
  int32_t sent_count = 0;
  for (const auto &link : links) {
    bool sent = false;
    {
      std::lock_guard lock(link->session_mutex);
      if (link->session != nullptr &&
          link->session->state() == deskmate::protocol::SessionState::Streaming &&
          link->session->clipboard_sync_negotiated()) {
        if (link->session->send_clipboard_text(text) ==
            deskmate::protocol::ClipboardSendStatus::Sent) {
          sent = true;
        }
      }
    }
    if (sent) {
      signal_link_tx_wakeup(link);
      ++sent_count;
    }
  }
  return sent_count;
}

struct DMClipboardGuard {
  explicit DMClipboardGuard(uint64_t window_ms)
      : impl(window_ms > 0
                 ? window_ms
                 : deskmate::platform::kClipboardLoopSuppressionWindowMs) {}
  deskmate::platform::ClipboardLoopGuard impl;
};

DMClipboardGuard *dm_clipboard_guard_create(uint64_t suppression_window_ms) {
  return new DMClipboardGuard(suppression_window_ms);
}

void dm_clipboard_guard_destroy(DMClipboardGuard *guard) { delete guard; }

void dm_clipboard_guard_reset(DMClipboardGuard *guard) {
  if (guard != nullptr) {
    guard->impl.reset();
  }
}

void dm_clipboard_guard_record_remote(DMClipboardGuard *guard,
                                      const char *utf8_text, size_t utf8_len) {
  if (guard == nullptr || utf8_text == nullptr || utf8_len == 0) {
    return;
  }
  guard->impl.record_remote_write(std::string_view(utf8_text, utf8_len),
                                  monotonic_now_ms());
}

int32_t dm_clipboard_guard_evaluate_outgoing(DMClipboardGuard *guard,
                                             const char *utf8_text,
                                             size_t utf8_len) {
  if (guard == nullptr) {
    return DM_CLIPBOARD_IGNORE_EMPTY;
  }
  const std::string_view text =
      (utf8_text != nullptr && utf8_len > 0)
          ? std::string_view(utf8_text, utf8_len)
          : std::string_view{};
  const auto res = guard->impl.evaluate_local_change(text, monotonic_now_ms());
  switch (res.decision) {
    case deskmate::platform::ClipboardOutgoingDecision::Send:
      return DM_CLIPBOARD_SEND;
    case deskmate::platform::ClipboardOutgoingDecision::IgnoreEmpty:
      return DM_CLIPBOARD_IGNORE_EMPTY;
    case deskmate::platform::ClipboardOutgoingDecision::SuppressLoop:
      return DM_CLIPBOARD_SUPPRESS_LOOP;
    case deskmate::platform::ClipboardOutgoingDecision::TooLarge:
      return DM_CLIPBOARD_TOO_LARGE;
    case deskmate::platform::ClipboardOutgoingDecision::InvalidUtf8:
      return DM_CLIPBOARD_INVALID_UTF8;
  }
  return DM_CLIPBOARD_IGNORE_EMPTY;
}

int32_t dm_bridge_needs_keyframe_for_link(DMBridge *bridge, uint64_t link_id) {
  auto link = find_link(bridge, link_id);
  return link != nullptr &&
                 (link->needs_keyframe.load() ||
                  link->force_keyframe_pending.load(std::memory_order_acquire))
             ? 1
             : 0;
}

int32_t dm_bridge_needs_keyframe(DMBridge *bridge) {
  auto link = first_link(bridge);
  return link != nullptr &&
                 (link->needs_keyframe.load() ||
                  link->force_keyframe_pending.load(std::memory_order_acquire))
             ? 1
             : 0;
}

uint32_t dm_bridge_keyframe_request_id_for_link(DMBridge *bridge,
                                                uint64_t link_id) {
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  const uint32_t req = link->keyframe_request_id.load();
  if (req != 0) {
    return req;
  }
  if (link->force_keyframe_pending.load(std::memory_order_acquire)) {
    const uint32_t seq =
        link->force_keyframe_seq.load(std::memory_order_acquire);
    return 0x80000000U | (seq & 0x3FFFFFFFU);
  }
  return 0;
}

uint32_t dm_bridge_keyframe_request_id(DMBridge *bridge) {
  auto link = first_link(bridge);
  return link != nullptr ? link->keyframe_request_id.load() : 0;
}

int32_t dm_bridge_negotiated_width_for_link(DMBridge *bridge,
                                             uint64_t link_id) {
  return load_negotiated_field_for_link(
      bridge, link_id, &DeviceLink::negotiated_width);
}

int32_t dm_bridge_negotiated_height_for_link(DMBridge *bridge,
                                             uint64_t link_id) {
  return load_negotiated_field_for_link(
      bridge, link_id, &DeviceLink::negotiated_height);
}

int32_t dm_bridge_negotiated_refresh_hz_for_link(DMBridge *bridge,
                                             uint64_t link_id) {
  return load_negotiated_field_for_link(
      bridge, link_id, &DeviceLink::negotiated_refresh_hz);
}

int32_t dm_bridge_negotiated_codec_for_link(DMBridge *bridge,
                                             uint64_t link_id) {
  return load_negotiated_field_for_link(
      bridge, link_id, &DeviceLink::negotiated_codec);
}

int32_t dm_bridge_negotiated_pixel_format_for_link(DMBridge *bridge,
                                             uint64_t link_id) {
  return load_negotiated_field_for_link(
      bridge, link_id, &DeviceLink::negotiated_pixel_format);
}

int32_t dm_bridge_request_pixel_format_for_link(DMBridge *bridge,
                                                uint64_t link_id,
                                                int32_t pixel_format) {
  if (bridge == nullptr || (pixel_format != 1 && pixel_format != 2)) {
    return 0;
  }
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  const auto target_format =
      pixel_format == 2 ? deskmate::protocol::PixelFormat::P010
                        : deskmate::protocol::PixelFormat::Nv12;
  if (target_format == deskmate::protocol::PixelFormat::P010 &&
      !bridge_hdr10_p010_enabled(bridge)) {
    return 0;
  }
  int32_t initiated = 0;
  {
    std::lock_guard lock(link->session_mutex);
    if (link->session == nullptr ||
        link->session->state() != deskmate::protocol::SessionState::Streaming) {
      return 0;
    }
    const auto &negotiated = link->session->negotiated_stream();
    const auto &peer = link->session->peer_capabilities();
    if (!negotiated.has_value() || !peer.has_value()) {
      return 0;
    }
    const auto &cur = negotiated->profile;
    if (cur.pixel_format == target_format) {
      return 0;
    }
    if (!deskmate::protocol::is_pixel_format_compatible_with_encoder(
            cur.encoder, target_format)) {
      return 0;
    }
    const bool peer_supports_target =
        std::find(peer->pixel_formats.begin(), peer->pixel_formats.end(),
                  target_format) != peer->pixel_formats.end();
    if (!peer_supports_target) {
      return 0;
    }
    deskmate::protocol::StreamProfile next_profile = cur;
    next_profile.pixel_format = target_format;
    initiated = send_stream_reconfigure_locked(
        link, next_profile, negotiated->video_stream_id, 1);
  }
  if (initiated != 0) {
    signal_link_tx_wakeup(link);
  }
  return initiated;
}

int32_t dm_bridge_is_reconfiguring_for_link(DMBridge *bridge,
                                            uint64_t link_id) {
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return 0;
  }
  std::lock_guard lock(link->session_mutex);
  return (link->session != nullptr &&
          link->session->state() ==
              deskmate::protocol::SessionState::Reconfiguring)
             ? 1
             : 0;
}

int32_t dm_bridge_max_refresh_hz_for_link(DMBridge *bridge, uint64_t link_id) {
  auto link = find_link(bridge, link_id);
  return link != nullptr ? link->max_supported_refresh_hz.load() : 0;
}

int32_t dm_bridge_request_refresh_hz_for_link(DMBridge *bridge,
                                              uint64_t link_id,
                                              int32_t target_hz) {
  auto link = find_link(bridge, link_id);
  if (link == nullptr || target_hz <= 0) {
    return 0;
  }
  int32_t initiated_hz = 0;
  {
    std::lock_guard lock(link->session_mutex);
    if (link->session == nullptr ||
        link->session->state() != deskmate::protocol::SessionState::Streaming) {
      return 0;
    }
    const auto &negotiated = link->session->negotiated_stream();
    const auto &peer = link->session->peer_capabilities();
    if (!negotiated.has_value() || !peer.has_value()) {
      return 0;
    }
    const auto &cur = negotiated->profile;
    if (target_hz <= static_cast<int32_t>(cur.resolution.refresh_hz)) {
      return 0;
    }
    std::uint16_t best_hz = 0;
    for (const auto &res : peer->resolutions) {
      if (res.width == cur.resolution.width &&
          res.height == cur.resolution.height &&
          res.refresh_hz > cur.resolution.refresh_hz &&
          static_cast<int32_t>(res.refresh_hz) <= target_hz &&
          res.refresh_hz > best_hz) {
        best_hz = res.refresh_hz;
      }
    }
    if (best_hz == 0) {
      return 0;
    }
    deskmate::protocol::StreamProfile next_profile = cur;
    next_profile.resolution.refresh_hz = best_hz;
    initiated_hz = send_stream_reconfigure_locked(
        link, next_profile, negotiated->video_stream_id,
        static_cast<int32_t>(best_hz));
  }
  if (initiated_hz > 0) {
    signal_link_tx_wakeup(link);
  }
  return initiated_hz;
}

int32_t dm_bridge_negotiated_width(DMBridge *bridge) {
  return load_negotiated_field_first(bridge, &DeviceLink::negotiated_width);
}

int32_t dm_bridge_negotiated_height(DMBridge *bridge) {
  return load_negotiated_field_first(bridge, &DeviceLink::negotiated_height);
}

int32_t dm_bridge_negotiated_refresh_hz(DMBridge *bridge) {
  return load_negotiated_field_first(bridge, &DeviceLink::negotiated_refresh_hz);
}

int32_t dm_bridge_negotiated_codec(DMBridge *bridge) {
  return load_negotiated_field_first(bridge, &DeviceLink::negotiated_codec);
}

int32_t dm_bridge_negotiated_pixel_format(DMBridge *bridge) {
  return load_negotiated_field_first(bridge, &DeviceLink::negotiated_pixel_format);
}

int32_t dm_bridge_host_event(DMBridge *bridge, int32_t event) {
  if (bridge == nullptr) {
    return -1;
  }
  deskmate::protocol::HostEvent mapped;
  switch (event) {
    case DM_HOST_EVENT_SCREEN_LOCKED:
      mapped = deskmate::protocol::HostEvent::ScreenLocked;
      break;
    case DM_HOST_EVENT_SCREEN_UNLOCKED:
      mapped = deskmate::protocol::HostEvent::ScreenUnlocked;
      break;
    case DM_HOST_EVENT_WILL_SLEEP:
      mapped = deskmate::protocol::HostEvent::WillSleep;
      break;
    case DM_HOST_EVENT_SCREEN_RECORDING_REVOKED:
      mapped = deskmate::protocol::HostEvent::ScreenRecordingPermissionRevoked;
      break;
    case DM_HOST_EVENT_ACCESSIBILITY_REVOKED:
      mapped = deskmate::protocol::HostEvent::AccessibilityPermissionRevoked;
      break;
    case DM_HOST_EVENT_DISPLAY_ERROR:
      mapped = deskmate::protocol::HostEvent::DisplayError;
      break;
    default:
      return -1;
  }

  const auto current_links = snapshot_links(bridge);
  if (event == DM_HOST_EVENT_WILL_SLEEP) {
    dm_bridge_silence_virtual_mic(bridge);
    bridge->system_sleeping.store(true);
    {
      std::lock_guard lock(bridge->device_policy_mutex);
      bridge->sleep_started_at = std::chrono::steady_clock::now();
    }
    signal_discovery_wakeup(bridge);
  } else if (event == DM_HOST_EVENT_SCREEN_UNLOCKED) {
    signal_discovery_wakeup(bridge);
  }
  if (current_links.empty()) {
    return (event == DM_HOST_EVENT_WILL_SLEEP ||
            event == DM_HOST_EVENT_SCREEN_UNLOCKED ||
            event == DM_HOST_EVENT_SCREEN_LOCKED)
               ? 0
               : -1;
  }
  int32_t aggregate = 1;
  bool any_session = false;
  for (const auto &link : current_links) {
    deskmate::protocol::SessionCommandStatus status;
    std::pair<int32_t, int32_t> dispatch_intents = {-1, -1};
    {
      std::lock_guard lock(link->session_mutex);
      if (link->session == nullptr) {
        continue;
      }
      any_session = true;
      status = link->session->handle_host_event(mapped);
      dispatch_intents = take_pending_intents_locked(*link);
    }
    if (event == DM_HOST_EVENT_WILL_SLEEP) {
      {
        std::lock_guard vlock(link->video_mutex);
        link->rx_wakeup = true;
      }
      link->notify_wake(true);
    }
    if (status == deskmate::protocol::SessionCommandStatus::Ok) {
      aggregate = 0;
    }
    publish_taken_intents(bridge, link, dispatch_intents);
  }
  return any_session ? aggregate : -1;
}

char *dm_bridge_snapshot(DMBridge *bridge) {
  if (bridge == nullptr) {
    return nullptr;
  }

  const auto current_links = snapshot_links(bridge);
  // Snapshot per-link transport kind & sibling available transports under lan_mutex.
  struct TransportOptionSnap {
    std::string kind;
    std::uint64_t link_id{0};
    bool active{false};
  };
  std::unordered_map<std::uint64_t, std::vector<TransportOptionSnap>>
      available_transports_by_link;
  {
    std::lock_guard lan_lock(bridge->lan_mutex);
    std::unordered_map<std::string, std::vector<std::shared_ptr<DeviceLink>>>
        by_key;
    for (const auto &l : current_links) {
      if (l != nullptr && !l->arbiter_device_key.empty()) {
        by_key[l->arbiter_device_key].push_back(l);
      }
    }
    for (const auto &l : current_links) {
      if (l == nullptr) continue;
      auto &opts = available_transports_by_link[l->link_id];
      const auto group_it =
          l->arbiter_device_key.empty()
              ? by_key.end()
              : by_key.find(l->arbiter_device_key);
      if (group_it == by_key.end() || group_it->second.empty()) {
        opts.push_back(TransportOptionSnap{link_transport_kind(l), l->link_id,
                                           !l->is_link_silenced()});
        continue;
      }
      for (const auto &peer : group_it->second) {
        opts.push_back(TransportOptionSnap{
            link_transport_kind(peer), peer->link_id, !peer->is_link_silenced()});
      }
    }
  }

  bool device_blocked = false;
  std::string blocked_name;
  std::vector<std::string> blocked_names;
  std::vector<PendingConnectDevice> pending_devices;
  std::vector<std::string> manual_ids;
  std::vector<std::string> manual_names;
  std::vector<std::string> passive_ids;
  std::vector<std::string> passive_names;
  std::string passive_error;
  std::chrono::steady_clock::time_point waiting_since{};
  bool has_enumerated_mobile_or_accessory = false;
  bool port_busy_error = false;
  std::vector<std::string> occupying_processes;
  std::uint32_t consecutive_aoa_protocol_failures = 0;
  std::string suspected_non_aoa_label;
  {
    std::lock_guard lock(bridge->snapshot_mutex);
    device_blocked = bridge->blocked_device_present;
    blocked_name = bridge->blocked_device_name;
    blocked_names = bridge->blocked_device_names;
    pending_devices = bridge->pending_connect_devices;
    manual_ids = bridge->manually_disconnected_device_ids;
    manual_names = bridge->manually_disconnected_device_names;
    passive_ids = bridge->passively_disconnected_device_ids;
    passive_names = bridge->passively_disconnected_device_names;
    passive_error = bridge->last_passive_disconnect_error;
    waiting_since = bridge->waiting_since;
    has_enumerated_mobile_or_accessory = bridge->has_enumerated_mobile_or_accessory;
    port_busy_error = bridge->port_busy_error;
    occupying_processes = bridge->occupying_processes;
    consecutive_aoa_protocol_failures =
        bridge->consecutive_aoa_protocol_failures;
    suspected_non_aoa_label = bridge->suspected_non_aoa_label;
  }
  std::string disc_error;
  {
    std::lock_guard lock(bridge->error_mutex);
    disc_error = bridge->discovery_error;
  }

  std::string primary_state = "idle";
  std::string primary_negotiated = "none";
  bool primary_input_enabled = false;
  UsbDeviceIdentity primary_device;
  bool primary_has_device = false;
  std::string primary_error = disc_error;
  bool any_running = false;
  bool any_input_enabled = false;
  bool has_active_streaming_session = false;
  bool has_healthy_active_session = false;
  bool in_awaiting_client_hello = false;
  std::int64_t awaiting_client_hello_ms = 0;
  const auto snapshot_now = std::chrono::steady_clock::now();
  const auto snapshot_mono_ns = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          snapshot_now.time_since_epoch())
          .count());

  std::uint64_t total_submitted = 0;
  std::uint64_t total_sent = 0;
  std::uint64_t total_rejected = 0;
  std::uint64_t total_dropped_backlog = 0;
  std::uint64_t total_inputs = 0;
  std::uint64_t total_reconnects = 0;
  std::uint64_t total_rx = 0;
  std::uint64_t total_tx = 0;
  std::uint64_t total_bulk_errors = 0;

  std::ostringstream links_json;
  links_json << "[";

  for (std::size_t index = 0; index < current_links.size(); ++index) {
    const auto &link = current_links[index];
    std::string state;
    std::string negotiated;
    std::string client_platform{"unknown"};
    bool input_enabled = false;
    bool clipboard_sync_negotiated = false;
    UsbDeviceIdentity device;
    bool has_device = false;
    bool link_awaiting_hello = false;
    std::chrono::steady_clock::time_point link_hello_since{};
    {
      std::lock_guard lock(link->snapshot_mutex);
      state = link->cached_state;
      negotiated = link->cached_negotiated;
      client_platform = link->cached_client_platform;
      input_enabled = link->cached_input_enabled;
      clipboard_sync_negotiated = link->cached_clipboard_sync_negotiated;
      device = link->active_device;
      has_device = link->active_device_valid;
      link_awaiting_hello = link->awaiting_client_hello_active;
      link_hello_since = link->awaiting_client_hello_since;
    }
    if (state == "streaming") {
      has_active_streaming_session = true;
      has_healthy_active_session = true;
    } else if (state == "awaiting_ready" || state == "negotiating" ||
               state == "awaiting_client_ready" || state == "paused") {
      has_healthy_active_session = true;
    }
    if (!link->is_lan_link && link_awaiting_hello &&
        (state == "awaiting_client_hello" || state == "starting" ||
         state == "idle")) {
      in_awaiting_client_hello = true;
      if (link_hello_since != std::chrono::steady_clock::time_point{}) {
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                snapshot_now - link_hello_since)
                .count();
        if (elapsed > awaiting_client_hello_ms) {
          awaiting_client_hello_ms = elapsed;
        }
      }
    }
    std::string error;
    {
      std::lock_guard lock(link->error_mutex);
      error = link->last_error;
    }

    const bool link_running = link->running.load();
    std::uint64_t submitted = 0;
    std::uint64_t sent = 0;
    std::uint64_t rejected = 0;
    std::uint64_t backlog = 0;
    std::uint64_t inputs = 0;
    std::uint64_t reconn = 0;
    std::uint64_t rx = 0;
    std::uint64_t tx = 0;
    std::uint64_t bulk_err = 0;
    std::uint64_t send_window_delta = 0;
    std::uint64_t send_window_elapsed_ns = 0;
    std::uint64_t send_window_epoch = 0;
    std::uint64_t udp_frames_completed = 0;
    std::uint64_t udp_frames_window_delta = 0;
    std::uint64_t udp_frames_window_last_completed = 0;
    std::uint64_t tcp_frames_written = 0;
    std::uint64_t tcp_frames_written_window_delta = 0;
    std::uint64_t tcp_frames_written_window_last_completed = 0;
    std::uint64_t usb_submit_accepted = 0;
    std::uint64_t usb_submit_accepted_window_delta = 0;
    std::uint64_t usb_submit_accepted_window_last_completed = 0;
    std::uint64_t sched_enqueued = 0;
    std::uint64_t sched_enqueued_window_delta = 0;
    std::uint64_t sched_enqueued_window_last_completed = 0;
    std::uint64_t sched_submitted = 0;
    std::uint64_t sched_failed = 0;
    std::uint64_t sched_dropped = 0;
    std::uint64_t sched_bytes_enqueued = 0;
    std::uint64_t sched_bytes_submitted = 0;
    std::uint64_t sched_bytes_completed = 0;
    std::uint64_t tcp_bytes_written = 0;
    std::uint64_t usb_bytes_submit_accepted = 0;
    std::uint64_t sched_bytes_partial = 0;
    std::uint64_t udp_bytes_window_delta = 0;
    std::uint64_t tcp_bytes_window_delta = 0;
    std::uint64_t fec_window_delta = 0;
    std::uint64_t unrec_window_delta = 0;
    std::uint64_t idr_reject_window_delta = 0;
    std::uint64_t send_window_last_completed = 0;
    std::uint64_t udp_window_last_completed = 0;
    std::uint64_t tcp_window_last_completed = 0;
    std::uint64_t fec_window_last_completed = 0;
    std::uint64_t unrec_window_last_completed = 0;
    std::uint64_t send_window_rollback_count = 0;
    std::uint64_t udp_window_rollback_count = 0;
    std::uint64_t tcp_window_rollback_count = 0;
    std::uint64_t fec_window_rollback_count = 0;
    std::uint64_t unrec_window_rollback_count = 0;
    std::uint64_t idr_reject_window_epoch = 0;
    std::uint64_t idr_reject_window_rollback_count = 0;
    bool send_window_rollback_detected = false;
    bool udp_window_rollback_detected = false;
    bool tcp_window_rollback_detected = false;
    bool fec_window_rollback_detected = false;
    bool unrec_window_rollback_detected = false;
    bool idr_reject_window_rollback_detected = false;
    {
      std::lock_guard perf_lock(link->performance_window_mutex);
      submitted = link->frames_submitted.load();
      sent = link->frames_sent.load();
      rejected = link->frames_rejected.load();
      backlog = link->frames_dropped_backlog.load();
      inputs = link->input_events.load();
      reconn = link->reconnects.load();
      rx = link->rx_bytes.load();
      tx = link->tx_bytes.load();
      bulk_err = link->bulk_errors.load();
      udp_frames_completed =
          link->lan_udp_frames_sent.load(std::memory_order_relaxed);
      const std::uint64_t sched_completed =
          link->scheduler_video_frames_completed.load(std::memory_order_relaxed);
      tcp_frames_written = link->is_lan_link ? sched_completed : 0U;
      usb_submit_accepted = link->is_lan_link ? 0U : sched_completed;
      sched_enqueued =
          link->scheduler_video_frames_enqueued.load(std::memory_order_relaxed);
      sched_submitted =
          link->scheduler_video_frames_submitted.load(std::memory_order_relaxed);
      sched_failed =
          link->scheduler_video_frames_failed.load(std::memory_order_relaxed);
      sched_dropped =
          link->scheduler_video_frames_dropped.load(std::memory_order_relaxed);
      sched_bytes_enqueued =
          link->scheduler_video_bytes_enqueued.load(std::memory_order_relaxed);
      sched_bytes_submitted =
          link->scheduler_video_bytes_submitted.load(std::memory_order_relaxed);
      const std::uint64_t raw_sched_bytes_completed =
          link->scheduler_video_bytes_completed.load(std::memory_order_relaxed);
      tcp_bytes_written = link->is_lan_link ? raw_sched_bytes_completed : 0U;
      usb_bytes_submit_accepted =
          link->is_lan_link ? 0U : raw_sched_bytes_completed;
      sched_bytes_completed = tcp_bytes_written;
      sched_bytes_partial =
          link->scheduler_video_bytes_partial.load(std::memory_order_relaxed);
      const auto snapshot_mono_ns = static_cast<std::uint64_t>(
          std::chrono::duration_cast<std::chrono::nanoseconds>(
              std::chrono::steady_clock::now().time_since_epoch())
              .count());
      const auto send = link->send_window.sample(snapshot_mono_ns);
      const auto udp_frames =
          link->lan_udp_frames_window.sample(snapshot_mono_ns);
      const auto tcp_written =
          link->tcp_frames_written_window.sample(snapshot_mono_ns);
      const auto usb_accepted =
          link->usb_submit_accepted_window.sample(snapshot_mono_ns);
      const auto sched_enq =
          link->scheduler_enqueued_window.sample(snapshot_mono_ns);
      const auto udp = link->lan_udp_bytes_window.sample(snapshot_mono_ns);
      const auto tcp = link->lan_tcp_bytes_window.sample(snapshot_mono_ns);
      const auto fec = link->lan_fec_window.sample(snapshot_mono_ns);
      const auto unrec =
          link->lan_unrecoverable_window.sample(snapshot_mono_ns);
      const auto idr_reject = link->idr_reject_window.observe(
          link->perf_idr_wait.load(std::memory_order_relaxed),
          snapshot_mono_ns);
      send_window_delta = send.window_delta;
      send_window_elapsed_ns = send.window_elapsed_ns;
      send_window_epoch = send.epoch;
      send_window_last_completed = send.last_completed_window_delta;
      send_window_rollback_count = send.rollback_count;
      send_window_rollback_detected = send.rollback_detected;
      udp_frames_window_delta = udp_frames.window_delta;
      udp_frames_window_last_completed = udp_frames.last_completed_window_delta;
      tcp_frames_written_window_delta = tcp_written.window_delta;
      tcp_frames_written_window_last_completed =
          tcp_written.last_completed_window_delta;
      usb_submit_accepted_window_delta = usb_accepted.window_delta;
      usb_submit_accepted_window_last_completed =
          usb_accepted.last_completed_window_delta;
      sched_enqueued_window_delta = sched_enq.window_delta;
      sched_enqueued_window_last_completed =
          sched_enq.last_completed_window_delta;
      udp_bytes_window_delta = udp.window_delta;
      tcp_bytes_window_delta = tcp.window_delta;
      fec_window_delta = fec.window_delta;
      unrec_window_delta = unrec.window_delta;
      idr_reject_window_delta = idr_reject.window_delta;
      idr_reject_window_epoch = idr_reject.epoch;
      idr_reject_window_rollback_count = idr_reject.rollback_count;
      udp_window_last_completed = udp.last_completed_window_delta;
      tcp_window_last_completed = tcp.last_completed_window_delta;
      fec_window_last_completed = fec.last_completed_window_delta;
      unrec_window_last_completed = unrec.last_completed_window_delta;
      udp_window_rollback_count = udp.rollback_count;
      tcp_window_rollback_count = tcp.rollback_count;
      fec_window_rollback_count = fec.rollback_count;
      unrec_window_rollback_count = unrec.rollback_count;
      udp_window_rollback_detected = udp.rollback_detected;
      tcp_window_rollback_detected = tcp.rollback_detected;
      fec_window_rollback_detected = fec.rollback_detected;
      unrec_window_rollback_detected = unrec.rollback_detected;
      idr_reject_window_rollback_detected = idr_reject.rollback_detected;
    }

    any_running = any_running || link_running;
    any_input_enabled = any_input_enabled || input_enabled;
    total_submitted += submitted;
    total_sent += sent;
    total_rejected += rejected;
    total_dropped_backlog += backlog;
    total_inputs += inputs;
    total_reconnects += reconn;
    total_rx += rx;
    total_tx += tx;
    total_bulk_errors += bulk_err;

    if (index == 0) {
      primary_state = state;
      primary_negotiated = negotiated;
      primary_input_enabled = input_enabled;
      primary_device = device;
      primary_has_device = has_device;
      if (!error.empty()) {
        primary_error = error;
      }
    } else if (primary_state != "streaming" && state == "streaming") {
      primary_state = state;
      primary_negotiated = negotiated;
      primary_device = device;
      primary_has_device = has_device;
    }

    if (index > 0) {
      links_json << ",";
    }
    std::int32_t snap_dynamic_range_mode = 0;
    std::int32_t snap_quality_preset = 0;
    std::int32_t snap_max_bitrate_mbps = 0;
    {
      std::lock_guard snap_lock(link->snapshot_mutex);
      snap_dynamic_range_mode = link->cached_dynamic_range_mode;
      snap_quality_preset = link->cached_quality_preset;
      snap_max_bitrate_mbps = link->cached_max_bitrate_mbps;
    }
    links_json << "{\"linkId\":" << link->link_id << ",\"state\":\""
               << json_escape(state) << "\""
               << ",\"running\":" << (link_running ? "true" : "false")
               << ",\"negotiated\":\"" << json_escape(negotiated) << "\""
               << ",\"negotiatedRefreshRaw\":"
               << link->negotiated_refresh_hz.load()
               << ",\"negotiatedPixelFormat\":"
               << link->negotiated_pixel_format.load()
               << ",\"dynamicRangeMode\":" << snap_dynamic_range_mode
               << ",\"inputEnabled\":" << (input_enabled ? "true" : "false")
               << ",\"clipboardSyncNegotiated\":"
               << (clipboard_sync_negotiated ? "true" : "false")
               << ",\"framesSubmitted\":" << submitted
               << ",\"framesSent\":" << sent
               << ",\"framesRejected\":" << rejected
               << ",\"idrWaitRejects\":" << link->perf_idr_wait.load()
               << ",\"idrRejectWindow\":" << idr_reject_window_delta
               << ",\"idrRejectWindowEpoch\":" << idr_reject_window_epoch
               << ",\"idrRejectWindowRollbackCount\":"
               << idr_reject_window_rollback_count
               << ",\"idrRejectWindowRollbackDetected\":"
               << (idr_reject_window_rollback_detected ? "true" : "false")
               << ",\"invalidRejects\":" << link->perf_invalid.load()
               << ",\"otherRejects\":" << link->perf_other_rejected.load()
               << ",\"framesDroppedBacklog\":" << backlog
               << ",\"writeTimeouts\":" << link->perf_write_timeouts.load()
               << ",\"writeTimeoutBytes\":"
               << link->perf_write_timeout_bytes.load()
               << ",\"pendingVideoBytes\":" << link->pending_video_bytes.load()
               << ",\"pendingVideoFrames\":"
               << [&link] {
                    std::lock_guard video_lock(link->video_mutex);
                    return static_cast<std::uint32_t>(link->video_queue.size());
                  }()
               << ",\"readinessStage\":"
               << static_cast<unsigned>(
                      link->cached_readiness_stage.load(std::memory_order_relaxed))
               << ",\"surfaceGeneration\":"
               << link->cached_surface_generation.load(std::memory_order_relaxed)
               << ",\"peerProtocolCaps\":"
               << link->cached_peer_protocol_caps.load(std::memory_order_relaxed)
               << ",\"peerIsLegacy\":"
               << (link->cached_peer_is_legacy.load(std::memory_order_relaxed)
                       ? "true"
                       : "false")
               << ",\"inputEvents\":" << inputs
               << ",\"reconnects\":" << reconn << ",\"rxBytes\":" << rx
               << ",\"txBytes\":" << tx << ",\"bulkErrors\":" << bulk_err
               << ",\"deviceId\":\""
               << json_escape(has_device ? device.id : "") << "\""
               << ",\"deviceName\":\""
               << json_escape(has_device ? device.name : "") << "\""
               << ",\"deviceManufacturer\":\""
               << json_escape(has_device ? device.manufacturer : "") << "\""
               << ",\"deviceSerial\":\""
               << json_escape(has_device ? device.serial : "") << "\""
               << ",\"clientPlatform\":\""
               << json_escape(client_platform) << "\""
               << ",\"workMode\":" << link->cached_work_mode.load()
               << ",\"micEnabled\":"
               << (link->mic_enabled.load(std::memory_order_acquire) ? "true"
                                                                     : "false")
               << ",\"micMuted\":"
               << (link->mic_muted.load(std::memory_order_acquire) ? "true"
                                                                   : "false")
               << ",\"qualityPreset\":" << snap_quality_preset
               << ",\"maxBitrateMbps\":" << snap_max_bitrate_mbps
               << ",\"isLan\":" << (link->is_lan_link ? "true" : "false")
               << ",\"transportKind\":\"" << link_transport_kind(link) << "\""
               << ",\"availableTransports\":"
               << [&available_transports_by_link, &link] {
                    std::ostringstream arr;
                    arr << "[";
                    const auto it =
                        available_transports_by_link.find(link->link_id);
                    if (it != available_transports_by_link.end()) {
                      for (std::size_t ti = 0; ti < it->second.size(); ++ti) {
                        if (ti > 0) arr << ",";
                        const auto &o = it->second[ti];
                        arr << "{\"kind\":\"" << json_escape(o.kind)
                            << "\",\"label\":\""
                            << json_escape(transport_kind_label(o.kind))
                            << "\",\"linkId\":" << o.link_id
                            << ",\"active\":" << (o.active ? "true" : "false")
                            << "}";
                      }
                    }
                    arr << "]";
                    return arr.str();
                  }()
               << ",\"transport\":\""
               << (link->is_lan_link
                       ? ((link->lan_udp_bound.load(std::memory_order_relaxed) &&
                           !link->lan_fallback_tcp.load(
                               std::memory_order_relaxed) &&
                           static_cast<deskmate::platform::LanUdpFallbackReason>(
                               link->lan_active_fallback_reason.load(
                                   std::memory_order_relaxed)) ==
                               deskmate::platform::LanUdpFallbackReason::None)
                              ? (link->is_usb_ip_link ? "USB IP (UDP+FEC)"
                                                      : "LAN UDP+FEC")
                              : ((link->lan_fallback_tcp.load(
                                      std::memory_order_relaxed) ||
                                  static_cast<
                                      deskmate::platform::LanUdpFallbackReason>(
                                      link->lan_active_fallback_reason.load(
                                          std::memory_order_relaxed)) !=
                                      deskmate::platform::LanUdpFallbackReason::
                                          None)
                                     ? (link->is_usb_ip_link
                                            ? "USB IP (TCP Fallback)"
                                            : "LAN TCP (Fallback)")
                                     : (link->is_usb_ip_link ? "USB IP (TCP)"
                                                             : "LAN TCP")))
                       : "USB")
               << "\""
               << ",\"lanTcpBytesSent\":"
               << link->lan_tcp_bytes_sent.load(std::memory_order_relaxed)
               << ",\"lanUdpOpen\":"
               << (link->lan_udp_open.load(std::memory_order_relaxed) ? "true"
                                                                      : "false")
               << ",\"lanUdpState\":\""
               << json_escape(deskmate::platform::lan_udp_state_name(
                      static_cast<deskmate::platform::LanUdpState>(
                          link->lan_udp_state.load(std::memory_order_relaxed))))
               << "\""
               << ",\"lanFirstFallbackReason\":\""
               << json_escape(deskmate::platform::lan_udp_fallback_reason_name(
                      static_cast<deskmate::platform::LanUdpFallbackReason>(
                          link->lan_first_fallback_reason.load(
                              std::memory_order_relaxed))))
               << "\""
               << ",\"lanActiveFallbackReason\":\""
               << json_escape(deskmate::platform::lan_udp_fallback_reason_name(
                      static_cast<deskmate::platform::LanUdpFallbackReason>(
                          link->lan_active_fallback_reason.load(
                              std::memory_order_relaxed))))
               << "\""
               << ",\"lanLatestFallbackReason\":\""
               << json_escape(deskmate::platform::lan_udp_fallback_reason_name(
                      static_cast<deskmate::platform::LanUdpFallbackReason>(
                          link->lan_latest_fallback_reason.load(
                              std::memory_order_relaxed))))
               << "\""
               << ",\"lanHasDiagOriginNs\":"
               << (link->lan_has_diag_origin_ns.load(std::memory_order_relaxed)
                       ? "true"
                       : "false")
               << ",\"lanDiagOriginNs\":"
               << link->lan_diag_origin_ns.load(std::memory_order_relaxed)
               << ",\"lanDiagVideoStreamId\":"
               << link->lan_diag_video_stream_id.load(std::memory_order_relaxed)
               << ",\"lanDiagKeyEpoch\":"
               << static_cast<unsigned>(
                      link->lan_diag_key_epoch.load(std::memory_order_relaxed))
               << ",\"lanWriteBackpressureWaits\":"
               << link->lan_write_backpressure_waits.load(
                      std::memory_order_relaxed)
               << ",\"idrRequiredRecoveryRequests\":"
               << link->idr_required_recovery_requests.load(
                      std::memory_order_relaxed)
               << ",\"transportSwitchKeyframeRequests\":"
               << link->transport_switch_keyframe_requests.load(
                      std::memory_order_relaxed)
               << ",\"backlogDropKeyframeRequests\":"
               << link->backlog_drop_keyframe_requests.load(
                      std::memory_order_relaxed)
               << ",\"lanSilenced\":"
               << (link->is_link_silenced() ? "true" : "false")
               << ",\"arbiterGeneration\":"
               << link->arbiter_generation.load(std::memory_order_acquire)
               << ",\"pendingLanIdrChannel\":"
               << static_cast<unsigned>(
                      link->pending_lan_idr_channel.load(
                          std::memory_order_acquire))
               << ",\"lanUdpNeedsFirstIdr\":"
               << (static_cast<DeviceLink::PendingLanIdrChannel>(
                       link->pending_lan_idr_channel.load(
                           std::memory_order_acquire)) ==
                           DeviceLink::PendingLanIdrChannel::Udp
                       ? "true"
                       : "false")
               << ",\"lanTcpNeedsFirstIdr\":"
               << (static_cast<DeviceLink::PendingLanIdrChannel>(
                       link->pending_lan_idr_channel.load(
                           std::memory_order_acquire)) ==
                           DeviceLink::PendingLanIdrChannel::Tcp
                       ? "true"
                       : "false")
               << ",\"lanUdpBytesTotalMonotonic\":"
               << link->lan_udp_bytes_total.load(std::memory_order_acquire)
               << ",\"lanRttUs\":" << link->lan_rtt_us.load()
               << ",\"lanJitterUs\":" << link->lan_jitter_us.load()
               << ",\"lanLossPpm\":" << link->lan_loss_ppm.load()
               << ",\"lanFecRecovered\":"
               << link->lan_fec_recovered_frames.load()
               << ",\"lanUnrecoverable\":"
               << link->lan_unrecoverable_frames.load()
               << ",\"lanTargetBitrateKbps\":"
               << link->lan_target_bitrate_kbps.load()
               << ",\"sessionGeneration\":"
               << link->session_generation.load(std::memory_order_relaxed)
               << ",\"sendWindowFrames\":" << send_window_delta
               << ",\"sendWindowElapsedNs\":" << send_window_elapsed_ns
               << ",\"sendWindowEpoch\":" << send_window_epoch
               << ",\"sendWindowLastCompleted\":" << send_window_last_completed
               << ",\"sendWindowRollbackCount\":" << send_window_rollback_count
               << ",\"sendWindowRollbackDetected\":"
               << (send_window_rollback_detected ? "true" : "false")
               << ",\"lanUdpBytesSent\":"
               << link->lan_udp_bytes_sent.load(std::memory_order_relaxed)
               << ",\"lanUdpFramesSent\":" << udp_frames_completed
               << ",\"udpFramesCompleted\":" << udp_frames_completed
               << ",\"udpFramesCompletedWindow\":" << udp_frames_window_delta
               << ",\"udpFramesCompletedWindowLast\":"
               << udp_frames_window_last_completed
               << ",\"lanTcpFallbackFrames\":"
               << link->lan_tcp_fallback_frames.load(std::memory_order_relaxed)
               << ",\"lanFallbackAttempts\":"
               << link->lan_fallback_attempts.load(std::memory_order_relaxed)
               << ",\"lanFallbackTcpQueuedFrames\":"
               << link->lan_fallback_tcp_queued_frames.load(
                      std::memory_order_relaxed)
               << ",\"lanFallbackTcpRejectedFrames\":"
               << link->lan_fallback_tcp_rejected_frames.load(
                      std::memory_order_relaxed)
               << ",\"lanFallbackResolvedAttempts\":"
               << link->lan_fallback_resolved_attempts.load(
                      std::memory_order_relaxed)
               << ",\"tcpFramesWritten\":" << tcp_frames_written
               << ",\"tcpFramesWrittenWindow\":"
               << tcp_frames_written_window_delta
               << ",\"tcpFramesWrittenWindowLast\":"
               << tcp_frames_written_window_last_completed
               << ",\"usbFramesSubmitAccepted\":" << usb_submit_accepted
               << ",\"usbFramesSubmitAcceptedWindow\":"
               << usb_submit_accepted_window_delta
               << ",\"usbFramesSubmitAcceptedWindowLast\":"
               << usb_submit_accepted_window_last_completed
               << ",\"tcpBytesWritten\":" << tcp_bytes_written
               << ",\"usbBytesSubmitAccepted\":" << usb_bytes_submit_accepted
               << ",\"usbCompletionAvailable\":false"
               << ",\"schedulerFramesEnqueued\":" << sched_enqueued
               << ",\"schedulerFramesEnqueuedWindow\":"
               << sched_enqueued_window_delta
               << ",\"schedulerFramesEnqueuedWindowLast\":"
               << sched_enqueued_window_last_completed
               << ",\"schedulerFramesSubmitted\":" << sched_submitted
               << ",\"schedulerFramesFailed\":" << sched_failed
               << ",\"schedulerFramesDropped\":" << sched_dropped
               << ",\"schedulerBytesEnqueued\":" << sched_bytes_enqueued
               << ",\"schedulerBytesSubmitted\":" << sched_bytes_submitted
               << ",\"schedulerBytesCompleted\":" << sched_bytes_completed
               << ",\"schedulerBytesPartial\":" << sched_bytes_partial
               << ",\"lanUdpDataBytesSent\":"
               << link->lan_udp_data_bytes_sent.load(std::memory_order_relaxed)
               << ",\"lanUdpFecBytesSent\":"
               << link->lan_udp_fec_bytes_sent.load(std::memory_order_relaxed)
               << ",\"lanUdpDatagramsSent\":"
               << link->lan_udp_datagrams_sent.load(std::memory_order_relaxed)
               << ",\"lanUdpFramesFailed\":"
               << link->lan_udp_frames_failed.load(std::memory_order_relaxed)
               << ",\"lanUdpPartialBytesSent\":"
               << link->lan_udp_partial_bytes_sent.load(std::memory_order_relaxed)
               << ",\"lanFallbackNoBindFrames\":"
               << link->lan_fallback_no_bind_frames.load(std::memory_order_relaxed)
               << ",\"lanFallbackConfigFrames\":"
               << link->lan_fallback_config_frames.load(std::memory_order_relaxed)
               << ",\"lanFallbackTooLargeFrames\":"
               << link->lan_fallback_frame_too_large_frames.load(std::memory_order_relaxed)
               << ",\"lanFallbackSessionGateFrames\":"
               << link->lan_fallback_session_gate_frames.load(std::memory_order_relaxed)
               << ",\"lanFallbackStreamMismatchFrames\":"
               << link->lan_fallback_stream_mismatch_frames.load(std::memory_order_relaxed)
               << ",\"lanFallbackSendErrorFrames\":"
               << link->lan_fallback_send_error_frames.load(std::memory_order_relaxed)
               << ",\"lanUdpWindowBytes\":" << udp_bytes_window_delta
               << ",\"lanTcpWindowBytes\":" << tcp_bytes_window_delta
               << ",\"lanFecWindow\":" << fec_window_delta
               << ",\"lanUnrecoverableWindow\":" << unrec_window_delta
               << ",\"lanUdpWindowLastCompleted\":"
               << udp_window_last_completed
               << ",\"lanTcpWindowLastCompleted\":"
               << tcp_window_last_completed
               << ",\"lanFecWindowLastCompleted\":"
               << fec_window_last_completed
               << ",\"lanUnrecoverableWindowLastCompleted\":"
               << unrec_window_last_completed
               << ",\"lanUdpWindowRollbackCount\":"
               << udp_window_rollback_count
               << ",\"lanTcpWindowRollbackCount\":"
               << tcp_window_rollback_count
               << ",\"lanFecWindowRollbackCount\":"
               << fec_window_rollback_count
               << ",\"lanUnrecoverableWindowRollbackCount\":"
               << unrec_window_rollback_count
               << ",\"lanUdpWindowRollbackDetected\":"
               << (udp_window_rollback_detected ? "true" : "false")
               << ",\"lanTcpWindowRollbackDetected\":"
               << (tcp_window_rollback_detected ? "true" : "false")
               << ",\"lanFecWindowRollbackDetected\":"
               << (fec_window_rollback_detected ? "true" : "false")
               << ",\"lanUnrecoverableWindowRollbackDetected\":"
               << (unrec_window_rollback_detected ? "true" : "false")
               << [&link] {
                    deskmate::protocol::SchedulerRecoveryStats rec{};
                    {
                      std::lock_guard diag_lock(link->idr_diag_mutex);
                      rec = link->idr_recovery_stats;
                    }
                    const char *last_wait_src =
                        rec.has_last_wait ? idr_reason_name(rec.last_wait_source)
                                          : "none";
                    const char *last_completed_src =
                        rec.has_last_completion
                            ? idr_reason_name(rec.last_completed_source)
                            : "none";
                    const char *last_request_src =
                        rec.has_last_request
                            ? idr_reason_name(rec.last_request_source)
                            : "none";
                    const char *paired_last_src =
                        rec.has_last_wait ? last_wait_src : last_request_src;
                    const char *first_write_semantics =
                        link->is_lan_link ? "record_written" : "submit_accepted";
                    std::ostringstream rec_json;
                    rec_json << ",\"idrRecoveryGeneration\":" << rec.generation
                             << ",\"idrRecoveryRequests\":" << rec.requests
                             << ",\"idrRecoveryPeerRequests\":" << rec.peer_requests
                             << ",\"idrRecoveryCongestionRequests\":"
                             << rec.congestion_requests
                             << ",\"idrRecoveryLocalModeRequests\":"
                             << rec.local_mode_requests
                             << ",\"idrRecoveryFirstWrites\":" << rec.first_writes
                             << ",\"idrRecoveryCompleted\":" << rec.completed
                             << ",\"idrRecoveryActiveRecords\":" << rec.active_records
                             << ",\"idrRecoveryHasLastWait\":"
                             << (rec.has_last_wait ? "true" : "false")
                             << ",\"idrRecoveryLastWaitNs\":"
                             << (rec.has_last_wait ? rec.last_wait_ns : 0U)
                             << ",\"idrRecoveryMaxWaitNs\":" << rec.max_wait_ns
                             << ",\"idrRecoveryLastSource\":\""
                             << json_escape(paired_last_src) << "\""
                             << ",\"idrRecoveryLastWaitSource\":\""
                             << json_escape(last_wait_src) << "\""
                             << ",\"idrRecoveryLastCompletedSource\":\""
                             << json_escape(last_completed_src) << "\""
                             << ",\"idrRecoveryLastRequestSource\":\""
                             << json_escape(last_request_src) << "\""
                             << ",\"idrRecoveryFirstWriteSemantics\":\""
                             << first_write_semantics << "\""
                             << ",\"configFirstFrameRequests\":"
                             << link->config_first_frame_requests.load(
                                    std::memory_order_relaxed);
                    return rec_json.str();
                  }()
               << ",\"lastReconnectDurationMs\":"
               << link->last_reconnect_duration_ms.load(std::memory_order_relaxed)
               << ",\"error\":\"" << json_escape(error) << "\"}";
  }
  links_json << "]";

  std::size_t standby_count = 0;
  {
    std::lock_guard lock(bridge->links_mutex);
    standby_count = bridge->standby_links.size();
  }
  std::string standby_status;
  deskmate::platform::RecentDisconnect recent_disconnect;
  std::string last_reconnect_source;
  std::uint64_t last_reconnect_attempts = 0;
  {
    std::lock_guard snap_lock(bridge->snapshot_mutex);
    standby_status = bridge->last_standby_status;
    recent_disconnect = bridge->last_recent_disconnect;
    last_reconnect_source = bridge->last_reconnect_source;
    last_reconnect_attempts = bridge->last_reconnect_attempts;
  }

  deskmate::platform::ConnectionDiagnosticSignals diag_signals;
  diag_signals.platform = deskmate::platform::DiagnosticHostPlatform::MacOS;
  diag_signals.service_running = bridge->discovery_worker.joinable();
  diag_signals.dry_run = false;
  diag_signals.system_sleeping = bridge->system_sleeping.load();
  diag_signals.has_active_streaming_session = has_active_streaming_session;
  diag_signals.has_healthy_active_session = has_healthy_active_session;
  diag_signals.has_blocked_device = device_blocked;
  diag_signals.has_manually_disconnected_device = !manual_ids.empty();
  diag_signals.in_awaiting_client_hello = in_awaiting_client_hello;
  diag_signals.awaiting_client_hello_ms = awaiting_client_hello_ms;
  if (waiting_since != std::chrono::steady_clock::time_point{}) {
    diag_signals.waiting_elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(snapshot_now -
                                                              waiting_since)
            .count();
  }
  diag_signals.has_enumerated_mobile_or_accessory =
      has_enumerated_mobile_or_accessory;
  diag_signals.port_busy_error = port_busy_error;
  diag_signals.occupying_processes = occupying_processes;
  diag_signals.consecutive_aoa_protocol_failures =
      consecutive_aoa_protocol_failures;
  diag_signals.suspected_device_label = suspected_non_aoa_label;
  diag_signals.active_device_label =
      primary_has_device ? primary_device.name : "";
  diag_signals.last_usb_error = primary_error;
  const auto fault =
      deskmate::platform::classify_connection_fault(diag_signals);
  auto action_id = [](deskmate::platform::ConnectionFaultAction action) {
    using A = deskmate::platform::ConnectionFaultAction;
    switch (action) {
      case A::None:
        return "none";
      case A::RetryReconnect:
        return "retry_reconnect";
      case A::CopyStopCommand:
        return "copy_stop_command";
      case A::KillOccupiedProcess:
        return "kill_occupied_process";
      case A::BindWinUsb:
        return "bind_winusb";
      case A::CopyDiagnostic:
        return "copy_diagnostic";
    }
    return "none";
  };

  std::ostringstream pending_json;
  pending_json << "[";
  for (std::size_t index = 0; index < pending_devices.size(); ++index) {
    if (index > 0) {
      pending_json << ",";
    }
    const auto &p = pending_devices[index];
    pending_json << "{\"id\":\"" << json_escape(p.id) << "\""
                 << ",\"name\":\"" << json_escape(p.name) << "\""
                 << ",\"manufacturer\":\"" << json_escape(p.manufacturer)
                 << "\""
                 << ",\"serial\":\"" << json_escape(p.serial) << "\""
                 << ",\"inAccessoryMode\":"
                 << (p.in_accessory_mode ? "true" : "false") << "}";
  }
  pending_json << "]";

  std::ostringstream json;
  std::ostringstream last_disconnect_json;
  last_disconnect_json << "{\"valid\":"
                       << (recent_disconnect.valid ? "true" : "false")
                       << ",\"reason\":\"" << json_escape(recent_disconnect.reason)
                       << "\",\"generation\":" << recent_disconnect.generation
                       << ",\"linkId\":" << recent_disconnect.link_id
                       << ",\"atUnixMs\":" << recent_disconnect.at_unix_ms << "}";
  json << "{\"activeLinkCount\":" << current_links.size()
       << ",\"activeMicLinkId\":"
       << bridge->active_mic_link_id.load(std::memory_order_acquire)
       << ",\"standbyLinkCount\":" << standby_count
       << ",\"standbyStatus\":\"" << json_escape(standby_status) << "\""
       << ",\"links\":" << links_json.str()
       << ",\"blockedDevices\":" << encode_json_string_array(blocked_names)
       << ",\"pendingConnectDevices\":" << pending_json.str()
       << ",\"manuallyDisconnectedIds\":" << encode_json_string_array(manual_ids)
       << ",\"manuallyDisconnectedNames\":" << encode_json_string_array(manual_names)
       << ",\"passivelyDisconnectedIds\":" << encode_json_string_array(passive_ids)
       << ",\"passivelyDisconnectedNames\":"
       << encode_json_string_array(passive_names)
       << ",\"lastPassiveDisconnectError\":\"" << json_escape(passive_error)
       << "\",\"lastDisconnectValid\":"
       << (recent_disconnect.valid ? "true" : "false")
       << ",\"lastDisconnectReason\":\""
       << json_escape(recent_disconnect.reason) << "\""
       << ",\"lastDisconnectGeneration\":"
       << recent_disconnect.generation
       << ",\"lastDisconnectLinkId\":" << recent_disconnect.link_id
       << ",\"lastDisconnectAtUnixMs\":" << recent_disconnect.at_unix_ms
       << ",\"lastDisconnect\":" << last_disconnect_json.str()
       << ",\"lastReconnectAttempts\":" << last_reconnect_attempts
       << ",\"lastReconnectSource\":\""
       << json_escape(last_reconnect_source) << "\""
       << ",\"state\":\"" << json_escape(primary_state) << "\""
       << ",\"running\":" << (any_running ? "true" : "false")
       << ",\"negotiated\":\"" << json_escape(primary_negotiated) << "\""
       << ",\"inputEnabled\":"
       << ((primary_input_enabled || any_input_enabled) ? "true" : "false")
       << ",\"framesSubmitted\":" << total_submitted
       << ",\"framesSent\":" << total_sent
       << ",\"framesRejected\":" << total_rejected
       << ",\"framesDroppedBacklog\":" << total_dropped_backlog
       << ",\"inputEvents\":" << total_inputs
       << ",\"reconnects\":" << total_reconnects << ",\"rxBytes\":" << total_rx
       << ",\"txBytes\":" << total_tx
       << ",\"bulkErrors\":" << total_bulk_errors << ",\"deviceId\":\""
       << json_escape(primary_has_device ? primary_device.id : "") << "\""
       << ",\"deviceName\":\""
       << json_escape(primary_has_device ? primary_device.name : "") << "\""
       << ",\"deviceManufacturer\":\""
       << json_escape(primary_has_device ? primary_device.manufacturer : "")
       << "\""
       << ",\"deviceSerial\":\""
       << json_escape(primary_has_device ? primary_device.serial : "") << "\""
       << ",\"deviceBlocked\":" << (device_blocked ? "true" : "false")
       << ",\"blockedDeviceName\":\"" << json_escape(blocked_name) << "\""
       << ",\"error\":\"" << json_escape(primary_error) << "\""
       << ",\"faultKind\":\"" << json_escape(fault.kind_id) << "\""
       << ",\"faultTitle\":\"" << json_escape(fault.title) << "\""
       << ",\"faultMessage\":\"" << json_escape(fault.message) << "\""
       << ",\"faultAction\":\"" << action_id(fault.action) << "\""
       << ",\"faultActionLabel\":\"" << json_escape(fault.action_label) << "\""
       << ",\"faultStopCommand\":\"" << json_escape(fault.stop_command) << "\""
       << ",\"faultIsWarning\":" << (fault.is_warning ? "true" : "false")
       << ",\"faultSummary\":\"" << json_escape(fault.diagnostic_summary)
       << "\"}";

  return copy_json_to_c_string(json);
}

void dm_bridge_set_blocked_devices(DMBridge *bridge,
                                   const char *const *device_ids,
                                   int32_t count) {
  if (bridge == nullptr) {
    return;
  }
  std::unordered_set<std::string> next_blocked;
  if (device_ids != nullptr && count > 0) {
    for (int32_t index = 0; index < count; ++index) {
      if (device_ids[index] != nullptr && device_ids[index][0] != '\0') {
        next_blocked.emplace(device_ids[index]);
      }
    }
  }
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    bridge->blocked_device_ids = std::move(next_blocked);
  }

  auto stop_if_blocked = [&bridge](const std::shared_ptr<DeviceLink> &link,
                                   std::atomic<bool> DeviceLink::*flag) {
    bool should_stop = false;
    {
      std::lock_guard snap_lock(link->snapshot_mutex);
      if (link->active_device_valid) {
        should_stop = is_device_blocked(bridge, link->active_device.id);
      }
    }
    if (should_stop) {
      (link.get()->*flag).store(true);
      link->notify_wake(true);
    }
  };
  for (const auto &link : snapshot_links(bridge)) {
    stop_if_blocked(link, &DeviceLink::disconnect_requested);
  }
  std::vector<std::shared_ptr<DeviceLink>> standby_snapshot;
  {
    std::lock_guard lock(bridge->links_mutex);
    standby_snapshot = bridge->standby_links;
  }
  for (const auto &link : standby_snapshot) {
    stop_if_blocked(link, &DeviceLink::stop_requested);
  }
  signal_discovery_wakeup(bridge, false);
}

void dm_bridge_set_auto_connect_on_plug(DMBridge *bridge, int32_t enabled) {
  if (bridge == nullptr) {
    return;
  }
  bridge->auto_connect_on_plug.store(enabled != 0);
  signal_discovery_wakeup(bridge);
}

void dm_bridge_set_manual_connect_devices(DMBridge *bridge,
                                          const char *const *device_ids,
                                          int32_t count) {
  if (bridge == nullptr) {
    return;
  }
  std::unordered_set<std::string> next_manual;
  if (device_ids != nullptr && count > 0) {
    for (int32_t index = 0; index < count; ++index) {
      if (device_ids[index] != nullptr && device_ids[index][0] != '\0') {
        next_manual.emplace(device_ids[index]);
      }
    }
  }
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    bridge->manual_connect_device_ids = std::move(next_manual);
  }
  signal_discovery_wakeup(bridge);
}

void dm_bridge_connect_pending_device(DMBridge *bridge, const char *device_id) {
  if (bridge == nullptr) {
    return;
  }
  const auto expires = std::chrono::steady_clock::now() + kExpectedIdentityTtl;
  std::string matched_port;
  {
    std::lock_guard snap_lock(bridge->snapshot_mutex);
    if (device_id != nullptr && device_id[0] != '\0') {
      for (const auto &p : bridge->pending_connect_devices) {
        if (p.id == device_id) {
          matched_port = p.port_path;
          break;
        }
      }
    }
  }
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    if (device_id == nullptr || device_id[0] == '\0') {
      bridge->manual_connect_allow_until["*"] = expires;
      bridge->manually_disconnected_ids.clear();
      bridge->manually_disconnected_names.clear();
    } else {
      const std::string target(device_id);
      bridge->manual_connect_allow_until[target] = expires;
      if (!matched_port.empty()) {
        bridge->manual_connect_allow_until["port:" + matched_port] = expires;
      }
      bridge->manually_disconnected_ids.erase(target);
      bridge->manually_disconnected_names.erase(target);
    }
    bridge->aoa_switch_cooldown.clear();
    bridge->aoa_unsupported_until.clear();
  }
  {
    std::lock_guard snap_lock(bridge->snapshot_mutex);
    bridge->port_busy_error = false;
  }
  bridge->clear_discovery_error();
  signal_discovery_wakeup(bridge);
}

void dm_bridge_disconnect_device(DMBridge *bridge, const char *device_id) {
  if (bridge == nullptr) {
    return;
  }
  const auto current_links = snapshot_links(bridge);
  for (const auto &link : current_links) {
    bool matches = false;
    std::string matched_id;
    std::string matched_name;
    {
      std::lock_guard snap_lock(link->snapshot_mutex);
      if (link->active_device_valid) {
        matches = (device_id == nullptr || device_id[0] == '\0' ||
                   link->active_device.id == device_id);
        if (matches) {
          matched_id = link->active_device.id;
          matched_name = link->active_device.name;
        }
      }
    }
    if (matches) {
      if (!matched_id.empty()) {
        std::lock_guard lock(bridge->device_policy_mutex);
        bridge->manually_disconnected_ids.insert(matched_id);
        bridge->manually_disconnected_names[matched_id] = matched_name;
        bridge->passively_disconnected_reasons.erase(matched_id);
      }
      link->disconnect_requested.store(true);
      link->notify_wake(true);
    }
  }
}

void dm_bridge_disconnect_link(DMBridge *bridge, uint64_t link_id) {
  auto link = find_link(bridge, link_id);
  if (link == nullptr) {
    return;
  }
  std::string dev_id;
  std::string dev_name;
  {
    std::lock_guard snap_lock(link->snapshot_mutex);
    if (link->active_device_valid) {
      dev_id = link->active_device.id;
      dev_name = link->active_device.name;
    }
  }
  if (!dev_id.empty()) {
    std::lock_guard lock(bridge->device_policy_mutex);
    bridge->manually_disconnected_ids.insert(dev_id);
    bridge->manually_disconnected_names[dev_id] = dev_name;
    bridge->passively_disconnected_reasons.erase(dev_id);
  }
  link->disconnect_requested.store(true);
  link->notify_wake(true);
}

void dm_bridge_reconnect_device(DMBridge *bridge, const char *device_id) {
  if (bridge == nullptr) {
    return;
  }
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    if (device_id == nullptr || device_id[0] == '\0') {
      bridge->manually_disconnected_ids.clear();
      bridge->manually_disconnected_names.clear();
      bridge->passively_disconnected_reasons.clear();
    } else {
      const std::string target(device_id);
      bridge->manually_disconnected_ids.erase(target);
      bridge->manually_disconnected_names.erase(target);
      bridge->passively_disconnected_reasons.erase(target);
    }
    bridge->aoa_switch_cooldown.clear();
    bridge->aoa_unsupported_until.clear();
  }
  {
    std::lock_guard snap_lock(bridge->snapshot_mutex);
    if (device_id == nullptr || device_id[0] == '\0') {
      bridge->manually_disconnected_device_ids.clear();
      bridge->manually_disconnected_device_names.clear();
      bridge->passively_disconnected_device_ids.clear();
      bridge->passively_disconnected_device_names.clear();
      bridge->last_passive_disconnect_error.clear();
    } else {
      const std::string target(device_id);
      erase_parallel_pair(bridge->manually_disconnected_device_ids,
                          bridge->manually_disconnected_device_names, target);
      erase_parallel_pair(bridge->passively_disconnected_device_ids,
                          bridge->passively_disconnected_device_names, target);
      if (bridge->passively_disconnected_device_ids.empty()) {
        bridge->last_passive_disconnect_error.clear();
      }
    }
    bridge->port_busy_error = false;
  }
  bridge->clear_discovery_error();
  std::vector<std::shared_ptr<DeviceLink>> standby_snapshot;
  {
    std::lock_guard lock(bridge->links_mutex);
    standby_snapshot = bridge->standby_links;
  }
  for (const auto &link : standby_snapshot) {
    bool match = (device_id == nullptr || device_id[0] == '\0');
    if (!match) {
      std::lock_guard snap_lock(link->snapshot_mutex);
      match = link->active_device_valid &&
              link->active_device.id == std::string(device_id);
    }
    if (match) {
      link->reconnect_requested.store(true);
      link->notify_wake(true);
    }
  }
  signal_discovery_wakeup(bridge);
}

void dm_bridge_handle_system_wake(DMBridge *bridge) {
  if (bridge == nullptr) {
    return;
  }
  bridge->log("[bridge] handling system wake recovery");
  {
    std::lock_guard lock(bridge->device_policy_mutex);
    bridge->sleep_started_at = {};
    bridge->aoa_switch_cooldown.clear();
    bridge->aoa_unsupported_until.clear();
    bridge->aoa_protocol_failure_counts.clear();
    bridge->expected_identity_by_port.clear();
    bridge->passively_disconnected_reasons.clear();
  }
  {
    std::lock_guard snap_lock(bridge->snapshot_mutex);
    bridge->passively_disconnected_device_ids.clear();
    bridge->passively_disconnected_device_names.clear();
    bridge->last_passive_disconnect_error.clear();
    bridge->port_busy_error = false;
    bridge->consecutive_aoa_protocol_failures = 0;
    bridge->suspected_non_aoa_label.clear();
    bridge->waiting_since = {};
  }
  bridge->clear_discovery_error();

  std::vector<std::shared_ptr<DeviceLink>> links_copy = snapshot_links(bridge);
  std::vector<std::shared_ptr<DeviceLink>> standby_copy;
  {
    std::lock_guard lock(bridge->links_mutex);
    standby_copy = bridge->standby_links;
  }

  for (const auto &link : links_copy) {
    if (link->io != nullptr && link->io->is_in_failed()) {
      link->log("[link " + std::to_string(link->link_id) +
                "] retiring failed USB handle after system wake");
      link->stop_requested.store(true);
      {
        std::lock_guard vlock(link->video_mutex);
        link->rx_wakeup = true;
      }
      link->notify_wake(true);
    }
  }

  for (const auto &link : standby_copy) {
    link->reconnect_requested.store(true);
    {
      std::lock_guard vlock(link->video_mutex);
      link->rx_wakeup = true;
    }
    link->notify_wake(true);
  }

  // Defer presence probing (`is_accessory_present_at`), stale link retirement,
  // and `libusb_context` reload strictly to `discovery_worker`, the sole owner
  // of `bridge->context`, before clearing `system_sleeping`.
  bridge->wake_recovery_pending.store(true);
  bridge->discovery_reload_requested.store(true);
  bridge->system_sleeping.store(false);
  signal_discovery_wakeup(bridge);
}

char *dm_bridge_scan_devices(DMBridge *bridge) {
  libusb_context *temp_ctx = nullptr;
  if (libusb_init(&temp_ctx) != LIBUSB_SUCCESS) {
    temp_ctx = nullptr;
  }
  libusb_context *ctx = temp_ctx;

  std::vector<UsbDeviceIdentity> found;
  if (ctx != nullptr) {
    libusb_device **devices = nullptr;
    const ssize_t count = libusb_get_device_list(ctx, &devices);
    if (count >= 0) {
      for (ssize_t index = 0; index < count; ++index) {
        libusb_device *dev = devices[index];
        libusb_device_descriptor desc{};
        if (libusb_get_device_descriptor(dev, &desc) != LIBUSB_SUCCESS) {
          continue;
        }
        const bool accessory = is_accessory_device(dev, desc);
        if (!accessory && !is_aoa_switch_candidate(dev, desc)) {
          continue;
        }
        if (!accessory && bridge != nullptr) {
          const std::string instance_key = format_device_instance_key(
              libusb_get_bus_number(dev), libusb_get_device_address(dev),
              desc.idVendor, desc.idProduct);
          std::lock_guard lock(bridge->device_policy_mutex);
          auto unsup = bridge->aoa_unsupported_until.find(instance_key);
          if (unsup != bridge->aoa_unsupported_until.end() &&
              std::chrono::steady_clock::now() < unsup->second) {
            continue;
          }
        }
        UsbDeviceIdentity identity;
        inspect_usb_device(bridge, dev, desc, nullptr, true, identity);
        if (!identity.id.empty()) {
          found.push_back(std::move(identity));
        }
      }
      libusb_free_device_list(devices, 1);
    }
  } else if (bridge != nullptr) {
    const auto current_links = snapshot_links(bridge);
    for (const auto &link : current_links) {
      std::lock_guard snap_lock(link->snapshot_mutex);
      if (link->active_device_valid && !link->active_device.id.empty()) {
        found.push_back(link->active_device);
      }
    }
  }

  if (temp_ctx != nullptr) {
    libusb_exit(temp_ctx);
  }

  std::ostringstream json;
  json << "[";
  for (std::size_t index = 0; index < found.size(); ++index) {
    if (index > 0) {
      json << ",";
    }
    const auto &item = found[index];
    json << "{\"id\":\"" << json_escape(item.id) << "\""
         << ",\"name\":\"" << json_escape(item.name) << "\""
         << ",\"manufacturer\":\"" << json_escape(item.manufacturer) << "\""
         << ",\"serial\":\"" << json_escape(item.serial) << "\""
         << ",\"inAccessoryMode\":"
         << (item.in_accessory_mode ? "true" : "false") << "}";
  }
  json << "]";
  return copy_json_to_c_string(json);
}

}  // extern "C"
