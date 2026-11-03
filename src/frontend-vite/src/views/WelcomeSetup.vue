<script setup>
import { onMounted, ref } from 'vue'
import { useRouter } from 'vue-router'
import { NAlert, NButton, NCard, NCheckbox, NFormItem, NInput, NSpace, useDialog, useMessage } from 'naive-ui'
import { api, b64e, SHAU, MOCK } from '../api'
import { store } from '../store'
const router = useRouter(), dialog = useDialog(), message = useMessage()
const busy = ref(false), loaded = ref(false), accepted = ref(false), flag = ref(''), ssid = ref(''), wifi = ref(''), password = ref(''), same = ref(false)
const configureDial = ref(false), dialRoam = ref('off')
const privacyUrl = `http://${location.hostname}/privacy/privacy_policy_cn.html`
async function load() {
  try {
    const j = MOCK ? { privacy_read_flag:'0', SSID1:'演示热点', WscModeOption:'0' } : await api.status('privacy_read_flag,SSID1,WscModeOption')
    if (!['0','1'].includes(String(j.privacy_read_flag)) || j.SSID1 == null || j.WscModeOption == null) throw new Error('设备未返回完整的首次配置状态')
    flag.value = String(j.privacy_read_flag); ssid.value = String(j.SSID1); loaded.value = true
  } catch(e) { loaded.value = false; message.error(e.message || '读取失败') }
}
onMounted(load)
async function confirmPrivacy() {
  if (!accepted.value) return message.warning('请先阅读并确认隐私说明')
  if (MOCK) { flag.value='1'; return }
  busy.value=true
  try {
    if (configureDial.value) {
      const state = await api.status('ppp_status')
      if (state.ppp_status !== 'ppp_disconnected') throw new Error('请先断开移动网络后再设置自动拨号')
      const r = await api.write({goformId:'SET_CONNECTION_MODE',ConnectionMode:'auto_dial',roam_setting_option:dialRoam.value})
      if (r?.result !== 'success') throw new Error('设备未确认自动拨号设置')
      const actual = await api.status('ConnectionMode')
      if (actual.connectionMode !== 'auto_dial' || actual.autoConnectWhenRoaming !== dialRoam.value) throw new Error('拨号设置回读不一致；隐私确认尚未提交')
    }
    const r=await api.write({goformId:'SET_PRIVACY_NOTICE',privacy_read_flag:'1'})
    if (r?.result !== 'success') throw new Error('设备未确认隐私设置')
    const j=await api.status('privacy_read_flag')
    if (j.privacy_read_flag !== '1') throw new Error('设备未确认隐私设置，请重试')
    flag.value='1'
  } catch(e) { message.error(e.message || '设置失败') } finally { busy.value=false }
}
function save() {
  const web = same.value ? wifi.value : password.value
  if (!loaded.value || flag.value !== '1') return message.error('请先确认隐私说明')
  if (!ssid.value.trim() || new TextEncoder().encode(ssid.value).length > 32) return message.error('Wi-Fi 名称须为 1–32 字节')
  if (!/^[\x20-\x7e]{8,63}$/.test(wifi.value)) return message.error('Wi-Fi 密码须为 8–63 位可打印 ASCII 字符')
  if (web.length < 5 || web.length > 32) return message.error('管理密码须为 5–32 个字符')
  dialog.warning({title:'确认首次配置',content:'更改 Wi-Fi 名称或密码会断开无线连接；保存后请使用新的 Wi-Fi 和管理密码重新连接。',positiveText:'确认保存',negativeText:'取消',onPositiveClick:async()=>{
    if (MOCK) { message.info('演示模式：未写入设备'); return }
    busy.value=true
    let submitted=false
    try {
      const before=await api.status('WscModeOption')
      if (before.WscModeOption == null || String(before.WscModeOption)==='1') throw new Error('WPS 正在运行或状态不可用，请稍后重试')
      submitted=true // A timeout may still mean the device applied the password.
      const r=await api.write({goformId:'WEB_WIFI_PASSWORD_INIT_SET',SSID:ssid.value,web_password:SHAU(web),wifi_password:b64e(wifi.value)})
      if (r?.result !== 'success') throw new Error('设备未确认首次配置')
      wifi.value=''; password.value=''
      const j=await api.status('SSID1')
      if (j.SSID1 !== ssid.value) throw new Error('设备读回的 Wi-Fi 名称不一致，请重新连接后核对')
      message.success('配置已提交，Wi-Fi 名称已回读；请重新登录并检查连接')
    } catch(e) { message.error(e.message || '设备连接可能已中断，请重新连接后核对') } finally {
      if (submitted) { await api.logout(); store.loggedIn=false; router.push('/login') }
      busy.value=false
    }
  }})
}
</script>
<template>
  <n-space vertical :size="12">
    <n-card title="欢迎和首次配置">
      <n-alert type="info">首次配置将同时更改 Wi-Fi 和管理密码。设备设置可稍后在各设置页面修改。</n-alert>
      <p><a :href="privacyUrl" target="_blank" rel="noopener noreferrer">阅读原厂隐私说明 ↗</a></p>
      <template v-if="flag !== '1'"><n-checkbox v-model:checked="accepted" :disabled="!loaded || busy">我已阅读原厂隐私说明</n-checkbox>
        <p><n-checkbox v-model:checked="configureDial" :disabled="busy">同时设置自动拨号</n-checkbox></p>
        <n-checkbox v-if="configureDial" :checked="dialRoam === 'on'" @update:checked="v => dialRoam = v ? 'on' : 'off'">允许漫游拨号</n-checkbox>
        <p><n-button :loading="busy" :disabled="!loaded || !accepted" @click="confirmPrivacy">确认并继续</n-button></p></template>
      <template v-else>
        <n-form-item label="Wi-Fi 名称"><n-input v-model:value="ssid" /></n-form-item>
        <n-form-item label="新 Wi-Fi 密码"><n-input v-model:value="wifi" type="password" show-password-on="click" /></n-form-item>
        <n-checkbox v-model:checked="same">管理密码与 Wi-Fi 密码相同</n-checkbox>
        <n-form-item v-if="!same" label="新管理密码"><n-input v-model:value="password" type="password" show-password-on="click" /></n-form-item>
        <n-button type="primary" :loading="busy" :disabled="!loaded" @click="save">保存首次配置</n-button>
      </template>
    </n-card>
  </n-space>
</template>
