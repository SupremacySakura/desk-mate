# DeskMate Gate 4A Evidence

- Run ID:
- Date/time (UTC+08:00):
- Operator:
- Result: `PASS | FAIL | INCONCLUSIVE | INSUFFICIENT_SAMPLES | NOT EVALUATED`
- Reference Environment: `yes | no`
- Reference Link (direct, no hub/dock): `yes | no | not verified`
- Why:

## 1. 冻结环境

| 项 | 实测值 | 来源 |
| --- | --- | --- |
| Mac 型号 | | `environment/uname.txt` |
| macOS 版本 / build | | `environment/sw-vers.txt` |
| CPU / 核数 / 内存 | | `environment/sysctl.txt` |
| Host 显示器与刷新率 | | `environment/displays.txt` |
| 设备型号 | | `environment/hdc-*.txt` |
| 设备序列号 | | `environment/hdc-*.txt` |
| HarmonyOS build / API | | `environment/hdc-*.txt` |
| 设备面板分辨率 / 刷新率 | | `environment/hdc-screen.txt` |
| USB 拓扑与协商速率 | | `environment/usb.json` |
| 线缆 | | 物理标签 |
| 相机型号 / 帧率 / 快门 | | 相机设置截图 |
| 相机录像 SHA-256 | | `SHA256SUMS` |

## 2. 软件基线（本机真实执行）

- 命令：`make -C probes/gate4a bench`
- 记录：`probes/gate4a/records/local-software-baseline.json`
- 校验：`python3 probes/gate4a/scripts/validate_records.py probes/gate4a/records/local-software-baseline.json`
- 60 / 90 / 120 Hz × {40 KiB P 帧, 600 KiB IDR} 端到端 P50 / P95 / P99：
- 吞吐（Mbps）：
- `0x05` 校时 RTT / 误差上界 / 实测偏移误差：
- 明确不含：USB Bulk、编码、解码、渲染、光学。

## 3. 240fps 光学延迟

- 靶：`probes/gate4a/target/optical-target.html`，seed = ，transitions =
- 调度表：`schedule-seed<seed>.json`（SHA-256：）
- 录像：`capture.mp4`（`ffprobe` avg_frame_rate = ）
- Host ROI：`x,y,w,h`
- Device ROI：`x,y,w,h`
- 曝光 / 卷帘快门： ms
- Host 刷新率 / 设备刷新率： Hz / Hz
- 设备面板响应： ms
- 命令：
- `paired_samples` N = （必须 ≥ 100）
- P50 / P95 / P99 = ms / ms / ms
- `epsilon` = ms（分项：相机帧量化 / 曝光 / 主机刷新 / 设备响应 / 子帧）
- 判定：`PASS | FAIL | INCONCLUSIVE | INSUFFICIENT_SAMPLES`
- 交叉校验（与调度表跳变数是否一致）：
- `INCONCLUSIVE` 时的复测计划（更高帧率 / 光电二极管）：

## 4. 软件分阶段打点（真机）

- 来源：设备诊断快照 + Host 桥接日志（经 `scripts/analyze_soak.py` 汇总）
- `linkRttMs` P50 / P95 / P99：
- `decodeAvgMs` P50 / P95 / P99：
- Host `pendingVideoBytes` / `usbTimeout` / `bulkErrors`：
- 明确不含：未采集到的字段写 `not captured`。

## 5. 1h 120Hz 浸泡

- 命令：
- 时长：required = 3600 s，observed = s
- `state`：`EVALUATED | NOT_EVALUATED`
- `rx_fps` P50 / P95：
- `render_fps` P50 / P95：
- 丢帧率（报告值 P95 / 计数器推算）：
- Host 状态 streaming 占比：
- RSS 首 / 末 / 峰值（KiB）与斜率（KiB/min）：
- 断链 / 重连次数：

## 6. 未执行项

| 项 | 原因 | 影响 |
| --- | --- | --- |
| | | |

## 7. 复核结论

- Gate 4A 主张：
- 缺失证据：
- 后续 issue / 负责人：
