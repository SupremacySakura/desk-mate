#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

namespace {

constexpr wchar_t kPopupMenuClassName[] = L"DeskMateOinkPopupMenu";
constexpr float kPadX = 10.0F;
constexpr float kPadY = 8.0F;
constexpr float kHeaderH = 34.0F;
constexpr float kSegmentedH = 48.0F;
constexpr float kActionH = 30.0F;
constexpr float kSepH = 9.0F;

float window_dpi_scale(HWND hwnd) {
  if (hwnd != nullptr) {
    if (const UINT dpi = GetDpiForWindow(hwnd); dpi > 0) {
      return static_cast<float>(dpi) / 96.0F;
    }
  }
  return 1.0F;
}

}  // namespace

StudioPopupMenu::StudioPopupMenu(StudioRenderer& renderer) : res_(renderer) {}

StudioPopupMenu::~StudioPopupMenu() {
  close();
  if (hwnd_ != nullptr) {
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
  }
}

float StudioPopupMenu::compute_height_dip() const {
  float h = kPadY * 2.0F;
  for (const auto& item : items_) {
    switch (item.kind) {
      case PopupMenuItem::Kind::Header:
        h += kHeaderH;
        break;
      case PopupMenuItem::Kind::Segmented:
        h += kSegmentedH;
        break;
      case PopupMenuItem::Kind::Action:
        h += kActionH;
        break;
      case PopupMenuItem::Kind::Separator:
        h += kSepH;
        break;
    }
  }
  return std::max(44.0F, h);
}

bool StudioPopupMenu::ensure_rt() {
  if (hwnd_ == nullptr || res_.d2d_factory_ == nullptr) {
    return false;
  }
  RECT rc{};
  GetClientRect(hwnd_, &rc);
  const UINT32 w = static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left));
  const UINT32 h = static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top));
  if (rt_ == nullptr) {
    D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties();
    const float dpi = window_dpi_scale(hwnd_) * 96.0F;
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

bool StudioPopupMenu::show(HWND owner_hwnd, int screen_x, int screen_y,
                           float width_dip, const ThemePalette& theme,
                           std::vector<PopupMenuItem> items,
                           IDWriteTextFormat* f_ui_11,
                           IDWriteTextFormat* f_ui_11_b,
                           IDWriteTextFormat* f_ui_12,
                           IDWriteTextFormat* f_ui_12_b,
                           IDWriteTextFormat* f_mono_10) {
  if (items.empty()) {
    close();
    return false;
  }
  theme_ = theme;
  items_ = std::move(items);
  width_dip_ = std::clamp(width_dip, 180.0F, 340.0F);
  f_ui_11_ = f_ui_11;
  f_ui_11_b_ = f_ui_11_b;
  f_ui_12_ = f_ui_12;
  f_ui_12_b_ = f_ui_12_b;
  f_mono_10_ = f_mono_10;
  mouse_x_ = -1.0F;
  mouse_y_ = -1.0F;
  mouse_down_ = false;

  static bool class_registered = false;
  if (!class_registered) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &StudioPopupMenu::wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kPopupMenuClassName;
    if (RegisterClassExW(&wc) != 0 ||
        GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
      class_registered = true;
    }
  }

  if (hwnd_ == nullptr) {
    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kPopupMenuClassName, L"",
        WS_POPUP | WS_CLIPCHILDREN, 0, 0, 200, 200, owner_hwnd, nullptr,
        GetModuleHandleW(nullptr), this);
    if (hwnd_ == nullptr) {
      return false;
    }
    const DWORD corner = kDwmCornerRound;
    DwmSetWindowAttribute(hwnd_, kDwmWindowCornerPreference, &corner,
                          sizeof(corner));
  }

  const BOOL dark = theme_.dark ? TRUE : FALSE;
  DwmSetWindowAttribute(hwnd_, kDwmUseImmersiveDarkMode, &dark, sizeof(dark));

  const float scale = window_dpi_scale(owner_hwnd != nullptr ? owner_hwnd : hwnd_);
  const float h_dip = compute_height_dip();
  const int w_px = static_cast<int>(std::lround(width_dip_ * scale));
  const int h_px = static_cast<int>(std::lround(h_dip * scale));

  // Clamp inside current monitor work area
  POINT anchor{screen_x, screen_y};
  HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  int x = screen_x;
  int y = screen_y;
  if (GetMonitorInfoW(mon, &mi) != FALSE) {
    const RECT& wa = mi.rcWork;
    if (x + w_px > wa.right - 6) {
      x = std::max<int>(wa.left + 6, screen_x - w_px);
    }
    if (y + h_px > wa.bottom - 6) {
      y = std::max<int>(wa.top + 6, screen_y - h_px);
    }
    x = std::clamp<int>(x, wa.left + 6, std::max<int>(wa.left + 6, wa.right - w_px - 6));
    y = std::clamp<int>(y, wa.top + 6, std::max<int>(wa.top + 6, wa.bottom - h_px - 6));
  }

  SetWindowPos(hwnd_, HWND_TOPMOST, x, y, w_px, h_px, SWP_SHOWWINDOW);
  SetForegroundWindow(hwnd_);
  SetFocus(hwnd_);
  InvalidateRect(hwnd_, nullptr, FALSE);
  return true;
}

void StudioPopupMenu::close() {
  if (hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE) {
    ShowWindow(hwnd_, SW_HIDE);
  }
  hits_.clear();
}

void StudioPopupMenu::paint() {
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
  t.fill_rect(full, theme_.pop);
  t.stroke_round(D2D1::RectF(0.5F, 0.5F, sz.width - 0.5F, sz.height - 0.5F),
                 11.0F, theme_.line_2, 1.0F);

  float y = kPadY;
  const float inner_w = sz.width - kPadX * 2.0F;

  for (std::size_t idx = 0; idx < items_.size(); ++idx) {
    auto& item = items_[idx];
    switch (item.kind) {
      case PopupMenuItem::Kind::Header: {
        const D2D1_RECT_F row = D2D1::RectF(kPadX + 4.0F, y, sz.width - kPadX - 4.0F, y + kHeaderH);
        float text_left = row.left;
        if (item.header_platform != deskmate::protocol::ClientPlatform::Unknown) {
          draw_platform_glyph(t, row.left, y + (kHeaderH - 17.0F) * 0.5F, 17.0F,
                              item.header_platform, item.header_active,
                              !item.header_active);
          text_left += 22.0F;
        }
        float badge_w = 0.0F;
        if (!item.badge_or_hint.empty()) {
          const auto bsz = res_.measure(item.badge_or_hint, f_mono_10_);
          badge_w = bsz.width + 14.0F;
          const D2D1_RECT_F br = D2D1::RectF(row.right - badge_w, y + 7.0F, row.right, y + 25.0F);
          t.fill_round(br, 9.0F, item.header_active ? theme_.accent_soft : theme_.well);
          t.draw_text(item.badge_or_hint, br, f_mono_10_,
                      item.header_active ? theme_.accent_deep : theme_.text_2,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
        t.draw_text(item.label,
                    D2D1::RectF(text_left, y, row.right - badge_w - 8.0F, y + kHeaderH),
                    f_ui_12_b_, theme_.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        y += kHeaderH;
        break;
      }
      case PopupMenuItem::Kind::Segmented: {
        t.draw_text(item.label,
                    D2D1::RectF(kPadX + 4.0F, y + 2.0F, sz.width - kPadX - 4.0F, y + 17.0F),
                    f_ui_11_, theme_.text_3, DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        const D2D1_RECT_F pill = D2D1::RectF(kPadX, y + 19.0F, kPadX + inner_w, y + 45.0F);
        t.fill_round(pill, 8.0F, theme_.well);
        const std::size_t n = item.segments.size();
        if (n > 0) {
          const float seg_w = (inner_w - 4.0F) / static_cast<float>(n);
          for (std::size_t s = 0; s < n; ++s) {
            const float sx = pill.left + 2.0F + seg_w * static_cast<float>(s);
            const D2D1_RECT_F sr = D2D1::RectF(sx, pill.top + 2.0F, sx + seg_w, pill.bottom - 2.0F);
            const bool active = item.segments[s].active;
            const bool hov = t.is_hovered(sr);
            if (active) {
              t.fill_round(sr, 6.0F, theme_.card);
              t.stroke_round(sr, 6.0F, theme_.line, 1.0F);
            } else if (hov) {
              t.fill_round(sr, 6.0F, theme_.hover);
            }
            t.draw_text(item.segments[s].label, sr, active ? f_ui_11_b_ : f_ui_11_,
                        active ? theme_.text : theme_.text_2,
                        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            const bool close_after = item.close_on_click;
            t.add_hit(sr, [this, idx, s, close_after]() {
              if (idx < items_.size() && s < items_[idx].segments.size()) {
                for (std::size_t k = 0; k < items_[idx].segments.size(); ++k) {
                  items_[idx].segments[k].active = (k == s);
                }
                auto cb = items_[idx].segments[s].on_click;
                if (close_after) {
                  close();
                } else {
                  InvalidateRect(hwnd_, nullptr, FALSE);
                }
                if (cb) {
                  cb();
                }
              }
            });
          }
        }
        y += kSegmentedH;
        break;
      }
      case PopupMenuItem::Kind::Action: {
        const D2D1_RECT_F row = D2D1::RectF(kPadX, y + 1.0F, kPadX + inner_w, y + kActionH - 1.0F);
        const bool hov = t.is_hovered(row);
        if (hov) {
          t.fill_round(row, 7.0F, item.danger ? theme_.danger_soft : theme_.hover);
        }
        const D2D1_COLOR_F fg = item.danger ? theme_.danger : theme_.text;
        const float mid_y = (row.top + row.bottom) * 0.5F;
        float text_left = row.left + 8.0F;
        if (!item.icon_name.empty()) {
          draw_quiet_glyph(t, item.icon_name, row.left + 14.0F, mid_y, 14.0F,
                           item.danger ? theme_.danger : theme_.text_2);
          text_left = row.left + 28.0F;
        } else if (item.checked) {
          t.fill_circle(row.left + 11.0F, mid_y, 3.0F, theme_.accent);
          text_left = row.left + 20.0F;
        }
        float hint_w = 0.0F;
        if (!item.badge_or_hint.empty()) {
          hint_w = res_.measure(item.badge_or_hint, f_ui_11_).width + 8.0F;
          t.draw_text(item.badge_or_hint,
                      D2D1::RectF(row.right - hint_w - 6.0F, row.top, row.right - 6.0F, row.bottom),
                      f_ui_11_, theme_.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING,
                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        }
        t.draw_text(item.label,
                    D2D1::RectF(text_left, row.top, row.right - hint_w - 8.0F, row.bottom),
                    f_ui_12_, fg, DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        t.add_hit(row, [this, idx]() {
          if (idx < items_.size()) {
            auto cb = items_[idx].on_click;
            close();
            if (cb) {
              cb();
            }
          }
        });
        y += kActionH;
        break;
      }
      case PopupMenuItem::Kind::Separator: {
        const float ly = y + kSepH * 0.5F;
        t.line(kPadX + 4.0F, ly, sz.width - kPadX - 4.0F, ly, theme_.line, 1.0F);
        y += kSepH;
        break;
      }
    }
  }

  if (rt_->EndDraw() == D2DERR_RECREATE_TARGET) {
    rt_.Reset();
    brush_.Reset();
  }
}

LRESULT CALLBACK StudioPopupMenu::wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
                                           LPARAM lp) {
  StudioPopupMenu* self = nullptr;
  if (msg == WM_NCCREATE) {
    const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
    self = static_cast<StudioPopupMenu*>(cs->lpCreateParams);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    self->hwnd_ = hwnd;
  } else {
    self = reinterpret_cast<StudioPopupMenu*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  }
  if (self != nullptr) {
    return self->handle_msg(hwnd, msg, wp, lp);
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT StudioPopupMenu::handle_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  const float scale = window_dpi_scale(hwnd);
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
    case WM_ACTIVATE:
      if (LOWORD(wp) == WA_INACTIVE) {
        close();
      }
      return 0;
    case WM_KEYDOWN:
      if (wp == VK_ESCAPE) {
        close();
        return 0;
      }
      break;
    case WM_MOUSEMOVE: {
      mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / scale;
      mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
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
    case WM_LBUTTONDOWN:
      mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / scale;
      mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
      mouse_down_ = true;
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_LBUTTONUP: {
      mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / scale;
      mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
      mouse_down_ = false;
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
    default:
      break;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace deskmate::windows::studio_ui

#endif
