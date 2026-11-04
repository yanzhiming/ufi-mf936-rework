import { createRouter, createWebHashHistory } from 'vue-router'
import { store } from './store'
import { api, classifySimLock, MOCK } from './api'
import Layout from './views/Layout.vue'
import Login from './views/Login.vue'
const SMS_ONLY = location.port === '8081'
const Diagnostics = () => import('./views/Diagnostics.vue')
const Home = () => import('./views/Home.vue')
const Devices = () => import('./views/Devices.vue')
const DeviceInfo = () => import('./views/DeviceInfo.vue')
const WelcomeSetup = () => import('./views/WelcomeSetup.vue')
const Messaging = () => import('./views/Messaging.vue')
const Traffic = () => import('./views/Traffic.vue')
const TrafficAlert = () => import('./views/TrafficAlert.vue')
const Wifi = () => import('./views/Wifi.vue')
const Network = () => import('./views/Network.vue')
const Firewall = () => import('./views/Firewall.vue')
const Lan = () => import('./views/Lan.vue')
const SystemPage = () => import('./views/System.vue')
const CloudBinding = () => import('./views/CloudBinding.vue')
const NotFound = () => import('./views/NotFound.vue')

export const router = createRouter({
  history: createWebHashHistory(),
  routes: SMS_ONLY ? [
    { path: '/login', component: Login },
    { path: '/sms/:number?', component: () => import('./views/Messaging.vue'), meta: { auth: true } },
    { path: '/', redirect: '/sms' },
    { path: '/:pathMatch(.*)*', redirect: '/sms' }
  ] : [
    { path: '/login', component: Login },
    { path: '/', component: Layout, meta: { auth: true }, children: [
      { path: '', component: Home },
      { path: 'devices', component: Devices },
      { path: 'device-info', component: DeviceInfo },
      { path: 'extra-features', redirect: '/' },
      { path: 'welcome', component: WelcomeSetup },
      { path: 'quick-setup', redirect: '/network' },
      { path: 'messaging/:number?', component: Messaging },
      { path: 'traffic', component: Traffic },
      { path: 'traffic-alert', component: TrafficAlert },
      { path: 'wifi', component: Wifi },
      { path: 'network', component: Network },
      { path: 'firewall', component: Firewall },
      { path: 'lan', component: Lan },
      { path: 'system', component: SystemPage },
      { path: 'cloud-binding', component: CloudBinding },
      { path: 'diagnostics', component: Diagnostics }
    ]},
    { path: '/:pathMatch(.*)*', component: NotFound }
  ]
})
router.beforeEach(async to => {
  if (!to.matched.some(r => r.meta.auth)) return true
  if (!store.loggedIn) {
    /* 刷新恢复:用 sessionStorage 里的中间哈希静默重登 */
    if (await api.restore()) store.loggedIn = true
    else return '/login'
  }
  if (SMS_ONLY) return true
  try {
    const state = classifySimLock(await api.simStatus())
    if (state !== 'ready') return { path: '/login', query: { sim: '1' } }
  } catch {
    return { path: '/login', query: { sim: '1' } }
  }
  if (!MOCK) {
    try {
      const privacy = await api.status('privacy_read_flag')
      if (String(privacy.privacy_read_flag) === '0' && to.path !== '/welcome') return '/welcome'
      if (String(privacy.privacy_read_flag) === '1' && to.path === '/welcome') return '/'
    } catch { /* 状态不可用时交给各页面展示设备错误 */ }
  }
  return true
})
