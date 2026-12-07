/// @file 02_parallel.cpp
/// @brief 演示数据并行——通过 emplace 可变参数一次创建多个任务，利用 atomic 统计完成数。
///   各任务共享计数器，按值捕获任务编号和基数。

#include "../tools/run_program.hpp"
#include "../taskflowlite/taskflowlite.hpp"
#include <iostream>
#include <atomic>
#include <syncstream>

static int run_example() {
    std::osyncstream(std::cout) << "=== Example 02: Parallel Tasks ===\n";
    tfl::Executor executor(4);
    tfl::Flow flow;

    std::atomic<int> counter{0};
    int base_value = 100;

    std::osyncstream(std::cout) << "Starting parallel tasks...\n";

    flow.emplace(
        [&counter, id=1, base_value] {
            std::osyncstream(std::cout) << "Task " << id << " computed: " << base_value + id << "\n";
            counter.fetch_add(1, std::memory_order_relaxed);
        },
        [&counter, id=2, base_value] {
            std::osyncstream(std::cout) << "Task " << id << " computed: " << base_value + id << "\n";
            counter.fetch_add(1, std::memory_order_relaxed);
        },
        [&counter, id=3, base_value] {
            std::osyncstream(std::cout) << "Task " << id << " computed: " << base_value + id << "\n";
            counter.fetch_add(1, std::memory_order_relaxed);
        },
        [&counter, id=4, base_value] {
            std::osyncstream(std::cout) << "Task " << id << " computed: " << base_value + id << "\n";
            counter.fetch_add(1, std::memory_order_relaxed);
        }
        );

    executor.async(flow).get();

    std::osyncstream(std::cout) << "Executed " << counter.load() << " parallel tasks\n";
    return counter.load() == 4 ? 0 : 1;
}

int main() {
    return tfl_tools::run_program(run_example);
}
