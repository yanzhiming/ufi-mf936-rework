import { test } from 'node:test'
import assert from 'node:assert/strict'
import { parseApnSlots, firstFreeSlot, parseApnSlot } from '../src/apn-slots.js'
import { readFileSync } from 'node:fs'

const slot = (name, apn, pdp) => [name,apn,'','','pap','user','secret',pdp,'','','auto','',''].join('($)')
const slotFill = (name, apn, pdp) => [name,apn,'','','pap','user2','secret2',pdp,'','','manual','8.8.8.8','8.8.4.4'].join('($)')

test('decodes matching IPv4 and IPv6 slots preserving their credentials', () => {
  const { profiles } = parseApnSlots({APN_config0:slot('dual','v4','IPv4v6'),ipv6_APN_config0:slot('dual','v6','IPv4v6')})
  assert.equal(profiles.length, 1)
  assert.equal(profiles[0].v4.apn, 'v4')
  assert.equal(profiles[0].v6.apn, 'v6')
  assert.equal(profiles[0].v6.password, 'secret')
  assert.equal(profiles[0].complete, true)
  assert.equal(parseApnSlots({APN_config0:slot('dual','v4','IPv4v6')}).profiles[0].complete, false)
})

test('sparse slots keep their original device slot numbers (P1 #8)', () => {
  /* 设备槽 0、2 有值，槽 1 为空：槽 2 的记录绝不能被当作槽 1 */
  const { profiles, usedSlots } = parseApnSlots({
    APN_config0: slot('preset','carrier','IP'),
    APN_config2: slotFill('second','internet','IP')
  })
  assert.equal(profiles.length, 2)
  assert.equal(profiles[0].index, 0)
  assert.equal(profiles[1].index, 2, '槽 2 不再被数组下标覆盖为 1')
  assert.equal(profiles[1].stack.apn, 'internet')
  assert.deepEqual([...usedSlots].sort(), [0, 2])
})

test('firstFreeSlot skips preset slot 0 and occupied sparse slots', () => {
  assert.equal(firstFreeSlot(new Set([0, 2])), 1)
  assert.equal(firstFreeSlot(new Set([0, 1, 2])), 3)
  assert.equal(firstFreeSlot(new Set([0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19])), null)
  /* 仅 IPv6 的槽也算占用，避免新增覆盖 */
  assert.equal(firstFreeSlot(new Set([0, 1])), 2)
  assert.equal(firstFreeSlot([], 20), 1)
})

test('Network.vue uses the shared slot helpers and explicit free slot for new APNs', () => {
  const source = readFileSync(new URL('../src/views/Network.vue', import.meta.url), 'utf8')
  assert.ok(source.includes("from '../apn-slots'"), 'Network.vue 导入 apn-slots')
  assert.ok(source.includes('firstFreeSlot(usedSlots.value)'), '新增 APN 显式查找空槽')
  assert.ok(!source.includes('profiles.value.length:editingIndex.value'), '不再用列表长度猜槽号')
})

test('parseApnSlot rejects non-string and empty values', () => {
  assert.equal(parseApnSlot('', 3), null)
  assert.equal(parseApnSlot(undefined, 3), null)
  assert.equal(parseApnSlot(42, 3), null)
})
