# HarmonyOS 应用市场发布指南（桌伴副屏）

> 适用范围：`apps/harmonyos-client`（HarmonyOS NEXT / API 26）
> 核对日期：2026-12-26
> 华为政策与 AGC 页面会更新，提交前请以页面提示为准。

## 1. 先看结论

当前工程已完成正式上架包改造，可打出 Release `.app` 包，且 `targetSdkVersion` 为 `26.0.0`，满足 AGC 自动签名条件。发布参数已确认如下：

- **上架名称**：`桌伴副屏`（原 `DeskMate` 存在应用市场重名/商标授权问题，已于 2026-12-01 统一更名为中文名 `桌伴副屏`）
- **正式包名**：`com.supremacy.deskmate`（已从探针包名 `com.deskmate.gate3` 替换，并同步脚本与文档；`probes/gate3` 保持原包名不变）
- **首发设备**：`tablet` + `phone`（平板与手机）
- **版本号**：当前工程为 `versionName: "2.3.0"` / `versionCode: 1025000`（每次提审需确保 `versionCode` 高于 AGC 已传历史构建）
- **合规与隐私**：已接入华为 AGC 标准化隐私声明托管服务，移除应用内自建首次启动隐私弹窗（防止双层弹窗）；设置页保留「关于与隐私」本地隐私声明页；当前版本在 `module.json5` 中声明 5 项权限（`INTERNET`、`GET_NETWORK_INFO`、`VIBRATE`、`KEEP_BACKGROUND_RUNNING`、`MICROPHONE`），仅用于 USB / 私有局域网直连、触控反馈、后台保活及用户主动开启的麦克风采集，不访问公网服务、无需云端中转；提审时请勿盲选「单机 APP」，需按 AGC 当前对局域网联网权限的口径确认备案要求
- **商店图标与演示视频**：已生成 `dist/harmonyos/store/app_icon_1024.png`（1024×1024 无透明底 PNG），并已备好 `dist/pad.mp4`（平板）与 `dist/phone.mp4`（手机）使用演示视频
- **待在 AGC 侧手动补齐**：真实手机与平板商店截图、自测 `.docx`（附 Host 下载链接）、AGC 版权承诺函与提审填写

## 2. 发布前 3 个已定决策

### 2.1 上架名称（已定：`桌伴副屏`）

- 上架名称定为 **`桌伴副屏`**（原 `DeskMate` 因与在架应用重名且无商标授权证明被审核退回，已改用中文名称）。
- AGC 应用名称限 15 个中文字符或 30 个英文字符，不能堆砌“扩展屏/投屏/副屏”等无关关键词。
- 已同步修改以下位置保持安装包名称、应用内容与商店介绍一致：
  - `apps/harmonyos-client/AppScope/resources/base/element/string.json`（`app_name`）
  - `apps/harmonyos-client/entry/src/main/resources/base/element/string.json`（`app_label`、`module_desc`、`entry_desc`）
  - `apps/harmonyos-client/AppScope/app.json5`（`vendor`）
  - `apps/harmonyos-client/entry/src/main/ets/deskmate/PrivacyContent.ets`、`HomeView.ets` 及 `Index.ets` 应用内标题与文案

### 2.2 正式包名（已定：`com.supremacy.deskmate`）

- 已替换为：**`com.supremacy.deskmate`**（`apps/harmonyos-client/AppScope/app.json5:3`）。
- 包名创建 AGC 应用后不可修改，只影响安装/升级/签名，不影响用户看到的应用名称。
- 已同步修改位置：
  - `apps/harmonyos-client/AppScope/app.json5`
  - `apps/harmonyos-client/README.md`
  - `apps/macos-host/tools/device-foreground.sh`
  - `apps/macos-host/README.md`
- `probes/gate3` 保持 `com.deskmate.gate3` 不变，与正式包彻底隔离。

### 2.3 首发支持设备（已定：`tablet` + `phone`）

- `entry/src/main/module.json5:7-10` 声明 `tablet` 和 `phone`，本次首发同时支持平板与手机。
- 审核材料中已备好平板演示视频 `dist/pad.mp4`（2800×1840，约 79 秒，31 MB）与手机演示视频 `dist/phone.mp4`（890×1920，约 46 秒，13 MB），请在 AGC 上同时准备手机与平板两套真机截图。

## 3. 代码与打包改动清单

### 3.1 修改正式包名（已完成）

已更新 `apps/harmonyos-client/AppScope/app.json5` 为 `com.supremacy.deskmate`，并同步辅助脚本与文档。若设备上装有旧探针/测试包，安装新包前无需卸载旧 `gate3` 探针，两者已解耦。

### 3.2 增加「关于与隐私」入口（已完成）

已在 `apps/harmonyos-client/entry/src/main/ets/deskmate/PrivacyContent.ets` 与 `AboutView.ets` 中落地设置页「关于与隐私」页面，包含：

- 应用名称（`桌伴副屏`）、版本号与包名（通过 `bundleManager.getBundleInfoForSelfSync` 动态读取，带兜底值）
- 本地隐私政策完整 7 条条款（不依赖联网即可查看）
- 开发者名称与联系邮箱（请确认 `PrivacyContent.ets` 中的 `DEVELOPER_NAME` / `CONTACT_EMAIL` 与华为开发者账号一致）
- 一句话承诺：画面、触控与音频仅在设备与您自己的电脑之间经 USB 或私有局域网（含 Tailscale 私网地址）点对点实时传输，不经过云端、不上传公网、不存储

### 3.3 首次启动隐私声明（采用平台标准化隐私声明托管）

当前应用已接入华为 AGC **标准化隐私声明托管服务**（由系统在应用首次打开时统一弹出隐私声明）。为避免与平台弹窗重复弹出双层隐私弹窗，已移除应用内自建的 `PrivacyConsentGate` 首次启动弹窗，启动后直接进入主页并在后台等待 USB 配件连接（实际访问 USB 配件仍需用户点击系统 USB 配件授权弹窗允许）。

### 3.4 准备 1024×1024 商店图标（已完成）

已扩展 `scripts/generate-app-icons.py` 支持 `--only-harmony-store --harmony-store-icon`，并生成无圆角、无透明通道（RGB PNG）的 1024×1024 商店图标：

```text
dist/harmonyos/store/app_icon_1024.png
```

### 3.5 打 Release `.app` 包与正式签名（已完成）

AGC 上传的是**已签名 Release `.app`**，不是 `.hap`，也不是未签名包。实测直接上传未签名 `.app` 会报错 **AGC 错误码 `991`（非法软件包）**；另外 DevEco Studio 的「Automatically generate signature（自动签名）」生成的只是**调试证书**，不能用于应用市场上架。

正式发布签名流程：

1. **生成密钥与 CSR（仓库外部目录）**：在 DevEco Studio 执行 `Build → Generate Key and CSR`，将 `.p12` 与 `.csr` 存放在仓库外（如 `~/deskmate-signing/`）。
2. **在 AGC 申请发布证书与发布 Profile**：
   - 在「证书管理」上传 `.csr`，类型选**发布证书**，下载 `.cer`。
   - 在「Profile 管理」为 `com.supremacy.deskmate` 申请**发布**类型 Profile，勾选上述发布证书，下载 `.p7b`。
3. **配置签名并绑定 Product（关键坑点）**：
   - 仅在 `apps/harmonyos-client/build-profile.json5` 的 `app.signingConfigs` 中写入证书材料**不够**，还必须在 `app.products[0]`（`"name": "default"`）中显式绑定 `"signingConfig": "default"`；否则 `hvigor` 会报 `WARN: No signingConfig found for product default` 并仍输出 `-unsigned.app`。
   - `storePassword` / `keyPassword` **不能直接填明文**：hvigor 只接受 DevEco Studio 用签名材料目录 `material/` 派生密钥加密后的密文（报错 `The length of the storePassword or keyPassword field in the signature configuration is less than 32`）。命令行打包请改用下方「命令行正式签名」流程。

#### 命令行正式签名（绕开 hvigor 口令密文限制）

`build-profile.json5` 保持 `"signingConfigs": []`，先产出未签名包，再用官方 `hap-sign-tool` 逐层签名：

```sh
cd apps/harmonyos-client
APP_OUT="$(pwd)/build/outputs/default"

export DEVECO_SDK_HOME=/Applications/DevEco-Studio.app/Contents/sdk
export JAVA_HOME=/Applications/DevEco-Studio.app/Contents/jbr/Contents/Home
export PATH="$JAVA_HOME/bin:$PATH"
TOOL=$DEVECO_SDK_HOME/default/openharmony/toolchains/lib/hap-sign-tool.jar
SIGN=~/deskmate-signing

# 1) 未签名 .app（内含 entry-default.hap）
/Applications/DevEco-Studio.app/Contents/tools/hvigor/bin/hvigorw \
  assembleApp --mode project -p product=default -p buildMode=release --no-daemon

# 2) 解出 hap 并签名
rm -rf /tmp/dm-sign && mkdir -p /tmp/dm-sign && cd /tmp/dm-sign
unzip -q "$APP_OUT/harmonyos-client-default-unsigned.app"
java -jar $TOOL sign-app -mode localSign -keyAlias supremacy \
  -keyPwd '<keyPassword>' -keystorePwd '<storePassword>' \
  -appCertFile $SIGN/deskmate.cer -profileFile $SIGN/deskmateRelease.p7b -profileSigned 1 \
  -keystoreFile $SIGN/deskmate.p12 -signAlg SHA256withECDSA -signCode 1 -compatibleVersion 24 \
  -inFile entry-default.hap -outFile entry-default-signed.hap

# 3) 用签名后的 hap 重新组包（勿用 app_packing_tool，它会剥掉 hap 签名块）
rm -rf mk && mkdir mk
cp entry-default-signed.hap mk/entry-default.hap
cp "$APP_OUT"/{pack.info,pac.json} mk/
(cd mk && zip -X -q ../unsigned.app entry-default.hap pack.info pac.json)

# 4) 再签外层 .app，并逐层验签
java -jar $TOOL sign-app -mode localSign -keyAlias supremacy \
  -keyPwd '<keyPassword>' -keystorePwd '<storePassword>' \
  -appCertFile $SIGN/deskmate.cer -profileFile $SIGN/deskmateRelease.p7b -profileSigned 1 \
  -keystoreFile $SIGN/deskmate.p12 -signAlg SHA256withECDSA -inForm zip \
  -inFile unsigned.app -outFile signed.app
java -jar $TOOL verify-app -inFile signed.app -outCertChain c.cer -outProfile p.p7b
```

`verify-app` 输出 `verify-app success` 即通过；`outProfile` 中应含 `"type":"release"`、`"app-distribution-type":"app_gallery"` 与正确的 `bundle-name`。

4. **编译并本地验签**：

```sh
cd apps/harmonyos-client

export DEVECO_SDK_HOME=/Applications/DevEco-Studio.app/Contents/sdk
export JAVA_HOME=/Applications/DevEco-Studio.app/Contents/jbr/Contents/Home
export PATH="$JAVA_HOME/bin:$PATH"

/Applications/DevEco-Studio.app/Contents/tools/hvigor/bin/hvigorw \
  assembleApp --mode project -p product=default -p buildMode=release --no-daemon

# 本地验签确认
/Applications/DevEco-Studio.app/Contents/jbr/Contents/Home/bin/java -jar \
  /Applications/DevEco-Studio.app/Contents/sdk/default/openharmony/toolchains/lib/hap-sign-tool.jar \
  verify-app -inFile build/outputs/default/harmonyos-client-default-signed.app
```

5. **归档与提交前清理**：
   - 将 `harmonyos-client-default-signed.app`（命令行流程产出的 `signed.app`）归档至 `dist/harmonyos/DeskMate-v<ver>-harmonyos-signed.app`，同时生成同名 `.sha256` 并上传 AGC。
   - **提交 git 前务必还原签名配置**：`git checkout -- apps/harmonyos-client/build-profile.json5`，保持仓库内 `"signingConfigs": []`，切勿将 `.p12`/`.cer`/`.p7b` 或密文口令入库。

打包内 `module.json` 关键字段示例（以当前工程 `AppScope/app.json5` 为准）：

```json
{
  "debug": false,
  "buildMode": "release",
  "versionName": "2.3.0",
  "versionCode": 1025000,
  "bundleName": "com.supremacy.deskmate"
}
```

### 3.6 版本号（当前工程：`2.3.0` / `1025000`）

首次上架历史构建使用 `versionCode 1006000` / `versionName 1.6.0`；当前工程为 `versionCode 1025000` / `versionName 2.3.0`。后续每次提交必须严格递增 `versionCode`（例如 `2.3.1` 用 `1025001`），不能重复。

## 4. 账号、资质与合规

### 4.1 华为开发者账号

在华为开发者联盟注册并完成实名认证（个人或企业）。个人开发者可以发布免费应用；如果以后要做付费/企业主体，建议一开始就用企业账号，避免迁移。

### 4.2 软件著作权 / 电子版权（本次不申请）

华为官方《应用资质审核要求》把软件著作权列为**非必选资质**。本次发布不申请软著与电子版权，直接在 AGC 版权信息页上传页面提供的**版权承诺函**即可。

### 4.3 APP 备案（按当前 AGC 口径确认）

当前版本（`2.3.0`）已在 `entry/src/main/module.json5` 中声明 `ohos.permission.INTERNET` 与 `ohos.permission.GET_NETWORK_INFO`，用于通过**私有局域网（含 Tailscale 私网地址）或 USB 共享网络**与用户自己的电脑直连，不依赖公网云端服务器、无账号体系、无应用内联网检查更新、无遥测/统计或广告 SDK。

- **注意**：早期版本（无网络权限）曾按「单机 APP」提交；自加入私有局域网直连并声明 `INTERNET` 权限后，后续提审**不得继续沿用「零网络权限 / 无 INTERNET」口径**，请根据 AGC 当前审核口径确认是否仍适用免备案或需补充相应备案/说明材料，并在审核备注中明确说明网络权限仅用于私有局域网直连。

### 4.4 隐私政策

AGC 提供隐私声明托管；没有自己的网站时优先用托管。注意：

- 隐私政策中的开发者名称、应用名称必须与 AGC 提交信息一致。
- 隐私标签如实确认（不收集个人信息；第三方 SDK、广告、账号均选无）；若 AGC 问卷询问声明权限用途，须与 `module.json5` 的 5 项权限（`INTERNET`、`GET_NETWORK_INFO`、`VIBRATE`、`KEEP_BACKGROUND_RUNNING`、`MICROPHONE`）及系统 USB 配件授权完全一致。
- 政策要明确写出：USB 与私有局域网（含 Tailscale 私网地址）连接仅用于与用户自己的电脑直连，画面、触控、手写笔与主动开启的麦克风音频仅在两端内存中实时处理，不经过云端中转、不落盘、不上传公网、不共享。

当前生效的托管协议（如内容已变更，请重新发布托管协议并同步更新此处记录）：

- 协议名称：桌伴副屏隐私协议（协议 ID `2096668525631380224`）
- 协议链接：<https://agreement-drcn.hispace.dbankcloud.cn/index.html?lang=zh&agreementId=2096668525631380224>
- 提审时把该链接填入 AGC「隐私政策」字段；协议内容变更后需在「协议服务」中重新生成并更新此处记录。

可直接参考第 9 节与 `PrivacyContent.ets` 对齐的最新隐私政策模板。

### 4.5 版权承诺函

AGC 版权信息页通常要求上传承诺函（模板由页面提供）。如果上传软著/电子版权，再按页面要求补充证书；权利人不是开发者本人/本公司时，补充授权书。

## 5. 商店素材

### 5.1 应用图标

- 216×216 或 1024×1024 PNG
- 正方形，建议无圆角、无透明边
- 文件不超过 3 MB
- 不要包含华为 Logo、设备边框、应用市场角标

### 5.2 截图

官方素材规范（以 AGC 上传栏提示为准）：

- 手机：3-10 张，竖屏 `9:16`（最低 `1080×1920`）或横屏 `16:9`（最低 `1920×1080`）；PNG/JPG/JPEG 单张 ≤ 5 MB，WEBP ≤ 200 KB（不可为动图）
- 平板：3-10 张，3:2（1920×1280）或 2:3（1280×1920）
- 必须是真实应用界面，不要加设备外框、水印、虚假宣传文案
- 如果同时声明手机+平板，建议两套都准备

实操处理经验（v1.6.0 实测）：

1. **全面屏手机截图比例换算**：真机竖屏截图（如 `1320×2848`，约 `9:19.5`）比 `9:16` 更修长，不要直接拉伸，应优先收窄页面下半部分的纯色留白带以凑齐 `1080×1920`。
2. **横屏投屏图混排进 9:16 竖屏槽位**：若将横屏扩展桌面截图（如 `2848×1320`）与竖屏图一起上传到 `9:16` 槽位，建议等比缩放到 `1080` 宽并居中置于深色背景（`#111214`）画布上、上下加 1px 分割线，避免旋转 90° 或裁掉左上/右上角控件。
3. **始终从原始高分辨率图直接缩放**：不要对已经缩小过的截图做二次放大，否则文字边缘发虚。

建议截图内容：

1. 首页「连接数据线即可扩展」状态
2. 扩展桌面全屏画面（最能体现价值）
3. 设置页（编码、性能浮窗）
4. 诊断页或关于/隐私页

### 5.3 介绍视频与自测文件

这是本应用最重要的审核材料。华为官方允许在「审核信息」中上传最多 5 个 `.docx` / `.mp4`，总大小不超过 500 MB，用于说明需要特殊设备/环境才能使用的功能。

`dist/` 目录下已准备好手机与平板两段实拍使用视频，可直接作为审核视频上传：

- `dist/pad.mp4`（平板端使用演示，2800×1840，约 79 秒，31 MB）
- `dist/phone.mp4`（手机端使用演示，890×1920，约 46 秒，13 MB）
- 另建议补充 1 个 `.docx` 自测说明（测试环境、步骤、预期结果、Host 下载地址）

视频脚本参考：

1. 电脑端 DeskMate Host 已启动
2. USB-C 线连接电脑和平板
3. 平板打开「桌伴副屏」，系统弹出 USB 配件授权，点击允许
4. 电脑端选择「扩展」模式
5. 平板出现扩展桌面，把电脑窗口拖到平板
6. 在平板上点击、拖动、双指滚动，电脑端有响应
7. 打开设置/诊断，退出全屏再返回
8. 结尾说明：仅通过 USB 或私有局域网直连，无需云端中转，不收集/上传屏幕内容

审核备注建议：

> 本应用（桌伴副屏）为电脑端 DeskMate 桌面主控的配套接收端，需配合 macOS/Windows 主机，通过 USB-C 数据线或私有局域网（含 Tailscale 私网地址）直连使用；完整演示见自测视频。应用声明的 `INTERNET` / `GET_NETWORK_INFO` 权限仅用于私有局域网设备发现与点对点直连，不访问公网云端服务、不收集个人信息；`MICROPHONE` 仅在用户主动开启麦克风功能时于前台按需申请（不做后台录音）；`VIBRATE` 用于触控反馈；`KEEP_BACKGROUND_RUNNING` 用于后台保持设备连接及播放已开启的电脑音频；USB 授权仅用于建立本地配件连接。

### 5.4 给审核员的 Host 软件

审核员通常没有你的电脑环境。建议把 Windows 便携版放到一个稳定、国内可访问的链接（华为云 OBS、Gitee Release 等），在自测 `.docx` 中给出下载地址和版本号。

**不要把下载链接放进鸿蒙应用内**，避免被认定为引导用户绕过应用市场下载外部应用。

## 6. AGC 填写顺序

1. 登录 AGC，完成开发者实名认证。
2. 「我的应用」→「创建应用」→ 选择 HarmonyOS → 填写应用名称、包名、设备类型、分类。
3. 进入「应用信息」→「准备提交」→ 上传 Release `.app`。
4. 填写应用信息：名称、图标、截图、简介、详细介绍、分类、标签、年龄分级。
5. 填写 AI 能力声明：**不涉及**。
6. 填写隐私标签/隐私政策：不收集个人信息；使用华为隐私托管或自建 URL。
7. 填写版权信息：承诺函；有软著/电子版权则上传。
8. 填写备案信息：单机 APP。
9. 上传审核信息：自测 `.docx` + 演示 `.mp4`，填写审核备注。
10. 填写版本说明（参考第 8 节）。
11. 提交审核；审核通过后选择手动发布或定时发布。

常用字段建议：

| 字段 | 建议 |
| --- | --- |
| 应用类型 | 应用（不是元服务） |
| 运行平台 | HarmonyOS |
| 设备类型 | 手机 + 平板（`phone` + `tablet`） |
| 分类 | 实用工具 / 效率（避免选需要额外资质的远程控制类目） |
| 年龄分级 | 3+ |
| 广告 | 无 |
| 内购/数字商品 | 无 |
| 账号/登录 | 无 |
| AI 功能 | 不涉及 |
| 隐私标签 | 不收集个人信息 |
| 备案 | 按当前 AGC 口径确认（已声明 `INTERNET`，仅用于私有局域网直连，不访问公网云端） |

## 7. 审核风险与应对

### 7.1 核心功能依赖外部 Host

这是最大风险。应用单独打开只能看到连接引导，审核员无法验证扩展屏和反向触控。**必须**用自测视频 + `.docx` 证明完整链路，并提供可运行的 Host 版本。

### 7.2 宣传与实测一致

商店介绍文案中的帧率与延迟表述应与当前实机体验保持一致，避免承诺固定刷新率数值，建议侧重描述「USB 有线直连、硬件编解码、反向触控与键鼠热切换」。

### 7.3 手机兼容性

如果首发只测了平板，建议先只声明 `tablet`。手机布局代码存在不代表真机通过；审核员用手机测试时，USB 授权、横屏、全屏返回都可能出问题。

### 7.4 名称与商标

`DeskMate` 在应用市场已有同名产品，未提供商标授权时会被第 9.5 条审核退回；鸿蒙版已统一更名为中文名称 **`桌伴副屏`**。若后续再次调整名称，须同步修改：

- AGC 应用名称、应用介绍、截图/自测说明与隐私政策中的名称；
- `apps/harmonyos-client/AppScope/resources/base/element/string.json` 与 `entry/src/main/resources/base/element/string.json` 安装包名称配置；
- `PrivacyContent.ets` 及应用内标题文案。

### 7.5 隐私弹窗与平台隐私托管

已接入华为 AGC 标准化隐私声明托管服务时，**不得**在应用内再自建首次启动隐私弹窗，否则首次打开会出现两个隐私弹窗而被驳回。目前工程已移除自建 `PrivacyConsentGate`，由平台托管弹窗统一承担首次声明，设置页仍保留「关于与隐私」供用户随时查阅。

### 7.6 不要在应用内引导下载 Host

可以说明“需配合电脑端主机程序使用”，但不要把 GitHub/网盘下载按钮放进应用。Host 下载地址放在自测文档和项目官网/README 中。

## 8. 商店文案（可复制，2.3.0 口径）

### 8.1 一句话简介（AGC 限制 17 字以内含标点）

- 推荐（16 字，沿用已过审文案）：
  ```text
  一根数据线，把平板手机变电脑副屏
  ```
- 备选：
  - `一根数据线，平板变副屏与数位板`（15 字）
  - `有线扩展电脑副屏，支持反向触控`（15 字）
  - `USB有线直连，鸿蒙变身电脑副屏`（16 字）

### 8.2 应用介绍

```text
桌伴副屏是一款开源跨平台扩展显示与反向触控工具，支持 USB 有线直连与私有局域网连接，将你的鸿蒙平板或手机变成 macOS / Windows 电脑的第二块显示器、数位板、键鼠控制台与双向音频设备。

【核心功能】
• USB 有线 / 私有局域网扩展桌面：支持 USB-C AOA 有线直连与私有局域网（含 USB 共享网络 / Tailscale 私网地址）点对点连接，无需云端中转。
• 反向触控操作：支持在平板或手机屏幕上直接点击、拖动与双指滚动，像操作触控屏一样自然控制电脑窗口。
• 镜像主屏：一键把电脑主屏画面同步到平板或手机，适合演示与共享；扩展与镜像之间不断链热切换。
• 键盘、触控板与 Touch Bar：平板或手机化身电脑外设，上半屏键盘、下半屏触控板，配可自定义 Touch Bar 与多指手势。
• 数位板与数位屏：平板可作为压感手写板使用，暗色画布支持等比 / 铺满映射，笔尖压感、倾斜、悬停与橡皮擦直通电脑端绘画软件；扩展副屏与镜像画面中也可直接用笔绘制，并支持自定义压感曲线与 ExpressKeys 快捷键。
• 双向音频与按需麦克风：低延迟接收电脑系统音频播放；用户主动开启「平板变电脑麦克风」后可仅在前台采集声音传回电脑（不做后台录音）。
• 硬件解码与画面设置：支持自动 / HEVC (H.265) / H.264、色彩模式与 10-bit / HDR 偏好切换，内置实时性能浮窗以及连接诊断页。
• 即插即用体验：连接数据线并确认系统 USB 配件授权（或完成局域网配对）后建立会话，全屏模式下可通过悬浮工具栏或系统返回随时切换回主页，界面支持跟随系统深浅色切换。

【使用前提】
1. 电脑端需配合安装并运行桌伴副屏配套电脑主机程序（支持 macOS / Windows）。
2. 有线连接请使用支持数据传输功能的 USB-C 数据线；无线连接请确保电脑与设备位于同一私有局域网（或私有组网地址）。
3. 需在 HarmonyOS 6.1.1 及以上系统设备上运行。
4. 数位板模式的压感与倾斜需要配套手写笔（如 HUAWEI M-Pencil）；纯数位板画布目前仅平板提供。

【隐私与安全说明】
桌伴副屏支持 USB 有线直连与私有局域网连接。画面、触控、音频及剪贴板数据在已连接设备之间直接传输，无需云端中转。应用无账号登录、无广告、无第三方统计 SDK，不收集、不上传公网、不存储您的个人信息；网络权限（INTERNET / GET_NETWORK_INFO）仅用于私有局域网与 USB 共享网络发现及点对点直连，麦克风权限仅在用户主动开启时于前台按需申请。
```

### 8.3 版本说明（2.3.0 示例）

```text
桌伴副屏 HarmonyOS 版 2.3.0 更新说明：

• 升级局域网配对至 v3 双向认证握手，强化私有局域网连接安全与断链重连稳定性
• 支持 USB 有线直连与私有局域网（含 USB 共享网络）自适应传输，优化低延迟音频与跨端剪贴板同步
• 支持扩展副屏、镜像主屏、键盘与触控板（含 Touch Bar）、数位板与压感直画完整工作模式
• 完善设置页、诊断页与「关于与隐私」说明，如实披露 5 项权限用途
• 无账号、无广告、无第三方 SDK，数据仅在已连接设备之间直连传输，无需云端中转
```

### 8.4 审核备注模板（2.3.0）

```text
【功能说明】
本应用是电脑副屏的接收端，需要与电脑端配套主机程序「桌伴副屏」通过 USB-C 数据线或私有局域网配合使用，单独安装本应用无法看到完整效果。

【审核环境】
1. 电脑端主机程序下载地址：https://github.com/SupremacySakura/desk-mate/releases/tag/v2.3.0
   （Windows 版含安装器 / 便携压缩包，macOS 版为 .dmg；安装后启动即可，macOS 首次运行需在「系统设置 → 隐私与安全性」授予辅助功能与屏幕录制权限）
2. 测试设备：HUAWEI MatePad Pro（平板）/ 华为手机，HarmonyOS 6.1.1 及以上
3. 连接方式：支持数据传输的 USB-C 数据线（系统弹出 USB 配件授权时点击「允许」），或同网段私有局域网配对（PIN / 二维码）
4. 数位板模式需搭配手写笔（如 HUAWEI M-Pencil）；Windows 电脑端绘画软件需开启 Windows Ink / Tablet PC 模式

【自测材料】
请在 AGC 审核信息附件中附上对应版本的自测说明文档（.docx）与平板/手机端实拍演示视频（.mp4），覆盖 USB 授权或局域网配对、扩展副屏、数位板压感绘制、键鼠/Touch Bar 与隐私声明页面。

【隐私与权限说明】
应用声明 5 项权限：INTERNET 与 GET_NETWORK_INFO（仅用于私有局域网 / USB 共享网络发现与点对点直连，不访问公网服务）、VIBRATE（触控反馈）、KEEP_BACKGROUND_RUNNING（后台保持连接与已开启音频播放）、MICROPHONE（仅在用户主动开启麦克风时于前台按需申请，不做后台录音）。不收集、不上传任何个人信息，画面、触控、音频及剪贴板数据仅在已连接设备之间直接传输，无需云端中转。
```

## 9. 隐私政策模板

> 与应用内 `apps/harmonyos-client/entry/src/main/ets/deskmate/PrivacyContent.ets` 保持一致；提交 AGC 前请确认开发者名称、联系邮箱与已发布的 AGC 托管协议同步更新。

```text
桌伴副屏 隐私政策

更新日期：2026-12-22
开发者：SupremacySakura
应用名称：桌伴副屏

1. 我们收集的信息
桌伴副屏不收集、不上传、不存储您的个人信息。应用不接入广告、统计分析或第三方 SDK。网络权限仅用于通过私有局域网（含 Tailscale 私网地址）与您自己的电脑直连，完成设备发现、配对、加密控制与视频传输，不访问公网服务。

2. 本地处理的数据
设备通过 USB 或私有局域网与您自己的电脑直连，接收画面与电脑音频，回传触控、手写笔输入和您主动开启的麦克风音频。局域网连接使用加密 TCP 控制通道，视频通过 UDP 传输，可启用 FEC 纠错或回退到 TCP。上述数据仅在两端的本地内存中实时处理，不写入外部存储，不上传公网，也不向第三方上传或共享。

3. 设备与权限
应用声明以下五项权限。
网络（ohos.permission.INTERNET）用于通过私有局域网或 Tailscale 私网地址与您的电脑直连。
获取网络信息（ohos.permission.GET_NETWORK_INFO）仅用于检测本机局域网 / USB 共享网络接口，以支持私有局域网发现与直连。
振动（ohos.permission.VIBRATE）用于提供触控反馈。
后台运行（ohos.permission.KEEP_BACKGROUND_RUNNING）用于切到后台时保持设备连接和继续播放已开启的电脑音频。
麦克风（ohos.permission.MICROPHONE）仅在您主动开启「平板变电脑麦克风」时按需申请。应用仅在前台采集声音，切到后台即停止，不做后台录音。音频仅经 USB 或私有局域网直连传至您自己的电脑，不存储、不上传公网。
您确认平台隐私声明后，应用才会访问 USB 配件列表。USB 配件访问由系统弹窗单独授权，您可以拒绝。应用不申请位置、通讯录、相册、摄像头权限。

4. 数据共享与跨境传输
我们不共享、不转让、不公开披露您的数据，也不进行数据跨境传输。

5. 未成年人保护
应用不面向未成年人单独收集信息。

6. 您的权利
您可以随时断开 USB 或退出局域网连接，也可以卸载应用以停止数据处理。如有疑问，请联系 3118654731@qq.com。

7. 政策更新
如本政策发生变更，我们会在应用内或应用市场页面同步更新。
```

## 10. 自测说明 `.docx` 模板

```text
桌伴副屏 HarmonyOS 客户端自测说明

应用名称：桌伴副屏
包名：com.supremacy.deskmate
版本：2.3.0（versionCode 1025000）

一、测试环境
电脑：Windows 11 x64 / macOS [版本]
Host：桌伴副屏 2.3.0，下载地址：[可访问链接]
设备：华为平板 / 华为手机，HarmonyOS [版本]
连接方式：支持数据传输的 USB-C 线，或同一私有局域网（Wi-Fi / USB 共享网络）

二、前置条件
1. 电脑端配套主机程序已安装并启动。
2. 手机或平板已安装本应用。
3. 首次启动通过平台隐私声明确认。
4. 设备通过 USB-C 连接电脑，或接入同一私有局域网。

三、测试步骤与预期结果
1. 打开「桌伴副屏」，首次启动确认平台隐私声明后直接进入应用首页。
2. USB 接入电脑后，系统弹出 USB 配件授权并点击“允许”；或在私有局域网通过发现/配对码连接主机。
3. 电脑端与设备端建立连接后，首页展示活跃主机主卡与工作模式卡片。
4. 点击“扩展副屏”，设备端出现扩展桌面（手机端默认横屏）。
5. 在设备上点击、拖动、双指滚动，电脑端响应正常；支持热切换“镜像主屏”“键盘与触控板”与（平板端）“数位板”模式。
6. 打开“设置”，切换 HEVC/H.264、画质/色彩选项，画面可正常恢复。
7. 打开“关于与隐私”，可离线查看版本信息与隐私政策（含 5 项权限用途说明）。
8. 进入全屏后，悬浮工具栏可返回主页或切换模式；系统返回可回首页；拔插 USB 或断开重连局域网可恢复连接。

四、已知限制
1. 数位板模式的压感与倾斜依赖配套手写笔（如 HUAWEI M-Pencil）；纯数位板画布仅平板端提供。
2. 强制退出 Host 后可能需要拔插 USB 恢复常规模式。
3. 帧率随设备、分辨率、链路与内容变化，不以固定高刷作为承诺。

五、附件
pad.mp4：平板端完整连接、扩展、触控、模式切换与退出流程演示。
phone.mp4：手机端完整连接、扩展、横屏自适应与触控流程演示。
```

## 11. 首次提审实操避坑总结（v1.6.0 经验）

1. **上传 `.app` 报错 `991`（非法软件包）**：不能上传 `-unsigned.app`，也不能用 IDE 自动签名的 Debug 证书；必须使用 AGC 申请的**发布证书（`.cer`）+ 发布 Profile（`.p7b`）+ 本地 `.p12`** 打出 `-signed.app`。
2. **配了 `signingConfigs` 仍打出未签名包**：检查 `build-profile.json5` 的 `app.products[0]` 是否绑定了 `"signingConfig": "default"`；只写 `signingConfigs` 不在 `products` 引用时，`hvigor` 会跳过签名并报 `No signingConfig found for product default`。打包完成后记得还原 `build-profile.json5` 再提交 git。
3. **一句话简介超长被拦截**：AGC 后台对「一句话简介」有 **17 字（含标点）** 严格限制，提前把简介压缩到 15-16 字以内。
4. **截图比例与清晰度**：9:16 竖图要求严格 `1080×1920`（≤ 5 MB）。修长手机原图可裁减底部纯白留白带；横屏投屏图可居中放进 `#111214` 竖屏画布避免裁切控件；务必从原始高分截图直接转换，避免二次放大糊字。
5. **开发者实名主体与隐私说明一致**：发布证书主体会显示华为账号实名名称（个人账号为个人姓名）。提审前确认 `PrivacyContent.ets` 中的 `DEVELOPER_NAME` 与 AGC 隐私政策页保持一致。

## 12. 官方链接

- 提交入口：https://developer.huawei.com/consumer/cn/app/submit/
- 创建 HarmonyOS 应用：https://developer.huawei.com/consumer/cn/doc/app/agc-help-create-app-0000002247955506
- 发布应用指引：https://developer.huawei.com/consumer/cn/doc/App/agc-help-release-app-guide-0000002287176372
- 填写审核信息：https://developer.huawei.com/consumer/cn/doc/app/agc-help-release-app-reviewinfo-0000002320780365
- 素材规范：https://developer.huawei.com/consumer/cn/doc/App/agc-help-app-visual-asset-spec-0000002277607976
- 自动签名（targetSdkVersion 26.0.0+）：https://developer.huawei.com/consumer/cn/doc/app/agc-help-autosign-0000002270851321
- 上传应用包：https://developer.huawei.com/consumer/cn/doc/app/agc-help-uploadpackage-0000001945392297
- 隐私政策配置：https://developer.huawei.com/consumer/cn/doc/app/agc-help-privacypolicy-0000001945392297
- 应用版权/著作权要求：https://developer.huawei.com/consumer/cn/doc/app/50111-02
- 应用资质审核要求：https://developer.huawei.com/consumer/cn/doc/app/80301
- 应用审核指南：https://developer.huawei.com/consumer/cn/doc/app/50104-01
- APP 备案 FAQ：https://developer.huawei.com/consumer/cn/doc/app/50130

