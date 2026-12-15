#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

std::string StudioWindowController::topology_role_label(
    const TopologyDisplayItem& item) const {
  if (item.is_ghost_preview) return "副屏位置预览";
  if (item.is_deskmate_virtual) return "桌伴副屏虚拟屏";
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

  const float card_h = std::max(300.0F, h);
  const float canvas_h = card_h;
  const D2D1_RECT_F card = D2D1::RectF(x, y, x + w, y + card_h);
  t.fill_round(card, 20.0F, p.canvas);

  // Full-bleed recessed topology stage (Optional A: floating bottom-left status capsule)
  const D2D1_RECT_F canvas_rect =
      D2D1::RectF(x + 0.5F, y + 0.5F, x + w - 0.5F, y + canvas_h - 0.5F);
  const auto visible_canvas = intersect_rect(canvas_rect, right_viewport_rect_);
  topo_canvas_rect_ =
      visible_canvas.value_or(D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F));

  main_rt_->PushAxisAlignedClip(canvas_rect,
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

  const D2D1_COLOR_F dot_col =
      D2D1::ColorF(p.hairline.r, p.hairline.g, p.hairline.b, 0.55F);
  for (float gx = x + 16.0F; gx < x + w - 10.0F; gx += 22.0F) {
    for (float gy = y + 16.0F; gy < y + canvas_h - 10.0F; gy += 22.0F) {
      t.fill_circle(gx, gy, 0.8F, dot_col);
    }
  }

  const TopologyViewport vp =
      compute_topology_viewport(vp_src, w, canvas_h, 42.0);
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
      t.fill_round(grect, 18.0F,
                   D2D1::ColorF(p.accent_soft.r, p.accent_soft.g,
                                p.accent_soft.b,
                                topo_dragging_group_ ? 0.40F : 0.22F));
      t.stroke_round(grect, 18.0F, p.accent,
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

    const D2D1_COLOR_F fill =
        it->is_ghost_preview
            ? D2D1::ColorF(p.surface.r, p.surface.g, p.surface.b, 0.55F)
            : p.surface;

    D2D1_COLOR_F border = p.hairline;
    if (it->is_ghost_preview) {
      border = p.hairline;
    } else if (is_dragged || is_focused) {
      border = D2D1::ColorF(p.accent.r, p.accent.g, p.accent.b, 0.45F);
    } else if (is_in_group || it->is_deskmate_virtual) {
      border = p.accent_border;
    }

    if (is_dragged) {
      t.fill_round(D2D1::RectF(tr.left, tr.top + 3.0F, tr.right, tr.bottom + 5.0F),
                   14.0F,
                   D2D1::ColorF(0.0F, 0.0F, 0.0F, p.dark ? 0.34F : 0.12F));
    }
    t.fill_round(tr, 14.0F, fill);
    t.stroke_round(tr, 14.0F, border, 1.0F, it->is_ghost_preview);
    if (is_dragged || is_focused) {
      t.stroke_round(
          D2D1::RectF(tr.left - 3.5F, tr.top - 3.5F, tr.right + 3.5F,
                      tr.bottom + 3.5F),
          17.5F, p.accent, 2.0F);
    }

    // Centered Oink-style label inside display tile
    const float mid_y = (tr.top + tr.bottom) * 0.5F;
    const bool show_sub = (th >= 46.0F);
    const std::string title_line =
        (tw >= 64.0F)
            ? ("#" + std::to_string(it->index_number) + " " + it->name)
            : ("#" + std::to_string(it->index_number));
    const float title_y1 = show_sub ? (mid_y - 16.0F) : (mid_y - 9.0F);
    const float title_y2 = show_sub ? (mid_y + 1.0F) : (mid_y + 9.0F);
    t.draw_text(
        title_line, D2D1::RectF(tr.left + 8.0F, title_y1, tr.right - 8.0F, title_y2),
        f_ui_10_b_.Get(),
        it->is_ghost_preview ? p.ink_muted : p.ink,
        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

    if (show_sub) {
      std::string sub;
      if (it->is_ghost_preview) {
        sub = "拖动设定方位";
      } else if (it->streaming && it->live_fps > 0) {
        sub = std::to_string(it->live_fps) + " FPS";
      } else if (it->is_deskmate_virtual) {
        sub = "USB-C 副屏";
      } else if (it->is_primary) {
        sub = "主屏 · " + std::to_string(it->pixel_width) + "×" +
              std::to_string(it->pixel_height);
      } else {
        sub = std::to_string(it->pixel_width) + "×" +
              std::to_string(it->pixel_height);
      }
      t.draw_text(
          sub, D2D1::RectF(tr.left + 8.0F, mid_y + 2.0F, tr.right - 8.0F, mid_y + 17.0F),
          f_mono_9_.Get(),
          (it->is_deskmate_virtual && !it->is_ghost_preview && it->streaming)
              ? p.accent
              : p.ink_muted,
          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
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
               D2D1::ColorF(0.0F, 0.0F, 0.0F, p.dark ? 0.28F : 0.05F));
  t.fill_round(ref_btn, ref_h * 0.5F,
               t.is_hovered(ref_btn) ? p.subtle : p.surface);
  t.stroke_round(ref_btn, ref_h * 0.5F, p.hairline, 1.0F);
  draw_quiet_glyph(t, "refresh", ref_btn.left + 16.0F,
                   (ref_btn.top + ref_btn.bottom) * 0.5F, 13.0F,
                   t.is_hovered(ref_btn) ? p.ink : p.ink_secondary);
  t.draw_text("刷新拓扑",
              D2D1::RectF(ref_btn.left + 26.0F, ref_btn.top,
                          ref_btn.right - 8.0F, ref_btn.bottom),
              f_ui_10_b_.Get(),
              t.is_hovered(ref_btn) ? p.ink : p.ink_secondary,
              DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(ref_btn, [this] {
    controller_.refresh_displays();
    refresh_now();
  });

  // Floating bottom-left status capsule + HiDPI quick scale pill
  if (active_sel != nullptr) {
    const ActiveSessionView* sel_session = nullptr;
    if (active_sel->link_id != 0) {
      for (const auto& s : state_.active_sessions) {
        if (s.link_id == active_sel->link_id) {
          sel_session = &s;
          break;
        }
      }
    }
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
      if (sel_session != nullptr) {
        if (sel_session->quality_preset ==
            deskmate::protocol::StreamQualityPreset::TextSharp) {
          spec_txt += " · 文字清晰";
        }
        if (sel_session->max_bitrate_mbps > 0) {
          spec_txt +=
              " · " + std::to_string(sel_session->max_bitrate_mbps) + "M";
        }
        if (!sel_session->effective_color_space_label.empty()) {
          spec_txt += " · " + sel_session->effective_color_space_label;
        }
      }
    }
    const std::string pill_txt =
        "#" + std::to_string(active_sel->index_number) + " " +
        active_sel->name + " · " + spec_txt;
    const bool show_scale_pill =
        sel_session != nullptr && active_sel->is_deskmate_virtual &&
        !active_sel->is_ghost_preview &&
        sel_session->work_mode ==
            deskmate::protocol::WorkMode::ExtendedDisplay &&
        w >= 460.0F;
    const float scale_pill_w = show_scale_pill ? 136.0F : 0.0F;
    const float max_pw = std::max(
        140.0F, w - 28.0F - (show_scale_pill ? (scale_pill_w + 8.0F) : 0.0F));
    const float pill_w = std::min(
        max_pw, std::ceil(res_.measure(pill_txt, f_ui_11_.Get()).width) + 34.0F);
    const float pill_h = 28.0F;
    const float py = y + card_h - 14.0F - pill_h;
    const D2D1_RECT_F sp_r =
        D2D1::RectF(x + 14.0F, py, x + 14.0F + pill_w, py + pill_h);
    t.fill_round(D2D1::RectF(sp_r.left, sp_r.top + 2.0F, sp_r.right,
                             sp_r.bottom + 3.0F),
                 pill_h * 0.5F,
                 D2D1::ColorF(0.0F, 0.0F, 0.0F, p.dark ? 0.28F : 0.05F));
    t.fill_round(sp_r, pill_h * 0.5F, p.surface);
    t.stroke_round(sp_r, pill_h * 0.5F, p.hairline, 1.0F);
    const D2D1_COLOR_F dot_c =
        (topo_dragging_group_ || topo_swap_preview_ ||
         active_sel->is_deskmate_virtual)
            ? p.accent
            : p.ink_muted;
    t.fill_circle(sp_r.left + 13.0F, (sp_r.top + sp_r.bottom) * 0.5F, 3.0F,
                  dot_c);
    t.draw_text(
        pill_txt,
        D2D1::RectF(sp_r.left + 22.0F, sp_r.top, sp_r.right - 10.0F,
                    sp_r.bottom),
        f_ui_11_.Get(),
        (topo_dragging_group_ || topo_swap_preview_) ? p.accent : p.ink,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

    if (show_scale_pill) {
      const D2D1_RECT_F sc_r =
          D2D1::RectF(sp_r.right + 8.0F, py,
                      sp_r.right + 8.0F + scale_pill_w, py + pill_h);
      t.fill_round(D2D1::RectF(sc_r.left, sc_r.top + 2.0F, sc_r.right,
                               sc_r.bottom + 3.0F),
                   pill_h * 0.5F,
                   D2D1::ColorF(0.0F, 0.0F, 0.0F, p.dark ? 0.28F : 0.05F));
      t.fill_round(sc_r, pill_h * 0.5F, p.surface);
      t.stroke_round(sc_r, pill_h * 0.5F, p.hairline, 1.0F);

      std::vector<int> avail = sel_session->available_dpi_scale_percents;
      if (avail.empty()) {
        avail = {100, 125, 150, 175, 200, 225, 250, 300};
      }
      const int cur_pct = sel_session->current_dpi_scale_percent > 0
                              ? sel_session->current_dpi_scale_percent
                              : 100;
      int cur_idx = 0;
      int best_diff = std::abs(avail[0] - cur_pct);
      for (int i = 1; i < static_cast<int>(avail.size()); ++i) {
        const int diff = std::abs(avail[static_cast<std::size_t>(i)] - cur_pct);
        if (diff < best_diff) {
          best_diff = diff;
          cur_idx = i;
        }
      }
      const bool can_dec = (cur_idx > 0);
      const bool can_inc = (cur_idx + 1 < static_cast<int>(avail.size()));
      const float btn_w = 28.0F;
      const D2D1_RECT_F dec_r =
          D2D1::RectF(sc_r.left + 3.0F, sc_r.top + 3.0F,
                      sc_r.left + 3.0F + btn_w, sc_r.bottom - 3.0F);
      const D2D1_RECT_F inc_r =
          D2D1::RectF(sc_r.right - 3.0F - btn_w, sc_r.top + 3.0F,
                      sc_r.right - 3.0F, sc_r.bottom - 3.0F);
      const D2D1_RECT_F mid_r =
          D2D1::RectF(dec_r.right + 2.0F, sc_r.top + 3.0F,
                      inc_r.left - 2.0F, sc_r.bottom - 3.0F);
      const float r_btn = (pill_h - 6.0F) * 0.5F;

      if (can_dec && t.is_hovered(dec_r)) {
        t.fill_round(dec_r, r_btn, p.row_hover);
      }
      t.draw_text("-", dec_r, f_ui_12_b_.Get(),
                  can_dec ? p.ink : p.hairline,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      if (can_dec) {
        const int prev_pct = avail[static_cast<std::size_t>(cur_idx - 1)];
        t.add_hit(dec_r, [this, lid = sel_session->link_id, prev_pct] {
          controller_.set_link_scale_percent(lid, prev_pct);
          refresh_now();
        });
      }

      if (t.is_hovered(mid_r)) {
        t.fill_round(mid_r, r_btn, p.row_hover);
      }
      t.draw_text("缩放 " + std::to_string(cur_pct) + "%", mid_r,
                  f_mono_10_.Get(), p.accent,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      t.add_hit(mid_r, [this, lid = sel_session->link_id] {
        controller_.set_link_scale_percent(lid, 0);
        refresh_now();
      });

      if (can_inc && t.is_hovered(inc_r)) {
        t.fill_round(inc_r, r_btn, p.row_hover);
      }
      t.draw_text("+", inc_r, f_ui_12_b_.Get(),
                  can_inc ? p.ink : p.hairline,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      if (can_inc) {
        const int next_pct = avail[static_cast<std::size_t>(cur_idx + 1)];
        t.add_hit(inc_r, [this, lid = sel_session->link_id, next_pct] {
          controller_.set_link_scale_percent(lid, next_pct);
          refresh_now();
        });
      }
    }
  }

  main_rt_->PopAxisAlignedClip();

  t.stroke_round(card, 20.0F, p.hairline, 1.0F);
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
    t.fill_round(c, 18.0F, p.subtle);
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
    t.fill_round(c, 18.0F, p.warning_wash);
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
    t.fill_round(c, 18.0F, p.subtle);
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
    t.fill_round(c, 18.0F, p.warning_wash);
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
    const bool suggest_usbdk =
        state_.candidate_driver_missing && !state_.usbdk_installed;
    const bool bundled_usbdk = state_.has_bundled_usbdk || has_bundled_usbdk();
    const bool has_helper = state_.has_wdi_bind_helper;
    const bool bundled_zadig = has_bundled_zadig();
    std::string title;
    std::string hint;
    if (suggest_usbdk) {
      title = "需要开启 USB 调试或安装 UsbDk 驱动";
      if (!state_.usbdk_install_message.empty()) {
        hint = state_.usbdk_install_message;
      } else {
        hint =
            "检测到安卓设备处于常规 USB 模式（如 MIDI/MTP/仅充电）。可在手机上打开「USB 调试」立即连接，或点击「一键安装 UsbDk」实现免调试即插即用。";
      }
    } else {
      title = "需要绑定 WinUSB 驱动以接管 AOA 接口";
      if (!state_.winusb_bind_message.empty()) {
        hint = state_.winusb_bind_message;
      } else if (has_helper) {
        hint =
            "检测到设备已进入 AOA 模式但缺少 WinUSB 驱动，点击「一键绑定 WinUSB」即可自动完成配置（仅作用于 18D1:2D0x 配件接口）。";
      } else if (!state_.driver_hint.empty()) {
        hint = state_.driver_hint;
      } else {
        hint =
            "请用 Zadig 为 Android Accessory (18D1:2D0x) 接口安装 WinUSB 驱动，或安装 UsbDk 后重试。";
      }
    }
    const float btn_reserve =
        (suggest_usbdk || has_helper) ? 236.0F : 216.0F;
    const float hint_h = std::max(
        22.0F,
        std::ceil(res_.measure(hint, f_ui_11_.Get(),
                               std::max(160.0F, w - btn_reserve - 16.0F))
                      .height));
    const float card_h = std::max(68.0F, 38.0F + hint_h);
    const D2D1_RECT_F c = D2D1::RectF(x, y, x + w, y + card_h);
    t.fill_round(c, 18.0F, p.warning_wash);
    t.draw_text(title,
                D2D1::RectF(x + 16.0F, y + 10.0F, x + w - btn_reserve, y + 28.0F),
                f_ui_12_b_.Get(), p.ink);
    t.draw_text(hint,
                D2D1::RectF(x + 16.0F, y + 30.0F, x + w - btn_reserve,
                            y + card_h - 8.0F),
                f_ui_11_.Get(), p.ink_secondary);
    const float btn_y = y + (card_h - 30.0F) * 0.5F;
    if (suggest_usbdk) {
      draw_secondary_button(t, x + w - 222.0F, btn_y, "重试", f_ui_11_.Get(),
                            [this] {
                              controller_.retry();
                              refresh_now();
                            }, 62.0F);
      draw_primary_button(
          t, x + w - 152.0F, btn_y - 1.0F,
          state_.usbdk_installing
              ? "安装中…"
              : (bundled_usbdk ? "一键安装 UsbDk" : "获取 UsbDk"),
          f_ui_11_b_.Get(),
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
          136.0F);
    } else if (has_helper) {
      draw_secondary_button(t, x + w - 222.0F, btn_y, "重试", f_ui_11_.Get(),
                            [this] {
                              controller_.retry();
                              refresh_now();
                            }, 62.0F);
      draw_primary_button(
          t, x + w - 152.0F, btn_y - 1.0F,
          state_.winusb_binding ? "绑定中…" : "一键绑定 WinUSB",
          f_ui_11_b_.Get(),
          [this] {
            if (!state_.winusb_binding) {
              controller_.bind_winusb_driver();
              refresh_now();
            }
          },
          136.0F);
    } else {
      draw_secondary_button(t, x + w - 202.0F, btn_y,
                            bundled_zadig ? "启动 Zadig" : "获取 Zadig",
                            f_ui_11_b_.Get(), [] { launch_zadig_or_web(); },
                            96.0F);
      draw_primary_button(t, x + w - 96.0F, btn_y - 1.0F, "重试",
                          f_ui_12_.Get(), [this] {
                            controller_.retry();
                            refresh_now();
                          }, 80.0F);
    }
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
    t.fill_round(c, 18.0F, p.warning_wash);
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
  } else if (!state_.fault_kind.empty() && state_.fault_kind != "none" &&
             !state_.fault_title.empty()) {
    const float btn_w = (state_.fault_action == "kill_occupied_process" ||
                         state_.fault_action == "copy_diagnostic")
                            ? 142.0F
                            : 108.0F;
    const float text_w = std::max(160.0F, w - btn_w - 40.0F);
    const float msg_h = std::max(
        20.0F,
        std::ceil(res_.measure(state_.fault_message, f_ui_11_.Get(), text_w)
                      .height));
    const float card_h = std::max(66.0F, 38.0F + msg_h);
    const D2D1_RECT_F c = D2D1::RectF(x, y, x + w, y + card_h);
    t.fill_round(c, 18.0F,
                 state_.fault_is_warning ? p.warning_wash : p.surface);
    if (!state_.fault_is_warning) {
      t.stroke_round(c, 18.0F, p.hairline, 1.0F);
    }
    t.draw_text(state_.fault_title,
                D2D1::RectF(x + 16.0F, y + 10.0F, x + w - btn_w - 24.0F,
                            y + 28.0F),
                f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    t.draw_text(state_.fault_message,
                D2D1::RectF(x + 16.0F, y + 30.0F, x + w - btn_w - 24.0F,
                            y + card_h - 8.0F),
                f_ui_11_.Get(), p.ink_secondary);
    const float btn_y = y + (card_h - 30.0F) * 0.5F;
    const float btn_x = x + w - btn_w - 16.0F;
    if (state_.fault_action == "bind_winusb") {
      draw_primary_button(
          t, btn_x, btn_y,
          state_.winusb_binding ? "绑定中…" : state_.fault_action_label,
          f_ui_11_b_.Get(),
          [this] {
            if (!state_.winusb_binding) {
              controller_.bind_winusb_driver();
              refresh_now();
            }
          },
          btn_w);
    } else if (state_.fault_action == "kill_occupied_process") {
      draw_primary_button(
          t, btn_x, btn_y,
          state_.usb_conflicts_resolving ? "关闭中…" : state_.fault_action_label,
          f_ui_11_b_.Get(),
          [this] {
            if (!state_.usb_conflicts_resolving) {
              controller_.resolve_usb_conflicts();
              refresh_now();
            }
          },
          btn_w);
    } else if (state_.fault_action == "copy_diagnostic") {
      draw_primary_button(
          t, btn_x, btn_y,
          copied_summary_feedback_ ? "已复制摘要" : "复制诊断摘要",
          f_ui_11_b_.Get(),
          [this] {
            const std::string text = !state_.fault_summary.empty()
                                         ? state_.fault_summary
                                         : controller_.diagnostic_text();
            copy_to_clipboard(main_hwnd_, text);
            copied_summary_feedback_ = true;
            SetTimer(main_hwnd_, kTimerCopySummaryResetId, 1800, nullptr);
            InvalidateRect(main_hwnd_, nullptr, FALSE);
          },
          btn_w);
    } else {
      const std::string label = !state_.fault_action_label.empty()
                                    ? state_.fault_action_label
                                    : std::string("重新连接");
      if (state_.fault_is_warning) {
        draw_primary_button(t, btn_x, btn_y, label, f_ui_12_.Get(),
                            [this] {
                              controller_.retry();
                              refresh_now();
                            },
                            btn_w);
      } else {
        draw_secondary_button(t, btn_x, btn_y, label, f_ui_11_b_.Get(),
                              [this] {
                                controller_.retry();
                                refresh_now();
                              },
                              btn_w);
      }
    }
    y += card_h + 12.0F;
  } else if (state_.can_retry) {
    const D2D1_RECT_F c = D2D1::RectF(x, y, x + w, y + 58.0F);
    t.fill_round(c, 18.0F, p.surface);
    t.stroke_round(c, 18.0F, p.hairline, 1.0F);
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

  // USB Conflict Process Callout: primary PortOccupied fault card handles
  // real busy errors; keep this secondary callout only for explicit resolution
  // feedback messages so running adb.exe/hdc.exe never triggers false warnings
  // on the main overview when port_busy_error == false.
  if (state_.service_running && state_.active_sessions.empty() &&
      state_.fault_kind != "port_occupied" &&
      !state_.usb_conflicts_message.empty()) {
    const bool has_conflicts = !state_.usb_conflicts.empty();
    const std::string title =
        has_conflicts ? "检测到进程可能正在占用 USB 端口" : "USB 端口冲突处理结果";
    const std::string detail =
        !state_.usb_conflicts_message.empty()
            ? state_.usb_conflicts_message
            : ("正在运行：" + format_usb_conflict_names(state_.usb_conflicts) +
               "。关闭后即可由桌伴副屏接管设备。");
    const float btn_reserve = has_conflicts ? 196.0F : 96.0F;
    const float detail_h = std::max(
        22.0F,
        std::ceil(res_.measure(detail, f_ui_11_.Get(),
                               std::max(160.0F, w - btn_reserve - 16.0F))
                      .height));
    const float card_h = std::max(64.0F, 36.0F + detail_h);
    const D2D1_RECT_F cc = D2D1::RectF(x, y, x + w, y + card_h);
    t.fill_round(cc, 18.0F, has_conflicts ? p.warning_wash : p.subtle);
    t.draw_text(title,
                D2D1::RectF(x + 16.0F, y + 10.0F, x + w - btn_reserve, y + 28.0F),
                f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    t.draw_text(detail,
                D2D1::RectF(x + 16.0F, y + 30.0F, x + w - btn_reserve,
                            y + card_h - 8.0F),
                f_ui_11_.Get(), p.ink_secondary);
    const float btn_y = y + (card_h - 30.0F) * 0.5F;
    if (has_conflicts) {
      draw_secondary_button(t, x + w - 184.0F, btn_y, "忽略", f_ui_11_.Get(),
                            [this] {
                              controller_.dismiss_usb_conflicts();
                              refresh_now();
                            }, 58.0F);
      draw_primary_button(
          t, x + w - 118.0F, btn_y - 1.0F,
          state_.usb_conflicts_resolving ? "关闭中…" : "一键关闭",
          f_ui_11_b_.Get(),
          [this] {
            if (!state_.usb_conflicts_resolving) {
              controller_.resolve_usb_conflicts();
              refresh_now();
            }
          },
          102.0F);
    } else {
      draw_secondary_button(t, x + w - 84.0F, btn_y, "知道了", f_ui_11_.Get(),
                            [this] {
                              controller_.dismiss_usb_conflicts();
                              refresh_now();
                            }, 68.0F);
    }
    y += card_h + 12.0F;
  }

  // UIPI Elevated Window Callout (shown when non-elevated host is streaming
  // and input to an elevated target window was blocked)
  if (state_.service_running && !state_.active_sessions.empty() &&
      !state_.is_elevated && state_.uipi_prompt_visible) {
    const std::string& title =
        state_.uipi_prompt_title.empty()
            ? std::string("检测到管理员权限窗口拦截触控 / 键鼠输入")
            : state_.uipi_prompt_title;
    const std::string& detail =
        !state_.uipi_relaunch_message.empty()
            ? state_.uipi_relaunch_message
            : state_.uipi_prompt_detail;
    const float btn_reserve = 206.0F;
    const float detail_h = std::max(
        22.0F,
        std::ceil(res_.measure(detail, f_ui_11_.Get(),
                               std::max(160.0F, w - btn_reserve - 16.0F))
                      .height));
    const float card_h = std::max(64.0F, 36.0F + detail_h);
    const D2D1_RECT_F uc = D2D1::RectF(x, y, x + w, y + card_h);
    t.fill_round(uc, 18.0F, p.warning_wash);
    t.draw_text(title,
                D2D1::RectF(x + 16.0F, y + 10.0F, x + w - btn_reserve,
                            y + 28.0F),
                f_ui_12_b_.Get(), p.ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    t.draw_text(detail,
                D2D1::RectF(x + 16.0F, y + 30.0F, x + w - btn_reserve,
                            y + card_h - 8.0F),
                f_ui_11_.Get(), p.ink_secondary);
    const float btn_y = y + (card_h - 30.0F) * 0.5F;
    draw_secondary_button(t, x + w - 194.0F, btn_y, "忽略", f_ui_11_.Get(),
                          [this] {
                            controller_.dismiss_uipi_prompt();
                            refresh_now();
                          },
                          58.0F);
    const bool busy =
        state_.uipi_relaunch_in_progress || state_.elevated_restart_requested;
    draw_primary_button(
        t, x + w - 128.0F, btn_y - 1.0F,
        busy ? "请求中…" : "以管理员重启", f_ui_11_b_.Get(),
        [this] {
          if (!state_.uipi_relaunch_in_progress &&
              !state_.elevated_restart_requested) {
            HostController* ctrl = &controller_;
            std::thread([ctrl] {
              std::string msg;
              (void)ctrl->request_elevated_restart(msg);
            }).detach();
          }
        },
        112.0F);
    y += card_h + 12.0F;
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
      t.fill_round(uc, 18.0F, p.accent_soft);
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
    t.fill_round(ac, 16.0F, p.warning_wash);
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
