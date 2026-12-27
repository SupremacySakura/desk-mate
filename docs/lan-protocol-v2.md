# DeskMate 局域网传输协议与安全架构规范（v2）

本文档与 `core/include/deskmate/lan_*.hpp`、`core/src/lan_*.cpp` 及 `core/include/deskmate/protocol.hpp` 实际实现 100% 逐字段对齐。所有多字节整数均采用 **小端序（Little-Endian）**，命名空间为 `deskmate::lan`（协议扩展位于 `deskmate::protocol`）。

> **v2.5.0 基线核对说明**：已对照 `core/include/deskmate/lan_video.hpp`、`core/src/lan_video.cpp`、`core/include/deskmate/lan_fec.hpp` 及 `core/src/lan_fec.cpp` 修正历史设计参数，包括默认分片载荷与 Tailscale 载荷、Pacing 摊开时间、RS-FEC 冗余下限、并发重组槽位、超时与乱序宽限窗口、以及 `LanAbrController` 的抖动阈值 / 降档系数 / 恢复窗口数。

---

## 1. 架构总览与默认端口

| 组件 | 传输层 | 默认端口 / 标识 | 职责 |
| :--- | :--- | :--- | :--- |
| 局域网控制面 | TCP + `EncryptedByteIo` | `19820` (`kDefaultLanControlPort`) | 双向认证握手、既有 `HostSession` / `DeviceSession` 控制/输入/音频/剪贴板/TCP 兜底视频 |
| 局域网视频面 | UDP + RS-FEC + AEAD | `19821` (`kDefaultLanVideoUdpPort`) | 低延迟 Annex-B 视频帧分片加密传输与前向纠错 |
| 局域网广播发现 | UDP 广播 | `19822` (`kDefaultLanDiscoveryUdpPort`) | 无 mDNS 环境下的同网段主机发现 |
| mDNS 服务发现 | mDNS / DNS-SD | `_deskmate._tcp.local.` (`kLanMdnsServiceType`) | 局域网零配置主机发现 |

---

## 2. 零依赖密码学原语（`lan_crypto.hpp` / `lan_crypto.cpp`）

全部采用纯 C++20 零外部依赖实现（无 OpenSSL、无 `__int128`）：

- **`secure_zero(void*, size_t)`**：通过 `volatile uint8_t*` 擦除敏感密钥与临时缓冲区，防止编译器优化消除。
- **`constant_time_equal`**：恒定时间字节比对。
- **哈希与 KDF**：
  - `SHA-256`（32B）、`SHA-512`（64B）
  - `HMAC-SHA256`（RFC 2104 / 4231）
  - `HKDF-SHA256`（RFC 5869 `extract` + `expand`）
  - `PBKDF2-HMAC-SHA256`（RFC 8018，用于 6 位 PIN 码派生，默认 `100,000` 次迭代 `kDefaultPinPbkdf2Iterations`）
- **认证加密（AEAD）**：
  - `ChaCha20-Poly1305`（RFC 8439）：32B 密钥、12B Nonce、16B Poly1305 Tag；`aead_open` 校验失败时立即 `secure_zero` 明文输出缓冲区并返回 `false`。
- **密钥交换与身份签名**：
  - `X25519`（RFC 7748）：基于 `int64_t[16]` 便携域运算与常量时间 Montgomery ladder，自动执行标量 clamping，拒绝全零共享密钥（低阶点）。
  - `Ed25519`（RFC 8032）：`ed25519_derive_public_key`、`ed25519_sign`、`ed25519_verify`，验签严格检查 `S < L` 规范性。
- **设备指纹**：
  - `compute_device_fingerprint(ed25519_pub)`：取 `SHA-256(ed25519_pub)` 前 8 字节编码为 16 位小写十六进制字符串，用作 `device_id` 与二维码 `fp` 字段。

---

## 3. 私网地址白名单红线与离线二维码 URI（`lan_policy.hpp` / `lan_policy.cpp`）

### 3.1 `validate_lan_address(ip, allow_loopback = false)`

纯字符串数值解析，**严禁触发任何系统 DNS 查询（`getaddrinfo`）**。返回 `LanPolicyError`：`Ok`、`InvalidAddress`、`PublicAddressForbidden`、`InvalidPort`、`InvalidPairingUri`。

- **允许的 IPv4 网段**：
  - `10.0.0.0/8`（RFC 1918）
  - `172.16.0.0/12`（RFC 1918）
  - `192.168.0.0/16`（RFC 1918）
  - `169.254.0.0/16`（Link-Local）
  - `100.64.0.0/10`（RFC 6598 CGNAT / 本地虚拟组网）
  - `127.0.0.0/8`：仅当 `allow_loopback == true` 时允许
- **允许的 IPv6 网段**：
  - `fc00::/7`（ULA）
  - `fe80::/10`（Link-Local，支持剥离合法 `%zone_id`）
  - `::1`：仅当 `allow_loopback == true` 时允许
  - IPv4-mapped IPv6（`::ffff:a.b.c.d`）：提取内嵌 IPv4 并按上述 IPv4 白名单复核（例如 `::ffff:8.8.8.8` 返回 `PublicAddressForbidden`）
- **明确拒绝**：所有公网 IP、域名、未指定地址 `0.0.0.0`/`::`、组播、广播 `255.255.255.255`、前导零（如 `192.168.01.1`）或超范围非法格式。

### 3.2 离线二维码 URI 格式

```text
deskmate://pair?v=2&ip=<ip>&port=<1..65535>&fp=<16hex>&tok=<32hex>&name=<percent-encoded>
```

- `v`：必须为 `2`；
- `ip`：必须通过 `validate_lan_address()`（公网 IP 返回 `PublicAddressForbidden`）；
- `port`：`1..65535`；
- `fp`：16 位小写十六进制主机 Ed25519 指纹；
- `tok`：32 位十六进制 128-bit 一次性配对令牌；
- `name`：UTF-8 百分号编码主机名（最长 128 字节）。

---

## 4. 双向认证握手与加密控制通道（`lan_transport.hpp` / `lan_transport.cpp`）

### 4.1 握手帧格式与版本

握手在原始 TCP `ByteIo` 上运行，每帧格式为：`[u16_le payload_len (1 + body_len, body_len <= 1024)] [u8 msg_type] [body]`。当前握手协议版本 `kLanHandshakeVersion = 3`（离线配对二维码 URI 版本 `kPairingUriVersion` 保持为 `2` 以兼容已有扫码格式）。

### 4.2 模式 A：首次配对（`FirstPairPin` / `FirstPairQr`，客户端先证）

为避免离线暴力破解 PIN 预言机（Offline Oracle），`FirstPairPin`（及 `FirstPairQr`）采用**客户端先证（Client-First Proof）**顺序：Host 在收到并验证完完整的客户端 `PairProof` 之前，**绝不**执行 PBKDF2 派生或发送 Host `PairProof`。同时 Host 端 `LanHostServer` 对 `FirstPairPin` 强制最多允许 **1 个**在途握手，并在 PIN 刷新（`pairing_generation` 变更）时立即取消旧在途握手。

1. **Hello 交换（`msg_type = 0x01`）**：
   - Device -> Host 发送 `[u8 ver=3][u8 mode][32B dev_eph_x25519_pub][32B dev_nonce]`（66 字节）；
   - Host -> Device **仅**回复 `[u8 ver=3][u8 mode][32B host_eph_x25519_pub][32B host_nonce]`（66 字节），随后进入 `WaitPeerProof`（不提前计算 `k_auth` 或发送 `PairProof`）。
2. **转录哈希 `th1` 与认证密钥 `k_auth`**：
   - `shared = X25519(local_eph_priv, peer_eph_pub)`（全零共享密钥直接失败）；
   - `th1 = SHA-256("DeskMate-LAN-v2-Hello" || u8(mode) || dev_eph_pub || dev_nonce || host_eph_pub || host_nonce)`；
   - `FirstPairPin`（两阶段派生，Host 仅在收到完整长度客户端 `PairProof` 且通过 `PinAttemptGuard::can_attempt()` 复核后执行）：
     - `pin_key = PBKDF2-HMAC-SHA256(password = pin, salt = th1, iter = pbkdf2_iterations, dkLen = 32)`；
     - `k_auth = HKDF-SHA256(salt = th1, ikm = shared || pin_key, info = "deskmate-v2-pair-auth")`；
   - `FirstPairQr`：
     - `k_auth = HKDF-SHA256(salt = th1, ikm = shared || qr_token, info = "deskmate-v2-pair-auth")`。
3. **身份证明交换（`msg_type = 0x02`，客户端先发）**：
   - 载荷线格式：`[16B Poly1305 Tag][Ciphertext]`；
   - 明文布局：`[32B ed25519_pub][64B ed25519_sig][u8 platform][u8 name_len (<= 128)][name_utf8]`；
   - 签名输入：`"DeskMate-LAN-v2-Proof" || u8(role) || th1`（`Host = 1`、`Device = 2`）；
   - 使用 `k_auth` + 12B Nonce `['P','R','O','F', 0,0,0,0,0,0,0, role_byte]`（`Host = 0x01`、`Device = 0x02`）+ `AAD = th1` 进行 ChaCha20-Poly1305 加密；
   - Host 收到客户端 `PairProof` 后先解密并校验 Ed25519 签名；**仅当校验通过后**，Host 才标记 `PinAttemptGuard::record_success()`、生成并发送 Host `PairProof (0x02)`，并派生会话密钥。
   - **防零计数绕过**：Host 发出 `PairHello (0x01)` 后、验证通过前发生任何失败（包括断连 `IoError`、畸形/截断 `PairProof`、超时 `Timeout`、解密/验签失败 `AuthenticationFailed`），均会且仅会调用一次 `PinAttemptGuard::record_failure()`（连续 5 次失败立即作废当前 PIN 并触发 30 秒冷却期）。因 Host 主动刷新 PIN 而取消的旧握手不计入新 PIN 的失败次数。
4. **会话密钥派生**：
   - `th2 = SHA-256(th1 || dev_ed25519_pub || host_ed25519_pub)`；
   - 通过 4 次独立域分隔 `HKDF-SHA256(salt = th2, ikm = shared, info = ...)` 分别派生：
     - `k_tcp_h2c`（32B）：`info = "deskmate-v2-tcp-h2c"`（Host -> Device 控制/数据密钥）
     - `k_tcp_c2h`（32B）：`info = "deskmate-v2-tcp-c2h"`（Device -> Host 控制/数据密钥）
     - `k_udp_video`（32B）：`info = "deskmate-v2-udp-video"`（UDP 视频分片加密密钥）
     - `session_nonce`（4B LE）：`info = "deskmate-v2-session-nonce"`（按 `uint32_le` 解析，若为 `0` 则置为 `1`）。
   - 待本端末帧发送缓冲完全刷空后正式进入 `Completed` 状态，防止残余握手字节与后续 `EncryptedByteIo` 密文粘连。

### 4.3 模式 B：已信任重连（`TrustedReconnect`，含客户端显式密钥确认）

在已建立的无线会话中请求重连时，移动端沿用握手确认的 IP、控制端口和主机指纹，清除首次配对的 PIN 或二维码，重新加载信任库后执行以下 v3 握手。每次请求只尝试一次，验证失败时不自动降级为首次配对。`platform` 与长度前缀 `device_name` 均纳入签名与转录哈希，防止元数据篡改。

1. Device -> Host 发送 `ReconnectHello (0x03)`：`[u8 ver=3][32B client_eph_pub][32B client_nonce][32B client_ed25519_pub][64B client_sig][u8 platform][u8 name_len (<= 128)][name_utf8]`，其中 `client_sig` 签名输入为 `"DeskMate-LAN-v3-Reconnect-C" || client_eph_pub || client_nonce || u8(client_platform) || u8(client_name_len) || client_device_name`。
2. Host 通过 `trust_verifier(client_ed25519_pub)` 核验对端是否在信任列表中并校验 `client_sig`，通过后执行 X25519 密钥交换得到 `shared`。
3. Host -> Device 回复 `ReconnectAck (0x04)`：`[u8 ver=3][32B host_eph_pub][32B host_nonce][32B host_ed25519_pub][64B host_sig][u8 platform][u8 name_len (<= 128)][name_utf8]`，其中 `host_sig` 签名输入为 `"DeskMate-LAN-v3-Reconnect-H" || client_eph_pub || client_nonce || host_eph_pub || host_nonce || client_ed25519_pub || u8(client_platform) || u8(client_name_len) || client_device_name || u8(host_platform) || u8(host_name_len) || host_device_name`。
   - Host 计算转录哈希 `th = SHA-256("DeskMate-LAN-v3-Reconnect" || client_eph_pub || client_nonce || host_eph_pub || host_nonce || client_ed25519_pub || host_ed25519_pub || u8(client_platform) || u8(client_name_len) || client_device_name || u8(host_platform) || u8(host_name_len) || host_device_name)` 与期望确认标签 `confirm_tag = HMAC-SHA256(k_confirm, "DeskMate-LAN-v3-Reconnect-Confirm" || th)`（其中 `k_confirm = HKDF-SHA256(salt = th, ikm = shared, info = "deskmate-v3-reconnect-confirm")`），此时 Host 进入 `WaitReconnectConfirm`，**不**提前完成握手、写入信任库或驱逐活跃会话。
4. Device 核验 `trust_verifier(host_ed25519_pub)` 与 `host_sig`，计算 `shared`、`th`、`k_confirm` 与 `confirm_tag`，向 Host 发送 `ReconnectConfirm (0x05)`：`[u8 ver=3][32B confirm_tag]`（33 字节），随后同 §4.2 派生 `k_tcp_h2c`、`k_tcp_c2h`、`k_udp_video` 与 `session_nonce`，待 `ReconnectConfirm` 发送缓冲完全刷空后进入 `Completed`。
5. Host 收到 `ReconnectConfirm (0x05)` 后校验 `ver == 3` 并使用 `constant_time_equal` 核验 32B `confirm_tag`；仅当校验通过后才派生会话密钥并进入 `Completed`（彻底阻止重放捕获的 `ReconnectHello` 伪造重连、污染信任库或踢下线正常会话）。

### 4.4 `EncryptedByteIo` 记录帧格式

实现 `deskmate::protocol::ByteIo`，透明承载 `HostSession` 与 `DeviceSession`：

```text
+---------------------------+----------------------+---------------------+
| ciphertext_len (4B LE)    | Poly1305 Tag (16B)   | Ciphertext (N B)    |
+---------------------------+----------------------+---------------------+
```

- `ciphertext_len` 必须满足 `1 <= ciphertext_len <= 65568`；
- **AAD**：4 字节 `ciphertext_len` 小端头部；
- **96-bit Nonce**：`[uint32_le session_nonce][uint64_le record_seq]`（从 0 严格单调递增，达到 `UINT64_MAX` 前拒绝继续加密防 Nonce 复用）；
- 支持底层 `IoStatus::WouldBlock` 与部分读写缓冲；任何 Tag 校验失败或非法长度将立即返回 `IoStatus::Error` 并锁定错误状态。

---

## 5. 协议扩展（`kWireVersion = 1` 向后兼容）

### 5.1 能力位

在 `HostCapabilities::input_capabilities` 中新增：
- `kInputCapLanUdpFec = 0x1000`：声明支持局域网 UDP/RS-FEC 视频通道。

### 5.2 `0x1B` `ControlOpcode::LanVideoConfig`（12 字节 LE）

| 偏移 | 长度 | 类型 | 字段 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| 0 | 1 | `uint8` | `version` | 固定为 `1` |
| 1 | 1 | `uint8` | `flags` | 有效掩码 `kLanVideoConfigValidFlagsMask = 0x0F`：bit0 `0x01` = `kLanVideoConfigFlagAck`（确认响应）；bit1 `0x02` = `kLanVideoConfigFlagFallbackTcp`（回退加密 TCP）；bit2 `0x04` = `kLanVideoConfigFlagMultiBlockUdp`（协商启用 UDP v2 36 字节多块小矩阵 FEC）；bit3 `0x08` = `kLanVideoConfigFlagUdpAudio`（协商启用独立 `'D','A'` UDP 音频通道，Host 仅在 UDP 套接字已绑定且健康时在 ACK 中回显） |
| 2 | 2 | `uint16_le` | `udp_port` | 接收端 UDP 端口（`FallbackTcp` 时可为 `0`） |
| 4 | 2 | `uint16_le` | `max_shard_payload` | `256..1400`（协议结构体字段默认初值 `1200`；`LanVideoFragmenter` 默认使用 `kDefaultLanShardPayload = 1260`，CGNAT/Tailscale 使用 `kTailscaleLanShardPayload = 1120`；`FallbackTcp` 时可为 `0`） |
| 6 | 1 | `uint8` | `fec_mode` | `0 = Auto`, `1 = Off`, `2 = High` |
| 7 | 1 | `uint8` | `key_epoch` | 密钥轮换代次 |
| 8 | 4 | `uint32_le` | `video_stream_id` | 关联视频流 ID |

### 5.3 `0x1C` `ControlOpcode::LanTransportFeedback`（28 字节 LE）

接收端每 250 ms 结算一次。窗口内有已结算的 UDP 帧时，经加密 TCP 控制通道上报下列消息。空窗口跳过上报，保留上一轮码率决策。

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

---

## 6. UDP 视频分片加密、RS-FEC 与 ABR（`lan_fec.hpp` / `lan_video.hpp`）

### 6.1 32 字节 UDP 分片头（`LanVideoShardHeader`）与 AEAD 封装

每个 UDP 数据报布局：`[32B Header (明文 AAD)] [16B Poly1305 Tag] [Ciphertext (shard_size B)]`。

| 偏移 | 长度 | 类型 | 字段 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| 0 | 2 | `char[2]` | `magic` | `'D', 'V'` |
| 2 | 1 | `uint8` | `version` | 固定为 `1` |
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

- **96-bit AEAD Nonce**：
  - `[0..3]`：`uint32_le(session_nonce ^ (uint32_t(key_epoch) << 24))`
  - `[4..7]`：`uint32_le(frame_seq)`
  - `[8..9]`：`uint16_le(shard_index)`
  - `[10..11]`：`uint16_le(0)`
- **单帧上限与 TCP 兜底**：
  - `LanVideoFragmenter` 默认 `kDefaultLanShardPayload = 1260`（Wi-Fi/PPPoE/VLAN MTU 安全：`1260 + 36 (v2 头) + 16 (Tag) + 8 (UDP) + 20 (IPv4) = 1340 B`）；
  - WireGuard/Tailscale 1280 B MTU 安全值 `kTailscaleLanShardPayload = 1120`（`1120 + 36 + 16 + 8 + 20 = 1200 B < 1280 B`）；
  - 单块 v1 模式（`kMaxLanDataShards = 200`）：默认单帧 UDP 上限为 `200 * 1260 = 252,000` 字节（Tailscale 下为 `224,000` 字节）；
  - 多块 v2 模式（`kMaxLanV2BlocksPerFrame = 64`、`kMaxLanV2BlockDataShards = 32`）：默认单帧 UDP 上限为 `64 * 32 * 1260 = 2,580,480` 字节（Tailscale 下为 `2,293,760` 字节）；
  - 超过当前上限时 `LanVideoFragmenter::fragment_and_encrypt()` 返回 `ExceedsUdpBlockLimit`，由上层通过加密 TCP 通道发送该帧。
- **发包 Pacing**：当总分片数 `> 12`（`kLanPacingShardThreshold = 12`）时，返回 `pacing_interval_us = 750 / (total - 1)`，将突发发送平滑摊开在 `kLanPacingMaxSpreadUs = 750 us` 内；总分片数 `<= 12` 时 `pacing_interval_us = 0`。

### 6.2 GF(2^8) 系统性 Cauchy RS-FEC 与动态冗余策略

- 有限域 `GF(2^8)` 采用本原多项式 `0x11D`（$x^8 + x^4 + x^3 + x^2 + 1$），预计算 exp/log 查表与 Cauchy 编码矩阵（支持 NEON / SSSE3 / SSE2 SIMD 加速；`k <= 32` 时使用栈上矩阵避免堆分配）。
- **零丢包快路径**：若数据片 `0..k-1` 全部到达，`decode_missing()` 零矩阵运算直接返回成功（`used_fast_path = true`）。
- **动态冗余策略（`LanFecPolicy::compute_parity_shards`）**：
  - `Off`：`m = 0`；
  - `Auto`：
    - 基础比例：`loss_ppm < 5,000` 为 `10%`、`5,000..29,999` 为 `20%`、`>= 30,000` 为 `30%`；
    - 关键帧（I/IDR）：比例取 `max(基础比例, loss_ppm >= 5,000 ? 30% : 25%)`，下限为 `k >= 4 ? 3 : 2` 片；
    - 普通 P 帧：按基础比例向上取整，下限为 `k >= 2 ? 2 : 1` 片（保证常见 2 包突发丢包不会直接打断 P 帧）；
  - `High`：普通 P 帧 `max(2, ceil(k * 30%))`，关键帧 `max(3, ceil(k * 40%))`；
  - 所有模式均受限于 `m <= 55`（`kMaxLanFecParityShards`）且 `k + m <= 255`（`kMaxFecTotalShards`）。

### 6.3 接收重组、超时丢弃、乱序宽限与 AIMD ABR

- **8 槽位并发重组（`LanVideoReassembler`，`kMaxInFlightLanVideoFrames = 8`）**：
  - 严格校验 `session_nonce`、`video_stream_id`、`key_epoch` 与 AEAD Tag；
  - 乱序到达自动归位、重复分片静默去重；
  - 收到任意 `k` 个有效分片即可交帧（或按乱序宽限暂存）。交帧后若还有分片未到，只保留接收位图和元数据，最多保留最近 16 条记录。后到的原始片或校验片仍须通过认证和去重，只参与统计，不再解码。分片到齐、交帧后超过 `kMaxLanFrameWaitUs = 30 ms` 或记录被覆盖时结算一次。FEC 恢复次数按解码时是否重建数据记录，即使原始片随后补齐，恢复次数仍保留。
  - **紧窗口乱序宽限**：`reorder_grace_us_` 默认为 `0`（兼容旧的立即零队头阻塞驱逐）；启用时（如 `kDefaultLanReorderGraceUs = 12 ms`），非关键帧在有更新鲜的旧不完整槽位时最多暂存 `kMaxLanHeldFrames = 3` 帧，使迟到分片或 FEC 校验片有机会补齐后按 `frame_seq` 升序释放；关键帧到来时立即清空旧暂存帧以维持零队头阻塞，且不会将已完整暂存的旧帧误计为不可恢复丢帧。
  - 每帧的实收、应收和恢复情况在同一个反馈窗口入账。未收齐的在途帧可以跨窗口。新的 UDP 帧重组完成并释放时，若序号有缺口，整帧缺失计入不可恢复帧数，部分到达的帧单独结算一次。整帧缺失时无法确定分片数，不推算分片丢包率。大帧回退 TCP 不占用 UDP 序号。为兼容旧主机，跨 TCP 视频帧不按缺号推断整帧丢失。
  - **帧级等待超时（`expire_stale_frames`）**：`target_frame_interval_us == 0` 时为 `kMaxLanFrameWaitUs = 30,000 us`；否则为 `clamp(3 * target_frame_interval_us, 25,000 us, 35,000 us)`。当有更新帧被乱序宽限暂存时，阻塞槽位的有效超时收紧为 `min(max_wait, reorder_grace_us_)`。超时仍不足 `k` 片则立即丢弃并记为 `unrecoverable_frames`，触发节流周期为 `kLanIdrThrottleUs = 250 ms` 的 `RequestIdr` 请求信号。
  - 等待恢复时，丢弃依赖缺失帧的 UDP 差分帧。UDP 头只有恢复标志，无法携带请求编号。主机将请求交给 `HostSession`，由加密 TCP 发送带匹配编号的关键帧，之后恢复 UDP。旧主机发来的已认证 UDP 关键帧可恢复解码，但无法确认会话请求。
- **AIMD 自适应码率（`LanAbrController`）**：
  - 构造函数默认 `min_bitrate_kbps = 6000`（内部下限钳位不低于 `1000 kbps`）；两个桌面端默认从 24 Mbps 起步，自动上限 80 Mbps。客户端设置了最高码率时取它和局域网上限的较小值；`set_max_bitrate_kbps()` 允许用户上限低于默认 6 Mbps 下限（如 5 Mbps），放宽上限后自动恢复原 6 Mbps 下限并保留当前网络降档结果。
  - **空报告忽略**：当 `rx_bitrate_kbps == 0 && loss_ppm == 0 && fec_recovered_frames == 0 && unrecoverable_frames == 0` 时直接返回当前目标码率，不推进连续好/差窗口计数。
  - **降档**：连续 **2 个**窗口出现 `unrecoverable_frames > 0` 或 `loss_ppm > 40,000`（4%）或 `jitter_us > 25,000`（25 ms）时，乘性降低为 **`0.85x`（`17/20`，降幅约 15%**，不低于 `min_bitrate_kbps()`），并清零连续差窗口计数。
  - **升档**：连续 **4 个**窗口（约 1 秒）保持 `unrecoverable_frames == 0`、`loss_ppm < 10,000`（1%）且未触发差窗口（`jitter_us <= 25,000`）时，提高 **`+10%`**（每次至少 `+1 kbps`，不超过 `max_bitrate_kbps_`），并清零连续好窗口计数。

### 6.4 UDP v2 多块分片（`0x04`）与独立 UDP 音频通道（`0x08`）

- **`kLanVideoConfigFlagMultiBlockUdp (0x04)`**：双方在 `LanVideoConfig (0x1B)` 请求与 ACK 中同时置位 `0x04` 时启用 36 字节 UDP v2 多块小矩阵 FEC 分片头（在 32 字节基准头末尾追加 `block_index`、`block_total` 与 `block_payload_bytes`，单块上限 `kMaxLanV2BlockDataShards = 32`，每帧最多 `kMaxLanV2BlocksPerFrame = 64` 块，Nonce `[10..11] = 0x8000 | block_index`）；未置位时回退兼容 32 字节 v1 分片头。
- **`kLanVideoConfigFlagUdpAudio (0x08)`**：双方在 `LanVideoConfig (0x1B)` 中协商启用独立 `'D','A'` UDP 音频数据报通道（28 字节显式小端头部 + 16 字节 Poly1305 Tag + 加密 PCM，`kLanUdpAudioVersion = 1`，支持 `kLanUdpAudioFlagRedundant = 0x01` 的 1 帧前向冗余，`kLanUdpAudioRedundancyMaxGapNs = 50 ms`、`kLanUdpAudioReorderTimeoutNs = 12 ms`、`kMaxLanUdpAudioPayloadBytes = 4088`）。Nonce `[10..11] = 0x4000`，与视频 v1（`0x0000`）和 v2（`0x8000..0x803F`）严格正交隔离；Host 仅在 UDP 套接字已绑定且健康时于 ACK 回显 `0x08`，未启用或 TCP 回退时自动走加密 TCP `MessageType::Audio (0x02)`。

详细字节偏移与参数见 [docs/protocol.md](./protocol.md) 的「局域网 UDP v2 多块小矩阵 FEC」与「局域网独立 UDP 音频通道」章节。

---

## 7. USB-LAN 同设备去重仲裁（`DeviceTransportArbiter`）

以 `device_id`（主机/客户端 Ed25519 指纹）为键维护 USB 与 LAN 双链路状态，默认 `TransportPreference::UsbFirst`：
- LAN 在线时 USB 接入 -> 返回 `SwitchLanToUsb`，活动通道切至 `Usb` 且标记 `lan_silenced = true`；
- USB 拔出 -> 若 `auto_fallback_lan == false` 返回 `Disconnect`；若 `auto_fallback_lan == true` 且 LAN 在线则返回 `SwitchUsbToLan` 并解除 `lan_silenced`；
- 支持 `LanPreferred`、`UsbOnly`、`LanOnly` 显式覆盖。
