# 更新日志 (Changelog)

本仓库所有版本说明统一遵守以下规范：
1. **以简体中文为主**，按差异分类清晰列出改动。
2. **仅记录相对上一个版本的变更差异**（新增 / 优化 / 修复 / 注意事项）。
3. **不在每个版本说明中重复粘贴安装步骤与驱动教程**；首次安装、WinUSB / Parsec VDD 驱动及 macOS 权限配置请查阅 [README.md](./README.md)。

---

## [Unreleased]

---

## [v1.14.0] - 2026-12-04

相对 `v1.13.0` 的主要差异：

### ⚡ 体验优化
- **鸿蒙端键盘与触控界面图标统一到 Quiet Glyph（`shared/icons/`、`apps/harmonyos-client`）**：
  - **移除 Touch Bar 全部彩色 emoji 图标**：`TouchBarPanel.ets` 的亮度（`☀`）、音量（`🔊`/`🔈`）、静音（`🔇`）、截屏（`✂`）、媒体播停与切歌（`⏮`/`⏸`/`▶`/`⏭`）以及无封面时的专辑占位（`♪`），与 `TouchBarFluidSlider.ets` 滑条标签图标，全部改为 `StudioGlyph` 单色描边图标，与仓库 Quiet Glyph 视觉语言（24px 画布、1.5px 圆头描边、单色着色）保持一致，并补齐各按钮的无障碍标签。
  - **键盘方向键键帽图标化（`KeyboardLayout.ets`、`KeyboardTrackpadView.ets`）**：上/下/左/右方向键不再使用 `▲ ▼ ◀ ▶` Unicode 几何符号（其中 `▶`/`◀` 在部分系统会回落为彩色 emoji），改为按 `subRole` 映射的 Quiet Glyph 描边图标；键帽渲染统一走 `keycapContent`，有图标时优先绘制图标，文字仅作为无障碍回退。
  - **Quiet Glyph 新增 12 个图标（28 → 40）**：`brightness`、`screenshot`、`play`、`pause`、`skip-back`、`skip-forward`、`music`、`audio-low`（音量三态的中间档）与 `arrow-up` / `arrow-down` / `arrow-left` / `arrow-right`，同步更新 `manifest.json` 语义边界、预览页与 HarmonyOS / Windows / Android 三端生成数据。
- **精简鸿蒙端「关于」页面信息行（`apps/harmonyos-client`）**：移除 `AboutView.ets` 信息列表中的「应用名称」「应用包名」「支持设备」「开发者」四项，仅保留「当前版本」「联系邮箱」与「联网与权限」。

### ✨ 新增功能与界面重构
- **触控板键盘页面与 Touch Bar 流体视觉及粒子滑条升级（`apps/harmonyos-client`、`docs/touch-bar-design.md`）**：
  - **独立 Canvas 粒子流光音量/亮度条（`TouchBarFluidSlider.ets`）**：参考 `apple-design` 流体交互原则构建，支持按压即响应、1:1 跟手追踪与 0%/100% 边缘橡皮筋回弹；音量条采用青→电蓝→紫罗兰→洋红多段渐变配合声波 shimmer 线（静音自动切换珊瑚红），亮度条采用日落橙→暖金→日光白渐变配合光线扫描；拖拽时在滑条前沿动态喷发粒子火花、轨道内漂浮微光粒子，并在 0%/25%/50%/75%/100% 里程碑同帧爆发粒子与触觉反馈（完整适配系统减弱动态效果，且计时器仅在滑条展开期间运行）。
  - **Touch Bar 绚彩氛围与交互质感升级（`TouchBarPanel.ets`）**：新增封面主色+互补色多段极光底纹、12 频段彩虹渐变音频频谱、逐句进度细条、切句微弹入场动画、歌词区左右轻扫切歌、模式胶囊彩色状态点与各控制键语义着色（暖琥珀亮度 / 霓虹青音量 / 珊瑚红静音 / 紫光截屏）。
  - **副屏「虚拟妙控板 / 虚拟触控板」统一升级为键鼠同款物理触控板引擎（`apps/macos-host`、`apps/windows-host`、`apps/harmonyos-client`）**：
    - macOS 副屏 `virtualTrackpad` 模式统一复用 `QuartzTrackpadSurfaceState`（具备 Virtual HID 权限时仍优先走原生妙控板 HID），直接支持 One-Euro 滤波、分段 S 曲线加速、120 Hz 惯性滚动与落指即刹、双击轻拍拖拽、双指右键/捏合缩放与三指系统手势；
    - Windows 副屏 `VirtualTrackpad` 模式统一复用 `TrackpadEngine`，并移除旧版 0.36 秒长按锁拖冲突分支；
    - 鸿蒙端新增 `setDisplayTrackpadTuning` NAPI 接口，在副屏触控帧 `keycode` 高/低 16 位中向后兼容透传指针与滚动速度倍率，使客户端「触控板指针/滚动速度」调校同时作用于键鼠模式与副屏虚拟妙控板模式。
  - **键盘与触控板细节打磨（`KeyboardTrackpadView.ets`）**：在不触发 `StaticKeyboardGrid` / `TrackpadPanel` 额外重绘的前提下，为标准键帽增加微弱物理投影，增强按下/锁态发光高亮，为触控板新增激活态柔光描边与多指计数胶囊，并柔化顶栏浮动阴影与连接光晕；单键盘模式保持歌词条与 Touch Bar 位于屏幕顶部，键盘启用完整 6 行布局（新增顶部 `Esc` 与 `F1–F12` 功能键行）并按 6 行比例等比补偿高度以维持与键鼠分屏模式一致的单行键帽高度（平板默认展开双行歌词条，收起/展开歌词条时键盘贴底高度保持稳定）。

### 🐛 问题修复
- **修复 Windows 端 `llvm-mingw` 构建下 SMTC 被跳过导致 Touch Bar 无法读取歌词与封面的问题（`apps/windows-host`、`docs/touch-bar-design.md`）**：
  - 新增纯 C++ 裸 WinRT COM ABI 封装 `winrt_smtc_abi.hpp`，运行时动态加载 `combase.dll`（`RoInitialize` / `RoGetActivationFactory` / `HSTRING`）与 `shcore.dll`（`CreateStreamOverRandomAccessStream`），移除 `DESKMATE_HAVE_CPPWINRT` 条件编译限制，在不改动 `build-portable.ps1` 静态链接策略的前提下让 `llvm-mingw` 便携版原生支持 Windows SMTC。
  - 重构 `touchbar_coordinator.cpp` 媒体采集线程：统一通过 SMTC 读取曲目元数据、真实播停状态、播放速率、`LastUpdatedTime` 精确时间轴、专辑缩略图（经 WIC 压缩为 64×64 JPEG + 主色提取）以及播停/切歌/Seek 控制，采样间隔收敛至 150ms；同时针对稀疏时间轴播放器保留本地时钟外推与歌词时长补齐，为缺失 SMTC 缩略图的曲目补充网易云在线封面兜底，并保留 `EnumWindows` 窗口标题探测作为无 SMTC 会话时的最后回退。
- **修复 Windows 端播放音乐时 Touch Bar 音乐律动不跳动的问题（`apps/windows-host`）**：
  - `audio_capture.cpp` 解除仅在「本机静音」时才启用 Windows 10/11 进程环回（`VAD\Process_Loopback`）的限制，使 Touch Bar 频谱采集在不静音本机扬声器的情况下同样可跨输出设备、免受系统主音量/静音衰减地采集真实系统音频；进程环回不可用时优先回退 `eMultimedia` 端点再回退 `eConsole`。
  - `touchbar_coordinator.cpp` 的 `AudioSpectrumAnalyzer` 放宽低音量静音门限（`0.0008 → 0.0003`），并对齐 macOS 端补充播放态多频段律动兜底（仅在 SMTC 确认处于播放态且真实 WASAPI 音频流持续静音/不可用超过 450ms 时平滑接管，恢复真实 PCM 后立即切回实时 512 点 FFT）。
- **修复 Windows 端 Touch Bar 亮度调节无效果的问题（`apps/windows-host`）**：
  - 在 `touchbar_coordinator.cpp` 补齐 `SetBrightnessAbsolute` 动作执行与 `SystemState` 亮度上报（`kTbSysFlagBrightnessValid`），通过独立后台线程异步合并拖拽事件（避免阻塞 120Hz USB 链路），优先使用 WMI `root\WMI`（`WmiMonitorBrightness` / `WmiMonitorBrightnessMethods`，内置本地 GUID 无需额外链接 `wbemuuid`）调节笔记本内置屏，并动态加载 `dxva2.dll` 通过 DDC/CI 调节外接台式机显示器亮度。
- **修复鸿蒙端 Touch Bar IDE / 网页 / 效率组合快捷键无效并精简效率快捷项（`apps/harmonyos-client`）**：
  - `TouchBarPanel.ets` 的 `sendHidTap` 此前仅在主键帧的 `flags` 中附带修饰键快照位、未实际发送修饰键（`0xE0`–`0xE3`）的按下与抬起事件，且零延迟同帧发包会被 macOS WindowServer / Windows `GetAsyncKeyState` 吞掉组合态；现已改为 **修饰键按下（0ms）→ 主键按下（22ms）→ 主键抬起（58ms）→ 修饰键逆序抬起（82ms）** 分段时序（含连点与离页自动释放保护），同时在 `KeyboardTrackpadView.ets` 为 `hostOs`/`handshakeHostOs` 补充 `@Watch` 自动同步，并强化快捷按钮点击时的强调色高亮、缩放与 14ms 震动反馈。
  - 将 Touch Bar「效率」分组中的「重做」替换为「全选」（`⌘A` / `Ctrl+A`）并移除「搜索」按钮；将「IDE」分组中的「继续」「单步」替换为「页内搜索」（`⌘F` / `Ctrl+F`）、「全局搜索」（`⇧⌘F` / `Ctrl+Shift+F`）与「运行」（`F5`）。
- **触控板新增模拟物理按压区（`core/`、`apps/macos-host`、`apps/windows-host`、`apps/harmonyos-client`）**：
  - 核心协议新增 `kInputFlagTrackpadButtonEvent (0x0010)`，支持与触点追踪完全解耦的物理左键/右键按下与抬起事件；
  - 鸿蒙端 `TrackpadPanel` 底部新增「左键按压 / 拖拽」与「右键」实体按压区（支持单指按住左键的同时用另一指在上方触控区精细滑动，或松指换位继续拖拽，适配 VS Code 内部窗格分割线调整、框选文本与窗口缩放）；
  - macOS `QuartzTrackpadSurfaceState` 与 Windows `TrackpadEngine` 同步支持物理左键保持期间持续输出拖拽事件（`leftMouseDragged` / 左键保持态相对移动），并在离页或取消时自动释放防卡键。
- **键盘与触控板模式断连自动重连、Touch Bar Windows 端隐藏中英文切换及设备历史唯一 ID 去重（`apps/harmonyos-client`、`apps/macos-host`、`apps/windows-host`）**：
  - **键盘与触控板模式断连自动重试**：`Index.ets` 与 `KeyboardTrackpadView.ets` 在非手动退出且非电脑端主动断开（`peer_disconnected`）时不再直接踢回首页，先发送全键/触控释放保护，留在当前页面并在顶部显示重连进度横幅，按阶梯退避自动重试最多 5 次（覆盖原生会话软重连与 USB 链路重试），恢复后自动切回 `WorkMode = 2` 并通知 `TouchBarPanel` 重新订阅，超限后提供手动重连与返回首页入口。
  - **键盘与触控板模式支持音频串流（`core/`）**：`HostSession::send_audio_frame` 解除对 `WorkMode::KeyboardTrackpad` 的暂停限制，并在副屏与键鼠模式热切换时不再丢弃待发音频队列，使键盘触控板模式的音频输出路由与本机静音行为与扩展副屏模式完全一致且切模式无断音。
  - **鸿蒙端合规后台音频保活（`apps/harmonyos-client`）**：在 `module.json5` 声明 `ohos.permission.KEEP_BACKGROUND_RUNNING` 与 `audioPlayback` 后台模式，新增 `BackgroundAudioKeeper.ets` 串行管理 `AVSession` 媒体会话与 `AUDIO_PLAYBACK` 长时任务；原生层 `DeviceEngine` 实时上报 `audioActive` 并在主机停止音频路由超过 3 秒后自动关闭 `OHAudio` 渲染器，确保仅在开启电脑音频路由期间（含副屏与键鼠模式）维持后台与熄屏播放，断开或关闭路由后立即释放后台任务。
  - **Windows 模式隐藏 Touch Bar 中英文切换按钮**：`TouchBarPanel.ets` 在 `osLayout === 'windows'` 时隐藏右侧输入法中英文切换按钮，避免 Windows 上触发异常。
  - **Mac 键盘布局 Caps Lock 改为中英文切换**：`KeyboardLayout.ets` 与 `KeyboardTrackpadView.ets` 将 Mac 布局的 `caps lock` 键帽改为「中/英」，轻按直接触发 macOS 输入法切换（`TB_ACTION_SWITCH_IME`），按住 `fn + 中/英` 仍保留原大写锁定（`0x39`）；Windows 布局 `Caps` 键保持不变。
  - **鸿蒙手机端键盘模式全屏优化**：`KeyboardTrackpadView.ets` 在手机形态下移除空间过小的「键鼠」分屏模式，顶栏仅保留「键盘 / 触控」二态切换并默认进入键盘模式，同时移除键盘上方留白占位，使键盘面板完整填满顶部工具栏与 Touch Bar 之外的全部剩余屏幕高度（平板端保持三态与原有比例不变）。
  - **修复设备历史记录升级重复条目**：鸿蒙端 `UiModels.ets` 在解析与写入最近主机记录时统一归一化并按主机名与兼容系统合并旧版占位/非规范 ID 与新版 `dm:v1:<os>:<hash16>` ID；macOS `PairedDeviceStore.swift` 与 Windows `host_state.cpp` 同步将临时端口/VID:PID ID（`usb:port:` / `usb:18d1:`）向规范 `usb:<serial>` 归一并在加载与接入时自动合并重复记录。
- **macOS Touch Bar 媒体采集重构为 `DMMediaRemoteAdapter` 事件流，彻底移除 AX/DOM 爬虫（`apps/macos-host`、`docs/touch-bar-design.md`）**：
  - 新增原生轻量适配器 `DMMediaRemoteAdapter.m`（编译为 `libDMMediaRemoteAdapter.dylib`）与 `dm-mediaremote-adapter.pl`（由系统 `/usr/bin/perl` 按需拉起，无需关闭 SIP），接入 `Makefile` 与 `package-dmg.sh` 的 `minos` 校验及签名流程；
  - 彻底删除 `TouchBarCoordinator.swift` 中约 2,000 行 `AXUIElement` / Electron DOM 轮询、窗口标题解析与 `NSAppleScript` 逻辑，改为监听 `MediaRemote` 系统通知事件流（零轮询开销、播放器最小化或切到后台仍实时同步封面、歌名、播停状态与精确时间戳），并通过 stdin 管道执行播停、切歌与精准 Seek；在线多源 LRC 歌词降级为可选增强项，匹配不到时优雅展示歌曲信息与精准进度条。
- **修复鸿蒙端 Touch Bar 封面不刷新、进度条不同步与音乐律动只渲染一次的问题（`apps/harmonyos-client`）**：
  - **封面强制刷新与原生解码**：在 `DeviceEngine` 为媒体、封面与频谱拆分独立版本号（`mediaVersion` / `artVersion` / `spectrumVersion`），切歌时立即释放旧封面；`TouchBarPanel.ets` 改用 `@kit.ArkTS` + `@kit.ImageKit` 将封面 base64 解码为原生 `PixelMap`（含乱序丢弃与资源释放），并通过 `ForEach` 键控真正重建 `Image` 节点（替代在 ArkUI 中不触发重建的 `.key()`），彻底解决切歌封面残留。
  - **进度条精准同步与防回弹**：鸿蒙端仅在 `mediaVersion` 更新或切歌时重锚 `positionMs` 与 `rxDeviceUs`，避免 24Hz 频谱帧覆盖本地插值与拖动位置，并补齐 `playbackRateX1000 == 0` 的 `1.0x` 兜底、800ms 拖动防回弹窗口与胶囊底部整曲进度条。
  - **音乐律动持续重绘与全频段映射**：`TouchBarSpectrumCanvas` 增加标量 `spectrumSeq` 与 `reduceMotion` 的 `@Watch` 触发、`onReady()` 自动恢复 30fps 绘制循环并读取画布真实尺寸，同时将主机 16 频段均匀重采样至 12 根柱状条，避免截断高频。
  - **全播放器合法采集与汽水音乐深度适配（macOS）**：针对 macOS 15.4+ 限制第三方二进制直接调用 `MediaRemote.framework` 及汽水音乐（Electron 36）隐藏窗口标题与播放进度节点的特点，新增官方 `NSAppleScript`（精确读取 Apple Music / Spotify / VLC 播放进度与封面）、`CoreAudio` 进程音频流状态检测（`kAudioHardwarePropertyProcessObjectList` + `kAudioProcessPropertyIsRunningOutput`，精准判定含 `com.soda.music.helper` 在内的后台真实播停）与 `AXUIElement`（启用 `AXEnhancedUserInterface` + `AXDOMClassList` 精准提取汽水音乐 `.audio-info` / `.bottom-player` 曲目信息及 `.lyrics-view .paragraph.active` 原生逐句实时歌词与双语翻译，过滤跑马灯重复节点与按钮噪声），通用覆盖汽水音乐、QQ 音乐、网易云音乐、酷狗、酷我、洛雪音乐、YesPlayMusic、Cider、IINA 及浏览器网页播放器，并支持桌面歌词/菜单栏歌词兜底与 `DisplayServices` 屏幕亮度读写。
  - **歌词精准同步、中文词源优先与简繁自动归一（macOS & Windows）**：修复 Apple Music `playerInfo` 通知及无精确时间节点切页时进度锚点被重置归零的问题，将同步漂移阈值收紧至 600ms、macOS 歌词推送提频至 80ms 并引入 120ms 管线超前补偿；中日韩曲目调整为「网易云（`cloudsearch` + 双语翻译 + 封面兜底）→ QQ 音乐（`trans` 翻译 + 封面兜底）→ 酷狗 → LRCLIB」顺序检索（升级缓存版本至 `v3_` 以淘汰旧繁体缓存），并在非繁体系统语言环境下自动执行繁体转简体（macOS `StringTransform("Traditional-Simplified")` / Windows `LCMapStringEx`），切歌或前奏阶段及时清空客户端上一首残留歌词与封面。
- **AGC 隐私声明托管协议上线（`docs/harmonyos-appgallery-release.md`）**：在 AGC「协议服务」中完成「桌伴副屏隐私协议」填写并生成托管链接（协议 ID `2096668525631380224`，生效日期 2026-12-02），明确不申请网络权限、不收集/上传/存储个人信息，画面与触控仅在本地 USB 连接的内存中实时处理；发布文档补充该链接与提审填写位置。
- **全端工作模式热切换与「键盘与触控板模式」（`core/`、`apps/macos-host`、`apps/windows-host`、`apps/harmonyos-client`）**：
  - **协议扩展与无感热切换（`core/`）**：新增 `ControlOpcode::SetWorkMode (0x0C)`（`ExtendedDisplay` / `KeyboardTrackpad` / 预留 `MirrorDisplay`）与 `kClientConfigFlagExtendedPrepare (0x0100)` 向后兼容的 13 字节 `StreamPrepare` 主机能力回传（`host_os`、`trackpad_backend`、`input_capabilities`）；新增 `kInputFlagTrackpadSurface (0x0008)` 独立触控板帧标识、`InputKind::Key` 完整 USB HID Usage ID（Page `0x07` / Consumer Page `0x0C`）+ 修饰键快照自愈/全键释放（`ReleaseAll`）位定义，以及 `PacketHeader.timestamp_us` 客户端单调时间戳透传。副屏与键鼠模式切换不断开 USB 链路且不销毁虚拟屏，切入键鼠模式暂停音视频采集推流，切回副屏立即强制首帧 IDR 快速出画。
  - **macOS Host 原生优先 + Quartz 降级引擎（`apps/macos-host`）**：`kInputFlagTrackpadSurface` 具备 Virtual HID 权限时直通原生 `DMVirtualHID` 妙控板管线，否则自动走 `QuartzTrackpadSurfaceState`（One-Euro 滤波 + 分段 S 曲线加速度、120 Hz `CGMomentumScrollPhase` 像素级惯性滚动与落指即刹、三指手势、轻拍/右键/双击拖移）；`HidUsageKeyMap` 映射全量 HID Page `0x07` 与 Consumer 媒体键，支持断连/退后台/切换时全键释放防卡键。
  - **Windows Host 纯用户态物理触控与 HID 注入（`apps/windows-host`）**：新增 `TrackpadEngine`，无需精密触控板驱动即可在用户态完成 120×72 mm 物理映射、One-Euro 滤波、分段 S 曲线、轻拍/右键/轻拍拖拽/三指拖移、高精度 sub-120 `WHEEL`/`HWHEEL` + 120 Hz 惯性动量滚动、三指手势与双指捏合缩放，配合 Set-1 ScanCode / Consumer VK 注入与修饰键自愈/`ReleaseAll`。
  - **HarmonyOS 端横屏全键盘与多点触控板界面（`apps/harmonyos-client`）**：上线 `KeyboardLayout.ets` 与 `KeyboardTrackpadView.ets`，自动根据主机系统切换 macOS（`Cmd / Option`）与 Windows（`Ctrl / Win / Alt`）5 行笔电键盘及顶部快捷功能键，手机端进入自动横屏并在平板/手机上均支持「键鼠 / 键盘 / 触控」三态布局切换与顶栏统一「调校」抽屉（键位布局、指针/滚动倍率）、双区独立和弦多指触控、修饰键单击保持与双击锁定、75 ms 击键防误触冷却（滑动 ≥ 8 vp 自动提前解除）、9 vp 边缘死区与设置开关控制的柔和线性振动反馈（`ohos.permission.VIBRATE`）；全屏 HUD 新增「键鼠」快捷切换入口，首页「键盘与触控板」卡片正式启用。
- **鸿蒙端首页架构重构与全页导航统一（方案 A：主机卡片 + 可扩展模式卡片，`apps/harmonyos-client`）**：
  - **统一顶部导航体系**：首页、设置页、诊断页与关于页共享同一套顶部导航栏（统一边距、高度、圆角图标按钮与当前页高亮状态）；首页左侧展示品牌标识与本机设备标签（窄屏竖屏下自动隐藏设备标签），右侧收拢「+ 添加网络主机（预留）」「连接诊断」与「系统设置」，子页面左侧提供一致的返回图标按钮、页面标题与实时连接状态胶囊，移除平板端割裂的顶部三段切换栏与重复的底部返回按钮。
  - **跨端 USB AOA 主机唯一身份识别与多电脑历史记录（macOS / Windows / HarmonyOS）**：macOS Host（`gethostuuid` + 电脑名）与 Windows Host（`MachineGuid` + 电脑名）在 AOA 握手阶段通过 `serialNumber`（`dm:v1:<os>:<hash16>`）与 `description`（`DeskMate · <主机名>`）稳定透传主机唯一标识与真实名称；鸿蒙端按不同电脑分别持久化记录「最近连接过的电脑」，连接多台不同主机后各自保留独立记录并展示系统标签与主机名（保持对 Android 与旧版主控端的完全向后兼容）。
  - **已连接态活跃主机主卡与数据驱动模式列表**：替代原有首页连线示意图与常驻三步引导，主卡集中展示主机名称/系统标签、`USB 直连` 通道胶囊、实时编码/分辨率/FPS/码率/音频状态及快捷「断开连接 / 重新连接 / 重试连接」操作；下方以 `WorkModeItem` 数据模型渲染模式卡片（接入真实状态的「扩展副屏」与「键盘与触控板」模式），并在模式配置中通过 `requiresLandscape` 横屏切换钩子统一确保手机端进入副屏或键鼠模式时自动横屏、退出返回首页恢复原方向。
  - **未连接/授权态轻量化与响应式适配**：顶部展示紧凑的「等待设备连接 / 正在等待 USB 授权」状态胶囊，默认收起 3 步 USB 连接指引（按需点击展开）；平板横屏采用多列网格排布（内容区统一 `1040vp` 居中对齐），手机竖屏外层采用可垂直回弹滚动的 `Scroll` 容器与单列横向紧凑模式卡片（禁用子区块被动压缩），全面复用 `dm_*` 浅/深色语义色 Token。

### ⚡ 体验优化
- **鸿蒙端界面与微动效细节及架构升级（`apps/harmonyos-client`）**：
  - **全屏 HUD 材质、可拖动贴边与空闲淡出**：`DisplayHudOverlay` 展开按钮支持 1:1 跟手拖拽、边缘橡皮筋阻力、松手后结合速度动量投射自动吸附至左/右安全区边缘（右侧时自动避让右上角性能浮窗并改为向左展开），无操作 3.5 秒后自动淡出至低透明度半隐状态；工具栏与性能浮窗采用 `BlurStyle.BACKGROUND_THIN` 深色半透明磨砂材质，性能指标与诊断/设置/版本数值统一启用等宽数字（`tnum`）。
  - **键鼠模式顶栏重构与统一调校抽屉**：将互斥的「收起触控板/折叠键盘」收拢为「键鼠 / 键盘 / 触控」三态分段切换器，将 Mac/Win 键位切换与指针/滚动速度滑动条统一收进顶部「调校」弹出抽屉（手机端自动双行展开），释放横向快捷功能键滚条空间；移除 `Fn` 键彩色地球 emoji，按键高亮精确匹配标准/半高方向键圆角并保持零延迟与 100% 不透明锁态指示点。
  - **首页切换过渡与系统减弱动态效果（Reduced Motion）适配**：新增 `Motion.ets` 统一动效工具并通过 `EntryAbility` 订阅 `@kit.AccessibilityKit` 的系统减弱动态效果状态（`isAnimationReduceEnabledSync` / `onAnimationReduceStateChange`），开启时自动将弹簧与位移转场降级为柔和淡入淡出；首页在线主机卡片与待连接横幅状态切换补充平滑过渡，统一无描边状态胶囊与同心圆角（`10 / 14 / 16`），修复手机模式标题压缩与空态换行。
  - **设置页等宽网格卡片与列表细节一致性**：将分辨率与帧率展开区升级为自适应等宽网格（手机 2/3 列、平板 4 列），消除参差留白；展开项、重连横幅与手机手风琴均采用非对称转场，分段滑块增加微弱抬升阴影，整行卡片按钮补齐按压底色反馈与无障碍标签，`SettingsCategoryIcon` 与删除弹窗改用 `dm_*` 语义色 Token。

### 🐛 问题修复
- **修复 macOS 打包产物继承高版本 Homebrew `libusb` 导致低版本 macOS 无法启动的问题（`apps/macos-host`）**：
  - 新增 `scripts/build-libusb.sh`（支持 `--check` 校验架构、`minos` 与符号兼容性），按 `MACOSX_DEPLOYMENT_TARGET=15.0` 从官方源码编译 `libusb 1.0.30`，并通过 `ac_cv_func_pipe2=no`、`-Werror=unguarded-availability-new` 与 `nm -u` 检查杜绝高版本 SDK 引入 `_pipe2` 导致 macOS 15 运行时崩溃；
  - `Makefile` 统一 `MIN_MACOS_VERSION ?= 15.0` 并新增 `make libusb` 目标；执行 `make dmg` 时自动检测 `libusb` 的 `minos`，高于 `15.0`（如新系统本机 Homebrew bottle）则自动编译缓存至 `build/libusb-$(ARCH)-macos15.0` 并重链打包，已满足 `<= 15.0`（如 CI `macos-15` runner）则直接复用；
  - `scripts/package-dmg.sh` 与 `tests/contract.sh` 增设 `LC_BUILD_VERSION` / `LC_VERSION_MIN_MACOSX` 门禁校验，确保主程序与内嵌 `libusb-1.0.0.dylib` 均不高于 `Info.plist` 中的 `LSMinimumSystemVersion`（`15.0`）。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.13.0] - 2026-12-02

相对 `v1.12.0` 的主要差异：

### ✨ 新增功能
- **macOS Intel（`x86_64`）与 Apple Silicon（`arm64`）双架构支持与 CI 矩阵发布**：
  - `apps/macos-host/Makefile` 支持 `ARCH` 覆盖、按架构隔离中间产物目录（`build/obj-$(ARCH)/`）、`-arch $(ARCH)` 编译参数与自动探测 Homebrew `libusb` 路径（兼容 `/opt/homebrew` 与 `/usr/local`）；`package-dmg.sh` 与 `tests/contract.sh` 增加二进制与内嵌 `libusb` 的 `lipo -archs` 架构一致性校验；
  - `VideoEncoder.swift` 将 `MaximumRealTimeFrameRate` / `PrioritizeEncodingSpeedOverQuality` 改为可选属性并增加硬件→软件 VideoToolbox 编码回退，兼容不支持上述属性或缺失 HEVC 硬编的 Intel Mac；
  - `UpdateManager.swift` 将 Intel 平台 key 对齐为 `macos-x86_64`（与 `DeskMate-v*-macos-x86_64.zip` 命名一致）；
  - GitHub Actions（`.github/workflows/release-macos.yml`）升级为 `macos-15`（`arm64`）与 `macos-15-intel`（`x86_64`）双架构矩阵构建，并同步适配 `scripts/ci-release-macos-assets.sh` 的多架构产物上传、并发建 Release 重试与 `--generate-notes` 兜底。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.12.0] - 2026-12-01

相对 `v1.11.0` 的主要差异：

### 🌐 四端品牌统一与合规修复（HarmonyOS / Android / macOS / Windows）
- **四端可见应用名称统一调整为「桌伴副屏」**：
  - 鸿蒙端同步更新 `AppScope/resources/base/element/string.json`、`entry/src/main/resources/base/element/string.json`、`AppScope/app.json5`（`vendor` 改为 `SupremacySakura`）、应用内标题/引导文案与上架指南文档；
  - Android 端更新 `strings.xml`（`app_name`）、品牌标题与连接引导文案；
  - macOS Host 更新 `Info.plist`（`CFBundleDisplayName`、`CFBundleName` 与三项系统权限用途说明）、状态栏/窗口标题、菜单栏浮窗、开机自启与权限引导文案，并将打包产物 `.app` 与 DMG 卷名改为 `桌伴副屏.app` / `桌伴副屏`（自更新同时兼容 `桌伴副屏.app` 与旧版 `DeskMate.app`）；
  - Windows Host 更新 `DeskMateHost.rc`（UTF-8 `FileDescription` / `ProductName` / `CompanyName` / `OriginalFilename`）、主窗口与托盘窗口标题/提示/菜单、虚拟屏标签、开机自启与引导文案，并将构建及打包输出可执行文件名改为 `桌伴副屏.exe`（自更新同时兼容 `桌伴副屏.exe` 与旧版 `DeskMateHost.exe`）；
  - 四端均保留原有包名/Bundle ID、可执行文件名、注册表/配置路径及 USB AOA 协议握手字符串不变，确保升级、设置持久化与多端兼容性不受影响。
- **移除鸿蒙端自建首次启动隐私弹窗**：已接入华为应用市场平台隐私托管服务，移除首次进入时的自建 `PrivacyConsentGate` 弹窗及拦截逻辑，消除首次启动弹出双层隐私弹窗的问题；设置页「关于与隐私」完整本地隐私声明入口继续保留。
- **修复 Windows 端版本信息中文乱码**：`build-portable.ps1` 调用 `llvm-windres` 时补充 `--codepage=65001`，解决 `#pragma code_page(65001)` 被忽略、UTF-8 字节被按单字节写入 UTF-16 字符串，导致 exe 属性中「桌伴副屏 Windows 主控端」显示为乱码的问题。
- **Windows 远程构建链路适配中文产物名**：构建机校验脚本改为按目录内 `.exe` 自动定位，不再硬编码 `DeskMateHost.exe`；`docs/windows-remote-build.md` 与 README / 各端 README 中的产物路径同步为 `桌伴副屏.exe`、`桌伴副屏.app`。
- **鸿蒙上架包改为命令行 `hap-sign-tool` 正式签名**：hvigor 仅接受 DevEco 加密后的口令密文，命令行无法直接复用 `signingConfigs`，因此改为「未签名 `.app` → 签 hap → 重新组包 → 签外层 `.app`」流程，并在 [docs/harmonyos-appgallery-release.md](./docs/harmonyos-appgallery-release.md) 记录可复现步骤与坑点。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.11.0] - 2026-12-01

相对 `v1.10.0` 的主要差异：

### ✨ 新增功能
- **桌面端类 Oink 双栏极简工作台布局与握手平台精准识别（`core/` / macOS Host / Windows Host）**：
  - 在核心协议 `CLIENT_HELLO` 的 `config_id` 低 8 位向后兼容地携带客户端系统平台标识 `ClientPlatform`（HarmonyOS / Android / Unknown），HarmonyOS 与 Android 客户端握手时精准上报，macOS 与 Windows Host 自动持久化并在左侧设备列表为在线与离线设备显示对应系统图标（含八瓣对称鸿蒙花瓣图标与安卓机器人图标，兼容旧版客户端自动回退识别）。
  - 同步重构 macOS Host 与 Windows Host 主窗口为无分割线包裹感左右双栏布局（完整保留原有浅/深色配色与既有功能）：`288pt` 左侧栏展示「本机 / 在线 / 离线」设备列表（本机与每台在线设备名称下方提供扬声器图标与实时帧率显示，一键切换本机静音或设备音频输出路由；设备项右侧改为无下箭头的 `⋯` 自定义下拉菜单），左下角常驻「刷新 → 设置 → 开关」与版本号；右侧为无标题栏全高多屏空间拓扑画布（含悬浮右上角「刷新拓扑」胶囊，支持全屏点击选中、左侧设备栏双向高亮及多屏设备虚线框整组拖动或单屏拖动）；点击左下角设置按钮进入右侧内容水平居中的左右分类设置页。
- **客户端全屏性能浮窗与诊断遥测升级（HarmonyOS & Android）**：将全屏悬浮胶囊升级为紧凑双行布局，并在悬浮窗与诊断页同步展示 **Rx / Rd FPS**（接收/渲染帧率）、**实时丢帧率（%）**、**USB 链路往返延迟（RTT，ms）**、**客户端硬件解码耗时（EMA 平均，ms）** 与 **设备电量（%）**；客户端硬解器按帧 PTS 统计输入至输出耗时，并每 1 秒主动探测链路 RTT，诊断快照同步导出 `decodeAvgMs` 与 `linkRttMs`。
- **核心协议双向 `ClockSync` 支持（`core/`）**：复用既有 28 字节 `MessageType::Clock (0x05)` 载荷（不改动包头格式与 `proto_rev`），为 `DeviceSession` 新增 `request_clock_sync()` 与 `clock_estimate()`，并在 `HostSession` 中回复设备端发起的 `ClockMessageKind::Request`；对旧版主控端完全向后兼容（旧版静默忽略请求，客户端回退显示 `--`）。

### 🐛 问题修复
- **修复鸿蒙端 Quiet Glyph 图标过小与左上偏移未居中对齐（HarmonyOS）**：针对 ArkUI `Shape.viewPort` 不缩放 `ForEach` 内 `Path` 的问题，将 `StudioGlyph.ets` 改用 `Stack + Path` 并通过 `UIContext.vp2px` 将 24×24 SVG 路径坐标及光学描边按目标 `vp` 尺寸等比换算至物理 `px`；同时将返回、展开与主按钮图标尺寸统一对齐至 `18vp`（设置分类图标 `22vp`），并在各图文行显式设置 `VerticalAlign.Center`。
- **修复桌面端刷新图标箭头方向并放大设置分类图标**：将 `refresh` 的箭头旋转到沿弧线顺时针方向，修正 macOS / Windows 刷新按钮的视觉指向；同时将设置分类图标提升为桌面端 16–18px、移动端 22vp/dp，并同步放大手机与平板设置页的图标容器，改善平板布局下的可读性与点击辨识度。
- **修复 Windows 端已投屏设备仍误报「需要安装 WinUSB 驱动」并重复显示为「离线 · USB 已接入」**：在 `discovery_loop()` 中跳过已由活跃/待机通道接管的 `owned_bus_addrs` 扫描项并为 AOA 模式设备缓存 `serial`/`port_path`，避免因跳过 `libusb_open` 退化生成冗余的 `usb:port:...` 离线项；同时在建链入队与存在活跃会话时立即清除并屏蔽 `driver_missing` 提示。

### ⚡ 体验优化与工程重构
- **四端界面与微动效细节打磨（Apple Design × Oink 风格融合，macOS / Windows / HarmonyOS / Android）**：
  - 统一四端三层中性冷调浅/深色表面色阶、高对比主色（`#2E7BFF` / `#3D82FF`，浅深模式主按钮文字统一纯白）、同心圆角层级（`10 / 14 / 18 / 20`）与无描边胶囊/按钮/提示条；
  - 统一四端「凹槽轨道 + 凸起滑块」分段选择器与微紧缩标题字距，弱化静态状态绿点等非必要视觉噪音；
  - 桌面端首页空间拓扑舞台升级为全出血 `20pt` 画布（`22pt` 弱化点阵、居中标签、Oink 式 `2pt` 双环选中光晕，移除底部分割栏并改为左下角悬浮状态胶囊）；
  - 设备端有线链路示意图同步双环推流高亮，全屏 HUD 升级为半透明暗色毛玻璃与等宽单色遥测（仅丢帧 `> 0%` 红字告警）；
  - 补充开关弹簧、按钮 `0.97` 轻触缩放、折叠面板缓出过渡与旋转箭头动效，并在四端全面遵循系统「减弱动态效果 / 禁用动画」无障碍设置。
- **四端统一 Quiet Glyph 图标（macOS / Windows / HarmonyOS / Android）**：新增项目自绘的单色描边图标集与可复现生成器，以 `shared/icons/svg/` 为唯一几何源统一设置分类、页面导航、设备操作与 HUD 图标；macOS 打包 SVG template image，Windows 生成 Direct2D 路径表，HarmonyOS 生成 `Shape + Path` 数据，Android 生成 framework 兼容的 VectorDrawable。应用图标、菜单栏/托盘状态图、系统品牌 glyph 与原生菜单勾选继续保留各平台实现。
- **移动端设置页分类重排（HarmonyOS & Android）**：重构设备端设置页为分区布局——平板横屏与竖屏统一采用左侧分类导航 + 右侧分组卡片，手机端采用纵向手风琴折叠分组（默认展开「视频」分类），完整保留既有分辨率、帧率、安全区、触控与性能浮窗等设置项及本地持久化逻辑。
- **四端 UI 文件模块化拆分（HarmonyOS / Android / macOS / Windows）**：在不改动界面布局与功能行为的前提下，将单文件过长的 UI 页面按页面与组件拆分为独立文件：HarmonyOS `Index.ets`（3,308 → 1,408 行，拆分出 `UiModels.ets` 与 `components/*`）、Android `MainActivity.java`（3,418 → 1,760 行，拆分出 `UiModels` / `*Section` / `DisplayHudController` / `SettingsCategoryIconView`）、macOS `HostWindow.swift`（1,934 → 136 行，拆分出 `HostWindowState` 与各页扩展文件）及 Windows `studio_ui.cpp`（4,660 → 1,067 行，拆分出 `studio_ui_internal.hpp` 与 `studio_ui_{primitives,overview,devices,settings,popover}.cpp` 并同步更新 `CMakeLists.txt`）。
- **核心与桌面主控端大逻辑文件模块化拆分（`core/` / macOS / Windows）**：在零协议、接口与功能变更的前提下，将 6 个过长的逻辑源文件按职责拆分为独立编译单元并同步更新各端 `CMakeLists.txt`、`Makefile` 及跨平台测试脚本：共享核心 `core/src/session.cpp`（3,107 → 787 行，拆分出 `session_internal.hpp`、`host_session.cpp`、`device_session.cpp`）；macOS Host `main.swift`（2,253 → 468 行，拆分出 `AppController{StatusBar,Controls,Bridge,Capture}.swift`）与 `Bridge.cpp`（3,635 → 945 行，拆分出 `BridgeInternal.hpp`、`Bridge{UsbIo,Discovery,Session}.cpp`）；Windows Host `libusb_aoa.cpp`（1,881 → 1,204 行，拆分出 `libusb_aoa_internal.hpp`、`libusb_transport.cpp`）、`host_controller.cpp`（2,902 → 941 行，拆分出 `host_controller_{usb,media,actions}.cpp`）与 `capture_encoder.cpp`（4,193 → 3,356 行，拆分出 `capture_encoder_internal.hpp`、`capture_encoder_{common,mft}.cpp`、`monitor_layout.cpp`）。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.10.0] - 2026-11-30

相对 `v1.9.0` 的主要差异：

### ✨ 新增功能
- **电脑音频有线串流与多设备自由路由（macOS / Windows / HarmonyOS / Android）**：启用核心协议 `MessageType::Audio (0x02)`（48 kHz 立体声 16-bit PCM，10 ms 低延迟切片，优先于视频帧调度，向后兼容 `proto_rev = 1`）。macOS（Core Audio Process Tap，macOS 14.2+）与 Windows（WASAPI Loopback / Process Loopback）主控端工作台与状态栏/托盘弹窗均新增「音频输出路由」控制，支持自由单选或多选已连接设备播放电脑音频，并提供独立的「路由时本机静音」开关（所有选中设备断开、服务停止、系统休眠或退出时自动停止采集并恢复本机扬声器）；HarmonyOS（OHAudio）与 Android（AAudio）客户端按需低延迟播放，零第三方音频依赖。
- **设备端输出分辨率设置（HarmonyOS & Android）**：在客户端「系统设置 → 输出分辨率」新增分辨率选择，保留默认 **自适应（跟随屏幕/安全区）**，并提供 6 档常用预设（`1280×720`、`1920×1080`、`1920×1200`、`2560×1440`、`2560×1600`、`2160×1440`）与 **自定义** 宽高输入（校验 `640–3840 × 480–2160`、宽高比 `≤ 3.5:1`、横屏偶数对齐），支持本地持久化与连接中重连提示；诊断快照同步暴露 `preferredResolution` 与 `displayResolution`。

### 🐛 问题修复
- **修复 Windows 端误改物理显示器分辨率与画面比例**：以 `is_virtual` 作为唯一安全边界，禁止对物理显示器执行 `ChangeDisplaySettingsExW` 改分辨率/刷新率；新建虚拟屏改为按设备名与 `is_virtual` 差分匹配（替代易变 `HMONITOR` 句柄），同时兼容无物理屏或用户手动将虚拟屏设为主屏的场景，并补充契约测试覆盖。
- **修复客户端全屏模式下异比例分辨率画面拉伸（HarmonyOS & Android）**：修正「全屏铺满」安全区模式下跳过 `activeResolution` 比例计算的问题，清零安全区边距的同时仍按协商分辨率等比居中显示（必要时保留黑边/柱边）。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.9.0] - 2026-11-30

相对 `v1.8.0` 的主要差异：

### ✨ 新增功能
- **安卓端画面安全区适配（对齐鸿蒙版）**：支持自动避让前置摄像头挖孔、瀑布屏边缘与手机四角 R 角，横屏 180° 翻转时自动切换左右避让边；握手上报按安全区净比例协商虚拟屏尺寸并支持软重连热更新，在「系统设置」提供 **自动避让 / 对称居中 / 全屏铺满** 三档切换。
- **四端清晰断连状态与设备端单边重连（macOS / Windows / HarmonyOS / Android）**：核心协议新增 `SessionFailure::PeerDisconnected (21)` 与 `HostSession::request_disconnect()`；四端 UI 明确区分「已手动断开」「连接已意外断开」「等待连接」「协商中」「推流中」等状态，并在桌面端与移动端提供显式「重新连接」按钮。主控端手动断开后立即销毁虚拟屏与采集，同时保持 USB Bulk IN 轻量待机监听，无需拔插数据线、也无需双边操作，仅在平板/手机端点击「重新连接」即可单边唤醒电脑端恢复扩展屏。
- **Windows 锁屏保活与解锁自动恢复**：Windows Host 锁屏期间保持 USB 会话与视频保活（暂停触控注入），在安全桌面下不再终止投流；解锁或系统恢复后自动重建 DXGI 桌面复制并刷新关键帧。

### 🐛 问题修复
- **修复静止桌面 4 秒循环自动断连重连（HarmonyOS & Android）**：客户端渲染看门狗改为同时核对 `framesReceived` 增长，静止桌面主机跳过编码帧时不再误判为解码卡死并触发重连循环。
- **修复鸿蒙端主动断开后 UI 误报「暂时无法连接」与页面锁定**：`AccessoryLink` 保留会话断开原因并发布 `disconnected` 状态，与安卓端统一展示「电脑端已主动断开连接」UI；修复待机期间 `POLLIN` 误唤醒与退出投屏页后无法切换标签页的问题。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.8.0] - 2026-11-29

相对 `v1.7.1` 的主要差异：

### ✨ 新增功能
- **刷新率控制迁移至移动客户端（HarmonyOS & Android）**：画面刷新率档位移至手机/平板客户端设置页，支持 `自动（跟随屏幕）`、`60 Hz`、`59.94 Hz`、`90 Hz`、`120 Hz`、`119.88 Hz`、`144 Hz` 切换及连接中实时重协商；桌面端按分数刷新率精度匹配虚拟显示器模式。
- **解除 macOS 虚拟显示器成为主屏时的限制**：合盖或无其他物理屏导致虚拟屏成为主显示器时，macOS Host 不再中断报错，可正常持续推流。
- **全链路 5 秒滚动抖动诊断**：在核心会话与四端状态中新增近 5 秒采集、编码、USB 传输与硬解上屏最大帧间隔指标，便于定位偶发卡顿环节。

### ⚡ 性能与体验优化
- **消除 macOS 与鸿蒙端周期性卡顿**：macOS 真机 USB AOA 发送改为 `libusb` 异步 8 槽位流水线（含 `512/1024 B` 边界防拆分保护），`VideoToolbox` 硬编关键帧间隔拉长至 `600 s` 以消除每秒周期性 IDR 大帧突发；鸿蒙端新增解码溢出与延迟挂载时的按需 `request_idr` 恢复，并收敛流状态刷新与日志频率。
- **消除 Windows 推流期后台轮询抖动与分数高刷误告警**：为每条 AOA 传输分配独立 `libusb_context`，降低推流稳定期的空闲 USB 扫描与虚拟屏探测频率；兼容 NVENC MFT 长 GOP 范围协商，修正 `119.88 Hz` 等分数刷新率误报降级告警的问题。
- **Windows 工作台自绘输入框**：将设置页「GitHub 镜像加速前缀」原生控件替换为 Direct2D 自绘输入框，支持文本选区、剪贴板、光标闪烁与一键清空。

### 🐛 问题修复
- **修复 Windows 多设备同时接入时的模式覆盖与 DXGI 采集失联**：在 `HKLM\SOFTWARE\Parsec\vdd\0..4` 中为并发设备分配独立的自定义分辨率/刷新率槽位，避免第二台异规格设备覆盖首台设备的模式导致掉回 60 Hz；当新增或移动虚拟屏使原 `IDXGIOutput` 失效时，自动按设备名重新枚举 DXGI 输出并恢复桌面复制。
- **修复 Windows 工作台跨页点击穿透**：隔离各标签页视口裁剪与命中优先级，避免多屏拓扑画布的点击事件穿透到其他页面。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.7.1] - 2026-11-27

相对 `v1.7.0` 的主要差异：

### ⚡ 性能与体验优化
- **Windows 120 Hz 节拍器与端到端低延迟管线**：采集循环统一收敛至绝对时间 `FramePacer` 节拍器（高精度可等待定时器 + 微秒级自旋收尾、0.5 ms 系统时钟精度与 `HIGH_PRIORITY_CLASS`），完整排空纯指针位置更新；Media Foundation 硬件编码启用单参考帧（`MaxNumRefFrame = 1`）、合成单调均匀时间戳、单槽位 `LatestFrameQueue`、惰性 NV12 拷贝与 Annex-B VCL 帧过滤，消除高刷帧间抖动与排队积压。
- **编码前无锁背压与双端硬解防合并输出**：新增基于待发字节数的编码前无锁 USB 拥塞背压并收紧未发帧老化阈值，USB 事件线程提升至 MMCSS `Pro Audio` 优先级；Android 与鸿蒙客户端硬解输出按最小步进拉开渲染目标时间戳，防止连续解码帧合并进同一面板 VSync。
- **Parsec VDD 自定义高刷模式按需提权注册**：当 `HKLM\SOFTWARE\Parsec\vdd\0` 尚未写入目标分辨率与刷新率时，支持单次按需提权写入自定义模式。

### 🐛 问题修复
- **修复鸿蒙手机连接 Windows 时掉帧至 0 FPS 卡死与 `LIBUSB_TRANSFER_STALL` 断连**：
  - 修正 Windows Media Foundation 硬编 `CODECAPI_AVEncVideoForceKeyFrame`（及 `MF_MT_MPEG2_PROFILE`）的官方 GUID，并补充异步 MFT 强制关键帧 50 ms 输出确认重装机制，解决拥塞恢复请求 IDR 失效导致画面冻结等待 60 秒自然 GOP 的问题；
  - 修正 `eAVEncCommonRateControlMode_PeakConstrainedVBR` 枚举值（`1`），使 1.3× 峰值码率与 250 ms VBV 漏桶限流真正生效，抑制大画面变化时的突发分片洪峰；
  - 将 Windows USB AOA 异步 Bulk OUT 槽位数收敛至 `8`（与调度器 `max_video_urbs` 对齐），避免压满手机端 `f_accessory` / UDC 请求环引发 NAK 抖动与端点 STALL 断连。
- **修复连接 Windows 端时概率性不显示鼠标光标**：当无物理鼠标接入、触控抑制系统光标可见性或动态/自定义光标位图提取失败时，自动回退绘制预置系统标准箭头光标并加入失败退避缓存，确保扩展屏光标稳定可见。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.7.0] - 2026-11-27

相对 `v1.6.0` 的主要差异：

### ✨ 新增功能
- **鸿蒙端画面安全区适配**：支持自动避让屏幕四角 R 角与前置摄像头挖孔，横屏 180° 翻转时自动切换左右避让边；握手上报按安全区净比例协商虚拟屏尺寸，并在「系统设置」提供 **自动避让 / 对称居中 / 全屏铺满** 三档切换。
- **Windows 压缩包内置驱动工具箱与工作台一键启动**：`DeskMate-v1.7.0-windows-x64.zip` 的 `drivers/` 目录直接随附 `parsec-vdd-0.45.0.0-setup.exe` 与 `zadig-2.9.exe`（附带第三方许可声明）；概览警告卡片、托盘弹窗与设置页支持一键拉起内置安装器，应用内自动更新同步更新 `drivers/`。

### ⚡ 性能与体验优化
- **Windows Host 高刷稳定性重构**：`InitializeTouchInjection` 改为全进程单次初始化；为每条链路拆分独立触控互斥锁并在推流期跳过后台 `SetupDi` 阻塞；在开启 DXGI 采集前先完成虚拟屏拓扑排布；光标合成改为缓存双 DIB + D3D11 着色器局部补丁；修正 Media Foundation `MF_LOW_LATENCY`、`PeakConstrainedVBR` 与零 B 帧在 `SetOutputType` 前生效，并移除高刷虚拟屏误丢真实 DWM 帧的 85% 节流门限。
- **Windows 静止 60 Hz 锁帧策略**：推流期间通过 `SetProcessInformation` / `SetThreadInformation` 解除 Windows 11 后台时钟合并与 EcoQoS 节流，结合两段式短切片 DXGI 等待 + `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` 收尾与独立 GPU 显存快照 `latest_nv12_`，鼠标不动或画面静止时稳定维持 ~60 Hz。

### 🐛 问题修复
- **修复 Windows USB AOA 大帧突发 `LIBUSB_TRANSFER_STALL` 断链**：避免 Bulk OUT 分块落入 `512/1024 B` 整数倍导致 `f_accessory` 跨包溢出触发端点 STALL，移除重连时错误的 `libusb_clear_halt()`，并将 AOA 切换冷却延长至 8 秒且按端口/序列号去重扫描。
- **修复鸿蒙硬解丢帧参考链损坏与高刷过早判错**：视频解码队列满时不再弹出前部参考帧导致花屏，改为跳过后续 P 帧并等待下一个 IDR 重同步；放宽公共调度器未发帧老化阈值至 250 ms。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.6.0] - 2026-11-26

相对 `v1.5.0` 的主要差异：

### ✨ 界面与视觉焕新
- **四端 UI 全面重构（Quiet Squircle · 浅/深双色自适应）**：同步重构 macOS Host、Windows Host、HarmonyOS NEXT 与 Android 四端界面。桌面端采用顶部居中胶囊切换与高比例连续圆角布局，移动端自适应平板/手机排版并统一底部或顶部胶囊导航；全端支持跟随系统深浅色切换、主强调色统一为克制钴蓝（`#2563EB` / `#4F8BFF`），去除冗余双语斜杠装饰与硬边框。
- **四端应用图标焕新**：重新设计并替换 macOS（`.icns`）、Windows（`.ico`）、HarmonyOS NEXT（`app_icon.png`）与 Android（Adaptive 前景/背景与全套 Mipmap）应用图标，采用纯平几何双屏与有线 USB-C 连接弧造型，各尺寸下辨识度统一。

### 🐛 问题修复
- **修复 macOS Host 无法发现 Android 手机并触发授权提醒的问题**：macOS USB 探测不再只匹配华为 HDC（`12D1:5000`）或已进入 AOA 模式的设备，扩展至与 Windows 端一致的 Android / 移动设备厂商与 ADB/HDC 接口识别规则（包含仅暴露 Audio/MIDI 接口的机型）；同时在复合 AOA 设备下优先选择 `FF/FF/00` Bulk 端点，并对不支持 AOA 的外设进行实例级退避，连接 Android 手机后可正常弹出 USB 配件授权弹窗。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.5.0] - 2026-11-26

相对 `v1.4.0` 的主要差异：

### ✨ 新增功能
- **运行时刷新率重协商（macOS / Windows）**：握手默认按 `120 / 90 / 60 Hz` 协商，连接后切换「画面帧率」不再需要重连——Host 会用新的 config id 发起会话内重协商，并等待设备以 IDR 确认后继续推流；请求高于设备能力时自动按协商上限输出并在 UI 明示。
- **Android 客户端跟随协商刷新率**：解码进入 `attached` 后按协商结果设置窗口 `preferredRefreshRate`，并在协商变化时热更新；`AMediaCodec` 同时下发 `operating-rate` 提示，便于硬解在 90/120 Hz 下保持低延迟。
- **Windows Host 帧率档位转为正式支持**：`90 Hz` / `120 Hz` 不再标记「实验性」，选择后即时生效。

### ⚡ 性能与体验优化
- **Windows Host 90/120 Hz 高刷链路重构**：编码线程不再每帧硬睡 4 ms，异步 MFT 改为 `BeginGetEvent` 事件驱动；USB 传输从同步 `libusb_bulk_transfer` 改为异步 transfer 流水线（4 路常驻 Bulk IN + 6 槽位 Bulk OUT），显著降低高刷下的帧间抖动与突发延迟。
- **Windows 采集限帧与显存分配**：限帧改用高精度可等待定时器，修复 `capture_wait_event_` 长期处于 Signaled 导致 90 Hz 限帧失效、CPU 空转的问题；NV12 纹理与输出视图改为 6 槽位环形池复用，消除每帧约 5–6 MB 的显存分配抖动。
- **Windows UI 刷新降频**：主窗口与托盘弹层隐藏时，UI 状态刷新由 250 ms 放宽到 1 s，减少后台无谓重绘。

### 🐛 问题修复
- **修复 Windows 高刷丢帧的唤醒竞态**：链路工作线程在清空唤醒事件前未检查 `wakeup`，会吞掉编码器刚提交的帧唤醒并额外睡 5 ms；`has_pending_output()` 也未统计待发送视频队列。现已改为锁内原子消费唤醒并同时检查视频队列。
- **修复 Windows 码控参数单位错误**：`CODECAPI_AVEncCommonBufferSize` 单位应为字节，原 `bitrate/4` 实际把 VBV 窗口放宽到约 2 秒，复杂画面会突发超大 P 帧撞穿 64 分片预算；现改为 `bitrate/32`（约 250 ms），并将周期性 GOP 由 2 秒放宽到 30 秒，依靠按需 IDR 恢复。
- **修复丢 P 帧后继续发送残缺 GOP**：发送队列满丢弃非关键帧后立即暂停后续 P 帧并请求 IDR，直到下一个关键帧才恢复发送，避免设备端持续解码失败与恢复风暴。
- **修复异步 USB 化后 90/120 Hz 突发断链**：异步 Bulk IN/OUT 的超时曾按帧率缩到 100 ms / 25 ms，而 WinUSB 上任一 URB 超时都会 `WinUsb_AbortPipe()` 中止整条端点；现固定为 IN 永不超时、OUT 2 秒，并移除回调内的同步 `libusb_clear_halt()`（EP0 重入且会重置数据翻转位），改由干净失败重连恢复。
- **修复大关键帧写入直接杀会话**：`write()` 遇到超过单次传输上限的缓冲区不再返回错误，改为按 16 KiB 分段提交并返回实际字节数，由 core 续写剩余部分。
- **修复 USB 槽位释放后发送线程仍空睡**：新增独立唤醒标志，Bulk OUT 完成回收槽位时必然唤醒链路线程，不再依赖已被消费的 `write_blocked_`。
- **修复 NV12 显存池覆写在途纹理 / 槽位泄漏**：改用 COM 引用计数 + 在途集合双重判定空闲，先 `drain_output()` 再回收槽位，MFT 内部跳帧也不会漏光 6 个槽位；连续 1 秒不可用时才强制复用并在诊断的 `enc` 中显示 `poolReuse=`。
- **修复采集超时分支多睡一轮**：`DXGI_ERROR_WAIT_TIMEOUT` 后不再重复等待到下一提交点，避免睡过刚到达的桌面帧。
- **修复 MFT 异步事件在极端时序下丢失**：事件桥由单指针改为队列，编码线程空闲等待加 50 ms 看门狗，避免 `BeginGetEvent` 失败后永久挂起。
- **修复 Parsec VDD 自定义分辨率写入时机**：`HKLM\SOFTWARE\Parsec\vdd\0..4` 是全局模式槽位，驱动只在加载与 `VDD_IOCTL_ADD` 时读取，现改回在 `VDD_IOCTL_ADD` 之前写入，权限不足时在日志中明确提示；虚拟屏未能应用目标刷新率时会显式告警。
- **修复 Windows UI 定时器反复探测虚拟屏驱动**：`probe_status()` 结果缓存 30 秒，仅在服务启停、重试、显示变化与虚拟屏增删时失效，避免每 250 ms 枚举显示器与开关 VDD 设备句柄。
- **修复设备侧分辨率重配置被误拒**：当 Host 接受设备分辨率时，重配置校验改为同时参考设备上报的能力集，不再用 Host 固定能力表把合法的高刷/异分辨率配置挡掉。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.4.0] - 2026-11-25

### ✨ 新增功能
- **macOS & Windows 画面帧率切换选项**：在桌面端「概览 → 快速控制」与「设置 → 虚拟显示器与输入源」新增「画面帧率」切换开关，支持 `自动（跟随协商）`（默认）以及 `30 Hz` / `60 Hz` / `90 Hz` / `120 Hz` 手动档位；Windows 的 `90 Hz` / `120 Hz` 标记为**实验性**，推荐追求稳定时使用 `30 Hz` / `60 Hz`。
- **Oink 风格多屏拓扑排列**：macOS 与 Windows Host 均升级为按真实比例绘制的多屏幕拓扑画布，完整标出主屏、物理外接屏与 DeskMate 虚拟屏，支持拖拽自动磁吸对齐与拖拽换序。
- **Windows 旧版本清理按钮**：Windows 自动更新覆盖后会自动清理解锁后的旧版残留，同时在「设置 → 软件更新」新增「一键清理旧文件」按钮。
- **项目与 Release 规范文档**：在 [AGENTS.md](./AGENTS.md)、`.github/release.yml` 与本文件落实本地构建产物统一输出 `dist/<platform>/` 及「中文差异化 Release Notes」编写规范。

### ⚡ 性能与体验优化
- **Windows 端图标对齐**：为 Windows 可执行文件与主窗口嵌入应用图标（`AppIcon.ico`），与 macOS / Android / HarmonyOS 客户端图标保持统一。
- **Windows 协商刷新率对齐 macOS**：默认握手阶段开放 `120 / 90 / 60 Hz` 能力协商，不再将 Windows Host 初始能力上限锁定在 `60 Hz`。

### 🐛 问题修复
- **修复 Windows 端高频丢帧**：
  - 在 DXGI Desktop Duplication 采集后立即 GPU 拷贝并释放桌面锁（`ReleaseFrame`），避免等待读回与 Media Foundation 编码期间阻塞下一帧采集；
  - 修复虚拟屏首帧黑屏即永久触发 CPU 色彩转换回退的问题，保留 D3D11 GPU `VideoProcessor` 加速并复用输入/输出视图；
  - 对齐 Media Foundation 编码器低延迟参数（长 GOP 避免周期性大帧冲击 USB 通道、按分线性帧率缩放控制码率、开启 `QualityVsSpeed` 实时优先），并提升采集与 USB 收发线程优先级。
- **修复 Windows GOP 断裂与首帧恢复问题**：发送队列积压时不再抽取旧 P 帧并发送后续 P 帧；保留编码器不支持强制 IDR 时的正常首帧提交，避免手机端持续丢帧或反复重连。
- **清理仓库根目录残留打包产物**：移除误留在根目录的构建包并明确 `.gitignore` 与打包脚本统一输出路径。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.3.0] - 2026-11-25

相对 `v1.2.0` 的主要差异：

### ✨ 新增功能
- **应用内 Ed25519 签名自动更新（macOS & Windows）**：在主窗口概览与设置页加入版本检查、镜像加速前缀、签名校验与一键原地替换升级能力。

---

## [v1.2.0] - 2026-11-25

相对 `v1.1.0` 的主要差异：

### ✨ 新增功能
- **Windows Host 图形工作台与完整有线副屏链路**：新增 Windows Direct2D Alabaster Studio 界面、WinUSB / UsbDk AOA 直连、DXGI + Media Foundation 硬件编码、SendInput/原生触控注入及 Parsec VDD / MttVDD 自动虚拟扩展屏。

---

## [v1.1.0] - 2026-11-25

相对 `v1.0.0` 的主要差异：

### ✨ 新增功能
- **Android Client（APK）**：新增与 HarmonyOS 端对齐的 Android USB AOA 副屏客户端（MediaCodec 硬解 + 多点触控回传）。
- **工程目录整理**：规范跨平台公共代码与文档结构。

---

## [v1.0.0] - 2026-11-25

### ✨ 首次发布
- **macOS Host & HarmonyOS NEXT Client**：实现通过 USB AOA 有线连接将鸿蒙平板/手机扩展为 Mac 独立副屏，支持 HEVC/H.264 硬编硬解、12 KiB 低延迟分包调度与 4 种反向触控/手势输入模式。
