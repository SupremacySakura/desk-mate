# Gate 4A：性能与延迟基准（量化基线 + 240fps 光学测量流程）

状态：**软件基线已在本机实测；光学延迟与 1h 浸泡仍为 `PENDING_HARDWARE_CAPTURE` /
`NOT_EVALUATED`**。本目录不产生 Gate 4A 通过结论。

Gate 4A 依据 [ADR 0006](../../docs/adr/0006-handshake-security-host-lifecycle-and-perf-gates.md)
与 [ADR 0007](../../docs/adr/0007-virtual-display-gate-perf-methodology-and-no-audio.md)：

- ADR 0006：Gate 4A 只验证 **四时间戳校准、软件分阶段打点、至少 240fps 摄影测量可复现**，
  **不设性能通过阈值**；60Hz 原生分辨率下软件 P95 ≤ 15ms、相对光子延迟 P95 ≤ 40ms
  的退出门禁要等 Gate 1–3 与 4A 都通过后才启用。
- ADR 0007：每种延迟负载至少 **100 个有效跳变**，伪随机非同步间隔打破相机/显示器整数倍频
  锁相；报告 P50/P95/P99、样本量 N 与 **保守误差上界 `epsilon`**；三态判定
  `L + epsilon <= 40ms` 通过、`L - epsilon > 40ms` 不达标、其余不确定。
  **240fps 的 4.17ms 帧间隔只是初始量化量级，不能直接当作完整误差上界。**

## 证据边界（先读这一节）

| 类别 | 本目录能产出 | 状态 |
| --- | --- | --- |
| 共享 C++20 核心软件流水线（分片 / 调度 / 重组） | 是，本机真实执行 | `real-local-software-measurement` |
| `0x05` 四时间戳 `ClockSyncEstimator` 偏移 / RTT / 漂移 / 误差上界 | 是，本机真实执行（受控模拟不对称时延与漂移） | `real-local-software-measurement` |
| USB AOA 真实 Bulk 吞吐与线上时序 | **否** | 未测量 |
| VideoToolbox / Media Foundation 编码延迟 | **否** | 未测量 |
| HarmonyOS / Android 解码与渲染延迟 | **否** | 未测量 |
| 240fps 光学相对光子延迟 | **否**，需真机 + 相机 | `PENDING_HARDWARE_CAPTURE` |
| 1h 120Hz 浸泡稳定性 | **否**，需真机 | `NOT_EVALUATED` |

`records/local-software-baseline.json` 只包含上表前两行。校验器
`scripts/validate_records.py` 会拒绝任何声称已完成光学采集或设备浸泡的软件基线记录。

## 目录

- `Makefile`：`make test`（C++ 自检 + 全部 Python 单测 + 记录校验）、
  `make bench`（真实跑本机软件基线并重写记录）、`make clean`。
  零第三方构建依赖：标准 `clang++ -std=c++20` + Python 3 标准库；仅在解码真实
  相机 `.mp4`/`.mov` 时才需要 `ffmpeg`。
- `bench/gate4a_bench.cpp`：直接链接 `core/`（`HostSession`、`DeviceSession`、
  `HostSendScheduler`、`ClockSyncEstimator`、`protocol`、`message_stream`）的
  C++20 微基准。60 / 90 / 120 Hz 三个 profile × {40 KiB P 帧，600 KiB VBV 封顶 IDR}，
  固定 **12 KiB 视频分片载荷**（32 B 头 + 12 KiB < HarmonyOS 配件 16 KiB 读缓冲）。
- `bench/bench_common.hpp`：确定性 `SplitMix64`、nearest-rank 分位数、JSON 转义。
- `target/optical-target.html`：零依赖 Canvas 伪随机非同步跳变靶（默认 120 次跳变，
  可配置 ≥100），拒绝 60/120/240 Hz 谐波间隔，导出 JSON 调度表供分析器交叉校验。
- `scripts/analyze_optical.py`：240fps+ 光学延迟与保守误差上界分析器，实现 ADR 0007
  三态判定，输出 JSON + Markdown。
- `scripts/analyze_soak.py`：Host 桥接日志 / 设备诊断快照 / Host CPU+RSS 采样解析器，
  产出浸泡稳定性汇总。
- `scripts/validate_records.py`：记录 schema 校验器。
- `tests/`：Python 单元测试（判定边界、`epsilon` 合成、240fps 合成亮度序列、浸泡解析、
  记录校验）。
- `records/local-software-baseline.json`：**本机真实执行**得到的软件基线。
- `evidence/TEMPLATE.md`：每轮真机/相机实测必须填写的证据模板。
- `RUNBOOK.md`：240fps 相机拍摄、ROI 选择、软件分阶段打点、1h 浸泡的分步手册。

## 本机命令

```sh
make -C probes/gate4a test     # C++ 自检 + 80 项 Python 单测 + 记录校验
make -C probes/gate4a bench    # 真实执行软件基线并重写 records/local-software-baseline.json
python3 probes/gate4a/scripts/validate_records.py probes/gate4a/records/local-software-baseline.json
```

`make bench` 不会写入任何光学或 USB 硬件数字：记录里的
`optical_capture.state = PENDING_HARDWARE_CAPTURE`、`soak.state = NOT_EVALUATED`、
`gate_4a_conclusion = not_evaluated` 是硬编码的诚实状态。

## 光学分析器用法

三种输入（必须恰好一种）：

```sh
# 1) 真实 240fps+ 相机录像（需要 ffmpeg）
python3 probes/gate4a/scripts/analyze_optical.py \
  --video evidence/<run>/capture.mp4 \
  --host-roi 120,180,260,260 --device-roi 1400,200,260,260 \
  --camera-fps 240 --exposure-ms 2.0 \
  --host-refresh-hz 60 --device-refresh-hz 120 \
  --json-out evidence/<run>/optical.json \
  --markdown-out evidence/<run>/optical.md

# 2) 预先抽取的逐帧 ROI 亮度 CSV（frame,host,device）— 无 ffmpeg 也能确定性复算
python3 probes/gate4a/scripts/analyze_optical.py \
  --luminance-csv evidence/<run>/luma.csv --camera-fps 240

# 3) 同上，JSON 形式（可带 camera_fps）
python3 probes/gate4a/scripts/analyze_optical.py --luminance-json evidence/<run>/luma.json
```

### 保守误差上界 `epsilon`

`epsilon` 是各独立最坏项的**算术和**（不是均方根），因为 ADR 0007 要的是保守上界而非
统计估计：

| 项 | 取值 | 理由 |
| --- | --- | --- |
| 相机帧量化 | `1000 / fps` | 主机侧与设备侧跳变都只能定位到「变为可见的那一帧」 |
| 曝光 / 卷帘快门 | 实测快门时间 | ROI 不在画面顶部，整段曝光都要计入 |
| 主机显示刷新 | `1000 / 主机刷新率` | 新帧最坏要等一个刷新周期才扫描输出 |
| 设备显示响应 | `1000 / 设备刷新率 + 面板响应` | 解码帧最坏要等一个刷新周期 + 面板响应时间 |
| 子帧不确定度 | `0.5 × 相机帧间隔` | 相机帧栅格与两块屏刷新栅格之间的残余插值误差 |

分析器与校验器都强制 `epsilon > 1000 / fps`，即**不允许**把 4.17ms 单独当作误差上界。

### 三态判定

```
N < 100                        -> INSUFFICIENT_SAMPLES
L_p95 + epsilon <= 40.0 ms     -> PASS
L_p95 - epsilon >  40.0 ms     -> FAIL
其余                            -> INCONCLUSIVE
```

配对规则：主机跳变只与**同极性**且时间在后的设备跳变配对；超出 `--max-latency-ms`
或找不到同极性跳变的主机跳变直接丢弃。丢弃只会把结论推向
`INSUFFICIENT_SAMPLES` / `INCONCLUSIVE`，永远不会伪造出 `PASS`。

## 浸泡 / 分阶段打点解析器用法

```sh
python3 probes/gate4a/scripts/analyze_soak.py \
  --host-log evidence/<run>/host-bridge.log \
  --device-log evidence/<run>/device-snapshots.json \
  --cpu-log evidence/<run>/host-cpu-rss.log \
  --required-seconds 3600 --observed-seconds 3600 \
  --json-out evidence/<run>/soak.json \
  --markdown-out evidence/<run>/soak.md
```

解析器只读产品已经输出的字段，不需要在无关 host 路径里加新打点：

- Host 桥接行（`apps/macos-host/Sources/BridgeSession.cpp`）：
  `state=… rx=…B tx=…B sent=…/… rej=…(idr=… inv=… oth=…) backlog=… usbTimeout=…
  pending=…B bulkErrors=… profile=…`
- 设备诊断快照（HarmonyOS `device_engine.cpp` / Android `jni_bridge.cpp`）：
  `rxFps`、`renderFps`/`rdFps`/`fps`、`dropRate`/`dropRatePct`、
  `bitrate`/`bitrateMbps`、`linkRttMs`、`decodeAvgMs`、`battery`/`batteryLevel`，
  以及 `framesReceived` / `decoderRendered` / `framesDropped` / `decoderDropped` /
  `rxBytes` 计数器（无 FPS 字段时按计数器差分回推）。
- Host CPU/RSS：`cpu=<x>% rss=<y>KB` 文本行，或
  `{"ts":…, "cpu_pct":…, "rss_kb":…}` JSON 列表。

覆盖时长不足 `--required-seconds` 时状态固定为 `NOT_EVALUATED`，不会把短跑写成 1h 浸泡。

## 记录校验规则（摘录）

- 软件基线：`video_fragment_payload_bytes` 必须是 12 KiB、`max_fragments_per_frame` 必须是 64；
  60/90/120 Hz × {P 帧, 600 KiB IDR} 六个 profile 缺一不可；`fragments_per_frame` 不得超
  64 分片预算；`0x05` 误差上界必须等于 `RTT / 2`，且 `bound_covers_error` 为真时上界不得
  小于实测偏移误差；`optical_capture` 只能是 `PENDING_HARDWARE_CAPTURE` / `NOT_EVALUATED`；
  `soak` 同理；`gate_4a_conclusion` 必须保持 `not_evaluated`。
- 光学记录：相机帧率必须 ≥ 240fps；`min_required_samples` 必须是 100；`threshold_ms` 必须是
  40.0；`epsilon_ms` 必须等于各分项之和且严格大于 `1000 / fps`；`PASS` / `FAIL` /
  `INCONCLUSIVE` / `INSUFFICIENT_SAMPLES` 各自复核阈值与样本量；`NOT_EVALUATED` 必须带
  `reason` 且不得携带样本。
- 浸泡记录：`EVALUATED` 必须 `duration_satisfied = true`。

完整操作顺序见 [RUNBOOK.md](./RUNBOOK.md)。
