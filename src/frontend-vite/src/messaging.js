// MF936 service.js / util.js codec and messaging actions. The capability guard
// applies inside the transport wrapper as well as to the visible controls.
import { api } from './api.js'
import { capabilities } from './capabilities.js'
const gsmChars = new Set(Array.from('\n\f\r !"#$%&\'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_abcdefghijklmnopqrstuvwxyz{|}~\u00a0¡£¤¥§¿ÄÅÆÇÉÑÖØÜßàäåæèéìñòöøùüΓΔΘΛΞΠΣΦΨΩ€'))
// The stock decoder consumes four hex digits at a time. Its encoder emits a
// variable-width code point for surrogate pairs, so those cannot round-trip.
export function encodeMessage(s) {
  if (typeof s !== 'string' || /[\uD800-\uDFFF]/.test(s)) throw Error('设备编码不支持表情或其他非 BMP 字符')
  return Array.from(s, c => c.charCodeAt(0).toString(16).toUpperCase().padStart(4,'0')).join('')
}
export function decodeMessage(s) { return String(s || '').replace(/([a-fA-F0-9]{1,4})/g, part => ['0009','0000'].includes(part.toUpperCase()) ? '' : String.fromCharCode(parseInt(part,16))) }
export function encodeType(s) { return Array.from(s).every(c => gsmChars.has(c)) ? 'GSM7_default' : 'UNICODE' }
export function validateSms(message) {
  encodeMessage(message)
  if (!message) throw Error('请输入短信内容')
  const gsm = encodeType(message) === 'GSM7_default'
  const extension = new Set(Array.from('{}[]~\\^€|'))
  const length = message.length + (gsm ? Array.from(message).filter(c => extension.has(c)).length : 0)
  const count = gsm ? (length > 160 ? Math.ceil(length / 153) : 1) : (length > 70 ? Math.ceil(length / 67) : 1)
  if (count > 5) throw Error('短信不能超过 5 条分段')
}
export function smsTime(d = new Date()) { const p = x => String(x).padStart(2,'0'), zone = -d.getTimezoneOffset()/60; return `${String(d.getFullYear()).slice(-2)};${p(d.getMonth()+1)};${p(d.getDate())};${p(d.getHours())};${p(d.getMinutes())};${p(d.getSeconds())};${zone>=0?'+':''}${zone}` }
const ids = list => { if (!list.length || list.some(x => !/^\d+$/.test(String(x)))) throw Error('无效的记录编号'); return list.map(String) }
const check = r => { if (r?.result !== 'success') throw Error('设备未确认请求') }
const delay = ms => new Promise(r=>setTimeout(r,ms))
export function createMessagingApi(caps = capabilities, transport = api) {
  const requireCap = name => { if (caps[name] !== true) throw Error('当前固件未启用此功能') }
  const read = (name,cmd,params={}) => { requireCap(name); return transport.query(cmd,params) }
  const write = (name,payload) => { requireCap(name); return transport.write(payload) }
  async function poll(name,cmd,field,success,fail,params={}) {
    for (let i=0;i<60;i++) { const j=await read(name,cmd,params); const v=String(j[field] ?? ''); if(success.includes(v)) return j; if(fail.includes(v)) throw Error('设备报告操作失败（'+v+'）'); await delay(1000) }
    throw Error('等待设备状态超时')
  }
  async function smsOp(payload,cmd) { check(await write('sms',payload)); if(cmd===4) await delay(1000); await poll('sms','sms_cmd_status_info','sms_cmd_status_result',['3'],['2'],{sms_cmd:cmd}) }
  async function pbmOp(payload) { check(await write('phonebook',payload)); await poll('phonebook','pbm_write_flag','pbm_write_flag',['0'],['6','7','8','9','10','11','14']) }
  async function ussdOp(operator,input='') {
    requireCap('ussd')
    if (operator !== 'ussd_cancel' && (typeof input !== 'string' || !input.trim())) throw Error('请输入 USSD 内容')
    const p={goformId:'USSD_PROCESS',USSD_operator:operator}
    if(operator==='ussd_send') p.USSD_send_number=input
    else if(operator==='ussd_reply') p.USSD_reply_number=input
    else if(operator!=='ussd_cancel') throw Error('无效操作')
    check(await write('ussd',p))
    const result=await poll('ussd','ussd_write_flag','ussd_write_flag',operator==='ussd_cancel'?['13']:['16'],['1','2','3','4','10','41','99','unknown'])
    return operator==='ussd_cancel'?result:read('ussd','ussd_data_info')
  }
  return {
    smsList:()=>read('sms','sms_data_total',{page:0,data_per_page:500,mem_store:1,tags:10,order_by:'order by id desc'}),
    smsSend:(number,message)=>{requireCap('sms');validateSms(message);if(!/^\+?[0-9*#]{1,32}$/.test(number))throw Error('短信号码无效');return smsOp({goformId:'SEND_SMS',Number:number,sms_time:smsTime(),MessageBody:encodeMessage(message),ID:'-1',encode_type:encodeType(message)},4)},
    smsSave:(numbers,message)=>{requireCap('sms');validateSms(message);if(!Array.isArray(numbers)||!numbers.length||numbers.length>5||numbers.some(n=>!/^\+?[0-9*#]{1,32}$/.test(n)))throw Error('短信号码无效');return smsOp({goformId:'SAVE_SMS',SMSMessage:encodeMessage(message),SMSNumber:numbers.join(';')+';',Index:'-1',encode_type:encodeType(message),sms_time:smsTime(),draft_group_id:numbers.length>1?String(Date.now()):''},5)},
    smsDelete:list=>smsOp({goformId:'DELETE_SMS',msg_id:ids(list).join(';')+';'},6),
    smsDeleteAll:async()=>{check(await write('sms',{goformId:'ALL_DELETE_SMS',which_cgi:'native_inbox'}));await poll('sms','sms_cmd_status_info','sms_cmd_status_info',['3'],['2'])},
    smsRead:async list=>check(await write('sms',{goformId:'SET_MSG_READ',msg_id:ids(list).join(';')+';',tag:'0'})),
    ussd:ussdOp,
    contacts:()=>read('phonebook','pbm_data_total',{mem_store:2,page:0,data_per_page:500,orderBy:'name',isAsc:true}),
    capacity:place=>read('phonebook','pbm_capacity_info',{pbm_location:place==='sim'?'pbm_sim':'pbm_native'}),
    contactSave:c=>{ requireCap('phonebook');const location=String(c.location); if(!['0','1'].includes(location)) throw Error('无效的存储位置');if(typeof c.name!=='string'||!c.name.trim()||!/^\+?[0-9*#]{1,32}$/.test(c.number)||!/^(-1|\d+)$/.test(String(c.index??-1)))throw Error('联系人信息无效');const p={goformId:'PBM_CONTACT_ADD',location,name:encodeMessage(c.name),mobilephone_num:c.number}; if(location==='1') Object.assign(p,{add_index_pc:String(c.index??-1),homephone_num:c.home||'',officephone_num:c.office||'',email:encodeMessage(c.email||''),groupchoose:c.group||'common'}); else p.edit_index=String(c.index??-1); return pbmOp(p) },
    contactDelete:list=>pbmOp({goformId:'PBM_CONTACT_DEL',del_option:'delete_num',delete_id:ids(list).join(',')}),
    stkRead:async()=>{for(let i=0;i<60;i++){const flag=await read('stk','stk_write_flag');const [state,menu]=await Promise.all([read('stk','stk'),read('stk','stk_menu')]);const j={...flag,...state,...menu};const value=String(flag.stk_write_flag ?? '');if(value!=='9' && !(value==='2' && (!state.stk || /:#?$/.test(String(state.stk)))))return j;await delay(1000)}throw Error('等待 SIM 菜单超时')},
    stkAction:async(operator,item='',content='',type='')=>{if(!['stk_menu','stk_menu_item','stk_text','stk_back','stk_exit','stk_get_input'].includes(operator)) throw Error('无效操作');const payload={goformId:'STK_PROCESS',operator}; if(item!=='') payload.item_no=String(item);if(content!=='') payload.stk_content=content;if(type!=='')payload.stk_encode_type=String(type);check(await write('stk',payload));return read('stk','stk_write_flag')}
  }
}
export const messaging = createMessagingApi()
