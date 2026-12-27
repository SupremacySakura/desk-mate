> **状态说明（已退役探针）**：本探针为历史验证探针，依赖已退役的 `apps/common` C++ 参考实现快照，不参与当前构建或 CI（`make` 会显式报错退出）。当前 AOA / AOA HID 逻辑已迁移至 `rust/crates/deskmate-transport/src/aoa.rs` 与 `aoa_hid.rs`。以下文档保留作历史记录。

# AOA 2.0 HID Probe (`probes/aoa-hid`)

独立的 AOA 2.0 HID 发现与受控验证工具（DeskMate v2.5.0 T06 / H0–H1）。复用共享公共层 `apps/common/include/deskmate/platform/aoa.hpp` 与 `aoa_hid.hpp`，通过 `libusb-1.0` 直接访问 USB 控制端点，不依赖桌面主程序或 GUI。

## 构建

需要已安装 `libusb-1.0`（macOS 可通过 `brew install libusb` 安装；Makefile 自动检测 `pkg-config`、`/opt/homebrew/opt/libusb`、`/usr/local/opt/libusb`）：

```bash
make -C probes/aoa-hid
```

## 模式说明

### 1. H0 非破坏性扫描（默认）

枚举当前 USB 总线设备，识别已知移动厂商与已处于 AOA 配件模式的设备。**仅**对已处于 AOA 配件模式（`18D1:2D00`–`18D1:2D05`）或通过 `--vid --pid` 显式指定的设备发起只读 `AOA_GET_PROTOCOL (51)` 查询。**绝不**注册 HID 或发送任何按键/鼠标事件。

```bash
./probes/aoa-hid/build/aoa_hid_probe --probe-h0
./probes/aoa-hid/build/aoa_hid_probe --probe-h0 --json
```

### 2. H1 受控试验（需显式授权目标设备）

在已授权测试设备上执行完整的 H1 最小闭环：查询 `AOA_GET_PROTOCOL` → 校验协议版本 ≥ 2 → 注册键盘（id=1）与鼠标（id=2）并分片上传报告描述符 → 发送一次微小的相对指针往返移动（`+1, 0` / `-1, 0`）→ 立即执行 `release_all()` 与 `unregister_all()`。

```bash
./probes/aoa-hid/build/aoa_hid_probe --run-h1-controlled --vid 18d1 --pid 2d00 --json
```

> 注意：独立探测工具中的 `coexistence_ok` 固定为 `false`，与 DeskMate 既有 AOA Bulk 视频/控制通道共存需结合正式客户端会话按 `docs/v2.5.0-aoa-hid-matrix.md` 的 H1–H4 步骤逐项真机记录。
