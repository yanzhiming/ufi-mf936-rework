import { test } from 'node:test'
import assert from 'node:assert/strict'
import { classifyMonthly, usageUnknown } from '../src/traffic.js'
import { readFileSync } from 'node:fs'

test('缺失/空/非数字的月流量是未知而不是 0（P2 #19）', () => {
  assert.deepEqual(classifyMonthly({}), { tx: null, rx: null, time: null })
  assert.deepEqual(classifyMonthly({ monthly_tx_bytes: '', monthly_rx_bytes: '  ', monthly_time: 'abc' }),
    { tx: null, rx: null, time: null })
  assert.deepEqual(classifyMonthly({ monthly_tx_bytes: 1024, monthly_rx_bytes: '2048', monthly_time: '3600' }),
    { tx: 1024, rx: 2048, time: 3600 })
})

test('用量未知判定按模式检查所需分量', () => {
  assert.equal(usageUnknown({ tx: null, rx: 1, time: 5 }, 'data'), true)
  assert.equal(usageUnknown({ tx: 1, rx: null, time: 5 }, 'data'), true)
  assert.equal(usageUnknown({ tx: 1, rx: 2, time: null }, 'data'), false)
  assert.equal(usageUnknown({ tx: 1, rx: 2, time: null }, 'time'), true)
  assert.equal(usageUnknown(null, 'data'), true)
})

test('TrafficAlert.vue 暂停未知用量判断', () => {
  const source = readFileSync(new URL('../src/views/TrafficAlert.vue', import.meta.url), 'utf8')
  assert.ok(source.includes('usageUnknown(monthly.value, form.value.mode)'), '未知状态进入计算')
  assert.ok(source.includes('设备未返回本月用量数据'), '未知时暂停判断并提示')
  assert.ok(!source.includes("Number(j.monthly_tx_bytes) || 0"), '不再把缺失值转成 0')
})
