# DeskMate Windows Host

Windows 主控端：提供 **Alabaster Studio** 自绘工作台界面（Direct2D / DirectWrite + 系统托盘），持续发现 USB AOA 设备、管理 **Parsec VDD / MttVDD** 独立虚拟扩展屏、以 DXGI Desktop Duplication / Media Foundation 硬编推流，并将 Android / HarmonyOS 回传触控通过 `SendInput` / `InitializeTouchInjection` 注入系统。

## 前置驱动配置（Windows 真机必读）

> **推荐直接使用一体化安装器 `DeskMate-v*-windows-x64-setup.exe`**：基于 Inno Setup 6 构建，支持中文向导安装到 `%ProgramFiles%\DeskMate`，自动检测并静默安装 Parsec VDD 虚拟屏驱动（若已安装则自动跳过）、可选创建桌面/开始菜单快捷方式与开机自启，并在「设置 → 应用」注册 `桌伴副屏 (DeskMate)` 标准卸载入口（卸载默认保留 Parsec VDD，亦可手动勾选同时卸载）。便携压缩包 `DeskMate-v*-windows-x64.zip` 同步保留，供高级用户绿色免安装使用。

### 1. USB AOA（WinUSB）驱动一键绑定与冲突进程清理

Windows 默认不会为切换到 AOA 配件模式的手机/平板绑定 WinUSB 驱动，导致 `libusb` 无法打开 Bulk 通道：

1. **工作台内一键绑定（推荐）**：连接手机/平板并在设备端点击「允许访问 USB 配件」后，若工作台提示「需要绑定 WinUSB 驱动」，直接点击 **「一键绑定 WinUSB」** 并确认管理员授权即可。程序会调用随附的独立 LGPL-3.0 助手 `drivers\wdi-bind.exe`（基于 `libwdi`）静默绑定 WinUSB，**仅作用于 `18D1:2D00..2D05`（及复合设备 `MI_00`）白名单接口**，绝不覆盖 `12D1:5000`（HDC）或 MTP 接口。
2. **USB 端口冲突与 5 类故障归因**：连接受阻时工作台会自动区分 WinUSB 缺驱动（仅 `18D1:2D0x`）、USB 接口占用（`LIBUSB_ERROR_BUSY` 或 `adb.exe`/`hdc.exe`/`HiSuite` 等，支持 **「一键关闭占用进程」**）、等待设备授权、连续 `GET_PROTOCOL (51)` 不支持的非 AOA 设备，以及仅充电线宽限期提示，并支持在诊断页 **「复制诊断摘要」**；系统从休眠唤醒防抖 1.2 s 后自动清除过期状态、热重载 USB 发现并探测恢复 Parsec VDD 虚拟屏与 DPI/多屏拓扑。
3. **手动兜底**：发行包仍保留 `drivers\zadig-2.9.exe`（在 **「设置 → 环境与驱动」** 提供快捷入口）或可选安装 [**UsbDk**](https://github.com/daynix/UsbDk/releases) 作为高级兜底方案。

### 2. 安装 Parsec VDD 创建独立虚拟扩展屏

1. 运行发行压缩包内置的 `drivers\parsec-vdd-0.45.0.0-setup.exe`（或点击工作台「安装驱动」，也可从 [**Parsec VDD Releases**](https://github.com/nomi-san/parsec-vdd/releases) 下载）安装 **Parsec Virtual Display Driver**（拥有微软 WHQL 正式签名，无需开启 Windows 测试模式；同时兼容 **MttVDD / Virtual Display Driver**）。
2. 安装后**不要长期开启手动的 `ParsecVDisplay` 界面**——`桌伴副屏.exe` 会直接通过 `VirtualDisplayManager`（Parsec VDD IOCTL + 100ms 保活 / MttVDD 命名管道）按需自动创建与销毁独立虚拟扩展屏，并自动错开排布在现有物理显示器旁（自动模式下绝不会抢占电脑已有的物理副屏）。
3. 启动 `桌伴副屏.exe` 后进入 **「设置 → 系统环境与驱动」**，即可查看 USB / WinUSB 与 Parsec VDD 驱动就绪状态。

## 运行方式

不带参数直接双击 `桌伴副屏.exe` 会打开 **Alabaster Studio** 工作台（含拓扑布局图、在线副屏管理、系统托盘与诊断日志）；同时保留命令行开关：

- `--headless`：无界面运行，仅链路与采集
- `--list-monitors`：打印当前可采集显示器（标注虚拟/主屏信息）后退出
- `--width N --height N --fps N`：期望分辨率与刷新率
- `--codec hevc|h264`：首选编码格式
- `--no-auto-match`：关闭按设备协商尺寸自动匹配
- `--help`：打印命令行用法

## 构建

### 方式 A：Visual Studio 2022 + CMake + vcpkg

依赖：
- Visual Studio 2022（Desktop C++ / Windows SDK 10.0.22621+）
- CMake 3.20+
- libusb 1.0（`vcpkg install libusb:x64-windows`）

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake `
  -DDESKMATE_BUILD_WINDOWS_HOST=ON
cmake --build build --config Release
```

未找到 libusb 时 CMake 会退化为 stub 构建：链路/Session 逻辑仍可编译和测试，但 `LibusbAoaDiscovery::initialized()` 返回 false。

### 方式 B：无 Visual Studio / CMake 的便携构建

可用便携 `llvm-mingw` 工具链（clang + lld + Windows SDK 头文件 + UCRT）配合 `libusb` 源码直接静态编译出单文件 `桌伴副屏.exe`（无 DLL 依赖）：

```powershell
powershell -ExecutionPolicy Bypass -File apps/windows-host/build-portable.ps1 `
  -ToolchainDir C:\dm\llvm-mingw-20261117-ucrt-x86_64 `
  -LibusbSource C:\dm\libusb-1.0.30 `
  -OutputDir    C:\dm\build
```

### 方式 C：从 macOS 驱动局域网 Windows 构建机（本仓库默认流程）

Windows 产物无法在 macOS 上交叉编译。本仓库固定使用一台局域网 Windows 构建机（`Administrator@192.168.43.4`，已配置公钥免密）远程编译，一条命令完成上传、全量编译、取回与打包：

```bash
bash scripts/build-windows-remote.sh --verify
```

地址、工具链路径、SSH 调用规范与故障恢复见 [docs/windows-remote-build.md](../../docs/windows-remote-build.md)。

### 方式 D：打包 Windows 一体化安装器（Inno Setup 6）

在 `dist\windows\` 已产出 `桌伴副屏.exe`、`README.txt` 与完整 `drivers\` 后，在安装有 Inno Setup 6（`ISCC.exe`）的 Windows 上运行：

```powershell
powershell -ExecutionPolicy Bypass -File apps/windows-host/installer/build-installer.ps1 `
  -SourceDir dist\windows -OutputDir dist\windows
```

脚本会自动读取 `updater.hpp` 中的 `kWindowsHostVersion`，生成 `dist\windows\DeskMate-v<ver>-windows-x64-setup.exe` 及对应的 `.sha256` 校验文件；若远程构建机已安装 `ISCC.exe`，`scripts/build-windows-remote.sh` 也会自动调用该脚本并取回安装器（传入 `--skip-installer` 可跳过）。

## UI 图标与静态路径

Windows 工作台使用 `shared/icons/svg/` 的 Quiet Glyph 设计源，但远端构建包不包含仓库根目录的 `shared/`。因此 SVG 在开发机上预先生成、随 Windows 源码一起提交：

- 生成器：`scripts/generate-windows-glyphs.py`（仅用 Python 标准库）
- C++ 路径表：`src/studio_ui_glyph_data.hpp` / `src/studio_ui_glyph_data.cpp`
- Direct2D 绘制：`src/studio_ui_glyph.cpp`，使用 `ID2D1PathGeometry` + solid round stroke；填充几何单独 `FillGeometry`
- 一致性检查：`python3 scripts/generate-windows-glyphs.py --check`

修改 `shared/icons/svg/` 后须重新运行生成器并提交生成结果，Windows 运行时和构建时均不读取 `shared/`。13–15 DIP 的小图标使用约 1.1 DIP 的光学校正描边，避免机械缩放后过细。应用/托盘 `HICON`、`.ico`、品牌符号、产品插画与原生菜单勾选仍使用各平台原生资源。

## 契约测试（任意宿主机）

```sh
bash apps/common/tests/run_platform_tests.sh
```

其中 `aoa-session-tests` 验证多设备隔离、每链路视频路由、12 KiB 分片与 AOA UTF-8 编码及主机确定性 `serialNumber`/`description` 格式化，`windows-contract-tests` 验证 `SendInput` 状态机（主键归属、拖拽、取消）、`TrackpadEngine` 物理触控/手势/120 Hz 惯性滚动、USB HID Set-1 ScanCode / Consumer VK 键盘映射与 `ReleaseAll`、虚拟屏匹配与物理屏模式修改保护、BT.709 Limited BGRA→NV12 转换、DisplayConfig 增量路径激活/复制拆分规划器（不主动激活未启用的物理显示器），以及 `clipboardSyncEnabled` 配置持久化与 `ClipboardLoopGuard` / `SessionLink` 剪贴板防回环同步，`windows-host-smoke` 确保非 Windows 宿主下共享链路与状态代码也可编译。

## 传输与媒体架构

- **USB AOA 发现与传输**：非阻塞后台发现与热插拔重连，持续扫描 `18d1:2d00..2d05` 并自动将 `12d1:5000`（HDC）或复合接口切换为 AOA（握手基于系统 `MachineGuid` 与主机名透传确定性 `serialNumber` `dm:v1:windows:<hash16>` 与 `description` `DeskMate · <主机名>`）；视频分片固定 **12 KiB 载荷**（32 B 头 + 12 KiB < 16 KiB 读缓冲）；Bulk IN 独立读线程，退出仅 `release_interface` + `close`。流式期间支持 `SetWorkMode (0x0C)` 热切换「扩展副屏」与「键盘与触控板」模式，切入键鼠模式时暂停采集推流并保持 USB 链路与虚拟屏在线。
- **纯 USB 跨端文本剪贴板同步**：流式期间支持 `ClipboardSync (0x18)`（能力位 `kInputCapClipboardSync = 0x0080`），通过 `AddClipboardFormatListener` / `WM_CLIPBOARDUPDATE` 零轮询监听本机 UTF-8 文本变更，并在链路线程紧循环低延迟写入远端剪贴板（含 5×10 ms 短重试、1500 ms FNV-1a 防回环抑制及 64 KB 上限提示；可在「设置 → 通用」开关）。
- **虚拟扩展屏（`VirtualDisplayManager`）**：集成 Parsec VDD IOCTL（含 100ms keep-alive 与零闪烁状态保持）及 MttVDD 命名管道；**只按显式 DisplayConfig 路径数组增量激活**虚拟屏目标（`QueryDisplayConfig(QDC_ALL_PATHS)` → 路径规划器 → `SetDisplayConfig(SDC_USE_SUPPLIED_DISPLAY_CONFIG)`），不再主动调用 `SDC_TOPOLOGY_EXTEND` 强制点亮所有可用显示器（虚拟屏热插拔时的物理屏唤醒由 Windows 系统策略决定）；复制模式通过给虚拟屏分配独立 `sourceInfo.id` 拆分。以 `is_virtual` 作为安全边界：新建虚拟屏按设备名与 `is_virtual` 差分匹配（不依赖易变的 `HMONITOR`），禁止对物理显示器调用 `ChangeDisplaySettingsExW` 与 DPI 修改，同时兼容无物理屏或用户手动将虚拟屏设为主屏的场景；每个链路记录 `(adapterId, targetId)` 稳定身份与刷新后的 `\\.\DISPLAYn`，在拓扑/模式切换后立即重解析，避免冷启动首连采不到画面；内置 Windows 原生 per-monitor DPI 缩放调节（`DisplayConfigGetDeviceInfo(-3)` / `DisplayConfigSetDeviceInfo(-4)`），支持在首页拓扑底栏、在线设备菜单与「设置 → 显示与布局」直接按 `100%`–`300%` 调节虚拟屏原生缩放。
- **画面采集与编码**：优先通过 `IDXGIOutput5::DuplicateOutput1` 采集桌面（兼容 `R16G16B16A16_FLOAT` scRGB、`R10G10B10A2_UNORM` PQ/WCG 与 `B8G8R8A8_UNORM` SDR，失败时自动回退 `IDXGIOutput1::DuplicateOutput`）+ D3D11 预处理与 VideoProcessor（显式禁用 `VideoProcessorSetStreamAutoProcessingMode(FALSE)` 防止显卡驱动自动柔化/动态对比度，非 1:1 镜像缩放采用线性空间 Lanczos-2 锐利下采样，并在着色器内结合 `IDXGIOutput6::GetDesc1()`、`DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO` 与 `DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL` 对开启 Windows HDR / ACM 的物理主屏执行白点缩放、平滑色调映射与 sRGB 转换后再在统一 sRGB 空间合成鼠标光标；运行时动态开关 HDR 或调整 SDR 亮度滑块会自动重建采集管线）+ GDI 静态回退（含光标绘制）；光标合成实时感知目标显示器有效 DPI（`GetDpiForMonitor` / `GetDpiForSystem`）并按比例缩放光标尺寸与热点，在工作台或 Windows 系统设置中手动调整虚拟屏缩放时光标自动同步缩放；**颜色链路端到端统一为 BT.709 Limited Range（Y 16–235 / UV 16–240）**：D3D11 VideoProcessor 显式设置输入全范围 sRGB、输出 studio BT.709（优先 `ID3D11VideoContext1` 的 `VideoProcessorSetStreamColorSpace1` / `VideoProcessorSetOutputColorSpace1`），CPU 回退与 Media Foundation 输入/输出媒体类型（`MF_MT_VIDEO_NOMINAL_RANGE` / `MF_MT_YUV_MATRIX` / `MF_MT_VIDEO_PRIMARIES` / `MF_MT_TRANSFER_FUNCTION`）保持一致，避免平板端把 limited 码流按 full range 二次展开导致画面发灰；对拒绝颜色属性的厂商 MFT 自动降级重试并记录日志。Media Foundation 硬件 HEVC / H.264 编码，统一输出 Annex-B（IDR 前附带 VPS/SPS/PPS 或 SPS/PPS），支持按设备 `REQUEST_IDR`。
- **四模式反向触控注入**：支持 **兼容手势映射**、**仅单点触控**、**虚拟触控板** 及 **原生多点触控**（基于 Win32 `SendInput` 与 `InitializeTouchInjection`），自动按独占显示器的工作区绝对坐标精确映射。
- **键盘与触控板引擎（`TrackpadEngine` + HID 注入）**：无需精密触控板驱动即可在用户态将 `kInputFlagTrackpadSurface` 归一化触点映射至 120×72 mm 等效物理表面，提供 One-Euro 低通滤波、分段 S 曲线加速度、轻拍/双指右键/轻拍拖拽/三指拖移、sub-120 高精度 `WHEEL`/`HWHEEL` + 120 Hz 惯性动量滚动与落指即刹、三指手势（`Win+Tab` / `Alt+Tab`）与双指捏合缩放（`Ctrl+Wheel`）；键盘事件完整映射 USB HID Page `0x07` 至 Set-1 ScanCode（含 `E0` 扩展键）及 Consumer Page `0x0C` 媒体/亮度键，支持修饰键快照同步与退出/超时 `ReleaseAll` 防卡键。
- **纯 USB 虚拟麦克风（VB-Cable 桥接）**：协商 `kInputCapMicUplink (0x0400)` 后，可在左侧在线设备行开启麦克风并查看实时音量电平；主机侧通过 WASAPI 共享模式将 48 kHz 单声道上行 PCM 写入 VB-Cable（`CABLE Input`）使 Windows 应用从 `CABLE Output` 采音（带 120 ms 有界环形缓冲与断连/静音归零），未安装驱动时在「设置 → 系统环境与驱动 → 虚拟麦克风驱动」提供一键前往下载与重新检测。
- **屏幕排列记忆、插线自动连接与 Display P3**：按设备持久化锚点显示器稳定键与精确相对偏移 `(dx, dy)`，在画布或系统显示设置拖拽后自动回写，冷连/重连/休眠唤醒后重新贴边校准；支持「插入设备时自动连接」全局开关与单设备手动连接；支持 `SetColorProfile (0x1A)` 将 WCG/HDR 源在 Display P3 模式下映射至 Display P3 并写入 MFT 色彩属性。
- **应用内自动更新（`WinHTTP` + Ed25519）**：从 GitHub Releases 拉取带签名的 `update-manifest.json`，校验 SHA-256 与 Ed25519 数字签名后自动探测安装目录写权限：绿色便携目录直接原地替换；若安装在 `%ProgramFiles%\DeskMate` 等受保护目录，则先释放 USB/虚拟屏资源，通过 `ShellExecuteExW("runas")` 一次性 UAC 提权执行 `--apply-update` 完成 `桌伴副屏.exe`（含失败回滚）与 `drivers\` 同步、并校验 `InstallLocation` 后更新 Inno Setup 卸载注册表 `DisplayVersion`，子进程退出后由未提权的原进程拉起新版并退出旧进程（保留用户配置与已装驱动，不重复安装 Parsec VDD），支持自定义 GitHub 加速前缀。
