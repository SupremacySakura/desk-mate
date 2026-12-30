use deskmate_app::{AppState, NavMode, SettingsSection};
use deskmate_ui::text_input::Submit;
use deskmate_ui::{
    bind_main_window_keys, bind_text_input_keys, MainWindowCallbacks, StudioMainWindow,
    StudioTextInput,
};
use gpui::{
    point, px, size, AppContext, AsyncApp, Bounds, Entity, EntityInputHandler, Focusable,
    WeakEntity, WindowBackgroundAppearance, WindowBounds, WindowHandle, WindowKind, WindowOptions,
};
use std::cell::RefCell;
use std::rc::Rc;
use std::time::Duration;

fn make_callbacks(commands: Rc<RefCell<Vec<(String, String)>>>) -> MainWindowCallbacks {
    MainWindowCallbacks {
        on_toggle_perf_panel: Rc::new(|_, _| {}),
        on_hide_to_tray: Rc::new(|_, _| {}),
        on_exec_command: Rc::new(move |cmd, args| {
            commands.borrow_mut().push((cmd.to_string(), args.to_string()));
            true
        }),
        on_apply_layout: Rc::new(|_| {}),
    }
}

async fn open_hidden_main_window(
    state: Entity<AppState>,
    commands: Rc<RefCell<Vec<(String, String)>>>,
    cx: &mut AsyncApp,
) -> (WindowHandle<StudioMainWindow>, WeakEntity<StudioMainWindow>) {
    let bounds = Bounds::new(point(px(0.0), px(0.0)), size(px(1020.0), px(660.0)));
    let options = WindowOptions {
        window_bounds: Some(WindowBounds::Windowed(bounds)),
        window_background: WindowBackgroundAppearance::Opaque,
        focus: false,
        show: false,
        kind: WindowKind::Normal,
        ..Default::default()
    };
    let task = cx.update(|cx| {
        cx.open_window(options, move |window, cx| {
            cx.new(|cx| StudioMainWindow::new(state.clone(), make_callbacks(commands), window, cx))
        })
    });
    let handle = task.await.expect("open hidden StudioMainWindow");
    let weak = handle
        .update(cx, |_, _, cx| cx.entity().downgrade())
        .expect("read StudioMainWindow handle");
    (handle, weak)
}

async fn yield_frames(cx: &mut gpui::AsyncApp, count: usize) {
    for _ in 0..count {
        cx.background_executor()
            .timer(Duration::from_millis(16))
            .await;
    }
}

fn main() {
    let app = gpui_platform::headless();
    app.run(move |cx| {
        bind_text_input_keys(cx);
        bind_main_window_keys(cx);

        cx.spawn(async move |cx| {
            // ================================================================
            // Test 1: P0-01 Search Enter submit (no reentrancy panic + jump)
            // ================================================================
            {
                let cmds = Rc::new(RefCell::new(Vec::new()));
                let state = cx.update(|cx| {
                    cx.new(|_| {
                        let mut s = AppState::new_demo(vec![]);
                        s.nav_mode = NavMode::Settings;
                        s.settings_section = SettingsSection::Input;
                        s
                    })
                });
                let (win, _weak) = open_hidden_main_window(state.clone(), cmds, cx).await;

                yield_frames(cx, 2).await;
                win.update(cx, |view, window, cx| {
                    let search = view.search_input().clone();
                    let focus = search.focus_handle(cx);
                    focus.focus(window, cx);
                    search.update(cx, |input, cx| {
                        input.replace_text_in_range(None, "登录时打开", window, cx);
                    });
                    window.refresh();
                })
                .expect("type search query");
                yield_frames(cx, 2).await;

                win.update(cx, |view, window, cx| {
                    let search = view.search_input().clone();
                    search.focus_handle(cx).focus(window, cx);
                    window.dispatch_action(Box::new(Submit), cx);
                })
                .expect("dispatch Submit on search_input");
                yield_frames(cx, 3).await;

                let (nav, sec, focused_item) = state.read_with(cx, |s, _| {
                    (
                        s.nav_mode,
                        s.settings_section,
                        s.focused_setting_item_id.clone(),
                    )
                });
                assert_eq!(nav, NavMode::Settings, "search submit must enter Settings");
                assert_eq!(
                    sec,
                    SettingsSection::General,
                    "search submit must jump to General section"
                );
                assert_eq!(
                    focused_item.as_deref(),
                    Some("general.launch_login"),
                    "search submit must focus general.launch_login"
                );

                let _ = win.update(cx, |_, window, _| window.remove_window());
                yield_frames(cx, 2).await;
                println!("test p0_01_search_enter_jumps_without_panic ... ok");
            }

            // ================================================================
            // Test 2: P0-01 Rename Enter submit (no reentrancy panic + commit)
            // ================================================================
            {
                let cmds = Rc::new(RefCell::new(Vec::new()));
                let state = cx.update(|cx| cx.new(|_| AppState::new_demo(vec![])));
                let dev_id = state.update(cx, |s, cx| {
                    let id = s
                        .devices
                        .first()
                        .expect("demo state must include a device")
                        .id
                        .clone();
                    s.renaming_device_id = Some(id.clone());
                    s.rename_draft = String::new();
                    cx.notify();
                    id
                });
                let (win, _weak) = open_hidden_main_window(state.clone(), cmds.clone(), cx).await;
                yield_frames(cx, 2).await;

                win.update(cx, |view, window, cx| {
                    let rename = view.rename_input().clone();
                    rename.focus_handle(cx).focus(window, cx);
                    rename.update(cx, |input, cx| {
                        input.set_content("", cx);
                        input.replace_text_in_range(None, "客厅副屏", window, cx);
                    });
                })
                .expect("type rename text");
                yield_frames(cx, 2).await;

                win.update(cx, |view, window, cx| {
                    let rename = view.rename_input().clone();
                    rename.focus_handle(cx).focus(window, cx);
                    window.dispatch_action(Box::new(Submit), cx);
                })
                .expect("dispatch Submit on rename_input");
                yield_frames(cx, 3).await;

                {
                    let recorded = cmds.borrow();
                    assert!(
                        recorded.iter().any(|(cmd, args)| {
                            cmd == "device.rename"
                                && args.contains(&dev_id)
                                && args.contains("客厅副屏")
                        }),
                        "expected device.rename command with new name, got: {:?}",
                        *recorded
                    );
                }

                let (renaming, display_name) = state.read_with(cx, |s, _| {
                    let name = s
                        .devices
                        .iter()
                        .find(|d| d.id == dev_id)
                        .map(|d| d.name.clone())
                        .unwrap_or_default();
                    (s.renaming_device_id.clone(), name)
                });
                assert!(renaming.is_none(), "rename submit must exit rename mode");
                assert_eq!(display_name, "客厅副屏");

                let cleared = win
                    .update(cx, |view, _, cx| {
                        view.rename_input().read(cx).content().to_string()
                    })
                    .expect("read rename_input content");
                assert!(
                    cleared.is_empty(),
                    "state observer must clear rename_input after commit, got '{cleared}'"
                );

                let _ = win.update(cx, |_, window, _| window.remove_window());
                yield_frames(cx, 2).await;
                println!("test p0_01_rename_enter_commits_without_panic ... ok");
            }

            // ================================================================
            // Test 3: P0-01 IME guard (Enter suppressed while composing)
            // ================================================================
            {
                let submitted = Rc::new(RefCell::new(0usize));
                let submitted_cb = submitted.clone();
                let input_slot: Rc<RefCell<Option<Entity<StudioTextInput>>>> =
                    Rc::new(RefCell::new(None));
                let slot_fill = input_slot.clone();
                let bounds = Bounds::new(point(px(0.0), px(0.0)), size(px(320.0), px(80.0)));
                let options = WindowOptions {
                    window_bounds: Some(WindowBounds::Windowed(bounds)),
                    focus: false,
                    show: false,
                    kind: WindowKind::Normal,
                    ..Default::default()
                };
                let task = cx.update(|cx| {
                    cx.open_window(options, move |window, cx| {
                        let entity = cx.new(|cx| {
                            let mut input = StudioTextInput::new("", "placeholder", cx);
                            input.set_on_submit(move |_, _, _| {
                                *submitted_cb.borrow_mut() += 1;
                            });
                            input
                        });
                        entity.focus_handle(cx).focus(window, cx);
                        *slot_fill.borrow_mut() = Some(entity.clone());
                        entity
                    })
                });
                let win = task.await.expect("open hidden IME test window");
                yield_frames(cx, 2).await;

                win.update(cx, |input, window, cx| {
                    input.focus_handle(cx).focus(window, cx);
                    input.replace_and_mark_text_in_range(None, "denglu", None, window, cx);
                    assert_eq!(input.marked_text(), Some("denglu"));
                    window.dispatch_action(Box::new(Submit), cx);
                })
                .expect("dispatch Submit during IME composition");
                yield_frames(cx, 3).await;
                assert_eq!(
                    *submitted.borrow(),
                    0,
                    "Enter must NOT submit while IME marked_range is active"
                );

                win.update(cx, |input, window, cx| {
                    input.focus_handle(cx).focus(window, cx);
                    input.replace_text_in_range(None, "登录", window, cx);
                    assert_eq!(input.marked_text(), None);
                    window.dispatch_action(Box::new(Submit), cx);
                })
                .expect("dispatch Submit after IME commit");
                yield_frames(cx, 3).await;
                assert_eq!(
                    *submitted.borrow(),
                    1,
                    "Enter must submit once after IME composition commits"
                );

                drop(input_slot.borrow_mut().take());
                let _ = win.update(cx, |_, window, _| window.remove_window());
                yield_frames(cx, 2).await;
                println!("test p0_01_ime_guard_suppresses_submit_while_composing ... ok");
            }

            // ================================================================
            // Test 4: P0-02 Close/reopen lifecycle (no leak, bounded notifies)
            // ================================================================
            {
                let cmds = Rc::new(RefCell::new(Vec::new()));
                let state = cx.update(|cx| cx.new(|_| AppState::new_demo(vec![])));
                let (win1, weak_win1) =
                    open_hidden_main_window(state.clone(), cmds.clone(), cx).await;
                yield_frames(cx, 2).await;
                assert!(
                    weak_win1.upgrade().is_some(),
                    "window 1 must be alive before close"
                );

                let _ = win1.update(cx, |_, window, _| window.remove_window());
                let _ = win1;
                yield_frames(cx, 4).await;
                assert!(
                    weak_win1.upgrade().is_none(),
                    "window 1 StudioMainWindow leaked after remove_window() (strong ref cycle)"
                );

                let notify_count = Rc::new(RefCell::new(0usize));
                let notify_counter = notify_count.clone();
                let _sub = cx.update(|cx| {
                    cx.observe(&state, move |_, _| {
                        *notify_counter.borrow_mut() += 1;
                    })
                });

                let (win2, weak_win2) = open_hidden_main_window(state.clone(), cmds, cx).await;
                yield_frames(cx, 2).await;
                *notify_count.borrow_mut() = 0;

                win2.update(cx, |view, window, cx| {
                    let search = view.search_input().clone();
                    search.focus_handle(cx).focus(window, cx);
                    search.update(cx, |input, cx| {
                        input.replace_text_in_range(None, "启动", window, cx);
                    });
                })
                .expect("type query in window 2 search_input");
                yield_frames(cx, 5).await;

                let count = *notify_count.borrow();
                assert!(
                    count <= 5,
                    "AppState notification count spiked to {count} (expected <= 5, infinite loop?)"
                );
                let query = state.read_with(cx, |s, _| s.settings_search_query.clone());
                assert_eq!(query, "启动");

                let _ = win2.update(cx, |_, window, _| window.remove_window());
                let _ = win2;
                yield_frames(cx, 4).await;
                assert!(
                    weak_win2.upgrade().is_none(),
                    "window 2 StudioMainWindow leaked after remove_window()"
                );
                println!("test p0_02_window_close_reopen_no_leak_bounded_notifies ({count} notifies) ... ok");
            }

            // ================================================================
            // Test 4: P0-05 lan.clear_trusted failure preserves retry state
            // ================================================================
            {
                use deskmate_ui::settings_pane::{
                    apply_clear_lan_trusted_result, should_show_clear_lan_trusted_button,
                    LAN_CLEAR_TRUSTED_PERSIST_FAILED_TOAST, LAN_CLEAR_TRUSTED_SUCCESS_TOAST,
                };
                use std::cell::Cell;

                let state = cx.update(|cx| {
                    cx.new(|_| {
                        let mut s = AppState::new_demo(vec![]);
                        s.lan_trusted_count = 2;
                        s
                    })
                });
                let persist_failed = Rc::new(Cell::new(false));
                let fail_flag = Rc::clone(&persist_failed);
                let cmd_calls = Rc::new(RefCell::new(Vec::new()));
                let calls_cb = Rc::clone(&cmd_calls);
                let next_ok = Rc::new(Cell::new(false));
                let ok_cb = Rc::clone(&next_ok);
                let exec_cb: deskmate_ui::main_window::BackendCommandCallback =
                    Rc::new(move |cmd, args| {
                        calls_cb.borrow_mut().push((cmd.to_string(), args.to_string()));
                        ok_cb.get()
                    });

                let ok1 = exec_cb("lan.clear_trusted", "{}");
                cx.update(|cx| {
                    state.update(cx, |s, _| {
                        apply_clear_lan_trusted_result(s, &fail_flag, ok1);
                    });
                });
                assert!(persist_failed.get());
                let (cnt1, toast1) = state.read_with(cx, |s, _| {
                    (s.lan_trusted_count, s.toast_message.clone())
                });
                assert_eq!(cnt1, 2);
                assert_eq!(toast1.as_deref(), Some(LAN_CLEAR_TRUSTED_PERSIST_FAILED_TOAST));
                assert!(should_show_clear_lan_trusted_button(0, persist_failed.get()));

                next_ok.set(true);
                let ok2 = exec_cb("lan.clear_trusted", "{}");
                cx.update(|cx| {
                    state.update(cx, |s, _| {
                        apply_clear_lan_trusted_result(s, &fail_flag, ok2);
                    });
                });
                assert!(!persist_failed.get());
                let (cnt2, toast2) = state.read_with(cx, |s, _| {
                    (s.lan_trusted_count, s.toast_message.clone())
                });
                assert_eq!(cnt2, 0);
                assert_eq!(toast2.as_deref(), Some(LAN_CLEAR_TRUSTED_SUCCESS_TOAST));
                assert!(!should_show_clear_lan_trusted_button(0, persist_failed.get()));
                assert_eq!(cmd_calls.borrow().len(), 2);
                println!("test p0_05_lan_clear_trusted_failure_and_retry ... ok");
            }

            // ================================================================
            // Test 6: P1-06 usb_net config persistence retry flow
            // ================================================================
            {
                use deskmate_app::HostStateSnapshot;
                use deskmate_ui::settings_pane::{
                    should_show_usb_net_persist_retry, usb_net_persist_error_message,
                };

                let cmds = Rc::new(RefCell::new(Vec::new()));
                let state = cx.update(|cx| {
                    cx.new(|_| {
                        let mut s = AppState::new_demo(vec![]);
                        s.nav_mode = NavMode::Settings;
                        s.settings_section = SettingsSection::Connection;
                        s.host_platform = "macos".to_string();
                        s
                    })
                });
                let unpersisted = HostStateSnapshot::from_json(
                    r#"{
                        "schema_version": 2,
                        "revision": 10,
                        "platform": "macos",
                        "status": { "guidance": "打开设备上的桌伴副屏" },
                        "usb_net": {
                            "supported": true,
                            "installed": true,
                            "enabled": true,
                            "routing_mode": "direct_only",
                            "config_persisted": false,
                            "config_persist_error": "EACCES"
                        }
                    }"#,
                )
                .expect("parse unpersisted usb_net snapshot");
                cx.update(|cx| {
                    state.update(cx, |s, cx| {
                        s.apply_host_snapshot(&unpersisted);
                        cx.notify();
                    });
                });

                let (installed, persisted, err_text) = state.read_with(cx, |s, _| {
                    (
                        s.usb_net_installed,
                        s.usb_net_config_persisted,
                        s.usb_net_config_persist_error.clone(),
                    )
                });
                assert!(installed);
                assert!(!persisted);
                assert_eq!(err_text, "EACCES");
                assert!(should_show_usb_net_persist_retry(installed, persisted));
                assert!(usb_net_persist_error_message(&err_text).contains("EACCES"));

                let (win, _weak) = open_hidden_main_window(state.clone(), cmds.clone(), cx).await;
                yield_frames(cx, 2).await;

                // Verify the command callback contract for usb_net.retry_persist.
                let cb = make_callbacks(cmds.clone());
                assert!((cb.on_exec_command)("usb_net.retry_persist", "{}"));
                assert!(
                    cmds.borrow()
                        .iter()
                        .any(|(cmd, args)| cmd == "usb_net.retry_persist" && args == "{}"),
                    "expected usb_net.retry_persist command call, got: {:?}",
                    *cmds.borrow()
                );

                // Applying a persisted snapshot clears the retry state cleanly.
                let persisted_snap = HostStateSnapshot::from_json(
                    r#"{
                        "schema_version": 2,
                        "revision": 11,
                        "platform": "macos",
                        "status": { "guidance": "打开设备上的桌伴副屏" },
                        "usb_net": {
                            "supported": true,
                            "installed": true,
                            "enabled": true,
                            "routing_mode": "direct_only",
                            "config_persisted": true,
                            "config_persist_error": ""
                        }
                    }"#,
                )
                .expect("parse persisted usb_net snapshot");
                cx.update(|cx| {
                    state.update(cx, |s, cx| {
                        s.apply_host_snapshot(&persisted_snap);
                        cx.notify();
                    });
                });
                yield_frames(cx, 2).await;

                let (installed2, persisted2, err_text2) = state.read_with(cx, |s, _| {
                    (
                        s.usb_net_installed,
                        s.usb_net_config_persisted,
                        s.usb_net_config_persist_error.clone(),
                    )
                });
                assert!(installed2);
                assert!(persisted2);
                assert!(err_text2.is_empty());
                assert!(!should_show_usb_net_persist_retry(installed2, persisted2));

                let _ = win.update(cx, |_, window, _| window.remove_window());
                yield_frames(cx, 2).await;
                println!("test p1_06_usb_net_config_persist_retry_flow ... ok");
            }

            std::process::exit(0);
        })
        .detach();
    });
}
