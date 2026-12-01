# DeskMate Android Client

Android 副屏客户端：通过 `UsbManager.openAccessory()` 接入 AOA，NDK 侧复用
`core/` 的 `DeviceSession`，MediaCodec 直接解码到 `SurfaceView`，并把
`MotionEvent` 多点触控归一化为 28 字节 Basic Input。

## 构建

要求：

- Android Studio（AGP 8.7 / Gradle 8.9）
- Android SDK 35
- NDK 27+、CMake 3.22.1（SDK Manager 安装）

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
```

脚本依次执行 `aapt2 compile/link` → `javac` → `d8` → NDK clang++ → `zip`
→ `zipalign -P 16` → `apksigner`。可用 `ABIS="arm64-v8a"` 只打单一 ABI。

注意：`core/lifecycle.cpp` 使用 `__int128`，32 位 ARM 无法编译，因此默认
只打 `arm64-v8a` 与 `x86_64`（真机用前者，模拟器用后者）。

调试密钥保存在 `app/build/debug.keystore` 并跨构建复用；删除它会导致新包
无法覆盖安装已安装的旧版本，需先卸载。

## 宿主侧契约测试

```sh
bash apps/common/tests/run_android_io_test.sh
```

其中 `run_android_io_test.sh` 用宿主编译器验证配件 fd 语义：`POLLIN` 门控、
非阻塞部分写返回精确前缀、取消唤醒。NDK 编译仍需在装有 NDK 的机器上执行。

## 结构

```text
app/src/main/cpp/accessory_io.cpp          fd 借用 + POLLIN 门控 + 无锁原子计数
app/src/main/cpp/client_engine.cpp         DeviceSession、输入队列、Surface 生命周期
app/src/main/cpp/video_decoder.cpp         AMediaCodec 双线程低延迟解码 → Surface
app/src/main/java/.../AccessoryLink.java   USB 权限与 handle 所有权
app/src/main/java/.../DeviceLayout.java    平板/手机形态判断、竖屏/自动横屏、挖孔/R 角安全区视口与异比例等比适配计算
app/src/main/java/.../UiModels.java        UI 状态、调色板与设置分类模型
app/src/main/java/.../MainActivity.java    活动生命周期、导航框架、SurfaceView 与 MotionEvent
app/src/main/java/.../*Section.java        首页（HomeSection）、分类设置页（SettingsSection）、诊断页（DiagnosticsSection）
app/src/main/java/.../DisplayHudController.java  全屏双行性能浮窗与工具栏控制器
app/src/main/java/.../SettingsCategoryIconView.java  设置分类共享图标视图
app/src/main/java/.../UiIcons.java         Quiet Glyph framework tint / compound drawable 辅助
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
  `stop()`，用 `POLLHUP` 唤醒阻塞读。
- 视频按协议最多 64 片、每片 12 KiB；解码器只在 `Streaming` 且收到首帧 IDR 后工作。
- `ANativeWindow_fromSurface` 的引用由 `ClientEngine` 在 worker 线程接管；Surface
  重建时先关闭解码器再释放旧窗口，USB 会话保持不断开。
- 触控按整个 `MotionEvent` 快照转发（`NativeBridge.touchFrame`），
  `TouchTracker` 通过快照差分生成 down/move/up，避免逐指转发把其他触点误判为抬起。
- 输出分辨率：在「系统设置 → 输出分辨率」提供 **自适应**（默认跟随屏幕/安全区净像素）、6 档常用预设（`1280×720`、`1920×1080`、`1920×1200`、`2560×1440`、`2560×1600`、`2160×1440`）与 **自定义** 宽高输入（校验范围 `640–3840 × 480–2160`、宽高比 `≤ 3.5:1`、横屏偶数对齐），通过 `NativeBridge.setPreferredResolution()` 同步给 `ClientEngine` 并在重连后生效。
- 画面安全区（对齐鸿蒙版）：在「系统设置 → 画面安全区」支持 **自动避让 / 对称居中 / 全屏铺满** 三档切换；自动读取 `DisplayCutout`（含瀑布屏边缘与竖屏挖孔投影）与 `RoundedCorner`（Android 12+，低版本手机默认回退 28dp），横屏 180° 翻转时通过 `DisplayListener` 自动切换左右避让边，并通过 `NativeBridge.setDisplayMetrics()` 将安全区净像素同步给握手与软重连协商；「全屏铺满」仅清零安全区边距，仍按协商分辨率（`activeResolution`）等比居中显示以避免异比例拉伸。
- 全屏性能浮窗与诊断遥测：全屏双行悬浮胶囊与诊断页实时展示 **Rx / Rd FPS**（接收/渲染帧率）、**实时丢帧率（%）**、**码率**、**USB 链路往返延迟（RTT，ms）**、**硬件解码耗时（ms）**、**协商分辨率**与**本机电量（%）**。`video_decoder.cpp` 按 `presentationTimeUs` 统计 `AMediaCodec` 输入至输出的 EMA 平均解码耗时，`client_engine.cpp` 每秒调用 `DeviceSession::request_clock_sync()` 探测链路 RTT 并经 JNI 快照导出 `decodeAvgMs` / `linkRttMs`，Java 侧通过 `BatteryManager.BATTERY_PROPERTY_CAPACITY` 每 15 秒轮询设备电量。

## 已知边界

- 已在 Android 真机上跑通 USB-C AOA 授权、分辨率协商、MediaCodec 硬解画面输出与多点触控。
- 离线脚本已用 NDK r27c 实际编译、签名并校验（`aapt2 dump badging`、`apksigner verify`、`zipalign -c -P 16`、`ELF max-page-size=16384`）；Gradle 路径需本机配置 AGP 依赖后执行。
- 触控未实现压感与手写笔协议；多点触控按触点快照透传，最多 10 个触点。
