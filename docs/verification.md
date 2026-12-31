# 验证与真机排障

## 自动化检查

从仓库根目录运行。其他平台的完整门禁见 [CI 配置](../.github/workflows/ci.yml)。

| 范围 | 入口 |
| --- | --- |
| Rust 共享核心、C ABI 与 C++ facade | `make test` |
| Rust 格式与 clippy | `make test-lint` |
| 桌面共享纯逻辑 | `cargo test --manifest-path desktop-core/Cargo.toml` |
| Android 纯 Java 逻辑 | `bash apps/android-client/tests/run_java_tests.sh` |
| HarmonyOS ArkTS 契约 | 逐个执行 [`apps/harmonyos-client/tests/run_*.py`](../apps/harmonyos-client/tests/) |
| macOS Host | `make -C apps/macos-host test` · `make -C apps/macos-host app-test` |
| Windows MSVC 契约 | 按 Windows CI 配置构建，运行 `ctest --test-dir build/ci --output-on-failure --no-tests=error` |
| Windows 正式产物与冒烟 | `bash scripts/build-windows-remote.sh --verify`，详见 [远程构建](windows-remote-build.md) |

测试覆盖代码契约、状态转换和构建环境。USB 重枚举、硬件媒体路径、其他设备组合、光学延迟、长期稳定性和功耗按实际运行记录结论。

## HarmonyOS 设置页切换

平板的左右两栏分别跟踪状态。左栏高亮变化只能证明点击生效。曾经在 `956660b` 中将右栏分支抽成 `groupContentFor(this.activeGroup)`，普通 `@Builder` 参数只保留了调用时的值，右栏一直显示「通用」。[SettingsView.ets](../apps/harmonyos-client/entry/src/main/ets/components/SettingsView.ets) 的常驻右栏应直接判断 `this.activeGroup`。手机折叠项由外层判断 `this.mobileExpandedGroup === group.id`，内部可以传固定的 `group.id`。

运行 `python3 apps/harmonyos-client/tests/run_mobile_workspace_arkts_test.py` 检查六个分支和按值传参回归。该检查在 CI 中运行，只检查源码结构。修改导航或合并 Builder 后，还要在平板宽屏布局验证实际刷新。

1. 打开设置，依次点「通用 → 连接 → 显示 → 输入 → 音频与协同 → 系统与诊断 → 通用」。每次核对左栏高亮，以及右栏首个标题是否依次为「默认工作模式 → 有线与无线链路 → 编码、分辨率与色彩 → 键盘与触控板 → 音频与麦克风 → 连接健康与诊断 → 默认工作模式」。
2. 从「输入」搜索 `HDR`，点结果进入「显示」，再点「输入」。确认搜索提示消失，右栏回到「键盘与触控板」，无需关闭再打开设置。

## HarmonyOS 平板外接鼠标

显示页覆盖在 XComponent 上。若光标移动和右键正常，但左键长按、双击或滚轮失效，先排查[鸿蒙鼠标事件转换](https://developer.huawei.com/consumer/cn/doc/HarmonyOS-guides/arkts-interaction-development-guide-mouse/)。检查 HAP 内 `module.json` 的 `module.easyGo` 是否引用 `$profile:easy_go`，以及 `resources/base/profile/easy_go.json` 的 `tablet.multiModalInputOptions.mouse2TouchEventMode` 是否为 `disabled`。系统转换发生在应用回调前，单测映射函数无法覆盖这一步。

运行 `python3 apps/harmonyos-client/tests/run_external_input_arkts_test.py` 核对配置和映射。真机进入显示页，在专用测试窗口内逐项验证。

1. 按住左键超过 600 ms，再拖动标题栏，直到松键前窗口应始终跟随。松开后移动鼠标，窗口应停住。
2. 在同一位置间隔约 150 ms 双击，确认应用识别双击。macOS 第二次按下和松开的 `clickCount` 均应为 2。
3. 向上、向下各滚动一次，再连续滚动，确认内容跟随且光标没有被滚轮带走。检查右键和手指触控仍可用。

## 真机排障

从主控端和客户端导出同一次会话的诊断，记下版本、时间、连接类型、显示目标和问题出现前的操作。按链路、会话、采集、编码、发送、接收、解码、渲染的顺序定位最早失效的阶段。

| 现象 | 排查顺序 |
| --- | --- |
| 插线后一直等待授权或重枚举 | 确认是数据线，直连主机并换一个端口复测。记录 USB 实际协商速率、Hub 拓扑、AOA 切换前后枚举以及客户端前台和授权状态。Windows 再检查配件驱动。 |
| 启用了 USB 网络共享但发现不到主机 | 检查两端网卡与地址、主机是否已建立 IP-over-USB、服务监听与防火墙。macOS 的 RNDIS 路径还需核对 USB 网络助手状态。用直连路径复现时记录 Wi-Fi 是否开启，区分两条网络路径。 |
| 重连、旋转或切页时黑屏 | 分别核对会话/Surface 代际、匹配关键帧、硬解输出与实际渲染。最后有效画面可以暂时保留。排查 `POLLIN` 门控、停止信号和 fd 所有权，避免在驱动可能阻塞时依赖 `O_NONBLOCK` 单独取消 I/O。 |
| Windows 扩展屏无首帧 | 检查目标是否实际独立扩展，采集后端在哪块 GPU，采集和编码计数分别是否推进。双显卡机器结合 DXGI/WGC 与首帧诊断定位；复制组和捕获目标约束见 [ADR-0008](adr/0008-windows-persist-extended-topology.md) 和 [ADR-0009](adr/0009-windows-hybrid-gpu-dxgi-to-wgc-fallback.md)。 |
| 高刷新率下间歇卡顿 | 对照采集新帧、编码、发送、接收和渲染提交速率，再查在途积压、USB 超时或 UDP 重组/关键帧恢复。用持续更新的内容复测，并把空闲补帧计数与有效新帧分开。 |
| AOA 键鼠共享不可用 | AOA 协议版本仅证明版本查询应答。还要验证实际设备能注册 HID、收到系统级键鼠事件，以及撤权、拔线或切模式后能释放全部输入。结论分别记录 Host、Device 系统和设备型号。 |

产品面向用户的设置与排障入口见各平台 README。Android 和 HarmonyOS 的共享 fd 与诊断实现可从 [移动运行时](../rust/crates/deskmate-mobile-engine/src/) 查找。

## 性能测量

### 分阶段测量

记录有效采集、编码、发送、接收、解码输出和渲染提交的时间或计数。空闲重复帧单独记录，缺少打点的指标记为未采集。跨设备软件耗时要记录校时方法、RTT 和误差上界。RTT、解码输出和渲染提交各有独立含义，光学呈现需另外测量。

### 相对光学延迟

1. 使用至少 240 fps 的真实相机，同一画面拍到 Host 参考画面与 Device 画面中的同一跳变。固定曝光，记录两屏刷新率、分辨率和 ROI。确认参考画面与采集源显示的是同一个受控信号。
2. 用非同步的伪随机间隔触发亮暗跳变，避免与屏幕或相机的整数倍周期锁相。每种负载至少取 100 个有效配对样本，保留漏检、遮挡与未配对计数。
3. 用 `ffprobe` 核对录像帧率与时间基。报告 P50/P95/P99、样本量和误差上界，计入帧量化、曝光、屏幕扫描/响应及所用插值方法。若验收阈值落在估计值的误差区间内，标为不确定并用更高帧率或光电测量复测。

### 浸泡与功耗

- 预先写明时长、工作负载、目标帧率和通过条件。留存有时间戳的 Host、Device 日志和 CPU/RSS 采样；按有效采样起止时间核对覆盖，标出采样空洞、断链和重连。按差值分析累计错误计数，单独区分重置和新增错误。
- 性能对照保持机型、系统、驱动、分辨率、刷新率、亮度、连接方式和负载一致。功耗使用独立功率计或可信系统功率读数，注明 Host 与 Device 的供电边界。
- 原始录像、日志、设置、Git 提交和文件校验和随报告保存。各项结论注明适用的测试组合，未采集的项目明确记为未测。
