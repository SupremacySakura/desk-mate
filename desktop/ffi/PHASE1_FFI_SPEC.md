# DeskMate Desktop Phase 1 FFI v2 规格（`deskmate_host_ffi.h` 演进设计）

本文档定义 Phase 1 将 `apps/macos-host`（Swift/Obj-C/C++）与 `apps/windows-host`（C++20）真实后端完整接入 `desktop/`（GPUI 0.3.0）的 C-ABI v2 契约、命令映射表与双端最小静态库剥离清单。

> 契约基准：沿用 [`include/deskmate_host_ffi.h`](./include/deskmate_host_ffi.h) 的纯 C99 约束（无 C++/Obj-C 头文件、不透明句柄、禁止跨 ABI 抛异常、谁分配谁释放）。Phase 1 升级 `DM_HOST_FFI_ABI_VERSION` 至 `2u`。

---

## 1. 数据面分层：零拷贝 POD + UTF-8 JSON 快照帧

避免为数十个含动态数组与字符串的复杂结构体维护易错的嵌套 C struct；按更新频率拆为两条通道：

| 通道 | 频率 | 传输格式 | 说明 |
| --- | --- | --- | --- |
| **高频遥测与系统事件** | 10–60 Hz / 突发 | `#[repr(C)]` 定长 POD（`DmPerfSample`、`DmHostEvent`） | 零分配、无 JSON 解析开销，保持与 v1 完全兼容 |
| **低频全量/增量 UI 状态快照** | ≤ 4 Hz 或状态变更 | **UTF-8 JSON 快照帧**（`dm_host_get_state_json` + `DM_HOST_EVENT_STATE_DIRTY`） | 后端用单调递增 `revision: u64` 标记，Rust `deskmate-platform` 经 `serde_json` 反序列化到强类型 `HostStateSnapshot` 后推送 GPUI |

### 1.1 新增 C99 接口（v2）

```c
#define DM_HOST_FFI_ABI_VERSION 2u

// 新增事件枚举
#define DM_HOST_EVENT_STATE_DIRTY   7u   // code = 低 32 位 revision，UI 可拉取快照
#define DM_HOST_EVENT_CLIPBOARD_TOAST 8u // code = 0 normal / 1 warning, message = toast
#define DM_HOST_EVENT_OPEN_UPDATE 9u     // 点击 macOS 更新通知，在 GPUI 打开「设置 → 系统」

// UTF-8 JSON 状态快照查询（两段式或定长缓冲）
// - 若 out_buf == NULL 或 out_cap == 0：写入所需字节数（含 '\0'）到 *out_len 并返回 DM_HOST_OK。
// - 若 out_cap < 所需字节数：写入所需字节数到 *out_len 并返回 DM_HOST_ERR_BUFFER_TOO_SMALL。
// - 始终输出完整有效 UTF-8 JSON，写入 *out_revision（可选，非 NULL 时）。
DmHostStatus dm_host_get_state_json(
    DmHostHandle* handle,
    char* out_buf,
    size_t out_cap,
    size_t* out_len,
    uint64_t* out_revision
);

// 统一命令入口（JSON 参数载荷；高频热路径保留独立 POD 函数）
DmHostStatus dm_host_exec_command(
    DmHostHandle* handle,
    const char* command_id,   // NUL 结尾 ASCII，如 "service.set_running"
    const char* args_json     // NUL 结尾 UTF-8 JSON，如 "{\"enabled\":true}"，可为 NULL/"{}"
);

// 高频/强类型直连快捷函数（无 JSON 开销）
DmHostStatus dm_host_apply_display_layout(
    DmHostHandle* handle,
    const DmDisplayPlacement* items,
    size_t count
);

typedef struct DmDisplayPlacement {
    uint32_t display_id;
    int32_t  origin_x;
    int32_t  origin_y;
    uint8_t  is_primary;
    uint8_t  _reserved[7];
} DmDisplayPlacement;
```

> 性能与安全约束：
> - `dm_host_exec_command` 仅做参数校验与投递到后端串行队列/主线程，不阻塞 GPUI 渲染线程。
> - `dm_host_get_state_json` 返回的 JSON 体积实测通常在 4–16 KiB，仅在 `revision` 递增后拉取一次，4 Hz 下 CPU 占用可忽略。
> - 回调线程安全沿用 v1：`dm_host_set_event_callback(handle, NULL, NULL)` 与 `dm_host_destroy(handle)` 必须等待 `in_flight_callbacks == 0` 后返回。

### 1.2 `HostStateSnapshot` JSON Schema（对齐双端真实字段）

对应 macOS [`HostWindowState.swift`](../../apps/macos-host/Sources/HostWindowState.swift) 与 Windows [`host_state.hpp`](../../apps/windows-host/include/deskmate/windows/host_state.hpp)：

```json
{
  "schema_version": 2,
  "revision": 42,
  "platform": "macos | windows",
  "host_name": "Mac / PC",
  "status": {
    "title": "等待设备连接",
    "guidance": "...",
    "badge": "未连接",
    "linked": false,
    "service_running": true,
    "auto_start_service": true,
    "auto_connect_on_plug": true,
    "launch_at_login": false,
    "login_item_needs_approval": false,
    "startup_summary": "...",
    "startup_error": null,
    "can_retry": false,
    "needs_restart": false,
    "fault": {
      "kind": "none",
      "title": "",
      "message": "",
      "action": "none",
      "action_label": "",
      "stop_command": "",
      "is_warning": false,
      "summary": ""
    }
  },
  "selected_link_id": null,
  "active_sessions": [
    {
      "link_id": 1,
      "device_id": "abc",
      "device_name": "MatePad Pro",
      "platform": "harmonyos | android | unknown",
      "state": "streaming",
      "badge": "已连接",
      "linked": true,
      "streaming": true,
      "stream_summary": "2880x1800 @ 60 Hz · HEVC",
      "position": "right | left | top | bottom",
      "work_mode": 0,
      "scale_preset": "largerText | standard | moreSpace",
      "scale_percent": 0,
      "current_dpi_scale_percent": 200,
      "recommended_dpi_scale_percent": 200,
      "available_dpi_scale_percents": [100, 125, 150, 175, 200],
      "hidpi_capable": true,
      "mirror_source_display_id": null,
      "mirror_source_device_name": "",
      "quality_preset": "standard | high | ultra | smooth",
      "max_bitrate_mbps": 0,
      "effective_color_space_label": "sRGB (BT.709)",
      "pixel_format_label": "NV12 (8-bit)",
      "hdr10_active": false,
      "fallback_8bit": false,
      "mic_enabled": false,
      "mic_muted": false,
      "mic_rms_level": 0.0,
      "live_fps": 60,
      "live_bitrate_mbps": 18.4,
      "input_event_count": 0,
      "display_id": 2,
      "is_lan": false,
      "transport_label": "USB",
      "lan_rtt_ms": 0.0,
      "lan_loss_pct": 0.0,
      "lan_fec_recovered": 0,
      "lan_silenced": false,
      "lan_fallback_reason": "none",
      "lan_target_bitrate_kbps": 0,
      "is_idle_static": false,
      "has_active_anomaly": false,
      "error": null
    }
  ],
  "pending_devices": [
    {
      "id": "dev-1",
      "name": "Mate 80 Pro Max",
      "manufacturer": "HUAWEI",
      "serial": "XXX",
      "platform": "harmonyos",
      "in_accessory_mode": true,
      "manual_only": false
    }
  ],
  "paired_devices": [
    {
      "id": "dev-1",
      "default_name": "Mate 80 Pro Max",
      "custom_name": "",
      "serial": "XXX",
      "manufacturer": "HUAWEI",
      "platform": "harmonyos",
      "allowed": true,
      "manual_connect_only": false,
      "online": false,
      "connected": false,
      "manually_disconnected": false,
      "passively_disconnected": false,
      "last_connected_epoch_s": 0,
      "last_resolution": "2880x1800",
      "preferred_position": "right",
      "scale_preset": "standard",
      "scale_percent": 0,
      "mirror_source_device_name": ""
    }
  ],
  "topology_displays": [
    {
      "id": 1,
      "name": "Built-in Retina Display",
      "is_primary": true,
      "is_virtual": false,
      "is_deskmate_virtual": false,
      "x": 0.0,
      "y": 0.0,
      "width": 1707.0,
      "height": 1067.0,
      "scale": 2.0,
      "refresh_hz": 60,
      "linked_link_id": null
    }
  ],
  "physical_displays": [
    { "id": 1, "name": "Mac 主屏", "is_primary": true, "pixel_width": 3414, "pixel_height": 2134 }
  ],
  "display_choices": [],
  "selected_display_id": null,
  "capture_and_input": {
    "video_enabled": true,
    "input_enabled": true,
    "clipboard_sync_enabled": true,
    "auto_virtual_display": true,
    "window_snapback_enabled": true,
    "default_position": "right",
    "default_virtual_scale_percent": 0,
    "negotiated_refresh_label": "60 Hz",
    "idle_fps_policy": { "enabled": true, "idle_fps": 15, "active_fps": 60 },
    "touch_input_mode": "compatible_gestures",
    "multi_finger_gesture_mode": "auto",
    "game_touch_multi_finger_gestures": false,
    "pointer_speed_gain": 1.0,
    "hardware_hdr10_supported": false,
    "touch_capability": {
      "virtual_hid_available": false,
      "fallback_active": false,
      "active_backend_label": "兼容手势映射",
      "status_detail": ""
    }
  },
  "permissions_and_drivers": {
    "screen_permission": true,
    "input_permission": true,
    "is_elevated": false,
    "uipi_prompt_visible": false,
    "uipi_prompt_title": "",
    "uipi_prompt_detail": "",
    "uipi_target_name": "",
    "driver_missing": false,
    "candidate_driver_missing": false,
    "driver_hint": "",
    "has_wdi_bind_helper": false,
    "winusb_binding": false,
    "winusb_bind_message": "",
    "usbdk_installed": false,
    "usbdk_active": false,
    "usbdk_installing": false,
    "usbdk_install_message": "",
    "usb_conflicts": [],
    "usb_conflicts_resolving": false,
    "usb_conflicts_message": "",
    "vdd_installed": false,
    "vdd_active": false,
    "vdd_backend_name": "",
    "vdd_status_detail": ""
  },
  "audio_mic": {
    "audio_target_device_ids": [],
    "audio_mute_host": false,
    "audio_active": false,
    "audio_error": null,
    "virtual_mic_installed": false,
    "virtual_mic_busy": false,
    "virtual_mic_device_name": "",
    "virtual_mic_status_message": null,
    "auto_switch_default_input_for_virtual_mic": true
  },
  "lan": {
    "enabled": true,
    "running": false,
    "tcp_port": 19820,
    "local_ip": "",
    "local_ips": [],
    "usb_ips": [],
    "local_interfaces": [{ "name": "en0", "ip": "192.168.101.100", "is_usb": false }],
    "usb_tether_device_detected": false,
    "usb_tether_rndis_detected": false,
    "host_fingerprint": "",
    "pin": "",
    "pin_locked": false,
    "qr_remaining_seconds": 0,
    "qr_uri": "",
    "trusted_count": 0,
    "trusted_devices": [],
    "mdns_status": "未发布",
    "error": "",
    "firewall_hint": "",
    "firewall_public_missing": false,
    "firewall_fixing": false,
    "firewall_fix_message": ""
  },
  "usb_net": {
    "supported": true,
    "installed": false,
    "enabled": false,
    "routing_mode": "direct_only",
    "status": "",
    "error": null
  },
  "update": {
    "current_version": "2.3.0",
    "phase": "idle | checking | upToDate | available | downloading | verifying | installing | failed",
    "available_version": null,
    "release_notes": "",
    "release_url": "",
    "progress": 0.0,
    "downloaded_bytes": 0,
    "total_bytes": 0,
    "status_text": "",
    "error_message": null,
    "auto_check_updates": true,
    "mirror_prefix": "",
    "skipped_version": null,
    "is_skipped": false,
    "last_checked_text": "",
    "restart_requested": false,
    "legacy_file_count": 0,
    "legacy_total_bytes": 0,
    "legacy_cleanup_message": ""
  },
  "diagnostic_text": "",
  "recent_logs": []
}
```

> 平台可选字段统一使用默认值填充（例如 macOS 的 `usbdk_*`/`winusb_*` 为 `false`/`""`，Windows 的 `screen_permission`/`input_permission` 为 `true`），确保 Rust 侧无需 `#[cfg]` 分支即可反序列化与渲染。

macOS 的 `physical_displays` 来自后端的物理显示器清单，会话的 `mirror_source_display_id` 同时用于镜像采集与数位板输入映射。用 `session.set_mirror_source` 传入物理显示器 ID 可固定目标，传入 `null` 则跟随主屏。

同一设备的 `paired_devices[].manual_connect_only` 为保存的连接策略。工作台按设备 ID 将该值用于在线和待连接卡片。待连接设备缺少配对记录时使用 `pending_devices[].manual_only`。

### 1.3 高频性能遥测（零拷贝 POD）

继续使用 `DmHostEvent { kind = DM_HOST_EVENT_PERF_SAMPLE, perf = DmPerfSample }`（40 字节 POD）；Phase 1 在 `DmPerfSample._reserved` 或 `event.code` 低位扩展 `link_id` 索引（多链路悬浮面板切换时按 `event.code` 过滤）。

---

## 2. 命令接口表（UI → Native Backend）

全部命令通过 `dm_host_exec_command(handle, command_id, args_json)`（拓扑拖拽高频提交走 `dm_host_apply_display_layout`）分发：

macOS 的以下设置在命令参数 `mode` 和对应快照字段使用相同的标识。

| 命令 | 快照字段 | macOS 标识 |
| --- | --- | --- |
| `touch.set_mode` | `capture_and_input.touch_input_mode` | `native_touch`、`virtual_trackpad`、`compatible_gestures`、`single_touch_only` |
| `touch.set_gesture_mode` | `capture_and_input.multi_finger_gesture_mode` | `auto`（跟随系统）、`three_or_four_fingers`、`three_fingers`、`four_fingers` |
| `usb_net.set_routing_mode` | `usb_net.routing_mode` | `direct_only`、`share_internet` |

| `command_id` | `args_json` | macOS `AppController` 方法 | Windows `HostController` 方法 |
| --- | --- | --- | --- |
| **服务与生命周期** | | | |
| `host.shutdown` | `{}` | 同步停止嵌入式后端并解除事件回调，可重复调用。句柄随后仍须由 `dm_host_destroy` 释放。 | — |
| `service.set_running` | `{"enabled":bool}` | `setServiceRunning(_:)` | `set_service_running(bool)` |
| `service.retry` | `{}` | `retry()` | `retry()` |
| `service.set_auto_start` | `{"enabled":bool}` | `setAutoStartService(_:)` | `set_auto_start_service(bool)` |
| `service.set_auto_connect_on_plug` | `{"enabled":bool}` | `setAutoConnectOnPlug(_:)` | `set_auto_connect_on_plug(bool)` |
| `service.set_launch_at_login` | `{"enabled":bool}` | `setLaunchAtLogin(_:)` | `set_launch_at_login(bool)` |
| `service.open_startup_settings` | `{}` | （系统设置引导，复用 `openPermission`） | `open_startup_settings()` |
| **会话与多屏拓扑** | | | |
| `session.select_link` | `{"link_id":u64}` | `selectLink(_:)` | `select_link(uint64_t)` |
| `session.disconnect_link` | `{"link_id":u64}` | `disconnectLink(_:)` | `disconnect_link(uint64_t)` |
| `session.set_position` | `{"link_id":u64,"position":"right"}` | `setPosition(_:for:)` | `set_link_position(uint64_t, DisplayPosition)` |
| `session.set_work_mode` | `{"link_id":u64,"mode":i32}` | `setWorkMode(_:for:)` | `set_link_work_mode(uint64_t, WorkMode)` |
| `session.set_scale_preset` | `{"link_id":u64,"preset":"standard"}` | `setScalePreset(_:for:)` | `set_link_scale_preset(uint64_t, DisplayScalePreset)` |
| `session.set_scale_percent` | `{"link_id":u64,"percent":i32}` | （映射至 `setScalePreset` / no-op） | `set_link_scale_percent(uint64_t, int)` |
| `session.set_mirror_source` | `{"link_id":u64,"display_id":u32\|null,"device_name":str}` | `setMirrorSourceDisplay(_:for:)` | `set_link_mirror_source(uint64_t, string)` |
| `session.set_quality_preset` | `{"link_id":u64,"preset":"standard"}` | （`DeviceChannel.qualityPreset` + `restartCapture`） | `set_link_quality_preset(uint64_t, StreamQualityPreset)` |
| `session.set_max_bitrate_mbps` | `{"link_id":u64,"mbps":u16}` | （`DeviceChannel` + 编码器动态码率） | （补充 `HostController` 入口或随 `quality` 下发） |
| `session.toggle_mic` | `{"link_id":u64}` | `toggleLinkMic(_:)` | `toggle_link_mic(uint64_t)` |
| `display.set_auto_virtual` | `{"enabled":bool}` | `setAutoVirtual(_:)` | `set_auto_virtual_display(bool)` |
| `display.set_window_snapback` | `{"enabled":bool}` | `setWindowSnapbackEnabled(_:)` | `set_window_snapback_enabled(bool)` |
| `display.set_default_position` | `{"position":"right"}` | `setDefaultPosition(_:)` | `set_default_position(DisplayPosition)` |
| `display.set_default_virtual_scale` | `{"percent":i32}` | （no-op，macOS 用 preset） | `set_default_virtual_scale_percent(int)` |
| `display.choose_source` | `{"display_id":u32\|null,"handle":u64}` | `chooseSource(_:)` | `choose_monitor(uintptr_t)` |
| `display.refresh` | `{}` | `refreshSnapshotFromBridge()` + `rearrangeAllVirtualDisplays()` | `refresh_displays()` |
| `display.apply_layout` | POD `dm_host_apply_display_layout` | `applyDisplayLayout(_:)` | `apply_display_layout(vector<MonitorPlacement>)` |
| `display.set_idle_fps_policy` | `{"enabled":bool,"idle_fps":i32,"active_fps":i32}` | `setIdleFrameRatePolicy(_:)` | （Phase 1 按需补齐） |
| **采集开关与剪贴板** | | | |
| `capture.set_video_enabled` | `{"enabled":bool}` | `setVideo(_:)` | `set_video_enabled(bool)` |
| `capture.set_input_enabled` | `{"enabled":bool}` | `setInput(_:)` | `set_input_enabled(bool)` |
| `clipboard.set_sync_enabled` | `{"enabled":bool}` | `setClipboardSyncEnabled(_:)` | `set_clipboard_sync_enabled(bool)` |
| **设备管理** | | | |
| `device.connect_pending` | `{"device_id":str}` | `connectPendingDevice(_:)` | `connect_pending_device(string)` |
| `device.reconnect` | `{"device_id":str\|null}` | `reconnectDevice(_:)` | `reconnect_device(string)` |
| `device.set_allowed` | `{"device_id":str,"allowed":bool}` | `setDeviceAllowed(id:allowed:)` | `set_device_allowed(string, bool)` |
| `device.set_manual_only` | `{"device_id":str,"manual_only":bool}` | `setDeviceManualConnectOnly(id:manualOnly:)` | `set_device_manual_connect_only(string, bool)` |
| `device.set_preferred_position` | `{"device_id":str,"position":"right"\|null}` | `setDevicePreferredPosition(id:position:)` | `set_device_preferred_position(string, optional)` |
| `device.rename` | `{"device_id":str,"name":str}` | `renameDevice(id:name:)` | `rename_device(string, string)` |
| `device.remove` | `{"device_id":str}` | `removeDevice(id:)` | `remove_device(string)` |
| `device.refresh` | `{}` | `refreshPairedDevices()` | `refresh_devices()` |
| **LAN / USB 网络** | | | |
| `lan.set_enabled` | `{"enabled":bool}` | `setLanEnabled(_:)` | `set_lan_service_enabled(bool)` |
| `lan.select_ip` | `{"ip":str}` | `selectLanIp(_:)` | `set_lan_preferred_ip(string)` |
| `lan.refresh_pairing` | `{}` | `refreshLanPairing()` | `refresh_lan_pairing()` |
| `lan.revoke_device` | `{"fingerprint":str}` | （按需补充或走 `clearLanTrustedDevices`） | `revoke_lan_device(string)` |
| `lan.clear_trusted` | `{}` | `clearLanTrustedDevices()` | `clear_lan_trusted_devices()` |
| `lan.fix_firewall` | `{}` | （no-op） | `fix_lan_firewall_async()` |
| `usb_net.set_enabled` | `{"enabled":bool}` | `setUsbNetEnabled(_:)` | （no-op，Windows 走 RNDIS） |
| `usb_net.set_routing_mode` | `{"mode":str}` | `setUsbNetRoutingMode(_:)` | （no-op） |
| `usb_net.install` | `{}` | `installUsbNetHelper()` | （no-op） |
| `usb_net.uninstall` | `{}` | `uninstallUsbNetHelper()` | （no-op） |
| `usb_net.reconnect` | `{}` | `reconnectUsbNetHelper()` | （no-op） |
| **音频与虚拟麦克风** | | | |
| `audio.set_device_enabled` | `{"device_id":str,"enabled":bool}` | `setAudioDeviceEnabled(_:_:)` | `set_audio_device_enabled(string, bool)` |
| `audio.set_mute_host` | `{"muted":bool}` | `setAudioMuteHost(_:)` | `set_audio_mute_host(bool)` |
| `audio.set_auto_switch_mic` | `{"enabled":bool}` | `setAutoSwitchDefaultInputForVirtualMic(_:)` | `set_auto_switch_default_input_for_virtual_mic(bool)` |
| `mic.install_driver` | `{"auto_enable_link_id":u64\|null}` | `installVirtualMicDriver(autoEnableLinkID:)` | `refresh_virtual_mic_driver()`（VB-Cable 引导） |
| `mic.uninstall_driver` | `{}` | `uninstallVirtualMicDriver()` | （no-op） |
| **触控与手势** | | | |
| `touch.set_mode` | `{"mode":str}` | `setTouchInputMode(_:)` | `set_touch_input_mode(TouchInputMode)` |
| `touch.set_gesture_mode` | `{"mode":str}` | `setMultiFingerGestureMode(_:)` | `set_multi_finger_gesture_mode(MultiFingerGestureMode)` |
| `touch.set_game_multi_finger` | `{"enabled":bool}` | （no-op） | `set_game_touch_multi_finger_gestures(bool)` |
| `touch.set_pointer_speed_gain` | `{"gain":f64}` | `setPointerSpeedGain(_:)` | （no-op） |
| `touch.open_trackpad_settings` | `{}` | `openTrackpadSettings()` | （系统设置 URI） |
| **权限、驱动与提权引导** | | | |
| `permission.open` | `{"screen":bool}` | `openPermission(screen:)` | （no-op） |
| `permission.request_accessibility` | `{"reset_stale":bool}` | `requestAccessibilityPermission(resetStale:)` | （no-op） |
| `driver.bind_winusb` | `{}` | （no-op） | `bind_winusb_driver()` |
| `driver.install_usbdk` | `{}` | （no-op） | `install_usbdk_driver()` |
| `driver.scan_usb_conflicts` | `{}` | （no-op） | `scan_usb_conflicts_now()` |
| `driver.resolve_usb_conflicts` | `{}` | （no-op） | `resolve_usb_conflicts()` |
| `driver.dismiss_usb_conflicts` | `{}` | （no-op） | `dismiss_usb_conflicts()` |
| `uipi.dismiss_prompt` | `{}` | （no-op） | `dismiss_uipi_prompt()` |
| `uipi.elevated_restart` | `{}` | （no-op） | `trigger_elevated_restart()` |
| **更新** | | | |
| `update.check` | `{"manual":bool}` | `UpdateManager.checkForUpdates` | `check_for_updates(bool)` |
| `update.check_on_reopen` | `{}` | `UpdateManager.checkForUpdatesIfThrottled`（遵守自动检查开关与 30 分钟节流） | — |
| `update.skip` | `{}` | `UpdateManager.skipAvailableUpdate` | `skip_available_update()` |
| `update.install` | `{}` | `UpdateManager.installUpdate` | `install_available_update()` |
| `update.set_auto_check` | `{"enabled":bool}` | `UpdateManager.setAutoCheck` | `set_auto_check_updates(bool)` |
| `update.set_mirror_prefix` | `{"prefix":str}` | `UpdateManager.setMirrorPrefix` | `set_update_mirror_prefix(string)` |
| `update.cleanup_legacy` | `{}` | （no-op） | `cleanup_legacy_update_files()` |

---

## 3. 双端最小静态库剥离清单

### 3.1 macOS → `libdeskmate_macos_backend.a`

- **保留（进入后端静态库）**：
  - **C++ / Obj-C**：`core/src/*.cpp`（13 文件）、`apps/common/src/{aoa,clipboard_sync,connection_diagnostics,lan_socket,lan_host_service,performance_diagnostics}.cpp`、`apps/macos-host/Sources/Bridge*.cpp`（5 文件）、`DMVirtualDisplay.m`、`DMVirtualHID.m`、`desktop-core`（Rust staticlib，或仅在最终二进制链接一次避免重复符号）。
  - **Swift 业务与控制层**（37 文件）：
    `AnnexB.swift`、`AppControllerBridge.swift`、`AppControllerCapture.swift`、`AppControllerControls.swift`、`AudioCapturePipeline.swift`、`BridgeHandle.swift`、`CapturePipeline.swift`、`ClipboardSyncCoordinator.swift`、`DeviceChannel.swift`、`DisplaySession.swift`、`DisplayTopology.swift`、`DockVisibilityPolicy.swift`、`IdleFramePacer.swift`、`InputEventValues.swift`、`InputInjector.swift`、`LanDiscoveryPublisher.swift`、`LiveTouchInputSink.swift`、`MacSystemPowerPolicy.swift`、`MultiFingerGestureRouter.swift`、`PairedDeviceStore.swift`、`PowerKeepAliveController.swift`、`StartupServiceManager.swift`、`TouchBarActionRouter.swift`、`TouchBarCoordinator.swift`、`TouchBarLyricsService.swift`、`TouchBarMediaRemoteClient.swift`、`TouchBarSpectrumAnalyzer.swift`、`TouchBarSystemAdapters.swift`、`TouchInputMode.swift`、`TouchInputSink.swift`、`TrackpadKeyboardInjector.swift`、`UpdateManager.swift`、`UsbNetHelperManager.swift`、`VideoEncoder.swift`、`VirtualMicManager.swift`、`WindowSnapbackManager.swift`、`WindowSnapbackPlanner.swift`
  - **共享纯模型（解耦 `HostWindow.NavMode` 后保留）**：`HostWindowState.swift`（剔除 `HostWindowModel` 视图草稿字段或保留纯 `HostWindowState` struct）。
  - **新 C-ABI 胶水**：`desktop/native-shims/macos/SwiftBackendShim.swift`（`@_cdecl` 导出 + `-import-objc-header deskmate_host_ffi.h`）。
- **剔除（旧 AppKit / SwiftUI 界面，共 15 文件）**：
  `main.swift`、`MainMenu.swift`、`AppControllerStatusBar.swift`、`HostWindow.swift`、`HostWindowDevices.swift`、`HostWindowDiagnostics.swift`、`HostWindowOverview.swift`、`HostWindowSettings.swift`、`DeviceContextMenuView.swift`、`OinkTheme.swift`、`PerformanceMetrics.swift`、`PerformanceMonitorPanel.swift`、`SpatialDisplayArrangerView.swift`、`StudioGlyph.swift`、`StudioTheme.swift`。
- **随 `.app` Bundle 保留的辅助产物**：`libDMMediaRemoteAdapter.dylib`、`dm-mediaremote-adapter.pl`、`DeskMateVirtualMic.driver`、`DeskMateUsbNetHelper`、`libusb-1.0.0.dylib`。
- **链接 flags（macOS 15.0+，`MACOSX_DEPLOYMENT_TARGET=15.0`）**：
  `Accelerate`、`AppKit`、`AudioToolbox`、`CoreAudio`、`CoreFoundation`、`CoreGraphics`、`CoreImage`、`CoreMedia`、`CoreVideo`、`IOKit`、`ScreenCaptureKit`、`VideoToolbox`、`ApplicationServices`、`ServiceManagement`、`UserNotifications`、`-lc++`、`-lusb-1.0`、`-L/usr/lib/swift`、`-L<XcodeToolchain>/usr/lib/swift/macosx`、`-Wl,-rpath,/usr/lib/swift`（**避免**在 Swift 静态库里重复链接 `desktop-core`，统一由 Rust 侧 `deskmate-app` 链接唯一一份 `deskmate_desktop_core`）。

### 3.2 Windows → `deskmate_windows_backend.lib`

- **保留（进入后端静态库）**：
  - `core/src/*.cpp`（13 文件）
  - `apps/common/src/*.cpp`（不含测试与纯客户端；按现有 `CMakeLists.txt` `deskmate_platform_common`）
  - `apps/windows-host/src/`（35 个业务后端文件 + 1 个 `studio_ui_model.cpp`，合计 36 文件）：
    `aoa_links.cpp`、`audio_capture.cpp`、`capture_encoder.cpp`、`capture_encoder_common.cpp`、`capture_encoder_mft.cpp`、`color_convert.cpp`、`display_path_planner.cpp`、`display_topology.cpp`、`host_controller.cpp`、`host_controller_actions.cpp`、`host_controller_lan.cpp`、`host_controller_media.cpp`、`host_controller_usb.cpp`、`host_settings_persistence.cpp`、`host_state.cpp`、`input_injector.cpp`、`input_synthetic_planner.cpp`、`input_touch_sink.cpp`、`lan_link_transport.cpp`、`libusb_aoa.cpp`、`libusb_transport.cpp`、`monitor_layout.cpp`、`multi_finger_gesture.cpp`、`qr_encoder.cpp`、`touchbar_coordinator.cpp`、`touchbar_lyrics.cpp`、`touchbar_spectrum.cpp`、`trackpad_engine.cpp`、`updater.cpp`、`usb_onboarding.cpp`、`virtual_display.cpp`、`virtual_display_planner.cpp`、`virtual_mic.cpp`、`window_snapback.cpp`、`window_snapback_planner.cpp`
  - **关键保留项**：**`studio_ui_model.cpp` / `studio_ui_model.hpp`**（`host_controller.cpp`、`host_controller_actions.cpp`、`host_state.cpp`、`host_settings_persistence.cpp` 均依赖其中的主题/性能环形缓冲/DPI 工具函数）。
  - **新 C-ABI 胶水**：`desktop/native-shims/windows/WindowsBackendShim.cpp`（持有 `std::unique_ptr<HostController>` 与由 `WindowsHostEvents.cpp` 创建的隐藏顶层窗口承接 `WM_POWERBROADCAST`/`WM_WTSSESSION_CHANGE`/`WM_DEVICECHANGE`/`WM_DISPLAYCHANGE`/`WM_CLIPBOARDUPDATE`）。
- **剔除（旧 Win32/D2D UI 和入口）**：
  `main.cpp`、`studio_ui.cpp`、`studio_ui_devices.cpp`、`studio_ui_glyph.cpp`、`studio_ui_glyph_data.cpp`、`studio_ui_overview.cpp`、`studio_ui_perf.cpp`、`studio_ui_popover.cpp`、`studio_ui_popup_menu.cpp`、`studio_ui_primitives.cpp`、`studio_ui_settings.cpp`（以及 `studio_ui_internal.hpp`、`studio_ui_glyph_data.hpp`）。
- **系统链接库（去掉纯 UI 专属库 `d2d1`/`dwrite` 后保留；`window_snapback.cpp` 依赖 `DwmGetWindowAttribute` 故 `dwmapi` 必留）**：
  `dwmapi`、`d3d10`、`d3d11`、`dxgi`、`windowsapp`、`d3dcompiler`、`dxguid`、`mfplat`、`mfreadwrite`、`mfuuid`、`wmcodecdspuuid`、`shcore`、`shell32`、`advapi32`、`wtsapi32`、`winmm`、`avrt`、`winhttp`、`ws2_32`、`iphlpapi`、`bcrypt`、`ntdll`、`userenv`、`synchronization`、`imm32`、`windowscodecs`、`ole32`、`oleaut32`、`user32`、`gdi32`、`setupapi`、`cfgmgr32` + MSVC 编译的 `libusb-1.0.lib`。
- **实测编译注意（MSVC + 真实 `libusb`）**：`apps/windows-host/src/libusb_transport.cpp` 在 `WIN32_LEAN_AND_MEAN` 下已于 `<windows.h>` / `<libusb-1.0/libusb.h>` 之前补充 `#include <winsock2.h>` 以定义 `struct timeval`。
- **注意避免 `desktop-core` 双重符号**：与 macOS 同理，当被 Rust `desktop/` 链接时，`deskmate_windows_backend.lib` **不要**打包 `deskmate_desktop_core.lib`（仅在 CMake 外部引用头文件），由 Rust workspace 的 `deskmate-app` 统一提供唯一符号源。

### 3.3 Windows MSVC CRT 决策：`/MD`（默认） vs `/MT`（`+crt-static`）

正式包通过 `build-portable.ps1` 对原生库使用 `/MT`，并为 Rust 启用 `+crt-static`。以下为早期验证记录。

| 维度 | `/MD`（动态 CRT，当前 POC 默认） | `/MT`（静态 CRT，`target-feature=+crt-static`） |
| --- | --- | --- |
| 与 Rust `x86_64-pc-windows-msvc` 兼容性 | **开箱即用**，所有 crates.io C/C++ 依赖（如 `ring`/`aws-lc`/`cmake`）默认 `/MD` | 需全局配置 `.cargo/config.toml` + `CFLAGS=/MT`，第三方 build script 可能偶发 `LNK2038` |
| 产物大小（`deskmate-desktop.exe`） | 较小（实测 Release **`10.60 MB`**） | 略增 ~0.5–1 MB |
| 用户分发体验 | 需目标机存在 VC++ 2015–2022 Redistributable（Win11 通常已有，旧 Win10 可能缺失） | **单文件免安装运行库**，与原 `build-portable.ps1` 体验完全一致 |
| **Phase 1 建议** | **开发与 CI 阶段继续 `/MD`**（保证构建速度与生态零摩擦） | **发布打包前（Phase 3 / Inno Setup 或 Portable 版）**再验证全栈 `/MT` 或直接由安装器附带 `vc_redist.x64.exe`（推荐后者，最稳妥） |
