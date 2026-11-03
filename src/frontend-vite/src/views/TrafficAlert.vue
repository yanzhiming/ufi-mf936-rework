<script setup>
import { ref, computed, onMounted } from 'vue'
import { NButton, NCard, NForm, NFormItem, NInput, NProgress, NSelect, NSpace, NSwitch, useMessage } from 'naive-ui'
import { api, MOCK } from '../api'
import { fmtSize } from '../store'
import { classifyMonthly, usageUnknown } from '../traffic'

const message = useMessage(), busy = ref(false), loaded = ref(false)
const form = ref({ enabled: '0', mode: 'data', amount: '1', scale: '1024', percent: '80' })
/* 缺失/无效的月流量保留为未知（null），不再显示为 0（#19） */
const monthly = ref({ tx: null, rx: null, time: null })
const modes = [{ label: '流量', value: 'data' }, { label: '时长', value: 'time' }]
const units = [{ label: 'MB', value: '1' }, { label: 'GB', value: '1024' }, { label: 'TB', value: '1048576' }]
const load = async () => {
  try {
    const j = MOCK ? { data_volume_limit_switch: '1', data_volume_limit_unit: 'data', data_volume_limit_size: '20_1024', data_volume_alert_percent: '80', monthly_tx_bytes: 3435973837, monthly_rx_bytes: 13743895347, monthly_time: 3600 } : await api.status('data_volume_limit_switch,data_volume_limit_size,data_volume_alert_percent,data_volume_limit_unit,monthly_rx_bytes,monthly_tx_bytes,monthly_time')
    if (!['0', '1'].includes(String(j.data_volume_limit_switch))) throw new Error('设备返回了未知的限额开关状态')
    if (j.data_volume_limit_switch === '1' && !['data', 'time'].includes(j.data_volume_limit_unit)) throw new Error('设备返回了未知的限额类型')
    const mode = j.data_volume_limit_unit === 'time' ? 'time' : 'data'
    const [amount, scale] = String(j.data_volume_limit_size || '1_1024').split('_')
    form.value = { enabled: j.data_volume_limit_switch || '0', mode, amount, scale: scale || '1024', percent: String(j.data_volume_alert_percent ?? '80') }
    monthly.value = classifyMonthly(j)
    loaded.value = true
    return true
  } catch (e) { message.error(e.message || '读取流量提醒设置失败'); return false }
}
const validAmount = v => /^(?:\d+)(?:\.\d{1,2})?$/.test(v) && Number(v) >= 1 && Number(v) <= 10000
const save = async () => {
  if (!loaded.value) return message.error('尚未读取到设备设置')
  const f = { ...form.value }
  if (!['0', '1'].includes(f.enabled) || !['data', 'time'].includes(f.mode) || (f.enabled === '1' && f.mode === 'data' && !units.some(unit => unit.value === f.scale))) return message.error('限额设置无效，请重新读取设备配置')
  if (f.enabled === '1' && (!validAmount(f.amount) || !/^(?:[1-9]\d?|100)$/.test(f.percent))) return message.error('额度须为 1–10000（最多两位小数），提醒比例须为 1–100 的整数')
  if (MOCK) return message.success('演示模式：未写入设备')
  busy.value = true
  try {
    const size = f.mode === 'data' ? `${f.amount}_${f.scale}` : f.amount
    const params = { goformId: 'DATA_LIMIT_SETTING', data_volume_limit_switch: f.enabled }
    if (f.enabled === '1') Object.assign(params, { data_volume_limit_unit: f.mode, data_volume_limit_size: size, data_volume_alert_percent: f.percent })
    const result = await api.write(params)
    if (result?.result !== 'success') throw new Error('设备未接受流量提醒设置')
    if (!await load()) return
    const actual = form.value
    const matched = actual.enabled === f.enabled && (f.enabled !== '1' || (actual.mode === f.mode && Number(actual.amount) === Number(f.amount) && (f.mode !== 'data' || actual.scale === f.scale) && Number(actual.percent) === Number(f.percent)))
    if (matched) message.success('设置已保存并回读确认'); else message.warning('设备读回值与设置不一致，请核对')
  } catch (e) { message.error(e.message || '操作失败') } finally { busy.value = false }
}
const unknown = computed(() => usageUnknown(monthly.value, form.value.mode))
const used = computed(() => unknown.value ? null : (form.value.mode === 'data' ? monthly.value.tx + monthly.value.rx : monthly.value.time))
const limit = computed(() => Number(form.value.amount) * (form.value.mode === 'data' ? Number(form.value.scale) * 1048576 : 3600))
const pct = computed(() => (used.value != null && limit.value > 0) ? Math.min(100, Math.round(used.value / limit.value * 100)) : null)
onMounted(load)
</script>
<template>
  <n-space vertical :size="12">
    <n-card title="流量提醒设置"><n-form label-placement="top">
      <n-form-item label="提醒开关"><n-switch v-model:value="form.enabled" checked-value="1" unchecked-value="0" :disabled="busy" /></n-form-item>
      <template v-if="form.enabled === '1'">
        <n-form-item label="套餐类型"><n-select v-model:value="form.mode" :options="modes" /></n-form-item>
        <n-form-item :label="form.mode === 'data' ? '套餐额度' : '套餐时长（小时）'"><n-input v-model:value="form.amount" placeholder="1–10000，最多两位小数" /></n-form-item>
        <n-form-item v-if="form.mode === 'data'" label="单位"><n-select v-model:value="form.scale" :options="units" /></n-form-item>
        <n-form-item label="提醒百分比"><n-input v-model:value="form.percent" placeholder="1–100" /></n-form-item>
      </template>
      <n-button type="primary" block :loading="busy" :disabled="!loaded" @click="save">保存</n-button>
    </n-form></n-card>
    <n-card title="本月用量"><template v-if="form.enabled === '1'"><template v-if="unknown"><p class="tip">设备未返回本月用量数据，用量未知；已暂停用量判断，不按低用量提示。</p></template><template v-else><n-progress type="line" :percentage="pct" indicator-placement="inside" :status="pct >= Number(form.percent) ? 'warning' : 'success'" /><p class="tip">已用 {{ form.mode === 'data' ? fmtSize(used) : (used / 3600).toFixed(2) + ' 小时' }} / {{ form.mode === 'data' ? fmtSize(limit) : form.amount + ' 小时' }} · 提醒线 {{ form.percent }}%</p></template></template><p v-else class="tip">未启用流量提醒</p></n-card>
  </n-space>
</template>
<style scoped>.tip{color:var(--dim);font-size:12px;margin-top:10px}</style>
