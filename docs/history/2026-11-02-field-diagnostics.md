# 调研 - 新后台缺本机号码/MAC与诊断信息为空

> 历史原始记录，反映当时的状态，可能已被后续验证或代码变更修正；请以 [设备记录](../device.md)、[验证记录](../verification.md) 和当前源码为准。不要直接照搬历史恢复命令。

> 日期：2026-11-02　性质：纯调研，未修改任何代码
> 结论先行：**三处空白全部是固件源头就不返回数据，前端与 ss-api 白名单均无问题。**

## 1. 现象定位（前端依赖）

| 页面 | 字段 | 数据来源（goform cmd） |
|---|---|---|
| `DeviceInfo.vue` | 手机号码 | `msisdn` |
| `DeviceInfo.vue` / `Lan.vue` | MAC 地址 | `mac_address` |
| `System.vue` 诊断信息 | 日志模式 / 调试等级 | `syslog_mode` / `debug_level` |

- 前端取数路径正确；`ss-api.c` 读白名单（第 71、73 行）已包含 `msisdn`、`mac_address`、`syslog_mode`、`debug_level`，**不存在代理拦截**。
- 原厂 webui（`reference/firmware-web/service.js`）用的也是完全相同的 cmd 名，且 `syslog_mode,debug_level` 同样以 `multi_data=1` 查询——命令名没有写错。

## 2. 实测证据（2026-11-02 设备在线直测）

```
curl 'http://192.168.0.1/goform/goform_get_cmd_process?isTest=false&cmd=syslog_mode,debug_level,msisdn,mac_address&multi_data=1'
→ {"syslog_mode":"","debug_level":"","msisdn":"","mac_address":""}
```

四个字段固件一律返回**空串**。历史抓包（`build-artifacts/reports/debug-logs/live_pages_report.json`，真实设备）同样记录了 `"mac_address": "", "msisdn": ""`，与本次实测一致，说明**一直是空的，不是偶发**。

补充探测：`syslog_level`、`log_level`、`syslog`、`debug_mode`、`system_log` 等候选命令名同样返回空串，无替代诊断字段。

## 3. 根因分析

### 3.1 本机号码（msisdn）
- `reference/device-snapshots/nv_show.txt`（固件 nv 全量导出）中 `msisdn=` 本身就是空——固件从未写入。
- **卡是正规手机卡（非物联卡），但 SIM 卡上的 EF_MSISDN 文件就是空的**。实测记录
  （`2026-11-02-sms-test.md` §二/§4.2）：
  - `AT+CNUM` → `+CME ERROR: 22`（SIM 未存本机号码）
  - `AT+CPBS="ON"` + `AT+CPBR=1,10` → `+CME ERROR: 21`（"本机号码"电话簿为空）
- 即：**设备侧（goform 与 AT 口）都取不到本机号码**，这是 SIM 卡未写入号码所致——
  相当一部分运营商发的卡不在 EF_MSISDN 预写号码，运营商侧（HLR）知道号码，卡上没有。
- 原厂后台同样调 `msisdn`，同样显示空。
- 设备侧可行的兜底：USSD 查询（发运营商查询代码，走 goform USSD 或 AT+CUSD）、
  或由网内下行短信/用户自填。goform 的 `msisdn` 字段无解。

### 3.2 MAC 地址（mac_address）
- goform `mac_address` 是**有线 LAN MAC** 字段，MF936 是纯 Wi-Fi UFI、无以太网口，固件该字段恒为空。
- 设备真实 MAC 存在于 nv：`m_wifi_mac=901D45692A5C`（`reference/device-snapshots/nv_show.txt:314`），仅设备 shell（`/bin/nv show` 或 `ifconfig ra0`）可读，goform 未暴露。
- 原厂 LAN 页显示同一字段，同样空白。

### 3.3 诊断信息（syslog_mode / debug_level）
- nv 中不存在 `syslog_mode`、`debug_level` 键，最接近的是 `syslog_level=4`（:257）。
- goform 对这两个 cmd 返回空——本固件构建（区域版）未实现/未填充这两个查询项，原厂"诊断"页面在这台机器上同样拿不到值。

## 4. 处置建议（供后续决策，本次未实施）

1. **本机号码**：SIM 未写 EF_MSISDN，设备侧（goform/AT）均取不到；可考虑 USSD 查询或前端允许手动填写/云端记录。
2. **MAC**：若确需展示，可从设备 shell 读 `m_wifi_mac`（nv）或 `ifconfig ra0`，经 ss-api 增加 `GET /api/*` 自有端点返回；goform 路线无解。
3. **诊断信息**：nv 的 `syslog_level=4` 是唯一相关数据，但无 goform 通道；同样只能走 shell/ss-api 自有端点。短期建议前端维持"—"占位并在提示语中说明"本固件未提供"。
