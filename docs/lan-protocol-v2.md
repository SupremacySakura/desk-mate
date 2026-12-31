# 私有局域网协议

本协议适用于私有局域网与 IP-over-USB。字段按显式小端编码。地址、握手、媒体封装由 [`deskmate-protocol`](../rust/crates/deskmate-protocol/src/) 定义，连接与发现由 [`deskmate-transport`](../rust/crates/deskmate-transport/src/) 实现。

## 端口、发现与准入

| 服务 | 默认值 | 用途 |
| --- | --- | --- |
| TCP 控制 | `19820` | 认证握手、会话消息、输入和媒体回退 |
| UDP 媒体 | `19821` | 加密视频分片与可协商的音频数据报 |
| UDP 发现 | `19822` | 广播发现、单播回应 |
| DNS-SD | `_deskmate._tcp.local.` | mDNS 服务发现 |

[`lan_policy.rs`](../rust/crates/deskmate-protocol/src/lan_policy.rs) 仅解析数值地址。允许 RFC 1918、IPv4 链路本地、CGNAT、IPv6 ULA 和链路本地网段。显式启用时允许 loopback，IPv4-mapped IPv6 按内嵌 IPv4 校验。发现回应可携带 `usbIps`，每个地址仍须通过私网校验。

离线配对 URI 为 `deskmate://pair?v=2&ip=<ip>&port=<port>&fp=<16hex>&tok=<32hex>&name=<encoded>`。端口范围为 1–65535，`fp` 指定主机身份，`tok` 为一次性令牌，名称按 UTF-8 百分号编码。

## 握手与加密记录

握手版本为 3，TCP 帧由 2 字节 LE 载荷长度、1 字节消息类型及最多 1024 字节 body 组成。首次配对可用 PIN 或二维码，客户端先发送认证证明，Host 核验后才回复证明。已配对重连核验持久化身份，并由客户端确认会话密钥。握手完成且发送缓冲排空后进入加密记录状态。消息布局、签名输入和派生规则见 [`lan_transport.rs`](../rust/crates/deskmate-protocol/src/lan_transport.rs)。

`EncryptedByteIo` 记录为 `[u32_le 密文长度][16 B tag][密文]`，密文长 1–65,568 字节。长度参与认证；发送与接收采用独立密钥和顺序，各自维护记录序号。无效长度或认证失败终止该记录流。

## 控制消息

Host 通过 `input_capabilities & 0x1000` 宣告 UDP/FEC 支持。两端经加密 TCP 协商 UDP 端口及能力，未达成或 UDP 不可用时走 TCP。

### LanVideoConfig（0x1B）

12 字节 LE body。

| 偏移 | 长度 | 类型 | 字段 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| 0 | 1 | `uint8` | `version` | 固定为 `1` |
| 1 | 1 | `uint8` | `flags` | 有效掩码 `kLanVideoConfigValidFlagsMask = 0x0F`：bit0 `0x01` = `kLanVideoConfigFlagAck`（确认响应）；bit1 `0x02` = `kLanVideoConfigFlagFallbackTcp`（回退加密 TCP）；bit2 `0x04` = `kLanVideoConfigFlagMultiBlockUdp`（协商启用 UDP v2 36 字节多块小矩阵 FEC）；bit3 `0x08` = `kLanVideoConfigFlagUdpAudio`（协商启用独立 `'D','A'` UDP 音频通道，Host 仅在 UDP 套接字已绑定且健康时在 ACK 中回显） |
| 2 | 2 | `uint16_le` | `udp_port` | 接收端 UDP 端口（`FallbackTcp` 时可为 `0`） |
| 4 | 2 | `uint16_le` | `max_shard_payload` | `256..1400`（协议结构体字段默认初值 `1200`；`LanVideoFragmenter` 默认使用 `kDefaultLanShardPayload = 1260`，CGNAT/Tailscale 使用 `kTailscaleLanShardPayload = 1120`；`FallbackTcp` 时可为 `0`） |
| 6 | 1 | `uint8` | `fec_mode` | `0 = Auto`, `1 = Off`, `2 = High` |
| 7 | 1 | `uint8` | `key_epoch` | 密钥轮换代次 |
| 8 | 4 | `uint32_le` | `video_stream_id` | 关联视频流 ID |

### LanTransportFeedback（0x1C）

接收端每 250 ms 结算一次。窗口内有已结算的 UDP 帧时，经加密 TCP 控制通道上报下列消息。已收到过 UDP 视频且后续 600 ms 无有效视频分片时，客户端也可上报空窗口。空窗口不更新 ABR 目标。

| 偏移 | 长度 | 类型 | 字段 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| 0 | 1 | `uint8` | `version` | 固定为 `1` |
| 1 | 1 | `uint8` | `flags` | 保留，当前为 `0` |
| 2 | 2 | `uint16_le` | `reserved` | 保留，必须为 `0` |
| 4 | 4 | `uint32_le` | `rtt_us` | 往返时延（微秒） |
| 8 | 4 | `uint32_le` | `jitter_us` | RFC 3550 到达抖动估计（微秒） |
| 12 | 4 | `uint32_le` | `loss_ppm` | 已结算帧缺失的分片总数 / 这些帧应收的数据与校验分片总数，换算为百万分比并向下取整 |
| 16 | 4 | `uint32_le` | `fec_recovered_frames` | 窗口内 RS-FEC 成功恢复帧数 |
| 20 | 4 | `uint32_le` | `unrecoverable_frames` | 窗口内不可恢复丢弃帧数 |
| 24 | 4 | `uint32_le` | `rx_bitrate_kbps` | 本窗口收到的 UDP 数据报速率（kbps），含分片头、认证标签、冗余及重复包 |

## UDP 视频分片

UDP 视频数据报为 `[分片头][16 B tag][加密分片]`，完整分片头参与认证。v1 为单块 32 字节头，v2 由 `0x1B` 的 `0x04` 位协商。

| 偏移 | 长度 | 类型 | 字段 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| 0 | 2 | `char[2]` | `magic` | `'D', 'V'` |
| 2 | 1 | `uint8` | `version` | `1` 或 `2`，与分片头长度一致 |
| 3 | 1 | `uint8` | `flags` | bit0 `KeyFrame` (`0x01`), bit1 `RecoveryIdr` (`0x02`), bit2 `FecParity` (`0x04`) |
| 4 | 4 | `uint32_le` | `session_nonce` | 会话随机数 |
| 8 | 4 | `uint32_le` | `video_stream_id` | 视频流 ID（不匹配直接丢弃） |
| 12 | 4 | `uint32_le` | `frame_seq` | 帧序号 |
| 16 | 1 | `uint8` | `shard_index` | 分片索引 `0 .. data_shards + parity_shards - 1` |
| 17 | 1 | `uint8` | `data_shards` | 数据片数 `k`（`1..200`） |
| 18 | 1 | `uint8` | `parity_shards` | 校验片数 `m`（`0..55`，且 `k + m <= 255`） |
| 19 | 1 | `uint8` | `key_epoch` | 密钥代次 |
| 20 | 4 | `uint32_le` | `frame_total_bytes` | 原始 Annex-B 帧总字节数（末片零填充对齐） |
| 24 | 8 | `uint64_le` | `timestamp_us` | 帧时间戳（微秒） |

v2 在偏移 32、33、34 依次增加 `block_index: u8`、`block_total: u8`、`block_payload_bytes: u16`。每块最多 32 数据片，每帧最多 64 块。v1 每帧最多 200 数据片。默认分片载荷 1260 B，Tailscale 采用 1120 B；超出协商预算的帧回到 TCP。Pacing 由 [`lan_video.rs`](../rust/crates/deskmate-protocol/src/lan_video.rs) 定义，当前总分片大于 12 时使用 750 µs 摊开预算，突发上限 4 片。

## 重组、恢复与码率

- RS-FEC 使用系统性 Cauchy 编码。自动模式随丢包调整冗余，对关键帧增加保护；自动模式下至少两数据片的普通帧有两校验片保底。收到足够分片即能恢复，数据片完整时跳过重建。
- 接收端核验会话、流、密钥代次及认证标签，对有效分片去重。重组保留 8 个在途槽位，客户端使用 12 ms 乱序宽限。已交付帧的迟到分片可参与统计，解码只交付一次。
- 发现不可恢复的参考帧缺失时立即隔离依赖帧。IDR 请求间隔至少 250 ms。冷却期间再次丢失参考帧时保留待发请求，收到新关键帧后可取消。
- 已建立的 UDP 视频链路持续发出至少两帧且 1.2 秒无接收反馈进展时，Host 通过 `0x1B` 的 `Ack | FallbackTcp` 通知客户端，以关键帧恢复 TCP 视频。非零 UDP 端口允许客户端在收到 TCP 画面后有限次尝试重新协商 UDP。没有新帧的静态桌面不会仅因缺少反馈而触发回退。TCP 回退帧不占 UDP 帧序号。
- 有样本的反馈推进自适应码率。连续两个差窗口将目标降至 0.85 倍，连续四个健康窗口提高 10%，上下限以及用户码率上限由 Host 约束。反馈与控制参数见 [`LanAbrController`](../rust/crates/deskmate-protocol/src/lan_video.rs)。

## UDP 音频

`0x1B` 的 `0x08` 位启用独立下行 UDP 音频，Host 仅在 UDP 可用时确认。数据报为 28 字节 `DA` 头、16 字节 tag 和加密 PCM 载荷。默认 5 ms、48 kHz、立体声 S16LE PCM，每包 1004 B。可发送上一音频片的冗余副本，接收方按序号去重。未协商时继续通过加密 TCP 的 `0x02` 发送。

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

## 链路仲裁

同一设备可经 USB 和 LAN 同时发现。已认证身份用于合并设备；Host 路由选举及移动端运行时负责会话切换，避免两个连接同时向同一工作区推流。具体策略见 [桌面传输](../rust/crates/deskmate-transport/src/) 与 [移动运行时](../rust/crates/deskmate-mobile-engine/src/)。
