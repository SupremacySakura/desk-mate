---
title: 开源协议与贡献
description: DeskMate 许可、当前源码构建、测试、CI 与文档贡献约定。
---

## 开源与使用协议

本项目采用 **[PolyForm Noncommercial License 1.0.0](https://github.com/SupremacySakura/desk-mate/blob/main/LICENSE)**（`Copyright (c) 2026 SupremacySakura`）。

- 允许个人学习、自用及非商业场景下使用、研究、修改与非商业分发。
- 商业用途须事先获得作者书面授权；完整条款以 `LICENSE` 为准。
- 分发时保留许可与 `Required Notice:` 声明。

`shared/icons/` 下 Quiet Glyph 几何为项目自绘。引入第三方图标时，必须在 `shared/icons/manifest.json` 记录来源、许可证与 SHA-256。

## 当前仓库结构

```text
desk-mate/
├── rust/crates/              # 四端共享协议、传输、移动运行时与 FFI
├── desktop/                  # GPUI 桌面应用
├── desktop-core/             # 桌面共享纯逻辑 Rust staticlib
├── apps/
│   ├── macos-host/           # macOS 系统后端与 UsbNetHelper-rs
│   ├── windows-host/         # Windows C++20 系统后端
│   ├── harmonyos-client/     # ArkTS UI 与 napi_init.cpp 薄桥
│   └── android-client/       # Java UI 与纯 Rust JNI 客户端包装
├── tests/cpp/                # 链接 Rust 静态库的 C ABI / facade 契约测试
├── docs/                     # 当前架构、协议、设计、验证与 ADR
├── testdata/golden/          # 协议 Golden 测试向量
├── scripts/                  # 构建、发布与资源生成脚本
└── website/                  # Astro + Starlight 官网与文档
```


## 构建环境

| 端 | 要求 |
| --- | --- |
| macOS Host | macOS 15+、Xcode 工具链、Rust stable、libusb |
| Windows Host | Windows 10/11 x64、Visual Studio 2022 Build Tools、Windows SDK、CMake、Ninja、Rust MSVC target、libusb 源码 |
| Android | JDK 17、Android SDK 35、NDK 27+、Rust Android targets |
| HarmonyOS NEXT | DevEco Studio、对应 HarmonyOS SDK、Rust OHOS target；普通用户直接安装应用市场版本即可 |

### macOS

```bash
brew install libusb
make -C apps/macos-host app
# 或生成 dist/macos/ 下的 DMG / ZIP
make -C apps/macos-host dmg
```

### Windows

Windows 可执行文件不能由 macOS 交叉产出。仓库已配置局域网 Windows 构建机：

```bash
bash scripts/build-windows-remote.sh --verify
```

主程序使用 MSVC；llvm-mingw 仅用于独立驱动助手。构建环境细节见 `docs/windows-remote-build.md`。

### Android

```bash
ANDROID_HOME=~/Library/Android/sdk NDK=~/Library/Android/sdk/ndk/27.2.12479018 \
  bash apps/android-client/package_apk.sh
```

脚本交叉编译 Rust `.so`，执行 `aapt2`、`javac`、`d8`、`zipalign -P 16` 与 `apksigner`，最终包输出到 `dist/android/`。

### HarmonyOS NEXT

使用 DevEco Studio 打开 `apps/harmonyos-client`，配置本地签名后运行 `entry`。也可以执行 `hvigorw assembleHap` 生成 unsigned HAP。不要提交个人 `signingConfigs`。

## 测试命令

```bash
# Rust workspace + C ABI / facade / Session / LAN 测试
make test
make test-lint

# 桌面共享纯逻辑
cargo test --manifest-path desktop-core/Cargo.toml
cargo clippy --manifest-path desktop-core/Cargo.toml --all-targets -- -D warnings

# Android 纯 Java 逻辑
bash apps/android-client/tests/run_java_tests.sh

# macOS Host
make -C apps/macos-host test
make -C apps/macos-host app-test

# HarmonyOS ArkTS 契约测试：逐个运行 apps/harmonyos-client/tests/run_*.py
```

协议或控制 opcode 改动须同步检查 Rust 协议测试、`tests/cpp/` 与 `testdata/golden/`。

## CI 门禁

- `core-and-contracts`：Rust workspace、C ABI/facade、desktop-core、Android Java、发布清单与资源生成器检查。
- `rust-core-and-mobile`：fmt、clippy、test，以及 HarmonyOS / Android 交叉 `cargo check`。
- `macos-host`：macOS 双架构 check、Host 测试与 Windows libusb 分支语法检查。
- `android-apk`：Java 测试、离线 APK 打包与签名/对齐校验。
- `windows-host`：Windows MSVC 构建、CTest、GPUI 可执行文件与安装器。

## 文档与网站

- 行为或设置变化须同步更新 `README.md`、`README.en.md` 与相关平台 README；协议/架构变化同步更新 `docs/protocol.md` / `docs/architecture.md`。
- `CHANGELOG.md` 仅在发版前按上一 Tag 到 HEAD 的最终净差异维护。
- 架构变更记录决策与现行约束。真机结论附版本、适用设备组合和采样条件。
- UI 改动先阅读 `docs/ui-design.md` 与项目指定技能规范。

```bash
cd website
npm ci
npm run dev
npm run build
```

`npm run build` 使用已提交的 Release 快照；需要刷新 GitHub Release 元数据时先运行 `npm run sync:release`，或使用 `npm run build:release`。
