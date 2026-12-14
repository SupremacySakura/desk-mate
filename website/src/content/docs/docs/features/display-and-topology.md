---
title: 显示与多屏拓扑
description: 自动排布、镜像主屏、文字清晰与最高码率、HiDPI 快捷缩放的实现与使用方式。
---

本页说明 DeskMate 在显示侧的完整能力：独立虚拟扩展屏、多屏空间拓扑排布、镜像主屏模式、画质与码率热更新，以及 HiDPI 快捷缩放。

## 独立虚拟扩展屏

| 平台 | 机制 |
| --- | --- |
| macOS | 每台设备连接时根据 `device_id` 生成唯一非零 `serialNum` 与显示名称（`DeskMate · <设备名>`），通过 `DisplayConfigCoordinator` 串行执行 `CGVirtualDisplay` 创建 / 销毁与全局布局事务；优先 2x HiDPI，无法发布 2x 时自动降级为 1x |
| Windows | 集成 Parsec VDD IOCTL（含 100 ms keep-alive 与零闪烁状态保持）及 MttVDD 命名管道；自动启用非活跃扩展输出并通过 `SetDisplayConfig` 无重叠排布拓扑 |

**扩展副屏模式下 Host 端绝不将主屏静默冒充为扩展屏输出，也不销毁非自身创建的外部显示器。**

## 多屏空间拓扑

- 支持 **右侧 / 左侧 / 上方 / 下方** 四个方位，并按设备持久化 **「锚点显示器 + 精确相对偏移 `(dx, dy)`」**，同时支持画布拖拽与系统显示设置调整后的双向回写；冷连、USB 插拔、休眠唤醒及切模式重连后自动恢复排列。
- 桌面端「设置」新增全局 **「插入设备时自动连接」** 开关与单设备 **「设为仅手动连接」** 菜单；关闭后插入设备不自动发起 AOA START，可在左侧「待连接设备」按需手动触发连接。
- 同侧接入多块副屏时，通过单次原子 `CGBeginDisplayConfiguration` 自动向外顺延或并排对齐，确保副屏之间与主屏互不重叠。
- 桌面端拓扑画布支持屏幕卡片点选、整组拖动、实时 FPS 标注与悬浮「刷新拓扑」胶囊；左下角状态胶囊显示选中屏幕的分辨率与刷新率。
- 设备 `⋯` 菜单同样提供方位切换，与画布双向高亮。

### 横屏 / 竖屏 / 自动旋转

设备端「扩展副屏」提供三档方向设置：

| 方向 | 行为 |
| --- | --- |
| `landscape`（默认） | 横屏输出 |
| `portrait` | 竖屏输出，按真实宽高上报并适配上下挖孔与四角 R 角安全区 |
| `auto` | 自动旋转，带 600 ms 防抖 |

- 全屏 HUD 提供一键横竖屏翻转；翻转后按真实宽高重新上报并触发 `PeerReconnect` 同链路软重连。
- 预设与自定义分辨率按方向自动转置，异比例画面继续等比居中。
- macOS `DisplaySession` 按 `height > width` 判定竖屏并使用独立的逻辑尺寸下限（竖屏 `480×640`、横屏 `640×480`），HiDPI 判定改用 `max(pixelWidth, pixelHeight) >= 1600`。
- Windows `virtual_display.cpp` 改用 `EnumDisplaySettingsExW(..., EDS_ROTATEDMODE)` 枚举全方向模式并支持 `DMDO_90` 竖屏兜底旋转；`capture_encoder.cpp` 新增 DXGI 输出旋转感知与旋转着色器管线。

## 镜像主屏模式（`WorkMode::MirrorDisplay = 3`）

四端同步支持「扩展副屏 / 镜像主屏 / 键盘与触控板 / 数位板（平板）」不断链热切换。

- **虚拟屏生命周期**：切入镜像时立即停止旧采集 → 销毁该设备的虚拟扩展屏（让系统把原副屏窗口回收至物理屏）→ 启动物理镜像源采集；切回扩展时重建虚拟屏并恢复方位与 HiDPI 档位。
- **镜像源选择**：默认跟随主屏；主机存在 ≥ 2 块物理显示器时可指定任意在线物理显示器，按设备持久化到 `PairedDeviceStore.mirrorSourceDisplayID`；记忆的显示器离线时静默回退主屏。
- **无物理屏拒绝**：主机没有可用物理显示器时，Host 回复 `SetWorkMode(current_mode, kWorkModeFlagAck | kWorkModeFlagRejected)`，**不改变当前模式**，客户端保持原模式并提示。
- **等比缩放、不放大、偶数对齐**：

  $$s = \min\left(1.0,\ \frac{W_{\text{dev}}}{W_{\text{src}}},\ \frac{H_{\text{dev}}}{H_{\text{src}}}\right)$$

  $$W_{\text{out}} = \max\left(640,\ \lfloor W_{\text{src}} \cdot s \rfloor_{\text{even}}\right),\quad H_{\text{out}} = \max\left(480,\ \lfloor H_{\text{src}} \cdot s \rfloor_{\text{even}}\right)$$

  例如 4K `3840×2160` 镜像到 `2800×1840` 平板时输出 `2800×1576`；MacBook `3024×1964` 镜像到 `2800×1840` 时输出 `2800×1818`。**任何模式下都禁止修改用户已有物理显示器的分辨率或 DPI。**
- **黑边防误触**：落点位于内容视口 `contentRect` 之外的触摸按下事件直接忽略；之内的坐标归一化到 `[0.0, 1.0]` 后映射到被镜像物理显示器的 `bounds`（macOS `CGDisplayBounds` / Windows `MONITORINFO.rcMonitor`）。
- **多设备独立性**：每条 USB 链路独立持有 `work_mode`、`virtual_display` 与 `mirror_source`，允许设备 A 镜像主屏的同时设备 B 作为扩展副屏。

## 画质模式与最高码率（`ControlOpcode 0x0D`）

设备端是唯一控制源；桌面端只读展示当前生效档位与实时码率。

| 设置项 | 可选值 | 默认值 |
| --- | --- | --- |
| **画质模式** | `标准流畅` / `文字清晰` | `标准流畅` |
| **最高码率** | `自动（推荐）` / `15` / `25` / `45` / `60` / `80 Mbps` | `自动` |

### 编码器参数

1. **基础目标码率**：`effectiveFps = fps <= 60 ? fps : 60 + (fps - 60) * 0.5`；`Standard` 档 `bpp = hevc ? 0.065 : 0.09`，`TextSharp` 档 `bpp = hevc ? 0.125 : 0.165`（HEVC 约 1.9×、H.264 约 1.8× 目标码率密度）。
2. **最高码率封顶**：`max_bitrate_mbps == 0`（自动）时 macOS 上限为 `Standard 45 Mbps` / `TextSharp 75 Mbps`，Windows 为 `Standard 24 Mbps` / `TextSharp 60 Mbps`；手动指定时以 `max_bitrate_mbps * 1_000_000` 为上限（下限保留 `8 Mbps`）。
3. **质量权重**：macOS `Standard` 走 `PrioritizeEncodingSpeedOverQuality = true` + `DataRateLimits` 1.30× 突发；`TextSharp` 关闭该属性并允许更优量化分配。Windows `Standard` 用 `AVEncCommonQualityVsSpeed = 0` + `PeakConstrainedVBR` 1.30×；`TextSharp` 适度提升 `QualityVsSpeed`（35–50）与 `AVEncCommonQuality`（如 85）。
4. **硬安全边界**：单帧硬件协议上限为 `64 × 12 KiB = 768 KiB`，两端强制把单帧等效峰值预算钳制在 `<= 600 KiB`，防止高码率突发大 IDR 帧超过 64 分片。
5. **热生效**：收到 `0x0D` 且参数变化时桌面端重建编码器实例并立即 `requestKeyframe()`，画面无黑屏闪烁、不断链。

### 能力位与兼容

`HostCapabilities.input_capabilities` 中：

```cpp
kInputCapHidKeyboard     = 0x0001;
kInputCapConsumerKeys    = 0x0002;
kInputCapTrackpadSurface = 0x0004;
kInputCapTouchBar        = 0x0008;
kInputCapMirrorDisplay   = 0x0010;  // 支持 WorkMode::MirrorDisplay (3)
kInputCapStreamQuality   = 0x0020;  // 支持 ControlOpcode::SetStreamQuality (0x0D)
kInputCapStylusPen          = 0x0040;  // 支持 PenInputEvent 与 WorkMode::DrawingTablet (4)
kInputCapClipboardSync      = 0x0080;  // 支持 ControlOpcode::ClipboardSync (0x18)
kInputCapCanvasNativeTouch  = 0x0100;  // 支持 kInputFlagCanvasTouch 画布原生手势透传
kInputCapColorProfile       = 0x0200;  // 支持 ControlOpcode::SetColorProfile (0x1A)
kInputCapMicUplink          = 0x0400;  // 支持 ControlOpcode::MicControl (0x19) 与麦克风上行
kInputCapHdr10              = 0x0800;  // 支持 10-bit P010 / HDR10 (PQ) 输出
```

客户端仅在对应能力位置位时才启用相关入口；未置位时本地设置仍可保存，但跳过下发以免触发旧版 Host 的 `UnsupportedControlOpcode`。`proto_rev` 维持 `1`，与旧版客户端 / 主控端 100% 互通。

## HiDPI 快捷缩放（纯桌面端）

统一 3 档语义缩放，屏蔽 macOS 逻辑分辨率与 Windows DPI 缩放的平台差异：

| 档位 | macOS 实现 | Windows 实现 |
| --- | --- | --- |
| 较大文字 `largerText` | 逻辑尺寸按 `0.8×` 换算后重新 `selectHiDPIMode` | `relativeVal = min(+1, maxScaleRel)`（通常 +25%） |
| 默认 `standard` | `1.0×`，逻辑尺寸 = 物理像素 / 2 | `relativeVal = 0`（系统推荐基准档） |
| 更多空间 `moreSpace` | 逻辑尺寸按 `1.2×` 换算 | `relativeVal = max(-1, minScaleRel)`（通常 -25%） |

- **入口**：多屏拓扑画布左下角状态胶囊 + 左侧设备列表 `⋯` 菜单「显示缩放」子菜单。
- **隐藏条件**：处于 `MirrorDisplay` 或 `KeyboardTrackpad` 模式、或选中的是物理显示器时自动隐藏；macOS 虚拟屏处于 1x 非 HiDPI 降级状态（`max(pixelWidth, pixelHeight) < 1600`）时控件置灰并提示。
- **秒切不断流**：macOS 侧一次性预发布三档 2x 与 1x mode，切换只调用 `CGDisplaySetDisplayMode`；采集输出尺寸始终锁死在设备协商物理像素，因此 USB 视频流与编码器无需重协商，实现 `< 100 ms` 零黑屏秒切。Windows 侧通过 `DisplayConfigSetDeviceInfo` 即刻生效，不重建虚拟屏、不中断 DXGI 桌面复制。
- **持久化**：档位按设备保存（`PairedDeviceStore.preferredScalePreset`），下次连接自动恢复；切换完成后重排虚拟屏拓扑。

## 输出分辨率、10-bit / HDR10、色彩模式与安全区

- **输出分辨率**：自适应（默认）、6 档常用预设（`1280×720`、`1920×1080`、`1920×1200`、`2560×1440`、`2560×1600`、`2160×1440`）与自定义宽高，校验 `640–3840 × 480–2160`、宽高比 `≤ 3.5:1`、横屏偶数对齐。
- **全链路 10-bit / HDR10 与 Display P3 透传（`SetColorProfile 0x1A`）**：移动端「设置 → 显示与画质」支持 **色彩模式（自动 / 标准 sRGB / 广色域 P3）** 与 **10-bit / HDR（关闭 8-bit / 10-bit SDR / 真 HDR）**（默认关闭 `8-bit`，双端均支持 10-bit/HDR 时展示轻量引导提示；任一端不支持、使用 H.264 或硬件编码初始化失败均自动无感回退 8-bit NV12）。macOS 支持 `DMVirtualDisplay` EDR 安全探针与 `VideoToolbox` Main10（含 P010 静止补帧）；Windows 通过 GPU 着色器将 `scRGB/PQ` 直转 `P010` 并接入硬件 Main10 MFT（自动识别 MttVDD HDR 扩展屏，默认 Parsec VDD 下自动走 10-bit SDR）；HarmonyOS（`OH_COLORSPACE_BT2020_PQ_LIMIT`）与 Android（`COLOR_MODE_HDR`）硬件 Main10 解码后直出 HDR Surface。
- **画面安全区**：自动避让 / 对称居中 / 全屏铺满三档；「全屏铺满」仅清零安全区边距，仍按协商分辨率等比居中显示。

## 相关文档

- 仓库设计文档：[docs/pro-display-design.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/pro-display-design.md)
- 数位屏与数位板：[数位屏与数位板](/desk-mate/docs/features/drawing-tablet/)
- 线缆格式与 Session API：[docs/protocol.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/protocol.md)
