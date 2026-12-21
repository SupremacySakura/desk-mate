#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace deskmate::windows {

struct OinkColor {
  float r = 0.0f;
  float g = 0.0f;
  float b = 0.0f;
  float a = 1.0f;
};

struct OinkAccentPresetInfo {
  std::string id;
  std::string label_zh;
  std::string hex;
  OinkColor accent;
  OinkColor accent_deep;
  OinkColor accent_soft;
  OinkColor on_accent;
};

struct OinkAccentPalette {
  std::string preset_id = "amber";
  std::string hex = "#F5B82E";
  OinkColor accent;
  OinkColor accent_deep;
  OinkColor accent_soft;
  OinkColor on_accent;
};

struct OinkThemePalette {
  bool dark = false;
  OinkColor surface;
  OinkColor card;
  OinkColor well;
  OinkColor well_hi;
  OinkColor fill;
  OinkColor pop;
  OinkColor hover;
  OinkColor line;
  OinkColor line_2;
  OinkColor text;
  OinkColor text_2;
  OinkColor text_3;
  OinkColor inv;
  OinkColor on_inv;
  OinkColor success;
  OinkColor success_text;
  OinkColor danger;
  OinkColor danger_soft;
  OinkAccentPalette accent;
};

OinkColor oink_rgb(uint32_t rgb, float alpha = 1.0f);
std::string normalize_theme_mode(const std::string& mode);
std::string normalize_accent_preset(const std::string& preset);
bool parse_hex_rgb(const std::string& raw, uint32_t* out_rgb);
std::string normalize_hex_color(const std::string& raw, const std::string& fallback = "#F5B82E");
double relative_luminance(uint32_t rgb);
const std::vector<OinkAccentPresetInfo>& oink_accent_presets();
OinkAccentPalette resolve_oink_accent(const std::string& preset_id, const std::string& custom_hex);
OinkThemePalette resolve_oink_theme(
    const std::string& theme_mode,
    bool system_is_dark,
    const std::string& accent_preset,
    const std::string& custom_hex);

enum class PerfStabilityGrade {
  Offline = 0,
  Excellent = 1,
  Good = 2,
  Fluctuating = 3,
};

struct PerfSample {
  double fps = 0.0;
  double rtt_ms = 0.0;
  double mbps = 0.0;
  double loss_pct = 0.0;
  uint64_t fec_recovered = 0;
  uint64_t dropped_frames = 0;
  bool connected = false;
  bool streaming = false;
  std::string stream_key;
  uint32_t target_bitrate_kbps = 0;
  std::string fallback_reason{"none"};
  std::string transport_label{"未连接"};
  double capture_fps = 0.0;
  double encode_fps = 0.0;
  int target_refresh_hz = 0;
  std::string spec_summary;
  bool is_idle_static = false;
  bool has_active_anomaly = false;
  std::string anomaly_summary;
  uint64_t mft_congestion_win = 0;
  uint64_t idr_reject_win = 0;
  uint64_t unrecoverable_win = 0;
  uint64_t backlog_drop_win = 0;
};

enum class PerfWindowMode {
  Mini = 0,
  Standard = 1,
  Details = 2,
};

struct PerfSize {
  int width = 0;
  int height = 0;
};

struct PerfRect {
  int left = 0;
  int top = 0;
  int right = 0;
  int bottom = 0;
};

struct PerfPoint {
  int x = 0;
  int y = 0;
};

struct PerfStabilitySummary {
  PerfStabilityGrade grade = PerfStabilityGrade::Offline;
  std::string label_zh;
  std::string headline_zh;
};

PerfStabilitySummary evaluate_perf_stability(
    bool connected,
    double fps,
    double rtt_ms,
    double target_fps = 60.0,
    uint64_t dropped_delta = 0);

PerfStabilitySummary evaluate_perf_stability(
    const std::vector<PerfSample>& samples);

double decode_perf_refresh_hz(int raw_refresh_hz);

double compute_perf_fps_scale_max(double peak_fps, int target_refresh_hz);

PerfSize perf_window_pixel_size_for_dpi(PerfWindowMode mode, float dpi);

PerfRect resolve_perf_window_rect_on_dpi_change(
    PerfWindowMode mode,
    float new_dpi,
    const PerfRect& suggested_rect,
    const std::vector<PerfRect>& work_areas);

PerfRect resolve_perf_window_created_rect(
    PerfWindowMode mode,
    const PerfRect& created_rect,
    const PerfRect& monitor_work_area,
    unsigned int actual_window_dpi);

PerfPoint clamp_perf_window_origin(
    int x,
    int y,
    int width,
    int height,
    const std::vector<PerfRect>& work_areas);

std::string format_perf_rtt_tile(bool connected, bool is_lan, double rtt_ms);

std::string format_perf_anomaly_summary(
    uint64_t mft_congestion_win,
    uint64_t idr_reject_win,
    uint64_t unrecoverable_win,
    uint64_t backlog_drop_win,
    const std::string& fallback_reason,
    double rtt_ms = 0.0,
    double loss_pct = 0.0);

uint64_t cycle_perf_link_id(
    const std::vector<uint64_t>& link_ids,
    uint64_t current_link_id);

class PerfRingBuffer {
 public:
  static constexpr std::size_t kCapacity = 60;

  void push(const PerfSample& sample);
  void clear();
  std::size_t size() const { return count_; }
  constexpr std::size_t capacity() const { return kCapacity; }
  bool empty() const { return count_ == 0; }
  std::vector<PerfSample> samples() const;
  PerfSample latest() const;
  PerfStabilitySummary stability() const;
  double average_fps() const;
  double average_rtt_ms() const;
  double average_mbps() const;
  double min_fps() const;
  double max_fps() const;

 private:
  PerfSample ring_[kCapacity]{};
  std::size_t head_ = 0;
  std::size_t count_ = 0;
  std::string active_stream_key_;
};

enum class SettingsSectionId : int {
  General = 0,
  Appearance = 1,
  Connection = 2,
  Layout = 3,
  Display = 4,
  Touch = 5,
  Clipboard = 6,
  Audio = 7,
  Diagnostics = 8,
  System = 9,
};

struct SettingsSectionMeta {
  SettingsSectionId id = SettingsSectionId::General;
  std::string key;
  std::string title_zh;
  std::string icon_name;
  std::vector<std::string> keywords;
};

const std::vector<SettingsSectionMeta>& settings_sections();
std::vector<SettingsSectionId> filter_settings_sections(const std::string& query);

}  // namespace deskmate::windows
