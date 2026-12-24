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

void draw_cap_micro_button(const RenderTarget& t, float x, float y,
                           std::string_view icon_name, bool active,
                           D2D1_COLOR_F tint, std::function<void()> on_click) {
  const auto& p = *t.theme;
  const D2D1_RECT_F r = D2D1::RectF(x, y, x + 20.0F, y + 20.0F);
  const bool hov = t.is_hovered(r);
  if (active) {
    t.fill_round(r, 5.5F,
                 D2D1::ColorF(tint.r, tint.g, tint.b, hov ? 0.22F : 0.13F));
  } else if (hov) {
    t.fill_round(r, 5.5F, p.hover);
  }
  draw_quiet_glyph(t, icon_name, x + 10.0F, y + 10.0F, 12.0F,
                   active ? tint : p.text_3);
  t.add_hit(r, std::move(on_click));
}

void draw_compact_secondary_button(const RenderTarget& t, const D2D1_RECT_F& r,
                                   const std::string& label,
                                   IDWriteTextFormat* fmt,
                                   std::function<void()> on_click) {
  const auto& p = *t.theme;
  const bool hov = t.is_hovered(r);
  t.fill_round(r, 8.0F, hov ? p.hover : p.card);
  t.stroke_round(r, 8.0F, p.line_2, 1.0F);
  t.draw_text(label, r, fmt, p.text, DWRITE_TEXT_ALIGNMENT_CENTER,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(r, std::move(on_click));
}

}  // namespace

float StudioWindowController::draw_inline_rename_row(const RenderTarget& t,
                                                     float x, float y,
                                                     float w) {
  const float row_h = 44.0F;
  const D2D1_RECT_F box = D2D1::RectF(x, y + 4.0F, x + w, y + row_h - 4.0F);
  rename_input_.draw(t, box, f_ui_12_.Get(), "输入设备名称", false, false);
  return row_h + 4.0F;
}

float StudioWindowController::draw_home_sidebar(const RenderTarget& t, float x,
                                                float y, float w) {
  const auto& p = *t.theme;
  float cur_y = y;

  // Build offline paired list once (shared by collapsed and expanded modes)
  std::vector<const PairedDevice*> offline;
  for (const auto& pd : state_.paired_devices) {
    if (state_.connected_device_ids.count(pd.id) == 0) {
      offline.push_back(&pd);
    }
  }

  // Collapsed sidebar mode (62px): 40x38 rounded-11 tiles covering ALL groups
  if (sidebar_collapsed_) {
    const float tile_w = 40.0F;
    const float tile_h = 38.0F;
    const float bx = x + (w - tile_w) * 0.5F;

    // 1. Local host
    const D2D1_RECT_F host_r = D2D1::RectF(bx, cur_y, bx + tile_w, cur_y + tile_h);
    const bool host_sel = (topo_selected_device_link_id_ == 0);
    if (host_sel) {
      t.fill_round(host_r, 11.0F, p.well_hi);
    } else if (t.is_hovered(host_r)) {
      t.fill_round(host_r, 11.0F, p.hover);
    }
    draw_platform_glyph(t, host_r.left + 10.0F, host_r.top + 9.0F, 20.0F,
                        deskmate::protocol::ClientPlatform::Windows, true, false);
    t.add_hit(host_r, [this]() {
      topo_selected_device_link_id_ = 0;
      InvalidateRect(main_hwnd_, nullptr, FALSE);
    });
    cur_y += tile_h + 6.0F;

    // 2. Online devices
    for (const auto& sv : state_.active_sessions) {
      const D2D1_RECT_F r = D2D1::RectF(bx, cur_y, bx + tile_w, cur_y + tile_h);
      const bool sel = (topo_selected_device_link_id_ == sv.link_id);
      if (sel) {
        t.fill_round(r, 11.0F, p.well_hi);
      } else if (t.is_hovered(r)) {
        t.fill_round(r, 11.0F, p.hover);
      }
      draw_platform_glyph(t, r.left + 10.0F, r.top + 9.0F, 20.0F, sv.platform,
                          true, false);
      t.fill_circle(r.right - 6.5F, r.bottom - 6.5F, 3.5F,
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
      cur_y += tile_h + 6.0F;
    }

    // 3. Pending connect devices
    for (const auto& pd : state_.pending_connect_devices) {
      const D2D1_RECT_F r = D2D1::RectF(bx, cur_y, bx + tile_w, cur_y + tile_h);
      if (t.is_hovered(r)) {
        t.fill_round(r, 11.0F, p.hover);
      }
      draw_platform_glyph(t, r.left + 10.0F, r.top + 9.0F, 20.0F, pd.platform,
                          false, false);
      t.fill_circle(r.right - 6.5F, r.bottom - 6.5F, 3.2F, p.warning);
      const std::string did = pd.id;
      t.add_hit(r, [this, did]() {
        controller_.connect_pending_device(did);
        refresh_now();
      });
      cur_y += tile_h + 6.0F;
    }

    // 4. Offline paired devices
    for (const auto* pd : offline) {
      const D2D1_RECT_F r = D2D1::RectF(bx, cur_y, bx + tile_w, cur_y + tile_h);
      if (t.is_hovered(r)) {
        t.fill_round(r, 11.0F, p.hover);
      }
      draw_platform_glyph(t, r.left + 10.0F, r.top + 9.0F, 20.0F,
                          pd->resolved_platform(), false, true);
      if (!pd->allowed) {
        t.fill_circle(r.right - 6.5F, r.bottom - 6.5F, 3.0F, p.danger);
      }
      const std::string did = pd->id;
      t.add_hit(
          r,
          [this, did]() {
            show_device_context_menu(build_device_menu_state(did, 0),
                                     main_mouse_x_, main_mouse_y_);
          },
          [this, did]() {
            show_device_context_menu(build_device_menu_state(did, 0),
                                     main_mouse_x_, main_mouse_y_);
          });
      cur_y += tile_h + 6.0F;
    }
    return cur_y - y;
  }

  // Expanded sidebar mode (226px): 本机 / 在线 N / 待连接 N / 离线 N
  // 1. 本机
  draw_section_header(t, x + 6.0F, cur_y, w - 12.0F, "本机", f_ui_10_b_.Get());
  cur_y += 20.0F;
  {
    const float row_h = 56.0F;
    const D2D1_RECT_F row = D2D1::RectF(x, cur_y, x + w, cur_y + row_h);
    const bool sel = (topo_selected_device_link_id_ == 0);
    if (sel) {
      t.fill_round(row, 12.0F, p.well_hi);
    } else if (t.is_hovered(row)) {
      t.fill_round(row, 12.0F, p.hover);
    }
    t.add_hit(row, [this]() {
      topo_selected_device_link_id_ = 0;
      InvalidateRect(main_hwnd_, nullptr, FALSE);
    });

    draw_platform_glyph(t, x + 10.0F, cur_y + 18.0F, 20.0F,
                        deskmate::protocol::ClientPlatform::Windows, true, false);
    t.draw_text(state_.host_name,
                D2D1::RectF(x + 36.0F, cur_y + 7.0F, x + w - 36.0F, cur_y + 25.0F),
                f_ui_12_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    t.draw_text("本机",
                D2D1::RectF(x + w - 36.0F, cur_y + 7.0F, x + w - 8.0F, cur_y + 25.0F),
                f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // 3 clickable 20x20 colored capability micro-buttons: Display, Touch, MuteHost
    const float my = cur_y + 29.0F;
    float mx = x + 36.0F;
    draw_cap_micro_button(t, mx, my, "screen", state_.video_enabled,
                          rgb(0x2E7BFF), [this]() {
                            controller_.set_video_enabled(!state_.video_enabled);
                            refresh_now();
                          });
    mx += 24.0F;
    draw_cap_micro_button(t, mx, my, "hand", state_.input_enabled,
                          rgb(0x2FBF71), [this]() {
                            controller_.set_input_enabled(!state_.input_enabled);
                            refresh_now();
                          });
    mx += 24.0F;
    draw_cap_micro_button(
        t, mx, my, state_.audio_mute_host ? "speaker_off" : "audio",
        state_.audio_mute_host, rgb(0xFF7A2F), [this]() {
          controller_.set_audio_mute_host(!state_.audio_mute_host);
          refresh_now();
        });

    cur_y += row_h + 6.0F;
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
      const float row_h = 56.0F;
      const D2D1_RECT_F row = D2D1::RectF(x, cur_y, x + w, cur_y + row_h);
      const bool sel = (topo_selected_device_link_id_ == sv.link_id);
      if (sel) {
        t.fill_round(row, 12.0F, p.well_hi);
      } else if (t.is_hovered(row)) {
        t.fill_round(row, 12.0F, p.hover);
      }

      const std::uint64_t lid = sv.link_id;
      const std::string did = sv.device_id;
      // Register row hit BEFORE micro-buttons so reverse hit-testing lets micro-buttons consume clicks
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

      // Left OS icon
      draw_platform_glyph(t, x + 10.0F, cur_y + 18.0F, 20.0F, sv.platform, true,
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
                  D2D1::RectF(x + w - right_col_w - 6.0F, cur_y + 30.0F,
                              x + w - 8.0F, cur_y + 46.0F),
                  f_mono_9_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

      // Middle: device name + 4 clickable 20x20 colored capability micro-buttons
      t.draw_text(sv.device_name,
                  D2D1::RectF(x + 36.0F, cur_y + 7.0F,
                              x + w - right_col_w - 8.0F, cur_y + 25.0F),
                  f_ui_12_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

      const float my = cur_y + 29.0F;
      float mx = x + 36.0F;
      const bool disp_on = state_.video_enabled && sv.error.empty();
      const bool touch_on = state_.input_enabled;
      const bool audio_on =
          state_.audio_target_device_ids.count(sv.device_id) != 0;
      const bool mic_on = sv.mic_enabled && !sv.mic_muted;

      draw_cap_micro_button(t, mx, my, "screen", disp_on, rgb(0x2E7BFF),
                            [this]() {
                              controller_.set_video_enabled(!state_.video_enabled);
                              refresh_now();
                            });
      mx += 24.0F;
      draw_cap_micro_button(t, mx, my, "hand", touch_on, rgb(0x2FBF71),
                            [this]() {
                              controller_.set_input_enabled(!state_.input_enabled);
                              refresh_now();
                            });
      mx += 24.0F;
      draw_cap_micro_button(t, mx, my, "audio", audio_on, rgb(0xFF7A2F),
                            [this, did, audio_on]() {
                              controller_.set_audio_device_enabled(did, !audio_on);
                              refresh_now();
                            });
      mx += 24.0F;
      draw_cap_micro_button(
          t, mx, my, sv.mic_muted ? "mic_off" : "mic", mic_on, rgb(0x8B5CF6),
          [this, lid]() {
            controller_.toggle_link_mic(lid);
            refresh_now();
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
      const std::string did = pd.id;
      draw_compact_secondary_button(t, btn, "连接", f_ui_10_b_.Get(),
                                    [this, did]() {
                                      controller_.connect_pending_device(did);
                                      refresh_now();
                                    });
      cur_y += row_h + 4.0F;
    }
    cur_y += 6.0F;
  }

  // 4. 离线 N (paired devices not currently active)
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
      const std::string did = pd->id;
      const bool can_reconnect =
          pd->allowed &&
          (state_.manually_disconnected_device_ids.count(pd->id) != 0 ||
           state_.passively_disconnected_device_ids.count(pd->id) != 0 ||
           state_.online_device_ids.count(pd->id) != 0);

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

      draw_platform_glyph(t, x + 10.0F, cur_y + 12.0F, 20.0F,
                          pd->resolved_platform(), false, true);
      const float right_reserve = can_reconnect ? 58.0F : (!pd->allowed ? 28.0F : 10.0F);
      t.draw_text(pd->display_name(),
                  D2D1::RectF(x + 36.0F, cur_y + 5.0F, x + w - right_reserve, cur_y + 23.0F),
                  f_ui_12_.Get(), pd->allowed ? p.text_2 : p.danger,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                  true);
      const std::string sub =
          !pd->allowed ? "已屏蔽 · 右键管理"
                       : SettingsStore::relative_time_text(pd->last_connected_epoch_s);
      t.draw_text(sub,
                  D2D1::RectF(x + 36.0F, cur_y + 22.0F, x + w - right_reserve, cur_y + 38.0F),
                  f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

      if (!pd->allowed) {
        draw_quiet_glyph(t, "nosign", x + w - 16.0F, cur_y + row_h * 0.5F,
                         13.0F, p.danger);
      } else if (can_reconnect) {
        const D2D1_RECT_F btn = D2D1::RectF(x + w - 52.0F, cur_y + 10.0F,
                                            x + w - 6.0F, cur_y + 34.0F);
        draw_compact_secondary_button(t, btn, "连接", f_ui_10_b_.Get(),
                                      [this, did]() {
                                        controller_.reconnect_device(did);
                                        refresh_now();
                                      });
      }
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

  // Title + subtitle
  t.draw_text("局域网无线配对",
              D2D1::RectF(x + 4.0F, cur_y, x + w - 4.0F, cur_y + 22.0F),
              f_ui_14_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  cur_y += 24.0F;
  t.draw_text("同一局域网下扫码或输入 6 位配对码即可建立无线副屏。",
              D2D1::RectF(x + 4.0F, cur_y, x + w - 4.0F, cur_y + 34.0F),
              f_ui_11_.Get(), p.text_2);
  cur_y += 40.0F;

  // Network info card (IP / optional multi-IP switcher / Port / mDNS)
  const bool multi_ip = (state_.lan_local_ips.size() > 1);
  const float pills_h =
      multi_ip ? (static_cast<float>(state_.lan_local_ips.size()) * 26.0F + 6.0F)
               : 0.0F;
  const float info_card_h = 126.0F + pills_h;
  const D2D1_RECT_F info_card = D2D1::RectF(x, cur_y, x + w, cur_y + info_card_h);
  t.fill_round(info_card, 14.0F, p.well);
  t.stroke_round(info_card, 14.0F, p.line, 1.0F);

  const std::string ip_val =
      state_.lan_local_ip.empty() ? "未检测到局域网 IP" : state_.lan_local_ip;
  const std::string port_val = std::to_string(state_.lan_tcp_port);
  const std::string mdns_val =
      state_.lan_mdns_status.empty()
          ? (state_.lan_running ? "mDNS 广播运行中" : "mDNS 未启动")
          : state_.lan_mdns_status;

  float iy = cur_y + 10.0F;
  auto draw_kv = [&](const std::string& k, const std::string& v,
                     IDWriteTextFormat* vfmt, D2D1_COLOR_F vcol) {
    t.draw_text(k, D2D1::RectF(x + 12.0F, iy, x + w - 12.0F, iy + 15.0F),
                f_ui_10_.Get(), p.text_3);
    iy += 15.0F;
    t.draw_text(v, D2D1::RectF(x + 12.0F, iy, x + w - 12.0F, iy + 18.0F),
                vfmt, vcol, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    iy += 22.0F;
  };
  draw_kv("本机 IP", ip_val, f_mono_11_b_.Get(), p.text);
  if (multi_ip) {
    for (const auto& ip : state_.lan_local_ips) {
      const bool selected = (ip == state_.lan_local_ip);
      const D2D1_RECT_F pill = D2D1::RectF(x + 12.0F, iy, x + w - 12.0F, iy + 22.0F);
      const bool hov = t.is_hovered(pill);
      t.fill_round(pill, 7.0F,
                   selected ? p.card : (hov ? p.hover : p.surface));
      t.stroke_round(pill, 7.0F, selected ? p.accent : p.line,
                     selected ? 1.2F : 0.8F);
      const bool is_ts = deskmate::lan::is_cgnat_lan_ipv4(ip);
      const bool is_ll = (ip.rfind("169.254.", 0) == 0);
      const std::string tag = is_ts ? "Tailscale" : (is_ll ? "链路" : "局域网");
      const float tag_w = is_ts ? 56.0F : 42.0F;
      const D2D1_RECT_F tag_r = D2D1::RectF(pill.left + 4.0F, pill.top + 3.0F,
                                            pill.left + 4.0F + tag_w, pill.bottom - 3.0F);
      t.fill_round(tag_r, 4.0F, selected ? p.accent_soft : p.well);
      t.draw_text(tag, tag_r, selected ? f_ui_10_b_.Get() : f_ui_10_.Get(),
                  selected ? p.accent_deep : p.text_3,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      t.draw_text(ip,
                  D2D1::RectF(tag_r.right + 6.0F, pill.top, pill.right - 6.0F,
                              pill.bottom),
                  f_mono_10_.Get(), selected ? p.text : p.text_2,
                  DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      const std::string target_ip = ip;
      t.add_hit(pill, [this, target_ip]() {
        controller_.set_lan_preferred_ip(target_ip);
        refresh_now();
      });
      iy += 26.0F;
    }
    iy += 6.0F;
  }
  draw_kv("监听端口", port_val, f_mono_11_b_.Get(), p.text);
  draw_kv("局域网发现", mdns_val, f_ui_11_.Get(),
          state_.lan_running ? p.success_text : p.text_2);
  cur_y += info_card_h + 12.0F;

  // Separate white card for 6-digit PIN + full-width Secondary "刷新配对码"
  const std::string pin_val =
      state_.lan_pin.empty() ? "------" : state_.lan_pin;
  const D2D1_RECT_F pin_card = D2D1::RectF(x, cur_y, x + w, cur_y + 114.0F);
  t.fill_round(pin_card, 14.0F, p.card);
  t.stroke_round(pin_card, 14.0F, p.line, 1.0F);
  t.draw_text("6 位配对码",
              D2D1::RectF(x + 12.0F, cur_y + 12.0F, x + w - 12.0F, cur_y + 28.0F),
              f_ui_10_b_.Get(), p.text_3);
  t.draw_text(pin_val,
              D2D1::RectF(x + 12.0F, cur_y + 30.0F, x + w - 12.0F, cur_y + 66.0F),
              f_mono_24_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  draw_secondary_button(
      t, x + 12.0F, cur_y + 72.0F, "刷新配对码", f_ui_11_b_.Get(),
      [this]() {
        controller_.refresh_lan_pairing();
        refresh_now();
      },
      w - 24.0F);
  cur_y += 126.0F;

  if (state_.lan_enabled && state_.lan_firewall_public_missing) {
    const float fw_card_h = 92.0F;
    const D2D1_RECT_F fw_card =
        D2D1::RectF(x, cur_y, x + w, cur_y + fw_card_h);
    t.fill_round(fw_card, 14.0F, p.warning_wash);
    t.stroke_round(fw_card, 14.0F, p.line, 1.0F);
    t.draw_text(
        state_.lan_firewall_fixing
            ? "正在放行公用网络防火墙…"
            : "公用网络防火墙尚未放行端口，可能导致 USB 共享网络或扫码连接超时。",
        D2D1::RectF(x + 12.0F, cur_y + 10.0F, x + w - 12.0F, cur_y + 46.0F),
        f_ui_10_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    draw_primary_button(
        t, x + 12.0F, cur_y + 52.0F,
        state_.lan_firewall_fixing ? "放行中…" : "一键放行防火墙",
        f_ui_11_b_.Get(),
        [this]() {
          if (!state_.lan_firewall_fixing) {
            controller_.fix_lan_firewall_async();
            refresh_now();
          }
        },
        w - 24.0F);
    cur_y += fw_card_h + 12.0F;
  }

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

  const float card_w = std::min(368.0F, w - 48.0F);
  const float card_h = std::min(378.0F, h - 36.0F);
  const float cx = x + (w - card_w) * 0.5F;
  const float cy = y + (h - card_h) * 0.5F;
  const D2D1_RECT_F card = D2D1::RectF(cx, cy, cx + card_w, cy + card_h);
  t.fill_round(card, 18.0F, p.card);
  t.stroke_round(card, 18.0F, p.line, 1.0F);

  // Use official signed LAN QR URI only (no incompatible synthetic fallback)
  const std::string& uri = state_.lan_qr_uri;
  if (uri.empty()) {
    cached_qr_uri_.clear();
    cached_qr_matrix_ = {};
  } else if (uri != cached_qr_uri_) {
    cached_qr_uri_ = uri;
    encode_qr_code(uri, &cached_qr_matrix_);
  }

  const float pad = 28.0F;
  const float qr_size = std::min(196.0F, card_h - 150.0F);
  const D2D1_RECT_F qr_rect =
      D2D1::RectF(cx + (card_w - qr_size) * 0.5F, cy + pad,
                  cx + (card_w + qr_size) * 0.5F, cy + pad + qr_size);
  if (cached_qr_matrix_.size > 0 && !uri.empty()) {
    draw_qr_code(t, cached_qr_matrix_, qr_rect);
  } else {
    t.fill_round(qr_rect, 16.0F, p.well);
    t.draw_text(state_.lan_enabled ? "局域网服务启动中…" : "局域网服务未开启",
                qr_rect, f_ui_11_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }

  float ty = qr_rect.bottom + 18.0F;
  t.draw_text("使用平板端「桌伴副屏」扫描二维码",
              D2D1::RectF(cx + pad, ty, cx + card_w - pad, ty + 22.0F),
              f_ui_12_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_CENTER,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  ty += 24.0F;

  const std::string host_addr =
      (state_.lan_local_ip.empty() ? std::string("127.0.0.1")
                                   : state_.lan_local_ip) +
      ":" + std::to_string(state_.lan_tcp_port) +
      " · 接入 USB 数据线时自动切换有线直连";
  t.draw_text(host_addr,
              D2D1::RectF(cx + 16.0F, ty, cx + card_w - 16.0F, ty + 20.0F),
              f_ui_11_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_CENTER,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

  // Bottom 2 buttons: "复制配对码" (Primary inv) + "复制配对链接" (Secondary)
  const float btn_y = ty + 28.0F;
  const float btn_gap = 10.0F;
  const float btn_w = (card_w - pad * 2.0F - btn_gap) * 0.5F;
  draw_primary_button(
      t, cx + pad, btn_y, copied_lan_pin_feedback_ ? "已复制" : "复制配对码",
      f_ui_11_b_.Get(),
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
  draw_secondary_button(
      t, cx + pad + btn_w + btn_gap, btn_y,
      copied_lan_uri_feedback_ ? "已复制" : "复制配对链接", f_ui_11_.Get(),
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

  return h;
}

float StudioWindowController::draw_settings_sidebar(const RenderTarget& t,
                                                    float x, float y, float w) {
  const auto& p = *t.theme;
  float cur_y = y;

  const std::string query = settings_search_input_.utf8_text();
  const auto matched = filter_settings_sections(query);
  const auto& all = settings_sections();

  for (const auto& sec : all) {
    const bool is_matched =
        query.empty() ||
        std::find(matched.begin(), matched.end(), sec.id) != matched.end();
    const bool active = (settings_section_ == sec.id);
    const float row_h = 34.0F;
    const D2D1_RECT_F row = D2D1::RectF(x, cur_y, x + w, cur_y + row_h);
    if (active) {
      t.fill_round(row, 10.0F, p.well);
    } else if (t.is_hovered(row)) {
      t.fill_round(row, 10.0F, p.hover);
    }

    const float alpha = is_matched ? 1.0F : 0.36F;
    D2D1_COLOR_F icon_col = active ? p.text : p.text_2;
    D2D1_COLOR_F text_col = active ? p.text : p.text_2;
    icon_col.a *= alpha;
    text_col.a *= alpha;

    draw_quiet_glyph(t, sec.icon_name, x + 18.0F, cur_y + row_h * 0.5F, 15.0F,
                     icon_col);
    t.draw_text(sec.title_zh,
                D2D1::RectF(x + 34.0F, cur_y, x + w - 10.0F, cur_y + row_h),
                active ? f_ui_12_b_.Get() : f_ui_12_.Get(), text_col,
                DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const SettingsSectionId target_id = sec.id;
    t.add_hit(row, [this, target_id, is_matched]() {
      if (!is_matched) {
        settings_search_input_.text.clear();
        settings_search_input_.caret = 0;
        settings_search_input_.sel_anchor = 0;
      }
      scroll_to_settings_section(target_id);
    });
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
  const float btn_size = 30.0F;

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

    // ⚙ Settings (smooth SVG)
    const D2D1_RECT_F set_r = D2D1::RectF(bx, by, bx + btn_size, by + btn_size);
    if (t.is_hovered(set_r)) t.fill_round(set_r, 9.0F, p.hover);
    draw_quiet_glyph(t, "settings", bx + btn_size * 0.5F, by + btn_size * 0.5F, 15.0F, p.text_2);
    t.add_hit(set_r, [this]() {
      deactivate_all_inputs();
      root_mode_ = RootMode::Settings;
      InvalidateRect(main_hwnd_, nullptr, FALSE);
    });
    by += btn_size + 6.0F;

    // ⏻ Power
    const D2D1_RECT_F pwr_r = D2D1::RectF(bx, by, bx + btn_size, by + btn_size);
    if (state_.service_running) {
      t.fill_round(pwr_r, 9.0F, p.positive_wash);
    } else if (t.is_hovered(pwr_r)) {
      t.fill_round(pwr_r, 9.0F, p.hover);
    }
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

  // ⚙ Settings button (smooth SVG)
  const D2D1_RECT_F set_r = D2D1::RectF(bx, by, bx + btn_size, by + btn_size);
  const bool set_act = (root_mode_ == RootMode::Settings);
  if (set_act) {
    t.fill_round(set_r, 9.0F, p.accent_soft);
  } else if (t.is_hovered(set_r)) {
    t.fill_round(set_r, 9.0F, p.hover);
  }
  draw_quiet_glyph(t, "settings", bx + btn_size * 0.5F, by + btn_size * 0.5F, 15.0F,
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
  if (state_.service_running) {
    t.fill_round(pwr_r, 9.0F, p.positive_wash);
  } else if (t.is_hovered(pwr_r)) {
    t.fill_round(pwr_r, 9.0F, p.hover);
  }
  draw_quiet_glyph(t, "power", bx + btn_size * 0.5F, by + btn_size * 0.5F, 15.0F,
                   state_.service_running ? p.success : p.text_3);
  t.add_hit(pwr_r, [this]() {
    controller_.set_service_running(!state_.service_running);
    refresh_now();
  });

  // Right small version label with "v" prefix
  std::string ver = state_.update.current_version.empty()
                        ? std::string("2.0")
                        : state_.update.current_version;
  if (ver.empty() || (ver[0] != 'v' && ver[0] != 'V')) {
    ver.insert(ver.begin(), 'v');
  }
  t.draw_text(ver, D2D1::RectF(bx + btn_size + 8.0F, y, x + w - 14.0F, y + h),
              f_mono_9_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
}

}  // namespace deskmate::windows::studio_ui

#endif
