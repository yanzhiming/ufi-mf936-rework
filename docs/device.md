# 设备、通信与维护记录

本文整理截至 2026-11-04 的设备记录；除特别注明的源码说明外，状态均为当时的实测快照，并非对当前在线设备的实时检查。更换固件、SIM、恢复出厂或重新部署后，结果可能不同。

## 设备与连接

| 项目 | 已记录的状态 |
| --- | --- |
| 型号与固件 | 中兴 MF936，ZX297520V3，Linux 3.4.110-rt140，BD_MF936V1.0.0B03 |
| 管理地址 | 原厂后台 `http://192.168.0.1/`；新后台 `http://192.168.0.1:8080/`；移动短信页 `http://192.168.0.1:8081/` |
| 调试 USB | 上电时可能为 `19d2:0548`，弹出存储设备后切为 `19d2:0581`（ECM 与 AT 串口）；实际枚举依主机和状态而异 |
| 主机串口 | `/dev/ttyUSB2`、`/dev/ttyUSB3` 曾用于 AT，115200 8N1；用 `AT` 检查响应，`ATI` 在本机返回 CME 6003 不代表串口坏 |
| 设备侧串口 | 短信服务默认 `/dev/rpm1`；该固件没有 `/dev/ttyAT0`。`rpm1`、`rpm2` 是字符设备，不支持普通 tty 的所有操作 |

原厂后台与新后台使用同一固件后台。原厂会话按来源 IP 绑定，且为单活动会话；新登录可能顶掉旧会话。新后台的令牌在原厂管理密码登录成功后由控制服务自动下发（2026-11-03 起，登录页不再手工输入）；局域网访问使用 HTTP，密码和令牌在传输中未加密。凭据、设备标识、SIM 信息和分区备份不应公开。

## 内存与交换空间

设备内核为 Linux 3.4.110-rt140，实测物理内存约 24 MiB。厂商 `/etc/rc` 将 `swappiness` 设为 80，并先启用 12 MiB 的 `/dev/zram0`。2026-11-04 的发布 `release_20261104_36` 在现有开机钩子中将 zram 上限调到 20 MiB；调整前先执行 `swapoff`，失败时保留厂商设置，重设失败时尝试恢复 12 MiB。rootfs 保持只读，未修改 `/etc/rc`。

当前 zram 是压缩 RAM 交换区：20 MiB 是交换设备容量，不是额外的物理内存承诺；压缩后的页面仍占 RAM。调整后实测 `/proc/swaps` 显示 20,476 KiB，总已用约 1.4 MiB。为 8 MiB 运行时程序增加容量只增加可交换页面上限，不能保证程序自身全部换出；安装后应观察进程 RSS、`MemFree`、`SwapFree` 和 OOM 记录。设备没有独立空闲块交换分区；userdata 为 JFFS2，`/zfota` 为 UBIFS，未将闪存分区作为 swap 使用。

设备上 ADB 会清理会话子进程，因此通过短暂 `adb shell` 直接启动的常驻服务可能随会话退出；已部署的服务由 `/etc/rc` 中的 `mf936-proxy-boot` 标记行启动。设备 `/tmp` 为 noexec，内存有限，常用文件传输方式为 `adb push` / `adb pull`。记录中的设备不具备常用 tar、gzip、wget 命令。

短信专用页面由同一个 `ss-api` 实例监听 8081，完整后台监听 8080；两个端口共用 AT 短信读取器、缓存和静态资源。入口仅使用设备 IP：原厂登录页 `http://192.168.0.1/`，完整后台 `http://192.168.0.1:8080/`，短信页 `http://192.168.0.1:8081/`。原厂登录模板使用无脚本静态表单，密码经 POST 交给 `ss-api` 登录桥接做 LD 挑战响应，三个按钮分别跳转原厂 UI、8080 后台和 8081 短信页；密码不经 URL 传递。启动时从 userdata bind mount 一个针对 MF936 固件版本校验过的 GoAhead 二进制副本，仅把 CSP 的表单目标增加到本机 `192.168.0.1:8080`；原厂 index、页面加载器和登录后的 UI 保持原样。登录模板也从 userdata bind mount 到 `/etc_ro/web/tmpl/login.html`，不改写只读固件。8080/8081 登录页视觉保持原样，通过同主机控制令牌 Cookie 恢复桥接会话。设备 DNS 不再注入本地域名别名，443/TLS 代理和证书配置已停用并从设备移除。

## 分区与备份

分区表见 [设备快照](../reference/device-snapshots/proc_mtd.txt)：`mtd0` zloader、`mtd1` uboot、`mtd2` uboot-mirr、`mtd3` nvrofs、`mtd4` imagefs、`mtd5` rootfs、`mtd6` resource、`mtd7` userdata、`mtd8` yaffs、`mtd9` zterw。2026-11-02 的全量备份保存在 [assets/backups](../assets/backups/)，包含配置和个人数据。备份只对应这台设备与当时状态，不能直接当作其他设备的固件。

| 文件 | MD5 | 用途 |
| --- | --- | --- |
| `assets/backups/etc-rc-部署前-20261102` | `90cc650fbe8abb9326744d46cd0df6fe` | 纯原厂启动脚本，不包含后来安装的 hook 或云控修改 |
| `assets/backups/mtd5_rootfs.bin` | `58a70494ed11d620766e233885c2cf53` | 当时的 rootfs 分区备份 |
| 设备 `/mnt/userdata/backup/etc_rc.pre-nocloud` | `4fe9500a0295c79bf0f7b88b0e709d4b` | 去云控之前，已包含后台启动 hook 的 rc；使用前需在设备上重新核验 |
| 设备 `/mnt/userdata/backup/etc_rc.pre-noupdate-20261102` | 未在记录中列出独立校验值 | 禁用更新前、保留去云控和 hook 的 rc；使用前需确认文件内容与校验值 |

不要把纯原厂 rc 直接覆盖现有 rc：它也会撤销后续启动 hook 与其他修改。整分区恢复属于最后的救援手段，先核对设备、镜像、分区及可靠救援通道。修改 rootfs 前须备份并检查空间与供电；使用同目录副本、`sh -n` 和差异检查后原子替换，`sync` 并恢复原挂载状态。记录提示 JFFS2 写入期间避免其他 USB 操作。

## 厂商云控与更新

2026-11-02 的操作记录显示：`dm_update_mode`、`fota_updateMode`、`pwron_auto_check` 被设为 0 并保存；`/etc/rc` 中 MQTT/DM 启动项及 `prestartdua` 被注释；`/bin/zte_dm`、`/bin/prestartdua`、`/bin/ztedm_timer` 被改名为 `.disabled`，以保留回滚材料。`/bin/zte_topsw_dua` 和 `/recovery/*` 未改动。新后台启动 hook 保留。

当时重启验收未发现 `zte_mqtt_sdk`、`zte_dm`、`ztedm_timer` 进程及对应 31883 连接，NV 三项重启后仍为 0，拨号、双后台及新服务启动正常。禁更新后再次重启，`update.log` 行数未增加。验收只证明所观察时段及已检查入口的状态；24 小时持续监控、所有隐藏更新路径以及恢复模式行为没有完整验证。恢复出厂或更换固件后应重新核对，而不能假设修改仍然生效。

只读检查示例：

```sh
adb shell 'ps | grep -E "zte_mqtt_sdk|zte_dm|ztedm_timer" | grep -v grep'
adb shell 'cat /proc/net/tcp | grep -i :7C8B'
adb shell 'nv get dm_update_mode; nv get fota_updateMode; nv get pwron_auto_check; nv get ppp_status'
adb shell 'grep -nE "mf936-nocloud|mf936-noupdate|mf936-proxy-boot" /etc/rc'
```

完整恢复厂商更新或云控需要按所需状态恢复相应 `.disabled` 文件、rc 和 NV，再重启验证。先检查当前文件、备份及其他变更，避免将恢复某一阶段误当作恢复全部：`pre-noupdate` 仍保留去云控修改；`pre-nocloud` 则撤销去云控 rc 修改，但还须分别考虑更新程序文件和 NV。原厂在线更新不可用是当时这些修改的预期影响；恢复模式、物理刷写及 root 访问不受上述措施保证。

## SIM 卡槽与移动网络

原厂界面和实机记录对应三个逻辑槽：`0` 为机身实体 SIM 槽，`1` 为 ESIM1 板载卡，`2` 为 ESIM2 板载卡。2026-11-02 将 `usim_active` 设为 1 并保存后，切槽接口由锁定返回变为成功；切至实体卡后设备重启，记录显示移动 LTE 注册、拨号成功并完成一次外网访问。卡槽状态和运营商服务依实际 SIM 而变化。

切槽会中断网络，实机切到实体卡时整机重启；短时 ICCID 全零可能出现在调制解调器初始化期间。原厂界面提示切至实体卡后再次使用贴片卡需恢复出厂；这会清除配置，且该返回路径未在记录中完整验证。通过设备标识推导的解锁码曾被固件拒绝，不能视为已验证算法。涉及 NV 或切槽前应先确认现有备份与救援通道。

## 短信和语音

2026-11-02 主机 AT 口发送短信得到 `+CMGS` 与 `OK`；之后用户回复的短信在默认通知模式下由 `+CMT` 捕获，但没有进入 SIM 存储。原厂 goform 的发送及其他短信写入返回 `failure`，不能凭界面存在推断其可用。记录中 SIM 存储曾报告 50 条容量，这不是所有 SIM 的通用值。

新后台代码中的 [AT 短信引擎](../src/control-service/at_sms.c) 默认使用 `/dev/rpm1`，设置文本模式、UCS2 和入存储通知模式，通过 `/api/sms/list`、`send`、`delete`、`unread` 提供列表、发送、删除和未读计数。初始化失败时短信功能返回错误；其他功能不依赖该串口。2026-11-03 审查修复后：删除接口支持号码+正文身份校验（索引被复用或槽已空时拒绝），错误响应统一为非 2xx 的 `ok:false`，发送超时以“结果未知”呈现；详见[修复记录](review-2026-11-03-fixes.md)。后台短信界面和首页徽标于 2026-11-03 的发布记录中标为已部署。发送的聊天气泡为本地记录，不能当作 SIM 中已保存或对方已收到的证明。

现有记录分别证明了 AT 发送、URC 接收及本地存储命令能力，但没有完整证明新后台 AT 桥的真实收发、长短信、Unicode 边界、送达报告或云中转断网补传。不要把源码已实现或模拟测试通过当作这些场景的实机验收。长短信处理以实际代码和设备测试为准；存储容量耗尽可能影响新短信接收。相关实测原始记录见 [AT 测试输出](../build-artifacts/reports/debug-logs/at_sms_test_result.txt)。

原厂 Web 的短信、电话簿和 USSD 能力在该固件配置下关闭；goform 的 USSD 写入实测被拒绝，不能由短信 AT 可用推断 USSD 可用。取证未发现可用的语音设备和音频通路，设备不能作为已验证的语音电话使用。

## 空白字段与排查

2026-11-02 直接查询原厂 goform 时，`msisdn`、`mac_address`、`syslog_mode`、`debug_level` 均为空，原厂页面同样无法从这些字段显示数据。SIM 的 `AT+CNUM` 与本机号码电话簿也未提供号码；SIM 未存号码不代表没有运营商号码。设备 NV 快照中存在 Wi-Fi MAC，但原厂 `mac_address` 查询未提供它；诊断字段为空也不应被解释成新后台代理故障。相关设备快照与 [原厂页面数据报告](../build-artifacts/reports/debug-logs/live_pages_report.json) 是历史记录，可能含敏感信息。

AT 初始化失败时先确认设备是否已完成启动、控制服务是否独占设备侧端口，以及设备日志；记录显示频繁 USB 重枚举后 `rpm1` 曾不可用，整机重启后恢复。不要同时用其他进程抢占服务使用的 AT 口。ADB 不可用时，历史记录依次使用 AT 拉起 adbd、USB 模式切换和串口救援；脚本依赖主机 USB 拓扑与权限，执行前应先阅读 [设备脚本](../scripts/device/) 并核对当前设备。
