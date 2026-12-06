# Gate 4A 运行手册（240fps 光学拍摄 + 软件分阶段打点 + 1h 浸泡）

本手册只描述**真机 / 相机**部分的执行顺序。本机可执行的软件基线见
[README.md](./README.md)（`make -C probes/gate4a test` / `bench`）。

铁律：**没有真实相机录像就不得写任何光学延迟数字**。没有真机 1h 浸泡日志就不得写
任何浸泡稳定性数字。缺失项一律填 `PENDING_HARDWARE_CAPTURE` / `NOT_EVALUATED`。

---

## 0. 冻结环境

记录到 `evidence/<run-id>/environment/`（原始文件 + `SHA256SUMS`）：

```sh
RUN=evidence/$(date +%Y%m%d-%H%M%S)-gate4a
mkdir -p "$RUN/environment"
sw_vers > "$RUN/environment/sw-vers.txt"
uname -a > "$RUN/environment/uname.txt"
sysctl -n machdep.cpu.brand_string hw.ncpu hw.memsize > "$RUN/environment/sysctl.txt"
system_profiler SPDisplaysDataType > "$RUN/environment/displays.txt"
system_profiler SPUSBDataType -json > "$RUN/environment/usb.json"
shasum -a 256 "$RUN"/environment/* > "$RUN/environment/SHA256SUMS"
```

设备侧（HarmonyOS）：

```sh
HDC=/Applications/DevEco-Studio.app/Contents/sdk/default/openharmony/toolchains/hdc
"$HDC" list targets
"$HDC" -t <serial> shell param get const.product.model
"$HDC" -t <serial> shell param get const.ohos.fullname
"$HDC" -t <serial> shell hidumper -s RenderService -a screen
```

没有实际读到的字段写 `not captured`，**不得补猜**。

---

## 1. 240fps 光学延迟采集

### 1.1 硬件与摆位

1. 相机固定 ≥ 240fps（推荐 240 / 480 / 1000fps），关闭自动曝光与降噪，手动快门
   （推荐 `1/1000 s` 或更快；快门时间要写进 `--exposure-ms`）。
2. 相机同时拍到 **Host 显示器上的靶 ROI** 与 **平板屏幕上的同一靶 ROI**。两块屏必须
   在同一画面内，且两块 ROI 都不能被反光、摩尔纹或 HUD 文字遮挡。
3. Host 侧用浏览器全屏打开靶（零依赖，可离线）：

   ```sh
   open -a "Google Chrome" probes/gate4a/target/optical-target.html
   # 或 Safari；进入全屏（⌃⌘F），按空格或点 start
   ```

   靶会按确定性种子生成默认 120 次跳变（可在页面右下角改 `transitions` / `seed`，
   **不得小于 100**），并拒绝与 60/120/240 Hz 谐波对齐的间隔。点 `export schedule`
   导出 `gate4a-optical-schedule-seed<seed>.json`，保存到 `$RUN/`。

4. 设备侧把同一靶图案铺满副屏（扩展副屏模式下把浏览器窗口全屏放到虚拟副屏）。
   靶的跳变由 Host 采集 → 编码 → USB → 解码 → 渲染，所以设备侧出现同一跳变就是
   端到端相对光子延迟的观测点。

5. 建议一次录像覆盖全部跳变：120 次 × 平均 ~225ms ≈ 27 s，再留 3 s 余量。

### 1.2 录像

```sh
# 相机侧按机型导出 .mp4 / .mov；把它放到：
cp /path/to/camera/C0012.MP4 "$RUN/capture.mp4"
ffprobe -hide_banner -select_streams v:0 \
  -show_entries stream=avg_frame_rate,r_frame_rate,width,height \
  -of default=nw=1 "$RUN/capture.mp4" | tee "$RUN/environment/ffprobe.txt"
```

`avg_frame_rate` 必须 ≥ 240；低于 240fps 的录像 **不能**用于 Gate 4A 光学判定
（校验器会直接拒绝）。

### 1.3 选 ROI

用任意工具取一帧，把主机侧靶块和设备侧靶块的像素矩形读出来（`x,y,w,h`）：

```sh
ffmpeg -hide_banner -loglevel error -i "$RUN/capture.mp4" \
  -vf "select=eq(n\,300)" -vframes 1 "$RUN/frame-300.png"
open "$RUN/frame-300.png"
```

ROI 必须是**平坦的纯色块内部**，不要压到边框、灰度参考块或 HUD 文字。

### 1.4 分析

```sh
python3 probes/gate4a/scripts/analyze_optical.py \
  --video "$RUN/capture.mp4" \
  --host-roi 120,180,260,260 \
  --device-roi 1400,200,260,260 \
  --camera-fps 240 \
  --exposure-ms 1.0 \
  --host-refresh-hz 60 \
  --device-refresh-hz 120 \
  --device-response-ms 0.0 \
  --max-latency-ms 250 \
  --schedule-json "$RUN/gate4a-optical-schedule-seed20261130.json" \
  --json-out "$RUN/optical.json" \
  --markdown-out "$RUN/optical.md"
```

读结果：

- `paired_samples` 必须 ≥ 100，否则结论是 `INSUFFICIENT_SAMPLES`，**不得**改成通过。
- `source_kind` 必须是 `video`、`evidence_class` 必须是 `real-optical-capture`、
  `gate_4a_qualifies` 必须是 `true`，并且 `video` 字段里要有真实的 `sha256`、
  `width`/`height`、`probed_camera_fps >= 240`、`frame_count` 与 ROI 坐标。
- `verdict` 为 `INCONCLUSIVE` 时，按 ADR 0007 必须用**更高帧率相机或光电二极管**复测，
  不能靠放宽 `--exposure-ms` / 刷新率参数把结论凑成 `PASS`。
- `unpaired_host_transitions` / `unpaired_device_transitions` 明显非零时，先排查设备漏边
  或 ROI 遮挡；配对不会跨同极性主机边沿借用设备响应，漏边只会减少 N。
- 与靶导出的调度表交叉校验（`--schedule-json`）：`schedule_check.count_matches` 应为
  `true`，`detected_host_transitions` 应等于 `declared_transitions`；
  若检测到的跳变数明显少于调度表，先检查 ROI 是否压到 HUD 或相机是否丢帧。

参数护栏（分析器与校验器都会拒绝，改参数凑不出 `PASS`）：

- `--exposure-ms` 必须 `> 0` 且不超过一个相机帧间隔（`1000 / camera_fps`）；
- `--host-refresh-hz` / `--device-refresh-hz` 必须落在 `[24, 500]` Hz；
- `--camera-fps` 必须 ≥ 240；
- `--max-latency-ms` 必须 `0 < 值 <= 1000.0`；
- `--min-dwell-frames`（默认 2）是防抖窗口：**调大它会减少检测到的跳变数、降低 N**，
  `N < 100` 直接变成 `INSUFFICIENT_SAMPLES`；调小可能把卷帘快门半亮帧记成伪跳变。
  除非明确知道相机 / 面板特性，否则保持默认 2。

### 1.5 无 ffmpeg 的确定性复算路径

先把 ROI 亮度抽成 CSV（`frame,host,device`），之后任何人都能在无 ffmpeg 的机器上复算：

```sh
python3 probes/gate4a/scripts/analyze_optical.py \
  --luminance-csv "$RUN/luma.csv" --camera-fps 240 \
  --exposure-ms 1.0 --host-refresh-hz 60 --device-refresh-hz 120 \
  --json-out "$RUN/optical.json" --markdown-out "$RUN/optical.md"
```

> **注意**：这条路径的 `source_kind` 是 `luminance-csv`、
> `evidence_class` 是 `synthetic-luminance-series`、`gate_4a_qualifies` 是 `false`，
> 即使数值落在通过区间，`verdict` 也只会被降级为 `NON_AUTHORITATIVE_SYNTHETIC`，
> **永远不会产出 Gate 4A 的权威 `PASS`**。正式结论必须回到 1.4 的 `--video` 路径。

---

## 2. 软件分阶段打点

本机软件基线（真实执行，随时可重跑）：

```sh
make -C probes/gate4a bench
python3 probes/gate4a/scripts/validate_records.py \
  probes/gate4a/records/local-software-baseline.json
```

它覆盖 60 / 90 / 120 Hz × {40 KiB P 帧, 600 KiB VBV 封顶 IDR} 的分片 / 调度 / 重组
端到端软件耗时与吞吐，以及 `0x05` 四时间戳校时在对称 / 不对称时延与漂移下的
偏移 / RTT / 漂移 / `RTT/2` 误差上界。**不含** USB、编码、解码、渲染与光学项。
其中 `kVbvCapBytes = 600000` 是**标称 ~600 KiB 的单帧码控预算上限**
（600 000 B / 12 288 B = 48.8 → 49 分片），不是精确的 600 KiB（614 400 B）。

真机分阶段耗时来自设备诊断快照与 Host 桥接日志，用第 3 节的解析器汇总。

---

## 3. 1h 120Hz 浸泡

### 3.1 采集

1. 设备与 Host 直连（不经过 Hub / 扩展坞），协商 120Hz。
2. Host 侧把桥接日志与 CPU/RSS 采样落盘（每 5 秒一行桥接状态 + 每 10 秒一次采样）：

   ```sh
   # 桥接日志：产品已按 5 秒一行输出 state=… rx=… tx=… frames=… bulkErrors=…
   # 直接把终端输出重定向到文件即可
   ./build/桌伴副屏.app/Contents/MacOS/DeskMate 2>&1 | tee "$RUN/host-bridge.log"
   ```

   另开一个终端采样 CPU/RSS：

   ```sh
   PID=$(pgrep -f 'DeskMate' | head -1)
   while :; do
     printf '%s cpu=%s%% rss=%sKB\n' "$(date -Iseconds)" \
       "$(ps -o %cpu= -p "$PID" | tr -d ' ')" \
       "$(ps -o rss= -p "$PID" | tr -d ' ')"
     sleep 10
   done | tee "$RUN/host-cpu-rss.log"
   ```

3. 设备侧每 5 秒抓一次诊断快照（HarmonyOS）：

   ```sh
   "$HDC" -t <serial> shell "hilog -x | grep -i deskmate" > "$RUN/device-hilog.log"
   # 或应用内诊断 JSON 快照（rxFps / fps / dropRatePct / bitrateMbps /
   # linkRttMs / decodeAvgMs / batteryLevel + framesReceived / decoderRendered /
   # framesDropped / decoderDropped / rxBytes）按行写入 device-snapshots.json
   ```

4. 跑满 3600 秒。**不足 1h 的数据不得写成 1h 浸泡结论。**

### 3.2 汇总

```sh
python3 probes/gate4a/scripts/analyze_soak.py \
  --host-log "$RUN/host-bridge.log" \
  --device-log "$RUN/device-snapshots.json" \
  --cpu-log "$RUN/host-cpu-rss.log" \
  --required-seconds 3600 \
  --observed-seconds 3600 \
  --json-out "$RUN/soak.json" \
  --markdown-out "$RUN/soak.md"
```

重点看：

- `state` 是否为 `EVALUATED`（`duration_satisfied` 必须为 true）；
- `metrics.rx_fps` / `metrics.render_fps` 的 P50 / P95 是否贴近 120；
- `drop_rate.from_counters_pct` 与 `drop_rate.reported_p95_pct`；
- `drop_rate.host_frames_rejected_total` / `host_frames_dropped_backlog_total` /
  `host_write_timeouts_total` / `host_bulk_errors_total` 是**计数器累计总量**（按增量求和，
  `curr < prev` 视为重连复位），不是每行相加；不要期待它们有 P50/P95。
- `memory_trend.rss_slope_kb_per_min`（持续增长说明有泄漏）；
- `fps_stability.host_state_streaming_ratio`（应为 1.0）。

`--cpu-log` 的 `ts` 必须是 ISO-8601 字符串或**数值秒**，且整份日志格式统一；
时间戳缺失 / 无法解析 / 格式混杂 / 跨度为 0 时 `rss_slope_kb_per_min` 为 `null`
并在 `notes` 写明原因（不会静默假定 1 sample/s）。

---

## 4. 写证据

1. 复制 `evidence/TEMPLATE.md` 到 `$RUN/REPORT.md` 并逐项填写。
2. 生成校验文件：

   ```sh
   shasum -a 256 "$RUN"/* > "$RUN/SHA256SUMS"
   ```

3. 校验记录：

   ```sh
   python3 probes/gate4a/scripts/validate_records.py "$RUN/optical.json"
   python3 probes/gate4a/scripts/validate_records.py "$RUN/soak.json"
   ```

4. 未执行项填 `PENDING_HARDWARE_CAPTURE` / `NOT_EVALUATED` 并写明原因。
   **不要**把多个部分记录拼成一个没有真实 `passed` 证据的 Gate 4A 结论。

---

## 5. 未执行项清单模板

| 项 | 原因 | 影响 |
| --- | --- | --- |
| 240fps 光学采集 | 无相机 / 未拍摄 | 光学延迟保持 `PENDING_HARDWARE_CAPTURE` |
| 1h 120Hz 浸泡 | 无真机 / 未跑满 1h | 浸泡稳定性保持 `NOT_EVALUATED` |
| 真实 USB Bulk 吞吐 | 未接 Reference Link | 软件基线不含线上时序 |
| 编码 / 解码 / 渲染分阶段耗时 | 需真机诊断快照 | 只能由 `analyze_soak.py` 从设备快照读取 |
