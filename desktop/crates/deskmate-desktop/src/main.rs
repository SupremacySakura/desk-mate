#![cfg_attr(
    all(target_os = "windows", feature = "real-backend"),
    windows_subsystem = "windows"
)]

use deskmate_app::{
    config::load_config_v2_with_outcome, default_config_v2_path, perf_panel_size, AppState,
    ConfigV2, ConfigWriter, HostStateSnapshot, SettingsSection, CMD_DIAGNOSTICS_REFRESH,
};
#[cfg(feature = "native-shim")]
use deskmate_platform::NativeHostBackend;
use deskmate_platform::{
    get_native_window_level, set_native_window_topmost, DisplayPlacement, DockPolicy,
    HostBackendEvent, MockHostBackend, PlatformBackend, TrayCommand, TrayMenuHandle,
};
use deskmate_ui::{
    bind_main_window_keys, bind_perf_panel_keys, bind_text_input_keys, compute_tile_rects,
    FloatingPerfPanel, MainWindowCallbacks, PerfPanelCallbacks, StudioMainWindow,
};
use deskmate_ui_kit::QuietGlyphAssets;
use gpui::{
    actions, point, px, size, ActivationPolicy, AnyWindowHandle, App, AppContext, Bounds, Global,
    Menu, MenuItem, QuitMode, SystemMenuType, TitlebarOptions, Window, WindowBackgroundAppearance,
    WindowBounds, WindowHandle, WindowKind, WindowOptions,
};
use gpui_platform::application;
use raw_window_handle::HasWindowHandle;
use std::cell::RefCell;
use std::path::PathBuf;
use std::rc::Rc;
use std::sync::Arc;
use std::time::Duration;

actions!(
    deskmate_app,
    [ShowMainWindow, TogglePerfPanel, HideToTray, QuitApp]
);

struct SharedRuntime {
    state: gpui::Entity<AppState>,
    backend: Arc<dyn PlatformBackend>,
    config_path: Option<PathBuf>,
    main_window: Option<WindowHandle<StudioMainWindow>>,
    perf_window: Option<WindowHandle<FloatingPerfPanel>>,
    _tray: TrayMenuHandle,
}

impl Global for SharedRuntime {}

fn create_platform_backend() -> Arc<dyn PlatformBackend> {
    #[cfg(feature = "native-shim")]
    {
        match NativeHostBackend::new() {
            Ok(native) => return Arc::new(native),
            Err(err) => {
                if cfg!(all(target_os = "windows", feature = "real-backend")) {
                    eprintln!("无法启动桌伴副屏主控服务：{err}");
                    std::process::exit(1);
                }
                eprintln!("初始化 NativeHostBackend 失败，回退 MockHostBackend: {err}");
            }
        }
    }
    Arc::new(MockHostBackend::new())
}

fn fetch_and_apply_snapshot(
    backend: &dyn PlatformBackend,
    state: &mut AppState,
) -> Result<u64, String> {
    let (rev, json) = backend.fetch_state_json().map_err(|e| e.to_string())?;
    let snap = HostStateSnapshot::from_json(&json).map_err(|e| e.to_string())?;
    state.apply_host_snapshot(&snap);
    Ok(rev)
}

fn main() {
    #[cfg(all(target_os = "windows", feature = "real-backend"))]
    prepare_windows_host();
    let smoke_test = std::env::args().any(|a| a == "--smoke-test");
    #[cfg(target_os = "macos")]
    let list_displays = {
        let mut list_displays = false;
        for arg in std::env::args().skip(1) {
            match arg.as_str() {
                "--smoke-test" => {}
                "--list-displays" => list_displays = true,
                "--help" | "-h" => {
                    println!("DeskMate GPUI [--list-displays | --smoke-test]");
                    return;
                }
                _ if arg.starts_with("-psn_") => {}
                _ => {
                    eprintln!("DeskMate: unknown argument {arg}");
                    std::process::exit(2);
                }
            }
        }
        list_displays
    };

    let backend = create_platform_backend();
    let displays = backend
        .enumerate_displays()
        .unwrap_or_default()
        .into_iter()
        .map(|d| d.into_display_node())
        .collect::<Vec<_>>();

    #[cfg(target_os = "macos")]
    if list_displays {
        println!("Online displays:");
        for display in &displays {
            println!(
                "{}: {:.0}x{:.0}@{:.0}x",
                display.name, display.width, display.height, display.scale
            );
        }
        return;
    }

    let display_summary = displays
        .iter()
        .map(|d| format!("{} {:.0}x{:.0}@{:.0}x", d.name, d.width, d.height, d.scale))
        .collect::<Vec<_>>()
        .join(", ");

    // In --smoke-test mode keep config strictly in-memory so real user directory is never touched.
    let (config_path, initial_config) = if smoke_test {
        (None, ConfigV2::default())
    } else {
        let path = default_config_v2_path();
        if let Some(p) = path.as_deref() {
            let outcome = load_config_v2_with_outcome(p);
            for warning in outcome.warnings {
                eprintln!("{warning}");
            }
            if outcome.allow_overwrite {
                (path, outcome.config)
            } else {
                (None, outcome.config)
            }
        } else {
            (None, ConfigV2::default())
        }
    };

    let assets = QuietGlyphAssets::new();
    let svg_count = assets.count_available_svgs();

    if smoke_test {
        let init_rev = backend
            .fetch_state_json()
            .ok()
            .and_then(|(rev, json)| HostStateSnapshot::from_json(&json).ok().map(|_| rev))
            .unwrap_or(0);
        let cmd_ok = backend.exec_command("displays.refresh", "{}").is_ok();
        let mut state_dirty_seen = 0usize;
        while let Ok(ev) = backend.event_receiver().try_recv() {
            if matches!(ev, HostBackendEvent::StateDirty { .. }) {
                state_dirty_seen += 1;
            }
        }
        let after_rev = backend.fetch_state_json().map(|(r, _)| r).unwrap_or(0);
        println!(
            "[smoke-test] backend={} host_ffi_abi={} desktop_core_abi={} displays={} [{}] init_rev={} after_rev={} cmd_refresh_ok={} state_dirty_events={} svg_icons={}",
            backend.backend_name(),
            backend.abi_version(),
            deskmate_app::desktop_core_abi_version(),
            displays.len(),
            display_summary,
            init_rev,
            after_rev,
            cmd_ok,
            state_dirty_seen,
            svg_count,
        );
    }

    desktop_application(assets, smoke_test)
        .run(move |cx: &mut App| {
            bind_text_input_keys(cx);
            bind_main_window_keys(cx);
            bind_perf_panel_keys(cx);

            let sys_dark = matches!(
                cx.window_appearance(),
                gpui::WindowAppearance::Dark | gpui::WindowAppearance::VibrantDark
            );
            let backend_init = backend.clone();
            let is_mock_backend = backend.backend_name().starts_with("mock-");
            let state = cx.new(|_| {
                let mut st = if is_mock_backend {
                    AppState::from_config_demo(displays.clone(), initial_config)
                } else {
                    AppState::from_config(displays.clone(), initial_config)
                };
                st.system_is_dark = sys_dark;
                let _ = fetch_and_apply_snapshot(backend_init.as_ref(), &mut st);
                st
            });

            let config_writer = config_path.as_ref().and_then(|path| {
                match ConfigWriter::new(path.clone(), state.read(cx).config.clone()) {
                    Ok(writer) => Some(writer),
                    Err(err) => {
                        eprintln!("无法启动桌面配置写入线程：{err}");
                        None
                    }
                }
            });
            let config_writer = Rc::new(RefCell::new(config_writer));
            if config_writer.borrow().is_some() {
                let config_writer = config_writer.clone();
                cx.observe(&state, move |state, cx| {
                    if let Some(writer) = config_writer.borrow_mut().as_mut() {
                        writer.submit(&state.read(cx).config);
                    }
                })
                .detach();
            }

            let tray = TrayMenuHandle::create_native();
            if smoke_test {
                println!(
                    "[smoke-test] tray_available={} note={}",
                    tray.is_available(),
                    tray.status_note()
                );
            }

            let tray_rx = tray.command_receiver().clone();
            let backend_rx = backend.event_receiver().clone();

            cx.set_global(SharedRuntime {
                state: state.clone(),
                backend: backend.clone(),
                config_path,
                main_window: None,
                perf_window: None,
                _tray: tray,
            });

            register_app_actions(cx, smoke_test);
            set_app_menus(cx);

            let backend_on_quit = backend.clone();
            let state_on_quit = state.clone();
            cx.on_app_quit(move |cx| {
                // AppKit is already on the main thread. Finish native cleanup
                // before returning to GPUI or relying on shared handles to drop.
                if let Err(err) = backend_on_quit.shutdown() {
                    eprintln!("关闭主控后端失败：{err}");
                }
                if let Some(mut writer) = config_writer.borrow_mut().take() {
                    writer.submit(&state_on_quit.read(cx).config);
                    if let Err(err) = writer.flush() {
                        eprintln!("退出时保存桌面配置失败：{err}");
                    }
                }
                std::future::ready(())
            })
            .detach();

            cx.on_window_closed(|cx, closed_id| {
                let should_hide_dock = {
                    let rt = cx.global_mut::<SharedRuntime>();
                    let main_closed = rt
                        .main_window
                        .as_ref()
                        .is_some_and(|w| w.window_id() == closed_id);
                    let perf_closed = rt
                        .perf_window
                        .as_ref()
                        .is_some_and(|w| w.window_id() == closed_id);
                    if main_closed {
                        rt.main_window = None;
                    }
                    if perf_closed {
                        rt.perf_window = None;
                        let st = rt.state.clone();
                        st.update(cx, |s, cx| {
                            s.floating_panel_open = false;
                            s.sync_config_fields();
                            cx.notify();
                        });
                    }
                    main_closed
                };
                if should_hide_dock {
                    set_dock_hidden(cx, true);
                }
            })
            .detach();

            open_or_focus_main_window(cx);
            if smoke_test {
                open_perf_window(cx);
            }

            // Poll native tray commands & backend event stream without blocking UI thread.
            let backend_for_poll = backend.clone();
            let state_for_poll = state.clone();
            cx.spawn(async move |cx| loop {
                cx.background_executor()
                    .timer(Duration::from_millis(80))
                    .await;
                let mut tray_cmds = Vec::new();
                while let Ok(cmd) = tray_rx.try_recv() {
                    tray_cmds.push(cmd);
                }
                let mut backend_evs = Vec::new();
                while let Ok(ev) = backend_rx.try_recv() {
                    backend_evs.push(ev);
                }
                if tray_cmds.is_empty() && backend_evs.is_empty() {
                    continue;
                }
                cx.update(|cx| {
                    for cmd in tray_cmds {
                        match cmd {
                            TrayCommand::ShowMainWindow => reveal_main_window(cx, smoke_test),
                            TrayCommand::ToggleFloatingPanel => toggle_perf_window(cx),
                            TrayCommand::Quit => cx.quit(),
                        }
                    }
                    let mut need_snapshot = false;
                    let mut toast: Option<String> = None;
                    let mut perf_samples = Vec::new();
                    for ev in backend_evs {
                        match ev {
                            HostBackendEvent::StateDirty { .. } => need_snapshot = true,
                            HostBackendEvent::PerfSample(sample) => perf_samples.push(*sample),
                            HostBackendEvent::ClipboardToast { message, .. } => {
                                toast = Some(message);
                            }
                            HostBackendEvent::OpenUpdate => {
                                open_or_focus_main_window(cx);
                                if let Some(window) = cx.global::<SharedRuntime>().main_window {
                                    let _ = window.update(cx, |view, _, cx| {
                                        view.jump_to_settings_item(
                                            SettingsSection::General,
                                            Some("general.updates"),
                                            cx,
                                        );
                                    });
                                }
                            }
                            _ => {}
                        }
                    }
                    if need_snapshot || toast.is_some() || !perf_samples.is_empty() {
                        state_for_poll.update(cx, |st, cx| {
                            if need_snapshot {
                                let _ = fetch_and_apply_snapshot(backend_for_poll.as_ref(), st);
                            }
                            for sample in perf_samples {
                                st.perf_buffer.push(sample);
                            }
                            if let Some(msg) = toast.take() {
                                st.toast_message = Some(msg);
                            }
                            cx.notify();
                        });
                        if cfg!(target_os = "windows") && state_for_poll.read(cx).host_restart_requested {
                            cx.quit();
                        }
                    }
                });
            })
            .detach();

            if smoke_test {
                cx.spawn(async move |cx| {
                    // Allow initial layout + topology canvas bounds measurement frames.
                    cx.background_executor()
                        .timer(Duration::from_millis(250))
                        .await;
                    let (topo_info, scroll_before) = cx.update(|cx| {
                        let main_handle = cx.global::<SharedRuntime>().main_window;
                        let st = cx.global::<SharedRuntime>().state.read(cx).clone();
                        let vp_and_scroll = main_handle.and_then(|h| {
                            h.update(cx, |view, _, _| {
                                (
                                    view.topology_viewport_size(),
                                    view.settings_scroll_offset_y(),
                                )
                            })
                            .ok()
                        });
                        let (vp, before) = vp_and_scroll.unwrap_or((None, 0.0));
                        let (cw, ch) = vp.unwrap_or((0.0, 0.0));
                        let rects = compute_tile_rects(&st, cw as f64, ch as f64);
                        let all_inside = !rects.is_empty()
                            && cw > 10.0
                            && ch > 10.0
                            && rects.iter().all(|(_, _, x, y, w, h)| {
                                *x >= -1.0
                                    && *y >= -1.0
                                    && *x + *w <= cw + 1.0
                                    && *y + *h <= ch + 1.0
                            });
                        let desc = rects
                            .iter()
                            .map(|(_, name, x, y, w, h)| {
                                format!("{name}@({x:.0},{y:.0},{w:.0}x{h:.0})")
                            })
                            .collect::<Vec<_>>()
                            .join(" ");
                        let info = format!(
                            "topo_vp={cw:.0}x{ch:.0} tiles={} all_inside={all_inside} [{desc}]",
                            rects.len()
                        );
                        // Jump to Settings -> SystemDiagnostics to verify live ScrollHandle offset change.
                        if let Some(h) = main_handle {
                            let _ = h.update(cx, |view, _, cx| {
                                view.jump_to_settings_section(SettingsSection::SystemDiagnostics, cx);
                            });
                        }
                        (info, before)
                    });
                    // Wait two frames so Settings prepaint measures children and applies scroll_to_top_of_item.
                    cx.background_executor()
                        .timer(Duration::from_millis(220))
                        .await;
                    let (scroll_after, spy_section) = cx.update(|cx| {
                        let main_handle = cx.global::<SharedRuntime>().main_window;
                        let after = main_handle
                            .and_then(|h| {
                                h.update(cx, |view, _, _| view.settings_scroll_offset_y()).ok()
                            })
                            .unwrap_or(0.0);
                        let spy = main_handle
                            .and_then(|h| {
                                h.update(cx, |view, _, cx| view.test_scroll_spy_at(-1200.0, cx))
                                    .ok()
                            })
                            .unwrap_or(SettingsSection::General);
                        (after, spy)
                    });
                    cx.update(|cx| {
                        set_dock_hidden(cx, true);
                        set_dock_hidden(cx, false);
                        let (pin_on_lvl, pin_off_lvl) = cx
                            .global::<SharedRuntime>()
                            .perf_window
                            .and_then(|h| {
                                h.update(cx, |_, window, cx| {
                                    let saved = cx.global::<SharedRuntime>().state.read(cx).perf_pinned;
                                    let levels = HasWindowHandle::window_handle(window)
                                        .ok()
                                        .map(|wh| {
                                            let raw = wh.as_raw();
                                            let _ = set_native_window_topmost(raw, true);
                                            let on_lvl = get_native_window_level(raw).unwrap_or(-1);
                                            let _ = set_native_window_topmost(raw, false);
                                            let off_lvl = get_native_window_level(raw).unwrap_or(-1);
                                            let _ = set_native_window_topmost(raw, saved);
                                            (on_lvl, off_lvl)
                                        })
                                        .unwrap_or((-1, -1));
                                    levels
                                })
                                .ok()
                            })
                            .unwrap_or((-1, -1));
                        let pin_ok = pin_on_lvl == 3 && pin_off_lvl == 0;
                        let windows = cx.windows().len();
                        let st = cx.global::<SharedRuntime>().state.read(cx);
                        let perf_len = st.perf_buffer.len();
                        let accent = st.accent_preset.hex();
                        let (pw, ph) = st.perf_panel_size();
                        let rev = st.last_snapshot_revision;
                        let cfg_mem = cx.global::<SharedRuntime>().config_path.is_none();
                        println!("[smoke-test] {topo_info}");
                        println!(
                            "[smoke-test] settings_scroll_before={scroll_before:.1} settings_scroll_after={scroll_after:.1} scrolled={} scroll_spy={} spy_followed={} pin_topmost={} pin_level_on={pin_on_lvl} pin_level_off={pin_off_lvl}",
                            scroll_after < scroll_before - 10.0,
                            spy_section.label(),
                            spy_section != SettingsSection::General,
                            pin_ok
                        );
                        println!(
                            "[smoke-test] accent={accent} perf_size={pw:.0}x{ph:.0} snapshot_rev={rev} real_snap={} paired={} pending={} active={} screen_perm={} input_perm={} lan_ip={} lan_trusted={} config_in_memory={cfg_mem} dock_policy_toggle=ok active_windows={windows} perf_samples={perf_len} status=SMOKE_TEST_OK",
                            st.has_real_snapshot,
                            st.offline_devices().len(),
                            st.pending_devices().len(),
                            st.online_devices().len(),
                            st.screen_permission,
                            st.input_permission,
                            if st.lan_local_ip.is_empty() { "-" } else { st.lan_local_ip.as_str() },
                            st.lan_trusted_count,
                        );
                        cx.quit();
                    });
                })
                .detach();
            }
        });
}

#[cfg(all(target_os = "windows", feature = "real-backend"))]
fn prepare_windows_host() {
    use std::ffi::{c_char, CString};
    extern "C" {
        fn dm_host_windows_prepare(argc: i32, argv: *const *const c_char) -> i32;
    }
    let args: Vec<_> = std::env::args_os()
        .map(|arg| CString::new(arg.to_string_lossy().as_bytes()).expect("Windows argument"))
        .collect();
    let argv: Vec<_> = args.iter().map(|arg| arg.as_ptr()).collect();
    let result = unsafe { dm_host_windows_prepare(argv.len() as i32, argv.as_ptr()) };
    if result != -1 {
        std::process::exit(result);
    }
}

fn desktop_application(assets: QuietGlyphAssets, smoke_test: bool) -> gpui::Application {
    let app = application()
        .with_assets(assets)
        .with_quit_mode(QuitMode::Explicit);
    app.on_reopen(move |cx| {
        if cx.has_global::<SharedRuntime>() {
            reveal_main_window(cx, smoke_test);
        }
    });
    app
}

fn register_app_actions(cx: &mut App, smoke_test: bool) {
    cx.on_action(move |_: &ShowMainWindow, cx| reveal_main_window(cx, smoke_test));
    cx.on_action(|_: &TogglePerfPanel, cx| toggle_perf_window(cx));
    cx.on_action(|_: &HideToTray, cx| hide_main_to_tray(cx));
    cx.on_action(|_: &QuitApp, cx| cx.quit());
}

fn set_app_menus(cx: &mut App) {
    cx.set_menus([Menu::new("桌伴副屏").items([
        MenuItem::os_submenu("Services", SystemMenuType::Services),
        MenuItem::separator(),
        MenuItem::action("显示主窗口", ShowMainWindow),
        MenuItem::action("切换悬浮性能面板", TogglePerfPanel),
        MenuItem::action("隐藏到托盘", HideToTray),
        MenuItem::separator(),
        MenuItem::action("退出 桌伴副屏", QuitApp),
    ])]);
}

fn set_dock_hidden(cx: &mut App, hidden: bool) {
    cx.set_activation_policy(if hidden {
        ActivationPolicy::Accessory
    } else {
        ActivationPolicy::Regular
    });
    let backend = cx.global::<SharedRuntime>().backend.clone();
    let _ = backend.set_dock_policy(if hidden {
        DockPolicy::Accessory
    } else {
        DockPolicy::Regular
    });
    let st = cx.global::<SharedRuntime>().state.clone();
    st.update(cx, |s, cx| {
        s.dock_hidden = hidden;
        cx.notify();
    });
}

fn hide_main_to_tray(cx: &mut App) {
    let main_handle: Option<AnyWindowHandle> =
        cx.global::<SharedRuntime>().main_window.map(Into::into);
    if let Some(handle) = main_handle {
        let _ = handle.update(cx, |_, window: &mut Window, _| window.remove_window());
    }
    set_dock_hidden(cx, true);
}

fn reveal_main_window(cx: &mut App, smoke_test: bool) {
    open_or_focus_main_window(cx);
    if cfg!(all(target_os = "macos", feature = "real-backend")) && !smoke_test {
        let backend = &cx.global::<SharedRuntime>().backend;
        let _ = backend.exec_command("update.check_on_reopen", "{}");
    }
}

fn open_or_focus_main_window(cx: &mut App) {
    set_dock_hidden(cx, false);
    cx.activate(true);

    if let Some(existing) = cx.global::<SharedRuntime>().main_window {
        if existing
            .update(cx, |_, window, _| window.activate_window())
            .is_ok()
        {
            return;
        }
        cx.global_mut::<SharedRuntime>().main_window = None;
    }

    let state = cx.global::<SharedRuntime>().state.clone();
    let backend_cmd = cx.global::<SharedRuntime>().backend.clone();
    let backend_layout = cx.global::<SharedRuntime>().backend.clone();
    // Match original macOS Oink HostWindow dimensions (`minWidth: 900, minHeight: 560`).
    let window_size = size(px(1020.0), px(660.0));
    let bounds = Bounds::centered(None, window_size, cx);

    let titlebar = TitlebarOptions {
        title: Some("桌伴副屏".into()),
        appears_transparent: true,
        #[cfg(target_os = "macos")]
        traffic_light_position: Some(point(px(14.0), px(15.0))),
        #[cfg(not(target_os = "macos"))]
        traffic_light_position: None,
    };

    let options = WindowOptions {
        window_bounds: Some(WindowBounds::Windowed(bounds)),
        window_min_size: Some(size(px(900.0), px(560.0))),
        titlebar: Some(titlebar),
        window_background: WindowBackgroundAppearance::Opaque,
        focus: true,
        show: true,
        kind: WindowKind::Normal,
        ..Default::default()
    };

    let task = cx.open_window(options, move |window, cx| {
        let b_cmd = backend_cmd.clone();
        let b_lay = backend_layout.clone();
        let command_cx = cx.to_async();
        let command_state = state.clone();
        cx.new(|cx| {
            StudioMainWindow::new(
                state.clone(),
                MainWindowCallbacks {
                    on_toggle_perf_panel: Rc::new(|_, cx| toggle_perf_window(cx)),
                    on_hide_to_tray: Rc::new(|_, cx| hide_main_to_tray(cx)),
                    on_exec_command: Rc::new(move |cmd, args| {
                        if let Err(err) = b_cmd.exec_command(cmd, args) {
                            // `diagnostics.refresh` is best-effort (unsupported on some shims);
                            // avoid spamming a failure toast when navigating into SystemDiagnostics.
                            if cmd == CMD_DIAGNOSTICS_REFRESH {
                                let err_text = err.to_string();
                                let unsupported = err_text.contains(&format!(
                                    "failed: {}",
                                    deskmate_platform::ffi::DM_HOST_ERR_NOT_SUPPORTED
                                ));
                                if !unsupported {
                                    eprintln!("{err}");
                                }
                                return false;
                            }
                            eprintln!("{err}");
                            // `lan.clear_trusted` updates toast and retry state synchronously
                            // from the returned boolean so the user gets immediate feedback.
                            if cmd == "lan.clear_trusted" {
                                return false;
                            }
                            let message = match cmd {
                                "touch.set_mode" => "设置触控模式失败",
                                "touch.set_gesture_mode" => "设置多指手势失败",
                                "usb_net.set_routing_mode" => "设置 USB 网络路由失败",
                                "usb_net.retry_persist" => "重试保存 USB 网络配置失败",
                                "session.set_mirror_source" => "设置目标显示器失败",
                                "device.set_manual_only" => "设置设备连接策略失败",
                                _ => "操作失败",
                            };
                            let state = command_state.clone();
                            command_cx
                                .spawn(async move |cx| {
                                    cx.update(|cx| {
                                        state.update(cx, |s, cx| {
                                            s.toast_message = Some(message.to_string());
                                            cx.notify();
                                        });
                                    });
                                })
                                .detach();
                            return false;
                        }
                        true
                    }),
                    on_apply_layout: Rc::new(move |topo| {
                        let placements: Vec<DisplayPlacement> = topo
                            .displays()
                            .iter()
                            .map(|d| DisplayPlacement {
                                display_id: d.id,
                                origin_x: d.x.round() as i32,
                                origin_y: d.y.round() as i32,
                                is_primary: d.is_primary,
                            })
                            .collect();
                        let _ = b_lay.apply_display_layout(&placements);
                    }),
                },
                window,
                cx,
            )
        })
    });
    cx.spawn(async move |cx| match task.await {
        Ok(handle) => {
            cx.update(|cx| {
                cx.global_mut::<SharedRuntime>().main_window = Some(handle);
            });
        }
        Err(err) => {
            eprintln!("打开主窗口失败: {err:#}");
        }
    })
    .detach();
}

fn current_perf_size(cx: &App) -> gpui::Size<gpui::Pixels> {
    let (w, h) = cx
        .global::<SharedRuntime>()
        .state
        .read(cx)
        .perf_panel_size();
    size(px(w), px(h))
}

fn toggle_perf_window(cx: &mut App) {
    let existing = cx.global::<SharedRuntime>().perf_window;
    if let Some(handle) = existing {
        let _ = handle.update(cx, |_, window, _| window.remove_window());
        cx.global_mut::<SharedRuntime>().perf_window = None;
        let st = cx.global::<SharedRuntime>().state.clone();
        st.update(cx, |s, cx| {
            s.floating_panel_open = false;
            s.sync_config_fields();
            cx.notify();
        });
    } else {
        open_perf_window(cx);
    }
}

fn open_perf_window(cx: &mut App) {
    if let Some(existing) = cx.global::<SharedRuntime>().perf_window {
        if existing.update(cx, |_, _, _| {}).is_ok() {
            return;
        }
        cx.global_mut::<SharedRuntime>().perf_window = None;
    }

    let state = cx.global::<SharedRuntime>().state.clone();
    let panel_size = current_perf_size(cx);
    let bounds = Bounds::new(point(px(64.0), px(88.0)), panel_size);

    let options = WindowOptions {
        window_bounds: Some(WindowBounds::Windowed(bounds)),
        titlebar: None,
        window_background: WindowBackgroundAppearance::Transparent,
        focus: false,
        show: true,
        is_movable: true,
        is_resizable: false,
        is_minimizable: false,
        // Use plain `WindowKind::Normal` (NOT `PopUp` / `NSPanel`) so `NSWindow.level`
        // switches cleanly between `NSFloatingWindowLevel (3)` and `NSNormalWindowLevel (0)`.
        kind: WindowKind::Normal,
        ..Default::default()
    };

    let state_for_flag = state.clone();
    let task = cx.open_window(options, move |window, cx| {
        let st_close = state.clone();
        let st_mini = state.clone();
        let st_details = state.clone();
        let st_pin = state.clone();
        let initial_pinned = state.read(cx).perf_pinned;
        if let Ok(wh) = HasWindowHandle::window_handle(window) {
            let _ = set_native_window_topmost(wh.as_raw(), initial_pinned);
        }
        cx.new(|cx| {
            FloatingPerfPanel::new(
                state.clone(),
                PerfPanelCallbacks {
                    on_close: Rc::new(move |window, cx| {
                        st_close.update(cx, |s, cx| {
                            s.floating_panel_open = false;
                            s.sync_config_fields();
                            cx.notify();
                        });
                        window.remove_window();
                    }),
                    on_toggle_mini: Rc::new(move |window, cx| {
                        let (w, h) = st_mini.update(cx, |s, cx| {
                            s.perf_mini_mode = !s.perf_mini_mode;
                            s.sync_config_fields();
                            cx.notify();
                            perf_panel_size(s.perf_mini_mode, s.perf_details_expanded)
                        });
                        window.resize(size(px(w), px(h)));
                    }),
                    on_toggle_details: Rc::new(move |window, cx| {
                        let (w, h) = st_details.update(cx, |s, cx| {
                            s.perf_details_expanded = !s.perf_details_expanded;
                            s.sync_config_fields();
                            cx.notify();
                            perf_panel_size(s.perf_mini_mode, s.perf_details_expanded)
                        });
                        window.resize(size(px(w), px(h)));
                    }),
                    on_toggle_pin: Rc::new(move |window, cx| {
                        let pinned = st_pin.update(cx, |s, cx| {
                            s.perf_pinned = !s.perf_pinned;
                            s.sync_config_fields();
                            cx.notify();
                            s.perf_pinned
                        });
                        if let Ok(wh) = HasWindowHandle::window_handle(window) {
                            let _ = set_native_window_topmost(wh.as_raw(), pinned);
                        }
                    }),
                },
                window,
                cx,
            )
        })
    });
    cx.spawn(async move |cx| match task.await {
        Ok(handle) => {
            cx.update(|cx| {
                let pinned = state_for_flag.read(cx).perf_pinned;
                let _ = handle.update(cx, |_, window, _| {
                    if let Ok(wh) = HasWindowHandle::window_handle(window) {
                        let _ = set_native_window_topmost(wh.as_raw(), pinned);
                    }
                });
                cx.global_mut::<SharedRuntime>().perf_window = Some(handle);
                state_for_flag.update(cx, |s, cx| {
                    s.floating_panel_open = true;
                    s.sync_config_fields();
                    cx.notify();
                });
            });
        }
        Err(err) => {
            eprintln!("打开悬浮性能面板失败: {err:#}");
        }
    })
    .detach();
}
