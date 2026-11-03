import { test } from 'node:test'
import assert from 'node:assert/strict'
import { isStorageDownloadTicket } from '../src/download-ticket.js'
test('only a same-origin short-lived download ticket can start a file navigation', () => {
  const good='/api/sd/file?ticket='+'a'.repeat(64)
  assert.equal(isStorageDownloadTicket(good),true)
  for(const bad of ['https://example.com'+good,good+'&extra=x','/api/sd/file?ticket=abc','//attacker/'+good,null]) assert.equal(isStorageDownloadTicket(bad),false)
})
