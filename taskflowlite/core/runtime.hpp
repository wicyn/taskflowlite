/// @file runtime.hpp
/// @brief Runtime —— 任务执行期间的动态派生、子图调度与协作式等待上下文。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @date 2026-03-02
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once
#include <array>
#include <atomic>
#include <cassert>
#include <concepts>
#include <cstdint>
#include <limits>
#include <memory>
#include <type_traits>
#include <utility>

#include "context.hpp"
#include "async_future.hpp"
#include "traits.hpp"
#include "work_factory_fwd.hpp"

namespace tfl {

/// @brief 为正在执行的 Work 提供动态派生任务、子图调度和协作式等待能力.
///
/// Runtime 由框架在 runtime callable 执行期间临时构造，并借用当前 `Work`、
/// `Worker` 与 `Executor`。通过 Runtime 派生的任务都会计入当前 Work 的
/// `join_counter`，从而保证父任务不会在其派生任务完成前结束.
///
/// async() 和 silent_async() 创建的任务各自拥有一个 Topology。模板参数
/// InheritStop 默认为 true，设为 false 时，子任务只观察自身的停止请求。
///
/// `cowait()`、`cowait_until()` 和 `corun()` 采用协作式等待：当前 Worker 在等待
/// 条件满足期间继续执行其他就绪任务，而不是阻塞工作线程.
///
/// @warning Runtime 仅在当前 runtime callable 调用期间有效，不得保存、跨线程
///          传递，也不得在 callable 返回后继续访问.

class Runtime final : public Context {
    friend class ScopedExceptionAnchor;
    template <typename> friend class AsyncTask;
    TFL_WORK_SUBCLASS_FRIENDS;

    using Base = Context;

public:
    /// @brief 派生一个即发即弃的子图任务，并执行子图一次.
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型.
    /// @tparam C 完成回调类型，默认 noop_callback.
    /// @param gh 要捕获或借用并执行的子图.
    /// @param cb 子图全部完成后调用的无参回调.
    /// @note 新任务始终计入当前 Work 的 join_counter，默认继承当前 Work 的停止请求.
    template <bool InheritStop = true, mutable_graph_holder Gh, callback C = noop_callback>
        requires capturable<C>
    void silent_async(Gh&& gh, C&& cb = C{});

    /// @brief 派生一个即发即弃的子图任务，并循环执行子图指定次数.
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型.
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam C 完成回调类型，默认 noop_callback.
    /// @param gh 要捕获或借用并执行的子图.
    /// @param num 请求执行的循环次数.
    /// @param cb 全部循环结束后调用的无参回调.
    /// @note 新任务始终计入当前 Work 的 join_counter，默认继承当前 Work 的停止请求.
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <bool InheritStop = true, mutable_graph_holder Gh, std::integral I, callback C = noop_callback>
        requires capturable<C>
    void silent_async(Gh&& gh, I num, C&& cb = C{});

    /// @brief 派生一个即发即弃的子图任务，并由谓词控制子图循环.
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型.
    /// @tparam P 满足 module_predicate 的子图终止谓词类型.
    /// @tparam C 完成回调类型，默认 noop_callback.
    /// @param gh 要捕获或借用并执行的子图.
    /// @param pred 每轮执行前调用的终止谓词；返回 true 时结束循环.
    /// @param cb 循环结束后调用的无参回调.
    /// @note 新任务始终计入当前 Work 的 join_counter，默认继承当前 Work 的停止请求.
    template <bool InheritStop = true, mutable_graph_holder Gh, module_predicate P, callback C = noop_callback>
        requires capturable<P, C>
    void silent_async(Gh&& gh, P&& pred, C&& cb = C{});

    /// @brief 派生一个即发即弃的普通 callable 子任务.
    /// @tparam T 满足 basic_invocable concept 的 callable 类型.
    /// @param task 要捕获并执行的 callable.
    /// @note 本函数立即返回，不提供结果访问句柄；任务仍计入当前 Work 的 join_counter.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    template <bool InheritStop = true, typename T>
        requires (basic_invocable<T> && capturable<T>)
    void silent_async(T&& task);

    /// @brief 派生一个即发即弃、执行时接收 `Runtime&` 的子任务.
    /// @tparam T 满足 runtime_invocable concept 的 callable 类型.
    /// @param task 要捕获并执行的 callable.
    /// @note 子任务可通过框架注入的 Runtime 继续派生任务或进行协作式等待.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    template <bool InheritStop = true, typename T>
        requires (runtime_invocable<T> && capturable<T>)
    void silent_async(T&& task);

    /// @brief 派生一个即发即弃、执行时接收 `SubFlow&` 的子任务.
    /// @tparam T 满足 subflow_invocable concept 的 callable 类型.
    /// @param task 要捕获并执行的 callable；框架在调用时注入栈绑定 `SubFlow&`.
    /// @note 本函数立即返回且不提供结果句柄.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    /// @warning callable 不得保存或使框架注入的 `SubFlow&` 逸出本次调用.
    template <bool InheritStop = true, typename T>
        requires (subflow_invocable<T> && capturable<T>)
    void silent_async(T&& task);

    /// @brief 派生一个即发即弃、执行时接收 `Coro&` 的 Coroutine 子任务.
    /// @tparam T 满足 coro_invocable concept 的 callable 类型.
    /// @param task 要捕获并执行的 Coroutine callable.
    /// @note Coroutine 挂起时不会阻塞当前 Worker，完成后归还当前 Work 的 join slot.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    template <bool InheritStop = true, typename T>
        requires (coro_invocable<T> && capturable<T>)
    void silent_async(T&& task);

    /// @brief 派生一个带结果通道的子图任务，并执行子图一次.
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型.
    /// @tparam Deps 前驱异步任务类型包.
    /// @param gh 要捕获或借用并执行的子图.
    /// @param deps 可选前驱任务；只有所有未完成依赖解除后当前任务才进入调度队列.
    /// @return 共享该任务完成状态和结果槽的 `AsyncFuture<void>`.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    template <bool InheritStop = true, mutable_graph_holder Gh, async_future... Deps>
    [[nodiscard]] auto async(Gh&& gh, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 派生一个带结果通道的子图任务，并执行子图一次，在完成后调用回调.
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型.
    /// @tparam C 完成回调类型.
    /// @tparam Deps 前驱异步任务类型包.
    /// @param gh 要捕获或借用并执行的子图.
    /// @param cb 子图全部完成后调用的无参回调.
    /// @param deps 可选前驱任务；只有所有未完成依赖解除后当前任务才进入调度队列.
    /// @return 共享该任务完成状态和结果槽的 `AsyncFuture<void>`.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    template <bool InheritStop = true, mutable_graph_holder Gh, callback C, async_future... Deps>
        requires capturable<C>
    [[nodiscard]] auto async(Gh&& gh, C&& cb, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 派生一个带结果通道的子图任务，并循环执行子图指定次数.
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型.
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam Deps 前驱异步任务类型包.
    /// @param gh 要捕获或借用并执行的子图.
    /// @param num 请求执行的循环次数.
    /// @param deps 可选前驱任务；只有所有未完成依赖解除后当前任务才进入调度队列.
    /// @return 共享该任务完成状态和结果槽的 `AsyncFuture<void>`.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <bool InheritStop = true, mutable_graph_holder Gh, std::integral I, async_future... Deps>
    [[nodiscard]] auto async(Gh&& gh, I num, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 派生一个带结果通道的子图任务，循环执行指定次数并在完成后调用回调.
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型.
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam C 完成回调类型.
    /// @tparam Deps 前驱异步任务类型包.
    /// @param gh 要捕获或借用并执行的子图.
    /// @param num 请求执行的循环次数.
    /// @param cb 全部循环结束后调用的无参回调.
    /// @param deps 可选前驱任务；只有所有未完成依赖解除后当前任务才进入调度队列.
    /// @return 共享该任务完成状态和结果槽的 `AsyncFuture<void>`.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <bool InheritStop = true, mutable_graph_holder Gh, std::integral I, callback C, async_future... Deps>
        requires capturable<C>
    [[nodiscard]] auto async(Gh&& gh, I num, C&& cb, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 派生一个带结果通道的子图任务，并由谓词控制子图循环.
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型.
    /// @tparam P 满足 module_predicate 的子图终止谓词类型.
    /// @tparam Deps 前驱异步任务类型包.
    /// @param gh 要捕获或借用并执行的子图.
    /// @param pred 每轮执行前调用的终止谓词；返回 true 时结束循环.
    /// @param deps 可选前驱任务；只有所有未完成依赖解除后当前任务才进入调度队列.
    /// @return 共享该任务完成状态和结果槽的 `AsyncFuture<void>`.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    template <bool InheritStop = true, mutable_graph_holder Gh, module_predicate P, async_future... Deps>
        requires capturable<P>
    [[nodiscard]] auto async(Gh&& gh, P&& pred, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 派生一个带结果通道的子图任务，由谓词控制循环并在完成后调用回调.
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型.
    /// @tparam P 满足 module_predicate 的子图终止谓词类型.
    /// @tparam C 完成回调类型.
    /// @tparam Deps 前驱异步任务类型包.
    /// @param gh 要捕获或借用并执行的子图.
    /// @param pred 每轮执行前调用的终止谓词；返回 true 时结束循环.
    /// @param cb 循环结束后调用的无参回调.
    /// @param deps 可选前驱任务；只有所有未完成依赖解除后当前任务才进入调度队列.
    /// @return 共享该任务完成状态和结果槽的 `AsyncFuture<void>`.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    template <bool InheritStop = true, mutable_graph_holder Gh, module_predicate P, callback C, async_future... Deps>
        requires capturable<P, C>
    [[nodiscard]] auto async(Gh&& gh, P&& pred, C&& cb, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 派生一个普通 callable 子任务，并返回可共享访问结果的 AsyncFuture.
    /// @tparam T 满足 basic_invocable concept 的 callable 类型.
    /// @tparam Deps 前驱异步任务类型包.
    /// @param task 要捕获并执行的 callable.
    /// @param deps 可选前驱任务；只有所有未完成依赖解除后当前任务才进入调度队列.
    /// @return `AsyncFuture<R>`，其中 `R = basic_return_t<T>`.
    /// @note 新任务计入当前 Work 的 join_counter，返回 Future 额外持有任务强引用.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    template <bool InheritStop = true, typename T, async_future... Deps>
        requires (basic_invocable<T> && capturable<T>)
    [[nodiscard]] auto async(T&& task, Deps&&... deps) -> AsyncFuture<basic_return_t<T>>;

    /// @brief 派生一个执行时接收 `Runtime&` 的子任务，并返回结果 AsyncFuture.
    /// @tparam T 满足 runtime_invocable concept 的 callable 类型.
    /// @tparam Deps 前驱异步任务类型包.
    /// @param task 要捕获并执行的 callable.
    /// @param deps 可选前驱任务；只有所有未完成依赖解除后当前任务才进入调度队列.
    /// @return `AsyncFuture<R>`，其中 `R = runtime_return_t<T>`.
    /// @note 子任务可通过框架注入的 Runtime 继续进行动态调度.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    template <bool InheritStop = true, typename T, async_future... Deps>
        requires (runtime_invocable<T> && capturable<T>)
    [[nodiscard]] auto async(T&& task, Deps&&... deps) -> AsyncFuture<runtime_return_t<T>>;

    /// @brief 派生一个执行时接收 `SubFlow&` 的子任务，并返回结果 AsyncFuture.
    /// @tparam T 满足 subflow_invocable concept 的 callable 类型.
    /// @tparam Deps 前驱异步任务类型包.
    /// @param task 要捕获并执行的 callable；框架在调用时注入栈绑定 `SubFlow&`.
    /// @param deps 可选前驱任务；只有所有未完成依赖解除后当前任务才进入调度队列.
    /// @return `AsyncFuture<R>`，其中 `R = subflow_return_t<T>`.
    /// @note 新任务建立独立 Topology，默认继承当前 Work 的停止请求.
    /// @warning callable 不得保存或使框架注入的 `SubFlow&` 逸出本次调用.
    template <bool InheritStop = true, typename T, async_future... Deps>
        requires (subflow_invocable<T> && capturable<T>)
    [[nodiscard]] auto async(T&& task, Deps&&... deps) -> AsyncFuture<subflow_return_t<T>>;

    /// @brief 派生 Coroutine 子任务，并返回可共享访问结果的 AsyncFuture.
    /// @tparam T 满足 coro_invocable concept 的 callable 类型.
    /// @tparam Deps 前驱异步任务类型包.
    /// @param task 要捕获并执行的 Coroutine callable.
    /// @param deps 可选前驱任务；只有全部前置依赖完成后才调度执行.
    /// @return `AsyncFuture<R>`，其中 `R = coro_result_t<T>`.
    /// @note 新任务计入当前 Work 的 join_counter，默认继承当前 Work 的停止请求.
    template <bool InheritStop = true, typename T, async_future... Deps>
        requires (coro_invocable<T> && capturable<T>)
    [[nodiscard]] auto async(T&& task, Deps&&... deps) -> AsyncFuture<coro_result_t<T>>;

    // ============================================================================
    // 执行 / 协作式等待
    // ============================================================================

    /// @brief 将一个或多个子图挂接到当前 Work，并调度其物理零入度源节点后立即返回。
    ///
    /// 各图共享当前 Work 的 join_counter，按参数顺序提交，但可以并发执行。
    /// 每个 source 占用一个 join slot，后续通过父节点 tear-down 归还。
    ///
    /// @tparam Ghs 满足 mutable_graph_holder concept 的子图持有者类型包。
    /// @param ghs 互不重叠的可变左值图；图及借用数据须存活到该批子图完成。
    /// @pre Graph 及节点必须保持有效，且执行期间不得修改图结构或重复并发提交同一底层 Graph。
    /// @note 空图及无物理零入度源节点的图不进行调度；至少传入一个子图。
    /// @note 本函数不等待子图完成；可通过 cowait() 等待当前 Work 的全部派生任务。
    ///       若只需等待指定子图，请使用 corun()。
    template <mutable_graph_holder... Ghs>
        requires (sizeof...(Ghs) > 0)
    void run(Ghs&... ghs) noexcept;

    // ============================================================================
    // 独立子图协作执行
    // ============================================================================

    /// @brief 在同一独立锚点下执行一个或多个子图，并协作式等待全部完成。
    ///
    /// 各图共享一个栈上的 AnchorWork，其 join_counter 和异常归档与当前 Runtime
    /// 已派生的其他任务隔离；所有子图提交后只进行一次协作式等待。
    /// 等待期间当前 Worker 继续执行其他就绪任务。
    ///
    /// @tparam InheritStop 是否继承当前 Work 的停止请求，默认为 true。
    /// @tparam Ghs 满足 mutable_graph_holder concept 的子图持有者类型包。
    /// @param ghs 待执行的子图，接受非 const 左值或右值，必须存活到本函数返回。
    /// @note 至少传入一个子图。
    /// @pre 执行期间不得修改图结构或重复并发提交同一底层 Graph。
    /// @note 空图及无源节点的图不进行调度；若没有任务发布，则无需实际等待。
    /// @throws 所有已发布任务完成后，重新抛出锚点归档的异常（若有）。
    template <bool InheritStop = true, mutable_graph_holder... Ghs>
        requires (sizeof...(Ghs) > 0)
    void corun(Ghs&&... ghs);

    // ============================================================================
    // 派生任务等待
    // ============================================================================

    /// @brief 协作式等待当前 Runtime 所属 Work 的全部已挂接子任务完成.
    ///
    /// Runtime callable 自身占用一个 join_counter 基准 slot，因此等待条件为
    /// `join_counter == 1`。等待期间当前 Worker 会继续运行其他就绪任务.
    ///
    /// 本函数不会自动建立显式异常锚点；等待结束后仅调用当前 Work 的异常重抛
    /// 逻辑。若希望当前 Runtime 截获并归档子任务异常，应在派生任务之前创建
    /// `ScopedExceptionAnchor`，并保证守卫至少存活到 `cowait()` 返回.
    ///
    /// @code
    /// ScopedExceptionAnchor guard{runtime};
    ///
    /// runtime.run(...);
    /// runtime.cowait();
    /// @endcode
    ///
    /// @note 可以重复调用；每次都会等待调用时仍挂接在当前 Work 上的子任务.
    /// @note 没有显式异常锚点时，异常按框架默认父链继续向外传播.
    /// @throws 重新抛出当前 Work 已归档的异常.
    void cowait();

    /// @brief 协作式等待，直到 @p pred() 返回 true.
    /// @tparam Pred 满足 predicate concept 的等待谓词类型.
    /// @param pred 结束条件；每次检测返回 true 时结束等待.
    /// @note 本函数不是线程阻塞等待；当前 Worker 会继续执行或窃取其他就绪任务.
    /// @warning pred 在等待期间可能被多次调用，不应依赖单次调用副作用.
    template <predicate Pred>
    void cowait_until(Pred&& pred) noexcept(std::is_nothrow_invocable_v<Pred&>);

private:
    /// @brief 由框架构造并绑定当前 Work、Worker 与 Executor 的临时 Runtime.
    /// @param work 当前正在执行的 Work.
    /// @param worker 实际执行 work 的 Worker.
    /// @param executor 当前调度 work 的 Executor.
    /// @pre 三个对象的生命周期均覆盖本次 Runtime 使用期间.
    explicit Runtime(Work& work, Worker& worker, Executor& executor) noexcept
        : Base{work, worker, executor} {}

    /// @brief 提交 SilentAsync 子任务，并维护当前 Work 的在飞任务计数.
    ///
    /// 调度前先占用当前 Work 的一个 join_counter slot；如果任务尚未成功发布
    /// 到调度器就发生异常，则撤销该 slot 并销毁尚未执行的 Work.
    ///
    /// @param work 已完成构造、尚未发布的 SilentAsync Work.
    /// @pre work 非空且尚未被任何调度队列持有.
    void _launch_silent_async(Work* work) noexcept;

    /// @brief 提交 Async 子任务，并建立 Future 引用和执行生命周期引用.
    ///
    /// Future 持有一份外部强引用，调度执行再额外持有一份执行强引用.
    /// 登记失败时撤销部分建边、预占的 parent slot 和执行引用，
    /// 最后由 Future 释放尚未向调用方返回的 Work。 @param deps 提交前须已启动的前驱；空句柄跳过。
    ///
    /// @tparam R 子任务结果类型.
    /// @param work 已完成构造、尚未发布的 Async Work.
    /// @param result 与 work 绑定的结果槽.
    /// @return 关联该任务的 AsyncFuture.
    /// @pre work 与 result 均非空，且 work 尚未被任何调度队列持有.
    template <typename R, async_future... Deps>
    [[nodiscard]] AsyncFuture<R> _launch_async(Work* work, ResultSlot<R>* result, const Deps&... deps) noexcept(sizeof...(Deps) == 0);
};

// ============================================================================
// Runtime：内部提交
// ============================================================================

inline void Runtime::_launch_silent_async(Work* work) noexcept {
    TFL_ASSERT(work);

    Base::work().m_join_counter.fetch_add(1, std::memory_order_relaxed);
    executor()._schedule(worker(), work);
}

template <typename R, async_future... Deps>
inline AsyncFuture<R> Runtime::_launch_async(Work* work, ResultSlot<R>* result, const Deps&... deps) noexcept(sizeof...(Deps) == 0) {
    static_assert(sizeof...(Deps) < std::numeric_limits<std::uint32_t>::max());

    TFL_ASSERT(work);
    TFL_ASSERT(result);
    TFL_ASSERT(work->m_edges.empty() && work->m_num_successors == 0);

    constexpr std::size_t num_dependencies = sizeof...(Deps);
    AsyncFuture<R> future{work, result};
    std::array<Work*, num_dependencies> predecessors{deps.m_work...};
    std::size_t num_predecessors = 0;

    if constexpr (num_dependencies != 0) {
        // 先校验全部非空依赖，未启动的依赖不允许提交。
        for (Work* predecessor : predecessors) {
            if (predecessor) {
                const auto current = predecessor->m_topology->m_control.load(std::memory_order_acquire);

                if (Topology::Control::status(current) == Topology::Control::Status::Idle) [[unlikely]] {
                    TFL_THROW(Exception{"Runtime::async: dependency has not been started."});
                }

                predecessors[num_predecessors++] = predecessor;
            }
        }
    }

    auto& control = work->m_topology->m_control;
    const auto current = control.load(std::memory_order_relaxed);

    TFL_ASSERT(Topology::Control::status(current) == Topology::Control::Status::Idle);
    TFL_ASSERT(!Topology::Control::locked(current));

    // 执行生命周期额外持有一份强引用，由 Async tear-down 释放。
    control.store(Topology::Control::set_status(current, Topology::Control::Status::Running), std::memory_order_relaxed);
    work->m_topology->_increment_ref();

    // 将当前异步任务计入 Runtime 的派生任务数量。
    Base::work().m_join_counter.fetch_add(1, std::memory_order_relaxed);

    if constexpr (num_dependencies != 0) {
        work->m_join_counter.store(static_cast<std::uint32_t>(num_predecessors + 1), std::memory_order_relaxed);
        TFL_TRY {
            work->_register_async_dependencies(predecessors.data(), predecessors.data() + num_predecessors);
        } TFL_CATCH_ALL {
            // 部分依赖已撤销，归还当前 Runtime 的子任务计数和执行引用。
            control.fetch_and(~Topology::Control::STATE_MASK, std::memory_order_relaxed);
            Base::work().m_join_counter.fetch_sub(1, std::memory_order_acq_rel);
            [[maybe_unused]] const bool last = work->m_topology->_decrement_ref();
            TFL_ASSERT(!last); // 当前 Future 仍持有一份引用。
            TFL_RETHROW();
        }

        if (work->m_join_counter.fetch_sub(1, std::memory_order_acq_rel) != 1) {
            return future;
        }
    }

    executor()._schedule(worker(), work);
    return future;
}

// ============================================================================
// Runtime：fire-and-forget 子任务
// ============================================================================

template <bool InheritStop, mutable_graph_holder Gh, callback C>
    requires capturable<C>
inline void Runtime::silent_async(Gh&& gh, C&& cb) {
    silent_async<InheritStop>(std::forward<Gh>(gh), 1ULL, std::forward<C>(cb));
}

template <bool InheritStop, mutable_graph_holder Gh, std::integral I, callback C>
    requires capturable<C>
inline void Runtime::silent_async(Gh&& gh, I num, C&& cb) {
    silent_async<InheritStop>(std::forward<Gh>(gh), [count = static_cast<std::uint64_t>(num)](std::uint64_t iteration) noexcept {
        return iteration >= count;
    }, std::forward<C>(cb));
}

template <bool InheritStop, mutable_graph_holder Gh, module_predicate P, callback C>
    requires capturable<P, C>
inline void Runtime::silent_async(Gh&& gh, P&& pred, C&& cb) {
    Work* work = make_silent_async_module(
        std::addressof(Base::work()), executor(), InheritStop ? Base::work().m_topology : nullptr,
        std::forward<Gh>(gh), std::forward<P>(pred), std::forward<C>(cb));
    _launch_silent_async(work);
}

template <bool InheritStop, typename T>
    requires (basic_invocable<T> && capturable<T>)
inline void Runtime::silent_async(T&& task) {
    Work* work = make_silent_async_basic(
        std::addressof(Base::work()), executor(), InheritStop ? Base::work().m_topology : nullptr,
        std::forward<T>(task));
    _launch_silent_async(work);
}

template <bool InheritStop, typename T>
    requires (runtime_invocable<T> && capturable<T>)
inline void Runtime::silent_async(T&& task) {
    Work* work = make_silent_async_runtime(
        std::addressof(Base::work()), executor(), InheritStop ? Base::work().m_topology : nullptr,
        std::forward<T>(task));
    _launch_silent_async(work);
}

template <bool InheritStop, typename T>
    requires (subflow_invocable<T> && capturable<T>)
inline void Runtime::silent_async(T&& task) {
    Work* work = make_silent_async_subflow(
        std::addressof(Base::work()), executor(), InheritStop ? Base::work().m_topology : nullptr,
        std::forward<T>(task));
    _launch_silent_async(work);
}

template <bool InheritStop, typename T>
    requires (coro_invocable<T> && capturable<T>)
inline void Runtime::silent_async(T&& task) {
    Work* work = make_silent_async_coro(
        std::addressof(Base::work()), executor(), InheritStop ? Base::work().m_topology : nullptr,
        std::forward<T>(task));
    _launch_silent_async(work);
}

// ============================================================================
// Runtime：带结果通道的子任务
// ============================================================================

template <bool InheritStop, mutable_graph_holder Gh, async_future... Deps>
inline auto Runtime::async(Gh&& gh, Deps&&... deps) -> AsyncFuture<void> {
    return async<InheritStop>(std::forward<Gh>(gh), 1ULL, noop_callback{}, std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, callback C, async_future... Deps>
    requires capturable<C>
inline auto Runtime::async(Gh&& gh, C&& cb, Deps&&... deps) -> AsyncFuture<void> {
    return async<InheritStop>(std::forward<Gh>(gh), 1ULL, std::forward<C>(cb), std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, std::integral I, async_future... Deps>
inline auto Runtime::async(Gh&& gh, I num, Deps&&... deps) -> AsyncFuture<void> {
    return async<InheritStop>(std::forward<Gh>(gh), num, noop_callback{}, std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, std::integral I, callback C, async_future... Deps>
    requires capturable<C>
inline auto Runtime::async(Gh&& gh, I num, C&& cb, Deps&&... deps) -> AsyncFuture<void> {
    return async<InheritStop>(std::forward<Gh>(gh), [count = static_cast<std::uint64_t>(num)](std::uint64_t iteration) noexcept {
        return iteration >= count;
    }, std::forward<C>(cb), std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, module_predicate P, async_future... Deps>
    requires capturable<P>
inline auto Runtime::async(Gh&& gh, P&& pred, Deps&&... deps) -> AsyncFuture<void> {
    return async<InheritStop>(std::forward<Gh>(gh), std::forward<P>(pred), noop_callback{}, std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, module_predicate P, callback C, async_future... Deps>
    requires capturable<P, C>
inline auto Runtime::async(Gh&& gh, P&& pred, C&& cb, Deps&&... deps) -> AsyncFuture<void> {
    auto [work, result] = make_async_module(
        std::addressof(Base::work()), executor(), InheritStop ? Base::work().m_topology : nullptr,
        std::forward<Gh>(gh), std::forward<P>(pred), std::forward<C>(cb));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <bool InheritStop, typename T, async_future... Deps>
    requires (basic_invocable<T> && capturable<T>)
inline auto Runtime::async(T&& task, Deps&&... deps) -> AsyncFuture<basic_return_t<T>> {
    auto [work, result] = make_async_basic(
        std::addressof(Base::work()), executor(), InheritStop ? Base::work().m_topology : nullptr,
        std::forward<T>(task));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <bool InheritStop, typename T, async_future... Deps>
    requires (runtime_invocable<T> && capturable<T>)
inline auto Runtime::async(T&& task, Deps&&... deps) -> AsyncFuture<runtime_return_t<T>> {
    auto [work, result] = make_async_runtime(
        std::addressof(Base::work()), executor(), InheritStop ? Base::work().m_topology : nullptr,
        std::forward<T>(task));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <bool InheritStop, typename T, async_future... Deps>
    requires (subflow_invocable<T> && capturable<T>)
inline auto Runtime::async(T&& task, Deps&&... deps) -> AsyncFuture<subflow_return_t<T>> {
    auto [work, result] = make_async_subflow(
        std::addressof(Base::work()), executor(), InheritStop ? Base::work().m_topology : nullptr,
        std::forward<T>(task));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <bool InheritStop, typename T, async_future... Deps>
    requires (coro_invocable<T> && capturable<T>)
inline auto Runtime::async(T&& task, Deps&&... deps) -> AsyncFuture<coro_result_t<T>> {
    auto [work, result] = make_async_coro(
        std::addressof(Base::work()), executor(), InheritStop ? Base::work().m_topology : nullptr,
        std::forward<T>(task));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

// ============================================================================
// Runtime：执行 / 协作式等待
// ============================================================================

template <mutable_graph_holder... Ghs>
    requires (sizeof...(Ghs) > 0)
inline void Runtime::run(Ghs&... ghs) noexcept {
    auto& parent = Base::work();
    auto& exe = executor();
    auto& wr = worker();

    const auto launch = [&](Graph& graph) noexcept {
        const auto num_sources = exe._set_up_graph(graph, parent);

        // 空图或无源节点的图无需发布。
        if (num_sources == 0) [[unlikely]] {
            return;
        }

        // 先占用 parent 的 join slot，再发布源节点。
        parent.m_join_counter.fetch_add(num_sources, std::memory_order_relaxed);
        exe._schedule(wr, graph.begin(), num_sources);
    };

    (launch(detail::to_graph(ghs)), ...);
}

template <bool InheritStop, mutable_graph_holder... Ghs>
    requires (sizeof...(Ghs) > 0)
inline void Runtime::corun(Ghs&&... ghs) {
    auto& parent = Base::work();
    auto& exe = executor();
    auto& wr = worker();

    AnchorWork<false> anchor{
        parent, exe, InheritStop ? parent.m_topology : nullptr
    };

    // 命名的右值引用也是左值；子图由调用方持有至本函数返回，无须移动。
    Runtime{anchor, wr, exe}.run(ghs...);

    // AnchorWork<false> 的基准计数为 0，不具有 PREEMPTED 属性。
    // 必须等待全部子图提交后再判断完成，不能使用 Runtime::cowait() 的基准 1。
    exe._cowait_until(wr, [&anchor]() noexcept {
        return anchor.m_join_counter.load(std::memory_order_acquire) == 0;
    });

    anchor._rethrow_exception();
}

inline void Runtime::cowait() {
    cowait_until([this]() noexcept {
        return Base::work().m_join_counter.load(std::memory_order_acquire) == 1;
    });

    Base::work()._rethrow_exception();
}

template <predicate Pred>
inline void Runtime::cowait_until(Pred&& pred) noexcept(std::is_nothrow_invocable_v<Pred&>) {
    executor()._cowait_until(worker(), std::forward<Pred>(pred));
}

} // namespace tfl
