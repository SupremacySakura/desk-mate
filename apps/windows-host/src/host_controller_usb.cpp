#include "deskmate/windows/host_controller.hpp"
#include "deskmate/windows/host_session.hpp"
#include "deskmate/windows/lan_link_transport.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_set>

#ifdef _WIN32
#include <windows.h>
#include <avrt.h>
#endif

namespace deskmate::windows {

std::string format_first_frame_timeout_diagnostic(
    const FirstFrameTimeoutDiagnosticInput& input) {
  std::string out = "activePaths=" + input.active_paths_summary;
  if (!input.capture_snapshot.empty()) {
    out += " " + input.capture_snapshot;
  }
  if (input.vdd_failure.category != VirtualDisplayFailureCategory::None) {
    out += " vddFailureCategory=" +
           std::string(
               virtual_display_failure_category_name(input.vdd_failure.category));
    out += " vddFailureCode=" + (input.vdd_failure.code.empty()
                                     ? std::string("unknown")
                                     : input.vdd_failure.code);
    if (!input.vdd_failure.detail.empty()) {
      out += " vddFailureDetail=\"" + input.vdd_failure.detail + "\"";
    }
    if (!input.vdd_failure.user_message.empty()) {
      out += " vddUserHint=\"" + input.vdd_failure.user_message + "\"";
    }
  }
  if (!input.gpu_hint.empty()) {
    if (input.gpu_hint.front() != ' ') {
      out += " ";
    }
    out += input.gpu_hint;
  }
  return out;
}

std::string format_first_frame_timeout_error_summary(
    const std::string& base_error,
    const VirtualDisplayFailureInfo& vdd_failure) {
  if (vdd_failure.category == VirtualDisplayFailureCategory::None) {
    return base_error;
  }
  const std::string tag =
      "[vdd=" +
      std::string(virtual_display_failure_category_name(vdd_failure.category)) +
      ":" + (vdd_failure.code.empty() ? std::string("unknown")
                                      : vdd_failure.code) +
      "]";
  if (base_error.find(tag) != std::string::npos) {
    return base_error;
  }
  const std::string& msg = !vdd_failure.user_message.empty()
                               ? vdd_failure.user_message
                               : vdd_failure.detail;
  std::string out = base_error;
  if (!msg.empty() && out.find(msg) == std::string::npos) {
    out += "；" + msg;
  }
  out += " " + tag;
  return out;
}

void HostController::reap_finished_channels() {
  std::vector<std::shared_ptr<LinkChannel>> to_reap;
  {
    std::lock_guard lock(mutex_);
    for (auto it = channels_.begin(); it != channels_.end();) {
      if (it->second->finished.load(std::memory_order_acquire)) {
        to_reap.push_back(it->second);
        it = channels_.erase(it);
      } else {
        ++it;
      }
    }
    for (auto& ch : finished_channels_) {
      to_reap.push_back(ch);
    }
    finished_channels_.clear();
    if (selected_link_id_ != 0 && channels_.count(selected_link_id_) == 0) {
      selected_link_id_ = channels_.empty() ? 0 : channels_.begin()->first;
    }
  }
  for (auto& ch : to_reap) {
    ch->capture_sync.request_stop();
    if (ch->worker.joinable()) {
      ch->worker.join();
    }
    ch->capture_sync.stop_and_join();
    stop_capture_for_channel(ch);
    release_virtual_display_for_channel(ch, "已移除虚拟扩展屏");
    if (ch->session != nullptr) {
      ch->session->close_transport();
    }
    if (ch->injector != nullptr) {
      std::lock_guard ilock(ch->injector_mutex);
      ch->injector->reset();
    }
    release_mic_ownership_for_link(ch);
    touch_bar_.on_link_disconnected(ch->link_id);
    if (ch->is_lan) {
      notify_arbiter_lan_disconnected(ch);
    } else {
      notify_arbiter_usb_disconnected(ch);
    }
  }
  update_power_assertion();
  sync_audio_capture();
}

void HostController::discovery_loop() {
  while (!discovery_stop_.load(std::memory_order_acquire)) {
    reap_finished_channels();
    auto disc = snapshot_discovery();
    if (disc == nullptr) {
      break;
    }

    if (system_sleeping_.load(std::memory_order_acquire)) {
      bool timed_out = false;
      {
        std::lock_guard lock(mutex_);
        if (sleep_started_at_.time_since_epoch().count() > 0 &&
            std::chrono::steady_clock::now() - sleep_started_at_ >
                std::chrono::seconds(20)) {
          timed_out = true;
          sleep_started_at_ = {};
        }
        waiting_since_ = {};
      }
      if (timed_out) {
        system_sleeping_.store(false, std::memory_order_release);
        append_log("[discovery] 系统休眠保护超过 20s，自动恢复 USB 发现");
      } else {
        std::unique_lock dlock(discovery_mutex_);
        discovery_cv_.wait_for(dlock, std::chrono::milliseconds(250), [this] {
          return discovery_stop_.load(std::memory_order_acquire) ||
                 discovery_wakeup_ ||
                 !system_sleeping_.load(std::memory_order_acquire);
        });
        discovery_wakeup_ = false;
        continue;
      }
    }

    std::unordered_set<std::uint16_t> owned_bus_addrs;
    std::unordered_set<std::string> active_keys;
    std::unordered_set<std::string> active_ids;
    bool has_active_channels = false;
    bool is_binding_driver = false;
    {
      std::lock_guard lock(mutex_);
      is_binding_driver = winusb_binding_ || usbdk_installing_;
      has_active_channels = !channels_.empty();
      for (const auto& [id, ch] : channels_) {
        (void)id;
        active_keys.insert(ch->key);
        if (!ch->device_id.empty()) {
          active_ids.insert(ch->device_id);
        }
        owned_bus_addrs.insert(static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(ch->identity.bus) << 8U) |
            static_cast<std::uint16_t>(ch->identity.address)));
      }
      for (const auto& ch : standby_channels_) {
        active_keys.insert(ch->key);
        if (!ch->device_id.empty()) {
          active_ids.insert(ch->device_id);
        }
        owned_bus_addrs.insert(static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(ch->identity.bus) << 8U) |
            static_cast<std::uint16_t>(ch->identity.address)));
      }
    }
    if (is_binding_driver) {
      std::unique_lock dlock(discovery_mutex_);
      discovery_cv_.wait_for(dlock, std::chrono::milliseconds(300), [this] {
        return discovery_stop_.load(std::memory_order_acquire) ||
               discovery_wakeup_;
      });
      discovery_wakeup_ = false;
      continue;
    }

    if (discovery_reload_requested_.load(std::memory_order_acquire) &&
        !has_active_channels) {
      bool standby_empty = false;
      {
        std::lock_guard lock(mutex_);
        standby_empty = standby_channels_.empty();
      }
      if (standby_empty &&
          discovery_reload_requested_.exchange(false,
                                               std::memory_order_acq_rel)) {
        auto reloaded = std::make_shared<LibusbAoaDiscovery>();
        reloaded->set_log_callback([this](std::string msg) { append_log(msg); });
        if (reloaded->initialized()) {
          const bool usbdk_on = reloaded->using_usbdk();
          {
            std::lock_guard lock(mutex_);
            discovery_ = reloaded;
          }
          disc = std::move(reloaded);
          append_log(std::string("[discovery] 已热重载 USB 发现服务（后端=") +
                     (usbdk_on ? "WinUSB+UsbDk兜底）" : "WinUSB）"));
        }
      }
    }

    const auto scanned = disc->scan_all_devices(owned_bus_addrs);
    std::string pnp_summary;
    bool pnp_driver_missing = false;
    std::string pnp_driver_hint;
    if (!has_active_channels) {
      disc->probe_pnp_aoa_status(pnp_summary, pnp_driver_missing,
                                 pnp_driver_hint);
    }

    std::string usb_summary;
    for (std::size_t idx = 0; idx < scanned.size(); ++idx) {
      if (idx > 0) {
        usb_summary += "; ";
      }
      char buf[64]{};
      std::snprintf(buf, sizeof(buf), "%04x:%04x", scanned[idx].vendor_id,
                    scanned[idx].product_id);
      usb_summary += buf;
      usb_summary += scanned[idx].in_accessory_mode ? "(aoa" : "(cand";
      if (!scanned[idx].identity.port_path.empty()) {
        usb_summary += ",port=" + scanned[idx].identity.port_path;
      }
      if (!scanned[idx].interfaces_summary.empty()) {
        usb_summary += "," + scanned[idx].interfaces_summary;
      }
      usb_summary += ")";
    }

    bool usb_summary_changed = false;
    bool pnp_summary_changed = false;
    std::set<std::string> next_online;
    std::vector<std::string> next_blocked;

    {
      std::lock_guard lock(mutex_);
      if (usb_summary != last_usb_scan_summary_) {
        last_usb_scan_summary_ = usb_summary;
        usb_summary_changed = !usb_summary.empty();
      }
      if (pnp_summary != last_pnp_aoa_summary_) {
        last_pnp_aoa_summary_ = pnp_summary;
        pnp_summary_changed = !pnp_summary.empty();
      }
      for (const auto& dev : scanned) {
        const std::uint16_t bus_addr = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(dev.identity.bus) << 8U) |
            static_cast<std::uint16_t>(dev.identity.address));
        if (owned_bus_addrs.count(bus_addr) != 0) {
          // Already tracked by channels_ or standby_channels_; skip to avoid
          // synthesizing a phantom port-based device_id when libusb_open was
          // skipped for the owned handle.
          continue;
        }
        const std::string dev_id =
            deskmate::platform::aoa_device_id(dev.identity);
        const std::string dev_name =
            deskmate::platform::aoa_display_name(dev.identity);
        if (!dev_id.empty()) {
          next_online.insert(dev_id);
          // Avoid polluting saved devices with temporary port-based IDs when
          // UsbDk skips libusb_open() during polling before AOA switch.
          if (!dev.identity.serial.empty()) {
            store_.record_seen_device(dev_id, dev_name,
                                      dev.identity.manufacturer,
                                      dev.identity.serial, {}, false);
          }
          if (!store_.is_allowed(dev_id)) {
            next_blocked.push_back(store_.display_name_for(dev_id));
          }
        }
      }
      for (const auto& [id, ch] : channels_) {
        (void)id;
        if (!ch->device_id.empty()) {
          next_online.insert(ch->device_id);
        }
      }
      for (const auto& ch : standby_channels_) {
        if (!ch->device_id.empty()) {
          next_online.insert(ch->device_id);
        }
      }
      for (auto it = manually_disconnected_ids_.begin();
           it != manually_disconnected_ids_.end();) {
        if (next_online.count(*it) == 0) {
          manually_disconnected_names_.erase(*it);
          it = manually_disconnected_ids_.erase(it);
        } else {
          ++it;
        }
      }
      for (auto it = passively_disconnected_reasons_.begin();
           it != passively_disconnected_reasons_.end();) {
        if (next_online.count(it->first) == 0) {
          it = passively_disconnected_reasons_.erase(it);
        } else {
          ++it;
        }
      }
      online_device_ids_ = std::move(next_online);
      blocked_device_names_ = next_blocked;
    }
    if (usb_summary_changed) {
      append_log("[discovery] USB 设备枚举: " + usb_summary);
    }
    if (pnp_summary_changed) {
      append_log("[discovery] PnP 设备节点: " + pnp_summary);
    }

    bool any_driver_missing = false;
    bool any_candidate_driver_missing = false;
    bool any_aoa_driver_missing = false;
    bool port_busy_now = false;
    std::vector<std::uint16_t> busy_vendor_ids;
    std::string latest_driver_hint;
    std::string latest_error;

    bool has_pending_candidate = false;
    std::vector<PendingConnectDeviceView> next_pending;
    const auto policy_now = std::chrono::steady_clock::now();
    const bool auto_connect_now =
        auto_connect_on_plug_.load(std::memory_order_acquire);
    for (const auto& dev : scanned) {
      if (discovery_stop_.load(std::memory_order_acquire) ||
          system_sleeping_.load(std::memory_order_acquire)) {
        break;
      }
      const std::string key =
          deskmate::platform::aoa_identity_key(dev.identity);
      const std::string dev_id =
          deskmate::platform::aoa_device_id(dev.identity);
      bool hold_pending = false;
      bool device_manual_only = false;
      std::string resolved_display_name;
      {
        std::lock_guard lock(mutex_);
        for (auto it = manual_connect_allow_until_.begin();
             it != manual_connect_allow_until_.end();) {
          if (it->second <= policy_now) {
            it = manual_connect_allow_until_.erase(it);
          } else {
            ++it;
          }
        }
        if (!store_.is_allowed(dev_id)) {
          continue;
        }
        if (!dev_id.empty() && manually_disconnected_ids_.count(dev_id) != 0) {
          continue;
        }
        if (active_keys.count(key) != 0 ||
            (!dev_id.empty() && active_ids.count(dev_id) != 0)) {
          continue;
        }
        device_manual_only =
            store_.is_manual_connect_only(dev_id, dev.identity.serial);
        const bool has_grant =
            !dev_id.empty() &&
            manual_connect_allow_until_.count(dev_id) != 0;
        hold_pending = should_hold_device_pending(
            auto_connect_now, device_manual_only, has_grant);
        if (hold_pending) {
          resolved_display_name =
              store_.display_name_for(dev_id, dev.identity.serial);
        }
      }
      if (hold_pending) {
        PendingConnectDeviceView pending;
        pending.id = dev_id.empty() ? key : dev_id;
        pending.name = !resolved_display_name.empty()
                           ? resolved_display_name
                           : deskmate::platform::aoa_display_name(dev.identity);
        pending.manufacturer = dev.identity.manufacturer;
        pending.serial = dev.identity.serial;
        pending.platform = fallback_client_platform(dev.identity.manufacturer,
                                                    pending.name);
        pending.in_accessory_mode = dev.in_accessory_mode;
        pending.manual_only = device_manual_only;
        next_pending.push_back(std::move(pending));
        continue;
      }
      if (!dev.in_accessory_mode) {
        has_pending_candidate = true;
      }

      if (dev.in_accessory_mode) {
        std::string err;
        bool missing = false;
        bool busy = false;
        deskmate::platform::AoaIdentity resolved_id = dev.identity;
        auto transport =
            disc->open_accessory(dev, err, missing, &resolved_id, &busy);
        if (transport == nullptr) {
          if (busy) {
            port_busy_now = true;
            busy_vendor_ids.push_back(dev.vendor_id);
          }
          if (missing) {
            any_driver_missing = true;
            any_aoa_driver_missing = true;
            latest_driver_hint = err;
          }
          if (!err.empty()) {
            latest_error = err;
            append_log("[discovery] " + key + ": " + err);
          }
          continue;
        }

        const std::string final_key =
            deskmate::platform::aoa_identity_key(resolved_id);
        const std::string final_dev_id =
            deskmate::platform::aoa_device_id(resolved_id);
        bool skip_channel = false;
        auto ch = std::make_shared<LinkChannel>();
        {
          std::lock_guard lock(mutex_);
          if (!store_.is_allowed(final_dev_id) ||
              (!final_dev_id.empty() &&
               (manually_disconnected_ids_.count(final_dev_id) != 0 ||
                active_ids.count(final_dev_id) != 0)) ||
              active_keys.count(final_key) != 0) {
            skip_channel = true;
          } else {
            ch->link_id = next_link_id_++;
            ch->key = final_key;
            ch->identity = resolved_id;
            ch->device_id = final_dev_id;
            const std::string stored =
                store_.display_name_for(final_dev_id, resolved_id.serial);
            ch->device_name = !stored.empty()
                                  ? stored
                                  : deskmate::platform::aoa_display_name(
                                        resolved_id);
            ch->position = default_position_for_new_channel_locked(
                final_dev_id, resolved_id.serial);
            ch->saved_placement =
                store_.preferred_placement_for(final_dev_id, resolved_id.serial);
            ch->scale_preset =
                store_.scale_preset_for(final_dev_id, resolved_id.serial);
            ch->scale_percent =
                store_.scale_percent_for(final_dev_id, resolved_id.serial);
            ch->mirror_source_device_name =
                store_.mirror_source_for(final_dev_id, resolved_id.serial);
            ch->performance_preset_override =
                store_.performance_preset_for(final_dev_id, resolved_id.serial);
            ch->priority_tier =
                store_.priority_tier_for(final_dev_id, resolved_id.serial);
            apply_effective_performance_preset_locked(ch, false);
            ch->last_metric_time = std::chrono::steady_clock::now();
            ch->capture_diag.reset(static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    ch->last_metric_time.time_since_epoch())
                    .count()));

            store_.record_seen_device(final_dev_id, ch->device_name,
                                      resolved_id.manufacturer,
                                      resolved_id.serial, {}, true);

            ch->injector = std::make_unique<InputInjector>(
                InjectorTarget{}, nullptr, touch_mode_);
            ch->injector->set_multi_finger_gesture_mode(
                multi_finger_gesture_mode_);
            ch->injector->set_game_touch_multi_finger_gestures(
                game_touch_multi_finger_gestures_);
            UipiSignalCallbacks uipi_cb;
            uipi_cb.self_elevated = is_elevated_;
            uipi_cb.should_probe_target = [this](std::int64_t now_ms) {
              std::lock_guard ulock(uipi_mutex_);
              return uipi_guard_.should_probe_target(now_ms);
            };
            uipi_cb.on_blocked = [this](const std::string& target_name,
                                        std::int64_t now_ms) {
              bool newly_shown = false;
              {
                std::lock_guard ulock(uipi_mutex_);
                const bool was_active = uipi_guard_.active();
                const std::string prev_target = uipi_guard_.blocked_target();
                if (uipi_guard_.report_blocked(target_name, now_ms)) {
                  newly_shown = !was_active || prev_target != target_name;
                }
              }
              if (newly_shown) {
                append_log(
                    target_name.empty()
                        ? "[uipi] 检测到管理员权限窗口拦截输入"
                        : ("[uipi] 检测到管理员窗口「" + target_name +
                           "」拦截输入"));
              }
            };
            uipi_cb.on_normal_input = [this](std::int64_t now_ms) {
              if (uipi_relaunch_active_.load(std::memory_order_acquire)) {
                return;
              }
              std::lock_guard ulock(uipi_mutex_);
              (void)uipi_guard_.report_normal_input(now_ms);
            };
            ch->injector->set_uipi_callbacks(std::move(uipi_cb));
            const bool stylus_pen_ok = ch->injector->pen_injection_available();
            if (!stylus_pen_ok) {
              append_log("[link " + std::to_string(ch->link_id) +
                         "] 当前系统不支持 Windows Ink 合成笔 API，"
                         "已关闭 kInputCapStylusPen 能力位");
            }
            const bool accept_res =
                auto_virtual_display_ && !options_.size_explicit;
            const std::uint16_t advertise_hz =
                static_cast<std::uint16_t>(resolve_advertised_refresh_hz(
                    options_.refresh_hz_explicit, options_.refresh_hz));
            ch->session = std::make_unique<SessionLink>(
                std::move(transport), resolved_id, ch->link_id,
                random_nonzero_u32(),
                (random_nonzero_u32() & 0x3FFFFFFFU) | 1U, options_.width,
                options_.height, advertise_hz, hevc_available_, accept_res,
                stylus_pen_ok, hevc_main10_available_);
            ch->session->set_mirror_available(has_physical_monitor_locked());
            std::weak_ptr<LinkChannel> weak_ch = ch;
            ch->session->set_rx_callback([weak_ch] {
              if (auto locked = weak_ch.lock()) {
                {
                  std::lock_guard wlock(locked->wake_mutex);
                  locked->wakeup = true;
                }
                signal_channel(locked);
              }
            });
            ch->session_generation = ch->session->session_generation();
            if (!final_dev_id.empty()) {
              passively_disconnected_reasons_.erase(final_dev_id);
            }
            channels_.emplace(ch->link_id, ch);
            driver_missing_ = false;
            driver_hint_.clear();
            discovery_error_.clear();
            if (selected_link_id_ == 0) {
              selected_link_id_ = ch->link_id;
            }
            active_keys.insert(final_key);
            if (!final_dev_id.empty()) {
              active_ids.insert(final_dev_id);
            }
          }
        }
        if (skip_channel) {
          continue;
        }
        char usb_meta_buf[48]{};
        std::snprintf(usb_meta_buf, sizeof(usb_meta_buf),
                      " bcdUSB=0x%04x maxPkt=%u",
                      static_cast<unsigned>(ch->session->usb_bcd()),
                      static_cast<unsigned>(ch->session->bulk_out_max_packet()));
        ch->arbiter_key = resolve_usb_arbiter_key(resolved_id, ch->device_name);
        if (ch->arbiter_key.empty()) {
          ch->arbiter_key = !final_dev_id.empty() ? final_dev_id : final_key;
        }
        notify_arbiter_usb_connected(ch);
        append_log("[link " + std::to_string(ch->link_id) + "] 已接入 " +
                   ch->device_name + " (" + final_dev_id + ") usbSpeed=" +
                   ch->session->usb_speed_label() + usb_meta_buf + " outSlots=" +
                   std::to_string(ch->session->active_out_slots()));
        std::weak_ptr<LinkChannel> weak_cap_ch = ch;
        ch->capture_sync.start([this, weak_cap_ch] {
          if (auto locked = weak_cap_ch.lock()) {
            ensure_capture_for_channel(locked);
          }
        });
        ch->worker = std::thread([this, ch] { link_worker_loop(ch); });
      } else {
        if (disc->is_in_switch_cooldown(dev)) {
          continue;
        }
        std::string err;
        bool missing = false;
        bool protocol_unsupported = false;
        bool busy = false;
        if (!disc->trigger_aoa_switch(dev, err, missing,
                                      &protocol_unsupported, &busy)) {
          if (busy) {
            port_busy_now = true;
            busy_vendor_ids.push_back(dev.vendor_id);
          }
          if (missing) {
            any_driver_missing = true;
            any_candidate_driver_missing = true;
            latest_driver_hint = err;
          }
          if (!err.empty()) {
            latest_error = err;
            append_log("[discovery] " + key + ": " + err);
          }
        }
      }
    }

    disc->prune_protocol_failures(scanned);
    const auto [max_proto_failures, suspected_label] =
        disc->max_protocol_failure_info();

    const bool usb_tether_present = disc->usb_tether_device_present();
    bool need_conflict_scan = false;
    {
      std::lock_guard lock(mutex_);
      pending_connect_devices_ = std::move(next_pending);
      has_enumerated_mobile_or_accessory_ =
          !scanned.empty() || !channels_.empty() || !standby_channels_.empty();
      has_pnp_aoa_node_ = pnp_driver_missing || !pnp_summary.empty();
      port_busy_error_ = port_busy_now;
      consecutive_aoa_protocol_failures_ = max_proto_failures;
      suspected_non_aoa_label_ = suspected_label;
      bool has_usb_ip_channel = false;
      for (const auto& [id, ch] : channels_) {
        (void)id;
        if (ch != nullptr && ch->is_usb_ip) {
          has_usb_ip_channel = true;
          break;
        }
      }
      const auto wait_now = std::chrono::steady_clock::now();
      const bool should_reset_wait =
          !channels_.empty() || !standby_channels_.empty() ||
          !scanned.empty() || !pending_connect_devices_.empty() ||
          usb_tether_present || has_pnp_aoa_node_ ||
          !blocked_device_names_.empty() ||
          !manually_disconnected_ids_.empty() ||
          system_sleeping_.load(std::memory_order_acquire);
      if (should_reset_wait) {
        waiting_since_ = {};
      } else if (waiting_since_.time_since_epoch().count() == 0) {
        waiting_since_ = wait_now;
      }

      if (!channels_.empty()) {
        driver_missing_ = false;
        candidate_driver_missing_ = false;
        driver_hint_.clear();
        discovery_error_.clear();
        port_busy_error_ = false;
        consecutive_aoa_protocol_failures_ = 0;
        suspected_non_aoa_label_.clear();
        usb_conflicts_.clear();
        usb_conflicts_dismissed_ = false;
        usb_conflicts_manual_scan_ = false;
        usb_conflicts_message_.clear();
      } else if (usb_tether_present || has_usb_ip_channel) {
        // Suppress missing-AOA driver prompts while USB Tethering is active.
        driver_missing_ = false;
        candidate_driver_missing_ = false;
        driver_hint_.clear();
        if (!latest_error.empty()) {
          discovery_error_ = latest_error;
        } else {
          discovery_error_.clear();
        }
      } else {
        if (any_driver_missing || pnp_driver_missing) {
          driver_missing_ = true;
          candidate_driver_missing_ =
              any_candidate_driver_missing && !any_aoa_driver_missing &&
              !pnp_driver_missing;
          driver_hint_ = !latest_driver_hint.empty() ? latest_driver_hint
                                                     : pnp_driver_hint;
        } else if (!pnp_driver_missing && !any_driver_missing) {
          driver_missing_ = false;
          candidate_driver_missing_ = false;
          driver_hint_.clear();
        }
        if (!latest_error.empty()) {
          discovery_error_ = latest_error;
        } else if (scanned.empty() && !pnp_driver_missing) {
          discovery_error_.clear();
        }
        const auto now = std::chrono::steady_clock::now();
        const bool scan_due =
            last_conflict_scan_at_.time_since_epoch().count() == 0 ||
            now - last_conflict_scan_at_ >= std::chrono::seconds(2);
        const auto poll_decision = evaluate_usb_conflict_poll({
            false,
            port_busy_now,
            scanned.empty(),
            usb_conflicts_manual_scan_,
            scan_due,
        });
        if (poll_decision.clear_manual_flag) {
          usb_conflicts_manual_scan_ = false;
        }
        if (poll_decision.clear_conflicts) {
          usb_conflicts_.clear();
        }
        if (poll_decision.clear_dismissed) {
          usb_conflicts_dismissed_ = false;
        }
        if (poll_decision.clear_message) {
          usb_conflicts_message_.clear();
        }
        if (poll_decision.trigger_scan) {
          last_conflict_scan_at_ = now;
          need_conflict_scan = true;
        }
      }
    }
    if (need_conflict_scan) {
      auto detected = filter_usb_conflicts_for_busy_devices(
          scan_usb_conflicts(), busy_vendor_ids);
      bool conflicts_changed = false;
      {
        std::lock_guard lock(mutex_);
        if (channels_.empty() && port_busy_error_) {
          if (detected.size() != usb_conflicts_.size()) {
            conflicts_changed = true;
          } else {
            for (std::size_t i = 0; i < detected.size(); ++i) {
              if (detected[i].process_name != usb_conflicts_[i].process_name) {
                conflicts_changed = true;
                break;
              }
            }
          }
          if (conflicts_changed && !detected.empty()) {
            usb_conflicts_dismissed_ = false;
          }
          usb_conflicts_ = std::move(detected);
        }
      }
      if (conflicts_changed) {
        std::lock_guard lock(mutex_);
        if (!usb_conflicts_.empty()) {
          append_log("[discovery] 检测到可能占用 USB 的进程: " +
                     format_usb_conflict_names(usb_conflicts_));
        }
      }
    }

    // WM_DEVICECHANGE wakes discovery immediately on USB plug/unplug, so while
    // streaming with no pending candidates we only need a slow 30s safety poll.
    const auto wait_interval =
        (has_active_channels && !has_pending_candidate)
            ? std::chrono::milliseconds(30000)
            : std::chrono::milliseconds(400);
    std::unique_lock lock(discovery_mutex_);
    discovery_cv_.wait_for(lock, wait_interval, [this] {
      return discovery_stop_.load(std::memory_order_acquire) ||
             discovery_wakeup_;
    });
    discovery_wakeup_ = false;
  }
}

void HostController::link_worker_loop(const std::shared_ptr<LinkChannel>& ch) {
#ifdef _WIN32
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
  DWORD task_index = 0;
  const HANDLE mmcs = AvSetMmThreadCharacteristicsW(L"Capture", &task_index);
  if (mmcs != nullptr) {
    (void)AvSetMmThreadPriority(mmcs, AVRT_PRIORITY_HIGH);
  }
  {
    std::lock_guard lock(ch->wake_mutex);
    // Auto-reset: a producer that calls SetEvent() between our wakeup check
    // and WaitForSingleObject() leaves the event signaled, so the wait returns
    // immediately instead of sleeping through a queued frame. A manual-reset
    // event had to be cleared with ResetEvent(), which could swallow a wake
    // that arrived in exactly that window.
    ch->wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  }
  const HANDLE wait_event = ch->wake_event;
#endif
  auto next_poll_30hz = std::chrono::steady_clock::now();
  auto next_momentum_120hz = std::chrono::steady_clock::now();
  auto next_metric_tick = std::chrono::steady_clock::now();
  std::uint64_t handshake_rx_baseline = ch->session->rx_bytes();
  std::optional<deskmate::protocol::SessionState> last_logged_session_state;
  auto last_observed_peer_platform =
      deskmate::protocol::ClientPlatform::Unknown;
  std::string last_logged_state;
  bool logged_first_rx = false;
  bool logged_first_frame = false;
  deskmate::protocol::WorkMode last_work_mode =
      deskmate::protocol::WorkMode::ExtendedDisplay;
  std::uint64_t last_quality_rev = 0;
  std::uint64_t last_color_rev = 0;
  bool last_awaiting_first_idr = false;

  while (!ch->stop_requested.load(std::memory_order_acquire) &&
         !discovery_stop_.load(std::memory_order_acquire)) {
    if (ch->disconnect_requested.exchange(false, std::memory_order_acq_rel)) {
      append_log("[link " + std::to_string(ch->link_id) + "] 主控端主动断开");
      if (ch->session != nullptr) {
        ch->session->request_disconnect();
        const auto flush_deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
        while (ch->session->has_pending_output() &&
               std::chrono::steady_clock::now() < flush_deadline &&
               !ch->stop_requested.load(std::memory_order_acquire) &&
               !discovery_stop_.load(std::memory_order_acquire)) {
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
          ch->session->pump();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
      }
      bool enter_standby = false;
      {
        std::lock_guard lock(mutex_);
        enter_standby =
            !ch->is_lan && !ch->device_id.empty() &&
            store_.is_allowed(ch->device_id) &&
            manually_disconnected_ids_.count(ch->device_id) != 0 &&
            ch->session != nullptr && ch->session->transport_alive() &&
            discovery_ != nullptr;
      }
      if (!enter_standby) {
        break;
      }

      append_log("[link " + std::to_string(ch->link_id) +
                 "] 保持 USB 轻量待机监听以支持设备端单边重连");
      ch->capture_sync.suspend_and_wait();
      stop_capture_for_channel(ch);
      release_virtual_display_for_channel(ch, "已移除虚拟扩展屏");
      if (ch->injector != nullptr) {
        std::lock_guard ilock(ch->injector_mutex);
        ch->injector->reset();
      }
      release_mic_ownership_for_link(ch);
      touch_bar_.on_link_disconnected(ch->link_id);
      ch->session->enter_standby();
      {
        std::lock_guard lock(mutex_);
        ch->reset_capture_negotiation_state();
        ch->capture_error.clear();
        ch->last_error.clear();
        ch->retry_after = {};
        ch->retry_after_ns.store(0, std::memory_order_release);
        channels_.erase(ch->link_id);
        standby_channels_.push_back(ch);
        if (selected_link_id_ == ch->link_id) {
          selected_link_id_ = channels_.empty() ? 0 : channels_.begin()->first;
        }
      }
      update_power_assertion();
      sync_audio_capture();
      notify_device_change();

      const auto drain_deadline =
          std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
      while (std::chrono::steady_clock::now() < drain_deadline &&
             !ch->stop_requested.load(std::memory_order_acquire) &&
             !discovery_stop_.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      if (ch->session != nullptr) {
        ch->session->transport_drain_rx();
      }

      bool resume_from_standby = false;
      while (!ch->stop_requested.load(std::memory_order_acquire) &&
             !discovery_stop_.load(std::memory_order_acquire)) {
        bool allowed = false;
        {
          std::lock_guard lock(mutex_);
          allowed = store_.is_allowed(ch->device_id);
        }
        if (!allowed || ch->session == nullptr ||
            !ch->session->transport_alive()) {
          break;
        }
        auto disc_standby = snapshot_discovery();
        if (disc_standby == nullptr ||
            !disc_standby->is_accessory_present(ch->identity)) {
          break;
        }
        if (ch->reconnect_requested.exchange(false,
                                             std::memory_order_acq_rel) ||
            ch->session->transport_consume_until_client_hello()) {
          resume_from_standby = true;
          break;
        }
        std::unique_lock wlock(ch->wake_mutex);
#ifdef _WIN32
        if (ch->wakeup.exchange(false, std::memory_order_acq_rel)) {
          wlock.unlock();
          continue;
        }
        wlock.unlock();
        (void)WaitForSingleObject(wait_event, 150U);
#else
        ch->wake_cv.wait_for(wlock, std::chrono::milliseconds(150), [&ch] {
          return ch->stop_requested.load(std::memory_order_acquire) ||
                 ch->reconnect_requested.load(std::memory_order_acquire) ||
                 ch->wakeup.load(std::memory_order_acquire);
        });
        ch->wakeup.store(false, std::memory_order_release);
#endif
      }

      if (!resume_from_standby) {
        std::lock_guard lock(mutex_);
        standby_channels_.erase(
            std::remove(standby_channels_.begin(), standby_channels_.end(), ch),
            standby_channels_.end());
        finished_channels_.push_back(ch);
        break;
      }

      {
        std::lock_guard lock(mutex_);
        standby_channels_.erase(
            std::remove(standby_channels_.begin(), standby_channels_.end(), ch),
            standby_channels_.end());
        ch->link_id = next_link_id_++;
        ch->capture_dirty.store(true, std::memory_order_release);
        channels_.emplace(ch->link_id, ch);
        if (selected_link_id_ == 0) {
          selected_link_id_ = ch->link_id;
        }
        manually_disconnected_ids_.erase(ch->device_id);
        manually_disconnected_names_.erase(ch->device_id);
        passively_disconnected_reasons_.erase(ch->device_id);
      }
      handshake_rx_baseline = ch->session->rx_bytes();
      last_logged_session_state.reset();
      last_observed_peer_platform =
          deskmate::protocol::ClientPlatform::Unknown;
      last_logged_state.clear();
      logged_first_rx = false;
      logged_first_frame = false;
      last_awaiting_first_idr = false;
      const auto resume_now = std::chrono::steady_clock::now();
      const auto resume_now_ns =
          static_cast<std::uint64_t>(
              std::chrono::duration_cast<std::chrono::nanoseconds>(
                  resume_now.time_since_epoch())
                  .count());
      ch->session->resume_from_standby();
      ch->session_generation = ch->session->session_generation();
      {
        std::lock_guard lock(mutex_);
        ch->reconnect_started_at = resume_now;
        ++ch->reconnect_timing.attempts;
        ch->reconnect_timing.last_source = "standby_resume";
        reconnect_timing_ = ch->reconnect_timing;
        last_reconnect_attempts_ = reconnect_timing_.attempts;
      }
      {
        std::lock_guard lock(mutex_);
        const auto resumed_stats = ch->session->stats();
        const auto resumed_lan = ch->session->lan_metrics();
        const std::uint64_t resumed_captured =
            ch->capture != nullptr ? ch->capture->received_frame_count() : 0U;
        const std::uint64_t resumed_encoded =
            ch->capture != nullptr ? ch->capture->encoded_frame_count() : 0U;
        const std::uint64_t resumed_keyframes =
            ch->capture != nullptr ? ch->capture->keyframe_count() : 0U;
        const std::uint64_t resumed_mft =
            ch->capture != nullptr ? ch->capture->mft_congestion_skips() : 0U;
        const std::uint64_t resumed_usb =
            ch->capture != nullptr ? ch->capture->usb_congestion_skips() : 0U;
        ch->capture_window.rebase(resumed_captured, resume_now_ns);
        ch->encode_window.rebase(resumed_encoded, resume_now_ns);
        ch->send_window.rebase(resumed_stats.frames_sent, resume_now_ns);
        ch->udp_frames_window.rebase(resumed_lan.udp_frames_sent,
                                     resume_now_ns);
        ch->tcp_frames_written_window.rebase(
            ch->is_lan ? resumed_stats.scheduler_video_frames_completed : 0U,
            resume_now_ns);
        ch->usb_submit_accepted_window.rebase(
            ch->is_lan ? 0U : resumed_stats.scheduler_video_frames_completed,
            resume_now_ns);
        ch->scheduler_enqueued_window.rebase(
            resumed_stats.scheduler_video_frames_enqueued, resume_now_ns);
        ch->udp_bytes_window.rebase(resumed_lan.udp_bytes_sent, resume_now_ns);
        ch->tcp_bytes_window.rebase(ch->is_lan ? resumed_stats.tx_bytes : 0U,
                                    resume_now_ns);
        ch->fec_window.rebase(resumed_lan.fec_recovered_frames, resume_now_ns);
        ch->unrecoverable_window.rebase(resumed_lan.unrecoverable_frames,
                                        resume_now_ns);
        ch->keyframe_window.rebase(resumed_keyframes, resume_now_ns);
        ch->idr_reject_window.rebase(resumed_stats.idr_wait_rejects,
                                     resume_now_ns);
        ch->mft_congestion_window.rebase(resumed_mft, resume_now_ns);
        ch->usb_congestion_window.rebase(resumed_usb, resume_now_ns);
        ch->send_backpressure_window.rebase(ch->write_blocked_events,
                                            resume_now_ns);
        ch->dropped_window.rebase(resumed_stats.frames_dropped, resume_now_ns);
        ch->reconnect_window.rebase(ch->session->reconnect_count(),
                                    resume_now_ns);
        ch->previous_sent_frames = resumed_stats.frames_sent;
        ch->previous_udp_bytes = resumed_lan.udp_bytes_sent;
        ch->previous_tcp_bytes = resumed_stats.tx_bytes;
        ch->previous_keyframes = resumed_keyframes;
        ch->previous_mft_congestion = resumed_mft;
        ch->previous_send_backpressure = ch->write_blocked_events;
        ch->last_write_blocked_count = ch->write_blocked_events;
        ch->last_metric_frames = ch->session->stats().frames_sent;
        ch->last_metric_tx_bytes = ch->session->stats().tx_bytes;
        ch->last_metric_time = resume_now;
        ch->capture_diag.reset(resume_now_ns);
        ch->last_metric_captured = resumed_captured;
        ch->last_metric_encoded = resumed_encoded;
        ch->live_fps = 0;
        ch->live_capture_fps = 0;
        ch->live_encode_fps = 0;
        ch->live_bitrate_mbps = 0.0;
        ch->last_mft_congestion = resumed_mft;
      }
      ch->capture_sync.resume(true);
      append_log("[link " + std::to_string(ch->link_id) +
                 "] 从 USB 待机恢复连接（设备端或主控端触发重连）");
      notify_device_change();
      continue;
    }

    ch->session->pump();

    // Immediately re-run cross-link arbitration once ClientHello reveals the
    // authoritative peer platform (e.g. TLS LAN connects with Unknown before
    // ClientHello arrives). Covers both USB and LAN arrival orders.
    const auto cur_peer_platform = ch->session->peer_platform();
    if (cur_peer_platform != last_observed_peer_platform) {
      last_observed_peer_platform = cur_peer_platform;
      if (cur_peer_platform != deskmate::protocol::ClientPlatform::Unknown) {
        {
          std::lock_guard lock(mutex_);
          ch->arbiter_peer_platform = cur_peer_platform;
        }
        sync_lan_silence_states();
      }
    }

    const auto cur_session_state = ch->session->state();
    const bool state_changed = !last_logged_session_state.has_value() ||
                               *last_logged_session_state != cur_session_state;
    if (state_changed) {
      last_logged_session_state = cur_session_state;
      if (cur_session_state == deskmate::protocol::SessionState::Streaming) {
        const auto completed_at = std::chrono::steady_clock::now();
        std::lock_guard lock(mutex_);
        if (ch->reconnect_started_at !=
            std::chrono::steady_clock::time_point{}) {
          const auto duration_ms = static_cast<std::uint64_t>(
              std::max<std::int64_t>(
                  0, std::chrono::duration_cast<std::chrono::milliseconds>(
                         completed_at - ch->reconnect_started_at)
                         .count()));
          ++ch->reconnect_timing.completed;
          ch->reconnect_timing.last_duration_ms = duration_ms;
          ch->reconnect_timing.max_duration_ms =
              std::max(ch->reconnect_timing.max_duration_ms, duration_ms);
          reconnect_timing_ = ch->reconnect_timing;
          ch->reconnect_started_at = {};
        }
      }
      const std::string cur_state(
          deskmate::protocol::session_state_name(cur_session_state));
      {
        std::lock_guard lock(mutex_);
        const auto hello_now = std::chrono::steady_clock::now();
        if (cur_state == "awaiting_client_hello") {
          if (!ch->awaiting_client_hello_active) {
            ch->awaiting_client_hello_active = true;
            ch->awaiting_client_hello_since = hello_now;
          }
        } else if (cur_state != "starting" && cur_state != "idle") {
          ch->awaiting_client_hello_active = false;
          ch->awaiting_client_hello_since = {};
        }
      }
      std::string note = "[link " + std::to_string(ch->link_id) + "] 状态: " +
                         (last_logged_state.empty() ? std::string("init")
                                                    : last_logged_state) +
                         " -> " + cur_state;
      const std::string neg = ch->session->negotiated_summary();
      if (neg != "none") {
        note += " (" + neg + ")";
      }
      append_log(note);
      last_logged_state = cur_state;
    }
    if (!logged_first_rx && ch->session->rx_bytes() > handshake_rx_baseline) {
      logged_first_rx = true;
      append_log("[link " + std::to_string(ch->link_id) +
                 "] 收到设备数据 (rx=" +
                 std::to_string(ch->session->rx_bytes()) + "B)");
    }

    const bool terminal = ch->session->is_terminal();
    if (terminal) {
      if (ch->injector != nullptr) {
        std::lock_guard ilock(ch->injector_mutex);
        ch->injector->reset();
      }
      const auto fail_code = ch->session->failure();
      std::string fail_reason = ch->session->failure_reason();
      {
        std::lock_guard lock(mutex_);
        if (!ch->terminal_override_reason.empty()) {
          fail_reason = ch->terminal_override_reason;
          ch->terminal_override_reason.clear();
        }
      }
      const std::uint64_t terminal_generation =
          ch->session->session_generation();
      const bool is_system_sleep =
          (fail_code.has_value() &&
           *fail_code == deskmate::protocol::SessionFailure::SystemSleep) ||
          system_sleeping_.load(std::memory_order_acquire);
      const bool device_answered =
          ch->session->rx_bytes() > handshake_rx_baseline;
      const auto disc_restart = snapshot_discovery();
      const bool same_link_restart =
          !ch->is_lan && !is_system_sleep && fail_code.has_value() &&
          deskmate::protocol::should_restart_session_on_same_link(
              *fail_code, device_answered) &&
          disc_restart != nullptr &&
          disc_restart->is_accessory_present(ch->identity);
      if (same_link_restart) {
        const bool handshake_retry =
            !device_answered &&
            *fail_code != deskmate::protocol::SessionFailure::PeerReconnect;
        append_log("[link " + std::to_string(ch->link_id) + "] 会话结束（" +
                   fail_reason + "），原链路重启握手");
        if (fail_reason == "initial_idr_timeout") {
          VirtualDisplayFailureInfo restart_vdd_failure;
          {
            std::lock_guard lock(mutex_);
            restart_vdd_failure = ch->last_vdd_failure;
          }
          if (restart_vdd_failure.category !=
              VirtualDisplayFailureCategory::None) {
            append_log(
                "[link " + std::to_string(ch->link_id) +
                "] 首帧超时诊断: vddFailureCategory=" +
                std::string(virtual_display_failure_category_name(
                    restart_vdd_failure.category)) +
                " vddFailureCode=" +
                (restart_vdd_failure.code.empty() ? std::string("unknown")
                                                  : restart_vdd_failure.code));
          }
        }
        ch->capture_sync.suspend_and_wait();
        stop_capture_for_channel(ch);
        {
          std::lock_guard lock(mutex_);
          if (!is_system_sleep) {
            ch->last_disconnect.valid = true;
            ch->last_disconnect.reason =
                fail_reason.empty() ? "session_terminated" : fail_reason;
            ch->last_disconnect.generation = terminal_generation;
            ch->last_disconnect.link_id = ch->link_id;
            ch->last_disconnect.at_unix_ms = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count());
            last_disconnect_ = ch->last_disconnect;
          }
          ch->reconnect_started_at = std::chrono::steady_clock::now();
          ++ch->reconnect_timing.attempts;
          ch->reconnect_timing.last_source = fail_reason;
          reconnect_timing_ = ch->reconnect_timing;
          last_reconnect_attempts_ = reconnect_timing_.attempts;
          ch->reset_capture_negotiation_state();
          if (handshake_retry) {
            ch->last_error = "等待设备授权（" + fail_reason + "，自动重试中）";
          } else {
            ch->last_error.clear();
          }
        }
        handshake_rx_baseline = ch->session->rx_bytes();
        last_logged_session_state.reset();
        last_observed_peer_platform =
            deskmate::protocol::ClientPlatform::Unknown;
        last_logged_state.clear();
        logged_first_rx = false;
        logged_first_frame = false;
        last_awaiting_first_idr = false;
        ch->session->restart_session();
        ch->session_generation = ch->session->session_generation();
        const auto restart_now_ns = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
        {
          std::lock_guard lock(mutex_);
          const auto restart_stats = ch->session->stats();
          const auto restart_lan = ch->session->lan_metrics();
          const std::uint64_t restart_captured =
              ch->capture != nullptr ? ch->capture->received_frame_count() : 0U;
          const std::uint64_t restart_encoded =
              ch->capture != nullptr ? ch->capture->encoded_frame_count() : 0U;
          const std::uint64_t restart_keyframes =
              ch->capture != nullptr ? ch->capture->keyframe_count() : 0U;
          const std::uint64_t restart_mft =
              ch->capture != nullptr ? ch->capture->mft_congestion_skips() : 0U;
          const std::uint64_t restart_usb =
              ch->capture != nullptr ? ch->capture->usb_congestion_skips() : 0U;
          ch->capture_window.rebase(restart_captured, restart_now_ns);
          ch->encode_window.rebase(restart_encoded, restart_now_ns);
          ch->send_window.rebase(restart_stats.frames_sent, restart_now_ns);
          ch->udp_frames_window.rebase(restart_lan.udp_frames_sent,
                                       restart_now_ns);
          ch->tcp_frames_written_window.rebase(
              ch->is_lan ? restart_stats.scheduler_video_frames_completed : 0U,
              restart_now_ns);
          ch->usb_submit_accepted_window.rebase(
              ch->is_lan ? 0U : restart_stats.scheduler_video_frames_completed,
              restart_now_ns);
          ch->scheduler_enqueued_window.rebase(
              restart_stats.scheduler_video_frames_enqueued, restart_now_ns);
          ch->udp_bytes_window.rebase(restart_lan.udp_bytes_sent,
                                      restart_now_ns);
          ch->tcp_bytes_window.rebase(ch->is_lan ? restart_stats.tx_bytes : 0U,
                                      restart_now_ns);
          ch->fec_window.rebase(restart_lan.fec_recovered_frames,
                                restart_now_ns);
          ch->unrecoverable_window.rebase(restart_lan.unrecoverable_frames,
                                          restart_now_ns);
          ch->keyframe_window.rebase(restart_keyframes, restart_now_ns);
          ch->idr_reject_window.rebase(restart_stats.idr_wait_rejects,
                                       restart_now_ns);
          ch->mft_congestion_window.rebase(restart_mft, restart_now_ns);
          ch->usb_congestion_window.rebase(restart_usb, restart_now_ns);
          ch->send_backpressure_window.rebase(ch->write_blocked_events,
                                              restart_now_ns);
          ch->dropped_window.rebase(restart_stats.frames_dropped,
                                    restart_now_ns);
          ch->reconnect_window.rebase(ch->session->reconnect_count(),
                                      restart_now_ns);
          ch->previous_sent_frames = restart_stats.frames_sent;
          ch->previous_udp_bytes = restart_lan.udp_bytes_sent;
          ch->previous_tcp_bytes = restart_stats.tx_bytes;
          ch->previous_keyframes = restart_keyframes;
          ch->previous_mft_congestion = restart_mft;
          ch->previous_send_backpressure = ch->write_blocked_events;
          ch->last_write_blocked_count = ch->write_blocked_events;
          ch->last_metric_frames = ch->session->stats().frames_sent;
          ch->last_metric_tx_bytes = ch->session->stats().tx_bytes;
          ch->last_metric_time = std::chrono::steady_clock::now();
          ch->capture_diag.reset(restart_now_ns);
          ch->last_metric_captured = restart_captured;
          ch->last_metric_encoded = restart_encoded;
          ch->live_fps = 0;
          ch->live_capture_fps = 0;
          ch->live_encode_fps = 0;
          ch->live_bitrate_mbps = 0.0;
          ch->last_mft_congestion = restart_mft;
        }
        ch->capture_dirty.store(true, std::memory_order_release);
        ch->capture_sync.resume(false);
        if (ch->session->transport_alive()) {
          std::unique_lock wlock(ch->wake_mutex);
          ch->wake_cv.wait_for(wlock, std::chrono::milliseconds(200), [&ch] {
            return ch->stop_requested.load(std::memory_order_acquire) ||
                   ch->disconnect_requested.load(std::memory_order_acquire);
          });
          continue;
        }
        append_log("[link " + std::to_string(ch->link_id) +
                   "] 传输层无法复用，释放链路以重新接入");
      }
      const std::string terr = ch->session->transport_last_error();
      std::string full_err =
          fail_reason.empty() ? "session_terminated" : fail_reason;
      if (!terr.empty()) {
        full_err += " (" + terr + ")";
      }
      const bool is_first_frame_timeout =
          (fail_reason == "initial_idr_timeout" ||
           fail_reason == kStrictVirtualNoPresent);
      VirtualDisplayFailureInfo end_vdd_failure;
      std::string end_dev_scope;
      {
        std::lock_guard lock(mutex_);
        end_vdd_failure = ch->last_vdd_failure;
        if (!ch->device_id.empty()) {
          end_dev_scope = ch->device_id;
        } else if (!ch->identity.serial.empty()) {
          end_dev_scope = ch->identity.serial;
        } else if (!ch->arbiter_key.empty()) {
          end_dev_scope = ch->arbiter_key;
        } else {
          end_dev_scope = ch->key;
        }
      }
      if (is_first_frame_timeout &&
          end_vdd_failure.category == VirtualDisplayFailureCategory::None) {
        end_vdd_failure = vdd_.last_create_failure(end_dev_scope);
      }
      if (is_first_frame_timeout) {
        full_err =
            format_first_frame_timeout_error_summary(full_err, end_vdd_failure);
      }
      if (!is_system_sleep) {
        std::lock_guard lock(mutex_);
        ch->last_disconnect.valid = true;
        ch->last_disconnect.reason =
            fail_reason.empty() ? "session_terminated" : fail_reason;
        ch->last_disconnect.generation = terminal_generation;
        ch->last_disconnect.link_id = ch->link_id;
        ch->last_disconnect.at_unix_ms = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count());
        last_disconnect_ = ch->last_disconnect;
      }
      const auto end_stats = ch->session->stats();
      std::uint64_t end_captured = 0;
      std::uint64_t end_encoded = 0;
      std::uint64_t end_cap_dropped = 0;
      std::uint64_t end_dupl_attempts = 0;
      std::uint64_t end_dupl_lost = 0;
      int end_dupl_null = 0;
      int end_gdi = 0;
      std::uint64_t end_acq_timeouts = 0;
      std::uint64_t end_ptr_only = 0;
      std::string end_enc;
      std::string end_cap_snap;
      bool end_non_primary_adapter = false;
      std::vector<std::string> end_diag_logs;
      {
        std::lock_guard lock(mutex_);
        if (is_system_sleep) {
          ch->last_error.clear();
        } else {
          ch->last_error = full_err;
          if (!ch->device_id.empty() && store_.is_allowed(ch->device_id) &&
              manually_disconnected_ids_.count(ch->device_id) == 0 &&
              !ch->stop_requested.load(std::memory_order_acquire) &&
              !discovery_stop_.load(std::memory_order_acquire)) {
            passively_disconnected_reasons_[ch->device_id] = full_err;
          }
        }
        if (ch->capture != nullptr) {
          end_captured = ch->capture->received_frame_count();
          end_encoded = ch->capture->encoded_frame_count();
          end_cap_dropped = ch->capture->dropped_frame_count();
          end_dupl_attempts = ch->capture->duplication_attempt_count();
          end_dupl_lost = ch->capture->duplication_lost_count();
          end_dupl_null = ch->capture->duplication_null() ? 1 : 0;
          end_gdi = ch->capture->gdi_fallback_active() ? 1 : 0;
          end_acq_timeouts = ch->capture->acquire_timeout_count();
          end_ptr_only = ch->capture->pointer_only_count();
          end_enc = ch->capture->status_summary();
          end_cap_snap = ch->capture->diagnostic_snapshot();
          end_non_primary_adapter =
              ch->capture->capture_on_non_primary_adapter();
          end_diag_logs = ch->capture->drain_diagnostic_logs();
        }
      }
      for (const auto& dlog : end_diag_logs) {
        append_log("[link " + std::to_string(ch->link_id) + "] " + dlog);
      }
      if (is_first_frame_timeout) {
        const std::string gpu_hint =
            (end_dupl_lost >= 5U && end_non_primary_adapter)
                ? (std::string("hint=\"") + kOptimusHybridGpuHint + "\"")
                : std::string{};
        FirstFrameTimeoutDiagnosticInput diag_in{};
        diag_in.fail_reason = fail_reason;
        diag_in.active_paths_summary = summarize_current_active_display_paths();
        diag_in.capture_snapshot = end_cap_snap;
        diag_in.gpu_hint = gpu_hint;
        diag_in.vdd_failure = end_vdd_failure;
        append_log("[link " + std::to_string(ch->link_id) +
                   "] 首帧超时快照: " +
                   format_first_frame_timeout_diagnostic(diag_in));
      }
      append_log(
          "[link " + std::to_string(ch->link_id) +
          "] 会话统计: sent=" + std::to_string(end_stats.frames_sent) + "/" +
          std::to_string(end_stats.frames_submitted) +
          " drop=" + std::to_string(end_stats.frames_dropped) +
          " idrReject=" + std::to_string(end_stats.idr_wait_rejects) +
          " cap=" + std::to_string(end_captured) +
          " enc=" + std::to_string(end_encoded) +
          " capDrop=" + std::to_string(end_cap_dropped) +
          " duplAttempts=" + std::to_string(end_dupl_attempts) +
          " duplLost=" + std::to_string(end_dupl_lost) +
          " duplNull=" + std::to_string(end_dupl_null) +
          " gdi=" + std::to_string(end_gdi) +
          " acquireTimeouts=" + std::to_string(end_acq_timeouts) +
          " pointerOnly=" + std::to_string(end_ptr_only) +
          " tx=" + std::to_string(end_stats.tx_bytes) +
          "B rx=" + std::to_string(end_stats.rx_bytes) +
          "B bulkErr=" + std::to_string(end_stats.bulk_errors) +
          " timeouts=" + std::to_string(end_stats.write_timeouts) +
          (end_enc.empty() ? std::string{} : (" encoder=\"" + end_enc + "\"")));
      append_log("[link " + std::to_string(ch->link_id) +
                 "] 会话结束: " + full_err);
      break;
    }

    // Clear transient handshake error once streaming or device answers, and
    // persist authoritative ClientPlatform from ClientHello.
    if (cur_session_state == deskmate::protocol::SessionState::Streaming &&
        state_changed) {
      const auto peer_plat = ch->session->peer_platform();
      std::lock_guard lock(mutex_);
      ch->last_error.clear();
      if (peer_plat != deskmate::protocol::ClientPlatform::Unknown &&
          !ch->device_id.empty()) {
        store_.record_seen_device(ch->device_id, ch->device_name,
                                  ch->identity.manufacturer,
                                  ch->identity.serial, {}, false, peer_plat);
      }
    }
    if (cur_session_state == deskmate::protocol::SessionState::Streaming) {
      bool has_pending_ack = false;
      auto pending_mode = deskmate::protocol::ColorProfileMode::Auto;
      auto pending_dr = deskmate::protocol::DynamicRangeMode::Sdr8Bit;
      bool pending_fb8 = false;
      {
        std::lock_guard lock(mutex_);
        if (ch->pending_color_profile_ack) {
          has_pending_ack = true;
          pending_mode = ch->pending_color_profile_mode;
          pending_dr = ch->pending_color_profile_dynamic_range;
          pending_fb8 = ch->pending_color_profile_fallback_8bit;
        }
      }
      if (has_pending_ack &&
          ch->session->send_color_profile_ack(pending_mode, pending_dr,
                                              pending_fb8)) {
        {
          std::lock_guard lock(mutex_);
          ch->pending_color_profile_ack = false;
        }
        {
          std::lock_guard wlock(ch->wake_mutex);
          ch->wakeup = true;
        }
        signal_channel(ch);
      }
    }
    if (state_changed) {
      if (cur_session_state != deskmate::protocol::SessionState::Streaming &&
          ch->injector != nullptr) {
        std::lock_guard ilock(ch->injector_mutex);
        ch->injector->reset();
      }
      update_power_assertion();
      sync_audio_capture();
    }

    const auto now = std::chrono::steady_clock::now();
    const auto now_ns_signed =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            now.time_since_epoch())
            .count();
    const auto now_ns = static_cast<std::uint64_t>(now_ns_signed);
    const auto cur_work_mode = ch->session->work_mode();
    const auto cur_quality_rev = ch->session->stream_quality_revision();
    const auto cur_color_rev = ch->session->color_profile_revision();
    const bool work_mode_changed = (cur_work_mode != last_work_mode);
    const bool mode_or_quality_changed =
        work_mode_changed || (cur_quality_rev != last_quality_rev);
    if (mode_or_quality_changed) {
      last_work_mode = cur_work_mode;
      last_quality_rev = cur_quality_rev;
      if (work_mode_changed) {
        std::lock_guard lock(mutex_);
        ch->resolution_reconfigure_guard.on_mode_changed(cur_work_mode);
      }
      if (ch->injector != nullptr) {
        std::lock_guard ilock(ch->injector_mutex);
        ch->injector->set_drawing_tablet_mode(
            cur_work_mode == deskmate::protocol::WorkMode::DrawingTablet);
      }
    }
    bool color_apply_immediately = false;
    bool pixel_format_reconfig_started = false;
    if (cur_color_rev != last_color_rev) {
      last_color_rev = cur_color_rev;
      const auto color_prof = ch->session->color_profile();
      const auto req_dr_raw =
          static_cast<std::uint8_t>(color_prof.dynamic_range_mode);
      const bool known_dr = deskmate::protocol::is_known_dynamic_range_mode(
          color_prof.dynamic_range_mode);
      const auto req_dr = known_dr
                              ? color_prof.dynamic_range_mode
                              : deskmate::protocol::DynamicRangeMode::Sdr8Bit;
      const bool unknown_dr_fb = !known_dr;
      bool runtime_latched = false;
      {
        std::lock_guard lock(mutex_);
        ch->last_color_profile_rev = cur_color_rev;
        ch->requested_color_profile_mode = color_prof.color_mode;
        ch->requested_dynamic_range_raw = req_dr_raw;
        ch->requested_dynamic_range_mode = req_dr;
        ch->unknown_dynamic_range_fallback = unknown_dr_fb;
        runtime_latched = ch->runtime_main10_fallback_latched;
      }
      const auto cur_profile = ch->session->negotiated_profile();
      PixelFormatUpdateInput upd_in{};
      upd_in.requested_dynamic_range = req_dr;
      upd_in.unknown_dynamic_range = unknown_dr_fb;
      upd_in.peer_supports_hdr10 = ch->session->peer_supports_hdr10();
      upd_in.hevc_active =
          cur_profile.has_value() &&
          cur_profile->encoder == deskmate::protocol::VideoEncoder::Hevc;
      upd_in.hardware_main10_available = hevc_main10_available_;
      upd_in.runtime_main10_fallback_latched = runtime_latched;
      upd_in.negotiated_pixel_format =
          cur_profile.has_value() ? cur_profile->pixel_format
                                  : deskmate::protocol::PixelFormat::Nv12;
      upd_in.is_reconfiguring = ch->session->is_reconfiguring();
      const auto action = plan_pixel_format_update(upd_in);
      if (action.clear_runtime_fallback_latch) {
        std::lock_guard lock(mutex_);
        ch->runtime_main10_fallback_latched = false;
      }
      if (action.kind == PixelFormatUpdateKind::Reconfigure) {
        if (ch->session->request_pixel_format_reconfigure(
                action.target_pixel_format)) {
          pixel_format_reconfig_started = true;
          { std::lock_guard wlock(ch->wake_mutex); ch->wakeup = true; }
          signal_channel(ch);
        }
      } else if (action.kind == PixelFormatUpdateKind::ApplyImmediately) {
        color_apply_immediately = true;
      }
    }
    const bool cap_active = ch->capture_active.load(std::memory_order_acquire);
    const bool cap_dirty =
        ch->capture_dirty.exchange(false, std::memory_order_acq_rel);
    const auto retry_ns = ch->retry_after_ns.load(std::memory_order_acquire);
    const bool want_capture = ch->session->capture_requested();
    const bool cur_awaiting_first_idr = ch->session->is_awaiting_first_idr();
    const bool entered_awaiting_first_idr =
        cur_awaiting_first_idr && !last_awaiting_first_idr;
    last_awaiting_first_idr = cur_awaiting_first_idr;
    if (state_changed || cap_dirty || mode_or_quality_changed ||
        color_apply_immediately || pixel_format_reconfig_started ||
        entered_awaiting_first_idr) {
      request_capture_sync(ch, true);
    } else if (cap_active != want_capture &&
               (!want_capture || retry_ns == 0 || now_ns_signed >= retry_ns)) {
      request_capture_sync(ch, false);
    }
    if (!logged_first_frame && ch->session->stats().frames_sent > 0) {
      logged_first_frame = true;
      append_log("[link " + std::to_string(ch->link_id) +
                 "] 首帧视频已编码并开始发送到设备");
    }

    // Route incoming reverse touch/key/text events in strict FIFO order.
    const std::uint64_t batch_silence_gen =
        ch->session->lan_silence_generation();
    const auto ordered_batch = ch->session->take_ordered_input_and_text();
    const auto pen_batch = ch->session->take_pen_input();
    if ((!ordered_batch.empty() || !pen_batch.empty()) &&
        ch->injector != nullptr) {
      auto can_inject_now = [&]() -> bool {
        return allow_input_.load(std::memory_order_acquire) &&
               ch->input_enabled.load(std::memory_order_acquire) &&
               !screen_locked_.load(std::memory_order_acquire) &&
               !ch->session->is_lan_silenced() &&
               ch->session->lan_silence_generation() == batch_silence_gen &&
               ch->session->input_requested();
      };
      const bool injected_pointer = dispatch_ordered_input_and_pen_batch(
          ordered_batch, pen_batch, can_inject_now,
          [&](const deskmate::protocol::InputEvent& ev) {
            std::lock_guard ilock(ch->injector_mutex);
            if (ev.kind == deskmate::protocol::InputKind::Key ||
                ev.kind == deskmate::protocol::InputKind::Mouse ||
                (ev.flags & deskmate::protocol::kInputFlagTrackpadSurface) != 0 ||
                ch->input_target_mode == ch->session->work_mode()) {
              (void)ch->injector->inject(ev);
            }
          },
          [&](std::string_view text) { (void)inject_text_input(text); },
          [&](const deskmate::protocol::PenInputEvent& pen) {
            std::lock_guard ilock(ch->injector_mutex);
            if (ch->input_target_mode == ch->session->work_mode()) {
              (void)ch->injector->inject_pen(pen);
            }
          });
      if (injected_pointer &&
          touch_mode_atomic_.load(std::memory_order_acquire) !=
              TouchInputMode::NativeTouch) {
        ch->last_mouse_ns.store(now_ns, std::memory_order_release);
      }
      if (!ordered_batch.empty() || !pen_batch.empty()) {
        std::lock_guard lock(mutex_);
        if (ch->capture != nullptr) {
          ch->capture->notify_activity();
        }
      }
    }

    // Route Touch Bar messages (subscribe / actions) and drive collectors.
    if (ch->session != nullptr) {
      auto send_tb = [&ch](deskmate::protocol::ControlOpcode op,
                           std::vector<std::uint8_t> body) {
        ch->session->submit_touch_bar(op, std::move(body));
      };
      const auto tb_batch = ch->session->take_touch_bar_messages();
      TouchBarLinkPolicy tb_policy{};
      tb_policy.allow_input =
          allow_input_.load(std::memory_order_acquire) &&
          ch->input_enabled.load(std::memory_order_acquire);
      tb_policy.allow_clipboard_write =
          clipboard_sync_enabled_.load(std::memory_order_acquire);
      tb_policy.screen_locked =
          screen_locked_.load(std::memory_order_acquire);
      tb_policy.lan_silenced = ch->session->is_lan_silenced();
      for (const auto& tb_msg : tb_batch) {
        touch_bar_.handle_incoming(ch->link_id, tb_msg, send_tb, tb_policy);
      }
      touch_bar_.tick(ch->link_id, send_tb);

      const auto clip_batch = ch->session->take_clipboard_texts();
      if (!clip_batch.empty() &&
          clipboard_sync_enabled_.load(std::memory_order_acquire) &&
          !screen_locked_.load(std::memory_order_acquire) &&
          !ch->session->is_lan_silenced()) {
        for (const auto& clip : clip_batch) {
          if (handle_remote_clipboard_text(clip.text) ==
              ClipboardWriteResult::Failed) {
            append_log("[link " + std::to_string(ch->link_id) +
                       "] 写入远端剪贴板失败，详见 [clipboard] 日志");
          }
        }
      }

      const auto mic_msgs = ch->session->take_mic_control_messages();
      for (const auto& msg : mic_msgs) {
        if ((msg.flags & deskmate::protocol::kMicControlFlagPermissionDenied) != 0) {
          ch->mic_permission_denied.store(true, std::memory_order_release);
          release_mic_ownership_for_link(ch);
          show_clipboard_toast("设备端未授予麦克风权限，请在设备上允许后重试", true);
          append_log("[link " + std::to_string(ch->link_id) + "] 设备端拒绝麦克风权限，已复位开关");
        } else if (msg.command == deskmate::protocol::MicControlCommand::Start) {
          if (ch->session->is_lan_silenced()) {
            continue;
          }
          const std::uint8_t eff_ch =
              (msg.channels >= 1 && msg.channels <= 2)
                  ? msg.channels
                  : deskmate::protocol::kDefaultMicChannels;
          const std::uint32_t eff_rate =
              (msg.sample_rate_hz >= deskmate::protocol::kMinAudioSampleRateHz &&
               msg.sample_rate_hz <= deskmate::protocol::kMaxAudioSampleRateHz)
                  ? msg.sample_rate_hz
                  : deskmate::protocol::kDefaultMicSampleRateHz;
          bool has_driver = false;
          {
            std::lock_guard lock(mutex_);
            has_driver = vbcable_installed_;
          }
          if (!has_driver) {
            refresh_virtual_mic_driver();
            std::lock_guard lock(mutex_);
            has_driver = vbcable_installed_;
          }
          if (!has_driver) {
            ch->mic_enabled.store(false, std::memory_order_release);
            deskmate::protocol::MicControlMessage reply{};
            reply.command = deskmate::protocol::MicControlCommand::StatusReport;
            reply.flags = deskmate::protocol::kMicControlFlagDriverUnavailable;
            reply.channels = eff_ch;
            reply.sample_rate_hz = eff_rate;
            if (!ch->session->send_mic_control(reply)) {
              append_log("[link " + std::to_string(ch->link_id) +
                         "] 发送麦克风驱动不可用状态报告失败");
            }
            append_log("[link " + std::to_string(ch->link_id) +
                       "] 设备端请求开启麦克风，但未检测到 VB-Cable 驱动");
            continue;
          }
          deskmate::protocol::MicControlMessage ack{};
          ack.command = deskmate::protocol::MicControlCommand::StatusReport;
          ack.flags = deskmate::protocol::kMicControlFlagAck;
          ack.channels = eff_ch;
          ack.sample_rate_hz = eff_rate;
          const MicAcquireResult acq =
              acquire_mic_ownership_for_link(ch, ack, true);
          if (acq.skipped_silenced) {
            continue;
          }
          if (acq.preempted != nullptr) {
            {
              std::lock_guard wlock(acq.preempted->wake_mutex);
              acq.preempted->wakeup = true;
            }
            wake_channel(acq.preempted);
            if (acq.preempted_stop_deferred) {
              append_log("[link " + std::to_string(acq.preempted->link_id) +
                         "] 已被抢占并停止本地采集；会话暂未就绪，将在恢复传输后补发停止指令");
            }
          }
          if (!acq.acquired) {
            if (acq.send_failed) {
              append_log("[link " + std::to_string(ch->link_id) +
                         "] 设备端请求开启麦克风，发送 Ack 失败: " +
                         acq.start_error);
              continue;
            }
            deskmate::protocol::MicControlMessage reply{};
            reply.command = deskmate::protocol::MicControlCommand::StatusReport;
            reply.flags = deskmate::protocol::kMicControlFlagDriverUnavailable;
            reply.channels = eff_ch;
            reply.sample_rate_hz = eff_rate;
            if (!ch->session->send_mic_control(reply)) {
              append_log("[link " + std::to_string(ch->link_id) +
                         "] 发送麦克风驱动不可用状态报告失败");
            }
            append_log("[link " + std::to_string(ch->link_id) +
                       "] 设备端请求开启麦克风，启动 VB-Cable 失败: " +
                       acq.start_error);
            continue;
          }
          if (is_mic_owner_current(ch->link_id, acq.generation)) {
            std::string switch_log;
            virtual_mic_.sync_default_input(true, acq.auto_switch_default_input,
                                            &switch_log);
            if (!switch_log.empty()) {
              append_log("[mic] " + switch_log);
            }
            append_log("[link " + std::to_string(ch->link_id) +
                       "] 已接受设备端麦克风热待机 -> " +
                       acq.active_device_name);
          }
        } else if (msg.command == deskmate::protocol::MicControlCommand::Mute) {
          std::lock_guard mic_lock(mic_owner_mutex_);
          ch->mic_muted.store(true, std::memory_order_release);
          ch->mic_rms_level.store(0.0F, std::memory_order_release);
          const std::uint64_t ch_gen =
              ch->mic_owner_gen.load(std::memory_order_acquire);
          if (active_mic_link_id_.load(std::memory_order_acquire) ==
                  ch->link_id &&
              ch_gen == mic_owner_gen_) {
            (void)virtual_mic_.set_owner_muted(ch->link_id, ch_gen, true,
                                               /*clear_ring=*/true);
          }
        } else if (msg.command == deskmate::protocol::MicControlCommand::Unmute) {
          std::lock_guard mic_lock(mic_owner_mutex_);
          ch->mic_muted.store(false, std::memory_order_release);
          const std::uint64_t ch_gen =
              ch->mic_owner_gen.load(std::memory_order_acquire);
          if (active_mic_link_id_.load(std::memory_order_acquire) ==
                  ch->link_id &&
              ch->mic_enabled.load(std::memory_order_acquire) &&
              ch_gen == mic_owner_gen_) {
            (void)virtual_mic_.set_owner_muted(ch->link_id, ch_gen, false,
                                               /*clear_ring=*/false);
          }
        } else if (msg.command == deskmate::protocol::MicControlCommand::Stop) {
          release_mic_ownership_for_link(ch);
        } else if (msg.command ==
                       deskmate::protocol::MicControlCommand::StatusReport &&
                   (msg.flags & deskmate::protocol::kMicControlFlagAck) == 0) {
          release_mic_ownership_for_link(ch);
          append_log("[link " + std::to_string(ch->link_id) +
                     "] 设备端回报麦克风已停止，已复位本地开关");
        }
      }

      if (cur_session_state == deskmate::protocol::SessionState::Streaming &&
          flush_pending_mic_stop_for_channel(ch)) {
        {
          std::lock_guard wlock(ch->wake_mutex);
          ch->wakeup = true;
        }
        signal_channel(ch);
        append_log("[link " + std::to_string(ch->link_id) +
                   "] 已补发挂起的麦克风停止指令");
      }

      const std::uint64_t expected_mic_gen =
          ch->mic_owner_gen.load(std::memory_order_acquire);
      const auto uplink_audio = ch->session->take_uplink_audio_frames();
      if (!uplink_audio.empty()) {
        const bool is_active_mic =
            expected_mic_gen != 0 &&
            ch->mic_enabled.load(std::memory_order_acquire) &&
            active_mic_link_id_.load(std::memory_order_acquire) ==
                ch->link_id &&
            ch->mic_owner_gen.load(std::memory_order_acquire) ==
                expected_mic_gen;
        if (is_active_mic) {
          const bool muted = ch->mic_muted.load(std::memory_order_acquire);
          float latest_rms = ch->mic_rms_level.load(std::memory_order_acquire);
          bool wrote_any = false;
          bool dropped = false;
          for (const auto& frame : uplink_audio) {
            float frame_rms = 0.0F;
            if (!virtual_mic_.write_pcm_s16_if_owner(
                    ch->link_id, expected_mic_gen, frame.frame.data.data(),
                    frame.frame.data.size(), frame.frame.channels, muted,
                    &frame_rms)) {
              dropped = true;
              break;
            }
            wrote_any = true;
            latest_rms =
                muted ? 0.0F : (latest_rms * 0.55F + frame_rms * 0.45F);
          }
          if (wrote_any && !dropped &&
              ch->mic_enabled.load(std::memory_order_acquire) &&
              ch->mic_owner_gen.load(std::memory_order_acquire) ==
                  expected_mic_gen) {
            ch->mic_rms_level.store(
                ch->mic_muted.load(std::memory_order_acquire) ? 0.0F
                                                              : latest_rms,
                std::memory_order_release);
          }
        }
      }

      // T02: Drain SessionReadiness (0x1E) feedback and cache peer protocol caps.
      const auto readiness_batch =
          ch->session->take_session_readiness_messages();
      for (const auto& rmsg : readiness_batch) {
        ch->cached_readiness_stage.store(
            static_cast<std::uint8_t>(rmsg.stage), std::memory_order_relaxed);
        ch->cached_surface_generation.store(rmsg.surface_generation,
                                            std::memory_order_relaxed);
        if ((rmsg.flags & deskmate::protocol::kReadinessFlagLegacyPeer) != 0) {
          ch->cached_peer_is_legacy.store(true, std::memory_order_relaxed);
        }
      }
      if (ch->session->peer_has_capabilities()) {
        const std::uint16_t peer_caps = ch->session->peer_protocol_caps();
        ch->cached_peer_protocol_caps.store(peer_caps,
                                            std::memory_order_relaxed);
        if (!ch->session->peer_supports_readiness_feedback()) {
          ch->cached_peer_is_legacy.store(true, std::memory_order_relaxed);
        }
      }
    }

    // The link reports both device-requested IDRs and its own local recovery
    // requests (after a mid-GOP drop). Both must force a fresh keyframe, or
    // the device keeps decoding P-frames with a broken reference chain.
    const std::uint32_t peer_idr_id = ch->session->take_keyframe_request();
    const bool peer_idr = peer_idr_id != 0U;
    const bool local_idr = ch->session->consume_local_keyframe_request();
    if (peer_idr || local_idr) {
      std::lock_guard lock(mutex_);
      const bool reconf = ch->session->is_reconfiguring();
      const auto neg = reconf ? ch->session->negotiated_profile()
                              : std::optional<deskmate::protocol::StreamProfile>{};
      if (ch->capture != nullptr &&
          (!reconf || (neg.has_value() &&
                       ch->active_capture_pixel_format == neg->pixel_format))) {
        ch->capture->request_keyframe();
      }
    }

    bool momentum_active = false;
    {
      const bool tick_allowed =
          allow_input_.load(std::memory_order_acquire) &&
          ch->input_enabled.load(std::memory_order_acquire) &&
          !ch->session->is_lan_silenced() &&
          !screen_locked_.load(std::memory_order_acquire) &&
          ch->session->input_requested();
      if (tick_allowed && ch->injector != nullptr) {
        std::lock_guard ilock(ch->injector_mutex);
        momentum_active = ch->injector->has_active_momentum() ||
                          ch->injector->has_pending_release();
        if (now >= next_poll_30hz ||
            (momentum_active && now >= next_momentum_120hz)) {
          if (now >= next_poll_30hz) {
            next_poll_30hz = now + std::chrono::milliseconds(33);
          }
          if (momentum_active) {
            next_momentum_120hz = now + std::chrono::milliseconds(8);
          }
          ch->injector->tick();
          momentum_active = ch->injector->has_active_momentum() ||
                            ch->injector->has_pending_release();
        }
      } else if (now >= next_poll_30hz) {
        next_poll_30hz = now + std::chrono::milliseconds(33);
      }
    }

    if (now >= next_metric_tick) {
      next_metric_tick = now + std::chrono::milliseconds(500);
      update_channel_metrics(ch);
      std::string snap_dev;
      std::uintptr_t snap_mon = 0;
      SnapbackRect snap_rect{};
      {
        std::lock_guard lock(mutex_);
        if (ch->owns_virtual_display &&
            ch->capture_work_mode ==
                deskmate::protocol::WorkMode::ExtendedDisplay &&
            ch->capture_active.load(std::memory_order_acquire) &&
            !ch->device_id.empty() && ch->monitor_handle != 0) {
          snap_dev = ch->device_id;
          snap_mon = ch->monitor_handle;
          for (const auto& m : monitors_) {
            if (m.handle == snap_mon) {
              snap_rect = SnapbackRect{m.left, m.top, m.width, m.height};
              break;
            }
          }
        }
      }
      if (!snap_dev.empty() && snap_mon != 0) {
        window_snapback_.request_periodic_sample(snap_dev, snap_mon, snap_rect);
      }
    }

    const bool pending_out = ch->session->has_pending_output();
    const bool write_blocked = ch->session->consume_write_blocked();
    if (write_blocked) {
      std::lock_guard lock(mutex_);
      ch->send_backpressure_active = true;
      ++ch->write_blocked_events;
    }
    // A blocked transport still has data to push, so retry on the short
    // timeout instead of idling a full 5 ms (half a 120 Hz frame).
    const bool retry_soon = pending_out || write_blocked;
    if (!pending_out || write_blocked) {
      std::unique_lock wlock(ch->wake_mutex);
#ifdef _WIN32
      // Consume the pending wake under the lock. A wake that arrived while we
      // were pumping must not be erased by an unconditional ResetEvent, or the
      // worker sleeps a full timeout with a video frame already queued.
      if (ch->wakeup.exchange(false, std::memory_order_acq_rel)) {
        wlock.unlock();
        continue;
      }
      wlock.unlock();
      (void)WaitForSingleObject(
          wait_event, retry_soon ? 1U : (momentum_active ? 4U : 5U));
#else
      const auto wait_ms = retry_soon
                               ? std::chrono::milliseconds(1)
                               : (momentum_active ? std::chrono::milliseconds(4)
                                                  : std::chrono::milliseconds(5));
      ch->wake_cv.wait_for(wlock, wait_ms, [&ch] {
        return ch->stop_requested.load(std::memory_order_acquire) ||
               ch->disconnect_requested.load(std::memory_order_acquire) ||
               ch->wakeup.load(std::memory_order_acquire);
      });
      ch->wakeup.store(false, std::memory_order_release);
#endif
    }
  }

#ifdef _WIN32
  if (mmcs != nullptr) {
    (void)AvRevertMmThreadCharacteristics(mmcs);
  }
  {
    std::lock_guard lock(ch->wake_mutex);
    ch->wake_event = nullptr;
  }
  if (wait_event != nullptr) {
    (void)CloseHandle(wait_event);
  }
#endif
  if (ch->injector != nullptr) {
    std::lock_guard ilock(ch->injector_mutex);
    ch->injector->reset();
  }
  ch->capture_sync.request_stop();
  ch->finished.store(true, std::memory_order_release);
  {
    std::lock_guard dlock(discovery_mutex_);
    discovery_wakeup_ = true;
  }
  discovery_cv_.notify_one();
}

void HostController::update_channel_metrics(
    const std::shared_ptr<LinkChannel>& ch) {
  const auto now = std::chrono::steady_clock::now();
  const auto now_ns = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          now.time_since_epoch())
          .count());
  const auto st = ch->session->stats();
  const auto lan = ch->session->lan_metrics();
  std::vector<std::string> pending_diag;
  StrictWatchdogAction strict_action = StrictWatchdogAction::None;
  std::string watchdog_snap;
  bool trigger_session_stall_restart = false;
  std::string stall_snap;
  {
    std::lock_guard lock(mutex_);
    // Snapshot capture metrics under the same mutex_ that guards publishing and
    // detaching ch->capture so mode switching cannot race with dereference.
    const CaptureMetricSnapshot cap_snap =
        read_capture_metrics_guarded(ch->capture.get());
    const std::uint64_t captured = cap_snap.received_frames;
    const std::uint64_t new_captured = cap_snap.new_captured_frames;
    const std::uint64_t idle_repeat = cap_snap.idle_repeat_frames;
    const std::uint64_t encoded = cap_snap.encoded_frames;
    const std::uint64_t keyframes = cap_snap.keyframes;
    const std::uint64_t mft_congestion = cap_snap.mft_congestion_skips;
    const std::uint64_t usb_congestion = cap_snap.usb_congestion_skips;
    ch->live_is_idle_paced = cap_snap.is_idle_paced;
    if (cap_snap.active && cap_snap.last_encode_ms >= 0.0) {
      ch->live_encode_ms = cap_snap.last_encode_ms;
    } else if (!cap_snap.active) {
      ch->live_encode_ms.reset();
    }
    ch->live_send_queue_depth =
        ch->session != nullptr
            ? std::optional<std::uint32_t>(
                  static_cast<std::uint32_t>(ch->session->pending_video_frames()))
            : std::nullopt;

    // P0/P4/P5: Drain capture diagnostic logs, refresh DXGI availability hint,
    // evaluate P4 strict first-frame watchdog and P5 session stall safeguard.
    if (ch->capture != nullptr) {
      pending_diag = ch->capture->drain_diagnostic_logs();
      const bool not_avail_now =
          ch->capture->gdi_fallback_active() &&
          ch->capture->dupl_not_currently_available();
      const bool prev_not_avail = ch->dupl_not_available_hint_active.exchange(
          not_avail_now, std::memory_order_release);
      if (not_avail_now && ch->capture_error.empty()) {
        ch->capture_error = kDxgiNotAvailableHint;
      } else if (!not_avail_now && prev_not_avail &&
                 ch->capture_error == kDxgiNotAvailableHint) {
        ch->capture_error.clear();
      }
      const bool strict_target =
          ch->owns_virtual_display &&
          ch->capture_work_mode ==
              deskmate::protocol::WorkMode::ExtendedDisplay;
      const bool dup_valid = !ch->capture->duplication_null() &&
                             !ch->capture->gdi_fallback_active();
      const std::uint64_t dupl_lost_now = ch->capture->duplication_lost_count();
      const bool wgc_now = ch->capture->wgc_active();
      strict_action = ch->strict_watchdog.evaluate(
          static_cast<std::int64_t>(now_ns / 1'000'000ULL), strict_target,
          dup_valid, captured, dupl_lost_now, wgc_now);
      if (strict_action != StrictWatchdogAction::None) {
        watchdog_snap = ch->capture->diagnostic_snapshot();
      }
      if (strict_action == StrictWatchdogAction::FailNoPresent) {
        const std::string hint = format_strict_no_present_hint(
            dupl_lost_now, ch->capture->capture_on_non_primary_adapter());
        ch->capture_error = hint;
        ch->last_error = std::string(kStrictVirtualNoPresent) + ": " + hint;
        ch->terminal_override_reason = std::string(kStrictVirtualNoPresent);
      }

      const std::uint64_t last_enc_ns =
          ch->last_encoded_frame_ns.load(std::memory_order_acquire);
      const bool in_streaming =
          ch->session != nullptr &&
          ch->session->state() == deskmate::protocol::SessionState::Streaming &&
          ch->capture_active.load(std::memory_order_acquire);
      if (in_streaming && last_enc_ns > 0 && now_ns > last_enc_ns &&
          (now_ns - last_enc_ns) >= 5'000'000'000ULL) {
        if (ch->session_stall_started_ns == 0) {
          ch->session_stall_started_ns = now_ns;
          ch->session_stall_last_captured = captured;
        } else if (captured > ch->session_stall_last_captured &&
                   ch->session_stall_restarts < 3 &&
                   (ch->session_stall_last_restart_ns == 0 ||
                    (now_ns - ch->session_stall_last_restart_ns) >=
                        10'000'000'000ULL)) {
          ch->session_stall_last_restart_ns = now_ns;
          ch->session_stall_last_captured = captured;
          ++ch->session_stall_restarts;
          stall_snap = ch->capture->diagnostic_snapshot();
          trigger_session_stall_restart = true;
        }
      } else {
        ch->session_stall_started_ns = 0;
        ch->session_stall_last_captured = captured;
      }
    }

    if (ch->session_generation != 0 &&
        ch->session_generation != ch->session->session_generation()) {
      ch->session_generation = ch->session->session_generation();
      ch->cached_readiness_stage.store(0, std::memory_order_relaxed);
      ch->cached_surface_generation.store(0, std::memory_order_relaxed);
      ch->cached_peer_protocol_caps.store(0, std::memory_order_relaxed);
      ch->cached_peer_is_legacy.store(false, std::memory_order_relaxed);
      ch->capture_window.rebase(captured, now_ns);
      ch->encode_window.rebase(encoded, now_ns);
      ch->send_window.rebase(st.frames_sent, now_ns);
      ch->udp_frames_window.rebase(lan.udp_frames_sent, now_ns);
      ch->tcp_frames_written_window.rebase(
          ch->is_lan ? st.scheduler_video_frames_completed : 0U, now_ns);
      ch->usb_submit_accepted_window.rebase(
          ch->is_lan ? 0U : st.scheduler_video_frames_completed, now_ns);
      ch->scheduler_enqueued_window.rebase(st.scheduler_video_frames_enqueued,
                                           now_ns);
      ch->udp_bytes_window.rebase(lan.udp_bytes_sent, now_ns);
      ch->tcp_bytes_window.rebase(ch->is_lan ? st.tx_bytes : 0U, now_ns);
      ch->fec_window.rebase(lan.fec_recovered_frames, now_ns);
      ch->unrecoverable_window.rebase(lan.unrecoverable_frames, now_ns);
      ch->keyframe_window.rebase(keyframes, now_ns);
      ch->idr_reject_window.rebase(st.idr_wait_rejects, now_ns);
      ch->mft_congestion_window.rebase(mft_congestion, now_ns);
      ch->usb_congestion_window.rebase(usb_congestion, now_ns);
      ch->last_write_blocked_count = ch->write_blocked_events;
      ch->send_backpressure_window.rebase(ch->write_blocked_events, now_ns);
      ch->dropped_window.rebase(st.frames_dropped, now_ns);
      ch->reconnect_window.rebase(ch->session->reconnect_count(), now_ns);
      ch->previous_udp_bytes = lan.udp_bytes_sent;
      ch->previous_tcp_bytes = ch->is_lan ? st.tx_bytes : 0U;
      ch->previous_keyframes = keyframes;
      ch->previous_mft_congestion = mft_congestion;
      ch->previous_send_backpressure = ch->write_blocked_events;
      ch->last_mft_congestion = mft_congestion;
      ch->last_metric_captured = captured;
      ch->last_metric_new_captured = new_captured;
      ch->last_metric_idle_repeat = idle_repeat;
      ch->last_metric_encoded = encoded;
    }
    (void)ch->capture_window.observe(captured, now_ns);
    (void)ch->encode_window.observe(encoded, now_ns);
    (void)ch->send_window.observe(st.frames_sent, now_ns);
    (void)ch->udp_frames_window.observe(lan.udp_frames_sent, now_ns);
    (void)ch->tcp_frames_written_window.observe(
        ch->is_lan ? st.scheduler_video_frames_completed : 0U, now_ns);
    (void)ch->usb_submit_accepted_window.observe(
        ch->is_lan ? 0U : st.scheduler_video_frames_completed, now_ns);
    (void)ch->scheduler_enqueued_window.observe(
        st.scheduler_video_frames_enqueued, now_ns);
    (void)ch->udp_bytes_window.observe(lan.udp_bytes_sent, now_ns);
    (void)ch->tcp_bytes_window.observe(ch->is_lan ? st.tx_bytes : 0U, now_ns);
    (void)ch->fec_window.observe(lan.fec_recovered_frames, now_ns);
    (void)ch->unrecoverable_window.observe(lan.unrecoverable_frames, now_ns);
    (void)ch->keyframe_window.observe(keyframes, now_ns);
    (void)ch->idr_reject_window.observe(st.idr_wait_rejects, now_ns);
    (void)ch->mft_congestion_window.observe(mft_congestion, now_ns);
    (void)ch->usb_congestion_window.observe(usb_congestion, now_ns);
    if (ch->write_blocked_events < ch->last_write_blocked_count) {
      ch->last_write_blocked_count = ch->write_blocked_events;
    }
    (void)ch->send_backpressure_window.observe(ch->write_blocked_events, now_ns);
    (void)ch->dropped_window.observe(st.frames_dropped, now_ns);
    ch->last_write_blocked_count = ch->write_blocked_events;
    (void)ch->reconnect_window.observe(ch->session->reconnect_count(), now_ns);
    ch->last_mft_congestion = mft_congestion;
    ch->mft_congestion_active = mft_congestion > ch->previous_mft_congestion;
    ch->previous_mft_congestion = mft_congestion;
    ch->previous_send_backpressure = ch->write_blocked_events;
    ch->send_backpressure_active = false;
    ch->previous_reconnects = ch->session->reconnect_count();
    const double dt =
        std::chrono::duration<double>(now - ch->last_metric_time).count();
    if (dt >= 0.45) {
      const std::uint64_t sent = st.frames_sent;
      const std::uint64_t tx = st.tx_bytes;
      if (ch->capture != nullptr && captured >= ch->last_metric_captured) {
        ch->live_capture_fps = static_cast<int>(
            std::lround(static_cast<double>(captured - ch->last_metric_captured) /
                        dt));
      } else {
        ch->live_capture_fps = 0;
      }
      if (ch->capture != nullptr && new_captured >= ch->last_metric_new_captured) {
        ch->live_capture_new_fps =
            static_cast<double>(new_captured - ch->last_metric_new_captured) / dt;
      } else if (ch->capture == nullptr) {
        ch->live_capture_new_fps.reset();
      }
      if (ch->capture != nullptr && idle_repeat >= ch->last_metric_idle_repeat) {
        ch->live_capture_idle_repeat_fps =
            static_cast<double>(idle_repeat - ch->last_metric_idle_repeat) / dt;
      } else if (ch->capture == nullptr) {
        ch->live_capture_idle_repeat_fps.reset();
      }
      if (ch->capture != nullptr && encoded >= ch->last_metric_encoded) {
        const double enc_fps =
            static_cast<double>(encoded - ch->last_metric_encoded) / dt;
        ch->live_encode_fps = static_cast<int>(std::lround(enc_fps));
        ch->live_encode_fps_opt = enc_fps;
      } else {
        ch->live_encode_fps = 0;
        if (ch->capture == nullptr) {
          ch->live_encode_fps_opt.reset();
        }
      }
      if (ch->capture != nullptr && sent >= ch->last_metric_frames) {
        const double inst_fps =
            static_cast<double>(sent - ch->last_metric_frames) / dt;
        ch->live_send_fps_opt = inst_fps;
        const int smoothed =
            (ch->live_fps > 0 && inst_fps > 0.5)
                ? static_cast<int>(
                      std::lround(0.65 * inst_fps + 0.35 * ch->live_fps))
                : static_cast<int>(std::lround(inst_fps));
        ch->live_fps = smoothed;
      } else {
        ch->live_fps = 0;
        if (ch->capture == nullptr) {
          ch->live_send_fps_opt.reset();
        }
      }
      if (tx >= ch->last_metric_tx_bytes) {
        ch->live_bitrate_mbps =
            static_cast<double>(tx - ch->last_metric_tx_bytes) * 8.0 /
            (dt * 1'000'000.0);
      } else {
        ch->live_bitrate_mbps = 0.0;
      }
      ch->last_metric_time = now;
      ch->last_metric_frames = sent;
      ch->last_metric_tx_bytes = tx;
      ch->last_metric_captured = captured;
      ch->last_metric_new_captured = new_captured;
      ch->last_metric_idle_repeat = idle_repeat;
      ch->last_metric_encoded = encoded;
      if (ch->is_lan && ch->capture != nullptr && ch->session != nullptr) {
        const std::uint32_t raw_target_kbps =
            ch->session->lan_metrics().target_bitrate_kbps;
        if (raw_target_kbps > 0) {
          const auto sq = ch->session->stream_quality();
          const std::string effective_preset =
              ch->performance_preset_override.value_or(
                  global_performance_preset_);
          const auto spec = performance_preset_spec(effective_preset);
          const auto qpreset =
              spec.has_value() ? spec->quality_preset
                               : ch->quality_override.value_or(sq.preset);
          const std::uint32_t user_max_kbps = resolve_user_max_bitrate_kbps(
              qpreset, sq.max_bitrate_mbps,
              ch->session->is_usb_high_speed_or_slower());
          const double weight =
              ch->last_applied_priority_weight > 0.0
                  ? ch->last_applied_priority_weight
                  : 1.0;
          const std::uint32_t weighted_budget_kbps = static_cast<std::uint32_t>(
              std::clamp<std::int64_t>(
                  std::llround(static_cast<double>(raw_target_kbps) * weight),
                  static_cast<std::int64_t>(kMinDynamicBitrateKbps),
                  static_cast<std::int64_t>(kMaxDynamicBitrateKbps)));
          const std::uint32_t target_kbps = compute_constrained_bitrate_kbps(
              BitrateConstraintInput{
                  user_max_kbps,
                  raw_target_kbps,
                  weighted_budget_kbps,
                  kMinDynamicBitrateKbps,
                  kMaxDynamicBitrateKbps,
              });
          const std::uint32_t encoder_applied =
              ch->capture->last_applied_dynamic_bitrate_kbps();
          if (encoder_applied > 0U) {
            ch->last_applied_abr_bitrate_kbps = encoder_applied;
          }
          const std::uint32_t prev_kbps = encoder_applied > 0U
                                              ? encoder_applied
                                              : ch->last_applied_abr_bitrate_kbps;
          const std::uint32_t diff = (target_kbps > prev_kbps)
                                         ? (target_kbps - prev_kbps)
                                         : (prev_kbps - target_kbps);
          if (prev_kbps == 0U || diff >= DynamicBitratePolicy::kMinDeltaKbps) {
            ch->capture->set_dynamic_bitrate_kbps(target_kbps);
          }
        }
      }
    }
  }
  for (const auto& dlog : pending_diag) {
    append_log("[link " + std::to_string(ch->link_id) + "] " + dlog);
  }
  if (strict_action == StrictWatchdogAction::RecoverTopologyAndReopen) {
    append_log("[link " + std::to_string(ch->link_id) +
               "] 严格模式首帧看门狗：启动 2.5s 仍 0 帧，执行 1 次拓扑复核与重开 "
               "activePaths=" +
               summarize_current_active_display_paths() + " " + watchdog_snap);
    ch->strict_watchdog_recover_pending.store(true, std::memory_order_release);
    request_capture_sync(ch, true);
  } else if (strict_action == StrictWatchdogAction::FailNoPresent) {
    append_log("[link " + std::to_string(ch->link_id) +
               "] 严格模式首帧看门狗：恢复后仍无画面，原因=" +
               std::string(kStrictVirtualNoPresent) + " activePaths=" +
               summarize_current_active_display_paths() + " " + watchdog_snap);
    if (ch->session != nullptr) {
      ch->session->request_disconnect();
      {
        std::lock_guard wlock(ch->wake_mutex);
        ch->wakeup = true;
      }
      signal_channel(ch);
    }
  }
  if (trigger_session_stall_restart) {
    append_log("[link " + std::to_string(ch->link_id) +
               "] 会话层停摆兜底：超过 5s 无编码帧且采集仍在推进，触发采集重启 "
               "activePaths=" +
               summarize_current_active_display_paths() + " " + stall_snap);
    ch->capture_force_restart.store(true, std::memory_order_release);
    request_capture_sync(ch, true);
  }
}

}  // namespace deskmate::windows
