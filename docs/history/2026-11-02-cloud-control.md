# MF936 去云控实施记录（2026-11-02 傍晚）

> 历史原始记录，反映当时的状态，可能已被后续验证或代码变更修正；请以 [设备记录](../device.md)、[验证记录](../verification.md) 和当前源码为准。不要直接照搬历史恢复命令。

> 记录去云控操作与实测。用户逐阶段授权，全程按方案安全护栏操作。
> 结果：**MQTT 云控与 DM/FOTA 通道已持久停用；4G/WiFi/Web/短信/本地后台全部正常；新后台服务开机自启不受影响。**

## 执行摘要

| 阶段 | 动作 | 结果 |
| --- | --- | --- |
| 0 基线 | 进程/连接/NV 采样；`/etc/rc` md5 与原厂比对 | 发现 live rc = 原厂 rc + 末尾 1 行 `mf936-proxy-boot` hook（历史会话安装），按方案"不覆盖其他修改"处理 |
| 1 运行时验证 | 按 PID kill `ztedm_timer`(791)、`zte_mqtt_sdk`(797) | 31883 连接进入 TIME_WAIT 后消失；ppp_connected 保持；Web 正常；5 分钟无看门狗重生 |
| 2 NV 硬化 | `dm_update_mode/fota_updateMode/pwron_auto_check` → 0，`nv save` | 回读确认；重启后仍为 0（持久性实证） |
| 3 rc 定点注释 | remount rw → busybox sed 注释 272/273/307 三行 → `sh -n` → 差异核对 → 原子 `mv` → `sync` → remount ro | 仅 3 行变化+`# mf936-nocloud` 标记；hook 保留；行数 327 不变 |
| 4 重启验收 | reboot → recover0581 → NM/ADB 恢复 → 全项检查 | 见下"验收清单" |

## 关键实证

1. **执行前云连接是活的**：`/proc/net/tcp` 有 ESTABLISHED → `119.62.23.52:31883`（0x7C8B），`zte_mqtt_sdk` 累计 CPU 0:14——方案的"RemoteManagement=0 不拦 MQTT"结论被实机再次证实，且拿到了 Seecom 服务端当前 IP。
2. **重启后（验收时刻）**：三个进程均不存在、`:7C8B` 无连接、NV 三项=0、rc md5 `509d4b0beedf9e384e8aa791b8f7764b`（=补丁稿）、`ppp_connected`/signalbar 5/LTE、原厂登录 `result=0`、双后台 302/200。
3. **`mf936-proxy-boot` hook 保留生效**：重启后 ss-api（PID 1006）由 hook 自动拉起，无需 AT 手工介入——证明阶段 3 的"保留其他修改"策略成功。
4. 重启后约 3 分钟复采样：进程、云连接仍为空，ppp 正常。

## 文件与回滚点

| 文件 | md5 | 说明 |
| --- | --- | --- |
| `/etc/rc`（现役补丁版） | `509d4b0beedf9e384e8aa791b8f7764b` | 3 行 `# mf936-nocloud` 注释 |
| `/mnt/userdata/backup/etc_rc.pre-nocloud` | `4fe9500a0295c79bf0f7b88b0e709d4b` | 原厂 rc + proxy hook（阶段 3 前状态） |
| `/mnt/userdata/backup/etc_rc.live.20261102` | `4fe9500a0295c79bf0f7b88b0e709d4b` | 阶段 0 备份（与上一致） |
| `assets/backups/etc-rc-部署前-20261102` | `90cc650fbe8abb9326744d46cd0df6fe` | 纯原厂 rc（无 hook） |

历史快照不能直接覆盖当前 `/etc/rc`，恢复前必须核对其他改动；回滚点说明见[设备记录](../device.md)。

## 已接受的代价

- 厂商远程管理（MQTT）、自动 FOTA、Web 手动在线升级失效（目标本身；Web 升级点击会因 `zte_dm` 缺失而失败，不会重新引入云控——`ztedm_timer` 已不再拉起）。
- 后续若原厂固件升级或恢复出厂，rc 补丁/NV 可能被覆盖，需按本文重做（补丁标记 `mf936-nocloud` 可 grep 定位）。

## 观察时长

当时尚无 24 小时持续监测结果。

---

## 附：后台更新封堵实施记录（2026-11-02 晚，补充记录）

去云控当晚会话继续执行了更新封堵的剩余部分（NV 三项与 rc 272/273/307 已在去云控完成）：

**阶段 0 门禁（全部通过）**
- 无更新进程；`/zfota` 无 `delta.bin/delta.package/*.flg`；`update.rt=0`；`update.log` 1530 行、末次检查 `delta.bin not exist`
- `fotaflag` md5 = `9a8918b11878da506f761bc1c9c4ce17` = 1024×0xFF（设备无 od/cmp/hexdump，用 md5 对照法验证）
- goform 态 `current_upgrade_state=fota_idle`、`new_version_state=version_idle`（方案里的 NV 键名 `ota_current_upgrade_state` 等在本固件返回空，属键名形态差异，以 goform 为准）
- 备份：`/mnt/userdata/backup/etc_rc.pre-noupdate-20261102`、`update.log.pre-noupdate-20261102`、`nv-fota.pre-noupdate-20261102.txt`

**阶段 3：rc 注释 204（`prestartdua`）**
- sed 幂等：仅 204 新增 `# prestartdua &  # mf936-noupdate`；去云控的 3 行注释与 proxy hook 原样保留；327 行不变；`sh -n` 通过
- 安装后 `/etc/rc` md5 = `6e2772a48b02e706d288bc83bb842b1f`
- **重启后铁证：`update.log` 仍为 1530 行**——此前每次开机 `prestartdua` 都会追加 `Begin zte_topsw_dua`，本次没有

**阶段 4：二进制改名隔离**
- `mv /bin/zte_dm /bin/prestartdua /bin/ztedm_timer` → `*.disabled`（不删除，回滚材料）
- 保守保留 `/bin/zte_topsw_dua`（recovery 依赖路径未完全验证）与 `/recovery/*`（完全未动）
- `/zfota` 无运行期投放副本（`zte_topsw_dua/ztedua.sh/tl.sh` 均不存在）
- PATH 验证 `command -v` 三者均 not found；二次重启后进程仍空、update.log 仍 1530 行

**前端配套（release_20261102_20）**
- OTA 卡片：禁用"检查更新/接受下载/延期"按钮 + "在线升级通道已随云控移除"警示（状态展示保留核对用）
- 三卡槽 UI 在该历史版本中完成：三槽按钮（当前槽高亮禁用）、分级警告、解锁弹窗补 card_key 派生规则与 shell 直写备注、守卫放宽为三槽互通（服务端权威判定）

回滚点及注意事项见[设备记录](../device.md)。

**当时的版本链**：`release_20261102_20` ← 19 ← 18 ← 17 ← 16；后续版本和设备当前状态请参见[验证记录](../verification.md)。
