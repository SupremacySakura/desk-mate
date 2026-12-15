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
      std::min(avail_w, static_cast<int>(std::lround(1060.0F * scale)));
  const int win_h =
      std::min(avail_h, static_cast<int>(std::lround(680.0F * scale)));
  const int pos_x = work.left + ((work.right - work.left) - win_w) / 2;
  const int pos_y = work.top + ((work.bottom - work.top) - win_h) / 2;

  main_hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"桌伴副屏",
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
  clipboard_listener_added_ = (AddClipboardFormatListener(main_hwnd_) != FALSE);

  DEV_BROADCAST_DEVICEINTERFACE_W dbdi{};
  dbdi.dbcc_size = sizeof(dbdi);
  dbdi.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
  dbdi.dbcc_classguid = kUsbDeviceInterfaceGuid;
  usb_notify_ = RegisterDeviceNotificationW(main_hwnd_, &dbdi,
                                            DEVICE_NOTIFY_WINDOW_HANDLE);

  popover_hwnd_ = CreateWindowExW(
      WS_EX_TOOLWINDOW | WS_EX_TOPMOST, pwc.lpszClassName, L"桌伴副屏托盘",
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
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE &&
        open_device_menu_.has_value()) {
      close_device_dropdown();
      continue;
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
    if (clipboard_listener_added_) {
      RemoveClipboardFormatListener(main_hwnd_);
      clipboard_listener_added_ = false;
    }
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
  wcsncpy_s(nid.szTip, L"桌伴副屏", _TRUNCATE);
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
  const std::wstring tip = utf8_to_wide("桌伴副屏 · " + state_.badge);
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
  AppendMenuW(menu, MF_STRING, kCmdTrayQuit, L"退出桌伴副屏");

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
  topo_drag_group_ids_.clear();
  topo_dragging_ = false;
  topo_dragging_group_ = false;
  topo_preview_.clear();
  topo_guides_.clear();
  topo_swap_preview_ = false;
  topo_canvas_rect_ = D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F);
  topo_refresh_btn_rect_ = D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F);
  topo_group_box_valid_ = false;
  topo_tile_rects_.clear();
  main_over_tile_ = false;
}

void StudioWindowController::copy_diagnostic() {
  copy_to_clipboard(main_hwnd_, controller_.diagnostic_text());
  copied_feedback_ = true;
  SetTimer(main_hwnd_, kTimerCopyResetId, 1800, nullptr);
  InvalidateRect(main_hwnd_, nullptr, FALSE);
}

void StudioWindowController::handle_clipboard_update() {
  if (!controller_.should_capture_local_clipboard()) {
    return;
  }
  if (IsClipboardFormatAvailable(CF_UNICODETEXT) == FALSE) {
    return;
  }
  bool opened = false;
  for (int attempt = 0; attempt < 5; ++attempt) {
    if (OpenClipboard(main_hwnd_) != FALSE) {
      opened = true;
      break;
    }
    Sleep(10);
  }
  if (!opened) {
    return;
  }
  std::wstring wide;
  bool too_large = false;
  HANDLE hdata = GetClipboardData(CF_UNICODETEXT);
  if (hdata != nullptr) {
    const SIZE_T block_bytes = GlobalSize(hdata);
    const std::size_t max_wchars = block_bytes / sizeof(wchar_t);
    if (max_wchars > 0U) {
      const auto* ptr = static_cast<const wchar_t*>(GlobalLock(hdata));
      if (ptr != nullptr) {
        // Bounded scan up to GlobalSize/sizeof(wchar_t) (guards non-NUL
        // blocks) and kClipboardMaxUtf8Bytes + 1 (every non-NUL wchar_t yields
        // >= 1 UTF-8 byte, avoiding multi-MB UI-thread copies/conversions).
        const std::size_t scan_limit = std::min<std::size_t>(
            max_wchars, deskmate::protocol::kClipboardMaxUtf8Bytes + 1U);
        const std::size_t wlen = ::wcsnlen(ptr, scan_limit);
        if (wlen > deskmate::protocol::kClipboardMaxUtf8Bytes) {
          too_large = true;
        } else if (wlen > 0U) {
          wide.assign(ptr, wlen);
        }
        GlobalUnlock(hdata);
      }
    }
  }
  CloseClipboard();
  if (too_large) {
    controller_.notify_clipboard_too_large();
    refresh_now();
    return;
  }
  if (!wide.empty()) {
    controller_.on_local_clipboard_text(wide_to_utf8(wide));
    refresh_now();
  }
}

void StudioWindowController::sync_clipboard_toast_state() {
  if (state_.clipboard_toast_seq == last_clipboard_toast_seq_) {
    return;
  }
  last_clipboard_toast_seq_ = state_.clipboard_toast_seq;
  const bool visible = main_hwnd_ != nullptr &&
                       IsWindowVisible(main_hwnd_) != FALSE &&
                       IsIconic(main_hwnd_) == FALSE;
  if (visible && !state_.clipboard_toast_text.empty()) {
    active_clipboard_toast_text_ = state_.clipboard_toast_text;
    active_clipboard_toast_warning_ = state_.clipboard_toast_warning;
    SetTimer(main_hwnd_, kTimerClipboardToastId, 1500, nullptr);
  } else {
    active_clipboard_toast_text_.clear();
  }
}

void StudioWindowController::draw_clipboard_toast(const RenderTarget& t,
                                                  float win_w, float win_h) {
  if (active_clipboard_toast_text_.empty()) {
    return;
  }
  const ThemePalette& p = *t.theme;
  const float right_x = 288.0F;
  const float right_w = std::max(320.0F, win_w - right_x);
  const float max_pw = std::max(180.0F, right_w - 48.0F);
  const D2D1_SIZE_F sz =
      res_.measure(active_clipboard_toast_text_, f_ui_11_b_.Get(), max_pw);
  const float pill_w = std::min(max_pw, std::ceil(sz.width) + 38.0F);
  const float pill_h = 30.0F;
  const float bottom_pad = (root_mode_ == RootMode::Home) ? 66.0F : 24.0F;
  const float left = right_x + (right_w - pill_w) * 0.5F;
  const float bottom = win_h - bottom_pad;
  const float top = bottom - pill_h;
  const D2D1_RECT_F r = D2D1::RectF(left, top, left + pill_w, bottom);

  t.fill_round(D2D1::RectF(r.left, r.top + 2.0F, r.right, r.bottom + 3.0F),
               pill_h * 0.5F,
               D2D1::ColorF(0.0F, 0.0F, 0.0F, p.dark ? 0.30F : 0.08F));
  t.fill_round(r, pill_h * 0.5F,
               active_clipboard_toast_warning_ ? p.warning_wash : p.surface);
  t.stroke_round(
      r, pill_h * 0.5F,
      active_clipboard_toast_warning_ ? p.warning_border : p.hairline, 1.0F);
  t.fill_circle(r.left + 14.0F, (r.top + r.bottom) * 0.5F, 3.0F,
                active_clipboard_toast_warning_ ? p.warning : p.positive);
  t.draw_text(active_clipboard_toast_text_,
              D2D1::RectF(r.left + 23.0F, r.top, r.right - 12.0F, r.bottom),
              f_ui_11_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
}

void StudioWindowController::refresh_now() {
  state_ = controller_.snapshot_ui_state();
  sync_clipboard_toast_state();
  // If selected device session disappeared, fall back to local host
  if (topo_selected_device_link_id_ != 0) {
    bool found = false;
    for (const auto& s : state_.active_sessions) {
      if (s.link_id == topo_selected_device_link_id_) {
        found = true;
        break;
      }
    }
    if (!found) {
      topo_selected_device_link_id_ = 0;
    }
  }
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
  KillTimer(main_hwnd_, kTimerPowerResumeId);
  KillTimer(main_hwnd_, kTimerCopySummaryResetId);
  KillTimer(main_hwnd_, kTimerClipboardToastId);
  if (clipboard_listener_added_ && main_hwnd_ != nullptr) {
    RemoveClipboardFormatListener(main_hwnd_);
    clipboard_listener_added_ = false;
  }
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

void StudioWindowController::paint_main() {
  if (!ensure_main_rt()) {
    return;
  }
  const ThemePalette& p = theme_;
  const D2D1_SIZE_F sz = main_rt_->GetSize();
  main_hits_.clear();
  topo_canvas_rect_ = D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F);
  topo_refresh_btn_rect_ = D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F);
  topo_group_box_valid_ = false;
  topo_tile_rects_.clear();
  mirror_box_valid_ = false;
  mirror_clear_btn_valid_ = false;
  mirror_row_rect_ = D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F);
  rename_box_valid_ = false;

  std::vector<HitRegion> overlay_hits;
  RenderTarget t{main_rt_.Get(), main_brush_.Get(), &res_, &p, &main_hits_,
                 main_mouse_x_, main_mouse_y_, main_mouse_down_};

  main_rt_->BeginDraw();

  // Seamless Oink-style outer shell using p.shell
  t.fill_rect(D2D1::RectF(0.0F, 0.0F, sz.width, sz.height), p.shell);

  const float sidebar_w = 288.0F;
  const float footer_h = 44.0F;
  const float top_pad = 16.0F;

  // 1. Left Sidebar Scrollable Region (NO vertical divider!)
  const D2D1_RECT_F side_clip =
      D2D1::RectF(0.0F, top_pad, sidebar_w, std::max(top_pad + 1.0F, sz.height - footer_h));
  sidebar_viewport_rect_ = side_clip;
  main_rt_->PushAxisAlignedClip(side_clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  t.hit_clip = side_clip;

  float side_end_y = top_pad - sidebar_scroll_y_;
  if (root_mode_ == RootMode::Home) {
    side_end_y = draw_home_sidebar(t, 0.0F, side_end_y, sidebar_w);
  } else {
    side_end_y = draw_settings_sidebar(t, 0.0F, side_end_y, sidebar_w);
  }

  const float side_total_h =
      std::max(0.0F, side_end_y - (top_pad - sidebar_scroll_y_));
  const float side_view_h = std::max(1.0F, side_clip.bottom - side_clip.top);
  sidebar_max_scroll_ = std::max(0.0F, side_total_h - side_view_h + 8.0F);
  if (sidebar_scroll_y_ > sidebar_max_scroll_) {
    sidebar_scroll_y_ = sidebar_max_scroll_;
  }
  t.hit_clip.reset();
  main_rt_->PopAxisAlignedClip();

  // 2. Pinned Bottom-Left Sidebar Footer (Refresh -> Settings -> Power + Version)
  draw_sidebar_footer(t, 0.0F, sz.height - footer_h, sidebar_w, footer_h);

  // 3. Right Main Pane (Wrapped Topology on Home, Categorized Cards on Settings)
  const float right_x = sidebar_w;
  const float right_w = std::max(320.0F, sz.width - right_x);
  const float pad_top = 16.0F;
  const float pad_left = (root_mode_ == RootMode::Home) ? 12.0F : 28.0F;
  const float pad_right = (root_mode_ == RootMode::Home) ? 16.0F : 28.0F;
  const float pad_bottom = 16.0F;

  const D2D1_RECT_F right_clip =
      D2D1::RectF(right_x, 0.0F, sz.width, sz.height);
  right_viewport_rect_ = right_clip;
  main_rt_->PushAxisAlignedClip(right_clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  t.hit_clip = right_clip;

  const float content_x = right_x + pad_left;
  const float content_w = std::max(260.0F, right_w - pad_left - pad_right);
  const float avail_h = std::max(280.0F, sz.height - pad_top - pad_bottom);

  float right_end_y = pad_top - right_scroll_y_;
  if (root_mode_ == RootMode::Home) {
    right_scroll_y_ = 0.0F;
    right_max_scroll_ = 0.0F;
    right_end_y = draw_home_canvas_pane(t, content_x, pad_top, content_w, avail_h);
  } else {
    right_end_y = draw_settings_detail_pane(t, content_x, right_end_y, content_w);
    const float total_h =
        std::max(0.0F, right_end_y - (pad_top - right_scroll_y_));
    const float view_h = std::max(1.0F, sz.height - pad_top - pad_bottom);
    right_max_scroll_ = std::max(0.0F, total_h - view_h + 16.0F);
    if (right_scroll_y_ > right_max_scroll_) {
      right_scroll_y_ = right_max_scroll_;
    }
    if (right_max_scroll_ > 0.0F) {
      const float bar_h =
          std::max(30.0F, view_h * (view_h / (view_h + right_max_scroll_)));
      const float bar_y =
          pad_top + (view_h - bar_h) * (right_scroll_y_ / right_max_scroll_);
      t.fill_round(
          D2D1::RectF(sz.width - 8.0F, bar_y, sz.width - 3.0F, bar_y + bar_h),
          2.5F, p.hairline);
    }
  }

  t.hit_clip.reset();
  main_rt_->PopAxisAlignedClip();

  // 4. Custom Device Dropdown Overlay (topmost z-order, zero native menu)
  if (open_device_menu_.has_value()) {
    RenderTarget ot{main_rt_.Get(), main_brush_.Get(), &res_, &p,
                    &overlay_hits,  main_mouse_x_,     main_mouse_y_,
                    main_mouse_down_};
    draw_device_dropdown_overlay(ot, sz.width, sz.height);
    main_hits_.insert(main_hits_.end(),
                      std::make_move_iterator(overlay_hits.begin()),
                      std::make_move_iterator(overlay_hits.end()));
  }

  // 5. Non-intrusive Quiet Squircle Clipboard Toast Capsule
  if (!active_clipboard_toast_text_.empty()) {
    RenderTarget tt{main_rt_.Get(), main_brush_.Get(), &res_, &p,
                    nullptr,        main_mouse_x_,     main_mouse_y_,
                    false};
    draw_clipboard_toast(tt, sz.width, sz.height);
  }

  // Inline rename EDIT control inside left sidebar
  if (rename_edit_ != nullptr && !renaming_device_id_.empty()) {
    const bool rename_in_bounds = rename_box_valid_ &&
                                  rename_box_rect_.top >= side_clip.top &&
                                  rename_box_rect_.bottom <= side_clip.bottom;
    if (root_mode_ == RootMode::Home && rename_in_bounds) {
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
  const float right_reserve = state_.can_retry ? 390.0F : 276.0F;
  t.draw_text("实时查看 USB AOA 链路、编码器协商与触控注入快照。",
              D2D1::RectF(x, y + 6.0F, x + std::max(120.0F, w - right_reserve),
                          y + 28.0F),
              f_ui_11_.Get(), p.ink_secondary);
  draw_primary_button(
      t, x + w - 136.0F, y,
      copied_feedback_ ? "已复制到剪贴板" : "复制全部日志", f_ui_12_.Get(),
      [this] { copy_diagnostic(); }, 136.0F);
  draw_secondary_button(
      t, x + w - 268.0F, y + 1.0F,
      copied_summary_feedback_ ? "已复制摘要" : "复制诊断摘要", f_ui_11_b_.Get(),
      [this] {
        const std::string text = !state_.fault_summary.empty()
                                     ? state_.fault_summary
                                     : controller_.diagnostic_text();
        copy_to_clipboard(main_hwnd_, text);
        copied_summary_feedback_ = true;
        SetTimer(main_hwnd_, kTimerCopySummaryResetId, 1800, nullptr);
        InvalidateRect(main_hwnd_, nullptr, FALSE);
      },
      124.0F);
  if (state_.can_retry) {
    draw_secondary_button(t, x + w - 384.0F, y + 1.0F, "重新建立连接",
                          f_ui_11_b_.Get(), [this] {
                            controller_.retry();
                            refresh_now();
                          }, 108.0F);
  }
  y += 42.0F;

  if (!state_.fault_kind.empty() && state_.fault_kind != "none" &&
      !state_.fault_title.empty()) {
    const float msg_w = std::max(160.0F, w - 32.0F);
    const float msg_h = std::max(
        20.0F, std::ceil(res_.measure(state_.fault_message, f_ui_11_.Get(),
                                      msg_w)
                             .height));
    const float banner_h = std::max(60.0F, 38.0F + msg_h);
    const D2D1_RECT_F banner = D2D1::RectF(x, y, x + w, y + banner_h);
    t.fill_round(banner, 18.0F,
                 state_.fault_is_warning ? p.warning_wash : p.surface);
    if (!state_.fault_is_warning) {
      t.stroke_round(banner, 18.0F, p.hairline, 1.0F);
    }
    t.draw_text(state_.fault_title,
                D2D1::RectF(x + 16.0F, y + 10.0F, x + w - 16.0F, y + 28.0F),
                f_ui_12_b_.Get(), p.ink);
    t.draw_text(state_.fault_message,
                D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 16.0F,
                            y + banner_h - 8.0F),
                f_ui_11_.Get(), p.ink_secondary);
    y += banner_h + 12.0F;
  }

  const float log_h = std::max(
      260.0F,
      std::ceil(res_.measure(state_.diagnostic, f_mono_10_.Get(), w - 32.0F)
                    .height) +
          32.0F);
  const D2D1_RECT_F box = D2D1::RectF(x, y, x + w, y + log_h);
  t.fill_round(box, 18.0F, p.surface);
  t.stroke_round(box, 18.0F, p.hairline, 1.0F);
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
  const ThemePalette& p = *t.theme;
  t.fill_round(D2D1::RectF(x, y, x + w, y + 32.0F), 10.0F, p.subtle);
  const DisplayPosition poses[] = {DisplayPosition::Right,
                                   DisplayPosition::Left, DisplayPosition::Top,
                                   DisplayPosition::Bottom};
  const float inset = 3.0F;
  const float gap = 2.0F;
  const float seg_w = (w - inset * 2.0F - gap * 3.0F) / 4.0F;
  for (int i = 0; i < 4; ++i) {
    const float sx = x + inset + i * (seg_w + gap);
    const bool active = (current == poses[i]);
    draw_segment_option(t, D2D1::RectF(sx, y + inset, sx + seg_w, y + 32.0F - inset),
                        display_position_short_label(poses[i]), active,
                        active ? f_ui_11_b_.Get() : f_ui_11_.Get(),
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
      mmi->ptMinTrackSize.x = static_cast<LONG>(std::lround(900.0F * s));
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
        if ((state_.update.restart_requested ||
             state_.elevated_restart_requested) &&
            !quitting_) {
          request_quit();
        }
      } else if (wp == kTimerCopyResetId) {
        copied_feedback_ = false;
        KillTimer(hwnd, kTimerCopyResetId);
        InvalidateRect(hwnd, nullptr, FALSE);
      } else if (wp == kTimerCopySummaryResetId) {
        copied_summary_feedback_ = false;
        KillTimer(hwnd, kTimerCopySummaryResetId);
        InvalidateRect(hwnd, nullptr, FALSE);
      } else if (wp == kTimerClipboardToastId) {
        active_clipboard_toast_text_.clear();
        KillTimer(hwnd, kTimerClipboardToastId);
        InvalidateRect(hwnd, nullptr, FALSE);
      } else if (wp == kTimerPowerResumeId) {
        KillTimer(hwnd, kTimerPowerResumeId);
        controller_.handle_system_resume();
        refresh_now();
      } else if (wp == kTimerCaretId) {
        if (editing_mirror_ && root_mode_ == RootMode::Settings &&
            settings_section_ == SettingsSection::Updates) {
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
      if (main_mouse_down_ && root_mode_ == RootMode::Home &&
          (topo_drag_candidate_id_ != 0 || !topo_drag_group_ids_.empty())) {
        const float dx = main_mouse_x_ - topo_drag_press_x_;
        const float dy = main_mouse_y_ - topo_drag_press_y_;
        const double scale_safe = std::max(topo_viewport_.scale, 1e-6);
        if (!topo_drag_group_ids_.empty()) {
          if (!topo_dragging_group_ && std::hypot(dx, dy) >= 4.0F) {
            topo_dragging_group_ = true;
          }
          if (topo_dragging_group_) {
            auto snap = snap_dragged_group(
                topo_drag_start_, topo_drag_group_ids_,
                static_cast<double>(dx) / scale_safe,
                static_cast<double>(dy) / scale_safe);
            topo_preview_ = std::move(snap.items);
            topo_guides_ = std::move(snap.guides);
            topo_swap_preview_ = snap.is_swap;
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
          }
        } else if (topo_drag_candidate_id_ != 0) {
          if (!topo_dragging_ && std::hypot(dx, dy) >= 4.0F) {
            topo_dragging_ = true;
            topo_selected_display_id_ = topo_drag_candidate_id_;
            for (const auto& item : topo_drag_start_) {
              if (item.id == topo_drag_candidate_id_) {
                if (item.is_deskmate_virtual && item.link_id != 0) {
                  topo_selected_device_link_id_ = item.link_id;
                  controller_.select_link(item.link_id);
                } else if (!item.is_deskmate_virtual) {
                  topo_selected_device_link_id_ = 0;
                }
                break;
              }
            }
          }
          if (topo_dragging_) {
            for (const auto& orig : topo_drag_start_) {
              if (orig.id == topo_drag_candidate_id_) {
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
      }

      const bool in_body =
          point_in_rect(main_mouse_x_, main_mouse_y_, right_viewport_rect_);
      bool over_tile = false;
      if (root_mode_ == RootMode::Home && !open_device_menu_.has_value() &&
          in_body &&
          point_in_rect(main_mouse_x_, main_mouse_y_, topo_canvas_rect_) &&
          !point_in_rect(main_mouse_x_, main_mouse_y_,
                         topo_refresh_btn_rect_)) {
        for (const auto& tr : topo_tile_rects_) {
          if (point_in_rect(main_mouse_x_, main_mouse_y_, tr.second)) {
            over_tile = true;
            break;
          }
        }
        if (!over_tile && topo_group_box_valid_ &&
            point_in_rect(main_mouse_x_, main_mouse_y_, topo_group_box_rect_)) {
          over_tile = true;
        }
      }
      const bool in_updates =
          (root_mode_ == RootMode::Settings &&
           settings_section_ == SettingsSection::Updates);
      const bool over_clear_btn =
          in_updates && editing_mirror_ && mirror_clear_btn_valid_ &&
          point_in_rect(main_mouse_x_, main_mouse_y_, mirror_clear_btn_rect_);
      const bool over_input =
          in_updates && in_body && mirror_box_valid_ && !over_clear_btn &&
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

      // Clicking outside the open custom dropdown dismisses it immediately
      if (open_device_menu_.has_value() &&
          !point_in_rect(main_mouse_x_, main_mouse_y_, open_menu_panel_rect_) &&
          !point_in_rect(main_mouse_x_, main_mouse_y_,
                         open_device_menu_->anchor_rect)) {
        close_device_dropdown();
        return 0;
      }

      main_mouse_down_ = true;
      topo_drag_candidate_id_ = 0;
      topo_drag_group_ids_.clear();
      topo_dragging_ = false;
      topo_dragging_group_ = false;
      const bool in_body =
          point_in_rect(main_mouse_x_, main_mouse_y_, right_viewport_rect_);
      if (editing_mirror_ && root_mode_ == RootMode::Settings &&
          settings_section_ == SettingsSection::Updates) {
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
      if (root_mode_ == RootMode::Home && !open_device_menu_.has_value() &&
          in_body &&
          point_in_rect(main_mouse_x_, main_mouse_y_, topo_canvas_rect_) &&
          !point_in_rect(main_mouse_x_, main_mouse_y_,
                         topo_refresh_btn_rect_)) {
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
        if (topo_drag_candidate_id_ == 0 && topo_group_box_valid_ &&
            point_in_rect(main_mouse_x_, main_mouse_y_, topo_group_box_rect_)) {
          topo_drag_group_ids_ = selected_group_display_ids(topo_base_items_);
          topo_drag_press_x_ = main_mouse_x_;
          topo_drag_press_y_ = main_mouse_y_;
          topo_drag_start_ = topo_base_items_;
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

      if (!topo_drag_group_ids_.empty()) {
        const bool was_dragging = topo_dragging_group_;
        topo_drag_group_ids_.clear();
        topo_dragging_group_ = false;
        if (was_dragging && !topo_preview_.empty()) {
          std::vector<TopologyDisplayItem> real_items;
          for (const auto& item : topo_preview_) {
            if (!item.is_ghost_preview) real_items.push_back(item);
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
        topo_preview_.clear();
        topo_guides_.clear();
        topo_swap_preview_ = false;
        refresh_now();
        return 0;
      }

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
            if (item.id == did) {
              if (item.is_deskmate_virtual && item.link_id != 0) {
                topo_selected_device_link_id_ = item.link_id;
                controller_.select_link(item.link_id);
              } else if (!item.is_deskmate_virtual) {
                topo_selected_device_link_id_ = 0;
              }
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
      if (point_in_rect(main_mouse_x_, main_mouse_y_, sidebar_viewport_rect_)) {
        sidebar_scroll_y_ = std::clamp(
            sidebar_scroll_y_ - static_cast<float>(delta) * 0.45F, 0.0F,
            sidebar_max_scroll_);
      } else {
        right_scroll_y_ = std::clamp(
            right_scroll_y_ - static_cast<float>(delta) * 0.45F, 0.0F,
            right_max_scroll_);
      }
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
        KillTimer(hwnd, kTimerPowerResumeId);
        controller_.handle_host_event(deskmate::protocol::HostEvent::WillSleep);
      } else if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) {
        SetTimer(hwnd, kTimerPowerResumeId, 1200, nullptr);
      }
      return TRUE;
    case WM_DEVICECHANGE:
      controller_.notify_device_change();
      return TRUE;
    case WM_CLIPBOARDUPDATE:
      handle_clipboard_update();
      return 0;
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
