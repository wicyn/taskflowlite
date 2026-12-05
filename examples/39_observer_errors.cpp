/// @file 39_observer_errors.cpp
/// @brief 在 noexcept 观察回调内保存诊断错误，图完成后由调用线程处理。
#include "../tools/run_program.hpp"
#include <taskflowlite/taskflowlite.hpp>
#include <exception>
#include <iostream>
#include <stdexcept>

struct Observer final : tfl::TaskObserver {
    // 本示例只为一个单次执行的节点注册此实例。
    std::exception_ptr error;
    void on_before(tfl::WorkerView) noexcept override {
        try {
            throw std::runtime_error("trace unavailable");
        } catch (...) {
            error = std::current_exception();
        }
    }
    void on_after(tfl::WorkerView) noexcept override {}
};

static int run_example() {
    tfl::Executor executor(1);
    tfl::Flow flow;
    int calls = 0;
    auto task = flow.emplace([&] { ++calls; });
    auto observer = task.register_observer<Observer>();
    executor.corun(flow);
    if (!observer->error) return 1;
    try {
        std::rethrow_exception(observer->error);
    } catch (const std::runtime_error& error) {
        std::cout << "Observer error: " << error.what() << '\n';
        return calls == 1 ? 0 : 1;
    }
}

int main() {
    return tfl_tools::run_program(run_example);
}
