---
title: 桌伴副屏在线文档
description: 桌伴副屏（DeskMate）官方中文文档：快速上手、四端平台指南、功能说明、架构与性能验证。
---

桌伴副屏（DeskMate）支持 USB 有线直连与私有局域网连接，把 HarmonyOS NEXT 与 Android 平板 / 手机变成 macOS 与 Windows 的 **120Hz 独立扩展副屏**：
支持多设备并接、四模式反向触控、数位屏直画与纯数位板模式（含 ExpressKeys）、键鼠台 + Touch Bar 与低延迟系统音频路由。

## 文档地图

| 分类 | 内容 |
| --- | --- |
| **开始使用** | [快速上手](/desk-mate/docs/getting-started/)（四端系统要求、下载选择与三步连接）· [常见问题排查](/desk-mate/docs/guides/troubleshooting/) |
| **平台指南** | [macOS](/desk-mate/docs/guides/macos/) · [Windows](/desk-mate/docs/guides/windows/) · [HarmonyOS NEXT](/desk-mate/docs/guides/harmonyos/) · [Android](/desk-mate/docs/guides/android/) |
| **功能说明** | [显示与多屏拓扑](/desk-mate/docs/features/display-and-topology/) · [反向触控、键鼠台与音频](/desk-mate/docs/features/touch-and-audio/) · [数位屏与数位板](/desk-mate/docs/features/drawing-tablet/) |
| **架构与验证** | [四端架构与线缆协议](/desk-mate/docs/architecture/overview/) · [性能验证与浸泡实测](/desk-mate/docs/architecture/benchmarks/) |
| **参考** | [开源协议与贡献](/desk-mate/docs/reference/license-and-contributing/) |

## 三十秒了解

1. **插线连接** — 用支持数据传输的 USB-C 线把设备接到电脑，并在设备上打开「桌伴副屏」。
2. **允许 USB 配件** — 在系统弹窗中点击允许，AOA 双向 Bulk 通道随即建立。
3. **自动创建虚拟扩展屏** — 桌面端为每台设备创建匹配分辨率与刷新率的独立虚拟显示器，并按空闲方位无重叠排布。

## 关键事实

- **链路**：USB-C AOA 全双工 Bulk；视频分片固定 12 KiB 载荷（低于 HarmonyOS 配件驱动 16 KiB 读缓冲上限）。
- **编解码**：macOS `VideoToolbox` / Windows `Media Foundation` 硬编，HarmonyOS `AVCodec` / Android `MediaCodec` 硬解；HEVC / H.264，60 / 90 / 120 Hz。
- **协议**：`proto_rev = 1`，32 字节显式小端包头；控制 / 输入 / 校时消息优先于视频分片调度。
- **隐私**：支持 USB 有线直连与私有局域网连接。画面、触控、音频及剪贴板数据在已连接设备之间直接传输，无需云端中转。Android 应用内更新按用户设置访问 GitHub Releases 或自选镜像。
- **许可**：PolyForm Noncommercial License 1.0.0 — 个人自用与非商用免费，商用需作者书面授权。

## 仓库

源码与权威文档位于 [SupremacySakura/desk-mate](https://github.com/SupremacySakura/desk-mate)：

- `README.md` / `README.en.md` — 项目总览与使用指南
- `docs/architecture.md` — 工程架构与双端约束
- `docs/protocol.md` — 线缆协议与 Session API 规范
- `docs/ui-design.md` — UI 设计与动效参考规范
- `docs/verification-notes.md` — 测试与真机排障记录
- `docs/adr/` — 架构决策记录

返回 [官网首页](/desk-mate/)。
