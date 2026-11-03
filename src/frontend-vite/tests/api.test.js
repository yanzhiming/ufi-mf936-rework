import { test, beforeEach } from 'node:test'
import assert from 'node:assert/strict'

globalThis.location = { search: '' }
const session = new Map()
globalThis.sessionStorage = { setItem: (k, v) => session.set(k, v), getItem: k => session.get(k), removeItem: k => session.delete(k) }
let result = '0', writes = [], reads = [], loginToken = null
globalThis.fetch = async (url, options = {}) => {
  if (options.method === 'POST') {
    writes.push(Object.fromEntries(options.body))
    return { ok: true, json: async () => ({ result }), headers: { get: n => n === 'X-Control-Token' ? loginToken : null } }
  }
  reads.push(String(url))
  const cmd = new URL(url, 'http://device').searchParams.get('cmd')
  return { ok: true, json: async () => cmd === 'LD' ? { LD: 'nonce' } : cmd === 'RD' ? { RD: 'write-nonce' } : { wa_inner_version: 'a', cr_version: 'b' } }
}
const { api, SHAU } = await import('../src/api.js')
beforeEach(() => { session.clear(); writes = []; reads = []; result = '0' })
test('single commands use the stock dispatcher and field batches use multi_data', async () => {
  await api.status('ConnectionMode')
  await api.query('sms_data_total', { page: 0, mem_store: 1 })
  await api.status('wa_inner_version,cr_version')
  const urls = reads.map(url => new URL(url, 'http://device'))
  assert.equal(urls[0].searchParams.has('multi_data'), false)
  assert.equal(urls[1].searchParams.has('multi_data'), false)
  assert.equal(urls[1].searchParams.get('mem_store'), '1')
  assert.equal(urls[2].searchParams.get('multi_data'), '1')
})
test('login accepts confirmed success codes and uses the stock hash', async () => {
  for (const code of ['0', '4']) {
    result = code
    assert.equal(await api.login('password'), true)
    assert.equal(writes.at(-1).password, SHAU(SHAU('password') + 'nonce'))
    assert.equal(session.get('uhi'), SHAU('password'))
  }
})
test('unknown login result is not treated as success', async () => {
  result = '5'
  assert.equal(await api.login('password'), false)
  assert.equal(session.has('uhi'), false)
})
test('logout sends a fresh AD while versions are still cached', async () => {
  await api.login('password')
  await api.logout()
  assert.equal(writes.at(-1).AD, SHAU(SHAU('ab') + 'write-nonce'))
  assert.equal(session.has('uhi'), false)
})

test('SIM lock states respect modem state, retry counts, and missing SIM', async () => {
  const { classifySimLock } = await import('../src/api.js')
  assert.equal(classifySimLock({modem_main_state:'modem_waitpin',pinnumber:'3',puknumber:'10'}), 'pin')
  assert.equal(classifySimLock({modem_main_state:'modem_waitpuk',pinnumber:'0',puknumber:'9'}), 'puk')
  assert.equal(classifySimLock({modem_main_state:'modem_init_complete',pinnumber:'0',puknumber:'9'}), 'puk')
  assert.equal(classifySimLock({modem_main_state:'modem_sim_destroy',puknumber:'0'}), 'puk_locked')
  assert.equal(classifySimLock({modem_main_state:'modem_sim_undetected',pinnumber:'',puknumber:''}), 'ready')
  assert.equal(classifySimLock({modem_main_state:'modem_init_complete',pinnumber:'',puknumber:''}), 'ready')
  assert.equal(classifySimLock({modem_main_state:'modem_sim_state'}), 'unknown')
  assert.equal(classifySimLock({}), 'unknown')
})
test('detailed login preserves special status and never stores its hash', async () => {
  result = '5'
  assert.equal(await api.loginResult('password'), '5')
  assert.equal(session.has('uhi'), false)
})

test('登录成功时从响应头捕获控制令牌，失败或缺失时不存', async () => {
  loginToken = 'f'.repeat(64)
  result = '0'
  await api.login('password')
  assert.equal(session.get('controlToken'), 'f'.repeat(64))
  session.clear()
  loginToken = null
  await api.login('password')
  assert.equal(session.has('controlToken'), false, '响应未带令牌时不写入')
  loginToken = 'short'
  await api.login('password')
  assert.equal(session.has('controlToken'), false, '格式非法的令牌不写入')
})

test('登录页不再包含控制令牌输入', async () => {
  const { readFileSync } = await import('node:fs')
  const source = readFileSync(new URL('../src/views/Login.vue', import.meta.url), 'utf8')
  assert.ok(!source.includes('setControlToken'), '登录流程不调用 setControlToken')
  assert.ok(!source.includes('label="控制令牌"'), '登录表单没有令牌输入项')
})
