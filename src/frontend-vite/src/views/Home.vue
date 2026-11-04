<script setup>
import { ref, computed, onMounted, onUnmounted } from 'vue'
import { useRouter } from 'vue-router'
import { NAlert, NButton, NCard, NCollapse, NCollapseItem, NDataTable, NDescriptions, NDescriptionsItem, NProgress, NSpace, NStatistic, NTag, useMessage } from 'naive-ui'
import { api, MOCK } from '../api'
import { parseStations } from '../connected-devices'
import { store, fmtSize } from '../store'

const router = useRouter()
const message = useMessage()
const s = store.status

/* 状态总览数据全部来自 store.status(App.vue 已每 5 秒轮询,此处不再自建轮询) */
const sig = computed(() => Math.min(5, Math.max(0, Math.round(Number(s.signalbar) || 0))))
const sigColor = computed(() => sig.value <= 1 ? '#d95055' : sig.value === 2 ? '#e49a32' : sig.value === 3 ? '#279ca0' : '#258b69')
const netType = computed(() => s.network_type || '—')
const operator = computed(() => {
  const p = s.network_provider && s.network_provider !== '—' ? s.network_provider : ''
  const spn = s.spn_name_data && s.spn_name_data !== '—' ? s.spn_name_data : ''
  return p || spn || '—'
})
const wanIp = computed(() => s.wan_ipaddr || '—')
const connMap = {
  ppp_disconnected: { text: '未连接', type: 'default' },
  ppp_connected: { text: '已连接', type: 'success' },
  ppp_connecting: { text: '连接中', type: 'warning' },
  ppp_disconnecting: { text: '断开中', type: 'warning' }
}
const conn = computed(() => connMap[s.ppp_status] || { text: '未知', type: 'default' })
const battPct = computed(() => {
  const raw = [s.battery_vol_percent, s.battery_capacity].find(v => v !== '' && v != null && Number.isFinite(Number(v)) && Number(v) >= 0 && Number(v) <= 100)
  return raw == null ? null : Math.round(Number(raw))
})
const charging = computed(() => s.battery_charging === '1')
const isRoaming = value => ['1','Internal','International'].includes(String(value || ''))
const guestLimit = computed(() => (s.m_MAX_Access_num === undefined || s.m_MAX_Access_num === null || s.m_MAX_Access_num === '' ? '—' : String(s.m_MAX_Access_num)))

/* 并发管理会话守卫(原厂首页同款字段):1 表示另一会话正在操作设备 */
const webConflict = computed(() => String(s.check_web_conflict) === '1')
/* 拨号模式:原厂语义 auto_dial=开机自动连接, manual_dial=手动连接 */
const dialModeMap = { auto_dial: '自动拨号', manual_dial: '手动拨号' }
const dialMode = computed(() => dialModeMap[s.dial_mode] || '—')

const home = ref({}), stations = ref([]), homeLoading = ref(false), homeError = ref('')
const homeCmds = 'realtime_tx_bytes,realtime_rx_bytes,realtime_time,realtime_tx_thrpt,realtime_rx_thrpt,monthly_tx_bytes,monthly_rx_bytes,monthly_time,station_list'
let homeTimer
async function loadHome() {
  if (homeLoading.value) return
  homeLoading.value = true
  try {
    const j = MOCK ? {realtime_tx_bytes:'1024',realtime_rx_bytes:'2048',realtime_time:'100',realtime_tx_thrpt:'80',realtime_rx_thrpt:'100',monthly_tx_bytes:'1024',monthly_rx_bytes:'1024',monthly_time:'3600',station_list:[]} : await api.status(homeCmds)
    const list = parseStations(j.station_list)
    home.value = j
    if (!list) { stations.value=[]; homeError.value='设备未返回可识别的在线设备列表' }
    else { stations.value = list; homeError.value = '' }
  } catch(e) { homeError.value = e.message || '读取首页数据失败' }
  finally { homeLoading.value = false }
}
onMounted(() => { loadHome(); homeTimer = setInterval(() => { if (!document.hidden) loadHome() }, 10000) })
onUnmounted(() => clearInterval(homeTimer))
const amount = key => {
  const v = home.value[key]
  if (v == null || v === '' || !Number.isFinite(Number(v)) || Number(v) < 0) return null
  return Number(v)
}
const sum = (a,b) => a === null || b === null ? null : a+b
const showSize = n => n === null ? '—' : fmtSize(n)
const duration = n => n === null ? '—' : `${Math.floor(n/3600)} 小时 ${Math.floor(n%3600/60)} 分 ${Math.floor(n%60)} 秒`
const connected = computed(() => s.ppp_status === 'ppp_connected')
const currentTotal = computed(() => connected.value ? sum(amount('realtime_tx_bytes'),amount('realtime_rx_bytes')) : store.deviceOnline && s.ppp_status === 'ppp_disconnected' ? 0 : null)
const monthlyTotal = computed(() => sum(amount('monthly_tx_bytes'),amount('monthly_rx_bytes')))
const speed = key => connected.value ? amount(key) : store.deviceOnline && s.ppp_status === 'ppp_disconnected' ? 0 : null
const elapsed = computed(() => connected.value ? amount('realtime_time') : store.deviceOnline && s.ppp_status === 'ppp_disconnected' ? 0 : null)
const stationCols = [
  { title: '设备', key: 'hostname', render: row => row.hostname || '(未命名)' },
  { title: 'IP 地址', key: 'ip_addr', render: row => row.ip_addr || '—' },
  { title: 'MAC 地址', key: 'mac_addr', render: row => row.mac_addr || '—' }
]

/* 信号详情:展开时读取一次原始值 */
const sigOpen = ref([])
const sigLoaded = ref(false)
const sigRaw = ref({})
const dbm = v => (v === undefined || v === null || v === '' ? '—' : v + ' dBm')
const signalQuality = (value, weak, strong) => {
  const n = Number(value)
  return Number.isFinite(n) && value !== '' ? Math.max(0, Math.min(100, Math.round((n - weak) * 100 / (strong - weak)))) : 0
}
const signalTone = value => value < 30 ? 'error' : value < 65 ? 'warning' : 'success'
const loadSignal = async () => {
  try {
    if (MOCK) sigRaw.value = { rssi: -71, rscp: -98, lte_rsrp: -103 }
    else sigRaw.value = await api.status('rssi,rscp,lte_rsrp')
    sigLoaded.value = true
  } catch (e) { message.error(e.message || '读取信号详情失败') }
}
const onSigToggle = names => {
  sigOpen.value = Array.isArray(names) ? names : (names ? [names] : [])
  if (sigOpen.value.length && !sigLoaded.value) loadSignal()
}
</script>

<template>
  <n-space vertical :size="16">
    <n-alert v-if="!store.deviceOnline" type="warning">暂时无法获取设备状态，请检查连接或重新登录。</n-alert>
    <n-alert v-if="webConflict" type="warning">检测到另一管理会话正在操作设备，当前页面显示的可能不是最新状态。</n-alert>

    <div class="overview-grid">
    <n-card title="网络连接" class="network-card">
      <template #header-extra>
        <n-space align="center" :size="8">
          <n-tag v-if="isRoaming(s.simcard_roam)" type="warning" size="small" round>漫游</n-tag>
          <n-tag :type="conn.type" size="small" round>{{ conn.text }}</n-tag>
          <n-button tag="a" :href="router.resolve('/network').href" size="small" quaternary>网络设置</n-button>
        </n-space>
      </template>
      <n-space align="center" :size="14">
        <div class="overview-signal" :title="`信号强度 ${sig}/5`">
          <div class="signal-label"><span>信号强度</span><strong>{{ sig }}/5</strong></div>
          <n-progress type="line" :percentage="sig * 20" :color="sigColor" :show-indicator="false" />
        </div>
        <n-tag type="info" size="small" round>{{ netType }}</n-tag>
        <span>{{ operator }}</span>
      </n-space>
      <div style="height:12px"></div>
      <n-descriptions :column="1" size="small" label-placement="left" bordered>
        <n-descriptions-item label="连接状态">{{ conn.text }}</n-descriptions-item>
        <n-descriptions-item label="拨号模式">{{ dialMode }}</n-descriptions-item>
        <n-descriptions-item label="运营商">{{ operator }}</n-descriptions-item>
        <n-descriptions-item label="网络类型">{{ netType }}</n-descriptions-item>
        <n-descriptions-item label="WAN IP">{{ wanIp }}</n-descriptions-item>
      </n-descriptions>
    </n-card>

    <n-card title="流量概览" class="traffic-card">
      <template #header-extra><n-button tag="a" :href="router.resolve('/traffic').href" size="small" quaternary>流量详情</n-button></template>
      <n-descriptions :column="2" size="small" bordered>
        <n-descriptions-item label="本次流量">{{ showSize(currentTotal) }}</n-descriptions-item>
        <n-descriptions-item label="连接时长">{{ duration(elapsed) }}</n-descriptions-item>
        <n-descriptions-item label="上传速度">{{ showSize(speed('realtime_tx_thrpt')) }}/s</n-descriptions-item>
        <n-descriptions-item label="下载速度">{{ showSize(speed('realtime_rx_thrpt')) }}/s</n-descriptions-item>
        <n-descriptions-item label="本月流量">{{ showSize(monthlyTotal) }}</n-descriptions-item>
        <n-descriptions-item label="本月时长">{{ duration(amount('monthly_time')) }}</n-descriptions-item>
      </n-descriptions>
    </n-card>

    <n-card title="电源" class="power-card">
      <template #header-extra><n-space align="center" :size="8"><n-tag :type="charging ? 'warning' : 'default'" size="small" round>{{ charging ? '充电中' : '电池供电' }}</n-tag><n-button tag="a" :href="router.resolve('/system').href" size="small" quaternary>系统设置</n-button></n-space></template>
      <n-statistic label="电量">{{ battPct === null ? '—' : battPct + '%' }}</n-statistic>
      <n-progress v-if="battPct !== null" type="line" :percentage="battPct" :status="battPct < 20 ? 'error' : 'success'" style="margin-top:10px" />
    </n-card>
    <n-card title="已连接设备" class="clients-card">
      <template #header-extra><n-button tag="a" :href="router.resolve('/devices').href" size="small" quaternary>管理设备</n-button></template>
      <n-space :size="24">
        <n-statistic label="主网络">{{ s.sta_count ?? '—' }} 台</n-statistic>
        <n-statistic label="访客网络">{{ s.m_sta_count ?? '—' }} 台</n-statistic>
      </n-space>
      <p class="tip">访客网络上限 {{ guestLimit }} 台</p>
    </n-card>
    </div>

    <n-card title="在线设备">
      <template #header-extra><n-button tag="a" :href="router.resolve('/devices').href" size="small" quaternary>设备管理</n-button></template>
      <n-alert v-if="homeError" type="warning">{{ homeError }}</n-alert>
      <n-data-table :columns="stationCols" :data="stations" :pagination="false" size="small" />
    </n-card>

    <n-card title="信号详情" size="small">
      <template #header-extra><n-button tag="a" :href="router.resolve('/device-info').href" size="small" quaternary>设备信息</n-button></template>
      <n-collapse :expanded-names="sigOpen" @update:expanded-names="onSigToggle">
        <n-collapse-item name="sig" title="RSSI / RSCP / RSRP 原始值">
          <span class="tip" style="margin-top:0">数值为设备原始上报</span>
          <div style="height:10px"></div>
          <n-grid cols="1 s:3" responsive="screen" :x-gap="14" :y-gap="10">
            <n-gi><div class="signal-item"><div class="signal-label"><span>RSSI</span><strong>{{ dbm(sigRaw.rssi) }}</strong></div><n-progress type="line" :percentage="signalQuality(sigRaw.rssi, -113, -51)" :status="signalTone(signalQuality(sigRaw.rssi, -113, -51))" :show-indicator="false" /></div></n-gi>
            <n-gi><div class="signal-item"><div class="signal-label"><span>RSCP</span><strong>{{ dbm(sigRaw.rscp) }}</strong></div><n-progress type="line" :percentage="signalQuality(sigRaw.rscp, -120, -25)" :status="signalTone(signalQuality(sigRaw.rscp, -120, -25))" :show-indicator="false" /></div></n-gi>
            <n-gi><div class="signal-item"><div class="signal-label"><span>RSRP</span><strong>{{ dbm(sigRaw.lte_rsrp) }}</strong></div><n-progress type="line" :percentage="signalQuality(sigRaw.lte_rsrp, -140, -44)" :status="signalTone(signalQuality(sigRaw.lte_rsrp, -140, -44))" :show-indicator="false" /></div></n-gi>
          </n-grid>
        </n-collapse-item>
      </n-collapse>
    </n-card>
  </n-space>
</template>

<style scoped>
.overview-grid{display:grid;grid-template-columns:repeat(12,minmax(0,1fr));gap:16px}.network-card{grid-column:span 7}.traffic-card{grid-column:span 5}.power-card,.clients-card{grid-column:span 6}@media(max-width:800px){.network-card,.traffic-card{grid-column:span 12}}@media(max-width:480px){.power-card,.clients-card{grid-column:span 12}}
.tip{color:var(--dim);font-size:12px;margin-top:10px}
.overview-signal{width:150px;display:grid;gap:5px}
.signal-item{display:grid;gap:6px}.signal-label{display:flex;justify-content:space-between;align-items:center;font-size:12px;color:var(--dim)}.signal-label strong{color:#334b49;font-variant-numeric:tabular-nums}
</style>
