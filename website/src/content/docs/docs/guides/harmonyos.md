---
title: HarmonyOS NEXT 客户端指南
description: HarmonyOS NEXT 客户端系统要求、USB 配件授权、DevEco Studio 签名编译与界面说明。
---

HarmonyOS NEXT 客户端以 USB Accessory（AOA）接收 macOS / Windows 主机发来的视频分片，硬解到 `XComponent` Surface 显示，并把触控事件回传给主机。

- **Bundle**：`com.supremacy.deskmate`
- **应用名称**：桌伴副屏（华为应用市场上架名称）
- **目标设备**：`tablet`、`phone`；平板实测 MatePad Pro `MRDI-W00`（OpenHarmony 7.0.0.111 / API 26）
- **SDK**：`compatibleSdkVersion 6.1.1(24)` / `targetSdkVersion 26.0.0`

## 安装方式

### 方式一：华为应用市场直接安装（推荐）

`v1.16.0` 已上架 **华为应用市场**（`v1.17.0` 正在审核中）：在鸿蒙平板或手机上打开 **华为应用市场**，搜索 **「桌伴副屏」** 直接安装即可；如需提前体验 `v1.17.0` 数位板功能，可通过下方方式二重签未签名 HAP 或方式三从源码运行。

- 支持 **平板与手机**（`tablet` + `phone`），应用名称 `桌伴副屏`，包名 `com.supremacy.deskmate`
- **无需重签、无需安装 DevEco Studio**，也无需开启 USB 调试
- 支持 USB 有线直连与私有局域网连接。画面、触控、音频及剪贴板数据在已连接设备之间直接传输，无需云端中转。

### 方式二：重签 Release 提供的未签名 HAP

HarmonyOS NEXT **不支持直接安装未签名 `.hap`**。Release 提供的 `DeskMate-v*-harmonyos-unsigned.hap` 目的是省去安装 DevEco Studio 与编译 C++ 原生代码的步骤：

```sh
HDC=/Applications/DevEco-Studio.app/Contents/sdk/default/openharmony/toolchains/hdc
$HDC install entry-default-signed.hap
```

重签需要你自己的华为调试证书（绑定设备 UDID），可用 `hap-sign-tool` 或常用鸿蒙重签工具。

### 方式三：DevEco Studio 直接运行

1. 用 DevEco Studio 打开 `apps/harmonyos-client`。
2. 用 USB 数据线连接鸿蒙平板或手机（确保设备已开启开发者模式 / USB 调试）。
3. 配置个人调试签名：**File → Project Structure → Signing Configs**。
4. 点击 **Run (`entry`)**，把 DeskMate 安装到你想作为副屏使用的每台设备上。

:::caution[不要提交签名配置]
仓库内的 `build-profile.json5` 保持 `"signingConfigs": []`，**签名材料与口令不入库**。装真机时请在 DevEco Studio 里用自己的签名配置构建，或用本地临时配置签名后再安装。
:::

## 命令行构建

```sh
cd apps/harmonyos-client

export DEVECO_SDK_HOME=/Applications/DevEco-Studio.app/Contents/sdk
export JAVA_HOME=/Applications/DevEco-Studio.app/Contents/jbr/Contents/Home
export PATH="$JAVA_HOME/bin:$PATH"

/Applications/DevEco-Studio.app/Contents/tools/hvigor/bin/hvigorw \
  assembleHap --mode module -p product=default -p buildMode=debug --no-daemon
```

产物：`entry/build/default/outputs/default/entry-default-unsigned.hap`。

## 连接与授权

1. 从设备桌面打开「桌伴副屏」。
2. 打开电脑端主机应用并接上 USB 数据线。
3. 在系统提示中点 **允许 USB 配件**。
4. 设备以原生解码器成功输出到 Surface 作为进入全屏的触发信号。

如果切换到 AOA 模式时应用退到后台，请从设备桌面重新打开；开发调试时如需自动拉回前台，可使用辅助脚本（需在 HDC 模式下启动）：

```sh
cd ../macos-host
make device-foreground HDC=$HDC BUNDLE=com.supremacy.deskmate
```

:::note[AOA 后 hdc 会断开]
设备进入 USB AOA 后有线 `hdc` 会断开（`hdc list targets` 返回 `[Empty]`），这是正常现象。此时无法通过 `hdc` 读取设备端诊断快照。
:::

## 权限

`module.json5` 中声明以下 5 项普通权限，**无受限 ACL 权限**：

| 权限 | 用途 |
| --- | --- |
| `ohos.permission.INTERNET` | 私有局域网（含 IP-over-USB / USB 共享网络）配对与直连传输 |
| `ohos.permission.GET_NETWORK_INFO` | 检测局域网与 USB 共享网络接口状态以辅助发现和直连 |
| `ohos.permission.VIBRATE` | 键鼠模式按键轻振反馈（可在设置中关闭） |
| `ohos.permission.KEEP_BACKGROUND_RUNNING` | 多设备连接与电脑音频路由下行期间的后台保活（`multiDeviceConnection` 与 `audioPlayback` 后台模式） |
| `ohos.permission.MICROPHONE` | 仅在用户主动开启「虚拟麦克风」时动态申请，仅限前台与锁屏活跃期收音（`when: "inuse"`，**不新增 `audioRecording` 后台模式**），切至后台显式停止采集 |

支持 USB 有线直连与私有局域网连接。画面、触控、音频及剪贴板数据在已连接设备之间直接传输，无需云端中转。

## 首页信息架构（方案 A）

- **统一顶部导航**：首页、系统设置、连接诊断与关于页共享同一套顶部导航规范。首页左侧展示品牌与本机设备名称胶囊，右侧收拢「添加网络主机（预留）」「连接诊断」与「系统设置」入口。
- **主机主卡**：基于桌面端 AOA 透传的 `serialNumber`（`dm:v1:<os>:<hash16>`）与主机名精准识别不同电脑，展示当前 USB 主机名称 / 系统标签、实时规格性能摘要（编码格式、分辨率、FPS、码率、音频就绪）与「断开连接 / 重新连接 / 重试连接」操作。
- **工作模式卡片**：数据驱动的 `WorkModeItem` 列表，平板端排布为 2×2 网格，提供 **扩展副屏 / 镜像主屏 / 键盘与触控板 / 数位板** 四种工作模式（手机端自动隐藏纯数位板入口，保留前三种模式及屏幕直画）。主机未回报 `kInputCapMirrorDisplay` 或 `kInputCapStylusPen` 时对应卡片置灰并标注「需更新主机」。
- **未连接 / 授权态**：紧凑动态状态胶囊 + 默认收起的「连接指引」折叠面板；下方按电脑唯一标识持久化展示「最近连接过的电脑」离线卡片。
- **多形态适配**：平板横屏采用多列网格（统一 `1040vp` 宽度对齐），手机竖屏采用可回弹 `Scroll` 单列自适应排布，并全局响应系统「减弱动态效果」。

## 显示、分辨率与性能浮窗

- **输出分辨率**（设置 → 输出分辨率）：**自适应**（默认跟随屏幕 / 安全区净像素）、6 档常用预设（`1280×720`、`1920×1080`、`1920×1200`、`2560×1440`、`2560×1600`、`2160×1440`）与 **自定义** 宽高输入。校验范围 `640–3840 × 480–2160`、宽高比 `≤ 3.5:1`、横屏偶数对齐。
- **画面安全区**：**自动避让 / 对称居中 / 全屏铺满** 三档。「全屏铺满」仅清零安全区边距，仍按协商分辨率等比居中显示以避免异比例拉伸。
- **方向**：副屏模式支持 **横屏（默认）/ 竖屏 / 自动旋转** 三档（自动旋转带 600 ms 防抖）；键盘与触控板模式保持横屏自适应；接入前手机锁定竖屏。全屏 HUD 提供一键横竖屏翻转（翻转后按真实宽高重新上报并触发 `PeerReconnect` 同链路软重连）。
- **画质模式、最高码率、10-bit / HDR 与色彩模式**（设置）：**画质模式**（标准 / 文字清晰）、**最高码率**（自动，或 15 / 25 / 45 / 60 / 80 Mbps 档位）通过 `SetStreamQuality`（`0x0D`）热更新；**色彩模式**（自动 / 标准 sRGB / 广色域 P3）与 **10-bit / HDR**（关闭 8-bit / 10-bit SDR / 真 HDR）通过 `SetColorProfile`（`0x1A`）轻量重配（探测 `OH_AVCapability` Main10 硬解并驱动 `OH_COLORSPACE_BT2020_PQ_LIMIT` HDR Surface 渲染，不支持时自动无感回退 8-bit）。**实时生效、无需重连**；`normalizeMaxBitrateMbps()` 把码率上限钳制到 `5–120 Mbps`（`0` 表示自动）。
- **性能浮窗与诊断**：全屏右上角双行悬浮胶囊与诊断页实时展示 **Rx / Rd FPS**（接收 / 渲染帧率）、**实时丢帧率（%）**、**码率**、**USB 链路往返延迟（RTT，ms）**、**硬件解码耗时（ms）**、**协商分辨率** 与 **本机电量（%）**；诊断页另行列出 **工作模式**、**画质与码率** 与 **主机能力**（输入能力位十六进制值 + 镜像 / 画质是否支持）。

## 键盘与触控板 + Touch Bar

- 依据 `StreamPrepare` 回报的 `hostOs` 自动切换 macOS（`Cmd / Option`）与 Windows（`Ctrl / Win / Alt`）5 行笔电键盘 + 顶部快捷功能键；手机端进入自动横屏。
- 顶栏提供「键鼠 / 键盘 / 触控」三态布局切换与统一「调校」抽屉（Mac / Win 键位切换、指针 / 滚动倍率）。
- 键盘区与多点触控板区相互独立上报事件，支持跨区和弦操作（如 `Cmd+点击`）；内置修饰键锁定、75 ms 击键掌压抑制、9 vp 边缘死区与可选按键轻振反馈。
- 顶部独立全宽深色 OLED **Touch Bar**：实时歌词（逐句 + 下句预览、可选逐字扫光）、12 频段频谱、最多 12 套自定义场景与 4–8 槽位可视化编辑器（内置 4 套预设，支持按主机自动适配的组合快捷键 / 系统动作 / ≤256B 短文本 / 修饰键锁定，并按电脑前台应用 `350 ms` 防抖自动切换或手动钉选）、`fn` 瞬切 `F1–F12`、粒子流光亮度 / 音量滑条。

## 数位屏直画与纯数位板模式

- 透明承接层通过 `PenInputRouter.ets` 精准筛选 `M-Pencil`（`SourceTool.Pen` / `SourceTool.RUBBER`），且全屏 `DisplayHudOverlay` 已移除外层 `zIndex` 遮挡以确保扩展屏与镜像屏下的手指触控及手写笔直画完整透传，自动旁路走压感 / 倾角 / 悬停 / 橡皮擦注入，启用 **450 ms 悬停续期抬笔防误触**、持久化掌压屏蔽、HUD「仅笔防误触」及 `kInputFlagCanvasTouch` 双指画布手势透传。
- 平板端点击首页「数位板」进入 `DrawingTabletView`：切入后销毁虚拟扩展屏并暂停视频推流（保持 8 ms 保活），提供 OLED 深色感应画布、等比居中 / 铺满全屏映射与 0 延迟双环跟手光标。
- 侧边可折叠 **ExpressKeys** 快捷键栏（`TabletExpressKeys.ets` / `ExpressKeysEditorModal.ets`）：内置 3 套预设方案、支持最多 12 套方案与全方案重命名、1–10 槽位、4 种动作与分组可视化选键编辑器，偏好持久化到本地 `PersistentStorage`。详见 [数位屏与数位板](/desk-mate/docs/features/drawing-tablet/)。

## 结构

```text
entry/src/main/ets/deskmate/AccessoryLink.ets   ArkTS 侧 USB 授权、handle 所有权与主动断开/重连控制
entry/src/main/ets/deskmate/DeviceLayout.ets    平板/手机形态判断、安全区视口与异比例等比适配计算
entry/src/main/ets/deskmate/Motion.ets          共享弹簧动效、动量投射、边缘橡皮筋阻力与减弱动态效果适配
entry/src/main/ets/deskmate/UiModels.ets        UI 状态、工作模式目录、最近主机持久化模型与设置分类
entry/src/main/ets/deskmate/KeyboardLayout.ets  USB HID Usage ID 定义与 macOS / Windows 笔电键盘映射表
entry/src/main/ets/pages/Index.ets              主页面状态容器、轻量顶栏、方向切换与常驻 XComponent Surface
entry/src/main/ets/components/                  首页、键鼠界面、分类设置页、诊断页、关于页与全屏浮窗组件
entry/src/main/ets/components/StudioGlyph.ets   共享 Quiet Glyph 图标组件
entry/src/main/cpp/device_engine.cpp            会话、调度、输入采集、首选输出分辨率协商
entry/src/main/cpp/video_decoder.cpp            OH_VideoDecoder → Surface
entry/src/main/cpp/fd_byte_io.hpp               以 POLLIN 为许可的字节 I/O
```

界面图标使用 `shared/icons/svg` 中的 Quiet Glyph 单色描边源；`StudioGlyphData.ets` 由 `python3 scripts/generate-harmonyos-glyphs.py` 生成并提交。

## 已知限制

- 扩展 / 镜像画面下手指触控侧重单指鼠标等价输入与双指滚动；手写笔（`M-Pencil`）自动透传压感、倾角、悬停与橡皮擦；独立多指妙控板手势、键盘与快捷功能键请通过「键盘与触控板」模式使用。
- 退出 Host 不会把设备送回 HDC 模式，恢复方式是拔插 USB。
- 设置中的帧率来自设备解码输出计数，不是协商刷新率，也不是系统合成器的实测呈现帧率。

## 发布到华为应用市场

发布流程、AGC 填写项、素材规格、隐私政策与自测说明模板见仓库 [docs/harmonyos-appgallery-release.md](https://github.com/SupremacySakura/desk-mate/blob/main/docs/harmonyos-appgallery-release.md)。
