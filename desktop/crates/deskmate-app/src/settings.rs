use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum NavMode {
    #[default]
    Devices,
    Add,
    Settings,
}

/// Exact 10 `OinkSettingsSection` entries from `apps/macos-host/Sources/OinkTheme.swift`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum SettingsSection {
    #[default]
    General,
    Appearance,
    Network,
    Layout,
    Display,
    Touch,
    Clipboard,
    Audio,
    Diagnostics,
    System,
}

impl SettingsSection {
    pub const ALL: [Self; 10] = [
        Self::General,
        Self::Appearance,
        Self::Network,
        Self::Layout,
        Self::Display,
        Self::Touch,
        Self::Clipboard,
        Self::Audio,
        Self::Diagnostics,
        Self::System,
    ];

    pub fn label(self) -> &'static str {
        match self {
            Self::General => "通用",
            Self::Appearance => "外观",
            Self::Network => "连接",
            Self::Layout => "布局",
            Self::Display => "显示",
            Self::Touch => "触控",
            Self::Clipboard => "剪贴板",
            Self::Audio => "音频",
            Self::Diagnostics => "诊断",
            Self::System => "系统",
        }
    }

    pub fn icon_name(self) -> &'static str {
        match self {
            Self::General => "settings",
            Self::Appearance => "brightness",
            Self::Network => "link",
            Self::Layout => "drag",
            Self::Display => "display",
            Self::Touch => "touch",
            Self::Clipboard => "copy",
            Self::Audio => "audio",
            Self::Diagnostics => "diagnostics",
            Self::System => "info",
        }
    }

    pub fn search_keywords(self) -> &'static str {
        match self {
            Self::General => "通用 登录 启动 自动运行 服务 自启",
            Self::Appearance => "外观 主题 主题色 浅色 深色 跟随系统 颜色 自定义 减弱动态 动效",
            Self::Network => "连接 USB 插线 局域网 无线 有线优先 端口 19820 配对 二维码 本地网络 Bonjour RNDIS USB网络共享 feth 仅副屏直连",
            Self::Layout => "布局 虚拟屏 方位 左侧 右侧 顶部 底部 窗口归位 Snapback 排列",
            Self::Display => "显示 画面 推流 帧率 不活跃 刷新率 10-bit HDR 编码 显示源",
            Self::Touch => "触控 输入 模式 三指 四指 手势 调度中心 指针 速度 增益",
            Self::Clipboard => "剪贴板 同步 纯文本 双向 64KB",
            Self::Audio => "音频 扬声器 输出 静音 麦克风 虚拟麦克风 默认麦克风 自动切换",
            Self::Diagnostics => "诊断 稳定性 性能窗 监测 延迟 帧率 丢包 复制 日志",
            Self::System => "系统 权限 录屏 辅助功能 本地网络 更新 版本 检查更新",
        }
    }

    pub fn matches(self, query: &str) -> bool {
        let trimmed = query.trim();
        if trimmed.is_empty() {
            return true;
        }
        let lower = trimmed.to_lowercase();
        self.label().to_lowercase().contains(&lower)
            || self.search_keywords().to_lowercase().contains(&lower)
    }

    pub fn filtered(query: &str) -> Vec<Self> {
        Self::ALL.into_iter().filter(|s| s.matches(query)).collect()
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum DisplayPosition {
    Left,
    #[default]
    Right,
    Top,
    Bottom,
}

impl DisplayPosition {
    pub const ALL: [Self; 4] = [Self::Left, Self::Right, Self::Top, Self::Bottom];

    pub fn short_label(self) -> &'static str {
        match self {
            Self::Left => "左侧",
            Self::Right => "右侧",
            Self::Top => "顶部",
            Self::Bottom => "底部",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum DisplayScalePreset {
    LargerText,
    #[default]
    Default,
    MoreSpace,
}

impl DisplayScalePreset {
    pub const ALL: [Self; 3] = [Self::LargerText, Self::Default, Self::MoreSpace];

    pub fn short_label(self) -> &'static str {
        match self {
            Self::LargerText => "更大文字",
            Self::Default => "默认",
            Self::MoreSpace => "更多空间",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum TouchInputMode {
    #[default]
    CompatibleGestures,
    NativeTouch,
    VirtualTrackpad,
    SingleTouchOnly,
    GameTouch,
}

impl TouchInputMode {
    pub const ALL: [Self; 5] = [
        Self::NativeTouch,
        Self::VirtualTrackpad,
        Self::CompatibleGestures,
        Self::SingleTouchOnly,
        Self::GameTouch,
    ];

    pub fn host_id(self) -> &'static str {
        match self {
            Self::NativeTouch => "native_touch",
            Self::VirtualTrackpad => "virtual_trackpad",
            Self::CompatibleGestures => "compatible_gestures",
            Self::SingleTouchOnly => "single_touch_only",
            Self::GameTouch => "game_touch",
        }
    }

    pub fn from_host_id(id: &str) -> Option<Self> {
        Self::ALL.into_iter().find(|mode| mode.host_id() == id)
    }

    pub fn short_label(self, windows: bool) -> &'static str {
        match self {
            Self::CompatibleGestures => "兼容手势",
            Self::NativeTouch => "原生触控",
            Self::VirtualTrackpad if windows => "虚拟触控板",
            Self::VirtualTrackpad => "虚拟妙控板",
            Self::SingleTouchOnly => "仅单点触控",
            Self::GameTouch => "触屏游戏",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum MultiFingerGestureMode {
    #[default]
    Auto,
    ThreeOrFourFingers,
    ThreeFingers,
    FourFingers,
}

impl MultiFingerGestureMode {
    pub const ALL: [Self; 4] = [
        Self::Auto,
        Self::ThreeOrFourFingers,
        Self::ThreeFingers,
        Self::FourFingers,
    ];

    pub fn host_id(self) -> &'static str {
        match self {
            Self::Auto => "auto",
            Self::ThreeOrFourFingers => "three_or_four_fingers",
            Self::ThreeFingers => "three_fingers",
            Self::FourFingers => "four_fingers",
        }
    }

    pub fn from_host_id(id: &str) -> Option<Self> {
        Self::ALL.into_iter().find(|mode| mode.host_id() == id)
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Auto => "跟随系统",
            Self::ThreeOrFourFingers => "三指或四指",
            Self::ThreeFingers => "仅三指",
            Self::FourFingers => "仅四指",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum IdleFrameRatePolicy {
    Off,
    Fixed(u32),
    #[default]
    MatchTarget,
}

impl IdleFrameRatePolicy {
    pub const PRESETS: [u32; 4] = [30, 60, 90, 120];

    pub fn badge_label(self) -> String {
        match self {
            Self::Off => "已关闭".to_string(),
            Self::Fixed(fps) => format!("{fps} FPS"),
            Self::MatchTarget => "跟随目标".to_string(),
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum UsbNetRoutingMode {
    #[default]
    CompanionOnly,
    ShareInternet,
}

impl UsbNetRoutingMode {
    pub const ALL: [Self; 2] = [Self::CompanionOnly, Self::ShareInternet];

    pub fn host_id(self) -> &'static str {
        match self {
            Self::CompanionOnly => "direct_only",
            Self::ShareInternet => "share_internet",
        }
    }

    pub fn from_host_id(id: &str) -> Option<Self> {
        Self::ALL.into_iter().find(|mode| mode.host_id() == id)
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::CompanionOnly => "仅副屏直连",
            Self::ShareInternet => "共享手机上网",
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{AppState, HostStateSnapshot};

    #[test]
    fn macos_input_and_usb_settings_use_the_same_ids_for_commands_and_snapshots() {
        let mut state = AppState::new(Vec::new());
        let mut snapshot = HostStateSnapshot::from_json(
            r#"{"platform":"macos","status":{"guidance":"等待设备连接"}}"#,
        )
        .unwrap();

        for (mode, id) in [
            (TouchInputMode::NativeTouch, "native_touch"),
            (TouchInputMode::VirtualTrackpad, "virtual_trackpad"),
            (TouchInputMode::CompatibleGestures, "compatible_gestures"),
            (TouchInputMode::SingleTouchOnly, "single_touch_only"),
        ] {
            assert_eq!(mode.host_id(), id);
            snapshot.capture_and_input.touch_input_mode = id.to_owned();
            state.apply_host_snapshot(&snapshot);
            assert_eq!(state.touch_input_mode, mode);
        }
        for (mode, id) in [
            (MultiFingerGestureMode::Auto, "auto"),
            (
                MultiFingerGestureMode::ThreeOrFourFingers,
                "three_or_four_fingers",
            ),
            (MultiFingerGestureMode::ThreeFingers, "three_fingers"),
            (MultiFingerGestureMode::FourFingers, "four_fingers"),
        ] {
            assert_eq!(mode.host_id(), id);
            snapshot.capture_and_input.multi_finger_gesture_mode = id.to_owned();
            state.apply_host_snapshot(&snapshot);
            assert_eq!(state.multi_finger_gesture_mode, mode);
        }
        for (mode, id) in [
            (UsbNetRoutingMode::ShareInternet, "share_internet"),
            (UsbNetRoutingMode::CompanionOnly, "direct_only"),
        ] {
            assert_eq!(mode.host_id(), id);
            snapshot.usb_net.routing_mode = id.to_owned();
            state.apply_host_snapshot(&snapshot);
            assert_eq!(state.usb_net_routing_mode, mode);
        }

        snapshot.capture_and_input.touch_input_mode = "unknown_touch_mode".to_owned();
        snapshot.capture_and_input.multi_finger_gesture_mode.clear();
        snapshot.usb_net.routing_mode = "unknown_share_mode".to_owned();
        state.apply_host_snapshot(&snapshot);
        assert_eq!(state.touch_input_mode, TouchInputMode::SingleTouchOnly);
        assert_eq!(
            state.multi_finger_gesture_mode,
            MultiFingerGestureMode::FourFingers
        );
        assert_eq!(state.usb_net_routing_mode, UsbNetRoutingMode::CompanionOnly);
    }

    #[test]
    fn settings_section_search_matches_chinese_and_english_keywords() {
        assert_eq!(SettingsSection::ALL.len(), 10);
        assert!(SettingsSection::Appearance.matches("主题色"));
        assert!(SettingsSection::Network.matches("RNDIS"));
        assert!(SettingsSection::Layout.matches("Snapback"));
        assert!(!SettingsSection::Clipboard.matches("虚拟麦克风"));
        assert_eq!(SettingsSection::filtered("").len(), 10);
        assert!(SettingsSection::filtered("hdr").contains(&SettingsSection::Display));
    }
}
