# DeskMate Host (macOS)

macOS 主控端使用 Rust GPUI 界面，原生后端负责把一块 **Extended Display** 采集、硬件编码，经 AOA 有线链路
送到 HarmonyOS 平板/手机，并把设备回传的触控或「键盘与触控板」（`SetWorkMode` 热切换）输入注入回系统。

局域网与 IP-over-USB 连接时，VideoToolbox 按 [UDP 反馈](../../docs/lan-protocol-v2.md)（支持 UDP v2 多块小矩阵 FEC、`kLanVideoConfigFlagMultiBlockUdp = 0x04`、`1260 B` Wi-Fi 友好分片、`k >= 2` P 帧 2 校验片保底、`jitter > 25 ms`、`×0.85` 温和降档与 4 窗口恢复）调整编码目标，并遵守客户端最高码率。公共传输层在 macOS 上结合 IOKit USB 网卡识别（`IOUSBHostInterface` / `IOUSBHostDevice`）自动识别活跃 **IP-over-USB** 接口，USB 发现层对已处于 CDC NCM/ECM/EEM/RNDIS 共享网络模式的设备跳过 AOA 劫持，仲裁优先级为 **`IP-over-USB（最高 120 Mbps）> USB AOA > Wi-Fi LAN`**。对于 macOS 原生不支持的 **RNDIS** USB 网络共享，应用内置了零外部依赖 **Rust** 用户态后台组件 **`DeskMateUsbNetHelper`**（源码位于 `apps/macos-host/UsbNetHelper-rs/`，已替代原 C++ `UsbNetHelper/`，不再依赖第三方 `TetherKit`）：一次管理员授权安装至 `/Library/Application Support/DeskMate/UsbNet/` 并以 `LaunchDaemon`（`dev.deskmate.usbnet`）常驻后台，配置持久化于 `config.json`（退出应用或重启后仍生效）。支持双路由模式：默认 **「仅副屏直连（`direct_only`）」** 通过内置 DHCPv4 客户端仅配置 `fethN <ip> netmask <mask> up`（不修改默认网关或 DNS，并立即发送 ARP 告知手机/平板网关 `/proc/net/arp`），可选 **「共享手机上网（`share_internet`）」** 调用 `ipconfig set fethN DHCP` 共享手机网络；若检测到第三方 `TetherKit` 进程运行则自动避让避免 USB 冲突。诊断面板与摘要已展示本机网卡列表、USB 网卡 IP 与内置 RNDIS 后台状态。UDP 视频套接字配置 `SO_NET_SERVICE_TYPE = NET_SERVICE_TYPE_VI` 与 DSCP `CS4`（`0x80`）QoS 标记。`BridgeSession.cpp` 在分片、加密、FEC 与微突发 Pacing 期间释放 `session_mutex` 避免阻塞输入/控制面，并通过自管道 + TCP fd 的事件驱动 `poll()` 立即唤醒入站控制/触控/反馈/`RequestIdr` 与队列写入（消除 2–5 ms 轮询睡眠延迟）。诊断里的 `abr` 表示控制器目标，`targetMbps` 表示编码器配置值。
客户端请求恢复时，若 UDP 链路已绑定且健康，主机直接通过纯 UDP+FEC 发送恢复 IDR 并调用 `acknowledge_external_recovery_idr()` 确认（丢弃等待期的差分帧避免回退卡顿）；仅在 UDP 未绑定、异常或发送失败时回退至加密 TCP。

每台设备的编码目标同时受客户端最高码率、多设备预算和 LAN 自适应目标约束。关闭不活跃补帧时，当前采集配置保留最近一张有效画面，供收到关键帧请求时按需恢复。

## 安装

- **Homebrew Cask（推荐 · 免隔离弹窗）**：`brew install --cask --no-quarantine SupremacySakura/tap/deskmate`（模板位于 `packaging/homebrew/deskmate.rb.tmpl`，由 `scripts/render-homebrew-cask.py` 在发版工作流自动同步）。
- **`.dmg` 安装**：`make dmg` 打包的镜像内置拖入 `Applications` 视觉背景图（`Resources/dmg-background.png`）、确定性 `.DS_Store` 布局（`scripts/write_dmg_dsstore.py`，无头 CI 安全降级不依赖易挂死的 Finder AppleScript）与 `首次打开说明.txt`（含 `xattr -dr com.apple.quarantine "/Applications/桌伴副屏.app"` 指引）。

## 构建

```sh
cd apps/macos-host
make app      # 生成 dist/macos/桌伴副屏.app（GPUI）
make libusb   # 可选：按 MIN_MACOS_VERSION ?= 15.0 编译独立 libusb 并缓存到 build/
make dmg      # 自动校验/补编 <= 15.0 兼容 libusb，生成并签名 .dmg/.zip 到 dist/macos/
make test     # 运行 macOS 原生后端测试
make app-test # 构建并检查 GPUI 应用包
```

依赖：Xcode 命令行工具、Rust stable 工具链（`make app` / `make test` 会自动构建 `desktop-core/` 与 `apps/macos-host/UsbNetHelper-rs/`）、`libusb`（`brew install libusb`，优先复用已缓存的
`build/libusb-$(ARCH)-macos$(MIN_MACOS_VERSION)`，否则通过 `brew --prefix libusb`
探测 `/opt/homebrew` 或 `/usr/local`，也可用 `LIBUSB_PREFIX` / `ARCH` / `MIN_MACOS_VERSION` 覆盖）。
当系统 Homebrew `libusb` 的 `minos` 高于 `15.0` 时，`make dmg` 会自动通过
`scripts/build-libusb.sh` 从官方源码编译 `15.0` 兼容版本（禁用高版本 SDK 的 `_pipe2`），
`scripts/package-dmg.sh` 与 `make app-test` 会校验主程序与内嵌 `libusb-1.0.0.dylib`
均满足 `minos <= LSMinimumSystemVersion`（`15.0`）。

GPUI 界面与图标由 `desktop/` 提供。构建产物沿用「桌伴副屏」名称、Bundle ID 和安装路径，可覆盖已有安装。

GPUI 打包阶段会编译并链接原生后端的 C 校验程序，再核对 ABI 版本。涉及启动主机服务和修改系统显示器布局的完整冒烟测试需要手动运行。

GPUI 在后台保存界面偏好，连续修改时合并待保存的配置。退出应用时会完成最后一次配置保存，停止主控服务、释放显示和音频资源，并恢复本次会话自动切换过的系统默认麦克风。自更新在替换进程成功启动后执行相同的退出流程。

从 Dock 或托盘重新打开工作台时，自动更新检查仍遵守 30 分钟节流。已跳过的版本不会在后台检查后再次显示徽标或安装入口，可在「设置 → 系统」恢复提醒或主动检查。缺少当前架构安装包时只显示说明。macOS 接受通知提交后才记录该版本已通知，点击通知会打开「设置 → 系统」。

## 运行

```sh
open ../../dist/macos/桌伴副屏.app
make list-displays
../../dist/macos/桌伴副屏.app/Contents/MacOS/DeskMate --smoke-test
```

从 Finder 打开应用后，主窗口会给出连接、权限或人话故障归因提示（仅在真实遇到 USB 接口访问受阻 `BUSY`/`ACCESS` 时结合 `adb`/`hdc`/`HiSuite` 等疑似占用进程给出停服命令复制，后台正常运行 `adb`/`hdc` 且未阻塞 AOA 时正常共存；另覆盖等待授权超 8 s、疑似不支持 AOA、仅充电线宽限期提示，以及「复制诊断摘要」）。设置可选择扩展显示器（主屏和镜像屏不会列出）；会话已启动时，新的选择会在重开应用后生效。连接诊断可一键复制摘要或全部日志。合盖休眠期间自动抑制误报断连并在唤醒防抖 1.5 s 后重扫 USB 与恢复设备记忆方位 / HiDPI 缩放档位；锁屏且亮屏期间通过 IOKit 防休眠保活并持续实时推流锁屏画面（仅系统息屏或休眠时暂挂推流保活 USB），方便单屏用户触控平板唤醒并解锁，锁屏期间同步保护剪贴板与屏幕布局。关闭主窗口后会自动退出程序坞（Dock）并常驻顶部菜单栏动态状态图标与菜单（重新打开主窗口或弹窗时自动恢复 Dock 图标）。主窗口的「正在发送画面」不代表平板已经出画。

在应用菜单或顶部菜单栏状态菜单中选择 **退出桌伴副屏**，或按 **⌘Q**。

桥接日志每 5 秒输出一行
`state=… rx=…B tx=…B frames=… bulkErrors=… profile=…`，因此一次运行就能判断
平板是否真的发出了 `ClientHello`（`rx` 是否从 0 增长）。

## 显示来源

默认启用自动虚拟扩展屏：`DisplaySession.createMatchingDevice()` 通过 `DMVirtualDisplay.m`（250 PPI + 像素/逻辑双 mode 发布）为每台接入设备创建独立的 `CGVirtualDisplay`（优先 2x HiDPI，若特定系统版本无法发布 2x 则自动降级为 1x）；同时也支持在设置中手动附着已有的外部扩展显示器。

**HiDPI 缩放 3 档**：扩展副屏模式下若虚拟屏满足 HiDPI 条件（`isHiDPICapable`），设备更多操作菜单提供 **较大文字（`largerText`）/ 默认（`standard`）/ 更多空间（`moreSpace`）** 三档 `DisplayScalePreset` 选择（短标签「大字 / 默认 / 紧凑」，逻辑尺寸分别按 `0.8×` / `1.0×` / `1.2×` 换算后重新 `selectHiDPIMode` 并重排虚拟屏拓扑），选择结果按设备持久化到 `PairedDeviceStore.preferredScalePreset`，下次连接自动恢复。

**镜像源与数位板映射屏**。右键在线设备，镜像模式下可选「镜像源」，数位板模式下可选「映射屏」。默认「跟随主屏」，也可指定任一在线物理显示器。工作台按设备记忆选择。镜像模式按源屏像素尺寸等比协商输出分辨率并重建采集，数位板模式把笔输入映射到所选屏幕。主机需要至少一块可用物理显示器才能切入这两种模式。

「设置 → 触控」提供原生触控、虚拟妙控板、兼容手势和仅单点触控。多指手势可选跟随系统、三指或四指、仅三指、仅四指。「设置 → 连接」提供仅副屏直连和共享手机上网两种 USB 网络路由。工作台根据原生后端状态更新选中项，并显示操作失败提示。

**应用绝不销毁不是自己创建的显示器**：手动附着模式下退出只做在线检查，不销毁外部显示器。

## v2.5.0 工作模式与能力边界

工作台与文档统一使用 5 种工作模式名称：**扩展副屏**、**镜像主屏**、**键鼠共享**、**键盘与触控板**、**数位板**（**Vibe Coding** 为「键盘与触控板」内的布局，非第六模式）。

- **键鼠共享（有线 USB AOA 2.0 HID）**：受逐组合真机验证与独立授权门禁保护；`macOS × Android` 与 `macOS × HarmonyOS NEXT` 两个组合当前均为 **待真机**，尚未全局开放。
- **范围边界**：无线/蓝牙 HID 本版仅完成可行性预研（v2.5.0 不支持）；未立项的通用文件互传、图片剪贴板、单应用投屏、工作空间预设与电脑输入法桥接均不支持。
- **已落地 v2.5.0 增强**：六组设置（通用 / 连接 / 显示 / 输入 / 音频与协同 / 系统与诊断）与单项搜索（兼容旧称与技术词直达、返回来源页）；白名单本地脱敏诊断报告（预览即导出，无自动上传）；智能空闲阶梯补帧、5 档性能偏好 + 自定义与 7 类分阶段归因；全局默认与单设备偏好分离（无损迁移与回滚）；官方下载码与本地配对码双二维码分离。

## 链路

在已配对设备的右键菜单中，可选择「改为仅手动连接」或「改为自动连接」。在线、待连接和离线设备均显示当前保存的策略。设备设为自动连接后，仍受全局「插入设备时自动连接」设置控制。

USB 和局域网任一链路收到 ClientHello 后，主机会用客户端平台重新判断是否属于同一设备。只有匹配唯一时才按明确名称或已保存的别名合并。通用 USB 名称（例如 `HDC Device`）与另一条链路即使报告相同的分辨率和刷新率，也需要匹配的身份或已配对关联才能合并。主机仅在完成会话协商的链路之间选择主链路。USB 会话退出或等待重新握手时，已就绪的局域网链路可接管并请求关键帧。

1. 找到 HDC 设备 `12d1:5000`，发 AOA `GET_PROTOCOL(51)` / `SEND_STRING(52)`（透传基于 `gethostuuid` 生成的确定性 `serialNumber` `dm:v1:macos:<hash16>` 与电脑名 `description` `DeskMate · <主机名>`） /
   `START(53)`，等待 `18d1:2d00` 重新枚举。
2. claim 接口 0，用 bulk IN/OUT 端点作为 `ByteIo`，交给共享核心 `HostSession`。
3. 握手：`CLIENT_HELLO → STREAM_PREPARE（向后兼容 13 字节扩展回传 MacOS / NativeVirtualHID 或 QuartzCompatible / 输入能力位） → STREAM_READY → STREAM_COMMIT →
   STREAM_COMMITTED`，之后才发送首个 IDR；流式期间支持 `SET_WORK_MODE (0x0C)` 在不断开 USB 链路与不销毁虚拟屏的前提下热切换「扩展副屏」与「键盘与触控板」模式（切入键鼠模式暂停采集推流，切回立即强制首帧 IDR）。
4. 采集回调的每帧经 VideoToolbox 编码为 Annex-B（关键帧前拼 VPS/SPS/PPS），通过 `send_video_frame()` 入调度器：`SCStreamConfiguration.queueDepth` 收紧为 `4`；固定 `PrioritizeEncodingSpeedOverQuality = true`（消除 Apple Silicon 上 `.textSharp` 关闭该项引发的约 11 ms 同步阻塞与 90 FPS 上限），移除会令 `ave.hevc` 进入 36–85 ms 多帧前瞻缓冲的 `DataRateLimits` / `ConstantBitRate`，改为 `AverageBitRate` 搭配 150 ms 闭环 `Quality` 反馈控制器（附单帧 P 帧 `> 4.5×` 名义预算突发保护，50 ms 冷却窗口内即时下调 `Quality`；在无硬件 HEVC 编码器而回退软件编码器的旧款 Intel Mac / 虚拟机上若不支持 `Quality` 属性，则自动降级为仅 `AverageBitRate` 热更新，避免码率与静止钳制失败）在 ~9–11 ms 单帧管线上严格执行用户码率上限并稳锁 120 FPS；将 `VTCompressionSessionEncodeFrame` 解耦至独立 `.userInteractive` 队列 `encodeQueue` 并采用单槽位最新帧合并；静止 3 帧后自动将 `AverageBitRate` 与 `Quality` 同步钳制至低码率档（新帧或 IDR 到达瞬间恢复原画质与码率），自动码率上限提升至 `100 Mbps`（`.textSharp`；手动最高 `150 Mbps`）；新增 `VideoEncoderCore.supportsHardwareHevc444()` 探测，并在诊断日志与性能监控面板实时输出 `encMs`/`subMs`/`maxMs` 编码延迟遥测。当主机具备硬件 HEVC Main10（`VideoEncoderCore.supportsHardwareMain10()`）且启用 HEVC 时，握手宣告 `kInputCapHdr10 (0x0800)` 与 `{P010, Nv12}`（默认 8-bit 客户端零回归仍走 NV12），支持 `10-bit SDR`（P010 + Display P3/BT.709）与 `真 HDR10 PQ`（P010 + BT.2020 + ST.2084 PQ + `SCStreamConfiguration.captureDynamicRange = .hdrCanonicalDisplay`，且绝不回退 CPU 软编 Main10，失败静默切回 8-bit NV12 并发送 `kColorProfileFlagFallback8Bit` Ack）；当 ScreenCaptureKit 画面静止/不活跃超过初始宽限期（`1.5 / min(targetFps, idleFps)`）后，`IdleFramePacer` 支持在「设置 → 显示与布局 → 屏幕不活跃帧率」自定义补帧策略（关闭 / `30–120 FPS` 预设及 `1–120` 任意整数 / 跟随副屏刷新率，默认 `60 FPS`，实际自动封顶不超过当前副屏刷新率，修改后不断流实时热生效；支持 NV12 与 P010 双格式 Copy-on-Idle 深拷贝 IOSurface 快照并完整保留 Display P3 / BT.709 / BT.2020 PQ 色彩附件，归还 `SCStream` 帧池且维持严格单调 PTS 与静止期 IDR 响应），兼顾高刷连贯体验与续航。
5. 设备回传的 `Input` 消息经 `take_input_events()` 取出：副屏触控按 `CGEvent` / `DMVirtualHID` 注入到该显示器的 bounds；原生外接鼠标帧（`InputKind::Mouse = 8`）经 `InputInjector.swift` 直接以 `CGEvent` 注入相对/绝对指针移动、5 键点击/拖拽（含多击计数与前进/后退侧键）、像素/行级横纵滚轮与 `ReleaseAll` 防卡键（无虚拟屏的「键盘与触控板」模式下亦可用）；带有 `kInputFlagTrackpadSurface` 标识的独立触控板帧与 `InputKind::Key` 键盘帧经 `TrackpadKeyboardInjector.swift` 处理（具 Virtual HID 权限时直通 `DMVirtualHID` 原生妙控板管线，否则降级至 `QuartzTrackpadSurfaceState` 提供 One-Euro 滤波、分段 S 曲线、120 Hz `CGMomentumScrollPhase` 惯性滚动、落指即刹、三指手势与轻拍/拖拽；`HidUsageKeyMap` 映射全量 USB HID Page `0x07` 与 Consumer Page `0x0C` 媒体键，并补齐用于无冲突听写热键的 `F13–F20`（`0x68..0x6F` → Carbon keycode `105 / 107 / 113 / 106 / 64 / 79 / 80 / 90`）及 `Fn (0xFF→63)`、`Right Option (0xE6→61)`、`Right Ctrl (0xE4→62)`、`Right Cmd (0xE7→54)`，支持修饰键快照自愈与 `ReleaseAll` 防卡键）。

握手阶段给 20 秒（首次接 AOA 时平板会弹「允许访问 USB 配件」，2 秒的协议默认值
必然不够）。超时只重建 `HostSession`，**不释放已 claim 的 USB 链路**：重新 claim
会返回 `LIBUSB_ERROR_BUSY`，断开链路又会逼平板重新授权，两种情况都无法收敛。

Mac 成功占用接口仅表示可等待 `ClientHello`，无法判断平板是否显示了授权弹窗。鸿蒙端没有弹窗也没有有线入口时，关闭平板的「USB 网络共享」后重新插线。排查时对照 `claimed interface` 日志的 `instance`（总线、地址、VID、PID）与 `recentAoaStartOnPort`（同一端口近期有 AOA START 记录）。该记录仅用于辅助判断重新枚举过程，不能证明本次授权状态。

停止串流服务时，主机先向每个活动会话发送已有的 `PeerDisconnected` 通知，并限时等待 USB 写入完成，再释放链路。Android 收到通知后退出当前工作模式。

退出时只做 `libusb_release_interface` + `libusb_close`。**不做** `set_configuration(0)`
或 `libusb_reset_device`——实测两者都不能把平板送回 HDC 模式，还会把它留在
`18d1:2d00`；恢复方式是拔插 USB。

### 平板的 AOA 前台问题（必读）

平板切到 accessory 模式时，ArkTS 的 `setInterval` 会被挂起。设备端 `AccessoryLink`
正是靠定时器轮询 `getAccessoryList()`，因此切换后轮询停止、`openAccessory()` 不再
执行，Host 只会看到 `rx=0 tx=0` 和 `hello_timeout`。

真机调试时可以用以下脚本在设备本地将应用重新拉到前台。请在 AOA 切换前启动：

```sh
make device-foreground \
  HDC=/Applications/DevEco-Studio.app/Contents/sdk/default/openharmony/toolchains/hdc \
  BUNDLE=com.supremacy.deskmate
```

脚本在平板后台每 5 秒 `aa start` 一次，共 12 轮，覆盖整个切换窗口。日志在
`/data/local/tmp/deskmate_fg.log`。

## 权限

- **屏幕录制**：必需。缺失时主窗口会引导打开系统设置；授权后可重试，如系统要求则重新打开 DeskMate。
- **辅助功能**：用于反向输入与「拔插自动恢复副屏窗口」（默认开启，可在设置页「显示与布局」中关闭）。授权后支持平板操作 Mac 及重连重建虚拟屏时自动归位原副屏窗口；未授权时静默跳过且绝不主动弹窗，仍可正常接收画面。
- **跨端剪贴板同步（纯 USB）**：零额外系统权限（基于 `NSPasteboard.general`）。流式链路协商 `kInputCapClipboardSync (0x0080)` 且「设置 → 通用 → 跨端剪贴板同步（纯 USB）」开启时自动同步 UTF-8 纯文本（上限 64 KB / 65,536 字节，带 1500 ms FNV-1a 防回环抑制，无符合条件的连接时零空闲轮询）。
- **虚拟麦克风插件（纯 USB 上行，可选）**：应用内置双架构（`arm64 + x86_64`）无外部依赖 AudioServerPlugIn `DeskMateVirtualMic.driver`（设备名「桌伴副屏麦克风 (DeskMate Mic)」，48 kHz 1/2ch）。首次在侧边栏开启设备麦克风时引导一键管理员安装至 `/Library/Audio/Plug-Ins/HAL/`（同步清除 quarantine、设 `root:wheel`、ad-hoc 签名并平滑重启 `coreaudiod`），设置页支持一键卸载。
  - **共享内存最小权限边界**：App 与 `coreaudiod` HAL 插件通过 `/Library/Preferences/Audio/DeskMateVirtualMic/mic_ring_v2.shm`（位于 `com.apple.audio.coreaudiod.sb` 沙盒白名单目录 `/Library/Preferences/Audio` 下）交换实时 PCM。安装时会以 `umask 007` 预创建并校验专属目录（`<安装用户>:_coreaudiod`、`0550` 只读遍历，防止运行期替换或删改目录项）及共享文件（`<安装用户>:_coreaudiod`、`0660`，禁止 `other` 位任何读写/遍历权限）；App 与 HAL 运行期均以 `create_if_missing=false` 打开，统一按「安装用户 owner 位（App）或 `_coreaudiod` 组位（HAL）」双身份校验属主/属组、使用 `O_NOFOLLOW | O_NONBLOCK` 拒绝符号链接，校验 `S_ISREG`、`st_nlink == 1` 并通过 `flock(LOCK_EX)` 保护首次初始化（HAL 端使用非阻塞 `LOCK_NB` 防止被阻塞）；安装与启动时安全清理旧版遗留 `/tmp/deskmate_virtual_mic_v1.shm` 与旧路径 `/Library/Application Support/DeskMate/VirtualMic/mic_ring_v2.shm`（拒绝删除符号链接），若共享内存校验失败会立即阻断开启并提示重装或修复插件。**多用户约束**：该目录归属于安装虚拟麦克风插件的当前登录用户与 `_coreaudiod` 组，同机其他本地账户无权读取、写入或遍历；若切换其他 macOS 本地账户使用，需在该账户下重新执行一次驱动安装/修复权限。
  - **多设备单一活动麦源与移动端热待机**：同一时刻最多允许 1 台设备作为虚拟麦克风源；切换至设备 B 时会先向原设备 A 下发 `Stop`、清理状态并归零共享缓冲区，再开启设备 B。客户端进入 **Vibe Coding 模式** 时可主动发送 `MicControlCommand::Start` + `Mute` 进入热待机：`BridgeSession.cpp` 校验共享环形缓冲就绪、抢占已有麦源并回复 `StatusReport(kMicControlFlagAck)`；若驱动或共享缓冲未就绪则回复 `StatusReport(kMicControlFlagDriverUnavailable)`，客户端自动降级为纯热键遥控模式。
  - **系统默认麦克风自动切换与还原**：设置页音频卡片提供 **「手机收音时自动切换系统默认麦克风」** 开关（`UserDefaults` 键 `autoSwitchDefaultInputForVirtualMic`，默认 `true`）。虚拟麦或 Vibe 收音激活时通过精确匹配 `dev.deskmate.virtualmic.device`（严格排除 `dev.deskmate.audiotap.*` 系统音频转发聚合设备）临时将 macOS 默认输入设备切换至 `DeskMate Mic`，并在停止、断连、休眠或退出时无条件还原原默认输入（若用户会话中途手动切换到其他麦克风，则尊重用户选择不予回抢）。
  - **AEC/NS 状态说明**：移动端开启麦克风时会向系统请求通信采集模式，实际回声消除/降噪效果取决于设备与系统支持（Android 仅在硬件 AEC 与 NS 均启用时上报标志；HarmonyOS 不做无法验证的硬件 AEC/NS 断言）。
- **屏幕排列记忆、插线自动连接、低延迟音频与 10-bit / HDR10**：按设备持久化锚点显示器与精确相对偏移 `(dx, dy)`，在画布或系统显示设置调整后自动回写，重连/唤醒自动贴边恢复；设置页支持「插入设备时自动连接」全局开关与单设备「设为仅手动连接」；下行系统音频（Core Audio Process Tap）采用 **5 ms** 低延迟切片、单 tap 禁用漂移补偿并异步解耦 Touch Bar FFT，局域网优先经独立 `'DA'` UDP 音频通道（含 1 帧前向冗余）传输；悬浮性能监控面板采用原生 `performDrag(with:)` 实现整卡流畅拖拽；应用内自动更新支持 2 小时周期检查、30 分钟节流唤醒/重开检查、`30s → 2m → 10m` 指数退避重试、跳过版本持久化以及徽标/菜单栏/一次性系统通知提醒；响应 `SetColorProfile (0x1A)` 在 `ITU_R_709_2` / `P3_D65` 与动态范围 `Sdr8Bit / Sdr10Bit / Hdr10Pq` 间无缝切换（支持 `DMVirtualDisplay` EDR 探针与硬件 `VTProfileLevel_HEVC_Main10_AutoLevel` + P010 `IdleFramePacer`，非 EDR 虚拟屏平滑降级为 `10-bit SDR`）。Touch Bar 动作路由已补齐「锁屏（`LockScreen`）」系统动作。

## 已知限制

- 扩展副屏直触默认侧重单指鼠标等价控制 + 双指滚动（支持四模式切换）；全键盘（HID Page `0x07` / Consumer `0x0C`）与独立多点触控板手势通过「键盘与触控板」模式提供（压感仍未接入产品端）。
- 采集尺寸与平板面板不一致时由设备端按比例缩放，默认 1:1 匹配协商分辨率。
