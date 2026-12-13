const positive = value => Number.isFinite(value) && value > 0

export function parseBench(text) {
  if (/\[FAIL\]|smoke:|--no-verify/i.test(text)) throw new Error('unverified')
  const matches = [...text.replaceAll('\r','').matchAll(/^\[test_(\d+\w?)\s+\[([^|]+)\|\s*(\d+) threads?\s*\|[^\n]*?([\d.]+)([kM]?) (?:runs|iter)\s*\]\] elapsed: ([\d.e+-]+) ms\s+verify: expected=(\d+), actual=(\d+)\s+\[PASS\]/gm)]
  if (!matches.length || matches.length !== text.split('elapsed:').length-1) throw new Error('format')
  const rows = []
  for (const group of Object.values(Object.groupBy(matches,match=>match[1]))) {
    const [,id,name,threads,count,scale] = group[0]
    const samples = group.map(match=>{
      if (match[7]!==match[8] || !positive(+match[6]) || match.slice(2,6).join()!==group[0].slice(2,6).join()) throw new Error('invalid')
      return +match[6]
    }).sort((first,second)=>first-second)
    const median = (samples[Math.floor(samples.length/2)]+samples[Math.floor((samples.length-1)/2)])/2
    rows.push({ id,name:name.trim(),threads:+threads,count:+count*(scale==='M'?1e6:scale==='k'?1e3:1),lite:median,samples })
  }
  return rows.sort((first,second)=>first.id.localeCompare(second.id))
}

export function parseResults(text) {
  const result = text.trim().startsWith('{') ? JSON.parse(text) : {rows:parseBench(text)}
  if (!Array.isArray(result.rows) || !result.rows.length || result.rows.length>1000) throw new Error('format')
  const rows = result.rows.map(({ id, name, threads, count, lite, base, bytes }) => {
    if (typeof id!=='string' || id.length>40 || !id || typeof name!=='string' || !name.trim() || name.length>150 ||
      ![threads,count].every(value=>positive(value) && Number.isSafeInteger(value)) || !positive(lite) ||
      (base!=null && !positive(base)) || (bytes!=null && (!Number.isFinite(bytes) || bytes<0))) throw new Error('format')
    return {id,name,threads,count,lite,base,bytes}
  })
  return { rows, environment:String(result.environment||''), version:String(result.version||''), baseline:String(result.baseline||'') }
}

export function metrics(row, rows) {
  const sameWork = other=>other.id===row.id && other.count===row.count
  const single = rows.find(other=>sameWork(other) && other.threads===1)
  const comparable = single && (row.threads>1 || rows.some(other=>sameWork(other) && other.threads>1))
  return {
    ms:row.lite, throughput:row.count*1000/row.lite, latency:row.lite*1000/row.count,
    ratio:row.base ? row.base/row.lite : null, scaling:comparable ? single.lite/row.lite : null, bytes:row.bytes,
  }
}

export function parseTrace(text) {
  const data = JSON.parse(text)
  const rows = Array.isArray(data) ? data : data.traceEvents
  if (!Array.isArray(rows) || rows.length>30000) throw new Error('format')
  const tasks = rows.filter(row=>row.ph==='X').map(({name,ts,dur,pid,tid,args}) => {
    if (!Number.isFinite(ts) || !positive(dur) || !Number.isFinite(ts+dur) || ts+dur<=ts || tid==null || typeof name!=='string') throw new Error('invalid event')
    const ready = args?.ready_us
    return { name, worker:`${pid??0}:${tid}`,start:ts,end:ts+dur,duration:dur,wait:Number.isFinite(ready) && ready<=ts ? ts-ready : null }
  }).sort((first,second)=>first.start-second.start)
  if (!tasks.length) throw new Error('empty')
  const start = tasks[0].start, elapsed = Math.max(...tasks.map(task=>task.end))-start
  if (!positive(elapsed)) throw new Error('invalid trace range')
  const lanes = Object.entries(Object.groupBy(tasks,task=>task.worker)).map(([worker,events])=>{
    let last = start, busy = 0
    for (const event of events) {
      busy += Math.max(0,event.end-Math.max(event.start,last))
      last = Math.max(last,event.end)
    }
    return {worker,events,busy}
  })
  return { tasks,lanes,start,elapsed,parallelism:lanes.reduce((total,lane)=>total+lane.busy,0)/elapsed }
}
