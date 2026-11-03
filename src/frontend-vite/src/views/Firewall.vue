<script setup>
import { ref, computed, onMounted, h } from 'vue'
import {
  NCard, NSwitch, NButton, NInput, NSelect, NForm, NFormItem, NGrid, NGi,
  NSpace, NDataTable, NTabs, NTabPane, useMessage, useDialog
} from 'naive-ui'
import { api, MOCK } from '../api'
import { store } from '../store'

const message = useMessage()
const dialog = useDialog()
const busy = ref(false)     // 任一写操作进行中
const loading = ref(false)  // 状态/规则读取中

const fw = ref({
  IPPortFilterEnable: '', DefaultFirewallPolicy: '',
  PortForwardEnable: '', PortMapEnable: '',
  DMZEnable: '', DMZIPAddress: '',
  upnpEnabled: '', WANPingFilter: '', RemoteManagement: ''
})
const activeFilterPolicy = ref(null)
const pfV4 = ref([])
const pfV6 = ref([])
const fwdRules = ref([])
const mapRules = ref([])

/* ---- 新增表单(默认收起) ---- */
const showPfAdd = ref(false)
const showFwdAdd = ref(false)
const showMapAdd = ref(false)
const pfDefault = () => ({ ip_version: 'IPv4', mac_address: '', dip_address: '', sip_address: '', dFromPort: '', dToPort: '', sFromPort: '', sToPort: '', protocol: 'None', action: fw.value.DefaultFirewallPolicy === '0' ? 'Drop' : 'Accept', comment: '' })
const fwdDefault = () => ({ ipAddress: '', portStart: '', portEnd: '', protocol: 'TCP', comment: '' })
const mapDefault = () => ({ fromPort: '', ip_address: '', toPort: '', protocol: 'TCP', comment: '' })
const pfForm = ref(pfDefault())
const fwdForm = ref(fwdDefault())
const mapForm = ref(mapDefault())

const protoOpts = [{ label: 'TCP 和 UDP', value: 'TCP&UDP' }, { label: 'TCP', value: 'TCP' }, { label: 'UDP', value: 'UDP' }]
const pfProtoOpts = [{ label: '不限', value: 'None' }, { label: 'TCP', value: 'TCP' }, { label: 'UDP', value: 'UDP' }, { label: 'ICMP', value: 'ICMP' }]
const pfActionOpts = [{ label: '允许', value: 'Accept' }, { label: '拒绝', value: 'Drop' }]
const changePfProtocol = value => {
  const any = value === 'None' || value === 'ICMP'
  Object.assign(pfForm.value, { sFromPort:any ? '' : '1', sToPort:any ? '' : '65535', dFromPort:any ? '' : '1', dToPort:any ? '' : '65535' })
}

/* 内网 IP 占位提示:取当前管理地址前三段 */
const lanPrefix = computed(() => {
  const ip = String(store.status.lan_ipaddr || '')
  return /^\d{1,3}(\.\d{1,3}){2}\./.test(ip) ? ip.split('.').slice(0, 3).join('.') + '.' : '192.168.0.'
})

/* ---- 读取:挂载时一条命令拉全量,每次写后重读 ---- */
const RULE_PREFIXES = ['IPPortFilterRules', 'IPPortFilterRulesv6', 'PortForwardRules', 'PortMapRules']
const LOAD_CMDS = [
  'IPPortFilterEnable,DefaultFirewallPolicy,PortForwardEnable,PortMapEnable,DMZEnable,DMZIPAddress,upnpEnabled,WANPingFilter,RemoteManagement',
  RULE_PREFIXES.map(p => Array.from({ length: 10 }, (_, i) => `${p}_${i}`).join(',')).join(',')
].join(',')

/* 规则值可能是字符串或对象,渲染前统一转成文本 */
const ruleText = v => {
  if (v == null || v === '') return ''
  if (typeof v === 'object') { try { return Object.entries(v).map(([k, x]) => `${k}=${String(x)}`).join(',') } catch { return String(v) } }
  return String(v)
}
/* 字段缺失或空串视为空槽位 */
const pickRules = (j, prefix) => {
  const rows = []
  for (let i = 0; i < 10; i++) {
    const raw = ruleText(j[`${prefix}_${i}`])
    if (raw) rows.push({ index: i, raw })
  }
  return rows
}
const nextIndex = rows => {
  const used = new Set(rows.map(r => r.index))
  let i = 0
  while (used.has(i)) i++
  return i
}

const load = async () => {
  if (MOCK) {
    Object.assign(fw.value, {
      IPPortFilterEnable: '1', DefaultFirewallPolicy: '1', PortForwardEnable: '1', PortMapEnable: '0',
      DMZEnable: '0', DMZIPAddress: '', upnpEnabled: '1', WANPingFilter: '1'
    })
    activeFilterPolicy.value = fw.value.DefaultFirewallPolicy
    pfV4.value = [{ index: 0, raw: 'dip_address=192.168.0.100,dFromPort=8000,dToPort=8080,protocol=tcp,action=accept,comment=演示规则' }]
    pfV6.value = [{ index: 0, raw: 'sip_address=fe80::2,dFromPort=53,dToPort=53,protocol=udp,action=drop,comment=演示v6' }]
    fwdRules.value = [{ index: 0, raw: 'ipAddress=192.168.0.100,portStart=8000,portEnd=8010,protocol=tcp,comment=演示规则' }]
    mapRules.value = [{ index: 0, raw: 'fromPort=9000,ip_address=192.168.0.100,toPort=80,protocol=tcp,comment=演示规则' }]
    return
  }
  loading.value = true
  try {
    const j = await api.status(LOAD_CMDS)
    for (const k of Object.keys(fw.value)) {
      fw.value[k] = j[k] == null ? '' : String(j[k])
    }
    activeFilterPolicy.value = ['0','1'].includes(fw.value.DefaultFirewallPolicy) ? fw.value.DefaultFirewallPolicy : null
    if (activeFilterPolicy.value) pfForm.value.action = fw.value.DefaultFirewallPolicy === '1' ? 'Accept' : 'Drop'
    pfV4.value = pickRules(j, 'IPPortFilterRules')
    pfV6.value = pickRules(j, 'IPPortFilterRulesv6')
    fwdRules.value = pickRules(j, 'PortForwardRules')
    mapRules.value = pickRules(j, 'PortMapRules')
  } catch (e) { message.error(e.message || '读取失败') }
  finally { loading.value = false }
}
onMounted(load)

/* ---- 校验 ---- */
const isIp = s => {
  const v = String(s || '').trim()
  return /^\d{1,3}(\.\d{1,3}){3}$/.test(v) && v.split('.').every(o => Number(o) <= 255)
}
const okPort = s => /^\d+$/.test(String(s || '').trim()) && Number(s) >= 1 && Number(s) <= 65535
const okForwardPort = s => okPort(s) && Number(s) <= 65000 && (Number(s) < 32000 || Number(s) > 32007)
const isIpv6 = s => { try { return /^[0-9a-f:.]+$/i.test(s) && new URL(`http://[${s}]/`).hostname.startsWith('[') } catch { return false } }
const ipNumber = s => isIp(s) ? s.split('.').reduce((n, v) => ((n << 8) | Number(v)) >>> 0, 0) : null
const lanHost = (address, lan, mask) => {
  const ip = ipNumber(address), router = ipNumber(lan), netmask = ipNumber(mask)
  if ([ip, router, netmask].some(v => v === null)) return false
  const inverse = (~netmask) >>> 0
  if (!netmask || (inverse & (inverse + 1)) !== 0 || inverse < 3) return false
  const network = (router & netmask) >>> 0, host = (ip & inverse) >>> 0
  return ((ip & netmask) >>> 0) === network && host !== 0 && host !== inverse && ip !== router
}
const checkLanHost = async address => {
  const j = await api.status('lan_ipaddr,lan_netmask')
  if (!lanHost(address, j.lan_ipaddr, j.lan_netmask)) throw new Error('地址必须是本机 LAN 网段内的有效主机地址，且不能是路由器地址')
}
const protocolValue = v => ({ '1':'TCP', '2':'UDP', '3':'TCP&UDP', '4':'ICMP', '5':'None' }[String(v)] || v)
const normalizeIp = value => {
  const v = String(value || '').trim().toLowerCase()
  if (!v || v === 'any/0') return ''
  const base = v.replace(/\/(32|128)$/, '')
  if (isIpv6(base)) { try { return new URL(`http://[${base}]/`).hostname } catch {} }
  return base
}
const canonicalPf = f => JSON.stringify([String(f.mac_address || '').toUpperCase(), normalizeIp(f.sip_address), normalizeIp(f.dip_address), ...['sFromPort','sToPort','dFromPort','dToPort'].map(k => String(Number(f[k]) || 0)), protocolValue(f.protocol), f.action, String(f.comment || '')])
const parsePf = raw => {
  const a = String(raw).split(',')
  if (a.length < 12) throw new Error('设备规则格式无法识别，不能安全添加')
  return { sip_address:a[0], sFromPort:a[2], sToPort:a[3], dip_address:a[4], dFromPort:a[6], dToPort:a[7], protocol:protocolValue(a[8]), action:a[9] === '1' ? 'Accept' : 'Drop', comment:a[10], mac_address:a[11] }
}
const canonicalForward = f => JSON.stringify([normalizeIp(f.ipAddress), String(Number(f.portStart)), String(Number(f.portEnd)), protocolValue(f.protocol), String(f.comment || '')])
const parseForward = raw => {
  const a = String(raw).split(',')
  if (a.length < 5) throw new Error('设备转发规则格式无法识别，不能安全添加')
  return { ipAddress:a[0], portStart:a[1], portEnd:a[2], protocol:protocolValue(a[3]), comment:a[4] }
}
const canonicalMap = f => JSON.stringify([normalizeIp(f.ip_address), String(Number(f.fromPort)), String(Number(f.toPort)), protocolValue(f.protocol), String(f.comment || '')])
const parseMap = raw => {
  const a = String(raw).split(',')
  if (a.length < 5) throw new Error('设备映射规则格式无法识别，不能安全添加')
  return { ip_address:a[0], fromPort:a[1], toPort:a[2], protocol:protocolValue(a[3]), comment:a[4] }
}
async function readRules(prefix) {
  const keys = Array.from({ length:10 }, (_,i) => `${prefix}_${i}`)
  const j = await api.status(keys.join(','))
  if (keys.some(k => j[k] === undefined || j[k] === null)) throw new Error('设备规则读取不完整，已取消写入')
  return keys.map(k => String(j[k])).filter(Boolean)
}
async function addVerified(params, prefix, canonical, parse) {
  busy.value = true
  try {
    const before = await readRules(prefix)
    if (before.length >= 10) throw new Error('规则已达 10 条上限')
    if (before.some(raw => canonical(parse(raw)) === canonical(params))) throw new Error('规则已存在')
    const r = await api.write(params)
    if (r.result !== 'success') throw new Error('设备未确认新增规则')
    for (let i=0; i<3; i++) {
      const after = await readRules(prefix)
      if (after.some(raw => canonical(parse(raw)) === canonical(params))) { await load(); message.success('规则已添加并回读确认'); return true }
      await new Promise(resolve => setTimeout(resolve, 1000))
    }
    await load(); message.warning('请求已提交，但尚未读回对应规则，请检查设备状态'); return false
  } catch(e) { message.error(e.message || '添加失败'); return false } finally { busy.value = false }
}
async function deleteVerified(params, prefix, index, expected) {
  busy.value = true
  try {
    const key = `${prefix}_${index}`
    const current = await api.status(key)
    if (!expected || current[key] !== expected) throw new Error('规则已变化，请刷新后重试')
    const before = await readRules(prefix)
    const count = before.filter(raw => raw === expected).length
    const r = await api.write(params)
    if (r.result !== 'success') throw new Error('设备未确认删除')
    for (let i = 0; i < 3; i++) {
      const after = await readRules(prefix)
      if (after.filter(raw => raw === expected).length < count) { await load(); message.success('规则已删除并回读确认'); return }
      await new Promise(resolve => setTimeout(resolve, 1000))
    }
    await load(); message.warning('删除请求已提交，但设备状态尚未确认')
  } catch(e) { message.error(e.message || '删除失败') } finally { busy.value = false }
}

/* ---- 统一写流程:写 → 提交提示 → 重读刷新(写返回值不代表生效) ---- */
const doWrite = async (params, expected) => {
  if (MOCK) { message.success('演示模式：未写入设备'); return true }
  busy.value = true
  try {
    const result = await api.write(params)
    if (result.result !== 'success') throw new Error('设备未确认操作')
    const actual = await api.status(Object.keys(expected).join(','))
    if (Object.entries(expected).some(([key, value]) => String(actual[key] ?? '') !== String(value))) { message.warning('请求已提交，但设备读回不一致'); return false }
    message.success('设置已保存并回读确认')
    return true
  } catch (e) { message.error(e.message || '操作失败'); return false }
  finally { await load(); busy.value = false }
}

/* 1. 端口过滤 */
const savePortFilter = () => {
  if (!['0', '1'].includes(fw.value.IPPortFilterEnable) || !['0', '1'].includes(fw.value.DefaultFirewallPolicy)) return message.error('端口过滤状态未知，请刷新后重试')
  doWrite({
    goformId: 'BASIC_SETTING',
    portFilterEnabled: fw.value.IPPortFilterEnable,
    ...(fw.value.DefaultFirewallPolicy ? { defaultFirewallPolicy: fw.value.DefaultFirewallPolicy } : {})
  }, { IPPortFilterEnable: fw.value.IPPortFilterEnable, DefaultFirewallPolicy: fw.value.DefaultFirewallPolicy })
}
/* goformId 中的 FILETER 为固件真实拼写(非笔误),勿"纠正" */
const delPfV4 = idx => {
  if (MOCK) { pfV4.value = pfV4.value.filter(r => r.index !== idx); message.success('演示模式：未写入设备'); return }
  const expected = pfV4.value.find(r => r.index === idx)?.raw
  dialog.warning({
    title: '删除端口过滤规则',
    content: `确认删除序号 ${idx} 的 IPv4 过滤规则？删除后立即生效。`,
    positiveText: '确认',
    negativeText: '取消',
    onPositiveClick: () => deleteVerified({ goformId: 'DEL_IP_PORT_FILETER_V4V6', delete_id: `${idx};`, delete_id_v6: '' }, 'IPPortFilterRules', idx, expected)
  })
}
const addPfRule = async () => {
  if (MOCK) {
    const target = pfForm.value.ip_version === 'IPv6' ? pfV6 : pfV4
    target.value = [...target.value, { index: nextIndex(target.value), raw: ruleText({ ...pfForm.value }) }]
    message.success('演示模式：未写入设备')
    showPfAdd.value = false
    pfForm.value = pfDefault()
    return
  }
  const f = pfForm.value
  if (!activeFilterPolicy.value || fw.value.DefaultFirewallPolicy !== activeFilterPolicy.value) { message.error('请先保存并确认默认过滤策略'); return }
  if (f.comment && !/^[0-9a-zA-Z!#()+./%=?@^_{|}~\-]{1,32}$/.test(f.comment)) { message.error('备注仅支持原厂允许的字符，最多 32 位'); return }
  if (!['IPv4','IPv6'].includes(f.ip_version) || !pfProtoOpts.some(o => o.value === f.protocol) || !pfActionOpts.some(o => o.value === f.action)) { message.error('规则选项无效'); return }
  const validIp = f.ip_version === 'IPv6' ? isIpv6 : isIp
  if (f.mac_address && !/^([0-9a-f]{2}:){5}[0-9a-f]{2}$/i.test(f.mac_address.trim())) { message.error('MAC 地址格式不正确'); return }
  if (f.dip_address.trim() && !validIp(f.dip_address.trim())) { message.error('目的 IP 格式不正确'); return }
  if (String(f.sip_address).trim() && !validIp(f.sip_address.trim())) { message.error('源 IP 格式不正确'); return }
  const noPorts = f.protocol === 'None' || f.protocol === 'ICMP'
  if (!f.mac_address.trim() && !f.dip_address.trim() && !f.sip_address.trim() && (noPorts || ![f.dFromPort,f.dToPort,f.sFromPort,f.sToPort].some(v => v && v !== '0'))) { message.error('请至少填写一个 MAC、IP 或端口条件'); return }
  const validRange = (start, end) => ((!start || start === '0') && (!end || end === '0')) || (okPort(start) && okPort(end) && Number(start) <= Number(end))
  if (!noPorts && !validRange(f.dFromPort, f.dToPort)) { message.error('目的端口需同时留空或为 1–65535 且起始不大于结束'); return }
  if (!noPorts && !validRange(f.sFromPort, f.sToPort)) { message.error('源端口需同时留空或为 1–65535 且起始不大于结束'); return }
  const ok = await addVerified({
    goformId: 'ADD_IP_PORT_FILETER_V4V6',
    ip_version: f.ip_version.toLowerCase(), mac_address: f.mac_address.trim().toUpperCase(),
    dip_address: f.dip_address.trim(),
    sip_address: f.sip_address.trim(),
    dFromPort: noPorts ? '0' : (f.dFromPort || '0'), dToPort: noPorts ? '0' : (f.dToPort || '0'),
    sFromPort: noPorts ? '0' : (f.sFromPort || '0'), sToPort: noPorts ? '0' : (f.sToPort || '0'),
    protocol: f.protocol, action: f.action, comment: f.comment
  }, f.ip_version === 'IPv6' ? 'IPPortFilterRulesv6' : 'IPPortFilterRules', canonicalPf, parsePf)
  if (ok) { showPfAdd.value = false; pfForm.value = pfDefault() }
}

/* 2. 端口转发 */
const savePortForward = () => {
  if (!['0', '1'].includes(fw.value.PortForwardEnable)) return message.error('端口转发状态未知，请刷新后重试')
  doWrite({ goformId: 'VIRTUAL_SERVER', PortForwardEnable: fw.value.PortForwardEnable }, { PortForwardEnable: fw.value.PortForwardEnable })
}
const delFwd = idx => {
  if (MOCK) { fwdRules.value = fwdRules.value.filter(r => r.index !== idx); message.success('演示模式：未写入设备'); return }
  const expected = fwdRules.value.find(r => r.index === idx)?.raw
  dialog.warning({
    title: '删除端口转发规则',
    content: `确认删除序号 ${idx} 的端口转发规则？删除后立即生效。`,
    positiveText: '确认',
    negativeText: '取消',
    onPositiveClick: () => deleteVerified({ goformId: 'FW_FORWARD_DEL', delete_id: `${idx};` }, 'PortForwardRules', idx, expected)
  })
}
const addFwdRule = async () => {
  if (MOCK) {
    fwdRules.value = [...fwdRules.value, { index: nextIndex(fwdRules.value), raw: ruleText({ ...fwdForm.value }) }]
    message.success('演示模式：未写入设备')
    showFwdAdd.value = false
    fwdForm.value = fwdDefault()
    return
  }
  const f = fwdForm.value
  if (f.comment && !/^[0-9a-zA-Z!#()+./%=?@^_{|}~\-]{1,32}$/.test(f.comment)) { message.error('备注仅支持原厂允许的字符，最多 32 位'); return }
  if (fwdRules.value.length >= 10) { message.error('端口转发规则最多 10 条'); return }
  if (!isIp(f.ipAddress)) { message.error('请填写合法的内网 IP(每段 0–255)'); return }
  if (!okForwardPort(f.portStart) || !okForwardPort(f.portEnd) || Number(f.portStart) > Number(f.portEnd)) { message.error('端口需为 1–65000，不能为 32000–32007，且起始不大于结束'); return }
  if (!protoOpts.some(o => o.value === f.protocol)) { message.error('协议无效'); return }
  try { await checkLanHost(f.ipAddress.trim()) } catch(e) { message.error(e.message); return }
  const ok = await addVerified({
    goformId: 'FW_FORWARD_ADD',
    ipAddress: f.ipAddress.trim(), portStart: f.portStart, portEnd: f.portEnd,
    protocol: f.protocol, comment: f.comment
  }, 'PortForwardRules', canonicalForward, parseForward)
  if (ok) { showFwdAdd.value = false; fwdForm.value = fwdDefault() }
}

/* 3. 端口映射(开关即写) */
const togglePortMap = v => {
  doWrite({ goformId: 'ADD_PORT_MAP', portMapEnabled: v }, { PortMapEnable: v })
}
const delMap = idx => {
  if (MOCK) { mapRules.value = mapRules.value.filter(r => r.index !== idx); message.success('演示模式：未写入设备'); return }
  const expected = mapRules.value.find(r => r.index === idx)?.raw
  dialog.warning({
    title: '删除端口映射规则',
    content: `确认删除序号 ${idx} 的端口映射规则？删除后立即生效。`,
    positiveText: '确认',
    negativeText: '取消',
    onPositiveClick: () => deleteVerified({ goformId: 'DEL_PORT_MAP', delete_id: `${idx};` }, 'PortMapRules', idx, expected)
  })
}
const addMapRule = async () => {
  if (MOCK) {
    mapRules.value = [...mapRules.value, { index: nextIndex(mapRules.value), raw: ruleText({ ...mapForm.value }) }]
    message.success('演示模式：未写入设备')
    showMapAdd.value = false
    mapForm.value = mapDefault()
    return
  }
  const f = mapForm.value
  if (f.comment && !/^[0-9a-zA-Z!#()+./%=?@^_{|}~\-]{1,32}$/.test(f.comment)) { message.error('备注仅支持原厂允许的字符，最多 32 位'); return }
  if (mapRules.value.length >= 10) { message.error('端口映射规则最多 10 条'); return }
  if (!okForwardPort(f.fromPort) || !okForwardPort(f.toPort)) { message.error('端口需为 1–65000，且不能为 32000–32007'); return }
  if (!isIp(f.ip_address)) { message.error('请填写合法的内网 IP(每段 0–255)'); return }
  if (!protoOpts.some(o => o.value === f.protocol) || !['0','1'].includes(fw.value.PortMapEnable)) { message.error('协议或映射状态无效'); return }
  try { await checkLanHost(f.ip_address.trim()) } catch(e) { message.error(e.message); return }
  const ok = await addVerified({
    goformId: 'ADD_PORT_MAP',
    portMapEnabled: fw.value.PortMapEnable,
    fromPort: f.fromPort, ip_address: f.ip_address.trim(), toPort: f.toPort,
    protocol: f.protocol, comment: f.comment
  }, 'PortMapRules', canonicalMap, parseMap)
  if (ok) { showMapAdd.value = false; mapForm.value = mapDefault() }
}

/* 4. DMZ(切换需确认) */
const toggleDmz = async v => {
  if (MOCK) { fw.value.DMZEnable = v; message.success('演示模式：未写入设备'); return }
  if (v === '1' && !isIp(fw.value.DMZIPAddress)) { message.error('请先填写合法的 DMZ 主机 IP'); return }
  if (v === '1') { try { await checkLanHost(fw.value.DMZIPAddress.trim()) } catch(e) { message.error(e.message); return } }
  dialog.warning({
    title: v === '1' ? '开启 DMZ' : '关闭 DMZ',
    content: v === '1'
      ? `DMZ 将把主机 ${fw.value.DMZIPAddress.trim()} 的所有端口完全暴露给外网，存在安全风险。确认开启？`
      : '确认关闭 DMZ 功能？',
    positiveText: '确认',
    negativeText: '取消',
    onPositiveClick: async () => {
      busy.value = true
      try {
        const address = fw.value.DMZIPAddress.trim()
        if (v === '1') await checkLanHost(address)
        const r = await api.write({ goformId:'DMZ_SETTING', DMZEnabled:v, ...(v === '1' ? { DMZIPAddress:address } : {}) })
        if (r.result !== 'success') throw new Error('设备未确认 DMZ 设置')
        const j = await api.status('DMZEnable,DMZIPAddress')
        if (j.DMZEnable === v && (v !== '1' || j.DMZIPAddress === address)) message.success('DMZ 状态已保存并回读确认')
        else message.warning('DMZ 请求已提交，但设备读回不一致')
        await load()
      } catch(e) { message.error(e.message || '设置失败') } finally { busy.value = false }
    }
  })
}

/* 5. UPnP(开关即写) */
const toggleUpnp = v => {
  doWrite({ goformId: 'UPNP_SETTING', upnp_setting_option: v }, { upnpEnabled: v })
}

/* 6. 系统安全:忽略 WAN 端 Ping(开关即写) */
const togglePing = v => {
  if (!['0', '1'].includes(fw.value.RemoteManagement)) { message.error('无法读取远程管理状态，不能安全修改'); return }
  doWrite({ goformId: 'FW_SYS', remoteManagementEnabled: fw.value.RemoteManagement, pingFrmWANFilterEnabled: v, RemoteManagement: fw.value.RemoteManagement, WANPingFilter: v }, { WANPingFilter: v })
}

/* ---- 规则表格列 ---- */
const opCol = ask => ({
  title: '操作', key: 'op', width: 84,
  render: row => h(NButton, { size: 'tiny', type: 'error', secondary: true, disabled: busy.value || loading.value, onClick: () => ask(row.index) }, { default: () => '删除' })
})
const baseCols = [
  { title: '序号', key: 'index', width: 64 },
  { title: '规则内容', key: 'raw', ellipsis: { tooltip: true } }
]
const pfV4Cols = [...baseCols, opCol(delPfV4)]
const delPfV6 = idx => {
  if (MOCK) { pfV6.value = pfV6.value.filter(r => r.index !== idx); return }
  const expected = pfV6.value.find(r => r.index === idx)?.raw
  dialog.warning({ title: '删除 IPv6 过滤规则', content: `确认删除序号 ${idx} 的 IPv6 过滤规则？`, positiveText: '确认', negativeText: '取消', onPositiveClick: () => deleteVerified({ goformId: 'DEL_IP_PORT_FILETER_V4V6', delete_id: '', delete_id_v6: `${idx};` }, 'IPPortFilterRulesv6', idx, expected) })
}
const pfV6Cols = [...baseCols, opCol(delPfV6)]
const fwdCols = [...baseCols, opCol(delFwd)]
const mapCols = [...baseCols, opCol(delMap)]
</script>

<template>
  <n-space vertical :size="12">
    <n-tabs type="line" :animated="false">
      <n-tab-pane name="filter" tab="端口过滤">
    <n-card title="端口过滤">
      <template #header-extra>
        <n-space align="center">
          <n-switch v-model:value="fw.IPPortFilterEnable" :checked-value="'1'" :unchecked-value="'0'" size="large" :disabled="busy || loading || !['0', '1'].includes(fw.IPPortFilterEnable)" />
          <n-button size="small" :disabled="busy || loading" @click="savePortFilter">保存</n-button>
        </n-space>
      </template>
      <n-space vertical :size="10">
        <n-select v-model:value="fw.DefaultFirewallPolicy" :options="[{label:'默认允许',value:'0'},{label:'默认拒绝',value:'1'}]" :disabled="busy || loading" @update:value="pfForm.action = $event === '1' ? 'Accept' : 'Drop'" />
        <p class="tip" style="margin-top:0">IPv4 过滤规则</p>
        <n-data-table size="small" :columns="pfV4Cols" :data="pfV4" :row-key="r => r.index" :loading="loading" />
        <p class="tip" style="margin-top:0">IPv6 过滤规则</p>
        <n-data-table size="small" :columns="pfV6Cols" :data="pfV6" :row-key="r => r.index" :loading="loading" />
        <n-button size="small" type="primary" secondary :disabled="busy" @click="showPfAdd = !showPfAdd">{{ showPfAdd ? '收起' : '展开' }}</n-button>
        <n-form v-if="showPfAdd" label-placement="top">
          <n-form-item label="IP 类型"><n-select v-model:value="pfForm.ip_version" :options="[{label:'IPv4',value:'IPv4'},{label:'IPv6',value:'IPv6'}]" @update:value="pfForm.sip_address = ''; pfForm.dip_address = ''" /></n-form-item>
          <n-form-item label="MAC 地址（可空）"><n-input v-model:value="pfForm.mac_address" placeholder="AA:BB:CC:DD:EE:FF" /></n-form-item>
          <n-grid cols="1 s:2" responsive="screen" :x-gap="12">
            <n-gi><n-form-item label="目的 IP"><n-input v-model:value="pfForm.dip_address" :placeholder="pfForm.ip_version === 'IPv6' ? 'IPv6 地址，可空' : lanPrefix + '100'" /></n-form-item></n-gi>
            <n-gi><n-form-item label="源 IP（可空）"><n-input v-model:value="pfForm.sip_address" placeholder="留空表示不限" /></n-form-item></n-gi>
            <n-gi><n-form-item label="目的端口 起"><n-input v-model:value="pfForm.dFromPort" placeholder="如 8000" /></n-form-item></n-gi>
            <n-gi><n-form-item label="目的端口 止"><n-input v-model:value="pfForm.dToPort" placeholder="如 8080" /></n-form-item></n-gi>
            <n-gi><n-form-item label="源端口 起"><n-input v-model:value="pfForm.sFromPort" placeholder="可空" /></n-form-item></n-gi>
            <n-gi><n-form-item label="源端口 止"><n-input v-model:value="pfForm.sToPort" placeholder="可空" /></n-form-item></n-gi>
            <n-gi><n-form-item label="协议"><n-select v-model:value="pfForm.protocol" :options="pfProtoOpts" @update:value="changePfProtocol" /></n-form-item></n-gi>
            <n-gi><n-form-item label="动作（由默认策略决定）"><n-select v-model:value="pfForm.action" :options="pfActionOpts" disabled /></n-form-item></n-gi>
          </n-grid>
          <n-form-item label="备注"><n-input v-model:value="pfForm.comment" placeholder="可空" /></n-form-item>
          <n-button type="primary" block :loading="busy" :disabled="busy" @click="addPfRule">添加规则</n-button>
          <p class="tip">MAC、源 IP、目的 IP 或端口至少填写一项；不限和 ICMP 协议不使用端口。</p>
        </n-form>
      </n-space>
    </n-card>

      </n-tab-pane>
      <n-tab-pane name="forward" tab="端口转发">
    <n-card title="端口转发">
      <template #header-extra>
        <n-space align="center">
          <n-switch v-model:value="fw.PortForwardEnable" :checked-value="'1'" :unchecked-value="'0'" size="large" :disabled="busy || loading || !['0', '1'].includes(fw.PortForwardEnable)" />
          <n-button size="small" :disabled="busy || loading" @click="savePortForward">保存</n-button>
        </n-space>
      </template>
      <n-space vertical :size="10">
        <n-data-table size="small" :columns="fwdCols" :data="fwdRules" :row-key="r => r.index" :loading="loading" />
        <n-button size="small" type="primary" secondary :disabled="busy" @click="showFwdAdd = !showFwdAdd">{{ showFwdAdd ? '收起' : '展开' }}</n-button>
        <n-form v-if="showFwdAdd" label-placement="top">
          <n-form-item label="内网 IP"><n-input v-model:value="fwdForm.ipAddress" :placeholder="lanPrefix + '100'" /></n-form-item>
          <n-grid cols="1 s:2" responsive="screen" :x-gap="12">
            <n-gi><n-form-item label="外部端口 起"><n-input v-model:value="fwdForm.portStart" placeholder="如 8000" /></n-form-item></n-gi>
            <n-gi><n-form-item label="外部端口 止"><n-input v-model:value="fwdForm.portEnd" placeholder="如 8010" /></n-form-item></n-gi>
            <n-gi><n-form-item label="协议"><n-select v-model:value="fwdForm.protocol" :options="protoOpts" /></n-form-item></n-gi>
            <n-gi><n-form-item label="备注"><n-input v-model:value="fwdForm.comment" placeholder="可空" /></n-form-item></n-gi>
          </n-grid>
          <n-button type="primary" block :loading="busy" :disabled="busy" @click="addFwdRule">添加规则</n-button>
        </n-form>
      </n-space>
    </n-card>

      </n-tab-pane>
      <n-tab-pane name="mapping" tab="端口映射">
    <n-card title="端口映射">
      <template #header-extra>
        <n-switch :value="fw.PortMapEnable" :checked-value="'1'" :unchecked-value="'0'" size="large" :disabled="busy || loading || !['0', '1'].includes(fw.PortMapEnable)" @update:value="togglePortMap" />
      </template>
      <n-space vertical :size="10">
        <n-data-table size="small" :columns="mapCols" :data="mapRules" :row-key="r => r.index" :loading="loading" />
        <n-button size="small" type="primary" secondary :disabled="busy" @click="showMapAdd = !showMapAdd">{{ showMapAdd ? '收起' : '展开' }}</n-button>
        <n-form v-if="showMapAdd" label-placement="top">
          <n-grid cols="1 s:2" responsive="screen" :x-gap="12">
            <n-gi><n-form-item label="外部端口"><n-input v-model:value="mapForm.fromPort" placeholder="如 9000" /></n-form-item></n-gi>
            <n-gi><n-form-item label="内部端口"><n-input v-model:value="mapForm.toPort" placeholder="如 80" /></n-form-item></n-gi>
            <n-gi><n-form-item label="内网 IP"><n-input v-model:value="mapForm.ip_address" :placeholder="lanPrefix + '100'" /></n-form-item></n-gi>
            <n-gi><n-form-item label="协议"><n-select v-model:value="mapForm.protocol" :options="protoOpts" /></n-form-item></n-gi>
          </n-grid>
          <n-form-item label="备注"><n-input v-model:value="mapForm.comment" placeholder="可空" /></n-form-item>
          <n-button type="primary" block :loading="busy" :disabled="busy" @click="addMapRule">添加规则</n-button>
        </n-form>
      </n-space>
    </n-card>

      </n-tab-pane>
      <n-tab-pane name="exposure" tab="外网访问">
        <n-space vertical :size="12">
    <n-card title="DMZ">
      <n-space justify="space-between" align="center">
        <span>DMZ 开关（切换时需确认）</span>
        <n-switch :value="fw.DMZEnable" :checked-value="'1'" :unchecked-value="'0'" size="large" :disabled="busy || loading || !['0', '1'].includes(fw.DMZEnable)" @update:value="toggleDmz" />
      </n-space>
      <n-form label-placement="top" style="margin-top:12px">
        <n-form-item label="DMZ 主机 IP"><n-input v-model:value="fw.DMZIPAddress" :placeholder="lanPrefix + '100'" /></n-form-item>
      </n-form>
      <p class="tip">开启后该主机的所有端口将直接暴露给外网，存在安全风险，仅在明确需要时使用；关闭时无需填写 IP。</p>
    </n-card>

    <n-card title="UPnP">
      <n-space justify="space-between" align="center">
        <span>UPnP（允许内网程序自动申请端口映射）</span>
        <n-switch :value="fw.upnpEnabled" :checked-value="'1'" :unchecked-value="'0'" size="large" :disabled="busy || loading || !['0', '1'].includes(fw.upnpEnabled)" @update:value="toggleUpnp" />
      </n-space>
      <p class="tip">便于游戏联机、投屏等场景，但会降低网络隔离性；与上方的端口转发相互独立。</p>
    </n-card>

        </n-space>
      </n-tab-pane>
      <n-tab-pane name="security" tab="系统安全">
    <n-card title="系统安全">
      <n-space justify="space-between" align="center">
        <span>忽略 WAN 端 Ping（不响应外网探测）</span>
        <n-switch :value="fw.WANPingFilter" :checked-value="'1'" :unchecked-value="'0'" size="large" :disabled="busy || loading || !['0', '1'].includes(fw.WANPingFilter) || !['0', '1'].includes(fw.RemoteManagement)" @update:value="togglePing" />
      </n-space>
      <p class="tip">开启后外网无法通过 ping 探测设备，降低被扫描风险。</p>
    </n-card>
      </n-tab-pane>
    </n-tabs>
  </n-space>
</template>

<style scoped>
.tip{color:var(--dim);font-size:12px;margin-top:10px}
</style>
