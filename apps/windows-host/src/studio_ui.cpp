#include "deskmate/windows/studio_ui.hpp"

#ifndef _WIN32

namespace deskmate::windows {

int run_studio_ui(HostController&) { return 0; }

}  // namespace deskmate::windows

#else

#include "studio_ui_internal.hpp"

namespace deskmate::windows::studio_ui {

int StudioWindowController::run() {
  if (!res_.init_factories()) {
    return 1;
  }
  init_fonts();
  update_theme_from_system(false);
  state_ = controller_.snapshot_ui_state();

  HINSTANCE hinst = GetModuleHandleW(nullptr);
  app_icon_big_ = static_cast<HICON>(LoadImageW(
      hinst, MAKEINTRESOURCEW(IDI_DESKMATE_APP), IMAGE_ICON,
      GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON),
      LR_DEFAULTCOLOR));
  app_icon_small_ = static_cast<HICON>(LoadImageW(
      hinst, MAKEINTRESOURCEW(IDI_DESKMATE_APP), IMAGE_ICON,
      GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
      LR_DEFAULTCOLOR));
  if (app_icon_big_ == nullptr) {
    app_icon_big_ = create_tray_hicon(false, false);
  }
  if (app_icon_small_ == nullptr) {
    app_icon_small_ = create_tray_hicon(false, false);
  }

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = &StudioWindowController::main_wnd_proc;
  wc.hInstance = hinst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = app_icon_big_;
  wc.hIconSm = app_icon_small_;
  wc.lpszClassName = L"DeskMateStudioMainWindow";
  RegisterClassExW(&wc);

  WNDCLASSEXW pwc{};
  pwc.cbSize = sizeof(pwc);
  pwc.style = CS_HREDRAW | CS_VREDRAW;
  pwc.lpfnWndProc = &StudioWindowController::popover_wnd_proc;
  pwc.hInstance = hinst;
  pwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  pwc.lpszClassName = L"DeskMateStudioTrayPopover";
  RegisterClassExW(&pwc);

  const float scale = initial_dpi_scale();
  RECT work{};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
  const int avail_w =
      std::max(720, static_cast<int>(work.right - work.left) - 24);
  const int avail_h =
      std::max(540, static_cast<int>(work.bottom - work.top) - 24);
  const int win_w =
      std::min(avail_w, static_cast<int>(std::lround(980.0F * scale)));
  const int win_h =
      std::min(avail_h, static_cast<int>(std::lround(700.0F * scale)));
  const int pos_x = work.left + ((work.right - work.left) - win_w) / 2;
  const int pos_y = work.top + ((work.bottom - work.top) - win_h) / 2;

  main_hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"DeskMate",
                               WS_OVERLAPPEDWINDOW, pos_x, pos_y, win_w, win_h,
                               nullptr, nullptr, wc.hInstance, this);
  if (main_hwnd_ == nullptr) {
    return 1;
  }
  if (app_icon_big_ != nullptr) {
    SendMessageW(main_hwnd_, WM_SETICON, ICON_BIG,
                 reinterpret_cast<LPARAM>(app_icon_big_));
  }
  if (app_icon_small_ != nullptr) {
    SendMessageW(main_hwnd_, WM_SETICON, ICON_SMALL,
                 reinterpret_cast<LPARAM>(app_icon_small_));
  }

  const BOOL dark_mode = theme_.dark ? TRUE : FALSE;
  DwmSetWindowAttribute(main_hwnd_, kDwmUseImmersiveDarkMode, &dark_mode,
                        sizeof(dark_mode));
  WTSRegisterSessionNotification(main_hwnd_, NOTIFY_FOR_THIS_SESSION);

  DEV_BROADCAST_DEVICEINTERFACE_W dbdi{};
  dbdi.dbcc_size = sizeof(dbdi);
  dbdi.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
  dbdi.dbcc_classguid = kUsbDeviceInterfaceGuid;
  usb_notify_ = RegisterDeviceNotificationW(main_hwnd_, &dbdi,
                                            DEVICE_NOTIFY_WINDOW_HANDLE);

  popover_hwnd_ = CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_TOPMOST, pwc.lpszClassName, L"DeskMate Tray",
      WS_POPUP, 0, 0, static_cast<int>(std::lround(332.0F * scale)),
      static_cast<int>(std::lround(420.0F * scale)), nullptr, nullptr,
      pwc.hInstance, this);
  if (popover_hwnd_ != nullptr) {
    const DWORD round_pref = kDwmCornerRound;
    DwmSetWindowAttribute(popover_hwnd_, kDwmWindowCornerPreference,
                          &round_pref, sizeof(round_pref));
  }

  install_tray_icon();
  ShowWindow(main_hwnd_, SW_SHOWNORMAL);
  UpdateWindow(main_hwnd_);
  SetTimer(main_hwnd_, kTimerRefreshId, 250, nullptr);

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (rename_edit_ != nullptr && msg.hwnd == rename_edit_ &&
        msg.message == WM_KEYDOWN) {
      if (msg.wParam == VK_RETURN) {
        commit_rename();
        continue;
      }
      if (msg.wParam == VK_ESCAPE) {
        cancel_rename();
        continue;
      }
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == 'Q' &&
        (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
      request_quit();
      continue;
    }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  return static_cast<int>(msg.wParam);
}

void StudioWindowController::update_theme_from_system(bool apply_dwm) {
  const bool is_dark = detect_windows_dark_theme();
  theme_ = is_dark ? dark_palette() : light_palette();
  if (apply_dwm && main_hwnd_ != nullptr) {
    const BOOL dark_mode = theme_.dark ? TRUE : FALSE;
    DwmSetWindowAttribute(main_hwnd_, kDwmUseImmersiveDarkMode, &dark_mode,
                          sizeof(dark_mode));
  }
}

void StudioWindowController::init_fonts() {
  f_mono_9_ = res_.make_format(10.0F, true, true);
  f_mono_10_ = res_.make_format(11.0F, true, false);
  f_mono_11_ = res_.make_format(11.5F, true, false);
  f_mono_11_b_ = res_.make_format(11.5F, true, true);
  f_mono_20_ = res_.make_format(20.0F, true, true);
  f_ui_10_ = res_.make_format(10.5F, false, false);
  f_ui_10_b_ = res_.make_format(10.5F, false, true);
  f_ui_11_ = res_.make_format(11.5F, false, false);
  f_ui_11_b_ = res_.make_format(11.5F, false, true);
  f_ui_12_ = res_.make_format(12.5F, false, false);
  f_ui_12_b_ = res_.make_format(12.5F, false, true);
  f_ui_14_b_ = res_.make_format(14.5F, false, true);
  f_ui_20_l_ = res_.make_format(17.5F, false, true);
}

float StudioWindowController::initial_dpi_scale() const {
  const UINT dpi = GetDpiForSystem();
  return static_cast<float>(dpi > 0 ? dpi : 96U) / 96.0F;
}

float StudioWindowController::dpi_scale(HWND hwnd) const {
  const UINT dpi = GetDpiForWindow(hwnd);
  return static_cast<float>(dpi > 0 ? dpi : 96U) / 96.0F;
}

void StudioWindowController::cleanup() {
  remove_tray_icon();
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
  if (usb_notify_ != nullptr) {
    UnregisterDeviceNotification(usb_notify_);
    usb_notify_ = nullptr;
  }
  if (main_hwnd_ != nullptr) {
    WTSUnRegisterSessionNotification(main_hwnd_);
  }
  main_brush_.Reset();
  main_rt_.Reset();
  pop_brush_.Reset();
  pop_rt_.Reset();
}

void StudioWindowController::install_tray_icon() {
  if (tray_added_) {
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
  wcsncpy_s(nid.szTip, L"DeskMate - 桌面副屏", _TRUNCATE);
  tray_added_ = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
}

void StudioWindowController::update_tray_icon() {
  const bool streaming =
      state_.badge == "会话已建立" ||
      state_.badge.find("运行中") != std::string::npos || state_.live_fps > 0;
  const bool connected = state_.linked;
  if (!tray_added_ ||
      (connected == last_tray_linked_ && streaming == last_tray_streaming_)) {
    return;
  }
  last_tray_linked_ = connected;
  last_tray_streaming_ = streaming;
  HICON next = create_tray_hicon(connected, streaming);
  if (next == nullptr) {
    return;
  }
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof(nid);
  nid.hWnd = main_hwnd_;
  nid.uID = 1;
  nid.uFlags = NIF_ICON | NIF_TIP;
  nid.hIcon = next;
  const std::wstring tip = utf8_to_wide("DeskMate · " + state_.badge);
  wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
  Shell_NotifyIconW(NIM_MODIFY, &nid);
  if (tray_hicon_ != nullptr) {
    DestroyIcon(tray_hicon_);
  }
  tray_hicon_ = next;
}

void StudioWindowController::remove_tray_icon() {
  if (!tray_added_) {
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
  ShowWindow(main_hwnd_, SW_SHOWNORMAL);
  SetForegroundWindow(main_hwnd_);
  update_refresh_timer();
}

void StudioWindowController::update_refresh_timer() {
  if (main_hwnd_ == nullptr) {
    return;
  }
  const bool visible =
      IsWindowVisible(main_hwnd_) ||
      (popover_hwnd_ != nullptr && IsWindowVisible(popover_hwnd_));
  SetTimer(main_hwnd_, kTimerRefreshId, visible ? 250U : 1000U, nullptr);
}

void StudioWindowController::show_tray_context_menu() {
  HMENU menu = CreatePopupMenu();
  if (menu == nullptr) {
    return;
  }
  AppendMenuW(menu, MF_STRING, kCmdTrayShow, L"打开主窗口");
  AppendMenuW(menu, MF_STRING, kCmdTrayToggleService,
              state_.service_running ? L"停止串流服务" : L"启动串流服务");
  AppendMenuW(menu, MF_STRING, kCmdTrayCopyStatus, L"复制诊断状态");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kCmdTrayQuit, L"退出 DeskMate");

  POINT pt{};
  GetCursorPos(&pt);
  SetForegroundWindow(main_hwnd_);
  const UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x,
                                    pt.y, main_hwnd_, nullptr);
  DestroyMenu(menu);
  switch (cmd) {
    case kCmdTrayShow:
      show_main_window();
      break;
    case kCmdTrayToggleService:
      controller_.set_service_running(!state_.service_running);
      refresh_now();
      break;
    case kCmdTrayCopyStatus:
      copy_diagnostic();
      break;
    case kCmdTrayQuit:
      request_quit();
      break;
    default:
      break;
  }
}

void StudioWindowController::reset_topology_interaction() {
  topo_drag_candidate_id_ = 0;
  topo_dragging_ = false;
  topo_preview_.clear();
  topo_guides_.clear();
  topo_swap_preview_ = false;
  topo_canvas_rect_ = D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F);
  topo_tile_rects_.clear();
  main_over_tile_ = false;
}

void StudioWindowController::copy_diagnostic() {
  copy_to_clipboard(main_hwnd_, controller_.diagnostic_text());
  copied_feedback_ = true;
  SetTimer(main_hwnd_, kTimerCopyResetId, 1800, nullptr);
  InvalidateRect(main_hwnd_, nullptr, FALSE);
}

void StudioWindowController::refresh_now() {
  state_ = controller_.snapshot_ui_state();
  update_tray_icon();
  if (main_hwnd_ != nullptr) {
    InvalidateRect(main_hwnd_, nullptr, FALSE);
  }
  if (popover_hwnd_ != nullptr && IsWindowVisible(popover_hwnd_)) {
    InvalidateRect(popover_hwnd_, nullptr, FALSE);
  }
}

void StudioWindowController::request_quit() {
  quitting_ = true;
  KillTimer(main_hwnd_, kTimerRefreshId);
  KillTimer(main_hwnd_, kTimerCopyResetId);
  KillTimer(main_hwnd_, kTimerCaretId);
  remove_tray_icon();
  if (popover_hwnd_ != nullptr) {
    DestroyWindow(popover_hwnd_);
    popover_hwnd_ = nullptr;
  }
  if (main_hwnd_ != nullptr) {
    DestroyWindow(main_hwnd_);
    main_hwnd_ = nullptr;
  }
  PostQuitMessage(0);
}

bool StudioWindowController::ensure_main_rt() {
  if (main_rt_ != nullptr) {
    return true;
  }
  RECT rc{};
  GetClientRect(main_hwnd_, &rc);
  const D2D1_SIZE_U size =
      D2D1::SizeU(std::max<LONG>(1, rc.right - rc.left),
                  std::max<LONG>(1, rc.bottom - rc.top));
  const UINT dpi = GetDpiForWindow(main_hwnd_);
  D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
  props.dpiX = static_cast<float>(dpi > 0 ? dpi : 96U);
  props.dpiY = static_cast<float>(dpi > 0 ? dpi : 96U);
  if (FAILED(res_.d2d_factory_->CreateHwndRenderTarget(
          props, D2D1::HwndRenderTargetProperties(main_hwnd_, size),
          main_rt_.GetAddressOf()))) {
    return false;
  }
  main_rt_->CreateSolidColorBrush(theme_.ink, main_brush_.GetAddressOf());
  return main_brush_ != nullptr;
}

bool StudioWindowController::ensure_pop_rt() {
  if (pop_rt_ != nullptr) {
    return true;
  }
  RECT rc{};
  GetClientRect(popover_hwnd_, &rc);
  const D2D1_SIZE_U size =
      D2D1::SizeU(std::max<LONG>(1, rc.right - rc.left),
                  std::max<LONG>(1, rc.bottom - rc.top));
  const UINT dpi = GetDpiForWindow(popover_hwnd_);
  D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
  props.dpiX = static_cast<float>(dpi > 0 ? dpi : 96U);
  props.dpiY = static_cast<float>(dpi > 0 ? dpi : 96U);
  if (FAILED(res_.d2d_factory_->CreateHwndRenderTarget(
          props, D2D1::HwndRenderTargetProperties(popover_hwnd_, size),
          pop_rt_.GetAddressOf()))) {
    return false;
  }
  pop_rt_->CreateSolidColorBrush(theme_.ink, pop_brush_.GetAddressOf());
  return pop_brush_ != nullptr;
}

std::string StudioWindowController::usb_channel_summary() const {
  if (!state_.service_running) return "服务已停止";
  if (!state_.blocked_device_name.empty() && state_.active_sessions.empty()) {
    return state_.blocked_device_name + " · 已拦截";
  }
  if (state_.active_sessions.empty()) {
    if (!state_.manually_disconnected_device_names.empty()) {
      return state_.manually_disconnected_device_names.front() + " · 已手动断开";
    }
    if (!state_.passively_disconnected_device_names.empty()) {
      return state_.passively_disconnected_device_names.front() +
             " · 连接已断开";
    }
  }
  if (state_.active_sessions.size() > 1) {
    return "已接入 " + std::to_string(state_.active_sessions.size()) + " 台设备";
  }
  if (state_.linked) {
    return state_.connected_device_name.empty()
               ? "USB-C 直连就绪"
               : (state_.connected_device_name + " · USB-C 直连");
  }
  return "等待 USB 接入";
}

void StudioWindowController::paint_main() {
  if (!ensure_main_rt()) {
    return;
  }
  const ThemePalette& p = theme_;
  const D2D1_SIZE_F sz = main_rt_->GetSize();
  main_hits_.clear();
  topo_canvas_rect_ = D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F);
  topo_tile_rects_.clear();
  mirror_box_valid_ = false;
  mirror_clear_btn_valid_ = false;
  mirror_row_rect_ = D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F);
  rename_box_valid_ = false;
  std::vector<HitRegion> chrome_hits;
  RenderTarget t{main_rt_.Get(), main_brush_.Get(), &res_, &p, &chrome_hits,
                 main_mouse_x_, main_mouse_y_, main_mouse_down_};

  main_rt_->BeginDraw();
  draw_studio_background(t, sz.width, sz.height);

  // 1. Top Bar (56 DIPs) with Centered Pill Segmented Navigation
  const float top_h = 56.0F;
  t.fill_rect(D2D1::RectF(0, 0, sz.width, top_h), p.surface);
  const bool streaming =
      state_.badge == "会话已建立" ||
      state_.badge.find("运行中") != std::string::npos || state_.live_fps > 0;
  draw_dual_display_glyph(t, 20.0F, 12.0F, 32.0F, state_.linked, streaming);
  t.draw_text("DeskMate", D2D1::RectF(62.0F, 0.0F, 140.0F, top_h),
              f_ui_14_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  draw_status_badge(t, 140.0F, 17.0F, state_.badge,
                    tone_for_badge(state_.badge), f_ui_11_b_.Get());

  struct TabItem {
    UiTab tab;
    const char* label;
  };
  const TabItem tabs[] = {
      {UiTab::Display, "概览"},
      {UiTab::Devices, "设备"},
      {UiTab::Settings, "设置"},
      {UiTab::Diagnostics, "诊断"},
  };
  const float pill_item_w = 60.0F;
  const float pill_gap = 2.0F;
  const float pill_w = 4.0F * pill_item_w + 3.0F * pill_gap + 6.0F;
  const float pill_h = 34.0F;
  const float pill_x = std::max(270.0F, (sz.width - pill_w) * 0.5F);
  const float pill_y = (top_h - pill_h) * 0.5F;
  const D2D1_RECT_F pill_outer =
      D2D1::RectF(pill_x, pill_y, pill_x + pill_w, pill_y + pill_h);
  t.fill_round(pill_outer, pill_h * 0.5F, p.subtle);
  t.stroke_round(pill_outer, pill_h * 0.5F, p.soft_hairline, 1.0F);

  for (int i = 0; i < 4; ++i) {
    const float ix = pill_x + 3.0F + i * (pill_item_w + pill_gap);
    const D2D1_RECT_F ir = D2D1::RectF(ix, pill_y + 3.0F, ix + pill_item_w,
                                       pill_y + pill_h - 3.0F);
    const bool active = (tab_ == tabs[i].tab);
    if (active) {
      t.fill_round(ir, (pill_h - 6.0F) * 0.5F, p.surface);
      t.stroke_round(ir, (pill_h - 6.0F) * 0.5F, p.hairline, 0.8F);
    }
    t.draw_text(tabs[i].label, ir, active ? f_ui_12_b_.Get() : f_ui_12_.Get(),
                active ? p.ink : p.ink_secondary, DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const UiTab next_tab = tabs[i].tab;
    t.add_hit(ir, [this, next_tab] {
      if (next_tab != tab_) {
        cancel_rename();
        cancel_mirror_edit();
        reset_topology_interaction();
        tab_ = next_tab;
        right_scroll_y_ = 0.0F;
        InvalidateRect(main_hwnd_, nullptr, FALSE);
      }
    });
  }

  if (sz.width - (pill_x + pill_w) > 150.0F) {
    t.draw_text(
        usb_channel_summary(),
        D2D1::RectF(pill_x + pill_w + 16.0F, 0.0F, sz.width - 20.0F, top_h),
        f_ui_11_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_TRAILING,
        DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  }

  t.line(0, top_h, sz.width, top_h, p.hairline, 1.0F);

  // 2. Bottom Whisper Bar (32 DIPs)
  const float whisper_y = sz.height - 32.0F;
  t.line(0, whisper_y, sz.width, whisper_y, p.hairline, 1.0F);
  t.fill_rect(D2D1::RectF(0, whisper_y + 1.0F, sz.width, sz.height), p.surface);
  const std::string left_whisper =
      "USB-C AOA 硬件直连 · " +
      (state_.auto_virtual_display ? std::string("自动 HiDPI 虚拟屏")
                                   : state_.source);
  t.draw_text(left_whisper,
              D2D1::RectF(20.0F, whisper_y, sz.width - 280.0F, sz.height),
              f_ui_11_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  if (!state_.stream_summary.empty()) {
    t.draw_text(
        state_.stream_summary,
        D2D1::RectF(sz.width - 280.0F, whisper_y, sz.width - 102.0F, sz.height),
        f_mono_10_.Get(), p.ink_secondary, DWRITE_TEXT_ALIGNMENT_TRAILING,
        DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  }
  const D2D1_RECT_F copy_btn_r = D2D1::RectF(
      sz.width - 92.0F, whisper_y + 4.0F, sz.width - 20.0F, sz.height - 4.0F);
  t.draw_text(copied_feedback_ ? "已复制" : "复制摘要", copy_btn_r,
              f_ui_11_b_.Get(), copied_feedback_ ? p.accent : p.ink_secondary,
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(copy_btn_r, [this] { copy_diagnostic(); });

  // 3. Centered Canvas-First Scrollable Stage
  const float body_top = top_h + 14.0F;
  const float body_bottom = whisper_y - 10.0F;
  const float max_col_w = (tab_ == UiTab::Display) ? 920.0F : 780.0F;
  const float content_w =
      std::min(max_col_w, std::max(540.0F, sz.width - 48.0F));
  const float content_x = (sz.width - content_w) * 0.5F;
  const D2D1_RECT_F view_clip =
      D2D1::RectF(0.0F, body_top, sz.width, body_bottom);
  right_viewport_rect_ = view_clip;
  main_rt_->PushAxisAlignedClip(view_clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  t.hits = &main_hits_;
  t.hit_clip = view_clip;

  float content_end_y = body_top - right_scroll_y_;
  switch (tab_) {
    case UiTab::Display:
      content_end_y =
          draw_overview_tab(t, content_x, content_end_y, content_w);
      break;
    case UiTab::Devices:
      content_end_y = draw_devices_tab(t, content_x, content_end_y, content_w);
      break;
    case UiTab::Settings:
      content_end_y =
          draw_settings_tab(t, content_x, content_end_y, content_w);
      break;
    case UiTab::Diagnostics:
      content_end_y =
          draw_diagnostics_tab(t, content_x, content_end_y, content_w);
      break;
  }

  const float total_content_h =
      std::max(0.0F, content_end_y - (body_top - right_scroll_y_));
  const float view_h = std::max(1.0F, body_bottom - body_top);
  right_max_scroll_ = std::max(0.0F, total_content_h - view_h + 16.0F);
  if (right_scroll_y_ > right_max_scroll_) {
    right_scroll_y_ = right_max_scroll_;
  }

  if (right_max_scroll_ > 0.0F) {
    const float bar_h =
        std::max(30.0F, view_h * (view_h / (view_h + right_max_scroll_)));
    const float bar_y =
        body_top + (view_h - bar_h) * (right_scroll_y_ / right_max_scroll_);
    t.fill_round(
        D2D1::RectF(sz.width - 8.0F, bar_y, sz.width - 3.0F, bar_y + bar_h),
        2.5F, p.hairline);
  }

  t.hit_clip.reset();
  main_rt_->PopAxisAlignedClip();

  // Keep top tab bar and bottom bar hits above all scrollable page hits.
  main_hits_.insert(main_hits_.end(),
                    std::make_move_iterator(chrome_hits.begin()),
                    std::make_move_iterator(chrome_hits.end()));

  if (rename_edit_ != nullptr && !renaming_device_id_.empty()) {
    const bool rename_in_bounds = rename_box_valid_ &&
                                  rename_box_rect_.top >= body_top &&
                                  rename_box_rect_.bottom <= body_bottom;
    if (tab_ == UiTab::Devices && rename_in_bounds) {
      const float s = dpi_scale(main_hwnd_);
      MoveWindow(rename_edit_,
                 static_cast<int>(std::lround(rename_box_rect_.left * s)),
                 static_cast<int>(std::lround(rename_box_rect_.top * s)),
                 static_cast<int>(std::lround(
                     (rename_box_rect_.right - rename_box_rect_.left) * s)),
                 static_cast<int>(std::lround(
                     (rename_box_rect_.bottom - rename_box_rect_.top) * s)),
                 TRUE);
      ShowWindow(rename_edit_, SW_SHOW);
    } else {
      ShowWindow(rename_edit_, SW_HIDE);
    }
  }

  const HRESULT hr = main_rt_->EndDraw();
  if (hr == D2DERR_RECREATE_TARGET) {
    main_brush_.Reset();
    main_rt_.Reset();
  }
}

float StudioWindowController::draw_diagnostics_tab(const RenderTarget& t,
                                                   float x, float y, float w) {
  const ThemePalette& p = *t.theme;
  t.draw_text("运行诊断日志", D2D1::RectF(x, y, x + w - 260.0F, y + 26.0F),
              f_ui_20_l_.Get(), p.ink);
  const float cw = draw_primary_button(
      t, x + w - 136.0F, y + 2.0F,
      copied_feedback_ ? "已复制到剪贴板" : "复制诊断信息", f_ui_12_.Get(),
      [this] { copy_diagnostic(); }, 136.0F);
  (void)cw;
  if (state_.can_retry) {
    draw_secondary_button(t, x + w - 252.0F, y + 3.0F, "重新建立连接",
                          f_ui_11_b_.Get(), [this] {
                            controller_.retry();
                            refresh_now();
                          }, 106.0F);
  }
  y += 28.0F;
  t.draw_text("实时查看 USB AOA 链路、编码器协商与触控注入快照。",
              D2D1::RectF(x, y, x + w, y + 22.0F), f_ui_11_.Get(),
              p.ink_secondary);
  y += 32.0F;

  const float log_h = std::max(
      260.0F,
      std::ceil(res_.measure(state_.diagnostic, f_mono_10_.Get(), w - 32.0F)
                    .height) +
          32.0F);
  const D2D1_RECT_F box = D2D1::RectF(x, y, x + w, y + log_h);
  t.fill_round(box, 16.0F, p.surface);
  t.stroke_round(box, 16.0F, p.hairline, 1.0F);
  t.draw_text(
      state_.diagnostic,
      D2D1::RectF(x + 16.0F, y + 14.0F, x + w - 16.0F, y + log_h - 14.0F),
      f_mono_10_.Get(), p.ink_secondary);
  return y + log_h + 12.0F;
}

float StudioWindowController::draw_toggle_row(const RenderTarget& t, float x,
                                              float y, float w,
                                              const std::string& title,
                                              const std::string& sub,
                                              bool is_on,
                                              std::function<void()> on_toggle) {
  const ThemePalette& p = *t.theme;
  t.draw_text(title, D2D1::RectF(x + 16.0F, y + 10.0F, x + w - 68.0F, y + 28.0F),
              f_ui_12_b_.Get(), p.ink);
  t.draw_text(sub, D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 68.0F, y + 48.0F),
              f_ui_11_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  draw_hairline_toggle(t, x + w - 54.0F, y + 17.0F, is_on,
                       std::move(on_toggle));
  return y + 56.0F;
}

void StudioWindowController::draw_position_segment_bar(
    const RenderTarget& t, float x, float y, float w, DisplayPosition current,
    std::function<void(DisplayPosition)> on_pick) {
  const DisplayPosition poses[] = {DisplayPosition::Right,
                                   DisplayPosition::Left, DisplayPosition::Top,
                                   DisplayPosition::Bottom};
  const float gap = 6.0F;
  const float seg_w = (w - gap * 3.0F) / 4.0F;
  for (int i = 0; i < 4; ++i) {
    const float sx = x + i * (seg_w + gap);
    draw_segment_option(t, D2D1::RectF(sx, y, sx + seg_w, y + 30.0F),
                        display_position_short_label(poses[i]),
                        current == poses[i], f_ui_11_b_.Get(),
                        [on_pick, pos = poses[i]] { on_pick(pos); });
  }
}

LRESULT CALLBACK StudioWindowController::main_wnd_proc(HWND hwnd, UINT msg,
                                                       WPARAM wp, LPARAM lp) {
  StudioWindowController* self = nullptr;
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
    self = static_cast<StudioWindowController*>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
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
  switch (msg) {
    case WM_GETMINMAXINFO: {
      auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
      const float s = dpi_scale(hwnd);
      mmi->ptMinTrackSize.x = static_cast<LONG>(std::lround(840.0F * s));
      mmi->ptMinTrackSize.y = static_cast<LONG>(std::lround(560.0F * s));
      return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
      update_theme_from_system(true);
      InvalidateRect(hwnd, nullptr, FALSE);
      if (popover_hwnd_ != nullptr && IsWindowVisible(popover_hwnd_)) {
        InvalidateRect(popover_hwnd_, nullptr, FALSE);
      }
      return 0;
    case WM_DISPLAYCHANGE:
      controller_.refresh_displays();
      refresh_now();
      return 0;
    case WM_DPICHANGED: {
      main_brush_.Reset();
      main_rt_.Reset();
      const auto* suggested = reinterpret_cast<const RECT*>(lp);
      SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                   suggested->right - suggested->left,
                   suggested->bottom - suggested->top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_SIZE:
      if (main_rt_ != nullptr) {
        main_rt_->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
      }
      InvalidateRect(hwnd, nullptr, FALSE);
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
        if (state_.update.restart_requested && !quitting_) {
          request_quit();
        }
      } else if (wp == kTimerCopyResetId) {
        copied_feedback_ = false;
        KillTimer(hwnd, kTimerCopyResetId);
        InvalidateRect(hwnd, nullptr, FALSE);
      } else if (wp == kTimerCaretId) {
        if (editing_mirror_ && tab_ == UiTab::Settings) {
          mirror_caret_visible_ = !mirror_caret_visible_;
          InvalidateRect(hwnd, nullptr, FALSE);
        } else {
          KillTimer(hwnd, kTimerCaretId);
        }
      }
      return 0;
    case WM_KEYDOWN:
      if (handle_mirror_keydown(wp)) {
        return 0;
      }
      return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_CHAR:
      if (handle_mirror_char(wp)) {
        return 0;
      }
      return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_MOUSEMOVE: {
      const float s = dpi_scale(hwnd);
      main_mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / s;
      main_mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / s;
      if (main_mouse_down_ && tab_ == UiTab::Display &&
          topo_drag_candidate_id_ != 0) {
        const float dx = main_mouse_x_ - topo_drag_press_x_;
        const float dy = main_mouse_y_ - topo_drag_press_y_;
        if (!topo_dragging_ && std::hypot(dx, dy) >= 4.0F) {
          topo_dragging_ = true;
          topo_selected_display_id_ = topo_drag_candidate_id_;
          for (const auto& item : topo_drag_start_) {
            if (item.id == topo_drag_candidate_id_ && item.link_id != 0) {
              controller_.select_link(item.link_id);
              break;
            }
          }
        }
        if (topo_dragging_) {
          for (const auto& orig : topo_drag_start_) {
            if (orig.id == topo_drag_candidate_id_) {
              const double scale_safe = std::max(topo_viewport_.scale, 1e-6);
              const double cand_x =
                  orig.x + static_cast<double>(dx) / scale_safe;
              const double cand_y =
                  orig.y + static_cast<double>(dy) / scale_safe;
              auto snap = snap_dragged_display(
                  topo_drag_start_, topo_drag_candidate_id_, cand_x, cand_y);
              topo_preview_ = std::move(snap.items);
              topo_guides_ = std::move(snap.guides);
              topo_swap_preview_ = snap.is_swap;
              break;
            }
          }
          SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
          InvalidateRect(hwnd, nullptr, FALSE);
          return 0;
        }
      }
      const bool in_body =
          point_in_rect(main_mouse_x_, main_mouse_y_, right_viewport_rect_);
      bool over_tile = false;
      if (tab_ == UiTab::Display && in_body &&
          point_in_rect(main_mouse_x_, main_mouse_y_, topo_canvas_rect_)) {
        for (const auto& tr : topo_tile_rects_) {
          if (point_in_rect(main_mouse_x_, main_mouse_y_, tr.second)) {
            over_tile = true;
            break;
          }
        }
      }
      const bool over_clear_btn =
          tab_ == UiTab::Settings && editing_mirror_ &&
          mirror_clear_btn_valid_ &&
          point_in_rect(main_mouse_x_, main_mouse_y_, mirror_clear_btn_rect_);
      const bool over_input =
          tab_ == UiTab::Settings && in_body && mirror_box_valid_ &&
          !over_clear_btn &&
          point_in_rect(main_mouse_x_, main_mouse_y_, mirror_box_rect_);
      int hover_idx = -1;
      for (int i = static_cast<int>(main_hits_.size()) - 1; i >= 0; --i) {
        if (point_in_rect(main_mouse_x_, main_mouse_y_,
                          main_hits_[static_cast<std::size_t>(i)].rect)) {
          hover_idx = i;
          break;
        }
      }
      const bool over_hit = (hover_idx >= 0);
      LPCWSTR cursor_id = IDC_ARROW;
      if (over_tile) {
        cursor_id = IDC_SIZEALL;
      } else if (over_input) {
        cursor_id = IDC_IBEAM;
      } else if (over_hit) {
        cursor_id = IDC_HAND;
      }
      SetCursor(LoadCursorW(nullptr, cursor_id));
      if (main_mouse_down_ || hover_idx != main_hover_index_ ||
          over_tile != main_over_tile_ || over_input != main_over_input_) {
        main_hover_index_ = hover_idx;
        main_over_tile_ = over_tile;
        main_over_input_ = over_input;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    }
    case WM_LBUTTONDOWN: {
      const float s = dpi_scale(hwnd);
      main_mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / s;
      main_mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / s;
      main_mouse_down_ = true;
      topo_drag_candidate_id_ = 0;
      topo_dragging_ = false;
      const bool in_body =
          point_in_rect(main_mouse_x_, main_mouse_y_, right_viewport_rect_);
      if (editing_mirror_ && tab_ == UiTab::Settings) {
        const bool on_clear =
            mirror_clear_btn_valid_ &&
            point_in_rect(main_mouse_x_, main_mouse_y_, mirror_clear_btn_rect_);
        if (!on_clear && in_body && mirror_box_valid_ &&
            point_in_rect(main_mouse_x_, main_mouse_y_, mirror_box_rect_)) {
          const float local_x = main_mouse_x_ - (mirror_box_rect_.left + 12.0F);
          mirror_caret_ = mirror_hit_test_index(local_x);
          if ((GetKeyState(VK_SHIFT) & 0x8000) == 0) {
            mirror_sel_anchor_ = mirror_caret_;
          }
          main_mouse_down_ = false;
          reset_mirror_caret_blink();
          SetFocus(hwnd);
          InvalidateRect(hwnd, nullptr, FALSE);
          return 0;
        }
        if (!point_in_rect(main_mouse_x_, main_mouse_y_, mirror_row_rect_)) {
          cancel_mirror_edit();
        }
      }
      if (tab_ == UiTab::Display && in_body &&
          point_in_rect(main_mouse_x_, main_mouse_y_, topo_canvas_rect_)) {
        for (auto it = topo_tile_rects_.rbegin(); it != topo_tile_rects_.rend();
             ++it) {
          if (point_in_rect(main_mouse_x_, main_mouse_y_, it->second)) {
            topo_drag_candidate_id_ = it->first;
            topo_drag_press_x_ = main_mouse_x_;
            topo_drag_press_y_ = main_mouse_y_;
            topo_drag_start_ = topo_base_items_;
            break;
          }
        }
      }
      SetCapture(hwnd);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_LBUTTONUP: {
      const float s = dpi_scale(hwnd);
      main_mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / s;
      main_mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / s;
      const bool was_down = main_mouse_down_;
      main_mouse_down_ = false;
      ReleaseCapture();
      if (topo_drag_candidate_id_ != 0) {
        const std::uint32_t did = topo_drag_candidate_id_;
        const bool was_dragging = topo_dragging_;
        topo_drag_candidate_id_ = 0;
        topo_dragging_ = false;
        if (was_dragging && !topo_preview_.empty()) {
          if (did == kGhostPreviewDisplayId) {
            const TopologyDisplayItem* primary = nullptr;
            const TopologyDisplayItem* ghost = nullptr;
            for (const auto& item : topo_preview_) {
              if (item.is_primary) primary = &item;
              if (item.is_ghost_preview) ghost = &item;
            }
            if (primary != nullptr && ghost != nullptr) {
              const int code = infer_cardinal_position_code(*primary, *ghost);
              controller_.set_default_position(
                  static_cast<DisplayPosition>(std::clamp(code, 0, 3)));
            }
          } else {
            std::vector<TopologyDisplayItem> real_items;
            for (const auto& item : topo_preview_) {
              if (!item.is_ghost_preview) {
                real_items.push_back(item);
              }
            }
            const auto normalized = normalize_to_primary_origin(real_items);
            std::vector<MonitorPlacement> placements;
            placements.reserve(normalized.size());
            for (const auto& item : normalized) {
              MonitorPlacement mp;
              mp.handle = item.handle;
              mp.device_name = item.device_name;
              mp.left = static_cast<int>(std::llround(item.x));
              mp.top = static_cast<int>(std::llround(item.y));
              mp.primary = item.is_primary;
              placements.push_back(std::move(mp));
            }
            controller_.apply_display_layout(placements);
          }
        } else {
          topo_selected_display_id_ = did;
          for (const auto& item : topo_drag_start_) {
            if (item.id == did && item.link_id != 0) {
              controller_.select_link(item.link_id);
              break;
            }
          }
        }
        topo_preview_.clear();
        topo_guides_.clear();
        topo_swap_preview_ = false;
        refresh_now();
        return 0;
      }
      if (was_down) {
        for (auto it = main_hits_.rbegin(); it != main_hits_.rend(); ++it) {
          if (point_in_rect(main_mouse_x_, main_mouse_y_, it->rect)) {
            auto fn = it->action;
            fn();
            break;
          }
        }
      }
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_MOUSEWHEEL: {
      const int delta = GET_WHEEL_DELTA_WPARAM(wp);
      right_scroll_y_ = std::clamp(
          right_scroll_y_ - static_cast<float>(delta) * 0.45F, 0.0F,
          right_max_scroll_);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case kMsgTrayIcon:
      if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK) {
        toggle_tray_popover();
      } else if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) {
        show_tray_context_menu();
      }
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
        controller_.handle_system_resume();
      }
      return TRUE;
    case WM_DEVICECHANGE:
      controller_.notify_device_change();
      return TRUE;
    case WM_CLOSE:
      if (!quitting_ && tray_added_) {
        ShowWindow(hwnd, SW_HIDE);
        update_refresh_timer();
        return 0;
      }
      request_quit();
      return 0;
    case WM_QUERYENDSESSION:
    case WM_ENDSESSION:
      if (msg == WM_ENDSESSION && wp != 0) {
        request_quit();
      }
      return TRUE;
    default:
      return DefWindowProcW(hwnd, msg, wp, lp);
  }
}

}  // namespace deskmate::windows::studio_ui

namespace deskmate::windows {

int run_studio_ui(HostController& controller) {
  studio_ui::StudioWindowController app(controller);
  return app.run();
}

}  // namespace deskmate::windows

#endif
