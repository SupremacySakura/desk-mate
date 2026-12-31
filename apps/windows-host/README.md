# DeskMate Windows Host

Windows 主控端：提供与 macOS 共用的 **GPUI** 工作台与 Windows 系统托盘，持续发现 USB AOA 设备、管理 **Parsec VDD / MttVDD** 独立虚拟扩展屏、以 DXGI Desktop Duplication / Media Foundation（支持 8-bit NV12 与 10-bit P010 HEVC Main10 / HDR10）硬编推流，并将 Android / HarmonyOS 回传触控通过 `CreateSyntheticPointerDevice` / `SendInput` 注入系统。

局域网连接时，主机根据 [UDP 反馈](../../docs/lan-protocol-v2.md) 调整 Media Foundation 编码目标。最终目标同时受客户端最高码率、链路目标、多设备预算和编码器上限约束。CPU 回读路径遇到拥塞时，恢复发送后优先编码最后一次桌面变化。
客户端请求恢复时，主机优先经健康的 UDP 发送关键帧，UDP 不可用时经加密 TCP 恢复。

## 前置驱动配置（Windows 真机必读）

> **推荐直接使用一体化安装器 `DeskMate-v*-windows-x64-setup.exe`**：基于 Inno Setup 6 构建，支持中文向导安装到 `%ProgramFiles%\DeskMate`，自动检测并静默安装 Parsec VDD 虚拟屏驱动（若已安装则自动跳过）、可选创建桌面/开始菜单快捷方式与开机自启，并在「设置 → 应用」注册 `桌伴副屏 (DeskMate)` 标准卸载入口（卸载默认保留 Parsec VDD，亦可手动勾选同时卸载）。便携压缩包 `DeskMate-v*-windows-x64.zip` 同步保留，供高级用户绿色免安装使用。

### 1. 连接方式：推荐免驱 USB 共享网络（AOA / WinUSB 驱动改为可选）

Windows 原生自带 **RNDIS** 与 **CDC NCM** 驱动，**不再强制要求下载或安装 AOA / WinUSB / UsbDk 驱动**：

- **推荐方式（免驱 USB 共享网络 / IP-over-USB）**：用数据线连接手机/平板并在设备端开启 **「USB 网络共享」**，Windows 端会自动识别 USB 网卡、跳过 AOA 抢占并通过 `UDP+FEC`（最高 120 Mbps，优先于 USB AOA 与 Wi-Fi 局域网）高速直连，**零驱动安装即插即用**。Windows 端还会自动检查 Windows 防火墙是否已在 **公用（Public）** 配置文件（USB 共享网络网卡默认归属公用网络）放行入站 `TCP 19820` / `UDP 19821–19822`：具备管理员权限时自动配置规则；便携或非提权运行时若缺失规则，会在首页与「设置 → 连接」提示并提供 **「修复防火墙」**（也可通过 `--ensure-lan-firewall` 触发），设置页会显示修复中状态及后端返回的成功或失败原因。诊断信息会展示本机 USB 网卡 IP 与 `USB 共享网络 (UDP+FEC)` / `(TCP)` 链路标签。
- **可选方式（传统 USB AOA 直连）**：仅在希望使用传统 USB AOA 通道时，才需要为 `18D1:2D00..2D05`（及复合设备 `MI_00`）绑定 WinUSB 驱动：

1. **工作台内一键绑定（可选）**：连接手机/平板并在设备端点击「允许访问 USB 配件」后，若工作台提示「可选安装 AOA 驱动」，点击 **「可选：绑定 WinUSB」** 并确认管理员授权即可。程序会调用随附的独立 LGPL-3.0 助手 `drivers\wdi-bind.exe`（基于 `libwdi`）静默绑定 WinUSB，**仅作用于 `18D1:2D00..2D05`（及复合设备 `MI_00`）白名单接口**，绝不覆盖 `12D1:5000`（HDC）或 MTP 接口。
2. **USB 端口冲突与 5 类故障归因**：连接受阻时工作台会自动区分可选 WinUSB 缺驱动（仅 `18D1:2D0x`，使用 USB 共享网络时自动抑制提示）、USB 接口占用（仅在真实发生 `LIBUSB_ERROR_BUSY` 时触发，结合检测到的 `adb.exe`/`hdc.exe`/`HiSuite` 等提供 **「一键关闭占用进程」**；后台正常运行 `adb.exe`/`hdc.exe` 且未阻塞 AOA 时正常共存不误报，仍可在「设置 → 环境与驱动」手动扫描）、等待设备授权、连续 `GET_PROTOCOL (51)` 不支持的非 AOA 设备，以及仅充电线宽限期提示，并支持在诊断页 **「复制诊断摘要」**；系统从休眠唤醒防抖 1.2 s 后自动清除过期状态、热重载 USB 发现并探测恢复 Parsec VDD 虚拟屏与 DPI/多屏拓扑。
3. **手动兜底**：发行包仍保留 `drivers\zadig-2.9.exe`（在 **「设置 → 环境与驱动」** 提供快捷入口）或可选安装 [**UsbDk**](https://github.com/daynix/UsbDk/releases) 作为高级兜底方案（随附 `UsbDk_1.0.22_x64.msi` 启动前会校验固定 SHA-256，校验失败即拒绝安装）。

### 2. 安装 Parsec VDD 创建独立虚拟扩展屏

1. 运行发行压缩包内置的 `drivers\parsec-vdd-0.45.0.0-setup.exe`（或点击工作台「安装驱动」，也可从 [**Parsec VDD Releases**](https://github.com/nomi-san/parsec-vdd/releases) 下载）安装 **Parsec Virtual Display Driver**（拥有微软 WHQL 正式签名，无需开启 Windows 测试模式；同时兼容 **MttVDD / Virtual Display Driver**）。
2. 安装后**不要长期开启手动的 `ParsecVDisplay` 界面**——`桌伴副屏.exe` 会直接通过 `VirtualDisplayManager`（Parsec VDD IOCTL + 100ms 保活 / MttVDD 命名管道）按需自动创建与销毁独立虚拟扩展屏，并自动错开排布在现有物理显示器旁（自动模式下绝不会抢占电脑已有的物理副屏）。
3. 启动 `桌伴副屏.exe` 后进入 **「设置 → 系统环境与驱动」**，即可查看 USB / WinUSB 与 Parsec VDD 驱动就绪状态。

## 运行方式

不带参数直接双击 `桌伴副屏.exe` 会打开 **GPUI** 工作台（含拓扑布局图、在线副屏管理、系统托盘与诊断日志）；同时保留命令行开关：

- `--headless`：无界面运行，仅链路与采集
- `--list-monitors`：打印当前可采集显示器（标注虚拟/主屏信息）后退出
- `--width N --height N --fps N`：期望分辨率与刷新率
- `--codec hevc|h264`：首选编码格式
- `--no-auto-match`：关闭按设备协商尺寸自动匹配
- `--ensure-lan-firewall`：提权检查并放行局域网 / USB 共享网络（含公用网络配置文件）所需的 Windows 防火墙入站规则（`TCP 19820` / `UDP 19821–19822`）
- `--help`：打印命令行用法

USB 和局域网使用同一握手流程。任一链路收到 ClientHello 后，主机会更新该链路的客户端平台并重新运行设备合并判断。只有通用 USB 名称且缺少其他明确匹配依据时，即使两台设备报告相同的分辨率和刷新率，也会分别维持会话。

「设置 → 显示 → 屏幕不活跃刷新率」支持关闭重复补帧、固定 `1–120 FPS` 或跟随当前目标刷新率，默认 `15 FPS`。设置会持久化并热更新所有活跃及后续采集会话；仅无新画面时的缓存补帧受限，画面变化、光标更新与强制关键帧不会被降频。

## 构建

### 在 Windows 上构建 GPUI 工作台

安装 Visual Studio 2022 的 C++ 桌面开发组件、Windows SDK 10.0.22621+、CMake 3.20+、Ninja、Rust 和 libusb 1.0.30 源码。

```powershell
rustup toolchain install stable-x86_64-pc-windows-msvc
powershell -ExecutionPolicy Bypass -File apps/windows-host/build-portable.ps1 -LibusbSource C:\dm\libusb-1.0.30
```

脚本把 GPUI 应用、真实 C++ 主控后端和 libusb 链接到 `dist/windows/桌伴副屏.exe`。仓库根目录的 CMake 构建用于验证 C++ 原生库和契约测试。

### 从 macOS 使用 Windows 构建机

```bash
bash scripts/build-windows-remote.sh --verify
```

详见 [Windows 远程构建](../../docs/windows-remote-build.md)。

### 使用 Inno Setup 6 打包安装器

在 `dist\windows\` 已产出 `桌伴副屏.exe`、`README.txt` 与完整 `drivers\` 后，在安装有 Inno Setup 6（`ISCC.exe`）的 Windows 上运行：

```powershell
powershell -ExecutionPolicy Bypass -File apps/windows-host/installer/build-installer.ps1 `
  -SourceDir dist\windows -OutputDir dist\windows
```

脚本会自动读取 `updater.hpp` 中的 `kWindowsHostVersion`，生成 `dist\windows\DeskMate-v<ver>-windows-x64-setup.exe` 及对应的 `.sha256` 校验文件；若远程构建机已安装 `ISCC.exe`，`scripts/build-windows-remote.sh` 也会自动调用该脚本并取回安装器（传入 `--skip-installer` 可跳过）。

## UI 图标与静态路径

Windows 与 macOS 的 GPUI 工作台在构建时嵌入 `shared/icons/svg/`。Windows 可执行文件的应用图标继续使用 `resources/AppIcon.ico`。

## 契约测试（任意宿主机）

```sh
# 本地（macOS / Linux）或 Windows MSVC 构建并运行 CTest 契约测试
cmake -S . -B build/cmake -DDESKMATE_BUILD_WINDOWS_HOST=ON -DDESKMATE_BUILD_PLATFORM_TESTS=ON
cmake --build build/cmake --parallel
ctest --test-dir build/cmake --output-on-failure --no-tests=error

# Rust 协议 / 传输 / C ABI 与 C++ facade 测试
make -C ../.. test   # 或在仓库根目录执行 make test
```

其中 `deskmate-windows-contract-tests`（链接 `deskmate_standalone_cabi` 与 C++20 facade） 验证 `SendInput` 状态机（主键归属、拖拽、取消）、`TrackpadEngine` 物理触控/手势/120 Hz 惯性滚动、USB HID Set-1 ScanCode / Consumer VK 键盘映射与 `ReleaseAll`、虚拟屏匹配与物理屏模式修改保护、BT.709 Limited BGRA→NV12 转换、DisplayConfig 增量路径激活/复制拆分规划器（不主动激活未启用的物理显示器），`clipboardSyncEnabled` 配置持久化与 `ClipboardLoopGuard` / `SessionLink` 剪贴板防回环同步，以及 `WindowSnapback` 拔插窗口记忆归位规划与持久化，`windows-host-smoke` 确保非 Windows 宿主下共享链路与状态代码也可编译。

## v2.5.0 工作模式与能力边界

工作台与文档统一使用 5 种工作模式名称：**扩展副屏**、**镜像主屏**、**键鼠共享**、**键盘与触控板**、**数位板**（**Vibe Coding** 为「键盘与触控板」内的布局，非第六模式）。

- **键鼠共享（有线 USB AOA 2.0 HID）**：受逐组合真机验证与独立授权门禁保护；`Windows × Android` 与 `Windows × HarmonyOS NEXT` 两个组合当前均为 **待真机**，尚未全局开放。
- **范围边界**：无线/蓝牙 HID 本版仅完成可行性预研（v2.5.0 不支持）；未立项的通用文件互传、图片剪贴板、单应用投屏、工作空间预设与电脑输入法桥接均不支持。
- **已落地 v2.5.0 增强**：六组设置（通用 / 连接 / 显示 / 输入 / 音频与协同 / 系统与诊断）与单项搜索（兼容旧称与技术词直达、返回来源页）；白名单本地脱敏诊断报告（预览即导出，无自动上传）；智能空闲阶梯补帧、5 档性能偏好 + 自定义与 7 类分阶段归因；全局默认与单设备偏好分离（无损迁移与回滚）；官方下载码与本地配对码双二维码分离。

## 传输与媒体架构

- **USB AOA 发现与传输**：非阻塞后台发现与热插拔重连，持续扫描 `18d1:2d00..2d05` 并自动将 `12d1:5000`（HDC）或复合接口切换为 AOA（握手基于系统 `MachineGuid` 与主机名透传确定性 `serialNumber` `dm:v1:windows:<hash16>` 与 `description` `DeskMate · <主机名>`）；候选与 UsbDk 回退前会先按设备级/接口级描述符排除蓝牙与无线控制器（如共享 `0E8D` VID 的 MediaTek RZ616 `0E8D:0616` 及 `0xE0/0x01/0x01` 等接口，保留 `0xE0/0x01/0x03` RNDIS 共享网络），缺少配置描述符仅凭 VID 入选的设备禁止自动 UsbDk 接管并在打开前二次核对目标描述符；目标匹配先收集全部候选再决策（唯一完整物理端口优先，跨后端回退前拦截所有已知端口冲突，仅保留跨后端唯一端口后缀匹配）；WinUSB 与 UsbDk 切换成功走统一状态机（使用可重复读取的单调时钟，入口判冷却、同步 USB I/O 完成时刻起算完整 8 s post-START 保护与失败退避，兼容序列号由缺失变为可读，不阻塞已进入 AOA 的配件，同端口换机不继承旧保护）；退避键按 `VID:PID + 可靠序列号/端口` 区分同端口换机与同设备地址变化，并按到期/宽限自动淘汰陈旧缓存。视频分片固定 **12 KiB 载荷**（32 B 头 + 12 KiB < 16 KiB 读缓冲）；Bulk IN 独立读线程，退出仅 `release_interface` + `close`。流式期间支持 `SetWorkMode (0x0C)` 热切换「扩展副屏」与「键盘与触控板」模式，切入键鼠模式时暂停采集推流并保持 USB 链路与虚拟屏在线。
- **纯 USB 跨端文本剪贴板同步**：流式期间支持 `ClipboardSync (0x18)`（能力位 `kInputCapClipboardSync = 0x0080`），通过 `AddClipboardFormatListener` / `WM_CLIPBOARDUPDATE` 零轮询监听本机 UTF-8 文本变更，并在链路线程紧循环低延迟写入远端剪贴板（含 5×10 ms 短重试、1500 ms FNV-1a 防回环抑制及 64 KB 上限提示；可在「设置 → 通用」开关）。
- **虚拟扩展屏（`VirtualDisplayManager`）**：集成 Parsec VDD IOCTL（含 100ms keep-alive 与零闪烁状态保持）及 MttVDD 命名管道；**拆分、排布与模式切换统一经由 CCD `SetDisplayConfig` 提交，优先执行不带 `SDC_ALLOW_CHANGES` 的严格模式并延后持久化**（`SDC_VALIDATE` 不带 `SDC_SAVE_TO_DATABASE`，仅在最终物理屏核验通过后才持久化到系统数据库；严格模式不满足驱动需求时才回退 `SDC_ALLOW_CHANGES` 兼容路径并受物理屏保护门禁约束，全程禁止调用 `SDC_TOPOLOGY_*` 全局预设，自动虚拟屏不再使用 `ChangeDisplaySettingsExW` / `CDS_UPDATEREGISTRY` 提交拓扑或模式；保存仅影响接入平板时的显示器组合，物理屏之间原有的复制组保持不变，断开平板后系统自动恢复原有物理屏配置）。修改虚拟屏分辨率前会显式核对是否与物理屏或其他活跃显示器共享 Source ID 或 `sourceMode` 索引，共享时先完成独立扩展拆分、严禁直接改写共享模式槽。最终核验在检测到「仅物理屏分辨率发生变化（`physical_mode_changed` 且未发生热插拔、主屏归属、坐标或物理复制组变更）」时，先按 `100ms` 间隔最多等待 `800ms` 观察系统自动稳定；若仍持续变化且物理屏模式槽未与虚拟屏共享，执行最多 `1` 次安全恢复（按 `ADD` 前快照还原物理屏分辨率、刷新率与方向），恢复并复验通过后直接进入采集，否则安全回滚虚拟屏并明确区分驱动缺失、拓扑冲突、分辨率冲突与采集失败。手动重试/重连/切回扩展模式放行单次虚拟屏创建尝试，自动重连继续保留退避冷却并在冷却期及首帧超时诊断快照中完整保留上一次具体失败原因。流程按显式 DisplayConfig 路径数组增量激活本次新增的虚拟屏目标（`ADD` 前有限重试获取有效快照，无法取得可信基线时中止自动 `ADD` → `QueryDisplayConfig(QDC_ALL_PATHS)` → 轮询每步先经 DisplayConfig 唯一解析目标归属再按 `(adapterId, targetId)` 严格匹配 `HMONITOR`，仅在唯一目标确认后才消耗一次激活机会，多候选或目标缺失时绝不猜测回退 → 路径规划器先独立恢复被临时拉入复制组的关闭物理屏，再按顺序无关的 keeper 评分仅拆离本次白名单虚拟目标，复用路径缺失目标身份或拓扑校验失败时拒绝修改并中止采集 → `apply_display_path_state` 写回完整 32 位 `modeInfoIdx` 且不覆盖 `cloneGroupId` 联合体 → 先 `SetDisplayConfig(SDC_VALIDATE)` 校验通过后再无持久化 `SDC_APPLY`（若 Windows 在脱离复制模式时将 IddCx 克隆代理目标迁移到 IddCx 适配器原生目标，按唯一新增独立虚拟目标自动更新归属），并发物理热插拔时重新采样物理基线避免强制覆盖，返回成功前强制核验模式切换后非空枚举、句柄与已解析目标一致、活动物理屏精确集合、物理复制组等价关系以及主屏/坐标/实际模式一致后才持久化）。多屏排布（`apply_monitor_layout` / `arrange_extended_monitors`）统一走 `apply_monitor_layout_ccd()` 改写 `sourceMode.position`（复制组共享 source 只改写一次）并在应用后复核拓扑；虚拟屏分辨率、刷新率与方向（`IDENTITY` / `ROTATE90`）统一经 `SetDisplayConfig` 提交并置 `targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID`。自动扩展模式在模式切换、DPI、排布前后与 `capture->start` 前均仅按已核验 `(adapterId, targetId)` 严格匹配虚拟屏（`find_virtual_monitor_by_target`），原目标消失时拒绝回退至同名/同句柄物理屏或其他虚拟屏并中止启动；创建/回滚失败遗留的 `cleanup_pending` 清理记录与可采集状态严格隔离，未清理前禁止借用空闲虚拟屏或重复 `ADD`。严格虚拟屏启动 2.5s 内若 `received_frames == 0` 且 duplication 有效、存在 `duplLost > 0` 或 WGC 已启用，首帧看门狗会记录诊断快照并仅执行 1 次拓扑复核与 `reopen_now_`（为 `dxgi1 → dxgi0 → wgc` 分级自愈留出窗口），恢复后 2.5s 仍无画面则以 `strict_virtual_no_present` 结束并提示用户在 Windows 显示设置中选择「扩展这些显示器」（若 `duplLost >= 5` 且采集位于非主屏适配器，同时提示在 Windows 图形设置中将『桌伴副屏.exe』设为「节能（核显）」）。`create_display()` 在暴露失败、路径校正失败或最终核验未通过时都会回滚本次实例（Parsec VDD 走 `VDD_IOCTL_REMOVE` + `VDD_IOCTL_UPDATE`，MttVDD 回退 `SETDISPLAYCOUNT`），回滚成功后清理托管状态，回滚失败则保留追踪并阻止重复分配；确定性配置失败仅对配置无效类错误（`87`/`50`/`1610`）按「物理拓扑指纹 + 稳定设备身份 + 请求规格 + 阶段 + 错误码」分范围累计，连续 2 次相同失败后仅暂停对应范围自动 `VDD_IOCTL_ADD`（不影响同规格其他设备，同设备重连换 `link_id` 不绕过限制，单次请求暂时性故障打断连续计数且仅退避自身，点击「重试」或外部物理屏拓扑变化后恢复），驱动/快照等全局故障优先拦截全部请求。断线销毁和唤醒清理同样以驱动返回为准。失败日志按 `pre_add` / `post_add` / `post_topology_apply` / `pre_mode_apply` / `post_mode_apply` / `final_verify` / `post_recovery` / `post_rollback` 记录完整显示配置快照（物理/虚拟分辨率、刷新率、坐标、旋转方向、Source ID 与模式索引），区分「驱动未安装」「拓扑冲突」「分辨率冲突」「采集失败」与驱动操作失败。以 `is_virtual` 作为安全边界：禁止对物理显示器自动改分辨率与 DPI，同时兼容无物理屏或用户手动将虚拟屏设为主屏的场景；内置 Windows 原生 per-monitor DPI 缩放调节（`DisplayConfigGetDeviceInfo(-3)` / `DisplayConfigSetDeviceInfo(-4)`），支持在首页拓扑底栏、在线设备菜单与「设置 → 显示与布局」直接按 `100%`–`300%` 调节虚拟屏原生缩放。
- **自动扩展选屏与恢复**。每条连接独占一个 DisplayConfig 目标地址，目标暂时消失或换句柄时继续保留绑定。DXGI 初次打开和恢复复制均核对当前独立虚拟目标与其桌面源，短重试失败后由控制器重新准备原目标。未知归属的驱动清理记录会阻止分配，已确认归属的记录会隔离该目标。点击「重试」可再次清理遗留实例。复用托管屏时始终核验独立扩展，从镜像或数位板切回时按扩展布局排布后再更新触控。手动选择已有虚拟屏时可调整其分辨率、刷新率和 DPI。
- **画面采集与编码**：优先通过 `IDXGIOutput5::DuplicateOutput1` 采集桌面（兼容 `R16G16B16A16_FLOAT` scRGB、`R10G10B10A2_UNORM` PQ/WCG 与 `B8G8R8A8_UNORM` SDR）+ D3D11 预处理与 GPU 着色器管线。针对 **Optimus 双显卡笔记本**（如主屏与 Intel QSV 在核显，而虚拟屏 DXGI 输出挂在无 NVENC 独显如 MX130 上导致的 `AcquireNextFrame` 连续失帧），内置单调分级自愈状态机 `DxgiCaptureEscalationPolicy`：`dxgi1`（`DuplicateOutput1`）在 `cap=0` 下连续 3 次致命失帧 → 降级 `dxgi0`（禁用 `DuplicateOutput1`、重建 `D3D11Device` 并走经典 `IDXGIOutput1::DuplicateOutput`）→ 再连续 3 次致命失帧 → 切换严格 **`Windows.Graphics.Capture`（WGC）** 兜底（零 C++/WinRT 动态加载 `combase.dll`/`d3d11.dll`，优先在主屏核显适配器上创建新 `ID3D11Device` 并重建 `dxgi_manager_`、GPU 纹理池与编码器；`CreateForMonitor` 前、收到 `Item::Closed` 及每 250 ms 均实时校验目标唯一且独立，失效立即停止并报 `strict_virtual_output_unavailable`，严格模式下**绝不回退 GDI**；非严格镜像模式初始 DXGI 失败时也优先尝试 WGC，WGC 不可用才退回 GDI）。一旦收到首帧即锁定当前后端避免震荡；诊断快照新增 `backend=dxgi1|dxgi0|wgc|gdi`、`lastAcquireHr=0x...`、`acqFail{al,ic,ad,ot}`、`wgcAdapter` 与降级/失败时的本机 DXGI 适配器摘要（名称 + `VendorId` + `LUID` + `primary`）。如仍无画面，可在 Windows「设置 → 系统 → 屏幕 → 图形设置」中将 `桌伴副屏.exe` 设为「节能（核显）」后重试。非严格模式下 DXGI 复制失败回退 GDI 时记录 `HRESULT`、输出名与适配器并在采集启动日志标注 `[GDI 回退]`，重开失败节流记录并按原因计数，遇到 `DXGI_ERROR_NOT_CURRENTLY_AVAILABLE` 时提示「请关闭录屏或远程桌面类软件」。会话统计行包含 `duplAttempts / duplLost / duplNull / gdi / acquireTimeouts / pointerOnly`；异步 MFT 在启动阶段或中途有待编/在途帧且超过 2s 无新输出时，按「强制关键帧并重建当前 MFT → 回退同步 MFT → 切换软件编码器」三级有界恢复，全部失败上报 `encoder_stalled` 以便客户端重连；会话层在 `streaming` 状态下超过 5s 无编码帧且采集仍在推进时触发有界重启兜底。
- **五模式反向触控与触屏游戏模式**：支持 **触屏游戏模式（卡牌/策略直控）**、**原生屏幕触控（实验性）**、**虚拟触控板**、**兼容手势映射** 与 **仅单点触控**。其中 **触屏游戏模式（`GameTouch`）** 支持无需先把鼠标移至副屏的单指跨屏绝对定位点击/拖拽，内置 `28 ms` 左键 / `32 ms` 右键最小按压保底（防 60 FPS 游戏漏点）、`24 ms` 双指错峰到达宽限、拖拽中途加落第 2 指先发右键取消再抬左键、高分屏自适应双指滚轮死区及三/四指系统快捷键屏蔽；全触控模式接入帧级触点对账与 `TouchCancel` 全清根治幽灵触点锁死，**原生屏幕触控**升级至 `CreateSyntheticPointerDevice(PT_TOUCH)` 适配多屏负坐标与拓扑重建，全链路鼠标/滚轮补齐 `PerMonitorV2` DPI 感知。
- **管理员窗口 UIPI 实时检测与一键提权重启**：普通权限运行时，若向以管理员身份运行的绘图软件或系统窗口注入手写笔、触控或键鼠输入受 Windows UIPI 拦截，工作台会自动弹出轻量提示条并支持一键「以管理员重启」（UAC 取消不断流，授权后通过 `--wait-for-pid` 优雅交接释放 USB 与虚拟屏）；也可在「设置 → 环境与驱动 → 运行权限」查看当前权限状态并随时手动提权重启。
- **键盘与触控板引擎（`TrackpadEngine` + HID 与原生外接鼠标注入）**：支持处理来自平板外接鼠标的 `InputKind::Mouse = 8` 原生事件（`SendInput` 注入相对位移含亚像素余数累计、绝对定位、左/右/中/XBUTTON1/XBUTTON2 五键、`WHEEL`/`HWHEEL` 离散与平滑滚轮及 `ReleaseAll` 防卡键，在无虚拟屏的「键盘与触控板」模式下亦生效）；无需精密触控板驱动即可在用户态将 `kInputFlagTrackpadSurface` 归一化触点映射至 120×72 mm 等效物理表面，提供 One-Euro 低通滤波、分段 S 曲线加速度、轻拍/双指右键/轻拍拖拽/三指拖移、sub-120 高精度 `WHEEL`/`HWHEEL` + 120 Hz 惯性动量滚动与落指即刹、三指手势（`Win+Tab` / `Alt+Tab`）与双指捏合缩放（`Ctrl+Wheel`）；键盘事件完整映射 USB HID Page `0x07` 至 Set-1 ScanCode（含 `E0` 扩展键，以及用于无冲突听写热键的 `F13–F20` `0x68..0x6F` → `0x64..0x6B`、`Right Ctrl 0xE4`、`Right Alt 0xE6`、`Right Win 0xE7`；在自定义键盘布局下 `MapVirtualKeyW(scancode, MAPVK_VSC_TO_VK_EX) == 0` 时自动回退显式 `VK_F13..VK_F20`）及 Consumer Page `0x0C` 媒体/亮度键，支持修饰键快照同步与退出/超时 `ReleaseAll` 防卡键。
- **纯 USB 虚拟麦克风、热待机与 5 ms 超低延迟系统音频**：下行系统音频（WASAPI `EVENTCALLBACK` + `IAudioClient3` 低引擎周期、20 ms 缓冲与异步频谱线程）按 **5 ms（240 帧 / 960 B）** 切片经 `audio-before-video` 优先刷写，局域网优先经独立 `'DA'` UDP 音频通道（含 1 帧前向冗余）传输。协商 `kInputCapMicUplink (0x0400)` 后，可在左侧在线设备行开启麦克风并查看实时音量电平，亦支持移动端在 **Vibe Coding 模式** 下主动发送 `MicControlCommand::Start` + `Mute` 进入热待机（`host_controller_usb.cpp` 复检 VB-Cable、抢占其他活动麦源并回复 `StatusReport(kMicControlFlagAck)` 或 `StatusReport(kMicControlFlagDriverUnavailable)` 供无驱动降级）；主机侧通过 WASAPI 共享模式将 48 kHz 单声道上行 PCM 写入 VB-Cable（`CABLE Input`）使 Windows 应用从 `CABLE Output` 采音（带 120 ms 有界环形缓冲与断连/静音归零），未安装驱动时在「设置 → 系统环境与驱动 → 虚拟麦克风驱动」提供一键前往下载与重新检测。设置页音频卡片新增 **「自动切换系统默认麦克风」**（`settings.json` 键 `auto_switch_default_input_for_virtual_mic`，默认 `true`），通过 `DefaultInputAutoSwitchGuard` 分别保存默认录音设备（`eConsole`）和默认通信录音设备（`eCommunications`），并在收音期间临时切换至 `CABLE Output`。停止、断连、休眠或退出时，各角色分别恢复原设备，并保留用户在会话中途的手动选择。恢复失败的角色保留恢复记录，供后续重试。
- **屏幕排列记忆、拔插窗口归位、插线自动连接与 Display P3**：按设备持久化锚点显示器稳定键与精确相对偏移 `(dx, dy)`，在画布或系统显示设置拖拽后自动回写，冷连/重连/休眠唤醒后重新贴边校准；扩展屏在线期间低频采样并在销毁虚拟屏前捕获窗口快照（按设备 JSON 持久化最多 32 个窗口，带防空覆盖保护），重连建屏后无锁异步归位（负坐标工作区夹紧 + 4 级一一匹配 + UIPI 静默跳过，可在设置页「显示与布局」开关）；支持「插入设备时自动连接」全局开关与单设备手动连接；支持 `SetColorProfile (0x1A)` 将 WCG/HDR 源在 Display P3 模式下映射至 Display P3 并写入 MFT 色彩属性。
- **应用内自动更新（`WinHTTP` + Ed25519）**：从 GitHub Releases 拉取带签名的 `update-manifest.json`（仅允许 HTTPS 并禁止 HTTPS→HTTP 重定向降级；内置 **2 小时周期检查、30 分钟节流唤醒/重开检查、`30s → 2m → 10m` 指数退避重试、防缓存请求头、跳过版本持久化** 与 **应用内徽标 / 系统托盘提示 / 一次性系统通知**；主进程启动时调用 `SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)` 防范 DLL 劫持），校验 SHA-256 与 Ed25519 数字签名后同时探测安装目录写权限与 Inno Setup 卸载注册表（`HKLM` / `HKCU` 的 `InstallLocation` 或回退 `Inno Setup: App Path`）：纯绿色便携目录直接原地替换（零 UAC）；若安装在 `%ProgramFiles%\DeskMate` 等受保护目录，或安装在普通用户可写目录但存在需管理员权限同步版本号的 `HKLM` 卸载项，则通过 `ShellExecuteExW("runas")` 一次性 UAC 提权执行 `--apply-update` 完成 `桌伴副屏.exe`（含失败回滚）与 `drivers\` 同步、并更新 `DisplayVersion` 及 `MajorVersion` / `MinorVersion`（若存在 `VersionMajor` / `VersionMinor` 一并同步），子进程退出后由未提权的原进程以 `--wait-for-pid` + `--cleanup-old` + `--cleanup-pid` 拉起新版，并在界面轮询中检测到 `restart_requested` 后优雅退出旧进程（释放旧托盘图标与窗口，避免新旧双窗双托盘并存）。兼容从旧版（v2.0.0–v2.2.0）升级：新版启动时会等待旧 PID 退出（超时且 `EnumWindows` 确认属于 `DeskMateStudioOinkMain` / `DeskMateStudioMainWindow` 后才向其 UI 线程投递 `WM_QUIT`），并在带 `--cleanup-old` / `--cleanup-pid` 的更新重启场景下自动检测并用 `--sync-installer-version` 兜底补齐 `HKLM` 版本号（普通冷启动绝不弹 UAC）。同时主窗口正确响应 `WM_QUERYENDSESSION` / `WM_ENDSESSION`，Inno Setup 安装器 `CloseRunningDeskMate()` 同时匹配新旧窗口类名。支持自定义 GitHub 加速前缀。旧版本与临时更新目录（`DeskMateUpdate-<pid>`）的扫描/清理全程使用原生 `std::filesystem::path`（Windows 下按宽字符匹配前缀与完整非零十进制 `uint32` PID，非法/空/溢出/进程状态不明或无权限查询的目录一律保留），使用非抛出迭代器递增与异常边界，避免在 CP936 等非 UTF-8 代码页下因 `TEMP` 含 Emoji/乱码目录名触发启动闪退或误删无关目录。
- **中文用户名与非 ASCII 路径兼容**：局域网/USB 共享网络信任存储（`lan_trust.json`）、主机配置（`settings.json`）、窗口归位快照（`window-snapback-v1.json`）、更新包 SHA-256 校验（`sha256_file`）、`--apply-update` 提权参数解析以及环境变量/主机名读取统一经由 `deskmate/platform/utf8_path.hpp` 在 Windows 上使用宽字符 UTF-16 `std::filesystem::path` 读写，避免在 CP936/GBK 代码页下因中文用户名或中文安装路径导致局域网/IP-over-USB 服务初始化失败、设置不持久化或自动更新失败。
