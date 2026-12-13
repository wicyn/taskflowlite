import { tr, esc, link, icon, code, download, heading, readLocal, notify } from './ui.js'
import { parseTrace } from './measure.js'
import { generateD2, parseD2, arrange } from './graph.js'
import { currentGraph, replaceGraph, drawGraph, bounds, errorText } from './studio.js'
import './workspace.css'

export function tools(page, id = 'cmake') {
  const modes = [['cmake','Settings2','CMake 配置','CMake',cmake],['d2','Network','D2 可视化','D2 viewer',d2],['trace','Activity','执行记录','Trace viewer',trace]]
  const panel = modes.find(row=>row[0]===id)
  if (!panel) throw new Error('404')
  page.innerHTML = `<div class="workspace">${heading('tools',tr('生成可复制的构建配置，查看依赖关系与执行记录。所有输入均在浏览器内处理。','Create build configurations, inspect dependencies and analyze traces. Inputs stay in your browser.'))}
    <div class="tabs work-tabs">${modes.map(([key,symbol,zh,en])=>`<a href="#/tools/${key}" ${id===key?'aria-current="page"':''}>${icon(symbol,17)}${tr(zh,en)}</a>`).join('')}<a href="#/lab/graph">${icon('CodeXml',17)}${tr('任务图与代码生成','Graph to C++')}</a></div><div class="work-panel"></div></div>`
  panel[4](page.querySelector('.work-panel'))
}

function cmake(root) {
  const fields = ['TFL_ENABLE_EXCEPTIONS','TFL_ENABLE_ASSERT','TFL_ENABLE_WORK_EXECUTION_CHECK','TFL_USE_WORKER_TLS','TFL_ENABLE_GLOBAL_MEMORY_POOL']
  root.innerHTML = `<div class="tool-grid"><div class="pane"><h3>${tr('项目设置','Project settings')}</h3>
    <label>${tr('可执行目标名','Executable name')}<input id="target" value="my_app" maxlength="64"></label>
    <label>${tr('集成方式','Integration')}<select id="mode"><option value="sub">add_subdirectory</option><option value="package">find_package</option></select></label>
    <label>${tr('默认队列容量','Default queue capacity')}<select id="capacity">${[256,512,1024,2048,4096,8192].map(number=>`<option ${number===1024?'selected':''}>${number}</option>`).join('')}</select></label>
    ${fields.map(key=>`<label><a href="#/api/${key}">${key} ↗</a><select id="${key}"><option value="">${tr('跟随默认值','Default')}</option><option value="1">1 · ON</option><option value="0">0 · OFF</option></select></label>`).join('')}</div><div><div class="configuration"></div><p class="callout">${tr('所有使用库的翻译单元必须保持宏配置一致。开启异常需要编译器支持；关闭库异常不会自动关闭编译器异常。','Match macro settings across all translation units. Enabling exceptions requires compiler support. Disabling library exceptions does not change compiler flags.')}</p>${link('guide/install',tr('查看集成说明','Integration guide'))}</div></div>`
  const value = key=>root.querySelector('#'+key).value
  function refresh() {
    const target = value('target'), sub = value('mode')==='sub'
    const display = root.querySelector('.configuration')
    if (!/^[a-zA-Z_][\w-]*$/.test(target) || /^(all|clean|install|test|help|package|edit_cache|rebuild_cache|taskflowlite)$/i.test(target)) {
      display.innerHTML = `<p class="callout">${tr('请使用非保留目标名，以英文字母或下划线开头，仅包含字母、数字、连字符和下划线。','Use a non-reserved target starting with a letter or underscore. Only letters, digits, hyphens and underscores are allowed.')}</p>`
      return
    }
    const flags = fields.filter(key=>value(key)).map(key=>`${key}=${value(key)}`)
    if (value('capacity')!=='1024') flags.push('TFL_DEFAULT_QUEUE_SIZE='+value('capacity'))
    const settings = flags.length ? `\ntarget_compile_definitions(${target} PRIVATE\n    ${flags.join('\n    ')}\n)` : ''
    const cmake = `cmake_minimum_required(VERSION 3.21)\nproject(${target} LANGUAGES CXX)\n\n${sub?'add_subdirectory(external/taskflowlite)':'find_package(TaskflowLite CONFIG REQUIRED)'}\nadd_executable(${target} main.cpp)\ntarget_link_libraries(${target} PRIVATE TaskflowLite::taskflowlite)${settings}`
    const commands = `${sub?'git clone https://github.com/wicyn/taskflowlite.git external/taskflowlite\n':''}cmake -S . -B build -DCMAKE_BUILD_TYPE=Release${sub?'':' -DCMAKE_PREFIX_PATH=/absolute/path/to/install'}\ncmake --build build --config Release`
    display.innerHTML = code(cmake,'CMakeLists.txt','cmake') + code(commands,'Shell','bash') + `<button class="btn" id="download">${icon('Download',16)}CMakeLists.txt</button>`
    display.querySelector('button#download').onclick = ()=>download('CMakeLists.txt',cmake+'\n')
  }
  root.oninput = refresh
  refresh()
}

function d2(root) {
  root.innerHTML = `<div class="tool-grid"><div class="pane"><h3>${tr('D2 源码','D2 source')}</h3><textarea rows="14" aria-label="D2" spellcheck="false"></textarea><div class="row"><button class="btn" id="load">${icon('Upload',15)}${tr('打开文件','Open file')}</button><input hidden type="file" accept=".txt,.d2,.log"><button class="btn" id="save">${icon('Download',16)}D2</button></div></div>
    <div><div class="board"><svg class="canvas" aria-label="D2"></svg></div><div class="row statusbar"><span role="status"></span><button class="btn primary">${tr('在工作室编辑','Edit in Studio')}</button></div>
    <p class="callout">${tr('支持简单标识符、有向边、引号标签和 Flow::dump() 的任务拓扑。按扁平图预览，忽略样式、分组和分支语义；有环图仅预览，不转换为普通 DAG。','Supports simple IDs, directed edges, quoted labels and task topology from Flow::dump(). Flattens groups and ignores styles and branch semantics. Cyclic graphs are preview-only.')}</p></div></div>`
  const text = root.querySelector('textarea'), board = root.querySelector('svg.canvas'), submit = root.querySelector('.primary'), status = root.querySelector('[role=status]')
  text.value = generateD2(currentGraph())
  let graph
  function render() {
    submit.disabled = true
    try {
      const data = parseD2(text.value)
      try {
        graph = arrange(data)
        status.textContent = `${data.nodes.length} ${tr('节点','tasks')} · ${data.edges.length} ${tr('依赖','edges')}`
        submit.disabled = false
      } catch {
        graph = { ...data,nodes:data.nodes.map((node,index)=>({...node,left:index%5*165,top:Math.floor(index/5)*108})) }
        status.textContent = errorText(new Error('cycle'))
      }
      const frame = bounds(graph)
      board.setAttribute('viewBox',`${frame.left-frame.width/2} ${frame.top-frame.height/2} ${frame.width} ${frame.height}`)
      board.innerHTML = drawGraph(graph)
    } catch (error) { status.textContent = errorText(error); board.replaceChildren() }
  }
  text.oninput = render
  submit.onclick = () => { replaceGraph(graph); location.hash = '/lab/graph' }
  root.querySelector('#save').onclick = ()=>download('flow.d2',text.value)
  root.querySelector('#load').onclick = ()=>root.querySelector('input').click()
  root.querySelector('input').onchange = async event => {
    try { if (event.target.files[0]) { text.value = await readLocal(event.target.files[0]); render() } } catch (error) { notify(error.message) }
    event.target.value = ''
  }
  render()
}

function trace(root) {
  root.innerHTML = `<div class="pane"><h3>${tr('导入带时间戳的执行记录','Import timestamped events')}</h3><p>${tr('读取 Chrome Trace Event JSON 的完整区间事件（ph = X，ts 和 dur 单位为微秒）。pid:tid 作为 Worker 标识；可选 args.ready_us 用于计算就绪到开始的间隔。','Reads complete Chrome Trace Event JSON intervals (ph = X, ts and dur in microseconds). Worker ID is pid:tid. Optional args.ready_us measures ready-to-start delay.')}</p>
    <div class="row"><input type="file" aria-label="Trace JSON" accept=".json"><small>JSON · ≤ 5 MiB · ≤ 30,000 events</small></div>
    <div class="trace-result" role="status"></div><p class="muted">${tr('示例 21 的文本日志没有逐事件时间戳，不能还原时间线。这里不推算调度开销；等待时间也包含排队等因素。利用率按每个线程上区间的并集计算。','Example 21 logs lack event timestamps and cannot reconstruct a timeline. Queue delays are not isolated scheduler overhead. Utilization uses the union of each thread’s intervals.')}</p>${link('examples/21',tr('查看观察者示例','Observer example'))}</div>`
  const result = root.querySelector('.trace-result')
  root.querySelector('input').onchange = async event => {
    if (!event.target.files[0]) return
    try {
      const {tasks,lanes,start,elapsed,parallelism} = parseTrace(await readLocal(event.target.files[0]))
      result.innerHTML = `<div class="row statusbar">${tasks.length} ${tr('事件','events')} · ${elapsed.toFixed(2)} µs · ${tr('平均并行度','Mean parallelism')} ${parallelism.toFixed(2)}<button class="btn">${icon('Download',15)}JSON</button></div><div class="timeline">${lanes.map(lane=>`<div class="lane"><span>${esc(lane.worker)} · ${(lane.busy/elapsed*100).toFixed(1)}%</span><div>${lane.events.map(task=>`<b title="${esc(task.name)} · ${task.duration} µs" style="left:${(task.start-start)/elapsed*100}%;width:${task.duration/elapsed*100}%">${esc(task.name)}</b>`).join('')}</div></div>`).join('')}</div>
        <div class="scroll"><table><thead><tr><th>${tr('任务','Task')}</th><th>Worker</th><th>${tr('开始','Start')} · µs</th><th>${tr('时长','Duration')} · µs</th><th>${tr('等待','Wait')} · µs</th></tr></thead><tbody>${tasks.slice(0,500).map(task=>`<tr><td>${esc(task.name)}</td><td>${esc(task.worker)}</td><td>${task.start}</td><td>${task.duration}</td><td>${task.wait??'—'}</td></tr>`).join('')}</tbody></table></div>${tasks.length>500?tr('表格仅展示前 500 项，导出包含全部。','Table limited to 500 rows. Export includes all events.'):''}`
      result.querySelector('button').onclick = ()=>download('trace-analysis.json',JSON.stringify({tasks,elapsed,parallelism,utilization:lanes.map(lane=>({worker:lane.worker,ratio:lane.busy/elapsed}))},null,2),'application/json')
    } catch { result.textContent = tr('无法解析。请检查大小和完整区间事件的字段。','Could not parse. Check size and complete event fields.') }
    event.target.value = ''
  }
}
