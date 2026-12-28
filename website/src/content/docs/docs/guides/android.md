---
title: Android 客户端指南
description: Android 客户端 APK 安装、USB 配件授权、离线打包脚本与界面说明。
---

Android 客户端用 Java 管理 UI 与配件授权，通过 `UsbManager.openAccessory()` 接入 AOA。Rust JNI 驱动共享 `MobileSessionRuntime`，`AMediaCodec` 直接解码到 `SurfaceView`，`AAudio` 播放主机系统音频。

- **最低系统**：Android 8.0+（`minSdk 26`，`compileSdk 35` / `targetSdk 35`）
- **ABI**：默认只打 `arm64-v8a`（真机）与 `x86_64`（模拟器）

## 安装 APK

Release 的 `DeskMate-v*-android.apk` **下载即装**：内置 `arm64-v8a` 真机与 `x86_64` 架构，无需配置 Android Studio，也无需开启 USB 调试。

1. 把 APK 下载到 Android 平板或手机并安装。
2. 用 USB-C 数据线连接电脑，在系统弹窗中 **允许 USB 配件**。
3. 接入成功后客户端 **停留在首页**，由你显式选择工作模式（扩展副屏 / 镜像主屏 / 键盘与触控板 / 平板端数位板），不会自动跳进副屏画面。

:::note[正式签名与迁移说明]
自 `v2.3.0` 起 Release APK 启用固定正式签名，并支持应用内 Ed25519 签名自动更新（**自动检查默认关闭**，开启后按用户设置访问 GitHub Releases 或自选 HTTPS 镜像）。首次从 `v2.2.0` 或更早版本（旧调试签名）升级时，请先卸载旧版再安装新版。本地源码构建的调试密钥保存在 `app/build/debug.keystore`。
:::

## 权限

`AndroidManifest.xml` 中声明的权限如下（无位置、通讯录、相册等无关权限）：

| 权限 | 用途 |
| --- | --- |
| `INTERNET` / `ACCESS_NETWORK_STATE` / `ACCESS_WIFI_STATE` / `CHANGE_WIFI_MULTICAST_STATE` | 私有局域网（含 IP-over-USB / 私网）发现与配对直连，以及按用户设置访问 GitHub Releases 或自选镜像检查/拉取签名更新包 |
| `CAMERA` | 仅在用户主动点击扫码配对时按需申请，用于本地离线识别配对二维码 |
| `REQUEST_INSTALL_PACKAGES` | 仅在应用内执行更新安装时按需引导授权 |
| `FOREGROUND_SERVICE` / `FOREGROUND_SERVICE_CONNECTED_DEVICE` / `FOREGROUND_SERVICE_MEDIA_PLAYBACK` | 音频路由与连接会话期间的前台服务 |
| `POST_NOTIFICATIONS` | Android 13+ 首次开启音频路由时按需申请通知权限 |
| `WAKE_LOCK` | 音频路由期间维持后台 / 熄屏播放（`PARTIAL_WAKE_LOCK`） |
| `RECORD_AUDIO` | 仅在用户主动开启「平板 / 手机虚拟麦克风」时按需动态申请，仅限前台活跃会话收音（进入真正后台显式停止并清空队列） |
| `VIBRATE` | 键鼠模式按键振动反馈 |

支持 USB 有线直连与私有局域网连接。画面、触控、音频及剪贴板数据在已连接设备之间直接传输，无需云端中转。Android 应用内更新按用户设置访问 GitHub Releases 或自选镜像。

`BackgroundAudioService` 仅在电脑音频路由处于活跃推流期间（含副屏与键鼠模式）启动前台服务、`MediaSession` 媒体通知与唤醒锁；音频空闲 3 秒或断开连接时自动停止服务并释放唤醒锁。

## 构建

### Gradle

要求：Android Studio（AGP 8.7 / Gradle 8.9）、Android SDK 35、NDK 27+、CMake 3.22.1。

```sh
cd apps/android-client
./gradlew :app:assembleDebug
```

`local.properties` 指向本机 SDK；签名配置按 Android Studio 默认调试签名。首次需在 Android Studio 中生成 Gradle wrapper，或执行 `gradle wrapper --gradle-version 8.9`。

### 离线打包（无需 Gradle / Maven）

没有 Gradle 或网络时，用 SDK build-tools + NDK 直接产出可安装的签名 APK：

```sh
ANDROID_HOME=~/Library/Android/sdk NDK=~/Library/Android/sdk/ndk/27.2.12479018 \
  bash apps/android-client/package_apk.sh
# -> apps/android-client/app/build/outputs/apk/debug/app-debug.apk
```

脚本依次执行 Rust 交叉编译（NDK clang 作为 linker）→ `aapt2 compile/link` → `javac` → `d8` → `zipalign -P 16` → `apksigner`。可用 `ABIS="arm64-v8a"` 只打单一 ABI。

脚本同时支持 macOS 与 Linux 宿主（PR 门禁 `.github/workflows/ci.yml` 的 `android-apk` 任务在 `ubuntu-latest` 上运行）：NDK 预编译工具链目录按 `uname -s` 自动选择 `darwin-x86_64` / `linux-x86_64`，其他宿主会直接报错退出；SDK 位置优先取 `ANDROID_SDK_ROOT`，其次 `ANDROID_HOME`；JDK 优先取 `JAVA_HOME`，其次 macOS 上 Android Studio 自带的 JBR，最后回退到 PATH 上可用的 `javac`。

## 宿主侧逻辑测试

```sh
bash apps/android-client/tests/run_java_tests.sh
```

该脚本使用 JDK 17 运行全部纯 Java `*Test.java`。配件 fd、会话、媒体与恢复契约由 Rust workspace 测试承接，可通过根目录 `make test` 验证。

## 首页与设置

- **统一顶栏导航**：4 页（首页 / 设置 / 诊断 / 关于）。
- **首页**：连接就绪后展示活跃主机主卡与工作模式选择卡（平板提供扩展副屏 / 镜像主屏 / 键盘与触控板 / 数位板四模式，手机隐藏纯数位板卡片），不自动跳转全屏副屏；等待连接时折叠展示 3 步连接指引；本地自动去重持久化最近连接主机（含 `dm:v1:<os>:<hash16>` 稳定身份标识），支持长按删除。
- **输出分辨率、10-bit / HDR、色彩模式与 USB 自启动**：分辨率提供自适应、6 档预设与自定义宽高；「设置 → 显示与画质」支持 **色彩模式（自动 / 标准 sRGB / 广色域 P3）** 与 **10-bit / HDR（关闭 8-bit / 10-bit SDR / 真 HDR）**（通过 `MediaCodecList` 探测 `HEVCProfileMain10` 硬解并驱动 `COLOR_MODE_HDR` Surface 渲染，不支持自动无感回退 8-bit）；`USB_ACCESSORY_ATTACHED` 拆分至独立 `<activity-alias>`，设置页支持关闭「USB 连接时自动唤起应用」避免纯充电或传文件被打断。
- **画面安全区**：自动避让 / 对称居中 / 全屏铺满三档；自动读取 `DisplayCutout`（含瀑布屏边缘与竖屏挖孔投影）与 `RoundedCorner`（Android 12+，低版本手机默认回退 28dp），横屏 180° 翻转时通过 `DisplayListener` 自动切换左右避让边。
- **全屏 HUD 与诊断**：HUD 支持 1:1 跟手拖拽、橡皮筋越界阻尼、`VelocityTracker` 惯性吸附左右边缘与 3.5 秒闲置淡出，展开后可一键返回主页、切换横竖屏或热切至键鼠模式；双行遥测胶囊与 15 项诊断页实时展示 **Rx / Rd FPS**、**实时丢帧率（%）**、**码率**、**USB 链路 RTT（ms）**、**硬解耗时（ms）**、**协商分辨率**、**工作模式**、**触控后端** 与 **本机电量（%）**。

## 键盘与触控板 + Touch Bar（对齐鸿蒙版）

- 通过 `NativeBridge.setWorkMode()` 与扩展副屏 **不断开 USB** 热切换。
- 平板「键鼠 / 键盘 / 触控」三态、手机「键盘 / 触控」二态布局；顶栏调校抽屉（Mac / Win 键位 + 指针 / 滚动倍率）。
- Canvas 自绘键盘（零 View 树 diff、双击锁定修饰键 / `fn`）、75 ms 击键掌压抑制与 9 dp 边缘防误触多点触控板。
- 独立隔离渲染的深色 OLED 跨平台 **Touch Bar**：45 ms 状态轮询、后台封面解码与流光配色、30 fps 12 频段频谱、最多 12 套自定义场景与 4–8 槽位可视化编辑器（按前台应用 `350 ms` 防抖自动切换 / 手动钉选，支持组合键 / 系统动作 / ≤256B 短文本 / 修饰键锁定）、60 fps 粒子流光滑条与 5% / 25% 棘轮触觉反馈。

## 数位屏直画与纯数位板模式（对齐鸿蒙版）

- 通过 `MotionEvent` 历史批量采样精准筛选 `TOOL_TYPE_STYLUS` / `TOOL_TYPE_ERASER` 压感、悬停、`AXIS_TILT` + `AXIS_ORIENTATION` 倾角与实体笔侧键；接入后在扩展 / 镜像画面直接绘制并启用 **450 ms 悬停续期抬笔防误触**、持久化掌压屏蔽、HUD「仅笔防误触」及 `kInputFlagCanvasTouch` 画布手势透传。
- 平板端提供「数位板」模式与 OLED 深色画布（等比居中 / 铺满全屏映射、0 延迟双环光标），内置与鸿蒙版对齐的 **ExpressKeys 快捷键栏**（3 套内置预设、最多 12 套方案、1–10 槽位与分组选键编辑器）及 8 ms 轻量 USB 保活。详见 [数位屏与数位板](/desk-mate/docs/features/drawing-tablet/)。

## 约束与已知边界

- Java 独占 `ParcelFileDescriptor`；停止顺序是 `requestStop()` → `close()` → `stop()`，用 `POLLHUP` 唤醒阻塞读。
- 视频按协议最多 64 片、每片 12 KiB；解码器只在 `Streaming` 且收到首帧 IDR 后工作。
- `ANativeWindow_fromSurface` 的引用由 `ClientEngine` 在 worker 线程接管；Surface 重建时先关闭解码器再释放旧窗口，USB 会话保持不断开。
- 触控按整个 `MotionEvent` 快照转发（`NativeBridge.touchFrame`），`TouchTracker` 通过快照差分生成 down / move / up，避免逐指转发把其他触点误判为抬起。
- 多点触控按触点快照透传，最多 10 个触点；手写笔（`TOOL_TYPE_STYLUS` / `ERASER`）通过独立 32 字节 `PenInputEvent` 透传压感、倾角与侧键。
- 已在 Android 真机上跑通 USB-C AOA 授权、分辨率协商、MediaCodec 硬解画面输出与多点触控；离线脚本已用 NDK r27c 实际编译、签名并校验（`aapt2 dump badging`、`apksigner verify`、`zipalign -c -P 16`、`ELF max-page-size=16384`）。

## UI 图标

Android UI 图标取自仓库统一的 `shared/icons/` Quiet Glyph 设计源，不使用第三方图标库。`res/drawable/ic_quiet_*.xml` 由脚本转换并随代码提交：

```sh
python3 scripts/generate-android-icons.py
python3 scripts/generate-android-icons.py --check
```

SVG 保持 24 × 24 viewBox 与 1.5 描边；生成器按实际显示尺寸补偿视图描边（常规图标 18dp / 2.0 视图单位，设置分类图标 22dp / 约 1.64 视图单位），使最终视觉线宽仍为 1.5dp。
