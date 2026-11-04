/* API 层:goform(原后端)+ 独立代理控制服务
 * 登录算法(从固件 webui 逆向):大写SHA256(大写SHA256(pw) + LD令牌) */

/* 紧凑 SHA256(小写hex输出;设备端用其大写形式) */
const SHA256 = (() => {
  const K = [0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2]
  const rr = (x, n) => (x >>> n) | (x << (32 - n))
  return function (ascii) {
    const msg = unescape(encodeURIComponent(ascii)), l = msg.length, words = []
    for (let i = 0; i < l; i++) words[i >> 2] = (words[i >> 2] || 0) | (msg.charCodeAt(i) << (24 - (i % 4) * 8))
    words[l >> 2] |= 0x80 << (24 - (l % 4) * 8)
    const wl = (((l + 8) >> 6) + 1) * 16, w = new Array(wl).fill(0)
    for (let i = 0; i < words.length; i++) w[i] = words[i] | 0
    w[wl - 1] = l * 8
    let H = [0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19]
    for (let i = 0; i < wl; i += 16) {
      const g = new Array(64).fill(0)
      for (let t = 0; t < 16; t++) g[t] = w[i + t]
      for (let t = 16; t < 64; t++) {
        const s0 = rr(g[t-15],7) ^ rr(g[t-15],18) ^ (g[t-15] >>> 3)
        const s1 = rr(g[t-2],17) ^ rr(g[t-2],19) ^ (g[t-2] >>> 10)
        g[t] = (g[t-16] + s0 + g[t-7] + s1) | 0
      }
      let [a,b,c,d,e,f,g2,h] = [...H]
      for (let t = 0; t < 64; t++) {
        const S1 = rr(e,6)^rr(e,11)^rr(e,25), ch = (e&f)^(~e&g2)
        const t1 = (h + S1 + ch + K[t] + g[t]) | 0
        const S0 = rr(a,2)^rr(a,13)^rr(a,22), mj = (a&b)^(a&c)^(b&c)
        const t2 = (S0 + mj) | 0
        h=g2; g2=f; f=e; e=(d+t1)|0; d=c; c=b; b=a; a=(t1+t2)|0
      }
      H = [(H[0]+a)|0,(H[1]+b)|0,(H[2]+c)|0,(H[3]+d)|0,(H[4]+e)|0,(H[5]+f)|0,(H[6]+g2)|0,(H[7]+h)|0]
    }
    return H.map(x => ('00000000' + ((x >>> 0).toString(16))).slice(-8)).join('')
  }
})()
/* 大写 SHA256:登录与改密码都使用其大写十六进制形式 */
export const SHAU = s => SHA256(s).toUpperCase()

// 演示必须显式指定；设备地址变化时不能自动显示伪造数据。
export const MOCK = new URLSearchParams(location.search).get('mock') === '1'
function requireDevice() { if (MOCK) throw new Error('演示模式无法访问或修改设备') }
const authHeaders = () => {
  const token = sessionStorage.getItem('controlToken') || document.cookie.split(';').map(x => x.trim()).find(x => x.startsWith('UFIControlToken='))?.slice('UFIControlToken='.length)
  return token ? { Authorization: `Bearer ${token}` } : {}
}

async function gget(cmds, ms = 15000, extra = {}) {
  requireDevice()
  const ac = new AbortController()
  const t = setTimeout(() => ac.abort(), ms)
  try {
    // goahead uses a different dispatcher for multi_data=1. Special commands
    // such as ConnectionMode and sms_data_total require the single form.
    const params = new URLSearchParams({ isTest: 'false', cmd: cmds, ...(cmds.includes(',') ? { multi_data: '1' } : {}), ...extra })
    const r = await fetch(`/goform/goform_get_cmd_process?${params}`, { signal: ac.signal, headers: authHeaders() })
    if (!r.ok) throw new Error('goform http ' + r.status)
    return r.json()
  } catch (e) {
    if (e.name === 'AbortError') throw new Error('设备查询超时')
    throw e
  } finally { clearTimeout(t) }
}
async function gset(params, ms = 20000) {
  requireDevice()
  const body = new URLSearchParams({ isTest: 'false', ...params })
  const ac = new AbortController()
  const t = setTimeout(() => ac.abort(), ms)
  try {
    const r = await fetch('/goform/goform_set_cmd_process', {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded', ...authHeaders() },
      body,
      signal: ac.signal
    })
    if (!r.ok) throw new Error('goform http ' + r.status)
    return r.json()
  } catch (e) {
    if (e.name === 'AbortError') throw new Error('设备请求超时')
    throw e
  } finally { clearTimeout(t) }
}

/* UTF-8 安全 Base64(PASSWORD_ENCODE 双向;原厂对 WiFi 口令使用) */
export const b64e = s => btoa(String.fromCharCode(...new TextEncoder().encode(s)))
export const b64d = s => new TextDecoder().decode(Uint8Array.from(atob(s), c => c.charCodeAt(0)))

/* Empty counters are unknown, not zero. An absent SIM must never be shown as
 * permanently locked just because the modem returns empty counters. */
export function classifySimLock(j) {
  const state = String(j?.modem_main_state ?? '')
  const pin = String(j?.pinnumber ?? '')
  const puk = String(j?.puknumber ?? '')
  if (!state) return 'unknown'
  if (['modem_sim_undetected', 'modem_undetected'].includes(state)) return 'ready'
  if (state === 'modem_sim_destroy' || puk === '0') return 'puk_locked'
  if (state === 'modem_waitpuk' || (pin === '0' && /^\d+$/.test(puk) && Number(puk) > 0)) return 'puk'
  if (state === 'modem_waitpin') return 'pin'
  if (['modem_detected', 'modem_sim_state', 'modem_handover', 'modem_imsi_lock', 'modem_online', 'modem_offline'].includes(state)) return 'unknown'
  return 'ready'
}

/* 写操作的 AD 令牌(原厂分发器同公式):SHA256_UPPER(SHA256_UPPER(wa_inner_version+cr_version)+RD)
 * LOGIN/SET_WEB_LANGUAGE 是固件豁免;LOGOUT 保持无 AD 可用(控制服务放行)。
 * rd0/rd1 登录后缓存,RD 每次写入前现取。 */
let rd0 = '', rd1 = ''
async function cacheVersions() {
  try { const j = await gget('wa_inner_version,cr_version'); rd0 = j.wa_inner_version || ''; rd1 = j.cr_version || '' } catch {}
}
async function buildAD() {
  if (!rd0 || !rd1) await cacheVersions()
  if (!rd0 || !rd1) throw new Error('无法读取设备版本号，请重新登录后再试')
  const rd = (await gget('RD')).RD
  if (!rd) throw new Error('设备未返回 RD 令牌，已取消写入')
  return SHAU(SHAU(rd0 + rd1) + rd)
}

/* 模块级写入函数:api.write 与 logout 共用。除 LOGIN(不经过此函数)外
 * 都尽量携带 AD;LOGOUT 构造失败时退回无 AD(登出必须始终可达)。 */
async function deviceWrite(params) {
  requireDevice()
  const payload = { ...params }
  try {
    payload.AD = await buildAD()
  } catch {
    if (params.goformId !== 'LOGOUT') throw new Error('无法生成设备写令牌(AD)，请重新登录后重试')
  }
  return gset(payload)
}

export const api = {
  async diagnostics() {
    requireDevice()
    const r = await fetch('/api/diagnostics', { headers: authHeaders(), cache: 'no-store' })
    const j = await r.json().catch(() => ({}))
    if (!r.ok || !j.ok) throw new Error(j.error || '读取设备诊断失败（HTTP ' + r.status + '）')
    return j
  },
  async diagnosticCommand(command) {
    requireDevice()
    const r = await fetch('/api/diagnostics/command', {
      method: 'POST', headers: { ...authHeaders(), 'Content-Type': 'application/json' },
      body: JSON.stringify({ command })
    })
    const j = await r.json().catch(() => ({}))
    if (!r.ok || !j.ok) throw new Error(j.error || '诊断指令执行失败（HTTP ' + r.status + '）')
    return j
  },
  async cloudBinding() {
    requireDevice()
    const r = await fetch('/api/cloud-binding', { headers: authHeaders() })
    const j = await r.json().catch(() => ({}))
    if (!r.ok || !j.ok) throw new Error(j.error || '读取云端绑定状态失败（HTTP ' + r.status + '）')
    return j
  },
  async saveCloudBinding(settings) {
    requireDevice()
    const r = await fetch('/api/cloud-binding', {
      method: 'POST',
      headers: { ...authHeaders(), 'Content-Type': 'application/json' },
      body: JSON.stringify(settings)
    })
    const j = await r.json().catch(() => ({}))
    if (!r.ok || !j.ok) throw new Error(j.error || '保存云端绑定失败（HTTP ' + r.status + '）')
    return j
  },
  async cloudMessages() {
    requireDevice()
    const r = await fetch('/api/cloud-messages', { headers: authHeaders() })
    const j = await r.json().catch(() => ({}))
    if (!r.ok || !j.ok) throw new Error(j.error || '读取云端短信失败（HTTP ' + r.status + '）')
    return j
  },
  async storageUpload(path, file) {
    requireDevice()
    const ad = await buildAD()
    const r = await fetch('/api/sd/upload?' + new URLSearchParams({path}), {
      method: 'POST', headers: { ...authHeaders(), 'Content-Type': 'application/octet-stream', 'X-Device-AD': ad }, body: file
    })
    if (!r.ok) throw new Error('SD 上传失败（HTTP ' + r.status + '）')
    const result = await r.json()
    if (!result.ok) throw new Error('设备未确认上传')
  },
  async storageDownload(path) {
    requireDevice()
    const r = await fetch('/api/sd/ticket', { method: 'POST', headers: { ...authHeaders(), 'Content-Type': 'application/x-www-form-urlencoded' }, body: new URLSearchParams({path}) })
    if (!r.ok) throw new Error('无法取得下载许可（HTTP ' + r.status + '）')
    const j = await r.json()
    if (!/^[0-9a-f]{64}$/.test(j.ticket)) throw new Error('设备返回了无效的下载许可')
    return '/api/sd/file?ticket=' + j.ticket
  },
  /* AT 短信引擎（ss-api /api/sms/*，控制令牌认证） */
  async smsRequest(path, opts = {}) {
    requireDevice()
    const r = await fetch(path, { headers: { ...authHeaders(), ...(opts.body ? { 'Content-Type': 'application/json' } : {}) }, ...opts })
    const j = await r.json().catch(() => ({}))
    if (j.error === 'at unavailable') { const e = new Error('短信模块不可用，请检查 AT 口后重试'); e.code = 'AT_UNAVAILABLE'; throw e }
    if (!r.ok || !j.ok) throw new Error(j.error ? '短信操作失败：' + j.error : '短信操作失败（HTTP ' + r.status + '）')
    return j
  },
  smsList(stat = 'all') { return this.smsRequest('/api/sms/list?stat=' + stat) },
  smsOutbox() { return this.smsRequest('/api/sms/outbox') },
  cloudSmsDelete(id) { return this.smsRequest('/api/cloud-messages/delete', { method: 'POST', body: JSON.stringify({ id }) }) },
  smsUnread() { return this.smsRequest('/api/sms/unread') },
  smsSend(number, text) { return this.smsRequest('/api/sms/send', { method: 'POST', body: JSON.stringify({ number, text }) }) },
  /* addr/text 供服务端做身份一致性检查（#17）：槽位被复用或已空时拒绝删除 */
  smsDelete(index, addr, text) {
    return this.smsRequest('/api/sms/delete', { method: 'POST', body: JSON.stringify({ index, ...(addr ? { addr } : {}), ...(text ? { text } : {}) }) })
  },
  async clientIP() {
    requireDevice()
    const r = await fetch('/api/client-ip', { headers: authHeaders() })
    if (!r.ok) throw new Error('无法确认访问设备地址')
    return (await r.json()).ip
  },
  /* 登录/会话 */
  /* 通过本控制服务执行原厂 LOGIN：密码校验由原厂完成；登录成功时控制服务
   * 在响应头下发 X-Control-Token，前端自动存为控制令牌（登录页不再手工输入）。 */
  async deviceLogin(finalHash) {
    const body = new URLSearchParams({ isTest: 'false', goformId: 'LOGIN', password: finalHash })
    const ac = new AbortController()
    const t = setTimeout(() => ac.abort(), 20000)
    try {
      const r = await fetch('/goform/goform_set_cmd_process', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body, signal: ac.signal
      })
      if (!r.ok) throw new Error('goform http ' + r.status)
      const j = await r.json()
      const token = r.headers && typeof r.headers.get === 'function' ? r.headers.get('X-Control-Token') : null
      if (token && /^[0-9a-fA-F]{64}$/.test(token)) sessionStorage.setItem('controlToken', token)
      return String(j.result ?? '')
    } catch (e) {
      if (e.name === 'AbortError') throw new Error('设备请求超时')
      throw e
    } finally { clearTimeout(t) }
  },
  async loginResult(pw) {
    if (MOCK) return pw ? '0' : '3'
    sessionStorage.removeItem('uhi')
    const inner = SHAU(pw)
    const ld = (await gget('LD')).LD
    const fin = SHAU(inner + ld)
    const result = await this.deviceLogin(fin)
    if (result === '0' || result === '4') {
      /* 仅存中间哈希(刷新静默重登用):不落盘、不含明文、关标签即失效 */
      sessionStorage.setItem('uhi', inner)
      await cacheVersions()
      return result
    }
    return result
  },
  async login(pw) { return ['0', '4'].includes(await this.loginResult(pw)) },
  async simStatus() {
    if (MOCK) return { modem_main_state: 'modem_init_complete', pinnumber: '', puknumber: '' }
    return gget('modem_main_state,pinnumber,puknumber')
  },
  /* 刷新后恢复会话:用中间哈希 + 新 LD 重算最终口令；登录响应会重新下发令牌 */
  async restore() {
    if (MOCK) return true
    const inner = sessionStorage.getItem('uhi')
    if (!inner) return false
    try {
      const ld = (await gget('LD')).LD
      const result = await this.deviceLogin(SHAU(inner + ld))
      if (result === '0' || result === '4') { await cacheVersions(); return true }
      return false
    } catch { return false }
  },
  async logout() {
    sessionStorage.removeItem('uhi')
    document.cookie = 'UFIControlToken=; Path=/; Max-Age=0; SameSite=Strict'
    if (MOCK) { rd0 = rd1 = ''; sessionStorage.removeItem('controlToken'); return }
    /* 实测本固件 LOGOUT 也要求 AD;失败时退回无 AD 尝试 */
    try { await deviceWrite({ goformId: 'LOGOUT' }) }
    catch { try { await gset({ goformId: 'LOGOUT' }) } catch {} }
    finally { rd0 = rd1 = ''; sessionStorage.removeItem('controlToken') }
  },
  /* 状态查询 */
  status: (cmds) => gget(cmds),
  query(cmds, params = {}) {
    const permitted = new Set(['page', 'data_per_page', 'mem_store', 'tags', 'order_by', 'filter', 'sort', 'order', 'index', 'path', 'num', 'type', 'sms_cmd', 'orderBy', 'isAsc', 'pbm_location'])
    if (Object.keys(params).some(k => !permitted.has(k))) throw new Error('设备查询参数不受支持')
    return gget(cmds, 15000, params)
  },
  /* 轮询异步动作的结果标志(连接/断开/恢复出厂/选网等) */
  async pollFlag(cmd, match, { interval = 1000, timeout = 30000, once = null } = {}) {
    requireDevice()
    if (once) { try { const j0 = await gget(cmd); if (match(j0)) return j0 } catch {} }
    const deadline = Date.now() + timeout
    for (;;) {
      await new Promise(r => setTimeout(r, interval))
      const j = await gget(cmd)
      if (match(j)) return j
      if (Date.now() > deadline) throw new Error('设备状态等待超时(' + cmd + ')')
    }
  },
  /* 带 AD 令牌的设备写入。原厂部分回调是合成的:返回值不代表生效,
   * 调用方必须写后重读相关状态确认。 */
  write: (params) => deviceWrite(params)
}

/* 常用状态字段包 */
export const STATUS_CMDS = [
  'signalbar','network_type','network_provider','ppp_status','wan_ipaddr',
  'm_SSID','m_MAX_Access_num','battery_capacity','battery_charging',
  'battery_vol_percent','wifi_cur_state','sta_count','m_sta_count',
  'spn_name_data','simcard_roam','check_web_conflict','dial_mode',
  'sim_iccid','msisdn','model_name','hardware_version','wa_inner_version',
  'imei','LocalDomain','lan_ipaddr','mac_address','pin_status','modem_main_state'
].join(',')
