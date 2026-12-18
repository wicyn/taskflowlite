import { readFileSync, readdirSync } from 'node:fs'

const types = {
  graph: 'Flow FlowBuilder Task TaskView TaskObject Branch MultiBranch Jump MultiJump TaskType Direction',
  executor: 'Executor Context Runtime SubFlow TaskGroup Semaphore',
  async: 'AsyncFuture AsyncTask AsyncTaskObject',
  coro: 'Coro CoroTask CoroToken CoroAwaiter',
  observe: 'TaskObserver WorkerHandler WorkerView Exception ScopedExceptionAnchor',
  memory: 'MemoryPool ObjectPool SystemAllocator BlockPool SizeClassTraits HybridSizeClass TableSizeClass PowerOfTwoSizeClass SubdividedSizeClass',
  common: 'Version pack',
  internal: 'Graph Work Worker Notifier SharedWorkStack BoundedQueue',
}

function docs(lines, start) {
  while (start && !lines[start-1].trim()) start--
  let first = start
  while (first && /^\s*\/\/\//.test(lines[first - 1])) first--
  return lines.slice(first, start).map(text => text.replace(/^\s*\/\/\/\s?/, '')).join('\n').trim()
}

function definition(lines, start) {
  let first = start
  while (first && /^(?:template\s*<|\s+(?:requires\b|\S))/.test(lines[first - 1]) && !/^\s*\/\//.test(lines[first - 1])) first--
  return { line: first + 1, doc: docs(lines, first), signature: lines.slice(first, start + 1).join(' ').replace(/\s+/g, ' ').replace(/\s*\{$/, '') }
}

function members(lines, start, publicByDefault) {
  const items = []
  let visible = publicByDefault
  for (let index = start + 1; index < lines.length && !/^};/.test(lines[index]); index++) {
    const text = lines[index]
    if (/^(private|protected|public):/.test(text)) visible = text.startsWith('public')
    if (!visible || !/^    [^\s\/#}]/.test(text) || /^(?:    (?:friend|static_assert|class|struct|private|protected|public)\b|    :)/.test(text)) continue
    const line = index + 1
    let signature = text.trim()
    while (!/[;{]\s*(?:\/\/.*)?$/.test(signature) && !/\{.*\}/.test(signature.replace(/\w+\{\}/g, '')) && /^    \S|^     /.test(lines[index + 1] ?? '')) {
      signature += ' ' + lines[++index].trim()
    }
    signature = signature.replace(/\s+\/\/.*$/, '').replace(/\s+\{.*$/, '').replace(/\s+/g, ' ')
    if (/\b(?:friend|class|struct)\b/.test(signature.replace(/<class /g, '<')) || signature.includes('= delete')) continue
    const head = signature.replace(/\[\[.*?\]\]/g, '').replace(/\bstd::\w+\([^()]*\)/g, '').replace(/\s+noexcept\(.*/, '')
    const name = signature.match(/^(?:using |(?:inline )?static constexpr [\w:]+ )(\w+)\s*=/)?.[1] ?? head.match(/(operator(?:\(\)|\[\]|[^()]+)|~?\w+)\s*\(/g)?.map(part => part.slice(0, -1).trim()).find(part => !['requires','noexcept','decltype','alignas','sizeof','explicit','static_cast'].includes(part))
    if (!name || name.startsWith('_')) continue
    items.push({ name, signature, line, doc: docs(lines, line - 1) })
  }
  return items
}

export function extractApi() {
  const paths = ['taskflowlite/taskflowlite.hpp', ...readdirSync('taskflowlite/core').filter(path => path.endsWith('.hpp')).map(path => `taskflowlite/core/${path}`)]
  const headers = paths.map(path => ({ path, lines: readFileSync(path, 'utf8').split(/\r?\n/) }))
  const entries = []
  for (const [group, names] of Object.entries(types)) {
    for (const name of names.split(' ')) {
      const pattern = new RegExp(`^(enum class|class|struct) (?:alignas\\([^)]+\\) )?${name}(?: |$)(?!.*;)`)
      const matches = (text, index, lines) => pattern.test(text) || (text.startsWith('class [[') && lines[index + 1]?.startsWith(name + ' '))
      const source = headers.find(file => file.lines.some(matches))
      if (!source) throw new Error(`Missing declaration: ${name}`)
      const { path, lines } = source
      const index = lines.findIndex(matches)
      const kind = lines[index].match(pattern)?.[1] || 'class'
      const declaration = definition(lines, index)
      if (lines[index].startsWith('class [[')) declaration.signature += ' ' + lines[index + 1].replace(/\s*\{$/, '')
      const items = kind === 'enum class' ? lines.slice(index + 2, lines.indexOf('};', index)).flatMap((text, offset) => {
        const [signature, doc] = text.trim().split(/,?\s*\/\/\/<\s*/)
        return signature ? [{ name: signature.split(/\s/)[0], signature, doc, line: index + offset + 3 }] : []
      }) : members(lines, index, kind === 'struct')
      entries.push({ name, group, kind, path, ...declaration, items })
    }
  }
  for (const { path, lines } of headers) {
    let internal = false
    lines.forEach((text, index) => {
      if (/^namespace (detail|impl)\s*\{/.test(text)) internal = true
      if (/^}\s*\/\/\s*namespace (detail|impl)/.test(text)) internal = false
      if (internal) return
      const concept = text.match(/^concept (\w+) =/)
      const macro = text.match(/^#(?:ifndef|define) (TFL_\w+|TASKFLOWLITE_VERSION_\w+)/)
      if (macro && text.startsWith('#define TFL_')) return
      const free = text.match(/^constexpr [\w: *]+ (to_string(?:_view)?)\((\w+)/)
      const lifetime = text.match(/^(?:\[\[nodiscard\]\] )?TFL_FORCE_INLINE (?:T\*|void) (create|destroy)\(/)
      const alias = text.match(/^using (DefaultMemoryPool|\w+_return_t|coro_result_t|iteration_t) = /)
      const helper = text.match(/^constexpr std::int32_t (EnumMax)\(/)
      const global = text.match(/^inline (?:constexpr Version |DefaultMemoryPool )(version|default_memory_pool)\b/)
      if (!concept && !macro && !free && !lifetime && !alias && !helper && !global) return
      const name = concept?.[1] || macro?.[1] || alias?.[1] || lifetime?.[1] || helper?.[1] || global?.[1] || `${free[1]}(${free[2]})`
      const entry = definition(lines, index)
      if (concept || name==='version') {
        let end = index
        let depth = 0
        for (; end < lines.length; end++) {
          depth += lines[end].split('{').length - lines[end].split('}').length
          if (!depth && /;\s*$/.test(lines[end])) break
        }
        if (end===lines.length) throw new Error(`Unterminated declaration ${name}`)
        entry.signature = lines.slice(entry.line - 1, end + 1).join('\n')
      }
      if (name==='default_memory_pool') {
        entry.signature = lines.slice(index-1,index+4).join('\n')
        entry.doc = docs(lines,index-1)
      }
      if (name==='TFL_ENABLE_EXCEPTIONS') entry.doc = docs(lines,lines.findIndex(line=>line.startsWith('#if defined(__cpp_exceptions)')))
      if (macro && text.startsWith('#ifndef')) entry.signature = name
      const group = macro ? 'config' : path.endsWith('memory_pool.hpp') ? 'memory' : 'common'
      const kind = concept ? 'concept' : macro ? 'macro' : alias ? 'alias' : global ? 'variable' : 'function'
      entries.push({ name, path, group, kind, ...entry, items: [] })
    })
  }
  return entries
}
