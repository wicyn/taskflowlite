import test from 'node:test'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { analyze, arrange, generateCpp, generateD2, parseD2, sample, schedule, sizeClass } from '../src/graph.js'
import { metrics, parseBench, parseResults, parseTrace } from '../src/measure.js'

test('the longest weighted path bounds the simulated schedule', () => {
  const graph = sample()
  const { critical, length } = analyze(graph)
  assert.deepEqual(critical, [1, 2, 4, 6, 7])
  assert.equal(length, 12)
  assert.deepEqual(arrange(graph), graph)
  for (const workers of [1, 2, 4, 16]) {
    const { tasks, elapsed, work } = schedule(graph, workers)
    assert.equal(work, 16)
    assert.equal(elapsed, workers === 1 ? work : length)
    assert.equal(tasks.some(task => task.owner !== task.worker), workers > 1)
    const completed = new Map()
    const available = Array(workers).fill(0)
    for (const task of tasks) {
      assert.ok(task.start >= available[task.worker])
      for (const dependency of task.before) assert.ok(completed.get(dependency) <= task.start)
      available[task.worker] = task.end
      completed.set(task.id, task.end)
    }
    assert.equal(completed.size, graph.nodes.length)
  }
})

test('invalid graphs cannot be scheduled or converted to C++', () => {
  for (const [edge, reason] of [[[7,1], /cycle/], [[1,1], /cycle/], [[1,2], /duplicate/], [[1,9], /format/]]) {
    const graph = sample()
    graph.edges.push(edge)
    assert.throws(() => generateCpp(graph), reason)
    assert.throws(() => schedule(graph, 4), reason)
  }
  for (const override of [{ id:2 }, { duration:0 }, { duration:100 }, { top:NaN }, { name:'bad\nlabel' }]) {
    const graph = sample()
    Object.assign(graph.nodes[0], override)
    assert.throws(() => analyze(graph), /format/)
  }
  assert.throws(() => schedule(sample(), 0), /workers/)
  assert.equal(schedule({nodes:[], edges:[]}, 1).elapsed, 0)
})

test('D2 preserves labels and edges; C++ emits quoted task names', () => {
  const graph = sample()
  graph.nodes[0].name = '准备 "data" \\ input'
  const restored = parseD2(generateD2(graph))
  assert.deepEqual(restored.nodes.map(node => node.name), graph.nodes.map(node => node.name))
  assert.deepEqual(restored.edges, graph.edges)
  const cpp = generateCpp(graph)
  assert.ok(cpp.includes(`std::puts(${JSON.stringify(graph.nodes[0].name)})`))
  assert.equal(cpp.match(/\.precede\(/g).length, graph.edges.length)
  assert.equal(analyze(parseD2('first -> left -> last\nfirst -> right -> last')).length, 3)
  assert.throws(() => analyze(parseD2('first -> second -> first')), /cycle/)
  assert.throws(() => parseD2('first <-> second'), /d2/)
})

test('default size classes respect linear, subdivided and out-of-pool boundaries', () => {
  for (const [bytes, expected] of [[0,0], [1,16], [37,48], [256,256], [257,320], [512,512], [513,640], [65535,65536], [65537,0]]) {
    assert.equal(sizeClass(bytes), expected)
  }
})

test('full verified runs use sorted samples and a median, not the fastest timing', () => {
  const log = readFileSync('data/1d00c97-msvc.txt', 'utf8')
  const rows = parseBench(log)
  assert.equal(rows.length, 25)
  assert.ok(rows.every(row => row.samples.length === 3))
  assert.equal(rows[0].count, 500000)
  assert.equal(rows[0].lite, 808.492)
  assert.deepEqual(rows[0].samples, [739.038, 808.492, 1119.07])
  for (const invalid of [log.replace('[PASS]', '[FAIL]'), log.replace('actual=16000000','actual=1'), 'smoke:\n'+log, log+'elapsed: 3 ms']) {
    assert.throws(() => parseResults(invalid))
  }
})

test('ratios, per-run units and scaling use compatible measurements only', () => {
  const row = { id:'01', name:'work', count:500, threads:4, lite:25, base:50, bytes:64 }
  const single = { ...row, threads:1, lite:70 }
  const { rows } = parseResults(JSON.stringify({rows:[single,row]}))
  assert.deepEqual(metrics(row, rows), {ms:25, throughput:20000, latency:50, ratio:2, scaling:2.8, bytes:64})
  assert.equal(metrics(row, [{...single,count:20},row]).scaling, null)
  assert.equal(metrics(single, [single]).scaling, null)
  assert.throws(() => parseResults(JSON.stringify({rows:[{...row, lite:0}]})), /format/)
})

test('trace utilization merges overlapping events on each process/thread lane', () => {
  const traceEvents = [
    {ph:'M',name:'thread_name'},
    {ph:'X',name:'child',ts:12,dur:4,pid:1,tid:0},
    {ph:'X',name:'parent',ts:10,dur:10,pid:1,tid:0,args:{ready_us:8}},
    {ph:'X',name:'concurrent',ts:15,dur:5,pid:2,tid:0},
  ]
  const { tasks, lanes, elapsed, parallelism } = parseTrace(JSON.stringify({traceEvents}))
  assert.deepEqual(lanes.map(lane => lane.busy), [10,5])
  assert.equal(elapsed, 10)
  assert.equal(parallelism, 1.5)
  assert.deepEqual(tasks.map(task => task.wait), [2,null,null])
  assert.throws(() => parseTrace('[]'), /empty/)
  assert.throws(() => parseTrace('[{"ph":"X","dur":0}]'), /invalid/)
})

test('generated API references match source locations and retain multiline constraints', () => {
  const entries = JSON.parse(readFileSync('src/generated/api.json'))
  const api = new Map(entries.map(entry => [entry.name, entry]))
  assert.equal(api.size, entries.length)
  assert.match(api.get('CoroOperation').signature, /op\.await_resume\(\);/)
  assert.match(api.get('graph_holder').signature, /cgh\.graph\(\)/)
  assert.match(api.get('iteration_t').signature, /using iteration_t = std::uintmax_t;/)
  for (const name of ['create', 'destroy', 'Executor', 'TFL_ENABLE_EXCEPTIONS']) assert.ok(api.has(name))
  for (const entry of entries) {
    const lines = readFileSync(`../${entry.path}`, 'utf8').split('\n')
    for (const declaration of [entry, ...entry.items]) {
      assert.ok(lines[declaration.line-1]?.trim(), `${entry.path}:${declaration.line}`)
      assert.doesNotMatch(declaration.signature, /private:/)
    }
  }
})
