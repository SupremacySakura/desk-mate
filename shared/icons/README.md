# Quiet Glyph

DeskMate 四端统一 UI 图标集。目标不是“画一套华为图标”，而是先建立一套**不依赖外部授权、跨平台几何一致**的自有图标源；如果未来拿到华为官方跨平台书面许可，再把有明确同义项的图标替换为官方资产。

## 为什么自绘

- 华为 HarmonyOS 图标库未明确允许 macOS / Windows / Android 使用，通用开发者协议还要求使用华为内容取得事先书面许可。
- 四端现有图标分别来自 SF Symbols、Direct2D 路径、ArkTS Canvas 和 Android 自定义 View，语义相近但几何不一致。
- Apple 的图标体系强调光学一致、克制和平台原生感，而不是把同一套像素硬贴到所有平台。Quiet Glyph 延续这一原则，同时保持 DeskMate 的 Quiet Squircle 视觉语言。

## 文件

- `svg/*.svg`：唯一设计源。24 × 24 画布，`currentColor`，1.5px 圆头描边。
- `manifest.json`：语义名、中文标签、分类、RTL 镜像与使用备注。
- `preview.html`：可切换 16/20/24/32 与浅/深色的预览页。
- `preview.png` / `preview-dark.png`：静态预览快照，便于评审与交付。

## 设计规则

- **画布**：24 × 24；主体落在 20 × 20 live area 内，四周至少 2px 留白。
- **描边**：1.5px；圆头端点、圆角连接。不要在同一套图标里混用 1.25 / 1.5 / 1.75。
- **圆角**：大容器 2.5px，小部件 1.5–2px；用连续圆角的感觉，不用尖角。
- **视觉重量**：圆形、方形和三角形按视觉重量微调，不强制几何等宽；优先保证 16px 下的辨识度。
- **颜色**：只使用 `currentColor`。默认 `inkSecondary`，激活 `accent`，禁用 40% 透明度；图标本身不写死颜色。
- **风格**：只做 outlined 单色。选中态用父级按钮的底色/描边表达，不额外做一套 filled 图标。
- **细节**：不添加阴影、渐变、双色、文字、滤镜或第二套描边。

## 尺寸与状态

- 桌面端实际使用 12–18px 的紧凑画框：`drag` 为 12px，设备菜单与 `close` 为 13–14px，常规操作 15–16px，设置分类与侧栏入口为 17–18px。12px 只允许用于带完整组框与拖拽命中的辅助抓手。
- 移动端实际使用 18–22vp/dp：返回、展开、主按钮与 HUD 主操作统一为 18vp/dp，设置分类图标为 22vp/dp。按平台密度渲染时须做光学描边补偿，不能机械沿用 1.5 视图单位。
- `touch` 与 `link` 细节较密，低于 18px 时只作行内辅助，并优先配合文字标签。
- 24px 及以上仅用于空状态、引导页或大按钮，不用于常规工具栏。
- 按压反馈放在父级按钮：`scale(0.97)`，100–160ms `ease-out`；图标本身不做 hover 动画。
- `refresh` 只有在真实加载时才旋转；开启“减弱动态效果”时改为静态进度或短淡入。
- 图标与文字标签/tooltip 一起出现；不要只靠图形表达“删除”“断开”“USB”等高风险动作。

## 可访问性

- 主要按钮的点击区域至少 44 × 44（移动端）；全屏 HUD 工具条可压缩到 34–38vp，但必须留出与相邻控件不重叠的命中区。桌面端紧凑行尽量达到 32 × 32，最低不应小于 24 × 24。不要只按图标视觉尺寸做命中区。
- 图标与背景的对比度至少 3:1；禁用态也要保持可辨识。
- 图标本身使用 `aria-hidden="true"`，由父级按钮提供 `aria-label` 或可见文字。
- RTL 镜像：`back`、`chevron-right`。`chevron-down/up`、`more`、`drag` 不镜像。Android 生成资源已设置 `autoMirrored`；当前 macOS / Windows / HarmonyOS 界面仅提供简体中文 LTR，接入 RTL 语言时必须补上布局方向翻转。

## 语义边界

| 图标 | 用于 | 不要用于 |
| --- | --- | --- |
| `display` | 通用显示器、屏幕布局 | 多屏切换、投屏 |
| `touch` | 触控/点按输入 | 手势密码、指纹识别 |
| `audio` / `audio-off` | 声音输出、静音 | 麦克风、录音 |
| `audio-low` | 音量三态的中间档（单道声波） | 麦克风、录音 |
| `brightness` | 屏幕亮度调节 | 屏幕色温、夜览、护眼模式 |
| `music` | 音频内容占位（无封面时的回退） | 音量、音频输出 |
| `permissions` | 权限、锁定 | 加密、密码 |
| `update` | 检查更新、下载安装 | 云同步 |
| `diagnostics` | 诊断、健康波形 | 心电图医疗语义 |
| `performance` | 性能设置、帧率 | 跑分、基准测试 |
| `reconnect` | 重新连接 | 普通刷新 |
| `link` | 抽象连接/链路 | USB、蓝牙、Wi-Fi |
| `usb` | USB / Type-C 有线链路 | 网络、无线连接 |
| `power` | 退出、关机、明确的启停开关 | 暂停、休眠 |
| `screenshot` | 截取当前画面 | 屏幕录制、视频采集 |
| `play` / `pause` | 媒体播放、媒体暂停 | 启动服务、开始串流、退出关机 |
| `skip-back` / `skip-forward` | 切换上一首 / 下一首 | 撤销、返回、进入、展开 |
| `arrow-up` / `arrow-down` / `arrow-left` / `arrow-right` | 键盘方向键键帽 | 展开/收起（chevron）、返回（back）、进入（chevron-right） |

## 与现有四端的映射

| Quiet Glyph | macOS | Windows | HarmonyOS | Android |
| --- | --- | --- | --- | --- |
| `settings` | 设置入口、设置页「通用」 | 设置入口、设置页「通用」 | — | — |
| `display` | 设置页「显示与布局」 | 设置页「显示」 | 设置分类「显示」 | 设置分类「显示」 |
| `touch` | 本机设备行、设置页「触控输入」 | 本机设备行、设置页「触控输入」 | — | — |
| `audio` / `audio-off` | 设备行、菜单栏弹层、设置页「音频」 | 设备行、设置页「音频」 | — | — |
| `audio-low` | — | — | Touch Bar 静音键（未静音态） | — |
| `brightness` | — | — | Touch Bar 亮度键与亮度滑条标签 | — |
| `screenshot` | — | — | Touch Bar 截屏键 | — |
| `music` | — | — | Touch Bar 无封面时的专辑占位 | — |
| `play` / `pause` | — | — | Touch Bar 媒体播停键 | — |
| `skip-back` / `skip-forward` | — | — | Touch Bar 上一首 / 下一首 | — |
| `permissions` | 设置页「权限」 | 设置页「环境与驱动」（系统访问隐喻） | — | — |
| `update` | 设置页「软件更新」 | 设置页「软件更新」 | — | — |
| `diagnostics` | 设置页「诊断」 | 设置页「诊断」 | — | — |
| `video` | 本机设备行 | 本机设备行 | 设置分类「视频」 | 设置分类「视频」 |
| `performance` | — | — | 设置分类「性能与调试」 | 设置分类「性能与调试」 |
| `info` | — | — | 设置分类「关于」 | 未知分类回退 |
| `back` | 设置返回 | 设置返回 | 页面返回、HUD 返回 | 页面返回、HUD 返回 |
| `chevron-down` / `chevron-up` / `chevron-right` | — | 下拉与弹层；展开/收起 | HUD 展开/收起、主按钮进入 | HUD 展开/收起、设置折叠、主按钮进入 |
| `arrow-up` / `arrow-down` / `arrow-left` / `arrow-right` | — | — | 键盘方向键键帽 | — |
| `close` / `more` | 菜单栏弹层关闭、设备 `⋯` | 清除、弹层关闭、设备 `⋯` | — | — |
| `refresh` / `reconnect` | 侧栏刷新、离线重连 | 侧栏与拓扑刷新、离线重连 | — | — |
| `power` | 侧栏串流服务启停 | 侧栏串流服务启停 | — | — |
| `copy` / `edit` / `trash` | 设备菜单 | — | — | — |
| `drag` | 多屏整组拖动抓手 | — | — | — |
| `check` / `warning` | 设备菜单勾选、概览警告 | 音频多选勾选 | — | — |

`—` 表示该图标已生成并交付，但当前界面没有合适的独立入口，因此没有为了“用满图标”而新增控件。Windows「环境与驱动」沿用锁形 `permissions` 作为系统访问隐喻，不表示应用权限；若未来出现独立设置项，应再评估更准确的语义。

## 四端接入状态

- **macOS**：`apps/macos-host/Sources/StudioGlyph.swift` 以 template `NSImage` 加载 SVG 并交给 SwiftUI 着色；`apps/macos-host/Makefile` 在打包时把全部 SVG 复制到 `DeskMate.app/Contents/Resources/icons/`。运行时不读取仓库根目录。
- **Windows**：SVG 在开发机上预生成为 `apps/windows-host/src/studio_ui_glyph_data.{hpp,cpp}`，由 `studio_ui_glyph.cpp` 使用 Direct2D `ID2D1PathGeometry` 缓存绘制。生成的 C++ 数据必须提交，因为远程 Windows 构建包不包含 `shared/`。
- **HarmonyOS**：SVG 预生成为 `apps/harmonyos-client/entry/src/main/ets/components/StudioGlyphData.ets`，由 `StudioGlyph.ets` 使用 `Stack + Path` 并通过 `UIContext.vp2px` 将 24×24 路径坐标按目标 `vp` 尺寸等比换算为物理 `px` 渲染，配合 `ResourceColor` 着色。`circle` / `rect` / `line` 等基础图元在生成时展开为 path。
- **Android**：SVG 预生成为 `apps/android-client/app/src/main/res/drawable/ic_quiet_*.xml`，由 `UiIcons.java` 使用 framework tint（`ColorStateList`）着色；`SettingsCategoryIconView` 是普通 `ImageView`，不引入第三方图标依赖。
- **保留原生资产**：应用图标（`.icns` / `.ico` / launcher PNG）、macOS 菜单栏 `NSImage`、Windows 托盘 `HICON`、系统/品牌 glyph、原生菜单勾选与分辨率分隔符 `×` 不纳入 Quiet Glyph。

## 修改与验证

修改 `svg/` 或 `manifest.json` 后：

```sh
python3 scripts/generate-windows-glyphs.py
python3 scripts/generate-harmonyos-glyphs.py
python3 scripts/generate-android-icons.py

# 只读一致性检查
python3 scripts/generate-windows-glyphs.py --check
python3 scripts/generate-harmonyos-glyphs.py --check
python3 scripts/generate-android-icons.py --check

git diff --check
```

随后按影响范围运行对应端验证：

```sh
make -C apps/macos-host test
bash apps/android-client/package_apk.sh
# HarmonyOS：在 DevEco Studio 或 hvigorw 中 assembleHap
bash scripts/build-windows-remote.sh --verify
```

修改几何后还应重新检查 `preview.html`，并更新 `preview.png` / `preview-dark.png` 两张静态快照。生成文件不要手改；`apps/*` 中出现差异时先重新生成，再排查是否是 SVG 解析或平台渲染问题。

## 预览

直接打开 `shared/icons/preview.html`。如果浏览器限制本地文件读取，可在仓库根目录运行：

```bash
python3 -m http.server 8000
```

然后访问 `http://localhost:8000/shared/icons/preview.html`。

修改 SVG 后请重新检查预览页，并更新 `preview.png` / `preview-dark.png` 两张静态快照。

## 许可

Quiet Glyph 的几何为 DeskMate 项目自绘，不包含华为官方图标路径。若后续引入第三方图标，必须在 `manifest.json` 中记录来源、许可证与 SHA-256。
