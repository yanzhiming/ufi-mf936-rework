import { test } from 'node:test'
import assert from 'node:assert/strict'
import { validateLanSettings } from '../src/lan-validation.js'

const base = { lanIp: '192.168.0.1', lanNetmask: '255.255.255.0', lanDhcpType: 'SERVER', dhcpStart: '192.168.0.100', dhcpEnd: '192.168.0.200', dhcpLease: '24' }
test('DHCP address pool must be ordered, usable and avoid the router', () => {
  assert.equal(validateLanSettings(base), '')
  for (const f of [
    { lanNetmask: '255.0.255.0' }, { lanIp: '192.168.0.0' },
    { dhcpStart: '192.168.1.1' }, { dhcpEnd: '192.168.0.255' },
    { dhcpStart: '192.168.0.200', dhcpEnd: '192.168.0.100' },
    { dhcpStart: '192.168.0.1' }, { dhcpLease: '0' }, { lanDhcpType: '' }
  ]) assert.notEqual(validateLanSettings({ ...base, ...f }), '', JSON.stringify(f))
  assert.equal(validateLanSettings({ ...base, lanDhcpType: 'DISABLE', dhcpStart: '', dhcpEnd: '' }), '')
  assert.equal(validateLanSettings({ ...base, lanIp: '10.7.12.1', lanNetmask: '255.255.252.0', dhcpStart: '10.7.12.100', dhcpEnd: '10.7.15.254' }), '')
})

import { managementIpChangeBlocked } from '../src/lan-validation.js'
import { readFileSync } from 'node:fs'

test('管理地址变更被阻止，同地址允许（P1 #9）', () => {
  assert.equal(managementIpChangeBlocked('192.168.0.1', '192.168.0.1'), '')
  assert.ok(managementIpChangeBlocked('192.168.0.1', '192.168.1.1').includes('暂不支持'))
  assert.ok(managementIpChangeBlocked('', '192.168.1.1').includes('未知'))
  assert.ok(managementIpChangeBlocked(null, '10.0.0.1').includes('未知'))
})

test('Lan.vue 在提交与输入两端拦截管理地址修改', () => {
  const source = readFileSync(new URL('../src/views/Lan.vue', import.meta.url), 'utf8')
  assert.ok(source.includes('managementIpChangeBlocked(cur.value.lan_ipaddr'), '提交前校验')
  assert.ok(source.includes(':disabled="true"'), '管理 IP 输入禁用')
})
