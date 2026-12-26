---
title: macOS 主控端指南
description: macOS 屏幕录制与辅助功能授权、重置旧授权、自签名证书与命令行参数。
---

macOS 主控端是原生 SwiftUI 工作台：采集走 `ScreenCaptureKit`，硬编走 `VideoToolbox`，虚拟扩展屏走 `CGVirtualDisplay`（运行时动态类查寻，不链接私有符号）。

## 安装

可在 [官网下载中心](/desk-mate/#download)（支持切换国内加速线路）或 [GitHub Releases](https://github.com/SupremacySakura/desk-mate/releases/latest) 获取，提供两种安装方式：

### 方式一：Homebrew 一键安装（推荐 · 免隔离弹窗）

官方 Homebrew Cask 自动区分 Apple Silicon（`arm64`）与 Intel（`x86_64`）架构下载 `.dmg`，配合 `--no-quarantine` 可跳过首次启动的 Gatekeeper 隔离提示：

```bash
brew install --cask --no-quarantine SupremacySakura/tap/deskmate
```

### 方式二：下载 `.dmg` 手动安装

1. 下载 `DeskMate-v*-macos-arm64.dmg`（Apple Silicon）或对应版本提供的 `DeskMate-v*-macos-x86_64.dmg`（Intel；若当前版本未提供，请前往 [GitHub Releases](https://github.com/SupremacySakura/desk-mate/releases) 查看历史版本或从源码构建）。
2. 双击打开 `.dmg`，按窗口引导把 **桌伴副屏.app** 拖入 **Applications（应用程序）**（镜内附带 `首次打开说明.txt`）。
3. 安装包已内置 `libusb`，**无需安装 Xcode 或 Homebrew**。

### 首次启动解除隔离（仅 DMG 手动安装可能需要）

安装包使用本地临时签名（未经 Apple 付费公证），如果从 `.dmg` 拖入后首次启动提示「已损坏 / 无法验证开发者」，在终端执行一次：

```bash
xattr -dr com.apple.quarantine "/Applications/桌伴副屏.app"
```

也可以在「应用程序」中按住 `Control` 键点击 **桌伴副屏.app → 打开**，或在官网下载中心「macOS 安装与解除隔离引导」面板一键复制上述命令。

## 权限

| 权限 | 是否必需 | 用途 |
| --- | --- | --- |
| **屏幕录制与系统音频录制** | 必需 | `ScreenCaptureKit` 采集画面；缺失时主窗口会引导打开系统设置 |
| **辅助功能** | 仅反向触控 | `CGEvent` / Virtual HID 注入；不授权仍可正常接收画面 |
| **虚拟麦克风插件（可选）** | 仅开启麦克风上行 | 应用内置双架构 `DeskMateVirtualMic.driver` HAL 插件，首次开启引导管理员安装至 `/Library/Audio/Plug-Ins/HAL/`，设置页支持一键卸载 |

- 授权入口：**系统设置 → 隐私与安全性**。授权后若系统要求，重启 DeskMate 再试。
- 重新编译覆盖 `.app` 后辅助功能授权可能失效：在主窗口点击 **「一键获取」** 重新注册；若仍无效，点击 **「重置旧授权」**（内部执行 `tccutil reset Accessibility`）后重新勾选。

## 退出方式

在应用菜单或顶部状态栏图标菜单中选择 **退出桌伴副屏**，或按 **⌘Q**。

- 关闭主窗口后，应用会自动退出程序坞（Dock）并常驻顶部菜单栏动态状态图标与菜单；重新打开主窗口或弹窗时自动恢复 Dock 图标。
- 未连接设备时，退出不会额外等待采集清理。
- 正在采集时，退出会先停止采集，最多等待 5 秒。
- 退出时只执行 `libusb_release_interface` + `libusb_close`，**不会**调用 `set_configuration(0)` 或 `libusb_reset_device`（实测两者都无法把设备送回 HDC 模式，还会把它留在 `18d1:2d00`）。

## 虚拟扩展屏与显示来源

- 默认启用自动虚拟扩展屏：`DisplaySession.createMatchingDevice()` 通过 `DMVirtualDisplay.m` 为每台接入设备创建独立的 `CGVirtualDisplay`（250 PPI + 像素 / 逻辑双 mode 发布，优先 2x HiDPI，特定系统版本无法发布 2x 时自动降级为 1x）。
- 也支持在设置或 CLI（`--display-id N`）中手动附着已有的外部扩展显示器。
- **应用绝不销毁不是自己创建的显示器**：手动附着模式下退出只做在线检查。
- 监听系统锁屏 / 解锁、显示器息屏 / 亮屏与睡眠 / 唤醒通知：锁屏且亮屏期间通过 IOKit 防休眠保活并持续实时推流锁屏画面，仅显示器息屏或系统休眠时暂挂推流保活 USB，方便单屏用户触控平板唤醒并解锁（锁屏期间同步保护剪贴板与屏幕布局）；异常或停止服务时立即停止编码并销毁由 DeskMate 创建的虚拟显示器。
- 响应 `SetColorProfile (0x1A)` 切换 `Sdr8Bit / Sdr10Bit / Hdr10Pq`：支持 `DMVirtualDisplay` EDR 探针与硬件 `VTProfileLevel_HEVC_Main10_AutoLevel` + P010 `IdleFramePacer`（失败静默回退 8-bit）；Touch Bar 动作路由已补齐「锁屏（`LockScreen`）」系统动作。

### HiDPI 缩放 3 档

扩展副屏模式下若虚拟屏满足 HiDPI 条件（`isHiDPICapable`），设备 `⋯` 菜单与拓扑画布左下角状态胶囊提供三档 `DisplayScalePreset`：

| 档位 | 逻辑尺寸 | 说明 |
| --- | --- | --- |
| 较大文字（`largerText`） | `0.8×` | 更大字号与控件 |
| 默认（`standard`） | `1.0×` | 逻辑尺寸 = 物理像素 / 2 |
| 更多空间（`moreSpace`） | `1.2×` | 更高信息密度 |

切换只需调用 `selectHiDPIMode`，**不销毁重建虚拟屏**；`ScreenCaptureKit` 采集输出尺寸始终锁死在设备协商物理像素，因此 USB 视频流与编码器无需重协商，实现 `< 100 ms` 零黑屏秒切。档位按设备持久化到 `PairedDeviceStore.preferredScalePreset`。

### 镜像源显示器

切入镜像主屏（`WorkMode::MirrorDisplay`）后，菜单提供 **镜像源显示器** 选择器：

- 默认「跟随主屏（默认）」；
- 主机存在 ≥ 2 块物理显示器时可指定任意在线物理显示器作为采集源（剔除 DeskMate 自身虚拟屏）；
- 选择结果按设备持久化到 `PairedDeviceStore.mirrorSourceDisplayID`；
- 记忆的显示器离线时自动静默回退到当前主屏；
- 主机没有可用物理显示器时无法切入镜像主屏（Host 回复 `kWorkModeFlagRejected`，客户端保持原模式并提示）。

## 自签名证书（可选）

如需使用固定自签名代码签名证书替代临时签名（配合应用内更新减少重新授权频率），可运行一次：

```bash
bash apps/macos-host/scripts/create-self-signed-cert.sh
```

然后在钥匙串中信任 `DeskMate Local Signer`。

## 命令行参数

可执行文件路径：`build/桌伴副屏.app/Contents/MacOS/DeskMate`

```bash
./build/桌伴副屏.app/Contents/MacOS/DeskMate --list-displays
./build/桌伴副屏.app/Contents/MacOS/DeskMate --codec h264 --fps 60
./build/桌伴副屏.app/Contents/MacOS/DeskMate --display-id <显示器ID>
./build/桌伴副屏.app/Contents/MacOS/DeskMate --dry-run
```

| 参数 | 默认值 | 说明 |
| --- | --- | --- |
| `--display-id N` | 自动创建虚拟屏 | 借用指定的已有扩展显示器，而非自动生成虚拟显示器 |
| `--create` | 关 | 强制自建 `CGVirtualDisplay` |
| `--width` / `--height` | `2800` / `1840` | 关闭自动匹配分辨率时的默认采集像素尺寸 |
| `--fps N` | `60` | 默认目标帧率（`60` / `90` / `120`） |
| `--codec NAME` | `hevc` | 视频编码格式：`hevc` 或 `h264` |
| `--list-displays` | — | 打印当前在线显示器列表后退出 |
| `--dry-run` | 关 | 仅本地采集编码测试，不连接 USB |

## 从源码构建

```sh
cd apps/macos-host
make app      # 生成 build/桌伴副屏.app
make libusb   # 可选：按 MIN_MACOS_VERSION ?= 15.0 编译独立 libusb 并缓存到 build/
make dmg      # 自动校验 / 补编 <= 15.0 兼容 libusb，生成并签名 .dmg/.zip 到 dist/macos/
make test     # 打包 / 参数 / minos / 链接 / 脱敏契约检查与 usb-byte-io-test、trackpad-keyboard-test
```

依赖：Xcode 命令行工具、`libusb`（`brew install libusb`）。`Makefile` 会通过 `brew --prefix libusb` 探测 `/opt/homebrew`（Apple Silicon）或 `/usr/local`（Intel），也可用 `LIBUSB_PREFIX` / `ARCH` / `MIN_MACOS_VERSION` 覆盖。

当系统 Homebrew `libusb` 的 `minos` 高于 `15.0` 时，`make dmg` 会自动通过 `scripts/build-libusb.sh` 从官方源码编译 `15.0` 兼容版本（禁用高版本 SDK 的 `_pipe2`），并由 `scripts/package-dmg.sh` 与 `tests/contract.sh` 校验主程序与内嵌 `libusb-1.0.0.dylib` 的 `minos <= LSMinimumSystemVersion`。

## 排障要点

- **已显示「正在发送画面」但设备侧黑屏**：检查 **屏幕录制与系统音频录制** 是否勾选 `DeskMate`；若刚重新授权或重编应用，请重启 DeskMate 再试。
- **诊断中显示收到触控事件但光标无响应**：确认已开启「平板触控回传」开关，并点击「一键获取」；重新编译覆盖过 `.app` 时建议先点「重置旧授权」。
- **桥接日志**：`BridgeSession.cpp` 每 5 秒输出一行 `state=… rx=…B tx=…B frames=… bulkErrors=… profile=…`，一次运行就能判断设备是否真的发出了 `ClientHello`（`rx` 是否从 0 增长）。
- **强制退出 Host 后设备停留在 USB 配件模式**：拔下 USB 数据线重新插一次即可恢复为常规 HDC / MTP 传输模式。

## 已知限制

- 扩展副屏直触默认侧重单指鼠标等价控制 + 双指滚动（四模式可切换）；手写笔输入通过纯用户态 `CGEvent`（`.tabletProximity` + `.tabletPoint`）直接注入压感、倾角、悬停与橡皮擦（详见 [数位屏与数位板](/desk-mate/docs/features/drawing-tablet/)）；全键盘（HID Page `0x07` / Consumer `0x0C`）与独立多点触控板手势通过「键盘与触控板」模式提供。
- 采集尺寸与设备面板不一致时由设备端按比例缩放，默认 1:1 匹配协商分辨率。
- `CGVirtualDisplay` 是 macOS 私有 API，不同 macOS 小版本对其 HiDPI 模式发布行为存在差异；如遇特定版本限制可切换为借用外部已存在的扩展显示器。
