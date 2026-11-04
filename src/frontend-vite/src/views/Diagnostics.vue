<script setup>
import { computed, h, onMounted, onUnmounted, ref } from 'vue'
import { NAlert, NButton, NCard, NDataTable, NDescriptions, NDescriptionsItem, NGrid, NGi, NIcon, NProgress, NSelect, NSpace, NTabPane, NTabs, NTag, useMessage } from 'naive-ui'
import { CheckmarkCircleOutline, CloseCircleOutline, RefreshOutline, TerminalOutline } from '@vicons/ionicons5'
import { api, MOCK } from '../api'

const message = useMessage()
const data = ref(null), loading = ref(false), commandLoading = ref(false), error = ref('')
const command = ref('memory'), output = ref('')
const commands = [
  { label: '内存详情 · cat /proc/meminfo', value: 'memory' },
  { label: '存储空间 · df -k', value: 'storage' },
  { label: '进程列表 · ps', value: 'processes' },
  { label: '服务状态 · pidof', value: 'services' },
  { label: '网络接口 · ip addr', value: 'network' },
  { label: '运行时间与负载 · uptime', value: 'uptime' }
]
const pct = value => Math.max(0, Math.min(100, Number(value) || 0))
const progressStatus = value => value >= 90 ? 'error' : value >= 75 ? 'warning' : 'success'
const fmtBytes = value => {
  let n = Number(value) || 0
  for (const unit of ['B', 'KB', 'MB', 'GB']) { if (n < 1024 || unit === 'GB') return `${n.toFixed(unit === 'B' ? 0 : 1)} ${unit}`; n /= 1024 }
}
const fmtUptime = value => {
  const s = Number(value) || 0, d = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60)
  return `${d ? `${d} 天 ` : ''}${h} 小时 ${m} 分钟`
}
const processColumns = [
  { title: 'PID', key: 'pid', width: 80 }, { title: '进程', key: 'name', ellipsis: { tooltip: true } },
  { title: '状态', key: 'state', width: 90 }, { title: '内存占用', key: 'rss_kb', width: 120, render: row => `${(row.rss_kb / 1024).toFixed(1)} MB` }
]
async function load(quiet = false) {
  if (MOCK) { error.value = '演示模式下无法读取设备诊断'; return }
  loading.value = true
  try { data.value = await api.diagnostics(); error.value = '' }
  catch (e) { error.value = e.message || '读取诊断信息失败'; if (!quiet) message.error(error.value) }
  finally { loading.value = false }
}
async function runCommand() {
  commandLoading.value = true; output.value = ''
  try { const result = await api.diagnosticCommand(command.value); output.value = result.output || '(无输出)' }
  catch (e) { output.value = e.message || '指令执行失败'; message.error(output.value) }
  finally { commandLoading.value = false }
}
const timer = setInterval(() => { if (document.visibilityState === 'visible' && !loading.value) load(true) }, 60000)
onMounted(() => load())
onUnmounted(() => clearInterval(timer))
</script>

<template>
  <n-space vertical :size="14">
    <n-alert v-if="error" type="error" :show-icon="true">{{ error }}</n-alert>
    <n-tabs type="line" animated>
      <n-tab-pane name="resources" tab="资源状态">
        <n-space vertical :size="14">
          <n-grid class="resource-grid" :cols="2" :x-gap="14" :y-gap="14" responsive="screen" item-responsive>
            <n-gi span="2 m:1" class="resource-grid-item">
              <n-card title="内存与交换空间" size="small" class="resource-card" :segmented="{ content: true }">
                <template #header-extra><n-button quaternary circle :loading="loading" aria-label="刷新诊断" @click="load()"><template #icon><n-icon><RefreshOutline /></n-icon></template></n-button></template>
                <template v-if="data">
                  <div class="metric"><div><span>内存</span><strong>{{ (data.memory.used_kb / 1024).toFixed(1) }} / {{ (data.memory.total_kb / 1024).toFixed(1) }} MB</strong></div><n-progress type="line" :percentage="pct(data.memory.total_kb ? data.memory.used_kb * 100 / data.memory.total_kb : 0)" :status="progressStatus(data.memory.total_kb ? data.memory.used_kb * 100 / data.memory.total_kb : 0)" :show-indicator="false" /></div>
                  <div class="metric"><div><span>交换空间</span><strong>{{ ((data.memory.swap_total_kb - data.memory.swap_free_kb) / 1024).toFixed(1) }} / {{ (data.memory.swap_total_kb / 1024).toFixed(1) }} MB</strong></div><n-progress type="line" :percentage="pct(data.memory.swap_total_kb ? (data.memory.swap_total_kb - data.memory.swap_free_kb) * 100 / data.memory.swap_total_kb : 0)" :status="progressStatus(data.memory.swap_total_kb ? (data.memory.swap_total_kb - data.memory.swap_free_kb) * 100 / data.memory.swap_total_kb : 0)" :show-indicator="false" /></div>
                  <n-descriptions size="small" :column="2" bordered><n-descriptions-item :label="data.memory.available_estimated ? '估算可用内存' : '可用内存'">{{ (data.memory.available_kb / 1024).toFixed(1) }} MB</n-descriptions-item><n-descriptions-item label="空闲内存">{{ (data.memory.free_kb / 1024).toFixed(1) }} MB</n-descriptions-item></n-descriptions>
                  <small v-if="data.memory.available_estimated" class="memory-note">设备内核未提供 MemAvailable；估算值包含可回收缓存。</small>
                </template><n-alert v-else type="info" :show-icon="false">正在读取资源信息…</n-alert>
              </n-card>
            </n-gi>
            <n-gi span="2 m:1" class="resource-grid-item">
              <n-card title="CPU 性能与运行状态" size="small" class="resource-card cpu-card">
                <div v-if="data" class="cpu-summary">
                  <div class="cpu-heading"><strong>CPU 占用</strong><b>{{ data.cpu.usage_percent == null ? '采样中' : `${data.cpu.usage_percent}%` }}</b></div>
                  <n-progress type="line" :percentage="pct(data.cpu.usage_percent)" :status="progressStatus(data.cpu.usage_percent || 0)" :show-indicator="false" />
                  <n-descriptions size="small" :column="2" bordered>
                    <n-descriptions-item label="处理器">{{ data.cpu.model }}</n-descriptions-item>
                    <n-descriptions-item label="硬件平台">{{ data.cpu.hardware }}</n-descriptions-item>
                    <n-descriptions-item label="核心数">{{ data.cpu.cores }}</n-descriptions-item>
                    <n-descriptions-item label="当前 / 最高频率">{{ data.cpu.frequency_mhz == null ? '未提供' : `${data.cpu.frequency_mhz} / ${data.cpu.max_frequency_mhz ?? '—'} MHz` }}</n-descriptions-item>
                  </n-descriptions>
                </div>
                <n-space v-if="data" align="center" :size="18" wrap>
                  <span>运行时间 <strong>{{ fmtUptime(data.uptime_seconds) }}</strong></span><span>系统负载 <strong>{{ data.load }}</strong></span><span>进程数 <strong>{{ data.process_count }}</strong></span>
                </n-space><n-alert v-else type="info" :show-icon="false">等待诊断数据…</n-alert>
              </n-card>
            </n-gi>
            <n-gi span="2">
              <n-card title="存储空间" size="small" :segmented="{ content: true }">
                <template v-if="data">
                  <div class="storage-grid">
                    <div v-for="disk in data.storage" :key="disk.mount" class="storage-volume">
                      <div class="storage-heading"><strong>{{ disk.label }}</strong><n-space size="small" :wrap="true"><n-tag size="small" quaternary>{{ disk.mount }}</n-tag><n-tag size="small" quaternary>{{ disk.filesystem }}</n-tag><n-tag size="small" :type="disk.read_only ? 'default' : 'success'" round>{{ disk.read_only ? '只读' : '可写' }}</n-tag><n-tag v-if="disk.memory_backed" size="small" type="warning" round>占用内存</n-tag></n-space></div>
                      <template v-if="disk.available"><div class="storage-numbers"><span>{{ fmtBytes(disk.used_bytes) }} / {{ fmtBytes(disk.total_bytes) }}</span><strong>剩余 {{ fmtBytes(disk.free_bytes) }}</strong></div><n-progress type="line" :percentage="pct(disk.used_percent)" :status="progressStatus(disk.used_percent)" :show-indicator="false" /><small>已用 {{ disk.used_percent }}%</small></template>
                      <n-alert v-else-if="disk.capacity_unbounded" type="info" :show-icon="false" size="small">未设固定容量上限，按需使用内存。</n-alert>
                      <n-alert v-else type="warning" :show-icon="false" size="small">暂时无法读取该挂载点容量。</n-alert>
                    </div>
                  </div>
                  <n-alert type="info" :show-icon="false" size="small">FOTA 分区用于固件升级暂存；临时内存盘会占用设备 RAM。</n-alert>
                </template><n-alert v-else type="info" :show-icon="false">等待诊断数据…</n-alert>
              </n-card>
            </n-gi>
          </n-grid>
        </n-space>
      </n-tab-pane>
      <n-tab-pane name="processes" tab="进程与服务">
        <n-space vertical :size="14">
          <n-card title="服务状态" size="small" :segmented="{ content: true }">
            <n-space v-if="data" :size="10" wrap><n-tag v-for="service in data.services" :key="service.name" :type="service.running ? 'success' : 'error'" round><template #icon><n-icon><component :is="service.running ? CheckmarkCircleOutline : CloseCircleOutline" /></n-icon></template>{{ service.name }} · {{ service.running ? '运行中' : '未运行' }}</n-tag></n-space><n-alert v-else type="info" :show-icon="false">等待诊断数据…</n-alert>
          </n-card>
          <n-card title="内存占用最高的进程" size="small"><n-data-table :columns="processColumns" :data="data?.processes || []" :loading="loading" :pagination="{ pageSize: 12 }" size="small" /></n-card>
        </n-space>
      </n-tab-pane>
      <n-tab-pane name="terminal" tab="诊断终端">
        <n-card title="只读诊断指令" size="small" :segmented="{ content: true }">
          <template #header-extra><n-tag type="info" round>命令白名单</n-tag></template>
          <n-space vertical :size="14">
            <n-alert type="warning" :show-icon="true">仅运行内置只读诊断项，输出最多保留 5 KB，执行时间上限约 3.5 秒。</n-alert>
            <n-space align="center" wrap><n-select v-model:value="command" :options="commands" style="min-width:260px;max-width:100%"/><n-button type="primary" :loading="commandLoading" @click="runCommand"><template #icon><n-icon><TerminalOutline /></n-icon></template>运行指令</n-button></n-space>
            <pre class="terminal-output">{{ output || '选择一项诊断指令并运行，结果会显示在这里。' }}</pre>
          </n-space>
        </n-card>
      </n-tab-pane>
    </n-tabs>
  </n-space>
</template>

<style scoped>
.metric { display: grid; gap: 8px; margin-bottom: 18px; }
.resource-grid { align-items: stretch; }
.resource-grid-item { display: flex; min-width: 0; }
.resource-card { width: 100%; height: 100%; }
.metric > div:first-child { display: flex; justify-content: space-between; gap: 12px; color: var(--n-text-color-2); }
.metric strong { color: var(--n-text-color); font-variant-numeric: tabular-nums; }
.metric small { color: var(--n-text-color-3); }
.cpu-summary { display: grid; gap: 10px; margin-bottom: 14px; }
.cpu-heading { display: flex; align-items: center; justify-content: space-between; color: var(--n-text-color-2); }
.cpu-heading b { color: var(--n-text-color); font-variant-numeric: tabular-nums; }
.storage-grid { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); column-gap: 20px; }
.storage-volume { display: grid; align-content: start; gap: 6px; padding: 12px 0; border-bottom: 1px solid var(--n-border-color); }
.storage-volume:last-of-type { border-bottom: 0; }
.storage-heading, .storage-numbers { display: flex; justify-content: space-between; align-items: center; gap: 10px; flex-wrap: wrap; }
.storage-heading > strong { font-size: 13px; }
.storage-numbers, .storage-volume small { color: var(--n-text-color-3); font-size: 12px; }
.storage-numbers strong { color: var(--n-text-color-2); font-weight: 500; }
.memory-note { display: block; margin-top: 8px; color: var(--n-text-color-3); }
.terminal-output { min-height: 220px; max-height: 52vh; overflow: auto; margin: 0; padding: 16px; border-radius: 8px; background: #101820; color: #c5f5d7; font: 13px/1.55 ui-monospace, SFMono-Regular, Menlo, monospace; white-space: pre-wrap; overflow-wrap: anywhere; }
@media (max-width: 767px) { .storage-grid { grid-template-columns: minmax(0, 1fr); } }
</style>
