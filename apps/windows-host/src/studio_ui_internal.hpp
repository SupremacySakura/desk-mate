#pragma once

#ifdef _WIN32

#include "deskmate/windows/host_controller.hpp"
#include "deskmate/windows/resource_ids.h"

#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <windows.h>
#include <windowsx.h>
#include <wtsapi32.h>
#include <dbt.h>
#include <wrl/client.h>
#include <shellapi.h>  // must follow windows.h

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <wchar.h>
#include <functional>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace deskmate::windows::studio_ui {

using Microsoft::WRL::ComPtr;

constexpr UINT kMsgTrayIcon = WM_APP + 101;
constexpr UINT_PTR kTimerRefreshId = 1;
constexpr UINT_PTR kTimerCopyResetId = 2;
constexpr UINT_PTR kTimerCaretId = 3;
constexpr UINT_PTR kTimerPowerResumeId = 4;
constexpr UINT_PTR kTimerCopySummaryResetId = 5;
constexpr UINT_PTR kTimerClipboardToastId = 6;
constexpr int kEditRenameId = 4001;

constexpr UINT kCmdTrayShow = 1001;
constexpr UINT kCmdTrayToggleService = 1002;
constexpr UINT kCmdTrayCopyStatus = 1003;
constexpr UINT kCmdTrayQuit = 1004;

constexpr UINT kCmdTouchModeBase = 2000;

constexpr DWORD kDwmUseImmersiveDarkMode = 20;
constexpr DWORD kDwmWindowCornerPreference = 33;
constexpr DWORD kDwmCornerRound = 2;

constexpr GUID kUsbDeviceInterfaceGuid = {
    0xA5DCBF10,
    0x6530,
    0x11D2,
    {0x90, 0x1F, 0x00, 0xC0, 0x4F, 0xB9, 0x51, 0xED}};

enum class RootMode {
  Home = 0,
  Settings = 1,
};

enum class SettingsSection {
  General = 0,
  Display = 1,
  Touch = 2,
  Audio = 3,
  SystemEnv = 4,
  Updates = 5,
  Diagnostics = 6,
};

enum class Tone {
  Neutral,
  Accent,
  Positive,
  Warning,
  Danger,
};

struct HitRegion {
  D2D1_RECT_F rect{};
  std::function<void()> action;
};

struct ThemePalette {
  bool dark{false};
  D2D1_COLOR_F canvas{};
  D2D1_COLOR_F shell{};
  D2D1_COLOR_F surface{};
  D2D1_COLOR_F seg_thumb{};
  D2D1_COLOR_F subtle{};
  D2D1_COLOR_F hover{};
  D2D1_COLOR_F row_hover{};
  D2D1_COLOR_F hairline{};
  D2D1_COLOR_F soft_hairline{};
  D2D1_COLOR_F ink{};
  D2D1_COLOR_F ink_secondary{};
  D2D1_COLOR_F ink_muted{};
  D2D1_COLOR_F accent{};
  D2D1_COLOR_F accent_pressed{};
  D2D1_COLOR_F accent_fg{};
  D2D1_COLOR_F accent_soft{};
  D2D1_COLOR_F accent_border{};
  D2D1_COLOR_F positive{};
  D2D1_COLOR_F positive_wash{};
  D2D1_COLOR_F positive_border{};
  D2D1_COLOR_F warning{};
  D2D1_COLOR_F warning_wash{};
  D2D1_COLOR_F warning_border{};
  D2D1_COLOR_F danger{};
  D2D1_COLOR_F danger_wash{};
  D2D1_COLOR_F danger_border{};
  D2D1_COLOR_F knob_white{};
};

struct DeviceMenuState {
  std::string key;
  std::string device_id;
  std::string display_name;
  bool allowed{true};
  bool manual_connect_only{false};
  std::optional<DisplayPosition> preferred_position;
  deskmate::protocol::WorkMode work_mode{
      deskmate::protocol::WorkMode::ExtendedDisplay};
  DisplayScalePreset scale_preset{DisplayScalePreset::Standard};
  int scale_percent{0};
  int current_dpi_scale_percent{100};
  std::vector<int> available_dpi_scale_percents;
  std::string mirror_source_device_name;
  deskmate::protocol::StreamQualityPreset quality_preset{
      deskmate::protocol::StreamQualityPreset::Standard};
  std::uint16_t max_bitrate_mbps{0};
  std::uint64_t active_link_id{0};
  bool can_reconnect{false};
  D2D1_RECT_F anchor_rect{};
};

D2D1_COLOR_F rgb(std::uint32_t hex, float alpha = 1.0F);
ThemePalette light_palette();
ThemePalette dark_palette();
bool detect_windows_dark_theme();
std::wstring utf8_to_wide(const std::string& text);
std::string wide_to_utf8(const std::wstring& text);
void copy_to_clipboard(HWND owner, const std::string& text);
std::wstring read_clipboard_text(HWND owner);
void open_shell_target(const wchar_t* target);
void open_shell_target_utf8(const std::string& target);
bool has_bundled_parsec_vdd();
bool has_bundled_zadig();
bool has_bundled_usbdk();
void launch_parsec_vdd_or_web();
void launch_zadig_or_web();
void launch_usbdk_web();
std::string format_bitrate_mbps(double mbps);
Tone tone_for_badge(const std::string& badge);
D2D1_COLOR_F tone_fg(const ThemePalette& p, Tone t);
D2D1_COLOR_F tone_dot(const ThemePalette& p, Tone t);
D2D1_COLOR_F tone_bg(const ThemePalette& p, Tone t);
D2D1_COLOR_F tone_border(const ThemePalette& p, Tone t);
bool point_in_rect(float x, float y, const D2D1_RECT_F& r);
std::optional<D2D1_RECT_F> intersect_rect(const D2D1_RECT_F& a,
                                          const D2D1_RECT_F& b);

class StudioRenderer {
 public:
  bool init_factories();

  ComPtr<ID2D1Factory> d2d_factory_;
  ComPtr<IDWriteFactory> dw_factory_;
  ComPtr<ID2D1StrokeStyle> dashed_stroke_;
  ComPtr<ID2D1StrokeStyle> glyph_stroke_;
  mutable std::unordered_map<std::string_view, ComPtr<ID2D1PathGeometry>>
      glyph_fill_geometries_;
  mutable std::unordered_map<std::string_view, ComPtr<ID2D1PathGeometry>>
      glyph_stroke_geometries_;

  ComPtr<IDWriteTextFormat> make_format(float size, bool mono = false,
                                        bool bold = false,
                                        bool light = false) const;

  D2D1_SIZE_F measure(const std::string& text, IDWriteTextFormat* fmt,
                      float max_w = 10000.0F) const;
};

struct RenderTarget {
  ID2D1HwndRenderTarget* rt{};
  ID2D1SolidColorBrush* brush{};
  StudioRenderer* res{};
  const ThemePalette* theme{};
  std::vector<HitRegion>* hits{};
  float mouse_x{-1.0F};
  float mouse_y{-1.0F};
  bool mouse_down{false};
  std::optional<D2D1_RECT_F> hit_clip{};

  void set_color(D2D1_COLOR_F c) const;
  void fill_rect(const D2D1_RECT_F& r, D2D1_COLOR_F c) const;
  void fill_round(const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c) const;
  void stroke_round(const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c,
                    float width = 1.0F, bool dashed = false) const;
  void fill_circle(float cx, float cy, float r, D2D1_COLOR_F c) const;
  void stroke_circle(float cx, float cy, float r, D2D1_COLOR_F c,
                     float width = 1.2F) const;
  void line(float x1, float y1, float x2, float y2, D2D1_COLOR_F c,
            float width = 1.0F, bool dashed = false) const;
  void draw_text(const std::string& text, const D2D1_RECT_F& r,
                 IDWriteTextFormat* fmt, D2D1_COLOR_F c,
                 DWRITE_TEXT_ALIGNMENT h_align = DWRITE_TEXT_ALIGNMENT_LEADING,
                 DWRITE_PARAGRAPH_ALIGNMENT v_align =
                     DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                 bool ellipsis = false) const;
  void add_hit(const D2D1_RECT_F& r, std::function<void()> fn) const;
  bool is_hovered(const D2D1_RECT_F& r) const;
  bool is_pressed(const D2D1_RECT_F& r) const;
};

void draw_studio_background(const RenderTarget& t, float w, float h);
void draw_dual_display_glyph(const RenderTarget& t, float x, float y,
                             float size, bool linked, bool streaming);
void draw_device_glyph(const RenderTarget& t, float x, float y, float size,
                       bool active, bool allowed);
void draw_platform_glyph(const RenderTarget& t, float x, float y, float size,
                         deskmate::protocol::ClientPlatform platform,
                         bool active, bool dimmed);
void draw_quiet_glyph(const RenderTarget& t, std::string_view name, float cx,
                      float cy, float size, D2D1_COLOR_F color,
                      float opacity = 1.0F);
float draw_status_badge(const RenderTarget& t, float x, float y,
                        const std::string& text, Tone tone,
                        IDWriteTextFormat* fmt);
void draw_section_header(const RenderTarget& t, float x, float y, float width,
                         const std::string& title, IDWriteTextFormat* fmt);
void draw_hairline_toggle(const RenderTarget& t, float x, float y, bool is_on,
                          std::function<void()> on_click);
float draw_primary_button(const RenderTarget& t, float x, float y,
                          const std::string& label, IDWriteTextFormat* fmt,
                          std::function<void()> on_click, float fixed_w = 0.0F);
float draw_secondary_button(const RenderTarget& t, float x, float y,
                            const std::string& label, IDWriteTextFormat* fmt,
                            std::function<void()> on_click,
                            float fixed_w = 0.0F);
void draw_segment_option(const RenderTarget& t, const D2D1_RECT_F& r,
                         const std::string& label, bool active,
                         IDWriteTextFormat* fmt,
                         std::function<void()> on_click);
HICON create_tray_hicon(bool connected, bool streaming);

class StudioWindowController {
 public:
  explicit StudioWindowController(HostController& controller)
      : controller_(controller) {}

  ~StudioWindowController() { cleanup(); }

  int run();

 private:
  void update_theme_from_system(bool apply_dwm);
  void init_fonts();
  float initial_dpi_scale() const;
  float dpi_scale(HWND hwnd) const;
  void cleanup();
  void install_tray_icon();
  void update_tray_icon();
  void remove_tray_icon();
  void show_main_window();
  void toggle_tray_popover();
  void update_refresh_timer();
  void show_tray_context_menu();
  void show_touch_mode_menu(HWND anchor_hwnd, float dip_x, float dip_y);
  void open_device_dropdown(const DeviceMenuState& menu);
  void close_device_dropdown();
  void begin_rename(const std::string& id, const std::string& initial);
  void commit_rename();
  void cancel_rename();
  void reset_topology_interaction();
  void reset_mirror_caret_blink();
  void begin_mirror_edit(const std::string& initial, bool select_all = true);
  void commit_mirror_edit();
  void cancel_mirror_edit();
  bool mirror_has_selection() const;
  std::pair<std::size_t, std::size_t> mirror_selection_range() const;
  void mirror_delete_selection();
  void mirror_insert_text(const std::wstring& text);
  float mirror_measure_prefix_w(std::size_t idx) const;
  std::size_t mirror_hit_test_index(float local_x) const;
  bool handle_mirror_keydown(WPARAM wp);
  bool handle_mirror_char(WPARAM wp);
  void copy_diagnostic();
  void handle_clipboard_update();
  void sync_clipboard_toast_state();
  void draw_clipboard_toast(const RenderTarget& t, float win_w, float win_h);
  void refresh_now();
  void request_quit();
  bool ensure_main_rt();
  bool ensure_pop_rt();
  void paint_main();

  // Left sidebar (Oink-style)
  float draw_home_sidebar(const RenderTarget& t, float x, float y, float w);
  float draw_settings_sidebar(const RenderTarget& t, float x, float y, float w);
  void draw_sidebar_footer(const RenderTarget& t, float x, float y, float w,
                           float h);
  float draw_inline_rename_row(const RenderTarget& t, float x, float y,
                               float w);
  void draw_device_dropdown_overlay(const RenderTarget& t, float win_w,
                                    float win_h);

  // Right pane: Home minimalist topology & callouts
  std::string topology_role_label(const TopologyDisplayItem& item) const;
  std::vector<std::uint32_t> selected_group_display_ids(
      const std::vector<TopologyDisplayItem>& items) const;
  float draw_topology_card(const RenderTarget& t, float x, float y, float w,
                           float h);
  float draw_home_canvas_pane(const RenderTarget& t, float x, float y, float w,
                              float h);

  // Right pane: Settings categorized detail
  float draw_settings_detail_pane(const RenderTarget& t, float x, float y,
                                  float w);
  float draw_settings_general(const RenderTarget& t, float x, float y, float w);
  float draw_settings_display(const RenderTarget& t, float x, float y, float w);
  float draw_settings_touch(const RenderTarget& t, float x, float y, float w);
  float draw_settings_audio(const RenderTarget& t, float x, float y, float w);
  float draw_settings_system(const RenderTarget& t, float x, float y, float w);
  float draw_settings_updates(const RenderTarget& t, float x, float y, float w);
  float draw_diagnostics_tab(const RenderTarget& t, float x, float y, float w);
  float draw_toggle_row(const RenderTarget& t, float x, float y, float w,
                        const std::string& title, const std::string& sub,
                        bool is_on, std::function<void()> on_toggle);
  void draw_position_segment_bar(const RenderTarget& t, float x, float y,
                                 float w, DisplayPosition current,
                                 std::function<void(DisplayPosition)> on_pick);

  float compute_popover_height() const;
  void paint_popover();

  static LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
                                        LPARAM lp);
  static LRESULT CALLBACK popover_wnd_proc(HWND hwnd, UINT msg, WPARAM wp,
                                           LPARAM lp);
  LRESULT handle_main_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
  LRESULT handle_popover_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

  HostController& controller_;
  StudioRenderer res_;
  ThemePalette theme_{};
  HostUiState state_;
  RootMode root_mode_{RootMode::Home};
  SettingsSection settings_section_{SettingsSection::General};

  HWND main_hwnd_{nullptr};
  HWND popover_hwnd_{nullptr};
  HWND rename_edit_{nullptr};
  HICON app_icon_big_{nullptr};
  HICON app_icon_small_{nullptr};
  HICON tray_hicon_{nullptr};
  HDEVNOTIFY usb_notify_{nullptr};
  bool tray_added_{false};
  bool last_tray_linked_{false};
  bool last_tray_streaming_{false};
  bool quitting_{false};
  bool copied_feedback_{false};
  bool copied_summary_feedback_{false};
  bool clipboard_listener_added_{false};
  std::uint64_t last_clipboard_toast_seq_{0};
  std::string active_clipboard_toast_text_;
  bool active_clipboard_toast_warning_{false};

  std::optional<DeviceMenuState> open_device_menu_;
  D2D1_RECT_F open_menu_panel_rect_{};

  std::string renaming_device_id_;
  D2D1_RECT_F rename_box_rect_{};
  bool rename_box_valid_{false};
  bool editing_mirror_{false};
  std::wstring mirror_draft_;
  std::size_t mirror_caret_{0};
  std::size_t mirror_sel_anchor_{0};
  bool mirror_caret_visible_{false};
  float mirror_scroll_x_{0.0F};
  D2D1_RECT_F mirror_box_rect_{};
  bool mirror_box_valid_{false};
  D2D1_RECT_F mirror_row_rect_{};
  D2D1_RECT_F mirror_clear_btn_rect_{};
  bool mirror_clear_btn_valid_{false};

  ComPtr<ID2D1HwndRenderTarget> main_rt_;
  ComPtr<ID2D1SolidColorBrush> main_brush_;
  ComPtr<ID2D1HwndRenderTarget> pop_rt_;
  ComPtr<ID2D1SolidColorBrush> pop_brush_;

  ComPtr<IDWriteTextFormat> f_mono_9_, f_mono_10_, f_mono_11_, f_mono_11_b_,
      f_mono_20_;
  ComPtr<IDWriteTextFormat> f_ui_10_, f_ui_10_b_, f_ui_11_, f_ui_11_b_,
      f_ui_12_, f_ui_12_b_, f_ui_14_b_, f_ui_20_l_;

  std::vector<HitRegion> main_hits_;
  std::vector<HitRegion> pop_hits_;
  float main_mouse_x_{-1.0F}, main_mouse_y_{-1.0F};
  bool main_mouse_down_{false};
  int main_hover_index_{-1};
  bool main_over_tile_{false};
  bool main_over_input_{false};
  float pop_mouse_x_{-1.0F}, pop_mouse_y_{-1.0F};
  bool pop_mouse_down_{false};
  int pop_hover_index_{-1};

  D2D1_RECT_F sidebar_viewport_rect_{};
  float sidebar_scroll_y_{0.0F};
  float sidebar_max_scroll_{0.0F};
  D2D1_RECT_F right_viewport_rect_{};
  float right_scroll_y_{0.0F};
  float right_max_scroll_{0.0F};

  // Topology selection & drag state (0 = local host, >0 = session link_id)
  std::uint64_t topo_selected_device_link_id_{0};
  D2D1_RECT_F topo_canvas_rect_{};
  D2D1_RECT_F topo_refresh_btn_rect_{};
  D2D1_RECT_F topo_group_box_rect_{};
  bool topo_group_box_valid_{false};
  TopologyViewport topo_viewport_{};
  std::vector<TopologyDisplayItem> topo_base_items_;
  std::vector<TopologyDisplayItem> topo_drag_start_;
  std::vector<TopologyDisplayItem> topo_preview_;
  std::vector<TopologyGuideLine> topo_guides_;
  std::vector<std::pair<std::uint32_t, D2D1_RECT_F>> topo_tile_rects_;
  std::uint32_t topo_selected_display_id_{0};
  std::uint32_t topo_drag_candidate_id_{0};
  std::vector<std::uint32_t> topo_drag_group_ids_;
  bool topo_dragging_{false};
  bool topo_dragging_group_{false};
  bool topo_swap_preview_{false};
  float topo_drag_press_x_{0.0F};
  float topo_drag_press_y_{0.0F};
};

}  // namespace deskmate::windows::studio_ui

#endif
