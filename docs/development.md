# 开发与验证

本文描述仓库现有代码的构建和宿主测试，不代表当前设备上的版本。设备修改、恢复与已记录的实机结果请先阅读项目首页。

## 代码位置

| 目录 | 内容 |
| --- | --- |
| `src/frontend-vite/` | Vue 管理界面及 Node 测试，当前发布脚本使用其 `dist/` |
| `src/control-service/` | `ss-api` 管理服务和 AT 短信引擎，见[服务说明](../src/control-service/README.md) |
| `src/device-agent/` | 独立、实验性的短信云客户端，见 [agent 说明](../src/device-agent/README.md) |
| `scripts/deploy/` | 发布组装和版本管理脚本 |
| `scripts/device/` | 分区备份、USB 恢复与 AT 探测工具；见[设备脚本](../scripts/device/README.md) |
| `reference/` | 原厂网页源码、设备快照和协议参考 |
| `assets/backups/` | 实机分区和启动脚本备份，包含设备专属数据 |
| `build-artifacts/` | 构建物、交叉工具链、第三方依赖、发布包和历史实测报告 |

## 前端

在项目根目录执行（需要 Node.js 和 npm）：

```sh
cd src/frontend-vite
npm ci
npm run build
node --test tests/*.test.js
```

新后台使用 Naive UI 的布局、表单、表格、弹窗和反馈组件；浏览器访问开发服务时附加 `?mock=1` 可使用演示数据。演示模式会在 API 层阻止真实设备读取和写入，不能作为实机验证。生产部署仍需按发布文档重新打包。

构建输出为 `src/frontend-vite/dist/`。后台仅展示当前设备已实现并可用的能力；固件快照中关闭或尚未实机验证的功能入口应保持隐藏，不通过构建变量开放。首次配置只在设备隐私确认状态未完成时由路由强制引导，不在常规菜单出现。修改 API 时应同时核对服务端 goform 白名单及相关回归测试。

## C 程序

```sh
make -C src/control-service
make -C src/control-service arm
make -C src/device-agent
make -C src/device-agent arm
```

不带 `arm` 的目标生成宿主程序。ARM 构建使用 `build-artifacts/toolchains/zig/zig-linux-x86_64-0.13.0/zig`，目标是 ARM1136J-S、ARMv6 软浮点；agent 还需要 `build-artifacts/deps/openssl-v6` 下的头文件和静态库。`build-artifacts/` 虽为构建物目录，当前 Makefile 对其中工具链和库存在直接依赖，实测报告和发布包也在此，不应直接视为可随意删除的缓存。

`ss-api` 宿主目标名为 `ss-api`，ARM 目标名为 `ss-api-arm`。发布组装默认使用 ARM 文件，也可以用 `--api` 指定其他二进制：

```sh
python3 scripts/deploy/build-release.py --output /tmp/mf936-release
(cd /tmp/mf936-release && md5sum -c MANIFEST.md5)
```

输出目录必须不存在；命令只组装文件，不部署设备。校验和用于检测文件变化，不验证来源。发布操作和回滚需结合设备实际状态；不要将令牌放入发布包。

## 宿主验证

```sh
python3 src/control-service/tests/test_ss_api.py
python3 src/control-service/tests/test_l2_policy.py
python3 src/control-service/tests/test_sd_stream.py
python3 src/control-service/tests/test_sms_api.py
make -C src/device-agent test
cd src/frontend-vite && node --test tests/*.test.js
```

控制服务前三项使用临时目录、回环网络与模拟上游；`test_sms_api.py` 在 PTY 伪串口上模拟基带，覆盖短信列表缓存、CMS 错误语义、UCS2 号码、JSON 反转义、发送结果状态与删除身份校验、慢连接预算。agent 自测使用 `mkdtemp` 独立临时目录（不再触碰 `/tmp/agent_test_db` 等固定路径）。`SS_API_TEST_ARM=1` 可用 `qemu-arm-static` 以 128 KiB 栈限制运行 ARM 产物做冒烟。原一次性设备冒烟与功能测试脚本已清理；设备操作工具的参数和作用见[设备脚本说明](../scripts/device/README.md)。

2026-11-03 审查修复后：前端 Node 测试 60 项、控制服务 4 组宿主测试、agent 两组单元/桩测试通过，并在 qemu 受限栈下冒烟了 `ss-api-arm` 与 `test_sms_api`。这些结果全部来自模拟环境，不代表实机验收；实机验证项见[验证记录](verification.md)与[审查修复记录](review-2026-11-03-fixes.md)。
