#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

namespace {

void fill_gradient_tile(const RenderTarget& t, const D2D1_RECT_F& tr,
                        float radius, D2D1_COLOR_F c0, D2D1_COLOR_F c1,
                        D2D1_COLOR_F c2) {
  const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(tr, radius, radius);
  const D2D1_GRADIENT_STOP stops[3] = {
      {0.0F, c0},
      {0.52F, c1},
      {1.0F, c2},
  };
  ComPtr<ID2D1GradientStopCollection> sc;
  if (SUCCEEDED(t.rt->CreateGradientStopCollection(stops, 3,
                                                   sc.GetAddressOf()))) {
    ComPtr<ID2D1LinearGradientBrush> lgb;
    const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lgp =
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(tr.left, tr.top),
                                            D2D1::Point2F(tr.right, tr.bottom));
    if (SUCCEEDED(
            t.rt->CreateLinearGradientBrush(lgp, sc.Get(), lgb.GetAddressOf()))) {
      t.rt->FillRoundedRectangle(rr, lgb.Get());
    } else {
      t.fill_round(tr, radius, c1);
    }
  } else {
    t.fill_round(tr, radius, c1);
  }

  // Subtle top radial soft glow (matches macOS PR-6 StudioTheme wallpaper sheen)
  const D2D1_GRADIENT_STOP glow_stops[2] = {
      {0.0F, rgb(0xFFFFFF, 0.16F)},
      {1.0F, rgb(0xFFFFFF, 0.0F)},
  };
  ComPtr<ID2D1GradientStopCollection> gsc;
  if (SUCCEEDED(t.rt->CreateGradientStopCollection(glow_stops, 2,
                                                   gsc.GetAddressOf()))) {
    const float tw = std::max(1.0F, tr.right - tr.left);
    const float th = std::max(1.0F, tr.bottom - tr.top);
    const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES rgp =
        D2D1::RadialGradientBrushProperties(
            D2D1::Point2F(tr.left + tw * 0.5F, tr.top + th * 0.14F),
            D2D1::Point2F(0.0F, 0.0F), tw * 0.65F, th * 0.58F);
    ComPtr<ID2D1RadialGradientBrush> rgb_brush;
    if (SUCCEEDED(t.rt->CreateRadialGradientBrush(rgp, gsc.Get(),
                                                  rgb_brush.GetAddressOf()))) {
      t.rt->FillRoundedRectangle(rr, rgb_brush.Get());
    }
  }
}

}  // namespace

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
  topo_overlay_rects_.clear();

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
  const bool is_dragging_any =
      topo_interaction_.dragging || topo_interaction_.dragging_group;
  const std::vector<TopologyDisplayItem>& items =
      (is_dragging_any && !topo_interaction_.preview.empty())
          ? topo_interaction_.preview
          : base_items;
  const std::vector<TopologyDisplayItem>& vp_src =
      (is_dragging_any && !topo_interaction_.drag_start.empty())
          ? topo_interaction_.drag_start
          : items;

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

  // Oink 20px rounded recessed well
  const float card_h = std::max(300.0F, h);
  const float canvas_h = card_h;
  const D2D1_RECT_F card = D2D1::RectF(x, y, x + w, y + card_h);
  t.fill_round(card, 20.0F, p.well);

  const D2D1_RECT_F canvas_rect =
      D2D1::RectF(x + 0.5F, y + 0.5F, x + w - 0.5F, y + canvas_h - 0.5F);
  const auto visible_canvas = intersect_rect(canvas_rect, right_viewport_rect_);
  topo_canvas_rect_ =
      visible_canvas.value_or(D2D1::RectF(0.0F, 0.0F, 0.0F, 0.0F));

  main_rt_->PushAxisAlignedClip(canvas_rect,
                                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

  // Subtle architectural dot grid
  const D2D1_COLOR_F dot_col =
      D2D1::ColorF(p.line_2.r, p.line_2.g, p.line_2.b, p.dark ? 0.25F : 0.40F);
  for (float gx = x + 18.0F; gx < x + w - 10.0F; gx += 24.0F) {
    for (float gy = y + 18.0F; gy < y + canvas_h - 10.0F; gy += 24.0F) {
      t.fill_circle(gx, gy, 0.85F, dot_col);
    }
  }

  const TopologyViewport vp =
      compute_topology_viewport(vp_src, w, canvas_h, 48.0);
  topo_viewport_ = vp;

  // Magnetic snap guide lines
  if (is_dragging_any) {
    const D2D1_COLOR_F gcol =
        topo_interaction_.swap_preview ? p.warning : p.accent;
    for (const auto& g : topo_interaction_.guides) {
      if (g.is_horizontal) {
        const float gy = y + static_cast<float>(vp.to_canvas_y(g.pos));
        t.line(x + static_cast<float>(vp.to_canvas_x(g.start)), gy,
               x + static_cast<float>(vp.to_canvas_x(g.end)), gy, gcol, 1.3F,
               true);
      } else {
        const float gx = x + static_cast<float>(vp.to_canvas_x(g.pos));
        t.line(gx, y + static_cast<float>(vp.to_canvas_y(g.start)), gx,
               y + static_cast<float>(vp.to_canvas_y(g.end)), gcol, 1.3F, true);
      }
    }
  }

  // Oink dashed bounding box for a multi-display group (>= 2 screens)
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
                                topo_interaction_.dragging_group ? 0.42F : 0.24F));
      t.stroke_round(grect, 18.0F, p.accent,
                     topo_interaction_.dragging_group ? 1.8F : 1.4F, true);

      const std::string pill_txt =
          "拖动整组 · " + std::to_string(count_found) + " 屏";
      const float pill_w =
          std::ceil(res_.measure(pill_txt, f_ui_10_.Get()).width) + 18.0F;
      const D2D1_RECT_F handle = D2D1::RectF(
          grect.left + 10.0F, grect.top - 10.0F,
          grect.left + 10.0F + pill_w, grect.top + 10.0F);
      t.fill_round(handle, 10.0F, p.card);
      t.stroke_round(handle, 10.0F, p.accent, 1.0F);
      t.draw_text(pill_txt, handle, f_ui_10_.Get(), p.accent_deep,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
  }

  topo_tile_rects_.clear();
  std::vector<const TopologyDisplayItem*> draw_order;
  draw_order.reserve(items.size());
  const TopologyDisplayItem* dragged_ptr = nullptr;
  for (const auto& it : items) {
    if (topo_interaction_.dragging &&
        it.id == topo_interaction_.drag_candidate_id) {
      dragged_ptr = &it;
    } else {
      draw_order.push_back(&it);
    }
  }
  if (dragged_ptr != nullptr) {
    draw_order.push_back(dragged_ptr);
  }

  for (const auto* it : draw_order) {
    const float tw = std::max(54.0F, static_cast<float>(it->width * vp.scale));
    const float th = std::max(38.0F, static_cast<float>(it->height * vp.scale));
    const float tx = x + static_cast<float>(vp.to_canvas_x(it->x));
    const float ty = y + static_cast<float>(vp.to_canvas_y(it->y));
    const D2D1_RECT_F tr = D2D1::RectF(tx, ty, tx + tw, ty + th);
    if (const auto vis_tr = intersect_rect(tr, topo_canvas_rect_);
        vis_tr.has_value()) {
      topo_tile_rects_.push_back({it->id, *vis_tr});
    }

    const bool is_dragged =
        (topo_interaction_.dragging &&
         it->id == topo_interaction_.drag_candidate_id) ||
        (topo_interaction_.dragging_group && in_group(it->id));
    const bool is_focused = (active_sel != nullptr && active_sel->id == it->id);
    const bool is_secondary = it->is_deskmate_virtual && !it->is_ghost_preview;

    // macOS PR-6 gradient wallpaper display tiles (12px radius)
    if (it->is_ghost_preview) {
      t.fill_round(tr, 12.0F,
                   D2D1::ColorF(p.card.r, p.card.g, p.card.b, 0.50F));
      t.stroke_round(tr, 12.0F, p.line_2, 1.4F, true);
    } else {
      if (it->is_primary) {
        fill_gradient_tile(t, tr, 12.0F, rgb(0x1E293B), rgb(0x334155),
                           rgb(0x0F172A));
      } else if (is_secondary) {
        if (it->index_number % 2 == 0) {
          fill_gradient_tile(t, tr, 12.0F, rgb(0x3B2F63), rgb(0xC05C7E),
                             rgb(0xF3826F));
        } else {
          fill_gradient_tile(t, tr, 12.0F, rgb(0x1E3A5F), rgb(0x2C5E8A),
                             rgb(0xD97757));
        }
      } else {
        fill_gradient_tile(t, tr, 12.0F, rgb(0x172554), rgb(0x312E81),
                           rgb(0x0F172A));
      }

      if (is_dragged || is_focused) {
        t.stroke_round(tr, 12.0F, p.accent, 2.5F);
      } else {
        t.stroke_round(tr, 12.0F, rgb(0xFFFFFF, 0.18F), 1.0F);
      }
    }

    // Centered 93% white rounded label plate (radius 9)
    const std::string title_line =
        (tw >= 72.0F) ? it->name : ("#" + std::to_string(it->index_number));
    std::string sub_line;
    if (it->is_ghost_preview) {
      sub_line = "拖动设定方位";
    } else if (it->streaming && it->live_fps > 0) {
      sub_line = std::to_string(it->pixel_width) + "×" +
                 std::to_string(it->pixel_height) + " · " +
                 std::to_string(it->live_fps) + " FPS";
    } else if (it->is_primary) {
      sub_line = "主屏 · " + std::to_string(it->pixel_width) + "×" +
                 std::to_string(it->pixel_height);
    } else {
      sub_line = std::to_string(it->pixel_width) + "×" +
                 std::to_string(it->pixel_height);
    }

    const bool show_sub = (th >= 56.0F && tw >= 96.0F);
    const float plate_h = show_sub ? 36.0F : 22.0F;
    const float title_w =
        std::ceil(res_.measure(title_line, f_ui_10_b_.Get()).width);
    const float sub_w =
        show_sub ? std::ceil(res_.measure(sub_line, f_mono_9_.Get()).width)
                 : 0.0F;
    const float plate_w =
        std::min(tw - 14.0F, std::max(title_w, sub_w) + 22.0F);
    const float px1 = (tr.left + tr.right - plate_w) * 0.5F;
    const float py1 = (tr.top + tr.bottom - plate_h) * 0.5F;
    const D2D1_RECT_F plate =
        D2D1::RectF(px1, py1, px1 + plate_w, py1 + plate_h);

    if (!it->is_ghost_preview) {
      t.fill_round(plate, 9.0F, rgb(0xFFFFFF, 0.93F));
      t.stroke_round(plate, 9.0F, rgb(0x000000, 0.06F), 1.0F);
    }
    const D2D1_COLOR_F plate_title_col =
        it->is_ghost_preview ? p.text_3 : rgb(0x1B1C22);
    const D2D1_COLOR_F plate_sub_col =
        it->is_ghost_preview ? p.text_3 : rgb(0x5F606A);
    if (show_sub) {
      t.draw_text(title_line,
                  D2D1::RectF(plate.left + 6.0F, plate.top + 3.0F,
                              plate.right - 6.0F, plate.top + 19.0F),
                  f_ui_10_b_.Get(), plate_title_col,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      t.draw_text(sub_line,
                  D2D1::RectF(plate.left + 6.0F, plate.top + 18.0F,
                              plate.right - 6.0F, plate.bottom - 3.0F),
                  f_mono_9_.Get(), plate_sub_col, DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    } else {
      t.draw_text(title_line,
                  D2D1::RectF(plate.left + 5.0F, plate.top, plate.right - 5.0F,
                              plate.bottom),
                  f_ui_10_b_.Get(), plate_title_col,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }

    // Right-click on secondary display tile opens Oink segmented device menu
    if (is_secondary && it->link_id != 0) {
      std::string dev_id;
      for (const auto& s : state_.active_sessions) {
        if (s.link_id == it->link_id) {
          dev_id = s.device_id;
          break;
        }
      }
      const std::uint64_t lid = it->link_id;
      t.add_hit(
          tr, {},
          [this, dev_id, lid] {
            show_device_context_menu(build_device_menu_state(dev_id, lid),
                                     main_mouse_x_, main_mouse_y_);
          });
    }
  }

  // Top-right floating Oink white pill toolbar:
  // [刷新拓扑] [扩展/镜像] [置中]
  const ActiveSessionView* quick_session = nullptr;
  if (topo_selected_device_link_id_ != 0) {
    for (const auto& s : state_.active_sessions) {
      if (s.link_id == topo_selected_device_link_id_) {
        quick_session = &s;
        break;
      }
    }
  }
  if (quick_session == nullptr && !state_.active_sessions.empty()) {
    quick_session = &state_.active_sessions.front();
  }

  const float pill_h = 30.0F;
  const float btn_refresh_w = 78.0F;
  const float btn_mode_w = quick_session != nullptr ? 76.0F : 0.0F;
  const float btn_center_w = 54.0F;
  const float toolbar_w =
      btn_refresh_w + (btn_mode_w > 0.0F ? (btn_mode_w + 4.0F) : 0.0F) +
      btn_center_w + 12.0F;
  const D2D1_RECT_F tb_rect =
      D2D1::RectF(x + w - 14.0F - toolbar_w, y + 14.0F, x + w - 14.0F,
                  y + 14.0F + pill_h);
  topo_refresh_btn_rect_ = tb_rect;
  topo_overlay_rects_.push_back(tb_rect);
  t.fill_round(tb_rect, pill_h * 0.5F, p.card);
  t.stroke_round(tb_rect, pill_h * 0.5F, p.line, 1.0F);

  float cur_x = tb_rect.left + 4.0F;
  const D2D1_RECT_F ref_r = D2D1::RectF(cur_x, tb_rect.top + 3.0F,
                                        cur_x + btn_refresh_w,
                                        tb_rect.bottom - 3.0F);
  if (t.is_hovered(ref_r)) {
    t.fill_round(ref_r, 12.0F, p.hover);
  }
  draw_quiet_glyph(t, "refresh", ref_r.left + 13.0F,
                   (ref_r.top + ref_r.bottom) * 0.5F, 12.0F,
                   t.is_hovered(ref_r) ? p.text : p.text_2);
  t.draw_text("刷新拓扑",
              D2D1::RectF(ref_r.left + 22.0F, ref_r.top, ref_r.right - 4.0F,
                          ref_r.bottom),
              f_ui_10_b_.Get(), t.is_hovered(ref_r) ? p.text : p.text_2,
              DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(ref_r, [this] {
    controller_.refresh_displays();
    refresh_now();
  });
  cur_x += btn_refresh_w + 2.0F;

  if (quick_session != nullptr) {
    t.line(cur_x, tb_rect.top + 7.0F, cur_x, tb_rect.bottom - 7.0F, p.line,
           1.0F);
    cur_x += 2.0F;
    const bool is_mirror = quick_session->work_mode ==
                           deskmate::protocol::WorkMode::MirrorDisplay;
    const D2D1_RECT_F mode_r = D2D1::RectF(cur_x, tb_rect.top + 3.0F,
                                           cur_x + btn_mode_w,
                                           tb_rect.bottom - 3.0F);
    if (is_mirror) {
      t.fill_round(mode_r, 12.0F, p.accent_soft);
    } else if (t.is_hovered(mode_r)) {
      t.fill_round(mode_r, 12.0F, p.hover);
    }
    t.draw_text(is_mirror ? "镜像模式" : "扩展模式", mode_r, f_ui_10_b_.Get(),
                is_mirror ? p.accent_deep
                          : (t.is_hovered(mode_r) ? p.text : p.text_2),
                DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    t.add_hit(mode_r,
              [this, lid = quick_session->link_id, next = !is_mirror] {
                controller_.set_link_work_mode(
                    lid, next ? deskmate::protocol::WorkMode::MirrorDisplay
                              : deskmate::protocol::WorkMode::ExtendedDisplay);
                refresh_now();
              });
    cur_x += btn_mode_w + 2.0F;
  }

  t.line(cur_x, tb_rect.top + 7.0F, cur_x, tb_rect.bottom - 7.0F, p.line, 1.0F);
  cur_x += 2.0F;
  const D2D1_RECT_F ctr_r = D2D1::RectF(cur_x, tb_rect.top + 3.0F,
                                        tb_rect.right - 4.0F,
                                        tb_rect.bottom - 3.0F);
  if (t.is_hovered(ctr_r)) {
    t.fill_round(ctr_r, 12.0F, p.hover);
  }
  t.draw_text("置中", ctr_r, f_ui_10_b_.Get(),
              t.is_hovered(ctr_r) ? p.text : p.text_2,
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  t.add_hit(ctr_r, [this] {
    topo_selected_display_id_ = 0;
    reset_topology_interaction();
    InvalidateRect(main_hwnd_, nullptr, FALSE);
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
    if (topo_interaction_.dragging_group) {
      spec_txt = "正在整体移动 " +
                 std::to_string(topo_interaction_.drag_group_ids.size()) +
                 " 块屏幕";
    } else if (topo_interaction_.swap_preview) {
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
    const float sp_h = 28.0F;
    const float py = y + card_h - 14.0F - sp_h;
    const D2D1_RECT_F sp_r =
        D2D1::RectF(x + 14.0F, py, x + 14.0F + pill_w, py + sp_h);
    topo_overlay_rects_.push_back(sp_r);
    t.fill_round(sp_r, sp_h * 0.5F, p.card);
    t.stroke_round(sp_r, sp_h * 0.5F, p.line, 1.0F);
    const D2D1_COLOR_F dot_c =
        (topo_interaction_.dragging_group || topo_interaction_.swap_preview ||
         active_sel->is_deskmate_virtual)
            ? p.accent
            : p.text_3;
    t.fill_circle(sp_r.left + 13.0F, (sp_r.top + sp_r.bottom) * 0.5F, 3.0F,
                  dot_c);
    t.draw_text(
        pill_txt,
        D2D1::RectF(sp_r.left + 22.0F, sp_r.top, sp_r.right - 10.0F,
                    sp_r.bottom),
        f_ui_11_.Get(),
        (topo_interaction_.dragging_group || topo_interaction_.swap_preview)
            ? p.accent_deep
            : p.text,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);

    if (show_scale_pill) {
      const D2D1_RECT_F sc_r =
          D2D1::RectF(sp_r.right + 8.0F, py,
                      sp_r.right + 8.0F + scale_pill_w, py + sp_h);
      topo_overlay_rects_.push_back(sc_r);
      t.fill_round(sc_r, sp_h * 0.5F, p.card);
      t.stroke_round(sc_r, sp_h * 0.5F, p.line, 1.0F);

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
      const float r_btn = (sp_h - 6.0F) * 0.5F;

      if (can_dec && t.is_hovered(dec_r)) {
        t.fill_round(dec_r, r_btn, p.hover);
      }
      t.draw_text("-", dec_r, f_ui_12_b_.Get(),
                  can_dec ? p.text : p.line_2,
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
        t.fill_round(mid_r, r_btn, p.hover);
      }
      t.draw_text("缩放 " + std::to_string(cur_pct) + "%", mid_r,
                  f_mono_10_.Get(), p.accent_deep,
                  DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      t.add_hit(mid_r, [this, lid = sel_session->link_id] {
        controller_.set_link_scale_percent(lid, 0);
        refresh_now();
      });

      if (can_inc && t.is_hovered(inc_r)) {
        t.fill_round(inc_r, r_btn, p.hover);
      }
      t.draw_text("+", inc_r, f_ui_12_b_.Get(),
                  can_inc ? p.text : p.line_2,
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

  t.stroke_round(card, 20.0F, p.line, 1.0F);
  return y + card_h;
}

float StudioWindowController::draw_home_canvas_pane(const RenderTarget& t,
                                                    float x, float y, float w,
                                                    float h) {
  const ThemePalette& p = *t.theme;
  const float start_y = y;

  // Helper: compact Oink single-line banner (one sentence conclusion + one primary action)
  auto draw_callout_bar = [&](const std::string& headline,
                              D2D1_COLOR_F bg,
                              const std::string& btn_label,
                              std::function<void()> on_primary,
                              const std::string& secondary_label = {},
                              std::function<void()> on_secondary = {}) {
    const float bar_h = 46.0F;
    const D2D1_RECT_F c = D2D1::RectF(x, y, x + w, y + bar_h);
    t.fill_round(c, 14.0F, bg);
    t.stroke_round(c, 14.0F, p.line, 1.0F);
    const float btn_w = std::max(
        82.0F, std::ceil(res_.measure(btn_label, f_ui_11_b_.Get()).width) + 26.0F);
    const float sec_w =
        (!secondary_label.empty() && on_secondary)
            ? std::max(58.0F,
                       std::ceil(res_.measure(secondary_label, f_ui_11_.Get()).width) +
                           20.0F)
            : 0.0F;
    const float reserve = btn_w + (sec_w > 0.0F ? (sec_w + 8.0F) : 0.0F) + 24.0F;
    t.draw_text(headline,
                D2D1::RectF(x + 14.0F, y, x + w - reserve, y + bar_h),
                f_ui_12_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    if (sec_w > 0.0F) {
      draw_secondary_button(t, x + w - 12.0F - btn_w - 8.0F - sec_w, y + 8.0F,
                            secondary_label, f_ui_11_.Get(),
                            std::move(on_secondary), sec_w);
    }
    draw_primary_button(t, x + w - 12.0F - btn_w, y + 7.0F, btn_label,
                        f_ui_11_b_.Get(), std::move(on_primary), btn_w);
    y += bar_h + 10.0F;
  };

  // Priority 1: Single contextual callout bar when action is needed
  const bool stopped = !state_.service_running;
  const bool has_blocked =
      !state_.blocked_device_name.empty() && !state_.linked;
  if (stopped) {
    draw_callout_bar("串流服务已停止，启动后即可连接 USB 或局域网副屏。",
                     p.well, "启动服务", [this] {
                       controller_.set_service_running(true);
                       refresh_now();
                     });
  } else if (has_blocked) {
    draw_callout_bar("已阻止设备「" + state_.blocked_device_name +
                         "」，右键离线列表可重新允许。",
                     p.warning_wash, "刷新设备", [this] {
                       controller_.refresh_devices();
                       refresh_now();
                     });
  } else if (!state_.manually_disconnected_device_ids.empty() &&
             state_.active_sessions.empty()) {
    const std::string dev_name =
        state_.manually_disconnected_device_names.empty()
            ? std::string("设备")
            : state_.manually_disconnected_device_names.front();
    draw_callout_bar("已手动断开「" + dev_name + "」，无需拔线即可重新连接。",
                     p.well, "重新连接", [this] {
                       controller_.reconnect_device();
                       refresh_now();
                     });
  } else if (!state_.passively_disconnected_device_ids.empty() &&
             state_.active_sessions.empty()) {
    const std::string dev_name =
        state_.passively_disconnected_device_names.empty()
            ? std::string("设备")
            : state_.passively_disconnected_device_names.front();
    draw_callout_bar("「" + dev_name + "」连接意外中断，点击立即重连。",
                     p.warning_wash, "重新连接", [this] {
                       controller_.reconnect_device();
                       refresh_now();
                     });
  } else if (state_.driver_missing && state_.active_sessions.empty()) {
    const bool suggest_usbdk =
        state_.candidate_driver_missing && !state_.usbdk_installed;
    const bool bundled_usbdk = state_.has_bundled_usbdk || has_bundled_usbdk();
    const bool has_helper = state_.has_wdi_bind_helper;
    const bool bundled_zadig = has_bundled_zadig();
    if (suggest_usbdk) {
      draw_callout_bar(
          "可选安装 AOA/UsbDk 驱动；推荐使用免驱「USB 网络共享」直连，无需下载任何驱动。",
          p.well,
          state_.usbdk_installing
              ? "安装中…"
              : (bundled_usbdk ? "可选：安装 UsbDk" : "获取 UsbDk"),
          [this, bundled_usbdk] {
            if (bundled_usbdk) {
              if (!state_.usbdk_installing) {
                controller_.install_usbdk_driver();
                refresh_now();
              }
            } else {
              launch_usbdk_web();
            }
          });
    } else if (has_helper) {
      draw_callout_bar(
          "无需强制安装驱动：推荐开启「USB 网络共享」免驱直连；仅传统 AOA 需绑定 WinUSB。",
          p.well,
          state_.winusb_binding ? "绑定中…" : "可选：绑定 WinUSB",
          [this] {
            if (!state_.winusb_binding) {
              controller_.bind_winusb_driver();
              refresh_now();
            }
          });
    } else {
      draw_callout_bar(
          "无需强制安装驱动：推荐开启「USB 网络共享」免驱直连；仅传统 AOA 需 Zadig 绑定 WinUSB。",
          p.well, bundled_zadig ? "可选：Zadig" : "获取 Zadig",
          [] { launch_zadig_or_web(); });
    }
  } else if (state_.auto_virtual_display && !state_.vdd_installed) {
    const bool bundled_vdd = has_bundled_parsec_vdd();
    draw_callout_bar(
        "未检测到虚拟屏驱动，安装 Parsec VDD 后可自动创建独立扩展屏。",
        p.warning_wash, bundled_vdd ? "安装驱动" : "获取驱动",
        [] { launch_parsec_vdd_or_web(); });
  } else if (!state_.fault_kind.empty() && state_.fault_kind != "none" &&
             !state_.fault_title.empty()) {
    const std::string headline =
        state_.fault_title +
        (!state_.fault_message.empty() ? ("：" + state_.fault_message) : "");
    if (state_.fault_action == "bind_winusb") {
      draw_callout_bar(
          headline, p.warning_wash,
          state_.winusb_binding ? "绑定中…" : state_.fault_action_label,
          [this] {
            if (!state_.winusb_binding) {
              controller_.bind_winusb_driver();
              refresh_now();
            }
          });
    } else if (state_.fault_action == "kill_occupied_process") {
      draw_callout_bar(
          headline, p.warning_wash,
          state_.usb_conflicts_resolving ? "关闭中…" : state_.fault_action_label,
          [this] {
            if (!state_.usb_conflicts_resolving) {
              controller_.resolve_usb_conflicts();
              refresh_now();
            }
          });
    } else if (state_.fault_action == "copy_diagnostic") {
      draw_callout_bar(
          headline, p.warning_wash,
          copied_summary_feedback_ ? "已复制" : "复制诊断",
          [this] {
            const std::string text = !state_.fault_summary.empty()
                                         ? state_.fault_summary
                                         : controller_.diagnostic_text();
            copy_to_clipboard(main_hwnd_, text);
            copied_summary_feedback_ = true;
            SetTimer(main_hwnd_, kTimerCopySummaryResetId, 1800, nullptr);
            InvalidateRect(main_hwnd_, nullptr, FALSE);
          });
    } else {
      const std::string lbl = !state_.fault_action_label.empty()
                                  ? state_.fault_action_label
                                  : std::string("重新连接");
      draw_callout_bar(headline,
                       state_.fault_is_warning ? p.warning_wash : p.well, lbl,
                       [this] {
                         controller_.retry();
                         refresh_now();
                       });
    }
  }

  // USB Conflict resolution feedback bar
  if (state_.service_running && state_.active_sessions.empty() &&
      state_.fault_kind != "port_occupied" &&
      !state_.usb_conflicts_message.empty()) {
    const bool has_conflicts = !state_.usb_conflicts.empty();
    draw_callout_bar(
        state_.usb_conflicts_message,
        has_conflicts ? p.warning_wash : p.well,
        has_conflicts
            ? (state_.usb_conflicts_resolving ? "关闭中…" : "一键关闭")
            : "知道了",
        [this, has_conflicts] {
          if (has_conflicts) {
            if (!state_.usb_conflicts_resolving) {
              controller_.resolve_usb_conflicts();
              refresh_now();
            }
          } else {
            controller_.dismiss_usb_conflicts();
            refresh_now();
          }
        },
        has_conflicts ? "忽略" : "",
        has_conflicts ? std::function<void()>([this] {
          controller_.dismiss_usb_conflicts();
          refresh_now();
        })
                      : std::function<void()>{});
  }

  // Public-profile Windows Firewall missing callout (USB tethering defaults to Public)
  if (state_.service_running && state_.lan_enabled &&
      state_.lan_firewall_public_missing) {
    const std::string headline =
        state_.lan_firewall_fixing
            ? (!state_.lan_firewall_fix_message.empty()
                   ? state_.lan_firewall_fix_message
                   : "正在请求管理员权限并放行公用网络防火墙规则…")
            : ("USB 共享/公用网络防火墙未放行（TCP " +
               std::to_string(state_.lan_tcp_port) +
               " / UDP 19821–19822），可能导致连接超时。");
    draw_callout_bar(
        headline, p.warning_wash,
        state_.lan_firewall_fixing ? "放行中…" : "一键放行防火墙",
        [this] {
          if (!state_.lan_firewall_fixing) {
            controller_.fix_lan_firewall_async();
            refresh_now();
          }
        });
  }

  // UIPI Elevated Window Callout (one sentence + single primary button)
  if (state_.service_running && !state_.active_sessions.empty() &&
      !state_.is_elevated && state_.uipi_prompt_visible) {
    const bool busy =
        state_.uipi_relaunch_in_progress || state_.elevated_restart_requested;
    const std::string headline =
        !state_.uipi_prompt_title.empty()
            ? state_.uipi_prompt_title
            : "当前前台为管理员权限窗口，需提权重启以继续注入触控与笔输入。";
    draw_callout_bar(
        headline, p.warning_wash, busy ? "请求中…" : "以管理员重启",
        [this] {
          if (controller_.trigger_elevated_restart()) {
            refresh_now();
          }
        },
        "忽略",
        [this] {
          controller_.dismiss_uipi_prompt();
          refresh_now();
        });
  }

  // Update Available / Progress Banner
  {
    const auto& u = state_.update;
    if (u.phase == UpdatePhase::Available && u.has_visible_update()) {
      const std::string headline =
          u.available_version.empty()
              ? "发现可用软件更新"
              : ("发现新版本 v" + u.available_version + "，支持原地安全更新。");
      draw_callout_bar(
          headline, p.accent_soft, "立即更新",
          [this] {
            controller_.install_available_update();
            refresh_now();
          },
          "跳过此版本",
          [this] {
            controller_.skip_available_update();
            refresh_now();
          });
    } else if (u.phase == UpdatePhase::Downloading ||
               u.phase == UpdatePhase::Verifying ||
               u.phase == UpdatePhase::Installing) {
      const int pct =
          static_cast<int>(std::lround(std::clamp(u.progress, 0.0, 1.0) * 100.0));
      std::string headline;
      if (u.phase == UpdatePhase::Downloading) {
        headline = "正在下载新版本 v" + u.available_version + "（" +
                   std::to_string(pct) + "%）…";
      } else if (u.phase == UpdatePhase::Verifying) {
        headline = "正在校验更新包 SHA-256 与数字签名…";
      } else {
        headline = "正在解压并原地替换程序，稍后自动重启…";
      }
      const float bar_h = 50.0F;
      const D2D1_RECT_F c = D2D1::RectF(x, y, x + w, y + bar_h);
      t.fill_round(c, 14.0F, p.accent_soft);
      t.stroke_round(c, 14.0F, p.line, 1.0F);
      const float btn_w = 84.0F;
      t.draw_text(headline,
                  D2D1::RectF(x + 14.0F, y + 2.0F, x + w - btn_w - 24.0F,
                              y + bar_h - 10.0F),
                  f_ui_12_b_.Get(), p.text, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      draw_secondary_button(t, x + w - 12.0F - btn_w, y + 9.0F, "查看详情",
                            f_ui_11_b_.Get(),
                            [this] { open_update_settings(); }, btn_w);
      const float prog_x = x + 14.0F;
      const float prog_y = y + bar_h - 9.0F;
      const float prog_w = std::max(40.0F, w - 28.0F);
      t.fill_round(D2D1::RectF(prog_x, prog_y, prog_x + prog_w, prog_y + 3.5F),
                   1.75F, p.card);
      const float prog_ratio =
          (u.phase == UpdatePhase::Downloading)
              ? static_cast<float>(std::clamp(u.progress, 0.0, 1.0))
              : 1.0F;
      const float fill_w = std::max(6.0F, prog_w * prog_ratio);
      t.fill_round(D2D1::RectF(prog_x, prog_y, prog_x + fill_w, prog_y + 3.5F),
                   1.75F, p.accent);
      y += bar_h + 10.0F;
    }
  }

  // Full-height Oink Topology Canvas
  const float used_h = y - start_y;
  const float topo_h = std::max(300.0F, h - used_h);
  return draw_topology_card(t, x, y, w, topo_h);
}

}  // namespace deskmate::windows::studio_ui

#endif
