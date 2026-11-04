# MF936 随身 WiFi 改造项目

本项目包含中兴 MF936 白牌设备的新管理后台、设备控制服务、实验性短信中转程序，以及设备备份和实测资料。本文是文档入口；设备状态依据 **2026-11-02 至 11-03 的记录**，本次整理没有连接设备，不能代表设备此刻的状态。

## 从哪里开始

| 需求 | 文档 |
| --- | --- |
| 快速了解项目功能和增强 | [项目功能概览](docs/project-overview.md) |
| 适合交流群或社区发布的介绍 | [社区交流帖](docs/community-post.md) |
| 了解设备、短信、云控停用与恢复注意事项 | [设备记录与运维](docs/device.md) |
| 查看实际测试范围和仍未验证的边界 | [验证记录](docs/verification.md) |
| 构建、测试和了解代码结构 | [开发与构建](docs/development.md) |
| 备份分区、USB 恢复、AT 探测 | [设备脚本](scripts/device/README.md) |
| 打包、部署、启动与回滚 | [发布与运维](scripts/deploy/README.md) |
| 查原厂后台协议和字段 | [原厂协议参考](docs/protocol.md) |
| 查历史实测与调查 | [历史记录](docs/history/)（按日期和主题） |
| 查看控制服务和短信中转程序 | [控制服务](src/control-service/README.md) · [设备代理](src/device-agent/README.md) |

## 已有记录

- 设备记录为 ZX297520V3、内核 3.4.110-rt140、固件 `BD_MF936V1.0.0B03`。用户态构建须针对 ARM1136J-S、ARMv6 软浮点，不能按 `armv7l` 字符串直接选硬浮点工具链。
- 原厂管理页面为 `http://192.168.0.1/`，独立后台默认 `http://192.168.0.1:8080/`。后者使用原厂管理密码登录，登录成功后由控制服务自动下发独立控制令牌（无需手工输入，详见控制服务说明）；HTTP 在局域网中不加密。
- 记录称设备最后部署 `release_20261103_02` 并经开机 hook 启动；本地 `build-artifacts/releases/` 只有 `20261102_20`、`20261102_21` 和 agent 产物，不能假定设备上的版本仍存在或可从本地直接恢复。
- 记录显示云控和后台更新入口已停用并完成重启检查；没有完成 24 小时监控的证据。短信基带 AT 发送和接收曾实测成功，原厂 goform 短信写入被固件拒绝；新后台 AT 桥的完整端到端验收状态见验证记录。
- 管理前端使用 Naive UI；本地开发服务可使用 `?mock=1` 查看演示界面，该模式不访问设备。
- `src/device-agent/` 是独立的实验性云短信中转程序，不属于管理后台发布包。2026-11-03 审查提出的短信丢失与安全问题已修复并通过模拟环境回归（见[修复记录](docs/review-2026-11-03-fixes.md)），但仍未完成实机与真实云端验收，使用前请阅读其 README。
- 2026-11-04 另对一台 ZTE U10L(S)/MF935（固件 `BD_ZXSTCNU10LSV1.0.1B06`）尝试开启 ADB，网页与社区工具路径全部失败；详见[历史调查](docs/history/2026-11-04-u10l-b06-adb.md)。该设备与本仓库主设备 MF936（B03）不是同一台，结论不可互套。

## 目录

```text
src/                 控制服务、Vue 前端、实验性设备代理
docs/                设备、验证、协议与开发文档
scripts/             发布、设备调试和辅助工具
reference/           原厂网页、接口调查和设备快照
assets/backups/      设备分区与原始启动脚本备份
assets/local-runtime/ 历史本地运行配置与记录（可能含凭据）
build-artifacts/     本地工具链、依赖、发布产物和实测报告
background/          早期探测记录
```

`assets/backups/` 和 `reference/device-snapshots/` 可能包含设备专属数据；`scripts/api-client/device-token.txt` 是本机令牌。`assets/local-runtime/` 保留历史运行配置和日志，可能含凭据，分享前应排除。备份、工具链和报告不是可以无条件删除的临时文件：现有 ARM 构建直接依赖 `build-artifacts/` 中的工具链和库。
