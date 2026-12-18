/// @file test_task_group.cpp
/// @brief TaskGroup 测试 —— 作用域等待、返回值、依赖、图提交和停止域。

#include "test_common.hpp"

using tfl_test::TestEnv;

// ============================================================================
// SECTION 1: 作用域内的结构化并发
// ============================================================================

/// @test [task-group][cowait] 单 worker 下显式与析构等待均可执行全部子任务。
TEST_CASE("TaskGroup: explicit cowait and destructor wait", "[task-group][cowait]") {
    TestEnv env(1);
    std::atomic<int> count{0};
    const bool explicit_cowait = GENERATE(false, true);
    auto parent = env.executor.async([&](tfl::Runtime& rt) {
        {
            tfl::TaskGroup group(rt);
            for (int i = 0; i < 16; ++i) group.silent_async([&] { ++count; });
            if (explicit_cowait) group.cowait();
        }
        return count.load();
    });
    REQUIRE(parent.get() == 16);
}

/// @test [task-group][async] Future 依赖、Runtime/SubFlow 返回值。
/// @note 保留无捕获 SubFlow 初始化的历史回归覆盖。
TEST_CASE("TaskGroup: result types and dependency fan-in", "[task-group][async][core-regression]") {
    TestEnv env(1);
    auto parent = env.executor.async([](tfl::Runtime& rt) {
        tfl::TaskGroup group(rt);
        auto first = group.async([] { return 20; });
        auto second = group.async([](tfl::Runtime&) { return 22; });
        auto sum = group.async([first, second] { return first.get() + second.get(); }, first, second);
        auto value = group.async([] { return 7; });
        auto dynamic = group.async([](tfl::SubFlow& sf) {
            (void)sf.emplace([] {});
            sf.run();
            return 3;
        });
        group.cowait();
        return sum.get() + value.get() + dynamic.get() + static_cast<int>(group.size());
    });
    REQUIRE(parent.get() == 52);
}

// ============================================================================
// SECTION 2: 图重载和局部异常恢复
// ============================================================================

/// @test [task-group][graph] 图的单次、次数、谓词和回调重载均真实实例化。
TEST_CASE("TaskGroup: graph overloads", "[task-group][graph]") {
    TestEnv env(1);
    const int mode = GENERATE(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12);
    int count = 0, callbacks = 0;
    auto parent = env.executor.async([&](tfl::Runtime& rt) {
        tfl::Flow flow;
        (void)flow.emplace([&] { ++count; });
        tfl::TaskGroup group(rt);
        auto callback = [&] { ++callbacks; };
        auto predicate = [](tfl::iteration_t iteration) { return iteration == 3; };
        switch (mode) {
        case 0: (void)group.async(flow); break;
        case 1: (void)group.async(flow, callback); break;
        case 2: (void)group.async(flow, tfl::iteration_t{3}); break;
        case 3: (void)group.async(flow, tfl::iteration_t{3}, callback); break;
        case 4: (void)group.async(flow, predicate); break;
        case 5: (void)group.async(flow, predicate, callback); break;
        case 6: group.silent_async(flow); break;
        case 7: group.silent_async(flow, callback); break;
        case 8: group.silent_async(flow, tfl::iteration_t{3}); break;
        case 9: group.silent_async(flow, tfl::iteration_t{3}, callback); break;
        case 10: group.silent_async(flow, predicate); break;
        case 11: group.silent_async(flow, predicate, callback); break;
        case 12: group.run(flow); break;
        default: throw std::logic_error("Unknown graph overload");
        }
        group.cowait();  // flow 的生命周期必须覆盖全部子任务
    });
    REQUIRE_NOTHROW(parent.get());
    REQUIRE(count == ((mode % 6 < 2 || mode == 12) ? 1 : 3));
    REQUIRE(callbacks == ((mode < 12 && mode % 2 == 1) ? 1 : 0));
}

/// @test [task-group][exception] 显式 cowait 重抛组内异常，析构只负责无异常等待。
TEST_CASE("TaskGroup: explicit cowait exception is locally recoverable", "[task-group][exception]") {
    TestEnv env(1);
    auto parent = env.executor.async([](tfl::Runtime& rt) {
        try {
            tfl::TaskGroup group(rt);
            group.silent_async([] { throw std::runtime_error("child"); });
            group.cowait();
        } catch (const std::runtime_error&) {
            return 42;
        }
        return 0;
    });
    REQUIRE(parent.get() == 42);
}

TEST_CASE("TaskGroup: destructor waits without throwing during unwinding", "[task-group][exception]") {
    STATIC_REQUIRE(std::is_nothrow_destructible_v<tfl::TaskGroup>);
    TestEnv env(1);
    bool child_ran = false;
    auto parent = env.executor.async([&](tfl::Runtime& rt) {
        tfl::TaskGroup group(rt);
        group.silent_async([&] { child_ran = true; throw std::runtime_error("child"); });
        throw std::logic_error("parent");
    });
    REQUIRE_THROWS_AS(parent.get(), std::logic_error);
    REQUIRE(child_ran);
}

/// @test [task-group][stop] 组内任务继承停止请求，Executor 提交使用独立停止域。
TEST_CASE("TaskGroup: children inherit the group stop domain", "[task-group][stop]") {
    TestEnv env(1);
    auto parent = env.executor.async([](tfl::Runtime& rt) {
        tfl::TaskGroup group(rt);
        auto inherited = group.async([](tfl::Runtime& ctx) { return ctx.stop_requested(); });
        auto independent = rt.executor().async([](tfl::Runtime& ctx) { return ctx.stop_requested(); });
        const bool first = group.request_stop();
        const bool second = group.request_stop();
        group.cowait();
        rt.cowait_until([&] { return independent.done(); });
        return first && !second && inherited.get() && !independent.get() && !rt.stop_requested();
    });
    REQUIRE(parent.get());
}
