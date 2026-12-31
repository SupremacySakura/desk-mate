<div align="center">

# 桌伴副屏（DeskMate）

**开源跨平台扩展显示与反向控制工具，支持 USB 有线直连与私有局域网连接 —— 将鸿蒙（HarmonyOS）与 Android 手机/平板变成 macOS / Windows 的扩展副屏、数位板、键鼠控制台与双向音频设备。**

[![Website & Docs](https://img.shields.io/badge/官网与文档-GitHub%20Pages-0A59F7?style=flat-square)](https://supremacysakura.github.io/desk-mate/)
[![macOS](https://img.shields.io/badge/macOS-15%2B-111111?style=flat-square&logo=apple&logoColor=white)](./apps/macos-host)
[![Windows](https://img.shields.io/badge/Windows-10%2F11%20x64-0078D6?style=flat-square&logo=windows&logoColor=white)](./apps/windows-host)
[![HarmonyOS NEXT](https://img.shields.io/badge/HarmonyOS-NEXT%206.1%2B-0A59F7?style=flat-square)](./apps/harmonyos-client)
[![Android](https://img.shields.io/badge/Android-8.0%2B-3DDC84?style=flat-square&logo=android&logoColor=white)](./apps/android-client)
[![USB AOA](https://img.shields.io/badge/传输协议-USB--C%20AOA-9D193D?style=flat-square)](#系统架构)
[![Codec](https://img.shields.io/badge/视频编码-HEVC%20%2F%20H.264%20最高%20120Hz-2D7D5B?style=flat-square)](#核心特性)
[![Stack](https://img.shields.io/badge/技术栈-Rust%20%C2%B7%20GPUI%20%C2%B7%20Swift%20%C2%B7%20C%2B%2B20%20%C2%B7%20ArkTS%20%C2%B7%20Java-5A545E?style=flat-square)](#仓库结构)
[![License](https://img.shields.io/badge/开源协议-PolyForm%20Noncommercial%201.0.0-B9975B?style=flat-square)](./LICENSE)

简体中文 | [English](./README.en.md) | [官方宣传站与在线文档](https://supremacysakura.github.io/desk-mate/)

  <br />
  <b>📱 HarmonyOS NEXT 客户端已上架华为应用市场 —— 鸿蒙平板 / 手机用户可直接在华为应用市场搜索「桌伴副屏」安装，无需重签或安装 DevEco Studio。</b>

</div>

---

<div align="center">

<table>
  <tr>
    <td align="center" width="50%">
      <img src="./docs/assets/screenshot-host-ui.png" alt="桌伴副屏桌面主控工作台：Quiet Squircle 双栏极简界面与多设备空间拓扑画布" width="420" />
      <br />
      <sub><b>桌面主控工作台</b>：Quiet Squircle 双栏极简工作台，左侧展示「本机 / 在线 / 离线」设备与音频路由，右侧为多设备空间拓扑画布。</sub>
    </td>
    <td align="center" width="50%">
      <img src="./website/src/assets/screenshot-home-modes-phone.jpg" alt="桌伴副屏手机端工作模式首页：活跃主机、Vibe Coding、键盘与触控板、扩展副屏、镜像主屏与历史设备" width="420" />
      <br />
      <sub><b>客户端工作模式首页</b>：展示当前活跃主机、Vibe Coding、键盘与触控板、扩展副屏、镜像主屏快捷入口与已配对电脑列表。</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="./website/src/assets/screenshot-extended-display.jpg" alt="桌伴副屏平板端扩展副屏画面与性能浮窗：HEVC 10-bit、2488×1320、119.88 FPS" width="420" />
      <br />
      <sub><b>扩展副屏</b>：平板接收 macOS 桌面画面，顶部性能浮窗显示帧率、码率、丢帧、链路与解码耗时。</sub>
    </td>
    <td align="center" width="50%">
      <img src="./website/src/assets/screenshot-keyboard.jpg" alt="桌伴副屏平板端键盘与媒体控制界面：完整屏幕键盘、播放控制与亮度音量按钮" width="420" />
      <br />
      <sub><b>键盘控制</b>：完整屏幕键盘、系统修饰键、方向键，以及媒体播放、亮度和音量快捷控制。</sub>
    </td>
  </tr>
  <tr>
    <td align="center" colspan="2" width="100%">
      <img src="./website/src/assets/screenshot-trackpad.jpg" alt="桌伴副屏平板端触控板界面：单指移动、多指手势与底部左右键" width="420" />
      <br />
      <sub><b>触控板</b>：单指移动、多指手势与底部左右键，与键盘、Vibe 模式可在同一控制台中切换。</sub>
    </td>
  </tr>
</table>

</div>

---

## 为什么做 DeskMate？

DeskMate 是一款开源跨平台扩展显示与反向控制工具，支持 **USB 有线直连与私有局域网**，可将鸿蒙 / Android 手机与平板变成 **macOS 与 Windows** 的低延迟扩展副屏、压感数位板、键盘触控板控制台与双向音频设备 —— **画面、触控、音频及剪贴板数据在已连接设备之间直接传输，无需云端中转**。

在传输层上，DeskMate 同时提供 **USB Accessory (AOA)** 双向 Bulk 通道与经双向认证加密的 **私有局域网（含 IP-over-USB）** 通道，结合 **macOS（ScreenCaptureKit + VideoToolbox + CGVirtualDisplay）**、**Windows（DXGI Desktop Duplication + WGC + Media Foundation + Parsec VDD 虚拟屏）** 与移动端 **Rust / AVCodec / MediaCodec** 硬件解码，实现高帧率画面传输与跟手的反向触控体验。

---

## 核心特性

### v2.5.0 统一工作模式与能力边界

全端统一为 5 种工作模式（保留旧版配置键与搜索别名）；**Vibe Coding** 是「键盘与触控板」内的布局与快捷入口，不是第六个工作模式：

| 工作模式 | 输入/显示方向 | 当前支持与门禁状态 |
| --- | --- | --- |
| **扩展副屏** | 电脑 → 平板/手机画面（可反向触控与直画） | 四端可用（独立虚拟扩展屏 + 视频流） |
| **镜像主屏** | 电脑 → 平板/手机同步物理屏 | 四端可用（多物理屏支持指定镜像源） |
| **键鼠共享** | 电脑键鼠 → 平板/手机原生应用（有线 USB AOA 2.0 HID，无视频） | **受逐组合真机验证与独立授权门禁保护**：目前全部 4 个组合（`macOS × Android`、`Windows × Android`、`macOS × HarmonyOS NEXT`、`Windows × HarmonyOS NEXT`）均处于 **待真机** 状态，**尚未全局开放** |
| **键盘与触控板** | 手机/平板 → 电脑键鼠操控（通常无视频；含 **Vibe Coding** 布局） | 四端可用（有线/无线均可用） |
| **数位板** | 平板手写笔 → 电脑映射屏（无视频） | 平板端可用（手机端保持隐藏） |

- **能力边界说明**：无线/蓝牙 HID 本版仅完成可行性预研，**v2.5.0 不支持**；通用文件互传、图片剪贴板、单应用投屏、工作空间预设与电脑输入法桥接均不在本版已支持能力范围内（跨端剪贴板仅支持 UTF-8 纯文本）。
- **v2.5.0 新增体验与诊断增强**：
  - **六组设置与单项搜索**：设置分为「通用 / 连接 / 显示 / 输入 / 音频与协同 / 系统与诊断」，支持按旧称与技术词搜索直达具体设置并可返回来源页。鸿蒙平板双栏布局中，点选左侧分类即可切换右侧内容。
  - **本地脱敏诊断报告**：采用严格白名单脱敏，先预览后导出且预览与文件一致，不含设备名、IP/MAC、路径、配对码或输入内容，零自动上传。
  - **智能空闲补帧、性能偏好与分阶段归因**：支持「自动」阶梯补帧（`<1s` 目标 / `1–5s` 30 FPS / `5–30s` 10 FPS / `≥30s` 2 FPS，保留老用户固定策略）、5 档性能偏好（智能均衡 / 文字办公 / 低延迟 / 高画质 / 节能）+ 自定义，以及独立分阶段指标与 7 类证据归因（无样本显示「—」，不伪造数值）。
  - **全局默认与单设备偏好分离**：按稳定设备身份支持继承与单设备覆盖、无损迁移与回滚；「键鼠共享」长期授权存储与普通配置物理隔离。
  - **双二维码分离**：官方客户端下载码与本地无线配对码明确区分，提供离线安装说明并拒绝为无效地址或过期码生成二维码。

| 特性 | 说明 |
| --- | --- |
| **USB-C AOA 有线直连** | 全双工 USB Bulk 传输（`usb_byte_io` + `fd_byte_io`），零无线干扰、无网络环境也能随时开双屏甚至多屏办公。 |
| **局域网自适应画质与 IP-over-USB 高速链路** | 自动探测活跃 **IP-over-USB**（Windows 原生自带 **RNDIS / CDC NCM** 驱动，开启「USB 网络共享」即可免驱即插即用，并自动检测 Windows 防火墙 **公用 / Public** 配置文件的 `TCP 19820` / `UDP 19821–19822` 入站规则——提权时自动放行，非提权/便携运行时提供 **「一键放行防火墙」** 及 `--ensure-lan-firewall`；macOS 结合 IOKit USB 网卡与 `feth*` 虚拟 USB 网卡识别、原生支持 **CDC NCM**，并**内置用户态 RNDIS 后台服务 `DeskMateUsbNetHelper`**（不再依赖 TetherKit，一次管理员授权后以 `LaunchDaemon` 常驻后台并自动接管 RNDIS 设备，默认 **「仅副屏直连」** 仅配置子网 IP 而不改动默认网关或 DNS、可切换 **「共享手机上网」** 交给系统 DHCP 接管，同时自动避让第三方 TetherKit）；双端诊断界面展示本机网卡 / USB 网卡 IP 并自动跳过共享网络设备的 AOA 劫持；HarmonyOS 结合 `SIOCGIFCONF`、主动 USB ARP 邻居探测 `/proc/net/arp` 与 `@kit.NetworkKit` / `ohos.permission.GET_NETWORK_INFO` 增强纯 USB 共享发现（电脑关闭 Wi-Fi 亦可发现，连接超时后立即剔除不可达缓存 IP），提供 **`USB 共享网络`** 徽标与防抢占保护，且用户显式点击局域网 / USB-IP 连接优先于空闲或异常的 USB 链路）并按 **`IP-over-USB（最高 120 Mbps）> USB AOA > Wi-Fi LAN`** 仲裁；采用 UDP v2 多块小矩阵 FEC（`1260 B` 默认 Wi-Fi 友好分片 / Tailscale `1120 B` 分片、Auto FEC 对 `k >= 2` 的 P 帧保底 2 校验片、12 ms 乱序重组宽限窗、DSCP `CS4` 与 macOS `NET_SERVICE_TYPE_VI` QoS、NEON/SSSE3 SIMD FEC 与 4 块向量化 ChaCha20、微突发平滑 Pacing）；macOS 端采用事件驱动 LAN TCP 自管道 `poll()` 唤醒，HarmonyOS 端采用独立高优先级 UDP 收包线程与抖动感知 `LanFramePacer`（支持瞬时断链自动重连）。按有效丢包与抖动反馈（`jitter > 25 ms`、`×0.85` 降档、4 窗口恢复）动态调节码率，UDP 健康时恢复 IDR 直接经纯 UDP+FEC 发出（否则回退加密 TCP）。 |
| **无线重连** | 在鸿蒙或 Android 的无线会话中触发重连时，客户端重新验证已配对的电脑，按当前的分辨率、刷新率和画质偏好建立新会话。 |
| **macOS & Windows 双主控支持** | 共用 GPUI 工作台（`desktop/`），采用统一 **Quiet Squircle** 浅/深双色风格与极简双栏布局：左侧「本机 / 在线 / 离线」设备栏（握手精准识别并展示对应系统图标、实时 FPS、方位与自定义操作菜单，底部常驻刷新 / 设置 / 启停工具栏），右侧为无标题栏全出血多屏空间拓扑画布（支持屏幕卡片点选、整组拖动、实时 FPS 标注与悬浮「刷新拓扑」胶囊，左下角状态胶囊显示选中屏幕的分辨率与刷新率），点击设置进入居中双栏分类设置页。 |
| **多设备独立虚拟扩展屏 & HiDPI 快捷缩放** | 支持 **2 台及以上平板 / 手机同时接入**：macOS 自动创建独立 `CGVirtualDisplay`（预发布 3 档真 2x HiDPI 模式秒切不断流），Windows 结合 **Parsec VDD** 自动创建独立虚拟扩展屏并通过 Win32 `DisplayConfig` 仅对虚拟屏调节 DPI（绝不修改物理屏分辨率/DPI）；桌面端拓扑画布左下角胶囊与设备 `⋯` 菜单均支持 **较大文字 / 默认 / 更多空间** 3 档缩放并按设备记忆。 |
| **镜像主屏模式（热切换）** | 四端同步支持 **扩展副屏 / 镜像主屏 / 键盘与触控板** 不断链热切换：切入镜像后自动销毁虚拟扩展屏、将窗口回收至主屏并等比镜像物理显示器（多物理屏主机可在桌面端指定镜像源，无物理屏主机优雅拒绝），支持黑边防误触与物理屏坐标精确反向触控。 |
| **最高 120 Hz 硬编硬解 · 真 10-bit / HDR10 & 文字清晰** | 基于 `VideoToolbox` / `Media Foundation` 硬编与 `AVCodec` / `MediaCodec` 硬解 **HEVC / H.264**，支持设备端选择**输出分辨率**（自适应、常用预设 `720p–1600p` 与自定义宽高）、刷新率（`60 / 90 / 120 Hz`），以及不断流热更新的**画质模式（标准 / 文字清晰）**、**最高码率上限**（macOS 自动 `100 Mbps` / 手动最高 `150 Mbps`，静止 3 帧自动钳制至 `1 Mbps`）与 **10-bit / HDR（HEVC Main10 / P010）** 三档动态范围（`关闭 8-bit` / `10-bit SDR` / `真 HDR10 PQ`，任一端不支持自动无感回退 `8-bit`）；macOS 端固定 `PrioritizeEncodingSpeedOverQuality = true`、移除会引发多帧前瞻缓冲的 `DataRateLimits` 并采用 `AverageBitRate` + 150 ms 闭环 `Quality` 反馈（附单帧 P 帧 `> 4.5×` 突发即时降档保护）严格控码（编码延迟稳定在 ~9–11 ms），同时解耦独立 `.userInteractive` 编码队列（诊断日志与性能监控面板实时展示 `encMs`/`subMs`/`maxMs` 编码延迟），双移动端支持 LTPO 120 Hz 刷新率锁定；客户端全屏性能浮窗与诊断页实时展示 **Rx/Rd FPS、丢帧率、码率、位深/HDR 状态、USB 链路 RTT、硬解耗时与本机电量**。 |
| **数位屏直画 & 数位板模式（压感 / 倾角 / 悬停）** | 纯用户态免驱手写笔支持（macOS `CGEvent` 原生数位笔字段 / Windows 10 1809+ Win32 `CreateSyntheticPointerDevice` Windows Ink 通路；HarmonyOS NEXT 与 Android 平板全端支持 M-Pencil / Stylus）：在「扩展副屏 / 镜像主屏」画面上可直接以最高优先级落笔直画，支持 **450 ms 抬笔防误触保护窗（悬停自动续期）**、跨抬笔持久化掌压屏蔽与 HUD 一键 **「仅笔防误触」** 锁；平板端还可热切入零视频流 **数位板** 模式（自动销毁虚拟屏、深色 OLED 画布等比居中映射指定物理显示器，支持铺满切换与左右手可折叠 Multi-Profile ExpressKeys 快捷栏与编辑器）；双端客户端均支持 **自定义压感曲线**（`轻柔 / 线性 / 偏硬 / 自定义` 三次贝塞尔曲线与旁路本地实时试笔预览）与 **笔手并行双指画布手势**（双指缩放/平移/旋转在 Windows 优先直通原生 `PT_TOUCH`、macOS 映射平滑缩放，双指轻点撤销、三指轻点重做，扩展/镜像屏内置默认 **用笔后 10 秒内自动激活** 防误触门控，在数位板顶栏「压感 / 手势」入口与「设置 → 输入 → 数位笔与手写笔」可调；Windows 绘画软件请开启 Windows Ink / Tablet PC 模式，若目标软件以管理员运行主控端亦需提权）。 |
| **多模式反向触控 & 触屏游戏模式** | 直接在平板 / 手机屏幕上操作电脑：支持 **兼容手势映射**、**仅单点触控**、**虚拟妙控板 / 触控板**、**原生屏幕触控**（Windows 升级 `PT_TOUCH` 适配多屏负坐标与帧级触点对账防幽灵触点），Windows 端新增 **触屏游戏模式（卡牌/策略直控）**（单指跨屏绝对定位点击/拖拽、28/32 ms 按压保底、双指取消与防误切桌面），并适配桌面端四向拓扑映射。 |
| **平板外接键鼠映射（远程控电脑）** | HarmonyOS NEXT 与 Android 平板接入蓝牙/磁吸键盘与蓝牙/USB 鼠标后，在「扩展副屏 / 镜像主屏 / 键盘与触控板」下自动将物理按键（USB HID Page `0x07`）与原生鼠标事件（`InputKind::Mouse = 8`，支持绝对定位与相对位移模式、左/右/中/前进/后退 5 键、拖拽、多击计数与横纵滚轮，Android 8+ 相对模式支持 `requestPointerCapture()` 指针捕获）映射到 macOS（`CGEvent`）与 Windows（`SendInput`）。鸿蒙平板保留鼠标原生左键和滚轮事件，避免拖拽和滚动被识别为手指滑动。设置页「输入」分组支持开关、鼠标相对位移模式与 **Ctrl ↔ Cmd 互换**（适配 Mac 快捷键），切后台/断连/打开弹窗时自动发送 `ReleaseAll` 防卡键，配合局域网或 Tailscale 出门即可用平板键鼠远程操作电脑。 |
| **键盘与触控板模式 & 自定义 Touch Bar（热切换）** | 鸿蒙与 Android 双端均支持切换为独立「上键盘 + 下多点触控板」无感操控台与跨平台深色 OLED **Touch Bar**（支持实时歌词同步、12 频段频谱、最多 12 套自定义场景与 4–8 槽位可视化编辑器、按电脑前台应用 `350 ms` 防抖自动切换/手动钉选、组合快捷键/锁屏等系统动作/≤256B 短文本/修饰键锁定、粒子流光亮度/音量滑条与 `fn` 瞬切 `F1–F12`），顶栏支持「键鼠 / 键盘 / 触控 / Vibe」布局切换（有线/无线均可用）与统一「调校」抽屉（键位布局、指针/滚动倍率）：握手自动识别 macOS（`Cmd / Option`）与 Windows（`Ctrl / Win / Alt`）键帽及顶部功能快捷键，手机端自动横屏并内置 75 ms 击键掌压抑制、边缘防误触与可选按键轻振反馈；与「扩展副屏」模式之间不断开 USB 链路 热切换，macOS 优先直通原生 `Virtual HID` 并兼容降级至 `Quartz` 120 Hz 惯性滚动，Windows 内置纯用户态 `TrackpadEngine` 与 ScanCode/Consumer 注入引擎（双端均支持 `F13–F20` 无冲突听写键）。 |
| **Vibe Coding 布局（语音对讲麦克风 + AI 控制台）** | 位于「键盘与触控板 → **`Vibe`**」标签页（属于「键盘与触控板」内的布局，并非第六个工作模式），将手机或平板变成低延迟按住说话无线麦克风与 AI Agent 指令控制台（纯手机收音 + 电脑听写热键桥接，零端侧 ASR；内置 **豆包输入法 / Typeless / VoiceInk / macOS 听写 / Windows `Win+H` / Claude `/voice` / 自定义热键** 6 套预设）。**手机端**进入 `Vibe` 自动切换为**竖屏常驻分屏遥控布局**（切回 `键盘` / `触控` 自动恢复横屏）：顶部实时 RMS 波形与状态条 + 单行横向 8 键动作胶囊（一键展开 4×2 网格并在点击动作后自动收起），中部常驻触控板（支持单指移光标、轻点左键、轻点拖动、双指滚动/右键与底部物理左键按压/拖拽及右键，与键盘与触控板、扩展/镜像屏触控板模式一样默认跟随全局三/四指手势设置——支持三/四指轻扫、三指拖移及**三指轻点中键**，直触与数位板模式保留各自手势语义）+ 右侧窄单指快速滚轮条，底部核心控制条（`Esc`、`⌃C`、`↑`、`↓`、`↵`）与 PTT 语音垫常驻；**平板端**保持**横屏双栏工作台**，右栏中部同样内置常驻触控板（含底部物理左右键）与右侧窄单指快速滚轮条，方便在阅读 AI 回复与切换输入框焦点间无缝操作。防误触联动仅在按住 PTT 说话（`holding`）期间暂锁触控板、多指手势与滚轮，上滑锁定免提口述（`locked`）期间保持可用。支持 **长按说话**（`0 ms` 解除静音 + `40 ms` 前置触发 + 默认 `200 ms` 尾音保持，松手提交文本不回车）、**左滑取消**（可选附带 `Esc`）、**上滑锁定免提**（`取消 / 完成上屏 / 完成并发送 ↵`）、**右滑自动发送 `↵`**（延迟默认 `350 ms` 可调）；内置 3 套可编辑 8 槽位场景预设（`CLI Agent · Claude/Codex`、`IDE Agent · Cursor/VS Code`、`通用终端`），支持 HID 组合键与 `0x1D TextInput` UTF-8 Prompt 宏、按前台应用 `350 ms` 防抖自动切换/手动锁定与可视化弹窗编辑器。电脑端未安装虚拟麦克风驱动（`kMicControlFlagDriverUnavailable`）或关闭手机麦时，无缝降级为纯热键遥控模式（使用电脑自带麦/耳机）。鸿蒙端修改主键或修饰键后会即时刷新选中状态，动作面板随即使用新的配置。 |
| **双链路合并** | 桌面端在 USB 或局域网收到客户端握手后重新核对设备身份，匹配明确时合并到同一设备。设备能力相同的独立设备仍可分别使用。macOS 仅在完成会话协商的链路之间选择主链路。 |
| **电脑音频多设备路由 & 虚拟麦克风** | 通过 USB 有线或私有局域网双向传输超低延迟音频：下行将 macOS（Core Audio Process Tap 低延迟周期）或 Windows（WASAPI `EVENTCALLBACK` / `IAudioClient3`）系统音频按 **5 ms** 切片送到平板/手机播放，局域网优先经带 **1 帧前向冗余** 的独立 `'DA'` UDP 音频通道传输，移动端经 `AudioPcmRingBuffer` 自适应抖动缓冲（USB 12 ms / LAN 18 ms、PI 微重采样与无爆音欠载淡出）由 `OHAudio` / `AAudio` 低延迟输出并在诊断页展示只读音频延迟遥测；上行支持将平板/手机麦克风（请求通信采集模式与系统 AEC/NS，48 kHz 单声道 PCM）经 USB 或私有局域网变成电脑麦克风（macOS 内置双架构开源 HAL 插件「桌伴副屏麦克风 (DeskMate Mic)」一键引导安装，Windows 通过 WASAPI 桥接至 VB-Cable `CABLE Input`），仅在开启时按需申请普通麦克风权限（不做后台录音）且全模式独立可用；双桌面端支持**手机收音时自动切换系统默认麦克风并在停止/断连/休眠/退出时自动还原**（默认开启）。Windows 分别保存并还原默认录音设备和默认通信录音设备，双桌面端均保留用户会话中途的手动切换。 |
| **全链路 10-bit / HDR10 透传 & Display P3** | 支持在客户端「设置 → 显示与画质」切换 **色彩模式（自动 / 标准 sRGB / 广色域 P3）** 与 **10-bit / HDR（关闭 8-bit / 10-bit SDR / 真 HDR）**（`SetColorProfile 0x1A` 轻量重配，旧主机或硬件不支持时自动无感回退 8-bit）：macOS 支持 `DMVirtualDisplay` EDR 探针与 `VideoToolbox` Main10（含 P010 静止补帧）；双桌面端均可在「设置 → 显示与布局」自定义屏幕不活跃帧率（关闭 / `1–120 FPS` / 跟随副屏刷新率，macOS 默认 `60 FPS`、Windows 默认 `15 FPS`），持久化保存并不断流热生效，仅节制无新内容时的重复补帧，画面变化、光标与关键帧仍按活跃节奏处理；Windows 新增 `scRGB/PQ → P010` GPU 着色器与硬件 Main10 MFT，自动识别 MttVDD 系统 HDR 并在默认 Parsec VDD 下走 10-bit SDR；移动端探测 `OH_AVCapability` / `MediaCodec` Main10 并驱动 HDR Surface 渲染。 |
| **屏幕排列记忆 & 插线自动连接开关** | 双桌面端按设备持久化「锚点显示器 + 精确相对偏移 `(dx, dy)`」并同步回写系统显示设置中的手动拖拽，冷连、USB 重连、休眠唤醒与切模式后自动贴边恢复；桌面端新增「插入设备时自动连接」全局开关与单设备「设为仅手动连接」菜单（关闭后不自动发 AOA START、在左侧展示「待连接设备」按需手动连接），Android 端同步提供「USB 连接时自动唤起应用」开关避免纯充电/传文件被打断。 |
| **跨端文本剪贴板同步（USB / 私有局域网）** | macOS 与 Windows 桌面端支持在已连接设备之间通过 USB 或私有局域网直接同步 UTF-8 纯文本剪贴板（无需云端中转；双端均会向协商支持剪贴板能力的 USB 与 LAN 会话广播，Windows 基于 `AddClipboardFormatListener` 零轮询，macOS 仅在已协商连接时按需检查 `NSPasteboard`）；单条上限 64 KB（65,536 字节，超限弹出轻提示跳过），内置 1500 ms FNV-1a 防回环守卫，可在「设置 → 通用」开关。 |
| **平板 & 手机全端适配** | 手机端在连接前自动保持**竖屏**浏览，进入副屏画面后支持**横屏 / 竖屏 / 自动旋转**三档方向设置（默认横屏，全屏可拖拽停靠 HUD 悬浮栏支持一键翻转、一键切入「键盘与触控板」模式（按钮标签「触控板」）并自动同链路软重连，自动旋转带 600 ms 防抖）；鸿蒙与 Android 双端首页均采用**活跃主机主卡 + 可扩展工作模式卡片**与**折叠连接指引 / 最近主机记录**架构（平板横屏多列网格、手机竖屏独立垂直滚动），并同步支持**画面安全区**（横竖屏自动避让挖孔与手机四角 R 角，提供 **自动避让 / 对称居中 / 全屏铺满** 三档切换，并保持异比例分辨率等比居中显示），以及设备授权控制、自定义备注名、方位记忆与 Windows 系统托盘控制。 |
| **应用内签名自动更新** | macOS、Windows 主控端与 Android 客户端均支持直接从 GitHub Releases 检查更新（基于 `update-manifest.json` 的 **SHA-256 + Ed25519** 双重校验），支持可选 GitHub HTTPS 加速前缀；桌面端内置 **2 小时周期检查、唤醒/重开 30 分钟节流检查、`30s → 2m → 10m` 指数退避重试、跳过版本持久化** 与 **应用内徽标 / 菜单栏或托盘提示 / 一次性系统通知** 多入口触达。Windows 绿色目录直接原地替换、`%ProgramFiles%` 受保护目录自动一次性 UAC 提权更新并同步卸载注册表 `DisplayVersion`（免重装驱动、普通权限重启），macOS 免触发 Quarantine 隔离，Android 通过 JNI 验签与 `PackageInstaller.Session` 原地升级（自动检查默认关闭，仅按需申请安装未知应用权限）。macOS 的更新徽标和安装入口仅针对当前可安装的版本，点击系统更新通知可直接打开「设置 → 系统」。 |
| **休眠唤醒自愈、菜单栏常驻与 5 类诊断** | 双端主控（`willSleep/didWake` 1.5 s 防抖、`WM_POWERBROADCAST` 1.2 s 防抖）识别系统休眠后不再误报意外断连，唤醒自动清理过期 USB 句柄、探测并重建 Parsec VDD 虚拟屏与 HiDPI/多屏拓扑偏好；macOS 端关闭主窗口后自动退出程序坞并常驻顶部菜单栏图标（提供状态摘要与快捷控制），并在锁屏亮屏期间保持实时推流方便单屏触控平板解锁（仅系统息屏/休眠时暂挂推流保活 USB）；跨平台共享归因引擎支持 **Windows 缺 WinUSB / 端口被占用（adb·hdc·手机助手）/ 待授权 / 疑似不支持 AOA / 仅充电线** 5 类人话提示，并支持四端（macOS / Windows / HarmonyOS / Android）零权限一键复制结构化诊断摘要。 |
| **隐私与权限边界** | 支持 USB 有线直连与私有局域网连接。画面、触控、音频及剪贴板数据在已连接设备之间直接传输，无需云端中转。Android 应用内更新按用户设置访问 GitHub Releases 或自选镜像。移动端仅声明必要权限：HarmonyOS（`INTERNET`、`GET_NETWORK_INFO`、`VIBRATE`、`KEEP_BACKGROUND_RUNNING`、按需 `MICROPHONE`）与 Android（网络/多播用于局域网发现与直连，相机用于扫码配对，按需 `RECORD_AUDIO` 与 `REQUEST_INSTALL_PACKAGES`，前台保活与振动）。 |

macOS 工作台中，右键在线设备可在镜像模式设置「镜像源」，或在数位板模式设置「映射屏」。两者都可跟随主屏或指定物理显示器，选择按设备记忆。已配对设备的右键菜单也可在仅手动连接和自动连接之间切换。触控模式和多指手势在「设置 → 触控」调整，USB 路由在「设置 → 连接」调整。

---

## 系统架构

DeskMate 采用 **Rust 单栈核心 + 薄原生平台桥**：线缆协议、会话状态机、发送调度器、恢复逻辑、LAN 传输/加密/FEC 与移动端会话运行时已统一收敛到零外部依赖的 Rust 工作区 [`rust/crates/`](./rust/crates)（`deskmate-protocol`、`deskmate-transport`、`deskmate-mobile-engine`）。四端不再保留双轨 C++ 核心（旧 `core/`、`apps/common/` 与旧移动引擎 C++ 已退役删除）：

- **桌面双端 Host**：经 `deskmate-cabi` 导出的 C ABI（`deskmate_cabi.h`）与 `cpp/include/deskmate/` 下零逻辑 header-only C++20 facade 调用 Rust 静态库；macOS / Windows 原生 C++/ObjC/Swift 层只负责 ScreenCaptureKit / VideoToolbox / CGVirtualDisplay / libusb 与 DXGI / Media Foundation / Parsec VDD / WinUSB 等系统交互，UI 为 GPUI。
- **HarmonyOS 客户端**：ArkTS UI 通过仅含 `napi_init.cpp` 的薄 N-API 桥 `libdeskmate_device.so` 调 `deskmate-ohos-ffi` 的 `MobileSessionRuntime`（`dm_ohos_runtime_v1`），解码与窗口生命周期由 Rust 驱动 OH_AVCodec / OHNativeWindow。
- **Android 客户端**：Java UI 通过 `libdeskmate_android_ffi.so` 的纯 Rust JNI（63 个 native 方法）直接驱动 `MobileSessionRuntime` 与 `MediaCodec` Surface 解码。

```text
┌────────────────────────────────────────────────────────────────────────────┐
│    macOS Host (apps/macos-host)    │   Windows Host (apps/windows-host)    │
│  GPUI · CGVirtualDisplay        │ GPUI · Parsec VDD / MttVDD     │
│  ScreenCaptureKit + VideoToolbox   │ DXGI Duplication + Media Foundation   │
└────────────────────────────────────┴───────────────────────────────────────┘
                       │  C++20 facade (deskmate-cabi/cpp) + C ABI
                       ▼
┌────────────────────────────────────────────────────────────────────────────┐
│      Rust 核心 (rust/crates) · deskmate-cabi / deskmate-mobile-engine       │
│      32B 协议头 · Host/DeviceSession · 发送调度器 · IDR 恢复 · LAN FEC/加密  │
│      MobileSessionRuntime（USB/LAN 会话 · 抢占 · 输入 · 剪贴板 · 麦克风）    │
└────────────────────────────────────────────────────────────────────────────┘
             ▲ 薄 N-API / 纯 Rust JNI            │ USB-C AOA / 私有 LAN (TCP/UDP)
             │                                   ▼
┌──────────────────────────────┐  ┌──────────────────────────────────────────┐
│ HarmonyOS (薄 libdeskmate_   │  │ Android (libdeskmate_android_ffi.so 纯    │
│  device.so → libdeskmate_    │  │ Rust JNI + MobileSessionRuntime +        │
│  ohos_ffi.a + MobileRuntime) │  │ MediaCodec Surface)                      │
└──────────────────────────────┘  └──────────────────────────────────────────┘
```

---

## 快速上手（使用指南）

> **💡 觉得手动编译太复杂？**
> 推荐直接下载下方对应平台的预编译安装包；若需从源码定制，也可以把本仓库地址（`https://github.com/SupremacySakura/desk-mate`）交给你的 AI 编程助手（如 **Antigravity**、**Claude Code**、**Cursor**、**Codex**）协助拉取构建。
>
> **📱 鸿蒙用户看这里**：HarmonyOS NEXT 客户端 **已上架华为应用市场**，直接在 **华为应用市场** 搜索 **「桌伴副屏」** 即可一键安装，无需手动重签，也无需安装 DevEco Studio。

### 方式一：直接下载预编译安装包（推荐）

前往 [**官网下载中心**](https://supremacysakura.github.io/desk-mate/#download)（支持切换国内加速线路与核对 SHA-256）或 [**GitHub Releases**](https://github.com/SupremacySakura/desk-mate/releases/latest) 获取对应平台安装包：

1. **macOS 端（Apple Silicon：`DeskMate-v*-macos-arm64.dmg`；Intel：`DeskMate-v*-macos-x86_64.dmg`，均需 macOS 15.0+）**
   - **Homebrew 一键安装（推荐 · 免隔离弹窗）**：官方 Cask 自动匹配当前可用架构并跳过 Gatekeeper 隔离提示：
     ```bash
     brew install --cask --no-quarantine SupremacySakura/tap/deskmate
     ```
   - **DMG 手动安装**：双击打开 `.dmg`，按窗口引导将 **桌伴副屏.app** 拖入 **Applications（应用程序）**（镜内附带 `首次打开说明.txt`，已内置 `libusb`，**无需安装 Xcode 或 Homebrew**）。
   - 由于安装包使用本地临时签名（未经 Apple 公证），通过 DMG 安装后首次启动如遇「已损坏 / 无法验证开发者」提示，在终端运行一次下方命令解除隔离即可：
     ```bash
     xattr -dr com.apple.quarantine "/Applications/桌伴副屏.app"
     ```
2. **Windows 端（推荐：`DeskMate-v*-windows-x64-setup.exe`；绿色便携版：`DeskMate-v*-windows-x64.zip`）**
   - **一体化安装器（推荐，`DeskMate-v*-windows-x64-setup.exe`）**：双击运行中文安装向导，自动完成主程序安装、可选开机自启与 **Parsec VDD 虚拟屏驱动**静默安装（若已安装则自动跳过；卸载默认保留驱动），并同步内置 `drivers\` 工具集。
   - **绿色便携版（`DeskMate-v*-windows-x64.zip`）**：面向高级用户保留的免安装压缩包，解压后直接双击**`桌伴副屏.exe`**，内含完整 `drivers\` 目录。
   - ⚠️ **Windows 首次使用说明**：**不再强制安装 AOA / WinUSB / UsbDk 驱动**——推荐在手机/平板中开启「USB 网络共享」走免驱 IP-over-USB 或直接通过私有局域网连接；仅在使用传统 USB AOA 有线直连模式时才需按下方 **[步骤 1](#步骤-1可选绑定-usb-aoawinusb驱动与排查端口占用)** 绑定 WinUSB 驱动。**Parsec VDD 仅在需要独立扩展虚拟屏时安装**（仅镜像主屏或「键盘与触控板」「数位板」等无视频模式可不装，见 **[步骤 2](#步骤-2按需安装-parsec-vdd-创建独立虚拟扩展屏)**）。
3. **Android 端（`DeskMate-v*-android.apk`）** *（下载即装）*
   - 直接下载 `.apk` 到 Android 8.0+ 平板或手机安装即可使用（内置 `arm64-v8a` 真机与 `x86_64` 架构，无需配置 Android Studio 或开启 USB 调试）。
   - **正式签名迁移提示**：自 `v2.3.0` 起 Android 官方安装包启用固定 Release 签名密钥；若此前安装的是 `v2.2.0` 及更早的临时调试签名包，首次升级前请先手动卸载旧版一次，此后即可通过应用内更新平滑覆盖升级。
4. **鸿蒙端（HarmonyOS NEXT）**
   - **华为应用市场直接安装（推荐）**：HarmonyOS NEXT 客户端 **已上架华为应用市场**。鸿蒙平板 / 手机用户可直接前往 **华为应用市场** 搜索 **「桌伴副屏」** 一键安装，无需手动重签，也无需安装或配置 DevEco Studio。
   - **开发者 / 离线备选（`DeskMate-v*-harmonyos-unsigned.hap`）**：HarmonyOS NEXT 系统**不支持直接安装未签名的 `.hap`**；提供未签名包是为了省去安装 DevEco Studio 与编译 C++ 原生代码的步骤。
   - 需要重签时，请使用你自己的华为调试证书（绑定设备 UDID），通过 `hap-sign-tool` 或常用鸿蒙重签工具重签后 `hdc install` 安装，或直接按下方「方式二」在 DevEco Studio 中一键运行安装。

---

## Windows 端首次配置指南（按需配置）

Windows 的驱动要求取决于连接与工作模式：**使用免驱 IP-over-USB（USB 网络共享）或私有局域网时无需绑定 WinUSB**（仅传统 USB AOA 直连模式需要）；**使用独立扩展虚拟屏时需要安装 Parsec VDD**（仅镜像主屏或「键盘与触控板」「数位板」等无视频模式可不装）：

### 步骤 1（可选）：绑定 USB AOA（WinUSB）驱动与排查端口占用

> **推荐优先使用免驱 USB 共享网络**：Windows 原生自带 RNDIS 与 CDC NCM 驱动。在手机/平板上开启 **「USB 网络共享」** 后即可直接通过高速 **IP-over-USB** 连接，**无需下载或绑定任何 AOA / WinUSB / UsbDk 驱动**。仅当您希望走传统 USB AOA 通道时才需要执行以下可选步骤。

Windows 默认不会为手机切换至 Android Open Accessory（AOA）配件模式后的接口绑定 `WinUSB` 驱动，导致 `libusb` 无法读取 USB Bulk 通道（仅影响传统 AOA 模式）：

1. **推荐（工作台一键绑定）**：用 USB-C 数据线连接手机/平板，打开 Windows 版 `桌伴副屏.exe` 与设备端 `桌伴副屏`（设备弹出配件权限时点**允许**）。工作台检测到 `18D1:2D0x` 缺少 WinUSB 时会自动弹出提示条，直接点击 **「一键绑定 WinUSB」** 并确认管理员授权即可通过内置独立助手 **`drivers\wdi-bind.exe`**（基于 `libwdi`，LGPL-3.0）静默完成绑定（严格限定 `18D1:2D00..2D05` / `Interface 0` 白名单，不误改 `12D1:5000` HDC 或 MTP 接口）。
2. **USB 端口冲突自动检测与一键关闭**：若后台存在 **`adb.exe`**、**`hdc.exe`** 或 **华为手机助手（`HiSuite` 等）** 占用 USB 接口，工作台会在连接受阻时直接指明冲突进程名并提供 **「一键关闭」** 按钮（优先优雅停服，关闭后自动复检 IDE 是否重启进程）。
3. **高级手动兜底（Zadig / UsbDk）**：压缩包仍保留 **`drivers\zadig-2.9.exe`**（可在「设置 → 环境与驱动」点击 `Zadig` 打开），手动勾选 `Options → List All Devices` 后仅为 **`18D1:2D00` / `18D1:2D01`（Interface 0）** 安装 **WinUSB**；也可安装 [**UsbDk**](https://github.com/daynix/UsbDk/releases) 过滤驱动。
4. 配置完成后在 DeskMate **「设置 → 环境与驱动」** 确认 **USB AOA 驱动** 与 **USB 端口占用** 状态均为绿色就绪。

### 步骤 2（按需）：安装 Parsec VDD 创建独立虚拟扩展屏

Windows 没有像 macOS `CGVirtualDisplay` 那样的系统级用户态虚拟显示器接口；若你需要创建**独立扩展虚拟屏**，须安装虚拟显示器驱动（**镜像主屏**或**「键盘与触控板」「数位板」等无视频模式**可不装）。缺少该驱动时 DeskMate 不会静默劫持或镜像主屏，仅支持手动选择电脑已有的物理显示器。

1. 直接双击压缩包内置的 **`drivers\parsec-vdd-0.45.0.0-setup.exe`**（或在 DeskMate 工作台点击 **「安装驱动」**；也可前往 [**Parsec VDD Releases**](https://github.com/nomi-san/parsec-vdd/releases) 下载安装最新版）安装 **Parsec Virtual Display Driver**（具备微软 WHQL 正式签名，**无需开启 Windows 测试模式**；同时也兼容 **MttVDD / Virtual Display Driver**）。
2. 安装完成后，**不需要手动打开或常驻 `ParsecVDisplay` 界面程序**（请关闭手动打开的 ParsecVDisplay 托盘，避免与 DeskMate 争抢虚拟屏索引）。
3. **全自动生命周期管理**：
   - 当手机/平板接入并完成握手后，`桌伴副屏.exe` 会直接通过驱动 IOCTL 通知 Parsec VDD **自动创建**一块独立虚拟扩展屏，并匹配手机/平板分辨率与刷新率；
   - 自动将虚拟屏错开排布在你已有物理显示器的指定方位（**绝不抢占你电脑原有的真实显示器**）；
   - 当设备断开或退出 DeskMate 时，自动移除该虚拟显示器并保持桌面干净。
4. 打开 DeskMate **「设置 → 系统环境与驱动」**，确认 **「虚拟显示器驱动」** 一栏显示为 **「Parsec VDD 已就绪」**（绿色）。

自动扩展时，每条连接会保留原虚拟屏；接入平板时会将该显示器组合设为「扩展」（仅拆离平板对应的虚拟屏，物理屏之间原有的复制关系保持不变，断开平板后系统恢复原有物理屏配置）。屏幕暂时消失时，DeskMate 等待原目标恢复，并在确认独立扩展后恢复画面和反向触控。手动选择已有虚拟屏时，可按协商规格调整分辨率、刷新率和缩放。

---

### 方式二：从源码编译安装

#### 环境要求

- **Mac 端**：macOS 15.0+、Xcode 命令行工具（`xcode-select --install`）、Rust stable 工具链（用于构建 `desktop-core/` 与 `apps/macos-host/UsbNetHelper-rs/`）、Homebrew 安装 [`libusb`](https://formulae.brew.sh/formula/libusb)
- **Windows 端**：Windows 10/11（x64）、Visual Studio 2022（C++ 桌面开发与 Windows SDK 10.0.22621+）、CMake 3.20+、Ninja、Rust stable MSVC 和 libusb 1.0.30 源码。
- **Android 设备端**：Android SDK 35 与 NDK 27+（离线脚本不依赖 Gradle / Maven 网络），支持数据传输的 USB-C 数据线
- **鸿蒙设备端**：HarmonyOS NEXT（`compatibleSdkVersion 6.1.1(24)` / `targetSdkVersion 26.0.0`）、**DevEco Studio**（仅从源码构建与签名安装客户端 `.hap` 时需要）、支持数据传输的 USB-C 数据线
  > 普通用户无需安装 DevEco Studio：直接在 **华为应用市场** 搜索 **「桌伴副屏」** 即可安装客户端（见上方「方式一」）。

#### 第一步：克隆仓库并构建桌面主控端

- **macOS Host（`apps/macos-host`）**：
  ```bash
  git clone https://github.com/SupremacySakura/desk-mate.git
  cd desk-mate

  brew install libusb
  cd apps/macos-host
  make app        # 或 `make dmg` 打出内置 libusb 的离线 .dmg
  open ../../dist/macos/桌伴副屏.app
  ```
  > **提示**：`Makefile` 会自动通过 `brew --prefix libusb` 探测路径，兼容 Apple Silicon（`/opt/homebrew`）与 Intel（`/usr/local`），必要时可用 `LIBUSB_PREFIX=...` 或 `ARCH=x86_64` 手动覆盖。如需使用固定自签名代码签名证书替代临时签名（配合应用内更新减少重新授权频率），可运行一次 `bash apps/macos-host/scripts/create-self-signed-cert.sh` 并在钥匙串中信任 `DeskMate Local Signer`。

- **Windows Host（`apps/windows-host`）**：
  ```powershell
  rustup toolchain install stable-x86_64-pc-windows-msvc
  powershell -ExecutionPolicy Bypass -File apps/windows-host/build-portable.ps1 -LibusbSource C:\dm\libusb-1.0.30
  ```

#### 第二步：构建并安装移动客户端

Android 客户端生产构建已切换为纯 Rust `libdeskmate_android_ffi.so`（JNI 由 `deskmate-android-ffi/src/jni_bridge.rs` 原生导出，运行时统一走 `MobileSessionRuntime`）；鸿蒙端详情与进度见 [ADR-0012](docs/adr/0012-unified-rust-core-and-mobile-migration.md#当前实施状态)、[Android 构建](apps/android-client/README.md#纯-rust-运行时) 与 [鸿蒙构建](apps/harmonyos-client/README.md#构建)。

- **Android 客户端（`apps/android-client`）**：
  ```bash
  # 离线编译并签名生成 app/build/outputs/apk/debug/app-debug.apk
  ANDROID_HOME=~/Library/Android/sdk NDK=~/Library/Android/sdk/ndk/27.2.12479018 \
    bash apps/android-client/package_apk.sh
  adb install -r apps/android-client/app/build/outputs/apk/debug/app-debug.apk
  ```
- **HarmonyOS NEXT 客户端（`apps/harmonyos-client`）**：
  1. 使用 **DevEco Studio** 打开 [`apps/harmonyos-client`](./apps/harmonyos-client)。
  2. 用 USB 数据线连接你的鸿蒙平板或手机（确保设备已开启开发者模式 / USB 调试）。
  3. 在 DevEco Studio 中配置个人调试签名（**File → Project Structure → Signing Configs**）。
     > **注意**：请勿将个人的 `signingConfigs` 提交进 `apps/harmonyos-client/build-profile.json5`。
  4. 点击 **Run (`entry`)**，将 DeskMate 安装到你想作为副屏使用的每台鸿蒙设备上。

#### 第三步：本地打包产物存放目录约定

所有本地编译打包后的最终安装包统一存放在 `dist/<platform>/` 下（切勿放在仓库根目录），中间编译缓存留在各端 `build/` 目录：

| 平台 | 最终交付目录 | 典型产物 | 中间构建目录 |
| --- | --- | --- | --- |
| **Windows Host** | `dist/windows/` | `桌伴副屏.exe`、`DeskMate-v*-windows-x64-setup.exe`、`DeskMate-v*-windows-x64.zip` | `build/` 或 `apps/windows-host/build/` |
| **macOS Host** | `dist/macos/` | `DeskMate-v*-macos-*.dmg`、`DeskMate-v*-macos-*.zip` | `apps/macos-host/build/` |
| **Android Client** | `dist/android/` | `DeskMate-v*-android-debug.apk` | `apps/android-client/app/build/` |
| **HarmonyOS Client** | `dist/harmonyos/` | `DeskMate-v*-harmonyos-*.hap` | `apps/harmonyos-client/entry/build/` |

#### 第四步：完成系统权限与驱动准备

- **macOS**：按界面引导授予 **屏幕录制权限**（用于 `ScreenCaptureKit`）与 **辅助功能权限**（用于反向触控；在主窗口点 **「一键获取」**，覆写重编后如失效点 **「重置旧授权」**）。
- **Windows**：按需完成上方 **[Windows 端首次配置指南](#windows-端首次配置指南按需配置)**（使用独立扩展虚拟屏时安装 **Parsec VDD**；仅传统 USB AOA 直连模式需要绑定 **WinUSB**），并在 DeskMate **「设置 → 系统环境与驱动」** 确认对应项就绪。

#### 第五步：连接一台或多台设备作为副屏

1. 在平板或手机上打开 **DeskMate** 应用。
2. 用 USB 数据线将一台或多台设备接入电脑。
3. 当设备屏幕弹出 **「是否允许访问 USB 配件」** 时点击 **允许**。Android 客户端获准后才读取主机序列号。
4. 桌面端会自动为每台设备创建匹配其分辨率与刷新率的 **独立虚拟显示器**，并按空闲方向无重叠排布（右 / 左 / 下 / 上）。
5. 将窗口拖入副屏即可开始使用；点击左侧 **拓扑布局图** 或设备卡片上的 **「右侧 / 左侧 / 上方 / 下方」** 按钮可随时调整屏幕位置。

---

## 反向触控输入模式说明

可在桌面端 **「设置 → 触控输入」** 或 Windows 托盘中随时切换：

| 模式 | 说明 |
| --- | --- |
| **兼容手势映射** *（默认）* | 单指点击 / 拖动 / 移动指针；双指滚动 / 右键轻点 / 捏合缩放；macOS 支持三指/四指调度中心与空间切换（`⌃←/→/↑/↓`），Windows 通过 `SendInput` 映射快捷键与滚轮。 |
| **仅单点触控** | 只保留单指点击与长按拖动，屏蔽多指手势，适合手写或单一控件操作，避免误触系统快捷键。 |
| **虚拟触控板（实验性）** | 将设备屏幕作为相对移动触控板使用，支持长按后拖动锁存；所有触控板表面（含键盘与触控板、Vibe 手机/平板内嵌触控板及扩展/镜像屏触控板模式）统一跟随全局三/四指手势设置（默认开启），支持三/四指轻扫、三指拖移及三指轻点中键（直触与数位板模式保留各自手势语义）；macOS 在具备 Virtual HID 权限时直通 `IOHIDUserDevice`。 |
| **触屏游戏模式（卡牌/策略直控，Windows）** | 专为卡牌 / 策略游戏打造：无需鼠标先移至副屏即可在副屏内单指跨屏绝对定位点击与拖拽，内置 28/32 ms 按压保底、24 ms 双指防误触与右键取消机制、高分屏滚轮死区，并屏蔽三/四指系统快捷键防误切桌面。 |
| **原生屏幕触控（实验性）** | 直接透传多点触控坐标：macOS 通过 `IOHIDUserDevice`（未签名时自动回退兼容手势），Windows 通过 Win32 `CreateSyntheticPointerDevice(PT_TOUCH)` 适配多屏负坐标与帧级触点对账原生注入。 |

---

## 退出 macOS Host

- **停止串流服务**：在 macOS 主窗口点击 **「停止串流服务」** 时，主机会先向每个活动会话发送 `PeerDisconnected` 通知并限时等待 USB 写入完成后再释放链路；已连接的 Android 客户端会在所有工作模式下退出当前模式并返回首页。
- **退出应用**：在 macOS 菜单栏的应用菜单或顶部状态栏图标菜单中选择 **退出桌伴副屏**，或按 **⌘Q**（关闭主窗口后会自动退出程序坞并常驻顶部菜单栏）。
  退出时会完成界面偏好保存，并恢复本次会话自动切换过的系统默认麦克风。

---

## 命令行参数与自动化测试

### macOS Host CLI

```bash
./dist/macos/桌伴副屏.app/Contents/MacOS/DeskMate --list-displays
./dist/macos/桌伴副屏.app/Contents/MacOS/DeskMate --smoke-test
```

### Windows Host CLI（`桌伴副屏.exe`）

```powershell
.\桌伴副屏.exe --list-monitors
.\桌伴副屏.exe --codec hevc --fps 60
.\桌伴副屏.exe --headless
```

### 运行自动化测试

```bash
# 1. 运行 Rust 工作区测试与链接 Rust 静态库的 C ABI / C++20 facade / 会话 / LAN 测试
make test

# 2. 运行 Android 全部纯 Java 逻辑测试（JDK 17，20 个测试类）
bash apps/android-client/tests/run_java_tests.sh

# 3. 编译 macOS Host 并运行打包契约与多设备 USB 桥接单元测试
make -C apps/macos-host test
```

---

## 仓库结构

```text
desk-mate/
├── rust/                      # 四端统一 Rust 工作区：deskmate-protocol / transport / mobile-core / mobile-engine / cabi / android-ffi / ohos-ffi
├── tests/cpp/                 # 链接 deskmate_cabi 静态库的 C ABI、协议、会话与 LAN C++ 测试
├── desktop-core/              # 桌面双端共享 Rust C-ABI 静态库：窗口回弹、多屏拓扑、触控板与多指手势引擎
├── apps/
│   ├── macos-host/            # macOS 原生后端（ScreenCaptureKit、VideoToolbox、CGVirtualDisplay、libusb + C ABI facade）
│   ├── windows-host/          # Windows 主控端（C++ 后端 + C ABI facade、Parsec VDD、DXGI、Media Foundation、WinUSB）
│   ├── harmonyos-client/      # HarmonyOS NEXT 客户端（ArkTS UI + 薄 N-API 桥 napi_init.cpp 调 Rust MobileSessionRuntime）
│   └── android-client/        # Android 客户端（Java UI + 纯 Rust JNI libdeskmate_android_ffi.so）
├── website/                   # 官方中文宣传站与在线文档门户（Astro + Starlight）
├── docs/
│   ├── assets/                # README 展示图片等资源
│   ├── architecture.md        # 四端工程架构与平台边界
│   ├── protocol.md            # 详细线缆格式、Session API 与 Golden Vectors 协议规范
│   ├── ui-design.md           # UI 设计与动效 skills 使用规范
│   ├── verification.md        # 当前验证入口与证据边界
│   └── adr/                   # 架构决策记录（ADR）
├── testdata/golden/           # 独立生成的二进制协议 Golden 测试向量
├── GLOSSARY.md                # 项目领域术语表
├── CMakeLists.txt             # CMake 构建入口（Windows Host 与 CTest 契约测试）
└── Makefile                   # Rust 工作区与 C ABI / C++20 facade 测试入口
```

---

## 常见问题排查

局域网或 USB 共享网络推流期间，主机持续发送新画面却收不到 UDP 接收进展时，DeskMate 会尝试通过 TCP 恢复画面，之后再尝试切回 UDP。链路切换可在性能面板查看。详见 [LAN 视频恢复](docs/lan-protocol-v2.md#重组恢复与码率)。

- **测试 USB AOA 有线直连**时，请先关闭移动设备的「USB 网络共享」，再重新插线。若配件已接入但会话卡住，可在移动端首页选择「重新连接 USB」重新打开配件。
- **Windows：手机点允许后仍显示等待接入，或一直卡在协商 / 没出画面**
  若使用传统 USB AOA 模式，请按 **[步骤 1（可选）：绑定 USB AOA（WinUSB）驱动与排查端口占用](#步骤-1可选绑定-usb-aoawinusb驱动与排查端口占用)** 在工作台点击 **「一键绑定 WinUSB」**（或使用 **Zadig** 手动为设备的 `18D1:2D00` / `18D1:2D01` Interface 0 绑定 **WinUSB**，也可安装 **UsbDk**），并彻底退出后台占用 USB 的 `hdc`、`adb` 或手机助手程序；若不想绑定驱动，推荐开启手机「USB 网络共享」走免驱 IP-over-USB 或使用私有局域网连接。
- **Windows：连接后手机只显示电脑已有屏幕或全黑，没有扩展出新屏幕**
  请确认已安装 **[Parsec VDD](#步骤-2按需安装-parsec-vdd-创建独立虚拟扩展屏)** 并在 DeskMate **「设置 → 系统环境与驱动」** 显示为绿色；若手动开启了 `ParsecVDisplay` 窗口，请关闭它后重新插拔设备让 DeskMate 自动创建虚拟屏。若是双显卡（Optimus，核显 + 独显如 MX130）笔记本，Host 已内置 `dxgi1 → dxgi0 → 严格 WGC` 自动降级自愈；如仍反复无帧，请在 Windows「图形设置」中将 **`桌伴副屏.exe`** 设为 **「节能（核显）」** 后重试。
- **连接后一直停在「等待设备确认」（`awaiting_client_hello`）**
  电脑已识别 USB 接口，仍在等待移动端握手。请解锁手机或平板，保持 **桌伴副屏** 在前台，有 USB 配件授权弹窗时点 **允许**。如果鸿蒙端既没有弹窗也没有 USB 有线入口，请先关闭「USB 网络共享」，再拔下并重新插入数据线。电脑上的「重新握手」不会让系统重新枚举 USB 配件。
- **macOS：已显示「正在发送画面」，但设备侧无画面或黑屏**
  检查 Mac **系统设置 → 隐私与安全性 → 屏幕录制与系统音频录制** 中是否勾选了 `DeskMate`；若刚重新授权或重编应用，请重启 DeskMate 再试。
- **macOS：诊断中显示收到触控事件，但 Mac 光标无响应**
  检查是否开启了 **「平板触控回传」** 开关，并点击 **「一键获取」**（若重新编译覆盖过 `.app`，建议点 **「重置旧授权」** 后重新勾选辅助功能）。
- **强制退出 Host 后设备停留在 USB 配件模式**
  拔下 USB 数据线重新插一次即可恢复为常规 HDC / MTP 传输模式。

---

## 参与贡献与技术文档

- 官方中文宣传站与在线文档：[supremacysakura.github.io/desk-mate](https://supremacysakura.github.io/desk-mate/)
- 工程架构与四端平台说明：[docs/architecture.md](./docs/architecture.md)
- 协议与线缆格式规范：[基础协议](./docs/protocol.md) · [私有局域网协议](./docs/lan-protocol-v2.md)
- Pro 显示体验设计文档（镜像主屏 / 文字清晰度 / HiDPI 快捷缩放）：[docs/pro-display-design.md](./docs/pro-display-design.md)
- 数位板与压感笔设计文档（数位屏直画 / 数位板模式）：[docs/drawing-tablet-design.md](./docs/drawing-tablet-design.md)
- UI 设计与动效 skills 使用规范：[docs/ui-design.md](./docs/ui-design.md)
- 自动化验证、真机排障与性能测量：[docs/verification.md](./docs/verification.md)
- macOS Host 开发与调试说明：[apps/macos-host/README.md](./apps/macos-host/README.md)
- Windows Host 驱动、构建与设计说明：[apps/windows-host/README.md](./apps/windows-host/README.md)
- HarmonyOS 客户端说明：[apps/harmonyos-client/README.md](./apps/harmonyos-client/README.md)
- Android 客户端说明：[apps/android-client/README.md](./apps/android-client/README.md)
- 领域术语表：[GLOSSARY.md](./GLOSSARY.md)

欢迎提交 Issue 与 Pull Request，一起完善 **macOS / Windows / HarmonyOS / Android** 全平台有线副屏体验！

---

## 开源与使用协议

本项目采用 **[PolyForm Noncommercial License 1.0.0](./LICENSE)**（`Copyright (c) 2026 SupremacySakura`）：

- **个人自用与非商业用途免费**：允许在个人学习、自用及非商业场景下免费使用、研究、修改与非商业分发。
- **商用需提前授权**：任何商业用途（包括但不限于商业软件分发、商业产品集成、SaaS 服务或企业商业经营使用）均须事先获得作者（`SupremacySakura`）的书面授权。如需商业授权，请通过 GitHub Issue 联系作者。
