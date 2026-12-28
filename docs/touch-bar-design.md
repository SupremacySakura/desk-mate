# Touch Bar

Touch Bar 位于移动端的键盘与触控板模式。场景快捷键在客户端配置，Host 采集应用、系统与媒体状态，并执行支持的系统操作。自定义场景可以依据前台应用匹配或手动切换。

## 订阅与数据流

- Host 通过 `K_INPUT_CAP_TOUCH_BAR (0x0008)` 声明能力。客户端订阅所需数据，Host 确认实际支持的功能位；空掩码表示退订。
- 普通键盘、功能键和本地宏使用输入通道，系统和媒体动作使用 Touch Bar 控制消息。模块不可用时，客户端仍可提供本地快捷键。
- 由 Host 的媒体播放位置和单调时钟锚点驱动歌词时间轴。客户端用校时结果做进度插值，并按曲目标识丢弃异步到达的旧歌词和封面。
- 频谱允许拥塞时丢弃陈旧数据。触控板和键盘保持独立于频谱、歌词的状态更新。

## 控制消息

所有消息使用 [控制前缀](protocol.md#控制载荷) 与小端编码。逐字段布局、字符串长度、保留位和边界校验以 [`protocol.rs` 的 Touch Bar codecs](../rust/crates/deskmate-protocol/src/protocol.rs) 为准。

| Opcode | 消息 | 用途 |
| --- | --- | --- |
| `0x10` | `TouchBarSubscribe` | 双向订阅与确认 |
| `0x11` | `TouchBarSystemState` | Host 的前台应用、音量、亮度及设备状态 |
| `0x12` | `TouchBarMediaState` | 播放状态、曲目标识与进度锚点 |
| `0x13` | `TouchBarLyricState` | 当前歌词、下一句及可选逐字时间 |
| `0x14` | `TouchBarMediaArt` | 曲目关联封面和主题色 |
| `0x15` | `TouchBarSpectrum` | 频段样本和序号 |
| `0x16` | `TouchBarAction` | 客户端发起系统或媒体动作 |
| `0x17` | `TouchBarAppList` | 运行应用列表的线缆类型 |

排查时先确认能力、订阅掩码和当前工作模式，再按曲目切换、播放/暂停/拖动进度与无媒体状态检查。实现入口为 [macOS 协调器](../apps/macos-host/Sources/TouchBarCoordinator.swift)、[Windows 协调器](../apps/windows-host/src/touchbar_coordinator.cpp) 及双移动端的 Touch Bar 组件。
