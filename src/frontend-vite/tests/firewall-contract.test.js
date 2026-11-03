import { test } from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
const source = readFileSync(new URL('../src/views/Firewall.vue', import.meta.url), 'utf8')
const start = source.indexOf('const isIp ='), end = source.indexOf('async function addVerified', start)
assert.ok(start >= 0 && end > start)
const { lanHost, canonicalPf, parsePf, canonicalMap, parseMap, isIpv6 } = new Function(source.slice(start,end) + '\nreturn {lanHost, canonicalPf, parsePf, canonicalMap, parseMap, isIpv6}')()
test('LAN targets must be usable hosts of the actual subnet', () => {
  assert.equal(lanHost('10.7.12.33','10.7.12.1','255.255.252.0'), true)
  for (const ip of ['10.7.16.33','10.7.12.1','10.7.12.0','10.7.15.255']) assert.equal(lanHost(ip,'10.7.12.1','255.255.252.0'), false)
  assert.equal(lanHost('10.7.12.33','10.7.12.1','255.0.255.0'), false)
})
test('stock filter slots compare addresses, ports, protocol, action and comment', () => {
  const existing = parsePf('2001:db8::1/128,0,1,100,any/0,0,80,80,1,1,note,AA:BB:CC:DD:EE:FF')
  const input = {sip_address:'2001:db8:0:0::1',dip_address:'',sFromPort:'1',sToPort:'100',dFromPort:'80',dToPort:'80',protocol:'TCP',action:'Accept',comment:'note',mac_address:'aa:bb:cc:dd:ee:ff'}
  assert.equal(canonicalPf(existing), canonicalPf(input))
  assert.notEqual(canonicalPf(existing), canonicalPf({...input,action:'Drop'}))
  assert.equal(isIpv6('2001:db8::1'), true)
  assert.equal(isIpv6('2001:::1'), false)
})
test('stock port mapping slots compare against submitted fields', () => {
  const slot = parseMap('192.168.0.20,8080,80,3,web')
  assert.equal(canonicalMap(slot), canonicalMap({ip_address:'192.168.0.20',fromPort:'8080',toPort:'80',protocol:'TCP&UDP',comment:'web'}))
  assert.notEqual(canonicalMap(slot), canonicalMap({ip_address:'192.168.0.20',fromPort:'8081',toPort:'80',protocol:'TCP&UDP',comment:'web'}))
})
test('default policy labels follow the stock template and rule action is its inverse', () => {
  const vendor = readFileSync(new URL('../../../reference/firmware-web/vendor-web/tmpl/firewall/port_filter.html', import.meta.url), 'utf8')
  assert.match(vendor, /id="defaultPolicyAccept"[^>]*value="0"/)
  assert.match(vendor, /id="defaultPolicyDrop"[^>]*value="1"/)
  assert.match(source, /label:'默认允许',value:'0'/)
  assert.match(source, /label:'默认拒绝',value:'1'/)
  assert.match(source, /DefaultFirewallPolicy === '1' \? 'Accept' : 'Drop'/)
})
