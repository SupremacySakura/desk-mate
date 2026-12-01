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

std::vector<std::uint32_t> StudioWindowController::selected_group_display_ids(
    const std::vector<TopologyDisplayItem>& items) const {
  std::vector<std::uint32_t> ids;
  for (const auto& d : items) {
    if (topo_selected_device_link_id_ == 0) {
      if (!d.is_deskmate_virtual && !d.is_ghost_preview) {
        ids.push_back(d.id);
      }
    } else if (d.link_id == topo_selected_device_link_id_) {
      ids.push_back(d.id);
    }
  }
  return ids;
}

float StudioWindowController::draw_topology_card(const RenderTarget& t, float x,
                                                 float y, float w, float h) {
  const ThemePalette& p = *t.theme;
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
  const bool is_dragging_any = topo_dragging_ || topo_dragging_group_;
  const std::vector<TopologyDisplayItem>& items =
      (is_dragging_any && !topo_preview_.empty()) ? topo_preview_ : base_items;
  const std::vector<TopologyDisplayItem>& vp_src =
      (is_dragging_any && !topo_drag_start_.empty()) ? topo_drag_start_ : items;

  const auto group_ids = selected_group_display_ids(items);
  auto in_group = [&](std::uint32_t id) {
    return std::find(group_ids.begin(), group_ids.end(), id) != group_ids.end();
  };

  const TopologyDisplayItem* active_sel = nullptr;
  if (topo_selected_display_id_ != 0) {
    for (const auto& it : items) {
      if (it.id == topo_selected_display_id_) {
        active_sel = &it;
        break;
      }
    }
  }
  if (active_sel == nullptr) {
    for (const auto& it : items) {
      if (in_group(it.id)) {
        active_sel = &it;
        break;
      }
    }
  }
  if (active_sel == nullptr && !items.empty()) {
    for (const auto& it : items) {
      if (it.is_primary) {
        active_sel = &it;
        break;
      }
    }
    if (active_sel == nullptr) active_sel = &items.front();
  }

  const float footer_h = 38.0F;
  const float card_h = std::max(300.0F, h);
  const float canvas_h = std::max(240.0F, card_h - footer_h);
  const D2D1_RECT_F card = D2D1::RectF(x, y, x + w, y + card_h);
  t.fill_round(card, 16.0F, p.surface);

  // Full-bleed recessed topology canvas (NO top title bar, matching Oink!)
  const D2D1_RECT_F canvas_rect =
      D2D1::RectF(x + 0.5F, y + 0.5F, x + w - 0.5F, y + canvas_h);
  const auto visible_canvas = intersect_rect(canvas_rect, right_viewport_rect_);
  topo_canvas_rect_ =
      visible_canvas.value_or(D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F));

  main_rt_->PushAxisAlignedClip(canvas_rect,
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  t.fill_round(D2D1::RectF(x + 0.5F, y + 0.5F, x + w - 0.5F, y + canvas_h + 16.0F),
               15.5F, p.canvas);

  for (float gx = x + 14.0F; gx < x + w - 10.0F; gx += 16.0F) {
    for (float gy = y + 14.0F; gy < y + canvas_h - 10.0F; gy += 16.0F) {
      t.fill_circle(gx, gy, 0.85F, p.hairline);
    }
  }

  const TopologyViewport vp =
      compute_topology_viewport(vp_src, w, canvas_h, 30.0);
  topo_viewport_ = vp;

  if (is_dragging_any) {
    const D2D1_COLOR_F gcol = topo_swap_preview_ ? p.warning : p.accent;
    for (const auto& g : topo_guides_) {
      if (g.is_horizontal) {
        const float gy = y + static_cast<float>(vp.to_canvas_y(g.pos));
        t.line(x + static_cast<float>(vp.to_canvas_x(g.start)), gy,
               x + static_cast<float>(vp.to_canvas_x(g.end)), gy, gcol, 1.2F,
               true);
      } else {
        const float gx = x + static_cast<float>(vp.to_canvas_x(g.pos));
        t.line(gx, y + static_cast<float>(vp.to_canvas_y(g.start)), gx,
               y + static_cast<float>(vp.to_canvas_y(g.end)), gcol, 1.2F, true);
      }
    }
  }

  // Oink-style dashed bounding box for a multi-display device (>= 2 screens)
  topo_group_box_valid_ = false;
  if (group_ids.size() >= 2) {
    float g_min_x = 1e9F;
    float g_min_y = 1e9F;
    float g_max_x = -1e9F;
    float g_max_y = -1e9F;
    int count_found = 0;
    for (const auto& it : items) {
      if (!in_group(it.id)) continue;
      const float tw = std::max(44.0F, static_cast<float>(it.width * vp.scale));
      const float th =
          std::max(32.0F, static_cast<float>(it.height * vp.scale));
      const float tx = x + static_cast<float>(vp.to_canvas_x(it.x));
      const float ty = y + static_cast<float>(vp.to_canvas_y(it.y));
      g_min_x = std::min(g_min_x, tx);
      g_min_y = std::min(g_min_y, ty);
      g_max_x = std::max(g_max_x, tx + tw);
      g_max_y = std::max(g_max_y, ty + th);
      ++count_found;
    }
    if (count_found >= 2) {
      const D2D1_RECT_F grect = D2D1::RectF(g_min_x - 12.0F, g_min_y - 12.0F,
                                            g_max_x + 12.0F, g_max_y + 12.0F);
      topo_group_box_rect_ = grect;
      topo_group_box_valid_ = true;
      t.fill_round(grect, 16.0F,
                   D2D1::ColorF(p.accent_soft.r, p.accent_soft.g,
                                p.accent_soft.b,
                                topo_dragging_group_ ? 0.42F : 0.24F));
      t.stroke_round(grect, 16.0F, p.accent,
                     topo_dragging_group_ ? 1.8F : 1.4F, true);

      const std::string pill_txt =
          "拖动整组 · " + std::to_string(count_found) + " 屏";
      const float pill_w =
          std::ceil(res_.measure(pill_txt, f_ui_10_.Get()).width) + 18.0F;
      const D2D1_RECT_F handle = D2D1::RectF(
          grect.left + 10.0F, grect.top - 10.0F,
          grect.left + 10.0F + pill_w, grect.top + 10.0F);
      t.fill_round(handle, 10.0F, p.surface);
      t.stroke_round(handle, 10.0F, p.accent_border, 1.0F);
      t.draw_text(pill_txt, handle, f_ui_10_.Get(), p.accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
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
    const float ty = y + static_cast<float>(vp.to_canvas_y(it->y));
    const D2D1_RECT_F tr = D2D1::RectF(tx, ty, tx + tw, ty + th);
    if (const auto vis_tr = intersect_rect(tr, topo_canvas_rect_);
        vis_tr.has_value()) {
      topo_tile_rects_.push_back({it->id, *vis_tr});
    }

    const bool is_dragged =
        (topo_dragging_ && it->id == topo_drag_candidate_id_) ||
        (topo_dragging_group_ && in_group(it->id));
    const bool is_focused = (active_sel != nullptr && active_sel->id == it->id);
    const bool is_in_group = in_group(it->id);
    const bool is_sel = is_focused || is_in_group;

    D2D1_COLOR_F fill = p.surface;
    if (it->is_ghost_preview) {
      fill = p.canvas;
    } else if (is_focused || (it->is_deskmate_virtual && it->streaming)) {
      fill = p.accent_soft;
    } else if (is_in_group) {
      fill = D2D1::ColorF(p.accent_soft.r, p.accent_soft.g, p.accent_soft.b,
                          0.55F);
    }

    D2D1_COLOR_F border = p.hairline;
    if (is_dragged || is_focused) {
      border = p.accent;
    } else if (is_in_group) {
      border = p.accent_border;
    } else if (it->is_deskmate_virtual && !it->is_ghost_preview) {
      border = it->streaming ? p.accent : p.accent_border;
    }
    const float bw =
        (is_dragged || is_focused) ? 2.0F : (is_in_group ? 1.3F : 1.0F);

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

  // Floating top-right "刷新拓扑" capsule inside the topology canvas (Oink-style)
  const float ref_w = 88.0F;
  const float ref_h = 28.0F;
  const D2D1_RECT_F ref_btn =
      D2D1::RectF(x + w - 14.0F - ref_w, y + 14.0F, x + w - 14.0F,
                  y + 14.0F + ref_h);
  topo_refresh_btn_rect_ = ref_btn;
  t.fill_round(D2D1::RectF(ref_btn.left, ref_btn.top + 2.0F, ref_btn.right,
                           ref_btn.bottom + 3.0F),
               ref_h * 0.5F,
               D2D1::ColorF(0.0F, 0.0F, 0.0F, p.dark ? 0.28F : 0.06F));
  t.fill_round(ref_btn, ref_h * 0.5F,
               t.is_hovered(ref_btn) ? p.subtle : p.surface);
  t.stroke_round(ref_btn, ref_h * 0.5F, p.hairline, 1.0F);
  draw_quiet_glyph(t, "refresh", ref_btn.left + 16.0F,
                   (ref_btn.top + ref_btn.bottom) * 0.5F, 13.0F,
                   p.ink_secondary);
  t.draw_text("刷新拓扑",
              D2D1::RectF(ref_btn.left + 26.0F, ref_btn.top,
                          ref_btn.right - 8.0F, ref_btn.bottom),
              f_ui_10_b_.Get(), p.ink_secondary, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(ref_btn, [this] {
    controller_.refresh_displays();
    refresh_now();
  });

  main_rt_->PopAxisAlignedClip();

  // Bottom coordinate / status strip inside the rounded topology card
  const float fy = y + canvas_h;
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
    std::string spec_txt;
    if (topo_dragging_group_) {
      spec_txt = "正在整体移动 " + std::to_string(topo_drag_group_ids_.size()) +
                 " 块屏幕";
    } else if (topo_swap_preview_) {
      spec_txt = "松手交换两块屏幕顺序";
    } else if (active_sel->is_ghost_preview) {
      spec_txt = !state_.stream_summary.empty()
                     ? state_.stream_summary
                     : (state_.auto_virtual_display ? "自动匹配设备比例"
                                                    : state_.source);
    } else {
      spec_txt = std::to_string(active_sel->pixel_width) + "×" +
                 std::to_string(active_sel->pixel_height) + " @ " +
                 std::to_string(active_sel->refresh_hz) + "Hz";
    }
    t.draw_text(spec_txt,
                D2D1::RectF(x + w - 216.0F, fy, x + w - 16.0F, fy + footer_h),
                f_mono_10_.Get(),
                (topo_dragging_group_ || topo_swap_preview_) ? p.accent
                                                             : p.ink_secondary,
                DWRITE_TEXT_ALIGNMENT_TRAILING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  }

  t.stroke_round(card, 16.0F, p.hairline, 1.0F);
  return y + card_h;
}

float StudioWindowController::draw_home_canvas_pane(const RenderTarget& t,
                                                    float x, float y, float w,
                                                    float h) {
  const ThemePalette& p = *t.theme;
  const float start_y = y;

  // Contextual Callout Card (only when action is needed)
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
                f_ui_11_.Get(), p.ink_secondary, DWRITE_TEXT_ALIGNMENT_LEADING,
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
                D2D1::RectF(x + 16.0F, y + 10.0F, x + w - 110.0F, y + 28.0F),
                f_ui_12_b_.Get(), p.ink);
    t.draw_text("该设备已在左侧离线列表中设为禁止连接，可通过「更多」重新允许。",
                D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 110.0F, y + 48.0F),
                f_ui_11_.Get(), p.ink_secondary, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    draw_secondary_button(t, x + w - 98.0F, y + 15.0F, "刷新设备",
                          f_ui_11_b_.Get(), [this] {
                            controller_.refresh_devices();
                            refresh_now();
                          }, 82.0F);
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
                f_ui_11_.Get(), p.ink_secondary, DWRITE_TEXT_ALIGNMENT_LEADING,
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
                f_ui_11_.Get(), p.ink_secondary, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    draw_primary_button(t, x + w - 110.0F, y + 14.0F, "重新连接",
                        f_ui_12_.Get(), [this] {
                          controller_.reconnect_device();
                          refresh_now();
                        }, 94.0F);
    y += 72.0F;
  } else if (state_.driver_missing && state_.active_sessions.empty()) {
    const bool bundled_zadig = has_bundled_zadig();
    const std::string hint =
        !state_.driver_hint.empty()
            ? state_.driver_hint
            : "请用 Zadig 为 Android Accessory (18D1:2D0x) 接口安装 WinUSB 驱动，或安装 UsbDk 后重试。";
    const float hint_h = std::max(
        22.0F,
        std::ceil(res_.measure(hint, f_ui_11_.Get(),
                               std::max(160.0F, w - 230.0F))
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
                          f_ui_11_b_.Get(), [] { launch_zadig_or_web(); },
                          96.0F);
    draw_primary_button(t, x + w - 96.0F, btn_y - 1.0F, "重试", f_ui_12_.Get(),
                        [this] {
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
    const float sub_h = std::max(
        22.0F, std::ceil(res_.measure(sub, f_ui_11_.Get(), sub_w).height));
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
    draw_secondary_button(t, x + w - 244.0F, btn_y, "用物理屏", f_ui_11_.Get(),
                          [this] {
                            controller_.set_auto_virtual_display(false);
                            reset_topology_interaction();
                            root_mode_ = RootMode::Settings;
                            settings_section_ = SettingsSection::Display;
                            right_scroll_y_ = 0.0F;
                            refresh_now();
                          }, 76.0F);
    draw_secondary_button(t, x + w - 160.0F, btn_y, "重试", f_ui_11_.Get(),
                          [this] {
                            controller_.retry();
                            refresh_now();
                          }, 58.0F);
    draw_primary_button(t, x + w - 94.0F, btn_y - 1.0F,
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

  // Update Banner (when update is available / in progress)
  {
    const auto& u = state_.update;
    const bool update_active =
        (u.phase == UpdatePhase::Available ||
         u.phase == UpdatePhase::Downloading ||
         u.phase == UpdatePhase::Verifying ||
         u.phase == UpdatePhase::Installing);
    if (update_active) {
      const D2D1_RECT_F uc = D2D1::RectF(x, y, x + w, y + 58.0F);
      t.fill_round(uc, 16.0F, p.accent_soft);
      t.stroke_round(uc, 16.0F, p.accent_border, 1.0F);
      const std::string title = u.available_version.empty()
                                    ? "软件更新"
                                    : ("发现新版本 v" + u.available_version);
      t.draw_text(title,
                  D2D1::RectF(x + 16.0F, y + 10.0F, x + w - 200.0F, y + 28.0F),
                  f_ui_12_b_.Get(), p.ink);
      t.draw_text(u.status_text,
                  D2D1::RectF(x + 16.0F, y + 30.0F, x + w - 200.0F, y + 48.0F),
                  f_ui_11_.Get(), p.ink_secondary,
                  DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
      if (u.phase == UpdatePhase::Available) {
        draw_secondary_button(t, x + w - 190.0F, y + 14.0F, "前往更新",
                              f_ui_11_.Get(), [this] {
                                reset_topology_interaction();
                                root_mode_ = RootMode::Settings;
                                settings_section_ = SettingsSection::Updates;
                                right_scroll_y_ = 0.0F;
                                InvalidateRect(main_hwnd_, nullptr, FALSE);
                              }, 78.0F);
        draw_primary_button(t, x + w - 104.0F, y + 13.0F, "立即更新",
                            f_ui_12_.Get(), [this] {
                              controller_.install_available_update();
                              refresh_now();
                            }, 88.0F);
      } else {
        const int pct = static_cast<int>(std::lround(u.progress * 100.0));
        t.draw_text(std::to_string(pct) + "%",
                    D2D1::RectF(x + w - 76.0F, y + 17.0F, x + w - 16.0F,
                                y + 41.0F),
                    f_mono_11_b_.Get(), p.accent,
                    DWRITE_TEXT_ALIGNMENT_TRAILING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
      y += 70.0F;
    }
  }

  // Audio Error Callout (if any)
  if (!state_.audio_error.empty()) {
    const D2D1_RECT_F ac = D2D1::RectF(x, y, x + w, y + 38.0F);
    t.fill_round(ac, 14.0F, p.warning_wash);
    t.stroke_round(ac, 14.0F, p.warning_border, 1.0F);
    t.draw_text("音频路由提示：" + state_.audio_error,
                D2D1::RectF(x + 14.0F, y, x + w - 14.0F, y + 38.0F),
                f_ui_11_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    y += 50.0F;
  }

  // Full-height Minimalist Oink Topology Canvas
  const float used_h = y - start_y;
  const float topo_h = std::max(300.0F, h - used_h);
  return draw_topology_card(t, x, y, w, topo_h);
}

}  // namespace deskmate::windows::studio_ui

#endif
