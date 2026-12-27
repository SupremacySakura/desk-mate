use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum NavMode {
    #[default]
    Devices,
    Add,
    Settings,
}

/// Exact 6 canonical settings groups per PRD v2.5.0 Section 6.5 (T22).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum SettingsSection {
    #[default]
    General,
    Connection,
    Display,
    Input,
    AudioCollab,
    SystemDiagnostics,
}

impl SettingsSection {
    pub const ALL: [Self; 6] = [
        Self::General,
        Self::Connection,
        Self::Display,
        Self::Input,
        Self::AudioCollab,
        Self::SystemDiagnostics,
    ];

    pub fn label(self) -> &'static str {
        match self {
            Self::General => "通用",
            Self::Connection => "连接",
            Self::Display => "显示",
            Self::Input => "输入",
            Self::AudioCollab => "音频与协同",
            Self::SystemDiagnostics => "系统与诊断",
        }
    }

    pub fn icon_name(self) -> &'static str {
        match self {
            Self::General => "settings",
            Self::Connection => "link",
            Self::Display => "display",
            Self::Input => "touch",
            Self::AudioCollab => "audio",
            Self::SystemDiagnostics => "diagnostics",
        }
    }

    fn search_keywords(self) -> &'static str {
        match self {
            Self::General => "通用 开机 启动 外观 主题 主题色 浅色 深色 跟随系统 减弱动态 动效 默认工作模式 恢复上次 更新 版本 关于 下载指引",
            Self::Connection => "连接 USB 有线 插线 无线 局域网 扫码 配对 二维码 6位码 自动重连 链路偏好 仅手动连接 端口 19820 Bonjour RNDIS AOA feth 防火墙",
            Self::Display => "显示 布局 虚拟屏 方位 左侧 右侧 顶部 底部 窗口归位 Snapback 排列 画面 缩放 字太小 清晰 刷新率 性能偏好 性能预设 补帧 智能空闲 不活跃 码率 10-bit HDR 节能 低延迟 电量 热压力 优先级 多设备调度",
            Self::Input => "输入 触控 鼠标 手写笔 压感 三指 四指 手势 调度中心 指针 速度 增益 键盘与触控板 无线触控板 数位板 数位屏画板 键鼠共享 授权 Vibe Coding",
            Self::AudioCollab => "音频与协同 音频 扬声器 输出 静音 没声音 麦克风 虚拟麦克风 默认输入 收音 自动切换 剪贴板 复制 粘贴 纯文本 UTF-8 64KB",
            Self::SystemDiagnostics => "系统与诊断 本机权限 录屏 辅助功能 本地网络 驱动 WinUSB VDD UsbDk 防火墙 性能监测 连接健康 黑屏 卡顿 延迟 丢包 报告 脱敏报告 脱敏 日志 恢复 阻断",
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
            || SETTINGS_SEARCH_ITEMS
                .iter()
                .any(|item| item.section == self && item.matches_lower(&lower))
    }

    pub fn filtered(query: &str) -> Vec<Self> {
        Self::ALL.into_iter().filter(|s| s.matches(query)).collect()
    }
}

/// Item-level settings search record (PRD v2.5.0 Section 6.5 / T22 / U06).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct SettingsSearchItem {
    pub id: &'static str,
    pub section: SettingsSection,
    pub title: &'static str,
    pub path_label: &'static str,
    pub scope_label: &'static str,
    pub apply_timing: &'static str,
    pub permission_hint: Option<&'static str>,
    pub keywords: &'static [&'static str],
}

impl SettingsSearchItem {
    fn matches_lower(&self, lower: &str) -> bool {
        if lower.is_empty() {
            return false;
        }
        self.title.to_lowercase().contains(lower)
            || self.path_label.to_lowercase().contains(lower)
            || self.scope_label.to_lowercase().contains(lower)
            || self.apply_timing.to_lowercase().contains(lower)
            || self.section.label().to_lowercase().contains(lower)
            || self
                .permission_hint
                .is_some_and(|h| h.to_lowercase().contains(lower))
            || self
                .keywords
                .iter()
                .any(|kw| kw.to_lowercase().contains(lower))
    }
}

/// Canonical item-level settings registry across all 6 groups.
pub const SETTINGS_SEARCH_ITEMS: &[SettingsSearchItem] = &[
    // 1. 通用
    SettingsSearchItem {
        id: "general.launch_login",
        section: SettingsSection::General,
        title: "登录时打开",
        path_label: "通用 → 启动",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["开机", "开机自启", "启动", "登录", "自启"],
    },
    SettingsSearchItem {
        id: "general.auto_start",
        section: SettingsSection::General,
        title: "启动后自动运行服务",
        path_label: "通用 → 启动",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["自动运行", "服务", "后台"],
    },
    SettingsSearchItem {
        id: "general.appearance",
        section: SettingsSection::General,
        title: "外观模式",
        path_label: "通用 → 外观",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["外观", "深色", "浅色", "跟随系统", "主题", "暗黑模式"],
    },
    SettingsSearchItem {
        id: "general.accent",
        section: SettingsSection::General,
        title: "主题色",
        path_label: "通用 → 外观",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["主题色", "颜色", "自定义", "HEX", "RRGGBB"],
    },
    SettingsSearchItem {
        id: "general.reduced_motion",
        section: SettingsSection::General,
        title: "减弱动态效果",
        path_label: "通用 → 外观",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["减弱动态", "动效", "动画", "无障碍", "头晕"],
    },
    SettingsSearchItem {
        id: "general.default_work_mode",
        section: SettingsSection::General,
        title: "默认工作模式",
        path_label: "通用 → 默认工作模式",
        scope_label: "全局默认",
        apply_timing: "下次连接生效",
        permission_hint: None,
        keywords: &["恢复上次", "默认模式", "扩展副屏", "镜像主屏", "停留首页", "工作模式"],
    },
    SettingsSearchItem {
        id: "general.updates",
        section: SettingsSection::General,
        title: "检查更新与版本",
        path_label: "通用 → 更新",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["更新", "版本", "升级", "自动检查更新", "跳过此版本", "关于"],
    },
    SettingsSearchItem {
        id: "general.about_download",
        section: SettingsSection::General,
        title: "下载手机或平板客户端",
        path_label: "通用 → 下载指引",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["下载", "下载指引", "二维码", "官网", "安装包", "离线安装", "关于"],
    },
    // 2. 连接
    SettingsSearchItem {
        id: "connection.auto_plug",
        section: SettingsSection::Connection,
        title: "插入设备时自动连接",
        path_label: "连接 → 自动连接",
        scope_label: "全局默认",
        apply_timing: "下次连接生效",
        permission_hint: None,
        keywords: &["自动重连", "仅手动连接", "插线", "USB", "自动连接"],
    },
    SettingsSearchItem {
        id: "connection.lan_enabled",
        section: SettingsSection::Connection,
        title: "局域网无线连接",
        path_label: "连接 → 无线",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: Some("macOS 需允许本地网络权限"),
        keywords: &["无线", "局域网", "Wi-Fi", "有线优先", "连接"],
    },
    SettingsSearchItem {
        id: "connection.lan_listen",
        section: SettingsSection::Connection,
        title: "监听端口与地址",
        path_label: "连接 → 无线",
        scope_label: "本机应用",
        apply_timing: "下次连接生效",
        permission_hint: None,
        keywords: &["端口", "19820", "IP", "Bonjour", "mDNS", "发现"],
    },
    SettingsSearchItem {
        id: "connection.lan_pairing",
        section: SettingsSection::Connection,
        title: "局域网配对与信任列表",
        path_label: "连接 → 配对",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["扫码", "配对", "6位码", "配对码", "清空信任", "二维码"],
    },
    SettingsSearchItem {
        id: "connection.usb_net",
        section: SettingsSection::Connection,
        title: "USB 网络共享与链路偏好",
        path_label: "连接 → 链路偏好",
        scope_label: "全局默认",
        apply_timing: "下次连接生效",
        permission_hint: Some("macOS 需安装 DeskMateUsbNetHelper"),
        keywords: &["RNDIS", "AOA", "USB", "高速有线", "USB直连", "链路偏好", "feth", "仅副屏直连", "共享手机上网"],
    },
    SettingsSearchItem {
        id: "connection.firewall",
        section: SettingsSection::Connection,
        title: "Windows 防火墙规则",
        path_label: "连接 → 防火墙",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: Some("修复规则需要管理员授权"),
        keywords: &["防火墙", "公用网络", "19820", "连不上", "超时"],
    },
    // 3. 显示
    SettingsSearchItem {
        id: "display.auto_virtual",
        section: SettingsSection::Display,
        title: "自动匹配生成虚拟屏",
        path_label: "显示 → 布局",
        scope_label: "全局默认",
        apply_timing: "下次连接生效",
        permission_hint: Some("Windows 需安装虚拟屏驱动（VDD）"),
        keywords: &["虚拟屏", "布局", "扩展副屏", "黑屏", "没画面"],
    },
    SettingsSearchItem {
        id: "display.default_position",
        section: SettingsSection::Display,
        title: "默认排列方位",
        path_label: "显示 → 布局",
        scope_label: "全局默认",
        apply_timing: "下次连接生效",
        permission_hint: None,
        keywords: &["方位", "左侧", "右侧", "顶部", "底部", "排列", "布局"],
    },
    SettingsSearchItem {
        id: "display.snapback",
        section: SettingsSection::Display,
        title: "拔插窗口记忆归位",
        path_label: "显示 → 布局",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["Snapback", "窗口归位", "记忆", "拔插"],
    },
    SettingsSearchItem {
        id: "display.video_stream",
        section: SettingsSection::Display,
        title: "画面推流",
        path_label: "显示 → 画面",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: Some("macOS 需允许屏幕录制权限"),
        keywords: &["推流", "视频", "黑屏", "没画面", "画面"],
    },
    SettingsSearchItem {
        id: "display.scale_hint",
        section: SettingsSection::Display,
        title: "画面缩放与文字清晰度",
        path_label: "显示 → 缩放",
        scope_label: "当前设备",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["字太小", "缩放", "HiDPI", "更大文字", "更多空间", "清晰", "分辨率", "模糊"],
    },
    SettingsSearchItem {
        id: "display.idle_fps",
        section: SettingsSection::Display,
        title: "屏幕不活跃刷新率（智能空闲补帧）",
        path_label: "显示 → 补帧与性能",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["刷新率", "补帧", "智能空闲", "自动", "1s/5s/30s", "帧率", "不活跃", "FPS", "省电", "卡顿", "码率"],
    },
    SettingsSearchItem {
        id: "display.hdr10",
        section: SettingsSection::Display,
        title: "10-bit / HDR 硬件编码",
        path_label: "显示 → HDR",
        scope_label: "本机应用",
        apply_timing: "下次连接生效",
        permission_hint: None,
        keywords: &["HDR", "10-bit", "HEVC", "Main10", "色彩", "动态范围", "清晰"],
    },
    SettingsSearchItem {
        id: "display.perf_preference",
        section: SettingsSection::Display,
        title: "性能偏好预设与编码策略",
        path_label: "显示 → 性能预设",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["性能偏好", "性能预设", "智能均衡", "文字办公", "低延迟", "高画质", "节能", "自定义", "码率", "卡顿"],
    },
    SettingsSearchItem {
        id: "display.power_thermal",
        section: SettingsSection::Display,
        title: "电量与热压力管理",
        path_label: "显示 → 电量与热压力",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["电量", "低电量", "充电", "热压力", "温度", "过热", "节能", "自动临时节能"],
    },
    SettingsSearchItem {
        id: "display.multi_device_scheduler",
        section: SettingsSection::Display,
        title: "多设备调度概览",
        path_label: "显示 → 多设备调度",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["多设备调度", "优先级", "优先", "后台", "视频配额", "公平调度", "资源分配"],
    },
    // 4. 输入
    SettingsSearchItem {
        id: "input.enabled",
        section: SettingsSection::Input,
        title: "允许输入注入",
        path_label: "输入 → 触控",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: Some("macOS 需允许辅助功能权限"),
        keywords: &["输入", "鼠标", "不能点", "无法触控", "键盘"],
    },
    SettingsSearchItem {
        id: "input.touch_mode",
        section: SettingsSection::Input,
        title: "触控模式",
        path_label: "输入 → 触控",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["触控", "原生触控", "虚拟触控板", "兼容手势", "触屏游戏", "单点"],
    },
    SettingsSearchItem {
        id: "input.gestures",
        section: SettingsSection::Input,
        title: "三指手势与四指调度中心",
        path_label: "输入 → 手势",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["手势", "三指", "四指", "调度中心"],
    },
    SettingsSearchItem {
        id: "input.pointer_speed",
        section: SettingsSection::Input,
        title: "指针速度增益",
        path_label: "输入 → 触控",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["指针", "鼠标速度", "增益", "灵敏度"],
    },
    SettingsSearchItem {
        id: "input.keyboard_trackpad",
        section: SettingsSection::Input,
        title: "键盘与触控板",
        path_label: "输入 → 键盘与触控板",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["无线触控板", "键盘与触控板", "Vibe Coding", "操控电脑", "无视频"],
    },
    SettingsSearchItem {
        id: "input.drawing_tablet",
        section: SettingsSection::Input,
        title: "数位板与手写笔",
        path_label: "输入 → 手写笔",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["数位屏画板", "数位板", "手写笔", "压感", "画板", "映射屏"],
    },
    SettingsSearchItem {
        id: "input.input_share_auth",
        section: SettingsSection::Input,
        title: "键鼠共享与授权",
        path_label: "输入 → 键鼠共享",
        scope_label: "当前设备",
        apply_timing: "立即生效",
        permission_hint: Some("仅在已验证 AOA HID 组合开放，且需独立授权"),
        keywords: &["键鼠共享", "键鼠", "穿屏", "授权", "撤销", "AOA HID", "操控平板"],
    },
    // 5. 音频与协同
    SettingsSearchItem {
        id: "audio.output",
        section: SettingsSection::AudioCollab,
        title: "音频输出至副屏",
        path_label: "音频与协同 → 音频输出",
        scope_label: "当前设备",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["没声音", "声音", "扬声器", "音频输出", "外放"],
    },
    SettingsSearchItem {
        id: "audio.mute_host",
        section: SettingsSection::AudioCollab,
        title: "路由时本机静音",
        path_label: "音频与协同 → 音频输出",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["静音", "本机静音", "没声音", "音频"],
    },
    SettingsSearchItem {
        id: "audio.virtual_mic",
        section: SettingsSection::AudioCollab,
        title: "平板虚拟麦克风",
        path_label: "音频与协同 → 虚拟麦克风",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: Some("需要安装系统虚拟麦克风插件"),
        keywords: &["麦克风", "虚拟麦克风", "收音", "语音", "没声音"],
    },
    SettingsSearchItem {
        id: "audio.auto_switch_mic",
        section: SettingsSection::AudioCollab,
        title: "收音时自动切换默认麦克风",
        path_label: "音频与协同 → 默认输入",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["默认输入", "默认麦克风", "自动切换", "收音", "Vibe"],
    },
    SettingsSearchItem {
        id: "audio.clipboard",
        section: SettingsSection::AudioCollab,
        title: "跨端剪贴板双向同步",
        path_label: "音频与协同 → 剪贴板",
        scope_label: "全局默认",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["剪贴板", "复制", "粘贴", "同步", "纯文本", "UTF-8", "64KB"],
    },
    // 6. 系统与诊断
    SettingsSearchItem {
        id: "diag.permissions",
        section: SettingsSection::SystemDiagnostics,
        title: "本机权限（录屏 / 辅助功能 / 本地网络）",
        path_label: "系统与诊断 → 本机权限",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: Some("权限变更后可能需要重启应用"),
        keywords: &["权限", "录屏", "辅助功能", "本地网络", "黑屏", "无法控制"],
    },
    SettingsSearchItem {
        id: "diag.drivers",
        section: SettingsSection::SystemDiagnostics,
        title: "驱动与 USB 端口占用",
        path_label: "系统与诊断 → 驱动",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: Some("绑定 WinUSB / 安装 VDD 需要管理员授权"),
        keywords: &["驱动", "WinUSB", "Zadig", "VDD", "UsbDk", "虚拟屏驱动", "端口占用", "AOA", "黑屏"],
    },
    SettingsSearchItem {
        id: "diag.health",
        section: SettingsSection::SystemDiagnostics,
        title: "连接健康与稳定性",
        path_label: "系统与诊断 → 连接健康",
        scope_label: "当前设备",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["黑屏", "卡顿", "延迟", "丢包", "掉帧", "连接健康", "诊断", "稳定性"],
    },
    SettingsSearchItem {
        id: "diag.perf_window",
        section: SettingsSection::SystemDiagnostics,
        title: "独立性能监测窗",
        path_label: "系统与诊断 → 性能监测",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["性能监测", "性能窗", "FPS", "RTT", "延迟", "卡顿"],
    },
    SettingsSearchItem {
        id: "diag.report",
        section: SettingsSection::SystemDiagnostics,
        title: "脱敏问题报告与排障导出",
        path_label: "系统与诊断 → 脱敏报告",
        scope_label: "当前设备",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["日志", "脱敏", "脱敏报告", "报告", "预览", "导出", "复制诊断", "反馈", "排障"],
    },
    SettingsSearchItem {
        id: "diag.recovery",
        section: SettingsSection::SystemDiagnostics,
        title: "三级恢复与阻断引导",
        path_label: "系统与诊断 → 恢复引导",
        scope_label: "本机应用",
        apply_timing: "立即生效",
        permission_hint: None,
        keywords: &["恢复", "阻断", "引导", "一键修复", "权限缺失", "驱动缺失", "排障"],
    },
];

/// Searches settings at item granularity.
/// Returns an empty `Vec` when `query` is blank so the UI renders the grouped 6-section view.
pub fn search_settings_items(query: &str) -> Vec<&'static SettingsSearchItem> {
    let trimmed = query.trim();
    if trimmed.is_empty() {
        return Vec::new();
    }
    let lower = trimmed.to_lowercase();
    SETTINGS_SEARCH_ITEMS
        .iter()
        .filter(|item| item.matches_lower(&lower))
        .collect()
}

/// Maps legacy 10-section deep links or notification keys into the 6 canonical groups + item ID.
pub fn resolve_legacy_settings_target(legacy_key: &str) -> (SettingsSection, &'static str) {
    match legacy_key.trim().to_ascii_lowercase().as_str() {
        "general" | "startup" => (SettingsSection::General, "general.launch_login"),
        "appearance" | "theme" => (SettingsSection::General, "general.appearance"),
        "updates" | "update" => (SettingsSection::General, "general.updates"),
        "about" | "download" => (SettingsSection::General, "general.about_download"),
        "network" | "connection" | "lan" | "usb" => {
            (SettingsSection::Connection, "connection.lan_enabled")
        }
        "firewall" => (SettingsSection::Connection, "connection.firewall"),
        "layout" | "position" => (SettingsSection::Display, "display.default_position"),
        "display" | "video" | "hdr" | "fps" => (SettingsSection::Display, "display.idle_fps"),
        "scale" => (SettingsSection::Display, "display.scale_hint"),
        "touch" | "input" | "gesture" => (SettingsSection::Input, "input.touch_mode"),
        "stylus" | "tablet" => (SettingsSection::Input, "input.drawing_tablet"),
        "input_share" | "aoa_hid" => (SettingsSection::Input, "input.input_share_auth"),
        "clipboard" => (SettingsSection::AudioCollab, "audio.clipboard"),
        "audio" | "mic" => (SettingsSection::AudioCollab, "audio.output"),
        "diagnostics" | "diag" | "health" => (SettingsSection::SystemDiagnostics, "diag.health"),
        "report" | "logs" => (SettingsSection::SystemDiagnostics, "diag.report"),
        "system" | "permissions" => (SettingsSection::SystemDiagnostics, "diag.permissions"),
        "drivers" | "driver" => (SettingsSection::SystemDiagnostics, "diag.drivers"),
        _ => (SettingsSection::General, "general.launch_login"),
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
    #[default]
    Auto,
    Off,
    Fixed(u32),
    MatchTarget,
}

impl IdleFrameRatePolicy {
    pub const PRESETS: [u32; 4] = [30, 60, 90, 120];

    pub fn badge_label(self) -> String {
        match self {
            Self::Auto => "自动 (1s/5s/30s)".to_string(),
            Self::Off => "已关闭".to_string(),
            Self::Fixed(fps) => format!("{fps} FPS"),
            Self::MatchTarget => "跟随目标".to_string(),
        }
    }

    pub fn config_mode(self) -> String {
        match self {
            Self::Auto => "auto".to_string(),
            Self::Off => "off".to_string(),
            Self::Fixed(fps) => format!("fixed:{fps}"),
            Self::MatchTarget => "match_target".to_string(),
        }
    }

    pub fn from_config_mode(raw: &str) -> Option<Self> {
        let trimmed = raw.trim().to_ascii_lowercase();
        if trimmed == "auto" {
            Some(Self::Auto)
        } else if trimmed == "off" {
            Some(Self::Off)
        } else if trimmed == "match_target" || trimmed == "follow" {
            Some(Self::MatchTarget)
        } else {
            trimmed
                .strip_prefix("fixed:")
                .and_then(|s| s.parse::<u32>().ok())
                .map(|fps| Self::Fixed(fps.clamp(1, 120)))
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
    fn settings_has_six_canonical_groups_and_matches_keywords() {
        assert_eq!(SettingsSection::ALL.len(), 6);
        assert_eq!(SettingsSection::General.label(), "通用");
        assert_eq!(SettingsSection::Connection.label(), "连接");
        assert_eq!(SettingsSection::Display.label(), "显示");
        assert_eq!(SettingsSection::Input.label(), "输入");
        assert_eq!(SettingsSection::AudioCollab.label(), "音频与协同");
        assert_eq!(SettingsSection::SystemDiagnostics.label(), "系统与诊断");

        assert!(SettingsSection::General.matches("主题色"));
        assert!(SettingsSection::Connection.matches("RNDIS"));
        assert!(SettingsSection::Display.matches("Snapback"));
        assert!(!SettingsSection::AudioCollab.matches("虚拟屏驱动"));
        assert_eq!(SettingsSection::filtered("").len(), 6);
        assert!(SettingsSection::filtered("hdr").contains(&SettingsSection::Display));
    }

    #[test]
    fn item_level_search_matches_legacy_names_and_problem_phrases() {
        assert!(search_settings_items("").is_empty());
        assert!(search_settings_items("   ").is_empty());
        assert!(search_settings_items("完全不存在的设置项ZZZ").is_empty());

        let old_trackpad = search_settings_items("无线触控板");
        assert!(old_trackpad.iter().any(|i| i.id == "input.keyboard_trackpad"));

        let old_tablet = search_settings_items("数位屏画板");
        assert!(old_tablet.iter().any(|i| i.id == "input.drawing_tablet"));

        let small_text = search_settings_items("字太小");
        assert!(small_text.iter().any(|i| i.id == "display.scale_hint"));

        let black_screen = search_settings_items("黑屏");
        assert!(black_screen.iter().any(|i| i.id == "diag.health"));

        let no_sound = search_settings_items("没声音");
        assert!(no_sound.iter().any(|i| i.id == "audio.output"));

        let rndis = search_settings_items("RNDIS");
        assert!(rndis.iter().any(|i| i.id == "connection.usb_net"));

        let aoa = search_settings_items("AOA");
        assert!(aoa.iter().any(|i| i.id == "connection.usb_net"));
    }

    #[test]
    fn legacy_settings_deep_links_resolve_to_six_groups_and_items() {
        assert_eq!(
            resolve_legacy_settings_target("updates"),
            (SettingsSection::General, "general.updates")
        );
        assert_eq!(
            resolve_legacy_settings_target("appearance"),
            (SettingsSection::General, "general.appearance")
        );
        assert_eq!(
            resolve_legacy_settings_target("clipboard"),
            (SettingsSection::AudioCollab, "audio.clipboard")
        );
        assert_eq!(
            resolve_legacy_settings_target("diagnostics"),
            (SettingsSection::SystemDiagnostics, "diag.health")
        );
        assert_eq!(
            resolve_legacy_settings_target("layout"),
            (SettingsSection::Display, "display.default_position")
        );
    }
}
