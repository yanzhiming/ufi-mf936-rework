<script setup>
import { ref, onMounted, onUnmounted, h } from 'vue'
import { NButton, NCard, NDataTable, NEmpty, NInput, NModal, NSpace, NTag, useMessage, useDialog } from 'naive-ui'
import { api, MOCK } from '../api'
import { identifyOtherDevice, parseStations, prepareBlacklist } from '../connected-devices'
const message=useMessage(), dialog=useDialog(), list=ref([]), loading=ref(false), busy=ref(false), showEdit=ref(false), editMac=ref(''), editName=ref('')
let timer
const DEMO=[{mac_addr:'AA:BB:CC:DD:EE:01',hostname:'演示手机',ip_addr:'192.168.0.101',ssid_index:0},{mac_addr:'AA:BB:CC:DD:EE:02',hostname:'演示笔记本',ip_addr:'192.168.0.102',ssid_index:1}]
const ssidLabel=i=>String(i)==='0'?'主网络':String(i)==='1'?'访客':i==null || i===''?'未知':'网络 '+i
const parseArray=x=>{ if(typeof x==='string') { try{x=JSON.parse(x)}catch{return null} } return Array.isArray(x)?x:null }
const cols=[{title:'主机名',key:'hostname',render:r=>r.hostname || '(未命名)'},{title:'MAC 地址',key:'mac_addr',render:r=>r.mac_addr || '—'},{title:'IP 地址',key:'ip_addr',render:r=>r.ip_addr || '—'},{title:'网络',key:'ssid_index',render:r=>ssidLabel(r.ssid_index)},{title:'操作',key:'op',width:150,render:r=>h(NSpace,{}, {default:()=>[h(NButton,{size:'small',disabled:busy.value || loading.value,onClick:()=>openRename(r)},{default:()=> '改名'}),h(NButton,{size:'small',disabled:busy.value || loading.value,onClick:()=>block(r)},{default:()=> '拉黑'})]})}]
const load=async()=>{
  if(MOCK) return true
  if(loading.value) return false
  loading.value=true
  try {
    const j=await api.status('station_list,hostNameList')
    const stations=parseStations(j.station_list)
    let names=j.devices ?? j.hostNameList
    if (names && typeof names==='object' && !Array.isArray(names)) names=names.devices
    names=parseArray(names)
    if(!stations) throw new Error('设备列表格式无效')
    list.value=stations.map(row=>({...row,hostname:names?.find(n=>String(n.mac || '').toUpperCase()===String(row.mac_addr || '').toUpperCase())?.hostname ?? row.hostname ?? ''}))
    return true
  } catch(e) { if(!list.value.length) message.error(e.message || '读取设备列表失败'); return false } finally { loading.value=false }
}
const openRename=row=>{ editMac.value=row.mac_addr || ''; editName.value=row.hostname || ''; showEdit.value=true }
const ensureOther=async mac=>{
  const [ip,j]=await Promise.all([api.clientIP(),api.status('station_list')])
  return identifyOtherDevice(ip,j.station_list,mac)
}
const doRename=async()=>{
  if(busy.value || loading.value) return
  const name=editName.value.trim()
  if(!name || name!==editName.value || name.length>32 || /[\x00-\x1f\x7f*$\[&:,;<>'"\\`\]￥]/.test(name)) return message.error('主机名为 1–32 字符，不能以空格开头或结尾，也不能包含特殊分隔符')
  if(MOCK) { const it=list.value.find(x=>x.mac_addr===editMac.value); if(it) it.hostname=name; showEdit.value=false; return message.info('演示模式：未写入设备') }
  busy.value=true
  try {
    await ensureOther(editMac.value)
    const r=await api.write({goformId:'EDIT_HOSTNAME',mac:editMac.value,hostname:name})
    if(r?.result!=='success') throw new Error('设备未确认改名')
    if(!await load() || list.value.find(x=>String(x.mac_addr).toUpperCase()===editMac.value.toUpperCase())?.hostname!==name) throw new Error('主机名读回不一致，请刷新核对')
    showEdit.value=false; message.success('主机名已保存并回读确认')
  } catch(e) { message.error(e.message || '操作失败') } finally { busy.value=false }
}
const block=row=>{
  if(busy.value || loading.value) return
  dialog.warning({title:'拉黑设备',content:`将 ${row.hostname || row.mac_addr} 加入 Wi-Fi 黑名单？`,positiveText:'拉黑',negativeText:'取消',onPositiveClick:async()=>{
    if(MOCK) return message.info('演示模式：未写入设备')
    if(busy.value || loading.value) return
    busy.value=true
    try {
      const [ip,state]=await Promise.all([api.clientIP(),api.status('station_list,WscModeOption,ACL_mode,wifi_mac_black_list,wifi_hostname_black_list')])
      const {selfMac,targetMac,target}=identifyOtherDevice(ip,state.station_list,row.mac_addr)
      const payload=prepareBlacklist(state,selfMac,targetMac,target.hostname ?? row.hostname)
      const r=await api.write(payload)
      if(r?.result!=='success') throw new Error('设备未确认黑名单设置')
      const actual=await api.status('ACL_mode,wifi_mac_black_list,wifi_hostname_black_list')
      if(String(actual.ACL_mode)!=='2' || String(actual.wifi_mac_black_list).toUpperCase()!==payload.wifi_mac_black_list || actual.wifi_hostname_black_list!==payload.wifi_hostname_black_list) throw new Error('黑名单读回不一致，请核对')
      message.success('设备已加入黑名单'); await load()
    } catch(e) { message.error(e.message || '拉黑失败') } finally { busy.value=false }
  }})
}
onMounted(()=>{ if(MOCK) { list.value=DEMO.map(x=>({...x})); return } load(); timer=setInterval(()=>{if(!document.hidden && !busy.value) load()},10000) })
onUnmounted(()=>clearInterval(timer))
</script>
<template><n-space vertical :size="12"><n-card title="已连接设备"><template #header-extra><n-space align="center" :size="10"><n-tag size="small" round type="info">{{ list.length }} 台在线</n-tag><n-button size="small" :loading="loading" @click="load">刷新</n-button></n-space></template><n-data-table :columns="cols" :data="list" :loading="loading" :pagination="false" size="small" :bordered="false"><template #empty><n-empty description="暂无设备连接" /></template></n-data-table><p class="tip">每 10 秒自动刷新；「网络」列 0 = 主网络，1 = 访客网络。</p></n-card><n-modal v-model:show="showEdit" preset="card" title="修改主机名" style="max-width:380px"><n-input v-model:value="editName" :maxlength="32" placeholder="新的主机名" :disabled="busy" @keyup.enter="doRename" /><p class="tip">将写入设备：{{ editMac || '—' }}</p><n-space justify="end" style="margin-top:12px"><n-button :disabled="busy" @click="showEdit=false">取消</n-button><n-button type="primary" :loading="busy" @click="doRename">保存</n-button></n-space></n-modal></n-space></template>
<style scoped>.tip{color:var(--dim);font-size:12px;margin-top:10px}</style>
