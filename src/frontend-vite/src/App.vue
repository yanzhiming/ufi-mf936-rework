<script setup>
import { NConfigProvider, NMessageProvider, NDialogProvider, NGlobalStyle, zhCN, dateZhCN } from 'naive-ui'
import { onMounted, onUnmounted, watch } from 'vue'
import { store } from './store'
let timer
onMounted(() => {
  timer = setInterval(() => {
    if (location.port !== '8081' && store.loggedIn && !document.hidden) store.poll()
  }, 5000)
})
onUnmounted(() => clearInterval(timer))
watch(() => store.loggedIn, loggedIn => { if (location.port !== '8081' && loggedIn) store.poll(); else store.invalidatePoll() }, { immediate: true })

const themeOverrides = {
  common: {
    primaryColor: '#168477', primaryColorHover: '#219d8d', primaryColorPressed: '#0c6d62',
    primaryColorSuppl: '#219d8d', bodyColor: '#f3f6f5', textColorBase: '#263f3d',
    borderRadius: '10px', fontFamily: 'Inter, PingFang SC, Microsoft YaHei, sans-serif'
  },
  Card: { borderRadius: '14px', borderColor: '#e7eeeb', titleFontWeight: '600', boxShadow: '0 4px 18px rgba(27, 69, 61, 0.035)' },
  Menu: { itemBorderRadius: '9px', itemColorActive: '#e8f5f0', itemColorActiveHover: '#e0f1ea', itemTextColorActive: '#087568', itemIconColorActive: '#087568' }
}
</script>

<template>
  <n-config-provider :theme-overrides="themeOverrides" :locale="zhCN" :date-locale="dateZhCN">
    <n-message-provider placement="top">
      <n-dialog-provider>
        <n-global-style />
        <router-view />
      </n-dialog-provider>
    </n-message-provider>
  </n-config-provider>
</template>
