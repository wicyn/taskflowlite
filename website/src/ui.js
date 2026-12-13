import {
  ArrowRight, ArrowUpRight, BookOpen, Box, Boxes, Check,
  ChevronDown, ChevronRight, CodeXml, Copy, Cpu, Database, Download,
  ExternalLink, FileCode2, GitBranch, GitFork, Globe, Layers, Menu,
  Minus, Moon, Network, Pause, Play, Plus, Redo2, RotateCcw, Scale, Search, Settings2,
  Shuffle, SkipForward, Sun, Terminal, Trash2, Undo2, Upload, X, Zap,
  Unlink, LockKeyhole, Activity, Workflow, Maximize, PanelLeft, BookMarked, ChevronLeft,
} from 'lucide'
import hljs from 'highlight.js/lib/core'
import cpp from 'highlight.js/lib/languages/cpp'
import cmake from 'highlight.js/lib/languages/cmake'
import bash from 'highlight.js/lib/languages/bash'
import meta from './generated/meta.json' with { type:'json' }

export { meta }
hljs.registerLanguage('cpp', cpp)
hljs.registerLanguage('bash', bash)
hljs.registerLanguage('cmake', cmake)
const icons = {
  ArrowRight, ArrowUpRight, BookOpen, Box, Boxes, Check,
  ChevronDown, ChevronRight, CodeXml, Copy, Cpu, Database, Download,
  ExternalLink, FileCode2, GitBranch, GitFork, Globe, Layers, Menu,
  Minus, Moon, Network, Pause, Play, Plus, Redo2, RotateCcw, Scale, Search, Settings2,
  Shuffle, SkipForward, Sun, Terminal, Trash2, Undo2, Upload, X, Zap,
  Unlink, LockKeyhole, Activity, Workflow, Maximize, PanelLeft, BookMarked, ChevronLeft,
}
export const lang = () => document.documentElement.lang === 'en' ? 1 : 0
export const tr = (zh, en) => lang() ? en : zh
export const esc = value => String(value).replace(/[&<>"']/g, char => ({ '&':'&amp;', '<':'&lt;', '>':'&gt;', '"':'&quot;', "'":'&#39;' })[char])
export const source = (path, line, ref = meta.commit) => `${meta.repo}/blob/${ref}/${path}${line ? '#L' + line : ''}`
export const titles = {
  home: ['首页','Home'], guide: ['开发指南','Guide'], api: ['API 参考','API Reference'], examples: ['实战示例','Examples'],
  architecture: ['架构原理','Architecture'], performance: ['性能中心','Benchmarks'], lab: ['交互实验室','Playground'],
  tools: ['开发者工具','Developer tools'], project: ['项目与社区','Project'],
}
export const title = key => titles[key][lang()]
export function icon(name, size = 18) {
  if (name === 'GitHub') return `<svg aria-hidden="true" width="${size}" height="${size}" viewBox="0 0 24 24" fill="currentColor"><path d="M12 .7a11.5 11.5 0 0 0-3.64 22.41c.58.1.79-.25.79-.56v-2.14c-3.2.7-3.87-1.36-3.87-1.36-.52-1.34-1.28-1.69-1.28-1.69-1.05-.71.08-.7.08-.7 1.16.08 1.77 1.19 1.77 1.19 1.03 1.76 2.7 1.25 3.36.96.1-.74.4-1.25.73-1.54-2.56-.29-5.25-1.28-5.25-5.69 0-1.26.45-2.29 1.19-3.1-.12-.29-.52-1.47.11-3.06 0 0 .97-.31 3.17 1.18a11 11 0 0 1 5.77 0c2.2-1.49 3.16-1.18 3.16-1.18.64 1.59.24 2.77.12 3.06.74.81 1.19 1.84 1.19 3.1 0 4.42-2.7 5.39-5.27 5.68.42.36.79 1.06.79 2.14v3.15c0 .31.21.67.8.56A11.5 11.5 0 0 0 12 .7Z"/></svg>`
  return `<svg aria-hidden="true" width="${size}" height="${size}" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">${icons[name].map(([tag, attrs]) => `<${tag} ${Object.entries(attrs).map(([key,value]) => `${key}="${value}"`).join(' ')}/>`).join('')}</svg>`
}
export const tool = (action, name, text, extra = '') => `<button type="button" class="icon-button" data-action="${action}" aria-label="${text}" title="${text}" ${extra}>${icon(name)}</button>`
export const link = (to, label) => `<a class="text-link" href="#/${to}">${label}${icon('ArrowRight',16)}</a>`
export const heading = (key, intro) => `<div class="page-heading"><h1>${title(key)}</h1><p>${intro}</p></div>`
export function code(text, file = 'main.cpp', language = 'cpp') {
  const raw = text.trimEnd()
  const html = hljs.getLanguage(language) ? hljs.highlight(raw, { language }).value : esc(raw)
  const numbers = raw.split('\n').map((line, index) => index + 1).join('\n')
  return `<div class="codebox"><div class="filebar">${icon(language === 'cpp' ? 'FileCode2' : 'Terminal',17)}<span>${esc(file)}</span>${tool('copy','Copy',tr('复制代码','Copy code'))}</div><pre tabindex="0"><span class="lines" aria-hidden="true">${numbers}</span><code>${html}</code></pre></div>`
}
export function enhance(article) {
  article.querySelectorAll('pre > code').forEach(block => {
    const extension = block.className.replace('language-', '')
    const language = extension === 'sh' ? 'bash' : extension
    block.parentElement.outerHTML = code(block.textContent, { cpp:'C++', cmake:'CMakeLists.txt', bash:'Shell' }[language] || extension, language)
  })
  article.querySelectorAll('table').forEach(table => {
    const frame = document.createElement('div')
    frame.className = 'scroll'
    table.replaceWith(frame)
    frame.append(table)
  })
}
let noticeTimer
export function notify(message) {
  const element = document.querySelector('#notice')
  element.textContent = message
  element.classList.add('show')
  clearTimeout(noticeTimer)
  noticeTimer = setTimeout(() => element.classList.remove('show'), 2800)
}
export function download(name, text, type = 'text/plain') {
  const anchor = document.createElement('a')
  anchor.href = URL.createObjectURL(new Blob([text], { type: `${type};charset=utf-8` }))
  anchor.download = name
  anchor.click()
  setTimeout(() => URL.revokeObjectURL(anchor.href), 1000)
}
export async function readLocal(file) {
  if (file.size > 5 * 1024 * 1024) throw new Error(tr('文件超过 5 MiB。','File exceeds 5 MiB.'))
  return (await file.text()).replace(/^\uFEFF/, '')
}
