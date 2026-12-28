# HarmonyOS 应用市场发布

应用名称为「桌伴副屏」。发布前从 [AppScope/app.json5](../apps/harmonyos-client/AppScope/app.json5) 核对包名、版本号和版本代码，从 [entry 模块配置](../apps/harmonyos-client/entry/src/main/module.json5) 核对设备类型与权限。详细构建环境见 [HarmonyOS 客户端指南](../apps/harmonyos-client/README.md#构建)。

## 构建与签名

1. 在工作树外保存密钥库及口令，准备与包名匹配的发布证书和发布 Profile。
2. 用 DevEco Studio 在本地配置发布签名，并给要构建的 Product 绑定该签名配置。只有 `app.signingConfigs` 而 Product 没有引用时，构建会继续生成未签名产物。提交前检查 [build-profile.json5](../apps/harmonyos-client/build-profile.json5)，版本库的 `signingConfigs` 保持为空。
3. 在仓库根目录构建 ARM64 Rust 静态库，再从 HarmonyOS 项目目录构建 Release 应用包。

   ```sh
   rustup target add aarch64-unknown-linux-ohos
   bash scripts/build-mobile-rust.sh --target ohos --profile release --check
   cd apps/harmonyos-client
   "/Applications/DevEco-Studio.app/Contents/tools/hvigor/bin/hvigorw" \
     assembleApp --mode project -p product=default -p buildMode=release --no-daemon
   ```

4. 对 `build/outputs/default/` 内的签名 Release `.app` 使用 SDK 的 `hap-sign-tool verify-app` 验签，核对 Profile 的发布类型、分发目标和包名。设备安装测试用匹配签名与设备的 HAP。归档包和 SHA-256 放在 `dist/harmonyos/`。

## 提审准备

- 用本次提交实测手机和平板的安装、USB 授权与连接。涉及私有局域网、麦克风或剪贴板的文案按实际功能、权限触发和传输范围编写。
- 审核说明附对应版本的 macOS/Windows 主控端下载入口、准备步骤及可复现操作。截图和介绍使用当前界面；刷新率、延迟和兼容性结论附对应实测条件。
- 按 AppGallery Connect 当前表单核对素材规格、政策和资质要求。隐私说明与当前应用的权限以及本地配置、诊断导出行为一致。 [华为应用提交入口](https://developer.huawei.com/consumer/cn/app/submit/)
