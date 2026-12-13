import { esc, tr, icon, link, tool, heading, notify } from './ui.js'
import { currentGraph, studio, drawGraph, bounds, replaceGraph } from './studio.js'
import { schedule, sizeClass } from './graph.js'
import './workspace.css'

export function lab(page, mode = 'graph') {
  const panels = [
    ['graph','Workflow','任务图工作室','Graph Studio',studio],
    ['scheduler','Cpu','调度探索器','Scheduler',scheduler],
    ['coroutine','Shuffle','协程探索器','Coroutines',coroutines],
    ['memory','Database','内存探索器','Memory',memory],
  ]
  const panel = panels.find(entry=>entry[0]===mode)
  if (!panel) throw new Error('404')
  page.innerHTML = `<div class="workspace">${heading('lab',tr('编辑依赖图，逐步观察并行执行。以下均为浏览器教学模拟，不会运行 C++，也不是性能测量。','Edit dependencies and step through a browser simulation. No C++ runs here; these are not measurements.'))}
    <div class="tabs work-tabs">${panels.map(([key,symbol,zh,en])=>`<a href="#/lab/${key}" ${key===mode?'aria-current="page"':''}>${icon(symbol,17)}${tr(zh,en)}</a>`).join('')}<a href="#/tools/trace">${icon('Activity',17)}${tr('执行记录','Trace viewer')}</a></div><div class="work-panel"></div></div>`
  return panel[4](page.querySelector('.work-panel'))
}

function scheduler(root) {
  if (!currentGraph().nodes.length) {
    root.innerHTML = link('lab/graph',tr('先添加任务','Add tasks first'))
    return
  }
  let workers = 2, clock = 0, timer = null, plan
  root.innerHTML = `<div class="toolbar row"><label>Workers <select id="workers">${Array.from({length:16},(_,index)=>`<option ${index===1?'selected':''}>${index+1}</option>`).join('')}</select></label>
    <button class="btn primary" id="run"></button><button class="btn" id="step">${icon('SkipForward',16)}${tr('单步','Step')}</button>${tool('reset','RotateCcw',tr('重置','Reset'))}<input id="time" type="range" min="0" aria-label="${tr('模拟进度','Timeline')}"><output></output>${link('lab/graph',tr('编辑任务图','Edit graph'))}</div>
    <div class="studio-grid"><div class="board"><svg class="canvas schedule"></svg></div><div class="inspector"><h3>${tr('任务状态','Tasks')}</h3><small>${tr('任务 · 时长 · 剩余依赖 · 状态','Task · ticks · pending · state')}</small><div class="states"></div></div></div>
    <div class="statusbar row"></div><div class="pane"><h3>${tr('Worker 时间线','Worker timeline')}</h3><div class="timeline"></div><p class="muted">${tr('单位为模拟 tick。初始任务进入 W0，后继放入最后一个完成前驱的队列。空闲 Worker 从其他队列窃取，虚线表示被窃取的任务。平均并行度 = 总工作量 ÷ 总时长。','Simulation ticks. Roots enter W0, successors enter the last completing worker’s queue. Dashed borders indicate steals by idle workers. Average parallelism = work / elapsed ticks.')}</p></div>`
  const get = selector => root.querySelector(selector)
  function pause() { clearInterval(timer); timer = null }
  const labels = { running:tr('执行中','Running'), ready:tr('就绪','Ready'), waiting:tr('等待','Waiting'), done:tr('完成','Done') }
  function update() {
    if (clock >= plan.elapsed) pause()
    get('#run').innerHTML = icon(timer ? 'Pause' : 'Play',16) + (timer ? tr('暂停','Pause') : tr('运行','Run'))
    get('#step').disabled = clock >= plan.elapsed
    get('output').textContent = `${clock} / ${plan.elapsed} ticks`
    get('#time').value = clock
    const statuses = {}
    const byId = new Map(plan.tasks.map(node=>[node.id,node]))
    for (const node of plan.tasks) {
      const remain = node.before.filter(id=>byId.get(id).end>clock).length
      const status = node.end<=clock ? 'done' : node.start<=clock ? 'running' : remain ? 'waiting' : 'ready'
      statuses[node.id] = status
      const row = get(`[data-row="${node.id}"]`)
      row.querySelector('span').textContent = remain
      row.querySelector('small').textContent = labels[status]
      row.className = status
    }
    const frame = bounds(currentGraph())
    const height = Math.max(frame.height,frame.width*.44)
    get('svg.canvas').setAttribute('viewBox',`${frame.left-frame.width/2} ${frame.top-height/2} ${frame.width} ${height}`)
    get('svg.canvas').innerHTML = drawGraph(currentGraph(),null,null,statuses)
    get('.timeline').innerHTML = Array.from({length:workers},(_,index) => `<div class="lane"><span>W${index}</span><div>${plan.tasks.filter(node=>node.worker===index && node.start<clock).map(node=>`<b class="${node.worker!==node.owner?'stolen':''}" title="${esc(node.name)} · W${node.owner} → W${node.worker}" style="left:${node.start/plan.elapsed*100}%;width:${(Math.min(clock,node.end)-node.start)/plan.elapsed*100}%">${esc(node.name)}</b>`).join('')}</div></div>`).join('')
    get('.statusbar').innerHTML = `<span>${tr('关键路径','Critical path')} · ${plan.critical.map(id=>esc(byId.get(id).name)).join(' → ')} (${plan.length} ticks)</span><span>${tr('平均并行度','Avg. parallelism')} · ${(plan.work/plan.elapsed).toFixed(2)}</span><span>${tr('已窃取','Steals')} · ${plan.tasks.filter(node=>node.start<=clock && node.owner!==node.worker).length}</span>`
  }
  function reset() {
    pause(); clock = 0
    plan = schedule(currentGraph(),workers)
    get('#time').max = plan.elapsed
    get('.states').innerHTML = currentGraph().nodes.map(node=>`<div data-row="${node.id}"><strong>${esc(node.name)}</strong><input type="number" min="1" max="99" value="${node.duration}" aria-label="${esc(node.name)} ticks"><span></span><small></small></div>`).join('')
    update()
  }
  get('.states').onchange = event => {
    const value = +event.target.value, id = +event.target.closest('[data-row]').dataset.row
    const model = currentGraph()
    if (Number.isInteger(value) && value>=1 && value<=99) replaceGraph({ ...model,nodes:model.nodes.map(node=>node.id===id?{...node,duration:value}:node) })
    else notify(tr('请输入 1–99 的整数。','Enter an integer from 1 to 99.'))
    reset()
  }
  get('#workers').onchange = event => { workers = +event.target.value; reset() }
  get('#run').onclick = () => {
    if (timer) pause()
    else {
      if (clock>=plan.elapsed) clock = 0
      timer = setInterval(()=> { clock++; update() },480)
    }
    update()
  }
  get('#step').onclick = () => { pause(); clock++; update() }
  get('#time').oninput = event => { pause(); clock = +event.target.value; update() }
  get('[data-action=reset]').onclick = reset
  reset()
  return pause
}

function coroutines(root) {
  let sequence = 'call', step = 0
  const phases = {
    call:[['parent','CoroTask',tr('进入父协程。','Enter the parent frame.')],['child','co_await call',tr('父帧暂停，同一 Work 切换到子帧。','Suspend the parent and transfer to a child frame in the same Work.')],['parent','co_return',tr('子帧返回，父帧读取结果后继续。','The child returns a result to the resumed parent.')]],
    fork:[['parent','CoroTask',tr('启动父任务。','Enter the parent task.')],['both','co_await fork',tr('得到 Future，子工作独立就绪。','Obtain a future. The child is independently runnable.')],['child','co_await join',tr('子工作未完成，父协程挂起。','The parent suspends while the child is outstanding.')],['parent','child.get()',tr('子工作完成，父帧恢复并读取结果。','The child completes; the parent resumes and reads the result.')]],
    external:[['parent','CoroTask',tr('注册外部操作。','Register an external operation.')],['external','await_suspend',tr('挂起交接完成，等待外部通知。','Handoff complete. Waiting for an external signal.')],['parent','CoroToken::resume',tr('通知被接受，执行器可在其他 Worker 恢复协程。','Notification accepted. The executor may resume on another worker.')]],
  }
  function draw() {
    const events = [...phases[sequence],['done','co_return',tr('父协程结束。','Parent completed.')]]
    const [state,operation,text] = events[step]
    root.innerHTML = `<div class="pane"><div class="tabs">${Object.keys(phases).map((key,index)=>`<button data-mode="${key}" aria-pressed="${sequence===key}">${['Call','Fork / Join','CoroToken'][index]}</button>`).join('')}</div>
      <div class="flow-line"><span>${operation}</span>${icon('ArrowRight')} ${text}</div>
      <div class="steps">${events.map(([owner,op,detail],index)=>`<div class="phase ${index===step?'now':''} ${index<step?'past':''}"><b>0${index+1}</b><strong>${op}</strong><span>${owner==='both'?tr('父 + 子','Parent + child'):owner==='parent'?tr('父协程','Parent'):owner==='child'?tr('子任务','Child'):owner==='external'?tr('外部事件','External'):tr('已完成','Complete')}</span><p>${detail}</p></div>`).join('')}</div>
      <div class="row"><button class="btn primary" id="next" ${state==='done'?'disabled':''}>${state==='external'?tr('发送外部通知','Signal completion'):tr('下一步','Next step')}${icon('ArrowRight',16)}</button>${tool('reset','RotateCcw',tr('重置','Reset'))}${link('guide/coroutines',tr('协程指南','Coroutine guide'))}</div></div>`
    root.querySelectorAll('[data-mode]').forEach(button=>button.onclick = () => { sequence = button.dataset.mode; step = 0; draw() })
    root.querySelector('#next').onclick = () => { step++; draw() }
    root.querySelector('[data-action=reset]').onclick = () => { step = 0; draw() }
  }
  draw()
}

function memory(root) {
  let blocks = [], serial = 0
  root.innerHTML = `<div class="pane"><div class="row"><label>${tr('请求字节','Bytes')} <input type="number" id="bytes" min="1" max="1048576" value="37"></label><label>${tr('当前线程','Thread')} <select>${Array.from({length:8},(_,id)=>`<option value="${id}">T${id}</option>`).join('')}</select></label><button class="btn primary" id="allocate">${tr('申请','Allocate')}</button>${tool('reset','RotateCcw',tr('清空','Reset'))}</div><div class="flow-line"></div>
    <p>${tr('模拟默认 MemoryPool，每个线程映射到同编号桶。切换线程后点击活动块，可跨线程归还到原桶。这里只展开用过的块，空闲链耗尽后再接管归还链。','Models the default MemoryPool with one bucket per shown thread. Change threads and select an active block to return it to its home bucket. Only touched blocks are shown. Returned lists are claimed when local free blocks run out.')}</p>
    <div class="allocations"></div><div class="row statusbar"></div>${link('architecture/memory',tr('查看内存池原理','Explore memory internals'))}</div>`
  const input = root.querySelector('#bytes'), thread = root.querySelector('select')
  function draw() {
    const capacity = sizeClass(+input.value)
    const count = Math.max(1,Math.floor(16384/capacity))
    root.querySelector('.flow-line').innerHTML = !input.checkValidity() || !input.value ? '1 – 1048576 B' : `<span>${+input.value} B</span> → ${capacity ? `<span>${capacity} B</span> → Bucket ${thread.value} → ${count} blocks / slab` : 'SystemAllocator'}`
    const lists = Object.entries(Object.groupBy(blocks,block=>block.key))
    root.querySelector('.allocations').innerHTML = lists.map(([key,items]) => {
      const local = items.filter(block=>block.state==='free').length
      return `<div><h4>${key} · ${tr('本地空闲','Free')} ${local+Math.ceil(items.length/items[0].count)*items[0].count-items.length}</h4><div class="row">${items.map(block=>`<button data-block="${block.id}" ${block.state!=='used'?'disabled':''}>#${block.id} · ${block.state==='used'?`${block.size} B`:block.state==='free'?tr('空闲','Free'):`T${block.returner} → T${block.home}`}</button>`).join('')}</div></div>`
    }).join('')
    root.querySelector('.statusbar').textContent = `${tr('活动块','Active')} ${blocks.filter(block=>block.state==='used').length} · ${tr('归还链','Returned')} ${blocks.filter(block=>block.state==='returned').length}`
  }
  root.oninput = draw
  root.onclick = event => {
    const button = event.target.closest('button')
    if (!button) return
    if (button.id==='allocate') {
      if (!input.reportValidity() || !input.value) return
      const size = +input.value, capacity = sizeClass(size), home = +thread.value
      const key = capacity ? `${capacity} B · Bucket ${home}` : 'SystemAllocator'
      const items = blocks.filter(block=>block.key===key)
      const count = capacity ? Math.max(1,Math.floor(16384/capacity)) : 1
      if (items.length%count===0 && !items.some(block=>block.state==='free')) items.filter(block=>block.state==='returned').forEach(block=>block.state='free')
      const reuse = items.find(block=>block.state==='free')
      if (reuse) Object.assign(reuse,{state:'used',size})
      else blocks.push({id:++serial,key,home,size,capacity,count,state:'used'})
    } else if (button.dataset.block) {
      const item = blocks.find(block=>block.id===+button.dataset.block)
      if (item.capacity) Object.assign(item,{ state:'returned',returner:+thread.value })
      else blocks = blocks.filter(block=>block!==item)
    } else if (button.dataset.action==='reset') { blocks = []; serial = 0 }
    draw()
  }
  draw()
}
