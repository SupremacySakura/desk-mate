#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

namespace {

void draw_signal_bars(const RenderTarget& t, float x, float y, int level,
                      D2D1_COLOR_F active_col, D2D1_COLOR_F muted_col) {
  const float heights[3] = {5.0F, 8.0F, 11.0F};
  for (int i = 0; i < 3; ++i) {
    const float bx = x + static_cast<float>(i) * 4.0F;
    const float bh = heights[i];
    t.fill_round(D2D1::RectF(bx, y + (11.0F - bh), bx + 2.4F, y + 11.0F), 1.0F,
                 (i < level) ? active_col : muted_col);
  }
}

}  // namespace

float StudioWindowController::draw_inline_rename_row(const RenderTarget& t,
                                                     float x, float y,
                                                     float w) {
  const auto& p = *t.theme;
  const float row_h = 44.0F;
  const D2D1_RECT_F box = D2D1::RectF(x, y + 4.0F, x + w, y + row_h - 4.0F);
  rename_input_.draw(t, box, f_ui_12_.Get(), "输入设备名称", false, false);
  return row_h + 4.0F;
}

float StudioWindowController::draw_home_sidebar(const RenderTarget& t, float x,
                                                float y, float w) {
  const auto& p = *t.theme;
  float cur_y = y;

  // Collapsed sidebar mode (62px): compact centered icon rows
  if (sidebar_collapsed_) {
    const float icon_btn = 38.0F;
    const float bx = x + (w - icon_btn) * 0.5F;
    // Local host icon
    const D2D1_RECT_F host_r = D2D1::RectF(bx, cur_y, bx + icon_btn, cur_y + icon_btn);
    const bool host_sel = (topo_selected_device_link_id_ == 0);
    if (host_sel) {
      t.fill_round(host_r, 11.0F, p.well_hi);
    } else if (t.is_hovered(host_r)) {
      t.fill_round(host_r, 11.0F, p.hover);
    }
    draw_quiet_glyph(t, "screen", (host_r.left + host_r.right) * 0.5F,
                     (host_r.top + host_r.bottom) * 0.5F, 18.0F,
                     host_sel ? p.text : p.text_2);
    t.add_hit(host_r, [this]() {
      topo_selected_device_link_id_ = 0;
      InvalidateRect(main_hwnd_, nullptr, FALSE);
    });
    cur_y += icon_btn + 8.0F;

    for (const auto& sv : state_.active_sessions) {
      const D2D1_RECT_F r = D2D1::RectF(bx, cur_y, bx + icon_btn, cur_y + icon_btn);
      const bool sel = (topo_selected_device_link_id_ == sv.link_id);
      if (sel) {
        t.fill_round(r, 11.0F, p.well_hi);
      } else if (t.is_hovered(r)) {
        t.fill_round(r, 11.0F, p.hover);
      }
      draw_platform_glyph(t, r.left + 9.0F, r.top + 9.0F, 20.0F, sv.platform,
                          true, false);
      t.fill_circle(r.right - 7.0F, r.bottom - 7.0F, 3.5F,
                    sv.streaming ? p.success : p.accent);
      const std::uint64_t lid = sv.link_id;
      const std::string did = sv.device_id;
      t.add_hit(
          r,
          [this, lid]() {
            topo_selected_device_link_id_ = lid;
            controller_.select_link(lid);
            refresh_now();
          },
          [this, did, lid]() {
            show_device_context_menu(build_device_menu_state(did, lid),
                                     main_mouse_x_, main_mouse_y_);
          });
      cur_y += icon_btn + 6.0F;
    }
    return cur_y - y;
  }

  // Expanded sidebar mode (226px): 本机 / 在线 N / 待连接 N / 离线 N
  // 1. 本机
  draw_section_header(t, x + 6.0F, cur_y, w - 12.0F, "本机", f_ui_10_b_.Get());
  cur_y += 20.0F;
  {
    const D2D1_RECT_F row = D2D1::RectF(x, cur_y, x + w, cur_y + 44.0F);
    const bool sel = (topo_selected_device_link_id_ == 0);
    if (sel) {
      t.fill_round(row, 12.0F, p.well_hi);
    } else if (t.is_hovered(row)) {
      t.fill_round(row, 12.0F, p.hover);
    }
    draw_quiet_glyph(t, "screen", x + 20.0F, cur_y + 22.0F, 18.0F,
                     sel ? p.text : p.text_2);
    t.draw_text(state_.host_name,
                D2D1::RectF(x + 38.0F, cur_y + 6.0F, x + w - 10.0F, cur_y + 24.0F),
                f_ui_12_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    t.draw_text(state_.service_running ? "主屏 · 服务运行中" : "主屏 · 服务已停止",
                D2D1::RectF(x + 38.0F, cur_y + 23.0F, x + w - 10.0F, cur_y + 39.0F),
                f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    t.add_hit(row, [this]() {
      topo_selected_device_link_id_ = 0;
      InvalidateRect(main_hwnd_, nullptr, FALSE);
    });
    cur_y += 50.0F;
  }

  // 2. 在线 N
  if (!state_.active_sessions.empty()) {
    draw_section_header(t, x + 6.0F, cur_y, w - 12.0F,
                        "在线 " + std::to_string(state_.active_sessions.size()),
                        f_ui_10_b_.Get());
    cur_y += 20.0F;

    for (const auto& sv : state_.active_sessions) {
      if (rename_input_.active && renaming_device_id_ == sv.device_id) {
        cur_y += draw_inline_rename_row(t, x, cur_y, w);
        continue;
      }
      const float row_h = 52.0F;
      const D2D1_RECT_F row = D2D1::RectF(x, cur_y, x + w, cur_y + row_h);
      const bool sel = (topo_selected_device_link_id_ == sv.link_id);
      if (sel) {
        t.fill_round(row, 12.0F, p.well_hi);
      } else if (t.is_hovered(row)) {
        t.fill_round(row, 12.0F, p.hover);
      }

      // Left OS icon
      draw_platform_glyph(t, x + 10.0F, cur_y + 15.0F, 22.0F, sv.platform, true,
                          false);

      // Right signal bars + latency/channel text
      std::string chan_txt = "USB";
      int sig_level = 3;
      if (sv.is_lan) {
        const double ms = static_cast<double>(sv.lan_rtt_us) / 1000.0;
        char ms_buf[24]{};
        std::snprintf(ms_buf, sizeof(ms_buf), "%.0f ms", ms);
        chan_txt = ms > 0.1 ? ms_buf : "LAN";
        sig_level = (ms <= 15.0) ? 3 : ((ms <= 40.0) ? 2 : 1);
      }
      const float right_col_w = 46.0F;
      draw_signal_bars(t, x + w - 22.0F, cur_y + 12.0F, sig_level,
                       sv.streaming ? p.success : p.accent, p.fill);
      t.draw_text(chan_txt,
                  D2D1::RectF(x + w - right_col_w - 6.0F, cur_y + 28.0F,
                              x + w - 8.0F, cur_y + 44.0F),
                  f_mono_9_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

      // Middle: device name + 4 micro status icons (display / touch / audio / mic)
      t.draw_text(sv.device_name,
                  D2D1::RectF(x + 38.0F, cur_y + 7.0F,
                              x + w - right_col_w - 8.0F, cur_y + 25.0F),
                  f_ui_12_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

      const float micro_y = cur_y + 35.0F;
      float mx = x + 44.0F;
      const D2D1_COLOR_F disp_col =
          !sv.error.empty() ? p.danger : (sv.streaming ? p.success : p.text_3);
      const D2D1_COLOR_F touch_col =
          state_.input_enabled ? p.success : p.text_3;
      const bool audio_on =
          state_.audio_target_device_ids.count(sv.device_id) != 0;
      const D2D1_COLOR_F audio_col = audio_on ? p.success : p.text_3;
      const D2D1_COLOR_F mic_col =
          sv.mic_enabled ? (sv.mic_muted ? p.danger : p.success) : p.text_3;

      draw_quiet_glyph(t, "screen", mx, micro_y, 11.0F, disp_col);
      mx += 16.0F;
      draw_quiet_glyph(t, "hand", mx, micro_y, 11.0F, touch_col);
      mx += 16.0F;
      draw_quiet_glyph(t, "audio", mx, micro_y, 11.0F, audio_col);
      mx += 16.0F;
      draw_quiet_glyph(t, "pulse", mx, micro_y, 11.0F, mic_col);

      const std::uint64_t lid = sv.link_id;
      const std::string did = sv.device_id;
      t.add_hit(
          row,
          [this, lid]() {
            topo_selected_device_link_id_ = lid;
            controller_.select_link(lid);
            refresh_now();
          },
          [this, did, lid]() {
            show_device_context_menu(build_device_menu_state(did, lid),
                                     main_mouse_x_, main_mouse_y_);
          });
      cur_y += row_h + 4.0F;
    }
    cur_y += 6.0F;
  }

  // 3. 待连接 N (manual-connect pending devices)
  if (!state_.pending_connect_devices.empty()) {
    draw_section_header(
        t, x + 6.0F, cur_y, w - 12.0F,
        "待连接 " + std::to_string(state_.pending_connect_devices.size()),
        f_ui_10_b_.Get());
    cur_y += 20.0F;
    for (const auto& pd : state_.pending_connect_devices) {
      const float row_h = 44.0F;
      const D2D1_RECT_F row = D2D1::RectF(x, cur_y, x + w, cur_y + row_h);
      if (t.is_hovered(row)) {
        t.fill_round(row, 12.0F, p.hover);
      }
      draw_platform_glyph(t, x + 10.0F, cur_y + 12.0F, 20.0F, pd.platform,
                          false, false);
      t.draw_text(pd.name.empty() ? pd.id : pd.name,
                  D2D1::RectF(x + 36.0F, cur_y + 4.0F, x + w - 58.0F, cur_y + row_h - 4.0F),
                  f_ui_12_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      const D2D1_RECT_F btn =
          D2D1::RectF(x + w - 52.0F, cur_y + 10.0F, x + w - 6.0F, cur_y + 34.0F);
      t.fill_round(btn, 12.0F, p.accent);
      t.draw_text("连接", btn, f_ui_10_b_.Get(), p.on_accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      const std::string did = pd.id;
      t.add_hit(btn, [this, did]() {
        controller_.connect_pending_device(did);
        refresh_now();
      });
      cur_y += row_h + 4.0F;
    }
    cur_y += 6.0F;
  }

  // 4. 离线 N (paired devices not currently active)
  std::vector<const PairedDevice*> offline;
  for (const auto& pd : state_.paired_devices) {
    if (state_.connected_device_ids.count(pd.id) == 0) {
      offline.push_back(&pd);
    }
  }
  if (!offline.empty()) {
    draw_section_header(t, x + 6.0F, cur_y, w - 12.0F,
                        "离线 " + std::to_string(offline.size()),
                        f_ui_10_b_.Get());
    cur_y += 20.0F;
    for (const auto* pd : offline) {
      if (rename_input_.active && renaming_device_id_ == pd->id) {
        cur_y += draw_inline_rename_row(t, x, cur_y, w);
        continue;
      }
      const float row_h = 44.0F;
      const D2D1_RECT_F row = D2D1::RectF(x, cur_y, x + w, cur_y + row_h);
      if (t.is_hovered(row)) {
        t.fill_round(row, 12.0F, p.hover);
      }
      draw_platform_glyph(t, x + 10.0F, cur_y + 12.0F, 20.0F,
                          pd->resolved_platform(), false, true);
      t.draw_text(pd->display_name(),
                  D2D1::RectF(x + 36.0F, cur_y + 5.0F, x + w - 10.0F, cur_y + 23.0F),
                  f_ui_12_.Get(), pd->allowed ? p.text_2 : p.danger,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                  true);
      const std::string sub =
          !pd->allowed ? "已屏蔽 · 右键管理"
                       : SettingsStore::relative_time_text(pd->last_connected_epoch_s);
      t.draw_text(sub,
                  D2D1::RectF(x + 36.0F, cur_y + 22.0F, x + w - 10.0F, cur_y + 38.0F),
                  f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      const std::string did = pd->id;
      t.add_hit(
          row,
          [this, did]() {
            show_device_context_menu(build_device_menu_state(did, 0),
                                     main_mouse_x_, main_mouse_y_);
          },
          [this, did]() {
            show_device_context_menu(build_device_menu_state(did, 0),
                                     main_mouse_x_, main_mouse_y_);
          });
      cur_y += row_h + 3.0F;
    }
  } else if (state_.active_sessions.empty()) {
    t.draw_text("插入 USB 数据线，或点击左下角 + 扫码连接局域网设备。",
                D2D1::RectF(x + 8.0F, cur_y + 8.0F, x + w - 8.0F, cur_y + 64.0F),
                f_ui_11_.Get(), p.text_3);
    cur_y += 68.0F;
  }

  return cur_y - y;
}

float StudioWindowController::draw_add_sidebar(const RenderTarget& t, float x,
                                               float y, float w) {
  const auto& p = *t.theme;
  float cur_y = y + 4.0F;

  draw_section_header(t, x + 6.0F, cur_y, w - 12.0F, "本机局域网信息",
                      f_ui_10_b_.Get());
  cur_y += 22.0F;

  const D2D1_RECT_F card = D2D1::RectF(x, cur_y, x + w, cur_y + 156.0F);
  t.fill_round(card, 14.0F, p.well);
  t.stroke_round(card, 14.0F, p.line, 1.0F);

  const std::string ip_val =
      state_.lan_local_ip.empty() ? "未检测到局域网 IP" : state_.lan_local_ip;
  const std::string port_val = std::to_string(state_.lan_tcp_port);
  const std::string pin_val =
      state_.lan_pin.empty() ? "------" : state_.lan_pin;

  float iy = cur_y + 12.0F;
  t.draw_text("本机 IP", D2D1::RectF(x + 12.0F, iy, x + w - 12.0F, iy + 16.0F),
              f_ui_10_.Get(), p.text_3);
  iy += 16.0F;
  t.draw_text(ip_val, D2D1::RectF(x + 12.0F, iy, x + w - 12.0F, iy + 20.0F),
              f_mono_11_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  iy += 26.0F;

  t.draw_text("监听端口", D2D1::RectF(x + 12.0F, iy, x + w - 12.0F, iy + 16.0F),
              f_ui_10_.Get(), p.text_3);
  iy += 16.0F;
  t.draw_text(port_val, D2D1::RectF(x + 12.0F, iy, x + w - 12.0F, iy + 20.0F),
              f_mono_11_b_.Get(), p.text);
  iy += 26.0F;

  t.draw_text("6 位配对码", D2D1::RectF(x + 12.0F, iy, x + w - 12.0F, iy + 16.0F),
              f_ui_10_.Get(), p.text_3);
  iy += 16.0F;
  t.draw_text(pin_val, D2D1::RectF(x + 12.0F, iy, x + w - 12.0F, iy + 24.0F),
              f_mono_20_.Get(), p.accent_deep);
  cur_y += 168.0F;

  // Status & trusted count card
  const D2D1_RECT_F st_card = D2D1::RectF(x, cur_y, x + w, cur_y + 74.0F);
  t.fill_round(st_card, 14.0F, p.well);
  t.draw_text(state_.lan_running ? "局域网服务监听中" : "局域网服务未启动",
              D2D1::RectF(x + 12.0F, cur_y + 12.0F, x + w - 12.0F, cur_y + 30.0F),
              f_ui_11_b_.Get(),
              state_.lan_running ? p.success_text : p.text_2);
  t.draw_text("已信任设备：" + std::to_string(state_.lan_trusted_count) + " 台",
              D2D1::RectF(x + 12.0F, cur_y + 34.0F, x + w - 12.0F, cur_y + 50.0F),
              f_ui_11_.Get(), p.text_2);
  t.draw_text(state_.lan_mdns_status.empty() ? "mDNS 广播就绪" : state_.lan_mdns_status,
              D2D1::RectF(x + 12.0F, cur_y + 52.0F, x + w - 12.0F, cur_y + 68.0F),
              f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  cur_y += 86.0F;

  if (!state_.lan_enabled) {
    draw_primary_button(t, x, cur_y, "开启局域网服务", f_ui_11_b_.Get(),
                        [this]() {
                          controller_.set_lan_service_enabled(true);
                          refresh_now();
                        },
                        w);
    cur_y += 38.0F;
  }

  return cur_y - y;
}

float StudioWindowController::draw_add_qr_pane(const RenderTarget& t, float x,
                                               float y, float w, float h) {
  const auto& p = *t.theme;
  const D2D1_RECT_F well = D2D1::RectF(x, y, x + w, y + h);
  t.fill_round(well, 20.0F, p.well);

  const float card_w = std::min(380.0F, w - 48.0F);
  const float card_h = std::min(430.0F, h - 40.0F);
  const float cx = x + (w - card_w) * 0.5F;
  const float cy = y + (h - card_h) * 0.5F;
  const D2D1_RECT_F card = D2D1::RectF(cx, cy, cx + card_w, cy + card_h);
  t.fill_round(card, 18.0F, p.card);
  t.stroke_round(card, 18.0F, p.line, 1.0F);

  t.draw_text("局域网扫码直连",
              D2D1::RectF(cx + 20.0F, cy + 20.0F, cx + card_w - 20.0F, cy + 44.0F),
              f_ui_14_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_CENTER,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.draw_text("同一 Wi-Fi 下打开移动设备桌伴副屏，扫描下方二维码即可配对",
              D2D1::RectF(cx + 24.0F, cy + 44.0F, cx + card_w - 24.0F, cy + 72.0F),
              f_ui_11_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_CENTER,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

  // Use official signed LAN QR URI only (no incompatible synthetic fallback)
  const std::string& uri = state_.lan_qr_uri;
  if (uri.empty()) {
    cached_qr_uri_.clear();
    cached_qr_matrix_ = {};
  } else if (uri != cached_qr_uri_) {
    cached_qr_uri_ = uri;
    encode_qr_code(uri, &cached_qr_matrix_);
  }

  const float qr_size = std::min(210.0F, card_h - 180.0F);
  const D2D1_RECT_F qr_rect =
      D2D1::RectF(cx + (card_w - qr_size) * 0.5F, cy + 84.0F,
                  cx + (card_w + qr_size) * 0.5F, cy + 84.0F + qr_size);
  if (cached_qr_matrix_.size > 0 && !uri.empty()) {
    draw_qr_code(t, cached_qr_matrix_, qr_rect);
  } else {
    t.fill_round(qr_rect, 14.0F, p.well);
    t.draw_text(state_.lan_enabled ? "局域网服务启动中…" : "局域网服务未开启",
                qr_rect, f_ui_11_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }

  // Action buttons row below QR
  const float btn_y = qr_rect.bottom + 20.0F;
  const float btn_gap = 8.0F;
  const float btn_w = (card_w - 40.0F - btn_gap * 2.0F) / 3.0F;
  float bx = cx + 20.0F;

  draw_secondary_button(
      t, bx, btn_y, copied_lan_pin_feedback_ ? "已复制" : "复制配对码",
      f_ui_11_.Get(),
      [this]() {
        if (!state_.lan_pin.empty()) {
          copy_to_clipboard(main_hwnd_, state_.lan_pin);
          copied_lan_pin_feedback_ = true;
          copied_lan_uri_feedback_ = false;
          if (main_hwnd_ != nullptr) {
            SetTimer(main_hwnd_, kTimerLanCopyResetId, 1500, nullptr);
            InvalidateRect(main_hwnd_, nullptr, FALSE);
          }
        }
      },
      btn_w);
  bx += btn_w + btn_gap;
  draw_secondary_button(
      t, bx, btn_y, copied_lan_uri_feedback_ ? "已复制" : "复制链接",
      f_ui_11_.Get(),
      [this, uri]() {
        if (!uri.empty()) {
          copy_to_clipboard(main_hwnd_, uri);
          copied_lan_uri_feedback_ = true;
          copied_lan_pin_feedback_ = false;
          if (main_hwnd_ != nullptr) {
            SetTimer(main_hwnd_, kTimerLanCopyResetId, 1500, nullptr);
            InvalidateRect(main_hwnd_, nullptr, FALSE);
          }
        }
      },
      btn_w);
  bx += btn_w + btn_gap;
  draw_primary_button(t, bx, btn_y, "刷新配对码", f_ui_11_b_.Get(),
                      [this]() {
                        controller_.refresh_lan_pairing();
                        refresh_now();
                      },
                      btn_w);

  return h;
}

float StudioWindowController::draw_settings_sidebar(const RenderTarget& t,
                                                    float x, float y, float w) {
  const auto& p = *t.theme;
  float cur_y = y + 4.0F;

  // Live search input box
  settings_search_input_.on_change = [this](const std::string&) {
    if (main_hwnd_ != nullptr) {
      InvalidateRect(main_hwnd_, nullptr, FALSE);
    }
  };
  settings_search_input_.draw(t, D2D1::RectF(x, cur_y, x + w, cur_y + 32.0F),
                              f_ui_11_.Get(), "搜索设置", true, true);
  cur_y += 42.0F;

  const auto matched = filter_settings_sections(settings_search_input_.utf8_text());
  const auto& all = settings_sections();

  for (const auto& sec : all) {
    if (std::find(matched.begin(), matched.end(), sec.id) == matched.end()) {
      continue;
    }
    const bool active = (settings_section_ == sec.id);
    const float row_h = 34.0F;
    const D2D1_RECT_F row = D2D1::RectF(x, cur_y, x + w, cur_y + row_h);
    if (active) {
      t.fill_round(row, 10.0F, p.accent_soft);
    } else if (t.is_hovered(row)) {
      t.fill_round(row, 10.0F, p.hover);
    }
    draw_quiet_glyph(t, sec.icon_name, x + 18.0F, cur_y + row_h * 0.5F, 15.0F,
                     active ? p.accent_deep : p.text_2);
    t.draw_text(sec.title_zh,
                D2D1::RectF(x + 34.0F, cur_y, x + w - 10.0F, cur_y + row_h),
                active ? f_ui_12_b_.Get() : f_ui_12_.Get(),
                active ? p.accent_deep : p.text,
                DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const SettingsSectionId target_id = sec.id;
    t.add_hit(row, [this, target_id]() { scroll_to_settings_section(target_id); });
    cur_y += row_h + 3.0F;
  }

  return cur_y - y;
}

void StudioWindowController::draw_sidebar_footer(const RenderTarget& t, float x,
                                                 float y, float w, float h) {
  const auto& p = *t.theme;
  t.fill_rect(D2D1::RectF(x, y, x + w, y + h), p.surface);
  t.line(x + 12.0F, y + 0.5F, x + w - 12.0F, y + 0.5F, p.line, 1.0F);

  const bool collapsed = sidebar_collapsed_ && root_mode_ == RootMode::Home;
  const float btn_size = 32.0F;

  if (collapsed) {
    const float bx = x + (w - btn_size) * 0.5F;
    float by = y + 10.0F;
    // + Add
    const D2D1_RECT_F add_r = D2D1::RectF(bx, by, bx + btn_size, by + btn_size);
    if (t.is_hovered(add_r)) t.fill_round(add_r, 9.0F, p.hover);
    draw_quiet_glyph(t, "plus", bx + btn_size * 0.5F, by + btn_size * 0.5F, 15.0F, p.text_2);
    t.add_hit(add_r, [this]() {
      deactivate_all_inputs();
      root_mode_ = RootMode::Add;
      InvalidateRect(main_hwnd_, nullptr, FALSE);
    });
    by += btn_size + 6.0F;

    // ⚙ Settings
    const D2D1_RECT_F set_r = D2D1::RectF(bx, by, bx + btn_size, by + btn_size);
    if (t.is_hovered(set_r)) t.fill_round(set_r, 9.0F, p.hover);
    draw_quiet_glyph(t, "gear", bx + btn_size * 0.5F, by + btn_size * 0.5F, 15.0F, p.text_2);
    t.add_hit(set_r, [this]() {
      deactivate_all_inputs();
      root_mode_ = RootMode::Settings;
      InvalidateRect(main_hwnd_, nullptr, FALSE);
    });
    by += btn_size + 6.0F;

    // ⏻ Power
    const D2D1_RECT_F pwr_r = D2D1::RectF(bx, by, bx + btn_size, by + btn_size);
    if (t.is_hovered(pwr_r)) t.fill_round(pwr_r, 9.0F, p.hover);
    draw_quiet_glyph(t, "power", bx + btn_size * 0.5F, by + btn_size * 0.5F, 15.0F,
                     state_.service_running ? p.success : p.text_3);
    t.add_hit(pwr_r, [this]() {
      controller_.set_service_running(!state_.service_running);
      refresh_now();
    });
    return;
  }

  // Expanded horizontal toolbar
  const float by = y + (h - btn_size) * 0.5F;
  float bx = x + 12.0F;

  // + Add button
  const D2D1_RECT_F add_r = D2D1::RectF(bx, by, bx + btn_size, by + btn_size);
  const bool add_act = (root_mode_ == RootMode::Add);
  if (add_act) {
    t.fill_round(add_r, 9.0F, p.accent_soft);
  } else if (t.is_hovered(add_r)) {
    t.fill_round(add_r, 9.0F, p.hover);
  }
  draw_quiet_glyph(t, "plus", bx + btn_size * 0.5F, by + btn_size * 0.5F, 15.0F,
                   add_act ? p.accent_deep : p.text_2);
  t.add_hit(add_r, [this]() {
    deactivate_all_inputs();
    root_mode_ = (root_mode_ == RootMode::Add) ? RootMode::Home : RootMode::Add;
    right_scroll_y_ = 0.0F;
    InvalidateRect(main_hwnd_, nullptr, FALSE);
  });
  bx += btn_size + 6.0F;

  // ⚙ Settings button (symmetric mechanical gear)
  const D2D1_RECT_F set_r = D2D1::RectF(bx, by, bx + btn_size, by + btn_size);
  const bool set_act = (root_mode_ == RootMode::Settings);
  if (set_act) {
    t.fill_round(set_r, 9.0F, p.accent_soft);
  } else if (t.is_hovered(set_r)) {
    t.fill_round(set_r, 9.0F, p.hover);
  }
  draw_quiet_glyph(t, "gear", bx + btn_size * 0.5F, by + btn_size * 0.5F, 15.0F,
                   set_act ? p.accent_deep : p.text_2);
  t.add_hit(set_r, [this]() {
    deactivate_all_inputs();
    root_mode_ =
        (root_mode_ == RootMode::Settings) ? RootMode::Home : RootMode::Settings;
    right_scroll_y_ = 0.0F;
    InvalidateRect(main_hwnd_, nullptr, FALSE);
  });
  bx += btn_size + 6.0F;

  // ⏻ Service toggle button
  const D2D1_RECT_F pwr_r = D2D1::RectF(bx, by, bx + btn_size, by + btn_size);
  if (t.is_hovered(pwr_r)) {
    t.fill_round(pwr_r, 9.0F, p.hover);
  }
  draw_quiet_glyph(t, "power", bx + btn_size * 0.5F, by + btn_size * 0.5F, 15.0F,
                   state_.service_running ? p.success : p.text_3);
  t.add_hit(pwr_r, [this]() {
    controller_.set_service_running(!state_.service_running);
    refresh_now();
  });

  // Right small version label
  const std::string ver =
      state_.update.current_version.empty() ? "v2.0" : state_.update.current_version;
  t.draw_text(ver, D2D1::RectF(bx + btn_size + 8.0F, y, x + w - 14.0F, y + h),
              f_mono_9_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
}

}  // namespace deskmate::windows::studio_ui

#endif
