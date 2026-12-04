# DeskMate UI 设计与动效参考规范

DeskMate 的界面覆盖 macOS SwiftUI、Windows Direct2D、HarmonyOS ArkTS 与 Android 原生视图。为了在四端保持一致的质量基线，所有 UI 设计、实现和评审都应参考仓库 [`skills/`](../skills/) 目录中的设计技能。

这些技能是从 [emilkowalski/skills](https://github.com/emilkowalski/skills) vendored 的工作流，不是可选的灵感清单。技能提供的是判断交互、动效与组件质量的方法；当技能建议与 DeskMate 的视觉语言、平台约束或现有架构冲突时，以项目现状为准，并记录取舍原因。

## 适用范围

- 新增或重构页面、窗口、菜单、设置页、HUD、空状态、错误状态与引导流程。
- 新增或调整动画、转场、拖拽、滑动、触觉反馈与按压反馈。
- 选择第三方 UI、动画或手势组件。
- 进行 UI 走查、动效审查、原型探索或最差数据测试。

不需要为了使用技能而强行引入不兼容依赖。技能中的 Web 示例可作为交互原则参考，但不得把 Web-only API 或库直接搬进 SwiftUI、Direct2D、ArkTS 或 Android 原生代码。

## 开始前

1. 先阅读 [`skills/ask-emil/SKILL.md`](../skills/ask-emil/SKILL.md)，按任务选择合适的一个或一组技能。
2. 至少查阅 [`skills/emil-design-eng/SKILL.md`](../skills/emil-design-eng/SKILL.md) 中与当前任务相关的部分，作为设计质量基线。
3. 根据下表阅读任务对应的专项技能，再开始设计或编码。
4. 完成后按需使用审查类技能复查；在 PR 描述或任务总结中说明参考了哪些技能，以及因平台边界未采用的建议。

## 技能选择

| 任务 | 优先参考 |
| --- | --- |
| 不确定该用哪个技能，或需要从设计到落地的流程 | [`ask-emil`](../skills/ask-emil/SKILL.md) |
| UI 视觉、组件细节、交互状态与通用设计判断 | [`emil-design-eng`](../skills/emil-design-eng/SKILL.md) |
| 从零设计动画，决定是否动画、属性、曲线、时长与退出方式 | [`animate`](../skills/animate/SKILL.md) |
| 为元素组设计先后顺序、重叠与整体节奏 | [`choreograph`](../skills/choreograph/SKILL.md) |
| 实现拖拽、滑动、底部面板与可中断手势 | [`gestures`](../skills/gestures/SKILL.md) |
| 动画掉帧、卡顿、主线程繁忙或合成层选择 | [`animation-performance`](../skills/animation-performance/SKILL.md) |
| 审查单个动画或动效改动 | [`review-animations`](../skills/review-animations/SKILL.md) |
| 审计整个项目的动效并产出改进计划 | [`improve-animations`](../skills/improve-animations/SKILL.md) |
| 寻找“这里是否应该动画”，并排除不该加的动效 | [`find-animation-opportunities`](../skills/find-animation-opportunities/SKILL.md) |
| 移除不必要、过度或高频干扰的动画 | [`remove-animations`](../skills/remove-animations/SKILL.md) |
| 描述或命名某种动效效果 | [`animation-vocabulary`](../skills/animation-vocabulary/SKILL.md) |
| Apple 风格的空间感、材质、弹簧、排版与减弱动态效果 | [`apple-design`](../skills/apple-design/SKILL.md) |
| 在选择组件库前做技术选型，避免手写复杂基础组件 | [`pick-ui-library`](../skills/pick-ui-library/SKILL.md) |
| 同时生成多个明显不同的 UI 方案并现场切换比较 | [`prototype`](../skills/prototype/SKILL.md) |
| 用超长文本、空数据、极限数值与非拉丁字符压测 UI | [`break-ui`](../skills/break-ui/SKILL.md) |
| 把本轮设计修正沉淀为 `DESIGN.md`、项目技能或 lint 规则 | [`learn-taste`](../skills/learn-taste/SKILL.md) |
| 编写或审查 macOS Host 的 SwiftUI / Swift 代码 | [`write-swift`](../skills/write-swift/SKILL.md) |
| Web 界面在手机上的原生感、100vh、点击高亮与安全区 | [`mobile-native`](../skills/mobile-native/SKILL.md) |
| React Native / Expo 动画、手势、屏幕转场与触觉反馈 | [`animate-expo`](../skills/animate-expo/SKILL.md) |
| 使用或排查 Sonner toast | [`ask-sonner`](../skills/ask-sonner/SKILL.md) |

后三项仅在任务实际涉及对应技术栈时使用；当前原生客户端任务不应为了套用技能而引入 Expo、React Native 或 Sonner。

## 项目约束

- **保持 Quiet Squircle 与类 Oink 中性克制视觉语言**：四端采用统一的三层中性冷调浅/深色表面色阶、高对比主色（`#2E7BFF` / `#3D82FF`，浅深模式主按钮文字统一纯白）、同心圆角体系（`10 / 14 / 18 / 20`）、无描边胶囊与提示条、凹槽轨道 + 凸起滑块分段控件以及单色半透明全屏 HUD，避免过度装饰与花哨语义色干扰。
- **平台原生优先**：遵循 macOS、Windows、HarmonyOS 与 Android 各自的导航、窗口、焦点、触控与无障碍规范。
- **动效必须有理由**：避免给高频操作、键盘快捷键和纯装饰元素添加无意义动画；动画不得阻塞交互。
- **支持减弱动态效果**：系统开启减少动态效果时，提供无动画或低动态替代。
- **先复用再新增**：优先使用现有组件、颜色与间距；确需新增复杂组件时，先参考 `pick-ui-library`，并确认平台兼容性与维护成本。
- **覆盖边界状态**：至少检查空、加载、错误、禁用、超长文本、窄屏、浅色/深色与极端数值状态；必要时使用 `break-ui`。

## 完成检查

- 参考的技能是否已在实现或评审中实际使用，而非只阅读标题。
- 关键交互是否覆盖鼠标、键盘、触控与手柄等当前平台支持的输入方式。
- 动效是否可中断、退出自然，并尊重减弱动态效果设置。
- 浅色/深色、空状态、错误状态与最差数据是否可读且不溢出。
- 受影响的平台是否已完成编译或基本运行验证；UI 改动是否附带必要的截图或录屏证据。

## 图标

四端 UI 图标统一从 [`shared/icons/`](../shared/icons/) 取用，设计与语义映射见 [`shared/icons/README.md`](../shared/icons/README.md)，预览见 [`shared/icons/preview.html`](../shared/icons/preview.html)。

- 默认使用 outlined、单色、`currentColor`；24px 画布、20px live area、1.5px 圆头描边。
- 选中态用父级按钮的底色/描边表达，不维护第二套 filled 图标。
- **禁止用 emoji 或 Unicode 符号充当 UI 图标**：`☀` `🔊` `🔇` `✂` `⏮` `⏸` `▶` `⏭` `♪` 等会按系统彩色 emoji 字形渲染，`▲ ▼ ◀ ▶` 等 Unicode 几何形状同样无法与 Quiet Glyph 的描边与视觉重量对齐（其中 `▶`/`◀` 在部分系统还会回落为彩色 emoji），必须改为 `StudioGlyph` / 对应平台图标组件。键盘键帽上的 `⌘` `⌥` `⇧` `⌃` `⌫` `⊞` 与快捷键提示（`⇧⌘P`）属于文字图例，不受此限制。
- 应用图标、菜单栏/托盘图标、系统品牌符号与原生菜单勾选保留各平台原生实现，不纳入通用图标替换。
- 华为官方图标库在取得明确的 macOS / Windows / Android 跨平台书面许可前，不作为非 HarmonyOS 端的正式资产；不得把“免费下载”直接理解为跨平台商用授权。
- 新增或修改图标时，必须同步更新 `shared/icons/manifest.json`、预览页与本文档的语义边界。

## 更新技能

技能来源、上游 commit 与许可证见 [`skills/README.md`](../skills/README.md)。更新时优先整体同步上游 `skills/` 目录，再更新来源 commit；不要在 vendored 技能中静默修改与上游不一致的内容。
