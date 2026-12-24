#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

namespace {

constexpr wchar_t kPerfWindowClassName[] = L"DeskMateOinkPerfWindow";
constexpr float kPerfStandardH = 236.0F;
constexpr float kPerfHeaderH = 35.0F;

float perf_dpi_scale(HWND hwnd) {
  if (hwnd != nullptr) {
    if (const UINT dpi = GetDpiForWindow(hwnd); dpi > 0) {
      return static_cast<float>(dpi) / 96.0F;
    }
  }
  return 1.0F;
}

BOOL CALLBACK collect_monitor_work_area(HMONITOR monitor, HDC, LPRECT,
                                        LPARAM lp) {
  auto* areas = reinterpret_cast<std::vector<PerfRect>*>(lp);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (GetMonitorInfoW(monitor, &mi) != FALSE) {
    areas->push_back(PerfRect{mi.rcWork.left, mi.rcWork.top, mi.rcWork.right,
                              mi.rcWork.bottom});
  }
  return TRUE;
}

std::vector<PerfRect> enumerate_monitor_work_areas() {
  std::vector<PerfRect> areas;
  EnumDisplayMonitors(nullptr, nullptr, &collect_monitor_work_area,
                      reinterpret_cast<LPARAM>(&areas));
  if (areas.empty()) {
    RECT wa{};
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0) != FALSE) {
      areas.push_back(PerfRect{wa.left, wa.top, wa.right, wa.bottom});
    }
  }
  return areas;
}

std::string build_spec_summary(const ActiveSessionView& sv) {
  std::string spec;
  if (!sv.codec_label.empty()) {
    spec = sv.codec_label;
  }
  const std::string pix =
      (sv.pixel_format_label.find("P010") != std::string::npos) ? "P010"
                                                                : "NV12";
  if (!spec.empty()) {
    spec += " · " + pix;
  } else {
    spec = pix;
  }
  if (!sv.stream_summary.empty()) {
    // Prefer compact resolution@hz from stream_summary if present.
    std::string detail = sv.stream_summary;
    const auto sp = detail.find(' ');
    if (sp != std::string::npos && sp + 1 < detail.size()) {
      detail = detail.substr(sp + 1);
    }
    if (!detail.empty()) {
      spec += " · " + detail;
    }
  } else if (sv.target_refresh_hz > 0) {
    spec += " · @" + std::to_string(sv.target_refresh_hz) + "Hz";
  }
  return spec;
}

std::string build_channel_label(const ActiveSessionView* target) {
  if (target == nullptr) {
    return "未连接";
  }
  if (!target->is_lan) {
    return "USB 有线";
  }
  if (target->transport_label.find("USB 共享网络") != std::string::npos) {
    return target->transport_label;
  }
  if (target->transport_label.find("UDP") != std::string::npos) {
    return "Wi-Fi UDP+FEC";
  }
  return "Wi-Fi TCP";
}

std::string build_channel_short(const ActiveSessionView* target) {
  if (target == nullptr) {
    return "离线";
  }
  return target->is_lan ? "LAN" : "USB";
}

void draw_small_chevron(const RenderTarget& t, float cx, float cy, bool down,
                        D2D1_COLOR_F color) {
  const float dx = 3.2F;
  const float dy = down ? 1.8F : -1.8F;
  t.line(cx - dx, cy - dy * 0.6F, cx, cy + dy, color, 1.3F);
  t.line(cx, cy + dy, cx + dx, cy - dy * 0.6F, color, 1.3F);
}

}  // namespace

StudioPerfWindow::StudioPerfWindow(HostController& controller,
                                   StudioRenderer& renderer)
    : controller_(controller), res_(renderer) {}

StudioPerfWindow::~StudioPerfWindow() { destroy(); }

void StudioPerfWindow::init_fonts() {
  if (f_ui_10_ != nullptr) {
    return;
  }
  f_ui_9_ = res_.make_format(9.0F);
  f_ui_10_ = res_.make_format(10.0F);
  f_ui_11_ = res_.make_format(11.0F);
  f_ui_11_b_ = res_.make_format(11.0F, false, true);
  f_mono_9_ = res_.make_format(9.0F, true);
  f_mono_10_ = res_.make_format(10.0F, true);
  f_mono_11_b_ = res_.make_format(11.0F, true, true);
  f_mono_16_b_ = res_.make_format(15.0F, true, true);
}

bool StudioPerfWindow::ensure_rt() {
  if (hwnd_ == nullptr || res_.d2d_factory_ == nullptr) {
    return false;
  }
  RECT rc{};
  GetClientRect(hwnd_, &rc);
  const UINT32 w = static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left));
  const UINT32 h = static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top));
  if (rt_ == nullptr) {
    D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties();
    const float dpi = perf_dpi_scale(hwnd_) * 96.0F;
    rtp.dpiX = dpi;
    rtp.dpiY = dpi;
    D2D1_HWND_RENDER_TARGET_PROPERTIES hrtp =
        D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(w, h));
    if (FAILED(res_.d2d_factory_->CreateHwndRenderTarget(rtp, hrtp,
                                                         rt_.GetAddressOf()))) {
      return false;
    }
    rt_->CreateSolidColorBrush(theme_.text, brush_.GetAddressOf());
  } else {
    const float dpi = perf_dpi_scale(hwnd_) * 96.0F;
    float cur_dx = 0.0F;
    float cur_dy = 0.0F;
    rt_->GetDpi(&cur_dx, &cur_dy);
    if (std::fabs(cur_dx - dpi) > 0.5F || std::fabs(cur_dy - dpi) > 0.5F) {
      rt_->SetDpi(dpi, dpi);
    }
    rt_->Resize(D2D1::SizeU(w, h));
  }
  return rt_ != nullptr && brush_ != nullptr;
}

void StudioPerfWindow::apply_topmost() {
  if (hwnd_ == nullptr) {
    return;
  }
  SetWindowPos(hwnd_, pinned_ ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void StudioPerfWindow::clamp_to_work_area() {
  if (hwnd_ == nullptr) {
    return;
  }
  RECT wr{};
  if (GetWindowRect(hwnd_, &wr) == FALSE) {
    return;
  }
  const int w = std::max<int>(1, wr.right - wr.left);
  const int h = std::max<int>(1, wr.bottom - wr.top);
  const auto areas = enumerate_monitor_work_areas();
  const PerfPoint clamped =
      clamp_perf_window_origin(wr.left, wr.top, w, h, areas);
  if (clamped.x != wr.left || clamped.y != wr.top) {
    SetWindowPos(hwnd_, nullptr, clamped.x, clamped.y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  }
}

void StudioPerfWindow::resize_for_mode() {
  if (hwnd_ == nullptr) {
    return;
  }
  const PerfWindowMode mode =
      compact_ ? PerfWindowMode::Mini
               : (details_expanded_ ? PerfWindowMode::Details
                                    : PerfWindowMode::Standard);
  const float dpi = perf_dpi_scale(hwnd_) * 96.0F;
  if (rt_ != nullptr) {
    rt_->SetDpi(dpi, dpi);
  }
  const PerfSize px = perf_window_pixel_size_for_dpi(mode, dpi);
  RECT wr{};
  GetWindowRect(hwnd_, &wr);
  // Anchor top-right corner when switching between mini / standard / details.
  const PerfRect suggested{wr.right - px.width, wr.top, wr.right,
                           wr.top + px.height};
  const PerfRect resolved = resolve_perf_window_rect_on_dpi_change(
      mode, dpi, suggested, enumerate_monitor_work_areas());
  SetWindowPos(hwnd_, pinned_ ? HWND_TOPMOST : HWND_NOTOPMOST, resolved.left,
               resolved.top, resolved.right - resolved.left,
               resolved.bottom - resolved.top, SWP_NOACTIVATE);
  controller_.set_perf_window_position(resolved.left, resolved.top);
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void StudioPerfWindow::sync_preferences(bool pinned, bool compact,
                                        bool details_expanded) {
  const bool pin_changed = (pinned_ != pinned);
  const bool mode_changed =
      (compact_ != compact) || (details_expanded_ != details_expanded);
  pinned_ = pinned;
  compact_ = compact;
  details_expanded_ = details_expanded;
  if (hwnd_ != nullptr) {
    if (mode_changed) {
      resize_for_mode();
    } else if (pin_changed) {
      apply_topmost();
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
}

void StudioPerfWindow::update_theme(const ThemePalette& theme) {
  theme_ = theme;
  if (hwnd_ != nullptr) {
    const BOOL dark = theme_.dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, kDwmUseImmersiveDarkMode, &dark, sizeof(dark));
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
}

void StudioPerfWindow::toggle(HWND owner_hwnd, const ThemePalette& theme) {
  if (is_visible()) {
    hide();
  } else {
    show(owner_hwnd, theme);
  }
}

void StudioPerfWindow::show(HWND owner_hwnd, const ThemePalette& theme) {
  theme_ = theme;
  init_fonts();

  static bool class_registered = false;
  if (!class_registered) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &StudioPerfWindow::wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kPerfWindowClassName;
    if (RegisterClassExW(&wc) != 0 ||
        GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
      class_registered = true;
    }
  }

  state_ = controller_.snapshot_ui_state();
  pinned_ = state_.perf_window_pinned;
  compact_ = state_.perf_window_compact;
  details_expanded_ = state_.perf_window_details_expanded;

  const auto areas = enumerate_monitor_work_areas();
  const PerfWindowMode mode =
      compact_ ? PerfWindowMode::Mini
               : (details_expanded_ ? PerfWindowMode::Details
                                    : PerfWindowMode::Standard);
  if (hwnd_ == nullptr) {
    const float dpi = perf_dpi_scale(owner_hwnd) * 96.0F;
    const PerfSize px = perf_window_pixel_size_for_dpi(mode, dpi);
    const int w_px = px.width;
    const int h_px = px.height;

    int raw_x = 0;
    int raw_y = 0;
    if (state_.perf_window_has_pos) {
      raw_x = state_.perf_window_x;
      raw_y = state_.perf_window_y;
    } else if (!areas.empty()) {
      raw_x = std::max<int>(areas.front().left + 16,
                            areas.front().right - w_px - 24);
      raw_y = areas.front().top + 24;
    }
    const PerfPoint clamped =
        clamp_perf_window_origin(raw_x, raw_y, w_px, h_px, areas);

    // Independent unowned popup so it survives main window hide-to-tray!
    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | (pinned_ ? WS_EX_TOPMOST : 0),
        kPerfWindowClassName, L"DeskMate 性能监测",
        WS_POPUP | WS_CLIPCHILDREN, clamped.x, clamped.y, w_px, h_px, nullptr,
        nullptr, GetModuleHandleW(nullptr), this);
    if (hwnd_ == nullptr) {
      return;
    }
    const DWORD corner = kDwmCornerRound;
    DwmSetWindowAttribute(hwnd_, kDwmWindowCornerPreference, &corner,
                          sizeof(corner));
  }

  // Always re-sync pixel size and work-area clamp using the window's actual
  // monitor DPI (never trust owner_hwnd DPI across mixed-DPI monitors).
  {
    const UINT queried_dpi = GetDpiForWindow(hwnd_);
    const UINT actual_dpi = queried_dpi > 0U ? queried_dpi : 96U;
    if (rt_ != nullptr) {
      const float f_dpi = static_cast<float>(actual_dpi);
      rt_->SetDpi(f_dpi, f_dpi);
    }
    RECT wr{};
    GetWindowRect(hwnd_, &wr);
    PerfRect work_area = areas.empty() ? PerfRect{} : areas.front();
    if (HMONITOR mon =
            MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        mon != nullptr) {
      MONITORINFO mi{};
      mi.cbSize = sizeof(mi);
      if (GetMonitorInfoW(mon, &mi) != FALSE) {
        work_area = PerfRect{mi.rcWork.left, mi.rcWork.top, mi.rcWork.right,
                             mi.rcWork.bottom};
      }
    }
    const PerfRect created_rect{wr.left, wr.top, wr.right, wr.bottom};
    const PerfRect corrected = resolve_perf_window_created_rect(
        mode, created_rect, work_area, actual_dpi);
    const int corr_w = corrected.right - corrected.left;
    const int corr_h = corrected.bottom - corrected.top;
    SetWindowPos(hwnd_, pinned_ ? HWND_TOPMOST : HWND_NOTOPMOST,
                 corrected.left, corrected.top, corr_w, corr_h,
                 SWP_NOACTIVATE);
    if (corrected.left != wr.left || corrected.top != wr.top) {
      controller_.set_perf_window_position(corrected.left, corrected.top);
    }
  }

  const BOOL dark = theme_.dark ? TRUE : FALSE;
  DwmSetWindowAttribute(hwnd_, kDwmUseImmersiveDarkMode, &dark, sizeof(dark));

  sample_once();
  SetTimer(hwnd_, kTimerPerfTickId, 1000, nullptr);
  ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
  apply_topmost();
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void StudioPerfWindow::hide() {
  if (hwnd_ != nullptr) {
    KillTimer(hwnd_, kTimerPerfTickId);
    ShowWindow(hwnd_, SW_HIDE);
  }
}

void StudioPerfWindow::destroy() {
  if (hwnd_ != nullptr) {
    KillTimer(hwnd_, kTimerPerfTickId);
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
  rt_.Reset();
  brush_.Reset();
}

void StudioPerfWindow::sample_once() {
  state_ = controller_.snapshot_ui_state();
  PerfSample s{};
  if (!state_.active_sessions.empty()) {
    const ActiveSessionView* target = nullptr;
    if (target_link_id_ != 0) {
      for (const auto& sv : state_.active_sessions) {
        if (sv.link_id == target_link_id_) {
          target = &sv;
          break;
        }
      }
    }
    if (target == nullptr) {
      for (const auto& sv : state_.active_sessions) {
        if (sv.link_id == state_.selected_link_id) {
          target = &sv;
          break;
        }
      }
    }
    if (target == nullptr) {
      target = &state_.active_sessions.front();
    }
    target_link_id_ = target->link_id;

    s.connected = target->linked || target->streaming;
    s.streaming = target->streaming;
    s.fps = static_cast<double>(target->live_fps);
    s.capture_fps = static_cast<double>(target->live_capture_fps);
    s.encode_fps = static_cast<double>(target->live_encode_fps);
    s.mbps = target->live_bitrate_mbps;
    // Honest RTT: never fabricate a fake 2.0 ms RTT for USB links.
    s.rtt_ms = target->is_lan
                   ? (static_cast<double>(target->lan_rtt_us) / 1000.0)
                   : 0.0;
    s.loss_pct = target->is_lan
                     ? (static_cast<double>(target->lan_loss_ppm) / 10000.0)
                     : 0.0;
    s.fec_recovered = target->lan_fec_recovered;
    s.target_bitrate_kbps =
        target->is_lan ? target->lan_target_bitrate_kbps : 0U;
    s.fallback_reason = target->is_lan ? target->lan_active_fallback_reason
                                       : std::string("none");
    s.transport_label = build_channel_label(target);
    s.target_refresh_hz = target->target_refresh_hz;
    s.spec_summary = build_spec_summary(*target);
    s.mft_congestion_win = target->mft_congestion_window_delta;
    s.idr_reject_win = target->idr_reject_window_delta;
    s.unrecoverable_win = target->lan_unrecoverable_window_delta;
    s.backlog_drop_win = target->frames_dropped_backlog_delta;
    s.is_idle_static = target->is_idle_static;
    s.has_active_anomaly = target->has_active_anomaly;
    s.anomaly_summary = format_perf_anomaly_summary(
        s.mft_congestion_win, s.idr_reject_win, s.unrecoverable_win,
        s.backlog_drop_win, s.fallback_reason, s.rtt_ms, s.loss_pct);
    s.stream_key = std::to_string(target->link_id) + ":" +
                   std::to_string(target->session_generation) + ":" +
                   std::to_string(target->lan_video_stream_id) + ":" +
                   std::to_string(static_cast<unsigned>(target->lan_key_epoch)) +
                   ":" + (target->is_lan ? "lan" : "usb");
  } else {
    target_link_id_ = 0;
    s.connected = false;
    s.transport_label = "未连接";
  }
  ring_.push(s);
}

void StudioPerfWindow::paint() {
  if (!ensure_rt()) {
    return;
  }
  const D2D1_SIZE_F sz = rt_->GetSize();
  hits_.clear();

  RenderTarget t;
  t.rt = rt_.Get();
  t.brush = brush_.Get();
  t.res = &res_;
  t.theme = &theme_;
  t.hits = &hits_;
  t.mouse_x = mouse_x_;
  t.mouse_y = mouse_y_;
  t.mouse_down = mouse_down_;

  rt_->BeginDraw();
  const D2D1_RECT_F full = D2D1::RectF(0.0F, 0.0F, sz.width, sz.height);
  const float win_r = compact_ ? 14.0F : 16.0F;
  t.fill_rect(full, theme_.pop);
  t.stroke_round(D2D1::RectF(0.5F, 0.5F, sz.width - 0.5F, sz.height - 0.5F),
                 win_r, theme_.line_2, 1.0F);

  const ActiveSessionView* target = nullptr;
  std::size_t active_idx = 0;
  if (!state_.active_sessions.empty()) {
    for (std::size_t i = 0; i < state_.active_sessions.size(); ++i) {
      if (state_.active_sessions[i].link_id == target_link_id_) {
        target = &state_.active_sessions[i];
        active_idx = i;
        break;
      }
    }
    if (target == nullptr) {
      target = &state_.active_sessions.front();
      active_idx = 0;
    }
  }
  const bool multi_device = state_.active_sessions.size() > 1;
  const std::string device_name =
      (target != nullptr && !target->device_name.empty()) ? target->device_name
                                                          : "未连接设备";
  const std::string chan_short = build_channel_short(target);
  const std::string chan_full = build_channel_label(target);

  const PerfSample latest = ring_.latest();
  const PerfStabilitySummary summary = ring_.stability();
  const Tone grade_tone = tone_for_badge(summary.label_zh);
  const D2D1_COLOR_F dot_col = tone_dot(theme_, grade_tone);
  const bool has_fallback =
      latest.connected && !latest.fallback_reason.empty() &&
      latest.fallback_reason != "none";
  const bool has_warning =
      latest.connected && (has_fallback || latest.has_active_anomaly ||
                           latest.mft_congestion_win > 0 ||
                           latest.idr_reject_win > 0 ||
                           latest.unrecoverable_win > 0 ||
                           latest.backlog_drop_win > 0);

  if (compact_) {
    // State 1 — Mini floating bar: 248x40 DIP, radius 14
    const float cy = sz.height * 0.5F;
    t.fill_circle(14.0F, cy, 3.8F, has_warning ? theme_.warning : dot_col);
    char line_buf[128]{};
    if (latest.connected) {
      const std::string rtt_short =
          (target != nullptr && target->is_lan && latest.rtt_ms > 0.05)
              ? ([&]() {
                  char rb[24]{};
                  std::snprintf(rb, sizeof(rb), "%.1fms", latest.rtt_ms);
                  return std::string(rb);
                })()
              : std::string("--");
      const char* flag = has_fallback ? " · 回退" : (has_warning ? " · !" : "");
      std::snprintf(line_buf, sizeof(line_buf), "%d FPS · %s · %s%s",
                    static_cast<int>(std::lround(latest.fps)),
                    rtt_short.c_str(), chan_short.c_str(), flag);
    } else {
      std::snprintf(line_buf, sizeof(line_buf), "离线 · 待连接");
    }
    t.draw_text(line_buf,
                D2D1::RectF(24.0F, 0.0F, sz.width - 52.0F, sz.height),
                f_mono_10_.Get(), has_warning ? theme_.warning : theme_.text,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

    const float btn_y = (sz.height - 22.0F) * 0.5F;
    const D2D1_RECT_F exp_r =
        D2D1::RectF(sz.width - 48.0F, btn_y, sz.width - 26.0F, btn_y + 22.0F);
    const D2D1_RECT_F cls_r =
        D2D1::RectF(sz.width - 25.0F, btn_y, sz.width - 5.0F, btn_y + 22.0F);
    if (t.is_hovered(exp_r)) t.fill_round(exp_r, 6.0F, theme_.hover);
    draw_quiet_glyph(t, "expand", (exp_r.left + exp_r.right) * 0.5F, cy, 11.0F,
                     theme_.text_2);
    t.add_hit(exp_r, [this]() {
      compact_ = false;
      controller_.set_perf_window_compact(false);
      resize_for_mode();
    });

    if (t.is_hovered(cls_r)) t.fill_round(cls_r, 6.0F, theme_.danger_soft);
    draw_quiet_glyph(t, "window_close", (cls_r.left + cls_r.right) * 0.5F, cy,
                     10.0F, t.is_hovered(cls_r) ? theme_.danger : theme_.text_3);
    t.add_hit(cls_r, [this]() { hide(); });
  } else {
    // State 2 / 3 — Standard (316x236) & Expanded details (316x316)
    const float h_cy = kPerfHeaderH * 0.5F;
    t.fill_circle(16.0F, h_cy, 3.8F, dot_col);
    std::string header_title = summary.label_zh + " · " + device_name;
    const float dev_right = sz.width - 88.0F;
    const D2D1_RECT_F switch_rect =
        D2D1::RectF(24.0F, 4.0F, dev_right, kPerfHeaderH - 4.0F);
    if (multi_device && t.is_hovered(switch_rect)) {
      t.fill_round(switch_rect, 6.0F, theme_.hover);
    }
    const float text_right = multi_device ? (dev_right - 32.0F) : dev_right;
    t.draw_text(header_title,
                D2D1::RectF(26.0F, 0.0F, text_right, kPerfHeaderH),
                f_ui_11_b_.Get(), theme_.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    if (multi_device) {
      const std::string idx_text =
          std::to_string(active_idx + 1) + "/" +
          std::to_string(state_.active_sessions.size());
      t.draw_text(idx_text,
                  D2D1::RectF(text_right, 0.0F, dev_right - 12.0F,
                              kPerfHeaderH),
                  f_mono_9_.Get(), theme_.text_3,
                  DWRITE_TEXT_ALIGNMENT_TRAILING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      draw_small_chevron(t, dev_right - 6.0F, h_cy, true, theme_.text_3);
      t.add_hit(switch_rect, [this]() {
        std::vector<std::uint64_t> ids;
        ids.reserve(state_.active_sessions.size());
        for (const auto& sv : state_.active_sessions) {
          ids.push_back(sv.link_id);
        }
        const std::uint64_t next_id =
            cycle_perf_link_id(ids, target_link_id_);
        if (next_id != 0 && next_id != target_link_id_) {
          target_link_id_ = next_id;
          sample_once();
          InvalidateRect(hwnd_, nullptr, FALSE);
        }
      });
    }

    const float btn_y = 6.0F;
    const D2D1_RECT_F pin_r =
        D2D1::RectF(sz.width - 80.0F, btn_y, sz.width - 56.0F, btn_y + 23.0F);
    const D2D1_RECT_F cmp_r =
        D2D1::RectF(sz.width - 54.0F, btn_y, sz.width - 30.0F, btn_y + 23.0F);
    const D2D1_RECT_F cls_r =
        D2D1::RectF(sz.width - 28.0F, btn_y, sz.width - 6.0F, btn_y + 23.0F);

    if (pinned_)
      t.fill_round(pin_r, 6.0F, theme_.accent_soft);
    else if (t.is_hovered(pin_r))
      t.fill_round(pin_r, 6.0F, theme_.hover);
    draw_quiet_glyph(t, "pin", (pin_r.left + pin_r.right) * 0.5F, h_cy, 12.0F,
                     pinned_ ? theme_.accent_deep : theme_.text_3);
    t.add_hit(pin_r, [this]() {
      pinned_ = !pinned_;
      controller_.set_perf_window_pinned(pinned_);
      apply_topmost();
      InvalidateRect(hwnd_, nullptr, FALSE);
    });

    if (t.is_hovered(cmp_r)) t.fill_round(cmp_r, 6.0F, theme_.hover);
    draw_quiet_glyph(t, "collapse", (cmp_r.left + cmp_r.right) * 0.5F, h_cy,
                     11.5F, theme_.text_2);
    t.add_hit(cmp_r, [this]() {
      compact_ = true;
      controller_.set_perf_window_compact(true);
      resize_for_mode();
    });

    if (t.is_hovered(cls_r)) t.fill_round(cls_r, 6.0F, theme_.danger_soft);
    draw_quiet_glyph(t, "window_close", (cls_r.left + cls_r.right) * 0.5F, h_cy,
                     10.0F, t.is_hovered(cls_r) ? theme_.danger : theme_.text_3);
    t.add_hit(cls_r, [this]() { hide(); });

    t.line(10.0F, kPerfHeaderH, sz.width - 10.0F, kPerfHeaderH, theme_.line,
           1.0F);

    // Middle 3 metric tiles: FPS / RTT 延迟 / 实时码率
    const bool is_lan = (target != nullptr && target->is_lan);
    char fps_buf[24]{};
    char mbps_buf[24]{};
    std::snprintf(fps_buf, sizeof(fps_buf), "%d",
                  static_cast<int>(std::lround(latest.fps)));
    std::snprintf(mbps_buf, sizeof(mbps_buf), "%.1f M", latest.mbps);
    const std::string rtt_label =
        format_perf_rtt_tile(latest.connected, is_lan, latest.rtt_ms);
    std::string bitrate_sub = "实时码率";
    if (latest.connected && is_lan && latest.target_bitrate_kbps > 0) {
      char abr_buf[32]{};
      std::snprintf(abr_buf, sizeof(abr_buf), "ABR %.1fM",
                    static_cast<double>(latest.target_bitrate_kbps) / 1000.0);
      bitrate_sub = abr_buf;
    }

    const float pad = 12.0F;
    const float gap = 8.0F;
    const float cell_w = (sz.width - pad * 2.0F - gap * 2.0F) / 3.0F;
    const float m_top = kPerfHeaderH + 10.0F;
    const float m_h = 52.0F;
    struct MetricTile {
      std::string label;
      std::string value;
      D2D1_COLOR_F value_color;
    };
    const MetricTile metrics[3] = {
        {"FPS", latest.connected ? fps_buf : "--",
         latest.connected ? theme_.accent_deep : theme_.text_3},
        {"RTT 延迟", rtt_label,
         latest.connected ? theme_.text : theme_.text_3},
        {bitrate_sub, latest.connected ? mbps_buf : "--",
         latest.connected ? theme_.success_text : theme_.text_3},
    };
    for (int i = 0; i < 3; ++i) {
      const float cx = pad + static_cast<float>(i) * (cell_w + gap);
      const D2D1_RECT_F cr = D2D1::RectF(cx, m_top, cx + cell_w, m_top + m_h);
      t.fill_round(cr, 10.0F, theme_.well);
      t.draw_text(metrics[i].value,
                  D2D1::RectF(cx + 8.0F, m_top + 6.0F, cx + cell_w - 6.0F,
                              m_top + 30.0F),
                  f_mono_16_b_.Get(), metrics[i].value_color,
                  DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      t.draw_text(metrics[i].label,
                  D2D1::RectF(cx + 8.0F, m_top + 30.0F, cx + cell_w - 6.0F,
                              m_top + m_h - 5.0F),
                  f_ui_9_.Get(), theme_.text_3, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }

    // 60s rolling FPS sparkline + bottom summary row
    const float chart_top = m_top + m_h + 10.0F;
    const float chart_bottom = details_expanded_ ? (kPerfStandardH - 8.0F)
                                                 : (sz.height - 12.0F);
    const D2D1_RECT_F chart =
        D2D1::RectF(pad, chart_top, sz.width - pad, chart_bottom);
    t.fill_round(chart, 10.0F, theme_.well);

    const auto samples = ring_.samples();
    const float axis_w = 24.0F;
    const float plot_l = chart.left + 8.0F;
    const float plot_r = chart.right - 8.0F - axis_w;
    const float plot_t = chart.top + 10.0F;
    const float plot_b = chart.bottom - 26.0F;
    const float plot_w = std::max(10.0F, plot_r - plot_l);
    const float plot_h = std::max(10.0F, plot_b - plot_t);

    const double scale_max =
        compute_perf_fps_scale_max(ring_.max_fps(), latest.target_refresh_hz);
    const int tick_top = static_cast<int>(std::lround(scale_max));
    const int tick_mid = tick_top / 2;

    // Horizontal dashed reference lines (top / mid / bottom) + right tick labels
    const float ys[3] = {plot_t, plot_t + plot_h * 0.5F, plot_b};
    const int ticks[3] = {tick_top, tick_mid, 0};
    for (int i = 0; i < 3; ++i) {
      t.line(plot_l, ys[i], plot_r, ys[i], theme_.line, 1.0F, i != 2);
      t.draw_text(std::to_string(ticks[i]),
                  D2D1::RectF(plot_r + 3.0F, ys[i] - 6.0F, chart.right - 4.0F,
                              ys[i] + 6.0F),
                  f_mono_9_.Get(), theme_.text_3,
                  DWRITE_TEXT_ALIGNMENT_TRAILING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    if (samples.size() == 1) {
      const float norm = static_cast<float>(
          std::clamp(samples[0].fps / scale_max, 0.0, 1.0));
      const float px = plot_r;
      const float py = plot_b - norm * plot_h;
      t.fill_circle(px, py, 2.8F, theme_.accent);
    } else if (samples.size() >= 2 && res_.d2d_factory_ != nullptr) {
      ComPtr<ID2D1PathGeometry> line_geo;
      ComPtr<ID2D1PathGeometry> fill_geo;
      if (SUCCEEDED(
              res_.d2d_factory_->CreatePathGeometry(line_geo.GetAddressOf())) &&
          SUCCEEDED(
              res_.d2d_factory_->CreatePathGeometry(fill_geo.GetAddressOf()))) {
        ComPtr<ID2D1GeometrySink> lsink;
        ComPtr<ID2D1GeometrySink> fsink;
        if (SUCCEEDED(line_geo->Open(lsink.GetAddressOf())) &&
            SUCCEEDED(fill_geo->Open(fsink.GetAddressOf()))) {
          const float step =
              plot_w / static_cast<float>(PerfRingBuffer::kCapacity - 1);
          const std::size_t start_slot =
              PerfRingBuffer::kCapacity - samples.size();
          for (std::size_t i = 0; i < samples.size(); ++i) {
            const float px = plot_l + static_cast<float>(start_slot + i) * step;
            const float norm = static_cast<float>(
                std::clamp(samples[i].fps / scale_max, 0.0, 1.0));
            const float py = plot_b - norm * plot_h;
            const D2D1_POINT_2F pt = D2D1::Point2F(px, py);
            if (i == 0) {
              lsink->BeginFigure(pt, D2D1_FIGURE_BEGIN_HOLLOW);
              fsink->BeginFigure(D2D1::Point2F(px, plot_b),
                                 D2D1_FIGURE_BEGIN_FILLED);
              fsink->AddLine(pt);
            } else {
              lsink->AddLine(pt);
              fsink->AddLine(pt);
            }
          }
          const float last_x =
              plot_l +
              static_cast<float>(PerfRingBuffer::kCapacity - 1) * step;
          fsink->AddLine(D2D1::Point2F(last_x, plot_b));
          lsink->EndFigure(D2D1_FIGURE_END_OPEN);
          fsink->EndFigure(D2D1_FIGURE_END_CLOSED);
          if (SUCCEEDED(lsink->Close()) && SUCCEEDED(fsink->Close())) {
            t.set_color(theme_.accent_soft);
            rt_->FillGeometry(fill_geo.Get(), t.brush);
            t.set_color(theme_.accent);
            rt_->DrawGeometry(line_geo.Get(), t.brush, 1.8F,
                              res_.glyph_stroke_.Get());
          }
        }
      }
    }

    // Bottom summary row: [channel] [health / fallback summary] [详情 ▾]
    std::string footer_mid;
    D2D1_COLOR_F footer_mid_col = theme_.text_3;
    if (!latest.connected) {
      footer_mid = "等待接入";
    } else if (has_fallback) {
      footer_mid = "回退: " + latest.fallback_reason;
      footer_mid_col = theme_.warning;
    } else if (has_warning) {
      footer_mid = latest.anomaly_summary;
      footer_mid_col = theme_.warning;
    } else if (is_lan) {
      char buf[64]{};
      std::snprintf(buf, sizeof(buf), "丢包 %.1f%% · FEC %llu",
                    latest.loss_pct,
                    static_cast<unsigned long long>(latest.fec_recovered));
      footer_mid = buf;
    } else {
      footer_mid = "有线直连";
    }

    const float foot_top = chart.bottom - 22.0F;
    const float foot_bot = chart.bottom - 3.0F;
    const float toggle_w = 42.0F;
    const D2D1_RECT_F toggle_r = D2D1::RectF(
        chart.right - 6.0F - toggle_w, foot_top + 1.0F, chart.right - 6.0F,
        foot_bot - 1.0F);
    const D2D1_RECT_F foot_l =
        D2D1::RectF(chart.left + 8.0F, foot_top, chart.left + 88.0F, foot_bot);
    const D2D1_RECT_F foot_m =
        D2D1::RectF(chart.left + 90.0F, foot_top, toggle_r.left - 4.0F,
                    foot_bot);

    t.draw_text(chan_full, foot_l, f_mono_9_.Get(), theme_.text_2,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    t.draw_text(footer_mid, foot_m, f_mono_9_.Get(), footer_mid_col,
                DWRITE_TEXT_ALIGNMENT_TRAILING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

    if (t.is_hovered(toggle_r)) {
      t.fill_round(toggle_r, 5.0F, theme_.hover);
    }
    t.draw_text(details_expanded_ ? "收起" : "详情",
                D2D1::RectF(toggle_r.left + 3.0F, foot_top,
                            toggle_r.right - 12.0F, foot_bot),
                f_ui_9_.Get(), theme_.text_2, DWRITE_TEXT_ALIGNMENT_TRAILING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    draw_small_chevron(t, toggle_r.right - 6.5F, (foot_top + foot_bot) * 0.5F,
                       !details_expanded_, theme_.text_3);
    t.add_hit(toggle_r, [this]() {
      details_expanded_ = !details_expanded_;
      controller_.set_perf_window_details_expanded(details_expanded_);
      resize_for_mode();
    });

    // State 3 — Expandable full-pipeline details section
    if (details_expanded_) {
      const float det_top = chart_bottom + 8.0F;
      const float det_bot = sz.height - 12.0F;
      const D2D1_RECT_F det_card =
          D2D1::RectF(pad, det_top, sz.width - pad, det_bot);
      t.fill_round(det_card, 10.0F, theme_.well);

      char pipe_buf[96]{};
      if (latest.connected) {
        std::snprintf(pipe_buf, sizeof(pipe_buf),
                      "采集 %d · 编码 %d · 发送 %d FPS",
                      static_cast<int>(std::lround(latest.capture_fps)),
                      static_cast<int>(std::lround(latest.encode_fps)),
                      static_cast<int>(std::lround(latest.fps)));
      } else {
        std::snprintf(pipe_buf, sizeof(pipe_buf), "--");
      }
      const std::string spec_text =
          latest.connected && !latest.spec_summary.empty()
              ? latest.spec_summary
              : "--";
      const std::string anom_text =
          latest.connected ? latest.anomaly_summary : "等待设备接入";
      const bool anom_warn = latest.connected && anom_text != "链路无异常";

      struct DetailRow {
        const char* label;
        std::string value;
        D2D1_COLOR_F value_color;
      };
      const DetailRow rows[3] = {
          {"全链路", pipe_buf, theme_.text},
          {"规格", spec_text, theme_.text_2},
          {"异常", anom_text, anom_warn ? theme_.warning : theme_.success_text},
      };
      const float row_h = (det_bot - det_top - 8.0F) / 3.0F;
      for (int i = 0; i < 3; ++i) {
        const float ry = det_top + 4.0F + static_cast<float>(i) * row_h;
        if (i > 0) {
          t.line(det_card.left + 8.0F, ry, det_card.right - 8.0F, ry,
                 theme_.line, 1.0F);
        }
        t.draw_text(rows[i].label,
                    D2D1::RectF(det_card.left + 9.0F, ry,
                                det_card.left + 50.0F, ry + row_h),
                    f_ui_9_.Get(), theme_.text_3,
                    DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        t.draw_text(rows[i].value,
                    D2D1::RectF(det_card.left + 52.0F, ry,
                                det_card.right - 9.0F, ry + row_h),
                    f_mono_9_.Get(), rows[i].value_color,
                    DWRITE_TEXT_ALIGNMENT_TRAILING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      }
    }
  }

  if (rt_->EndDraw() == D2DERR_RECREATE_TARGET) {
    rt_.Reset();
    brush_.Reset();
  }
}

LRESULT CALLBACK StudioPerfWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
                                            LPARAM lp) {
  StudioPerfWindow* self = nullptr;
  if (msg == WM_NCCREATE) {
    const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
    self = static_cast<StudioPerfWindow*>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    self->hwnd_ = hwnd;
  } else {
    self = reinterpret_cast<StudioPerfWindow*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  }
  if (self != nullptr) {
    return self->handle_msg(hwnd, msg, wp, lp);
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT StudioPerfWindow::handle_msg(HWND hwnd, UINT msg, WPARAM wp,
                                     LPARAM lp) {
  const float scale = perf_dpi_scale(hwnd);
  switch (msg) {
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      BeginPaint(hwnd, &ps);
      paint();
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_ERASEBKGND:
      return 1;
    case WM_TIMER:
      if (wp == kTimerPerfTickId) {
        sample_once();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      }
      break;
    case WM_DPICHANGED: {
      const float new_dpi = static_cast<float>(HIWORD(wp));
      if (rt_ != nullptr && new_dpi > 0.0F) {
        rt_->SetDpi(new_dpi, new_dpi);
      }
      const PerfWindowMode mode =
          compact_ ? PerfWindowMode::Mini
                   : (details_expanded_ ? PerfWindowMode::Details
                                        : PerfWindowMode::Standard);
      RECT wr{};
      GetWindowRect(hwnd, &wr);
      const RECT* sr = reinterpret_cast<const RECT*>(lp);
      const PerfRect suggested =
          sr != nullptr
              ? PerfRect{sr->left, sr->top, sr->right, sr->bottom}
              : PerfRect{wr.left, wr.top, wr.right, wr.bottom};
      const PerfRect resolved = resolve_perf_window_rect_on_dpi_change(
          mode, new_dpi, suggested, enumerate_monitor_work_areas());
      SetWindowPos(hwnd, pinned_ ? HWND_TOPMOST : HWND_NOTOPMOST,
                   resolved.left, resolved.top,
                   resolved.right - resolved.left,
                   resolved.bottom - resolved.top, SWP_NOACTIVATE);
      controller_.set_perf_window_position(resolved.left, resolved.top);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_DISPLAYCHANGE: {
      const float dpi = perf_dpi_scale(hwnd) * 96.0F;
      if (rt_ != nullptr) {
        rt_->SetDpi(dpi, dpi);
      }
      const PerfWindowMode mode =
          compact_ ? PerfWindowMode::Mini
                   : (details_expanded_ ? PerfWindowMode::Details
                                        : PerfWindowMode::Standard);
      RECT wr{};
      GetWindowRect(hwnd, &wr);
      const PerfRect suggested{wr.left, wr.top, wr.right, wr.bottom};
      const PerfRect resolved = resolve_perf_window_rect_on_dpi_change(
          mode, dpi, suggested, enumerate_monitor_work_areas());
      SetWindowPos(hwnd, pinned_ ? HWND_TOPMOST : HWND_NOTOPMOST,
                   resolved.left, resolved.top,
                   resolved.right - resolved.left,
                   resolved.bottom - resolved.top, SWP_NOACTIVATE);
      controller_.set_perf_window_position(resolved.left, resolved.top);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_MOUSEMOVE: {
      mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / scale;
      mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
      if (dragging_) {
        POINT pt{};
        GetCursorPos(&pt);
        SetWindowPos(hwnd, nullptr, pt.x - drag_offset_.x,
                     pt.y - drag_offset_.y, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
      }
      TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
      TrackMouseEvent(&tme);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_MOUSELEAVE:
      mouse_x_ = -1.0F;
      mouse_y_ = -1.0F;
      mouse_down_ = false;
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_LBUTTONDOWN: {
      mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / scale;
      mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
      mouse_down_ = true;
      bool over_button = false;
      for (const auto& h : hits_) {
        if (point_in_rect(mouse_x_, mouse_y_, h.rect)) {
          over_button = true;
          break;
        }
      }
      if (!over_button && (compact_ || mouse_y_ <= kPerfHeaderH)) {
        dragging_ = true;
        POINT pt{};
        GetCursorPos(&pt);
        RECT wr{};
        GetWindowRect(hwnd, &wr);
        drag_offset_.x = pt.x - wr.left;
        drag_offset_.y = pt.y - wr.top;
        SetCapture(hwnd);
      }
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_LBUTTONUP: {
      mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / scale;
      mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
      mouse_down_ = false;
      if (dragging_) {
        dragging_ = false;
        ReleaseCapture();
        clamp_to_work_area();
        RECT wr{};
        if (GetWindowRect(hwnd, &wr) != FALSE) {
          controller_.set_perf_window_position(wr.left, wr.top);
        }
        return 0;
      }
      for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
        if (point_in_rect(mouse_x_, mouse_y_, it->rect) && it->action) {
          auto fn = it->action;
          fn();
          return 0;
        }
      }
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_CAPTURECHANGED:
      mouse_down_ = false;
      dragging_ = false;
      return 0;
    case WM_CLOSE:
      hide();
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace deskmate::windows::studio_ui

#endif
