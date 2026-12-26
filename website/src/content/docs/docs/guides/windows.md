---
title: Windows 主控端指南
description: Windows 端 WinUSB / UsbDk 驱动绑定、Parsec VDD 虚拟屏、便携编译与命令行参数。
---

Windows 主控端是 Direct2D / DirectWrite 自绘工作台（含系统托盘）：采集走 DXGI Desktop Duplication，硬编走 Media Foundation，虚拟扩展屏走 **Parsec VDD / MttVDD**。

## 下载与安装方式

可在 [官网下载中心](/desk-mate/#download)（支持切换国内加速线路）或 [GitHub Releases](https://github.com/SupremacySakura/desk-mate/releases/latest) 获取：

- **一体化安装器（`DeskMate-v*-windows-x64-setup.exe`，推荐）**：向导支持在安装主程序时自动静默配置 **Parsec VDD 虚拟屏驱动**（若系统已安装则自动跳过）、创建桌面/开始菜单快捷方式并注册标准卸载入口（默认保留 Parsec VDD）。
- **绿色便携压缩包（`DeskMate-v*-windows-x64.zip`）**：解压后直接运行静态链接的 `桌伴副屏.exe`（无需 VC++ 运行库），压缩包 `drivers/` 目录已内置 `wdi-bind.exe`、`zadig-2.9.exe` 与 `parsec-vdd-0.45.0.0-setup.exe`。若某次 Release 仅发布便携包，官网会自动将其作为主下载入口。

:::note[首次使用说明]
- **不再强制安装 AOA / WinUSB / UsbDk 驱动**：在手机或平板开启「USB 网络共享」后，Windows 原生自带 RNDIS / CDC NCM 驱动，可直接免驱走高速 **IP-over-USB** 或私有局域网连接。仅在使用传统 USB AOA 通道时才需要执行下方 **步骤 1（可选）**。
- **独立虚拟扩展屏仍需 Parsec VDD**：Windows 没有类似 macOS `CGVirtualDisplay` 的系统级用户态虚拟显示器接口，需安装 Parsec VDD（使用一体化 `.exe` 安装器时自动完成）。
:::

## 步骤 1（可选）：绑定 USB AOA（WinUSB）驱动

仅当您希望使用传统 USB AOA 通道（而非免驱 IP-over-USB / 私有局域网）时，才需要为切换到 AOA 配件模式后的接口绑定 `WinUSB` 驱动，使 `libusb` 可以读取 USB Bulk 通道。

### 推荐：工作台一键绑定（`wdi-bind.exe`）

1. 用 USB-C 数据线连接设备，打开 Windows 版 `桌伴副屏.exe` 与设备端 `桌伴副屏`（设备弹出配件权限时点 **允许**）。
2. 工作台检测到 `18D1:2D0x` 缺少 WinUSB 时会自动弹出提示条，点击 **「一键绑定 WinUSB」** 并确认管理员授权。
3. 程序调用随附的独立助手 **`drivers\wdi-bind.exe`**（基于 `libwdi 1.5.1`，LGPL-3.0）静默完成绑定。

白名单严格限定 `18D1:2D00..2D05`（含复合设备 `MI_00` / `Interface 0`），**绝不覆盖 `12D1:5000`（HDC）或 MTP 接口**。

### USB 端口冲突检测与一键关闭

后台若存在 `adb.exe`、`hdc.exe` 或华为手机助手（`HiSuite` 及后台服务）占用 USB 接口，工作台会在连接受阻时直接指明冲突进程名并提供 **「一键关闭」** 按钮（优先 `adb kill-server` / `hdc kill` / 优雅停服，关闭后自动复检 IDE 是否重启进程）。也可在 **「设置 → 环境与驱动 → USB 端口占用」** 手动扫描。

### 手动兜底（Zadig / UsbDk）

- 压缩包保留 **`drivers\zadig-2.9.exe`**（可在「设置 → 环境与驱动」点击 `Zadig` 打开），勾选 `Options → List All Devices` 后仅为 **`18D1:2D00` / `18D1:2D01`（Interface 0）** 安装 **WinUSB**。
- 也可以安装 [UsbDk](https://github.com/daynix/UsbDk/releases) 过滤驱动。AOA 链路采用 **WinUSB 优先 + 一次性 UsbDk 切换兜底**（跨后端按 VID:PID 匹配），压缩包内已随附 UsbDk 安装器与界面引导。

配置完成后，在 DeskMate **「设置 → 环境与驱动」** 确认 **USB AOA 驱动** 与 **USB 端口占用** 状态均为绿色就绪。

## 步骤 2：安装 Parsec VDD 虚拟屏驱动

1. 双击压缩包内置的 **`drivers\parsec-vdd-0.45.0.0-setup.exe`**（或点击工作台 **「安装驱动」**；也可从 [Parsec VDD Releases](https://github.com/nomi-san/parsec-vdd/releases) 下载最新版）。
2. Parsec Virtual Display Driver 具备微软 WHQL 正式签名，**无需开启 Windows 测试模式**；同时兼容 **MttVDD / Virtual Display Driver**。
3. 安装后**不需要手动打开或常驻 `ParsecVDisplay` 界面**——请关闭手动打开的 ParsecVDisplay 托盘，避免与 DeskMate 争抢虚拟屏索引。

### 全自动生命周期

- 设备接入并完成握手后，`桌伴副屏.exe` 通过驱动 IOCTL 通知 Parsec VDD **自动创建** 一块独立虚拟扩展屏，并匹配设备分辨率与刷新率；
- 自动把虚拟屏错开排布在已有物理显示器的指定方位（**绝不抢占电脑原有的真实显示器**）；
- 设备断开或退出 DeskMate 时自动移除该虚拟显示器。

打开 **「设置 → 系统环境与驱动」**，确认「虚拟显示器驱动」显示为 **「Parsec VDD 已就绪」**（绿色）。

:::note[安全边界]
DeskMate 以 `is_virtual` 作为唯一安全边界：**禁止**对物理显示器调用 `ChangeDisplaySettingsExW` 改分辨率 / 刷新率，也**禁止**修改物理屏 DPI。不会静默劫持或镜像主屏，仅支持手动选择电脑已有的物理显示器。
:::

## 虚拟屏 DPI 与光标缩放

- 通过 `QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, ...)` 定位目标 Parsec VDD 虚拟屏对应的 `LUID adapterId` + `UINT32 sourceId`，并严格校验 `is_virtual == true`。
- 读取 `DISPLAYCONFIG_DEVICE_INFO_GET_DPI_SCALE`（`minScaleRel` / `curScaleRel` / `maxScaleRel`，`0` 为系统推荐基准，每 ±1 代表一档 25% 步进）。
- 语义档位映射：`standard → 0`、`largerText → min(+1, maxScaleRel)`、`moreSpace → max(-1, minScaleRel)`。
- 通过 `DisplayConfigSetDeviceInfo(DISPLAYCONFIG_DEVICE_INFO_SET_DPI_SCALE)` 即刻生效，**不重建虚拟屏、不中断 DXGI 桌面复制**。
- 光标合成实时感知目标显示器有效 DPI（`GetDpiForMonitor` / `GetDpiForSystem`），按比例缩放光标尺寸与热点。

## 运行方式与命令行

不带参数直接双击 `桌伴副屏.exe` 会打开工作台（含拓扑布局图、在线副屏管理、系统托盘与诊断日志），同时保留命令行开关：

| 参数 | 说明 |
| --- | --- |
| `--headless` | 无界面运行，仅链路与采集 |
| `--list-monitors` | 打印当前可采集显示器（标注虚拟 / 主屏信息）后退出 |
| `--width N --height N --fps N` | 期望分辨率与刷新率 |
| `--codec hevc\|h264` | 首选编码格式 |
| `--no-auto-match` | 关闭按设备协商尺寸自动匹配 |
| `--help` | 打印命令行用法 |

## 构建

### 方式 A：Visual Studio 2022 + CMake + vcpkg

依赖：Visual Studio 2022（Desktop C++ / Windows SDK 10.0.22621+）、CMake 3.20+、libusb 1.0（`vcpkg install libusb:x64-windows`）。

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake `
  -DDESKMATE_BUILD_WINDOWS_HOST=ON
cmake --build build --config Release
```

未找到 libusb 时 CMake 会退化为 stub 构建：链路 / Session 逻辑仍可编译和测试，但 `LibusbAoaDiscovery::initialized()` 返回 false。

### 方式 B：便携 llvm-mingw 构建

```powershell
powershell -ExecutionPolicy Bypass -File apps/windows-host/build-portable.ps1 `
  -ToolchainDir C:\dm\llvm-mingw-20261117-ucrt-x86_64 `
  -LibusbSource C:\dm\libusb-1.0.30 `
  -OutputDir    C:\dm\build
```

产出静态链接的单文件 `桌伴副屏.exe`（无 DLL 依赖）。

### 方式 C：局域网远程构建机（本仓库默认流程）

Windows 产物无法在 macOS 上交叉编译。本仓库固定使用一台局域网 Windows 构建机（`Administrator@192.168.43.4`，已配置公钥免密）远程编译：

```bash
bash scripts/build-windows-remote.sh --verify
```

## 传输与媒体架构要点

- **USB AOA 发现与传输**：非阻塞后台发现与热插拔重连，持续扫描 `18d1:2d00..2d05`，并自动把 `12d1:5000`（HDC）或复合接口切换为 AOA；握手基于系统 `MachineGuid` 与主机名透传确定性 `serialNumber`（`dm:v1:windows:<hash16>`）与 `description`（`DeskMate · <主机名>`）。视频分片固定 **12 KiB 载荷**（32 B 头 + 12 KiB < 16 KiB 读缓冲），Bulk IN 独立读线程。
- **采集与编码**：DXGI Desktop Duplication（`IDXGIOutput5::DuplicateOutput1`）+ D3D11 着色器管线（8-bit 走 BT.709 Limited / Display P3；10-bit / HDR 走 GPU `scRGB/PQ → P010` 着色器与硬件 HEVC Main10 MFT，自动识别 MttVDD HDR 扩展屏并在默认 Parsec VDD 下走 10-bit SDR，异常或 `AwaitingFirstIdr` 重配边界自动平滑回退 8-bit）+ GDI 静态回退（含光标绘制）；Media Foundation 硬件 HEVC / H.264，统一输出 Annex-B（IDR 前附带 VPS/SPS/PPS 或 SPS/PPS），支持按设备 `REQUEST_IDR`。
- **五模式反向触控、触屏游戏模式与 Windows Ink 数位笔**：支持 **触屏游戏模式（卡牌/策略直控）**、**原生屏幕触控**、**虚拟触控板**、**兼容手势映射** 与 **仅单点触控**；其中触屏游戏模式支持无需鼠标先移至副屏的跨屏绝对定位点击/拖拽、28/32 ms 按压保底、24 ms 双指错峰宽限与右键取消、高分屏滚轮死区及三/四指系统快捷键屏蔽；全触控模式接入帧级触点对账防幽灵触点，原生触控升级至 `CreateSyntheticPointerDevice(PT_TOUCH)` 适配多屏负坐标与 `PerMonitorV2` DPI；手写笔通过 `CreateSyntheticPointerDevice(PT_PEN)` 注入 Windows Ink（`WM_POINTER`）1024 级压感、倾角、悬停与侧键（详见 [数位屏与数位板](/desk-mate/docs/features/drawing-tablet/)）。
  - **Krita / 绘画软件压感注意**：DeskMate Windows 端通过系统原生 **Windows Ink（`WM_POINTER`）** 注入免驱压感；在 **Krita**（及部分默认走旧版 `WinTab` 的软件）中使用时，需在 **设置 → 配置 Krita → 数位板设置** 中将数位板输入 API 切换为 **Windows 8+ Pointer Input（Windows Ink）** 并完全重启软件。
- **键鼠引擎**：`TrackpadEngine` 将归一化触点映射至 120×72 mm 等效物理表面，One-Euro 低通滤波 + 分段 S 曲线；键盘事件完整映射 USB HID Page `0x07` 到 Set-1 ScanCode（含 `E0` 扩展键）与 Consumer Page `0x0C` 媒体 / 亮度键，支持修饰键快照自愈与 `ReleaseAll` 防卡键。
- **虚拟麦克风桥接（VB-Cable）**：自动检测 **VB-Cable（`CABLE Input`）** 并将 USB 上行 48 kHz 单声道 PCM 写入 `CABLE Input`（会议 / 录屏软件选择 `CABLE Output` 即可收音），未安装时在「设置 → 系统环境与驱动 → 虚拟麦克风驱动」提供一键安装引导。
- **屏幕排列记忆、插线自动连接与 Display P3**：按设备持久化锚点显示器与精确相对偏移 `(dx, dy)`（支持双向回写与唤醒恢复）；支持「插入设备时自动连接」全局开关与单设备手动连接；响应 `SetColorProfile (0x1A)` 在 Display P3 模式下将 WCG / HDR 源映射至 Display P3。
- **应用内自动更新**：`WinHTTP` + Ed25519，从 GitHub Releases 拉取带签名的 `update-manifest.json`，校验 SHA-256 与数字签名后原地重命名替换 `桌伴副屏.exe`（`%ProgramFiles%` 安装目录触发一次性 UAC 提权更新并同步卸载版本号）并重启（不影响已安装的 WinUSB 与 Parsec VDD 驱动），支持自定义 GitHub 加速前缀。

## 契约测试（任意宿主机）

```sh
bash apps/common/tests/run_platform_tests.sh
```

其中 `aoa-session-tests` 验证多设备隔离、每链路视频路由、12 KiB 分片与 AOA UTF-8 编码及主机确定性 `serialNumber` / `description` 格式化；`windows-contract-tests` 验证 `SendInput` 状态机、`TrackpadEngine` 物理触控 / 手势 / 120 Hz 惯性滚动、USB HID Set-1 ScanCode / Consumer VK 键盘映射与 `ReleaseAll`，以及虚拟屏匹配与物理屏模式修改保护；`windows-host-smoke` 确保非 Windows 宿主下共享链路与状态代码也可编译。
