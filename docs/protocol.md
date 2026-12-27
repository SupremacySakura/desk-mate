# DeskMate 协议与共享核心规范

DeskMate 是 macOS / Windows Host 与 HarmonyOS NEXT / Android Client 之间的有线 Extended Display、系统音频路由与反向输入项目。本文档描述四端统一 Rust 核心 `deskmate-protocol` / `deskmate-transport`（`rust/crates/`，替代已退役删除的 C++ `core/` 与 `apps/common/`）实现的 V1 线缆格式、Session 状态机与调度契约；线值与历史 Golden Vectors 保持字节级兼容。

## 当前范围

- 显式小端序列化的 32 字节协议头与 V1 消息类型（Video / Audio / Input / Control / Clock）。
- 流式拆包、粘包处理，以及在任何载荷分配前的头部与长度校验。
- 视频分片重组（最多 255 片）、分片乱序补齐、帧序号不连续检测和 Recovery IDR 前缀。
- 双向音频路由（48 kHz S16LE PCM，支持 Host → Device 系统音频下行与 Device → Host 置位 `kAudioFlagUplinkMic` 的麦克风上行）、控制、输入与校时消息的非分片约束；未知顶层类型被明确拒绝并丢弃。
- 基于 `ByteIo` 接缝的 Host/Device 控制回声与测试视频端到端契约测试。
- Host/Device 从 `CLIENT_HELLO` 到 `STREAM_COMMITTED` 和首个匹配 Stream Epoch
  的 IDR 的两端握手状态机。
- 编码器、像素格式和分辨率的双方能力交集协商；空交集与 `proto_rev` 不匹配会
  返回明确错误并终止 Session。
- 可注入的单调时钟与内存测试时钟；双方各握手阶段的 2 秒超时无需真实 sleep。
- PREPARE 幂等、非破坏性边界、COMMIT 失败、`DISPLAY_ERROR` 和首帧超时的确定性
  契约测试。
- Host 暂停立即停止采集/编码与输入意图，Device 返回 `PAUSE_ACK`；恢复通过新的
  `config_id` 重新执行 `PREPARE/READY/COMMIT/COMMITTED`。
- 1 秒心跳与 3 秒无有效消息失联检测，全部由可注入时钟驱动，不依赖真实 sleep。
- `STREAMING` 中的运行配置切换在成功提交前保留旧流；失败或超时回退，重复
  `config_id` 幂等。
- 0x05 四时间戳双向交换（支持 Host 与 Device 双向发起）估算对端时钟偏移、链路 RTT、漂移与误差上界。
- 锁屏、睡眠、录屏权限撤销、辅助功能权限撤销和 `DISPLAY_ERROR` 各自公开独立的
  降级状态；Pause Grace Timeout 限制为 30–60 秒。
- Surface Lease 代际与引用计数、FD 单所有权，以及
  `STOPPING → 拒绝新工作 → 取消 I/O → 排空回调 → 释放` 的可观察契约。
- `HostSendScheduler` 的控制消息优先发送、已开始分片完整发送、拥塞时只丢弃新
  keyframe 之前的旧 GOP 未开始帧，以及未发送帧超龄后的恢复请求。
- `DeviceRecoveryGate` 的 Recovery Epoch、150 ms 同周期重试与 Last Good Frame
  门控；旧 GOP 的 P 帧不会进入解码器。恢复 IDR 会同时写入标志位和 4 字节小端
  `recovery_id` 前缀，调度器的两条入队路径都不会静默吞掉恢复请求。
- 重定向到新 Stream Epoch 时，解码器会丢弃候选流尚未完成的包并重新同步到下一个
  合法头部边界，不会把候选流的残留字节拼进旧流关键帧。
- 锁屏是覆盖握手、重配与 Streaming 的持久状态：任一阶段锁屏都会阻止采集/输入
  意图，且 `resume()` 返回 `DisplayUnavailable`；Device 在首个 IDR 前也接受 Pause。
- 回滚保留旧流并重新等待旧流 IDR；失败的候选 `config_id` 迟到的 ACK 会被忽略，
  不会打断后续重配或让 Device 对已回滚候选再发最终确认。
- Basic Input 的 28 字节显式小端载荷（触点/滚动/按键、归一化坐标与主键位）；
  Device 只在 `Streaming` 发送，Host 只在 `Streaming` 且输入意图有效时交付，
  陈旧 Stream Epoch 或锁屏后的输入不会进入注入队列。
- 合法与非法 golden vectors。

上述能力是 Host 侧共享核心与确定性契约测试；真实 USB 吞吐、编码器行为、
AVCodec Flush/重建、Surface 保留和光学延迟仍需对应 Verification Gate 的真机证据。

## 构建与测试

环境要求：支持 C++20 的 `clang++` 与 GNU Make。共享核心没有第三方依赖，也不需要
CMake。

```sh
make test
```

`make` 会生成共享静态库 `build/libdeskmate-protocol.a`、协议测试程序
`build/deskmate-tests`、Session 测试程序 `build/deskmate-session-tests` 和
调度测试程序 `build/deskmate-scheduling-tests`。`make lib` 只生成静态库。

也可以分别运行测试：

```sh
./build/deskmate-tests testdata/golden
./build/deskmate-session-tests
./build/deskmate-scheduling-tests
```

当前主机套件为协议 29 项、Session 110 项、调度 18 项，共 157 项；全部使用内存
`ByteIo` 与 `ManualClock`，不依赖真实 sleep、USB 设备或编解码器。

清理构建产物：

```sh
make clean
```

## 目录

```text
rust/crates/deskmate-protocol/src/
  protocol.rs           线上类型、头部/包/控制载荷编码与基础校验
  message_stream.rs     流式包解码、视频重组与协议事件
  session.rs            会话公共类型、状态、结果与配置
  host_session.rs       Host 握手、能力协商与对端状态机
  device_session.rs     Device 握手与对端状态机、输入/文本/剪贴板接口
  scheduler.rs          控制/视频优先发送、GOP 边界丢弃与恢复请求
  io.rs / lifecycle.rs  ByteIo/MonotonicClock 接缝与恢复门禁/时钟工具
tests/cpp/ 与 rust/crates/deskmate-protocol/tests/   协议、会话与恢复契约测试
testdata/golden/        独立生成的合法/非法线上 Golden 字节向量
```

`MessageStreamDecoder::feed` 接受任意切分的字节块并返回以下事件：

- `Message`：完整的控制、输入或校时消息。
- `VideoFrame`：完整重组的一帧视频；分片元数据来自原包头，载荷长度被归一化为
  整帧长度。
- `RejectedMessage`：可安全丢弃的单包错误，例如不支持类型、陈旧 Session 或流代际、
  分片重复/乱序/不连续。连接仍可继续。
- `StreamError`：无法继续可靠定界的致命错误。解码器进入 `failed()` 状态；调用方
  必须丢弃当前流状态并重连或显式 `reset()`，不得扫描后续字节猜测包边界。

## Session API

`session.hpp` 提供 `HostSession` 与 `DeviceSession`。构造时注入同一个
`ByteIo` 接缝的一对方向端和 `MonotonicClock`；`start()` 启动本地阶段，
`pump()` 非阻塞读取到 `WouldBlock` 并刷新待写字节。调用方交替 `pump()` 两端，
通过公开的 `state()`、`failure()`、`negotiated_stream()`、`peer_platform()` 和
`DeviceSession::take_video_frames()` 观察结果；设备端可在
`DeviceSessionConfig::client_platform` 中声明自身系统平台并在 `CLIENT_HELLO` 中随握手精确上报。

生产适配层负责用 CSPRNG 生成非零 `HostSessionConfig::video_stream_id` 和
`DeviceSessionConfig::session_nonce`；随机标识只用于筛选陈旧消息，不作认证。

```cpp
deskmate::protocol::SteadyClock clock;
deskmate::protocol::HostSession host(host_io, clock, host_config);
deskmate::protocol::DeviceSession device(device_io, clock, device_config, &boundary);

host.start();
device.start();
host.pump();
device.pump();
// Host 在 state() == Streaming 后发送首个 keyframe。
```

状态顺序：

| Host | Device |
| --- | --- |
| `AwaitingClientHello` | `AwaitingPrepare` |
| `AwaitingReady` | `AwaitingCommit` |
| `AwaitingCommitted` | `AwaitingFirstIdr` |
| `Streaming` | `Streaming` |

建立 Session 后，Host 通过 `pause()`、`resume()`、`reconfigure()`、
`request_clock_sync()` 和 `handle_host_event()` 驱动暂停、运行配置切换、校时和
macOS 系统事件；Device 亦可在 `Streaming` 阶段通过 `request_clock_sync()`
主动发起双向校时探测，并通过 `clock_estimate()` 读取最近一次链路 RTT 与偏移估算。
`request_stop()` 只进入 `Stopping`；所有已提交回调排空后由
`complete_stop()` 进入 `Stopped`，或使用同步便捷方法 `stop()`。`VideoState` 与
`InputState` 分别表达锁屏、睡眠、录屏权限、辅助功能权限和显示错误的降级结果。

同链路软重连与主动断开由核心层统一定义：

- **同链路软重连**：Device 侧调用 `DeviceSession::request_reconnect()` 会丢弃未开始发送的陈旧出站包、发送 `PROTOCOL_ERROR(PeerReconnect=20)` 通知对端并以 `SessionFailure::PeerReconnect` 终止当前 Session；对端（无论处于 `Streaming`、`Reconfiguring` 还是重配等待首帧 `AwaitingFirstIdr`）收到 `PeerReconnect` 后都会直接以 `PeerReconnect` 终止当前 Session 而非执行配置回滚。外层传输适配层通过 `should_restart_session_on_same_link(failure, device_answered)` 判断是否保留当前 USB 链路原地重建新 Session（`PeerReconnect`、`HeartbeatTimeout`、`UnexpectedMessage` 始终允许，初始握手超时仅在尚未收到对端响应时允许）。原地重建新 Session 前，两端必须生成新的非零 `session_nonce` 并清空底层 `ByteIo` 的残留读缓冲与读许可，避免旧流半包破坏新 Session 的帧定界。
- **主控端主动断开与单边重连**：Host 侧调用 `HostSession::request_disconnect()` 会丢弃待发视频帧、发送 `PROTOCOL_ERROR(PeerDisconnected=21)` 通知设备端并以 `SessionFailure::PeerDisconnected` 终止当前 Session，同时跳过 `cancel_pending_io()` 与调度器强制停止，确保通知帧冲刷完成且底层 USB 异步 Bulk IN 保持活跃。`should_restart_session_on_same_link(PeerDisconnected, ...)` 返回 `false`，防止两端自动重连；Host 释放虚拟屏与采集管线后可保留 USB 轻量待机监听（仅响应新 `CLIENT_HELLO` 帧），设备端收到 `PeerDisconnected` 后进入断开保持态并展示显式「重新连接」入口，用户仅在设备端点击即可单边唤醒主控端重建会话。

`SessionLimits::stage_timeout_ns` 默认 2 秒。Host 等待 HELLO、READY、
COMMITTED；Device 等待 PREPARE、COMMIT、首个新流 IDR。Host 不以本地首 IDR
计时器抢先回退，而是等待 Device 的明确 `PROTOCOL_ERROR` 或后续常规失联检测，
避免 Device 已收到候选 IDR 时两端对“是否切换”作出相反判断。超时通过
`SessionFailure` 暴露；重配超时回退旧流，初始握手超时终止 Session。测试使用
`ManualClock::advance_ns()` 推进时间，不调用 sleep。

Host 的 `pause()` 先关闭采集/编码与输入意图，再发送 `PAUSE`，不等待 ACK。
`resume()` 要求新的 `config_id` 和非零新 `video_stream_id`；Host 发送 `RESUME`
并重新走完整配置切换。`STREAMING` 中的 `reconfigure()` 使用两阶段确认：

1. Device 在 `STREAM_COMMIT` 后保留旧流并返回第一次 `STREAM_COMMITTED`（4 字节
   stream id）；
2. Host 收到第一次确认后才发送候选 Stream Epoch 的视频，并在收到候选首个
   keyframe 前继续保留旧协商结果；
3. Device 收到候选 keyframe 后才释放旧流并返回第二次 `STREAM_COMMITTED`
   （5 字节，末尾 stage byte 为 `2`）；
4. Host 只在第二次确认后切换 `negotiated_stream()` 并恢复采集/输入意图。

重配失败或超时回滚旧流，重置解码器并等待旧流的新 IDR；健康 Session 不因回滚或
重复的确认消息终止。锁屏期间即使握手或重配完成，Host 也不会恢复采集/输入意图；
`resume()` 会返回 `DisplayUnavailable`。

Pause Grace Timeout 通过 `SessionLimits::pause_grace_timeout_ns` 配置，允许
30–60 秒，默认 30 秒。超时只销毁一次 Extended Display，并报告
`PauseGraceExpired`。

协商规则：

- Host 按自身 `encoders` 顺序遍历双方共同支持的编码器，并为每个候选编码器按客户端 `device.pixel_formats` 顺序在 `host.pixel_formats` 中选取首个与该编码器兼容的共同像素格式；分辨率按 Host（或 `accept_device_resolution` 开启时按客户端）列表顺序选取。
- **10-bit `P010` 与 `HEVC` 强制联动约束**：`PixelFormat::P010` 仅允许与 `VideoEncoder::Hevc` 组合（`H264` 强制跳过 `P010`）。客户端将 `P010` 排在 `Nv12` 之前表示希望启用 10-bit，排在 `Nv12` 之后或不列出 `P010` 时默认使用 8-bit `Nv12`；若当前候选编码器无兼容共同像素格式（例如 `H264` 遇仅 `{P010}` 交集），继续尝试下一个共同编码器（如 `Hevc + P010`）。`encode_stream_profile` / `decode_stream_profile`、`supports_profile` / `supports_mirror_profile` 与 `reconfigure` 均拒绝非法的 `H264 + P010` 组合。
- 若所有共同编码器均无兼容像素格式或分辨率无交集，返回 `NoCommonCapabilities` 并终止 Session。
- `proto_rev` 与本地 `protocol_revision` 不同时返回
  `UnsupportedProtocolRevision` 并终止 Session。
- 同一 `config_id`、同一 profile 的重复 PREPARE 只重发 READY，不重复调用
  `DeviceBoundary::prepare_stream`，也不提交流。
- `DeviceBoundary::commit_stream` 返回失败时 Device 发送 `PROTOCOL_ERROR`，
  不发 `STREAM_COMMITTED`。

Host 只有在收到匹配的 `STREAM_COMMITTED` 后进入 `Streaming`；
`send_video_frame` 在该状态前返回 `NotStreaming`，首个视频帧必须设置
`keyframe=true`，否则返回 `IdrRequired`。Device 在 COMMIT 后只接受同时匹配
Session Nonce 与 Stream Epoch 的视频，并在首个 keyframe 前忽略 P 帧。

## 线上格式

所有多字节整数均为显式小端，不使用 C/C++ 结构体内存布局。固定头为 32 字节：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `magic` | `0x44 0x4D`（`DM`） |
| 2 | `version` | `uint8`，当前为 `1` |
| 3 | `type` | `uint8` |
| 4 | `flags` | `uint16` |
| 6 | `frag_idx` | `uint8`，从零开始 |
| 7 | `frag_total` | `uint8`，`1..255` |
| 8 | `session_nonce` | `uint32`，非零 |
| 12 | `video_stream_id` | `uint32`；视频和输入必须非零 |
| 16 | `seq` | `uint32`；视频为帧序号，其余为消息序号 |
| 20 | `payload_len` | `uint32` |
| 24 | `timestamp_us` | `uint64`；视频为 Host 原始采集时刻 |

约束如下：

- 单包载荷最多 `65536` 字节；控制、输入与时钟载荷最多 `4096` 字节；音频为 Session 级非分片消息（`video_stream_id = 0`），采用 8 字节音频头 + PCM 数据。
- 只有视频可分片；视频单帧最多 `255` 片（`kMaxVideoFragments = 255`，保留 1 字节 `frag_idx`/`frag_total` 线缆兼容性），每片至少 1 字节，TCP 单帧上限 `16,711,680` B（`255 × 65,536` B，约 16 MiB）；受 HarmonyOS 配件 16 KiB 读缓冲约束，USB 产品端固定单分片载荷上限 12 KiB，即单帧有效上限约 `3,060 KiB`。
- 控制、输入与时钟必须 `frag_idx = 0`、`frag_total = 1` 且 `flags = 0`。
- 视频允许 `keyframe`（`0x0001`）与 `recovery IDR`（`0x0002`）标志；其他位非法。
- Recovery IDR 的帧载荷前 4 字节是 `recovery_id` 的小端回显；重组后由解码事件
  单独暴露，不留在 `payload` 中。

### 消息类型

| `type` | 名称 | 支持状态 |
| ---: | --- | --- |
| `0x01` | Video | 支持；允许分片 |
| `0x02` | Audio | 支持；不可分片，Session 级消息（`video_stream_id = 0`），8 字节小端音频头（`codec=1 PcmS16Le`、`channels`、`flags`、`sample_rate_hz`）+ PCM 数据（Host 下行采集默认 **5 ms / 240 帧 / 960 B**，48 kHz / 2ch / S16LE，`flags = 0`，完全兼容 V1 线缆格式；上行麦克风默认 48 kHz / 1ch / S16LE，`flags` 置位 `kAudioFlagUplinkMic = 0x0001`，有效标志掩码 `kAudioFlagValidMask = 0x0001`） |
| `0x03` | Input | 支持；不可分片，需匹配非零 `video_stream_id` |
| `0x04` | Control | 支持；不可分片 |
| `0x05` | Clock | 支持；不可分片 |

其他顶层类型按 `UnsupportedMessageType` 丢弃，不终止健康 Session。

### 控制载荷草案

控制消息载荷采用 10 字节前缀，后接 opcode 专属 body：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `opcode` | `uint8` |
| 1 | reserved | `uint8`，必须为 0 |
| 2 | `proto_rev` | `uint32` |
| 6 | `config_id` | `uint32` |
| 10 | body | 剩余字节 |

当前 opcode：`CLIENT_HELLO=0x01`、`STREAM_PREPARE=0x02`、`STREAM_READY=0x03`、
`STREAM_COMMIT=0x04`、`STREAM_COMMITTED=0x05`、`PAUSE=0x06`、`PAUSE_ACK=0x07`、
`RESUME=0x08`、`HEARTBEAT=0x09`、`REQUEST_IDR=0x0A`、`PROTOCOL_ERROR=0x0B`、
`SET_WORK_MODE=0x0C`（请求与确认复用同一 opcode，响应置位 `body.flags` 的 `kWorkModeFlagAck=0x01`，无物理屏拒绝镜像/数位板时附加 `kWorkModeFlagRejected=0x02`）、
`SET_STREAM_QUALITY=0x0D`（12 字节定长画质与最高码率上限热更新，响应置位 `kStreamQualityFlagAck=0x01`）、
`TABLET_TARGET_INFO=0x0E`（12 字节定长，Host → Device 下发纯数位板模式映射目标物理显示器的像素宽高）、
`TOUCH_BAR_*=0x10..0x17`（Touch Bar 状态与动作控制协议，保留 `0x0F`）、
`CLIPBOARD_SYNC=0x18`（USB / 私有局域网跨端 UTF-8 文本剪贴板同步分片与 ACK 确认，见下文）、
`MIC_CONTROL=0x19`（USB / 私有局域网麦克风启停、静音与状态上报控制，8 字节定长小端载荷）、
`SET_COLOR_PROFILE=0x1A`（色彩空间与 10-bit / HDR10 动态范围配置同步，4 字节定长小端载荷）、
`LAN_VIDEO_CONFIG=0x1B`（局域网 UDP 视频/音频通道协商；`flags` 含 `kLanVideoConfigFlagMultiBlockUdp = 0x04` 与 `kLanVideoConfigFlagUdpAudio = 0x08`，详见下文与 [lan-protocol-v2.md](./lan-protocol-v2.md)）、
`LAN_TRANSPORT_FEEDBACK=0x1C`（28 字节局域网丢包/抖动/FEC 恢复反馈，详见 [lan-protocol-v2.md](./lan-protocol-v2.md)）、
`TEXT_INPUT=0x1D`（UTF-8 短文本 / Prompt 宏注入，4 字节定长头 + UTF-8 载荷，上限 `4000 B`，详见下文）、
`SESSION_READINESS=0x1E`（v2.5.0 会话就绪阶段反馈，18 字节定长小端载荷，双向，见下文）、
`INPUT_SHARE_CONTROL=0x1F`（v2.5.0 键鼠共享授权/焦点/租约/急停控制，13 字节小端头 + `u8` 长度 `host_identity_hash`，双向，见下文）。
`0x0F` 继续保留用于核心流控制，本版未占用。
`CLIENT_HELLO` 与 `STREAM_PREPARE` 必须携带非零 `proto_rev`；单调递增检查属于
Session 层，本实现的握手只接受与本地 `kProtocolRevision` 相同的修订。
`CLIENT_HELLO` 的 `config_id` 低 8 位（`config_id & 0xFFU`，高 24 位保留为 `0`）用于携带可选的客户端系统平台标识 `ClientPlatform`，由 `HostSession::peer_platform()` 在收到 `CLIENT_HELLO` 后通过 `decode_client_platform(config_id)` 解析暴露（未定义值统一解码为 `Unknown`）：

| 线值 (`config_id & 0xFF`) | `ClientPlatform` | 说明 |
| ---: | --- | --- |
| `0` | `Unknown` | 未声明或旧版客户端默认值 |
| `1` | `HarmonyOS` | HarmonyOS NEXT 客户端 |
| `2` | `Android` | Android 客户端 |
| `3` | `MacOS` | macOS 客户端（预留） |
| `4` | `Windows` | Windows 客户端（预留） |

旧版客户端在 `CLIENT_HELLO` 中固定发送 `config_id = 0`，旧版主控端亦不校验 `CLIENT_HELLO.config_id`，因此该扩展在不改动 32 字节包头与 `proto_rev` 的前提下保持 100% 双向向后兼容。`CLIENT_HELLO.config_id` 高位同时承载可选客户端能力位：`kClientConfigFlagExtendedPrepare = 0x0100U`（支持 13 字节扩展 `STREAM_PREPARE`）、`kClientConfigFlagClipboardSync = 0x0200U`（支持 `0x18 CLIPBOARD_SYNC` 双向纯文本同步）、`kClientConfigFlagReadinessFeedback = 0x0400U`（支持 `0x1E SESSION_READINESS` 阶段就绪反馈）与 `kClientConfigFlagInputShare = 0x0800U`（支持 `0x1F INPUT_SHARE_CONTROL` 与键鼠共享能力协商）。对应的解析辅助函数为 `client_supports_extended_prepare()`、`client_supports_clipboard_sync()`、`client_supports_readiness_feedback()` 与 `client_supports_input_share()`。

### Session 控制 body

所有 Session body 都是显式小端，并受 4096 字节控制载荷上限约束。本实现没有修改
32 字节包头或既有 opcode 数值；新增的是 body 契约和独立 Session API。

能力 body：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `encoding_version` | `uint8`，当前为 1 |
| 1 | `encoder_count` | `uint8`，最多 8 |
| ... | `encoders` | `uint8`，`H264=1`、`HEVC=2` |
| ... | `pixel_format_count` | `uint8`，最多 8 |
| ... | `pixel_formats` | `uint8`，`NV12=1`、`P010=2`、`BGRA8=3` |
| ... | `resolution_count` | `uint8`，最多 8 |
| ... | `resolutions` | 每项 `uint16 width`、`uint16 height`、`uint16 refresh_hz` |

`STREAM_READY` 的 body 是 9 字节 profile；`STREAM_PREPARE` 在保留 9 字节基准的同时，当客户端能力/配置置位 `kClientConfigFlagExtendedPrepare = 0x0100` 时扩展为 13 字节（追加 4 字节小端 `HostCapabilities` 尾部，旧端仍收发 9 字节保持兼容）：

| 偏移 | 字段 |
| ---: | --- |
| 0 | `encoding_version`，当前为 1 |
| 1 | `encoder` |
| 2 | `pixel_format` |
| 3 | `width`，LE `uint16` |
| 5 | `height`，LE `uint16` |
| 7 | `refresh_hz`，LE `uint16` |
| 9 | `host_os`（仅 13B 扩展），`uint8`：`0=Unknown`、`1=MacOS`、`2=Windows` |
| 10 | `trackpad_backend`（仅 13B 扩展），`uint8`：`0=Unknown`、`1=NativeVirtualHID`、`2=QuartzCompatible`、`3=SimulatedPhysics` |
| 11 | `input_capabilities`（仅 13B 扩展），LE `uint16`：`bit0` 标准 HID 键盘、`bit1` Consumer 多媒体键、`bit2` 独立触控板表面、`bit3` Touch Bar 控制协议（`0x10..0x17`，详见 `docs/touch-bar-design.md`）、`bit4` (`0x0010`) 镜像主屏模式（`MirrorDisplay`）、`bit5` (`0x0020`) 实时画质与码率控制（`SetStreamQuality`）、`bit6` (`0x0040`) 手写笔与数位板模式（`kInputCapStylusPen`）、`bit7` (`0x0080`) 跨端纯文本剪贴板同步（`kInputCapClipboardSync`）、`bit8` (`0x0100`) 画布原生触控手势透传（`kInputCapCanvasNativeTouch`）、`bit9` (`0x0200`) 8-bit / Display P3 色彩配置（`kInputCapColorProfile`）、`bit10` (`0x0400`) 麦克风上行（`kInputCapMicUplink`，支持 USB / 私有局域网）、`bit11` (`0x0800`) 10-bit P010 / HDR10 (PQ) 输出能力（`kInputCapHdr10`）、`bit12` (`0x1000`) 局域网 UDP FEC 能力（`kInputCapLanUdpFec`）、`bit13` (`0x2000`) UTF-8 文本注入能力（`kInputCapTextInput`）、`bit14` (`0x4000`) 会话就绪阶段反馈（`kInputCapReadinessFeedback`）、`bit15` (`0x8000`) 键鼠共享控制协议（`kInputCapInputShare`） |

`SET_WORK_MODE` (`0x0C`) 的 body 固定为 2 字节，用于在不断开 USB/控制链路的前提下热切换工作模式（耗时 < 300 ms）：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `mode` | `uint8`：`1=ExtendedDisplay`、`2=KeyboardTrackpad`、`3=MirrorDisplay`、`4=DrawingTablet`、`5=InputShare`（键鼠共享） |
| 1 | `flags` | `uint8`，请求置 0；Host 确认响应置位 `kWorkModeFlagAck (0x01)`，无物理显示器拒绝镜像或数位板时附加 `kWorkModeFlagRejected (0x02)`，其余位保留置 0 |

状态机约束：在 `Streaming` 状态切入 `KeyboardTrackpad` 或 `DrawingTablet` 时保持 `Streaming` 会话、8 ms USB 轻保活与心跳/Input 通道活跃，Host 侧暂停视频采集与推流（避免触发 `Pause` 30 秒超时）；其中 `DrawingTablet` 与 `MirrorDisplay` 一样在切入时立即销毁该设备虚拟屏，切回 `ExtendedDisplay` 时自动重建并强制首帧发送 IDR 关键帧。若主机无物理显示器，请求切入 `MirrorDisplay` 或 `DrawingTablet` 时 Host 保持原模式并回复 `kWorkModeFlagAck | kWorkModeFlagRejected`（不中断会话）。`WorkMode::InputShare (5)` 严格受双向能力位（`supports_input_share_protocol(host_caps, peer_caps)` 即 `kInputCapInputShare = 0x8000` 与 `kClientConfigFlagInputShare = 0x0800` 交集）与真机 H0–H4 验证门控限制；发送前必须经过 `sanitize_outgoing_work_mode(mode, peer_supports_input_share)` 过滤，绝不向旧版客户端或未通过验证的设备组合发送 `mode = 5`。

`SET_STREAM_QUALITY` (`0x0D`) 的 body 固定为 12 字节显式小端，用于客户端在不断流的前提下热更新画质档位与最高码率上限（详见 `docs/pro-display-design.md`）：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `encoding_version` | `uint8`，当前为 `1` |
| 1 | `flags` | `uint8`，请求置 0；Host 确认响应置位 `kStreamQualityFlagAck (0x01)` |
| 2 | `quality_preset` | `uint8`：`0=Standard`（标准流畅）、`1=TextSharp`（文字清晰） |
| 3 | `chroma_hint` | `uint8`：`0=Auto420`（默认）、`1=Prefer444`（预留） |
| 4 | `max_bitrate_mbps` | LE `uint16`：`0=自动`，非零有效范围 `5..120` Mbps。局域网自适应码率受此上限约束，详见 [UDP 反馈与 ABR](./lan-protocol-v2.md#63-接收重组25ms-超时丢弃与-aimd-abr) |
| 6 | `reserved` | LE `uint16`，必须为 0 |
| 8 | `reserved2` | LE `uint32`，必须为 0 |

`TABLET_TARGET_INFO` (`0x0E`) 的 body 固定为 12 字节显式小端（Host → Device），用于在切入 `DrawingTablet` 或切换映射物理屏时同步目标物理显示器像素尺寸，供客户端计算等比居中感应区（详见 `docs/drawing-tablet-design.md`）：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `encoding_version` | `uint8`，当前为 `1` |
| 1 | `flags` | `uint8`，保留置 0 |
| 2 | `reserved1` | LE `uint16`，必须为 0 |
| 4 | `target_width_px` | LE `uint32`，目标物理显示器像素宽度（需 `> 0`） |
| 8 | `target_height_px` | LE `uint32`，目标物理显示器像素高度（需 `> 0`） |

`CLIPBOARD_SYNC` (`0x18`) 的 body 由 **16 字节**显式小端定长头与紧随其后的 `utf8_chunk` 组成（单条文本上限 `65536` B，单片载荷上限 `3800` B，最多 `18` 片，整包控制载荷始终 `<= 3826 B <= 4096 B`）：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `encoding_version` | `uint8`，当前为 `1` |
| 1 | `flags` | `uint8`：`bit0 (0x01)` 为 `kClipboardFlagAck`（整条重组确认包，此时 `utf8_chunk` 必须为空、`chunk_index=0`、`chunk_total=1`）；其余位保留置 `0` |
| 2 | `chunk_index` | `uint8`，当前分片序号（`0..chunk_total-1`） |
| 3 | `chunk_total` | `uint8`，总分片数（`1..18`） |
| 4 | `transfer_id` | LE `uint32`，发送端单调递增传输 ID |
| 8 | `total_utf8_bytes` | LE `uint32`，整条 UTF-8 文本总字节数（`1..65536`） |
| 12 | `content_hash32` | LE `uint32`，整条 UTF-8 文本的 FNV-1a 32-bit 哈希，用于重组校验与端侧回环去重 |
| 16 | `utf8_chunk` | 原始 UTF-8 分片字节（数据包 `1..3800` B，ACK 包 `0` B） |

协商、校验与调度约束：

- **双向能力协商**：仅当客户端在 `CLIENT_HELLO.config_id` 置位 `kClientConfigFlagClipboardSync (0x0200)` 且 Host 在 `HostCapabilities.input_capabilities` 置位 `kInputCapClipboardSync (0x0080)` 时，`clipboard_sync_negotiated()` 为 `true`；任一端未支持时静默降级跳过，不发送 `0x18`。
- **重组与完整校验**：分片按 `chunk_index` 顺序重组，拒绝非法版本/非 0 保留位/越界分片数/错 `transfer_id`/乱序分片/长度不匹配；整条重组完成后校验 `fnv1a_32(text) == content_hash32` 与严格 RFC 3629 UTF-8 合法性，通过后投递并回发 1 个 `kClipboardFlagAck` 确认包。
- **低优先级防阻塞调度**：Host 侧 `HostSendScheduler` 将 `0x18` 放入有界 `low_priority_` 队列（默认上限 36 片），仅在 `priority_`、`audio_`、`video_` 全空且无待恢复 `idr_request_` 时每轮 `pump()` 最多发送 1 片即让出调度；Device 侧 `EndpointCore` 将 `0x18` 放入有界 `low_priority_outbound_` 队列，仅在主 `outbound_`（含 Input / Heartbeat / RequestIdr / 常规 Control）与 `audio_outbound_`（上行麦克风高优音频队列）全部清空后每次 `flush()` 最多发送 1 片即让出调度。

`MIC_CONTROL` (`0x19`) 的 body 固定为 **8 字节**显式小端，用于双端通过 USB 或私有局域网同步麦克风启停、静音与端侧状态（配合 `DeviceSession::send_uplink_audio_frame()` 与 `HostSession::take_uplink_audio_frames()` 使用）：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `encoding_version` | `uint8`，当前为 `1` |
| 1 | `command` | `uint8`：`1=Start`、`2=Stop`、`3=Mute`、`4=Unmute`、`5=StatusReport` |
| 2 | `flags` | `uint8`：`bit0 (0x01)` Ack、`bit1 (0x02)` AEC/NS 启用、`bit2 (0x04)` 设备端麦克风权限被拒、`bit3 (0x08)` 桌面虚拟麦克风驱动未就绪 |
| 3 | `channels` | `uint8`：仅允许 `1`（默认单声道）或 `2` |
| 4 | `sample_rate_hz` | LE `uint32`，有效范围 `8000..192000`，默认 `48000` |

上行音频通道复用 `MessageType::Audio (0x02)` 与 8 字节音频头：
- `DeviceSession::send_uplink_audio_frame()` 自动置位 `AudioFrame::flags |= kAudioFlagUplinkMic (0x0001)` 并校验整包载荷不超过 `kMaxNonVideoPayload (4096)` 字节；数据进入 `EndpointCore::audio_outbound_` 有界高优队列（上限 `kMaxQueuedAudioFrames = 16`，队列满时丢弃最旧帧保实时低延迟），调度优先级严格低于主 `outbound_`（Control / Input / RequestIdr，不阻塞或反压视频恢复与反向输入）且严格高于 `low_priority_outbound_`（ClipboardSync）。
- `HostSession::process_audio()` 校验 `kAudioFlagUplinkMic` 后存入有界 `received_uplink_audio_frames_` 队列（上限 `kMaxQueuedAudioFrames = 16`，满时丢旧帧）供宿主通过 `take_uplink_audio_frames()` 读取；在 `pause()`、`request_disconnect()`、`stop()`、终态失败与会话重置时彻底排空。`DeviceSession::process_audio()` 忽略携带 `kAudioFlagUplinkMic` 的包，`HostSession::send_audio_frame()` 拒绝携带 `kAudioFlagUplinkMic` 的下行帧，确保全双工双向音频严格隔离。
- **移动端发起虚拟麦热待机流程（Vibe Coding 模式，零线缆破坏性变更）**：移动端进入 Vibe 模式且开启手机麦时发送 `MicControlCommand::Start` 并立即跟随 `Mute`（保持热待机）；Host 收到 `Start` 后校验虚拟麦克风驱动（macOS `DeskMate Mic` HAL 共享缓冲 / Windows `VB-Cable`），若已有其他活动麦源则向旧链路发 `Stop` 抢占，然后回复 `StatusReport(kMicControlFlagAck = 0x01)`；若驱动未安装或打开失败，则回复 `StatusReport(kMicControlFlagDriverUnavailable = 0x08)` 供客户端无缝降级为纯听写热键模式。PTT 按下发 `Unmute`、松开发 `Mute`、离开/退后台/断连发 `Stop`。

`TEXT_INPUT` (`0x1D`) 用于 Vibe Coding 模式下的 UTF-8 Prompt 宏与短文本直接注入（受 `kInputCapTextInput = 0x2000` 能力位门控，仅在 `Streaming` 下有效）：body 由 **4 字节**头（`kTextInputHeaderSize = 4`，`kTextInputEncodingVersion = 1`）与紧随其后的 UTF-8 文本组成，单条文本上限 `kMaxTextInputBytes = 4000` 字节，接收队列上限 `kMaxQueuedTextInputMessages = 64`。

### v2.5.0 向后兼容扩展：`SESSION_READINESS (0x1E)`、`INPUT_SHARE_CONTROL (0x1F)` 与 AOA 2.0 HID

以下扩展均保留 V1 32 字节帧头、`proto_rev = 1`、既有四模式编号与 `0x0F` 预留位；仅在双方完成能力交集协商后才允许收发，未协商时严禁试发。

#### `SESSION_READINESS` (`0x1E`)

- **方向与协商**：双向（`Host ↔ Device`），`video_stream_id = 0`。仅当双方均支持就绪反馈（客户端 `CLIENT_HELLO.config_id` 置位 `kClientConfigFlagReadinessFeedback = 0x0400U` 且主机 `HostCapabilities.input_capabilities` 置位 `kInputCapReadinessFeedback = 0x4000`，即 `readiness_feedback_negotiated()` 为 `true`）时在 `Streaming` / `AwaitingFirstIdr` / `Reconfiguring` / `Paused` 阶段收发。接收端队列上限为 `kMaxQueuedReadinessMessages = 64`，满时丢弃最旧消息。
- **线缆格式（固定 18 字节显式小端，`kSessionReadinessBodySize = 18`）**：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `version` | `uint8`，当前固定 `kSessionReadinessEncodingVersion = 1` |
| 1 | `work_mode` | `uint8`，`WorkMode`（`1..=5`） |
| 2 | `stage` | `uint8`，`ReadinessStage`（`0..=7`，见下表） |
| 3 | `flags` | `uint8`：`kReadinessFlagAck = 0x01`、`kReadinessFlagVideoMode = 0x02`、`kReadinessFlagLegacyPeer = 0x04` |
| 4 | `video_stream_id` | LE `uint32`，关联的视频流代际（无视频模式为 `0`） |
| 8 | `surface_generation` | LE `uint32`，移动端渲染表面代际 |
| 12 | `config_generation` | LE `uint32`，当前会话配置代际 |
| 16 | `reason_code` | LE `uint16`，诊断/失败原因码（无错误置 `0`） |

- **`ReadinessStage` 枚举（`0..=7`）**：

| 值 | 名称 | 语义 |
| ---: | --- | --- |
| `0` | `Waiting` | 等待数据或首帧 |
| `1` | `PacketsReceived` | 已收到当前流视频包 |
| `2` | `DecodedOutput` | 解码器已产出帧 |
| `3` | `RenderCommitted` | 已提交至渲染表面（不等同系统呈现或光学测量） |
| `4` | `SystemPresented` | 已获得系统级呈现反馈 |
| `5` | `InputChannelReady` | 无视频模式输入通道已就绪 |
| `6` | `PeerUnsupported` | 对端未支持就绪反馈或目标能力 |
| `7` | `Failed` | 就绪确认失败 |

- **校验、幂等与旧端行为**：
  - 解码器严格拒绝长度不等于 `18`、`version != 1`、未知 `work_mode`（不在 `1..=5`）或未知 `stage`（`> 7`）的消息（返回 `InvalidControlPayload` 并按 `DiscardMessage` 丢弃，不终止健康 Session；本地编码返回 `InvalidLocalArgument` / `RejectLocalArgument`）。
  - 同一 `(video_stream_id, surface_generation, config_generation, stage)` 的重复回执幂等处理；切换模式、流代际或重建渲染表面后，旧代际回执会被丢弃且不得确认新画面。
  - **旧端兼容**：新主机配旧客户端（未置位 `0x0400`/`0x4000`）时不发送 `0x1E`，桌面界面明确显示 `"已连接，设备未提供画面确认"`，不伪造就绪、不循环重连；旧主机配新客户端保留原四模式和本机可验证状态，不显示可启用的第五模式。

#### `INPUT_SHARE_CONTROL` (`0x1F`)

- **方向与协商**：双向（`Host ↔ Device`），`video_stream_id = 0`。仅当双方均支持键鼠共享协议（客户端置位 `kClientConfigFlagInputShare = 0x0800U` 且主机置位 `kInputCapInputShare = 0x8000`，即 `input_share_negotiated()` 为 `true`）时在 `Streaming` / `AwaitingFirstIdr` / `Reconfiguring` / `Paused` 阶段收发。接收端队列上限为 `kMaxQueuedInputShareControlMessages = 64`，满时丢弃最旧消息。
- **线缆格式（13 字节显式小端定长头 + `u8` 长度前缀 ASCII/hex 安全哈希）**：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `version` | `uint8`，当前固定 `kInputShareControlEncodingVersion = 1` |
| 1 | `action` | `uint8`，`InputShareAction`（`1..=11`，见下表） |
| 2 | `flags` | `uint8`：`kInputShareFlagAck = 0x01`、`kInputShareFlagRequireActiveUsbHid = 0x02`、`kInputShareFlagEdgeCrossingAllowed = 0x04` |
| 3 | `auth_generation` | LE `uint32`，当前授权代际（撤销/断连/超期后立即递增或作废） |
| 7 | `lease_ttl_ms` | LE `uint32`，控制通道租约有效时长（毫秒） |
| 11 | `reason_code` | LE `uint16`，拒绝/撤销/停止原因码 |
| 13 | `host_identity_hash_len` | `uint8`，`0..=64`（`kMaxInputShareHostIdentityHashBytes = 64`） |
| 14 | `host_identity_hash` | ASCII/hex 安全标识（仅允许 `0-9`、`a-z`、`A-Z`、`:`、`-`、`_`、`.`），**零 PII**，严禁携带真实设备名、IP、用户名或键入内容 |

- **`InputShareAction` 枚举（`1..=11`）**：`1=CapabilityProbe`、`2=RequestConsent`、`3=ConsentGrantOnce`、`4=ConsentGrantAlways`、`5=ConsentDeny`、`6=Revoke`、`7=FocusEnter`、`8=FocusLeave`、`9=EmergencyStop`、`10=Heartbeat`、`11=StatusSync`。
- **校验、租约与本地优先急停**：
  - 解码器拒绝长度 `< 14`、`version != 1`、未知 `action`（不在 `1..=11`）、`host_identity_hash_len > 64`、长度不匹配/存在多余尾字节或包含非法非 ASCII 字符的消息（`InvalidControlPayload` / `DiscardMessage`）。
  - **租约与超时语义**：控制通道租约由 `lease_ttl_ms` 驱动（主机引擎 `InputShareEntryConfig` 默认租约 `3000 ms`，授权确认超时默认 `30000 ms`）。租约到期、收到 `Revoke`/`EmergencyStop`、锁屏/休眠或断连时，主机立即作废 `auth_generation` 并停止转发、释放按键及注销外设；即使底层 USB HID 句柄仍可写，也不会继续转发。
  - **本地优先急停（Local-first Emergency Stop）**：本机紧急取回或 `EmergencyStop` **先在本地停止新转发并立即恢复本机键鼠控制，不等待对端或网络 ACK**，随后尽力发送零报告释放与停止通知。

#### AOA 2.0 HID USB 控制传输（与 DeskMate Bulk 帧分层）

- AOA 2.0 HID 复用 USB **EP0 控制传输**（`rust/crates/deskmate-transport/src/aoa.rs` 定义：`kAoaRegisterHid = 54`、`kAoaUnregisterHid = 55`、`kAoaSetHidReportDesc = 56`、`kAoaSendHidEvent = 57`，要求 `protocol_version >= kAoaMinHidProtocolVersion (2)`），与 DeskMate 的 `DM` 32 字节 Bulk 线缆帧完全分层，不占用 Bulk opcode 或包头字段。
- `rust/crates/deskmate-transport/src/aoa_hid.rs` 的 `AoaHidController` 统一封装非破坏性 H0 探测（仅 `AOA_GET_PROTOCOL = 51`）、Boot Keyboard（`id = 1`，8 字节报告）与 Relative Mouse + Wheel（`id = 2`，5 字节报告）注册、分片描述符上传、失败原子回滚与幂等注销。
- **开放门禁**：`WorkMode::InputShare (5)` 与 AOA 2.0 HID 转发仍严格受逐组合真实硬件 **H0–H4 验证门禁**约束（`InputShareEntryConfig::combination_verified` 默认 `false`）；未通过实测的电脑 × 移动端组合不得开启。

`SET_COLOR_PROFILE` (`0x1A`) 的 body 固定为 **4 字节**显式小端，用于同步色彩空间（sRGB / Display P3）与 10-bit / HDR10 动态范围策略，同时保持与 `v1.20.0` 及未来版本的双向兼容：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `encoding_version` | `uint8`，当前为 `1` |
| 1 | `flags` | `uint8`：`bit0 (0x01)` Ack（`kColorProfileFlagAck`）、`bit1 (0x02)` 当前回退至 8-bit 标记（`kColorProfileFlagFallback8Bit`，当请求 10-bit/HDR 但对端无 `kInputCapHdr10`、编码非 `HEVC` 或像素格式非 `P010` 时置位）；解码端不得因未知高位 flag 而拒收或断链 |
| 2 | `color_mode` | `uint8`：`0=Auto`、`1=StandardSrgb`、`2=DisplayP3`，非法枚举值拒绝 |
| 3 | `dynamic_range_mode` | `uint8`：`0=Sdr8Bit`（关闭 10-bit/HDR，默认）、`1=Sdr10Bit`（10-bit SDR / P010）、`2=Hdr10Pq`（真 HDR10 / BT.2020 + ST.2084 PQ）；**跨版本兼容约定**：仅当对端支持 `kInputCapHdr10 (0x0800)` 时才允许发出非 `0` 值（`sanitize_outgoing_color_profile` 强制对旧端降为 `Sdr8Bit`），且 `decode_color_profile()` / `encode_color_profile()` 须原样保留未知未来编号而不拒收或断链 |

`STREAM_COMMIT` 与 `STREAM_COMMITTED` 的 body 是 4 字节非零
`video_stream_id`；包头 `video_stream_id` 必须与 body 相同。`PROTOCOL_ERROR`
body 是 1 字节 `SessionFailure` 数值，完整枚举见 `rust/crates/deskmate-protocol/src/session.rs`，
其中与软重连直接相关的线值如下：

| 线值 | `SessionFailure` | 语义与同链路重连规则 |
| ---: | --- | --- |
| `5` | `UnexpectedMessage` | 状态机违例；允许在同 USB 链路原地重建新 Session |
| `15` | `IoError` | 底层读写/断开错误；需重连或重新枚举底层链路 |
| `17` | `HeartbeatTimeout` | 3 秒无有效消息；允许同链路原地重建，并作为 `PeerReconnect` 丢失或旧端兼容兜底 |
| `20` | `PeerReconnect` | 对端主动发起软重连（如切换编码/帧率/安全区或副屏看门狗触发）；Host/Device 在重配期间亦优先终止当前 Session，并由外层按 `should_restart_session_on_same_link()` 原地重建新 Session |
| `21` | `PeerDisconnected` | 主控端主动断开连接；`should_restart_session_on_same_link()` 返回 `false` 不自动重建。设备端进入断开保持态并展示「重新连接」按钮，主控端保持 USB Bulk IN 轻量待机监听，收到设备端新 `CLIENT_HELLO` 时直接单边唤醒恢复 |

Input body 固定为 28 字节，全部显式小端（包头 32 字节的 `Header.timestamp_us` 同时承载客户端单调时钟微秒时间戳 `InputEvent::timestamp_us`，供 Host 速度与加速度计算隔离 USB 传输抖动）：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `kind` | `uint8`，`TOUCH_DOWN=1`、`TOUCH_MOVE=2`、`TOUCH_UP=3`、`TOUCH_CANCEL=4`、`SCROLL=5`、`KEY=6` |
| 1 | `pointer_id` | `uint8` |
| 2 | `flags` | `uint16`；触控共用：`0x0001` 主键按下、`0x0002` 多指帧、`0x0004` 帧提交、`0x0008` 独立触控板表面、`0x0010` 触控板实体按压、`0x0020` 画布原生触控手势透传（`kInputFlagCanvasTouch`，与 `0x0F00` 互不冲突）、`0x0F00` 触点数掩码；`KEY` 事件专属：`0x0001` KeyDown、`0x0002` KeyRepeat、`0x0004` Consumer Page (0x0C)、`0x0008` ReleaseAll、`0x00F0` 修饰键快照（Shift/Ctrl/Alt/Meta） |
| 4 | `x` | `float32`，副屏或触控板区域归一化坐标 `0..1` |
| 8 | `y` | `float32`，副屏或触控板区域归一化坐标 `0..1` |
| 12 | `dx` | `float32`，滚动增量（或触控板宽高比等元信息） |
| 16 | `dy` | `float32`，滚动增量 |
| 20 | `keycode` | `uint32`，仅 `KEY` 使用；统一采用 USB HID Usage ID（Page `0x07` / Consumer Page `0x0C`）；含用于无冲突自定义听写热键的 `F13–F20`（`0x68..0x6F`）以及 `Fn (0xFF)`、`Right Ctrl (0xE4)`、`Right Option/Alt (0xE6)`、`Right Cmd/Win (0xE7)`；常规按键非零，置位 `ReleaseAll (0x0008)` 时允许为 0 |
| 24 | reserved | `uint32`，必须为 0 |

`x`/`y`/`dx`/`dy` 必须为有限值；保留位非零、长度不符或未知 `kind` 会被丢弃而不
终止 Session。当置位 `kInputFlagTrackpadSurface = 0x0008` 时，触点帧路由至独立触控板手势/物理引擎，不走副屏绝对屏幕触控映射。

当 `Input` 首字节 `kind = 7`（`InputKind::Pen`）时，载荷采用独立的 **32 字节**显式小端 `PenInputEvent` 格式，承载手写笔悬停、压感、倾角与橡皮擦状态：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `kind` | `uint8`，固定 `7`（`InputKind::Pen`） |
| 1 | `phase` | `uint8`：`1=HoverEnter`、`2=HoverMove`、`3=HoverExit`、`4=Down`、`5=Move`、`6=Up`、`7=Cancel` |
| 2 | `flags` | LE `uint16`：`0x0001` InRange、`0x0002` TipDown、`0x0004` BarrelPrimary、`0x0008` BarrelSecondary、`0x0010` Eraser、`0x0020` DrawingTabletSurface（有效掩码 `0x003F`） |
| 4 | `x` / `y` | 2×`float32`，归一化坐标 `[0.0, 1.0]` |
| 12 | `pressure` | `float32`，归一化压感 `[0.0, 1.0]` |
| 16 | `tilt_x` / `tilt_y` | 2×`float32`，笔杆倾角 `[-90.0, 90.0]` 度 |
| 24 | `twist` | `float32`，笔杆自转角 `[0.0, 360.0]` 度 |
| 28 | `reserved` | LE `uint32`，必须为 0 |

0x05 校时 body 固定为 28 字节（支持 Host 与 Device 双向发起，不改动包头与 `proto_rev`）：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `encoding_version` | `uint8`，当前为 1 |
| 1 | `kind` | `uint8`，`REQUEST=1`、`RESPONSE=2` |
| 2 | reserved | 2 字节，必须为 0 |
| 4 | `t0` | 发起端发送时刻，LE `uint64` ns |
| 12 | `t1` | 响应端收到时刻，LE `uint64` ns |
| 20 | `t2` | 响应端回复时刻，LE `uint64` ns |

发起端在收到 `RESPONSE` 时记录本地 `t3`。`ClockSyncEstimator` 以
`offset = ((t1 - t0) + (t2 - t3)) / 2` 估算相对时钟偏移，
`RTT = (t3 - t0) - (t2 - t1)`，误差上界为 `RTT / 2`；连续样本同时报告
`drift_ppb`。旧版仅支持单向校时的 Host 会静默忽略 Device 发出的 `REQUEST`，
保持完全向后兼容。这些是软件时钟契约，不代表 Gate 4A 的光学延迟结论。

### 局域网 UDP v2 多块小矩阵 FEC（`0x1B` 扩展）

- **能力协商**：双方通过 `LanVideoConfig (0x1B)` 请求与 ACK 的 `flags` 位 `kLanVideoConfigFlagMultiBlockUdp = 0x04` 协商启用 UDP v2 多块分片；未置位时回退兼容 32 字节 v1 分片头。
- **36 字节 v2 分片头**：在 32 字节基准头（`magic = 'DV'`、`version = 2`）末尾追加 `block_index (uint8, offset 32)`、`block_total (uint8, offset 33)` 与 `block_payload_bytes (uint16 LE, offset 34..35)`，完整 36 字节作为 ChaCha20-Poly1305 AEAD AAD 参与认证；12 字节 Nonce 的 `[10..11]` 写入 `0x8000 | block_index` 以保证跨块 Nonce 唯一。
- **均衡小矩阵、Wi-Fi 分片与 Auto FEC 保底**：每块数据片上限 `kMaxLanV2BlockDataShards = 32`，单帧最多 `kMaxLanV2BlocksPerFrame = 64` 块；默认 LAN 分片载荷为 `1260 B`（`kDefaultLanShardPayload`，Wi-Fi MTU 友好避免 IP 分片；WireGuard/Tailscale 保持 `1120 B`）。`LanFecPolicy` 在 `Auto` 模式下对 `k >= 2` 的 P 帧保底 `2` 片校验（对 `k >= 4` 的关键帧保底 `3` 片，否则 `2` 片）。
- **在途缓冲、乱序宽限窗、纯 UDP 恢复 IDR 与超时平滑**：重组并发槽位 `kMaxInFlightLanVideoFrames = 8`，默认乱序重组宽限窗为 `12 ms`（`kDefaultLanReorderGraceUs = 12,000 us`），防止轻微 Wi-Fi 乱序触发误判丢帧与无效 IDR；120 Hz 帧过期下限为 `25–35 ms`（`clamp(3 × target_frame_interval_us, 25 ms, 35 ms)`）；发包 Pacing 在总分片 `>= 20`（`kLanPacingShardThreshold`）时按 `8` 片微突发（`kLanPacingBurstSize`）在最长 `750 us`（`kLanPacingMaxSpreadUs`）内摊开；ABR 在 `jitter > 25 ms`（或丢包/不可恢复帧超阈）连续 2 窗后按 `×0.85` 温和降档，连续 4 个健康窗口（约 1 秒）恢复 `+10%`。当 UDP 链路已绑定且健康时，Host 直接经纯 UDP+FEC 发送恢复 IDR 并调用 `HostSession::acknowledge_external_recovery_idr()` 确认；同时 `HostSession` 在 `Reconfiguring`、`Paused` 状态或针对已退役（retired）`video_stream_id` 时会静默忽略滞后的 `RequestIdr`，避免在模式/色彩切换期间误断开会话。
- **多接口 USB-IP 发现响应（`DM_DISCOVER_RESP_V2`）**：UDP `19822` 广播发现单播响应载荷为 `DM_DISCOVER_RESP_V2 {"v":2,"id":...,"os":...,"name":...,"fp":...,"port":...}`，可选追加 `"usbIps":["<ipv4>",...]` 数组字段，列出主控端经私网校验并去重后的活跃 USB 共享网络接口 IP（空时省略以兼容旧版解析器；客户端收到非数组值时判定为非法响应）。

### 局域网独立 UDP 音频通道（`0x1B` 扩展 · `'D','A'`）

- **能力协商与回退**：双方通过 `LanVideoConfig (0x1B)` 的 `flags` 位 `kLanVideoConfigFlagUdpAudio = 0x08` 协商启用独立 UDP 音频通道；Host 仅在 UDP 套接字打开且健康时于 ACK 中回显 `0x08`。未置位 `0x08` 的旧对端或 TCP 回退链路继续自动走加密 TCP `MessageType::Audio (0x02)`，完全向后兼容。
- **数据报线缆格式（`1004 B` / 5 ms，零 IP 分片）**：28 字节显式小端 `'D','A'`（`0x44 0x41`）头部（完整作为 ChaCha20-Poly1305 AEAD AAD）+ 16 字节 Poly1305 tag + 加密 PCM 载荷。默认 5 ms 48 kHz 立体声 S16LE PCM（`960 B`）整包仅 `1004 B`，严格低于 Tailscale（`1120 B`）与 Wi-Fi（`1260 B`）分片载荷上限，避免任何 IP 分片。头部偏移如下：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `magic` | `0x44 0x41`（`DA`） |
| 2 | `version` | `uint8`，当前为 `1` |
| 3 | `flags` | `uint8`，`kLanUdpAudioFlagRedundant = 0x01`（其余位保留置 0） |
| 4 | `key_epoch` | `uint8` |
| 5 | `channels` | `uint8`，默认 `2` |
| 6 | `reserved` | LE `uint16`，必须为 `0` |
| 8 | `sample_rate_hz` | LE `uint32`，默认 `48000` |
| 12 | `seq` | LE `uint32`，单调递增音频包序号 |
| 16 | `timestamp_us` | LE `uint64` |
| 24 | `payload_bytes` | LE `uint16`，上限 `4088` |
| 26 | `reserved2` | LE `uint16`，必须为 `0` |

- **正交 Nonce 域（数学隔离）**：12 字节 Nonce 为 `[0..3] session_nonce`、`[4..7] seq`、`[8] key_epoch`、`[9] is_redundant ? 1 : 0`、`[10..11] = 0x4000`。与 UDP 视频 v1（`0x0000`）和 v2（`0x8000..0x803F`）严格不相交，且同一 `seq` 的主包与冗余包 Nonce 唯一。
- **1 帧前向冗余与乱序恢复**：当相邻发送间隔 `<= 50 ms`（`kLanUdpAudioRedundancyMaxGapNs`）时，Host 在发送主包 `seq = N` 的同时补发一帧 `seq = N - 1` 的冗余数据报（置位 `kLanUdpAudioFlagRedundant = 0x01`）。接收端 `LanUdpAudioReceiver` 执行解密鉴权、去重与 1 槽位有界乱序重组（`12 ms` 超时刷出 `kLanUdpAudioReorderTimeoutNs`），单包丢失可在 5 ms 后无感恢复，且连续丢包时不卡死阻塞。

## Golden vectors

`testdata/golden/manifest.txt` 每行格式为：

```text
name | expectation | expected-payload-hex | packet-hex
```

`expectation` 可为 `message`、`video`、`unsupported`、`incomplete` 或
`error:<ErrorCode>`。测试逐字节喂入解码器，因此 golden 同时覆盖部分头、部分载荷、
粘包与错误发生时机。向量字节由协议字段独立构造，测试不会用被测编码器生成期望值。

## 已知边界与约定

- `deskmate-protocol` 仅依赖 `std` 并承载与平台无关的协议编解码、状态机、调度与恢复契约；真实 USB AOA 异步传输、硬编硬解与虚拟屏行为由各平台适配层（`apps/*`）承担。
- 重配最终确认与初始确认共用 `STREAM_COMMITTED` opcode，靠 body 长度区分：4 字节为初始确认，5 字节且末尾 stage byte 为 `2` 为候选首个 keyframe 后的最终确认。两种确认都可重传；Host 在候选 IDR 前收到重复的初始 `STREAM_COMMIT` 只回初始确认，不回最终确认。
- 音频流、扩展 `STREAM_PREPARE`（13 字节）与 `CLIENT_HELLO.config_id` 平台标识均在不改动 32 字节包头与 `proto_rev = 1` 的前提下保持向后兼容。

## 验证与演进记录

- 当前自动化契约测试、macOS / Windows 异步 8 槽位 USB AOA 流水线与 90/120 Hz 高刷真机排障汇总见 [docs/verification-notes.md](./verification-notes.md)，各版本演进见 [CHANGELOG.md](../CHANGELOG.md)。
- `probes/` 目录保留了 2026-11-24 早期独立验证探针与原始快照（Gate 0–4A），仅作历史归档参考，不代表当前生产端实现或吞吐状态。
