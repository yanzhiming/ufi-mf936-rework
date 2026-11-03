// The firmware limits SSIDs by encoded bytes, not JavaScript characters.
export function validSsid(value) {
  return typeof value === 'string' && value.trim().length > 0 &&
    !/[\x00-\x1f\x7f]/.test(value) && new TextEncoder().encode(value.trim()).length <= 32
}

// WPA passphrases accepted by the stock form are 8–63 printable ASCII bytes.
export function validWpaPassphrase(value) {
  return typeof value === 'string' && /^[\x20-\x7e]{8,63}$/.test(value)
}

// Some real firmware returns an empty HT_MCS; presence, not truthiness, matters.
export function hasWifiAdvancedState(state) {
  const required = ['WirelessMode', 'wifi_band', 'wifi_11n_cap', 'MAX_Access_num', 'm_MAX_Access_num', 'WscModeOption']
  return required.every(key => state[key] != null && String(state[key]) !== '') &&
    (state.wifi_band === 'a' || state.HT_MCS != null)
}

/* MAC 黑名单快照比较（审查修复 #18）：SET_WIFI_MAC_FILTER 是整份名单写入。
 * 保存前必须比较设备当前 ACL 与页面加载时的快照，其他会话的新改动
 * 不能被旧快照覆盖。返回 true 表示设备侧已变化，应要求重新加载。 */
export function aclSnapshotChanged(current, snapshot) {
  const norm = acl => {
    if (!acl) return { mode: '0', macs: [] }
    if (typeof acl !== 'object') return null
    return {
      mode: String(acl.mode ?? '0'),
      macs: String(acl.macs ?? '')
        .split(/[;,]+/)
        .map(x => x.trim().toUpperCase())
        .filter(Boolean)
    }
  }
  const a = norm(current), b = norm(snapshot)
  if (!a || !b) return true
  if (a.mode !== b.mode) return true
  if (a.macs.length !== b.macs.length) return true
  return a.macs.some((mac, i) => mac !== b.macs[i])
}
