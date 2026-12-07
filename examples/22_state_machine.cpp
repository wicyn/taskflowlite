/// @file 22_state_machine.cpp
/// @brief 演示用 Jump 实现复杂的有限状态机（订单处理流程）。
///
/// 状态机拓扑（自环 / 跨状态跳转 / 终态汇聚）：
///
///        ┌────────────┐
///        │   created  │  ← 入口
///        └─────┬──────┘
///              ▼
///        ┌────────────┐    invalid    ┌────────────┐
///        │  validate  │ ────────────▶ │  rejected  │ → done
///        └─────┬──────┘               └────────────┘
///              │ valid
///              ▼
///        ┌────────────┐    no stock   ┌────────────┐
///        │   reserve  │ ────────────▶ │  backorder │
///        └─────┬──────┘               └─────┬──────┘
///              │ ok                         │ retry
///              │                            ▼
///              │                      [回到 reserve]
///              ▼
///        ┌────────────┐    fail       ┌────────────┐
///        │    pay     │ ────────────▶ │  refund    │ → done
///        └─────┬──────┘               └────────────┘
///              │ ok
///              ▼
///        ┌────────────┐
///        │    ship    │ → done
///        └────────────┘
///
/// 关键点：
///   - 本例每次只激活一条路径；Jump 将选中的后继直接加入调度。
///   - 每个订单从 created 进入，补货成功后离开重试环。
///   - 用 select_if(predicate) 按名字寻找跳转目标，比写死索引更可读。

#include "../tools/run_program.hpp"
#include "../taskflowlite/taskflowlite.hpp"
#include <iostream>
#include <atomic>
#include <thread>
#include <chrono>
#include <syncstream>
// 模拟外部状态：库存 / 支付服务
enum class Outcome { rejected, refunded, shipped };

struct OrderContext {
    std::atomic<int> completions{0};
    std::atomic<int>  stock{0};         // 当前库存（每次 reserve 减 1）
    std::atomic<int>  retry_count{0};   // 缺货重试次数
    std::atomic<bool> validated{false};
    std::atomic<bool> paid{false};
    std::atomic<bool> shipped{false};
    std::atomic<bool> rejected{false};
    std::atomic<bool> refunded{false};
};

static bool run_order(tfl::Executor& executor, Outcome outcome) {
    OrderContext ctx;
    tfl::Flow flow;

    // ─────────────────────────────────────────────────────────
    // 1. 状态节点
    // ─────────────────────────────────────────────────────────
    auto created = flow.emplace([] {
        std::osyncstream(std::cout) << "[State] created  → Order created\n";
    }).name("created");

    auto validate = flow.emplace([&ctx, outcome](tfl::Branch& br) {
        std::osyncstream(std::cout) << "[State] validate → Validating order fields...\n";
        if (outcome != Outcome::rejected) {
            ctx.validated.store(true);
            br.select(0);   // → reserve（索引 0）
        } else {
            br.select(1);   // → rejected（索引 1）
        }
    }).name("validate");

    auto reserve = flow.emplace([&ctx](tfl::Jump& jmp) {
        const int s = ctx.stock.load();
        std::osyncstream(std::cout) << "[State] reserve  → Attempting inventory reserve (current: " << s << ")\n";
        if (s > 0) {
            ctx.stock.fetch_sub(1);
            jmp.select(0);  // → pay
        } else {
            // 跳到 backorder（select_if 按名字找）
            jmp.select_if([](tfl::TaskView tv) {
                return tv.name() == "backorder";
            });
        }
    }).name("reserve");

    auto backorder = flow.emplace([&ctx](tfl::Jump& jmp) {
        const int n = ctx.retry_count.fetch_add(1) + 1;
        std::osyncstream(std::cout) << "[State] backorder → Out of stock, waiting restock (attempt " << n << ")...\n";
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        // 第 2 次重试时模拟补货成功
        if (n >= 2) ctx.stock.store(5);

        // 跳回 reserve 重试
        jmp.select_if([](tfl::TaskView tv) {
            return tv.name() == "reserve";
        });
    }).name("backorder");

    auto pay = flow.emplace([&ctx, outcome](tfl::Branch& br) {
        std::osyncstream(std::cout) << "[State] pay      → Calling payment service...\n";
        if (outcome == Outcome::shipped) {
            ctx.paid.store(true);
            br.select(0);   // → ship
        } else {
            br.select(1);   // → refund
        }
    }).name("pay");

    auto ship = flow.emplace([&ctx](tfl::Jump& jump) {
        std::osyncstream(std::cout) << "[State] ship     → Shipping / logistics dispatch\n";
        ctx.shipped.store(true);
        jump.select(0);  // → done
    }).name("ship");

    auto rejected = flow.emplace([&ctx](tfl::Jump& jump) {
        std::osyncstream(std::cout) << "[State] rejected → Order rejected\n";
        ctx.rejected.store(true);
        jump.select(0);  // → done
    }).name("rejected");

    auto refund = flow.emplace([&ctx](tfl::Jump& jump) {
        std::osyncstream(std::cout) << "[State] refund   → Payment failed, initiating refund\n";
        ctx.refunded.store(true);
        jump.select(0);  // → done
    }).name("refund");

    auto done = flow.emplace([&ctx] {
        ++ctx.completions;
        std::osyncstream(std::cout) << "[State] done     → Process complete (validated="
                  << ctx.validated.load() << ", paid=" << ctx.paid.load()
                  << ", shipped=" << ctx.shipped.load()
                  << ", rejected=" << ctx.rejected.load()
                  << ", refunded=" << ctx.refunded.load()
                  << ", retry=" << ctx.retry_count.load() << ")\n";
    }).name("done");

    // ─────────────────────────────────────────────────────────
    // 2. 拓扑连接（顺序很重要：Branch / Jump 用索引/名字定位后继）
    // ─────────────────────────────────────────────────────────
    created.precede(validate);

    // validate 是 Branch：索引 0 = reserve, 索引 1 = rejected
    validate.precede(reserve, rejected);

    // reserve 是 Jump：有库存时选择 pay，否则选择 backorder
    reserve.precede(pay, backorder);

    // backorder 是 Jump：跳转边走 reserve（形成 reserve ⇄ backorder 循环）
    backorder.precede(reserve);

    // pay 是 Branch：索引 0 = ship, 索引 1 = refund
    pay.precede(ship, refund);

    // 互斥的终态各自跳到 done；每个订单只激活一次。
    ship.precede(done);
    rejected.precede(done);
    refund.precede(done);

    executor.async(flow).get();
    const bool validated = outcome != Outcome::rejected;
    const bool shipped = outcome == Outcome::shipped;
    return ctx.completions == 1 && ctx.validated == validated && ctx.rejected == !validated &&
           ctx.shipped == shipped && ctx.paid == shipped && ctx.refunded == (outcome == Outcome::refunded) &&
           ctx.retry_count == (validated ? 2 : 0) && ctx.stock == (validated ? 4 : 0);
}

static int run_example() {
    std::osyncstream(std::cout) << "=== Example 22: Order Processing State Machine ===\n\n";
    tfl::Executor executor(4);
    for (const auto outcome : {Outcome::rejected, Outcome::refunded, Outcome::shipped}) {
        if (!run_order(executor, outcome)) return 1;
    }
    return 0;
}

int main() {
    return tfl_tools::run_program(run_example);
}
