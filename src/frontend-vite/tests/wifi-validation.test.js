import { test } from 'node:test'
import assert from 'node:assert/strict'
import { validSsid, validWpaPassphrase, hasWifiAdvancedState } from '../src/wifi-validation.js'

test('SSID limit applies to UTF-8 bytes, not just displayed characters', () => {
  assert.equal(validSsid('中'.repeat(10)), true)
  assert.equal(validSsid('中'.repeat(11)), false)
  assert.equal(validSsid('wifi\nname'), false)
  assert.equal(validSsid('   '), false)
})

test('WPA passphrase requires 8–63 printable ASCII characters', () => {
  assert.equal(validWpaPassphrase('password'), true)
  assert.equal(validWpaPassphrase('含有中文密码123'), false)
  assert.equal(validWpaPassphrase('abc\ndefg'), false)
  assert.equal(validWpaPassphrase('a'.repeat(64)), false)
})

test('advanced Wi-Fi accepts an explicitly empty HT_MCS but rejects a missing field', () => {
  const state = { WirelessMode: '4', wifi_band: 'b', wifi_11n_cap: '0', MAX_Access_num: '16', m_MAX_Access_num: '8', WscModeOption: '0', HT_MCS: '' }
  assert.equal(hasWifiAdvancedState(state), true)
  delete state.HT_MCS
  assert.equal(hasWifiAdvancedState(state), false)
})

import { aclSnapshotChanged } from '../src/wifi-validation.js'
import { readFileSync } from 'node:fs'

test('ACL 快照比较（P2 #18）：设备侧变化时要求重新加载', () => {
  const snap = { mode: '2', macs: 'AA:BB:CC:DD:EE:FF;11:22:33:44:55:66' }
  assert.equal(aclSnapshotChanged({ mode: '2', macs: 'aa:bb:cc:dd:ee:ff;11:22:33:44:55:66' }, snap), false)
  assert.equal(aclSnapshotChanged({ mode: '0', macs: '' }, { mode: '0', macs: '' }), false)
  assert.equal(aclSnapshotChanged({ mode: '2', macs: 'AA:BB:CC:DD:EE:FF' }, snap), true, '名单被缩短')
  assert.equal(aclSnapshotChanged({ mode: '2', macs: 'AA:BB:CC:DD:EE:FF;11:22:33:44:55:66;77:88' }, snap), true, '名单被加长')
  assert.equal(aclSnapshotChanged({ mode: '0', macs: 'AA:BB:CC:DD:EE:FF;11:22:33:44:55:66' }, snap), true, '开关被改')
  assert.equal(aclSnapshotChanged(null, snap), true)
})

test('Wifi.vue 保存黑名单前重读并比较设备快照', () => {
  const source = readFileSync(new URL('../src/views/Wifi.vue', import.meta.url), 'utf8')
  assert.ok(source.includes('aclSnapshotChanged(freshAcl, aclSnapshot.value)'), '提交前比较最新 ACL')
  assert.ok(source.includes('ACL_mode,wifi_mac_black_list,wifi_hostname_black_list,WscModeOption,station_list'), '重读包含 ACL 字段')
})
