/// @file 28_task_editing.cpp
/// @brief 演示 FlowBuilder 与 Task 编辑：placeholder、linearize、erase 与两轮之间的状态配置。

#include "../tools/run_program.hpp"
#include "../taskflowlite/taskflowlite.hpp"
#include <iostream>
#include <syncstream>
static int run_example() {
    std::osyncstream(std::cout) << "=== Example 28: Task Editing ===\n";
    tfl::Executor executor(2);
    tfl::Flow flow;
    int result = 0;
    int input = 20;
    auto first = flow.emplace([&] { result = input; }).name("first");
    auto barrier = flow.placeholder().name("barrier");
    auto second = flow.emplace([&] { result += 22; }).name("second");
    auto last = flow.emplace([&] { std::osyncstream(std::cout) << "Result: " << result << "\n"; });
    flow.linearize(first, barrier, second, last);
    executor.async(flow).get();
    if (result != 42) return 1;

    // 必须等待本轮完成后修改图。erase 会断开双向边，但不会自动连接两侧。
    flow.erase(second);
    second.reset();  // erase 后原句柄悬空，不得再查询节点
    barrier.precede(last);
    input = 7;
    executor.async(flow).get();
    return result == 7 ? 0 : 1;
}

int main() {
    return tfl_tools::run_program(run_example);
}
