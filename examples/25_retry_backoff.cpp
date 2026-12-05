/// @file 25_retry_backoff.cpp
/// @brief 演示 Jump 实现 "错误重试 + 指数退避" 模式。
///
/// 应用场景：调用不稳定的外部服务（HTTP API、消息队列、远端 DB），失败时
/// 不立即重试以免雪崩，而是按指数级时间间隔退避（100ms → 200ms → 400ms ...）。
///
/// 拓扑设计（Jump 自环 + Branch 终态分流）：
///
///     entry ──▶ call ──▶ check ──┬──▶ success ──▶ cleanup (分支 0)
///                ▲                │
///                │    backoff     ├──▶ backoff     (Branch 索引 1)
///                └──── jmp(call) ─┘    │
///                                 └──▶ fail ─────▶ cleanup (分支 2)
///
///     check 是 Branch（决策成功路径还是失败路径）；
///     backoff 是 Jump（睡一段时间后跳回 call 再试一次）。
///
/// 本例在 backoff 节点中休眠，期间占用当前 Worker。call 统计调用次数，
/// check 按结果与次数选择后继。success 和 fail 互斥，分别跳到 cleanup。

#include "../tools/run_program.hpp"
#include "../taskflowlite/taskflowlite.hpp"
#include <iostream>
#include <atomic>
#include <thread>
#include <chrono>
#include <algorithm>
#include <syncstream>

enum class Service { recovers, unavailable };

static bool run_retry(tfl::Executor& executor, Service service) {
    tfl::Flow flow;
    flow.name("Retry_Backoff");

    // 共享上下文
    std::atomic<int>  attempts{0};      // 当前已尝试次数
    std::atomic<bool> succeeded{false}; // 最终是否成功
    const int max_attempts = service == Service::recovers ? 5 : 3;
    int cleanups = 0;
    bool success_path = false, failure_path = false;

    // ─────────────────────────────────────────────────────────
    // 1. entry：初始化
    // ─────────────────────────────────────────────────────────
    auto entry = flow.emplace([&attempts] {
        attempts.store(0);
        std::osyncstream(std::cout) << "[entry] Starting external service call\n";
    }).name("entry");

    // ─────────────────────────────────────────────────────────
    // 2. call：可恢复的服务在第四次调用时成功。
    // ─────────────────────────────────────────────────────────
    auto call = flow.emplace([&attempts, &succeeded, service] {
        const int n = attempts.fetch_add(1) + 1;
        std::osyncstream(std::cout) << "[call]  Attempt " << n << "... ";

        // 模拟前 3 次失败、第 4 次成功
        if (service == Service::unavailable || n < 4) {
            std::osyncstream(std::cout) << "FAILED (connection timeout)\n";
            succeeded.store(false);
        } else {
            std::osyncstream(std::cout) << "SUCCESS (HTTP 200)\n";
            succeeded.store(true);
        }
    }).name("call");

    // ─────────────────────────────────────────────────────────
    // 3. check：Branch 决策成功 / 退避重试 / 放弃
    //
    //   Branch 索引：
    //     0 → success   （call 返回成功）
    //     1 → backoff   （失败但还能重试）
    //     2 → fail      （重试次数耗尽）
    // ─────────────────────────────────────────────────────────
    auto check = flow.emplace([&attempts, &succeeded, max_attempts](tfl::Branch& br) {
        if (succeeded.load()) {
            br.select(0);                   // → success
        } else if (attempts.load() >= max_attempts) {
            std::osyncstream(std::cout) << "[check] Max retries (" << max_attempts
                      << ") reached, giving up\n";
            br.select(2);                   // → fail
        } else {
            br.select(1);                   // → backoff
        }
    }).name("check");

    // ─────────────────────────────────────────────────────────
    // 4. backoff：Jump 节点 —— 睡眠后跳回 call 再试
    //
    //   退避时长：100 * 2^(attempts-1) ms，封顶 3200ms
    //
    //   注意：sleep 卡的是 backoff 这个节点的 worker，不影响其他任务，
    //         因此 worker 数 ≥ 2 时整体仍能并行（其他任务被偷取调度）。
    // ─────────────────────────────────────────────────────────
    auto backoff = flow.emplace([&attempts](tfl::Jump& jmp) {
        const int n = attempts.load();
        const int ms = std::min(100 << (n - 1), 3200);   // 100, 200, 400, 800...
        std::osyncstream(std::cout) << "[backoff] Backing off " << ms << " ms then retrying\n";
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));

        // 跳回 call 节点（按名字定位）
        jmp.select_if([](tfl::TaskView tv) {
            return tv.name() == "call";
        });
    }).name("backoff");

    // ─────────────────────────────────────────────────────────
    // 5. 终态节点
    // ─────────────────────────────────────────────────────────
    auto success = flow.emplace([&](tfl::Jump& jump) {
        success_path = true;
        jump.select(0);
        std::osyncstream(std::cout) << "[success] Service call succeeded (total " << attempts.load()
                  << " attempts)\n";
    }).name("success");

    auto fail = flow.emplace([&](tfl::Jump& jump) {
        failure_path = true;
        jump.select(0);
        std::osyncstream(std::cout) << "[fail]   Permanently failed (retried " << attempts.load()
                  << " times, manual intervention recommended)\n";
    }).name("fail");

    auto cleanup = flow.emplace([&cleanups] {
        ++cleanups;
        std::osyncstream(std::cout) << "[cleanup] Releasing connection resources / writing audit log\n";
    }).name("cleanup");

    // ─────────────────────────────────────────────────────────
    // 6. 连边（顺序至关重要）
    // ─────────────────────────────────────────────────────────
    entry.precede(call);
    call.precede(check);

    // check 是 Branch：必须按顺序绑定 0/1/2 → success/backoff/fail
    check.precede(success, backoff, fail);

    // backoff 是 Jump：跳回 call（自环）
    backoff.precede(call);

    // 终态汇聚
    success.precede(cleanup);
    fail.precede(cleanup);

    executor.async(flow).get();
    const bool recovered = service == Service::recovers;
    return cleanups == 1 && succeeded == recovered && success_path == recovered &&
           failure_path == !recovered && attempts == (recovered ? 4 : max_attempts);
}

static int run_example() {
    std::osyncstream(std::cout) << "=== Example 25: Retry with Exponential Backoff ===\n\n";
    tfl::Executor executor(4);
    std::osyncstream(std::cout) << "--- Service recovers on the fourth attempt ---\n";
    if (!run_retry(executor, Service::recovers)) return 1;
    std::osyncstream(std::cout) << "\n--- Service stays unavailable for all three attempts ---\n";
    return run_retry(executor, Service::unavailable) ? 0 : 1;
}

int main() {
    return tfl_tools::run_program(run_example);
}
