import { test } from 'node:test'
import assert from 'node:assert/strict'
globalThis.location={search:''}
const { createMessagingApi, encodeMessage, decodeMessage, encodeType, validateSms }=await import('../src/messaging.js')
test('disabled capabilities prevent both reads and writes',async()=>{
  let calls=0
  const m=createMessagingApi({sms:false,ussd:false,phonebook:false,stk:false},{query:()=>{calls++},write:()=>{calls++}})
  for(const fn of [()=>m.smsList(),()=>m.smsSend('123','hello'),()=>m.ussd('ussd_send','*100#'),()=>m.contacts(),()=>m.stkRead()]) await assert.rejects(async()=>fn(),/未启用/)
  assert.equal(calls,0)
})
test('sms sends stock fields and waits for matching asynchronous completion',async()=>{
  const calls=[]
  const m=createMessagingApi({sms:true},{write:async x=>(calls.push(x),{result:'success'}),query:async(cmd,params)=>(calls.push({cmd,...params}),{sms_cmd_status_result:'3'})})
  await m.smsSend('123','你好')
  assert.equal(calls[0].goformId,'SEND_SMS'); assert.equal(calls[0].Number,'123');assert.equal(calls[0].MessageBody,'4F60597D');assert.equal(calls[0].encode_type,'UNICODE'); assert.deepEqual(calls[1],{cmd:'sms_cmd_status_info',sms_cmd:4})
})
test('USSD and phonebook preserve stock command and paging parameters',async()=>{
  const calls=[]
  const m=createMessagingApi({ussd:true,phonebook:true},{write:async x=>(calls.push(x),{result:'success'}),query:async(cmd,params)=>(calls.push({cmd,...params}),cmd==='ussd_write_flag'?{ussd_write_flag:'16'}:cmd==='ussd_data_info'?{ussd_data:'0041'}:{pbm_data:[]})})
  await m.ussd('ussd_send','*100#');assert.deepEqual(calls[0],{goformId:'USSD_PROCESS',USSD_operator:'ussd_send',USSD_send_number:'*100#'});assert.equal(calls[2].cmd,'ussd_data_info')
  await m.contacts();assert.deepEqual(calls[3],{cmd:'pbm_data_total',mem_store:2,page:0,data_per_page:500,orderBy:'name',isAsc:true})
})
test('factory text codec supports ASCII and Chinese',()=>{assert.equal(encodeMessage('A中'),'00414E2D');assert.equal(decodeMessage('00414E2D'),'A中');assert.equal(encodeType('Hello'),'GSM7_default');assert.equal(encodeType('中文'),'UNICODE')})
test('unsafe surrogate characters and overlong segmented SMS are rejected before any write', async()=>{
  let writes=0
  const m=createMessagingApi({sms:true},{write:()=>{writes++;return {result:'success'}}})
  for (const text of ['a😀b','a\ud800b','中'.repeat(336),'^'.repeat(383)]) await assert.rejects(async()=>m.smsSend('123',text))
  assert.equal(writes,0)
  assert.doesNotThrow(()=>validateSms('中'.repeat(335)))
  assert.doesNotThrow(()=>validateSms('^'.repeat(382)))
})
test('asynchronous SMS and phonebook failure flags are not reported as success',async()=>{
  const m=createMessagingApi({sms:true,phonebook:true},{write:async()=>({result:'success'}),query:async cmd=>cmd==='sms_cmd_status_info'?{sms_cmd_status_result:'2'}:{pbm_write_flag:'7'}})
  await assert.rejects(()=>m.smsSave(['123'],'内容'),/操作失败/)
  await assert.rejects(()=>m.contactSave({name:'张三',number:'123',location:'1'}),/操作失败/)
})
