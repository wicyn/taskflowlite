/// @file 15_observer.cpp
/// @brief 演示 TaskObserver —— 在任务执行前后插入自定义逻辑（日志、计时、tracing）。
///
/// 构建（Linux/GCC）:
/// g++ -std=c++20 -O2 -pthread 15_observer.cpp -o 15_observer -latomic

#include "../tools/run_program.hpp"
#include "../taskflowlite/taskflowlite.hpp"
#include <iostream>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <array>
#include <memory>
#include <syncstream>

/// @brief 每个 Basic 节点独享一个记录槽，在图完成后由调用线程读取。
class TimingObserver final : public tfl::TaskObserver {
    using Clock = std::chrono::steady_clock;
    Clock::time_point m_start{};

public:
    std::size_t worker_id{};
    std::chrono::duration<double, std::milli> elapsed{};

    void on_before(tfl::WorkerView wr) noexcept override {
        worker_id = wr.id();
        m_start = Clock::now();
    }

    void on_after(tfl::WorkerView) noexcept override {
        elapsed = Clock::now() - m_start;
    }
};

static int run_example() {
    std::osyncstream(std::cout) << "=== Example 15: TaskObserver (Timing) ===\n\n";

    tfl::Executor executor(4);

    tfl::Flow flow;
    flow.name("Observed_DAG");

    // 每个节点用独立的 64 位累加器模拟计算。
    auto A = flow.emplace([] {
        volatile std::int64_t x = 0;
        for (int i = 0; i < 10000000; ++i) {
            x = x + i;
        }
    }).name("LoadData");

    auto B = flow.emplace([] {
        volatile std::int64_t x = 0;
        for (int i = 0; i < 5000000; ++i) {
            x = x + i;
        }
    }).name("Process_A");

    auto C = flow.emplace([] {
        volatile std::int64_t x = 0;
        for (int i = 0; i < 8000000; ++i) {
            x = x + i;
        }
    }).name("Process_B");

    auto D = flow.emplace([] {
        volatile std::int64_t x = 0;
        for (int i = 0; i < 2000000; ++i) {
            x = x + i;
        }
    }).name("Merge");

    const std::array tasks{A, B, C, D};
    std::array<std::shared_ptr<TimingObserver>, 4> observers;
    for (std::size_t i = 0; i < tasks.size(); ++i) {
        auto task = tasks[i];
        observers[i] = task.register_observer<TimingObserver>();
    }

    A.precede(B, C);
    D.succeed(B, C);

    // 等待图完成，同时传播任务异常。
    executor.async(flow).get();
    executor.wait_for_all();

    for (std::size_t i = 0; i < tasks.size(); ++i) {
        std::cout << tasks[i].name() << " worker=" << observers[i]->worker_id
                  << " elapsed=" << observers[i]->elapsed.count() << " ms\n";
    }

    return 0;
}

int main() {
    return tfl_tools::run_program(run_example);
}
