---
title: 快速上手
description: 桌伴副屏（DeskMate）四端系统要求、下载选择与三步连接流程。
---

桌伴副屏（DeskMate）支持 USB 有线直连与私有局域网连接，把 HarmonyOS NEXT 与 Android 平板 / 手机变成 macOS 与 Windows 的独立扩展副屏。
画面、触控、音频及剪贴板数据在已连接设备之间直接传输，无需云端中转。Android 应用内更新按用户设置访问 GitHub Releases 或自选镜像。

:::tip[最快路径]
先在 [下载中心](/desk-mate/#download) 取对应平台的预编译安装包，再按下文三步连接即可；只有需要定制或二次开发时才需要从源码编译。
:::

## 1. 系统要求

| 平台 | 角色 | 最低要求 | 备注 |
| --- | --- | --- | --- |
| **macOS** | 主控端 | macOS 15.0+（Apple Silicon `arm64` / Intel `x86_64` 双架构） | 安装包已内置 `libusb`，无需安装 Xcode 或 Homebrew |
| **Windows** | 主控端 | Windows 10 / 11（x64） | 支持免驱 IP-over-USB（USB 网络共享）/ 私有局域网；若走传统 USB AOA，压缩包内置 `wdi-bind.exe`（一键绑定）与 `zadig-2.9.exe`（手动兜底），并附带 `parsec-vdd-0.45.0.0-setup.exe` |
| **HarmonyOS NEXT** | 客户端 | `compatibleSdkVersion 6.1.1(24)` / `targetSdkVersion 26.0.0` | 平板与手机均可；平板实测 MatePad Pro `MRDI-W00` |
| **Android** | 客户端 | Android 8.0+（`minSdk 26` / `targetSdk 35`） | APK 内置 `arm64-v8a` 真机与 `x86_64` 架构 |

线材要求：**支持数据传输的 USB-C 数据线**（仅充电线无法建立 AOA 链路）。多设备并接时建议直接接主机 USB 口，或使用供电充足的 USB 3.0 Hub。

## 2. 下载选择

所有产物都发布在 [GitHub Releases](https://github.com/SupremacySakura/desk-mate/releases/latest)，也可直接在 [官网下载中心](/desk-mate/#download) 切换 **国内加速线路** 下载并核对 SHA-256：

| 平台 | 产物 / 方式 | 说明 |
| --- | --- | --- |
| macOS Apple Silicon | `DeskMate-v*-macos-arm64.dmg`（另有同名 `.zip`）或 `brew install --cask --no-quarantine SupremacySakura/tap/deskmate` | DMG 内置拖入引导与 `首次打开说明.txt`；Homebrew 安装自动免隔离弹窗 |
| macOS Intel | `DeskMate-v*-macos-x86_64.dmg`（或 `.zip`） | 按版本提供，缺失 HEVC 硬编的机型会自动回退到 H.264；若当前版本未提供请见 [GitHub Releases](https://github.com/SupremacySakura/desk-mate/releases) 历史版本或从源码构建 |
| Windows | `DeskMate-v*-windows-x64-setup.exe`（推荐 · 内置虚拟屏驱动）或 `DeskMate-v*-windows-x64.zip`（绿色便携版） | 安装器一键静默安装 Parsec VDD；便携版解压即用 |
| Android | `DeskMate-v*-android.apk` | 下载即装，无需开启 USB 调试 |
| HarmonyOS NEXT | **华为应用市场搜索「桌伴副屏」直接安装（推荐）**；另有 `DeskMate-v*-harmonyos-unsigned.hap` | 应用市场一键安装；未签名 `.hap` 仅供需要离线重签 / 源码定制的开发者使用 |

每个产物都附带 `.sha256` 校验文件；落地页的下载中心可以直接展开并复制 SHA-256。

### macOS 首次启动解除隔离

- **推荐**：使用 Homebrew `--no-quarantine` 安装，可跳过 Gatekeeper 隔离提示：
  ```bash
  brew install --cask --no-quarantine SupremacySakura/tap/deskmate
  ```
- **DMG 安装**：安装包使用本地临时签名（未经 Apple 公证）。首次启动如果提示「已损坏 / 无法验证开发者」，在终端执行一次：
  ```bash
  xattr -dr com.apple.quarantine "/Applications/桌伴副屏.app"
  ```

### HarmonyOS NEXT 安装方式

**华为应用市场搜索「桌伴副屏」直接安装（`v1.16.0` 已上架，推荐）**

鸿蒙平板与手机用户直接打开设备上的 **华为应用市场**，搜索 **「桌伴副屏」** 一键安装即可（应用名称 `桌伴副屏`，包名 `com.supremacy.deskmate`），无需手动重签，也无需安装 DevEco Studio。`v1.17.0` 目前正在应用市场审核中，如需提前体验新版数位板功能可使用下方未签名 `.hap` 自行重签安装。

**未签名 `.hap` 重签安装（开发者 / 离线备选）**

HarmonyOS NEXT **不支持直接安装未签名的 `.hap`**。Release 提供的 `DeskMate-v*-harmonyos-unsigned.hap` 是为了省去安装 DevEco Studio 与编译 C++ 原生代码的步骤：

1. 用你自己的华为调试证书（绑定设备 UDID），通过 `hap-sign-tool` 或常用鸿蒙重签工具重签；
2. `hdc install` 安装到设备；
3. 或者直接按 [HarmonyOS 客户端指南](/desk-mate/docs/guides/harmonyos/) 在 DevEco Studio 中一键运行安装。

仓库内 `apps/harmonyos-client/build-profile.json5` 保持 `"signingConfigs": []`，**签名材料与口令不入库**。

## 3. 三步连接

1. **插线连接** — 用 USB-C 数据线把平板 / 手机接到电脑，并在设备上打开「桌伴副屏」。
2. **允许 USB 配件** — 设备弹出「是否允许访问 USB 配件」时点击 **允许**，AOA 双向 Bulk 通道随即建立。
3. **自动创建虚拟扩展屏** — 桌面端握手完成后，为每台设备自动创建匹配其分辨率与刷新率的独立虚拟显示器，并按空闲方向无重叠排布（右 / 左 / 下 / 上）。

将窗口拖入副屏即可使用。点击左侧 **拓扑布局图** 或设备卡片上的「右侧 / 左侧 / 上方 / 下方」按钮可随时调整屏幕位置。

## 4. 系统权限与驱动

- **macOS**：按界面引导授予 **屏幕录制权限**（`ScreenCaptureKit` 必需）与 **辅助功能权限**（反向触控必需）。详见 [macOS 主控端指南](/desk-mate/docs/guides/macos/)。
- **Windows**：独立虚拟扩展屏需安装 **Parsec VDD** 虚拟屏驱动（使用一体化 `.exe` 安装器时自动完成）。**不再强制安装 WinUSB / UsbDk**：开启「USB 网络共享」即可免驱使用 IP-over-USB，或直接走私有局域网连接；仅在使用传统 USB AOA 通道时才需要绑定 WinUSB（优先使用工作台内置的一键 `wdi-bind.exe`，失败再用 Zadig 手动兜底）。详见 [Windows 主控端指南](/desk-mate/docs/guides/windows/)。

## 5. 连接后的常见入口

- 桌面端左侧设备列表按「本机 / 在线 / 离线」分组；设备 `⋯` 菜单提供 **扩展 / 镜像 / 键鼠 / 数位板（平板）** 四态切换、**副屏方位**、**HiDPI 缩放 3 档** 与 **镜像 / 数位板映射显示器**。
- 平板端首页提供 **扩展副屏 / 镜像主屏 / 键盘与触控板 / 数位板** 四张工作模式卡片（手机端隐藏纯数位板入口，保留前三种模式及屏幕直画能力）；全屏 HUD 可一键横竖屏翻转或热切到键鼠 / 数位板模式。
- 客户端「设置」里可调输出分辨率、刷新率、画质模式、最高码率、**色彩模式（自动 / 标准 sRGB / 广色域 P3）** 与 **10-bit / HDR（关闭 8-bit / 10-bit SDR / 真 HDR）**；全屏性能浮窗实时显示 Rx / Rd FPS、丢帧率、码率、位深/HDR 状态、USB RTT、硬解耗时与电量，全屏 HUD 支持 **「仅笔防误触」**、一键横竖屏翻转与键鼠热切换；键鼠模式下 Touch Bar 支持最多 12 套自定义场景与 `350 ms` 前台应用自动切换。
- 桌面端与 Android 均支持按需开启 **「插入设备时自动连接 / USB 连接时自动唤起应用」**，避免纯充电或传文件被打断；全模式均支持独立开启 **虚拟麦克风**（按需前台授权，不做后台录音）。

## 下一步

- [macOS 主控端指南](/desk-mate/docs/guides/macos/)
- [Windows 主控端指南](/desk-mate/docs/guides/windows/)
- [HarmonyOS NEXT 客户端指南](/desk-mate/docs/guides/harmonyos/)
- [Android 客户端指南](/desk-mate/docs/guides/android/)
- [显示与多屏拓扑](/desk-mate/docs/features/display-and-topology/)
- [数位屏与数位板](/desk-mate/docs/features/drawing-tablet/)
- [常见问题排查](/desk-mate/docs/guides/troubleshooting/)
