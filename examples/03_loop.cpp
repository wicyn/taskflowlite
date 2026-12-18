/// @file 03_loop.cpp
/// @brief 演示任务图循环执行——async(flow, N) 固定次数循环与 async(flow, predicate) 条件谓词循环。

#include "../tools/run_program.hpp"
#include "../taskflowlite/taskflowlite.hpp"
#include <iostream>
#include <syncstream>

static int run_example() {
    std::osyncstream(std::cout) << "=== Example 03: Loop Execution ===\n";
    tfl::Executor executor(4);

    // 模式 1：固定次数循环
    {
        tfl::Flow flow;
        int c = 0;
        flow.emplace([&c] {
            std::osyncstream(std::cout) << "Fixed Iteration #" << ++c << "\n";
        });

        std::osyncstream(std::cout) << "--- Running flow 3 times ---\n";
        executor.async(flow, tfl::iteration_t{3}).get();
        if (c != 3) return 1;
    }

    // 模式 2：条件谓词循环
    {
        tfl::Flow flow;
        int state = 0;

        flow.emplace([&state] {
            state += 10;
            std::osyncstream(std::cout) << "Predicate Loop State: " << state << "\n";
        });

        std::osyncstream(std::cout) << "\n--- Running flow until state >= 30 ---\n";
        executor.async(flow, [&state](tfl::iteration_t) noexcept {
            return state >= 30;
        }).get();
        if (state != 30) return 1;
    }

    std::osyncstream(std::cout) << "Loop examples complete!\n";
    return 0;
}

int main() {
    return tfl_tools::run_program(run_example);
}
