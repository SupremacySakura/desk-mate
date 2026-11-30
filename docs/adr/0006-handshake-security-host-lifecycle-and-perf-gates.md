# 以限时握手和分层门禁约束主机生命周期

Status: proposed

DeskMate 只从双方能力交集中选择编码器、像素格式和显示配置。Host 负责等待 `CLIENT_HELLO`、`READY`、`STREAM_COMMITTED` 的各 2 秒初始超时；Device 负责等待 `STREAM_PREPARE`、`STREAM_COMMIT` 和匹配新流的首个有效 IDR 的各 2 秒初始超时。无能力交集或不支持的 `proto_rev` 先尽力返回明确错误再终止 Session。未知顶层类型和 V1 不支持的音频消息返回 `UNSUPPORTED_MSG_TYPE` 并丢弃；只有消息结构非法或状态机明确禁止时才终止或回到 IDLE。Host 收到 `STREAM_COMMITTED` 后才发送新流 IDR。

调试 TCP 只承载单向视频，代码级拒绝输入消息，不作为 V1 产品链路。USB 网络共享若成为 Plan B，只允许绑定 USB 点对点接口或 loopback，启用输入前必须完成一次性配对码确认、对端公钥持久化、加密传输和用户显式授权。AOA 的设备字段和 Session Nonce 只做一致性校验，不构成密码学认证。

Mac 系统睡眠直接结束 Session；锁屏停止采集、编码及输入注入，解锁后重验资源。录屏权限撤销停止视频并返回错误，辅助功能权限撤销只关闭输入注入并保留视频。虚拟屏创建失败保留控制通道并报告 `DISPLAY_CREATE_FAILED`，禁止自动重连形成失败循环。

Gate 4A 仅验证四时间戳校准、软件分阶段打点及至少 240fps 摄影测量可复现，不设性能通过阈值。Gate 1–3 和 4A 通过后才启用 60Hz 原生分辨率下软件 P95 不超过 15ms、相对光子延迟 P95 不超过 40ms 的 V1 性能退出门禁；降低原生分辨率以达标属于产品范围变更，必须另经 ADR 确认。

## 修订记录（2026-11-30）

- **macOS 锁屏持续推流与反向触控**：基于真机使用需求，macOS Host 适配层在系统锁屏期间不再暂停采集、编码或反向触控注入，而是保持虚拟屏会话与推流链路活跃（并在解锁/唤醒时触发关键帧与采集流自愈），以便用户继续查看副屏并通过平板反向输入解锁。核心层 `HostSession::handle_host_event(HostEvent::ScreenLocked)` 仍保留原语义供需要严格锁屏暂停的宿主或契约测试使用。
- **Windows 锁屏保活与解锁自动恢复**：Windows Host 适配层同样在系统锁屏期间（`WTS_SESSION_LOCK`）不再终止 USB 会话或销毁虚拟屏，仅重置并暂停反向触控注入，同时在 DXGI 采集遇到安全桌面 `DXGI_ERROR_ACCESS_LOST` 时保持会话心跳与最后一帧保活；解锁（`WTS_SESSION_UNLOCK`）或系统唤醒后立即重建桌面复制并请求关键帧恢复推流。
- **主控端主动断开与 USB 轻量待机单边重连**：macOS / Windows Host 在用户手动断开设备时发送 `PROTOCOL_ERROR(PeerDisconnected=21)`，立即销毁虚拟屏与采集管线，但保留底层 USB Bulk IN 轻量待机监听（忽略残留非 `CLIENT_HELLO` 帧与旧 OUT 超时）；设备端据此区分「主动断开」与「意外中断」并展示「重新连接」按钮，用户仅在设备端点击即可单边唤醒主控端恢复副屏，避免无其他物理显示器时无法操作电脑端恢复。
- **虚拟屏创建失败重试上限与帧率切换重建**：macOS Host 在因刷新率或分辨率变化重建虚拟屏前会先串行等待旧采集管线停止，并允许最多 3 次短退避重试以吸收系统唤醒或屏幕参数切换瞬态；超过上限后停止自动重试，保持控制通道存活并向界面报告 `DISPLAY_CREATE_FAILED`，避免形成无限失败循环。
