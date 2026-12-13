import { execFileSync } from 'node:child_process'
import { copyFileSync, existsSync, mkdirSync, readFileSync, readdirSync, writeFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import { marked } from 'marked'
import { extractApi } from './api.mjs'
import { examples as catalog } from '../src/catalog.js'
import { parseBench } from '../src/measure.js'

process.chdir(fileURLToPath(new URL('../../', import.meta.url)))
const output = 'website/src/generated'
mkdirSync(output, { recursive: true })
mkdirSync('website/public', {recursive:true})
copyFileSync('documentation/img/d2.svg','website/public/d2.svg')
const read = path => readFileSync(path, 'utf8').replace(/^\uFEFF/, '').replaceAll('\r', '')
const save = (name, data) => writeFileSync(`${output}/${name}.json`, JSON.stringify(data))
const browserPackages = ['@fontsource-variable/inter', 'lucide', 'highlight.js']
writeFileSync('website/public/third-party-licenses.txt', browserPackages.map(name =>
  `${name}\n\n${read(`website/node_modules/${name}/LICENSE`)}`).join('\n\n'))
function git(...args) {
  try {
    return execFileSync('git', args, { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] }).trim().replaceAll('\r', '')
  } catch { return '' }
}

const header = read('taskflowlite/taskflowlite.hpp')
const version = ['MAJOR', 'MINOR', 'PATCH'].map(part => header.match(new RegExp(`#define TASKFLOWLITE_VERSION_${part} (\\d+)`))[1]).join('.')
const commit = git('rev-parse', 'HEAD') || 'main'
const tags = git('tag', '--merged', 'HEAD', '--sort=-version:refname').split('\n').filter(tag => /^v\d+\.\d+\.\d+$/.test(tag))
const release = tags.find(tag => git('rev-list', '-1', tag) === commit && tag === `v${version}`)
const repo = 'https://github.com/wicyn/taskflowlite'
const readmes = ['README.md', 'README.en.md']
const examples = readdirSync('examples').filter(name => name.endsWith('.cpp')).sort().map((name, index) => {
  const file = read(`examples/${name}`)
  if (!catalog[index] || !name.startsWith(String(index + 1).padStart(2, '0') + '_')) throw new Error(`Update example catalog: ${name}`)
  return { name, file, brief: file.match(/@brief (.*)/)?.[1] }
})
if (catalog.length !== examples.length) throw new Error('Example catalog and sources disagree')
save('examples', examples)

const chapters = ['features','requirements','start','install','subproject','package','headers','concepts','usage','async','defer','coroutines','repeat','groups','subflow','branches','objects','semaphore','errors','stop','contracts','build','performance','resources','visualize','contribute','license']
function markdown(text, ref) {
  return marked.parse(text.replace(/\]\(([^):\s]+)\)/g, (original, path) => {
    if (path.startsWith('#')) return `](${repo}/blob/${ref}/README.md${path})`
    if (ref === commit && !existsSync(path.split('#')[0])) throw new Error(`Missing reference: ${path}`)
    if (ref === commit && /^examples\/\d\d_.*\.cpp$/.test(path)) return `](#/examples/${path.slice(9, 11)})`
    return `](${repo}/blob/${ref}/${path})`
  })).replace(/<img src="[^"]+\/documentation\/img\/d2.svg"/g, '<img loading="lazy" src="./d2.svg"')
}
const guides = readmes.map(file => {
  const text = read(file)
  const parts = [...text.matchAll(/^#{2,3} (.+)$/gm)]
  if (parts.length !== chapters.length) throw new Error(`Check section mapping for ${file}`)
  return Object.fromEntries(parts.map((match, index) => {
    const body = text.slice(match.index + match[0].length, parts[index + 1]?.index).trim()
    const id = chapters[index]
    const line = text.slice(0, match.index).split('\n').length
    return [id, { id, title: match[1], line, body, html: markdown(body, commit) }]
  }))
})
for (const [index, guide] of guides.entries()) {
  save(`guide-${index}`, Object.fromEntries(Object.entries(guide).filter(([id]) => !['performance','resources'].includes(id)).map(([id, { title, line, html }]) => [id, { title, line, html }])))
}
const archives = {}
for (const tag of tags.slice(0, 3)) {
  const files = readmes.map(path => git('show', `${tag}:${path}`))
  if (files.every(text => text.includes('## '))) {
    archives[tag] = files.map(text => markdown(text.slice(text.indexOf('## ')).split(/^## (性能对比|Performance Comparison)$/m)[0].replaceAll(/<\/?details>|<\/?summary>/g, ''), tag))
  }
}
save('archives', archives)
const tables = guides.map(guide => guide.performance.body.split('\n').filter(line => /^\| \d/.test(line)).map(line => line.split('|').slice(1, -1).map(cell => cell.trim())))
const results = tables[0].map(([id, name, runs, lite, base], index) => {
  const [threads, count] = runs.split(/\s*×\s*/)
  const other = tables[1][index]
  if (id !== other[0] || runs !== other[2] || lite !== other[3] || base !== other[4] || !(+lite > 0 && +base > 0)) throw new Error(`Check benchmark row: ${id}`)
  return { id, name: [name, other[1]], threads: +threads, count: parseFloat(count) * (count.endsWith('M') ? 1e6 : count.endsWith('k') ? 1e3 : 1), lite: +lite, base: +base }
})
if (!results.length || results.length !== tables[1].length) throw new Error('Missing historical benchmark rows')
save('history', results)
const measured = parseBench(read('website/data/1d00c97-msvc.txt'))
if (measured.length !== results.length) throw new Error('Missing benchmark samples')
for (const result of measured) {
  const info = results.find(row=>row.id===result.id)
  if (result.samples.length!==3 || info.count!==result.count || info.threads!==result.threads) throw new Error(`Check measurements: ${result.id}`)
  result.name = info.name
}
save('measured', measured)
const api = extractApi()
save('api', api)
save('meta', { version, commit, release, repo, archives: Object.keys(archives), examples: examples.length, api: api.length })
console.log(`v${version} · ${api.length} API entries · ${examples.length} examples · ${results.length} historical measurements · ${Object.keys(archives).length} archived guides`)
