# Windows 虚拟扩展屏统一使用 CCD

状态：已采纳。

Windows 可能把新虚拟屏接入已有的复制组。若只在当前运行期拆离，后续模式改动可能按显示数据库还原拓扑，导致虚拟屏消失或无首帧。

1. 使用 `SetDisplayConfig` 验证并应用路径。验证阶段不带持久化标志，应用阶段为本次显示器组合持久化结果。若系统迁移虚拟目标，按实际活动路径复核。
2. 只将确认属于本会话的虚拟目标拆为独立扩展屏。保留物理复制组及禁用状态，避免用全局拓扑预设改写用户布局。
3. 排布、虚拟屏分辨率、刷新率和方向统一经 CCD 提交。共享同一 source 的复制组只改写一次，提交后复核实际拓扑。

实现见 [虚拟显示器](../../apps/windows-host/src/virtual_display.cpp) 与 [显示器排布](../../apps/windows-host/src/monitor_layout.cpp)。双显卡的采集约束见 [ADR-0009](0009-windows-hybrid-gpu-dxgi-to-wgc-fallback.md)。
