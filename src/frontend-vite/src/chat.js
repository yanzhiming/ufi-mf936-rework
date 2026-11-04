/* 聊天视图的纯逻辑:AT 短信(/api/sms/list)按号码分组、方向判定与发送校验。
 * AT 侧事实(见 src/control-service/at_sms.c):
 *   stat 取自 +CMGL:"REC UNREAD"/"REC READ"/"STO SENT"/"STO UNSENT";
 *   发送走 AT+CMGS,不写 SIM；ss-api 将成功发送记入设备本地 outbox，agent 负责云端补传;
 *   CSCS=UCS2 单条正文上限 70 个 16 位码元，emoji 按代理对计两个码元。 */

/* REC* = 收件(左侧),STO SENT = 已存发件(右侧),STO UNSENT = 草稿(右侧标注) */
export function statRole(stat) {
  const s = String(stat || '')
  if (s.startsWith('REC')) return 'in'
  if (s === 'STO UNSENT') return 'draft'
  return 'out'
}

/* 发送校验:允许有效代理对（emoji），拒绝孤立代理项；UCS2 按 16 位码元计数 */
export function validateAtSmsText(text) {
  if (typeof text !== 'string' || !text.trim()) throw Error('请输入短信内容')
  for (let i = 0; i < text.length; i++) {
    const unit = text.charCodeAt(i)
    if (unit >= 0xD800 && unit <= 0xDBFF) {
      const low = text.charCodeAt(i + 1)
      if (low < 0xDC00 || low > 0xDFFF) throw Error('短信包含无效 Unicode 字符')
      i++
    } else if (unit >= 0xDC00 && unit <= 0xDFFF) throw Error('短信包含无效 Unicode 字符')
  }
  if (text.length > 70) throw Error('单条短信最多 70 个 UCS2 码元')
}

/* "yy/MM/DD,HH:MM:SS±zz" → "MM-DD HH:MM";解析失败原样返回 */
export function formatAtDate(s) {
  const m = /^(\d{2})\/(\d{2})\/(\d{2}),(\d{2}):(\d{2})(?::(\d{2}))?/.exec(String(s || ''))
  if (!m) return String(s || '')
  return `${m[2]}-${m[3]} ${m[4]}:${m[5]}`
}

/* AT+CMGL in UCS2 text mode exposes the 8-bit concatenation UDH as three
 * decoded code units (e.g. U+0500 U+03CF U+0301). Reassemble the parts and
 * remove those transport bytes before rendering; cloud snapshots contain the
 * same decoded segments, so this also repairs already-synced messages. */
function concatHeader(text) {
  if (text.length < 3) return null
  const words = [text.charCodeAt(0), text.charCodeAt(1), text.charCodeAt(2)]
  const bytes = words.flatMap(word => [word >> 8, word & 0xff])
  const [udhl, iei, iedl, reference, total, sequence] = bytes
  if (udhl !== 5 || iei !== 0 || iedl !== 3 || total < 2 || sequence < 1 || sequence > total) return null
  return { reference, total, sequence, text: text.slice(3) }
}

export function reassembleUdhSmsParts(messages, {
  textKey = 'text', numberKey = 'addr', timeKey = 'date', directionKey = 'stat'
} = {}) {
  if (!Array.isArray(messages)) return []
  const rows = [], groups = new Map()
  messages.forEach((message, index) => {
    const text = String(message?.[textKey] ?? '')
    const header = concatHeader(text)
    if (!header) { rows.push({ index, message }); return }
    const rawDirection = String(message?.[directionKey] ?? '')
    const direction = rawDirection.startsWith('REC') ? 'in' : rawDirection === 'STO SENT' || rawDirection === 'STO UNSENT' ? 'out' : rawDirection
    const key = [message?.[numberKey] ?? '', message?.[timeKey] ?? '', direction, header.reference, header.total].join('\u0000')
    let group = groups.get(key)
    if (!group) { group = { firstIndex: index, parts: new Map() }; groups.set(key, group) }
    if (!group.parts.has(header.sequence)) group.parts.set(header.sequence, { index, message, header })
  })

  for (const group of groups.values()) {
    const first = group.parts.get(1)
    const total = first?.header.total
    const complete = !!first && group.parts.size === total && Array.from({ length: total }, (_, i) => group.parts.has(i + 1)).every(Boolean)
    if (!complete) {
      for (const part of group.parts.values()) rows.push({
        index: part.index,
        message: { ...part.message, [textKey]: part.header.text, concatParts: [part.message] }
      })
      continue
    }
    const parts = Array.from({ length: total }, (_, i) => group.parts.get(i + 1))
    const merged = { ...first.message, [textKey]: parts.map(part => part.header.text).join(''), concatParts: parts.map(part => part.message) }
    if (parts.some(part => Object.prototype.hasOwnProperty.call(part.message, 'read'))) merged.read = parts.every(part => part.message.read)
    rows.push({ index: group.firstIndex, message: merged })
  }
  return rows.sort((a, b) => a.index - b.index).map(row => row.message)
}

/* Render helpers for SMS-only UI. Keep SMS content as plain text except for
 * explicit HTTP(S) links and likely one-time codes mentioned by code keywords. */
export function smsTextParts(value) {
  const text = String(value ?? '')
  const codeRanges = []
  const codePattern = /(?:验证码|校验码|动态码|动态密码|安全码|verification\s*code|one[-\s]?time\s*(?:password|code)|\bOTP\b)[^0-9]{0,20}([0-9]{4,8})|([0-9]{4,8})[^A-Za-z0-9]{0,16}(?:验证码|校验码|动态码|动态密码|安全码|verification\s*code|\bOTP\b)/gi
  for (const match of text.matchAll(codePattern)) {
    const code = match[1] || match[2]
    const offset = match.index + match[0].lastIndexOf(code)
    codeRanges.push({ start: offset, end: offset + code.length, type: 'code' })
  }

  const candidates = [...codeRanges]
  const linkPattern = /https?:\/\/[^\s<>"']+|www\.[^\s<>"']+/gi
  for (const match of text.matchAll(linkPattern)) {
    let url = match[0]
    while (/[.,!?;:，。！？；：、)）\]}]$/.test(url)) url = url.slice(0, -1)
    if (url) candidates.push({ start: match.index, end: match.index + url.length, type: 'link', url: /^www\./i.test(url) ? `https://${url}` : url })
  }
  candidates.sort((a, b) => a.start - b.start || (a.type === 'link' ? -1 : 1))

  const parts = []
  let cursor = 0
  for (const item of candidates) {
    if (item.start < cursor) continue
    if (item.start > cursor) parts.push({ type: 'text', text: text.slice(cursor, item.start) })
    const value = text.slice(item.start, item.end)
    parts.push(item.type === 'link' ? { type: 'link', text: value, url: item.url } : { type: 'code', text: value })
    cursor = item.end
  }
  if (cursor < text.length) parts.push({ type: 'text', text: text.slice(cursor) })
  return parts
}

/* "yy/MM/DD,HH:MM:SS±zz" → 绝对毫秒（±zz 为 1/4 小时时区偏移）；失败返回 null。
 * 用于把设备存储顺序与本地发送时间放到同一时间轴上排序（P3）。 */
export function atDateToMs(s) {
  const m = /^(\d{2})\/(\d{2})\/(\d{2}),(\d{2}):(\d{2})(?::(\d{2}))?(?:([+-])(\d{2}))?/.exec(String(s || ''))
  if (!m) return null
  const [, yy, mo, dd, hh, mi, ss, sign, qh] = m
  const ms = Date.UTC(2000 + Number(yy), Number(mo) - 1, Number(dd),
    Number(hh), Number(mi), Number(ss || 0))
  if (Number.isNaN(ms)) return null
  const offset = sign && qh ? Number(qh) * 15 * 60 * 1000 * (sign === '-' ? -1 : 1) : 0
  return ms - offset
}

/* Cloud snapshots can carry a clock offset from the modem's SCTS (the current
 * device data is exactly one day apart). Infer a stable offset from matching
 * sender/body pairs, then suppress only one-to-one cloud/device duplicates. */
export function deviceSmsRowsNotInCloud(cloudRows, deviceRows) {
  if (!Array.isArray(deviceRows) || !deviceRows.length) return []
  if (!Array.isArray(cloudRows) || !cloudRows.length) return deviceRows
  const deltas = []
  for (const device of deviceRows) {
    const deviceTs = atDateToMs(device.date)
    if (deviceTs == null) continue
    for (const cloud of cloudRows) {
      if (cloud.addr !== device.addr || cloud.text !== device.text) continue
      const cloudTs = Number(cloud.timestamp)
      if (Number.isFinite(cloudTs)) deltas.push(deviceTs - cloudTs)
    }
  }
  let clockOffset = 0
  if (deltas.length) {
    const buckets = new Map()
    for (const delta of deltas) {
      const bucket = Math.round(delta / 60000) * 60000
      buckets.set(bucket, (buckets.get(bucket) || 0) + 1)
    }
    const [candidate, count] = [...buckets.entries()].sort((a, b) => b[1] - a[1])[0]
    if (count >= 2 && count / deltas.length >= 0.6) clockOffset = candidate
  }

  const available = new Set(cloudRows.map((_, index) => index))
  const unique = []
  for (const device of deviceRows) {
    const deviceTs = atDateToMs(device.date)
    let match = -1, nearest = Infinity
    for (const index of available) {
      const cloud = cloudRows[index]
      if (cloud.addr !== device.addr || cloud.text !== device.text) continue
      const cloudTs = Number(cloud.timestamp)
      const delta = deviceTs == null || !Number.isFinite(cloudTs)
        ? 0 : Math.abs(deviceTs - clockOffset - cloudTs)
      if (delta < nearest) { nearest = delta; match = index }
    }
    if (match >= 0 && (deviceTs == null || nearest <= 120000)) available.delete(match)
    else unique.push(device)
  }
  return unique
}

/* 按发件人分组。messages 为 /api/sms/list 的 messages 原样数组。
 * 返回按最新(最大 index)倒序的会话;会话内消息按 index 升序。 */
export function groupConversations(messages) {
  if (!Array.isArray(messages)) return []
  const byAddr = new Map()
  for (const m of messages) {
    if (!m || typeof m !== 'object' || !Number.isFinite(Number(m.index))) continue
    const addr = String(m.addr || '').trim()
    if (!addr) continue
    let c = byAddr.get(addr)
    if (!c) { c = { addr, messages: [], unread: 0 }; byAddr.set(addr, c) }
    c.messages.push({ ...m, index: Number(m.index), role: statRole(m.stat) })
    if (String(m.stat) === 'REC UNREAD') c.unread++
  }
  const list = Array.from(byAddr.values())
  for (const c of list) {
    c.messages.sort((a, b) => a.index - b.index)
    c.lastIndex = c.messages[c.messages.length - 1]?.index ?? -1
    c.lastText = c.messages[c.messages.length - 1]?.text || ''
  }
  return list.sort((a, b) => b.lastIndex - a.lastIndex)
}

/* Merge durable outbox records and transient sending bubbles; AT+CMGS does not
 * save to the SIM. 消息按可信时间排序（P3）：设备消息用 AT 日期解析的时间戳，
 * 本地消息用 ts；无时间的设备消息保持存储序排在最前。 */
export function mergeLocalConversations(messages, localMessages) {
  const conversations = groupConversations(messages)
  const byAddress = new Map(conversations.map(c => [c.addr, c]))
  for (const message of Array.isArray(localMessages) ? localMessages : []) {
    const addr = String(message?.addr || '').trim()
    if (!addr) continue
    let conversation = byAddress.get(addr)
    if (!conversation) {
      conversation = { addr, messages: [], unread: 0, lastIndex: -1, lastText: '' }
      conversations.push(conversation)
      byAddress.set(addr, conversation)
    }
    conversation.localMessages ||= []
    conversation.localMessages.push(message)
  }
  for (const conversation of conversations) {
    const deviceMessages = conversation.messages.map(m => ({ ...m, ts: atDateToMs(m.date) }))
    const local = (conversation.localMessages || []).map(m => ({
      ...m,
      role: 'out',
      ts: typeof m.ts === 'number' ? m.ts : Date.now()
    }))
    /* 稳定排序：无时间戳的设备消息保持存储序在最前；其余按时间升序 */
    conversation.messages = [...deviceMessages, ...local].sort((a, b) => {
      if (a.ts == null && b.ts == null) return 0
      if (a.ts == null) return -1
      if (b.ts == null) return 1
      return a.ts - b.ts
    })
    conversation.lastText = conversation.messages[conversation.messages.length - 1]?.text || ''
  }
  return conversations
}
