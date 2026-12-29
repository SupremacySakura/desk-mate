# Phase 1 全量只读体检归档（v2.5.2 / `3d84d6f`）

- **审计日期**：2026-12-29
- **审计对象**：`v2.5.2`（提交 `3d84d6f`，工作区干净；原维护锚点为 `v2.5.1` / `7e21a86`）
- **自 v2.5.1 以来代码差异**：`0539fb1`（鸿蒙平板设置页切换修复 + 1 个脚本接入 CI）、`c96faf0`（macOS VideoToolbox XPC 死锁修复、诊断日志环与报告导出）、`3d84d6f`（v2.5.2 版本号与发版元数据）。
- **审计方式**：严格只读（B1–B7 分三波完成 + 主 Agent 源码抽检复核 + 本地全量自动化基线实跑）。

---

## 一、本地自动化基线实跑记录（`v2.5.2` / `3d84d6f`）

| 检查项 | 命令 | 结果 | 实测详情 |
| --- | --- | --- | --- |
| Rust 工作区 + C ABI + C++ facade | `make test` | PASS | Rust workspace 全部单元测试 + `tests/cpp/` 156+ 项 + `cpp_facade_smoke` 全通过 |
| Rust 格式与 clippy | `make test-lint` | PASS | `cargo fmt --check` + `clippy --all-targets -- -D warnings` 零告警 |
| 桌面共享核心 | `cargo test` + `clippy` (`desktop-core/Cargo.toml`) | PASS | 120 项测试通过，clippy `-D warnings` 零告警 |
| 桌面 GPUI 工作区 | `cargo test --manifest-path desktop/Cargo.toml` | PASS | 81 项测试通过（`deskmate-app` 69 / `platform` 4 / `ui` 5 / `ui-kit` 3） |
| macOS Host 原生单测 | `make -C apps/macos-host test` | PASS | 18 个原生测试通过（含 `c96faf0` HDR10/并发压测） |
| macOS Host 集成打包契约 | `make -C apps/macos-host app-test` | PASS | 全部 host 契约校验通过（本地补齐 `V-002` 在 `v2.5.2` 的 macOS 验证证据；注 `Bridge.cpp:1860` 有 1 处 unused variable 编译告警） |
| Android 纯 Java 逻辑测试 | `bash apps/android-client/tests/run_java_tests.sh` | PASS | 实际共 21 个 `*Test.java` 全部通过 |
| HarmonyOS ArkTS 契约脚本 | 全部 8 个 `apps/harmonyos-client/tests/run_*.py` | PASS | 8/8 全部通过（实证 `V-001` 剩余 7 脚本均仅依赖 `python3` + `node`/`jsc`，可入 Ubuntu CI） |
| 远程 Windows 构建机连通性 | `nc -z -w 3 192.168.101.76 22` | 在线 | TCP 22 连通；Phase 1 不触发写盘构建，Windows 正式构建与 `ctest` 留待 Phase 2 改动后用 `scripts/build-windows-remote.sh --verify` 执行 |

---

## 二、分批次详细发现汇总

### B1 · 共享 Rust 核心（`deskmate-protocol` / `deskmate-mobile-core` / `deskmate-mobile-engine`）
- **P0**：无
- **P1（4 项）**：
  - `B1-01` [高可信风险] `runtime.rs:3771, 4441`：过期退出 USB/LAN worker 在 `is_*_current()` 守卫外调用 `clear_transient_session_state()`，清空新会话命令队列（含 `SetSurface`/切模式）、剪贴板与麦克风缓冲。
  - `B1-02` [高可信风险] `runtime.rs:2314-2385, 3120-3137`：`start_native_mic` 硬编码 `callback_token = 0`，`stop_native_mic` 未置 `local_muted` 也未递增代际，迟到 PCM 回调会继续写入 `mic.ring` 并污染 RMS。
  - `B1-03` [高可信风险] `engine.rs:222-228, 290-298`：`restore_previous_stream()` 忽略 `open_stream(stream)` 失败，导致 `active_stream = None` 但会话仍处 `Streaming`，永久黑屏且 stall 恢复失效。
  - `B1-04` [高可信风险] `device_session.rs:1232,1275,1311`、`runtime.rs:1039,1099`、`scheduler.rs:1045`、`session.rs:934`：4 处队列无上限增长（消费阻塞或 `WouldBlock` 时 OOM 风险）。
- **P2（7 项）**：`B1-05` `HostSession` `AwaitingFirstIdr` 解除超时且每 150ms 无限重试 `StreamCommit`（`host_session.rs:2023-2056`）；`B1-06` `set_surface_owned(null)` 150ms 超时与 `*ack + 1` 竞态（`runtime.rs:1569-1635`）；`B1-07` 跨外部回调/阻塞平台调用持锁及非防毒 `.lock().unwrap()`（`lifecycle.rs:242,349`、`runtime.rs:2314-2405`、`scheduler.rs`）；`B1-08` `lan_worker_main` 重连首次 `connector.connect()` 失败即放弃剩余 3 次重试预算（`runtime.rs:3950-3954`）；`B1-09` 异常退出未停原生麦克风且未重置 `DisplayTouchController`（笔尖卡住可致所有触摸失效，`runtime.rs:3771,4441`、`runtime_touch.rs:228`）；`B1-10` 拥塞恢复 ID 污染 `K_LOCAL_MODE_RECOVERY_BIT` 命名空间（`scheduler.rs:1168-1180,1523,1635-1645`）；`B1-11` `DeviceSession` 重配置中止后重复 `StreamCommit` 误杀会话及 `Resume` 超时误记活跃 `config_id`（`device_session.rs:1116,1523,1834`）。
- **P3（1 组）**：`B1-12` 误触防掌压残留触点、非 `Streaming` 丢弃 `StatusReport(stop)`、`DeviceTransportArbiter` map 单调增长、`EncryptedByteIo::read` 关闭清理、`set_surface(null)` 失败路径与 `DisplayTransitionState` 关键帧基线（后者已由 B5-02 证实）。

### B2 · 传输层、桌面 C ABI 与移动 FFI（`deskmate-transport` / `cabi` / `android-ffi` / `ohos-ffi`）
- **P0**：无
- **P1（4 项）**：
  - `B2-01` [高可信风险] `deskmate-ohos-ffi/src/runtime_bridge.rs:118-127`：`dm_ohos_runtime_destroy` 对 `NULL` 句柄仍执行 `Box::from_raw(handle)` 造成 UB/崩溃。
  - `B2-02` [高可信风险] `deskmate-ohos-ffi/src/video_abi.rs:95-249`：C ABI 全部入口缺失 `handle`/`out` 空指针检查。
  - `B2-03` [高可信风险] `deskmate-ohos-ffi/src/runtime_bridge.rs:737-753`、`mic_capturer.rs:205`：鸿蒙静音状态切换 AEC/NS 时硬编码 `start_muted = false`，静默取消静音（隐私缺陷）。
  - `B2-04` [高可信风险] `deskmate-transport/src/lan_client_service.rs:695,1845,2253`：`async_ready_frames` 无界增长（对比音频队列限 32 帧）。
- **P2（5 项）**：`B2-05` OHOS `MicCapturer::on_error` 空实现不置 `needs_reopen`；`B2-06` `lan_service_ffi.rs`（75 处）与 `deskmate-transport`（93 处）在 `panic = "abort"` 下普遍 `.lock().unwrap()`；`B2-07` `DmUdpSocket`/`DmTcpByteIo`/`DmTcpListener` 持锁跨 socket I/O；`B2-08` `ensure_video_config` 6 次后永久放弃且 host 固定临时 UDP 端口（待验证）；`B2-09` 握手后 `trust_device` 写盘错误静默忽略。
- **P3（2 组）**：`B2-10` 进程全局 `LAST_LAN_USER_INITIATED` 跨实例共享；`B2-11` IPv6 不可取消连接、Windows 64 网卡上限、discovery loopback 过滤、同步 PBKDF2 与音频无退避重开。

### B3 · macOS Host、`desktop-core` 与 `UsbNetHelper-rs`
- **P0**：无（`c96faf0` VideoToolbox XPC 死锁修复与 `desktop-core` 生产无 panic 均已核实稳健）
- **P1（4 项）**：
  - `B3-01` [高可信风险] `CapturePipeline.swift:1110-1200`：`start()` 跨异步等待后未检查 `stopping`，竞态产生僵尸 `SCStream` 泄漏与常驻紫点。
  - `B3-02` [高可信风险] `AppControllerCapture.swift:442-460,825-835,1082-1120`：`startCaptureIfNeeded` 与 `stopCapture` 竞态覆写 `channel.capture` 未停旧管线。
  - `B3-03` [高可信风险] `DMVirtualHID.m:266-336`：`sendContacts` 与 `invalidate` 无同步导致 `IOHIDUserDeviceRef` UAF/空指针解引用。
  - `B3-04` [高可信风险] `UsbNetHelper-rs/src/usb_rndis.rs:902-970,1218-1266,1838`：1.5s 未排空传输时跳过释放接口与关闭句柄，引发重连 `LIBUSB_ERROR_BUSY` 及退出时 `libusb_exit` 竞态。
- **P2（8 项）**：`B3-05` `updateStreamQuality()` 在 `SCStream.updateConfiguration()` 完成前切换 NV12 编码器；`B3-06` `VideoEncoderCore.updateDynamicBitrate()` 空闲唤醒时误将质量夹死为 `0.08`；`B3-07` `EmbeddedStubs.stopEmbedded()` 1.5s 超时后先毁虚拟屏且跳过最终窗口回弹快照；`B3-08` `UsbNetHelper-rs` 持 `bridge` 锁跨 20ms `poll()` 和 `ifconfig` 子进程；`B3-09` `send_rndis_control()` 在 `io_thread` 最长同步阻塞 ~26s；`B3-10` `c96faf0` 无条件置 `showDiagnostics = true` 引发 4 Hz 空闲诊断重建与 `STATE_DIRTY`；`B3-11` 主线程同步 USB 扫描与 `destroyAndWait` 嵌套 RunLoop 最长 3s/屏；`B3-12` `startCaptureIfNeeded` `defer` 空转风险（待验证）。
- **P3（2 组）**：`B3-13` Bridge 其他回调未在销毁时清空；`B3-14` IPC 单线程读阻塞、非文本剪贴板重复轮询、未保存通知观察者 token。

### B4 · Windows Host 与原生桥（含历史 Issue `#73/#72/#71/#70/#41` 现状）
- **P0（1 项）**：
  - `B4-01` [高可信风险] `apps/windows-host/src/capture_encoder.cpp:1515-1525,1544-1545,1604-1605`：`pause_encoder_and_discard_pending()` 丢弃 `wait_for(2s)` 返回值，`escalate_to_dxgi0_in_capture_loop` / `escalate_to_wgc_in_capture_loop` 立即调用 `cleanup_resources()` 与仍在运行中的 `encoder_thread_` 并发销毁共享 COM/D3D11/MFT 对象（Data Race / UAF 崩溃）。
- **P1（5 项）**：
  - `B4-02` [高可信风险] `capture_encoder.cpp:1254-1266,1688-1701,1972-1979`：DXGI `EnumAdapters1` / `EnumOutputs` 未检查非 `DXGI_ERROR_NOT_FOUND` 错误导致空解引用或死循环。
  - `B4-03` [高可信风险] `capture_encoder.cpp:1844-1878`：非严格模式 WGC 回退失败后 `output_`（副卡）与 `device_`（主卡）跨显卡失配。
  - `B4-04` [高可信风险] `virtual_display.cpp:1611,1636,3164-3176`：`create_display()` 在 `managed_.emplace()` 前因 `ensure_keepalive_started_locked()` 短暂释放 `mutex_` 造成并发重复 ADD / 孤儿虚拟屏竞态。
  - `B4-05` [高可信风险] `updater.cpp:1408-1414`：忽略 `temp_directory_path(ec)` 错误，在 CWD 下对相对路径 `DeskMateUpdate-<pid>` 执行 `remove_all` 与下载（`#70` 残余）。
  - `B4-06` [高可信风险] `touchbar_coordinator.cpp:319-332`：调用会抛异常的 `temp_directory_path()` 且全文件零 `catch`，`TEMP` 异常直接 `std::terminate()` 闪退（`#70` 残余）。
- **P2（5 项）**：`B4-07` `MftReaper` 对卡死异步 MFT 资源包无限重试无上限（`#72` 残余）；`B4-08` `WM_ENDSESSION` 仅映射 `WillSleep` 未销毁 VDD（`#73` 残余）；`B4-09` `scan_usb_conflicts()` 全局进程名误报且 `port_busy_now` 恢复时有设备在位不清除旧冲突（`#41` 残余）；`B4-10` 取消/失败的 Parsec 自定义分辨率 UAC 提权在本进程永久缓存；`B4-11` `wdi-bind.c` 固定 `MAX_PATH` `GetTempPathW` 与 CWD 回退（`#70` 残余）。
- **P3（2 项）**：`B4-12` `~LibusbBulkTransport()` 2s 未排空故意泄漏句柄/上下文（待验证）；`B4-13` `WindowsBackendShim.cpp` 4 Hz 全量 JSON 序列化与 `has_edid_override` 标志不一致。
- **历史 Issue `#71`（UsbDk 影响蓝牙）**：现有白/黑名单与一次性独立 UsbDk 上下文未见代码缺陷，保留硬件矩阵待验证。

### B5 · HarmonyOS Client、NAPI 与硬解
- **P0**：无
- **P1（4 项）**：
  - `B5-01` [高可信风险] `deskmate-ohos-ffi/src/video_decoder.rs:324-327,413-460,548-552`：事件队列/输入缓冲超限丢弃或瞬时 `PushInputBuffer` 报错不归还 buffer index 且不立即恢复，最终耗尽解码缓冲池卡死画面。
  - `B5-02` [高可信风险] `video_decoder.rs:639,893-926,1463-1481`、`DisplayTransitionState.ets:439,576-620`：重开解码器未清零累计 `keyframes_rendered`/`frames_rendered`，导致切模式/旋转后遮罩提前撤除露黑屏/旧帧（证实 `B1-12`）。
  - `B5-03` [高可信风险] `video_decoder.rs:518-532,541-568`：`ControlCommand::Flush` 未清空已入队的旧 `inner.events`，紧接着消费失效索引。
  - `B5-04` [待验证] `napi_init.cpp:54-61,849-862,1188-1196`：`SurfaceDestroyed` 未加 `g_surface_mutex` 与 `CleanupRuntime` 裸指针销毁顺序竞态。
- **P2（7 项）**：`B5-05` `DisplayHudOverlay.ets:865-904,972-1028` 同款 ArkUI V1 `@Builder` 值捕获冻结抽屉行状态；`B5-06` `DisplayTransitionState` surface 代际钩子在 `Index.ets` 未接入；`B5-07` `BackgroundAudioKeeper` 媒体面板 `stop` 后立刻重建循环及失败残留 AVSession；`B5-08` ArkTS 主线程同步 `native.stopSession()`（待验证）；`B5-09` `ControlCommand::Reset` 后 `shared.open` 仍为 `true`（潜在）；`B5-10` 次级 `@Builder`/`ForEach` 键陈旧（`HomeView`/`DrawingTabletView`/`ModeGridView`）；`B5-11` `AccessoryLink.subscribeUsbCommonEvents()` 启停竞态泄漏订阅（待验证）。
- **P3（3 项）**：`B5-12` `g_clipboard_tsfn` abort 泄漏队列中 `std::string`；`B5-13` 超大非关键帧丢弃未等待关键帧；`B5-14` `VideoDecoder::push()` 冗余唤醒 `control_cv`。

### B6 · Android Client、JNI 与媒体后端
- **P0**：无（`ANativeWindow` 引用计数与 Android 14+ `PendingIntent`/FGS 权限已核实合规）
- **P1（4 项）**：
  - `B6-01` [高可信风险] `runtime.rs:51,1624-1645`、`MainActivity.java:5867-5870`：`surfaceDestroyed` 等 150ms 超时即返回，`MediaCodec` 可能继续向已销毁 BufferQueue 渲染（与 `B1-06` 同源）。
  - `B6-02` [高可信风险] `deskmate-android-ffi/src/audio_player.rs:279-375`：`AudioPlayer::push` 自动重开失败一次后永久清零采样率/声道，后续音频静默丢失且无退避冷却。
  - `B6-03` [高可信风险] `jni_bridge.rs:162-212`、`MainActivity.java`：单一 `Mutex<AndroidHandleState>` 把 UI 线程 `snapshot()`/`touchFrame()` 串行阻塞在 `stop`/`stopLan`/`setSurface` 之后，放大掉帧/ANR 风险。
  - `B6-04` [待验证] `MainActivity.java:5841-5845`：`stopSessionForHandle` 先关借用的 `ParcelFileDescriptor` 再 join USB worker，存在 POSIX fd 号复用竞态窗口。
- **P2（8 项）**：`B6-05` `VideoDecoder::open` 重开重置统计计数；`B6-06` `VideoDecoder::flush` 与 `push` 存在 `awaiting_keyframe` 并发竞态；`B6-07` `AccessoryLink.permissionPending` 无超时且重插不复位；`B6-08` `openAccessory` 仅捕 `SecurityException` 与非公开 `ACTION_USB_STATE` 粘性广播脆弱性（待验证）；`B6-09` `MainActivity.onDestroy` 提前把 `nativeHandle` 置 `0L` 跳过 `stopNativeMicCapture`；`B6-10` `AndroidManifest.xml:4-6` 误声明 `android.hardware.usb.host` `required="true"`（应为 `usb.accessory`）；`B6-11` 缺失 AudioFocus/路由变化监听且 `BackgroundAudioKeeper.serviceStarted` 失败失步；`B6-12` `package_apk.sh` 缺少 `armeabi-v7a` 与 Gradle 不一致。
- **P3（4 项）**：`B6-13` 无超时 `PARTIAL_WAKE_LOCK` 与 `MediaSession.onStop` 失步；`B6-14` `MicCapturer` 实时回调契约与依赖 UI 轮询停麦；`B6-15` 分屏 `onPause` 麦克风保持与短暂 Activity 引用；`B6-16` `VideoDecoder` 输出错误不主动请求恢复。

### B7 · UI、配置迁移、CI、打包与发布
- **P0**：无（三端 Ed25519 公钥/载荷/SemVer 一致；v2.5.0→v2.5.2 协议兼容；16 处版本号对齐 `v2.5.2`）
- **P1（5 项）**：
  - `B7A-01` [高可信风险] `desktop/crates/deskmate-app/src/migration.rs:343-420`、`config.rs:72-108`、`main.rs:184-199`：v2.4→v2.5 配置迁移函数在生产路径零调用，升级静默改为 `"auto"` 且不备份；损坏配置文件可被后续 `ConfigWriter` 覆盖。
  - `B7B-01` [高可信风险] `.github/workflows/release-macos.yml:3-6`、`release-windows.yml:3-6,27-48,147-149`：Tag 发布绕过 CI 门禁，Windows 发布流零测试且无构建前版本校验。
  - `B7B-02` [高可信风险] `.github/workflows/release-windows.yml:57-64`：`llvm-mingw` 无 SHA-256 校验且与远程构建机版本漂移。
  - `B7B-03` [高可信风险] `apps/macos-host/Sources/UpdateManager.swift:721,1037-1046,1182-1192`：macOS 更新器未拦 HTTP 重定向（允许 HTTPS→HTTP 降级/任意主机）且缺 `github.com` 路径前缀校验。
  - `B7B-04` [高可信风险] 发布流缺少 Android 正式包 / HarmonyOS HAP / `update-manifest.json` 自动生成与校验环节。
- **P2（10 项）**：`B7A-02` GPUI 桌面缺键盘焦点/`Tab`/`Escape` 可达性；`B7A-03` 鸿蒙 `DisplayHudOverlay` 漏接应用内 `USER_REDUCE_MOTION_STORAGE_KEY`；`B7A-04` 工程文案与 20 处原始 Unicode `●` 图标外露 + 主题色命名不一致；`B7B-05` Windows 更新器缺 host 白名单与 `expected_size` 截断；`B7B-06` 部分上传失败重跑跳过补传；`B7B-07` `V-001` 剩余 7/8 鸿蒙脚本未入 CI；`B7B-08` Android ABI 不一致（同 `B6-12`）；`B7B-09` macOS 证书秘钥缺失静默退回 ad-hoc 签名；`B7B-10` CI 双 `macos-15` 并发放大 Runner 排队（`V-002`）。
- **P3（4 项）**：`B7B-11` `ci.yml` 硬编码 APK 版本号、缺 `--locked` 与旧版本残留字符串；`B7B-12` `release-manifest.py` 校验弱于客户端；`B7B-13` macOS 更新脚本 15s 超时强移 `.app`；`B7B-14` Homebrew tap token 拼入 URL 且吞错。
