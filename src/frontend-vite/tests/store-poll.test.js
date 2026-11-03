import { test } from 'node:test'
import assert from 'node:assert/strict'
globalThis.location = { search: '' }
globalThis.sessionStorage = { getItem: () => null, setItem() {}, removeItem() {} }
const { api } = await import('../src/api.js')
const { store, fmtSize } = await import('../src/store.js')

test('状态轮询合并并发请求，退出后丢弃旧会话结果', async () => {
  let resolve, calls = 0
  api.status = () => { calls++; return new Promise(r => { resolve = r }) }
  store.loggedIn = true
  const first = store.poll(), second = store.poll()
  assert.equal(calls, 1)
  store.loggedIn = false
  store.invalidatePoll()
  resolve({ signalbar: '5' })
  await Promise.all([first, second])
  assert.equal(store.deviceOnline, false)
  assert.notEqual(store.status.signalbar, '5')
})

test('流量单位在边界值正确切换', () => {
  assert.equal(fmtSize(1024), '1.0 KB')
  assert.equal(fmtSize(1048576), '1.0 MB')
  assert.equal(fmtSize(1073741824), '1.00 GB')
})
