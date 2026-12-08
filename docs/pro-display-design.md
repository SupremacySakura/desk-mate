# DeskMate Pro 显示体验设计文档（镜像主屏 · 文字清晰度与最高码率 · HiDPI 快捷缩放）

> 状态：**Implemented（已完成 `core/` 与四端代码落地及本地测试验证）**
> 目标版本：`v1.16.0`
> 适用范围：`core/` 共享协议层、`apps/macos-host/`、`apps/windows-host/`、`apps/harmonyos-client/`、`apps/android-client/`
> 关联文档：[docs/protocol.md](./protocol.md)、[docs/architecture.md](./docs/architecture.md)、[docs/ui-design.md](./docs/ui-design.md)

---

## 1. 背景与设计目标

截至 `v1.15.0`，DeskMate 已完成四端原生架构、120 Hz 硬编硬解、横竖屏扩展、键鼠 + Touch Bar 热切换、有线音频路由与 Windows 一键 WinUSB 引导。本设计文档规划 `v1.16.0` 的三项高价值显示体验升级，面向演示办公、代码/文档阅读与多分辨率高分平板场景：

1. **镜像主屏模式（`WorkMode::MirrorDisplay = 3`）**：激活协议中已预留的工作模式，四端同步上线。满足面对面演示、沙发/卧床单屏操控与多屏主机指定镜像源场景，且严守「绝不篡改物理主屏分辨率」边界。
2. **文字清晰度模式 & 设备端最高码率（`ControlOpcode 0x0D`）**：在保持全端 4:2:0 硬解 100% 兼容（零黑屏/软解退化风险）的前提下，通过移动端单一控制源提供「画质模式（标准流畅 / 文字清晰）」与「最高码率（自动 / 15–80 Mbps）」两项热更新配置，并为未来真 4:4:4 能力协商预留协议位。
3. **HiDPI 快捷缩放（纯桌面端）**：屏蔽 macOS 逻辑分辨率与 Windows DPI 缩放的平台差异，在桌面端多屏拓扑画布左下角状态胶囊与设备菜单中提供统一 3 档语义缩放（`较大文字` / `默认` / `更多空间`），按设备持久化记忆，切换不断流。

### 核心共识与红线

- **零破坏性兼容**：维持 `proto_rev = 1` 与 32 字节固定包头不变；通过 `HostCapabilities.input_capabilities` 能力位协商新控制指令，旧版主机/客户端自动降级不报错。
- **单一控制源**：与刷新率（v1.8）和输出分辨率（v1.10）一致，「画质模式」与「最高码率」仅在移动端设置与持久化，桌面端只读展示当前生效档位与实时码率；「HiDPI 快捷缩放」与「镜像源显示器选择」归属桌面主控端。
- **物理屏保护**：任何模式下禁止修改用户已有物理显示器的分辨率或 DPI 缩放；镜像模式自动隐藏 HiDPI 快捷缩放。
- **分片与带宽安全**：即使在手动 `60 / 80 Mbps` 与「文字清晰」模式下，两端编码器均强制约束瞬时峰值窗口，确保单帧体积安全低于 `64 × 12 KiB = 768 KiB` 的 USB 分片上限。

---

## 2. 线上协议与共享核心层设计（`core/`）

### 2.1 能力位扩展（向后兼容）

在 `core/include/deskmate/protocol.hpp` 的 `HostCapabilities.input_capabilities` 中新增两个能力位（复用 `STREAM_PREPARE` 13 字节扩展 body）：

```cpp
inline constexpr std::uint16_t kInputCapHidKeyboard     = 0x0001;
inline constexpr std::uint16_t kInputCapConsumerKeys    = 0x0002;
inline constexpr std::uint16_t kInputCapTrackpadSurface = 0x0004;
inline constexpr std::uint16_t kInputCapTouchBar        = 0x0008;
inline constexpr std::uint16_t kInputCapMirrorDisplay   = 0x0010;  // 新增：支持 WorkMode::MirrorDisplay (3)
inline constexpr std::uint16_t kInputCapStreamQuality   = 0x0020;  // 新增：支持 ControlOpcode::SetStreamQuality (0x0D)
```

**兼容规则**：
- 客户端仅在 `kInputCapMirrorDisplay` 置位时在首页和 HUD 启用「镜像主屏」切换（旧版 Host 上置灰或提示主机需升级）。
- 客户端仅在 `kInputCapStreamQuality` 置位时下发 `0x0D SetStreamQuality`；未置位时本地设置仍可保存，但跳过下发以免触发旧版 Host `UnsupportedControlOpcode`。

### 2.2 激活 `WorkMode::MirrorDisplay (3)`

沿用 `ControlOpcode::SetWorkMode (0x0C)`（2 字节定长：`mode (u8)` + `flags (u8)`）：

- **双向热切换支持**：
  - **Client → Host**：客户端点击首页模式卡或全屏 HUD 发起 `SetWorkMode(mode, flags=0)`。
  - **Host → Client**：桌面端在设备菜单发起模式切换时，Host 主动下发 `SetWorkMode(mode, flags=0)`，客户端切换状态并回复 `SetWorkMode(mode, flags=kWorkModeFlagAck)`（或直接接受 Host 权威广播的 `SetWorkMode(mode, flags=kWorkModeFlagAck)` 同步状态）。为保持状态机简洁与幂等，统一约定：
    - Client 请求：`SetWorkMode(mode, flags=0)` → Host 校验并执行 → 回复 `SetWorkMode(actual_mode, flags=kWorkModeFlagAck)`；
    - Host 主动切换：Host 先执行本地切换，再下发 `SetWorkMode(mode, flags=kWorkModeFlagAck)`，客户端收到带 `Ack` 的 `SetWorkMode` 直接对齐 `work_mode_` 并触发 UI 状态更新。
- **无物理显示器拒绝语义**：
  - 在 `HostSession` 中通过 `HostBoundary` 回调或前置状态标记 `mirror_available_`（由桌面端在显示器拓扑变化时更新）判断当前主机是否存在可用物理显示器。
  - 若 `next_mode == WorkMode::MirrorDisplay` 但 `!mirror_available_`，Host **不改变当前 `work_mode_`**，回复 `SetWorkMode(current_mode, kWorkModeFlagAck | kWorkModeFlagRejected)`（新增 `kWorkModeFlagRejected = 0x02`），客户端收到后保持原模式并弹出轻提示「当前电脑无可用物理显示器，已保持扩展副屏」（不中断健康会话）。
- **状态机采集意图与 IDR 恢复**：
  - `ExtendedDisplay` ↔ `MirrorDisplay`：保持 `Streaming` 与音频通道不断开；Host 通知上层切换采集源（销毁/重建虚拟屏），并通过现有 `reconfigure()` 协商新分辨率并强制首帧 IDR。
  - `MirrorDisplay` ↔ `KeyboardTrackpad`：与 `ExtendedDisplay` 逻辑对称，切入键鼠暂停采集，返回时恢复切走前的 `last_display_mode_`（`ExtendedDisplay` 或 `MirrorDisplay`）。

### 2.3 新增 `ControlOpcode::SetStreamQuality (0x0D)`

在 `enum class ControlOpcode : std::uint8_t` 中启用预留位 `0x0D`：

```cpp
SetStreamQuality = 0x0D,  // 12 字节定长，Client -> Host 请求，Host -> Client 回复 Ack
```

**二进制载荷格式（12 字节显式小端）**：

| 偏移 | 字段 | 类型 | 说明 |
| ---: | :--- | :--- | :--- |
| 0 | `encoding_version` | `uint8` | 当前为 `1` |
| 1 | `flags` | `uint8` | `bit0 (0x01)`: `kStreamQualityFlagAck`（Host 回复确认） |
| 2 | `quality_preset` | `uint8` | `0 = Standard`（标准流畅，默认），`1 = TextSharp`（文字清晰） |
| 3 | `chroma_hint` | `uint8` | `0 = Auto420`（当前默认），`1 = Prefer444`（未来预留，当前忽略回退 4:2:0） |
| 4 | `max_bitrate_mbps` | `uint16` | `0 = 自动`；非零表示用户设定的最高码率上限（有效范围 `5..120`，推荐档位 `15 / 25 / 45 / 60 / 80`） |
| 6 | `reserved` | `uint16` | 必须为 `0` |
| 8 | `reserved2` | `uint32` | 必须为 `0` |

**发送时机与状态机行为**：
1. 握手完成进入 `Streaming` 后，若客户端当前设置非默认值（或检测到 `kInputCapStreamQuality`），立即发送一次 `0x0D` 同步当前偏好。
2. 连接中用户在客户端修改「画质模式」或「最高码率」时，即时发送 `0x0D`。
3. Host 收到合法 `0x0D` 后：更新 `HostSession::stream_quality()`，回复带 `kStreamQualityFlagAck` 的 `0x0D`，并通知桌面端热重建编码器 + 强制发送 IDR 关键帧（不断开会话、不触发 `reconfigure()`）。

---

## 3. 模块一：镜像主屏模式（`MirrorDisplay`）四端设计

### 3.1 采集源选择与虚拟屏生命周期

- **默认目标与多屏选择**：
  - 每台已配对设备新增持久化字段 `mirrorSourceDisplayKey`（默认为空 = 跟随当前主屏）。
  - 桌面端左侧设备 `⋯` 菜单新增两项：
    - **工作模式切换**：`扩展副屏` / `镜像主屏` / `键盘与触控板`；
    - **镜像源显示器**（仅当主机存在 ≥ 2 块物理显示器时展开子菜单）：`跟随主屏（默认）` + 各物理显示器名称（剔除 DeskMate 自身虚拟屏）。
  - 若记忆的指定物理显示器离线，自动静默回退到当前主屏。
- **虚拟屏销毁与重建时机**：
  - `ExtendedDisplay → MirrorDisplay`：立即停止旧采集 → 销毁该设备对应的虚拟扩展屏（macOS `DisplaySession.destroy()` / Windows `VirtualDisplayManager::remove()`），让操作系统自动将原副屏窗口回收至物理屏 → 启动物理镜像源采集。
  - `MirrorDisplay → ExtendedDisplay`：停止物理屏采集 → 重新创建匹配该设备的虚拟扩展屏并恢复其方位与 HiDPI 缩放档位 → 启动虚拟屏采集。
  - **多设备独立性**：每条 USB 链路（`LinkSession` / `DeviceChannel`）独立持有 `work_mode`、`virtual_display` 与 `mirror_source`，允许设备 A 镜像主屏的同时设备 B 作为扩展副屏，或两台设备同时镜像同一主屏。

### 3.2 镜像分辨率缩放与会话内重协商

由于严禁修改物理主屏分辨率，物理源尺寸 $(W_{\text{src}}, H_{\text{src}})$ 与设备当前允许的最大像素框 $(W_{\text{dev}}, H_{\text{dev}})$（已扣除安全区且随设备横竖屏方向转置）往往不一致。主机端按以下公式计算编码输出尺寸 $(W_{\text{out}}, H_{\text{out}})$：

$$s = \min\left(1.0,\ \frac{W_{\text{dev}}}{W_{\text{src}}},\ \frac{H_{\text{dev}}}{H_{\text{src}}}\right)$$

$$W_{\text{out}} = \max\left(640,\ \lfloor W_{\text{src}} \cdot s \rfloor_{\text{even}}\right),\quad H_{\text{out}} = \max\left(480,\ \lfloor H_{\text{src}} \cdot s \rfloor_{\text{even}}\right)$$

- **不放大、等比缩放、偶数对齐**：例如 4K `3840×2160`（16:9）镜像到 `2800×1840`（3:2）平板时，输出 `2800×1576`；MacBook `3024×1964` 镜像到 `2800×1840` 时，输出 `2800×1818`。
- **硬件缩放管线**：
  - **macOS**：`ScreenCaptureKit` 的 `SCStreamConfiguration.width / height` 直接配置为 $(W_{\text{out}}, H_{\text{out}})$，`scalesToFit = true`，GPU 零拷贝高质量缩放后直入 `VideoToolbox`。
  - **Windows**：DXGI Desktop Duplication 采集物理源后，由现有 D3D11 `VideoProcessor` / 旋转着色器一步缩放到 $(W_{\text{out}}, H_{\text{out}})$ NV12 环形缓冲池后送入 Media Foundation 编码器。
- **无断链尺寸切换**：当 $(W_{\text{out}}, H_{\text{out}})$ 与当前流分辨率不同时，Host 自动发起 `HostSession::reconfigure()`，客户端无缝重置解码器 Surface 比例并按 `activeResolution` 等比居中显示（黑边/柱边自动生效），USB 链路与音频路由全程不中断。

### 3.3 镜像模式下的反向触控精确映射

- **移动端坐标归一化**：客户端触控层（HarmonyOS `Index.ets` / Android `MainActivity.java`）在扩展与镜像模式下统一计算画面内容视口矩形 `contentRect`（已扣除安全区与异比例黑边）：
  - 落点位于 `contentRect` 之外（黑边区域）的触摸按下事件直接忽略，不向主机发送；
  - 落点位于 `contentRect` 之内的坐标归一化至 `[0.0, 1.0]` 后按现有 `InputEvent` 协议发送。
- **桌面端目标区域绑定**：
  - 镜像模式下，触控注入引擎将 `[0.0, 1.0]` 映射到**当前被镜像物理显示器的 `bounds`**（macOS `CGDisplayBounds(mirrorDisplayID)` / Windows `MONITORINFO.rcMonitor`），而非已销毁的虚拟屏坐标。
  - 四种触控模式（兼容手势 / 仅单点 / 虚拟触控板 / 原生屏幕触控）均完整生效。

### 3.4 移动端交互与模式记忆

- **首页工作模式卡**：已连接态下展示三张模式卡片——`扩展副屏`、`镜像主屏`、`键盘与触控板`（当 `kInputCapMirrorDisplay` 未置位时，镜像卡片置灰并标注「需更新电脑端」）。
- **全屏 HUD**：在 `DisplayHudOverlay`（鸿蒙）与 `DisplayHudController`（Android）展开条中新增「镜像 / 扩展」一键热切按钮，顶部状态徽标区分当前处于 `扩展` 还是 `镜像`。
- **模式记忆规则**：
  - 会话内维护 `lastDisplayMode`（`ExtendedDisplay` 或 `MirrorDisplay`），从 `KeyboardTrackpad` 返回画面时自动恢复 `lastDisplayMode`；
  - USB 断开重新插线后，统一默认以 `ExtendedDisplay` 启动。

---

## 4. 模块二：文字清晰度模式 & 设备端最高码率

### 4.1 移动端设置项（单一控制源）

在鸿蒙端（`SettingsSection`）与 Android 端（`SettingsSection.java`）的「设置 → 视频」分组下新增两项本地持久化设置：

| 设置项 | 可选值 | 默认值 | 说明 |
| :--- | :--- | :--- | :--- |
| **画质模式** | `标准流畅` / `文字清晰` | `标准流畅` | 副注说明：`文字清晰模式提高静态画面与细小文字锐利度，略增编码功耗` |
| **最高码率** | `自动（推荐）` / `15` / `25` / `45` / `60` / `80 Mbps` | `自动` | 副注说明：`自动按分辨率与画质模式动态调节；手动档位作为码率上限` |

### 4.2 桌面端编码器参数与分片安全上限

两端编码器统一实现 `resolveStreamBitrate(width, height, fps, codec, qualityPreset, maxBitrateMbps)`：

1. **基础目标码率计算**：
   - `effectiveFps = fps <= 60 ? fps : 60 + (fps - 60) * 0.5`
   - `Standard` 档：`bpp = hevc ? 0.065 : 0.09`
   - `TextSharp` 档：`bpp = hevc ? 0.125 : 0.165`（HEVC 提升约 1.9×、H.264 提升约 1.8× 目标码率密度，显著减少小号彩色代码字体块效应）
2. **最高码率封顶策略**：
   - 当 `max_bitrate_mbps == 0`（自动）：
     - macOS 上限：`Standard = 45 Mbps`，`TextSharp = 75 Mbps`；
     - Windows 上限：`Standard = 24 Mbps`（保持既有 USB 2.0 稳态），`TextSharp = 60 Mbps`；
   - 当 `max_bitrate_mbps > 0`（用户手动指定 `15 / 25 / 45 / 60 / 80`）：
     - 桌面端直接以 `max_bitrate_mbps * 1_000_000` 作为上限（下限保留 `8 Mbps`）；
     - 若用户手动选了高于默认计算的档位且处于 `TextSharp` 模式，允许目标码率随分辨率/帧率上浮至该封顶值。
3. **质量权重差异（`Standard` vs `TextSharp`）**：
   - **macOS (`VideoEncoder.swift`)**：
     - `Standard`：`PrioritizeEncodingSpeedOverQuality = true`、`DataRateLimits` 1.30× 突发系数；
     - `TextSharp`：`PrioritizeEncodingSpeedOverQuality = false`（优先保画质细节）、允许更优量化分配（`Quality` 提示 / 更宽松平均码率）。
   - **Windows (`capture_encoder.cpp`)**：
     - `Standard`：`AVEncCommonQualityVsSpeed = 0`（最低延迟优先）、`PeakConstrainedVBR` 1.30×；
     - `TextSharp`：适度提升 `AVEncCommonQualityVsSpeed`（如 `35`–`50`，保留硬件实时零 B 帧前提下提升宏块与文字边缘质量）与 `AVEncCommonQuality`（如 `85`）。
4. **硬安全边界（防撞 64 分片上限）**：
   - 单帧硬件协议上限为 `64 × 12 KiB = 768 KiB`。两端在设置 VBV / `DataRateLimits` 突发窗口时，强制将单帧等效峰值预算钳制在 `<= 600 KiB`（250 ms 窗口内或 VBV buffer size 上限控制），防止高码率（60–80 Mbps）突发大 IDR 帧超过 64 分片导致丢帧卡顿或 USB STALL。
5. **热生效流程**：
   - 收到 `0x0D` 且参数变化时，桌面端重建编码器实例（`VideoEncoderCore` / Media Foundation MFT），并立即 `requestKeyframe()` 发送首帧 IDR，画面无黑屏闪烁、不断链。
   - 桌面端状态胶囊与诊断信息只读显示当前画质档位（如 `文字清晰 · 60M 上限`）与实时码率。

---

## 5. 模块三：HiDPI 快捷缩放（纯桌面端）

### 5.1 统一语义模型与 UI 入口

定义跨桌面端统一的 3 档缩放枚举（按 `deviceID` 持久化存储）：

```text
DisplayScalePreset:
  - largerText   ("较大文字")
  - standard     ("默认")
  - moreSpace    ("更多空间")
```

- **UI 落点（遵循 `docs/ui-design.md` Quiet Squircle 规范）**：
  1. **多屏拓扑画布左下角状态胶囊**：当选中一台处于「扩展副屏」模式的 DeskMate 虚拟屏时，在分辨率/刷新率文字右侧嵌入紧凑的 3 档分段胶囊（`大字` / `默认` / `紧凑` 或图标+短文案），点击即刻生效。
  2. **左侧设备列表 `⋯` 菜单**：增加「显示缩放」子菜单（`较大文字` / `默认（推荐）` / `更多空间`）。
- **显示与隐藏条件**：
  - 处于 `MirrorDisplay` 或 `KeyboardTrackpad` 模式，或选中的是物理显示器时，自动隐藏缩放控件；
  - macOS 虚拟屏处于 1x 非 HiDPI 降级状态（如 `max(pixelWidth, pixelHeight) < 1600`）时，缩放控件置灰并悬浮提示「当前分辨率不支持 HiDPI 缩放」。

### 5.2 macOS 底层实现（`DMVirtualDisplay.m` & `DisplaySession.swift`）

- **一次性预发布三档 2x HiDPI 逻辑模式**：
  - 已知设备协商物理像素 $(W_{\text{px}}, H_{\text{px}})$，在 `useHiDPI == true` 时：
    - `standard (1.0×)`：逻辑 $(W_0, H_0) = (W_{\text{px}}/2,\ H_{\text{px}}/2)$，2x 帧缓冲 = $(W_{\text{px}}, H_{\text{px}})$；
    - `largerText (0.8×)`：逻辑 $(W_{\text{lg}}, H_{\text{lg}}) = (\lfloor W_0 \cdot 0.8 \rfloor_{\text{even}},\ \lfloor H_0 \cdot 0.8 \rfloor_{\text{even}})$，2x 帧缓冲 = $(2 W_{\text{lg}}, 2 H_{\text{lg}})$；
    - `moreSpace (1.2×)`：逻辑 $(W_{\text{ms}}, H_{\text{ms}}) = (\lfloor W_0 \cdot 1.2 \rfloor_{\text{even}},\ \lfloor H_0 \cdot 1.2 \rfloor_{\text{even}})$，2x 帧缓冲 = $(2 W_{\text{ms}}, 2 H_{\text{ms}})$；
  - `CGVirtualDisplayDescriptor.maxPixelsWide / maxPixelsHigh` 设为覆盖 `moreSpace` 的 2x 像素上限（即 $2 W_{\text{ms}} \times 2 H_{\text{ms}}$），并将上述三档对应的 `2x` 与 `1x` mode 一并写入 `settings.modes`（保持 `settings.hiDPI = 1`）。
- **秒切不断流**：
  - 切换档位时，只需调用 `DMVirtualDisplaySession.selectHiDPIMode(logicalWidth:logicalHeight:refreshRate:)`（内部调用 `CGDisplaySetDisplayMode`），无需销毁重建虚拟屏；
  - `ScreenCaptureKit` 采集输出尺寸**始终锁死在设备协商物理像素 $(W_{\text{px}}, H_{\text{px}})$**（`scalesToFit = true`），因此 USB 视频流与编码器甚至无需重协商，实现 `< 100 ms` 零黑屏秒切，且所有三档均享受 macOS 真 2x Retina 字体亚像素渲染。
  - 切换完成后调用 `DisplaySession.arrangeDisplays()` 重新对齐拓扑边界，防止逻辑宽高变化导致虚拟屏与主屏出现缝隙或重叠。

### 5.3 Windows 底层实现（`virtual_display.cpp` & `monitor_layout.cpp`）

- **原生 DisplayConfig DPI 缩放接口**：
  - 通过 `QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, ...)` 定位目标 Parsec VDD 虚拟屏对应的 `LUID adapterId` + `UINT32 sourceId`（严格校验 `is_virtual == true`，绝不触碰物理显示器）；
  - 使用 Windows 标准 `DisplayConfigGetDeviceInfo` 读取 `DISPLAYCONFIG_DEVICE_INFO_GET_DPI_SCALE`（结构含 `minScaleRel`、`curScaleRel`、`maxScaleRel`，其中 `0` 为系统推荐基准缩放，每 ±1 代表一档 25% 步进，如 `125% / 150% / 175% / 200%`）；
  - 语义档位映射：
    - `standard` → `relativeVal = 0`（系统推荐基准档）；
    - `largerText` → `relativeVal = min(+1, maxScaleRel)`（放大一档，通常 +25%）；
    - `moreSpace` → `relativeVal = max(-1, minScaleRel)`（缩小一档，通常 -25%）；
  - 调用 `DisplayConfigSetDeviceInfo`（`DISPLAYCONFIG_DEVICE_INFO_SET_DPI_SCALE`）即刻生效，不重建虚拟屏、不中断 DXGI 桌面复制。

---

## 6. 分阶段实施计划与代码落点

| 阶段 | 核心交付内容 | 主要修改文件 |
| :--- | :--- | :--- |
| **Phase 1：共享协议与核心状态机** | 新增 `kInputCapMirrorDisplay`、`kInputCapStreamQuality`、`kWorkModeFlagRejected`、`ControlOpcode::SetStreamQuality (0x0D)` 编解码、激活 `WorkMode::MirrorDisplay`（含无物理屏拒绝）、双向 `SetWorkMode` 同步，补齐 `core/tests/` 与 Golden 校验 | `core/include/deskmate/protocol.hpp`<br>`core/include/deskmate/session.hpp`<br>`core/src/protocol.cpp`<br>`core/src/host_session.cpp`<br>`core/src/device_session.cpp`<br>`core/tests/protocol_tests.cpp`<br>`core/tests/session_tests.cpp` |
| **Phase 2：macOS Host** | 镜像主屏采集与虚拟屏销毁/重建、物理源选择与触控坐标绑定、`0x0D` 画质/码率热重建编码器、`DMVirtualDisplay` 三档 2x HiDPI 预发布与秒切、拓扑画布胶囊与设备菜单 UI | `apps/macos-host/Sources/DMVirtualDisplay.{h,m}`<br>`apps/macos-host/Sources/DisplaySession.swift`<br>`apps/macos-host/Sources/VideoEncoder.swift`<br>`apps/macos-host/Sources/Bridge*.{hpp,cpp}`<br>`apps/macos-host/Sources/AppController*.swift`<br>`apps/macos-host/Sources/HostWindow*.swift` |
| **Phase 3：Windows Host** | 镜像主屏 DXGI 采集与 Parsec VDD 销毁/重建、物理源选择与触控映射、`0x0D` 画质/码率热更新、`DisplayConfig` 虚拟屏 DPI 三档调节、Direct2D 胶囊与菜单 UI，远程编译校验 | `apps/windows-host/src/capture_encoder_common.cpp`<br>`apps/windows-host/src/capture_encoder.cpp`<br>`apps/windows-host/src/virtual_display.cpp`<br>`apps/windows-host/src/host_controller*.cpp`<br>`apps/windows-host/src/studio_ui_*.cpp` |
| **Phase 4：HarmonyOS Client** | 首页「镜像主屏」模式卡、HUD 扩展/镜像一键热切、从键鼠返回恢复 `lastDisplayMode`、扣除黑边的镜像触控归一化、「设置 → 视频」新增画质模式与最高码率并透传 NAPI `0x0D` | `apps/harmonyos-client/entry/src/main/cpp/device_engine.{hpp,cpp}`<br>`apps/harmonyos-client/entry/src/main/ets/pages/Index.ets`<br>`apps/harmonyos-client/entry/src/main/ets/components/{Settings*,DisplayHudOverlay}.ets`<br>`apps/harmonyos-client/entry/src/main/ets/UiModels.ets` |
| **Phase 5：Android Client** | 与鸿蒙端完整对齐：镜像模式卡、HUD 切换、黑边扣除触控、画质模式与最高码率设置、JNI `0x0D` 透传 | `apps/android-client/app/src/main/cpp/client_engine.{hpp,cpp}`<br>`apps/android-client/app/src/main/java/dev/deskmate/client/{MainActivity,HomeSection,SettingsSection,DisplayHudController,UiModels}.java` |
| **Phase 6：联调、文档与测试闭环** | 跑通全部单测与平台契约测试，同步更新 `docs/protocol.md`、`docs/architecture.md`、`README.md`、`README.en.md` 与各端 `README.md` | `docs/protocol.md`、`docs/architecture.md`、`README.md`、`README.en.md`、`apps/*/README.md` |

---

## 7. 测试与验收清单

- **自动化单测与契约测试**：
  - `make test`：覆盖 `0x0D SetStreamQuality` 合法/非法/保留位/超范围编解码、`MirrorDisplay` 模式切换、`kWorkModeFlagRejected` 无物理屏拒绝、旧端未置位能力位静默兼容。
  - `bash apps/common/tests/run_platform_tests.sh` 与 `make -C apps/macos-host test`：覆盖镜像等比缩放偶数对齐计算、码率与 VBV 600 KiB 封顶函数、Windows DPI 档位边界映射与 macOS 三档 HiDPI 逻辑尺寸计算。
- **核心真机验收场景**：
  1. **镜像主屏热切换**：`扩展 → 镜像 → 键鼠 → 返回镜像 → 扩展` 全程不断开 USB 与音频路由，切入镜像后原副屏窗口自动回到主屏，物理主屏分辨率零变化；点击镜像画面四周黑边无误触，点内容区四角精准命中。
  2. **无头/多屏边界**：双屏主机切换镜像源生效；无物理屏主机点镜像被优雅拒绝并提示。
  3. **画质与最高码率热更新**：在 IDE 代码界面下从 `标准流畅` 切到 `文字清晰`、并将最高码率在 `15 / 45 / 80 Mbps` 间热切，确认实时码率与细小文字锐度即时变化且 120 Hz 推流无 STALL 断连。
  4. **HiDPI 快捷缩放**：macOS 与 Windows 桌面端在「较大文字 / 默认 / 更多空间」间连续切换，画面不断流、拓扑不错位、重连自动记住该设备上次缩放档位；切入镜像模式后缩放控件自动隐藏。
