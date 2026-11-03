// Values and field names follow the MF936 factory service dispatcher.
export function buildTsw(enabled, wake, sleep) {
  if (!['0', '1'].includes(enabled)) throw new Error('定时开关状态无效')
  const body = { goformId: 'SAVE_TSW', web_wake_switch: enabled, web_sleep_switch: enabled }
  if (enabled === '1') {
    const parse = value => {
      if (!/^([01]\d|2[0-3]):[0-5]\d$/.test(value)) throw new Error('时间须为 HH:MM')
      const [h, m] = value.split(':').map(Number)
      return h * 60 + m
    }
    if (Math.abs(parse(wake) - parse(sleep)) < 10) throw new Error('开启与关闭时间至少相差 10 分钟')
    body.web_wake_time = wake; body.web_sleep_time = sleep
  }
  return body
}
export function validNetworkUnlockCode(code) { return /^[0-9a-fA-F]{16}$/.test(code) }
export function buildFastboot(enabled, hardReboot) {
  if (!['0', '1'].includes(enabled) || !['0', '1'].includes(hardReboot)) throw new Error('设备启动状态不完整')
  return { goformId:'MGMT_CONTROL_POWER_ON_SPEED', mgmt_quicken_power_on:enabled, need_hard_reboot:hardReboot }
}
