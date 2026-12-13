import { title, titles, tr, lang, esc, icon } from './ui.js'
import { guideIndex, architectureIndex, guideSections, extras } from './chapters.js'
import { examples } from './catalog.js'
import { apiSummary, memberNotes } from './english.js'

async function collect() {
  const [sections,{ default:api },{ default:files }] = await Promise.all([guideSections(), import('./generated/api.json'), import('./generated/examples.json')])
  const records = []
  function add(route, name, text = '') {
    records.push({ route, name, text:String(text).toLowerCase(), key:name.toLowerCase(), category:title(route.split('/')[0]) })
  }
  for (const [route, labels] of Object.entries(titles)) add(route,tr(...labels),labels)
  for (const [id, zh, en, keys] of guideIndex) add('guide/'+id, tr(zh,en),[zh,en,...keys.split(' ').map(key => sections[key]?.html),extras[id]])
  for (const row of architectureIndex) add('architecture/'+row[0],row[lang()+1],row)
  for (const entry of api) {
    add('api/'+entry.name,entry.name,[entry.doc,entry.signature,apiSummary(entry)])
    for (const [name,items] of Object.entries(Object.groupBy(entry.items,item=>item.name))) {
      add(`api/${entry.name}/${encodeURIComponent(name)}`,`${entry.name}::${name}`,[memberNotes[name], ...items.map(item=>item.signature+item.doc)])
    }
  }
  files.forEach(({file,name},index) => add('examples/'+name.slice(0,2), `${name.slice(0,2)} ${examples[index][2+lang()]}`, [file,name,examples[index]]))
  for (const [path,zh,en] of [['lab/graph','任务图工作室 依赖分析','Graph Studio'],['lab/scheduler','调度探索器','Scheduler'],['lab/memory','内存探索器','Memory explorer'],['lab/coroutine','协程探索器','Coroutine explorer'],['tools','CMake 配置生成器','CMake generator'],['tools/d2','D2 任务图','D2 viewer'],['tools/trace','执行记录分析','Trace viewer']]) add(path,tr(zh,en),[zh,en])
  return records
}
const caches = []
export async function open(dialog) {
  dialog.innerHTML = `<div class="search-form">${icon('Search',21)}<input type="search" placeholder="${tr('搜索指南、接口、示例及工具…','Search guides, symbols, examples and tools…')}" aria-label="${tr('搜索全站','Search site')}"><button><kbd>Esc</kbd></button></div><div class="results" role="status">${tr('正在加载索引…','Loading index…')}</div>`
  const input = dialog.querySelector('input')
  const results = dialog.querySelector('.results')
  dialog.querySelector('button').onclick = () => dialog.close()
  dialog.showModal()
  input.focus()
  const records = await (caches[lang()] ??= collect())
  if (!dialog.contains(input)) return
  function update() {
    const query = input.value.toLowerCase().trim().replace(/^tfl::/,'')
    const matches = records.map(record => ({ ...record, score:record.key===query ? 4 : record.key.startsWith(query) ? 3 : record.key.includes(query) ? 2 : record.text.includes(query) ? 1 : 0 })).filter(record=>record.score).sort((left,right)=>right.score-left.score)
    results.innerHTML = matches.slice(0,query ? 75 : 9).map(({ route,name,category })=>`<a href="#/${route}">${icon('ArrowUpRight',15)}${esc(name)}<small>${category}</small></a>`).join('') || `<p>${tr('没有匹配结果，请尝试类名或函数名。','No matches. Try a class or function name.')}</p>`
    results.scrollTop = 0
  }
  input.oninput = update
  dialog.onkeydown = event => {
    const links = [...results.querySelectorAll('a')]
    if (event.key === 'Enter' && event.target === input) links[0]?.click()
    if (['ArrowDown','ArrowUp'].includes(event.key)) {
      event.preventDefault()
      const target = links.indexOf(document.activeElement) + (event.key === 'ArrowDown' ? 1 : -1)
      ;(links[target] || input).focus()
    }
  }
  update()
}
