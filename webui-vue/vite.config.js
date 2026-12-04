import { defineConfig } from 'vite'
import { fileURLToPath } from 'url'
import { resolve, dirname } from 'path'
import vue from '@vitejs/plugin-vue'
import { quasar, transformAssetUrls } from '@quasar/vite-plugin'

const __dirname = dirname(fileURLToPath(import.meta.url))
const buildKind = process.env.BAREOS_WEBUI_BUILD_KIND ?? 'selfcompiled'
if (!['subscription', 'community', 'prerelease', 'selfcompiled', 'unknown'].includes(buildKind)) {
  throw new Error(`Invalid BAREOS_WEBUI_BUILD_KIND: ${buildKind}`)
}

export default defineConfig({
  base: '/bareos/',
  define: {
    'import.meta.env.VITE_BAREOS_BUILD_KIND': JSON.stringify(buildKind),
  },
  plugins: [
    vue({ template: { transformAssetUrls } }),
    quasar({
      sassVariables: resolve(__dirname, 'src/css/quasar.variables.scss')
    })
  ],
})
