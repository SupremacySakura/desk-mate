# DeskMate 工程架构与平台设计决策

本文档整理并归档了 DeskMate 已在代码库中落地的架构决策、核心协议边界、macOS / HarmonyOS 双端实现设计及已确认的平台 API 约束。更底层的 32 字节线缆格式与 Session API 细节见 [protocol.md](./protocol.md)，领域术语见 [GLOSSARY.md](../GLOSSARY.md)，早期演进决策记录见 [adr/](./adr/)。

---

## 1. 总体架构

DeskMate 将**四端共享协议、会话、传输与移动运行时核心**统一收敛在 Rust 工作区（`rust/crates/`，零外部 crate 依赖），配合**桌面共享纯逻辑核心（`desktop-core/`，Rust C-ABI `staticlib`）**与各端薄原生适配层（语言边界演进详见 [adr/0010-desktop-rust-cpp-boundary.md](./adr/0010-desktop-rust-cpp-boundary.md) 与 [adr/0012-unified-rust-core-and-mobile-migration.md](./adr/0012-unified-rust-core-and-mobile-migration.md)）：

```text
macOS Host (apps/macos-host)             HarmonyOS Client (apps/harmonyos-client)
├─ Rust / GPUI Studio + 原生托盘                 ├─ ArkTS 自适应 UI（平板 / 手机竖转横）
├─ DisplaySession / CGVirtualDisplay           ├─ UsbManager (USBAccessoryHandle 所有权)
├─ ScreenCaptureKit + VideoToolbox             ├─ XComponent 原生多点触控采集
├─ InputInjector（四模式触控状态机）            ├─ N-API + DeviceEngine (AVCodec HW 解码)
├─ UsbNetHelper-rs（Rust 特权 RNDIS 守护）      └─ FdByteIo（POLLIN 门控读写）
└─ Bridge.cpp（libusb 多链路 AOA 中心）
                 │                                              │
                 ├── 桌面共享纯逻辑 (desktop-core/, Rust) ── Windows Host (apps/windows-host)
                 │   C-ABI 静态库（零外部 crate 依赖）：
                 │   snapback · topology · trackpad · gestures
                 │   v2.5.0: capability · input_focus · readiness · recovery
                 │           transport · input_share_routing · perf_policy
                 │           multi_device_scheduler
                 │                                              │
                 └── Rust 共享核心 (deskmate-protocol / transport) ┘
                     32B 显式小端头部 · HostSession / DeviceSession
                     优先级调度器 · GOP / IDR 恢复门控 · 四时间戳校时
```

macOS 和 Windows 共用 `desktop/` 的 GPUI 主窗口和悬浮性能面板。Windows 通过 C ABI 连接 `apps/windows-host/` 的 C++ 主控后端，并在后台窗口处理剪贴板、USB 插拔、显示器变更、锁屏和电源通知。

局域网与 IP-over-USB 视频由两端共用的 `LanClientSession` 与 `LanUdpVideoSender` 处理（支持 UDP v2 多块小矩阵 FEC、默认 `1260 B` Wi-Fi 友好分片 / Tailscale `1120 B` 分片载荷、Auto FEC 对 `k >= 2` P 帧保底 2 校验片、`kDefaultLanReorderGraceUs = 12 ms` 乱序重组宽限窗、`kMaxInFlightLanVideoFrames = 8` 并发槽位、25–35 ms 帧过期窗口与微突发平滑 Pacing），音频在双方协商 `kLanVideoConfigFlagUdpAudio (0x08)` 后经独立 **`'DA'` UDP 音频通道（含 1 帧前向冗余与 12 ms 乱序去重恢复）** 传输（未支持或 TCP 回退时自动走加密 TCP `MessageType::Audio`）。公共传输层（`deskmate-transport`）在 macOS 上结合 IOKit USB 网卡识别探测活跃的 **IP-over-USB**（`CDC-NCM` / `RNDIS` / `ECM` / USB Ethernet）接口并纳入广播发现，macOS 发现层自动跳过 USB 共享网络设备的 AOA 劫持，并内置零外部依赖 **Rust** 用户态 RNDIS 后台守护进程 **`DeskMateUsbNetHelper`**（`apps/macos-host/UsbNetHelper-rs/`，已替代原 C++ `apps/macos-host/UsbNetHelper/`，保持完全一致的 `control.sock` JSON IPC 与行为：以 `dev.deskmate.usbnet` LaunchDaemon 运行，经 `feth` 配对接口与 `/dev/bpf*` 桥接以太网帧，默认 `direct_only` 内置轻量 DHCPv4 客户端仅配置子网 IP 并发送 ARP 且不覆盖默认网关/DNS，可选 `share_internet` 交由系统 `ipconfig set fethN DHCP`，通过受 `getpeereid` 保护的 Unix Domain Socket `control.sock` 与 GUI 通信并在检测到 `tetherkit` 时自动避让），仲裁优先级为 **`IP-over-USB（最高 120 Mbps）> USB AOA > Wi-Fi LAN`**；UDP 视频套接字默认配置 QoS 标记（macOS `SO_NET_SERVICE_TYPE = NET_SERVICE_TYPE_VI` + 跨平台 `IP_TOS` DSCP `CS4 = 0x80`）。macOS `link_worker` 对 LAN TCP 链路采用自管道 + socket fd 事件驱动 `poll()` 唤醒，消除 2–5 ms 轮询延迟。桌面端将 [UDP 反馈](./lan-protocol-v2.md)（`jitter > 25 ms`、`×0.85` 温和降档、4 窗口约 1 秒恢复）与用户最高码率一起用于调整编码目标，保持协商分辨率不变。
首帧与切流关键帧由 `HostSession` 通过加密 TCP 调度；运行期恢复 IDR 在 UDP 健康且绑定时优先经纯 UDP+FEC 发出并通过 `acknowledge_external_recovery_idr()` 确认（仅在 UDP 异常或发送失败时回退 TCP）。`HostSession` 在 `Reconfiguring`、`Paused` 或收到已退役 `video_stream_id` 的滞后 `RequestIdr` 时静默忽略，避免色彩/模式切换误断连。

macOS 和 Windows 的 USB 与局域网连接分别建立会话。桌面端收到 ClientHello 后更新该链路的客户端平台，再重新仲裁设备归属。仲裁沿用已有的设备身份、配对关联与明确名称匹配规则。分辨率与刷新率列表仅用于会话能力协商，不能用来判定两条链路属于同一台设备。

GPUI 使用单个后台写入线程持久化 `config-v2.json`。待写配置合并成最近的快照，原子替换成功后才更新已保存状态。写入失败会重试，应用退出时会提交当前快照并等待写入结束。桌面应用退出时会同步清理嵌入式后端，自更新成功启动替换进程后复用同一退出路径。

### 核心设计原则

1. **有线直连优先**：基于 USB-C AOA（Android Open Accessory）全双工 Bulk 传输，不依赖 Wi-Fi 或云端中继。
2. **零第三方依赖的跨端接缝**：`deskmate-protocol` 只依赖 Rust `std`，通过 `ByteIo`、`MonotonicClock` 等抽象接口接入各平台 I/O 与时钟；桌面 C++ 桥通过 `deskmate-cabi` C ABI 与零逻辑 C++20 facade 调用，移动端经 `MobileSessionRuntime` 或纯 Rust JNI/N-API C ABI 接入。
3. **按需超低延迟双向有线/局域网音频**：将 macOS（Core Audio Process Tap 低延迟 `BufferFrameSize`、单 tap 禁用漂移补偿并异步解耦 Touch Bar FFT）与 Windows（WASAPI `EVENTCALLBACK` + `IAudioClient3` 低引擎周期、20 ms 缓冲并异步解耦频谱线程）系统音频按 **5 ms（240 帧 / 960 B）** 切片（48 kHz 立体声 S16LE PCM）路由至 HarmonyOS（`OHAudio`，`USAGE_GAME`、`240f` 回调、`FAST` 路径检查）与 Android（`AAudio`，`EXCLUSIVE` 优先回退 `SHARED`、`USAGE_GAME`、`2× framesPerBurst`）播放；双桌面 Host 执行 **audio-before-video** 发送刷写，并修复 `EncryptedByteIo::has_pending_tx()` 消除额外 5 ms 停顿；局域网在协商 `kLanVideoConfigFlagUdpAudio (0x08)` 后经独立 **`'DA'` UDP 音频通道（含 1 帧前向冗余）** 传输；双移动端执行 **audio-before-video** 排空并经 **`AudioPcmRingBuffer` 自适应抖动缓冲**（USB 12 ms / LAN 18 ms 基线、`±1.0%` PI 微重采样、2.5 ms 交叉淡变积压裁剪、无爆音欠载淡出），且诊断页展示只读音频延迟遥测。该下行链路不申请麦克风权限且在断开/休眠/退出时自动恢复本机扬声器；同时支持全模式按需开启纯 USB 虚拟麦克风上行（`0x19 MicControl` + `kAudioFlagUplinkMic`，48 kHz 单声道 S16LE PCM），移动端仅在用户主动开启时动态申请普通麦克风权限且不做后台录音。
4. **独立扩展桌面，不做静默主屏回退**：扩展副屏模式下 Host 端绝不将主屏静默冒充为扩展屏输出，也不销毁非自身创建的外部显示器。

---

## 2. Rust 共享核心（`rust/crates/`）

协议、会话与传输核心已全部迁移至 `rust/crates/`（`deskmate-protocol`、`deskmate-transport`、`deskmate-cabi`、`deskmate-mobile-core`、`deskmate-mobile-engine`、`deskmate-android-ffi`、`deskmate-ohos-ffi`），旧 C++ `core/` 与 `apps/common/` 已物理删除，双轨开关（`DESKMATE_RUST_WIRE_PROTOCOL` / `DESKMATE_OHOS_RUST` 等）已退役：

- **桌面 macOS / Windows**：通过 `deskmate-cabi` 静态库与 `rust/crates/deskmate-cabi/cpp/include/deskmate/` 下零逻辑 header-only C++20 facade 调用 Rust 实现；GPUI 主程序通过 Cargo 链接 `deskmate-cabi` 与 `desktop-core`。
- **Android**：生产 APK 仅打包 `libdeskmate_android_ffi.so`，由 `jni_bridge.rs` 纯 Rust JNI 直接驱动 `MobileSessionRuntime`。
- **HarmonyOS**：生产 `libdeskmate_device.so` 仅编译 `napi_init.cpp` 薄桥并链接 `libdeskmate_ohos_ffi.a`，通过 `dm_ohos_runtime_v1` / `dm_ohos_rt_*` 驱动 `MobileSessionRuntime`。

下表模块文件现对应 `deskmate-protocol/src/*.rs` 与 `deskmate-transport/src/*.rs`：

| 模块 | 职责与已实现行为 |
| --- | --- |
| **线缆编解码（`protocol.rs`）** | 显式小端 32 字节协议头（魔数 `DM` / `0x44 0x4D`、`version=1`、`session_nonce`、`video_stream_id`、`seq`、`timestamp_us`）；单包上限 64 KiB；控制/输入/校时消息禁止分片且载荷上限 4096 B；输入载荷为 28 字节触点/键鼠或 32 字节手写笔载荷，按 `kind` 区分（支持多指触点帧标志、独立触控板标志 `kInputFlagTrackpadSurface`、USB HID 键盘/Consumer flags 与 `Header.timestamp_us` 客户端单调时间戳透传）。 |
| **流式拆包与重组（`message_stream`）** | 支持任意切片与粘包；视频最多 `255` 分片（`kMaxVideoFragments = 255`，TCP 上限约 `16 MiB`/帧、USB 12 KiB 分片下有效上限约 `3,060 KiB`），检测乱序、重复与不连续；在任何大内存分配前完成头部合法性与长度校验。 |
| **FEC 与密码学加速（`lan_fec` / `lan_crypto`）** | GF(256) RS-FEC 采用 ARM NEON（`vqtbl1q_u8`）/ x86 SSSE3（`_mm_shuffle_epi8`）SIMD 查表与零分配 scratch 池；ChaCha20 采用 NEON/SSE2 4 块向量化加密，降低高刷大帧 CPU 开销。 |
| **会话状态机（`session`）** | `CLIENT_HELLO → STREAM_PREPARE → STREAM_READY → STREAM_COMMIT → STREAM_COMMITTED → 首个匹配 IDR`；`STREAM_PREPARE` 支持 `kClientConfigFlagExtendedPrepare (0x0100)` 向后兼容扩展 4 字节 `HostCapabilities` 尾部（含 `kInputCapCanvasNativeTouch = 0x0100`、`kInputCapColorProfile = 0x0200`、`kInputCapMicUplink = 0x0400`、`kInputCapHdr10 = 0x0800`）；支持 `SetWorkMode (0x0C)` 在不断连下热切换工作模式、`SetColorProfile (0x1A)` 切换 8-bit/Display P3 色彩配置及 `DynamicRangeMode`（`Sdr8Bit` / `Sdr10Bit` / `Hdr10Pq`，支持 `PixelFormat::P010` 协商与自动回退 `Nv12`）、`MicControl (0x19)` 协调双向音频静音/启停、`Pause/PauseAck`、`Resume`、两阶段运行中重配、1 秒心跳与 3 秒失联检测、锁屏/睡眠/权限撤销独立降级状态、以及 `0x05` 四时间戳 RTT/漂移估算。 |
| **优先级发送与恢复（`scheduler` / `recovery`）** | 控制、输入与校时消息在视频分片边界优先发送；拥塞（待发字节超限或未发帧年龄超限）时仅在完整 GOP 边界丢弃尚未开始发送的旧帧并请求新 IDR；接收端 `DeviceRecoveryGate` 维护 `recovery_id` 与 150 ms 重试去抖，旧代际 P 帧不进入解码器，故障期间冻结并保留 **Last Good Frame**。 |

### 2.1 `desktop-core/` 零外部依赖 Rust 模块清单

`desktop-core/`（C-ABI 静态库，零外部 crate 依赖）集中维护桌面双端共享的纯逻辑与策略引擎：

| 模块 | 职责 |
| --- | --- |
| `snapback` | 窗口回弹规划（`WindowSnapbackPlanner`） |
| `topology` | 多屏空间拓扑与锚点排布（`DisplayTopology`） |
| `trackpad` | 纯用户态触控板物理引擎（`TrackpadEngine`） |
| `gestures` | 多指手势路由（`MultiFingerGestureRouter`） |
| `capability`（v2.5.0） | 五态设备能力评估矩阵与协议能力位镜像（含 `kInputCapReadinessFeedback` / `kInputCapInputShare`） |
| `input_focus`（v2.5.0） | 单一输入焦点协调器（快捷键同步切换 / 边缘穿屏首次点击转移键盘 / 焦点拒绝与释放） |
| `readiness`（v2.5.0） | 11 阶段连接状态机与代际就绪证据跟踪（`DeviceReadinessTracker`、`ReadinessStage`） |
| `recovery`（v2.5.0） | 三级恢复升级模型与按 `(device_id, attempt_id, stage_key)` 有界重试预算（默认 `2` 次） |
| `transport`（v2.5.0） | 兼容链路排序与切换保护（高速有线 IP-over-USB > USB 直连 AOA > 无线局域网） |
| `input_share_routing`（v2.5.0） | 键鼠共享快捷键冲突检测、边缘穿屏边界与路由规则 |
| `perf_policy`（v2.5.0） | 单设备权威性能偏好、智能空闲补帧、弱网连续性、电量/热压力与本地场景调节 |
| `multi_device_scheduler`（v2.5.0） | 多设备手动优先级（自动/优先/后台）与控制/音频保底公平资源分配 |

### 2.2 `deskmate-transport/` 传输与平台通用纯逻辑组件

| Rust 模块 | 职责与能力边界 |
| --- | --- |
| `aoa.rs` / `aoa_hid.rs` | `aoa.hpp` 新增 AOA 2.0 HID 控制请求常量（`54/55/56/57`）与 `is_aoa_hid_protocol_supported()`；`aoa_hid.hpp` 提供 `AoaHidController`、`UsbControlTransport`、`AoaHidProbeSummary`，封装非破坏性 H0 探测（仅 `AOA_GET_PROTOCOL = 51`）、Boot Keyboard（8B）/ Relative Mouse+Wheel（5B）报告、分片描述符上传、原子回滚与幂等注销。 |
| `input_share.rs` | 键鼠共享（模式 5）宿主引擎 `InputShareEngine`：入口门禁（`InputShareEntryConfig::combination_verified` 默认 `false`）、独立授权决策、强身份校验、控制通道租约看门狗、本地优先急停（不等待对端 ACK）、切入前按住键抑制、系统保留快捷键屏蔽、macOS 6 项编辑键转换与零键入内容 `DiagnosticSnapshot`。 |
| `performance_diagnostics.rs`（`StagedPerformanceSnapshot`） | 新增 `StagedPerformanceSnapshot` 与有界单调 `FrameIntervalWindow`：用 `std::optional` 严格区分未采集与实测 `0`，独立记录采集新帧/空闲重复帧/编码/发送/接收/解码输出/渲染提交/系统呈现 FPS、活跃与静止分离的最近秩 P95/P99、码率分解与丢包分子分母；`staged_presentation_label()` 避免将渲染提交或 RTT 混同为光学呈现；切流/换设备时自动清零。 |

### 2.3 `desktop/crates/deskmate-app/` 业务状态与配置模块（v2.5.0）

除既有 `config`、`config_writer`、`migration`、`perf`、`snapshot`、`state`、`theme`、`topology` 外，v2.5.0 补充以下核心模块并复用 `desktop-core` 的 `capability` / `input_focus` / `readiness`：

| 模块 | 职责 |
| --- | --- |
| `preferences` | 全局默认与单设备独立覆盖继承（`PreferenceResolver`）、设备身份强度分类（`DeviceIdentityStrength`）、编辑态保护（`EditSessionGuard`）与设备移除清理；**独立授权持久化文件 `input-share-auth.json`**（`InputShareAuthorizationStore`），与普通 `config-v2.json` 严格隔离。 |
| `report` | 白名单本地脱敏报告生成与原子导出（`build_redacted_report`、`export_report_atomic`、`assert_no_sensitive_leaks`），确保预览与导出内容一致且不自动上传。 |
| `onboarding` | 首次安装 / 已有用户 / 手动重开引导态、下载码与配对码分离模型、离线安装指引以及首次扩展成功后的真实边缘方向提示（`FirstExtensionDirectionHint`）。 |
| `work_modes` | 统一五种工作模式词典（`WORK_MODES`、`WORK_MODE_ORDER`：扩展副屏 `1` / 镜像主屏 `3` / 键鼠共享 `5` / 键盘与触控板 `2` / 数位板 `4`）、旧名搜索别名与无视频状态文案保护（Vibe Coding 归属模式 `2` 内部布局，非第六模式）。 |
| `perf_attribution` | 基于分阶段真实数据的瓶颈归因（`classify_perf_sample`、`PerfAttributionTracker`），严格区分正常静止节流与编码/网络/USB/解码瓶颈。 |
| `settings` | **6 组规范设置架构**（`SettingsSection`：通用 / 连接 / 显示 / 输入 / 音频与协同 / 系统与诊断）、单项搜索注册表（`SETTINGS_SEARCH_ITEMS`）及旧入口跳转解析。 |

---

## 3. macOS Host 端实现（`apps/macos-host`）

### 3.1 多设备 USB-C AOA 中心（`Bridge.cpp`）

- **设备识别与切换**：后台 `discovery_main` 持续扫描多个 USB 端口上的 HDC（`12d1:5000`）与 AOA（`18d1:2d00..2d05`）设备，利用 `serial` 与 USB 物理端口路径（`port_path`）联合缓存设备身份，避免无序列号设备并发重枚举时身份冲突；对未授权或被拦截的设备在本地阻断而不影响其他端口设备。AOA `SEND_STRING(52)` 握手会基于 `gethostuuid` 透传确定性的主机 `serialNumber`（`dm:v1:macos:<hash16>`）与真实电脑名 `description`（`DeskMate · <主机名>`），供客户端精准区分并持久化多台电脑连接历史。
- **独立全双工链路（`DeviceLink`）**：每台设备拥有独立的 `libusb_device_handle`、独立 `rx_loop()` 读线程（QOS `USER_INTERACTIVE`）与 `link_worker` 发送泵线程、独立 `HostSession` 与视频/输入队列。
- **关键驱动兼容策略**：
  - 视频分片载荷上限固定为 **12 KiB**（含 32 B 头部低于 HarmonyOS 配件驱动 16 KiB 读缓冲上限，避免截断丢包）。
  - 首次 AOA 握手阶段超时放宽至 **20 秒**，为设备端弹出「允许访问 USB 配件」系统提示留出操作窗口；握手超时时在原链路重建 `HostSession`，不释放并重 claim 接口（避免 `LIBUSB_ERROR_BUSY`）。
  - `UsbByteIo::write()` 在 `LIBUSB_ERROR_TIMEOUT` 时依据 `transferred` 实际进度推进发送偏移，仅重试未发完的后缀。
  - 退出与断开仅执行 `libusb_release_interface` + `libusb_close`，**严禁**调用 `set_configuration(0)` 或 USB Reset（会导致设备滞留在 `18d1:2d00`）。

### 3.2 多块虚拟显示器与采集编码（`DMVirtualDisplay.m`、`DisplaySession.swift`、`CapturePipeline.swift`、`VideoEncoder.swift`）

- **多虚拟屏实例**：每台设备连接时根据 `device_id` 生成唯一非零 `serialNum` 与显示名称（`DeskMate · <设备名>`），通过 `DisplayConfigCoordinator` 串行执行 `CGVirtualDisplay` 创建、销毁与全局布局事务。
- **非重叠拓扑排布**：支持**右侧、左侧、上方、下方**四个方位，并记忆每台已配对设备的默认方位；同侧接入多块副屏时通过单次原子 `CGBeginDisplayConfiguration` 自动向外顺延或并排对齐，确保副屏之间与主屏互不重叠。
- **低延迟采集与硬编码**：按 `displayID` 隔离 `ScreenCaptureKit` 回调队列（`SCStreamConfiguration.queueDepth = 4`），关闭音频捕获；移除 VideoToolbox `DataRateLimits`（消除 Apple Silicon 上约 8.5–9.2 ms 的同步阻塞），将 `VTCompressionSessionEncodeFrame` 解耦至独立 `.userInteractive` 优先级 `encodeQueue` 并采用单槽位最新帧合并防堆积（`AverageBitRate` + 150 ms 闭环 `Quality` 反馈，附单帧 P 帧 `> 4.5×` 突发保护）；静止连续 3 帧后自动钳制编码码率至 `1 Mbps`（新帧或 IDR 到达瞬间无阻塞恢复），自动码率上限提升至 `100 Mbps`（`.textSharp`；手动上限最高 `150 Mbps`）；新增 `VideoEncoderCore.supportsHardwareHevc444()` 硬件 4:4:4 探测并在诊断日志与性能监控面板实时暴露 `encMs`/`subMs`/`maxMs` 编码延迟遥测。局域网发送路径（`BridgeSession.cpp`）在 UDP 分片、加密、FEC 与 Pacing 期间释放 `session_mutex`，避免阻塞控制面与输入线程。
- **HiDPI 缩放 3 档（`DisplayScalePreset`）**：虚拟屏满足 HiDPI 条件时可在**较大文字 / 默认 / 更多空间**三档之间热切换（逻辑尺寸按 `0.8×` / `1.0×` / `1.2×` 换算后重新 `selectHiDPIMode`），切换后统一重排虚拟屏拓扑；档位按设备持久化并在下次连接恢复。
- **镜像主屏采集（`WorkMode::MirrorDisplay = 3`）与纯数位板模式（`WorkMode::DrawingTablet = 4`）**：切入镜像模式时销毁该设备的虚拟屏，改由 `DisplayInventory.physicalDisplays()` 选定的物理显示器作为采集源（默认跟随主屏，可按设备记忆指定镜像源），并按源屏像素尺寸等比协商输出分辨率后重建采集管线；切入纯数位板模式时同样立即销毁虚拟屏、停止采集编码，并向客户端下发目标物理显示器像素尺寸（`TabletTargetInfo = 0x0E`）。主机无可用物理显示器时优雅拒绝切换并保持原模式。线缆格式见 [protocol.md](./protocol.md) 与 [drawing-tablet-design.md](./drawing-tablet-design.md)。
- **画质与码率热更新（`ControlOpcode::SetStreamQuality = 0x0D`）**：`CapturePipeline.updateStreamQuality(preset:maxBitrateMbps:)` 在采集队列内重建 `VideoEncoderCore` 并立即请求关键帧，切换**标准 / 文字清晰**档位与最高码率上限（显式上限按 `5–120 Mbps` 钳制，`0` 表示按档位自适应）而不中断 USB 会话；主机在握手阶段回报 `kInputCapStreamQuality` 能力位供客户端判断是否可实时调节。

### 3.3 四模式反向触控、压感笔与键鼠引擎（`TouchInputMode.swift`、`InputInjector.swift`、`TrackpadKeyboardInjector.swift`、`DMVirtualHID.m`）

- 每条 `DeviceChannel` 拥有独立的 `TouchInputEngine` 状态机并映射到对应显示器的全局 CoreGraphics `bounds`，实现多台设备各自在自身扩展屏幕内的独立操作。
- 支持四种副屏触控模式：**原生屏幕触控（实验性）**、**虚拟妙控板（实验性）**、**兼容手势映射（默认）**、**仅单点触控**；前两者在签名具备 `IOHIDUserDevice` Virtual HID 权限时启用原生通路，否则自动无感回退到 CoreGraphics / 相对触控板手势映射。
- **压感笔注入（`InputInjector.swift`）**：在现有辅助功能权限下通过纯用户态 `CGEvent`（`.tabletProximity` + `tabletPoint` 压感/倾角/橡皮擦字段）注入原生数位笔事件；手写笔事件拥有最高优先级，直接旁路 4 种触控模式（含虚拟妙控板）并清理未结束的手指状态，同时支持在扩展/镜像屏直画与纯数位板模式映射至指定物理屏。
- **键盘与触控板模式（`TrackpadKeyboardInjector.swift`）**：收到 `kInputFlagTrackpadSurface` 帧时，具备虚拟 HID 权限优先走 `dispatchVirtualTrackpadHID` 原生妙控板管线；否则降级至 `QuartzCompatible` 相对引擎（One-Euro 滤波 + 分段 S 曲线加速度、带 `CGScrollPhase` / 120 Hz `CGMomentumScrollPhase` 的像素级滚动与落指即刹、三指 macOS 手势快捷键、轻拍/右键/双击拖移）。`InputKind::Key` 统一解码 USB HID Page `0x07`（Carbon `CGKeyCode`，含无冲突听写键 `F13–F20` = `0x68..0x6F`、`Fn 0xFF`、`Right Option 0xE6`、`Right Ctrl 0xE4`、`Right Cmd 0xE7`）与 Consumer Page `0x0C`（`NX_SYSDEFINED` 媒体键），具备修饰键快照自愈、断连/休眠/切模式自动 `ReleaseAll` 及虚拟显示器保活（暂停推流而不销毁 `CGVirtualDisplay`）。
- **虚拟麦克风热待机与系统默认输入自动切换（`BridgeSession.cpp`、`VirtualMicManager.swift`、`AppControllerControls.swift`）**：支持移动端在进入 **Vibe Coding 模式**时主动发送 `MicControlCommand::Start` + `Mute` 进入热待机（主控端校验共享环形缓冲就绪、抢占其他活动麦源并回复 `StatusReport(kMicControlFlagAck)`，未就绪则回复 `kMicControlFlagDriverUnavailable` 供客户端无感降级为纯热键遥控）；持久化设置 `autoSwitchDefaultInputForVirtualMic`（默认 `true`）在虚拟麦激活期间将系统默认输入临时切至 `DeskMate Mic`，并在停止、断连、休眠或退出时无条件恢复原默认设备（用户会话中途手动切换时绝不回抢）。
- 提供辅助功能「一键获取」（弹窗注册并直达系统设置）与「重置旧授权」（`tccutil reset Accessibility`）。

### 3.4 桌面工作台界面与生命周期（`HostWindow.swift`、`MainMenu.swift`、`StartupServiceManager.swift`、`PairedDeviceStore.swift`）

- 采用 **Alabaster Studio** 视觉体系（主窗口包含交互式多副屏拓扑布局、在线副屏列表与各自方位/FPS 卡片、已配对设备管理、启动行为/登录项设置与运行诊断日志；应用菜单提供设置、检查更新与 ⌘Q 退出）。
- 设备右键菜单提供扩展、镜像、键鼠、数位板四种工作模式。镜像和数位板需有可用物理显示器，可跟随主屏或指定一块物理屏。GPUI 从原生快照获取 `physical_displays` 和会话当前的 `mirror_source_display_id`。缩放档位和物理屏选择分别持久化到 `PairedDeviceStore` 的 `preferredScalePreset` 与 `mirrorSourceDisplayID`。
- GPUI 使用同一组原生标识发送和读取触控模式、多指手势及 USB 路由，原生快照驱动选中项。设备卡片按 ID 读取配对记录中的手动连接策略，覆盖在线与待连接设备的信息。
- 监听系统锁屏/解锁、显示器息屏/亮屏与系统睡眠/唤醒通知（`NSWorkspace` / `DistributedNotificationCenter` + `MacSystemPowerPolicy`）：关闭主窗口时由 `DockVisibilityPolicy` 自动切换为 `.accessory` 退出程序坞并常驻顶部状态栏菜单（`AppControllerStatusBar`），重新打开主窗口或弹窗时自动恢复 `.regular`；锁屏且亮屏期间通过 IOKit 防休眠保活并持续实时推流锁屏画面，仅显示器息屏或系统休眠时暂挂采集与输入同时保活 USB 链路，单屏用户可直接触控平板唤醒息屏并输入密码解锁，锁屏期间同步暂停剪贴板与抑制外部拓扑抖动；异常或停止服务时立即停止编码并销毁由 DeskMate 创建的虚拟显示器，防止窗口滞留或残留幽灵副屏。
- **双端自动更新与浮窗交互**：macOS 与 Windows 桌面端自动更新采用 **2 小时** 周期检查、**30 分钟** 节流的唤醒/重开检查、`30s → 2m → 10m` 指数退避重试、防缓存请求头、跳过版本持久化、全局应用内徽标、菜单栏/系统托盘提示与一次性系统通知；macOS 悬浮性能监控面板采用原生 `performDrag(with:)` 实现整卡拖拽。

### 3.5 Windows Host 键盘与触控板引擎（`apps/windows-host/src/trackpad_engine.cpp`、`input_injector.cpp`）

- **AOA 主机身份透传**：Windows 端在 AOA 握手阶段同样基于系统 `MachineGuid` 与电脑名透传确定性 `serialNumber`（`dm:v1:windows:<hash16>`）及 `description`（`DeskMate · <主机名>`），确保多电脑接入与历史记录识别一致。
- **纯用户态物理触控引擎（`TrackpadEngine`）**：不依赖 Windows Precision Touchpad 驱动，将 `kInputFlagTrackpadSurface` 归一化触点换算至 120×72 mm 等效物理尺寸，经 One-Euro 低通滤波（`min_cutoff=1.2, beta=0.04, d_cutoff=1.0`）与分段 S 曲线（`0.8x–4.5x` 增益 + 亚像素余数累积）输出标准 `SendInput` 相对位移。
- **手势与 120 Hz 惯性滚动**：支持单指轻拍/双指右键、轻拍接拖拽（150 ms 宽限）与三指拖移、高精度 sub-120 `MOUSEEVENTF_WHEEL`/`HWHEEL` 滚动与 `120 Hz`（`0.93` 衰减）惯性动量、落指瞬停制动、三指上下/左右切换（`Win+Tab` / `Alt+Tab`）及双指捏合缩放（`Ctrl+Wheel`）。
- **Windows Ink 压感笔、纯数位板与异步采集调度（`input_injector.cpp`、`host_controller_media.cpp`、`host_controller_actions.cpp`、`capture_sync_worker.hpp`）**：由 `Win32TouchInputSink` 按通道独立托管 Win32 `CreateSyntheticPointerDevice(PT_PEN)` 设备句柄并在 `DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2` 下执行 `InjectSyntheticPointerInput`（Windows 10 1809+ 纯用户态 Windows Ink / `WM_POINTER` 通路，旧版系统自动回退鼠标）；注入前将目标显示器的虚拟桌面坐标显式减去 `(SM_XVIRTUALSCREEN, SM_YVIRTUALSCREEN)` 转为虚拟屏幕包围盒相对坐标，并在扩展屏创建、`WM_DISPLAYCHANGE`、DPI/排列变更后同步刷新所有工作模式通道（扩展屏/镜像/纯数位板）的 `set_target()` 与重建合成笔设备；切入 `DrawingTablet` 时销毁 Parsec 虚拟屏并下发 `TabletTargetInfo`。每条链路通过独立的 `CaptureSyncWorker` 在 `link_worker_loop()` 之外串行执行 `ensure_capture_for_channel()`（Parsec VDD 虚拟屏创建/销毁与 DXGI/MFT 初始化），并通过 `suspend_and_wait()` / `stop_and_join()` 屏障保证待机/重启/退场时不残留幽灵虚拟屏，同时彻底消除 3–8 秒建屏阻塞导致的 USB 心跳超时。
- **全链路 10-bit / HDR10 管线、GameTouch 与多屏触控治理**：Windows 端新增 `scRGB FP16 / PQ → P010` GPU 着色器与硬件 HEVC Main10 MFT，自动识别已安装 MttVDD 的系统 HDR 扩展屏并在默认 Parsec VDD 下走 10-bit SDR；新增「触屏游戏模式（`TouchInputMode::GameTouch`）」与帧级触点对账 / `TouchCancel` 全清，并将原生触控升级至 `CreateSyntheticPointerDevice(PT_TOUCH)` 适配多屏负坐标与 `PerMonitorV2` DPI。
- **HID 键盘映射、虚拟麦克风热待机与默认输入恢复**：完整映射 USB HID Page `0x07` 至 Windows Set-1 ScanCode（含扩展键 `E0` 前缀与 `F13–F20` `0x68..0x6F` → `0x64..0x6B`，在自定义布局下 `MapVirtualKeyW(..., MAPVK_VSC_TO_VK_EX) == 0` 时自动回退显式 `VK_F13..VK_F20`）与 Consumer Page `0x0C` 媒体/亮度键；支持修饰键快照自愈，并在工作模式退出、线程结束及心跳超时时无条件发送 `ReleaseAll` 清空所有按键与鼠标键状态。`host_controller_usb.cpp` 处理移动端发起的 `MicControlCommand::Start` 热待机（检测 VB-Cable、抢占其他活动麦源并回复 `Ack` 或 `kMicControlFlagDriverUnavailable`），并配合 `DefaultInputAutoSwitchGuard` 与持久化项 `auto_switch_default_input_for_virtual_mic`（默认 `true`）在收音期间将 `eConsole` 和 `eCommunications` 两个录音角色分别切换至 `CABLE Output`。结束、断连、休眠或退出时，各角色仍使用 DeskMate 切换的端点才会恢复原设备。系统查询或恢复失败时保留该角色的恢复记录，供后续重试。

---

## 4. HarmonyOS 客户端实现（`apps/harmonyos-client`）

### 4.1 USB 配件通道与生命周期

- **所有权边界**：ArkTS 层持有 `usbManager.USBAccessoryHandle` 并负责权限弹窗（`requestAccessoryRight`）、打开配件获取 `fd` 及最终 `closeAccessory()`；C++ N-API 层（`FdByteIo`）仅借用 `fd` 进行读写，不擅自关闭 `fd`。
- **`POLLIN` 阻塞读修复**：实测 HarmonyOS 配件字符设备在无数据时 `read()` 会忽略 `O_NONBLOCK` 直接阻塞在内核，因此 `FdByteIo` 严格通过 `poll()` 检查 `POLLIN` 后才执行单次非阻塞读；停止阶段采用 `eventfd` 唤醒并等待线程退出（`STOPPING → 拒绝新工作 → 唤醒并取消 I/O → join → 归还 ArkTS 关闭`）。

### 4.2 硬件解码与 Surface 租约（生产：`deskmate-ohos-ffi` Rust `VideoDecoder` / `MobileSessionRuntime`；历史 C++ 参考：`video_decoder.cpp`、`device_engine.cpp`）

> 当前生产接线：HarmonyOS 生产 CMake 仅编译薄 NAPI 桥 `napi_init.cpp`（XComponent 生命周期、多点触控预处理、N-API 转发与剪贴板 TSFN）并链接 `libdeskmate_ohos_ffi.a`，会话与媒体调度统一由 Rust `MobileSessionRuntime<VideoDecoder, AudioPlayer, MicCapturer>` 驱动（`dm_ohos_runtime_v1` / `dm_ohos_rt_*`）；`device_engine.cpp` 与旧 `core/`、`apps/common/` 文件已删除，不进入任何生产构建，ArkTS UI 与 `Index.d.ts` 接口保持不变。

- **零拷贝直出与 120 Hz 事件驱动管线**：采用 `OH_VideoDecoder`（`AVCodec`）Surface 模式直接解码并渲染到 `XComponent` 绑定的 `OHNativeWindow`，不做 CPU 像素回读；局域网/IP-over-USB 通道支持多网卡子网发现、`USB 共享网络` 徽标与 USB-IP 防抢占保护，采用独立高优先级 UDP 收包线程（`start_udp_rx_thread`）与事件驱动多 fd `poll()`（同时监听 `wake_fd`、`tcp_fd` 与 `udp_fd`）消除 1–4 ms 定时器轮询抖动，每次唤醒最多排空 `1024` 个 UDP 数据报，配合抖动感知 `LanFramePacer` 与瞬时断链自动重连；通过 `OH_NativeXComponent_SetExpectedFrameRateRange` 锁定 LTPO 120 Hz 刷新率，渲染防坍缩间隔收紧至 `30%` 帧周期（原 `65%`），并新增 `HEVC Main 4:4:4` 解码能力探测。Android 客户端同步对齐多 fd `poll()`、`1024` 包排空、`ANativeWindow_setFrameRate` LTPO 锁帧与 `4 MiB` `AMediaCodec` 输入缓冲上限。
- **非回调线程控制**：`Flush`、`Reset`、`Stop`、`Destroy` 均从单一非回调控制线程串行调用，避免在编解码回调线程同步阻塞形成死锁；`Push()` 入队后立即触发 `PumpFrames()`，解决启动瞬间输入 buffer 池未调度导致的黑屏死锁。
- **Surface 租约保活**：对 `OH_NativeWindow_NativeObjectReference/Unreference` 实行串行代际管理，在页面切换（首页 ⇄ 设置 ⇄ 全屏画面）期间保留已建好的解码 Surface，不意外销毁；若系统重建 Surface，自动重发关键帧恢复。

### 4.3 多点触控、键鼠模式与自适应界面（`napi_init.cpp`、`Index.ets`、`KeyboardTrackpadView.ets`、`DeviceLayout.ets`）

- **原生多点触控采集**：在 C++ 端注册 `XComponent` 回调，直接采集多指触点并打包为协议帧发送，在 `OnSurfaceChanged` 时保留同指针解码器并在每次触摸时动态重读 `XComponent` 尺寸，保证横竖屏切换后归一化坐标依然准确。
- **全键盘与多点触控板模式及 Vibe Coding（`KeyboardLayout.ets`、`KeyboardTrackpadView.ets`、`VibeCodingModel.ets`、`VibePttController.ets`、`VibeCodingPanel.ets`、`VibeCodingEditorModal.ets`）**：依据 `StreamPrepare` 回报的 `hostOs` 自动适配 macOS（`Cmd / Option`）与 Windows（`Ctrl / Win / Alt`）5 行笔电键盘及顶部快捷功能键；顶栏支持「键鼠 / 键盘 / 触控 / Vibe」四态布局切换（手机端为「键盘 / 触控 / Vibe」）与统一「调校」弹出抽屉（键位布局、指针/滚动倍率），顶部深色 OLED Touch Bar 支持最多 12 套自定义场景与 4–8 槽位可视化编辑（内置 4 套预设、支持组合快捷键/系统动作/≤256B 短文本/修饰键锁定，并按电脑前台应用 `350 ms` 防抖自动切换或手动钉选）；键盘与触控板采用独立 `onTouch` 触点流以支持跨区和弦快捷键（如 `Cmd+点击`），修饰键支持长按与双击锁定、键盘击键 75 ms 掌压抑制（滑动 ≥ 8 vp 自动提前解除，且不中断正在拖移的光标）、9 vp 边缘防误触死区与可选柔和线性振动反馈（`ohos.permission.VIBRATE`）；支持与副屏模式的无缝热切换。**Vibe Coding** 子模式提供低延迟按住说话无线麦 + AI Agent 控制台（零端侧 ASR，支持 6 套听写热键预设、3 套可编辑 8 槽位 AI 方案及 `0x1D TextInput` UTF-8 Prompt 宏、前台应用 `350 ms` 防抖自动切换与手动锁、PTT 四向手势状态机），手机端进入 `Vibe` 自动切竖屏单手遥控布局（退出恢复横屏），平板端保持横屏双栏工作台；进入时经 `requestMicHotStandby(true)` 触发 `MicControl::Start` + 立即 `Mute` 与 `ohos.permission.MICROPHONE` 按需授权，离开/后台/断连发 `Stop`。Android 客户端对等实现 `VibeCodingModel.java`、`VibePttController.java`、`VibeCodingPanelView.java`、`VibeCodingEditorModal.java` 与 `VibeCodingStore.java`（进入 `Vibe` 按需申请 `RECORD_AUDIO`）。
- **统一导航、方案 A 首页、竖屏副屏与减弱动态效果适配（`HomeView.ets`、`DisplayHudOverlay.ets`、`DeviceLayout.ets`、`Motion.ets`）**：首页、设置、诊断与关于页共享统一顶部导航栏，首页采用活跃主机主卡与数据驱动的 `WorkModeItem` 模式卡片架构（平板横屏采用 `1040vp` 居中多列网格，手机竖屏采用可回弹 `Scroll` 单列自适应排布）；全屏 `DisplayHudOverlay` 悬浮按钮支持 1:1 跟手拖拽吸附安全区边缘、3.5 秒无操作自动半隐以及一键横竖屏翻转；`Motion.ets` 与 `EntryAbility` 联动 `@kit.AccessibilityKit` 订阅系统减弱动态效果状态，开启时自动将弹簧与位移动效降级为柔和淡入淡出；手机端接入前锁定**竖屏**，进入「键盘与触控板」保持**横屏自适应（`AUTO_ROTATION_LANDSCAPE`）**，进入「扩展副屏」支持**横屏（默认）/ 竖屏（`AUTO_ROTATION_PORTRAIT`）/ 自动旋转（`AUTO_ROTATION_RESTRICTED`）**三档模式，竖屏时按真实宽高上报并适配上下挖孔与圆角安全区（预设/自定义分辨率自动按方向转置，副屏内翻转自动触发 `PeerReconnect` 同链路软重连，macOS `DisplaySession` 与 Windows `VirtualDisplayManager` 分别提供竖屏 HiDPI 判定与 `DMDO_90` 兜底旋转支持）。
- **数位屏直画与纯数位板模式（`PenInputRouter`、`DrawingTabletView`、`ExpressKeysEditorModal` / `PenInputRouter.ets`、`DrawingTabletView.ets`）**：HarmonyOS 与 Android 双端均在扩展/镜像屏渲染面上采集压感笔（HarmonyOS 因 `XComponent` 绑定 `libraryname` 会将表面事件直派发到 C++ `OH_NativeXComponent`，因此在 `Index.ets` 中于 `XComponent` 上方 `zIndex(1)` 对齐叠放一层 `HitTestMode.Transparent` 的透明 ArkTS 交互承接层以触发 `SourceTool.Pen`/`RUBBER` 的 `onTouch`/`onHover`/`onHoverMove` 与 10 秒笔手势门控，同时保持 `DisplayHudOverlay` 处于 `zIndex(2)`、`HitTestMode.None` 空白穿透且 C++ 层继续忽略笔与门控触摸避免双发；Android 通过 `PenInputRouter` 拦截 `TOOL_TYPE_STYLUS`/`ERASER` 并展开 `MotionEvent` 历史批点与 `AXIS_TILT`/`AXIS_ORIENTATION`），均内置 **450 ms（悬停续期）** 抬笔防误触窗口、跨抬笔持久化掌压屏蔽、HUD「仅笔防误触」锁定与 `kInputFlagCanvasTouch` 双指画布手势原生透传；平板端首页均提供「数位板模式」入口（手机形态自动隐藏），切入零视频流 `WorkMode::DrawingTablet (4)` 后呈现深色 OLED 画布、零延迟手写笔准星、按 `TabletTargetInfo` 等比居中/铺满切换的有效感应区，以及可换侧、可折叠的 Multi-Profile ExpressKeys 快捷栏（含 3 套多平台预设与可视化编辑器，复用 HID 键盘通道）。
- **镜像主屏模式（`WorkMode::MirrorDisplay = 3`）**：`WORK_MODE_CATALOG` 除「扩展副屏」「键盘与触控板」外还提供「镜像主屏」卡片，依据 `StreamPrepare` 回报的 `kInputCapMirrorDisplay` 能力位置灰或启用；`handleSelectWorkMode()` 与全屏 HUD 均支持在不断开 USB 链路的前提下热切换 `extend_display` / `mirror_display`，主机未回报镜像能力时点击仅提示升级电脑端而不切换模式。
- **画质与最高码率设置（`SettingsView.ets`）**：设置页提供「画质模式」（标准 / 文字清晰）与「最高码率」（自动或具体 Mbps 档位），选择后经 `native.setStreamQuality()` 下发 `SetStreamQuality`（`0x0D`）热更新，**实时生效、无需重连**；`normalizeMaxBitrateMbps()` 把取值钳制到 `5–120 Mbps`（`0` 表示自动）。诊断页同步展示**工作模式**、**画质与码率**与**主机能力**（含镜像 / 画质 / HDR10 能力位）及 **10-bit / HDR** 状态行，便于核对当前生效档位与主机支持情况。
- **透明交互承接层与自定义 Touch Bar 场景（`TouchBarCustomScenes.ets`、`TouchBarEditorModal.ets`）**：`DisplayHudOverlay` 保持 `HitTestMode.None` 空白穿透且避免外层 `zIndex` 拦截底层触控与手写笔事件；客户端支持最多 12 套自定义 Touch Bar 场景、4–8 槽位可视化编辑与按前台应用 `350 ms` 防抖自动切换，并支持 `OH_AVCapability` Main10 探测与 `OH_COLORSPACE_BT2020_PQ_LIMIT` HDR Surface 渲染。

### 4.4 Android 与 HarmonyOS 同构纯逻辑模型（v2.5.0）

为保证双移动端离线单元测试（无 Android SDK / HarmonyOS runtime 依赖）与状态语义严格一致，双端对称维护以下纯逻辑模块：

| 模型（Android Java / HarmonyOS ArkTS） | 职责 |
| --- | --- |
| `InputShareConsentState` | 模式 5（键鼠共享）独立授权状态机、弱身份仅允许「仅本次允许」保护、后台常驻停止状态栏语义与隔离的受信任主机列表。 |
| `MobileWorkspaceModel` | 首页电脑卡合并与设置返回来源（T16）、手机/平板默认模式排序与自定义重排/重置（T17）、统一五种工作模式词典与旧名别名（T21）、6 组规范设置与单项搜索（T22）、精简全屏悬浮栏与不可隐藏安全状态（T30）、Vibe Coding 快捷入口（非第六模式，T31）以及减弱动态效果/长名称排版辅助（T33/T34）。 |
| `DisplayTransitionState`（已更新） | 新增 `WORK_MODE_INPUT_SHARE = 5` 与无视频模式判定（`isVideoMode()`）、`ReadinessStage`（`0..=5`）阶段文案以及渲染表面重建时的 `surfaceGeneration` 证据作废机制。 |
| `DefaultConnectModePolicy`（已更新） | 新增 `MODE_INPUT_SHARE` 与 `MODE_VIBE_CODING`（仅作为模式 `2` 内部布局别名，非第六模式）；强制阻止在应用重启或自动连接时静默恢复键鼠共享、录音、PTT 锁定或未完成发送。 |

---

## 5. 已确认的官方平台参考与边界

- **v2.5.0 键鼠共享与无线 HID 能力边界**：
  - 有线 **键鼠共享（`WorkMode::InputShare = 5` / AOA 2.0 HID）** 已完成协议、共享引擎与双端状态机契约实现，但**严格受逐组合（macOS/Windows × Android/HarmonyOS NEXT 具体机型与系统版本）真机 H0–H4 物理验证门禁限制**（`combination_verified` 默认 `false`）；未通过验证的组合禁止开放，继续保留原有四种工作模式且不残留外设或输入。
  - **无线 / 蓝牙 HID（T37）** 在 v2.5.0 仅处于**技术预研阶段**，不作为已支持或可启用的正式功能对外提供。

- **HarmonyOS**：
  - [usbManager API](https://developer.huawei.com/consumer/cn/doc/harmonyos-references/js-apis-usbmanager/)（`openAccessory`、`requestAccessoryRight`、`closeAccessory`）
  - [视频解码指南（AVCodec）](https://developer.huawei.com/consumer/cn/doc/harmonyos-guides/video-decoding/)
  - [NativeWindow API](https://developer.huawei.com/consumer/en/doc/harmonyos-references-V14/_native_window-V14/) & [XComponent 回调](https://developer.huawei.com/consumer/en/doc/harmonyos-references/capi-oh-nativexcomponent-native-xcomponent-oh-nativexcomponent-callback/)
- **macOS**：
  - [Apple ScreenCaptureKit](https://developer.apple.com/documentation/screencapturekit) & `VideoToolbox`
  - [Apple CGEventField](https://developer.apple.com/documentation/coregraphics/cgeventfield)
  - [Apple Virtual HID DriverKit Entitlement](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.developer.driverkit.family.hid.virtual.device)（需额外开发者审批，未授权时自动走兼容回退）
  - [Apple NSWorkspace Sleep Notifications](https://developer.apple.com/documentation/appkit/nsworkspace/willsleepnotification)
- **已验证约束提醒**：
  - `CGVirtualDisplay` 为 macOS 私有 API，DeskMate 通过运行时动态类查寻调用而非链接私有符号；不同 macOS 小版本对其 HiDPI 模式发布行为存在差异，如遇特定版本限制可切换为借用外部已存在的扩展显示器。
  - `ServiceManagement` 登录项与辅助功能（TCC）依赖稳定的应用签名；开发重编译覆盖 `.app` 后可使用内置「重置旧授权」重新授予权限。
