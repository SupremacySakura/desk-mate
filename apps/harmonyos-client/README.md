# 桌伴副屏（DeskMate HarmonyOS 客户端）

产品端设备应用（华为应用市场上架名称：**桌伴副屏**）：以 USB Accessory（AOA）接收 Mac / Windows 主机发来的视频分片，解码到
`XComponent` Surface 显示，并把触控事件回传给 Host。

- Bundle：`com.supremacy.deskmate`
- 目标设备：`tablet`、`phone`（首发支持平板与手机；平板实测 MatePad Pro `MRDI-W00`，OpenHarmony 7.0.0.111 / API 26）

## 构建

需要 DevEco Studio 的 SDK、hvigor 与自带 JBR。命令行方式：

```sh
cd apps/harmonyos-client

export DEVECO_SDK_HOME=/Applications/DevEco-Studio.app/Contents/sdk
export JAVA_HOME=/Applications/DevEco-Studio.app/Contents/jbr/Contents/Home
export PATH="$JAVA_HOME/bin:$PATH"

/Applications/DevEco-Studio.app/Contents/tools/hvigor/bin/hvigorw \
  assembleHap --mode module -p product=default -p buildMode=debug --no-daemon
```

产物：`entry/build/default/outputs/default/entry-default-unsigned.hap`。

仓库内的 `build-profile.json5` 保持 `"signingConfigs": []`，**签名材料与口令不入库**。
装真机时请在 DevEco Studio 里用自己的签名配置构建，或用本地临时配置签名后再安装。

## 安装与运行

```sh
HDC=/Applications/DevEco-Studio.app/Contents/sdk/default/openharmony/toolchains/hdc

$HDC install entry/build/default/outputs/default/entry-default-signed.hap
```

从平板桌面打开「桌伴副屏」，再打开电脑端主机应用并接上 USB 数据线。在系统提示中允许 USB 配件连接。
如果切换到 AOA 模式时平板应用退到后台，请从平板桌面重新打开。当前版本尚未真机验收无终端流程。
如果重新打开仍无法恢复轮询，可使用既有的开发辅助脚本；需要在平板仍处于 HDC 模式时启动：

```sh
cd ../macos-host
make device-foreground HDC=$HDC BUNDLE=com.supremacy.deskmate
```

平板以原生解码器成功输出到 Surface 作为进入全屏的触发信号。全屏左上角可展开工具栏并返回首页；
也可使用系统返回。同一次连接中主动退出全屏后，可点「返回画面」。设置中的帧率来自平板解码输出计数，
不是协商刷新率，也不是系统合成器的实测呈现帧率。

## 结构

```text
entry/src/main/ets/deskmate/AccessoryLink.ets   ArkTS 侧 USB 授权、handle 所有权
entry/src/main/ets/deskmate/DeviceLayout.ets    平板/手机形态判断、安全区视口与异比例等比适配计算
entry/src/main/ets/deskmate/UiModels.ets        UI 状态、预设选项与设置分类模型
entry/src/main/ets/pages/Index.ets              主页面状态容器、生命周期与常驻 XComponent Surface
entry/src/main/ets/components/                  首页、分类设置页、诊断页、关于页、全屏浮窗与连接示意图组件
entry/src/main/ets/components/StudioGlyph.ets    共享 Quiet Glyph 图标组件（Stack + Path，vp2px 坐标缩放与 ResourceColor 着色）
entry/src/main/cpp/device_engine.cpp            会话、调度、输入采集、首选输出分辨率协商
entry/src/main/cpp/video_decoder.cpp            OH_VideoDecoder → Surface
entry/src/main/cpp/fd_byte_io.hpp               以 POLLIN 为许可的字节 I/O
```

界面图标使用 [`shared/icons/svg`](../../shared/icons/svg) 中的 Quiet Glyph 单色描边源，不在 HarmonyOS 端维护第二套几何。
`StudioGlyphData.ets` 由仓库根目录的 `python3 scripts/generate-harmonyos-glyphs.py` 生成并提交；修改共享 SVG 后需重新生成，
可用 `python3 scripts/generate-harmonyos-glyphs.py --check` 检查生成文件是否过期。

## 显示、分辨率与性能浮窗

- **输出分辨率**：在「系统设置 → 输出分辨率」提供 **自适应**（默认跟随屏幕/安全区净像素）、6 档常用预设（`1280×720`、`1920×1080`、`1920×1200`、`2560×1440`、`2560×1600`、`2160×1440`）与 **自定义** 宽高输入（校验范围 `640–3840 × 480–2160`、宽高比 `≤ 3.5:1`、横屏偶数对齐），通过 N-API `setPreferredResolution()` 下发给 `DeviceEngine` 并在重连后生效。
- **画面安全区**：提供 **自动避让 / 对称居中 / 全屏铺满** 三档切换；在「全屏铺满」下仅清零安全区边距，仍按实际协商分辨率（`activeResolution`）等比居中显示以避免异比例拉伸。
- **全屏性能浮窗与诊断遥测**：全屏右上角双行悬浮胶囊与诊断页实时展示 **Rx / Rd FPS**（接收/渲染帧率）、**实时丢帧率（%）**、**码率**、**USB 链路往返延迟（RTT，ms）**、**硬件解码耗时（ms）**、**协商分辨率**与**本机电量（%）**。其中 `video_decoder.cpp` 按帧 PTS 统计 `OH_VideoDecoder` 输入至输出的 EMA 平均解码耗时，`device_engine.cpp` 每秒调用 `DeviceSession::request_clock_sync()` 探测链路 RTT 并在快照 JSON 中导出 `decodeAvgMs` / `linkRttMs`，ArkTS 侧通过 `@kit.BasicServicesKit` 的 `batteryInfo` 每 15 秒轮询设备电量。

## 已知限制

- 只处理单指鼠标等价输入与双指滚动；键盘与压感未接入。
- 退出 Host 不会把平板送回 HDC 模式，恢复方式是拔插 USB。
- 帧率偏低（实测约 9 fps）尚未优化，不构成性能结论。

## 发布到华为应用市场

发布流程、AGC 填写项、素材规格、隐私政策与自测说明模板见
[docs/harmonyos-appgallery-release.md](../../docs/harmonyos-appgallery-release.md)。
