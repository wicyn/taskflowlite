/// @file 08_subflow.cpp
/// @brief 演示静态模块嵌套，emplace(Flow, N) 将子图作为 Graph 节点挂入父图并执行 N 次。
///   展示主图与子图通过 Lambda 引用捕获共享同一变量的经典模式。

#include "../tools/run_program.hpp"
#include "../taskflowlite/taskflowlite.hpp"
#include <iostream>
#include <syncstream>

static int run_example() {
    std::osyncstream(std::cout) << "=== Example 08: Module (Nested Flow) ===\n";

    tfl::Executor executor(4);

    int global_record = 0; // 主图和子图共享的状态

    // 1. 构建子图
    tfl::Flow module;
    module.name("Data_Processor");

    // 子图内部捕获 global_record
    auto s_a = module.emplace([&global_record] {
        std::osyncstream(std::cout) << "    [Module] Step A. Record: " << ++global_record << "\n";
    });
    auto s_b = module.emplace([&global_record] {
        std::osyncstream(std::cout) << "    [Module] Step B. Record: " << ++global_record << "\n";
    });
    s_a.precede(s_b);

    // 2. 构建主图
    tfl::Flow main_flow;
    main_flow.name("Main_App");

    // 主图也捕获 global_record
    auto start = main_flow.emplace([&global_record] {
        std::osyncstream(std::cout) << "[Main] System Boot. Record: " << global_record << "\n";
    });

    // 3. 将子图挂载到主图中，循环 2 次
    auto module_task = main_flow.emplace(std::move(module), tfl::iteration_t{2}).name("Processor_Module");

    auto end = main_flow.emplace([&global_record] {
        std::osyncstream(std::cout) << "[Main] System Shutdown. Final Record: " << global_record << "\n";
    });

    start.precede(module_task);
    module_task.precede(end);

    executor.async(main_flow).get();
    return global_record == 4 ? 0 : 1;
}

int main() {
    return tfl_tools::run_program(run_example);
}
