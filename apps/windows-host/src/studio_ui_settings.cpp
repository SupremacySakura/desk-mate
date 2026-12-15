#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

namespace {
struct SettingsNavItem {
  SettingsSection section;
  const char* label;
};

constexpr SettingsNavItem kSettingsNavItems[] = {
    {SettingsSection::General, "通用"},
    {SettingsSection::Display, "显示与布局"},
    {SettingsSection::Touch, "触控输入"},
    {SettingsSection::Audio, "音频"},
    {SettingsSection::SystemEnv, "环境与驱动"},
    {SettingsSection::Updates, "软件更新"},
    {SettingsSection::Diagnostics, "诊断"},
};

const char* settings_section_title(SettingsSection section) {
  for (const auto& item : kSettingsNavItems) {
    if (item.section == section) {
      return item.label;
    }
  }
  return "通用";
}
}  // namespace

void StudioWindowController::show_touch_mode_menu(HWND anchor_hwnd, float dip_x,
                                                  float dip_y) {
  HMENU menu = CreatePopupMenu();
  if (menu == nullptr) {
    return;
  }
  const TouchInputMode modes[] = {
      TouchInputMode::GameTouch,
      TouchInputMode::NativeTouch,
      TouchInputMode::VirtualTrackpad,
      TouchInputMode::CompatibleGestures,
      TouchInputMode::SingleTouchOnly,
  };
  constexpr UINT kModeCount = static_cast<UINT>(std::size(modes));
  for (UINT i = 0; i < kModeCount; ++i) {
    const UINT flags =
        MF_STRING | (state_.touch_input_mode == modes[i] ? MF_CHECKED : 0);
    const std::wstring w = utf8_to_wide(touch_mode_display_name(modes[i]));
    AppendMenuW(menu, flags, kCmdTouchModeBase + i, w.c_str());
  }
  const float s = dpi_scale(anchor_hwnd);
  POINT pt{static_cast<LONG>(std::lround(dip_x * s)),
           static_cast<LONG>(std::lround(dip_y * s))};
  ClientToScreen(anchor_hwnd, &pt);
  SetForegroundWindow(anchor_hwnd);
  const UINT cmd =
      TrackPopupMenuEx(menu, TPM_RETURNCMD, pt.x, pt.y, anchor_hwnd, nullptr);
  DestroyMenu(menu);
  if (cmd >= kCmdTouchModeBase && cmd < kCmdTouchModeBase + kModeCount) {
    controller_.set_touch_input_mode(modes[cmd - kCmdTouchModeBase]);
    refresh_now();
  }
}

void StudioWindowController::reset_mirror_caret_blink() {
  mirror_caret_visible_ = true;
  if (main_hwnd_ != nullptr && editing_mirror_) {
    SetTimer(main_hwnd_, kTimerCaretId, 530, nullptr);
  }
}

void StudioWindowController::begin_mirror_edit(const std::string& initial,
                                               bool select_all) {
  editing_mirror_ = true;
  mirror_draft_ = utf8_to_wide(initial);
  mirror_caret_ = mirror_draft_.size();
  mirror_sel_anchor_ = select_all ? 0U : mirror_caret_;
  mirror_scroll_x_ = 0.0F;
  reset_mirror_caret_blink();
  if (main_hwnd_ != nullptr) {
    SetFocus(main_hwnd_);
    InvalidateRect(main_hwnd_, nullptr, FALSE);
  }
}

void StudioWindowController::commit_mirror_edit() {
  if (!editing_mirror_) {
    return;
  }
  controller_.set_update_mirror_prefix(wide_to_utf8(mirror_draft_));
  cancel_mirror_edit();
  refresh_now();
}

void StudioWindowController::cancel_mirror_edit() {
  if (!editing_mirror_) {
    return;
  }
  editing_mirror_ = false;
  mirror_draft_.clear();
  mirror_caret_ = 0;
  mirror_sel_anchor_ = 0;
  mirror_scroll_x_ = 0.0F;
  mirror_caret_visible_ = false;
  if (main_hwnd_ != nullptr) {
    KillTimer(main_hwnd_, kTimerCaretId);
    InvalidateRect(main_hwnd_, nullptr, FALSE);
  }
}

bool StudioWindowController::mirror_has_selection() const {
  return mirror_caret_ != mirror_sel_anchor_;
}

std::pair<std::size_t, std::size_t>
StudioWindowController::mirror_selection_range() const {
  return {std::min(mirror_caret_, mirror_sel_anchor_),
          std::max(mirror_caret_, mirror_sel_anchor_)};
}

void StudioWindowController::mirror_delete_selection() {
  if (!mirror_has_selection()) {
    return;
  }
  const auto [s, e] = mirror_selection_range();
  mirror_draft_.erase(s, e - s);
  mirror_caret_ = s;
  mirror_sel_anchor_ = s;
}

void StudioWindowController::mirror_insert_text(const std::wstring& text) {
  if (text.empty()) {
    return;
  }
  std::wstring clean;
  clean.reserve(text.size());
  for (wchar_t ch : text) {
    if (ch == L'\r' || ch == L'\n' || ch == L'\t') {
      continue;
    }
    if (ch >= 0x20 && ch != 0x7F) {
      clean.push_back(ch);
    }
  }
  if (clean.empty()) {
    return;
  }
  mirror_delete_selection();
  constexpr std::size_t kMaxMirrorLen = 512;
  if (mirror_draft_.size() >= kMaxMirrorLen) {
    return;
  }
  if (mirror_draft_.size() + clean.size() > kMaxMirrorLen) {
    clean.resize(kMaxMirrorLen - mirror_draft_.size());
  }
  mirror_draft_.insert(mirror_caret_, clean);
  mirror_caret_ += clean.size();
  mirror_sel_anchor_ = mirror_caret_;
}

float StudioWindowController::mirror_measure_prefix_w(std::size_t idx) const {
  if (idx == 0 || mirror_draft_.empty() || f_mono_10_ == nullptr) {
    return 0.0F;
  }
  const std::size_t clamped = std::min(idx, mirror_draft_.size());
  ComPtr<IDWriteTextLayout> layout;
  if (FAILED(res_.dw_factory_->CreateTextLayout(
          mirror_draft_.c_str(), static_cast<UINT32>(clamped), f_mono_10_.Get(),
          10000.0F, 32.0F, layout.GetAddressOf()))) {
    return 0.0F;
  }
  layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  DWRITE_TEXT_METRICS m{};
  layout->GetMetrics(&m);
  return m.widthIncludingTrailingWhitespace;
}

std::size_t StudioWindowController::mirror_hit_test_index(
    float local_x) const {
  if (mirror_draft_.empty() || f_mono_10_ == nullptr) {
    return 0;
  }
  ComPtr<IDWriteTextLayout> layout;
  if (FAILED(res_.dw_factory_->CreateTextLayout(
          mirror_draft_.c_str(), static_cast<UINT32>(mirror_draft_.size()),
          f_mono_10_.Get(), 10000.0F, 32.0F, layout.GetAddressOf()))) {
    return mirror_draft_.size();
  }
  layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  BOOL trailing = FALSE;
  BOOL inside = FALSE;
  DWRITE_HIT_TEST_METRICS htm{};
  layout->HitTestPoint(std::max(0.0F, local_x + mirror_scroll_x_), 8.0F,
                       &trailing, &inside, &htm);
  std::size_t idx = htm.textPosition + (trailing ? 1U : 0U);
  return std::min(idx, mirror_draft_.size());
}

bool StudioWindowController::handle_mirror_keydown(WPARAM wp) {
  if (!editing_mirror_ || root_mode_ != RootMode::Settings ||
      settings_section_ != SettingsSection::Updates) {
    return false;
  }
  const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
  switch (wp) {
    case VK_RETURN:
      commit_mirror_edit();
      return true;
    case VK_ESCAPE:
      cancel_mirror_edit();
      return true;
    case VK_BACK:
      if (mirror_has_selection()) {
        mirror_delete_selection();
      } else if (mirror_caret_ > 0) {
        mirror_draft_.erase(mirror_caret_ - 1, 1);
        --mirror_caret_;
        mirror_sel_anchor_ = mirror_caret_;
      }
      reset_mirror_caret_blink();
      InvalidateRect(main_hwnd_, nullptr, FALSE);
      return true;
    case VK_DELETE:
      if (mirror_has_selection()) {
        mirror_delete_selection();
      } else if (mirror_caret_ < mirror_draft_.size()) {
        mirror_draft_.erase(mirror_caret_, 1);
      }
      reset_mirror_caret_blink();
      InvalidateRect(main_hwnd_, nullptr, FALSE);
      return true;
    case VK_LEFT:
      if (!shift && mirror_has_selection()) {
        mirror_caret_ = mirror_selection_range().first;
        mirror_sel_anchor_ = mirror_caret_;
      } else if (mirror_caret_ > 0) {
        --mirror_caret_;
        if (!shift) mirror_sel_anchor_ = mirror_caret_;
      }
      reset_mirror_caret_blink();
      InvalidateRect(main_hwnd_, nullptr, FALSE);
      return true;
    case VK_RIGHT:
      if (!shift && mirror_has_selection()) {
        mirror_caret_ = mirror_selection_range().second;
        mirror_sel_anchor_ = mirror_caret_;
      } else if (mirror_caret_ < mirror_draft_.size()) {
        ++mirror_caret_;
        if (!shift) mirror_sel_anchor_ = mirror_caret_;
      }
      reset_mirror_caret_blink();
      InvalidateRect(main_hwnd_, nullptr, FALSE);
      return true;
    case VK_HOME:
      mirror_caret_ = 0;
      if (!shift) mirror_sel_anchor_ = mirror_caret_;
      reset_mirror_caret_blink();
      InvalidateRect(main_hwnd_, nullptr, FALSE);
      return true;
    case VK_END:
      mirror_caret_ = mirror_draft_.size();
      if (!shift) mirror_sel_anchor_ = mirror_caret_;
      reset_mirror_caret_blink();
      InvalidateRect(main_hwnd_, nullptr, FALSE);
      return true;
    case 'A':
      if (ctrl) {
        mirror_sel_anchor_ = 0;
        mirror_caret_ = mirror_draft_.size();
        reset_mirror_caret_blink();
        InvalidateRect(main_hwnd_, nullptr, FALSE);
        return true;
      }
      return false;
    case 'C':
      if (ctrl) {
        if (mirror_has_selection()) {
          const auto [s, e] = mirror_selection_range();
          copy_to_clipboard(main_hwnd_,
                            wide_to_utf8(mirror_draft_.substr(s, e - s)));
        } else if (!mirror_draft_.empty()) {
          copy_to_clipboard(main_hwnd_, wide_to_utf8(mirror_draft_));
        }
        return true;
      }
      return false;
    case 'X':
      if (ctrl) {
        if (mirror_has_selection()) {
          const auto [s, e] = mirror_selection_range();
          copy_to_clipboard(main_hwnd_,
                            wide_to_utf8(mirror_draft_.substr(s, e - s)));
          mirror_delete_selection();
          reset_mirror_caret_blink();
          InvalidateRect(main_hwnd_, nullptr, FALSE);
        }
        return true;
      }
      return false;
    case 'V':
      if (ctrl) {
        mirror_insert_text(read_clipboard_text(main_hwnd_));
        reset_mirror_caret_blink();
        InvalidateRect(main_hwnd_, nullptr, FALSE);
        return true;
      }
      return false;
    default:
      return false;
  }
}

bool StudioWindowController::handle_mirror_char(WPARAM wp) {
  if (!editing_mirror_ || root_mode_ != RootMode::Settings ||
      settings_section_ != SettingsSection::Updates) {
    return false;
  }
  const wchar_t ch = static_cast<wchar_t>(wp);
  if (ch < 0x20 || ch == 0x7F) {
    return true;
  }
  mirror_insert_text(std::wstring(1, ch));
  reset_mirror_caret_blink();
  InvalidateRect(main_hwnd_, nullptr, FALSE);
  return true;
}

// MARK: - Settings Left Sidebar

float StudioWindowController::draw_settings_sidebar(const RenderTarget& t,
                                                    float x, float y, float w) {
  const ThemePalette& p = *t.theme;
  const float pad_x = 12.0F;
  const D2D1_RECT_F back_r =
      D2D1::RectF(x + pad_x, y, x + w - pad_x, y + 32.0F);
  if (t.is_hovered(back_r)) {
    t.fill_round(back_r, 8.0F, p.subtle);
  }
  draw_quiet_glyph(t, "back", back_r.left + 17.0F,
                   (back_r.top + back_r.bottom) * 0.5F, 14.0F, p.ink);
  t.draw_text("设置",
              D2D1::RectF(back_r.left + 30.0F, back_r.top, back_r.right - 8.0F,
                          back_r.bottom),
              f_ui_14_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(back_r, [this] {
    cancel_mirror_edit();
    root_mode_ = RootMode::Home;
    sidebar_scroll_y_ = 0.0F;
    right_scroll_y_ = 0.0F;
    InvalidateRect(main_hwnd_, nullptr, FALSE);
  });
  y += 42.0F;

  for (const auto& item : kSettingsNavItems) {
    const bool active = (settings_section_ == item.section);
    const D2D1_RECT_F nr = D2D1::RectF(x + pad_x, y, x + w - pad_x, y + 36.0F);
    if (active) {
      t.fill_round(nr, 10.0F, p.subtle);
    } else if (t.is_hovered(nr)) {
      t.fill_round(nr, 10.0F, p.row_hover);
    }

    const float icx = nr.left + 18.0F;
    const float icy = (nr.top + nr.bottom) * 0.5F;
    const D2D1_COLOR_F ic = active ? p.ink : p.ink_secondary;
    switch (item.section) {
      case SettingsSection::General:
        draw_quiet_glyph(t, "settings", icx, icy, 16.0F, ic);
        break;
      case SettingsSection::Display:
        draw_quiet_glyph(t, "display", icx, icy, 16.0F, ic);
        break;
      case SettingsSection::Touch:
        draw_quiet_glyph(t, "touch", icx, icy, 16.0F, ic);
        break;
      case SettingsSection::Audio:
        draw_quiet_glyph(t, "audio", icx, icy, 16.0F, ic);
        break;
      case SettingsSection::SystemEnv:
        draw_quiet_glyph(t, "permissions", icx, icy, 16.0F, ic);
        break;
      case SettingsSection::Updates:
        draw_quiet_glyph(t, "update", icx, icy, 16.0F, ic);
        break;
      case SettingsSection::Diagnostics:
        draw_quiet_glyph(t, "diagnostics", icx, icy, 16.0F, ic);
        break;
    }

    t.draw_text(item.label,
                D2D1::RectF(nr.left + 34.0F, nr.top, nr.right - 10.0F, nr.bottom),
                active ? f_ui_12_b_.Get() : f_ui_12_.Get(),
                active ? p.ink : p.ink_secondary, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const SettingsSection sec = item.section;
    t.add_hit(nr, [this, sec] {
      if (settings_section_ != sec) {
        cancel_mirror_edit();
        settings_section_ = sec;
        right_scroll_y_ = 0.0F;
        InvalidateRect(main_hwnd_, nullptr, FALSE);
      }
    });
    y += 40.0F;
  }

  return y + 10.0F;
}

// MARK: - Settings Right Detail Pane

float StudioWindowController::draw_settings_detail_pane(const RenderTarget& t,
                                                        float x, float y,
                                                        float w) {
  const ThemePalette& p = *t.theme;
  const float col_w = std::min(720.0F, w);
  const float col_x = x + std::max(0.0F, (w - col_w) * 0.5F);
  t.draw_text(settings_section_title(settings_section_),
              D2D1::RectF(col_x, y, col_x + col_w, y + 28.0F),
              f_ui_20_l_.Get(), p.ink);
  y += 38.0F;

  switch (settings_section_) {
    case SettingsSection::General:
      return draw_settings_general(t, col_x, y, col_w);
    case SettingsSection::Display:
      return draw_settings_display(t, col_x, y, col_w);
    case SettingsSection::Touch:
      return draw_settings_touch(t, col_x, y, col_w);
    case SettingsSection::Audio:
      return draw_settings_audio(t, col_x, y, col_w);
    case SettingsSection::SystemEnv:
      return draw_settings_system(t, col_x, y, col_w);
    case SettingsSection::Updates:
      return draw_settings_updates(t, col_x, y, col_w);
    case SettingsSection::Diagnostics:
      return draw_diagnostics_tab(t, col_x, y, col_w);
  }
  return y;
}

float StudioWindowController::draw_settings_general(const RenderTarget& t,
                                                    float x, float y, float w) {
  const ThemePalette& p = *t.theme;
  const float top = y;
  const float err_h = state_.startup_error.empty() ? 0.0F : 48.0F;
  const float card_h = 56.0F + err_h + 56.0F + 56.0F + 56.0F + 56.0F;
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 18.0F, p.surface);

  y = draw_toggle_row(t, x, y, w, "登录时打开桌伴副屏", state_.startup_summary,
                      state_.launch_at_login, [this] {
                        controller_.set_launch_at_login(!state_.launch_at_login);
                        refresh_now();
                      });
  if (!state_.startup_error.empty()) {
    t.line(x, y, x + w, y, p.soft_hairline, 1.0F);
    t.fill_rect(D2D1::RectF(x + 1.0F, y, x + w - 1.0F, y + err_h),
                p.warning_wash);
    t.draw_text(
        state_.startup_error,
        D2D1::RectF(x + 16.0F, y + 10.0F, x + w - 144.0F, y + err_h - 6.0F),
        f_mono_10_.Get(), p.ink_secondary);
    draw_secondary_button(t, x + w - 130.0F, y + 9.0F, "启动应用设置",
                          f_ui_11_.Get(),
                          [this] { controller_.open_startup_settings(); },
                          114.0F);
    y += err_h;
  }
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);
  y = draw_toggle_row(
      t, x, y, w, "打开应用后自动启动服务",
      "与上方开机启动同时开启后，登录 Windows 即可自动提供 USB 扩展串流服务。",
      state_.auto_start_service, [this] {
        controller_.set_auto_start_service(!state_.auto_start_service);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);
  y = draw_toggle_row(
      t, x, y, w, "插入设备时自动连接",
      "关闭后插入平板仅在左侧「待连接设备」显示，点击连接后再唤起平板软件（避免打断充电或文件传输）。",
      state_.auto_connect_on_plug, [this] {
        controller_.set_auto_connect_on_plug(!state_.auto_connect_on_plug);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);
  y = draw_toggle_row(
      t, x, y, w, "跨端剪贴板同步（纯 USB）",
      "自动双向同步纯文本剪贴板，无需网络权限（仅支持 UTF-8 纯文本，上限 64 KB）。",
      state_.clipboard_sync_enabled, [this] {
        controller_.set_clipboard_sync_enabled(!state_.clipboard_sync_enabled);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);

  t.draw_text("当前串流服务",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 122.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.ink);
  draw_status_badge(
      t, x + 118.0F, y + 8.0F, state_.service_running ? "运行中" : "已停止",
      state_.service_running ? Tone::Positive : Tone::Neutral,
      f_ui_10_b_.Get());
  t.draw_text(
      state_.service_running ? "正在监听 USB 平板/手机连接并管理画面会话"
                             : "服务已停止，不会自动接管 USB 设备",
      D2D1::RectF(x + 16.0F, y + 31.0F, x + w - 114.0F, y + 49.0F),
      f_ui_11_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
      DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  if (state_.service_running) {
    draw_secondary_button(t, x + w - 100.0F, y + 13.0F, "停止服务",
                          f_ui_11_b_.Get(), [this] {
                            controller_.set_service_running(false);
                            refresh_now();
                          }, 84.0F);
  } else {
    draw_primary_button(t, x + w - 100.0F, y + 12.0F, "启动服务",
                        f_ui_12_.Get(), [this] {
                          controller_.set_service_running(true);
                          refresh_now();
                        }, 84.0F);
  }
  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 18.0F, p.hairline,
                 1.0F);
  return top + card_h + 16.0F;
}

float StudioWindowController::draw_settings_display(const RenderTarget& t,
                                                    float x, float y, float w) {
  const ThemePalette& p = *t.theme;
  const float top = y;
  const float choices_h =
      (!state_.auto_virtual_display && !state_.choices.empty())
          ? (38.0F + static_cast<float>(state_.choices.size()) * 38.0F)
          : 0.0F;
  const float card_h =
      56.0F + 56.0F + 56.0F + 74.0F + 74.0F + 52.0F + choices_h + 52.0F;
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 18.0F, p.surface);

  y = draw_toggle_row(t, x, y, w, "画面推流",
                      "编码发送扩展桌面至已连接设备（当前状态：" + state_.video +
                          "）",
                      state_.video_enabled, [this] {
                        controller_.set_video_enabled(!state_.video_enabled);
                        refresh_now();
                      });
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);

  y = draw_toggle_row(
      t, x, y, w, "自动匹配设备分辨率与扩展屏",
      "连接时按设备协商分辨率编码，并优先使用未占用的扩展显示器",
      state_.auto_virtual_display, [this] {
        controller_.set_auto_virtual_display(!state_.auto_virtual_display);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);

  y = draw_toggle_row(
      t, x, y, w, "拔插自动恢复副屏窗口",
      "断开重连并重建虚拟扩展屏后，自动将原副屏上仍在运行的窗口归位到上次位置",
      state_.window_snapback_enabled, [this] {
        controller_.set_window_snapback_enabled(!state_.window_snapback_enabled);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);

  t.draw_text("默认扩展位置",
              D2D1::RectF(x + 16.0F, y + 10.0F, x + 160.0F, y + 28.0F),
              f_ui_12_b_.Get(), p.ink);
  t.draw_text("相对 Windows 主屏的对齐方向",
              D2D1::RectF(x + 170.0F, y + 11.0F, x + w - 16.0F, y + 28.0F),
              f_ui_10_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
  draw_position_segment_bar(t, x + 16.0F, y + 34.0F, w - 32.0F, state_.position,
                            [this](DisplayPosition pos) {
                              controller_.set_default_position(pos);
                              refresh_now();
                            });
  y += 74.0F;
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);

  t.draw_text("虚拟屏默认缩放",
              D2D1::RectF(x + 16.0F, y + 10.0F, x + 160.0F, y + 28.0F),
              f_ui_12_b_.Get(), p.ink);
  t.draw_text("调用 Windows 原生缩放，小屏建议 150%–200%",
              D2D1::RectF(x + 170.0F, y + 11.0F, x + w - 16.0F, y + 28.0F),
              f_ui_10_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
  {
    static constexpr int kDefaultScales[8] = {0,   100, 125, 150,
                                              175, 200, 250, 300};
    const float bar_x = x + 16.0F;
    const float bar_y = y + 34.0F;
    const float bar_w = w - 32.0F;
    const float bar_h = 30.0F;
    t.fill_round(D2D1::RectF(bar_x, bar_y, bar_x + bar_w, bar_y + bar_h),
                 8.0F, p.subtle);
    const float inset = 3.0F;
    const float gap = 2.0F;
    const float seg_w = (bar_w - inset * 2.0F - gap * 7.0F) / 8.0F;
    for (int i = 0; i < 8; ++i) {
      const int pct = kDefaultScales[i];
      const float sx = bar_x + inset + static_cast<float>(i) * (seg_w + gap);
      const D2D1_RECT_F sr =
          D2D1::RectF(sx, bar_y + inset, sx + seg_w, bar_y + bar_h - inset);
      const bool active = (state_.default_virtual_scale_percent == pct);
      const std::string lbl =
          (pct == 0) ? std::string("自动") : (std::to_string(pct) + "%");
      draw_segment_option(t, sr, lbl, active,
                          active ? f_ui_10_b_.Get() : f_ui_10_.Get(),
                          [this, pct] {
                            controller_.set_default_virtual_scale_percent(pct);
                            refresh_now();
                          });
    }
  }
  y += 74.0F;
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);

  t.draw_text("输出帧率",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 160.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.ink);
  t.draw_text("在客户端设备「桌伴副屏」设置中切换目标帧率",
              D2D1::RectF(x + 16.0F, y + 28.0F, x + w - 170.0F, y + 46.0F),
              f_ui_10_.Get(), p.ink_muted);
  t.draw_text(
      state_.negotiated_refresh_label.empty()
          ? "跟随客户端"
          : ("跟随客户端 · " + state_.negotiated_refresh_label),
      D2D1::RectF(x + w - 170.0F, y, x + w - 16.0F, y + 52.0F),
      f_mono_10_.Get(), p.ink_secondary, DWRITE_TEXT_ALIGNMENT_TRAILING,
      DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  y += 52.0F;

  if (!state_.auto_virtual_display && !state_.choices.empty()) {
    t.line(x, y, x + w, y, p.soft_hairline, 1.0F);
    t.draw_text("选择物理 / 虚拟显示器",
                D2D1::RectF(x + 16.0F, y + 9.0F, x + 220.0F, y + 27.0F),
                f_ui_12_b_.Get(), p.ink);
    t.draw_text(state_.source,
                D2D1::RectF(x + 220.0F, y + 10.0F, x + w - 16.0F, y + 27.0F),
                f_mono_10_.Get(), p.ink_secondary,
                DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                true);
    y += 34.0F;
    for (const auto& ch : state_.choices) {
      const bool sel = (state_.selected_monitor == ch.handle);
      const D2D1_RECT_F cr =
          D2D1::RectF(x + 16.0F, y, x + w - 16.0F, y + 32.0F);
      t.fill_round(cr, 10.0F, sel ? p.accent_soft : p.subtle);
      if (sel) {
        t.stroke_round(cr, 10.0F, p.accent_border, 1.0F);
      }
      const float cy = (cr.top + cr.bottom) * 0.5F;
      t.fill_circle(cr.left + 14.0F, cy, sel ? 3.5F : 3.0F,
                    sel ? p.accent : p.hairline);
      t.draw_text(
          ch.title,
          D2D1::RectF(cr.left + 26.0F, cr.top, cr.right - 74.0F, cr.bottom),
          sel ? f_ui_11_b_.Get() : f_ui_11_.Get(), sel ? p.accent : p.ink,
          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
          true);
      if (sel) {
        t.draw_text("当前使用",
                    D2D1::RectF(cr.right - 70.0F, cr.top, cr.right - 12.0F,
                                cr.bottom),
                    f_ui_10_b_.Get(), p.accent, DWRITE_TEXT_ALIGNMENT_TRAILING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
      t.add_hit(cr, [this, h = ch.handle] {
        controller_.choose_monitor(h);
        refresh_now();
      });
      y += 38.0F;
    }
    y += 4.0F;
  }

  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);
  t.draw_text("Windows 显示设置",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 220.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.ink);
  t.draw_text("如需扩展屏幕而非镜像主屏，可在系统中配置多显示器或安装 IddCx 虚拟屏驱动。",
              D2D1::RectF(x + 16.0F, y + 28.0F, x + w - 124.0F, y + 46.0F),
              f_ui_10_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  draw_secondary_button(t, x + w - 116.0F, y + 11.0F, "显示设置",
                        f_ui_11_b_.Get(),
                        [] { open_shell_target(L"ms-settings:display"); },
                        100.0F);
  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 18.0F, p.hairline,
                 1.0F);
  return top + card_h + 16.0F;
}

float StudioWindowController::draw_settings_touch(const RenderTarget& t,
                                                  float x, float y, float w) {
  const ThemePalette& p = *t.theme;
  const float top = y;
  const auto gestures = touch_mode_gesture_rows(state_.touch_input_mode);
  const auto guidance = touch_mode_trackpad_guidance(state_.touch_input_mode);
  const std::string summary = touch_mode_summary_text(state_.touch_input_mode);
  const float summary_h = std::max(
      34.0F,
      std::ceil(res_.measure(summary, f_ui_11_.Get(), std::max(120.0F, w - 32.0F))
                    .height) +
          8.0F);
  const bool show_cap_row =
      touch_mode_uses_native_when_available(state_.touch_input_mode) ||
      state_.touch_input_mode == TouchInputMode::VirtualTrackpad;
  float detail_h = 14.0F + summary_h;
  if (show_cap_row) detail_h += 34.0F;
  if (!gestures.empty()) {
    detail_h += static_cast<float>(gestures.size()) * 22.0F + 6.0F;
  }
  if (!guidance.empty()) {
    detail_h += static_cast<float>(guidance.size()) * 22.0F + 20.0F;
  }

  const float card_h = 56.0F + 56.0F + detail_h;
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 18.0F, p.surface);
  y = draw_toggle_row(
      t, x, y, w, "平板触控回传",
      "选择 Windows 如何接收客户端触控；支持按场景切换触控模式并实时生效。",
      state_.input_enabled, [this] {
        controller_.set_input_enabled(!state_.input_enabled);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);

  t.draw_text("输入模式",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 220.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.ink);
  t.draw_text("选择单指、多指手势或原生触摸/触控板映射方式",
              D2D1::RectF(x + 16.0F, y + 31.0F, x + w - 210.0F, y + 49.0F),
              f_ui_11_.Get(), p.ink_muted);
  const std::string mode_label =
      touch_mode_display_name(state_.touch_input_mode);
  const float mode_w =
      std::ceil(res_.measure(mode_label, f_ui_11_b_.Get()).width) + 38.0F;
  const D2D1_RECT_F mode_btn =
      D2D1::RectF(x + w - 16.0F - mode_w, y + 13.0F, x + w - 16.0F, y + 43.0F);
  t.fill_round(mode_btn, 10.0F, p.subtle);
  t.draw_text(mode_label,
              D2D1::RectF(mode_btn.left + 8.0F, mode_btn.top,
                          mode_btn.right - 24.0F, mode_btn.bottom),
              f_ui_11_b_.Get(), p.ink,
              DWRITE_TEXT_ALIGNMENT_CENTER,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  draw_quiet_glyph(t, "chevron-down", mode_btn.right - 15.0F,
                   (mode_btn.top + mode_btn.bottom) * 0.5F, 12.0F, p.ink);
  t.add_hit(mode_btn, [this, mode_btn] {
    show_touch_mode_menu(main_hwnd_, mode_btn.left, mode_btn.bottom + 2.0F);
  });
  y += 56.0F;
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);

  float dy = y + 12.0F;
  if (show_cap_row) {
    const bool native_ok = state_.touch_capability.native_touch_available;
    const float bw = draw_status_badge(
        t, x + 16.0F, dy,
        state_.touch_input_mode == TouchInputMode::NativeTouch
            ? (native_ok ? "原生触摸可用" : "兼容手势映射回退")
            : "相对触控板手势模拟",
        native_ok ? Tone::Positive : Tone::Neutral, f_ui_10_b_.Get());
    t.draw_text(state_.touch_capability.active_backend_label,
                D2D1::RectF(x + 24.0F + bw, dy, x + w - 120.0F, dy + 22.0F),
                f_mono_10_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    if (state_.touch_input_mode == TouchInputMode::VirtualTrackpad) {
      draw_secondary_button(
          t, x + w - 110.0F, dy - 4.0F, "触控板设置", f_ui_11_.Get(),
          [] { open_shell_target(L"ms-settings:devices-touchpad"); }, 94.0F);
    }
    dy += 32.0F;
  }

  t.draw_text(summary,
              D2D1::RectF(x + 16.0F, dy, x + w - 16.0F, dy + summary_h),
              f_ui_11_.Get(), p.ink_secondary);
  dy += summary_h;

  for (const auto& row : gestures) {
    t.draw_text(row.fingers,
                D2D1::RectF(x + 16.0F, dy, x + 100.0F, dy + 20.0F),
                f_ui_11_b_.Get(), p.ink);
    t.draw_text(row.description,
                D2D1::RectF(x + 106.0F, dy, x + w - 16.0F, dy + 20.0F),
                f_ui_11_.Get(), p.ink_secondary);
    dy += 22.0F;
  }
  if (!guidance.empty()) {
    const float box_h = static_cast<float>(guidance.size()) * 20.0F + 16.0F;
    const D2D1_RECT_F gbox =
        D2D1::RectF(x + 16.0F, dy, x + w - 16.0F, dy + box_h);
    t.fill_round(gbox, 10.0F, p.subtle);
    float gy = dy + 8.0F;
    for (const auto& line : guidance) {
      t.draw_text(line, D2D1::RectF(x + 26.0F, gy, x + w - 26.0F, gy + 20.0F),
                  f_ui_11_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
      gy += 20.0F;
    }
  }
  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 18.0F, p.hairline,
                 1.0F);
  return top + card_h + 16.0F;
}

float StudioWindowController::draw_settings_audio(const RenderTarget& t,
                                                  float x, float y, float w) {
  const ThemePalette& p = *t.theme;
  std::string targets_names;
  for (const auto& s : state_.active_sessions) {
    if (!s.device_id.empty() &&
        state_.audio_target_device_ids.count(s.device_id) != 0) {
      if (!targets_names.empty()) targets_names += "、";
      targets_names += s.device_name;
    }
  }
  const bool has_err = !state_.audio_error.empty();
  const float top = y;
  const float card_h = 58.0F + 56.0F + (has_err ? 36.0F : 0.0F);
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 18.0F, p.surface);

  t.draw_text("音频输出状态",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 124.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.ink);
  const std::string badge =
      state_.audio_active
          ? (state_.audio_mute_host ? "设备端播放 · 本机静音"
                                    : "设备端 + 本机同播")
          : "仅电脑本机";
  draw_status_badge(t, x + 120.0F, y + 8.0F, badge,
                    state_.audio_active ? Tone::Accent : Tone::Neutral,
                    f_ui_10_b_.Get());
  const std::string sub =
      targets_names.empty()
          ? "在首页左侧设备列表点击扬声器图标，即可随时切换是否向对应设备输出音频。"
          : ("当前输出目标：" + targets_names);
  t.draw_text(sub, D2D1::RectF(x + 16.0F, y + 32.0F, x + w - 16.0F, y + 52.0F),
              f_ui_11_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  y += 58.0F;
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);

  y = draw_toggle_row(
      t, x, y, w, "路由时本机静音",
      "向已连接设备输出电脑音频时自动静音本机扬声器；全部关闭后自动恢复。",
      state_.audio_mute_host, [this] {
        controller_.set_audio_mute_host(!state_.audio_mute_host);
        refresh_now();
      });

  if (has_err) {
    t.line(x, y, x + w, y, p.soft_hairline, 1.0F);
    t.fill_rect(D2D1::RectF(x + 1.0F, y, x + w - 1.0F, y + 35.0F),
                p.warning_wash);
    t.draw_text(state_.audio_error,
                D2D1::RectF(x + 16.0F, y, x + w - 16.0F, y + 36.0F),
                f_ui_11_.Get(), p.warning, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  }
  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 18.0F, p.hairline,
                 1.0F);
  return top + card_h + 16.0F;
}

float StudioWindowController::draw_settings_system(const RenderTarget& t,
                                                   float x, float y, float w) {
  const ThemePalette& p = *t.theme;
  const float top = y;
  const float card_h = 416.0F;
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 18.0F, p.surface);
  auto sys_row = [&](int idx, const char* title, const char* badge, Tone tone,
                     const std::string& detail, const char* btn_label,
                     std::function<void()> on_btn,
                     const char* secondary_btn_label = nullptr,
                     std::function<void()> on_secondary_btn = {}) {
    const float ry = top + idx * 52.0F;
    if (idx > 0) t.line(x, ry, x + w, ry, p.soft_hairline, 1.0F);
    t.draw_text(title, D2D1::RectF(x + 16.0F, ry + 8.0F, x + 132.0F, ry + 26.0F),
                f_ui_12_b_.Get(), p.ink);
    draw_status_badge(t, x + 130.0F, ry + 6.0F, badge, tone, f_ui_10_b_.Get());
    const float right_reserve =
        (secondary_btn_label != nullptr && on_secondary_btn) ? 204.0F : 126.0F;
    t.draw_text(
        detail,
        D2D1::RectF(x + 16.0F, ry + 29.0F, x + w - right_reserve, ry + 47.0F),
        f_ui_11_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    if (secondary_btn_label != nullptr && on_secondary_btn) {
      draw_secondary_button(t, x + w - 196.0F, ry + 11.0F, secondary_btn_label,
                            f_ui_11_.Get(), std::move(on_secondary_btn), 72.0F);
    }
    if (btn_label != nullptr && on_btn) {
      draw_secondary_button(t, x + w - 116.0F, ry + 11.0F, btn_label,
                            f_ui_11_.Get(), std::move(on_btn), 100.0F);
    }
  };
  sys_row(0, "画面采集编码",
          state_.hevc_main10_available
              ? "HEVC Main10 / H.264"
              : (state_.hevc_available ? "HEVC / H.264" : "H.264"),
          Tone::Positive,
          state_.hevc_main10_available
              ? "DXGI Desktop Duplication + Media Foundation 10-bit 硬件 Main10 / H.264"
              : "DXGI Desktop Duplication + Media Foundation 硬件/软件回退",
          nullptr, {});
  const std::string vdd_badge =
      state_.vdd_installed
          ? (state_.vdd_backend_name.empty() ? std::string("虚拟屏就绪")
                                             : state_.vdd_backend_name)
          : std::string("未安装");
  const bool bundled_vdd = has_bundled_parsec_vdd();
  const bool bundled_zadig = has_bundled_zadig();
  sys_row(1, "虚拟屏驱动", vdd_badge.c_str(),
          state_.vdd_installed ? Tone::Positive : Tone::Warning,
          !state_.vdd_status_detail.empty()
              ? state_.vdd_status_detail
              : (bundled_vdd
                     ? "点击右侧「安装驱动」可运行随附的 Parsec VDD 安装包"
                     : "安装 Parsec VDD 或 MttVDD 即可为平板创建独立虚拟扩展屏"),
          state_.vdd_installed ? "显示设置"
                               : (bundled_vdd ? "安装驱动" : "获取驱动"),
          [this] {
            if (state_.vdd_installed) {
              open_shell_target(L"ms-settings:display");
            } else {
              launch_parsec_vdd_or_web();
            }
          });
  sys_row(2, "触控输入注入",
          state_.native_touch_available ? "原生触摸可用" : "SendInput 就绪",
          Tone::Positive,
          state_.native_touch_available
              ? "支持 Win32 多点触摸注入 (InitializeTouchInjection) 与键鼠映射"
              : "支持 SendInput 全桌面鼠标、滚轮与手势快捷键映射",
          nullptr, {});

  const bool use_auto_bind = state_.has_wdi_bind_helper;
  const std::string usb_detail =
      !state_.winusb_bind_message.empty()
          ? state_.winusb_bind_message
          : (state_.driver_missing
                 ? (!state_.driver_hint.empty()
                        ? state_.driver_hint
                        : "请为 18D1:2D0x AOA 接口绑定 WinUSB 驱动或安装 UsbDk")
                 : "libusb + WinUSB / UsbDk 配件枚举通道已启用");
  const char* usb_primary_lbl =
      state_.driver_missing
          ? (use_auto_bind
                 ? (state_.winusb_binding ? "绑定中…" : "一键绑定")
                 : (bundled_zadig ? "启动 Zadig" : "获取 Zadig"))
          : (use_auto_bind
                 ? (state_.winusb_binding ? "绑定中…" : "重新绑定")
                 : "设备管理器");
  sys_row(3, "USB AOA 驱动", state_.driver_missing ? "待绑定 WinUSB" : "就绪",
          state_.driver_missing ? Tone::Warning : Tone::Positive, usb_detail,
          usb_primary_lbl,
          [this, use_auto_bind, missing = state_.driver_missing] {
            if (use_auto_bind) {
              if (!state_.winusb_binding) {
                controller_.bind_winusb_driver();
                refresh_now();
              }
            } else if (missing) {
              launch_zadig_or_web();
            } else {
              open_shell_target(L"devmgmt.msc");
            }
          },
          (use_auto_bind && bundled_zadig) ? "Zadig" : nullptr,
          (use_auto_bind && bundled_zadig)
              ? std::function<void()>([] { launch_zadig_or_web(); })
              : std::function<void()>{});

  const bool bundled_usbdk = state_.has_bundled_usbdk || has_bundled_usbdk();
  const char* usbdk_badge =
      state_.usbdk_active
          ? "已启用"
          : (state_.usbdk_installed ? "已安装" : "未安装");
  const std::string usbdk_detail =
      !state_.usbdk_install_message.empty()
          ? state_.usbdk_install_message
          : (state_.usbdk_installed
                 ? "支持免开安卓 USB 调试、在 MIDI/MTP/仅充电等任意模式下直接切换 AOA"
                 : "可选安装：支持免开安卓 USB 调试、在任意 USB 模式下直连，且不替换手机原有驱动");
  sys_row(4, "UsbDk 免调试", usbdk_badge,
          state_.usbdk_installed ? Tone::Positive : Tone::Neutral, usbdk_detail,
          state_.usbdk_installed
              ? nullptr
              : (state_.usbdk_installing
                     ? "安装中…"
                     : (bundled_usbdk ? "一键安装" : "获取 UsbDk")),
          state_.usbdk_installed
              ? std::function<void()>{}
              : std::function<void()>([this, bundled_usbdk] {
                  if (bundled_usbdk) {
                    if (!state_.usbdk_installing) {
                      controller_.install_usbdk_driver();
                      refresh_now();
                    }
                  } else {
                    launch_usbdk_web();
                  }
                }));

  const bool has_conflicts = !state_.usb_conflicts.empty();
  const std::string conflict_badge =
      has_conflicts
          ? ("发现 " + std::to_string(state_.usb_conflicts.size()) + " 项冲突")
          : "无冲突";
  const std::string conflict_detail =
      !state_.usb_conflicts_message.empty()
          ? state_.usb_conflicts_message
          : (has_conflicts
                 ? ("疑似占用 USB：" +
                    format_usb_conflict_names(state_.usb_conflicts))
                 : "自动检测 adb / hdc / 华为手机助手等可能抢占 USB 端口的进程");
  sys_row(5, "USB 端口占用", conflict_badge.c_str(),
          has_conflicts ? Tone::Warning : Tone::Positive, conflict_detail,
          has_conflicts
              ? (state_.usb_conflicts_resolving ? "关闭中…" : "一键关闭")
              : "立即检测",
          [this, has_conflicts] {
            if (has_conflicts) {
              if (!state_.usb_conflicts_resolving) {
                controller_.resolve_usb_conflicts();
                refresh_now();
              }
            } else {
              controller_.scan_usb_conflicts_now();
              refresh_now();
            }
          });

  const std::string vbcable_detail =
      !state_.vbcable_status_detail.empty()
          ? state_.vbcable_status_detail
          : (state_.vbcable_installed
                 ? "已检测到 CABLE Input，开启设备麦克风后系统录音端选择 CABLE Output"
                 : "可选安装免费 VB-Cable 驱动，将平板作为电脑虚拟麦克风使用");
  sys_row(6, "虚拟麦克风驱动",
          state_.vbcable_installed ? "VB-Cable 就绪" : "未安装",
          state_.vbcable_installed ? Tone::Positive : Tone::Neutral,
          vbcable_detail,
          state_.vbcable_installed ? "重新检测" : "获取 VB-Cable",
          [this, installed = state_.vbcable_installed] {
            if (installed) {
              controller_.refresh_virtual_mic_driver();
              refresh_now();
            } else {
              open_shell_target_utf8("https://vb-audio.com/Cable/");
            }
          },
          state_.vbcable_installed ? nullptr : "重新检测",
          state_.vbcable_installed
              ? std::function<void()>{}
              : std::function<void()>([this] {
                  controller_.refresh_virtual_mic_driver();
                  refresh_now();
                }));

  const bool relaunch_busy =
      state_.uipi_relaunch_in_progress || state_.elevated_restart_requested;
  const std::string priv_detail =
      state_.is_elevated
          ? std::string("已具备管理员权限，可正常操作提权运行的绘图软件与系统窗口")
          : (!state_.uipi_relaunch_message.empty()
                 ? state_.uipi_relaunch_message
                 : std::string("默认以普通权限运行；若需向管理员窗口注入手写笔或触控，可点击提权重启"));
  sys_row(7, "运行权限",
          state_.is_elevated ? "管理员权限" : "标准权限",
          state_.is_elevated ? Tone::Positive : Tone::Neutral,
          priv_detail,
          state_.is_elevated
              ? nullptr
              : (relaunch_busy ? "请求中…" : "以管理员重启"),
          state_.is_elevated
              ? std::function<void()>{}
              : std::function<void()>([this] {
                  if (controller_.trigger_elevated_restart()) {
                    refresh_now();
                  }
                }));

  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 18.0F, p.hairline,
                 1.0F);
  return top + card_h + 16.0F;
}

float StudioWindowController::draw_settings_updates(const RenderTarget& t,
                                                    float x, float y, float w) {
  const ThemePalette& p = *t.theme;
  const auto& upd = state_.update;
  const bool upd_busy =
      (upd.phase == UpdatePhase::Checking ||
       upd.phase == UpdatePhase::Downloading ||
       upd.phase == UpdatePhase::Verifying ||
       upd.phase == UpdatePhase::Installing);
  const bool show_prog =
      (upd.phase == UpdatePhase::Downloading ||
       upd.phase == UpdatePhase::Verifying ||
       upd.phase == UpdatePhase::Installing);
  const bool show_notes =
      (upd.phase == UpdatePhase::Available && !upd.release_notes.empty());
  const float top_row_h = show_prog ? 74.0F : 60.0F;
  const float notes_h = show_notes ? 42.0F : 0.0F;
  const float mirror_row_h = 78.0F;
  const float legacy_row_h = 58.0F;
  const float upd_top = y;
  const float upd_h = top_row_h + notes_h + 56.0F + mirror_row_h + legacy_row_h;
  t.fill_round(D2D1::RectF(x, upd_top, x + w, upd_top + upd_h), 16.0F,
               p.surface);

  Tone upd_tone = Tone::Neutral;
  std::string upd_badge_buf = "v" + upd.current_version;
  switch (upd.phase) {
    case UpdatePhase::Idle:
      break;
    case UpdatePhase::Checking:
      upd_badge_buf = "检查中";
      break;
    case UpdatePhase::UpToDate:
      upd_badge_buf = "已是最新";
      upd_tone = Tone::Positive;
      break;
    case UpdatePhase::Available:
      upd_badge_buf = "v" + upd.available_version + " 可用";
      upd_tone = Tone::Accent;
      break;
    case UpdatePhase::Downloading:
      upd_badge_buf =
          "下载中 " +
          std::to_string(static_cast<int>(std::lround(upd.progress * 100.0))) +
          "%";
      upd_tone = Tone::Accent;
      break;
    case UpdatePhase::Verifying:
      upd_badge_buf = "校验签名中";
      upd_tone = Tone::Accent;
      break;
    case UpdatePhase::Installing:
      upd_badge_buf = "正在替换重启";
      upd_tone = Tone::Accent;
      break;
    case UpdatePhase::Failed:
      upd_badge_buf = "更新失败";
      upd_tone = Tone::Warning;
      break;
  }

  t.draw_text("当前版本 v" + upd.current_version,
              D2D1::RectF(x + 16.0F, y + 10.0F, x + 154.0F, y + 28.0F),
              f_ui_12_b_.Get(), p.ink);
  draw_status_badge(t, x + 148.0F, y + 8.0F, upd_badge_buf, upd_tone,
                    f_ui_10_b_.Get());
  const std::string upd_sub =
      !upd.error_message.empty() ? upd.error_message : upd.status_text;
  const float upd_btn_reserve =
      (upd.phase == UpdatePhase::Available) ? 288.0F : 198.0F;
  t.draw_text(
      upd_sub,
      D2D1::RectF(x + 16.0F, y + 32.0F, x + w - upd_btn_reserve, y + 51.0F),
      f_ui_11_.Get(), upd.phase == UpdatePhase::Failed ? p.warning : p.ink_muted,
      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);

  draw_secondary_button(
      t, x + w - 94.0F, y + 14.0F, "Releases", f_ui_10_b_.Get(),
      [rel = upd.release_url] { open_shell_target_utf8(rel); }, 78.0F);
  if (upd.phase == UpdatePhase::Available) {
    draw_secondary_button(t, x + w - 184.0F, y + 14.0F, "重检", f_ui_11_.Get(),
                          [this] {
                            controller_.check_for_updates(true);
                            refresh_now();
                          }, 56.0F);
    draw_primary_button(t, x + w - 284.0F, y + 13.0F, "立即更新",
                        f_ui_12_.Get(), [this] {
                          controller_.install_available_update();
                          refresh_now();
                        }, 92.0F);
  } else if (!upd_busy) {
    draw_primary_button(t, x + w - 192.0F, y + 13.0F, "检查更新",
                        f_ui_12_.Get(), [this] {
                          controller_.check_for_updates(true);
                          refresh_now();
                        }, 90.0F);
  }

  if (show_prog) {
    const float bar_y = y + 58.0F;
    const float bar_w = w - 32.0F;
    t.fill_round(D2D1::RectF(x + 16.0F, bar_y, x + 16.0F + bar_w, bar_y + 5.0F),
                 2.5F, p.soft_hairline);
    const float fill_w = std::max(
        6.0F, bar_w * static_cast<float>(std::clamp(upd.progress, 0.0, 1.0)));
    t.fill_round(
        D2D1::RectF(x + 16.0F, bar_y, x + 16.0F + fill_w, bar_y + 5.0F), 2.5F,
        p.accent);
  }
  y += top_row_h;

  if (show_notes) {
    t.line(x, y, x + w, y, p.soft_hairline, 1.0F);
    t.fill_rect(D2D1::RectF(x + 1.0F, y + 0.5F, x + w - 1.0F, y + notes_h),
                p.subtle);
    t.draw_text(
        upd.release_notes,
        D2D1::RectF(x + 16.0F, y + 6.0F, x + w - 16.0F, y + notes_h - 6.0F),
        f_ui_11_.Get(), p.ink_secondary);
    y += notes_h;
  }

  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);
  y = draw_toggle_row(
      t, x, y, w, "启动时自动检查更新",
      "从 GitHub Releases 检查带 Ed25519 签名的新版本（原地替换，无需重装驱动）",
      upd.auto_check_updates, [this] {
        controller_.set_auto_check_updates(!state_.update.auto_check_updates);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);

  mirror_row_rect_ = D2D1::RectF(x, y, x + w, y + mirror_row_h);
  t.draw_text("GitHub 加速前缀（可选）",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 220.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.ink);
  t.draw_text("通过 Ed25519 校验完整性，留空即直连",
              D2D1::RectF(x + 220.0F, y + 10.0F, x + w - 16.0F, y + 27.0F),
              f_ui_10_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_TRAILING);

  const float input_right =
      editing_mirror_
          ? (x + w - 150.0F)
          : (!upd.mirror_prefix.empty() ? (x + w - 84.0F) : (x + w - 16.0F));
  const D2D1_RECT_F input_r =
      D2D1::RectF(x + 16.0F, y + 34.0F, input_right, y + 66.0F);
  const auto clipped_input = intersect_rect(input_r, right_viewport_rect_);
  mirror_box_rect_ =
      clipped_input.value_or(D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F));
  mirror_box_valid_ = clipped_input.has_value();

  const bool input_hovered = t.is_hovered(input_r);
  if (editing_mirror_) {
    const D2D1_RECT_F halo =
        D2D1::RectF(input_r.left - 2.5F, input_r.top - 2.5F,
                    input_r.right + 2.5F, input_r.bottom + 2.5F);
    t.fill_round(halo, 12.0F, p.accent_soft);
    t.fill_round(input_r, 10.0F, p.dark ? p.canvas : p.surface);
    t.stroke_round(input_r, 10.0F, p.accent, 1.5F);
  } else {
    t.fill_round(input_r, 10.0F, input_hovered ? p.hover : p.subtle);
    t.stroke_round(input_r, 10.0F, input_hovered ? p.accent_border : p.hairline,
                   1.0F);
  }

  const bool show_inline_clear = editing_mirror_ && !mirror_draft_.empty();
  const float text_left = input_r.left + 12.0F;
  const float text_right =
      show_inline_clear ? (input_r.right - 30.0F) : (input_r.right - 12.0F);
  const float inner_w = std::max(10.0F, text_right - text_left);
  const D2D1_RECT_F text_clip = D2D1::RectF(text_left, input_r.top + 2.0F,
                                            text_right, input_r.bottom - 2.0F);

  main_rt_->PushAxisAlignedClip(text_clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  if (editing_mirror_) {
    const float caret_px = mirror_measure_prefix_w(mirror_caret_);
    if (caret_px - mirror_scroll_x_ > inner_w - 6.0F) {
      mirror_scroll_x_ = std::max(0.0F, caret_px - inner_w + 12.0F);
    } else if (caret_px - mirror_scroll_x_ < 0.0F) {
      mirror_scroll_x_ = std::max(0.0F, caret_px - 8.0F);
    }
    if (mirror_draft_.empty()) {
      t.draw_text("例如 https://ghfast.top/",
                  D2D1::RectF(text_left, input_r.top, text_right, input_r.bottom),
                  f_mono_10_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    } else {
      if (mirror_has_selection()) {
        const auto [sel_s, sel_e] = mirror_selection_range();
        const float sx1 =
            text_left + mirror_measure_prefix_w(sel_s) - mirror_scroll_x_;
        const float sx2 =
            text_left + mirror_measure_prefix_w(sel_e) - mirror_scroll_x_;
        t.fill_round(
            D2D1::RectF(sx1, input_r.top + 6.0F, sx2, input_r.bottom - 6.0F),
            3.0F, D2D1::ColorF(p.accent.r, p.accent.g, p.accent.b, 0.22F));
      }
      ComPtr<IDWriteTextLayout> layout;
      if (SUCCEEDED(res_.dw_factory_->CreateTextLayout(
              mirror_draft_.c_str(), static_cast<UINT32>(mirror_draft_.size()),
              f_mono_10_.Get(), 10000.0F, input_r.bottom - input_r.top,
              layout.GetAddressOf()))) {
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        t.set_color(p.ink);
        main_rt_->DrawTextLayout(
            D2D1::Point2F(text_left - mirror_scroll_x_, input_r.top),
            layout.Get(), main_brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
      }
    }
    if (mirror_caret_visible_) {
      const float cx = text_left + caret_px - mirror_scroll_x_;
      t.line(cx, input_r.top + 7.0F, cx, input_r.bottom - 7.0F, p.accent, 1.5F);
    }
  } else {
    const bool has_val = !upd.mirror_prefix.empty();
    const std::string display_val =
        has_val ? upd.mirror_prefix : "例如 https://ghfast.top/（留空即直连 GitHub）";
    t.draw_text(display_val,
                D2D1::RectF(text_left, input_r.top, text_right, input_r.bottom),
                f_mono_10_.Get(), has_val ? p.ink : p.ink_muted,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  }
  main_rt_->PopAxisAlignedClip();

  if (show_inline_clear) {
    const D2D1_RECT_F clr_r = D2D1::RectF(input_r.right - 24.0F,
                                          input_r.top + 7.0F,
                                          input_r.right - 6.0F,
                                          input_r.bottom - 7.0F);
    const auto vis_clr = intersect_rect(clr_r, right_viewport_rect_);
    mirror_clear_btn_rect_ =
        vis_clr.value_or(D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F));
    mirror_clear_btn_valid_ = vis_clr.has_value();
    const bool clr_hov = t.is_hovered(clr_r);
    t.fill_circle((clr_r.left + clr_r.right) * 0.5F,
                  (clr_r.top + clr_r.bottom) * 0.5F, 8.0F,
                  clr_hov ? p.hover : p.subtle);
    draw_quiet_glyph(t, "close", (clr_r.left + clr_r.right) * 0.5F,
                     (clr_r.top + clr_r.bottom) * 0.5F, 12.0F,
                     clr_hov ? p.ink : p.ink_muted);
    t.add_hit(clr_r, [this] {
      mirror_draft_.clear();
      mirror_caret_ = 0;
      mirror_sel_anchor_ = 0;
      mirror_scroll_x_ = 0.0F;
      reset_mirror_caret_blink();
      InvalidateRect(main_hwnd_, nullptr, FALSE);
    });
  }

  if (editing_mirror_) {
    draw_primary_button(t, x + w - 142.0F, y + 34.0F, "保存", f_ui_11_b_.Get(),
                        [this] { commit_mirror_edit(); }, 58.0F);
    draw_secondary_button(t, x + w - 76.0F, y + 35.0F, "取消", f_ui_11_.Get(),
                          [this] { cancel_mirror_edit(); }, 60.0F);
  } else {
    t.add_hit(input_r, [this, cur = upd.mirror_prefix] {
      begin_mirror_edit(cur, true);
    });
    if (!upd.mirror_prefix.empty()) {
      draw_secondary_button(
          t, x + w - 76.0F, y + 35.0F, "清除", f_ui_11_.Get(),
          [this] {
            controller_.set_update_mirror_prefix("");
            refresh_now();
          },
          60.0F);
    }
  }
  y += mirror_row_h;
  t.line(x, y, x + w, y, p.soft_hairline, 1.0F);

  std::string legacy_badge = "已清理";
  Tone legacy_tone = Tone::Positive;
  if (upd.legacy_file_count > 0) {
    char sz_buf[32]{};
    if (upd.legacy_total_bytes >= 1024ULL * 1024ULL) {
      std::snprintf(sz_buf, sizeof(sz_buf), "%.1f MB",
                    static_cast<double>(upd.legacy_total_bytes) /
                        (1024.0 * 1024.0));
    } else if (upd.legacy_total_bytes >= 1024ULL) {
      std::snprintf(sz_buf, sizeof(sz_buf), "%.1f KB",
                    static_cast<double>(upd.legacy_total_bytes) / 1024.0);
    } else {
      std::snprintf(sz_buf, sizeof(sz_buf), "%llu B",
                    static_cast<unsigned long long>(upd.legacy_total_bytes));
    }
    legacy_badge =
        std::to_string(upd.legacy_file_count) + " 个残留 · " + sz_buf;
    legacy_tone = Tone::Warning;
  }
  t.draw_text("旧版本文件清理",
              D2D1::RectF(x + 16.0F, y + 10.0F, x + 134.0F, y + 28.0F),
              f_ui_12_b_.Get(), p.ink);
  draw_status_badge(t, x + 128.0F, y + 8.0F, legacy_badge, legacy_tone,
                    f_ui_10_b_.Get());
  const std::string legacy_sub =
      !upd.legacy_cleanup_message.empty()
          ? upd.legacy_cleanup_message
          : (upd.legacy_file_count > 0
                 ? "检测到旧版 .old/.bak 或历史更新临时文件，点击右侧按钮可一键清除"
                 : "更新替换时会自动清除旧版本与临时缓存；当前无残留旧文件");
  t.draw_text(legacy_sub,
              D2D1::RectF(x + 16.0F, y + 31.0F, x + w - 136.0F, y + 50.0F),
              f_ui_11_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  if (upd.legacy_file_count > 0) {
    draw_primary_button(t, x + w - 126.0F, y + 13.0F, "一键清理旧文件",
                        f_ui_11_b_.Get(), [this] {
                          controller_.cleanup_legacy_update_files();
                          refresh_now();
                        }, 110.0F);
  } else {
    draw_secondary_button(t, x + w - 126.0F, y + 14.0F, "一键清理旧文件",
                          f_ui_11_b_.Get(), [this] {
                            controller_.cleanup_legacy_update_files();
                            refresh_now();
                          }, 110.0F);
  }

  t.stroke_round(D2D1::RectF(x, upd_top, x + w, upd_top + upd_h), 18.0F,
                 p.hairline, 1.0F);
  return upd_top + upd_h + 16.0F;
}

}  // namespace deskmate::windows::studio_ui

#endif
