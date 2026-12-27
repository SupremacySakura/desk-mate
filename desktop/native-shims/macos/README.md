# macOS Native Shim（Swift `@_cdecl` 静态库 · ABI v2）

在不调用 `NSApplication.shared.run()` 的前提下，将 macOS 后端编为静态库 `libdeskmate_macos_shim.a`，通过 `@_cdecl` 导出正式 C-ABI v2（[`../../ffi/include/deskmate_host_ffi.h`](../../ffi/include/deskmate_host_ffi.h)），供 Rust `deskmate-platform` / `deskmate-desktop`（GPUI）直接链接运行。

## 双模式构建

### 1. `--mode=lite`（默认，快速轻量开发模式）
仅编译 `SwiftBackendShim.swift`，秒级产出 `build/libdeskmate_macos_shim.a`（**`108 KB`**），真实枚举显示器与 `NSWorkspace` 电源通知并实现全部 9 个 ABI v2 符号的轻量状态机。

```bash
bash desktop/native-shims/macos/build_macos_shim.sh --mode=lite
```

### 2. `--mode=real`（Phase 1B 正式真实后端模式）
将 `apps/macos-host` 非 UI 业务后端（40 个 Swift 业务文件 + `deskmate-cabi` Rust 静态库（C ABI + C++20 facade，替代原 `core/` 与 `apps/common/`） + `Bridge*.cpp` 5 文件 + `DMVirtualDisplay.m` + `DMVirtualHID.m` + `EmbeddedStubs.swift` + `RealBackendJson.swift` + `SwiftBackendShimReal.swift`）打包为 `build/real/libdeskmate_macos_shim.a`（**`7.9 MB`**）：

- macOS 原生后端由 `apps/macos-host/Sources/` 构建成静态库。GPUI 应用负责窗口、托盘和应用事件循环。
- **不包含 `libdeskmate_desktop_core.a`**：由 Rust workspace `deskmate-app` 统一提供唯一一份 `desktop-core` 符号，防止重复符号链接冲突。
- **真实引擎能力**：完整包含 VirtualDisplay、ScreenCaptureKit、VideoToolbox、VirtualHID/InputInjector、AudioCapture、VirtualMic、UsbNetHelper、PairedDeviceStore、UpdateManager、LanDiscoveryPublisher、ClipboardSyncCoordinator、WindowSnapback 与 Bridge USB/LAN。

```bash
bash desktop/native-shims/macos/build_macos_shim.sh --mode=real
```

正式构建与打包会编译并链接 `poc_verify_c`，包括 C 结构体布局的静态断言，并通过 `--abi-only` 校验 ABI 版本。若要手动运行真实后端冒烟测试，请在专用测试机执行 `desktop/native-shims/macos/build/real/poc_verify_c`。完整测试会启动主机服务并尝试修改系统显示器布局。

GPUI 退出前会同步调用 `host.shutdown`。实后端在主线程恢复系统默认麦克风并销毁 Bridge，随后仍可用 `dm_host_destroy` 释放句柄。更新下载、验签和启动替换进程成功后，AppKit 走同一退出流程。

## 导出 ABI v2 符号（全部 9 个）

- `dm_host_abi_version`
- `dm_host_create`
- `dm_host_destroy`
- `dm_host_set_event_callback`
- `dm_host_request_refresh`
- `dm_host_enumerate_displays`
- `dm_host_apply_display_layout`
- `dm_host_get_state_json`
- `dm_host_exec_command`

## `--mode=real` 链接 flags（供 `deskmate-platform/build.rs` 接入）

- **静态库**：`desktop/native-shims/macos/build/real/libdeskmate_macos_shim.a`（需 `-force_load` / `+whole-archive`）
- **依赖库**：`-lc++`、`-lusb-1.0`（`LIBUSB_PREFIX` 优先 `apps/macos-host/build/libusb-arm64-macos15.0`，否则回退 Homebrew `libusb`）
- **系统 Frameworks（15 项）**：
  `Accelerate`、`AppKit`、`AudioToolbox`、`CoreAudio`、`CoreFoundation`、`CoreGraphics`、`CoreImage`、`CoreMedia`、`CoreVideo`、`IOKit`、`ScreenCaptureKit`、`VideoToolbox`、`ApplicationServices`、`ServiceManagement`、`UserNotifications`
- **Swift 运行时与 rpath**（`MACOSX_DEPLOYMENT_TARGET=15.0`）：
  `-L<XcodeToolchain>/usr/lib/swift/macosx`、`-L/usr/lib/swift`、`-Wl,-rpath,/usr/lib/swift`、`-Wl,-rpath,<LIBUSB_PREFIX>/lib`

## 实测验证结果（arm64 macOS 15.0）

- **`--mode=real`**：
  - `build/real/libdeskmate_macos_shim.a`：**`7.9M`**（零 Swift 错误，全部 9 个 `_dm_host_*` 符号导出）
  - `build/real/poc_verify_c`（链接真实 `libdeskmate_desktop_core.a` + `libusb-1.0` + 15 frameworks）：
    - `abi_version=2`、`online_display_count=1`（`Mac 主屏 1920x1080@2.00`）
    - 拉取真实 `HostStateSnapshot` JSON：`state_json_len=3682 rev=4`
    - 实测派发 `service.set_running`、`displays.refresh`、`lan.refresh_pairing`、`dm_host_apply_display_layout`、`dm_host_request_refresh` → `events_seen=7 state_dirty_seen=4 OK`，优雅退出零崩溃零挂起。
- **`--mode=lite`**：
  - `build/libdeskmate_macos_shim.a`：**`108K`**
  - `poc_verify_c`：`state_json_len=1165 rev=1`、`events_seen=8 state_dirty_seen=5 OK`。
