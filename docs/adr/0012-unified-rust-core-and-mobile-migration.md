# 统一 Rust 四端核心与移动端引擎迁移架构

Status: accepted (2026-12-27) — 演进自 [ADR-0010](./0010-desktop-rust-cpp-boundary.md) 与 [ADR-0011](./0011-desktop-gpui-rust-architecture.md)

## 背景与前提变化

[ADR-0010](./0010-desktop-rust-cpp-boundary.md) 确立了「四端共享核心保留 C++20、桌面纯逻辑与特权守护进程迁 Rust」的基线；[ADR-0011](./0011-desktop-gpui-rust-architecture.md) 进一步将桌面端 UI 与业务编排统一至 Rust + GPUI，但仍保留 `core/` 与 `apps/common/` 为 C++20 唯一协议真源。

随着工具链演进与移动端代码规模增长，ADR-0010 当时的关键约束已发生根本变化：

1. **OHOS 工具链阻塞消除**：在 `rustc 1.101.0` 中，`aarch64-unknown-linux-ohos` 已升格为官方 **Tier 2 with Host Tools**，`rustup` 直接提供预编译 `std`，消除了 ADR-0010 时对 HarmonyOS NEXT Rust 仍处 Tier 3、维护成本过高的顾虑。
2. **移动端双端纯逻辑重复维护**：Android 端与 HarmonyOS 端 UI 之下的纯业务逻辑（不含界面视图、字形数据等）已积累约 **13.6k 行纯 Java** 与 **11.1k 行纯 ArkTS**，形成 **30 个同名对等文件**；双端长期手工同步迭代易出现语义漂移。同时，HarmonyOS 端因缺乏原生主机侧单测运行环境，依赖约 **5k 行（5,045 行）Python 代理测试脚本**间接校验 ArkTS 行为，重构与回归成本显著上升。
3. **双移动端 C++ 引擎高度重合**：Android `client_engine.cpp`（迁移期 C++ 引擎，已删除）（4,903 行）与 HarmonyOS `device_engine.cpp`（迁移期 C++ 引擎，已删除）（5,205 行）合计约 **10.1k 行**，其中会话调度、重连状态机、视频恢复、输入与音频路由等 **75%–80% 逻辑重合**。
4. **移动端 NDK 系统依赖均为纯 C ABI**：Android（`AMediaCodec` / `AAudio` / `ANativeWindow` / `poll` / `eventfd`）与 HarmonyOS（`OH_VideoDecoder` / `OHAudio` / `OH_NativeXComponent` / `poll` / `eventfd`）全部核心系统能力均暴露纯 C ABI，不存在对 C++ 运行时或 STL 的强绑定，Rust 可通过极简 `extern "C"` 直接调用。

因此，本 ADR 决定在**保留移动端原生 UI 壳**与**不重写桌面系统底层**的前提下，将四端共享协议/传输底座及双移动端纯逻辑与会话引擎全面收敛至统一的 Rust workspace。

## 与 ADR-0010 / ADR-0011 的演进关系

| 层次 | ADR-0010 / ADR-0011（基线） | ADR-0012（演进后） | 说明 |
| --- | --- | --- | --- |
| **四端共享协议核心**（`core/`，~19.4k 行） | C++20，零外部依赖 | **Rust（`deskmate-protocol`）** | 经黄金字节门禁与跨语言互操作验证后替代 `core/`，成为四端唯一协议真源。 |
| **四端共享传输与通用层**（`apps/common/`，~14.0k 行） | C++20，零外部依赖 | **Rust（`deskmate-transport`）** | 替代 `apps/common/` 中的 AOA / LAN / Annex-B / 剪贴板 / 更新验签 / 诊断等跨端模块。 |
| **桌面共享纯算法**（`desktop-core/`） | Rust，零外部依赖 | **保持不变（Rust，零外部依赖）** | 继续独立编译测试，通过路径依赖或 C-ABI 被桌面端复用。 |
| **特权网络守护进程**（`UsbNetHelper-rs/`） | Rust，零外部依赖 | **保持不变（Rust，零外部依赖）** | 保持最小攻击面与独立构建。 |
| **桌面端 C++ / Swift 兼容接缝** | 直接 `#include "deskmate/*.hpp"` | **Rust C-ABI 静态库（`deskmate-cabi`）** | 覆盖 macOS 3 文件与 Windows 17 个公共头依赖，零破坏过渡。 |
| **桌面 UI 与业务编排**（`desktop/`） | Rust + GPUI + `deskmate-app` | **逐步直连 Rust crate** | 长期消除桌面端 Rust → C++ → Rust 往返胶水；macOS Swift / Windows C++ 底层维持原状。 |
| **移动端纯逻辑与会话引擎** | Java/ArkTS 双份 + `client_engine.cpp`/`device_engine.cpp` | **Rust（`deskmate-mobile-core` + `deskmate-mobile-engine`）** | 统一 30 个对等逻辑文件与双端引擎，仅保留 3 个媒体后端 trait。 |
| **移动端 UI 壳与系统媒体 API** | Android Java 17 / HarmonyOS ArkTS | **保持原生 UI 壳** | 保留各自硬解零拷贝、压感悬停与轻量离线打包优势。 |

## 目标架构图

```mermaid
flowchart TD
    subgraph Desktop["桌面端（保留 OS 系统底层）"]
        DUI["Rust + GPUI 工作台 (desktop/)"]
        MacOS["macOS Host (Swift / Obj-C / SCK / VT)"]
        WinOS["Windows Host (C++20 / DXGI / MFT / VDD)"]
    end

    subgraph Mobile["移动端（保留原生 UI 壳）"]
        AndUI["Android 原生 UI 壳 (Java 17 + NativeBridge)"]
        OhosUI["HarmonyOS 原生 UI 壳 (ArkTS / ArkUI + XComponent + 透明笔承接层)"]
    end

    subgraph RustCore["统一 Rust 核心底座"]
        CABI["deskmate-cabi (staticlib: macOS 3 文件 / Windows 17 头文件)"]
        JNI["Android FFI (jni crate + 手写 extern C 媒体绑定)"]
        NAPI["HarmonyOS FFI (ohos-rs/napi-ohos + XComponent + 手写 extern C)"]
        MEng["deskmate-mobile-engine (3 个媒体后端 trait)"]
        MCore["deskmate-mobile-core (收口 30 个对等纯逻辑模块)"]
        Trans["deskmate-transport (替代 apps/common/)"]
        Proto["deskmate-protocol (替代 core/)"]
    end

    DUI --> Trans
    DUI --> Proto
    MacOS --> CABI
    WinOS --> CABI
    CABI --> Trans
    CABI --> Proto

    AndUI --> JNI
    OhosUI --> NAPI
    JNI --> MEng
    NAPI --> MEng
    MEng --> MCore
    MCore --> Trans
    MEng --> Trans
    Trans --> Proto
```

```text
统一目标分层（自上而下依赖单向流动）：
  Android Java 17 UI / HarmonyOS ArkTS UI     macOS Swift / Windows C++ 底层     desktop/ (GPUI)
           │                    │                       │                             │
      jni crate           ohos-rs/napi-ohos       deskmate-cabi (staticlib)           │
           └─────────┬──────────┘                       │                             │
             deskmate-mobile-engine                     │                             │
          (VideoDecoder / AudioPlayer / MicCapture)     │                             │
                     │                                  │                             │
             deskmate-mobile-core                       │                             │
             (30 个对等纯逻辑模块)                       │                             │
                     └───────────────┬──────────────────┘                             │
                             deskmate-transport  ◄────────────────────────────────────┘
                               (替代 apps/common/)
                                     │
                             deskmate-protocol
                               (替代 core/)
```

## 核心决策（D1–D8）

### D1：保留移动端原生 UI 壳
**保留 Android Java 17 + [`package_apk.sh`](../../apps/android-client/package_apk.sh) 无 Gradle 离线打包，以及 HarmonyOS ArkTS / ArkUI + `XComponent` + 透明笔承接层**。明确**不**将移动端 UI 迁移至 GPUI、Slint 或 Makepad，核心原因如下：

- **零拷贝硬解视频路径**：Android `Surface` / `ANativeWindow` 与 HarmonyOS `XComponent` 原生渲染管线直接承载解码帧输出，跨平台自绘框架易破坏硬解直显通道并增加功耗与端到端延迟。
- **HDR10 PQ 与 120Hz LTPO 高刷适配**：原生视图合成器与系统色域/帧率调度（LTPO 可变刷新率）直接协同，第三方跨端 UI 引擎在移动端的 HDR 色管与高刷帧 pacing 尚不成熟。
- **M-Pencil / S-Pen 压感与悬停**：HarmonyOS 透明笔承接层与 Android `MotionEvent` 直通原生笔事件（压感、倾斜、悬停、侧键、低延迟预测），避免跨端手势抽象吞噬精度或破坏系统手写反馈。
- **2.1 MB 轻量离线包预算**：保持无重型 UI 引擎与无 Gradle 依赖，确保单 APK 可通过 `package_apk.sh` 秒级离线出包并维持极小分发体积。

### D2：四端共享底座全面迁 Rust
新建两个平台无关的 Rust crate，逐步完整替代既有 C++20 共享底座：

- **`deskmate-protocol`**（替代 `core/`）：承载线缆帧编解码（`DM` 帧头、分片/重组、字节序读写）、控制 opcode、输入/音频/剪贴板/TouchBar 协议结构、会话状态机（host/device）、时钟同步、恢复策略、优先级调度、LAN 策略与 `lan_fec` / `lan_crypto`。
- **`deskmate-transport`**（替代 `apps/common/`）：承载 Annex-B 解析、AOA / AOA HID 传输、音频无锁环形缓冲、剪贴板同步、连接与性能诊断、LAN socket / host / client 服务、会话配置档、更新清单与签名校验（`update_crypto` / `update_manifest`）及跨平台 UTF-8 路径处理。

### D3：双移动端重复逻辑与引擎统一收口
新建两个移动端共享 Rust crate，从根源消除双端漂移与 Python 代理测试负担：

- **`deskmate-mobile-core`**：收口 Android（13.6k 行 Java）与 HarmonyOS（11.1k 行 ArkTS）之间 **30 个同名对等纯逻辑文件**（连接状态协调、重连策略、手势与笔映射、压感曲线、快捷键/TouchBar/VibeCoding 模型、诊断聚合、偏好归一化等）。全部由 `cargo test` 在宿主侧直接进行原生确定性单元测试，逐步淘汰约 5k 行 HarmonyOS Python 代理测试脚本。
- **`deskmate-mobile-engine`**：统一替代 `client_engine.cpp`（迁移期 C++ 引擎，已删除）（4,903 行）与 `device_engine.cpp`（迁移期 C++ 引擎，已删除）（5,205 行）中重合的 75%–80% 会话与媒体调度逻辑。平台差异仅收敛为 **3 个媒体后端 trait**（由各自平台的纯 C-API 适配层实现）：
  1. `VideoDecoderBackend`（硬件视频解码与帧恢复输出：`AMediaCodec` + `ANativeWindow` / `OH_VideoDecoder` + `OH_NativeXComponent`）
  2. `AudioOutputBackend`（低延迟下行音频播放：`AAudio` / `OHAudio`）
  3. `MicCaptureBackend`（上行麦克风采集与生命周期管理：`AAudio` / `OHAudio`）

### D4：移动端 FFI 选型
遵循「最小绑定面、零重型 C `-sys` 依赖、保持离线可复现」原则：

- **Android**：使用 `jni` crate 衔接既有 Java 17 [`NativeBridge.java`](../../apps/android-client/app/src/main/java/dev/deskmate/client/NativeBridge.java)，**保持无 Gradle 离线构建**，由 `package_apk.sh` 调起 `cargo build --target aarch64-linux-android`（及所需 ABI）并将产物 `.so` 打入 APK。
- **HarmonyOS NEXT**：使用 `ohos-rs` / `napi-ohos` 及 `XComponent` 绑定衔接 ArkTS 层与 `entry/src/main/cpp` 对应能力（面向 `aarch64-unknown-linux-ohos` Tier 2 工具链）。
- **媒体与系统 C-API**：`AMediaCodec`、`AAudio`、`ANativeWindow`、`OH_VideoDecoder`、`OHAudio`、`OH_NativeXComponent`、`poll`、`eventfd` 等统一采用**手写精简 `extern "C"` 声明**，**禁止引入 C `-sys` crate（如依赖 `bindgen` + libclang 的自动生成包）**，以完整适配 OHOS musl 工具链与 Android/HarmonyOS 离线构建环境。

### D5：桌面端零破坏过渡接缝
不重写 macOS Swift / Objective-C（ScreenCaptureKit、VideoToolbox、CGVirtualDisplay、Accessibility）与 Windows C++20（DXGI、D3D11、MFT、WGC、Parsec VDD、WASAPI、SyntheticPointer、CCD）系统底层。提供 **`deskmate-cabi` 静态库** 与精简纯 C 头文件作为零破坏过渡接缝：

- **macOS**：完整覆盖现有 3 个直接引用 `deskmate/` 的源文件：
  - [`apps/macos-host/Sources/BridgeInternal.hpp`](../../apps/macos-host/Sources/BridgeInternal.hpp)
  - [`apps/macos-host/Sources/BridgeUsbIo.cpp`](../../apps/macos-host/Sources/BridgeUsbIo.cpp)
  - [`apps/macos-host/tests/lan_bridge_test.cpp`](../../apps/macos-host/tests/lan_bridge_test.cpp)
- **Windows**：完整覆盖现有 **17 个公共头依赖**（6 个来自 `core/`：`byte_io`、`clock`、`lan_policy`、`lan_transport`、`protocol`、`session`；11 个来自 `apps/common/`：`annex_b`、`aoa`、`clipboard_sync`、`connection_diagnostics`、`lan_host_service`、`lan_socket`、`performance_diagnostics`、`session_profile`、`update_crypto`、`update_manifest`、`utf8_path`）。
- ABI 边界延续 [ADR-0010](./0010-desktop-rust-cpp-boundary.md) 纪律：仅暴露 `#[repr(C)]` POD 结构体、不透明句柄与 `extern "C"` 函数，严禁跨边界 unwind 或跨分配器释放内存。

### D6：性能与安全硬约束
1. **SIMD 吞吐底线**：`lan_fec` 与 `lan_crypto` 须保留 **ARM NEON** 与 **x86 SSSE3** 手写/显式 SIMD 优化实现（含运行时特性检测与标量回退），基准测试吞吐须达原 C++20 实现的 **≥95%**。
2. **Release 崩溃语义**：所有移动端与 `cabi` 静态库发布构建配置 **`panic = "abort"`**，杜绝栈展开跨 FFI 边界引发未定义行为，同时降低二进制体积。
3. **实时音频回调约束**：下行播放与上行采集回调热路径须满足**零堆分配、无锁（lock-free）、无阻塞 syscall**，继续沿用单生产者单消费者环形缓冲契约。
4. **Android 16 KB ELF 页对齐**：所有打入 APK 的 Rust `.so` 须以 `-C link-arg=-Wl,-z,max-page-size=16384` 编译，并在离线打包流水线通过 **`zipalign -c -P 16`** 硬校验。

### D7：双轨影子验证与黄金字节门禁
在移除任何旧 C++20 实现前，必须同时满足以下两道硬门禁：

1. **黄金字节逐字节一致**：Rust `deskmate-protocol` 必须 100% 通过 [`testdata/golden/manifest.txt`](../../testdata/golden/manifest.txt) 中的全部 **28 条**黄金测试向量（帧头、分片、错误码、control/input/pen/clipboard/mic/color_profile/audio_uplink 载荷逐字节一致）。
2. **跨语言互操作测试**：建立 Rust ↔ C++ 双向会话互操作测试（Rust Host ↔ C++ Device 与 C++ Host ↔ Rust Device），覆盖握手、视频分片重组、控制指令往返、FEC 恢复、加密通道及断线重连。

迁移期间采用**双轨影子验证**：先以构建开关切换 Rust / C++ 实现并完成全套契约与真机回归，**确认无回归后才删除旧 C++ 对应实现**。

### D8：分阶段路线（Phase 0–5）与 CI 门禁

| 阶段 | 范围与交付物 | 退出/切换标准 |
| --- | --- | --- |
| **Phase 0：决策与基线** | 发布本 ADR-0012；固化基准测试基线（`lan_fec`/`lan_crypto` 吞吐、包体积、现有 28 条黄金向量）；确认 `rustc 1.101.0` 工具链矩阵。 | ADR 评审通过；基准数据与 CI 矩阵锁定。 |
| **Phase 1：协议与传输底座** | 实现 `deskmate-protocol`、`deskmate-transport` 与 `lan_fec`/`lan_crypto` 的 ARM NEON / x86 SSSE3 SIMD；启用 CI 的 `aarch64-unknown-linux-ohos` 交叉编译门禁。 | 28 条黄金字节 100% 通过；SIMD 吞吐 ≥95%；四目标（macOS/Windows/Android/OHOS）交叉编译全绿。 |
| **Phase 2：双轨互操作与桌面接缝** | 实现 `deskmate-cabi` 覆盖 macOS 3 文件与 Windows 17 个头文件；完成 Rust↔C++ 跨语言会话互操作测试与桌面端双轨影子验证。 | 桌面全量契约与远程 Windows MSVC 构建通过；`desktop/` 关键路径可直连 Rust crate。 |
| **Phase 3：移动端共享纯逻辑** | 实现 `deskmate-mobile-core` 收口 30 个对等纯逻辑文件；用原生 `cargo test` 覆盖原 Android Java 与 HarmonyOS Python 代理测试矩阵。 | 核心状态与边界用例 100% 对等；双端 UI 仅保留薄视图与绑定调用。 |
| **Phase 4：移动端统一引擎** | 实现 `deskmate-mobile-engine`（3 个媒体后端 trait）及 Android `jni` / HarmonyOS `ohos-rs` + 手写 `extern "C"` 媒体绑定；Android 集成 16 KB 页对齐校验。 | `zipalign -c -P 16` 通过；真机验证零拷贝硬解、HDR10 PQ、120Hz LTPO、M-Pencil/S-Pen 压感悬停、音频无断音。 |
| **Phase 5：退场与收口** | 移除已被替代的 `core/`、`apps/common/`、旧 `client_engine.cpp` / `device_engine.cpp` 及冗余 Python 代理测试脚本；同步更新架构文档与 CI 门禁。 | 仓库仅保留单一协议与移动端引擎真源；CI 全平台门禁稳定绿灯。 |

GitHub CI（[`.github/workflows/ci.yml`](../../.github/workflows/ci.yml)）自 Phase 1 起纳入 **`aarch64-unknown-linux-ohos` 交叉编译门禁**，使用 `rustup target add aarch64-unknown-linux-ohos` 与 `ohos` sysroot 对 `deskmate-protocol`、`deskmate-transport`、`deskmate-mobile-core`、`deskmate-mobile-engine` 执行编译检查，防止任何平台特定代码破坏 HarmonyOS 构建。

## 风险与缓解

- **SIMD 可移植性与性能回退**：通过 `std::arch` 条件编译 + 运行时特性探测隔离 NEON / SSSE3 实现，保留标量参考实现并在 CI 做双路径一致性校验，避免出现平台相关行为偏差。
- **OHOS NAPI 与 `XComponent` 生命周期错配**：将所有 `extern "C"` 句柄与回调注册收口于独立适配层，明确 UI 销毁、Surface 重建与引擎线程退出的销毁顺序，防止悬垂指针与重复释放。
- **无 Gradle 离线构建复杂度**：Android 侧严禁引入 Cargo Gradle 插件或联网拉取 `-sys` 依赖，所有 crate 依赖保持极简并支持离线缓存 / vendor 构建；`.so` 产物与 16 KB 页对齐检查全部固化进 `package_apk.sh`。
- **双轨期维护成本膨胀**：为 Phase 2–4 设置明确退出门禁与单功能切换开关，通过黄金字节与跨语言互操作测试后立即切主并安排 Phase 5 退场，避免两套核心长期并行演进。
- **二进制体积膨胀**：移动端启用 `panic = "abort"`、LTO 与 `strip`，严格避免拉入重型通用 crate 或跨平台 UI 框架，守住轻量 APK 交付预算。

## 当前实施状态

代码单栈收口（Phase 5）已于 **2026-12-27** 完成：仓库不再保留 C++/Rust 双轨协议或移动引擎开关。下文吞吐量、跨语言互操作与 MSVC 构建哈希等数值均保留自**迁移期双轨阶段实测记录**，用于历史追溯，对应临时目标（`make test-rust-interop`、`make test-rust-mobile-abi`、旧 C++ peer）已随 C++ 实现退役。

| 阶段 | 状态 | 已验证与收口说明 |
| --- | --- | --- |
| Phase 0 工具链与架构 | 已完成 | 建立 7-crate Rust workspace（`rustc 1.101.0`）、移动端 NDK / OHOS 交叉构建脚本（`scripts/build-mobile-rust.sh`）与 CI 检查；固化 `lan_fec` / `lan_crypto` 基准基线。 |
| Phase 1 协议核心 | 已完成 | 28 条黄金向量逐字节一致（`deskmate-protocol/tests/golden_tests.rs`）；迁移期 `DESKMATE_RUST_WIRE_PROTOCOL` 开/关双模式均通过 C++ 测试，且 Rust↔C++ 双向握手、首配、加密会话、多块 FEC 与断链 `TrustedReconnect` 互操作全部实测通过。迁移期 Apple Silicon 吞吐对照（C++20 `-O3` vs Rust `--release`）：`RS_ENC` **~100.6%**、`RS_DEC` **~99.8%**、`AEAD_SEAL` **~139.4%**、`AEAD_OPEN` **~139.6%**，均满足 ≥95% 门禁（历史采集数据，对应旧 C++ 实现已退役）。 |
| Phase 2 通用层与桌面 C ABI | 已完成（代码单栈） | `deskmate-transport` 与 `deskmate-cabi` 覆盖桌面全部 17 个公共头依赖；macOS `Bridge*.cpp` 与 Windows `HostController` / GPUI shim 均链接 `deskmate-cabi` 并 include `deskmate-cabi/cpp/include` facade（双轨宏已移除）。迁移期远程 Windows MSVC 构建曾以 `-DDESKMATE_RUST_WIRE_PROTOCOL=ON` 实测通过（历史哈希 `de7f3a2d...e658`）。C ABI 测试迁至 `tests/cpp/rust_cabi_test.cpp`，facade 冒烟位于 `rust/crates/deskmate-cabi/tests/cpp_facade_smoke.cpp`，统一由 `make test` 驱动。 |
| Phase 3 双移动纯逻辑 | 已完成（单一 Rust 真源） | `deskmate-mobile-core` 导出 `dm_mobile_core_v1`（热路径 `#[repr(C)]` + 25 个 JSON op），Android `jni_bridge.rs` 与 HarmonyOS `napi_init.cpp` / `RustCoreBridge.ets` 直接调用。ArkTS 同构 Python 回归脚本保留用于校验 UI 逻辑与桥契约（不依赖已删 C++ 文件）。 |
| Phase 4 统一移动引擎 | 已完成（生产单栈） | `deskmate-mobile-engine` 的 `MobileSessionRuntime` 通过 `MobileRuntimeApi` 版本化 C ABI（`dm_android_runtime_v1` / `dm_ohos_runtime_v1`）服务双移动端。Android 生产包只含 `libdeskmate_android_ffi.so` 纯 Rust JNI（`jni_bridge.rs` 63 方法）；HarmonyOS 生产 `libdeskmate_device.so` 只编译 `napi_init.cpp` 并链接 `libdeskmate_ohos_ffi.a`，`Index.d.ts` 50 个导出对齐。 |
| Phase 5 退场与收口 | **已完成代码单栈收口（2026-12-27）** | 物理删除 `core/`、`apps/common/`、Android 整个 `app/src/main/cpp/` 目录、HarmonyOS `device_engine.cpp/.hpp` 及旧包装头/策略头/4 个旧 C++ 测试，以及旧 C++ peer `rust_interop_peer.cpp` 与 `cpp_interop_tests.rs`。会话/协议/LAN 高价值 C++ 测试迁至 `tests/cpp/` 链接 `libdeskmate_cabi.a`；数位板笔输入/目标分辨率/0x1D 与性能诊断窗口/抖动断言补齐至 Rust 测试。桌面与移动互操作门禁转为 Rust 端对端测试（`session_interop_tests.rs`、`mobile_runtime_tests.rs`）+ `tests/cpp/` + `make test`。真机安装：协调者已将 Rust Android APK 与 HarmonyOS HAP 覆盖安装至设备并冷启动成功（无 JNI 缺失、XComponent 渲染正常）。 |
| 全量回归与文档 | 自动化门禁收口 | CI `core-and-contracts` 跑 `make test`、`desktop-core` test/clippy 与 `apps/android-client/tests/run_java_tests.sh`；`rust-core-and-mobile` 跑 fmt/clippy/workspace test、C ABI/facade smoke 与 OHOS/Android（含 `armv7`）交叉 check；`macos-host` 去掉双轨重复测试；`windows-host` 保留根 CMake + MSVC `ctest --no-tests=error`；`android-apk` 校验 `dist/android/DeskMate-v2.4.0-android-debug.apk`。`README*`、`AGENTS.md`、`docs/architecture.md`、`docs/protocol.md` 已同步。Windows 删目录后的最终 MSVC 远程重跑由协调者统一执行。 |

当前统一测试入口：`make test`（Rust workspace 测试 + `tests/cpp/` C ABI/协议/会话/LAN 测试 + `cpp_facade_smoke`）与 `make test-lint`（`cargo fmt --check` + `cargo clippy --workspace --all-targets -- -D warnings`）。迁移期历史双向互操作记录见 [docs/verification-notes.md](../verification-notes.md)。

## Go/No-Go 验收清单

- [x] **Phase 0**：ADR-0012 合入；`rustc 1.101.0` 目标工具链与 `lan_fec` / `lan_crypto` 基准基线记录完毕。
- [x] **Phase 1**：`deskmate-protocol` 逐字节通过 `testdata/golden/manifest.txt` 全部 28 条黄金向量；`lan_fec` / `lan_crypto` ARM NEON 与 x86 SSSE3 SIMD 优化完成，迁移期实测稳态吞吐达原 C++20 实现的 99.8%–139.6%（≥ 95%）；断链后完整会话重建双向互操作在迁移期通过。
- [x] **Phase 1 CI**：GitHub CI 已配置 `cargo fmt --check`、`cargo clippy --locked`、`cargo test --locked`、OHOS / Android（含 `armv7`）交叉编译与 macOS `aarch64` / `x86_64` 交叉检查（双轨 `DESKMATE_RUST_WIRE_PROTOCOL=1` 重复步骤已移除）。
- [x] **Phase 2**：`deskmate-cabi` 桌面 C-ABI 符号与零逻辑 C++20 facade 已服务 macOS / Windows 生产构建，Rust↔C++ 双向互操作已在迁移期验证并转为 Rust 端对端互操作门禁；远程 Windows MSVC 构建在迁移期实测通过（`de7f3a2d...e658`）。
- [x] **Phase 3**：`deskmate-mobile-core` 与 `dm_mobile_core_v1` 已成为双端共享纯逻辑单一真源。
- [x] **Phase 4（构建、导出、安全与运行时单栈）**：Android 纯 Rust JNI（63 方法）与 HarmonyOS `dm_ohos_runtime_v1`（50 NAPI）已接管生产会话引擎，全部走 `MobileSessionRuntime`；Release 启用 `panic = "abort"`；无 C `-sys` / `bindgen` 依赖；Android 16 KB 对齐与正式签名 APK、HarmonyOS 薄桥 `.so` 构建均通过。
- [x] **Phase 5（代码与测试单栈收口）**：已物理删除 `core/`、`apps/common/`、旧 `client_engine.cpp` / `jni_bridge.cpp` / `device_engine.cpp` 及过渡 C++ 包装/测试，保留有价值的 C ABI/facade/会话/LAN 测试于 `tests/cpp/`，同步 `README.md`、`README.en.md`、`AGENTS.md`、`docs/architecture.md`、`docs/protocol.md`。HarmonyOS ArkTS 同构 Python 测试按验收要求保留并通过。
- [ ] **四端真机体验细项（留给协调者统一真机验收）**：零拷贝硬解主观画质、HDR10 PQ、120Hz LTPO、M-Pencil/S-Pen 全压感曲线体验、光学延迟、长时间功耗与麦克风长时无欠载主观实测（上述主观与长时实测细项仍未完成，故本条保持未勾选；Windows 删目录后 MSVC 正式重打包、原生 CTest 与覆盖安装（监听 19820 + UDP v2 发现）已由协调者完成，Android 模拟器与 HarmonyOS 平板（含纯 Rust USB 直连会话运行中）均已完成最终包覆盖安装，HarmonyOS 手机已覆盖安装但因物理锁屏未远程拉起）。
