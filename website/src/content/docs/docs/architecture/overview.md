---
title: 四端架构与线缆协议
description: DeskMate 当前 Rust 共享核心、四端原生边界与 USB / 局域网传输概览。
---

DeskMate 当前采用 **Rust 单栈共享核心 + 薄平台桥 + 原生 UI**。四端共用的协议、会话、调度、恢复、LAN 加密/FEC 与移动运行时位于 `rust/crates/`。

```text
macOS Host                         Windows Host
GPUI 桌面工作台                    GPUI 桌面工作台
Swift / Obj-C / C++ 系统后端        C++20 Win32 系统后端
CGVirtualDisplay / SCK / VT         Parsec VDD / DXGI / WGC / MF
libusb AOA / UsbNetHelper-rs        WinUSB / 系统 RNDIS-NCM
          └──────── deskmate-cabi C ABI + C++20 facade ────────┘
                               │
                deskmate-protocol / deskmate-transport
                线缆协议 · Session · 调度与恢复
                LAN 服务 · 发现 · 加密 · UDP FEC · 诊断
                               │
                deskmate-mobile-core / deskmate-mobile-engine
                     MobileSessionRuntime / USB / LAN
                     ┌─────────┴─────────┐
             deskmate-android-ffi   deskmate-ohos-ffi
               纯 Rust JNI             C ABI 静态库
                     │                     │
             Android Java UI         HarmonyOS ArkTS UI
             MediaCodec Surface      napi_init.cpp / XComponent
```

## 核心边界

1. **共享逻辑只有一套**：`deskmate-protocol` 与 `deskmate-transport` 核心逻辑只依赖 Rust `std`；桌面 C++ 后端通过 `deskmate-cabi` 和零逻辑 C++20 facade 调用，不存在 C++/Rust 双轨开关。
2. **移动运行时同构**：Android 与 HarmonyOS 共用 `MobileSessionRuntime`，分别通过纯 Rust JNI 与 `dm_ohos_runtime_v1` / `dm_ohos_rt_*` C ABI 接入。平台层只保留 UI、权限、Surface 与媒体后端。
3. **设备直连、无需云端中继**：支持 USB AOA、IP-over-USB 与私有局域网。LAN 使用双向认证和加密，视频可走 UDP v2 + FEC；网络权限不等于使用云端服务。
4. **独立扩展桌面**：扩展副屏不得静默退化成主屏镜像，也不得销毁并非 DeskMate 创建的外部显示器。
5. **能力与证据分离**：代码实现、自动化通过、真机通过和公开支持是不同状态；「键鼠共享」等受门禁能力必须按 Host OS × Device OS 组合判断。

## Rust workspace

| 模块 | 当前职责 |
| --- | --- |
| `deskmate-protocol` | 32 字节显式小端头部、消息编解码、Host/Device Session、发送调度、恢复门禁、Surface Lease 与时钟同步 |
| `deskmate-transport` | AOA / AOA HID、输入帧、文本剪贴板、LAN Host/Client 服务与发现、性能诊断、更新清单 |
| `deskmate-mobile-core` | 移动端共享纯逻辑与设置/状态模型 |
| `deskmate-mobile-engine` | `MobileSessionRuntime`、USB/LAN 抢占、触摸、音频、重连与诊断 |
| `deskmate-android-ffi` | `libdeskmate_android_ffi.so` 纯 Rust JNI 与 Android 媒体后端 |
| `deskmate-ohos-ffi` | `libdeskmate_ohos_ffi.a`、C ABI 与 HarmonyOS 媒体后端 |
| `deskmate-cabi` | 桌面 C ABI 与 `cpp/include/deskmate/` 下零逻辑 C++20 facade |

桌面共享纯逻辑另位于 `desktop-core/`，负责窗口回弹、多屏拓扑、触控板物理引擎、多指手势、连接就绪与性能策略。GPUI 业务状态位于 `desktop/crates/deskmate-app/`。

## 平台原生职责

- **macOS**：`apps/macos-host/Sources/` 负责虚拟屏、ScreenCaptureKit、VideoToolbox、输入注入与 libusb 多链路 AOA；`apps/macos-host/UsbNetHelper-rs/` 是 root 特权 RNDIS / DHCP / BPF 守护进程。
- **Windows**：`apps/windows-host/` 负责 Parsec VDD / MttVDD、DXGI / WGC、Media Foundation、WinUSB、Windows Ink 与 Win32 生命周期；正式产物必须在 Windows 上使用 MSVC 构建。
- **HarmonyOS**：ArkTS 持有 USB accessory handle 与 UI；生产 native 桥只编译 `napi_init.cpp` 并链接 Rust 静态库，`OH_VideoDecoder` 直接输出到 XComponent Surface。
- **Android**：Java 负责 USB 权限、UI 和平台服务；纯 Rust JNI 驱动 `MobileSessionRuntime`，`AMediaCodec` 直接输出到 `SurfaceView`。

## 自动化测试

```bash
# Rust workspace + C ABI / C++ facade / Session / LAN 契约测试
make test

# Rust 格式与 clippy
make test-lint

# 桌面共享纯逻辑
cargo test --manifest-path desktop-core/Cargo.toml

# Android 纯 Java 逻辑
bash apps/android-client/tests/run_java_tests.sh

# macOS Host 构建与契约测试
make -C apps/macos-host test
make -C apps/macos-host app-test
```

Windows 正式构建与远程产物验证：

```bash
bash scripts/build-windows-remote.sh --verify
```

硬件检查与性能测量方法见 [验证与真机排障](https://github.com/SupremacySakura/desk-mate/blob/main/docs/verification.md)。

## 相关文档

- 工程架构：[docs/architecture.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/architecture.md)
- 协议与 Session API：[docs/protocol.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/protocol.md)
- LAN 协议：[docs/lan-protocol-v2.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/lan-protocol-v2.md)
- Rust 单栈迁移：[ADR-0012](https://github.com/SupremacySakura/desk-mate/blob/main/docs/adr/0012-unified-rust-core-and-mobile-migration.md)
- 领域术语：[GLOSSARY.md](https://github.com/SupremacySakura/desk-mate/blob/main/GLOSSARY.md)
