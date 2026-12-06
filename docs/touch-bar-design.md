# DeskMate Touch Bar 协议与架构设计文档

> 状态：**Implemented（Phase 1–4 共享协议、鸿蒙端 UI/NAPI、Android 端纯原生 View/Canvas + JNI、macOS Host 全播放器 MediaRemote + 16 频段 vDSP FFT、Windows Host SMTC + WinHTTP 多源歌词 + 16 频段 FFT 均已落地）**
> 适用范围：`core/` 共享协议层、`apps/macos-host/`、`apps/windows-host/`、`apps/harmonyos-client/`、`apps/android-client/`
> 关联文档：[docs/protocol.md](./protocol.md)、[docs/architecture.md](./architecture.md)、[docs/ui-design.md](./ui-design.md)

---

## 1. 背景与设计目标

当前 DeskMate 在「键盘与触控板」（`WorkMode::KeyboardTrackpad`）模式下存在两处功能区割裂：

1. 顶部工具栏（`topToolbar`）内嵌了一排文字按钮 `TOOLBAR_FUNCTION_KEYS`（`Esc`、`亮度-`、`亮度+`、`音量-`、`音量+`、`静音`、`截屏`），空间局促且交互为离散点按。
2. 纯键盘模式（`layoutMode === 'keyboard'`）顶部存在约 32% 的留白，同时在键盘内硬编码了一行 `Esc + F1..F12`；而在键鼠分屏模式（`split`）下不展示功能行。

本方案将顶部功能区升级为**独立全宽、深色 OLED 质感的跨平台 Touch Bar**，并把协议能力一步到位纳入 DeskMate 共享核心。由于 macOS 私有 Touch Bar 模拟方案（如 [Touch Bar Simulator](https://github.com/sindresorhus/touch-bar-simulator)）已因系统变更停更，DeskMate 通过自有 USB AOA 双向控制通道与客户端原生渲染，可实现 **macOS + Windows 双端一致、永不依赖系统私有 Touch Bar 框架** 的完整体验。

### 核心目标

- **零破坏性兼容**：不修改 32 字节固定包头，不强制破坏旧版 `proto_rev = 1` 握手；通过现有 `HostCapabilities.input_capabilities` 能力位协商启用。
- **按需订阅、零空闲开销**：仅当客户端处于 `KeyboardTrackpad` 模式并显式订阅对应模块时，Host 才启动媒体/歌词/频谱/系统状态采集；切回 `ExtendedDisplay` 或断开后立即停止采集。
- **实时同步歌词与氛围视觉**：电脑播放音乐时，平板 Touch Bar 同步显示封面主色微光、当前句与下句预览、可选逐字卡拉 OK 扫光进度及实时音频律动频谱；平板端完全无需联网。
- **低延迟与低带宽**：控制通道单包严格遵守 `kMaxNonVideoPayload = 4096` 字节限制；高频频谱可拥塞丢弃，绝不阻塞键盘/触控板 HID 输入。
- **客户端 120Hz 隔离渲染**：延续现有 `KeyboardPanel` / `TrackpadPanel` 的零重绘隔离策略，Touch Bar 独立持有状态，避免高频歌词进度或频谱动画触发下方键盘网格 diff。

---

## 2. 总体架构与数据流

```text
┌──────────────────────────────────────────────────────────────────────────────┐
│                         Host (macOS / Windows)                               │
│                                                                              │
│  ┌──────────────┐  ┌───────────────────┐  ┌───────────────┐  ┌────────────┐ │
│  │ SystemWatcher│  │   MediaWatcher    │  │ LyricPipeline │  │ AudioFFT   │ │
│  │ 前台App/IME  │  │ macOS: AppleScript│  │ 歌名清洗      │  │ 16-band    │ │
│  │ 音量/亮度    │  │ /MediaRemote      │  │ LRCLIB/网易云 │  │ 20-30Hz    │ │
│  │ CPU/内存/电量│  │ Win: SMTC         │  │ 本地缓存+二分 │  │ 对数分桶   │ │
│  └──────┬───────┘  └─────────┬─────────┘  └───────┬───────┘  └─────┬──────┘ │
│         └────────────────────┴──────────┬─────────┴────────────────┘        │
│                                         ▼                                   │
│                         ┌───────────────────────────────┐                   │
│                         │   TouchBarHostCoordinator     │                   │
│                         │  订阅掩码管理 / 变更去重 / 限频 │                   │
│                         │  ActionExecutor (音量/Seek等) │                   │
│                         └───────────────┬───────────────┘                   │
└─────────────────────────────────────────┼────────────────────────────────────┘
                                          │ ControlMessage (0x10..0x17)
                                          │ via core/protocol + USB AOA
                                          ▼
┌──────────────────────────────────────────────────────────────────────────────┐
│                     Client (HarmonyOS / Android)                             │
│                                                                              │
│  ┌──────────────────────────────┐     ┌────────────────────────────────────┐ │
│  │ Native Engine (C++ core)     │────▶│ TouchBarStateStore (ArkTS/Kotlin)  │ │
│  │ 解码 0x10..0x17              │NAPI │ - 结合 ClockSyncEstimator 时间偏移  │ │
│  │ 编码 Subscribe / Action      │/JNI │ - 120Hz 本地插值计算播放进度与扫光   │ │
│  └──────────────────────────────┘     └─────────────────┬──────────────────┘ │
│                                                         ▼                    │
│  ┌─────────────────────────────────────────────────────────────────────────┐ │
│  │                        TouchBarPanel (独立组件)                          │ │
│  │  [左侧: Esc / Fn切F1-F12]  [中间: 歌词胶囊 ↔ 宏面板 ↔ App上下文]  [右侧: Control Strip] │
│  └─────────────────────────────────────────────────────────────────────────┘ │
└──────────────────────────────────────────────────────────────────────────────┘
```

---

## 3. 线上协议完整规范（Wire Protocol）

本扩展严格复用现有 `MessageType::Control (0x04)` 帧封装（32 字节固定头 + 10 字节控制前缀 + `body`），所有多字节整数均为**显式小端（Little-Endian）**，不使用 C/C++ 结构体内存布局。

- 单包 `ControlMessage.body` 上限：`4096 - 10 = 4086` 字节。
- 所有 UTF-8 字符串均采用 `uint16_t byte_len`（或 `uint8_t byte_len`）前置长度编码，**不包含** `\0` 终止符；解码端校验 `offset + len <= body.size()`，超长或非法字段按 `ErrorAction::DiscardMessage` 丢弃，不终止健康 Session。

### 3.1 能力协商与向后兼容

在 `core/include/deskmate/protocol.hpp` 的 `HostCapabilities.input_capabilities` 中新增能力位：

```cpp
inline constexpr std::uint16_t kInputCapHidKeyboard     = 0x0001;
inline constexpr std::uint16_t kInputCapConsumerKeys    = 0x0002;
inline constexpr std::uint16_t kInputCapTrackpadSurface = 0x0004;
inline constexpr std::uint16_t kInputCapTouchBar        = 0x0008;  // 新增：支持 0x10..0x17 Touch Bar 控制协议
```

**兼容规则**：
1. Host 在 `STREAM_PREPARE`（13 字节扩展 body）中置位 `kInputCapTouchBar` 表示支持 Touch Bar 协议族。
2. 客户端仅在检测到 `kInputCapTouchBar` 置位后，才在切入 `KeyboardTrackpad` 模式时发送 `TouchBarSubscribe (0x10)`；若对接旧版 Host（未置位该位），客户端自动回退为纯本地模式（滑动 Control Strip 发 `HID_FLAG_CONSUMER_PAGE` 脉冲 + `fn` 切 `F1..F12` + 本地快捷宏面板）。
3. `proto_rev` 维持 `1`，与旧版客户端/主控端 100% 互通。

### 3.2 ControlOpcode 分配表

在 `enum class ControlOpcode : std::uint8_t` 中预留 `0x0D..0x0F`，新增 `0x10..0x17`：

| Opcode | 枚举名 | 方向 | 发送时机 | 最大 body 估算 |
| ---: | :--- | :--- | :--- | ---: |
| `0x10` | `TouchBarSubscribe` | Client ↔ Host | 切模式 / 改设置 / ACK | 12 B |
| `0x11` | `TouchBarSystemState` | Host → Client | 状态变化 + 1Hz 心跳 | ~200 B |
| `0x12` | `TouchBarMediaState` | Host → Client | 切歌 / 播停 / Seek + 5s 校准 | ~512 B |
| `0x13` | `TouchBarLyricState` | Host → Client | 仅在换句时（2–5s/次） | ~600 B |
| `0x14` | `TouchBarMediaArt` | Host → Client | 每首新歌 1 次（`track_id` 去重） | ≤ 3840 B |
| `0x15` | `TouchBarSpectrum` | Host → Client | 播放且订阅时 20–30Hz | 28 B |
| `0x16` | `TouchBarAction` | Client → Host | 用户点按/滑动/手势 | ~256 B |
| `0x17` | `TouchBarAppList` | Host → Client | V3 预留：运行中应用变化 | ≤ 2048 B |

> 注：需同步放宽 `core/src/protocol.cpp` 中的 `is_known_control_opcode()`，允许 `0x01..0x0C` 及 `0x10..0x17`。

### 3.3 逐消息二进制格式定义

#### 3.3.1 `0x10` `TouchBarSubscribe`（12 字节定长）

Client 发起订阅请求，Host 确认后原样回复 `0x10`（置位 `flags` 的 `kTouchBarFlagAck = 0x01`，并将 `feature_mask` 设为 Host 实际支持并启用的交集掩码）。发送 `feature_mask = 0` 表示退订并休眠所有采集器。

| 偏移 | 字段 | 类型 | 说明 |
| ---: | :--- | :--- | :--- |
| 0 | `encoding_version` | `uint8` | 当前为 `1` |
| 1 | `flags` | `uint8` | `bit0 (0x01)`: `Ack`；`bit1 (0x02)`: 偏好歌词翻译副行；`bit2 (0x04)`: 偏好逐字时间片 |
| 2 | `feature_mask` | `uint16` | 订阅功能位掩码（见下表） |
| 4 | `spectrum_hz` | `uint8` | 期望频谱帧率（`0`=禁用，`10..30`，默认 `24`） |
| 5 | `spectrum_bands` | `uint8` | 期望频段数（`16` 或 `24`，默认 `16`） |
| 6 | `art_max_px` | `uint8` | 期望封面最大边长像素（默认 `64`，上限 `96`） |
| 7 | `system_stats_hz` | `uint8` | 系统状态保底推送频率（`0`=仅变更，`1..2`，默认 `1`） |
| 8 | `reserved` | `uint32` | 必须为 `0` |

`feature_mask` 位定义：
- `0x0001` (`kTbFeatSystemState`)：前台 App、IME、音量/亮度、CPU/内存/电量
- `0x0002` (`kTbFeatMediaState`)：正在播放元数据与进度锚点
- `0x0004` (`kTbFeatLyrics`)：实时同步歌词
- `0x0008` (`kTbFeatMediaArt`)：专辑缩略封面与主题色
- `0x0010` (`kTbFeatSpectrum`)：实时音频频谱
- `0x0020` (`kTbFeatAppList`)：V3 迷你 Dock 运行中应用列表

#### 3.3.2 `0x11` `TouchBarSystemState`（固定头 20 字节 + 3 个短字符串）

| 偏移 | 字段 | 类型 | 说明 |
| ---: | :--- | :--- | :--- |
| 0 | `encoding_version` | `uint8` | 当前为 `1` |
| 1 | `app_category` | `uint8` | `0=General`, `1=Ide`, `2=Browser`, `3=Terminal`, `4=Media`, `5=Design`, `6=Office`, `7=Chat` |
| 2 | `state_flags` | `uint16` | `bit0`: 静音；`bit1`: 充电中；`bit2`: CapsLock 开启；`bit3`: 电量有效；`bit4`: 亮度有效；`bit5`: 音量有效 |
| 4 | `volume_pct` | `uint8` | `0..100`（`0xFF` 表示未知） |
| 5 | `brightness_pct` | `uint8` | `0..100`（`0xFF` 表示未知；外接显示器无 DDC 时置未知） |
| 6 | `cpu_pct` | `uint8` | `0..100` |
| 7 | `mem_pct` | `uint8` | `0..100` |
| 8 | `battery_pct` | `uint8` | `0..100`（台式机/Mac mini 置 `0xFF`） |
| 9 | `ime_mode` | `uint8` | `0=Unknown`, `1=ASCII/EN`, `2=ZH`, `3=JA`, `4=KO`, `5=Other` |
| 10 | `reserved` | `uint16` | 必须为 `0` |
| 12 | `host_epoch_ms` | `uint64` | 主机当前本地展示用 Unix 毫秒时间戳 |
| 20 | `app_id_len` | `uint8` | 紧随其后 `app_id` UTF-8（macOS `bundleId` / Windows 进程名，如 `com.microsoft.VSCode`、`Code.exe`，≤128 B） |
| ... | `app_name_len` | `uint8` | 紧随其后 `app_name` UTF-8（可读名，如 `Visual Studio Code`，≤64 B） |
| ... | `ime_label_len` | `uint8` | 紧随其后 `ime_label` UTF-8（简短徽标，如 `中`、`EN`、`あ`，≤16 B） |

#### 3.3.3 `0x12` `TouchBarMediaState`（固定头 32 字节 + 4 个短字符串）

| 偏移 | 字段 | 类型 | 说明 |
| ---: | :--- | :--- | :--- |
| 0 | `encoding_version` | `uint8` | 当前为 `1` |
| 1 | `playback_state` | `uint8` | `0=Stopped`, `1=Playing`, `2=Paused`, `3=Buffering` |
| 2 | `media_flags` | `uint16` | `bit0`: `has_lyrics`；`bit1`: `has_art`；`bit2`: `can_seek`；`bit3`: `can_next`；`bit4`: `can_prev`；`bit5`: `is_live_stream` |
| 4 | `track_id` | `uint32` | `FNV-1a(source + title + artist + duration_ms)`，非零（`Stopped` 时为 `0`） |
| 8 | `duration_ms` | `uint32` | 曲目总时长（毫秒） |
| 12 | `position_ms` | `uint32` | 在 `anchor_host_us` 时刻对应的播放进度（毫秒） |
| 16 | `playback_rate_x1000` | `uint16` | 播放速率 × 1000（正常播放=`1000`，暂停=`0`，1.25x=`1250`） |
| 18 | `reserved` | `uint16` | 必须为 `0` |
| 20 | `anchor_host_us` | `uint64` | 采样 `position_ms` 时的 Host 单调时钟微秒值（与 `0x05` `ClockSyncEstimator` 同源） |
| 28 | `title_len` | `uint16` | 紧随其后 `title` UTF-8（≤256 B） |
| ... | `artist_len` | `uint16` | 紧随其后 `artist` UTF-8（≤256 B） |
| ... | `album_len` | `uint16` | 紧随其后 `album` UTF-8（≤256 B） |
| ... | `source_len` | `uint8` | 紧随其后 `source_app` UTF-8（如 `Apple Music`、`网易云音乐`、`Spotify`，≤64 B） |

#### 3.3.4 `0x13` `TouchBarLyricState`（固定头 20 字节 + 3 个文本 + 可选逐字数组）

仅在播放进度跨入新歌词行、或歌词异步加载完成后首次命中当前行时下发。

| 偏移 | 字段 | 类型 | 说明 |
| ---: | :--- | :--- | :--- |
| 0 | `encoding_version` | `uint8` | 当前为 `1` |
| 1 | `lyric_flags` | `uint8` | `bit0`: `has_word_timing`（含逐字时间片）；`bit1`: `is_instrumental`（间奏/纯音乐）；`bit2`: `is_plain_fallback`（无精确时间戳的纯文本兜底） |
| 2 | `word_count` | `uint16` | 逐字/逐词时间片数量（`0..128`） |
| 4 | `track_id` | `uint32` | 归属曲目 `track_id`；客户端丢弃与当前 `track_id` 不匹配的迟到包 |
| 8 | `line_index` | `uint32` | 当前句索引（从 `0` 开始；前奏/清空传 `0xFFFFFFFF`） |
| 12 | `line_start_ms` | `uint32` | 当前句开始时间（毫秒） |
| 16 | `line_end_ms` | `uint32` | 当前句结束时间（毫秒，至少大于等于 `line_start_ms`） |
| 20 | `text_len` | `uint16` | 当前句原文 UTF-8（≤512 B） |
| ... | `sub_len` | `uint16` | 可选翻译/罗马音/粤拼副行 UTF-8（≤512 B，`0` 表示无） |
| ... | `next_len` | `uint16` | 可选下一句预览 UTF-8（≤512 B，`0` 表示无） |
| ... | `word_spans[word_count]` | 每项 4 B | 每项：`uint16 offset_ms`（相对 `line_start_ms` 的偏移）+ `uint8 duration_x10_ms`（该词时长 ÷ 10ms，上限 2.55s）+ `uint8 utf8_byte_len`（该词在 `text` 中的 UTF-8 字节数） |

#### 3.3.5 `0x14` `TouchBarMediaArt`（固定头 16 字节 + 缩略图二进制）

| 偏移 | 字段 | 类型 | 说明 |
| ---: | :--- | :--- | :--- |
| 0 | `encoding_version` | `uint8` | 当前为 `1` |
| 1 | `image_format` | `uint8` | `1=WebP`, `2=JPEG`, `3=PNG`（优先 WebP/JPEG 压缩至 ≤ 3.5 KB） |
| 2 | `width` | `uint16` | 像素宽（典型 `64`） |
| 4 | `height` | `uint16` | 像素高（典型 `64`） |
| 6 | `accent_r` | `uint8` | Host 从封面提取的主题氛围色 R（用于 Touch Bar 流光背景） |
| 7 | `accent_g` | `uint8` | 主题氛围色 G |
| 8 | `accent_b` | `uint8` | 主题氛围色 B |
| 9 | `reserved` | `uint8` | 必须为 `0` |
| 10 | `data_len` | `uint16` | 图像字节长度（**硬上限 `3800` 字节**，确保整包 ≤ 4086 B） |
| 12 | `track_id` | `uint32` | 关联曲目 ID |
| 16 | `image_bytes` | `uint8[data_len]` | 压缩后的图像载荷 |

#### 3.3.6 `0x15` `TouchBarSpectrum`（定长 `12 + band_count` 字节）

| 偏移 | 字段 | 类型 | 说明 |
| ---: | :--- | :--- | :--- |
| 0 | `encoding_version` | `uint8` | 当前为 `1` |
| 1 | `band_count` | `uint8` | `16` 或 `24`（最大 `32`） |
| 2 | `peak_level` | `uint8` | 整体瞬时峰值 `0..255`（用于封面外圈微弱呼吸脉冲） |
| 3 | `flags` | `uint8` | `bit0`: 静音/无声（客户端收到后平滑衰减归零并停止绘制） |
| 4 | `reserved` | `uint32` | 必须为 `0` |
| 8 | `frame_seq` | `uint32` | 单调递增序号，拥塞丢帧时客户端直接采用最新帧 |
| 12 | `bands[band_count]` | `uint8[]` | 各对数频段归一化能量 `0..255` |

#### 3.3.7 `0x16` `TouchBarAction`（固定头 12 字节 + 可选载荷）

Client 发给 Host 的语义化控制指令（普通组合键、F1–F12、Esc 仍直接走低延迟 `MessageType::Input` 通道，不经此消息）：

| 偏移 | 字段 | 类型 | 说明 |
| ---: | :--- | :--- | :--- |
| 0 | `encoding_version` | `uint8` | 当前为 `1` |
| 1 | `action_kind` | `uint8` | 见下方枚举 |
| 2 | `flags` | `uint16` | 动作修饰位（默认 `0`） |
| 4 | `param_i32` | `int32` | 数值参数（如绝对音量 `0..100`、绝对亮度 `0..100`、Seek 目标 `ms`） |
| 8 | `payload_len` | `uint16` | 可选 UTF-8 载荷长度（≤1024 B） |
| 10 | `reserved` | `uint16` | 必须为 `0` |
| 12 | `payload` | `uint8[payload_len]` | 如 `CopyText` 的歌词文本、`ActivateApp` 的 `app_id` |

`action_kind` 枚举：
- `1 = SetVolumeAbsolute`（`param_i32 = 0..100`）
- `2 = SetBrightnessAbsolute`（`param_i32 = 0..100`）
- `3 = ToggleMute`
- `4 = MediaPlayPause`
- `5 = MediaNext`
- `6 = MediaPrev`
- `7 = MediaSeekMs`（`param_i32 = target_ms`）
- `8 = CopyTextToClipboard`（`payload = UTF-8 text`，例如点击歌词一键复制）
- `9 = SwitchInputMethod`（切换中/英文输入法）
- `10 = LockScreen`
- `11 = TriggerScreenshot`
- `12 = ActivateApp`（`payload = app_id`，V3 迷你 Dock 用）

#### 3.3.8 `0x17` `TouchBarAppList`（V3 预留）

- 固定头：`encoding_version (u8)` + `app_count (u8, ≤12)` + `reserved (u16)`
- 每项：`flags (u8, bit0=is_active, bit1=has_badge)` + `badge_count (u8)` + `app_id_len (u8)` + `app_id` + `name_len (u8)` + `name`。

### 3.4 带宽预算与调度策略

| 数据流 | 单包大小 | 典型频率 | 峰值带宽 | `HostSendScheduler` 策略 |
| :--- | ---: | ---: | ---: | :--- |
| `TouchBarSystemState` | ~150 B | 1 Hz | ~0.15 KB/s | 覆盖队列（只保留最新 1 条） |
| `TouchBarMediaState` | ~300 B | 切歌 / 5s 校准 | < 0.1 KB/s | 可靠发送，最新覆盖旧状态 |
| `TouchBarLyricState` | ~350 B | ~0.3 Hz | ~0.1 KB/s | 可靠发送，最新覆盖旧行 |
| `TouchBarMediaArt` | ≤ 3.5 KB | 每 3 分钟 1 次 | ~0.02 KB/s | 低优先级发送，避免抢占 Input |
| `TouchBarSpectrum` | 28 B | 24 Hz | ~1.4 KB/s（含头） | **尽力而为（Best-Effort）**，队列拥塞直接丢旧帧 |
| **合计（全功能开启）** | — | — | **< 2 KB/s** | 对 USB 2.0 (480 Mbps) 几乎零影响 |

---

## 4. 实时同步歌词端到端架构

借鉴开源生态的成熟实践——macOS 端的 [LyricFever](https://github.com/aviwad/LyricFever)、[Lyrimuse](https://github.com/yudaotor/lyrimuse)、[Lirik](https://github.com/RidhaAF/lirik)，以及 Windows 端的 [lyrictified](https://github.com/ios7jbpro/lyrictified) 与 [SMTC 桥接方案](https://github.com/GuiGPaP/SMTC/blob/main/README.md)——将歌词链路完全收敛在 Host 端，平板端只负责高速渲染。

### 4.1 双端媒体会话采集（MediaWatcher）

1. **Windows Host（纯 C++ 裸 WinRT COM ABI，`apps/windows-host/src/winrt_smtc_abi.hpp`、`touchbar_coordinator.cpp`）**
   - 通过运行时动态加载 `combase.dll`（`RoGetActivationFactory` / `HSTRING`）与标准 WinRT COM vtable 接口直接接入系统原生 [GlobalSystemMediaTransportControlsSessionManager（SMTC）](https://github.com/MicrosoftDocs/winrt-api/blob/docs/windows.media/systemmediatransportcontrols.md)，零 C++/WinRT 头文件依赖、兼容 `llvm-mingw` 静态便携构建，统一覆盖酷狗音乐、汽水音乐、网易云音乐、QQ音乐、酷我音乐、Spotify、Apple Music、foobar2000、PotPlayer、VLC 以及 Chrome/Edge/Firefox 网页播放器（无 SMTC 会话时保留 `EnumWindows` 窗口标题回退）。
   - 通过 SMTC `Thumbnail` 异步流 + `shcore.dll` `CreateStreamOverRandomAccessStream` 读取专辑封面（缺失时由网易云在线封面兜底），经 WIC（`IWICImagingFactory`）缩放至 64×64、提取高饱和度主题色 `accent_rgb` 并自适应质量压缩为 ≤ 3.8 KB JPEG（`0x14 TouchBarMediaArt`）。
   - 使用 WinHTTP 拉取多源同步歌词（`%LOCALAPPDATA%\DeskMate\lyrics\` 本地缓存 → 网易云音乐/QQ音乐/酷狗/LRCLIB 原词 + 双语翻译 `tlyric`），并集成纯 C++ 512 点 Radix-2 FFT 16 频段对数频谱（联动 WASAPI Loopback 且不静音主机扬声器）。

2. **macOS Host（Swift + Objective-C Adapter，`apps/macos-host/Sources/TouchBarCoordinator.swift`、`DMMediaRemoteAdapter.m`、`dm-mediaremote-adapter.pl`）**
   - **事件驱动 `DMMediaRemoteAdapter`（兼容 macOS 15.4+/26/27，无需关闭 SIP）**：彻底移除原有的 `AXUIElement` / Electron DOM 轮询爬虫与 `NSAppleScript` 采集；仅在有客户端订阅媒体能力时，通过系统自带 `/usr/bin/perl` 加载内置 `libDMMediaRemoteAdapter.dylib`，订阅 `MediaRemote.framework` 系统通知并将曲目元数据、原图封面、精确播放进度锚点与客户端标识以 NDJSON 事件流实时推送至主控端（后台/最小化照常有效，零轮询开销），并通过 stdin 管道直发播停、切歌与精准 Seek 指令；所有客户端退订或主进程退出时自动关闭子进程。
   - **亮度与可选同步歌词**：通过 `DisplayServices`（配合媒体键降级）读写内置显示器亮度（`0x11` + `action_kind = 2`）；在精准 `MediaRemote` 时间轴驱动下，异步并行拉取多源 LRC 歌词作为增强项（结合播放源 App 亲和加权、`album` 与时长评分、版本冲突惩罚、硬拒识阈值、繁简自动归一与本地 `v4_` 缓存），未达置信度阈值时宁缺毋滥，优雅展示「歌名 · 歌手 + 封面 + 精准进度条」。
   - **实时频谱**：基于 `Accelerate` (`vDSP`) 512 点 Hann 窗 FFT 计算 16 频段对数能量（24Hz 推送 `0x15 TouchBarSpectrum`），与 `AudioCapturePipeline` 联动且单独开启频谱时不静音 Mac 本地扬声器。

### 4.2 多源并发竞优、精准匹配与本地缓存（LyricPipeline）

1. **两阶段检索与综合打分**：第一阶段保留原始曲名中的版本修饰词（如 `(Live)`、`Remix`、`Cover`、`Acoustic`、`粤语`）并携带 `album` 与曲目时长并发检索四源；仅在第一阶段无达标候选且清洗后歌名不同时，才触发第二阶段去修饰词降级检索。候选评分统一在繁转简与去标点归一后计算标题/全歌手字符 bigram 相似度、专辑匹配度、曲目时长差（`≤1.5s` 最高加权、`>10s` 直接否决）以及版本/语种冲突重罚。
2. **播放源感知路由与严格拒识（宁缺毋滥）**：按当前 `sourceApp` 为对应同源词库加权（如网易云音乐→网易云、QQ音乐→QQ、酷狗音乐→酷狗、Apple Music/Spotify 外文曲目→LRCLIB），四源并发竞优取最高分；若标题/歌手相似度或总分未达最低置信度门槛（有时长 ≥78、无时长 ≥68），直接返回空歌词且不写缓存，避免冷门歌误命中错词并污染本地缓存。
3. **本地磁盘缓存、简繁归一与前瞻补偿**：双端统一以 `title|artist|duration_s` 生成 `track_id`，在 Host 缓存目录持久化 `v4_<track_id>`（含双语翻译副行与兜底封面链接），命中缓存 < 1 ms 响应；兼容标准 LRC `[offset:±ms]` 偏移标签，播放态默认叠加 `220ms` 端到端链路前瞻补偿，并在简体中文系统下自动统一繁体词源为简体。
   - **降级策略**：未匹配到高置信度时间轴歌词时，`media_flags.has_lyrics = 0`，客户端自然展示 `封面 + 歌名 · 歌手 + 精准进度条 + 音频频谱` 并清除上一首残留歌词。

### 4.3 时间轴同步与 120Hz 插值（解决漂移）

- **Host 端**：持有已解析的排序歌词数组 `lines[]`，每次状态变化或定时器（100ms 精度）根据当前估算播放位置执行**二分查找**定位 `line_index`。仅当 `line_index` 变化时发送 `TouchBarLyricState`。
- **Client 端**：结合 DeskMate 现有的 `ClockSyncEstimator`（`0x05` 校时通道已提供 `clock_offset_us`）：
  $$\text{now\_pos\_ms} = \text{position\_ms} + \frac{(\text{device\_now\_us} + \text{clock\_offset\_us} - \text{anchor\_host\_us}) \times \text{playback\_rate\_x1000}}{10^6}$$
- 客户端以屏幕原生刷新率（如 MatePad Pro 12.2 的 120/144Hz）用 `now_pos_ms` 驱动底部细进度条与 `word_spans` 逐字高亮扫光；Host 每 5 秒补发一次 `TouchBarMediaState` 锚点校准，彻底消除长曲目时间漂移。

---

## 5. 实时音频频谱采集架构

DeskMate v1.11.0 已在 macOS（ScreenCaptureKit / CoreAudio）与 Windows（WASAPI Loopback）实现了系统音频采集，频谱模块可直接复用同一条音频采集管线，但**逻辑上解耦于“是否把声音传到平板播放”**：

- 即使用户在电脑音箱/耳机听歌（平板静音），只要订阅了 `kTbFeatSpectrum` 且 `playback_state == Playing`，Host 端在后台对 48kHz PCM 做 512 点短时加窗 FFT，按对数频率划分为 16 个频段（60Hz–14kHz），做指数平滑（Attack 快、Release 慢）后量化为 `uint8[16]`，以 24Hz 下发 `TouchBarSpectrum`。
- 连续 1 秒静音自动置位 `flags.silent = 1` 并暂停发送，节省电量与总线唤醒。

---

## 6. 客户端 UI、交互与防误触设计

结合 [Pock](https://github.com/pock/pock)、[MTMR](https://github.com/toxblh/mtmr)、[EnergyBar](https://github.com/billziss-gh/EnergyBar)、[GoldenChaos-BTT](https://github.com/GoldenChaos/GoldenChaos-BTT) 和 [HapticKey](https://github.com/niw/HapticKey) 的核心设计经验，对 [KeyboardTrackpadView.ets](file:///Users/shi/study/frontend/projects/desk-mate/apps/harmonyos-client/entry/src/main/ets/components/KeyboardTrackpadView.ets)（及 Android 对等视图）进行如下重构：

### 6.1 布局结构调整

1. **瘦身 `topToolbar`**：移除原本塞在中间的 `TOOLBAR_FUNCTION_KEYS`，仅保留 `返回`、`主机状态`、`布局模式（键鼠/键盘/触控）`、`调校`、`切回副屏`。
2. **新增独立全宽 `TouchBarPanel`**：位于 `topToolbar` 下方、`KeyboardPanel` 正上方，高 `44vp`（手机端 `38vp`），深色半透明玻璃底色（`#141518`）+ 极细内描边，与下方键盘形成老款 MacBook Pro 的经典材质层次。
3. **移除纯键盘模式的固定 F 行**：`includeFunctionRow` 默认改为 `false`（省出整行高度让按键更舒展），按住 `fn` 键时 `TouchBarPanel` 瞬切为 `Esc + F1..F12` 胶囊排；纯键盘模式顶部原本的 32% 留白支持一键展开为**双行沉浸式 Touch Bar**（上方大字歌词 + 可拖进度条 + 频谱，下方快捷宏面板）。

### 6.2 三段式分区与手势规范

| 分区 | 默认内容 | 核心手势与交互 |
| :--- | :--- | :--- |
| **左侧固定区** | `Esc` 胶囊（右侧预留 6–8vp 防误触间隔） | 单击发 HID `Esc`；**按住/锁定 `fn` 时整条 Touch Bar 切换为 `F1..F12`** |
| **中间动态区** | **自动模式**：放歌时优先展示「歌词胶囊」（封面 + 歌词 + 迷你频谱），未放歌时按 `app_category` 自动展示对应快捷宏（通用 / IDE / 浏览器 / 剪辑） | **上下轻扫或点左侧切换点**：在「歌词 / App 上下文 / 通用宏 / 系统监控」间切换；**左右轻扫歌词**：切上一首/下一首；**双击歌词**：播/停；**长按歌词**：触发 `CopyTextToClipboard` 复制当前句到电脑剪贴板 |
| **右侧 Control Strip** | `IME 中/英徽标` + 暖琥珀 `亮度` + 霓虹青 `音量` + `静音` + 紫光 `截屏` | 点击展开独立 `TouchBarFluidSlider` 粒子流光滑条（支持 1:1 指针跟手、0%/100% 边缘橡皮筋回弹、音量青→蓝→紫→洋红声波流光与亮度橙→金→日光射线渐变，拖拽释放动态火花与 25% 里程碑粒子爆裂并同帧触发 5% 棘轮触觉震动，适配系统减弱动态效果） |

### 6.3 性能与防误触红线

- **组件隔离**：`TouchBarPanel` 必须是独立的 `@Component`（HarmonyOS）/ 独立 `FrameLayout` + 自绘 `SpectrumCanvasView` / `TouchBarFluidSliderView`（Android，零第三方依赖），其高频状态（频谱数组、逐字扫光进度）绝不提升到 `KeyboardTrackpadView` 父容器，确保打字时键盘面板与触控板零重绘。
- **独立触觉反馈**：参考 [HapticKey](https://github.com/niw/HapticKey)，Touch Bar 按钮点击使用比普通键帽更清脆的短震动，滑动滑条使用棘轮步进震动。
- **上下边缘缓冲**：Touch Bar 与数字行（`1..0`）之间保留 `6–8vp/dp` 间距，避免快速盲打数字行时误触歌词或滑条。

---

## 7. 跨端代码落点与分期实施路线

| 阶段 | 范围与核心交付 | 涉及主要文件 |
| :--- | :--- | :--- |
| **Phase 1：协议层与单测** | `kInputCapTouchBar`、`ControlOpcode::0x10..0x17` 结构体、显式小端编解码、Golden Vectors 与 `protocol_tests` 全覆盖 | `core/include/deskmate/protocol.hpp`<br>`core/src/protocol.cpp`<br>`core/tests/protocol_tests.cpp`<br>`core/tests/session_tests.cpp` |
| **Phase 2：客户端 UI 与本地能力** | `TouchBarPanel` 独立组件、深色 OLED 视觉、手势滑条 Control Strip、`fn` 瞬切 `F1..F12`、多套内置宏页、歌词/频谱渲染器（含 Mock 预览）及 NAPI/JNI 桥接 | `apps/harmonyos-client/entry/src/main/ets/components/TouchBarPanel.ets`<br>`apps/harmonyos-client/entry/src/main/ets/components/KeyboardTrackpadView.ets`<br>`apps/harmonyos-client/entry/src/main/cpp/device_engine.{hpp,cpp}`<br>`apps/android-client/app/src/main/java/dev/deskmate/client/TouchBarPanelView.java`<br>`apps/android-client/app/src/main/java/dev/deskmate/client/TouchBarFluidSliderView.java`<br>`apps/android-client/app/src/main/java/dev/deskmate/client/KeyboardTrackpadView.java`<br>`apps/android-client/app/src/main/cpp/client_engine.{hpp,cpp}` |
| **Phase 3：Host 媒体 + 歌词 + 系统状态** | macOS & Windows 分别实现 `MediaWatcher`、`LyricPipeline`（LRCLIB + 网易云/QQ音乐 + 本地缓存）、`SystemWatcher`（前台 App / IME / 真实音量亮度）与 `ActionExecutor` | `apps/macos-host/Sources/TouchBarCoordinator.swift`（新增）<br>`apps/windows-host/src/touchbar_coordinator.cpp`（新增） |
| **Phase 4：音频频谱与 V3 扩展** | 复用 Host 音频管线输出 16-band FFT；实现 `TouchBarAppList` 迷你 Dock 与桌面端自定义预设编辑器 | `apps/macos-host/`、`apps/windows-host/`、`apps/harmonyos-client/`、`apps/android-client/` |

---

## 8. 测试与验收清单

- **协议契约测试（`make test`）**：覆盖 `0x10..0x17` 合法编解码往返、超长截断/非法 UTF-8/保留位非零丢弃不崩、旧端未置位 `kInputCapTouchBar` 的静默降级。
- **歌词同步验收**：分别在 macOS（Apple Music / 网易云 / Spotify）与 Windows（网易云 / QQ音乐 / Edge 网页播放）测试切歌、暂停、拖拽进度条、纯音乐无歌词降级，长曲目播放 3 分钟后歌词误差 < 100 ms。
- **交互与性能验收**：在 MatePad Pro 12.2（120/144Hz）上开启歌词逐字扫光 + 24Hz 频谱同时快速打字和三指触控，确认无掉帧、无键位粘滞、滑条棘轮震动顺滑、切回副屏后 Host 采集线程 100% 休眠。
