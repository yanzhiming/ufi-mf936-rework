import { test } from 'node:test'
import assert from 'node:assert/strict'
import { countries, channelsForCountry } from '../src/wifi-channels.js'

test('stock country groups use expected 2.4 GHz channel lists', () => {
  for (const country of ['CN', 'JP', 'DE', 'NZ']) assert.equal(channelsForCountry(country).at(-1), '13')
  for (const country of ['US', 'CA', 'TW', 'NONE']) assert.equal(channelsForCountry(country).at(-1), '11')
  assert.equal(countries.includes('EU'), false)
  assert.equal(countries.includes('CN'), true)
})
