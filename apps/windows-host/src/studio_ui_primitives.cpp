#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {
namespace {

std::wstring lowercase_ascii_w(std::wstring value) {
  for (wchar_t& ch : value) {
    if (ch >= L'A' && ch <= L'Z') {
      ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
  }
  return value;
}

std::filesystem::path current_exe_dir() {
  wchar_t exe_buf[MAX_PATH]{};
  const DWORD len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) {
    return {};
  }
  return std::filesystem::path(exe_buf).parent_path();
}

std::filesystem::path find_bundled_driver_exe(
    std::initializer_list<std::wstring_view> exact_names,
    std::initializer_list<std::wstring_view> prefixes) {
  const std::filesystem::path base = current_exe_dir();
  if (base.empty()) {
    return {};
  }
  std::error_code ec;
  const std::filesystem::path search_dirs[2]{base / L"drivers", base};
  for (const auto& dir : search_dirs) {
    if (!std::filesystem::is_directory(dir, ec)) {
      continue;
    }
    for (std::wstring_view exact : exact_names) {
      const auto candidate = dir / std::wstring(exact);
      if (std::filesystem::is_regular_file(candidate, ec)) {
        return candidate;
      }
    }
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
      if (!entry.is_regular_file(ec)) {
        continue;
      }
      const std::wstring name =
          lowercase_ascii_w(entry.path().filename().wstring());
      if (name.size() < 4 || name.compare(name.size() - 4, 4, L".exe") != 0) {
        continue;
      }
      for (std::wstring_view prefix : prefixes) {
        if (name.rfind(prefix, 0) == 0) {
          return entry.path();
        }
      }
    }
  }
  return {};
}

std::filesystem::path cached_bundled_parsec_vdd() {
  static auto last_check = std::chrono::steady_clock::time_point{};
  static std::filesystem::path cached;
  const auto now = std::chrono::steady_clock::now();
  if (last_check.time_since_epoch().count() == 0 ||
      now - last_check >= std::chrono::seconds(3)) {
    last_check = now;
    cached = find_bundled_driver_exe(
        {L"parsec-vdd-0.45.0.0-setup.exe"}, {L"parsec-vdd"});
  }
  return cached;
}

std::filesystem::path cached_bundled_zadig() {
  static auto last_check = std::chrono::steady_clock::time_point{};
  static std::filesystem::path cached;
  const auto now = std::chrono::steady_clock::now();
  if (last_check.time_since_epoch().count() == 0 ||
      now - last_check >= std::chrono::seconds(3)) {
    last_check = now;
    cached = find_bundled_driver_exe({L"zadig-2.9.exe"}, {L"zadig"});
  }
  return cached;
}

void launch_local_tool_exe(const std::filesystem::path& exe_path) {
  const std::wstring exe_w = exe_path.wstring();
  const std::wstring dir_w = exe_path.parent_path().wstring();
  HINSTANCE res = ShellExecuteW(nullptr, L"open", exe_w.c_str(), nullptr,
                                dir_w.c_str(), SW_SHOWNORMAL);
  if (reinterpret_cast<INT_PTR>(res) == SE_ERR_ACCESSDENIED) {
    (void)ShellExecuteW(nullptr, L"runas", exe_w.c_str(), nullptr,
                        dir_w.c_str(), SW_SHOWNORMAL);
  }
}

}  // namespace

D2D1_COLOR_F rgb(std::uint32_t hex, float alpha) {
  return D2D1::ColorF(static_cast<float>((hex >> 16U) & 0xFFU) / 255.0F,
                      static_cast<float>((hex >> 8U) & 0xFFU) / 255.0F,
                      static_cast<float>(hex & 0xFFU) / 255.0F, alpha);
}

ThemePalette light_palette() {
  ThemePalette p;
  p.dark = false;
  p.canvas = rgb(0xF5F5F3);
  p.surface = rgb(0xFFFFFF);
  p.subtle = rgb(0xECECE8);
  p.hover = rgb(0xE5E5E0);
  p.hairline = rgb(0xE2E1DC);
  p.soft_hairline = rgb(0xECEBE6);
  p.ink = rgb(0x18181B);
  p.ink_secondary = rgb(0x5A5A60);
  p.ink_muted = rgb(0x8B8B92);
  p.accent = rgb(0x2563EB);
  p.accent_pressed = rgb(0x1D4ED8);
  p.accent_fg = rgb(0xFFFFFF);
  p.accent_soft = rgb(0xEFF6FF);
  p.accent_border = rgb(0xBFDBFE);
  p.positive = rgb(0x15803D);
  p.positive_wash = rgb(0xECFDF5);
  p.positive_border = rgb(0xA7F3D0);
  p.warning = rgb(0xB45309);
  p.warning_wash = rgb(0xFFFBEB);
  p.warning_border = rgb(0xFDE68A);
  p.danger = rgb(0xDC2626);
  p.danger_wash = rgb(0xFEF2F2);
  p.danger_border = rgb(0xFECACA);
  p.knob_white = rgb(0xFFFFFF);
  return p;
}

ThemePalette dark_palette() {
  ThemePalette p;
  p.dark = true;
  p.canvas = rgb(0x111214);
  p.surface = rgb(0x181A1E);
  p.subtle = rgb(0x212429);
  p.hover = rgb(0x292D34);
  p.hairline = rgb(0x2A2D33);
  p.soft_hairline = rgb(0x22252B);
  p.ink = rgb(0xF4F4F5);
  p.ink_secondary = rgb(0xA1A1AA);
  p.ink_muted = rgb(0x71717A);
  p.accent = rgb(0x4F8BFF);
  p.accent_pressed = rgb(0x3B7AF5);
  p.accent_fg = rgb(0x091326);
  p.accent_soft = rgb(0x18253D);
  p.accent_border = rgb(0x294A82);
  p.positive = rgb(0x34D399);
  p.positive_wash = rgb(0x122921);
  p.positive_border = rgb(0x1F5441);
  p.warning = rgb(0xFBBF24);
  p.warning_wash = rgb(0x2C2412);
  p.warning_border = rgb(0x594518);
  p.danger = rgb(0xF87171);
  p.danger_wash = rgb(0x2E1618);
  p.danger_border = rgb(0x5E2428);
  p.knob_white = rgb(0xFFFFFF);
  return p;
}

bool detect_windows_dark_theme() {
  DWORD value = 1;
  DWORD size = sizeof(value);
  const LSTATUS st = RegGetValueW(
      HKEY_CURRENT_USER,
      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
      L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
  if (st == ERROR_SUCCESS) {
    return value == 0;
  }
  return false;
}

std::wstring utf8_to_wide(const std::string& text) {
  if (text.empty()) {
    return {};
  }
  const int needed = MultiByteToWideChar(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  if (needed <= 0) {
    return {};
  }
  std::wstring out(static_cast<std::size_t>(needed), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), needed);
  return out;
}

std::string wide_to_utf8(const std::wstring& text) {
  if (text.empty()) {
    return {};
  }
  const int needed = WideCharToMultiByte(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
      nullptr, nullptr);
  if (needed <= 0) {
    return {};
  }
  std::string out(static_cast<std::size_t>(needed), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), needed, nullptr, nullptr);
  return out;
}

void copy_to_clipboard(HWND owner, const std::string& text) {
  const std::wstring wide = utf8_to_wide(text);
  if (!OpenClipboard(owner)) {
    return;
  }
  EmptyClipboard();
  const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
  HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (mem != nullptr) {
    void* ptr = GlobalLock(mem);
    if (ptr != nullptr) {
      std::memcpy(ptr, wide.c_str(), bytes);
      GlobalUnlock(mem);
      SetClipboardData(CF_UNICODETEXT, mem);
    } else {
      GlobalFree(mem);
    }
  }
  CloseClipboard();
}

std::wstring read_clipboard_text(HWND owner) {
  if (!OpenClipboard(owner)) {
    return {};
  }
  std::wstring out;
  HANDLE hdata = GetClipboardData(CF_UNICODETEXT);
  if (hdata != nullptr) {
    const auto* ptr = static_cast<const wchar_t*>(GlobalLock(hdata));
    if (ptr != nullptr) {
      out = ptr;
      GlobalUnlock(hdata);
    }
  }
  CloseClipboard();
  return out;
}

void open_shell_target(const wchar_t* target) {
  ShellExecuteW(nullptr, L"open", target, nullptr, nullptr, SW_SHOWNORMAL);
}

void open_shell_target_utf8(const std::string& target) {
  if (target.empty()) {
    return;
  }
  const std::wstring w = utf8_to_wide(target);
  open_shell_target(w.c_str());
}

bool has_bundled_parsec_vdd() {
  return !cached_bundled_parsec_vdd().empty();
}

bool has_bundled_zadig() { return !cached_bundled_zadig().empty(); }

void launch_parsec_vdd_or_web() {
  const auto path = cached_bundled_parsec_vdd();
  if (!path.empty()) {
    launch_local_tool_exe(path);
    return;
  }
  open_shell_target(L"https://github.com/nomi-san/parsec-vdd/releases");
}

void launch_zadig_or_web() {
  const auto path = cached_bundled_zadig();
  if (!path.empty()) {
    launch_local_tool_exe(path);
    return;
  }
  open_shell_target(L"https://zadig.akeo.ie/");
}

std::string format_bitrate_mbps(double mbps) {
  if (mbps <= 0.0) {
    return {};
  }
  char buf[32]{};
  if (mbps < 0.1) {
    std::snprintf(buf, sizeof(buf), "%.2f", mbps);
  } else {
    std::snprintf(buf, sizeof(buf), "%.1f", mbps);
  }
  return std::string(buf);
}

Tone tone_for_badge(const std::string& badge) {
  if (badge == "会话已建立" || badge.find("运行中") != std::string::npos ||
      badge == "测试模式") {
    return Tone::Accent;
  }
  if (badge == "出错") {
    return Tone::Danger;
  }
  if (badge == "待授权" || badge == "待驱动" ||
      badge == "待装虚拟屏" || badge == "未就绪" || badge == "已拦截" ||
      badge == "连接已断开") {
    return Tone::Warning;
  }
  if (badge.find("已连接") != std::string::npos || badge == "协商中" ||
      badge == "已开启" || badge == "运行中" || badge == "允许连接" ||
      badge == "USB 已接入" || badge == "原生触摸可用") {
    return Tone::Positive;
  }
  return Tone::Neutral;
}

D2D1_COLOR_F tone_fg(const ThemePalette& p, Tone t) {
  switch (t) {
    case Tone::Neutral:
      return p.ink_secondary;
    case Tone::Accent:
      return p.accent;
    case Tone::Positive:
      return p.positive;
    case Tone::Warning:
      return p.warning;
    case Tone::Danger:
      return p.danger;
  }
  return p.ink_secondary;
}

D2D1_COLOR_F tone_dot(const ThemePalette& p, Tone t) {
  switch (t) {
    case Tone::Neutral:
      return p.ink_muted;
    case Tone::Accent:
      return p.accent;
    case Tone::Positive:
      return p.positive;
    case Tone::Warning:
      return p.warning;
    case Tone::Danger:
      return p.danger;
  }
  return p.ink_muted;
}

D2D1_COLOR_F tone_bg(const ThemePalette& p, Tone t) {
  switch (t) {
    case Tone::Neutral:
      return p.subtle;
    case Tone::Accent:
      return p.accent_soft;
    case Tone::Positive:
      return p.positive_wash;
    case Tone::Warning:
      return p.warning_wash;
    case Tone::Danger:
      return p.danger_wash;
  }
  return p.subtle;
}

D2D1_COLOR_F tone_border(const ThemePalette& p, Tone t) {
  switch (t) {
    case Tone::Neutral:
      return p.hairline;
    case Tone::Accent:
      return p.accent_border;
    case Tone::Positive:
      return p.positive_border;
    case Tone::Warning:
      return p.warning_border;
    case Tone::Danger:
      return p.danger_border;
  }
  return p.hairline;
}

bool point_in_rect(float x, float y, const D2D1_RECT_F& r) {
  return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::optional<D2D1_RECT_F> intersect_rect(const D2D1_RECT_F& a,
                                          const D2D1_RECT_F& b) {
  const float left = std::max(a.left, b.left);
  const float top = std::max(a.top, b.top);
  const float right = std::min(a.right, b.right);
  const float bottom = std::min(a.bottom, b.bottom);
  if (right <= left || bottom <= top) {
    return std::nullopt;
  }
  return D2D1::RectF(left, top, right, bottom);
}

bool StudioRenderer::init_factories() {
  if (d2d_factory_ == nullptr) {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                 d2d_factory_.GetAddressOf()))) {
      return false;
    }
  }
  if (dw_factory_ == nullptr) {
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dw_factory_.GetAddressOf())))) {
      return false;
    }
  }
  if (dashed_stroke_ == nullptr) {
    D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND, 10.0F, D2D1_DASH_STYLE_CUSTOM, 0.0F);
    const float dashes[] = {4.0F, 4.0F};
    d2d_factory_->CreateStrokeStyle(&props, dashes, 2,
                                    dashed_stroke_.GetAddressOf());
  }
  return true;
}

ComPtr<IDWriteTextFormat> StudioRenderer::make_format(float size, bool mono,
                                                      bool bold,
                                                      bool light) const {
  ComPtr<IDWriteTextFormat> fmt;
  const wchar_t* family = mono ? L"Consolas" : L"Microsoft YaHei UI";
  const DWRITE_FONT_WEIGHT weight =
      bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD
           : (light ? DWRITE_FONT_WEIGHT_LIGHT : DWRITE_FONT_WEIGHT_NORMAL);
  dw_factory_->CreateTextFormat(family, nullptr, weight,
                                DWRITE_FONT_STYLE_NORMAL,
                                DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN",
                                fmt.GetAddressOf());
  if (fmt != nullptr) {
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
  }
  return fmt;
}

D2D1_SIZE_F StudioRenderer::measure(const std::string& text,
                                    IDWriteTextFormat* fmt,
                                    float max_w) const {
  const std::wstring w = utf8_to_wide(text);
  if (w.empty() || fmt == nullptr) {
    return {0.0F, 0.0F};
  }
  ComPtr<IDWriteTextLayout> layout;
  if (FAILED(dw_factory_->CreateTextLayout(
          w.c_str(), static_cast<UINT32>(w.size()), fmt, max_w, 10000.0F,
          layout.GetAddressOf()))) {
    return {0.0F, 0.0F};
  }
  DWRITE_TEXT_METRICS m{};
  layout->GetMetrics(&m);
  return {m.widthIncludingTrailingWhitespace, m.height};
}

void RenderTarget::set_color(D2D1_COLOR_F c) const { brush->SetColor(c); }

void RenderTarget::fill_rect(const D2D1_RECT_F& r, D2D1_COLOR_F c) const {
  set_color(c);
  rt->FillRectangle(r, brush);
}

void RenderTarget::fill_round(const D2D1_RECT_F& r, float radius,
                              D2D1_COLOR_F c) const {
  set_color(c);
  rt->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush);
}

void RenderTarget::stroke_round(const D2D1_RECT_F& r, float radius,
                                D2D1_COLOR_F c, float width,
                                bool dashed) const {
  set_color(c);
  rt->DrawRoundedRectangle(
      D2D1::RoundedRect(r, radius, radius), brush, width,
      dashed ? res->dashed_stroke_.Get() : nullptr);
}

void RenderTarget::fill_circle(float cx, float cy, float r,
                               D2D1_COLOR_F c) const {
  set_color(c);
  rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush);
}

void RenderTarget::stroke_circle(float cx, float cy, float r, D2D1_COLOR_F c,
                                 float width) const {
  set_color(c);
  rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush, width);
}

void RenderTarget::line(float x1, float y1, float x2, float y2, D2D1_COLOR_F c,
                        float width, bool dashed) const {
  set_color(c);
  rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush, width,
               dashed ? res->dashed_stroke_.Get() : nullptr);
}

void RenderTarget::draw_text(const std::string& text, const D2D1_RECT_F& r,
                             IDWriteTextFormat* fmt, D2D1_COLOR_F c,
                             DWRITE_TEXT_ALIGNMENT h_align,
                             DWRITE_PARAGRAPH_ALIGNMENT v_align,
                             bool ellipsis) const {
  if (text.empty() || fmt == nullptr) {
    return;
  }
  const std::wstring w = utf8_to_wide(text);
  fmt->SetTextAlignment(h_align);
  fmt->SetParagraphAlignment(v_align);
  ComPtr<IDWriteTextLayout> layout;
  const float w_lim = std::max(1.0F, r.right - r.left);
  const float h_lim = std::max(1.0F, r.bottom - r.top);
  if (SUCCEEDED(res->dw_factory_->CreateTextLayout(
          w.c_str(), static_cast<UINT32>(w.size()), fmt, w_lim, h_lim,
          layout.GetAddressOf()))) {
    if (ellipsis) {
      DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
      ComPtr<IDWriteInlineObject> ellip;
      res->dw_factory_->CreateEllipsisTrimmingSign(fmt, ellip.GetAddressOf());
      layout->SetTrimming(&trim, ellip.Get());
      layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    set_color(c);
    rt->DrawTextLayout(D2D1::Point2F(r.left, r.top), layout.Get(), brush,
                       D2D1_DRAW_TEXT_OPTIONS_CLIP);
  }
}

void RenderTarget::add_hit(const D2D1_RECT_F& r,
                           std::function<void()> fn) const {
  if (hits == nullptr || !fn) {
    return;
  }
  if (hit_clip.has_value()) {
    const auto clipped = intersect_rect(r, *hit_clip);
    if (!clipped.has_value()) {
      return;
    }
    hits->push_back({*clipped, std::move(fn)});
    return;
  }
  hits->push_back({r, std::move(fn)});
}

bool RenderTarget::is_hovered(const D2D1_RECT_F& r) const {
  if (hit_clip.has_value() && !point_in_rect(mouse_x, mouse_y, *hit_clip)) {
    return false;
  }
  return point_in_rect(mouse_x, mouse_y, r);
}

bool RenderTarget::is_pressed(const D2D1_RECT_F& r) const {
  return mouse_down && is_hovered(r);
}

void draw_studio_background(const RenderTarget& t, float w, float h) {
  t.fill_rect(D2D1::RectF(0, 0, w, h), t.theme->canvas);
}

void draw_dual_display_glyph(const RenderTarget& t, float x, float y,
                             float size, bool linked, bool streaming) {
  const ThemePalette& p = *t.theme;
  const D2D1_RECT_F box = D2D1::RectF(x, y, x + size, y + size);
  t.fill_round(box, 10.0F, streaming ? p.accent_soft : p.subtle);
  t.stroke_round(box, 10.0F, streaming ? p.accent_border : p.hairline, 1.0F);

  const D2D1_RECT_F pc = D2D1::RectF(x + size * 0.16F, y + size * 0.24F,
                                     x + size * 0.66F, y + size * 0.62F);
  t.stroke_round(pc, 2.5F, p.ink, 1.25F);
  const float mid_x = (pc.left + pc.right) * 0.5F;
  t.line(mid_x, pc.bottom, mid_x, pc.bottom + size * 0.09F, p.ink_muted, 1.1F);
  t.line(mid_x - size * 0.10F, pc.bottom + size * 0.09F,
         mid_x + size * 0.10F, pc.bottom + size * 0.09F, p.ink_muted, 1.1F);

  const D2D1_RECT_F pad = D2D1::RectF(x + size * 0.44F, y + size * 0.41F,
                                      x + size * 0.84F, y + size * 0.76F);
  t.fill_round(pad, 2.5F, streaming ? p.accent_soft : p.surface);
  t.stroke_round(pad, 2.5F, (streaming || linked) ? p.accent : p.ink,
                 (streaming || linked) ? 1.4F : 1.15F);
  t.fill_circle(pad.right - 3.8F, pad.top + 4.0F, 1.4F,
                streaming ? p.accent : (linked ? p.positive : p.ink_muted));
}

void draw_device_glyph(const RenderTarget& t, float x, float y, float size,
                       bool active, bool allowed) {
  const ThemePalette& p = *t.theme;
  const D2D1_RECT_F box = D2D1::RectF(x, y, x + size, y + size);
  t.fill_round(box, 10.0F, active ? p.accent_soft : p.subtle);
  t.stroke_round(box, 10.0F, active ? p.accent_border : p.hairline, 1.0F);

  const D2D1_RECT_F frame = D2D1::RectF(x + size * 0.20F, y + size * 0.27F,
                                        x + size * 0.80F, y + size * 0.73F);
  t.fill_round(frame, 3.0F, active ? p.accent_soft : p.surface);
  const D2D1_COLOR_F stroke_col =
      !allowed ? p.ink_muted : (active ? p.accent : p.ink);
  t.stroke_round(frame, 3.0F, stroke_col, active ? 1.35F : 1.1F);
  t.fill_circle(frame.right - 4.2F, frame.top + 4.5F, 1.4F,
                !allowed ? p.warning : (active ? p.accent : p.positive));
}

void draw_platform_glyph(const RenderTarget& t, float x, float y, float size,
                         deskmate::protocol::ClientPlatform platform,
                         bool active, bool dimmed) {
  const ThemePalette& p = *t.theme;
  D2D1_COLOR_F tint = p.ink_secondary;
  if (dimmed) {
    tint = D2D1::ColorF(p.ink_muted.r, p.ink_muted.g, p.ink_muted.b, 0.65F);
  } else {
    switch (platform) {
      case deskmate::protocol::ClientPlatform::Windows:
        tint = active ? p.accent : p.ink;
        break;
      case deskmate::protocol::ClientPlatform::HarmonyOS:
        tint = rgb(0xCF0A2C);
        break;
      case deskmate::protocol::ClientPlatform::Android:
        tint = active ? p.positive : p.ink;
        break;
      case deskmate::protocol::ClientPlatform::MacOS:
        tint = p.ink;
        break;
      case deskmate::protocol::ClientPlatform::Unknown:
        tint = active ? p.accent : p.ink_secondary;
        break;
    }
  }

  switch (platform) {
    case deskmate::protocol::ClientPlatform::Windows: {
      const float pad = size * 0.14F;
      const float gap = size * 0.08F;
      const float pane = (size - pad * 2.0F - gap) * 0.5F;
      const D2D1_RECT_F rects[4] = {
          D2D1::RectF(x + pad, y + pad, x + pad + pane, y + pad + pane),
          D2D1::RectF(x + pad + pane + gap, y + pad, x + pad + pane * 2.0F + gap,
                      y + pad + pane),
          D2D1::RectF(x + pad, y + pad + pane + gap, x + pad + pane,
                      y + pad + pane * 2.0F + gap),
          D2D1::RectF(x + pad + pane + gap, y + pad + pane + gap,
                      x + pad + pane * 2.0F + gap, y + pad + pane * 2.0F + gap),
      };
      for (const auto& r : rects) {
        t.fill_round(r, 1.2F, tint);
      }
      break;
    }
    case deskmate::protocol::ClientPlatform::HarmonyOS: {
      // 8-petal symmetric Huawei / HarmonyOS flower emblem
      auto pt = [&](float nx, float ny, bool mirror) -> D2D1_POINT_2F {
        return D2D1::Point2F(x + (mirror ? (1.0F - nx) : nx) * size,
                             y + ny * size);
      };
      auto fill_petal = [&](const std::function<void(ID2D1GeometrySink*)>& build) {
        ComPtr<ID2D1PathGeometry> geom;
        if (FAILED(t.res->d2d_factory_->CreatePathGeometry(geom.GetAddressOf())))
          return;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(geom->Open(sink.GetAddressOf()))) return;
        build(sink.Get());
        sink->Close();
        t.set_color(tint);
        t.rt->FillGeometry(geom.Get(), t.brush);
      };
      for (bool mirror : {false, true}) {
        // 1. Top inner petal
        fill_petal([&](ID2D1GeometrySink* s) {
          s->BeginFigure(pt(0.528F, 0.680F, mirror), D2D1_FIGURE_BEGIN_FILLED);
          s->AddBezier(D2D1::BezierSegment(pt(0.506F, 0.470F, mirror),
                                           pt(0.514F, 0.250F, mirror),
                                           pt(0.572F, 0.125F, mirror)));
          s->AddBezier(D2D1::BezierSegment(pt(0.710F, 0.135F, mirror),
                                           pt(0.748F, 0.220F, mirror),
                                           pt(0.715F, 0.340F, mirror)));
          s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
              pt(0.640F, 0.520F, mirror), pt(0.538F, 0.680F, mirror)));
          s->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        // 2. Upper-middle petal
        fill_petal([&](ID2D1GeometrySink* s) {
          s->BeginFigure(pt(0.572F, 0.702F, mirror), D2D1_FIGURE_BEGIN_FILLED);
          s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
              pt(0.700F, 0.455F, mirror), pt(0.845F, 0.258F, mirror)));
          s->AddBezier(D2D1::BezierSegment(pt(0.938F, 0.345F, mirror),
                                           pt(0.948F, 0.430F, mirror),
                                           pt(0.892F, 0.495F, mirror)));
          s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
              pt(0.760F, 0.615F, mirror), pt(0.585F, 0.714F, mirror)));
          s->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        // 3. Lower-middle petal
        fill_petal([&](ID2D1GeometrySink* s) {
          s->BeginFigure(pt(0.594F, 0.742F, mirror), D2D1_FIGURE_BEGIN_FILLED);
          s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
              pt(0.805F, 0.610F, mirror), pt(0.986F, 0.514F, mirror)));
          s->AddBezier(D2D1::BezierSegment(pt(0.998F, 0.635F, mirror),
                                           pt(0.932F, 0.720F, mirror),
                                           pt(0.842F, 0.746F, mirror)));
          s->AddLine(pt(0.594F, 0.748F, mirror));
          s->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
        // 4. Bottom base petal
        fill_petal([&](ID2D1GeometrySink* s) {
          s->BeginFigure(pt(0.594F, 0.774F, mirror), D2D1_FIGURE_BEGIN_FILLED);
          s->AddLine(pt(0.904F, 0.780F, mirror));
          s->AddBezier(D2D1::BezierSegment(pt(0.822F, 0.895F, mirror),
                                           pt(0.742F, 0.902F, mirror),
                                           pt(0.594F, 0.782F, mirror)));
          s->EndFigure(D2D1_FIGURE_END_CLOSED);
        });
      }
      break;
    }
    case deskmate::protocol::ClientPlatform::Android: {
      const float head_w = size * 0.76F;
      const float head_h = size * 0.44F;
      const float head_x = x + (size - head_w) * 0.5F;
      const float head_y = y + size * 0.36F;
      ComPtr<ID2D1PathGeometry> dome;
      if (SUCCEEDED(t.res->d2d_factory_->CreatePathGeometry(dome.GetAddressOf()))) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(dome->Open(sink.GetAddressOf()))) {
          const float r = head_w * 0.5F;
          const float base_y = head_y + head_h;
          sink->BeginFigure(D2D1::Point2F(head_x, base_y),
                            D2D1_FIGURE_BEGIN_FILLED);
          sink->AddArc(D2D1::ArcSegment(
              D2D1::Point2F(head_x + head_w, base_y), D2D1::SizeF(r, r), 0.0F,
              D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
          sink->AddLine(D2D1::Point2F(head_x, base_y));
          sink->EndFigure(D2D1_FIGURE_END_CLOSED);
          sink->Close();
          t.set_color(tint);
          t.rt->FillGeometry(dome.Get(), t.brush);
        }
      }
      const float ant_w = std::max(1.3F, size * 0.075F);
      t.line(x + size * 0.34F, head_y + head_h * 0.18F, x + size * 0.24F,
             y + size * 0.16F, tint, ant_w);
      t.line(x + size * 0.66F, head_y + head_h * 0.18F, x + size * 0.76F,
             y + size * 0.16F, tint, ant_w);
      const float eye_r = std::max(1.1F, size * 0.055F);
      const float eye_y = head_y + head_h * 0.58F;
      t.fill_circle(x + size * 0.36F, eye_y, eye_r, p.surface);
      t.fill_circle(x + size * 0.64F, eye_y, eye_r, p.surface);
      break;
    }
    case deskmate::protocol::ClientPlatform::MacOS:
    case deskmate::protocol::ClientPlatform::Unknown: {
      const D2D1_RECT_F frame =
          D2D1::RectF(x + size * 0.12F, y + size * 0.22F,
                      x + size * 0.88F, y + size * 0.78F);
      t.stroke_round(frame, 3.0F, tint, 1.5F);
      t.fill_circle(frame.right - 3.6F, (frame.top + frame.bottom) * 0.5F, 1.1F,
                    tint);
      break;
    }
  }
}

void draw_speaker_icon(const RenderTarget& t, float cx, float cy, float size,
                       bool enabled, D2D1_COLOR_F color) {
  const float s = size * 0.5F;
  ComPtr<ID2D1PathGeometry> body;
  if (SUCCEEDED(t.res->d2d_factory_->CreatePathGeometry(body.GetAddressOf()))) {
    ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(body->Open(sink.GetAddressOf()))) {
      sink->BeginFigure(D2D1::Point2F(cx - s * 0.85F, cy - s * 0.32F),
                        D2D1_FIGURE_BEGIN_FILLED);
      sink->AddLine(D2D1::Point2F(cx - s * 0.38F, cy - s * 0.32F));
      sink->AddLine(D2D1::Point2F(cx + s * 0.08F, cy - s * 0.75F));
      sink->AddLine(D2D1::Point2F(cx + s * 0.08F, cy + s * 0.75F));
      sink->AddLine(D2D1::Point2F(cx - s * 0.38F, cy + s * 0.32F));
      sink->AddLine(D2D1::Point2F(cx - s * 0.85F, cy + s * 0.32F));
      sink->EndFigure(D2D1_FIGURE_END_CLOSED);
      sink->Close();
      t.set_color(color);
      t.rt->FillGeometry(body.Get(), t.brush);
    }
  }
  if (enabled) {
    t.line(cx + s * 0.36F, cy - s * 0.32F, cx + s * 0.44F, cy + s * 0.32F,
           color, 1.3F);
    t.line(cx + s * 0.68F, cy - s * 0.56F, cx + s * 0.78F, cy + s * 0.56F,
           color, 1.3F);
  } else {
    t.line(cx + s * 0.30F, cy - s * 0.38F, cx + s * 0.86F, cy + s * 0.38F,
           color, 1.35F);
    t.line(cx + s * 0.86F, cy - s * 0.38F, cx + s * 0.30F, cy + s * 0.38F,
           color, 1.35F);
  }
}

void draw_display_icon(const RenderTarget& t, float cx, float cy, float size,
                       D2D1_COLOR_F color) {
  const float w = size * 0.92F;
  const float h = size * 0.64F;
  const D2D1_RECT_F r =
      D2D1::RectF(cx - w * 0.5F, cy - h * 0.58F, cx + w * 0.5F, cy + h * 0.42F);
  t.stroke_round(r, 2.0F, color, 1.3F);
  t.line(cx, r.bottom, cx, r.bottom + size * 0.18F, color, 1.25F);
  t.line(cx - size * 0.24F, r.bottom + size * 0.18F, cx + size * 0.24F,
         r.bottom + size * 0.18F, color, 1.25F);
}

void draw_touch_icon(const RenderTarget& t, float cx, float cy, float size,
                     D2D1_COLOR_F color) {
  const float r = size * 0.38F;
  t.stroke_circle(cx, cy - size * 0.08F, r, color, 1.2F);
  t.fill_circle(cx, cy - size * 0.08F, size * 0.12F, color);
  t.line(cx, cy + size * 0.10F, cx, cy + size * 0.48F, color, 1.4F);
}

void draw_gear_icon(const RenderTarget& t, float cx, float cy, float size,
                    D2D1_COLOR_F color) {
  const float r_out = size * 0.36F;
  const float r_in = size * 0.15F;
  t.stroke_circle(cx, cy, r_out, color, 1.5F);
  t.stroke_circle(cx, cy, r_in, color, 1.2F);
  constexpr float kPi = 3.14159265F;
  for (int i = 0; i < 8; ++i) {
    const float a = static_cast<float>(i) * (kPi * 0.25F);
    const float ca = std::cos(a);
    const float sa = std::sin(a);
    t.line(cx + ca * (r_out + 0.5F), cy + sa * (r_out + 0.5F),
           cx + ca * (r_out + 2.4F), cy + sa * (r_out + 2.4F), color, 1.5F);
  }
}

void draw_power_icon(const RenderTarget& t, float cx, float cy, float size,
                     D2D1_COLOR_F color) {
  const float r = size * 0.36F;
  ComPtr<ID2D1PathGeometry> arc;
  if (SUCCEEDED(t.res->d2d_factory_->CreatePathGeometry(arc.GetAddressOf()))) {
    ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(arc->Open(sink.GetAddressOf()))) {
      const float dx = r * 0.55F;
      const float dy = -r * 0.84F;
      sink->BeginFigure(D2D1::Point2F(cx + dx, cy + dy),
                        D2D1_FIGURE_BEGIN_HOLLOW);
      sink->AddArc(D2D1::ArcSegment(
          D2D1::Point2F(cx - dx, cy + dy), D2D1::SizeF(r, r), 0.0F,
          D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      t.set_color(color);
      t.rt->DrawGeometry(arc.Get(), t.brush, 1.5F);
    }
  }
  t.line(cx, cy - r - 1.5F, cx, cy - 0.5F, color, 1.6F);
}

void draw_refresh_icon(const RenderTarget& t, float cx, float cy, float size,
                       D2D1_COLOR_F color) {
  const float r = size * 0.36F;
  ComPtr<ID2D1PathGeometry> arc;
  if (SUCCEEDED(t.res->d2d_factory_->CreatePathGeometry(arc.GetAddressOf()))) {
    ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(arc->Open(sink.GetAddressOf()))) {
      sink->BeginFigure(D2D1::Point2F(cx + r * 0.72F, cy - r * 0.68F),
                        D2D1_FIGURE_BEGIN_HOLLOW);
      sink->AddArc(D2D1::ArcSegment(
          D2D1::Point2F(cx + r * 0.92F, cy + r * 0.36F), D2D1::SizeF(r, r),
          0.0F, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
      sink->EndFigure(D2D1_FIGURE_END_OPEN);
      sink->Close();
      t.set_color(color);
      t.rt->DrawGeometry(arc.Get(), t.brush, 1.45F);
    }
  }
  const float ax = cx + r * 0.72F;
  const float ay = cy - r * 0.68F;
  t.line(ax, ay, ax - 3.2F, ay - 0.6F, color, 1.45F);
  t.line(ax, ay, ax + 0.6F, ay - 3.2F, color, 1.45F);
}

void draw_ellipsis_icon(const RenderTarget& t, float cx, float cy,
                        D2D1_COLOR_F color) {
  t.fill_circle(cx - 4.5F, cy, 1.3F, color);
  t.fill_circle(cx, cy, 1.3F, color);
  t.fill_circle(cx + 4.5F, cy, 1.3F, color);
}

float draw_status_badge(const RenderTarget& t, float x, float y,
                        const std::string& text, Tone tone,
                        IDWriteTextFormat* fmt) {
  const ThemePalette& p = *t.theme;
  const D2D1_SIZE_F sz = t.res->measure(text, fmt);
  const float w = std::ceil(sz.width) + 28.0F;
  const float h = 22.0F;
  const D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + h);
  t.fill_round(r, h * 0.5F, tone_bg(p, tone));
  t.stroke_round(r, h * 0.5F, tone_border(p, tone), 1.0F);
  t.fill_circle(x + 11.0F, y + h * 0.5F, 2.8F, tone_dot(p, tone));
  t.draw_text(text, D2D1::RectF(x + 18.0F, y, x + w - 8.0F, y + h), fmt,
              tone_fg(p, tone), DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  return w;
}

void draw_section_header(const RenderTarget& t, float x, float y, float width,
                         const std::string& title, IDWriteTextFormat* fmt) {
  t.draw_text(title, D2D1::RectF(x, y, x + width, y + 20.0F), fmt,
              t.theme->ink, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void draw_hairline_toggle(const RenderTarget& t, float x, float y, bool is_on,
                          std::function<void()> on_click) {
  const ThemePalette& p = *t.theme;
  const float w = 38.0F;
  const float h = 22.0F;
  const D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + h);
  t.fill_round(r, h * 0.5F, is_on ? p.accent : p.subtle);
  t.stroke_round(r, h * 0.5F, is_on ? p.accent : p.hairline, 1.0F);
  const float kx = is_on ? (x + w - 11.0F) : (x + 11.0F);
  t.fill_circle(kx, y + h * 0.5F, 8.0F, p.knob_white);
  t.add_hit(r, std::move(on_click));
}

float draw_primary_button(const RenderTarget& t, float x, float y,
                          const std::string& label, IDWriteTextFormat* fmt,
                          std::function<void()> on_click, float fixed_w) {
  const ThemePalette& p = *t.theme;
  const float w =
      fixed_w > 0.0F ? fixed_w : (std::ceil(t.res->measure(label, fmt).width) + 28.0F);
  const float h = 32.0F;
  const D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + h);
  const bool pressed = t.is_pressed(r);
  const bool hovered = t.is_hovered(r);
  t.fill_round(r, 10.0F, (pressed || hovered) ? p.accent_pressed : p.accent);
  t.draw_text(label, r, fmt, p.accent_fg, DWRITE_TEXT_ALIGNMENT_CENTER,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  t.add_hit(r, std::move(on_click));
  return w;
}

float draw_secondary_button(const RenderTarget& t, float x, float y,
                            const std::string& label, IDWriteTextFormat* fmt,
                            std::function<void()> on_click, float fixed_w) {
  const ThemePalette& p = *t.theme;
  const float w =
      fixed_w > 0.0F ? fixed_w : (std::ceil(t.res->measure(label, fmt).width) + 24.0F);
  const float h = 30.0F;
  const D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + h);
  const bool pressed = t.is_pressed(r);
  const bool hovered = t.is_hovered(r);
  t.fill_round(r, 10.0F, (pressed || hovered) ? p.hover : p.subtle);
  t.stroke_round(r, 10.0F, p.hairline, 1.0F);
  t.draw_text(label, r, fmt, p.ink, DWRITE_TEXT_ALIGNMENT_CENTER,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  t.add_hit(r, std::move(on_click));
  return w;
}

void draw_segment_option(const RenderTarget& t, const D2D1_RECT_F& r,
                         const std::string& label, bool active,
                         IDWriteTextFormat* fmt,
                         std::function<void()> on_click) {
  const ThemePalette& p = *t.theme;
  const bool hovered = t.is_hovered(r);
  t.fill_round(r, 10.0F,
               active ? p.accent_soft : (hovered ? p.hover : p.subtle));
  t.stroke_round(r, 10.0F, active ? p.accent_border : p.soft_hairline, 1.0F);
  t.draw_text(label, r, fmt, active ? p.accent : p.ink_secondary,
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
              true);
  t.add_hit(r, std::move(on_click));
}

HICON create_tray_hicon(bool connected, bool streaming) {
  const int size = 32;
  BITMAPV5HEADER bi{};
  bi.bV5Size = sizeof(BITMAPV5HEADER);
  bi.bV5Width = size;
  bi.bV5Height = -size;
  bi.bV5Planes = 1;
  bi.bV5BitCount = 32;
  bi.bV5Compression = BI_BITFIELDS;
  bi.bV5RedMask = 0x00FF0000;
  bi.bV5GreenMask = 0x0000FF00;
  bi.bV5BlueMask = 0x000000FF;
  bi.bV5AlphaMask = 0xFF000000;

  HDC screen = GetDC(nullptr);
  void* bits = nullptr;
  HBITMAP color = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&bi),
                                   DIB_RGB_COLORS, &bits, nullptr, 0);
  HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
  if (color == nullptr || mask == nullptr || bits == nullptr) {
    if (color) DeleteObject(color);
    if (mask) DeleteObject(mask);
    ReleaseDC(nullptr, screen);
    return nullptr;
  }
  std::memset(bits, 0, static_cast<std::size_t>(size) * size * 4);
  auto* px = static_cast<std::uint32_t*>(bits);

  auto put = [&](int x, int y, std::uint32_t argb) {
    if (x >= 0 && x < size && y >= 0 && y < size) {
      px[y * size + x] = argb;
    }
  };
  auto stroke_box = [&](int x0, int y0, int x1, int y1, std::uint32_t argb,
                        int thickness = 2) {
    for (int t = 0; t < thickness; ++t) {
      for (int x = x0; x <= x1; ++x) {
        put(x, y0 + t, argb);
        put(x, y1 - t, argb);
      }
      for (int y = y0; y <= y1; ++y) {
        put(x0 + t, y, argb);
        put(x1 - t, y, argb);
      }
    }
  };
  auto fill_box = [&](int x0, int y0, int x1, int y1, std::uint32_t argb) {
    for (int y = y0; y <= y1; ++y) {
      for (int x = x0; x <= x1; ++x) {
        put(x, y, argb);
      }
    }
  };

  const std::uint32_t ink = 0xFF18181B;
  const std::uint32_t accent = 0xFF2563EB;
  const std::uint32_t positive = 0xFF15803D;
  const std::uint32_t white = 0xFFF5F5F3;

  fill_box(3, 4, 21, 18, white);
  stroke_box(3, 4, 21, 18, ink, 2);
  fill_box(11, 19, 13, 22, ink);
  fill_box(7, 22, 17, 24, ink);

  fill_box(13, 12, 29, 27, white);
  stroke_box(13, 12, 29, 27, streaming ? accent : ink, 2);
  if (streaming) {
    fill_box(17, 16, 25, 23, accent);
  } else if (connected) {
    fill_box(19, 18, 23, 21, positive);
  }

  ICONINFO ii{};
  ii.fIcon = TRUE;
  ii.hbmMask = mask;
  ii.hbmColor = color;
  HICON icon = CreateIconIndirect(&ii);

  DeleteObject(color);
  DeleteObject(mask);
  ReleaseDC(nullptr, screen);
  return icon;
}

}  // namespace deskmate::windows::studio_ui

#endif
