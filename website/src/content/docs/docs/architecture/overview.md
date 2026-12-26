---
title: 四端架构与线缆协议
description: DeskMate 四端工程架构、共享 C++20 core/ 与 USB AOA 线缆协议概览。
---

DeskMate 把**传输与平台无关的协议核心（`core/`）**与**四端原生适配层**彻底分离：共享核心只依赖标准 C++20，通过 `ByteIo`、`MonotonicClock`、`HostBoundary` 与 `DeviceBoundary` 四组抽象接口接入平台代码，并以此作为唯一确定性契约测试接缝。

```text
macOS Host (apps/macos-host)             HarmonyOS Client (apps/harmonyos-client)
├─ SwiftUI Studio UI & 应用菜单                 ├─ ArkTS 自适应 UI（平板 / 手机竖转横）
├─ DisplaySession / CGVirtualDisplay           ├─ UsbManager (USBAccessoryHandle 所有权)
├─ ScreenCaptureKit + VideoToolbox             ├─ XComponent 原生多点触控采集
├─ InputInjector（四模式触控状态机）            ├─ N-API + DeviceEngine (AVCodec HW 解码)
└─ Bridge.cpp（libusb 多链路 AOA 中心）         └─ FdByteIo（POLLIN 门控读写）
                 │                                              │
                 └────────── 共享 C++20 核心 (core/) ───────────┘
                     32B 显式小端头部 · HostSession / DeviceSession
                     优先级调度器 · GOP / IDR 恢复门控 · 四时间戳校时
```

## 核心设计原则

1. **直连传输、无需云端中转**：支持 USB 有线直连（AOA / IP-over-USB）与私有局域网连接。画面、触控、音频及剪贴板数据在已连接设备之间直接传输，无需云端中转。
2. **零第三方依赖的跨端接缝**：`core/` 只依赖标准 C++20。
3. **按需低延迟双向音频**：系统音频下行（`MessageType::Audio 0x02`，48 kHz 立体声 S16LE PCM，10 ms 切片）不申请麦克风权限，断开 / 休眠 / 退出时自动恢复本机扬声器；可选的虚拟麦克风上行（`0x19 MicControl` + `kAudioFlagUplinkMic`）仅在用户主动开启时按需申请普通麦克风权限，不做后台录音。
4. **独立扩展桌面，不做静默主屏回退**：扩展副屏模式下 Host 端绝不将主屏静默冒充为扩展屏输出，也不销毁非自身创建的外部显示器。

## 共享核心（`core/`）

| 模块 | 职责与已实现行为 |
| --- | --- |
| **线缆编解码**（`protocol.hpp/.cpp`） | 显式小端 32 字节协议头（魔数 `DM` / `0x44 0x4D`、`version=1`、`session_nonce`、`video_stream_id`、`seq`、`timestamp_us`）；单包上限 64 KiB；控制 / 输入 / 校时消息禁止分片且载荷上限 4096 B；输入载荷包含 28 字节触点/键鼠（含 `kInputFlagTrackpadSurface`、`kInputFlagCanvasTouch`、`Header.timestamp_us`）与 32 字节 `PenInputEvent` |
| **流式拆包与重组**（`message_stream`） | 支持任意切片与粘包；视频最多 64 分片（最大 4 MiB / 帧），检测乱序、重复与不连续；在任何大内存分配前完成头部合法性与长度校验 |
| **会话状态机**（`session`） | `CLIENT_HELLO → STREAM_PREPARE → STREAM_READY → STREAM_COMMIT → STREAM_COMMITTED → 首个匹配 IDR`；`STREAM_PREPARE` 支持 `kClientConfigFlagExtendedPrepare (0x0100)` 向后兼容扩展 4 字节 `HostCapabilities` 尾部（含 `kInputCapCanvasNativeTouch`、`kInputCapColorProfile`、`kInputCapMicUplink`、`kInputCapHdr10`）；支持 `SetWorkMode (0x0C)` 热切换、`SetColorProfile (0x1A)` 色彩与 10-bit/HDR10 动态范围配置（协商 `PixelFormat::P010` 与自动回退 `Nv12`）、`MicControl (0x19)` 麦克风控制、`Pause/PauseAck`、`Resume`、两阶段运行中重配、1 秒心跳与 3 秒失联检测、锁屏 / 睡眠 / 权限撤销独立降级状态，以及 `0x05` 四时间戳 RTT / 漂移估算 |
| **优先级发送与恢复**（`scheduler` / `recovery`） | 控制、输入与校时消息在视频分片边界优先发送；拥塞（待发字节超限或未发帧年龄超限）时仅在完整 GOP 边界丢弃尚未开始发送的旧帧并请求新 IDR；接收端 `DeviceRecoveryGate` 维护 `recovery_id` 与 150 ms 重试去抖，旧代际 P 帧不进入解码器，故障期间冻结并保留 **Last Good Frame** |

## macOS Host 端

- **多设备 USB-C AOA 中心（`Bridge.cpp`）**：后台 `discovery_main` 持续扫描多个 USB 端口上的 HDC（`12d1:5000`）与 AOA（`18d1:2d00..2d05`）设备，利用 `serial` 与 USB 物理端口路径（`port_path`）联合缓存设备身份；AOA `SEND_STRING(52)` 握手透传确定性主机 `serialNumber`（`dm:v1:macos:<hash16>`）与真实电脑名 `description`（`DeskMate · <主机名>`）。
- **独立全双工链路（`DeviceLink`）**：每台设备拥有独立的 `libusb_device_handle`、独立 `rx_loop()` 读线程（QOS `USER_INTERACTIVE`）与 `link_worker` 发送泵线程、独立 `HostSession` 与视频 / 输入队列。
- **关键驱动兼容策略**：
  - 视频分片载荷上限固定为 **12 KiB**（含 32 B 头部低于 HarmonyOS 配件驱动 16 KiB 读缓冲上限，避免截断丢包）；
  - 首次 AOA 握手阶段超时放宽至 **20 秒**，为设备端弹出「允许访问 USB 配件」系统提示留出操作窗口；握手超时时在原链路重建 `HostSession`，不释放并重 claim 接口（避免 `LIBUSB_ERROR_BUSY`）；
  - `UsbByteIo::write()` 在 `LIBUSB_ERROR_TIMEOUT` 时依据 `transferred` 实际进度推进发送偏移，仅重试未发完的后缀；
  - 退出与断开仅执行 `libusb_release_interface` + `libusb_close`。
- **采集、硬编与菜单栏常驻**：按 `displayID` 隔离 `ScreenCaptureKit` 回调队列，关闭音频捕获，经 `VideoToolbox`（`HEVC Main10` / `H.264`、RealTime、禁止 B 帧、按需强制 IDR 拼装 VPS/SPS/PPS）输出 Annex-B 码流（支持 `DMVirtualDisplay` EDR 安全探针与 P010 `IdleFramePacer`）；关闭主窗口后自动退出程序坞常驻顶部菜单栏，锁屏亮屏期间保持实时推流方便单屏平板唤醒解锁。

## Windows Host 端

- **AOA 主机身份透传**：基于系统 `MachineGuid` 与电脑名透传确定性 `serialNumber`（`dm:v1:windows:<hash16>`）与 `description`。
- **虚拟扩展屏（`VirtualDisplayManager`）**：Parsec VDD IOCTL（含 100 ms keep-alive）与 MttVDD 命名管道；以 `is_virtual` 作为安全边界，禁止对物理显示器调用 `ChangeDisplaySettingsExW` 与 DPI 修改。
- **采集与编码**：DXGI Desktop Duplication（`IDXGIOutput5::DuplicateOutput1`）+ D3D11 着色器（8-bit NV12 与 `scRGB/PQ → P010` GPU 着色器）+ GDI 静态回退（含光标绘制）；Media Foundation 硬件 HEVC Main10 / H.264，自动识别 MttVDD HDR 并在默认 Parsec VDD 下走 10-bit SDR。
- **键鼠与多屏触控**：`TrackpadEngine`（120×72 mm 物理映射、One-Euro 滤波、分段 S 曲线、120 Hz 惯性滚动）、HID Set-1 ScanCode / Consumer VK 注入、触屏游戏模式（`GameTouch`）及 `CreateSyntheticPointerDevice(PT_TOUCH)` 多屏原生触控。

## HarmonyOS 客户端

- **所有权边界**：ArkTS 层持有 `usbManager.USBAccessoryHandle` 并负责权限弹窗（`requestAccessoryRight`）、打开配件获取 `fd` 及最终 `closeAccessory()`；C++ N-API 层（`FdByteIo`）仅借用 `fd` 读写。
- **`POLLIN` 阻塞读修复**：实测 HarmonyOS 配件字符设备在无数据时 `read()` 会忽略 `O_NONBLOCK` 直接阻塞在内核，因此 `FdByteIo` 严格通过 `poll()` 检查 `POLLIN` 后才执行单次非阻塞读；停止阶段采用 `eventfd` 唤醒并等待线程退出。
- **零拷贝直出**：`OH_VideoDecoder`（`AVCodec`）Surface 模式直接解码并渲染到 `XComponent` 绑定的 `OHNativeWindow`，不做 CPU 像素回读。
- **非回调线程控制**：`Flush`、`Reset`、`Stop`、`Destroy` 均从单一非回调控制线程串行调用；`Push()` 入队后立即触发 `PumpFrames()`，解决启动瞬间输入 buffer 池未调度导致的黑屏死锁。
- **Surface 租约保活**：对 `OH_NativeWindow_NativeObjectReference/Unreference` 实行串行代际管理，页面切换期间保留已建好的解码 Surface。

## Android 客户端

- **fd 借用 + `POLLIN` 门控**：`accessory_io.cpp` 以 `POLLHUP` 唤醒阻塞读，Java 独占 `ParcelFileDescriptor`。
- **解码**：`AMediaCodec` 双线程低延迟解码 → `SurfaceView`；`ANativeWindow_fromSurface` 的引用由 `ClientEngine` 在 worker 线程接管。
- **触控**：按整个 `MotionEvent` 快照转发，`TouchTracker` 通过快照差分生成 down / move / up，最多 10 个触点。

## 仓库结构

```text
desk-mate/
├── core/                      # 跨平台 C++20 核心库：线缆协议、Session 状态机、发送调度器与单元测试
├── apps/
│   ├── common/                # 跨端共用适配层（AOA ID、Session 配置、12 KiB 策略、Annex-B）
│   ├── macos-host/            # macOS 主控端（SwiftUI、ScreenCaptureKit、VideoToolbox、CGVirtualDisplay、libusb）
│   ├── windows-host/          # Windows 主控端（Direct2D、Parsec VDD、DXGI、Media Foundation、WinUSB、SendInput）
│   ├── harmonyos-client/      # HarmonyOS NEXT 客户端（ArkTS + C++ N-API AOA 通信与 AVCodec 硬解）
│   └── android-client/        # Android 客户端（UsbManager 配件 fd、MediaCodec Surface、MotionEvent 触控）
├── docs/                      # 架构、协议、UI 设计、验证记录与 ADR
├── shared/icons/              # Quiet Glyph 四端统一图标源（24×24 · 1.5px 圆头描边 · currentColor）
├── testdata/golden/           # 独立生成的二进制协议 Golden 测试向量
├── probes/                    # Gate 0–4A 硬件验证探针与原始记录
└── website/                   # 官方中文宣传站与在线文档门户（Astro + Starlight）
```

## 自动化测试

```bash
# 1. 共享 C++20 核心测试（协议编解码、Session 状态机、调度器）
make test

# 2. 跨平台通用层、Windows 契约测试与 Android fd I/O 测试
bash apps/common/tests/run_platform_tests.sh

# 3. macOS Host 打包契约与多设备 USB 桥接单元测试
make -C apps/macos-host test

# 4. Android 配件 fd 契约测试
bash apps/common/tests/run_android_io_test.sh
```

## 相关文档

- 详细线缆格式与 Session API：[docs/protocol.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/protocol.md)
- 领域术语表：[GLOSSARY.md](https://github.com/SupremacySakura/desk-mate/blob/main/GLOSSARY.md)
- 架构决策记录：[docs/adr/](https://github.com/SupremacySakura/desk-mate/tree/main/docs/adr)
