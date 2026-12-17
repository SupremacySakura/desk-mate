#include "studio_ui_internal.hpp"

#ifdef _WIN32

#include "studio_ui_glyph_data.hpp"

#include <cmath>

namespace deskmate::windows::studio_ui {
namespace {

constexpr float kPi = 3.14159265358979323846F;

ComPtr<ID2D1PathGeometry> build_glyph_geometry(
    ID2D1Factory* factory, const glyphs::Icon& icon, bool filled) {
  const glyphs::Path* paths =
      filled ? icon.fill_paths : icon.stroke_paths;
  const std::size_t path_count =
      filled ? icon.fill_path_count : icon.stroke_path_count;
  if (factory == nullptr || paths == nullptr || path_count == 0) {
    return {};
  }

  ComPtr<ID2D1PathGeometry> geometry;
  if (FAILED(factory->CreatePathGeometry(geometry.GetAddressOf()))) {
    return {};
  }
  ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(geometry->Open(sink.GetAddressOf()))) {
    return {};
  }
  if (filled) {
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
  }

  for (std::size_t path_index = 0; path_index < path_count; ++path_index) {
    const glyphs::Path& path = paths[path_index];
    bool figure_open = false;
    for (std::size_t command_index = 0;
         command_index < path.command_count; ++command_index) {
      const glyphs::Command& command = path.commands[command_index];
      switch (command.type) {
        case glyphs::CommandType::Move:
          if (figure_open) {
            sink->EndFigure(filled ? D2D1_FIGURE_END_CLOSED
                                   : D2D1_FIGURE_END_OPEN);
          }
          sink->BeginFigure(
              D2D1::Point2F(command.p0.x, command.p0.y),
              filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
          figure_open = true;
          break;
        case glyphs::CommandType::Line:
          if (figure_open) {
            sink->AddLine(D2D1::Point2F(command.p0.x, command.p0.y));
          }
          break;
        case glyphs::CommandType::Cubic:
          if (figure_open) {
            sink->AddBezier(D2D1::BezierSegment(
                D2D1::Point2F(command.p0.x, command.p0.y),
                D2D1::Point2F(command.p1.x, command.p1.y),
                D2D1::Point2F(command.p2.x, command.p2.y)));
          }
          break;
        case glyphs::CommandType::Close:
          if (figure_open) {
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            figure_open = false;
          }
          break;
      }
    }
    if (figure_open) {
      sink->EndFigure(filled ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    }
  }

  if (FAILED(sink->Close())) {
    return {};
  }
  return geometry;
}

ComPtr<ID2D1PathGeometry> cached_glyph_geometry(
    StudioRenderer& renderer, const glyphs::Icon& icon, bool filled) {
  auto& cache = filled ? renderer.glyph_fill_geometries_
                       : renderer.glyph_stroke_geometries_;
  const auto existing = cache.find(icon.name);
  if (existing != cache.end()) {
    return existing->second;
  }

  ComPtr<ID2D1PathGeometry> geometry = build_glyph_geometry(
      renderer.d2d_factory_.Get(), icon, filled);
  if (geometry != nullptr) {
    cache.emplace(std::string_view(icon.name), geometry);
  }
  return geometry;
}

float optical_stroke_width(float size, float source_stroke_width) {
  const float scaled = source_stroke_width * size / 24.0F;
  if (size >= 12.0F && size <= 18.0F) {
    return std::clamp(scaled, 1.15F, 1.45F);
  }
  return std::max(scaled, 1.0F);
}

void draw_arc_24(ID2D1Factory* factory, ID2D1HwndRenderTarget* rt,
                 ID2D1SolidColorBrush* brush, ID2D1StrokeStyle* style,
                 float cx, float cy, float radius, float start_deg,
                 float end_deg, float sw) {
  if (factory == nullptr || rt == nullptr) {
    return;
  }
  ComPtr<ID2D1PathGeometry> geo;
  if (FAILED(factory->CreatePathGeometry(geo.GetAddressOf()))) {
    return;
  }
  ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(geo->Open(sink.GetAddressOf()))) {
    return;
  }
  const float s_rad = start_deg * kPi / 180.0F;
  const float e_rad = end_deg * kPi / 180.0F;
  const D2D1_POINT_2F p0 =
      D2D1::Point2F(cx + radius * std::cos(s_rad), cy + radius * std::sin(s_rad));
  const D2D1_POINT_2F p1 =
      D2D1::Point2F(cx + radius * std::cos(e_rad), cy + radius * std::sin(e_rad));
  sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
  sink->AddArc(D2D1::ArcSegment(
      p1, D2D1::SizeF(radius, radius), 0.0F, D2D1_SWEEP_DIRECTION_CLOCKWISE,
      (end_deg - start_deg) > 180.0F ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
  sink->EndFigure(D2D1_FIGURE_END_OPEN);
  if (SUCCEEDED(sink->Close())) {
    rt->DrawGeometry(geo.Get(), brush, sw, style);
  }
}

void draw_polyline_24(ID2D1Factory* factory, ID2D1HwndRenderTarget* rt,
                      ID2D1SolidColorBrush* brush, ID2D1StrokeStyle* style,
                      std::initializer_list<D2D1_POINT_2F> pts, float sw,
                      bool closed = false) {
  if (factory == nullptr || rt == nullptr || pts.size() < 2) {
    return;
  }
  ComPtr<ID2D1PathGeometry> geo;
  if (FAILED(factory->CreatePathGeometry(geo.GetAddressOf()))) {
    return;
  }
  ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(geo->Open(sink.GetAddressOf()))) {
    return;
  }
  auto it = pts.begin();
  sink->BeginFigure(*it, D2D1_FIGURE_BEGIN_HOLLOW);
  ++it;
  for (; it != pts.end(); ++it) {
    sink->AddLine(*it);
  }
  sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
  if (SUCCEEDED(sink->Close())) {
    rt->DrawGeometry(geo.Get(), brush, sw, style);
  }
}

// Crisp 1.8px Oink procedural linear icons in 24x24 viewBox.
// Returns true if handled.
bool draw_oink_procedural_glyph(const RenderTarget& t, std::string_view name,
                                float cx, float cy, float size,
                                D2D1_COLOR_F paint) {
  ID2D1HwndRenderTarget* rt = t.rt;
  ID2D1Factory* factory = t.res->d2d_factory_.Get();
  ID2D1SolidColorBrush* brush = t.brush;
  ID2D1StrokeStyle* style = t.res->glyph_stroke_.Get();

  const float scale = size / 24.0F;
  const float left = cx - size * 0.5F;
  const float top = cy - size * 0.5F;
  const float sw = 1.8F;  // 1.8px in 24x24 viewBox

  D2D1_MATRIX_3X2_F prev{};
  rt->GetTransform(&prev);
  const D2D1::Matrix3x2F xform =
      D2D1::Matrix3x2F::Scale(scale, scale) *
      D2D1::Matrix3x2F::Translation(left, top);
  rt->SetTransform(&xform);
  t.set_color(paint);

  bool handled = true;

  if (name == "gear" || name == "settings") {
    // Symmetric 8-tooth mechanical gear outline + central bore (never sun-like).
    ComPtr<ID2D1PathGeometry> geo;
    if (SUCCEEDED(factory->CreatePathGeometry(geo.GetAddressOf()))) {
      ComPtr<ID2D1GeometrySink> sink;
      if (SUCCEEDED(geo->Open(sink.GetAddressOf()))) {
        constexpr int kTeeth = 8;
        constexpr float kOuter = 9.4F;
        constexpr float kInner = 6.9F;
        constexpr float kHalfTooth = 0.16F;  // radians
        constexpr float kStep = 2.0F * kPi / static_cast<float>(kTeeth);
        for (int i = 0; i < kTeeth; ++i) {
          const float a = static_cast<float>(i) * kStep - kPi * 0.5F;
          const float a0 = a - kHalfTooth * 1.35F;
          const float a1 = a - kHalfTooth;
          const float a2 = a + kHalfTooth;
          const float a3 = a + kHalfTooth * 1.35F;
          const D2D1_POINT_2F p0 = D2D1::Point2F(12.0F + kInner * std::cos(a0),
                                                 12.0F + kInner * std::sin(a0));
          const D2D1_POINT_2F p1 = D2D1::Point2F(12.0F + kOuter * std::cos(a1),
                                                 12.0F + kOuter * std::sin(a1));
          const D2D1_POINT_2F p2 = D2D1::Point2F(12.0F + kOuter * std::cos(a2),
                                                 12.0F + kOuter * std::sin(a2));
          const D2D1_POINT_2F p3 = D2D1::Point2F(12.0F + kInner * std::cos(a3),
                                                 12.0F + kInner * std::sin(a3));
          if (i == 0) {
            sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
          } else {
            sink->AddLine(p0);
          }
          sink->AddLine(p1);
          sink->AddLine(p2);
          sink->AddLine(p3);
        }
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (SUCCEEDED(sink->Close())) {
          rt->DrawGeometry(geo.Get(), brush, sw, style);
        }
      }
    }
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(12.0F, 12.0F), 3.1F, 3.1F),
                    brush, sw, style);
  } else if (name == "palette") {
    draw_arc_24(factory, rt, brush, style, 12.0F, 12.0F, 8.6F, 130.0F, 415.0F, sw);
    draw_polyline_24(factory, rt, brush, style,
                     {{6.5F, 18.6F}, {11.0F, 18.6F}, {12.5F, 16.0F}, {15.5F, 16.0F}, {19.5F, 13.8F}},
                     sw, false);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(8.8F, 11.2F), 1.3F, 1.3F), brush);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(12.0F, 7.8F), 1.3F, 1.3F), brush);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(15.6F, 10.2F), 1.3F, 1.3F), brush);
  } else if (name == "wifi") {
    draw_arc_24(factory, rt, brush, style, 12.0F, 18.0F, 11.0F, 225.0F, 315.0F, sw);
    draw_arc_24(factory, rt, brush, style, 12.0F, 18.0F, 7.2F, 225.0F, 315.0F, sw);
    draw_arc_24(factory, rt, brush, style, 12.0F, 18.0F, 3.6F, 225.0F, 315.0F, sw);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(12.0F, 18.5F), 1.4F, 1.4F), brush);
  } else if (name == "layout") {
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(3.5F, 4.0F, 20.5F, 20.0F), 2.5F, 2.5F),
        brush, sw, style);
    rt->DrawLine(D2D1::Point2F(10.0F, 4.0F), D2D1::Point2F(10.0F, 20.0F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(10.0F, 12.0F), D2D1::Point2F(20.5F, 12.0F), brush, sw, style);
  } else if (name == "screen") {
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(3.0F, 4.0F, 21.0F, 16.0F), 2.2F, 2.2F),
        brush, sw, style);
    rt->DrawLine(D2D1::Point2F(12.0F, 16.0F), D2D1::Point2F(12.0F, 19.8F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(8.0F, 20.0F), D2D1::Point2F(16.0F, 20.0F), brush, sw, style);
  } else if (name == "hand") {
    draw_polyline_24(factory, rt, brush, style,
                     {{8.0F, 13.0F}, {8.0F, 6.2F}, {10.5F, 6.2F}, {10.5F, 11.0F}},
                     sw, false);
    draw_polyline_24(factory, rt, brush, style,
                     {{10.5F, 10.5F}, {10.5F, 4.8F}, {13.2F, 4.8F}, {13.2F, 10.8F}},
                     sw, false);
    draw_polyline_24(factory, rt, brush, style,
                     {{13.2F, 10.8F}, {13.2F, 6.2F}, {15.8F, 6.2F}, {15.8F, 12.0F}},
                     sw, false);
    draw_polyline_24(factory, rt, brush, style,
                     {{15.8F, 11.5F}, {18.2F, 11.5F}, {18.2F, 16.2F}, {15.5F, 20.0F}, {9.5F, 20.0F}, {6.2F, 16.0F}, {6.2F, 12.0F}, {8.0F, 12.0F}},
                     sw, false);
  } else if (name == "clip") {
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(5.2F, 5.2F, 18.8F, 20.5F), 2.2F, 2.2F),
        brush, sw, style);
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(8.8F, 3.0F, 15.2F, 6.8F), 1.2F, 1.2F),
        brush, sw, style);
    rt->DrawLine(D2D1::Point2F(8.5F, 11.5F), D2D1::Point2F(15.5F, 11.5F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(8.5F, 15.5F), D2D1::Point2F(13.5F, 15.5F), brush, sw, style);
  } else if (name == "audio") {
    draw_polyline_24(factory, rt, brush, style,
                     {{4.0F, 9.5F}, {7.8F, 9.5F}, {12.5F, 5.5F}, {12.5F, 18.5F}, {7.8F, 14.5F}, {4.0F, 14.5F}},
                     sw, true);
    draw_arc_24(factory, rt, brush, style, 13.0F, 12.0F, 3.8F, -45.0F, 45.0F, sw);
    draw_arc_24(factory, rt, brush, style, 13.0F, 12.0F, 7.0F, -48.0F, 48.0F, sw);
  } else if (name == "pulse") {
    draw_polyline_24(factory, rt, brush, style,
                     {{2.5F, 12.5F}, {6.5F, 12.5F}, {9.2F, 5.2F}, {13.2F, 19.0F}, {16.2F, 10.2F}, {18.0F, 12.5F}, {21.5F, 12.5F}},
                     sw, false);
  } else if (name == "info") {
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(12.0F, 12.0F), 8.6F, 8.6F),
                    brush, sw, style);
    rt->DrawLine(D2D1::Point2F(12.0F, 11.2F), D2D1::Point2F(12.0F, 16.5F), brush, sw, style);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(12.0F, 7.8F), 1.2F, 1.2F), brush);
  } else if (name == "menu") {
    rt->DrawLine(D2D1::Point2F(4.2F, 6.8F), D2D1::Point2F(19.8F, 6.8F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(4.2F, 12.0F), D2D1::Point2F(19.8F, 12.0F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(4.2F, 17.2F), D2D1::Point2F(19.8F, 17.2F), brush, sw, style);
  } else if (name == "back") {
    rt->DrawLine(D2D1::Point2F(19.2F, 12.0F), D2D1::Point2F(5.2F, 12.0F), brush, sw, style);
    draw_polyline_24(factory, rt, brush, style,
                     {{11.0F, 6.2F}, {5.0F, 12.0F}, {11.0F, 17.8F}}, sw, false);
  } else if (name == "plus") {
    rt->DrawLine(D2D1::Point2F(12.0F, 5.0F), D2D1::Point2F(12.0F, 19.0F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(5.0F, 12.0F), D2D1::Point2F(19.0F, 12.0F), brush, sw, style);
  } else if (name == "power") {
    draw_arc_24(factory, rt, brush, style, 12.0F, 12.5F, 7.4F, -45.0F, 225.0F, sw);
    rt->DrawLine(D2D1::Point2F(12.0F, 3.8F), D2D1::Point2F(12.0F, 11.5F), brush, sw, style);
  } else if (name == "search") {
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(10.6F, 10.6F), 6.2F, 6.2F),
                    brush, sw, style);
    rt->DrawLine(D2D1::Point2F(15.2F, 15.2F), D2D1::Point2F(19.8F, 19.8F), brush, sw, style);
  } else if (name == "pin") {
    draw_polyline_24(factory, rt, brush, style,
                     {{9.0F, 4.5F}, {15.0F, 4.5F}, {14.2F, 10.5F}, {17.2F, 13.5F}, {6.8F, 13.5F}, {9.8F, 10.5F}},
                     sw, true);
    rt->DrawLine(D2D1::Point2F(12.0F, 13.5F), D2D1::Point2F(12.0F, 20.2F), brush, sw, style);
  } else if (name == "window_min") {
    rt->DrawLine(D2D1::Point2F(5.5F, 12.5F), D2D1::Point2F(18.5F, 12.5F), brush, sw, style);
  } else if (name == "window_max") {
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(5.8F, 5.8F, 18.2F, 18.2F), 1.6F, 1.6F),
        brush, sw, style);
  } else if (name == "window_restore") {
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(5.2F, 8.2F, 15.4F, 18.4F), 1.4F, 1.4F),
        brush, sw, style);
    draw_polyline_24(factory, rt, brush, style,
                     {{8.4F, 8.2F}, {8.4F, 5.4F}, {18.6F, 5.4F}, {18.6F, 15.6F}, {15.4F, 15.6F}},
                     sw, false);
  } else if (name == "window_close") {
    rt->DrawLine(D2D1::Point2F(6.2F, 6.2F), D2D1::Point2F(17.8F, 17.8F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(17.8F, 6.2F), D2D1::Point2F(6.2F, 17.8F), brush, sw, style);
  } else if (name == "signal") {
    rt->DrawLine(D2D1::Point2F(6.0F, 18.0F), D2D1::Point2F(6.0F, 14.0F), brush, 2.2F, style);
    rt->DrawLine(D2D1::Point2F(12.0F, 18.0F), D2D1::Point2F(12.0F, 10.0F), brush, 2.2F, style);
    rt->DrawLine(D2D1::Point2F(18.0F, 18.0F), D2D1::Point2F(18.0F, 6.0F), brush, 2.2F, style);
  } else if (name == "qr") {
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(4.0F, 4.0F, 10.0F, 10.0F), 1.0F, 1.0F), brush, sw, style);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(14.0F, 4.0F, 20.0F, 10.0F), 1.0F, 1.0F), brush, sw, style);
    rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(4.0F, 14.0F, 10.0F, 20.0F), 1.0F, 1.0F), brush, sw, style);
    rt->FillRectangle(D2D1::RectF(14.2F, 14.2F, 16.5F, 16.5F), brush);
    rt->FillRectangle(D2D1::RectF(17.5F, 17.5F, 20.0F, 20.0F), brush);
  } else {
    handled = false;
  }

  rt->SetTransform(&prev);
  return handled;
}

}  // namespace

void draw_quiet_glyph(const RenderTarget& t, std::string_view name, float cx,
                      float cy, float size, D2D1_COLOR_F color,
                      float opacity) {
  if (t.rt == nullptr || t.res == nullptr || size <= 0.0F || name.empty()) {
    return;
  }

  D2D1_COLOR_F paint = color;
  paint.a = std::clamp(
      paint.a * std::clamp(opacity, 0.0F, 1.0F), 0.0F, 1.0F);
  if (paint.a <= 0.0F) {
    return;
  }

  if (draw_oink_procedural_glyph(t, name, cx, cy, size, paint)) {
    return;
  }

  const glyphs::Icon* icon = glyphs::find(name);
  if (icon == nullptr || icon->view_box_width <= 0.0F ||
      icon->view_box_height <= 0.0F) {
    return;
  }

  ComPtr<ID2D1PathGeometry> fill_geometry;
  if (icon->fill_path_count > 0) {
    fill_geometry = cached_glyph_geometry(*t.res, *icon, true);
  }
  ComPtr<ID2D1PathGeometry> stroke_geometry;
  if (icon->stroke_path_count > 0) {
    stroke_geometry = cached_glyph_geometry(*t.res, *icon, false);
  }
  if (fill_geometry == nullptr && stroke_geometry == nullptr) {
    return;
  }

  const float scale_x = size / icon->view_box_width;
  const float scale_y = size / icon->view_box_height;
  const float left = cx - size * 0.5F;
  const float top = cy - size * 0.5F;
  const D2D1::Matrix3x2F transform =
      D2D1::Matrix3x2F::Scale(scale_x, scale_y) *
      D2D1::Matrix3x2F::Translation(left, top);

  D2D1_MATRIX_3X2_F previous_transform{};
  t.rt->GetTransform(&previous_transform);
  t.rt->SetTransform(&transform);
  t.set_color(paint);
  if (fill_geometry != nullptr) {
    t.rt->FillGeometry(fill_geometry.Get(), t.brush);
  }
  if (stroke_geometry != nullptr) {
    const float stroke_width =
        optical_stroke_width(size, icon->stroke_width) / scale_x;
    t.rt->DrawGeometry(stroke_geometry.Get(), t.brush, stroke_width,
                       t.res->glyph_stroke_.Get());
  }
  t.rt->SetTransform(&previous_transform);
}

}  // namespace deskmate::windows::studio_ui

#endif
