# 更新日志 (Changelog)

本仓库所有版本说明统一遵守以下规范：
1. **以简体中文为主**，按差异分类清晰列出改动（同一版本内每个分类标题只保留唯一一份）。
2. **以上一个已发布版本（Tag）为基线，仅记录最终净差异**（新增 / 优化 / 修复 / 注意事项）；开发期间对未发布功能的中间迭代、重构或内部修复不得作为独立条目或「问题修复」记录。
3. **发版前一次性汇总**：日常开发提交不更新本文件，仅在准备发布新版本前对照 `<last-tag>..HEAD` 统一编写；GitHub Release 正文直接复用对应版本段落。
4. **不在每个版本说明中重复粘贴安装步骤与驱动教程**；首次安装、WinUSB / Parsec VDD 驱动及 macOS 权限配置请查阅 [README.md](./README.md)。

---

## [2.6.1] - 2027-01-01

本次为兼容性与稳定性维护版本，保持现有线缆协议（`K_WIRE_VERSION = 1`）与配置兼容，相对 `v2.6.0` 的最终净差异如下。

### 问题修复

- **Windows 虚拟扩展屏连接失败与物理屏模式保护修复**：
  - 修改虚拟屏分辨率前显式拦截与物理屏共享显示源或模式索引的场景，确保先完成独立扩展拆分再设置分辨率；优先使用不带 `SDC_ALLOW_CHANGES` 的严格 `SetDisplayConfig` 配置，并将配置持久化延后至最终物理屏核验通过后执行，避免异常显示配置写入系统数据库。
  - 当创建扩展屏期间仅物理屏分辨率发生变化时，先按 `100ms` 间隔最多等待 `800ms` 观察系统稳定；若仍持续异常且未发生拔插外接屏、主屏归属或坐标变更，执行最多 `1` 次安全恢复以还原原物理屏分辨率、刷新率与方向，恢复失败则安全回滚并提示原因。
  - 手动重试、重连或切回扩展模式时允许重新执行一次虚拟屏创建，自动重连继续保留退避冷却；冷却期与首帧超时诊断快照均保留上一次具体失败原因，并区分驱动缺失、拓扑冲突、分辨率冲突与采集失败，同时在各显示配置阶段补充完整的分辨率、刷新率、坐标、旋转方向、Source ID 与模式索引诊断日志。

安装与使用说明请参阅 [README](https://github.com/SupremacySakura/desk-mate/blob/v2.6.1/README.md)。

---

## [2.6.0] - 2026-12-31

本次为功能与稳定性更新，保持现有线缆协议（`K_WIRE_VERSION = 1`）与配置兼容，相对 `v2.5.4` 的最终净差异如下。

### 新增功能

- **HarmonyOS / Android 平板外接键鼠远程映射**：支持识别平板实体键盘与鼠标并映射至 macOS / Windows，覆盖键盘按键、鼠标移动、拖拽、双击、五键操作与横纵滚轮，便于外出时远程控制电脑。

### 性能与体验优化

- **无线连接与工作模式恢复加固**：保留首页对镜像、键盘、数位板与 Vibe 模式的明确选择，统一自动重连偏好、结构化错误码与实际端口复用；显示页等待底层恢复并避免重连定时器打断握手；UDP 推流中断后自动回退 TCP、通过关键帧恢复并择机回切 UDP。
- **视频、码率与输入稳定性优化**：改进移动端单调时钟渲染、Main10 回退、色彩热切换与损坏 GOP 隔离，统一桌面端码率约束、编码失败退避及静态与拥塞恢复；输入积压时合并连续移动与滚轮，优先保留键鼠释放事件。

### 问题修复

- **Vibe Coding 收音与 macOS 握手修复**：修正虚拟麦克风误选、USB 扩展坞空麦劫持与输入通道状态误报，完善鸿蒙音频打断恢复及扩展坞场景下内置麦克风自动回退，并缩短鸿蒙连接 macOS 时的 P010 首帧握手等待。

安装与使用说明请参阅 [README](https://github.com/SupremacySakura/desk-mate/blob/v2.6.0/README.md)。

---

## [2.5.4] - 2026-12-30

本次为稳定性维护版本，保持 v2.5.x 线缆协议（`K_WIRE_VERSION = 1`）与现有配置兼容，相对 `v2.5.3` 的最终净差异如下。

### 问题修复

- **四端麦克风生命周期、多设备抢占与隐私保护修复**：加固移动麦克风环形缓冲并发读写与代次隔离，支持同批次停启、启动中取消与 250 ms 有界停机回收；统一 HarmonyOS 主动停止、退后台、断连与驱动不可用时的原生收音回收，补齐 Vibe Coding 独立热待机授权与静音启动；保留 Android 跨屏幕重配置与切后台的本地静音意图，并跨 Android / HarmonyOS / Rust 代次化校验权限拒绝回调；修复 macOS 与 Windows 多设备切换虚拟麦时的并发所有权校验、切源清缓冲及启停失败回滚，消除鸿蒙切换 AEC 时的重复重启。
- **多指触控、键盘输入队列与双链路会话归属修复**：拆分协议层触摸多指标志与键盘标志避免位冲突，在主控会话与移动引擎中保证多指整帧提交、队列溢出时按整帧淘汰并保护 `KeyUp`/`ReleaseAll` 及超时残帧清理；统一 USB 与局域网会话归属，回收已退出 USB 句柄并使重复 `stop_lan()` 严格幂等，避免误断活跃 USB 会话或残留异常传输状态。
- **Windows 锁屏保护、剪贴板事务化写入与鸿蒙 NAPI 修复**：修复 Windows 休眠恢复时错误清除锁屏保护状态的问题，启动与唤醒时实时查询系统会话锁定态；Windows 写入远程剪贴板前预分配并备份原文本、使用有效消息窗口句柄，写入失败时尝试恢复并准确回滚状态；HarmonyOS NAPI 剪贴板与文本读取改为单次读取接口，消除重复消耗与内容丢失。
- **Android 更新器会话恢复与配置落盘容错修复**：修复 Android 应用内更新器并发回调竞态，跨界面重建持久化安装会话并校验广播归属，安装进行中推迟静默自动检查；跨 Rust、macOS、Windows、桌面工作台与 Android 传播局域网信任撤销及 macOS `UsbNetHelper` 写盘失败并提供重试入口；官网发布同步脚本改为精确文件名匹配校验和回退值。

安装与使用说明请参阅 [README](https://github.com/SupremacySakura/desk-mate/blob/v2.5.4/README.md)。

---

## [2.5.3] - 2026-12-29

本次为全面稳定性维护版本，保持 v2.5.x 线缆协议（`K_WIRE_VERSION = 1`）与现有配置兼容，相对 `v2.5.2` 的最终净差异如下。

### 问题修复

- **四端核心会话、队列与并发稳定性修复**：修复移动端超时退出工作线程污染新会话状态与失败标记、麦克风并发启停及迟到回调竞态、解码器回滚失败黑屏与视频/命令队列无界增长问题；保证多指触控整帧原子入队（覆盖鸿蒙单点输入入口）以及视频队列溢出时的 GOP 完整性与 IDR 恢复门禁；补齐鸿蒙 FFI 空指针防御、静音态切换 AEC/NS 保持静音、解码器缓冲丢失自动重建与麦克风异常自动重开；修复 Android `surfaceDestroyed` 同步解绑、`AudioPlayer` 重开失败永久失声与 JNI 单锁阻塞 UI 线程问题。
- **macOS 采集管线、虚拟屏与 USB 诊断修复**：修复 `CapturePipeline` 启动取消与首帧看门狗生命周期竞态、`startCaptureIfNeeded` 与 `stopCapture` 并发覆写、`DMVirtualHIDSession` 释放同步、虚拟屏重复创建防重入及 `UsbNetHelper-rs` 异常拔插清理问题；修正未应答局域网握手误报 USB 授权提示，并细化 `awaiting_client_hello` 下的 USB 排查引导与连接日志。
- **Windows 采集编码、虚拟屏与系统退出清理修复**：修复编码器暂停超时并发释放、DXGI 枚举错误处理、双显卡 WGC 回退跨适配器失配、虚拟屏保活线程并发以及注销/关机时的采集停止与窗口回弹清理；修复特殊 `TEMP` 路径下的更新器与 Touch Bar 闪退、ADB 占用误报、Parsec 提权冷却与异步 MFT 弃置资源自动回收。
- **桌面配置迁移与鸿蒙响应式修复**：接入桌面端 v2.4 → v2.5 无损配置迁移与损坏配置备份保护；修复 HarmonyOS 遮罩首帧判断、原生 `surface_generation` 快速重建同步、次级 `@Builder`/`ForEach` 响应式更新及 `DisplayHudOverlay` 抽屉行状态同步与减弱动态效果联动。

### 性能与体验优化

- **桌面端键盘无障碍与空闲开销优化**：桌面工作台补齐键盘焦点与快捷交互（`Escape` 分层关闭菜单/弹窗/重命名/搜索、`Tab`/`Shift+Tab` 导航、`Cmd/Ctrl+F` 搜索定位及 IME 安全回车提交）；macOS 诊断报告改为缓存并按需刷新以降低后台轮询开销；优化 `UsbNetHelper-rs` 空闲唤醒与多处传输锁持有范围。
- **移动端原生状态指示与文案打磨**：统一将 Android 与 HarmonyOS 共 20 处原始 Unicode 状态圆点及裸箭头替换为原生圆点视图与矢量图标，对齐 Android 浅/深色 Quiet Squircle 主题色令牌并打磨用户可见文案。
- **自动更新与发布链路安全加固**：macOS 与 Windows 自动更新统一加固 HTTPS 仓库前缀、重定向与字节大小校验及自更新退出保护；强化 `release-manifest.py` 严格清单校验与 `check-bundle` 发布包一致性核验，确保部分重传时的产物与校验文件一致。

安装与使用说明请参阅 [README](https://github.com/SupremacySakura/desk-mate/blob/v2.5.3/README.md)。

---

## [2.5.2] - 2026-12-29

本次为稳定性维护版本，相对 `v2.5.1` 的最终净差异如下。

### 问题修复

- **macOS 编码器并发死锁与虚拟屏重连修复**：修复 `VideoEncoderCore` 与 `CapturePipeline` 并发调用 `VTCompressionSession` 触发 VideoToolbox XPC 死锁导致首帧卡死（设备端停在「协商中」）、退出停滞及虚拟屏残留无法重建的问题；优化快速断连重连时的旧虚拟屏清理与序列号避让。
- **HarmonyOS 平板设置页切换修复**：修复平板端设置页切换左侧分组时右侧内容停留在初始页的问题，并补充静态与运行时回归检查。
- **桌面端脱敏报告本地导出修复**：修复导出脱敏问题报告到本地时，因报告目录尚未创建而报目录不存在的问题。

### 诊断与体验优化

- **macOS 完整诊断信息与运行日志补全**：恢复并补全 macOS 端完整诊断报告（含权限详情、系统显示器与拓扑清单、设备状态汇总、底层 Bridge 快照及最近运行日志），并在「系统与诊断」页将完整诊断日志区调整至「复制完整诊断信息」下方展示。

安装与使用说明请参阅 [README](https://github.com/SupremacySakura/desk-mate/blob/v2.5.2/README.md)。

---

## [2.5.1] - 2026-12-28

本次为维护版本，保留 v2.5.0 的连接协议、工作模式和现有设置。

### 代码精简与兼容性

- 桌面端统一设置项、设备菜单和偏好迁移逻辑，保留原有分组、搜索入口和设备设置。
- Android 与 HarmonyOS 客户端复用快捷键和 Touch Bar 编辑组件，减少配置解析与状态展示中的重复代码。
- 精简 Rust 移动运行时、桌面 C 接口和 C++ 封装，保留已有导出符号与调用方式。

### 测试与验证

- 补充 Android 配置解析、Windows 旧版设置读取和移动端诊断数据的回归测试。
- USB 重连测试增加首帧确认，避免将等待关键帧的状态误判为恢复成功。

安装与使用说明请参阅 [README](https://github.com/SupremacySakura/desk-mate/blob/v2.5.1/README.md)。

---

## [2.5.0] - 2026-12-28

相对 `v2.4.0` 的主要差异如下。

### ✨ 新增功能

- **四端统一核心协议与移动运行时迁至纯 Rust 单栈**：协议状态机、加密传输、LAN UDP/FEC、桌面 C ABI 与移动端会话运行时统一收敛至 `rust/crates/`（零外部依赖核心），Android 与 HarmonyOS 客户端全面切由纯 Rust 引擎驱动，并移除旧四端 C++ 共享层。
- **四端六组设置重构、单项搜索与单设备偏好分离**：桌面端与移动端设置页统一整理为「通用 / 连接 / 显示 / 输入 / 音频与协同 / 系统与诊断」六组，支持关键词与旧称搜索直达并返回来源页；支持全局默认与按设备独立偏好分离及无损配置迁移；官方下载二维码与本地局域网配对二维码分离展示；桌面端新增白名单本地脱敏诊断报告导出（预览即导出，无自动上传）。
- **智能空闲阶梯补帧、5 档性能偏好与 7 类分阶段性能归因**：双桌面端新增 5 档性能偏好（含自定义档位）与智能空闲补帧控制，性能监测浮窗升级 7 类分阶段耗时与丢帧归因，配合移动端状态诊断直观定位链路瓶颈。
- **Vibe Coding 嵌入式触控板与全端触控板多指手势统一**：HarmonyOS 与 Android 的 `Vibe` 模式新增嵌入式触控板与实体左右按键；全端触控板统一支持三指/四指手势与三指轻点中键。

### ⚡ 性能与体验优化

- **移动端 USB 与局域网双链路共存与首页卡片切换体验升级**：HarmonyOS 与 Android 首页支持 Wi-Fi 局域网、USB 共享网络与 USB AOA 多通道卡片同时展示并一键切换，连接异常或中断时提供明确的断开/重试操作，避免未插线误弹 USB 授权弹窗或状态卡死。
- **桌面端图标资源内嵌与跨端界面细节打磨**：桌面端改为编译期内嵌全部 Quiet Glyph 图标资源，解决打包后部分能力按钮图标缺失问题；优化添加设备弹窗、诊断页滚动区域及鸿蒙手机顶栏在小屏下的排布。

### 🐛 问题修复

- **局域网配对校验与桌面端稳定性修复**：修复 LAN v2 配对二维码解析校验问题；修复 Windows 局域网设备拉黑列表拦截校验；修复 macOS 初始 P010/NV12 双重重配竞态、重复提交显示配置及退出时采集管线释放问题。
- **HarmonyOS 能力卡片边界对齐**：按真机 AOA HID 探测结论移除 HarmonyOS 端暂不支持的键鼠共享入口，保持界面展示与实际支持能力一致。

安装、驱动说明与下载请见 [README.md](./README.md) 与 [官方宣传站](https://supremacysakura.github.io/desk-mate/)。

---

## [2.4.0] - 2026-12-26

相对 `v2.3.0` 的主要差异如下。

### ✨ 新增功能

- **macOS / Windows 双桌面端统一迁至 Rust + GPUI 工作台**：macOS 与 Windows 正式工作台统一采用基于 Rust / GPUI 的共享界面，替换原有 SwiftUI 与 Direct2D 自绘前端；提供一致的导航布局、多屏拓扑拖拽、搜索定位设置页、原生托盘与独立性能监测浮窗；Windows 端同步接入「设置 → 显示 → 屏幕不活跃刷新率」持久化与不断流热生效（关闭 / `1–120 FPS` / 跟随目标刷新率，默认 `15 FPS`）及防火墙修复实时状态反馈。
- **四端 Vibe Coding 模式（无线语音对讲麦克风 + AI 控制台）**：在 HarmonyOS 与 Android 客户端「键盘与触控板 → `Vibe`」新增低延迟按住说话无线麦克风与 AI Agent 指令控制台（纯手机收音 + 电脑听写热键桥接，内置 6 套听写预设与 3 套可编辑 8 槽位场景预设，支持 HID 组合键、`0x1D TextInput` UTF-8 宏与按前台应用自动切换/手动锁定）；手机端进入 `Vibe` 自动切换竖屏单手遥控布局、平板端保持横屏双栏工作台；PTT 支持长按说话、左滑取消、上滑锁定免提与右滑自动发送回车，无虚拟麦驱动或关闭手机麦时无缝降级为纯热键遥控；双桌面端支持手机收音期间自动切换系统默认麦克风并在停止/断连/休眠/退出时自动还原（Windows 分别保存还原默认录音与默认通信设备，并尊重会话中途的手动切换）。
- **双桌面端共享 Rust 核心与高权限守护进程重构**：新增零外部依赖的 Rust 静态库 `desktop-core/`，跨 macOS 与 Windows 统一窗口归位规划、多屏拓扑、触控板物理引擎与多指手势路由；macOS 内置 `DeskMateUsbNetHelper` 守护进程以零依赖 Rust（`UsbNetHelper-rs/`）重写并替代原 C++ 实现。

### ⚡ 性能与体验优化

- **四端低延迟音频链路与局域网独立 `'DA'` UDP 音频通道**：主控端音频采集切为 **5 ms** 切片（macOS Core Audio Process Tap 低延迟周期、Windows WASAPI `EVENTCALLBACK` / `IAudioClient3` 低引擎周期，Touch Bar 频谱异步解耦）；局域网新增带 **1 帧前向冗余** 的独立 `'DA'` 加密 UDP 音频通道（向后兼容旧端），音频优先于视频分片与 FEC 发送；移动端升级 `AudioPcmRingBuffer` 自适应抖动缓冲（USB 12 ms / LAN 18 ms、PI 微重采样与无爆音欠载淡出），调优 Android `AAudio` 与鸿蒙 `OHAudio` 播放路径并展示只读音频延迟诊断。
- **桌面端自动更新触达与定时检查策略升级**：macOS 与 Windows 新增 2 小时定时检查、休眠唤醒/重开窗口 30 分钟节流复检、指数退避重试（30s → 2m → 10m）、防缓存请求头与持久化「跳过此版本」；统一在应用内角标、概览横幅、菜单栏/系统托盘与一次性系统通知提示，仍保持按需下载安装。

### 🐛 问题修复

- **双链路握手身份匹配与局域网仲裁修复**：修复 USB 与局域网并存时的设备误合并及局域网协商超时问题；桌面端在收到客户端握手后重新核对设备身份与平台，设备能力相同的独立设备仍可分别维持会话；macOS 仅在完成会话协商的链路间选择主链路，局域网接管时自动请求关键帧。
- **移动端录音、官网下载页与构建可靠性修复**：修复 Android 麦克风采集生命周期竞态与资源释放问题；修复官网在版本未提供 Intel macOS 安装包时生成 404 链接的问题（缺失架构自动展示不可用状态）；修复中文 Windows（CP936）下 `build-portable.ps1` 调用 CMake/Ninja 时 MSVC 头文件依赖追踪失效的问题。

安装、驱动说明与下载请见 [README.md](./README.md) 与 [官方宣传站](https://supremacysakura.github.io/desk-mate/)。

---

## [2.3.0] - 2026-12-25

相对 `v2.2.0` 的主要差异如下。

### ✨ 新增功能

- **Android 客户端应用内签名自动更新与固定正式签名**：在「设置 → 关于 → 应用更新」支持从 GitHub Releases 检查更新、展示下载进度与更新日志、切换 GitHub HTTPS 加速线路（直连 / `ghfast.top` / `gh-proxy.com` / 自定义 HTTPS 前缀），并通过 JNI 复用 `apps/common` 的 SHA-256 + Ed25519 双重验签与 `PackageInstaller.Session` 拉起系统更新安装（启动自动检查默认关闭，仅在首页空闲态静默检查；更新前确认并断开活跃会话，提供复制链接与浏览器降级入口）；自本版本起 Android 官方安装包启用固定 Release 签名密钥，后续版本可直接应用内平滑覆盖升级。
- **Windows 混合显卡 WGC 采集回退与采集看门狗**：新增零 C++/WinRT 依赖的 `Windows.Graphics.Capture` 采集链路，建立 `DuplicateOutput1` → 经典 `DuplicateOutput`（重建 D3D11 设备）→ 严格虚拟目标核验的 WGC 单调递进回退机制，在双显卡笔记本上优先选择主核显、镜像模式优先采用 WGC 替代 GDI；同步补齐虚拟屏首帧看门狗、异步 MFT 三阶段停滞恢复、会话级重启兜底与扩展采集诊断指标。

### ⚡ 性能与体验优化

- **Windows 扩展屏拓扑持久化与模式切换重构**：将虚拟扩展屏拆分、多屏布局与分辨率/旋转提交统一迁至 CCD `SetDisplayConfig`（`SDC_SAVE_TO_DATABASE`），完整保留原有物理屏复制组，不再触发 `ChangeDisplaySettingsExW(nullptr)` 导致副屏回弹复制模式。
- **全端安全边界与 LAN v3 握手加固**：局域网配对升级至 v3 握手（客户端先行 `PairProof`、单次在途 PIN 限流、重连签名元数据与 `ReconnectConfirm 0x05`）；锁定 macOS 虚拟麦克风安装目录权限并校验 RNDIS 私有网段；Windows 启用 `SetDefaultDllDirectories(SYSTEM32)`、提权更新阶段二次校验 ZIP 哈希与 Ed25519 签名、收紧安装器权限并固定驱动与依赖 SHA-256；统一密钥与信任库文件权限（`0600` / 所有者 DACL / 原子落盘）。

### 🐛 问题修复

- **Windows 自动更新旧进程优雅退出与卸载版本号同步**：修复应用内更新重启后偶发新旧双窗/双托盘并存，以及安装版升级后系统卸载列表 `DisplayVersion` 未同步的问题（兼容从 `v2.0.0–v2.2.0` 升级）。
- **四端跨线程生命周期与稳定性修复**：修复 macOS RNDIS 异步 `libusb` 释放竞态、虚拟麦克风实时音频边界与桌面端多处跨线程生命周期隐患；修复 Windows 触控板触点对账与非 ASCII 路径兼容；修复 Android / 鸿蒙 JNI UTF-16 字符串编解码、`ANativeWindow`/`OHNativeWindow` 同步解绑、`MediaCodec`/`AVCodec` 缓冲归还、扫码手电筒及键盘局域网重连等问题，并修正官网 Apple Silicon 浏览器识别。

### ⚠️ 升级说明

- **Android 首次切换正式签名**：由于 `v2.2.0` 及此前发布的 Android 安装包采用临时调试签名，**首次安装 `v2.3.0` 前请先手动卸载旧版 Android 客户端**；安装 `v2.3.0` 后，后续新版本即可直接通过应用内自动更新原地覆盖升级并保留本地配置。

安装、驱动说明与下载请见 [README.md](./README.md) 与 [官方宣传站](https://supremacysakura.github.io/desk-mate/)。

---

## [2.2.0] - 2026-12-24

相对 `v2.1.0` 的主要差异如下。

### ✨ 新增功能

- **macOS 内置用户态 RNDIS USB 共享网络组件（`DeskMateUsbNetHelper`）**：macOS 主控端不再依赖第三方 `TetherKit`，内置用户态 RNDIS 后台守护进程（`dev.deskmate.usbnet` LaunchDaemon），通过 `libusb` + `feth` + `/dev/bpf*` 与轻量 DHCPv4 客户端原生打通 Android / HarmonyOS 设备的 RNDIS USB 网络共享（IP-over-USB 最高 120 Mbps）；默认 **「仅副屏直连（`direct_only`）」** 仅配置子网 IP 与 ARP（不修改默认网关与 DNS），可选 **「共享手机上网（`share_internet`）」** 交由系统 DHCP 共享网络；支持一次管理员授权安装并持久化配置、检测到 `TetherKit` 运行时自动避让，并在主窗口概览、设置与诊断页提供状态展示与一键管理。

### 🐛 问题修复

- **Windows 虚拟屏脱离复制模式的目标迁移修复**：修复 Windows 在将 IddCx 虚拟扩展屏从复制模式拆分为独立扩展屏时，因系统将 IddCx 克隆代理目标迁移至原生适配器目标导致的归属核验失败，现可自动追踪唯一新增独立虚拟目标并完成布局核验。
- **Windows HEVC 硬件编码器 MFT 兼容性与回退修复**：硬件编码器枚举优先按采集显卡适配器 LUID / 厂商排序，避免跨显卡传入不兼容的 `IMFDXGIDeviceManager`；当 `SetOutputType` 失败（如 Intel H.265 MFT 返回 `0xC00D6D76`）时自动以全新实例依次重试后置 CodecAPI 与 CPU NV12 输入；若 8-bit HEVC 编码器仍无法启动，通过共享核心新增的 `HostSession::cancel_pending_reconfiguration()` 取消挂起的重配并无缝降级重新协商至 H.264。

安装、驱动说明与下载请见 [README.md](./README.md) 与 [官方宣传站](https://supremacysakura.github.io/desk-mate/)。

---

## [2.1.0] - 2026-12-24

相对 `v2.0.0` 的主要差异如下。

### ✨ 新增功能

- **IP-over-USB（USB 共享网络）高速通道（四端）**：支持通过 USB 网络共享承载加密控制与 UDP+FEC 视频流（最高 120 Mbps 上限），建立 `IP-over-USB > USB AOA > Wi-Fi LAN` 三级仲裁；双桌面端自动识别 USB 共享网络接口（含 macOS `feth*` 虚拟网卡与 Windows RNDIS/CDC NCM）并跳过 AOA 抢占，在发现回包中通告 `usbIps`；鸿蒙与 Android 端均支持 USB 共享网络频道/HUD 标识与三级仲裁；macOS 检测到未分配 IP 的 RNDIS 设备时提供 TetherKit 外链入口；Windows 原生免驱支持 USB 网络共享，不再强制要求安装 AOA 驱动。
- **Windows 公用网络防火墙自检与一键放行**：自动校验本进程在 Windows「公用网络（Public）」配置文件下的 TCP 19820 / UDP 19821–19822 入站规则，管理员权限下自动补齐，普通权限下提供「一键放行防火墙」（`--ensure-lan-firewall`）。
- **HEVC 4:4:4 硬件能力探测与诊断展示（macOS / HarmonyOS / Android）**：macOS 新增 `HEVC Main 4:4:4` 硬件编码能力探测并写入诊断快照，鸿蒙与 Android 端同步新增 `HEVC Main 4:4:4` 硬件解码能力探测。

### ⚡ 性能与体验优化

- **无线 UDP v2 传输与抗抖动重构（四端 / 共享核心）**：升级至 UDP v2 多块小矩阵 FEC（默认 1260 B 分片、P 帧保底 2 校验片、12 ms 乱序重组宽限窗、NEON/SSSE3 SIMD FEC 与向量化 ChaCha20），支持纯 UDP+FEC 传输恢复关键帧；移除易引发路由器队列丢包的 UDP QoS 标记；macOS、鸿蒙与 Android 端改用事件驱动自管道 / 多 fd `poll()` 唤醒，鸿蒙与 Android 端同步新增独立高优先级 UDP 收包线程、抖动感知帧调度（`LanFramePacer`）与瞬时断链自动重连。
- **macOS Apple Silicon 编码与 120 Hz 静止补帧优化**：`VideoToolbox` 改用 `AverageBitRate` 配合闭环动态 `Quality` 码率控制（移除易引起编码缓冲抖动的 `DataRateLimits`、`ConstantBitRate` 与 `EnableLowLatencyRateControl`），消除高帧率帧间隔抖动并贴合客户端最高码率上限；静止补帧相位锁定重复节拍网格，稳定跟随 120 Hz 副屏刷新率。
- **多网卡扫描与首页连接体验优化（HarmonyOS / Android）**：发现流程支持分网卡绑定广播、`usbIps` 单播验证、`SIOCGIFCONF` 网卡枚举兜底、`/proc/net/arp` 活跃 USB 邻接探测与系统网络接口采集（鸿蒙 `@kit.NetworkKit` / Android `NetworkInterface`）；列表增加 12 秒 TTL 防抖保活与稳定卡片更新，连接超时立即清除失效缓存；用户主动点击局域网或 USB-IP 主机时优先于空闲或异常的 USB 链路。

### 🐛 问题修复

- **Windows 稳定性与安全加固**：修复自动更新在 CP936 / Unicode 临时路径与提权清理下的路径及边界问题；全面修复中文用户名及含中文/非 ASCII 路径下局域网信任存储（`lan_trust.json`）、主机配置（`settings.json`）、窗口归位快照、`sha256_file` 与 `--apply-update` 因 CP936 编码错配导致的读写失败；完善 AOA 候选设备蓝牙/无线控制器过滤与端口冲突检测；修复虚拟显示器多屏拓扑写回、严格模式绑定与取消重叠 IOCTL 排空等生命周期问题；修复 macOS 与 Windows 同指纹重连时残留半开局域网链接导致的重连失败。
- **无线重配与断链恢复修复**：修复局域网色彩/配置切换期间在途 `RequestIdr` 触发 `UnexpectedMessage` 断链的问题；修复鸿蒙端 USB 异常句柄重试与瞬时断链恢复。
- **隐私声明对齐**：补齐鸿蒙与 Android 端关于局域网及网络状态权限的隐私说明文案。

安装、驱动说明与下载请见 [README.md](./README.md) 与 [官方宣传站](https://supremacysakura.github.io/desk-mate/)。

---

## [2.0.0] - 2026-12-21

相对 `v1.21.0` 的主要差异如下。

### ✨ 新增功能

- **局域网无线连接（四端）**。支持 mDNS 和 UDP 发现，通过 6 位 PIN 或离线二维码配对。控制走加密 TCP，视频优先走 UDP 并使用 RS-FEC 恢复丢失分片，UDP 不可用时回退到 TCP。同一设备同时接入 USB 和无线时默认有线优先。无线发现、配对和传输仅使用允许的私网地址，无需连接公网服务。
- **全触控三指手势**。支持三指拖移、切换桌面与应用。macOS 根据系统触控板和快捷键设置动态适配四指触发调度中心或应用窗口视图，与三指拖移共存。
- **四端 Oink 新界面**。提供六套主题色和自定义色值，精简按钮文案与设置分类名称，桌面端可右键设备快速切换模式和操作。Windows 主界面采用 Direct2D 全自绘。
- **双桌面端独立性能监测窗**。可置顶，在迷你、概览和详细三种视图之间切换，帧率曲线适配 60 / 120 Hz 刻度。关闭主窗口后仍可监测，浮窗会记住位置并在显示器布局变化时回到可见区域。
- **文本直输入与悬浮电脑键盘**。鸿蒙与 Android 在副屏、镜像模式提供可自定义的悬浮键盘，按主机系统适配键位。支持用 `0x1D TextInput` 将文字直接输入 macOS 或 Windows，无需改写剪贴板。
- **移动端四模式后台保活**。鸿蒙与 Android 可在扩展副屏、镜像、键鼠和数位板模式下维持连接。两端还可选择默认连接模式。
- **桌面端窗口恢复与权限提示**。副屏断开时收回其上的窗口，重连后可恢复原位置。Windows 检测到管理员窗口阻止输入时，可提示一键以管理员身份重启。

### ⚡ 性能与体验优化

- **四端分层诊断**。概览集中展示帧率、延迟、码率及丢包或恢复情况，可一键复制包含编解码、传输和恢复统计的完整诊断。
- **无线推流与恢复**。UDP 视频分片按微秒级节奏发送，结合 AIMD 自适应码率应对拥塞。首帧、切流及按请求恢复的关键帧经可靠通道发送。适配 Tailscale / CGNAT 地址的 MTU 与连接超时，支持多地址主机切换和手动探测。
- **采集与画质调节**。Windows 支持实时调整画质并记录采集启动各阶段耗时，加快 P010 协商。macOS 镜像按目标帧率采集，静止补帧帧率支持实时调整。有线传输调整了拥塞限制。
- **跨屏性能监测**。改善混合 DPI 下浮窗的位置与尺寸对齐，以及诊断中刷新率、往返延迟和丢包统计的显示。

### 🐛 问题修复

- **Windows 切换工作模式闪退**。Media Foundation 在进程生命周期内保持运行，完整停止编码器并排空异步 MFT 回调后再释放资源。
- **Windows 虚拟显示器反复重建**。按显示目标去重，仅在驱动 IOCTL 确认成功后更新回滚和托管状态。清理失败的实例保留追踪并退避重试，诊断可区分驱动缺失与显示路径激活失败。
- **Windows 显示拓扑调整失效**。修复交换屏幕或拖动主屏时布局未保存的问题，应用拓扑前将主屏坐标归一化为 `(0, 0)`。macOS 修复触控时光标跨屏跳转的问题。
- **移动端断线恢复与按键释放**。鸿蒙与 Android 限制重连及会话恢复的等待时间，改善断连后的保活清理，并在退出键盘或切换模式时复位修饰键，避免卡键。
- **USB 与 ADB 共存**。只有系统返回真实的 USB 忙错误时才提示端口被占用。

安装、驱动说明与下载请见 [README.md](./README.md) 与 [官方宣传站](https://supremacysakura.github.io/desk-mate/)。

---

## [1.21.0] - 2026-12-14

相对 `v1.20.0` 的主要差异：

### ✨ 新增功能
- **全链路真 10-bit 色彩与 HDR10 透传（HEVC Main10 / P010，PR #48–#50、#52）**：激活协议层 `PixelFormat::P010` 与 `kInputCapHdr10 (0x0800)`，扩展向后兼容的 `0x1A SetColorProfile` 动态范围模式（`Sdr8Bit` / `Sdr10Bit` / `Hdr10Pq`），打通四端 `HEVC Main10` 硬件编解码与高动态范围渲染管线：
  - **macOS**：`DMVirtualDisplay` EDR 安全探针、`ScreenCaptureKit` 10-bit 采集、`VideoToolbox` Main10 硬编与 P010 `IdleFramePacer`（支持扩展与镜像屏 10-bit SDR / 真 HDR10 PQ）；
  - **Windows**：新增 GPU 着色器将 `scRGB FP16` / `PQ` 直转 `P010` 并接入硬件 HEVC Main10 MFT，自动识别已安装的 MttVDD 系统 HDR 扩展屏，并在默认 Parsec VDD 下自动走 10-bit SDR 与清晰标注；
  - **HarmonyOS / Android**：探测 `OH_AVCapability` / `MediaCodecList` Main10 硬解能力并驱动 HDR Surface（`OH_COLORSPACE_BT2020_PQ_LIMIT` / `COLOR_MODE_HDR`）直出；
  - **设置与自动降级**：移动端「设置 → 显示与画质」新增 **「10-bit / HDR」** 三档开关（`关闭（8-bit）` / `10-bit SDR` / `真 HDR`，默认关闭 `8-bit`），双端支持时提供轻量引导提示；任一端硬件不支持、切换 H.264 或运行时失败均自动无感回退 8-bit 不断流。
- **Touch Bar 自定义场景与快捷键（HarmonyOS + Android，PR #53、#55）**：客户端新增 `TouchBarCustomConfig` 多场景自定义管理（内置通用 / 剪辑 / 绘画 / 办公等 4 套预设，支持最多 **12 套**场景与 **4–8 槽位**可视化编辑器），支持组合快捷键（按主机系统自动适配键帽）、系统动作、≤ 256 字节短文本发送与修饰键按住/锁定；支持依据电脑前台应用 **`350 ms` 防抖自动切换场景**与手动钉选固定，并补齐 macOS 端 Touch Bar **「锁屏」** 系统动作。
- **Windows 主控端触屏游戏模式（卡牌/策略直控，PR #56、#57）**：新增 **「触屏游戏模式（卡牌/策略直控）」**，无需先将鼠标移至副屏即可在副屏内单指跨屏绝对定位点击与拖拽；内置 `28 ms` 左键与 `32 ms` 右键最小按压保底（防止 60 FPS 游戏漏点）、`24 ms` 双指错峰到达宽限防误触左键、拖拽中途加落第 2 指先发右键取消再抬左键、高分屏自适应双指滚轮死区，并屏蔽三/四指系统快捷键防误切桌面。

### ⚡ 性能与体验优化
- **macOS 主控端菜单栏常驻与锁屏保活优化（PR #54）**：关闭主窗口后自动退出程序坞（Dock），常驻顶部菜单栏动态状态菜单与图标，重新打开主窗口或弹窗时自动恢复程序坞图标；新增 IOKit 锁屏防休眠保活，锁屏且亮屏期间持续实时推流锁屏画面，仅系统息屏/休眠时暂挂推流保活 USB 链路，单屏用户可直接触控平板唤醒息屏并输入密码解锁，锁屏期间同步保护剪贴板与屏幕布局。
- **Windows 多屏触控与 DPI 适配治理（PR #56）**：全触控模式接入帧级触点对账与 `TouchCancel` 全清根治幽灵触点锁死；原生触控升级至 `CreateSyntheticPointerDevice(PT_TOUCH)` 适配多屏负坐标与拓扑重建；全链路鼠标与滚轮补齐 `PerMonitorV2` DPI 感知，虚拟触控板自动归屏。

### 🐛 问题修复
- **修复鸿蒙端 `DisplayHudOverlay` 外层 `zIndex` 拦截副屏与镜像模式触控及手写笔输入（`apps/harmonyos-client`，PR #51）**。
- **修复 Windows 主控端连接支持 P010 设备时在 `AwaitingFirstIdr` 重配阶段等待首帧死锁（`apps/windows-host`，PR #55）**。

安装、驱动说明与下载请见 [README.md](./README.md) 与 [官方宣传站](https://supremacysakura.github.io/desk-mate/)。

---

## [v1.20.0] - 2026-12-13

相对 `v1.19.0` 的主要差异：

### ✨ 新增功能
- **纯 USB 平板变电脑虚拟麦克风（`core/`、`apps/macos-host`、`apps/windows-host`、`apps/harmonyos-client`、`apps/android-client`，PR #42、#45）**：基于向后兼容的 `0x19 MicControl` 与 `kAudioFlagUplinkMic`（`48 kHz` 单声道 S16LE PCM，复用高优先级音频队列），全工作模式（扩展副屏 / 镜像主屏 / 键盘与触控板 / 数位板）均支持独立开启平板/手机作为电脑麦克风且切模式不断链；macOS 内置双架构开源 CoreAudio HAL 插件（`DeskMateVirtualMic.driver`，「桌伴副屏麦克风 (DeskMate Mic)」，通过最小权限共享内存与 `coreaudiod` 交互并支持设置页一键卸载），Windows 通过共享模式 WASAPI 桥接至 **VB-Cable（`CABLE Input`）** 并提供驱动状态检测与安装引导；桌面端左侧设备栏支持单一活跃麦源切换与实时音量电平条，移动端仅在主动开启时按需申请普通麦克风权限（鸿蒙 `ohos.permission.MICROPHONE` 不含 `audioRecording` 后台模式、Android `RECORD_AUDIO`），切入真正后台显式停止采集并清空上行队列，全程零新增网络权限与受限 ACL 权限，首页与全屏 HUD 提供「麦克风收音中」指示与一键本地静音。
- **全链路 8-bit 色彩还原与 Display P3 透传（`core/`、四端，PR #42、#45）**：基于 `0x1A SetColorProfile` 与能力位 `kInputCapColorProfile (0x0200)`，移动端「设置 → 显示与画质 → 色彩模式」新增 **自动 / 标准 sRGB / 广色域 P3** 实时切换（旧主机自动隐藏）；macOS 显式固化 `SCStreamConfiguration` 与 `VideoToolbox` VUI（`P3_D65` / `ITU_R_709_2`），Windows 统一 GPU/CPU BT.709 Range 精度并在 P3 模式下将 WCG/HDR 源映射至 Display P3 写入 MFT 属性，HarmonyOS（`OH_COLORSPACE_BT709_LIMIT` / `OH_COLORSPACE_DISPLAY_P3_LIMIT`）与 Android 硬件解码器对齐 Surface 色彩空间，桌面端同步展示当前生效色彩空间。
- **双桌面端屏幕排列记忆与重连恢复（`apps/macos-host`、`apps/windows-host`，PR #45）**：按设备持久化 **「锚点显示器 + 精确相对偏移 `(dx, dy)`」**，支持桌面端拓扑画布拖拽与系统显示设置调整后的双向回写，在冷连、USB 拔插、休眠唤醒及切换工作模式重连后自动按记忆位置恢复副屏布局而不被系统默认布局覆盖。
- **插线自动连接开关与 Android USB 自启动控制（`apps/macos-host`、`apps/windows-host`、`apps/android-client`，PR #45）**：桌面端「设置」新增全局 **「插入设备时自动连接」** 开关，设备菜单支持 **「设为仅手动连接」**（关闭后发现设备不自动发送 `AOA START`，在左侧显示「待连接设备」供按需点击连接，避免打断纯充电或文件传输）；Android 端将 `USB_ACCESSORY_ATTACHED` 拆至独立 `<activity-alias>`，支持在设置页动态开关「USB 连接时自动唤起应用」。
- **HUD 一键「仅笔防误触」锁与原生双指画布手势透传（`core/`、四端，PR #42、#43、#44）**：鸿蒙与 Android 全屏 `DisplayHudOverlay` 展开栏及设置页新增「仅笔防误触」锁定开关（开启后画面内屏蔽单指触控，仅保留手写笔直画与双/三指画布手势）；新增 `kInputCapCanvasNativeTouch (0x0100)` 与 `kInputFlagCanvasTouch (0x0020)`，双指画布缩放/平移/旋转在 Windows 优先直通原生 `PT_TOUCH`（不可用时降级为连续 `Ctrl + Wheel` 平滑缩放），在 macOS 映射为原生平滑缩放手势。

### ⚡ 性能与体验优化
- **数位屏绘画防误触体系升级（CSP 专项，四端，PR #43、#44）**：鸿蒙与 Android `PenInputRouter` 改为严格按 `Pen / Rubber` 工具类型筛选活跃触点（杜绝手腕并存时串点），`CanvasGestureRecognizer` 跨抬笔持久化保留尚未离屏的 `ignoredPalmIds` 掌压屏蔽；抬笔单指防误触保护窗由 `150 ms` 提升至 **`450 ms`（悬停期间持续刷新）**，并与桌面端 `450 ms` 笔触互斥保护协同，彻底消除手腕压屏快画时的线条粘黏、折返锯齿与误触。
- **隐私政策与官网文档同步（四端、`docs/`、`website/`，PR #45）**：同步更新四端隐私说明（补充按需前台麦克风权限与不做后台录音声明）、中英文 README、各端工程文档与官网特性介绍。

### 🐛 问题修复
- **修复 macOS Host 停止串流服务时未提前通知设备端退出工作模式的问题（`apps/macos-host`，PR #39、#40）**：停止串流服务时先向每个活动会话发送 `PeerDisconnected` 并限时等待 USB 写入完成后再释放链路，确保已连接的客户端在各工作模式下及时退出当前画面并返回首页。
- **修复高强度绘画、USB 异常断开与重连路径的状态机与清理边界（`apps/macos-host`、`apps/windows-host`、`apps/harmonyos-client`、`apps/android-client`，PR #45）**：加固 `HoverExit / Cancel / 切模式 / 断连` 路径下的输入与鼠标状态归零，清理 USB 异常断开与重连时的残留状态，提升连续推流与高频热切稳态表现。

安装、驱动说明与下载请见 [README.md](./README.md) 与 [官方宣传站](https://supremacysakura.github.io/desk-mate/)。

---

## [v1.19.0] - 2026-12-10

相对 `v1.18.1` 的主要差异：

### ✨ 新增功能
- **纯 USB 零权限跨端文本剪贴板同步（`core/`、`apps/macos-host`、`apps/windows-host`、`apps/harmonyos-client`、`apps/android-client`，PR #31、#34、#35）**：基于 `0x18 ClipboardSync` 协议与低优先级调度队列，实现 macOS / Windows / HarmonyOS NEXT / Android 双向 UTF-8 纯文本同步（单次上限 64 KB、1500 ms 防回环去重，不抢占 60/90/120 Hz 音视频主链路）；鸿蒙端采用 `PasteButton` 安全控件规避受限权限审核，移动端全程零新增网络与剪贴板读取权限，四端设置页均提供独立开关与轻提示反馈。
- **Windows 一体化安装器与提权自动更新（`apps/windows-host`，PR #30）**：新增基于 Inno Setup 6 的单文件安装器（`DeskMate-v1.19.0-windows-x64-setup.exe`），自动检测并按需静默安装 Parsec 虚拟屏驱动（已安装自动跳过，卸载默认保留驱动），同时继续保留绿色便携 `.zip`；应用内自动更新支持在受保护目录（`%ProgramFiles%\DeskMate`）触发一次性 UAC 提权原地替换、同步刷新卸载项版本号并以普通权限重启。
- **macOS 零成本安装降门槛（`apps/macos-host`、`scripts/`，PR #32）**：优化 `.dmg` 安装窗口视觉布局、拖拽引导与内嵌《首次打开说明》；新增官方 Homebrew Cask（`--no-quarantine`）模板与版本自动同步流程。
- **官网国内高速下载分流与安装指引升级（`website/`，PR #32）**：下载区新增国内加速线路切换胶囊（持久化记忆选择并支持 SHA-256 一键核对）、预留国内仓库直链槽位、Windows 端主推一体化安装器并保留便携包入口，新增 macOS DMG / Homebrew 双 Tab 安装指引。

### ⚡ 性能与体验优化
- **双端休眠 / 合盖 / 锁屏唤醒自动恢复（`apps/macos-host`、`apps/windows-host`，PR #33）**：macOS 与 Windows 主控端在系统休眠、合盖或锁屏唤醒后自动执行防抖重扫并恢复副屏连接、记忆方位与 HiDPI 缩放档位，不再误弹「连接已意外断开」。
- **5 类精准“人话”首连故障归因与诊断摘要（四端全覆盖，PR #33）**：桌面端与移动端统一覆盖「仅充电线/无数据通路」「设备未点允许授权」「端口被其他软件占用」「Windows 缺 WinUSB」「疑似设备不支持 AOA」5 类精准归因，配套一键修复动作与「复制诊断摘要」。

### 🐛 问题修复
- **修复 Windows 物理主屏开启 HDR / WCG 时镜像模式画面发虚泛白（`apps/windows-host`，PR #37）**：升级至 `IDXGIOutput5::DuplicateOutput1` 采集线性 scRGB / PQ 帧并结合系统 `SDRWhiteLevel` 完成 GPU HDR→sRGB 色调映射、显式禁用显卡自动视频滤镜、采用线性空间 Lanczos-2 缩放，并支持运行中开关 HDR 时自动重建采集管线。
- **修复 macOS 设备列表归并去重时偶发丢失已保存缩放档位与镜像源设置的问题（`apps/macos-host`，PR #33）**：确保设备重连归并时完整保留并及时应用已记忆的 HiDPI 缩放档位与镜像源显示器设置。

安装、驱动说明与下载请见 [README.md](./README.md) 与 [官方宣传站](https://supremacysakura.github.io/desk-mate/)。

---

## [v1.18.1] - 2026-12-10

相对 `v1.18.0` 的主要差异：

### ✨ 新增功能
- **鸿蒙 / Android 电脑端下载地址提示卡（`apps/harmonyos-client`、`apps/android-client`，PR #27）**：双端客户端在首页未连接引导区与设置 / 关于页新增「电脑端下载」提示卡，展示官网与 GitHub Releases 地址，仅提供纯文本展示与免权限本地复制，零外链跳转与零新增网络权限。

### ⚡ 体验优化与文档同步
- **中英文 README 与 Windows Ink 使用指引更新（`README.md`、`README.en.md`、`website/`，PR #26）**：更新中英文 README 展示截图、官网入口与目录锚点；在官网 Windows 指南与数位屏文档补充 Windows Ink（`WM_POINTER`）与 Krita 输入 API 切换说明。

### 🐛 问题修复
- **修复鸿蒙副屏 / 镜像模式数位屏直画不可用与 macOS 镜像笔边界（`apps/harmonyos-client`、`apps/macos-host`，PR #25）**：在鸿蒙 `XComponent` 上方新增透明 ArkTS 交互承接层，彻底解决 `libraryname` 吞掉 ArkTS 触控 / 悬停事件导致的扩展屏 / 镜像屏手写笔直画与 10 秒笔激活双指手势不可用问题；macOS 端补齐镜像副屏 `targetBoundsForPen` 边界映射。
- **修复核心心跳误断连与 Windows 虚拟屏 / 多屏合成笔坐标（`core/`、`apps/windows-host`，PR #25）**：`core/src/session.cpp` 调整 `EndpointCore::pump()` 为先消费接收缓冲区再判超时；Windows 端引入每链路异步 `CaptureSyncWorker` 将虚拟屏建屏 / 采集初始化移出 USB 心跳线程，彻底消除慢速建屏触发 3 秒心跳断连；同步修复 Windows `InjectSyntheticPointerInput` 相对虚拟桌面左上角 `(SM_XVIRTUALSCREEN, SM_YVIRTUALSCREEN)` 坐标偏移、拓扑变化自动重建合成笔句柄、Per-Monitor V2 DPI 守卫及多屏目标同步。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.18.0] - 2026-12-09

相对 `v1.17.0` 的主要差异：

### ✨ 新增功能
- **自定义压感曲线与实时试笔预览（`apps/harmonyos-client`、`apps/android-client`）**：纯客户端归一化重映射（零协议 / 主控端改动），提供「轻柔 / 线性 / 偏硬」3 档快捷预设与双控制点三次贝塞尔曲线画布（257 点 LUT 零分配评估），内置旁路实时试笔预览区与等宽压感数值反馈，本地持久化并同时作用于数位屏直画与纯数位板模式。
- **笔手并行双指画布手势与 10 秒防误触门控（四端）**：鸿蒙与 Android 同步支持双指捏合缩放 / 平移、双指轻点撤销与三指轻点重做（复用既有 `TrackpadSurface` 触控板与 HID 快捷键通道，零新增协议字段；附 Quiet Squircle 撤销 / 重做轻提示），纯数位板模式常开且单指防误触屏蔽，扩展 / 镜像屏默认采用「用笔后 10 秒内自动激活」门控防止日常手指办公误触发；macOS 与 Windows 主控端同步支持纯数位板下的 `TrackpadSurface` 双指手势路由并保留 ExpressKeys 按住状态。

### ⚡ 体验优化与文档同步
- **数位板界面视觉与操控体验打磨（`apps/harmonyos-client`、`apps/android-client`）**：侧栏 ExpressKeys 全方案（1–10 键）统一固定 `52 vp/dp` 按键高度与顶部起排可滚动布局，消除不同预设方案间按键尺寸跳变；统一数位板顶栏胶囊与侧栏同心圆角体系。
- **官网与在线文档补齐数位屏 / 数位板专题（`website/`、`docs/`）**：官网落地页新增数位屏与纯数位板功能展示，文档站新增《数位屏与数位板》独立指南并同步更新设计文档与 AGC 提审口径。

### 🐛 问题修复
- **修复手写笔离屏与抬笔时桌面光标位置跳动（四端）**：鸿蒙与 Android 客户端在 `HoverExit / Cancel` 时严格复用离屏前最后有效坐标并为抬笔 `Up` 增加异常跳点保护；macOS `postTabletProximity` 显式绑定当前光标位置、macOS 与 Windows 主控端在 `HoverExit / Cancel` 时保持原光标位置不再偏移。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.17.0] - 2026-12-09

相对 `v1.16.0` 的主要差异：

### ✨ 新增功能
- **全端数位屏直画与纯数位板模式（`WorkMode::DrawingTablet = 4`，`core/`、`apps/macos-host`、`apps/windows-host`、`apps/harmonyos-client`、`apps/android-client`）**：
  - **协议与零视频保活（`core/`）**：新增 `kInputCapStylusPen (0x0040)`、`PenInputEvent`（32 字节压感 / 倾角 / 悬停 / 橡皮擦 / 侧键事件）、`ControlOpcode::TabletTargetInfo (0x0E)` 目标物理屏尺寸同步及 8 ms 无视频流保活，保持 `proto_rev = 1` 向后兼容。
  - **桌面端免驱笔注入与目标屏选择（`apps/macos-host`、`apps/windows-host`）**：macOS 主控端通过纯用户态 `CGEvent`（`tabletProximity` + `tabletPoint`）、Windows 主控端通过原生 Windows Ink（`CreateSyntheticPointerDevice(PT_PEN)`）免驱注入压感、倾角、悬停、橡皮擦与侧键；切入纯数位板模式后自动销毁虚拟扩展屏，并支持在桌面端拓扑画布中选择映射目标物理显示器。
  - **平板端数位屏直画、纯数位板画布与可自定义 ExpressKeys（`apps/harmonyos-client`、`apps/android-client`）**：扩展屏与镜像屏支持直画及 150 ms 抬笔防误触旁路；纯数位板模式提供 OLED 深色画布、等比居中 / 铺满全屏感应区映射、0 延迟双环跟手光标，Android 端同步支持 `MotionEvent` 历史批量采样与实体笔侧键透传；内置可自定义多方案 ExpressKeys 快捷键栏（3 套内置预设、最多 12 套方案、每套 1–10 槽位、4 种动作、全方案可重命名及分组可视化选键编辑器）。
- **中文宣传官网与在线文档站（`website/`、GitHub Pages）**：上线桌伴副屏静态官网与在线使用文档，支持随 GitHub Release 自动同步多端下载清单与校验信息。
- **跨平台 PR 门禁 CI 与 Gate 4A 性能基准套件（`.github/workflows/ci.yml`、`probes/`）**：补齐 Ubuntu / macOS / Windows MSVC / Android 离线打包与纯 Java 逻辑单测 PR 门禁，新增端到端帧率与延迟量化基准套件。

### ⚡ 体验优化与文档同步
- **同步鸿蒙版上架华为应用市场指引（`README.md`、`README.en.md`、`docs/harmonyos-appgallery-release.md`、`website/`）**：补充华为应用市场直接搜索安装说明与上架流程指引。
- **补齐数位板设计、镜像模式、画质与缩放文档（`docs/drawing-tablet-design.md`、`docs/protocol.md`、`docs/architecture.md` 等）**：新增数位屏与数位板设计规范，并校准镜像主屏、画质/码率控制与 HiDPI 缩放的文档口径。

### 🐛 问题修复
- **修复 Windows 外接屏「仅第二屏幕」被误强制扩展、平板画面发灰与冷启动首连采集失败（`apps/windows-host`）**：修正 `VirtualDisplayManager` 多屏拓扑处理、色彩空间与限幅范围映射，以及冷启动首次采集初始化竞态。
- **修复 Android 卓易通 / 鸿蒙内核 USB AOA 读写互锁、`VideoDecoder` 溢出卡首帧与启动崩溃（`apps/android-client`）**：恢复单线程 `write-before-read` 单 `POLLIN` 许可模型消除握手死锁；`VideoDecoder` 队列溢出不再破坏活跃 GOP 并按 2 秒冷却自动请求 IDR 关键帧；修复首次未授 USB 配件权限时的启动崩溃。
- **修复共享核心 `EndpointCore::flush()` 多小包合包时的 `std::deque` 悬垂引用丢包问题（`core/`）**：改为 O(1) 安全合包，消除高频输入批发送时在 `libc++` 下的未定义行为与丢包。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.16.0] - 2026-12-06

相对 `v1.15.0` 的主要差异：

### ✨ 新增功能
- **镜像主屏模式（四端热切换）**：激活协议中预留的 `WorkMode::MirrorDisplay = 3`，四端同步支持「扩展副屏 / 镜像主屏 / 键盘与触控板」不断链热切换。切入镜像后自动销毁虚拟扩展屏、把窗口回收至主屏并等比镜像物理显示器；多物理屏主机可在桌面端指定镜像源，无物理屏主机优雅拒绝；镜像态提供黑边防误触与物理屏坐标精确反向触控。
- **文字清晰度模式与最高码率上限（设备端单一控制源）**：新增 `ControlOpcode 0x0D`（`SetStreamQuality`），移动端设置页提供**画质模式（标准 / 文字清晰）**与**最高码率（自动 / 15–80 Mbps）**两项不断流热更新配置，桌面端只读展示当前生效档位与实时码率；能力位 `kInputCapStreamQuality` 协商保证旧版主机 / 客户端自动降级不报错，全程维持 4:2:0 硬解 100% 兼容。
- **HiDPI 快捷缩放（桌面端）**：屏蔽 macOS 逻辑分辨率与 Windows DPI 缩放的平台差异，在拓扑画布左下角状态胶囊与设备 `⋯` 菜单提供统一 3 档语义缩放（**较大文字 / 默认 / 更多空间**）并按设备记忆；macOS 预发布 3 档真 2x HiDPI 模式秒切不断流，Windows 通过 Win32 `DisplayConfig` 仅对虚拟屏调节 DPI。
- **Windows 原生光标缩放与 UsbDk 一键兜底（`apps/windows-host`）**：新增与 DPI 档位联动的原生光标缩放；新增随包分发的 UsbDk 安装器与界面引导，AOA 链路改为 **WinUSB 优先 + 一次性 UsbDk 切换兜底**（跨后端按 VID:PID 匹配）。
- **Android 端功能与界面全面对齐鸿蒙（`apps/android-client`）**：
  - **键盘与触控板模式**：新增 `KeyboardLayout` 与 Canvas 渲染的 `KeyboardTrackpadView`（macOS / Windows 双键位布局、掌压抑制、物理左右键），以及 `TouchBarPanelView` / `TouchBarFluidSliderView`（实时歌词、12 频段频谱、快捷宏、`fn` 瞬切 `F1–F12`、粒子流光滑条）。
  - **工作模式热切换与 Touch Bar 桥接**：native / JNI 侧补齐 `SetWorkMode` 热切换、原始 HID / 触控板透传与 Touch Bar `0x10..0x17` 状态订阅 / 动作桥；新增独立 `AccessoryIo` 异步读线程与 250 ms 键鼠模式保活。
  - **后台音频保活**：新增 `BackgroundAudioService`，与鸿蒙 `BackgroundAudioKeeper` 行为对齐，仅在开启电脑音频路由期间维持后台播放，空闲 3 秒后自动释放播放器。
  - **首页 / 设置 / 诊断 / 关于页重构**：统一顶部导航外壳、活跃主机主卡 + 工作模式卡片、最近主机记录、5 分类设置页（带原地弹簧转场）、15 行诊断页与可拖拽贴边的 `DisplayHudController`。

### ⚡ 体验优化与界面重构
- **macOS 改用标准应用菜单（`apps/macos-host`）**：按 Apple HIG 安装「应用 / 文件 / 编辑 / 显示 / 窗口」标准菜单，退出统一走应用菜单的 `terminate:`（⌘Q），移除菜单栏状态图标，点击 Dock 图标可重新打开主窗口；采集停止改到主 run loop，退出不再卡死。
- **连接后停留在 Android 首页（`apps/android-client`）**：接入成功后不再自动跳入副屏画面，停留在首页由用户显式选择工作模式。
- **协议与文档同步（`core/`、`docs/`）**：新增镜像模式、画质 / 码率控制与能力位的线缆契约并补齐单元测试；新增 [docs/pro-display-design.md](./docs/pro-display-design.md)，同步更新 `docs/protocol.md`、`docs/architecture.md`、`docs/touch-bar-design.md`、`docs/ui-design.md` 与 `docs/verification-notes.md`。
- **Quiet Glyph 图标扩展至 Android（`shared/icons/`、`scripts/generate-android-icons.py`）**：新增 13 个单色描边 drawable（含四向箭头、亮度、截图、播放控制与音量），与鸿蒙 / macOS / Windows 保持同一图标集。

### 🐛 问题修复
- **修复 macOS 退出时界面卡死的问题（`apps/macos-host`）**：长按 ⌘Q 的自定义快捷键改回系统标准 `terminate:` 菜单项，并在主 run loop 上停止采集，退出路径不再冻结。
- **修复 Android 会话重置后配件读线程停摆的问题（`apps/android-client`）**：会话重置时重启 `AccessoryIo` 读线程，避免键鼠模式与 Touch Bar 事件不再送达。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.15.0] - 2026-12-05

相对 `v1.14.0` 的主要差异：

### ✨ 新增功能
- **全端竖屏（Portrait）扩展副屏（`apps/harmonyos-client`、`apps/android-client`、`apps/macos-host`、`apps/windows-host`、`apps/common`）**：
  - **设备端横 / 竖 / 自动旋转三档方向（鸿蒙 + Android）**：「扩展副屏」新增 `landscape`（默认）/ `portrait` / `auto` 三档方向设置，全屏 `DisplayHudOverlay` 悬浮栏提供一键横竖屏翻转（翻转后按真实宽高重新上报并触发 `PeerReconnect` 同链路软重连，自动旋转带 600 ms 防抖）；「键盘与触控板」保持横屏自适应，接入前手机仍锁定竖屏；竖屏安全区按上下挖孔与四角圆角重新计算（横屏改为左右挖孔 + 圆角避让），预设与自定义分辨率按方向自动转置，异比例画面继续等比居中。
  - **共享核心竖屏能力集（`apps/common`）**：`make_device_capabilities` 在 `height > width` 时改为上报竖屏分辨率（`1840×2800@120/60`、`1200×1920@60`、`800×1280@60`），横屏保持原集合，平台契约测试同步覆盖竖屏候选与方向一致性。
  - **macOS Host 竖屏虚拟屏（`apps/macos-host`）**：`DisplaySession` 按 `height > width` 判定竖屏并放宽逻辑尺寸下限（竖屏 `480×640`、横屏 `640×480`），HiDPI 判定改用 `max(pixelWidth, pixelHeight) >= 1600`，竖屏同样可发布 2x 模式。
  - **Windows Host 竖屏采集与旋转（`apps/windows-host`）**：`capture_encoder.cpp` 新增 DXGI 输出旋转感知与旋转着色器管线（按 `DXGI_OUTDUPL_DESC.Rotation` / 输出描述校正采集方向），`virtual_display.cpp` 改用 `EnumDisplaySettingsExW(..., EDS_ROTATEDMODE)` 枚举全方向模式并支持 `DMDO_90` 竖屏兜底旋转，横竖屏切换始终命中目标方向的最佳模式。
- **Windows 工作台一键绑定 WinUSB 与 USB 端口冲突处理（`apps/windows-host`）**：
  - **内置 `libwdi` 独立助手一键绑定**：新增 `usb_onboarding.cpp` 与随包分发的 `drivers\wdi-bind.exe`（LGPL-3.0，基于 `libwdi 1.5.1`，由 `tools/wdi-bind/build-wdi-bind.ps1` 在远程构建机编译），工作台检测到 AOA 接口缺少 WinUSB 时直接弹出「一键绑定 WinUSB」，确认管理员授权后静默完成绑定；白名单严格限定 `18D1:2D00..2D05`（含复合设备 `MI_00`），绝不覆盖 `12D1:5000`（HDC）或 MTP 接口。
  - **USB 占用进程检测与一键关闭**：自动扫描并指明占用 USB 接口的 `adb.exe`、`hdc.exe`、华为手机助手（`HiSuite` 及后台服务）等进程与 PIDs，提供「一键关闭」（优先 `adb kill-server` / `hdc kill` / 优雅停服，关闭后自动复检并提示 IDE 是否重新拉起），并在「设置 → 环境与驱动 → USB 端口占用」提供手动扫描入口。
  - **构建与契约测试**：`scripts/build-windows-remote.sh` 同步构建并取回 `drivers\wdi-bind.exe`、按需上传 `libwdi-1.5.1` 源码；`tests/contract_tests.cpp` 新增 AOA 硬件 ID 白名单与冲突进程 / 服务分类的跨平台单元测试。
- **macOS 长按 ⌘Q 退出（`apps/macos-host`）**：新增 `HoldToQuitShortcut.swift`，DeskMate 在前台时需持续按住 **⌘Q** 约 1 秒才会退出，短按不再误退；菜单栏图标「退出」仍可立即退出。附带 `tests/hold_to_quit_test.swift` 单元测试并接入 `make -C apps/macos-host test`。

### ⚡ 体验优化与界面重构
- **Touch Bar 歌词匹配升级为多源并发竞优与严格拒识（`apps/macos-host`、`apps/windows-host`、`docs/touch-bar-design.md`）**：
  - **两阶段检索与综合打分**：第一阶段保留原始曲名中的版本修饰词（`(Live)`、`Remix`、`Cover`、`Acoustic`、`粤语` 等）并携带 `album` 与曲目时长并发检索四源，仅在无达标候选时才触发去修饰词降级检索；评分统一在繁转简与去标点归一后计算标题 / 全歌手 bigram 相似度、专辑匹配度、时长差（`≤1.5s` 最高加权、`>10s` 直接否决）与版本 / 语种冲突重罚。
  - **播放源感知路由与宁缺毋滥**：按当前 `sourceApp` 为同源词库加权（网易云 / QQ 音乐 / 酷狗 / LRCLIB），四源并发竞优取最高分；相似度或总分未达置信度门槛（有时长 ≥78、无时长 ≥68）时直接返回空歌词且不写缓存，避免冷门歌误命中错词污染缓存。
  - **缓存与前瞻补偿**：双端统一以 `title|artist|duration_s` 生成 `track_id` 并持久化 `v4_<track_id>`（含双语翻译副行与兜底封面），命中缓存 < 1 ms；播放态默认叠加 `220 ms` 端到端链路前瞻补偿。
- **鸿蒙端副屏方向与键盘模式的方向解耦（`apps/harmonyos-client`）**：`preferredOrientationForPage` 区分接入前 / 键盘模式 / 副屏三态，副屏按方向设置走 `AUTO_ROTATION_PORTRAIT` / `AUTO_ROTATION_RESTRICTED` / `AUTO_ROTATION_LANDSCAPE`，`computeDisplayMetricsPx` 支持按目标方向转置分辨率上报；设置页与 HUD 新增方向选择与一键翻转入口。
- **Android 端方向与安全区同步（`apps/android-client`）**：`DeviceLayout` 新增 `landscape / portrait / auto` 方向归一化与 `SENSOR_PORTRAIT` / `FULL_USER` / `SENSOR_LANDSCAPE` 映射，`MainActivity`、`SettingsSection`、`DisplayHudController` 与 `client_engine.cpp` 同步支持竖屏视口、安全区与翻转软重连。
- **文档与验证口径收敛（`docs/protocol.md`、`docs/architecture.md`、`docs/harmonyos-appgallery-release.md`、`apps/macos-host/README.md`、`apps/windows-host/README.md`、`README.md`、`README.en.md`）**：协议文档改为描述当前 V1 实现与向后兼容边界，历史 Gate 0–4A 探针与实测记录统一归档到 `docs/verification-notes.md` 与 `probes/`；架构文档补齐系统音频路由与竖屏副屏；Windows 驱动章节改写为一键绑定 + 冲突检测 + Zadig / UsbDk 兜底；应用市场上架文档的帧率与延迟表述改为与实机一致；macOS 文档补充自动虚拟扩展屏与长按 ⌘Q 说明。

### 🐛 问题修复
- **修复 Windows 虚拟屏在竖屏目标下只能命中横屏模式的问题（`apps/windows-host`）**：`apply_best_mode_for_monitor` 改为按目标方向（`DMDO_90` / `DMDO_DEFAULT`）筛选候选并在缺失时回退枚举，横竖屏切换不再出现方向错配。
- **修复 Windows 采集在输出旋转变化后画面方向错误的问题（`apps/windows-host`）**：采集管线显式跟踪 `DXGI_MODE_ROTATION`，在输出重建与 duplication 切换时刷新旋转状态，避免竖屏输出下画面被错误裁剪或倒置。
- **修复 macOS 竖屏虚拟屏因逻辑尺寸下限被放大到横屏比例的问题（`apps/macos-host`）**：竖屏使用独立的逻辑宽高下限，避免小尺寸竖屏副屏被拉伸为横屏逻辑分辨率。
- **修复 Windows 无虚拟显示器驱动时会静默镜像 / 劫持主屏的表述与行为口径（`README.md`、`README.en.md`、`apps/windows-host/README.md`）**：明确 DeskMate 不会静默劫持或镜像主屏，仅支持手动选择电脑已有的物理显示器。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.14.0] - 2026-12-04

相对 `v1.13.0` 的主要差异：

### ✨ 新增功能
- **全端工作模式热切换与「键盘与触控板模式」（`core/`、`apps/macos-host`、`apps/windows-host`、`apps/harmonyos-client`）**：
  - **协议扩展与无感热切换（`core/`）**：新增 `ControlOpcode::SetWorkMode (0x0C)`（`ExtendedDisplay` / `KeyboardTrackpad` / 预留 `MirrorDisplay`）、向后兼容的 13 字节 `StreamPrepare` 主机能力回传（`kClientConfigFlagExtendedPrepare (0x0100)`，携带 `host_os`、`trackpad_backend`、`input_capabilities`）、独立触控板帧标识 `kInputFlagTrackpadSurface (0x0008)`、物理左右键按压事件 `kInputFlagTrackpadButtonEvent (0x0010)`、`InputKind::Key` 完整 USB HID Usage ID（Page `0x07` / Consumer Page `0x0C`）+ 修饰键快照自愈 / 全键释放（`ReleaseAll`），以及 `PacketHeader.timestamp_us` 客户端单调时间戳透传。副屏与键鼠模式热切换不断开 USB、不销毁虚拟屏，音频串流与本机静音路由在切模式时保持不中断，切回副屏立即强制首帧 IDR 快速出画。
  - **macOS Host 原生优先 + Quartz 降级引擎（`apps/macos-host`）**：具备 Virtual HID 权限时直通原生 `DMVirtualHID` 妙控板管线，否则走 `QuartzTrackpadSurfaceState`（One-Euro 滤波、分段 S 曲线加速、120 Hz `CGMomentumScrollPhase` 像素级惯性滚动与落指即刹、三指手势、轻拍/右键/双击拖移与物理左键拖拽）；`HidUsageKeyMap` 映射全量 HID Page `0x07` 与 Consumer 媒体键，断连、退后台或切换模式时自动释放全键防卡键。
  - **Windows Host 纯用户态物理触控与 HID 注入（`apps/windows-host`）**：新增 `TrackpadEngine`，无需精密触控板驱动即可完成 120×72 mm 物理映射、One-Euro 滤波、分段 S 曲线、轻拍/右键/轻拍拖拽/三指拖移/物理左键拖拽、高精度 sub-120 `WHEEL`/`HWHEEL` + 120 Hz 惯性动量滚动、三指手势与双指捏合缩放，配合 Set-1 ScanCode / Consumer VK 注入与修饰键自愈/`ReleaseAll`。
  - **HarmonyOS 端横屏全键盘与多点触控板界面（`apps/harmonyos-client`）**：上线 `KeyboardLayout.ets` 与 `KeyboardTrackpadView.ets`，自动根据主机系统切换 macOS（`Cmd / Option`，`Caps Lock` 键位为「中/英」输入法切换、`fn + 中/英` 保留大写锁定）与 Windows（`Ctrl / Win / Alt`）键位布局；平板支持「键鼠 / 键盘 / 触控」三态切换（单键盘模式提供含 `Esc` 与 `F1–F12` 的完整 6 行布局），手机端自动横屏、默认进入全屏键盘并支持「键盘 / 触控」二态切换；触控板底部提供物理左键按压拖拽区与右键区，支持顶栏统一「调校」抽屉（键位布局、指针/滚动倍率）、双区独立和弦多指触控、修饰键单击保持/双击锁定、75 ms 击键防误触冷却、9 vp 边缘死区、柔和线性振动反馈（`ohos.permission.VIBRATE`）以及非主动断连时原地自动重连（最多 5 次）；全屏 HUD 新增「键鼠」快捷切换入口，首页「键盘与触控板」卡片正式启用。
- **跨平台 Touch Bar 与媒体/系统控制（`apps/macos-host`、`apps/windows-host`、`apps/harmonyos-client`、`docs/touch-bar-design.md`）**：
  - **鸿蒙端 Touch Bar 与粒子流光滑条（`TouchBarPanel.ets`、`TouchBarFluidSlider.ets`）**：内置于键盘与触控板页面顶部，采用 Quiet Glyph 单色描边图标，支持专辑封面极光底纹与原生 `PixelMap` 解码、12 频段彩虹渐变音频频谱、逐句歌词进度与左右轻扫切歌、独立 Canvas 粒子流光音量/亮度滑条（1:1 跟手、橡皮筋回弹、里程碑触觉与粒子反馈，完整适配系统减弱动态效果）、IDE / 网页 / 效率分组组合快捷键（分段时序发送防丢修饰键）与 macOS 中英文切换按钮（Windows 端自动隐藏）。
  - **macOS Host 媒体事件流采集（`apps/macos-host`）**：新增轻量原生适配器 `DMMediaRemoteAdapter`（`libDMMediaRemoteAdapter.dylib` + `dm-mediaremote-adapter.pl`，由系统 `/usr/bin/perl` 按需拉起，无需关闭 SIP），零轮询监听 `MediaRemote` 系统通知流，后台实时同步曲目元数据、封面、播停状态与精确时间戳并执行播停/切歌/Seek，配合多源在线 LRC 歌词（中文词源优先与简繁自动归一）及 `DisplayServices` 屏幕亮度读写。
  - **Windows Host SMTC、进程环回频谱与显示器亮度控制（`apps/windows-host`）**：新增纯 C++ 裸 WinRT COM ABI 封装 `winrt_smtc_abi.hpp`（运行时动态加载 `combase.dll` / `shcore.dll`，兼容 `llvm-mingw` 静态便携构建），通过 SMTC 读取曲目、精确时间轴、专辑缩略图（缺失时网易云封面兜底）与媒体控制；`audio_capture.cpp` 在非本机静音状态下同样启用 Windows 10/11 进程环回（`VAD\Process_Loopback`）为 Touch Bar 提供实时 512 点 FFT 频谱；通过 WMI `root\WMI`（笔记本内置屏）与动态加载 `dxva2.dll` DDC/CI（外接显示器）支持异步亮度读写。
- **鸿蒙端合规后台音频保活（`apps/harmonyos-client`）**：在 `module.json5` 声明 `ohos.permission.KEEP_BACKGROUND_RUNNING` 与 `audioPlayback` 后台模式，新增 `BackgroundAudioKeeper.ets` 管理 `AVSession` 与长时任务；仅在开启电脑音频路由期间（含副屏与键鼠模式）维持后台与熄屏播放，停止路由超过 3 秒后自动关闭 `OHAudio` 渲染器并释放后台任务。
- **跨端 USB AOA 主机唯一身份识别与多电脑历史记录（macOS / Windows / HarmonyOS）**：macOS Host（`gethostuuid` + 电脑名）与 Windows Host（`MachineGuid` + 电脑名）在 AOA 握手阶段通过 `serialNumber`（`dm:v1:<os>:<hash16>`）与 `description`（`DeskMate · <主机名>`）稳定透传主机身份；鸿蒙端按主机独立持久化「最近连接过的电脑」并展示系统标签与主机名（向后兼容 Android 与旧版主控端）。
- **AGC 隐私声明托管协议上线（`docs/harmonyos-appgallery-release.md`）**：完成华为应用市场「桌伴副屏隐私协议」托管配置（协议 ID `2096668525631380224`，生效日期 2026-12-02），并在上架文档中补充协议链接与填写位置。

### ⚡ 体验优化与界面重构
- **副屏「虚拟妙控板 / 虚拟触控板」统一升级为键鼠同款物理触控板引擎（`apps/macos-host`、`apps/windows-host`、`apps/harmonyos-client`）**：macOS 副屏 `virtualTrackpad` 模式复用 `QuartzTrackpadSurfaceState`（具备 Virtual HID 权限时仍优先走原生妙控板），Windows 副屏 `VirtualTrackpad` 模式复用 `TrackpadEngine` 并移除旧版 0.36 秒长按锁拖冲突分支；鸿蒙端新增 `setDisplayTrackpadTuning` NAPI 接口透传指针与滚动速度倍率，使两模式触控手感一致。
- **鸿蒙端首页架构重构、全页导航统一与微动效升级（`apps/harmonyos-client`）**：
  - **统一顶部导航与首页布局**：首页、设置页、诊断页与关于页共享统一顶部导航栏；已连接态改为活跃主机主卡 + 数据驱动模式卡片列表，未连接态采用紧凑状态胶囊并默认收起三步连接指引；适配平板多列网格与手机可滚动单列布局，精简「关于」页面信息行（保留「当前版本」「联系邮箱」「联网与权限」）。
  - **全屏 HUD、设置页与无障碍动效**：`DisplayHudOverlay` 展开按钮支持 1:1 跟手拖拽、动量贴边吸附与 3.5 秒空闲半隐淡出，采用磨砂材质与等宽数字（`tnum`）；设置页分辨率与帧率展开区升级为自适应等宽网格；新增 `Motion.ets` 订阅系统「减弱动态效果」并自动降级动画。
- **Quiet Glyph 图标集扩展至 40 个（`shared/icons/`）**：新增 `brightness`、`screenshot`、`play`、`pause`、`skip-back`、`skip-forward`、`music`、`audio-low` 及四向箭头共 12 个单色描边图标，同步更新 `manifest.json`、预览页及三端生成数据，统一覆盖 Touch Bar 与键盘方向键键帽。

### 🐛 问题修复
- **修复 macOS 打包产物继承高版本 Homebrew `libusb` 导致低版本 macOS 无法启动的问题（`apps/macos-host`）**：新增 `scripts/build-libusb.sh` 按 `MACOSX_DEPLOYMENT_TARGET=15.0` 从源码编译校验 `libusb 1.0.30`（杜绝高版本 SDK 引入 `_pipe2`）；`Makefile` 执行 `make dmg` 时自动检测并按需重链低版本兼容 `libusb`；`scripts/package-dmg.sh` 与 `tests/contract.sh` 增设 `LC_BUILD_VERSION` / `LC_VERSION_MIN_MACOSX` 门禁校验。
- **修复升级后设备历史记录出现重复条目（`apps/harmonyos-client`、`apps/macos-host`、`apps/windows-host`）**：鸿蒙端 `UiModels.ets` 归一化并合并旧版占位/非规范主机 ID 与新版 `dm:v1:<os>:<hash16>` ID；macOS `PairedDeviceStore.swift` 与 Windows `host_state.cpp` 将临时端口/VID:PID ID（`usb:port:` / `usb:18d1:`）向规范 `usb:<serial>` 归一并在加载与接入时自动合并重复记录。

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

### 🌐 四端品牌统一与合规调整（HarmonyOS / Android / macOS / Windows）
- **四端可见应用名称统一调整为「桌伴副屏」**：
  - 鸿蒙端同步更新 `AppScope/resources/base/element/string.json`、`entry/src/main/resources/base/element/string.json`、`AppScope/app.json5`（`vendor` 改为 `SupremacySakura`）、应用内标题/引导文案与上架指南文档；
  - Android 端更新 `strings.xml`（`app_name`）、品牌标题与连接引导文案；
  - macOS Host 更新 `Info.plist`（`CFBundleDisplayName`、`CFBundleName` 与三项系统权限用途说明）、状态栏/窗口标题、菜单栏浮窗、开机自启与权限引导文案，并将打包产物 `.app` 与 DMG 卷名改为 `桌伴副屏.app` / `桌伴副屏`（自更新同时兼容 `桌伴副屏.app` 与旧版 `DeskMate.app`）；
  - Windows Host 更新 `DeskMateHost.rc`（UTF-8 中文版本信息，配合 `llvm-windres --codepage=65001` 避免乱码）、主窗口与托盘窗口标题/提示/菜单、虚拟屏标签、开机自启与引导文案，并将构建打包输出及远程构建校验适配为 `桌伴副屏.exe`（自更新同时兼容 `桌伴副屏.exe` 与旧版 `DeskMateHost.exe`）；
  - 四端均保留原有包名/Bundle ID、注册表/配置路径及 USB AOA 协议握手字符串不变，确保升级、设置持久化与多端兼容性不受影响。
- **移除鸿蒙端自建首次启动隐私弹窗**：已接入华为应用市场平台隐私托管服务，移除首次进入时的自建 `PrivacyConsentGate` 弹窗及拦截逻辑，消除首次启动弹出双层隐私弹窗的问题；设置页「关于与隐私」完整本地隐私声明入口继续保留。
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

### ⚡ 体验优化与工程重构
- **四端界面与微动效细节打磨（Apple Design × Oink 风格融合，macOS / Windows / HarmonyOS / Android）**：
  - 统一四端三层中性冷调浅/深色表面色阶、高对比主色（`#2E7BFF` / `#3D82FF`，浅深模式主按钮文字统一纯白）、同心圆角层级（`10 / 14 / 18 / 20`）与无描边胶囊/按钮/提示条；
  - 统一四端「凹槽轨道 + 凸起滑块」分段选择器与微紧缩标题字距，弱化静态状态绿点等非必要视觉噪音；
  - 桌面端首页空间拓扑舞台升级为全出血 `20pt` 画布（`22pt` 弱化点阵、居中标签、Oink 式 `2pt` 双环选中光晕，移除底部分割栏并改为左下角悬浮状态胶囊）；
  - 设备端有线链路示意图同步双环推流高亮，全屏 HUD 升级为半透明暗色毛玻璃与等宽单色遥测（仅丢帧 `> 0%` 红字告警）；
  - 补充开关弹簧、按钮 `0.97` 轻触缩放、折叠面板缓出过渡与旋转箭头动效，并在四端全面遵循系统「减弱动态效果 / 禁用动画」无障碍设置。
- **四端统一 Quiet Glyph 图标（macOS / Windows / HarmonyOS / Android）**：新增项目自绘的单色描边图标集与可复现生成器，以 `shared/icons/svg/` 为唯一几何源统一设置分类、页面导航、设备操作与 HUD 图标；macOS 打包 SVG template image，Windows 生成 Direct2D 路径表，HarmonyOS 通过 `StudioGlyph.ets`（`Stack + Path` + `UIContext.vp2px` 物理像素换算）精确居中渲染，Android 生成 framework 兼容的 VectorDrawable。应用图标、菜单栏/托盘状态图、系统品牌 glyph 与原生菜单勾选继续保留各平台实现。
- **移动端设置页分类重排（HarmonyOS & Android）**：重构设备端设置页为分区布局——平板横屏与竖屏统一采用左侧分类导航 + 右侧分组卡片，手机端采用纵向手风琴折叠分组（默认展开「视频」分类），完整保留既有分辨率、帧率、安全区、触控与性能浮窗等设置项及本地持久化逻辑。
- **四端 UI 文件模块化拆分（HarmonyOS / Android / macOS / Windows）**：在不改动界面布局与功能行为的前提下，将单文件过长的 UI 页面按页面与组件拆分为独立文件：HarmonyOS `Index.ets`（3,308 → 1,408 行，拆分出 `UiModels.ets` 与 `components/*`）、Android `MainActivity.java`（3,418 → 1,760 行，拆分出 `UiModels` / `*Section` / `DisplayHudController` / `SettingsCategoryIconView`）、macOS `HostWindow.swift`（1,934 → 136 行，拆分出 `HostWindowState` 与各页扩展文件）及 Windows `studio_ui.cpp`（4,660 → 1,067 行，拆分出 `studio_ui_internal.hpp` 与 `studio_ui_{primitives,overview,devices,settings,popover}.cpp` 并同步更新 `CMakeLists.txt`）。
- **核心与桌面主控端大逻辑文件模块化拆分（`core/` / macOS / Windows）**：在零协议、接口与功能变更的前提下，将 6 个过长的逻辑源文件按职责拆分为独立编译单元并同步更新各端 `CMakeLists.txt`、`Makefile` 及跨平台测试脚本：共享核心 `core/src/session.cpp`（3,107 → 787 行，拆分出 `session_internal.hpp`、`host_session.cpp`、`device_session.cpp`）；macOS Host `main.swift`（2,253 → 468 行，拆分出 `AppController{StatusBar,Controls,Bridge,Capture}.swift`）与 `Bridge.cpp`（3,635 → 945 行，拆分出 `BridgeInternal.hpp`、`Bridge{UsbIo,Discovery,Session}.cpp`）；Windows Host `libusb_aoa.cpp`（1,881 → 1,204 行，拆分出 `libusb_aoa_internal.hpp`、`libusb_transport.cpp`）、`host_controller.cpp`（2,902 → 941 行，拆分出 `host_controller_{usb,media,actions}.cpp`）与 `capture_encoder.cpp`（4,193 → 3,356 行，拆分出 `capture_encoder_internal.hpp`、`capture_encoder_{common,mft}.cpp`、`monitor_layout.cpp`）。

### 🐛 问题修复
- **修复 Windows 端已投屏设备仍误报「需要安装 WinUSB 驱动」并重复显示为「离线 · USB 已接入」**：在 `discovery_loop()` 中跳过已由活跃/待机通道接管的 `owned_bus_addrs` 扫描项并为 AOA 模式设备缓存 `serial`/`port_path`，避免因跳过 `libusb_open` 退化生成冗余的 `usb:port:...` 离线项；同时在建链入队与存在活跃会话时立即清除并屏蔽 `driver_missing` 提示。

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
- **四端清晰断连状态与设备端单边重连（macOS / Windows / HarmonyOS / Android）**：核心协议新增 `SessionFailure::PeerDisconnected (21)` 与 `HostSession::request_disconnect()`；四端 UI 明确区分「已手动断开」「连接已意外断开」「等待连接」「协商中」「推流中」等状态（鸿蒙端与安卓端统一展示「电脑端已主动断开连接」状态），并在桌面端与移动端提供显式「重新连接」按钮。主控端手动断开后立即销毁虚拟屏与采集，同时保持 USB Bulk IN 轻量待机监听，无需拔插数据线、也无需双边操作，仅在平板/手机端点击「重新连接」即可单边唤醒电脑端恢复扩展屏。
- **Windows 锁屏保活与解锁自动恢复**：Windows Host 锁屏期间保持 USB 会话与视频保活（暂停触控注入），在安全桌面下不再终止投流；解锁或系统恢复后自动重建 DXGI 桌面复制并刷新关键帧。

### 🐛 问题修复
- **修复静止桌面 4 秒循环自动断连重连（HarmonyOS & Android）**：客户端渲染看门狗改为同时核对 `framesReceived` 增长，静止桌面主机跳过编码帧时不再误判为解码卡死并触发重连循环。
- **修复鸿蒙端退出投屏页后无法切换标签页的问题**：清理退出投屏页后的页面锁定状态，确保返回首页后可正常切换各标签页。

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
- **Windows Host 90/120 Hz 高刷链路重构**：编码线程不再每帧硬睡 4 ms，异步 MFT 改为队列化的 `BeginGetEvent` 事件驱动（带 50 ms 看门狗）；USB 传输从同步 `libusb_bulk_transfer` 改为异步 transfer 流水线（4 路常驻 Bulk IN 永不超时 + 6 槽位 Bulk OUT 2 秒超时，独立槽位回收唤醒，移除回调内不安全的 `libusb_clear_halt()`），显著降低高刷下的帧间抖动与突发延迟。
- **Windows 采集限帧与显存分配**：限帧改用高精度可等待定时器，修复 `capture_wait_event_` 长期处于 Signaled 导致 90 Hz 限帧失效、CPU 空转的问题；NV12 纹理与输出视图改为 6 槽位环形池复用（COM 引用计数 + 在途集合双重判定防覆写与泄漏），消除每帧约 5–6 MB 的显存分配抖动。
- **Windows UI 刷新降频**：主窗口与托盘弹层隐藏时，UI 状态刷新由 250 ms 放宽到 1 s，减少后台无谓重绘。

### 🐛 问题修复
- **修复 Windows 高刷丢帧的唤醒竞态**：链路工作线程在清空唤醒事件前未检查 `wakeup`，会吞掉编码器刚提交的帧唤醒并额外睡 5 ms；`has_pending_output()` 也未统计待发送视频队列。现已改为锁内原子消费唤醒并同时检查视频队列。
- **修复 Windows 码控参数单位错误**：`CODECAPI_AVEncCommonBufferSize` 单位应为字节，原 `bitrate/4` 实际把 VBV 窗口放宽到约 2 秒，复杂画面会突发超大 P 帧撞穿 64 分片预算；现改为 `bitrate/32`（约 250 ms），并将周期性 GOP 由 2 秒放宽到 30 秒，依靠按需 IDR 恢复。
- **修复丢 P 帧后继续发送残缺 GOP**：发送队列满丢弃非关键帧后立即暂停后续 P 帧并请求 IDR，直到下一个关键帧才恢复发送，避免设备端持续解码失败与恢复风暴。
- **修复大关键帧写入直接杀会话**：`write()` 遇到超过单次传输上限的缓冲区不再返回错误，改为按 16 KiB 分段提交并返回实际字节数，由 core 续写剩余部分。
- **修复采集超时分支多睡一轮**：`DXGI_ERROR_WAIT_TIMEOUT` 后不再重复等待到下一提交点，避免睡过刚到达的桌面帧。
- **修复 Parsec VDD 自定义分辨率写入时机**：`HKLM\SOFTWARE\Parsec\vdd\0..4` 是全局模式槽位，驱动只在加载与 `VDD_IOCTL_ADD` 时读取，现改回在 `VDD_IOCTL_ADD` 之前写入，权限不足时在日志中明确提示；虚拟屏未能应用目标刷新率时会显式告警。
- **修复 Windows UI 定时器反复探测虚拟屏驱动**：`probe_status()` 结果缓存 30 秒，仅在服务启停、重试、显示变化与虚拟屏增删时失效，避免每 250 ms 枚举显示器与开关 VDD 设备句柄。
- **修复设备侧分辨率重配置被误拒**：当 Host 接受设备分辨率时，重配置校验改为同时参考设备上报的能力集，不再用 Host 固定能力表把合法的高刷/异分辨率配置挡掉。

安装与驱动说明请见 [README.md](./README.md)。

---

## [v1.4.0] - 2026-11-25

相对 `v1.3.0` 的主要差异：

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
