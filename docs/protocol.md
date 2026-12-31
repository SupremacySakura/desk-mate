# 线缆协议与 Session API

本规范描述四端共用的 DeskMate 消息格式、会话与恢复契约。实现位于 [`deskmate-protocol`](../rust/crates/deskmate-protocol/)，LAN 封装与 UDP 另见 [LAN 协议](lan-protocol-v2.md)。

## Session API

[HostSession](../rust/crates/deskmate-protocol/src/host_session.rs) 与 [DeviceSession](../rust/crates/deskmate-protocol/src/device_session.rs) 使用 `ByteIo` 和单调时钟。使用 `start()` 启动，`pump()` 推进读写，通过 `state()`、`failure()` 和 `negotiated_stream()` 观察结果。桌面调用方通过 [C ABI 与 C++ facade](../rust/crates/deskmate-cabi/) 接入。

`session_nonce` 由设备生成，`video_stream_id` 由主机分配。两个非零标识区分会话与流代际。对端身份验证由 [LAN 握手](lan-protocol-v2.md#握手与加密记录) 负责。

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

- **同链路软重连**由 `request_reconnect()` 发送 `PeerReconnect (20)`，结束当前会话。适配层用 `should_restart_session_on_same_link()` 判断是否复用 USB 链路。重建时清理残留字节和读许可，并使用新的会话标识。
- **主控端主动断开**由 `request_disconnect()` 发送 `PeerDisconnected (21)`。设备保持断开状态，用户可以主动发起新连接。Host 可保留接收新 `CLIENT_HELLO` 的 USB 监听。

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
- 只有视频可分片；视频单帧最多 `255` 片（`K_MAX_VIDEO_FRAGMENTS`），每片至少 1 字节，TCP 单帧上限 `16,711,680` B（`255 × 65,536` B，约 16 MiB）；受 HarmonyOS 配件 16 KiB 读缓冲约束，USB 产品端固定单分片载荷上限 12 KiB，即单帧有效上限约 `3,060 KiB`。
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

[`MessageStreamDecoder::feed`](../rust/crates/deskmate-protocol/src/message_stream.rs) 接受任意切分的字节块，产出完整 `Message`、重组后的 `VideoFrame`、可丢弃的 `RejectedMessage` 或致命 `StreamError`。未知顶层类型按 `UnsupportedMessageType` 丢弃。无法可靠确认消息边界时，应复位解码器或重连。

### 控制载荷

控制消息载荷采用 10 字节前缀，后接 opcode 专属 body：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `opcode` | `uint8` |
| 1 | reserved | `uint8`，必须为 0 |
| 2 | `proto_rev` | `uint32` |
| 6 | `config_id` | `uint32` |
| 10 | body | 剩余字节 |

| Opcode | 消息 |
| --- | --- |
| `0x01..0x05` | `CLIENT_HELLO`、`STREAM_PREPARE`、`STREAM_READY`、`STREAM_COMMIT`、`STREAM_COMMITTED` |
| `0x06..0x0B` | `PAUSE`、`PAUSE_ACK`、`RESUME`、`HEARTBEAT`、`REQUEST_IDR`、`PROTOCOL_ERROR` |
| `0x0C..0x0E` | `SET_WORK_MODE`、`SET_STREAM_QUALITY`、`TABLET_TARGET_INFO` |
| `0x0F` | 保留 |
| `0x10..0x17` | [Touch Bar 消息](touch-bar-design.md#控制消息) |
| `0x18..0x1A` | `CLIPBOARD_SYNC`、`MIC_CONTROL`、`SET_COLOR_PROFILE`（4 字节） |
| `0x1B..0x1C` | [LAN 通道协商和反馈](lan-protocol-v2.md#控制消息) |
| `0x1D..0x1F` | `TEXT_INPUT`、`SESSION_READINESS`、`INPUT_SHARE_CONTROL` |

`CLIENT_HELLO` 与 `STREAM_PREPARE` 的 `proto_rev` 须等于本地协议修订（当前为 1）。`CLIENT_HELLO.config_id` 的低 8 位编码客户端平台，未定义的值解码为 `Unknown`。

| 线值 (`config_id & 0xFF`) | `ClientPlatform` | 说明 |
| ---: | --- | --- |
| `0` | `Unknown` | 未声明或旧版客户端默认值 |
| `1` | `HarmonyOS` | HarmonyOS NEXT 客户端 |
| `2` | `Android` | Android 客户端 |
| `3` | `MacOS` | macOS 客户端（预留） |
| `4` | `Windows` | Windows 客户端（预留） |

`CLIENT_HELLO.config_id` 的高位也可携带以下能力，其余位保留。未声明平台和扩展能力时使用 `0`。

| 掩码 | 客户端能力 |
| --- | --- |
| `0x0100` | 13 字节扩展 `STREAM_PREPARE` |
| `0x0200` | 双向文本剪贴板 |
| `0x0400` | 会话就绪反馈 |
| `0x0800` | 键鼠共享控制协商 |

### Session 控制 body

Session body 使用小端编码，控制前缀和 body 合计最多 4096 字节。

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
| 11 | `input_capabilities`（仅 13 B 扩展），LE `uint16` |

| 位 | 能力 | 位 | 能力 |
| --- | --- | --- | --- |
| 0 | HID 键盘 | 8 | 画布原生触控 |
| 1 | Consumer 媒体键 | 9 | 色彩配置 |
| 2 | 独立触控板表面 | 10 | 麦克风上行 |
| 3 | [Touch Bar](touch-bar-design.md) | 11 | 10-bit P010 / HDR10 |
| 4 | 镜像主屏 | 12 | UDP/FEC |
| 5 | 画质与码率 | 13 | UTF-8 文本注入 |
| 6 | 压感笔与数位板 | 14 | 会话就绪反馈 |
| 7 | 文本剪贴板 | 15 | 键鼠共享控制 |

`SET_WORK_MODE` (`0x0C`) 的 body 固定为 2 字节，用于在不断开 USB/控制链路的前提下热切换工作模式：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `mode` | `uint8`：`1=ExtendedDisplay`、`2=KeyboardTrackpad`、`3=MirrorDisplay`、`4=DrawingTablet`、`5=InputShare`（键鼠共享） |
| 1 | `flags` | `uint8`，请求置 0；Host 确认响应置位 `kWorkModeFlagAck (0x01)`，无物理显示器拒绝镜像或数位板时附加 `kWorkModeFlagRejected (0x02)`，其余位保留置 0 |

状态机约束：在 `Streaming` 状态切入 `KeyboardTrackpad` 或 `DrawingTablet` 时保持 `Streaming` 会话与心跳/Input 通道活跃，Host 侧暂停视频采集与推流（避免触发 `Pause` 30 秒超时）；其中 `DrawingTablet` 与 `MirrorDisplay` 一样在切入时立即销毁该设备虚拟屏，切回 `ExtendedDisplay` 时自动重建并强制首帧发送 IDR 关键帧。若主机无物理显示器，请求切入 `MirrorDisplay` 或 `DrawingTablet` 时 Host 保持原模式并回复 `kWorkModeFlagAck | kWorkModeFlagRejected`（不中断会话）。`WorkMode::InputShare (5)` 严格受双向能力位（`supports_input_share_protocol(host_caps, peer_caps)` 即 `kInputCapInputShare = 0x8000` 与 `kClientConfigFlagInputShare = 0x0800` 交集）与真机组合验证限制；发送前必须经过 `sanitize_outgoing_work_mode(mode, peer_supports_input_share)` 过滤，绝不向旧版客户端或未通过验证的设备组合发送 `mode = 5`。

`SET_STREAM_QUALITY` (`0x0D`) 的 body 固定为 12 字节显式小端，用于客户端在不断流的前提下热更新画质档位与最高码率上限（详见 [显示模式](pro-display-design.md)）：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `encoding_version` | `uint8`，当前为 `1` |
| 1 | `flags` | `uint8`，请求置 0；Host 确认响应置位 `kStreamQualityFlagAck (0x01)` |
| 2 | `quality_preset` | `uint8`：`0=Standard`（标准流畅）、`1=TextSharp`（文字清晰） |
| 3 | `chroma_hint` | `uint8`：`0=Auto420`（默认）、`1=Prefer444`（预留） |
| 4 | `max_bitrate_mbps` | LE `uint16`：`0=自动`，非零有效范围 `5..120` Mbps。局域网自适应码率受此上限约束，详见 [UDP 反馈与 ABR](lan-protocol-v2.md#重组恢复与码率) |
| 6 | `reserved` | LE `uint16`，必须为 0 |
| 8 | `reserved2` | LE `uint32`，必须为 0 |

`TABLET_TARGET_INFO` (`0x0E`) 的 body 固定为 12 字节显式小端（Host → Device），用于在切入 `DrawingTablet` 或切换映射物理屏时同步目标物理显示器像素尺寸，供客户端计算等比居中感应区（详见 [数位板](drawing-tablet-design.md)）：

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
- **移动端发起虚拟麦热待机流程（Vibe Coding 布局）**：移动端进入 Vibe 模式且开启手机麦时发送 `MicControlCommand::Start` 并立即跟随 `Mute`（保持热待机）；Host 收到 `Start` 后校验虚拟麦克风驱动（macOS `DeskMate Mic` HAL 共享缓冲 / Windows `VB-Cable`），若已有其他活动麦源则向旧链路发 `Stop` 抢占，然后回复 `StatusReport(kMicControlFlagAck = 0x01)`；若驱动未安装或打开失败，则回复 `StatusReport(kMicControlFlagDriverUnavailable = 0x08)` 供客户端无缝降级为纯听写热键模式。PTT 按下发 `Unmute`、松开发 `Mute`、离开/退后台/断连发 `Stop`。

`TEXT_INPUT` (`0x1D`) 用于 Vibe Coding 模式下的 UTF-8 Prompt 宏与短文本直接注入（受 `kInputCapTextInput = 0x2000` 能力位门控，仅在 `Streaming` 下有效）：body 由 **4 字节**头（`kTextInputHeaderSize = 4`，`kTextInputEncodingVersion = 1`）与紧随其后的 UTF-8 文本组成，单条文本上限 `kMaxTextInputBytes = 4000` 字节，接收队列上限 `kMaxQueuedTextInputMessages = 64`。

### 会话就绪、键鼠共享与 AOA HID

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

- AOA 2.0 HID 复用 USB **EP0 控制传输**（`rust/crates/deskmate-transport/src/aoa.rs` 定义：`AOA_REGISTER_HID = 54`、`AOA_UNREGISTER_HID = 55`、`AOA_SET_HID_REPORT_DESC = 56`、`AOA_SEND_HID_EVENT = 57`，要求协议版本至少为 2），与 DeskMate 的 `DM` 32 字节 Bulk 线缆帧分层，不占用 Bulk opcode 或包头字段。
- `rust/crates/deskmate-transport/src/aoa_hid.rs` 的 `AoaHidController` 统一封装只读协议版本查询（仅 `AOA_GET_PROTOCOL = 51`）、Boot Keyboard（`id = 1`，8 字节报告）与 Relative Mouse + Wheel（`id = 2`，5 字节报告）注册、分片描述符上传、失败原子回滚与幂等注销。
- **开放门禁**：`WorkMode::InputShare (5)` 与 AOA 2.0 HID 转发仍严格受逐组合真机验证约束（`InputShareEntryConfig::combination_verified` 默认 `false`）；未通过实测的电脑 × 移动端组合不得开启。

`SET_COLOR_PROFILE` (`0x1A`) 的 body 固定为 **4 字节**显式小端，用于同步色彩空间（sRGB / Display P3）与 10-bit / HDR10 动态范围策略：

| 偏移 | 字段 | 编码 |
| ---: | --- | --- |
| 0 | `encoding_version` | `uint8`，当前为 `1` |
| 1 | `flags` | `uint8`：`bit0 (0x01)` Ack（`kColorProfileFlagAck`）、`bit1 (0x02)` 当前回退至 8-bit 标记（`kColorProfileFlagFallback8Bit`，当请求 10-bit/HDR 但对端无 `kInputCapHdr10`、编码非 `HEVC` 或像素格式非 `P010` 时置位）；解码端不得因未知高位 flag 而拒收或断链 |
| 2 | `color_mode` | `uint8`：`0=Auto`、`1=StandardSrgb`、`2=DisplayP3`，非法枚举值拒绝 |
| 3 | `dynamic_range_mode` | `uint8`：`0=Sdr8Bit`（关闭 10-bit/HDR，默认）、`1=Sdr10Bit`（10-bit SDR / P010）、`2=Hdr10Pq`（真 HDR10 / BT.2020 + ST.2084 PQ）；**跨版本兼容约定**：仅当对端支持 `kInputCapHdr10 (0x0800)` 时才允许发出非 `0` 值（`sanitize_outgoing_color_profile` 强制对旧端降为 `Sdr8Bit`），且 `decode_color_profile()` / `encode_color_profile()` 须原样保留未知未来编号而不拒收或断链 |

`STREAM_COMMIT` 与 `STREAM_COMMITTED` 的 body 以 4 字节非零 `video_stream_id` 开头，须与包头一致。运行中重配的最终 `STREAM_COMMITTED` 追加值为 `2` 的阶段字节。`PROTOCOL_ERROR`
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
| 0 | `kind` | `uint8`，`TOUCH_DOWN=1`、`TOUCH_MOVE=2`、`TOUCH_UP=3`、`TOUCH_CANCEL=4`、`SCROLL=5`、`KEY=6`、`MOUSE=8` |
| 1 | `pointer_id` | `uint8`（`MOUSE=8` 时作为动作类型：`1=Move`、`2=ButtonDown`、`3=ButtonUp`、`4=Scroll`、`5=ReleaseAll`） |
| 2 | `flags` | `uint16`；触控共用：`0x0001` 主键按下、`0x0002` 多指帧、`0x0004` 帧提交、`0x0008` 独立触控板表面、`0x0010` 触控板实体按压、`0x0020` 画布原生触控手势透传（`kInputFlagCanvasTouch`，与 `0x0F00` 互不冲突）、`0x0F00` 触点数掩码；`KEY` 事件专属：`0x0001` KeyDown、`0x0002` KeyRepeat、`0x0004` Consumer Page (0x0C)、`0x0008` ReleaseAll、`0x00F0` 修饰键快照（Shift/Ctrl/Alt/Meta）；`MOUSE` 事件专属：`0x0001` 相对位移（使用 `dx`/`dy`）、`0x0002` 携带有效归一化坐标（`ButtonDown`/`ButtonUp`/`Scroll` 先定位）、`0x0004` 平滑像素滚动（未置位时为离散滚轮格数）、`0x0010` 映射至主屏（无视频模式兜底） |
| 4 | `x` | `float32`，副屏或触控板区域归一化坐标 `0..1` |
| 8 | `y` | `float32`，副屏或触控板区域归一化坐标 `0..1` |
| 12 | `dx` | `float32`，滚动增量、`MOUSE` 相对水平位移（或触控板宽高比等元信息） |
| 16 | `dy` | `float32`，滚动增量或 `MOUSE` 相对垂直位移 |
| 20 | `keycode` | `uint32`：`KEY` 采用 USB HID Usage ID（Page `0x07` / Consumer Page `0x0C`，含 `F13–F20`、`Fn (0xFF)` 与右侧修饰键，置位 `ReleaseAll (0x0008)` 时允许为 0）；`MOUSE` 在 `ButtonDown`/`ButtonUp` 承载按键编号（`1=左键`、`2=右键`、`3=中键`、`4=后退`、`5=前进`），在 `Move` 承载当前按住的按键位掩码（`bit0..4`）供主机区分悬停与拖拽 |
| 24 | reserved | `uint32`，必须为 0 |

`x`/`y`/`dx`/`dy` 必须为有限值；保留位非零、长度不符或未知 `kind` 会被丢弃而不
终止 Session（旧版不识别 `kind=8` 的主控端会安全静默丢弃而不影响会话）。`HostSession` 输入队列溢出淘汰时对 `MOUSE` `ButtonUp`/`ReleaseAll` 施加与 `KeyUp`/`ReleaseAll` 相同的释放保护，并在按键态丢失时补发 `Mouse ReleaseAll` 防卡键。当置位 `kInputFlagTrackpadSurface = 0x0008` 时，触点帧路由至独立触控板手势/物理引擎，不走副屏绝对屏幕触控映射。在 `Reconfiguring` / 重配等待首帧 IDR 期间切入无视频工作模式（`KeyboardTrackpad`/`DrawingTablet`/`InputShare`）时，双端安全取消待完成视频重配并立即恢复 `Streaming`，避免无采集帧时的长时间卡顿。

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
`drift_ppb`。旧版仅支持单向校时的 Host 会静默忽略 Device 发出的 `REQUEST`。
软件阶段与光学呈现的测量口径见 [验证指南](verification.md#性能测量)。

## Golden vectors

`testdata/golden/manifest.txt` 每行格式为：

```text
name | expectation | expected-payload-hex | packet-hex
```

`expectation` 可为 `message`、`video`、`unsupported`、`incomplete` 或
`error:<ErrorCode>`。测试逐字节喂入解码器，因此 golden 同时覆盖部分头、部分载荷、
粘包与错误发生时机。向量字节由协议字段独立构造，测试不会用被测编码器生成期望值。

## 验证

`make test` 运行 Rust workspace、C ABI 和 C++ facade 测试。会话测试通过内存 `ByteIo` 和手动时钟推进状态，可复现超时、重配和恢复。线上布局改动须同步 Rust 测试、[`tests/cpp/`](../tests/cpp/) 与 [`testdata/golden/`](../testdata/golden/)。硬件验证见 [验证指南](verification.md)。
