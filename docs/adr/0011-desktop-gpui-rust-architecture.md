# 桌面工作台统一使用 Rust 与 GPUI

状态：已采纳。

桌面端共享一套 UI 与业务编排，减少 macOS 与 Windows 的重复状态和交互分叉。系统显示、采集、编码、驱动和托盘仍由对应平台处理。

- [`deskmate-app`](../../desktop/crates/deskmate-app/) 负责桌面状态、配置和诊断逻辑，独立于 GPUI。`deskmate-ui` 与 `deskmate-ui-kit` 构建主窗与性能监控，复用共享图标和设计规范。
- 平台由 [桌面 Host FFI](../../desktop/ffi/include/deskmate_host_ffi.h) 向 Rust 报告状态。原生线程不直接更新 GPUI；耗时操作交给平台工作线程。
- GPUI 协调主事件循环及窗口，macOS 与 Windows 各自提供原生托盘/状态栏菜单。Windows 生产构建使用 MSVC。
- 配置使用 `config-v2.json`，支持对旧数据的导入，保留原文件供回滚。以原生快照反映会话实际状态，界面选择单独存为偏好。

工程位置和四端共享边界见 [工程架构](../architecture.md) 与 [ADR-0012](0012-unified-rust-core-and-mobile-migration.md)。
