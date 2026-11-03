import { defineConfig } from 'vite'
import vue from '@vitejs/plugin-vue'
import Components from 'unplugin-vue-components/vite'
import { NaiveUiResolver } from 'unplugin-vue-components/resolvers'

export default defineConfig({
  base: './',
  plugins: [
    vue(),
    Components({ resolvers: [NaiveUiResolver()], dts: false })
  ],
  server: {
    proxy: {
      '/goform': { target: 'http://192.168.0.1', changeOrigin: false },
      '/api': { target: 'http://192.168.0.1:8080', changeOrigin: false }
    }
  },
  build: { outDir: 'dist', assetsInlineLimit: 8192, reportCompressedSize: false, chunkSizeWarningLimit: 800 }
})
