# 工程架构

DeskMate 由 macOS、Windows 主控端和 HarmonyOS NEXT、Android 客户端组成。桌面端共享 GPUI 工作台，四端共享 Rust 协议与传输实现，系统资源由对应平台管理。

## 模块边界

| 位置 | 职责 |
| --- | --- |
| [`deskmate-protocol`](../rust/crates/deskmate-protocol/) | 线缆格式、会话状态机、能力协商、调度、恢复、LAN 认证记录与 FEC |
| [`deskmate-transport`](../rust/crates/deskmate-transport/) | USB AOA、AOA HID、LAN 主机/客户端服务、发现与诊断 |
| [`deskmate-mobile-core`](../rust/crates/deskmate-mobile-core/) · [`deskmate-mobile-engine`](../rust/crates/deskmate-mobile-engine/) | 移动端共享状态、`MobileSessionRuntime`、传输仲裁、输入与媒体调度 |
| [`deskmate-android-ffi`](../rust/crates/deskmate-android-ffi/) · [`deskmate-ohos-ffi`](../rust/crates/deskmate-ohos-ffi/) | Android JNI、HarmonyOS C ABI 与移动平台编解码、播放、录音后端 |
| [`deskmate-cabi`](../rust/crates/deskmate-cabi/) | 桌面 C ABI 与零逻辑 C++20 facade |
| [`desktop-core`](../desktop-core/) · [`desktop`](../desktop/) | 桌面共享纯逻辑、GPUI 界面与业务状态。原生快照驱动显示和操作，持久化首选项与实际生效状态分开处理 |

## 平台资源

| 平台 | 资源与后端 |
| --- | --- |
| [macOS](../apps/macos-host/README.md) | `Bridge*.cpp` 管理 libusb 链路。Obj-C 的 `CGVirtualDisplay` 创建独立副屏，Swift 使用 ScreenCaptureKit、VideoToolbox 与系统输入、音频 API。Rust `UsbNetHelper-rs` 在独立的特权进程中处理 RNDIS、DHCP 与 BPF。 |
| [Windows](../apps/windows-host/README.md) | C++20 `HostController` 管理 WinUSB/libusb、多设备会话、Parsec VDD/MttVDD、CCD、DXGI/WGC、Media Foundation、WASAPI 和 Windows Ink。正式桌面构建使用 MSVC。 |
| [HarmonyOS NEXT](../apps/harmonyos-client/README.md) | ArkTS 管理授权与 `USBAccessoryHandle`。C++ 薄桥 `napi_init.cpp` 管理 XComponent 与 N-API 转发，链接 `libdeskmate_ohos_ffi.a`。Rust AVCodec 后端直接输出到 Surface。 |
| [Android](../apps/android-client/README.md) | Java 管理权限、系统配件和 Surface 生命周期。`libdeskmate_android_ffi.so` 导出 JNI，由 Rust 运行时驱动 MediaCodec 和 AAudio。 |

## 会话与资源生命周期

- USB AOA 使用 Bulk，IP-over-USB 与私有局域网使用认证加密的 LAN 会话。连接选择依据设备身份、链路类型和当前会话状态。发现设备、配对成功、会话协商和实际出画分别报告。
- 扩展模式绑定独立显示目标，建屏或采集失败时报告错误。镜像模式捕获用户选定的物理显示器。应用只释放自己创建的虚拟屏。
- 平台层持有 USB 句柄，Rust I/O 借用配件 fd。停止时先拒绝新工作、唤醒 I/O 并等待任务退出，再归还平台层清理。解码器控制与 Surface 租约按代际管理，拒绝迟到回调。
- 控制、输入和音频及时调度，视频按分片和 GOP 管理积压。断续或重配时保留最后有效画面，以匹配的关键帧恢复。会话和流的标识用于筛除陈旧数据。
- 模式能力经协商后生效。键鼠共享还依赖组合验证、AOA HID 可用性和独立用户授权。Vibe Coding 属于键盘与触控板布局。

## 进一步阅读

- [线缆格式与 Session API](protocol.md) · [LAN 协议](lan-protocol-v2.md)
- [验证与真机排障](verification.md) · [领域术语](../GLOSSARY.md)
- [Rust 模块边界](adr/0012-unified-rust-core-and-mobile-migration.md) · [GPUI 决策](adr/0011-desktop-gpui-rust-architecture.md)
