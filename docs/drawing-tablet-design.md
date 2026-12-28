# 数位板与压感笔

## 工作模式

| 场景 | 输入映射 |
| --- | --- |
| 扩展副屏直画 | 笔位置映射至当前设备的扩展显示区域。 |
| 镜像直画 | 笔位置映射至选定的物理显示器；比例不同导致的黑边需从坐标转换中排除。 |
| 数位板 | 使用 `DrawingTablet (4)` 保持输入会话。`TabletTargetInfo (0x0E)` 告知客户端目标像素尺寸，客户端据此计算等比或铺满感应区。平板可配置 ExpressKeys。 |

笔输入通过 `PenInputEvent` 发送，包含位置、悬停、按压、倾斜与橡皮等信息。由 Host 的笔能力位和实际硬件状态约束。线值见 [协议](protocol.md)。

## 平台边界

- HarmonyOS 使用 ArkTS 的笔事件分流配合 XComponent 显示层，避免 Native 回调与 ArkTS 重复投递。Android 通过 `MotionEvent` 区分手写笔、橡皮与手指，并保留历史采样。
- 笔、掌压遮蔽及画布手势分别维护状态。抬笔、悬停退出、取消与切换模式时确保释放在途触点。手指画布手势受能力位和用户设置约束。
- macOS 通过 [`InputInjector.swift`](../apps/macos-host/Sources/InputInjector.swift) 把笔事件映射到当前目标显示范围。Windows 通过 [`input_injector.cpp`](../apps/windows-host/src/input_injector.cpp) 注入 Windows Ink，按当前虚拟桌面位置和 DPI 更新目标。

## 真机验证

覆盖悬停进入/退出、压感、倾角、橡皮、抬笔后掌压、画布双指手势和取消。对 16:9 与非等比屏幕检查四角落点，在副屏竖屏、负坐标、非主屏目标和模式切换时复测。设备或系统缺少某项笔能力时，记录具体机型、平台和表现。
