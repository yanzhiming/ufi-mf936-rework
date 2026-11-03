/* APN 槽位解析（审查修复 #8）：
 * 设备以 APN_config0..19 / ipv6_APN_config0..19 返回槽位数据，槽位可能稀疏
 * （0、2 有值而 1 为空）。旧实现先过滤空槽再用数组下标覆盖槽号，导致
 * 槽 2 在页面被当作槽 1、新增可能落到已占用槽位。这里保留原始槽号，
 * 并提供显式的空槽查找。 */

export function parseApnSlot(v, slot) {
  if (typeof v !== 'string' || !v || v === 'undefined') return null
  const a = v.split('($)')
  if (!a[0]) return null
  return {
    index: slot, /* 设备原始槽号，绝不重编号 */
    name: a[0],
    pdp: a[7] || '',
    complete: a.length >= 13,
    stack: {
      apn: a[1] || '',
      auth: (a[4] || '').toLowerCase(),
      username: a[5] || '',
      password: a[6] || '',
      dnsMode: a[10] || '',
      dns1: a[11] || '',
      dns2: a[12] || ''
    }
  }
}

/* 解析全部槽位：profiles 以 IPv4 槽为锚（与原实现一致），IPv6 栈按名称合并；
 * usedSlots 是两个地址族的并集，用于防止新增覆盖仅 IPv6 的槽。 */
export function parseApnSlots(j) {
  const v4 = Array.from({ length: 20 }, (_, i) => parseApnSlot(j?.[`APN_config${i}`], i)).filter(Boolean)
  const v6 = Array.from({ length: 20 }, (_, i) => parseApnSlot(j?.[`ipv6_APN_config${i}`], i)).filter(Boolean)
  const profiles = v4.map(p => {
    const other = v6.find(x => x.name === p.name)
    return {
      ...p,
      v4: p.stack,
      v6: other?.stack,
      complete: p.complete && (p.pdp === 'IP' || !!other?.complete)
    }
  })
  const usedSlots = new Set([...v4, ...v6].map(p => p.index))
  return { profiles, usedSlots }
}

/* 新增 APN 的目标槽位：跳过预设槽 0，返回最小的未占用槽；无空槽返回 null */
export function firstFreeSlot(usedSlots, max = 20) {
  const used = usedSlots instanceof Set ? usedSlots : new Set(usedSlots)
  for (let s = 1; s < max; s++) if (!used.has(s)) return s
  return null
}
