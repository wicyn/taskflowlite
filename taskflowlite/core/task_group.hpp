/// @file task_group.hpp
/// @brief 当前执行上下文上用于组织、停止和等待一组动态任务的栈绑定对象。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @date 2026-08-02
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <array>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <utility>

#include "context.hpp"
#include "executor.hpp"
#include "async_future.hpp"
#include "traits.hpp"
#include "work_factory_fwd.hpp"

namespace tfl {

/// @brief 在当前任务执行作用域内提交、停止并协作式等待一组动态任务。
///
/// TaskGroup 由执行期 `Context` 构造，并借用该 Context 所绑定的 Worker 和 Executor。
/// 内部 `AnchorWork` 以 Context 当前 Work 为父节点，并继承其 Topology，统一跟踪
/// 组内任务的完成计数、停止域和异常状态。
///
/// async() 和 silent_async() 创建的任务始终计入本组。模板参数 InheritStop 默认为 true，
/// 子任务会继承本组及其祖先的停止请求。设为 false 时，子任务只观察自身的停止请求。
///
/// TaskGroup 构造时从 Context 提取 Worker 和 Executor 的直接引用，不保存 Context
/// 本身，从而避免 silent_async/async/run 等调度热路径增加额外一级间接访问。
///
/// @warning 对象必须在传入 Context 所属任务回调和 Worker 线程内使用及销毁，
///          不得逃逸当前作用域或被多个线程并发访问。
class TaskGroup : public Immovable<TaskGroup> {
    friend class Runtime;
    friend class Executor;
    TFL_WORK_SUBCLASS_FRIENDS;

public:
    /// @brief 创建绑定指定执行上下文的任务组。
    ///
    /// 构造时从 Context 提取当前 Work、Worker 和 Executor，并建立独立 AnchorWork
    /// 作为所有组内任务的完成、停止及异常聚合锚点。
    ///
    /// @param context 当前任务执行上下文。
    /// @warning context 及其绑定的 Work、Worker 和 Executor 必须覆盖本 TaskGroup 生命周期。
    explicit TaskGroup(Context& context) noexcept;

    /// @brief 协作式等待组内尚未完成的任务，不重新抛出归档异常。
    /// @warning 必须在创建本对象的 Worker 线程和任务回调内析构。
    ~TaskGroup() noexcept;

    /// @brief Fire-and-forget 提交子图执行一次，并把其生命周期挂接到本组。
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型。
    /// @tparam C 完成回调类型，默认不执行回调。
    /// @param gh 要执行的子图；左值借用，右值按值捕获。
    /// @param cb 全部节点完成后调用的无参回调。
    /// @note 本函数立即返回；非拥有捕获必须存活到异步执行完成。
    /// @note 新任务默认继承本组的停止请求。
    template <bool InheritStop = true, mutable_graph_holder Gh, callback C = noop_callback>
        requires capturable<C>
    void silent_async(Gh&& gh, C&& cb = C{});

    /// @brief Fire-and-forget 提交子图循环执行指定次数。
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam C 完成回调类型，默认不执行回调。
    /// @param gh 要执行的子图。
    /// @param num 循环次数。
    /// @param cb 全部循环完成后调用的无参回调。
    /// @note 新任务默认继承本组的停止请求。
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <bool InheritStop = true, mutable_graph_holder Gh, std::integral I, callback C = noop_callback>
        requires capturable<C>
    void silent_async(Gh&& gh, I num, C&& cb = C{});

    /// @brief Fire-and-forget 提交由谓词控制循环终止的子图。
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型。
    /// @tparam P 接收从 0 开始的 std::uint64_t 迭代索引，返回 bool 的终止谓词类型。
    /// @tparam C 完成回调类型，默认不执行回调。
    /// @param gh 要执行的子图。
    /// @param pred 每轮前调用；返回 true 时停止继续循环。
    /// @param cb 循环结束后调用的无参回调。
    /// @note 新任务默认继承本组的停止请求。
    template <bool InheritStop = true, mutable_graph_holder Gh, module_predicate P, callback C = noop_callback>
        requires capturable<P, C>
    void silent_async(Gh&& gh, P&& pred, C&& cb = C{});

    /// @brief Fire-and-forget 执行普通 callable，不保存返回值。
    /// @tparam T 满足 basic_invocable concept 的 callable 类型。
    /// @param task 要执行的 callable。
    /// @note 新任务默认继承本组的停止请求。
    template <bool InheritStop = true, typename T>
        requires (basic_invocable<T> && capturable<T>)
    void silent_async(T&& task);

    /// @brief Fire-and-forget 执行可接收 `Runtime&` 的 callable。
    /// @tparam T 满足 runtime_invocable concept 的 callable 类型。
    /// @param task 要执行的 callable；框架在调用时注入栈绑定 `Runtime&`。
    /// @note 新任务默认继承本组的停止请求。
    template <bool InheritStop = true, typename T>
        requires (runtime_invocable<T> && capturable<T>)
    void silent_async(T&& task);

    /// @brief Fire-and-forget 执行可接收 `SubFlow&` 的 callable。
    /// @tparam T 满足 subflow_invocable concept 的 callable 类型。
    /// @param task 要执行的 callable；框架在调用时注入栈绑定 `SubFlow&`。
    /// @note 新任务默认继承本组的停止请求。
    /// @warning callable 不得保存框架注入的 `SubFlow&`。
    template <bool InheritStop = true, typename T>
        requires (subflow_invocable<T> && capturable<T>)
    void silent_async(T&& task);

    /// @brief Fire-and-forget 执行可接收 `Coro&` 的 Coroutine callable。
    /// @tparam T 满足 coro_invocable concept 的 callable 类型。
    /// @param task 要执行的 Coroutine callable。
    /// @note 新任务默认继承本组的停止请求。
    template <bool InheritStop = true, typename T>
        requires (coro_invocable<T> && capturable<T>)
    void silent_async(T&& task);

    /// @brief 异步执行子图一次并返回可等待、可请求停止的结果通道。
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型。
    /// @tparam Deps 前驱异步任务类型包。
    /// @param gh 要执行的子图；左值借用，右值按值捕获。
    /// @param deps 可选前驱任务；所有未完成依赖解除后当前任务才进入调度队列。
    /// @return 与本次执行关联的 `AsyncFuture<void>`。
    /// @note 新任务默认继承本组的停止请求。
    template <bool InheritStop = true, mutable_graph_holder Gh, async_future... Deps>
    [[nodiscard]] auto async(Gh&& gh, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 异步执行子图一次，在完成后调用回调并返回结果通道。
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型。
    /// @tparam C 完成回调类型。
    /// @tparam Deps 前驱异步任务类型包。
    /// @param gh 要执行的子图。
    /// @param cb 全部节点完成后调用的无参回调。
    /// @param deps 可选前驱任务；所有未完成依赖解除后当前任务才进入调度队列。
    /// @return 与本次执行关联的 `AsyncFuture<void>`。
    /// @note 新任务默认继承本组的停止请求。
    template <bool InheritStop = true, mutable_graph_holder Gh, callback C, async_future... Deps>
        requires capturable<C>
    [[nodiscard]] auto async(Gh&& gh, C&& cb, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 异步循环执行子图指定次数并返回结果通道。
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam Deps 前驱异步任务类型包。
    /// @param gh 要执行的子图。
    /// @param num 循环次数。
    /// @param deps 可选前驱任务；所有未完成依赖解除后当前任务才进入调度队列。
    /// @return 与本次执行关联的 `AsyncFuture<void>`。
    /// @note 新任务默认继承本组的停止请求。
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <bool InheritStop = true, mutable_graph_holder Gh, std::integral I, async_future... Deps>
    [[nodiscard]] auto async(Gh&& gh, I num, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 异步循环执行子图指定次数，在完成后调用回调并返回结果通道。
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam C 完成回调类型。
    /// @tparam Deps 前驱异步任务类型包。
    /// @param gh 要执行的子图。
    /// @param num 循环次数。
    /// @param cb 全部循环完成后调用的无参回调。
    /// @param deps 可选前驱任务；所有未完成依赖解除后当前任务才进入调度队列。
    /// @return 与本次执行关联的 `AsyncFuture<void>`。
    /// @note 新任务默认继承本组的停止请求。
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <bool InheritStop = true, mutable_graph_holder Gh, std::integral I, callback C, async_future... Deps>
        requires capturable<C>
    [[nodiscard]] auto async(Gh&& gh, I num, C&& cb, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 异步执行由谓词控制循环终止的子图并返回结果通道。
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型。
    /// @tparam P 接收从 0 开始的 std::uint64_t 迭代索引，返回 bool 的终止谓词类型。
    /// @tparam Deps 前驱异步任务类型包。
    /// @param gh 要执行的子图。
    /// @param pred 每轮前调用；返回 true 时停止继续循环。
    /// @param deps 可选前驱任务；所有未完成依赖解除后当前任务才进入调度队列。
    /// @return 与本次执行关联的 `AsyncFuture<void>`。
    /// @note 新任务默认继承本组的停止请求。
    template <bool InheritStop = true, mutable_graph_holder Gh, module_predicate P, async_future... Deps>
        requires capturable<P>
    [[nodiscard]] auto async(Gh&& gh, P&& pred, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 异步执行由谓词控制循环终止的子图，在结束后调用回调并返回结果通道。
    /// @tparam Gh 满足 mutable_graph_holder concept 的子图持有者类型。
    /// @tparam P 接收从 0 开始的 std::uint64_t 迭代索引，返回 bool 的终止谓词类型。
    /// @tparam C 完成回调类型。
    /// @tparam Deps 前驱异步任务类型包。
    /// @param gh 要执行的子图。
    /// @param pred 每轮前调用；返回 true 时停止继续循环。
    /// @param cb 循环结束后调用的无参回调。
    /// @param deps 可选前驱任务；所有未完成依赖解除后当前任务才进入调度队列。
    /// @return 与本次执行关联的 `AsyncFuture<void>`。
    /// @note 新任务默认继承本组的停止请求。
    template <bool InheritStop = true, mutable_graph_holder Gh, module_predicate P, callback C, async_future... Deps>
        requires capturable<P, C>
    [[nodiscard]] auto async(Gh&& gh, P&& pred, C&& cb, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 异步执行普通 callable 并保存其返回值。
    /// @tparam T 满足 basic_invocable concept 的 callable 类型。
    /// @tparam Deps 前驱异步任务类型包。
    /// @param task 要执行的 callable。
    /// @param deps 可选前驱任务；所有未完成依赖解除后当前任务才进入调度队列。
    /// @return `AsyncFuture<R>`，其中 `R = basic_return_t<T>`。
    /// @note 新任务默认继承本组的停止请求。
    template <bool InheritStop = true, typename T, async_future... Deps>
        requires (basic_invocable<T> && capturable<T>)
    [[nodiscard]] auto async(T&& task, Deps&&... deps) -> AsyncFuture<basic_return_t<T>>;

    /// @brief 异步执行可接收 `Runtime&` 的 callable 并保存其返回值。
    /// @tparam T 满足 runtime_invocable concept 的 callable 类型。
    /// @tparam Deps 前驱异步任务类型包。
    /// @param task 要执行的 callable。
    /// @param deps 可选前驱任务；所有未完成依赖解除后当前任务才进入调度队列。
    /// @return `AsyncFuture<R>`，其中 `R = runtime_return_t<T>`。
    /// @note 新任务默认继承本组的停止请求。
    template <bool InheritStop = true, typename T, async_future... Deps>
        requires (runtime_invocable<T> && capturable<T>)
    [[nodiscard]] auto async(T&& task, Deps&&... deps) -> AsyncFuture<runtime_return_t<T>>;

    /// @brief 异步执行可接收 `SubFlow&` 的 callable 并保存其返回值。
    /// @tparam T 满足 subflow_invocable concept 的 callable 类型。
    /// @tparam Deps 前驱异步任务类型包。
    /// @param task 要执行的 callable。
    /// @param deps 可选前驱任务；所有未完成依赖解除后当前任务才进入调度队列。
    /// @return `AsyncFuture<R>`，其中 `R = subflow_return_t<T>`。
    /// @note 新任务默认继承本组的停止请求。
    /// @warning callable 不得保存框架注入的 `SubFlow&`。
    template <bool InheritStop = true, typename T, async_future... Deps>
        requires (subflow_invocable<T> && capturable<T>)
    [[nodiscard]] auto async(T&& task, Deps&&... deps) -> AsyncFuture<subflow_return_t<T>>;

    /// @brief 异步执行 Coroutine callable 并保存其返回值。
    /// @tparam T 满足 coro_invocable concept 的 callable 类型。
    /// @tparam Deps 前驱异步任务类型包。
    /// @param task 要执行的 Coroutine callable。
    /// @param deps 可选前驱任务；全部前置依赖完成后才进入调度队列。
    /// @return `AsyncFuture<R>`，其中 `R = coro_result_t<T>`。
    /// @note 新任务默认继承本组的停止请求。
    template <bool InheritStop = true, typename T, async_future... Deps>
        requires (coro_invocable<T> && capturable<T>)
    [[nodiscard]] auto async(T&& task, Deps&&... deps) -> AsyncFuture<coro_result_t<T>>;

    /// @brief 将一个或多个子图的源节点挂接到本组并立即提交。
    /// @tparam Ghs 满足 mutable_graph_holder concept 的图持有者类型包，至少一个。
    /// @param ghs 互不重叠的可变左值图；Graph、节点及借用数据须存活到对应执行结束。
    /// @note 按参数顺序提交，各图可以并发执行；空图或无源节点的图不提交任务。
    /// @note 本函数不等待；需要同步并观察异常时调用 `cowait()`。
    /// @pre 各参数引用不同的 Graph，且这些 Graph 当前未在执行。
    /// @pre 组内未完成计数与本次新增源节点数之和不得超过 join_counter 容量。
    /// @warning 执行期间不得销毁或修改 Graph 结构。
    template <mutable_graph_holder... Ghs>
        requires (sizeof...(Ghs) > 0)
    void run(Ghs&... ghs) noexcept;

    /// @brief 在独立局部任务组中提交一个或多个子图，并协作等待全部完成。
    /// @tparam InheritStop 是否继承当前 TaskGroup 的停止请求，默认为 true。
    /// @tparam Ghs 满足 mutable_graph_holder concept 的图持有者类型包，至少一个。
    /// @param ghs 要执行的任务图；支持左值和右值，均仅在本次调用期间借用。
    /// @note 复用局部 TaskGroup 的 run() 与 cowait()，不等待外层任务组的其他任务。
    /// @note 各图共享本次局部锚点的停止域及异常归档，等待全部完成后重抛异常。
    /// @pre 各参数引用不同的 Graph，且这些 Graph 当前未在执行。
    /// @pre 本次新增源节点总数不得超过 join_counter 容量。
    template <bool InheritStop = true, mutable_graph_holder... Ghs>
        requires (sizeof...(Ghs) > 0)
    void corun(Ghs&&... ghs);

    /// @brief 协作式等待本组所有未完成任务，并重新抛出归档异常。
    ///
    /// 等待期间当前 Worker 会继续执行自己的本地任务以及窃取其他 Worker
    /// 或共享队列中的任务，直到 AnchorWork 的 join_counter 归零；随后检查并
    /// 重新抛出锚点已经归档的异常。
    void cowait();

    /// @brief 向本组锚点所属 Topology 发起协作式停止请求。
    /// @return 本次调用首次设置停止请求时返回 true，否则返回 false。
    /// @note 不等待，也不能强制中断正在运行的 callable。
    bool request_stop() noexcept;

    /// @brief 返回内部 AnchorWork 当前未完成计数的 relaxed 快照。
    /// @return 当前观察到的未完成工作计数。
    /// @note 该值是运行期 join 计数，不应解释为稳定的任务容器大小。
    [[nodiscard]] std::size_t size() const noexcept;

private:
    Worker& m_worker;
    Executor& m_executor;
    AnchorWork<false> m_anchor;

    /// @brief 以指定父 Work 和停止域构造局部任务组，供公开构造及 corun() 复用。
    /// @param parent 逻辑父 Work，生命周期必须覆盖本组。
    /// @param worker 当前 Worker。
    /// @param executor 当前 Executor。
    /// @param parent_topology 要继承的停止域；nullptr 表示独立停止域。
    TaskGroup(Work& parent, Worker& worker, Executor& executor, Topology* parent_topology) noexcept;

    /// @brief 发布一个组内 SilentAsync Work，并维护 AnchorWork 的完成 slot。
    /// @param work 已完成构造、尚未发布的 SilentAsync Work。
    /// @pre work 非空且尚未被调度器发布。
    void _launch_silent_async(Work* work) noexcept;

    /// @brief 启动一个组内 Async Work，并根据动态前置依赖决定是否立即调度。
    ///
    /// 返回的 AsyncFuture 持有一份外部强引用，执行生命周期额外持有一份强引用；
    /// 同时为 AnchorWork 占用一个完成 slot。存在前置依赖时初始化目标 join_counter，
    /// 并将目标 Work 注册到尚未完成的前驱；所有依赖解除后才进入调度队列。
    /// 依赖登记失败时撤销部分建边、预占的 AnchorWork slot 和执行引用。
    ///
    /// @tparam R 子任务结果类型。
    /// @tparam Deps 前驱异步任务类型包。
    /// @param work 已完成构造、尚未发布的 Async Work。
    /// @param result 与 work 绑定的结果槽。
    /// @param deps 可选前驱任务。
    /// @return 与该任务关联的 AsyncFuture。
    /// @pre work 与 result 均非空，且 work 尚未被任何调度队列持有。
    template <typename R, async_future... Deps>
    [[nodiscard]] AsyncFuture<R> _launch_async(Work* work, ResultSlot<R>* result, const Deps&... deps) noexcept(sizeof...(Deps) == 0);
};

// ============================================================================
// TaskGroup 构造与析构
// ============================================================================

inline TaskGroup::TaskGroup(Context& context) noexcept
    : TaskGroup{context.work(), context.worker(), context.executor(), context.work().m_topology} {}

inline TaskGroup::TaskGroup(Work& parent, Worker& worker, Executor& executor, Topology* parent_topology) noexcept
    : m_worker{worker}
    , m_executor{executor}
    , m_anchor{parent, executor, parent_topology} {}

inline TaskGroup::~TaskGroup() noexcept {
    m_executor._cowait_until(m_worker, [this]() noexcept {
        return m_anchor.m_join_counter.load(std::memory_order_acquire) == 0;
    });
}

// ============================================================================
// TaskGroup：内部提交
// ============================================================================

inline void TaskGroup::_launch_silent_async(Work* work) noexcept {
    TFL_ASSERT(work);

    // 每个组内任务占用 AnchorWork 的一个完成 slot；必须先计数再发布，
    // 避免任务在计数建立前快速完成并使锚点提前归零。
    m_anchor.m_join_counter.fetch_add(1, std::memory_order_relaxed);
    m_executor._schedule(m_worker, work);
}

template <typename R, async_future... Deps>
inline AsyncFuture<R> TaskGroup::_launch_async(Work* work, ResultSlot<R>* result, const Deps&... deps) noexcept(sizeof...(Deps) == 0) {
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
                    TFL_THROW(Exception{"TaskGroup::async: dependency has not been started."});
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

    // 任务执行期间占用 AnchorWork 的一个完成 slot。
    m_anchor.m_join_counter.fetch_add(1, std::memory_order_relaxed);

    if constexpr (num_dependencies != 0) {
        work->m_join_counter.store(static_cast<std::uint32_t>(num_predecessors + 1), std::memory_order_relaxed);
        TFL_TRY {
            work->_register_async_dependencies(predecessors.data(), predecessors.data() + num_predecessors);
        } TFL_CATCH_ALL {
            // 部分依赖已撤销，归还本组 AnchorWork 的 slot 和执行引用。
            control.fetch_and(~Topology::Control::STATE_MASK, std::memory_order_relaxed);
            m_anchor.m_join_counter.fetch_sub(1, std::memory_order_acq_rel);
            [[maybe_unused]] const bool last = work->m_topology->_decrement_ref();
            TFL_ASSERT(!last); // 当前 Future 仍持有一份引用。
            TFL_RETHROW();
        }

        if (work->m_join_counter.fetch_sub(1, std::memory_order_acq_rel) != 1) {
            return future;
        }
    }

    m_executor._schedule(m_worker, work);
    return future;
}

// ============================================================================
// TaskGroup：fire-and-forget
// ============================================================================

template <bool InheritStop, mutable_graph_holder Gh, callback C>
    requires capturable<C>
inline void TaskGroup::silent_async(Gh&& gh, C&& cb) {
    silent_async<InheritStop>(std::forward<Gh>(gh), 1ULL, std::forward<C>(cb));
}

template <bool InheritStop, mutable_graph_holder Gh, std::integral I, callback C>
    requires capturable<C>
inline void TaskGroup::silent_async(Gh&& gh, I num, C&& cb) {
    silent_async<InheritStop>(std::forward<Gh>(gh), [count = static_cast<std::uint64_t>(num)](std::uint64_t iteration) noexcept {
        return iteration >= count;
    }, std::forward<C>(cb));
}

template <bool InheritStop, mutable_graph_holder Gh, module_predicate P, callback C>
    requires capturable<P, C>
inline void TaskGroup::silent_async(Gh&& gh, P&& pred, C&& cb) {
    Work* work = make_silent_async_module(
        std::addressof(m_anchor), m_executor, InheritStop ? m_anchor.m_topology : nullptr,
        std::forward<Gh>(gh), std::forward<P>(pred), std::forward<C>(cb));
    _launch_silent_async(work);
}

template <bool InheritStop, typename T>
    requires (basic_invocable<T> && capturable<T>)
inline void TaskGroup::silent_async(T&& task) {
    Work* work = make_silent_async_basic(
        std::addressof(m_anchor), m_executor, InheritStop ? m_anchor.m_topology : nullptr,
        std::forward<T>(task));
    _launch_silent_async(work);
}

template <bool InheritStop, typename T>
    requires (runtime_invocable<T> && capturable<T>)
inline void TaskGroup::silent_async(T&& task) {
    Work* work = make_silent_async_runtime(
        std::addressof(m_anchor), m_executor, InheritStop ? m_anchor.m_topology : nullptr,
        std::forward<T>(task));
    _launch_silent_async(work);
}

template <bool InheritStop, typename T>
    requires (subflow_invocable<T> && capturable<T>)
inline void TaskGroup::silent_async(T&& task) {
    Work* work = make_silent_async_subflow(
        std::addressof(m_anchor), m_executor, InheritStop ? m_anchor.m_topology : nullptr,
        std::forward<T>(task));
    _launch_silent_async(work);
}

template <bool InheritStop, typename T>
    requires (coro_invocable<T> && capturable<T>)
inline void TaskGroup::silent_async(T&& task) {
    Work* work = make_silent_async_coro(
        std::addressof(m_anchor), m_executor, InheritStop ? m_anchor.m_topology : nullptr,
        std::forward<T>(task));
    _launch_silent_async(work);
}

// ============================================================================
// TaskGroup：带结果通道的组内任务
// ============================================================================

template <bool InheritStop, mutable_graph_holder Gh, async_future... Deps>
inline auto TaskGroup::async(Gh&& gh, Deps&&... deps) -> AsyncFuture<void> {
    return async<InheritStop>(std::forward<Gh>(gh), 1ULL, noop_callback{}, std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, callback C, async_future... Deps>
    requires capturable<C>
inline auto TaskGroup::async(Gh&& gh, C&& cb, Deps&&... deps) -> AsyncFuture<void> {
    return async<InheritStop>(std::forward<Gh>(gh), 1ULL, std::forward<C>(cb), std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, std::integral I, async_future... Deps>
inline auto TaskGroup::async(Gh&& gh, I num, Deps&&... deps) -> AsyncFuture<void> {
    return async<InheritStop>(std::forward<Gh>(gh), num, noop_callback{}, std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, std::integral I, callback C, async_future... Deps>
    requires capturable<C>
inline auto TaskGroup::async(Gh&& gh, I num, C&& cb, Deps&&... deps) -> AsyncFuture<void> {
    return async<InheritStop>(std::forward<Gh>(gh), [count = static_cast<std::uint64_t>(num)](std::uint64_t iteration) noexcept {
        return iteration >= count;
    }, std::forward<C>(cb), std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, module_predicate P, async_future... Deps>
    requires capturable<P>
inline auto TaskGroup::async(Gh&& gh, P&& pred, Deps&&... deps) -> AsyncFuture<void> {
    return async<InheritStop>(std::forward<Gh>(gh), std::forward<P>(pred), noop_callback{}, std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, module_predicate P, callback C, async_future... Deps>
    requires capturable<P, C>
inline auto TaskGroup::async(Gh&& gh, P&& pred, C&& cb, Deps&&... deps) -> AsyncFuture<void> {
    auto [work, result] = make_async_module(
        std::addressof(m_anchor), m_executor, InheritStop ? m_anchor.m_topology : nullptr,
        std::forward<Gh>(gh), std::forward<P>(pred), std::forward<C>(cb));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <bool InheritStop, typename T, async_future... Deps>
    requires (basic_invocable<T> && capturable<T>)
inline auto TaskGroup::async(T&& task, Deps&&... deps) -> AsyncFuture<basic_return_t<T>> {
    auto [work, result] = make_async_basic(
        std::addressof(m_anchor), m_executor, InheritStop ? m_anchor.m_topology : nullptr,
        std::forward<T>(task));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <bool InheritStop, typename T, async_future... Deps>
    requires (runtime_invocable<T> && capturable<T>)
inline auto TaskGroup::async(T&& task, Deps&&... deps) -> AsyncFuture<runtime_return_t<T>> {
    auto [work, result] = make_async_runtime(
        std::addressof(m_anchor), m_executor, InheritStop ? m_anchor.m_topology : nullptr,
        std::forward<T>(task));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <bool InheritStop, typename T, async_future... Deps>
    requires (subflow_invocable<T> && capturable<T>)
inline auto TaskGroup::async(T&& task, Deps&&... deps) -> AsyncFuture<subflow_return_t<T>> {
    auto [work, result] = make_async_subflow(
        std::addressof(m_anchor), m_executor, InheritStop ? m_anchor.m_topology : nullptr,
        std::forward<T>(task));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <bool InheritStop, typename T, async_future... Deps>
    requires (coro_invocable<T> && capturable<T>)
inline auto TaskGroup::async(T&& task, Deps&&... deps) -> AsyncFuture<coro_result_t<T>> {
    auto [work, result] = make_async_coro(
        std::addressof(m_anchor), m_executor, InheritStop ? m_anchor.m_topology : nullptr,
        std::forward<T>(task));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

// ============================================================================
// TaskGroup::run
// ============================================================================

template <mutable_graph_holder... Ghs>
    requires (sizeof...(Ghs) > 0)
inline void TaskGroup::run(Ghs&... ghs) noexcept {
    const auto launch = [this](Graph& graph) noexcept {
        const auto num_sources = m_executor._set_up_graph(graph, m_anchor);
        if (num_sources == 0) [[unlikely]] {
            return;
        }

        // 每个 source 占用一个完成 slot，先计数再发布。
        m_anchor.m_join_counter.fetch_add(num_sources, std::memory_order_relaxed);
        m_executor._schedule(m_worker, graph.begin(), num_sources);
    };

    (launch(detail::to_graph(ghs)), ...);
}

// ============================================================================
// TaskGroup::corun
// ============================================================================

template <bool InheritStop, mutable_graph_holder... Ghs>
    requires (sizeof...(Ghs) > 0)
inline void TaskGroup::corun(Ghs&&... ghs) {
    TaskGroup group{
        m_anchor, m_worker, m_executor,
        InheritStop ? m_anchor.m_topology : nullptr
    };

    // 具名右值引用仍是左值；同步等待期间不需要移动或捕获 Graph。
    group.run(ghs...);
    group.cowait();
}

// ============================================================================
// TaskGroup::cowait
// ============================================================================

inline void TaskGroup::cowait() {
    m_executor._cowait_until(m_worker, [this]() noexcept {
        return m_anchor.m_join_counter.load(std::memory_order_acquire) == 0;
    });

    m_anchor._rethrow_exception();
}

// ============================================================================
// TaskGroup 状态
// ============================================================================

inline bool TaskGroup::request_stop() noexcept {
    return m_anchor.m_topology->_request_stop();
}

inline std::size_t TaskGroup::size() const noexcept {
    return m_anchor.m_join_counter.load(std::memory_order_relaxed);
}

} // namespace tfl
