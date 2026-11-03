import { test } from 'node:test'
import assert from 'node:assert/strict'

globalThis.location = { search: '?mock=1' }
globalThis.sessionStorage = { getItem: () => null, setItem() {}, removeItem() {} }
let networkCalls = 0
globalThis.fetch = async () => { networkCalls++; throw new Error('unexpected network request') }
const { api } = await import('../src/api.js')

test('演示模式不能通过任何设备接口读取或写入真实设备', async () => {
  const actions = [
    () => api.status('signalbar'),
    () => api.query('sms_data_total', { page: 1 }),
    () => api.write({ goformId: 'REBOOT_DEVICE' }),
    () => api.pollFlag('ppp_status', () => true),
    () => api.smsList(), () => api.smsUnread(),
    () => api.smsSend('10086', 'test'), () => api.smsDelete(1),
    () => api.storageUpload('/mmc2/a', new Blob(['x'])),
    () => api.storageDownload('/mmc2/a'), () => api.clientIP()
  ]
  for (const action of actions) await assert.rejects(action, /演示模式/)
  await api.logout()
  assert.equal(networkCalls, 0)
})
