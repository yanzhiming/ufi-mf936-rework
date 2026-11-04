# 管理后台发布与运维

发布包包含共享 Vue 前端、一个 `ss-api` 服务和启动辅助程序；云端 `mf936-agent` 单独部署在 `/mnt/userdata/proxy/agent/`。同一 `ss-api` 在 8080 提供完整后台，在 8081 提供短信专用页面与受限 API。打包与激活是独立操作，激活不会修改 `/etc/rc` 或自动启动服务。以下为操作说明，设备状态以现场检查为准。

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

原厂地址 `http://192.168.0.1/` 保留固件自带的登录页面与认证流程；PC 和移动端统一使用全屏悬浮登录布局，logo 与语言切换同排，页脚单行显示。登录按钮为 CSS 蓝色渐变，入口按钮位于表单底部并横向排列，沿用原厂 `.btn-1` 尺寸、改为新后台主题绿。启动脚本修正原厂首页无效的 viewport 标签。8080 按钮显示“焕新后台”。两个入口链接在新窗口打开对应管理页面，不代填密码、不转交登录，也不代理原厂页面。GoAhead 的固件二进制与 CSP 保持原样。

## 开机启动

历史记录中 `/etc/rc` 在 userdata 挂载后包含：

```sh
[ -f /mnt/userdata/proxy/current/bin/boot.sh ] && sh /mnt/userdata/proxy/current/bin/boot.sh & # mf936-proxy-boot
```

`boot.sh` 最多等待约一分钟让 `192.168.0.1` 就绪，再启动管理服务；失败记录日志，本次启动不重试。是否仍安装该 hook 应读取设备确认。

设备厂商 `/etc/rc` 先启用 12 MiB zram。当前 `boot.sh` 在 userdata 与 `/zfota` 可用后、启动后台服务前，将其扩至 20 MiB；迁移或重设失败时保留/恢复 12 MiB，并在 `logs/boot.log` 记录结果。zram 容量不是物理内存；更改仅扩大压缩交换区上限。

**LAN 地址依赖（2026-11-03 审查）**：`boot.sh` 的就绪检查、`ss-api` 的默认监听与 Host/Origin 校验都绑定 `192.168.0.1`。当前发布不支持把设备管理地址改到其他网段——新后台页面已禁止该修改；如确需变更，必须在原厂后台操作，并同步修改 `boot.sh` 等待地址、`SS_API_BIND`/`SS_API_ORIGIN` 部署配置并重新验证启动链，否则重启后管理服务不会启动。修改 rootfs 前应核验备份、挂载和空间，在同目录副本中编辑并 `sh -n`、核对差异后原子替换，`sync` 并恢复原挂载状态；详见[设备记录](../../docs/device.md)。

## 版本回滚

先停止管理服务，并确认旧版本在设备上存在且清单完整；版本名按实际替换：

```sh
sh /mnt/userdata/proxy/current/bin/manage.sh stop
sh /mnt/userdata/proxy/current/bin/activate.sh --rollback OLD_RELEASE
```

切换后需通过持久通道重新启动并检查。版本回滚不撤销 `/etc/rc` hook、云控和更新设置；恢复启动脚本前应核对现场差异，避免覆盖其他后续修改。本地保有的 release 与设备上的 release 不一定相同。

### FOTA 短信暂存与日志

`/zfota`（设备的 FOTA/cachefs UBIFS 卷）用于 `mf936-agent` 持久化目录、日志和 ss-api 本地发送暂存。启动钩子会先确认该分区已挂载，再创建 `/zfota/mf936-agent/{agent-data,local-outbox}` 并收紧权限。Agent 日志按 256 KiB 轮转，保留 3 个旧文件（总上限约 1 MiB）；短信发送历史上限 200 条。本地模式按最早记录淘汰；云端绑定模式只淘汰已确认上传的历史，待上传队列达到上限时会拒绝新发送，避免丢失未同步短信。Agent 的 pending/dead-letter/命令状态仍遵守各自 JSON 文件记录数上限。

后台仅支持设备 IP 直连：完整管理页面 `http://192.168.0.1:8080`，短信专页 `http://192.168.0.1:8081`。原厂页面所在固件分区是只读挂载；启动脚本保存原厂登录模板，并从 `/mnt/userdata/proxy/config/` 绑定仅附加管理入口链接的副本，不改写固件，卸载或重启后可重新应用。

### MiniProxy 状态

MiniProxy 已从设备卸载，后端 `ss-api` 的 `/api/proxy*` 控制面、`MP_*` 配置代码及前端页面均已移除；当前发布不包含代理程序，也不会创建透明转发规则或开机启动项。历史页面源码归档在 `docs/history/2026-11-05-removed-NetworkProxy.vue`。

短信页支持按号码/正文搜索、按收发方向筛选，并将当前筛选范围导出为 UTF-8 CSV。设备短信通过 AT 槽位身份校验删除；云端短信删除请求写入 FOTA 队列，由 Agent 使用设备令牌调用云端设备接口完成。解除云端绑定或更换绑定时会清空尚未执行的云端删除队列，避免跨用户延迟删除。

短信列表以会话搜索为主；打开会话后可勾选单条或全选批量删除，导出会按当前会话/搜索范围生成 CSV。新短信在对话窗口的收件人栏填写号码，设备确认发送后号码固定为会话标题。手机保留顶部返回与联系人标题，桌面保持固定短信标题和双栏会话布局。

系统诊断资源页显示 CPU 使用率、处理器/硬件型号、核心数与当前/最高频率；使用 `/proc/stat` 的采样差计算 CPU 占用，页面保留 60 秒刷新间隔。
