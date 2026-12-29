use crate::add_device_pane::render_add_device_canvas;
use crate::context_menu::{estimate_context_menu_height, render_device_context_menu};
use crate::settings_pane::render_settings_pane;
use crate::sidebar::{commit_device_rename, render_sidebar};
use crate::text_input::StudioTextInput;
use crate::topology_canvas::{render_topology_stage, DragSession, TopologyCallbacks, GHOST_DISPLAY_ID};
use crate::row_kit::{mono_txt_style, txt_plain_style, txt_style};
use deskmate_app::{
    search_settings_items, AppState, DiagnosticsRefreshTracker, DisplayPosition,
    FocusReleaseReason, NavMode, OverlayDismissed, SettingsSection, TopologyState,
    CMD_DIAGNOSTICS_REFRESH,
};
use deskmate_ui_kit::{
    flat_action_button, glyph, oink_brand_logo, primary_button,
    secondary_button, sidebar_toggle_icon, Palette, Radii, Tone,
};
use gpui::{
    actions, div, ease_out_quint, point, prelude::*, px, rgb, svg, white, Animation,
    AnimationExt, App, Bounds, Context, Entity, FocusHandle, Focusable, FontWeight, KeyBinding,
    MouseButton, Pixels, Point, ScrollHandle, SharedString, Window, WindowControlArea,
};
use std::cell::{Cell, RefCell};
use std::rc::Rc;
use std::time::{Duration, Instant};

actions!(
    studio_main_window,
    [DismissOverlay, FocusNext, FocusPrev, FocusSearch]
);

/// Registers keyboard navigation and overlay dismissal shortcuts for `StudioMainWindow`.
pub fn bind_main_window_keys(cx: &mut App) {
    cx.bind_keys([
        KeyBinding::new("escape", DismissOverlay, Some("StudioMainWindow")),
        KeyBinding::new("tab", FocusNext, Some("StudioMainWindow")),
        KeyBinding::new("shift-tab", FocusPrev, Some("StudioMainWindow")),
        #[cfg(target_os = "macos")]
        KeyBinding::new("cmd-f", FocusSearch, Some("StudioMainWindow")),
        #[cfg(not(target_os = "macos"))]
        KeyBinding::new("ctrl-f", FocusSearch, Some("StudioMainWindow")),
    ]);
}

pub type WindowActionCallback = Rc<dyn Fn(&mut Window, &mut App)>;
pub type BackendCommandCallback = Rc<dyn Fn(&str, &str) -> bool>;
pub type ApplyLayoutCallback = Rc<dyn Fn(&deskmate_app::TopologyState)>;

pub struct MainWindowCallbacks {
    pub on_toggle_perf_panel: WindowActionCallback,
    pub on_hide_to_tray: WindowActionCallback,
    pub on_exec_command: BackendCommandCallback,
    pub on_apply_layout: ApplyLayoutCallback,
}

/// 1:1 `HostWindow` from `apps/macos-host/Sources/HostWindow.swift`:
/// - `44px` fused top bar with `72px` macOS traffic-light safe area
/// - 3-state left sidebar (`226px` expanded / `62px` collapsed) + fixed footer
/// - Full Oink `well` stage right pane (`.devices` topology, `.add` QR card, `.settings` 10-section detail)
pub struct StudioMainWindow {
    state: Entity<AppState>,
    focus_handle: FocusHandle,
    context_menu_focus_handle: FocusHandle,
    search_input: Entity<StudioTextInput>,
    hex_input: Entity<StudioTextInput>,
    rename_input: Entity<StudioTextInput>,
    callbacks: MainWindowCallbacks,
    drag_state: Option<DragSession>,
    canvas_bounds: Rc<RefCell<Option<Bounds<Pixels>>>>,
    ctx_menu_pos: Rc<RefCell<Option<Point<Pixels>>>>,
    settings_scroll_handle: ScrollHandle,
    scroll_spy_suppress_until: Option<Instant>,
    scroll_spy_scheduled: bool,
    toast_timer_message: Option<String>,
    toast_timer_generation: u64,
    diagnostics_refresh: DiagnosticsRefreshTracker,
    last_renaming_id: Option<String>,
    last_context_menu_open: bool,
    lan_trust_persist_failed: Rc<Cell<bool>>,
}

impl Focusable for StudioMainWindow {
    fn focus_handle(&self, _: &App) -> FocusHandle {
        self.focus_handle.clone()
    }
}

impl StudioMainWindow {
    pub fn new(
        state: Entity<AppState>,
        callbacks: MainWindowCallbacks,
        window: &mut Window,
        cx: &mut Context<Self>,
    ) -> Self {
        let focus_handle = cx.focus_handle().tab_stop(false);
        let context_menu_focus_handle = cx.focus_handle().tab_stop(false);
        let (palette, initial_hex) = {
            let s = state.read(cx);
            (
                Palette::resolve(s.is_dark(), s.accent_preset, s.active_accent_hex()),
                s.custom_hex_draft.clone(),
            )
        };

        let search_input = cx.new(|cx| {
            let mut input = StudioTextInput::new("", "搜索设置", cx)
                .with_borderless(true)
                .with_compact(true);
            input.set_palette(palette);
            input
        });
        let hex_input = cx.new(|cx| {
            let mut input = StudioTextInput::new(initial_hex, "#F5B82E", cx).with_compact(true);
            input.set_palette(palette);
            input
        });
        let rename_input = cx.new(|cx| {
            let mut input = StudioTextInput::new("", "输入设备名称", cx).with_compact(true);
            input.set_palette(palette);
            input
        });

        // Anchor keyboard focus on the root view so Escape/Tab/Cmd+F work before any click.
        focus_handle.focus(window, cx);

        // Wire Enter-to-submit on search, rename, and custom hex inputs (IME-safe).
        // Use a weak view handle so `StudioMainWindow -> search_input -> on_submit`
        // cannot form a strong reference cycle when the window closes to tray.
        let view_for_search_submit = cx.weak_entity();
        search_input.update(cx, |input, _| {
            input.set_on_submit(move |raw, _w, cx| {
                let query = raw.trim();
                if query.is_empty() {
                    return;
                }
                if let Some(first) = search_settings_items(query).first() {
                    let section = first.section;
                    let item_id = first.id;
                    let _ = view_for_search_submit.update(cx, |this, cx| {
                        this.jump_to_settings_item(section, Some(item_id), cx);
                    });
                }
            });
        });

        let st_for_hex_submit = state.clone();
        hex_input.update(cx, |input, _| {
            input.set_on_submit(move |raw, _w, cx| {
                st_for_hex_submit.update(cx, |s, cx| {
                    if !s.set_custom_accent_hex(raw) {
                        s.toast_message = Some("请输入有效的 #RRGGBB 色值".to_string());
                    }
                    cx.notify();
                });
            });
        });

        // Do not capture `rename_input` strongly here: capturing it creates a
        // self-cycle (`rename_input -> on_submit -> rename_input`) and is
        // redundant because `commit_device_rename` clears `renaming_device_id`,
        // which causes the `state` observer below to reset `rename_input`.
        let st_for_rename_submit = state.clone();
        let cmd_for_rename_submit = Rc::clone(&callbacks.on_exec_command);
        let root_focus_after_rename = focus_handle.clone();
        rename_input.update(cx, |input, _| {
            input.set_on_submit(move |raw, window, cx| {
                let target_id = st_for_rename_submit.read(cx).renaming_device_id.clone();
                if let Some(dev_id) = target_id {
                    commit_device_rename(
                        &st_for_rename_submit,
                        &dev_id,
                        raw,
                        &cmd_for_rename_submit,
                        cx,
                    );
                    root_focus_after_rename.focus(window, cx);
                }
            });
        });

        // Follow system light/dark appearance automatically.
        let state_for_appearance = state.clone();
        cx.observe_window_appearance(window, move |_this, window, cx| {
            let sys_dark = matches!(
                window.appearance(),
                gpui::WindowAppearance::Dark | gpui::WindowAppearance::VibrantDark
            );
            state_for_appearance.update(cx, |s, cx| {
                s.system_is_dark = sys_dark;
                cx.notify();
            });
        })
        .detach();

        cx.observe(&state, |this, state, cx| {
            let (p, rename_target, rename_draft) = {
                let s = state.read(cx);
                (
                    Palette::resolve(s.is_dark(), s.accent_preset, s.active_accent_hex()),
                    s.renaming_device_id.clone(),
                    s.rename_draft.clone(),
                )
            };
            this.search_input.update(cx, |i, cx| {
                i.set_palette(p);
                cx.notify();
            });
            this.hex_input.update(cx, |i, cx| {
                i.set_palette(p);
                cx.notify();
            });
            this.rename_input.update(cx, |i, cx| {
                i.set_palette(p);
                if rename_target.is_some() && i.content().is_empty() && !rename_draft.is_empty() {
                    i.set_content(rename_draft, cx);
                } else if rename_target.is_none() && !i.content().is_empty() {
                    i.set_content("", cx);
                }
                cx.notify();
            });
            this.maybe_trigger_diagnostics_refresh(cx);
            this.sync_toast_dismissal(cx);
            cx.notify();
        })
        .detach();

        // Real-time Chinese IME search filtering in Settings sidebar; reset scroll to top on query change.
        let scroll_for_search = ScrollHandle::new();
        let scroll_search_cb = scroll_for_search.clone();
        cx.observe(&search_input, move |this, input, cx| {
            let query = input.read(cx).content().to_string();
            let changed = this.state.update(cx, |s, cx| {
                if s.settings_search_query != query {
                    s.settings_search_query = query;
                    cx.notify();
                    true
                } else {
                    false
                }
            });
            if changed {
                scroll_search_cb.set_offset(point(px(0.0), px(0.0)));
            }
        })
        .detach();

        let mut diagnostics_refresh = DiagnosticsRefreshTracker::new();
        {
            let s = state.read(cx);
            if diagnostics_refresh.observe(s.nav_mode, s.settings_section) {
                (callbacks.on_exec_command)(CMD_DIAGNOSTICS_REFRESH, "{}");
            }
        }

        Self {
            state,
            focus_handle,
            context_menu_focus_handle,
            search_input,
            hex_input,
            rename_input,
            callbacks,
            drag_state: None,
            canvas_bounds: Rc::new(RefCell::new(None)),
            ctx_menu_pos: Rc::new(RefCell::new(None)),
            settings_scroll_handle: scroll_for_search,
            scroll_spy_suppress_until: None,
            scroll_spy_scheduled: false,
            toast_timer_message: None,
            toast_timer_generation: 0,
            diagnostics_refresh,
            last_renaming_id: None,
            last_context_menu_open: false,
            lan_trust_persist_failed: Rc::new(Cell::new(false)),
        }
    }

    /// Emits `"diagnostics.refresh"` once per transition into Settings -> SystemDiagnostics.
    fn maybe_trigger_diagnostics_refresh(&mut self, cx: &App) {
        let (nav_mode, section) = {
            let s = self.state.read(cx);
            (s.nav_mode, s.settings_section)
        };
        if self.diagnostics_refresh.observe(nav_mode, section) {
            (self.callbacks.on_exec_command)(CMD_DIAGNOSTICS_REFRESH, "{}");
        }
    }

    /// Handles `Escape` with zero animation, clearing only the highest-priority open overlay
    /// and restoring keyboard focus to the root view when an interactive overlay closes.
    pub fn handle_escape(&mut self, window: &mut Window, cx: &mut Context<Self>) -> OverlayDismissed {
        let outcome = self.state.update(cx, |s, cx| {
            let dismissed = s.handle_escape();
            if dismissed != OverlayDismissed::None {
                cx.notify();
            }
            dismissed
        });

        match outcome {
            OverlayDismissed::InlineRename => {
                self.rename_input.update(cx, |i, cx| i.set_content("", cx));
            }
            OverlayDismissed::SettingsSearch => {
                self.search_input.update(cx, |i, cx| i.set_content("", cx));
            }
            OverlayDismissed::UipiPrompt => {
                if let Some(cmd) = outcome.host_command() {
                    (self.callbacks.on_exec_command)(cmd, "{}");
                }
            }
            OverlayDismissed::None if self.hex_input.focus_handle(cx).is_focused(window) => {
                self.focus_handle.focus(window, cx);
            }
            _ => {}
        }

        if outcome.should_restore_focus() {
            self.focus_handle.focus(window, cx);
        }
        outcome
    }

    fn on_dismiss_overlay(
        &mut self,
        _: &DismissOverlay,
        window: &mut Window,
        cx: &mut Context<Self>,
    ) {
        let _ = self.handle_escape(window, cx);
    }

    fn on_focus_next(&mut self, _: &FocusNext, window: &mut Window, cx: &mut Context<Self>) {
        window.focus_next(cx);
    }

    fn on_focus_prev(&mut self, _: &FocusPrev, window: &mut Window, cx: &mut Context<Self>) {
        window.focus_prev(cx);
    }

    fn on_focus_search(&mut self, _: &FocusSearch, window: &mut Window, cx: &mut Context<Self>) {
        let in_settings = self.state.read(cx).nav_mode == NavMode::Settings;
        if !in_settings {
            self.state.update(cx, |s, cx| {
                s.open_settings_from_origin(None, None);
                cx.notify();
            });
            self.maybe_trigger_diagnostics_refresh(cx);
        }
        let handle = self.search_input.focus_handle(cx);
        handle.focus(window, cx);
    }

    fn sync_toast_dismissal(&mut self, cx: &mut Context<Self>) {
        let message = self.state.read(cx).toast_message.clone();
        let Some(message) = message else {
            self.toast_timer_message = None;
            self.toast_timer_generation = self.toast_timer_generation.wrapping_add(1);
            return;
        };
        if self.toast_timer_message.as_deref() == Some(message.as_str()) {
            return;
        }
        self.toast_timer_message = Some(message.clone());
        self.toast_timer_generation = self.toast_timer_generation.wrapping_add(1);
        let generation = self.toast_timer_generation;
        cx.spawn(async move |this, cx| {
            cx.background_executor().timer(Duration::from_secs(4)).await;
            let _ = this.update(cx, |this, cx| {
                if this.toast_timer_generation != generation {
                    return;
                }
                this.toast_timer_message = None;
                this.state.update(cx, |state, cx| {
                    if state.toast_message.as_deref() == Some(message.as_str()) {
                        state.toast_message = None;
                        cx.notify();
                    }
                });
            });
        })
        .detach();
    }

    /// Switches to `NavMode::Settings` (if needed), updates active section highlight, and
    /// scrolls the right-hand settings pane so `section` lands cleanly at the top.
    pub fn jump_to_settings_section(&mut self, section: SettingsSection, cx: &mut Context<Self>) {
        self.jump_to_settings_item(section, None, cx);
    }

    /// Deep-links directly to a specific Settings section and optional item focus ring,
    /// preserving the exact non-Settings origin for returning back (PRD 6.5 / T22).
    pub fn jump_to_settings_item(
        &mut self,
        section: SettingsSection,
        item_id: Option<&str>,
        cx: &mut Context<Self>,
    ) {
        let target_idx = self.state.update(cx, |s, cx| {
            if item_id.is_some() || !section.matches(&s.settings_search_query) {
                s.settings_search_query.clear();
            }
            s.open_settings_from_origin(Some(section), item_id);
            let idx = SettingsSection::ALL
                .iter()
                .position(|item| *item == section)
                .unwrap_or(0);
            cx.notify();
            idx
        });
        if !self.search_input.read(cx).content().is_empty()
            && self.state.read(cx).settings_search_query.is_empty()
        {
            self.search_input.update(cx, |i, cx| i.set_content("", cx));
        }
        // Prevent ScrollSpy from snapping sidebar highlight back during programmatic jump.
        self.scroll_spy_suppress_until = Some(Instant::now() + Duration::from_millis(350));
        self.settings_scroll_handle.scroll_to_top_of_item(target_idx);
        self.maybe_trigger_diagnostics_refresh(cx);
        cx.notify();
    }

    /// Synchronizes left sidebar Settings highlight with the current right-pane scroll offset.
    pub fn sync_settings_scroll_spy(&mut self, cx: &mut Context<Self>) -> SettingsSection {
        let current = self.state.read(cx).settings_section;
        if let Some(until) = self.scroll_spy_suppress_until {
            if Instant::now() < until {
                return current;
            }
            self.scroll_spy_suppress_until = None;
        }
        let visible = SettingsSection::filtered(&self.state.read(cx).settings_search_query);
        if visible.is_empty() {
            return current;
        }
        let viewport = self.settings_scroll_handle.bounds();
        let max_scroll = f32::from(self.settings_scroll_handle.max_offset().y).max(0.0);
        let cur_scroll = (-f32::from(self.settings_scroll_handle.offset().y)).max(0.0);

        let matched = if max_scroll > 10.0 && cur_scroll >= max_scroll - 12.0 {
            *visible.last().unwrap()
        } else {
            let mut active = visible[0];
            for (idx, sec) in visible.iter().enumerate() {
                if let Some(item_b) = self.settings_scroll_handle.bounds_for_item(idx) {
                    let rel_top = f32::from(item_b.origin.y - viewport.origin.y);
                    if rel_top <= cur_scroll + 44.0 {
                        active = *sec;
                    }
                }
            }
            active
        };

        if matched != current {
            self.state.update(cx, |s, cx| {
                s.settings_section = matched;
                cx.notify();
            });
        }
        matched
    }

    /// Moves the settings scroll container to `offset_y` (negative scrolls down) and runs ScrollSpy.
    pub fn test_scroll_spy_at(&mut self, offset_y: f32, cx: &mut Context<Self>) -> SettingsSection {
        self.scroll_spy_suppress_until = None;
        self.settings_scroll_handle.set_offset(point(px(0.0), px(offset_y)));
        self.sync_settings_scroll_spy(cx)
    }

    /// Schedules a single next-frame ScrollSpy sync after a wheel/trackpad scroll event.
    fn schedule_scroll_spy(&mut self, cx: &mut Context<Self>) {
        if self.scroll_spy_scheduled {
            return;
        }
        self.scroll_spy_scheduled = true;
        cx.spawn(async move |this, cx| {
            cx.background_executor()
                .timer(Duration::from_millis(24))
                .await;
            let _ = this.update(cx, |view, cx| {
                view.scroll_spy_scheduled = false;
                view.sync_settings_scroll_spy(cx);
            });
        })
        .detach();
    }

    /// Current vertical scroll offset of the right-hand settings pane (`<= 0.0` when scrolled down).
    pub fn settings_scroll_offset_y(&self) -> f32 {
        f32::from(self.settings_scroll_handle.offset().y)
    }

    /// Last measured topology stage bounds `(width, height)`.
    pub fn topology_viewport_size(&self) -> Option<(f32, f32)> {
        (*self.canvas_bounds.borrow())
            .map(|b| (f32::from(b.size.width), f32::from(b.size.height)))
    }

    /// Returns the settings sidebar search input entity.
    pub fn search_input(&self) -> &Entity<StudioTextInput> {
        &self.search_input
    }

    /// Returns the sidebar inline device rename input entity.
    pub fn rename_input(&self) -> &Entity<StudioTextInput> {
        &self.rename_input
    }
}

impl Render for StudioMainWindow {
    fn render(&mut self, window: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        let s = self.state.read(cx).clone();
        let p = Palette::resolve(s.is_dark(), s.accent_preset, s.active_accent_hex());

        // Move keyboard focus once on overlay open/close transitions (zero animation).
        let ctx_menu_open = s.context_menu_device_id.is_some();
        if ctx_menu_open && !self.last_context_menu_open {
            let handle = self.context_menu_focus_handle.clone();
            window.defer(cx, move |w, cx| handle.focus(w, cx));
        } else if !ctx_menu_open && self.last_context_menu_open && s.renaming_device_id.is_none() {
            let handle = self.focus_handle.clone();
            window.defer(cx, move |w, cx| handle.focus(w, cx));
        }
        self.last_context_menu_open = ctx_menu_open;

        if s.renaming_device_id != self.last_renaming_id {
            if s.renaming_device_id.is_some() {
                let handle = self.rename_input.focus_handle(cx);
                window.defer(cx, move |w, cx| handle.focus(w, cx));
            } else if self.rename_input.focus_handle(cx).is_focused(window) {
                let handle = self.focus_handle.clone();
                window.defer(cx, move |w, cx| handle.focus(w, cx));
            }
            self.last_renaming_id = s.renaming_device_id.clone();
        }
        let sidebar_collapsed = s.sidebar_collapsed && s.nav_mode == NavMode::Devices;
        let sidebar_w = if sidebar_collapsed { 62.0 } else { 226.0 };
        let vp_size = window.viewport_size();
        let win_w = f32::from(vp_size.width);
        let win_h = f32::from(vp_size.height);

        let state_entity = self.state.clone();
        let ctx_device = s
            .context_menu_device_id
            .as_deref()
            .and_then(|id| s.devices.iter().find(|d| d.id == id))
            .cloned();

        let st_dismiss = self.state.clone();
        let on_perf_ctx = self.callbacks.on_toggle_perf_panel.clone();
        let on_perf_set = self.callbacks.on_toggle_perf_panel.clone();
        let view_for_section = cx.entity().clone();
        let on_select_section = Rc::new(move |section, _w: &mut Window, cx: &mut App| {
            view_for_section.update(cx, |this, cx| {
                this.jump_to_settings_section(section, cx);
            });
        });
        let nav_key = match s.nav_mode {
            NavMode::Devices => 0usize,
            NavMode::Add => 1usize,
            NavMode::Settings => 2usize,
        };
        let view_for_spy = cx.entity().clone();
        let on_scroll_spy = Rc::new(move |_w: &mut Window, cx: &mut App| {
            view_for_spy.update(cx, |this, cx| {
                this.schedule_scroll_spy(cx);
            });
        });
        let view_for_jump = cx.entity().clone();
        let on_jump_to_item =
            Rc::new(move |section: SettingsSection, item_id: &'static str, _w: &mut Window, cx: &mut App| {
                view_for_jump.update(cx, |this, cx| {
                    this.jump_to_settings_item(section, Some(item_id), cx);
                });
            });
        let right_pane_content = match s.nav_mode {
            NavMode::Devices => self.render_home_canvas_pane(&p, &s, cx),
            NavMode::Add => render_add_device_canvas(
                &p,
                &s,
                state_entity.clone(),
                Rc::clone(&self.callbacks.on_exec_command),
            )
            .into_any_element(),
            NavMode::Settings => render_settings_pane(
                &p,
                &s,
                state_entity.clone(),
                self.hex_input.clone(),
                &self.settings_scroll_handle,
                on_scroll_spy,
                on_jump_to_item,
                move |w, cx| on_perf_set(w, cx),
                Rc::clone(&self.callbacks.on_exec_command),
                Rc::clone(&self.lan_trust_persist_failed),
            )
            .into_any_element(),
        };
        let right_pane = if s.reduced_motion {
            div()
                .size_full()
                .child(right_pane_content)
                .into_any_element()
        } else {
            div()
                .size_full()
                .child(right_pane_content)
                .with_animation(
                    ("oink-pane-fade", nav_key),
                    Animation::new(Duration::from_millis(160)).with_easing(ease_out_quint()),
                    |el, delta| el.opacity(0.65 + 0.35 * delta),
                )
                .into_any_element()
        };

        div()
            .id("oink-main-window")
            .key_context("StudioMainWindow")
            .track_focus(&self.focus_handle)
            .on_action(cx.listener(Self::on_dismiss_overlay))
            .on_action(cx.listener(Self::on_focus_next))
            .on_action(cx.listener(Self::on_focus_prev))
            .on_action(cx.listener(Self::on_focus_search))
            .size_full()
            .bg(p.surface)
            .text_color(p.text)
            .flex()
            .flex_col()
            .relative()
            .on_mouse_down(MouseButton::Left, move |_, _w, cx| {
                st_dismiss.update(cx, |st, cx| {
                    if st.context_menu_device_id.take().is_some() {
                        cx.notify();
                    }
                });
            })
            // 1. 44px Fused Top Bar (`oinkTopBar`)
            .child(self.render_top_bar(&p, &s, window, cx))
            // 2. Body: Left Sidebar + Right Main Pane
            .child(
                div()
                    .flex_1()
                    .min_h_0()
                    .w_full()
                    .flex()
                    .overflow_hidden()
                    .child(render_sidebar(
                        &p,
                        &s,
                        state_entity.clone(),
                        self.search_input.clone(),
                        self.rename_input.clone(),
                        sidebar_collapsed,
                        Rc::clone(&self.callbacks.on_exec_command),
                        on_select_section,
                        Rc::clone(&self.ctx_menu_pos),
                    ))
                    .child(
                        div()
                            .flex_1()
                            .min_h_0()
                            .h_full()
                            .pt(px(4.0))
                            .pl(px(8.0))
                            .pr(px(14.0))
                            .pb(px(14.0))
                            .overflow_hidden()
                            .child(right_pane),
                    ),
            )
            // 3. Right-click Oink segmented context popover with smart 4-way collision avoidance
            .when_some(ctx_device, |root, dev| {
                let raw_pos = *self.ctx_menu_pos.borrow();
                let (rx, ry) = raw_pos
                    .map(|pt| (f32::from(pt.x), f32::from(pt.y)))
                    .unwrap_or((sidebar_w + 10.0, 110.0));
                let physical_displays = s.has_real_snapshot
                    .then_some(s.physical_displays.as_slice());
                let est_h = estimate_context_menu_height(&dev, physical_displays);
                let max_menu_h = (win_h - 60.0).max(200.0);
                let menu_h = est_h.min(max_menu_h);
                let menu_x = if rx + 268.0 > win_w - 12.0 {
                    (rx - 260.0).max(8.0)
                } else {
                    rx.clamp(8.0, (win_w - 272.0).max(8.0))
                };
                let menu_y = if ry + menu_h <= win_h - 12.0 {
                    ry.max(48.0)
                } else if ry - menu_h >= 48.0 {
                    ry - menu_h
                } else {
                    (win_h - menu_h - 12.0).max(48.0)
                };
                root.child(
                    div()
                        .id("oink-ctx-menu-wrap")
                        .track_focus(&self.context_menu_focus_handle)
                        .absolute()
                        .left(px(menu_x))
                        .top(px(menu_y))
                        .max_h(px(max_menu_h))
                        .overflow_y_scroll()
                        .child(render_device_context_menu(
                            &p,
                            &s,
                            state_entity.clone(),
                            &dev,
                            physical_displays,
                            move |w, cx| on_perf_ctx(w, cx),
                            Rc::clone(&self.callbacks.on_exec_command),
                        )),
                )
            })
            .when(
                s.host_platform == "windows" && s.windows_drivers.uipi_prompt_visible,
                |root| {
                    let elevate = Rc::clone(&self.callbacks.on_exec_command);
                    let dismiss = Rc::clone(&self.callbacks.on_exec_command);
                    let st_uipi_dismiss = self.state.clone();
                    root.child(
                        div()
                            .id("oink-uipi-prompt")
                            .absolute()
                            .right(px(16.0))
                            .top(px(52.0))
                            .w(px(320.0))
                            .p(px(12.0))
                            .rounded(px(12.0))
                            .bg(p.card)
                            .border_1()
                            .border_color(p.line)
                            .flex()
                            .flex_col()
                            .gap(px(8.0))
                            .child(div().text_color(p.text).child("当前应用需要更高权限"))
                            .child(
                                txt_plain_style(12.0, p.text3)
                                    .child(s.windows_drivers.uipi_prompt_detail.clone()),
                            )
                            .child(
                                div()
                                    .flex()
                                    .justify_end()
                                    .gap(px(6.0))
                                    .child(
                                        secondary_button(
                                            "dismiss-uipi",
                                            &p,
                                            "稍后",
                                            s.reduced_motion,
                                        )
                                        .tab_index(0)
                                        .focus_visible(|s| s.border_color(p.accent))
                                        .on_click(move |_, _, cx| {
                                            st_uipi_dismiss.update(cx, |s, cx| {
                                                s.windows_drivers.uipi_prompt_visible = false;
                                                cx.notify();
                                            });
                                            dismiss("uipi.dismiss_prompt", "{}");
                                        }),
                                    )
                                    .child(
                                        secondary_button(
                                            "restart-uipi",
                                            &p,
                                            "以管理员身份重启",
                                            s.reduced_motion,
                                        )
                                        .tab_index(0)
                                        .focus_visible(|s| s.border_color(p.accent))
                                        .on_click(
                                            move |_, _, _| { elevate("uipi.elevated_restart", "{}"); },
                                        ),
                                    ),
                            ),
                    )
                },
            )
            // 4. Floating toast pill centered horizontally inside right workspace (with subtle slide-up)
            .when_some(s.toast_message.clone(), |root, msg| {
                let st_toast = self.state.clone();
                let base_bottom = if s.nav_mode == NavMode::Devices {
                    58.0_f32
                } else {
                    22.0_f32
                };
                let toast_pill = div()
                    .id("oink-toast-pill")
                    .px(px(14.0))
                    .py(px(7.5))
                    .rounded(Radii::PILL)
                    .bg(p.pop)
                    .border_1()
                    .border_color(p.line2)
                    .shadow_md()
                    .flex()
                    .items_center()
                    .gap(px(8.0))
                    .cursor_pointer()
                    .on_click(move |_, _w, cx| {
                        st_toast.update(cx, |st, cx| {
                            st.toast_message = None;
                            cx.notify();
                        });
                    })
                    .child(div().size(px(6.0)).rounded(Radii::PILL).bg(p.success))
                    .child(
                        txt_style(12.0, FontWeight::MEDIUM, p.text)
                            .child(msg.clone()),
                    );

                let toast_key = SharedString::from(format!("toast-{msg}"));
                let wrapper = div()
                    .absolute()
                    .left(px(sidebar_w))
                    .right_0()
                    .flex()
                    .justify_center()
                    .child(toast_pill);

                root.child(if s.reduced_motion {
                    wrapper.bottom(px(base_bottom)).into_any_element()
                } else {
                    wrapper
                        .with_animation(
                            toast_key,
                            Animation::new(Duration::from_millis(200))
                                .with_easing(ease_out_quint()),
                            move |el, t| {
                                el.bottom(px(base_bottom - 6.0 * (1.0 - t))).opacity(t)
                            },
                        )
                        .into_any_element()
                })
            })
    }
}

impl StudioMainWindow {
    fn render_top_bar(
        &self,
        p: &Palette,
        s: &AppState,
        window: &Window,
        cx: &mut Context<Self>,
    ) -> impl IntoElement {
        let hover_bg = p.hover;
        let perf_active = s.floating_panel_open;
        let st_collapse = self.state.clone();
        let st_back = self.state.clone();
        let view_upd = cx.entity().clone();
        let on_toggle_perf = self.callbacks.on_toggle_perf_panel.clone();
        let is_windows = cfg!(target_os = "windows");
        let is_maximized = window.is_maximized();

        let top_bar = div()
            .id("oink-topbar")
            .w_full()
            .h(px(44.0))
            .pr(px(if is_windows { 0.0 } else { 14.0 }))
            .bg(p.surface)
            .flex()
            .items_center()
            .gap(px(8.0))
            .flex_none()
            .when(!is_windows, |bar| {
                bar.on_mouse_down(MouseButton::Left, |_, window, _| {
                    window.start_window_move();
                })
            })
            // Native macOS traffic-light safe zone (72px); normal 14px drag margin on Windows/Linux.
            .child(
                div()
                    .w(px(if cfg!(target_os = "macos") { 72.0 } else { 14.0 }))
                    .h_full()
                    .when(is_windows, |d| {
                        d.window_control_area(WindowControlArea::Drag)
                    }),
            )
            // Left controls
            .child(if s.nav_mode == NavMode::Devices {
                div()
                    .h_full()
                    .flex()
                    .items_center()
                    .gap(px(8.0))
                    .child({
                        let st_collapse_key = st_collapse.clone();
                        let focus_border = p.accent;
                        div()
                            .id("topbar-collapse")
                            .tab_index(0)
                            .size(px(28.0))
                            .rounded(px(8.0))
                            .border_1()
                            .border_color(gpui::transparent_black())
                            .focus_visible(move |s| s.border_color(focus_border))
                            .flex()
                            .items_center()
                            .justify_center()
                            .cursor_pointer()
                            .hover(move |st| st.bg(hover_bg))
                            .on_mouse_down(MouseButton::Left, move |_, _w, cx| {
                                cx.stop_propagation();
                                st_collapse.update(cx, |st, cx| {
                                    st.sidebar_collapsed = !st.sidebar_collapsed;
                                    st.sync_config_fields();
                                    cx.notify();
                                });
                            })
                            .on_key_down(move |ev, _w, cx| {
                                if ev.keystroke.key == "enter" || ev.keystroke.key == "space" {
                                    cx.stop_propagation();
                                    st_collapse_key.update(cx, |st, cx| {
                                        st.sidebar_collapsed = !st.sidebar_collapsed;
                                        st.sync_config_fields();
                                        cx.notify();
                                    });
                                }
                            })
                            .child(sidebar_toggle_icon(14.0, p.text2))
                    })
                    .child(
                        div()
                            .h_full()
                            .flex()
                            .items_center()
                            .gap(px(6.0))
                            .when(is_windows, |d| {
                                d.window_control_area(WindowControlArea::Drag)
                            })
                            .child(oink_brand_logo(17.0, p.accent))
                            .child(
                                txt_style(13.0, FontWeight::SEMIBOLD, p.text)
                                    .child("桌伴副屏"),
                            ),
                    )
                    .into_any_element()
            } else {
                div()
                    .h_full()
                    .flex()
                    .items_center()
                    .gap(px(6.0))
                    .child({
                        let st_back_key = st_back.clone();
                        let focus_border = p.accent;
                        div()
                            .id("topbar-back")
                            .tab_index(0)
                            .px(px(9.0))
                            .py(px(5.0))
                            .rounded(px(8.0))
                            .border_1()
                            .border_color(gpui::transparent_black())
                            .focus_visible(move |s| s.border_color(focus_border))
                            .flex()
                            .items_center()
                            .gap(px(5.0))
                            .cursor_pointer()
                            .hover(move |st| st.bg(hover_bg))
                            .on_mouse_down(MouseButton::Left, move |_, _w, cx| {
                                cx.stop_propagation();
                                st_back.update(cx, |st, cx| {
                                    if st.nav_mode == NavMode::Settings {
                                        let _ = st.return_from_settings();
                                    } else {
                                        st.nav_mode = NavMode::Devices;
                                    }
                                    cx.notify();
                                });
                            })
                            .on_key_down(move |ev, _w, cx| {
                                if ev.keystroke.key == "enter" || ev.keystroke.key == "space" {
                                    cx.stop_propagation();
                                    st_back_key.update(cx, |st, cx| {
                                        if st.nav_mode == NavMode::Settings {
                                            let _ = st.return_from_settings();
                                        } else {
                                            st.nav_mode = NavMode::Devices;
                                        }
                                        cx.notify();
                                    });
                                }
                            })
                            .child(glyph("back", px(12.5), p.text))
                            .child(
                                txt_style(12.5, FontWeight::MEDIUM, p.text)
                                    .child("返回"),
                            )
                    })
                    .child(
                        div()
                            .h_full()
                            .flex()
                            .items_center()
                            .when(is_windows, |d| {
                                d.window_control_area(WindowControlArea::Drag)
                            })
                            .text_size(px(13.5))
                            .font_weight(FontWeight::SEMIBOLD)
                            .text_color(p.text)
                            .child(if s.nav_mode == NavMode::Add {
                                "添加设备"
                            } else {
                                "设置"
                            }),
                    )
                    .into_any_element()
            })
            .child(
                div()
                    .flex_1()
                    .h_full()
                    .when(is_windows, |d| {
                        d.window_control_area(WindowControlArea::Drag)
                    }),
            )
            // Optional global update pill (`v2.2.0`)
            .when_some(s.actionable_update_version(), |bar, ver| {
                let view_upd_key = view_upd.clone();
                let focus_border = p.accent;
                bar.child(
                    div()
                        .id("topbar-update-badge")
                        .tab_index(0)
                        .px(px(9.5))
                        .py(px(5.5))
                        .rounded(Radii::PILL)
                        .bg(p.accent_soft)
                        .border_1()
                        .border_color(p.accent_border)
                        .focus_visible(move |s| s.border_color(focus_border))
                        .flex()
                        .items_center()
                        .gap(px(4.5))
                        .cursor_pointer()
                        .on_mouse_down(MouseButton::Left, move |_, _w, cx| {
                            cx.stop_propagation();
                            view_upd.update(cx, |this, cx| {
                                this.jump_to_settings_item(
                                    SettingsSection::General,
                                    Some("general.updates"),
                                    cx,
                                );
                            });
                        })
                        .on_key_down(move |ev, _w, cx| {
                            if ev.keystroke.key == "enter" || ev.keystroke.key == "space" {
                                cx.stop_propagation();
                                view_upd_key.update(cx, |this, cx| {
                                    this.jump_to_settings_item(
                                        SettingsSection::General,
                                        Some("general.updates"),
                                        cx,
                                    );
                                });
                            }
                        })
                        .child(glyph("update", px(11.0), p.accent_deep))
                        .child(
                            mono_txt_style(11.0, FontWeight::SEMIBOLD, p.accent_deep)
                                .child(format!("v{ver}")),
                        ),
                )
            })
            // 性能窗 capsule button
            .child({
                let on_toggle_perf_key = on_toggle_perf.clone();
                let focus_border = p.accent;
                div()
                    .id("topbar-perf-toggle")
                    .tab_index(0)
                    .px(px(11.0))
                    .py(px(5.5))
                    .rounded(Radii::PILL)
                    .bg(if perf_active { p.accent_soft } else { p.well })
                    .border_1()
                    .border_color(if perf_active { p.accent_border } else { p.line })
                    .focus_visible(move |s| s.border_color(focus_border))
                    .flex()
                    .items_center()
                    .gap(px(5.5))
                    .cursor_pointer()
                    .hover(move |st| {
                        st.bg(if perf_active {
                            p.accent_soft
                        } else {
                            hover_bg
                        })
                    })
                    .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                        cx.stop_propagation();
                        on_toggle_perf(w, cx);
                    })
                    .on_key_down(move |ev, w, cx| {
                        if ev.keystroke.key == "enter" || ev.keystroke.key == "space" {
                            cx.stop_propagation();
                            on_toggle_perf_key(w, cx);
                        }
                    })
                    .child(glyph(
                        "diagnostics",
                        px(11.5),
                        if perf_active { p.accent_deep } else { p.text2 },
                    ))
                    .child(
                        txt_style(11.5, FontWeight::SEMIBOLD, if perf_active { p.accent_deep } else { p.text2 })
                            .child("性能窗"),
                    )
            });

        top_bar.when(is_windows, |bar| {
            let icon_color = p.text2;
            bar.child(
                div()
                    .ml(px(6.0))
                    .h_full()
                    .flex()
                    .items_center()
                    .child(
                        div()
                            .id("win-caption-min")
                            .w(px(46.0))
                            .h_full()
                            .flex()
                            .items_center()
                            .justify_center()
                            .hover(move |st| st.bg(hover_bg))
                            .window_control_area(WindowControlArea::Min)
                            .child(div().w(px(10.0)).h(px(1.0)).bg(icon_color)),
                    )
                    .child(
                        div()
                            .id("win-caption-max")
                            .w(px(46.0))
                            .h_full()
                            .flex()
                            .items_center()
                            .justify_center()
                            .hover(move |st| st.bg(hover_bg))
                            .window_control_area(WindowControlArea::Max)
                            .child(if is_maximized {
                                div()
                                    .size(px(10.0))
                                    .relative()
                                    .child(
                                        div()
                                            .absolute()
                                            .top(px(0.0))
                                            .right(px(0.0))
                                            .size(px(8.0))
                                            .border_t_1()
                                            .border_r_1()
                                            .border_color(icon_color)
                                            .rounded_tr(px(1.5)),
                                    )
                                    .child(
                                        div()
                                            .absolute()
                                            .bottom(px(0.0))
                                            .left(px(0.0))
                                            .size(px(8.0))
                                            .border_1()
                                            .border_color(icon_color)
                                            .rounded(px(1.0)),
                                    )
                                    .into_any_element()
                            } else {
                                div()
                                    .size(px(10.0))
                                    .border_1()
                                    .border_color(icon_color)
                                    .rounded(px(1.5))
                                    .into_any_element()
                            }),
                    )
                    .child(
                        div()
                            .id("win-caption-close")
                            .group("win-caption-close")
                            .w(px(46.0))
                            .h_full()
                            .flex()
                            .items_center()
                            .justify_center()
                            .hover(|st| st.bg(rgb(0xE81123)))
                            .window_control_area(WindowControlArea::Close)
                            .child(
                                svg()
                                    .path("icons/close.svg")
                                    .size(px(18.0))
                                    .flex_none()
                                    .text_color(icon_color)
                                    .group_hover("win-caption-close", |st| st.text_color(white())),
                            ),
                    ),
            )
        })
    }

    fn render_home_canvas_pane(
        &self,
        p: &Palette,
        s: &AppState,
        cx: &mut Context<Self>,
    ) -> gpui::AnyElement {
        let view_down = cx.entity().clone();
        let view_move = cx.entity().clone();
        let view_up = cx.entity().clone();
        let st_add = self.state.clone();
        let st_add_tab = self.state.clone();
        let st_usb_hint = self.state.clone();
        let st_dismiss_hint = self.state.clone();
        let st_mirror = self.state.clone();
        let st_refresh = self.state.clone();
        let st_scale = self.state.clone();
        let st_switch_tr = self.state.clone();
        let st_audio = self.state.clone();
        let st_pos = self.state.clone();
        let st_prio = self.state.clone();
        let st_stop_share = self.state.clone();
        let st_more = self.state.clone();
        let st_start = self.state.clone();
        let cmd_start = Rc::clone(&self.callbacks.on_exec_command);
        let cmd_refresh = Rc::clone(&self.callbacks.on_exec_command);
        let cmd_skip_upd = Rc::clone(&self.callbacks.on_exec_command);
        let cmd_mirror = Rc::clone(&self.callbacks.on_exec_command);
        let cmd_scale = Rc::clone(&self.callbacks.on_exec_command);
        let cmd_switch_tr = Rc::clone(&self.callbacks.on_exec_command);
        let cmd_audio = Rc::clone(&self.callbacks.on_exec_command);
        let cmd_pos_qb = Rc::clone(&self.callbacks.on_exec_command);
        let cmd_prio_qb = Rc::clone(&self.callbacks.on_exec_command);
        let cmd_stop_share = Rc::clone(&self.callbacks.on_exec_command);
        let cmd_pos_up = Rc::clone(&self.callbacks.on_exec_command);
        let apply_layout_cb = Rc::clone(&self.callbacks.on_apply_layout);
        let view_go_upd = cx.entity().clone();
        let view_go_input = cx.entity().clone();
        let ctx_menu_pos_more = Rc::clone(&self.ctx_menu_pos);

        div()
            .size_full()
            .flex()
            .flex_col()
            .gap(px(10.0))
            // Optional one-line banner when service stopped
            .when(!s.service_running, |col| {
                col.child(one_line_banner(
                    p,
                    Tone::Neutral,
                    "串流服务已停止",
                    "启动服务",
                    s.reduced_motion,
                    move |_, cx| {
                        cmd_start("service.set_running", r#"{"enabled":true}"#);
                        st_start.update(cx, |st, cx| {
                            st.service_running = true;
                            cx.notify();
                        });
                    },
                ))
            })
            // Optional update callout strip matching `updateCalloutIfNeeded`
            .when_some(s.actionable_update_version(), |col, ver| {
                col.child(
                    div()
                        .px(px(14.0))
                        .py(px(8.5))
                        .rounded(px(14.0))
                        .bg(p.accent_soft)
                        .border_1()
                        .border_color(p.accent_border)
                        .flex()
                        .items_center()
                        .gap(px(10.0))
                        .child(div().size(px(7.0)).rounded(Radii::PILL).bg(p.accent))
                        .child(
                            txt_style(12.0, FontWeight::MEDIUM, p.text).flex_1()
                                .child(format!("发现新版本 v{ver}")),
                        )
                        .child(
                            flat_action_button("banner-skip-upd", p, "跳过此版本").on_click(
                                move |_, _, _| {
                                    cmd_skip_upd("update.skip", "{}");
                                },
                            ),
                        )
                        .child(
                            primary_button("banner-go-upd", p, "立即更新", s.reduced_motion)
                                .on_click(move |_, _w, cx| {
                                    view_go_upd.update(cx, |this, cx| {
                                        this.jump_to_settings_item(
                                            SettingsSection::General,
                                            Some("general.updates"),
                                            cx,
                                        );
                                    });
                                }),
                        ),
                )
            })
            // Full proportional multi-display topology well (`SpatialDisplayArrangerView`)
            .child(
                div().flex_1().min_h_0().w_full().overflow_hidden().child(render_topology_stage(
                    p,
                    s,
                    &self.drag_state,
                    Rc::clone(&self.canvas_bounds),
                    TopologyCallbacks {
                        on_down: Rc::new(move |id, offset, is_ghost, frozen_viewport, _w, cx| {
                            view_down.update(cx, |this, cx| {
                                this.drag_state = Some(DragSession {
                                    display_id: id,
                                    grab_offset_world: offset,
                                    is_ghost,
                                    frozen_viewport,
                                });
                                this.state.update(cx, |st, cx| {
                                    st.topology_locked = true;
                                    st.selected_display_id = Some(id);
                                    st.local_host_selected = id != GHOST_DISPLAY_ID;
                                    cx.notify();
                                });
                                cx.notify();
                            });
                        }),
                        on_move: Rc::new(move |(local_x, local_y), _w, cx| {
                            view_move.update(cx, |this, cx| {
                                let Some(drag) = this.drag_state else {
                                    return;
                                };
                                // Strictly use the frozen viewport captured on pointer down to
                                // eliminate any rescale feedback flicker loop while dragging.
                                let vp = drag.frozen_viewport;
                                let (wx, wy) = vp.canvas_to_world(local_x, local_y);
                                if drag.is_ghost {
                                    this.state.update(cx, |st, cx| {
                                        let Some(primary) = st
                                            .topology
                                            .displays()
                                            .iter()
                                            .find(|d| d.is_primary)
                                            .or_else(|| st.topology.displays().first())
                                        else {
                                            return;
                                        };
                                        let px_c = primary.x + primary.width * 0.5;
                                        let py_c = primary.y + primary.height * 0.5;
                                        let dx = (wx - px_c) / primary.width.max(1.0);
                                        let dy = (wy - py_c) / primary.height.max(1.0);
                                        let next_pos = if dx.abs() >= dy.abs() {
                                            if dx >= 0.0 {
                                                DisplayPosition::Right
                                            } else {
                                                DisplayPosition::Left
                                            }
                                        } else if dy >= 0.0 {
                                            DisplayPosition::Bottom
                                        } else {
                                            DisplayPosition::Top
                                        };
                                        if st.default_position != next_pos {
                                            st.default_position = next_pos;
                                            cx.notify();
                                        }
                                    });
                                    return;
                                }
                                let cand_x = wx - drag.grab_offset_world.0;
                                let cand_y = wy - drag.grab_offset_world.1;
                                this.state.update(cx, |st, cx| {
                                    let _ = TopologyState::drag_to(
                                        &mut st.topology,
                                        drag.display_id,
                                        cand_x,
                                        cand_y,
                                    );
                                    cx.notify();
                                });
                            });
                        }),
                        on_up: Rc::new(move |_w, cx| {
                            let apply_cb = Rc::clone(&apply_layout_cb);
                            let pos_cb = Rc::clone(&cmd_pos_up);
                            view_up.update(cx, |this, cx| {
                                if let Some(drag) = this.drag_state.take() {
                                    this.state.update(cx, |st, cx| {
                                        st.topology_locked = false;
                                        st.topology_lock_until =
                                            Some(Instant::now() + Duration::from_millis(800));
                                        st.topology.clear_guides();
                                        if drag.is_ghost {
                                            let pos_str = st.default_position.host_id();
                                            pos_cb(
                                                "display.set_default_position",
                                                &format!(r#"{{"position":"{pos_str}"}}"#),
                                            );
                                        } else {
                                            st.topology.normalize_primary_origin();
                                            apply_cb(&st.topology);
                                        }
                                        cx.notify();
                                    });
                                    cx.notify();
                                }
                            });
                        }),
                        on_open_add: Rc::new(move |_w, cx| {
                            st_add.update(cx, |st, cx| {
                                st.nav_mode = NavMode::Add;
                                cx.notify();
                            });
                        }),
                        on_open_add_tab: Rc::new(move |tab, _w, cx| {
                            st_add_tab.update(cx, |st, cx| {
                                st.add_device_tab = tab;
                                st.nav_mode = NavMode::Add;
                                cx.notify();
                            });
                        }),
                        on_usb_hint: Rc::new(move |_w, cx| {
                            st_usb_hint.update(cx, |st, cx| {
                                st.toast_message = Some(
                                    "请使用支持数据传输的 USB 线连接手机或平板，并打开移动端桌伴副屏".to_string(),
                                );
                                cx.notify();
                            });
                        }),
                        on_dismiss_ext_hint: Rc::new(move |_w, cx| {
                            st_dismiss_hint.update(cx, |st, cx| {
                                st.first_extension_hint_dismissed = true;
                                cx.notify();
                            });
                        }),
                        on_toggle_mirror: Rc::new(move |_w, cx| {
                            let c = Rc::clone(&cmd_mirror);
                            st_mirror.update(cx, |st, cx| {
                                let target = st
                                    .selected_device()
                                    .filter(|d| d.is_online())
                                    .map(|d| (d.id.clone(), d.link_id, d.work_mode));
                                if let Some((id, link_id, cur_mode)) = target {
                                    let next_mode = if cur_mode == 3 { 1 } else { 3 };
                                    if let Some(lid) = link_id {
                                        c(
                                            "session.set_work_mode",
                                            &format!(
                                                r#"{{"link_id":{lid},"mode":{next_mode}}}"#
                                            ),
                                        );
                                    }
                                    st.begin_mode_switch(&id, next_mode);
                                    if st.is_mock_demo_mode() {
                                        if let Some(d) = st.devices.iter_mut().find(|d| d.id == id) {
                                            d.work_mode = next_mode;
                                            d.last_confirmed_work_mode = next_mode;
                                            d.pending_work_mode = None;
                                            d.in_flight_status = None;
                                        }
                                    }
                                }
                                cx.notify();
                            });
                        }),
                        on_refresh: Rc::new(move |_w, cx| {
                            cmd_refresh("display.refresh", "{}");
                            st_refresh.update(cx, |st, cx| {
                                st.topology.normalize_primary_origin();
                                st.toast_message = Some("已刷新并居中显示器拓扑".to_string());
                                cx.notify();
                            });
                        }),
                        on_select_scale: Rc::new(move |preset, _w, cx| {
                            let c = Rc::clone(&cmd_scale);
                            st_scale.update(cx, |st, cx| {
                                let target = st
                                    .selected_device()
                                    .filter(|d| d.is_online())
                                    .map(|d| (d.id.clone(), d.link_id));
                                if let Some((id, link_id)) = target {
                                    if let Some(lid) = link_id {
                                        let p_str = preset.wire_id();
                                        c(
                                            "session.set_scale_preset",
                                            &format!(
                                                r#"{{"link_id":{lid},"preset":"{p_str}"}}"#
                                            ),
                                        );
                                    }
                                    st.toast_message = Some(format!(
                                        "正在切换画面缩放为「{}」",
                                        preset.short_label()
                                    ));
                                    if st.is_mock_demo_mode() {
                                        if let Some(d) = st.devices.iter_mut().find(|d| d.id == id) {
                                            d.scale_preset = preset;
                                        }
                                    }
                                }
                                cx.notify();
                            });
                        }),
                        on_switch_transport: Rc::new(move |link_id, target_kind, _w, cx| {
                            cmd_switch_tr(
                                "session.switch_transport",
                                &format!(
                                    r#"{{"link_id":{link_id},"target_transport":"{target_kind}"}}"#
                                ),
                            );
                            st_switch_tr.update(cx, |st, cx| {
                                let (from_kind, work_mode) = st
                                    .devices
                                    .iter()
                                    .find(|d| d.link_id == Some(link_id))
                                    .map(|d| (d.transport_kind.clone(), d.work_mode))
                                    .unwrap_or_else(|| (String::new(), 1));
                                let (label, impact_summary) =
                                    AppState::plan_transport_switch_hint(
                                        &from_kind,
                                        &target_kind,
                                        work_mode,
                                    );
                                if st.is_mock_demo_mode() {
                                    if let Some(d) =
                                        st.devices.iter_mut().find(|d| d.link_id == Some(link_id))
                                    {
                                        d.transport_kind = target_kind.clone();
                                        for o in &mut d.available_transports {
                                            o.active = o.kind == target_kind;
                                        }
                                    }
                                }
                                st.toast_message = Some(format!(
                                    "正在切换为「{label}」：{impact_summary}"
                                ));
                                cx.notify();
                            });
                        }),
                        on_toggle_audio: Rc::new(move |_w, cx| {
                            let c = Rc::clone(&cmd_audio);
                            st_audio.update(cx, |st, cx| {
                                let target = st
                                    .selected_device()
                                    .filter(|d| d.is_online())
                                    .map(|d| (d.id.clone(), !d.audio_enabled));
                                if let Some((id, next_enabled)) = target {
                                    c(
                                        "audio.set_device_enabled",
                                        &format!(
                                            r#"{{"device_id":"{id}","enabled":{next_enabled}}}"#
                                        ),
                                    );
                                    if st.is_mock_demo_mode() {
                                        if let Some(d) = st.devices.iter_mut().find(|d| d.id == id) {
                                            d.audio_enabled = next_enabled;
                                        }
                                    }
                                    st.toast_message = Some(if next_enabled {
                                        "正在切换音频至副屏...".to_string()
                                    } else {
                                        "正在切换音频至本机...".to_string()
                                    });
                                }
                                cx.notify();
                            });
                        }),
                        on_set_position: Rc::new(move |pos, _w, cx| {
                            let c = Rc::clone(&cmd_pos_qb);
                            let pos_str = pos.host_id();
                            st_pos.update(cx, |st, cx| {
                                let target = st
                                    .selected_device()
                                    .filter(|d| d.is_online())
                                    .map(|d| (d.id.clone(), d.link_id));
                                if let Some((id, link_id)) = target {
                                    if let Some(lid) = link_id {
                                        c(
                                            "session.set_position",
                                            &format!(
                                                r#"{{"link_id":{lid},"position":"{pos_str}"}}"#
                                            ),
                                        );
                                    } else {
                                        c(
                                            "device.set_preferred_position",
                                            &format!(
                                                r#"{{"device_id":"{id}","position":"{pos_str}"}}"#
                                            ),
                                        );
                                    }
                                    if st.is_mock_demo_mode() {
                                        if let Some(d) = st.devices.iter_mut().find(|d| d.id == id) {
                                            d.preferred_position = Some(pos);
                                        }
                                    }
                                    st.toast_message = Some(format!(
                                        "正在调整设备方位为「{}」...",
                                        pos.short_label()
                                    ));
                                }
                                cx.notify();
                            });
                        }),
                        on_set_priority: Rc::new(move |tier, _w, cx| {
                            let c = Rc::clone(&cmd_prio_qb);
                            let wire = AppState::priority_tier_wire_id(tier);
                            st_prio.update(cx, |st, cx| {
                                let target = st
                                    .selected_device()
                                    .filter(|d| d.is_online())
                                    .map(|d| (d.id.clone(), d.link_id));
                                if let Some((id, link_id)) = target {
                                    let lid_json = link_id
                                        .map(|v| v.to_string())
                                        .unwrap_or_else(|| "null".to_string());
                                    c(
                                        "session.set_priority_tier",
                                        &format!(
                                            r#"{{"device_id":"{id}","link_id":{lid_json},"priority":"{wire}"}}"#
                                        ),
                                    );
                                    st.set_device_priority_tier(&id, tier);
                                    let label = tier.short_label();
                                    st.toast_message =
                                        Some(format!("已将设备调度优先级设为「{label}」"));
                                }
                                cx.notify();
                            });
                        }),
                        on_open_input_settings: Rc::new(move |_w, cx| {
                            view_go_input.update(cx, |this, cx| {
                                this.jump_to_settings_item(
                                    SettingsSection::Input,
                                    Some("input.touch_mode"),
                                    cx,
                                );
                            });
                        }),
                        on_emergency_stop_share: Rc::new(move |_w, cx| {
                            let c = Rc::clone(&cmd_stop_share);
                            st_stop_share.update(cx, |st, cx| {
                                if let Some(dev_id) = st
                                    .selected_device()
                                    .map(|d| d.id.clone())
                                    .or_else(|| {
                                        st.input_focus.active_remote_device().map(str::to_string)
                                    })
                                {
                                    c(
                                        "input_share.stop",
                                        &format!(r#"{{"device_id":"{dev_id}"}}"#),
                                    );
                                }
                                let _ = st
                                    .input_focus
                                    .reclaim_local_emergency(FocusReleaseReason::EmergencyReclaim);
                                st.toast_message =
                                    Some("已停止远程键鼠控制，本机输入已取回".to_string());
                                cx.notify();
                            });
                        }),
                        on_open_more_menu: Rc::new(move |device_id, x, y, _w, cx| {
                            *ctx_menu_pos_more.borrow_mut() = Some(point(x, y));
                            st_more.update(cx, |st, cx| {
                                st.selected_device_id = Some(device_id.clone());
                                st.local_host_selected = false;
                                st.context_menu_device_id = Some(device_id);
                                cx.notify();
                            });
                        }),
                    },
                )),
            )
            .into_any_element()
    }
}

fn one_line_banner(
    p: &Palette,
    tone: Tone,
    text: &'static str,
    btn_label: &'static str,
    reduced_motion: bool,
    on_click: impl Fn(&mut Window, &mut App) + 'static,
) -> impl IntoElement {
    let (bg, _fg, dot) = tone.colors(p);
    let border = match tone {
        Tone::Warning => p.warning_border,
        Tone::Accent => p.accent_border,
        Tone::Positive => p.success_border,
        Tone::Danger => p.danger_border,
        Tone::Neutral => p.line,
    };
    div()
        .px(px(14.0))
        .py(px(8.5))
        .rounded(px(14.0))
        .bg(bg)
        .border_1()
        .border_color(border)
        .flex()
        .items_center()
        .gap(px(10.0))
        .child(div().size(px(7.0)).rounded(Radii::PILL).bg(dot))
        .child(
            txt_style(12.0, FontWeight::MEDIUM, p.text).flex_1()
                .child(text),
        )
        .child(
            primary_button("home-banner-action", p, btn_label, reduced_motion)
                .on_click(move |_, w, cx| on_click(w, cx)),
        )
}
