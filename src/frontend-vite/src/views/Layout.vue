<script setup>
import { ref, computed, watch, onMounted, onUnmounted, h } from 'vue'
import { RouterLink, useRoute, useRouter } from 'vue-router'
import { NLayout, NLayoutSider, NLayoutContent, NMenu, NTag, NButton, NSpace, NDrawer, NDrawerContent, NIcon, NScrollbar } from 'naive-ui'
import { HomeOutline, PeopleOutline, ChatbubbleEllipsesOutline, BarChartOutline, SettingsOutline, HardwareChipOutline, CloudOutline, BuildOutline, WifiOutline, CellularOutline, ShieldCheckmarkOutline, BusinessOutline } from '@vicons/ionicons5'
import { store } from '../store'
import { api, MOCK } from '../api'
import { capabilities } from '../capabilities'

const route = useRoute(), router = useRouter()
const stockUrl = `http://${location.hostname}/index.html`
const pagePath = computed(() => route.path === '/messaging' || route.path.startsWith('/messaging/') ? '/messaging' : route.path)
const active = pagePath
const icon = component => () => h(NIcon, { size: 18 }, { default: () => h(component) })
const menuOptions = [
  { label: '总览', key: '/', icon: icon(HomeOutline) },
  { label: '连接与短信', key: 'g-connect', children: [
    { label: '已连接设备', key: '/devices', icon: icon(PeopleOutline) },
    ...(capabilities.atSms ? [{ label: '短信', key: '/messaging', icon: icon(ChatbubbleEllipsesOutline) }] : [])
  ] },
  { label: '流量与状态', key: 'g-status', children: [
    { label: '设备信息', key: '/device-info', icon: icon(HardwareChipOutline) },
    { label: '流量统计', key: '/traffic', icon: icon(BarChartOutline) },
    { label: '流量提醒', key: '/traffic-alert', icon: icon(BarChartOutline) }
  ] },
  { label: '网络设置', key: 'g-network', children: [
    { label: '无线网络', key: '/wifi', icon: icon(WifiOutline) },
    { label: '移动网络', key: '/network', icon: icon(CellularOutline) },
    { label: '防火墙', key: '/firewall', icon: icon(ShieldCheckmarkOutline) },
    { label: '局域网', key: '/lan', icon: icon(BusinessOutline) }
  ] },
  { label: '设备管理', key: 'g-device', children: [
    { label: '系统设置', key: '/system', icon: icon(SettingsOutline) },
    { label: '系统诊断', key: '/diagnostics', icon: icon(BuildOutline) },
  ] },
  { label: '云端服务', key: 'g-cloud', children: [
    { label: '云端绑定', key: '/cloud-binding', icon: icon(CloudOutline) }
  ] }
]
const parentByPath = {
  '/devices': 'g-connect', '/messaging': 'g-connect',
  '/device-info': 'g-status', '/traffic': 'g-status', '/traffic-alert': 'g-status',
  '/wifi': 'g-network', '/network': 'g-network', '/firewall': 'g-network', '/lan': 'g-network',
  '/system': 'g-device', '/diagnostics': 'g-device', '/welcome': 'g-device',
  '/cloud-binding': 'g-cloud'
}
const expandedKeys = ref([])
watch(pagePath, path => { expandedKeys.value = parentByPath[path] ? [parentByPath[path]] : [] }, { immediate: true })
const pageInfo = {
  '/': ['设备总览', '查看网络连接、流量和在线设备'], '/devices': ['已连接设备', '管理连接到无线网络的设备'],
  '/messaging': ['短信', '查看和管理设备短信'], '/device-info': ['设备信息', '查看设备与网络的详细状态'],
  '/traffic': ['流量统计', '查看当前连接和本月用量'], '/traffic-alert': ['流量提醒', '设置流量或时长提醒'],
  '/wifi': ['无线网络', '管理 Wi-Fi 和访客网络'],
  '/network': ['移动网络', '管理移动数据、选网和 APN'], '/firewall': ['防火墙', '管理网络访问规则'],
  '/lan': ['局域网', '管理局域网和 DHCP 设置'], '/system': ['系统设置', '管理设备与系统设置'],
  '/cloud-binding': ['云端绑定', '绑定云端短信服务，或保持本地模式'],
  '/diagnostics': ['系统诊断', '查看资源占用、运行服务并执行只读诊断指令'],
  '/welcome': ['首次配置', '仅在设备首次启用时自动显示']
}
const title = computed(() => pageInfo[pagePath.value] || ['设备管理', '管理您的随身 Wi-Fi'])
const statusData = computed(() => store.status)
const batteryPct = computed(() => {
  const raw = [statusData.value.battery_vol_percent, statusData.value.battery_capacity]
    .find(v => v !== '' && v != null && Number.isFinite(Number(v)) && Number(v) >= 0 && Number(v) <= 100)
  return raw == null ? null : Math.round(Number(raw))
})
const charging = computed(() => String(statusData.value.battery_charging) === '1')
const batteryTone = computed(() => batteryPct.value == null ? 'unknown' : batteryPct.value <= 10 ? 'critical' : batteryPct.value <= 20 ? 'low' : batteryPct.value <= 50 ? 'medium' : 'high')
const topbarStatus = computed(() => {
  const s = statusData.value
  if (!store.deviceOnline) return { label: '设备离线', tone: 'offline' }
  if (s.modem_main_state === 'modem_sim_destroy' || s.modem_main_state === 'modem_waitpuk') return { label: 'SIM 需 PUK', tone: 'danger' }
  if (s.modem_main_state === 'modem_waitpin') return { label: 'SIM 需 PIN', tone: 'warning' }
  if (['1', 'Internal', 'International'].includes(String(s.simcard_roam || ''))) return { label: '漫游中', tone: 'warning' }
  const connection = {
    ppp_connected: { label: '网络已连接', tone: 'connected' },
    ppp_connecting: { label: '网络连接中', tone: 'busy' },
    ppp_disconnecting: { label: '网络断开中', tone: 'busy' },
    ppp_disconnected: { label: '网络未连接', tone: 'idle' }
  }
  return connection[s.ppp_status] || { label: '设备在线', tone: 'connected' }
})
const logout = async () => { await api.logout(); store.loggedIn = false; store.invalidatePoll(); await router.push('/login') }
async function refreshCloudBinding() {
  if (MOCK) { store.cloudBound = false; return }
  try { store.cloudBound = !!(await api.cloudBinding()).bound }
  catch { store.cloudBound = false }
}
const isDesktop = ref(window.innerWidth >= 768), drawer = ref(false)
const renderMenuLabel = option => {
  if (typeof option.key !== 'string' || !option.key.startsWith('/')) return option.label
  return h(RouterLink, { to: option.key, class: 'menu-route-link', onClick: () => { drawer.value = false } }, { default: () => option.label })
}
const mq = window.matchMedia('(min-width: 768px)')
const onMq = e => { isDesktop.value = e.matches; if (e.matches) drawer.value = false }
onMounted(() => { mq.addEventListener('change', onMq); refreshCloudBinding() })
onUnmounted(() => mq.removeEventListener('change', onMq))
</script>

<template>
  <n-layout has-sider class="app-shell">
    <n-layout-sider v-if="isDesktop" bordered :width="232" content-style="display:flex;flex-direction:column;height:100%;min-height:0;overflow:hidden" class="app-sider">
      <div class="brand"><span class="brand-mark"><svg viewBox="0 0 24 24" fill="none" aria-hidden="true"><path d="M3 9c5-5 13-5 18 0M6.5 12.5c3-3 8-3 11 0M10 16c1-1 3-1 4 0M12 19h.01" stroke="currentColor" stroke-width="2" stroke-linecap="round"/></svg></span><span><strong>UFi 控制台</strong><small>MF936 设备管理</small></span></div>
      <div class="nav-caption">管理菜单</div>
      <n-scrollbar class="sidebar-menu-scroll">
        <n-menu v-model:expanded-keys="expandedKeys" :value="active" :options="menuOptions" :render-label="renderMenuLabel" :indent="18" accordion />
      </n-scrollbar>
      <div class="sidebar-footer"><span class="sidebar-dot"></span> 本地设备管理</div>
    </n-layout-sider>
    <n-layout class="app-main">
      <header class="topbar" :class="{ 'is-charging': charging }" :data-battery="batteryTone" :data-state="topbarStatus.tone" :style="{ '--battery-level': (batteryPct ?? 0) + '%', '--battery-mini-level': (batteryPct ?? 0) + '%' }">
        <n-space align="center" :size="12">
          <n-button v-if="!isDesktop" quaternary aria-label="打开菜单" @click="drawer = true">☰</n-button>
          <span class="topbar-label">{{ isDesktop ? '设备管理 / ' : 'UFi 控制台 / ' }}<strong>{{ title[0] }}</strong></span>
        </n-space>
        <n-space align="center" :size="10" :wrap="false" class="topbar-actions">
          <span class="topbar-state" :class="`tone-${topbarStatus.tone}`"><i></i>{{ topbarStatus.label }}</span>
          <span class="battery-chip" :class="[`battery-${batteryTone}`, { charging }]" :title="charging ? '正在充电' : '电池电量'">
            <span class="battery-glyph"><i></i></span>
            <strong>{{ batteryPct === null ? '—' : `${batteryPct}%` }}</strong>
            <span v-if="charging" class="charging-mark">充电</span>
          </span>
          <n-tag v-if="MOCK" type="warning" size="small" round>演示模式</n-tag>
          <a class="topbar-stock" :href="stockUrl">原厂后台</a>
          <router-link class="topbar-cloud" to="/cloud-binding">{{ store.cloudBound ? '已连接云端' : '云端绑定' }}</router-link>
          <n-button quaternary size="small" @click="logout">退出</n-button>
        </n-space>
      </header>
      <n-layout-content class="page-scroll" :class="{ 'page-scroll-messaging': route.path === '/messaging' || route.path.startsWith('/messaging/') }" :native-scrollbar="false">
        <main class="page-content" :class="{ 'page-content-messaging': route.path === '/messaging' || route.path.startsWith('/messaging/') }">
          <router-view />
        </main>
      </n-layout-content>
    </n-layout>
    <n-drawer v-model:show="drawer" placement="left" :width="260">
      <n-drawer-content title="UFi 控制台" :native-scrollbar="false">
        <n-menu v-model:expanded-keys="expandedKeys" :value="active" :options="menuOptions" :render-label="renderMenuLabel" :indent="18" accordion />
      </n-drawer-content>
    </n-drawer>
  </n-layout>
</template>

<style scoped>
.sidebar-menu-scroll { flex: 1; min-height: 0; }
:deep(.menu-route-link) { color: inherit; text-decoration: none; }
.topbar-cloud { color: inherit; text-decoration: none; white-space: nowrap; }
</style>
