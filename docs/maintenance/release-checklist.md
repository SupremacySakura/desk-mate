# 发布与维护退出检查

本清单不自动发布，也不授予推送、打 Tag、Release 或商店提审权限。每项标通过、失败、未测或风险接受，并附版本、环境和证据。基础设施未执行不得写成通过。

## 发布门禁

- [ ] 发布范围、候选提交和上一正式 Tag 已冻结，无未解决 P0。
- [ ] 核心流程无未接受风险的 P1 回归。
- [ ] 相关 CI、编译和自动化通过。失败或 Runner 未调度均单独列出。
- [ ] 受影响平台和代表性真机已验证，其他组合标未测。
- [ ] 高风险差异由同一 Agent 再次审查，客观测试和真机证据充分；未声称存在独立审查。
- [ ] 线缆协议、配置迁移、设备偏好和当前及上一正式版本兼容已检查。
- [ ] 应用市场实际在售版本已纳入跨版本风险判断。
- [ ] 安装、升级、启动、首连、退出与系统状态恢复通过。
- [ ] 四端安装包、签名、校验和、更新清单和下载入口一致。
- [ ] 按上一正式 Tag 汇总最终净差异，再更新 `CHANGELOG.md`，不重复安装教程。
- [ ] 受影响的中英文 README、平台 README、架构或协议文档已同步。
- [ ] 正式发布动作已取得用户明确授权。

## 发版前校验命令

将待发布产物与 `.sha256` sidecar 汇总到 `dist/release/` 后执行（`<64-hex-pubkey>` 为客户端内置公钥 `UPDATE_PUBLIC_KEY_HEX`）：

```bash
# 1. 校验清单工具自测与 Homebrew Cask 渲染器自测
python3 scripts/release-manifest.py self-test
python3 scripts/render-homebrew-cask.py --self-test

# 2. 校验更新清单 Schema、SemVer、UTC 时间戳、URL 白名单及 Ed25519 签名
python3 scripts/release-manifest.py verify \
  --manifest dist/release/update-manifest.json \
  --pubkey <64-hex-pubkey>

# 3. 校验发布目录内所有 .sha256 sidecar（无孤儿、无篡改）、清单与本地产物 sha256/size 一致性，
#    并强制检查 Android APK 与 HarmonyOS HAP 是否齐全
python3 scripts/release-manifest.py check-bundle \
  --dir dist/release \
  --manifest dist/release/update-manifest.json \
  --pubkey <64-hex-pubkey> \
  --require-android \
  --require-harmonyos
```

各端补充校验：

- **Android APK**：确认 16 KB 页对齐、签名与包元数据一致：
  ```bash
  "$BUILD_TOOLS/zipalign" -c -P 16 4 dist/android/DeskMate-v<ver>-android.apk
  "$BUILD_TOOLS/apksigner" verify --verbose dist/android/DeskMate-v<ver>-android.apk
  "$BUILD_TOOLS/aapt2" dump badging dist/android/DeskMate-v<ver>-android.apk | head -5
  ```
- **HarmonyOS signed HAP**：确认归档包为正式签名产物（`dist/harmonyos/DeskMate-v<ver>-harmonyos-signed.hap` 且配套 `.sha256`），并使用 DevEco `hap-sign-tool` 核验签名证书与包信息（或记录本地/商店签名结果）：
  ```bash
  hap-sign-tool verify-app -inFile dist/harmonyos/DeskMate-v<ver>-harmonyos-signed.hap
  shasum -a 256 -c dist/harmonyos/DeskMate-v<ver>-harmonyos-signed.hap.sha256
  ```
- **macOS Host**：`make -C apps/macos-host check-app ARCH=<arm64|x86_64>` 校验自包含 `.app`、签名与依赖路径。
- **Windows Host**：在 Windows 构建机或 CI 执行 `apps/windows-host/verify-gpui.ps1` 并核对 `.exe`/`.zip`/安装器 `.sha256`。
- **跨平台一致性核对**：确认 Git Tag `v<ver>` 与 `apps/macos-host/Info.plist`（`CFBundleShortVersionString`）、Windows/Android/HarmonyOS 版本号一致，且 `update-manifest.json` 内各平台下载 URL、文件字节大小与 SHA-256 与 GitHub Release 实际附件完全一致。

现有 `v*` 标签会独立触发 macOS 和 Windows 发布工作流，未等待主 CI 完成。实际发版时必须先确认本清单中的前置证据，不能用标签触发代替质量门禁。Runner 容量不足时可补做受信任环境的同等检查并记录。

## 紧急修复

严重回归允许打断排期。保留最近稳定产物，从适当基线建立最小 hotfix，针对性验证后用新版本号发布，并同步回 main。短期无法安全修复时评估回退。禁止静默替换同版本二进制。

## 维护期退出

- [ ] 已确认 P0 清零，核心 P1 已解决，其余风险明确接受。
- [ ] 适用自动化门禁全部有结论，重要缺陷有回归保护。
- [ ] 核心连接组合有真机结果，未测项不隐藏。
- [ ] 代表组合通过 8 小时长稳，资源无持续异常增长。
- [ ] 拔线、网络、休眠、锁屏、退出等关键中断场景可恢复。
- [ ] 性能对比基线无未经接受的明显退化。
- [ ] 四端核心 UI、首次使用、文案、设置和边界状态完成走查。
- [ ] 高影响历史 Issue 已按当前版本回归或记录环境缺口。
- [ ] 发布候选包、升级路径和更新机制检查完成。

测试强度与通过阈值在基线测量后确认。硬件缺失项目需明确风险接受，不能默认忽略。退出维护期由用户确认，之后另行决定新功能排期。
