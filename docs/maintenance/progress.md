# 当前进度

**2026-12-29 · Phase 1 全量只读体检已完成，进入 Phase 2（核心稳定性修复）。** 用户明确授权采用「主 Agent 监督验收 + 子 Agent 并发编写（最大并发 3），每批 Wave 完成后汇报确认」模式推进，Phase 2 起按批次切短分支（`fix/`）。

| 项目 | 状态 |
|---|---|
| 基线与审计对象 | 原锚点 `v2.5.1`（`7e21a86`）；本轮实际体检与修复起点 `v2.5.2`（`3d84d6f`）。本地自动化基线已实跑全绿，实机性能采样待 Phase 4 |
| 共识与新授权 | [Q1–Q40](interview.md) 沿用；按 2026-12-29 新指示调整 Q34 为「主 Agent 监督验收 + 最大 3 并发编码」，每批 Wave 完工确认后再推进下一批 |
| 已完成 | Phase 0 文档准备、Phase 1 全量只读体检（B1–B7）、Phase 2 核心稳定性修复（Wave 2A/2B 共 35 项已合入 `main`）、**Phase 3 / Wave 3A 连接可靠性与异常恢复专项（21 项，含 `#41/#70/#72/#73` 全部代码残余）已通过全栈本地 + 远程 Windows MSVC/`wdi-bind.exe` 验收** |
| 进行中 | 等待用户确认 Wave 3A 验收并合入 `main`，随后启动 **Phase 4 / Wave 4A（性能、空闲消耗与锁竞争治理）** |
| 待核实 | 可用真机与测试窗口、应用市场实际版本（`V-004`）、硬件矩阵（`V-003`）。`V-001` 已实证 8/8 脚本可跑；`V-002` 已在本地补齐 `v2.5.2` macOS 自动化检查 |

## 下次从这里开始

待用户确认将 `fix/phase3-wave3a-connection-recovery` 合入本地 `main` 后，启动 **Phase 4 / Wave 4A（性能、空闲消耗与锁竞争治理，3 路 Gemini Helium High 正交编写）**：
1. **Rust 共享层锁安全与 I/O 解耦**：`B1-07`（`lifecycle.rs` 释放锁后再调外部回调、`runtime.rs` 避免持锁跨阻塞麦操作、`scheduler.rs`/`PinAttemptGuard` 防毒锁）、`B2-06`/`B2-07`（`lan_service_ffi.rs` 与 `deskmate-transport` 防毒锁替换 `.lock().unwrap()`、`DmUdpSocket`/`DmTcpByteIo` 放锁再做 socket I/O）。
2. **macOS 空闲开销与 `UsbNetHelper-rs` 延迟治理**：`B3-08`/`B3-09`（`UsbNetHelper-rs` 拆分 `bridge` 锁避免跨 20ms `poll()`/`ifconfig` 阻塞 libusb 事件线程、缩短 RNDIS 控制传输超时免 26s 挂起）、`B3-10`（解除 `EmbeddedStubs` 无条件 `showDiagnostics = true` 4 Hz 空闲诊断重建）、`B3-11`（启动 USB 扫描离主线程）。
3. **Windows 轮询/更新器加固与工程清理**：`B4-13`（`WindowsBackendShim.cpp` 消除 `has_edid_override` 不一致并优化空闲 4 Hz JSON 序列化）、`B7B-05`（Windows 更新器 host 白名单 + `expected_size` 流上限 + `WinHttpSetOption` 校验）、`B7B-06`/`B7B-09`/`B7B-11`（发布补传自愈、macOS 缺失证书显式告警、`--locked` 与 `deskmate-platform` `large_enum_variant` clippy 清理）。

## 批次记录

| 日期 | 批次 | 实际产出 | 验证与限制 | 下一步 |
|---|---|---|---|---|
| 2026-12-28 | P0 文档准备（Phase 0） | [维护目录](README.md)与仓库入口 | 仅文档，未验证产品 | 等待用户恢复 B1 |
| 2026-12-29 | 独立修复 · HarmonyOS 设置 | 平板右栏直接读取 `activeGroup`，加入[导航回归检查](../verification.md#harmonyos-设置页切换)和 CI | 2.5.0 调试版真机复现，旧源码触发新检查。修复后 8 个鸿蒙脚本、2.5.1 调试 HAP 构建、平板六组切换及回切通过。搜索跳转逻辑离线通过，平板锁屏前未完成搜索实测 | 补测搜索跳转 |
| 2026-12-29 | Phase 1 全量只读体检（Wave 1A–1C / B1–B7） | [Phase 1 归档](audits/phase1-v2.5.2.md)、更新[问题清单](issues.md)（登记 1 项 P0、30 项 P1、50 项 P2） | 产品代码零改动；本地 `make test`、`make test-lint`、`desktop-core`（120 测）、`desktop/` GPUI（81 测）、macOS `test` & `app-test`、Android 21 Java 测试、HarmonyOS 8/8 脚本全部 PASS；远程 Windows 构建机 TCP 22 在线（未写盘）；未做真机实测 | 启动 Phase 2 / Wave 2A |
| 2026-12-29 | Phase 2 / Wave 2A（核心稳定性 P0/P1） | 分支 `fix/phase2-wave2a-core-stability` 修复 18 项（`B4-01` P0 + `B1-01..04` + `B2-01..04` + `B3-01..04` + `B4-02..06`），已快进合入本地 `main`（`bd9476c`） | 本地全栈测试 + 远程 Windows MSVC 全编 + `--verify`（`SMOKE_TEST_OK`）全绿；硬件相关项标“待验证”留待真机复测 | 启动 Wave 2B |
| 2026-12-29 | Phase 2 / Wave 2B（移动端/配置迁移/CI/更新器 P1+高优 P2） | 分支 `fix/phase2-wave2b-mobile-ci-config` 修复 17 项，闭环 `V-001`，已快进合入本地 `main`（`c3b8458`） | 本地全栈测试、跨平台 Rust check、Android 21 Java、HarmonyOS 8/8 脚本、YAML 校验全部 PASS；DevEco HAP 与移动端真机行为留待真机验证 | 启动 Phase 3 / Wave 3A |
| 2026-12-29 | Phase 3 / Wave 3A（连接可靠性与异常恢复专项） | 分支 `fix/phase3-wave3a-connection-recovery` 修复 21 项（`B1-05/08/09/10/11`、`B2-05/09`、`B3-05/06/07`、`B4-07/08/09/10/11`、`B5-06/07/11`、`B6-07/08/11`），彻底收口 `#41/#70/#72/#73` 全部代码残余 | 本地 `make test`、`make test-lint`、`desktop-core`（120）、GPUI（83）、`macOS test & app-test`、Windows 非 Win32 `ctest`、Android 22 Java、HarmonyOS 8/8 脚本全绿；远程 Windows MSVC + `llvm-mingw`（`wdi-bind.exe`）全编 + `--verify`（`SMOKE_TEST_OK`）通过；真机场景留待实测 | 汇报用户确认合入并启动 Phase 4 / Wave 4A |
