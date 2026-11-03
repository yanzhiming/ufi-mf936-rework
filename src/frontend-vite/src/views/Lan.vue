<script setup>
import { ref, onMounted } from 'vue'
import {
  NAlert, NCard, NButton, NInput, NSelect, NForm, NFormItem, NGrid, NGi,
  NSpace, NDescriptions, NDescriptionsItem, NTabs, NTabPane, useMessage, useDialog
} from 'naive-ui'
import { api, MOCK } from '../api'
import { store } from '../store'
import { validateLanSettings, managementIpChangeBlocked } from '../lan-validation'

const message = useMessage()
const dialog = useDialog()
const busy = ref(false)

const cur = ref({
  lan_ipaddr: '', lan_netmask: '', mac_address: '', dhcpEnabled: '',
  dhcpStart: '', dhcpEnd: '', dhcpLease_hour: '', mtu: '', tcp_mss: ''
})
const dhcpForm = ref({ lanIp: '', lanNetmask: '', lanDhcpType: null, dhcpStart: '', dhcpEnd: '', dhcpLease: '' })
const mtuForm = ref({ mtu: '', tcp_mss: '' })

const dhcpTypeOpts = [{ label: '启用(服务器)', value: 'SERVER' }, { label: '关闭', value: 'DISABLE' }]

/* dhcpEnabled 的取值格式(0/1 或 SERVER/DISABLE)需实机核对，这里两种都兼容 */
const isServerVal = v => String(v) === 'SERVER' || String(v) === '1'
const dhcpStateText = () => {
  const v = String(cur.value.dhcpEnabled ?? '')
  if (isServerVal(v)) return '启用(服务器)'
  if (v === 'DISABLE' || v === '0') return '关闭'
  return v || '—'
}

/* 用读回的设备真实值回填表单(写后重读的唯一 UI 来源) */
const fillForms = () => {
  const c = cur.value
  dhcpForm.value = {
    lanIp: c.lan_ipaddr || '',
    lanNetmask: c.lan_netmask || '',
    lanDhcpType: isServerVal(c.dhcpEnabled) ? 'SERVER' : ['DISABLE', '0'].includes(String(c.dhcpEnabled)) ? 'DISABLE' : null,
    dhcpStart: c.dhcpStart || '',
    dhcpEnd: c.dhcpEnd || '',
    dhcpLease: c.dhcpLease_hour != null && c.dhcpLease_hour !== '' ? String(c.dhcpLease_hour) : ''
  }
  mtuForm.value = {
    mtu: c.mtu != null && c.mtu !== '' ? String(c.mtu) : '',
    tcp_mss: c.tcp_mss != null && c.tcp_mss !== '' ? String(c.tcp_mss) : ''
  }
}

const load = async (quiet = false) => {
  if (MOCK) {
    Object.assign(cur.value, {
      lan_ipaddr: '192.168.0.1', lan_netmask: '255.255.255.0', mac_address: 'AA:BB:CC:DD:EE:FF',
      dhcpEnabled: 'SERVER', dhcpStart: '192.168.0.100', dhcpEnd: '192.168.0.200',
      dhcpLease_hour: '24', mtu: '1500', tcp_mss: '1420'
    })
    fillForms()
    return
  }
  try {
    const j = await api.status('lan_ipaddr,lan_netmask,mac_address,dhcpEnabled,dhcpStart,dhcpEnd,dhcpLease_hour,mtu,tcp_mss')
    Object.assign(cur.value, j)
    fillForms()
  } catch (e) { if (!quiet) message.error(e.message || '读取失败') }
}
onMounted(() => load())

/* DHCP / LAN 保存 */
const saveDhcp = () => {
  if (MOCK) { message.success('演示模式：未写入设备'); return }
  const f = { ...dhcpForm.value }
  /* 管理地址变更保护（#9）：当前部署（ss-api 监听 / Host/Origin / boot.sh）
   * 固定 192.168.0.1，改地址会使本后台失联。提交与输入双重拦截。 */
  const ipBlocked = managementIpChangeBlocked(cur.value.lan_ipaddr || store.status.lan_ipaddr, f.lanIp)
  if (ipBlocked) { message.error(ipBlocked); return }
  const error = validateLanSettings(f)
  if (error) { message.error(error); return }
  const server = f.lanDhcpType === 'SERVER'
  const nowIp = cur.value.lan_ipaddr || store.status.lan_ipaddr || '192.168.0.1'
  dialog.warning({
    title: '确认修改 LAN / DHCP 配置',
    content: `将修改 DHCP / 子网设置（管理地址保持 ${nowIp} 不变）。若配置与电脑不在同一网段，本后台与原厂后台都将无法访问。确定要继续吗？`,
    positiveText: '确认',
    negativeText: '取消',
    onPositiveClick: async () => {
      busy.value = true
      try {
        const result = await api.write({
          goformId: 'DHCP_SETTING',
          lanIp: f.lanIp.trim(),
          lanNetmask: f.lanNetmask.trim(),
          lanDhcpType: f.lanDhcpType,
          ...(server ? { dhcpStart: f.dhcpStart.trim(), dhcpEnd: f.dhcpEnd.trim(), dhcpLease: String(f.dhcpLease).trim() } : {}),
          dhcp_reboot_flag: '1'
        })
        if (result.result !== 'success') throw new Error('设备未确认 LAN 设置')
        message.warning('设备已接受请求，可能短暂断开；请确认设置已生效')
      } catch (e) { message.error(e.message || '操作失败') }
      finally { busy.value = false; await load(true) }
    }
  })
}

/* MTU / TCP MSS 保存 */
const saveMtu = () => {
  if (MOCK) { message.success('演示模式：未写入设备'); return }
  const f = { ...mtuForm.value }
  if (!/^\d+$/.test(String(f.mtu).trim()) || Number(f.mtu) < 1300 || Number(f.mtu) > 1500) { message.error('MTU 需为 1300–1500 的整数'); return }
  if (!/^\d+$/.test(String(f.tcp_mss).trim()) || Number(f.tcp_mss) < 1260 || Number(f.tcp_mss) > 1460) { message.error('TCP MSS 需为 1260–1460 的整数'); return }
  if (Number(f.mtu) - Number(f.tcp_mss) < 40) { message.error('MTU 必须比 TCP MSS 至少大 40'); return }
  dialog.warning({
    title: '确认修改 MTU / TCP MSS',
    content: '修改后立即影响设备的数据转发，设置不当可能导致部分网站打开异常。确认继续？',
    positiveText: '确认',
    negativeText: '取消',
    onPositiveClick: async () => {
      busy.value = true
      try {
        const result = await api.write({ goformId: 'SET_DEVICE_MTU', mtu: String(f.mtu).trim(), tcp_mss: String(f.tcp_mss).trim() })
        if (result.result !== 'success') throw new Error('设备未确认 MTU 设置')
        const actual = await api.status('mtu,tcp_mss')
        if (String(actual.mtu) !== String(f.mtu).trim() || String(actual.tcp_mss) !== String(f.tcp_mss).trim()) throw new Error('MTU / TCP MSS 读回不一致')
        message.success('MTU / TCP MSS 已保存并回读确认')
      } catch (e) { message.error(e.message || '操作失败') }
      finally { busy.value = false; await load(true) }
    }
  })
}
</script>

<template>
  <n-space vertical :size="12">
    <n-alert type="warning" :bordered="false">修改 LAN/DHCP 可能改变设备管理地址(192.168.0.1)，改错网段将导致本后台与原厂后台都无法访问，请预先确认恢复访问的方式。请谨慎修改。</n-alert>

    <n-tabs type="line" :animated="false">
      <n-tab-pane name="overview" tab="当前信息">
    <n-card title="当前信息">
      <n-descriptions :column="1" size="small" label-placement="left" bordered>
        <n-descriptions-item label="管理 IP">{{ cur.lan_ipaddr || '—' }}</n-descriptions-item>
        <n-descriptions-item label="子网掩码">{{ cur.lan_netmask || '—' }}</n-descriptions-item>
        <n-descriptions-item label="设备 MAC（只读）">{{ cur.mac_address || '—' }}</n-descriptions-item>
        <n-descriptions-item label="DHCP 状态">{{ dhcpStateText() }}</n-descriptions-item>
        <n-descriptions-item label="地址池">{{ cur.dhcpStart && cur.dhcpEnd ? cur.dhcpStart + ' ~ ' + cur.dhcpEnd : '—' }}</n-descriptions-item>
        <n-descriptions-item label="租期">{{ cur.dhcpLease_hour != null && cur.dhcpLease_hour !== '' ? cur.dhcpLease_hour + ' 小时' : '—' }}</n-descriptions-item>
        <n-descriptions-item label="MTU">{{ cur.mtu != null && cur.mtu !== '' ? cur.mtu : '—' }}</n-descriptions-item>
        <n-descriptions-item label="TCP MSS">{{ cur.tcp_mss != null && cur.tcp_mss !== '' ? cur.tcp_mss : '—' }}</n-descriptions-item>
      </n-descriptions>
    </n-card>

      </n-tab-pane>
      <n-tab-pane name="dhcp" tab="DHCP 设置">
    <n-card title="DHCP / LAN 设置">
      <n-alert type="warning" :bordered="false">本后台暂不支持修改管理地址：新后台的监听地址、Host/Origin 校验与开机就绪检查固定为 192.168.0.1，改地址会导致本后台失联且开机不再启动。如需变更，请在原厂后台操作，并按运维文档同步更新部署。</n-alert>
      <n-form label-placement="top">
        <n-grid cols="1 s:2" responsive="screen" :x-gap="12">
          <n-gi><n-form-item label="管理 IP（暂不可修改）"><n-input v-model:value="dhcpForm.lanIp" placeholder="如 192.168.0.1" :disabled="true" /></n-form-item></n-gi>
          <n-gi><n-form-item label="子网掩码"><n-input v-model:value="dhcpForm.lanNetmask" placeholder="如 255.255.255.0" /></n-form-item></n-gi>
        </n-grid>
        <n-form-item label="DHCP 模式"><n-select v-model:value="dhcpForm.lanDhcpType" :options="dhcpTypeOpts" /></n-form-item>
        <template v-if="dhcpForm.lanDhcpType === 'SERVER'">
          <n-grid cols="1 s:2 m:3" responsive="screen" :x-gap="12">
            <n-gi><n-form-item label="起始地址"><n-input v-model:value="dhcpForm.dhcpStart" placeholder="192.168.0.100" /></n-form-item></n-gi>
            <n-gi><n-form-item label="结束地址"><n-input v-model:value="dhcpForm.dhcpEnd" placeholder="192.168.0.200" /></n-form-item></n-gi>
            <n-gi><n-form-item label="租期(小时)"><n-input v-model:value="dhcpForm.dhcpLease" placeholder="24" /></n-form-item></n-gi>
          </n-grid>
        </template>
        <n-button type="primary" block :loading="busy" :disabled="busy" @click="saveDhcp">保存</n-button>
        <p class="tip">地址池应与管理 IP 同网段。修改管理地址的功能在新后台完整支持动态 LAN 迁移前保持禁用。</p>
      </n-form>
    </n-card>

      </n-tab-pane>
      <n-tab-pane name="mtu" tab="MTU / TCP MSS">
    <n-card title="MTU / TCP MSS">
      <n-form label-placement="top">
        <n-grid cols="1 s:2" responsive="screen" :x-gap="12">
          <n-gi><n-form-item label="MTU（1300–1500）"><n-input v-model:value="mtuForm.mtu" placeholder="1500" /></n-form-item></n-gi>
          <n-gi><n-form-item label="TCP MSS"><n-input v-model:value="mtuForm.tcp_mss" placeholder="1420" /></n-form-item></n-gi>
        </n-grid>
        <n-button type="primary" block :loading="busy" :disabled="busy" @click="saveMtu">保存</n-button>
        <p class="tip">一般保持 MTU 1500 / MSS 1420，仅在遇到分片类兼容问题时修改。</p>
      </n-form>
    </n-card>
      </n-tab-pane>
    </n-tabs>
  </n-space>
</template>

<style scoped>
.tip{color:var(--dim);font-size:12px;margin-top:10px}
</style>
