#include "studio_ui_internal.hpp"

#ifdef _WIN32

namespace deskmate::windows::studio_ui {

D2D1_COLOR_F rgb(std::uint32_t hex, float alpha) {
  return D2D1::ColorF(
      static_cast<float>((hex >> 16) & 0xFFu) / 255.0F,
      static_cast<float>((hex >> 8) & 0xFFu) / 255.0F,
      static_cast<float>(hex & 0xFFu) / 255.0F, alpha);
}

D2D1_COLOR_F to_d2d(const OinkColor& c) {
  return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

ThemePalette build_theme_palette(const OinkThemePalette& m) {
  ThemePalette p;
  p.dark = m.dark;
  p.surface = to_d2d(m.surface);
  p.card = to_d2d(m.card);
  p.well = to_d2d(m.well);
  p.well_hi = to_d2d(m.well_hi);
  p.fill = to_d2d(m.fill);
  p.pop = to_d2d(m.pop);
  p.hover = to_d2d(m.hover);
  p.line = to_d2d(m.line);
  p.line_2 = to_d2d(m.line_2);
  p.text = to_d2d(m.text);
  p.text_2 = to_d2d(m.text_2);
  p.text_3 = to_d2d(m.text_3);
  p.inv = to_d2d(m.inv);
  p.on_inv = to_d2d(m.on_inv);
  p.success = to_d2d(m.success);
  p.success_text = to_d2d(m.success_text);
  p.danger = to_d2d(m.danger);
  p.danger_soft = to_d2d(m.danger_soft);
  p.accent = to_d2d(m.accent.accent);
  p.accent_deep = to_d2d(m.accent.accent_deep);
  p.accent_soft = to_d2d(m.accent.accent_soft);
  p.on_accent = to_d2d(m.accent.on_accent);

  // Compatibility aliases
  p.canvas = p.surface;
  p.shell = p.surface;
  p.seg_thumb = p.card;
  p.subtle = p.well;
  p.row_hover = p.hover;
  p.hairline = p.line;
  p.soft_hairline = p.line;
  p.ink = p.text;
  p.ink_secondary = p.text_2;
  p.ink_muted = p.text_3;
  p.accent_pressed = p.accent_deep;
  p.accent_fg = p.on_accent;
  p.accent_border = p.accent;
  p.positive = p.success_text;
  p.positive_wash = D2D1::ColorF(p.success.r, p.success.g, p.success.b,
                                 m.dark ? 0.16F : 0.12F);
  p.positive_border = D2D1::ColorF(p.success.r, p.success.g, p.success.b,
                                   m.dark ? 0.36F : 0.28F);
  p.warning = m.dark ? rgb(0xF5B238) : rgb(0xB25E09);
  p.warning_wash = m.dark ? rgb(0x2D2415) : rgb(0xFEF6E7);
  p.warning_border = m.dark ? rgb(0x54411F) : rgb(0xF9DFA8);
  p.danger_wash = p.danger_soft;
  p.danger_border = D2D1::ColorF(p.danger.r, p.danger.g, p.danger.b, 0.35F);
  p.knob_white = rgb(0xFFFFFF);
  return p;
}

ThemePalette light_palette() {
  return build_theme_palette(resolve_oink_theme("light", false, "amber", "#F5B82E"));
}

ThemePalette dark_palette() {
  return build_theme_palette(resolve_oink_theme("dark", true, "amber", "#F5B82E"));
}

bool detect_windows_dark_theme() {
  HKEY key = nullptr;
  if (RegOpenKeyExW(
          HKEY_CURRENT_USER,
          L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
          0, KEY_READ, &key) != ERROR_SUCCESS) {
    return false;
  }
  DWORD value = 1;
  DWORD size = sizeof(value);
  const LONG rc = RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr,
                                   reinterpret_cast<LPBYTE>(&value), &size);
  RegCloseKey(key);
  return rc == ERROR_SUCCESS && value == 0;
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
  const int needed = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                         static_cast<int>(text.size()), nullptr,
                                         0, nullptr, nullptr);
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
  if (HANDLE h = GetClipboardData(CF_UNICODETEXT); h != nullptr) {
    if (const auto* ptr = static_cast<const wchar_t*>(GlobalLock(h));
        ptr != nullptr) {
      out = ptr;
      GlobalUnlock(h);
    }
  }
  CloseClipboard();
  return out;
}

void open_shell_target(const wchar_t* target) {
  if (target == nullptr || target[0] == L'\0') {
    return;
  }
  ShellExecuteW(nullptr, L"open", target, nullptr, nullptr, SW_SHOWNORMAL);
}

void open_shell_target_utf8(const std::string& target) {
  const std::wstring w = utf8_to_wide(target);
  if (!w.empty()) {
    open_shell_target(w.c_str());
  }
}

namespace {

std::filesystem::path exe_directory() {
  wchar_t exe_buf[MAX_PATH]{};
  const DWORD len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) {
    return {};
  }
  return std::filesystem::path(exe_buf).parent_path();
}

std::optional<std::filesystem::path> find_bundled_tool(
    std::initializer_list<const wchar_t*> rel_candidates) {
  const auto dir = exe_directory();
  if (dir.empty()) {
    return std::nullopt;
  }
  std::error_code ec;
  for (const wchar_t* rel : rel_candidates) {
    const auto p = dir / rel;
    if (std::filesystem::is_regular_file(p, ec)) {
      return p;
    }
  }
  return std::nullopt;
}

}  // namespace

bool has_bundled_parsec_vdd() {
  return find_bundled_tool({L"drivers\\parsec-vdd-0.45.0.0-setup.exe",
                            L"drivers\\parsec-vdd-setup.exe",
                            L"drivers\\parsec-vdd.exe",
                            L"parsec-vdd-setup.exe"})
      .has_value();
}

bool has_bundled_zadig() {
  return find_bundled_tool(
             {L"drivers\\zadig.exe", L"drivers\\zadig-2.9.exe", L"zadig.exe"})
      .has_value();
}

bool has_bundled_usbdk() {
  return deskmate::windows::has_bundled_usbdk_installer();
}

void launch_parsec_vdd_or_web() {
  if (const auto p = find_bundled_tool({L"drivers\\parsec-vdd-0.45.0.0-setup.exe",
                                        L"drivers\\parsec-vdd-setup.exe",
                                        L"drivers\\parsec-vdd.exe",
                                        L"parsec-vdd-setup.exe"});
      p.has_value()) {
    ShellExecuteW(nullptr, L"runas", p->c_str(), nullptr, nullptr,
                  SW_SHOWNORMAL);
    return;
  }
  open_shell_target(
      L"https://github.com/nomi-san/parsec-vdd/releases/latest");
}

void launch_zadig_or_web() {
  if (const auto p = find_bundled_tool(
          {L"drivers\\zadig.exe", L"drivers\\zadig-2.9.exe", L"zadig.exe"});
      p.has_value()) {
    ShellExecuteW(nullptr, L"runas", p->c_str(), nullptr, nullptr,
                  SW_SHOWNORMAL);
    return;
  }
  open_shell_target(L"https://zadig.akeo.ie/");
}

void launch_usbdk_web() {
  open_shell_target(L"https://github.com/daynix/UsbDk/releases/latest");
}

std::string format_bitrate_mbps(double mbps) {
  if (mbps <= 0.05) {
    return "0.0 Mbps";
  }
  char buf[32]{};
  std::snprintf(buf, sizeof(buf), "%.1f Mbps", mbps);
  return buf;
}

Tone tone_for_badge(const std::string& badge) {
  if (badge == "出错" || badge == "已拦截" || badge == "连接已断开") {
    return Tone::Danger;
  }
  if (badge == "待装虚拟屏" || badge == "待驱动" || badge == "协商中" ||
      badge == "待连接" || badge == "波动") {
    return Tone::Warning;
  }
  if (badge == "会话已建立" || badge == "数位板" || badge == "极佳" ||
      badge == "良好" || badge.find("运行中") != std::string::npos) {
    return Tone::Positive;
  }
  if (badge == "USB 已连接" || badge == "测试模式" ||
      badge.find("已连接") != std::string::npos) {
    return Tone::Accent;
  }
  return Tone::Neutral;
}

D2D1_COLOR_F tone_fg(const ThemePalette& p, Tone t) {
  switch (t) {
    case Tone::Accent:
      return p.accent_deep;
    case Tone::Positive:
      return p.success_text;
    case Tone::Warning:
      return p.warning;
    case Tone::Danger:
      return p.danger;
    case Tone::Neutral:
    default:
      return p.text_2;
  }
}

D2D1_COLOR_F tone_dot(const ThemePalette& p, Tone t) {
  switch (t) {
    case Tone::Accent:
      return p.accent;
    case Tone::Positive:
      return p.success;
    case Tone::Warning:
      return p.warning;
    case Tone::Danger:
      return p.danger;
    case Tone::Neutral:
    default:
      return p.text_3;
  }
}

D2D1_COLOR_F tone_bg(const ThemePalette& p, Tone t) {
  switch (t) {
    case Tone::Accent:
      return p.accent_soft;
    case Tone::Positive:
      return p.positive_wash;
    case Tone::Warning:
      return p.warning_wash;
    case Tone::Danger:
      return p.danger_soft;
    case Tone::Neutral:
    default:
      return p.well;
  }
}

D2D1_COLOR_F tone_border(const ThemePalette& p, Tone t) {
  switch (t) {
    case Tone::Accent:
      return p.accent_border;
    case Tone::Positive:
      return p.positive_border;
    case Tone::Warning:
      return p.warning_border;
    case Tone::Danger:
      return p.danger_border;
    case Tone::Neutral:
    default:
      return p.line;
  }
}

bool point_in_rect(float x, float y, const D2D1_RECT_F& r) {
  return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::optional<D2D1_RECT_F> intersect_rect(const D2D1_RECT_F& a,
                                          const D2D1_RECT_F& b) {
  const float l = std::max(a.left, b.left);
  const float t = std::max(a.top, b.top);
  const float r = std::min(a.right, b.right);
  const float bm = std::min(a.bottom, b.bottom);
  if (r <= l || bm <= t) {
    return std::nullopt;
  }
  return D2D1::RectF(l, t, r, bm);
}

bool StudioRenderer::init_factories() {
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                               d2d_factory_.GetAddressOf()))) {
    return false;
  }
  if (FAILED(DWriteCreateFactory(
          DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
          reinterpret_cast<IUnknown**>(dw_factory_.GetAddressOf())))) {
    return false;
  }
  const float dashes[] = {3.5F, 3.0F};
  D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
      D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
      D2D1_LINE_JOIN_MITER, 10.0F, D2D1_DASH_STYLE_CUSTOM, 0.0F);
  d2d_factory_->CreateStrokeStyle(props, dashes, 2,
                                  dashed_stroke_.GetAddressOf());
  const D2D1_STROKE_STYLE_PROPERTIES glyph_props = D2D1::StrokeStyleProperties(
      D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
      D2D1_LINE_JOIN_ROUND, 10.0F, D2D1_DASH_STYLE_SOLID, 0.0F);
  d2d_factory_->CreateStrokeStyle(glyph_props, nullptr, 0,
                                  glyph_stroke_.GetAddressOf());
  return true;
}

ComPtr<IDWriteTextFormat> StudioRenderer::make_format(float size, bool mono,
                                                      bool bold,
                                                      bool light) const {
  ComPtr<IDWriteTextFormat> fmt;
  const wchar_t* family = mono ? L"Cascadia Mono" : L"Microsoft YaHei UI";
  const DWRITE_FONT_WEIGHT weight = bold
                                        ? DWRITE_FONT_WEIGHT_SEMI_BOLD
                                        : (light ? DWRITE_FONT_WEIGHT_LIGHT
                                                 : DWRITE_FONT_WEIGHT_REGULAR);
  HRESULT hr = dw_factory_->CreateTextFormat(
      family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
      DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", fmt.GetAddressOf());
  if (FAILED(hr)) {
    dw_factory_->CreateTextFormat(
        mono ? L"Consolas" : L"Segoe UI", nullptr, weight,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN",
        fmt.GetAddressOf());
  }
  if (fmt != nullptr) {
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  }
  return fmt;
}

D2D1_SIZE_F StudioRenderer::measure(const std::string& text,
                                    IDWriteTextFormat* fmt, float max_w) const {
  return measure_wide(utf8_to_wide(text), fmt, max_w);
}

D2D1_SIZE_F StudioRenderer::measure_wide(const std::wstring& w,
                                         IDWriteTextFormat* fmt,
                                         float max_w) const {
  if (w.empty() || fmt == nullptr) {
    return D2D1::SizeF(0.0F, 0.0F);
  }
  ComPtr<IDWriteTextLayout> layout;
  if (FAILED(dw_factory_->CreateTextLayout(
          w.c_str(), static_cast<UINT32>(w.size()), fmt, max_w, 1000.0F,
          layout.GetAddressOf()))) {
    return D2D1::SizeF(0.0F, 0.0F);
  }
  DWRITE_TEXT_METRICS m{};
  layout->GetMetrics(&m);
  return D2D1::SizeF(m.widthIncludingTrailingWhitespace, m.height);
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
  rt->DrawRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush, width,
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
  ComPtr<IDWriteTextLayout> layout;
  const float max_w = std::max(1.0F, r.right - r.left);
  const float max_h = std::max(1.0F, r.bottom - r.top);
  if (FAILED(res->dw_factory_->CreateTextLayout(
          w.c_str(), static_cast<UINT32>(w.size()), fmt, max_w, max_h,
          layout.GetAddressOf()))) {
    return;
  }
  layout->SetTextAlignment(h_align);
  layout->SetParagraphAlignment(v_align);
  if (ellipsis) {
    ComPtr<IDWriteInlineObject> trim;
    if (SUCCEEDED(res->dw_factory_->CreateEllipsisTrimmingSign(
            fmt, trim.GetAddressOf()))) {
      DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
      layout->SetTrimming(&trimming, trim.Get());
    }
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  } else {
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
  }
  set_color(c);
  rt->DrawTextLayout(D2D1::Point2F(r.left, r.top), layout.Get(), brush,
                     D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void RenderTarget::add_hit(const D2D1_RECT_F& r, std::function<void()> fn,
                           std::function<void()> right_fn) const {
  if (hits == nullptr) {
    return;
  }
  if (hit_clip.has_value()) {
    const auto clipped = intersect_rect(r, *hit_clip);
    if (!clipped.has_value()) {
      return;
    }
    hits->push_back(HitRegion{*clipped, std::move(fn), std::move(right_fn)});
    return;
  }
  hits->push_back(HitRegion{r, std::move(fn), std::move(right_fn)});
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

// ---------- D2DTextInput (100% Direct2D, zero Win32 EDIT) ----------

void D2DTextInput::begin(const std::string& initial, bool select_all) {
  active = true;
  text = utf8_to_wide(initial);
  ime_comp.clear();
  caret = text.size();
  sel_anchor = select_all ? 0 : caret;
  caret_visible = true;
  scroll_x = 0.0F;
}

void D2DTextInput::set_text_silent(const std::string& value) {
  text = utf8_to_wide(value);
  ime_comp.clear();
  caret = std::min(caret, text.size());
  sel_anchor = caret;
}

std::string D2DTextInput::utf8_text() const {
  return wide_to_utf8(text);
}

void D2DTextInput::commit() {
  if (!active) {
    return;
  }
  active = false;
  ime_comp.clear();
  const std::string result = wide_to_utf8(text);
  if (on_commit) {
    on_commit(result);
  }
}

void D2DTextInput::cancel() {
  if (!active) {
    return;
  }
  active = false;
  ime_comp.clear();
  if (on_cancel) {
    on_cancel();
  }
}

bool D2DTextInput::has_selection() const {
  return caret != sel_anchor;
}

std::pair<std::size_t, std::size_t> D2DTextInput::selection_range() const {
  return {std::min(caret, sel_anchor), std::max(caret, sel_anchor)};
}

void D2DTextInput::delete_selection() {
  if (!has_selection()) {
    return;
  }
  const auto [s, e] = selection_range();
  text.erase(s, e - s);
  caret = s;
  sel_anchor = s;
}

void D2DTextInput::insert_text(const std::wstring& insertion) {
  std::wstring cleaned;
  cleaned.reserve(insertion.size());
  for (wchar_t ch : insertion) {
    if (ch >= 0x20 && ch != L'\r' && ch != L'\n' && ch != L'\t') {
      cleaned.push_back(ch);
    }
  }
  if (cleaned.empty() && !has_selection()) {
    return;
  }
  delete_selection();
  text.insert(caret, cleaned);
  caret += cleaned.size();
  sel_anchor = caret;
  caret_visible = true;
  if (on_change) {
    on_change(wide_to_utf8(text));
  }
}

float D2DTextInput::measure_prefix_w(const StudioRenderer& res,
                                     IDWriteTextFormat* fmt,
                                     std::size_t idx) const {
  if (idx == 0 || text.empty() || fmt == nullptr) {
    return 0.0F;
  }
  const std::size_t n = std::min(idx, text.size());
  return res.measure_wide(text.substr(0, n), fmt, 10000.0F).width;
}

std::size_t D2DTextInput::hit_test_index(const StudioRenderer& res,
                                         IDWriteTextFormat* fmt,
                                         float local_x) const {
  if (text.empty() || local_x <= 0.0F) {
    return 0;
  }
  std::size_t best = 0;
  float best_dist = local_x;
  for (std::size_t i = 1; i <= text.size(); ++i) {
    const float w = measure_prefix_w(res, fmt, i);
    const float d = std::fabs(w - local_x);
    if (d < best_dist) {
      best_dist = d;
      best = i;
    }
  }
  return best;
}

bool D2DTextInput::handle_click(float dip_x, const StudioRenderer& res,
                                IDWriteTextFormat* fmt) {
  if (!rect_valid) {
    return false;
  }
  const float pad_left = last_pad_left > 0.0F ? last_pad_left : 10.0F;
  const float local_x = dip_x - (rect.left + pad_left) + scroll_x;
  caret = hit_test_index(res, fmt, local_x);
  sel_anchor = caret;
  caret_visible = true;
  return true;
}

bool D2DTextInput::handle_keydown(HWND hwnd, WPARAM wp) {
  if (!active) {
    return false;
  }
  const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

  if (wp == VK_RETURN) {
    commit();
    return true;
  }
  if (wp == VK_ESCAPE) {
    cancel();
    return true;
  }
  if (ctrl) {
    if (wp == 'A') {
      sel_anchor = 0;
      caret = text.size();
      caret_visible = true;
      return true;
    }
    if (wp == 'C') {
      if (has_selection()) {
        const auto [s, e] = selection_range();
        copy_to_clipboard(hwnd, wide_to_utf8(text.substr(s, e - s)));
      }
      return true;
    }
    if (wp == 'X') {
      if (has_selection()) {
        const auto [s, e] = selection_range();
        copy_to_clipboard(hwnd, wide_to_utf8(text.substr(s, e - s)));
        delete_selection();
        if (on_change) {
          on_change(wide_to_utf8(text));
        }
      }
      return true;
    }
    if (wp == 'V') {
      insert_text(read_clipboard_text(hwnd));
      return true;
    }
  }

  switch (wp) {
    case VK_BACK:
      if (has_selection()) {
        delete_selection();
      } else if (caret > 0) {
        text.erase(caret - 1, 1);
        --caret;
        sel_anchor = caret;
      }
      caret_visible = true;
      if (on_change) {
        on_change(wide_to_utf8(text));
      }
      return true;
    case VK_DELETE:
      if (has_selection()) {
        delete_selection();
      } else if (caret < text.size()) {
        text.erase(caret, 1);
      }
      caret_visible = true;
      if (on_change) {
        on_change(wide_to_utf8(text));
      }
      return true;
    case VK_LEFT:
      if (!shift && has_selection()) {
        caret = selection_range().first;
        sel_anchor = caret;
      } else if (caret > 0) {
        --caret;
        if (!shift) {
          sel_anchor = caret;
        }
      }
      caret_visible = true;
      return true;
    case VK_RIGHT:
      if (!shift && has_selection()) {
        caret = selection_range().second;
        sel_anchor = caret;
      } else if (caret < text.size()) {
        ++caret;
        if (!shift) {
          sel_anchor = caret;
        }
      }
      caret_visible = true;
      return true;
    case VK_HOME:
      caret = 0;
      if (!shift) {
        sel_anchor = caret;
      }
      caret_visible = true;
      return true;
    case VK_END:
      caret = text.size();
      if (!shift) {
        sel_anchor = caret;
      }
      caret_visible = true;
      return true;
    default:
      return false;
  }
}

bool D2DTextInput::handle_char(WPARAM wp) {
  if (!active) {
    return false;
  }
  const wchar_t ch = static_cast<wchar_t>(wp);
  if (ch < 0x20 || ch == 0x7F) {
    return false;
  }
  std::wstring s(1, ch);
  insert_text(s);
  return true;
}

bool D2DTextInput::handle_ime_composition(HWND hwnd, LPARAM lp) {
  if (!active) {
    return false;
  }
  HIMC imc = ImmGetContext(hwnd);
  if (imc == nullptr) {
    return false;
  }
  bool handled = false;
  if ((lp & GCS_COMPSTR) != 0) {
    const LONG bytes = ImmGetCompositionStringW(imc, GCS_COMPSTR, nullptr, 0);
    if (bytes > 0) {
      std::wstring comp(static_cast<std::size_t>(bytes) / sizeof(wchar_t), L'\0');
      ImmGetCompositionStringW(imc, GCS_COMPSTR, comp.data(), static_cast<DWORD>(bytes));
      ime_comp = std::move(comp);
    } else {
      ime_comp.clear();
    }
    handled = true;
  }
  if ((lp & GCS_RESULTSTR) != 0) {
    const LONG bytes = ImmGetCompositionStringW(imc, GCS_RESULTSTR, nullptr, 0);
    ime_comp.clear();
    if (bytes > 0) {
      std::wstring result(static_cast<std::size_t>(bytes) / sizeof(wchar_t), L'\0');
      ImmGetCompositionStringW(imc, GCS_RESULTSTR, result.data(), static_cast<DWORD>(bytes));
      insert_text(result);
    }
    handled = true;
  }
  ImmReleaseContext(hwnd, imc);
  return handled;
}

void D2DTextInput::draw(const RenderTarget& t, const D2D1_RECT_F& box,
                        IDWriteTextFormat* fmt, const std::string& placeholder,
                        bool show_search_icon, bool show_clear_button,
                        bool capsule) {
  rect = box;
  rect_valid = true;
  clear_valid = false;

  const auto& th = *t.theme;
  const float radius = capsule ? (box.bottom - box.top) * 0.5F : 8.0F;
  t.fill_round(box, radius, active ? th.card : th.well);
  t.stroke_round(box, radius, active ? th.accent : th.line_2,
                 active ? 1.5F : 1.0F);

  float pad_left = 10.0F;
  if (show_search_icon) {
    draw_quiet_glyph(t, "search", box.left + 15.0F,
                     (box.top + box.bottom) * 0.5F, 13.0F, th.text_3);
    pad_left = 28.0F;
  }
  last_pad_left = pad_left;
  float pad_right = 10.0F;
  if (show_clear_button && !text.empty()) {
    const float btn_size = 18.0F;
    clear_rect = D2D1::RectF(box.right - 24.0F,
                             (box.top + box.bottom - btn_size) * 0.5F,
                             box.right - 6.0F,
                             (box.top + box.bottom + btn_size) * 0.5F);
    clear_valid = true;
    const bool hov = t.is_hovered(clear_rect);
    if (hov) {
      t.fill_round(clear_rect, 9.0F, th.hover);
    }
    draw_quiet_glyph(t, "window_close",
                     (clear_rect.left + clear_rect.right) * 0.5F,
                     (clear_rect.top + clear_rect.bottom) * 0.5F, 9.0F,
                     th.text_3);
    pad_right = 28.0F;
  }

  const D2D1_RECT_F inner = D2D1::RectF(box.left + pad_left, box.top + 2.0F,
                                        box.right - pad_right, box.bottom - 2.0F);
  const float inner_w = std::max(8.0F, inner.right - inner.left);

  // Build display string (with inline IME composition if present)
  std::wstring display_w = text;
  if (active && !ime_comp.empty()) {
    display_w.insert(caret, ime_comp);
  }

  const float caret_x_abs =
      t.res->measure_wide(display_w.substr(0, caret + (active ? ime_comp.size() : 0)),
                          fmt, 10000.0F)
          .width;
  if (active) {
    if (caret_x_abs - scroll_x > inner_w - 4.0F) {
      scroll_x = caret_x_abs - inner_w + 8.0F;
    } else if (caret_x_abs - scroll_x < 0.0F) {
      scroll_x = std::max(0.0F, caret_x_abs - 8.0F);
    }
  } else {
    scroll_x = 0.0F;
  }

  t.rt->PushAxisAlignedClip(inner, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

  if (display_w.empty()) {
    t.draw_text(placeholder, inner, fmt, th.text_3,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  } else {
    if (active && has_selection() && ime_comp.empty()) {
      const auto [s, e] = selection_range();
      const float sx = inner.left - scroll_x + measure_prefix_w(*t.res, fmt, s);
      const float ex = inner.left - scroll_x + measure_prefix_w(*t.res, fmt, e);
      t.fill_round(D2D1::RectF(sx, box.top + 5.0F, ex, box.bottom - 5.0F), 3.0F,
                   th.accent_soft);
    }
    const D2D1_RECT_F text_r = D2D1::RectF(inner.left - scroll_x, inner.top,
                                           inner.left - scroll_x + 4000.0F,
                                           inner.bottom);
    t.draw_text(wide_to_utf8(display_w), text_r, fmt, th.text,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
    if (active && !ime_comp.empty()) {
      const float comp_start =
          inner.left - scroll_x + measure_prefix_w(*t.res, fmt, caret);
      const float comp_end = inner.left - scroll_x + caret_x_abs;
      t.line(comp_start, box.bottom - 5.0F, comp_end, box.bottom - 5.0F,
             th.accent, 1.5F);
    }
  }

  if (active && caret_visible) {
    const float cx = inner.left - scroll_x + caret_x_abs;
    t.line(cx, box.top + 6.0F, cx, box.bottom - 6.0F, th.accent, 1.5F);
  }

  t.rt->PopAxisAlignedClip();
}

// ---------- QR Code Rendering ----------

void draw_qr_code(const RenderTarget& t, const QrCodeMatrix& qr,
                  const D2D1_RECT_F& rect) {
  if (qr.size <= 0 || qr.modules.empty()) {
    return;
  }
  // Crisp white container with 16px corner radius and 14px quiet-zone padding
  t.fill_round(rect, 16.0F, rgb(0xFFFFFF));
  t.stroke_round(rect, 16.0F, t.theme->line, 1.0F);

  const float avail = std::min(rect.right - rect.left, rect.bottom - rect.top);
  const float pad = 14.0F;
  const float qr_px = std::max(16.0F, avail - pad * 2.0F);
  const float cell = std::floor(qr_px / static_cast<float>(qr.size));
  const float actual = cell * static_cast<float>(qr.size);
  const float ox = std::floor(rect.left + (rect.right - rect.left - actual) * 0.5F);
  const float oy = std::floor(rect.top + (rect.bottom - rect.top - actual) * 0.5F);

  const auto prev_aa = t.rt->GetAntialiasMode();
  t.rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
  t.set_color(rgb(0x1B1C22));
  for (int y = 0; y < qr.size; ++y) {
    for (int x = 0; x < qr.size; ++x) {
      if (qr.at(x, y)) {
        const float px = ox + static_cast<float>(x) * cell;
        const float py = oy + static_cast<float>(y) * cell;
        t.rt->FillRectangle(D2D1::RectF(px, py, px + cell, py + cell), t.brush);
      }
    }
  }
  t.rt->SetAntialiasMode(prev_aa);
}

void draw_studio_background(const RenderTarget& t, float w, float h) {
  t.fill_rect(D2D1::RectF(0.0F, 0.0F, w, h), t.theme->surface);
}

void draw_oink_brand_logo(const RenderTarget& t, float x, float y, float size) {
  const auto& p = *t.theme;
  const D2D1_RECT_F back = D2D1::RectF(x + size * 0.08F, y + size * 0.16F,
                                       x + size * 0.64F, y + size * 0.60F);
  t.stroke_round(back, 2.2F, p.accent, 2.0F);

  const D2D1_RECT_F front = D2D1::RectF(x + size * 0.42F, y + size * 0.42F,
                                        x + size * 0.92F, y + size * 0.86F);
  t.fill_round(front, 2.2F, D2D1::ColorF(p.accent.r, p.accent.g, p.accent.b, 0.24F));
  t.stroke_round(front, 2.2F, p.accent, 2.0F);
}

void draw_dual_display_glyph(const RenderTarget& t, float x, float y,
                             float size, bool linked, bool streaming) {
  const auto& p = *t.theme;
  const D2D1_COLOR_F accent =
      streaming ? p.success : (linked ? p.accent : p.text_2);
  const float s = size / 24.0F;
  const D2D1_RECT_F main_r =
      D2D1::RectF(x + 2.0F * s, y + 4.0F * s, x + 15.0F * s, y + 14.5F * s);
  t.fill_round(main_r, 2.5F * s, p.well);
  t.stroke_round(main_r, 2.5F * s, p.text, 1.4F * s);

  const D2D1_RECT_F sub_r =
      D2D1::RectF(x + 11.5F * s, y + 9.0F * s, x + 22.0F * s, y + 19.5F * s);
  t.fill_round(sub_r, 2.5F * s, p.card);
  t.stroke_round(sub_r, 2.5F * s, accent, 1.5F * s);
  t.fill_circle(x + 16.75F * s, y + 14.25F * s, 1.8F * s, accent);
}

void draw_device_glyph(const RenderTarget& t, float x, float y, float size,
                       bool active, bool allowed) {
  const auto& p = *t.theme;
  const D2D1_COLOR_F stroke =
      !allowed ? p.danger : (active ? p.text : p.text_3);
  const float s = size / 20.0F;
  const D2D1_RECT_F body =
      D2D1::RectF(x + 2.5F * s, y + 4.0F * s, x + 17.5F * s, y + 16.0F * s);
  t.fill_round(body, 2.5F * s, active ? p.card : p.well);
  t.stroke_round(body, 2.5F * s, stroke, 1.3F * s);
}

float draw_status_badge(const RenderTarget& t, float x, float y,
                        const std::string& text, Tone tone,
                        IDWriteTextFormat* fmt) {
  const auto sz = t.res->measure(text, fmt);
  const float w = sz.width + 22.0F;
  const float h = 22.0F;
  const D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + h);
  t.fill_round(r, h * 0.5F, tone_bg(*t.theme, tone));
  t.fill_circle(x + 9.0F, y + h * 0.5F, 3.0F, tone_dot(*t.theme, tone));
  t.draw_text(text, D2D1::RectF(x + 15.0F, y, x + w - 6.0F, y + h), fmt,
              tone_fg(*t.theme, tone), DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  return w;
}

void draw_section_header(const RenderTarget& t, float x, float y, float width,
                         const std::string& title, IDWriteTextFormat* fmt) {
  t.draw_text(title, D2D1::RectF(x, y, x + width, y + 18.0F), fmt,
              t.theme->text_3, DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void draw_hairline_toggle(const RenderTarget& t, float x, float y, bool is_on,
                          std::function<void()> on_click) {
  const auto& p = *t.theme;
  const float w = 40.0F;
  const float h = 24.0F;
  const D2D1_RECT_F track = D2D1::RectF(x, y, x + w, y + h);
  t.fill_round(track, h * 0.5F, is_on ? p.accent : p.fill);
  if (!is_on) {
    t.stroke_round(track, h * 0.5F, p.line_2, 1.0F);
  }
  const float knob_r = 9.0F;
  const float knob_cx = is_on ? (x + w - 12.0F) : (x + 12.0F);
  t.fill_circle(knob_cx, y + h * 0.5F, knob_r, p.knob_white);
  t.add_hit(track, std::move(on_click));
}

float draw_primary_button(const RenderTarget& t, float x, float y,
                          const std::string& label, IDWriteTextFormat* fmt,
                          std::function<void()> on_click, float fixed_w) {
  const auto& p = *t.theme;
  const auto sz = t.res->measure(label, fmt);
  const float w = fixed_w > 0.0F ? fixed_w : std::max(72.0F, sz.width + 26.0F);
  const float h = 30.0F;
  const D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + h);
  const bool hov = t.is_hovered(r);
  const bool prs = t.is_pressed(r);
  const D2D1_COLOR_F bg = prs ? D2D1::ColorF(p.inv.r, p.inv.g, p.inv.b, 0.86F)
                              : (hov ? D2D1::ColorF(p.inv.r, p.inv.g, p.inv.b, 0.92F)
                                     : p.inv);
  t.fill_round(r, 10.0F, bg);
  t.draw_text(label, r, fmt, p.on_inv, DWRITE_TEXT_ALIGNMENT_CENTER,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  t.add_hit(r, std::move(on_click));
  return w;
}

float draw_secondary_button(const RenderTarget& t, float x, float y,
                            const std::string& label, IDWriteTextFormat* fmt,
                            std::function<void()> on_click, float fixed_w) {
  const auto& p = *t.theme;
  const auto sz = t.res->measure(label, fmt);
  const float w = fixed_w > 0.0F ? fixed_w : std::max(64.0F, sz.width + 24.0F);
  const float h = 30.0F;
  const D2D1_RECT_F r = D2D1::RectF(x, y, x + w, y + h);
  const bool hov = t.is_hovered(r);
  const bool prs = t.is_pressed(r);
  t.fill_round(r, 10.0F, (hov || prs) ? p.hover : p.card);
  t.stroke_round(r, 10.0F, p.line_2, 1.0F);
  t.draw_text(label, r, fmt, p.text, DWRITE_TEXT_ALIGNMENT_CENTER,
              DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  t.add_hit(r, std::move(on_click));
  return w;
}

void draw_segment_option(const RenderTarget& t, const D2D1_RECT_F& r,
                         const std::string& label, bool active,
                         IDWriteTextFormat* fmt,
                         std::function<void()> on_click) {
  const auto& p = *t.theme;
  const bool hov = t.is_hovered(r);
  if (active) {
    t.fill_round(r, 7.0F, p.card);
    t.stroke_round(r, 7.0F, p.line, 1.0F);
  } else if (hov) {
    t.fill_round(r, 7.0F, p.hover);
  }
  t.draw_text(label, r, fmt, active ? p.text : p.text_2,
              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
              true);
  t.add_hit(r, std::move(on_click));
}

HICON create_tray_hicon(bool connected, bool streaming, bool update_available) {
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

  void* bits = nullptr;
  HDC hdc = GetDC(nullptr);
  HBITMAP color_bmp = CreateDIBSection(
      hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr,
      0);
  HBITMAP mask_bmp = CreateBitmap(size, size, 1, 1, nullptr);
  ReleaseDC(nullptr, hdc);
  if (color_bmp == nullptr || bits == nullptr) {
    if (color_bmp != nullptr) DeleteObject(color_bmp);
    if (mask_bmp != nullptr) DeleteObject(mask_bmp);
    return LoadIconW(nullptr, IDI_APPLICATION);
  }

  auto* px = static_cast<std::uint32_t*>(bits);
  std::memset(px, 0, static_cast<std::size_t>(size * size * 4));

  const std::uint32_t main_col = 0xFF1B1C22u;
  const std::uint32_t accent_col =
      streaming ? 0xFF2FBF71u : (connected ? 0xFFF5B82Eu : 0xFF9698A2u);

  auto fill_box = [&](int x0, int y0, int x1, int y1, std::uint32_t col) {
    for (int y = std::max(0, y0); y < std::min(size, y1); ++y) {
      for (int x = std::max(0, x0); x < std::min(size, x1); ++x) {
        px[y * size + x] = col;
      }
    }
  };
  fill_box(3, 5, 21, 20, main_col);
  fill_box(5, 7, 19, 18, 0xFFFFFFFFu);
  fill_box(13, 12, 29, 27, accent_col);
  fill_box(15, 14, 27, 25, 0xFFFFFFFFu);
  fill_box(19, 18, 23, 22, accent_col);

  if (update_available) {
    // Subtle top-right Oink primary accent badge dot with crisp white halo
    const float cx = 25.0F;
    const float cy = 6.5F;
    const float outer_r = 6.0F;
    const float inner_r = 4.4F;
    for (int y = 0; y < size; ++y) {
      for (int x = 0; x < size; ++x) {
        const float dx = (static_cast<float>(x) + 0.5F) - cx;
        const float dy = (static_cast<float>(y) + 0.5F) - cy;
        const float d2 = dx * dx + dy * dy;
        if (d2 <= inner_r * inner_r) {
          px[y * size + x] = 0xFF2E7BFFu;
        } else if (d2 <= outer_r * outer_r) {
          px[y * size + x] = 0xFFFFFFFFu;
        }
      }
    }
  }

  ICONINFO ii{};
  ii.fIcon = TRUE;
  ii.hbmColor = color_bmp;
  ii.hbmMask = mask_bmp;
  HICON icon = CreateIconIndirect(&ii);
  DeleteObject(color_bmp);
  DeleteObject(mask_bmp);
  return icon != nullptr ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}

}  // namespace deskmate::windows::studio_ui

#endif
