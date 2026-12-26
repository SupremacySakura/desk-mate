#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

void StudioWindowController::scroll_to_settings_section(SettingsSectionId id) {
  settings_section_ = id;
  const int idx = static_cast<int>(id);
  if (idx >= 0 && idx < 10 && settings_section_visible_[idx]) {
    right_scroll_y_ =
        std::clamp(settings_section_offsets_[idx], 0.0F, right_max_scroll_);
  }
  if (main_hwnd_ != nullptr) {
    InvalidateRect(main_hwnd_, nullptr, FALSE);
  }
}

void StudioWindowController::update_settings_scrollspy() {
  if (root_mode_ != RootMode::Settings) {
    return;
  }
  const float probe_y = right_scroll_y_ + 40.0F;
  SettingsSectionId active = settings_section_;
  bool found = false;
  for (int i = 0; i < 10; ++i) {
    if (!settings_section_visible_[i]) continue;
    if (!found) {
      active = static_cast<SettingsSectionId>(i);
      found = true;
    }
    if (settings_section_offsets_[i] <= probe_y) {
      active = static_cast<SettingsSectionId>(i);
    }
  }
  if (found) {
    settings_section_ = active;
  }
}

float StudioWindowController::draw_toggle_row(
    const RenderTarget& t, float x, float y, float w, const std::string& title,
    const std::string& sub, bool is_on, std::function<void()> on_toggle) {
  const ThemePalette& p = *t.theme;
  t.draw_text(title,
              D2D1::RectF(x + 16.0F, y + 9.0F, x + w - 70.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  t.draw_text(sub,
              D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 70.0F, y + 48.0F),
              f_ui_11_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  draw_hairline_toggle(t, x + w - 56.0F, y + 16.0F, is_on,
                       std::move(on_toggle));
  return y + 56.0F;
}

void StudioWindowController::draw_position_segment_bar(
    const RenderTarget& t, float x, float y, float w, DisplayPosition current,
    std::function<void(DisplayPosition)> on_pick) {
  const ThemePalette& p = *t.theme;
  const float h = 30.0F;
  t.fill_round(D2D1::RectF(x, y, x + w, y + h), 8.0F, p.well);
  static constexpr std::pair<DisplayPosition, const char*> kPos[4] = {
      {DisplayPosition::Left, "左侧"},
      {DisplayPosition::Right, "右侧"},
      {DisplayPosition::Top, "上方"},
      {DisplayPosition::Bottom, "下方"},
  };
  const float inset = 3.0F;
  const float gap = 3.0F;
  const float sw = (w - inset * 2.0F - gap * 3.0F) / 4.0F;
  for (int i = 0; i < 4; ++i) {
    const float sx = x + inset + static_cast<float>(i) * (sw + gap);
    const D2D1_RECT_F sr =
        D2D1::RectF(sx, y + inset, sx + sw, y + h - inset);
    const bool active = (current == kPos[i].first);
    draw_segment_option(t, sr, kPos[i].second, active,
                        active ? f_ui_11_b_.Get() : f_ui_11_.Get(),
                        [on_pick, pos = kPos[i].first] { on_pick(pos); });
  }
}

float StudioWindowController::draw_settings_detail_pane(const RenderTarget& t,
                                                        float x, float y,
                                                        float w) {
  const ThemePalette& p = *t.theme;
  const float start_y = y;
  settings_detail_origin_y_ = start_y;
  settings_update_card_offset_ = 0.0F;
  const float col_w = std::min(680.0F, w);
  const float col_x = x + std::max(0.0F, (w - col_w) * 0.5F);

  settings_section_offsets_.fill(0.0F);
  settings_section_visible_.fill(false);

  const std::string query = settings_search_input_.utf8_text();
  const auto matched = filter_settings_sections(query);

  if (matched.empty()) {
    const D2D1_RECT_F empty_card =
        D2D1::RectF(col_x, y + 20.0F, col_x + col_w, y + 132.0F);
    t.fill_round(empty_card, 16.0F, p.card);
    t.stroke_round(empty_card, 16.0F, p.line, 1.0F);
    t.draw_text("未找到匹配的设置项",
                D2D1::RectF(empty_card.left + 20.0F, empty_card.top + 22.0F,
                            empty_card.right - 20.0F, empty_card.top + 44.0F),
                f_ui_14_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_CENTER);
    t.draw_text("试试搜索“主题”、“延迟”、“配对”、“触控”或“驱动”",
                D2D1::RectF(empty_card.left + 20.0F, empty_card.top + 48.0F,
                            empty_card.right - 20.0F, empty_card.top + 68.0F),
                f_ui_11_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_CENTER);
    draw_secondary_button(t, col_x + (col_w - 92.0F) * 0.5F,
                          empty_card.top + 76.0F, "清除搜索", f_ui_11_b_.Get(),
                          [this] {
                            settings_search_input_.set_text_silent("");
                            right_scroll_y_ = 0.0F;
                            InvalidateRect(main_hwnd_, nullptr, FALSE);
                          },
                          92.0F);
    return (empty_card.bottom - start_y) + 24.0F;
  }

  const auto& all_meta = settings_sections();
  for (const auto sec_id : matched) {
    const int idx = static_cast<int>(sec_id);
    if (idx < 0 || idx >= 10) continue;

    settings_section_offsets_[idx] = y - start_y;
    settings_section_visible_[idx] = true;

    const auto& meta = all_meta[static_cast<std::size_t>(idx)];
    draw_quiet_glyph(t, meta.icon_name, col_x + 10.0F, y + 12.0F, 15.0F,
                     p.accent_deep);
    t.draw_text(meta.title_zh,
                D2D1::RectF(col_x + 24.0F, y, col_x + col_w, y + 24.0F),
                f_ui_14_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    y += 30.0F;

    switch (sec_id) {
      case SettingsSectionId::General:
        y = draw_settings_general(t, col_x, y, col_w);
        break;
      case SettingsSectionId::Appearance:
        y = draw_settings_appearance(t, col_x, y, col_w);
        break;
      case SettingsSectionId::Connection:
        y = draw_settings_connection(t, col_x, y, col_w);
        break;
      case SettingsSectionId::Layout:
        y = draw_settings_layout(t, col_x, y, col_w);
        break;
      case SettingsSectionId::Display:
        y = draw_settings_display(t, col_x, y, col_w);
        break;
      case SettingsSectionId::Touch:
        y = draw_settings_touch(t, col_x, y, col_w);
        break;
      case SettingsSectionId::Clipboard:
        y = draw_settings_clipboard(t, col_x, y, col_w);
        break;
      case SettingsSectionId::Audio:
        y = draw_settings_audio(t, col_x, y, col_w);
        break;
      case SettingsSectionId::Diagnostics:
        y = draw_settings_diagnostics(t, col_x, y, col_w);
        break;
      case SettingsSectionId::System:
        y = draw_settings_system(t, col_x, y, col_w);
        break;
    }
    y += 22.0F;
  }

  return (y - start_y) + 12.0F;
}

// 1. 通用
float StudioWindowController::draw_settings_general(const RenderTarget& t,
                                                    float x, float y, float w) {
  const ThemePalette& p = *t.theme;
  const float top = y;
  const float err_h = state_.startup_error.empty() ? 0.0F : 46.0F;
  const float card_h = 56.0F + err_h + 56.0F + 56.0F;
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.card);

  y = draw_toggle_row(t, x, y, w, "登录时打开桌伴副屏", state_.startup_summary,
                      state_.launch_at_login, [this] {
                        controller_.set_launch_at_login(!state_.launch_at_login);
                        refresh_now();
                      });
  if (!state_.startup_error.empty()) {
    t.line(x, y, x + w, y, p.line, 1.0F);
    t.fill_rect(D2D1::RectF(x + 1.0F, y, x + w - 1.0F, y + err_h),
                p.warning_wash);
    t.draw_text(
        state_.startup_error,
        D2D1::RectF(x + 16.0F, y + 8.0F, x + w - 140.0F, y + err_h - 6.0F),
        f_mono_10_.Get(), p.text_2);
    draw_secondary_button(t, x + w - 128.0F, y + 8.0F, "启动应用设置",
                          f_ui_11_.Get(),
                          [this] { controller_.open_startup_settings(); },
                          112.0F);
    y += err_h;
  }
  t.line(x, y, x + w, y, p.line, 1.0F);
  y = draw_toggle_row(
      t, x, y, w, "打开应用后自动启动服务",
      "启动软件时自动监听 USB 与局域网接入，无需手动开启。",
      state_.auto_start_service, [this] {
        controller_.set_auto_start_service(!state_.auto_start_service);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.line, 1.0F);

  t.draw_text("当前串流服务",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 122.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.text);
  draw_status_badge(
      t, x + 116.0F, y + 8.0F, state_.service_running ? "运行中" : "已停止",
      state_.service_running ? Tone::Positive : Tone::Neutral,
      f_ui_10_b_.Get());
  t.draw_text(
      state_.service_running ? "正在后台监听 USB 与局域网副屏连接"
                             : "服务已停止，不会接管任何设备",
      D2D1::RectF(x + 16.0F, y + 31.0F, x + w - 114.0F, y + 49.0F),
      f_ui_11_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
      DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  if (state_.service_running) {
    draw_secondary_button(t, x + w - 100.0F, y + 13.0F, "停止服务",
                          f_ui_11_b_.Get(), [this] {
                            controller_.set_service_running(false);
                            refresh_now();
                          }, 84.0F);
  } else {
    draw_primary_button(t, x + w - 100.0F, y + 12.0F, "启动服务",
                        f_ui_11_b_.Get(), [this] {
                          controller_.set_service_running(true);
                          refresh_now();
                        }, 84.0F);
  }
  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.line, 1.0F);
  return top + card_h;
}

// 2. 外观（外观模式单行 + 6 枚 24px 纯色圆点 + 自定义色块/Hex/应用 + 减弱动态效果）
float StudioWindowController::draw_settings_appearance(const RenderTarget& t,
                                                       float x, float y,
                                                       float w) {
  const ThemePalette& p = *t.theme;
  const float top = y;
  const float card_h = 56.0F + 82.0F + 56.0F;
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.card);

  // Row 1: Single-row 外观模式 with right-aligned 230px segmenter
  t.draw_text("外观模式",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + w - 256.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.text);
  t.draw_text("浅色、深色或跟随 Windows 系统外观",
              D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 256.0F, y + 48.0F),
              f_ui_11_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  {
    const float bw = std::min(230.0F, std::max(160.0F, w - 200.0F));
    const float bx = x + w - 16.0F - bw;
    const float by = y + 13.0F;
    const float bh = 30.0F;
    t.fill_round(D2D1::RectF(bx, by, bx + bw, by + bh), 8.0F, p.well);
    static constexpr std::pair<const char*, const char*> kModes[3] = {
        {"system", "跟随系统"},
        {"light", "浅色"},
        {"dark", "深色"},
    };
    const float sw = (bw - 12.0F) / 3.0F;
    for (int i = 0; i < 3; ++i) {
      const float sx = bx + 3.0F + static_cast<float>(i) * (sw + 3.0F);
      const D2D1_RECT_F sr =
          D2D1::RectF(sx, by + 3.0F, sx + sw, by + bh - 3.0F);
      const bool active = (state_.ui_theme_mode == kModes[i].first);
      draw_segment_option(t, sr, kModes[i].second, active,
                          active ? f_ui_11_b_.Get() : f_ui_11_.Get(),
                          [this, m = std::string(kModes[i].first)] {
                            controller_.set_ui_theme_mode(m);
                            refresh_now();
                          });
    }
  }
  y += 56.0F;
  t.line(x, y, x + w, y, p.line, 1.0F);

  // Row 2: 主题色 — 6× 24px solid dots + right swatch preview + 74px #RRGGBB + 应用
  t.draw_text("主题色",
              D2D1::RectF(x + 16.0F, y + 10.0F, x + 160.0F, y + 28.0F),
              f_ui_12_b_.Get(), p.text);
  t.draw_text("全局联动开关、选中描边与强调高亮",
              D2D1::RectF(x + 160.0F, y + 11.0F, x + w - 16.0F, y + 28.0F),
              f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING);

  const auto& presets = oink_accent_presets();
  const float dot_cy = y + 54.0F;
  float dot_cx = x + 31.0F;
  for (const auto& pr : presets) {
    const bool selected = (state_.ui_accent_preset == pr.id);
    const D2D1_RECT_F hit_r =
        D2D1::RectF(dot_cx - 16.0F, dot_cy - 16.0F, dot_cx + 16.0F,
                    dot_cy + 16.0F);
    if (selected) {
      t.stroke_circle(dot_cx, dot_cy, 15.0F, to_d2d(pr.accent), 2.0F);
    } else if (t.is_hovered(hit_r)) {
      t.stroke_circle(dot_cx, dot_cy, 14.5F, p.line_2, 1.5F);
    }
    t.fill_circle(dot_cx, dot_cy, 12.0F, to_d2d(pr.accent));
    t.add_hit(hit_r, [this, id = pr.id] {
      controller_.set_ui_accent_preset(id);
      refresh_now();
    });
    dot_cx += 36.0F;
  }

  // Right side: color swatch preview + 74px #RRGGBB input + 应用 Secondary button
  const bool is_custom = (state_.ui_accent_preset == "custom");
  const std::string cur_hex =
      custom_hex_input_.active ? custom_hex_input_.utf8_text()
                               : state_.ui_accent_custom_hex;
  std::uint32_t preview_rgb = 0xF5B82EU;
  parse_hex_rgb(cur_hex, &preview_rgb);
  const float apply_w = 54.0F;
  const float hex_w = 74.0F;
  const float apply_x = x + w - 16.0F - apply_w;
  const float hex_x = apply_x - 8.0F - hex_w;
  const float sw_x = hex_x - 8.0F - 22.0F;

  const D2D1_RECT_F sw_r =
      D2D1::RectF(sw_x, dot_cy - 11.0F, sw_x + 22.0F, dot_cy + 11.0F);
  t.fill_round(sw_r, 6.0F, rgb(preview_rgb));
  t.stroke_round(sw_r, 6.0F, is_custom ? p.text : p.line_2,
                 is_custom ? 1.5F : 1.0F);

  if (!custom_hex_input_.active &&
      custom_hex_input_.utf8_text() != state_.ui_accent_custom_hex) {
    custom_hex_input_.set_text_silent(state_.ui_accent_custom_hex);
  }
  const D2D1_RECT_F hex_box =
      D2D1::RectF(hex_x, dot_cy - 14.0F, hex_x + hex_w, dot_cy + 14.0F);
  custom_hex_input_.draw(t, hex_box, f_mono_10_.Get(), "#F5B82E", false, false);
  draw_secondary_button(t, apply_x, dot_cy - 14.0F, "应用", f_ui_11_b_.Get(),
                        [this] {
                          const std::string val =
                              normalize_hex_color(custom_hex_input_.utf8_text());
                          custom_hex_input_.set_text_silent(val);
                          custom_hex_input_.active = false;
                          controller_.set_ui_accent_custom_hex(val);
                          controller_.set_ui_accent_preset("custom");
                          refresh_now();
                        },
                        apply_w);
  y += 82.0F;
  t.line(x, y, x + w, y, p.line, 1.0F);

  // Row 3: Reduce motion
  y = draw_toggle_row(
      t, x, y, w, "减弱动态效果",
      "减少界面过渡动画与提示动效，适合低功耗或专注场景。",
      state_.ui_reduce_motion, [this] {
        controller_.set_ui_reduce_motion(!state_.ui_reduce_motion);
        refresh_now();
      });

  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.line, 1.0F);
  return top + card_h;
}

// 3. 连接（USB 自动连接 + 局域网服务与信任设备）
float StudioWindowController::draw_settings_connection(const RenderTarget& t,
                                                       float x, float y,
                                                       float w) {
  const ThemePalette& p = *t.theme;
  const float top = y;
  const bool show_fw_warn =
      state_.lan_enabled && state_.lan_firewall_public_missing;
  const float fw_h = show_fw_warn ? 62.0F : 0.0F;
  const float trusted_h =
      state_.lan_trusted_devices.empty()
          ? 0.0F
          : (34.0F +
             static_cast<float>(state_.lan_trusted_devices.size()) * 36.0F);
  const float card_h = 56.0F + 56.0F + 58.0F + fw_h + trusted_h;
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.card);

  y = draw_toggle_row(
      t, x, y, w, "插入 USB 设备时自动连接",
      "关闭后插入设备仅在侧栏「待连接」中显示，点击后再发起串流。",
      state_.auto_connect_on_plug, [this] {
        controller_.set_auto_connect_on_plug(!state_.auto_connect_on_plug);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.line, 1.0F);

  y = draw_toggle_row(
      t, x, y, w, "局域网无线副屏服务",
      "开启后可在同局域网内扫码或输入配对码连接（USB 连接始终优先）。",
      state_.lan_enabled, [this] {
        controller_.set_lan_service_enabled(!state_.lan_enabled);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.line, 1.0F);

  const std::string ip_port =
      (state_.lan_local_ip.empty() ? std::string("未获取")
                                   : state_.lan_local_ip) +
      ":" + std::to_string(state_.lan_tcp_port);
  const std::string pin = state_.lan_pin.empty() ? "------" : state_.lan_pin;
  t.draw_text("局域网配对信息",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 150.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.text);
  t.draw_text("地址 " + ip_port + " · 配对码 " + pin,
              D2D1::RectF(x + 16.0F, y + 31.0F, x + w - 188.0F, y + 49.0F),
              f_mono_10_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  draw_secondary_button(t, x + w - 178.0F, y + 14.0F, "刷新配对码",
                        f_ui_11_.Get(), [this] {
                          controller_.refresh_lan_pairing();
                          refresh_now();
                        }, 82.0F);
  draw_primary_button(t, x + w - 90.0F, y + 13.0F, "扫码添加",
                      f_ui_11_b_.Get(), [this] {
                        root_mode_ = RootMode::Add;
                        InvalidateRect(main_hwnd_, nullptr, FALSE);
                      }, 74.0F);
  y += 58.0F;

  if (show_fw_warn) {
    t.line(x, y, x + w, y, p.line, 1.0F);
    t.fill_rect(D2D1::RectF(x + 1.0F, y, x + w - 1.0F, y + fw_h),
                p.warning_wash);
    const std::string fw_text =
        state_.lan_firewall_fixing && !state_.lan_firewall_fix_message.empty()
            ? state_.lan_firewall_fix_message
            : (!state_.lan_firewall_hint.empty()
                   ? state_.lan_firewall_hint
                   : "USB 共享网络默认属于公用网络，请放行本程序 TCP 19820 / UDP 19821–19822 入站。");
    t.draw_text(
        fw_text,
        D2D1::RectF(x + 16.0F, y + 8.0F, x + w - 144.0F, y + fw_h - 8.0F),
        f_ui_11_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    draw_primary_button(
        t, x + w - 132.0F, y + 15.0F,
        state_.lan_firewall_fixing ? "放行中…" : "一键放行防火墙",
        f_ui_11_b_.Get(),
        [this] {
          if (!state_.lan_firewall_fixing) {
            controller_.fix_lan_firewall_async();
            refresh_now();
          }
        },
        116.0F);
    y += fw_h;
  }

  if (!state_.lan_trusted_devices.empty()) {
    t.line(x, y, x + w, y, p.line, 1.0F);
    t.draw_text("已信任的局域网设备 (" +
                    std::to_string(state_.lan_trusted_devices.size()) + ")",
                D2D1::RectF(x + 16.0F, y + 8.0F, x + w - 96.0F, y + 26.0F),
                f_ui_11_b_.Get(), p.text_2);
    const D2D1_RECT_F clr_r =
        D2D1::RectF(x + w - 82.0F, y + 5.0F, x + w - 16.0F, y + 27.0F);
    t.draw_text("清空全部", clr_r, f_ui_10_b_.Get(), p.danger,
                DWRITE_TEXT_ALIGNMENT_TRAILING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    t.add_hit(clr_r, [this] {
      controller_.clear_lan_trusted_devices();
      refresh_now();
    });
    y += 30.0F;
    for (const auto& td : state_.lan_trusted_devices) {
      const D2D1_RECT_F tr =
          D2D1::RectF(x + 16.0F, y, x + w - 16.0F, y + 30.0F);
      t.fill_round(tr, 8.0F, p.well);
      t.draw_text(td.device_name,
                  D2D1::RectF(tr.left + 10.0F, tr.top, tr.right - 72.0F,
                              tr.bottom),
                  f_ui_11_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      const D2D1_RECT_F rev_r =
          D2D1::RectF(tr.right - 56.0F, tr.top + 3.0F, tr.right - 6.0F,
                      tr.bottom - 3.0F);
      if (t.is_hovered(rev_r)) {
        t.fill_round(rev_r, 6.0F, p.danger_soft);
      }
      t.draw_text("移除", rev_r, f_ui_10_b_.Get(), p.danger,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      t.add_hit(rev_r, [this, fp = td.fingerprint] {
        controller_.revoke_lan_device(fp);
        refresh_now();
      });
      y += 36.0F;
    }
  }

  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.line, 1.0F);
  return top + card_h;
}

// 4. 布局（首行自动匹配生成虚拟屏 + 默认扩展方位 + 窗口自动归位）
float StudioWindowController::draw_settings_layout(const RenderTarget& t,
                                                   float x, float y, float w) {
  const ThemePalette& p = *t.theme;
  const float top = y;
  const float card_h = 56.0F + 74.0F + 56.0F;
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.card);

  y = draw_toggle_row(
      t, x, y, w, "自动匹配生成虚拟屏",
      "连接时按设备分辨率自动创建独立虚拟扩展屏，断开后自动回收。",
      state_.auto_virtual_display, [this] {
        controller_.set_auto_virtual_display(!state_.auto_virtual_display);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.line, 1.0F);

  t.draw_text("默认扩展方位",
              D2D1::RectF(x + 16.0F, y + 10.0F, x + 160.0F, y + 28.0F),
              f_ui_12_b_.Get(), p.text);
  t.draw_text("新副屏首次接入时相对主屏的位置",
              D2D1::RectF(x + 170.0F, y + 11.0F, x + w - 16.0F, y + 28.0F),
              f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING);
  draw_position_segment_bar(t, x + 16.0F, y + 34.0F, w - 32.0F, state_.position,
                            [this](DisplayPosition pos) {
                              controller_.set_default_position(pos);
                              refresh_now();
                            });
  y += 74.0F;
  t.line(x, y, x + w, y, p.line, 1.0F);

  y = draw_toggle_row(
      t, x, y, w, "拔插自动恢复副屏窗口",
      "重连并重建虚拟扩展屏后，自动将原副屏上的窗口归位到上次位置。",
      state_.window_snapback_enabled, [this] {
        controller_.set_window_snapback_enabled(!state_.window_snapback_enabled);
        refresh_now();
      });

  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.line, 1.0F);
  return top + card_h;
}

// 5. 显示（推流、默认缩放、帧率、物理屏选择、系统显示设置）
float StudioWindowController::draw_settings_display(const RenderTarget& t,
                                                    float x, float y, float w) {
  const ThemePalette& p = *t.theme;
  const float top = y;
  const float choices_h =
      (!state_.auto_virtual_display && !state_.choices.empty())
          ? (38.0F + static_cast<float>(state_.choices.size()) * 38.0F)
          : 0.0F;
  const float card_h = 56.0F + 74.0F + 52.0F + choices_h + 52.0F;
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.card);

  y = draw_toggle_row(t, x, y, w, "画面推流",
                      "编码发送桌面至已连接设备（当前：" + state_.video + "）",
                      state_.video_enabled, [this] {
                        controller_.set_video_enabled(!state_.video_enabled);
                        refresh_now();
                      });
  t.line(x, y, x + w, y, p.line, 1.0F);

  t.draw_text("虚拟屏默认缩放",
              D2D1::RectF(x + 16.0F, y + 10.0F, x + 160.0F, y + 28.0F),
              f_ui_12_b_.Get(), p.text);
  t.draw_text("调用 Windows 原生缩放，小屏建议 150%–200%",
              D2D1::RectF(x + 170.0F, y + 11.0F, x + w - 16.0F, y + 28.0F),
              f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING);
  {
    static constexpr int kDefaultScales[8] = {0,   100, 125, 150,
                                              175, 200, 250, 300};
    const float bar_x = x + 16.0F;
    const float bar_y = y + 34.0F;
    const float bar_w = w - 32.0F;
    const float bar_h = 30.0F;
    t.fill_round(D2D1::RectF(bar_x, bar_y, bar_x + bar_w, bar_y + bar_h), 8.0F,
                 p.well);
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
  t.line(x, y, x + w, y, p.line, 1.0F);

  t.draw_text("输出帧率",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 160.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.text);
  t.draw_text("由客户端「桌伴副屏」协商决定目标帧率",
              D2D1::RectF(x + 16.0F, y + 28.0F, x + w - 170.0F, y + 46.0F),
              f_ui_10_.Get(), p.text_2);
  t.draw_text(
      state_.negotiated_refresh_label.empty()
          ? "跟随客户端"
          : ("跟随客户端 · " + state_.negotiated_refresh_label),
      D2D1::RectF(x + w - 170.0F, y, x + w - 16.0F, y + 52.0F),
      f_mono_10_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_TRAILING,
      DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  y += 52.0F;

  if (!state_.auto_virtual_display && !state_.choices.empty()) {
    t.line(x, y, x + w, y, p.line, 1.0F);
    t.draw_text("选择物理 / 虚拟显示器",
                D2D1::RectF(x + 16.0F, y + 9.0F, x + 220.0F, y + 27.0F),
                f_ui_12_b_.Get(), p.text);
    t.draw_text(state_.source,
                D2D1::RectF(x + 220.0F, y + 10.0F, x + w - 16.0F, y + 27.0F),
                f_mono_10_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_TRAILING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    y += 34.0F;
    for (const auto& ch : state_.choices) {
      const bool sel = (state_.selected_monitor == ch.handle);
      const D2D1_RECT_F cr =
          D2D1::RectF(x + 16.0F, y, x + w - 16.0F, y + 32.0F);
      t.fill_round(cr, 10.0F, sel ? p.accent_soft : p.well);
      if (sel) {
        t.stroke_round(cr, 10.0F, p.accent, 1.0F);
      }
      const float cy = (cr.top + cr.bottom) * 0.5F;
      t.fill_circle(cr.left + 14.0F, cy, sel ? 3.5F : 3.0F,
                    sel ? p.accent : p.line_2);
      t.draw_text(
          ch.title,
          D2D1::RectF(cr.left + 26.0F, cr.top, cr.right - 74.0F, cr.bottom),
          sel ? f_ui_11_b_.Get() : f_ui_11_.Get(), sel ? p.accent_deep : p.text,
          DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
          true);
      if (sel) {
        t.draw_text("当前使用",
                    D2D1::RectF(cr.right - 70.0F, cr.top, cr.right - 12.0F,
                                cr.bottom),
                    f_ui_10_b_.Get(), p.accent_deep,
                    DWRITE_TEXT_ALIGNMENT_TRAILING,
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

  t.line(x, y, x + w, y, p.line, 1.0F);
  t.draw_text("Windows 显示设置",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 220.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.text);
  t.draw_text("打开系统显示器排列与 HDR 颜色配置面板",
              D2D1::RectF(x + 16.0F, y + 28.0F, x + w - 124.0F, y + 46.0F),
              f_ui_10_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  draw_secondary_button(t, x + w - 116.0F, y + 11.0F, "显示设置",
                        f_ui_11_b_.Get(),
                        [] { open_shell_target(L"ms-settings:display"); },
                        100.0F);
  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.line, 1.0F);
  return top + card_h;
}

// 6. 触控（卡片内联分段条：触控模式 & 多指手势）
float StudioWindowController::draw_settings_touch(const RenderTarget& t,
                                                  float x, float y, float w) {
  const ThemePalette& p = *t.theme;
  const float top = y;
  const auto gestures = touch_mode_gesture_rows(state_.touch_input_mode);
  const std::string summary = touch_mode_summary_text(state_.touch_input_mode);
  const float summary_h = std::max(
      30.0F,
      std::ceil(res_.measure(summary, f_ui_11_.Get(), std::max(120.0F, w - 32.0F))
                    .height) +
          8.0F);
  const bool show_game_opt =
      (state_.touch_input_mode == TouchInputMode::GameTouch);
  float detail_h = 12.0F + summary_h;
  if (!gestures.empty()) {
    detail_h += static_cast<float>(gestures.size()) * 22.0F + 6.0F;
  }

  const float card_h =
      56.0F + 74.0F + 74.0F + (show_game_opt ? 56.0F : 0.0F) + detail_h;
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.card);

  y = draw_toggle_row(
      t, x, y, w, "平板触控回传",
      "接收客户端手指触控、手写笔压感与手势映射并实时生效。",
      state_.input_enabled, [this] {
        controller_.set_input_enabled(!state_.input_enabled);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.line, 1.0F);

  // Inline segmenter: 触控模式
  t.draw_text("触控模式",
              D2D1::RectF(x + 16.0F, y + 10.0F, x + 160.0F, y + 28.0F),
              f_ui_12_b_.Get(), p.text);
  t.draw_text("选择手指触控与触控板映射方式",
              D2D1::RectF(x + 170.0F, y + 11.0F, x + w - 16.0F, y + 28.0F),
              f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING);
  {
    const float bx = x + 16.0F;
    const float by = y + 34.0F;
    const float bw = w - 32.0F;
    const float bh = 30.0F;
    t.fill_round(D2D1::RectF(bx, by, bx + bw, by + bh), 8.0F, p.well);
    static constexpr std::pair<TouchInputMode, const char*> kTouchModes[4] = {
        {TouchInputMode::CompatibleGestures, "兼容手势"},
        {TouchInputMode::NativeTouch, "原生触摸"},
        {TouchInputMode::VirtualTrackpad, "触控板"},
        {TouchInputMode::GameTouch, "游戏触屏"},
    };
    const float sw = (bw - 15.0F) / 4.0F;
    for (int i = 0; i < 4; ++i) {
      const float sx = bx + 3.0F + static_cast<float>(i) * (sw + 3.0F);
      const D2D1_RECT_F sr =
          D2D1::RectF(sx, by + 3.0F, sx + sw, by + bh - 3.0F);
      const bool active = (state_.touch_input_mode == kTouchModes[i].first);
      draw_segment_option(t, sr, kTouchModes[i].second, active,
                          active ? f_ui_11_b_.Get() : f_ui_11_.Get(),
                          [this, m = kTouchModes[i].first] {
                            controller_.set_touch_input_mode(m);
                            refresh_now();
                          });
    }
  }
  y += 74.0F;
  t.line(x, y, x + w, y, p.line, 1.0F);

  // Inline segmenter: 多指手势
  t.draw_text("多指手势",
              D2D1::RectF(x + 16.0F, y + 10.0F, x + 160.0F, y + 28.0F),
              f_ui_12_b_.Get(), p.text);
  t.draw_text("控制三指/四指滑动切换虚拟桌面与任务视图",
              D2D1::RectF(x + 170.0F, y + 11.0F, x + w - 16.0F, y + 28.0F),
              f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING);
  {
    const float bx = x + 16.0F;
    const float by = y + 34.0F;
    const float bw = w - 32.0F;
    const float bh = 30.0F;
    t.fill_round(D2D1::RectF(bx, by, bx + bw, by + bh), 8.0F, p.well);
    static constexpr std::pair<MultiFingerGestureMode, const char*> kMfModes[3] =
        {
            {MultiFingerGestureMode::ThreeOrFourFingers, "三指或四指"},
            {MultiFingerGestureMode::ThreeFingers, "仅三指"},
            {MultiFingerGestureMode::FourFingers, "仅四指"},
        };
    const float sw = (bw - 12.0F) / 3.0F;
    for (int i = 0; i < 3; ++i) {
      const float sx = bx + 3.0F + static_cast<float>(i) * (sw + 3.0F);
      const D2D1_RECT_F sr =
          D2D1::RectF(sx, by + 3.0F, sx + sw, by + bh - 3.0F);
      const bool active =
          (state_.multi_finger_gesture_mode == kMfModes[i].first);
      draw_segment_option(t, sr, kMfModes[i].second, active,
                          active ? f_ui_11_b_.Get() : f_ui_11_.Get(),
                          [this, m = kMfModes[i].first] {
                            controller_.set_multi_finger_gesture_mode(m);
                            refresh_now();
                          });
    }
  }
  y += 74.0F;

  if (show_game_opt) {
    t.line(x, y, x + w, y, p.line, 1.0F);
    y = draw_toggle_row(
        t, x, y, w, "触屏游戏模式启用多指系统手势",
        "默认关闭以防游戏中误触 Win+Tab 或切换桌面。",
        state_.game_touch_multi_finger_gestures, [this] {
          controller_.set_game_touch_multi_finger_gestures(
              !state_.game_touch_multi_finger_gestures);
          refresh_now();
        });
  }

  t.line(x, y, x + w, y, p.line, 1.0F);
  float dy = y + 10.0F;
  t.draw_text(summary,
              D2D1::RectF(x + 16.0F, dy, x + w - 16.0F, dy + summary_h),
              f_ui_11_.Get(), p.text_2);
  dy += summary_h;
  for (const auto& row : gestures) {
    t.draw_text(row.fingers,
                D2D1::RectF(x + 16.0F, dy, x + 100.0F, dy + 20.0F),
                f_ui_11_b_.Get(), p.text);
    t.draw_text(row.description,
                D2D1::RectF(x + 106.0F, dy, x + w - 16.0F, dy + 20.0F),
                f_ui_11_.Get(), p.text_2);
    dy += 22.0F;
  }

  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.line, 1.0F);
  return top + card_h;
}

// 7. 剪贴板
float StudioWindowController::draw_settings_clipboard(const RenderTarget& t,
                                                      float x, float y,
                                                      float w) {
  const ThemePalette& p = *t.theme;
  const float top = y;
  const float card_h = 56.0F;
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.card);
  draw_toggle_row(
      t, x, y, w, "跨端剪贴板同步",
      "双向同步 UTF-8 纯文本（上限 64 KB），无需额外网络权限。",
      state_.clipboard_sync_enabled, [this] {
        controller_.set_clipboard_sync_enabled(!state_.clipboard_sync_enabled);
        refresh_now();
      });
  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.line, 1.0F);
  return top + card_h;
}

// 8. 音频（音频路由 + 虚拟麦克风）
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
  const float card_h = 56.0F + 56.0F + 56.0F + 56.0F + (has_err ? 36.0F : 0.0F);
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.card);

  t.draw_text("音频输出状态",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 124.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.text);
  const std::string badge =
      state_.audio_active
          ? (state_.audio_mute_host ? "副屏播放 · 本机静音"
                                    : "副屏 + 本机同播")
          : "仅电脑本机";
  draw_status_badge(t, x + 118.0F, y + 8.0F, badge,
                    state_.audio_active ? Tone::Accent : Tone::Neutral,
                    f_ui_10_b_.Get());
  const std::string sub =
      targets_names.empty()
          ? "右键左侧在线设备即可快速切换将电脑音频输出到副屏。"
          : ("当前输出目标：" + targets_names);
  t.draw_text(sub, D2D1::RectF(x + 16.0F, y + 31.0F, x + w - 16.0F, y + 50.0F),
              f_ui_11_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  y += 56.0F;
  t.line(x, y, x + w, y, p.line, 1.0F);

  y = draw_toggle_row(
      t, x, y, w, "路由时本机静音",
      "向副屏输出音频时自动静音本机扬声器，断开后自动恢复。",
      state_.audio_mute_host, [this] {
        controller_.set_audio_mute_host(!state_.audio_mute_host);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.line, 1.0F);

  t.draw_text("虚拟麦克风（VB-Cable）",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 186.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.text);
  draw_status_badge(t, x + 180.0F, y + 8.0F,
                    state_.vbcable_installed ? "就绪" : "未安装",
                    state_.vbcable_installed ? Tone::Positive : Tone::Neutral,
                    f_ui_10_b_.Get());
  t.draw_text(
      !state_.vbcable_status_detail.empty()
          ? state_.vbcable_status_detail
          : (state_.vbcable_installed
                 ? "已检测到 CABLE Input，可将平板麦克风作为电脑录音输入。"
                 : "安装免费 VB-Cable 驱动即可把平板作为电脑麦克风使用。"),
      D2D1::RectF(x + 16.0F, y + 31.0F, x + w - 120.0F, y + 49.0F),
      f_ui_11_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
      DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  draw_secondary_button(
      t, x + w - 110.0F, y + 13.0F,
      state_.vbcable_installed ? "重新检测" : "获取驱动", f_ui_11_.Get(),
      [this, installed = state_.vbcable_installed] {
        if (installed) {
          controller_.refresh_virtual_mic_driver();
          refresh_now();
        } else {
          open_shell_target_utf8("https://vb-audio.com/Cable/");
        }
      },
      94.0F);
  y += 56.0F;
  t.line(x, y, x + w, y, p.line, 1.0F);

  y = draw_toggle_row(
      t, x, y, w, "自动切换系统默认麦克风",
      "开启虚拟麦克风时自动设为 CABLE Output，结束或断开后自动恢复。",
      state_.auto_switch_default_input_for_virtual_mic, [this] {
        controller_.set_auto_switch_default_input_for_virtual_mic(
            !state_.auto_switch_default_input_for_virtual_mic);
        refresh_now();
      });

  if (has_err) {
    t.line(x, y, x + w, y, p.line, 1.0F);
    t.fill_rect(D2D1::RectF(x + 1.0F, y, x + w - 1.0F, y + 35.0F),
                p.warning_wash);
    t.draw_text(state_.audio_error,
                D2D1::RectF(x + 16.0F, y, x + w - 16.0F, y + 36.0F),
                f_ui_11_.Get(), p.warning, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  }
  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.line, 1.0F);
  return top + card_h;
}

// 9. 诊断（1:1 对齐 HostWindowDiagnostics.swift：结论头 + 2x2 大众指标卡 + 底部动作条）
float StudioWindowController::draw_settings_diagnostics(const RenderTarget& t,
                                                        float x, float y,
                                                        float w) {
  const ThemePalette& p = *t.theme;
  const float top = y;
  const float card_h = 66.0F + 160.0F + 56.0F;
  t.fill_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.card);

  const ActiveSessionView* target = nullptr;
  double rtt_ms = 0.0;
  std::uint64_t fec_recovered = 0;
  std::string transport_lbl = "未连接";
  std::string transport_sub = "插入 USB 或在「添加设备」扫码连接";
  if (!state_.active_sessions.empty()) {
    target = &state_.active_sessions.front();
    for (const auto& sv : state_.active_sessions) {
      if (sv.link_id == state_.selected_link_id) {
        target = &sv;
        break;
      }
    }
    if (target->lan_rtt_us > 0) {
      rtt_ms = static_cast<double>(target->lan_rtt_us) / 1000.0;
    }
    fec_recovered = target->lan_fec_recovered;
    if (target->is_lan) {
      transport_lbl = "局域网无线";
      transport_sub = "UDP 低延迟通道 · 自动纠错";
    } else {
      transport_lbl = "USB 有线直连";
      transport_sub = "零无线干扰 · 稳定低延迟";
    }
  }
  const auto stability = evaluate_perf_stability(
      state_.linked, static_cast<double>(state_.live_fps), rtt_ms, 60.0, 0);

  Tone stab_tone = Tone::Neutral;
  if (stability.grade == PerfStabilityGrade::Excellent) {
    stab_tone = Tone::Positive;
  } else if (stability.grade == PerfStabilityGrade::Good) {
    stab_tone = Tone::Accent;
  } else if (stability.grade == PerfStabilityGrade::Fluctuating) {
    stab_tone = Tone::Warning;
  }

  // Row 1: Conclusion header (status dot + plain-language title + subtitle + badge)
  t.fill_circle(x + 24.0F, y + 23.0F, 5.0F, tone_dot(p, stab_tone));
  t.draw_text(stability.headline_zh,
              D2D1::RectF(x + 36.0F, y + 12.0F, x + w - 92.0F, y + 32.0F),
              f_ui_14_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  const std::string header_sub =
      target != nullptr
          ? (target->device_name + " · " + transport_lbl + " · " +
             format_bitrate_mbps(state_.live_bitrate_mbps))
          : "当前无活跃连接，连接副屏后将实时评估画质与延迟。";
  t.draw_text(header_sub,
              D2D1::RectF(x + 36.0F, y + 36.0F, x + w - 92.0F, y + 54.0F),
              f_ui_11_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  draw_status_badge(t, x + w - 74.0F, y + 20.0F, stability.label_zh, stab_tone,
                    f_ui_11_b_.Get());
  y += 66.0F;
  t.line(x, y, x + w, y, p.line, 1.0F);

  // Row 2: 2×2 Consumer Metric Grid
  const float pad = 16.0F;
  const float gap = 10.0F;
  const float cell_w = (w - pad * 2.0F - gap) * 0.5F;
  const float cell_h = 64.0F;
  const float grid_y = y + 12.0F;

  const std::string fps_val =
      state_.live_fps > 0 ? (std::to_string(state_.live_fps) + " FPS") : "—";
  const std::string fps_sub =
      state_.live_fps >= 55
          ? "画面丝滑流畅"
          : (state_.live_fps > 0 ? "轻度降帧，建议检查网络或负载" : "等待开始推流");
  const bool has_rtt = state_.linked && rtt_ms > 0.0;
  char rtt_buf[32]{};
  if (has_rtt) {
    std::snprintf(rtt_buf, sizeof(rtt_buf), "%.1f ms", rtt_ms);
  }
  const std::string rtt_val = (rtt_buf[0] != '\0') ? std::string(rtt_buf) : "—";
  const std::string rtt_sub =
      !state_.linked
          ? "待连接后测算"
          : (!has_rtt ? "当前链路暂未回报 RTT"
                      : (rtt_ms <= 8.0
                             ? "跟手无感延迟"
                             : (rtt_ms <= 20.0
                                    ? "日常办公流畅"
                                    : "延迟偏高，建议靠近路由器或改用 USB")));
  const std::string stab_val =
      !state_.linked
          ? "待连接"
          : (target != nullptr && !target->is_lan
                 ? "有线零丢包"
                 : (fec_recovered == 0
                        ? "稳定无丢包"
                        : ("已自动纠错 " + std::to_string(fec_recovered) + " 次")));
  const std::string stab_sub =
      !state_.linked
          ? "支持断线重连与 FEC 保护"
          : (target != nullptr && !target->is_lan
                 ? "USB 通道持续稳定传输"
                 : "局域网前向纠错保护已启用");

  struct GridCell {
    const char* title;
    std::string val;
    std::string sub;
    bool highlight;
  };
  const GridCell cells[4] = {
      {"连接方式", transport_lbl, transport_sub, state_.linked},
      {"画面流畅度", fps_val, fps_sub, state_.live_fps >= 55},
      {"操作延迟", rtt_val, rtt_sub, has_rtt && rtt_ms <= 8.0},
      {"传输稳定度", stab_val, stab_sub, state_.linked && fec_recovered == 0},
  };
  for (int i = 0; i < 4; ++i) {
    const int col = i % 2;
    const int row = i / 2;
    const float cx = x + pad + static_cast<float>(col) * (cell_w + gap);
    const float cy = grid_y + static_cast<float>(row) * (cell_h + gap);
    const D2D1_RECT_F cr = D2D1::RectF(cx, cy, cx + cell_w, cy + cell_h);
    t.fill_round(cr, 12.0F, p.well);
    t.draw_text(cells[i].title,
                D2D1::RectF(cr.left + 12.0F, cr.top + 8.0F, cr.right - 12.0F,
                            cr.top + 22.0F),
                f_ui_10_.Get(), p.text_3);
    t.draw_text(cells[i].val,
                D2D1::RectF(cr.left + 12.0F, cr.top + 24.0F, cr.right - 12.0F,
                            cr.top + 43.0F),
                f_mono_11_b_.Get(), cells[i].highlight ? p.text : p.text_2,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    t.draw_text(cells[i].sub,
                D2D1::RectF(cr.left + 12.0F, cr.top + 44.0F, cr.right - 12.0F,
                            cr.bottom - 6.0F),
                f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  }
  y += 160.0F;
  t.line(x, y, x + w, y, p.line, 1.0F);

  // Row 3: Bottom action bar ([复制完整诊断信息 Secondary] [弹出独立性能窗 Primary inv])
  const bool perf_open = perf_window_ != nullptr && perf_window_->is_visible();
  const float btn_perf_w = 132.0F;
  const float btn_copy_w = 132.0F;
  draw_secondary_button(t, x + 16.0F, y + 12.0F,
                        copied_feedback_ ? "已复制诊断信息" : "复制完整诊断信息",
                        f_ui_11_b_.Get(), [this] { copy_diagnostic(); },
                        btn_copy_w);
  draw_primary_button(t, x + w - 16.0F - btn_perf_w, y + 11.0F,
                      perf_open ? "隐藏独立性能窗" : "弹出独立性能窗",
                      f_ui_11_b_.Get(), [this] { toggle_perf_window(); },
                      btn_perf_w);

  t.stroke_round(D2D1::RectF(x, top, x + w, top + card_h), 16.0F, p.line, 1.0F);
  return top + card_h;
}

// 10. 系统（环境驱动 + 软件更新 + 100% D2D 镜像源输入）
float StudioWindowController::draw_settings_system(const RenderTarget& t,
                                                   float x, float y, float w) {
  const ThemePalette& p = *t.theme;

  // Card A: Drivers & Environment
  const float env_top = y;
  const float env_h = 7 * 52.0F;
  t.fill_round(D2D1::RectF(x, env_top, x + w, env_top + env_h), 16.0F, p.card);
  auto sys_row = [&](int idx, const char* title, const char* badge, Tone tone,
                     const std::string& detail, const char* btn_label,
                     std::function<void()> on_btn,
                     const char* secondary_btn_label = nullptr,
                     std::function<void()> on_secondary_btn = {}) {
    const float ry = env_top + static_cast<float>(idx) * 52.0F;
    if (idx > 0) t.line(x, ry, x + w, ry, p.line, 1.0F);
    t.draw_text(title,
                D2D1::RectF(x + 16.0F, ry + 8.0F, x + 132.0F, ry + 26.0F),
                f_ui_12_b_.Get(), p.text);
    draw_status_badge(t, x + 130.0F, ry + 6.0F, badge, tone, f_ui_10_b_.Get());
    const float right_reserve =
        (secondary_btn_label != nullptr && on_secondary_btn) ? 204.0F : 126.0F;
    t.draw_text(
        detail,
        D2D1::RectF(x + 16.0F, ry + 29.0F, x + w - right_reserve, ry + 47.0F),
        f_ui_11_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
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
              ? "DXGI Desktop Duplication + Media Foundation 10-bit Main10 / H.264"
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
              : (bundled_vdd ? "点击右侧即可运行随附 Parsec VDD 安装包"
                             : "安装 Parsec VDD 或 MttVDD 可创建独立虚拟屏"),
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
              ? "支持 Win32 多点触摸注入 (InitializeTouchInjection) 与手写笔压感"
              : "支持 SendInput 全桌面鼠标、滚轮与手势快捷键映射",
          nullptr, {});

  const bool use_auto_bind = state_.has_wdi_bind_helper;
  const std::string usb_detail =
      !state_.winusb_bind_message.empty()
          ? state_.winusb_bind_message
          : (state_.driver_missing
                 ? (!state_.driver_hint.empty()
                        ? state_.driver_hint
                        : "可选：仅传统 USB AOA 需要绑定 WinUSB 或安装 UsbDk；推荐直接开启「USB 网络共享」免驱高速直连")
                 : "支持原生免驱 USB 共享网络，亦可选用 libusb + WinUSB / UsbDk AOA 通道");
  const char* usb_primary_lbl =
      state_.driver_missing
          ? (use_auto_bind
                 ? (state_.winusb_binding ? "绑定中…" : "可选绑定")
                 : (bundled_zadig ? "启动 Zadig" : "获取 Zadig"))
          : (use_auto_bind ? (state_.winusb_binding ? "绑定中…" : "重新绑定")
                           : "设备管理器");
  sys_row(3, "USB AOA 驱动（可选）",
          state_.driver_missing ? "未安装（推荐免驱共享）" : "就绪",
          state_.driver_missing ? Tone::Neutral : Tone::Positive, usb_detail,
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
  sys_row(4, "UsbDk 免调试", usbdk_badge,
          state_.usbdk_installed ? Tone::Positive : Tone::Neutral,
          !state_.usbdk_install_message.empty()
              ? state_.usbdk_install_message
              : "支持免开安卓 USB 调试、在任意 USB 模式下直连且不替换原有驱动",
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
  sys_row(5, "USB 端口占用", conflict_badge.c_str(),
          has_conflicts ? Tone::Warning : Tone::Positive,
          !state_.usb_conflicts_message.empty()
              ? state_.usb_conflicts_message
              : "自动检测 adb / hdc / 华为手机助手等可能抢占 USB 端口的进程",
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

  const bool relaunch_busy =
      state_.uipi_relaunch_in_progress || state_.elevated_restart_requested;
  sys_row(6, "运行权限", state_.is_elevated ? "管理员权限" : "标准权限",
          state_.is_elevated ? Tone::Positive : Tone::Neutral,
          state_.is_elevated
              ? "已具备管理员权限，可向提权窗口注入手写笔与触控"
              : "若需操作管理员权限窗口（如 Photoshop/任务管理器），可提权重启",
          state_.is_elevated
              ? nullptr
              : (relaunch_busy ? "请求中…" : "以管理员重启"),
          state_.is_elevated ? std::function<void()>{}
                             : std::function<void()>([this] {
                                 if (controller_.trigger_elevated_restart()) {
                                   refresh_now();
                                 }
                               }));

  t.stroke_round(D2D1::RectF(x, env_top, x + w, env_top + env_h), 16.0F, p.line,
                 1.0F);
  y = env_top + env_h + 12.0F;

  // Card B: Software Update & Mirror Input (100% D2DTextInput)
  const auto& upd = state_.update;
  settings_update_card_offset_ = y - settings_detail_origin_y_;
  const bool upd_busy =
      (upd.phase == UpdatePhase::Checking ||
       upd.phase == UpdatePhase::Downloading ||
       upd.phase == UpdatePhase::Verifying ||
       upd.phase == UpdatePhase::Installing);
  const bool show_prog =
      (upd.phase == UpdatePhase::Downloading ||
       upd.phase == UpdatePhase::Verifying ||
       upd.phase == UpdatePhase::Installing);
  const float top_row_h = show_prog ? 72.0F : 58.0F;
  const float mirror_row_h = 74.0F;
  const float legacy_row_h = 56.0F;
  const float upd_top = y;
  const float upd_h = top_row_h + 56.0F + mirror_row_h + legacy_row_h;
  t.fill_round(D2D1::RectF(x, upd_top, x + w, upd_top + upd_h), 16.0F, p.card);

  Tone upd_tone = Tone::Neutral;
  std::string upd_badge = "v" + upd.current_version;
  if (upd.phase == UpdatePhase::Checking) {
    upd_badge = "检查中";
  } else if (upd.phase == UpdatePhase::UpToDate) {
    upd_badge = "已是最新";
    upd_tone = Tone::Positive;
  } else if (upd.phase == UpdatePhase::Available) {
    if (upd.is_skipped) {
      upd_badge = "已跳过 v" + upd.available_version;
      upd_tone = Tone::Neutral;
    } else {
      upd_badge = "v" + upd.available_version + " 可用";
      upd_tone = Tone::Accent;
    }
  } else if (upd.phase == UpdatePhase::Downloading) {
    upd_badge =
        "下载中 " +
        std::to_string(static_cast<int>(std::lround(upd.progress * 100.0))) +
        "%";
    upd_tone = Tone::Accent;
  } else if (upd.phase == UpdatePhase::Verifying) {
    upd_badge = "校验签名";
    upd_tone = Tone::Accent;
  } else if (upd.phase == UpdatePhase::Installing) {
    upd_badge = "正在替换重启";
    upd_tone = Tone::Accent;
  } else if (upd.phase == UpdatePhase::Failed) {
    upd_badge = "更新失败";
    upd_tone = Tone::Warning;
  }

  t.draw_text("当前版本 v" + upd.current_version,
              D2D1::RectF(x + 16.0F, y + 10.0F, x + 154.0F, y + 28.0F),
              f_ui_12_b_.Get(), p.text);
  draw_status_badge(t, x + 148.0F, y + 8.0F, upd_badge, upd_tone,
                    f_ui_10_b_.Get());
  std::string upd_sub =
      !upd.error_message.empty() ? upd.error_message : upd.status_text;
  if (!upd_busy && !upd.last_checked_text.empty()) {
    if (!upd_sub.empty()) {
      upd_sub += " · ";
    }
    upd_sub += upd.last_checked_text;
  }
  const bool show_skip_btn =
      (upd.phase == UpdatePhase::Available && !upd.is_skipped);
  const float upd_btn_reserve =
      show_skip_btn ? 314.0F
                    : ((upd.phase == UpdatePhase::Available) ? 260.0F : 196.0F);
  t.draw_text(
      upd_sub,
      D2D1::RectF(x + 16.0F, y + 32.0F, x + w - upd_btn_reserve, y + 50.0F),
      f_ui_11_.Get(), upd.phase == UpdatePhase::Failed ? p.warning : p.text_2,
      DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);

  draw_secondary_button(
      t, x + w - 90.0F, y + 13.0F, "Releases", f_ui_10_b_.Get(),
      [rel = upd.release_url] { open_shell_target_utf8(rel); }, 74.0F);
  if (upd.phase == UpdatePhase::Available) {
    float bx = x + w - 90.0F - 6.0F - 52.0F;
    draw_secondary_button(t, bx, y + 13.0F, "重检", f_ui_11_.Get(),
                          [this] {
                            controller_.check_for_updates(true);
                            refresh_now();
                          },
                          52.0F);
    if (show_skip_btn) {
      bx -= (6.0F + 52.0F);
      draw_secondary_button(t, bx, y + 13.0F, "跳过", f_ui_11_.Get(),
                            [this] {
                              controller_.skip_available_update();
                              refresh_now();
                            },
                            52.0F);
    }
    bx -= (6.0F + 84.0F);
    draw_primary_button(t, bx, y + 12.0F, "立即更新", f_ui_11_b_.Get(),
                        [this] {
                          controller_.install_available_update();
                          refresh_now();
                        },
                        84.0F);
  } else if (!upd_busy) {
    draw_primary_button(t, x + w - 186.0F, y + 12.0F, "检查更新",
                        f_ui_11_b_.Get(), [this] {
                          controller_.check_for_updates(true);
                          refresh_now();
                        }, 88.0F);
  }

  if (show_prog) {
    const float bar_y = y + 56.0F;
    const float bar_w = w - 32.0F;
    t.fill_round(D2D1::RectF(x + 16.0F, bar_y, x + 16.0F + bar_w, bar_y + 5.0F),
                 2.5F, p.well);
    const float fill_w = std::max(
        6.0F, bar_w * static_cast<float>(std::clamp(upd.progress, 0.0, 1.0)));
    t.fill_round(
        D2D1::RectF(x + 16.0F, bar_y, x + 16.0F + fill_w, bar_y + 5.0F), 2.5F,
        p.accent);
  }
  y += top_row_h;
  t.line(x, y, x + w, y, p.line, 1.0F);

  y = draw_toggle_row(
      t, x, y, w, "自动检查更新",
      "每 2 小时及唤醒/打开窗口时静默检查，通过 Ed25519 签名校验新版本。",
      upd.auto_check_updates, [this] {
        controller_.set_auto_check_updates(!state_.update.auto_check_updates);
        refresh_now();
      });
  t.line(x, y, x + w, y, p.line, 1.0F);

  // Mirror prefix row using unified D2DTextInput
  t.draw_text("GitHub 加速前缀（可选）",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 220.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.text);
  t.draw_text("Ed25519 校验完整性，留空直连 GitHub",
              D2D1::RectF(x + 220.0F, y + 10.0F, x + w - 16.0F, y + 27.0F),
              f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING);
  if (!mirror_input_.active &&
      mirror_input_.utf8_text() != upd.mirror_prefix) {
    mirror_input_.set_text_silent(upd.mirror_prefix);
  }
  const D2D1_RECT_F mbox =
      D2D1::RectF(x + 16.0F, y + 34.0F, x + w - 92.0F, y + 64.0F);
  mirror_input_.draw(t, mbox, f_mono_10_.Get(), "例如 https://ghfast.top/",
                     false, true);
  draw_secondary_button(t, x + w - 84.0F, y + 34.0F, "保存", f_ui_11_b_.Get(),
                        [this] {
                          controller_.set_update_mirror_prefix(
                              mirror_input_.utf8_text());
                          mirror_input_.active = false;
                          refresh_now();
                        },
                        68.0F);
  y += mirror_row_h;
  t.line(x, y, x + w, y, p.line, 1.0F);

  // Legacy update files cleanup
  std::string legacy_badge = "已清理";
  Tone legacy_tone = Tone::Positive;
  if (upd.legacy_file_count > 0) {
    legacy_badge = std::to_string(upd.legacy_file_count) + " 个残留";
    legacy_tone = Tone::Warning;
  }
  t.draw_text("旧版本文件清理",
              D2D1::RectF(x + 16.0F, y + 9.0F, x + 134.0F, y + 27.0F),
              f_ui_12_b_.Get(), p.text);
  draw_status_badge(t, x + 128.0F, y + 7.0F, legacy_badge, legacy_tone,
                    f_ui_10_b_.Get());
  t.draw_text(
      !upd.legacy_cleanup_message.empty()
          ? upd.legacy_cleanup_message
          : (upd.legacy_file_count > 0
                 ? "检测到历史 .old/.bak 或临时更新缓存，可一键清除。"
                 : "当前无残留旧版本文件。"),
      D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 134.0F, y + 48.0F),
      f_ui_11_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
      DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  draw_secondary_button(t, x + w - 124.0F, y + 13.0F, "一键清理",
                        f_ui_11_.Get(), [this] {
                          controller_.cleanup_legacy_update_files();
                          refresh_now();
                        }, 108.0F);

  t.stroke_round(D2D1::RectF(x, upd_top, x + w, upd_top + upd_h), 16.0F, p.line,
                 1.0F);
  return upd_top + upd_h;
}

}  // namespace deskmate::windows::studio_ui

#endif
