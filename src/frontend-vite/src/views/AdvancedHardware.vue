<script setup>
import { onMounted, ref } from 'vue'
import { NAlert, NButton, NCard, NFormItem, NInput, NSelect, NSpace, useDialog, useMessage } from 'naive-ui'
import { capabilities } from '../capabilities'
import { api } from '../api'
import { buildFastboot, buildTsw, validNetworkUnlockCode } from '../hardwareProtocol'

const message = useMessage(), dialog = useDialog()
const busy = ref(false), fast = ref({}), unlock = ref({}), tsw = ref({}), code = ref('')
const fastValue = ref(''), schedule = ref({ enabled:'', wake:'', sleep:'' })
const enabledOptions = [{label:'关闭',value:'0'},{label:'开启',value:'1'}]
const unavailable = '当前固件快照未启用此功能。更换固件后应重新核对能力配置；未确认前不能读取或写入。'
async function loadFast() {
  if (!capabilities.fastboot) return
  try {
    fast.value = await api.status('mgmt_quicken_power_on,need_hard_reboot')
    fastValue.value = String(fast.value.mgmt_quicken_power_on ?? '')
  } catch(e) { fast.value = {}; message.error(e.message || '读取快速启动失败') }
}
async function loadUnlock() {
  if (!capabilities.networkUnlock) return
  try { unlock.value = await api.status('unlock_nck_time,modem_main_state') }
  catch(e) { unlock.value = {}; message.error(e.message || '读取网络锁状态失败') }
}
async function loadTsw() {
  if (!capabilities.tsw) return
  try {
    tsw.value = await api.status('web_wake_switch,web_sleep_switch,web_wake_time,web_sleep_time,systime_mode')
    const d = tsw.value
    schedule.value = {enabled:String(d.web_wake_switch ?? ''), wake:String(d.web_wake_time ?? ''), sleep:String(d.web_sleep_time ?? '')}
  } catch(e) { tsw.value = {}; message.error(e.message || '读取定时设置失败') }
}
onMounted(() => { loadFast(); loadUnlock(); loadTsw() })
function saveFast() {
  if (!capabilities.fastboot || busy.value) return
  dialog.warning({title:'修改快速启动',content:'此设置可能需要硬重启才能生效，确认继续？',positiveText:'保存',negativeText:'取消',onPositiveClick:async()=>{
    busy.value = true
    try {
      const current = await api.status('mgmt_quicken_power_on,need_hard_reboot')
      if (String(current.mgmt_quicken_power_on) !== String(fast.value.mgmt_quicken_power_on) || String(current.need_hard_reboot) !== String(fast.value.need_hard_reboot)) throw new Error('设备状态已改变，请重新读取')
      const target = fastValue.value
      const result = await api.write(buildFastboot(target, String(current.need_hard_reboot ?? '')))
      if (result?.result !== 'success') throw new Error('设备未确认快速启动设置')
      await loadFast()
      if (String(fast.value.mgmt_quicken_power_on) !== target) throw new Error('设备读回值与设置不一致')
      message.success('快速启动设置已保存并回读')
    } catch(e) { message.error(e.message || '操作失败') } finally { busy.value = false }
  }})
}
function unlockNetwork() {
  if (!capabilities.networkUnlock || busy.value) return
  if (!validNetworkUnlockCode(code.value)) return message.error('解锁码须为 16 位十六进制字符')
  dialog.warning({title:'解锁网络',content:'错误的解锁码会消耗重试次数，请确认代码正确。',positiveText:'确认解锁',negativeText:'取消',onPositiveClick:async()=>{
    busy.value = true
    try {
      const now = await api.status('unlock_nck_time,modem_main_state')
      if (now.modem_main_state !== 'modem_imsi_waitnck' || !/^\d+$/.test(String(now.unlock_nck_time)) || Number(now.unlock_nck_time) <= 0) throw new Error('设备未处于可解锁状态或重试次数已用尽')
      const result = await api.write({goformId:'UNLOCK_NETWORK',unlock_network_code:code.value})
      if (result?.result !== 'success') throw new Error('设备未接受解锁请求')
      code.value = ''
      await api.pollFlag('modem_main_state', j => !!j.modem_main_state && j.modem_main_state !== 'modem_imsi_waitnck', {interval:1000,timeout:10000})
      await loadUnlock(); message.success('设备已离开网络锁状态')
    } catch(e) { code.value=''; await loadUnlock(); message.error(e.message || '解锁失败，请核对剩余次数') } finally { busy.value=false }
  }})
}
async function saveSchedule() {
  if (!capabilities.tsw || busy.value) return
  busy.value=true
  try {
    const current = await api.status('web_wake_switch,web_sleep_switch,web_wake_time,web_sleep_time,systime_mode')
    const fields = ['web_wake_switch','web_sleep_switch','web_wake_time','web_sleep_time']
    if (fields.some(k => current[k] !== tsw.value[k])) throw new Error('设备定时配置已改变，请重新读取')
    const {enabled,wake,sleep} = schedule.value
    if (enabled === '1' && !['sntp','nitz'].includes(current.systime_mode)) throw new Error('请先将设备时间设置为网络自动同步')
    const result = await api.write(buildTsw(enabled,wake,sleep))
    if (result?.result !== 'success') throw new Error('设备未确认定时设置')
    await loadTsw()
    if (String(tsw.value.web_wake_switch)!==enabled || String(tsw.value.web_sleep_switch)!==enabled || (enabled==='1' && (tsw.value.web_wake_time!==wake || tsw.value.web_sleep_time!==sleep))) throw new Error('设备读回值与设置不一致')
    message.success('定时设置已保存并回读')
  } catch(e) { message.error(e.message || '操作失败') } finally { busy.value=false }
}
</script>
<template>
 <n-space vertical :size="12">
  <n-card title="快速启动"><n-alert v-if="!capabilities.fastboot" type="warning">{{ unavailable }}</n-alert><template v-else><p>当前设备报告硬重启状态：{{ fast.need_hard_reboot ?? '未知' }}。更改后可能需要硬重启。</p><n-form-item label="快速启动"><n-select v-model:value="fastValue" :options="enabledOptions" /></n-form-item><n-space><n-button @click="loadFast" :disabled="busy">重新读取</n-button><n-button type="primary" @click="saveFast" :loading="busy">保存</n-button></n-space></template></n-card>
  <n-card title="网络解锁"><n-alert v-if="!capabilities.networkUnlock" type="warning">{{ unavailable }}</n-alert><template v-else><p>设备状态：{{ unlock.modem_main_state || '未知' }}；剩余次数：{{ unlock.unlock_nck_time ?? '未知' }}</p><n-form-item label="网络解锁码"><n-input v-model:value="code" type="password" :maxlength="16" show-password-on="click" /></n-form-item><n-space><n-button @click="loadUnlock" :disabled="busy">重新读取</n-button><n-button type="primary" @click="unlockNetwork" :disabled="unlock.modem_main_state !== 'modem_imsi_waitnck' || !(Number(unlock.unlock_nck_time)>0)" :loading="busy">解锁网络</n-button></n-space></template></n-card>
  <n-card title="Wi-Fi 定时开关"><n-alert v-if="!capabilities.tsw" type="warning">{{ unavailable }}</n-alert><template v-else><n-alert type="info">定时设置需要设备时间通过网络同步。关闭 Wi-Fi 会断开无线连接。</n-alert><n-form-item label="定时开关"><n-select v-model:value="schedule.enabled" :options="enabledOptions" /></n-form-item><template v-if="schedule.enabled==='1'"><n-form-item label="开启时间"><n-input v-model:value="schedule.wake" placeholder="06:00" maxlength="5" /></n-form-item><n-form-item label="关闭时间"><n-input v-model:value="schedule.sleep" placeholder="22:00" maxlength="5" /></n-form-item></template><n-space><n-button @click="loadTsw" :disabled="busy">重新读取</n-button><n-button type="primary" @click="saveSchedule" :loading="busy">保存</n-button></n-space></template></n-card>
 </n-space>
</template>
