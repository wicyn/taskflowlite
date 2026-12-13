import { title, tr, lang, icon, code, meta, source, esc, enhance, link, heading } from './ui.js'
import { guideIndex, extras, architectureIndex, groups, guideSections, levels } from './chapters.js'
import { examples, categories } from './catalog.js'
import { apiSummary, memberNotes } from './english.js'
import './docs.css'

const local = row => row[lang()+1]
const readme = () => tr('README.md','README.en.md')
const sourceLink = (path, line, text = tr('查看源码','View source')) => `<a class="source-link" href="${source(path,line)}">${text} ${icon('ExternalLink',14)}</a>`
const related = (names, example) => `<div class="related">${names.split(' ').map(name => `<a href="#/api/${name}"><code>${name}</code></a>`).join('')}${example ? link(`examples/${example}`,tr('示例','Example') + ' ' + example) : ''}</div>`
const subsection = (id, name, html) => `<section data-chapter="${id}"><h2>${esc(name)}</h2>${html}</section>`
function layout(page, section, index, id, part, body, extra = '') {
  const position = index.findIndex(row => row[0] === id)
  if (position < 0) throw new Error('404')
  const current = local(index[position])
  const item = (row, prefix = '') => `<a ${row[0]===id ? 'aria-current="page"' : ''} href="#/${section}/${row[0]}">${prefix}${esc(local(row))}</a>`
  const grouped = Object.groupBy(index, row => row.group || title(section))
  page.innerHTML = `<div class="doc-layout">
    <button class="doc-toggle btn">${icon('PanelLeft')}${title(section)}${icon('ChevronDown',15)}</button>
    <aside class="sidebar">${extra}${Object.entries(grouped).map(([key,rows]) => `<details open><summary>${key}${icon('ChevronDown',14)}</summary>${rows.map(row=>item(row)).join('')}</details>`).join('')}</aside>
    <article><div class="breadcrumb"><a href="#/">${title('home')}</a>${icon('ChevronRight',13)}<a href="#/${section}">${title(section)}</a>${icon('ChevronRight',13)}${esc(current)}</div>
    <h1>${esc(current)}</h1>${body}
    <div class="pager">${position ? item(index[position-1],icon('ChevronLeft',15)) : '<span></span>'}${position+1 < index.length ? item(index[position+1],icon('ArrowRight',15)) : ''}</div></article>
    <aside class="toc"></aside></div>`
  const sidebar = page.querySelector('.sidebar')
  const toggle = page.querySelector('.doc-toggle')
  const revealCurrent = () => {
    const active = sidebar.querySelector('[aria-current]')
    if (active && active.offsetTop + active.offsetHeight > sidebar.clientHeight) {
      sidebar.scrollTop = active.offsetTop - sidebar.clientHeight / 2
    }
  }
  toggle.setAttribute('aria-expanded', 'false')
  toggle.onclick = () => {
    const expanded = sidebar.classList.toggle('open')
    toggle.setAttribute('aria-expanded', expanded)
    if (expanded) revealCurrent()
  }
  requestAnimationFrame(revealCurrent)
  const chapters = [...page.querySelectorAll('[data-chapter]')]
  page.querySelector('.toc').innerHTML = `<h4>${tr('本页目录','On this page')}</h4>${chapters.map(node => `<a href="#/${section}/${id}/${node.dataset.chapter}">${esc(node.querySelector('h2').textContent)}</a>`).join('')}`
  const anchor = chapters.find(node => node.dataset.chapter === part)
  if (anchor) anchor.dataset.target = ''
  const observer = new IntersectionObserver(entries => {
    for (const entry of entries) if (entry.isIntersecting) {
      page.querySelectorAll('.toc a').forEach((anchor, index) => anchor.classList.toggle('selected', chapters[index] === entry.target))
    }
  }, { rootMargin: '-12% 0px -67%' })
  chapters.forEach(chapter => observer.observe(chapter))
  return () => observer.disconnect()
}

export async function guide(page, id = 'intro', part) {
  const sections = await guideSections()
  const row = guideIndex.find(item => item[0] === id)
  if (!row) throw new Error('404')
  const [,,, keys, names, example] = row
  const index = guideIndex.map((entry,position) => Object.assign([...entry], { group: position < 4 ? tr('入门','Getting started') : position < 11 ? tr('任务模型','Task models') : tr('控制与诊断','Control and diagnostics') }))
  const parts = keys ? keys.split(' ') : []
  const origin = sections[parts[0]]
  let body = origin ? sourceLink(readme(),origin.line,tr('在 GitHub 阅读','Read on GitHub')) : ''
  if (parts.some(key => ['async','groups','subflow','repeat','coroutines','errors','objects','semaphore','branches'].includes(key))) body += `<div class="callout">${sections.usage.html}</div>`
  body += (extras[id] || []).map(([zh,en,text,english,sample], pos) => subsection(`detail-${pos}`, tr(zh,en), `<p>${tr(text,english)}</p>${sample ? `<pre><code class="language-cpp">${esc(sample)}</code></pre>` : ''}`)).join('')
  body += parts.map(key => subsection(key, sections[key].title === local(row) ? tr('使用方法','Usage') : sections[key].title, sections[key].html)).join('')
  if (id === 'start') body += subsection('compile',tr('构建并运行','Build and run'),sections.subproject.html)
  if (id === 'install') body += link('tools',tr('生成 CMake 配置','Generate CMake configuration'))
  body += subsection('related',tr('关联接口与示例','Related APIs and examples'),related(names,example))
  const dispose = layout(page,'guide',index,id,part,body,`<a class="manual" href="${source('documentation/TaskflowLite-Guide.zh-CN.pdf')}">${icon('BookMarked',16)}${tr('完整中文手册','Manual (Chinese)')}${icon('ArrowUpRight',14)}</a>`)
  enhance(page.querySelector('article'))
  return dispose
}

export function architecture(page, id = 'lifecycle', part) {
  const row = architectureIndex.find(entry => entry[0] === id)
  if (!row) throw new Error('404')
  const [,,,names,example,path,sections] = row
  const body = sourceLink('taskflowlite/core/' + path,null,path) + sections.map(([zh,en,flow,text,english],index) => subsection(`stage-${index}`,tr(zh,en),
    `<div class="flow-line">${flow.split(' → ').map(word=>`<span>${word}</span>`).join(icon('ArrowRight',16))}</div><p>${tr(text,english)}</p>`)).join('')
    + subsection('related',tr('继续探索','Explore further'),related(names,example) + link('lab/' + ({ memory:'memory', coroutine:'coroutine' }[id] || 'scheduler'), title('lab')))
  return layout(page,'architecture',architectureIndex,id,part,body)
}

function sourceDocs(text) {
  if (!text) return ''
  const html = esc(text).replace(/^@brief /,'').replace(/`([^`\n]+)`/g,'<code>$1</code>').replace(/@(param|tparam|return|throws|warning|note|pre|post)\b/g, '<b>$1</b>').replaceAll('@p ','')
  return lang() ? `<details class="original"><summary>Header documentation (Chinese)</summary><div>${html}</div></details>` : `<div class="comment">${html}</div>`
}
export async function reference(page, id = 'index', part) {
  const { default: api } = await import('./generated/api.json')
  const index = [['index','API 索引','API index'], ...api.map(entry => Object.assign([entry.name,entry.name,entry.name],{ group:tr(...groups[entry.group]) }))]
  const search = `<input class="api-filter" type="search" placeholder="${tr('筛选 API','Filter API')}" aria-label="${tr('筛选 API','Filter API')}"><p hidden role="status">${tr('没有匹配的接口。','No matching APIs.')}</p>`
  let body
  if (id === 'index') {
    body = `<p>${tr('从当前头文件提取的类型、签名、约束与配置。除宏以外，以下接口均位于 tfl 命名空间。内部实现仅供阅读，不应作为稳定接口使用。','Declarations, constraints and configuration from the current headers. All entries except macros are in namespace tfl. Internals are not stable APIs.')}</p>` + Object.entries(groups).map(([key,labels]) => subsection(key,tr(...labels),related(api.filter(entry=>entry.group===key).map(entry=>entry.name).join(' ')))).join('')
  } else {
    const entry = api.find(record => record.name === id)
    if (!entry) throw new Error('404')
    const members = Object.groupBy(entry.items, item => item.name)
    const tutorial = guideIndex.find(row => row[4].split(' ').includes(id)) ?? guideIndex.find(row => row[0] === ({ graph:'graphs',executor:'executor',observe:'observe',async:'async',coro:'coroutines',memory:'memory',config:'build' }[entry.group] || 'concepts'))
    const category = tr(...groups[entry.group])
    body = `<div class="row muted">${category} · ${entry.kind === 'macro' ? 'macro' : 'tfl::' + esc(id)} ${sourceLink(entry.path,entry.line,entry.path.split('/').pop()+':'+entry.line)}</div>
      ${entry.group==='internal' ? `<div class="callout">${tr('仅供理解内部实现，不属于稳定的用户接口。','Internal implementation, not a stable user API.')}</div>` : ''}
      ${subsection('declaration',tr('声明','Declaration'),`<pre class="signature"><code>${esc(entry.signature)}</code></pre>${lang() ? `<p>${esc(apiSummary(entry))}</p>` : ''}${sourceDocs(entry.doc)}`)}
      <div class="related">${tutorial ? link('guide/'+tutorial[0],local(tutorial)) : link('guide',title('guide'))}${id==='Flow' ? link('api/FlowBuilder/emplace','FlowBuilder::emplace') : ''}${tutorial?.[5] ? link(`examples/${tutorial[5]}`,tr('完整示例','Full example')) : ''}</div>`
    for (const [name,items] of Object.entries(members)) {
      const note = lang() && memberNotes[name] ? `<p>${memberNotes[name]}</p>` : ''
      body += subsection(encodeURIComponent(name),name,note+items.map(item => `<div class="overload">${sourceLink(entry.path,item.line,'L'+item.line)}<pre class="signature"><code>${esc(item.signature)}</code></pre>${sourceDocs(item.doc)}</div>`).join(''))
    }
  }
  const dispose = layout(page,'api',index,id,part,body,search)
  page.querySelector('.api-filter').oninput = event => {
    const query = event.target.value.trim().toLowerCase().replace(/^tfl::/,'')
    page.querySelectorAll('.sidebar details').forEach(group => {
      group.querySelectorAll('a').forEach(anchor => {
        const record = api.find(item=>item.name===anchor.textContent)
        anchor.hidden = !anchor.textContent.toLowerCase().includes(query) && !record?.items.some(item=>`${record.name}::${item.name}`.toLowerCase().includes(query))
      })
      group.hidden = !group.querySelector('a:not([hidden])')
      group.open = true
    })
    page.querySelector('.sidebar [role=status]').hidden = !!page.querySelector('.sidebar details:not([hidden])')
  }
  return dispose
}

export async function cookbook(page, id, part) {
  const { default: sources } = await import('./generated/examples.json')
  const index = examples.map(([group,level,zh,en],position) => {
    const number = sources[position].name.slice(0,2)
    return Object.assign([number,`${number}  ${zh}`,`${number}  ${en}`],{ group:tr(...categories[group]) })
  })
  if (id) {
    const item = sources.find(item=>item.name.startsWith(id+'_'))
    if (!item) throw new Error('404')
    const [group,level,,,zh,en] = examples[+id-1]
    const target = item.name.slice(0,-4)
    const cmd = `cmake -S . -B build/examples -DCMAKE_BUILD_TYPE=Release -DTFL_BUILD_EXAMPLES=ON -DTFL_EXAMPLES_RUN_TARGETS=ON\ncmake --build build/examples --config Release --target run_example_${target}`
    const body = `<div class="row muted">${tr(...categories[group])} · ${levels()[level]} ${sourceLink('examples/'+item.name)}</div>`
      + subsection('result',tr('运行说明','What to expect'),`<p>${tr(zh,en)}</p>${id === '01' ? '<div class="flow-line"><span>A</span> → <span>B ∥ C</span> → <span>D</span></div>' : ''}`)
      + subsection('build',tr('在仓库根目录运行','From the repository root'),code(cmd,'Shell','bash'))
      + subsection('source',tr('完整源码','Full source'), code(item.file,item.name))
    return layout(page,'examples',index,id,part,body)
  }
  page.innerHTML = `<section class="wrap section">${heading('examples',tr('按场景和难度查找完整的 C++ 程序，查看源码、构建命令与运行说明。','Explore complete C++ programs, build instructions and expected behavior.'))}
    <div class="row filters"><input type="search" aria-label="${tr('搜索示例','Search examples')}" placeholder="${tr('搜索示例或函数…','Search examples or functions…')}">${[categories.map(row=>tr(...row)),levels()].map((values,position) => `<select aria-label="${position ? tr('难度','Level') : tr('场景','Category')}"><option value="">${position ? tr('全部难度','All levels') : tr('全部场景','All categories')}</option>${values.map((value,index)=>`<option value="${index}">${value}</option>`).join('')}</select>`).join('')}<span class="count muted" role="status"></span></div><div class="recipe-list"></div></section>`
  function filter() {
    const query = page.querySelector('input').value.trim().toLowerCase()
    const options = [...page.querySelectorAll('select')].map(select => select.value)
    const visible = index.filter((row,position) => options.every((option, key)=> !option || +option === examples[position][key]) && (examples[position].join(' ') + sources[position].name + sources[position].file).toLowerCase().includes(query))
    page.querySelector('.count').textContent = `${visible.length} / ${index.length}`
    page.querySelector('.recipe-list').innerHTML = visible.map(row => `<a href="#/examples/${row[0]}"><span>${row[0]}</span><strong>${esc(local(row).slice(4))}</strong><small>${row.group}</small><small>${levels()[examples[+row[0]-1][1]]}</small>${icon('ArrowUpRight',16)}</a>`).join('') || `<p>${tr('没有匹配的示例。','No matching examples.')}</p>`
  }
  page.oninput = filter
  filter()
}

export async function project(page, id) {
  const archiveTitle = tr('历史文档','Guide archive')
  if (id) {
    const { default: archives } = await import('./generated/archives.json')
    if (!Object.hasOwn(archives,id)) throw new Error('404')
    const { date, pages } = archives[id]
    const position = meta.archives.indexOf(id)
    const newer = meta.archives[position-1], older = meta.archives[position+1]
    page.innerHTML = `<article class="wrap archive section">${link('project',title('project'))}
      <h1>${archiveTitle} · ${date}</h1>
      <div class="related">
        ${link('guide',tr('当前文档','Current guide'))}
        ${newer ? link('project/'+newer,tr('较新文档','Newer guide')) : ''}
        ${older ? link('project/'+older,tr('较早文档','Older guide')) : ''}
        <a href="${source(readme(),null,id)}">${tr('查看原文','View source')} ↗</a>
      </div>${pages[lang()]}</article>`
    enhance(page.querySelector('article'))
    return
  }
  const sections = await guideSections()
  page.innerHTML = `<article class="wrap archive section"><h1>${title('project')}</h1>
    <div class="related">
      ${meta.archives.length ? link('project/'+meta.archives[0],archiveTitle) : ''}
      <a href="${meta.repo}/commits/${meta.commit}">${tr('提交历史','Commit log')} ↗</a>
      <a href="${meta.repo}/releases">GitHub Releases ↗</a>
      <a href="${meta.repo}/actions">CI ↗</a>
    </div>
    ${subsection('platform',tr('兼容性','Compatibility'),sections.requirements.html)}
    ${subsection('roadmap',tr('开发路线','Roadmap'),`<p>${tr('当前指南描述已实现的功能；内部类不承诺接口稳定。实验室仅用于教学，不是运行时。后续提案以仓库问题和合并记录为准，未合并的提案不代表发布承诺。','The current guide describes implemented behavior. Internals may change. The playground is educational, not the runtime. Track proposals in issues and merged changes; open proposals are not release commitments.')}</p><a href="${meta.repo}/issues">GitHub Issues ↗</a>`)}
    ${subsection('faq',tr('常见问题','FAQ'),`<h3>${tr('可以并发提交同一张图吗？','Can I submit the same graph concurrently?')}</h3><p>${tr('不可以。上一轮完成后再复用，或使用独立物理图。','No. Wait for completion or use physically independent graphs.')}</p><h3>${tr('为什么单线程等待会卡住？','Why does waiting stall a single worker?')}</h3><p>${tr('阻塞的 Worker 无法调度子任务。使用 cowait、corun 或协程 join。','Blocking prevents the worker from running its children. Use cowait, corun or coroutine join.')}</p>`)}
    ${subsection('contribute',sections.contribute.title,sections.contribute.html+sections.license.html)}</article>`
  enhance(page.querySelector('article'))
}
