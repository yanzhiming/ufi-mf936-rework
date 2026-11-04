<script setup>
import { ref, onMounted } from 'vue'
import { NCard, NInput, NButton, NSpace, NAlert, NTag, NCheckbox, useMessage, useDialog } from 'naive-ui'
import { api, MOCK } from '../api'
import { store } from '../store'

const message = useMessage(), dialog = useDialog()
const loading = ref(false), saving = ref(false)
const state = ref({ bound: false, token_configured: false, delete_after_upload: false, agent_running: false, base_url: '' })
const domain = ref(''), token = ref(''), deleteAfterUpload = ref(false)

async function load() {
  loading.value = true
  try {
    if (MOCK) throw new Error('演示模式无法访问云端绑定设置')
    state.value = await api.cloudBinding()
    store.cloudBound = !!state.value.bound
    domain.value = state.value.base_url || ''
    deleteAfterUpload.value = !!state.value.delete_after_upload
  } catch (e) { message.error(e.message || '读取绑定状态失败') }
  finally { loading.value = false }
}

function normalizedDomain() {
  let value = domain.value.trim().replace(/\/+$/, '')
  if (!value) throw new Error('请填写云端域名')
  if (!/^https:\/\//i.test(value)) value = 'https://' + value
  if (!/^https:\/\/[a-z0-9.-]+$/i.test(value)) throw new Error('请填写 HTTPS 域名，例如 https://ufi-sms.atour.life')
  return value
}

async function bind() {
  let base_url
  try { base_url = normalizedDomain() } catch (e) { message.error(e.message); return }
  saving.value = true
  try {
    state.value = await api.saveCloudBinding({ enabled: true, base_url, api_token: token.value.trim(), delete_after_upload: deleteAfterUpload.value })
    store.cloudBound = !!state.value.bound
    domain.value = state.value.base_url
    token.value = ''
    message.success(state.value.agent_running ? '云端已绑定，agent 已启动' : '云端绑定已保存')
    await load()
  } catch (e) { message.error(e.message || '绑定失败') }
  finally { saving.value = false }
}

function unbind() {
  dialog.warning({
    title: '切换到本地模式',
    content: '将停止云端 agent 并清除设备上的云端令牌。设备短信管理仍可在本地使用。',
    positiveText: '解绑并停止 agent', negativeText: '取消',
    onPositiveClick: async () => {
      saving.value = true
      try {
        state.value = await api.saveCloudBinding({ enabled: false })
        store.cloudBound = !!state.value.bound
        domain.value = ''; token.value = ''; deleteAfterUpload.value = false
        message.success('已切换到本地模式，agent 已停止')
        await load()
      } catch (e) { message.error(e.message || '解绑失败') }
      finally { saving.value = false }
    }
  })
}

onMounted(load)
</script>

<template>
  <n-card title="短信云端绑定" :loading="loading">
    <n-space vertical size="large" style="max-width: 680px">
      <n-alert :type="state.bound ? 'success' : 'info'" title="运行模式">
        <template v-if="state.bound">
          云端模式：{{ state.agent_running ? 'agent 正在运行' : '已绑定，agent 当前未运行' }}
          <n-tag size="small" :type="state.agent_running ? 'success' : 'warning'" style="margin-left: 8px">{{ state.agent_running ? '运行中' : '已停止' }}</n-tag>
        </template>
        <template v-else>本地模式：设备短信在 :8080 管理，云端 agent 不运行。</template>
      </n-alert>

      <div>
        <div class="field-label">云端域名</div>
        <n-input v-model:value="domain" placeholder="https://ufi-sms.atour.life" :disabled="saving" />
        <div class="field-help">只接受 HTTPS 域名，不需要填写路径。</div>
      </div>

      <div>
        <div class="field-label">设备令牌</div>
        <n-input v-model:value="token" type="password" show-password-on="click" autocomplete="new-password"
          :placeholder="state.token_configured ? '已安全保存；留空则沿用当前令牌' : '粘贴云端后台签发的设备令牌'" :disabled="saving" />
        <div class="field-help">令牌不会回显到页面；解绑时会从设备配置中清除。</div>
      </div>

      <n-checkbox v-model:checked="deleteAfterUpload" :disabled="saving">
        云端确认收件后删除设备原短信（默认关闭）
      </n-checkbox>
      <n-alert v-if="deleteAfterUpload" type="warning" :show-icon="true">
        云端确认上传后，agent 会尝试从设备删除对应短信。建议先保持关闭完成联调。
      </n-alert>

      <n-space>
        <n-button type="primary" :loading="saving" @click="bind">保存并绑定，启动 agent</n-button>
        <n-button v-if="state.bound" :loading="saving" @click="unbind">解绑并切换到本地模式</n-button>
        <n-button :disabled="saving" @click="load">刷新状态</n-button>
      </n-space>
    </n-space>
  </n-card>
</template>

<style scoped>
.field-label { margin-bottom: 8px; font-weight: 600; }
.field-help { margin-top: 6px; color: #8992a3; font-size: 12px; }
</style>
