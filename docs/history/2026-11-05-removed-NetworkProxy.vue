<script setup>
import { computed, onMounted, onUnmounted, ref } from 'vue'
import { NAlert, NButton, NCard, NForm, NFormItem, NInput, NInputNumber, NSelect, NSpace, NSwitch, NTag, useDialog, useMessage } from 'naive-ui'
import { api, MOCK } from '../api'

const message = useMessage(), dialog = useDialog()
const loading = ref(false), saving = ref(false), controlling = ref(false), clearing = ref(false), error = ref('')
const status = ref(null)
const hydrated = ref(false)
const form = ref({ vmess_url: '', vmess_security: 'link', mode: 'global', socks5_port: 1080, max_connections: 24, buffer_size: 4096, tls_verify: true, log_level: 'info' })
const modeOptions = [{ label: '全局代理', value: 'global' }, { label: '中国大陆直连', value: 'cn' }]
const logOptions = [{ label: '错误', value: 'error' }, { label: '警告', value: 'warn' }, { label: '信息', value: 'info' }, { label: '调试', value: 'debug' }]
const securityOptions = [
  { label: '使用链接中的设置', value: 'link' },
  { label: 'AES-128-GCM（默认兼容）', value: 'auto' },
  { label: 'ChaCha20-Poly1305', value: 'chacha20-poly1305' },
  { label: 'Zero（仅 v2fly，需 TLS 校验）', value: 'zero' }
]
const serviceLabel = computed(() => status.value?.running ? '运行中' : status.value?.process_alive ? '启动未就绪' : status.value?.configured ? '已配置' : '未配置')
const serviceType = computed(() => status.value?.running ? 'success' : status.value?.process_alive || status.value?.configured ? 'warning' : 'default')
const canSave = computed(() => !!status.value?.installed && !status.value?.process_alive && !saving.value)

async function load(quiet = false) {
  if (MOCK) { error.value = '演示模式下不能配置设备网络代理'; return }
  loading.value = true
  try {
    status.value = await api.proxyStatus()
    if (!hydrated.value) {
      form.value.mode = status.value.mode || 'global'
      form.value.socks5_port = status.value.socks5_port || 1080
      form.value.max_connections = status.value.max_connections || 24
      form.value.buffer_size = status.value.buffer_size || 4096
      form.value.tls_verify = status.value.tls_verify !== false
      form.value.log_level = status.value.log_level || 'info'
      hydrated.value = true
    }
    error.value = ''
  }
  catch (e) { error.value = e.message || '读取网络代理状态失败'; if (!quiet) message.error(error.value) }
  finally { loading.value = false }
}
async function save() {
  if (!canSave.value) return
  if (form.value.vmess_security === 'zero' && !form.value.tls_verify) {
    message.error('VMess Zero 必须启用 TLS 证书校验')
    return
  }
  saving.value = true
  try {
    const payload = { ...form.value }
    const vmessSecurity = payload.vmess_security
    delete payload.vmess_security
    if (payload.vmess_url.trim() && vmessSecurity !== 'link') {
      payload.vmess_url = setVmessSecurity(payload.vmess_url, vmessSecurity)
    }
    const j = await api.saveProxy(payload)
    form.value.vmess_url = ''
    message.success('VMess 配置已安全保存到设备')
    status.value = { ...status.value, configured: j.configured }
    hydrated.value = false
    await load(true)
  } catch (e) { message.error(e.message || '保存失败') }
  finally { saving.value = false }
}
function setVmessSecurity(link, security) {
  const value = link.trim().split('#', 1)[0]
  if (!value.startsWith('vmess://')) throw new Error('链接格式不是 vmess://')
  let json
  try {
    let encoded = value.slice(8).replace(/-/g, '+').replace(/_/g, '/')
    encoded += '='.repeat((4 - encoded.length % 4) % 4)
    const bytes = Uint8Array.from(atob(encoded), c => c.charCodeAt(0))
    json = JSON.parse(new TextDecoder().decode(bytes))
  } catch {
    throw new Error('无法读取 VMess 链接，请重新导出后再试')
  }
  if (!json || typeof json !== 'object' || Array.isArray(json)) throw new Error('VMess 链接内容无效')
  json.security = security
  if (Object.prototype.hasOwnProperty.call(json, 'scy')) json.scy = security
  const bytes = new TextEncoder().encode(JSON.stringify(json))
  let binary = ''
  for (const byte of bytes) binary += String.fromCharCode(byte)
  return `vmess://${btoa(binary)}`
}
async function control(action) {
  controlling.value = true
  try { await api.controlProxy(action); message.success(action === 'start' ? '已发送启动命令' : '代理已停止'); await load(true) }
  catch (e) { message.error(e.message || '代理操作失败') }
  finally { controlling.value = false }
}
function clearConfig() {
  dialog.warning({
    title: '清除代理配置', content: '这会从设备删除已保存的 VMess 链接和参数。此操作无法撤销。',
    positiveText: '清除配置', negativeText: '取消', onPositiveClick: async () => {
      clearing.value = true
      try { await api.clearProxy(); form.value.vmess_url = ''; message.success('已清除设备上的代理配置'); await load(true) }
      catch (e) { message.error(e.message || '清除失败') }
      finally { clearing.value = false }
    }
  })
}
const timer = setInterval(() => { if (document.visibilityState === 'visible' && !loading.value && !saving.value) load(true) }, 10000)
onMounted(() => load())
onUnmounted(() => clearInterval(timer))
</script>

<template>
  <n-space vertical :size="14" class="proxy-page">
    <n-alert type="info" :show-icon="true">
      VMess 链接只会写入设备私有配置文件，不会从设备回显到网页。优化版支持最多 24 个连接槽和 VMess AES、ChaCha、Zero 体加密；Zero 需要 TLS 证书校验并且服务端兼容 v2fly。当前提供本机 SOCKS5 入口，不修改系统默认路由或创建透明转发规则。
    </n-alert>
    <n-alert v-if="error" type="error" :show-icon="true">{{ error }}</n-alert>
    <n-alert v-if="status?.installed && status?.max_connections < 8" type="warning" :show-icon="true">
      当前配置为 {{ status.max_connections }} 个连接槽，低于优化版常见浏览器并发需求；可将最大连接数调到 16–24。更改后需保存并重新启动代理。
    </n-alert>
    <n-card title="网络代理" size="small" :segmented="{ content: true }">
      <template #header-extra>
        <n-tag :type="serviceType" round>{{ serviceLabel }}</n-tag>
      </template>
      <n-space vertical :size="16">
        <n-space align="center" wrap>
          <n-tag :type="status?.installed ? 'success' : 'error'" :bordered="false">{{ status?.installed ? '代理程序已安装' : '代理程序未安装' }}</n-tag>
          <span v-if="status?.running" class="proxy-status-text">SOCKS5 监听 127.0.0.1:{{ status.socks5_port }}</span>
          <span v-if="status?.installed" class="proxy-status-text">连接槽 {{ status?.max_connections || 0 }} / {{ status?.compiled_max || 24 }}</span>
          <span v-else-if="status?.configured" class="proxy-status-text">配置已保存，服务当前已停止</span>
          <span v-else class="proxy-status-text">尚未保存 VMess 节点</span>
        </n-space>

        <n-form label-placement="top" :model="form">
          <n-form-item label="VMess 链接" required>
            <n-input v-model:value="form.vmess_url" type="textarea" :autosize="{ minRows: 2, maxRows: 4 }" placeholder="粘贴 vmess:// 链接；保存后页面不会再次读取该链接" :disabled="!canSave" autocomplete="off" />
            <template #feedback>留空保存时会保留设备上已有的链接；输入新的链接会替换旧链接。</template>
          </n-form-item>
          <n-form-item label="VMess 体加密">
            <n-select v-model:value="form.vmess_security" :options="securityOptions" :disabled="!canSave || !form.vmess_url.trim()" style="max-width: 320px" />
            <template #feedback>留空 VMess 链接时会保留设备原配置；要更改加密模式，请重新粘贴链接。Zero 仅适用于兼容 v2fly 的节点，且 TLS 校验必须开启。</template>
          </n-form-item>
          <n-space align="start" :size="16" wrap>
            <n-form-item label="路由模式">
              <n-select v-model:value="form.mode" :options="modeOptions" :disabled="!canSave" style="width: 220px" />
            </n-form-item>
            <n-form-item label="本机 SOCKS5 端口">
              <n-input-number v-model:value="form.socks5_port" :min="1024" :max="65535" :step="1" :disabled="!canSave" style="width: 180px" />
            </n-form-item>
            <n-form-item label="最大连接数">
              <n-input-number v-model:value="form.max_connections" :min="1" :max="status?.compiled_max || 24" :step="1" :disabled="!canSave" style="width: 150px" />
              <template #feedback>设备优化版最多 24 槽；浏览器打开复杂站点会并发多个连接，可按设备负载调整。</template>
            </n-form-item>
            <n-form-item label="缓冲区大小（字节）">
              <n-input-number v-model:value="form.buffer_size" :min="512" :max="4096" :step="512" :disabled="!canSave" style="width: 180px" />
            </n-form-item>
            <n-form-item label="TLS 证书校验">
              <n-switch v-model:value="form.tls_verify" :disabled="!canSave" />
            </n-form-item>
            <n-form-item label="日志级别">
              <n-select v-model:value="form.log_level" :options="logOptions" :disabled="!canSave" style="width: 150px" />
            </n-form-item>
          </n-space>
        </n-form>
        <n-alert v-if="!form.tls_verify" type="warning" :show-icon="true">关闭 TLS 校验会降低连接安全性，建议保持开启。</n-alert>
        <n-space wrap>
          <n-button type="primary" :loading="saving" :disabled="!canSave" @click="save">保存到设备</n-button>
          <n-button type="success" :loading="controlling" :disabled="!status?.configured || status?.process_alive" @click="control('start')">启动代理</n-button>
          <n-button :loading="controlling" :disabled="!status?.process_alive" @click="control('stop')">停止代理</n-button>
          <n-button type="error" secondary :loading="clearing" :disabled="!status?.configured || status?.process_alive" @click="clearConfig">清除配置</n-button>
          <n-button quaternary :loading="loading" @click="load()">刷新状态</n-button>
        </n-space>
      </n-space>
    </n-card>
    <n-alert type="warning" :show-icon="true">
      目前代理仅监听设备本机回环地址 127.0.0.1。此设置不自动代理连接到设备 Wi-Fi 的其他终端；透明代理和开机自启尚未启用。
    </n-alert>
  </n-space>
</template>

<style scoped>
.proxy-page { width: 100%; }
.proxy-status-text { color: var(--n-text-color-3); font-size: 13px; }
</style>
