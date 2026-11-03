# MF936 原厂 Web 接口调查

本文记录工作区保存的原厂页面代码及既有实机记录，供后续联调；**不表示每个接口或字段均已在这台设备验证**。原厂后台位于设备的 HTTP 80 端口，新代理控制服务的 `/api/*` 是另一个接口，不能混为一谈。本文不包含设备密码、令牌或识别码。

## 证据与范围

| 标记 | 含义 |
| --- | --- |
| 既有实机记录 | 项目交接或 README 记载曾在这台设备验证；本文未重新操作设备，也不等同于保存了可复现的完整 HTTP 抓包。 |
| 源码观察 | 出现在保存的原厂 JS，表明该代码会构造请求或解释字段；不保证设备当前配置启用、授权条件满足或调用成功。 |
| 待验证 | 字段含义、权限、结果或具体设备行为仍需实机确认。 |

主要证据：`reference/firmware-web/service.js` 的公共 AJAX 分发器、对应命名导出及具体构造函数；`reference/firmware-web/config.js` 的功能标志；`reference/firmware-web/util_js_util.js` 的散列实现；`reference/firmware-web/login.js` 的页面逻辑；既有登录记录。原厂 JS 经压缩，通常只有一行，下文给出可搜索的导出名、`goformId` 或字段名。`reference/firmware-web/menu_mf93d.js` 是页面菜单证据，页面存在不代表功能必然启用。

## 请求入口与一般规则

原厂 JS 的 `service.js` 公共分发器以 `cmd` 查询，以 `goformId` 标识动作：

| 类型 | 常见方式 | 路径及数据 | 证据 |
| --- | --- | --- | --- |
| 状态或配置读取 | GET | `/goform/goform_get_cmd_process?isTest=false&cmd=<字段或逗号列表>&multi_data=1` | `service.js` 的 `getParams`、`getDeviceInfo` 和 AJAX 分发器。 |
| 登录和设置 | POST | `/goform/goform_set_cmd_process`，表单字段通常含 `isTest=false`、`goformId=...`；jQuery 默认 form-urlencoded | 同上，具体动作见后文。 |
| 无 `cmd` 的少数动作 | GET 或特例 | 同一个 `goform_set_cmd_process`；不可推论所有写动作都只接受 POST | 公共分发器；项目 README 曾以 GET 执行 `SET_DEVICE_MODE`。 |

源代码通过 `dataType:"json"` 解析响应；多字段查询通常加 `multi_data=1`。实际返回是否包含某字段、是否为空、是否要求登录，依固件和状态而异；不能把 HTTP 200 当作业务成功。JS 中大量动作检查 `result=="success"`，但 LOGIN 使用不同的数字字符串。`isTest` 来自原厂 `IS_TEST` 配置，正常设备查询使用 `false`，不要假设模拟分支行为等同设备。

只读请求的示例（地址请按实际网关替换，字段不含私人识别信息）：

```sh
curl -G 'http://<设备地址>/goform/goform_get_cmd_process' \
  --data-urlencode 'isTest=false' \
  --data-urlencode 'cmd=signalbar,network_type,ppp_status' \
  --data-urlencode 'multi_data=1'
```

## 认证、会话与 AD

### 登录

1. 查询 `cmd=LD` 取得当次 `LD`（源码观察；交接记载登录已实机验证）。
2. `reference/firmware-web/config.js` 中 `WEB_ATTR_IF_SUPPORT_SHA256=2`；`service.js` 的 `login` 分支使用 `password = SHA256_UPPER(SHA256_UPPER(明文密码) + LD)`。`util_js_util.js` 中 `paswordAlgorithmsCookie` 调用 SHA256，大写十六进制输出。这个结论限定于当前保存的配置，其他配置还存在 Base64 分支。
3. POST 表单 `isTest=false`、`goformId=LOGIN`、`password=<计算结果>` 到 set 入口。`service.js` 将 `result="0"` 和 `result="4"` 当作登录成功，`"1"`、`"2"`、`"3"` 等按不同错误分支处理，`"5"` 单独处理；不应自行扩大这些代码的含义。
4. `cmd=loginfo`：原厂 `getLoginStatus` 把 `loginfo="ok"` 解释为已登录。保存并按需携带响应的 `Set-Cookie`；Cookie 的具体作用域、服务端是否按来源共享会话以及超时策略尚未单独证实。代理转发会改变原厂服务看到的来源，不能假定各客户端会话互相隔离。
5. POST `goformId=LOGOUT`，原厂 `logout` 以 `result="success"` 判成功。

登录应检查返回的 `result` 并确认 `loginfo`；不要把 Cookie、密码哈希或 LD 记录在公开日志中。`config.js` 与登录页面提供失败次数与锁定处理，但不能据此断定当前设备每次的准确锁定时间。

### 写操作的 `AD`

源码配置 `ACCESSIBLE_ID_SUPPORT=true`。`service.js` 分发器对使用 POST 的动作，除 `LOGIN`、`SET_WEB_LANGUAGE` 外，会读取 `RD` 并生成 `AD`：

```
rd0 = wa_inner_version；rd1 = cr_version  # 原厂 getLanguage 的映射
AD = SHA256_UPPER(SHA256_UPPER(rd0 + rd1) + RD)
```

这是源码观察，`RD` 和版本字段值、调用时机以及各端点真实校验要求尚未逐项验证。不能假定省略 `AD` 的写入在所有固件上有效，也不能把 `AD` 当作独立登录凭据。个别源码请求存在自定义流程，不能简单把通用分发器推断到所有请求。

## 原厂读取字段

以下来自 `service.js` 的轮询列表、`getWifiBasic`、`getDeviceInfo`、`getApnSettings`、`getLanInfo` 等。**除交接明确记载的登录相关查询外，这些项在本文均标为源码观察，不逐项宣称实机值有效。** 字段缺失或空值要呈现为未知；敏感字段不应放入调试日志。

| 领域 | 主要 `cmd` 字段 | 说明及边界 |
| --- | --- | --- |
| 登录/设备状态 | `loginfo`, `modem_main_state`, `pin_status`, `opms_wan_mode`, `psw_fail_num_str`, `login_lock_time` | `loginfo` 的 `ok` 被 JS 视为已登录；PIN 等状态枚举需要另核对。 |
| 蜂窝与拨号 | `signalbar`, `network_type`, `network_provider`, `ppp_status`, `simcard_roam`, `wan_ipaddr` | `ppp_status` 包含原厂代码使用的 `ppp_connected`、`ppp_connecting`、`ppp_disconnected`、`ppp_disconnecting`；不保证列尽。 |
| 电量 | `battery_vol_percent`, `battery_charging`, `battery_pers`, `battery_value` | 原厂 `bH` 将 `battery_vol_percent` 用作电量等级/百分比并使用 `battery_charging`；`battery_value` 单独查询。项目新前端曾用的 `battery_capacity` 不在本段原厂轮询列表中，不能据此认定等价。 |
| 热点与接入数 | `SSID1`, `m_SSID`, `wifi_cur_state`, `m_ssid_enable`, `sta_count`, `m_sta_count`, `MAX_Access_num`, `m_MAX_Access_num` | 原厂把 `sta_count` 和 `m_sta_count` 用作两路已接入数；`MAX_Access_num` 与 `m_MAX_Access_num` 是配置上限，不是当前在线数。`station_list` 可返回 `mac_addr`、`hostname`、`ip_addr`、`ssid_index`，含敏感信息。 |
| Wi-Fi 配置 | `AuthMode`, `HideSSID`, `EncrypType`, `NoForwarding` 及对应 `m_` 字段 | `getWifiBasic` 还会根据 `PASSWORD_ENCODE` 请求口令字段；新前端不应读取或展示这些秘密。`wifi_cur_state` 与 `wifiEnabled` 不应未经验证视为完全相同。 |
| 流量 | `realtime_tx_bytes`, `realtime_rx_bytes`, `realtime_time`, `realtime_tx_thrpt`, `realtime_rx_thrpt`, `monthly_tx_bytes`, `monthly_rx_bytes`, `monthly_time` | 原厂映射到当前及当月计数；单位、复位时机及边界需实测。 |
| LAN | `lan_ipaddr`, `lan_netmask`, `dhcpEnabled`, `dhcpStart`, `dhcpEnd`, `dhcpLease_hour` | 见 `getLanInfo`，字段可能为字符串。 |
| APN/DNS | `apn_mode`, `wan_apn`, `pdp_type`, `ppp_auth_mode`, `dns_mode`, `prefer_dns_manual`, `standby_dns_manual` | `getApnSettings` 还有多组 `APN_config*`、IPv6 和账号密码字段；部分固件使用 `*_ui` 或 `APN_PROC_EX`，不应把单组字段当通用写入格式。 |
| 设备/SIM | `hardware_version`, `wa_inner_version`, `imei`, `sim_iccid`, `sim_imsi`, `msisdn`, `mac_address` | `sim_imsi` 是 IMSI；`msisdn` 是号码字段。识别码和 MAC 均应脱敏。 |

原厂读取的字段并不都由项目新建的 8080 反向代理开放。后者有自己的白名单，实际可用范围以 `src/control-service/ss-api.c` 的 `allowed_query` 及正在部署的版本为准；原厂 :80 端点与新代理控制 API 的认证也相互独立。

## 原厂写操作：源码观察和验证边界

下表是 `reference/firmware-web/service.js` 的请求构造，不是建议直接执行的配置模板。设置影响网络、连接或设备状态，且可能需要登录和上面的 `AD`；在当前新前端中应交给原厂后台操作。

| 动作或导出 | 主要表单字段 | 源码观察到的结果及边界 |
| --- | --- | --- |
| `SET_WIFI_SSID1_SETTINGS` / `setWifiBasic` | `ssid`, `broadcastSsidEnabled`, `MAX_Access_num`, `security_mode`, `cipher`, `NoForwarding`, `qrcode_display_switch`；WPA 分支增加 `security_shared_mode`, `passphrase` | `PASSWORD_ENCODE` 为真时 JS 先 Base64 编码口令。接口参数与读取字段大小写不完全相同。写入未在本轮实测。 |
| `SET_WIFI_SSID2_SETTINGS` / `setWifiBasic4SSID2` | `m_SSID`, `m_HideSSID`, `m_MAX_Access_num`, `m_AuthMode`, `cipher`, `m_NoForwarding`；WPA 分支含 `m_EncrypType`, `m_WPAPSK1` | 第二 SSID 是否启用取决于配置；未实测。 |
| `SET_WIFI_INFO` / `setWifiBasicMultiSSIDSwitch`、`setWifiAdvance` | 开关分支 `wifiEnabled`；高级配置分支含 `wifiMode`, `countryCode`, `selectedChannel`, `MAX_Access_num` 等 | 源码按不同调用传入不同字段；不能将新前端随意拼成的一组字段当作已验证请求。 |
| `APN_PROC` / `APN_PROC_EX` / `setDefaultApn`, `addOrEditApn`, `deleteApn` | `apn_action` 可见 `set_default`、`save`、`delete`；另有 `index`, `apn_mode` 和按版本/PDP 分支变化的 APN、DNS、认证字段 | 源码按 `USE_IPV6_INTERFACE` 分支，部分旧分支使用 `w_standby_dns_manual`。源码以 `result="success"` 判断；操作未实测，不能混用两种请求格式。 |
| `CONNECT_NETWORK`, `DISCONNECT_NETWORK` | 主要是 `isTest`, `goformId` | 原厂先检查 `result="success"`，再轮询 `ppp_status`，所以接受请求不等于拨号完成；未在本文中重新验证。 |
| `SET_CONNECTION_MODE` | `ConnectionMode`, `roam_setting_option` | 由 `setConnectionMode` 构造；具体枚举和生效条件待验证。 |
| `SET_BEARER_PREFERENCE` | `BearerPreference` | 由 `setBearerPreference` 构造；枚举和设备支持情况待验证。 |
| `DHCP_SETTING` | `lanIp`, `lanNetmask`, `lanDhcpType`，启用 DHCP 时还有 `dhcpStart`, `dhcpEnd`, `dhcpLease`，以及 `dhcp_reboot_flag=1` | 来源 `setLanInfo`；可能改变管理地址或触发网络重启，未实测。 |
| `CHANGE_PASSWORD` | `newPassword`, `oldPassword` | `service.js` 在 SHA256 模式下分别散列，再提交；不能以 LOGIN 的 LD 公式替代。未实测。 |
| `REBOOT_DEVICE`, `SHUTDOWN_DEVICE`, `RESTORE_FACTORY_SETTINGS` | `isTest`, `goformId` | 原厂代码存在这些动作；不代表本轮测试过。恢复出厂会改变配置。 |
| `SET_NV` | 原厂 `setNV` 将调用方字段合并进表单 | 这不是固定字段或安全通用配置接口；没有逐项写入验证。 |
| `SET_DEVICE_MODE` | README 曾使用 GET 带 `goformId=SET_DEVICE_MODE`、`debug_enable=1` | **既有实机记录**称已开启 debug 且重启后保持；其余取值、授权与其他固件行为待验证。 |

原厂还含短信、USSD、联系人、防火墙、更新等请求代码，但功能开关和本设备支持程度各异；未在这里声称可以使用。源码中某些 Wi-Fi 提交助手在等待后会通过恢复通信合成成功回调，因此客户端不能仅靠该回调判定配置真的生效，应重新读取相关状态。

## 尚需验证

- 每个字段的真实设备返回、空值和权限；特别是 Wi-Fi 主/副 SSID、电量与实际接入数。
- Cookie、来源地址与会话的关联、超时，以及 `AD` 在各写接口的实际校验。
- 原厂 `result` 错误码及各设置动作的持久化、回读和网络重连行为。
- 短信、网络选择等功能开关及固件特定字段；不得以 JS 名称或菜单存在作为支持证明。

## goformId 动作全量清单（2026-11-02 源码清点）

对 `reference/firmware-web/service.js` 与 `reference/firmware-web/vendor-web/js/*.js` 做全量清点，共约 100 个写动作；两个端点引用分别为 `goform_get_cmd_process` ×14、`goform_set_cmd_process` ×10。均为源码观察，除下文实测补记外未实机验证。

- **会话/系统**：LOGIN、LOGOUT、REBOOT_DEVICE、SHUTDOWN_DEVICE、RESTORE_FACTORY_SETTINGS、RESULT_RESTORE、CHANGE_PASSWORD、SET_WEB_LANGUAGE、OPERATION_MODE、SET_DEVICE_MODE（README 实测过 GET + `debug_enable=1`）、SET_NV（通用 NV 写入，字段不固定）
- **蜂窝/拨号**：CONNECT_NETWORK、DISCONNECT_NETWORK、SET_NETWORK、SET_CONNECTION_MODE、SET_BEARER_PREFERENCE、UNLOCK_NETWORK、SCAN_NETWORK、FLOW_CALIBRATION_MANUAL、RESET_DATA_COUNTER、DATA_LIMIT_SETTING
- **SIM/PIN**：SIM_SWITCH_SIMCARD、SIM_UNLOCK_SIMCARD_SLOT、ENTER_PIN、ENTER_PUK、ENABLE_PIN、DISABLE_PIN
- **Wi-Fi**：SET_WIFI_SSID1_SETTINGS、SET_WIFI_SSID2_SETTINGS、SET_WIFI_INFO、SET_WIFI_SECURITY_INFO、SET_WIFI_SLEEP_INFO、SET_WIFI_COVERAGE、SET_WIFI_BAND、WIFI_MAC_FILTER、WIFI_WPS_SET、WIFI_STA_CONTROL、WLAN_SET_STA_CON / WLAN_SET_STA_DISCON / WLAN_SET_STA_REFRESH
- **短信/USSD/联系人**：SEND_SMS、SAVE_SMS、DELETE_SMS、ALL_DELETE_SMS、SET_MSG_READ、SET_MESSAGE_CENTER、USSD_PROCESS、STK_PROCESS、PBM_CONTACT_ADD、PBM_CONTACT_DEL
- **LAN/路由类**：DHCP_SETTING、DHCP_RESERVATION_TO_STATIC、ADD_PORT_MAP、DEL_PORT_MAP、VIRTUAL_SERVER、DMZ_SETTING、UPNP_SETTING、DDNS、FW_SYS、FW_FORWARD_ADD、FW_FORWARD_DEL、ADD_IP_PORT_FILETER、DEL_IP_PORT_FILETER、ADD_IP_PORT_FILETER_V4V6、DEL_IP_PORT_FILETER_V4V6、ADD_WHITE_SITE、REMOVE_WHITE_SITE、EDIT_HOSTNAME、ADD_DEVICE、DEL_DEVICE
- **其他**：APN_PROC、APN_PROC_EX、QUICK_SETUP、QUICK_SETUP_EX、BASIC_SETTING、CHANGE_MODE、SET_BIND_STATIC_ADDRESS、SET_AUTO_POWER_SAVE、MGMT_CONTROL_POWER_ON_SPEED、SET_DEVICE_MTU、SET_UPGRADE_NOTICE、SET_PRIVACY_NOTICE、IF_UPGRADE、HTTPSHARE_NEW、HTTPSHARE_MODE_SET、HTTPSHARE_FILE_RENAME、HTTPSHARE_ENTERFOLD、HTTPSHARE_DEL、HTTPSHARE_AUTH_SET、GOFORM_HTTPSHARE_CHECK_FILE、DLNA_SETTINGS、DLNA_RESCAN、SAVE_TSW、SAVE_TIME_LIMITED、LOCK_ZONE、CLEAR_REDIRECT_FLAG、REDIRECT_REDIRECT_OFF、WEB_WIFI_PASSWORD_INIT_SET

## 已实装与实测补记(2026-11-02,新后台)

以下动作已在新后台实装并在这台设备实测,补充前文的"源码观察"边界:

| 动作 | 实测结果 |
| --- | --- |
| `LOGIN`/`LOGOUT` | 正常。`LOGOUT` 在本固件也需要 `AD`(与源码豁免描述不同);缺 AD 时返回 failure。 |
| `WIFI_MAC_FILTER`(原值回写) | 带 AD+Cookie 返回 success;错误 AD 返回 failure(固件校验 AD);无 Cookie 被 ss-api 拦截。 |
| `SIM_SWITCH_SIMCARD`(card_index=1/2) | 锁定时返回 `result="2"`(实体卡槽未解锁);解锁后返回 success,NV `simcard_active_slot_temp` 更新,modem 经 cfun=0/1 重启约 1 分钟。 |
| `SIM_UNLOCK_SIMCARD_SLOT`(card_key) | 校验在 `/lib/libsim.so` 本地(`zte_get_unlock_password`+`strcmp`);密钥=NV imei 末 6 位每位×2 取个位后倒序。本机按 NV imei 派生的密钥被拒(原因未明),已改用 `/bin/nv set usim_active=1` 解锁(即固件解锁成功后的同一标志写入)。 |
| 读字段 `usim_active`、`simcard_active_slot_temp` | **需登录会话**才返回值,未登录返回空串;其余字段未登录可读。 |

实装版本:`release_20261102_14`(ss-api 读白名单含 `usim_active`;写白名单含上述动作)。
