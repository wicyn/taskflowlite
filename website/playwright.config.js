import { defineConfig } from '@playwright/test'

const baseURL = 'http://127.0.0.1:4173/taskflowlite/'
export default defineConfig({
  testDir:'./tests',
  testMatch:'*.spec.js',
  workers:1,
  timeout:60000,
  use:{
    baseURL, viewport:{width:1440,height:960}, screenshot:'only-on-failure',
    channel:process.env.SITE_BROWSER || (process.platform==='win32'?'chrome':undefined),
  },
  webServer:{
    command:'npm run preview -- --base=/taskflowlite/ --host 127.0.0.1 --port 4173 --strictPort',
    url:baseURL,reuseExistingServer:!process.env.CI,
  },
})
