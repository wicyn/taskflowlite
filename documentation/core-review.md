# Core 兼容性与边界检查

## 编译器兼容性

| 环境 | 复核结果 | 维护建议 |
| --- | --- | --- |
| Ubuntu Clang 18.1.3，C++20 | 当前公共入口通过独立编译。`Coro::ForkOperation` 的约束构造函数已在类内定义。 | 通过协程测试继续覆盖空依赖、单依赖和混合依赖。 |
| Ubuntu Clang 20.1.2，C++20 | 入口消费程序通过。带构造元组与次数的 Module 对象重载会触发编译器崩溃，独立 `clang++ -fsyntax-only` 和 `clang-tidy` 都能复现。 | 将同一组调用保留在编译回归中。若要兼容此版本，可将元组构造与模块重载的约束拆成更小的命名 concept，并验证不可调用类型仍被拒绝。 |

构图示例 31 在 Linux Clang 22.1.8 和 Windows clang-cl 22.1.0 上均编译、运行成功。Linux Clang 22.1.8 也完成了包含这些重载和静态断言的完整 Debug 构建。

协程构造见 [coro.hpp](../taskflowlite/core/coro.hpp)。对象模块的可执行复现见 [构图示例](../examples/31_task_object.cpp) 和 [异步对象示例](../examples/32_async_task_object.cpp)。[次数重载测试](../test/test_iteration_count.cpp) 同时覆盖接受与拒绝的参数类型。

## 协程并行运行多图的计数上限

图调度、协程以及动态依赖提交使用 `std::size_t` 登记未完成数量，外部线程的完成标记使用同一宽度。强前驱数量和后继分界索引与邻接表使用相同的计数宽度。属性标志保留原有位值。[协程调度](../taskflowlite/core/coro.hpp) · [工作节点计数](../taskflowlite/core/work.hpp)

## 静态分析诊断的解释

- `SmallVector` 和 `Work` 的指针拷贝、字节缓冲区及容量计算引发多项 `bugprone-*` 诊断。复核时应区分复制指针表示与复制元素，逐实例核对大小、对齐和生存期。[SmallVector](../taskflowlite/core/small_vector.hpp) · [Work](../taskflowlite/core/work.hpp)
- `SharedWorkStack::size()` 返回带符号计数。其掩码已移除最高位，结果能用 `std::int64_t` 表示。未来修改布局时，宜用编译期断言保留这项约束。[共享工作栈](../taskflowlite/core/shared_work_stack.hpp)
- `Task` 的复制赋值只复制弱句柄指针，自赋值保持原值。移动后的句柄状态、SmallVector 的有效性，以及多个引用的位置顺序，均有专门的断言；这些访问会触发部分静态规则。[任务句柄](../taskflowlite/core/task.hpp) · [Future 测试](../test/test_future.cpp) · [SmallVector 测试](../test/test_small_vector.cpp)

部分诊断来自 Catch2 的模板测试注册、公开接口中具有位置语义的同类型参数，以及显式关闭异常捕获后验证终止行为的独立进程。判断这些告警时，可分别核对注册宏、参数顺序断言和进程退出码。

运行时验证与静态分析分别报告结果。CI 保留 `bugprone-*` 的错误级别，诊断和对应源文件可从 clang-tidy 作业日志定位。
