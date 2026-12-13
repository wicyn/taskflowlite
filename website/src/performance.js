import { tr, lang, icon, esc, heading, code, download, notify, readLocal, source, meta } from './ui.js'
import { parseResults, metrics } from './measure.js'
import measured from './generated/measured.json'
import history from './generated/history.json'
import rawLog from '../data/1d00c97-msvc.txt?raw'
import './workspace.css'

const number = value => value == null ? '—' : value.toLocaleString('en-US',{maximumFractionDigits:4})
const imports = []
const workloads = [
  ['静态任务图', 'Static graphs', /^0[1-9]/],
  ['控制流与子图', 'Control flow and subgraphs', /^1[0-3]$/],
  ['并行算法', 'Parallel patterns', /^1[5-9]$/],
  ['调度与内存开销', 'Scheduling and memory', /^(14|20)$/],
]
export function performance(page) {
  const sets = [
    { title:tr('本机实测','Local measurements'), version:'1d00c97',rows:measured,environment:'Intel Core i7-9750H · 12 logical CPUs · Windows x64 10.0.26300 · MSVC 19.44.35223 · Release · /O2',
      note:tr('同一二进制完整运行三次，显示总耗时中位数及最小–最大值，全部开启计数校验。结果仅代表本机当次负载。','Three full runs of one binary, with counters verified. Values are medians with min–max ranges. Results reflect this machine and load only.') },
    { title:tr('历史对照 · README','Historical · README'), version:tr('未记录提交','No revision recorded'), baseline:'Taskflow',rows:history,environment:'Intel Core i7-9750H · 6C / 12T · Windows 11 · MSVC 2022 · /O2',
      note:tr('仓库历史记录，缺少精确版本与分布。仅在原表同一行内比较，不能作为当前版本的加速承诺。','Historical reference only. Exact revisions and distributions are unknown. Compare within the original rows, not across datasets.') },
    ...imports,
  ]
  const metricsList = {ms:tr('总耗时 · ms','Total · ms'),throughput:tr('吞吐量 · 次/s','Rate · runs/s'),latency:tr('平均耗时 · µs/次','Mean · µs/run'),ratio:tr('基准 / 当前 · ×','Baseline / current · ×'),scaling:tr('单线程 / 当前 · ×','1 thread / current · ×'),bytes:tr('内存 · B','Memory · B')}
  page.innerHTML = `<div class="workspace">${heading('performance',tr('按工作负载查看计时结果，或导入同条件下的两组测量。数据只在本地处理。','Inspect workloads or import comparable results. Data stays in your browser.'))}
    <div class="row toolbar"><select id="dataset" aria-label="${tr('数据集','Dataset')}"></select><button class="btn" id="import">${icon('Upload',16)}${tr('导入数据','Import data')}</button><input hidden type="file" accept=".json,.log,.txt"><button class="btn" id="save">${icon('Download',16)}${tr('导出结果','Export results')}</button></div>
    <div class="pane benchmark"><div class="context"></div><div class="row filters-perf"><input type="search" placeholder="${tr('筛选场景…','Find a workload…')}" aria-label="${tr('场景','Workload')}">
      <select id="workload" aria-label="${tr('场景类别','Category')}"><option value="">${tr('全部类别','All categories')}</option>${workloads.map(([zh,en],index)=>`<option value="${index}">${tr(zh,en)}</option>`).join('')}</select>
      <select id="threads" aria-label="${tr('线程数','Threads')}"></select><select id="metric" aria-label="${tr('指标','Metric')}">${Object.entries(metricsList).map(([key,label])=>`<option value="${key}">${label}</option>`).join('')}</select>
      <select id="sort" aria-label="${tr('排序','Sort')}"><option value="0">${tr('场景编号','ID')}</option><option value="-1">${tr('从高到低','Highest first')}</option><option value="1">${tr('从低到高','Lowest first')}</option></select><label>${tr('缩放','Zoom')} <input type="range" min="1" max="4" value="1" step=".25"></label></div>
    <div class="scroll results-table"></div><p class="muted">${tr('10、11、13 按内部迭代次数，其余按图执行次数计算。平均耗时不是单任务延迟。扩展比只对同 ID、同次数且有单线程基线的记录计算。','10, 11 and 13 count inner iterations. Others count graph runs. Means are not task latency. Scaling requires the same ID and count at one thread.')}</p></div>
    <details class="pane"><summary>${tr('复现测量与导入格式','Reproduction and import format')}${icon('ChevronDown')}</summary><p>${tr('仓库根目录，先构建计时程序，再连续执行三次。计时包括提交和等待，不含静态构图；不要用 --smoke 结果比较性能。','From the repository root, build the benchmark and run it three times. Submission and waiting are timed, static construction is not. Do not compare smoke runs.')}</p>
      ${code('cmake -S website/tests/cpp -B build/website-cpp -G "Visual Studio 17 2022" -A x64\ncmake --build build/website-cpp --config Release --target bench_site\n1..3 | ForEach-Object { .\\build\\website-cpp\\Release\\bench_site.exe }','PowerShell','plaintext')}
      <p>${tr('支持完整、校验通过的 bench_taskflowlite / bench_taskflow 标准输出，或下列 JSON。lite、base 均为总毫秒数，bytes 为可选的实测字节数。对比版本或库时，请保持硬件、编译选项、工作量和校验方式一致。','Import verified bench_taskflowlite / bench_taskflow output or JSON. lite and optional base are total milliseconds; bytes is optional measured memory. Compare versions or libraries only with matching hardware, flags, workload and verification.')}</p>
      ${code(JSON.stringify({environment:sets[0].environment,rows:[{...measured[0],name:measured[0].name[lang()],samples:undefined}]},null,2),'JSON','plaintext')}
      <a class="text-link" href="${source('benchmarks/README.md')}">${tr('完整基准说明','Benchmark notes')}${icon('ExternalLink',15)}</a></details></div>`
  const get = selector=>page.querySelector(selector)
  let selected, visible
  function choose(index) {
    selected = sets[index]
    get('#dataset').innerHTML = sets.map((set,position)=>`<option value="${position}" ${index===position?'selected':''}>${esc(set.title)}</option>`).join('')
    const links = index===0 ? `<a class="text-link" href="${meta.repo}/commit/${selected.version}">${tr('实测提交','Benchmark commit')} ↗</a><button class="text-link" id="raw-log">${tr('原始输出','Raw log')}${icon('Download',14)}</button>` : index===1 ? `<a class="text-link" href="${source(tr('README.md','README.en.md'))}">README ↗</a>` : ''
    get('.context').innerHTML = `${links ? `<div class="row">${links}</div>` : ''}<p>${esc(selected.environment || tr('未提供环境','Environment not provided'))}</p><p class="muted">${esc(selected.note||tr('用户导入，测量条件未经网站验证。','User import. Conditions not verified.'))}</p>`
    if (index===0) get('#raw-log').onclick = ()=>download('1d00c97-msvc.txt',rawLog)
    get('#threads').innerHTML = `<option value="">${tr('全部线程','All threads')}</option>` + [...new Set(selected.rows.map(row=>row.threads))].sort((first,second)=>first-second).map(count=>`<option value="${count}">${count} ${tr('线程','threads')}</option>`).join('')
    get('#metric').value = 'ms'
    get('#workload').hidden = index > 1
    get('#workload').value = ''
    get('[type=search]').value = ''
    for (const option of get('#metric').options) option.disabled = !selected.rows.some(row=>metrics(row,selected.rows)[option.value]!=null)
    render()
  }
  function render() {
    const metric = get('#metric').value, threads = +get('#threads').value, sort = +get('#sort').value, query = get('[type=search]').value.toLowerCase().trim()
    const category = workloads[get('#workload').value]?.[2]
    visible = selected.rows.map(row => ({...row,name:Array.isArray(row.name)?row.name[lang()]:row.name,value:metrics(row,selected.rows)[metric]}))
      .filter(row=>(!threads || row.threads===threads) && (!category || category.test(row.id)) && `${row.id} ${row.name}`.toLowerCase().includes(query))
    visible.sort((first,second)=> {
      if (!sort) return first.id.localeCompare(second.id)
      if (first.value == null || second.value == null) return Number(first.value == null)-Number(second.value == null)
      return sort*(first.value-second.value)
    })
    const compare = metric==='ms' && selected.rows.some(row=>row.base)
    const max = Math.max(...visible.flatMap(row=>[row.value||0,compare?row.base||0:0]))||1
    const bar = value=> value == null ? '' : `<i style="width:${value/max*100}%"></i>`
    get('#save').disabled = !visible.length
    get('.results-table').style.setProperty('--chart-zoom',get('[type=range]').value)
    get('.results-table').innerHTML = !visible.length ? `<p>${tr('未匹配到场景。','No matching workloads.')}</p>` : `<table><thead><tr><th>${tr('场景','Workload')}</th><th>${tr('线程 × 次数','Threads × count')}</th><th style="min-width:${220*get('[type=range]').value}px">${metricsList[metric]}</th><th>${tr('数值','Value')}</th>${compare?`<th>${esc(selected.baseline||tr('基线','Baseline'))}</th>`:selected===sets[0] && metric==='ms'?'<th>Min – Max</th>':''}</tr></thead><tbody>${visible.map(row=>`<tr><td><small>${esc(row.id)}</small> ${esc(row.name)}</td><td>${row.threads} × ${number(row.count)}</td><td class="bars">${bar(row.value)}${compare?bar(row.base):''}</td><td>${number(row.value)}</td>${compare?`<td>${number(row.base)}</td>`:row.samples && metric==='ms'?`<td>${number(row.samples[0])} – ${number(row.samples.at(-1))}</td>`:''}</tr>`).join('')}</tbody></table>`
  }
  get('#dataset').onchange = event=>choose(+event.target.value)
  get('.filters-perf').oninput = render
  get('#save').onclick = ()=>download('benchmarks.json',JSON.stringify({ ...selected,metric:get('#metric').value,rows:visible },null,2),'application/json')
  get('#import').onclick = ()=>get('[type=file]').click()
  get('[type=file]').onchange = async event => {
    const file = event.target.files[0]
    if (!file) return
    try {
      const data = { ...parseResults(await readLocal(file)),title:file.name }
      sets.push(data); imports.push(data); choose(sets.length-1)
    } catch { notify(tr('请导入有效 JSON 或通过校验的完整对比基准输出。','Use valid JSON or a verified full comparison benchmark log.')) }
    event.target.value = ''
  }
  choose(0)
}
