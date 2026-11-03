# 管理后台发布与运维

发布包包含共享 Vue 前端、普通管理服务、独立短信服务和启动辅助程序；不包含实验性的 `mf936-agent`。8080 提供完整后台，8081 提供短信专用页面与受限 API。打包与激活是独立操作，激活不会修改 `/etc/rc` 或自动启动服务。以下为操作说明，设备状态以现场检查为准。

## 构建发布包

在项目根目录：

```sh
(cd src/frontend-vite && npm ci && npm run build)
(cd src/control-service && make arm)
python3 scripts/deploy/build-release.py --output /tmp/mf936-release
(cd /tmp/mf936-release && md5sum -c MANIFEST.md5)
```

输出目录必须不存在。`make arm` 和打包辅助程序依赖 `build-artifacts/toolchains/` 的本地工具链，见[开发文档](../../docs/development.md)。打包脚本默认使用 `src/control-service/ss-api-arm`，也可用 `--api` 指定其他二进制；发布前使用 `file` / `readelf` 核验设备架构。MD5 只检查完整性，不能证明来源；不要把令牌放进发布目录。

## 部署与启动

确认备份可用、ADB root 连通、空间和供电充足，记录现有 `current` 指向。停止管理服务，并确认没有 `ss-api`、`ss-sms-api`、`ss-local` 或 `ss-redir` 进程；激活脚本检测到这些进程会拒绝切换。选择未使用的版本名：

```sh
REL=release_example_01
ROOT=/mnt/userdata/proxy
adb shell "mkdir -p $ROOT/staging/$REL"
adb push /tmp/mf936-release/. "$ROOT/staging/$REL/"
adb shell "sh $ROOT/staging/$REL/bin/activate.sh $REL"
```

激活脚本校验清单，将 staging 移入 `releases/` 并切换 `current`，不会启动进程。服务依赖 `$ROOT/api.token`：64 位十六进制随机令牌，普通文件、属主为服务运行用户，权限 0600。保留现有令牌；首次设置时在可信环境生成并安全传入，不要写入日志或发布包。

运行 `sh /mnt/userdata/proxy/current/bin/manage.sh start` 管理服务。`ss-api` 同时监听 8080 完整后台和 8081 短信专页；两个端口共享同一 AT 短信读取器与缓存，8081 只开放短信页所需接口。设备记录显示从普通 adb 会话拉起的常驻进程可能被 adbd 清理，因此应从设备启动钩子或 `daemon-runner` 启动。日志位于 `logs/ss-api.log` 和 `logs/boot.log`。

移动端短信入口为 `http://192.168.0.1:8081`，也可在本地 DNS 指向设备地址后使用 `http://sms.atour.life:8081`。该入口仍要求输入设备管理员密码；短信会话和发送、删除规则与 8080 上的短信页一致。它使用 HTTP，因此仅建议在受控的设备本地网络中使用。

## 开机启动

历史记录中 `/etc/rc` 在 userdata 挂载后包含：

```sh
[ -f /mnt/userdata/proxy/current/bin/boot.sh ] && sh /mnt/userdata/proxy/current/bin/boot.sh & # mf936-proxy-boot
```

`boot.sh` 最多等待约一分钟让 `192.168.0.1` 就绪，再启动管理服务；失败记录日志，本次启动不重试。是否仍安装该 hook 应读取设备确认。

**LAN 地址依赖（2026-11-03 审查）**：`boot.sh` 的就绪检查、`ss-api` 的默认监听与 Host/Origin 校验都绑定 `192.168.0.1`。当前发布不支持把设备管理地址改到其他网段——新后台页面已禁止该修改；如确需变更，必须在原厂后台操作，并同步修改 `boot.sh` 等待地址、`SS_API_BIND`/`SS_API_ORIGIN` 部署配置并重新验证启动链，否则重启后管理服务不会启动。修改 rootfs 前应核验备份、挂载和空间，在同目录副本中编辑并 `sh -n`、核对差异后原子替换，`sync` 并恢复原挂载状态；详见[设备记录](../../docs/device.md)。

## 版本回滚

先停止管理服务，并确认旧版本在设备上存在且清单完整；版本名按实际替换：

```sh
sh /mnt/userdata/proxy/current/bin/manage.sh stop
sh /mnt/userdata/proxy/current/bin/activate.sh --rollback OLD_RELEASE
```

切换后需通过持久通道重新启动并检查。版本回滚不撤销 `/etc/rc` hook、云控和更新设置；恢复启动脚本前应核对现场差异，避免覆盖其他后续修改。本地保有的 release 与设备上的 release 不一定相同。
