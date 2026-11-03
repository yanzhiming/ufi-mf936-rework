import { test } from 'node:test'
import assert from 'node:assert/strict'

globalThis.location = { search: '' }
globalThis.sessionStorage = { getItem: () => null }
let error = ''
globalThis.fetch = async () => ({ status: 503, ok: false, json: async () => ({ ok: false, error }) })
const { api } = await import('../src/api.js')

test('短信错误区分 AT 口不可用和其他设备发送失败', async () => {
  error = 'at unavailable'
  await assert.rejects(() => api.smsList(), e => e.code === 'AT_UNAVAILABLE')
  error = 'CMS ERROR'
  await assert.rejects(() => api.smsSend('10086', 'test'), e => e.code !== 'AT_UNAVAILABLE' && /CMS ERROR/.test(e.message))
})

test('删除请求携带身份字段（P2 #17）', async () => {
  const { api } = await import('../src/api.js')
  let seen = null
  globalThis.fetch = async (path, opts) => {
    seen = { path, body: JSON.parse(opts.body) }
    return { status: 200, ok: true, json: async () => ({ ok: true }) }
  }
  await api.smsDelete(9, '10086', '你好')
  assert.equal(seen.body.index, 9)
  assert.equal(seen.body.addr, '10086')
  assert.equal(seen.body.text, '你好')
  await api.smsDelete(5)
  assert.deepEqual(seen.body, { index: 5 }, '缺省时不携带身份字段')
})
