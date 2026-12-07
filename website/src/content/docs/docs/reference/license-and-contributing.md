---
title: 开源协议与贡献
description: PolyForm Noncommercial License 1.0.0 条款摘要、源码编译、测试命令与贡献说明。
---

## 开源与使用协议

本项目采用 **[PolyForm Noncommercial License 1.0.0](https://github.com/SupremacySakura/desk-mate/blob/main/LICENSE)**（`Copyright (c) 2026 SupremacySakura`）。

- **个人自用与非商业用途免费**：允许在个人学习、自用及非商业场景下免费使用、研究、修改与非商业分发。
- **商用需提前授权**：任何商业用途（包括但不限于商业软件分发、商业产品集成、SaaS 服务或企业商业经营使用）均须事先获得作者（`SupremacySakura`）的书面授权。如需商业授权，请通过 GitHub Issue 联系作者。

完整条款见仓库 [LICENSE](https://github.com/SupremacySakura/desk-mate/blob/main/LICENSE)。分发时必须随附条款副本或上述链接，并保留以 `Required Notice:` 开头的声明行。

### 图标资产许可

`shared/icons/` 下的 Quiet Glyph 几何为 DeskMate 项目自绘，**不包含华为官方图标路径**。若后续引入第三方图标，必须在 `shared/icons/manifest.json` 中记录来源、许可证与 SHA-256。

## 仓库结构

```text
desk-mate/
├── core/                      # 跨平台 C++20 核心库：线缆协议、Session 状态机、发送调度器与单元测试
├── apps/
│   ├── common/                # 跨端共用适配层（AOA ID、Session 配置、12 KiB 策略、Annex-B）
│   ├── macos-host/            # macOS 主控端
│   ├── windows-host/          # Windows 主控端
│   ├── harmonyos-client/      # HarmonyOS NEXT 客户端
│   └── android-client/        # Android 客户端
├── docs/                      # 架构、协议、UI 设计、验证记录与 ADR
├── shared/icons/              # Quiet Glyph 四端统一图标源
├── testdata/golden/           # 二进制协议 Golden 测试向量
├── probes/                    # Gate 0–4A 硬件验证探针
├── scripts/                   # 远程构建、图标生成与发布清单脚本
└── website/                   # 官方中文宣传站与在线文档门户（Astro + Starlight）
```

## 从源码编译

### 环境要求

| 端 | 要求 |
| --- | --- |
| Mac 端 | macOS 15.0+、Xcode 命令行工具（`xcode-select --install`）、Homebrew 安装 `libusb` |
| Windows 端 | Windows 10 / 11 (x64)、Visual Studio 2022（Desktop C++ & Windows SDK 10.0.22621+）+ CMake 3.20+ + `vcpkg install libusb:x64-windows`；或无 VS 环境直接使用 `apps/windows-host/build-portable.ps1` + `llvm-mingw` + `libusb-1.0.30` |
| Android 设备端 | Android SDK 35 与 NDK 27+（离线脚本不依赖 Gradle / Maven 网络），支持数据传输的 USB-C 数据线 |
| 鸿蒙设备端 | HarmonyOS NEXT（`compatibleSdkVersion 6.1.1(24)` / `targetSdkVersion 26.0.0`）、DevEco Studio、支持数据传输的 USB-C 数据线 |

### macOS Host

```bash
git clone https://github.com/SupremacySakura/desk-mate.git
cd desk-mate

brew install libusb
cd apps/macos-host
make app        # 或 `make dmg` 打出内置 libusb 的离线 .dmg
open build/桌伴副屏.app
```

`Makefile` 会自动通过 `brew --prefix libusb` 探测路径，兼容 Apple Silicon（`/opt/homebrew`）与 Intel（`/usr/local`），必要时可用 `LIBUSB_PREFIX=...` 或 `ARCH=x86_64` 手动覆盖。

### Windows Host

```powershell
# 方式 1：Visual Studio 2022 + CMake + vcpkg
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake `
  -DDESKMATE_BUILD_WINDOWS_HOST=ON
cmake --build build --config Release

# 方式 2：无 VS / CMake，用便携 llvm-mingw + libusb 源码直接产出单文件 exe
powershell -ExecutionPolicy Bypass -File apps/windows-host/build-portable.ps1 `
  -ToolchainDir C:\dm\llvm-mingw-20261117-ucrt-x86_64 `
  -LibusbSource C:\dm\libusb-1.0.30 `
  -OutputDir    C:\dm\build
```

Windows 产物无法在 macOS 上交叉编译。本仓库固定使用一台局域网 Windows 构建机远程编译：

```bash
bash scripts/build-windows-remote.sh --verify
```

### Android 客户端

```bash
# 离线编译并签名生成 app/build/outputs/apk/debug/app-debug.apk
ANDROID_HOME=~/Library/Android/sdk NDK=~/Library/Android/sdk/ndk/27.2.12479018 \
  bash apps/android-client/package_apk.sh
adb install -r apps/android-client/app/build/outputs/apk/debug/app-debug.apk
```

### HarmonyOS NEXT 客户端

1. 使用 DevEco Studio 打开 `apps/harmonyos-client`。
2. 用 USB 数据线连接鸿蒙平板或手机（确保设备已开启开发者模式 / USB 调试）。
3. 在 DevEco Studio 中配置个人调试签名（**File → Project Structure → Signing Configs**）。
   > 请勿将个人的 `signingConfigs` 提交进 `apps/harmonyos-client/build-profile.json5`。
4. 点击 **Run (`entry`)** 安装到设备。

### 本地打包产物目录约定

所有本地编译打包后的最终安装包统一存放在 `dist/<platform>/` 下（切勿放在仓库根目录），中间编译缓存留在各端 `build/` 目录：

| 平台 | 最终交付目录 | 典型产物 | 中间构建目录 |
| --- | --- | --- | --- |
| Windows Host | `dist/windows/` | `桌伴副屏.exe`、`DeskMate-v*-windows-x64.zip` | `build/` 或 `apps/windows-host/build/` |
| macOS Host | `dist/macos/` | `DeskMate-v*-macos-*.dmg` / `.zip` | `apps/macos-host/build/` |
| Android Client | `dist/android/` | `DeskMate-v*-android-debug.apk` | `apps/android-client/app/build/` |
| HarmonyOS Client | `dist/harmonyos/` | `DeskMate-v*-harmonyos-*.hap` | `apps/harmonyos-client/entry/build/` |

## 测试命令

```bash
# 1. 共享 C++20 核心测试（协议编解码、Session 状态机、调度器）
make test

# 2. 跨平台通用层、Windows 契约测试与 Android fd I/O 测试
bash apps/common/tests/run_platform_tests.sh

# 3. macOS Host 打包契约与多设备 USB 桥接单元测试
make -C apps/macos-host test

# 4. Android 配件 fd 契约测试
bash apps/common/tests/run_android_io_test.sh

# 5. 更新清单加密自测
python3 scripts/release-manifest.py self-test
```

### 图标生成与一致性检查

修改 `shared/icons/svg/` 或 `manifest.json` 后：

```sh
python3 scripts/generate-windows-glyphs.py
python3 scripts/generate-harmonyos-glyphs.py
python3 scripts/generate-android-icons.py

# 只读一致性检查
python3 scripts/generate-windows-glyphs.py --check
python3 scripts/generate-harmonyos-glyphs.py --check
python3 scripts/generate-android-icons.py --check
```

随后按影响范围运行对应端验证，并更新 `shared/icons/preview.png` / `preview-dark.png` 两张静态快照。生成文件不要手改。

## PR 门禁 CI

每个 PR 与 `main` 推送都会跑 [`.github/workflows/ci.yml`](https://github.com/SupremacySakura/desk-mate/blob/main/.github/workflows/ci.yml)：

- `core-and-contracts`（`ubuntu-latest` + `macos-15`）：`make test`、`run_platform_tests.sh`、更新清单自测与三个图标生成器 `--check`
- `macos-host`（`macos-15`）：`make -C apps/macos-host test` 与 `app`
- `android-apk`（`ubuntu-latest`）：`package_apk.sh` 离线打包 + `zipalign` / `apksigner` / `aapt2` 校验
- `windows-host`（`windows-latest`）：原生 MSVC `cl.exe` + Ninja 编译 `apps/windows-host` 并运行 CTest（`core/src/lifecycle.cpp` 已改用可移植 C++20 的 128 位 limb 算术，不再依赖 `__int128` 编译器扩展）

站点本身由 [`.github/workflows/pages.yml`](https://github.com/SupremacySakura/desk-mate/blob/main/.github/workflows/pages.yml) 构建并部署到 GitHub Pages；`pull_request` 只跑构建校验，不发布。

### 站点本地预览与构建

```bash
cd website
npm ci
npm run dev            # 本地预览（predev 只同步品牌与图标资产）
npm run build          # 离线确定性构建（prebuild 只同步品牌与图标资产）
```

`npm run build` 不会联网刷新版本数据，下载区会沿用仓库内已提交的 `src/data/release-fallback.json` / `release.json`。如需在本地预览或构建前刷新 GitHub Release 元数据（`update-manifest.json`、安装包体积与 SHA-256），请先执行 `npm run sync:release`（best-effort，失败时自动回退到已提交快照），或直接用 `npm run build:release` 一步完成「同步 + 构建」。

## 贡献约定

- 修改 `core/` 线缆结构或控制 opcode 时，须同步检查 `core/tests/` 与 `testdata/golden/`。
- 代码改动后及时更新文档：`README.md` / `README.en.md` 与 `apps/<platform>/README.md`；涉及协议或架构变更时一并更新 `docs/protocol.md` / `docs/architecture.md`。
- `CHANGELOG.md` 仅在准备发布新版本前，对照 `<last-tag>..HEAD` 的最终净差异一次性编写；日常开发改动不要更新。
- UI 改动前先阅读 [docs/ui-design.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/ui-design.md) 与 `skills/emil-design-eng/SKILL.md`；**禁止用 emoji 或 Unicode 符号充当 UI 图标**，统一使用 Quiet Glyph。
- 不要提交 `apps/harmonyos-client/build-profile.json5` 中的个人签名配置（`signingConfigs`）或构建产物（`build/`、`.hvigor/`、`dist/`）。

欢迎提交 Issue 与 Pull Request，一起完善 macOS / Windows / HarmonyOS / Android 全平台有线副屏体验。
