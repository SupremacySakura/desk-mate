# Windows 远程构建

Windows 正式工作台位于 `desktop/`，使用 Rust 和 GPUI。构建脚本把 GPUI、C++ 原生主控后端和 libusb 链接成 `桌伴副屏.exe`。独立的 `wdi-bind.exe` 使用 llvm-mingw 构建并随驱动工具目录分发。

## 构建与校验

```bash
bash scripts/build-windows-remote.sh --verify
```

脚本上传当前源码，调用 `apps/windows-host/build-portable.ps1`，再取回主程序和 `wdi-bind.exe`。ZIP、安装器和 SHA-256 校验文件输出到 `dist/windows/`。构建机装有 Inno Setup 6 时自动生成安装器，可用 `--skip-installer` 跳过。`--verify` 检查 x64 PE、GUI 子系统及文件版本，并在已登录的 Windows 桌面启动 GPUI 冒烟测试，确认取得真实主控快照。

## 构建机环境

| 项目 | 配置 |
| --- | --- |
| SSH | `Administrator@192.168.101.76`，端口 22，使用已配置的公钥 |
| 主程序 | Visual Studio 2022 Build Tools（x64 MSVC）、Windows SDK、CMake、Ninja、`stable-x86_64-pc-windows-msvc` |
| libusb 源码 | `C:\dm\libusb-1.0.30` |
| 驱动助手 | `C:\dm\llvm-mingw-20261117-ucrt-x86_64` 与 `C:\dm\libwdi-1.5.1` |
| 源码解包目录 | `C:\dm\src`，每次构建重新解包 |
| 中间产物 | `C:\dm\buildwork`，须在源码树外。Cargo 缓存保留在其下的 `cargo-target` |

可通过 `DM_WIN_HOST`、`DM_WIN_SSH_KEY`、`DM_WIN_WORKDIR` 等环境变量覆盖默认配置。完整列表见 `bash scripts/build-windows-remote.sh --help`。SCP 路径用正斜杠。脚本用 PowerShell `-EncodedCommand` 传递远程命令，避免外层 shell 误解引号或变量。

如果连接失败，检查 Windows 的 SSH 服务、局域网地址和公钥。如果冒烟超时，检查构建账户是否登录到 Windows 桌面。只构建交付文件可省略 `--verify`。

开发时可使用 `desktop/scripts/build-windows-gpui-remote.sh` 测试轻量后端或创建调试构建。该脚本的 `--fetch` 将开发产物写到 `dist/windows/DeskMate-GPUI-preview.exe`。
