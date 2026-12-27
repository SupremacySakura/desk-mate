> **状态说明（历史基准探针）**：本基准 Makefile 依赖已退役的根目录 `core/` C++ 参考实现快照，已退出当前构建与 CI（`make` 会显式报错退出）。其中软件基线数据为迁移期采集的历史测量值；当前性能打点与窗口统计逻辑见 `rust/crates/deskmate-transport/src/performance_diagnostics.rs` 与 `deskmate-mobile-engine/src/runtime_diag.rs`。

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
  `kVbvCapBytes = 600000` 是**标称 ~600 KiB 的单帧码控预算上限**（600 000 B / 12 288 B
  = 48.8 → 49 分片，仍在 64 分片线上预算内），不是精确的 600 KiB（614 400 B）。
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
make -C probes/gate4a test     # C++ 自检 + 全部 Python 单测 + 记录校验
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
  --schedule-json evidence/<run>/gate4a-optical-schedule-seed20261130.json \
  --json-out evidence/<run>/optical.json \
  --markdown-out evidence/<run>/optical.md

# 2) 预先抽取的逐帧 ROI 亮度 CSV（frame,host,device）— 无 ffmpeg 也能确定性复算
python3 probes/gate4a/scripts/analyze_optical.py \
  --luminance-csv evidence/<run>/luma.csv --camera-fps 240

# 3) 同上，JSON 形式（可带 camera_fps）
python3 probes/gate4a/scripts/analyze_optical.py --luminance-json evidence/<run>/luma.json
```

### 输入来源与证据等级（`source_kind` / `evidence_class`）

**只有真实相机录像才能作为 Gate 4A 的光学证据。** 分析器按输入路径强制区分：

| 输入 | `source_kind` | `evidence_class` | `gate_4a_qualifies` | 可否产出权威 `PASS` |
| --- | --- | --- | --- | --- |
| `--video` | `video` | `real-optical-capture` | `true` | **是** |
| `--luminance-csv` | `luminance-csv` | `synthetic-luminance-series` | `false` | **否** |
| `--luminance-json` | `luminance-json` | `synthetic-luminance-series` | `false` | **否** |

`--video` 路径还会把真实录像来源写进 `video` 字段：文件路径、`sha256`、探测到的
`width` / `height`、`probed_camera_fps`（必须 ≥ 240）、`frame_count` 以及
`host_roi` / `device_roi`（必须落在画面内）。

CSV / JSON 亮度序列没有相机来源、没有画面几何、没有校验和，因此即使数值落在通过区间，
`verdict` 也会被降级为 **`NON_AUTHORITATIVE_SYNTHETIC`**，永远不会输出 `PASS`。
校验器 `scripts/validate_records.py` 会对任何声称
`evidence_class == "real-optical-capture"` 的记录强制要求 `source_kind == "video"`
与完整 `video` 来源字段，并对 `synthetic-luminance-series` 一律拒绝官方 `PASS`。

### 物理参数护栏（防止压低 `epsilon` 凑出 `PASS`）

分析器与校验器**两端**都拒绝物理上不可能的参数：

- `--exposure-ms` 必须 `> 0`（真实相机曝光不可能为 0），且不得超过一个相机帧间隔
  （`1000 / camera_fps`）；
- `--host-refresh-hz` / `--device-refresh-hz` 必须落在 `[24, 500]` Hz
  （例如 `--host-refresh-hz 1000` 会被直接拒绝）；
- `--camera-fps` 必须 ≥ 240；
- `--max-latency-ms` 必须满足 `0 < 值 <= 1000.0`（拒绝 `5000` 这类放宽配对窗口的值）。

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

每个主机跳变**只能**匹配「早于同极性下一个主机跳变时刻」的设备跳变，
因此设备漏边时前一个主机边沿不会跨边借用到后一个主机边沿的设备响应。
未配对数量会写进报告的 `unpaired_host_transitions` / `unpaired_device_transitions`。

### 检测阈值与 `--min-dwell-frames`

- `--threshold` 未给出时 `threshold_mode = "auto"`（阈值取序列全幅摆动的一半），
  给出时为 `"explicit"`；报告的 `threshold_value` 记录实际生效值。
- `--min-dwell-frames`（默认 2）是防抖窗口：一次跳变之后至少隔这么多帧才允许再记一次。
  **调大它会减少检测到的跳变数，从而直接降低样本量 `N`**；`N < 100` 会让结论变成
  `INSUFFICIENT_SAMPLES`。调小则可能把卷帘快门造成的半亮帧或抖动记成伪跳变。
  除非明确知道相机/面板特性，否则保持默认 2。

### 与靶调度表交叉校验（`--schedule-json`）

`target/optical-target.html` 的 `export schedule` 会导出
`deskmate.gate4a.optical-schedule.v1` JSON。把它传给 `--schedule-json` 后，
报告的 `schedule_check` 会记录声明跳变数、检测到的主机跳变数、`count_matches`
以及调度间隔 / 实测间隔的分位分布。检测数明显少于调度表通常意味着 ROI 压到 HUD
或相机丢帧，必须先排查再谈结论。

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
  `{"ts":…, "cpu_pct":…, "rss_kb":…}` JSON 列表。`ts` 可以是 ISO-8601 字符串
  （`2026-12-06T12:00:00Z` / `+08:00`）或**数值秒**时间戳；同一份日志必须统一格式。
  `memory_trend.rss_slope_kb_per_min` 按「相对首样本的经过秒数」做最小二乘再换算成
  KiB/min；时间戳缺失、无法解析、格式混杂或总跨度为 0 时该字段为 `null` 并在 `notes`
  写明原因，**绝不静默假定 1 sample/s**。

`rej=` / `backlog=` / `usbTimeout=` / `bulkErrors=` 是 `BridgeSession.cpp` 打印的
**自会话起的单调累加计数器**，所以每行都重复了整段历史。`drop_rate` 里的
`host_frames_rejected_total` / `host_frames_dropped_backlog_total` /
`host_write_timeouts_total` / `host_bulk_errors_total` 都按**增量求和**
（相邻行 `curr >= prev` 累加 `curr - prev`，`curr < prev` 视为重连复位并累加 `curr`），
例如 3 行 `rej=5,10,15` 的总量是 **15** 而不是 30。这些字段是**计数器终值/累计总量**，
不再对原始累计值计算 P50/P95（那只会描述计数器自身的增长）。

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
  `reason` 且不得携带样本；`real-optical-capture` 必须 `source_kind == "video"` 且带完整
  `video` 来源字段（`sha256` 64 位十六进制、`width`/`height`、`frame_count` 与
  `frame_count` 一致、`probed_camera_fps >= 240`、ROI 在画面内）；
  `synthetic-luminance-series` 必须 `gate_4a_qualifies == false` 且不得为 `PASS`；
  `epsilon_inputs` 必须存在且各物理项合法（`exposure_ms > 0` 且不超过一帧间隔、
  刷新率落在 `[24, 500]` Hz、`max_latency_ms` 在 `0 < 值 <= 1000`）；
  `threshold_mode` 必须是 `auto` / `explicit` 且与 `threshold_value` 一致。
- 浸泡记录：`EVALUATED` 必须 `duration_satisfied = true`。

完整操作顺序见 [RUNBOOK.md](./RUNBOOK.md)。
