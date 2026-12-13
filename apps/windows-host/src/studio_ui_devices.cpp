#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

void StudioWindowController::open_device_dropdown(const DeviceMenuState& menu) {
  if (open_device_menu_.has_value() && open_device_menu_->key == menu.key) {
    close_device_dropdown();
    return;
  }
  open_device_menu_ = menu;
  InvalidateRect(main_hwnd_, nullptr, FALSE);
}

void StudioWindowController::close_device_dropdown() {
  if (!open_device_menu_.has_value()) {
    return;
  }
  open_device_menu_.reset();
  open_menu_panel_rect_ = D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F);
  InvalidateRect(main_hwnd_, nullptr, FALSE);
}

void StudioWindowController::begin_rename(const std::string& id,
                                          const std::string& initial) {
  close_device_dropdown();
  renaming_device_id_ = id;
  if (rename_edit_ == nullptr) {
    rename_edit_ = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", utf8_to_wide(initial).c_str(),
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 100, 24, main_hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kEditRenameId)),
        GetModuleHandleW(nullptr), nullptr);
    HFONT font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH, L"Microsoft YaHei UI");
    if (font != nullptr) {
      SendMessageW(rename_edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font),
                   TRUE);
    }
  } else {
    SetWindowTextW(rename_edit_, utf8_to_wide(initial).c_str());
    ShowWindow(rename_edit_, SW_SHOW);
  }
  SetFocus(rename_edit_);
  SendMessageW(rename_edit_, EM_SETSEL, 0, -1);
  InvalidateRect(main_hwnd_, nullptr, FALSE);
}

void StudioWindowController::commit_rename() {
  if (renaming_device_id_.empty() || rename_edit_ == nullptr) {
    return;
  }
  wchar_t buf[256]{};
  GetWindowTextW(rename_edit_, buf, 256);
  controller_.rename_device(renaming_device_id_, wide_to_utf8(buf));
  cancel_rename();
  refresh_now();
}

void StudioWindowController::cancel_rename() {
  renaming_device_id_.clear();
  if (rename_edit_ != nullptr) {
    ShowWindow(rename_edit_, SW_HIDE);
  }
  InvalidateRect(main_hwnd_, nullptr, FALSE);
}

float StudioWindowController::draw_inline_rename_row(const RenderTarget& t,
                                                     float x, float y,
                                                     float w) {
  const float row_h = 34.0F;
  rename_box_rect_ =
      D2D1::RectF(x + 10.0F, y + 3.0F, x + w - 108.0F, y + 29.0F);
  rename_box_valid_ = true;
  draw_primary_button(t, x + w - 100.0F, y + 1.0F, "保存", f_ui_10_b_.Get(),
                      [this] { commit_rename(); }, 44.0F);
  draw_secondary_button(t, x + w - 52.0F, y + 2.0F, "取消", f_ui_10_.Get(),
                        [this] { cancel_rename(); }, 44.0F);
  return y + row_h + 4.0F;
}

float StudioWindowController::draw_home_sidebar(const RenderTarget& t, float x,
                                                float y, float w) {
  const ThemePalette& p = *t.theme;
  const float pad_x = 10.0F;
  const float row_x = x + pad_x;
  const float row_w = w - pad_x * 2.0F;

  // 1. 本机 (Local Windows Host)
  t.draw_text("本机", D2D1::RectF(row_x + 8.0F, y, row_x + row_w, y + 18.0F),
              f_ui_11_.Get(), p.ink_muted);
  y += 22.0F;

  {
    const float rh = 56.0F;
    const D2D1_RECT_F row_r = D2D1::RectF(row_x, y, row_x + row_w, y + rh);
    const bool selected = (topo_selected_device_link_id_ == 0);
    if (selected) {
      t.fill_round(row_r, 12.0F, p.subtle);
    } else if (t.is_hovered(row_r)) {
      t.fill_round(row_r, 12.0F, p.row_hover);
    }

    draw_platform_glyph(t, row_x + 12.0F, y + 17.0F, 22.0F,
                        deskmate::protocol::ClientPlatform::Windows, true,
                        false);

    t.draw_text(state_.host_name.empty() ? "Windows" : state_.host_name,
                D2D1::RectF(row_x + 44.0F, y + 9.0F, row_x + row_w - 10.0F,
                            y + 27.0F),
                f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

    // Quick status icons underneath host name: video, touch, host audio mute
    const float icon_y = y + 39.0F;
    const D2D1_COLOR_F muted_dim =
        D2D1::ColorF(p.ink_muted.r, p.ink_muted.g, p.ink_muted.b, 0.55F);
    const D2D1_RECT_F vid_r =
        D2D1::RectF(row_x + 42.0F, icon_y - 10.0F, row_x + 64.0F, icon_y + 10.0F);
    draw_quiet_glyph(t, "video", (vid_r.left + vid_r.right) * 0.5F, icon_y,
                     13.0F,
                     state_.video_enabled ? p.ink_secondary : muted_dim);
    t.add_hit(vid_r, [this] {
      controller_.set_video_enabled(!state_.video_enabled);
      refresh_now();
    });

    const D2D1_RECT_F tch_r =
        D2D1::RectF(row_x + 68.0F, icon_y - 10.0F, row_x + 90.0F, icon_y + 10.0F);
    draw_quiet_glyph(t, "touch", (tch_r.left + tch_r.right) * 0.5F, icon_y,
                     13.0F,
                     state_.input_enabled ? p.ink_secondary : muted_dim);
    t.add_hit(tch_r, [this] {
      controller_.set_input_enabled(!state_.input_enabled);
      refresh_now();
    });

    const bool host_muted = state_.audio_mute_host && state_.audio_active;
    const D2D1_RECT_F aud_r =
        D2D1::RectF(row_x + 94.0F, icon_y - 10.0F, row_x + 116.0F, icon_y + 10.0F);
    const D2D1_COLOR_F aud_col =
        host_muted ? muted_dim
                   : (state_.audio_mute_host ? p.warning : p.ink_secondary);
    draw_quiet_glyph(t, state_.audio_mute_host ? "audio-off" : "audio",
                     (aud_r.left + aud_r.right) * 0.5F, icon_y, 13.0F,
                     aud_col);
    t.add_hit(aud_r, [this] {
      controller_.set_audio_mute_host(!state_.audio_mute_host);
      refresh_now();
    });

    // Clicking the rest of the host row selects local host displays in topology
    t.add_hit(D2D1::RectF(row_r.left, row_r.top, row_r.right, y + 29.0F),
              [this] {
                topo_selected_device_link_id_ = 0;
                for (const auto& d : state_.topology_displays) {
                  if (!d.is_deskmate_virtual && d.is_primary) {
                    topo_selected_display_id_ = d.id;
                    break;
                  }
                }
                InvalidateRect(main_hwnd_, nullptr, FALSE);
              });
    t.add_hit(D2D1::RectF(row_x + 118.0F, y + 29.0F, row_r.right, row_r.bottom),
              [this] {
                topo_selected_device_link_id_ = 0;
                for (const auto& d : state_.topology_displays) {
                  if (!d.is_deskmate_virtual && d.is_primary) {
                    topo_selected_display_id_ = d.id;
                    break;
                  }
                }
                InvalidateRect(main_hwnd_, nullptr, FALSE);
              });

    y += rh + 18.0F;
  }

  // 2. 在线 N (Online Client Sessions)
  if (!state_.active_sessions.empty()) {
    t.draw_text("在线  " + std::to_string(state_.active_sessions.size()),
                D2D1::RectF(row_x + 8.0F, y, row_x + row_w, y + 18.0F),
                f_ui_11_.Get(), p.ink_muted);
    y += 22.0F;

    for (const auto& s : state_.active_sessions) {
      const float rh = 56.0F;
      const D2D1_RECT_F row_r = D2D1::RectF(row_x, y, row_x + row_w, y + rh);
      const bool selected = (topo_selected_device_link_id_ == s.link_id);
      const bool audio_on =
          !s.device_id.empty() &&
          state_.audio_target_device_ids.count(s.device_id) != 0;
      const PairedDevice* paired = nullptr;
      for (const auto& pd : state_.paired_devices) {
        if (pd.id == s.device_id) {
          paired = &pd;
          break;
        }
      }

      if (selected) {
        t.fill_round(row_r, 12.0F, p.subtle);
      } else if (t.is_hovered(row_r)) {
        t.fill_round(row_r, 12.0F, p.row_hover);
      }

      draw_platform_glyph(t, row_x + 12.0F, y + 17.0F, 22.0F, s.platform,
                          s.streaming || selected, false);

      const float right_reserve = 36.0F;
      t.draw_text(s.device_name,
                  D2D1::RectF(row_x + 44.0F, y + 9.0F,
                              row_x + row_w - right_reserve, y + 27.0F),
                  f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

      // Speaker icon toggle under device name
      const float icon_y = y + 39.0F;
      const D2D1_RECT_F spk_r = D2D1::RectF(row_x + 42.0F, icon_y - 10.0F,
                                            row_x + 64.0F, icon_y + 10.0F);
      draw_quiet_glyph(t, audio_on ? "audio" : "audio-off",
                       (spk_r.left + spk_r.right) * 0.5F, icon_y, 13.0F,
                       audio_on ? p.accent : p.ink_muted);
      if (!s.device_id.empty()) {
        t.add_hit(spk_r, [this, dev_id = s.device_id, next = !audio_on] {
          controller_.set_audio_device_enabled(dev_id, next);
          refresh_now();
        });
      }

      // Virtual microphone toggle + live RMS meter under device name
      const D2D1_RECT_F mic_r = D2D1::RectF(row_x + 66.0F, icon_y - 10.0F,
                                            row_x + 86.0F, icon_y + 10.0F);
      const float mcx = (mic_r.left + mic_r.right) * 0.5F;
      const D2D1_COLOR_F mic_col =
          s.mic_enabled ? (s.mic_muted ? p.warning : p.positive) : p.ink_muted;
      t.fill_round(D2D1::RectF(mcx - 2.3F, icon_y - 5.2F, mcx + 2.3F, icon_y + 1.2F),
                   2.3F, mic_col);
      t.stroke_round(D2D1::RectF(mcx - 4.2F, icon_y - 2.0F, mcx + 4.2F, icon_y + 3.2F),
                     4.0F, mic_col, 1.2F);
      t.line(mcx, icon_y + 3.2F, mcx, icon_y + 5.6F, mic_col, 1.2F);
      t.line(mcx - 2.6F, icon_y + 5.6F, mcx + 2.6F, icon_y + 5.6F, mic_col, 1.2F);
      if (s.mic_enabled && s.mic_muted) {
        t.line(mcx - 5.0F, icon_y - 4.5F, mcx + 5.0F, icon_y + 4.5F, p.warning, 1.3F);
      }
      t.add_hit(mic_r, [this, lid = s.link_id] {
        controller_.toggle_link_mic(lid);
        refresh_now();
      });

      float mic_right = mic_r.right;
      if (s.mic_enabled && !s.mic_muted) {
        const float lvl = std::clamp(s.mic_rms_level * 4.0F, 0.08F, 1.0F);
        const float bx0 = mic_right + 2.0F;
        const float scales[3] = {0.65F, 1.0F, 0.78F};
        for (int bi = 0; bi < 3; ++bi) {
          const float bh = std::max(2.0F, 9.0F * std::clamp(lvl * scales[bi], 0.12F, 1.0F));
          const float bx = bx0 + static_cast<float>(bi) * 3.5F;
          t.fill_round(D2D1::RectF(bx, icon_y + 4.5F - bh, bx + 2.2F, icon_y + 4.5F),
                       1.0F, p.positive);
        }
        mic_right = bx0 + 11.0F;
      }

      float sub_x = mic_right + 5.0F;
      if (s.streaming && s.live_fps > 0) {
        const std::string fps_txt = std::to_string(s.live_fps) + " fps";
        const float fps_w =
            std::ceil(res_.measure(fps_txt, f_mono_9_.Get()).width) + 2.0F;
        t.fill_circle(sub_x + 3.0F, icon_y, 2.7F, p.positive);
        t.draw_text(fps_txt,
                    D2D1::RectF(sub_x + 9.0F, y + 30.0F,
                                sub_x + 9.0F + fps_w, y + 48.0F),
                    f_mono_9_.Get(), p.ink_secondary,
                    DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        sub_x += 16.0F + fps_w;
      }

      const std::string sub_txt =
          (s.work_mode == deskmate::protocol::WorkMode::DrawingTablet &&
           s.state == "streaming")
              ? std::string("数位板")
              : (s.streaming
                     ? (s.work_mode == deskmate::protocol::WorkMode::MirrorDisplay
                            ? std::string("镜像主屏")
                            : display_position_short_label(s.position))
                     : s.badge);
      t.draw_text(sub_txt,
                  D2D1::RectF(sub_x, y + 30.0F, row_x + row_w - right_reserve,
                              y + 48.0F),
                  f_ui_10_.Get(), s.streaming ? p.ink_muted : p.warning,
                  DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

      // Custom ellipsis button (NO down arrow!)
      const D2D1_RECT_F menu_r = D2D1::RectF(row_x + row_w - 30.0F, y + 16.0F,
                                             row_x + row_w - 6.0F, y + 40.0F);
      const std::string mkey = "link:" + std::to_string(s.link_id);
      const bool mopen =
          open_device_menu_.has_value() && open_device_menu_->key == mkey;
      if (mopen || t.is_hovered(menu_r)) {
        t.fill_round(menu_r, 6.0F, p.hover);
      }
      draw_quiet_glyph(t, "more", (menu_r.left + menu_r.right) * 0.5F,
                       (menu_r.top + menu_r.bottom) * 0.5F, 14.0F,
                       (mopen || t.is_hovered(menu_r)) ? p.ink : p.ink_muted);

      DeviceMenuState mstate;
      mstate.key = mkey;
      mstate.device_id = s.device_id;
      mstate.display_name = s.device_name;
      mstate.allowed = paired != nullptr ? paired->allowed : true;
      mstate.manual_connect_only =
          paired != nullptr ? paired->manual_connect_only : false;
      mstate.preferred_position =
          (paired != nullptr && paired->preferred_position.has_value())
              ? paired->preferred_position
              : std::optional<DisplayPosition>(s.position);
      mstate.work_mode = s.work_mode;
      mstate.scale_preset = s.scale_preset;
      mstate.scale_percent = s.scale_percent;
      mstate.current_dpi_scale_percent = s.current_dpi_scale_percent;
      mstate.available_dpi_scale_percents = s.available_dpi_scale_percents;
      mstate.mirror_source_device_name = s.mirror_source_device_name;
      mstate.quality_preset = s.quality_preset;
      mstate.max_bitrate_mbps = s.max_bitrate_mbps;
      mstate.active_link_id = s.link_id;
      mstate.can_reconnect = false;
      mstate.anchor_rect = menu_r;
      t.add_hit(menu_r, [this, mstate] { open_device_dropdown(mstate); });

      // Clicking row body selects session & highlights its topology display
      auto select_session = [this, lid = s.link_id] {
        topo_selected_device_link_id_ = lid;
        for (const auto& d : state_.topology_displays) {
          if (d.link_id == lid) {
            topo_selected_display_id_ = d.id;
            break;
          }
        }
        controller_.select_link(lid);
        refresh_now();
      };
      t.add_hit(D2D1::RectF(row_r.left, row_r.top, menu_r.left - 2.0F, y + 29.0F),
                select_session);
      t.add_hit(D2D1::RectF(mic_right + 2.0F, y + 29.0F, menu_r.left - 2.0F,
                            row_r.bottom),
                select_session);

      y += rh + 4.0F;
      if (!s.device_id.empty() && renaming_device_id_ == s.device_id) {
        y = draw_inline_rename_row(t, row_x, y, row_w);
      }
    }
    y += 14.0F;
  }

  // 2.5 待连接设备 N (Pending USB Devices awaiting manual connect)
  std::set<std::string> pending_device_ids;
  if (!state_.pending_connect_devices.empty()) {
    t.draw_text(
        "待连接设备  " + std::to_string(state_.pending_connect_devices.size()),
        D2D1::RectF(row_x + 8.0F, y, row_x + row_w, y + 18.0F),
        f_ui_11_.Get(), p.ink_muted);
    y += 22.0F;

    for (const auto& pdev : state_.pending_connect_devices) {
      pending_device_ids.insert(pdev.id);
      const float rh = 52.0F;
      const D2D1_RECT_F row_r = D2D1::RectF(row_x, y, row_x + row_w, y + rh);
      if (t.is_hovered(row_r)) {
        t.fill_round(row_r, 12.0F, p.row_hover);
      }

      draw_platform_glyph(t, row_x + 12.0F, y + 15.0F, 22.0F, pdev.platform,
                          false, false);

      const float btn_w = 50.0F;
      const float right_reserve = btn_w + 14.0F;
      t.draw_text(pdev.name,
                  D2D1::RectF(row_x + 44.0F, y + 8.0F,
                              row_x + row_w - right_reserve, y + 26.0F),
                  f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      const std::string psub = pdev.manual_only
                                   ? "已设为仅手动连接"
                                   : "已插入 · 充电/传输中";
      t.draw_text(psub,
                  D2D1::RectF(row_x + 44.0F, y + 27.0F,
                              row_x + row_w - right_reserve, y + 44.0F),
                  f_ui_10_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

      draw_primary_button(t, row_x + row_w - btn_w - 6.0F, y + 12.0F, "连接",
                          f_ui_10_b_.Get(),
                          [this, id = pdev.id] {
                            controller_.connect_pending_device(id);
                            refresh_now();
                          },
                          btn_w);
      y += rh + 4.0F;
    }
    y += 14.0F;
  }

  // 3. 离线 N (Offline Paired Devices)
  std::vector<const PairedDevice*> offline_devices;
  for (const auto& dev : state_.paired_devices) {
    if (state_.connected_device_ids.count(dev.id) == 0 &&
        pending_device_ids.count(dev.id) == 0) {
      offline_devices.push_back(&dev);
    }
  }
  if (!offline_devices.empty()) {
    t.draw_text("离线  " + std::to_string(offline_devices.size()),
                D2D1::RectF(row_x + 8.0F, y, row_x + row_w, y + 18.0F),
                f_ui_11_.Get(), p.ink_muted);
    y += 22.0F;

    for (const auto* dev_ptr : offline_devices) {
      const PairedDevice& dev = *dev_ptr;
      const bool is_manual =
          state_.manually_disconnected_device_ids.count(dev.id) != 0;
      const bool is_passive =
          state_.passively_disconnected_device_ids.count(dev.id) != 0;
      const bool is_online =
          state_.online_device_ids.count(dev.id) != 0 || is_manual || is_passive;
      const bool can_reconnect =
          state_.service_running && dev.allowed && is_online;

      std::string subtitle;
      if (!dev.allowed) {
        subtitle = "已禁止连接";
      } else if (is_manual) {
        subtitle = "已手动断开";
      } else if (is_passive) {
        subtitle = "连接已断开";
      } else if (is_online) {
        subtitle = "USB 已接入";
      } else {
        subtitle =
            "上次在线 " +
            SettingsStore::relative_time_text(dev.last_connected_epoch_s);
      }

      const float rh = 52.0F;
      const D2D1_RECT_F row_r = D2D1::RectF(row_x, y, row_x + row_w, y + rh);
      if (t.is_hovered(row_r)) {
        t.fill_round(row_r, 12.0F, p.row_hover);
      }

      draw_platform_glyph(t, row_x + 12.0F, y + 15.0F, 22.0F,
                          dev.resolved_platform(), false, true);

      const float right_reserve = can_reconnect ? 64.0F : 36.0F;
      t.draw_text(dev.display_name(),
                  D2D1::RectF(row_x + 44.0F, y + 8.0F,
                              row_x + row_w - right_reserve, y + 26.0F),
                  f_ui_12_.Get(), p.ink_secondary,
                  DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      t.draw_text(subtitle,
                  D2D1::RectF(row_x + 44.0F, y + 27.0F,
                              row_x + row_w - right_reserve, y + 44.0F),
                  f_ui_10_.Get(), !dev.allowed ? p.warning : p.ink_muted,
                  DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

      if (can_reconnect) {
        const D2D1_RECT_F rec_r =
            D2D1::RectF(row_x + row_w - 58.0F, y + 14.0F,
                        row_x + row_w - 34.0F, y + 38.0F);
        t.fill_round(rec_r, 6.0F, t.is_hovered(rec_r) ? p.accent_border
                                                      : p.accent_soft);
        draw_quiet_glyph(t, "reconnect", (rec_r.left + rec_r.right) * 0.5F,
                         (rec_r.top + rec_r.bottom) * 0.5F, 13.0F, p.accent);
        t.add_hit(rec_r, [this, id = dev.id] {
          controller_.reconnect_device(id);
          refresh_now();
        });
      }

      // Custom ellipsis button (NO down arrow!)
      const D2D1_RECT_F menu_r = D2D1::RectF(row_x + row_w - 30.0F, y + 14.0F,
                                             row_x + row_w - 6.0F, y + 38.0F);
      const std::string mkey = "dev:" + dev.id;
      const bool mopen =
          open_device_menu_.has_value() && open_device_menu_->key == mkey;
      if (mopen || t.is_hovered(menu_r)) {
        t.fill_round(menu_r, 6.0F, p.hover);
      }
      draw_quiet_glyph(t, "more", (menu_r.left + menu_r.right) * 0.5F,
                       (menu_r.top + menu_r.bottom) * 0.5F, 14.0F,
                       (mopen || t.is_hovered(menu_r)) ? p.ink : p.ink_muted);

      DeviceMenuState mstate;
      mstate.key = mkey;
      mstate.device_id = dev.id;
      mstate.display_name = dev.display_name();
      mstate.allowed = dev.allowed;
      mstate.manual_connect_only = dev.manual_connect_only;
      mstate.preferred_position = dev.preferred_position;
      mstate.active_link_id = 0;
      mstate.can_reconnect = can_reconnect;
      mstate.anchor_rect = menu_r;
      t.add_hit(menu_r, [this, mstate] { open_device_dropdown(mstate); });

      y += rh + 4.0F;
      if (renaming_device_id_ == dev.id) {
        y = draw_inline_rename_row(t, row_x, y, row_w);
      }
    }
  } else if (state_.active_sessions.empty() &&
             state_.pending_connect_devices.empty()) {
    t.draw_text("等待设备连接",
                D2D1::RectF(row_x + 8.0F, y, row_x + row_w - 8.0F, y + 20.0F),
                f_ui_12_b_.Get(), p.ink_secondary);
    t.draw_text("打开设备上的桌伴副屏，再接上 USB 数据线。",
                D2D1::RectF(row_x + 8.0F, y + 22.0F, row_x + row_w - 8.0F,
                            y + 56.0F),
                f_ui_10_.Get(), p.ink_muted);
    y += 62.0F;
  }

  return y + 12.0F;
}

void StudioWindowController::draw_sidebar_footer(const RenderTarget& t, float x,
                                                 float y, float w, float h) {
  const ThemePalette& p = *t.theme;
  t.fill_rect(D2D1::RectF(x, y, x + w, y + h), p.shell);

  const float btn_sz = 28.0F;
  const float btn_y = y + (h - btn_sz) * 0.5F;
  const float gap = 6.0F;

  // Order: 1. Refresh, 2. Settings, 3. Power (exact match to finalized macOS layout)
  const D2D1_RECT_F ref_r =
      D2D1::RectF(x + 12.0F, btn_y, x + 12.0F + btn_sz, btn_y + btn_sz);
  if (t.is_hovered(ref_r)) {
    t.fill_round(ref_r, 8.0F, p.row_hover);
  }
  draw_quiet_glyph(t, "refresh", (ref_r.left + ref_r.right) * 0.5F,
                   (ref_r.top + ref_r.bottom) * 0.5F, 14.0F,
                   t.is_hovered(ref_r) ? p.ink : p.ink_secondary);
  t.add_hit(ref_r, [this] {
    close_device_dropdown();
    controller_.refresh_devices();
    controller_.refresh_displays();
    refresh_now();
  });

  const bool in_settings = (root_mode_ == RootMode::Settings);
  const D2D1_RECT_F set_r =
      D2D1::RectF(ref_r.right + gap, btn_y, ref_r.right + gap + btn_sz,
                  btn_y + btn_sz);
  if (in_settings) {
    t.fill_round(set_r, 8.0F, p.accent_soft);
  } else if (t.is_hovered(set_r)) {
    t.fill_round(set_r, 8.0F, p.row_hover);
  }
  draw_quiet_glyph(t, "settings", (set_r.left + set_r.right) * 0.5F,
                   (set_r.top + set_r.bottom) * 0.5F, 15.0F,
                   in_settings ? p.accent : (t.is_hovered(set_r) ? p.ink : p.ink_secondary));
  t.add_hit(set_r, [this, in_settings] {
    close_device_dropdown();
    cancel_rename();
    cancel_mirror_edit();
    reset_topology_interaction();
    root_mode_ = in_settings ? RootMode::Home : RootMode::Settings;
    sidebar_scroll_y_ = 0.0F;
    right_scroll_y_ = 0.0F;
    InvalidateRect(main_hwnd_, nullptr, FALSE);
  });

  const D2D1_RECT_F pwr_r =
      D2D1::RectF(set_r.right + gap, btn_y, set_r.right + gap + btn_sz,
                  btn_y + btn_sz);
  if (state_.service_running) {
    t.fill_round(pwr_r, 8.0F, p.positive_wash);
  } else if (t.is_hovered(pwr_r)) {
    t.fill_round(pwr_r, 8.0F, p.row_hover);
  }
  draw_quiet_glyph(t, "power", (pwr_r.left + pwr_r.right) * 0.5F,
                   (pwr_r.top + pwr_r.bottom) * 0.5F, 15.0F,
                   state_.service_running ? p.positive : p.ink_muted);
  t.add_hit(pwr_r, [this] {
    close_device_dropdown();
    controller_.set_service_running(!state_.service_running);
    refresh_now();
  });

  t.draw_text("v" + state_.update.current_version,
              D2D1::RectF(pwr_r.right + 8.0F, y, x + w - 14.0F, y + h),
              f_mono_10_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_TRAILING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
}

void StudioWindowController::draw_device_dropdown_overlay(const RenderTarget& t,
                                                          float win_w,
                                                          float win_h) {
  if (!open_device_menu_.has_value()) {
    return;
  }
  const ThemePalette& p = *t.theme;
  const DeviceMenuState m = *open_device_menu_;
  const bool is_online = (m.active_link_id != 0);
  const bool has_id = !m.device_id.empty();
  const bool is_mirror =
      m.work_mode == deskmate::protocol::WorkMode::MirrorDisplay;
  const bool is_tablet =
      m.work_mode == deskmate::protocol::WorkMode::DrawingTablet;
  const bool show_mirror_sources =
      is_online && (is_mirror || is_tablet) && state_.physical_displays.size() >= 2;

  const float panel_w = 228.0F;
  float est_h = 12.0F;
  if (is_online) {
    est_h += 54.0F + 9.0F;  // work mode pills + div
    if (is_mirror || is_tablet) {
      if (show_mirror_sources) {
        est_h += 20.0F +
                 30.0F * static_cast<float>(state_.physical_displays.size()) +
                 9.0F;
      }
      if (is_tablet) {
        est_h += 22.0F + 9.0F;  // Windows Ink note + div
      }
    } else {
      est_h += 54.0F + 9.0F;  // pos pills + div
      est_h += 88.0F + 9.0F;  // Native Windows DPI scale grid + div
    }
    est_h += 24.0F + 9.0F;  // read-only quality badge + div
    est_h += 30.0F;         // disconnect
    if (has_id) est_h += 9.0F;
  } else {
    if (m.can_reconnect) est_h += 30.0F + 9.0F;
    if (has_id) est_h += 54.0F + 9.0F;
  }
  if (has_id) {
    est_h += 30.0F * 4.0F;  // manual_only + allow + rename + copy
    if (!is_online) est_h += 9.0F + 30.0F;  // div + remove
  }

  float px = m.anchor_rect.right - panel_w;
  if (px < 10.0F) px = 10.0F;
  if (px + panel_w > win_w - 10.0F) px = win_w - 10.0F - panel_w;
  float py = m.anchor_rect.bottom + 4.0F;
  if (py + est_h > win_h - 10.0F) {
    py = std::max(10.0F, m.anchor_rect.top - est_h - 4.0F);
  }

  const D2D1_RECT_F panel = D2D1::RectF(px, py, px + panel_w, py + est_h);
  open_menu_panel_rect_ = panel;

  // Soft drop shadow
  t.fill_round(D2D1::RectF(panel.left + 1.0F, panel.top + 4.0F,
                           panel.right + 1.0F, panel.bottom + 5.0F),
               12.0F, D2D1::ColorF(0.0F, 0.0F, 0.0F, p.dark ? 0.38F : 0.10F));
  t.fill_round(panel, 12.0F, p.surface);
  t.stroke_round(panel, 12.0F, p.hairline, 1.0F);

  float cy = py + 6.0F;
  const float ix = px + 6.0F;
  const float iw = panel_w - 12.0F;

  auto draw_divider = [&]() {
    t.line(ix + 6.0F, cy + 4.0F, ix + iw - 6.0F, cy + 4.0F, p.soft_hairline,
           1.0F);
    cy += 9.0F;
  };

  auto draw_pos_pills = [&](const char* title, bool include_auto,
                            std::optional<DisplayPosition> cur,
                            std::function<void(std::optional<DisplayPosition>)>
                                on_pick) {
    t.draw_text(title, D2D1::RectF(ix + 6.0F, cy, ix + iw, cy + 16.0F),
                f_ui_10_.Get(), p.ink_muted);
    cy += 20.0F;
    const int count = include_auto ? 5 : 4;
    const D2D1_RECT_F track_r =
        D2D1::RectF(ix + 4.0F, cy, ix + iw - 4.0F, cy + 30.0F);
    t.fill_round(track_r, 8.0F, p.subtle);
    const float inset = 3.0F;
    const float gap = 2.0F;
    const float pw =
        (iw - 8.0F - inset * 2.0F - gap * static_cast<float>(count - 1)) /
        static_cast<float>(count);
    float bx = ix + 4.0F + inset;
    auto pill = [&](const std::string& label, bool active,
                    std::optional<DisplayPosition> val) {
      const D2D1_RECT_F pr =
          D2D1::RectF(bx, cy + inset, bx + pw, cy + 30.0F - inset);
      const bool hov = t.is_hovered(pr);
      if (active) {
        t.fill_round(pr, 6.0F, p.seg_thumb);
      } else if (hov) {
        t.fill_round(pr, 6.0F, p.row_hover);
      }
      t.draw_text(label, pr, active ? f_ui_10_b_.Get() : f_ui_10_.Get(),
                  active ? p.ink : p.ink_secondary,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      t.add_hit(pr, [this, on_pick, val] {
        on_pick(val);
        close_device_dropdown();
      });
      bx += pw + gap;
    };
    if (include_auto) {
      pill("自动", !cur.has_value(), std::nullopt);
    }
    const DisplayPosition poses[] = {DisplayPosition::Right,
                                     DisplayPosition::Left, DisplayPosition::Top,
                                     DisplayPosition::Bottom};
    const char* short_labels[] = {"右", "左", "上", "下"};
    for (int i = 0; i < 4; ++i) {
      pill(short_labels[i], cur.has_value() && *cur == poses[i], poses[i]);
    }
    cy += 34.0F;
  };

  auto draw_row = [&](const std::string& label, Tone tone,
                      std::function<void()> on_click) {
    const D2D1_RECT_F rr = D2D1::RectF(ix, cy, ix + iw, cy + 28.0F);
    const bool hov = t.is_hovered(rr);
    if (hov) {
      t.fill_round(rr, 7.0F, tone == Tone::Danger ? p.danger_wash : p.subtle);
    }
    const D2D1_COLOR_F dot_col = tone_dot(p, tone);
    t.fill_circle(ix + 12.0F, cy + 14.0F, 3.0F, dot_col);
    t.draw_text(label,
                D2D1::RectF(ix + 22.0F, cy, ix + iw - 8.0F, cy + 28.0F),
                f_ui_11_.Get(), tone == Tone::Danger ? p.danger : p.ink,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    t.add_hit(rr, [this, on_click] {
      close_device_dropdown();
      on_click();
    });
    cy += 30.0F;
  };

  if (is_online) {
    // Work mode switcher: 扩展副屏 / 镜像主屏 / 数位板
    t.draw_text("工作模式", D2D1::RectF(ix + 6.0F, cy, ix + iw, cy + 16.0F),
                f_ui_10_.Get(), p.ink_muted);
    cy += 20.0F;
    const D2D1_RECT_F wm_track =
        D2D1::RectF(ix + 4.0F, cy, ix + iw - 4.0F, cy + 30.0F);
    t.fill_round(wm_track, 8.0F, p.subtle);
    const float wm_pw = (iw - 8.0F - 10.0F) / 3.0F;
    const deskmate::protocol::WorkMode modes[3] = {
        deskmate::protocol::WorkMode::ExtendedDisplay,
        deskmate::protocol::WorkMode::MirrorDisplay,
        deskmate::protocol::WorkMode::DrawingTablet};
    const char* mode_labels[3] = {"扩展", "镜像", "数位板"};
    for (int i = 0; i < 3; ++i) {
      const float bx = ix + 7.0F + static_cast<float>(i) * (wm_pw + 2.0F);
      const D2D1_RECT_F pr =
          D2D1::RectF(bx, cy + 3.0F, bx + wm_pw, cy + 27.0F);
      const bool active = (m.work_mode == modes[i]);
      if (active) {
        t.fill_round(pr, 6.0F, p.seg_thumb);
      } else if (t.is_hovered(pr)) {
        t.fill_round(pr, 6.0F, p.row_hover);
      }
      t.draw_text(mode_labels[i], pr, active ? f_ui_10_b_.Get() : f_ui_10_.Get(),
                  active ? p.ink : p.ink_secondary,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      t.add_hit(pr, [this, lid = m.active_link_id, md = modes[i]] {
        controller_.set_link_work_mode(lid, md);
        close_device_dropdown();
        refresh_now();
      });
    }
    cy += 34.0F;
    draw_divider();

    if (is_mirror || is_tablet) {
      if (show_mirror_sources) {
        t.draw_text(is_tablet ? "数位板映射屏" : "镜像源屏幕",
                    D2D1::RectF(ix + 6.0F, cy, ix + iw, cy + 16.0F),
                    f_ui_10_.Get(), p.ink_muted);
        cy += 20.0F;
        for (const auto& phys : state_.physical_displays) {
          const bool picked =
              (!m.mirror_source_device_name.empty()
                   ? (phys.name == m.mirror_source_device_name)
                   : phys.primary);
          draw_row(phys.title, picked ? Tone::Accent : Tone::Neutral,
                   [this, lid = m.active_link_id, name = phys.name] {
                     controller_.set_link_mirror_source(lid, name);
                     refresh_now();
                   });
        }
        draw_divider();
      }
      if (is_tablet) {
        t.draw_text("Windows Ink 压感 · 管理员窗口需提权",
                    D2D1::RectF(ix + 8.0F, cy, ix + iw - 8.0F, cy + 20.0F),
                    f_ui_10_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        cy += 22.0F;
        draw_divider();
      }
    } else {
      draw_pos_pills("副屏方位", false, m.preferred_position,
                     [this, lid = m.active_link_id](
                         std::optional<DisplayPosition> pos) {
                       if (pos.has_value()) {
                         controller_.set_link_position(lid, *pos);
                         refresh_now();
                       }
                     });
      draw_divider();

      // Native Windows DPI scale percentage grid (100%..300%)
      const int cur_pct = m.current_dpi_scale_percent > 0
                              ? m.current_dpi_scale_percent
                              : 100;
      t.draw_text("屏幕缩放", D2D1::RectF(ix + 6.0F, cy, ix + 86.0F, cy + 16.0F),
                  f_ui_10_.Get(), p.ink_muted);
      t.draw_text(std::to_string(cur_pct) + "%",
                  D2D1::RectF(ix + 88.0F, cy, ix + iw - 6.0F, cy + 16.0F),
                  f_mono_10_.Get(), p.accent, DWRITE_TEXT_ALIGNMENT_TRAILING);
      cy += 20.0F;
      static constexpr int kScaleChoices[2][4] = {
          {100, 125, 150, 175},
          {200, 225, 250, 300},
      };
      auto is_supported_scale = [&](int pct) -> bool {
        if (m.available_dpi_scale_percents.empty()) {
          return true;
        }
        return std::find(m.available_dpi_scale_percents.begin(),
                         m.available_dpi_scale_percents.end(),
                         pct) != m.available_dpi_scale_percents.end();
      };
      const float sc_pw = (iw - 8.0F - 12.0F) / 4.0F;
      for (int row = 0; row < 2; ++row) {
        const D2D1_RECT_F sc_track =
            D2D1::RectF(ix + 4.0F, cy, ix + iw - 4.0F, cy + 30.0F);
        t.fill_round(sc_track, 8.0F, p.subtle);
        for (int col = 0; col < 4; ++col) {
          const int pct = kScaleChoices[row][col];
          const bool supported = is_supported_scale(pct);
          const float bx =
              ix + 7.0F + static_cast<float>(col) * (sc_pw + 2.0F);
          const D2D1_RECT_F pr =
              D2D1::RectF(bx, cy + 3.0F, bx + sc_pw, cy + 27.0F);
          const bool active = (cur_pct == pct);
          if (active) {
            t.fill_round(pr, 6.0F, p.seg_thumb);
          } else if (supported && t.is_hovered(pr)) {
            t.fill_round(pr, 6.0F, p.row_hover);
          }
          const D2D1_COLOR_F txt_col =
              active ? p.ink : (supported ? p.ink_secondary : p.hairline);
          t.draw_text(std::to_string(pct) + "%", pr,
                      active ? f_ui_10_b_.Get() : f_ui_10_.Get(), txt_col,
                      DWRITE_TEXT_ALIGNMENT_CENTER,
                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
          if (supported) {
            t.add_hit(pr, [this, lid = m.active_link_id, pct] {
              controller_.set_link_scale_percent(lid, pct);
              close_device_dropdown();
              refresh_now();
            });
          }
        }
        cy += 34.0F;
      }
      draw_divider();
    }

    // Read-only stream quality indicator (configured on mobile client)
    const std::string q_label =
        std::string("画质：") +
        (m.quality_preset == deskmate::protocol::StreamQualityPreset::TextSharp
             ? "文字清晰"
             : "标准") +
        " · " +
        (m.max_bitrate_mbps > 0
             ? (std::to_string(m.max_bitrate_mbps) + " Mbps")
             : std::string("自动码率"));
    t.draw_text(q_label,
                D2D1::RectF(ix + 8.0F, cy, ix + iw - 8.0F, cy + 22.0F),
                f_ui_10_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    cy += 24.0F;
    draw_divider();

    draw_row("断开当前连接", Tone::Neutral, [this, lid = m.active_link_id] {
      controller_.disconnect_link(lid);
      refresh_now();
    });
    if (has_id) {
      draw_divider();
    }
  } else {
    if (m.can_reconnect) {
      draw_row("重新连接", Tone::Accent, [this, id = m.device_id] {
        controller_.reconnect_device(id);
        refresh_now();
      });
      draw_divider();
    }
    if (has_id) {
      draw_pos_pills("默认扩展方位", true, m.preferred_position,
                     [this, id = m.device_id](
                         std::optional<DisplayPosition> pos) {
                       controller_.set_device_preferred_position(id, pos);
                       refresh_now();
                     });
      draw_divider();
    }
  }

  if (has_id) {
    draw_row(m.manual_connect_only ? "插入时自动连接" : "设为仅手动连接",
             Tone::Neutral,
             [this, id = m.device_id, manual = !m.manual_connect_only] {
               controller_.set_device_manual_connect_only(id, manual);
               refresh_now();
             });
    draw_row(m.allowed ? "禁止连接" : "允许连接",
             m.allowed ? Tone::Warning : Tone::Positive,
             [this, id = m.device_id, allow = !m.allowed] {
               controller_.set_device_allowed(id, allow);
               refresh_now();
             });
    draw_row("重命名设备", Tone::Neutral,
             [this, id = m.device_id, name = m.display_name] {
               begin_rename(id, name);
             });
    draw_row("复制设备标识", Tone::Neutral, [this, id = m.device_id] {
      copy_to_clipboard(main_hwnd_, id);
    });
    if (!is_online) {
      draw_divider();
      draw_row("移除设备", Tone::Danger, [this, id = m.device_id] {
        if (renaming_device_id_ == id) {
          cancel_rename();
        }
        controller_.remove_device(id);
        refresh_now();
      });
    }
  }
}

}  // namespace deskmate::windows::studio_ui

#endif
