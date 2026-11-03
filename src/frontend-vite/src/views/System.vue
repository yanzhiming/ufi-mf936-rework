<script setup>
import { ref, computed, onMounted } from 'vue'
import { NCard, NButton, NDescriptions, NDescriptionsItem, NSpace, NInput, NSelect, NForm, NFormItem, NGrid, NGi, NAlert, NTag, NModal, NTabs, NTabPane, useMessage, useDialog } from 'naive-ui'
import { api, SHAU, MOCK } from '../api'
import { store } from '../store'
const message = useMessage()
const dialog = useDialog()

const busy = ref(false)
const d = ref({})
const INFO_CMDS = 'web_version,sim_imsi,syslog_mode,debug_level,sysIdleTimeToSleep,wifi_coverage,wifi_cur_state,WscModeOption,Language,pin_status,pinnumber,puknumber,simcard_active_slot_temp,usim_active'

const load = async () => {
  busy.value = true
  try {
    if (MOCK) d.value = { web_version: '演示', sim_imsi: '—', syslog_mode: '—', debug_level: '—', sysIdleTimeToSleep: '-1', pin_status: '0', pinnumber: '0', puknumber: '10', simcard_active_slot_temp: '2', usim_active: '1' }
    else d.value = await api.status(INFO_CMDS)
    sleep.value = String(d.value.sysIdleTimeToSleep ?? '')
    coverage.value = d.value.wifi_coverage || ''
    lang.value = d.value.Language || ''
  } catch (e) { message.error(e.message || '读取系统信息失败') }
  finally { busy.value = false }
}
onMounted(load)

/* ===== 卡槽管理(2026-11-02 逆向固件后实装,详见 docs/device.md) =====
 * 本机三槽:0=实体卡(用户自插的 SIM),1=ESIM1(板载贴片·电信),2=ESIM2(板载贴片·联通)。
 * 锁标志 usim_active:0=实体卡槽锁定,1=已解锁(原厂解锁页提交 SIM_UNLOCK_SIMCARD_SLOT
 * +card_key,固件比对 encipher(IMEI 末6位):每位×2取个位再整体倒序;商家失联时
 * 亦可经设备 shell /bin/nv set usim_active=1 直写标志)。锁定时切槽返回 result=2。
 * 切槽后 zte_mifi 执行 cfun=0/1;切到实体卡(0)会触发整机重启(实测约 2-3 分钟),
 * 原厂警告:切到实体卡后再使用贴片卡须恢复出厂设置。 */
const SLOT_NAMES = { 0: '实体卡', 1: 'ESIM1 (贴片·电信)', 2: 'ESIM2 (贴片·联通)' }
const slotLock = computed(() => ({ '0': 'locked', '1': 'unlocked' }[String(d.value.usim_active)] || 'unknown'))
const unlocked = computed(() => slotLock.value === 'unlocked')
const curSlot = computed(() => String(d.value.simcard_active_slot_temp ?? '') || '—')
const unlockKey = ref('')
const unlockModal = ref(false)
const doUnlock = async () => {
  const key = unlockKey.value.trim()
  if (!key) { message.error('请输入解锁密钥(card_key)'); return }
  busy.value = true
  try {
    const j = await api.write({ goformId: 'SIM_UNLOCK_SIMCARD_SLOT', card_key: key })
    if (j.result === 'success') {
      unlockModal.value = false
      unlockKey.value = ''
      await load()
      if (d.value.usim_active === '1') message.success('卡槽已解锁并回读确认')
      else message.warning('设备已接受请求，但未能回读确认解锁状态')
    } else message.error('密钥不正确或设备拒绝(result=' + (j.result ?? '空') + ')')
  } catch (e) { message.error(e.message || '解锁失败') } finally { busy.value = false }
}
/* 切换槽位;eSIM(1/2)已硬禁用(2026-11-03):两颗贴片停机且商家失联,
 * 服务端 ss-api 仅放行 card_index=0,UI 同步收敛为实体卡单按钮。
 * 切到实体卡(0)时设备会整机重启,提交后不轮询。 */
const switchSlot = (idx) => {
  const cur = String(d.value.simcard_active_slot_temp ?? '')
  if (String(idx) !== '0' || String(idx) === cur) { message.error('仅支持切换到实体卡槽(0)，或目标与当前槽位相同'); return }
  if (slotLock.value === 'unknown') { message.error('卡槽状态未知，请刷新后再试'); return }
  if (idx === 0 && !unlocked.value) { message.error('实体卡槽未解锁，请先解锁'); unlockModal.value = true; return }
  const toPhysical = idx === 0
  const content = toPhysical
    ? '切换到实体卡后，如需再使用板载贴片卡(ESIM)必须恢复出厂设置。设备将整机重启，全程约 2-3 分钟，期间管理页面无法访问，请耐心等待后刷新。确定切换？'
    : '切换时设备会重启调制解调器，耗时约 1 分钟，期间无法上网（本管理页面不受影响）。确定切换？'
  dialog.warning({
    title: `切换到「${SLOT_NAMES[idx]}」`,
    content,
    positiveText: '切换', negativeText: '取消',
    onPositiveClick: async () => {
      busy.value = true
      try {
        const j = await api.write({ goformId: 'SIM_SWITCH_SIMCARD', card_index: String(idx) })
        if (j.result !== 'success') {
          if (j.result === '2') { message.error('实体卡槽未解锁，请先解锁'); unlockModal.value = true }
          else if (j.result === '1') message.error('切卡失败，请确认目标卡槽已插入 SIM 卡')
          else message.error('设备拒绝切槽(result=' + (j.result ?? '空') + ')')
          return
        }
        if (toPhysical) {
          message.warning('切槽已受理，设备即将整机重启(约 2-3 分钟)。页面恢复后请在设备信息中核对状态。')
          return
        }
        message.info('切槽指令已受理，等待调制解调器重启(约 1 分钟)…')
        /* 轮询:等 slot 读数稳定到目标槽(射频重启期间该字段可能为空) */
        const deadline = Date.now() + 120000
        let settled = false
        while (Date.now() < deadline) {
          await new Promise(r => setTimeout(r, 8000))
          try {
            const s = await api.status('simcard_active_slot_temp')
            if (s.simcard_active_slot_temp === String(idx)) { settled = true; break }
          } catch {}
        }
        await load()
        if (settled) message.success(`已切换到「${SLOT_NAMES[idx]}」，等待网络注册`)
        else message.warning('切槽已受理但状态未回读确认，请稍后在设备信息里核对')
      } catch (e) { message.error(e.message || '切槽失败') } finally { busy.value = false }
    }
  })
}

/* 修改管理密码:原厂对两个口令各自独立大写 SHA256(无 LD) */
const pw = ref({ old: '', nw: '', again: '' })
const changePw = async () => {
  if (!pw.value.old || pw.value.nw.length < 5 || pw.value.old === pw.value.nw) { message.error('新密码至少 5 位，且不能与旧密码相同'); return }
  if (pw.value.nw !== pw.value.again) { message.error('两次输入的新密码不一致'); return }
  busy.value = true
  try {
    const j = await api.write({ goformId: 'CHANGE_PASSWORD', newPassword: SHAU(pw.value.nw), oldPassword: SHAU(pw.value.old) })
    if (j.result === 'success') {
      pw.value = { old: '', nw: '', again: '' }
      sessionStorage.removeItem('uhi')
      message.success('管理密码已修改，下次登录使用新密码')
    } else if (j.result === 'error' || j.error) {
      message.error('旧密码不正确或修改被拒绝')
    } else message.warning('设备返回异常，请重新登录验证新密码')
  } catch (e) { message.error(e.message || '修改失败') } finally { busy.value = false }
}

/* PIN 管理:ENTER_PIN/ENTER_PUK;启停用与改 PIN 共用 ENABLE_PIN(字段区分) */
const pin = ref({ code: '', puk: '', newpin: '', newpin2: '' })
const pinModal = ref(false)
const pinAction = ref('enter')
const submitPin = async () => {
  try {
    if (pinAction.value === 'puk' ? !/^\d{8}$/.test(pin.value.puk) : !/^\d{4,8}$/.test(pin.value.code)) { message.error('PIN 须为 4–8 位数字，PUK 须为 8 位数字'); return }
    if (['puk','change'].includes(pinAction.value) && (!/^\d{4,8}$/.test(pin.value.newpin) || pin.value.newpin !== pin.value.newpin2)) { message.error('新 PIN 须为 4–8 位数字，且两次输入一致'); return }
    if (String(d.value.puknumber) === '0') { message.error('PUK 已锁定，无法继续操作'); return }
    if (['enable','disable','change'].includes(pinAction.value) && store.status.ppp_status !== 'ppp_disconnected') { message.error('请先断开移动网络'); return }
    busy.value = true
    let body
    if (pinAction.value === 'enter') body = { goformId: 'ENTER_PIN', PinNumber: pin.value.code }
    else if (pinAction.value === 'puk') {
      if (pin.value.newpin.length < 4) { message.error('新 PIN 至少 4 位'); return }
      body = { goformId: 'ENTER_PUK', PUKNumber: pin.value.puk, PinNumber: pin.value.newpin }
    } else if (pinAction.value === 'disable') body = { goformId: 'DISABLE_PIN', OldPinNumber: pin.value.code }
    else { // enable / change
      if (pinAction.value === 'change' && pin.value.newpin.length < 4) { message.error('新 PIN 至少 4 位'); return }
      body = { goformId: 'ENABLE_PIN', OldPinNumber: pin.value.code }
      if (pinAction.value === 'change') body.NewPinNumber = pin.value.newpin
    }
    const j = await api.write(body)
    if (j.result === 'success') {
      pinModal.value = false
      pin.value = { code: '', puk: '', newpin: '', newpin2: '' }
      await load()
      message.success('PIN 操作已提交并回读状态')
    } else message.error('设备拒绝该 PIN 操作(result=' + (j.result ?? '空') + ')')
  } catch (e) { message.error(e.message || 'PIN 操作失败') } finally { busy.value = false }
}

const openPin = (act) => {
  pinAction.value = act
  pin.value = { code: '', puk: '', newpin: '', newpin2: '' }
  pinModal.value = true
}

/* 休眠与省电 */
const sleepOpts = [{ label: '永不休眠', value: '-1' }, ...[5, 10, 20, 30, 60, 120].map(v => ({ label: v + ' 分钟', value: String(v) }))]
const sleep = ref(''), coverage = ref('')
async function wifiGuard() {
  const state = await api.status('wifi_cur_state,WscModeOption')
  if (state.wifi_cur_state !== '1') throw new Error('无线射频未开启或状态未知')
  if (state.WscModeOption === undefined || state.WscModeOption === '') throw new Error('WPS 状态未知')
  if (String(state.WscModeOption) === '1') throw new Error('WPS 正在运行，请等待结束后重试；本设备未验证手动停止方法')
}
async function saveRadioSetting(id, key, value) {
  busy.value = true
  try {
    await wifiGuard()
    const j = await api.write({ goformId: id, [key]: value })
    if (j.result !== 'success') throw new Error('设备未确认设置')
    const actual = await api.status(key)
    if (String(actual[key]) !== String(value)) throw new Error('设备读回值不一致，请核对')
    await load(); message.success('设置已保存并回读确认')
  }
  catch (e) { message.error(e.message || '保存失败') } finally { busy.value = false }
}
const saveSleep = () => {
  if (!sleepOpts.some(o => o.value === sleep.value)) return message.error('请选择有效休眠时间')
  return saveRadioSetting('SET_WIFI_SLEEP_INFO', 'sysIdleTimeToSleep', sleep.value)
}
const saveCoverage = () => {
  if (!['short_mode','medium_mode','long_mode'].includes(coverage.value)) return message.error('请选择有效覆盖范围')
  return saveRadioSetting('SET_WIFI_COVERAGE', 'wifi_coverage', coverage.value)
}

/* 语言(原厂 zh-cn / en) */
const lang = ref('')
const saveLang = async () => {
  busy.value = true
  try { if (!['zh-cn','en'].includes(lang.value)) throw new Error('请选择语言'); const result = await api.write({ goformId: 'SET_WEB_LANGUAGE', Language: lang.value }); if (result.result !== 'success') throw new Error('设备未确认语言设置'); const j = await api.status('Language'); if (j.Language !== lang.value) throw new Error('设备读回语言不一致'); message.success('语言已保存并回读确认') }
  catch (e) { message.error(e.message || '保存失败') } finally { busy.value = false }
}

/* 电源与恢复出厂 */
const reboot = () => {
  dialog.warning({ title: '重启设备', content: '重启期间本后台与网络都会中断，约 1-2 分钟后自动恢复。确定重启？', positiveText: '重启', negativeText: '取消', onPositiveClick: async () => {
    busy.value = true
    try { const result = await api.write({ goformId: 'REBOOT_DEVICE' }); if (result.result !== 'success') throw new Error('设备未确认重启'); message.info('重启请求已受理，请稍后手动刷新页面') }
    catch (e) { message.error(e.message || '重启指令发送失败') } finally { busy.value = false }
  } })
}
const shutdown = () => {
  dialog.error({ title: '关闭设备', content: '关机后需要手动按电源键开机。确定关机？', positiveText: '关机', negativeText: '取消', onPositiveClick: async () => {
    busy.value = true
    try { const result = await api.write({ goformId: 'SHUTDOWN_DEVICE' }); if (result.result !== 'success') throw new Error('设备未确认关机'); message.info('关机请求已受理') }
    catch (e) { message.error(e.message || '关机指令发送失败') } finally { busy.value = false }
  } })
}
const factory = () => {
  dialog.error({
    title: '恢复出厂设置',
    content: '可能清除 Wi-Fi、APN 和管理密码等配置，设备管理地址也可能复位。此操作不可撤销！',
    positiveText: '恢复出厂', negativeText: '取消',
    onPositiveClick: async () => {
      busy.value = true
      try {
        const result = await api.write({ goformId: 'RESTORE_FACTORY_SETTINGS' })
        if (result.result !== 'success') throw new Error('设备未确认恢复出厂设置')
        message.info('恢复指令已发送，等待设备完成(最长约 2 分钟)…')
        await api.pollFlag('restore_flag', j => j.restore_flag === '1', { interval: 5000, timeout: 150000 })
        try { await api.write({ goformId: 'RESULT_RESTORE' }) } catch {}
        message.warning('设备已恢复出厂设置：Wi-Fi 名称/密码、管理密码均已复位，请用默认凭据重新连接')
      } catch (e) { message.error(e.message || '恢复出厂失败或超时') } finally { busy.value = false }
    }
  })
}
</script>

<template>
  <n-space vertical :size="12">
    <n-alert type="warning" :bordered="false">
      重启、关机与恢复出厂会中断连接；恢复出厂可能清除设备配置。
    </n-alert>

    <n-tabs type="line" :animated="false">
      <n-tab-pane name="device" tab="设备与 SIM">
        <n-space vertical :size="12">
    <n-card title="设备信息">
      <n-descriptions :column="2" size="small" label-placement="left" bordered>
        <n-descriptions-item label="型号">{{ store.status.model_name }}</n-descriptions-item>
        <n-descriptions-item label="硬件版本">{{ store.status.hardware_version }}</n-descriptions-item>
        <n-descriptions-item label="固件">{{ store.status.wa_inner_version }} (web: {{ d.web_version || '—' }})</n-descriptions-item>
        <n-descriptions-item label="IMEI">{{ store.status.imei }}</n-descriptions-item>
        <n-descriptions-item label="ICCID">{{ store.status.sim_iccid }}</n-descriptions-item>
        <n-descriptions-item label="IMSI">{{ d.sim_imsi || '—' }}</n-descriptions-item>
        <n-descriptions-item label="本机号码">{{ store.status.msisdn || '—' }}</n-descriptions-item>
        <n-descriptions-item label="MAC">{{ store.status.mac_address }}</n-descriptions-item>
        <n-descriptions-item label="管理域名">{{ store.status.LocalDomain }}</n-descriptions-item>
        <n-descriptions-item label="当前卡槽">{{ SLOT_NAMES[d.simcard_active_slot_temp] || d.simcard_active_slot_temp || '—' }}</n-descriptions-item>
      </n-descriptions>
    </n-card>

    <n-card title="SIM 卡槽">
      <n-space align="center" style="margin-bottom:8px">
        <span>当前活动：{{ SLOT_NAMES[curSlot] || `槽位 ${curSlot}` }}</span>
        <n-tag :type="slotLock === 'unknown' ? 'default' : unlocked ? 'success' : 'warning'" round size="small" :bordered="false">
          {{ slotLock === 'unknown' ? '卡槽锁状态未知' : unlocked ? '实体卡槽已解锁' : '实体卡槽已锁定' }}
        </n-tag>
        <n-button v-if="slotLock === 'locked'" size="small" type="primary" :disabled="busy" @click="unlockModal = true">解锁卡槽</n-button>
      </n-space>
      <n-space align="center">
        <n-button size="small" :type="curSlot === '0' ? 'primary' : 'default'" :disabled="busy || slotLock === 'unknown' || curSlot === '0' || curSlot === '—'" @click="switchSlot(0)">实体卡 (0)</n-button>
      </n-space>
      <p class="tip">当前仅支持切换到实体卡。切换后设备可能重启；原厂提示再次使用板载卡可能需要恢复出厂，返回路径尚未验证。</p>
    </n-card>

    <n-modal v-model:show="unlockModal" preset="card" title="解锁实体卡槽" style="max-width:420px">
      <n-form label-placement="top">
        <n-form-item label="解锁密钥 (card_key)">
          <n-input v-model:value="unlockKey" placeholder="运营商提供的解锁密钥" />
        </n-form-item>
        <p class="tip">请输入设备供应商提供的密钥。此前根据设备信息推导的密钥未通过实机验证。</p>
        <n-space justify="end">
          <n-button :disabled="busy" @click="unlockModal = false">取消</n-button>
          <n-button type="primary" :loading="busy" @click="doUnlock">解锁</n-button>
        </n-space>
      </n-form>
    </n-modal>

    <n-card title="PIN 管理">
      <n-space align="center">
        <n-tag :type="d.pin_status === '0' ? 'success' : d.pin_status === '1' ? 'warning' : 'default'" round size="small" :bordered="false">
          {{ d.pin_status === '0' ? 'PIN 未启用' : d.pin_status === '1' ? 'PIN 已启用' : 'PIN 状态未知' }}
        </n-tag>
        <n-button size="small" :disabled="busy" @click="openPin('enter')">输入 PIN</n-button>
        <n-button size="small" :disabled="busy" @click="openPin('enable')">启用 PIN</n-button>
        <n-button size="small" :disabled="busy" @click="openPin('disable')">停用 PIN</n-button>
        <n-button size="small" :disabled="busy" @click="openPin('change')">修改 PIN</n-button>
        <n-button size="small" type="warning" :disabled="busy" @click="openPin('puk')">PUK 解锁</n-button>
      </n-space>
      <p class="tip">剩余尝试次数：PIN {{ d.pinnumber ?? '—' }} / PUK {{ d.puknumber ?? '—' }}。PIN 连续输错会锁卡，PUK 输错会毁卡。</p>
    </n-card>

        </n-space>
      </n-tab-pane>
      <n-tab-pane name="power" tab="电源">
        <n-space vertical :size="12">
    <n-card title="休眠与省电">
      <n-form label-placement="top" inline>
        <n-grid cols="1 s:2 m:3" responsive="screen" :x-gap="12">
          <n-gi>
            <n-form-item label="空闲休眠">
              <n-select v-model:value="sleep" :options="sleepOpts" style="width:130px" />
            </n-form-item>
          </n-gi>
          <n-gi>
            <n-form-item label="　">
              <n-button :loading="busy" @click="saveSleep">保存休眠</n-button>
            </n-form-item>
          </n-gi>
        </n-grid>
      </n-form>
      <n-space align="center"><span>Wi-Fi 覆盖范围</span><n-select v-model:value="coverage" :options="[{label:'短',value:'short_mode'},{label:'中',value:'medium_mode'},{label:'长',value:'long_mode'}]" style="width:130px" /><n-button :loading="busy" @click="saveCoverage">保存覆盖范围</n-button></n-space>
    </n-card>

        </n-space>
      </n-tab-pane>
      <n-tab-pane name="interface" tab="界面与诊断">
        <n-space vertical :size="12">
    <n-card title="界面语言">
      <n-space align="center" :size="16">
        <span>界面语言</span>
        <n-select v-model:value="lang" :options="[{ label: '简体中文', value: 'zh-cn' }, { label: 'English', value: 'en' }]" style="width:130px" />
        <n-button :loading="busy" @click="saveLang">保存语言</n-button>
      </n-space>
    </n-card>

    <n-card title="诊断信息">
      <n-descriptions :column="2" size="small" label-placement="left" bordered>
        <n-descriptions-item label="日志模式">{{ d.syslog_mode || '—' }}</n-descriptions-item>
        <n-descriptions-item label="调试等级">{{ d.debug_level || '—' }}</n-descriptions-item>
      </n-descriptions>
      <p class="tip">日志开关的写入接口未在原厂源码中确认，仅展示当前状态。</p>
    </n-card>

        </n-space>
      </n-tab-pane>
      <n-tab-pane name="security" tab="安全">
        <n-space vertical :size="12">
    <n-card title="修改管理密码">
      <n-form label-placement="top">
        <n-grid cols="1 s:2 m:3" responsive="screen" :x-gap="12">
          <n-gi><n-form-item label="当前密码"><n-input v-model:value="pw.old" type="password" show-password-on="click" /></n-form-item></n-gi>
          <n-gi><n-form-item label="新密码"><n-input v-model:value="pw.nw" type="password" show-password-on="click" /></n-form-item></n-gi>
          <n-gi><n-form-item label="确认新密码"><n-input v-model:value="pw.again" type="password" show-password-on="click" /></n-form-item></n-gi>
        </n-grid>
        <n-button type="primary" :loading="busy" @click="changePw">修改密码</n-button>
        <p class="tip">修改后需用新密码重新登录本后台与原厂后台。</p>
      </n-form>
    </n-card>

    <n-card title="电源与恢复出厂">
      <n-space>
        <n-button type="warning" :disabled="busy" @click="reboot">重启设备</n-button>
        <n-button type="warning" :disabled="busy" @click="shutdown">关闭设备</n-button>
        <n-button type="error" :disabled="busy" @click="factory">恢复出厂设置</n-button>
      </n-space>
    </n-card>
        </n-space>
      </n-tab-pane>
    </n-tabs>

    <n-modal v-model:show="pinModal" preset="card" :title="{ enter: '输入 PIN', enable: '启用 PIN', disable: '停用 PIN', change: '修改 PIN', puk: 'PUK 解锁' }[pinAction]" style="max-width:420px">
      <n-form label-placement="top">
        <n-form-item v-if="pinAction === 'puk'" label="PUK 码">
          <n-input v-model:value="pin.puk" placeholder="8 位 PUK" />
        </n-form-item>
        <n-form-item v-if="pinAction !== 'puk'" label="当前 PIN">
          <n-input v-model:value="pin.code" type="password" show-password-on="click" placeholder="4-8 位" />
        </n-form-item>
        <n-form-item v-if="pinAction === 'puk' || pinAction === 'change'" label="新 PIN">
          <n-input v-model:value="pin.newpin" type="password" show-password-on="click" />
        </n-form-item>
        <n-form-item v-if="pinAction === 'puk' || pinAction === 'change'" label="确认新 PIN">
          <n-input v-model:value="pin.newpin2" type="password" show-password-on="click" />
        </n-form-item>
        <n-space justify="end">
          <n-button :disabled="busy" @click="pinModal = false">取消</n-button>
          <n-button type="primary" :loading="busy" @click="submitPin">提交</n-button>
        </n-space>
      </n-form>
    </n-modal>
  </n-space>
</template>

<style scoped>
.tip{color:var(--dim);font-size:12px;margin-top:10px}
</style>
