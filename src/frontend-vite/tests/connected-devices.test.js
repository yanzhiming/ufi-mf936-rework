import { test } from 'node:test'
import assert from 'node:assert/strict'
import { identifyOtherDevice, prepareBlacklist } from '../src/connected-devices.js'

const SELF='AA:BB:CC:DD:EE:01', TARGET='AA:BB:CC:DD:EE:02', OTHER='AA:BB:CC:DD:EE:03'
const stations=[{ip_addr:'192.168.0.2',mac_addr:SELF,hostname:'self'},{ip_addr:'192.168.0.3',mac_addr:TARGET,hostname:'target'}]
const state={WscModeOption:'7',ACL_mode:'0',wifi_mac_black_list:'',wifi_hostname_black_list:''}

test('设备操作必须唯一确认访问客户端和目标', () => {
  const result=identifyOtherDevice('192.168.0.2', JSON.stringify(stations), TARGET)
  assert.equal(result.selfMac, SELF)
  assert.equal(result.targetMac, TARGET)
  for(const ip of ['', '127.0.0.1', '0.0.0.0', '192.168.0.999', '192.168.0.02']) assert.throws(()=>identifyOtherDevice(ip,stations,TARGET))
  assert.throws(()=>identifyOtherDevice('192.168.0.2',stations,SELF), /当前访问设备/)
  assert.throws(()=>identifyOtherDevice('192.168.0.2',stations,OTHER), /唯一/)
  assert.throws(()=>identifyOtherDevice('192.168.0.2',[...stations,{...stations[0]}],TARGET), /唯一/)
  assert.throws(()=>identifyOtherDevice('192.168.0.2',[...stations,{...stations[1]}],TARGET), /唯一/)
  assert.throws(()=>identifyOtherDevice('192.168.0.2',[...stations,{ip_addr:'192.168.0.4',mac_addr:SELF}],TARGET), /唯一/)
  assert.throws(()=>identifyOtherDevice('192.168.0.2',[...stations,{ip_addr:'192.168.0.3',mac_addr:OTHER}],TARGET), /唯一/)
  assert.throws(()=>identifyOtherDevice('192.168.0.2','invalid',TARGET), /列表/)
})

test('禁止启用包含本机、状态未知或格式错误的黑名单', () => {
  assert.throws(()=>prepareBlacklist({...state,wifi_mac_black_list:SELF,wifi_hostname_black_list:'self'},SELF,TARGET,''),/断开自己/)
  assert.throws(()=>prepareBlacklist({...state,ACL_mode:'1'},SELF,TARGET,''),/不完整/)
  assert.throws(()=>prepareBlacklist({...state,WscModeOption:'1'},SELF,TARGET,''),/WPS/)
  assert.throws(()=>prepareBlacklist({...state,wifi_mac_black_list:'invalid'},SELF,TARGET,''),/格式/)
  assert.throws(()=>prepareBlacklist({...state,wifi_mac_black_list:OTHER+';'+OTHER,wifi_hostname_black_list:'one;two'},SELF,TARGET,''),/格式/)
  assert.throws(()=>prepareBlacklist({...state,wifi_hostname_black_list:'orphan'},SELF,TARGET,''),/格式/)
  assert.throws(()=>prepareBlacklist(state,SELF,TARGET,'bad;name'),/设备名称/)
})

test('有效名单保持现有 MAC 和名称配对', () => {
  const result=prepareBlacklist({...state,wifi_mac_black_list:OTHER.toLowerCase(),wifi_hostname_black_list:'existing'},SELF,TARGET,'new')
  assert.deepEqual(result, {goformId:'WIFI_MAC_FILTER',ACL_mode:'2',macFilteringMode:'2',wifi_mac_black_list:TARGET+';'+OTHER,wifi_hostname_black_list:'new;existing'})
  const emptyName=prepareBlacklist({...state,wifi_mac_black_list:OTHER,wifi_hostname_black_list:''},SELF,TARGET,'new')
  assert.equal(emptyName.wifi_hostname_black_list,'new;')
})
