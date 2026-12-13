import './style.css'
import logo from './logo.svg?no-inline'
import { meta, lang, tr, title, titles, icon, tool, notify, source } from './ui.js'
import { home } from './home.js'

const main = document.querySelector('#main')
const header = document.querySelector('#header')
const footer = document.querySelector('#footer')
const search = document.querySelector('#search')
const brand = () => `<a class="brand" href="#/" aria-label="TaskflowLite ${title('home')}"><img src="${logo}" width="34" height="34" alt=""><span>Taskflow<span class="brand-lite">Lite</span></span></a>`
const routes = {
  home: async () => home,
  guide: async () => (await import('./docs.js')).guide,
  api: async () => (await import('./docs.js')).reference,
  examples: async () => (await import('./docs.js')).cookbook,
  architecture: async () => (await import('./docs.js')).architecture,
  project: async () => (await import('./docs.js')).project,
  performance: async () => (await import('./performance.js')).performance,
  lab: async () => (await import('./lab.js')).lab,
  tools: async () => (await import('./tools.js')).tools,
}
const path = () => location.hash.slice(2).split('/')
const themeIcon = () => document.documentElement.dataset.theme === 'dark' ? 'Sun' : 'Moon'
function chrome(section) {
  const nav = key => `<a href="#/${key === 'home' ? '' : key}" ${section === key ? 'aria-current="page"' : ''}>${title(key)}</a>`
  header.innerHTML = `<div class="bar wrap"><a class="skip" href="#main">${tr('跳到内容','Skip to content')}</a>${brand()}
    <nav aria-label="${tr('主导航','Main')}">${['home','guide','api','examples','lab'].map(nav).join('')}
      <details><summary>${tr('更多','More')}${icon('ChevronDown',14)}</summary><div class="dropdown">${['architecture','performance','tools','project'].map(nav).join('')}</div></details>
    </nav>
    <div class="utilities">
      <button class="search-open" data-action="search" aria-label="${tr('搜索','Search')}">${icon('Search',17)}<span>${tr('搜索文档','Search')}</span><kbd>Ctrl K</kbd></button>
      <button class="lang" data-action="lang" aria-label="${tr('Switch to English','切换为中文')}">${icon('Globe',18)}${tr('EN','中')}</button>
      ${tool('theme',themeIcon(),tr('切换主题','Toggle theme'))}
      <a class="github icon-button" href="${meta.repo}" aria-label="GitHub" title="GitHub">${icon('GitHub',21)}</a>
      ${tool('menu','Menu',tr('菜单','Menu'),'aria-expanded="false"')}
    </div></div>`
  footer.innerHTML = `<div class="wrap foot">${brand()}<span>© ${new Date().getFullYear()} wicyn</span><div><a href="${source('LICENSE')}">MIT License</a>${nav('project')}<a href="${meta.repo}/issues">GitHub Issues ${icon('ArrowUpRight',14)}</a></div></div>`
}
let cleanup, navigation = 0
async function render(keepPosition = false) {
  const serial = ++navigation
  cleanup?.()
  cleanup = null
  const [route, ...args] = path()
  const section = route || 'home'
  const previous = scrollY
  chrome(section)
  search.close()
  document.title = `${Object.hasOwn(titles,section) && section !== 'home' ? title(section) : tr('C++20 任务并行库','C++20 task parallelism')} · TaskflowLite`
  if (!keepPosition) { window.scrollTo(0,0); main.focus({ preventScroll:true }) }
  main.setAttribute('aria-busy', 'true')
  try {
    if (!Object.hasOwn(routes,section)) throw new Error('404')
    const mount = await routes[section]()
    if (serial !== navigation) return
    const page = document.createElement('div')
    page.className = `view ${section}`
    const dispose = await mount(page, ...args)
    if (serial !== navigation) { dispose?.(); return }
    main.replaceChildren(page)
    cleanup = dispose
    main.removeAttribute('aria-busy')
    if (keepPosition) window.scrollTo(0,previous)
    else page.querySelector('[data-target]')?.scrollIntoView()
  } catch (error) {
    if (serial !== navigation) return
    main.removeAttribute('aria-busy')
    console.error(error)
    main.innerHTML = `<section class="wrap section"><h1>${error.message === '404' ? '404' : tr('页面加载失败','Page unavailable')}</h1><a class="btn primary" href="#/">${title('home')}</a></section>`
  }
}
function save(key, value) { try { localStorage.setItem('tfl-' + key, value) } catch {} }
async function openSearch() {
  const { open } = await import('./search.js')
  open(search)
}
document.addEventListener('click', async event => {
  const target = event.target.closest('button, a, summary')
  if (!event.target.closest('header details') || target?.matches('a')) header.querySelector('details').open = false
  if (target?.classList.contains('skip')) { event.preventDefault(); main.focus(); return }
  if (target?.matches('a[href^="#/"]') && target.hash === location.hash) {
    event.preventDefault()
    search.close()
    const anchor = main.querySelector('[data-target]') || main
    anchor.scrollIntoView()
  }
  if (event.target === search) search.close()
  const action = target?.dataset.action
  if (action !== 'menu' && (!event.target.closest('nav') || target?.matches('a'))) {
    header.classList.remove('expanded')
    header.querySelector('[data-action="menu"]').setAttribute('aria-expanded', 'false')
  }
  if (action === 'menu') {
    const expanded = header.classList.toggle('expanded')
    target.setAttribute('aria-expanded', expanded)
    header.querySelector('details').open = expanded
  }
  if (action === 'search') openSearch()
  if (action === 'theme') {
    const theme = themeIcon() === 'Sun' ? 'light' : 'dark'
    document.documentElement.dataset.theme = theme
    save('theme', theme)
    target.innerHTML = icon(themeIcon())
  }
  if (action === 'lang') {
    document.documentElement.lang = lang() ? 'zh-CN' : 'en'
    save('lang', document.documentElement.lang)
    render(true)
  }
  if (action === 'copy') {
    try {
      await navigator.clipboard.writeText(target.closest('.codebox').querySelector('code').textContent)
      target.innerHTML = icon('Check')
      notify(tr('代码已复制','Code copied'))
      setTimeout(() => target.innerHTML = icon('Copy'), 1600)
    } catch { notify(tr('无法访问剪贴板，请手动复制。','Clipboard unavailable. Select the code to copy it.')) }
  }
})
document.addEventListener('keydown', event => {
  if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === 'k') { event.preventDefault(); openSearch() }
  if (event.key === 'Escape') {
    header.querySelector('details').open = false
    header.classList.remove('expanded')
    header.querySelector('[data-action="menu"]').setAttribute('aria-expanded', 'false')
  }
})
window.addEventListener('hashchange', () => render())
render()
