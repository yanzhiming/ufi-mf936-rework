<script setup>
import { computed, h, nextTick, onMounted, onUnmounted, ref, watch } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { NAlert, NBadge, NButton, NCard, NDataTable, NEmpty, NFormItem, NInput, NSelect, NSpace, NTabPane, NTabs, NTag, useDialog, useMessage } from 'naive-ui'
import { capabilities } from '../capabilities'
import { api, MOCK } from '../api'
import { store } from '../store'
import { messaging, decodeMessage, encodeMessage } from '../messaging'
import { atDateToMs, deviceSmsRowsNotInCloud, formatAtDate, mergeLocalConversations, reassembleUdhSmsParts, smsTextParts, validateAtSmsText } from '../chat'
const toast=useMessage(), dialog=useDialog(), route=useRoute(), router=useRouter(), active=ref('sms'), busy=ref(false), sim=ref(''), sms=ref([]), contacts=ref([]), ussdText=ref(''), ussdAction=ref(''), ussdInput=ref(''), stk=ref({}), stkInput=ref('')
const smsOnly = location.port === '8081'
const tabs = [
  { key: 'sms', label: '短信', capability: capabilities.atSms },
  { key: 'ussd', label: 'USSD', capability: capabilities.ussd },
  { key: 'phonebook', label: '电话簿', capability: capabilities.phonebook },
  { key: 'stk', label: 'SIM 工具', capability: capabilities.stk }
]
const availableTabs = computed(() => tabs.filter(item => item.capability))
const requestedFeature = useRoute().query.feature
if (availableTabs.value.some(item => item.key === requestedFeature)) active.value = requestedFeature
const contactName=ref(''), contactNumber=ref(''), contactLocation=ref('1'), contactIndex=ref(null), contactHome=ref(''), contactOffice=ref(''), contactEmail=ref(''), contactGroup=ref('common')
const phone=/^\+?[0-9*#]{1,32}$/
const pbcols=[{title:'姓名',key:'pbm_name',render:r=>decodeMessage(r.pbm_name)},{title:'号码',key:'pbm_number'},{title:'位置',key:'pbm_location'}]
const contactSelection=ref([])

/* ===== 短信聊天视图(AT 引擎 /api/sms/*,见 docs/device.md) =====
 * 数据源:CMGL 全量列表;发送走 CMGS 不落设备存储,故"已发"气泡由本地追加。
 * 引擎未初始化时接口 503+at unavailable → atSmsDown 降级提示。 */
const atSmsDown=ref(false), cloudSmsMode=ref(false), activeConv=ref(''), draft=ref(''), pending=ref([]), localOutbox=ref([]), newAddr=ref('')
const convs=computed(()=>mergeLocalConversations(sms.value, [...pending.value,...localOutbox.value]))
/* mergeLocalConversations 已按可信时间合并设备消息与本地气泡（P3） */
const convMessages=computed(()=>{
  const c=convs.value.find(x=>x.addr===activeConv.value)
  return c?.messages||[]
})
/* 短信是 ss-api 自有能力,不走原厂 L2 能力位,也不依赖 goform 的 SIM 状态 */
const smsReady=computed(()=>capabilities.atSms && !atSmsDown.value)
const available=computed(()=>active.value==='sms' ? smsReady.value : capabilities[active.value]===true && sim.value==='modem_init_complete')
const chatBody=ref(null)
watch([convMessages, activeConv], () => {
  const body = chatBody.value
  const keepAtBottom = !body || body.scrollHeight - body.scrollTop - body.clientHeight < 80
  nextTick(() => { if (body && keepAtBottom) body.scrollTop = body.scrollHeight })
})
let smsPollTimer
let smsPollInFlight = false
onMounted(() => {
  smsPollTimer = setInterval(async () => {
    if (active.value !== 'sms' || document.visibilityState !== 'visible' || busy.value || smsPollInFlight) return
    smsPollInFlight = true
    try { await reloadSms() } catch { /* Keep the last successful list; retry on the next tick. */ }
    finally { smsPollInFlight = false }
  }, 5000)
})
onUnmounted(() => clearInterval(smsPollTimer))
function selectConv(addr){ activeConv.value=addr }
function startConv(){
  const a=newAddr.value.trim()
  if(!phone.test(a)) return toast.error('请输入有效号码')
  newAddr.value=''; selectConv(a)
}
async function smsLogout(){await api.logout();store.loggedIn=false;store.invalidatePoll();await router.replace('/login')}
async function reloadSms(){
  if (MOCK) { sms.value=[{index:1,stat:'REC READ',addr:'10086',text:'这是一条演示短信',date:'26/11/03,10:00:00+32'}]; atSmsDown.value=false; return }
  try {
    const outbox = await api.smsOutbox()
    const asDate = ts => { const d=new Date(Number(ts)||0), pad=n=>String(n).padStart(2,'0'), q=Math.round(-d.getTimezoneOffset()/15), aq=Math.abs(q), zone=(q<0?'-':'+')+pad(aq); return `${String(d.getFullYear()).slice(-2)}/${pad(d.getMonth()+1)}/${pad(d.getDate())},${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}${zone}` }
    const sent = (Array.isArray(outbox.messages)?outbox.messages:[]).map(m=>({addr:m.number,text:m.text,role:'out',localOutbox:true,uploaded:!!m.uploaded,key:'ob'+m.id,ts:Number(m.timestamp),date:asDate(m.timestamp),state:'sent'}))
    if (cloudSmsMode.value) {
      const [j, live] = await Promise.all([
        api.cloudMessages(),
        api.smsList().catch(()=>null)
      ])
      const items = reassembleUdhSmsParts(j?.data?.items, { textKey:'content', numberKey:'number', timeKey:'timestamp', directionKey:'direction' })
      if (!Array.isArray(items)) throw Error('云端未返回短信列表')
      const pad = n => String(n).padStart(2, '0')
      const cloudRows = items.slice().sort((a,b) => Number(a.timestamp)-Number(b.timestamp)).map((m,i) => {
        const d = new Date(Number(m.timestamp) || 0)
        const q = Math.round(-d.getTimezoneOffset()/15), aq = Math.abs(q)
        const zone = (q < 0 ? '-' : '+') + pad(aq)
        const date = `${String(d.getFullYear()).slice(-2)}/${pad(d.getMonth()+1)}/${pad(d.getDate())},${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}${zone}`
        const incoming = m.direction !== 'out'
        return { index:i+1, cloudId:m.id, cloud:true, timestamp:Number(m.timestamp), stat:incoming ? (m.read ? 'REC READ' : 'REC UNREAD') : 'STO SENT', addr:m.number, text:m.content, date }
      })
      const localRows = reassembleUdhSmsParts(live?.messages)
      const deviceRows = deviceSmsRowsNotInCloud(cloudRows, localRows).map((m,i) => ({ ...m, index:1000000+i, deviceLive:true, timestamp:atDateToMs(m.date) }))
      sms.value = [...cloudRows, ...deviceRows]
      localOutbox.value=sent.filter(o=>!sms.value.some(m=>m.stat==='STO SENT'&&m.addr===o.addr&&m.text===o.text&&Math.abs((Number(m.timestamp)||0)-o.ts)<5000))
    } else {
      const j=await api.smsList()
      if(!Array.isArray(j.messages)) throw Error('设备未返回短信列表')
      sms.value=reassembleUdhSmsParts(j.messages)
      localOutbox.value=sent
    }
    atSmsDown.value=false
  } catch(e) {
    if(e.code==='AT_UNAVAILABLE') atSmsDown.value=true
    throw e
  }
}
async function retrySms(){
  if (busy.value) return
  busy.value=true
  try { await reloadSms() } catch(e) { toast.error(e.message || '读取短信失败') }
  finally { busy.value=false }
}
async function doSend(){
  if(!activeConv.value || busy.value) return
  if(MOCK) return toast.info('演示模式不能发送短信')
  try { validateAtSmsText(draft.value) } catch(e) { return toast.error(e.message) }
  const addr=activeConv.value.trim()
  if(!phone.test(addr)) return toast.error('会话号码无效')
  await run(async()=>{
    const text=draft.value
    /* 气泡先入列：发送结果未知（超时/服务不可达）时保留可见并标注，
     * 避免误以为未发出而盲目重发造成重复短信。 */
    const key='p'+Date.now()
    const bubble={addr,text,role:'out',pending:true,key,ts:Date.now(),date:'刚刚',state:'sending'}
    pending.value.push(bubble)
    draft.value=''
    try {
      const result=await api.smsSend(addr,text)
      bubble.state='sent'
      if(result.history_saved===false){bubble.historyError=true;toast.error('短信已发送，但设备没能保存记录；请检查设备存储空间');reloadSms().catch(()=>{});return}
      pending.value=pending.value.filter(item=>item.key!==key)
      toast.success('设备已确认发送')
    } catch(e) {
      bubble.state='unknown'
      toast.error('设备未确认发送结果：短信可能已发出，请勿盲目重发（' + (e.message||'未知错误') + '）')
      return
    }
    reloadSms().catch(()=>{})
  })
}
function deleteMessage(m){
  if(MOCK) return toast.info('演示模式不能删除短信')
  dialog.warning({title:'删除短信',content:'确定从设备存储中删除这条短信？',positiveText:'删除',negativeText:'取消',onPositiveClick:()=>run(async()=>{
    /* 携带号码+正文供服务端身份校验（#17）：索引被复用或已删除时拒绝 */
    const parts=m.concatParts?.length ? m.concatParts : [m]
    for(const part of parts) await api.smsDelete(part.index,part.addr,part.text)
    await reloadSms(); toast.success('已删除')
  })})
}
function deleteConv(){
  if(MOCK) return toast.info('演示模式不能删除短信')
  const addr=activeConv.value
  const items=(convs.value.find(c=>c.addr===addr)?.messages||[]).filter(m=>!m.pending)
  dialog.warning({title:'删除会话',content:`删除与 ${addr} 的全部 ${items.length} 条短信？`,positiveText:'删除',negativeText:'取消',onPositiveClick:()=>run(async()=>{
    try {
      for(const m of items){const parts=m.concatParts?.length ? m.concatParts : [m];for(const part of parts)await api.smsDelete(part.index,part.addr,part.text)}
    } catch(e) {
      await reloadSms().catch(()=>{})
      throw e
    }
    pending.value=pending.value.filter(x=>x.addr!==addr)
    activeConv.value=''; await reloadSms(); toast.success('会话已删除')
  })})
}

async function run(fn){
  if(busy.value)return
  if(!available.value){toast.warning(active.value==='sms'?'短信模块不可用（AT 口初始化失败）':'该功能未启用或 SIM 卡不可用');return}
  busy.value=true
  try{
    /* 非 AT 路径沿用原守卫:操作前复核 SIM 状态,防止状态变化后误写 */
    if(active.value!=='sms'){ sim.value=String((await api.status('modem_main_state')).modem_main_state||''); if(!available.value)throw Error('SIM 状态已变化，操作已取消') }
    await fn()
  }catch(e){toast.error(e.message || '设备请求失败')}finally{busy.value=false}
}
async function refresh(){
if(active.value==='sms'&&atSmsDown.value){await retrySms();return}
await run(async()=>{
  if(active.value==='sms') await reloadSms()
  else if(active.value==='phonebook') {const j=await messaging.contacts();if(!Array.isArray(j.pbm_data))throw Error('设备未返回联系人列表');contacts.value=j.pbm_data}
  else if(active.value==='stk') stk.value=await messaging.stkRead()
})}
async function selectTab(v){if(busy.value || !availableTabs.value.some(item => item.key === v))return;active.value=v;contacts.value=[];ussdText.value='';stk.value={};if(v==='sms'&&capabilities.atSms){await retrySms()}else if(capabilities[v]) await checkSim()}
async function checkSim(){if(!capabilities[active.value])return;try{sim.value=(await api.status('modem_main_state')).modem_main_state||'';if(available.value)await refresh()}catch(e){sim.value='';toast.error('无法确认 SIM 状态')}}
async function initializeSms(){
  try { const state = await api.cloudBinding(); cloudSmsMode.value = !!state.bound }
  catch { cloudSmsMode.value = false }
  refresh().catch(()=>{})
}
if (active.value==='sms' && capabilities.atSms) { initializeSms() } else { checkSim().catch(()=>{}) }
async function ussd(operator){await run(async()=>{const input=ussdInput.value.trim();if(operator!=='ussd_cancel' && !input)throw Error('请输入 USSD 内容');const j=await messaging.ussd(operator,input);if(operator==='ussd_cancel'){ussdText.value='';ussdAction.value='';return}ussdText.value=decodeMessage(j.ussd_data);ussdAction.value=String(j.ussd_action??'');ussdInput.value=''})}
async function saveContact(){await run(async()=>{if(!contactName.value.trim() || !phone.test(contactNumber.value.trim()))throw Error('请填写联系人姓名及有效号码');await messaging.contactSave({name:contactName.value.trim(),number:contactNumber.value.trim(),location:contactLocation.value,index:contactIndex.value??-1,home:contactHome.value,office:contactOffice.value,email:contactEmail.value,group:contactGroup.value});contactName.value='';contactNumber.value='';contactHome.value='';contactOffice.value='';contactEmail.value='';contactGroup.value='common';contactIndex.value=null;const j=await messaging.contacts();contacts.value=Array.isArray(j.pbm_data)?j.pbm_data:[];toast.success('联系人已保存并刷新')})}
function deleteContacts(){if(!contactSelection.value.length)return;dialog.warning({title:'删除联系人',content:'确认删除所选联系人？',positiveText:'删除',negativeText:'取消',onPositiveClick:()=>run(async()=>{await messaging.contactDelete(contactSelection.value);contactSelection.value=[];const j=await messaging.contacts();contacts.value=Array.isArray(j.pbm_data)?j.pbm_data:[]})})}
function editContact(row){contactName.value=decodeMessage(row.pbm_name);contactNumber.value=row.pbm_number||'';contactLocation.value=String(row.pbm_location);contactIndex.value=row.pbm_id;contactHome.value=row.pbm_anr||'';contactOffice.value=row.pbm_anr1||'';contactEmail.value=decodeMessage(row.pbm_email);contactGroup.value=row.pbm_group||'common'}
const stkParts=computed(()=>String(stk.value.stk||'').split(/:(.*)/s))
const stkMenu=computed(()=>{const text=stkParts.value[0]==='ZSTI'?stkParts.value[1]:String(stk.value.stk_menu||'').split(/:(.*)/s)[1]||'';return text.split(';').filter(Boolean).slice(1).map(x=>{const at=x.indexOf(',');const raw=x.slice(at+1);return {id:x.slice(0,at),label:raw.startsWith('80')?decodeMessage(raw.slice(2)):raw.replace(/[a-f\d]{2}/gi,c=>String.fromCharCode(parseInt(c,16)))}}).filter(x=>x.id)})
async function stkAction(operator,item='',content='',type=''){await run(async()=>{await messaging.stkAction(operator,item,content,type);stk.value=await messaging.stkRead()})}
async function stkSubmit(){
  const parts=(stkParts.value[1]||'').split(',')
  const type=parts[1], max=Number(parts[2]), min=Number(parts[3]), input=stkInput.value
  if(!['0','2','3'].includes(type) || !Number.isFinite(max) || !Number.isFinite(min)) return toast.error('无法确认 SIM 菜单输入要求')
  const effectiveMax=type==='3' && Array.from(input).some(c=>c.charCodeAt(0)>255) ? Math.floor(max/2) : max
  if(input.length<min || input.length>effectiveMax) return toast.error('输入长度不符合 SIM 菜单要求')
  if(type==='2'&&!/^[0-9#*+]+$/.test(input)) return toast.error('请输入数字或 # * +')
  if(type==='0'&&Array.from(input).some(c=>c.charCodeAt(0)>255)) return toast.error('SIM 要求单字节字符')
  let encoded
  try { encoded=type==='3'?encodeMessage(input):type==='0'?Array.from(input,c=>c.charCodeAt(0).toString(16).padStart(2,'0').toUpperCase()).join(''):input }
  catch(e) { return toast.error(e.message) }
  await stkAction('stk_get_input','',encoded,type);stkInput.value=''
}
</script>
<template>
<component :is="smsOnly ? 'div' : NSpace" :vertical="!smsOnly" :size="smsOnly ? undefined : 12" :class="{ 'sms-only-page': smsOnly }">
<header v-if="smsOnly" class="sms-only-topbar"><strong>短信管理</strong><n-button size="small" quaternary :disabled="busy" @click="smsLogout">退出</n-button></header>
<component :is="smsOnly ? 'div' : NCard" :title="smsOnly ? undefined : '短信'" :class="{ 'sms-only-content': smsOnly }"><n-tabs v-if="!smsOnly" :value="active" type="line" @update:value="selectTab">
<n-tab-pane v-for="item in availableTabs" :key="item.key" :name="item.key" :tab="item.label" :disabled="busy" />
</n-tabs>
<n-alert v-if="!smsOnly && active==='sms' && atSmsDown" type="warning">短信模块暂不可用，系统会自动重试。</n-alert>

<template v-if="active==='sms' && smsReady">
  <n-alert v-if="!smsOnly && cloudSmsMode" type="info" :bordered="false">云端模式：显示云端同步短信和设备本地待同步的已发送记录；发送成功后由 agent 自动补传。</n-alert>
  <n-alert v-else-if="!smsOnly" type="info" :bordered="false">本地模式：显示 SIM 收件短信和设备保存的已发送记录。</n-alert>
  <n-alert v-if="MOCK" type="info" :bordered="false">演示短信仅用于展示，发送和删除操作不可用。</n-alert>
  <div :class="['chat-wrap', { 'chat-selected': smsOnly && !!activeConv }]">
    <div class="conv-list">
      <div class="conv-new"><n-input v-model:value="newAddr" size="small" placeholder="新会话号码" @keydown.enter="startConv" /><n-button size="small" @click="startConv">开始</n-button></div>
      <div class="conv-items">
        <div v-for="c in convs" :key="c.addr" :class="['conv', c.addr===activeConv ? 'conv-on' : '']" @click="selectConv(c.addr)">
          <div class="conv-top"><span class="conv-name">{{ c.addr }}</span><n-badge v-if="c.unread" :value="c.unread" :max="99" /></div>
          <div class="conv-preview">{{ c.lastText || '（空）' }}</div>
        </div>
        <n-empty v-if="!convs.length" description="暂无短信" size="small" style="margin:24px 0" />
      </div>
    </div>
    <div class="chat-pane">
      <template v-if="activeConv">
        <div class="chat-head">
          <n-button v-if="smsOnly" class="sms-mobile-back" size="small" quaternary @click="activeConv=''">会话</n-button>
          <b>{{ activeConv }}</b>
          <n-space :size="6">
            <n-button v-if="!cloudSmsMode" size="tiny" type="error" secondary :disabled="busy || MOCK" @click="deleteConv">删除会话</n-button>
          </n-space>
        </div>
        <div ref="chatBody" class="chat-body">
          <div v-for="m in convMessages" :key="m.pending || m.localOutbox ? m.key : (m.cloudId || m.index)" :class="['bubble-row', m.role==='in' ? 'row-in' : 'row-out']">
            <div :class="['bubble', m.role]">
              <div class="bubble-text"><template v-for="(part, partIndex) in smsTextParts(m.text)" :key="partIndex"><a v-if="part.type==='link'" :href="part.url" target="_blank" rel="noopener noreferrer">{{ part.text }}</a><strong v-else-if="part.type==='code'" class="sms-code">{{ part.text }}</strong><span v-else>{{ part.text }}</span></template></div>
              <div class="bubble-meta">{{ formatAtDate(m.date) }}<n-button v-if="!cloudSmsMode && !m.pending && !m.localOutbox" text size="tiny" type="error" :disabled="busy || MOCK" @click="deleteMessage(m)">删除</n-button><span v-else-if="m.pending || m.localOutbox" :class="['bubble-pending', m.state==='unknown' ? 'bubble-unknown' : '']">{{ m.historyError ? '已发送 · 历史未保存' : m.state==='sent' ? (m.localOutbox ? (m.uploaded ? '已发送 · 云端已确认' : '已发送 · 待云端同步') : '已发送') : m.state==='unknown' ? '结果未知' : '发送中…' }}</span></div>
            </div>
          </div>
          <n-empty v-if="!convMessages.length" description="没有消息，发送第一条吧" size="small" style="margin:32px auto" />
        </div>
        <div class="chat-input">
          <n-input v-model:value="draft" type="textarea" :autosize="{minRows:1,maxRows:3}" placeholder="输入短信，单条最多 70 字（UCS2）" @keydown.enter.exact.prevent="doSend" />
          <n-button type="primary" :disabled="MOCK" :loading="busy" @click="doSend">发送</n-button>
        </div>
        <p v-if="!smsOnly" class="tip">发送记录会保存在设备本地队列，云端绑定时自动同步；SIM 收件记录仍按设备存储管理。</p>
      </template>
      <n-empty v-else description="选择左侧会话，或输入号码开始新会话" style="margin:auto" />
    </div>
  </div>
</template>

<template v-if="available && active==='ussd'"><n-space vertical><p>{{ ussdText || '请输入运营商服务代码。' }}</p><n-input v-model:value="ussdInput" placeholder="例如 *100#" /><n-space><n-button :disabled="busy" @click="ussd('ussd_send')">发送</n-button><n-button :disabled="busy||!ussdAction||ussdAction==='0'" @click="ussd('ussd_reply')">回复</n-button><n-button :disabled="busy" @click="ussd('ussd_cancel')">取消会话</n-button></n-space></n-space></template>
<template v-if="available && active==='phonebook'"><n-space vertical><n-form-item label="姓名"><n-input v-model:value="contactName" /></n-form-item><n-form-item label="手机号码"><n-input v-model:value="contactNumber" /></n-form-item><n-form-item v-if="contactLocation==='1'" label="家庭号码"><n-input v-model:value="contactHome" /></n-form-item><n-form-item v-if="contactLocation==='1'" label="办公号码"><n-input v-model:value="contactOffice" /></n-form-item><n-form-item v-if="contactLocation==='1'" label="邮箱"><n-input v-model:value="contactEmail" /></n-form-item><n-select :disabled="contactIndex!==null" v-model:value="contactLocation" :options="[{label:'设备',value:'1'},{label:'SIM',value:'0'}]" /><n-space><n-button :loading="busy" @click="saveContact">{{ contactIndex===null?'新增':'保存修改' }}</n-button><n-button @click="refresh">刷新</n-button><n-button :disabled="!contactSelection.length||busy" @click="deleteContacts">删除</n-button></n-space><n-data-table :columns="[{type:'selection'},...pbcols,{title:'操作',key:'action',render:r=>h(NButton,{size:'small',onClick:()=>editContact(r)}, {default:()=> '编辑'})}]" :data="contacts" :row-key="r=>r.pbm_id" :checked-row-keys="contactSelection" @update:checked-row-keys="v=>contactSelection=v" /></n-space></template>
<template v-if="available && active==='stk'"><n-space vertical><n-tag>SIM 状态 {{ stk.stk_write_flag || '—' }}</n-tag><p>{{ stkParts[0] }} {{ stkParts[1] }}</p><n-button v-for="item in stkMenu" :key="item.id" @click="stkAction(stkParts[0]==='ZSTI'?'stk_menu_item':'stk_menu',item.id)">{{ item.label }}</n-button><template v-if="stkParts[0]==='ZGINP'"><n-input v-model:value="stkInput" /><n-button @click="stkSubmit">提交</n-button></template><n-space><n-button @click="stkAction('stk_text')">确认</n-button><n-button @click="stkAction('stk_back')">返回</n-button><n-button @click="stkAction('stk_exit')">退出</n-button><n-button @click="refresh">刷新</n-button></n-space></n-space></template>
</component>
<footer v-if="smsOnly" class="sms-only-note">
  {{ atSmsDown ? '短信模块暂不可用，系统会自动重试。' : cloudSmsMode ? '云端模式 · 每 5 秒自动更新。' : '本地模式 · 每 5 秒自动更新。' }}
</footer>
</component>
</template>
<style scoped>
.chat-wrap{display:flex;gap:0;border:1px solid rgba(128,128,128,.25);border-radius:6px;height:440px;overflow:hidden}
.conv-list{width:240px;flex-shrink:0;display:flex;flex-direction:column;border-right:1px solid rgba(128,128,128,.25)}
.conv-new{display:flex;gap:6px;padding:8px;border-bottom:1px solid rgba(128,128,128,.25)}
.conv-items{flex:1;overflow-y:auto}
.conv{padding:8px 10px;cursor:pointer;border-bottom:1px solid rgba(128,128,128,.12)}
.conv:hover{background:rgba(24,160,88,.06)}
.conv-on,.conv-on:hover{background:rgba(24,160,88,.14)}
.conv-top{display:flex;justify-content:space-between;align-items:center;gap:6px}
.conv-name{font-weight:600;font-size:13px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.conv-preview{color:#888;font-size:12px;margin-top:2px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.chat-pane{flex:1;display:flex;flex-direction:column;min-width:0}
.chat-head{display:flex;justify-content:space-between;align-items:center;padding:8px 12px;border-bottom:1px solid rgba(128,128,128,.25)}
.chat-body{flex:1;overflow-y:auto;padding:12px;background:rgba(128,128,128,.04)}
.bubble-row{display:flex;margin-bottom:10px}
.row-in{justify-content:flex-start}
.row-out{justify-content:flex-end}
.bubble{max-width:78%;padding:7px 10px;border-radius:10px;background:#ffffff;border:1px solid rgba(128,128,128,.25)}
.row-out .bubble{background:rgba(24,160,88,.13);border-color:rgba(24,160,88,.27)}
.bubble-text{white-space:pre-wrap;word-break:break-word;font-size:13px}
.bubble-text a{color:#087568;text-decoration:underline;overflow-wrap:anywhere}
.sms-code{padding:1px 4px;border-radius:4px;background:rgba(24,160,88,.14);color:#087568;font-weight:700;letter-spacing:.08em}
.bubble-meta{font-size:11px;color:#888;margin-top:3px;display:flex;gap:8px;justify-content:flex-end}
.bubble-del{cursor:pointer;color:#d03050}
.bubble-pending{color:#f0a020}
.bubble-unknown{color:#d03050;font-weight:600}
.chat-input{display:flex;gap:8px;padding:8px 12px;border-top:1px solid rgba(128,128,128,.25);align-items:flex-end}
.tip{color:#888;font-size:12px;margin:4px 12px 8px}
@media(max-width:600px){.chat-wrap{height:auto;min-height:440px;flex-direction:column}.conv-list{width:100%;max-height:180px;border-right:0;border-bottom:1px solid rgba(128,128,128,.25)}.chat-pane{min-height:300px}.chat-body{min-height:140px}}
.sms-mobile-back{display:none}
.sms-only-page{position:fixed;inset:0;width:100%;height:100vh;height:100dvh;max-height:100vh;max-height:100dvh;overflow:hidden;padding:env(safe-area-inset-top) 0 env(safe-area-inset-bottom);box-sizing:border-box;display:flex;flex-direction:column;background:#f3f6f5}
.sms-only-topbar{height:52px;flex:none;display:flex;align-items:center;justify-content:flex-end;gap:8px;padding:0 12px;color:#173d37;background:#fff;border-bottom:1px solid #e7eeeb}
.sms-only-topbar strong{margin-right:auto;font-size:17px}
.sms-only-content{flex:1;min-height:0;overflow:hidden;display:flex;flex-direction:column;padding:0 10px}
.sms-only-content .chat-wrap{height:auto;min-height:0;flex:1;border:0;border-radius:0}
.sms-only-content .conv-list{min-height:0}
.sms-only-content .conv-items,.sms-only-content .chat-body{min-height:0;overscroll-behavior:contain}
.sms-only-note{flex:none;min-height:28px;display:flex;align-items:center;padding:4px 14px;font-size:11px;line-height:1.35;color:#73827f;background:#f3f6f5;border-top:1px solid #e2eae7}
@media(max-width:600px){.sms-only-content{padding:0 6px}.sms-only-content .chat-wrap{height:auto;min-height:0;flex:1;flex-direction:column}.sms-only-content .conv-list{width:100%;max-height:none;flex:1;min-height:0;border-right:0;border-bottom:0}.sms-only-content .conv-items{overflow-y:auto}.sms-only-content .chat-pane{display:none;min-height:0;flex:1}.sms-only-content .chat-wrap.chat-selected .conv-list{display:none}.sms-only-content .chat-wrap.chat-selected .chat-pane{display:flex}.sms-only-content .chat-body{min-height:0;overflow-y:auto}.sms-mobile-back{display:inline-flex}}
</style>
