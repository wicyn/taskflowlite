import { test, expect } from '@playwright/test'
import { existsSync, readFileSync } from 'node:fs'
import { examples } from '../src/catalog.js'
import { guideIndex, architectureIndex } from '../src/chapters.js'

const api = JSON.parse(readFileSync('src/generated/api.json'))
const meta = JSON.parse(readFileSync('src/generated/meta.json'))
const guideIds = guideIndex.map(row=>row[0])
const routes = {
  home:[],guide:guideIds,architecture:architectureIndex.map(row=>row[0]),
  api:api.map(record=>record.name),examples:examples.map((entry,index)=>String(index+1).padStart(2,'0')),
  project:meta.archives,performance:[],lab:['graph','scheduler','memory','coroutine'],tools:['cmake','d2','trace'],
}
const failures = []
test.beforeEach(async ({ page }) => {
  failures.length = 0
  page.on('pageerror', error=>failures.push(error.message))
  page.on('response', response=>{ if (response.status()>=400) failures.push(response.url()) })
  page.on('console', msg=>{ if (msg.type()==='error') failures.push(msg.text()) })
  await page.goto('./')
  await page.locator('.hero').waitFor()
})
test.afterEach(()=>expect(failures).toEqual([]))

async function visit(page, path) {
  await page.goto(`./#/${path}`)
  await page.waitForFunction(route=>document.querySelector('main:not([aria-busy]) .view')?.classList.contains(route),path.split('/')[0] || 'home')
  await page.evaluate(()=>document.fonts.ready)
}
async function capture(page,name) {
  if (process.env.SITE_SCREENSHOTS) await page.screenshot({path:`../build/site-${name}.png`})
}
test('all pages, sources and navigation',async ({page})=>{
  test.setTimeout(180000)
  const links = new Set()
  for (const [key,ids] of Object.entries(routes)) {
    for (const id of ['',...ids]) {
      await visit(page,[key,id].filter(Boolean).join('/'))
      if (id && ['api','examples'].includes(key)) await expect(page.locator('.view')).toContainText(id)
      if (key==='project' && id) {
        await expect(page.locator('main h1')).toContainText('历史文档')
        await expect(page.locator(`main .related a[href="${meta.repo}/blob/${id}/README.md"]`)).toBeVisible()
      }
      for (const href of await page.locator('a[href]').evaluateAll(nodes=>nodes.map(node=>node.getAttribute('href')))) links.add(href)
      if (key==='home' && !id) await capture(page,'home')
      if (key==='guide' && id==='start') await capture(page,'guide')
      if (key==='lab' && id==='graph') await capture(page,'studio')
      if (key==='performance') await capture(page,'performance')
    }
  }
  for (const href of links) {
    const source = `${meta.repo}/blob/${meta.commit}/`
    if (href.startsWith(source)) {
      const path = decodeURIComponent(href.slice(source.length).split('#')[0])
      expect(existsSync('../'+path),href).toBeTruthy()
    }
    if (href.startsWith('https://') || href==='#main') continue
    expect(href).toMatch(/^#\//)
    const [route,id] = href.slice(2).split('/')
    expect(Object.keys(routes)).toContain(route || 'home')
    if (id && !(route==='api' && id==='index')) expect(routes[route],href).toContain(id)
  }
})
test('public pages omit release badges and version numbers in both languages',async ({page})=>{
  for (const language of ['zh-CN','en']) {
    if (language==='en') await page.locator('[data-action=lang]').click()
    for (const route of ['', 'project', ...meta.archives.map(tag=>'project/'+tag), 'performance']) {
      await visit(page,route)
      await expect(page.locator('body')).not.toContainText(/\bv\d+\.\d+\.\d+\b|开发版|正式版|已标记版本|Tagged build|Development\b/)
      await expect(page.locator('.version, [data-chapter="version"]')).toHaveCount(0)
      if (route==='project' && meta.archives.length) {
        await expect(page.locator(`main a[href="#/project/${meta.archives[0]}"]`)).toBeVisible()
      }
    }
  }
})
test('navigation and footer use the same SVG as the browser tab',async ({page})=>{
  const favicon = await page.locator('link[rel=icon][type="image/svg+xml"]').evaluate(link=>link.href)
  for (const area of ['header','footer']) {
    const brand = page.locator(area+' .brand')
    await expect(brand).toHaveText('TaskflowLite')
    const logo = brand.locator('img')
    await expect(logo).toBeVisible()
    expect(await logo.evaluate(async image=>{
      await image.decode()
      return image.currentSrc
    })).toBe(favicon)
  }
})
test('home, preferences, search, deep links and copying',async ({page,context})=>{
  await context.grantPermissions(['clipboard-read','clipboard-write'])
  await page.locator('.tile').nth(1).click()
  await expect(page.locator('.tile[data-state=active]')).toHaveCount(2)
  await page.locator('[data-action=replay]').click()
  await page.locator('[data-demo="1"]').click()
  await page.locator('[data-action=copy]').click()
  await expect.poll(()=>page.evaluate(()=>navigator.clipboard.readText())).toContain('sum.get()')
  await page.locator('[data-action=theme]').click()
  await page.locator('[data-action=lang]').click()
  await page.reload()
  await expect(page.locator('html')).toHaveAttribute('data-theme','light')
  await expect(page.locator('html')).toHaveAttribute('lang','en')
  await capture(page,'light')
  await page.keyboard.press('Control+k')
  await page.locator('dialog input').fill('Executor::async')
  await expect(page.locator('.results a').first()).toContainText('Executor::async')
  await page.keyboard.press('Enter')
  await expect(page.locator('article [data-target] h2')).toHaveText('async')
  await expect(page.locator('dialog')).not.toBeVisible()
  await capture(page,'api')
  await page.locator('.api-filter').fill('tfl::Executor::async')
  await expect(page.locator('.sidebar details a:visible')).toHaveText('Executor')
  await page.locator('.api-filter').fill('NoSuchType')
  await expect(page.locator('.sidebar [role=status]')).toBeVisible()
  await visit(page,'examples')
  await page.locator('main input').fill('CoroToken')
  await expect(page.locator('.recipe-list')).toContainText('42')
  await page.locator('.recipe-list a').last().click()
  await expect(page.locator('.filebar').last()).toContainText('.cpp')
})
test('graph import, visual wiring, export and session persistence',async ({page})=>{
  await visit(page,'lab/graph')
  const nodes = [{id:10,name:'Build',duration:3},{id:11,name:'Run',duration:2}]
  const upload = edges => page.locator('main [type=file]').setInputFiles({
    name:'graph.json',mimeType:'application/json',buffer:Buffer.from(JSON.stringify({nodes,edges})),
  })
  await upload([])
  await page.locator('[data-node="10"] .port').click()
  await page.locator('[data-node="11"]').click()
  await expect(page.locator('.output')).toContainText('task10.precede(task11)')
  await expect(page.locator('.statusbar')).toContainText('5 ticks')
  const download = page.waitForEvent('download')
  await page.locator('[data-action=export]').click()
  const exported = JSON.parse(readFileSync(await (await download).path()))
  expect(exported.edges).toEqual([[10,11]])
  await page.reload()
  await expect(page.locator('[data-node]')).toHaveCount(2)
  await upload([[10,11],[11,10]])
  await expect(page.locator('#notice')).toContainText('环路')
  await expect(page.locator('[data-edge]')).toHaveCount(1)
  await page.locator('[data-action=unlink]').click()
  await expect(page.locator('[data-edge]')).toHaveCount(0)
  await page.locator('[data-action=delete]').click()
  await expect(page.locator('[data-node]')).toHaveCount(1)
})
test('graph mutations, schedule, coroutine and allocation',async ({page})=>{
  await visit(page,'lab/graph')
  const nodes = page.locator('[data-node]')
  await expect(nodes).toHaveCount(7)
  await page.locator('[data-action=add]').click()
  await expect(nodes).toHaveCount(8)
  await page.locator('#name').fill('Build')
  await page.locator('#name').press('Tab')
  await page.locator('#successor').selectOption('1')
  await expect(page.locator('.output')).toContainText('task8.precede(task1)')
  await page.locator('[data-action=undo]').click()
  await expect(page.locator('[data-edge]')).toHaveCount(8)
  await page.locator('[data-action=redo]').click()
  await page.locator('#select-node').selectOption('7')
  await page.locator('#successor').selectOption('1')
  await expect(page.locator('#notice')).toContainText('环路')
  await expect(page.locator('[data-edge]')).toHaveCount(9)
  await page.locator('[data-action=reset]').click()
  const before = await nodes.first().boundingBox()
  await page.mouse.move(before.x+30,before.y+20)
  await page.mouse.down()
  await page.mouse.move(before.x+60,before.y+40,{steps:4})
  await page.mouse.up()
  expect((await nodes.first().boundingBox()).x).toBeGreaterThan(before.x+20)
  await page.locator('[data-action=layout]').click()
  await page.locator('.statusbar a').click()
  await page.locator('#workers').selectOption('1')
  await expect(page.locator('output')).toHaveText('0 / 16 ticks')
  await page.locator('#step').click()
  await expect(page.locator('output')).toHaveText('1 / 16 ticks')
  await page.locator('#run').click()
  await expect(page.locator('output')).not.toHaveText('1 / 16 ticks')
  await page.locator('#run').click()
  await visit(page,'lab/coroutine')
  await page.locator('[data-mode=external]').click()
  await page.locator('#next').click()
  await expect(page.locator('#next')).toContainText('发送外部通知')
  await page.locator('#next').click()
  await visit(page,'lab/memory')
  await page.locator('#allocate').click()
  await page.locator('main select').selectOption('3')
  await page.locator('[data-block]').click()
  await expect(page.locator('.allocations')).toContainText('T3 → T0')
})
test('configuration, D2, traces and benchmarks',async ({page})=>{
  await visit(page,'tools')
  await page.locator('#mode').selectOption('package')
  await page.locator('#target').fill('my_tool')
  await expect(page.locator('.configuration')).toContainText('find_package(TaskflowLite')
  await visit(page,'tools/d2')
  await page.locator('textarea').fill('Task1 -> Task2 -> Task3')
  await expect(page.locator('[data-node]')).toHaveCount(3)
  await page.locator('main .primary').click()
  await expect(page.locator('.output')).toContainText('task2.precede(task3)')
  await visit(page,'tools/trace')
  await page.locator('main input').setInputFiles({name:'trace.json',mimeType:'application/json',buffer:Buffer.from(JSON.stringify([{ph:'X',name:'job',ts:11,dur:5,tid:0}]))})
  await expect(page.locator('.trace-result')).toContainText('100.0%')
  await visit(page,'performance')
  await expect(page.locator('tbody tr')).toHaveCount(25)
  const download = page.waitForEvent('download')
  await page.locator('#raw-log').click()
  const log = readFileSync(await (await download).path(),'utf8')
  expect(log.match(/\[PASS\]/g)).toHaveLength(75)
  await expect(page.locator('#metric option[value=scaling]')).toBeDisabled()
  await page.locator('#workload').selectOption('1')
  await expect(page.locator('tbody tr')).toHaveCount(4)
  const bars = page.locator('.bars').first()
  const initialWidth = (await bars.boundingBox()).width
  await page.locator('main [type=range]').press('End')
  expect((await bars.boundingBox()).width).toBeGreaterThan(initialWidth)
  await page.locator('#dataset').selectOption('1')
  await page.locator('#metric').selectOption('ratio')
  await expect(page.locator('tbody tr').first()).toContainText('1.7082')
  await page.locator('input[type=file]').setInputFiles('data/1d00c97-msvc.txt')
  await expect(page.locator('tbody tr').first()).toContainText('808.492')
  const saved = page.waitForEvent('download')
  await page.locator('#save').click()
  expect((await saved).suggestedFilename()).toBe('benchmarks.json')
})
test('mobile and tablet layout in both languages',async ({page})=>{
  for (const width of [390,768,1024]) {
    await page.setViewportSize({width,height:900})
    for (const language of ['zh-CN','en']) {
      if (await page.locator('html').getAttribute('lang')!==language) await page.locator('[data-action=lang]').click()
      for (const route of ['','guide/install','api/Executor','examples','examples/21','project','architecture','performance','lab/graph','lab/scheduler','tools','tools/d2','tools/trace']) {
        await visit(page,route)
        const overflow = await page.evaluate(()=>document.documentElement.scrollWidth-innerWidth)
        expect.soft(overflow,`${width} ${language} ${route}`).toBeLessThanOrEqual(1)
        if (!route && width===390 && language==='zh-CN') {
          await page.locator('[data-action=menu]').click()
          await expect(page.locator('nav a[href="#/performance"]')).toBeVisible()
          await page.locator('[data-action=menu]').click()
        }
        if (!route && width===390 && language==='zh-CN') await capture(page,'phone')
        if (!route && width===768) await capture(page,'tablet-'+language)
      }
    }
  }
})
