/* 流量用量解析（审查修复 #19）：
 * 固件返回缺失、空或非数字的月流量时是"未知"，不能当成 0 显示为低用量。 */

const numericOrNull = v => {
  const s = String(v ?? '').trim()
  return /^\d+$/.test(s) ? Number(s) : null
}

export function classifyMonthly(j) {
  return {
    tx: numericOrNull(j?.monthly_tx_bytes),
    rx: numericOrNull(j?.monthly_rx_bytes),
    time: numericOrNull(j?.monthly_time)
  }
}

/* 当前模式所需的分量是否未知：data 模式需要 tx 与 rx，time 模式需要 time */
export function usageUnknown(monthly, mode) {
  if (!monthly) return true
  return mode === 'time'
    ? monthly.time == null
    : (monthly.tx == null || monthly.rx == null)
}
