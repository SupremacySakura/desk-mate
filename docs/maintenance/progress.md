# 当前进度

**2026-12-29 · Phase 1 全量只读体检已完成，进入 Phase 2（核心稳定性修复）。** 用户明确授权采用「主 Agent 监督验收 + 子 Agent 并发编写（最大并发 3），每批 Wave 完成后汇报确认」模式推进，Phase 2 起按批次切短分支（`fix/`）。

| 项目 | 状态 |
|---|---|
| 基线与审计对象 | 原锚点 `v2.5.1`（`7e21a86`）；本轮实际体检与修复起点 `v2.5.2`（`3d84d6f`）。本地自动化基线已实跑全绿，实机性能采样待 Phase 4 |
| 共识与新授权 | [Q1–Q40](interview.md) 沿用；按 2026-12-29 新指示调整 Q34 为「主 Agent 监督验收 + 最大 3 并发编码」，每批 Wave 完工确认后再推进下一批 |
| 已完成 | Phase 0 文档准备、独立修复鸿蒙设置页、**Phase 1 全部七批只读体检（B1–B7）与自动化基线实跑**（详见 [Phase 1 归档](audits/phase1-v2.5.2.md)） |
| 进行中 | **Phase 2 / Wave 2A**：共享 Rust 核心与 FFI（`B1-01..04`/`B2-01..04`）、Windows Host P0/P1（`B4-01..06`）、macOS Host P1（`B3-01..04`） |
| 待核实 | 可用真机与测试窗口、应用市场实际版本（`V-004`）、硬件矩阵（`V-003`）。`V-001` 已实证 8/8 脚本可跑；`V-002` 已在本地补齐 `v2.5.2` macOS 自动化检查 |

## 下次从这里开始

当前正在推进 **Phase 2 / Wave 2A**（短分支 `fix/phase2-wave2a-core-stability`，3 路正交范围）：
1. **共享核心 & FFI**：`B1-01/02/03/04`、`B2-01/02/03/04` + 回归单测。
2. **Windows Host（含唯一 P0）**：`B4-01`（P0）、`B4-02/03/04/05/06` + 契约/回归单测 + 远程 Windows 构建验收。
3. **macOS Host**：`B3-01/02/03/04` + 原生/Rust 回归单测 + `make -C apps/macos-host test & app-test`。

Wave 2A 验收通过并向用户汇报确认后，再启动 **Wave 2B**（HarmonyOS P1、Android P1、配置迁移与 CI/更新器 P1）。

## 批次记录

| 日期 | 批次 | 实际产出 | 验证与限制 | 下一步 |
|---|---|---|---|---|
| 2026-12-28 | P0 文档准备（Phase 0） | [维护目录](README.md)与仓库入口 | 仅文档，未验证产品 | 等待用户恢复 B1 |
| 2026-12-29 | 独立修复 · HarmonyOS 设置 | 平板右栏直接读取 `activeGroup`，加入[导航回归检查](../verification.md#harmonyos-设置页切换)和 CI | 2.5.0 调试版真机复现，旧源码触发新检查。修复后 8 个鸿蒙脚本、2.5.1 调试 HAP 构建、平板六组切换及回切通过。搜索跳转逻辑离线通过，平板锁屏前未完成搜索实测 | 补测搜索跳转 |
| 2026-12-29 | Phase 1 全量只读体检（Wave 1A–1C / B1–B7） | [Phase 1 归档](audits/phase1-v2.5.2.md)、更新[问题清单](issues.md)（登记 1 项 P0、30 项 P1、50 项 P2） | 产品代码零改动；本地 `make test`、`make test-lint`、`desktop-core`（120 测）、`desktop/` GPUI（81 测）、macOS `test` & `app-test`、Android 21 Java 测试、HarmonyOS 8/8 脚本全部 PASS；远程 Windows 构建机 TCP 22 在线（未写盘）；未做真机实测 | 启动 Phase 2 / Wave 2A |
