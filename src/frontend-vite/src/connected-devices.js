const macPattern = /^([0-9A-F]{2}:){5}[0-9A-F]{2}$/
const normalizedMac = value => String(value || '').trim().toUpperCase()

function validClientIp(value) {
  const parts = String(value || '').split('.')
  return parts.length === 4 && parts.every(part => /^(0|[1-9]\d{0,2})$/.test(part) && Number(part) <= 255) && Number(parts[0]) !== 127 && value !== '0.0.0.0'
}

export function parseStations(value) {
  if (typeof value === 'string') {
    if (!value.trim()) return []
    try { value = JSON.parse(value) } catch { return null }
  }
  return Array.isArray(value) ? value : null
}

/* Device writes require an unambiguous current client and target in a fresh
 * station list. The socket peer must be a directly connected Wi-Fi client. */
export function identifyOtherDevice(ip, value, targetMac) {
  const mac = normalizedMac(targetMac)
  if (!macPattern.test(mac)) throw new Error('设备 MAC 地址无效')
  if (!validClientIp(ip)) throw new Error('无法确认当前访问设备，已取消操作')
  const stations = parseStations(value)
  if (!stations) throw new Error('设备列表不可用，已取消操作')
  const clients = stations.filter(row => row && String(row.ip_addr || '') === ip)
  const targets = stations.filter(row => row && normalizedMac(row.mac_addr) === mac)
  if (clients.length !== 1 || targets.length !== 1) throw new Error('无法唯一确认访问设备或目标设备，已取消操作')
  const self = clients[0], target = targets[0]
  const selfMac = normalizedMac(self.mac_addr)
  if (!macPattern.test(selfMac) || stations.filter(row => row && normalizedMac(row.mac_addr) === selfMac).length !== 1) throw new Error('无法唯一确认当前访问设备，已取消操作')
  if (selfMac === mac) throw new Error('不能操作当前访问设备')
  if (!validClientIp(target.ip_addr) || stations.filter(row => row && String(row.ip_addr || '') === target.ip_addr).length !== 1) throw new Error('无法唯一确认目标设备，已取消操作')
  return { self, target, selfMac, targetMac: mac }
}

/* Preserve existing MAC/name pairing; never enable a disabled blacklist that
 * already contains the current client. Reject malformed snapshots. */
export function prepareBlacklist(state, selfMac, targetMac, targetName) {
  selfMac = normalizedMac(selfMac)
  targetMac = normalizedMac(targetMac)
  if (!macPattern.test(selfMac) || !macPattern.test(targetMac) || selfMac === targetMac) throw new Error('无法确认访问设备或目标设备')
  if (state?.WscModeOption == null || String(state.WscModeOption) === '' || String(state.WscModeOption) === '1') throw new Error('WPS 正在运行或状态不可用，无法修改黑名单')
  if (!['0','2'].includes(String(state.ACL_mode)) || typeof state.wifi_mac_black_list !== 'string' || typeof state.wifi_hostname_black_list !== 'string') throw new Error('黑名单状态不完整，已取消修改')
  let rawMacs = state.wifi_mac_black_list.split(';')
  let names = state.wifi_hostname_black_list.split(';')
  if (rawMacs.length === 1 && rawMacs[0] === '') rawMacs = []
  else if (rawMacs.at(-1) === '') {
    rawMacs.pop()
    if (names.at(-1) === '') names.pop()
  }
  if (names.length === 1 && names[0] === '') names = []
  const macs = rawMacs.map(normalizedMac)
  if (macs.some(mac => !macPattern.test(mac)) || new Set(macs).size !== macs.length || names.length > macs.length || names.some(name => /[\x00-\x1f\x7f]/.test(name))) throw new Error('现有黑名单格式异常，已取消修改')
  if (macs.includes(selfMac)) throw new Error('当前设备已在名单中，启用黑名单会断开自己，已取消操作')
  if (macs.includes(targetMac)) throw new Error('设备已在黑名单中')
  if (macs.length >= 32) throw new Error('黑名单已达 32 条上限')
  const name = String(targetName || '')
  if (/[;\x00-\x1f\x7f]/.test(name)) throw new Error('设备名称含无法保存的字符，请先改名')
  while (names.length < macs.length) names.push('')
  return {
    goformId: 'WIFI_MAC_FILTER', ACL_mode: '2', macFilteringMode: '2',
    wifi_mac_black_list: [targetMac, ...macs].join(';'),
    wifi_hostname_black_list: [name, ...names].join(';')
  }
}
