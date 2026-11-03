<script setup>
import { ref, computed, onMounted } from 'vue'
import { NCard, NInput, NSelect, NButton, NTag, NFormItem, NSpace, NAlert, NTable, NModal, NTabs, NTabPane, useMessage, useDialog } from 'naive-ui'
import { api, MOCK } from '../api'
import { store } from '../store'
import { parseApnSlots, firstFreeSlot } from '../apn-slots'
const message = useMessage(), dialog = useDialog()
const loaded = ref(false)
const busy = ref(false), head = ref({}), dialMode = ref(''), roaming = ref(''), profiles = ref([]), networks = ref([]), number = ref(''), rat = ref('7'), bearer = ref(''), editing = ref(false), draft = ref(null), editingIndex = ref(null)
const usedSlots = ref(new Set())
let editingSnapshot = ''
const bearerOptions = [{label:'自动',value:'WCDMA_AND_LTE'},{label:'仅 4G',value:'Only_LTE'},{label:'仅 3G',value:'Only_WCDMA'}]
const authOptions = ['none','chap','pap'].map(value => ({ label: value.toUpperCase(), value }))
const pdpOptions = [{label:'IPv4',value:'IP'},{label:'IPv6',value:'IPv6'},{label:'IPv4v6',value:'IPv4v6'}]
const idle = computed(() => store.status.ppp_status === 'ppp_disconnected')
const state = computed(() => ({ ppp_connected: '已连接', ppp_connecting: '连接中', ppp_disconnecting: '断开中', ppp_disconnected: '未连接' }[store.status.ppp_status] || '未知'))
const operatorName = computed(() => {
  const values = [store.status.network_provider, head.value.current_network, store.status.spn_name_data]
  return values.find(value => typeof value === 'string' && value.trim() && value.trim() !== '—')?.trim() || '—'
})
const check = result => { if (result?.result !== 'success') throw new Error('设备拒绝操作：' + (result?.result || '未知结果')) }
const blankStack = () => ({ apn:'', auth:'none', username:'', password:'', dnsMode:'auto', dns1:'', dns2:'' })
async function load() {
  loaded.value=false
  try {
    if (MOCK) { dialMode.value='auto_dial'; roaming.value='off'; head.value={Current_index:'0',apn_mode:'manual'}; profiles.value=[{index:0,name:'演示',pdp:'IP',complete:true,v4:{...blankStack(),apn:'wonet'}}]; usedSlots.value=new Set([0]); bearer.value='WCDMA_AND_LTE'; loaded.value=true; return true }
    const cmds=['apn_interface_version','apn_mode','Current_index','current_network','net_select','apn_num_preset', ...Array.from({length:20},(_,i)=>`APN_config${i}`), ...Array.from({length:20},(_,i)=>`ipv6_APN_config${i}`)]
    const [j,d]=await Promise.all([api.status(cmds.join(',')),api.status('ConnectionMode')])
    if (!('apn_mode' in j) || !('Current_index' in j) || Array.from({length:20},(_,i)=>i).some(i=>!(`APN_config${i}` in j) || !(`ipv6_APN_config${i}` in j))) throw new Error('设备返回的 APN 配置不完整，已禁止修改')
    const parsed=parseApnSlots(j)
    head.value=j; dialMode.value=d.connectionMode || ''; roaming.value=d.autoConnectWhenRoaming || ''; profiles.value=parsed.profiles; usedSlots.value=parsed.usedSlots; bearer.value=j.net_select || ''; loaded.value=true; return true
  } catch(e) { message.error(e.message || '读取网络设置失败'); return false }
}
onMounted(() => { load(); store.poll() })
async function toggle(connect) {
  if(MOCK) return message.info('演示模式：未写入设备')
  busy.value=true
  try { check(await api.write({goformId:connect?'CONNECT_NETWORK':'DISCONNECT_NETWORK'})); await api.pollFlag('ppp_status',j=>j.ppp_status===(connect?'ppp_connected':'ppp_disconnected'),{interval:1500,timeout:30000}); await store.poll(); message.success(connect?'已连接':'已断开') } catch(e) { message.error(e.message || '操作失败') } finally { busy.value=false }
}
async function saveDial() {
  if(MOCK) return message.info('演示模式：未写入设备')
  if (!idle.value || !['auto_dial','manual_dial'].includes(dialMode.value) || !['on','off'].includes(roaming.value)) return message.error('请先断开连接并读取有效设置')
  const wanted={ConnectionMode:dialMode.value,roam_setting_option:roaming.value}; busy.value=true
  try { check(await api.write({goformId:'SET_CONNECTION_MODE',...wanted})); const d=await api.status('ConnectionMode'); dialMode.value=d.connectionMode || ''; roaming.value=d.autoConnectWhenRoaming || ''; if(dialMode.value!==wanted.ConnectionMode || roaming.value!==wanted.roam_setting_option) throw new Error('设备回读与提交值不一致'); message.success('拨号设置已保存') } catch(e) { message.error(e.message || '保存失败') } finally { busy.value=false }
}
async function ensureFreshApn() {
  const before=JSON.stringify([head.value.apn_mode, head.value.Current_index, profiles.value])
  const status=await api.status('ppp_status')
  if(status.ppp_status!=='ppp_disconnected') throw new Error('移动网络状态已变化，请先断开连接')
  if(!await load() || JSON.stringify([head.value.apn_mode,head.value.Current_index,profiles.value])!==before) throw new Error('APN 配置已变化，请重新检查后操作')
}
function setDefault(p) {
  if(MOCK) return message.info('演示模式：未写入设备')
  dialog.warning({title:'设置默认 APN',content:`将「${p.name}」设为默认接入点？`,positiveText:'确认',negativeText:'取消',onPositiveClick:async()=>{
    if(!loaded.value || !idle.value || !p.pdp) return message.error('请断开连接并确认 APN 配置有效')
    busy.value=true
    try { await ensureFreshApn(); check(await api.write({goformId:'APN_PROC_EX',apn_action:'set_default',apn_mode:'manual',set_default_flag:'1',pdp_type:p.pdp,index:String(p.index)})); if(!await load() || String(head.value.Current_index)!==String(p.index)) throw new Error('默认 APN 回读不一致'); message.success('默认 APN 已更新') } catch(e) { message.error(e.message || '设置失败') } finally { busy.value=false }
  }})
}
function editApn(p=null) {
  if(!loaded.value || !idle.value) return message.error('请先读取配置并断开连接')
  const limit=Number(head.value.apn_num_preset)>0?Number(head.value.apn_num_preset):10
  if(!p && profiles.value.length>=limit) return message.error('已达到 APN 数量上限')
  if(p && (p.index===0 || !p.complete)) return message.error('预设配置或不完整配置不可编辑')
  editingIndex.value=p?p.index:null
  editingSnapshot=JSON.stringify([head.value.apn_mode,head.value.Current_index,profiles.value])
  draft.value=p?{name:p.name,pdp:p.pdp,v4:p.v4?{...p.v4}:blankStack(),v6:p.v6?{...p.v6}:blankStack()}:{name:'',pdp:'IP',v4:blankStack(),v6:blankStack()}
  editing.value=true
}
const validStack=(v,family)=>{
  if(!v || !['none','pap','chap'].includes(v.auth) || !['auto','manual'].includes(v.dnsMode)) return false
  if(![v.apn,v.username,v.password].every(x=>typeof x==='string' && x.length<=100 && !/[\x00-\x1f\x7f]|\(\$\)|\|\|/.test(x)) || !v.apn.trim()) return false
  const validDns=ip=>{ if (!ip) return true; if (family===4) return /^(?:\d{1,3}\.){3}\d{1,3}$/.test(ip) && ip.split('.').every(n=>+n<=255); try { return /^[a-fA-F0-9:]+$/.test(ip) && new URL('http://['+ip+']/').hostname.startsWith('[') } catch { return false } }
  return v.dnsMode!=='manual' || (!!v.dns1 && validDns(v.dns1) && validDns(v.dns2))
}
function stackPayload(s,prefix='') { return {[prefix+'wan_apn']:s.apn,[prefix+'ppp_auth_mode']:s.auth,[prefix+'ppp_username']:s.username,[prefix+'ppp_passwd']:s.password,[prefix+'dns_mode']:s.dnsMode,[prefix+'prefer_dns_manual']:s.dns1,[prefix+'standby_dns_manual']:s.dns2} }
async function saveApn() {
  const f=draft.value
  if(!loaded.value || !idle.value) return message.error('请先读取配置并断开连接')
  if(!f || !f.name.trim() || f.name.length>32 || /[\x00-\x1f\x7f]|\(\$\)|\|\|/.test(f.name) || !['IP','IPv6','IPv4v6'].includes(f.pdp)) return message.error('配置名称或 PDP 类型无效')
  if(profiles.value.some(p=>p.name===f.name && p.index!==editingIndex.value)) return message.error('配置名称已存在')
  if((f.pdp!=='IPv6' && !validStack(f.v4,4)) || (f.pdp!=='IP' && !validStack(f.v6,6))) return message.error('请检查 APN、认证及 DNS 设置')
  /* 新增时显式选择未占用槽位（#8）：不再用列表长度猜槽号，
   * 槽 0 为预设；稀疏槽位下避免覆盖已有配置。 */
  let index
  if (editingIndex.value===null) {
    index=firstFreeSlot(usedSlots.value)
    if(index===null) return message.error('没有可用的空 APN 槽位')
  } else index=editingIndex.value
  if(index<1) return message.error('预设配置不可修改')
  const payload={goformId:'APN_PROC_EX',apn_action:'save',apn_mode:'manual',profile_name:f.name,wan_dial:'*99#',apn_select:'manual',pdp_type:f.pdp,pdp_select:'auto',pdp_addr:'',index:String(index)}
  if(f.pdp!=='IPv6') Object.assign(payload,stackPayload(f.v4))
  if(f.pdp!=='IP') Object.assign(payload,stackPayload(f.v6,'ipv6_'))
  if(MOCK) return message.info('演示模式：未写入设备')
  busy.value=true
  try { await ensureFreshApn(); if (JSON.stringify([head.value.apn_mode,head.value.Current_index,profiles.value])!==editingSnapshot) throw new Error('编辑期间 APN 配置已变化，请重新打开表单'); check(await api.write(payload)); if(!await load()) throw new Error('保存后读取失败'); const actual=profiles.value.find(p=>p.name===f.name); const same=(a,b)=>a && ['apn','auth','username','password','dnsMode','dns1','dns2'].every(k=>String(a[k]||'')===String(b[k]||'')); if(!actual || actual.pdp!==f.pdp || (f.pdp!=='IPv6' && !same(actual.v4,f.v4)) || (f.pdp!=='IP' && !same(actual.v6,f.v6))) throw new Error('写入后读回不一致，请检查设备配置'); editing.value=false; draft.value=null; message.success('APN 已保存并回读确认') } catch(e) { message.error(e.message || '保存失败') } finally { busy.value=false }
}
function deleteApn(p) {
  if(!loaded.value || !idle.value || p.index===0 || String(p.index)===String(head.value.Current_index)) return message.error('预设或当前 APN 不可删除，请先断开连接')
  dialog.warning({title:'删除 APN',content:`确定删除「${p.name}」？`,positiveText:'删除',negativeText:'取消',onPositiveClick:async()=>{ if(MOCK) return message.info('演示模式：未写入设备'); busy.value=true; try { await ensureFreshApn(); check(await api.write({goformId:'APN_PROC_EX',apn_action:'delete',apn_mode:'manual',index:String(p.index)})); if(!await load() || profiles.value.some(x=>x.name===p.name)) throw new Error('删除后读回不一致'); message.success('APN 已删除') } catch(e) { message.error(e.message || '删除失败') } finally { busy.value=false } }})
}
async function automaticApn() {
  if(!loaded.value || !idle.value) return message.error('请先读取配置并断开连接')
  if(MOCK) return message.info('演示模式：未写入设备')
  busy.value=true; try { await ensureFreshApn(); check(await api.write({goformId:'APN_PROC_EX',apn_mode:'auto'})); if(!await load() || head.value.apn_mode!=='auto') throw new Error('设备未确认自动 APN 模式'); message.success('自动 APN 已启用') } catch(e) { message.error(e.message || '切换失败') } finally { busy.value=false }
}
async function saveBearer() {
  if(!loaded.value || !idle.value || !bearerOptions.some(o=>o.value===bearer.value)) return message.error('请断开连接并选择有效的网络模式')
  if(MOCK) return message.info('演示模式：未写入设备')
  const wanted=bearer.value; busy.value=true
  try { if((await api.status('ppp_status')).ppp_status!=='ppp_disconnected') throw new Error('移动网络状态已变化'); check(await api.write({goformId:'SET_BEARER_PREFERENCE',BearerPreference:wanted})); if(!await load() || bearer.value!==wanted) throw new Error('网络模式读回不一致'); message.success('自动选网模式已保存') } catch(e) { message.error(e.message || '设置失败') } finally { busy.value=false }
}
async function scan() {
  if(MOCK) return message.info('演示模式：未写入设备')
  if(!idle.value) return message.error('请先断开移动网络')
  busy.value=true; networks.value=[]
  try { check(await api.write({goformId:'SCAN_NETWORK'})); await api.pollFlag('m_netselect_status',j=>!!j.m_netselect_status && j.m_netselect_status!=='manual_selecting',{interval:1000,timeout:120000}); const j=await api.status('m_netselect_contents'); networks.value=Array.from(String(j.m_netselect_contents||'').matchAll(/([^,;]*),([^,]*),([^,]*),([^,]*),([^,;]*)/g),m=>({state:parseInt(m[1],10),name:m[2].replace(/"/g,''),number:m[3].replace(/\D/g,''),rat:parseInt(m[4],10)})).filter(n=>n.number && Number.isFinite(n.rat)); if(!networks.value.length) message.info('未搜索到网络') } catch(e) { message.error(e.message || '搜索失败') } finally { busy.value=false }
}
async function selectNetwork() {
  if(MOCK) return message.info('演示模式：未写入设备')
  if(!idle.value || !/^\d{4,6}$/.test(number.value) || !['0','2','7'].includes(String(rat.value))) return message.error('请断开连接并填写有效运营商编号')
  busy.value=true; try { check(await api.write({goformId:'SET_NETWORK',NetworkNumber:number.value,Rat:String(rat.value)})); const j=await api.pollFlag('m_netselect_result',j=>['manual_success','manual_fail'].includes(j.m_netselect_result),{interval:1000,timeout:120000}); if(j.m_netselect_result!=='manual_success') throw new Error('网络注册失败'); message.success('网络注册成功'); await load() } catch(e) { message.error(e.message || '选网失败') } finally { busy.value=false }
}
</script>
<template>
  <n-space vertical :size="12">
    <n-tabs type="line" :animated="false">
      <n-tab-pane name="connect" tab="连接与拨号">
        <n-space vertical :size="12">
    <n-card title="移动网络连接"><template #header-extra><n-tag>{{ state }}</n-tag></template><n-space><n-button type="primary" :disabled="!idle" :loading="busy" @click="toggle(true)">连接网络</n-button><n-button :disabled="store.status.ppp_status !== 'ppp_connected'" :loading="busy" @click="toggle(false)">断开网络</n-button><span>运营商：{{ operatorName }}</span></n-space></n-card>
    <n-card title="拨号设置"><n-space vertical><n-form-item label="拨号模式"><n-select v-model:value="dialMode" :options="[{label:'自动拨号',value:'auto_dial'},{label:'手动拨号',value:'manual_dial'}]" /></n-form-item><n-form-item label="漫游时拨号"><n-select v-model:value="roaming" :disabled="dialMode !== 'auto_dial'" :options="[{label:'允许',value:'on'},{label:'不允许',value:'off'}]" /></n-form-item><n-button type="primary" :disabled="!idle" :loading="busy" @click="saveDial">保存</n-button></n-space></n-card>
        </n-space>
      </n-tab-pane>
      <n-tab-pane name="apn" tab="APN 接入点">
    <n-card title="APN 接入点"><n-space vertical><n-alert type="info">当前模式：{{ head.apn_mode || '未知' }}。设置 APN 前请断开移动网络。</n-alert><n-space><n-button :loading="busy" :disabled="!idle" @click="automaticApn">启用自动 APN</n-button><n-button :loading="busy" :disabled="!idle" @click="editApn()">新增 APN</n-button></n-space><n-table size="small"><thead><tr><th>名称</th><th>APN</th><th>PDP</th><th>操作</th></tr></thead><tbody><tr v-for="p in profiles" :key="p.index"><td>{{ p.name }} <n-tag v-if="String(p.index) === String(head.Current_index)" size="small">当前</n-tag></td><td>{{ p.v4?.apn || p.v6?.apn || '—' }}</td><td>{{ p.pdp || '—' }}</td><td><n-space><n-button size="tiny" :disabled="busy || !idle" @click="setDefault(p)">设默认</n-button><n-button size="tiny" :disabled="busy || !idle || p.index===0" @click="editApn(p)">编辑</n-button><n-button size="tiny" :disabled="busy || !idle || p.index===0" @click="deleteApn(p)">删除</n-button></n-space></td></tr><tr v-if="!profiles.length"><td colspan="4">未读到 APN 配置</td></tr></tbody></n-table></n-space></n-card>
      </n-tab-pane>
      <n-tab-pane name="selection" tab="网络选择">
        <n-space vertical :size="12">
    <n-card title="自动选网"><n-space><n-select v-model:value="bearer" :options="bearerOptions" style="width:180px" /><n-button :disabled="!idle" :loading="busy" @click="saveBearer">保存</n-button></n-space></n-card>
    <n-card title="手动选网"><n-space vertical><n-button :loading="busy" :disabled="!idle" @click="scan">搜索网络</n-button><n-table v-if="networks.length" size="small"><thead><tr><th>名称</th><th>编号</th><th>制式</th><th></th></tr></thead><tbody><tr v-for="(n,i) in networks" :key="i"><td>{{ n.name }}</td><td>{{ n.number }}</td><td>{{ n.rat }}</td><td><n-button size="tiny" @click="number=n.number; rat=String(n.rat)">选用</n-button></td></tr></tbody></n-table><n-form-item label="运营商编号"><n-input v-model:value="number" /></n-form-item><n-form-item label="制式"><n-select v-model:value="rat" :options="[{label:'LTE',value:'7'},{label:'WCDMA',value:'2'},{label:'GSM',value:'0'}]" /></n-form-item><n-button type="primary" :loading="busy" :disabled="!idle" @click="selectNetwork">注册网络</n-button></n-space></n-card>
        </n-space>
      </n-tab-pane>
    </n-tabs>
    <n-modal v-model:show="editing" preset="card" title="APN 配置" style="width:min(680px,95vw);max-height:90vh;overflow:auto" @after-leave="draft=null; editingSnapshot=''"><template v-if="draft"><n-form-item label="配置名称"><n-input v-model:value="draft.name" maxlength="32" /></n-form-item><n-form-item label="PDP 类型"><n-select v-model:value="draft.pdp" :options="pdpOptions" /></n-form-item><template v-for="family in ['v4','v6']" :key="family"><template v-if="family==='v4' ? draft.pdp!=='IPv6' : draft.pdp!=='IP'"><h4>{{ family==='v4' ? 'IPv4' : 'IPv6' }}</h4><n-form-item label="APN"><n-input v-model:value="draft[family].apn" /></n-form-item><n-form-item label="认证"><n-select v-model:value="draft[family].auth" :options="authOptions" /></n-form-item><n-form-item label="用户名"><n-input v-model:value="draft[family].username" /></n-form-item><n-form-item label="密码"><n-input v-model:value="draft[family].password" type="password" show-password-on="click" /></n-form-item><n-form-item label="DNS"><n-select v-model:value="draft[family].dnsMode" :options="[{label:'自动',value:'auto'},{label:'手动',value:'manual'}]" /></n-form-item><template v-if="draft[family].dnsMode==='manual'"><n-form-item label="主 DNS"><n-input v-model:value="draft[family].dns1" /></n-form-item><n-form-item label="备用 DNS"><n-input v-model:value="draft[family].dns2" /></n-form-item></template></template></template><n-space justify="end"><n-button @click="editing=false">取消</n-button><n-button type="primary" :loading="busy" @click="saveApn">保存</n-button></n-space></template></n-modal>
  </n-space>
</template>
