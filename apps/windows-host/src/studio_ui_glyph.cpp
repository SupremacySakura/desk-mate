#include "studio_ui_internal.hpp"

#ifdef _WIN32

#include "studio_ui_glyph_data.hpp"

namespace deskmate::windows::studio_ui {
namespace {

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
    return std::clamp(scaled, 1.1F, 1.2F);
  }
  return std::max(scaled, 0.9F);
}

}  // namespace

void draw_quiet_glyph(const RenderTarget& t, std::string_view name, float cx,
                      float cy, float size, D2D1_COLOR_F color,
                      float opacity) {
  if (t.rt == nullptr || t.res == nullptr || size <= 0.0F || name.empty()) {
    return;
  }
  const glyphs::Icon* icon = glyphs::find(name);
  if (icon == nullptr || icon->view_box_width <= 0.0F ||
      icon->view_box_height <= 0.0F) {
    return;
  }

  D2D1_COLOR_F paint = color;
  paint.a = std::clamp(
      paint.a * std::clamp(opacity, 0.0F, 1.0F), 0.0F, 1.0F);
  if (paint.a <= 0.0F) {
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
