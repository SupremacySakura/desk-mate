# Windows Native Shim（C++20 C-ABI v2 静态库与 MSVC 脚手架）

Phase 1B Windows 侧 C-ABI v2 垫片，直接实现正式契约头文件 [`../../ffi/include/deskmate_host_ffi.h`](../../ffi/include/deskmate_host_ffi.h) 的全部 9 个符号：

- `dm_host_abi_version`（返回 `2u`）
- `dm_host_create` / `dm_host_destroy`
- `dm_host_set_event_callback`
- `dm_host_request_refresh`
- `dm_host_enumerate_displays`
- `dm_host_apply_display_layout`
- `dm_host_get_state_json`
- `dm_host_exec_command`

## 两种 CMake 构建模式

| 选项 | 说明 | 产出静态库 |
| --- | --- | --- |
| `DESKMATE_WIN_SHIM_REAL_BACKEND=OFF`（默认） | 轻量 Win32 `DisplayConfig` / `Monitor` / `DPI` 垫片（快速单测与 UI 迭代） | `deskmate_windows_shim.lib` |
| `DESKMATE_WIN_SHIM_REAL_BACKEND=ON` | **Phase 1B 正式模式**：直连真实 `deskmate::windows::HostController`（`core/src` 13 `.cpp` + `apps/common/src` 14 `.cpp` + `apps/windows-host/src` 36 非 UI `.cpp` 含 `virtual_mic.cpp` 与 `studio_ui_model.cpp` + MSVC `libusb-1.0.lib`，零 `d2d1`/`dwrite`） | `deskmate_windows_shim.lib`、`deskmate_windows_backend.lib`、`deskmate_platform_common.lib`、`deskmate_protocol.lib` |

> **关键约束**：`DESKMATE_WIN_SHIM_REAL_BACKEND=ON` **不会**将 `deskmate_desktop_core.lib` 打包进任何 C++ 静态库，以便 Rust workspace 的 `deskmate-app` 作为唯一符号源链接（避免重复符号）；独立运行 `poc_verify_win.exe` 时由 CMake 自动引用 `DESKMATE_DESKTOP_CORE_LIB` 或调用 Cargo 构建。

## 文件组成

- `WindowsBackendInternal.hpp`：共享 JSON 编码/解析、FNV-1a、Win32 EDID 友好名查询声明
- `WindowsBackendJson.cpp`：`HostUiState` → `PHASE1_FFI_SPEC.md` Schema v2 UTF-8 JSON 序列化（真实 EDID 名称兜底增强）
- `WindowsBackendCommands.cpp`：全部核心 `command_id` → `HostController` 方法路由
- `WindowsBackendShim.cpp`：双模式 ABI v2 导出实现、异步事件/性能遥测/剪贴板 Toast 轮询线程与安全销毁等待
- `poc_verify_win.c`：9 符号 C11 冒烟校验程序

## 一键远程构建与验收脚本（推荐）

从 macOS 开发机直接驱动局域网 MSVC 构建机（默认 `Administrator@192.168.101.76`，自动使用 `~/.ssh/windows_ed25519` 并强制 `-o IdentityAgent=none`）：

```bash
# 真实 HostController 后端 + 单测 + Clippy + Release 构建 + Session 2 交互桌面冒烟 + 取回预览 exe
bash desktop/scripts/build-windows-gpui-remote.sh --mode=real --test --clippy --smoke-test --fetch

# 秒级 UI 增量迭代（跳过 C++ 后端静态库重编）
bash desktop/scripts/build-windows-gpui-remote.sh --mode=real --skip-shim --smoke-test

# 轻量 Win32 垫片模式（对应 native-shim feature）
bash desktop/scripts/build-windows-gpui-remote.sh --mode=lite --test --smoke-test
```

取回的预览二进制输出至 `dist/windows/DeskMate-GPUI-preview.exe`（严禁污染仓库根目录）。

## 手动构建命令（MSVC 19.44 + Ninja）

在 `vcvars64.bat` 开发者环境中执行：

```powershell
# 轻量模式
cmake -S desktop\native-shims\windows -B C:\dm\buildwork\win-shim-lib -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build C:\dm\buildwork\win-shim-lib
C:\dm\buildwork\win-shim-lib\poc_verify_win.exe

# Phase 1B 真实 HostController 后端模式
cmake -S desktop\native-shims\windows -B C:\dm\buildwork\win-shim-real -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  -DDESKMATE_WIN_SHIM_REAL_BACKEND=ON `
  -DDESKMATE_LIBUSB_INCLUDE_DIR=C:\dm\deps\libusb-msvc\include `
  -DDESKMATE_LIBUSB_LIBRARY=C:\dm\deps\libusb-msvc\lib\libusb-1.0.lib
cmake --build C:\dm\buildwork\win-shim-real
C:\dm\buildwork\win-shim-real\poc_verify_win.exe
```

## Rust `deskmate-platform/build.rs` 链接 `REAL_BACKEND=ON` 清单

1. 静态库（按依赖顺序，均位于 `DESKMATE_NATIVE_LIB_DIR` + `C:\dm\deps\libusb-msvc\lib`）：
   - `deskmate_windows_shim`
   - `deskmate_windows_backend`
   - `deskmate_platform_common`
   - `deskmate_protocol`
   - `libusb-1.0`
2. 系统 `.lib`（**无** `d2d1` / `dwrite`，**保留** `dwmapi` 供 `window_snapback.cpp`）：
   `dwmapi`、`d3d10`、`d3d11`、`dxgi`、`windowsapp`、`d3dcompiler`、`dxguid`、`mfplat`、`mfreadwrite`、`mfuuid`、`wmcodecdspuuid`、`shcore`、`shell32`、`advapi32`、`wtsapi32`、`winmm`、`avrt`、`winhttp`、`ws2_32`、`iphlpapi`、`bcrypt`、`ntdll`、`userenv`、`synchronization`、`imm32`、`windowscodecs`、`ole32`、`oleaut32`、`user32`、`gdi32`、`setupapi`、`cfgmgr32`。
3. CRT 一致性：全栈统一采用 `/MD`（`MultiThreaded$<$<CONFIG:Debug>:Debug>DLL`），匹配 Rust `x86_64-pc-windows-msvc` 默认 CRT。

## 已知边界与后续计划

- `apps/windows-host/src/studio_ui_model.cpp` 仍被 `HostController` 依赖，已纳入 `deskmate_windows_backend.lib`。
- 旧 D2D UI（`main.cpp` 及 11 个 `studio_ui*` 渲染文件）已完整剥离。
- `apps/windows-host/src/libusb_transport.cpp` 已在 `<windows.h>` / `<libusb-1.0/libusb.h>` 前补加 `#include <winsock2.h>` 以解决 MSVC `WIN32_LEAN_AND_MEAN` 下 `struct timeval` 缺失。
- 后续阶段可继续为 `DmHostHandle` 挂载隐藏 `HWND_MESSAGE` 消息窗口，将 `WM_POWERBROADCAST` / `WM_WTSSESSION_CHANGE` / `WM_DEVICECHANGE` / `WM_DISPLAYCHANGE` / `WM_CLIPBOARDUPDATE` 原生转发进 `HostController`。
