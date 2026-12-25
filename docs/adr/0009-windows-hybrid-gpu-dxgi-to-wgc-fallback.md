# Windows 双显卡（Optimus）DXGI 分级降级与严格 WGC 兜底

Status: accepted (2026-12-25)

## 背景

在 Windows 10 19045 + Intel 核显 + NVIDIA GeForce MX130（Optimus 双显卡）真机日志中观察到：

1. 主屏 `\\.\DISPLAY1` 与硬件编码器（Intel QSV）位于 Intel 核显（`80230:0`），而 Windows 将 Parsec VDD（`IddCx`，`5391273:0/256`）的 DXGI 输出挂载在老款 Maxwell 独显 MX130 上。
2. `IDXGIOutput5::DuplicateOutput1` 连续 31 次返回成功（`dupFail` 全 0），但 `AcquireNextFrame` 在建好后几毫秒内即返回致命错误（`duplLost=31`），触发 250 ms 冷却后原地重开死循环，导致 `cap=0` → `initial_idr_timeout`。
3. 此前缺少 `AcquireNextFrame` 的精确 `HRESULT`、采集后端标识及 DXGI 适配器摘要；同时 `StrictFirstFrameWatchdog` 要求 `!dupl_null` 才推进计时，使「短暂建好即失效」的死循环漏过了看门狗。
4. 非严格镜像模式在 Optimus 笔记本上也因跨卡 DXGI 失败直接退回约 11 fps 的 CPU GDI `BitBlt`。

## 决策

1. **补齐采集诊断与适配器摘要（Phase A）**：
   - 新增 `CaptureBackend`（`dxgi1 | dxgi0 | wgc | gdi`）、`lastAcquireHr` 与 `acqFail{al,ic,ad,ot}` 分类计数，输出至 `diagnostic_snapshot()` 与首帧超时/看门狗日志。
   - 降级、切换 WGC、GDI 回退及失败快照均附带本机 DXGI 适配器摘要（名称、`VendorId`、`LUID`、是否为主屏适配器）。
2. **单调分级降级与设备重建（Phase B，`DxgiCaptureEscalationPolicy`）**：
   - 级别 0（`dxgi1`，`DuplicateOutput1`）在 `received_frames == 0` 下连续 3 次 `AcquireNextFrame` 致命失败 → 级别 1（`dxgi0`）：禁用 `DuplicateOutput1`，暂停编码线程、丢弃在途帧、完整释放旧 D3D11 设备及全部依赖资源后重建设备并使用经典 `IDXGIOutput1::DuplicateOutput`（BGRA）。
   - 级别 1（`dxgi0`）在 `received_frames == 0` 下再连续 3 次 `AcquireNextFrame` 致命失败 → 级别 2（`wgc`）：切换至 `Windows.Graphics.Capture`。
   - 非严格镜像模式初始 `DuplicateOutput` 失败时优先尝试 `wgc`，仅在 WGC 不可用时再退回 `gdi`。
   - 一旦收到首帧即锁定当前后端，升级严格单调递增，避免来回震荡。
3. **零 C++/WinRT 的严格 WGC 兜底后端（Phase C，`winrt_wgc_abi.hpp`）**：
   - 参照 [winrt_smtc_abi.hpp](../../apps/windows-host/src/winrt_smtc_abi.hpp) 动态加载 `combase.dll` 与 `d3d11.dll`，不引入 C++/WinRT 或额外静态链接库；所有接口 IID 与 vtable 槽位顺序与工具链 `windows.graphics.capture.idl` / `direct3d11.interop.idl` 对齐。
   - 切换 WGC 时优先在**主屏核显适配器**上创建新的 `ID3D11Device`，同步重建 `dxgi_manager_`、GPU 纹理池与编码器，严禁跨 `ID3D11Device` 混用纹理。
   - 使用 `CreateFreeThreaded` + `FrameArrived` 唤醒 + `TryGetNextFrame` 接入现有 `copy_source_for_readback()` 与 `encode_copied_frame()`；`ContentSize` 变化时自动 `Recreate`；`Session2::put_IsCursorCaptureEnabled(true)`（Win10 2004+）与 `Session3::put_IsBorderRequired(false)`（Win11 22000+）均通过可选 `QueryInterface` 调用。
   - **严格虚拟屏红线不变**：`CreateForMonitor` 前实时通过 `resolve_strict_virtual_capture_source` 校验唯一独立虚拟 `HMONITOR`；监听 `Item::Closed` 并每 250 ms 复核目标存活、句柄一致且独立，否则立即停止并上报 `strict_virtual_output_unavailable`（0 物理屏泄漏）；严格模式**绝不回退 GDI**。
   - 回调处理器仅持有 `std::shared_ptr<WgcCallbackState>` 与原子 `closed` 标记，绝不持有 `DxgiCaptureEncoder` 裸指针。
4. **修复看门狗盲区与用户指引（Phase D）**：
   - `StrictFirstFrameWatchdog::evaluate(...)` 在 `duplication_valid || dupl_lost_count > 0 || wgc_active` 时均推进计时；恢复窗口调整为 2.5 s + 2.5 s，为 `dxgi1 → dxgi0 → wgc` 升级留出时间。
   - 若结束时 `dupl_lost_count >= 5` 且采集位于非主屏适配器，附加提示「请在 Windows 图形设置中将『桌伴副屏.exe』设为『节能（核显）』后重试」，不静默修改 `HKLM` 注册表。

## 权衡与边界

- Win10 19045 上不支持 `IGraphicsCaptureSession3::put_IsBorderRequired(false)`，WGC 采集虚拟扩展屏时边缘可能出现系统黄色捕获边框；该边框仅出现在扩展屏且不影响画面输出与物理主屏。
- 仅在 DXGI 连续失败时触发降级与 WGC，单卡或核显直出机型继续走原生零拷贝 DXGI，零性能回退。
- `Windows 10 19045 + Intel 核显 + NVIDIA GeForce MX130` 真机仍需在用户侧验证自动自愈效果。
