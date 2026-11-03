<script setup>
import { ref, onMounted } from 'vue'
import { NCard, NDescriptions, NDescriptionsItem, NButton, NSpace, NAlert, useMessage } from 'naive-ui'
import { api, MOCK } from '../api'
const info = ref({}), loading = ref(false), error = ref('')
const message = useMessage()
const value = key => info.value[key] === undefined || info.value[key] === null || info.value[key] === '' ? '—' : String(info.value[key])
const fields = [
  ['设备型号','model_name'], ['硬件版本','hardware_version'], ['软件版本','wa_inner_version'],
  ['设备 IMEI','imei'], ['SIM ICCID','sim_iccid'], ['SIM IMSI','sim_imsi'], ['手机号码','msisdn'],
  ['网络类型','network_type'], ['运营商','network_provider'], ['移动网络地址','wan_ipaddr'],
  ['IPv6 WAN 地址','ipv6_wan_ipaddr'], ['WAN 模式','opms_wan_mode'],
  ['RSSI','rssi'], ['RSCP','rscp'], ['LTE RSRP','lte_rsrp'], ['当前 SIM 卡槽','simcard_active_slot_temp'],
  ['主 Wi-Fi 名称','SSID1'], ['主 Wi-Fi 接入上限','MAX_Access_num'], ['访客 Wi-Fi 名称','m_SSID'],
  ['访客 Wi-Fi 接入上限','m_MAX_Access_num'], ['局域网地址','lan_ipaddr'], ['MAC 地址','mac_address'], ['本地域名','LocalDomain']
]
async function load() {
  loading.value = true; error.value = ''
  try {
    info.value = MOCK ? { model_name:'演示设备', hardware_version:'演示', network_type:'LTE', SSID1:'演示网络' } : await api.status(fields.map(([,key]) => key).join(','))
  } catch(e) { info.value = {}; error.value = e.message || '读取设备信息失败'; message.error(error.value) }
  finally { loading.value = false }
}
onMounted(load)
</script>
<template>
  <n-space vertical :size="12">
    <n-card title="设备信息">
      <template #header-extra><n-button size="small" :loading="loading" @click="load">刷新</n-button></template>
      <n-alert v-if="error" type="error">{{ error }}</n-alert>
      <n-descriptions bordered :column="2" label-placement="left" size="small">
        <n-descriptions-item v-for="[label,key] in fields" :key="key" :label="label">{{ value(key) }}</n-descriptions-item>
      </n-descriptions>
    </n-card>
  </n-space>
</template>
