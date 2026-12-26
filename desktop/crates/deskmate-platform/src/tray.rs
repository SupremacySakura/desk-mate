//! Cross-platform lightweight native tray menu abstraction.
//!
//! Design decision (D4): system tray / menu bar status item stays strictly
//! native and lightweight (macOS `NSStatusItem` / `NSMenu`, Windows
//! `Shell_NotifyIconW` native menu) with 3 actions:
//!   - 显示主窗口
//!   - 切换悬浮性能面板
//!   - 退出

use crossbeam_channel::{bounded, Receiver};

pub const MENU_ID_SHOW_MAIN: &str = "deskmate.tray.show_main";
pub const MENU_ID_TOGGLE_PERF: &str = "deskmate.tray.toggle_perf";
pub const MENU_ID_QUIT: &str = "deskmate.tray.quit";

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TrayCommand {
    ShowMainWindow,
    ToggleFloatingPanel,
    Quit,
}

impl TrayCommand {
    pub fn from_menu_id(id: &str) -> Option<Self> {
        match id {
            MENU_ID_SHOW_MAIN => Some(Self::ShowMainWindow),
            MENU_ID_TOGGLE_PERF => Some(Self::ToggleFloatingPanel),
            MENU_ID_QUIT => Some(Self::Quit),
            _ => None,
        }
    }
}

/// Holds the active native tray icon (dropping it removes the icon from the
/// OS status area) plus a non-blocking command receiver polled by GPUI.
pub struct TrayMenuHandle {
    commands: Receiver<TrayCommand>,
    #[cfg(any(target_os = "macos", target_os = "windows"))]
    _tray: Option<tray_icon::TrayIcon>,
    available: bool,
    status_note: String,
}

impl TrayMenuHandle {
    pub fn is_available(&self) -> bool {
        self.available
    }

    pub fn status_note(&self) -> &str {
        &self.status_note
    }

    pub fn command_receiver(&self) -> &Receiver<TrayCommand> {
        &self.commands
    }

    pub fn try_recv(&self) -> Option<TrayCommand> {
        self.commands.try_recv().ok()
    }

    /// Creates a no-op tray handle (used in `--smoke-test` or headless sessions).
    pub fn unavailable(reason: impl Into<String>) -> Self {
        let (_tx, rx) = bounded(1);
        Self {
            commands: rx,
            #[cfg(any(target_os = "macos", target_os = "windows"))]
            _tray: None,
            available: false,
            status_note: reason.into(),
        }
    }

    /// Builds the native tray icon and attaches a lightweight context menu.
    ///
    /// Must be called on the main UI thread after the OS application event
    /// loop has initialized (for example inside GPUI's `application().run(...)`
    /// callback).
    #[cfg(any(target_os = "macos", target_os = "windows"))]
    pub fn create_native() -> Self {
        use tray_icon::menu::{Menu, MenuEvent, MenuItem, PredefinedMenuItem};
        use tray_icon::{Icon, TrayIconBuilder};

        let menu = Menu::new();
        let show_item = MenuItem::with_id(MENU_ID_SHOW_MAIN, "显示主窗口", true, None);
        let perf_item = MenuItem::with_id(MENU_ID_TOGGLE_PERF, "切换悬浮性能面板", true, None);
        let sep = PredefinedMenuItem::separator();
        let quit_item = MenuItem::with_id(MENU_ID_QUIT, "退出", true, None);

        if let Err(err) = menu
            .append(&show_item)
            .and_then(|_| menu.append(&perf_item))
            .and_then(|_| menu.append(&sep))
            .and_then(|_| menu.append(&quit_item))
        {
            return Self::unavailable(format!("构建原生托盘菜单失败: {err}"));
        }

        let icon = match build_template_tray_icon() {
            Ok(icon) => icon,
            Err(err) => return Self::unavailable(format!("生成托盘图标失败: {err}")),
        };

        let icon_result = Icon::from_rgba(icon.0, icon.1, icon.2);
        let icon = match icon_result {
            Ok(icon) => icon,
            Err(err) => return Self::unavailable(format!("初始化托盘图标失败: {err}")),
        };

        let builder = TrayIconBuilder::new()
            .with_menu(Box::new(menu))
            .with_tooltip("DeskMate 桌伴副屏");
        #[cfg(target_os = "macos")]
        let builder = builder.with_icon_templated(icon);
        #[cfg(not(target_os = "macos"))]
        let builder = builder.with_icon(icon);

        match builder.build() {
            Ok(tray) => {
                let (tx, rx) = bounded(32);
                let _ = std::thread::Builder::new()
                    .name("deskmate-tray-events".into())
                    .spawn(move || {
                        let event_rx = MenuEvent::receiver();
                        while let Ok(ev) = event_rx.recv() {
                            if let Some(cmd) = TrayCommand::from_menu_id(ev.id().as_ref()) {
                                if tx.send(cmd).is_err() {
                                    break;
                                }
                            }
                        }
                    });
                Self {
                    commands: rx,
                    _tray: Some(tray),
                    available: true,
                    status_note: "tray-icon 原生托盘已就绪".to_string(),
                }
            }
            Err(err) => Self::unavailable(format!("创建原生托盘失败: {err}")),
        }
    }

    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    pub fn create_native() -> Self {
        Self::unavailable("当前平台未启用原生托盘 backend")
    }
}

/// Generates a minimal 18x18 monochrome RGBA dual-display silhouette for the
/// macOS template status bar icon / Windows notification area icon.
#[cfg(any(target_os = "macos", target_os = "windows"))]
fn build_template_tray_icon() -> Result<(Vec<u8>, u32, u32), &'static str> {
    let size: u32 = 18;
    let mut rgba = vec![0u8; (size * size * 4) as usize];

    let mut set_px = |x: u32, y: u32, alpha: u8| {
        if x < size && y < size {
            let idx = ((y * size + x) * 4) as usize;
            rgba[idx] = 255;
            rgba[idx + 1] = 255;
            rgba[idx + 2] = 255;
            rgba[idx + 3] = alpha;
        }
    };

    // Primary monitor outline (x: 1..12, y: 3..13)
    for x in 1..=12 {
        set_px(x, 3, 255);
        set_px(x, 12, 255);
    }
    for y in 3..=12 {
        set_px(1, y, 255);
        set_px(12, y, 255);
    }
    // Stand
    for x in 5..=8 {
        set_px(x, 14, 255);
    }
    set_px(6, 13, 255);
    set_px(7, 13, 255);

    // Secondary companion display (x: 13..16, y: 5..14)
    for x in 13..=16 {
        set_px(x, 5, 220);
        set_px(x, 14, 220);
    }
    for y in 5..=14 {
        set_px(13, y, 220);
        set_px(16, y, 220);
    }

    Ok((rgba, size, size))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn maps_menu_ids_to_tray_commands() {
        assert_eq!(
            TrayCommand::from_menu_id(MENU_ID_SHOW_MAIN),
            Some(TrayCommand::ShowMainWindow)
        );
        assert_eq!(
            TrayCommand::from_menu_id(MENU_ID_TOGGLE_PERF),
            Some(TrayCommand::ToggleFloatingPanel)
        );
        assert_eq!(
            TrayCommand::from_menu_id(MENU_ID_QUIT),
            Some(TrayCommand::Quit)
        );
        assert_eq!(TrayCommand::from_menu_id("unknown"), None);
    }
}
