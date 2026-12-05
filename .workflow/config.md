# DeskMate 工作流契约配置

> 本文件由 `00-工作流初始化` 生成，是 `00`–`07` 各阶段 Skill 的**仓库级事实来源**。
> **只记录从真实文件读取到的命令与路径，禁止臆测**；工具链或目录结构发生大改时重新运行 `00-工作流初始化` 刷新。
>
> 初始化日期：2026-12-05 · 默认分支：`main` · 基线 tag：`v1.14.0` · `.workflow/` 纳入 Git 追踪（人类已确认）

---

## 1. 仓库概况

| 项 | 事实 |
| --- | --- |
| 项目 | DeskMate：macOS / Windows Host ⇄ HarmonyOS NEXT / Android Client 的有线扩展显示与反向触控 |
| 语言 | C++20（`core/`、`apps/common`）、Swift + Objective-C（macOS Host）、C++ / Direct2D（Windows Host）、ArkTS + N-API（HarmonyOS Client）、Java + NDK（Android Client） |
| 包管理 | 无 npm / pnpm；Android 用 Gradle（`apps/android-client`），HarmonyOS 用 ohpm / hvigor（`apps/harmonyos-client`） |
| 版本号来源 | `apps/macos-host/Makefile` 的 `VERSION`、`apps/android-client/app/build.gradle.kts` 的 `versionName`、`apps/windows-host/include/deskmate/windows/updater.hpp` 的 `kWindowsHostVersion`（当前均为 `1.14.0`） |
| 统一 Lint 命令 | **无**（详见 §2.1） |
| 自动化 E2E | **无**（详见 §2.5） |

---

## 2. 标准验证命令清单

`04-研发计划` 与 `05-按计划执行` 必须从下表引用命令，不得自造。

### 2.1 Lint

仓库**没有**统一的 lint 命令，也无 `.clang-format` / `.editorconfig` / SwiftLint / ESLint 配置。实际门禁是编译期告警：

| 范围 | 生效告警选项 | 来源 |
| --- | --- | --- |
| `core/` + 根测试 | `-std=c++20 -Wall -Wextra -Wpedantic -Werror` | 根 `Makefile` 的 `CXXFLAGS` |
| `apps/common` + 平台契约测试 | `-std=c++20 -Wall -Wextra -Wpedantic -Werror -O1 -g` | `apps/common/tests/run_platform_tests.sh` |
| `apps/macos-host` | `-std=c++20 -Wall -Wextra -Wpedantic -Wno-deprecated-enum-enum-conversion`（**无 `-Werror`**） | `apps/macos-host/Makefile` 的 `CORE_FLAGS` |
| `apps/android-client` native | `-std=c++20 -Wall -Wextra`（**无 `-Werror`**） | `apps/android-client/app/build.gradle.kts` 的 `cppFlags` |
| `apps/harmonyos-client` native | `-std=c++20 -Wall -Wextra`（**无 `-Werror`**） | `apps/harmonyos-client/entry/build-profile.json5` |

唯一静态检查配置：`apps/harmonyos-client/.clang-tidy`（HarmonyOS N-API 专项 checks；仓库内无调用脚本，需在 DevEco 或手动 `clang-tidy` 运行）。

### 2.2 Typecheck

无独立 typecheck 命令——**编译即类型检查**。ArkTS 类型检查发生在 hvigor 构建内（见 §2.4）。

### 2.3 单元测试 / 契约测试

| 命令 | 覆盖范围 | 备注 |
| --- | --- | --- |
| `make test` | `core/` 协议（`protocol_tests`）、会话（`session_tests`）、调度恢复（`scheduling_tests`）；含 `testdata/golden/` 逐字节校验 | 产物在 `build/`；`make clean` 会清空 |
| `bash apps/common/tests/run_platform_tests.sh` | `apps/common` 通用层、wire-compat、update crypto、AOA session、`apps/windows-host` 契约测试与 host smoke 编译 | **内部已调用** `run_android_io_test.sh`，无需重复单独跑；产物在 `build/platform-tests/` |
| `bash apps/common/tests/run_android_io_test.sh` | Android 配件 fd 契约（`accessory_io_test.cpp`） | 单独调试时使用；已被上一条覆盖 |
| `make -C apps/macos-host test` | macOS `.app` 契约校验（`tests/contract.sh`）、`usb_byte_io_test`、`trackpad_keyboard_test`、`hold_to_quit_test` | 需先成功 `app` 构建；依赖 `xcrun` 与 libusb（`LIBUSB_PREFIX` 可覆盖） |

### 2.4 构建 / 打包

| 平台 | 命令 | 产物 |
| --- | --- | --- |
| macOS Host | `make -C apps/macos-host app`（仅构建）/ `make -C apps/macos-host dmg`（打包） | `apps/macos-host/build/` → 同步到 `dist/macos/` |
| Android Client | `bash apps/android-client/package_apk.sh`（离线，仅需 SDK + NDK）/ `bash apps/android-client/build.sh`（需 `gradlew` + 网络） | `apps/android-client/app/build/` → 归档到 `dist/android/` |
| Windows Host | `bash scripts/build-windows-remote.sh [--verify]` | **必须走局域网远程构建机**（`192.168.43.4`，公钥免密）；产物 `dist/windows/`。**禁止在 macOS 交叉编译** |
| HarmonyOS Client | DevEco Studio / `hvigorw`（仓库内无 wrapper，需 DevEco 环境） | `apps/harmonyos-client/entry/build/` → 归档到 `dist/harmonyos/` |

### 2.5 E2E / 真机验证

**仓库无自动化 E2E 套件。** `06-独立验收` 的端到端结论只能来自：

- 契约测试（§2.3）+ 构建产物检查；
- 真机联调记录：[docs/verification-notes.md](../docs/verification-notes.md)；
- 门禁探针：`probes/gate0`、`probes/gate1`、`probes/gate2a`、`probes/gate3`（Gate 1 / 4A 仍为 `NOT EVALUATED`）。

> 已知缺口：新增功能若需要 E2E 回归，当前只能补契约/单元测试 + 真机手测，`06-qa-report.md` 须显式标注该限制。

### 2.6 按改动范围选择验证命令

| 改动范围 | 必跑命令 |
| --- | --- |
| `core/`（含线缆结构 / opcode） | `make test` + `bash apps/common/tests/run_platform_tests.sh`；**并同步检查** `core/tests/` 与 `testdata/golden/` |
| `apps/common/` | `bash apps/common/tests/run_platform_tests.sh` |
| `apps/macos-host/` | `make -C apps/macos-host test` |
| `apps/windows-host/` | `bash apps/common/tests/run_platform_tests.sh`；需要 exe 时再 `bash scripts/build-windows-remote.sh --verify` |
| `apps/android-client/app/src/main/cpp/` | `bash apps/common/tests/run_android_io_test.sh`（或整条 `run_platform_tests.sh`） |
| `apps/android-client` Java / 资源 | `bash apps/android-client/package_apk.sh`（或 `build.sh`） |
| `apps/harmonyos-client/` | DevEco / `hvigorw` 构建 + 真机验证（无本地自动化命令） |
| `shared/icons/` | 同步 `manifest.json` + `preview.html` + `docs/ui-design.md` 语义边界；四端各自构建验证 |

---

## 3. 模块地图（供 `00-任务分流` 定级参考）

| 路径 | 职责 | 风险提示 |
| --- | --- | --- |
| `core/` | 协议编解码、流式重组、会话状态机、优先级调度、GOP/IDR 恢复；纯 C++20 零第三方依赖 | 核心契约；改线缆结构或控制 opcode 必须同步 `core/tests/` 与 `testdata/golden/` |
| `apps/common/` | 跨平台通用层：AOA、Annex-B、输入帧、session profile、update manifest / crypto | 被 Windows / Android / 契约测试共同依赖 |
| `apps/macos-host/` | SwiftUI Studio UI、ScreenCaptureKit + VideoToolbox、四模式触控注入、`Bridge*.cpp`（libusb 多链路） | 依赖私有 API（`CGVirtualDisplay`）与 TCC 权限；需 macOS 15.0+ |
| `apps/windows-host/` | Direct2D Studio UI、DXGI + MFT 编码、libusb 异步传输、SendInput 触控引擎 | 只能远程编译；契约测试可在 macOS 跑 |
| `apps/harmonyos-client/` | ArkTS 自适应 UI、N-API `FdByteIo`、AVCodec 硬解、XComponent 多点触控 | 无本地自动化测试；`build-profile.json5` 的 `signingConfigs` 禁止提交 |
| `apps/android-client/` | Java 原生视图 + NDK（`accessory_io`、`video_decoder`、`client_engine`） | Gradle 需网络；离线走 `package_apk.sh` |
| `shared/icons/` | Quiet Glyph 四端统一图标源（`svg/*.svg` 唯一源） | 禁止用 emoji / Unicode 符号充当 UI 图标 |
| `testdata/golden/` | 跨端 golden vectors | 与 `core/tests/protocol_tests.cpp` 绑定 |
| `probes/` | Gate 0–4A 硬件门禁探针与记录 | 结论口径独立于产品端 |
| `scripts/` | Windows 远程构建、macOS 发布资产、图标生成、release manifest | 改脚本需同步 `docs/windows-remote-build.md` |

---

## 4. 设计资产路径（供 `03-交互原型` 复用）

### 4.1 规范入口

1. [docs/ui-design.md](../docs/ui-design.md) —— 必读，含技能选择表与项目约束；
2. [skills/ask-emil/SKILL.md](../skills/ask-emil/SKILL.md) —— 按任务挑选技能；
3. [skills/emil-design-eng/SKILL.md](../skills/emil-design-eng/SKILL.md) —— 设计质量基线；
4. 按 `docs/ui-design.md` 的技能表查阅专项技能（`animate`、`gestures`、`apple-design`、`write-swift`、`break-ui` 等）。

### 4.2 组件库

**无第三方 UI 组件库**，四端均为平台原生自绘。可复用组件：

| 平台 | 组件位置 |
| --- | --- |
| HarmonyOS | `apps/harmonyos-client/entry/src/main/ets/components/`（`StudioGlyph`、`TouchBarFluidSlider`、`TouchBarPanel`、`DisplayHudOverlay`、`WiredLinkSchematic`、`SettingsCategoryIcon` 等）、`ets/deskmate/`（`Motion`、`DeviceLayout`、`KeyboardLayout`） |
| macOS | `apps/macos-host/Sources/`（`StudioTheme`、`StudioGlyph`、`HostWindow*`、`MenuBarPopover`、`TouchBarCoordinator`） |
| Windows | `apps/windows-host/src/studio_ui_*.cpp`（`studio_ui_primitives`、`studio_ui_glyph*`、`studio_ui_overview` / `devices` / `settings` / `popover`） |
| Android | `apps/android-client/app/src/main/java/dev/deskmate/client/`（`UiIcons`、`StudioDrawables`、`SettingsCategoryIconView`、`WiredLinkSchematicView`、`DisplayHudController`） |

### 4.3 Design Tokens（各端分立，**无统一 JSON**）

| 平台 | Token 落点 | 说明 |
| --- | --- | --- |
| macOS | `apps/macos-host/Sources/StudioTheme.swift` | `StudioPalette` 浅/深自适应色 + `cornerRadius 10 / tileRadius 14 / cardRadius 18 / stageRadius 20` |
| HarmonyOS | `apps/harmonyos-client/entry/src/main/resources/base/element/color.json`、`.../dark/element/color.json` | `dm_canvas` / `dm_surface` / `dm_ink*` / `dm_accent*` 等语义色，浅深成对 |
| Windows | `apps/windows-host/src/studio_ui_internal.hpp` + `apps/windows-host/src/studio_ui_primitives.cpp` | `rgb(hex, alpha)` 画刷工厂与 Direct2D 图元 |
| Android | `apps/android-client/app/src/main/res/values/colors.xml` | **仅含启动图标色**；UI 色值散落在 Java 视图类中，尚无集中 Token 文件（新增设计须对齐 `docs/ui-design.md` 的色阶口径） |

视觉语言：Quiet Squircle / Alabaster Studio；主色 `#2E7BFF`（浅）/ `#3D82FF`（深）；同心圆角 `10 / 14 / 18 / 20`；禁止过度装饰与花哨语义色。

### 4.4 图标

- 唯一设计源：`shared/icons/svg/*.svg`（24px 画布、20px live area、1.5px 圆头描边、`currentColor`）；
- 语义与 RTL 映射：`shared/icons/manifest.json`；预览：`shared/icons/preview.html`、`preview.png`、`preview-dark.png`；
- 新增/修改图标必须同步 `manifest.json`、预览页与 `docs/ui-design.md` 语义边界。

---

## 5. 文档与 Changelog 规则

### 5.1 文档清单

| 文档 | 何时更新 |
| --- | --- |
| `README.md` / `README.en.md` | 功能新增、行为/设置项变更、平台边界调整、重要缺陷修复 |
| `apps/<platform>/README.md` | 对应平台的行为或构建方式变化 |
| `docs/protocol.md` | 线缆格式、控制 opcode、Session API 变更 |
| `docs/architecture.md` | 架构、双端实现设计、平台 API 约束变更 |
| `docs/ui-design.md` | 设计语言、技能路由、图标语义边界变更 |
| `docs/verification-notes.md` | 新增契约测试、真机排障结论、门禁状态变化 |
| `docs/adr/` | 新的架构决策（ADR 编号递增） |
| `GLOSSARY.md` | 新增/变更领域术语 |

### 5.2 Changelog 与 Release Notes

- **日常开发禁止修改 `CHANGELOG.md`**；仅在发版前对照 `git describe --tags --abbrev=0`..`HEAD` 的**最终净差异**一次性编写该版本段落。
- Release Notes 以简体中文为主，同一版本内每个分类标题只保留一份；分类口径见 `.github/release.yml`（新增功能 / 性能与体验优化 / 问题修复 / 文档与规范 / 其他变更）。
- 严禁以「上一次提交 / 上一次任务」为基线；开发周期内新增又在发布前改掉的内容只体现为最终形态。
- **禁止重复安装说明**（WinUSB / Zadig、Parsec VDD、macOS 签名与权限、通用排障）；统一维护在 `README.md` / `README.en.md`，Release 正文末尾仅留一行指引链接。

---

## 6. 产物目录约定

### 6.1 工作流产物

所有阶段产物落 `.workflow/<feature-slug>/`：

| 文件 | 产出阶段 | 内容 |
| --- | --- | --- |
| `00-triage.md` | `00-任务分流` | 需求摘要、S/M/L 定级与依据、是否涉及 UI、执行路线、下一阶段启动指令 |
| `01-research.md` | `01-需求调研` | 竞品/平台/API 调研、PoC 结论、Go/No-Go 待决项 |
| `02-spec.md` | `02-需求红队` | 冻结范围、Non-Goals、异常流、`AC-1…AC-n` 可测试验收清单 |
| `03-ui-spec.md` | `03-交互原型` | 原型运行入口与预览路径、视觉/动效走查报告、边界状态覆盖 |
| `04-plan.md` | `04-研发计划` | 原子任务 DAG（`- [ ]` checklist）、精确文件路径、接口契约、非修改护栏、**每步验证命令**、到 `AC-*` 的映射 |
| — | `05-按计划执行` | **无独立产物**；执行记录体现为 `04-plan.md` 勾选状态与细粒度 commit |
| `06-qa-report.md` | `06-独立验收` | `AC-*` 逐条通过/遗漏/偏离、安全与性能审查、补测清单 |
| `07-release.md` | `07-发布复盘` | 净变更 Release Notes 草稿、宣发草稿、规则/Skill 反哺提案 |

`feature-slug` 规范：**英文 kebab-case，动词开头，≤ 4 个词**（如 `fix-usb-reconnect`、`add-hotkey-settings`、`refactor-session-recovery`）。由 `00-任务分流` 生成并经人类确认。

### 6.2 构建产物（红线）

- 最终安装包统一落 `dist/<platform>/`（`dist/windows`、`dist/macos`、`dist/android`、`dist/harmonyos`、可选 `dist/release`）；**严禁出现在仓库根目录**。
- 中间缓存留在各端 `build/`（根 `build/`、`apps/macos-host/build/`、`apps/android-client/app/build/`、`apps/harmonyos-client/entry/build/`）。
- 禁止提交：`apps/harmonyos-client/build-profile.json5` 的 `signingConfigs`、任何 `build/`、`.hvigor/`、`dist/`、私钥与证书（`*.key` / `*.p12` / `*.csr` / `*.cer` / `*.p7b`）。

---

## 7. 权限隔离红线

| 阶段 | 允许写入 | 禁止 |
| --- | --- | --- |
| `00-任务分流` | `.workflow/<slug>/00-triage.md` | 写业务代码、提前做详细技术方案 |
| `01-需求调研` | `.workflow/<slug>/01-research.md`（必要时临时 Spike 分支 PoC） | 改主干业务代码、依赖版本、CI 配置 |
| `02-需求红队` | `.workflow/<slug>/02-spec.md` | 写实现代码 |
| `03-交互原型` | 原型代码 + `.workflow/<slug>/03-ui-spec.md` | 绕过 Design Tokens / 组件库硬编码样式、接入真实后端逻辑 |
| `04-研发计划` | `.workflow/<slug>/04-plan.md`（**严格只读其余一切**） | 任何代码改动 |
| `05-按计划执行` | `04-plan.md` 列出的文件与范围 + 细粒度 commit | 计划外变更（必须挂起等待人类）、自造验证命令 |
| `06-独立验收` | 测试文件 + `.workflow/<slug>/06-qa-report.md` | 修业务实现代码 |
| `07-发布复盘` | `CHANGELOG.md` 草稿、Release Notes、宣发草稿、规则/Skill 提案 | 未确认前执行 `git push --tags`、发版上传、对外推送 |

全局红线：

- 产物不得落仓库根目录（见 §6.2）；
- Windows exe 只能远程编译，禁止在 macOS 交叉编译；
- 禁止提交签名配置、构建产物与密钥材料；
- 禁止为套用技能而引入与平台不兼容的库（Web-only API、Expo、React Native、Sonner 等）。

---

## 8. Git 约定

| 项 | 事实 / 约定 |
| --- | --- |
| 默认分支 | `main` |
| Tag 规范 | `v<major>.<minor>.<patch>`（最新 `v1.14.0`） |
| 发版基线 | `git describe --tags --abbrev=0` |
| CI | `.github/workflows/release-macos.yml`（tag `v*` 触发；先跑 `make test`、`run_platform_tests.sh`、`make -C apps/macos-host test`，再打 DMG/ZIP 并上传 Release 资产）；`.github/release.yml` 定义 Release 分类 |
| 分支命名 | 仓库内无分支命名规范文件；`05-按计划执行` 建议在独立功能分支做细粒度 commit，不直接向 `main` 提交（Codex 环境默认前缀 `codex/` 属工具约定，非仓库规定） |

---

## 9. 维护

- 工具链、验证命令、目录结构或设计资产路径发生大改时，重新运行 `00-工作流初始化` 刷新本文件。
- 每次新增/变更验证命令，必须同步更新 §2 与 §2.6，避免 `04`–`06` 引用过期命令。
- 本文件与 `AGENTS.md` 的「Agent-Native 工作流路由」章节保持一致；冲突时以 `AGENTS.md` 的项目级规范优先。
