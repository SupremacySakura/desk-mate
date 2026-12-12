# DeskMate 数位板与数位屏模式设计文档（Drawing Tablet & Stylus Pen）

> 状态：**一期与二期 PR-1（压感曲线自定义与试笔预览）已全端落地（Core / macOS Host / Windows Host / HarmonyOS NEXT / Android 客户端代码已对齐；二期保留笔手并行双指画布手势，待真机手写笔终验）**
> 适用范围：一期覆盖 `core/` 共享协议层、`apps/macos-host/`、`apps/windows-host/`、`apps/harmonyos-client/` 与 `apps/android-client/`；二期 PR-1 已落地纯客户端压感曲线自定义与旁路试笔预览，后续保留笔手并行双指画布手势
> 关联文档：[docs/protocol.md](./protocol.md)、[docs/architecture.md](./architecture.md)、[docs/pro-display-design.md](./pro-display-design.md)、[docs/ui-design.md](./ui-design.md)

---

## 1. 背景与设计目标

截至 `v1.16.0`，DeskMate 已具备有线扩展副屏、镜像主屏、键盘与触控板（含 Touch Bar）、有线音频路由以及文字清晰度/HiDPI 快捷缩放能力。但在手写笔记、批注、修图与插画绘制场景中，现有触控通道仅能以鼠标/普通触点形式注入，缺少压感（Pressure）、倾角（Tilt）、悬停（Hover）、橡皮擦与防误触支持。

本设计规划一套**纯用户态、免额外内核驱动**的跨平台手写笔与数位板体系，共用同一套底层协议与主控端注入引擎，同时满足两种使用形态：

1. **数位屏直画（Screen Tablet）**：在现有的「扩展副屏（`ExtendedDisplay`）」与「镜像主屏（`MirrorDisplay`）」画面上直接用笔绘制，自动透传压感、倾角、悬停与橡皮擦状态。
2. **纯数位板模式（`WorkMode::DrawingTablet = 4`）**：类似独立无屏 Wacom 数位板，切入后暂停视频采集推流（零编码功耗、极低输入延迟）并销毁虚拟扩展屏，平板呈现极简深色感应画布 + 左右手可折叠 ExpressKeys 快捷栏，将笔坐标绝对映射到电脑指定物理显示器。

### 核心共识与红线

- **零破坏性兼容**：维持 `proto_rev = 1` 与 32 字节固定包头不变；通过 `HostCapabilities.input_capabilities` 新增能力位协商，旧版主控端/客户端自动降级不报错、不中断会话。
- **纯用户态免驱路线**：
  - **macOS**：在现有辅助功能权限下通过 `CGEvent`（`.tabletProximity` + `tabletPoint` 字段）注入原生 Cocoa 数位笔事件，不依赖受限的 `IOHIDUserDevice` entitlement 或 DriverKit。
  - **Windows**：采用 Windows 10 1809+ 原生 Win32 `CreateSyntheticPointerDevice(PT_PEN)` + `InjectSyntheticPointerInput`（Windows Ink / `WM_POINTER` 通路），不引入第三方内核驱动，也不兼容仅认旧版 Wintab 的老软件（在 UI/文档中明确指引开启 Windows Ink / Tablet PC 模式）。
- **手写笔最高优先级**：在扩展/镜像屏中，无论当前选择何种触控模式（包括虚拟妙控板相对模式），只要检测到手写笔即强制旁路走绝对坐标数位笔注入，并在笔活跃期间及抬笔后 **150 ms** 防抖窗口内屏蔽手指触控（基础防误触）。
- **虚拟屏零残留**：切入纯数位板模式时主动销毁该设备虚拟扩展屏（与 `MirrorDisplay` 一致），确保原副屏窗口自动回收至物理主屏、光标不会滑入不可见区域；切回扩展副屏时按既有机制自动重建。
- **物理屏保护与等比不畸变**：纯数位板模式绝不修改物理显示器分辨率；平板画布默认采用**等比居中映射（Force Proportions）**并绘出有效感应区淡边框，确保画圆不变椭圆，同时提供「铺满全屏（Stretch）」切换项。
- **平板专属形态**：手机形态隐藏纯数位板模式入口（保留扩展屏/镜像/键鼠模式）；二期 PR-1 已在鸿蒙与 Android 客户端补齐压感曲线自定义（`轻柔 / 线性 / 偏硬 / 自定义` 贝塞尔曲线）与旁路实时试笔预览，后续 PR-2 再补齐笔手并行双指画布手势。

---

## 2. 线上协议与共享核心层设计（`core/`）

### 2.1 能力位、工作模式与控制指令扩展

在 `core/include/deskmate/protocol.hpp` 中进行向后兼容扩展：

```cpp
// HostCapabilities::input_capabilities（13 字节 STREAM_PREPARE 扩展尾部）
inline constexpr std::uint16_t kInputCapHidKeyboard     = 0x0001;
inline constexpr std::uint16_t kInputCapConsumerKeys    = 0x0002;
inline constexpr std::uint16_t kInputCapTrackpadSurface = 0x0004;
inline constexpr std::uint16_t kInputCapTouchBar        = 0x0008;
inline constexpr std::uint16_t kInputCapMirrorDisplay   = 0x0010;
inline constexpr std::uint16_t kInputCapStreamQuality   = 0x0020;
inline constexpr std::uint16_t kInputCapStylusPen       = 0x0040;  // 新增：支持 PenInputEvent (kind=7) 与 DrawingTablet 模式

enum class WorkMode : std::uint8_t {
  ExtendedDisplay = 1,
  KeyboardTrackpad = 2,
  MirrorDisplay = 3,
  DrawingTablet = 4,  // 新增：纯数位板模式（无视频流）
};

enum class ControlOpcode : std::uint8_t {
  // ... 0x01..0x0D 保持不变
  TabletTargetInfo = 0x0E,  // 新增：Host -> Device 同步纯数位板映射目标物理屏像素尺寸
  // 0x0F 仍保留
};
```

**兼容规则**：
- 客户端仅在检测到 `kInputCapStylusPen` 置位时发送 `InputKind::Pen` 数据包并启用首页「数位板模式」卡片；若连接旧版主控端，首页卡片置灰并提示「需更新电脑端」，扩展屏内手写笔回退走现有普通触控路径。
- 当主机无可用物理显示器时，若客户端请求切入 `WorkMode::DrawingTablet`，Host 与 `MirrorDisplay` 保持一致，返回 `SetWorkMode(current_mode, kWorkModeFlagAck | kWorkModeFlagRejected)` 优雅拒绝，不中断会话。

### 2.2 新增 `ControlOpcode::TabletTargetInfo (0x0E)`

纯数位板模式下无视频帧下发，客户端需要知道主控端目标物理显示器的实际宽高比，才能在平板画布上精确框出等比有效感应区。

**二进制载荷格式（12 字节显式小端，Host → Device）**：

| 偏移 | 字段 | 类型 | 说明 |
| ---: | :--- | :--- | :--- |
| 0 | `encoding_version` | `uint8` | 当前为 `1` |
| 1 | `flags` | `uint8` | 保留置 `0` |
| 2 | `reserved1` | `uint16` | 必须为 `0` |
| 4 | `target_width_px` | `uint32` | 目标物理显示器像素宽度（需 `> 0`） |
| 8 | `target_height_px` | `uint32` | 目标物理显示器像素高度（需 `> 0`） |

**发送时机**：
1. Host 确认切入 `WorkMode::DrawingTablet` 时，紧随 `SetWorkMode(DrawingTablet, Ack)` 下发一次 `TabletTargetInfo`。
2. 处于 `DrawingTablet` 期间，用户在桌面主控端切换目标物理显示器、或目标显示器分辨率/横竖屏发生变化时，立即重新下发 `TabletTargetInfo`。

### 2.3 独立定长手写笔输入载荷（`PenInputEvent`，32 字节小端）

复用 `MessageType::Input (0x03)`（不可分片，要求匹配非零 `video_stream_id`，包头 `Header.timestamp_us` 承载客户端单调微秒时间戳），在 `InputKind` 中新增 `Pen = 7`，采用独立 32 字节定长载荷（与既有 28 字节 `InputEvent` 按首字节 `payload[0]` 严格区分）：

```cpp
enum class InputKind : std::uint8_t {
  TouchDown = 1,
  TouchMove = 2,
  TouchUp = 3,
  TouchCancel = 4,
  Scroll = 5,
  Key = 6,
  Pen = 7,
};

enum class PenPhase : std::uint8_t {
  HoverEnter = 1,
  HoverMove = 2,
  HoverExit = 3,
  Down = 4,
  Move = 5,
  Up = 6,
  Cancel = 7,
};

inline constexpr std::uint16_t kPenFlagInRange             = 0x0001;
inline constexpr std::uint16_t kPenFlagTipDown             = 0x0002;
inline constexpr std::uint16_t kPenFlagBarrelPrimary       = 0x0004;
inline constexpr std::uint16_t kPenFlagBarrelSecondary     = 0x0008;
inline constexpr std::uint16_t kPenFlagEraser              = 0x0010;
inline constexpr std::uint16_t kPenFlagDrawingTabletSurface = 0x0020;
```

**二进制载荷格式（32 字节显式小端）**：

| 偏移 | 字段 | 类型 | 合法范围与校验规则 |
| ---: | :--- | :--- | :--- |
| 0 | `kind` | `uint8` | 必须为 `7`（`InputKind::Pen`） |
| 1 | `phase` | `uint8` | `1..7`（对应 `PenPhase`） |
| 2 | `flags` | `uint16` | 仅允许 `0x0001..0x003F`，其余未定义位必须为 `0` |
| 4 | `x` | `float32` | 有限值，归一化坐标 `[0.0, 1.0]` |
| 8 | `y` | `float32` | 有限值，归一化坐标 `[0.0, 1.0]` |
| 12 | `pressure` | `float32` | 有限值，`[0.0, 1.0]`（悬停阶段建议为 `0.0`） |
| 16 | `tilt_x` | `float32` | 有限值，角度 `[-90.0, 90.0]`（右倾为正） |
| 20 | `tilt_y` | `float32` | 有限值，角度 `[-90.0, 90.0]`（下倾为正） |
| 24 | `twist` | `float32` | 有限值，笔杆旋转角 `[0.0, 360.0]`（一期客户端可填 `0.0`） |
| 28 | `reserved` | `uint32` | 必须为 `0` |

**校验与容错**：
- 长度不为 32 字节、浮点字段为 NaN/Inf 或越界、未知 `phase`、保留位非零时，解码器返回 `ErrorAction::DiscardMessage` 丢弃单包，不终止健康 Session。
- `HostSession` 新增 `take_pen_input_events()` 与 `DeviceSession::send_pen_input(const PenInputEvent&)`（或由 `HostSession` 统一队列暴露），与既有 `InputEvent` 零耦合，避免破坏所有现有调用点。

### 2.4 `WorkMode::DrawingTablet` 状态机语义（`core/src/host_session.cpp` & `device_session.cpp`）

- **切入 `DrawingTablet`**：
  - 保持 `SessionState::Streaming`、心跳与 Input/HID 键盘通道活跃；
  - `capture_encoding_intent()` 置为 `false`（与 `KeyboardTrackpad` 一致，暂停视频推流且不触发 30 秒 Pause Grace 超时）；
  - 与 `KeyboardTrackpad` 保持同款 **8 ms 轻量 USB 保活节拍**（`kKeyboardTrackpadKeepaliveIntervalNs`），避免无视频流时 USB Bulk 链路进入节能挂起导致起笔首点延迟。
- **退出 `DrawingTablet`**：
  - 切回 `ExtendedDisplay` 或 `MirrorDisplay` 时，恢复 `capture_encoding_intent()`、按上层显示状态重建虚拟屏（或挂载物理镜像源）并强制首帧发送 IDR 关键帧；
  - 在 `Streaming` 期间客户端同样记录 `lastDisplayMode`（`ExtendedDisplay` / `MirrorDisplay`），从纯数位板点击「返回画面」时恢复至上次显示模式。

---

## 3. 模块一：macOS 主控端设计（`apps/macos-host/`）

### 3.1 `CGEvent` 数位笔注入器（`Sources/InputInjector.swift`）

在 `TouchInputSink` 协议中新增两个原子方法，保持完整可单测性：

```swift
func postTabletProximity(
    entering: Bool,
    isEraser: Bool,
    deviceID: UInt64,
    at point: CGPoint
)

func postTabletPoint(
    phase: DMPenPhase,
    at point: CGPoint,
    pressure: Double,
    tiltX: Double,
    tiltY: Double,
    buttons: UInt32,
    isEraser: Bool,
    deviceID: UInt64
)
```

**`LiveTouchInputSink` 注入细节**：

1. **Proximity 成对状态机**：
   - 维护 `penInProximity: Bool` 与 `penIsEraser: Bool`。
   - 首次收到 `HoverEnter` / `HoverMove` / `Down` 时（或橡皮擦与笔尖切换时），若尚未进入 proximity，先发送 `CGEvent(source: eventSource)` 且 `type = .tabletProximity`：
     - `tabletProximityEventEnterProximity = 1`
     - `tabletProximityEventPointingDeviceType = isEraser ? 3 /* eraser */ : 1 /* pen */`
     - `tabletProximityEventSystemTabletID = 1`
     - `tabletProximityEventDeviceID = Int64(deviceID)`
     - `tabletProximityEventCapabilityMask = 0x0FFF`（声明支持压感、X/Y 倾角与按钮）
   - 收到 `HoverExit`、`Cancel` 或会话 `reset()` 时，若 `penInProximity == true`，先确保若处于 `tipDown` 则补发 `.leftMouseUp`（压感 `0.0`），再补发 `tabletProximityEventEnterProximity = 0` 的离开事件，防止目标软件卡在笔刷状态。
2. **鼠标复合事件 + Tablet Point 字段**：
   - 依据 `phase` 映射 `CGEventType`：
     - `HoverEnter` / `HoverMove` → `.mouseMoved`（同步更新光标位置）
     - `Down` → `.leftMouseDown`（若 `kPenFlagBarrelSecondary` 置位则映射 `.rightMouseDown`）
     - `Move` → `.leftMouseDragged`（若处于悬停移动则 `.mouseMoved`）
     - `Up` / `Cancel` → `.leftMouseUp`
   - 在生成的 `CGEvent` 上写入 Cocoa 数位板识别所需的全部关键字段：
     - `event.setIntegerValueField(.mouseEventSubtype, value: Int64(NX_SUBTYPE_TABLET_POINT))`（即 `1`）
     - `event.setDoubleValueField(.mouseEventPressure, value: pressure)`
     - `event.setDoubleValueField(.tabletEventPointPressure, value: pressure)`
     - `event.setDoubleValueField(.tabletEventTiltX, value: clamp(tiltX / 90.0, -1.0, 1.0))`
     - `event.setDoubleValueField(.tabletEventTiltY, value: clamp(tiltY / 90.0, -1.0, 1.0))`
     - `event.setIntegerValueField(.tabletEventPointButtons, value: Int64(buttons))`
     - `event.setIntegerValueField(.tabletEventDeviceID, value: Int64(deviceID))`
   - 通过 `event.post(tap: .cghidEventTap)` 投递；压感/倾角事件不经 `QuartzTrackpadSurfaceState` 平滑滤波，保持原始高频采样直通。
3. **高优旁路与手指冲突清理**：
   - `TouchInputEngine.processPen(_:displayBounds:)` 直接绕过 `currentMode`（无论当前为 `nativeTouch` / `virtualTrackpad` / `compatibleGestures` / `singleTouchOnly`），将 `(x, y)` 绝对映射至 `displayBounds`；`targetBoundsForPen(channel:isDrawingTabletSurface:)` 对 `WorkMode::MirrorDisplay (3)` 与 `WorkMode::DrawingTablet (4)` 均通过 `resolveMirrorPhysicalDisplay(for:)` 解析当前被镜像或选定的物理显示器矩形（多屏镜像非主物理显示器时同样精确落点），扩展屏模式映射至虚拟屏 `displaySession?.bounds()`。
   - 若笔介入时存在未结束的手指拖拽或双指滚动，先温和收尾手指状态（抬起/结束滚动），避免鼠标按键状态卡死。

### 3.2 纯数位板模式与目标物理屏管理

- **虚拟屏销毁与恢复**：在 `DeviceChannel.swift` / `AppController.swift` 处理 `WorkMode::DrawingTablet` 时，调用与 `MirrorDisplay` 相同的虚拟屏清理逻辑（停止 `ScreenCaptureKit` 与 `VideoEncoder`，销毁该设备的 `DisplaySession` 虚拟扩展屏），但**不启动物理屏采集**。
- **目标物理显示器选择**：
  - 每台设备持久化 `drawingTabletTargetDisplayKey`（默认为空 = 主显示器 `CGMainDisplayID()`）。
  - 复用 `MirrorDisplay` 的物理显示器枚举逻辑（过滤 DeskMate 自身虚拟屏）；在主控端界面设备卡片处于「数位板模式」时，于状态栏/菜单中展示「映射显示器」下拉选择器。
  - 切入 `DrawingTablet` 或切换目标显示器时，读取目标屏像素尺寸并发送 `ControlOpcode::TabletTargetInfo (0x0E)`。

---

## 4. 模块二：Windows 主控端设计（`apps/windows-host/`）

### 4.1 Windows Ink 合成笔注入器（`include/deskmate/windows/input_injector.hpp` & `src/input_injector.cpp`）

- **动态加载 Win32 API**：
  - 从 `user32.dll` 通过 `GetProcAddress` 加载 `CreateSyntheticPointerDevice`、`InjectSyntheticPointerInput`、`DestroySyntheticPointerDevice`（要求 Windows 10 1809+）。
  - 若当前系统不支持或创建失败，`kInputCapStylusPen` 自动置 `0` 并记录诊断日志，绝不崩溃。
  - 在 `TouchInputSink` 中新增 `pen_injection_available()`、`send_pen_input(const PenContactSample&)` 与 `reset_pen_input()`，支持离线单元测试模拟验证。
- **`POINTER_TYPE_INFO` 字段映射**：
  - 设备创建：由 `Win32TouchInputSink` 实例按通道独立持有 `HSYNTHETICPOINTERDEVICE`，在 `DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2` 上下文按需懒创建；当虚拟桌面边界 `(SM_XVIRTUALSCREEN, SM_YVIRTUALSCREEN, SM_CXVIRTUALSCREEN, SM_CYVIRTUALSCREEN)` 变化、目标屏变更或收到 `WM_DISPLAYCHANGE` / DPI / 排列更新通知时，先安全抬笔/离开再 `DestroySyntheticPointerDevice` 并按新拓扑重建设备，析构时自动销毁。
  - 坐标映射：先将归一化 `(x, y)` 映射并钳位到目标显示器物理像素矩形 `rcMonitor` 的 `[left, left + width - 1] × [top, top + height - 1]`（扩展屏为虚拟屏、镜像模式为镜像源物理屏、数位板为选定物理屏），注入 Win32 `InjectSyntheticPointerInput` 前再显式减去 `(SM_XVIRTUALSCREEN, SM_YVIRTUALSCREEN)` 转为内核期望的虚拟屏幕包围盒相对坐标，同步填充 `ptPixelLocation` 与 `ptPixelLocationRaw`。
  - 传感器字段：
    - `penInfo.penMask = PEN_MASK_PRESSURE | PEN_MASK_TILT_X | PEN_MASK_TILT_Y`（若 `rotation != 0` 追加 `PEN_MASK_ROTATION`）
    - `penInfo.pressure = static_cast<UINT32>(std::lround(std::clamp(pressure, 0.0f, 1.0f) * 1024.0f))`（Windows Ink 标准 `0..1024`）
    - `penInfo.tiltX = static_cast<INT32>(std::lround(std::clamp(tilt_x, -90.0f, 90.0f)))`
    - `penInfo.tiltY = static_cast<INT32>(std::lround(std::clamp(tilt_y, -90.0f, 90.0f)))`
    - `penInfo.penFlags`：按需置位 `PEN_FLAG_BARREL`（`kPenFlagBarrelPrimary`）、`PEN_FLAG_INVERTED` / `PEN_FLAG_ERASER`（`kPenFlagEraser`）。
  - 状态标志位（`pointerInfo.pointerFlags`）与 `ButtonChangeType` 严格遵循 Win32 `PT_PEN` 状态机（由 `plan_synthetic_pen_frames()` 统一规划，所有帧均携带 `POINTER_FLAG_PRIMARY`）：
    - `HoverEnter` / `HoverMove`：`POINTER_FLAG_INRANGE | POINTER_FLAG_UPDATE | POINTER_FLAG_PRIMARY`（首次进入叠加 `POINTER_FLAG_NEW`）
    - `Down`：若此前尚未 `in_range`，先自动补一帧 `INRANGE | NEW | UPDATE | PRIMARY` 接近帧，再发 `POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT | POINTER_FLAG_FIRSTBUTTON | POINTER_FLAG_DOWN | POINTER_FLAG_PRIMARY`（`POINTER_CHANGE_FIRSTBUTTON_DOWN`）
    - `Move`（落笔中）：若尚未处于接触态则先按需补发接近/落笔帧避免丢包后无法出墨，否则发 `POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT | POINTER_FLAG_FIRSTBUTTON | POINTER_FLAG_UPDATE | POINTER_FLAG_PRIMARY`
    - `Up`（抬笔但仍在悬停范围）：`POINTER_FLAG_INRANGE | POINTER_FLAG_UP | POINTER_FLAG_PRIMARY`（`POINTER_CHANGE_FIRSTBUTTON_UP`）
    - `HoverExit`：若此前处于 `tipDown`，先补一帧 `POINTER_FLAG_INRANGE | POINTER_FLAG_UP | POINTER_FLAG_PRIMARY` 再发 `POINTER_FLAG_UPDATE | POINTER_FLAG_PRIMARY`（不带 `INRANGE` 与 `INCONTACT`）
    - `Cancel`：`POINTER_FLAG_CANCELED | POINTER_FLAG_PRIMARY | (was_in_contact ? POINTER_FLAG_UP : POINTER_FLAG_UPDATE)`，同时清空 `in_range` 与 `in_contact`
- **高优路由与权限边界**：
  - `InputInjector::inject_pen()` 独立高优路由，旁路 4 种触控模式并重置未完成的手指交互状态。
  - **UIPI 与 Windows Ink 提示**：在 Windows 主控端「数位板模式」状态区与文档中明确提示：
    1. 请在绘画软件中启用 **Windows Ink / Tablet PC** 模式（如 Krita 设置 → 数位板 → Windows Ink；CSP 偏好设置 → 数位板 → Tablet PC）；
    2. 若目标绘画软件以管理员身份运行，桌伴主控端也需以管理员身份运行才能注入。

### 4.2 纯数位板模式与目标物理屏管理

- 切入 `WorkMode::DrawingTablet` 时，停止 DXGI Desktop Duplication 与 Media Foundation 编码器，调用 `VirtualDisplayManager::remove()` 销毁该设备的 Parsec VDD 虚拟扩展屏。
- 复用现有物理显示器枚举（`EnumDisplayMonitors` 排除 Parsec 虚拟屏），默认映射主屏，并在 Direct2D 主控端设备菜单/工具区提供「映射显示器」下拉选择；切换或进入模式时同步发送 `ControlOpcode::TabletTargetInfo`。

---

## 5. 模块三：HarmonyOS NEXT 客户端设计（`apps/harmonyos-client/`）

### 5.1 底层手写笔采集与 150 ms 防误触状态机

鉴于社区已确认 ArkUI 高层 `Gesture` 在手写笔 hover/touch 时会被打断，手写笔与手指分流**全部下沉到容器底层回调**（视频画布层与 `DrawingTabletView` 共用同一套分流工具模块 `PenInputRouter.ets`）：

1. **事件来源判定**：
   - `.onHover((isHover: boolean, event: HoverEvent) => ...)` 与 `.onHoverMove((event: HoverEvent) => ...)`：
     - 仅处理 `event.sourceTool === SourceTool.Pen || event.sourceTool === SourceTool.RUBBER`。
     - `isHover == true` 发 `HoverEnter`，移动发 `HoverMove`（`pressure = 0`），`isHover == false` 发 `HoverExit`。
   - `.onTouch((event: TouchEvent) => ...)`:
     - 若 `event.sourceTool === SourceTool.Pen || event.sourceTool === SourceTool.RUBBER`：
       - 提取首触点坐标 `(touch.x, touch.y)`、`event.pressure`（钳制 `[0, 1]`）、`event.tiltX`、`event.tiltY`（若接口返回未定义则回退 `0`）、`isEraser = (event.sourceTool === SourceTool.RUBBER)`；
       - 按 `TouchType.Down / Move / Up / Cancel` 分别发送 `PenPhase.Down / Move / Up / Cancel`；
       - 调用 `event.stopPropagation()`，避免向上层冒泡误触发手指手势。
2. **150 ms 防误触与笔手并行分流（Palm Rejection + Canvas Gesture）**：
   - 维护状态：`isPenInRange: boolean`、`isPenDown: boolean`、`lastPenInactiveAtMs: number` 与 `lastStylusActivityMs: number`。
   - 规则：
     - 只要 `isPenDown === true`（落笔绘制中），一切手指触控一律丢弃并立即 `TouchCancel` 清理在途手指/双指状态，确保笔轨迹绝不被打断；
     - 笔悬停（`isPenInRange`）或抬笔后 `150 ms` 窗口内（`nowMs - lastPenInactiveAtMs < 150`），单指误触及掌压大面积触点（`major >= 48 vp` / `normalizedSize >= 0.45` / `canceled`）一律屏蔽；而清晰的 2 指（缩放/平移/轻点撤销）与 3 指（轻点重做）手势可在 `!isPenDown` 时顺畅并行。
     - 扩展/镜像屏下，因 `XComponent` 绑定 `libraryname` 后 ArkUI 会跳过其自身 `.onTouch`/`.onHover` 回调，`Index.ets` 在 `XComponent` 正上方（`zIndex(1)`，位于 `DisplayHudOverlay` `zIndex(2)` 之下）对齐叠放 `HitTestMode.Transparent` 的透明 ArkTS 交互承接层捕获压感笔与门控手指触控；ArkTS 通过 `native.setDisplayGestureGate(gateOpen)` 与 C++ `napi_init.cpp`（`DispatchTouchEvent`）协同切换：门控开启时由 `CanvasGestureRecognizer` 接管撤销/重做拦截与触控快照转发，门控关闭时继续透传走 C++ 原生 120 Hz 低延迟转发（且仅屏蔽 `tipDown` 与悬停/150 ms 窗口内单指掌压）。

### 5.2 纯数位板坐标等比居中映射算法

设平板深色画布区域尺寸为 $(W_c, H_c)$，主控端通过 `TabletTargetInfo (0x0E)` 下发的目标物理显示器像素尺寸为 $(W_t, H_t)$（未收到时默认取 `16:9`）：

- **等比居中模式（Force Proportions，默认）**：
  $$r_c = \frac{W_c}{H_c},\quad r_t = \frac{W_t}{H_t}$$
  - 若 $r_c > r_t$（画布更宽）：有效感应区高度 $H_a = H_c$，宽度 $W_a = H_c \cdot r_t$，水平居中偏移 $X_0 = (W_c - W_a)/2,\ Y_0 = 0$；
  - 否则（画布更高，如 3:2 映射 16:9）：有效感应区宽度 $W_a = W_c$，高度 $H_a = W_c / r_t$，垂直居中偏移 $X_0 = 0,\ Y_0 = (H_c - H_a)/2$。
  - 在画布上以极低对比度细边框（如 `1 vp`、`rgba(255,255,255,0.16)`、圆角 `12 vp`）标出 $(X_0, Y_0, W_a, H_a)$ 有效感应区；笔坐标归一化为：
    $$u = \text{clamp}\left(\frac{x - X_0}{W_a}, 0, 1\right),\quad v = \text{clamp}\left(\frac{y - Y_0}{H_a}, 0, 1\right)$$
- **铺满全屏模式（Stretch）**：直接令 $(X_0, Y_0, W_a, H_a) = (0, 0, W_c, H_c)$，适合追求最大书写面积的笔记批注用户。

### 5.3 平板端工作模式入口与 `DrawingTabletView.ets` UI 设计

- **首页工作模式卡（`UiModels.ets` & `HomeView.ets`）**：
  - `WorkModeId` 新增 `'drawing_tablet'`，在 `WORK_MODE_CATALOG` 中追加「数位板模式」卡片（平板端自动排布为规整的 **2×2 网格**）。
  - `buildWorkModesForState(..., isPhone, hostSupportsMirrorDisplay, hostSupportsStylusPen)`：
    - 当 `isPhone === true` 时直接过滤隐藏 `drawing_tablet` 卡片；
    - 当已连接但 `!hostSupportsStylusPen` 时卡片置灰，标签显示「需更新主机」。
- **纯数位板界面布局（`components/DrawingTabletView.ets` + `deskmate/Motion.ets`，遵循 Apple Fluid Interfaces 与 Quiet Squircle 极简深色视觉）**：
  - **三层冷调暗色材质与克制层级**：
    - 摒弃高噪点硬灰描边，建立「OLED 深空画布底面（`#07090D`）→ 有效感应区微抬面（`#0D1017`）→ 半透明磨砂浮动控件（`BlurStyle.BACKGROUND_THIN` / `BACKGROUND_REGULAR` + `0.6–0.7 vp` 极细内高光 `#14FFFFFF–#1FFFFFFF`）」三层材质与同心圆角体系；遵循「不将两层半透明玻璃直接叠放」原则，侧栏内的键帽采用实色深灰微抬面（`#1A1F2B`）保证文本与 `tnum` 快捷键标签高可读性。
  - **主画布区**：深邃 OLED 暗色底面，有效感应区采用极细框 + 四角柔和 L 形定位角标 + 极低干扰比例标注（如 `16:10 · 等比映射`）；切换「等比 ↔ 铺满」或折叠/左右切换侧栏时，感应区矩形尺寸与位置通过临界阻尼弹簧曲线（`curves.springMotion(0.32, 1.0)`）可中断平滑插值；软橡皮激活时边框与状态点平滑过渡为暖琥珀色调。笔尖悬停/落笔光标刻意**不挂位置动画**，保证 1:1 零延迟跟手光晕反馈。
  - **顶部浮动工具栏**：按信息层级分组为左侧「退出 + 目标主机与等宽分辨率胶囊」与右侧「等比/铺满分段胶囊 + 压感胶囊 + 手势开关胶囊 + 快捷栏位置/折叠/自定义胶囊 + 切回副屏胶囊」，并支持 `TouchType.Down` 即时微缩与响应弹簧回弹；触发双指撤销/三指重做时画布顶部居中淡入 Quiet Squircle 轻提示胶囊（约 `820 ms` 自动淡出，遵循系统 Reduce Motion）。
  - **可折叠单侧 ExpressKeys 快捷栏（`deskmate/TabletExpressKeys.ets` + `components/ExpressKeysEditorModal.ets`，默认靠左）**：
    - **纯客户端零协议改动**：全部键盘动作复用现有 `native.sendInput(KEY_KIND, ...)`（USB HID Usage Page `0x07`），笔辅助动作复用 `PenInputRouter` 的 `PEN_FLAG_ERASER`（`setSoftwareEraser`）与 `PEN_FLAG_BARREL_SECONDARY`（`setSoftwareBarrelSecondary`）。
    - **流体按压与空间一致性**：ExpressKeys 键帽在 `TouchType.Down` 瞬间触发物理按压微缩（`0.95`）与高亮（`curves.responsiveSpringMotion`），长按连发（`repeatOnHold`）时附带克制脉冲指示；侧栏折叠/展开沿所处边缘同路径进出（`sidebarEdgeTransition`）；快速切换 Popover 从触发的方案胶囊附近锚定展开/收回（`anchoredPopoverTransition`）；编辑器弹窗采用居中对称弹簧缩放与背景柔暗转场（`modalScaleTransition` / `backdropScrimTransition`）。全链路遵守 `REDUCE_MOTION_STORAGE_KEY`，系统开启「减弱动态效果」时自动退化为温和淡入淡出。
    - **多场景预设方案（Profile）**：内置 3 套默认方案（每套按 `handshakeHostOs` / `hostOs` 自动适配 macOS `⌘` 与 Windows `Ctrl`，其中内置「重做」通过 `winOverride` 实现 macOS 默认 `⇧⌘Z`、Windows 默认 `Ctrl+Y`，一旦用户自定义键位即按自定义配置发送）：
      1. **通用绘画**（默认，适配 PS / Krita / CSP，9 键）：撤销、重做、抓手（按住 `Space`）、缩笔（`[`，支持长按连发）、扩笔（`]`，支持长按连发）、软橡皮（切换）、Shift（按住）、吸色（按住 `Opt/Alt`）、笔右键（按住 `pen_secondary_hold`）。
      2. **笔记批注**（适配 OneNote / 无边记 / PDF，7 键）：撤销、重做、软橡皮（切换）、笔右键（按住）、缩小（主修饰+`-`）、放大（主修饰+`=`）、抓手（按住 `Space`）。
      3. **设计 / 通用**（适配 Figma / 办公，8 键）：撤销、重做、复制、粘贴、抓手（按住 `Space`）、Shift（按住）、Alt（按住）、主修饰键（按住）。
    - **单按键槽位配置（1–10 槽位，支持增删、编辑与上移/下移调序）与 4 种动作类型**：
      - `key_tap`（组合键点按）：支持「自动主修饰键（macOS=`⌘` / Windows=`Ctrl`）」及显式修饰键开关（`Ctrl` / `Shift` / `Alt/Opt` / `Cmd/Win`）、主键 `hidUsage`、可选 `repeatOnHold`（初始延迟 ~320 ms、连发间隔 ~85 ms，`Up`/`Cancel`/离页立即清理定时器）。
      - `key_hold`（按住保持）：按下发 `KeyDown`、松开/取消发 `KeyUp`；若为主修饰键（含自动主修饰键）同步维护 `heldModMask`；支持多键同时按住及离页 `releaseAllInputs()` 全释放。
      - `eraser_toggle`（软橡皮开关）：切换 `PenInputRouter.setSoftwareEraser(...)`。
      - `pen_secondary_hold`（笔右键/侧键按住）：通过 `PenInputRouter.setSoftwareBarrelSecondary(...)` 在按住期间置位 `PEN_FLAG_BARREL_SECONDARY`，松手/取消/离页立即复位。
    - **全部场景可重命名与显眼新增场景体验**：
      - **全部场景支持重命名（含 3 套内置方案）**：取消 `isBuiltIn` 对重命名的限制，用户可将「通用绘画」等内置方案直接改名为「Photoshop」「Krita」等并持久化；点击单方案恢复默认时还原该内置方案的名称与按键，点击「重置全部内置方案（保留自定义方案）」时仅重置 3 套内置方案的名称与按键，完整保留用户自建的自定义方案。
      - **显眼「+ 新增场景」入口**：侧栏快速切换 Popover 与编辑器顶部方案栏均提供醒目的「+ 新增场景」入口（支持最多 `MAX_EXPRESS_KEY_PROFILES = 12` 套并实时显示计数）；在编辑器中可清晰选择「空白场景」（1 个起始按键，从零自定义）或「基于当前方案复制」，创建后自动切换至新场景并立即展开并聚焦重命名输入框，方便第一时间命名（如 `Blender`、`CSP`）。
      - **交互与编辑器**：侧栏底部提供「编辑模式」（开启后轻点侧栏任意按键直接编辑该键）与设置按钮；居中深色编辑弹窗提供槽位列表与分组可视化按键选择面板（常用与导航、常用符号、A–Z、0–9、F1–F12 及按住模式修饰键，点选即绑定），分段选择器支持弹簧切换动画并实时预览当前主机快捷键标签；全方案统一固定按键高度（`52 vp/dp`）、顶部起排，超出可视高度自动平滑滚动。
    - **本地持久化（`Index.ets` `PersistentStorage`）**：持久化当前方案（含内置方案自定义名称）与全部自定义配置 JSON（`deskMateTabletExpressKeysConfig`，含 `schemaVersion = 1` 与严格反序列化容错校验），以及数位板 UI 偏好（`deskMateTabletForceProportions`、`deskMateTabletExpressKeysOnRight`、`deskMateTabletExpressKeysCollapsed`）。

- **N-API 桥接（`entry/src/main/cpp/device_engine.{hpp,cpp}`）**：
  - 新增 `sendPenInput(phase, flags, x, y, pressure, tiltX, tiltY, twist, timestampUs)` 零拷贝直通 `DeviceSession::send_pen_input()`；
  - `EngineSnapshot` JSON 新增 `hostSupportsStylusPen: boolean`、`tabletTargetWidth: number`、`tabletTargetHeight: number`，驱动 ArkTS 响应式更新。

---

## 6. 二期演进路线（一期之后）

1. **Android 客户端对齐（`apps/android-client/`）**：✅ **已落地**
   - 在视频层与 `DrawingTabletView.java` 中通过 `onTouchEvent` / `onGenericMotionEvent` 采集 `TOOL_TYPE_STYLUS` / `TOOL_TYPE_ERASER`、`AXIS_PRESSURE`、`AXIS_TILT` + `AXIS_ORIENTATION` 与 `BUTTON_STYLUS_PRIMARY`；
   - 按三角公式换算倾角：
     $$\text{tilt}_x = \text{atan2}(\sin(\text{tilt}) \cdot \sin(\text{orientation}),\ \cos(\text{tilt})),\quad \text{tilt}_y = \text{atan2}(-\sin(\text{tilt}) \cdot \cos(\text{orientation}),\ \cos(\text{tilt}))$$
   - 已同步补齐 Android 端 `DrawingTablet` 首页入口与 ExpressKeys 快捷栏（以及 Android 无视频流模式下的 8 ms 保活）。
2. **压感曲线自定义与实时试笔预览（PR-1）**：✅ **已落地（纯客户端、零协议/主机改动）**
   - 鸿蒙（`PressureCurve.ets`、`PressureCurveModal.ets`）与 Android（`PressureCurve.java`、`PressureCurveModal.java`）1:1 对齐实现 `轻柔 / 线性（默认）/ 偏硬 / 自定义` 四档双控制点三次贝塞尔压感曲线（`x1, x2 ∈ [0.05, 0.95]`、`y1, y2 ∈ [0.0, 1.0]`，257 点 LUT 线性插值实现 O(1) 零分配评估，`schemaVersion = 1` 严格 JSON 容错持久化）；
   - 双端 `PenInputRouter` 在向主机发送 `Down / Move` 阶段 `PenInputEvent` 前应用曲线重映射（同时作用于数位屏直画与纯数位板模式，悬停/抬笔/取消保持 `pressure = 0`）；
   - 提供纯数位板模式顶栏「压感」入口与全局「设置 → 键鼠与触控 → 数位笔与手写笔 → 压感曲线」双入口弹窗：可 1:1 跟手拖拽 `P1/P2` 控制点与一键「恢复线性」，右侧（窄屏下方）配备严格隔离的**旁路实时试笔预览区**（仅本地绘制压感变粗细笔迹，用等宽数字实时展示「原始 → 映射」并在曲线上同步跳动工作点，绝不向主机发送 `PenInputEvent`）。
3. **笔手并行双指画布手势与防误触门控（PR-2）**：✅ **已落地（零新协议字段 / 零破坏性改动）**
   - **纯逻辑状态机（鸿蒙 + Android 1:1 对齐）**：新增 `CanvasGestureRecognizer.ets` 与纯 Java 17 `CanvasGestureRecognizer.java`（含 `CanvasGestureRecognizerTest.java`），支持：
     - **双指轻点撤销**：两指间隔 `≤ 140 ms` 内先后落下、位移 `< 14 vp/dp` 且总时长 `≤ 280 ms` 内全抬起 → 直接复用 `InputKind::Key` 发送撤销（macOS `⌘Z` / Windows `Ctrl+Z`）；
     - **三指轻点重做**：三指小位移 `≤ 320 ms` 内全抬起 → 发送重做（macOS `⇧⌘Z` / Windows `Ctrl+Y`）；
     - **双指缩放与平移**：双指移动超过 `14 vp/dp` 阈值（或捏合跨度变化 `≥ 14 vp/dp`）后，在纯数位板模式实时流式转发归一化双指 `kInputFlagTrackpadSurface` 帧并在结束/取消/切页/弹窗打开时补发 `TouchUp / TouchCancel`；在扩展/镜像屏平滑进入现有多指触控平移缩放通路，绝不误发撤销；
     - **单指丢弃与笔优先掌压屏蔽**：纯数位板单指触控始终丢弃；笔落笔（`tipDown`）期间强制中止一切手指动作并阻断新手势；自动过滤大面积/边缘/静止驻留掌压触点并跨抬笔持久化锁定 `ignoredPalmIds` 直至对应触点明确离屏（`up/cancel` 或从活跃列表中消失），抬笔后 `450 ms`（悬停 `penInRange` 持续刷新）屏蔽单指误触并放行清晰 2/3 指绘画手势。
   - **办公防误触 10 秒笔激活门控与 HUD 一键「仅笔防误触」**：持久化「画布双指手势」主开关（`deskMateCanvasGesturesEnabled`，默认开启）、「扩展/镜像屏手势激活方式」（`deskMateCanvasGestureActivation`，默认「用笔后 10 秒内自动激活」，可选「始终启用」）与「仅笔防误触」开关（`deskMatePenOnlyMode`，默认关闭，与全屏 HUD 展开栏快捷开关双向同步）；开启「仅笔防误触」后画面内 100% 屏蔽单指触控、仅响应手写笔直画 + 双指画布手势 + 双/三指撤销重做，且不受 10 秒超时限制，收起态 HUD 胶囊附带微弱笔形徽标；当主机宣告 `kInputCapCanvasNativeTouch (0x0100)` 时，激活期发出的双指缩放/平移/旋转帧附加 `kInputFlagCanvasTouch (0x0020)`（旧版主机省略该标志保持向后兼容）。
   - **双桌面主控端最小路由适配**：
     - `macOS Host`（`InputInjector.swift`、`TrackpadKeyboardInjector.swift`、`AppControllerBridge/Capture.swift`）与 `Windows Host`（`input_injector.cpp`、`trackpad_engine.cpp`、`host_controller_usb.cpp`）在 `WorkMode::DrawingTablet` 下开启触控板右键轻点与系统切桌手势屏蔽（`suppressTapAndSystemGestures` / `set_suppress_taps(true)`），允许笔悬停与双指平滑滚动并行，并在落笔触屏瞬间平滑收敛滚轮惯性而不误松用户正在按住的 ExpressKeys 修饰键（如 `Space` 抓手）。
4. **桌面端笔触互斥与画布手势重构（PR-3）**：✅ **已落地（`apps/windows-host/`、`apps/macos-host/`）**
   - **能力位宣告**：`Windows Host`（`aoa_links.cpp`）与 `macOS Host`（`BridgeInternal.hpp`、`AppControllerBridge.swift`）统一宣告 `kInputCapCanvasNativeTouch (0x0100)`，与移动端自动协商对接；
   - **450 ms 笔触互斥保护**：双端注入器精确维护笔活跃态（`HoverEnter / HoverMove / Down / Move` 置为活跃）与 `Up / HoverExit / Cancel` 结束时间戳，在笔活跃及抬笔/离屏后 `450 ms` 保护期内丢弃单指触控并安全释放残留左键按下态，同时正常放行 `kInputFlagCanvasTouch`、`kInputFlagTrackpadSurface` 多指手势与键盘/ExpressKeys 快捷键；
   - **Windows 原生 `PT_TOUCH` 直通与平滑降级**：收到 `kInputFlagCanvasTouch (0x0020)` 多指帧时，无论当前触控模式为何均优先直通 `Win32TouchInputSink::send_native_touch`（`PT_TOUCH` / `InjectTouchInput`，在 Per-Monitor V2 DPI 上下文下与 `PT_PEN` 共享目标显示器 bounds）；若不可用或注入失败（如 UIPI 拦截），自动平滑降级为以双指中心点为锚点的连续 `Ctrl + Wheel` 缩放与平滑平移，并在 `TouchUp / TouchCancel`、切模式、落笔或 `reset()` 时归零全部触点；
   - **macOS 原生平滑缩放**：收到 `kInputFlagCanvasTouch` 双指帧时映射为锚定目标屏双指中心的原生 `CGEvent` / `NSEventType.magnify`（`began → changed → ended`）与连续像素级滚动，在 `TouchUp / TouchCancel`、落笔、切模式或 `reset()` 时成对发送结束事件并清空状态。

---

## 7. 分阶段实施计划与代码落点

| 阶段 | 核心交付内容 | 主要涉及文件 |
| :--- | :--- | :--- |
| **Stage 1：共享协议与核心状态机** | 新增 `kInputCapStylusPen (0x0040)`、`WorkMode::DrawingTablet (4)`、`ControlOpcode::TabletTargetInfo (0x0E)`、`PenInputEvent (32B)` 编解码与校验、`HostSession`/`DeviceSession` 状态机与 8 ms 保活、契约测试与 Golden 向量 | `core/include/deskmate/protocol.hpp`<br>`core/include/deskmate/session.hpp`<br>`core/src/protocol.cpp`<br>`core/src/host_session.cpp`<br>`core/src/device_session.cpp`<br>`core/tests/protocol_tests.cpp`<br>`core/tests/session_tests.cpp`<br>`testdata/golden/manifest.txt` |
| **Stage 2：macOS 主控端** | 声明 `kInputCapStylusPen`、桥接 `DMPenInputEvent` 与 `TabletTargetInfo`、`LiveTouchInputSink` `CGEvent` proximity + tabletPoint 压感/倾角注入、`TouchInputEngine` 笔高优旁路、`DrawingTablet` 销毁虚拟屏与目标物理屏下拉选择器、Swift 单测 | `apps/macos-host/Sources/Bridge*.{hpp,cpp}`<br>`apps/macos-host/Sources/InputInjector.swift`<br>`apps/macos-host/Sources/DeviceChannel.swift`<br>`apps/macos-host/Sources/AppController*.swift`<br>`apps/macos-host/Sources/HostWindow*.swift`<br>`apps/macos-host/Tests/` |
| **Stage 3：Windows 主控端** | 声明 `kInputCapStylusPen`、`CreateSyntheticPointerDevice(PT_PEN)` + `InjectSyntheticPointerInput` 注入器、`InputInjector::inject_pen()` 高优旁路、`DrawingTablet` 销毁 Parsec 虚拟屏与目标物理屏选择、UI 提示条与单测 | `apps/windows-host/include/deskmate/windows/input_injector.hpp`<br>`apps/windows-host/src/input_injector.cpp`<br>`apps/windows-host/src/host_controller*.cpp`<br>`apps/windows-host/src/studio_ui_*.cpp`<br>`apps/windows-host/tests/` |
| **Stage 4：HarmonyOS NEXT 客户端** | N-API `sendPenInput` 与 `TabletTargetInfo` 暴露、`PenInputRouter.ets` 笔采集/150 ms 防误触/软橡皮与笔侧键、`HomeView` 2×2 卡片与手机隐藏、`DrawingTabletView.ets` 深色画布 + 等比边框 + 可自定义多方案 ExpressKeys（`TabletExpressKeys.ets`、`ExpressKeysEditorModal.ets`）与 `PersistentStorage` 持久化 | `apps/harmonyos-client/entry/src/main/cpp/device_engine.{hpp,cpp}`<br>`apps/harmonyos-client/entry/src/main/cpp/napi_init.cpp`<br>`apps/harmonyos-client/entry/src/main/ets/deskmate/UiModels.ets`<br>`apps/harmonyos-client/entry/src/main/ets/deskmate/PenInputRouter.ets`<br>`apps/harmonyos-client/entry/src/main/ets/deskmate/TabletExpressKeys.ets`<br>`apps/harmonyos-client/entry/src/main/ets/components/DrawingTabletView.ets`<br>`apps/harmonyos-client/entry/src/main/ets/components/ExpressKeysEditorModal.ets`<br>`apps/harmonyos-client/entry/src/main/ets/components/HomeView.ets`<br>`apps/harmonyos-client/entry/src/main/ets/pages/Index.ets` |
| **Stage 5：真机联调与文档同步** | MatePad Pro 12.2 + M-Pencil 跨双桌面端真机全链路验收；更新协议文档、架构文档与中英文 README（按项目约定，不提前修改 `CHANGELOG.md`） | `docs/protocol.md`<br>`docs/architecture.md`<br>`README.md`<br>`README.en.md` |

---

## 8. 测试与真机验收清单

### 自动化单测与契约测试
- `make test`：覆盖 `PenInputEvent` 32B 编解码（合法值、NaN/Inf、压感/倾角越界、未知 phase、保留位非零）、`TabletTargetInfo (0x0E)`、`WorkMode::DrawingTablet` 切换及无物理屏拒绝、旧端未置位 `kInputCapStylusPen` 兼容。
- `make -C apps/macos-host test`：覆盖 `TouchInputEngine` 笔输入旁路虚拟妙控板、proximity 成对进入/离开、橡皮擦切换重发 proximity、异常断连/reset 自动抬笔与离开 proximity。
- Windows 远端构建测试：覆盖 `InputInjector::inject_pen()` 状态机转换（`HoverEnter → Down → Move → Up → HoverExit`、异常 `Cancel`）、压力 `0..1024` 与倾角 `-90..90` 映射边界。

### 核心真机验收矩阵（HUAWEI MatePad Pro 12.2 + M-Pencil）
1. **macOS 数位屏 & 数位板实测**（Apple 无边记 / Krita / Photoshop）：
   - 悬停光标在笔尖悬空时流畅跟手；落笔后线条粗细/不透明度随压感线性变化；倾斜笔杆时铅笔/炭笔刷倾角生效。
   - 在扩展副屏开启「虚拟妙控板」模式时，直接拿笔落屏仍精准绝对定位绘画，且手掌贴屏无误触跳点。
2. **Windows 数位屏 & 数位板实测**（OneNote / Krita Windows Ink 模式 / Photoshop）：
   - 压感、倾角、悬停、橡皮擦均可正常识别，无起笔粘滞或抬笔拖尾。
3. **纯数位板模式生命周期与映射**：
   - 从「扩展副屏」切入「数位板模式」后，电脑虚拟屏立即销毁、窗口回归主屏，平板出现深色画布与准确比例的淡边框；在画布上沿等比边框画正圆，电脑屏幕输出正圆无拉伸。
   - 多屏主机切换目标物理显示器后，平板感应区边框比例即时更新、坐标落入新选显示器。
   - ExpressKeys 快捷键栏（撤销/重做/空格抓手/画笔大小/修饰键）在 macOS 与 Windows 上均正常触发，左/右手切换与折叠流畅；切回「扩展副屏」后虚拟屏自动重建恢复画面。
