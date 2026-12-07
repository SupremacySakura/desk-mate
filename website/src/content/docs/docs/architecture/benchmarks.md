---
title: 性能验证与浸泡实测
description: 自动化契约测试、Gate 0–4A 门禁状态，以及 2026-12-07 1 小时双屏 120Hz 真机浸泡实测的诚实口径。
---

本页严格按仓库 `docs/verification-notes.md` 与 Gate 4A 证据报告的口径披露：**只写已实测的数据，并明确标注未覆盖的部分。**

## 1. 自动化契约测试（已通过）

### 共享 C++20 核心（`make test`）

- **协议测试（`core/tests/protocol_tests.cpp`，21 项）**：32 字节显式小端编解码、分片重组 / 乱序检测、长度与分片边界校验、非视频类型分片拒绝、音频等不支持类型安全丢弃、`testdata/golden/` 跨端 Golden Vectors 逐字节校验。
- **会话与生命周期测试（`core/tests/session_tests.cpp`，75 项）**：基于内存 `ByteIo` 与确定性 `ManualClock` 验证 `CLIENT_HELLO → STREAM_COMMITTED → 首 IDR` 握手、能力交集与 `proto_rev` 校验、`PREPARE` 幂等、运行中配置切换及超时回滚、`Pause/Resume`、1s / 3s 心跳失联、`0x05` 四时间戳校时、锁屏 / 睡眠 / 权限撤销独立降级状态及清理顺序。
- **调度与恢复测试（`core/tests/scheduling_tests.cpp`，15 项）**：控制 / 输入消息在视频分片边界插队调度、字节数与帧龄双阈值拥塞丢帧（完整 GOP 边界）、`REQUEST_IDR` 与 `recovery_id` 去抖复用、Last Good Frame 门控及 `STOPPING` 立即取消。

### macOS Host 端测试（`make -C apps/macos-host test`）

- **⌘Q 与应用菜单「退出 桌伴副屏」**：二者都调用 `terminate:`。未连接设备时退出不额外等待 5 秒采集清理；正在采集时先停采集，最多等待 5 秒。
- **应用包契约校验（`apps/macos-host/tests/contract.sh`）**：校验 `Info.plist` 元数据、CLI 参数合法性、必须链接框架（`libusb-1.0`、`ScreenCaptureKit`、`VideoToolbox`）、无探针 / 私有符号与密钥材料泄漏、禁止 AOA 退出阶段使用 `set_configuration`。
- **USB 桥接与多设备单元测试（`apps/macos-host/tests/usb_byte_io_test.cpp`，6 项）**：
  - `UsbByteIo` 写入超时部分发送进度保留与后缀续传；
  - `UsbByteIo` 读取超时进度保留；
  - 闲置 USB IN 轮询不饿死 60 fps 视频发送；
  - 调度器在 288 KiB 关键帧场景维持 120 fps；
  - 单设备拉黑与显式断开策略；
  - **多设备并发链路（`DeviceLink`）隔离**：策略拉黑 / `dm_bridge_disconnect_link` 按链路精准断开互不干扰、按 `link_id` 隔离视频与输入队列、基于 `port_path` 区分无序列号并发设备身份。

## 2. 正式硬件门禁探针状态（`probes/`）

| 门禁 | 关注范围 | 状态 |
| --- | --- | --- |
| **Gate 0** | HiDPI 虚拟屏创建、锁屏 / 睡眠清理、Developer ID 签名与公证 | 探针 `make test` 通过；Developer ID 公证分发尚未执行 |
| **Gate 1** | USB AOA 直连拓扑（非 Hub）、持续双向吞吐、拔线重连与后台冻结注入 | 完成真机 AOA 重枚举、双向 Bulk 与 `eventfd` 唤醒实测；因实测经 USB 2.1 Hub，正式基准结论记为 `NOT EVALUATED` |
| **Gate 2A / 2B** | USB Network Fallback（NCM / ECM）备选通道 | Gate 2A 探针校验通过；AOA 主路线已跑通，Plan B（Gate 2B）标记为 `wontfix` |
| **Gate 3** | `AVCodec` 低延迟、Flush / Reset、Last Good Frame 独立基准探针 | 已完成 640×360 解码与冻结恢复记录；Annex-B 硬解已在产品端跑通 |
| **Gate 4A** | 跨端四时间戳与 240fps+ 高速摄影光学延迟基线 | 本机软件基线已真实执行并落盘；240fps 光学采集仍为 `PENDING_HARDWARE_CAPTURE`，整体结论维持 `NOT EVALUATED` |

### Gate 4A 软件基线（本机真实执行）

记录：`probes/gate4a/records/local-software-baseline.json`（`evidence_class: real-local-software-measurement`），校验 `PASS`。
环境：Apple M4 / macOS 27.3 / arm64。

| 项 | 实测 |
| --- | --- |
| 12 KiB 分片策略下 40 KiB P 帧端到端软件耗时（60 / 90 / 120 Hz，4 分片） | P50 0.0077–0.0078 ms、P95 0.0083–0.0084 ms、P99 0.0087–0.0094 ms |
| 12 KiB 分片策略下 600 KiB VBV 封顶 IDR（49 分片）端到端软件耗时 | P50 0.1005–0.1017 ms、P95 0.1049–0.1068 ms、P99 0.1129–0.1164 ms |
| `HostSession → DeviceSession` 会话级交付（同上两种帧型） | P50 0.0077–0.0983 ms、P95 0.0079–0.1018 ms、P99 0.0086–0.1109 ms，360 / 360 帧载荷逐字节校验通过 |
| 纯软件流水线吞吐（内存 `ByteIo`，非线上） | 35–43 Gbps |
| `0x05` 四时间戳校时（对称 2 ms / 2 ms） | RTT 4.000 ms、误差上界 `RTT/2` = 2.000 ms、偏移误差 P95 0.000 ms |
| `0x05` 四时间戳校时（不对称 2 ms / 6 ms） | RTT 8.000 ms、误差上界 4.000 ms、偏移误差 P95 2.000 ms（上界覆盖） |

**证据边界**：以上仅为共享 C++20 核心的协议分片 / 调度 / 重组与校时软件耗时，**不含** USB AOA 真实 Bulk 吞吐与线上时序、VideoToolbox / Media Foundation 编码、HarmonyOS / Android 解码与渲染、面板响应与光子延迟。

## 3. 1 小时双屏 120Hz 真机浸泡（2026-12-07）

- **Run ID**：`20261207-093043-gate4a-soak-120hz`
- **时间**：`2026-12-07 09:33:02` – `10:33:02`（`+08:00`），稳态浸泡窗口 `3600.01 s`
- **子记录**：`soak.json`（MatePad）与 `soak-oppo.json`（OPPO）均为 `EVALUATED`，`validate_records.py` 均为 `PASS`
- **Gate 4A 整体结论**：**`NOT EVALUATED`**（不主张 Gate 4A 关闭）

### 冻结环境

| 项 | 实测值 |
| --- | --- |
| 主机 | `Apple M4`（10 核 / 16 GiB）· `macOS 27.3`（`26C5056a`）· 桌伴副屏 `v1.16.0`（PID `73221`） |
| 主测设备 | `HUAWEI MatePad Pro 12.2`（AOA 下 IOUSB 识别为 `HISILICON / HDC Device`，`vid=0x18d1 / pid=0x2d00`） |
| 并发设备 | `OPPO / SDM660-MTP _SN:B8F4D9BE`（`vid=0x18d1 / pid=0x2d00`） |
| Host 显示器 | 内建 `Color LCD` `2560x1664`；副屏 1 `2800x1840`（`1400x920 @ 120.00Hz`，Mirror Off）；副屏 2 `2152x1080`（`1076x540 @ 60.00Hz`，Mirror Off） |
| USB 拓扑 | MatePad：`Bridgesil USB3.2 Hub` → `GenesysLogic USB3.1 Hub` → `HDC Device`，`Device Speed = 3`，`UsbLinkSpeed = 5000000000`（5 Gbps）；OPPO：`Bridgesil USB2.1 Hub` → `GenesysLogic USB2.1 Hub` → 设备，`Device Speed = 2`，`UsbLinkSpeed = 480000000`（480 Mbps） |
| Reference Link（直连，无 Hub / 扩展坞） | **`no`** |

### Host 传输与队列指标（累加器为 3600 s 增量）

**MatePad Pro 12.2（`[link 7]`，`hevc 2800x1840@120`）**

- 总发送 `407,419 / 408,057` 帧，`tx = 16,824,492,304 B`（`16.82 GB` / `15.67 GiB`，全时段均速率 `37.43 Mbps`），`rx = 368,006 B`
- `host_pending_video_bytes`：P50 `0 B`、P95 `422,662 B`、P99 `611,484 B`、max `1,115,670 B`
- 累加错误计数器：`backlog = 0`、`usbTimeout = 0`、`bulkErrors = 0`、`encDrop = 0`
- `rej` 累计增量 `638`（`idr = 618`、`inv = 20`、`oth = 0`），占提交帧 `0.156%`；核对全部 `205` 次 `rej` 增长窗口，**100% 与编码 / 会话 `kf` 关键帧恢复跳变并发**（全程 `kf` 增量 `573`），未伴随断链或 USB 超时

**并发 OPPO（`[link 10]`，`hevc 2152x1080@60`）**

- 总发送 `200,353 / 200,361` 帧，`tx = 2,292,125,049 B`（`2.29 GB` / `2.13 GiB`，均速率 `5.10 Mbps`），`rx = 365,808 B`
- `host_pending_video_bytes`：P50 `0 B`、P95 `0 B`、P99 `0 B`、max `10,698 B`
- 累加错误计数器：`backlog = 0`、`usbTimeout = 0`、`bulkErrors = 0`、`encDrop = 0`、`rej = 8`（`idr = 8`、`inv = 0`、`oth = 0`，同样与 `kf` 跳变重合，占比 `0.0040%`）

**明确不含**：设备端 `linkRttMs`、`decodeAvgMs`、`rxFps`、`renderFps`、`batteryLevel` 全部为 `not captured`。

### 采集 / 编码帧率、码率与帧间隔（`telemetry-breakdown.json`）

| 窗口 | 样本 | 瞬时 fps P50 / P95 / P99 / mean | 5s 窗 win | bitrate P50 / P95 / P99 / mean | `gapMs.avg` P50 / P95 |
| --- | --- | --- | --- | --- | --- |
| MatePad 全 3600 s | `N = 1679` | `116.0 / 120.0 / 121.0 / 113.45` | `116.8 / 117.8 / 118.5 / 113.44` | `46.2 / 58.9 / 62.1 / 37.25 Mbps` | `8.6 / 10.3 ms` |
| MatePad TestUFO 满载段 `09:37:16–10:33:01` | `N = 1561` | `116.0 / 120.0 / 121.0 / 114.24` | mean `114.25`（`min=47.4, max=119.2`） | `47.7 / 59.1 / 62.3 / 39.02 Mbps`（峰值 `66.6 Mbps`） | `8.6 / 10.1 ms` |
| OPPO TestUFO 满载段 `09:37:16–10:33:01` | `N = 1561` | `60.0 / 62.0 / 62.0 / 59.47` | `60.0 / 60.0` | `5.1 / 7.6 / 8.3 / 5.39 Mbps` | `16.7 / 17.2 ms` |

`gapMs.max` P50 / P95 / max = `14.4 / 53.5 / 203.4 ms`（MatePad 全窗口）。

### 稳定性与 Host 资源

- **时长**：`required = 3600.0 s`，`observed = 3600.01 s`（`duration_satisfied = true`）
- **断链 / 重连次数**：**`0`**（3600 s 窗口内无新 `claimed interface`，无 `detached` / `disconnected` / `error:`，结束时进程仍在运行）
- **Host 流状态占比**：`1.0`（MatePad `720/720`、OPPO `720/720` 样本均为 `streaming`）
- **Host CPU（双屏并发总占用，`N = 361`）**：P50 / P95 / P99 / max = `22.9% / 30.0% / 32.7% / 35.1%`
- **RSS（KiB）**：首 `108,768` / 末 `146,160` / 中位 `65,664` / 峰值 `154,336`；线性斜率 `+989.846008 KiB/min`；每 10 分钟分段中位数 `57,216 → 56,336 → 60,352 → 69,264 → 104,784 → 110,848`
- **负载**：`09:33:02` 起进入稳态采集；`09:37:15` 起两块副屏均挂上 TestUFO 持续高帧动态负载（约 `55.8 min` / `3341 s`）。`[link 10]` 在启动 TestUFO 前的静止期（`09:33:02`–`09:36:48`）按设计发生 82 次 `capture stalled`（屏幕无变化降帧），开启 TestUFO 后降为 `0`；`[link 7]` 全程 `stalled = 0`。

### 复核结论

在真实硬件负载下已证明：**macOS Host v1.16.0 通过 5Gbps USB 3.0 Hub 同时驱动 `2800x1840@120`（MatePad）+ `2152x1080@60`（OPPO）持续满载 1 小时（累计发送 19.12 GB / 607,772 帧），零断链、零 USB 超时、零 USB Bulk 错误、零 backlog 丢帧、零编码丢帧**，Host 流状态 100% 保持 `streaming`。

## 4. 未执行项与证据边界

| 项 | 状态 | 原因 | 影响 |
| --- | --- | --- | --- |
| 240fps 光学采集 | `PENDING_HARDWARE_CAPTURE` | 本轮未拍摄相机录像 | 光学延迟保持未评估，**不宣称任何光学延迟数值达标** |
| 设备侧快照（`rxFps` / `renderFps` / `linkRttMs` / `decodeAvgMs`） | `not captured` | AOA 模式下有线 `hdc` 断开且 HarmonyOS 端无自动落盘 JSON 导出 | 仅完成 Host 侧 1h 浸泡统计；`drop_rate.from_counters_pct` 为 `null` |
| 直连 Reference Link（无 Hub / 扩展坞） | `no` | 设备接口受限，通过 USB 3.0 Hub 5Gbps 实测 | `Reference Link` 记为 `no` |

### 光学证据等级

`probes/gate4a/scripts/analyze_optical.py` 按输入来源强制区分 `source_kind` 与 `evidence_class`：

- 只有 `--video` 真实相机录像会输出 `source_kind: "video"` / `evidence_class: "real-optical-capture"` / `gate_4a_qualifies: true`，并写入真实录像来源（`sha256`、`width` / `height`、`probed_camera_fps >= 240`、`frame_count`、host / device ROI）；
- `--luminance-csv` / `--luminance-json` 一律为 `synthetic-luminance-series` / `gate_4a_qualifies: false`，即使数值落在通过区间也只会被降级为 `NON_AUTHORITATIVE_SYNTHETIC`，**永远不会产出权威 `PASS`**；
- `scripts/validate_records.py` 对任何 `real-optical-capture` 记录强制要求 `source_kind == "video"` 与完整 `video` 来源字段；
- 分析器与校验器两端都拒绝 `--exposure-ms <= 0`、超过一帧间隔的曝光、`[24, 500]` Hz 之外的刷新率与 `> 1000 ms` 的配对窗口。

### 本轮实测发现的 3 个待关注项

1. **macOS GUI 启动下 `NSLog` 脱敏**：`AppControllerBridge.swift` 使用 `NSLog("DeskMate bridge: %@", ...)`，直接双击 `.app` 启动时统一日志会把状态串脱敏为 `<private>`，必须从终端重定向 `stderr` 重启并重新在平板点「允许 USB 配件」后才能采到明文桥接日志。
2. **`analyze_soak.py` 缺乏 `--link-id` 过滤**：同一 Host 并发连接多台设备时会把所有 `[link N]` 混合解析，导致状态占比或递增计数器复位判定错乱；本次通过人工预处理拆分为单链路日志规避。
3. **设备端可观测性与 Host RSS 缓升**：HarmonyOS 端 `device_engine.cpp` 仅向 `hilog` 输出 `key=value` 文本而非 JSON 快照，且 AOA 断开有线 `hdc` 后无法直读；同时 Host 进程 RSS 在第 20–60 分钟从约 56 MiB 缓升至约 146 MiB（斜率 `+989.85 KiB/min`，峰值 154 MiB），建议后续在 P1 阶段定位原因。

## 相关文档

- 验证记录与真机排障总结：[docs/verification-notes.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/verification-notes.md)
- Gate 4A 运行手册：[probes/gate4a/RUNBOOK.md](https://github.com/SupremacySakura/desk-mate/blob/main/probes/gate4a/RUNBOOK.md)
- 证据模板：[probes/gate4a/evidence/TEMPLATE.md](https://github.com/SupremacySakura/desk-mate/blob/main/probes/gate4a/evidence/TEMPLATE.md)
