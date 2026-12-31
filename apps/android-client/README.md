# DeskMate Android Client

Android 副屏客户端（零第三方依赖，Java UI + 纯 Rust JNI 运行时）：通过 `UsbManager.openAccessory()` 接入 AOA，经纯 Rust JNI 库
`libdeskmate_android_ffi.so`（`deskmate-mobile-engine` 的 `MobileSessionRuntime` 与 `deskmate-protocol` `DeviceSession`）驱动会话，
`AMediaCodec` 直接解码到 `SurfaceView`、Rust 音频后端播放主机系统音频，支持多点触控反控与「键盘与触控板 + 跨平台 Touch Bar」热切换。

局域网与 IP-over-USB（USB 共享网络）UDP 模式下，采用独立高优先级 UDP 收包线程 + 抖动感知帧调度（`LanFramePacer`）+ 事件驱动多 fd `poll()`（同时监听 `wake_fd`、`tcp_fd` 与 `udp_fd`，消除 1–4 ms 定时器轮询抖动）且每次唤醒最多排空 `1024` 个 UDP 数据报；支持 UDP v2 多块小矩阵 FEC（`kLanVideoConfigFlagMultiBlockUdp = 0x04`，单帧纯 UDP 最高约 `2.7 MiB`），分片足够重组时立即送入 MediaCodec；瞬时无线断链支持最多 3 次基于已配对指纹的自动重连。交帧后 25 ms 内到达的有效分片仍可计入[丢包统计](../../docs/lan-protocol-v2.md)，没有结算样本的窗口跳过反馈。
多网卡发现通过 Java `NetworkInterface` 枚举本机私网/USB 网卡（含 `rndis*`/`usb*`/`ncm*`）传给原生发现层做定向广播与单播探测，并在首页提供 12 秒 TTL 防抖缓存、失效 IP 即时剔除、`USB 共享网络` 频道/HUD 徽章与 `IP-over-USB > USB AOA > Wi-Fi LAN` 三级仲裁；诊断层同步上报 `HEVC Main 4:4:4` 硬件解码探测结果。
参考帧丢失后，客户端请求关键帧，恢复前跳过依赖缺失帧的差分视频。
无线会话收到重连请求时，客户端按原主机指纹重新验证信任关系并协商当前显示设置。重连不复用配对码或二维码。

MediaCodec 提交压缩帧失败后，客户端隔离依赖该帧的后续差分帧，等待新的关键帧。色彩配置需要变更 MediaCodec 参数时，客户端重建解码器并请求新关键帧。

## v2.5.0 工作模式与能力边界

客户端统一使用 5 种工作模式名称：**扩展副屏**、**镜像主屏**、**键鼠共享**、**键盘与触控板**、**数位板**（手机端隐藏「数位板」；**Vibe Coding** 是「键盘与触控板」内的布局，非第六模式）。

- **键鼠共享（有线 USB AOA 2.0 HID）**：客户端已实现独立授权状态机（默认仅本次、与普通配对物理隔离），但受逐组合真机验证门禁保护；`macOS × Android` 与 `Windows × Android` 两个组合当前均为 **待真机**，尚未全局开放。
- **范围边界**：无线/蓝牙 HID 本版仅完成可行性预研（v2.5.0 不支持）；通用文件互传、图片剪贴板、单应用投屏、工作空间预设与电脑输入法桥接均不在本版已支持范围内。
- **已落地 v2.5.0 增强**：六组设置（通用 / 连接 / 显示 / 输入 / 音频与协同 / 系统与诊断）与单项搜索直达（兼容旧称与技术词、返回来源页）；按稳定电脑 ID 记忆默认模式并区分全局/单设备偏好；本地脱敏诊断报告（白名单脱敏、预览即导出、无自动上传）；智能空闲补帧 / 性能偏好 / 分阶段性能归因配合桌面端生效；官方下载指引与本地配对二维码明确分离；全屏悬浮栏切换「键盘与触控板」的按钮标签统一为「触控板」，避免与「键鼠共享」混淆。

## 构建

要求：

- Android Studio（AGP 8.7 / Gradle 8.9）
- Android SDK 35
- NDK 27+（SDK Manager 安装）与 Rust `rustup` 工具链（含 Android 交叉编译 target：
  `aarch64-linux-android`、`armv7-linux-androideabi`、`x86_64-linux-android`）

生产构建已切换为纯 Rust 运行时：`NativeBridge` 只 `System.loadLibrary("deskmate_android_ffi")`，
APK 只打包 `libdeskmate_android_ffi.so`。Gradle 的 `preBuild` 会调用
`scripts/build-mobile-rust.sh` 交叉编译三个 ABI 的 Rust `.so` 到 `jniLibs`；
脚本自动选用 SDK `ndk/` 下最新安装的 NDK（也可用环境变量 `NDK` 指定），无需 CMake。

```sh
cd apps/android-client
./gradlew :app:assembleDebug
```

`local.properties` 指向本机 SDK；签名配置按 Android Studio 默认调试签名。
首次需在 Android Studio 中生成 Gradle wrapper，或执行
`gradle wrapper --gradle-version 8.9`。

### 离线打包（无需 Gradle / Maven）

没有 Gradle 或网络时，用 SDK build-tools + NDK 直接产出可安装的签名 APK：

```sh
ANDROID_HOME=~/Library/Android/sdk NDK=~/Library/Android/sdk/ndk/27.2.12479018 \
  bash apps/android-client/package_apk.sh
# -> apps/android-client/app/build/outputs/apk/debug/app-debug.apk
# -> dist/android/DeskMate-v2.6.0-android-debug.apk

# 正式 Release 签名（默认从 ~/deskmate-signing/android/deskmate-android-release.jks
# 与 macOS 钥匙串 dev.deskmate.android.release-keystore 静默读取密码）：
SIGN_MODE=release bash apps/android-client/package_apk.sh
# -> apps/android-client/app/build/outputs/apk/release/app-release.apk
# -> dist/android/DeskMate-v2.6.0-android.apk (+ .sha256)
```

脚本依次执行 Rust release 交叉编译（`scripts/build-mobile-rust.sh`，NDK clang 作为 linker，
校验 16 KB ELF `LOAD` 对齐与 63 个 JNI 导出符号）→ `aapt2 compile/link` → `javac` → `d8` →
只打包 `libdeskmate_android_ffi.so` → `zipalign -P 16` → `apksigner`。默认 ABI 为
`arm64-v8a x86_64`，可用 `ABIS="armeabi-v7a"` 或 `ABIS="arm64-v8a"` 只打单一 ABI。

#### 纯 Rust 运行时

生产包固定使用 `deskmate-android-ffi` 的 `libdeskmate_android_ffi.so`（无需任何开关环境变量）：
`jni_bridge.rs` 直接以 Rust JNI 实现 `NativeBridge.java` 声明的全部 63 个 native 方法，会话、
编解码协商、LAN 连接、剪贴板、音频与麦克风生命周期统一交给 `deskmate-mobile-engine` 的
`MobileSessionRuntime`，底层复用纯 Rust 线缆协议、USB 配件 I/O 与 LAN 传输。

```sh
rustup target add aarch64-linux-android armv7-linux-androideabi x86_64-linux-android
cargo fetch --locked --manifest-path rust/Cargo.toml --target aarch64-linux-android --target x86_64-linux-android
```

会话握手/首帧超时保持旧 Android 20 s / 10 s 语义，并依据 `preferredCodec`、`dynamicRangeMode`、
Main10 硬件支持、自定义目标分辨率与屏幕原生分辨率回退生成 `capabilities`（详见
[ADR-0012](../../docs/adr/0012-unified-rust-core-and-mobile-migration.md)）。
旧 C++ 引擎（`client_engine.cpp`、`jni_bridge.cpp` 等）与 `app/src/main/cpp/` 目录已物理删除，仓库不存在 C++/Rust 双轨开关；
现有 Java 17 UI 与平台权限、Surface 壳保留不变。

脚本同时支持 macOS 与 Linux 宿主（PR 门禁 `.github/workflows/ci.yml` 的
`android-apk` 任务在 `ubuntu-latest` 上运行）：NDK 预编译工具链目录按 `uname -s`
自动选择 `darwin-x86_64` / `linux-x86_64`，其他宿主会直接报错退出；SDK 位置优先取
`ANDROID_SDK_ROOT`，其次 `ANDROID_HOME`；JDK 优先取 `JAVA_HOME`，其次 macOS 上
Android Studio 自带的 JBR，最后回退到 PATH 上可用的 `javac`。

默认 `ABIS="arm64-v8a x86_64"` 打双 ABI 包（真机用前者，模拟器用后者），也可用 `ABIS="armeabi-v7a"` 单独构建 32 位包。

`app/build.gradle.kts` 同样支持可选的 `signingConfigs.create("release")`（读取环境变量 `ANDROID_KEYSTORE_PATH` / `RELEASE_KEYSTORE`、`ANDROID_KEYSTORE_PASSWORD` / `RELEASE_KEYSTORE_PASS`、`ANDROID_KEY_ALIAS` / `RELEASE_KEY_ALIAS`、`ANDROID_KEY_PASSWORD` / `RELEASE_KEY_PASS`），未配置时不改变 debug 构建行为。

调试密钥保存在 `app/build/debug.keystore` 并跨构建复用；删除它会导致新包
无法覆盖安装已安装的旧版本，需先卸载。若设备此前安装的是旧版 debug 签名测试包，
切换到正式 Release 签名后需先卸载一次再安装正式版，此后即可通过应用内自动更新平滑覆盖。

### 应用内 Ed25519 签名自动更新

- 在「设置 → 关于 → 应用更新」中支持检查更新、下载进度展示、取消下载、可选 GitHub HTTPS 加速前缀（直连 / `ghfast.top` / `gh-proxy.com` / 自定义 HTTPS 前缀）以及「启动时自动检查更新」（**默认关闭**，开启后仅在首页空闲态静默检查）。
- 通过 JNI 调用 `deskmate-transport` 的纯 Rust 更新清单与签名校验（`parse_and_verify_update_manifest_json` / `verify_update_artifact_file`，SHA-256 + Ed25519 双重校验，兼容 Android 8.0–12）；手动处理最多 5 跳重定向并逐跳校验 HTTPS 白名单，严禁 HTTPS → HTTP 降级。
- 安装前通过 `PackageManager.getPackageArchiveInfo` 校验包名、`versionCode` 递增与签名证书 SHA-256 一致性，再经 `PackageInstaller.Session`（显式 `UpdateInstallReceiver` + `FLAG_MUTABLE`）拉起系统安装器；若尚未授予「安装未知应用」权限（`REQUEST_INSTALL_PACKAGES`），返回应用后自动续装。
- 核心画面、触控、音频与剪贴板仍 100% 在 USB / 私有局域网内直连处理，不上传公网或个人信息。

## 宿主侧契约与逻辑单元测试

```sh
bash apps/android-client/tests/run_java_tests.sh
```

- `run_java_tests.sh` 使用 JDK 17（自动探测 `JAVA_HOME` 或 Android Studio JBR）以 `javac --release 17 -Werror -Xlint:all` 编译并运行 `apps/android-client/tests/` 下全部 24 套纯 Java 测试（含 `ExternalInputMapperTest`、`DrawingTabletLogicTest`、`PressureCurveTest`、`CanvasGestureRecognizerTest`、`ClipboardSyncHelperTest`、`MultiFingerTouchPassthroughTest`、`MobileThemeAndSettingsModelTest`、`AppUpdatePolicyTest`、`AppUpdaterRaceTest`，以及 `Step3aParityTest`、`Step3bUiAndKeyboardTest`、`DisplayTransitionStateTest`、`VibeCodingLogicTest` 等），零 Android SDK/Gradle 依赖（Android 注解/音频类最小 stub 位于 `tests/stubs/`）。
- 原 C++ `ClientEngine` / fd / 重连 / 解码恢复测试已随旧 C++ 引擎退役，其契约由 Rust 测试承接：数位板模式切换与 `TabletTargetInfo`/手写笔/0x1D FIFO 见 `deskmate-mobile-engine/tests/mobile_engine_session_tests.rs`（`drawing_tablet_target_pen_flow_and_text_fifo`）及 `tests/cpp/session_extensions_tests.cpp`，配件 fd `POLLIN` 契约见 `deskmate-mobile-engine/tests/mobile_engine_phase4a_tests.rs`（`fd_io_tests`），媒体 C ABI 见 `deskmate-android-ffi/tests/android_media_tests.rs`。

## 结构

```text
（C++ 目录 app/src/main/cpp 已删除；原生层全部位于 Rust）
rust/crates/deskmate-android-ffi/src/jni_bridge.rs   纯 Rust JNI 实现 NativeBridge 63 个 native 方法、Surface/Window 生命周期与回调
rust/crates/deskmate-android-ffi/src/video_decoder.rs AMediaCodec 低延迟解码 → Surface
rust/crates/deskmate-mobile-engine/src/runtime.rs     MobileSessionRuntime：会话、USB/LAN 抢占、输入/笔/Touch Bar/剪贴板/音频统一驱动
app/src/main/java/.../AccessoryLink.java        USB 授权、授权后读取主机序列号、主动断开与 handle 所有权
app/src/main/java/.../BackgroundAudioKeeper.java 后台保活状态协调器（工作模式运行期间维持 connectedDevice，音频活跃且开关开启时叠加 mediaPlayback + MediaSession，对齐鸿蒙端）
app/src/main/java/.../BackgroundAudioService.java connectedDevice|mediaPlayback 前台服务、按需 MediaSession 媒体通知与 PARTIAL_WAKE_LOCK（零后台录音）
app/src/main/java/.../BackgroundKeepAlivePolicy.java 纯 Java 后台保活策略（区分 USB / Wi-Fi 通知文案与精确 FGS 类型掩码）
app/src/main/java/.../DisplayRecoveryWatchdog.java 纯 Java USB/LAN 显示卡死看门狗（2500ms 单次本地恢复宽限 + 1500ms 近期活动窗）
app/src/main/java/.../DisplayAutoReconnectPolicy.java 纯 Java 自动软重连额度策略（单周期封顶 1 次，需 ≥30 帧且 ≥5000ms 健康渲染重置）
app/src/main/java/.../DeviceLayout.java         平板/手机形态判断、竖屏/自动横屏、键鼠与数位板模式沉浸横屏与安全区视口计算
app/src/main/java/.../UiModels.java             UI 状态、工作模式与主机历史模型、指针/滚动倍率编码与橡皮筋阻尼工具
app/src/main/java/.../MainActivity.java         统一顶栏导航、副屏/键鼠/数位板热切换、主机历史持久化与 5 级退避自动重连
app/src/main/java/.../*Section.java             首页（HomeSection）、分类设置页（SettingsSection）、关于页（AboutSection）、诊断页（DiagnosticsSection）
app/src/main/java/.../DesktopDownloadCard.java  电脑端下载信息卡（未连接首页与设置/关于常驻展示官网与 Releases 地址，支持免权限 ClipboardManager 复制且不跳转外链）
app/src/main/java/.../ClipboardSyncHelper.java  纯 Java UTF-8 字节计数、64 KB 上限校验、FNV-1a 32-bit 哈希与 1500 ms 防回环守卫
app/src/main/java/.../DisplayHudController.java 全屏可拖拽停靠 HUD 浮窗（含「触控板」热切、「性能显示/隐藏性能」快捷开关、「键盘」按钮与无线 Wi-Fi UDP/TCP/丢包/RTT 双行性能遥测胶囊）
app/src/main/java/.../DisplayKeyboardHelper.java 纯 Java 副屏悬浮电脑键盘 OS 布局识别与横竖屏高度钳位辅助
app/src/main/java/.../DisplayKeyboardOverlay.java 副屏底部贴边悬浮电脑键盘浮层（复用 KeyboardPanelView、动态 5/6 行与轻半透明/实色、Esc/Mac/Win/收起顶栏、触控隔离与仅笔兼容）
app/src/main/java/.../PenRoutingLogic.java      纯 Java 手写笔倾角公式、等比/铺满有效区映射、压感曲线集成与单指/多指防误触状态机
app/src/main/java/.../PenInputRouter.java       Android MotionEvent（STYLUS/ERASER）历史批点展开、压感曲线重映射/倾角/旋转路由与数位屏防误触分发
app/src/main/java/.../CanvasGestureRecognizer.java 纯 Java 笔手并行画布手势识别器（双指缩放/平移、双/三指撤销重做、掌压滤波与 10 秒激活门控）
app/src/main/java/.../PressureCurve.java        纯 Java 压感曲线模型（轻柔/线性/偏硬/自定义三次贝塞尔、257 点 LUT 评估与严格 JSON 序列化/容错）
app/src/main/java/.../PressureCurveModal.java   深色 OLED 压感曲线交互式编辑器与旁路本地试笔预览弹窗（支持 P1/P2 拖拽、等宽数值实时读数）
app/src/main/java/.../TabletExpressKeys.java    纯 Java ExpressKeys 多方案数据模型、3 套内置预设（Mac/Win）、键位目录与严格 JSON 序列化/修复
app/src/main/java/.../DrawingTabletView.java    数位板极简深色 OLED 画布、零延迟手写笔准星、等比映射框与左右手可折叠 ExpressKeys 快捷键栏
app/src/main/java/.../ExpressKeysEditorModal.java 全功能 ExpressKeys 方案管理与槽位快捷键可视化编辑弹窗
app/src/main/java/.../KeyboardLayout.java       HID/鼠标/触控板/Touch Bar 协议常量、Mac/Win 14.5u 键位表与分级触觉反馈
app/src/main/java/.../ExternalInputMapper.java  纯 Java 外接物理键盘 KeyCode→HID 映射、Ctrl↔Cmd 互换、5 键鼠标绝对/相对（含 API 26+ `requestPointerCapture`）与滚轮映射状态机
app/src/main/java/.../KeyboardTrackpadView.java 键盘与触控板工作台（Canvas 零 Diff 键盘、掌压抑制多点触控板、顶栏含 Vibe 入口与调校抽屉）
app/src/main/java/.../VibeCodingModel.java    纯 Java Vibe Coding 听写预设、3 套可编辑 8 槽位 AI 方案与 350 ms 防抖自动切换
app/src/main/java/.../VibePttController.java  纯 Java Vibe PTT 四向手势（左滑取消/上滑锁定/右滑自动发送）状态机
app/src/main/java/.../VibeCodingStore.java    Vibe Coding 配置本地持久化（SharedPreferences）
app/src/main/java/.../VibeCodingPanelView.java 手机竖屏单手遥控 / 平板横屏双栏 Vibe 控制台（波形、动作网格、核心控制条、PTT 按钮）
app/src/main/java/.../VibeCodingEditorModal.java Vibe Coding 听写热键与 8 槽位动作可视化编辑弹窗
app/src/main/java/.../TouchBarPanelView.java    跨平台 OLED Touch Bar（实时歌词/频谱/封面流光、5 模式中栏、fn F1-F12 与 Control Strip）
app/src/main/java/.../TouchBarFluidSliderView.java  60fps 粒子流光亮度/音量滑条（棘轮触觉与橡皮筋回弹）
app/src/main/java/.../SettingsCategoryIconView.java  设置分类共享图标视图
app/src/main/java/.../UiIcons.java              Quiet Glyph framework tint / compound drawable 辅助
```

## UI 图标

Android UI 图标取自仓库统一的 [`shared/icons/`](../../shared/icons/) Quiet Glyph
设计源，不使用第三方图标库。`shared/icons/svg/` 是唯一几何来源，Android 端的
`res/drawable/ic_quiet_*.xml` 由脚本转换并需要随代码提交：

```sh
python3 scripts/generate-android-icons.py
python3 scripts/generate-android-icons.py --check
```

SVG 保持 24 × 24 viewBox 与 1.5 描边；生成器按实际显示尺寸补偿视图描边：常规
图标为 18dp（2.0 视图单位），设置分类图标为 22dp（约 1.64 视图单位），使最终
视觉线宽仍为 1.5dp。VectorDrawable 中的路径使用白色，代码通过 framework
`ImageView#setImageTintList` / `Drawable#setTintList` 着色，以适配深浅色、强调色与
禁用态。生成文件不要手改；修改图标几何时只修改共享 SVG 后重新生成。

## 约束

- Java 独占 `ParcelFileDescriptor`；停止顺序是 `requestStop()` → `close()` →
  `stop()`，用 `POLLHUP` 唤醒 worker 线程。
- `ClientEngine::worker_main()` 采用与鸿蒙端一致的**单线程顺序模式**（`write-before-read` +
  单次 `POLLIN` 许可门控）：每轮 `::poll({accessory_fd_, wake_fd_})` 仅在 `POLLIN` 时通过
  `AccessoryIo::note_poll()` 授予 `read_permits_ = 1`，随后执行单次 `pump_session_step()`
  （在 `EndpointCore::pump()` 内先 `flush_outbound()` 写出 `CLIENT_HELLO` / 键鼠输入 / 控制消息，
  再执行至多一次受门控的 `::read()`；若驱动遵守 `O_NONBLOCK` 返回 `EAGAIN` 且本轮无读写进展，
  则仅在 `wake_fd_` 上短让出 2 ms 防空转）。不得在 `worker_main()` 中开启后台异步读线程抢先
  `::read()`：`/dev/usb_accessory` 字符设备未实现 `.poll` handler（`poll()` 恒立即返回假
  `POLLIN`），且华为卓易通容器底层鸿蒙 `f_accessory` 驱动在无数据时忽略 `O_NONBLOCK` 阻塞
  `::read()`，双线程并发读写会互锁随后的 `::write(CLIENT_HELLO)`，导致会话卡死在
  `awaiting_prepare`。
- 视频按协议最多 `255` 片（保留 1 字节分片头兼容）、每片 12 KiB；解码器只在 `Streaming` 且收到首帧 IDR 后工作。`AMediaCodec` 输入缓冲上限设至 `4 MiB`（`kMaxCodecInputSize`），并通过 `ANativeWindow_setFrameRate`（`FIXED_SOURCE`）锁定 LTPO 120 Hz 刷新率。`VideoDecoder` 输入队列上限提升至 32 帧以平滑吸收突发包，队列满时禁止 `pop_front()` 破坏活跃 GOP 参考链，而是置位 `awaiting_keyframe_` 并丢弃后续 P 帧，同时按 2 秒冷却通过 `consume_keyframe_request()` 驱动 `ClientEngine` 在 `Streaming`（非键鼠模式）下按需调用 `DeviceSession::request_idr()` 并唤醒发送（若恢复期仍未收到新 IDR，后续入站 P 帧在 2 秒冷却后继续兜底重试）；`AMediaCodec_dequeueInputBuffer` / `AMediaCodec_queueInputBuffer` 失败或输入缓冲异常时同样置位 `awaiting_keyframe_` 并触发该冷却恢复，避免长 GOP 下画面冻结或花屏。
- `ANativeWindow_fromSurface` 的引用由 `ClientEngine` 在 worker 线程接管；Surface
  重建时先关闭解码器再释放旧窗口，USB 会话保持不断开。
- 触控按整个 `MotionEvent` 快照转发（`NativeBridge.touchFrame`），
  `TouchTracker` 通过快照差分生成 down/move/up，避免逐指转发把其他触点误判为抬起。
- 输出分辨率：在「系统设置 → 输出分辨率」提供 **自适应**（默认跟随屏幕/安全区净像素）、6 档常用预设（`1280×720`、`1920×1080`、`1920×1200`、`2560×1440`、`2560×1600`、`2160×1440`）与 **自定义** 宽高输入（校验范围 `640–3840 × 480–2160`、宽高比 `≤ 3.5:1`、横屏偶数对齐），通过 `NativeBridge.setPreferredResolution()` 同步给 `ClientEngine` 并在重连后生效。
- 画面安全区（对齐鸿蒙版）：在「系统设置 → 画面安全区」支持 **自动避让 / 对称居中 / 全屏铺满** 三档切换；自动读取 `DisplayCutout`（含瀑布屏边缘与竖屏挖孔投影）与 `RoundedCorner`（Android 12+，低版本手机默认回退 28dp），横屏 180° 翻转时通过 `DisplayListener` 自动切换左右避让边，并通过 `NativeBridge.setDisplayMetrics()` 将安全区净像素同步给握手与软重连协商；「全屏铺满」仅清零安全区边距，仍按协商分辨率（`activeResolution`）等比居中显示以避免异比例拉伸。
- 全屏可拖拽 HUD 与诊断遥测：全屏 HUD 支持 1:1 跟手拖拽、橡皮筋越界阻尼、`VelocityTracker` 惯性吸附左右边缘（自动避让右上角遥测胶囊）与 3.5 秒闲置淡出，展开后可一键返回主页、切换横竖屏或热切至键鼠模式；双行遥测胶囊与 15 项诊断页实时展示 **Rx / Rd FPS**、**实时丢帧率（%）**、**码率**、**USB 链路 RTT（ms）**、**硬解耗时（ms）**、**协商分辨率**、**工作模式**、**触控后端**与**本机电量（%）**。
- 统一首页与最近主机记录：顶部导航统一为 4 页（首页 / 设置 / 诊断 / 关于），系统默认连接就绪后**停留在首页**展示活跃主机主卡与工作模式选择卡（扩展副屏 / 镜像主屏 / 键盘与触控板 / 平板专属「数位板」，以及受真机门禁保护的「键鼠共享」），由用户手动选择进入（对齐鸿蒙版）；用户亦可在「设置 → 通用 → 连接后默认进入模式」按需自选 **停留在首页（默认）/ 扩展副屏 / 镜像主屏 / 键盘与触控板 / 数位板 / 恢复上次模式**（由 `DefaultConnectModePolicy` 保证单会话仅触发一次、绝不打断非首页页面且在主机不支持目标模式时降级留守首页并提示，配置与上次模式记录持久化于 `SharedPreferences` 并同步展示于诊断页）；等待连接时折叠展示 3 步连接指引；本地自动去重持久化最近连接主机（含 `dm:v1:<os>:<hash16>` 稳定身份标识），支持长按删除。
- 数位屏直画与数位板模式（对齐鸿蒙版一期 1:1 能力）：
  - 在扩展副屏与镜像主屏画面上通过 `PenInputRouter` 拦截 `TOOL_TYPE_STYLUS` / `TOOL_TYPE_ERASER`（`onTouch` + `onHover`），展开 `MotionEvent` 历史批点并换算 `AXIS_TILT` / `AXIS_ORIENTATION` 为 `tiltX`/`tiltY`（±90°）、经 `PressureCurve` 重映射的压感与笔旋转 `twist`，以最高优先级发送 `PenInputEvent` 并启动活跃期及抬笔后 **450 ms（悬停自动续期）** 手指触控防误触屏蔽、跨抬笔持久化掌压屏蔽、HUD「仅笔防误触」锁定开关与 `kInputFlagCanvasTouch` 画布手势透传；旧版主控端（未置位 `kInputCapStylusPen`）自动回退普通触控通道。
  - 平板端首页支持热切入零视频流 **数位板模式（`WorkMode::DrawingTablet = 4`）**（手机形态隐藏该入口）：呈现 `#07090D` OLED 深色画布、0 ms 零延迟手写笔准星、按 `TabletTargetInfo` 等比居中计算的有效感应边框（支持「等比约束 / 铺满全屏」即时切换），以及左/右手可换侧、可折叠的 ExpressKeys 快捷键栏（含通用绘画 / 笔记批注 / 设计通用 3 套内置预设与完整方案管理、槽位可视化编辑器；复用 HID 键盘/Consumer 通道与软橡皮、笔右键切换）。
  - **自定义压感曲线与旁路实时试笔预览**：数位板模式顶部工具栏「压感」入口与全局「设置 → 输入 → 数位笔与手写笔」均支持弹出深色 OLED 压感曲线编辑器，提供 `轻柔 / 线性（默认）/ 偏硬 / 自定义` 预设、双控制点三次贝塞尔曲线 1:1 拖拽、一键「恢复线性」，以及严格仅本地绘制（绝不向主机发包）的变粗细实时试笔区与等宽数字「原始 → 映射」读数。
  - **笔手并行双指画布手势（含 10 秒笔激活门控）**：数位板支持双指缩放/平移（复用 `TrackpadSurface` 通道）、双指轻点撤销（`⌘Z` / `Ctrl+Z`）与三指轻点重做（`⇧⌘Z` / `Ctrl+Y`），并屏蔽单指误触、大面积掌压与落笔期间的多指干扰；触发撤销/重做时在顶部展示克制的 Quiet Squircle 轻提示胶囊（遵循系统减弱动态效果）；数位屏直画默认仅在用笔后 10 秒内激活撤销/重做拦截（可在设置切换为「始终启用」或在数位板顶栏快捷开关），确保日常纯手指浏览绝不误触。
- 键盘与触控板模式（对齐鸿蒙版）：通过 `NativeBridge.setWorkMode()` 与扩展副屏不断开 USB 热切换，支持平板「键鼠 / 键盘 / 触控 / Vibe」四态与手机「键盘 / 触控 / Vibe」三态布局、顶栏调校抽屉（Mac/Win 键位 + 指针/滚动倍率 + 自定义 Touch Bar 场景入口）、Canvas 自绘键盘（零 View 树 diff、双击锁定修饰键/`fn`）、75 ms 击键掌压抑制与 9 dp 边缘防误触多点触控板，以及独立隔离渲染的深色 OLED 跨平台 Touch Bar（45 ms 状态轮询、后台封面解码与流光配色、30 fps 12 频段频谱、最多 12 套自定义场景与 4–8 槽位可视化编辑器、按电脑前台应用 `350 ms` 防抖自动切换/手动钉选、60 fps 粒子流光滑条与 5%/25% 棘轮触觉反馈）。
- **Vibe Coding 布局（「键盘与触控板 → Vibe」标签页，非第六模式，对齐鸿蒙版）**：低延迟按住说话无线麦克风 + AI Agent 指令控制台（零端侧 ASR）。**平板横屏**保持双栏工作台，右栏中部内置常驻触控板（支持单指移光标、轻点左键、轻点拖动、双指滚动/右键与底部物理左键按压/拖拽及右键；与键盘与触控板、扩展/镜像屏触控板模式统一跟随全局三/四指手势设置，默认开启，支持三/四指轻扫、三指拖移及**三指轻点中键**，直触与数位板模式保留各自手势语义）+ 右侧窄单指快速滚轮条，方便在阅读 AI 回复与切换输入框焦点间无缝操作；**手机竖屏**（`SCREEN_ORIENTATION_SENSOR_PORTRAIT`；切回 `键盘` / `触控` 恢复横屏）采用常驻分屏：顶部实时 RMS 波形与状态条 + 单行横向 8 键动作胶囊（一键展开 4×2 网格并在点击动作后自动收起），中部常驻触控板（含底部物理左右键）+ 右侧窄单指快速滚轮条，底部核心遥控条（`Esc`、`⌃C`、`↑`、`↓`、`↵`）与 PTT 语音垫常驻。支持 **长按说话**（`0 ms` 解除静音 + `40 ms` 前置触发 + `200 ms` 尾音保持，松手提交不回车）、**左滑取消**（可选附带 `Esc`）、**上滑锁定免提**（`取消 / 完成上屏 / 完成并发送 ↵`）、**右滑自动发送 `↵`**（默认 `350 ms`，可调范围 `150–1000 ms`）；防误触联动仅在手指按住 PTT 说话（`holding`）期间暂锁触控板、多指手势与滚轮，上滑锁定免提口述（`locked`）期间保持触控板与滚轮可用；内置 6 套听写热键预设（**豆包输入法 / Typeless / VoiceInk / macOS 听写 / Windows `Win+H` / Claude `/voice` / 自定义**，自定义支持 `Fn`、`右 Option/Alt`、`右 Ctrl`、`右 Cmd/Win` 与 `F13–F20`）和 3 套可编辑 8 槽位方案（`CLI Agent`、`IDE Agent`、`通用终端`），支持 HID 组合键与 `0x1D TextInput` UTF-8 Prompt 宏、前台应用 `350 ms` 防抖自动切换/手动锁定及可视化弹窗编辑。仅在进入 `Vibe` 且开启手机麦时按需申请 `RECORD_AUDIO` 并发送 `MicControlCommand::Start` + `Mute` 热待机（离开 / 退后台 / 断连发 `Stop`）；主机未就绪虚拟麦驱动（`kMicControlFlagDriverUnavailable`）或关闭手机麦时自动降级为纯热键遥控模式。
- Mac 停止串流服务时，扩展副屏、镜像主屏、键盘与触控板和数位板模式都会返回首页。
- 后台保活（对齐鸿蒙版）：在 `AndroidManifest.xml` 声明 `FOREGROUND_SERVICE_CONNECTED_DEVICE`、`FOREGROUND_SERVICE_MEDIA_PLAYBACK`、`WAKE_LOCK` 与 `connectedDevice|mediaPlayback` 类型 `BackgroundAudioService`（零新增权限、零 `microphone` 后台类型、零后台录音）。已连接且处于工作模式（扩展副屏、镜像主屏、键盘与触控板、数位板等）期间自动维持 `connectedDevice` 前台服务保活；仅在 `audioActive && audioOutputEnabled` 时动态叠加 `mediaPlayback` 与 `MediaSession`，停播或关闭音频开关立即回落并释放 `MediaSession`；通知按当前传输通道（USB / Wi-Fi）如实展示；断连、返回首页、`onDestroy` 或 `onTaskRemoved` 立即停服撤通知；Android 12+ 后台启动受限时于返回前台自动补启。
- 人性化故障归因与零权限诊断摘要（`ConnectionDiagnostics`）：首页状态卡与诊断页对齐鸿蒙版，将授权超时（≥ 8 s）、等待桌面端（≥ 6 s）、端口占用、`hello_timeout` 与电脑休眠恢复归因为清晰中文指引，并在诊断页提供零权限 **「复制诊断摘要」**（`ClipboardManager` + Toast）按钮。
- 纯 USB 零权限跨端文本剪贴板同步（对齐鸿蒙版，不新增 `AndroidManifest.xml` 权限）：
  - **电脑 → 平板/手机（自动）**：纯 Rust 会话引擎收到 `ClipboardSync (0x18)` 重组文本后经 `deskmate-android-ffi/src/jni_bridge.rs` 以原始 UTF-8 `byte[]` 回调 `MainActivity`（规避 JNI Modified UTF-8 对 4 字节 Emoji 的截断风险）；在「设置 → 音频与协同 → 跨端剪贴板 → 接收电脑剪贴板（纯 USB）」开启时（默认开启），自动写入 `ClipboardManager` 并在全页面展示 1.5 秒轻提示（全屏模式复用悬浮胶囊提示防止遮挡），同时记录 `1500 ms` 防回环窗口。
  - **平板/手机 → 电脑（显式点击）**：主机协商确认 `kInputCapClipboardSync (0x0080)` 后，首页活跃主机主卡与全屏 HUD 展开条分别提供「发送剪贴板到电脑」与「剪贴板」按钮；前台点击时读取 `ClipboardManager` 纯文本，经 `ClipboardSyncHelper` 校验 **64 KB（65,536 字节 UTF-8）** 上限与防回环窗口后以原始 UTF-8 `byte[]` 经 JNI 发送（旧版电脑端自动隐藏不报错）。

## 已知边界

- USB 配件插拔会刷新首页候选列表，即使当前正在使用局域网。手动重新连接 USB 会关闭并重新打开配件，以便恢复卡在握手阶段的会话。
- **USB 自动唤起开关、10-bit / HDR10、Display P3 与纯 USB 麦克风**：`USB_ACCESSORY_ATTACHED` 拆分至独立 `<activity-alias>`，设置页支持「USB 连接时自动唤起应用」开关避免纯充电/传文件被打断；「设置 → 显示与画质」支持 **色彩模式（自动 / 标准 sRGB / 广色域 P3）** 与 **10-bit / HDR（关闭 8-bit / 10-bit SDR / 真 HDR）**（通过 `MediaCodecList` 探测 `HEVCProfileMain10` 硬解与 `Display.HdrCapabilities`、驱动 `COLOR_MODE_HDR` Surface 渲染，不支持自动无感回退 8-bit）；按需申请 `RECORD_AUDIO` 权限通过 `AudioRecord` 请求通信采集模式（`VOICE_COMMUNICATION` 并尝试挂载 `AcousticEchoCanceler`/`NoiseSuppressor`，实际 AEC/NS 效果取决于设备与系统，仅两者均生效时上报 `bit1`）上行 48 kHz 单声道 PCM，切至真正后台时显式停止采集并清空待发队列，首页与全屏 HUD 展示「麦克风收音中」指示与本地静音。
- 已在 Android 真机上跑通 USB-C AOA 授权、分辨率协商、MediaCodec 硬解画面输出与多点触控。
- 离线脚本已用 NDK r27c 实际编译、签名并校验（`aapt2 dump badging`、`apksigner verify`、`zipalign -c -P 16`、`ELF max-page-size=16384`）；Gradle 路径需本机配置 AGP 依赖后执行。
- 多点触控按触点快照透传（最多 10 个触点）；手写笔与数位板一期、二期自定义压感曲线与笔手并行双指画布手势均已与鸿蒙端完全对齐并在纯 Java 单测中验证通过，仍需物理 Android 压感笔（如 S Pen / USI / M-Pencil）真机手绘手感验收。
