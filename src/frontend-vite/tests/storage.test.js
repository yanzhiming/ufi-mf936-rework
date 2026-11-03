import { test } from 'node:test'
import assert from 'node:assert/strict'
import { parseAccessPoints, parseStationProfiles, storageApi } from '../src/storage-api.js'
test('factory scan list uses seven positional fields in each semicolon record', () => {
  assert.deepEqual(parseAccessPoints({EX_APLIST:'0,1,ap,65,6,WPA2PSK,AES;',EX_APLIST1:'1,0,other,42,11,OPEN,NONE'}),[
    {provider:'0',status:'1',ssid:'ap',signal:'65',channel:'6',auth:'WPA2PSK',encryption:'AES'},
    {provider:'1',status:'0',ssid:'other',signal:'42',channel:'11',auth:'OPEN',encryption:'NONE'}
  ])
})
test('unsupported factory features do not call the transport', async () => {
  let calls=0
  const svc=storageApi({status:()=>{calls++},write:()=>{calls++},pollFlag:()=>{calls++}})
  for (const fn of [()=>svc.sd(),()=>svc.setSdMode('usb_mode'),()=>svc.setSharing('Enabled','readOnly','/mmc2'),()=>svc.files('/mmc2'),()=>svc.createFolder('/mmc2/a'),()=>svc.rename('/mmc2','a','b'),()=>svc.remove('/mmc2','a'),()=>svc.upload('/mmc2/a',{}),()=>svc.download('/mmc2/a'),()=>svc.dlna(),()=>svc.setDlna({}),()=>svc.rescanDlna(),()=>svc.station(),()=>svc.setStation('1','wifi_pref'),()=>svc.scan(),()=>svc.profiles(),()=>svc.saveProfile([],{}),()=>svc.updateProfile([],'a',null),()=>svc.connect({}),()=>svc.disconnect()]) await assert.rejects(fn,/未启用/)
  assert.equal(calls,0)
})

test('enabled mappings emit stock DLNA and AP station fields', async () => {
  const { readFile } = await import('node:fs/promises')
  const src = await readFile(new URL('../src/storage-api.js', import.meta.url), 'utf8')
  const replacement = "const capabilities={sd:true,dlna:true,apStation:true}"
  const enabled = await import('data:text/javascript;base64,' + Buffer.from(src.replace("import { capabilities } from './capabilities.js'", replacement)).toString('base64'))
  const sent=[]
  const svc=enabled.storageApi({status:async()=>({wifi_cur_state:'1',WscModeOption:'0',wifi_dfs_status:'0'}),write:async v=>{sent.push(v);return {result:'success'}},pollFlag:async()=>({dlna_rescan_end:'1'})})
  await svc.setDlna({dlna_language:'en',dlna_name:'test',dlna_share_audio:'on',dlna_share_video:'off',dlna_share_image:'on'})
  assert.deepEqual(sent.pop(),{goformId:'DLNA_SETTINGS',dlna_language:'en',dlna_name:'test',dlna_share_audio:'on',dlna_share_video:'off',dlna_share_image:'on'})
  await svc.setStation('1','wifi_pref')
  assert.deepEqual(sent.pop(),{goformId:'WIFI_STA_CONTROL',wifi_sta_connection:'1',ap_station_mode:'wifi_pref'})
})

const snapshot = { wifi_profile:'name,0,0,3,ssid,WPA2PSK,AES,secret,1',wifi_profile1:'',wifi_profile2:'',wifi_profile3:'',wifi_profile4:'',wifi_profile5:'',wifi_profile_num:'1' }
test('profile snapshot rejects missing slots, truncated rows and counts', () => {
  assert.equal(parseStationProfiles(snapshot)[0].ssid,'ssid')
  const missing={...snapshot}; delete missing.wifi_profile5
  assert.throws(()=>parseStationProfiles(missing),/完整/)
  assert.throws(()=>parseStationProfiles({...snapshot,wifi_profile_num:'2'}),/数量/)
  assert.throws(()=>parseStationProfiles({...snapshot,wifi_profile:'name,0,ssid'}),/格式/)
})
test('enabled station writes reject WPS and stale profile snapshots before writing', async () => {
  const { readFile } = await import('node:fs/promises')
  const src = await readFile(new URL('../src/storage-api.js', import.meta.url), 'utf8')
  const enabled=await import('data:text/javascript;base64,'+Buffer.from(src.replace("import { capabilities } from './capabilities.js'","const capabilities={sd:true,dlna:true,apStation:true}")).toString('base64'))
  let writes=0, state={wifi_cur_state:'1',WscModeOption:'1',wifi_dfs_status:'0'}, current=snapshot
  const api={status:async cmd=>cmd.startsWith('wifi_cur_state')?state:current,write:async()=>{writes++;return {result:'success'}}}
  const svc=enabled.storageApi(api), profile={name:'new',ssid:'newssid',auth:'OPEN',encryption:'NONE',keyID:'1'}
  await assert.rejects(()=>svc.saveProfile(snapshot,profile),/WPS/)
  state={...state,WscModeOption:'0'}
  current={...snapshot,wifi_profile1:'new,0,0,3,newssid,OPEN,NONE,0,1',wifi_profile_num:'2'}
  await assert.rejects(()=>svc.saveProfile(snapshot,profile),/已改变/)
  current={...snapshot}; delete current.wifi_profile5
  await assert.rejects(()=>svc.saveProfile(snapshot,profile),/完整/)
  assert.equal(writes,0)
})
