export const sample = () => arrange({
  nodes: [2,3,2,2,2,4,1].map((duration,index) => ({ id:index+1, name:String.fromCharCode(65+index), duration })),
  edges: [[1,2],[1,3],[2,4],[3,4],[4,5],[4,6],[5,7],[6,7]],
})

export function validate(graph) {
  if (!Array.isArray(graph?.nodes) || !Array.isArray(graph.edges) || graph.nodes.length > 80 || graph.edges.length > 800) throw new Error('format')
  const ids = new Set()
  for (const node of graph.nodes) {
    if (!node || !Number.isSafeInteger(node.id) || node.id < 1 || node.id > 1e7 || ids.has(node.id) ||
        typeof node.name !== 'string' || !node.name.trim() || node.name.length > 48 || /[\x00-\x1f\x7f]/.test(node.name) ||
        !Number.isInteger(node.duration) || node.duration < 1 || node.duration > 99 ||
        [node.left,node.top].some(value => value !== undefined && (!Number.isFinite(value) || Math.abs(value) > 1e5))) throw new Error('format')
    ids.add(node.id)
  }
  const seen = new Set()
  for (const edge of graph.edges) {
    if (!Array.isArray(edge) || edge.length !== 2 || !edge.every(id=>ids.has(id))) throw new Error('format')
    if (seen.has(edge.join())) throw new Error('duplicate')
    seen.add(edge.join())
  }
  return graph
}

export function analyze(graph) {
  validate(graph)
  const records = new Map(graph.nodes.map(node=>[node.id,{ ...node, depth:0, before:[], after:[], earliest:0, path:[] }]))
  for (const [from,to] of graph.edges) {
    records.get(from).after.push(to)
    records.get(to).before.push(from)
  }
  const order = [...records.values()].filter(item=>!item.before.length)
  const remaining = new Map([...records].map(([id,node])=>[id,node.before.length]))
  let length = 0, critical = []
  for (const node of order) {
    const finish = node.earliest + node.duration
    const path = [...node.path,node.id]
    if (finish > length) { length = finish; critical = path }
    for (const id of node.after) {
      const child = records.get(id)
      child.depth = Math.max(child.depth, node.depth+1)
      if (finish > child.earliest) { child.earliest = finish; child.path = path }
      remaining.set(id,remaining.get(id)-1)
      if (!remaining.get(id)) order.push(child)
    }
  }
  if (order.length !== graph.nodes.length) throw new Error('cycle')
  return { records, order, critical, length }
}

export function arrange(graph) {
  const { order } = analyze(graph)
  const layers = Object.groupBy(order,node=>node.depth)
  const nodes = Object.values(layers).flatMap(layer=>layer.map(({id,name,duration,depth},position)=>({
    id,name,duration,left:depth*166,top:114*(position-(layer.length-1)/2),
  })))
  return { nodes,edges:graph.edges }
}

export function schedule(graph, workers) {
  if (!Number.isInteger(workers) || workers < 1 || workers > 16) throw new Error('workers')
  const { records, order, length, critical } = analyze(graph)
  const lanes = Array.from({length:workers},()=>({ queue:[], running:null }))
  const waiting = new Map(order.map(node=>[node.id,node.before.length]))
  const tasks = []
  for (const node of order) if (!node.before.length) lanes[0].queue.push(node)
  let clock = 0
  while (true) {
    for (const lane of lanes) {
      if (lane.running?.end !== clock) continue
      for (const id of lane.running.after) {
        waiting.set(id,waiting.get(id)-1)
        if (!waiting.get(id)) lane.queue.push(records.get(id))
      }
      lane.running = null
    }
    lanes.forEach((lane,index) => {
      if (lane.running) return
      const owner = lane.queue.length ? index : lanes.findIndex(other=>other.queue.length)
      if (owner < 0) return
      const node = owner === index ? lane.queue.pop() : lanes[owner].queue.shift()
      lane.running = { ...node, start:clock, end:clock+node.duration, worker:index, owner }
      tasks.push(lane.running)
    })
    const ends = lanes.flatMap(lane=>lane.running ? [lane.running.end] : [])
    if (!ends.length) break
    clock = Math.min(...ends)
  }
  return { tasks, length, critical, elapsed:clock, work:tasks.reduce((total,node)=>total+node.duration,0) }
}

export function generateCpp(graph) {
  analyze(graph)
  const tasks = graph.nodes.map(node => `    auto task${node.id} = flow.emplace([] { std::puts(${JSON.stringify(node.name)}); }).name(${JSON.stringify(node.name)});`)
  const edges = graph.edges.map(([from,to])=>`    task${from}.precede(task${to});`)
  return ['#include <taskflowlite/taskflowlite.hpp>','#include <cstdio>','','int main() {','    tfl::Executor executor(4);','    tfl::Flow flow;',...tasks,'',...edges,'    executor.async(flow).get();','}'].join('\n')
}
export const generateD2 = graph => ['direction: right', ...graph.nodes.map(node=>`task${node.id}: ${JSON.stringify(node.name)}`),...graph.edges.map(([from,to])=>`task${from} -> task${to}`)].join('\n')

export function parseD2(text) {
  const lookup = new Map(), edges = []
  const create = key => {
    if (!lookup.has(key)) lookup.set(key,{ id:lookup.size+1, name:key, duration:1 })
    return lookup.get(key)
  }
  const dump = /^root:.*\[ graph \]/m.test(text)
  let current
  for (const line of text.replaceAll('\r','').split('\n')) {
    const statement = line.trim()
    if (!statement || /^(#|direction:)/.test(statement)) continue
    const edge = statement.match(/^([\w-]+(?:\s*->\s*[\w-]+)+)\s*(?::.*)?$/)
    if (edge) {
      const chain = edge[1].split(/\s*->\s*/).map(key=>create(key).id)
      chain.slice(1).forEach((id,index)=>edges.push([chain[index],id]))
      continue
    }
    const declaration = statement.match(/^([\w-]+)\s*:\s*("(?:[^"\\]|\\.)*"|[^{}"]+)\s*\{?$/)
    if (declaration) {
      const [,key,raw] = declaration
      if (dump && !/^(?:p[\da-f]+|mid_name|title_name)$/i.test(key)) continue
      const label = (raw.startsWith('"') ? JSON.parse(raw) : raw.trim()).split('\n')[0]
      if (dump && /^(?:mid_name|title_name)$/.test(key)) {
        if (current && label) current.name = label
      } else {
        current = create(key)
        if (label) current.name = label
      }
    } else if (!dump) {
      if (!/^[\w-]+$/.test(statement)) throw new Error('d2')
      create(statement)
    }
  }
  if (!lookup.size) throw new Error('d2')
  return validate({ nodes:[...lookup.values()],edges })
}

export function sizeClass(bytes) {
  if (bytes <= 0 || bytes > 65536) return 0
  if (bytes <= 256) return Math.ceil(bytes/16)*16
  const step = 2 ** (Math.ceil(Math.log2(bytes))-3)
  return Math.ceil(bytes/step)*step
}
