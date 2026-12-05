/// @file test_observer.cpp
/// @brief TaskObserver 测试 — 任务执行前后的钩子注入。
///
/// 覆盖的接口：
///   - TaskObserver::on_before(WorkerView)        任务执行前回调
///   - TaskObserver::on_after(WorkerView)         任务执行后回调
///   - Task::register_observer<T>(args...)        注册（返回 shared_ptr）
///   - Task::unregister_observer(ptr)             取消注册
///   - AsyncTask<> 同样支持注册
///
/// 关键不变量：
///   1. on_before 在每次任务调用前同步执行；
///   2. on_after 在每次任务调用后同步执行；
///   3. 多个 worker 可能并发调用同一 observer 实例 — 实现必须线程安全；
///   4. 回调在 worker 线程上运行；不要在其中执行重负载工作。

#include "test_common.hpp"

using tfl_test::TestEnv;

namespace {

/// @brief 简单计数 observer：on_before / on_after 各原子递增。
struct CountingObserver : tfl::TaskObserver {
    std::atomic<int> before{0};
    std::atomic<int> after{0};

    void on_before(tfl::WorkerView) noexcept override { before.fetch_add(1); }
    void on_after(tfl::WorkerView) noexcept override { after.fetch_add(1); }
};

}  // namespace

namespace {
struct DiagnosticObserver final : tfl::TaskObserver {
    bool fail_before;
    std::exception_ptr error;
    explicit DiagnosticObserver(bool before) : fail_before(before) {}

    void record(bool before) noexcept {
        if (before == fail_before) {
            try { throw std::runtime_error(before ? "observer before" : "observer after"); }
            catch (...) { error = std::current_exception(); }
        }
    }
    void on_before(tfl::WorkerView) noexcept override { record(true); }
    void on_after(tfl::WorkerView) noexcept override { record(false); }
};
}

TEST_CASE("Observer: diagnostic errors stay local and callable errors reach the result", "[observer][exception]") {
    TestEnv env(2);
    const bool before = GENERATE(false, true);
    const bool deferred = GENERATE(false, true);
    const bool fail_task = GENERATE(false, true);
    int calls = 0;
    auto body = [&] {
        ++calls;
        if (fail_task) throw std::runtime_error("task error");
    };
    auto verify = [&](auto& task, auto run) {
        auto diagnostic = task.template register_observer<DiagnosticObserver>(before);
        auto counting = task.template register_observer<CountingObserver>();
        if (fail_task) { REQUIRE_THROWS_WITH(run(), "task error"); }
        else { REQUIRE_NOTHROW(run()); }
        REQUIRE(diagnostic->error);
        REQUIRE_THROWS_WITH(std::rethrow_exception(diagnostic->error),
                            before ? "observer before" : "observer after");
        REQUIRE(calls == 1);
        REQUIRE(counting->before == 1);
        REQUIRE(counting->after == 1);
    };
    if (deferred) {
        auto task = env.executor.defer_async(body);
        verify(task, [&] { task.start().get(); });
    } else {
        tfl::Flow flow;
        auto task = flow.emplace(body);
        int successors = 0;
        task.precede(flow.emplace([&] { ++successors; }));
        verify(task, [&] { env.executor.corun(flow); });
        REQUIRE(successors == (fail_task ? 0 : 1));
    }
    REQUIRE(env.executor.async([] { return 42; }).get() == 42);
}

// ============================================================================
// SECTION 1: 基础回调 — 每次任务执行对应一对 before/after
// ============================================================================

/// @section single-execution-before-after-once
/// @test [observer][basic] 任务运行一次，before 和 after 各调用一次。
TEST_CASE("Observer: single execution before/after each called once", "[observer][basic]") {
    TestEnv env;
    tfl::Flow flow;

    auto t = flow.emplace([] {});
    auto obs = t.register_observer<CountingObserver>();

    env.executor.async(flow).wait();

    REQUIRE(obs->before.load() == 1);
    REQUIRE(obs->after.load() == 1);
}

/// @section n-executions-before-after-n-times
/// @test [observer][repeat] async(flow, N) 运行 N 次，回调各调用 N 次。
TEST_CASE("Observer: N executions before/after each called N times", "[observer][repeat]") {
    TestEnv env;
    tfl::Flow flow;
    constexpr int N = 5;

    auto t = flow.emplace([] {});
    auto obs = t.register_observer<CountingObserver>();

    env.executor.async(flow, static_cast<std::uint64_t>(N)).wait();
    env.executor.wait_for_all();

    REQUIRE(obs->before.load() == N);
    REQUIRE(obs->after.load() == N);
}

// ============================================================================
// SECTION 2: 同一任务上注册多个 observer
// ============================================================================

/// @section multiple-observers-coexist
/// @test [observer][multi] 同一任务上的两个 observer 均被调用。
TEST_CASE("Observer: multiple observers coexist", "[observer][multi]") {
    TestEnv env;
    tfl::Flow flow;

    auto t = flow.emplace([] {});
    auto obs_a = t.register_observer<CountingObserver>();
    auto obs_b = t.register_observer<CountingObserver>();

    env.executor.async(flow).wait();

    REQUIRE(obs_a->before.load() == 1);
    REQUIRE(obs_a->after.load() == 1);
    REQUIRE(obs_b->before.load() == 1);
    REQUIRE(obs_b->after.load() == 1);
}

// ============================================================================
// SECTION 3: 取消注册
// ============================================================================

/// @section unregister-stops-callbacks
/// @test [observer][unregister] 取消注册后不再被调用。
TEST_CASE("Observer: no longer called after unregister", "[observer][unregister]") {
    TestEnv env;

    /// @section rerun-after-unregister
    SECTION("Run again after unregister: obs1 not counted, obs2 continues") {
        tfl::Flow flow;
        auto t = flow.emplace([] {});
        auto obs1 = t.register_observer<CountingObserver>();
        auto obs2 = t.register_observer<CountingObserver>();

        // 运行一次
        env.executor.async(flow).wait();
        REQUIRE(obs1->before.load() == 1);
        REQUIRE(obs2->before.load() == 1);

        // 取消注册 obs1
        t.unregister_observer(obs1);

        // 再次运行 — obs1 不应再被调用
        env.executor.async(flow).wait();
        env.executor.wait_for_all();
        REQUIRE(obs1->before.load() == 1);  // 未变
        REQUIRE(obs2->before.load() == 2);  // +1
    }
}

// ============================================================================
// SECTION 4: 在 AsyncTask<> 上注册 observer
// ============================================================================

/// @section async-task-registration
/// @test [observer][async] AsyncTask<> 可在 start 前注册 observer。
TEST_CASE("Observer: AsyncTask<> registration", "[observer][async]") {
    TestEnv env;

    auto t = env.executor.defer_async([] {});
    auto obs = t.register_observer<CountingObserver>();
    t.start(); t.wait();

    REQUIRE(obs->before.load() == 1);
    REQUIRE(obs->after.load() == 1);
}

// ============================================================================
// 第 5 节: Observer + Subflow 交互
// ============================================================================

/// @test [observer][subflow] Subflow 内任务触发 observer
TEST_CASE("Observer: observer on Subflow tasks fires correctly", "[observer][subflow]") {
    TestEnv env;

    tfl::Flow inner;
    auto inner_task = inner.emplace([] {});
    auto obs = inner_task.register_observer<CountingObserver>();

    tfl::Flow outer;
    outer.emplace(std::move(inner));

    env.executor.async(outer).wait();

    // Subflow 默认执行一次
    REQUIRE(obs->before.load() == 1);
    REQUIRE(obs->after.load() == 1);
}

/// @test [observer][subflow][repeat] Subflow repeat 触发 observer N 次
TEST_CASE("Observer: Subflow repeat triggers observer N times", "[observer][subflow][repeat]") {
    TestEnv env;
    constexpr int kRepeats = 5;

    tfl::Flow inner;
    auto inner_task = inner.emplace([] {});
    auto obs = inner_task.register_observer<CountingObserver>();

    tfl::Flow outer;
    outer.emplace(std::move(inner), static_cast<std::uint64_t>(kRepeats));

    env.executor.async(outer).wait();

    REQUIRE(obs->before.load() == kRepeats);
    REQUIRE(obs->after.load() == kRepeats);
}

// ============================================================================
// 第 6 节: 并发 observer / 生命周期
// ============================================================================

/// @test [observer][concurrent] 100 个任务各自 observer 并发回调
TEST_CASE("Observer: concurrent tasks each with own observer", "[observer][concurrent]") {
    TestEnv env(8);
    tfl::Flow flow;
    constexpr int N = 100;

    std::vector<std::shared_ptr<CountingObserver>> observers;
    observers.reserve(N);

    for (int i = 0; i < N; ++i) {
        auto t = flow.emplace([] {
            for (volatile int k = 0; k < 10; ++k) {}
        });
        observers.push_back(t.register_observer<CountingObserver>());
    }

    env.executor.async(flow).wait();

    int total_before = 0, total_after = 0;
    for (auto& obs : observers) {
        total_before += obs->before.load();
        total_after  += obs->after.load();
    }
    REQUIRE(total_before == N);
    REQUIRE(total_after == N);
}

/// @test [observer][lifecycle] observer 通过 shared_ptr 存活长于 Flow
TEST_CASE("Observer: observer outlives Flow via shared_ptr", "[observer][lifecycle]") {
    std::shared_ptr<CountingObserver> obs;

    {
        TestEnv env;
        tfl::Flow flow;
        auto t = flow.emplace([] {});
        obs = t.register_observer<CountingObserver>();
        env.executor.async(flow).wait();
    }

    // Flow 和 Executor 已析构，observer 仍有效
    REQUIRE(obs->before.load() == 1);
    REQUIRE(obs->after.load() == 1);
}

/// @test [observer][custom] 自定义 observer 携带状态
TEST_CASE("Observer: custom observer with state", "[observer][custom]") {
    TestEnv env;
    tfl::Flow flow;

    struct StatefulObserver : tfl::TaskObserver {
        std::atomic<int> sum{0};

        void on_before(tfl::WorkerView) noexcept override {
            sum.fetch_add(10, std::memory_order_relaxed);
        }
        void on_after(tfl::WorkerView) noexcept override {
            sum.fetch_add(1, std::memory_order_relaxed);
        }
    };

    auto t = flow.emplace([] {});
    auto obs = t.register_observer<StatefulObserver>();

    env.executor.async(flow).wait();

    // 每次执行: before +10, after +1 = 11
    REQUIRE(obs->sum.load() == 11);
}
