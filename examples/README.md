# 示例

每个 `.cpp` 文件都是可以独立构建和运行的完整示例。

## 构建和运行

在仓库根目录执行：

```sh
cmake -S . -B build/examples -DCMAKE_BUILD_TYPE=Release -DTFL_BUILD_EXAMPLES=ON
cmake --build build/examples --config Release --target run_all_examples
```

只构建一个示例：

```sh
cmake --build build/examples --config Release --target tfl_ex_01_basic_dag
```

可执行文件位于 `build/examples/bin/examples/`，多配置生成器会再按 `Release` 等配置分目录。

## 示例索引

| 示例 | 内容 |
| --- | --- |
| 01–06 | DAG、并行、循环、Runtime、Branch、Jump |
| 07–13 | Semaphore、静态嵌套模块、Flow 流水线、D2 导出、构图、Jump 训练循环与归约 |
| 14–19 | 异步链、Observer、异常、取消、生产消费流水线、动态依赖 |
| 20–26 | 并行索引、追踪、状态机、归约、递归 Runtime、重试、TaskGroup |
| 27–33 | 动态子图、静止期编辑与对象状态更新、Future 结果、Worker 回调、对象任务、unchecked 建边 |
| [34_dependency_errors.cpp](34_dependency_errors.cpp) | 依赖校验、异常传播与错误处理 |
| [35_bounded_queue_overflow.cpp](35_bounded_queue_overflow.cpp) | 有界队列与溢出回调 |
| [36_corun.cpp](36_corun.cpp) | Executor、Runtime 和 TaskGroup 多图执行，单 Worker 嵌套与局部异常恢复 |
| [37_no_exceptions.cpp](37_no_exceptions.cpp) | 禁用编译器异常的完整程序 |
| [38_context_and_stop.cpp](38_context_and_stop.cpp) | Context 信息与子任务停止继承 |
| [39_observer_errors.cpp](39_observer_errors.cpp) | 在 noexcept 观察回调内保存错误并在任务完成后读取 |
| [40_coroutine.cpp](40_coroutine.cpp) | Coroutine 节点、call 子协程与 run 多图 |
| [41_coroutine_fork.cpp](41_coroutine_fork.cpp) | fork 依赖、join 与结果读取 |
| [42_coroutine_external.cpp](42_coroutine_external.cpp) | `yield` 主动让出、`suspend` 等待外部 Token、协作停止与令牌失效 |

示例 05 用图完成回调收尾互斥路径，并演示如何汇合固定选中的多个强前驱。示例 06 和 12 显式选择 Jump 的结束目标，示例 12 检查训练恰好运行五轮且只保存一次。

示例 20 核对一千万以内的素数总数 664,579。示例 22 逐条验证拒单、退款与发货都只触发一次完成节点。示例 25 对第四次调用恢复和连续三次失败分别检查调用次数与清理次数。
