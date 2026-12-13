import { tr, icon, esc, tool, code, notify, readLocal, download, link } from './ui.js'
import { sample, analyze, arrange, generateCpp, generateD2 } from './graph.js'

const history = [], future = []
let graph = sample()
try {
  const stored = JSON.parse(sessionStorage.getItem('tfl-graph'))
  if (stored) { analyze(stored); graph = stored }
} catch {}
export const currentGraph = () => graph
function persist() {
  try { sessionStorage.setItem('tfl-graph',JSON.stringify(graph)) } catch {}
}
export function replaceGraph(next) {
  analyze(next)
  history.push(graph)
  if (history.length > 80) history.shift()
  future.length = 0
  graph = next
  persist()
}
export function errorText(error) {
  return ({ cycle:tr('检测到环路，普通依赖必须构成 DAG。','Cycle detected. Ordinary dependencies must form a DAG.'),
    duplicate:tr('这条依赖已存在。','This dependency already exists.'),
    format:tr('图数据无效。最多 80 个节点、800 条边；时长为 1–99。','Invalid graph. Limit: 80 nodes, 800 edges and durations of 1–99.'),
    d2:tr('无法识别 D2。请检查格式。','Unrecognized D2. Check the syntax.'),
  })[error.message] || tr('无法读取，请检查文件格式。','Cannot read this format.')
}
const shortName = name => name.length > 9 ? name.slice(0,8)+'…' : name
export function drawGraph(model, selected, connection, status = {}) {
  const records = new Map(model.nodes.map(node=>[node.id,node]))
  return `<defs><marker id="arrow" markerWidth="7" markerHeight="7" refX="6" refY="3" orient="auto"><path d="M0 0L6 3L0 6Z" fill="var(--muted)"/></marker></defs>
  ${model.edges.map(([from,to],index) => {
    const start = records.get(from), end = records.get(to)
    const first = start.left+54, last = end.left-57
    const delta = Math.max(Math.abs(last-first)*.45,25)
    const path = `M${first},${start.top} C${first+delta},${start.top} ${last-delta},${end.top} ${last},${end.top}`
    return `<g data-edge="${index}"><path d="${path}" fill="none" stroke="var(--muted)" stroke-width="1.6" marker-end="url(#arrow)"/><path d="${path}" fill="none" stroke="transparent" stroke-width="15"/></g>`
  }).join('')}
  ${model.nodes.map(node => `<g transform="translate(${node.left} ${node.top})" data-node="${node.id}" class="graph-node ${node.id===selected?'chosen':''} ${node.id===connection?'origin':''} ${status[node.id] || ''}">
    <title>${esc(node.name)}</title><rect x="-50" y="-30" width="100" height="60" rx="10"/><text y="-3">${esc(shortName(node.name))}</text><text class="duration" y="16">${node.duration} tick${node.duration>1?'s':''}</text>
    <circle cx="-50" r="4"/><circle class="port" cx="50" r="6"/>
  </g>`).join('')}`
}
export function bounds(model) {
  const lefts = model.nodes.map(node=>node.left), tops = model.nodes.map(node=>node.top)
  const left = Math.min(0,...lefts), top = Math.min(0,...tops)
  const width = Math.max(0,...lefts)-left, height = Math.max(0,...tops)-top
  return { left:left+width/2, top:top+height/2, width:Math.max(450,width+175,height*2.2+190), height:height+160 }
}
export function studio(root) {
  let selected = graph.nodes[0]?.id, connection = null, drag, view = bounds(graph), zoom = 1, output = 'cpp'
  const button = (action,label,symbol) => `<button type="button" class="btn" data-action="${action}">${icon(symbol,16)}${label}</button>`
  root.innerHTML = `<div class="toolbar row"><button class="btn primary" data-action="add" draggable="true">${icon('Plus',16)}${tr('添加任务','Add task')}</button>
    ${tool('undo','Undo2',tr('撤销','Undo'))}${tool('redo','Redo2',tr('重做','Redo'))}
    ${button('layout',tr('自动布局','Arrange'),'Workflow')}${tool('out','Minus',tr('缩小','Zoom out'))}<span class="zoom"></span>${tool('in','Plus',tr('放大','Zoom in'))}${tool('fit','Maximize',tr('适应画布','Fit view'))}
    <span class="spacer"></span>${button('import',tr('导入','Import'),'Upload')}${button('export',tr('导出','Export'),'Download')}${tool('reset','RotateCcw',tr('恢复示例','Restore example'))}<input type="file" accept=".json" hidden></div>
    <div class="studio-grid"><div class="board"><svg class="canvas" aria-label="${tr('任务图编辑区','Graph canvas')}" tabindex="0"></svg><div class="board-tip"></div></div><aside class="inspector"></aside></div>
    <div class="statusbar row"></div><div class="row output-tabs"><div class="tabs"><button data-action="cpp">C++</button><button data-action="d2">D2</button></div><small>${tr('生成普通 DAG，任务体输出名称，不包含模拟耗时。','Generates a DAG that prints task names. Simulation durations are not emitted.')}</small></div><div class="output"></div>`
  const get = selector => root.querySelector(selector)
  const svg = get('.canvas')
  const action = key => get(`[data-action="${key}"]`)
  const fit = () => { view = bounds(graph); zoom = 1 }
  function paint(model = graph) {
    const width = view.width / zoom, height = Math.max(view.height,view.width*.44) / zoom
    svg.setAttribute('viewBox',`${view.left-width/2} ${view.top-height/2} ${width} ${height}`)
    svg.innerHTML = drawGraph(model,selected,connection)
    get('.zoom').textContent = Math.round(zoom*100)+'%'
    get('.board-tip').textContent = connection ? tr('选择后继节点，或按 Esc 取消','Choose a successor or press Esc') : tr('拖动节点 · 点击右侧圆点连线 · 双击空白处添加','Drag tasks · Click an output port to link · Double-click to add')
  }
  function update() {
    const { records,critical,length } = analyze(graph)
    const node = records.get(selected) ?? graph.nodes[0]
    selected = node?.id
    paint()
    action('undo').disabled = !history.length
    action('redo').disabled = !future.length
    action('export').disabled = !node
    const options = graph.nodes.map(item=>`<option value="${item.id}" ${item.id===selected?'selected':''}>${esc(item.name)} · #${item.id}</option>`).join('')
    get('.inspector').innerHTML = !node ? `<p>${tr('添加第一个任务。','Add your first task.')}</p>` : `<div class="row"><h3>${tr('节点属性','Task details')}</h3>${tool('delete','Trash2',tr('删除节点','Delete task'))}</div>
      <label>${tr('当前任务','Selection')}<select id="select-node">${options}</select></label>
      <label>${tr('名称','Name')}<input id="name" maxlength="48" value="${esc(node.name)}"></label>
      <label>${tr('模拟时长','Duration')} · ticks<input id="duration" type="number" min="1" max="99" value="${node.duration}"></label>
      <label>${tr('添加后继','Add successor')}<select id="successor"><option value="">${tr('选择节点…','Choose task…')}</option>${options.replace(/<option [^>]*selected[^>]*>[^<]*<\/option>/,'')}</select></label>
      <div class="edge-list">${graph.edges.map(([from,to],index)=>[from,to].includes(selected) ? `<div class="row"><span>${esc(records.get(from).name)} → ${esc(records.get(to).name)}</span>${tool('unlink','Unlink',tr('移除依赖','Remove dependency'),`data-index="${index}"`)}</div>` : '').join('')}</div>`
    get('.statusbar').innerHTML = `<span>${graph.nodes.length} ${tr('节点','tasks')} · ${graph.edges.length} ${tr('依赖','edges')}</span><span>${tr('关键路径','Critical path')} · ${length} ticks: ${critical.map(id=>esc(records.get(id).name)).join(' → ')||'—'}</span>${link('lab/scheduler',tr('模拟调度','Simulate'))}`
    action('cpp').setAttribute('aria-pressed',output==='cpp')
    action('d2').setAttribute('aria-pressed',output==='d2')
    get('.output').innerHTML = node ? (output==='cpp' ? code(generateCpp(graph)) : code(generateD2(graph),'flow.d2','plaintext')) : ''
  }
  function change(next, reset = false) {
    connection = null
    try { replaceGraph(next); if (reset) fit() } catch (error) { notify(errorText(error)) }
    update()
  }
  function add(position) {
    if (graph.nodes.length >= 80) return notify(errorText(new Error('format')))
    const ids = new Set(graph.nodes.map(node=>node.id))
    selected = Math.max(0,...ids)+1
    if (selected > 1e7) {
      selected = 1
      while (ids.has(selected)) selected++
    }
    const next = { ...graph, nodes:[...graph.nodes,{ id:selected,name:`Task ${selected}`,duration:1,...position }] }
    change(position ? next : arrange(next), !position)
  }
  const connect = (from,to) => change({ ...graph, edges:[...graph.edges,[from,to]] })
  function remove() {
    if (selected) change({ nodes:graph.nodes.filter(node=>node.id!==selected), edges:graph.edges.filter(edge=>!edge.includes(selected)) })
  }
  root.onclick = event => {
    const button = event.target.closest('button')
    const key = button?.dataset.action
    if (!key || key==='copy') return
    if (key === 'add') return add()
    if (key === 'delete') return remove()
    if (key === 'unlink') return change({ ...graph, edges:graph.edges.filter((_,index)=>index!==+button.dataset.index) })
    if (key === 'layout') return change(arrange(graph),true)
    if (key === 'reset') return change(sample(),true)
    if (key === 'import') return get('[type=file]').click()
    if (key === 'export') return download('taskflowlite.json',JSON.stringify(graph,null,2),'application/json')
    if (key === 'undo' || key === 'redo') {
      const [before,after] = key === 'undo' ? [history,future] : [future,history]
      if (before.length) { after.push(graph); graph = before.pop(); persist(); connection = null; fit() }
    }
    if (key === 'in' || key === 'out') zoom = Math.min(5,Math.max(.25,zoom*(key==='in'?1.25:.8)))
    if (key === 'fit') fit()
    if (['cpp','d2'].includes(key)) output = key
    update()
  }
  root.onchange = async event => {
    const input = event.target
    if (input.type === 'file' && input.files[0]) {
      try {
        const imported = JSON.parse(await readLocal(input.files[0]))
        analyze(imported)
        change(imported.nodes.every(node=>node.left!=null && node.top!=null) ? imported : arrange(imported),true)
      } catch (error) { notify(errorText(error)) }
      input.value = ''
    }
    if (input.id==='select-node') { selected = +input.value; connection = null; update() }
    if (input.id==='successor' && input.value) connect(selected,+input.value)
    if (input.id==='name' || input.id==='duration') change({ ...graph,nodes:graph.nodes.map(node=>node.id!==selected ? node : {...node,[input.id]:input.id==='name'?input.value.trim():+input.value}) })
  }
  const point = (event,matrix = svg.getScreenCTM().inverse()) => {
    const result = new DOMPoint(event.clientX,event.clientY).matrixTransform(matrix)
    return { left:result.x,top:result.y }
  }
  action('add').ondragstart = event => event.dataTransfer.setData('text/plain','tfl-task')
  svg.ondragover = event => event.preventDefault()
  svg.ondrop = event => { event.preventDefault(); if (event.dataTransfer.getData('text/plain')==='tfl-task') add(point(event)) }
  svg.ondblclick = event => { if (event.target===svg) add(point(event)) }
  svg.onpointerdown = event => {
    if (event.button!==0) return
    svg.focus({preventScroll:true})
    const node = event.target.closest('[data-node]')
    const id = +node?.dataset.node
    if (connection && id) return connect(connection,id)
    if (id) selected = id
    connection = event.target.classList.contains('port') ? id : null
    const edge = event.target.closest('[data-edge]')
    if (edge) { selected = graph.edges[+edge.dataset.edge][0]; update(); return }
    const matrix = svg.getScreenCTM().inverse()
    drag = { id, matrix, start:point(event,matrix), view:{...view}, moving:null }
    svg.setPointerCapture(event.pointerId)
    update()
  }
  svg.onpointermove = event => {
    if (!drag || connection) return
    const position = point(event,drag.matrix)
    const offset = { left:position.left-drag.start.left, top:position.top-drag.start.top }
    if (drag.id) {
      drag.moving = { ...graph, nodes:graph.nodes.map(node=>node.id===drag.id ? { ...node,left:node.left+offset.left,top:node.top+offset.top } : node) }
    } else { view.left = drag.view.left-offset.left; view.top = drag.view.top-offset.top }
    paint(drag.moving || graph)
  }
  svg.onpointerup = event => {
    const target = document.elementFromPoint(event.clientX,event.clientY)?.closest('[data-node]')
    if (connection && target && +target.dataset.node!==connection) connect(connection,+target.dataset.node)
    else if (drag?.moving) change(drag.moving)
    drag = null
  }
  svg.onpointercancel = () => { drag = null; connection = null; paint() }
  svg.onkeydown = event => {
    if (event.key==='Escape') { connection = null; paint() }
    if (event.key==='Delete') remove()
  }
  update()
}
