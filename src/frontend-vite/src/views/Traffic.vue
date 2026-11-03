<script setup>
import { ref, onMounted, onUnmounted } from 'vue'
import { NAlert, NButton, NCard, NGrid, NGi, NSpace, NStatistic, useDialog, useMessage } from 'naive-ui'
import { api, MOCK } from '../api'
import { fmtSize } from '../store'

const message = useMessage(), dialog = useDialog()
const busy = ref(false), loading = ref(false), error = ref(''), data = ref({})
const fields = 'realtime_tx_bytes,realtime_rx_bytes,realtime_time,realtime_tx_thrpt,realtime_rx_thrpt,monthly_tx_bytes,monthly_rx_bytes,monthly_time,date_month'
let timer
const number = value => value === '' || value == null || !Number.isFinite(Number(value)) || Number(value) < 0 ? null : Number(value)
const size = key => { const value = number(data.value[key]); return value === null ? '—' : fmtSize(value) }
const minutes = key => { const value = number(data.value[key]); return value === null ? '—' : `${Math.floor(value / 60)} 分钟` }
async function load() {
  if (loading.value) return false
  loading.value = true
  try {
    data.value = MOCK ? { realtime_tx_bytes: '1048576', realtime_rx_bytes: '2097152', realtime_time: '3600', realtime_tx_thrpt: '152300', realtime_rx_thrpt: '2350400', monthly_tx_bytes: '3435973837', monthly_rx_bytes: '13743895347', monthly_time: '3600', date_month: '202611' } : await api.status(fields)
    error.value = ''
    return true
  } catch (e) { error.value = e.message || '读取流量统计失败'; return false }
  finally { loading.value = false }
}
function resetMonth() {
  dialog.warning({ title: '清零当月流量', content: '将清除设备记录的本月上传和下载统计，操作不可恢复。确定继续？', positiveText: '清零', negativeText: '取消', onPositiveClick: async () => {
    if (MOCK) { message.info('演示模式：未写入设备'); return }
    busy.value = true
    try {
      const result = await api.write({ goformId: 'RESET_DATA_COUNTER', option: 'curr_total_month' })
      if (result?.result !== 'success') throw new Error('设备未接受清零请求')
      if (!await load()) { message.warning('设备已接受请求，但无法读取清零结果'); return }
      const tx = number(data.value.monthly_tx_bytes), rx = number(data.value.monthly_rx_bytes)
      if (tx === 0 && rx === 0) message.success('本月流量已清零并回读确认')
      else message.warning('清零请求已发送，但读回值尚未确认，请稍后刷新')
    } catch (e) { message.error(e.message || '操作失败') }
    finally { busy.value = false }
  } })
}
onMounted(() => { load(); timer = setInterval(() => { if (!document.hidden) load() }, 5000) })
onUnmounted(() => clearInterval(timer))
</script>
<template>
  <n-space vertical :size="16">
    <n-alert v-if="error" type="warning">{{ error }}；显示的可能是上次读取的数据。</n-alert>
    <n-card title="实时速率"><template #header-extra><n-button size="small" :loading="loading" @click="load">刷新</n-button></template>
      <n-grid :cols="2" :x-gap="16"><n-gi><n-statistic label="上传速度" :value="size('realtime_tx_thrpt')" :suffix="size('realtime_tx_thrpt') === '—' ? '' : '/s'" /></n-gi><n-gi><n-statistic label="下载速度" :value="size('realtime_rx_thrpt')" :suffix="size('realtime_rx_thrpt') === '—' ? '' : '/s'" /></n-gi></n-grid>
      <p class="tip">页面可见时每 5 秒刷新。</p>
    </n-card>
    <n-card title="本次连接"><n-grid :cols="2" :x-gap="16"><n-gi><n-statistic label="本次上传" :value="size('realtime_tx_bytes')" /></n-gi><n-gi><n-statistic label="本次下载" :value="size('realtime_rx_bytes')" /></n-gi></n-grid><p class="tip">连接时长：{{ minutes('realtime_time') }}</p></n-card>
    <n-card title="当月统计"><template #header-extra><n-button size="small" type="warning" secondary :disabled="busy" @click="resetMonth">清零当月流量</n-button></template>
      <n-grid :cols="2" :x-gap="16"><n-gi><n-statistic label="当月上传" :value="size('monthly_tx_bytes')" /></n-gi><n-gi><n-statistic label="当月下载" :value="size('monthly_rx_bytes')" /></n-gi></n-grid><p class="tip">统计月份：{{ data.date_month || '—' }} · 连接时长：{{ minutes('monthly_time') }}</p>
    </n-card>
  </n-space>
</template>
<style scoped>.tip{color:var(--dim);font-size:12px;margin-top:12px}</style>
