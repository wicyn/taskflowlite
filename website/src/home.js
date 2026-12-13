import { tr, title, icon, link, code, meta, source } from './ui.js'
import { snippets } from './snippets.js'
import { diagram, animateGraph } from './diagram.js'

const demos = [
  ['GitFork','任务依赖','Task graph','让 B 和 C 在 A 完成后并行执行，等两者都完成后再执行 D。','Run B and C in parallel after A. D waits for both to finish.','start'],
  ['Zap','异步任务','Async tasks','提交两个独立计算。等它们完成后，第三个任务读取结果，相加得到 42。','Submit two independent calculations, then read their results in a third task to get 42.','async'],
  ['Shuffle','协程','Coroutines','用 fork 派发子任务。join 挂起当前协程，等待子任务完成，再读取结果。','Fork a child, suspend the coroutine at join, then read the completed result.','coroutines'],
]
const features = [
  ['Network','任务图与依赖','Task graphs','用 precede 和 succeed 连接节点，把整张图作为模块复用。','Link nodes with precede and succeed. Reuse a graph as a module.','guide/graphs'],
  ['Cpu','统一执行器','Unified executor','在同一线程池中调度就绪任务，通过工作窃取分配负载。','Schedule ready work in one pool and balance load through stealing.','architecture/schedule'],
  ['Zap','异步任务与结果','Asynchronous results','即时提交或延迟启动，通过 AsyncFuture 共享完成状态和结果。','Submit now or start later. Share completion and results with AsyncFuture.','guide/async'],
  ['Shuffle','C++20 协程','C++20 coroutines','顺序调用、分叉汇合，或挂起等待外部完成通知。','Call, fork, join or suspend until an external event arrives.','guide/coroutines'],
  ['Boxes','动态调度与子图','Dynamic subgraphs','用 Runtime 派发工作，用 SubFlow 在运行时构图。','Spawn work with Runtime or build a SubFlow inside a running task.','guide/groups'],
  ['GitBranch','分支与跳转','Branches and jumps','按条件选择后继，用显式跳转描述重试和循环。','Select successors conditionally or use explicit jumps for retries.','guide/branches'],
  ['LockKeyhole','同步与执行控制','Execution control','用信号量限制资源，处理异常并协作响应停止请求。','Limit access with semaphores, handle errors and respond to stop requests.','guide/semaphore'],
  ['Layers','内存管理','Memory management','按请求尺寸分配固定块，支持跨线程归还。','Allocate by size class and return blocks across threads.','guide/memory'],
  ['Activity','观测与可视化','Observability','用观察者追踪任务，导出 D2 查看图结构。','Trace tasks with observers and inspect graph structure through D2.','guide/observe'],
]
export function home(page) {
  page.innerHTML = `<section class="hero"><div class="wrap intro"><div class="hero-copy">
      <a class="version" href="#/project"><span></span>v${meta.version} ${meta.release ? tr('正式版','Release') : tr('开发版','Development')}${icon('ChevronRight',14)}</a>
      <h1>Taskflow<span>Lite</span></h1>
      <h2>${tr('轻量、现代、统一的 C++20 任务并行库','Modern, lightweight C++20 task parallelism')}</h2>
      <p>${tr('统一调度任务图、异步任务、协程与动态子图。<br>你只需描述任务依赖，剩下的交给 TaskflowLite。','Bring graphs, async tasks, coroutines and dynamic work together in one executor. Describe the dependencies. TaskflowLite handles the scheduling.')}</p>
      <div class="actions"><a class="btn primary" href="#/guide/start">${tr('快速开始','Get started')}${icon('ArrowRight',19)}</a><a class="btn" href="#/guide">${icon('BookOpen',18)}${tr('查看文档','Read docs')}</a></div>
      <div class="facts"><a href="#/guide/install">${icon('Box',17)}C++20</a><a href="#/guide/install/headers">${icon('FileCode2',17)}Header-only</a><a href="${source('LICENSE')}">${icon('Scale',17)}MIT License</a></div>
    </div>${diagram()}</div></section>
    <section class="band"><div class="wrap learn section">
      <div><div class="eyebrow">${tr('快速入门','Quick start')}</div><h2>${tr('从一张任务图开始','Start with a task graph')}</h2>
        <p>${tr('包含一个头文件，即可定义任务、建立依赖并提交执行。','Include one header to define tasks, link dependencies and submit work.')}</p>
        <div class="tabs" aria-label="${tr('代码示例','Code examples')}">${demos.map(([symbol,zh,en],index) => `<button data-demo="${index}">${icon(symbol,17)}${tr(zh,en)}</button>`).join('')}</div>
        <div class="demo-info"></div>
      </div><div id="example-code"></div>
    </div></section>
    <section class="wrap section capabilities"><div class="eyebrow">${tr('核心能力','Capabilities')}</div><h2>${tr('一个执行器，多种任务模型','One executor, many task models')}</h2>
      <div class="features">${features.map(([symbol,zh,en,desc,detail,to]) => `<a href="#/${to}">${icon(symbol,24)}<h3>${tr(zh,en)} ${icon('ArrowUpRight',16)}</h3><p>${tr(desc,detail)}</p></a>`).join('')}</div>
    </section>
    <section class="band"><div class="wrap section explore"><div><div class="eyebrow">${tr('开发者资源','Developer resources')}</div><h2>${tr('深入 TaskflowLite','Explore TaskflowLite')}</h2>
      <p>${tr('64 位平台 · GCC 13+、Clang 或 MSVC，需要支持 C++20 的标准库。通过 CMake 3.21+ 集成，核心库无第三方运行时依赖。','Target 64-bit platforms with GCC 13+, Clang or MSVC and a C++20 standard library. Integrate with CMake 3.21+. No third-party runtime dependencies.')}</p>
      <a href="${meta.repo}/actions" class="text-link">Ubuntu · Windows · macOS CI ${icon('ExternalLink',15)}</a></div>
      <div class="resources">${['guide','api','examples','architecture','performance','lab','tools','project'].map(key => link(key,title(key))).join('')}</div>
    </div></section>`
  function demo(index) {
    const [, zh, en, description, english, id] = demos[index]
    page.querySelectorAll('[data-demo]').forEach(button => button.setAttribute('aria-pressed', +button.dataset.demo === index))
    page.querySelector('#example-code').innerHTML = code(snippets[index])
    page.querySelector('.demo-info').innerHTML = `<p>${tr(description,english)}</p>${link(`guide/${id}`, tr(`了解${zh}`,`Explore ${en.toLowerCase()}`))}`
  }
  page.querySelectorAll('[data-demo]').forEach(button => button.onclick = () => demo(+button.dataset.demo))
  demo(0)
  return animateGraph(page)
}
