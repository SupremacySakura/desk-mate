#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

std::string StudioWindowController::topology_role_label(
    const TopologyDisplayItem& item) const {
  if (item.is_ghost_preview) return "副屏位置预览";
  if (item.is_deskmate_virtual) return "DeskMate 虚拟屏";
  if (item.is_primary) return "Windows 主屏";
  if (item.is_virtual) return "虚拟显示器";
  return "物理扩展屏";
}

float StudioWindowController::draw_topology_card(const RenderTarget& t, float x,
                                                 float y, float w) {
  const ThemePalette& p = *t.theme;
  const bool streaming =
      state_.badge == "会话已建立" ||
      state_.badge.find("运行中") != std::string::npos ||
      state_.live_fps > 0;
  (void)streaming;
  const ActiveSessionView* selected = nullptr;
  for (const auto& s : state_.active_sessions) {
    if (s.link_id == state_.selected_link_id) {
      selected = &s;
      break;
    }
  }
  if (selected == nullptr && !state_.active_sessions.empty()) {
    selected = &state_.active_sessions.front();
  }

  std::vector<TopologyDisplayItem> base_items = state_.topology_displays;
  if (base_items.empty()) {
    TopologyDisplayItem fallback;
    fallback.id = 1;
    fallback.index_number = 1;
    fallback.name = "Windows 主屏";
    fallback.x = 0.0;
    fallback.y = 0.0;
    fallback.width = 1920.0;
    fallback.height = 1080.0;
    fallback.pixel_width = 1920;
    fallback.pixel_height = 1080;
    fallback.refresh_hz = 60;
    fallback.is_primary = true;
    base_items.push_back(std::move(fallback));
  }
  bool has_dm = false;
  for (const auto& item : base_items) {
    if (item.is_deskmate_virtual) {
      has_dm = true;
      break;
    }
  }
  if (state_.active_sessions.empty() && state_.auto_virtual_display &&
      !has_dm) {
    const TopologyDisplayItem* primary = &base_items.front();
    double bb_min_x = primary->x;
    double bb_min_y = primary->y;
    double bb_max_x = primary->max_x();
    double bb_max_y = primary->max_y();
    for (const auto& d : base_items) {
      if (d.is_primary) {
        primary = &d;
      }
      bb_min_x = std::min(bb_min_x, d.x);
      bb_min_y = std::min(bb_min_y, d.y);
      bb_max_x = std::max(bb_max_x, d.max_x());
      bb_max_y = std::max(bb_max_y, d.max_y());
    }
    const double gw = std::max(900.0, std::round(primary->width * 0.72));
    const double gh = std::max(600.0, std::round(primary->height * 0.72));
    double gx = bb_max_x;
    double gy = primary->y + (primary->height - gh) * 0.5;
    switch (state_.position) {
      case DisplayPosition::Right:
        gx = bb_max_x;
        gy = primary->y + (primary->height - gh) * 0.5;
        break;
      case DisplayPosition::Left:
        gx = bb_min_x - gw;
        gy = primary->y + (primary->height - gh) * 0.5;
        break;
      case DisplayPosition::Top:
        gx = primary->x + (primary->width - gw) * 0.5;
        gy = bb_min_y - gh;
        break;
      case DisplayPosition::Bottom:
        gx = primary->x + (primary->width - gw) * 0.5;
        gy = bb_max_y;
        break;
    }
    TopologyDisplayItem ghost;
    ghost.id = kGhostPreviewDisplayId;
    ghost.index_number = static_cast<int>(base_items.size() + 1);
    ghost.name = "副屏预览";
    ghost.x = gx;
    ghost.y = gy;
    ghost.width = gw;
    ghost.height = gh;
    ghost.is_virtual = true;
    ghost.is_deskmate_virtual = true;
    ghost.is_ghost_preview = true;
    base_items.push_back(std::move(ghost));
  }

  topo_base_items_ = base_items;
  const std::vector<TopologyDisplayItem>& items =
      (topo_dragging_ && !topo_preview_.empty()) ? topo_preview_ : base_items;
  const std::vector<TopologyDisplayItem>& vp_src =
      (topo_dragging_ && !topo_drag_start_.empty()) ? topo_drag_start_ : items;

  int physical_count = 0;
  for (const auto& it : base_items) {
    if (!it.is_ghost_preview) ++physical_count;
  }

  const TopologyDisplayItem* active_sel = nullptr;
  if (selected != nullptr) {
    for (const auto& it : items) {
      if (it.link_id == selected->link_id) {
        active_sel = &it;
        break;
      }
    }
  }
  if (active_sel == nullptr && topo_selected_display_id_ != 0) {
    for (const auto& it : items) {
      if (it.id == topo_selected_display_id_) {
        active_sel = &it;
        break;
      }
    }
  }
  if (active_sel == nullptr) {
    for (const auto& it : items) {
      if (it.is_deskmate_virtual) {
        active_sel = &it;
        break;
      }
    }
  }
  if (active_sel == nullptr && !items.empty()) {
    active_sel = &items.front();
  }

  const float header_h = 38.0F;
  const float canvas_h = 204.0F;
  const float footer_h = 38.0F;
  const float card_h = header_h + canvas_h + footer_h;
  const D2D1_RECT_F card = D2D1::RectF(x, y, x + w, y + card_h);
  t.fill_round(card, 16.0F, p.surface);

  t.draw_text("多屏空间拓扑",
              D2D1::RectF(x + 16.0F, y, x + 130.0F, y + header_h),
              f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

  const std::string count_pill = std::to_string(physical_count) + " 块屏幕";
  const float pill_w =
      std::ceil(res_.measure(count_pill, f_ui_10_.Get()).width) + 16.0F;
  const D2D1_RECT_F pill_r =
      D2D1::RectF(x + 124.0F, y + 9.0F, x + 124.0F + pill_w, y + 29.0F);
  t.fill_round(pill_r, 10.0F, p.subtle);
  t.draw_text(count_pill, pill_r, f_ui_10_.Get(), p.ink_secondary,
              DWRITE_TEXT_ALIGNMENT_CENTER,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

  const D2D1_RECT_F ref_btn =
      D2D1::RectF(x + w - 92.0F, y + 7.0F, x + w - 16.0F, y + 31.0F);
  t.fill_round(ref_btn, 8.0F, t.is_hovered(ref_btn) ? p.hover : p.subtle);
  t.stroke_round(ref_btn, 8.0F, p.soft_hairline, 1.0F);
  t.draw_text("↻ 刷新拓扑", ref_btn, f_ui_10_b_.Get(), p.ink_secondary,
              DWRITE_TEXT_ALIGNMENT_CENTER,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(ref_btn, [this] {
    controller_.refresh_displays();
    refresh_now();
  });
  t.line(x, y + header_h, x + w, y + header_h, p.soft_hairline, 1.0F);

  // Interactive Proportional Multi-Display Canvas
  const float canvas_y = y + header_h;
  const D2D1_RECT_F canvas_rect =
      D2D1::RectF(x + 0.5F, canvas_y, x + w - 0.5F, canvas_y + canvas_h);
  const auto visible_canvas = intersect_rect(canvas_rect, right_viewport_rect_);
  topo_canvas_rect_ =
      visible_canvas.value_or(D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F));
  t.fill_rect(canvas_rect, p.canvas);

  for (float gx = x + 14.0F; gx < x + w - 10.0F; gx += 16.0F) {
    for (float gy = canvas_y + 14.0F; gy < canvas_y + canvas_h - 10.0F;
         gy += 16.0F) {
      t.fill_circle(gx, gy, 0.85F, p.hairline);
    }
  }

  const TopologyViewport vp =
      compute_topology_viewport(vp_src, w, canvas_h, 22.0);
  topo_viewport_ = vp;

  main_rt_->PushAxisAlignedClip(canvas_rect,
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

  if (topo_dragging_) {
    const D2D1_COLOR_F gcol = topo_swap_preview_ ? p.warning : p.accent;
    for (const auto& g : topo_guides_) {
      if (g.is_horizontal) {
        const float gy = canvas_y + static_cast<float>(vp.to_canvas_y(g.pos));
        t.line(x + static_cast<float>(vp.to_canvas_x(g.start)), gy,
               x + static_cast<float>(vp.to_canvas_x(g.end)), gy, gcol, 1.2F,
               true);
      } else {
        const float gx = x + static_cast<float>(vp.to_canvas_x(g.pos));
        t.line(gx, canvas_y + static_cast<float>(vp.to_canvas_y(g.start)), gx,
               canvas_y + static_cast<float>(vp.to_canvas_y(g.end)), gcol, 1.2F,
               true);
      }
    }
  }

  topo_tile_rects_.clear();
  std::vector<const TopologyDisplayItem*> draw_order;
  draw_order.reserve(items.size());
  const TopologyDisplayItem* dragged_ptr = nullptr;
  for (const auto& it : items) {
    if (topo_dragging_ && it.id == topo_drag_candidate_id_) {
      dragged_ptr = &it;
    } else {
      draw_order.push_back(&it);
    }
  }
  if (dragged_ptr != nullptr) {
    draw_order.push_back(dragged_ptr);
  }

  for (const auto* it : draw_order) {
    const float tw = std::max(44.0F, static_cast<float>(it->width * vp.scale));
    const float th = std::max(32.0F, static_cast<float>(it->height * vp.scale));
    const float tx = x + static_cast<float>(vp.to_canvas_x(it->x));
    const float ty = canvas_y + static_cast<float>(vp.to_canvas_y(it->y));
    const D2D1_RECT_F tr = D2D1::RectF(tx, ty, tx + tw, ty + th);
    if (const auto vis_tr = intersect_rect(tr, topo_canvas_rect_);
        vis_tr.has_value()) {
      topo_tile_rects_.push_back({it->id, *vis_tr});
    }

    const bool is_dragged =
        (topo_dragging_ && it->id == topo_drag_candidate_id_);
    const bool is_sel = (active_sel != nullptr && active_sel->id == it->id);

    const D2D1_COLOR_F fill =
        it->is_ghost_preview
            ? p.canvas
            : ((is_sel || (it->is_deskmate_virtual && it->streaming))
                   ? p.accent_soft
                   : p.surface);
    const D2D1_COLOR_F border =
        (is_dragged || is_sel)
            ? p.accent
            : (it->is_ghost_preview
                   ? p.hairline
                   : (it->is_deskmate_virtual
                          ? (it->streaming ? p.accent : p.accent_border)
                          : p.hairline));
    const float bw = (is_dragged || is_sel) ? 1.5F : 1.0F;

    t.fill_round(tr, 12.0F, fill);
    t.stroke_round(tr, 12.0F, border, bw, it->is_ghost_preview);

    const std::string num_str = std::to_string(it->index_number);
    const float badge_w = std::max(
        16.0F, std::ceil(res_.measure(num_str, f_mono_9_.Get()).width) + 8.0F);
    const D2D1_RECT_F nbadge = D2D1::RectF(
        tr.left + 7.0F, tr.top + 7.0F, tr.left + 7.0F + badge_w, tr.top + 22.0F);
    const D2D1_COLOR_F nbg =
        (it->is_deskmate_virtual || is_sel) ? p.accent : p.ink_secondary;
    t.fill_round(nbadge, 7.5F, nbg);
    t.draw_text(num_str, nbadge, f_mono_9_.Get(), p.accent_fg,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    if (tw >= 62.0F) {
      t.draw_text(it->name,
                  D2D1::RectF(nbadge.right + 5.0F, tr.top + 6.0F,
                              tr.right - 6.0F, tr.top + 23.0F),
                  f_ui_10_b_.Get(),
                  it->is_ghost_preview ? p.ink_muted
                                       : (is_sel ? p.accent : p.ink),
                  DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }

    if (th >= 40.0F) {
      std::string sub;
      if (it->is_ghost_preview) {
        sub = "拖动设定方位";
      } else if (it->streaming && it->live_fps > 0) {
        sub = std::to_string(it->live_fps) + " FPS";
      } else if (it->is_deskmate_virtual) {
        sub = "USB-C 副屏";
      } else if (it->is_primary) {
        sub = "主屏";
      } else {
        sub = std::to_string(it->pixel_width) + "×" +
              std::to_string(it->pixel_height);
      }
      t.draw_text(sub,
                  D2D1::RectF(tr.left + 7.0F, tr.bottom - 19.0F,
                              tr.right - 7.0F, tr.bottom - 5.0F),
                  f_mono_9_.Get(),
                  (it->is_deskmate_virtual && !it->is_ghost_preview)
                      ? p.accent
                      : p.ink_muted,
                  DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }
  }

  main_rt_->PopAxisAlignedClip();

  const float fy = canvas_y + canvas_h;
  t.line(x, fy, x + w, fy, p.soft_hairline, 1.0F);

  if (active_sel != nullptr) {
    const std::string coord_txt =
        "#" + std::to_string(active_sel->index_number) + " " +
        topology_role_label(*active_sel) + " · " + active_sel->name + "  (" +
        std::to_string(static_cast<int>(std::llround(active_sel->x))) + ", " +
        std::to_string(static_cast<int>(std::llround(active_sel->y))) + ")";
    t.draw_text(coord_txt,
                D2D1::RectF(x + 16.0F, fy, x + w - 220.0F, fy + footer_h),
                f_ui_11_b_.Get(),
                active_sel->is_deskmate_virtual ? p.accent : p.ink,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    const std::string spec_txt =
        topo_swap_preview_
            ? "松手交换两块屏幕顺序"
            : (active_sel->is_ghost_preview
                   ? (!state_.stream_summary.empty()
                          ? state_.stream_summary
                          : (state_.auto_virtual_display ? "自动匹配设备比例"
                                                         : state_.source))
                   : (std::to_string(active_sel->pixel_width) + "×" +
                      std::to_string(active_sel->pixel_height) + " @ " +
                      std::to_string(active_sel->refresh_hz) + "Hz"));
    t.draw_text(spec_txt,
                D2D1::RectF(x + w - 216.0F, fy, x + w - 16.0F, fy + footer_h),
                f_mono_10_.Get(),
                topo_swap_preview_ ? p.accent : p.ink_secondary,
                DWRITE_TEXT_ALIGNMENT_TRAILING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  }

  t.stroke_round(card, 16.0F, p.hairline, 1.0F);
  return y + card_h;
}

float StudioWindowController::draw_overview_tab(const RenderTarget& t, float x,
                                                float y, float w) {
  const ThemePalette& p = *t.theme;
  const bool streaming =
      state_.badge == "会话已建立" ||
      state_.badge.find("运行中") != std::string::npos ||
      state_.live_fps > 0;

  // 1. Contextual Callout Card (when stopped, blocked, driver missing, VDD missing, or retry)
  const bool stopped = !state_.service_running;
  const bool has_blocked =
      !state_.blocked_device_name.empty() && !state_.linked;
  if (stopped) {
    const D2D1_RECT_F c = D2D1::RectF(x, y, x + w, y + 60.0F);
    t.fill_round(c, 16.0F, p.subtle);
    t.stroke_round(c, 16.0F, p.hairline, 1.0F);
    t.draw_text("串流服务当前处于停止状态",
                D2D1::RectF(x + 16.0F, y + 10.0F, x + w - 140.0F, y + 28.0F),
                f_ui_12_b_.Get(), p.ink);
    t.draw_text("启动服务后将监听 USB 接入并按偏好创建画面通道。",
                D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 140.0F, y + 48.0F),
                f_ui_11_.Get(), p.ink_secondary,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    draw_primary_button(t, x + w - 124.0F, y + 14.0F, "启动串流服务",
                        f_ui_12_.Get(), [this] {
                          controller_.set_service_running(true);
                          refresh_now();
                        }, 108.0F);
    y += 72.0F;
  } else if (has_blocked) {
    const D2D1_RECT_F c = D2D1::RectF(x, y, x + w, y + 60.0F);
    t.fill_round(c, 16.0F, p.warning_wash);
    t.stroke_round(c, 16.0F, p.warning_border, 1.0F);
    t.draw_text("已阻止连接：" + state_.blocked_device_name,
                D2D1::RectF(x + 16.0F, y + 10.0F, x + w - 134.0F, y + 28.0F),
                f_ui_12_b_.Get(), p.ink);
    t.draw_text("该设备已在「设备」列表中设为禁止连接。",
                D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 134.0F, y + 48.0F),
                f_ui_11_.Get(), p.ink_secondary);
    draw_secondary_button(t, x + w - 120.0F, y + 15.0F, "前往设备列表",
                          f_ui_11_b_.Get(), [this] {
                            reset_topology_interaction();
                            tab_ = UiTab::Devices;
                            right_scroll_y_ = 0.0F;
                            InvalidateRect(main_hwnd_, nullptr, FALSE);
                          }, 104.0F);
    y += 72.0F;
  } else if (!state_.manually_disconnected_device_ids.empty() &&
             state_.active_sessions.empty()) {
    const std::string dev_name =
        state_.manually_disconnected_device_names.empty()
            ? std::string("设备")
            : state_.manually_disconnected_device_names.front();
    const D2D1_RECT_F c = D2D1::RectF(x, y, x + w, y + 60.0F);
    t.fill_round(c, 16.0F, p.subtle);
    t.stroke_round(c, 16.0F, p.hairline, 1.0F);
    t.draw_text("已手动断开：" + dev_name,
                D2D1::RectF(x + 16.0F, y + 10.0F, x + w - 126.0F, y + 28.0F),
                f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    t.draw_text("USB 仍保持连接，点击右侧「重新连接」即可立即恢复，无需拔插数据线。",
                D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 126.0F, y + 48.0F),
                f_ui_11_.Get(), p.ink_secondary,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    draw_primary_button(t, x + w - 110.0F, y + 14.0F, "重新连接",
                        f_ui_12_.Get(), [this] {
                          controller_.reconnect_device();
                          refresh_now();
                        }, 94.0F);
    y += 72.0F;
  } else if (!state_.passively_disconnected_device_ids.empty() &&
             state_.active_sessions.empty()) {
    const std::string dev_name =
        state_.passively_disconnected_device_names.empty()
            ? std::string("设备")
            : state_.passively_disconnected_device_names.front();
    const std::string reason =
        !state_.last_passive_disconnect_error.empty()
            ? state_.last_passive_disconnect_error
            : "与设备的 USB 会话已中断，点击右侧「重新连接」即可恢复。";
    const D2D1_RECT_F c = D2D1::RectF(x, y, x + w, y + 60.0F);
    t.fill_round(c, 16.0F, p.warning_wash);
    t.stroke_round(c, 16.0F, p.warning_border, 1.0F);
    t.draw_text("连接已意外断开：" + dev_name,
                D2D1::RectF(x + 16.0F, y + 10.0F, x + w - 126.0F, y + 28.0F),
                f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    t.draw_text(reason,
                D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 126.0F, y + 48.0F),
                f_ui_11_.Get(), p.ink_secondary,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    draw_primary_button(t, x + w - 110.0F, y + 14.0F, "重新连接",
                        f_ui_12_.Get(), [this] {
                          controller_.reconnect_device();
                          refresh_now();
                        }, 94.0F);
    y += 72.0F;
  } else if (state_.driver_missing) {
    const bool bundled_zadig = has_bundled_zadig();
    const std::string hint =
        !state_.driver_hint.empty()
            ? state_.driver_hint
            : "请用 Zadig 为 Android Accessory (18D1:2D0x) 接口安装 WinUSB 驱动，或安装 UsbDk 后重试。";
    const float hint_h = std::max(
        22.0F,
        std::ceil(res_.measure(hint, f_ui_11_.Get(), std::max(160.0F, w - 230.0F))
                      .height));
    const float card_h = std::max(68.0F, 38.0F + hint_h);
    const D2D1_RECT_F c = D2D1::RectF(x, y, x + w, y + card_h);
    t.fill_round(c, 16.0F, p.warning_wash);
    t.stroke_round(c, 16.0F, p.warning_border, 1.0F);
    t.draw_text("需要安装 WinUSB 驱动以接管 AOA 接口",
                D2D1::RectF(x + 16.0F, y + 10.0F, x + w - 216.0F, y + 28.0F),
                f_ui_12_b_.Get(), p.ink);
    t.draw_text(
        hint,
        D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 216.0F, y + card_h - 8.0F),
        f_ui_11_.Get(), p.ink_secondary);
    const float btn_y = y + (card_h - 30.0F) * 0.5F;
    draw_secondary_button(t, x + w - 202.0F, btn_y,
                          bundled_zadig ? "启动 Zadig" : "获取 Zadig",
                          f_ui_11_b_.Get(),
                          [] { launch_zadig_or_web(); }, 96.0F);
    draw_primary_button(t, x + w - 96.0F, btn_y - 1.0F, "重试",
                        f_ui_12_.Get(), [this] {
                          controller_.retry();
                          refresh_now();
                        }, 80.0F);
    y += card_h + 12.0F;
  } else if (state_.auto_virtual_display && !state_.vdd_installed) {
    const bool bundled_vdd = has_bundled_parsec_vdd();
    const std::string title = "需要安装虚拟屏驱动以新建独立扩展屏";
    const std::string sub =
        bundled_vdd
            ? "Windows 需通过虚拟屏驱动创建独立扩展屏；点击右侧「安装驱动」即可直接运行随附的 Parsec VDD 安装包。"
            : "Windows 需通过 Parsec VDD / MttVDD 驱动新建独立虚拟屏（不会占用您现有的真实显示器）。";
    const float sub_w = std::max(160.0F, w - 260.0F);
    const float sub_h =
        std::max(22.0F, std::ceil(res_.measure(sub, f_ui_11_.Get(), sub_w).height));
    const float card_h = std::max(68.0F, 38.0F + sub_h);
    const D2D1_RECT_F c = D2D1::RectF(x, y, x + w, y + card_h);
    t.fill_round(c, 16.0F, p.warning_wash);
    t.stroke_round(c, 16.0F, p.warning_border, 1.0F);
    t.draw_text(title,
                D2D1::RectF(x + 16.0F, y + 10.0F, x + w - 252.0F, y + 28.0F),
                f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    t.draw_text(
        sub,
        D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 252.0F, y + card_h - 8.0F),
        f_ui_11_.Get(), p.ink_secondary);
    const float btn_y = y + (card_h - 30.0F) * 0.5F;
    draw_secondary_button(t, x + w - 244.0F, btn_y, "用物理屏",
                          f_ui_11_.Get(), [this] {
                            controller_.set_auto_virtual_display(false);
                            reset_topology_interaction();
                            tab_ = UiTab::Settings;
                            right_scroll_y_ = 0.0F;
                            refresh_now();
                          }, 76.0F);
    draw_secondary_button(t, x + w - 160.0F, btn_y, "重试",
                          f_ui_11_.Get(), [this] {
                            controller_.retry();
                            refresh_now();
                          }, 58.0F);
    draw_primary_button(
        t, x + w - 94.0F, btn_y - 1.0F,
        bundled_vdd ? "安装驱动" : "获取驱动", f_ui_11_b_.Get(),
        [] { launch_parsec_vdd_or_web(); }, 78.0F);
    y += card_h + 12.0F;
  } else if (state_.can_retry) {
    const D2D1_RECT_F c = D2D1::RectF(x, y, x + w, y + 58.0F);
    t.fill_round(c, 16.0F, p.surface);
    t.stroke_round(c, 16.0F, p.hairline, 1.0F);
    t.draw_text("连接维护",
                D2D1::RectF(x + 16.0F, y + 9.0F, x + w - 124.0F, y + 27.0F),
                f_ui_12_b_.Get(), p.ink);
    t.draw_text("可手动重新握手 USB 通道并同步显示器配置。",
                D2D1::RectF(x + 16.0F, y + 29.0F, x + w - 124.0F, y + 47.0F),
                f_ui_11_.Get(), p.ink_secondary);
    draw_primary_button(t, x + w - 110.0F, y + 13.0F, "重新连接",
                        f_ui_12_.Get(), [this] {
                          controller_.retry();
                          refresh_now();
                        }, 94.0F);
    y += 70.0F;
  }

  // Update Banner
  {
    const auto& u = state_.update;
    const bool update_active =
        (u.phase == UpdatePhase::Available ||
         u.phase == UpdatePhase::Downloading ||
         u.phase == UpdatePhase::Verifying ||
         u.phase == UpdatePhase::Installing);
    if (update_active) {
      const D2D1_RECT_F uc = D2D1::RectF(x, y, x + w, y + 60.0F);
      t.fill_round(uc, 16.0F, p.accent_soft);
      t.stroke_round(uc, 16.0F, p.accent_border, 1.0F);
      const std::string title = u.available_version.empty()
                                    ? "软件更新"
                                    : ("发现新版本 v" + u.available_version);
      t.draw_text(title,
                  D2D1::RectF(x + 16.0F, y + 10.0F, x + w - 200.0F, y + 28.0F),
                  f_ui_12_b_.Get(), p.ink);
      t.draw_text(u.status_text,
                  D2D1::RectF(x + 16.0F, y + 31.0F, x + w - 200.0F, y + 49.0F),
                  f_ui_11_.Get(), p.ink_secondary,
                  DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
      if (u.phase == UpdatePhase::Available) {
        draw_secondary_button(t, x + w - 190.0F, y + 15.0F, "查看详情",
                              f_ui_11_.Get(), [this] {
                                reset_topology_interaction();
                                tab_ = UiTab::Settings;
                                right_scroll_y_ = 480.0F;
                                InvalidateRect(main_hwnd_, nullptr, FALSE);
                              }, 78.0F);
        draw_primary_button(t, x + w - 104.0F, y + 14.0F, "立即更新",
                            f_ui_12_.Get(), [this] {
                              controller_.install_available_update();
                              refresh_now();
                            }, 88.0F);
      } else {
        const int pct = static_cast<int>(std::lround(u.progress * 100.0));
        t.draw_text(std::to_string(pct) + "%",
                    D2D1::RectF(x + w - 76.0F, y + 18.0F, x + w - 16.0F,
                                y + 42.0F),
                    f_mono_11_b_.Get(), p.accent,
                    DWRITE_TEXT_ALIGNMENT_TRAILING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
      y += 72.0F;
    }
  }

  // 2. Full-Width Interactive Multi-Display Topology Canvas
  y = draw_topology_card(t, x, y, w) + 14.0F;

  // 3. Active Displays Section (when connected)
  if (!state_.active_sessions.empty()) {
    draw_section_header(
        t, x, y, w,
        "在线副屏（" + std::to_string(state_.active_sessions.size()) + "）",
        f_ui_12_b_.Get());
    y += 24.0F;
    for (const auto& session : state_.active_sessions) {
      y = draw_active_session_card(t, x, y, w, session) + 8.0F;
    }
    y += 6.0F;
  }

  // 4. 3-Column Live Telemetry Bar
  const D2D1_RECT_F tele_r = D2D1::RectF(x, y, x + w, y + 66.0F);
  t.fill_round(tele_r, 16.0F, p.surface);
  const float col_w = w / 3.0F;
  auto metric_cell = [&](int col, const char* title, const std::string& val,
                         const char* unit, bool accent) {
    const float cx = x + col * col_w;
    if (col > 0) {
      t.line(cx, y + 14.0F, cx, y + 52.0F, p.soft_hairline, 1.0F);
    }
    t.draw_text(title,
                D2D1::RectF(cx + 16.0F, y + 10.0F, cx + col_w - 10.0F, y + 26.0F),
                f_ui_11_.Get(), p.ink_muted);
    const float vw = std::ceil(res_.measure(val, f_mono_20_.Get()).width);
    t.draw_text(val,
                D2D1::RectF(cx + 16.0F, y + 28.0F, cx + 22.0F + vw, y + 56.0F),
                f_mono_20_.Get(), accent ? p.accent : p.ink);
    t.draw_text(
        unit,
        D2D1::RectF(cx + 24.0F + vw, y + 35.0F, cx + col_w - 10.0F, y + 54.0F),
        f_ui_11_.Get(), p.ink_muted);
  };
  const std::string rate_txt = format_bitrate_mbps(state_.live_bitrate_mbps);
  const std::string mbps_str = rate_txt.empty() ? std::string("—") : rate_txt;
  metric_cell(0, "实时帧率",
              state_.live_fps > 0 ? std::to_string(state_.live_fps) : "—",
              state_.live_fps > 0 ? "FPS" : "待机",
              streaming && state_.live_fps > 0);
  metric_cell(1, "传输码率", mbps_str,
              !rate_txt.empty() ? "Mbps" : "待机", false);
  metric_cell(2, "反向触控",
              state_.input_enabled ? std::to_string(state_.input_event_count)
                                   : "关闭",
              state_.input_enabled ? "次事件" : "已禁用", false);
  t.stroke_round(tele_r, 16.0F, p.hairline, 1.0F);
  y += 80.0F;

  // 5. Twin Flat Control Dock
  const float dock_gap = 14.0F;
  const float dock_w = (w - dock_gap) * 0.5F;
  const float dock_h = 154.0F;

  // Left Dock: Video + Touch Toggles + Pipeline row
  const D2D1_RECT_F left_dock = D2D1::RectF(x, y, x + dock_w, y + dock_h);
  t.fill_round(left_dock, 16.0F, p.surface);
  float ly = y;
  ly = draw_toggle_row(t, x, ly, dock_w, "画面推流",
                       "编码发送扩展桌面至设备", state_.video_enabled, [this] {
                         controller_.set_video_enabled(!state_.video_enabled);
                         refresh_now();
                       });
  t.line(x, ly, x + dock_w, ly, p.soft_hairline, 1.0F);
  ly = draw_toggle_row(t, x, ly, dock_w, "平板触控回传",
                       touch_mode_display_name(state_.touch_input_mode),
                       state_.input_enabled, [this] {
                         controller_.set_input_enabled(!state_.input_enabled);
                         refresh_now();
                       });
  t.line(x, ly, x + dock_w, ly, p.soft_hairline, 1.0F);
  t.draw_text("画面管线", D2D1::RectF(x + 16.0F, ly, x + 90.0F, y + dock_h),
              f_ui_11_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.draw_text(state_.video,
              D2D1::RectF(x + 92.0F, ly, x + dock_w - 16.0F, y + dock_h),
              f_ui_11_b_.Get(), streaming ? p.ink : p.ink_secondary,
              DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
              true);
  t.stroke_round(left_dock, 16.0F, p.hairline, 1.0F);

  // Right Dock: Position + Frame Rate segments
  const float rx = x + dock_w + dock_gap;
  const D2D1_RECT_F right_dock = D2D1::RectF(rx, y, rx + dock_w, y + dock_h);
  t.fill_round(right_dock, 16.0F, p.surface);
  t.draw_text(state_.active_sessions.size() > 1 ? "当前选中副屏方位" : "扩展方位",
              D2D1::RectF(rx + 16.0F, y + 12.0F, rx + 180.0F, y + 30.0F),
              f_ui_12_b_.Get(), p.ink);
  t.draw_text("主屏" + display_position_short_label(state_.position),
              D2D1::RectF(rx + 180.0F, y + 13.0F, rx + dock_w - 16.0F, y + 30.0F),
              f_ui_11_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
  draw_position_segment_bar(t, rx + 16.0F, y + 36.0F, dock_w - 32.0F,
                            state_.position, [this](DisplayPosition pos) {
                              controller_.set_default_position(pos);
                              refresh_now();
                            });
  t.line(rx, y + 77.0F, rx + dock_w, y + 77.0F, p.soft_hairline, 1.0F);

  t.draw_text("输出帧率",
              D2D1::RectF(rx + 16.0F, y + 86.0F, rx + 120.0F, y + 104.0F),
              f_ui_12_b_.Get(), p.ink);
  t.draw_text(
      state_.negotiated_refresh_label.empty()
          ? "跟随客户端"
          : ("跟随客户端 · " + state_.negotiated_refresh_label),
      D2D1::RectF(rx + 120.0F, y + 87.0F, rx + dock_w - 16.0F, y + 104.0F),
      f_ui_10_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_TRAILING,
      DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
  t.draw_text("请在平板/手机端 DeskMate 设置中切换目标帧率",
              D2D1::RectF(rx + 16.0F, y + 114.0F, rx + dock_w - 16.0F,
                          y + 134.0F),
              f_ui_10_.Get(), p.ink_muted);
  t.stroke_round(right_dock, 16.0F, p.hairline, 1.0F);

  y += dock_h + 14.0F;
  return draw_audio_routing_card(t, x, y, w) + 14.0F;
}

float StudioWindowController::draw_audio_routing_card(const RenderTarget& t,
                                                      float x, float y,
                                                      float w) {
  const ThemePalette& p = *t.theme;
  int active_selected = 0;
  for (const auto& s : state_.active_sessions) {
    if (state_.audio_target_device_ids.count(s.device_id) != 0) {
      ++active_selected;
    }
  }
  const bool has_error = !state_.audio_error.empty();
  const float header_h = 44.0F;
  const float chips_h = state_.active_sessions.empty() ? 36.0F : 44.0F;
  const float mute_h = 56.0F;
  const float err_h = has_error ? 30.0F : 0.0F;
  const float card_h = header_h + chips_h + mute_h + err_h;
  const D2D1_RECT_F card = D2D1::RectF(x, y, x + w, y + card_h);
  t.fill_round(card, 16.0F, p.surface);

  t.draw_text("音频输出路由",
              D2D1::RectF(x + 16.0F, y, x + 130.0F, y + header_h),
              f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  std::string audio_badge = "仅电脑播放";
  Tone audio_tone = Tone::Neutral;
  if (has_error) {
    audio_badge = "音频异常";
    audio_tone = Tone::Warning;
  } else if (active_selected > 0) {
    audio_badge = state_.audio_active
                      ? ("正在输出至 " + std::to_string(active_selected) + " 台设备")
                      : ("已选 " + std::to_string(active_selected) + " 台设备");
    audio_tone = state_.audio_active ? Tone::Accent : Tone::Positive;
  }
  draw_status_badge(t, x + 124.0F, y + 11.0F, audio_badge, audio_tone,
                    f_ui_10_b_.Get());
  t.draw_text("支持单选或多选连接设备播放电脑音频",
              D2D1::RectF(x + 280.0F, y, x + w - 16.0F, y + header_h),
              f_ui_10_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_TRAILING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  float cy = y + header_h;
  t.line(x, cy, x + w, cy, p.soft_hairline, 1.0F);

  if (state_.active_sessions.empty()) {
    t.draw_text("连接设备后可选择音频输出目标（留空则仅使用电脑扬声器）",
                D2D1::RectF(x + 16.0F, cy, x + w - 16.0F, cy + chips_h),
                f_ui_11_.Get(), p.ink_muted, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  } else {
    float bx = x + 16.0F;
    const float by = cy + 7.0F;
    const float bh = 30.0F;
    for (const auto& s : state_.active_sessions) {
      const bool sel = state_.audio_target_device_ids.count(s.device_id) != 0;
      const std::string lbl = (sel ? "✓ " : "") + s.device_name;
      const float bw = std::min(
          220.0F,
          std::max(88.0F,
                   std::ceil(res_.measure(lbl, f_ui_11_b_.Get()).width) + 24.0F));
      if (bx + bw > x + w - 16.0F) {
        break;
      }
      const D2D1_RECT_F chip = D2D1::RectF(bx, by, bx + bw, by + bh);
      draw_segment_option(t, chip, lbl, sel, f_ui_11_b_.Get(),
                          [this, dev_id = s.device_id, next = !sel] {
                            controller_.set_audio_device_enabled(dev_id, next);
                            refresh_now();
                          });
      bx += bw + 8.0F;
    }
  }
  cy += chips_h;
  t.line(x, cy, x + w, cy, p.soft_hairline, 1.0F);

  cy = draw_toggle_row(t, x, cy, w, "路由时本机静音",
                       "启用后电脑音频输出至设备时静音本机扬声器；全部断开自动恢复",
                       state_.audio_mute_host, [this] {
                         controller_.set_audio_mute_host(!state_.audio_mute_host);
                         refresh_now();
                       });

  if (has_error) {
    t.line(x, cy, x + w, cy, p.soft_hairline, 1.0F);
    t.draw_text(state_.audio_error,
                D2D1::RectF(x + 16.0F, cy, x + w - 16.0F, cy + err_h),
                f_ui_10_.Get(), p.warning, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  }
  t.stroke_round(card, 16.0F, p.hairline, 1.0F);
  return y + card_h;
}

float StudioWindowController::draw_active_session_card(
    const RenderTarget& t, float x, float y, float w,
    const ActiveSessionView& s) {
  const ThemePalette& p = *t.theme;
  const float h = 88.0F;
  const bool is_sel = (state_.selected_link_id == s.link_id);
  const D2D1_RECT_F card = D2D1::RectF(x, y, x + w, y + h);
  t.fill_round(card, 16.0F, p.surface);
  draw_device_glyph(t, x + 14.0F, y + 10.0F, 32.0F, s.streaming || is_sel,
                    true);

  const float badge_w =
      std::ceil(res_.measure(s.badge, f_ui_10_b_.Get()).width) + 28.0F;
  const float row1_right_limit = x + w - 76.0F;
  const float name_left = x + 56.0F;
  const float name_max_w =
      std::max(80.0F, row1_right_limit - name_left - badge_w - 8.0F);
  const float name_w = std::min(
      name_max_w,
      std::ceil(res_.measure(s.device_name, f_ui_12_b_.Get()).width) + 4.0F);
  t.draw_text(s.device_name,
              D2D1::RectF(name_left, y + 10.0F, name_left + name_w, y + 38.0F),
              f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  draw_status_badge(t, name_left + name_w + 8.0F, y + 13.0F, s.badge,
                    tone_for_badge(s.badge), f_ui_10_b_.Get());

  draw_secondary_button(t, x + w - 66.0F, y + 10.0F, "断开", f_ui_11_b_.Get(),
                        [this, lid = s.link_id] {
                          controller_.disconnect_link(lid);
                          refresh_now();
                        }, 52.0F);

  t.line(x + 14.0F, y + 46.0F, x + w - 14.0F, y + 46.0F, p.soft_hairline, 1.0F);

  std::string sub = s.stream_summary;
  if (s.streaming && s.live_fps > 0) {
    char buf[64]{};
    const std::string rate_txt = format_bitrate_mbps(s.live_bitrate_mbps);
    if (!rate_txt.empty()) {
      std::snprintf(buf, sizeof(buf), "%d FPS · %s Mbps", s.live_fps,
                    rate_txt.c_str());
    } else {
      std::snprintf(buf, sizeof(buf), "%d FPS", s.live_fps);
    }
    if (!sub.empty()) sub += " · ";
    sub += buf;
  }
  if (s.display_id != 0) {
    if (!sub.empty()) sub += " · ";
    sub += "#" + std::to_string(s.display_id);
  }
  t.draw_text(sub.empty() ? s.state : sub,
              D2D1::RectF(x + 14.0F, y + 52.0F, x + w - 190.0F, y + 80.0F),
              f_mono_10_.Get(), s.streaming ? p.accent : p.ink_secondary,
              DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
              true);

  const DisplayPosition poses[] = {DisplayPosition::Right,
                                   DisplayPosition::Left, DisplayPosition::Top,
                                   DisplayPosition::Bottom};
  float bx = x + w - 180.0F;
  for (DisplayPosition pos : poses) {
    const D2D1_RECT_F pr = D2D1::RectF(bx, y + 54.0F, bx + 38.0F, y + 78.0F);
    const bool active = (s.position == pos);
    t.fill_round(pr, 8.0F, active ? p.accent_soft : p.subtle);
    t.stroke_round(pr, 8.0F, active ? p.accent_border : p.soft_hairline, 1.0F);
    t.draw_text(display_position_short_label(pos), pr,
                active ? f_ui_10_b_.Get() : f_ui_10_.Get(),
                active ? p.accent : p.ink_secondary,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const std::uint64_t lid = s.link_id;
    t.add_hit(pr, [this, lid, pos] {
      controller_.set_link_position(lid, pos);
      refresh_now();
    });
    bx += 42.0F;
  }

  t.stroke_round(card, 16.0F, is_sel ? p.accent_border : p.hairline,
                 is_sel ? 1.4F : 1.0F);
  t.add_hit(D2D1::RectF(x, y, x + w - 186.0F, y + h), [this, lid = s.link_id] {
    controller_.select_link(lid);
    refresh_now();
  });
  return y + h;
}

}  // namespace deskmate::windows::studio_ui

#endif
