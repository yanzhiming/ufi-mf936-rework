<script setup>
import { NButton, NResult } from 'naive-ui'
import { useRouter } from 'vue-router'
const router = useRouter()
</script>

<template>
  <n-result status="404" title="页面不存在" description="该地址没有对应的功能页。">
    <template #footer>
      <n-button tag="a" :href="router.resolve('/').href">返回首页</n-button>
    </template>
  </n-result>
</template>
