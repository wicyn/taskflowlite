import { tr, lang } from './ui.js'

export const guideIndex = [
  ['intro','库概览','Overview','features concepts','Executor Flow Task','01'],
  ['start','快速开始','Quick start','start','FlowBuilder Task Executor','01'],
  ['install','安装与集成','Installation','requirements install subproject package headers','Version','01'],
  ['build','构建与测试','Building and testing','build','TFL_ENABLE_EXCEPTIONS TFL_DEFAULT_QUEUE_SIZE','37'],
  ['graphs','任务图与模块','Graphs and modules','repeat','Flow FlowBuilder Task TaskView','08'],
  ['executor','执行器与协作等待','Executor and waits','','Executor Context Runtime','36'],
  ['async','异步与延迟任务','Asynchronous tasks','async defer','AsyncFuture AsyncTask Executor','19'],
  ['objects','对象任务','Object tasks','objects','TaskObject AsyncTaskObject','31'],
  ['groups','动态调度与任务组','Runtime and groups','groups','Runtime TaskGroup Context','26'],
  ['subflow','动态子图','Dynamic subgraphs','subflow','SubFlow FlowBuilder','27'],
  ['coroutines','C++20 协程','C++20 coroutines','coroutines','Coro CoroTask CoroToken CoroOperation','41'],
  ['branches','条件分支与跳转','Branches and jumps','branches','Branch MultiBranch Jump MultiJump','22'],
  ['semaphore','信号量与资源限制','Semaphore limits','semaphore','Semaphore Task','07'],
  ['errors','异常与协作取消','Errors and cancellation','errors stop','Exception ScopedExceptionAnchor Context','17'],
  ['memory','内存管理','Memory management','','MemoryPool ObjectPool SystemAllocator BlockPool',''],
  ['observe','任务观测与可视化','Observation and D2','visualize','TaskObserver WorkerView WorkerHandler Direction','21'],
  ['contracts','执行约定与生命周期','Lifetimes and safety','contracts','Task AsyncTask AsyncFuture','38'],
]
export const extras = {
  graphs: [
    ['建边与汇合','Edges and joins','Flow 拥有节点，Task 只是句柄。A.precede(B, C) 让 B、C 等待 A；D.succeed(B, C) 等两条路径都到达。普通依赖必须无环，多个无依赖的任务不保证先后顺序。','Flow owns its nodes; Task is a handle. A.precede(B, C) puts B and C after A. D.succeed(B, C) joins both paths. Ordinary dependencies must be acyclic. Independent tasks have no ordering guarantee.'],
    ['复用模块','Reusable modules','把已有 Flow 交给 emplace 创建模块。左值子图由调用者保管，右值可移入。父图运行期间不可并发提交同一个物理子图。','Pass a Flow to emplace to create a module. Keep a borrowed lvalue alive, or move a graph in. Do not submit the same physical subgraph while its parent is running.',`tfl::Flow module, parent;
module.emplace([] {});
parent.emplace(module, 3);
executor.async(parent).get();`],
  ],
  executor: [
    ['提交与等待','Submit and wait','构造 Executor 时指定正数个 Worker。async 返回 Future，get 等待并重抛保存的异常，wait 仅等待。wait_for_all 的范围是整个执行器，不要在其自身的任务中等待整个执行器。','Choose a positive worker count. async returns a future. get waits and rethrows stored exceptions; wait only waits. wait_for_all covers the entire executor, so do not call it from its own tasks.'],
    ['嵌套执行','Nested work','在 Worker 内阻塞等待未完成的子任务可能耗尽线程池。用 corun 同步执行独立图，等待过程中可继续处理工作。Runtime 和 TaskGroup 也提供协作等待。','Blocking a worker on unfinished children can exhaust the pool. Use corun to run independent graphs synchronously while helping with work. Runtime and TaskGroup also support cooperative waiting.',`tfl::Flow left, right;
left.emplace([] {});
right.emplace([] {});
executor.corun(left, right);`],
  ],
  branches: [['Jump 与重试','Jump and retry','Branch 只向选中的后继传播依赖；不要用一个需要全部输入的汇合点连接互斥路径。Jump 直接激活选中目标，适合显式重试。必须设置退出条件，并避免跳回仍在执行的节点。','Branch signals selected successors only. An all-input join cannot complete across mutually exclusive paths. Jump activates a selected target directly. Define an exit condition and never jump into an active node.']],
  memory: [
    ['按尺寸申请','Size classes','默认 MemoryPool 在 256 B 以内按 16 B 递增，之后每个倍增区间分四档，最大 64 KiB。超过容量或默认对齐时回退到系统分配。下面的 37 B 请求落在 48 B 档。','The default MemoryPool uses 16-byte steps through 256 B and four subdivisions per doubling through 64 KiB. Larger or over-aligned requests use the system allocator. This 37-byte request maps to 48 bytes.',`tfl::MemoryPool<> pool;
void* ptr = pool.allocate(37);
tfl::MemoryPool<>::deallocate(ptr, 37);`],
    ['归还与销毁','Returning storage','原始地址、类型、尺寸及对齐必须匹配。ObjectPool 的 create 和 destroy 同时管理对象寿命。停用全局池不影响独立实例。析构前归还所有活动块并结束并发访问。','Match the address, type, size and alignment when returning memory. ObjectPool pairs create with destroy for object lifetime. Disabling the global pool does not disable independent instances. Return all blocks and finish concurrent access before destruction.'],
  ],
  observe: [['两类回调','Two kinds of callbacks','TaskObserver 在任务前后接收 WorkerView；WorkerHandler 对应线程启动和停止。回调为 noexcept，多线程共享状态需同步。建议先记录轻量事件，等任务完成再做格式化和 I/O。','TaskObserver receives WorkerView around task execution. WorkerHandler tracks thread startup and shutdown. Callbacks are noexcept; synchronize shared state. Record small events, then format and write after completion.']],
}
export const architectureIndex = [
  ['lifecycle','图与任务生命周期','Graph lifecycle','Flow FlowBuilder Graph Work','01','flow.hpp',[
    ['构图与所有权','Construction and ownership','Flow → Graph → Work → Task','Flow 通过 FlowBuilder 创建任务。底层 Graph 独占静态 Work，节点之间的边及对外的 Task 都不拥有节点。移动 Flow 要重绑图回指；运行期间保持图结构和借用数据不变。','Flow constructs tasks through FlowBuilder. Graph owns the static Work nodes; edges and Task handles are non-owning. Moving Flow rebinds graph pointers. Keep structure and borrowed data stable during execution.'],
    ['普通依赖与内存序','Dependencies and memory order','A → B ∥ C → D','以菱形图为例，D 的两个强前驱各完成一次就递减一次计数。普通边的完成传播使用 fetch_sub(1, memory_order_acq_rel)，只有读到旧值 1 的线程才调度 D。此顺序不保护 B、C 之间的并发写。','In a diamond, each strong predecessor decrements D’s counter. Normal completion uses fetch_sub(1, memory_order_acq_rel). Only the worker seeing the old value 1 makes D ready. This does not synchronize concurrent writes between B and C.'],
    ['完成传播','Completion','Work → parent → AsyncFuture','就绪后继可由当前 Worker 接力或发布到队列。父级计数跟踪未收尾的工作，完成信号沿父链传播。Branch 只通知选中的目标；Jump 直接激活目标，不能按普通 DAG 推断。','A worker may keep a ready successor or publish it to a queue. Parent counters track outstanding work and propagate completion upward. Branch signals selected successors only; Jump activates targets directly, outside ordinary DAG semantics.'],
  ]],
  ['schedule','执行器与工作窃取','Workers and stealing','Executor Worker Notifier SharedWorkStack','30','executor.hpp',[
    ['工作发布','Publishing work','Executor → Worker → BoundedQueue','Executor 在构造时建立固定 Worker 集合。来自本执行器 Worker 的工作优先走本地有界队列；外部提交或本地溢出的工作可以进入分片 SharedWorkStack。不同执行器不能共享 Worker 身份。','Executor starts a fixed set of workers. Submissions from its workers favor bounded local queues. External work and overflow can enter sharded SharedWorkStack instances. Worker identity is executor-specific.'],
    ['空闲时窃取','Stealing','local → steal → Notifier','没有本地任务时，Worker 在预算内尝试从共享结构或其他 Worker 窃取。可用任务的执行顺序不构成稳定的 FIFO 保证。模拟器只演示依赖与负载迁移，不重现真实竞争。','Idle workers probe shared structures and other workers within a steal budget. Ready tasks have no stable FIFO guarantee. The simulator illustrates dependencies and load transfer, not real races.'],
    ['休眠与唤醒','Parking and waking','prepare_wait → recheck → commit_wait','prepare_wait 后再次检查队列，发现新任务或停止信号则 cancel_wait；仍然空闲才 commit_wait。这次复查覆盖登记等待与正式休眠之间的发布窗口。','After prepare_wait, scan queues again. Cancel the wait if work or shutdown appears. Otherwise commit_wait. The second scan covers publication between registration and parking.'],
  ]],
  ['coroutine','协程与动态执行','Coroutine execution','Coro CoroTask CoroToken Runtime','42','coro.hpp',[
    ['调用与派发','Calling and spawning','call → child frame → parent frame','call 在同一 Work 内顺序切换协程帧。fork 创建独立子工作，返回 Future 表示已经提交而非完成；join 等待派生工作，并在局部借用失效前收口。','call transfers between frames within one Work. fork dispatches a separate child and returns a future for submission, not completion. join waits for spawned children before borrowed locals expire.'],
    ['外部恢复','External resumption','await_suspend → CoroToken → resume','外部通知可能早于挂起交接完成，此时等待方可以直接继续；交接后的有效通知通过执行器恢复。Token 非拥有，resume 成功只表示请求被接受。恢复线程可能变化。','An early notification can allow the awaiting frame to continue directly. After handoff, a valid notification schedules resumption. Tokens do not own frames. An accepted resume does not imply completion on the same thread.'],
    ['动态工作与失败边界','Dynamic work and failures','Runtime → TaskGroup → cowait','Runtime 可派发任务，SubFlow 在运行时构图后显式 run。异常可由 Future 或局部锚点保存，等待接口决定何时重抛。停止请求默认可传给派生工作，但不会强制停止外部 I/O。','Runtime can dispatch children. A dynamic SubFlow needs an explicit run. Futures or local anchors store exceptions until the appropriate wait rethrows them. Stop normally propagates to children but never interrupts external I/O forcibly.'],
  ]],
  ['memory','内存池与对象寿命','Storage and lifetime','MemoryPool BlockPool ObjectPool','', 'block_pool.hpp',[
    ['尺寸档与桶','Classes and buckets','MemoryPool → BlockPool → Bucket → Slab','默认 MemoryPool 每档 8 桶，Slab 的用户存储目标为 16 KiB，至少容纳一块。当前头文件中 PrefillCount 默认为 BucketCount，各桶预填首个 Slab。实际占用还包括对齐与元数据。','The default MemoryPool uses eight buckets per class and a 16 KiB target payload per slab, with at least one block. PrefillCount defaults to BucketCount in the current headers. Alignment and metadata add overhead.'],
    ['跨线程归还','Cross-thread returns','Block → CAS → returned → exchange','块头定位原桶；归还端通过 CAS 发布到原子链。分配端持桶锁优先取本地空闲块，耗尽时用 exchange 接管归还链，必要时扩容。已挂入的 Slab 保留至析构。','The block header identifies its home bucket. Returns publish to an atomic list via CAS. The allocator locks that bucket, uses local free blocks first, then takes the return list with exchange. Attached slabs remain until destruction.'],
  ]],
]
export const groups = {
  graph:['任务图','Graphs'], executor:['执行与同步','Execution'], async:['异步任务','Async'], coro:['协程','Coroutines'],
  observe:['观测与异常','Observation and errors'], memory:['内存管理','Memory'], common:['通用类型与约束','Types and concepts'],
  config:['配置宏','Configuration'], internal:['内部实现','Internals'],
}
export const guideSections = () => lang() ? import('./generated/guide-1.json').then(module => module.default) : import('./generated/guide-0.json').then(module => module.default)
export const levels = () => [tr('基础','Basic'),tr('进阶','Intermediate'),tr('高级','Advanced')]
