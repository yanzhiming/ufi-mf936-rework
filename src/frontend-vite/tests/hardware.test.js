import { test } from 'node:test'
import assert from 'node:assert/strict'
import { capabilities } from '../src/capabilities.js'
import { buildFastboot, buildTsw, validNetworkUnlockCode } from '../src/hardwareProtocol.js'
test('firmware snapshot keeps unsupported hardware disabled', () => {
  assert.equal(Object.isFrozen(capabilities), true)
  assert.equal(capabilities.fastboot, false)
  assert.equal(capabilities.networkUnlock, false)
  assert.equal(capabilities.tsw, false)
})
test('TSW encodes the stock field names and requires valid times at least ten minutes apart', () => {
  assert.deepEqual(buildTsw('0','',''), {goformId:'SAVE_TSW',web_wake_switch:'0',web_sleep_switch:'0'})
  assert.deepEqual(buildTsw('1','06:00','22:00'), {goformId:'SAVE_TSW',web_wake_switch:'1',web_sleep_switch:'1',web_wake_time:'06:00',web_sleep_time:'22:00'})
  assert.throws(()=>buildTsw('1','06:00','06:09'))
  assert.throws(()=>buildTsw('1','24:00','22:00'))
})
test('network unlock code and quick boot payload are validated', () => {
  assert.equal(validNetworkUnlockCode('0123456789ABCDEF'),true)
  assert.equal(validNetworkUnlockCode('0123456789ABCDEFG'),false)
  assert.deepEqual(buildFastboot('1','0'),{goformId:'MGMT_CONTROL_POWER_ON_SPEED',mgmt_quicken_power_on:'1',need_hard_reboot:'0'})
  assert.throws(()=>buildFastboot('1',''))
})
