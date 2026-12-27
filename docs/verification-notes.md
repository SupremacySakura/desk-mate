# DeskMate 验证记录与真机排障总结

本文档汇总了 DeskMate 共享核心契约测试、产品端到端真机调试中定位并解决的关键问题，以及 `probes/` 目录下正式硬件验证探针（Gate 0–4A）的当前状态。

---

## 1. 自动化契约测试（已通过）

### 共享 C++20 核心（根目录 `Makefile`）

运行命令：`make test`

- **协议测试（`core/tests/protocol_tests.cpp`，21 项）**：32 字节显式小端编解码、分片重组/乱序检测、长度与分片边界校验、非视频类型分片拒绝、音频等不支持类型安全丢弃、`testdata/golden/` 跨端 Golden Vectors 逐字节校验。
- **会话与生命周期测试（`core/tests/session_tests.cpp`，78 项）**：基于内存 `ByteIo` 与确定性 `ManualClock` 验证 `CLIENT_HELLO → STREAM_COMMITTED → 首 IDR` 握手、能力交集与 `proto_rev` 校验、`PREPARE` 幂等、运行中配置切换及超时回滚、`Pause/Resume`、1s/3s 心跳失联、先读后判超时（停顿 8s 后先消费缓冲区心跳/握手应答而不误判断连）、0x05 四时间戳校时、锁屏/睡眠/权限撤销独立降级状态及清理顺序。
- **调度与恢复测试（`core/tests/scheduling_tests.cpp`，15 项）**：控制/输入消息在视频分片边界插队调度、字节数与帧龄双阈值拥塞丢帧（完整 GOP 边界）、`REQUEST_IDR` 与 `recovery_id` 去抖复用、Last Good Frame 门控及 `STOPPING` 立即取消。

### macOS Host 端测试（`apps/macos-host/Makefile`）

运行命令：`make -C apps/macos-host test`

- **⌘Q 与应用菜单「退出 桌伴副屏」**：二者都调用 `terminate:`。未连接设备时，退出不应额外等待 5 秒采集清理；正在采集时，退出会先停采集，最多等待 5 秒。
- **应用包契约校验（`apps/macos-host/tests/contract.sh`）**：校验 `Info.plist` 元数据、CLI 参数合法性、必须链接框架（`libusb-1.0`、`ScreenCaptureKit`、`VideoToolbox`）、无探针/私有符号与密钥材料泄漏、禁止 AOA 退出阶段使用 `set_configuration`。
- **USB 桥接与多设备单元测试（`apps/macos-host/tests/usb_byte_io_test.cpp`，6 项）**：
  - `UsbByteIo` 写入超时部分发送进度保留与后缀续传
  - `UsbByteIo` 读取超时进度保留
  - 闲置 USB IN 轮询不饿死 60 fps 视频发送
  - 调度器在 288 KiB 关键帧场景维持 120 fps
  - 单设备拉黑与显式断开策略
  - **多设备并发链路（`DeviceLink`）隔离**：策略拉黑 / `dm_bridge_disconnect_link` 按链路精准断开互不干扰、按 `link_id` 隔离视频与输入队列、基于 `port_path` 区分无序列号并发设备身份。

---

## 2. 真机联调定位并修复的关键问题

在 Mac（Apple Silicon）与 HarmonyOS NEXT 平板/手机的真实 USB-C AOA 联调中，排查并修复了以下核心工程瓶颈：

| 问题现象 | 根因定位 | 已落地的修复方案 |
| --- | --- | --- |
| 发送 `CLIENT_HELLO` 后读写线程冻结 | 鸿蒙 USB 配件驱动的 `read()` 在无数据时忽略 `O_NONBLOCK` 直接在内核阻塞，占用单线程循环 | `FdByteIo` 改用 `poll(POLLIN)` 检测单次可读后再读，并用 `eventfd` 负责停止唤醒（见 `apps/harmonyos-client/entry/src/main/cpp/fd_byte_io.hpp`） |
| 推流 2–3 秒后报 `invalid_wire_data` 断流 | Host 原 32 KiB 视频分片超过鸿蒙配件驱动 16 KiB 读缓冲上限，尾部数据被驱动截断丢弃 | 固定视频分片载荷上限为 **12 KiB**（见 `Bridge.cpp`） |
| 会话进入 `streaming` 但屏幕一直黑屏 | `AVCodec` `Start()` 后将全部输入 buffer 池交给回调暂存，而喂帧只在 `OnNeedInputBuffer` 触发，首帧晚到时触发死锁 | `Push()` 帧入队后立即主动调用 `PumpFrames()` 驱动投喂（见 `video_decoder.cpp`） |
| 60/120 Hz 高帧率跌落至 0–8 fps 与写入超时 | ① `UsbByteIo` 在 `LIBUSB_ERROR_TIMEOUT` 时丢弃部分已写入字节，重传整块导致死循环；② 同期 IN 阻塞与 UI 定时器抢占了 TX/IDR 恢复 | ① 超时后按实际 `transferred` 推进偏移仅重传后缀；② 引入独立 `rx_loop()` 全双工读线程 + 条件变量唤醒；③ `33ms` 独立关键帧请求轮询与 `recovery_id` 请求合并；④ 帧龄阈值调优与 `App Nap` 抑制 |
| 手机端在横竖屏切换或返回设置后黑屏 | 切换界面或旋转重新触发 `XComponent` 尺寸变化时销毁重建解码器 | `OnSurfaceChanged` 在同一 `OHNativeWindow` 下保留解码器并动态重读尺寸；返回首页保留 Surface 租约 |
| 多指拖动无响应、妙控板模式指针跳变 | 早期单点 ArkTS 触摸映射丢失多指拓扑；妙控板相对坐标在回退模式未跟踪系统光标位置 | 在 C++ 原生层通过 `OH_NativeXComponent` 采集多指状态；Host 端按设备通道构建 4 模式状态机与长按锁存拖拽 |

### Windows Host 90/120 Hz 丢帧定位（2026-11-26）

30/60 Hz 下被帧预算掩盖的问题在 90 Hz（11.1 ms）/ 120 Hz（8.33 ms）下会连锁放大，按根因定位到以下六处，均已修复：

| 问题现象 | 根因定位 | 已落地的修复方案 |
| --- | --- | --- |
| 高刷下 `captureDropped` 暴涨 | `encoder_loop()` 每轮无条件 `wait_for_encoder(4)`，且异步 MFT 只靠 `GetEvent(NO_WAIT)` 轮询 | 实现 `IMFAsyncCallback` + `BeginGetEvent()`，事件到达即 `SetEvent(work_event_)`；无待处理帧时改为阻塞等待 |
| `encoded` 正常但 `dropped` 高、`live_fps` 掉 | `link_worker_loop()` 在未检查 `wakeup` 时 `ResetEvent(wait_event)`，吞掉刚到达的唤醒并睡满 5 ms；`has_pending_output()` 未统计 `video_queue_` | 锁内消费 `wakeup`（原子）；`has_pending_output()` 同时检查视频队列；写阻塞时按 1 ms 重试 |
| 90/120 Hz 下 USB 吞吐抖动 | `libusb_bulk_transfer` 同步发包，零流水线，单次超时卡 50 ms（等于 6 帧） | 改为异步 API：常驻 4 路 Bulk IN + 6 槽位 Bulk OUT，独立事件线程 |
| 90 Hz 限帧失效、CPU 空转 | `capture_wait_event_` 为 Manual-Reset 且 `signal_work()` 每帧 `SetEvent`，从未 `ResetEvent` | 改为 Auto-Reset，仅 `stop()` 置位；限帧改用 `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` 定时器 |
| 复杂画面突发大帧撞穿 64 分片预算 | `CODECAPI_AVEncCommonBufferSize` 按 bit 计算（`bitrate/4`），实际单位是字节，VBV 窗口被放宽 8 倍 | 改为 `bitrate/32`（≈250 ms）；GOP 从 2 s 放宽到 30 s 安全网，依靠按需 IDR |
| 120 Hz 下显存分配抖动 | 每帧 `CreateTexture2D` + `CreateVideoProcessorOutputView` 约 5–6 MB | 预建 6 块 NV12 纹理 + 输出视图环形池，按 FIFO 跟踪在途槽位，仅保留最新一帧供静态画面重发 |

同批修复的边界问题：丢 P 帧后立即置 `drop_until_keyframe_` 并请求 IDR（不再继续发送残缺 GOP）；MFT 静默降帧（120→90→60→30）会在日志与诊断中显式提示。

### Windows Host 异步化后的断链与残余卡顿（2026-11-26 第二轮）

第一轮异步化上线后出现「跑几秒突然断链 + 仍然卡顿」，定位到 WinUSB 端点语义与唤醒/资源池竞态，均已修复：

| 问题现象 | 根因定位 | 已落地的修复方案 |
| --- | --- | --- |
| 突发断链、`bulkErr` 增长 | 异步 IN 超时 `write_timeout_ms_*4`（120 Hz 仅 100 ms）、OUT 超时 `3000/fps`（25 ms）；WinUSB 上任一 URB 超时都会 `WinUsb_AbortPipe()` 中止整条管道 | Bulk IN 超时固定 `0`（仅 `cancel()` 取消）；Bulk OUT 固定 `2000 ms`，`set_stream_fps()` 不再按帧率缩放 |
| 断链后读通道永久变少 | 回调内同步调用 `libusb_clear_halt()`（EP0 控制传输重入 + 重置 DATA0/DATA1）；`CANCELLED` 分支不重新挂载 | 删除回调内两处 `libusb_clear_halt()`；STALL/ERROR 干净失败重连；非 `stop()` 的 `CANCELLED` 重新 `submit_in_transfer()` |
| 大关键帧直接杀会话 | `write()` 对超过 16384 字节的缓冲区返回 `Error`，而 `ByteIo` 支持部分写 | 截断为 `min(size, 16384)` 提交并返回 `{Ok, chunk}`，由 core 继续写剩余部分 |
| 槽位释放后发送线程仍白睡 1–2 ms | `consume_write_blocked()` 先清标志，`handle_out_complete()` 末尾再读永远是 `false` | 新增独立 `out_wake_needed_`，只由 OUT 完成回调 `exchange(false)` 消费 |
| 偶发花屏/编码停顿 | NV12 池在 `drain_output()` 之前回收槽位，且优先抢占 `cached_slot_`；1:1 `ProcessInput`/`HaveOutput` 假设在 MFT 内部跳帧时漏光槽位 | 改为 COM 引用计数 + 在途集合双重判定，轮转查找空闲槽；`drain_output()` 先于回收；槽位连续 1 s 不可用才强制复用并在 `enc` 中显示 `poolReuse=` |
| 高刷抖动、偶发跳帧 | `DXGI_ERROR_WAIT_TIMEOUT` 分支在 `AcquireNextFrame` 之后又 `wait_until_us()`，睡过刚落地的帧 | 删除该分支内的等待 |
| 极端时序下 MFT 事件丢失 | `EventBridge` 只存单个 `IMFAsyncResult*`，新回调覆盖未处理结果 | 改为 `std::deque<IMFAsyncResult*>`；空闲等待改 50 ms 看门狗，避免 `BeginGetEvent` 失败后永久挂起 |
| 120 Hz 首挂仍落到 60 Hz | Parsec VDD 的 `HKLM\SOFTWARE\Parsec\vdd\0..4` 是全局模式槽位，驱动只在加载与 `VDD_IOCTL_ADD` 时读取 | 自定义模式改回在 `VDD_IOCTL_ADD` **之前**写 `...\vdd\0`，失败时日志提示管理员权限 |
| UI 每 250 ms 卡顿 | `snapshot_ui_state()` 每次都 `probe_status()`，枚举显示器并开关 VDD 设备句柄 | `probe_status()` 结果缓存 30 s，服务启停/重试/显示变化/虚拟屏增删时失效 |
| 首连或切模式创建虚拟屏耗时 3–8 秒导致平板 3 秒心跳断连 | ① `EndpointCore::pump()` 在消费接收缓冲区前先判定 `HeartbeatTimeout` / 阶段超时；② Windows `link_worker_loop()` 同步调用 `ensure_capture_for_channel()`，建 VDD + DXGI/MFT 阻塞 USB 心跳线程 | ① `EndpointCore::pump()` 改为先排空读缓冲并更新 `last_valid_message_ns_` / 状态机，再判定阶段超时与心跳超时，并立即发送/刷新心跳；② 为每条 `LinkChannel` 引入 `CaptureSyncWorker` 异步线程执行建屏与采集启停，待机/重启/回收通过 `suspend_and_wait()` 与 `stop_and_join()` 屏障防竞态与幽灵虚拟屏 |

### Windows Host 稳定性修复（#70 / #71 / #73，2026-12-22）

| 问题 | 根因与修复要点 | 当前验证状态 |
| --- | --- | --- |
| #70 启动闪退（TEMP 含 Emoji/乱码目录，CP936） | `LegacyUpdateArtifact::path` 改为原生 `std::filesystem::path`；Windows 下按宽字符匹配前缀/PID，移除扫描与删除路径的窄字符转换；`directory_size_bytes` 与两处扫描循环改用 `skip_permission_denied` + 显式 `increment(ec)`；后台清理线程、同步刷新与手动清理补齐异常边界 | **自动测试 + Windows 真机通过**：macOS 回归测试通过；Windows 11 `10.0.26300`（`PC-20261122RWRQ`，CP936，交互桌面 Session 2）隔离夹具验证普通 GUI、`--headless`、`--headless --dry-run` 与 `--cleanup-old` 均无 `0xC0000409`、无误删（人工点击 UI「刷新/清理」按钮未测；SSH Session 0 下无重定向 `--headless` 曾出现 `0xC0000005`） |
| #71 蓝牙重枚举（MediaTek RZ616 `0E8D:0616` + UsbDk） | 提取无 libusb 依赖的 `evaluate_aoa_switch_candidate` 与 `select_aoa_switch_target_index`；在打开/回退 UsbDk 前排除已知 RZ616 及设备/接口级蓝牙与无线控制器（保留 RNDIS `0xE0/0x01/0x03`、ADB/HDC、合法 MediaTek 手机）；缺少配置描述符仅凭 VID 入选时禁止自动 UsbDk 接管；UsbDk 回退前与 `libusb_open` 前二次核对描述符并拒绝多设备 VID/PID 歧义；`prune_protocol_failures` 增加 5 s 消失宽限并输出退避分支日志 | **已编译通过 + macOS 自动测试通过**；**真机待测**（测试机无活动 RZ616 与平板/AOA 设备） |
| #73 扩展屏失败（`Win32=87` / 拓扑保护） | 移除 `apply_path_state` 对联合体 `sourceInfo.cloneGroupId = 0` 的错误写回（改由可单测的 `apply_display_path_state` 模板保持完整 32 位 `modeInfoIdx`）；`SetDisplayConfig` 改为先 `SDC_VALIDATE` 再 `SDC_APPLY`（均不持久化临时配置）并记录 `ADD前/ADD后/验证前/应用后/回滚后` 摘要；`create_display` 在 ADD 前捕获 `DisplayPathSnapshot` 与物理拓扑指纹，仅拆离新增虚拟目标并保护原有物理复制/扩展关系与未改布局前的关闭内屏；建屏前跳过盲目拆分；确定性配置失败在相同物理拓扑下暂停自动 ADD（手动重试或外部物理拓扑变化恢复） | **已编译通过 + macOS 自动测试通过**；Windows 便携契约测试中 `_WIN32` `DISPLAYCONFIG_PATH_INFO` 断言未报错，Parsec VDD v45 探针建屏/销毁正常且原物理屏未变；完整验收（显式 `stage=validate/apply` 返回码、内屏人工目视及平板首个 IDR）**待真机补测** |
| #72 模式切换内存增长 | 核对 `v2.0.0` 已包含 MFT 停流关闭与 `MftReaper` 延迟回收保护，且「设置 → 系统 → 运行权限 → 以管理员重启」入口已就绪；未凭推测改动编码器 | **待真机验证**（缺未修改 `v2.0.0` 基线产物及已连接平板/稳定推流环境） |
| #67 键鼠共享与文件/图片互传 | 输入方向与现有反向输入相反，文本剪贴板上限 65,536 B 已存在；按计划不改动协议或新增 opcode | 另立需求，本轮未实施 |

补充：第一轮 Windows 便携构建（LLVM-MinGW `20261117` + libusb `1.0.30` + Inno Setup 6）应用源码 **0 警告 0 错误**、`verify-win.ps1` 通过；目标机缺 `cl.exe`/`cmake`/`ninja` 未执行官方 MSVC 契约测试，便携运行 `contract_tests.cpp` 的唯一失败为第 532 行既有环境断言 `CHECK(!status.driver_installed)`（第二轮已按 `#ifndef _WIN32` 与 Windows 一致性校验修复）。

### Windows Host 第二轮返工（P1-3 / P1-1 / P1-2 / P2-2 / P2-1 / P2-3，2026-12-22）

| 编号 | 修复要点 | 验证状态 |
| --- | --- | --- |
| P1-3（#70） | `parse_update_temp_dir_pid`（Windows 宽字符与非 Windows 分支）改为仅接受非空、纯十进制、非零且 `<= UINT32_MAX` 的 PID；`query_process_state_os` 区分 `Exited` / `Alive` / `Unknown`（Windows 仅 `ERROR_INVALID_PARAMETER` 视为已退出，POSIX 使用 `kill(pid, 0)` + `ESRCH`），状态不明或无权限查询一律跳过删除；支持注入 `ProcessStateQueryFn` 单测 | **macOS 模拟/单测通过**（覆盖空后缀、`notes`、`0`、`4294967296`、超大溢出、当前/存活/无权限/已退出 PID 及哨兵文件内容保留）；**第二轮 Windows 重编与实测待执行** |
| P1-1（#73） | `DisplayPathSnapshot` 记录 `active_physical_bindings`；`plan_display_path_activation` 将“恢复添加前关闭的物理屏”（Step A）独立于虚拟屏白名单过滤之前执行，且核对原物理绑定未被并发改动/拔屏；无白名单复用路径（Step B）仅拆离虚拟目标，保留既有物理复制组；`host_controller_media.cpp` 复用虚拟屏时传入目标地址 filter | **macOS 模拟/单测通过**（覆盖 4 行矩阵、倒序 `[V,B,A]`、跨 GPU、拔屏与并发改布局）；**Windows 真机拓扑对照待执行** |
| P1-2（#73） | `DisplayPathSnapshot` 新增 `valid` 标志（区分“查询失败”与“合法 0 活动物理屏”）；新增 `resolve_new_virtual_target`、`verify_extended_topology_result`、`TopologyEnsureOutcome`；`create_display` 在 ADD 前有限重试快照，无效则直接放弃 ADD；多新增虚拟目标归属不明时中止并回滚；暴露后校正失败与最终核验失败均触发回滚（失败保留托管记录）且不调用 `record_success_scoped`；`find_newly_created_virtual_monitor` 在指定目标且多候选时不盲选 | **macOS 模拟/单测通过**（通过可选 `DriverHooks` 覆盖快照失败 0 ADD、多候选歧义、先暴露后校验失败、核验失败+回滚失败保留追踪）；**Windows 重编与真机验证待执行** |
| P2-2（#73） | `VirtualDisplayCreateBackoff` 改为按 `物理拓扑指纹 + 请求规格(WxH@Hz) + 阶段 + 错误码` 分范围累计；连续 2 次相同确定性失败才暂停对应范围（首次仍可退避重试），不影响其他设备/规格，外部物理拓扑变化或手动重试恢复 | **macOS 模拟/单测通过**；**Windows 真机待验证** |
| P2-1（#71） | `select_aoa_switch_target_index` 先收集全部候选再决策，唯一完整物理端口优先于地址匹配，地址与端口冲突时绝不误选冲突设备；新增 `try_open_aoa_switch_target` 统一执行匹配与打开前复核 | **macOS 模拟/单测通过**（覆盖 `[A,B]`/`[B,A]` 枚举顺序无关、重复后缀/无端口歧义，注入打开计数断言 UsbDk 打开次数为 0）；**Windows 真机待验证** |
| P2-3（#71） | 新增 `make_aoa_cooldown_key`（按 `VID:PID + 序列号/端口` 建键）与可注入时钟的 `AoaCooldownTracker`；同端口换机（不同 VID:PID 或不同可靠序列号）立即解除隔离，同设备短暂消失/地址变化保留退避；非配件扫描时若端口缓存 VID:PID 不符立即淘汰，避免旧序列号污染新设备；`prune()` 在到期且过宽限期后同时清理 `last_seen_ms_` 与标签缓存 | **macOS 模拟/单测通过**；**Windows 真机待验证** |

补充（第二轮环境记录）：当前 Mac 上尝试经 `PC-20261122RWRQ`、`PC-20261122RWRQ.local` 及 `192.168.43.4`（配合 `~/.ssh/windows_ed25519`）复连 Windows 构建机未成功；第一轮 `contract_tests.cpp:532` 断言已修复，SSH Session 0 下 `--headless` 出现的 `0xC0000005` 仍单列待排查，未归因于 #70。

### Windows Host 第三轮返工（P0-1 / P1-1 / P1-2 / P1-3 / P1-4 / P2-1，2026-12-22）

| 编号 | 修复要点 | 验证状态 |
| --- | --- | --- |
| P0-1（编译阻塞） | 修复 `apps/windows-host/src/libusb_aoa.cpp` `open_accessory` 中 `hdc_identity_by_port_` 误直接赋值 `AoaIdentity` 的类型错误（改为 `CachedPortIdentity{enriched, found_vid, found_pid}`，记录实际枚举设备 VID/PID）；将 `-DDESKMATE_HAVE_LIBUSB=1` 真实头文件语法检查接入 `apps/common/tests/run_platform_tests.sh` 与 `.github/workflows/ci.yml`（Ubuntu `core-and-contracts` 与 macOS `macos-host`） | **真实 libusb 1.0.30 头文件语法检查通过**（`-std=c++20 -Wall -Wextra -Wpedantic -Werror -DDESKMATE_HAVE_LIBUSB=1` 0 警告 0 错误）；**Windows 远程构建受 SSH 阻塞待测** |
| P1-1（#73 虚拟屏选择） | `find_newly_created_virtual_monitor` 改为先收集候选，已知目标时严格按 `(adapter_low, adapter_high, target_id)` 唯一匹配且缺失时不按名称或候选数回退，未知目标多候选时不依赖枚举顺序猜测；`create_display` ADD 后轮询每步先经 DisplayConfig 解析唯一新增目标再匹配 `HMONITOR`；`plan_display_path_activation` 修复复制组 `keeper` 评分使非白名单目标严格优先于白名单目标并按地址确定性打破平局，新增 `strict_target_whitelist` 防止空白名单修改任意虚拟屏；复用路径改用 `ensure_extended_topology_checked` 区分成功与失败且目标身份缺失时拒绝修改并中止采集 | **macOS 自动测试通过**（含 `contract_tests.cpp` 顺序无关矩阵、`[V3,V4]`/`[V4,V3]` 复制拆分、身份缺失拒绝、`create_display` 轮询歧义/不匹配 0 次模式设置与迟到+改名正向用例）；**Windows 原生构建与真机待测** |
| P1-2（#73 最终物理布局核验） | `DisplayPathState` / `DisplayPathSourceBinding` 增加解析后的 `DisplaySourceModeSnapshot`（主屏、坐标、宽高，跨次查询不复用模式表下标）；`verify_extended_topology_result` 校验活动物理目标精确集合（检出内屏重新亮起/物理屏消失）、物理复制组等价关系（不受 source 编号重排误报，检出拆散或合并）及主屏/坐标/模式一致性；`create_display` 强制检查模式切换后非空枚举、句柄与已解析目标一致及无条件最终 DisplayConfig 核验；新增 `has_concurrent_physical_topology_change` 与 `resample_physical_snapshot_baseline` 对并发热插拔物理屏重新采样而不强制覆盖 | **macOS 自动测试通过**（覆盖内屏重亮、物理复制组拆散、source 编号重排无误报、主屏/坐标/模式变更、空枚举、目标消失、用户拔屏+回滚失败保留追踪与并发重采样）；**Windows 原生构建与真机待测** |
| P1-3（#71 AOA 8 秒切换保护） | `AoaCooldownTracker` 分离 `clear_protocol_failure`/`record_success`（仅清协议失败计数与标签）与 `clear_switch_cooldown`/`record_switch_started`（原子清除失败提示并写入 8000 ms 切换保护，支持同时覆盖无序列号旧键与打开后可读序列号新键）；提取统一生产状态机 `execute_aoa_switch_flow` 供 WinUSB 与 UsbDk 共用；`is_in_switch_cooldown` 对已进入 AOA 的配件直接返回 `false` | **macOS 自动测试通过**（覆盖最小反例、可控时钟下 WinUSB 直连与 UsbDk 回退在 400 ms / 7999 ms 保持 START=1、8000 ms 后允许重试、AOA 配件不阻塞、序列号缺失转可读、同端口换机不继承保护及手动重试清除）；**Windows 原生构建与真机待测** |
| P1-4（#71 端口冲突拦截） | `select_aoa_switch_target_index` 在 VID/PID 回退前记录并排除所有已知端口冲突（含地址与端口同时不同、跨后端端口后缀不同、无冒号不可比端口及冲突+缺失端口并存），仅保留跨后端唯一端口后缀匹配 | **macOS 自动测试通过**（覆盖 `2:1.4` vs 唯一候选 `2:1.5` 返回 `port_conflict` 且模拟打开次数为 0、跨后端总线变化后缀冲突/匹配、不可比端口与既有 RZ616/ADB/HDC/MTP 用例）；**Windows 原生构建与真机待测** |
| P2-1（#73 退避范围与连续计数） | `VirtualDisplayCreateBackoff` 调整 `allows_scoped` 先检全局失败再检分范围状态，新增 `record_transient_failure_scoped` 使单次请求暂时性故障仅退避当前范围并打断该范围连续确定性失败计数而不影响其他设备/规格；`create_display` 引入稳定 `device_scope`（独立于 `link_id`），`is_deterministic_display_config_error` 仅将配置无效类错误（`87`/`50`/`1610`）归为确定性失败，排除 `5`/`31`/`170` 等瞬态错误 | **macOS 自动测试通过**（含可控时钟完整复现 `0/12000/12001/25000/35000 ms` 四行矩阵、同规格两台平板互不共享暂停、同设备换 `link_id` 重连保留暂停、VDD 增删不解暂停、外屏拓扑变更/手动重置恢复及未清理实例防重保护）；**Windows 原生构建与真机待测** |

补充（第三轮验证记录）：
- 真实 libusb 语法检查（`LIBUSB_INCLUDE_ROOT=...`，libusb 1.0.30）：`libusb_aoa.cpp` 与 `libusb_transport.cpp` 在 `-std=c++20 -Wall -Wextra -Wpedantic -Werror -DDESKMATE_HAVE_LIBUSB=1` 下通过（退出码 `0`）。
- 本机跨平台测试：`make test`（退出码 `0`）、`bash apps/common/tests/run_platform_tests.sh`（退出码 `0`，含 `windows-contract-tests`、`windows-host-smoke` 与上述真实 libusb 语法检查）。
- Windows 远程构建与启动自检（`bash scripts/build-windows-remote.sh --verify`）：**受阻（退出码 `255`）**；TCP 连接至 `192.168.43.4:22` 建立后在 SSH 握手阶段被对端关闭（`kex_exchange_identification: Connection closed by remote host` / `scp: Connection closed`），因此第三轮 Windows 便携编译、`verify-win.ps1`、Windows 原生 CTest 契约测试及双平板/外屏/AOA/蓝牙硬件实测均**待测**。

### Windows Host 第四轮返工（P1-1 / P1-2 / P1-3 / P1-4，2026-12-22）

| 编号 | 修复要点 | 验证状态 |
| --- | --- | --- |
| P1-1（#73 自动虚拟屏模式切换与排布后严格重绑定） | 新增 `find_virtual_monitor_by_target`（仅按已核验 `(adapter_low, adapter_high, target_id)` 唯一匹配且要求 `is_virtual && handle != 0`，绝不按名称或旧句柄回退）；`VirtualDisplayManager::refresh_link_monitor` 与 `verify_and_recover_after_resume` 对已知目标改用严格地址匹配且消失时返回 `0` 而非旧句柄；提取生产管道 `prepare_auto_virtual_display_for_capture` 统一覆盖自动虚拟屏的创建/复用、模式切换后有界等待重绑定+独立扩展复核、DPI 缩放、排布与 `capture->start` 前最终严格核验；`HostController::rearrange_monitors` 与 `host_controller_actions.cpp` 的自动扩展屏刷新点全部改为严格地址匹配，保留手动选屏、物理镜像与数位板原有行为 | **macOS 契约测试通过**（先在第三轮代码上复现失败，修复后 `test_round4_p1_1_virtual_target_rebind_strict` 覆盖同名物理屏、同句柄异名物理屏、同名其他虚拟屏、空枚举、排布后消失均 `0` 误设模式/布局/触控/采集，以及目标不变+改名+换句柄正向对照）；**Windows 原生与真机待测** |
| P1-2（#73 回滚失败清理记录与可采集状态分离） | `VirtualDisplayManager` 新增 `is_cleanup_pending` 与 `target_for_link`；`prepare_auto_virtual_display_for_capture` 与 `HostController::pick_monitor_locked` 将清理责任（`owns_virtual_display`）与可采集句柄严格分离：`create_display` 返回 `0` 立即中止启动并保留清理追踪（不进入空闲屏回退），后续重试检测到 `cleanup_pending` 立即阻止复用与重复 `ADD`，仅在清理完成后允许重新创建并恢复采集（保留 `REMOVE` 成功 + `UPDATE` 失败时仅重试 `UPDATE`） | **macOS 契约测试通过**（先在第三轮代码上复现失败，修复后 `test_round4_p1_2_rollback_failure_blocks_capture` 完整覆盖创建+回滚失败、下次重试、分步清理恢复三步，前两步 `ADD=1` 且模式/触控/采集均为 `0`）；**Windows 原生与真机待测** |
| P1-3（#73 迟到未激活虚拟目标的激活触发） | 提取共享判定函数 `should_attempt_virtual_target_activation`（统一 Win32 与模拟轮询门限 `kMinPollStepBeforeActivate = 2`，仅在已唯一解析出目标且未暴露句柄时才消耗一次激活机会，绝不在目标尚未出现时提前置 `tried_extend = true`） | **macOS 契约测试通过**（先在第三轮代码上复现第 6 次查询迟到 V3 激活 `0` 次且回滚 `1` 次，修复后 `test_round4_p1_3_late_inactive_virtual_target_activation` 覆盖第 2/6 次查询均 `1` 次激活成功、`0` 回滚，以及永不出现、已激活、多目标歧义、激活失败四类边界）；**Windows 原生与真机待测** |
| P1-4（#71 AOA 8000 ms 保护期从完成时刻起算） | `execute_aoa_switch_flow` 支持注入可重复读取单调时钟 `MonotonicClockMsFn`（`libusb_aoa.cpp` 直接传入 `monotonic_now_ms`）：入口取时判冷却，同步 USB I/O（不持有互斥锁）完成后重新取时，以同一完成时刻同时写入原键与补全序列号新键的 8000 ms 保护期，各失败退避分支同样按完成时刻起算 | **macOS 契约测试 + 真实 libusb 1.0.30 语法检查通过**（先在第三轮代码上复现 5000 ms 耗时下 `18100 ms` 误发第 2 次 START，修复后 `test_round4_p1_4_aoa_cooldown_from_completion_time` 覆盖 WinUSB/UsbDk 两条路径 5000 ms 与 >8000 ms 耗时、序列号补全、慢速失败退避、AOA 配件不阻塞、同端口换机与手动重试）；**Windows 原生与真机待测** |

补充（第四轮验证记录）：
- 本机跨平台测试：`make test`（退出码 `0`）、`LIBUSB_INCLUDE_ROOT=... bash apps/common/tests/run_platform_tests.sh`（退出码 `0`，日志确认执行 `windows-host real-libusb syntax check` 覆盖 `libusb_aoa.cpp` 与 `libusb_transport.cpp`，且 `all Windows contract tests passed` 与 `all platform test suites passed`）。
- Windows 远程便携全量构建与启动自检（经 `Administrator@PC-20261122RWRQ` + `~/.ssh/windows_ed25519`，Windows 11 `10.0.26300` / CP936，LLVM-MinGW `20261117` + libusb `1.0.30` + Inno Setup 6，执行 `DM_WIN_HOST='Administrator@PC-20261122RWRQ' bash scripts/build-windows-remote.sh --verify`）：**通过（退出码 `0`）**；应用源码 **0 错误 0 警告**；`verify-win.ps1` 输出 `size_bytes=6176256`、`pe_machine=0x8664`、`pe_subsystem=2`、`pe_opt_magic=0x020B`、`launch=running_after_8s`；最新产物已同步至 `dist/windows/`：
  - `dist/windows/桌伴副屏.exe`（SHA-256 `a38f7937aeaa999028cd93382cdc88c3eca98e542bc89f1efc423de323da79d3`）
  - `dist/windows/DeskMate-v2.0.0-windows-x64.zip`（SHA-256 `b2e278cfd371c29743ece81ddbbec4f493e592d2ac12bb2dffb328c6da145b83`）
  - `dist/windows/DeskMate-v2.0.0-windows-x64-setup.exe`（SHA-256 `48f74ff9d0128a8c0e76cc6b70c786a5f944fd1c0b02cf8857e473b10002bfa2`）
- Windows 原生契约测试：**未通过 / 官方路径未执行**：
  - 官方 MSVC CMake + CTest（`.github/workflows/ci.yml`）：构建机无 `cl.exe`/`cmake`/`ninja`/`ctest`/Visual Studio，**未执行（待测）**。
  - 便携 `clang++` 编译并运行 `contract_tests.cpp`（交互桌面 Session 2）：编译 **0 错误 0 警告**；运行退出码 `1`，仅既有并发测试 `contract_tests.cpp:10140`（`test_async_event_bridge_revoke_and_capture_metrics_concurrency` 中 `active_reads > 0` 在主线程先跑完 2000 轮时触发调度竞态）失败，其余包括第四轮全部新增用例与 `#ifdef _WIN32` 断言均未报失败；按结果口径不记为通过。
- Windows 非破坏性探测（Session 2）：Parsec VDD v45 探针通过（退出码 `0`，基线 `active=1` 物理屏 → 创建 `1280x720@60` 虚拟屏 `verify=ok` / `active=2` → 销毁回到 `active=1`，无循环枚举）；`--list-monitors` 退出码 `0` 但 stdout/stderr 为空（GUI 子系统无控制台输出）。
- 硬件实测：**待测**（构建机无活动 RZ616 `0E8D:0616`、Android/HarmonyOS 平板或 AOA 设备；#71 蓝牙与 AOA 实测、#72 内存趋势压测及 #73 显式 `validate/apply`/内屏目视/平板首帧 IDR 仍待真机补测）。

### Windows Host 第五轮返工（P1-1 至 P2-2，2026-12-22）

第五轮以 `16a99b1` 和第四轮的 18 个已跟踪文件改动为基线。测试先复现了重试改选 V101、以及新 link 借用待清理屏幕，两项断言在修复前均失败。复用、绑定、清理和手动模式用例调用生产逻辑。镜像和数位板切换由实际 `HostController` 驱动，显示枚举、布局提交、采集和注入使用测试后端。

Windows 交互桌面上的首次 DXGI 探针发现，Parsec 虚拟屏的 DisplayConfig 源在虚拟适配器上，DXGI 在 Intel 渲染适配器下枚举同名、同句柄的输出。最终实现从唯一独立虚拟目标解析当前 GDI 名称和句柄，并在所有 DXGI 适配器中查找同时满足两者的唯一输出。两种复制方法共用当前映射核验，驱动模式调整失败后也会重查目标。真实输出的试验入口为便携契约测试程序的 `--strict-dxgi-probe`。

便携产物（Windows 全量编译与启动自检）

| 命令 | 退出码 | 结果 |
| --- | --- | --- |
| `make test` | `0` | 核心测试通过。 |
| `bash apps/common/tests/run_platform_tests.sh` | `0` | 使用 `LIBUSB_INCLUDE_ROOT` 指向 libusb 1.0.30 头文件目录。日志含 `windows-host real-libusb syntax check`、`all Windows contract tests passed` 和 `all platform test suites passed`。 |
| `bash scripts/build-windows-remote.sh --verify` | `255` | 默认局域网地址在 SSH 上传阶段关闭连接。 |
| 同一构建命令经已配置的备用 Windows 地址 | `0` | 便携编译、驱动辅助程序、ZIP 和安装器均已构建。自检结果为 `launch=running_after_8s`。 |
| `git diff --check` | `0` | 差异空白检查通过。 |
| `git status --short` | `0` | 第四轮工作区和第五轮改动均保留。 |

- `dist/windows/桌伴副屏.exe` SHA-256 `59644d4cf85809cda72e6f5bae350349762fb0db981e672d608484666229aeb9`
- `dist/windows/DeskMate-v2.0.0-windows-x64.zip` SHA-256 `084d399d8230e2773150d8bf9d8cbba65d2913b5378726229621155f897803b9`
- `dist/windows/DeskMate-v2.0.0-windows-x64-setup.exe` SHA-256 `83ca290f50682bcadcfaabfbcc7965f57983f452e26983a287004d149d5d3889`

- Windows 便携契约测试用 LLVM-MinGW 编译退出 `0`。在交互桌面运行退出 `1`，仅第四轮已有的 `test_async_event_bridge_revoke_and_capture_metrics_concurrency` 并发断言 `active_reads > 0` 再次失败。该断言保留。
- Windows 交互桌面 DXGI 探针退出 `0`（同步修复了 `parsec_vdd_ioctl` 在 `ADD`/`REMOVE` 1500 ms 易超时且未 `CancelIoEx` 回收重叠 IO 的问题，改为 5000 ms 并在超时后取消并等待收尾）。探针按顺序验证：启动时传入旧物理屏名称和句柄，实际采到正确 Parsec 虚拟屏并收到首帧；模式从 `1280×720@60` 切为 `1920×1080@60` 后重新建立 DXGI 复制并收到新帧；移除虚拟目标后无新帧且调用两种 DXGI 复制 API 的次数增量为 `0`，有界重试结束后正常停止并上报 `strict_virtual_output_unavailable`；目标缺失时再次启动被拒绝且复制调用为 `0`；随后重建虚拟屏（同稳定地址 `134372:0/256`、`HMONITOR` 句柄由 `189598359` 变为 `1313339`），携带旧名称/旧句柄提示启动仍可按稳定地址命中新输出并收到新帧，最后销毁回收至单物理屏。

### Windows Host 第五轮复审直接修复（2026-12-22）

针对第五轮复审定位的 3 项 P1 与 2 项 P2 问题直接落地修复并复验：

| 编号 | 修复要点 | 验证结果 |
| --- | --- | --- |
| P1-1（严格输出失效后恢复死锁） | `HostController::ensure_capture_for_channel` 的 `cap_running_now` / `cap_is_running` 改为同时校验 `ch->capture != nullptr && ch->capture_active && ch->capture->running()`；`kStrictVirtualOutputUnavailable` 回调同步清除 `capture_effective_config.valid` | `test_round6_strict_recovery_and_binding_lifecycle` 覆盖不设 `force_restart` 的自然同步：退避期内等待，退避到期且目标换句柄恢复后成功停旧重启并恢复触控绑定 |
| P1-2（DXGI 严格模式安全逃逸） | `DxgiCaptureEncoder` 在 `options_.strict_virtual_target` 模式下：① `create_device_and_duplication` 初次 `duplicate_output_for_capture` 失败直接返回 `false` 而非谎报启动成功；② `submit_cached_frame` 与 `capture_gdi_fallback` 严禁进入 GDI `BitBlt` 回退；③ `poll_cursor_changed` 禁用旧 GDI 名称 `EnumDisplayMonitors` 重绑，仅在严格目标与当前句柄/名称一致时刷新矩形 | Windows 便携全量构建（0 错误 0 警告）+ 交互桌面 `--strict-dxgi-probe` 退出 `0`（句柄 `59048329` 建屏、首帧、切模式、销毁 0 误复制、`strict_virtual_output_unavailable`、缺失拒绝重启、重建换句柄 `29559445` 恢复出帧） |
| P1-3（启停二次核验与触控绑定一致性） | 镜像与手动扩展模式改为 `capture->start()` 成功后统一绑定触控，启动失败分支明确清 `display_binding_ready` 与 `input_target_mode`；严格模式启动后若 `session->work_mode()` 已切换或 `resolve_strict_virtual_capture_source` 失效，立即 `capture->stop()`、撤销绑定并避免置 `display_binding_ready = true` | `test_round6_strict_recovery_and_binding_lifecycle` 覆盖启动期间失独立、启动期间切模式及手动/镜像启动失败三类场景 |
| P2-1（自动切手动释放托管屏） | 手动扩展分支在所选显示器并非本连接托管创建的虚拟屏时，调用 `release_virtual_display_for_channel` 销毁旧自动托管屏并刷新显示器列表 | `test_round6_strict_recovery_and_binding_lifecycle` 验证自动创建 V100 后切换手动物理屏 P1 时触发移除且 `!has_managed_display` |
| P2-2（无 `target_id` 手动刷新与并发测试竞态） | `prepare_manual_capture_monitor` 在 `target_id == 0` 且仅存在唯一同名虚拟屏时支持 `HMONITOR` 刷新（重名歧义仍拒绝）；修复 `contract_tests.cpp:10140` 既有并发测试主线程未等待 `reader` 线程启动的调度竞态（保留原有 `active_reads > 0` 断言） | `test_round5_manual_virtual_display_adjustment` 新增无 `target_id` 换句柄与歧义用例；Windows 交互桌面全量便携契约测试首次全绿退出 `0` |

最新验证命令与产物（2026-12-22）：

| 验证项 | 退出码 | 结果 |
| --- | --- | --- |
| `make test` | `0` | 共享核心测试全部通过 |
| `LIBUSB_INCLUDE_ROOT=... bash apps/common/tests/run_platform_tests.sh` | `0` | 含 `windows-host real-libusb syntax check`、`all Windows contract tests passed`、`all platform test suites passed` |
| `DM_WIN_HOST=Administrator@100.65.120.57 bash scripts/build-windows-remote.sh --verify`（Tailscale + `windows_ed25519`） | `0` | 全量便携编译、`wdi-bind.exe`、`verify-win.ps1`（`pe_machine=0x8664`、`launch=running_after_8s`）与 Inno Setup 安装包均通过 |
| Windows 交互桌面便携契约测试（`contract_tests.exe`） | `0` | `all Windows contract tests passed`（含 `#ifdef _WIN32` 与第 10140 行并发测试） |
| Windows 交互桌面 `--strict-dxgi-probe` | `0` | 全流程通过（`duplicate_calls=0`、同地址换句柄 `59048329 → 29559445` 恢复出帧） |
| `git diff --check` | `0` | 空白检查通过 |

最新 `dist/windows/` 产物校验和：
- `dist/windows/桌伴副屏.exe` SHA-256 `69e64a8ba26fb9da45dc21675e9f49b98c13d2eb64e4d886fc5b44b547d4ac31`
- `dist/windows/DeskMate-v2.0.0-windows-x64.zip` SHA-256 `24a880e6448888e529a0eb884941252e7f46af4c61d4d355392feb6fba8b2c15`
- `dist/windows/DeskMate-v2.0.0-windows-x64-setup.exe` SHA-256 `603bccc1d566e97f0c95da8a49d98b37fcab596258aaa9f94fc618f435d578c7`

真机实测补记（Windows 11 Build 26300 / CP936 / RTX 4080 Laptop + Intel UHD / Parsec VDD 0.45 / UsbDk 运行中）：
- **#70**：隔离 CP936 `TEMP`（含 `_test_😀`、`Battlefieldâ„¢ 6 Open Beta`、存活 PID 与非数字目录）及含 Emoji/乱码父目录实测启动与清理均通过，`APP_CRASH_EVENTS=0`，哨兵文件 100% 保留。
- **#71 / #72 空载基线**：UsbDk 运行中空载连续观测 120 s，`BT_PNP_REENUM_EVENTS=0`、`ALL_PNP_EVENTS_120S=0`、全部蓝牙设备保持 `OK`；空载内存稳定在 `68.0 → 67.8 MB`、`Handles=635`、`Threads=19`。
- **真机端到端复验**：用户已在实机完成端到端连接与交互测试并通过（官方 CI 原生 MSVC + CTest 随 PR 门禁运行；#67 另立需求未实施）。

### Windows 复制拓扑持久化、CCD 统一提交与看门狗修复（P0–P5，2026-12-25）

背景与决策见 [ADR 0008](./adr/0008-windows-persist-extended-topology.md)。本次在 `59d94ec` 基线上实施 P0–P5，并修复了两处 Windows 构建阻塞（`apps/common/src/lan_socket.cpp` 补充 `<mswsock.h>` 以声明 `SIO_UDP_CONNRESET`；`apps/windows-host/src/updater.cpp` 修复两处 `std::filesystem::path(buf, len)` 为迭代器区间 `std::filesystem::path(buf, buf + len)`）及一处 `contract_tests.cpp` CP936 窄字符路径拼接异常（`cn_root / utf8_to_fs_path(...)`）：

| 编号 | 改动要点 | 验证状态 |
| --- | --- | --- |
| P0 | 会话统计追加 `duplAttempts / duplLost / duplNull / gdi / acquireTimeouts / pointerOnly`；`initial_idr_timeout` 与 `strict_virtual_no_present` 输出活动路径与 DXGI/模式快照；`resolve_strict_target` 失败附活动路径摘要；诊断头补充版本号与 `RtlGetVersion` 系统版本；GDI 回退记录 `HRESULT`/原因/输出名/适配器并在启动日志标注 `[GDI 回退]`，重开失败 10 s 节流记录 | **macOS + Windows Session 2 契约测试通过**；探针实测输出 `OS=Windows 11 10.0.26300` |
| P1 | `ensure_extended_topology_impl` 改用 `run_display_config_transaction(api, true)`：`SDC_VALIDATE` 不带 `SAVE`、`SDC_APPLY` 带 `SDC_SAVE_TO_DATABASE`（新建与复用均适用，禁用 `SDC_TOPOLOGY_*`，保留物理复制组）；迁移后重查并补执行持久化保存；日志含 `saved=1` 与「复制改为扩展」提示 | **macOS + Windows 契约测试与 seam 断言通过**；单物理屏构建机实测 `saved=1` / `CREATE2` 直接复用独立路径且记忆位置与模式（**`P+V` 真机复制组与双物理屏混合拓扑待测**） |
| P2 | `apply_monitor_layout` 与 `arrange_extended_monitors` 统一改用 `apply_monitor_layout_ccd()`（复制组共享 source 只改写一次、冲突/缺失拒绝、应用后复核拓扑），移除 `ChangeDisplaySettingsExW(nullptr)` 统一提交 | **macOS + Windows 契约测试 + 构建机实测通过**（左移 `rect=(-1333,0)` / 右移 `rect=(1707,0)` 均 `ok=1 staged=1 unchanged=1 failed=0`，主屏与 `indep=1` 保持不变） |
| P3 | `apply_best_mode_for_monitor` 改用 CCD `SetDisplayConfig` 提交（`sourceMode.width/height`、`IDENTITY`/`ROTATE90`、`refreshRate`、`modeInfoIdx=INVALID`），不再回退 `CDS_UPDATEREGISTRY`；保留 Parsec 自定义模式注册与 `VDD_IOCTL_UPDATE` | **macOS + Windows 契约测试 + 构建机实测通过**（`2000x1200@60 [CCD IDENTITY] (ccd=0 saved=1)`、`1200x2000@60 [CCD ROTATE90] (ccd=0 saved=1)`、`1920x1080@60 [CCD IDENTITY] (ccd=0 saved=1)` 均成功） |
| P4 | 严格模式 `StrictFirstFrameWatchdog`：启动 1.5 s 仍 0 帧且 duplication 有效时记录快照并经 `capture_sync` 执行 1 次拓扑复核与 `reopen_now_`；恢复 2 s 后仍无帧以 `strict_virtual_no_present` 断开并提示用户在 Windows 显示设置中选择「扩展这些显示器」 | **macOS + Windows 契约测试通过**；待用户复制模式真机触发验证 |
| P5 | 异步 MFT 停摆看门狗扩展至中途（有待编/在途帧且 2 s 无新输出），按「强制关键帧并重建当前 MFT → 回退同步 MFT → 切换软件编码器」三级有界恢复，全部失败上报 `encoder_stalled`；会话层 `streaming` 超过 5 s 无编码帧且采集推进触发有界重启（最多 3 次、冷却 10 s）；`DXGI_ERROR_NOT_CURRENTLY_AVAILABLE` 提示「请关闭录屏或远程桌面类软件」 | **macOS + Windows 契约测试通过**；镜像 10 分钟稳定性长跑与人工注入 MFT 停摆待真机补测 |

Windows 远程构建与交互桌面实测结果（`PC-20261122RWRQ` / Windows 11 `10.0.26300.10251` / Session 2 / LLVM-MinGW `20261117` / libusb `1.0.30` / Inno Setup 6 / Parsec VDD 0.45）：

| 命令 / 测试项 | 退出码 | 结果 |
| --- | --- | --- |
| `env -u SSH_AUTH_SOCK DM_WIN_HOST=Administrator@100.65.120.57 bash scripts/build-windows-remote.sh --verify` | `0` | 全量便携编译应用源码 **0 错误 0 警告**，`wdi-bind.exe`、`verify-win.ps1`（`pe_machine=0x8664`、`pe_subsystem=2`、`pe_opt_magic=0x020B`、`launch=running_after_8s`）、ZIP 与 Inno Setup 安装器均通过 |
| Windows Session 2 `C:\dm\buildwork\contract_tests.exe` | `0` | `CT_EXIT_CODE=0`，`all Windows contract tests passed`（含 P0–P5 全部新用例、`#ifdef _WIN32` SDK `static_assert` 及中文路径测试） |
| Windows Session 2 `C:\dm\buildwork\contract_tests.exe --strict-dxgi-probe` | `0` | 建屏 `1280x720@60 [CCD IDENTITY] (ccd=0 saved=1)`、首帧出画、切 `1920x1080@60 [CCD IDENTITY] (ccd=0 saved=1)`、移除后 `duplicate_calls=0` 上报 `strict_virtual_output_unavailable`、重建同目标换句柄 `28512293 → 203952577` 恢复出帧 |
| Windows Session 2 `C:\dm\buildwork\clone_probe.exe --clone-first` | `0` | `CREATE1`（`2000x1200@60`）→ `LAYOUT_LEFT`（`-1333,0`）→ `MODE_PORTRAIT`（`1200x2000@60 ROTATE90`）→ `MODE_LANDSCAPE`（`2000x1200@60 IDENTITY`）→ `LAYOUT_RIGHT`（`1707,0`）→ `DESTROY1` 回单屏 → `CREATE2` 直接独立且记忆位置 `(1707,0)` 与模式 → `DESTROY2` 恢复单物理屏 `1707x1067@240` |

最新 `dist/windows/` 产物校验和：
- `dist/windows/桌伴副屏.exe`（6,543,872 B）：SHA-256 `d663338cf6e4ed5f6ab3b19dcb8ada50bb3d0e66fbe35b4c1a0ef524458de0cf`
- `dist/windows/DeskMate-v2.2.0-windows-x64.zip`：SHA-256 `1302ed133a9fa3c29cb09de0de0ec4e430881a2cac693de119d3737ece0ea15e`
- `dist/windows/DeskMate-v2.2.0-windows-x64-setup.exe`（14.98 MB）：SHA-256 `78fe267a0644168cbf87a30850861b16fe33bf60ed665643a47e2a17cddf230d`

**未测边界（如实标注，待硬件/用户真机补测）**：
- 构建机仅接入单块物理屏（`70384:0/4354`），`DisplaySwitch.exe /clone` 未能在建屏前形成物理复制组，因此「**双物理屏复制组 + 平板独立扩展**」混合拓扑、「**拔出平板后两块物理屏仍保持复制**」以及「**用户机 Intel 核显 + 复制模式初次 `ADD` 进复制组 → 迁移 → `migration_saved=1` → 二次直入独立扩展**」尚未在真机复现验证。
- 镜像模式连续 10 分钟稳定性压测与中途人工注入异步 MFT 停摆实机测试待补测。
- 构建机无 `cl.exe` / `cmake` / `ninja`，官方 MSVC CTest 依赖 GitHub Actions CI `windows-host` 任务验证。

### Windows 双显卡（Optimus / MX130）DXGI 分级降级与严格 WGC 兜底（Phase A–D，2026-12-25）

背景与决策见 [ADR 0009](./adr/0009-windows-hybrid-gpu-dxgi-to-wgc-fallback.md)。在保留上述全部未提交 P0–P5 改动与 `59d94ec` 线程安全约束的前提下，实施 Phase A–D（同时为 `CaptureSyncWorker::run()` 补充 Windows `CoInitializeEx(COINIT_MULTITHREADED)` / `CoUninitialize()`，确保从工作线程调用 WGC 激活工厂不会触发 `CO_E_NOTINITIALIZED`）：

| 阶段 | 改动要点 | 验证状态 |
| --- | --- | --- |
| Phase A | `diagnostic_snapshot()` 与首帧超时/看门狗日志追加 `backend=dxgi1\|dxgi0\|wgc\|gdi`、`lastAcquireHr=0x...`、`acqFail{al,ic,ad,ot}`、`wgcAdapter` 及降级/失败时的本机 DXGI 适配器摘要（名称 + `VendorId` + `LUID` + `primary`） | **macOS + Windows Session 2 契约测试与 `--strict-wgc-probe` 实测通过** |
| Phase B | 新增跨平台纯状态机 `DxgiCaptureEscalationPolicy`：`dxgi1` 在 `cap=0` 下连续 3 次 `AcquireNextFrame` 致命失败 → `dxgi0`（禁用 `DuplicateOutput1`、暂停编码线程、释放全部 D3D11/MFT 资源后重建设备并走经典 `IDXGIOutput1::DuplicateOutput`）→ 再连续 3 次 → `wgc`；非严格镜像模式初始 DXGI 失败优先尝试 `wgc`，不可用才退回 `gdi`；收到首帧即锁定后端 | **macOS + Windows Session 2 契约测试通过**；**Win10 19045 + MX130 真机自动升级链路待用户侧验证** |
| Phase C | 新增零 C++/WinRT 纯 COM ABI 头 `apps/windows-host/src/winrt_wgc_abi.hpp`（动态加载 `combase.dll`/`d3d11.dll`，零额外静态链接库，所有 IID 与 vtable 槽位对照 `llvm-mingw` 工具链 IDL 核验）：`CreateForMonitor` + `CreateFreeThreaded` + `FrameArrived` + `Recreate`；切换 WGC 时优先在主屏核显适配器重建 `ID3D11Device` / `dxgi_manager_` / 纹理池 / 编码器；监听 `Item::Closed` 并每 250 ms 复核 `validate_strict_wgc_target`，失效立即中止（0 物理屏泄漏，严格模式绝不回退 GDI）；回调仅持 `std::shared_ptr<WgcCallbackState>` + 原子 `closed` | **构建机 Session 2 `--strict-wgc-probe` 实机通过**（真机出帧、切模式 `Recreate` 出新帧、移除即停 `strict_virtual_output_unavailable`、缺失拒绝启动、重建换句柄恢复出帧） |
| Phase D | 修复 `StrictFirstFrameWatchdog::evaluate()` 在 `duplNull=true && duplLost>0`（及 `wgc_active`）时不计时的盲区，恢复窗口调为 2.5 s + 2.5 s；`duplLost >= 5` 且采集位于非主屏适配器时提示「请在 Windows 图形设置中将『桌伴副屏.exe』设为『节能（核显）』后重试」（不修改 `HKLM`） | **macOS + Windows Session 2 契约测试通过**；待用户 MX130 真机验证 |

本地门禁与 Windows 远程全量验证结果（`PC-20261122RWRQ` / Windows 11 `10.0.26300` / Session 2 / LLVM-MinGW `20261117` / libusb `1.0.30` / Inno Setup 6 / Parsec VDD 0.45）：

| 命令 / 测试项 | 退出码 | 结果 |
| --- | --- | --- |
| `make test && bash apps/common/tests/run_platform_tests.sh` | `0` | 共享核心、LAN、契约测试与跨平台套件全部通过 |
| `env -u SSH_AUTH_SOCK DM_WIN_HOST=Administrator@100.65.120.57 bash scripts/build-windows-remote.sh --verify` | `0` | DeskMate 源码 **0 错误 0 警告**，`wdi-bind.exe`、`verify-win.ps1`（`pe_machine=0x8664`、`pe_subsystem=2`、`pe_opt_magic=0x020B`、`launch=running_after_8s`）、ZIP 与 Inno Setup 安装包均通过 |
| Windows Session 2 `C:\dm\buildwork\contract_tests.exe` | `0` | `all Windows contract tests passed`（含 Phase A–D 新增单测） |
| Windows Session 2 `C:\dm\buildwork\contract_tests.exe --strict-dxgi-probe` | `0` | 建屏 `162401977`、首帧、切 `1920x1080@60`、销毁 `duplicate_calls=0` 上报 `strict_virtual_output_unavailable`、缺失拒绝启动、重建换句柄 `292818567` 恢复出帧 |
| Windows Session 2 `C:\dm\buildwork\contract_tests.exe --strict-wgc-probe` | `0` | `backend=wgc wgc=1 cursorCap=1 borderOff=1 wgcAdapter="NVIDIA GeForce RTX 4080 Laptop GPU"`、`duplAttempts=0`、首帧 `cap=2 enc=2`、切 `1920x1080@60` 触发 `Recreate` 恢复 `cap=9 enc=19`、销毁后停流报 `strict_virtual_output_unavailable`、缺失拒绝启动、重建换句柄 `378801457` 恢复出帧；探针末尾即时 `WGC_PROBE_FINAL monitors=2`，随后 `Get-PnpDevice -Class Monitor -Status OK` 确认仅剩 1 块物理屏 `Integrated Monitor (NE180QDM-NZ2)` |

最新 `dist/windows/` 产物校验和：
- `dist/windows/桌伴副屏.exe`（6,588,928 B）：SHA-256 `8df6c771840b12381081621ce6e32b53125f2ea56d1aebdea050ce4b7bbf29de`
- `dist/windows/DeskMate-v2.2.0-windows-x64.zip`（14,589,499 B）：SHA-256 `595aea054abb0937e3851b2cf284a99e63ad6d33ed7de3bc6d5d98e2b6793914`
- `dist/windows/DeskMate-v2.2.0-windows-x64-setup.exe`（15,719,773 B）：SHA-256 `085e40ad700250c4e79dc673a2b361e5bb43ff098bb73742fc9f66a253e00d2b`

**未测边界（如实标注）**：
- **`Windows 10 19045 + Intel 核显 + NVIDIA GeForce MX130` 双显卡真机**尚未运行本版本实测（自动 `dxgi1 → dxgi0 → 严格 WGC` 升级路径、跨卡重建至核显设备后的 Intel QSV 编码、以及 Win10 19045 上 `Session3::put_IsBorderRequired(false)` 跳过后的实际视觉边框仍待用户真机验证）。
- 构建机 `PC-20261122RWRQ` 主屏与 Parsec 虚拟屏均在 Windows 11 26300 上运行，因此 `--strict-wgc-probe` 直接验证了 `prefer_wgc_for_test` 路径（`cursorCap=1 borderOff=1`），未在构建机复现 MX130 的 `AcquireNextFrame` 连续失帧。
- 构建机无 `cl.exe` / `cmake` / `ninja`，官方 MSVC CTest 依赖 GitHub Actions CI `windows-host` 任务验证。


---

## 3. 正式硬件门禁探针状态（`probes/`）

仓库中的 [`probes/`](../probes) 目录保留了早期的独立验证探针与原始记录，各正式门禁（Gate 0–4A）在独立基准报告口径下的状态如下（产品端端到端链路已在日常实机中可用，但不替代下述独立形式化门禁）：

| 门禁 | 关注范围 | 探针与记录状态 |
| --- | --- | --- |
| **Gate 0** | HiDPI 虚拟屏创建、锁屏/睡眠清理、Developer ID 签名与公证 | 探针 `make test` 通过；早期 macOS 私有 API 2x 校验曾记录于 `probes/gate0/records/`；Developer ID 公证分发尚未执行 |
| **Gate 1** | USB AOA 直连拓扑（非 Hub）、持续双向吞吐、拔线重连与后台冻结注入 | `probes/gate1` 完成真机 AOA 重枚举、双向 Bulk 与 `eventfd` 唤醒实测；因实测经 USB 2.1 Hub，正式基准结论暂记为 `NOT EVALUATED` |
| **Gate 2A / 2B** | USB Network Fallback（NCM/ECM）备选通道 | Gate 2A 探针校验通过；AOA 主路线已跑通，Plan B（Gate 2B）标记为 `wontfix` |
| **Gate 3** | `AVCodec` 低延迟、Flush/Reset、Last Good Frame 独立基准探针 | 探针已完成 640×360 解码与冻结恢复记录；Annex-B 硬解已在产品端 `apps/harmonyos-client` 跑通 |
| **Gate 4A** | 跨端四时间戳与 240fps+ 高速摄影光学延迟基线 | 探针 `probes/gate4a` 已就绪：本机软件基线（四时间戳校时 + 软件分阶段打点）已**真实执行**并落盘 `probes/gate4a/records/local-software-baseline.json`；240fps 光学采集仍为 `PENDING_HARDWARE_CAPTURE`、1h 120Hz 浸泡仍为 `NOT_EVALUATED`，因此**不宣称任何光学延迟数值达标**（详见下方「Gate 4A 探针」） |

### Gate 4A 探针（`probes/gate4a/`）

Gate 4A 依据 [ADR 0006](./adr/0006-handshake-security-host-lifecycle-and-perf-gates.md)
（只验证四时间戳校准、软件分阶段打点与 ≥240fps 摄影测量可复现，**不设性能通过阈值**）与
[ADR 0007](./adr/0007-virtual-display-gate-perf-methodology-and-no-audio.md)（每种负载 ≥100 个
有效跳变、伪随机非同步间隔、P50/P95/P99 + 样本量 N + 保守误差上界 `epsilon`、三态判定
`L+epsilon<=40ms` 通过 / `L-epsilon>40ms` 不达标 / 其余不确定）。

本机已**真实执行**并落盘的软件基线（`probes/gate4a/records/local-software-baseline.json`，
`make -C probes/gate4a bench`）：

| 项 | 实测（本机 Apple M4 / macOS 27.3 / arm64） |
| --- | --- |
| 12 KiB 分片策略下 40 KiB P 帧端到端软件耗时（60/90/120 Hz，4 分片） | P50 0.0077–0.0078 ms、P95 0.0083–0.0084 ms、P99 0.0087–0.0094 ms |
| 12 KiB 分片策略下 600 KiB VBV 封顶 IDR（49 分片）端到端软件耗时（60/90/120 Hz） | P50 0.1005–0.1017 ms、P95 0.1049–0.1068 ms、P99 0.1129–0.1164 ms |
| `HostSession → DeviceSession` 会话级交付（同上两种帧型） | P50 0.0077–0.0983 ms、P95 0.0079–0.1018 ms、P99 0.0086–0.1109 ms，360/360 帧载荷逐字节校验通过 |
| 纯软件流水线吞吐（内存 `ByteIo`，非线上） | 35–43 Gbps |
| `0x05` 四时间戳校时（对称 2 ms/2 ms） | RTT 4.000 ms、误差上界 `RTT/2` = 2.000 ms、偏移误差 P95 0.000 ms |
| `0x05` 四时间戳校时（不对称 2 ms/6 ms） | RTT 8.000 ms、误差上界 4.000 ms、偏移误差 P95 2.000 ms（上界覆盖） |
| 双向 `0x05` 会话内交换 | Host 发起 RTT 7833 ns / 误差上界 3916 ns；Device 发起 RTT 2833 ns / 误差上界 1416 ns（均观测到估计） |

**证据边界**：以上仅为共享 C++20 核心的协议分片 / 调度 / 重组与校时软件耗时，
**不含** USB AOA 真实 Bulk 吞吐与线上时序、VideoToolbox / Media Foundation 编码、
HarmonyOS / Android 解码与渲染、面板响应与光子延迟。真实 USB 链路、编码器与设备侧
分阶段耗时仍需真机诊断快照（`probes/gate4a/scripts/analyze_soak.py`）。

光学采集与浸泡状态（**未执行，不得据此宣称任何数值达标**）：

| 项 | 状态 | 原因 |
| --- | --- | --- |
| 240fps+ 光学相对光子延迟 | `PENDING_HARDWARE_CAPTURE` | 未拍摄相机录像；`scripts/analyze_optical.py` 与 `target/optical-target.html` 已就绪，待真机 + 相机 |
| 1h 120Hz 浸泡稳定性 | `NOT_EVALUATED` | 未采集真机 1h 桥接日志 / 设备快照 / Host CPU+RSS |
| `gate_4a_conclusion` | `not_evaluated` | 上述两项未执行，Gate 4A 不产生通过结论 |

**光学证据等级**：`scripts/analyze_optical.py` 按输入来源强制区分 `source_kind` 与
`evidence_class`——只有 `--video` 真实相机录像会输出 `source_kind: "video"` /
`evidence_class: "real-optical-capture"` / `gate_4a_qualifies: true`，并写入真实录像
来源（`sha256`、`width`/`height`、`probed_camera_fps >= 240`、`frame_count`、
host/device ROI）；`--luminance-csv` / `--luminance-json` 一律为
`synthetic-luminance-series` / `gate_4a_qualifies: false`，即使数值落在通过区间也只会被
降级为 `NON_AUTHORITATIVE_SYNTHETIC`，**永远不会产出权威 `PASS`**。
`scripts/validate_records.py` 对任何 `real-optical-capture` 记录强制要求 `source_kind == "video"`
与完整 `video` 来源字段，并对 `synthetic-luminance-series` 一律拒绝官方 `PASS`；
分析器与校验器两端都拒绝 `--exposure-ms <= 0`、超过一帧间隔的曝光、`[24, 500]` Hz 之外的
刷新率与 `> 1000 ms` 的配对窗口。

操作顺序见 [probes/gate4a/RUNBOOK.md](../probes/gate4a/RUNBOOK.md)，证据模板见
[probes/gate4a/evidence/TEMPLATE.md](../probes/gate4a/evidence/TEMPLATE.md)。

---

## 4. DeskMate v2.5.0 研发阶段自动化验证与真机门禁总览（2026-12-27）

基于 `v2.4.0`（`2be39a1`），v2.5.0 已完成 Phase 1–6 的代码与自动化单元测试，并在 Phase 7（本机 Apple M6 / macOS `27.3.1` Build `26C91` / ARM64）完成了 Gate 4A 软件流水线复测对照与 T40 硬件测量台账建档。详细台账见：

- 实施总台账与阶段交接：[v2.5.0-implementation-tracker.md](./v2.5.0-implementation-tracker.md)
- AOA 2.0 HID 四组合验证矩阵（T06）：[v2.5.0-aoa-hid-matrix.md](./v2.5.0-aoa-hid-matrix.md)
- 性能基线、Phase 7 复测、高速摄影与功耗对照台账（T09 / T40）：[v2.5.0-perf-baseline.md](./v2.5.0-perf-baseline.md)
- 无线与蓝牙 HID 可行性预研报告（T37）：[v2.5.0-wireless-hid-feasibility.md](./v2.5.0-wireless-hid-feasibility.md)

### 4.1 证据分层总表（严格遵守 PRD 10.1 / 10.6 / 11.3）

| 类别 | 范围与实测证据 | 当前状态 |
| --- | --- | --- |
| **代码已实现 / 自动化通过** | • **共享 C++20 核心**：`make test`（7 个测试程序 / 23 suites 通过，含 `0x1E` 就绪反馈、`0x1F` 键鼠共享控制与 `WorkMode::InputShare=5` 兼容协商）<br>• **桌面共享 Rust 核心**：`desktop-core` `115/115`（clippy 零警告、零外部 crate），覆盖就绪状态机、五态能力矩阵、三级恢复、资源生命周期保护、兼容链路选择、单一输入焦点、快捷键/穿屏路由、智能空闲/弱网/电量热压力策略与公平多设备调度<br>• **桌面 GPUI 业务与界面**：`desktop` `75/75`（`deskmate-app` 64/64、`deskmate-ui` 5/5，clippy 零警告），覆盖真实状态防伪、配置迁移/回滚、白名单脱敏报告、五模式统一命名、六组设置单项搜索、拓扑与快捷控制、分阶段监测与 7 类归因<br>• **跨平台公共层与移动端逻辑**：`run_platform_tests.sh` 通过（含 `aoa-hid-tests`、`input-share-tests`、`wire-compat-tests`）；Android Java 16 组逻辑测试全通过（`JDK 17 -Werror -Xlint:all` 零警告）；HarmonyOS ArkTS 同构测试与双图标生成器 `--check` 全通过<br>• **Gate 4A Phase 7 软件复测**：`make -C probes/gate4a clean && make -C probes/gate4a test` 通过（153 项 Python 单测 in 0.459s + C++ `--self-test` + 受跟踪基线校验 `PASS`）；`gate4a-bench --json /tmp/gate4a-v250-phase7.json` 显示 12/12 档载荷校验全通过、零丢帧、核心流水线无回归（`90hz-session-p-frame-40kib` 单次尾抖动 +2.4 μs，仍低于帧预算 1,234 倍） | 已通过（仅限本机自动化与内存软件基准） |
| **待真机（严禁记为通过）** | • **四组合 AOA 2.0 HID 真机 H0–H4**：本机 USB 扫描仅见 2 个 Apple Hub（0 移动设备），Windows 构建机离线<br>• **P0 可靠性门禁（C03–C09、U01、H01–H05、R01–R05）**：8h 办公浸泡、100 次模式切换、20 次插拔 + 10 次休眠唤醒、双机 2h 并发、首次 60s / 有线 3s / 无线 5s 计时<br>• **P1 显示与光学门禁（T40 / P05）**：60/120Hz 有效输出帧率与丢帧率、1h 120Hz 浸泡（`NOT_EVALUATED`）、≥240 fps 光学相对光子延迟（`PENDING_HARDWARE_CAPTURE`）<br>• **P2 功耗对照（T40 / P06）**：`v2.4.0` vs `v2.5.0 智能均衡` vs `v2.5.0 节能` 双端分开计量（`PENDING_HARDWARE_POWER_METER`）<br>• **四端真机 UI / 截图 / 读屏与打包验收**：macOS/Windows 正式打包、Android APK、HarmonyOS `.hap` 与深浅色/窄屏/无障碍实机检查<br>• **既有 Schema 漂移**：`kMaxVideoFragments=255` vs `probes/gate4a/scripts/validate_records.py` 硬编码 `== 64` | **`待真机` / 暂不放行发版门禁** |
| **可公开支持（当前对外口径）** | • **继续保留并支持 `v2.4.0` 既有四模式**（扩展副屏、镜像主屏、键盘与触控板、数位板，含既有 Vibe、双向音频、文本剪贴板、手写笔、升级与多设备能力）<br>• **暂不对外承诺/开放**：第五模式「键鼠共享」（`combination_verified` 保持 `false`，待四组合真机 H0–H4 通过后逐组合开放）、无线/蓝牙 HID（T37 预研表明公开 API 不满足原生全局控制）、任何光学延迟数值或功耗节省百分比（`-20%` / `-25%` 仅作待真机校准目标） | 仅限于已验证既有能力 |


---

## 5. Rust 单栈收口与旧 C++ 退役记录（2026-12-27）

> 本节为 ADR-0012 Phase 5 完成后的最新状态；上文 v2.5.0 表格中的 `make test`（C++ 核心 7 程序）、`run_platform_tests.sh` 与 `gate4a` C++ 基准行描述的是**迁移期历史快照**，对应命令与 C++ 实现现已退役或替换（`probes/gate4a` 已标注历史探针，C++ bench 目标显式拒绝编译）。

### 5.1 物理删除与构建收口
- **删除目录**：`core/`、`apps/common/`、`apps/android-client/app/src/main/cpp/`（含 `client_engine.cpp/.hpp`、`jni_bridge.cpp`、`drawing_tablet_engine_test.cpp`、`video_decoder_rust.cpp` 及旧包装头）。
- **删除 HarmonyOS 旧引擎与包装文件**：`device_engine.cpp/.hpp`、`harmony_performance_diagnostics.cpp/.hpp`、`video_decoder_rust.cpp`、`video_decoder.hpp`、`audio_player.hpp`、`fd_byte_io.hpp`、`mic_capturer.hpp`、`mic_capture_lifecycle.hpp`、`session_reconnect_policy.hpp`、`video_recovery_policy.hpp`，以及 `apps/harmonyos-client/tests/` 下 4 个依赖它们的 C++ 测试。`libdeskmate_device.so` 生产源码仅保留 `napi_init.cpp`。
- **删除迁移期互操作进程**：`core/tests/rust_interop_peer.cpp` 与 `rust/crates/deskmate-protocol/tests/cpp_interop_tests.rs`。Rust 与旧 C++ 双向互操作已在迁移期实测通过，退役后转为 Rust 端对端互操作门禁（`session_interop_tests.rs`、`mobile_runtime_tests.rs`）。
- **根构建**：根 `Makefile` 改为 `test-rust`（cargo workspace test）+ `test-cabi`（`tests/cpp/` 7 个测试链接 `libdeskmate_cabi.a`）+ `test-facade`（`cpp_facade_smoke`）；根 `CMakeLists.txt` 移除 `deskmate_protocol` / `apps/common` / `DESKMATE_BUILD_ANDROID_CLIENT`，保留 MSVC `/utf-8`、`DESKMATE_BUILD_WINDOWS_HOST` 与 `DESKMATE_BUILD_PLATFORM_TESTS`；Windows 契约测试在 `WIN32` 下注册 `add_test` 并链接 Win32 系统库。
- **Windows MSVC 工具链与 C ABI 产物对齐**：新增 `rust/crates/deskmate-cabi/cpp/standalone.cmake`，在 MSVC 下强制 `RUSTUP_TOOLCHAIN=stable-x86_64-pc-windows-msvc` 并传入 `--target <msvc triple>`，产物固定输出到 `cabi-target/<triple>/release/deskmate_cabi.lib`；修复远程环境默认 `gnullvm` 工具链产出 `.a`、导致 MSVC 链接报 `LNK1181` 找不到 `.lib` 的问题。
- **Windows 契约测试与虚拟屏实现修复**：
  - 修复 `VirtualDisplayManagerTestAccess::use_driver` 裸指针借用栈上 `DriverHooks` 导致的析构悬空：改为 `VirtualDisplayManager` 通过 `std::optional<DriverHooks> owned_driver_hooks_` 持有副本，并在 2 处后置 `hooks.ensure_reuse_topology` 重赋值后再次同步。
  - `test_monitor_layout_apply_result_semantics` 补充 `#ifndef _WIN32` 限定（原注释本就限定 non-Windows host）；`ensure_extended_topology_impl` 在 `target_id` 缺失时于查询显示配置前提前返回 `AmbiguousTarget`，拒绝误改任意虚拟屏。

### 5.2 已实际执行的自动化与构建验证（全部实测通过）
- **Rust 门禁**：`cargo fmt --all -- --check` 退出 0；`cargo clippy --locked --all-targets -- -D warnings` 退出 0；`cargo test --locked --workspace` 退出 0（32 个 test result ok 汇总，共 **221 passed / 0 failed**）；`armv7-linux-androideabi` clippy `-D warnings`（含 `lan_fec`/`lan_crypto` 精确 `cfg` 修复）退出 0。
- **交叉 `cargo check --locked`**：`aarch64-unknown-linux-ohos`（protocol/transport/mobile-core/mobile-engine/ohos-ffi）、`aarch64-linux-android` 与 `x86_64-linux-android`（含 android-ffi）、`aarch64-apple-darwin` 与 `x86_64-apple-darwin`（`--workspace`）均退出 0。
- **`desktop-core`**：clippy `-D warnings` 退出 0，`cargo test` **120 passed**。
- **`make test`**：退出 0；`tests/cpp/` 7 个可执行测试（`update_tests`、`rust_cabi_test`、`protocol_extensions_tests`、`session_extensions_tests`、`session_handshake_tests`、`session_lifecycle_tests`、`lan_core_tests` 23 suites）与 `cpp_facade_smoke` 全部链接 Rust 静态库运行通过。Windows `contract_tests` 经根 CMake 在本机 macOS 构建并通过 `ctest --no-tests=error`（1/1 Passed）。
- **macOS Host**：`make -C apps/macos-host test` 与 `app-test` 均退出 0（输出至 `dist/macos/桌伴副屏.app`）；CI 的 Windows libusb 源语法检查（改用 facade include）本机实测 0 退出。
- **Android Java**：`apps/android-client/tests/run_java_tests.sh`（JDK 17 `-Werror -Xlint:all`）自动编译并运行全部 **20/20** `*Test.java` 通过（含 Step3a/Step3b、DrawingTablet、CanvasGesture、ClipboardSync）。
- **HarmonyOS Python**：`apps/harmonyos-client/tests/` 下全部 **7 个** `run_*.py` 脚本逐个退出 0。
- **Android 离线打包与验收**：默认 debug `package_apk.sh` 与 `SIGN_MODE=release package_apk.sh` 均退出 0；`dist/android/DeskMate-v2.4.0-android.apk`（含 `.sha256`）经协调者验收脚本验证：`arm64-v8a` 与 `x86_64` 各 1 个 `.so`、16 KiB ELF 对齐、**63 个 JNI 方法**、ZIP `zipalign -P 16` 与签名连续性全部通过。
- **HarmonyOS unsigned HAP**：`scripts/build-mobile-rust.sh --target ohos --profile release --check` 通过（8 个导出符号 OK）；`hvigorw assembleHap ... buildMode=debug --no-daemon` 退出 0（本机 Node 24 下 release 模式 hvigor `fs.rmdir recursive` 兼容问题与代码无关）。产出 `entry/build/default/outputs/default/entry-default-unsigned.hap` 并归档至 `dist/harmonyos/DeskMate-v2.4.0-harmonyos-unsigned.hap`。HAP 内 `libs/arm64-v8a/libdeskmate_device.so` 的 `llvm-nm -D` 动态符号 6775 行中 `DeviceEngine` 计数为 **0**，导出 `dm_ohos_runtime_v1` / `dm_ohos_rt_*`，4 个 `LOAD` 段对齐均为 `0x4000`（16 KiB），`NEEDED` 仅为系统库与 `libc++_shared.so`。
- **Windows 原生 MSVC 门禁闭环**：在 Windows 实机（`192.168.101.76`，VS 2022 Build Tools MSVC `cl.exe` + Ninja + `stable-x86_64-pc-windows-msvc`）从零干净目录按 CI 完全一致的参数（`-DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release -DDESKMATE_BUILD_WINDOWS_HOST=ON -DDESKMATE_BUILD_PLATFORM_TESTS=ON`）构建，42 步全部通过；`ctest --output-on-failure --no-tests=error` 输出 **1/1 Passed（3.35s），100% tests passed**，退出码 0（修复迭代中另连续 10 轮增量 CTest 全绿）。
- **Windows 删目录后正式远程重打包**：删除 `core/`、`apps/common/` 后最终重跑 `bash scripts/build-windows-remote.sh --verify` 退出码 0：MSVC 编译、GPUI release 链接、`wdi-bind.exe`、Inno Setup 安装器全部成功，`verify-gpui.ps1` 输出 `status=SMOKE_TEST_OK`。
- **自检与卫生**：4 个 Python 自检（release-manifest Ed25519、cask 渲染、Android icons、HarmonyOS glyphs）全部退出 0；`git diff --check` 干净；`test ! -e core && test ! -e apps/common` 成立；根目录无任何 `.apk/.zip/.dmg/.hap/.exe/.app`。

**四端最终产物与 SHA-256**（以下哈希均已核对本地 `.sha256` 文件一致）：

| 平台 | 产物路径 | SHA-256 |
| --- | --- | --- |
| macOS Host | `dist/macos/桌伴副屏.app`（App Bundle 目录，已打包为下列 DMG / ZIP） | 不适用（目录产物） |
| macOS Host | `dist/macos/DeskMate-v2.4.0-macos-arm64.dmg` | `615b725d880e893471b6e68225eb5e60067128bfbeb16bbba1f90b7e09446269` |
| macOS Host | `dist/macos/DeskMate-v2.4.0-macos-arm64.zip` | `e7a845b66d7db7dff8c3794144648234b60912f3005a2b0534791ae578a29946` |
| Windows Host | `dist/windows/DeskMate-v2.4.0-windows-x64-setup.exe` | `2273c0d22231668d8ab405508bf9c5a889ea837243cd212f23f59786745947dd` |
| Windows Host | `dist/windows/DeskMate-v2.4.0-windows-x64.zip` | `e5213014257425b6505ea8adc77628b313e14d42114c20ecba055cace812db5d` |
| Windows Host | `dist/windows/桌伴副屏.exe` | `799e379f798c4cc392352964c16cc3c6f9a01521e8401d14eb7843923273c19d` |
| Android Client | `dist/android/DeskMate-v2.4.0-android.apk` | `b96a84b33089313eb82924de3f2073626b2c0e7bbe3356251cd66d2031fe341d` |
| HarmonyOS Client | `dist/harmonyos/DeskMate-v2.4.0-harmonyos-signed.hap` | `25826561dbc2c4331b17a3cfb848b440a962259349f9f261c1753dc6590f8023` |
| HarmonyOS Client | `dist/harmonyos/DeskMate-v2.4.0-harmonyos-unsigned.hap`（未签名归档） | `b82e0b4cd7752c85b5acd01e81e52551165987e5cd24adff8f8d916f8471df50` |

HarmonyOS 签名使用 DevEco 自动调试签名材料（与设备安装包证书链指纹 `57f855f2187fff6f1098193a57e6aa06cfa0c41a74b6749586907daa6ef470fd` 一致）；仓库内 `apps/harmonyos-client/build-profile.json5` 保持 `"signingConfigs": []`，未提交个人签名配置。

### 5.3 四端最终覆盖安装与在线实测（协调者已执行）

- **macOS Host**：`make -C apps/macos-host dmg` 在删目录后重跑成功，`codesign --verify --deep --strict` 通过；覆盖安装到 `/Applications/桌伴副屏.app` 指向的真实路径（保留符号链接 `/Volumes/SupremacySSD/Applications/桌伴副屏.app`）。安装前二进制 `--smoke-test` 输出 `status=SMOKE_TEST_OK`；旧进程退出后新进程 PID `91268` 运行并监听 `TCP *:19820`；UDP `DM_DISCOVER_REQ_V2` 发往 `192.168.101.105:19822` 收到 `DM_DISCOVER_RESP_V2 {"v":2,"os":"mac","name":"shi-root的Mac Mini","fp":"d0923ee8d78e5f7f","port":19820}`（发往 `127.0.0.1` 因 `allow_loopback=false` 不响应属预期）。
- **Windows Host**：新 Inno Setup 包以 `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART` 覆盖安装到 `E:\application\DeskMate\`（旧二进制已备份）；安装后 `E:\application\DeskMate\桌伴副屏.exe` SHA-256 与新编译产物完全一致（`799e379f…3c19d`）；新进程 PID `23196` 监听 `0.0.0.0:19820`；从 Mac 侧 `nc -z 192.168.101.76 19820` 成功，UDP `DM_DISCOVER_REQ_V2` 到 `192.168.101.76:19822` 收到 `DM_DISCOVER_RESP_V2 {"v":2,"os":"win","name":"PC-20261122RWRQ","fp":"23a00382d6bf27de","port":19820}`。
- **Android Client**：`dist/android/DeskMate-v2.4.0-android.apk`（release 签名，versionCode `29` / `2.4.0`，仅 `arm64-v8a` + `x86_64`，16 KiB ELF 对齐、`zipalign -P 16`、63 个 JNI 符号与证书连续性均已验证）在 `emulator-5554` 上 `adb install -r` 覆盖安装成功，`am start -W` 冷启动 `Status: ok`，进程 PID `3028` 存活，`versionName=2.4.0`。模拟器处于 `10.0.2.x` NAT 隔离网段，界面显示“暂无可用电脑”符合网络隔离预期，未在模拟器上完成真实视频会话。
- **HarmonyOS Client**：签名 HAP 在两台真机上 `hdc install -r` 覆盖安装成功，`bm dump` 确认版本 `2.4.0`（`1026000`）。
  - **平板（`192.168.101.68:42425`）**：`aa start` 拉起成功（进程 `com.supremacy.deskmate` PID `64040` 存活）；局域网真实 WiFi 发现两台电脑（`shi-root的Mac Mini` `192.168.101.105:19820` 与 Windows `PC-20261122RWRQ` `192.168.101.76:19820`）；最终复查时平板正通过纯 Rust `MobileSessionRuntime` 与 Mac 保持 USB 直连会话运行中（界面显示“运行中”“断开连接”，`USB 直连 · 2800x1840@119.88`）。
  - **手机（`192.168.101.83:33743`）**：本次最终签名包已覆盖安装成功，但远程 `aa start` 被系统拒绝（错误码 `10106102`：设备物理锁屏且开发者模式下无法自动解锁）。未绕过锁屏密码；手机端 Rust 会话需用户解锁屏幕后手动启动确认。本项仅代表本次最终包已安装未启动，不与此前迁移阶段旧包冷启动验证的历史记录混淆。

### 5.4 仍未实测、不记为通过的体验与边界项

- **硬件体验与长时浸泡门禁（保持 `PENDING_HARDWARE_CAPTURE` / `NOT_EVALUATED` 口径，不记为通过）**：HDR10 PQ 主观画质、120Hz LTPO 实机刷新率稳定性、M-Pencil/S-Pen 全压感曲线主观手感、≥240fps 光学相对延迟、1h/长时功耗与麦克风长时无欠载浸泡、四组合 AOA 2.0 HID 真机矩阵、8h 办公浸泡等 PRD P0/P1/P2 门禁均未执行。
- **测试迁移口径**：原 C++ `protocol_tests` / `scheduling_tests` 内部类细粒度单测未逐条原样搬移，已由 Rust 协议/会话扩展测试、golden 测试与 `tests/cpp/` 会话级测试覆盖；原 4 个移动端 C++ 状态机测试对应覆盖已迁入 `deskmate-mobile-engine` 测试（见 5.1 与迁移报告），不声称“全部逐行等价迁移”。
- **HarmonyOS 构建模式边界**：本机 Node 24 下 `hvigorw` `release` 模式会在 `BuildNativeWithNinja` 清理阶段报 `fs.rmdir recursive` 工具链兼容错误（非项目代码错误）；本次用 debug `assembleHap` 出包，且生产 CMake 链接的就是 `release/libdeskmate_ohos_ffi.a` 静态库，已核验产物 `.so` 与 16 KiB 对齐。
- **Android 机型覆盖边界**：覆盖安装目前验证在 x86_64 模拟器（另有 armeabi-v7a 单架构 release APK 离线打包与签名验证记录），实体 Android 手机未在本次连接设备列表中做安装。
