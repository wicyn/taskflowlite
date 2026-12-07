/// @brief Coroutine graph nodes and sequential child calls.
#include "../tools/run_program.hpp"
#include <taskflowlite/taskflowlite.hpp>
#include <iostream>

static int run_example() {
    tfl::Executor executor(1);
    tfl::Flow flow;
    int result = 0;
    tfl::Flow left, right;
    int left_value = 0, right_value = 0;
    left.emplace([&] { left_value = 10; });
    right.emplace([&] { right_value = 11; });
    auto compute = flow.emplace([&](tfl::Coro& coro) -> tfl::CoroTask<> {
        // call owns the callable and injects the current Coro into the child.
        auto compute_base = coro.call([](tfl::Coro&) -> tfl::CoroTask<int> { co_return 21; });
        const int first = co_await compute_base;
        co_await coro.run(left, right); // 两个独立图均已完成，可安全读取结果。
        result = first + left_value + right_value;
    }).name("compute");
    auto print = flow.emplace([&] { std::cout << "Result: " << result << '\n'; });
    compute.precede(print);
    executor.async(flow).get();
    return result == 42 ? 0 : 1;
}

int main() {
    return tfl_tools::run_program(run_example);
}
