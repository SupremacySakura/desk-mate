# 桌面端迁移至 Rust + GPUI 与统一业务编排架构

Status: accepted (2026-12-26) — 演进自 [ADR-0010](./0010-desktop-rust-cpp-boundary.md)

## 背景

[ADR-0010](./0010-desktop-rust-cpp-boundary.md) 确立了 DeskMate 的四层语言边界：四端共享协议核心（`core/`、`apps/common/`）保持 C++20，桌面端共享纯算法（`desktop-core/`）与高权限网络守护进程（`apps/macos-host/UsbNetHelper-rs/`）采用零依赖 Rust，而 macOS 与 Windows 的原生框架及 UI 层各自使用 SwiftUI / AppKit 与 Win32 / Direct2D 维护。

随着功能迭代，桌面端代码呈现出显著的双端重复与状态漂移：

1. **纯 UI 层重复维护**：macOS（`~7.7k` LOC SwiftUI / AppKit）与 Windows（`~10.8k` LOC Win32 + Direct2D `studio_ui*`）合计约 `18.5k` LOC 的视觉布局、组件、交互与悬浮监控面板高度重合，每次视觉或功能变更均需双端同步开发与对齐。
2. **业务编排层语义分叉**：配置持久化、配对设备存储、诊断日志、自动更新调度与状态机协调（macOS `AppController*` / `PairedDeviceStore` / `UpdateManager`，Windows `host_controller*` / `host_state` / `host_settings_persistence` / `updater`）长期双端独立演进，增加了测试与回归成本。
3. **OS 强绑定底层仍需保留原生实现**：macOS `ScreenCaptureKit` / `VideoToolbox` / `CGVirtualDisplay` / `InputInjector`（约 `25k` LOC）与 Windows `DXGI` / `MFT` / `Parsec VDD` / `WASAPI` / `SyntheticPointer`（约 `42k` LOC）经过大量真机兼容性验证，重写风险远大于收益。

因此，在保留四端 C++20 协议真源与零依赖 `desktop-core/` / `UsbNetHelper-rs/` 的前提下，本 ADR 正式记录桌面端 UI 与业务编排向 Rust + GPUI 演进的 9 项核心决策（D1–D9）。

## 与 ADR-0010 的演进关系

| 层次 | ADR-0010（基线） | ADR-0011（演进后） | 说明 |
| --- | --- | --- | --- |
| **四端共享协议核心**（`core/`、`apps/common/`） | C++20，零外部依赖 | **保持不变（C++20，零外部依赖）** | 仍是 macOS / Windows / Android / HarmonyOS NEXT 唯一协议真源。 |
| **桌面共享纯算法**（`desktop-core/`） | Rust，零外部依赖 | **保持不变（Rust，零外部依赖）** | 继续独立编译与测试，不被 UI 依赖树污染；`desktop/` workspace 通过路径依赖复用。 |
| **特权网络守护进程**（`UsbNetHelper-rs/`） | Rust，零外部依赖 | **保持不变（Rust，零外部依赖）** | 保持最小攻击面与独立构建。 |
| **桌面业务编排**（配置/日志/更新/会话调度） | macOS Swift / Windows C++20 双份 | **迁移至 Rust（`deskmate-app`）** | 零依赖 `gpui`，作为桌面端唯一状态写者与持久化入口。 |
| **桌面 UI 层**（主窗/悬浮性能窗/Quiet Squircle 原语） | macOS SwiftUI / Windows Direct2D | **迁移至 Rust + GPUI（`deskmate-ui-kit` / `deskmate-ui`）** | 双端共用一套 GPU 加速 UI，仅托盘收敛为双端原生轻量菜单。 |
| **OS 强绑定底层**（虚拟屏/采集/编码/输入/USB/LAN） | Swift/Obj-C 与 C++20 各自直接承载 UI | **保留为独立静态库，经统一极简 C-ABI 挂接** | 通过 `desktop/ffi/include/deskmate_host_ffi.h` 暴露给 `deskmate-platform`。 |
| **Windows 桌面端构建链** | CI 用 MSVC + 远程机用 llvm-mingw（双链） | **统一迁移至 MSVC + Windows SDK（含 `fxc.exe`）** | 仅针对新 GPUI 桌面构建；`desktop-core/` 本身仍保持可移植性。 |

## 核心决策（D1–D9）

### D1：重构边界
**UI 层（GPUI）+ 桌面业务编排（配置、日志、自动更新、会话调度）全迁 Rust**；`core/` 与 `apps/common/` 继续保持 C++20 四端唯一协议真源，`desktop-core/` 与 `UsbNetHelper-rs/` 保持零外部 crate 依赖。

### D2：进程模型与 macOS 后端
采用**单进程架构**；macOS 进程内保留现有 Swift / Objective-C / C++ 后端作为独立缓存静态库，通过薄 C-ABI（`@_cdecl`）挂接至 Rust `deskmate-platform` trait。Swift 后端不得调用 `NSApplication.shared.run()`，主事件循环与 `ActivationPolicy`（`.regular` ⇄ `.accessory`）由 Rust 侧协调。

### D3：Windows 工具链与体量预算
Windows 远程构建机（`192.168.43.4`）迁移至 **`x86_64-pc-windows-msvc` + Visual Studio Build Tools + Windows SDK（含 `fxc.exe`）**，与 GitHub CI 统一为单链构建；接受桌面可执行文件体积增至 `~15–35 MB` 预算及合理的外部 Rust crate 依赖。

### D4：特殊窗口与托盘边界
**主窗口（Studio 主界面）与悬浮性能监控面板**全部迁移至 GPUI；顶部状态栏 / 系统托盘收敛为**双端原生轻量菜单**（macOS `NSStatusItem` / `NSMenu` + `.accessory` 隐 Dock，Windows `Shell_NotifyIconW` 原生菜单，取消 Windows 自定义 Direct2D 托盘 Popover）。

### D5：GPUI 生态与组件库
锁定 **crates.io 官方 `gpui`**（通过 `Cargo.lock` 固定版本，禁用 Linux-only 默认特性 `wayland`/`x11` 避免 macOS/Windows 拉取无关依赖），并在其上自研轻量 **Quiet Squircle / 类 Oink** 基础组件库（`deskmate-ui-kit`），直接加载渲染 `shared/icons/svg/` Quiet Glyph 图标；不引入重型第三方 UI 组件库以避免双重版本耦合。

### D6：FFI 契约与构建解耦
双端统一采用**极简 C-ABI**（不透明句柄 `DmHostHandle` + `#[repr(C)]` POD 结构体 + 函数指针回调，头文件唯一真源位于 `desktop/ffi/include/deskmate_host_ffi.h`，延续 `deskmate_desktop_core.h` 风格）。底层 C++ / Swift 后端编为独立缓存静态库，确保日常调整 GPUI UI 布局时**零触发底层重编译**。

### D7：落地节奏与风控门禁
严格执行 **Phase 0 垂直切片 POC 硬门禁**（在独立目录 `desktop/` 验证，不改动现有生产路径）。全部硬约束通过后，进入双端同步迁移并在同一大版本统一切换 GPUI、下线旧 SwiftUI 与 Direct2D UI。

### D8：老用户数据无损迁移
启用统一跨平台配置文件 **`config-v2.json`**（Rust `serde` 序列化，位于各平台标准应用数据目录），首次启动自动无损导入老 macOS（`PairedDeviceStore` JSON / `window-snapback-v1.json` / `UserDefaults`）与老 Windows（`HostPreferences` `settings.json` / LAN 信任密钥），且**保留旧文件不删除**，以支持安全回滚。

### D9：无障碍与渲染兜底
上线底线包括：完整键盘导航与焦点环、系统浅深色自动跟随、减弱动态效果开关、中文 CJK 字体回退与 IME 候选窗定位、以及 Windows DX11 / WARP 软渲染启动兜底；接受 GPUI 阶段性弱化屏幕阅读器（VoiceOver / 讲述人）支持。

## Cargo Workspace 分层

独立 workspace 位于 `desktop/`，不影响仓库根目录 `Makefile`、`CMakeLists.txt` 及移动端构建：

```text
desktop/
├── Cargo.toml                      # workspace 根，锁定 gpui 与共享依赖
├── ffi/include/deskmate_host_ffi.h # 双端唯一纯 C99 ABI 头文件
└── crates/
    ├── deskmate-app/               # 纯 Rust（零依赖 gpui）：AppState、config-v2.json、老配置迁移、desktop-core 集成
    ├── deskmate-platform/          # 平台 traits、repr(C) FFI 绑定、mock fallback、原生轻量托盘抽象
    ├── deskmate-ui-kit/            # GPUI Quiet Squircle token、基础原语、Quiet Glyph SVG 加载器
    ├── deskmate-ui/                # Studio 主窗口（含拓扑画布、CJK/IME 输入框）+ 悬浮性能监控面板
    └── deskmate-desktop/           # 应用二进制入口（含 --smoke-test 自检模式）
```

## 线程与事件流模型

1. **后端 → UI 单向推送**：底层 C++ / Swift 线程绝不直接访问 GPUI 视图或 Entity，状态变化经 `DmHostEventCallback` 打包为 POD 事件写入 Rust 有界通道，由 GPUI 异步任务唤醒主线程更新状态。
2. **UI → 后端非阻塞命令**：拓扑拖拽、主题切换等纯 UI 与纯算法交互直接走 Rust（`desktop-core`），耗时系统操作（建屏、驱动检查、更新下载等）由后台工作线程异步执行，确保 UI 恒定高帧率响应。

## 风险与缓解

- **GPUI 上游 API 变更**：所有 `gpui` 调用收口于 `deskmate-ui-kit` 与 `deskmate-ui`，`deskmate-app` 保持零依赖 `gpui`，并锁定 `Cargo.lock`。
- **macOS `NSApplication` / `NSStatusItem` 协同**：Phase 0 实测 GPUI 接管主循环后关闭窗口切 `.accessory` 隐 Dock 与托盘唤醒行为，防止主线程死锁或 Dock 残留。
- **Windows 置顶无边框悬浮窗与托盘**：Phase 0 实测透明圆角、置顶层级（`WS_EX_TOPMOST` / `WS_EX_TOOLWINDOW`）、异 DPI 缩放、WARP 软渲染与托盘事件循环兼容性。
- **二进制体积与编译时长**：通过关闭 GPUI Linux 默认特性、缓存底层静态库并保持 `deskmate-app` 无 UI 依赖，控制增量 UI 编译在秒级且 release 产物在预算内。

## Phase 0 Go/No-Go 验收清单

- [ ] 双端一键编译通过，release 体积 `<= 35 MB`
- [ ] macOS GPUI 生命周期 + 托盘唤醒 + `.accessory` 隐 Dock 正常（后续接真实 Swift `@_cdecl` 静态库）
- [ ] 置顶无边框悬浮性能面板：圆角半透明、整卡拖拽不吞按钮点击、Mini/Expanded 切换、60Hz 折线绘制
- [ ] 交互式拓扑画布集成 `desktop-core` 实时吸附 + Quiet Glyph SVG 图标加载 + 浅深色/减弱动态效果
- [ ] 中文 CJK 排版与 IME 输入法候选窗定位正常 + Windows WARP 软渲染不崩溃
