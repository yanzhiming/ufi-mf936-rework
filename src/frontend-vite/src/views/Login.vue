<script setup>
import { computed, onMounted, onUnmounted, ref } from 'vue'
import { useRouter } from 'vue-router'
import { NAlert, NCard, NInput, NButton, NForm, NFormItem, useMessage } from 'naive-ui'
import { api, classifySimLock, MOCK } from '../api'
import { store } from '../store'
const router = useRouter(), message = useMessage()
const SMS_ONLY = location.port === '8081'
const pw = ref(''), busy = ref(false), mode = ref('login')
const pin = ref(''), puk = ref(''), newPin = ref(''), confirmPin = ref(''), sim = ref({})
const remaining = ref(null), lockUntil = ref(0), now = ref(Date.now())
let timer
const seconds = computed(() => Math.max(0, Math.ceil((lockUntil.value-now.value)/1000)))
const loginLocked = computed(() => remaining.value === 0 && (!lockUntil.value || seconds.value > 0))
const countLabel = value => /^\d+$/.test(String(value ?? '')) ? String(value) : '未知'
async function readLoginLock() {
  if (MOCK) return
  const j = await api.status('psw_fail_num_str,login_lock_time')
  const raw = String(j.psw_fail_num_str ?? '')
  remaining.value = /^\d+$/.test(raw) ? Number(raw) : null
  const rawWait = String(j.login_lock_time ?? '')
  const wait = /^\d+$/.test(rawWait) ? Number(rawWait) : null
  lockUntil.value = remaining.value === 0 && wait !== null ? Date.now()+wait*1000 : 0
}
async function refreshSim({ navigate = false } = {}) {
  const j = await api.simStatus()
  sim.value = j
  const state = classifySimLock(j)
  mode.value = state === 'ready' ? 'ready' : state
  if (state === 'ready' && navigate) { await router.replace('/'); return }
}
async function doLogin() {
  if (busy.value) return
  busy.value = true
  try {
    await readLoginLock()
    if (loginLocked.value) { message.warning(seconds.value ? `账户暂时锁定，请等待 ${seconds.value} 秒` : '设备报告没有剩余登录次数，请稍后重新读取'); return }
    const result = await api.loginResult(pw.value)
    pw.value = ''
    if (result === '0' || result === '4') {
      store.loggedIn = true; mode.value = 'checking'
      /* 控制令牌由登录响应自动下发；缺失说明控制服务版本较旧 */
      if (!MOCK && !sessionStorage.getItem('controlToken')) {
        message.warning('控制服务未在登录响应中下发令牌，部分功能将不可用；请更新部署后重试')
      }
      if (SMS_ONLY) { mode.value = 'ready'; await router.replace('/sms'); return }
      try { await refreshSim({navigate:true}) }
      catch { mode.value = 'unknown'; message.error('登录成功，但无法读取 SIM 状态，请重试') }
    } else {
      await readLoginLock()
      message.error(result === '5' ? '设备返回特殊登录状态（5），请在原厂后台核对后重试' : result === '2' ? '设备提示已有其他用户登录' : result === '3' ? '管理密码错误' : '设备拒绝登录')
    }
  } catch (e) { message.error(e.message || '无法连接设备，请检查连接后重试') }
  finally { busy.value = false }
}
async function submitSim() {
  if (busy.value) return
  if (mode.value === 'pin' && !/^\d{4,8}$/.test(pin.value)) return message.error('PIN 必须为 4–8 位数字')
  if (mode.value === 'puk' && (!/^\d{8}$/.test(puk.value) || !/^\d{4,8}$/.test(newPin.value) || newPin.value !== confirmPin.value)) return message.error('PUK 须为 8 位数字，新 PIN 须为 4–8 位数字且两次一致')
  busy.value = true
  const oldMode = mode.value
  try {
    const payload = oldMode === 'pin' ? { goformId:'ENTER_PIN', PinNumber:pin.value } : { goformId:'ENTER_PUK', PUKNumber:puk.value, PinNumber:newPin.value }
    const result = await api.write(payload)
    pin.value=''; puk.value=''; newPin.value=''; confirmPin.value=''
    if (result?.result !== 'success') { await refreshSim(); message.error('设备未接受代码，请核对剩余次数'); return }
    mode.value='checking'
    await api.pollFlag('modem_main_state,pinnumber,puknumber', j => {
      const s=classifySimLock(j)
      return s !== 'unknown' && s !== oldMode
    }, {interval:1000,timeout:20000})
    await refreshSim({navigate:true})
  } catch(e) { try { await refreshSim() } catch { mode.value='unknown' }; message.error(e.message || 'SIM 状态未确认，请重试') }
  finally { busy.value=false }
}
async function retryStatus() {
  busy.value = true
  try { await refreshSim({navigate:true}) } catch { mode.value='unknown'; message.error('无法读取 SIM 状态，请重试') }
  finally { busy.value=false }
}
async function logout() { await api.logout(); store.loggedIn=false; mode.value='login'; sim.value={}; remaining.value=null; lockUntil.value=0 }
onMounted(async () => {
  timer=setInterval(()=>{now.value=Date.now()},1000)
  if (store.loggedIn) { if (SMS_ONLY) { mode.value='ready'; await router.replace('/sms'); return }; mode.value='checking'; await retryStatus(); return }
  if (!MOCK && (sessionStorage.getItem('uhi') || document.cookie.split(';').some(item => item.trim().startsWith('UFIControlToken=')))) {
    try {
      const j = await api.status('loginfo')
      if (j.loginfo==='ok') { store.loggedIn=true; if (SMS_ONLY) { mode.value='ready'; await router.replace('/sms') } else { mode.value='checking'; await retryStatus() } }
    } catch { /* The login form remains available. */ }
  }
})
onUnmounted(()=>clearInterval(timer))
</script>
<template>
  <div class="login-wrap"><n-card class="login-card" style="width:min(440px,100%)">
    <div class="login-brand"><span class="login-symbol">⌁</span><span>UFi <b>{{ SMS_ONLY ? '短信管理' : '控制台' }}</b></span></div>
    <h1 class="login-title">{{ SMS_ONLY ? '登录短信管理' : '欢迎回来' }}</h1><p class="login-subtitle">{{ SMS_ONLY ? '使用设备管理员密码继续' : '登录以管理您的随身 Wi-Fi' }}</p>
    <n-alert v-if="MOCK" type="info" style="margin-bottom:20px">演示模式 · 不会修改设备设置</n-alert>
    <n-form v-if="mode==='login'" label-placement="top">
      <n-form-item label="管理员密码"><n-input v-model:value="pw" type="password" show-password-on="click" placeholder="密码" @keydown.enter="doLogin" /></n-form-item>
      <n-alert v-if="seconds>0" type="warning">登录已锁定，约 {{ seconds }} 秒后可重试。</n-alert>
      <p v-else-if="remaining!==null && remaining>0 && remaining<5">剩余登录尝试次数：{{ remaining }}</p><n-alert v-else-if="loginLocked" type="warning">设备报告没有剩余登录次数，等待时间未知。请稍后重新读取。</n-alert><n-button v-if="loginLocked && !lockUntil" text type="primary" :loading="busy" @click="readLoginLock().catch(() => message.error('无法读取锁定状态'))">重新读取登录状态</n-button>
      <n-button type="primary" block :disabled="loginLocked" :loading="busy" @click="doLogin">{{ SMS_ONLY ? '进入短信管理' : '进入控制台' }}</n-button>
    </n-form>
    <template v-else-if="mode==='pin' || mode==='puk'">
      <n-alert type="warning">SIM 卡需要{{ mode==='pin' ? ' PIN' : ' PUK' }} 解锁。错误尝试可能锁定 SIM 卡。</n-alert>
      <p>PIN 剩余次数：{{ countLabel(sim.pinnumber) }}；PUK 剩余次数：{{ countLabel(sim.puknumber) }}</p>
      <n-form v-if="mode==='pin'" label-placement="top"><n-form-item label="PIN"><n-input v-model:value="pin" type="password" :maxlength="8" @keydown.enter="submitSim" /></n-form-item></n-form>
      <n-form v-else label-placement="top"><n-form-item label="PUK"><n-input v-model:value="puk" type="password" :maxlength="8" /></n-form-item><n-form-item label="新 PIN"><n-input v-model:value="newPin" type="password" :maxlength="8" /></n-form-item><n-form-item label="确认新 PIN"><n-input v-model:value="confirmPin" type="password" :maxlength="8" @keydown.enter="submitSim" /></n-form-item></n-form>
      <n-button type="primary" block :loading="busy" @click="submitSim">解锁 SIM</n-button><n-button text style="margin-top:12px" :disabled="busy" @click="logout">退出登录</n-button>
    </template>
    <template v-else-if="mode==='puk_locked'"><n-alert type="error">SIM 卡已锁定，PUK 重试次数已用尽或设备报告 SIM 损坏。请联系运营商。</n-alert><p><n-button @click="logout">退出登录</n-button></p></template>
    <template v-else><n-alert type="info">{{ mode==='checking' ? '正在读取 SIM 状态…' : '暂时无法确认 SIM 状态，请稍后重试。' }}</n-alert><p><n-button :loading="busy" @click="retryStatus">重新读取</n-button> <n-button :disabled="busy" @click="logout">退出登录</n-button></p></template>
  </n-card></div>
</template>

<style scoped>
.login-card{box-shadow:0 22px 60px rgba(30,84,70,.10);border:1px solid #e4eeea}.login-brand{display:flex;align-items:center;gap:10px;color:#41625c;font-size:13px;letter-spacing:.02em}.login-symbol{display:grid;place-items:center;width:34px;height:34px;border-radius:10px;background:#168477;color:white;font-size:23px}.login-title{font-size:25px;letter-spacing:-.04em;color:#173d37;margin:28px 0 7px}.login-subtitle{color:#879b96;font-size:13px;margin:0 0 25px}
</style>
