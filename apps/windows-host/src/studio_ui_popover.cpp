#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

void StudioWindowController::toggle_tray_popover() {
  if (popover_hwnd_ == nullptr) {
    return;
  }
  if (IsWindowVisible(popover_hwnd_)) {
    ShowWindow(popover_hwnd_, SW_HIDE);
    update_refresh_timer();
    return;
  }
  state_ = controller_.snapshot_ui_state();
  update_theme_from_system(true);
  const float s = dpi_scale(popover_hwnd_);
  const float dip_h = compute_popover_height();
  const int pw = static_cast<int>(std::lround(332.0F * s));
  const int ph = static_cast<int>(std::lround(dip_h * s));

  POINT pt{};
  GetCursorPos(&pt);
  HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  int x = pt.x - pw / 2;
  int y = pt.y - ph - 10;
  if (GetMonitorInfoW(mon, &mi) != FALSE) {
    const RECT& wa = mi.rcWork;
    x = std::clamp<int>(x, wa.left + 8,
                        std::max<int>(wa.left + 8, wa.right - pw - 8));
    y = std::clamp<int>(y, wa.top + 8,
                        std::max<int>(wa.top + 8, wa.bottom - ph - 8));
  }
  SetWindowPos(popover_hwnd_, HWND_TOPMOST, x, y, pw, ph, SWP_SHOWWINDOW);
  SetForegroundWindow(popover_hwnd_);
  InvalidateRect(popover_hwnd_, nullptr, FALSE);
  update_refresh_timer();
}

float StudioWindowController::compute_popover_height() const {
  float h = 348.0F;
  const bool has_conflict_banner =
      state_.service_running && !state_.driver_missing &&
      state_.active_sessions.empty() &&
      state_.fault_kind == "port_occupied" && !state_.usb_conflicts.empty();
  const bool has_disconnected_banner =
      state_.service_running && !state_.driver_missing &&
      !has_conflict_banner && state_.active_sessions.empty() &&
      (!state_.manually_disconnected_device_ids.empty() ||
       !state_.passively_disconnected_device_ids.empty());
  if (!state_.service_running || state_.driver_missing ||
      has_conflict_banner || has_disconnected_banner) {
    h += 48.0F;
  }
  if (!state_.active_sessions.empty()) {
    h += 36.0F + static_cast<float>(state_.active_sessions.size()) * 29.0F;
  }
  if (state_.active_sessions.size() > 1) {
    h += 28.0F + static_cast<float>(state_.active_sessions.size()) * 31.0F;
  }
  return h;
}

void StudioWindowController::paint_popover() {
  if (!ensure_pop_rt()) {
    return;
  }
  const ThemePalette& p = theme_;
  const D2D1_SIZE_F sz = pop_rt_->GetSize();
  pop_hits_.clear();
  RenderTarget t{pop_rt_.Get(), pop_brush_.Get(), &res_, &p, &pop_hits_,
                 pop_mouse_x_, pop_mouse_y_, pop_mouse_down_};

  pop_rt_->BeginDraw();
  t.fill_rect(D2D1::RectF(0.0F, 0.0F, sz.width, sz.height), p.pop);
  t.stroke_round(D2D1::RectF(0.5F, 0.5F, sz.width - 0.5F, sz.height - 0.5F),
                 14.0F, p.line_2, 1.0F);

  const bool streaming =
      state_.badge == "会话已建立" ||
      state_.badge.find("运行中") != std::string::npos || state_.live_fps > 0;
  const float pad = 14.0F;
  const float w = sz.width - pad * 2.0F;
  float y = pad;

  // Header
  draw_dual_display_glyph(t, pad, y, 30.0F, state_.linked, streaming);
  t.draw_text("桌伴副屏", D2D1::RectF(pad + 40.0F, y, pad + 160.0F, y + 17.0F),
              f_ui_12_b_.Get(), p.text);
  std::string sub =
      "扩展屏 · 主屏" + display_position_short_label(state_.position);
  if (state_.active_sessions.size() > 1) {
    sub = "已连接 " + std::to_string(state_.active_sessions.size()) +
          " 台副屏设备";
  } else if (state_.linked && !state_.connected_device_name.empty()) {
    sub = state_.connected_device_name + " · 主屏" +
          display_position_short_label(state_.position);
  }
  t.draw_text(sub,
              D2D1::RectF(pad + 40.0F, y + 17.0F, pad + 185.0F, y + 32.0F),
              f_ui_10_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  const float bw =
      std::ceil(res_.measure(state_.badge, f_ui_10_b_.Get()).width) + 28.0F;
  draw_status_badge(t, pad + w - bw, y + 4.0F, state_.badge,
                    tone_for_badge(state_.badge), f_ui_10_b_.Get());
  y += 44.0F;

  // 3-column compact telemetry
  const D2D1_RECT_F tele = D2D1::RectF(pad, y, pad + w, y + 48.0F);
  t.fill_round(tele, 12.0F, p.well);
  const float cw = w / 3.0F;
  auto cmet = [&](int col, const std::string& val, const char* lbl, bool acc) {
    const float cx = pad + col * cw;
    if (col > 0) t.line(cx, y + 10.0F, cx, y + 38.0F, p.line);
    t.draw_text(val, D2D1::RectF(cx, y + 6.0F, cx + cw, y + 27.0F),
                f_mono_11_b_.Get(), acc ? p.accent_deep : p.text,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    t.draw_text(lbl, D2D1::RectF(cx, y + 27.0F, cx + cw, y + 43.0F),
                f_ui_10_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  };
  const std::string pop_rate = format_bitrate_mbps(state_.live_bitrate_mbps);
  cmet(0, state_.live_fps > 0 ? std::to_string(state_.live_fps) : "—", "FPS",
       streaming && state_.live_fps > 0);
  cmet(1, pop_rate.empty() ? std::string("—") : pop_rate, "Mbps", false);
  cmet(2, state_.input_enabled ? std::to_string(state_.input_event_count) : "关",
       "触控", state_.input_enabled);
  t.stroke_round(tele, 12.0F, p.line, 1.0F);
  y += 60.0F;

  if (!state_.service_running) {
    const D2D1_RECT_F call = D2D1::RectF(pad, y, pad + w, y + 38.0F);
    t.fill_round(call, 12.0F, p.well);
    t.draw_text("串流服务已停止",
                D2D1::RectF(pad + 12.0F, y, pad + w - 96.0F, y + 38.0F),
                f_ui_11_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    draw_primary_button(t, pad + w - 88.0F, y + 3.0F, "启动服务",
                        f_ui_11_b_.Get(), [this] {
                          controller_.set_service_running(true);
                          refresh_now();
                        }, 80.0F);
    y += 48.0F;
  } else if (state_.driver_missing) {
    const bool suggest_usbdk =
        state_.candidate_driver_missing && !state_.usbdk_installed;
    const bool bundled_usbdk = state_.has_bundled_usbdk || has_bundled_usbdk();
    const bool has_helper = state_.has_wdi_bind_helper;
    const bool bundled_zadig = has_bundled_zadig();
    const D2D1_RECT_F call = D2D1::RectF(pad, y, pad + w, y + 38.0F);
    t.fill_round(call, 12.0F, p.well);
    t.draw_text(suggest_usbdk ? "推荐免驱 USB 共享（AOA 可选）"
                              : "推荐免驱 USB 共享（WinUSB 可选）",
                D2D1::RectF(pad + 12.0F, y, pad + w - 104.0F, y + 38.0F),
                f_ui_11_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (suggest_usbdk) {
      draw_primary_button(
          t, pad + w - 96.0F, y + 3.0F,
          state_.usbdk_installing
              ? "安装中…"
              : (bundled_usbdk ? "安装 UsbDk" : "获取 UsbDk"),
          f_ui_10_b_.Get(),
          [this, bundled_usbdk] {
            if (bundled_usbdk) {
              if (!state_.usbdk_installing) {
                controller_.install_usbdk_driver();
                refresh_now();
              }
            } else {
              launch_usbdk_web();
            }
          },
          88.0F);
    } else if (has_helper) {
      draw_primary_button(t, pad + w - 96.0F, y + 3.0F,
                          state_.winusb_binding ? "绑定中…" : "一键绑定",
                          f_ui_10_b_.Get(),
                          [this] {
                            if (!state_.winusb_binding) {
                              controller_.bind_winusb_driver();
                              refresh_now();
                            }
                          },
                          88.0F);
    } else {
      draw_secondary_button(t, pad + w - 98.0F, y + 4.0F,
                            bundled_zadig ? "启动 Zadig" : "获取 Zadig",
                            f_ui_10_b_.Get(), [] { launch_zadig_or_web(); },
                            88.0F);
    }
    y += 48.0F;
  } else if (state_.active_sessions.empty() &&
             state_.fault_kind == "port_occupied" &&
             !state_.usb_conflicts.empty()) {
    const D2D1_RECT_F call = D2D1::RectF(pad, y, pad + w, y + 38.0F);
    t.fill_round(call, 12.0F, p.warning_wash);
    t.draw_text("USB 接口访问受阻",
                D2D1::RectF(pad + 12.0F, y, pad + w - 104.0F, y + 38.0F),
                f_ui_11_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    draw_primary_button(t, pad + w - 96.0F, y + 3.0F,
                        state_.usb_conflicts_resolving ? "关闭中…" : "一键关闭",
                        f_ui_10_b_.Get(),
                        [this] {
                          if (!state_.usb_conflicts_resolving) {
                            controller_.resolve_usb_conflicts();
                            refresh_now();
                          }
                        },
                        88.0F);
    y += 48.0F;
  } else if (state_.active_sessions.empty() &&
             (!state_.manually_disconnected_device_ids.empty() ||
              !state_.passively_disconnected_device_ids.empty())) {
    const bool is_manual = !state_.manually_disconnected_device_ids.empty();
    const D2D1_RECT_F call = D2D1::RectF(pad, y, pad + w, y + 38.0F);
    t.fill_round(call, 12.0F, is_manual ? p.well : p.warning_wash);
    t.draw_text(is_manual ? "已手动断开连接" : "连接已意外断开",
                D2D1::RectF(pad + 12.0F, y, pad + w - 96.0F, y + 38.0F),
                f_ui_11_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    draw_primary_button(t, pad + w - 88.0F, y + 3.0F, "重新连接",
                        f_ui_11_b_.Get(), [this] {
                          controller_.reconnect_device();
                          refresh_now();
                        }, 80.0F);
    y += 48.0F;
  }

  // Controls card
  const float audio_pop_h =
      !state_.active_sessions.empty()
          ? (36.0F + static_cast<float>(state_.active_sessions.size()) * 29.0F)
          : 0.0F;
  const float multi_h =
      state_.active_sessions.size() > 1
          ? (28.0F + static_cast<float>(state_.active_sessions.size()) * 31.0F)
          : 0.0F;
  const float ctrl_h = 40.0F + 50.0F + 66.0F + audio_pop_h + multi_h;
  const D2D1_RECT_F ctrl = D2D1::RectF(pad, y, pad + w, y + ctrl_h);
  t.fill_round(ctrl, 14.0F, p.card);

  t.draw_text("画面推流",
              D2D1::RectF(pad + 12.0F, y, pad + 140.0F, y + 40.0F),
              f_ui_12_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  draw_hairline_toggle(t, pad + w - 50.0F, y + 9.0F, state_.video_enabled,
                       [this] {
                         controller_.set_video_enabled(!state_.video_enabled);
                         refresh_now();
                       });
  y += 40.0F;
  t.line(pad, y, pad + w, y, p.line, 1.0F);

  t.draw_text("触控回传",
              D2D1::RectF(pad + 12.0F, y + 6.0F, pad + 140.0F, y + 25.0F),
              f_ui_12_b_.Get(), p.text);
  const std::string mode_pop_lbl =
      touch_mode_display_name(state_.touch_input_mode);
  const D2D1_RECT_F mode_pop_r =
      D2D1::RectF(pad + 12.0F, y + 26.0F, pad + w - 64.0F, y + 44.0F);
  t.draw_text(mode_pop_lbl,
              D2D1::RectF(mode_pop_r.left, mode_pop_r.top,
                          mode_pop_r.right - 20.0F, mode_pop_r.bottom),
              f_ui_10_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  draw_quiet_glyph(t, "chevron-down", mode_pop_r.right - 12.0F,
                   (mode_pop_r.top + mode_pop_r.bottom) * 0.5F, 12.0F,
                   p.text_2);
  t.add_hit(mode_pop_r, [this, mode_pop_r] {
    show_touch_mode_menu(popover_hwnd_, mode_pop_r.left,
                         mode_pop_r.bottom + 2.0F);
  });
  draw_hairline_toggle(t, pad + w - 50.0F, y + 14.0F, state_.input_enabled,
                       [this] {
                         controller_.set_input_enabled(!state_.input_enabled);
                         refresh_now();
                       });
  y += 50.0F;
  t.line(pad, y, pad + w, y, p.line, 1.0F);

  t.draw_text(state_.active_sessions.size() > 1 ? "当前选中副屏方位" : "副屏方位",
              D2D1::RectF(pad + 12.0F, y + 7.0F, pad + w - 12.0F, y + 23.0F),
              f_ui_11_.Get(), p.text_2);
  draw_position_segment_bar(t, pad + 12.0F, y + 27.0F, w - 24.0F,
                            state_.position, [this](DisplayPosition pos) {
                              if (state_.selected_link_id != 0) {
                                controller_.set_link_position(
                                    state_.selected_link_id, pos);
                              } else {
                                controller_.set_default_position(pos);
                              }
                              refresh_now();
                            });
  y += 66.0F;

  if (!state_.active_sessions.empty()) {
    t.line(pad, y, pad + w, y, p.line, 1.0F);
    t.draw_text("音频输出（多选）",
                D2D1::RectF(pad + 12.0F, y + 6.0F, pad + 160.0F, y + 22.0F),
                f_ui_10_.Get(), p.text_3);
    t.draw_text("本机静音",
                D2D1::RectF(pad + w - 108.0F, y + 5.0F, pad + w - 54.0F,
                            y + 23.0F),
                f_ui_10_.Get(), p.text_2, DWRITE_TEXT_ALIGNMENT_TRAILING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    draw_hairline_toggle(t, pad + w - 50.0F, y + 4.0F, state_.audio_mute_host,
                         [this] {
                           controller_.set_audio_mute_host(
                               !state_.audio_mute_host);
                           refresh_now();
                         });
    y += 30.0F;
    for (const auto& s : state_.active_sessions) {
      const bool sel = state_.audio_target_device_ids.count(s.device_id) != 0;
      const D2D1_RECT_F arow =
          D2D1::RectF(pad + 12.0F, y, pad + w - 12.0F, y + 24.0F);
      t.fill_round(arow, 8.0F, sel ? p.accent_soft : p.well);
      if (sel) {
        draw_quiet_glyph(t, "check", arow.left + 16.0F,
                         (arow.top + arow.bottom) * 0.5F, 12.0F, p.accent_deep);
      }
      t.draw_text(
          s.device_name,
          D2D1::RectF(arow.left + 28.0F, arow.top, arow.right - 8.0F,
                      arow.bottom),
          sel ? f_ui_10_b_.Get() : f_ui_10_.Get(),
          sel ? p.accent_deep : p.text_2, DWRITE_TEXT_ALIGNMENT_LEADING,
          DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      t.add_hit(arow, [this, dev_id = s.device_id, next = !sel] {
        controller_.set_audio_device_enabled(dev_id, next);
        refresh_now();
      });
      y += 29.0F;
    }
    y += 6.0F;
  }

  if (state_.active_sessions.size() > 1) {
    t.line(pad, y, pad + w, y, p.line, 1.0F);
    t.draw_text("已连接设备 (" + std::to_string(state_.active_sessions.size()) +
                    ")",
                D2D1::RectF(pad + 12.0F, y + 6.0F, pad + w - 12.0F, y + 22.0F),
                f_ui_10_.Get(), p.text_3);
    y += 24.0F;
    for (const auto& s : state_.active_sessions) {
      const bool sel = (state_.selected_link_id == s.link_id);
      const D2D1_RECT_F row_r =
          D2D1::RectF(pad + 12.0F, y, pad + w - 36.0F, y + 26.0F);
      t.fill_round(row_r, 8.0F, sel ? p.accent_soft : p.well);
      t.fill_circle(row_r.left + 10.0F, (row_r.top + row_r.bottom) * 0.5F, 2.5F,
                    s.streaming ? p.accent : p.success);
      t.draw_text(s.device_name,
                  D2D1::RectF(row_r.left + 18.0F, row_r.top,
                              row_r.right - 84.0F, row_r.bottom),
                  sel ? f_ui_11_b_.Get() : f_ui_11_.Get(),
                  sel ? p.accent_deep : p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      const std::string right_lbl =
          display_position_short_label(s.position) + " · " +
          (s.live_fps > 0 ? (std::to_string(s.live_fps) + "fps") : s.badge);
      t.draw_text(right_lbl,
                  D2D1::RectF(row_r.right - 82.0F, row_r.top,
                              row_r.right - 6.0F, row_r.bottom),
                  f_mono_9_.Get(), p.text_3, DWRITE_TEXT_ALIGNMENT_TRAILING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      t.add_hit(row_r, [this, lid = s.link_id] {
        controller_.select_link(lid);
        refresh_now();
      });

      const D2D1_RECT_F x_r =
          D2D1::RectF(pad + w - 36.0F, y + 1.0F, pad + w - 12.0F, y + 25.0F);
      draw_quiet_glyph(t, "close", (x_r.left + x_r.right) * 0.5F,
                       (x_r.top + x_r.bottom) * 0.5F, 12.0F, p.text_3);
      t.add_hit(x_r, [this, lid = s.link_id] {
        controller_.disconnect_link(lid);
        refresh_now();
      });
      y += 31.0F;
    }
    y += 4.0F;
  }

  t.stroke_round(ctrl, 14.0F, p.line, 1.0F);
  y += 12.0F;

  t.line(pad + 4.0F, y, pad + w - 4.0F, y, p.line, 1.0F);
  y += 6.0F;

  // Footer actions (including independent Perf Monitor toggle)
  const D2D1_RECT_F open_r = D2D1::RectF(pad, y, pad + 76.0F, y + 26.0F);
  t.draw_text("打开主窗口", open_r, f_ui_11_b_.Get(), p.accent_deep,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(open_r, [this] {
    ShowWindow(popover_hwnd_, SW_HIDE);
    show_main_window();
  });

  const bool perf_open = perf_window_ != nullptr && perf_window_->is_visible();
  const D2D1_RECT_F perf_r =
      D2D1::RectF(pad + 80.0F, y, pad + 148.0F, y + 26.0F);
  t.draw_text(perf_open ? "隐藏监测" : "性能监测", perf_r, f_ui_11_.Get(),
              perf_open ? p.accent_deep : p.text_2,
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(perf_r, [this] {
    ShowWindow(popover_hwnd_, SW_HIDE);
    toggle_perf_window();
  });

  const D2D1_RECT_F cp_r =
      D2D1::RectF(pad + w - 98.0F, y, pad + w - 40.0F, y + 26.0F);
  t.draw_text("复制诊断", cp_r, f_ui_11_.Get(), p.text_2,
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(cp_r, [this] {
    copy_diagnostic();
    ShowWindow(popover_hwnd_, SW_HIDE);
  });

  const D2D1_RECT_F qt_r = D2D1::RectF(pad + w - 38.0F, y, pad + w, y + 26.0F);
  t.draw_text("退出", qt_r, f_ui_11_.Get(), p.text_3,
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(qt_r, [this] { request_quit(); });

  const HRESULT hr = pop_rt_->EndDraw();
  if (hr == D2DERR_RECREATE_TARGET) {
    pop_brush_.Reset();
    pop_rt_.Reset();
  }
}

LRESULT CALLBACK StudioWindowController::popover_wnd_proc(HWND hwnd, UINT msg,
                                                          WPARAM wp,
                                                          LPARAM lp) {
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
    return self->handle_popover_msg(hwnd, msg, wp, lp);
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT StudioWindowController::handle_popover_msg(HWND hwnd, UINT msg,
                                                   WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_ACTIVATE:
      if (LOWORD(wp) == WA_INACTIVE) {
        ShowWindow(hwnd, SW_HIDE);
        update_refresh_timer();
      }
      return 0;
    case WM_SIZE:
      if (pop_rt_ != nullptr) {
        pop_rt_->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
      }
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      BeginPaint(hwnd, &ps);
      paint_popover();
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_MOUSEMOVE: {
      const float s = dpi_scale(hwnd);
      pop_mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / s;
      pop_mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / s;
      int hover_idx = -1;
      for (std::size_t i = 0; i < pop_hits_.size(); ++i) {
        if (point_in_rect(pop_mouse_x_, pop_mouse_y_, pop_hits_[i].rect)) {
          hover_idx = static_cast<int>(i);
          break;
        }
      }
      SetCursor(LoadCursorW(nullptr, hover_idx >= 0 ? IDC_HAND : IDC_ARROW));
      if (pop_mouse_down_ || hover_idx != pop_hover_index_) {
        pop_hover_index_ = hover_idx;
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    }
    case WM_LBUTTONDOWN: {
      const float s = dpi_scale(hwnd);
      pop_mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / s;
      pop_mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / s;
      pop_mouse_down_ = true;
      SetCapture(hwnd);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    case WM_LBUTTONUP: {
      const float s = dpi_scale(hwnd);
      pop_mouse_x_ = static_cast<float>(GET_X_LPARAM(lp)) / s;
      pop_mouse_y_ = static_cast<float>(GET_Y_LPARAM(lp)) / s;
      const bool was_down = pop_mouse_down_;
      pop_mouse_down_ = false;
      ReleaseCapture();
      if (was_down) {
        for (auto it = pop_hits_.rbegin(); it != pop_hits_.rend(); ++it) {
          if (point_in_rect(pop_mouse_x_, pop_mouse_y_, it->rect)) {
            if (it->action) {
              auto fn = it->action;
              fn();
            }
            break;
          }
        }
      }
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    }
    default:
      return DefWindowProcW(hwnd, msg, wp, lp);
  }
}

}  // namespace deskmate::windows::studio_ui

#endif
