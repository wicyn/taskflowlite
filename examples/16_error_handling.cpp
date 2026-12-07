/// @file 16_error_handling.cpp
/// @brief 演示异常处理：AsyncFuture::get、图内传播和 TaskGroup 局部异常处理。

#include "../tools/run_program.hpp"
#include "../taskflowlite/taskflowlite.hpp"
#include <iostream>
#include <stdexcept>
#include <syncstream>

static int run_example() {
    std::osyncstream(std::cout) << "=== Example 16: Error Handling ===\n\n";
    tfl::Executor executor(4);
    int caught = 0;
    bool downstream_ran = false;

    // ================================================================
    // Part 1: wait 只同步，get 可重复重抛异常
    // ================================================================
    auto failed = executor.async([]() -> int {
        throw std::runtime_error("async task failed");
    });
    failed.wait();
    try {
        (void)failed.get();
    } catch (const std::exception& error) {
        ++caught;
        std::osyncstream(std::cout) << "Caught via AsyncFuture::get(): " << error.what() << "\n";
    }

    // ================================================================
    // Part 2: 图内异常由提交句柄接收，依赖后继不会执行
    // ================================================================
    tfl::Flow flow;
    auto bad = flow.emplace([] { throw std::logic_error("graph task failed"); });
    auto downstream = flow.emplace([&] {
        downstream_ran = true;
        std::osyncstream(std::cout) << "This successor must not run\n";
    });
    bad.precede(downstream);
    // 保留句柄到 catch 之后，让异常读取与 Work 回收的先后关系对 TSan 可见，
    // 避免仅依赖 libstdc++ 内部未插桩的 exception_ptr 引用计数。
    auto graph_result = executor.async(flow);
    try {
        graph_result.get();
    } catch (const std::exception& error) {
        ++caught;
        std::osyncstream(std::cout) << "Graph exception: " << error.what() << "\n";
    }

    // ================================================================
    // Part 3: TaskGroup 显式 cowait，在局部作用域捕获子任务异常
    // ================================================================
    executor.async([&](tfl::Runtime& rt) {
        try {
            tfl::TaskGroup group(rt);
            group.silent_async([] { throw std::runtime_error("child failed"); });
            group.cowait(); // 显式等待并重抛；析构 noexcept，只等待，不报告子异常。
        } catch (const std::exception& error) {
            ++caught;
            std::osyncstream(std::cout) << "Recovered locally: " << error.what() << "\n";
        }
        std::osyncstream(std::cout) << "Parent can continue after local recovery\n";
    }).get();

    // ================================================================
    // Part 4: 顶层 silent_async 没有结果句柄，需在任务内部自行处理异常
    // ================================================================
    executor.silent_async([&] {
        try {
            throw std::runtime_error("fire-and-forget error");
        } catch (const std::exception& error) {
            ++caught;
            std::osyncstream(std::cout) << "Handled inside silent_async: " << error.what() << "\n";
        }
    });
    executor.wait_for_all();
    return caught == 4 && !downstream_ran ? 0 : 1;
}

int main() {
    return tfl_tools::run_program(run_example);
}
