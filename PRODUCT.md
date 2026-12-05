# 桌伴副屏（DeskMate）

<!-- impeccable:product-schema 1 -->

## Platform

adaptive

跨平台四端原生应用：桌面主控端运行于 **macOS**（SwiftUI）与 **Windows**（Direct2D），移动接收端运行于 **HarmonyOS NEXT**（ArkTS + C++ N-API）与 **Android**（Java + C++ JNI），按各自平台的操作习惯与深浅色系统主题呈现。

## Users

需要通过 USB 有线连接将鸿蒙或 Android 平板/手机变成 Mac 或 Windows 电脑独立扩展副屏、键鼠触控台与外接音频设备的开发者和办公用户。

## Product Purpose

DeskMate 通过一根 USB-C 数据线为电脑提供独立虚拟扩展桌面、低延迟硬件编解码画面、四模式反向触控、热切换「键盘与触控板 + Touch Bar」以及系统音频多设备有线路由，不依赖 Wi-Fi 或云端中继。

## Capabilities and Constraints

- **多设备有线扩展屏**：支持多台平板/手机同时通过 USB AOA 接入，macOS（`CGVirtualDisplay`）与 Windows（Parsec VDD / MttVDD）自动创建并管理独立虚拟扩展屏，支持可视化多屏空间拓扑排布与 60/90/120 Hz 硬件编解码。
- **工作模式热切换**：支持在「扩展副屏」与「键盘与触控板（含 Touch Bar）」模式之间不断开 USB `< 300 ms` 热切换，并支持按需系统音频有线路由。
- **状态清晰可诊断**：明确区分 USB 等待、授权、协商、推流、主动断开与异常状态，提供实时性能浮窗（Rx/Rd FPS、丢帧率、码率、USB RTT、硬解耗时、电量）与连接诊断页。
- **本地隐私边界**：移动端零网络权限，画面、音频与触控数据仅在本地 USB 链路中实时处理，不上传、不落盘。

## Brand Commitments

对外可见应用名称统一为「桌伴副屏（DeskMate）」，视觉体系遵循 Quiet Squircle（Apple Design × Oink 极简双栏融合）与统一 Quiet Glyph 图标源（`shared/icons/svg/`）。
