#include "deskmate/windows/studio_ui_model.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace deskmate::windows {

namespace {

double srgb_to_linear(double c) {
  if (c <= 0.04045) {
    return c / 12.92;
  }
  return std::pow((c + 0.055) / 1.055, 2.4);
}

std::string to_lower_ascii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return s;
}

std::string trim_copy(const std::string& input) {
  std::size_t start = 0;
  while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start])) != 0) {
    ++start;
  }
  std::size_t end = input.size();
  while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1])) != 0) {
    --end;
  }
  return input.substr(start, end - start);
}

OinkColor darken_color(uint32_t rgb, float factor) {
  const float r = std::clamp(static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f * factor, 0.0f, 1.0f);
  const float g = std::clamp(static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f * factor, 0.0f, 1.0f);
  const float b = std::clamp(static_cast<float>(rgb & 0xFFu) / 255.0f * factor, 0.0f, 1.0f);
  return OinkColor{r, g, b, 1.0f};
}

}  // namespace

OinkColor oink_rgb(uint32_t rgb, float alpha) {
  return OinkColor{
      static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
      static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
      static_cast<float>(rgb & 0xFFu) / 255.0f,
      alpha,
  };
}

std::string normalize_theme_mode(const std::string& mode) {
  const std::string lower = to_lower_ascii(trim_copy(mode));
  if (lower == "light" || lower == "dark" || lower == "system") {
    return lower;
  }
  return "system";
}

std::string normalize_accent_preset(const std::string& preset) {
  const std::string lower = to_lower_ascii(trim_copy(preset));
  if (lower == "amber" || lower == "pink" || lower == "blue" ||
      lower == "teal" || lower == "violet" || lower == "orange" ||
      lower == "custom") {
    return lower;
  }
  return "amber";
}

bool parse_hex_rgb(const std::string& raw, uint32_t* out_rgb) {
  if (out_rgb == nullptr) {
    return false;
  }
  std::string s = trim_copy(raw);
  if (!s.empty() && s.front() == '#') {
    s.erase(s.begin());
  }
  if (s.size() != 6) {
    return false;
  }
  uint32_t value = 0;
  for (char ch : s) {
    uint32_t digit = 0;
    if (ch >= '0' && ch <= '9') {
      digit = static_cast<uint32_t>(ch - '0');
    } else if (ch >= 'a' && ch <= 'f') {
      digit = static_cast<uint32_t>(10 + (ch - 'a'));
    } else if (ch >= 'A' && ch <= 'F') {
      digit = static_cast<uint32_t>(10 + (ch - 'A'));
    } else {
      return false;
    }
    value = (value << 4u) | digit;
  }
  *out_rgb = value;
  return true;
}

std::string normalize_hex_color(const std::string& raw, const std::string& fallback) {
  uint32_t rgb = 0;
  if (!parse_hex_rgb(raw, &rgb)) {
    if (!parse_hex_rgb(fallback, &rgb)) {
      return "#F5B82E";
    }
  }
  char buf[8]{};
  std::snprintf(buf, sizeof(buf), "#%06X", static_cast<unsigned int>(rgb & 0xFFFFFFu));
  return std::string(buf);
}

double relative_luminance(uint32_t rgb) {
  const double r = srgb_to_linear(static_cast<double>((rgb >> 16) & 0xFFu) / 255.0);
  const double g = srgb_to_linear(static_cast<double>((rgb >> 8) & 0xFFu) / 255.0);
  const double b = srgb_to_linear(static_cast<double>(rgb & 0xFFu) / 255.0);
  return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

const std::vector<OinkAccentPresetInfo>& oink_accent_presets() {
  static const std::vector<OinkAccentPresetInfo> kPresets = {
      {"amber", "琥珀黄", "#F5B82E", oink_rgb(0xF5B82E), oink_rgb(0xA66E06), oink_rgb(0xF5B82E, 0.22f), oink_rgb(0x1B1C22)},
      {"pink", "珊瑚粉", "#FF6B8E", oink_rgb(0xFF6B8E), oink_rgb(0xD42E62), oink_rgb(0xFF6B8E, 0.18f), oink_rgb(0xFFFFFF)},
      {"blue", "极光蓝", "#2E7BFF", oink_rgb(0x2E7BFF), oink_rgb(0x1D5FD1), oink_rgb(0x2E7BFF, 0.16f), oink_rgb(0xFFFFFF)},
      {"teal", "鸿蒙青", "#0D9488", oink_rgb(0x0D9488), oink_rgb(0x0F766E), oink_rgb(0x0D9488, 0.16f), oink_rgb(0xFFFFFF)},
      {"violet", "丁香紫", "#8B5CF6", oink_rgb(0x8B5CF6), oink_rgb(0x6D28D9), oink_rgb(0x8B5CF6, 0.18f), oink_rgb(0xFFFFFF)},
      {"orange", "活力橙", "#FF7A2F", oink_rgb(0xFF7A2F), oink_rgb(0xC2470A), oink_rgb(0xFF7A2F, 0.18f), oink_rgb(0xFFFFFF)},
  };
  return kPresets;
}

OinkAccentPalette resolve_oink_accent(const std::string& preset_id, const std::string& custom_hex) {
  const std::string norm_preset = normalize_accent_preset(preset_id);
  if (norm_preset != "custom") {
    for (const auto& preset : oink_accent_presets()) {
      if (preset.id == norm_preset) {
        return OinkAccentPalette{
            preset.id,
            preset.hex,
            preset.accent,
            preset.accent_deep,
            preset.accent_soft,
            preset.on_accent,
        };
      }
    }
  }
  const std::string hex = normalize_hex_color(custom_hex, "#F5B82E");
  uint32_t rgb = 0xF5B82Eu;
  (void)parse_hex_rgb(hex, &rgb);
  const double lum = relative_luminance(rgb);
  const OinkColor on_accent = lum > 0.44 ? oink_rgb(0x1B1C22) : oink_rgb(0xFFFFFF);
  return OinkAccentPalette{
      "custom",
      hex,
      oink_rgb(rgb, 1.0f),
      darken_color(rgb, 0.72f),
      oink_rgb(rgb, 0.18f),
      on_accent,
  };
}

OinkThemePalette resolve_oink_theme(
    const std::string& theme_mode,
    bool system_is_dark,
    const std::string& accent_preset,
    const std::string& custom_hex) {
  const std::string norm_mode = normalize_theme_mode(theme_mode);
  const bool dark = norm_mode == "dark" || (norm_mode == "system" && system_is_dark);

  OinkThemePalette palette{};
  palette.dark = dark;
  palette.accent = resolve_oink_accent(accent_preset, custom_hex);
  if (dark) {
    palette.accent.accent_deep = palette.accent.accent;
    palette.accent.accent_soft.a = (palette.accent.preset_id == "amber") ? 0.22f : 0.20f;
  }

  if (dark) {
    palette.surface = oink_rgb(0x1B1A18);
    palette.card = oink_rgb(0x242321);
    palette.well = oink_rgb(0x141312);
    palette.well_hi = oink_rgb(0x292725);
    palette.fill = oink_rgb(0x312F2C);
    palette.pop = oink_rgb(0x2A2927);
    palette.hover = oink_rgb(0xFFFFFF, 0.06f);
    palette.line = oink_rgb(0xFFFFFF, 0.075f);
    palette.line_2 = oink_rgb(0xFFFFFF, 0.15f);
    palette.text = oink_rgb(0xF4F4F6);
    palette.text_2 = oink_rgb(0xAEACA8);
    palette.text_3 = oink_rgb(0x7A7875);
    palette.inv = oink_rgb(0xEEEEF0);
    palette.on_inv = oink_rgb(0x1B1C22);
    palette.success = oink_rgb(0x5FD99A);
    palette.success_text = oink_rgb(0x5FD99A);
    palette.danger = oink_rgb(0xF04452);
    palette.danger_soft = oink_rgb(0x3D2225);
  } else {
    palette.surface = oink_rgb(0xFFFFFF);
    palette.card = oink_rgb(0xFFFFFF);
    palette.well = oink_rgb(0xEFEFF2);
    palette.well_hi = oink_rgb(0xF4F4F7);
    palette.fill = oink_rgb(0xE9E9EE);
    palette.pop = oink_rgb(0xFFFFFF);
    palette.hover = oink_rgb(0x1B1C22, 0.05f);
    palette.line = oink_rgb(0x1B1C22, 0.075f);
    palette.line_2 = oink_rgb(0x1B1C22, 0.14f);
    palette.text = oink_rgb(0x1B1C22);
    palette.text_2 = oink_rgb(0x5F606A);
    palette.text_3 = oink_rgb(0x9698A2);
    palette.inv = oink_rgb(0x1B1C22);
    palette.on_inv = oink_rgb(0xF4F4F6);
    palette.success = oink_rgb(0x2FBF71);
    palette.success_text = oink_rgb(0x17794D);
    palette.danger = oink_rgb(0xF04452);
    palette.danger_soft = oink_rgb(0xFDE5E7);
  }
  return palette;
}

PerfStabilitySummary evaluate_perf_stability(
    bool connected,
    double fps,
    double rtt_ms,
    double target_fps,
    uint64_t dropped_delta) {
  if (!connected) {
    return PerfStabilitySummary{
        PerfStabilityGrade::Offline,
        "离线",
        "当前暂无活跃副屏连接",
    };
  }
  const double safe_target = target_fps > 1.0 ? target_fps : 60.0;
  if (fps >= safe_target * 0.85 && rtt_ms <= 20.0 && dropped_delta <= 1) {
    return PerfStabilitySummary{
        PerfStabilityGrade::Excellent,
        "极佳",
        "连接稳定，画面流畅",
    };
  }
  if (fps >= safe_target * 0.60 && rtt_ms <= 45.0 && dropped_delta <= 5) {
    return PerfStabilitySummary{
        PerfStabilityGrade::Good,
        "良好",
        "画面整体平稳，轻微波动",
    };
  }
  return PerfStabilitySummary{
      PerfStabilityGrade::Fluctuating,
      "波动",
      "网络延迟或编码帧率出现波动",
  };
}

void PerfRingBuffer::push(const PerfSample& sample) {
  ring_[head_] = sample;
  head_ = (head_ + 1) % kCapacity;
  if (count_ < kCapacity) {
    ++count_;
  }
}

void PerfRingBuffer::clear() {
  head_ = 0;
  count_ = 0;
}

std::vector<PerfSample> PerfRingBuffer::samples() const {
  std::vector<PerfSample> out;
  out.reserve(count_);
  if (count_ == 0) {
    return out;
  }
  const std::size_t oldest = (head_ + kCapacity - count_) % kCapacity;
  for (std::size_t i = 0; i < count_; ++i) {
    out.push_back(ring_[(oldest + i) % kCapacity]);
  }
  return out;
}

PerfSample PerfRingBuffer::latest() const {
  if (count_ == 0) {
    return PerfSample{};
  }
  const std::size_t idx = (head_ + kCapacity - 1) % kCapacity;
  return ring_[idx];
}

double PerfRingBuffer::average_fps() const {
  if (count_ == 0) {
    return 0.0;
  }
  double sum = 0.0;
  const std::size_t oldest = (head_ + kCapacity - count_) % kCapacity;
  for (std::size_t i = 0; i < count_; ++i) {
    sum += ring_[(oldest + i) % kCapacity].fps;
  }
  return sum / static_cast<double>(count_);
}

double PerfRingBuffer::average_rtt_ms() const {
  if (count_ == 0) {
    return 0.0;
  }
  double sum = 0.0;
  const std::size_t oldest = (head_ + kCapacity - count_) % kCapacity;
  for (std::size_t i = 0; i < count_; ++i) {
    sum += ring_[(oldest + i) % kCapacity].rtt_ms;
  }
  return sum / static_cast<double>(count_);
}

double PerfRingBuffer::average_mbps() const {
  if (count_ == 0) {
    return 0.0;
  }
  double sum = 0.0;
  const std::size_t oldest = (head_ + kCapacity - count_) % kCapacity;
  for (std::size_t i = 0; i < count_; ++i) {
    sum += ring_[(oldest + i) % kCapacity].mbps;
  }
  return sum / static_cast<double>(count_);
}

double PerfRingBuffer::min_fps() const {
  if (count_ == 0) {
    return 0.0;
  }
  const std::size_t oldest = (head_ + kCapacity - count_) % kCapacity;
  double v = ring_[oldest].fps;
  for (std::size_t i = 1; i < count_; ++i) {
    v = std::min(v, ring_[(oldest + i) % kCapacity].fps);
  }
  return v;
}

double PerfRingBuffer::max_fps() const {
  if (count_ == 0) {
    return 0.0;
  }
  const std::size_t oldest = (head_ + kCapacity - count_) % kCapacity;
  double v = ring_[oldest].fps;
  for (std::size_t i = 1; i < count_; ++i) {
    v = std::max(v, ring_[(oldest + i) % kCapacity].fps);
  }
  return v;
}

const std::vector<SettingsSectionMeta>& settings_sections() {
  static const std::vector<SettingsSectionMeta> kSections = {
      {SettingsSectionId::General, "general", "通用", "gear", {"启动", "自启", "托盘", "服务", "自动", "开机"}},
      {SettingsSectionId::Appearance, "appearance", "外观", "palette", {"主题", "深色", "浅色", "配色", "颜色", "动效", "琥珀", "自定义"}},
      {SettingsSectionId::Connection, "connection", "连接", "wifi", {"局域网", "usb", "无线", "配对", "端口", "热点", "lan"}},
      {SettingsSectionId::Layout, "layout", "布局", "layout", {"窗口", "归位", "拓扑", "扩展", "镜像", "副屏"}},
      {SettingsSectionId::Display, "display", "显示", "screen", {"帧率", "fps", "画质", "码率", "编码", "清晰", "流畅", "文字", "缩放"}},
      {SettingsSectionId::Touch, "touch", "触控", "hand", {"手势", "触控板", "点击", "鼠标", "笔", "滚轮"}},
      {SettingsSectionId::Clipboard, "clipboard", "剪贴板", "clip", {"复制", "粘贴", "同步", "双向"}},
      {SettingsSectionId::Audio, "audio", "音频", "audio", {"声音", "扬声器", "麦克风", "麦", "静音", "外放"}},
      {SettingsSectionId::Diagnostics, "diagnostics", "诊断", "pulse", {"性能", "监测", "延迟", "rtt", "丢包", "fec", "日志", "复制"}},
      {SettingsSectionId::System, "system", "系统", "info", {"驱动", "uipi", "管理员", "更新", "版本", "镜像源", "关于"}},
  };
  return kSections;
}

std::vector<SettingsSectionId> filter_settings_sections(const std::string& query) {
  const std::string needle = to_lower_ascii(trim_copy(query));
  std::vector<SettingsSectionId> matched;
  const auto& all = settings_sections();
  if (needle.empty()) {
    matched.reserve(all.size());
    for (const auto& sec : all) {
      matched.push_back(sec.id);
    }
    return matched;
  }
  for (const auto& sec : all) {
    bool hit = to_lower_ascii(sec.key).find(needle) != std::string::npos ||
               to_lower_ascii(sec.title_zh).find(needle) != std::string::npos;
    if (!hit) {
      for (const auto& kw : sec.keywords) {
        if (to_lower_ascii(kw).find(needle) != std::string::npos) {
          hit = true;
          break;
        }
      }
    }
    if (hit) {
      matched.push_back(sec.id);
    }
  }
  return matched;
}

}  // namespace deskmate::windows
