/* Factory service.js mappings. Capabilities are a fixed firmware snapshot, not
 * toggles. Do not make calls when the corresponding factory flag is disabled. */
import { capabilities } from './capabilities.js'
const must = (feature) => { if (!capabilities[feature]) throw new Error('当前固件配置未启用此功能，请先重新核对硬件与固件能力') }
const expectSuccess = r => { if (r?.result !== 'success') throw new Error(r?.result === 'no_sdcard' ? '设备没有检测到 SD 卡' : '设备没有确认操作成功'); return r }
const cleanPath = path => /^\/mmc2(?:\/[^/]+)*\/?$/.test(path) && !path.includes('..') && !/[\x00-\x1f*]/.test(path)
const timestamp = (localUnix=true) => { const d=new Date(), pad=n=>String(n).padStart(2,'0');return {path_SD_CARD_time:`${d.getFullYear()}-${pad(d.getMonth()+1)}-${pad(d.getDate())} ${pad(d.getHours())}:${pad(d.getMinutes())}:${pad(d.getSeconds())}`,path_SD_CARD_time_unix:String(Math.round((d.getTime()-(localUnix?d.getTimezoneOffset()*60000:0))/1000))} }
export function parseAccessPoints(j) {
  return [j.EX_APLIST, j.EX_APLIST1].flatMap(s => String(s || '').split(';')).filter(Boolean).map(line => {
    const [provider, status, ssid, signal, channel, auth, encryption] = line.split(',')
    return { provider, status, ssid, signal, channel, auth, encryption }
  }).filter(x => x.ssid)
}
const profileKeys = ['wifi_profile','wifi_profile1','wifi_profile2','wifi_profile3','wifi_profile4','wifi_profile5']
const profileCommands = [...profileKeys, 'wifi_profile_num'].join(',')
export function parseStationProfiles(j) {
  if (!j || profileKeys.some(k => typeof j[k] !== 'string') || !/^\d+$/.test(String(j.wifi_profile_num ?? ''))) throw new Error('设备未返回完整热点配置，已取消操作')
  const result = []
  for (const key of profileKeys) {
    const rows = j[key].split(';')
    if (rows.at(-1) === '') rows.pop()
    if (rows.length > 5 || rows.some(v => !v)) throw new Error('设备热点配置格式不完整，已取消操作')
    for (const row of rows) {
      const a = row.split(',')
      if (a.length !== 9 || !a[0] || !a[4]) throw new Error('设备热点配置格式无效，已取消操作')
      result.push({name:a[0],provider:a[1],status:a[2],signal:a[3],ssid:a[4],auth:a[5],encryption:a[6],password:a[7] === '0' ? '' : a[7],keyID:a[8]})
    }
  }
  if (result.length !== Number(j.wifi_profile_num) || result.length > 10 || new Set(result.map(x => x.name)).size !== result.length) throw new Error('设备热点配置数量不一致，已取消操作')
  return result
}
const sameSnapshot = (a,b) => [...profileKeys,'wifi_profile_num'].every(k => String(a[k]) === String(b[k]))
async function stationWriteGuard(api) {
  const j = await api.status('wifi_cur_state,WscModeOption,wifi_dfs_status')
  if (String(j.wifi_cur_state) !== '1' || j.WscModeOption == null || j.WscModeOption === '') throw new Error('无线电或 WPS 状态不可用，已取消操作')
  if (String(j.WscModeOption) === '1') throw new Error('WPS 开启时不能修改中继设置')
  if (String(j.wifi_dfs_status) === '1') throw new Error('设备正在进行雷达扫描，请稍后重试')
}
async function verifyProfileSnapshot(api, snapshot) {
  parseStationProfiles(snapshot)
  const current = await api.status(profileCommands)
  parseStationProfiles(current)
  if (!sameSnapshot(current, snapshot)) throw new Error('热点配置已改变，请重新读取后再操作')
  return parseStationProfiles(current)
}
export const storageApi = api => ({
  async sd() { must('sd'); return api.status('sdcard_mode_option,sd_card_state,HTTP_SHARE_STATUS,HTTP_SHARE_CARD_USER,HTTP_SHARE_WR_AUTH,HTTP_SHARE_FILE') },
  async setSdMode(mode) { must('sd'); if(!['http_share_mode','usb_mode'].includes(mode))throw new Error('SD 卡模式无效');return expectSuccess(await api.write({ goformId:'HTTPSHARE_MODE_SET', mode_set:mode })) },
  async setSharing(status, access, path) { must('sd'); if (!cleanPath(path) || !['Enabled','Disabled'].includes(status) || !['readWrite','readOnly'].includes(access)) throw new Error('共享设置无效'); return expectSuccess(await api.write({ goformId:'HTTPSHARE_AUTH_SET',HTTP_SHARE_STATUS:status,HTTP_SHARE_WR_AUTH:access,HTTP_SHARE_FILE:path })) },
  async files(path, page=1) { must('sd'); if (!cleanPath(path) || !Number.isInteger(page) || page < 1) throw new Error('目录或页码无效'); const r=await api.write({goformId:'HTTPSHARE_ENTERFOLD',path_SD_CARD:path,indexPage:String(page)}); if (r?.result==='no_sdcard' || r?.result==='failure' || !r?.result || typeof r.result!=='object') throw new Error('无法读取 SD 文件列表'); return r.result },
  async createFolder(path) { must('sd'); if (!cleanPath(path) || path==='/mmc2') throw new Error('目录无效');const exists=await api.write({goformId:'GOFORM_HTTPSHARE_CHECK_FILE',path_SD_CARD:path});if(exists?.result!=='noexist')throw new Error('目录已存在或设备未确认');return expectSuccess(await api.write({goformId:'HTTPSHARE_NEW',path_SD_CARD:path,...timestamp()})) },
  async rename(path,oldName,newName) { must('sd'); const oldPath=path.replace(/\/$/,'')+'/'+oldName, newPath=path.replace(/\/$/,'')+'/'+newName;if(!cleanPath(path)||!oldName||!newName||/[/*]/.test(oldName+newName)||!cleanPath(oldPath)||!cleanPath(newPath))throw new Error('文件名无效');const exists=await api.write({goformId:'GOFORM_HTTPSHARE_CHECK_FILE',path_SD_CARD:newPath});if(exists?.result!=='noexist')throw new Error('目标名称已存在或设备未确认');return expectSuccess(await api.write({goformId:'HTTPSHARE_FILE_RENAME',path_SD_CARD:path,OLD_NAME_SD_CARD:oldPath,NEW_NAME_SD_CARD:newPath,...timestamp()})) },
  async remove(path,name) { must('sd');if(!cleanPath(path)||!name||/[/*]/.test(name)||name==='.'||name==='..')throw new Error('文件名无效');return expectSuccess(await api.write({goformId:'HTTPSHARE_DEL',path_SD_CARD:path,name_SD_CARD:name+'*',...timestamp(false)})) },
  async upload(path,file) { must('sd');if(!file || !cleanPath(path) || path.length>=200 || /[+:*?<>"'\\|#&`~%]/.test(path))throw new Error('文件路径含不支持的字符或过长');const exists=await api.write({goformId:'GOFORM_HTTPSHARE_CHECK_FILE',path_SD_CARD:path});if(exists?.result!=='noexist')throw new Error('目标已存在或设备未确认文件状态');if(typeof api.storageUpload!=='function')throw new Error('控制服务未提供文件上传接口');return api.storageUpload(path,file) },
  async download(path) { must('sd');if(!cleanPath(path) || path.length>=200 || /[+:*?<>"'\\|#&`~%]/.test(path))throw new Error('文件路径含不支持的字符或过长');if(typeof api.storageDownload!=='function')throw new Error('控制服务未提供文件下载接口');return api.storageDownload(path) },
  async dlna() { must('dlna'); return api.status('dlna_language,dlna_name,dlna_share_audio,dlna_share_video,dlna_share_image,dlna_scan_state,sd_card_state,sdcard_mode_option,dlna_rescan_end') },
  async setDlna(d) { must('dlna');if(!d.dlna_language||!d.dlna_name||[d.dlna_share_audio,d.dlna_share_video,d.dlna_share_image].some(x=>!['on','off'].includes(x)))throw new Error('媒体共享设置不完整');expectSuccess(await api.write({goformId:'DLNA_SETTINGS',dlna_language:d.dlna_language,dlna_name:d.dlna_name,dlna_share_audio:d.dlna_share_audio,dlna_share_video:d.dlna_share_video,dlna_share_image:d.dlna_share_image})); return api.pollFlag('dlna_rescan_end', j => String(j.dlna_rescan_end)==='1', {interval:2000,timeout:120000}) },
  async rescanDlna() { must('dlna'); expectSuccess(await api.write({goformId:'DLNA_RESCAN'})); return api.pollFlag('dlna_rescan_end', j => String(j.dlna_rescan_end)==='1', {interval:2000,timeout:120000}) },
  async station() { must('apStation'); return api.status('wifi_sta_connection,ap_station_mode') },
  async setStation(enabled, mode) { must('apStation'); await stationWriteGuard(api); return expectSuccess(await api.write({goformId:'WIFI_STA_CONTROL',wifi_sta_connection:enabled,ap_station_mode:mode})) },
  async scan() { must('apStation'); await stationWriteGuard(api); expectSuccess(await api.write({goformId:'WLAN_SET_STA_REFRESH'})); const j=await api.pollFlag('scan_finish,EX_APLIST,EX_APLIST1', x=>String(x.scan_finish)==='1',{interval:2000,timeout:120000}); return parseAccessPoints(j) },
  async profiles() { must('apStation'); const j = await api.status(profileCommands); parseStationProfiles(j); return j },
  async saveProfile(snapshot, p) { must('apStation'); await stationWriteGuard(api); const profiles=await verifyProfileSnapshot(api,snapshot); if (!p.name || !p.ssid || [p.name,p.ssid,p.auth,p.encryption,p.password,p.keyID,p.provider,p.signal].some(x => /[,;]/.test(String(x ?? ''))) || profiles.some(x => x.name === p.name || x.ssid === p.ssid) || profiles.length >= 10) throw new Error('热点名称或 SSID 重复、包含分隔字符或已达 10 项上限'); const all=[p,...profiles]; const encode=x=>[x.name,x.provider||'0',x.status||'0',x.signal||'0',x.ssid,x.auth,x.encryption,x.password||'0',x.keyID||'1'].join(','); const body={goformId:'WIFI_SPOT_PROFILE_UPDATE',wifi_profile_num:String(all.length),wifi_update_profile:'',action:'add'};for(let i=0;i<6;i++)body[i?'wifi_profile'+i:'wifi_profile']=all.slice(i*5,i*5+5).map(encode).join(';');return expectSuccess(await api.write(body)) },
  async updateProfile(snapshot, oldName, replacement) { must('apStation'); await stationWriteGuard(api); const profiles=await verifyProfileSnapshot(api,snapshot);const old=profiles.find(x=>x.name===oldName);if(!old||profiles.filter(x=>x.name===oldName).length!==1)throw new Error('热点不存在或名称重复');if(replacement&&(!replacement.name||!replacement.ssid||profiles.some(x=>(x.name===replacement.name || x.ssid===replacement.ssid)&&x.name!==oldName)||Object.values(replacement).some(x=>/[,;]/.test(String(x??'')))))throw new Error('热点名称、SSID 或字段无效');const encode=x=>[x.name,x.provider||'0',x.status||'0',x.signal||'0',x.ssid,x.auth,x.encryption,x.password||'0',x.keyID||'1'].join(',');const all=replacement?profiles.map(x=>x.name===oldName?replacement:x):profiles.filter(x=>x.name!==oldName);const body={goformId:'WIFI_SPOT_PROFILE_UPDATE',wifi_profile_num:String(all.length),wifi_update_profile:encode(replacement||old),action:replacement?'modify':'delete'};for(let i=0;i<6;i++)body[i?'wifi_profile'+i:'wifi_profile']=all.slice(i*5,i*5+5).map(encode).join(';');return expectSuccess(await api.write(body)) },
  async connect(profile) { must('apStation'); await stationWriteGuard(api); return expectSuccess(await api.write({goformId:'WLAN_SET_STA_CON',EX_SSID1:profile.ssid,EX_AuthMode:profile.auth,EX_EncrypType:profile.encryption,EX_DefaultKeyID:profile.keyID,EX_WEPKEY:profile.password,EX_WPAPSK1:profile.password,EX_wifi_profile:profile.name})) },
  async disconnect() { must('apStation'); await stationWriteGuard(api); return expectSuccess(await api.write({goformId:'WLAN_SET_STA_DISCON'})) }
})
