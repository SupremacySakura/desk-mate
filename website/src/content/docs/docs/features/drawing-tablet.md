---
title: 数位屏与数位板
description: 数位屏直画、零视频流纯数位板模式（WorkMode::DrawingTablet）、450 ms 抬笔防误触与 HUD「仅笔防误触」、可自定义多方案 ExpressKeys 及 macOS / Windows 绘画软件配置说明。
---

`v1.17.0` 为 DeskMate 带来**纯用户态、免额外内核驱动**的全端手写笔与数位板体系：macOS / Windows 主控端与 HarmonyOS NEXT / Android 平板客户端共用同一套 `PenInputEvent`（32 字节）与 `WorkMode::DrawingTablet (4)` 协议，同时覆盖**数位屏直画**与**纯数位板模式**两种创作形态。

![纯数位板模式 OLED 深色画布与左侧 ExpressKeys 快捷键栏](../../../../assets/screenshot-drawing-tablet.png)

## 两种使用形态对比

| 维度 | 数位屏直画（Screen Tablet） | 纯数位板模式（Drawing Tablet） |
| --- | --- | --- |
| **工作模式** | `ExtendedDisplay (1)` / `MirrorDisplay (3)` | `DrawingTablet (4)` |
| **画面与虚拟屏** | 保留扩展副屏 / 镜像主屏画面，所见即所得直接落笔 | 暂停视频推流并销毁虚拟扩展屏，原副屏窗口自动回收至物理主屏 |
| **输入延迟与功耗** | 视频流 + 笔坐标并行传输 | 零编码 / 零解码功耗，保持 **8 ms** 轻量 USB 保活低延迟起笔 |
| **坐标映射** | 绝对坐标直通当前扩展屏或镜像内容视口 | 等比居中（默认，画圆不变椭圆）或铺满全屏，映射至指定物理显示器 |
| **适用设备** | 平板与手机（需配备手写笔） | **平板专属**（手机端隐藏纯数位板入口，保留数位屏直画） |

:::note[向后兼容]
连接旧版桌面主控端（未置位 `kInputCapStylusPen = 0x0040`）时，平板首页「数位板」卡片置灰并提示「需更新主机」，扩展屏内的手写笔自动回退为普通触控路径，不会中断会话。若主机没有可用物理显示器，切入 `DrawingTablet` 会被 Host 优雅拒绝并保持原模式。
:::

## 数位屏直画与 450 ms 防误触

### 高优旁路与传感器透传

在「扩展副屏」与「镜像主屏」画面中，无论桌面端「触控输入」选择何种模式（包括「虚拟触控板」相对模式），只要检测到手写笔（HarmonyOS `SourceTool.Pen` / `SourceTool.RUBBER`、Android `TOOL_TYPE_STYLUS` / `TOOL_TYPE_ERASER`），客户端与主控端即自动旁路走**绝对坐标数位笔注入**，不经触控板平滑滤波，保证原始高频采样直通：

- **压感（Pressure）**：归一化 `[0.0, 1.0]`，Windows 侧换算为 Windows Ink 标准 `0..1024`。
- **倾角（Tilt X / Tilt Y）**：`[-90.0°, 90.0°]`；Android 客户端根据 `AXIS_TILT` 与 `AXIS_ORIENTATION` 通过三角公式实时换算 `tilt_x` / `tilt_y`。
- **悬停（Hover）**：支持 `HoverEnter` / `HoverMove` / `HoverExit` 成对状态机；纯数位板画布提供 **0 延迟双环跟手光标**（刻意不挂位置缓动动画）。
- **橡皮擦与笔侧键**：支持笔尾硬件橡皮擦（`kPenFlagEraser`）与 ExpressKeys 软橡皮切换，以及实体笔侧键（`BUTTON_STYLUS_PRIMARY` 等）与 ExpressKeys 笔右键透传。

### 450 ms 抬笔防误触与笔手并行画布手势

为避免在 Clip Studio Paint（TabletPC）等软件中手腕压屏引发线条粘黏或误点击，同时支持左手双指/三指直观操作画布，客户端与主控端共同维护**笔优先防误触 + 笔手并行状态机**：

1. **落笔绝对优先与持久化掌压屏蔽**：`PenInputRouter` 严格按笔工具类型筛选活跃触点（不在多触点并存时盲取首点）；只要笔处于落笔接触（`tipDown`）状态，一切手指与掌压事件立即屏蔽并清零在途手势，已识别的掌压 `pointerId` 跨抬笔持续忽略直至离屏；抬笔后 **450 ms（悬停期间持续刷新）** 窗口内继续屏蔽单指误触与大面积掌压，同时在全屏 HUD 展开栏提供一键 **「仅笔防误触」** 锁定开关。
2. **双指 / 三指画布手势与原生透传**（纯数位板默认开启；可在顶栏「手势」胶囊或「设置 → 键鼠与触控 → 数位笔与手写笔」调节）：
   - **双指缩放 / 平移 / 旋转**：在画布手势激活期携带 `kInputFlagCanvasTouch`（`0x0020`）透传至桌面端——Windows 优先直通原生 `PT_TOUCH`（`InjectTouchInput`，无可用环境时平滑降级为连续 `Ctrl + Wheel` 缩放与平移），macOS 映射为平滑缩放手势，替代离散 `⌘+ / ⌘-`；
   - **双指轻点撤销 / 三指轻点重做**：复用 HID 键盘通道，按连接主机系统自动映射 macOS `⌘Z` / `⇧⌘Z` 与 Windows `Ctrl+Z` / `Ctrl+Y`，触发时在画布顶部展示克制的轻提示胶囊；
   - **扩展/镜像屏 10 秒用笔激活门控**：在扩展副屏 / 镜像主屏中，默认仅当过去 **10 秒内检测到手写笔活动**（或在设置中显式切换为「始终启用」）时才拦截撤销/重做，确保日常纯手指浏览网页与办公绝不误触。

### 自定义压感曲线与本地试笔预览

在纯数位板模式顶栏点击「压感」或前往「设置 → 键鼠与触控 → 数位笔与手写笔 → 压感曲线」，可打开深色 OLED 压感曲线编辑器，提供 `轻柔 / 线性（默认）/ 偏硬 / 自定义` 预设、1:1 跟手拖拽的三次贝塞尔控制点 `P1/P2`，以及严格旁路主机通信的本地实时试笔区。

## 纯数位板模式（`WorkMode::DrawingTablet = 4`）

从平板首页点击「数位板」卡片（或从扩展 / 镜像全屏 HUD 切换）即可进入纯数位板模式：

![平板端首页 2×2 工作模式卡片](../../../../assets/screenshot-home-modes.png)

- **虚拟屏零残留**：切入时 Host 停止采集编码并销毁该设备的虚拟扩展屏，确保原本放在副屏的画布窗口自动回到物理主屏；点击右上角「切回副屏」可恢复进入前的显示模式（`ExtendedDisplay` 或 `MirrorDisplay`）并重建虚拟屏。
- **目标物理显示器选择**：桌面端在「数位板模式」下提供「映射显示器」选择器（默认主显示器，并按设备持久化）；切换目标显示器或显示器分辨率 / 方向变化时，Host 立即通过 `ControlOpcode::TabletTargetInfo (0x0E)` 下发目标像素尺寸。
- **等比居中 vs 铺满全屏**：
  - **等比居中（默认）**：按目标显示器实际宽高比在 OLED 深色画布上框出有效感应区（四角定位角标 + 分辨率与比例标注），保证画圆不变椭圆；切入「软橡皮」时边框与状态点转为暖琥珀色调。
  - **铺满全屏**：将整个画布区域作为感应区，适合追求最大书写面积的笔记批注场景。

## 可自定义多方案 ExpressKeys 快捷键栏

纯数位板画布内置可折叠单侧 **ExpressKeys** 快捷键栏（支持左 / 右手切换与折叠收起），所有键盘动作复用 `InputKind::Key`（USB HID Usage Page `0x07`），笔辅助动作复用 `PenInputEvent` 标志位，**零额外服务端协议依赖**：

![自定义 ExpressKeys 快捷键编辑器](../../../../assets/screenshot-expresskeys-editor.png)

### 3 套内置方案（自动适配 macOS / Windows 键帽）

连接 macOS 主机时自动显示并发送 `⌘`（如重做默认 `⇧⌘Z`），连接 Windows 主机时自动切换为 `Ctrl`（如重做默认 `Ctrl+Y`）；一旦自定义修改键位即按自定义配置发送：

| 内置方案 | 默认键位数 | 典型适用场景与预设按键 |
| --- | --- | --- |
| **通用绘画**（默认） | 9 键 | Photoshop / Krita / CSP：撤销、重做、抓手（按住 `Space`）、缩笔（`[` 连发）、扩笔（`]` 连发）、软橡皮（切换）、Shift（按住）、吸色（按住 `Opt/Alt`）、笔右键（按住） |
| **笔记批注** | 7 键 | OneNote / 无边记 / PDF：撤销、重做、软橡皮（切换）、笔右键（按住）、缩小、放大、抓手（按住 `Space`） |
| **设计 / 通用** | 8 键 | Figma / 办公批注：撤销、重做、复制、粘贴、抓手（按住 `Space`）、Shift（按住）、Alt（按住）、主修饰键（按住） |

### 12 套方案 · 4 种动作 · 分组可视化选键

- **多方案管理与全方案重命名**：支持创建最多 **12 套**方案（可「空白场景」起步或「基于当前方案复制」），**包括 3 套内置方案在内的全部方案均可直接重命名**（如改为 `Photoshop`、`Blender`）；支持单方案恢复默认或「重置全部内置方案（保留自定义方案）」。
- **1–10 槽位与 4 种触发动作**：
  - `key_tap`（组合键点按）：支持「自动主修饰键（macOS=`⌘` / Windows=`Ctrl`）」与独立修饰键开关，支持开启 **长按连发**（按住约 320 ms 后每 85 ms 连续触发，适合画笔缩放）。
  - `key_hold`（按住保持）：按下发 `KeyDown`、松开或离页发 `KeyUp`（支持多键同时按住）。
  - `eraser_toggle`（软橡皮开关）：切换笔尖橡皮擦状态。
  - `pen_secondary_hold`（笔右键按住）：按住期间置位笔侧键（`kPenFlagBarrelSecondary`），松开即复位。
- **分组可视化选键编辑器**：按常用与导航、常用符号、A–Z、0–9、F1–F12 及按住修饰键分组，点选即绑定并实时预览当前主机快捷键标签；`≤ 8` 键等分自适应，`> 8` 键平滑滚动；侧栏底部「编辑」按钮支持轻点侧栏任意键帽直达编辑。

## macOS 与 Windows 绘画软件注意点

### macOS 主控端（`CGEvent`）

- 在已授予的 **辅助功能权限** 下通过纯用户态 `CGEvent`（`.tabletProximity` + `.tabletPoint`）注入原生 Cocoa 数位笔事件，无需额外安装驱动。
- 经检查可直接兼容 Apple 无边记（Freeform）、Photoshop、Krita 等支持原生 Cocoa 数位板事件的软件；若重新编译覆盖 `.app` 后无笔输入响应，请在主窗口点击「一键获取」或「重置旧授权」重新勾选辅助功能。

### Windows 主控端（原生 Windows Ink）

- 采用 Windows 10 1809+ 原生 Win32 `CreateSyntheticPointerDevice(PT_PEN)` + `InjectSyntheticPointerInput`（Windows Ink / `WM_POINTER` 通路），**免装第三方数位板驱动**，支持 1024 级压感、X/Y 倾角与笔侧键。
- **开启 Windows Ink / Tablet PC 模式**：DeskMate Windows 端通过系统原生 **Windows Ink（`WM_POINTER`）** 注入免驱压感，不走旧版 `WinTab` 内核驱动。在 **Krita**（及部分默认走旧版 `WinTab` 的软件）中使用时，需在 **设置 → 配置 Krita → 数位板设置** 中将数位板输入 API 切换为 **Windows 8+ Pointer Input（Windows Ink）** 并完全重启软件；Clip Studio Paint 请在 **偏好设置 → 数位板** 中启用 **Tablet PC**。
- **管理员权限与 UIPI 边界**：受 Windows UIPI 安全隔离限制，若目标绘画软件（如部分以管理员身份运行的修图/建模软件）以管理员身份启动，**「桌伴副屏」Windows 主控端也必须以管理员身份运行**，否则合成笔事件会被系统拦截。

## 相关文档

- 仓库设计文档：[docs/drawing-tablet-design.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/drawing-tablet-design.md)
- 反向触控、键鼠台与音频：[反向触控、键鼠台与音频](/desk-mate/docs/features/touch-and-audio/)
- 线缆格式与 Session API：[docs/protocol.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/protocol.md)
