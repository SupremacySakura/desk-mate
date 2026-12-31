#include "deskmate/windows/host_controller.hpp"
#include "deskmate/windows/host_session.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_set>

#ifdef _WIN32
#include <windows.h>
#endif

namespace deskmate::windows {

void HostController::request_capture_sync(
    const std::shared_ptr<LinkChannel>& ch, bool force_even_if_in_flight) {
  if (ch == nullptr) {
    return;
  }
  ch->capture_sync.request_sync(force_even_if_in_flight);
}

void HostController::ensure_capture_for_channel(
    const std::shared_ptr<LinkChannel>& ch) {
  if (ch == nullptr || ch->session == nullptr ||
      ch->stop_requested.load(std::memory_order_acquire) ||
      ch->finished.load(std::memory_order_acquire) ||
      discovery_stop_.load(std::memory_order_acquire)) {
    return;
  }
  std::lock_guard cap_lock(ch->capture_mutex);
  if (ch->strict_watchdog_recover_pending.exchange(false,
                                                   std::memory_order_acq_rel)) {
    // P4: single topology re-ensure + DXGI reopen for strict virtual displays
    // that reported 0 presented frames within 1.5s of starting capture.
    std::optional<DisplayPathAddress> target =
        vdd_.target_for_link(ch->link_id);
    if (!target.has_value()) {
      std::lock_guard lock(mutex_);
      if (ch->monitor_target_id != 0) {
        target = DisplayPathAddress{ch->monitor_adapter_low,
                                    ch->monitor_adapter_high,
                                    ch->monitor_target_id};
      }
    }
    if (target.has_value() && target->target_id != 0) {
      std::string topo_log;
      std::optional<DisplayPathAddress> updated_target;
      const auto outcome = vdd_.ensure_extended_topology_checked(
          topo_log, false, target, &updated_target);
      if (updated_target.has_value() && updated_target->target_id != 0 &&
          !(*updated_target == *target)) {
        if (vdd_.update_link_target(ch->link_id, *updated_target)) {
          std::lock_guard lock(mutex_);
          ch->monitor_adapter_low = updated_target->adapter_low;
          ch->monitor_adapter_high = updated_target->adapter_high;
          ch->monitor_target_id = updated_target->target_id;
        }
      }
      append_log("[link " + std::to_string(ch->link_id) +
                 "] 严格首帧看门狗执行拓扑恢复: outcome=" +
                 std::to_string(static_cast<int>(outcome)) +
                 (topo_log.empty() ? std::string{} : (" " + topo_log)));
    }
    {
      std::lock_guard lock(mutex_);
      if (ch->capture != nullptr) {
        ch->capture->request_reopen_duplication();
      }
    }
    return;
  }
  const bool force_restart =
      ch->capture_force_restart.exchange(false, std::memory_order_acq_rel);
  const bool want_video =
      video_enabled_.load(std::memory_order_acquire) &&
      ch->video_enabled.load(std::memory_order_acquire) &&
      !ch->session->is_lan_silenced() &&
      ch->session->capture_requested();
  const auto profile = ch->session->negotiated_profile();
  const auto work_mode = ch->session->work_mode();
  auto quality_rev = ch->session->stream_quality_revision();
  auto quality = ch->session->stream_quality();
  for (int attempt = 0; attempt < 4; ++attempt) {
    const auto rev_after = ch->session->stream_quality_revision();
    if (rev_after == quality_rev) {
      break;
    }
    quality_rev = rev_after;
    quality = ch->session->stream_quality();
  }
  auto color_rev = ch->session->color_profile_revision();
  auto color_prof = ch->session->color_profile();
  for (int attempt = 0; attempt < 4; ++attempt) {
    const auto rev_after = ch->session->color_profile_revision();
    if (rev_after == color_rev) {
      break;
    }
    color_rev = rev_after;
    color_prof = ch->session->color_profile();
  }

  if (work_mode == deskmate::protocol::WorkMode::DrawingTablet) {
    stop_capture_for_channel_locked(ch);
    {
      std::lock_guard lock(mutex_);
      ch->dpi_scale_applied = false;
      ch->snapback_restored_for_display = false;
      ch->display_binding_ready = false;
      ch->last_vdd_failure = {};
    }
    {
      std::lock_guard ilock(ch->injector_mutex);
      ch->input_target_mode.reset();
    }
    release_virtual_display_for_channel(
        ch, "切换至数位板模式，已移除独立虚拟扩展屏");
    std::uint32_t target_w = 0;
    std::uint32_t target_h = 0;
    bool has_physical = false;
    {
      std::lock_guard lock(mutex_);
      refresh_monitors_locked();
      has_physical = has_physical_monitor_locked();
      const auto* phys = pick_physical_mirror_monitor_locked(ch);
      if (phys != nullptr) {
        ch->monitor_handle = phys->handle;
        ch->monitor_device_name = phys->name;
        ch->monitor_display_id = phys->display_id;
        ch->monitor_adapter_low = phys->adapter_low;
        ch->monitor_adapter_high = phys->adapter_high;
        ch->monitor_target_id = phys->target_id;
        target_w = static_cast<std::uint32_t>(std::max(0, phys->width));
        target_h = static_cast<std::uint32_t>(std::max(0, phys->height));
        bind_display_input_locked(*ch, *phys, work_mode);
        ch->capture_error.clear();
      } else {
        ch->monitor_handle = 0;
        ch->monitor_device_name.clear();
        ch->monitor_display_id = 0;
        ch->capture_error = "当前宿主机没有可用的物理显示器，无法进入数位板模式。";
      }
      ch->capture_work_mode = work_mode;
      ch->resolution_reconfigure_guard.on_mode_changed(work_mode);
    }
    ch->session->set_mirror_available(has_physical);
    if (target_w > 0 && target_h > 0) {
      ch->session->send_tablet_target_info(target_w, target_h);
      {
        std::lock_guard wlock(ch->wake_mutex);
        ch->wakeup = true;
      }
      wake_channel(ch);
    }
    return;
  }
  if (!want_video) {
    stop_capture_for_channel_locked(ch);
    return;
  }
  if (!profile.has_value()) {
    return;
  }

  const auto req_dr_raw =
      static_cast<std::uint8_t>(color_prof.dynamic_range_mode);
  const bool known_dr = deskmate::protocol::is_known_dynamic_range_mode(
      color_prof.dynamic_range_mode);
  const auto req_dr = known_dr ? color_prof.dynamic_range_mode
                               : deskmate::protocol::DynamicRangeMode::Sdr8Bit;
  const bool unknown_dr_fb = !known_dr;
  bool runtime_latched = false;
  deskmate::protocol::PixelFormat prev_active_pf =
      deskmate::protocol::PixelFormat::Nv12;
  bool cap_running_now = false;
  {
    std::lock_guard lock(mutex_);
    ch->requested_color_profile_mode = color_prof.color_mode;
    ch->requested_dynamic_range_raw = req_dr_raw;
    ch->requested_dynamic_range_mode = req_dr;
    ch->unknown_dynamic_range_fallback = unknown_dr_fb;
    runtime_latched = ch->runtime_main10_fallback_latched;
    prev_active_pf = ch->active_capture_pixel_format;
    cap_running_now =
        (ch->capture != nullptr &&
         ch->capture_active.load(std::memory_order_acquire) &&
         ch->capture->running());
    ch->resolution_reconfigure_guard.on_current_resolution(
        work_mode, profile->resolution.width, profile->resolution.height);
  }
  const bool negotiated_hevc =
      (profile->encoder == deskmate::protocol::VideoEncoder::Hevc);
  PixelFormatSyncInput sync_in{};
  sync_in.requested_dynamic_range = req_dr;
  sync_in.unknown_dynamic_range = unknown_dr_fb;
  sync_in.peer_supports_hdr10 = ch->session->peer_supports_hdr10();
  sync_in.hevc_active = negotiated_hevc;
  sync_in.hardware_main10_available = hevc_main10_available_;
  sync_in.runtime_main10_fallback_latched = runtime_latched;
  sync_in.negotiated_pixel_format = profile->pixel_format;
  sync_in.active_capture_pixel_format = prev_active_pf;
  const bool is_reconfiguring = ch->session->is_reconfiguring();
  const bool awaiting_first_idr = ch->session->is_awaiting_first_idr();
  sync_in.capture_running = cap_running_now;
  sync_in.is_reconfiguring = is_reconfiguring || awaiting_first_idr;
  sync_in.awaiting_first_idr = awaiting_first_idr;
  sync_in.color_profile_received = (color_rev > 0);
  const auto sync_plan = plan_pixel_format_sync(sync_in);
  if (sync_in.is_reconfiguring && !sync_in.awaiting_first_idr) {
    // Stop the old-format capture immediately during AwaitingReady / AwaitingCommitted
    // so stale NV12/P010 frames cannot keep flooding the queue or stall reconfiguration.
    stop_capture_for_channel_locked(ch);
    return;
  }
  if (sync_plan.kind == PixelFormatSyncKind::ReconfigureAndWait) {
    stop_capture_for_channel_locked(ch);
    if (ch->session->request_pixel_format_reconfigure(
            sync_plan.target_pixel_format)) {
      { std::lock_guard wlock(ch->wake_mutex); ch->wakeup = true; }
      signal_channel(ch);
    }
    return;
  }

  const bool is_mirror =
      work_mode == deskmate::protocol::WorkMode::MirrorDisplay;
  const double negotiated_hz =
      deskmate::protocol::decode_refresh_hz(profile->resolution.refresh_hz);
  const double target_hz = resolve_effective_refresh_hz(
      negotiated_hz, static_cast<double>(options_.refresh_hz));
  const int target_hz_int =
      std::max(1, static_cast<int>(std::lround(target_hz)));

  const auto color_req = resolve_capture_color_request(
      color_rev, sync_plan.target_pixel_format, req_dr, req_dr_raw,
      unknown_dr_fb);
  const bool peer_supports_hdr10 = sync_in.peer_supports_hdr10;
  const bool usb_high_speed_cap = ch->session->is_usb_high_speed_or_slower();
  const auto eval_vdd_backend = vdd_status_cached(false).backend;
  const auto now_ns = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());

  double prev_hz = 0.0;
  std::uint64_t prev_color_rev = 0;
  std::uint64_t prev_quality_rev = 0;
  deskmate::protocol::StreamQualityPreset desired_quality_preset =
      quality.preset;
  std::uint16_t desired_max_bitrate_mbps = quality.max_bitrate_mbps;
  CaptureReuseDecision reuse_decision{};
  EffectiveCaptureConfig active_cfg_snapshot{};
  bool cap_is_running = false;
  bool should_abort_for_stop = false;
  {
    std::lock_guard lock(mutex_);
    if (force_restart) {
      ch->capture_profile.reset();
      ch->capture_effective_config.valid = false;
      ch->retry_after = {};
      ch->retry_after_ns.store(0, std::memory_order_release);
    }
    bool mirror_source_changed = false;
    std::uintptr_t desired_mon_handle = ch->monitor_handle;
    std::string desired_mon_name = ch->monitor_device_name;
    std::uint32_t desired_adapter_low = ch->monitor_adapter_low;
    std::int32_t desired_adapter_high = ch->monitor_adapter_high;
    std::uint32_t desired_target_id = ch->monitor_target_id;
    bool desired_is_virtual =
        ch->capture_effective_config.valid
            ? ch->capture_effective_config.is_virtual_display
            : (!is_mirror && auto_virtual_display_);
    if (is_mirror && ch->capture != nullptr) {
      const auto* desired_phys = pick_physical_mirror_monitor_locked(ch);
      if (desired_phys != nullptr) {
        desired_mon_handle = desired_phys->handle;
        desired_mon_name = desired_phys->name;
        desired_adapter_low = desired_phys->adapter_low;
        desired_adapter_high = desired_phys->adapter_high;
        desired_target_id = desired_phys->target_id;
        desired_is_virtual = false;
        if (desired_phys->name != ch->monitor_device_name) {
          mirror_source_changed = true;
        }
      }
    }

    cap_is_running =
        (ch->capture != nullptr &&
         ch->capture_active.load(std::memory_order_acquire) &&
         ch->capture->running());
    active_cfg_snapshot = ch->capture_effective_config;
    prev_color_rev = ch->capture_color_profile_revision;
    prev_quality_rev = ch->capture_quality_revision;
    desired_quality_preset = ch->quality_override.value_or(quality.preset);
    desired_max_bitrate_mbps = quality.max_bitrate_mbps;

    EffectiveCaptureConfig desired_cfg{};
    desired_cfg.valid = true;
    desired_cfg.is_lan = ch->is_lan;
    desired_cfg.work_mode = work_mode;
    desired_cfg.profile = *profile;
    desired_cfg.refresh_hz = target_hz;
    desired_cfg.quality_preset = desired_quality_preset;
    desired_cfg.max_bitrate_mbps = desired_max_bitrate_mbps;
    desired_cfg.usb_high_speed_cap = usb_high_speed_cap;
    desired_cfg.monitor_handle = desired_mon_handle;
    desired_cfg.monitor_device_name = desired_mon_name;
    desired_cfg.monitor_adapter_low = desired_adapter_low;
    desired_cfg.monitor_adapter_high = desired_adapter_high;
    desired_cfg.monitor_target_id = desired_target_id;
    desired_cfg.is_virtual_display = desired_is_virtual;
    desired_cfg.vdd_backend = eval_vdd_backend;
    desired_cfg.requested_color_mode = color_prof.color_mode;
    desired_cfg.requested_dynamic_range_raw =
        color_req.requested_dynamic_range_raw;
    desired_cfg.requested_dynamic_range = color_req.dynamic_range_mode;
    desired_cfg.pixel_format = sync_plan.target_pixel_format;
    desired_cfg.fallback_8bit = sync_plan.fallback_8bit;
    desired_cfg.unknown_dynamic_range = color_req.unknown_dynamic_range;
    desired_cfg.peer_supports_hdr10 = peer_supports_hdr10;
    desired_cfg.hardware_main10_available = hevc_main10_available_;

    const bool same_monitor_identity =
        active_cfg_snapshot.valid &&
        active_cfg_snapshot.monitor_handle == desired_cfg.monitor_handle &&
        active_cfg_snapshot.monitor_device_name ==
            desired_cfg.monitor_device_name &&
        active_cfg_snapshot.monitor_adapter_low ==
            desired_cfg.monitor_adapter_low &&
        active_cfg_snapshot.monitor_adapter_high ==
            desired_cfg.monitor_adapter_high &&
        active_cfg_snapshot.monitor_target_id ==
            desired_cfg.monitor_target_id &&
        active_cfg_snapshot.is_virtual_display ==
            desired_cfg.is_virtual_display;

    if (desired_cfg.fallback_8bit ||
        desired_cfg.pixel_format == deskmate::protocol::PixelFormat::Nv12 ||
        desired_cfg.requested_dynamic_range ==
            deskmate::protocol::DynamicRangeMode::Sdr8Bit) {
      desired_cfg.effective_dynamic_range =
          deskmate::protocol::DynamicRangeMode::Sdr8Bit;
    } else if (desired_cfg.requested_dynamic_range ==
               deskmate::protocol::DynamicRangeMode::Sdr10Bit) {
      desired_cfg.effective_dynamic_range =
          deskmate::protocol::DynamicRangeMode::Sdr10Bit;
    } else if (same_monitor_identity &&
               active_cfg_snapshot.requested_dynamic_range ==
                   desired_cfg.requested_dynamic_range &&
               active_cfg_snapshot.vdd_backend == desired_cfg.vdd_backend) {
      desired_cfg.effective_dynamic_range =
          active_cfg_snapshot.effective_dynamic_range;
    } else {
      desired_cfg.effective_dynamic_range = desired_cfg.requested_dynamic_range;
    }

    if (same_monitor_identity &&
        active_cfg_snapshot.requested_color_mode ==
            desired_cfg.requested_color_mode &&
        active_cfg_snapshot.effective_dynamic_range ==
            desired_cfg.effective_dynamic_range) {
      desired_cfg.effective_color_mode =
          active_cfg_snapshot.effective_color_mode;
    } else {
      desired_cfg.effective_color_mode = color_profile_mode_for_effective(
          resolve_effective_color_space(desired_cfg.requested_color_mode,
                                        false));
    }

    CaptureReuseEvalInput eval_in{};
    eval_in.is_lan = ch->is_lan;
    eval_in.capture_running = cap_is_running;
    eval_in.has_effective_config = active_cfg_snapshot.valid;
    eval_in.force_restart = force_restart;
    eval_in.stopping_or_failed =
        ch->stop_requested.load(std::memory_order_acquire) ||
        ch->finished.load(std::memory_order_acquire) ||
        discovery_stop_.load(std::memory_order_acquire);
    eval_in.mirror_source_changed = mirror_source_changed;
    eval_in.within_retry_backoff =
        (std::chrono::steady_clock::now() < ch->retry_after);
    eval_in.prev_quality_revision = ch->capture_quality_revision;
    eval_in.cur_quality_revision = quality_rev;
    eval_in.prev_color_profile_revision = ch->capture_color_profile_revision;
    eval_in.cur_color_profile_revision = color_rev;
    eval_in.has_prev_profile = ch->capture_profile.has_value();
    eval_in.prev_work_mode = ch->capture_work_mode;
    if (ch->capture_profile.has_value()) {
      eval_in.prev_profile = *ch->capture_profile;
    }
    eval_in.prev_refresh_hz = ch->capture_refresh_hz;
    eval_in.prev_active_pixel_format = ch->active_capture_pixel_format;
    eval_in.active_config = active_cfg_snapshot;
    eval_in.desired_config = desired_cfg;

    should_abort_for_stop = eval_in.stopping_or_failed;
    reuse_decision = evaluate_capture_reuse(eval_in);
    if (reuse_decision.decision == CaptureRestartDecision::ReuseSameConfig ||
        reuse_decision.decision == CaptureRestartDecision::WaitRetry ||
        (reuse_decision.decision ==
             CaptureRestartDecision::ReuseEquivalentLanColorProfile &&
         !ch->capture_force_restart.load(std::memory_order_acquire))) {
      if (reuse_decision.update_color_profile_revision) {
        ch->capture_color_profile_revision = color_rev;
      }
      if (reuse_decision.update_quality_revision) {
        ch->capture_quality_revision = quality_rev;
      }
      ch->capture_diag.record_decision(now_ns, reuse_decision.decision,
                                       reuse_decision.reason, color_rev,
                                       quality_rev);
    } else if (reuse_decision.decision !=
                   CaptureRestartDecision::HotUpdateQuality &&
               !should_abort_for_stop) {
      ch->capture_diag.record_decision(now_ns, reuse_decision.decision,
                                       reuse_decision.reason, color_rev,
                                       quality_rev);
    }
    prev_hz = ch->capture_refresh_hz;
  }

  if (should_abort_for_stop) {
    return;
  }
  if (reuse_decision.decision == CaptureRestartDecision::ReuseSameConfig) {
    if (awaiting_first_idr && ch->capture != nullptr) {
      ch->capture->request_keyframe();
    }
    if (reuse_decision.update_quality_revision) {
      if (ch->session->stream_quality_revision() != quality_rev ||
          ch->session->color_profile_revision() != color_rev ||
          ch->capture_force_restart.load(std::memory_order_acquire)) {
        request_capture_sync(ch, true);
      }
      append_log("[link " + std::to_string(ch->link_id) +
                 "] 复用现有采集（有效画质未变 quality_rev=" +
                 std::to_string(prev_quality_rev) + "->" +
                 std::to_string(quality_rev) + "）");
    }
    return;
  }
  if (reuse_decision.decision == CaptureRestartDecision::WaitRetry) {
    return;
  }
  if (reuse_decision.decision ==
          CaptureRestartDecision::ReuseEquivalentLanColorProfile &&
      !ch->capture_force_restart.load(std::memory_order_acquire)) {
    if (awaiting_first_idr && ch->capture != nullptr) {
      ch->capture->request_keyframe();
    }
    const auto ack_mode = active_cfg_snapshot.effective_color_mode;
    const auto ack_dr = active_cfg_snapshot.effective_dynamic_range;
    const bool ack_fb8 = active_cfg_snapshot.fallback_8bit;
    const bool ack_sent =
        ch->session->send_color_profile_ack(ack_mode, ack_dr, ack_fb8);
    {
      std::lock_guard lock(mutex_);
      ch->pending_color_profile_ack = !ack_sent;
      if (!ack_sent) {
        ch->pending_color_profile_mode = ack_mode;
        ch->pending_color_profile_dynamic_range = ack_dr;
        ch->pending_color_profile_fallback_8bit = ack_fb8;
      }
    }
    if (ack_sent) {
      {
        std::lock_guard wlock(ch->wake_mutex);
        ch->wakeup = true;
      }
      signal_channel(ch);
    }
    if (ch->session->color_profile_revision() != color_rev ||
        ch->session->stream_quality_revision() != quality_rev ||
        ch->capture_force_restart.load(std::memory_order_acquire)) {
      request_capture_sync(ch, true);
    }
    append_log("[link " + std::to_string(ch->link_id) +
               "] 复用现有采集（LAN 等效颜色配置 color_rev=" +
               std::to_string(prev_color_rev) + "->" +
               std::to_string(color_rev) +
               (reuse_decision.update_quality_revision
                    ? (" quality_rev=" + std::to_string(prev_quality_rev) +
                       "->" + std::to_string(quality_rev))
                    : std::string{}) +
               " dr=" + std::to_string(static_cast<int>(ack_dr)) + " pixFmt=" +
               (active_cfg_snapshot.pixel_format ==
                        deskmate::protocol::PixelFormat::P010
                    ? "P010"
                    : "NV12") +
               " ack=" + (ack_sent ? "sent" : "pending") + ")");
    return;
  }

  bool fallback_from_hot_update = false;
  if (reuse_decision.decision == CaptureRestartDecision::HotUpdateQuality &&
      !ch->capture_force_restart.load(std::memory_order_acquire)) {
    CaptureEncoder* cap_ptr = nullptr;
    {
      std::lock_guard lock(mutex_);
      cap_ptr = ch->capture.get();
    }
    const bool hot_ok =
        cap_ptr != nullptr &&
        cap_ptr->apply_quality_live(desired_quality_preset,
                                    desired_max_bitrate_mbps);
    if (hot_ok) {
      const std::uint32_t target_bps = compute_target_bitrate_bps(
          profile->resolution.width, profile->resolution.height, target_hz_int,
          negotiated_hevc, desired_quality_preset, desired_max_bitrate_mbps,
          usb_high_speed_cap);
      {
        std::lock_guard lock(mutex_);
        if (reuse_decision.update_quality_revision) {
          ch->capture_quality_revision = quality_rev;
        }
        if (reuse_decision.update_color_profile_revision) {
          ch->capture_color_profile_revision = color_rev;
        }
        ch->capture_effective_config.quality_preset = desired_quality_preset;
        ch->capture_effective_config.max_bitrate_mbps =
            desired_max_bitrate_mbps;
        ch->last_applied_abr_bitrate_kbps = target_bps / 1000U;
        ch->capture_diag.record_quality_hot_update(now_ns, true, color_rev,
                                                   quality_rev);
      }
      if (awaiting_first_idr) {
        std::lock_guard lock(mutex_);
        if (ch->capture != nullptr) {
          ch->capture->request_keyframe();
        }
      }
      std::string ack_tag;
      if (reuse_decision.send_color_profile_ack) {
        const auto ack_mode = active_cfg_snapshot.effective_color_mode;
        const auto ack_dr = active_cfg_snapshot.effective_dynamic_range;
        const bool ack_fb8 = active_cfg_snapshot.fallback_8bit;
        const bool ack_sent =
            ch->session->send_color_profile_ack(ack_mode, ack_dr, ack_fb8);
        {
          std::lock_guard lock(mutex_);
          ch->pending_color_profile_ack = !ack_sent;
          if (!ack_sent) {
            ch->pending_color_profile_mode = ack_mode;
            ch->pending_color_profile_dynamic_range = ack_dr;
            ch->pending_color_profile_fallback_8bit = ack_fb8;
          }
        }
        if (ack_sent) {
          {
            std::lock_guard wlock(ch->wake_mutex);
            ch->wakeup = true;
          }
          signal_channel(ch);
        }
        ack_tag = ack_sent ? " ack=sent" : " ack=pending";
      }
      if (ch->session->color_profile_revision() != color_rev ||
          ch->session->stream_quality_revision() != quality_rev ||
          ch->capture_force_restart.load(std::memory_order_acquire)) {
        request_capture_sync(ch, true);
      }
      append_log("[link " + std::to_string(ch->link_id) +
                 "] 画质热更新生效（免重启 quality_rev=" +
                 std::to_string(prev_quality_rev) + "->" +
                 std::to_string(quality_rev) + " preset=" +
                 std::to_string(static_cast<int>(desired_quality_preset)) +
                 " maxMbps=" + std::to_string(desired_max_bitrate_mbps) +
                 " targetMbps=" + std::to_string(target_bps / 1'000'000U) +
                 (reuse_decision.update_color_profile_revision
                      ? (" color_rev=" + std::to_string(prev_color_rev) + "->" +
                         std::to_string(color_rev))
                      : std::string{}) +
                 ack_tag + ")");
      return;
    }
    {
      std::lock_guard lock(mutex_);
      ch->capture_diag.record_quality_hot_update(now_ns, false, color_rev,
                                                 quality_rev);
    }
    fallback_from_hot_update = true;
    append_log("[link " + std::to_string(ch->link_id) +
               "] 画质热更新失败，回退完整采集编码重建（quality_rev=" +
               std::to_string(prev_quality_rev) + "->" +
               std::to_string(quality_rev) + " preset=" +
               std::to_string(static_cast<int>(desired_quality_preset)) +
               " maxMbps=" + std::to_string(desired_max_bitrate_mbps) + ")");
  }

  const auto start_reason =
      fallback_from_hot_update ? CaptureRestartReason::QualityHotUpdateFallback
                               : reuse_decision.reason;

  auto steady_now_ns = []() -> std::uint64_t {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
  };
  CaptureStartupTimings startup_stage_timings{};
  const std::uint64_t stop_prev_begin_ns = steady_now_ns();
  {
    std::lock_guard lock(mutex_);
    ch->display_binding_ready = false;
    std::lock_guard ilock(ch->injector_mutex);
    ch->input_target_mode.reset();
    if (ch->injector != nullptr) {
      ch->injector->reset();
    }
  }
  stop_capture_for_channel_locked(ch);
  startup_stage_timings.stop_prev_ns = steady_now_ns() - stop_prev_begin_ns;

  CaptureOptions cap_opts;
  cap_opts.idle_fps_policy_enabled =
      idle_fps_policy_enabled_.load(std::memory_order_acquire);
  cap_opts.idle_fps = idle_fps_.load(std::memory_order_acquire);
  {
    std::lock_guard lock(mutex_);
    if (ch->performance_preset_override.has_value()) {
      if (const auto spec =
              performance_preset_spec(*ch->performance_preset_override);
          spec.has_value() && spec->updates_idle_policy) {
        cap_opts.idle_fps_policy_enabled = spec->idle_fps_enabled;
        cap_opts.idle_fps =
            normalize_idle_fps_value(spec->idle_fps_enabled, spec->idle_fps);
      }
    }
  }
  cap_opts.hevc = negotiated_hevc;
  cap_opts.pixel_format = sync_plan.target_pixel_format;
  cap_opts.dynamic_range_mode = color_req.dynamic_range_mode;
  cap_opts.requested_dynamic_range_raw = color_req.requested_dynamic_range_raw;
  cap_opts.peer_supports_hdr10 = peer_supports_hdr10;
  cap_opts.hardware_main10_available = hevc_main10_available_;
  cap_opts.force_fallback_8bit = sync_plan.fallback_8bit;
  cap_opts.width = profile->resolution.width;
  cap_opts.height = profile->resolution.height;
  cap_opts.refresh_hz = target_hz;
  {
    std::lock_guard lock(mutex_);
    cap_opts.quality_preset = ch->quality_override.value_or(quality.preset);
  }
  cap_opts.max_bitrate_mbps = quality.max_bitrate_mbps;
  cap_opts.color_profile_mode = color_prof.color_mode;
  cap_opts.usb_high_speed_cap = usb_high_speed_cap;

  std::string monitor_label = "none";
  bool active_monitor_is_virtual = false;
  std::optional<MonitorInfo> pending_input_monitor;

  if (is_mirror) {
    // MirrorDisplay destroys this device's virtual extended display
    // immediately so open windows return to the physical desktop.
    {
      std::lock_guard lock(mutex_);
      ch->dpi_scale_applied = false;
      ch->snapback_restored_for_display = false;
      ch->last_vdd_failure = {};
    }
    release_virtual_display_for_channel(
        ch, "切换至镜像主屏模式，已移除独立虚拟扩展屏");

    int phys_w = 0;
    int phys_h = 0;
    bool has_physical = false;
    const std::uint64_t mirror_mon_begin_ns = steady_now_ns();
    {
      std::lock_guard lock(mutex_);
      refresh_monitors_locked();
      has_physical = has_physical_monitor_locked();
      const auto* phys = pick_physical_mirror_monitor_locked(ch);
      if (phys != nullptr) {
        ch->monitor_handle = phys->handle;
        ch->monitor_device_name = phys->name;
        ch->monitor_display_id = phys->display_id;
        ch->monitor_adapter_low = phys->adapter_low;
        ch->monitor_adapter_high = phys->adapter_high;
        ch->monitor_target_id = phys->target_id;
        monitor_label = phys->name + " (镜像)";
        phys_w = phys->width;
        phys_h = phys->height;
        pending_input_monitor = *phys;
        cap_opts.monitor_handle = phys->handle;
        cap_opts.monitor_device_name = phys->name;
        cap_opts.monitor_adapter_low = phys->adapter_low;
        cap_opts.monitor_adapter_high = phys->adapter_high;
        cap_opts.monitor_target_id = phys->target_id;
      } else {
        ch->monitor_handle = 0;
        ch->monitor_device_name.clear();
        ch->monitor_display_id = 0;
        ch->monitor_adapter_low = 0;
        ch->monitor_adapter_high = 0;
        ch->monitor_target_id = 0;
        ch->capture_error = "当前宿主机没有可用的物理显示器，无法进入镜像模式。";
        ch->retry_after =
            std::chrono::steady_clock::now() + std::chrono::seconds(3);
        ch->retry_after_ns.store(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                ch->retry_after.time_since_epoch())
                .count(),
            std::memory_order_release);
      }
      ch->capture_work_mode = work_mode;
      ch->capture_quality_revision = quality_rev;
      ch->capture_color_profile_revision = color_rev;
      ch->capture_profile = *profile;
      ch->capture_refresh_hz = target_hz;
    }
    ch->session->set_mirror_available(has_physical);
    startup_stage_timings.monitor_setup_ns +=
        steady_now_ns() - mirror_mon_begin_ns;
    if (!has_physical || phys_w < 2 || phys_h < 2) {
      append_log("[link " + std::to_string(ch->link_id) +
                 "] 无可用物理显示器，镜像采集暂挂");
      return;
    }
    const auto [max_w, max_h] = ch->session->peer_max_resolution();
    const auto [mirror_w, mirror_h] = compute_mirror_output_size(
        phys_w, phys_h, static_cast<int>(max_w), static_cast<int>(max_h));
    if (!sync_in.is_reconfiguring &&
        (profile->resolution.width != mirror_w ||
         profile->resolution.height != mirror_h)) {
      bool allow_reconfigure = false;
      {
        std::lock_guard lock(mutex_);
        allow_reconfigure = ch->resolution_reconfigure_guard.can_attempt(
            work_mode, mirror_w, mirror_h);
      }
      if (allow_reconfigure) {
        if (ch->session->request_resolution_reconfigure(
                mirror_w, mirror_h, profile->resolution.refresh_hz)) {
          {
            std::lock_guard lock(mutex_);
            ch->resolution_reconfigure_guard.record_attempt(
                work_mode, mirror_w, mirror_h);
            ch->retry_after = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(500);
            ch->retry_after_ns.store(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    ch->retry_after.time_since_epoch())
                    .count(),
                std::memory_order_release);
          }
          {
            std::lock_guard wlock(ch->wake_mutex);
            ch->wakeup = true;
          }
          wake_channel(ch);
          append_log("[link " + std::to_string(ch->link_id) +
                     "] 镜像模式协商等比输出分辨率 " +
                     std::to_string(mirror_w) + "x" + std::to_string(mirror_h));
          return;
        }
      } else {
        append_log("[link " + std::to_string(ch->link_id) +
                   "] 镜像模式分辨率重协商未生效（目标 " +
                   std::to_string(mirror_w) + "x" + std::to_string(mirror_h) +
                   "），已按当前已协商分辨率 " +
                   std::to_string(profile->resolution.width) + "x" +
                   std::to_string(profile->resolution.height) + " 启动采集");
      }
    }
  } else {
    std::uint16_t ext_native_w = 0;
    std::uint16_t ext_native_h = 0;
    std::uint16_t ext_native_hz = 0;
    {
      std::lock_guard lock(mutex_);
      ext_native_w = ch->extended_native_width;
      ext_native_h = ch->extended_native_height;
      ext_native_hz = ch->extended_native_refresh_hz;
    }
    const auto [peer_max_w, peer_max_h] = ch->session->peer_max_resolution();
    if (const auto ext_target = resolve_extended_native_reconfigure_target(
            ext_native_w, ext_native_h, ext_native_hz, peer_max_w, peer_max_h,
            profile->resolution.width, profile->resolution.height,
            profile->resolution.refresh_hz, sync_in.is_reconfiguring);
        ext_target.has_value()) {
      bool allow_reconfigure = false;
      {
        std::lock_guard lock(mutex_);
        allow_reconfigure = ch->resolution_reconfigure_guard.can_attempt(
            work_mode, ext_target->width, ext_target->height);
      }
      if (allow_reconfigure) {
        if (ch->session->request_resolution_reconfigure(
                ext_target->width, ext_target->height,
                ext_target->refresh_hz)) {
          {
            std::lock_guard lock(mutex_);
            ch->resolution_reconfigure_guard.record_attempt(
                work_mode, ext_target->width, ext_target->height);
            ch->retry_after = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(500);
            ch->retry_after_ns.store(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    ch->retry_after.time_since_epoch())
                    .count(),
                std::memory_order_release);
          }
          {
            std::lock_guard wlock(ch->wake_mutex);
            ch->wakeup = true;
          }
          wake_channel(ch);
          append_log("[link " + std::to_string(ch->link_id) +
                     "] 扩展模式恢复原生分辨率 " +
                     std::to_string(ext_target->width) + "x" +
                     std::to_string(ext_target->height));
          return;
        }
      } else {
        {
          std::lock_guard lock(mutex_);
          ch->extended_native_width = profile->resolution.width;
          ch->extended_native_height = profile->resolution.height;
          ch->extended_native_refresh_hz = profile->resolution.refresh_hz;
        }
        append_log("[link " + std::to_string(ch->link_id) +
                   "] 扩展模式分辨率重协商未生效（目标 " +
                   std::to_string(ext_target->width) + "x" +
                   std::to_string(ext_target->height) +
                   "），已按当前已协商分辨率 " +
                   std::to_string(profile->resolution.width) + "x" +
                   std::to_string(profile->resolution.height) + " 启动采集");
      }
    } else if (!sync_in.is_reconfiguring && profile->resolution.width > 0 &&
               profile->resolution.height > 0) {
      std::lock_guard lock(mutex_);
      ch->extended_native_width = profile->resolution.width;
      ch->extended_native_height = profile->resolution.height;
      ch->extended_native_refresh_hz = profile->resolution.refresh_hz;
    }
    bool auto_vdd_now = false;
    AutoVirtualDisplayChannelState ch_state;
    AutoVirtualDisplayPrepareParams params;
    {
      std::lock_guard lock(mutex_);
      auto_vdd_now = auto_virtual_display_;
      ch_state.link_id = ch->link_id;
      if (!ch->device_id.empty()) {
        ch_state.stable_device_scope = ch->device_id;
      } else if (!ch->identity.serial.empty()) {
        ch_state.stable_device_scope = ch->identity.serial;
      } else if (!ch->arbiter_key.empty()) {
        ch_state.stable_device_scope = ch->arbiter_key;
      } else {
        ch_state.stable_device_scope = ch->key;
      }
      ch_state.dpi_scale_applied = ch->dpi_scale_applied;
      params.width = cap_opts.width;
      params.height = cap_opts.height;
      params.target_hz_int = target_hz_int;
      params.prev_hz = prev_hz;
      params.target_hz = target_hz;
      params.desired_scale = ch->scale_preset;
      params.desired_scale_percent = ch->scale_percent > 0
                                         ? ch->scale_percent
                                         : default_virtual_scale_percent_;
      params.max_rebind_attempts = 4;
      params.rebind_retry_delay_ms = 50;
      params.entering_extended_mode = ch->capture_work_mode != work_mode;
      // Mark the previous source unusable while the new binding is prepared.
      ch->monitor_handle = 0;
      ch->monitor_device_name.clear();
      ch->monitor_display_id = 0;
    }

    AutoVirtualDisplayPrepareCallbacks cb;
    cb.enumerate_monitors = [this]() {
      std::lock_guard lock(mutex_);
      refresh_monitors_locked();
      return monitors_;
    };
    cb.log = [this, lid = ch->link_id](const std::string& msg) {
      append_log("[link " + std::to_string(lid) + "] " + msg);
    };
    cb.on_vdd_mutated = [this]() { invalidate_vdd_status(); };
    cb.rearrange_monitors = [this, &ch, work_mode](const DisplayPathAddress&,
                                                  const MonitorInfo& verified) {
      const PreparingDisplayLayout layout{ch->link_id, work_mode, verified};
      rearrange_monitors(&layout);
    };

    if (auto_vdd_now) {
      const std::uint64_t mon_setup_begin_ns = steady_now_ns();
      const AutoVirtualDisplayPrepareResult prep =
          prepare_auto_virtual_display_for_capture(vdd_, ch_state, params, cb);
      startup_stage_timings.vdd_topology_ns += prep.vdd_topology_ns;
      startup_stage_timings.vdd_create_ns += prep.vdd_create_ns;
      startup_stage_timings.monitor_setup_ns +=
          steady_now_ns() - mon_setup_begin_ns;

      VirtualDisplayFailureInfo prep_failure;
      if (!prep.ready) {
        const bool driver_installed =
            prep.failure_category != VirtualDisplayFailureCategory::None
                ? false
                : vdd_status_cached(false).driver_installed;
        prep_failure.category =
            prep.failure_category != VirtualDisplayFailureCategory::None
                ? prep.failure_category
                : classify_virtual_display_failure(
                      driver_installed, prep.failure_stage, prep.error_detail);
        prep_failure.code = !prep.failure_code.empty() ? prep.failure_code
                                                       : prep.failure_stage;
        prep_failure.detail = prep.error_detail;
        prep_failure.user_message =
            !prep.user_error_message.empty()
                ? prep.user_error_message
                : format_virtual_display_user_error(prep_failure.category,
                                                    prep.error_detail);
      }

      bool has_physical = false;
      std::string snapback_dev;
      std::uintptr_t snapback_mon = 0;
      SnapbackRect snapback_rect{};
      {
        std::lock_guard lock(mutex_);
        has_physical = has_physical_monitor_locked();
        ch->owns_virtual_display = ch_state.owns_virtual_display;
        ch->dpi_scale_applied = ch_state.dpi_scale_applied;
        if (prep.ready) {
          ch->last_vdd_failure = {};
          ch->capture_work_mode = work_mode;
          ch->capture_quality_revision = quality_rev;
          ch->capture_color_profile_revision = color_rev;
          ch->capture_profile = *profile;
          ch->capture_refresh_hz = target_hz;
          const auto& m = prep.resolved_monitor;
          ch->monitor_handle = m.handle;
          ch->monitor_device_name = m.name;
          ch->monitor_display_id = m.display_id;
          ch->monitor_adapter_low = m.adapter_low;
          ch->monitor_adapter_high = m.adapter_high;
          ch->monitor_target_id = m.target_id;
          monitor_label = m.name;
          active_monitor_is_virtual = true;
          cap_opts.monitor_handle = m.handle;
          cap_opts.monitor_device_name = m.name;
          cap_opts.monitor_adapter_low = m.adapter_low;
          cap_opts.monitor_adapter_high = m.adapter_high;
          cap_opts.monitor_target_id = m.target_id;
          cap_opts.strict_virtual_target = prep.verified_target;
          if (ch->owns_virtual_display && !ch->snapback_restored_for_display &&
              !ch->device_id.empty() && ch->monitor_handle != 0) {
            snapback_dev = ch->device_id;
            snapback_mon = ch->monitor_handle;
            snapback_rect = SnapbackRect{m.left, m.top, m.width, m.height};
            ch->snapback_restored_for_display = true;
          }
        } else {
          ch->monitor_handle = 0;
          ch->monitor_device_name.clear();
          ch->monitor_display_id = 0;
          if (prep.verified_target.has_value()) {
            ch->monitor_adapter_low = prep.verified_target->adapter_low;
            ch->monitor_adapter_high = prep.verified_target->adapter_high;
            ch->monitor_target_id = prep.verified_target->target_id;
          } else {
            ch->monitor_adapter_low = 0;
            ch->monitor_adapter_high = 0;
            ch->monitor_target_id = 0;
          }
          ch->last_vdd_failure = prep_failure;
          ch->capture_error =
              !prep_failure.user_message.empty()
                  ? prep_failure.user_message
                  : ("无法创建独立虚拟扩展屏：" + prep.error_detail);
          ch->retry_after =
              std::chrono::steady_clock::now() + std::chrono::seconds(5);
          ch->retry_after_ns.store(
              std::chrono::duration_cast<std::chrono::nanoseconds>(
                  ch->retry_after.time_since_epoch())
                  .count(),
              std::memory_order_release);
        }
      }
      ch->session->set_mirror_available(has_physical);
      if (!prep.ready) {
        append_log(
            "[link " + std::to_string(ch->link_id) +
            "] 自动虚拟扩展屏准备未通过 (stage=" + prep.failure_stage +
            " category=" +
            virtual_display_failure_category_name(prep_failure.category) +
            " code=" +
            (prep_failure.code.empty() ? std::string("unknown")
                                       : prep_failure.code) +
            ")，已中止采集与触控绑定: " + prep.error_detail);
        return;
      }
      if (!snapback_dev.empty() && snapback_mon != 0) {
        window_snapback_.schedule_restore(snapback_dev, ch->link_id,
                                          snapback_mon, snapback_rect, 700);
      }
    } else {
      const auto mon_setup_begin_ns = steady_now_ns();
      vdd_.release_borrowed_target(ch->link_id);
      bool has_physical = false;
      std::optional<MonitorInfo> selected;
      bool should_release_managed = false;
      {
        std::lock_guard lock(mutex_);
        refresh_monitors_locked();
        has_physical = has_physical_monitor_locked();
        if (const auto* monitor = pick_monitor_locked(ch)) {
          selected = *monitor;
        }
        if (vdd_.has_managed_display(ch->link_id)) {
          const auto managed_target = vdd_.target_for_link(ch->link_id);
          const bool selected_is_own_managed =
              selected.has_value() && selected->is_virtual &&
              managed_target.has_value() &&
              selected->adapter_low == managed_target->adapter_low &&
              selected->adapter_high == managed_target->adapter_high &&
              selected->target_id == managed_target->target_id;
          should_release_managed = !selected_is_own_managed;
        }
      }
      if (should_release_managed) {
        release_virtual_display_for_channel(
            ch, "切换至手动选择显示器，已移除自动虚拟扩展屏");
        std::lock_guard lock(mutex_);
        refresh_monitors_locked();
        has_physical = has_physical_monitor_locked();
        selected.reset();
        if (const auto* monitor = pick_monitor_locked(ch)) {
          selected = *monitor;
        }
      }
      ch->session->set_mirror_available(has_physical);
      if (selected.has_value()) {
        selected = prepare_manual_capture_monitor(
            vdd_, *selected, ch_state.dpi_scale_applied, params, cb);
      }
      if (selected.has_value()) {
        const PreparingDisplayLayout layout{ch->link_id, work_mode, *selected};
        rearrange_monitors(&layout);
      }
      startup_stage_timings.monitor_setup_ns += steady_now_ns() - mon_setup_begin_ns;
      {
        std::lock_guard lock(mutex_);
        refresh_monitors_locked();
        const auto* monitor = selected.has_value() && !auto_virtual_display_
                                  ? pick_monitor_locked(ch)
                                  : nullptr;
        if (monitor == nullptr) {
          ch->capture_error = "手动选择的显示器当前不可用";
          ch->retry_after = std::chrono::steady_clock::now() +
                            std::chrono::seconds(5);
          ch->retry_after_ns.store(
              std::chrono::duration_cast<std::chrono::nanoseconds>(
                  ch->retry_after.time_since_epoch()).count(),
              std::memory_order_release);
          return;
        }
        ch->monitor_handle = monitor->handle;
        ch->monitor_device_name = monitor->name;
        ch->monitor_display_id = monitor->display_id;
        ch->monitor_adapter_low = monitor->adapter_low;
        ch->monitor_adapter_high = monitor->adapter_high;
        ch->monitor_target_id = monitor->target_id;
        ch->capture_work_mode = work_mode;
        ch->capture_quality_revision = quality_rev;
        ch->capture_color_profile_revision = color_rev;
        ch->capture_profile = *profile;
        ch->capture_refresh_hz = target_hz;
        ch->dpi_scale_applied = ch_state.dpi_scale_applied;
        active_monitor_is_virtual = monitor->is_virtual;
        monitor_label = monitor->name;
        pending_input_monitor = *monitor;
        cap_opts.monitor_handle = monitor->handle;
        cap_opts.monitor_device_name = monitor->name;
        cap_opts.monitor_adapter_low = monitor->adapter_low;
        cap_opts.monitor_adapter_high = monitor->adapter_high;
        cap_opts.monitor_target_id = monitor->target_id;
      }
    }
  }

  auto capture = display_operations_.make_capture();
  std::string error;
  std::weak_ptr<LinkChannel> weak_ch = ch;
  capture->set_congestion_probe([weak_ch]() -> bool {
    if (auto locked = weak_ch.lock()) {
      return locked->session != nullptr && locked->session->video_congested();
    }
    return false;
  });
  capture->set_cursor_fallback_probe([this, weak_ch]() -> bool {
    if (touch_mode_atomic_.load(std::memory_order_acquire) ==
        TouchInputMode::NativeTouch) {
      return false;
    }
#ifdef _WIN32
    if (GetSystemMetrics(SM_MOUSEPRESENT) == 0) {
      return true;
    }
#endif
    auto locked = weak_ch.lock();
    if (!locked) {
      return false;
    }
    const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    const auto last_ns = locked->last_mouse_ns.load(std::memory_order_acquire);
    return last_ns > 0 && (now_ns - last_ns) < 10'000'000'000LL;
  });
  cap_opts.is_virtual_display = active_monitor_is_virtual;
  cap_opts.vdd_backend = vdd_status_cached(false).backend;
  const auto expected_pf = cap_opts.pixel_format;
  const auto expected_work_mode = work_mode;
  const auto expected_w = static_cast<std::uint16_t>(cap_opts.width);
  const auto expected_h = static_cast<std::uint16_t>(cap_opts.height);
  const std::uint64_t start_gen =
      ch->capture_start_gen.fetch_add(1U, std::memory_order_acq_rel) + 1U;
  ch->pending_first_frame_gen.store(start_gen, std::memory_order_release);
  const std::uint64_t last_frame_before_ns =
      ch->last_encoded_frame_ns.load(std::memory_order_acquire);
  const auto start_begin_ns = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
  {
    std::lock_guard lock(mutex_);
    ch->capture_diag.record_start_begin(start_begin_ns, start_reason, color_rev,
                                        last_frame_before_ns != 0U,
                                        last_frame_before_ns);
  }
  const bool ok = capture->start(
      cap_opts,
      [this, weak_ch, expected_pf, expected_work_mode, expected_w, expected_h,
       start_gen](EncodedAccessUnit unit) {
        if (auto locked = weak_ch.lock()) {
          if (!should_accept_capture_frame(
                  locked->session->work_mode(), expected_work_mode,
                  locked->session->is_reconfiguring(),
                  locked->session->is_awaiting_first_idr(),
                  locked->session->negotiated_profile(), expected_pf,
                  expected_w, expected_h)) {
            return;
          }
          const auto frame_now_ns = static_cast<std::uint64_t>(
              std::chrono::duration_cast<std::chrono::nanoseconds>(
                  std::chrono::steady_clock::now().time_since_epoch())
                  .count());
          locked->last_encoded_frame_ns.store(frame_now_ns,
                                              std::memory_order_release);
          std::uint64_t expected_gen = start_gen;
          if (locked->pending_first_frame_gen.compare_exchange_strong(
                  expected_gen, 0U, std::memory_order_acq_rel)) {
            std::string first_frame_log;
            {
              std::lock_guard lock(mutex_);
              const bool timings_ready_for_gen =
                  (locked->capture_startup_timings_gen == start_gen);
              if (timings_ready_for_gen && locked->capture != nullptr) {
                const auto enc_timings = locked->capture->startup_timings();
                if (enc_timings.has_first_capture_frame) {
                  locked->capture_diag.record_first_capture_frame_delay(
                      enc_timings.first_capture_frame_ns);
                }
              }
              locked->capture_diag.record_first_frame_after_start(frame_now_ns);
              if (timings_ready_for_gen &&
                  locked->capture_diag.has_last_startup_timings) {
                first_frame_log =
                    "[link " + std::to_string(locked->link_id) +
                    "] 首帧编码产出 (startGen=" + std::to_string(start_gen) +
                    ", startup={" +
                    format_capture_startup_timings(
                        locked->capture_diag.last_startup_timings) +
                    "})";
              } else {
                // Defer emitting until record_startup_timings commits this
                // start_gen so we never drop the log or print stale timings.
                locked->early_first_frame_log_gen = start_gen;
              }
            }
            if (!first_frame_log.empty()) {
              append_log(first_frame_log);
            }
          }
          locked->session->submit_video(std::move(unit.annex_b),
                                        unit.timestamp_us, unit.keyframe);
          {
            std::lock_guard wlock(locked->wake_mutex);
            locked->wakeup = true;
          }
          signal_channel(locked);
        }
      },
      [this, weak_ch](std::string msg) {
        if (auto locked = weak_ch.lock()) {
          if (msg == "display_hdr_mode_changed") {
            locked->capture_force_restart.store(true,
                                                std::memory_order_release);
            locked->capture_dirty.store(true, std::memory_order_release);
            { std::lock_guard wlock(locked->wake_mutex); locked->wakeup = true; }
            signal_channel(locked);
            append_log("[link " + std::to_string(locked->link_id) +
                       "] 检测到显示器 HDR 状态切换，正在重新配置采集管线");
            return;
          }
          bool trigger_nv12_reconfig = false;
          {
            std::lock_guard lock(mutex_);
            locked->capture_error = msg;
            const bool is_main10_fail =
                (locked->active_capture_pixel_format ==
                     deskmate::protocol::PixelFormat::P010 &&
                 (msg.rfind("main10_hw_", 0) == 0 ||
                  (locked->capture != nullptr &&
                   locked->capture->runtime_main10_fallback())));
            if (is_main10_fail) {
              if (locked->requested_dynamic_range_mode !=
                      deskmate::protocol::DynamicRangeMode::Sdr8Bit &&
                  !locked->unknown_dynamic_range_fallback) {
                locked->runtime_main10_fallback_latched = true;
              }
              trigger_nv12_reconfig = true;
            } else {
              if (msg == kStrictVirtualOutputUnavailable ||
                  msg == kEncoderStalled) {
                locked->capture_active.store(false, std::memory_order_release);
                locked->capture_effective_config.valid = false;
                locked->display_binding_ready = false;
                if (msg == kEncoderStalled) {
                  locked->terminal_override_reason =
                      std::string(kEncoderStalled);
                }
                std::lock_guard ilock(locked->injector_mutex);
                locked->input_target_mode.reset();
                if (locked->injector != nullptr) {
                  locked->injector->reset();
                }
              }
              locked->retry_after =
                  std::chrono::steady_clock::now() + std::chrono::seconds(3);
              locked->retry_after_ns.store(
                  std::chrono::duration_cast<std::chrono::nanoseconds>(
                      locked->retry_after.time_since_epoch())
                      .count(),
                  std::memory_order_release);
            }
          }
          if (msg == kEncoderStalled && locked->session != nullptr) {
            locked->session->request_disconnect();
            { std::lock_guard wlock(locked->wake_mutex); locked->wakeup = true; }
            signal_channel(locked);
          } else if (trigger_nv12_reconfig && locked->session != nullptr) {
            (void)locked->session->request_pixel_format_reconfigure(
                deskmate::protocol::PixelFormat::Nv12);
            { std::lock_guard wlock(locked->wake_mutex); locked->wakeup = true; }
            signal_channel(locked);
          }
          append_log("[link " + std::to_string(locked->link_id) +
                     "] 采集异常: " + msg);
        }
      },
      error);

  const auto start_done_ns = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
  CaptureStartupTimings merged_timings = capture->startup_timings();
  merged_timings.valid = true;
  merged_timings.stop_prev_ns = startup_stage_timings.stop_prev_ns;
  merged_timings.vdd_topology_ns = startup_stage_timings.vdd_topology_ns;
  merged_timings.vdd_create_ns = startup_stage_timings.vdd_create_ns;
  merged_timings.monitor_setup_ns = startup_stage_timings.monitor_setup_ns;
  if (merged_timings.capture_start_total_ns == 0U &&
      start_done_ns >= start_begin_ns) {
    merged_timings.capture_start_total_ns = start_done_ns - start_begin_ns;
  }
  const std::string startup_timings_text =
      format_capture_startup_timings(merged_timings);
  if (!ok) {
    std::uint64_t expected_gen = start_gen;
    (void)ch->pending_first_frame_gen.compare_exchange_strong(
        expected_gen, 0U, std::memory_order_acq_rel);
    const bool main10_start_fallback = capture->runtime_main10_fallback();
    bool hevc_start_fallback = false;
    {
      std::lock_guard lock(mutex_);
      ch->display_binding_ready = false;
      ch->capture_effective_config.valid = false;
      ch->capture_diag.record_start_finish(start_done_ns, false, start_reason,
                                           color_rev);
      ch->capture_diag.record_startup_timings(merged_timings);
      ch->capture_error = error;
      {
        std::lock_guard ilock(ch->injector_mutex);
        ch->input_target_mode.reset();
        if (ch->injector != nullptr) {
          ch->injector->reset();
        }
      }
      hevc_start_fallback =
          !main10_start_fallback && negotiated_hevc &&
          capture->runtime_hevc_fallback() && !options_.codec_explicit &&
          !ch->runtime_hevc_fallback_attempted;
      if (main10_start_fallback) {
        if (ch->requested_dynamic_range_mode !=
                deskmate::protocol::DynamicRangeMode::Sdr8Bit &&
            !ch->unknown_dynamic_range_fallback) {
          ch->runtime_main10_fallback_latched = true;
        }
      } else if (hevc_start_fallback) {
        ch->runtime_hevc_fallback_attempted = true;
      } else {
        ch->last_vdd_failure = {
            VirtualDisplayFailureCategory::CaptureFailure,
            "capture_start_failed",
            error,
            format_virtual_display_user_error(
                VirtualDisplayFailureCategory::CaptureFailure, error),
        };
        ch->retry_after =
            std::chrono::steady_clock::now() + std::chrono::seconds(5);
        ch->retry_after_ns.store(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                ch->retry_after.time_since_epoch())
                .count(),
            std::memory_order_release);
      }
    }
    append_log("[link " + std::to_string(ch->link_id) +
               "] 采集启动失败: " + error + " (startup={" +
               startup_timings_text + "})");
    if (main10_start_fallback) {
      if (ch->session->request_pixel_format_reconfigure(
              deskmate::protocol::PixelFormat::Nv12)) {
        { std::lock_guard wlock(ch->wake_mutex); ch->wakeup = true; }
        signal_channel(ch);
      } else {
        std::lock_guard lock(mutex_);
        ch->retry_after =
            std::chrono::steady_clock::now() + std::chrono::seconds(1);
        ch->retry_after_ns.store(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                ch->retry_after.time_since_epoch())
                .count(),
            std::memory_order_release);
      }
    } else if (hevc_start_fallback) {
      if (ch->session->request_encoder_reconfigure(
              deskmate::protocol::VideoEncoder::H264)) {
        append_log("[link " + std::to_string(ch->link_id) +
                   "] HEVC 编码器启动失败，已自动降级为 H.264 并重新协商");
        { std::lock_guard wlock(ch->wake_mutex); ch->wakeup = true; }
        signal_channel(ch);
        request_capture_sync(ch, true);
      } else {
        std::lock_guard lock(mutex_);
        ch->runtime_hevc_fallback_attempted = false;
        ch->retry_after =
            std::chrono::steady_clock::now() + std::chrono::seconds(5);
        ch->retry_after_ns.store(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                ch->retry_after.time_since_epoch())
                .count(),
            std::memory_order_release);
      }
    }
    return;
  }

  capture->set_idle_fps_policy(
      idle_fps_policy_enabled_.load(std::memory_order_acquire),
      idle_fps_.load(std::memory_order_acquire));
  if (ch->stop_requested.load(std::memory_order_acquire) ||
      ch->finished.load(std::memory_order_acquire) ||
      discovery_stop_.load(std::memory_order_acquire)) {
    capture->stop();
    return;
  }
  bool mode_or_source_invalid = false;
  bool work_mode_changed_during_start = false;
  {
    std::lock_guard lock(mutex_);
    if (ch->session->work_mode() != work_mode) {
      work_mode_changed_during_start = true;
      mode_or_source_invalid = true;
    } else if (cap_opts.strict_virtual_target.has_value()) {
      refresh_monitors_locked();
      const auto* monitor =
          auto_virtual_display_
              ? resolve_strict_virtual_capture_source(
                    monitors_, *cap_opts.strict_virtual_target)
              : nullptr;
      if (monitor == nullptr) {
        mode_or_source_invalid = true;
        ch->monitor_handle = 0;
        ch->monitor_device_name.clear();
        ch->monitor_display_id = 0;
        ch->capture_effective_config.valid = false;
        ch->capture_error =
            "采集启动后严格虚拟屏目标已失效或不再独立扩展，已停止采集";
        ch->retry_after =
            std::chrono::steady_clock::now() + std::chrono::seconds(3);
        ch->retry_after_ns.store(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                ch->retry_after.time_since_epoch())
                .count(),
            std::memory_order_release);
      } else {
        ch->monitor_handle = monitor->handle;
        ch->monitor_device_name = monitor->name;
        ch->monitor_display_id = monitor->display_id;
        bind_display_input_locked(*ch, *monitor, work_mode);
      }
    } else if (pending_input_monitor.has_value()) {
      bind_display_input_locked(*ch, *pending_input_monitor, work_mode);
    }
    if (mode_or_source_invalid) {
      ch->display_binding_ready = false;
      std::lock_guard ilock(ch->injector_mutex);
      ch->input_target_mode.reset();
      if (ch->injector != nullptr) {
        ch->injector->reset();
      }
    }
  }
  if (mode_or_source_invalid) {
    capture->stop();
    if (work_mode_changed_during_start) {
      request_capture_sync(ch, true);
    } else {
      append_log("[link " + std::to_string(ch->link_id) +
                 "] 采集启动后二次核验未通过，已停止采集并撤销触控绑定");
    }
    return;
  }
  // Snapshot encoder summary and negotiated resolution outside mutex_ so
  // ch->capture is never dereferenced without mutex_ protection.
  const std::string encoder_summary = capture->status_summary();
  const bool gdi_fallback_now = capture->gdi_fallback_active();
  const bool not_avail_now =
      gdi_fallback_now && capture->dupl_not_currently_available();
  const auto startup_diag_logs = capture->drain_diagnostic_logs();
  const EffectiveColorSpace active_color = capture->effective_color_space();
  const auto active_pix_fmt = capture->active_pixel_format();
  const auto active_dr = capture->effective_dynamic_range();
  const bool active_fb8 = capture->fallback_8bit();
  const bool active_parsec_limited = capture->parsec_vdd_hdr_limited();
  const std::string active_color_label = capture->color_diagnostic_label();
  const std::string res_text = ch->session->negotiated_summary();
  const auto ack_mode = color_profile_mode_for_effective(active_color);
  EffectiveCaptureConfig effective_cfg{};
  effective_cfg.valid = true;
  effective_cfg.is_lan = ch->is_lan;
  effective_cfg.work_mode = work_mode;
  effective_cfg.profile = *profile;
  effective_cfg.refresh_hz = target_hz;
  effective_cfg.quality_preset = cap_opts.quality_preset;
  effective_cfg.max_bitrate_mbps = cap_opts.max_bitrate_mbps;
  effective_cfg.usb_high_speed_cap = cap_opts.usb_high_speed_cap;
  effective_cfg.monitor_handle = cap_opts.monitor_handle;
  effective_cfg.monitor_device_name = cap_opts.monitor_device_name;
  effective_cfg.monitor_adapter_low = cap_opts.monitor_adapter_low;
  effective_cfg.monitor_adapter_high = cap_opts.monitor_adapter_high;
  effective_cfg.monitor_target_id = cap_opts.monitor_target_id;
  effective_cfg.is_virtual_display = cap_opts.is_virtual_display;
  effective_cfg.vdd_backend = cap_opts.vdd_backend;
  effective_cfg.requested_color_mode = cap_opts.color_profile_mode;
  effective_cfg.effective_color_mode = ack_mode;
  effective_cfg.requested_dynamic_range_raw =
      cap_opts.requested_dynamic_range_raw;
  effective_cfg.requested_dynamic_range = cap_opts.dynamic_range_mode;
  effective_cfg.effective_dynamic_range = active_dr;
  effective_cfg.pixel_format = active_pix_fmt;
  effective_cfg.fallback_8bit = active_fb8;
  effective_cfg.unknown_dynamic_range = color_req.unknown_dynamic_range;
  effective_cfg.peer_supports_hdr10 = cap_opts.peer_supports_hdr10;
  effective_cfg.hardware_main10_available = cap_opts.hardware_main10_available;
  std::uint64_t start_dur_ns = 0;
  std::string deferred_first_frame_log;
  {
    std::lock_guard lock(mutex_);
    ch->capture = std::move(capture);
    ch->last_applied_abr_bitrate_kbps = 0;
    ch->active_capture_pixel_format = active_pix_fmt;
    ch->capture_effective_dynamic_range = active_dr;
    ch->capture_fallback_8bit = active_fb8;
    ch->capture_parsec_vdd_hdr_limited = active_parsec_limited;
    ch->effective_color_space_label = active_color_label;
    ch->capture_effective_config = std::move(effective_cfg);
    ch->capture_diag.record_start_finish(start_done_ns, true, start_reason,
                                         color_rev);
    ch->capture_diag.record_startup_timings(merged_timings);
    ch->capture_startup_timings_gen = start_gen;
    if (ch->early_first_frame_log_gen == start_gen) {
      ch->early_first_frame_log_gen = 0U;
      if (ch->capture_diag.has_last_startup_timings) {
        deferred_first_frame_log =
            "[link " + std::to_string(ch->link_id) +
            "] 首帧编码产出 (startGen=" + std::to_string(start_gen) +
            ", startup={" +
            format_capture_startup_timings(
                ch->capture_diag.last_startup_timings) +
            "})";
      }
    }
    start_dur_ns = ch->capture_diag.last_start_duration_ns;
    ch->capture_active.store(true, std::memory_order_release);
    ch->dupl_not_available_hint_active.store(not_avail_now,
                                             std::memory_order_release);
    ch->session_stall_started_ns = 0;
    ch->session_stall_last_captured = 0;
    if (cap_opts.strict_virtual_target.has_value()) {
      const auto arm_ms = static_cast<std::int64_t>(start_done_ns / 1'000'000ULL);
      ch->strict_watchdog.arm(arm_ms);
    } else {
      ch->strict_watchdog.reset();
    }
    ch->strict_watchdog_recover_pending.store(false, std::memory_order_release);
    if (negotiated_hevc) {
      ch->runtime_hevc_fallback_attempted = false;
    }
    ch->capture_error =
        not_avail_now ? std::string(kDxgiNotAvailableHint) : std::string{};
    ch->last_vdd_failure = {};
    ch->retry_after = {};
    ch->retry_after_ns.store(0, std::memory_order_release);
    store_.record_seen_device(ch->device_id, ch->device_name,
                              ch->identity.manufacturer, ch->identity.serial,
                              res_text, true);
  }
  if (!deferred_first_frame_log.empty()) {
    append_log(deferred_first_frame_log);
  }
  for (const auto& dlog : startup_diag_logs) {
    append_log("[link " + std::to_string(ch->link_id) + "] " + dlog);
  }
  const bool ack_sent =
      ch->session->send_color_profile_ack(ack_mode, active_dr, active_fb8);
  {
    std::lock_guard lock(mutex_);
    ch->pending_color_profile_ack = !ack_sent;
    if (!ack_sent) {
      ch->pending_color_profile_mode = ack_mode;
      ch->pending_color_profile_dynamic_range = active_dr;
      ch->pending_color_profile_fallback_8bit = active_fb8;
    }
  }
  { std::lock_guard wlock(ch->wake_mutex); ch->wakeup = true; }
  signal_channel(ch);
  if (ch->session->color_profile_revision() != color_rev ||
      ch->session->stream_quality_revision() != quality_rev ||
      ch->capture_force_restart.load(std::memory_order_acquire)) {
    request_capture_sync(ch, true);
  }
  // try_configure_mft_types silently steps the encoder down (120 -> 90 -> 60
  // -> 30) when the hardware MFT rejects a mode. Surface the effective rate so
  // a "90/120 Hz feels slow" report is not misdiagnosed as a transport bug.
  const std::string expected_hz = "@" + std::to_string(target_hz_int) + "Hz";
  const std::string floor_hz =
      "@" + std::to_string(std::max(1, static_cast<int>(cap_opts.refresh_hz))) +
      "Hz";
  if (!encoder_summary.empty() &&
      encoder_summary.find(expected_hz) == std::string::npos &&
      encoder_summary.find(floor_hz) == std::string::npos) {
    append_log("[link " + std::to_string(ch->link_id) +
               "] 警告：硬件编码器未接受 " + std::to_string(target_hz_int) +
               "Hz，实际为 " + encoder_summary);
  }
  update_power_assertion();
  // Tell the transport the negotiated rate so it can size its back-off. The
  // async URB timeout itself stays fixed: scaling it by frame rate made every
  // queued URB race the timer, and one expiry aborts the whole WinUSB pipe.
  ch->session->set_stream_fps(target_hz_int);
  char start_dur_buf[32]{};
  std::snprintf(start_dur_buf, sizeof(start_dur_buf), "%.1f",
                static_cast<double>(start_dur_ns) / 1'000'000.0);
  append_log("[link " + std::to_string(ch->link_id) + "] 开始采集与编码 " +
             std::to_string(cap_opts.width) + "x" +
             std::to_string(cap_opts.height) + "@" +
             std::to_string(target_hz_int) + "Hz " +
             (gdi_fallback_now ? std::string("[GDI 回退] ") : std::string{}) +
             "(" + monitor_label +
             (encoder_summary.empty() ? std::string{}
                                      : (", " + encoder_summary)) +
             ", reason=" + capture_restart_reason_name(start_reason) +
             ", colorRev=" + std::to_string(prev_color_rev) + "->" +
             std::to_string(color_rev) +
             ", qualityRev=" + std::to_string(prev_quality_rev) + "->" +
             std::to_string(quality_rev) + ", startDurMs=" + start_dur_buf +
             ", startup={" + startup_timings_text + "})");
}

void HostController::stop_capture_for_channel_locked(
    const std::shared_ptr<LinkChannel>& ch) {
  std::unique_ptr<CaptureEncoder> cap;
  {
    std::lock_guard lock(mutex_);
    cap = std::move(ch->capture);
    ch->capture_effective_config.valid = false;
    ch->pending_first_frame_gen.store(0U, std::memory_order_release);
    ch->capture_active.store(false, std::memory_order_release);
    ch->strict_watchdog.reset();
    ch->strict_watchdog_recover_pending.store(false, std::memory_order_release);
    ch->dupl_not_available_hint_active.store(false, std::memory_order_release);
    ch->session_stall_started_ns = 0;
    ch->session_stall_last_captured = 0;
    ch->live_fps = 0;
    ch->live_bitrate_mbps = 0.0;
    ch->last_applied_abr_bitrate_kbps = 0;
  }
  if (cap != nullptr) {
    cap->stop();
  }
  update_power_assertion();
}

void HostController::stop_capture_for_channel(
    const std::shared_ptr<LinkChannel>& ch) {
  if (ch == nullptr) {
    return;
  }
  std::lock_guard cap_lock(ch->capture_mutex);
  stop_capture_for_channel_locked(ch);
}

void HostController::restart_all_captures() {
  std::vector<std::shared_ptr<LinkChannel>> list;
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, ch] : channels_) {
      (void)id;
      list.push_back(ch);
    }
  }
  for (auto& ch : list) {
    {
      std::lock_guard lock(mutex_);
      ch->capture_profile.reset();
      ch->capture_effective_config.valid = false;
      ch->retry_after = {};
      ch->retry_after_ns.store(0, std::memory_order_release);
    }
    ch->capture_force_restart.store(true, std::memory_order_release);
    ch->capture_dirty.store(true, std::memory_order_release);
    request_capture_sync(ch, true);
    {
      std::lock_guard wlock(ch->wake_mutex);
      ch->wakeup = true;
    }
    wake_channel(ch);
  }
}

void HostController::refresh_monitors_locked() {
  monitors_ = display_operations_.enumerate();
}

const MonitorInfo* HostController::pick_monitor_locked(
    const std::shared_ptr<LinkChannel>& target) const {
  if (monitors_.empty()) {
    return nullptr;
  }
  if (auto_virtual_display_) {
    if (target != nullptr) {
      if (const auto address = vdd_.capture_target_for_link(target->link_id)) {
        return find_virtual_monitor_by_target(monitors_, *address);
      }
    }
    return nullptr;
  }

  const auto& selected = manual_monitor_selection_;
  if (selected.is_virtual && selected.target_id != 0) {
    return find_virtual_monitor_by_target(
        monitors_, {selected.adapter_low, selected.adapter_high, selected.target_id});
  }
  if (selected_monitor_ != 0) {
    const auto* monitor = find_monitor_by_identity(
        monitors_, selected.adapter_low, selected.adapter_high,
        selected.target_id, selected.name, selected_monitor_);
    if (selected.is_virtual) {
      return monitor != nullptr && monitor->is_virtual ? monitor : nullptr;
    }
    if (monitor != nullptr) {
      return monitor;
    }
  }
  return &monitors_.front();
}

const MonitorInfo* HostController::resolve_bound_extended_monitor_locked(
    const LinkChannel& channel) const {
  if (auto_virtual_display_) {
    if (const auto target = vdd_.capture_target_for_link(channel.link_id)) {
      return resolve_strict_virtual_capture_source(monitors_, *target);
    }
    return nullptr;
  }
  if (manual_monitor_selection_.is_virtual && channel.monitor_target_id != 0) {
    return find_virtual_monitor_by_target(
        monitors_, {channel.monitor_adapter_low, channel.monitor_adapter_high,
                    channel.monitor_target_id});
  }
  return find_monitor_by_identity(
      monitors_, channel.monitor_adapter_low, channel.monitor_adapter_high,
      channel.monitor_target_id, channel.monitor_device_name,
      channel.monitor_handle);
}

void HostController::bind_display_input_locked(
    LinkChannel& ch, const MonitorInfo& monitor,
    deskmate::protocol::WorkMode work_mode) {
  ch.display_binding_ready = true;
  std::lock_guard ilock(ch.injector_mutex);
  if (ch.injector != nullptr) {
    ch.injector->set_target(
        InjectorTarget{monitor.left, monitor.top, monitor.width, monitor.height});
    ch.injector->notify_display_topology_changed();
    ch.input_target_mode = work_mode;
  }
}

const MonitorInfo* HostController::pick_physical_mirror_monitor_locked(
    const std::shared_ptr<LinkChannel>& target) const {
  if (target == nullptr) {
    return select_physical_mirror_monitor(monitors_, {}, 0, 0, 0, 0);
  }
  return select_physical_mirror_monitor(
      monitors_, target->mirror_source_device_name,
      target->monitor_adapter_low, target->monitor_adapter_high,
      target->monitor_target_id, target->monitor_handle);
}

bool HostController::has_physical_monitor_locked() const {
  for (const auto& m : monitors_) {
    if (!m.is_virtual) {
      return true;
    }
  }
  return false;
}

DisplayPosition HostController::default_position_for_new_channel_locked(
    const std::string& device_id, const std::string& serial) const {
  if (!device_id.empty() || !serial.empty()) {
    if (const auto pref = store_.preferred_position_for(device_id, serial);
        pref.has_value()) {
      return *pref;
    }
    if (const auto pl = store_.preferred_placement_for(device_id, serial);
        pl.has_value()) {
      return static_cast<DisplayPosition>(
          std::clamp(pl->cardinal_fallback, 0, 3));
    }
  }
  std::unordered_set<int> used;
  for (const auto& [id, ch] : channels_) {
    (void)id;
    used.insert(static_cast<int>(ch->position));
  }
  const DisplayPosition candidates[] = {
      default_position_, DisplayPosition::Right, DisplayPosition::Left,
      DisplayPosition::Bottom, DisplayPosition::Top};
  for (DisplayPosition pos : candidates) {
    if (used.count(static_cast<int>(pos)) == 0) {
      return pos;
    }
  }
  return default_position_;
}

void HostController::rearrange_monitors(
    const PreparingDisplayLayout* preparing) {
  std::lock_guard layout_lock(display_layout_mutex_);
  std::vector<MonitorPlacement> full_layout;
  std::unordered_map<std::uint64_t, std::pair<int, int>> expected_origins;
  bool needs_apply = false;
  {
    std::lock_guard lock(mutex_);
    refresh_monitors_locked();

    struct LayoutChannel {
      std::shared_ptr<LinkChannel> channel;
      const MonitorInfo* monitor;
    };
    std::unordered_map<std::uintptr_t, std::shared_ptr<LinkChannel>>
        extended_by_handle;
    std::vector<LayoutChannel> extended_channels;
    for (const auto& [id, ch] : channels_) {
      const bool preparing_this_link =
          preparing != nullptr && preparing->link_id == id;
      const auto mode = preparing_this_link ? preparing->work_mode
                                            : ch->capture_work_mode;
      if (mode == deskmate::protocol::WorkMode::MirrorDisplay ||
          mode == deskmate::protocol::WorkMode::DrawingTablet ||
          mode != ch->session->work_mode()) {
        continue;
      }
      const MonitorInfo* matched = nullptr;
      if (preparing_this_link) {
        const auto& selected = preparing->monitor;
        const DisplayPathAddress target{selected.adapter_low,
                                        selected.adapter_high,
                                        selected.target_id};
        if (selected.is_virtual && target.target_id != 0) {
          matched = find_virtual_monitor_by_target(monitors_, target);
        } else {
          matched = find_monitor_by_identity(
              monitors_, target.adapter_low, target.adapter_high,
              target.target_id, selected.name, selected.handle);
        }
      } else if (ch->display_binding_ready) {
        matched = resolve_bound_extended_monitor_locked(*ch);
      }
      if (matched != nullptr && !matched->primary &&
          extended_by_handle.emplace(matched->handle, ch).second) {
        extended_channels.push_back(LayoutChannel{ch, matched});
      }
    }

    if (!extended_channels.empty()) {
      std::sort(extended_channels.begin(), extended_channels.end(),
                [](const auto& a, const auto& b) {
                  return a.channel->link_id < b.channel->link_id;
                });

      std::vector<TopologyDisplayItem> fixed_displays;
      fixed_displays.reserve(monitors_.size());
      for (const auto& m : monitors_) {
        if (extended_by_handle.count(m.handle) != 0) {
          continue;
        }
        fixed_displays.push_back(make_topology_item_locked(m, false));
      }

      std::vector<VirtualPlacementRequest> requests;
      requests.reserve(extended_channels.size());
      for (const auto& [ch, matched] : extended_channels) {
        VirtualPlacementRequest req;
        req.display_id = matched->display_id;
        req.handle = matched->handle;
        req.device_name = matched->name;
        req.width = static_cast<double>(matched->width);
        req.height = static_cast<double>(matched->height);
        req.cardinal_position = static_cast<int>(ch->position);
        req.saved_placement = ch->saved_placement;
        requests.push_back(std::move(req));
      }

      const auto resolved =
          resolve_virtual_placements(fixed_displays, requests);
      for (const auto& fd : fixed_displays) {
        MonitorPlacement mp;
        mp.handle = fd.handle;
        mp.device_name = fd.device_name;
        mp.left = static_cast<int>(std::lround(fd.x));
        mp.top = static_cast<int>(std::lround(fd.y));
        mp.primary = fd.is_primary;
        full_layout.push_back(std::move(mp));
      }
      for (const auto& rp : resolved) {
        const int rx = static_cast<int>(std::lround(rp.x));
        const int ry = static_cast<int>(std::lround(rp.y));
        MonitorPlacement mp;
        mp.handle = rp.handle;
        mp.device_name = rp.device_name;
        mp.left = rx;
        mp.top = ry;
        mp.primary = false;
        if (auto it = extended_by_handle.find(rp.handle);
            it != extended_by_handle.end()) {
          expected_origins[it->second->link_id] = {rx, ry};
        }
        for (const auto& m : monitors_) {
          if (m.handle == rp.handle) {
            if (auto_virtual_display_ && m.is_virtual) {
              mp.strict_virtual_target =
                  DisplayPathAddress{m.adapter_low, m.adapter_high, m.target_id};
            }
            if (std::abs(m.left - rx) > 1 || std::abs(m.top - ry) > 1) {
              needs_apply = true;
            }
            break;
          }
        }
        full_layout.push_back(std::move(mp));
      }

      const auto now = std::chrono::steady_clock::now();
      suppress_layout_capture_until_ = now + std::chrono::milliseconds(1500);
      if (needs_apply) {
        layout_verify_until_ = now + std::chrono::milliseconds(1500);
        layout_reapply_attempted_ = false;
      }
    }
  }
  bool apply_ok = true;
  if (!full_layout.empty() && needs_apply) {
    MonitorLayoutApplyResult apply_result;
    if (!display_operations_.apply_layout(full_layout, &apply_result)) {
      apply_ok = false;
      append_log("[topology] 自动排布多屏拓扑失败: " +
                 (apply_result.summary.empty() ? std::string("unknown error")
                                               : apply_result.summary));
    } else if (apply_result.staged_count > 0) {
      append_log("[topology] 已自动排布多屏拓扑 (" +
                 std::to_string(full_layout.size()) + " 块屏幕, staged=" +
                 std::to_string(apply_result.staged_count) + ", unchanged=" +
                 std::to_string(apply_result.unchanged_count) + ")");
    }
  }
  {
    std::lock_guard lock(mutex_);
    if (!apply_ok) {
      layout_verify_until_ = {};
    }
    refresh_monitors_locked();
    for (auto& [id, ch] : channels_) {
      if (preparing != nullptr && preparing->link_id == id) {
        if (apply_ok) {
          if (const auto origin = expected_origins.find(id);
              origin != expected_origins.end()) {
            ch->last_applied_origin = origin->second;
          }
        }
        continue;  // Preparation verifies the target again before binding input.
      }
      if (!ch->display_binding_ready ||
          ch->capture_work_mode != ch->session->work_mode()) {
        continue;
      }
      const bool mirror_or_tablet =
          ch->capture_work_mode ==
              deskmate::protocol::WorkMode::MirrorDisplay ||
          ch->capture_work_mode == deskmate::protocol::WorkMode::DrawingTablet;
      const MonitorInfo* matched =
          mirror_or_tablet ? pick_physical_mirror_monitor_locked(ch)
                           : resolve_bound_extended_monitor_locked(*ch);
      if (matched != nullptr) {
        ch->monitor_handle = matched->handle;
        ch->monitor_device_name = matched->name;
        ch->monitor_display_id = matched->display_id;
        ch->monitor_adapter_low = matched->adapter_low;
        ch->monitor_adapter_high = matched->adapter_high;
        ch->monitor_target_id = matched->target_id;
        if (!mirror_or_tablet) {
          if (apply_ok) {
            if (auto it = expected_origins.find(id);
                it != expected_origins.end()) {
              ch->last_applied_origin = it->second;
            } else {
              ch->last_applied_origin = {matched->left, matched->top};
            }
          } else {
            ch->last_applied_origin = {matched->left, matched->top};
          }
        }
        bind_display_input_locked(*ch, *matched, ch->capture_work_mode);
      } else {
        if (!mirror_or_tablet && auto_virtual_display_) {
          ch->monitor_handle = 0;
        }
        if (ch->injector != nullptr) {
          std::lock_guard ilock(ch->injector_mutex);
          ch->input_target_mode.reset();
          ch->injector->reset();
          ch->injector->notify_display_topology_changed();
        }
      }
    }
  }
}

void HostController::stop_audio_capture() {
  std::unique_ptr<AudioCapture> cap;
  {
    std::lock_guard lock(mutex_);
    cap = std::move(audio_capture_);
    audio_active_ = false;
  }
  if (cap != nullptr) {
    cap->stop();
  }
  stop_spectrum_worker();
}

void HostController::start_spectrum_worker() {
  std::lock_guard lifecycle_lock(spectrum_lifecycle_mutex_);
  if (spectrum_thread_.joinable()) {
    return;
  }
  {
    std::lock_guard lock(spectrum_mutex_);
    spectrum_stop_ = false;
    spectrum_has_data_ = false;
    spectrum_pending_pcm_.clear();
  }
  spectrum_thread_ = std::thread([this] {
    std::vector<std::uint8_t> local_pcm;
    local_pcm.reserve(AudioCapture::kFrameBytes);
    while (true) {
      {
        std::unique_lock lock(spectrum_mutex_);
        spectrum_cv_.wait(lock, [this] {
          return spectrum_stop_ || spectrum_has_data_;
        });
        if (spectrum_stop_) {
          break;
        }
        local_pcm.swap(spectrum_pending_pcm_);
        spectrum_has_data_ = false;
      }
      if (!local_pcm.empty() && touch_bar_.wants_audio_spectrum()) {
        touch_bar_.ingest_audio_pcm(local_pcm.data(), local_pcm.size());
      }
    }
  });
}

void HostController::stop_spectrum_worker() {
  std::lock_guard lifecycle_lock(spectrum_lifecycle_mutex_);
  if (!spectrum_thread_.joinable()) {
    return;
  }
  {
    std::lock_guard lock(spectrum_mutex_);
    spectrum_stop_ = true;
    spectrum_has_data_ = false;
    spectrum_pending_pcm_.clear();
  }
  spectrum_cv_.notify_all();
  spectrum_thread_.join();
}

void HostController::enqueue_spectrum_pcm(const std::uint8_t* pcm_data,
                                          std::size_t byte_count) {
  std::unique_lock<std::mutex> lock(spectrum_mutex_, std::try_to_lock);
  if (!lock.owns_lock() || spectrum_stop_) {
    return;
  }
  spectrum_pending_pcm_.assign(pcm_data, pcm_data + byte_count);
  spectrum_has_data_ = true;
  lock.unlock();
  spectrum_cv_.notify_one();
}

void HostController::sync_audio_capture() {
  bool has_audio_route = false;
  bool want_spectrum = false;
  bool should_run = false;
  bool want_mute = false;
  bool already_running = false;
  bool current_mute = false;
  {
    std::lock_guard lock(mutex_);
    if (service_running_) {
      for (const auto& [id, ch] : channels_) {
        (void)id;
        if (ch->session != nullptr &&
            ch->session->state() ==
                deskmate::protocol::SessionState::Streaming &&
            audio_target_device_ids_.count(ch->device_id) != 0) {
          has_audio_route = true;
          break;
        }
      }
      if (!channels_.empty() && touch_bar_.wants_audio_spectrum()) {
        want_spectrum = true;
      }
    }
    should_run = has_audio_route || want_spectrum;
    // Only mute local PC speakers when audio routing is active; Touch Bar
    // spectrum visualization alone keeps host speakers unmuted.
    want_mute = has_audio_route && audio_mute_host_;
    if (audio_capture_ != nullptr) {
      already_running = audio_capture_->is_running();
      current_mute = audio_capture_->mute_host();
    }
  }

  if (!should_run) {
    stop_audio_capture();
    return;
  }

  if (already_running && current_mute == want_mute) {
    {
      std::lock_guard lock(mutex_);
      audio_active_ = has_audio_route;
    }
    if (want_spectrum) {
      start_spectrum_worker();
    } else {
      stop_spectrum_worker();
    }
    return;
  }

  stop_audio_capture();
  if (want_spectrum) {
    start_spectrum_worker();
  }
  auto capture = std::make_unique<AudioCapture>();
  const bool ok = capture->start(
      want_mute,
      [this](const uint8_t* pcm_data, size_t byte_count, uint64_t pts_us) {
        if (pcm_data == nullptr || byte_count == 0) {
          return;
        }
        std::vector<std::shared_ptr<LinkChannel>> targets;
        {
          std::lock_guard lock(mutex_);
          if (service_running_ && !audio_target_device_ids_.empty()) {
            for (const auto& [id, ch] : channels_) {
              (void)id;
              if (ch->session != nullptr &&
                  ch->session->state() ==
                      deskmate::protocol::SessionState::Streaming &&
                  audio_target_device_ids_.count(ch->device_id) != 0) {
                targets.push_back(ch);
              }
            }
          }
        }
        for (const auto& ch : targets) {
          std::vector<std::uint8_t> pcm(pcm_data, pcm_data + byte_count);
          ch->session->submit_audio(std::move(pcm), pts_us);
          {
            std::lock_guard wlock(ch->wake_mutex);
            ch->wakeup = true;
          }
          signal_channel(ch);
        }
        // Offload spectrum ingestion AFTER low-latency PCM dispatch so FFT
        // mutex contention never delays the WASAPI Pro Audio thread.
        if (touch_bar_.wants_audio_spectrum()) {
          enqueue_spectrum_pcm(pcm_data, byte_count);
        }
      },
      [this](const std::string& err) {
        {
          std::lock_guard lock(mutex_);
          audio_error_ = err;
          audio_active_ = false;
        }
        append_log("[audio] 音频采集异常: " + err);
      });
  if (!ok) {
    stop_spectrum_worker();
  }
  std::lock_guard lock(mutex_);
  if (ok) {
    audio_capture_ = std::move(capture);
    audio_active_ = has_audio_route;
    audio_error_.clear();
  } else {
    audio_active_ = false;
  }
}

void HostController::refresh_active_captures_after_resume(const char* source) {
  (void)source;
  std::vector<std::shared_ptr<LinkChannel>> list;
  {
    std::lock_guard lock(mutex_);
    for (auto& [id, ch] : channels_) {
      (void)id;
      list.push_back(ch);
    }
  }
  for (auto& ch : list) {
    bool notified = false;
    {
      std::lock_guard lock(mutex_);
      if (ch->capture != nullptr) {
        ch->capture->notify_desktop_resumed();
        notified = true;
      } else {
        ch->retry_after = {};
        ch->retry_after_ns.store(0, std::memory_order_release);
        ch->capture_dirty.store(true, std::memory_order_release);
      }
    }
    if (!notified) {
      request_capture_sync(ch, true);
      {
        std::lock_guard wlock(ch->wake_mutex);
        ch->wakeup = true;
      }
      wake_channel(ch);
    }
  }
}

}  // namespace deskmate::windows
