# 当前进度

**2026-12-29 · Phase 1 全量只读体检已完成，进入 Phase 2（核心稳定性修复）。** 用户明确授权采用「主 Agent 监督验收 + 子 Agent 并发编写（最大并发 3），每批 Wave 完成后汇报确认」模式推进，Phase 2 起按批次切短分支（`fix/`）。

| 项目 | 状态 |
|---|---|
| 基线与审计对象 | 原锚点 `v2.5.1`（`7e21a86`）；本轮实际体检与修复起点 `v2.5.2`（`3d84d6f`）。本地自动化基线已实跑全绿，实机性能采样待 Phase 4 |
| 共识与新授权 | [Q1–Q40](interview.md) 沿用；按 2026-12-29 新指示调整 Q34 为「主 Agent 监督验收 + 最大 3 并发编码」，每批 Wave 完工确认后再推进下一批 |
| 已完成 | Phase 0 文档准备、独立修复鸿蒙设置页、Phase 1 全部七批只读体检（B1–B7）与自动化基线实跑、**Phase 2 / Wave 2A 全部 18 项修复（唯一 P0 `B4-01` + 17 项核心/桌面 P1）及全栈本地 + 远程 Windows MSVC 验收** |
| 进行中 | 等待用户确认 Wave 2A 验收结果并授权启动 **Phase 2 / Wave 2B** |
| 待核实 | 可用真机与测试窗口、应用市场实际版本（`V-004`）、硬件矩阵（`V-003`）。`V-001` 已实证 8/8 脚本可跑；`V-002` 已在本地补齐 `v2.5.2` macOS 自动化检查 |

## 下次从这里开始

待用户确认 Wave 2A 验收结果后，启动 **Phase 2 / Wave 2B**（短分支 `fix/phase2-wave2b-mobile-ci-config`，3 路正交范围，Gemini Helium High 并发编写）：
1. **鸿蒙 P1/高优 P2**：`B5-01`（AVCodec 缓冲池泄漏）、`B5-02`（累计帧计数误撤遮罩）、`B5-03`（Flush 残留旧事件）、`B5-04`（NAPI `SurfaceDestroyed`/`CleanupRuntime` 加锁）、`B5-05`（`DisplayHudOverlay` 同款 `@Builder` 冻结）。
2. **Android P1/高优 P2**：`B6-01` + `B1-06`（`surfaceDestroyed` 序列确认与超时加固）、`B6-02`（AAudio 重开失败永久失声 + 退避）、`B6-03`（`jni_bridge` 拆锁降主线程阻塞）、`B6-06`（`VideoDecoder::flush` 竞态）、`B6-09`（`onDestroy` 提早清零 `nativeHandle`）、`B6-10`（`AndroidManifest` `usb.accessory`）。
3. **桌面配置迁移与 CI/更新器 P1**：`B7A-01`（接入 `migrate_config_v2_file` 与损坏配置保护）、`B7B-01/02/03/07`（补齐剩余 7 个鸿蒙脚本入 CI、固定 `llvm-mingw` SHA-256、macOS `UpdateManager` 重定向白名单与发布前校验）。

## 批次记录

| 日期 | 批次 | 实际产出 | 验证与限制 | 下一步 |
|---|---|---|---|---|
| 2026-12-28 | P0 文档准备（Phase 0） | [维护目录](README.md)与仓库入口 | 仅文档，未验证产品 | 等待用户恢复 B1 |
| 2026-12-29 | 独立修复 · HarmonyOS 设置 | 平板右栏直接读取 `activeGroup`，加入[导航回归检查](../verification.md#harmonyos-设置页切换)和 CI | 2.5.0 调试版真机复现，旧源码触发新检查。修复后 8 个鸿蒙脚本、2.5.1 调试 HAP 构建、平板六组切换及回切通过。搜索跳转逻辑离线通过，平板锁屏前未完成搜索实测 | 补测搜索跳转 |
| 2026-12-29 | Phase 1 全量只读体检（Wave 1A–1C / B1–B7） | [Phase 1 归档](audits/phase1-v2.5.2.md)、更新[问题清单](issues.md)（登记 1 项 P0、30 项 P1、50 项 P2） | 产品代码零改动；本地 `make test`、`make test-lint`、`desktop-core`（120 测）、`desktop/` GPUI（81 测）、macOS `test` & `app-test`、Android 21 Java 测试、HarmonyOS 8/8 脚本全部 PASS；远程 Windows 构建机 TCP 22 在线（未写盘）；未做真机实测 | 启动 Phase 2 / Wave 2A |
| 2026-12-29 | Phase 2 / Wave 2A（核心稳定性 P0/P1） | 分支 `fix/phase2-wave2a-core-stability` 修复 18 项（`B4-01` P0 + `B1-01..04` + `B2-01..04` + `B3-01..04` + `B4-02..06`），共 25 个代码文件 + 新增回归测试 | 本地 `make test`、`make test-lint`、`UsbNetHelper-rs`（20 测+clippy）、`desktop-core`（120 测）、GPUI（81 测）、`macOS test & app-test`、Windows 非 Win32 `ctest`、Android 21 Java、HarmonyOS 8/8 脚本全绿；远程 Windows MSVC 全编 + `--verify`（`SMOKE_TEST_OK`）通过；硬件相关项标“待验证”留待真机复测 | 汇报用户确认后启动 Wave 2B |
