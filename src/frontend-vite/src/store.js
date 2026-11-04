/* 全局状态:模拟数据源(MOCK)+ 轮询共享
 * Shadowsocks 代理功能已移除(2026-11-02),仅保留设备状态轮询。 */
import { reactive } from 'vue'
import { api, STATUS_CMDS, MOCK } from './api.js'

let pollVersion = 0
let pollInFlight = null

export const store = reactive({
  loggedIn: false,
  cloudBound: false,
  status: {
    signalbar: 0, network_type: '—', network_provider: '—', ppp_status: '—',
    wan_ipaddr: '—', m_SSID: '—', m_MAX_Access_num: 0,
    battery_capacity: null, battery_charging: '', battery_vol_percent: null,
    wifi_cur_state: '0', sta_count: 0, m_sta_count: 0,
    spn_name_data: '—', simcard_roam: '0', check_web_conflict: '0', dial_mode: '—',
    sim_iccid: '—', msisdn: '—', model_name: 'MF936', hardware_version: '—',
    wa_inner_version: '—', imei: '—', LocalDomain: '192.168.0.1',
    lan_ipaddr: '192.168.0.1', mac_address: '—', pin_status: '0', modem_main_state: '—'
  },
  deviceOnline: false,
  invalidatePoll() { pollVersion++; pollInFlight = null; this.deviceOnline = false },
  async poll() {
    if (pollInFlight) return pollInFlight
    const version = pollVersion
    const task = (async () => {
    try {
      const j = MOCK ? {
        signalbar: 3, network_type: 'LTE', network_provider: '演示运营商',
        ppp_status: 'ppp_connected', wan_ipaddr: '—', m_SSID: '演示热点',
        m_MAX_Access_num: 3, battery_capacity: 81, battery_vol_percent: 81, battery_charging: '1',
        sim_iccid: '—', msisdn: '—', hardware_version: '—', wa_inner_version: '—', imei: '—',
        modem_main_state: 'modem_init_complete'
      } : await api.status(STATUS_CMDS)
      if (version !== pollVersion || !this.loggedIn) return
      Object.assign(this.status, j)
      this.deviceOnline = true
    } catch { if (version === pollVersion && this.loggedIn) this.deviceOnline = false }
    })()
    pollInFlight = task
    try { await task } finally { if (pollInFlight === task) pollInFlight = null }
  }
})

export const fmtSize = n =>
  n >= 1073741824 ? (n / 1073741824).toFixed(2) + ' GB'
  : n >= 1048576 ? (n / 1048576).toFixed(1) + ' MB'
  : n >= 1024 ? (n / 1024).toFixed(1) + ' KB' : (n || 0) + ' B'
