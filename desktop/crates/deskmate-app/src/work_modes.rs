/// Unified 5 work mode dictionary shared across desktop UI, menus, search, and diagnostics
/// (PRD v2.5.0 Section 6.1 / T21 / T31).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct WorkModeDescriptor {
    pub mode: i32,
    pub label: &'static str,
    pub summary: &'static str,
    pub resource_note: &'static str,
    pub is_video: bool,
    pub icon_name: &'static str,
    pub search_aliases: &'static [&'static str],
}

/// Canonical display order for desktop pickers and capability lists.
pub const WORK_MODE_ORDER: [i32; 5] = [1, 3, 5, 2, 4];

/// Exact 5 canonical work modes.
///
/// NOTE:
/// - Mode `5` is ALWAYS `"键鼠共享"`, never shortened to `"键鼠"`.
/// - Mode `2` is `"键盘与触控板"`, replacing `"无线触控板"`.
/// - Mode `4` is `"数位板"`, replacing `"数位屏画板"`.
/// - Vibe Coding is a layout inside Mode `2` (`"键盘与触控板"`), NOT a 6th mode.
pub const WORK_MODES: [WorkModeDescriptor; 5] = [
    WorkModeDescriptor {
        mode: 1,
        label: "扩展副屏",
        summary: "把平板变成电脑的第二块屏幕",
        resource_note: "独立虚拟显示目标与视频",
        is_video: true,
        icon_name: "display",
        search_aliases: &["扩展", "副屏", "第二块屏幕", "extended", "extend", "直画"],
    },
    WorkModeDescriptor {
        mode: 3,
        label: "镜像主屏",
        summary: "同步显示电脑屏幕",
        resource_note: "选定的物理源与视频",
        is_video: true,
        icon_name: "video",
        search_aliases: &["镜像", "复制", "同屏", "mirror", "duplicate"],
    },
    WorkModeDescriptor {
        mode: 5,
        label: "键鼠共享",
        summary: "用电脑键鼠操控平板",
        resource_note: "独立授权的键鼠转发与取回",
        is_video: false,
        icon_name: "keyboard",
        search_aliases: &[
            "键鼠",
            "穿屏",
            "反向控制",
            "控制平板",
            "AOA HID",
            "aoa_hid",
            "input share",
            "input_share",
        ],
    },
    WorkModeDescriptor {
        mode: 2,
        label: "键盘与触控板",
        summary: "用手机或平板操控电脑",
        resource_note: "电脑输入接收，无视频",
        is_video: false,
        icon_name: "touch",
        search_aliases: &[
            "无线触控板",
            "触控板",
            "遥控",
            "Vibe Coding",
            "vibe",
            "keyboard",
            "trackpad",
        ],
    },
    WorkModeDescriptor {
        mode: 4,
        label: "数位板",
        summary: "在平板上用笔，在电脑上看画面",
        resource_note: "映射目标与笔输入，无视频",
        is_video: false,
        icon_name: "edit",
        search_aliases: &["数位屏画板", "数位屏", "画板", "手写笔", "压感", "tablet", "stylus"],
    },
];

pub fn work_mode_descriptor(mode: i32) -> Option<&'static WorkModeDescriptor> {
    WORK_MODES.iter().find(|d| d.mode == mode)
}

pub fn work_mode_label(mode: i32) -> &'static str {
    work_mode_descriptor(mode)
        .map(|d| d.label)
        .unwrap_or("未确认模式")
}

pub fn work_mode_summary(mode: i32) -> &'static str {
    work_mode_descriptor(mode)
        .map(|d| d.summary)
        .unwrap_or("等待设备确认当前工作模式")
}

/// Returns `true` only for video-bearing work modes (Extended `1`, Mirror `3`).
pub fn is_video_work_mode(mode: i32) -> bool {
    matches!(mode, 1 | 3)
}

/// Searches the 5 canonical work modes by label, summary, resource note, or legacy alias.
pub fn search_work_modes(query: &str) -> Vec<&'static WorkModeDescriptor> {
    let trimmed = query.trim();
    if trimmed.is_empty() {
        return WORK_MODES.iter().collect();
    }
    let lower = trimmed.to_lowercase();
    WORK_MODES
        .iter()
        .filter(|d| {
            d.label.to_lowercase().contains(&lower)
                || d.summary.to_lowercase().contains(&lower)
                || d.resource_note.to_lowercase().contains(&lower)
                || d.search_aliases
                    .iter()
                    .any(|alias| alias.to_lowercase().contains(&lower))
        })
        .collect()
}

/// Returns an honest, non-ambiguous status string for an online device row.
/// Non-video modes never claim `"扩展中"`.
pub fn work_mode_status_label(mode: i32, ready: bool, pending_work_mode: Option<i32>) -> String {
    if let Some(target) = pending_work_mode {
        return format!("切换至{}", work_mode_label(target));
    }
    if ready {
        work_mode_label(mode).to_string()
    } else {
        match mode {
            1 => "等待扩展画面".to_string(),
            3 => "等待镜像画面".to_string(),
            5 => "键鼠共享待就绪".to_string(),
            2 => "输入通道准备中".to_string(),
            4 => "数位板准备中".to_string(),
            _ => "等待确认".to_string(),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn defines_exact_five_canonical_modes_with_unambiguous_directions() {
        assert_eq!(WORK_MODES.len(), 5);
        assert_eq!(WORK_MODE_ORDER, [1, 3, 5, 2, 4]);

        assert_eq!(work_mode_label(1), "扩展副屏");
        assert_eq!(work_mode_summary(1), "把平板变成电脑的第二块屏幕");

        assert_eq!(work_mode_label(3), "镜像主屏");
        assert_eq!(work_mode_summary(3), "同步显示电脑屏幕");

        assert_eq!(work_mode_label(5), "键鼠共享");
        assert_ne!(work_mode_label(5), "键鼠");
        assert_eq!(work_mode_summary(5), "用电脑键鼠操控平板");

        assert_eq!(work_mode_label(2), "键盘与触控板");
        assert_ne!(work_mode_label(2), "无线触控板");
        assert_eq!(work_mode_summary(2), "用手机或平板操控电脑");

        assert_eq!(work_mode_label(4), "数位板");
        assert_ne!(work_mode_label(4), "数位屏画板");
        assert_eq!(work_mode_summary(4), "在平板上用笔，在电脑上看画面");

        assert_eq!(work_mode_label(99), "未确认模式");
    }

    #[test]
    fn identifies_video_vs_non_video_modes_honestly() {
        assert!(is_video_work_mode(1));
        assert!(is_video_work_mode(3));
        assert!(!is_video_work_mode(2));
        assert!(!is_video_work_mode(4));
        assert!(!is_video_work_mode(5));
        assert!(!is_video_work_mode(0));

        assert!(!work_mode_status_label(2, true, None).contains("扩展"));
        assert!(!work_mode_status_label(4, true, None).contains("扩展"));
        assert!(!work_mode_status_label(5, true, None).contains("扩展"));
        assert_eq!(work_mode_status_label(5, true, None), "键鼠共享");
        assert_eq!(work_mode_status_label(2, true, None), "键盘与触控板");
        assert_eq!(work_mode_status_label(4, true, None), "数位板");
        assert_eq!(
            work_mode_status_label(1, true, Some(5)),
            "切换至键鼠共享"
        );
    }

    #[test]
    fn search_matches_legacy_aliases_and_vibe_coding() {
        let legacy_trackpad = search_work_modes("无线触控板");
        assert!(legacy_trackpad.iter().any(|d| d.mode == 2));

        let legacy_tablet = search_work_modes("数位屏画板");
        assert!(legacy_tablet.iter().any(|d| d.mode == 4));

        let short_km = search_work_modes("键鼠");
        assert!(short_km.iter().any(|d| d.mode == 5));

        let vibe = search_work_modes("Vibe Coding");
        assert_eq!(vibe.len(), 1);
        assert_eq!(vibe[0].mode, 2);

        assert!(search_work_modes("不存在的模式XYZ").is_empty());
        assert_eq!(search_work_modes("   ").len(), 5);
    }
}
