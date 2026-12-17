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
  if (size >= 11.0F && size <= 18.0F) {
    return std::clamp(scaled, 1.35F, 1.65F);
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

// Crisp Oink procedural linear icons in 24x24 viewBox with optical stroke weight.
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
  const float sw = (size <= 14.0F)
                       ? (1.5F / scale)
                       : (size <= 18.0F ? (1.6F / scale) : 1.8F);

  D2D1_MATRIX_3X2_F prev{};
  rt->GetTransform(&prev);
  const D2D1::Matrix3x2F xform =
      D2D1::Matrix3x2F::Scale(scale, scale) *
      D2D1::Matrix3x2F::Translation(left, top);
  rt->SetTransform(&xform);
  t.set_color(paint);

  bool handled = true;

  if (name == "palette") {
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
  } else if (name == "speaker_off") {
    draw_polyline_24(factory, rt, brush, style,
                     {{4.0F, 9.5F}, {7.8F, 9.5F}, {12.5F, 5.5F}, {12.5F, 18.5F}, {7.8F, 14.5F}, {4.0F, 14.5F}},
                     sw, true);
    rt->DrawLine(D2D1::Point2F(15.5F, 9.0F), D2D1::Point2F(20.5F, 15.0F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(20.5F, 9.0F), D2D1::Point2F(15.5F, 15.0F), brush, sw, style);
  } else if (name == "mic") {
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(9.0F, 3.8F, 15.0F, 13.8F), 3.0F, 3.0F),
        brush, sw, style);
    draw_arc_24(factory, rt, brush, style, 12.0F, 11.4F, 5.4F, 0.0F, 180.0F, sw);
    rt->DrawLine(D2D1::Point2F(12.0F, 16.8F), D2D1::Point2F(12.0F, 20.2F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(8.6F, 20.2F), D2D1::Point2F(15.4F, 20.2F), brush, sw, style);
  } else if (name == "mic_off") {
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(9.0F, 3.8F, 15.0F, 13.8F), 3.0F, 3.0F),
        brush, sw, style);
    draw_arc_24(factory, rt, brush, style, 12.0F, 11.4F, 5.4F, 0.0F, 180.0F, sw);
    rt->DrawLine(D2D1::Point2F(12.0F, 16.8F), D2D1::Point2F(12.0F, 20.2F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(4.4F, 4.4F), D2D1::Point2F(19.6F, 19.6F), brush, sw, style);
  } else if (name == "sidebar_left") {
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(3.2F, 4.4F, 20.8F, 19.6F), 2.8F, 2.8F),
        brush, sw, style);
    rt->DrawLine(D2D1::Point2F(9.6F, 4.4F), D2D1::Point2F(9.6F, 19.6F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(5.5F, 8.6F), D2D1::Point2F(7.4F, 8.6F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(5.5F, 11.8F), D2D1::Point2F(7.4F, 11.8F), brush, sw, style);
  } else if (name == "nosign") {
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(12.0F, 12.0F), 8.2F, 8.2F),
                    brush, sw, style);
    rt->DrawLine(D2D1::Point2F(6.2F, 6.2F), D2D1::Point2F(17.8F, 17.8F), brush, sw, style);
  } else if (name == "chevron_left") {
    draw_polyline_24(factory, rt, brush, style,
                     {{14.8F, 5.8F}, {8.6F, 12.0F}, {14.8F, 18.2F}}, sw, false);
  } else if (name == "expand") {
    draw_polyline_24(factory, rt, brush, style,
                     {{14.0F, 5.0F}, {19.0F, 5.0F}, {19.0F, 10.0F}}, sw, false);
    rt->DrawLine(D2D1::Point2F(13.8F, 10.2F), D2D1::Point2F(19.0F, 5.0F), brush, sw, style);
    draw_polyline_24(factory, rt, brush, style,
                     {{10.0F, 19.0F}, {5.0F, 19.0F}, {5.0F, 14.0F}}, sw, false);
    rt->DrawLine(D2D1::Point2F(10.2F, 13.8F), D2D1::Point2F(5.0F, 19.0F), brush, sw, style);
  } else if (name == "collapse") {
    draw_polyline_24(factory, rt, brush, style,
                     {{14.0F, 5.0F}, {14.0F, 10.0F}, {19.0F, 10.0F}}, sw, false);
    rt->DrawLine(D2D1::Point2F(14.0F, 10.0F), D2D1::Point2F(19.4F, 4.6F), brush, sw, style);
    draw_polyline_24(factory, rt, brush, style,
                     {{10.0F, 19.0F}, {10.0F, 14.0F}, {5.0F, 14.0F}}, sw, false);
    rt->DrawLine(D2D1::Point2F(10.0F, 14.0F), D2D1::Point2F(4.6F, 19.4F), brush, sw, style);
  } else if (name == "bolt") {
    draw_polyline_24(factory, rt, brush, style,
                     {{13.2F, 3.2F}, {6.4F, 13.0F}, {11.8F, 13.0F},
                      {10.8F, 20.8F}, {17.6F, 11.0F}, {12.2F, 11.0F}},
                     sw, true);
  } else if (name == "bolt_slash") {
    draw_polyline_24(factory, rt, brush, style,
                     {{13.2F, 3.2F}, {6.4F, 13.0F}, {11.8F, 13.0F},
                      {10.8F, 20.8F}, {17.6F, 11.0F}, {12.2F, 11.0F}},
                     sw, true);
    rt->DrawLine(D2D1::Point2F(4.2F, 4.2F), D2D1::Point2F(19.8F, 19.8F), brush, sw, style);
  } else if (name == "check_circle") {
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(12.0F, 12.0F), 8.6F, 8.6F),
                    brush, sw, style);
    draw_polyline_24(factory, rt, brush, style,
                     {{8.0F, 12.2F}, {10.8F, 15.0F}, {16.2F, 9.4F}}, sw, false);
  } else if (name == "scope") {
    rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(12.0F, 12.0F), 6.2F, 6.2F),
                    brush, sw, style);
    rt->DrawLine(D2D1::Point2F(12.0F, 3.0F), D2D1::Point2F(12.0F, 6.2F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(12.0F, 17.8F), D2D1::Point2F(12.0F, 21.0F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(3.0F, 12.0F), D2D1::Point2F(6.2F, 12.0F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(17.8F, 12.0F), D2D1::Point2F(21.0F, 12.0F), brush, sw, style);
  } else if (name == "mirror") {
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(3.5F, 7.0F, 15.5F, 17.8F), 2.0F, 2.0F),
        brush, sw, style);
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(8.5F, 4.2F, 20.5F, 15.0F), 2.0F, 2.0F),
        brush, sw, style);
  } else if (name == "cable") {
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(8.6F, 3.8F, 15.4F, 9.8F), 1.4F, 1.4F),
        brush, sw, style);
    rt->DrawLine(D2D1::Point2F(12.0F, 9.8F), D2D1::Point2F(12.0F, 18.6F), brush, sw, style);
    rt->DrawLine(D2D1::Point2F(9.0F, 18.6F), D2D1::Point2F(15.0F, 18.6F), brush, sw, style);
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

void draw_harmony_os_mark(ID2D1Factory* factory, ID2D1HwndRenderTarget* rt,
                          ID2D1SolidColorBrush* brush, float x, float y,
                          float w, float h, D2D1_COLOR_F color) {
  if (factory == nullptr || rt == nullptr) {
    return;
  }
  brush->SetColor(color);
  for (int m = 0; m < 2; ++m) {
    const bool mirror = (m == 1);
    auto pt = [&](float nx, float ny) -> D2D1_POINT_2F {
      return D2D1::Point2F(x + (mirror ? (1.0F - nx) : nx) * w, y + ny * h);
    };

    auto fill_petal = [&](auto&& build_fn) {
      ComPtr<ID2D1PathGeometry> geo;
      if (FAILED(factory->CreatePathGeometry(geo.GetAddressOf()))) {
        return;
      }
      ComPtr<ID2D1GeometrySink> sink;
      if (FAILED(geo->Open(sink.GetAddressOf()))) {
        return;
      }
      sink->SetFillMode(D2D1_FILL_MODE_WINDING);
      build_fn(sink.Get());
      if (SUCCEEDED(sink->Close())) {
        rt->FillGeometry(geo.Get(), brush);
      }
    };

    // Petal 1 (topmost)
    fill_petal([&](ID2D1GeometrySink* s) {
      s->BeginFigure(pt(0.528F, 0.680F), D2D1_FIGURE_BEGIN_FILLED);
      s->AddBezier(D2D1::BezierSegment(pt(0.506F, 0.470F), pt(0.514F, 0.250F),
                                       pt(0.572F, 0.125F)));
      s->AddBezier(D2D1::BezierSegment(pt(0.710F, 0.135F), pt(0.748F, 0.220F),
                                       pt(0.715F, 0.340F)));
      s->AddQuadraticBezier(
          D2D1::QuadraticBezierSegment(pt(0.640F, 0.520F), pt(0.538F, 0.680F)));
      s->EndFigure(D2D1_FIGURE_END_CLOSED);
    });

    // Petal 2 (upper-outer)
    fill_petal([&](ID2D1GeometrySink* s) {
      s->BeginFigure(pt(0.572F, 0.702F), D2D1_FIGURE_BEGIN_FILLED);
      s->AddQuadraticBezier(
          D2D1::QuadraticBezierSegment(pt(0.700F, 0.455F), pt(0.845F, 0.258F)));
      s->AddBezier(D2D1::BezierSegment(pt(0.938F, 0.345F), pt(0.948F, 0.430F),
                                       pt(0.892F, 0.495F)));
      s->AddQuadraticBezier(
          D2D1::QuadraticBezierSegment(pt(0.760F, 0.615F), pt(0.585F, 0.714F)));
      s->EndFigure(D2D1_FIGURE_END_CLOSED);
    });

    // Petal 3 (lower-outer)
    fill_petal([&](ID2D1GeometrySink* s) {
      s->BeginFigure(pt(0.594F, 0.742F), D2D1_FIGURE_BEGIN_FILLED);
      s->AddQuadraticBezier(
          D2D1::QuadraticBezierSegment(pt(0.805F, 0.610F), pt(0.986F, 0.514F)));
      s->AddBezier(D2D1::BezierSegment(pt(0.998F, 0.635F), pt(0.932F, 0.720F),
                                       pt(0.842F, 0.746F)));
      s->AddLine(pt(0.594F, 0.748F));
      s->EndFigure(D2D1_FIGURE_END_CLOSED);
    });

    // Petal 4 (bottom wing)
    fill_petal([&](ID2D1GeometrySink* s) {
      s->BeginFigure(pt(0.594F, 0.774F), D2D1_FIGURE_BEGIN_FILLED);
      s->AddLine(pt(0.904F, 0.780F));
      s->AddBezier(D2D1::BezierSegment(pt(0.822F, 0.895F), pt(0.742F, 0.902F),
                                       pt(0.594F, 0.782F)));
      s->EndFigure(D2D1_FIGURE_END_CLOSED);
    });
  }
}

void draw_android_mark(ID2D1Factory* factory, ID2D1HwndRenderTarget* rt,
                       ID2D1SolidColorBrush* brush, ID2D1StrokeStyle* style,
                       float x, float y, float size, D2D1_COLOR_F color,
                       D2D1_COLOR_F eye_color) {
  if (factory == nullptr || rt == nullptr) {
    return;
  }
  const float w = size;
  const float h = size;
  const float head_w = w * 0.76F;
  const float head_h = h * 0.44F;
  const float head_x = x + (w - head_w) * 0.5F;
  const float head_y = y + h * 0.36F;
  const float rx = head_w * 0.5F;
  const float ry = head_h;

  brush->SetColor(color);
  // Semicircle head dome
  ComPtr<ID2D1PathGeometry> dome;
  if (SUCCEEDED(factory->CreatePathGeometry(dome.GetAddressOf()))) {
    ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(dome->Open(sink.GetAddressOf()))) {
      const D2D1_POINT_2F right_pt = D2D1::Point2F(head_x + head_w, head_y + head_h);
      const D2D1_POINT_2F left_pt = D2D1::Point2F(head_x, head_y + head_h);
      sink->BeginFigure(right_pt, D2D1_FIGURE_BEGIN_FILLED);
      sink->AddArc(D2D1::ArcSegment(
          left_pt, D2D1::SizeF(rx, ry), 0.0F,
          D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      if (SUCCEEDED(sink->Close())) {
        rt->FillGeometry(dome.Get(), brush);
      }
    }
  }

  // Two antennae
  const float ant_w = std::max(1.3F, size * 0.075F);
  rt->DrawLine(D2D1::Point2F(x + w * 0.34F, head_y + head_h * 0.16F),
               D2D1::Point2F(x + w * 0.24F, y + h * 0.16F), brush, ant_w, style);
  rt->DrawLine(D2D1::Point2F(x + w * 0.66F, head_y + head_h * 0.16F),
               D2D1::Point2F(x + w * 0.76F, y + h * 0.16F), brush, ant_w, style);

  // Two eyes
  const float eye_r = std::max(1.1F, size * 0.055F);
  const float eye_y = head_y + head_h * 0.58F;
  brush->SetColor(eye_color);
  rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + w * 0.36F, eye_y), eye_r, eye_r),
                  brush);
  rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + w * 0.64F, eye_y), eye_r, eye_r),
                  brush);
}

void draw_windows_mark(ID2D1HwndRenderTarget* rt, ID2D1SolidColorBrush* brush,
                       float x, float y, float size, D2D1_COLOR_F color) {
  const float pad = size * 0.14F;
  const float gap = size * 0.08F;
  const float pane = (size - pad * 2.0F - gap) * 0.5F;
  const float r = 1.2F;
  brush->SetColor(color);
  for (int row = 0; row < 2; ++row) {
    for (int col = 0; col < 2; ++col) {
      const float px = x + pad + static_cast<float>(col) * (pane + gap);
      const float py = y + pad + static_cast<float>(row) * (pane + gap);
      rt->FillRoundedRectangle(
          D2D1::RoundedRect(D2D1::RectF(px, py, px + pane, py + pane), r, r),
          brush);
    }
  }
}

}  // namespace

void draw_platform_glyph(const RenderTarget& t, float x, float y, float size,
                         deskmate::protocol::ClientPlatform platform,
                         bool active, bool dimmed) {
  if (t.rt == nullptr || t.res == nullptr || size <= 0.0F) {
    return;
  }
  const auto& p = *t.theme;
  const D2D1_COLOR_F dim_color =
      D2D1::ColorF(p.text_3.r, p.text_3.g, p.text_3.b, 0.68F);

  switch (platform) {
    case deskmate::protocol::ClientPlatform::HarmonyOS: {
      const D2D1_COLOR_F col =
          dimmed ? dim_color : D2D1::ColorF(0.812F, 0.039F, 0.173F, 1.0F);
      draw_harmony_os_mark(t.res->d2d_factory_.Get(), t.rt, t.brush, x, y, size,
                           size, col);
      break;
    }
    case deskmate::protocol::ClientPlatform::Android: {
      const D2D1_COLOR_F col =
          dimmed ? dim_color : (active ? p.success : p.text);
      draw_android_mark(t.res->d2d_factory_.Get(), t.rt, t.brush,
                        t.res->glyph_stroke_.Get(), x, y, size, col, p.card);
      break;
    }
    case deskmate::protocol::ClientPlatform::Windows: {
      const D2D1_COLOR_F col = dimmed ? dim_color : rgb(0x0078D4);
      draw_windows_mark(t.rt, t.brush, x, y, size, col);
      break;
    }
    default: {
      const D2D1_COLOR_F col =
          dimmed ? dim_color : (active ? p.accent : p.text_2);
      const float s = size / 20.0F;
      const D2D1_RECT_F body = D2D1::RectF(x + 2.2F * s, y + 3.6F * s,
                                           x + 17.8F * s, y + 16.4F * s);
      t.fill_round(body, 2.6F * s, active ? p.card : p.well);
      t.stroke_round(body, 2.6F * s, col, std::max(1.3F, 1.4F * s));
      t.line(x + 8.5F * s, y + 14.3F * s, x + 11.5F * s, y + 14.3F * s, col,
             std::max(1.2F, 1.2F * s));
      break;
    }
  }
}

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

  if (name == "gear") {
    name = "settings";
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
