# Repository Agent Guide

DeskMate 是 macOS / Windows Host 与 HarmonyOS NEXT / Android Client 之间的多设备有线扩展显示与反向触控项目。

## Key Documentation

- 项目总览与使用指南：[README.md](./README.md)（简体中文）· [README.en.md](./README.en.md)（English）
- 工程架构与双端约束：[docs/architecture.md](./docs/architecture.md)
- UI 设计与动效参考规范：[docs/ui-design.md](./docs/ui-design.md)（UI 改动前先按 [skills/ask-emil/SKILL.md](./skills/ask-emil/SKILL.md) 选择技能）
- 线缆协议与 Session API 规范：[docs/protocol.md](./docs/protocol.md)
- 测试与真机排障记录：[docs/verification-notes.md](./docs/verification-notes.md)
- 领域术语表：[GLOSSARY.md](./GLOSSARY.md)
- 架构决策记录：[docs/adr/](./docs/adr/)

## Desktop C++ vs Rust 语言边界

完整决策记录见 [docs/adr/0010-desktop-rust-cpp-boundary.md](./docs/adr/0010-desktop-rust-cpp-boundary.md)：

- **四端共享核心**（`core/`、`apps/common/`，含 Android 离线打包与 HarmonyOS NEXT NDK）→ **C++20**（零外部依赖）。
- **桌面双端共享纯逻辑与高权限守护进程** → **Rust**（零外部 crate 依赖）：
  - `desktop-core/`：C-ABI `staticlib`（窗口回弹规划 `WindowSnapbackPlanner`、多屏拓扑 `DisplayTopology`、触控板物理引擎 `TrackpadEngine`、多指手势路由 `MultiFingerGestureRouter`）。
  - `apps/macos-host/UsbNetHelper-rs/`：macOS root 特权 RNDIS / DHCP / BPF 守护进程（已替代原 C++ `UsbNetHelper/`）。
- **桌面 UI 与系统框架**：macOS 和 Windows 工作台共用 **Rust / GPUI**（`desktop/`）。macOS 系统后端使用 Swift / Objective-C / C++，Windows 系统后端使用 **C++20**。

## Build & Test Commands

- 共享 C++20 核心单元测试：`make test`
- 桌面共享 Rust 核心测试与检查：`cargo test --manifest-path desktop-core/Cargo.toml`、`cargo clippy --manifest-path desktop-core/Cargo.toml -- -D warnings`（`make -C apps/macos-host test`、`run_platform_tests.sh`、Windows CMake MSVC 与 `build-portable.ps1` 的 `x86_64-pc-windows-msvc` 构建均会自动编译并链接 `desktop-core/`）
- 跨平台通用层、Windows 契约与 Android fd 测试：`bash apps/common/tests/run_platform_tests.sh`
- macOS Host 编译与契约/多链路测试：`make -C apps/macos-host test`（同时构建 `desktop-core/` 与 `apps/macos-host/UsbNetHelper-rs/`）
- Android 配件 fd 契约测试：`bash apps/common/tests/run_android_io_test.sh`
- Windows Host 打包（局域网远程构建）：`bash scripts/build-windows-remote.sh [--verify]`

## PR 门禁 CI

每个 PR 与 `main` 推送都会跑 [`.github/workflows/ci.yml`](./.github/workflows/ci.yml)：

- `core-and-contracts`（`ubuntu-latest` + `macos-15`）：`make test`、`desktop-core` `cargo test`、`run_platform_tests.sh`、更新清单自测与两个图标生成器 `--check`
- `macos-host`（`macos-15`）：`make -C apps/macos-host test` 与 `app-test`（含 `desktop-core` 与 `UsbNetHelper-rs` Rust 编译）
- `android-apk`（`ubuntu-latest`）：`package_apk.sh` 离线打包 + `zipalign` / `apksigner` / `aapt2` 校验
- `windows-host`（`windows-latest`）：用原生 MSVC `cl.exe` + Ninja + Rust `x86_64-pc-windows-msvc` 编译 `desktop-core` 与 `apps/windows-host` 并运行 CTest，同时构建正式 GPUI 可执行文件和安装器（`core/src/lifecycle.cpp` 已改用可移植 C++20 的 128 位 limb 算术，不再依赖 `__int128` 编译器扩展）

## Remote Windows Build（Windows 端必须远程编译）

`桌伴副屏.exe` 只能在 Windows 上编译（`build-portable.ps1` 依赖 MSVC、Windows SDK 与 Rust `x86_64-pc-windows-msvc`，macOS 无法交叉产出可用二进制）。仓库所在的 Mac 通过局域网 SSH 使用专用构建机，**无需用户再提供地址或密码**：

| 项 | 值 |
| --- | --- |
| 地址 | `192.168.101.76:22`，用户 `Administrator`，已配置公钥免密 |
| 主机名 / 系统 | `PC-20261122RWRQ` / Windows `10.0.26300`（PowerShell 7.7） |
| 工具链 | `C:\dm\llvm-mingw-20261117-ucrt-x86_64`（仅编译独立的 wdi-bind 驱动助手）；主程序使用 Visual Studio 2022 Build Tools |
| Rust 工具链 | `rustup` + `x86_64-pc-windows-msvc` target（`CARGO_TARGET_DIR` 固定位于 `C:\dm\buildwork\cargo-target`，源码树外） |
| libusb 源码 | `C:\dm\libusb-1.0.30` |
| 解包目录 / 中间产物 | `C:\dm\src`（每次全删重建）/ `C:\dm\buildwork`（**必须在源码树外**） |
| 产物校验脚本 | `apps/windows-host/verify-gpui.ps1` |

一条命令即可完成「打包源码 → 上传 → 远程全量编译 → 取回 exe → 重打 zip → 刷新 sha256」：

```bash
bash scripts/build-windows-remote.sh --verify
```

完整流程、SSH 调用规范（单引号包裹、`cmd /c`、中文乱码判读）、故障恢复与硬约束见 [docs/windows-remote-build.md](./docs/windows-remote-build.md)。改动 `apps/windows-host` 或 `core/` 后若需要 Windows 产物，直接跑上述命令，不要尝试在 macOS 上交叉编译。

## Local Build & Packaging Output Convention（本地打包产物目录规范）

**严禁将任何本地编译或打包产物放在仓库根目录（例如不要在根目录生成 `.apk`、`.zip`、`.dmg`、`.hap` 或 `.exe`）！** 所有本地编译后的最终安装包须统一输出到 `dist/<platform>/` 下（该目录已在 `.gitignore` 中忽略），中间编译缓存留在各端 `build/` 目录：

| 平台 | 最终安装包输出目录 | 产物文件名约定 | 中间构建目录 |
| --- | --- | --- | --- |
| **Windows Host** | `dist/windows/` | `桌伴副屏.exe`、`DeskMate-v<ver>-windows-x64.zip` | `build/` 或 `apps/windows-host/build/` |
| **macOS Host** | `dist/macos/` | `桌伴副屏.app`、`DeskMate-v<ver>-macos-<arch>.dmg`、`DeskMate-v<ver>-macos-<arch>.zip` | `apps/macos-host/build/` |
| **Android Client** | `dist/android/` | `DeskMate-v<ver>-android-debug.apk` / `DeskMate-v<ver>-android.apk` | `apps/android-client/app/build/` |
| **HarmonyOS Client** | `dist/harmonyos/` | `DeskMate-v<ver>-harmonyos-signed.hap` / `DeskMate-v<ver>-harmonyos-unsigned.hap` | `apps/harmonyos-client/entry/build/` |
| **Release 汇总（可选）** | `dist/release/` | `update-manifest.json`、`*.sha256` | — |

说明：
- `make -C apps/macos-host dmg`、`bash apps/android-client/package_apk.sh` 与 `apps/windows-host/build-portable.ps1` 已默认同步输出到上述 `dist/<platform>/` 目录。
- 在 HarmonyOS（DevEco Studio / `hvigorw`）本地构建 `.hap` 后，如需归档交付包，请将产物拷贝至 `dist/harmonyos/`，切勿留在根目录。

## Release Notes 编写规范（发布说明规范）

- **以简体中文为主**：Release 标题、分类与条目统一采用简洁清晰的中文，同一版本内每个分类标题只保留唯一一份。
- **以上一个已发布版本（Tag）为基线，仅写最终净差异**：每个版本只记录相对上一个已发布版本（`git describe --tags --abbrev=0`）的**新增功能**、**性能与体验优化**、**问题修复**与**破坏性变更/迁移说明**。严禁以「上一次提交 / 上一次任务」为基线记录开发过程中的中间迭代——凡是在本版本开发周期内新引入、又在发布前修改、重构、撤回或修复的内容，直接体现为最终形态，**不得**写入「问题修复」或并存前后矛盾的条目。
- **禁止重复安装说明**：严禁在每次 Release 描述中重复粘贴软件安装、WinUSB / Zadig 驱动、Parsec VDD 虚拟屏、macOS 签名/权限或通用排障教程；所有安装注意事项统一维护在 [README.md](./README.md) / [README.en.md](./README.en.md)，Release 正文末尾仅保留一行指引链接即可。
- **维护流程（发版前一次性汇总）**：日常开发改动**不要**更新 [CHANGELOG.md](./CHANGELOG.md)；仅在准备发布新版本前，对照 `<last-tag>..HEAD` 的最终净差异一次性编写对应版本的 [CHANGELOG.md](./CHANGELOG.md) 段落，GitHub Release 正文直接复用该段落。

## Conventions

- **代码改动后及时更新文档**：每次完成功能新增、行为/设置项变更、平台边界调整或重要缺陷修复后，须在同一任务中及时同步更新受影响的文档——包括 [README.md](./README.md) / [README.en.md](./README.en.md) 与 `apps/<platform>/README.md`，若涉及协议或架构变更则一并更新 [docs/protocol.md](./docs/protocol.md) / [docs/architecture.md](./docs/architecture.md)，避免代码与文档长期脱节（[CHANGELOG.md](./CHANGELOG.md) 除外，按上方规范仅在发版前统一汇总）。
- **UI 改动先参考 skills**：任何界面、动效、手势或 UI 组件选型改动，须先阅读 [docs/ui-design.md](./docs/ui-design.md)；至少查阅 [skills/emil-design-eng/SKILL.md](./skills/emil-design-eng/SKILL.md) 的相关章节，并按任务参考对应专项技能。与平台不兼容的库建议不得强行引入。
- 修改 `core/` 线缆结构或控制 opcode 时，须同步检查 `core/tests/` 与 `testdata/golden/`。
- 不要提交 `apps/harmonyos-client/build-profile.json5` 中的个人签名配置（`signingConfigs`）或构建产物（`build/`、`.hvigor/`、`dist/`）。
