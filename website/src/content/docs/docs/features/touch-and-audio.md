---
title: 反向触控、键鼠台与音频
description: 四模式反向触控、键盘与触控板 + Touch Bar 热切换、系统音频有线路由。
---

## 多模式反向触控

可在桌面端 **「设置 → 触控输入」** 或 Windows 托盘中随时切换。

| 模式 | 说明 |
| --- | --- |
| **触屏游戏模式（卡牌/策略直控，Windows）** | 无需先将鼠标移至副屏即可单指跨屏绝对定位点击/拖拽；内置 28 ms 左键 / 32 ms 右键按压保底防 60 FPS 游戏漏点、24 ms 双指错峰到达宽限防误触、拖拽中加落第 2 指先发右键取消再抬左键、高分屏滚轮死区，并禁用三/四指系统快捷键 |
| **兼容手势映射**（默认） | 单指点击 / 拖动 / 移动指针；双指滚动 / 右键轻点 / 捏合缩放；macOS 支持三指 / 四指调度中心与空间切换（`⌃←/→/↑/↓`），Windows 通过 `SendInput` 映射快捷键与滚轮 |
| **仅单点触控** | 只保留单指点击与长按拖动，屏蔽多指手势，适合手写或单一控件操作，避免误触系统快捷键 |
| **虚拟触控板（实验性）** | 将设备屏幕作为相对移动触控板使用，支持长按后拖动锁存；macOS 在具备 Virtual HID 权限时直通 `IOHIDUserDevice` |
| **原生屏幕触控（实验性）** | 直接透传多点触控坐标：macOS 通过 `IOHIDUserDevice`（未签名时自动回退兼容手势），Windows 通过 Win32 `CreateSyntheticPointerDevice(PT_TOUCH)` 适配多屏负坐标与帧级触点对账原生注入 |

### 实现要点

- 每条 `DeviceChannel` 拥有独立的 `TouchInputEngine` 状态机，并映射到对应显示器的全局 CoreGraphics `bounds`，实现多台设备各自在自身扩展屏幕内的独立操作。
- 前两种「实验性」模式在签名具备 `IOHIDUserDevice` Virtual HID 权限时启用原生通路，否则自动无感回退到 CoreGraphics / 相对触控板手势映射。
- 移动端在 C++ 原生层采集多指触点（HarmonyOS 通过 `OH_NativeXComponent`，Android 通过 `MotionEvent` 快照差分），`OnSurfaceChanged` 时保留同指针解码器并在每次触摸时动态重读尺寸，保证横竖屏切换后归一化坐标依然准确。
- 检测到手写笔（`M-Pencil` / Android `Stylus`）时自动高优旁路为绝对坐标数位笔注入，启用 **450 ms 悬停续期抬笔防误触**、持久化掌压屏蔽与 HUD「仅笔防误触」，双指画布手势携带 `kInputFlagCanvasTouch` 走 Windows `PT_TOUCH` / macOS 平滑缩放（详见 [数位屏与数位板](/desk-mate/docs/features/drawing-tablet/)）。

## 键盘与触控板模式（热切换）

鸿蒙与 Android 双端均支持切换为独立「上键盘 + 下多点触控板」操控台与跨平台深色 OLED **Touch Bar**，与「扩展副屏」模式之间 **不断开 USB 链路 `< 300 ms`** 热切换。

### 协议与状态机

- `ControlOpcode::SetWorkMode (0x0C)`：2 字节定长 `mode (u8)` + `flags (u8)`；支持 `ExtendedDisplay (1)` / `KeyboardTrackpad (2)` / `MirrorDisplay (3)` / `DrawingTablet (4)` 四种工作模式。
- 双向热切换：Client 请求 `SetWorkMode(mode, flags=0)` → Host 校验并执行 → 回复 `SetWorkMode(actual_mode, kWorkModeFlagAck)`；Host 主动切换时先执行本地切换再下发带 `Ack` 的 `SetWorkMode`。
- 切入键鼠模式或纯数位板模式时保持 `Streaming` 态并暂停音视频推流（保持 8 ms 轻量 USB 保活）；切回扩展 / 镜像时强制发送 IDR。
- 握手阶段 `STREAM_PREPARE` 向后兼容扩展 4 字节 `HostCapabilities` 尾部（`kClientConfigFlagExtendedPrepare = 0x0100`），携带 `host_os`、`trackpad_backend`、`input_capabilities`。

### macOS 注入引擎

- 收到 `kInputFlagTrackpadSurface` 帧时，具备虚拟 HID 权限优先走 `dispatchVirtualTrackpadHID` 原生妙控板管线；
- 否则降级至 `QuartzCompatible` 相对引擎：One-Euro 滤波 + 分段 S 曲线加速度、带 `CGScrollPhase` / 120 Hz `CGMomentumScrollPhase` 的像素级滚动与落指即刹、三指 macOS 手势快捷键、轻拍 / 右键 / 双击拖移；
- `InputKind::Key` 统一解码 USB HID Page `0x07`（Carbon `CGKeyCode`）与 Consumer Page `0x0C`（`NX_SYSDEFINED` 媒体键），具备修饰键快照自愈、断连 / 休眠 / 切模式自动 `ReleaseAll` 及虚拟显示器保活（暂停推流而不销毁 `CGVirtualDisplay`）。

### Windows 注入引擎

- 纯用户态物理触控引擎 `TrackpadEngine`：不依赖 Windows Precision Touchpad 驱动，将归一化触点换算至 120×72 mm 等效物理尺寸，经 One-Euro 低通滤波（`min_cutoff=1.2, beta=0.04, d_cutoff=1.0`）与分段 S 曲线（`0.8x–4.5x` 增益 + 亚像素余数累积）输出标准 `SendInput` 相对位移。
- 手势与滚动：单指轻拍 / 双指右键、轻拍接拖拽（150 ms 宽限）与三指拖移、高精度 sub-120 `MOUSEEVENTF_WHEEL` / `HWHEEL` 滚动与 `120 Hz`（`0.93` 衰减）惯性动量、落指瞬停制动、三指上下 / 左右切换（`Win+Tab` / `Alt+Tab`）及双指捏合缩放（`Ctrl+Wheel`）。
- 键盘：完整映射 USB HID Page `0x07` 至 Windows Set-1 ScanCode（含扩展键 `E0` 前缀）与 Consumer Page `0x0C` 媒体 / 亮度键；支持修饰键快照自愈，并在工作模式退出、线程结束及心跳超时时无条件发送 `ReleaseAll`。

### 设备端界面

- 依据 `StreamPrepare` 回报的 `hostOs` 自动适配 macOS（`Cmd / Option`）与 Windows（`Ctrl / Win / Alt`）5 行笔电键盘及顶部功能快捷键。
- 顶栏支持「键鼠 / 键盘 / 触控」布局切换与统一「调校」抽屉（键位布局、指针 / 滚动倍率）。
- 手机端自动横屏并内置 75 ms 击键掌压抑制、边缘防误触与可选按键轻振反馈。
- 键盘与触控板采用独立触点流以支持跨区和弦快捷键（如 `Cmd+点击`），修饰键支持长按与双击锁定。

## Touch Bar（跨平台深色 OLED）

Touch Bar 复用现有 `MessageType::Control (0x04)` 帧封装（32 字节固定头 + 10 字节控制前缀 + `body`），通过 `kInputCapTouchBar = 0x0008` 能力位协商启用；`proto_rev` 维持 `1`。

| Opcode | 枚举名 | 方向 | 发送时机 |
| ---: | --- | --- | --- |
| `0x10` | `TouchBarSubscribe` | Client ↔ Host | 切模式 / 改设置 / ACK |
| `0x11` | `TouchBarSystemState` | Host → Client | 状态变化 + 1 Hz 心跳 |
| `0x12` | `TouchBarMediaState` | Host → Client | 切歌 / 播停 / Seek + 5 s 校准 |
| `0x13` | `TouchBarLyricState` | Host → Client | 仅在换句时（2–5 s / 次） |
| `0x14` | `TouchBarMediaArt` | Host → Client | 每首新歌 1 次（`track_id` 去重） |
| `0x15` | `TouchBarSpectrum` | Host → Client | 播放且订阅时 20–30 Hz |
| `0x16` | `TouchBarAction` | Client → Host | 用户点按 / 滑动 / 手势 |
| `0x17` | `TouchBarAppList` | Host → Client | V3 预留：运行中应用变化 |

- **按需订阅**：仅当客户端处于 `KeyboardTrackpad` 模式并显式订阅对应模块时，Host 才启动媒体 / 歌词 / 频谱 / 系统状态采集；切回 `ExtendedDisplay` 或断开后立即停止。
- **macOS Host**：轻量原生适配器 `DMMediaRemoteAdapter`（`libDMMediaRemoteAdapter.dylib` + `dm-mediaremote-adapter.pl`，由系统 `/usr/bin/perl` 按需拉起，无需关闭 SIP）零轮询监听 `MediaRemote` 通知流，配合多源在线 LRC 歌词与 `DisplayServices` 屏幕亮度读写。
- **Windows Host**：纯 C++ 裸 WinRT COM ABI 封装读取 SMTC；`audio_capture.cpp` 在非本机静音状态下启用进程环回（`VAD\Process_Loopback`）为 Touch Bar 提供实时频谱；通过 WMI `root\WMI`（笔记本内置屏）与动态加载 `dxva2.dll` DDC/CI（外接显示器）支持异步亮度读写。
- **客户端渲染与自定义场景**：Touch Bar 独立持有状态，避免高频歌词进度或频谱动画触发下方键盘网格 diff；内置封面主色微光、逐句歌词与下句预览、可选逐字卡拉 OK 扫光、12 频段频谱、粒子流光音量 / 亮度滑条、`fn` 瞬切 `F1–F12`，以及最多 **12 套自定义场景与 4–8 槽位可视化编辑器**（内置 4 套预设，支持按主机自动适配的组合快捷键、系统动作含 macOS 锁屏、≤256B 短文本发送与修饰键锁定，并支持依据电脑前台应用 **`350 ms` 防抖自动切换**或手动钉选）。
- **歌词匹配**：两阶段检索 + 综合打分（标题 / 全歌手 bigram 相似度、专辑匹配度、时长差、版本 / 语种冲突重罚），按 `sourceApp` 为同源词库加权；未达置信度门槛时返回空歌词且不写缓存；缓存以 `title|artist|duration_s` 生成 `track_id`，命中 `< 1 ms`；播放态默认叠加 `220 ms` 端到端链路前瞻补偿。

## 系统音频有线多设备路由

通过 USB 通道把电脑系统音频低延迟传输到设备播放：

| 端 | 采集 | 播放 |
| --- | --- | --- |
| macOS | Core Audio Process Tap（macOS 14.2+） | — |
| Windows | WASAPI Loopback / Process Loopback | — |
| HarmonyOS | — | `OHAudio` |
| Android | — | `AAudio` |

- 线缆格式：`MessageType::Audio (0x02)`，48 kHz 立体声 S16LE PCM，**10 ms 低延迟切片**，优先于视频帧调度，向后兼容 `proto_rev = 1`。
- 桌面端左侧设备列表中点击本机或在线设备下方的扬声器图标即可一键切换输出目标或本机静音；支持自由单选或多选已连接设备。
- 「路由时本机静音」独立开关：所有选中设备断开、服务停止、系统休眠或退出时自动停止采集并恢复本机扬声器。
- **下行链路不申请麦克风权限**；系统音频串流期间设备端维持后台播放（鸿蒙 `BackgroundAudioKeeper` / Android `BackgroundAudioService`），空闲 3 秒后自动释放播放器。

## 设备虚拟麦克风（可选上行）

全模式（扩展副屏 / 镜像主屏 / 键盘与触控板 / 数位板）均支持独立开启平板/手机作为电脑虚拟麦克风，切模式不断链：

- **线缆协议（`0x19 MicControl` + `kAudioFlagUplinkMic`）**：`48 kHz` 单声道 `S16LE PCM` 上行，复用 `MessageType::Audio (0x02)` 高优先级音频队列，单时刻桌面端只允许 1 台设备作为活跃麦源（切换设备时先向旧设备下发 `Stop` 并归零缓冲区）。
- **macOS Host（内置双架构开源 HAL 插件）**：内置 `DeskMateVirtualMic.driver`（显示为「桌伴副屏麦克风 (DeskMate Mic)」），首次开启时引导管理员授权安装至 `/Library/Audio/Plug-Ins/HAL/` 并平滑重启 `coreaudiod`；App 与 HAL 通过最小权限共享内存 `/Library/Application Support/DeskMate/VirtualMic/mic_ring_v2.shm`（`02770` / `0660`）交换音频，设置页支持一键卸载。
- **Windows Host（VB-Cable WASAPI 桥接）**：自动检测 **VB-Cable（`CABLE Input`）** 并通过共享模式 WASAPI 写入上行 PCM（会议/录屏软件选择 `CABLE Output` 收音），未安装时在设置页提供一键引导。
- **移动端按需权限与前台收音边界**：仅在用户主动开启时动态申请普通麦克风权限（鸿蒙 `ohos.permission.MICROPHONE` 无 `audioRecording` 后台模式，Android `RECORD_AUDIO`），请求 `VOICE_COMMUNICATION` 通信采集模式（实际 AEC/NS 效果取决于设备与系统），切入真正后台时显式停止采集并清空待发队列；首页与全屏 HUD 提供「麦克风收音中」微指示点与一键本地静音。支持 USB 有线直连与私有局域网连接，音频在已连接设备之间直接传输，无需云端中转。

## 相关文档

- 数位屏直画、纯数位板与 ExpressKeys：[数位屏与数位板](/desk-mate/docs/features/drawing-tablet/)
- Touch Bar 协议与架构：[docs/touch-bar-design.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/touch-bar-design.md)
- 工程架构与平台边界：[docs/architecture.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/architecture.md)
