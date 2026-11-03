# MF936 原厂 Web 协议参考

本文针对本项目保存的 MF936 B03 固件前端及 2026-11-02～03 的设备记录。**实测**仅指记录中的设备、测试时点与操作范围；**源码**指原厂页面或本项目代码中的行为，不能证明设备支持或每种参数组合都已验证。资料来自 [原厂接口调查](../reference/stock-web-api-investigation.md)、`reference/firmware-web/`、`src/control-service/ss-api.c`、`src/frontend-vite/` 和 `build-artifacts/reports/`。本文不包含设备密码或识别码。

## 入口与认证

| 用途 | 地址与格式 | 证据与限制 |
| --- | --- | --- |
| 原厂读取 | `GET /goform/goform_get_cmd_process?isTest=false&cmd=...` | 多字段通常加 `multi_data=1`；`ConnectionMode`、`sms_data_total`、`pbm_data_total` 等单命令在实机带此参数会返回空数据，单命令不加。 |
| 原厂写入 | `POST /goform/goform_set_cmd_process`，form-urlencoded，含 `isTest=false`、`goformId` | 常规模式；原厂也有特殊 GET 动作。HTTP 200 不代表业务成功。 |
| 新后台代理 | `:8080/goform/*` 反代设备的 `127.0.0.1:80` | 另有控制令牌和读写白名单。实际范围及编译能力开关以 [服务源码](../src/control-service/ss-api.c) 和所部署版本为准；不能将它与原厂 :80 认证混同。 |
| 本地短信 | `:8080/api/sms/*` | 是新后台自有接口，不是原厂 goform，见下文。 |

登录时先读取 `LD`，提交 `LOGIN` 的 `password=SHA256_UPPER(SHA256_UPPER(明文密码)+LD)`；会话由原厂 Cookie 维护。`cmd=loginfo` 返回 `ok` 表示已登录。实测成功登录返回 `result="0"`，错误密码返回 `"3"`。原厂源码将 `"4"` 也作为成功分支并对 `"5"` 特殊处理；两者尚未在安全测试中复现，含义不能推广。`psw_fail_num_str` 实测是**剩余次数**，错误时递减，成功后恢复；`login_lock_time` 是锁定倒计时秒数。

原厂源码中的写请求通常先读取 `RD`，计算 `AD=SHA256_UPPER(SHA256_UPPER(wa_inner_version+cr_version)+RD)`；`LOGIN`、`SET_WEB_LANGUAGE` 在源码中豁免。`LOGOUT` 实测需要 AD；不能据此推定每个动作的校验规则都已测过。`CHANGE_PASSWORD` 的 `oldPassword`、`newPassword` 各为密码的大写 SHA256，不使用 LD；实测以 `result="success"` 判成功并通过新旧密码登录验证。

既有对比记录显示原厂 goahead 为单活动会话，`stok` 绑定来源 IP，后登录会影响已有会话。代理转发源地址为 127.0.0.1，实测从代理登录得到的 stok 无法在直连 :80 重放；另有记录称从 loopback 代理的原厂读取不要求原厂 Cookie，因此新后台的控制令牌是敏感读取的重要闸门。不要把这视为对其他固件、超时和所有客户端组合的保证。

## 常用读取字段

下列名称主要来自原厂源码及新后台实现；25 组页面读命令曾分轮对比原厂与新后台，记录为 0 差异，但不意味着每个字段在所有状态下都有值。空值应视为未知；识别码、设备名、MAC 和配置内容避免写入公开日志。

| 范围 | 常见 `cmd` | 说明 |
| --- | --- | --- |
| 会话 | `LD,loginfo,psw_fail_num_str,login_lock_time,RD,wa_inner_version,cr_version` | 挑战、会话与 AD 参数。 |
| 蜂窝状态 | `signalbar,network_type,network_provider,ppp_status,simcard_roam,wan_ipaddr,ipv6_wan_ipaddr` | `ppp_status` 可见 `ppp_connected`、`ppp_connecting`、`ppp_disconnected`、`ppp_disconnecting`。 |
| 拨号设置 | `ConnectionMode` | 原厂映射结果键为 `connectionMode`、`autoConnectWhenRoaming`，与查询名不同。 |
| Wi-Fi | `SSID1,AuthMode,HideSSID,MAX_Access_num,EncrypType,wifi_cur_state,m_ssid_enable,m_SSID,m_AuthMode,m_HideSSID,m_MAX_Access_num,m_EncrypType` | 主网及访客网；`sta_count`、`m_sta_count` 为在线数，`MAX_Access_num`、`m_MAX_Access_num` 为上限。 |
| 高级/WPS | `WirelessMode,CountryCode,Channel,HT_MCS,wifi_band,wifi_11n_cap,WscModeOption,wps_mode,WPS_SSID,wifi_wps_index` | 原厂读取字段名与提交字段名不一定相同。 |
| 流量 | `realtime_tx_bytes,realtime_rx_bytes,realtime_time,realtime_tx_thrpt,realtime_rx_thrpt,monthly_tx_bytes,monthly_rx_bytes,monthly_time,date_month` | 原厂用于会话与本月统计。 |
| 流量限额 | `data_volume_limit_switch,data_volume_limit_unit,data_volume_limit_size,data_volume_alert_percent` | 单位为 `data` 或 `time`。 |
| APN | `apn_interface_version,apn_mode,apn_index,wan_apn,pdp_type,ppp_auth_mode,dns_mode,APN_config0..19,ipv6_APN_config0..19` | 部分字段含凭据；部分展示使用 `_ui` 变体。 |
| LAN | `lan_ipaddr,lan_netmask,dhcpEnabled,dhcpStart,dhcpEnd,dhcpLease_hour,mtu,tcp_mss` | 更改配置可能中断管理连接。 |
| 防火墙 | `IPPortFilterEnable,DefaultFirewallPolicy,IPPortFilterRules_0..9,IPPortFilterRulesv6_0..9,PortMapEnable,PortMapRules_0..9,upnpEnabled,DMZEnable,DMZIPAddress` | 槽位为空不代表支持任意写入。 |
| 卡与设备 | `simcard_active_slot_temp,usim_active,pin_status,pinnumber,puknumber,modem_main_state,hardware_version,wa_inner_version` | `usim_active`、`simcard_active_slot_temp` 实测需要登录才有值；SIM 状态随设备而变。 |
| OTA | `GetUpgAutoSetting,new_version_state,current_upgrade_state,update_info,upgrade_result` | 仅用于状态；项目记录的在线更新通道已禁用，当前状态仍须现场核实。 |
| 短信/USSD | `sms_data_total,sms_unread_num,sms_cmd_status_info,ussd_write_flag,ussd_data_info` | 源码有接口；该设备 goform 短信及 USSD 写操作实测被固件拒绝。 |

## 写动作与验证范围

动作名大小写敏感，`FILETER`、`V4V6` 为原厂拼写。表中“源码”表示存在相应请求构造，不意味着该操作经实机验证。各动作字段可在 `reference/firmware-web/service.js` 和新后台源码检索。

| 功能 | `goformId` 与主要字段 | 记录中的验证 |
| --- | --- | --- |
| 登录/登出/语言/改密 | `LOGIN`、`LOGOUT`、`SET_WEB_LANGUAGE {Language}`、`CHANGE_PASSWORD {oldPassword,newPassword}` | 登录、登出、语言切换和改密后还原已测。 |
| 连接 | `CONNECT_NETWORK`、`DISCONNECT_NETWORK`；观察 `ppp_status` | 两方向已测，分别读到已连接、已断开。 |
| 拨号模式 | `SET_CONNECTION_MODE {ConnectionMode,roam_setting_option}` | 源码：`auto_dial`/`manual_dial`，漫游为 `on`/`off`；不等于网络制式。 |
| 选网 | `SCAN_NETWORK`、`SET_NETWORK {NetworkNumber,Rat}`、`SET_BEARER_PREFERENCE {BearerPreference}` | 源码观察；手动扫描与选网尚未验收。扫描结束看 `m_netselect_status`；结果轮询 `m_netselect_result`，源码使用 `manual_success`/`manual_fail`。 |
| APN | `APN_PROC_EX`；`apn_action` 为 `save`、`delete`、`set_default`，带 `index` 与对应 APN 参数 | 已测试新增非生效槽位再删除；其他 PDP 和默认 APN 切换未据此证明。 |
| 快速设置 | `QUICK_SETUP`、`QUICK_SETUP_EX` | 双栈实测独立 IPv6 值虽返回成功，读回仍复用 IPv4；当前前端镜像 IPv4 设置。 |
| Wi-Fi | `SET_WIFI_INFO`、`SET_WIFI_SSID1_SETTINGS`、`SET_WIFI_SSID2_SETTINGS`、`SET_WIFI_SECURITY_INFO` | `SET_WIFI_INFO` 信道自动→6→自动已写读还原；不能推广至所有 SSID/安全设置。源码对 Wi-Fi 口令使用 Base64，APN `ppp_passwd` 不使用该编码。 |
| WPS | `WIFI_WPS_SET {WPS_SSID,wps_mode,wifi_wps_index,wps_pin}` | PBC 实测须传实际 SSID；空 SSID 被拒；未找到可用的显式停止通道，150 秒未见自动复位，重启后清除。PIN 分支未测。 |
| MAC 黑名单 | `WIFI_MAC_FILTER {ACL_mode,macFilteringMode,wifi_mac_black_list,wifi_hostname_black_list}` | 原值回写已测；源码使用 `0` 禁用、`2` 黑名单，列表以分号分隔。 |
| 休眠/覆盖/省电 | `SET_WIFI_SLEEP_INFO {sysIdleTimeToSleep}`、`SET_WIFI_COVERAGE {wifi_coverage}`、`SET_AUTO_POWER_SAVE {auto_power_save}` | 前两项已写读还原；省电字段为空，多种值被固件拒绝。 |
| 流量 | `RESET_DATA_COUNTER {option:"curr_total_month"}`、`DATA_LIMIT_SETTING` | 清零及 data 模式写读还原已测，time 模式未单测。 |
| 防火墙 | `BASIC_SETTING`、`ADD_IP_PORT_FILETER_V4V6`、`DEL_IP_PORT_FILETER_V4V6`、`ADD_PORT_MAP`、`DEL_PORT_MAP`、`UPNP_SETTING`、`DMZ_SETTING`、`FW_SYS` | IPv4 过滤增删、端口映射增删及其余列出动作曾写读还原；IPv6 过滤多种字段组合均被固件拒绝。实测 `ip_version` 使用小写 `ipv4`/`ipv6`，大写 `IPv4` 被拒。 |
| LAN | `DHCP_SETTING {lanIp,lanNetmask,lanDhcpType,dhcpStart,dhcpEnd,dhcpLease,dhcp_reboot_flag}`；`SET_DEVICE_MTU {mtu,tcp_mss}` | MTU/MSS 写读还原已测；DHCP 写入未单测。 |
| SIM | `SIM_SWITCH_SIMCARD {card_index}`、`SIM_UNLOCK_SIMCARD_SLOT {card_key}` | 实机槽 0 为实体卡、1/2 为板载贴片；从 1 切回 0 后整机重启并注册成功。当前服务源码仅允许通过新后台切到 `0`；该限制不能推及原厂接口。按逆向推导的解锁码曾被拒，不能当作验证通过。 |
| 设备管理 | `REBOOT_DEVICE`、`SHUTDOWN_DEVICE`、`RESTORE_FACTORY_SETTINGS`、`EDIT_HOSTNAME {mac,hostname}` | 重启两次并观察到服务恢复；关机、恢复出厂未验收。无在线客户端，主机名写测试跳过。 |
| PIN/PUK | `ENTER_PIN`、`ENTER_PUK`、`ENABLE_PIN`、`DISABLE_PIN` | 源码存在；相关写入未在主力卡测试。 |
| 隐藏功能 | `SEND_SMS`、`SAVE_SMS`、`DELETE_SMS`、`SET_MSG_READ`、`USSD_PROCESS`、电话簿/STK、SD/DLNA、中继等 | 本机实测上述短信及 USSD 的部分动作返回 `failure`；电话簿/STK 等不能因页面存在就断定可用，SD 无卡未测。新后台 L2 放行取决于编译开关。 |

## 数据格式与枚举

以下除明确指出实测外属于源码观察，应以固件实际返回和写后读回为准：

- 语言 `zh-cn`、`en`；数据限额单位 `data`、`time`。数据模式 `data_volume_limit_size` 形如 `数值_倍率`，倍率 `1`、`1024`、`1048576` 分别对应 MB、GB、TB；时间模式是小时数字。data 模式曾实测，time 模式未单测。
- Wi-Fi 认证模式为 `OPEN`、`WPA2PSK`、`WPAPSKWPA2PSK`；原厂页面把加密 `cipher` 的 TKIP/AES/其他映射为 `0/1/2`。自动信道提交 `0`。
- 原厂 APN 槽位数据使用 `||` 和 `($)` 分隔：槽内 `[0]` profile、`[1]` APN、`[4]` 认证、`[5]` 用户名、`[6]` 密码、`[7]` PDP、`[10..12]` DNS 模式及两台 DNS；不同固件格式仍需确认。
- 过滤规则读取有 12 个逗号字段：源 IP、保留、源端口起止、目的 IP、保留、目的端口起止、协议数字、动作、备注、MAC。协议数字 `1/2/3/4/5` 对应 TCP/UDP/TCP+UDP/ICMP/ALL；单条规则动作 `1` 为 Accept。删除 ID 是末尾带分号的列表，IPv4 使用 `delete_id`，IPv6 使用 `delete_id_v6`，后者发送槽位 0–9。
- **默认防火墙策略与单条规则动作不是同一枚举**：项目原厂模板复核记录为默认策略 `0=允许，1=拒绝`；旧资料曾写反，不应混用。端口映射读回实测格式为 `ip,sourcePort,destPort,protocol数字,comment`。
- `RESET_DATA_COUNTER` 的当月流量选项为 `curr_total_month`；休眠源码选项为 `-1,5,10,20,30,60,120` 分钟。
- 修改返回值依动作不同：多数写入使用 `result="success"`，登录使用数字字符串，异步动作需读状态。原厂某些 Wi-Fi 逻辑会合成成功回调，因此写后读回及功能验证比 HTTP 200 更可靠。

## 新后台短信接口

该设备 goform 层实测拒绝短信写动作；基带 AT 通路曾实测发送成功，并收到 `+CMT`。新后台使用设备本地 `/dev/rpm1` 的 AT 引擎，而非原厂短信接口。现有源码提供受控制令牌保护的 `GET /api/sms/list`、`GET /api/sms/unread`、`POST /api/sms/send`、`POST /api/sms/delete`；参数、响应和存储行为以 [AT 引擎源码](../src/control-service/at_sms.c) 和 [服务源码](../src/control-service/ss-api.c) 为准。引擎不可用时其他后台功能仍可用；发送气泡可能仅保存在浏览器侧，不能当作设备已保存的已发记录。长短信及各种编码、断网场景不能仅凭基本收发测试视为全部验证。
