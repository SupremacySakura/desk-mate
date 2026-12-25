# Windows 虚拟扩展屏持久化为扩展模式并统一走 CCD 提交

Status: accepted (2026-12-25)

## 背景

在多份 Windows 用户现场日志（含「复制模式」笔记本 + Intel 核显）中观察到：

1. Windows 将新建的 Parsec 虚拟屏放入既有复制组。
2. DeskMate 通过 `SetDisplayConfig` 拆成扩展后，未传入 `SDC_SAVE_TO_DATABASE`，仅在当前运行期生效；同时 Windows 可能将 IddCx 克隆代理目标迁移到 IddCx 原生目标。
3. 随后调用旧版 `ChangeDisplaySettingsExW`（包括 `CDS_UPDATEREGISTRY` 改分辨率及 `ChangeDisplaySettingsExW(nullptr)` 统一应用排布）时，系统按数据库/注册表回滚拓扑或让虚拟目标消失，并出现 `rc=-1` 或 `initial_idr_timeout`（0 帧）卡死。
4. 另一方面，若用户原本将两块物理屏设为「复制」（例如笔记本内屏与外接显示器镜像演示），接入平板后不应被 `SDC_TOPOLOGY_EXTEND` 强行拆散，也不应点亮用户主动关闭的物理屏。

## 决策

1. **允许持久化修改「接入平板时」那套显示器组合**：拆分复制组时，`SDC_VALIDATE` 仍不带 `SDC_SAVE_TO_DATABASE`，`SDC_APPLY` 改为 `SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES | SDC_SAVE_TO_DATABASE`（新建与复用路径均适用）。若应用期间发生目标迁移，迁移核验通过后按当前活动路径再执行一次 `VALIDATE -> APPLY|SAVE`。
2. **仅拆离白名单虚拟目标，保留物理复制组**：CCD 数据库按接入的显示器集合分别存储。保存「物理复制组 + 虚拟屏独立扩展」只影响接入平板时的显示器组合；断开平板并移除虚拟屏后，Windows 自动恢复「仅物理屏」原有配置。全程禁止调用任何 `SDC_TOPOLOGY_*` 全局预设。
3. **多屏排布与虚拟屏模式统一改用 CCD 提交**：
   - `apply_monitor_layout` 与 `arrange_extended_monitors` 统一通过 `apply_monitor_layout_ccd()` 改写 `sourceMode.position`（复制组共享 source 只改一次），移除 `ChangeDisplaySettingsExW(nullptr)` 统一提交逻辑。
   - 自动虚拟屏分辨率、刷新率与方向切换统一通过 `SetDisplayConfig` 提交（`sourceMode.width/height`、`targetInfo.rotation`、`targetInfo.refreshRate`、`targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID`），不再回退至 `CDS_UPDATEREGISTRY`。
4. **失败可观测性与有界自愈**：
   - 补齐 `duplAttempts / duplLost / duplNull / gdi / acquireTimeouts / pointerOnly` 统计、首帧超时/严格目标解析失败活动路径快照、诊断头版本与系统 build 号，以及 GDI 回退日志标注。
   - 严格虚拟屏启动 1.5s 内若 `received_frames == 0` 且 duplication 有效，仅执行 1 次拓扑复核 + `reopen_now_`；仍无帧则以 `strict_virtual_no_present` 结束并提示用户在 Windows 显示设置中选择「扩展这些显示器」。
   - 中途异步 MFT 停摆超过 2s 时，按「强制关键帧并重建当前 MFT → 回退同步 MFT → 切换软件编码器」三级有界恢复，全部失败上报 `encoder_stalled`；会话层对「超过 5s 无编码帧且采集仍在推进」执行有界重启兜底；`DXGI_ERROR_NOT_CURRENTLY_AVAILABLE` 提示关闭录屏或远程桌面类软件。

## 权衡与边界

- 若部分驱动对 `SDC_SAVE_TO_DATABASE` 的 `VALIDATE`/`APPLY` 行为不一致，继续沿用 `87 / 50 / 1610` 确定性失败退避与回滚保护。
- 多屏排布后若系统因 `SDC_ALLOW_CHANGES` 微调其他屏幕坐标，记录复核告警但不强行回滚用户的手动排布。
- 物理屏与手动非虚拟屏场景维持现有安全边界，严禁自动修改物理屏分辨率与 DPI。
