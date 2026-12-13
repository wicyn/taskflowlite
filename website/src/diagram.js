import { icon, tool, tr } from './ui.js'

const nodes = [
  ['A', 77, 222, 0], ['B', 212, 116, 1], ['C', 212, 328, 1], ['D', 350, 222, 2],
  ['E', 488, 116, 3], ['F', 488, 328, 3], ['G', 623, 222, 4],
]
const edges = [[0,1],[0,2],[1,3],[2,3],[3,4],[3,5],[4,6],[5,6]]
const top = 'M-54 -5 Q-62 0 -54 5 L-9 31 Q0 36 9 31 L54 5 Q62 0 54 -5 L9 -31 Q0 -36 -9 -31Z'
function tile([label, left, center, level]) {
  const scale = level === 2 ? 1.24 : 1
  const labelText = tr('任务','Task') + ' ' + label
  return `<g class="tile" data-level="${level}" role="button" tabindex="0" aria-label="${labelText}" transform="translate(${left} ${center}) scale(${scale})">
    <path d="${top}" transform="translate(0 40) scale(1.1)" fill="none" stroke="currentColor" stroke-dasharray="3 5" opacity=".4"/>
    <path d="${top}" transform="translate(0 31) scale(1.05)" fill="var(--tile-base)" stroke="currentColor" opacity=".7"/>
    <g class="chip">
      <path d="${top}" class="halo" transform="translate(0 18) scale(1.04)" filter="url(#blur)"/>
      <g class="layer">
        <path d="M-58 0V21 Q-58 24 -53 27L-9 52 Q0 57 9 52L53 27 Q58 24 58 21V0Z" fill="url(#side)" stroke="currentColor" stroke-width="1.2"/>
        <path d="M-58 0V21Q-58 24 -53 27L-9 52 Q-4 55 0 55V26Z" fill="currentColor" opacity=".14"/>
        <path d="M-58 13Q-58 16 -54 18L-9 44Q0 49 9 44L54 18Q58 16 58 13" fill="none" stroke="currentColor" stroke-width="1.4" opacity=".75"/>
        <path d="M-58 17Q-58 20 -54 22L-9 48Q0 53 9 48L54 22Q58 20 58 17" fill="none" stroke="currentColor" opacity=".36"/>
        <path d="M0 34V54" stroke="currentColor" opacity=".5"/>
        <path d="M-47 13v6m5-3v6m5-3v6m5-3v6" stroke="currentColor" stroke-width="2" stroke-linecap="round"/>
        <circle cx="44" cy="18" r="2.1" fill="currentColor"/>
        <path d="${top}" fill="var(--tile-base)"/>
        <path d="${top}" fill="url(#lid)" stroke="currentColor" stroke-width="1.65"/>
        <path d="${top}" transform="scale(.86)" fill="none" stroke="currentColor" stroke-width=".85" opacity=".48"/>
      </g>
      <text text-anchor="middle" y="10" fill="var(--glyph)" font-weight="650" font-size="29">${label}</text>
    </g>
  </g>`
}

function circuitry() {
  const traces = ['M-10 172l68 39h39l163-95V84l94-55','M34 330l119-69h46l238-138V86l120-69','M30 373l74-43h48l69 40h47l117 68','M94 386l42-24h22l86 50','M174 61l79 46h43L407 43','M326 407l85-49v-21l110-64h43l142-82','M351 418l133-77v-23l77-45h33l95-55','M356 20l92 53h37l160 93','M572 316l60-35h73','M97 117l76 44v49l113 65v71l91 53','M-8 269l34-20v-24l101-58v-23l130-75','M230 423l62-36v-25l188-109h87l136-78','M482 405l120-70v-25l83-48','M413 211l84-49h65l129-75']
  return `<g mask="url(#fade)"><rect width="700" height="460" fill="url(#plane)"/>
    ${traces.map((path,index) => `<path d="${path}" fill="none" stroke="var(--circuit)" stroke-width="1.15" ${index%3 ? '' : 'stroke-dasharray="4 5"'}/>`).join('')}
    ${Array.from({ length: 56 }, (_, index) => {
      const left = (index * 131 + 18) % 688
      const center = (index * index * 19 + index * 17 + 34) % 430
      return index % 4 ? `<circle cx="${left}" cy="${center}" r="1.9" fill="var(--junction)"/>` : `<path d="M${left-4} ${center}h8m-4-4v8" stroke="var(--junction)"/>`
    }).join('')}</g>`
}

export function diagram() {
  return `<div class="diagram"><svg class="art" viewBox="0 0 700 460" aria-label="${tr('七节点并行依赖图','Seven-task dependency graph')}" role="group">
    <defs>
      <pattern id="plane" width="66" height="38" patternUnits="userSpaceOnUse"><path d="M0 0L66 38M0 38L66 0" stroke="var(--grid)" stroke-width=".85"/><circle cx="33" cy="19" r="1.4" fill="var(--circuit)"/></pattern>
      <radialGradient id="fog"><stop offset="40%" stop-color="white"/><stop offset="100%" stop-color="white" stop-opacity="0"/></radialGradient>
      <mask id="fade"><ellipse cx="350" cy="230" rx="395" ry="247" fill="url(#fog)"/></mask>
      <linearGradient id="side" x2="0" y2="1"><stop stop-color="var(--side-top)"/><stop offset="1" stop-color="var(--tile-base)"/></linearGradient>
      <linearGradient id="lid" x1=".1" y1=".1" x2=".9" y2=".9"><stop stop-color="white" stop-opacity=".18"/><stop offset=".55" stop-color="white" stop-opacity=".02"/><stop offset="1" stop-color="white" stop-opacity=".12"/></linearGradient>
      <filter id="blur" x="-70%" y="-100%" width="240%" height="300%"><feGaussianBlur stdDeviation="12"/></filter>
    </defs>
    ${circuitry()}
    ${edges.map(([from, to]) => {
      const [,left,center] = nodes[from]
      const [,right,end,level] = nodes[to]
      const sign = Math.sign(end-center)
      const line = `M${left} ${center+18} v${sign*14} l${right-left} ${end-center-sign*28} v${sign*14}`
      return `<g class="wire" data-level="${level}"><path d="${line}" stroke="currentColor" stroke-width="7" opacity=".09"/><path d="${line}" stroke="currentColor" stroke-width="2"/><circle r="3.5" fill="currentColor"><animateMotion dur="1.75s" repeatCount="indefinite" path="${line}"/></circle></g>`
    }).join('')}
    ${nodes.map(tile).join('')}
    </svg><div class="demo-controls">${tool('play','Pause',tr('暂停演示','Pause demo'))}<span class="demo-label">${tr('调度演示','Simulation')}</span><i></i><span class="done">${tr('已完成','Done')}</span><span class="active">${tr('执行中','Running')}</span><span class="wait">${tr('等待中','Waiting')}</span>${tool('replay','RotateCcw',tr('重新演示','Restart demo'))}</div></div>`
}

export function animateGraph(page) {
  const play = page.querySelector('[data-action="play"]')
  const art = page.querySelector('.art')
  let step = 2
  let playing = !matchMedia('(prefers-reduced-motion: reduce)').matches
  let timer
  const update = () => {
    art.querySelectorAll('[data-level]').forEach(element => {
      const level = +element.dataset.level
      element.dataset.state = level === step ? 'active' : level < step ? 'done' : 'wait'
    })
    play.innerHTML = icon(playing ? 'Pause' : 'Play',15)
    play.title = playing ? tr('暂停演示','Pause demo') : tr('继续演示','Play demo')
    play.setAttribute('aria-label',play.title)
    if (playing) art.unpauseAnimations()
    else art.pauseAnimations()
    clearTimeout(timer)
    if (playing) timer = setTimeout(() => { step = (step+1)%6; update() }, step === 5 ? 950 : 1950)
  }
  play.onclick = () => { playing = !playing; update() }
  page.querySelector('[data-action="replay"]').onclick = () => { step = 0; playing = true; update() }
  art.querySelectorAll('.tile').forEach(node => {
    node.onclick = () => { playing = false; step = +node.dataset.level; update() }
    node.onkeydown = event => { if (['Enter',' '].includes(event.key)) { event.preventDefault(); node.onclick() } }
  })
  update()
  return () => clearTimeout(timer)
}
