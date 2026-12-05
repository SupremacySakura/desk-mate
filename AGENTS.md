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

## Build & Test Commands

- 共享 C++20 核心单元测试：`make test`
- 跨平台通用层、Windows 契约与 Android fd 测试：`bash apps/common/tests/run_platform_tests.sh`
- macOS Host 编译与契约/多链路测试：`make -C apps/macos-host test`
- Android 配件 fd 契约测试：`bash apps/common/tests/run_android_io_test.sh`
- Windows Host 打包（局域网远程构建）：`bash scripts/build-windows-remote.sh [--verify]`

## Remote Windows Build（Windows 端必须远程编译）

`桌伴副屏.exe` 只能在 Windows 上编译（`build-portable.ps1` 依赖 llvm-mingw 的 Windows SDK 头与 UCRT，macOS 无法交叉产出可用二进制）。仓库所在的 Mac 通过局域网 SSH 使用专用构建机，**无需用户再提供地址或密码**：

| 项 | 值 |
| --- | --- |
| 地址 | `192.168.43.4:22`，用户 `Administrator`，已配置公钥免密 |
| 主机名 / 系统 | `PC-20261122RWRQ` / Windows `10.0.26300`（PowerShell 7.7） |
| 工具链 | `C:\dm\llvm-mingw-20261117-ucrt-x86_64`（clang 23.1.6） |
| libusb 源码 | `C:\dm\libusb-1.0.30` |
| 解包目录 / 中间产物 | `C:\dm\src`（每次全删重建）/ `C:\dm\buildwork`（**必须在源码树外**） |
| 产物校验脚本 | `C:\Users\Administrator\verify-win.ps1` |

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

## Agent-Native 工作流路由

本仓库已接入 Agent-Native 文件契约工作流。**每个新需求 / Bug / 重构的第一站是 `00-task-triage`**，不要直接开工写代码。

**唯一事实来源**：[.workflow/config.md](./.workflow/config.md) —— 标准验证命令（Lint / Typecheck / 单测 / 构建）、设计资产与 Design Tokens 路径、文档与 Changelog 规则、产物目录与 `<feature-slug>` 唯一性约定、权限隔离红线、各端模块地图。`04-dev-plan` / `05-execute-plan` / `06-independent-qa` 必须引用其中的命令，**禁止自造验证命令**。

### 车道与 Skill 衔接

| 车道 | 判定特征 | 路线 |
| --- | --- | --- |
| **S（快车道）** | 局部 Bugfix、文案/样式微调、明确单点改动、无技术未知项 | `00-task-triage` → `04-dev-plan`（轻量）→ `05-execute-plan` → `06-independent-qa` |
| **M（标准车道）** | 常规新功能、多文件联动、需对齐交互或边界条件 | `00-task-triage` → `02-requirement-redteam` →（涉 UI 走 `03-ui-prototype`）→ `04-dev-plan` → `05-execute-plan` → `06-independent-qa` |
| **L（全链路）** | 核心架构调整、全新模块、跨平台/第三方 API 强依赖、破坏性变更 | `00-task-triage` → `01-requirement-research` → `02-requirement-redteam` →（涉 UI 走 `03-ui-prototype`）→ `04-dev-plan` → `05-execute-plan` → `06-independent-qa` |

每个阶段在**新会话**中启动，上一阶段的落盘文档即下一阶段的输入契约。

### 产物约定

- 阶段产物统一落 `.workflow/<feature-slug>/`：`00-triage.md`、`01-research.md`、`02-spec.md`、`03-ui-spec.md`、`04-plan.md`、`06-qa-report.md`（`05-execute-plan` 无独立产物，记录体现在 `04-plan.md` 勾选状态与 commit）。
- `feature-slug`：英文 kebab-case、动词开头、≤ 4 个词（如 `fix-usb-reconnect`）。**同一次需求的第 1 期（含红队瘦身后的 MVP）严格沿用同一目录，严禁中途改 slug 或新建目录**（详见 `.workflow/config.md` §6.1）。
- `.workflow/` **已加入 `.gitignore`**（本地保留工作流契约与草稿，不纳入 Git 追踪）。

### 权限隔离红线

- `04-dev-plan` **严格只读**（仅写 `04-plan.md`）；`06-independent-qa` 只写测试与 `06-qa-report.md`，**不修业务实现**；`05-execute-plan` 只改 `04-plan.md` 列出的文件，遇计划外变更或需求歧义**必须挂起等待人类**。
- 构建/打包产物只能落 `dist/<platform>/`，**严禁落仓库根目录**（见上文「Local Build & Packaging Output Convention」）。

### 本仓库特有约束（工作流必须遵守）

- **无统一 Lint / 无自动化 E2E**：门禁是编译期 `-Wall -Wextra -Wpedantic`（core 与平台契约测试带 `-Werror`）；端到端结论只能来自契约测试 + `docs/verification-notes.md` 真机记录 + `probes/` 门禁，`06-qa-report.md` 须显式标注该限制。
- **Windows exe 只能远程编译**（`scripts/build-windows-remote.sh`），禁止在 macOS 交叉编译。
- **UI 改动必读** `docs/ui-design.md` → `skills/ask-emil/SKILL.md` → `skills/emil-design-eng/SKILL.md`；Design Tokens 各端分立（macOS `StudioTheme.swift`、HarmonyOS `resources/{base,dark}/element/color.json`、Windows `studio_ui_internal.hpp`、Android 目前仅 `res/values/colors.xml`），图标唯一源为 `shared/icons/svg/`。
- **CHANGELOG 日常不改**，仅发版前按 `<last-tag>..HEAD` 净差异一次性汇总（见上文「Release Notes 编写规范」）。
