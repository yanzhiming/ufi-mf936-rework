import { test } from 'node:test'
import assert from 'node:assert/strict'
const { groupConversations, statRole, validateAtSmsText, formatAtDate } = await import('../src/chat.js')

test('AT stat 前缀决定方向:REC 收件,STO UNSENT 草稿,其余发件', () => {
  assert.equal(statRole('REC UNREAD'), 'in')
  assert.equal(statRole('REC READ'), 'in')
  assert.equal(statRole('STO SENT'), 'out')
  assert.equal(statRole('STO UNSENT'), 'draft')
  assert.equal(statRole(''), 'out')
  assert.equal(statRole(undefined), 'out')
})

test('按号码分组、会话内升序、会话按最新倒序、未读计数正确', () => {
  const list = groupConversations([
    { index: 5, stat: 'REC UNREAD', addr: '+8610086', text: '最新一条', date: '26/11/03,10:00:00+32' },
    { index: 2, stat: 'REC READ', addr: '+8610086', text: '早的', date: '26/11/01,09:00:00+32' },
    { index: 3, stat: 'STO SENT', addr: '10086', text: '发给另一号码', date: '26/11/02,08:00:00+32' }
  ])
  assert.equal(list.length, 2)
  // "+8610086" 与 "10086" 是不同 addr:原样分组,不做归一
  const first = list[0]
  assert.equal(first.addr, '+8610086')
  assert.equal(first.unread, 1)
  assert.deepEqual(first.messages.map(m => m.index), [2, 5])
  assert.equal(first.lastText, '最新一条')
  assert.equal(first.messages[0].role, 'in')
  assert.equal(list[1].addr, '10086')
  assert.equal(list[1].messages[0].role, 'out')
})

test('非法与无号码条目被跳过,空输入返回空数组', () => {
  assert.deepEqual(groupConversations([]), [])
  assert.deepEqual(groupConversations(undefined), [])
  assert.deepEqual(groupConversations([{ index: 1, stat: 'REC READ', addr: '', text: 'x' }]), [])
  assert.deepEqual(groupConversations([{ stat: 'REC READ', addr: '10086', text: 'x' }]), [])
})

test('发送校验:拒绝空内容、代理对与超长,70 码元通过', () => {
  assert.throws(() => validateAtSmsText(''), /请输入/)
  assert.throws(() => validateAtSmsText('   '), /请输入/)
  assert.throws(() => validateAtSmsText('a😀b'), /BMP/)
  assert.throws(() => validateAtSmsText('中'.repeat(71)), /70/)
  assert.doesNotThrow(() => validateAtSmsText('中'.repeat(70)))
  assert.doesNotThrow(() => validateAtSmsText('a'.repeat(70)))
})

test('AT 日期格式化为 MM-DD HH:MM,异常输入原样返回', () => {
  assert.equal(formatAtDate('26/11/03,10:00:00+32'), '11-03 10:00')
  assert.equal(formatAtDate('26/11/03,10:00+32'), '11-03 10:00')
  assert.equal(formatAtDate(''), '')
  assert.equal(formatAtDate('刚刚'), '刚刚')
  assert.equal(formatAtDate(undefined), '')
})

test('仅本页发送过短信的号码仍可从会话列表访问', async () => {
  const { mergeLocalConversations } = await import('../src/chat.js')
  const conversations = mergeLocalConversations(
    [{index: 1, addr: '10086', stat: 'REC READ', text: '收到'}],
    [{addr:'10010', text:'发送内容', key:'p1'}, {addr:'10086',text:'回复',key:'p2'}]
  )
  assert.equal(conversations.length, 2)
  assert.equal(conversations.find(c => c.addr === '10010').lastText, '发送内容')
  assert.equal(conversations.find(c => c.addr === '10086').lastText, '回复')
  assert.equal(conversations.find(c => c.addr === '10086').messages[0].text, '收到')
})

import { atDateToMs } from '../src/chat.js'
import { readFileSync } from 'node:fs'

test('atDateToMs 解析 AT 时间与 1/4 小时时区偏移', () => {
  /* "26/11/03,10:00:00+32" = 2026-11-03 10:00 UTC+8 */
  assert.equal(atDateToMs('26/11/03,10:00:00+32'), Date.UTC(2026, 10, 3, 10, 0, 0) - 8 * 3600e3)
  assert.equal(atDateToMs('26/11/03,10:00+32'), Date.UTC(2026, 10, 3, 10, 0, 0) - 8 * 3600e3)
  assert.equal(atDateToMs('26/11/03,10:00:00-08'), Date.UTC(2026, 10, 3, 10, 0, 0) + 2 * 3600e3)
  assert.equal(atDateToMs(''), null)
  assert.equal(atDateToMs('刚刚'), null)
  assert.equal(atDateToMs(undefined), null)
})

test('会话内消息按可信时间排序，回复不再排在本页发送消息之前（P3）', async () => {
  const { mergeLocalConversations } = await import('../src/chat.js')
  const tSend = Date.UTC(2026, 10, 3, 12, 0, 0) - 8 * 3600e3  /* 12:00 UTC+8 的绝对时刻 */
  const conversations = mergeLocalConversations(
    /* 设备存储:先前收到的消息(10:00) + 之后收到的回复(12:05) */
    [
      { index: 1, stat: 'REC READ', addr: '10086', text: '早的', date: '26/11/03,10:00:00+32' },
      { index: 7, stat: 'REC UNREAD', addr: '10086', text: '回复', date: '26/11/03,12:05:00+32' }
    ],
    /* 本页 12:00 发送的消息 */
    [{ addr: '10086', text: '我发的', key: 'p1', ts: tSend, pending: true }]
  )
  const msgs = conversations[0].messages.map(m => m.text)
  assert.deepEqual(msgs, ['早的', '我发的', '回复'], '回复排在本地发送消息之后')
  assert.equal(conversations[0].lastText, '回复')
})

test('无日期的设备消息保持存储序在最前，且排序为稳定', async () => {
  const { mergeLocalConversations } = await import('../src/chat.js')
  const conversations = mergeLocalConversations(
    [{ index: 3, stat: 'REC READ', addr: '10010', text: '无日期' }],
    [{ addr: '10010', text: '本地', key: 'p2', pending: true }]
  )
  assert.deepEqual(conversations[0].messages.map(m => m.text), ['无日期', '本地'])
})

test('Messaging.vue 使用合并排序消息并携带身份删除（P2 #17）', () => {
  const source = readFileSync(new URL('../src/views/Messaging.vue', import.meta.url), 'utf8')
  assert.ok(source.includes('await api.smsDelete(m.index,m.addr,m.text)'), '删除携带号码与正文')
  assert.ok(!source.includes('return [...(c?.messages||[]),...mine]'), '不再把本地气泡固定追加在末尾')
  assert.ok(source.includes("bubble.state='unknown'"), '发送结果未知保留气泡')
})
