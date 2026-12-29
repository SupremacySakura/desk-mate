# 问题清单与登记规范

本文件登记 Phase 1（审计对象：`v2.5.2` / `3d84d6f`，原锚点 `v2.5.1` / `7e21a86`）及后续维护阶段查证的问题、复现结果与处理状态。完整分批证据见 [Phase 1 体检归档](audits/phase1-v2.5.2.md)。历史 Issue 的关闭不证明当前版本无残余缺口，未测项不得记为通过。

## 分级与证据

| 级别 | 用户影响 | 处理 |
|---|---|---|
| P0 | 崩溃、死锁、持续资源泄漏、核心连接不可用、系统状态无法恢复 | 立即报告，阻止相关发布，独立修复 |
| P1 | 偶发黑屏、恢复失败、严重卡顿、输入错误等明显影响 | 本轮优先处理 |
| P2 | 有替代路径但效率或体验明显受损 | 按收益批量处理 |
| P3 | 低影响文案、视觉或工程整洁度 | 有余力处理 |

证据分为已复现、高可信风险、待验证、优化建议。状态为待调查、待修复、待验证、已关闭、暂缓或已接受风险。高可信代码风险需验证，轻微视觉问题不因发现容易而抢占核心工作。

## 新发现记录

每条包含编号、标题、平台与版本、级别、证据状态、代码位置或复现步骤、实际与预期影响、根因、修改范围、验证结果、回归保护、关联提交和剩余风险。暂时只登记标题和证据也可以，修复前必须补齐范围与验收。

| 编号 | 标题 | 级别 / 证据 | 范围 | 下一步 | 状态 |
|---|---|---|---|---|---|
| B4-01 | `pause_encoder_and_discard_pending()` 丢弃 2s 超时返回值导致 `cleanup_resources()` 与 `encoder_thread_` 并发销毁 UAF | **P0** / 高可信风险 | `apps/windows-host/src/capture_encoder.cpp:1515-1605` | 已在 `fix/phase2-wave2a-core-stability` 修复（超时中止降级、加回归单测、MSVC 全编 + `--verify` 通过）；待双显卡真机复测 | 待验证 |
| B1-01 | 过期退出 USB/LAN worker 在 `is_*_current()` 守卫外清空新会话瞬态状态 | **P1** / 已复现→已修 | `rust/crates/deskmate-mobile-engine/src/runtime.rs` | 已引入 `state_lock` 串行代际切换与退出提交、阻塞 `close_mic` 后重验代际，并修复超时停止同步阻塞麦锁的死锁（含 LAN/USB 交错回归单测，`make test` 通过） | 已关闭 |
| B1-02 | 原生麦克风回调缺失代际令牌与 `running` 检查，`stop_native_mic` 后迟到回调仍写环缓冲 | **P1** / 已复现→已修 | `rust/crates/deskmate-mobile-engine/src/runtime.rs` | 已加 `callback_token` + `running` 守卫，并在 `capturer` 锁内校验 `callback_token` 串行提交启停状态，补 10 轮并发启停单测（`make test` 通过） | 已关闭 |
| B1-03 | `restore_previous_stream()` 忽略旧解码器重开失败导致 `Streaming` 下永久黑屏 | **P1** / 高可信风险 | `rust/crates/deskmate-mobile-engine/src/engine.rs:222-228,290-298` | 已保留 `active_stream` 并置 `reopen_pending` 触发恢复，补回滚失败重开单测（`make test` 通过） | 已关闭 |
| B1-04 | 4 处核心队列无界增长（`received_frames`/`commands`/`priority`/`outbound`） | **P1** / 已复现→已修 | `deskmate-protocol`、`deskmate-mobile-engine` | 已为 `CommandQueue` 建立严格 512 硬上限、O(1) `droppable_slots`、最新态命令合并、多指 `FRAME_COMMIT` 暂存原子入队（覆盖鸿蒙逐条 `send_input` 入口）与极端过载输入重同步；`received_frames` 溢出保持 GOP 完整或触发恢复门禁+`RequestIdr`（含 2,000 Key 洪泛与端到端回归单测，`make test` 通过） | 已关闭 |
| B2-01 | `dm_ohos_runtime_destroy` 对 `NULL` 句柄仍执行 `Box::from_raw`（UB/崩溃） | **P1** / 高可信风险 | `rust/crates/deskmate-ohos-ffi/src/runtime_bridge.rs:118-127` | 已加 `handle.is_null()` 早返并补空句柄单测（`make test` 通过） | 已关闭 |
| B2-02 | `deskmate-ohos-ffi/src/video_abi.rs` 全部 C ABI 入口缺少 `handle`/`out` 判空 | **P1** / 高可信风险 | `rust/crates/deskmate-ohos-ffi/src/video_abi.rs:95-249` | 已补齐全部入口判空与空指针全表单测（`make test` 通过） | 已关闭 |
| B2-03 | 鸿蒙静音态切换 AEC/NS 硬编码 `start_muted = false` 静默开麦（隐私缺陷） | **P1** / 高可信风险 | `deskmate-ohos-ffi/src/runtime_bridge.rs:737-753`, `mic_capturer.rs:205` | 已在桥接与 `MicCapturer::open` 保留静音态并补单测（`make test` 通过）；待鸿蒙真机抽测 | 待验证 |
| B2-04 | `LanClientSession::async_ready_frames` 无界增长（长稳 OOM 风险） | **P1** / 高可信风险 | `rust/crates/deskmate-transport/src/lan_client_service.rs:695,1845,2253` | 已限 32 帧、丢帧置 `async_idr_needed` 并补单测（`make test` 通过） | 已关闭 |
| B3-01 | `CapturePipeline.start()` 跨异步等待未检查 `stopping` 泄漏僵尸 `SCStream` | **P1** / 高可信风险 | `apps/macos-host/Sources/CapturePipeline.swift:1110-1200` | 已接入 `executeStartWorkflow`/`requestStop` 异步取消与清理，补单测并通过 `macOS test & app-test`；待真机插拔复测 | 待验证 |
| B3-02 | `startCaptureIfNeeded` 与 `stopCapture` 竞态覆写 `channel.capture` 未停旧管线 | **P1** / 高可信风险 | `apps/macos-host/Sources/AppControllerCapture.swift:442-460,825-835,1082-1120` | 已引入 `CaptureLifecyclePolicy` 代际与 `inFlightCapture` 追踪，补单测并通过 `macOS test & app-test`；待真机复测 | 待验证 |
| B3-03 | `DMVirtualHIDSession` `sendContacts` 与 `invalidate` 无同步（UAF） | **P1** / 高可信风险 | `apps/macos-host/Sources/DMVirtualHID.m:266-336` | 已加 `os_unfair_lock` 同步（`-Wall -Wextra -Werror` 零告警，通过 `macOS app-test`）；待签名虚拟 HID 真机复测 | 待验证 |
| B3-04 | `UsbNetHelper-rs` 1.5s 未排空传输时跳过释放接口/关闭句柄且竞态 `libusb_exit` | **P1** / 高可信风险 | `apps/macos-host/UsbNetHelper-rs/src/usb_rndis.rs:902-970,1218-1266,1838` | 已传播未排空状态、跳过 `libusb_exit` 并触发 launchd 优雅重启，补 2 项单测并通过 clippy/`app-test`；待真机异常拔插复测 | 待验证 |
| B4-02 | DXGI `EnumAdapters1`/`EnumOutputs` 未检查非 `NOT_FOUND` 错误致空解引用/死循环 | **P1** / 高可信风险 | `apps/windows-host/src/capture_encoder.cpp:1254-1266,1688-1701,1972-1979` | 已全量改用 `FAILED(hr) || !ptr` 并通过远程 MSVC 全编与冒烟校验 | 已关闭 |
| B4-03 | 非严格模式 WGC 回退失败后 `output_` 与 `device_` 跨显卡失配 | **P1** / 高可信风险 | `apps/windows-host/src/capture_encoder.cpp:1844-1878` | 已按 `device_` 所属适配器重匹配 `output_` 并通过远程 MSVC 全编；待双显卡真机复测 | 待验证 |
| B4-04 | `VirtualDisplayManager::create_display()` 在 `managed_.emplace()` 前短暂解锁 | **P1** / 高可信风险 | `apps/windows-host/src/virtual_display.cpp` | 已先登记再启保活并收窄 `RelockGuard` 锁域覆盖 `exiting.join()`，补并发单测（`ctest` + 远程 MSVC 通过）；待真机并发压测 | 待验证 |
| B4-05 | `updater.cpp` 忽略 `temp_directory_path(ec)` 错误误删/写入 CWD 相对路径 | **P1** / 高可信风险 | `apps/windows-host/src/updater.cpp:1408-1414` | 已抽取 `resolve_update_work_dir` 判空/判绝对路径并补回归单测（`ctest` + 远程 MSVC 通过） | 已关闭 |
| B4-06 | `touchbar_coordinator.cpp` 无 `try/catch` 调用抛异常 `temp_directory_path()` 致闪退 | **P1** / 高可信风险 | `apps/windows-host/src/touchbar_coordinator.cpp:319-332` | 已改用非抛出 `temp_directory_path(ec)` 并保护空缓存路径，通过远程 MSVC 全编 | 已关闭 |
| B5-01 | OHOS `OH_VideoDecoder` 队列超限或瞬时 push 报错永久泄漏缓冲索引 | **P1** / 高可信风险 | `rust/crates/deskmate-ohos-ffi/src/video_decoder.rs`, `backend.rs`, `deskmate-mobile-engine/src/engine.rs` | 已修复缓冲超限/报错标记恢复并在第二轮审查中通过 `VideoDecoderBackend::take_recovery_request()` 接入 `MobileEngine::pump()`（500ms 冷却防抖、实重建解码器并请求 IDR，补端到端集成单测）；待鸿蒙真机长稳复测 | 待验证 |
| B5-02 | OHOS 解码器重开未清零累计帧计数导致 `DisplayTransitionState` 提前撤除遮罩 | **P1** / 高可信风险 | `deskmate-ohos-ffi/src/video_decoder.rs`, `DisplayTransitionState.ets:576-620` | 已修复 `hasNewCounterAfterReopen` 同时兼容累计与归零计数器，补 ArkTS 契约测试（8/8 通过）；待鸿蒙真机切模式/旋转复测 | 待验证 |
| B5-03 | OHOS `ControlCommand::Flush` 未清空已入队旧 `inner.events` | **P1** / 高可信风险 | `rust/crates/deskmate-ohos-ffi/src/video_decoder.rs:518-568` | 已在 Flush 分支清空 `inner.events` 并补回归单测（`make test` 通过） | 已关闭 |
| B5-04 | OHOS NAPI `SurfaceDestroyed` 未加锁及 `CleanupRuntime` 裸指针竞态 | **P1** / 待验证 | `apps/harmonyos-client/entry/src/main/cpp/napi_init.cpp:54-61,849-862,1188-1196` | 已统一锁序 `g_surface_mutex -> g_runtime_mutex` 并加 `g_runtime_shutting_down` 与 `g_surface_generation` 守卫；待 DevEco NDK 构建与真机复测 | 待验证 |
| B6-01 | Android `surfaceDestroyed` 150ms 超时提前返回致 MediaCodec 向已毁 Surface 渲染 | **P1** / 高可信风险 | `runtime.rs:51,1624-1645`, `MainActivity.java:5867-5870` | 已联动 `B1-06` 引入单调 `surface_detach_req` 序列确认并提至 500ms，补交错 detach 单测（`make test` 通过）；待真机切后台/旋转复测 | 待验证 |
| B6-02 | Android `AudioPlayer::push` 自动重开失败一次后永久清零采样率致永久失声 | **P1** / 已复现→已修 | `rust/crates/deskmate-android-ffi/src/audio_player.rs` | 已将 250ms 重开退避冷却统一下沉至 `open_inner()`，补真实 `open()->push()` 回归单测（`android_media_tests` 17/17 通过）；待蓝牙/来电真机复测 | 待验证 |
| B6-03 | Android `jni_bridge` 单锁阻塞 UI 线程 `snapshot()`/`touchFrame()` | **P1** / 高可信风险 | `rust/crates/deskmate-android-ffi/src/jni_bridge.rs:162-212` | 已将 `MobileSessionRuntime` 生命周期 worker 封装 `Mutex` 改 `&self`，`jni_bridge` 改 `AndroidHandleSlot(RwLock<Option<Arc>>)` 并补并发单测与 `aarch64-linux-android` 交叉 check | 待验证 |
| B6-04 | `stopSessionForHandle` 先关借用 fd 再 join USB worker（POSIX fd 复用窗口） | **P1** / 待验证 | `MainActivity.java:5841-5845`, `fd_byte_io.rs:335-341` | Phase 3 结合插拔压测评估设计权衡 | 待调查 |
| B7A-01 | 桌面 `ConfigV2` v2.4→v2.5 迁移函数生产零调用且损坏配置会被 `ConfigWriter` 覆盖 | **P1** / 高可信风险 | `desktop/crates/deskmate-app/src/migration.rs`, `config.rs`, `main.rs` | 已接入 `load_config_v2_with_outcome()` 自动无损迁移、备份损坏配置至 `.corrupt.json` 并补单测（`desktop` 83/83 通过） | 已关闭 |
| B7B-01 | Tag 发布绕过 CI 门禁且 Windows 发布流零测试、无构建前版本校验 | **P1** / 已复现→已修 | `.github/workflows/release-macos.yml`, `release-windows.yml` | 已在 `release-windows.yml` 补齐版本校验、Windows `ctest` 与排除 Unix FFI 包的 `cargo test`（Codex `P0-01`），待远程 MSVC 实跑及 GitHub Actions 实跑复核 | 待验证 |
| B7B-02 | Windows 发布流下载 `llvm-mingw` 无 SHA-256 校验且与远程构建机漂移 | **P1** / 高可信风险 | `.github/workflows/release-windows.yml:57-64`, `scripts/build-windows-remote.sh:28` | 已通过 GitHub Releases API 实测核验并固定 `llvm-mingw-20261215` SHA-256（远程构建机 `20261117` 升级另择维护窗） | 已关闭 |
| B7B-03 | macOS `UpdateManager.swift` 未校验 HTTP 重定向与 `github.com` 仓库路径前缀 | **P1** / 高可信风险 | `apps/macos-host/Sources/UpdateManager.swift:721,1037-1046,1182-1192` | 已加 `RedirectGuardDelegate`、路径穿越/仓库前缀校验与 18 项安全单测（`macOS test & app-test` 通过） | 已关闭 |
| B7B-04 | 缺少 Android 正式包 / HarmonyOS HAP / `update-manifest.json` 自动化校验流程 | **P1** / 高可信风险 | `scripts/release-manifest.py`, `docs/maintenance/release-checklist.md` | Wave 5A 已新增 `release-manifest.py check-bundle`（校验目录产物、`.sha256`、清单与 `--require-android/--require-harmonyos`）并补齐 `release-checklist.md` 命令与自测；待发版实测 | 待验证 |
| P2-汇总 | Wave 2B（6 项）+ Wave 3A（21 项）+ Wave 4A（13 项）+ Codex 第一轮审查 10 项 + Wave 5A 四端体验与发布收尾 + **Codex 第二轮审查全部 13 项修复**（`P0-01` GPUI 搜索/重命名回车重入 Panic、`P0-02` `StudioMainWindow` 强引用环与重开无限通知、`P0-03` macOS Watchdog 挂起态取消 `SIGTRAP`、`P1-01..08` 与两项历史遗留 `3.3`/`3.4`） | **P0–P3** / 见归档 | 见 [Phase 1 体检归档](audits/phase1-v2.5.2.md) | 待用户确认合入本地 `main` 后重打包/覆盖安装四端，进入 Phase 7 真机矩阵与长稳压测 | 待验证 |

## 访谈已查证的待办线索

这些是调查或验证线索，不代表已复现产品故障。

| 编号 | 线索与事实 | 来源 | 后续动作 | 当前限制 |
|---|---|---|---|---|
| V-001 | HarmonyOS 8 个 ArkTS 契约脚本此前仅 1 个在主 CI 执行 | `apps/harmonyos-client/tests/`、`.github/workflows/ci.yml` | **已闭环（Wave 2B）**：`.github/workflows/ci.yml` 已配置 Node 20 并循环执行全部 8 个 `run_*.py`（`count >= 8` 断言），本地 8/8 全通过 | 待下次 GitHub Actions CI 实跑复核 |
| V-002 | v2.5.1 与其前一提交的主 CI 中 macOS 任务因 Runner 容量未执行；`ci.yml` 仍并发调度 2 个 `macos-15` 任务 | GitHub Actions `52283747645`、`52281378003`、`.github/workflows/ci.yml` | **已在本地针对 `v2.5.2` 补齐 `make -C apps/macos-host test` 与 `app-test`（全通过）**；后续评估合并 CI macOS job | GitHub Actions 在线运行状态待下次 PR/Push 复核 |
| V-003 | Android 的 Host 组合、压感笔与四端 AOA HID 尚未形成全组合真机证明 | 各端 README、`docs/verification.md` | 在[测试矩阵](test-matrix.md)记录实际设备与结果 | 无可用设备时标未测，不借文档推断 |
| V-004 | 应用市场实际可安装的 HarmonyOS 版本需与 GitHub 版本分开记录 | README 与 Release 状态 | 已核实 `v2.5.0→v2.5.2` 线缆协议零变更（`K_WIRE_VERSION = 1`）；跨版本实测前仍需确认商店在售版本 | 当前未查询商店状态 |

## 历史回归候选

[#73](https://github.com/SupremacySakura/desk-mate/issues/73) Windows 扩展屏创建失败（`B4-02/03/04/08/10` 已在 Wave 2A/3A 修复并过 MSVC + 契约单测，待双显卡/注销真机复测）、[#72](https://github.com/SupremacySakura/desk-mate/issues/72) 模式切换内存增长（`B4-07` `MftReaper` 上限与诊断已在 Wave 3A 修复，待长稳复测）、[#71](https://github.com/SupremacySakura/desk-mate/issues/71) UsbDk 影响蓝牙（代码过滤严密，保留真机矩阵验证）、[#70](https://github.com/SupremacySakura/desk-mate/issues/70) 特殊 TEMP 目录闪退（`B4-05/06/11` 已在 Wave 2A/3A 全部修复并过 MSVC/`wdi-bind.exe` 编验）、[#41](https://github.com/SupremacySakura/desk-mate/issues/41) ADB 占用误报（`B4-09` 已在 Wave 3A 修复并补契约单测）。详情见 [Phase 1 体检归档](audits/phase1-v2.5.2.md)。

后续只将它们作为针对性回归候选，先在当前版本按原始环境或等价条件检查。复现失败也要记录版本、环境和覆盖边界。

## 关闭条件

修复必须包含实际结果，而非仅有代码存在或提交完成。可自动化的问题留下测试，硬件问题留下可重复步骤。无法验证时保留待验证或风险接受，不以“理论上修复”关闭。
