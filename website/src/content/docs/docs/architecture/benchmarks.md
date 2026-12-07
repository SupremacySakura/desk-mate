---
title: 性能验证与浸泡实测
description: 自动化契约测试、Gate 0–4A 门禁状态，以及 Gate 4A 本机软件基线与未执行硬件门禁的诚实口径。
---

本页严格按仓库 `docs/verification-notes.md` 与 Gate 4A 证据报告的口径披露：**只写已实测的数据，并明确标注未覆盖的部分。**

## 1. 自动化契约测试（已通过）

### 共享 C++20 核心（`make test`）

`make test` 依次运行三个测试二进制，合计 **132 条 `PASS` 断言**（协议 25 / 会话 91 / 调度 16）：

| 测试二进制（源码） | `PASS` 断言数 | 覆盖范围 |
| --- | --- | --- |
| `deskmate-tests`（`core/tests/protocol_tests.cpp`） | 25 | 32 字节显式小端编解码、分片重组 / 乱序检测、长度与分片边界校验、非视频类型分片拒绝、音频等不支持类型安全丢弃、`testdata/golden/` 跨端 Golden Vectors 逐字节校验 |
| `deskmate-session-tests`（`core/tests/session_tests.cpp`） | 91 | 基于内存 `ByteIo` 与确定性 `ManualClock` 验证 `CLIENT_HELLO → STREAM_COMMITTED → 首 IDR` 握手、能力交集与 `proto_rev` 校验、`PREPARE` 幂等、运行中配置切换及超时回滚、`Pause/Resume`、1s / 3s 心跳失联、`0x05` 四时间戳校时、锁屏 / 睡眠 / 权限撤销独立降级状态及清理顺序 |
| `deskmate-scheduling-tests`（`core/tests/scheduling_tests.cpp`） | 16 | 控制 / 输入消息在视频分片边界插队调度、字节数与帧龄双阈值拥塞丢帧（完整 GOP 边界）、`REQUEST_IDR` 与 `recovery_id` 去抖复用、Last Good Frame 门控及 `STOPPING` 立即取消 |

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
| 双向 `0x05` 会话内交换 | Host 发起 RTT 7833 ns / 误差上界 3916 ns；Device 发起 RTT 2833 ns / 误差上界 1416 ns（均观测到估计） |

**证据边界**：以上仅为共享 C++20 核心的协议分片 / 调度 / 重组与校时软件耗时，**不含** USB AOA 真实 Bulk 吞吐与线上时序、VideoToolbox / Media Foundation 编码、HarmonyOS / Android 解码与渲染、面板响应与光子延迟。

## 3. 未执行项与证据边界（Gate 4A 现状）

以下状态与 `docs/verification-notes.md` 及 `probes/gate4a/records/local-software-baseline.json` 逐项一致；**未执行项不得据此宣称任何数值达标**：

| 项 | 状态 | 原因 | 影响 |
| --- | --- | --- | --- |
| 240fps+ 光学相对光子延迟 | `PENDING_HARDWARE_CAPTURE` | 未拍摄相机录像；`scripts/analyze_optical.py` 与 `target/optical-target.html` 已就绪，待真机 + 相机 | 光学延迟保持未评估，**不宣称任何光学延迟数值达标** |
| 1h 120Hz 浸泡稳定性 | `NOT_EVALUATED` | 未采集真机 1h 桥接日志 / 设备快照 / Host CPU + RSS | 仓库内不存在任何已入库的真机浸泡记录，本页不提供 1h 浸泡数据 |
| `gate_4a_conclusion` | `not_evaluated` | 上述两项未执行 | Gate 4A 不产生通过结论 |
| 设备侧分阶段耗时（`rxFps` / `renderFps` / `linkRttMs` / `decodeAvgMs`） | `not measured` | 仍需真机诊断快照（`probes/gate4a/scripts/analyze_soak.py`） | 真实 USB 链路、编码器与设备侧耗时不在本机软件基线覆盖范围内 |

### 分析与防伪造校验套件（已就绪）

- `probes/gate4a/scripts/analyze_optical.py`：光学采集分析器，按输入来源强制区分 `source_kind` 与 `evidence_class`；
- `probes/gate4a/scripts/analyze_soak.py`：浸泡日志分析器，用于后续真机诊断快照；
- `probes/gate4a/scripts/validate_records.py`：记录校验器，对任何 `real-optical-capture` 记录强制要求 `source_kind == "video"` 与完整 `video` 来源字段。

### 光学证据等级

`probes/gate4a/scripts/analyze_optical.py` 按输入来源强制区分 `source_kind` 与 `evidence_class`：

- 只有 `--video` 真实相机录像会输出 `source_kind: "video"` / `evidence_class: "real-optical-capture"` / `gate_4a_qualifies: true`，并写入真实录像来源（`sha256`、`width` / `height`、`probed_camera_fps >= 240`、`frame_count`、host / device ROI）；
- `--luminance-csv` / `--luminance-json` 一律为 `synthetic-luminance-series` / `gate_4a_qualifies: false`，即使数值落在通过区间也只会被降级为 `NON_AUTHORITATIVE_SYNTHETIC`，**永远不会产出权威 `PASS`**；
- `scripts/validate_records.py` 对任何 `real-optical-capture` 记录强制要求 `source_kind == "video"` 与完整 `video` 来源字段；
- 分析器与校验器两端都拒绝 `--exposure-ms <= 0`、超过一帧间隔的曝光、`[24, 500]` Hz 之外的刷新率与 `> 1000 ms` 的配对窗口。

## 相关文档

- 验证记录与真机排障总结：[docs/verification-notes.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/verification-notes.md)
- Gate 4A 运行手册：[probes/gate4a/RUNBOOK.md](https://github.com/SupremacySakura/desk-mate/blob/main/probes/gate4a/RUNBOOK.md)
- 证据模板：[probes/gate4a/evidence/TEMPLATE.md](https://github.com/SupremacySakura/desk-mate/blob/main/probes/gate4a/evidence/TEMPLATE.md)
