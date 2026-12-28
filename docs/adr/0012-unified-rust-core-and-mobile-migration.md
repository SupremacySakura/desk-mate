# 四端共享协议与移动运行时统一使用 Rust

状态：已采纳。

## 背景

共享逻辑需要在四端保持线缆兼容、状态语义一致与确定性测试。桌面与移动端仍有各自的系统 API、句柄和编解码器生命周期。历史经验表明，平台间复制协议或纯状态机会增加行为漂移和测试成本。

## 当前实施状态

- [`rust/crates/`](../../rust/crates/) 统一维护协议编解码、会话、恢复、调度、传输和移动运行时。协议与共享传输核心使用 Rust 标准库，通过字节 I/O 和时钟接缝接入平台。
- macOS 和 Windows 的桌面桥经 `deskmate-cabi` C ABI 与 C++20 facade 调用共享核心。桌面共享的窗口、拓扑、输入纯逻辑位于 [`desktop-core/`](../../desktop-core/)；高权限 RNDIS 路径由独立的 Rust 网络助手维护。
- Android 使用 `libdeskmate_android_ffi.so` 导出的 JNI 与原生媒体接口。HarmonyOS 通过 `napi_init.cpp` 转发到 `libdeskmate_ohos_ffi.a` 的 C ABI；两端均由 `MobileSessionRuntime` 驱动。
- 线上版本、字段和能力位需要以 [协议规范](../protocol.md) 与 Golden Vectors 验证。跨 ABI 类型需要使用明确宽度和所有权，平台句柄按借用规则交给 Rust，UI 与媒体后端保留平台职责。

## 验证

从根目录运行 `make test` 与 `make test-lint`。平台打包及真机覆盖见 [验证指南](../verification.md)。
