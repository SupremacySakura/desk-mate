#include "deskmate/windows/studio_ui.hpp"
#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

void StudioWindowController::update_theme_from_system(bool apply_dwm) {
  const bool sys_dark = detect_windows_dark_theme();
  const OinkThemePalette model = resolve_oink_theme(
      state_.ui_theme_mode, sys_dark, state_.ui_accent_preset,
      state_.ui_accent_custom_hex);
  theme_ = build_theme_palette(model);
  if (apply_dwm) {
    const BOOL dark_attr = theme_.dark ? TRUE : FALSE;
    if (main_hwnd_ != nullptr) {
      DwmSetWindowAttribute(main_hwnd_, kDwmUseImmersiveDarkMode, &dark_attr,
                            sizeof(dark_attr));
    }
    if (popover_hwnd_ != nullptr) {
      DwmSetWindowAttribute(popover_hwnd_, kDwmUseImmersiveDarkMode, &dark_attr,
                            sizeof(dark_attr));
    }
  }
  if (perf_window_ != nullptr) {
    perf_window_->update_theme(theme_);
  }
}

void StudioWindowController::init_fonts() {
  f_mono_9_ = res_.make_format(9.5F, true);
  f_mono_10_ = res_.make_format(10.5F, true);
  f_mono_11_ = res_.make_format(11.5F, true);
  f_mono_11_b_ = res_.make_format(11.5F, true, true);
  f_mono_20_ = res_.make_format(20.0F, true, true);
  f_mono_24_b_ = res_.make_format(24.0F, true, true);
  f_ui_10_ = res_.make_format(10.5F);
  f_ui_10_b_ = res_.make_format(10.5F, false, true);
  f_ui_11_ = res_.make_format(11.5F);
  f_ui_11_b_ = res_.make_format(11.5F, false, true);
  f_ui_12_ = res_.make_format(12.5F);
  f_ui_12_b_ = res_.make_format(12.5F, false, true);
  f_ui_14_b_ = res_.make_format(14.5F, false, true);
  f_ui_20_l_ = res_.make_format(19.0F, false, true);
}

float StudioWindowController::initial_dpi_scale() const {
  HDC hdc = GetDC(nullptr);
  const int dpi = hdc != nullptr ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
  if (hdc != nullptr) {
    ReleaseDC(nullptr, hdc);
  }
  return dpi > 0 ? static_cast<float>(dpi) / 96.0F : 1.0F;
}

float StudioWindowController::dpi_scale(HWND hwnd) const {
  if (hwnd != nullptr) {
    if (const UINT dpi = GetDpiForWindow(hwnd); dpi > 0) {
      return static_cast<float>(dpi) / 96.0F;
    }
  }
  return initial_dpi_scale();
}

void StudioWindowController::cleanup() {
  controller_.set_update_state_changed_callback(nullptr);
  if (clipboard_listener_added_ && main_hwnd_ != nullptr) {
    RemoveClipboardFormatListener(main_hwnd_);
    clipboard_listener_added_ = false;
  }
  if (usb_notify_ != nullptr) {
    UnregisterDeviceNotification(usb_notify_);
    usb_notify_ = nullptr;
  }
  remove_tray_icon();
  if (popup_menu_ != nullptr) {
    popup_menu_->close();
    popup_menu_.reset();
  }
  if (perf_window_ != nullptr) {
    perf_window_->destroy();
    perf_window_.reset();
  }
  if (tray_hicon_ != nullptr) {
    DestroyIcon(tray_hicon_);
    tray_hicon_ = nullptr;
  }
  if (app_icon_big_ != nullptr) {
    DestroyIcon(app_icon_big_);
    app_icon_big_ = nullptr;
  }
  if (app_icon_small_ != nullptr) {
    DestroyIcon(app_icon_small_);
    app_icon_small_ = nullptr;
  }
  if (popover_hwnd_ != nullptr) {
    DestroyWindow(popover_hwnd_);
    popover_hwnd_ = nullptr;
  }
  if (main_hwnd_ != nullptr) {
    WTSUnRegisterSessionNotification(main_hwnd_);
    DestroyWindow(main_hwnd_);
    main_hwnd_ = nullptr;
  }
  main_rt_.Reset();
  main_brush_.Reset();
  pop_rt_.Reset();
  pop_brush_.Reset();
}

void StudioWindowController::install_tray_icon() {
  if (main_hwnd_ == nullptr || tray_added_) {
    return;
  }
  tray_hicon_ = create_tray_hicon(false, false);
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = main_hwnd_;
  nid.uID = 1;
  nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  nid.uCallbackMessage = kMsgTrayIcon;
  nid.hIcon = tray_hicon_;
  wcsncpy(nid.szTip, L"桌伴副屏 · DeskMate", ARRAYSIZE(nid.szTip) - 1);
  if (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE) {
    tray_added_ = true;
  }
}

void StudioWindowController::update_tray_icon() {
  if (!tray_added_ || main_hwnd_ == nullptr) {
    return;
  }
  bool streaming = false;
  for (const auto& s : state_.active_sessions) {
    if (s.streaming) {
      streaming = true;
      break;
    }
  }
  const auto& u = state_.update;
  const bool update_available =
      (u.phase == UpdatePhase::Available && !u.is_skipped &&
       !u.available_version.empty());
  const std::string update_ver = update_available ? u.available_version : "";
  const bool emit_balloon =
      should_emit_update_notification(u, u.last_notified_version);

  if (!emit_balloon && state_.linked == last_tray_linked_ &&
      streaming == last_tray_streaming_ &&
      update_available == last_tray_update_available_ &&
      update_ver == last_tray_update_version_) {
    return;
  }
  last_tray_linked_ = state_.linked;
  last_tray_streaming_ = streaming;
  last_tray_update_available_ = update_available;
  last_tray_update_version_ = update_ver;

  HICON next_icon =
      create_tray_hicon(state_.linked, streaming, update_available);
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = main_hwnd_;
  nid.uID = 1;
  nid.uFlags = NIF_ICON | NIF_TIP;
  nid.hIcon = next_icon;
  const std::wstring tip =
      update_available
          ? utf8_to_wide("桌伴副屏 · 发现新版本 v" + update_ver)
          : utf8_to_wide("桌伴副屏 · " + state_.badge);
  wcsncpy(nid.szTip, tip.c_str(), ARRAYSIZE(nid.szTip) - 1);

  if (emit_balloon) {
    nid.uFlags |= NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    const std::wstring title = L"桌伴副屏 · 发现新版本";
    const std::wstring info = utf8_to_wide(
        "发现新版本 v" + u.available_version + "，点击查看详情并支持原地安全更新。");
    wcsncpy(nid.szInfoTitle, title.c_str(), ARRAYSIZE(nid.szInfoTitle) - 1);
    wcsncpy(nid.szInfo, info.c_str(), ARRAYSIZE(nid.szInfo) - 1);
  }

  Shell_NotifyIconW(NIM_MODIFY, &nid);
  if (tray_hicon_ != nullptr) {
    DestroyIcon(tray_hicon_);
  }
  tray_hicon_ = next_icon;

  if (emit_balloon) {
    controller_.mark_update_notified(u.available_version);
    state_.update.last_notified_version = u.available_version;
  }
}

void StudioWindowController::remove_tray_icon() {
  if (!tray_added_ || main_hwnd_ == nullptr) {
    return;
  }
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = main_hwnd_;
  nid.uID = 1;
  Shell_NotifyIconW(NIM_DELETE, &nid);
  tray_added_ = false;
}

void StudioWindowController::show_main_window() {
  if (main_hwnd_ == nullptr) {
    return;
  }
  if (IsIconic(main_hwnd_)) {
    ShowWindow(main_hwnd_, SW_RESTORE);
  } else {
    ShowWindow(main_hwnd_, SW_SHOW);
  }
  SetForegroundWindow(main_hwnd_);
  controller_.notify_window_shown();
  update_refresh_timer();
  refresh_now();
}

void StudioWindowController::open_update_settings() {
  deactivate_all_inputs();
  settings_search_input_.set_text_silent("");
  root_mode_ = RootMode::Settings;
  settings_section_ = SettingsSectionId::System;
  pending_scroll_to_update_ = true;
  show_main_window();
}

void StudioWindowController::toggle_perf_window() {
  if (perf_window_ == nullptr) {
    perf_window_ = std::make_unique<StudioPerfWindow>(controller_, res_);
  }
  perf_window_->toggle(main_hwnd_, theme_);
  if (main_hwnd_ != nullptr) {
    InvalidateRect(main_hwnd_, nullptr, FALSE);
  }
}

void StudioWindowController::update_refresh_timer() {
  if (main_hwnd_ == nullptr) {
    return;
  }
  const bool visible =
      (IsWindowVisible(main_hwnd_) != FALSE && !IsIconic(main_hwnd_)) ||
      (popover_hwnd_ != nullptr && IsWindowVisible(popover_hwnd_) != FALSE);
  SetTimer(main_hwnd_, kTimerRefreshId, visible ? 250 : 1200, nullptr);
}

void StudioWindowController::show_tray_context_menu() {
  if (popup_menu_ == nullptr) {
    popup_menu_ = std::make_unique<StudioPopupMenu>(res_);
  }
  POINT pt{};
  GetCursorPos(&pt);
  std::vector<PopupMenuItem> items;
  if (state_.update.phase == UpdatePhase::Available &&
      !state_.update.is_skipped &&
      !state_.update.available_version.empty()) {
    items.push_back(PopupMenuItem{
        PopupMenuItem::Kind::Action,
        "发现新版本 v" + state_.update.available_version + " · 立即更新",
        {},
        false,
        false,
        true,
        {},
        [this]() {
          open_update_settings();
          controller_.install_available_update();
          refresh_now();
        },
        "update",
    });
    items.push_back(PopupMenuItem{PopupMenuItem::Kind::Separator});
  }
  items.push_back(PopupMenuItem{
      PopupMenuItem::Kind::Action,
      "打开主窗口",
      {},
      false,
      false,
      true,
      {},
      [this]() { show_main_window(); },
  });
  const bool perf_open = perf_window_ != nullptr && perf_window_->is_visible();
  items.push_back(PopupMenuItem{
      PopupMenuItem::Kind::Action,
      perf_open ? "隐藏性能监测窗" : "弹出性能监测窗",
      {},
      perf_open,
      false,
      true,
      {},
      [this]() { toggle_perf_window(); },
      "pulse",
  });
  items.push_back(PopupMenuItem{
      PopupMenuItem::Kind::Action,
      state_.service_running ? "停止后台服务" : "启动后台服务",
      {},
      false,
      false,
      true,
      {},
      [this]() {
        controller_.set_service_running(!state_.service_running);
        refresh_now();
      },
      "power",
  });
  items.push_back(PopupMenuItem{
      PopupMenuItem::Kind::Action,
      "复制完整诊断",
      {},
      false,
      false,
      true,
      {},
      [this]() { copy_diagnostic(); },
  });
  items.push_back(PopupMenuItem{PopupMenuItem::Kind::Separator});
  items.push_back(PopupMenuItem{
      PopupMenuItem::Kind::Action,
      "退出桌伴副屏",
      {},
      false,
      true,
      true,
      {},
      [this]() { request_quit(); },
  });
  popup_menu_->show(main_hwnd_, pt.x, pt.y, 200.0F, theme_, std::move(items),
                    f_ui_11_.Get(), f_ui_11_b_.Get(), f_ui_12_.Get(),
                    f_ui_12_b_.Get(), f_mono_10_.Get());
}

void StudioWindowController::show_touch_mode_menu(HWND anchor_hwnd, float dip_x,
                                                  float dip_y) {
  if (popup_menu_ == nullptr) {
    popup_menu_ = std::make_unique<StudioPopupMenu>(res_);
  }
  const float scale = dpi_scale(anchor_hwnd);
  POINT pt{static_cast<LONG>(std::lround(dip_x * scale)),
           static_cast<LONG>(std::lround(dip_y * scale))};
  ClientToScreen(anchor_hwnd, &pt);

  const std::pair<TouchInputMode, std::string> modes[] = {
      {TouchInputMode::CompatibleGestures, "兼容触控与手势"},
      {TouchInputMode::NativeTouch, "原生多点触控"},
      {TouchInputMode::VirtualTrackpad, "触控板模式"},
      {TouchInputMode::GameTouch, "触屏游戏模式"},
  };
  std::vector<PopupMenuItem> items;
  for (const auto& [m, label] : modes) {
    items.push_back(PopupMenuItem{
        PopupMenuItem::Kind::Action,
        label,
        {},
        state_.touch_input_mode == m,
        false,
        true,
        {},
        [this, m]() {
          controller_.set_touch_input_mode(m);
          refresh_now();
        },
    });
  }
  popup_menu_->show(anchor_hwnd, pt.x, pt.y, 210.0F, theme_, std::move(items),
                    f_ui_11_.Get(), f_ui_11_b_.Get(), f_ui_12_.Get(),
                    f_ui_12_b_.Get(), f_mono_10_.Get());
}

void StudioWindowController::show_multi_finger_menu(HWND anchor_hwnd,
                                                    float dip_x, float dip_y) {
  if (popup_menu_ == nullptr) {
    popup_menu_ = std::make_unique<StudioPopupMenu>(res_);
  }
  const float scale = dpi_scale(anchor_hwnd);
  POINT pt{static_cast<LONG>(std::lround(dip_x * scale)),
           static_cast<LONG>(std::lround(dip_y * scale))};
  ClientToScreen(anchor_hwnd, &pt);

  const MultiFingerGestureMode modes[] = {
      MultiFingerGestureMode::ThreeOrFourFingers,
      MultiFingerGestureMode::ThreeFingers,
      MultiFingerGestureMode::FourFingers,
  };
  std::vector<PopupMenuItem> items;
  for (const auto m : modes) {
    items.push_back(PopupMenuItem{
        PopupMenuItem::Kind::Action,
        multi_finger_gesture_mode_label(m),
        {},
        state_.multi_finger_gesture_mode == m,
        false,
        true,
        {},
        [this, m]() {
          controller_.set_multi_finger_gesture_mode(m);
          refresh_now();
        },
    });
  }
  popup_menu_->show(anchor_hwnd, pt.x, pt.y, 200.0F, theme_, std::move(items),
                    f_ui_11_.Get(), f_ui_11_b_.Get(), f_ui_12_.Get(),
                    f_ui_12_b_.Get(), f_mono_10_.Get());
}

DeviceMenuState StudioWindowController::build_device_menu_state(
    const std::string& device_id, std::uint64_t link_id) const {
  DeviceMenuState dm;
  dm.device_id = device_id;
  dm.active_link_id = link_id;
  dm.channel_badge = "离线";

  for (const auto& pd : state_.paired_devices) {
    if (pd.id == device_id) {
      dm.display_name = pd.display_name();
      dm.platform = pd.resolved_platform();
      dm.allowed = pd.allowed;
      dm.manual_connect_only = pd.manual_connect_only;
      dm.preferred_position = pd.preferred_position;
      dm.scale_preset = pd.scale_preset;
      dm.scale_percent = pd.scale_percent;
      dm.mirror_source_device_name = pd.mirror_source_device_name;
      break;
    }
  }
  for (const auto& sv : state_.active_sessions) {
    if ((link_id != 0 && sv.link_id == link_id) ||
        (!device_id.empty() && sv.device_id == device_id)) {
      dm.active_link_id = sv.link_id;
      dm.device_id = sv.device_id;
      dm.display_name = sv.device_name;
      if (sv.platform != deskmate::protocol::ClientPlatform::Unknown) {
        dm.platform = sv.platform;
      }
      if (sv.is_lan && sv.lan_rtt_us > 0) {
        const int rtt_ms = static_cast<int>(
            std::lround(static_cast<double>(sv.lan_rtt_us) / 1000.0));
        dm.channel_badge = std::to_string(std::max(1, rtt_ms)) + "ms";
      } else {
        dm.channel_badge = sv.transport_label;
      }
      dm.preferred_position = sv.position;
      dm.work_mode = sv.work_mode;
      dm.scale_preset = sv.scale_preset;
      dm.scale_percent = sv.scale_percent;
      dm.current_dpi_scale_percent = sv.current_dpi_scale_percent;
      dm.available_dpi_scale_percents = sv.available_dpi_scale_percents;
      dm.mirror_source_device_name = sv.mirror_source_device_name;
      dm.quality_preset = sv.quality_preset;
      dm.max_bitrate_mbps = sv.max_bitrate_mbps;
      break;
    }
  }
  dm.audio_routed =
      !dm.device_id.empty() &&
      state_.audio_target_device_ids.count(dm.device_id) != 0;
  dm.can_reconnect =
      dm.active_link_id == 0 &&
      (state_.manually_disconnected_device_ids.count(dm.device_id) != 0 ||
       state_.passively_disconnected_device_ids.count(dm.device_id) != 0 ||
       state_.online_device_ids.count(dm.device_id) != 0);
  if (dm.display_name.empty()) {
    dm.display_name = dm.device_id;
  }
  return dm;
}

void StudioWindowController::show_device_context_menu(const DeviceMenuState& dm,
                                                      float dip_x,
                                                      float dip_y) {
  if (popup_menu_ == nullptr) {
    popup_menu_ = std::make_unique<StudioPopupMenu>(res_);
  }
  const float scale = dpi_scale(main_hwnd_);
  POINT pt{static_cast<LONG>(std::lround(dip_x * scale)),
           static_cast<LONG>(std::lround(dip_y * scale))};
  ClientToScreen(main_hwnd_, &pt);

  const std::uint64_t lid = dm.active_link_id;
  const std::string did = dm.device_id;

  std::vector<PopupMenuItem> items;
  {
    PopupMenuItem hdr;
    hdr.kind = PopupMenuItem::Kind::Header;
    hdr.label = dm.display_name;
    hdr.badge_or_hint = dm.channel_badge;
    hdr.header_platform = dm.platform;
    hdr.header_active = (lid != 0);
    items.push_back(std::move(hdr));
  }
  items.push_back(PopupMenuItem{PopupMenuItem::Kind::Separator});

  if (lid != 0) {
    // Mode segmenter: 扩展 | 镜像 | 键鼠 | 数位板
    items.push_back(PopupMenuItem{
        PopupMenuItem::Kind::Segmented,
        "显示模式",
        {},
        false,
        false,
        false,
        {
            {"扩展", dm.work_mode == deskmate::protocol::WorkMode::ExtendedDisplay,
             [this, lid]() {
               controller_.set_link_work_mode(
                   lid, deskmate::protocol::WorkMode::ExtendedDisplay);
               refresh_now();
             }},
            {"镜像", dm.work_mode == deskmate::protocol::WorkMode::MirrorDisplay,
             [this, lid]() {
               controller_.set_link_work_mode(
                   lid, deskmate::protocol::WorkMode::MirrorDisplay);
               refresh_now();
             }},
            {"键鼠", dm.work_mode == deskmate::protocol::WorkMode::KeyboardTrackpad,
             [this, lid]() {
               controller_.set_link_work_mode(
                   lid, deskmate::protocol::WorkMode::KeyboardTrackpad);
               refresh_now();
             }},
            {"数位板", dm.work_mode == deskmate::protocol::WorkMode::DrawingTablet,
             [this, lid]() {
               controller_.set_link_work_mode(
                   lid, deskmate::protocol::WorkMode::DrawingTablet);
               refresh_now();
             }},
        },
    });

    // Position segmenter: 左 | 右 | 上 | 下
    const DisplayPosition cur_pos =
        dm.preferred_position.value_or(state_.position);
    items.push_back(PopupMenuItem{
        PopupMenuItem::Kind::Segmented,
        "方位",
        {},
        false,
        false,
        false,
        {
            {"左", cur_pos == DisplayPosition::Left,
             [this, lid]() {
               controller_.set_link_position(lid, DisplayPosition::Left);
               refresh_now();
             }},
            {"右", cur_pos == DisplayPosition::Right,
             [this, lid]() {
               controller_.set_link_position(lid, DisplayPosition::Right);
               refresh_now();
             }},
            {"上", cur_pos == DisplayPosition::Top,
             [this, lid]() {
               controller_.set_link_position(lid, DisplayPosition::Top);
               refresh_now();
             }},
            {"下", cur_pos == DisplayPosition::Bottom,
             [this, lid]() {
               controller_.set_link_position(lid, DisplayPosition::Bottom);
               refresh_now();
             }},
        },
    });

    // Audio segmenter: 本地 | 副屏
    items.push_back(PopupMenuItem{
        PopupMenuItem::Kind::Segmented,
        "音频",
        {},
        false,
        false,
        false,
        {
            {"本地", !dm.audio_routed,
             [this, did]() {
               controller_.set_audio_device_enabled(did, false);
               refresh_now();
             }},
            {"副屏", dm.audio_routed,
             [this, did]() {
               controller_.set_audio_device_enabled(did, true);
               refresh_now();
             }},
        },
    });

    // Quality segmenter: 标准 | 文字
    items.push_back(PopupMenuItem{
        PopupMenuItem::Kind::Segmented,
        "画质",
        {},
        false,
        false,
        false,
        {
            {"标准",
             dm.quality_preset == deskmate::protocol::StreamQualityPreset::Standard,
             [this, lid]() {
               controller_.set_link_quality_preset(
                   lid, deskmate::protocol::StreamQualityPreset::Standard);
               refresh_now();
             }},
            {"文字",
             dm.quality_preset == deskmate::protocol::StreamQualityPreset::TextSharp,
             [this, lid]() {
               controller_.set_link_quality_preset(
                   lid, deskmate::protocol::StreamQualityPreset::TextSharp);
               refresh_now();
             }},
        },
    });

    if (dm.work_mode == deskmate::protocol::WorkMode::ExtendedDisplay) {
      items.push_back(PopupMenuItem{
          PopupMenuItem::Kind::Segmented,
          "缩放",
          {},
          false,
          false,
          false,
          {
              {"自动", dm.scale_percent == 0,
               [this, lid]() {
                 controller_.set_link_scale_percent(lid, 0);
                 refresh_now();
               }},
              {"100%", dm.scale_percent == 100,
               [this, lid]() {
                 controller_.set_link_scale_percent(lid, 100);
                 refresh_now();
               }},
              {"125%", dm.scale_percent == 125,
               [this, lid]() {
                 controller_.set_link_scale_percent(lid, 125);
                 refresh_now();
               }},
              {"150%", dm.scale_percent == 150,
               [this, lid]() {
                 controller_.set_link_scale_percent(lid, 150);
                 refresh_now();
               }},
          },
      });
    } else if (dm.work_mode == deskmate::protocol::WorkMode::MirrorDisplay &&
               state_.physical_displays.size() > 1) {
      std::vector<PopupSegmentOption> srcs;
      for (std::size_t i = 0;
           i < std::min<std::size_t>(3, state_.physical_displays.size()); ++i) {
        const auto& pd = state_.physical_displays[i];
        const bool sel = (dm.mirror_source_device_name == pd.name) ||
                         (dm.mirror_source_device_name.empty() && pd.primary);
        const std::string name_copy = pd.name;
        srcs.push_back(PopupSegmentOption{
            pd.primary ? "主屏" : ("屏 " + std::to_string(i + 1)),
            sel,
            [this, lid, name_copy]() {
              controller_.set_link_mirror_source(lid, name_copy);
              refresh_now();
            },
        });
      }
      items.push_back(PopupMenuItem{
          PopupMenuItem::Kind::Segmented,
          "镜像源",
          {},
          false,
          false,
          false,
          std::move(srcs),
      });
    }

    items.push_back(PopupMenuItem{PopupMenuItem::Kind::Separator});
  }

  items.push_back(PopupMenuItem{
      PopupMenuItem::Kind::Action,
      "独立性能监测窗",
      (perf_window_ != nullptr && perf_window_->is_visible()) ? "已开启" : "",
      false,
      false,
      true,
      {},
      [this]() { toggle_perf_window(); },
      "pulse",
  });

  if (!did.empty()) {
    const std::string name_init = dm.display_name;
    items.push_back(PopupMenuItem{
        PopupMenuItem::Kind::Action,
        "重命名",
        {},
        false,
        false,
        true,
        {},
        [this, did, name_init]() { begin_rename(did, name_init); },
        "edit",
    });
  }

  if (lid != 0) {
    items.push_back(PopupMenuItem{
        PopupMenuItem::Kind::Action,
        "断开连接",
        {},
        false,
        false,
        true,
        {},
        [this, lid]() {
          controller_.disconnect_link(lid);
          refresh_now();
        },
        "bolt_slash",
    });
  } else if (dm.can_reconnect && !did.empty()) {
    items.push_back(PopupMenuItem{
        PopupMenuItem::Kind::Action,
        "重新连接",
        {},
        false,
        false,
        true,
        {},
        [this, did]() {
          controller_.reconnect_device(did);
          refresh_now();
        },
        "reconnect",
    });
  }

  if (!did.empty()) {
    const bool currently_allowed = dm.allowed;
    items.push_back(PopupMenuItem{
        PopupMenuItem::Kind::Action,
        currently_allowed ? "屏蔽此设备" : "允许此设备",
        {},
        false,
        false,
        true,
        {},
        [this, did, currently_allowed]() {
          controller_.set_device_allowed(did, !currently_allowed);
          refresh_now();
        },
        currently_allowed ? "nosign" : "check_circle",
    });
    items.push_back(PopupMenuItem{
        PopupMenuItem::Kind::Action,
        "移除记录",
        {},
        false,
        true,
        true,
        {},
        [this, did]() {
          controller_.remove_device(did);
          refresh_now();
        },
        "trash",
    });
  }

  popup_menu_->show(main_hwnd_, pt.x, pt.y, 224.0F, theme_, std::move(items),
                    f_ui_11_.Get(), f_ui_11_b_.Get(), f_ui_12_.Get(),
                    f_ui_12_b_.Get(), f_mono_10_.Get());
}

void StudioWindowController::deactivate_all_inputs(D2DTextInput* except) {
  if (&rename_input_ != except && rename_input_.active) {
    commit_rename();
  }
  if (&settings_search_input_ != except && settings_search_input_.active) {
    settings_search_input_.active = false;
  }
  if (&custom_hex_input_ != except && custom_hex_input_.active) {
    custom_hex_input_.commit();
  }
  if (&mirror_input_ != except && mirror_input_.active) {
    mirror_input_.commit();
  }
}

D2DTextInput* StudioWindowController::active_text_input() {
  if (rename_input_.active) return &rename_input_;
  if (settings_search_input_.active) return &settings_search_input_;
  if (custom_hex_input_.active) return &custom_hex_input_;
  if (mirror_input_.active) return &mirror_input_;
  return nullptr;
}

void StudioWindowController::reset_caret_blink() {
  if (auto* inp = active_text_input(); inp != nullptr) {
    inp->caret_visible = true;
    if (main_hwnd_ != nullptr) {
      SetTimer(main_hwnd_, kTimerCaretId, 530, nullptr);
    }
  } else if (main_hwnd_ != nullptr) {
    KillTimer(main_hwnd_, kTimerCaretId);
  }
}

void StudioWindowController::begin_rename(const std::string& id,
                                          const std::string& initial) {
  deactivate_all_inputs(&rename_input_);
  renaming_device_id_ = id;
  if (sidebar_collapsed_) {
    sidebar_collapsed_ = false;
    controller_.set_ui_sidebar_collapsed(false);
  }
  rename_input_.on_commit = [this](const std::string& val) {
    if (!renaming_device_id_.empty()) {
      controller_.rename_device(renaming_device_id_, val);
    }
    renaming_device_id_.clear();
    refresh_now();
  };
  rename_input_.on_cancel = [this]() {
    renaming_device_id_.clear();
    if (main_hwnd_ != nullptr) {
      InvalidateRect(main_hwnd_, nullptr, FALSE);
    }
  };
  rename_input_.begin(initial, true);
  reset_caret_blink();
  if (main_hwnd_ != nullptr) {
    SetFocus(main_hwnd_);
    InvalidateRect(main_hwnd_, nullptr, FALSE);
  }
}

void StudioWindowController::commit_rename() {
  if (rename_input_.active) {
    rename_input_.commit();
  }
  renaming_device_id_.clear();
  reset_caret_blink();
}

void StudioWindowController::cancel_rename() {
  if (rename_input_.active) {
    rename_input_.cancel();
  }
  renaming_device_id_.clear();
  reset_caret_blink();
}

void StudioWindowController::reset_topology_interaction() {
  cancel_topology_interaction(topo_interaction_);
}

void StudioWindowController::copy_diagnostic() {
  copy_to_clipboard(main_hwnd_, controller_.diagnostic_text());
  copied_feedback_ = true;
  if (main_hwnd_ != nullptr) {
    SetTimer(main_hwnd_, kTimerCopyResetId, 1800, nullptr);
    InvalidateRect(main_hwnd_, nullptr, FALSE);
  }
}

void StudioWindowController::handle_clipboard_update() {
  if (!controller_.should_capture_local_clipboard()) {
    return;
  }
  const std::wstring wide = read_clipboard_text(main_hwnd_);
  if (wide.empty()) {
    return;
  }
  const std::string utf8 = wide_to_utf8(wide);
  if (utf8.size() > deskmate::protocol::kClipboardMaxUtf8Bytes) {
    controller_.notify_clipboard_too_large();
    return;
  }
  controller_.on_local_clipboard_text(utf8);
}

void StudioWindowController::sync_clipboard_toast_state() {
  if (state_.clipboard_toast_seq != 0 &&
      state_.clipboard_toast_seq != last_clipboard_toast_seq_) {
    last_clipboard_toast_seq_ = state_.clipboard_toast_seq;
    active_clipboard_toast_text_ = state_.clipboard_toast_text;
    active_clipboard_toast_warning_ = state_.clipboard_toast_warning;
    if (main_hwnd_ != nullptr) {
      SetTimer(main_hwnd_, kTimerClipboardToastId, 2600, nullptr);
    }
  }
}

void StudioWindowController::draw_clipboard_toast(const RenderTarget& t,
                                                  float win_w, float win_h) {
  if (active_clipboard_toast_text_.empty()) {
    return;
  }
  const auto sz = res_.measure(active_clipboard_toast_text_, f_ui_11_b_.Get());
  const float w = std::min(win_w - 48.0F, sz.width + 32.0F);
  const float h = 32.0F;
  const float x = (win_w - w) * 0.5F;
  const float y = win_h - h - 18.0F;
  const D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + h);
  t.fill_round(r, 16.0F,
               active_clipboard_toast_warning_ ? theme_.warning_wash : theme_.inv);
  t.stroke_round(r, 16.0F,
                 active_clipboard_toast_warning_ ? theme_.warning_border : theme_.line,
                 1.0F);
  t.draw_text(active_clipboard_toast_text_, r, f_ui_11_b_.Get(),
              active_clipboard_toast_warning_ ? theme_.warning : theme_.on_inv,
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
              true);
}

void StudioWindowController::refresh_now() {
  state_ = controller_.snapshot_ui_state();
  sidebar_collapsed_ = state_.ui_sidebar_collapsed;
  update_theme_from_system(true);
  update_tray_icon();
  sync_clipboard_toast_state();
  if (perf_window_ != nullptr) {
    perf_window_->sync_preferences(state_.perf_window_pinned,
                                   state_.perf_window_compact,
                                   state_.perf_window_details_expanded);
  }
  if (!custom_hex_input_.active) {
    custom_hex_input_.set_text_silent(state_.ui_accent_custom_hex);
  }
  if (!mirror_input_.active) {
    mirror_input_.set_text_silent(state_.update.mirror_prefix);
  }
  if (should_quit_for_restart(state_.update.restart_requested,
                              state_.elevated_restart_requested, quitting_)) {
    request_quit();
    return;
  }
  if (main_hwnd_ != nullptr && IsWindowVisible(main_hwnd_) != FALSE) {
    InvalidateRect(main_hwnd_, nullptr, FALSE);
  }
  if (popover_hwnd_ != nullptr && IsWindowVisible(popover_hwnd_) != FALSE) {
    InvalidateRect(popover_hwnd_, nullptr, FALSE);
  }
}

void StudioWindowController::request_quit() {
  if (quitting_) {
    return;
  }
  quitting_ = true;
  if (popup_menu_ != nullptr) {
    popup_menu_->close();
  }
  if (perf_window_ != nullptr) {
    perf_window_->destroy();
  }
  PostQuitMessage(0);
}

bool StudioWindowController::ensure_main_rt() {
  if (main_hwnd_ == nullptr || res_.d2d_factory_ == nullptr) {
    return false;
  }
  RECT rc{};
  GetClientRect(main_hwnd_, &rc);
  const UINT32 w = static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left));
  const UINT32 h = static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top));
  if (main_rt_ == nullptr) {
    D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties();
    const float dpi = dpi_scale(main_hwnd_) * 96.0F;
    rtp.dpiX = dpi;
    rtp.dpiY = dpi;
    D2D1_HWND_RENDER_TARGET_PROPERTIES hrtp =
        D2D1::HwndRenderTargetProperties(main_hwnd_, D2D1::SizeU(w, h));
    if (FAILED(res_.d2d_factory_->CreateHwndRenderTarget(
            rtp, hrtp, main_rt_.GetAddressOf()))) {
      return false;
    }
    main_rt_->CreateSolidColorBrush(theme_.text, main_brush_.GetAddressOf());
  } else {
    main_rt_->Resize(D2D1::SizeU(w, h));
  }
  return main_rt_ != nullptr && main_brush_ != nullptr;
}

bool StudioWindowController::ensure_pop_rt() {
  if (popover_hwnd_ == nullptr || res_.d2d_factory_ == nullptr) {
    return false;
  }
  RECT rc{};
  GetClientRect(popover_hwnd_, &rc);
  const UINT32 w = static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left));
  const UINT32 h = static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top));
  if (pop_rt_ == nullptr) {
    D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties();
    const float dpi = dpi_scale(popover_hwnd_) * 96.0F;
    rtp.dpiX = dpi;
    rtp.dpiY = dpi;
    D2D1_HWND_RENDER_TARGET_PROPERTIES hrtp =
        D2D1::HwndRenderTargetProperties(popover_hwnd_, D2D1::SizeU(w, h));
    if (FAILED(res_.d2d_factory_->CreateHwndRenderTarget(
            rtp, hrtp, pop_rt_.GetAddressOf()))) {
      return false;
    }
    pop_rt_->CreateSolidColorBrush(theme_.text, pop_brush_.GetAddressOf());
  } else {
    pop_rt_->Resize(D2D1::SizeU(w, h));
  }
  return pop_rt_ != nullptr && pop_brush_ != nullptr;
}

void StudioWindowController::draw_custom_header(const RenderTarget& t,
                                                float win_w) {
  header_interactive_rects_.clear();
  const auto& p = *t.theme;
  const float cy = kHeaderHeight * 0.5F;

  t.fill_rect(D2D1::RectF(0.0F, 0.0F, win_w, kHeaderHeight), p.surface);

  // Left: sidebar.left + OinkBrandLogo + 桌伴副屏 (Home), or < 返回 + Title (Add/Settings)
  float lx = 12.0F;
  if (root_mode_ == RootMode::Home) {
    const D2D1_RECT_F left_btn =
        D2D1::RectF(lx, cy - 15.0F, lx + 30.0F, cy + 15.0F);
    header_interactive_rects_.push_back(left_btn);
    if (t.is_hovered(left_btn)) {
      t.fill_round(left_btn, 8.0F, p.hover);
    }
    draw_quiet_glyph(t, "sidebar_left", (left_btn.left + left_btn.right) * 0.5F,
                     cy, 15.0F, p.text_2);
    t.add_hit(left_btn, [this]() {
      sidebar_collapsed_ = !sidebar_collapsed_;
      controller_.set_ui_sidebar_collapsed(sidebar_collapsed_);
      refresh_now();
    });
    lx += 38.0F;
    draw_oink_brand_logo(t, lx, cy - 8.5F, 17.0F);
    lx += 24.0F;
    t.draw_text("桌伴副屏", D2D1::RectF(lx, 0.0F, lx + 140.0F, kHeaderHeight),
                f_ui_14_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  } else {
    const D2D1_RECT_F back_btn =
        D2D1::RectF(lx, cy - 14.0F, lx + 62.0F, cy + 14.0F);
    header_interactive_rects_.push_back(back_btn);
    if (t.is_hovered(back_btn)) {
      t.fill_round(back_btn, 8.0F, p.hover);
    }
    draw_quiet_glyph(t, "chevron_left", back_btn.left + 12.0F, cy, 13.0F,
                     p.text_2);
    t.draw_text("返回",
                D2D1::RectF(back_btn.left + 21.0F, back_btn.top,
                            back_btn.right - 4.0F, back_btn.bottom),
                f_ui_12_b_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    t.add_hit(back_btn, [this]() {
      deactivate_all_inputs();
      root_mode_ = RootMode::Home;
      right_scroll_y_ = 0.0F;
      sidebar_scroll_y_ = 0.0F;
      InvalidateRect(main_hwnd_, nullptr, FALSE);
    });
    lx += 70.0F;
    t.line(lx, cy - 8.0F, lx, cy + 8.0F, p.line, 1.0F);
    lx += 12.0F;
    const std::string title =
        (root_mode_ == RootMode::Add) ? "添加设备" : "设置";
    t.draw_text(title, D2D1::RectF(lx, 0.0F, lx + 160.0F, kHeaderHeight),
                f_ui_14_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }

  // Right: Custom window control buttons ─ □ ✕
  const float ctrl_w = 40.0F;
  const float ctrl_h = 30.0F;
  const float ctrl_y = (kHeaderHeight - ctrl_h) * 0.5F;
  const float close_x = win_w - ctrl_w - 8.0F;
  const float max_x = close_x - ctrl_w - 2.0F;
  const float min_x = max_x - ctrl_w - 2.0F;

  const D2D1_RECT_F close_r =
      D2D1::RectF(close_x, ctrl_y, close_x + ctrl_w, ctrl_y + ctrl_h);
  const D2D1_RECT_F max_r =
      D2D1::RectF(max_x, ctrl_y, max_x + ctrl_w, ctrl_y + ctrl_h);
  const D2D1_RECT_F min_r =
      D2D1::RectF(min_x, ctrl_y, min_x + ctrl_w, ctrl_y + ctrl_h);
  header_interactive_rects_.push_back(min_r);
  header_interactive_rects_.push_back(max_r);
  header_interactive_rects_.push_back(close_r);

  if (t.is_hovered(min_r)) {
    t.fill_round(min_r, 8.0F, p.hover);
  }
  draw_quiet_glyph(t, "window_min", (min_r.left + min_r.right) * 0.5F, cy,
                   13.0F, p.text_2);
  t.add_hit(min_r, [this]() { ShowWindow(main_hwnd_, SW_MINIMIZE); });

  const bool zoomed = main_hwnd_ != nullptr && IsZoomed(main_hwnd_) != FALSE;
  if (t.is_hovered(max_r)) {
    t.fill_round(max_r, 8.0F, p.hover);
  }
  draw_quiet_glyph(t, zoomed ? "window_restore" : "window_max",
                   (max_r.left + max_r.right) * 0.5F, cy, 13.0F, p.text_2);
  t.add_hit(max_r, [this, zoomed]() {
    ShowWindow(main_hwnd_, zoomed ? SW_RESTORE : SW_MAXIMIZE);
  });

  const bool close_hov = t.is_hovered(close_r);
  if (close_hov) {
    t.fill_round(close_r, 8.0F, p.danger);
  }
  draw_quiet_glyph(t, "window_close", (close_r.left + close_r.right) * 0.5F, cy,
                   12.0F, close_hov ? rgb(0xFFFFFF) : p.text_2);
  t.add_hit(close_r, [this]() {
    ShowWindow(main_hwnd_, SW_HIDE);
    update_refresh_timer();
  });

  // Independent Performance Monitor capsule button ("性能窗")
  const bool perf_open = perf_window_ != nullptr && perf_window_->is_visible();
  const float perf_w = 74.0F;
  const float perf_x = min_x - perf_w - 10.0F;
  const D2D1_RECT_F perf_r =
      D2D1::RectF(perf_x, ctrl_y + 1.0F, perf_x + perf_w, ctrl_y + ctrl_h - 1.0F);
  header_interactive_rects_.push_back(perf_r);
  if (perf_open) {
    t.fill_round(perf_r, 14.0F, p.accent_soft);
    t.stroke_round(perf_r, 14.0F, p.accent, 1.0F);
  } else if (t.is_hovered(perf_r)) {
    t.fill_round(perf_r, 14.0F, p.hover);
  } else {
    t.fill_round(perf_r, 14.0F, p.well);
  }
  draw_quiet_glyph(t, "pulse", perf_r.left + 13.0F, cy, 12.5F,
                   perf_open ? p.accent_deep : p.text_2);
  t.draw_text("性能窗",
              D2D1::RectF(perf_r.left + 24.0F, perf_r.top, perf_r.right - 6.0F,
                          perf_r.bottom),
              f_ui_11_b_.Get(), perf_open ? p.accent_deep : p.text_2,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(perf_r, [this]() { toggle_perf_window(); });

  // Global in-app update badge (visible across all tabs/views when unskipped update or progress active)
  const auto& upd = state_.update;
  if (upd.has_visible_update()) {
    std::string badge_lbl;
    if (upd.phase == UpdatePhase::Downloading) {
      const int pct =
          static_cast<int>(std::lround(std::clamp(upd.progress, 0.0, 1.0) * 100.0));
      badge_lbl = "下载 " + std::to_string(pct) + "%";
    } else if (upd.phase == UpdatePhase::Verifying) {
      badge_lbl = "校验更新";
    } else if (upd.phase == UpdatePhase::Installing) {
      badge_lbl = "正在更新";
    } else if (!upd.available_version.empty() && win_w >= 620.0F) {
      badge_lbl = "v" + upd.available_version + " 可用";
    } else {
      badge_lbl = "有更新";
    }
    const float text_w = std::ceil(res_.measure(badge_lbl, f_ui_11_b_.Get()).width);
    const float upd_w = std::clamp(text_w + 34.0F, 72.0F, 138.0F);
    const float upd_x = perf_x - upd_w - 8.0F;
    const D2D1_RECT_F upd_r = D2D1::RectF(upd_x, ctrl_y + 1.0F, upd_x + upd_w,
                                          ctrl_y + ctrl_h - 1.0F);
    header_interactive_rects_.push_back(upd_r);
    t.fill_round(upd_r, 14.0F,
                 t.is_hovered(upd_r) ? p.hover : p.accent_soft);
    t.stroke_round(upd_r, 14.0F, p.accent, 1.0F);
    draw_quiet_glyph(t, "update", upd_r.left + 13.0F, cy, 12.5F,
                     p.accent_deep);
    t.draw_text(badge_lbl,
                D2D1::RectF(upd_r.left + 24.0F, upd_r.top, upd_r.right - 8.0F,
                            upd_r.bottom),
                f_ui_11_b_.Get(), p.accent_deep,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    t.add_hit(upd_r, [this]() { open_update_settings(); });
  }
}

void StudioWindowController::paint_main() {
  if (!ensure_main_rt()) {
    return;
  }
  const D2D1_SIZE_F sz = main_rt_->GetSize();
  main_hits_.clear();
  rename_input_.rect_valid = false;
  settings_search_input_.rect_valid = false;
  custom_hex_input_.rect_valid = false;
  mirror_input_.rect_valid = false;

  RenderTarget t;
  t.rt = main_rt_.Get();
  t.brush = main_brush_.Get();
  t.res = &res_;
  t.theme = &theme_;
  t.hits = &main_hits_;
  t.mouse_x = main_mouse_x_;
  t.mouse_y = main_mouse_y_;
  t.mouse_down = main_mouse_down_;

  main_rt_->BeginDraw();
  draw_studio_background(t, sz.width, sz.height);

  // 1. Custom 48px borderless Header
  draw_custom_header(t, sz.width);

  // 2. Body split: Left Sidebar + Right Pane
  const float body_top = kHeaderHeight;
  const float body_h = std::max(120.0F, sz.height - body_top);
  const float sidebar_w =
      (sidebar_collapsed_ && root_mode_ == RootMode::Home)
          ? kSidebarWidthCollapsed
          : kSidebarWidthExpanded;
  const float footer_h =
      (sidebar_collapsed_ && root_mode_ == RootMode::Home) ? 124.0F : 46.0F;

  // In Settings mode, pin the capsule search box above the scrollable list
  float sidebar_list_top = body_top;
  if (root_mode_ == RootMode::Settings) {
    const D2D1_RECT_F sbox = D2D1::RectF(10.0F, body_top + 4.0F,
                                         sidebar_w - 10.0F, body_top + 36.0F);
    settings_search_input_.draw(t, sbox, f_ui_11_.Get(), "搜索设置…", true,
                                true, true);
    sidebar_list_top = body_top + 42.0F;
  }

  sidebar_viewport_rect_ =
      D2D1::RectF(0.0F, sidebar_list_top, sidebar_w, sz.height - footer_h);
  right_viewport_rect_ =
      D2D1::RectF(sidebar_w, body_top, sz.width, sz.height);

  // Draw Left Sidebar (scrollable)
  {
    RenderTarget st = t;
    st.hit_clip = sidebar_viewport_rect_;
    main_rt_->PushAxisAlignedClip(sidebar_viewport_rect_,
                                  D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const float sx = 10.0F;
    const float sw = sidebar_w - 20.0F;
    float content_h = 0.0F;
    if (root_mode_ == RootMode::Home) {
      content_h =
          draw_home_sidebar(st, sx, sidebar_list_top + 4.0F - sidebar_scroll_y_, sw);
    } else if (root_mode_ == RootMode::Add) {
      content_h =
          draw_add_sidebar(st, sx, sidebar_list_top + 4.0F - sidebar_scroll_y_, sw);
    } else {
      content_h = draw_settings_sidebar(
          st, sx, sidebar_list_top + 2.0F - sidebar_scroll_y_, sw);
    }
    main_rt_->PopAxisAlignedClip();
    const float vp_h =
        sidebar_viewport_rect_.bottom - sidebar_viewport_rect_.top;
    sidebar_max_scroll_ = std::max(0.0F, content_h - vp_h + 12.0F);
    sidebar_scroll_y_ =
        std::clamp(sidebar_scroll_y_, 0.0F, sidebar_max_scroll_);
  }

  // Pinned Sidebar Bottom Toolbar
  draw_sidebar_footer(t, 0.0F, sz.height - footer_h, sidebar_w, footer_h);

  // Draw Right Pane (all 3 modes unified inside 20px rounded well stage)
  {
    const float rx = sidebar_w + 8.0F;
    const float rw = std::max(240.0F, sz.width - sidebar_w - 22.0F);
    const float rh = std::max(120.0F, body_h - 18.0F);
    if (root_mode_ == RootMode::Home) {
      RenderTarget rt_pane = t;
      rt_pane.hit_clip = right_viewport_rect_;
      main_rt_->PushAxisAlignedClip(right_viewport_rect_,
                                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
      right_max_scroll_ = 0.0F;
      right_scroll_y_ = 0.0F;
      draw_home_canvas_pane(rt_pane, rx, body_top + 4.0F, rw, rh);
      main_rt_->PopAxisAlignedClip();
    } else if (root_mode_ == RootMode::Add) {
      RenderTarget rt_pane = t;
      rt_pane.hit_clip = right_viewport_rect_;
      main_rt_->PushAxisAlignedClip(right_viewport_rect_,
                                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
      right_max_scroll_ = 0.0F;
      right_scroll_y_ = 0.0F;
      draw_add_qr_pane(rt_pane, rx, body_top + 4.0F, rw, rh);
      main_rt_->PopAxisAlignedClip();
    } else {
      // Unified 20px rounded well stage for Settings
      const D2D1_RECT_F stage =
          D2D1::RectF(rx, body_top + 4.0F, rx + rw, body_top + 4.0F + rh);
      t.fill_round(stage, 20.0F, theme_.well);

      const D2D1_RECT_F inner_clip = D2D1::RectF(
          stage.left + 1.0F, stage.top + 1.0F, stage.right - 1.0F,
          stage.bottom - 1.0F);
      RenderTarget rt_pane = t;
      rt_pane.hit_clip = inner_clip;
      main_rt_->PushAxisAlignedClip(inner_clip,
                                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
      const float content_h = draw_settings_detail_pane(
          rt_pane, stage.left + 20.0F, stage.top + 18.0F - right_scroll_y_,
          std::max(200.0F, (stage.right - stage.left) - 40.0F));
      main_rt_->PopAxisAlignedClip();

      t.stroke_round(stage, 20.0F, theme_.line, 1.0F);
      const float vp_h = stage.bottom - stage.top;
      right_max_scroll_ = std::max(0.0F, content_h - vp_h + 24.0F);
      if (pending_scroll_to_update_) {
        pending_scroll_to_update_ = false;
        const float target_y =
            settings_update_card_offset_ > 0.0F
                ? (settings_update_card_offset_ - 16.0F)
                : settings_section_offsets_[static_cast<int>(
                      SettingsSectionId::System)];
        right_scroll_y_ = std::clamp(target_y, 0.0F, right_max_scroll_);
        if (main_hwnd_ != nullptr) {
          InvalidateRect(main_hwnd_, nullptr, FALSE);
        }
      } else {
        right_scroll_y_ = std::clamp(right_scroll_y_, 0.0F, right_max_scroll_);
      }
    }
  }

  // Subtle outer window hairline for crisp borderless framing
  t.stroke_round(D2D1::RectF(0.5F, 0.5F, sz.width - 0.5F, sz.height - 0.5F),
                 8.0F, theme_.line, 1.0F);

  draw_clipboard_toast(t, sz.width, sz.height);

  if (main_rt_->EndDraw() == D2DERR_RECREATE_TARGET) {
    main_rt_.Reset();
    main_brush_.Reset();
  }
}

LRESULT CALLBACK StudioWindowController::main_wnd_proc(HWND hwnd, UINT msg,
                                                       WPARAM wp, LPARAM lp) {
  StudioWindowController* self = nullptr;
  if (msg == WM_NCCREATE) {
    const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
    self = static_cast<StudioWindowController*>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    self->main_hwnd_ = hwnd;
  } else {
    self = reinterpret_cast<StudioWindowController*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  }
  if (self != nullptr) {
    return self->handle_main_msg(hwnd, msg, wp, lp);
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT StudioWindowController::handle_main_msg(HWND hwnd, UINT msg, WPARAM wp,
                                                LPARAM lp) {
  const float scale = dpi_scale(hwnd);
  switch (msg) {
    case WM_NCCALCSIZE: {
      if (wp == TRUE) {
        if (IsZoomed(hwnd) != FALSE) {
          auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
          const UINT dpi = GetDpiForWindow(hwnd);
          const int pad = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) +
                          GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
          params->rgrc[0].left += pad;
          params->rgrc[0].top += pad;
          params->rgrc[0].right -= pad;
          params->rgrc[0].bottom -= pad;
        }
        return 0;
      }
      return 0;
    }
    case WM_NCHITTEST: {
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      RECT wr{};
      GetWindowRect(hwnd, &wr);
      const int border = static_cast<int>(std::lround(6.0F * scale));
      if (IsZoomed(hwnd) == FALSE) {
        const bool left = pt.x < wr.left + border;
        const bool right = pt.x >= wr.right - border;
        const bool top = pt.y < wr.top + border;
        const bool bottom = pt.y >= wr.bottom - border;
        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
      }
      POINT client_pt = pt;
      ScreenToClient(hwnd, &client_pt);
      const float dip_x = static_cast<float>(client_pt.x) / scale;
      const float dip_y = static_cast<float>(client_pt.y) / scale;
      if (dip_y >= 0.0F && dip_y < kHeaderHeight) {
        bool over_ctrl = false;
        for (const auto& r : header_interactive_rects_) {
          if (point_in_rect(dip_x, dip_y, r)) {
            over_ctrl = true;
            break;
          }
        }
        if (!over_ctrl) {
          return HTCAPTION;
        }
      }
      return HTCLIENT;
    }
    case WM_GETMINMAXINFO: {
      auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
      mmi->ptMinTrackSize.x = static_cast<LONG>(std::lround(880.0F * scale));
      mmi->ptMinTrackSize.y = static_cast<LONG>(std::lround(560.0F * scale));
      if (HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
          mon != nullptr) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi) != FALSE) {
          mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
          mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
          mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
          mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
        }
      }
      return 0;
    }
    case WM_DPICHANGED: {
      const float new_dpi = static_cast<float>(HIWORD(wp));
      if (main_rt_ != nullptr && new_dpi > 0.0F) {
        main_rt_->SetDpi(new_dpi, new_dpi);
      }
      if (const auto* suggested = reinterpret_cast<const RECT*>(lp);
          suggested != nullptr) {
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
      }
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_SIZE:
      if (main_rt_ != nullptr) {
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      update_refresh_timer();
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      BeginPaint(hwnd, &ps);
      paint_main();
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_TIMER:
      if (wp == kTimerRefreshId) {
        refresh_now();
        return 0;
      }
      if (wp == kTimerCopyResetId) {
        KillTimer(hwnd, kTimerCopyResetId);
        copied_feedback_ = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      }
      if (wp == kTimerCopySummaryResetId) {
        KillTimer(hwnd, kTimerCopySummaryResetId);
        copied_summary_feedback_ = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      }
      if (wp == kTimerLanCopyResetId) {
        KillTimer(hwnd, kTimerLanCopyResetId);
        copied_lan_pin_feedback_ = false;
        copied_lan_uri_feedback_ = false;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      }
      if (wp == kTimerCaretId) {
        if (auto* inp = active_text_input(); inp != nullptr) {
          inp->caret_visible = !inp->caret_visible;
          InvalidateRect(hwnd, nullptr, FALSE);
        } else {
          KillTimer(hwnd, kTimerCaretId);
        }
        return 0;
      }
      if (wp == kTimerClipboardToastId) {
        KillTimer(hwnd, kTimerClipboardToastId);
        active_clipboard_toast_text_.clear();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      }
      if (wp == kTimerPowerResumeId) {
        KillTimer(hwnd, kTimerPowerResumeId);
        controller_.handle_system_resume();
        refresh_now();
        return 0;
      }
      break;
    case WM_MOUSEMOVE: {
      main_mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / scale;
      main_mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
      TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
      TrackMouseEvent(&tme);

      if (root_mode_ == RootMode::Home &&
          (topo_interaction_.drag_candidate_id != 0 ||
           topo_interaction_.dragging_group)) {
        const float dx_px = main_mouse_x_ - topo_drag_press_x_;
        const float dy_px = main_mouse_y_ - topo_drag_press_y_;
        if (!topo_interaction_.dragging &&
            (std::fabs(dx_px) > 4.0F || std::fabs(dy_px) > 4.0F)) {
          topo_interaction_.dragging = true;
        }
        if (topo_interaction_.dragging && topo_viewport_.scale > 0.0001) {
          const double dx_world =
              static_cast<double>(dx_px) / topo_viewport_.scale;
          const double dy_world =
              static_cast<double>(dy_px) / topo_viewport_.scale;
          if (topo_interaction_.dragging_group) {
            const auto res = snap_dragged_group(
                topo_interaction_.drag_start, topo_interaction_.drag_group_ids,
                dx_world, dy_world);
            topo_interaction_.preview = res.items;
            topo_interaction_.guides = res.guides;
            topo_interaction_.swap_preview = res.is_swap;
          } else {
            double start_x = 0.0;
            double start_y = 0.0;
            for (const auto& item : topo_interaction_.drag_start) {
              if (item.id == topo_interaction_.drag_candidate_id) {
                start_x = item.x;
                start_y = item.y;
                break;
              }
            }
            const auto res = snap_dragged_display(
                topo_interaction_.drag_start,
                topo_interaction_.drag_candidate_id, start_x + dx_world,
                start_y + dy_world);
            topo_interaction_.preview = res.items;
            topo_interaction_.guides = res.guides;
            topo_interaction_.swap_preview = res.is_swap;
          }
          InvalidateRect(hwnd, nullptr, FALSE);
          return 0;
        }
      }

      main_over_input_ =
          (rename_input_.rect_valid &&
           point_in_rect(main_mouse_x_, main_mouse_y_, rename_input_.rect)) ||
          (settings_search_input_.rect_valid &&
           point_in_rect(main_mouse_x_, main_mouse_y_,
                         settings_search_input_.rect)) ||
          (custom_hex_input_.rect_valid &&
           point_in_rect(main_mouse_x_, main_mouse_y_, custom_hex_input_.rect)) ||
          (mirror_input_.rect_valid &&
           point_in_rect(main_mouse_x_, main_mouse_y_, mirror_input_.rect));
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_MOUSELEAVE:
      main_mouse_x_ = -1.0F;
      main_mouse_y_ = -1.0F;
      main_mouse_down_ = false;
      main_over_input_ = false;
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(lp) == HTCLIENT) {
        if (main_over_input_) {
          SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
          return TRUE;
        }
        if (topo_interaction_.dragging) {
          SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
          return TRUE;
        }
      }
      break;
    case WM_LBUTTONDOWN: {
      main_mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / scale;
      main_mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
      main_mouse_down_ = true;
      SetFocus(hwnd);

      // Check unified D2D text inputs first
      D2DTextInput* inputs[] = {&rename_input_, &settings_search_input_,
                                &custom_hex_input_, &mirror_input_};
      IDWriteTextFormat* fmts[] = {f_ui_12_.Get(), f_ui_11_.Get(),
                                   f_mono_10_.Get(), f_mono_10_.Get()};
      bool hit_any_input = false;
      for (int i = 0; i < 4; ++i) {
        if (inputs[i]->clear_valid &&
            point_in_rect(main_mouse_x_, main_mouse_y_, inputs[i]->clear_rect)) {
          const bool was_active = inputs[i]->active;
          inputs[i]->text.clear();
          inputs[i]->caret = 0;
          inputs[i]->sel_anchor = 0;
          if (inputs[i]->on_change) {
            inputs[i]->on_change("");
          }
          if (!was_active && inputs[i]->on_commit) {
            inputs[i]->on_commit("");
          }
          hit_any_input = true;
          InvalidateRect(hwnd, nullptr, FALSE);
          break;
        }
        if (inputs[i]->rect_valid &&
            point_in_rect(main_mouse_x_, main_mouse_y_, inputs[i]->rect)) {
          deactivate_all_inputs(inputs[i]);
          if (!inputs[i]->active) {
            inputs[i]->active = true;
            inputs[i]->caret = inputs[i]->text.size();
            inputs[i]->sel_anchor = inputs[i]->caret;
          }
          inputs[i]->handle_click(main_mouse_x_, res_, fmts[i]);
          reset_caret_blink();
          hit_any_input = true;
          InvalidateRect(hwnd, nullptr, FALSE);
          break;
        }
      }
      if (!hit_any_input) {
        deactivate_all_inputs(nullptr);
        reset_caret_blink();
      }

      // Check topology drag start in Home mode (exclude floating overlay pills/toolbar)
      bool over_topo_overlay = false;
      for (const auto& ov : topo_overlay_rects_) {
        if (point_in_rect(main_mouse_x_, main_mouse_y_, ov)) {
          over_topo_overlay = true;
          break;
        }
      }
      if (!over_topo_overlay && root_mode_ == RootMode::Home &&
          point_in_rect(main_mouse_x_, main_mouse_y_, topo_canvas_rect_)) {
        if (topo_group_box_valid_ &&
            point_in_rect(main_mouse_x_, main_mouse_y_, topo_group_box_rect_)) {
          const auto group_ids = selected_group_display_ids(topo_base_items_);
          if (group_ids.size() >= 2) {
            topo_interaction_.dragging = false;
            topo_interaction_.dragging_group = true;
            topo_interaction_.drag_candidate_id = 0;
            topo_interaction_.drag_group_ids = group_ids;
            topo_interaction_.drag_start = topo_base_items_;
            topo_interaction_.preview = topo_base_items_;
            topo_drag_press_x_ = main_mouse_x_;
            topo_drag_press_y_ = main_mouse_y_;
            SetCapture(hwnd);
          }
        }
        for (auto it = topo_tile_rects_.rbegin(); it != topo_tile_rects_.rend();
             ++it) {
          if (point_in_rect(main_mouse_x_, main_mouse_y_, it->second)) {
            topo_selected_display_id_ = it->first;
            topo_interaction_.dragging = false;
            topo_interaction_.drag_candidate_id = it->first;
            topo_interaction_.dragging_group = false;
            topo_interaction_.drag_group_ids.clear();
            topo_interaction_.drag_start = topo_base_items_;
            topo_interaction_.preview = topo_base_items_;
            topo_drag_press_x_ = main_mouse_x_;
            topo_drag_press_y_ = main_mouse_y_;
            SetCapture(hwnd);
            for (const auto& d : topo_base_items_) {
              if (d.id == it->first && d.link_id != 0) {
                topo_selected_device_link_id_ = d.link_id;
                controller_.select_link(d.link_id);
                break;
              }
            }
            break;
          }
        }
      }

      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_LBUTTONUP: {
      main_mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / scale;
      main_mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
      main_mouse_down_ = false;
      const bool was_dragging = topo_interaction_.dragging;
      // Extract commit snapshot BEFORE ReleaseCapture(), because Win32
      // synchronously delivers WM_CAPTURECHANGED which resets interaction state.
      finish_topology_pointer_up(
          topo_interaction_,
          [hwnd]() {
            if (GetCapture() == hwnd) {
              ReleaseCapture();
            }
          },
          [this](const TopologyDragCommitSnapshot& snapshot) {
            if (snapshot.kind == TopologyCommitKind::SetDefaultPosition &&
                snapshot.default_position_code >= 0 &&
                snapshot.default_position_code <= 3) {
              controller_.set_default_position(
                  static_cast<DisplayPosition>(snapshot.default_position_code));
            } else if (snapshot.kind == TopologyCommitKind::ApplyLayout &&
                       !snapshot.layout_items.empty()) {
              std::vector<MonitorPlacement> placements;
              placements.reserve(snapshot.layout_items.size());
              for (const auto& item : snapshot.layout_items) {
                MonitorPlacement mp;
                mp.handle = item.handle;
                mp.device_name = item.device_name;
                mp.left = static_cast<int>(std::lround(item.x));
                mp.top = static_cast<int>(std::lround(item.y));
                mp.primary = item.is_primary;
                placements.push_back(std::move(mp));
              }
              if (!placements.empty()) {
                controller_.apply_display_layout(placements);
              }
            }
          });
      if (was_dragging) {
        refresh_now();
        return 0;
      }

      for (auto it = main_hits_.rbegin(); it != main_hits_.rend(); ++it) {
        if (point_in_rect(main_mouse_x_, main_mouse_y_, it->rect) &&
            it->action) {
          auto fn = it->action;
          fn();
          return 0;
        }
      }
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_CAPTURECHANGED:
      main_mouse_down_ = false;
      reset_topology_interaction();
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_RBUTTONUP: {
      main_mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / scale;
      main_mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
      for (auto it = main_hits_.rbegin(); it != main_hits_.rend(); ++it) {
        if (point_in_rect(main_mouse_x_, main_mouse_y_, it->rect) &&
            it->right_action) {
          auto fn = it->right_action;
          fn();
          return 0;
        }
      }
      return 0;
    }
    case WM_MOUSEWHEEL: {
      POINT wpt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ScreenToClient(hwnd, &wpt);
      const float wx = static_cast<float>(wpt.x) / scale;
      const float wy = static_cast<float>(wpt.y) / scale;
      const float delta =
          static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / 120.0F * 44.0F;
      if (point_in_rect(wx, wy, sidebar_viewport_rect_)) {
        sidebar_scroll_y_ =
            std::clamp(sidebar_scroll_y_ - delta, 0.0F, sidebar_max_scroll_);
        InvalidateRect(hwnd, nullptr, FALSE);
      } else if (point_in_rect(wx, wy, right_viewport_rect_)) {
        right_scroll_y_ =
            std::clamp(right_scroll_y_ - delta, 0.0F, right_max_scroll_);
        if (root_mode_ == RootMode::Settings) {
          update_settings_scrollspy();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    }
    case WM_KEYDOWN: {
      if (auto* inp = active_text_input(); inp != nullptr) {
        if (inp->handle_keydown(hwnd, wp)) {
          reset_caret_blink();
          InvalidateRect(hwnd, nullptr, FALSE);
          return 0;
        }
      }
      if (wp == VK_ESCAPE && root_mode_ != RootMode::Home) {
        root_mode_ = RootMode::Home;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      }
      break;
    }
    case WM_CHAR: {
      if (auto* inp = active_text_input(); inp != nullptr) {
        if (inp->handle_char(wp)) {
          reset_caret_blink();
          InvalidateRect(hwnd, nullptr, FALSE);
          return 0;
        }
      }
      break;
    }
    case WM_IME_COMPOSITION: {
      if (auto* inp = active_text_input(); inp != nullptr) {
        if (inp->handle_ime_composition(hwnd, lp)) {
          reset_caret_blink();
          InvalidateRect(hwnd, nullptr, FALSE);
          return 0;
        }
      }
      break;
    }
    case kMsgTrayIcon: {
      if (lp == WM_LBUTTONUP) {
        toggle_tray_popover();
      } else if (lp == WM_LBUTTONDBLCLK) {
        show_main_window();
      } else if (lp == NIN_BALLOONUSERCLICK) {
        open_update_settings();
      } else if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
        show_tray_context_menu();
      }
      return 0;
    }
    case kMsgUpdateChanged:
      refresh_now();
      return 0;
    case WM_CLIPBOARDUPDATE:
      handle_clipboard_update();
      return 0;
    case WM_DEVICECHANGE:
      if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE ||
          wp == DBT_DEVNODES_CHANGED) {
        controller_.notify_device_change();
      }
      return 0;
    case WM_DISPLAYCHANGE:
      controller_.refresh_displays();
      refresh_now();
      return 0;
    case WM_SETTINGCHANGE:
      update_theme_from_system(true);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_WTSSESSION_CHANGE:
      if (wp == WTS_SESSION_LOCK) {
        controller_.handle_screen_lock_changed(true);
      } else if (wp == WTS_SESSION_UNLOCK) {
        controller_.handle_screen_lock_changed(false);
      }
      return 0;
    case WM_POWERBROADCAST:
      if (wp == PBT_APMSUSPEND) {
        controller_.handle_host_event(deskmate::protocol::HostEvent::WillSleep);
      } else if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) {
        SetTimer(hwnd, kTimerPowerResumeId, 900, nullptr);
      }
      return TRUE;
    case WM_QUERYENDSESSION:
      return TRUE;
    case WM_ENDSESSION:
      if (wp != 0) {
        controller_.stop();
        request_quit();
      }
      return 0;
    case WM_CLOSE:
      if (!quitting_) {
        ShowWindow(hwnd, SW_HIDE);
        update_refresh_timer();
        return 0;
      }
      break;
    case WM_DESTROY:
      if (quitting_) {
        PostQuitMessage(0);
      }
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

int StudioWindowController::run() {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  if (!res_.init_factories()) {
    return 1;
  }
  init_fonts();
  settings_search_input_.on_change = [this](const std::string&) {
    right_scroll_y_ = 0.0F;
  };
  custom_hex_input_.on_commit = [this](const std::string& raw) {
    const std::string val =
        normalize_hex_color(raw, state_.ui_accent_custom_hex);
    custom_hex_input_.set_text_silent(val);
    controller_.set_ui_accent_custom_hex(val);
    controller_.set_ui_accent_preset("custom");
    refresh_now();
  };
  mirror_input_.on_commit = [this](const std::string& raw) {
    controller_.set_update_mirror_prefix(raw);
    refresh_now();
  };
  state_ = controller_.snapshot_ui_state();
  sidebar_collapsed_ = state_.ui_sidebar_collapsed;
  update_theme_from_system(false);

  HINSTANCE inst = GetModuleHandleW(nullptr);
  app_icon_big_ = static_cast<HICON>(LoadImageW(
      inst, MAKEINTRESOURCEW(IDI_DESKMATE_APP), IMAGE_ICON, 32, 32, 0));
  app_icon_small_ = static_cast<HICON>(LoadImageW(
      inst, MAKEINTRESOURCEW(IDI_DESKMATE_APP), IMAGE_ICON, 16, 16, 0));

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
  wc.lpfnWndProc = &StudioWindowController::main_wnd_proc;
  wc.hInstance = inst;
  wc.hIcon = app_icon_big_;
  wc.hIconSm = app_icon_small_;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = L"DeskMateStudioOinkMain";
  RegisterClassExW(&wc);

  WNDCLASSEXW pwc{};
  pwc.cbSize = sizeof(pwc);
  pwc.style = CS_HREDRAW | CS_VREDRAW;
  pwc.lpfnWndProc = &StudioWindowController::popover_wnd_proc;
  pwc.hInstance = inst;
  pwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  pwc.lpszClassName = L"DeskMateStudioOinkPopover";
  RegisterClassExW(&pwc);

  const float scale = initial_dpi_scale();
  const int win_w = static_cast<int>(std::lround(960.0F * scale));
  const int win_h = static_cast<int>(std::lround(640.0F * scale));

  // Borderless main window preserving Aero Snap, minimize/maximize & DWM shadow
  const DWORD style = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX |
                      WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN;
  main_hwnd_ = CreateWindowExW(
      WS_EX_APPWINDOW, wc.lpszClassName, L"桌伴副屏 · DeskMate", style,
      CW_USEDEFAULT, CW_USEDEFAULT, win_w, win_h, nullptr, nullptr, inst, this);
  if (main_hwnd_ == nullptr) {
    return 1;
  }

  // Win11 rounded corners + subtle native shadow frame
  const DWORD corner = kDwmCornerRound;
  DwmSetWindowAttribute(main_hwnd_, kDwmWindowCornerPreference, &corner,
                        sizeof(corner));
  const MARGINS margins{0, 0, 0, 1};
  DwmExtendFrameIntoClientArea(main_hwnd_, &margins);

  popover_hwnd_ = CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_TOPMOST, pwc.lpszClassName, L"",
      WS_POPUP | WS_CLIPCHILDREN, 0, 0, 332, 340, main_hwnd_, nullptr, inst,
      this);
  if (popover_hwnd_ != nullptr) {
    DwmSetWindowAttribute(popover_hwnd_, kDwmWindowCornerPreference, &corner,
                          sizeof(corner));
  }

  popup_menu_ = std::make_unique<StudioPopupMenu>(res_);
  perf_window_ = std::make_unique<StudioPerfWindow>(controller_, res_);
  update_theme_from_system(true);

  DEV_BROADCAST_DEVICEINTERFACE_W filter{};
  filter.dbcc_size = sizeof(filter);
  filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
  filter.dbcc_classguid = kUsbDeviceInterfaceGuid;
  usb_notify_ = RegisterDeviceNotificationW(
      main_hwnd_, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);

  WTSRegisterSessionNotification(main_hwnd_, NOTIFY_FOR_THIS_SESSION);
  clipboard_listener_added_ =
      (AddClipboardFormatListener(main_hwnd_) != FALSE);

  install_tray_icon();
  {
    const HWND target_hwnd = main_hwnd_;
    controller_.set_update_state_changed_callback([target_hwnd]() {
      if (target_hwnd != nullptr && IsWindow(target_hwnd) != FALSE) {
        PostMessageW(target_hwnd, kMsgUpdateChanged, 0, 0);
      }
    });
  }
  SetWindowPos(main_hwnd_, nullptr, 0, 0, win_w, win_h,
               SWP_NOMOVE | SWP_NOZORDER | SWP_FRAMECHANGED);
  ShowWindow(main_hwnd_, SW_SHOW);
  UpdateWindow(main_hwnd_);
  update_refresh_timer();

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  cleanup();
  return static_cast<int>(msg.wParam);
}

}  // namespace deskmate::windows::studio_ui

namespace deskmate::windows {

int run_studio_ui(HostController& controller) {
  studio_ui::StudioWindowController win(controller);
  return win.run();
}

}  // namespace deskmate::windows

#else

namespace deskmate::windows {

int run_studio_ui(HostController&) { return 0; }

}  // namespace deskmate::windows

#endif
