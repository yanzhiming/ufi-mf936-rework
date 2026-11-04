<script setup>
import { computed, h, nextTick, onMounted, onUnmounted, ref, watch } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { NAlert, NBadge, NButton, NCard, NCheckbox, NDataTable, NEmpty, NFormItem, NIcon, NInput, NSelect, NSpace, NTag, useDialog, useMessage } from 'naive-ui'
import { ArrowBackOutline, ChatbubbleEllipsesOutline, CloseOutline, CopyOutline, CreateOutline, DownloadOutline, FilterOutline, LogOutOutline, NotificationsOffOutline, NotificationsOutline, PaperPlaneOutline, PersonCircleOutline, SearchOutline, TrashOutline } from '@vicons/ionicons5'
import { capabilities } from '../capabilities'
import { api, MOCK } from '../api'
import { store } from '../store'
import { messaging, decodeMessage, encodeMessage } from '../messaging'
import { atDateToMs, deviceSmsRowsNotInCloud, formatAtDate, mergeLocalConversations, reassembleUdhSmsParts, smsTextParts, validateAtSmsText } from '../chat'
const toast=useMessage(), dialog=useDialog(), route=useRoute(), router=useRouter(), active=ref('sms'), busy=ref(false), sim=ref(''), sms=ref([]), contacts=ref([]), ussdText=ref(''), ussdAction=ref(''), ussdInput=ref(''), stk=ref({}), stkInput=ref('')
const smsOnly = location.port === '8081'
const fullBleed = computed(() => smsOnly || active.value === 'sms')
const smsNotifications = ref(false)
try { smsNotifications.value = localStorage.getItem('ufi_sms_notifications') === '1' } catch {}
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
const atSmsDown=ref(false), cloudSmsMode=ref(false), activeConv=ref(''), draft=ref(''), pending=ref([]), localOutbox=ref([]), recentlyDeletedCloud=new Set(), newMessageMode=ref(false), composeNumber=ref(''), selectedMessageKeys=ref([]), conversationQuery=ref(''), selectingConvs=ref(false), selectedConversationAddrs=ref([]), selectingMessages=ref(false)
const convs=computed(()=>mergeLocalConversations(sms.value, [...pending.value,...localOutbox.value]))
const visibleConvs=computed(()=>{
  const query=conversationQuery.value.trim().toLocaleLowerCase()
  return convs.value.filter(c => {
    const rows = c.messages || []
    const queryMatch = !query || `${c.addr} ${rows.map(m=>m.text).join(' ')}`.toLocaleLowerCase().includes(query)
    return queryMatch
  })
})
/* mergeLocalConversations 已按可信时间合并设备消息与本地气泡（P3） */
const convMessages=computed(()=>{
  const c=convs.value.find(x=>x.addr===activeConv.value)
  const query=conversationQuery.value.trim().toLocaleLowerCase()
  return (c?.messages||[]).filter(m => {
    const textMatch=!query || `${m.addr||''} ${m.text||''}`.toLocaleLowerCase().includes(query)
    return textMatch
  })
})
/* 短信是 ss-api 自有能力,不走原厂 L2 能力位,也不依赖 goform 的 SIM 状态 */
const smsReady=computed(()=>capabilities.atSms && !atSmsDown.value)
const available=computed(()=>active.value==='sms' ? smsReady.value : capabilities[active.value]===true && sim.value==='modem_init_complete')
const chatBody=ref(null)
let smsBaselineReady = false
const seenIncomingSms = new Set()
function incomingSmsKey(message) {
  const timestamp = Number(message.timestamp) || atDateToMs(message.date) || 0
  return `${message.addr || ''}\u0000${message.text || ''}\u0000${timestamp ? Math.floor(timestamp / 30000) : message.date || ''}`
}
function observeIncomingSms(rows) {
  const incoming = (Array.isArray(rows) ? rows : []).filter(message => /^REC/.test(String(message.stat || '')))
  const fresh = []
  for (const message of incoming) {
    const key = incomingSmsKey(message)
    if (!seenIncomingSms.has(key) && smsBaselineReady) fresh.push(message)
    seenIncomingSms.add(key)
  }
  while (seenIncomingSms.size > 800) seenIncomingSms.delete(seenIncomingSms.values().next().value)
  if (!smsBaselineReady) { smsBaselineReady = true; return }
  if (!smsNotifications.value) return
  for (const message of fresh) {
    const sender = String(message.addr || '未知号码')
    const text = String(message.text || '（空短信）').slice(0, 180)
    if (document.visibilityState === 'visible') {
      toast.info(`来自 ${sender}：${text}`, { duration: 8000 })
    } else if (window.isSecureContext && 'Notification' in window && Notification.permission === 'granted') {
      try {
        const notice = new Notification(`新短信 · ${sender}`, { body: text, tag: `ufi-sms-${incomingSmsKey(message)}` })
        notice.onclick = () => { window.focus(); active.value = 'sms'; selectConv(sender) }
      } catch { /* The next visible poll still refreshes the conversation list. */ }
    }
  }
}
async function toggleSmsNotifications() {
  if (smsNotifications.value) {
    smsNotifications.value = false
    try { localStorage.setItem('ufi_sms_notifications', '0') } catch {}
    toast.info('短信提醒已关闭')
    return
  }
  if (window.isSecureContext && 'Notification' in window) {
    if (Notification.permission === 'denied') {
      smsNotifications.value = true
      try { localStorage.setItem('ufi_sms_notifications', '1') } catch {}
      toast.warning('浏览器已禁止系统通知；页面打开时仍会显示短信提醒')
      return
    }
    if (Notification.permission !== 'granted') {
      try {
        const permission = await Notification.requestPermission()
        if (permission !== 'granted') toast.info('系统通知未授权；页面打开时仍会显示短信提醒')
      } catch { toast.info('系统通知不可用；页面打开时仍会显示短信提醒') }
    }
  }
  smsNotifications.value = true
  try { localStorage.setItem('ufi_sms_notifications', '1') } catch {}
  if (!window.isSecureContext || !('Notification' in window)) {
    toast.info('页面提醒已开启；系统通知需要通过 HTTPS 访问')
  } else {
    toast.success(Notification.permission === 'granted' ? '短信系统通知已开启' : '页面短信提醒已开启')
  }
}
watch([convMessages, activeConv], () => {
  const body = chatBody.value
  const keepAtBottom = !body || body.scrollHeight - body.scrollTop - body.clientHeight < 80
  nextTick(() => { if (body && keepAtBottom) body.scrollTop = body.scrollHeight })
})
let smsPollTimer
let smsPollInFlight = false
let chatTouchStart = null
function startChatSwipe(event) {
  if (!activeConv.value || event.touches?.length !== 1) return
  const touch = event.touches[0]
  chatTouchStart = { x: touch.clientX, y: touch.clientY }
}
function finishChatSwipe(event) {
  if (!chatTouchStart || !event.changedTouches?.length) return
  const touch = event.changedTouches[0]
  const dx = touch.clientX - chatTouchStart.x
  const dy = touch.clientY - chatTouchStart.y
  if (chatTouchStart.x >= 36 && chatTouchStart.x <= 72 && dx > 90 && Math.abs(dy) < 60) closeConversation()
  chatTouchStart = null
}
function cancelChatSwipe() { chatTouchStart = null }
onMounted(() => {
  smsPollTimer = setInterval(async () => {
    const canNotifyInBackground = smsNotifications.value && window.isSecureContext && 'Notification' in window && Notification.permission === 'granted'
    if (active.value !== 'sms' || (document.visibilityState !== 'visible' && !canNotifyInBackground) || busy.value || smsPollInFlight) return
    smsPollInFlight = true
    try { await reloadSms() } catch { /* Keep the last successful list; retry on the next tick. */ }
    finally { smsPollInFlight = false }
  }, 5000)
})
onUnmounted(() => clearInterval(smsPollTimer))
function smsBasePath(){return smsOnly?'/sms':'/messaging'}
watch(()=>route.params.number, value=>{
  selectedMessageKeys.value=[];selectingMessages.value=false
  if(value==='new'){activeConv.value='';newMessageMode.value=true}
  else {activeConv.value=value?String(value):'';newMessageMode.value=false;composeNumber.value=''}
},{immediate:true})
function selectConv(addr){ activeConv.value=addr; newMessageMode.value=false; selectedMessageKeys.value=[]; selectingMessages.value=false; router.push(`${smsBasePath()}/${encodeURIComponent(addr)}`) }
function closeConversation(){activeConv.value='';newMessageMode.value=false;selectedMessageKeys.value=[];selectingMessages.value=false;composeNumber.value='';router.push(smsBasePath())}
async function openNewConversation(){
  activeConv.value=''; composeNumber.value=''; draft.value=''; newMessageMode.value=true; selectedMessageKeys.value=[]; selectingMessages.value=false
  router.push(`${smsBasePath()}/new`)
  await nextTick()
  document.querySelector('.chat-recipient input')?.focus()
}
function messageSelectionKey(m){return m.cloudId ? `cloud:${m.cloudId}` : m.key ? `local:${m.key}` : `device:${activeConv.value}:${m.index}:${m.date||''}`}
function toggleMessageSelection(m,checked){const key=messageSelectionKey(m);selectedMessageKeys.value=checked?[...new Set([...selectedMessageKeys.value,key])]:selectedMessageKeys.value.filter(x=>x!==key)}
function canSelectMessage(m){return !m.pending&&!m.localOutbox}
function toggleMessageRow(m){if(selectingMessages.value&&canSelectMessage(m))toggleMessageSelection(m,!selectedMessageKeys.value.includes(messageSelectionKey(m)))}
function messageRowKeydown(event,m){if(event.key===' '||event.key==='Enter'){event.preventDefault();toggleMessageRow(m)}}
const selectedVisibleMessages=computed(()=>convMessages.value.filter(m=>selectedMessageKeys.value.includes(messageSelectionKey(m))&&!m.pending&&!m.localOutbox))
function selectAllMessages(checked){selectedMessageKeys.value=checked?convMessages.value.filter(m=>!m.pending&&!m.localOutbox).map(messageSelectionKey):[]}
function toggleConversationSelection(addr,checked){selectedConversationAddrs.value=checked?[...new Set([...selectedConversationAddrs.value,addr])]:selectedConversationAddrs.value.filter(item=>item!==addr)}
const selectedVisibleConvs=computed(()=>visibleConvs.value.filter(c=>selectedConversationAddrs.value.includes(c.addr)))
function selectAllConversations(checked){selectedConversationAddrs.value=checked?visibleConvs.value.map(c=>c.addr):[]}
function enterConversationSelection(){selectingConvs.value=true;selectedConversationAddrs.value=[]}
function cancelConversationSelection(){selectingConvs.value=false;selectedConversationAddrs.value=[]}
function enterMessageSelection(){selectingMessages.value=true;selectedMessageKeys.value=[]}
function cancelMessageSelection(){selectingMessages.value=false;selectedMessageKeys.value=[]}
function bulkDeleteConversations(){
  const addresses=selectedVisibleConvs.value.map(c=>c.addr)
  if(!addresses.length)return
  const rows=selectedVisibleConvs.value.flatMap(c=>(c.messages||[]).filter(m=>!m.pending&&!m.localOutbox))
  if(MOCK)return toast.info('演示模式不能删除短信')
  dialog.warning({title:'删除所选会话',content:`确定删除 ${addresses.length} 个会话中的 ${rows.length} 条短信？`,positiveText:'删除',negativeText:'取消',onPositiveClick:()=>run(async()=>{
    for(const row of rows)await deleteSmsItem(row)
    selectedConversationAddrs.value=[];selectingConvs.value=false
    await reloadSms();toast.success(`已提交删除 ${addresses.length} 个会话`)
  })})
}
function bulkDeleteSelected(){
  const rows=selectedVisibleMessages.value.slice()
  if(!rows.length)return
  dialog.warning({title:'删除所选短信',content:`确定删除所选 ${rows.length} 条短信？`,positiveText:'删除',negativeText:'取消',onPositiveClick:()=>run(async()=>{for(const row of rows)await deleteSmsItem(row);selectedMessageKeys.value=[];selectingMessages.value=false;await reloadSms();toast.success('所选短信删除已提交')})})
}
function conversationTime(conversation){
  const last=conversation.messages?.[conversation.messages.length-1]
  const timestamp=Number(last?.ts)||atDateToMs(last?.date)
  if(!timestamp) return ''
  const date=new Date(timestamp), now=new Date()
  return date.toDateString()===now.toDateString()
    ? date.toLocaleTimeString([], {hour:'2-digit',minute:'2-digit'})
    : `${String(date.getMonth()+1).padStart(2,'0')}/${String(date.getDate()).padStart(2,'0')}`
}
function conversationAvatarKind(addr){
  const normalized=String(addr||'').trim().replace(/[\s()-]/g,'')
  const national=normalized.startsWith('+86')?normalized.slice(3):normalized
  if(/^1[3-9]\d{9}$/.test(national))return 'phone'
  return normalized.replace(/\D/g,'').length>11?'service':'default'
}
async function copySmsCode(code){
  try{
    if(navigator.clipboard?.writeText) await navigator.clipboard.writeText(String(code))
    else {
      const input=document.createElement('textarea');input.value=String(code);input.setAttribute('readonly','');input.style.position='fixed';input.style.opacity='0';document.body.appendChild(input);input.select()
      const copied=document.execCommand('copy');input.remove();if(!copied)throw Error('clipboard unavailable')
    }
    toast.success('验证码已复制')
  }catch{toast.error('复制失败，请长按选择验证码')}
}
async function smsLogout(){await api.logout();store.loggedIn=false;store.invalidatePoll();await router.replace('/login')}
function linkCloudRowsToDevice(cloudRows,deviceRows){
  const candidates=[]
  for(const cloud of cloudRows) for(const device of deviceRows){
    if(cloud.addr!==device.addr||cloud.text!==device.text)continue
    const dt=atDateToMs(device.date),ct=Number(cloud.timestamp)
    if(dt!=null&&Number.isFinite(ct))candidates.push({cloud,device,delta:dt-ct})
  }
  let offset=0
  if(candidates.length){const buckets=new Map();for(const c of candidates){const b=Math.round(c.delta/60000)*60000;buckets.set(b,(buckets.get(b)||0)+1)}const best=[...buckets.entries()].sort((a,b)=>b[1]-a[1])[0];if(best[1]>=2&&best[1]/candidates.length>=0.6)offset=best[0]}
  const used=new Set()
  for(const cloud of cloudRows){let best=null,nearest=Infinity;for(const device of deviceRows){if(used.has(device))continue;if(cloud.addr!==device.addr||cloud.text!==device.text)continue;const dt=atDateToMs(device.date),ct=Number(cloud.timestamp),delta=dt==null||!Number.isFinite(ct)?0:Math.abs(dt-offset-ct);if(delta<nearest){nearest=delta;best=device}}if(best&&(atDateToMs(best.date)==null||nearest<=120000)){used.add(best);cloud.deviceParts=best.concatParts?.length?best.concatParts:[best]}}
}
async function reloadSms(){
  if (MOCK) { sms.value=[{index:1,stat:'REC READ',addr:'10086',text:'这是一条演示短信',date:'26/11/03,10:00:00+32'}]; atSmsDown.value=false; return }
  try {
    const outbox = await api.smsOutbox()
    const asDate = ts => { const d=new Date(Number(ts)||0), pad=n=>String(n).padStart(2,'0'), q=Math.round(-d.getTimezoneOffset()/15), aq=Math.abs(q), zone=(q<0?'-':'+')+pad(aq); return `${String(d.getFullYear()).slice(-2)}/${pad(d.getMonth()+1)}/${pad(d.getDate())},${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}${zone}` }
    const sent = (Array.isArray(outbox.messages)?outbox.messages:[]).map(m=>({addr:m.number,text:m.text,role:'out',localOutbox:true,uploaded:!!m.uploaded,key:'ob'+m.id,ts:Number(m.timestamp),date:asDate(m.timestamp),state:'sent'}))
    if (cloudSmsMode.value) {
      const livePromise = api.smsList().catch(()=>null).then(live => {
        if (Array.isArray(live?.messages)) observeIncomingSms(reassembleUdhSmsParts(live.messages))
        return live
      })
      const [j, live] = await Promise.all([api.cloudMessages(), livePromise])
      const rawItems = j?.data?.items
      if (!Array.isArray(rawItems)) throw Error('云端未返回短信列表')
      const serverCloudIds = new Set(rawItems.map(m=>String(m.id||'')).filter(Boolean))
      for (const id of recentlyDeletedCloud) if (!serverCloudIds.has(id)) recentlyDeletedCloud.delete(id)
      const visibleRawItems = rawItems.filter(m=>!recentlyDeletedCloud.has(String(m.id||'')))
      const items = reassembleUdhSmsParts(visibleRawItems, { textKey:'content', numberKey:'number', timeKey:'timestamp', directionKey:'direction' })
      const pad = n => String(n).padStart(2, '0')
      const cloudRows = items.slice().sort((a,b) => Number(a.timestamp)-Number(b.timestamp)).map((m,i) => {
        const d = new Date(Number(m.timestamp) || 0)
        const q = Math.round(-d.getTimezoneOffset()/15), aq = Math.abs(q)
        const zone = (q < 0 ? '-' : '+') + pad(aq)
        const date = `${String(d.getFullYear()).slice(-2)}/${pad(d.getMonth()+1)}/${pad(d.getDate())},${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}${zone}`
        const incoming = m.direction !== 'out'
        return { index:i+1, cloudId:m.id, concatParts:m.concatParts, cloud:true, timestamp:Number(m.timestamp), stat:incoming ? (m.read ? 'REC READ' : 'REC UNREAD') : 'STO SENT', addr:m.number, text:m.content, date }
      })
      const localRows = reassembleUdhSmsParts(live?.messages)
      linkCloudRowsToDevice(cloudRows,localRows)
      const deviceRows = deviceSmsRowsNotInCloud(cloudRows, localRows).map(m => ({ ...m, deviceLive:true, timestamp:atDateToMs(m.date) }))
      sms.value = [...cloudRows, ...deviceRows]
      if (!Array.isArray(live?.messages)) observeIncomingSms(cloudRows)
      localOutbox.value=sent.filter(o=>!sms.value.some(m=>m.stat==='STO SENT'&&m.addr===o.addr&&m.text===o.text&&Math.abs((Number(m.timestamp)||0)-o.ts)<5000))
    } else {
      const j=await api.smsList()
      if(!Array.isArray(j.messages)) throw Error('设备未返回短信列表')
      sms.value=reassembleUdhSmsParts(j.messages)
      observeIncomingSms(sms.value)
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
  if((!activeConv.value && !newMessageMode.value) || busy.value) return
  if(MOCK) return toast.info('演示模式不能发送短信')
  try { validateAtSmsText(draft.value) } catch(e) { return toast.error(e.message) }
  const addr=(newMessageMode.value?composeNumber.value:activeConv.value).trim()
  if(!phone.test(addr)) return toast.error('请输入有效手机号码')
  await run(async()=>{
    const text=draft.value
    activeConv.value=addr
    /* 气泡先入列：发送结果未知（超时/服务不可达）时保留可见并标注，
     * 避免误以为未发出而盲目重发造成重复短信。 */
    const key='p'+Date.now()
    const bubble={addr,text,role:'out',pending:true,key,ts:Date.now(),date:'刚刚',state:'sending'}
    pending.value.push(bubble)
    draft.value=''
    try {
      const result=await api.smsSend(addr,text)
      bubble.state='sent'
      newMessageMode.value=false
      composeNumber.value=addr
      router.replace(`${smsBasePath()}/${encodeURIComponent(addr)}`)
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
function exportSms(){
  const rows = activeConv.value ? convMessages.value : convs.value.flatMap(c => c.messages || [])
  const unique = new Map()
  for (const m of rows) {
    const key = m.cloudId ? `cloud:${m.cloudId}` : m.key ? m.key : `${m.addr||''}:${m.date||''}:${m.text||''}:${m.role||''}`
    if (!unique.has(key)) unique.set(key, m)
  }
  const quote = value => { const raw=String(value ?? '').replaceAll('"','""'); return `"${/^[=+@\-\t\r]/.test(raw) ? `'${raw}` : raw}"` }
  const csv = ['方向,号码,时间,内容,来源', ...[...unique.values()].map(m => [m.role==='out'?'发送':'接收',m.addr,m.date||'',m.text||'',m.cloud?'云端':'设备'].map(quote).join(','))].join('\r\n')
  const blob = new Blob(['\ufeff',csv], {type:'text/csv;charset=utf-8'})
  const url = URL.createObjectURL(blob), a = document.createElement('a')
  a.href=url; a.download=`短信-${new Date().toISOString().slice(0,10)}.csv`; a.click(); URL.revokeObjectURL(url)
  toast.success(`已导出 ${unique.size} 条短信`)
}
async function deleteSmsItem(m){
  const parts=m.concatParts?.length ? m.concatParts : [m]
  if(m.cloud){
    if(m.deviceParts?.length) for(const devicePart of m.deviceParts) await api.smsDelete(devicePart.index,devicePart.addr,devicePart.text)
    const ids=[...new Set(parts.map(part=>String(part.id||part.cloudId||'')).filter(Boolean))]
    if(!ids.length) throw Error('云端短信缺少记录编号，未删除')
    for(const id of ids) await api.cloudSmsDelete(id)
    ids.forEach(id=>recentlyDeletedCloud.add(id))
    return '云端删除请求已排队'
  }
  for(const part of parts) await api.smsDelete(part.index,part.addr,part.text)
  return '已从设备删除'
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
<div :class="['messaging-page', { 'sms-only-page': smsOnly, 'sms-admin-page': !smsOnly && active==='sms' }]">
<header v-if="smsOnly" class="sms-only-topbar" :class="{ 'sms-thread-topbar': !!activeConv || newMessageMode }">
  <strong class="sms-topbar-title"><n-icon><ChatbubbleEllipsesOutline /></n-icon><span class="desktop-sms-title">短信</span><span class="mobile-sms-title">短信</span></strong>
  <n-button size="small" quaternary :type="smsNotifications ? 'success' : 'default'" @click="toggleSmsNotifications" :aria-label="smsNotifications ? '关闭短信提醒' : '开启短信提醒'"><n-icon><component :is="smsNotifications ? NotificationsOutline : NotificationsOffOutline" /></n-icon><span class="toolbar-label">{{ smsNotifications ? '提醒已开' : '开启提醒' }}</span></n-button>
  <n-button size="small" quaternary :disabled="busy" aria-label="退出登录" @click="smsLogout"><n-icon><LogOutOutline /></n-icon><span class="toolbar-label">退出</span></n-button>
</header>
<component :is="fullBleed ? 'div' : NCard" :title="fullBleed ? undefined : '短信'" :class="{ 'sms-only-content': smsOnly, 'sms-admin-content': !smsOnly && active==='sms' }">
<div v-if="!smsOnly" class="sms-admin-tabs" role="tablist" aria-label="设备功能">
  <button v-for="item in availableTabs" :key="item.key" type="button" role="tab" :aria-selected="active===item.key" :class="['sms-admin-tab', { 'sms-admin-tab-active': active===item.key }]" :disabled="busy" @click="selectTab(item.key)">{{ item.label }}</button>
</div>
<n-alert v-if="!smsOnly && active==='sms' && atSmsDown" type="warning">短信模块暂不可用，系统会自动重试。</n-alert>

<template v-if="active==='sms' && smsReady">
  <n-alert v-if="MOCK" type="info" :bordered="false">演示短信仅用于展示，发送和删除操作不可用。</n-alert>
  <div :class="['chat-wrap', { 'chat-selected': !!activeConv || newMessageMode }]">
    <div class="conv-list">
      <div class="conv-list-toolbar">
        <template v-if="selectingConvs">
          <n-checkbox :checked="visibleConvs.length>0 && selectedVisibleConvs.length===visibleConvs.length" :disabled="!visibleConvs.length" @update:checked="selectAllConversations">全选</n-checkbox>
          <n-button class="selection-cancel" size="small" quaternary @click="cancelConversationSelection"><n-icon><CloseOutline /></n-icon><span class="toolbar-label">取消</span></n-button>
        </template>
        <template v-else>
          <n-input v-model:value="conversationQuery" size="small" clearable placeholder="搜索会话" aria-label="搜索短信会话"><template #prefix><n-icon><SearchOutline /></n-icon></template></n-input>
          <n-button class="selection-filter" size="small" quaternary aria-label="筛选并选择会话" title="筛选并选择会话" @click="enterConversationSelection"><n-icon><FilterOutline /></n-icon></n-button>
          <n-button v-if="!smsOnly" size="small" quaternary :type="smsNotifications ? 'success' : 'default'" :aria-label="smsNotifications ? '关闭短信提醒' : '开启短信提醒'" @click="toggleSmsNotifications"><n-icon><component :is="smsNotifications ? NotificationsOutline : NotificationsOffOutline" /></n-icon><span class="toolbar-label">{{ smsNotifications ? '提醒已开' : '开启提醒' }}</span></n-button>
        </template>
      </div>
      <div class="conv-items">
        <div v-for="c in visibleConvs" :key="c.addr" :class="['conv-row', { 'conv-row-selected': selectingConvs && selectedConversationAddrs.includes(c.addr) }]">
          <button type="button" :class="['conv', c.addr===activeConv && !selectingConvs ? 'conv-on' : '', selectingConvs && selectedConversationAddrs.includes(c.addr) ? 'conv-selected' : '']" :aria-pressed="selectingConvs ? selectedConversationAddrs.includes(c.addr) : c.addr===activeConv" @click="selectingConvs ? toggleConversationSelection(c.addr,!selectedConversationAddrs.includes(c.addr)) : selectConv(c.addr)">
            <span :class="['conv-avatar', `conv-avatar-${conversationAvatarKind(c.addr)}`]" aria-hidden="true"><n-icon size="22"><PersonCircleOutline /></n-icon></span>
            <span class="conv-copy">
              <span class="conv-top"><span class="conv-name">{{ c.addr }}</span><time class="conv-time">{{ conversationTime(c) }}</time></span>
              <span class="conv-bottom"><span class="conv-preview">{{ c.lastText || '（空）' }}</span><n-badge v-if="c.unread" :value="c.unread" :max="99" /></span>
            </span>
          </button>
        </div>
        <n-empty v-if="!visibleConvs.length" :description="conversationQuery ? '没有匹配的会话' : '暂无短信'" size="small" style="margin:24px 0" />
      </div>
      <div class="conv-list-footer">
        <n-button v-if="selectingConvs && selectedVisibleConvs.length" circle quaternary type="error" :disabled="busy || MOCK" aria-label="删除所选会话" title="删除所选会话" @click="bulkDeleteConversations"><n-icon><TrashOutline /></n-icon></n-button>
        <n-button v-else-if="selectingConvs" circle quaternary disabled aria-label="删除所选会话"><n-icon><TrashOutline /></n-icon></n-button>
        <span v-if="selectingConvs" class="selection-count">已选 {{ selectedVisibleConvs.length }}</span>
        <n-button v-if="!selectingConvs" class="footer-export" size="small" quaternary aria-label="导出短信" title="导出短信" @click="exportSms"><n-icon><DownloadOutline /></n-icon></n-button>
        <n-button v-if="!selectingConvs" class="conv-compose-button" type="primary" secondary @click="openNewConversation"><n-icon><CreateOutline /></n-icon><span>新短信</span></n-button>
      </div>
    </div>
    <div class="chat-pane" @touchstart.passive="startChatSwipe" @touchend.passive="finishChatSwipe" @touchcancel="cancelChatSwipe">
      <template v-if="activeConv || newMessageMode">
        <div class="chat-head">
          <template v-if="selectingMessages">
            <n-checkbox :checked="convMessages.length>0 && selectedVisibleMessages.length===convMessages.filter(m=>!m.pending&&!m.localOutbox).length" :disabled="busy || !convMessages.some(m=>!m.pending&&!m.localOutbox)" @update:checked="selectAllMessages">全选</n-checkbox>
            <n-space :size="6" align="center">
              <n-button circle quaternary type="error" :disabled="busy || MOCK || !selectedVisibleMessages.length" aria-label="删除所选短信" title="删除所选短信" @click="bulkDeleteSelected"><n-icon><TrashOutline /></n-icon></n-button>
              <n-button size="small" quaternary @click="cancelMessageSelection"><n-icon><CloseOutline /></n-icon><span class="toolbar-label">取消</span></n-button>
            </n-space>
          </template>
          <template v-else>
            <n-button v-if="activeConv || newMessageMode" class="sms-mobile-back" size="small" quaternary @click="closeConversation"><n-icon><ArrowBackOutline /></n-icon><span class="toolbar-label">返回列表</span></n-button>
            <div v-if="newMessageMode" class="chat-recipient"><span>收件人</span><n-input v-model:value="composeNumber" class="recipient-input" size="small" inputmode="tel" placeholder="输入手机号码" aria-label="收件人手机号码" @keydown.enter.prevent="doSend" /></div>
            <b v-else>{{ activeConv }}</b>
            <n-button v-if="activeConv" circle quaternary aria-label="筛选并选择短信" title="筛选并选择短信" @click="enterMessageSelection"><n-icon><FilterOutline /></n-icon></n-button>
          </template>
        </div>
        <div ref="chatBody" class="chat-body">
          <div v-for="m in convMessages" :key="m.pending || m.localOutbox ? m.key : (m.cloudId || m.index)" :class="['bubble-row', m.role==='in' ? 'row-in' : 'row-out', { 'bubble-row-selectable': selectingMessages && canSelectMessage(m), 'bubble-row-selected': selectingMessages && selectedMessageKeys.includes(messageSelectionKey(m)) }]" :role="selectingMessages && canSelectMessage(m) ? 'checkbox' : undefined" :tabindex="selectingMessages && canSelectMessage(m) ? 0 : undefined" :aria-checked="selectingMessages && canSelectMessage(m) ? selectedMessageKeys.includes(messageSelectionKey(m)) : undefined" @click="toggleMessageRow(m)" @keydown="messageRowKeydown($event,m)">
            <div :class="['bubble', m.role]">
              <div class="bubble-text"><template v-for="(part, partIndex) in smsTextParts(m.text)" :key="partIndex"><a v-if="part.type==='link'" :href="part.url" target="_blank" rel="noopener noreferrer" @click.stop>{{ part.text }}</a><button v-else-if="part.type==='code'" type="button" class="sms-code" :aria-label="`复制验证码 ${part.text}`" title="点击复制验证码" @click.stop="copySmsCode(part.text)"><span>{{ part.text }}</span><n-icon size="13"><CopyOutline /></n-icon></button><span v-else>{{ part.text }}</span></template></div>
              <div class="bubble-meta">{{ formatAtDate(m.date) }}<span v-if="m.pending || m.localOutbox" :class="['bubble-pending', m.state==='unknown' ? 'bubble-unknown' : '']">{{ m.historyError ? '已发送 · 历史未保存' : m.state==='sent' ? (m.localOutbox ? (m.uploaded ? '已发送 · 云端已确认' : '已发送 · 待云端同步') : '已发送') : m.state==='unknown' ? '结果未知' : '发送中…' }}</span></div>
            </div>
          </div>
          <n-empty v-if="!convMessages.length" description="没有消息，发送第一条吧" size="small" style="margin:32px auto" />
        </div>
        <div class="chat-input">
          <n-input v-model:value="draft" type="textarea" :maxlength="70" :autosize="{minRows:1,maxRows:2}" placeholder="输入短信内容" />
          <n-button class="send-button" type="primary" :disabled="MOCK" :loading="busy" aria-label="发送短信" title="发送短信" @click="doSend"><n-icon><PaperPlaneOutline /></n-icon><span class="send-label">发送</span></n-button>
        </div>
      </template>
      <n-empty v-else description="选择左侧会话，或点击新短信" style="margin:auto" />
    </div>
  </div>
</template>

<template v-if="available && active==='ussd'"><n-space vertical><p>{{ ussdText || '请输入运营商服务代码。' }}</p><n-input v-model:value="ussdInput" placeholder="例如 *100#" /><n-space><n-button :disabled="busy" @click="ussd('ussd_send')">发送</n-button><n-button :disabled="busy||!ussdAction||ussdAction==='0'" @click="ussd('ussd_reply')">回复</n-button><n-button :disabled="busy" @click="ussd('ussd_cancel')">取消会话</n-button></n-space></n-space></template>
<template v-if="available && active==='phonebook'"><n-space vertical><n-form-item label="姓名"><n-input v-model:value="contactName" /></n-form-item><n-form-item label="手机号码"><n-input v-model:value="contactNumber" /></n-form-item><n-form-item v-if="contactLocation==='1'" label="家庭号码"><n-input v-model:value="contactHome" /></n-form-item><n-form-item v-if="contactLocation==='1'" label="办公号码"><n-input v-model:value="contactOffice" /></n-form-item><n-form-item v-if="contactLocation==='1'" label="邮箱"><n-input v-model:value="contactEmail" /></n-form-item><n-select :disabled="contactIndex!==null" v-model:value="contactLocation" :options="[{label:'设备',value:'1'},{label:'SIM',value:'0'}]" /><n-space><n-button :loading="busy" @click="saveContact">{{ contactIndex===null?'新增':'保存修改' }}</n-button><n-button @click="refresh">刷新</n-button><n-button :disabled="!contactSelection.length||busy" @click="deleteContacts">删除</n-button></n-space><n-data-table :columns="[{type:'selection'},...pbcols,{title:'操作',key:'action',render:r=>h(NButton,{size:'small',onClick:()=>editContact(r)}, {default:()=> '编辑'})}]" :data="contacts" :row-key="r=>r.pbm_id" :checked-row-keys="contactSelection" @update:checked-row-keys="v=>contactSelection=v" /></n-space></template>
<template v-if="available && active==='stk'"><n-space vertical><n-tag>SIM 状态 {{ stk.stk_write_flag || '—' }}</n-tag><p>{{ stkParts[0] }} {{ stkParts[1] }}</p><n-button v-for="item in stkMenu" :key="item.id" @click="stkAction(stkParts[0]==='ZSTI'?'stk_menu_item':'stk_menu',item.id)">{{ item.label }}</n-button><template v-if="stkParts[0]==='ZGINP'"><n-input v-model:value="stkInput" /><n-button @click="stkSubmit">提交</n-button></template><n-space><n-button @click="stkAction('stk_text')">确认</n-button><n-button @click="stkAction('stk_back')">返回</n-button><n-button @click="stkAction('stk_exit')">退出</n-button><n-button @click="refresh">刷新</n-button></n-space></n-space></template>
</component>
<footer v-if="smsOnly || active==='sms'" class="sms-only-note">
  {{ atSmsDown ? '短信模块暂不可用，系统会自动重试。' : cloudSmsMode ? '云端模式 · 每 5 秒自动更新。' : '本地模式 · 每 5 秒自动更新。' }}
</footer>
</div>
</template>
<style scoped>
.messaging-page{display:flex;flex-direction:column;gap:12px;min-width:0}
.sms-only-page,.sms-admin-page{gap:0}
.sms-admin-page{height:100%;max-width:none;min-height:0;overflow:hidden}
.sms-admin-page,.sms-only-page{--sms-footer-height:60px}
.sms-admin-content{display:flex;flex:1;flex-direction:column;min-height:0;overflow:hidden}
.sms-admin-tabs{height:48px;flex:none;display:flex;align-items:stretch;gap:26px;overflow-x:auto;white-space:nowrap;border-bottom:1px solid rgba(128,128,128,.18);scrollbar-width:none;padding:0 16px}
.sms-admin-tabs::-webkit-scrollbar{display:none}
.sms-admin-tab{position:relative;flex:none;display:inline-flex;align-items:center;padding:0 4px;border:0;background:transparent;color:#71817d;font:inherit;font-size:14px;cursor:pointer}
.sms-admin-tab-active{color:#168650;font-weight:650}
.sms-admin-tab-active::after{content:"";position:absolute;left:0;right:0;bottom:0;height:2px;border-radius:2px;background:#18a058}
.sms-admin-tab:disabled{opacity:.55;cursor:not-allowed}
.sms-admin-content .chat-wrap{height:auto;min-height:0;flex:1;border:0;border-radius:0}
.sms-admin-content .chat-pane{min-height:0;overflow:hidden}
.sms-admin-content .chat-body{min-height:0;flex:1;overflow-y:auto}
.sms-admin-content .conv-list{width:320px}
.sms-admin-content .conv-list,.sms-admin-content .chat-body{min-height:0}
.chat-wrap{display:flex;gap:0;border:1px solid rgba(128,128,128,.25);border-radius:6px;height:440px;overflow:hidden}
.conv-list{width:240px;flex-shrink:0;display:flex;flex-direction:column;border-right:1px solid rgba(128,128,128,.25)}
.conv-list-toolbar,.conv-new{display:flex;gap:9px;padding:10px;border-bottom:1px solid rgba(128,128,128,.18);align-items:center;min-height:56px;box-sizing:border-box}
.conv-list-toolbar .n-input,.conv-new .n-input{flex:1;min-width:0}.conv-list-toolbar .n-button,.conv-new .n-button{flex:none}
.conv-list-toolbar:has(.selection-cancel){justify-content:space-between}
.selection-filter{width:36px;height:36px;font-size:17px}
.selection-cancel{color:#65736f}
.conv-new .n-input{flex:1;min-width:0}.conv-new .n-button{flex:none}
.conv-items{flex:1;min-height:0;overflow-y:auto;overscroll-behavior:contain}
.conv-row{display:flex;align-items:stretch;border-bottom:1px solid rgba(128,128,128,.12)}
.conv-row-selected{background:rgba(24,160,88,.06)}
.conv{width:100%;display:flex;align-items:center;gap:12px;padding:12px;text-align:left;font:inherit;color:inherit;cursor:pointer;background:transparent;border:0;border-bottom:1px solid rgba(128,128,128,.12);transition:background .15s}
.conv-row .conv{border-bottom:0}
.conv:hover{background:rgba(24,160,88,.06)}
.conv-on,.conv-on:hover{background:rgba(24,160,88,.12)}
.conv-selected,.conv-selected:hover{background:rgba(24,160,88,.16);box-shadow:inset 3px 0 #18a058}
.conv-avatar{width:42px;height:42px;flex:none;display:grid;place-items:center;border-radius:50%;font-size:13px;font-weight:700;color:#75827f;background:#edf1f0}
.conv-avatar-phone{color:#12834b;background:#dcf4e6}
.conv-avatar-service{color:#c46b0a;background:#fff0d9}
.conv-copy{min-width:0;flex:1;display:flex;flex-direction:column;gap:5px}
.conv-top,.conv-bottom{min-width:0;display:flex;justify-content:space-between;align-items:center;gap:8px}
.conv-name{min-width:0;font-weight:650;font-size:14px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.conv-time{flex:none;color:#85918f;font-size:11px;font-variant-numeric:tabular-nums}
.conv-preview{min-width:0;flex:1;color:#788583;font-size:12px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.conv-list-footer{flex:none;min-height:60px;display:flex;align-items:center;gap:8px;padding:8px 10px calc(8px + env(safe-area-inset-bottom));box-sizing:border-box;background:rgba(255,255,255,.96);border-top:1px solid rgba(128,128,128,.16);box-shadow:0 -5px 16px rgba(20,45,39,.06);z-index:1}
.conv-list-footer .footer-export{width:36px;min-width:36px;height:34px;padding:0;justify-content:center}
.conv-list-footer .conv-compose-button{flex:1;min-width:0;justify-content:center}
.footer-spacer{flex:1}
.selection-count{flex:1;color:#71817d;font-size:12px}
.chat-pane{flex:1;display:flex;flex-direction:column;min-width:0}
.chat-head{display:flex;justify-content:space-between;align-items:center;gap:8px;padding:8px 12px;border-bottom:1px solid rgba(128,128,128,.18)}
.chat-head>b{min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.chat-body{flex:1;min-height:0;overflow-y:auto;overscroll-behavior:contain;padding:12px;background:rgba(128,128,128,.04)}
.bubble-row{display:flex;margin-bottom:10px}
.bubble-row-selectable{cursor:pointer;border-radius:14px;transition:background .15s,box-shadow .15s;outline:none}
.bubble-row-selectable:hover{background:rgba(24,160,88,.07)}
.bubble-row-selectable:focus-visible{box-shadow:0 0 0 2px rgba(24,160,88,.45)}
.bubble-row-selected{background:rgba(24,160,88,.14);box-shadow:inset 0 0 0 1px rgba(24,160,88,.3);padding:4px 8px;margin:-4px -8px 6px}
.row-in{justify-content:flex-start}
.row-out{justify-content:flex-end}
.bubble{max-width:min(78%,680px);padding:9px 12px;border-radius:16px;background:#ffffff;border:1px solid rgba(128,128,128,.18);box-shadow:0 1px 2px rgba(25,50,45,.04)}
.row-out .bubble{background:rgba(24,160,88,.13);border-color:rgba(24,160,88,.27)}
.bubble-text{white-space:pre-wrap;word-break:break-word;font-size:13px}
.bubble-text a{color:#087568;text-decoration:underline;overflow-wrap:anywhere}
.sms-code{display:inline-flex;align-items:center;gap:4px;margin:0 1px;padding:1px 5px;border:0;border-radius:5px;background:rgba(24,160,88,.14);color:#087568;font:inherit;font-weight:700;letter-spacing:.08em;vertical-align:baseline;cursor:pointer}
.sms-code:hover,.sms-code:focus-visible{background:rgba(24,160,88,.25);outline:2px solid rgba(24,160,88,.3);outline-offset:1px}
.bubble-meta{font-size:11px;color:#888;margin-top:3px;display:flex;gap:8px;justify-content:flex-end}
.bubble-del{cursor:pointer;color:#d03050}
.bubble-pending{color:#f0a020}
.bubble-unknown{color:#d03050;font-weight:600}
.chat-head{display:flex;align-items:center;gap:10px;min-height:48px;padding:6px 12px;border-bottom:1px solid rgba(128,128,128,.18)}.chat-head>b{min-width:0;flex:1}.chat-recipient{display:flex;align-items:center;gap:8px;flex:1;min-width:0}.chat-recipient span{flex:none;font-size:12px;color:#73827f}.recipient-input{max-width:360px}.bubble-row{align-items:center}.chat-input{display:flex;gap:8px;padding:8px 12px;border-top:1px solid rgba(128,128,128,.18);align-items:flex-end;background:#fff}
.conv-list-toolbar,.chat-head{height:56px;min-height:56px;box-sizing:border-box}
.tip{color:#888;font-size:12px;margin:4px 12px 8px}
@media(max-width:600px){.chat-wrap{height:auto;min-height:440px;flex-direction:column}.conv-list{width:100%;max-height:180px;border-right:0;border-bottom:1px solid rgba(128,128,128,.25)}.chat-pane{min-height:300px}.chat-body{min-height:140px}}
.sms-mobile-back{display:none}
.sms-only-page{position:fixed;inset:0;width:100%;height:100vh;height:100dvh;max-height:100vh;max-height:100dvh;overflow:hidden;padding:env(safe-area-inset-top) 0 env(safe-area-inset-bottom);box-sizing:border-box;display:flex;flex-direction:column;background:#f3f6f5}
.sms-only-topbar{height:56px;flex:none;display:flex;align-items:center;gap:8px;padding:0 12px;color:#173d37;background:#fff;border-bottom:1px solid #e7eeeb}
.sms-only-topbar strong{min-width:0;flex:1;margin-right:auto;font-size:17px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.sms-only-topbar .sms-topbar-title{display:flex;align-items:center;gap:7px}
.sms-topbar-back{display:none;flex:none;margin-left:-6px;font-weight:600}.mobile-sms-title{display:none}.desktop-sms-title{display:inline}
.sms-compose-topbar{flex:none}
.sms-only-content{flex:1;min-height:0;overflow:hidden;display:flex;flex-direction:column;padding:0 10px}
.sms-only-content .chat-wrap{height:auto;min-height:0;flex:1;border:0;border-radius:0}
.sms-only-content .conv-list{min-height:0}
.sms-only-content .conv-items,.sms-only-content .chat-body{min-height:0;overscroll-behavior:contain}
.sms-only-note{flex:none;min-height:28px;display:flex;align-items:center;padding:4px 14px;font-size:11px;line-height:1.35;color:#73827f;background:#f3f6f5;border-top:1px solid #e2eae7}
@media(max-width:600px){
  .chat-wrap{height:auto;min-height:0;flex-direction:column}
  .conv-list{width:100%;max-height:none;min-height:0;flex:1;border:0}
  .sms-admin-content .conv-list{width:100%}
  .conv-list-toolbar{padding:10px 12px;gap:8px}
  .sms-admin-tabs{height:46px;gap:20px;padding:0 12px}
  .sms-admin-tab{font-size:13px}
  .conv-list-toolbar .n-input{max-width:100%}
  .conv-new{padding:8px 12px}
  .conv{min-height:68px;padding:11px 14px}
  .conv-list-footer{min-height:64px;padding:8px 12px calc(8px + env(safe-area-inset-bottom))}
  .conv-avatar{width:44px;height:44px;font-size:14px}
  .chat-pane{min-height:0;flex:1}
  .chat-head{min-height:50px;padding:7px 12px}
  .chat-body{padding:14px 12px}
  .bubble{max-width:86%;padding:10px 13px;border-radius:18px}
  .chat-input{padding:9px 10px calc(9px + env(safe-area-inset-bottom));gap:8px}
  .chat-input .n-input{min-width:0;flex:1}
  .chat-input .n-button{min-width:58px;min-height:42px}
  .chat-input .send-button{width:34px;min-width:34px;height:34px;min-height:34px;padding:0;justify-content:center;border-radius:50%}
  .chat-input .send-label{display:none}
  .chat-input :deep(.n-input__textarea-el::placeholder){font-size:11px!important;line-height:1.3}
  .sms-only-page .sms-only-content{padding:0}
  .sms-only-page .chat-head{display:flex}.sms-only-page .chat-head>b{display:block}.sms-only-page .chat-head .sms-mobile-back{display:inline-flex}
  .sms-only-page .sms-only-topbar{height:58px;padding-left:14px;padding-right:10px;gap:5px}
  .sms-only-page .sms-only-topbar strong{font-size:16px}
  .sms-only-page .sms-only-topbar .n-button{min-height:38px;padding-left:7px;padding-right:7px}
  .sms-only-page .chat-input{padding-bottom:9px}
  .sms-only-page .sms-only-note{padding-bottom:4px}
  .sms-admin-page .sms-only-note{padding-bottom:calc(4px + env(safe-area-inset-bottom))}
  .sms-only-content .chat-wrap{height:auto;min-height:0}
  .sms-only-content .conv-list{max-height:none}
  .sms-only-content .chat-wrap.chat-selected .conv-list{display:none}
  .sms-only-content .chat-wrap.chat-selected .chat-pane{display:flex}
}
@media(max-width:600px){.mobile-sms-title{display:inline}.desktop-sms-title{display:none}.sms-only-content{padding:0 6px}.sms-only-content .chat-wrap{height:auto;min-height:0;flex:1;flex-direction:column}.sms-only-content .conv-list{width:100%;max-height:none;flex:1;min-height:0;border-right:0;border-bottom:0}.sms-only-content .conv-items{overflow-y:auto}.sms-only-content .chat-pane{display:none;min-height:0;flex:1}.sms-only-content .chat-wrap.chat-selected .conv-list{display:none}.sms-only-content .chat-wrap.chat-selected .chat-pane{display:flex}.sms-only-content .chat-body{min-height:0;overflow-y:auto}.sms-mobile-back{display:inline-flex}.recipient-input{max-width:none}.chat-head{flex-wrap:nowrap}.chat-recipient{min-width:0}}
@media(max-width:600px){.chat-wrap{height:min(68dvh,600px);min-height:360px;flex-direction:column}.conv-list{width:100%;max-height:none;min-height:0;flex:1;border-right:0;border-bottom:0}.conv-items{min-height:0;overflow-y:auto}.chat-pane{display:none;min-height:0;flex:1}.chat-wrap.chat-selected .conv-list{display:none}.chat-wrap.chat-selected .chat-pane{display:flex}.chat-body{min-height:0;overflow-y:auto}.sms-mobile-back{display:inline-flex}.recipient-input{max-width:none}.chat-head{flex-wrap:nowrap}.chat-recipient{min-width:0}}
@media(max-width:600px){.sms-admin-content .chat-wrap.chat-selected{height:auto;min-height:0;flex:1}.sms-admin-content .chat-wrap.chat-selected .chat-pane{display:flex;flex:1;height:auto;min-height:0;overflow:hidden}.sms-admin-content .chat-wrap.chat-selected .chat-body{min-height:0;flex:1;overflow-y:auto}}
@media(max-width:420px){.sms-only-topbar .toolbar-label{display:none}.sms-only-topbar{gap:5px}.sms-only-topbar strong{gap:5px}}
.sms-admin-page .conv-list-footer,.sms-admin-page .chat-input,.sms-only-page .conv-list-footer,.sms-only-page .chat-input{height:var(--sms-footer-height);min-height:var(--sms-footer-height);box-sizing:border-box}
.sms-admin-page .conv-list-footer,.sms-only-page .conv-list-footer{padding:8px 10px}
.sms-admin-page .chat-input,.sms-only-page .chat-input{padding:0 12px;align-items:center}
@media(max-width:600px){.sms-admin-page,.sms-only-page{--sms-footer-height:64px}.sms-admin-page .conv-list-footer,.sms-only-page .conv-list-footer{padding:8px 12px}.sms-admin-page .chat-input,.sms-only-page .chat-input{padding:0 10px}}
</style>
