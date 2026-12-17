#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

namespace {

constexpr wchar_t kPerfWindowClassName[] = L"DeskMateOinkPerfWindow";
constexpr float kPerfExpandedW = 300.0F;
constexpr float kPerfExpandedH = 196.0F;
constexpr float kPerfCompactW = 220.0F;
constexpr float kPerfCompactH = 40.0F;
constexpr float kPerfHeaderH = 35.0F;

float perf_dpi_scale(HWND hwnd) {
  if (hwnd != nullptr) {
    if (const UINT dpi = GetDpiForWindow(hwnd); dpi > 0) {
      return static_cast<float>(dpi) / 96.0F;
    }
  }
  return 1.0F;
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
  f_ui_10_ = res_.make_format(10.0F);
  f_ui_11_ = res_.make_format(11.0F);
  f_ui_11_b_ = res_.make_format(11.0F, false, true);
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

void StudioPerfWindow::resize_for_mode() {
  if (hwnd_ == nullptr) {
    return;
  }
  const float scale = perf_dpi_scale(hwnd_);
  const float w_dip = compact_ ? kPerfCompactW : kPerfExpandedW;
  const float h_dip = compact_ ? kPerfCompactH : kPerfExpandedH;
  const int w_px = static_cast<int>(std::lround(w_dip * scale));
  const int h_px = static_cast<int>(std::lround(h_dip * scale));
  SetWindowPos(hwnd_, pinned_ ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, w_px, h_px,
               SWP_NOMOVE | SWP_NOACTIVATE);
  InvalidateRect(hwnd_, nullptr, FALSE);
}

void StudioPerfWindow::sync_preferences(bool pinned, bool compact) {
  const bool pin_changed = (pinned_ != pinned);
  const bool mode_changed = (compact_ != compact);
  pinned_ = pinned;
  compact_ = compact;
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

  if (hwnd_ == nullptr) {
    const float scale = perf_dpi_scale(owner_hwnd);
    const int w_px = static_cast<int>(
        std::lround((compact_ ? kPerfCompactW : kPerfExpandedW) * scale));
    const int h_px = static_cast<int>(
        std::lround((compact_ ? kPerfCompactH : kPerfExpandedH) * scale));

    // Place near top-right of primary work area
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    const int x = std::max<int>(wa.left + 16, wa.right - w_px - 24);
    const int y = wa.top + 24;

    // Independent unowned popup so it survives main window hide-to-tray!
    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | (pinned_ ? WS_EX_TOPMOST : 0),
        kPerfWindowClassName, L"DeskMate 性能监测",
        WS_POPUP | WS_CLIPCHILDREN, x, y, w_px, h_px, nullptr, nullptr,
        GetModuleHandleW(nullptr), this);
    if (hwnd_ == nullptr) {
      return;
    }
    const DWORD corner = kDwmCornerRound;
    DwmSetWindowAttribute(hwnd_, kDwmWindowCornerPreference, &corner,
                          sizeof(corner));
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
    const ActiveSessionView* target = &state_.active_sessions.front();
    for (const auto& sv : state_.active_sessions) {
      if (sv.link_id == state_.selected_link_id) {
        target = &sv;
        break;
      }
    }
    s.connected = target->linked || target->streaming;
    s.fps = static_cast<double>(target->live_fps);
    s.mbps = target->live_bitrate_mbps;
    s.rtt_ms = target->is_lan
                   ? (static_cast<double>(target->lan_rtt_us) / 1000.0)
                   : (target->streaming ? 2.0 : 0.0);
    s.fec_recovered = target->lan_fec_recovered;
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
  if (!state_.active_sessions.empty()) {
    target = &state_.active_sessions.front();
    for (const auto& sv : state_.active_sessions) {
      if (sv.link_id == state_.selected_link_id) {
        target = &sv;
        break;
      }
    }
  }
  const std::string device_name =
      (target != nullptr && !target->device_name.empty()) ? target->device_name
                                                          : "未连接设备";
  const std::string chan_short =
      target == nullptr ? "离线" : (target->is_lan ? "LAN" : "USB");
  const std::string chan_full =
      target == nullptr ? "未连接" : (target->is_lan ? "LAN 无线" : "USB 有线");
  const std::string footer_right =
      target == nullptr
          ? "等待接入"
          : (target->is_lan
                 ? ("FEC 恢复 " + std::to_string(target->lan_fec_recovered) +
                    " 次")
                 : "有线直连");

  const PerfSample latest = ring_.latest();
  const auto summary =
      evaluate_perf_stability(latest.connected, latest.fps, latest.rtt_ms);
  const Tone grade_tone = tone_for_badge(summary.label_zh);
  const D2D1_COLOR_F dot_col = tone_dot(theme_, grade_tone);

  if (compact_) {
    // Mini floating bar: 220x40 DIP, radius 14
    const float cy = sz.height * 0.5F;
    t.fill_circle(14.0F, cy, 4.0F, dot_col);
    char line_buf[96]{};
    if (latest.connected) {
      std::snprintf(line_buf, sizeof(line_buf), "%d FPS · %.0fms · %s",
                    static_cast<int>(std::lround(latest.fps)), latest.rtt_ms,
                    chan_short.c_str());
    } else {
      std::snprintf(line_buf, sizeof(line_buf), "离线 · 待连接");
    }
    t.draw_text(line_buf,
                D2D1::RectF(24.0F, 0.0F, sz.width - 52.0F, sz.height),
                f_mono_11_b_.Get(), theme_.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

    // Right buttons: [expand] [close]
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
    // Expanded mode: 300x196 DIP, radius 16
    // Header: [dot] [grade] · [deviceName] ... [pin] [collapse] [close]
    const float h_cy = kPerfHeaderH * 0.5F;
    t.fill_circle(16.0F, h_cy, 4.0F, dot_col);
    const std::string header_title =
        summary.label_zh + " · " + device_name;
    t.draw_text(header_title,
                D2D1::RectF(26.0F, 0.0F, sz.width - 86.0F, kPerfHeaderH),
                f_ui_11_b_.Get(), theme_.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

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
    char fps_buf[24]{};
    char rtt_buf[24]{};
    char mbps_buf[24]{};
    std::snprintf(fps_buf, sizeof(fps_buf), "%d",
                  static_cast<int>(std::lround(latest.fps)));
    std::snprintf(rtt_buf, sizeof(rtt_buf), "%.1f ms", latest.rtt_ms);
    std::snprintf(mbps_buf, sizeof(mbps_buf), "%.1f M", latest.mbps);

    const float pad = 12.0F;
    const float gap = 8.0F;
    const float cell_w = (sz.width - pad * 2.0F - gap * 2.0F) / 3.0F;
    const float m_top = kPerfHeaderH + 10.0F;
    const float m_h = 48.0F;
    const std::pair<const char*, std::string> metrics[3] = {
        {"FPS", latest.connected ? fps_buf : "--"},
        {"RTT 延迟", latest.connected ? rtt_buf : "--"},
        {"实时码率", latest.connected ? mbps_buf : "--"},
    };
    for (int i = 0; i < 3; ++i) {
      const float cx = pad + static_cast<float>(i) * (cell_w + gap);
      const D2D1_RECT_F cr = D2D1::RectF(cx, m_top, cx + cell_w, m_top + m_h);
      t.fill_round(cr, 9.0F, theme_.well);
      t.draw_text(metrics[i].first,
                  D2D1::RectF(cx + 8.0F, m_top + 5.0F, cx + cell_w - 6.0F,
                              m_top + 19.0F),
                  f_ui_10_.Get(), theme_.text_3, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      t.draw_text(metrics[i].second,
                  D2D1::RectF(cx + 8.0F, m_top + 21.0F, cx + cell_w - 6.0F,
                              m_top + m_h - 4.0F),
                  f_mono_11_b_.Get(), theme_.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }

    // Bottom 60s rolling FPS sparkline + channel/FEC footer
    const D2D1_RECT_F chart =
        D2D1::RectF(pad, m_top + m_h + 10.0F, sz.width - pad, sz.height - 12.0F);
    t.fill_round(chart, 10.0F, theme_.well);

    const auto samples = ring_.samples();
    const float plot_l = chart.left + 8.0F;
    const float plot_r = chart.right - 8.0F;
    const float plot_t = chart.top + 8.0F;
    const float plot_b = chart.bottom - 22.0F;
    const float plot_w = std::max(10.0F, plot_r - plot_l);
    const float plot_h = std::max(10.0F, plot_b - plot_t);

    // Subtle reference grid line at 60 FPS
    t.line(plot_l, plot_t + plot_h * 0.5F, plot_r, plot_t + plot_h * 0.5F,
           theme_.line, 1.0F, true);

    if (samples.size() >= 2 && res_.d2d_factory_ != nullptr) {
      double peak = std::max(60.0, ring_.max_fps() * 1.15);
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
            const float norm =
                static_cast<float>(std::clamp(samples[i].fps / peak, 0.0, 1.0));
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

    // Sparkline footer: left = channel label, right = FEC recovered / wired direct
    const D2D1_RECT_F foot_l =
        D2D1::RectF(chart.left + 8.0F, chart.bottom - 19.0F,
                    chart.left + (chart.right - chart.left) * 0.48F,
                    chart.bottom - 3.0F);
    const D2D1_RECT_F foot_r =
        D2D1::RectF(chart.left + (chart.right - chart.left) * 0.48F,
                    chart.bottom - 19.0F, chart.right - 8.0F,
                    chart.bottom - 3.0F);
    t.draw_text(chan_full, foot_l, f_ui_10_.Get(), theme_.text_2,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    t.draw_text(footer_right, foot_r, f_mono_10_.Get(), theme_.text_3,
                DWRITE_TEXT_ALIGNMENT_TRAILING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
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
