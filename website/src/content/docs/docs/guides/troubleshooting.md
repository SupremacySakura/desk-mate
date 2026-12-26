---
title: 常见问题排查
description: 连接、驱动、权限与画面问题的排查清单，以及诊断 HUD 指标说明。
---

## 连接类

### 连接后一直停在「等待设备确认」（`awaiting_client_hello`）

确认设备上已打开 **桌伴副屏** 并停留在前台，且在系统弹出的「允许访问 USB 配件」提示框中点击了 **允许**。

如果设备切换到 accessory 模式后应用退到后台：从设备桌面重新打开应用即可。开发调试时可用辅助脚本自动拉回前台（需在 HDC 模式下启动）：

```sh
cd apps/macos-host
make device-foreground HDC=/Applications/DevEco-Studio.app/Contents/sdk/default/openharmony/toolchains/hdc BUNDLE=com.supremacy.deskmate
```

### 强制退出 Host 后设备停留在 USB 配件模式

拔下 USB 数据线重新插一次即可恢复为常规 HDC / MTP 传输模式。

:::note[为什么不能用 USB Reset]
Host 退出与断开仅执行 `libusb_release_interface` + `libusb_close`，**严禁**调用 `set_configuration(0)` 或 `libusb_reset_device`——实测两者都不能把设备送回 HDC 模式，还会把它留在 `18d1:2d00`。
:::

### 主控端手动断开后如何恢复

主控端手动断开后立即销毁虚拟屏与采集，同时保持 USB Bulk IN 轻量待机监听：无需拔插数据线、也无需双边操作，仅在平板 / 手机端点击 **「重新连接」** 即可单边唤醒电脑端恢复扩展屏。

## Windows 类

### 使用传统 USB AOA 时：手机点允许后仍显示等待接入，或一直卡在协商

可先尝试免驱方案：在手机 / 平板开启「USB 网络共享」走高速 IP-over-USB 或直接走私有局域网连接（无需绑定 WinUSB）。若仍需使用传统 USB AOA 通道，按 [Windows 主控端指南](/desk-mate/docs/guides/windows/) 的 **步骤 1（可选）** 优先使用工作台内置的 **「一键绑定 WinUSB」**（`wdi-bind.exe`）与 **「一键关闭」** 冲突进程（`hdc`、`adb` 或手机助手程序），失败再用 `Zadig` / `UsbDk` 手动兜底。

### 连接后只显示电脑已有屏幕或全黑，没有扩展出新屏幕

确认已安装 **Parsec VDD** 并在 DeskMate **「设置 → 系统环境与驱动」** 显示为绿色；若手动开启了 `ParsecVDisplay` 窗口，请关闭它后重新插拔设备，让 DeskMate 自动创建虚拟屏。

### 高刷下丢帧 / 断链

- 90 Hz（11.1 ms）/ 120 Hz（8.33 ms）会放大 30 / 60 Hz 下被帧预算掩盖的问题；若出现 `captureDropped` 暴涨、`bulkErr` 增长或突然断链，请先确认使用最新版本（异步 Bulk 传输、NV12 纹理池、IDR 恢复门控均已修复）。
- MFT 静默降帧（120 → 90 → 60 → 30）会在日志与诊断中显式提示。

## macOS 类

### 已显示「正在发送画面」，但设备侧无画面或黑屏

检查 **系统设置 → 隐私与安全性 → 屏幕录制与系统音频录制** 中是否勾选了 `DeskMate`；若刚重新授权或重编应用，请重启 DeskMate 再试。

### 诊断中显示收到触控事件，但 Mac 光标无响应

检查是否开启了 **「平板触控回传」** 开关，并点击 **「一键获取」**；若重新编译覆盖过 `.app`，建议点 **「重置旧授权」**（`tccutil reset Accessibility`）后重新勾选辅助功能。

### 桥接日志怎么看

`BridgeSession.cpp` 每 5 秒输出一行：

```text
state=… rx=…B tx=…B frames=… bulkErrors=… profile=…
```

一次运行就能判断设备是否真的发出了 `ClientHello`（`rx` 是否从 0 增长）。

:::caution[macOS GUI 启动下日志会被脱敏]
`AppControllerBridge.swift` 使用 `NSLog("DeskMate bridge: %@", ...)`，直接双击 `.app` 启动时统一日志会把状态串脱敏为 `<private>`。需要明文日志时请从终端重定向 `stderr` 重启应用，并重新在平板点一次「允许 USB 配件」。
:::

## 画面与显示类

### 异比例分辨率画面被拉伸

客户端「画面安全区」的 **全屏铺满** 只清零安全区边距，仍按实际协商分辨率（`activeResolution`）等比居中显示以避免拉伸；若你看到拉伸，请确认使用的是包含该修复的版本。

### 静止桌面 4 秒循环自动断连重连

客户端渲染看门狗已同时核对 `framesReceived` 增长：静止桌面主机跳过编码帧时不再误判为解码卡死。若仍出现，请附上桥接日志与诊断快照提交 Issue。

### 切换界面或旋转后黑屏

`OnSurfaceChanged` 在同一 `OHNativeWindow` 下保留解码器并动态重读尺寸；返回首页保留 Surface 租约。系统重建 Surface 时会自动重发关键帧恢复。

## 诊断 HUD 指标说明

客户端全屏性能浮窗（双行胶囊）与诊断页实时展示：

| 指标 | 含义 |
| --- | --- |
| **Rx FPS** | 接收帧率（协议层收到并入队的视频帧） |
| **Rd FPS** | 渲染帧率（解码器输出到 Surface 的帧） |
| **丢帧率（%）** | 实时丢帧比例；仅 `> 0%` 时以告警色显示 |
| **码率** | 当前编码码率（Mbps） |
| **USB RTT（ms）** | 链路往返延迟；设备每秒主动发起 `request_clock_sync()` 探测 |
| **硬解耗时（ms）** | 硬解器按帧 PTS 统计输入至输出的 EMA 平均耗时（`decodeAvgMs`） |
| **协商分辨率** | 当前 `activeResolution` |
| **工作模式** | 扩展副屏 / 镜像主屏 / 键盘与触控板 / 数位板 |
| **画质与码率** | 当前画质档位与最高码率上限 |
| **主机能力** | 输入能力位十六进制值 + 镜像 / 画质是否支持 |
| **电量（%）** | 本机电量（鸿蒙每 15 秒轮询 `batteryInfo`） |

Host 侧桥接日志与运行诊断包含：瞬时与 5 s 窗帧率、编码码率、帧间隔 `gapMs.avg` / `gapMs.max`、`host_pending_video_bytes`、`backlog` / `usbTimeout` / `bulkErrors` / `encDrop` 累加计数器、协议会话拒绝 `rej`（`idr` / `inv` / `oth`）、流状态占比与 Host CPU / RSS。

## 采集诊断信息

- 桌面端：连接诊断可复制状态；工作台内置运行诊断日志。
- 设备端：诊断页快照同步导出 `decodeAvgMs`、`linkRttMs`、`preferredResolution`、`displayResolution` 等字段。
- 提交 Issue 时请附上：版本号、平台与系统版本、USB 拓扑（是否经过 Hub / 扩展坞）、桥接日志片段与设备端诊断快照。

## 相关文档

- 验证记录与真机排障总结：[docs/verification-notes.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/verification-notes.md)
- 性能验证与浸泡实测：[性能验证与浸泡实测](/desk-mate/docs/architecture/benchmarks/)
