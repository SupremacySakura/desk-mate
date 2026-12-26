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
    DirectPointer,
    RelativeTrackpad,
    GameTouch,
}

impl TouchInputMode {
    pub const ALL: [Self; 4] = [
        Self::CompatibleGestures,
        Self::DirectPointer,
        Self::RelativeTrackpad,
        Self::GameTouch,
    ];

    pub fn short_label(self) -> &'static str {
        match self {
            Self::CompatibleGestures => "兼容手势",
            Self::DirectPointer => "直控指针",
            Self::RelativeTrackpad => "触控板",
            Self::GameTouch => "游戏触控",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum MultiFingerGestureMode {
    #[default]
    ThreeOrFourFingers,
    ThreeFingersOnly,
    FourFingersOnly,
}

impl MultiFingerGestureMode {
    pub const ALL: [Self; 3] = [
        Self::ThreeOrFourFingers,
        Self::ThreeFingersOnly,
        Self::FourFingersOnly,
    ];

    pub fn label(self) -> &'static str {
        match self {
            Self::ThreeOrFourFingers => "三指或四指",
            Self::ThreeFingersOnly => "仅三指",
            Self::FourFingersOnly => "仅四指",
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

    pub fn label(self) -> &'static str {
        match self {
            Self::CompanionOnly => "仅副屏直连",
            Self::ShareInternet => "共享上网",
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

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
