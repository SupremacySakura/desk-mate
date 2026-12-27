# 桌面端 Rust / C++20 / Swift 语言边界与分阶段引入策略

桌面工作台与 Windows 正式构建已迁移至 GPUI / MSVC。当前实现见 [ADR-0011](./0011-desktop-gpui-rust-architecture.md) 和 [Windows 远程构建](../windows-remote-build.md)。

Status: accepted (2026-12-25) — **部分边界已被 [ADR-0012](./0012-unified-rust-core-and-mobile-migration.md) 取代（2026-12-27 起 Phase 5 代码单栈收口完成）**

> **状态更新（2026-12-27）**：本 ADR 第 1 层「`core/`、`apps/common/` 保持 C++20 四端共享核心」的决策已在 ADR-0012 中演进为 Rust `deskmate-protocol` / `deskmate-transport` 单栈，且随着 Phase 5 物理删除 `core/`、`apps/common/`、Android `client_engine.cpp` / `jni_bridge.cpp` 与 HarmonyOS `device_engine.cpp` 正式落地。当前桌面 C++ 桥通过 `deskmate-cabi` C ABI 与 `cpp/include/deskmate/` 零逻辑 facade 调 Rust，Android 为纯 Rust JNI，HarmonyOS 为薄 `napi_init.cpp` + `libdeskmate_ohos_ffi.a`。下文背景与分层表保留 2026-12-25 决策时的历史事实，不再代表当前目录结构。

## 背景

DeskMate 当前同时维护四端代码：

1. 四端共享协议与会话核心（`core/`、`apps/common/`，C++20，零外部依赖，已含大量确定性单测）通过源码直编接入 macOS Host、Windows Host、Android 离线 `package_apk.sh` 与 HarmonyOS NEXT OHOS NDK。
2. 桌面端存在大量仅 macOS / Windows 共享的纯算法与状态机（如窗口回位规划、多屏拓扑吸附求解、触控板/多指手势路由等），目前分别以 Swift（`apps/macos-host/Sources/`）与 C++（`apps/windows-host/src/`）双份手工维护，长期迭代已出现可观测的语义漂移（drift）。例如：
   - `WindowSnapbackPlanner`：Swift 与 C++ 在标题匹配大小写敏感度、前缀得分与 6 字节公共前缀回退、`wasZoomed` 对 `restoreFrame` 的短路行为及 `NaN`/`Inf` 防护上已不一致。
   - `DisplayTopology`：Swift 与 C++ 在多屏重叠消解（`snapToNearestFreeEdge` 与递归 `snap_dragged_display` 连锁 swap 风险）、编组拖拽（包围盒代理与逐成员碰撞检测）、锚点选择（共享边长与间距平方）及缩放后对齐边保持逻辑上已出现分叉。
3. macOS 端高权限网络守护进程 `DeskMateUsbNetHelper`（原 C++ 目录 `apps/macos-host/UsbNetHelper/` 已移除，现由 Rust 实现 [UsbNetHelper-rs](../../apps/macos-host/UsbNetHelper-rs/) 替代）以 root 权限解析来自外部 USB 设备的 RNDIS / DHCP / BPF 报文，内存安全风险显著高于普通用户态业务逻辑。
4. 移动端（Android 离线打包与 HarmonyOS NEXT OHOS NDK）对 Rust 的支持仍处于 Tier 3 / 工具链成本较高阶段，将四端共享 `core/` 迁往 Rust 会显著增加跨端构建复杂度且收益有限。

因此需要明确一条长期稳定、可执行的语言边界决策，并在零影响移动端的前提下渐进消除桌面端双份逻辑漂移、提升高权限守护进程的内存安全性。

## 决策

### 1. 四层语言边界矩阵

| 层次 | 目录 / 模块 | 语言 | 核心理由与约束 |
| --- | --- | --- | --- |
| **1. 四端共享核心** | `core/`、`apps/common/` | **C++20** | 直接源码编译进 Android 离线 `package_apk.sh` 与 HarmonyOS NEXT OHOS NDK（避免 Rust Tier 3 风险）；保持零外部依赖与 23k+ LOC 确定性测试体系。 |
| **2. 桌面端共享纯逻辑与高权限报文守护进程** | `desktop-core/`（thin C-ABI `staticlib`）、[apps/macos-host/UsbNetHelper-rs/](../../apps/macos-host/UsbNetHelper-rs/)（Phase 2，已替代原 C++ `UsbNetHelper`） | **Rust** | 对移动端零影响；消除约 29k LOC 桌面端 Swift/C++ 双份纯逻辑的语义漂移；为 root 权限 RNDIS/DHCP/BPF 解析守护进程提供内存安全保证；要求零外部或极简外部 crate 依赖。 |
| **3. macOS 原生框架与 UI** | `apps/macos-host/` | **Swift / Objective-C** | 保持最小 C++ / C-ABI 胶水层收口于 `DMBridge.h` 后，直接调用 AppKit / SwiftUI / ScreenCaptureKit / CoreGraphics / Accessibility 等原生 API。 |
| **4. Windows 原生框架与 UI** | `apps/windows-host/` | **C++20** | 直接调用 Direct2D / DXGI / D3D11 / MFT / WGC / Parsec VDD / WASAPI / Win32 SyntheticPointer 与 CCD API，通过薄 C-ABI 头文件调用 `desktop-core`。 |

### 2. 新功能语言选型检查清单（3 条速判）

新增模块或重构现有逻辑前，按顺序检查：

1. **Android 或 HarmonyOS NEXT 是否需要直接编译该逻辑？**
   - 是 → **C++20**（放入 `core/` 或 `apps/common/`）。
   - 否 → 进入第 2 条。
2. **是否为 macOS 与 Windows 共享的纯算法/状态机，或解析不可信外部报文的特权守护进程？**
   - 是 → **Rust**（纯逻辑进入 `desktop-core/` 并暴露薄 C-ABI；特权报文解析进入对应 Rust 守护进程）。
   - 否 → 进入第 3 条。
3. **是否直接绑定单一桌面 OS 的窗口、图形、音频、驱动或 UI 框架？**
   - 是 → 该端原生语言（macOS 用 **Swift / Objective-C**，Windows 用 **C++20**）。

### 3. Windows 双工具链策略

为兼顾 GitHub CI 原生校验与局域网便携单文件发布包构建，`desktop-core` 在 Windows 上采用双 target 支持：

- **PR 门禁 CI（`windows-latest`）**：使用 `x86_64-pc-windows-msvc`，与原生 MSVC `cl.exe` + Ninja 构建链一致。
- **发布与局域网远程构建机（`192.168.43.4`）**：使用 `x86_64-pc-windows-gnullvm` 静态链接进 `桌伴副屏.exe`（衔接 [build-portable.ps1](../../apps/windows-host/build-portable.ps1) 的 llvm-mingw UCRT 工具链，且 `-WorkDir` / 中间产物目录保持在源码树外，如 `C:\dm\buildwork`）。
- **C-ABI 约束**：`desktop-core` 对外仅暴露 `#[repr(C)]` POD 结构体与 `extern "C"` 函数，禁止跨 ABI 边界抛异常、传递 Rust/C++ 容器或释放对端分配的内存。

### 4. 分阶段迁移路线

1. **Phase 1a（`WindowSnapbackPlanner` + `DisplayTopology`）**：建立 `desktop-core/` 与最小 C-ABI 头文件，率先收口双端已有明确漂移的两个纯规划器；两端保留各自的 OS 坐标转换、窗口/显示器枚举、持久化与 UI 交互状态包装。
2. **Phase 1b（`TrackpadEngine` + `MultiFingerGestureRouter`）**：将桌面端触控板与多指手势路由纯状态机迁入 `desktop-core/`。
3. **Phase 2（`DeskMateUsbNetHelper` + 可选纯规划器）**：将高权限 macOS RNDIS / DHCP / BPF 守护进程逐步迁移至 Rust，并按需收口其他仅桌面共享的纯规划逻辑。

## 权衡与边界

- **不迁移动端共享核心**：虽然 Rust 也能交叉编译至 Android/OHOS，但在离线打包与 OHOS NDK Tier 3 支持下维护成本高于收益；`core/` 与 `apps/common/` 保持纯 C++20 是更稳妥的工程边界。
- **接受薄 C-ABI 边界开销**：纯规划器与状态机均以低频控制面/交互帧调用（远低于音视频数据面），POD 数组与 UTF-8 切片拷贝开销可忽略，且显著降低 ABI 耦合与跨语言调试难度。
- **严格克制 crate 依赖**：`desktop-core/` 优先仅使用 Rust `std`（零外部 crate），确保离线/远程构建可复现且二进制体积可控。
- **兼容既有磁盘持久化格式**：Phase 1a 中 macOS 与 Windows 的既有快照 JSON 文件结构（`window-snapback-v1.json` 与 Windows `devices` 数组 schema）暂时保留在各端原生存储层，待后续版本如需统一再显式设计迁移方案，避免破坏老用户数据。
