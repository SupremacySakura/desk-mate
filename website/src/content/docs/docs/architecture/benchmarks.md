---
title: 验证与性能测量
description: 自动化检查、真机排障与性能数据的采集方法。
---

## 自动化检查

Rust 协议、会话、C ABI 与 C++ facade 可通过仓库根目录 `make test` 验证。平台测试在各自宿主执行。查看 [CI 配置](https://github.com/SupremacySakura/desk-mate/blob/main/.github/workflows/ci.yml) 和 [验证指南](https://github.com/SupremacySakura/desk-mate/blob/main/docs/verification.md)。

## 真机测量

| 项目 | 记录内容 |
| --- | --- |
| 分阶段性能 | 有效采集、编码、发送、接收、解码输出与渲染提交各自的计数或耗时 |
| 光学延迟 | 高速相机同拍源画面和设备端显示，记录帧率、曝光、样本量、分位数和误差上界 |
| 浸泡稳定性 | 有效采样时长、原始 Host 日志和 Device 快照、CPU/RSS，及断链重连记录 |
| 功耗对照 | 同环境和负载下记录双端功率，注明充电和供电状态 |

测试记录应标出 Host、Device、软件版本和传输方式。跨端软件打点与物理屏幕呈现分别测量。具体步骤见 [性能测量方法](https://github.com/SupremacySakura/desk-mate/blob/main/docs/verification.md#性能测量)。
