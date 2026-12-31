# 桌伴副屏（DeskMate HarmonyOS 客户端）

产品端设备应用（华为应用市场上架名称：**桌伴副屏**）：通过 USB Accessory（AOA）或私有局域网（含 Tailscale 私网地址）直连接收 Mac / Windows 主机发来的视频分片，解码到
`XComponent` Surface 显示，并把触控事件回传给 Host。

> **华为应用市场安装**：日常使用推荐直接在 **华为应用市场** 搜索 **「桌伴副屏」** 安装（支持 HarmonyOS NEXT 平板与手机）。下文的 `hvigorw` / `hdc install` / DevEco Studio 仅用于本地开发、调试与自定义构建。

- Bundle：`com.supremacy.deskmate`
- 目标设备：`tablet`、`phone`（首发支持平板与手机；平板实测 MatePad Pro `MRDI-W00`，OpenHarmony 7.0.0.111 / API 26）

局域网与 IP-over-USB UDP 模式下，支持多网卡子网发现（结合 `SIOCGIFCONF`、主动 USB ARP 邻居探测 `/proc/net/arp` 与 `@kit.NetworkKit` / `ohos.permission.GET_NETWORK_INFO`，即使电脑关闭 Wi-Fi 也能完成纯 USB 网络共享发现，且连接超时后立即剔除不可达缓存 IP）、首页与卡片的 **`USB 共享网络`** 徽标及 USB-IP 防抢占保护（避免无线广播/切网误抢占正在工作的 USB-IP 会话；用户显式点击局域网或 USB-IP 主机发起连接时，优先于空闲或异常的 USB 链路），并在瞬时断链后自动重连。底层采用独立高优先级 UDP 收包线程（`start_udp_rx_thread`）与事件驱动多 fd `poll()`（同时监听 `wake_fd`、`tcp_fd` 与 `udp_fd`，消除 1–4 ms 定时器轮询抖动），每次唤醒最多排空 `1024` 个 UDP 数据报；支持 UDP v2 多块小矩阵 FEC（`kLanVideoConfigFlagMultiBlockUdp = 0x04`、`1260 B` Wi-Fi 友好分片、`k >= 2` P 帧 2 校验片保底）与 `12 ms` 乱序重组宽限窗（`kDefaultLanReorderGraceUs`），分片足够重组时立即送入 AVCodec。交帧后 25 ms 内到达的有效分片仍可计入[丢包统计](../../docs/lan-protocol-v2.md)，没有结算样本的窗口跳过反馈。解码输出侧接入抖动感知 `LanFramePacer`，并通过 `OH_NativeXComponent_SetExpectedFrameRateRange` 锁定 LTPO 120 Hz 刷新率，渲染防坍缩间隔收紧至 `30%` 帧周期（原 `65%`），并新增 `HEVC Main 4:4:4` 硬件解码能力探测。
参考帧丢失后，客户端请求关键帧，恢复前跳过依赖缺失帧的差分视频（健康 UDP 下直接接收纯 UDP+FEC 恢复 IDR）。
无线会话收到重连请求时，客户端按原主机指纹重新验证信任关系并协商当前显示设置。重连不复用配对码或二维码。

原生解码器使用系统单调时钟向 Surface 提交定时渲染。主机确认的色彩配置同步到当前 Surface，Main10 回退按当前视频流的新增渲染和错误计数判断。解码输入失败后，客户端隔离依赖帧并从新关键帧恢复。

## v2.5.0 工作模式与能力边界

客户端当前提供 4 种可用工作模式：**扩展副屏**、**镜像主屏**、**数位板**、**键盘与触控板**（手机端隐藏「数位板」；**Vibe Coding** 是「键盘与触控板」内的布局，非独立模式）。

- **键鼠共享**：HarmonyOS 客户端提供上述四种模式，键鼠共享入口未开放。AOA HID 的组合验证方法见 [验证指南](../../docs/verification.md#真机排障)。
- **范围边界**：无线/蓝牙 HID 本版仅完成可行性预研（v2.5.0 不支持）；通用文件互传、图片剪贴板、单应用投屏、工作空间预设与电脑输入法桥接均不在本版已支持范围内。
- **已落地 v2.5.0 增强**：六组设置（通用 / 连接 / 显示 / 输入 / 音频与协同 / 系统与诊断）与单项搜索直达（兼容旧称与技术词、返回来源页）；按稳定电脑 ID 记忆默认模式并区分全局/单设备偏好；本地脱敏诊断报告（白名单脱敏、预览即导出、无自动上传）；智能空闲补帧 / 性能偏好 / 分阶段性能归因配合桌面端生效；官方下载指引与本地配对二维码明确分离；全屏 HUD 切换「键盘与触控板」的按钮标签统一为「触控板」，避免与「键鼠共享」混淆。

平板双栏设置中，点击左侧分类会同步切换右栏内容。搜索直达后仍可用左栏切换分类。修改设置页时请按[设置页回归检查](../../docs/verification.md#harmonyos-设置页切换)验证两栏是否同步。

## 构建

需要 DevEco Studio 的 SDK、hvigor 与自带 JBR。命令行方式：

```sh
cd apps/harmonyos-client

export DEVECO_SDK_HOME=/Applications/DevEco-Studio.app/Contents/sdk
export JAVA_HOME=/Applications/DevEco-Studio.app/Contents/jbr/Contents/Home
export PATH="$JAVA_HOME/bin:$PATH"

/Applications/DevEco-Studio.app/Contents/tools/hvigor/bin/hvigorw \
  assembleHap --mode module -p product=default -p buildMode=debug --no-daemon
```

产物：`entry/build/default/outputs/default/entry-default-unsigned.hap`。

#### 纯 Rust 会话引擎（生产）

HarmonyOS 客户端生产会话引擎已切换为纯 Rust `MobileSessionRuntime`（`deskmate-mobile-engine`），C++ 层 `napi_init.cpp` 仅保留 XComponent 生命周期、触摸采集预处理和 N-API 薄桥，链接 `libdeskmate_ohos_ffi.a`（导出 `dm_ohos_runtime_v1` 与 `dm_ohos_rt_*` C 接口），不再编译 `device_engine.cpp`、`core/src/` 或 `apps/common/src/`。

打包前先从仓库根目录交叉编译 ARM64 release 静态库（默认路径 `rust/target/aarch64-unknown-linux-ohos/release/libdeskmate_ohos_ffi.a`）：

```sh
rustup target add aarch64-unknown-linux-ohos
bash scripts/build-mobile-rust.sh --target ohos --profile release --check
```

随后按本节上方的 `hvigorw assembleHap` 命令构建即可；如需自定义静态库路径，可设置 `DESKMATE_OHOS_RUST_ARCHIVE`。刷新率策略（`ApplyExpectedFrameRate` / `dm_ohos_rs_set_expected_frame_rate`）、剪贴板 threadsafe 回调、麦克风电容/权限拒绝处理、LAN 私网校验与 USB/LAN 抢占优先级均在 Rust 运行时与薄桥中保持对齐，ArkTS UI 接口（`Index.d.ts`）保持不变（见 [ADR-0012](../../docs/adr/0012-unified-rust-core-and-mobile-migration.md#当前实施状态)）。

仓库内的 `build-profile.json5` 保持 `"signingConfigs": []`，**签名材料与口令不入库**。
装真机时请在 DevEco Studio 里用自己的签名配置构建，或用本地临时配置签名后再安装。

## 安装与运行

**日常使用（推荐）**：打开设备上的 **华为应用市场**，搜索 **「桌伴副屏」** 直接安装客户端，无需重签，也无需安装 DevEco Studio。

**本地开发 / 调试 / 自定义构建**（需自行签名安装）：

```sh
HDC=/Applications/DevEco-Studio.app/Contents/sdk/default/openharmony/toolchains/hdc

$HDC install entry/build/default/outputs/default/entry-default-signed.hap
```

从平板桌面打开「桌伴副屏」，再打开电脑端主机应用并接上 USB 数据线。在系统提示中允许 USB 配件连接。
如果没有弹窗且首页也没有 USB 有线入口，先关闭「USB 网络共享」，保持桌伴副屏在前台，再拔下并重新插入数据线。系统返回配件后，客户端才会显示入口并按需申请授权。如果已经识别配件但协商卡住，可在首页点「重新连接 USB」重新打开配件。
如果切换到 AOA 模式时平板应用退到后台，请从平板桌面重新打开；开发调试时如需自动拉回前台，可使用辅助脚本（需在 HDC 模式下启动）：

```sh
cd ../macos-host
make device-foreground HDC=$HDC BUNDLE=com.supremacy.deskmate
```

平板以原生解码器成功输出到 Surface 作为进入全屏的触发信号。全屏悬浮操作按钮支持沿屏幕左右安全区边缘拖动吸附与空闲半隐，点击可展开「返回主页」「触控板」工具栏；
也可使用系统返回。同一次连接中主动退出全屏后，可在首页主卡的「扩展副屏」模式卡片重新进入画面。设置中的帧率来自平板解码输出计数，
不是协商刷新率，也不是系统合成器的实测呈现帧率。

## 首页信息架构（方案 A）与统一导航

- **全页统一顶部栏**：首页、系统设置、连接诊断与关于页共享同一套顶部导航规范（统一留白、按钮尺寸与当前页高亮态）。首页左侧展示应用品牌与本机设备名称胶囊（手机竖屏窄屏下自动隐藏设备标签），右侧收拢「添加网络主机（预留）」「连接诊断」与「系统设置」入口；子页面左侧提供一致的返回图标按钮、页面标题与实时状态胶囊，右侧保留同位诊断/设置快捷图标。
- **已连接 / 断开 / 异常态主机主卡**：基于桌面端 AOA 透传的 `serialNumber`（`dm:v1:<os>:<hash16>`）与主机名精准识别不同电脑，集中展示当前 USB 主机名称/系统标签、实时规格性能摘要（编码格式、分辨率、FPS、码率、音频就绪）与快捷「断开连接 / 重新连接 / 重试连接」操作；下方采用数据驱动的 `WorkModeItem` 模式卡片区，支持「扩展副屏」「镜像主屏」「数位板」（平板专属）与「键盘与触控板」；主机未回报镜像能力（`kInputCapMirrorDisplay`）时「镜像主屏」卡片置灰（`available=false`，标签改为「需更新主机」），点击仅提示升级电脑端而不切换模式。
- **键盘与触控板模式（`< 300 ms` 不断连热切换）**：依据主控端 `StreamPrepare` 回报的 `hostOs` 自动切换 macOS（`Cmd / Option`）与 Windows（`Ctrl / Win / Alt`）5 行笔电键盘 + 顶部快捷功能键，手机端进入自动横屏（支持与副屏一致的退出恢复竖屏）；顶栏提供「键鼠 / 键盘 / 触控 / Vibe」四态布局分段切换器（手机端为「键盘 / 触控 / Vibe」）与统一「调校」抽屉（内含 Mac/Win 键位切换、指针/滚动倍率滑块与「自定义 Touch Bar 场景」入口），顶部深色 OLED Touch Bar 支持最多 12 套自定义场景与 4–8 槽位可视化编辑（内置 4 套预设、支持组合快捷键/系统动作/≤256B 短文本/修饰键锁定，并按电脑前台应用 `350 ms` 防抖自动切换或手动钉选）；键盘区与多点触控板区相互独立上报事件以支持跨区和弦操作（如 `Cmd+点击`），并内置修饰键锁定、75 ms 击键掌压抑制、9 vp 边缘死区、设置页「按键轻振反馈」开关（`ohos.permission.VIBRATE`）及全屏 HUD「触控板」热切换入口。
- **Vibe Coding 布局（「键盘与触控板 → Vibe」标签页，非第六模式）**：将手机或平板变成低延迟按住说话无线麦克风与 AI Agent 指令控制台（纯手机收音 + 电脑听写热键桥接，零端侧 ASR）。
  - **自适应方向与内置触控板布局**：**平板横屏**保持双栏工作台，右栏中部内置常驻触控板（支持单指移光标、轻点左键、轻点拖动、双指滚动/右键与底部物理左键按压/拖拽及右键；与键盘与触控板、扩展/镜像屏触控板模式统一跟随全局三/四指手势设置，默认开启，支持三/四指轻扫、三指拖移及**三指轻点中键**，仅在按住 PTT 说话期间暂锁触控板、多指手势与滚轮，直触与数位板模式保留各自手势语义）+ 右侧窄单指快速滚轮条，方便在阅读 AI 回复与切换输入框焦点间无缝操作；**手机竖屏**（`AUTO_ROTATION_PORTRAIT`；切回 `键盘` / `触控` 恢复横屏）采用常驻分屏：顶部实时 RMS 波形与状态条 + 单行横向 8 键动作胶囊（一键展开 4×2 网格并在点击动作后自动收起），中部常驻触控板（含底部物理左右键）+ 右侧窄单指快速滚轮条，底部核心遥控条（`Esc 打断`、`⌃C 强停`、`↑`、`↓`、`↵ 发送`）与 PTT 语音垫常驻。
  - **PTT 四向手势、防误触联动与按需授权**：长按说话（`0 ms` 解除静音 + `40 ms` 前置按键延迟 + 可调尾音保持 `80–500 ms` 默认 `200 ms`，松手提交文本不回车）、**左滑取消**（`cancelSendsEsc` 可选附带 `Esc`）、**上滑锁定免提**（`取消 / 完成上屏 / 完成并发送 ↵`）、**右滑自动发送 `↵`**（延迟 `150–900 ms` 默认 `350 ms`）；仅在手指按住 PTT 说话（`holding`）期间暂锁触控板与滚轮，上滑锁定免提口述（`locked`）期间保持触控板与滚轮可用；仅在进入 `Vibe` 且开启手机麦时经 `requestMicHotStandby(true)` 触发 `MicControlCommand::Start` + 立即 `Mute` 与 `ohos.permission.MICROPHONE` 按需授权，离开 / 切后台 / 断连立即发 `Stop`。电脑端未就绪虚拟麦驱动（`kMicControlFlagDriverUnavailable`）或关闭手机麦时无缝降级为纯热键遥控模式。
  - **编辑快捷键**：听写自定义热键和动作槽位的主键、修饰键选中状态会随点击更新。关闭设置后，Vibe 面板立即使用修改后的动作。Touch Bar 和数位板快捷键编辑器也会实时更新修饰键的选中状态。
  - **热键预设与可编辑 AI 方案**：内置 6 套听写热键预设（**豆包输入法 / Typeless / VoiceInk / macOS 听写 / Windows 语音输入 `Win+H` / Claude Code `/voice` / 自定义热键**，自定义支持 `Fn`、`右 Option/Alt`、`右 Ctrl`、`右 Cmd/Win` 与 `F13–F20`）及 3 套可编辑 8 槽位方案（`CLI Agent · Claude / Codex`、`IDE Agent · Cursor / VS Code`、`通用终端 / 自由模式`），支持 HID 组合键与 `0x1D TextInput` UTF-8 Prompt 宏、前台应用 `350 ms` 防抖自动切换/手动锁定与可视化编辑器弹窗（`VibeCodingEditorModal.ets`）。
- **平板外接键鼠映射（远程控电脑）**：通过 `ExternalInputMapper.ets` 与页面级 `onKeyEvent` / `onMouse` / `onAxisEvent` 捕获外接蓝牙/磁吸键盘与鼠标输入，映射为标准 USB HID（`KEY_KIND = 6`）与原生鼠标事件（`MOUSE_KIND = 8`，支持绝对定位与相对位移、5 键点击拖拽及平滑滚轮）。平板通过 [easy_go.json](entry/src/main/resources/base/profile/easy_go.json) 关闭系统鼠标转触摸，保留左键按下与松开、连续拖动和滚轮轴事件。手指仍走原有触控通道。在「设置 → 输入」提供总开关、相对位移模式与 **Ctrl ↔ Cmd 互换**；切后台、断连、退页或打开弹窗时自动发送 `ReleaseAll` 防卡键。
- **全屏触控与手写笔直画（`DisplayHudOverlay`）**：全屏悬浮栏保持空白穿透且移除外层 `zIndex` 拦截，确保扩展屏与镜像模式下的手指触控与 `M-Pencil` 手写笔输入完整透传。
- **未连接 / 授权态与多电脑最近记录**：顶部展示紧凑动态状态胶囊与默认收起的「连接指引」折叠面板，下方附带紧凑「电脑端下载」提示卡（纯文本展示官网与 GitHub Releases 下载地址，支持免权限 `pasteboard.setData()` 本地复制，复制链接时不发起网络请求，也不拉起浏览器）；随后按不同电脑唯一标识分别持久化展示「最近连接过的电脑」离线卡片及「添加网络主机」预留入口，并在「系统设置 → 关于」与关于页常驻保留桌面端下载信息。平板横屏采用多列网格（统一 `1040vp` 宽度对齐）、手机竖屏采用 `Scroll` 单列自适应排布，并全局响应系统「减弱动态效果」无障碍设置。

## 结构

```text
entry/src/main/ets/deskmate/DesktopDownload.ets 电脑端官方下载地址常量与纯写入剪贴板工具（不发起网络请求、不读剪贴板）
entry/src/main/ets/deskmate/ClipboardSync.ets   纯 USB 剪贴板 UTF-8 字节计数、FNV-1a 32-bit 哈希与 1500 ms 防回环守卫
entry/src/main/ets/deskmate/AccessoryLink.ets   ArkTS 侧 USB 授权、handle 所有权与主动断开/重连控制
entry/src/main/ets/deskmate/DeviceLayout.ets    平板/手机形态判断、安全区视口与异比例等比适配计算
entry/src/main/ets/deskmate/Motion.ets          共享弹簧动效、动量投射、边缘橡皮筋阻力与减弱动态效果适配
entry/src/main/ets/deskmate/UiModels.ets        UI 状态、工作模式目录（WorkModeItem）、最近主机持久化模型与设置分类
entry/src/main/ets/deskmate/KeyboardLayout.ets  USB HID Usage ID、原生鼠标协议常量与 macOS / Windows 笔电键盘映射表
entry/src/main/ets/deskmate/ExternalInputMapper.ets 外接物理键盘 KeyCode→HID 映射、Ctrl↔Cmd 互换、鼠标绝对/相对与滚轮路由及防卡键状态机
entry/src/main/ets/deskmate/VibeCodingModel.ets Vibe Coding 听写预设、3 套可编辑 8 槽位 AI 方案与 JSON 序列化模型
entry/src/main/ets/deskmate/VibePttController.ets Vibe Coding 按住说话四向手势（取消/锁定/自动发送）与防卡键状态机
entry/src/main/ets/deskmate/PenInputRouter.ets  手写笔悬停/压感/倾角采集、压感曲线映射与路由
entry/src/main/ets/deskmate/PressureCurve.ets   压感曲线预设（轻柔/线性/偏硬/自定义）、257 点 LUT 评估与持久化模型
entry/src/main/ets/deskmate/CanvasGestureRecognizer.ets 笔手并行双指/三指画布手势、掌压滤波与 10 秒激活门控状态机
entry/src/main/ets/deskmate/TabletExpressKeys.ets 数位板 ExpressKeys 多方案模型、内置预设与 JSON 容错读写
entry/src/main/ets/pages/Index.ets              主页面状态容器、轻量顶栏、横屏模式方向切换与常驻 XComponent Surface
entry/src/main/ets/components/                  方案 A 首页、键盘与触控板、Vibe 控制台与编辑弹窗（VibeCodingPanel / VibeCodingEditorModal）、数位板画布、压感曲线试笔弹窗、电脑端下载提示卡、分类设置页、诊断页与全屏浮窗组件
entry/src/main/ets/components/StudioGlyph.ets    共享 Quiet Glyph 图标组件（Stack + Path，vp2px 坐标缩放与 ResourceColor 着色）
entry/src/main/cpp/napi_init.cpp                 薄 N-API / XComponent 桥（转发 dm_ohos_rt_* C ABI，零旧 C++ 引擎逻辑）
entry/src/main/cpp/CMakeLists.txt                仅编译 napi_init.cpp 并链接 libdeskmate_ohos_ffi.a
rust/crates/deskmate-ohos-ffi/src/                Rust 媒体后端（OH_VideoDecoder → OHNativeWindow、音频、麦克风）与 dm_ohos_runtime_v1 表
```

界面图标使用 [`shared/icons/svg`](../../shared/icons/svg) 中的 Quiet Glyph 单色描边源，不在 HarmonyOS 端维护第二套几何。
`StudioGlyphData.ets` 由仓库根目录的 `python3 scripts/generate-harmonyos-glyphs.py` 生成并提交；修改共享 SVG 后需重新生成，
可用 `python3 scripts/generate-harmonyos-glyphs.py --check` 检查生成文件是否过期。

## 显示、分辨率与性能浮窗

- **输出分辨率**：在「系统设置 → 输出分辨率」提供 **自适应**（默认跟随屏幕/安全区净像素）、6 档常用预设（`1280×720`、`1920×1080`、`1920×1200`、`2560×1440`、`2560×1600`、`2160×1440`）与 **自定义** 宽高输入（校验范围 `640–3840 × 480–2160`、宽高比 `≤ 3.5:1`、横屏偶数对齐），通过 N-API `setPreferredResolution()` 下发给 Rust `MobileSessionRuntime` 并在重连后生效。
- **画面安全区**：提供 **自动避让 / 对称居中 / 全屏铺满** 三档切换；在「全屏铺满」下仅清零安全区边距，仍按实际协商分辨率（`activeResolution`）等比居中显示以避免异比例拉伸。
- **全屏性能浮窗与诊断遥测**：全屏右上角双行悬浮胶囊与诊断页实时展示 **Rx / Rd FPS**（接收/渲染帧率）、**实时丢帧率（%）**、**码率**、**USB 链路往返延迟（RTT，ms）**、**硬件解码耗时（ms）**、**协商分辨率**与**本机电量（%）**；诊断页另行列出**工作模式**（扩展副屏 / 镜像主屏 / 键盘与触控板）、**画质与码率**（当前画质档位与最高码率上限）、**主机能力**（输入能力位十六进制值 + 镜像 / 画质是否支持）以及来自快照 `performance` 对象的**分阶段性能**、**性能计数**与**恢复与重连**明细。其中 Rust `deskmate-ohos-ffi` 解码器按帧统计解码耗时，`MobileSessionRuntime` 周期调用 `DeviceSession::request_clock_sync()` 探测链路 RTT 并在快照 JSON 中导出 `decodeAvgMs` / `linkRttMs`，ArkTS 侧通过 `@kit.BasicServicesKit` 的 `batteryInfo` 每 15 秒轮询设备电量。
- **画质模式与最高码率上限**：在「系统设置」提供 **画质模式**（标准 / 文字清晰）与 **最高码率**（自动，或 15 / 25 / 45 / 60 / 80 Mbps 档位）两项，选择后通过 `SetStreamQuality`（`0x0D`）热更新到主机，**实时生效、无需重连**；其中 `normalizeMaxBitrateMbps()` 会把取值钳制到 `5–120 Mbps`（`0` 表示自动）。主机未回报 `kInputCapStreamQuality` 时仍会写入设置，但会提示「当前电脑端版本暂不支持实时画质切换 / 最高码率调节」。
- **人性化故障归因与零权限诊断摘要**：首页状态卡与连接诊断页自动将链路/会话阶段映射为待授权（≥ 8 s 提示）、端口占用、Windows 缺 WinUSB、桌面端休眠恢复或仅充电线/桌面端未就绪（≥ 6 s 提示）等人话指引，诊断页支持免权限 `pasteboard.setData()` 一键 **「复制诊断摘要」**。
- **纯 USB 零权限跨端文本剪贴板同步**：
  - **电脑 → 平板/手机（自动、零权限）**：Rust `MobileSessionRuntime` 收到 `ClipboardSync (0x18)` 重组文本后经 `napi_init.cpp` 的 `napi_threadsafe_function` 低延迟推送到 ArkTS 主线程；在「设置 → 音频与协同 → 跨端剪贴板 → 接收电脑剪贴板（纯 USB）」开启时（默认开启），直接调用 `pasteboard.getSystemPasteboard().setData()` 写入系统剪贴板并弹出 1.5 秒轻提示（全页面有效），同时记录 `content_hash32` 与 `1500 ms` 防回环窗口。
  - **平板/手机 → 电脑（`PasteButton` 安全控件、零权限）**：主机协商确认 `kInputCapClipboardSync (0x0080)` 后，首页活跃主机主卡与全屏 HUD 展开条自动展示系统 **`PasteButton`** 安全控件；点击临时授权后读取纯文本，经 `util.TextEncoder` 校验 **64 KB（65,536 字节 UTF-8）** 上限与防回环窗口后通过 USB 发送给电脑，全程不申请 `ohos.permission.READ_PASTEBOARD` （旧版电脑端自动隐藏不报错）。
- **连接后默认进入模式（用户自选）**：系统默认行为保持**停留在首页**，不按手机/平板形态预设；用户可在「系统设置 → 通用 → 连接后默认进入模式」自由切换 **停留在首页（默认）/ 扩展副屏 / 镜像主屏 / 键盘与触控板 / 数位板 / 恢复上次模式**（通过 `PersistentStorage` 持久化 `deskMateDefaultConnectMode` 与 `deskMateLastWorkMode`）。核心逻辑模块 `DefaultConnectModePolicy.ets` 保证单次会话仅触发一次（从工作模式返回首页后不再弹回）、仅在首页触发不打断设置/诊断等页面，并在电脑端不支持镜像或数位板时优雅降级停留在首页并给出轻提示；当前配置与上次工作模式同步展示在连接诊断页与复制的诊断摘要中。

## 已知限制

- **10-bit / HDR10、Display P3 色彩模式与麦克风（前台收音）**：「设置 → 显示与画质」支持 **色彩模式（自动 / 标准 sRGB / 广色域 P3）** 与 **10-bit / HDR（关闭 8-bit / 10-bit SDR / 真 HDR）**（通过 `OH_AVCapability` 探测 `HEVC Main10` 硬解并设置 `OH_COLORSPACE_BT2020_PQ_LIMIT` / `OH_COLORSPACE_DISPLAY_P3_LIMIT` 渲染 Surface，旧主机或硬件不支持时自动无感回退 8-bit）；麦克风音频经 USB 或私有局域网直连传至用户电脑，使用权限 `ohos.permission.MICROPHONE`（首次开启时动态申请、不含 `audioRecording` 后台模式），通过 `OH_AudioCapturer` 请求 `VOICE_COMMUNICATION` 通信采集模式（实际 AEC/NS 效果取决于设备与系统）采集 48 kHz 单声道 PCM 上行，切至后台时显式停止采集并清空待发队列，首页与全屏 HUD 显示「麦克风收音中」指示并支持一键本地静音。
- 副屏触控（手指）侧重单指鼠标等价输入与双指滚动；独立多指妙控板手势、键盘与快捷功能键请通过「键盘与触控板」模式使用。手写笔已完整支持数位屏直画、数位板模式、自定义压感曲线试笔（数位板顶栏「压感」入口及「设置 → 输入 → 数位笔与手写笔」），以及 **450 ms 抬笔防误触保护窗（悬停自动续期）、持久化掌压屏蔽、HUD「仅笔防误触」锁与笔手并行双指画布手势**（双指缩放/平移/旋转透传 `kInputFlagCanvasTouch`、双指轻点撤销 `⌘Z / Ctrl+Z`、三指轻点重做 `⇧⌘Z / Ctrl+Y`；扩展/镜像屏默认仅在用笔后 10 秒内激活撤销/重做以避免日常浏览误触，可在设置切为「始终启用」或在数位板顶栏快捷开关）。
- 退出 Host 不会把平板送回 HDC 模式，恢复方式是拔插 USB。

## 发布到华为应用市场

发布流程、AGC 填写项、素材规格、隐私政策与自测说明模板见
[docs/harmonyos-appgallery-release.md](../../docs/harmonyos-appgallery-release.md)。
