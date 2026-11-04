<script setup>
import { ref, computed, onMounted } from 'vue'
import { NSwitch, NInput, NInputNumber, NSelect, NButton, NTag, NCard, NSpace, NGrid, NGi, NForm, NFormItem, NAlert, NDescriptions, NDescriptionsItem, NTabs, NTabPane, useMessage, useDialog } from 'naive-ui'
import { api, b64e, b64d, MOCK } from '../api'
import { countries, channelsForCountry } from '../wifi-channels'
import { validSsid, validWpaPassphrase, hasWifiAdvancedState, aclSnapshotChanged } from '../wifi-validation'
const message = useMessage()
const dialog = useDialog()

const BASIC_CMDS = 'wifiEnabled,wifi_cur_state,m_ssid_enable,SSID1,HideSSID,AuthMode,EncrypType,NoForwarding,MAX_Access_num,wifi_attr_max_station_number,qrcode_display_switch,m_SSID,m_HideSSID,m_AuthMode,m_EncrypType,m_NoForwarding,m_MAX_Access_num,m_qrcode_display_switch,WirelessMode,CountryCode,Channel,HT_MCS,wifi_band,wifi_11n_cap,wifi_wps_index,WscModeOption,wps_mode,ACL_mode,wifi_mac_black_list,wifi_hostname_black_list'
const d = ref({})
const loading = ref(false)
const busy = ref(false)
/* ACL 快照：保存黑名单前与设备当前值比对，防止旧快照覆盖其他会话的改动（#18） */
const aclSnapshot = ref({ mode: '0', macs: '' })

/* 密码只驻留于页面内存。 */
const s1 = ref({ ssid: '', hide: '0', station: 16, auth: 'WPA2PSK', pass: '' })
/* 访客网络表单 */
const s2 = ref({ ssid: '', hide: '0', station: 8, auth: 'WPA2PSK', pass: '' })
const adv = ref({ channel: '', country: '', mode: '', bandwidth: '' })
const wps = ref({ index:'1', mode:'PBC', pin:'' })
const acl = ref({ on: '0', macs: '' })
const authOpts = [
  { label: 'WPA2-PSK (推荐)', value: 'WPA2PSK' },
  { label: 'WPA/WPA2 混合', value: 'WPAPSKWPA2PSK' },
  { label: '开放 (无加密)', value: 'OPEN' }
]
const cipher = auth => auth === 'WPA2PSK' ? '1' : '2'
const isWpa = a => a === 'WPA2PSK' || a === 'WPAPSKWPA2PSK'
const channelOpts = computed(() => [{ label: '自动', value: 'Auto' }, ...channelsForCountry(adv.value.country).map(v => ({ label: v, value: v }))])
const countryOpts = countries.map(v => ({ label: v, value: v }))

const load = async () => {
  loading.value = true
  try {
    if (MOCK) {
      d.value = { wifiEnabled: '1', wifi_cur_state: '1', m_ssid_enable: '1', SSID1: '演示热点', HideSSID: '0', AuthMode: 'WPA2PSK', EncrypType: 'AES', NoForwarding: '0', MAX_Access_num: '16', wifi_attr_max_station_number: '16', qrcode_display_switch: '0', m_SSID: '演示访客', m_HideSSID: '0', m_AuthMode: 'WPA2PSK', m_EncrypType: 'AES', m_NoForwarding: '0', m_MAX_Access_num: '8', m_qrcode_display_switch: '0', WirelessMode: '6', CountryCode: 'CN', Channel: 'Auto', HT_MCS: '33', wifi_band: '2.4G', wifi_11n_cap: '1', wifi_wps_index: '0', WscModeOption: '7', wps_mode: 'PBC', ACL_mode: '0', wifi_mac_black_list: '', wifi_hostname_black_list: '' }
    } else {
      d.value = await api.status(BASIC_CMDS)
    }
    let secrets = {}
    if (!MOCK) { try { secrets = await api.status('WPAPSK1_encode,m_WPAPSK1_encode') } catch { message.warning('无法读取 Wi-Fi 密码，保存时请输入密码') } }
    const decode = v => { try { return v ? b64d(v) : '' } catch { return '' } }
    s1.value = { ssid: d.value.SSID1 || '', hide: d.value.HideSSID === '1' ? '1' : '0', station: Number(d.value.MAX_Access_num) || 16, auth: d.value.AuthMode || 'WPA2PSK', pass: decode(secrets.WPAPSK1_encode) }
    s2.value = { ssid: d.value.m_SSID || '', hide: d.value.m_HideSSID === '1' ? '1' : '0', station: Number(d.value.m_MAX_Access_num) || 8, auth: d.value.m_AuthMode || 'WPA2PSK', pass: decode(secrets.m_WPAPSK1_encode) }
    adv.value = { channel: d.value.Channel === '0' ? 'Auto' : String(d.value.Channel ?? ''), country: String(d.value.CountryCode ?? '').toUpperCase(), mode: String(d.value.WirelessMode ?? ''), bandwidth: String(d.value.wifi_11n_cap ?? '') }
    acl.value = { on: d.value.ACL_mode === '2' ? '2' : '0', macs: String(d.value.wifi_mac_black_list || '') }
    aclSnapshot.value = { mode: d.value.ACL_mode === '2' ? '2' : '0', macs: String(d.value.wifi_mac_black_list || '') }
    return true
  } catch (e) { message.error(e.message || '读取 WiFi 设置失败'); return false }
  finally { loading.value = false }
}
onMounted(load)

/* SET_WIFI_INFO:关仅发 wifiEnabled;开需带基本字段(不含密码) */
const toggleWifi = async v => {
  if (MOCK) return message.info('演示模式：未写入设备')
  const run = async () => {
    busy.value = true
    try {
      const fields = v === '0'
        ? { wifiEnabled: '0' }
        : { wifiEnabled: '1', wifiMode: d.value.WirelessMode, countryCode: d.value.CountryCode, MAX_Access_num: d.value.MAX_Access_num, m_MAX_Access_num: d.value.m_MAX_Access_num, wifi_band: d.value.wifi_band === 'a' ? 'a' : 'b', selectedChannel: d.value.Channel === 'Auto' ? '0' : d.value.Channel, abg_rate: d.value.HT_MCS, wifi_11n_cap: d.value.wifi_11n_cap }
      const result = await api.write({ goformId: 'SET_WIFI_INFO', ...fields })
      if (result?.result !== 'success') throw new Error('设备未确认 WLAN 设置')
      if (!await load()) throw new Error('设备已响应，但无法读回 WLAN 状态')
      if (d.value.wifiEnabled === v) message.success(v === '1' ? 'WLAN 已开启' : 'WLAN 已关闭')
      else message.warning('设备返回状态与预期不符，请刷新确认')
    } catch (e) {
      message.error((e.message || '操作失败') + (v === '1' ? '；开启失败时可到原厂后台操作' : ''))
    } finally { busy.value = false }
  }
  if (v === '0') dialog.warning({ title: '关闭 WLAN', content: '所有通过 Wi-Fi 连接的设备（包括本机访问）都会断开，确定关闭？', positiveText: '关闭', negativeText: '取消', onPositiveClick: run })
  else run()
}

const toggleGuest = v => {
  if (MOCK) return message.info('演示模式：未写入设备')
  return dialog.warning({
  title: v === '1' ? '开启访客网络' : '关闭访客网络',
  content: '更改访客网络可能中断无线连接，确定继续？', positiveText:'确定', negativeText:'取消',
  onPositiveClick: async () => {
    busy.value = true
    try {
      const current = await api.status('wifi_cur_state,WscModeOption')
      if (current.wifi_cur_state !== '1' || current.WscModeOption == null || current.WscModeOption === '') throw new Error('无线或 WPS 状态不可用')
      if (current.WscModeOption === '1') throw new Error('WPS 开启时无法更改访客网络')
      const r = await api.write({ goformId:'SET_WIFI_INFO', m_ssid_enable:v, wifiEnabled:current.wifi_cur_state })
      if (r.result !== 'success') throw new Error('设备未确认请求')
      if (!await load()) throw new Error('设备已响应，但无法读回访客网络状态')
      if (d.value.m_ssid_enable !== v) message.warning('访客网络读回状态不一致')
      else message.success('访客网络状态已回读确认')
    } catch(e) { message.error(e.message || '设置失败') } finally { busy.value = false }
  }
})
}

// 表单中未暴露的值须来自设备；若初始读取不完整，不以表单默认值提交。
const readBasicForWrite = async guest => {
  const keys = guest
    ? ['m_SSID', 'm_HideSSID', 'm_MAX_Access_num', 'm_AuthMode', 'm_EncrypType', 'm_NoForwarding']
    : ['SSID1', 'HideSSID', 'MAX_Access_num', 'AuthMode', 'EncrypType', 'NoForwarding']
  const optional = guest ? 'm_qrcode_display_switch' : 'qrcode_display_switch'
  const missing = (obj, key) => obj[key] == null || String(obj[key]) === ''
  const required = [...keys, 'WscModeOption']
  const state = MOCK ? { ...d.value } : await api.status([...required, optional].join(','))
  // Some firmware multi_data responses omit fields even when the individual
  // goform command can read them. Retry only omitted fields before aborting.
  if (!MOCK) {
    const absent = required.filter(key => missing(state, key))
    if (absent.length) {
      const recovered = await Promise.all(absent.map(key => api.status(key).catch(() => ({}))))
      absent.forEach((key, index) => {
        if (!missing(recovered[index], key)) state[key] = recovered[index][key]
      })
    }
    // QR-code display is unrelated to the editable SSID fields and may not
    // exist in this firmware's response. Read it when available so it can be
    // preserved, but never block an SSID save on this optional value.
    if (missing(state, optional)) {
      try {
        const recovered = await api.status(optional)
        if (!missing(recovered, optional)) state[optional] = recovered[optional]
      } catch { /* omit the optional field from the write payload */ }
    }
  }
  const absent = required.filter(key => missing(state, key))
  if (absent.length) throw new Error(`无线设置仍无法确认（${absent.join(', ')}），已取消保存；请刷新后重试`)
  if (String(state.WscModeOption) === '1') throw new Error('WPS 开启时不能修改无线设置')
  return state
}

const saveS1 = async () => {
  if (MOCK) return message.info('演示模式：未写入设备')
  const f = s1.value
  if (!validSsid(f.ssid)) { message.error('SSID 不能为空，且 UTF-8 编码不能超过 32 字节或包含控制字符'); return }
  if (!authOpts.some(x => x.value === f.auth) || !Number.isInteger(f.station) || f.station < 1 || !['0', '1'].includes(f.hide)) { message.error('无线设置无效，请刷新后重试'); return }
  if (isWpa(f.auth) && !validWpaPassphrase(f.pass)) { message.error('WPA 密码须为 8–63 位可打印 ASCII 字符'); return }
  const run = async () => {
    busy.value = true
    try {
      const current = await readBasicForWrite(false)
      // The modem's HideSSID value is already the inverse of “broadcast”:
      // 0 = broadcast enabled, 1 = hidden. The stock form forwards it as-is.
      const body = { goformId: 'SET_WIFI_SSID1_SETTINGS', ssid: f.ssid.trim(), broadcastSsidEnabled: f.hide, MAX_Access_num: String(f.station), security_mode: f.auth, cipher: cipher(f.auth), NoForwarding: current.NoForwarding }
      if (current.qrcode_display_switch != null && String(current.qrcode_display_switch) !== '') body.qrcode_display_switch = current.qrcode_display_switch
      if (isWpa(f.auth)) { body.security_shared_mode = cipher(f.auth); body.passphrase = b64e(f.pass) }
      else body.security_shared_mode = 'NONE'
      const result = await api.write(body)
      if (result.result !== 'success') throw new Error('设备未确认保存')
      const expected = { ...f }
      if (!await load()) throw new Error('设备已响应，但无法读回主网络设置')
      const mismatches = []
      if (s1.value.ssid !== expected.ssid.trim()) mismatches.push('SSID')
      if (s1.value.hide !== expected.hide) mismatches.push('隐藏网络')
      if (s1.value.station !== expected.station) mismatches.push('最大接入数')
      if (s1.value.auth !== expected.auth) mismatches.push('加密方式')
      if (isWpa(expected.auth) && s1.value.pass !== expected.pass) mismatches.push('WPA 密码')
      if (mismatches.length) message.warning(`主网络读回不一致：${mismatches.join('、')}；请核对设备实际状态`)
      else message.success('主网络已保存并回读确认')
    } catch (e) { message.error(e.message || '保存失败') } finally { busy.value = false }
  }
  dialog.warning({ title: '修改主网络', content: '修改后所有已连接设备可能需要重新输入密码连接，确定保存？', positiveText: '保存', negativeText: '取消', onPositiveClick: run })
}

const saveS2 = async () => {
  if (MOCK) return message.info('演示模式：未写入设备')
  const f = s2.value
  if (!validSsid(f.ssid)) { message.error('访客 SSID 不能为空，且 UTF-8 编码不能超过 32 字节或包含控制字符'); return }
  if (!authOpts.some(x => x.value === f.auth) || !Number.isInteger(f.station) || f.station < 1 || !['0', '1'].includes(f.hide)) { message.error('无线设置无效，请刷新后重试'); return }
  if (isWpa(f.auth) && !validWpaPassphrase(f.pass)) { message.error('WPA 密码须为 8–63 位可打印 ASCII 字符'); return }
  busy.value = true
  try {
    const current = await readBasicForWrite(true)
    const body = { goformId: 'SET_WIFI_SSID2_SETTINGS', m_SSID: f.ssid.trim(), m_HideSSID: f.hide, m_MAX_Access_num: String(f.station), m_AuthMode: f.auth, cipher: cipher(f.auth), m_NoForwarding: current.m_NoForwarding }
    if (current.m_qrcode_display_switch != null && String(current.m_qrcode_display_switch) !== '') body.m_qrcode_display_switch = current.m_qrcode_display_switch
    if (isWpa(f.auth)) { body.m_EncrypType = cipher(f.auth); body.m_WPAPSK1 = b64e(f.pass) }
    else body.m_EncrypType = 'NONE'
    const result = await api.write(body)
    if (result.result !== 'success') throw new Error('设备未确认保存')
    const expected = { ...f }
    if (!await load()) throw new Error('设备已响应，但无法读回访客网络设置')
    if (s2.value.ssid !== expected.ssid.trim() || s2.value.hide !== expected.hide || s2.value.station !== expected.station || s2.value.auth !== expected.auth || (isWpa(expected.auth) && s2.value.pass !== expected.pass)) message.warning('访客网络读回与提交值不一致，请核对')
    else message.success('访客网络已保存并回读确认')
  } catch (e) { message.error(e.message || '保存失败') } finally { busy.value = false }
}

const saveAdv = async () => {
  if (MOCK) return message.info('演示模式：未写入设备')
  dialog.warning({
    title: '修改信道/国家码',
    content: '改动信道或国家码可能导致 Wi-Fi 短暂断开甚至不可用，确定继续？',
    positiveText: '保存', negativeText: '取消',
    onPositiveClick: async () => {
      busy.value = true
      try {
        // 读取最新的其余无线设置；缺项时中止，不能用默认值覆盖设备配置。
        const current = MOCK ? d.value : await api.status('WirelessMode,HT_MCS,wifi_band,wifi_11n_cap,MAX_Access_num,m_MAX_Access_num,WscModeOption')
        if (!hasWifiAdvancedState(current) || !countries.includes(adv.value.country) || !channelOpts.value.some(x => x.value === adv.value.channel) || !['4','6'].includes(adv.value.mode) || !['0','1'].includes(adv.value.bandwidth)) throw new Error('无线设置读取不完整或无效，已取消保存，请刷新后重试')
        if (String(current.WscModeOption) === '1') throw new Error('WPS 开启时不能修改无线高级设置')
        const expected = { ...adv.value }
        const body = { goformId: 'SET_WIFI_INFO', wifiMode: expected.mode, countryCode: expected.country, selectedChannel: expected.channel === 'Auto' ? '0' : expected.channel, MAX_Access_num: current.MAX_Access_num, m_MAX_Access_num: current.m_MAX_Access_num, wifi_band: current.wifi_band === 'a' ? 'a' : 'b', wifi_11n_cap: expected.bandwidth }
        if (body.wifi_band !== 'a') body.abg_rate = current.HT_MCS
        const result = await api.write(body)
        if (result.result !== 'success') throw new Error('设备未确认保存')
        if (!await load()) throw new Error('设备已响应，但无法读回高级设置')
        if (Object.keys(expected).some(k => adv.value[k] !== expected[k])) message.warning('高级设置读回与提交值不一致，请核对')
        else message.success('高级设置已保存并回读确认')
      } catch (e) { message.error(e.message || '保存失败') } finally { busy.value = false }
    }
  })
}

const saveAcl = async () => {
  if (MOCK) return message.info('演示模式：未写入设备')
  const macs = acl.value.macs.split(/[,\n;]+/).map(x => x.trim().toUpperCase()).filter(Boolean)
  if (macs.some(x => !/^([0-9A-F]{2}:){5}[0-9A-F]{2}$/.test(x)) || new Set(macs).size !== macs.length || macs.length > 10) { message.error('MAC 格式无效、重复或超过 10 条'); return }
  const run = async () => {
    busy.value = true
    let names = []
    try {
      // 原厂修改名单前读取 WscModeOption；由本服务的 socket 对端确定访问者。
      if (!MOCK) {
        /* 提交前重读最新 ACL：其他标签页或原厂后台的改动不能被本页旧快照覆盖（#18） */
        const fresh = await api.status('ACL_mode,wifi_mac_black_list,wifi_hostname_black_list,WscModeOption,station_list')
        const freshAcl = { mode: fresh.ACL_mode === '2' ? '2' : '0', macs: String(fresh.wifi_mac_black_list || '') }
        if (aclSnapshotChanged(freshAcl, aclSnapshot.value)) throw new Error('黑名单已被其他会话修改，已取消保存；请刷新页面后基于最新名单重试')
        if (fresh.WscModeOption == null || fresh.WscModeOption === '') throw new Error('无法确认 WPS 状态，已取消修改黑名单')
        if (String(fresh.WscModeOption) === '1') throw new Error('WPS 开启时不能修改黑名单，请先关闭 WPS')
        if (acl.value.on === '2' && macs.length) {
          let stations = fresh.station_list
          if (typeof stations === 'string') { try { stations = JSON.parse(stations) } catch { stations = null } }
          const ip = String(await api.clientIP() || '')
          if (!ip || ip.startsWith('127.') || ip === '::1' || !Array.isArray(stations)) throw new Error('无法确认当前访问设备，已取消启用黑名单；请使用原厂后台操作')
          const self = stations.find(station => String(station.ip_addr || '') === ip)
          if (!self || !self.mac_addr) throw new Error('无法在无线设备列表中确认当前访问设备，已取消启用黑名单')
          if (macs.includes(String(self.mac_addr).toUpperCase())) throw new Error('不能将当前访问设备加入黑名单')
        }
        /* 名字映射使用设备当前名单对齐，而不是页面加载时的旧列表 */
        const oldMacs = String(fresh.wifi_mac_black_list || '').split(';').map(x => x.toUpperCase())
        const oldNames = String(fresh.wifi_hostname_black_list || '').split(';')
        names = macs.map(mac => oldNames[oldMacs.indexOf(mac)] || '')
      }
      const expectedMode = acl.value.on
      const result = await api.write({ goformId: 'WIFI_MAC_FILTER', ACL_mode: expectedMode, macFilteringMode: expectedMode, wifi_mac_black_list: macs.join(';'), wifi_hostname_black_list: names.join(';') })
      if (result?.result !== 'success') throw new Error('设备未确认黑名单修改')
      if (!await load()) throw new Error('设备已响应，但无法读回黑名单')
      const actual = String(d.value.wifi_mac_black_list || '').split(/[;,]+/).map(x => x.trim().toUpperCase()).filter(Boolean)
      if (acl.value.on !== expectedMode || actual.length !== macs.length || macs.some(mac => !actual.includes(mac))) message.warning('黑名单读回与提交值不一致，请核对')
      else message.success('黑名单已保存并回读确认')
    } catch (e) { message.error(e.message || '保存失败') } finally { busy.value = false }
  }
  dialog.warning({ title: 'MAC 黑名单', content: acl.value.on === '2' ? '名单中的设备将被拒绝连接 WLAN。' : '将关闭黑名单过滤。', positiveText: '保存', negativeText: '取消', onPositiveClick: run })
}

const startWps = async () => {
  if (MOCK) return message.info('演示模式：未写入设备')
  const pin = wps.value.pin.replace('-', '')
  if (wps.value.mode === 'PIN' && !/^\d{8}$/.test(pin)) return message.error('WPS PIN 须为 8 位数字')
  busy.value = true
  try {
    const x = await api.status('wifi_cur_state,WscModeOption,SSID1,HideSSID,AuthMode,EncrypType,m_ssid_enable,m_SSID,m_HideSSID,m_AuthMode,m_EncrypType')
    const guest = wps.value.index === '2'
    const ssid = guest ? x.m_SSID : x.SSID1, auth = guest ? x.m_AuthMode : x.AuthMode
    const enc = guest ? x.m_EncrypType : x.EncrypType, hidden = guest ? x.m_HideSSID : x.HideSSID
    if (x.wifi_cur_state !== '1' || x.WscModeOption == null || x.WscModeOption === '' || x.WscModeOption === '1') throw new Error('无线关闭、WPS 状态未知或 WPS 正在运行')
    if (guest && x.m_ssid_enable !== '1') throw new Error('访客网络未开启')
    if (!ssid || !isWpa(auth) || hidden !== '0' || enc === 'TKIP') throw new Error('WPS 需要已广播且非 TKIP 的 WPA 网络')
    const body = { goformId:'WIFI_WPS_SET', WPS_SSID:ssid, wps_mode:wps.value.mode, wifi_wps_index:wps.value.index }
    if (wps.value.mode === 'PIN') body.wps_pin = pin
    const result = await api.write(body)
    if (result.result !== 'success') throw new Error('设备未确认启动 WPS')
    const status = await api.status('WscModeOption,wifi_wps_index,wps_mode')
    if (status.WscModeOption === '1' && status.wifi_wps_index === wps.value.index && status.wps_mode === wps.value.mode) message.success('WPS 已启动并回读确认')
    else message.warning('WPS 请求已发送，设备状态尚未确认，请刷新后核对')
  } catch (e) { message.error(e.message || 'WPS 启动失败') } finally { busy.value = false }
}
</script>

<template>
  <n-space vertical :size="12">
    <n-alert v-if="!MOCK" type="info" :bordered="false">
      当前 Wi-Fi 密码仅在本页内存中显示；保存后重新读取设备状态核对。
    </n-alert>

    <n-tabs type="line" :animated="false">
      <n-tab-pane name="main" tab="主网络">
        <n-space vertical :size="12">
    <n-card title="WLAN 开关">
      <template #header-extra>
        <n-switch :value="d.wifiEnabled" checked-value="1" unchecked-value="0" :disabled="busy || loading || !['0','1'].includes(d.wifiEnabled)" size="large" @update:value="toggleWifi" />
      </template>
      <n-space align="center">
        <n-tag :type="d.wifi_cur_state === '1' ? 'success' : 'default'" round size="small" :bordered="false">
          {{ d.wifi_cur_state === '1' ? '工作中' : '未开启' }}
        </n-tag>
        <span>SSID：{{ d.SSID1 || '—' }}</span>
      </n-space>
      <p class="tip">关闭 WLAN 会断开所有无线连接（含本页面访问）。</p>
    </n-card>

    <n-card title="主网络 (SSID1)">
      <n-form label-placement="top">
        <n-grid cols="1 s:2" responsive="screen" :x-gap="12">
          <n-gi><n-form-item label="SSID"><n-input v-model:value="s1.ssid" :maxlength="32" /></n-form-item></n-gi>
          <n-gi><n-form-item label="最大接入数"><n-input-number v-model:value="s1.station" :min="1" :max="Number(d.wifi_attr_max_station_number) || 16" style="width:100%" /></n-form-item></n-gi>
        </n-grid>
        <n-grid cols="1 s:2" responsive="screen" :x-gap="12">
          <n-gi><n-form-item label="加密方式"><n-select v-model:value="s1.auth" :options="authOpts" /></n-form-item></n-gi>
          <n-gi><n-form-item label="隐藏网络"><n-switch v-model:value="s1.hide" checked-value="1" unchecked-value="0" /></n-form-item></n-gi>
        </n-grid>
        <n-form-item v-if="isWpa(s1.auth)" label="WPA 密码 (必填，至少 8 位)">
          <n-input v-model:value="s1.pass" type="password" show-password-on="click" placeholder="输入 Wi-Fi 密码" />
        </n-form-item>
        <n-button type="primary" :loading="busy" :disabled="loading" @click="saveS1">保存主网络</n-button>
      </n-form>
    </n-card>

        </n-space>
      </n-tab-pane>
      <n-tab-pane name="guest" tab="访客网络">
    <n-card title="访客网络 (SSID2)">
      <template #header-extra><n-switch :value="d.m_ssid_enable" checked-value="1" unchecked-value="0" :disabled="busy || loading || !['0','1'].includes(d.m_ssid_enable)" @update:value="toggleGuest" /></template>
      <template v-if="d.m_ssid_enable === '1'">
      <n-form label-placement="top">
        <n-grid cols="1 s:2" responsive="screen" :x-gap="12">
          <n-gi><n-form-item label="SSID"><n-input v-model:value="s2.ssid" :maxlength="32" /></n-form-item></n-gi>
          <n-gi><n-form-item label="最大接入数"><n-input-number v-model:value="s2.station" :min="1" :max="Number(d.wifi_attr_max_station_number) || 16" style="width:100%" /></n-form-item></n-gi>
        </n-grid>
        <n-grid cols="1 s:2" responsive="screen" :x-gap="12">
          <n-gi><n-form-item label="加密方式"><n-select v-model:value="s2.auth" :options="authOpts" /></n-form-item></n-gi>
          <n-gi><n-form-item label="隐藏网络"><n-switch v-model:value="s2.hide" checked-value="1" unchecked-value="0" /></n-form-item></n-gi>
        </n-grid>
        <n-form-item v-if="isWpa(s2.auth)" label="WPA 密码 (必填，至少 8 位)">
          <n-input v-model:value="s2.pass" type="password" show-password-on="click" placeholder="输入访客网络密码" />
        </n-form-item>
        <n-button type="primary" :loading="busy" :disabled="loading" @click="saveS2">保存访客网络</n-button>
      </n-form>
      </template>
    </n-card>

      </n-tab-pane>
      <n-tab-pane name="advanced" tab="高级无线">
        <n-space vertical :size="12">
    <n-card title="无线高级">
      <n-form label-placement="top">
        <n-grid cols="1 s:2" responsive="screen" :x-gap="12">
          <n-gi><n-form-item label="信道"><n-select v-model:value="adv.channel" :options="channelOpts" /></n-form-item></n-gi>
          <n-gi><n-form-item label="国家码"><n-select v-model:value="adv.country" :options="countryOpts" @update:value="adv.channel = 'Auto'" /></n-form-item></n-gi>
        </n-grid>
        <n-grid cols="1 s:2" responsive="screen" :x-gap="12">
          <n-gi><n-form-item label="无线模式"><n-select v-model:value="adv.mode" :options="[{label:'802.11 b/g/n',value:'4'},{label:'802.11 b/g/n/ax',value:'6'}]" /></n-form-item></n-gi>
          <n-gi><n-form-item label="信道带宽"><n-select v-model:value="adv.bandwidth" :options="[{label:'20 MHz',value:'0'},{label:'20/40 MHz（当前固件未启用）',value:'1',disabled:true}]" /></n-form-item></n-gi>
        </n-grid>
        <n-button type="primary" :loading="busy" :disabled="loading" @click="saveAdv">保存高级设置</n-button>
      </n-form>
      <n-descriptions :column="2" size="small" label-placement="left" bordered style="margin-top:12px">
        <n-descriptions-item label="无线模式">{{ d.WirelessMode || '—' }}</n-descriptions-item>
        <n-descriptions-item label="频段">{{ d.wifi_band || '—' }}</n-descriptions-item>
        <n-descriptions-item label="11n 能力">{{ d.wifi_11n_cap === '1' ? '支持' : '—' }}</n-descriptions-item>
        <n-descriptions-item label="HT MCS">{{ d.HT_MCS || '—' }}</n-descriptions-item>
      </n-descriptions>
      <p class="tip">本固件使用 2.4 GHz 频段。</p>
    </n-card>

    <n-card title="WPS 快速连接">
      <n-space align="center">
        <n-select v-model:value="wps.index" style="width:130px" :options="[{label:'主网络',value:'1'}, ...(d.m_ssid_enable === '1' ? [{label:'访客网络',value:'2'}] : [])]" />
        <n-select v-model:value="wps.mode" style="width:100px" :options="[{label:'PBC',value:'PBC'},{label:'PIN',value:'PIN'}]" />
        <n-input v-if="wps.mode === 'PIN'" v-model:value="wps.pin" style="width:140px" placeholder="8 位 PIN" />
        <n-button :loading="busy" :disabled="loading || d.wifi_cur_state !== '1'" @click="startWps">启动 WPS</n-button>
        <span>当前模式：{{ d.wps_mode || '—' }}</span>
      </n-space>
      <p class="tip">启动后 2 分钟内在新设备上按下 WPS 键即可免密接入。注意（2026-11-03 实测）：固件没有页面可用的 WPS 关闭通道，启动后也未观察到自动复位，重启设备才会清除；WPS 运行期间黑名单等修改会被原厂守卫拒绝。</p>
    </n-card>

        </n-space>
      </n-tab-pane>
      <n-tab-pane name="access" tab="访问控制">
    <n-card title="MAC 黑名单">
      <n-space align="center" style="margin-bottom:8px">
        <span>过滤开关</span>
        <n-switch v-model:value="acl.on" checked-value="2" unchecked-value="0" />
      </n-space>
      <n-form-item label="黑名单 MAC (每行一个，如 AA:BB:CC:DD:EE:FF)">
        <n-input v-model:value="acl.macs" type="textarea" :rows="3" placeholder="AA:BB:CC:DD:EE:FF" />
      </n-form-item>
      <n-button type="primary" :loading="busy" :disabled="loading" @click="saveAcl">保存黑名单</n-button>
    </n-card>
      </n-tab-pane>
    </n-tabs>
  </n-space>
</template>

<style scoped>
.tip{color:var(--dim);font-size:12px;margin-top:10px}
</style>
