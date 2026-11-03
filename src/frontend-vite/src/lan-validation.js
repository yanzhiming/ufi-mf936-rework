// Validate the entire LAN configuration before a change can disconnect clients.
const ipNumber = value => {
  const text = String(value ?? '').trim()
  if (!/^\d{1,3}(?:\.\d{1,3}){3}$/.test(text)) return null
  const parts = text.split('.').map(Number)
  if (parts.some(n => n > 255)) return null
  return parts.reduce((n, part) => ((n << 8) | part) >>> 0, 0)
}

export function validateLanSettings(form) {
  const router = ipNumber(form.lanIp), mask = ipNumber(form.lanNetmask)
  if (router === null || mask === null) return '管理 IP 或子网掩码格式不正确'
  const inverse = (~mask) >>> 0
  if (!mask || (inverse & (inverse + 1)) !== 0 || inverse < 3) return '子网掩码须连续，且至少保留两个主机地址'
  const network = (router & mask) >>> 0, broadcast = (network | inverse) >>> 0
  if (router === network || router === broadcast) return '管理 IP 不能是网络地址或广播地址'
  if (!['SERVER', 'DISABLE'].includes(form.lanDhcpType)) return 'DHCP 状态未知，请刷新后重试'
  if (form.lanDhcpType === 'DISABLE') return ''
  const start = ipNumber(form.dhcpStart), end = ipNumber(form.dhcpEnd)
  if (start === null || end === null) return 'DHCP 地址池起止 IP 格式不正确'
  if ((start & mask) >>> 0 !== network || (end & mask) >>> 0 !== network || start <= network || end >= broadcast) return '地址池必须位于管理 IP 网段内，且不能包含网络地址或广播地址'
  if (start > end) return '地址池起始地址不能大于结束地址'
  if (start <= router && router <= end) return '地址池不能包含设备管理 IP'
  if (!/^\d+$/.test(String(form.dhcpLease).trim()) || Number(form.dhcpLease) < 1) return '租期需为正整数（小时）'
  return ''
}

/* 管理地址变更保护（审查修复 #9）：
 * 新后台的 ss-api 监听地址、Host/Origin 校验与开机就绪检查当前都固定
 * 192.168.0.1；把设备改到其他网段会让本后台无法访问甚至开机不再启动。
 * 在完整支持并验证动态 LAN 迁移之前，拒绝通过本页面修改管理 IP。 */
export function managementIpChangeBlocked(currentIp, newIp) {
  const cur = String(currentIp ?? '').trim()
  const next = String(newIp ?? '').trim()
  if (!cur) return '当前管理地址未知，已禁止修改；请刷新后重试'
  if (cur === next) return ''
  return '本后台暂不支持修改管理地址：监听、Host/Origin 校验与开机就绪检查固定为 ' + cur +
    '，改到其他网段会使新后台无法访问。如需变更，请先在原厂后台操作并按运维文档同步更新部署配置。'
}
