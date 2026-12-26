#pragma once

#ifdef _WIN32

#include "deskmate/windows/host_controller.hpp"
#include "deskmate/windows/qr_encoder.hpp"
#include "deskmate/windows/resource_ids.h"
#include "deskmate/windows/studio_ui_model.hpp"

#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <imm.h>
#include <windows.h>
#include <windowsx.h>
#include <wtsapi32.h>
#include <dbt.h>
#include <wrl/client.h>
#include <shellapi.h>  // must follow windows.h

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <wchar.h>
#include <functional>
#include <initializer_list>
#include <memory>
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
constexpr UINT kMsgUpdateChanged = WM_APP + 102;
constexpr UINT_PTR kTimerRefreshId = 1;
constexpr UINT_PTR kTimerCopyResetId = 2;
constexpr UINT_PTR kTimerCaretId = 3;
constexpr UINT_PTR kTimerPowerResumeId = 4;
constexpr UINT_PTR kTimerCopySummaryResetId = 5;
constexpr UINT_PTR kTimerClipboardToastId = 6;
constexpr UINT_PTR kTimerPerfTickId = 7;
constexpr UINT_PTR kTimerLanCopyResetId = 8;

constexpr DWORD kDwmUseImmersiveDarkMode = 20;
constexpr DWORD kDwmWindowCornerPreference = 33;
constexpr DWORD kDwmCornerRound = 2;

constexpr float kHeaderHeight = 48.0F;
constexpr float kSidebarWidthExpanded = 226.0F;
constexpr float kSidebarWidthCollapsed = 62.0F;

constexpr GUID kUsbDeviceInterfaceGuid = {
    0xA5DCBF10,
    0x6530,
    0x11D2,
    {0x90, 0x1F, 0x00, 0xC0, 0x4F, 0xB9, 0x51, 0xED}};

enum class RootMode {
  Home = 0,
  Add = 1,
  Settings = 2,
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
  std::function<void()> right_action;
};

struct ThemePalette {
  bool dark{false};
  // Exact Oink palette tokens
  D2D1_COLOR_F surface{};
  D2D1_COLOR_F card{};
  D2D1_COLOR_F well{};
  D2D1_COLOR_F well_hi{};
  D2D1_COLOR_F fill{};
  D2D1_COLOR_F pop{};
  D2D1_COLOR_F hover{};
  D2D1_COLOR_F line{};
  D2D1_COLOR_F line_2{};
  D2D1_COLOR_F text{};
  D2D1_COLOR_F text_2{};
  D2D1_COLOR_F text_3{};
  D2D1_COLOR_F inv{};
  D2D1_COLOR_F on_inv{};
  D2D1_COLOR_F success{};
  D2D1_COLOR_F success_text{};
  D2D1_COLOR_F danger{};
  D2D1_COLOR_F danger_soft{};
  D2D1_COLOR_F accent{};
  D2D1_COLOR_F accent_deep{};
  D2D1_COLOR_F accent_soft{};
  D2D1_COLOR_F on_accent{};

  // Compatibility aliases
  D2D1_COLOR_F canvas{};
  D2D1_COLOR_F shell{};
  D2D1_COLOR_F seg_thumb{};
  D2D1_COLOR_F subtle{};
  D2D1_COLOR_F row_hover{};
  D2D1_COLOR_F hairline{};
  D2D1_COLOR_F soft_hairline{};
  D2D1_COLOR_F ink{};
  D2D1_COLOR_F ink_secondary{};
  D2D1_COLOR_F ink_muted{};
  D2D1_COLOR_F accent_pressed{};
  D2D1_COLOR_F accent_fg{};
  D2D1_COLOR_F accent_border{};
  D2D1_COLOR_F positive{};
  D2D1_COLOR_F positive_wash{};
  D2D1_COLOR_F positive_border{};
  D2D1_COLOR_F warning{};
  D2D1_COLOR_F warning_wash{};
  D2D1_COLOR_F warning_border{};
  D2D1_COLOR_F danger_wash{};
  D2D1_COLOR_F danger_border{};
  D2D1_COLOR_F knob_white{};
};

struct DeviceMenuState {
  std::string key;
  std::string device_id;
  std::string display_name;
  std::string channel_badge;
  deskmate::protocol::ClientPlatform platform{
      deskmate::protocol::ClientPlatform::Unknown};
  bool allowed{true};
  bool manual_connect_only{false};
  bool audio_routed{false};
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

struct PopupSegmentOption {
  std::string label;
  bool active{false};
  std::function<void()> on_click;
};

struct PopupMenuItem {
  enum class Kind {
    Header,
    Segmented,
    Action,
    Separator,
  };
  Kind kind{Kind::Action};
  std::string label;
  std::string badge_or_hint;
  bool checked{false};
  bool danger{false};
  bool close_on_click{true};
  std::vector<PopupSegmentOption> segments;
  std::function<void()> on_click;
  std::string icon_name;
  deskmate::protocol::ClientPlatform header_platform{
      deskmate::protocol::ClientPlatform::Unknown};
  bool header_active{false};
};

D2D1_COLOR_F rgb(std::uint32_t hex, float alpha = 1.0F);
D2D1_COLOR_F to_d2d(const OinkColor& c);
ThemePalette build_theme_palette(const OinkThemePalette& model);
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
  D2D1_SIZE_F measure_wide(const std::wstring& text, IDWriteTextFormat* fmt,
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
  void add_hit(const D2D1_RECT_F& r, std::function<void()> fn,
               std::function<void()> right_fn = {}) const;
  bool is_hovered(const D2D1_RECT_F& r) const;
  bool is_pressed(const D2D1_RECT_F& r) const;
};

// Unified 100% Direct2D text input component (zero Win32 EDIT controls).
// Supports caret blink, selection, Backspace/Delete/Arrow/Home/End,
// Ctrl+A/C/V/X, WM_IME_COMPOSITION, and click hit-testing.
class D2DTextInput {
 public:
  bool active{false};
  std::wstring text;
  std::wstring ime_comp;
  std::size_t caret{0};
  std::size_t sel_anchor{0};
  bool caret_visible{true};
  float scroll_x{0.0F};
  float last_pad_left{10.0F};
  D2D1_RECT_F rect{};
  bool rect_valid{false};
  D2D1_RECT_F clear_rect{};
  bool clear_valid{false};
  std::function<void(const std::string&)> on_commit;
  std::function<void(const std::string&)> on_change;
  std::function<void()> on_cancel;

  void begin(const std::string& initial, bool select_all = true);
  void set_text_silent(const std::string& value);
  std::string utf8_text() const;
  void commit();
  void cancel();
  bool has_selection() const;
  std::pair<std::size_t, std::size_t> selection_range() const;
  void delete_selection();
  void insert_text(const std::wstring& insertion);
  float measure_prefix_w(const StudioRenderer& res, IDWriteTextFormat* fmt,
                         std::size_t idx) const;
  std::size_t hit_test_index(const StudioRenderer& res, IDWriteTextFormat* fmt,
                             float local_x) const;
  bool handle_click(float dip_x, const StudioRenderer& res,
                    IDWriteTextFormat* fmt);
  bool handle_keydown(HWND hwnd, WPARAM wp);
  bool handle_char(WPARAM wp);
  bool handle_ime_composition(HWND hwnd, LPARAM lp);
  void draw(const RenderTarget& t, const D2D1_RECT_F& box,
            IDWriteTextFormat* fmt, const std::string& placeholder,
            bool show_search_icon = false, bool show_clear_button = false,
            bool capsule = false);
};

// 100% Direct2D borderless WS_POPUP menu window (replaces all Win32 HMENU).
class StudioPopupMenu {
 public:
  explicit StudioPopupMenu(StudioRenderer& renderer);
  ~StudioPopupMenu();

  bool show(HWND owner_hwnd, int screen_x, int screen_y, float width_dip,
            const ThemePalette& theme, std::vector<PopupMenuItem> items,
            IDWriteTextFormat* f_ui_11, IDWriteTextFormat* f_ui_11_b,
            IDWriteTextFormat* f_ui_12, IDWriteTextFormat* f_ui_12_b,
            IDWriteTextFormat* f_mono_10);
  void close();
  bool is_open() const { return hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE; }
  HWND hwnd() const { return hwnd_; }

 private:
  float compute_height_dip() const;
  bool ensure_rt();
  void paint();
  static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
  LRESULT handle_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

  StudioRenderer& res_;
  HWND hwnd_{nullptr};
  ComPtr<ID2D1HwndRenderTarget> rt_;
  ComPtr<ID2D1SolidColorBrush> brush_;
  ThemePalette theme_{};
  std::vector<PopupMenuItem> items_;
  std::vector<HitRegion> hits_;
  float width_dip_{256.0F};
  float mouse_x_{-1.0F};
  float mouse_y_{-1.0F};
  bool mouse_down_{false};
  IDWriteTextFormat* f_ui_11_{nullptr};
  IDWriteTextFormat* f_ui_11_b_{nullptr};
  IDWriteTextFormat* f_ui_12_{nullptr};
  IDWriteTextFormat* f_ui_12_b_{nullptr};
  IDWriteTextFormat* f_mono_10_{nullptr};
};

// Independent background Direct2D performance monitor window.
class StudioPerfWindow {
 public:
  StudioPerfWindow(HostController& controller, StudioRenderer& renderer);
  ~StudioPerfWindow();

  void toggle(HWND owner_hwnd, const ThemePalette& theme);
  void show(HWND owner_hwnd, const ThemePalette& theme);
  void hide();
  void update_theme(const ThemePalette& theme);
  void sync_preferences(bool pinned, bool compact, bool details_expanded);
  bool is_visible() const { return hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE; }
  void destroy();

 private:
  void init_fonts();
  bool ensure_rt();
  void resize_for_mode();
  void clamp_to_work_area();
  void apply_topmost();
  void sample_once();
  void paint();
  static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
  LRESULT handle_msg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

  HostController& controller_;
  StudioRenderer& res_;
  HWND hwnd_{nullptr};
  ComPtr<ID2D1HwndRenderTarget> rt_;
  ComPtr<ID2D1SolidColorBrush> brush_;
  ComPtr<IDWriteTextFormat> f_ui_9_, f_ui_10_, f_ui_11_, f_ui_11_b_, f_mono_9_, f_mono_10_, f_mono_11_b_, f_mono_16_b_;
  ThemePalette theme_{};
  PerfRingBuffer ring_;
  HostUiState state_;
  std::vector<HitRegion> hits_;
  bool pinned_{true};
  bool compact_{false};
  bool details_expanded_{false};
  std::uint64_t target_link_id_{0};
  float mouse_x_{-1.0F};
  float mouse_y_{-1.0F};
  bool mouse_down_{false};
  bool dragging_{false};
  POINT drag_offset_{};
};

void draw_studio_background(const RenderTarget& t, float w, float h);
void draw_oink_brand_logo(const RenderTarget& t, float x, float y, float size);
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
void draw_qr_code(const RenderTarget& t, const QrCodeMatrix& qr,
                  const D2D1_RECT_F& rect);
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
HICON create_tray_hicon(bool connected, bool streaming,
                        bool update_available = false);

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
  void open_update_settings();
  void toggle_tray_popover();
  void toggle_perf_window();
  void update_refresh_timer();
  void show_tray_context_menu();
  void show_touch_mode_menu(HWND anchor_hwnd, float dip_x, float dip_y);
  void show_multi_finger_menu(HWND anchor_hwnd, float dip_x, float dip_y);
  void show_device_context_menu(const DeviceMenuState& menu, float dip_x,
                                float dip_y);
  DeviceMenuState build_device_menu_state(const std::string& device_id,
                                          std::uint64_t link_id) const;
  void begin_rename(const std::string& id, const std::string& initial);
  void commit_rename();
  void cancel_rename();
  void deactivate_all_inputs(D2DTextInput* except = nullptr);
  D2DTextInput* active_text_input();
  void reset_caret_blink();
  void reset_topology_interaction();
  void copy_diagnostic();
  void handle_clipboard_update();
  void sync_clipboard_toast_state();
  void draw_clipboard_toast(const RenderTarget& t, float win_w, float win_h);
  void refresh_now();
  void request_quit();
  bool ensure_main_rt();
  bool ensure_pop_rt();
  void paint_main();

  // Custom 48px borderless Header
  void draw_custom_header(const RenderTarget& t, float win_w);

  // Left sidebar (3 modes: Home, Add, Settings) + pinned bottom toolbar
  float draw_home_sidebar(const RenderTarget& t, float x, float y, float w);
  float draw_add_sidebar(const RenderTarget& t, float x, float y, float w);
  float draw_settings_sidebar(const RenderTarget& t, float x, float y, float w);
  void draw_sidebar_footer(const RenderTarget& t, float x, float y, float w,
                           float h);
  float draw_inline_rename_row(const RenderTarget& t, float x, float y,
                               float w);

  // Right pane: Add LAN QR view
  float draw_add_qr_pane(const RenderTarget& t, float x, float y, float w,
                         float h);

  // Right pane: Home Oink topology well & callouts
  std::string topology_role_label(const TopologyDisplayItem& item) const;
  std::vector<std::uint32_t> selected_group_display_ids(
      const std::vector<TopologyDisplayItem>& items) const;
  float draw_topology_card(const RenderTarget& t, float x, float y, float w,
                           float h);
  float draw_home_canvas_pane(const RenderTarget& t, float x, float y, float w,
                              float h);

  // Right pane: 10-group continuous single-scroll Settings with ScrollSpy
  void scroll_to_settings_section(SettingsSectionId id);
  void update_settings_scrollspy();
  float draw_settings_detail_pane(const RenderTarget& t, float x, float y,
                                  float w);
  float draw_settings_general(const RenderTarget& t, float x, float y, float w);
  float draw_settings_appearance(const RenderTarget& t, float x, float y,
                                 float w);
  float draw_settings_connection(const RenderTarget& t, float x, float y,
                                 float w);
  float draw_settings_layout(const RenderTarget& t, float x, float y, float w);
  float draw_settings_display(const RenderTarget& t, float x, float y, float w);
  float draw_settings_touch(const RenderTarget& t, float x, float y, float w);
  float draw_settings_clipboard(const RenderTarget& t, float x, float y,
                                float w);
  float draw_settings_audio(const RenderTarget& t, float x, float y, float w);
  float draw_settings_diagnostics(const RenderTarget& t, float x, float y,
                                  float w);
  float draw_settings_system(const RenderTarget& t, float x, float y, float w);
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
  SettingsSectionId settings_section_{SettingsSectionId::General};
  bool sidebar_collapsed_{false};

  std::unique_ptr<StudioPopupMenu> popup_menu_;
  std::unique_ptr<StudioPerfWindow> perf_window_;

  HWND main_hwnd_{nullptr};
  HWND popover_hwnd_{nullptr};
  HICON app_icon_big_{nullptr};
  HICON app_icon_small_{nullptr};
  HICON tray_hicon_{nullptr};
  HDEVNOTIFY usb_notify_{nullptr};
  bool tray_added_{false};
  bool last_tray_linked_{false};
  bool last_tray_streaming_{false};
  bool last_tray_update_available_{false};
  std::string last_tray_update_version_;
  bool quitting_{false};
  bool copied_feedback_{false};
  bool copied_summary_feedback_{false};
  bool copied_lan_pin_feedback_{false};
  bool copied_lan_uri_feedback_{false};
  bool clipboard_listener_added_{false};
  std::uint64_t last_clipboard_toast_seq_{0};
  std::string active_clipboard_toast_text_;
  bool active_clipboard_toast_warning_{false};

  // Header interactive rects (excluded from HTCAPTION drag)
  std::vector<D2D1_RECT_F> header_interactive_rects_;

  // Unified Direct2D text inputs
  std::string renaming_device_id_;
  D2DTextInput rename_input_;
  D2DTextInput settings_search_input_;
  D2DTextInput custom_hex_input_;
  D2DTextInput mirror_input_;

  // Cached QR matrix for LAN Add view
  std::string cached_qr_uri_;
  QrCodeMatrix cached_qr_matrix_;

  // ScrollSpy offsets for the 10 continuous settings sections
  std::array<float, 10> settings_section_offsets_{};
  std::array<bool, 10> settings_section_visible_{};
  float settings_update_card_offset_{0.0F};
  float settings_detail_origin_y_{0.0F};
  bool pending_scroll_to_update_{false};

  ComPtr<ID2D1HwndRenderTarget> main_rt_;
  ComPtr<ID2D1SolidColorBrush> main_brush_;
  ComPtr<ID2D1HwndRenderTarget> pop_rt_;
  ComPtr<ID2D1SolidColorBrush> pop_brush_;

  ComPtr<IDWriteTextFormat> f_mono_9_, f_mono_10_, f_mono_11_, f_mono_11_b_,
      f_mono_20_, f_mono_24_b_;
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
  std::vector<D2D1_RECT_F> topo_overlay_rects_;
  D2D1_RECT_F topo_group_box_rect_{};
  bool topo_group_box_valid_{false};
  TopologyViewport topo_viewport_{};
  std::vector<TopologyDisplayItem> topo_base_items_;
  std::vector<std::pair<std::uint32_t, D2D1_RECT_F>> topo_tile_rects_;
  std::uint32_t topo_selected_display_id_{0};
  TopologyInteractionState topo_interaction_{};
  float topo_drag_press_x_{0.0F};
  float topo_drag_press_y_{0.0F};
};

}  // namespace deskmate::windows::studio_ui

#endif
