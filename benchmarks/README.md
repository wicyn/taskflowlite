# Benchmark

`bench_taskflowlite` 与 `bench_taskflow` 使用相同场景、重复次数和共享计数校验，适合在同一机器和构建配置下比较。`bench_core` 单独覆盖同步 corun、三种执行上下文，以及 Runtime / TaskGroup 的重复和已完成依赖，另含 Coroutine 的 call / fork / join 与 run 多图场景。

```sh
cmake --preset benchmarks
cmake --build --preset benchmarks --parallel 4
ctest --preset benchmarks
```

也可在常规构建中启用 `TFL_BUILD_BENCHMARKS=ON`；Windows 可使用 Visual Studio 生成器并指定 Release。离线时用 `TASKFLOW_LOCAL_PATH` 指定包含 `taskflow/taskflow.hpp` 的目录。

每个程序支持相同参数：

```sh
bench_taskflowlite --smoke
bench_taskflow --smoke
bench_core --smoke
bench_memory_pool --smoke
```

`bench_memory_pool` 以每批 64 块混合申请 16、48、256、1024 字节。它覆盖单线程和 8 线程本地归还、8 线程环形交接，以及 16 线程下的 8 桶与 16 桶对照。环形交接每批包含两次屏障同步。集中归还场景由 1 个线程持续分配、8 个线程归还上批内存，每交接 4096 块同步一次。

每个场景在计时前构造一个独立的 `MemoryPool`，由所有参与线程共享，直到归还完成且线程退出。全局入口开关不改变这些实例的路由。单档对照把四种请求都送入 1024 字节档，比较 16 个线程在 1 桶和 16 桶配置下的耗时。[池实例与全局开关](../documentation/memory-design-options.md)

`--smoke` 保留场景结构，将重复次数限制为最多 3 次。启用测试后，CTest 为每个基准程序注册 smoke 测试。校验失败或任务异常会导致非零退出码。

默认完整运行包括原子计数校验。两套对比基准均在计时前构建执行器和静态图。计时从首次提交开始，到 Future 完成为止，包含提交和等待。校验在计时结束后检查执行次数。场景 12 双方均使用原生模块，场景 13 的相同内图工作量分别通过模块迭代和 Taskflow 子任务中的循环 corun 实现，应结合这个差异解读耗时。`bench_core` 的动态场景包含子任务创建成本。

使用 `--no-verify` 可去掉计数校验开销，输出会注明校验已关闭；进行对比时双方须使用相同参数。`--help` 显示帮助，非法参数返回非零退出码。`run_all_benchmarks` 构建并运行全部基准程序的完整工作量。
