/// @file coro.hpp
/// @brief Coro —— Coroutine 执行上下文与挂起恢复控制。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <array>
#include <atomic>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <functional>
#include <cstdint>
#include <limits>
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>

#include "context.hpp"
#include "async_future.hpp"
#include "forward.hpp"
#include "work_factory_fwd.hpp"
#include "traits.hpp"
#include "macros.hpp"

namespace tfl {

/// @brief Coroutine 的执行上下文与外部恢复控制。
///
/// 一个 Coro 对应一个 Coroutine Work；同一 Work 内通过 co_await 进入的 CoroTask
/// 共享该 Coro，fork() / silent_fork() 则为派生任务创建独立 Work 与 Topology。
///
/// run() 通过独立 AnchorWork 直接执行一个或多个 Graph，只等待本次执行并重抛锚点异常；
/// join() 等待当前 Work 已派生的子 Work，并重抛当前 Work 已归档的异常；
/// yield() 让出当前 Worker，由 Executor 重新调度；suspend(fn) 等待外部 Token 通知。
/// silent_fork() 不返回结果句柄，fork() 在 await_resume() 中返回 AsyncFuture<R>。
/// 两种 fork 的模板参数 InheritStop 默认为 true，设为 false 时，子任务只观察自身的停止请求。
/// 两种 fork 都支持 Basic、Runtime、SubFlow、Coroutine callable 及 Graph/Module。
/// Graph 可执行一次、指定次数，或由 predicate 控制重复执行；fork() 还支持
/// 完成回调和 AsyncFuture/AsyncTask 前置依赖。
///
/// m_resume 保存下一次由 Executor 恢复的 Coroutine handle；m_state 仲裁外部恢复请求。
/// 同一 Work 内父子 CoroTask 的对称转移不改变 m_resume。
///
/// @note fork() 返回 Future 表示子任务已经提交，不表示子任务已经完成。
/// @note 派生 Work 计入当前 Work 的 join_counter，父 Coroutine 可通过 co_await join() 等待。
/// 每次 resume() 前，Invoker 绑定本次执行的 cache 和局部完成标志，默认未完成。
/// 只有根 CoroTask 的 FinalAwaiter 设置完成标志；子协程对称转移及挂起交接均不修改它。
/// run()、fork()、join()、yield() 和外部等待都在 await_suspend() 内交接；交接后旧 Invoker
/// 只读自己的局部完成标志并退出，不再访问 Coro 或 Coroutine frame。
/// @warning 每轮执行首次绑定 Work 与 Executor；跨 Worker 恢复只更新 Worker。
/// @warning Coro 必须比所有属于它的 Frame 存活更久。
class Coro final : public Context {
    friend class CoroToken;

    template <typename>
    friend class CoroAwaiter;

    template <typename>
    friend class CoroTask;

    TFL_WORK_SUBCLASS_FRIENDS;

    /// @brief Coroutine 的原子运行状态与恢复权标志。
    ///
    /// 外部等待使用现有两个高位标志完成通知与 Awaiter 的交接：
    ///
    ///   RUNNING               正常执行，或已经取得恢复权。
    ///   SUSPENDED             已登记等待，用户操作尚未完成挂起注册。
    ///   NONE                  通知提前到达，由当前 Awaiter 直接继续。
    ///   RUNNING | SUSPENDED   Awaiter 已交接，等待通知调度。
    ///
    /// NONE 也用于未启动或已经完成；这些阶段不存在有效的外部恢复请求。
    /// join() 不修改这些状态位，只通过 join_counter 完成交接。
    struct State {
        using type = std::uint32_t;

        static constexpr unsigned BITS = std::numeric_limits<type>::digits;
        static constexpr type NONE = 0;

        /// @brief 正常执行；与 SUSPENDED 组合时表示 Awaiter 已完成交接。
        static constexpr type RUNNING = type{1} << (BITS - 1);

        /// @brief Coroutine 已登记挂起点，等待外部恢复请求。
        static constexpr type SUSPENDED = type{1} << (BITS - 2);

        /// @brief 所有 Coroutine 运行状态标志。
        static constexpr type FLAG_MASK = RUNNING | SUSPENDED;
    };

    static_assert(std::atomic<State::type>::is_always_lock_free);

public:
    /// @brief 销毁已完成收尾或从未启动的 Coroutine 上下文。
    ~Coro() noexcept = default;

    /// @brief 保存当前帧并让 Executor 重新调度该 Work，无需外部恢复通知。
    class [[nodiscard("YieldOperation must be co_awaited")]] YieldOperation final
        : public std::suspend_always, public Immovable<YieldOperation> {
        friend class Coro;

        template <typename>
        friend class CoroTask;

    public:
        /// @brief 保存恢复句柄并将当前 Work 重新提交到共享调度栈。
        /// @param handle 当前 Coroutine handle。
        void await_suspend(std::coroutine_handle<> handle) noexcept;

    private:
        explicit YieldOperation(Coro& coro) noexcept;

        Coro& m_coro;
    };

    /// @brief 按值保存注册函数，由 CoroAwaiter 在 co_await 时绑定实际等待的协程。
    template <typename F>
    class [[nodiscard("SuspendOperation must be co_awaited")]] SuspendOperation final
        : public std::suspend_always, public MoveOnly<SuspendOperation<F>> {
        friend class Coro;

    public:
        SuspendOperation(SuspendOperation&&) = default;
        SuspendOperation& operator=(SuspendOperation&&) = default;

        /// @brief 注册函数显式禁用移动时，转交操作对象只复制其注册函数。
        SuspendOperation(SuspendOperation&& other) noexcept(std::is_nothrow_copy_constructible_v<F>)
            requires (!std::is_move_constructible_v<F> && std::is_copy_constructible_v<F>);

        /// @brief 在框架登记恢复点之后，将本次等待的 Token 交给注册函数。
        /// @param token 本次等待的外部恢复令牌。
        /// @return 注册成功时返回 true，无须等待时返回 false。
        [[nodiscard]] bool await_suspend(CoroToken&& token);

    private:
        /// @brief 按值保存注册函数，延迟到 await_suspend 时调用。
        template <typename T>
            requires std::constructible_from<F, T&&>
        explicit SuspendOperation(T&& fn) noexcept(std::is_nothrow_constructible_v<F, T&&>);

        F m_register;
    };

    /// @brief 协作等待当前 Coroutine Work 派生的全部子 Work 完成。
    ///
    /// 每次 join() 都归还一次基准 join slot，并由 await_resume() 无条件加回。
    /// await_suspend() 先保存恢复句柄，再释放 slot。
    /// 当前 Worker 最后归还时直接继续，否则等待子 Work 调度。
    ///
    /// @pre Invoker 已绑定本次 resume() 的局部完成标志，并在 resume() 返回后首先检查它。
    /// @note 没有未完成子 Work 时，await_suspend 返回 false，直接继续。
    /// @note 不消费任何 AsyncFuture 结果；子任务结果仍由对应 Future 保存。
    /// @warning 依赖正确的 join_counter / PREEMPTED 协议和挂起交接。
    class [[nodiscard("JoinOperation must be co_awaited")]] JoinOperation final
        : public std::suspend_always, public Immovable<JoinOperation> {
        friend class Coro;

        template <typename>
        friend class CoroTask;
    public:
        /// @brief 释放父 Work 基准计数并决定是否等待子 Work。
        /// @param handle 当前 Coroutine handle。
        /// @return 当前 Worker 在此归还最后一个 slot 时返回 false，否则返回 true。
        [[nodiscard]] bool await_suspend(std::coroutine_handle<> handle) noexcept;

        /// @brief 在父 Coroutine 恢复后重新占用基准 join slot，并重抛当前 Work 已归档的异常。
        /// @note 先恢复基准 slot，再检查异常；不提取子任务 Future 保存的结果或异常。
        void await_resume() const;

    private:
        explicit JoinOperation(Coro& coro) noexcept;

        Coro& m_coro;
    };

    /// @brief 直接提交一个或多个 Graph，挂起当前 Coroutine 直到本次执行完成。
    ///
    /// 所有 Graph 共享一个位于 Operation 内的独立 AnchorWork；首个 source 保留在
    /// 当前 Invoker 的 cache，其他 source 直接发布。保留的 source 在挂起交接前
    /// 不会执行，使锚点计数保持非零，无须额外提交保护 slot。
    /// 锚点归零后由 Executor 恢复执行，完成回调通过 cache 接力恢复父 Work。
    ///
    /// 左值图持有者按引用保存，右值图持有者按值构造到 Operation 内部。
    ///
    /// @tparam Ghs 图持有者原始类型包，至少一个。
    /// @note 本操作仅等待本次 Graph，不归还父 Work 的基准 join slot。
    /// @note 支持顺序多次 co_await，但不允许同一个 Operation 被并发等待。
    /// @note 重复执行复用同一个 AnchorWork，其停止状态不会自动重置。
    /// @warning 每次等待期间借用的图必须存活，所有参与执行的物理图（含嵌套模块）必须互不重叠且结构稳定。
    template <mutable_graph_holder... Ghs>
    class [[nodiscard("RunOperation must be co_awaited")]] RunOperation final
        : public std::suspend_always, public Immovable<RunOperation<Ghs...>> {
        friend class Coro;

        template <typename>
        friend class CoroTask;

        static_assert(sizeof...(Ghs) > 0);

        using storage_type = std::tuple<detail::captured_t<Ghs>...>;

    public:
        /// @brief 初始化并发布源节点；存在可执行节点时挂起父 Coroutine。
        /// @param handle 当前 Coroutine handle。
        /// @return 存在 source 时返回 true，否则直接继续执行。
        [[nodiscard]] bool await_suspend(std::coroutine_handle<> handle) noexcept;

        /// @brief 重抛本次 Graph 执行在独立锚点中归档的异常。
        void await_resume();

    private:
        /// @brief 按值类别保存图持有者，并构造本次执行的独立锚点。
        explicit RunOperation(Coro& coro, Topology* parent_topology, Ghs&&... ghs) noexcept(std::is_nothrow_constructible_v<storage_type, Ghs&&...>);

        Coro& m_coro;
        AnchorWork<true> m_anchor;
        storage_type m_graphs;
    };

    /// @brief 延迟创建子 Coroutine，通过对称转移执行并回收其 Frame。
    /// @note callable 自行捕获参数，call() 自动注入当前 Coro&。
    /// @note 支持顺序多次 co_await，但不允许同一个 Operation 被并发等待。
    template <typename T>
    class [[nodiscard("CallOperation must be co_awaited")]] CallOperation final
        : public std::suspend_always, public Immovable<CallOperation<T>> {
        friend class Coro;

        template <typename>
        friend class CoroTask;

        static_assert(coro_invocable<T>, "Coro::call requires a callable accepting Coro& and returning CoroTask");

        using task_type = coro_return_t<T>;
        static_assert(coro_task<task_type> && std::same_as<task_type, std::remove_cvref_t<task_type>>,
                      "Coro::call requires a non-const CoroTask returned by value");

        using R = typename task_type::result_type;
        using handle_type = typename task_type::handle_type;

    public:
        /// @brief 回收仍由当前操作持有的子 Coroutine Frame。
        ~CallOperation() noexcept;

        /// @brief 创建子 Coroutine，设置 continuation 并执行对称转移。
        [[nodiscard]] std::coroutine_handle<> await_suspend(std::coroutine_handle<> parent);

        /// @brief 获取子 Coroutine 结果并传播异常，随后立即回收 Frame。
        R await_resume();

    private:
        /// @brief 按值保存 callable，延迟到 await_suspend 时创建子 Coroutine。
        template <typename U>
            requires std::constructible_from<T, U&&>
        explicit CallOperation(Coro& coro, U&& func) noexcept(std::is_nothrow_constructible_v<T, U&&>);

        Coro& m_coro;
        T m_func;
        handle_type m_handle{};
    };

    /// @brief 派生不暴露结果 Future 的子 Work，并让当前 Worker 优先执行它。
    ///
    /// silent_fork(...) 创建子 Work，操作对象暂时拥有该 Work。
    /// co_await 时先为父 Work 增加 join slot，提交父 Work 后在当前 Worker 执行子 Work。
    /// 若操作对象未被 co_await，则析构负责销毁尚未提交的子 Work。
    ///
    /// @note 可使用 co_await coro.join() 等待这些子 Work 完成。
    /// @note SilentAsync 子任务的异常由框架的隐式/父异常锚点处理，不返回结果对象。
    /// @note 子 Work 直接写入当前 Invoker 的 cache，再发布父 Work；发布后不再访问 Coro 或 awaiter。
    class [[nodiscard("SilentForkOperation must be co_awaited")]] SilentForkOperation final
        : public std::suspend_always, public Immovable<SilentForkOperation> {
        friend class Coro;

        template <typename>
        friend class CoroTask;

    public:
        /// @brief 提交子 Work，将父 Coroutine 挂起并直接执行子 Work。
        /// @param handle 当前父 Coroutine handle。
        /// @return true，父 Work 之后由 Executor 调度恢复。
        [[nodiscard]] bool await_suspend(std::coroutine_handle<> handle);

        /// @brief 若操作尚未提交，回收仍由本操作持有的子 Work。
        /// @note 已提交的 Work 由 Executor 的 SilentAsync 生命周期负责回收。
        ~SilentForkOperation() noexcept;

    private:
        /// @brief 构造 SilentFork 操作，并保存子 Work。
        explicit SilentForkOperation(Coro& coro, Work* child) noexcept;

        Coro& m_coro;
        Work* m_child{nullptr};
    };

    /// @brief 派生返回 AsyncFuture<R> 的子 Work，并支持动态前置依赖。
    ///
    /// fork(...) 构造子 Work 和结果槽，但推迟到 co_await 时才真正提交。
    /// await_suspend() 建立依赖边、执行强引用与父 Work 的 join slot；
    /// 没有未完成依赖时先发布父 Work，再由当前 Worker 直接执行子 Work；
    /// 若依赖尚未满足，则返回 false，父 Coroutine 继续运行，子 Work 等待依赖完成后调度。
    ///
    /// @tparam R 子 Work 的结果类型；Graph/Module 的结果类型为 void。
    /// @tparam Deps 已衰减保存的前置 AsyncFuture/AsyncTask 句柄类型包。
    /// @note await_resume() 返回 Future，但不会等待或消费子任务结果。
    /// @note 操作未被 co_await 时，Future 强引用使未提交 Work 仍遵守引用计数析构。
    /// @warning 子任务提交后，父 Work 及其 Topology 必须存活到子任务结束。
    /// @note 动态依赖登记分配失败时撤销部分建边和预占计数，操作对象保留未提交的 Future 以便重试。
    template <typename R, async_future... Deps>
    class [[nodiscard("ForkOperation must be co_awaited")]] ForkOperation final
        : public std::suspend_always, public Immovable<ForkOperation<R, Deps...>> {
        friend class Coro;

        template <typename>
        friend class CoroTask;

    public:
        /// @brief 提交子 Work、建立前置依赖并决定父 Coroutine 是否挂起。
        /// @param handle 当前父 Coroutine handle。
        /// @return 无未完成依赖、需要直接执行子 Work 时返回 true；
        ///         存在未满足依赖时返回 false，由依赖完成路径负责调度子 Work。
        [[nodiscard]] bool await_suspend(std::coroutine_handle<> handle);

        /// @brief 把子 Work 的 Future 所有权交给等待方。
        /// @return 共享子 Work 生命周期和结果槽的 AsyncFuture<R>；不等待结果。
        [[nodiscard]] AsyncFuture<R> await_resume() noexcept;

        /// @brief 释放未移动走的 Future 与依赖句柄。
        /// @note 已提交的子 Work 持有执行强引用，等待方销毁 Future 不会提前销毁执行中的任务。
        ~ForkOperation() noexcept = default;

    private:
        /// @brief 保存待提交子 Work 的 Future 和经衰减类型持有的前置依赖句柄。
        /// @tparam Args 依赖句柄的构造实参类型包。
        /// @param coro 所属 Coroutine 上下文。
        /// @param future 已持有子 Work 强引用的 Future。
        /// @param deps 前置依赖；操作对象在 co_await 之前保留引用计数。
        template <typename... Args>
            requires (sizeof...(Args) == sizeof...(Deps))
        explicit ForkOperation(Coro& coro, AsyncFuture<R>&& future, Args&&... deps)
            : m_coro{coro}
            , m_future{std::move(future)}
            , m_deps{std::forward<Args>(deps)...} {}

        /// @brief 建立子 Work 的执行引用、动态依赖以及父 Work 的完成计数。
        /// @param deps 待验证并登记的前置异步任务句柄。
        /// @return 子 Work 已就绪且可由当前 Worker 立即执行时返回其指针；
        ///         尚有未满足前置依赖时返回 nullptr。
        /// @throws Exception 某个前置依赖尚未 start。
        /// @throws std::bad_alloc 动态依赖登记分配失败。
        /// @note 登记失败时撤销部分依赖、归还父 slot 和执行引用，并恢复 Idle 以便重试。
        [[nodiscard]] Work* _launch_fork(const Deps&... deps);

        Coro& m_coro;
        AsyncFuture<R> m_future;
        std::tuple<Deps...> m_deps;
    };

public:
    /// @brief 延迟执行自行捕获参数的 Coroutine callable，自动注入当前 Coro&。
    template <typename T>
        requires (coro_invocable<T> && capturable<T>)
    [[nodiscard]] auto call(T&& task) noexcept(std::is_nothrow_constructible_v<std::decay_t<T>, T&&>) -> CallOperation<std::decay_t<T>>;

    // ============================================================================
    // SilentFork —— 不返回 Future 的派生任务
    // ============================================================================

    /// @brief 创建普通 callable 子任务，在 co_await 时提交并优先在当前 Worker 执行。
    /// @tparam T 满足 basic_invocable、capturable 的 callable 类型。
    /// @param task 将被子 Work 保存的 callable。
    /// @return 必须 co_await 的 SilentForkOperation，子 Work 仍计入当前父 Work。
    template <bool InheritStop = true, typename T>
        requires (basic_invocable<T> && capturable<T>)
    [[nodiscard]] SilentForkOperation silent_fork(T&& task);

    /// @brief 创建可接收 Runtime& 的子任务，执行时由框架注入 Runtime 上下文。
    /// @tparam T 满足 runtime_invocable、capturable 的 callable 类型。
    /// @param task Runtime callable，返回值不对外暴露。
    /// @return SilentForkOperation；Runtime 子任务及其动态子任务均由框架维护生命周期。
    template <bool InheritStop = true, typename T>
        requires (runtime_invocable<T> && capturable<T>)
    [[nodiscard]] SilentForkOperation silent_fork(T&& task);

    /// @brief 创建可接收 SubFlow& 的子任务，执行时注入局部 SubFlow。
    /// @tparam T 满足 subflow_invocable、capturable 的 callable 类型。
    /// @param task SubFlow callable。
    /// @return SilentForkOperation。
    /// @warning callable 不得保存框架注入的 SubFlow&。
    template <bool InheritStop = true, typename T>
        requires (subflow_invocable<T> && capturable<T>)
    [[nodiscard]] SilentForkOperation silent_fork(T&& task);

    /// @brief 创建 Coroutine callable 子任务，执行时注入其独立 Coro&。
    /// @tparam T 接收 Coro& 并返回 CoroTask<R> 的 callable 类型。
    /// @param task Coroutine callable，返回值不会生成 Future。
    /// @return SilentForkOperation；可通过父 Coroutine 的 join() 等待其完成。
    template <bool InheritStop = true, typename T>
        requires (coro_invocable<T> && capturable<T>)
    [[nodiscard]] SilentForkOperation silent_fork(T&& task);

    /// @brief 创建执行一次 Graph 的即发即弃 Module 子任务。
    /// @tparam Gh 满足 mutable_graph_holder 的图持有者类型。
    /// @tparam C 满足 callback 的完成回调类型，默认为 noop_callback。
    /// @param gh 要捕获或借用的子图持有者。
    /// @param cb 子图执行结束时调用的无参回调。
    /// @return SilentForkOperation；需要通过 co_await 提交。
    /// @warning 借用的 Graph 必须至少存活到子任务执行结束。
    template <bool InheritStop = true, mutable_graph_holder Gh, callback C = noop_callback>
        requires capturable<C>
    [[nodiscard]] SilentForkOperation silent_fork(Gh&& gh, C&& cb = C{});

    /// @brief 创建最多执行 num 次 Graph 的即发即弃 Module 子任务。
    /// @tparam Gh 满足 mutable_graph_holder 的图持有者类型。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam C 满足 callback 的完成回调类型。
    /// @param gh 要执行的子图持有者。
    /// @param num 执行次数；0 表示不运行子图。
    /// @param cb 整个 Module 完成后的回调。
    /// @return SilentForkOperation。
    /// @warning 有符号负数会按无符号转换规则转换为 `iteration_t`。
    template <bool InheritStop = true, mutable_graph_holder Gh, std::integral I, callback C = noop_callback>
        requires capturable<C>
    [[nodiscard]] SilentForkOperation silent_fork(Gh&& gh, I num, C&& cb = C{});

    /// @brief 创建由终止谓词控制重复执行的即发即弃 Module 子任务。
    /// @tparam Gh 满足 mutable_graph_holder 的图持有者类型。
    /// @tparam P 满足 module_predicate 的子图终止谓词类型；返回 true 时停止。
    /// @tparam C 满足 callback 的完成回调类型。
    /// @param gh 要执行的子图持有者。
    /// @param pred 在每轮之前调用的终止谓词。
    /// @param cb 子图整个执行链完成后的回调。
    /// @return SilentForkOperation。
    template <bool InheritStop = true, mutable_graph_holder Gh, module_predicate P, callback C = noop_callback>
        requires capturable<P, C>
    [[nodiscard]] SilentForkOperation silent_fork(Gh&& gh, P&& pred, C&& cb = C{});

    // ============================================================================
    // Fork —— 带结果通道和可选前置依赖的派生任务
    // ============================================================================

    /// @brief 创建普通 callable 异步子任务，返回值由 AsyncFuture 保存。
    /// @tparam T 满足 basic_invocable、capturable 的 callable 类型。
    /// @tparam Deps 前置 AsyncFuture / AsyncTask 类型包。
    /// @param task 普通 callable。
    /// @param deps 可选前置依赖，需已启动或已完成。
    /// @return 必须 co_await 的 ForkOperation；await_resume() 返回 AsyncFuture<basic_return_t<T>>。
    template <bool InheritStop = true, typename T, async_future... Deps>
        requires (basic_invocable<T> && capturable<T>)
    [[nodiscard]] auto fork(T&& task, Deps&&... deps) -> ForkOperation<basic_return_t<T>, std::decay_t<Deps>...>;

    /// @brief 创建 Runtime callable 异步子任务，并返回结果 Future。
    /// @tparam T 满足 runtime_invocable、capturable 的 callable 类型。
    /// @tparam Deps 前置异步依赖类型包。
    /// @param task Runtime callable。
    /// @param deps 可选前置依赖。
    /// @return ForkOperation；等待后得到 AsyncFuture<runtime_return_t<T>>。
    template <bool InheritStop = true, typename T, async_future... Deps>
        requires (runtime_invocable<T> && capturable<T>)
    [[nodiscard]] auto fork(T&& task, Deps&&... deps) -> ForkOperation<runtime_return_t<T>, std::decay_t<Deps>...>;

    /// @brief 创建 SubFlow callable 异步子任务，并返回结果 Future。
    /// @tparam T 满足 subflow_invocable、capturable 的 callable 类型。
    /// @tparam Deps 前置异步依赖类型包。
    /// @param task SubFlow callable。
    /// @param deps 可选前置依赖。
    /// @return ForkOperation；等待后得到 AsyncFuture<subflow_return_t<T>>。
    /// @warning callable 不得保存框架注入的 SubFlow&。
    template <bool InheritStop = true, typename T, async_future... Deps>
        requires (subflow_invocable<T> && capturable<T>)
    [[nodiscard]] auto fork(T&& task, Deps&&... deps) -> ForkOperation<subflow_return_t<T>, std::decay_t<Deps>...>;

    /// @brief 创建 Coroutine callable 异步子任务，并返回其 CoroTask 结果对应的 Future。
    /// @tparam T 满足 coro_invocable、capturable 的 callable 类型。
    /// @tparam Deps 前置异步依赖类型包。
    /// @param task 接收 Coro&、返回 CoroTask<R> 的 callable。
    /// @param deps 可选前置依赖。
    /// @return ForkOperation；等待后得到 AsyncFuture<coro_result_t<T>>。
    template <bool InheritStop = true, typename T, async_future... Deps>
        requires (coro_invocable<T> && capturable<T>)
    [[nodiscard]] auto fork(T&& task, Deps&&... deps) -> ForkOperation<coro_result_t<T>, std::decay_t<Deps>...>;

    /// @brief 创建执行一次 Graph 的异步 Module 子任务。
    /// @tparam Gh 满足 mutable_graph_holder 的图持有者类型。
    /// @tparam Deps 前置异步依赖类型包。
    /// @param gh 要捕获或借用的子图。
    /// @param deps 可选前置依赖。
    /// @return ForkOperation，co_await 后得到 AsyncFuture<void>。
    /// @warning 借用的 Graph 必须存活至 Module 执行结束。
    template <bool InheritStop = true, mutable_graph_holder Gh, async_future... Deps>
    [[nodiscard]] auto fork(Gh&& gh, Deps&&... deps) -> ForkOperation<void, std::decay_t<Deps>...>;

    /// @brief 创建执行一次 Graph、带完成回调的异步 Module 子任务。
    /// @tparam Gh 满足 mutable_graph_holder 的图持有者类型。
    /// @tparam C 满足 callback 的无参完成回调类型。
    /// @tparam Deps 前置异步依赖类型包。
    /// @param gh 要执行的子图。
    /// @param cb Module 执行完毕时调用的回调。
    /// @param deps 可选前置依赖。
    /// @return ForkOperation，co_await 后得到 AsyncFuture<void>。
    template <bool InheritStop = true, mutable_graph_holder Gh, callback C, async_future... Deps>
        requires capturable<C>
    [[nodiscard]] auto fork(Gh&& gh, C&& cb, Deps&&... deps) -> ForkOperation<void, std::decay_t<Deps>...>;

    /// @brief 创建定次执行 Graph 的异步 Module 子任务。
    /// @tparam Gh 满足 mutable_graph_holder 的图持有者类型。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam Deps 前置异步依赖类型包。
    /// @param gh 要执行的子图。
    /// @param num 循环次数；0 表示不执行子图。
    /// @param deps 可选前置依赖。
    /// @return ForkOperation，co_await 后得到 AsyncFuture<void>。
    /// @warning 有符号负数会按无符号转换规则转换为 `iteration_t`。
    template <bool InheritStop = true, mutable_graph_holder Gh, std::integral I, async_future... Deps>
    [[nodiscard]] auto fork(Gh&& gh, I num, Deps&&... deps) -> ForkOperation<void, std::decay_t<Deps>...>;

    /// @brief 创建定次执行 Graph 且带完成回调的异步 Module 子任务。
    /// @tparam Gh 满足 mutable_graph_holder 的图持有者类型。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam C 满足 callback 的无参完成回调类型。
    /// @tparam Deps 前置异步依赖类型包。
    /// @param gh 要执行的子图。
    /// @param num 循环次数。
    /// @param cb 全部轮次结束后调用的回调。
    /// @param deps 可选前置依赖。
    /// @return ForkOperation，co_await 后得到 AsyncFuture<void>。
    /// @warning 有符号负数会按无符号转换规则转换为 `iteration_t`。
    template <bool InheritStop = true, mutable_graph_holder Gh, std::integral I, callback C, async_future... Deps>
        requires capturable<C>
    [[nodiscard]] auto fork(Gh&& gh, I num, C&& cb, Deps&&... deps) -> ForkOperation<void, std::decay_t<Deps>...>;

    /// @brief 创建由终止谓词控制 Graph 重复执行的异步 Module 子任务。
    /// @tparam Gh 满足 mutable_graph_holder 的图持有者类型。
    /// @tparam P 满足 module_predicate 的子图终止谓词类型。
    /// @tparam Deps 前置异步依赖类型包。
    /// @param gh 要执行的子图。
    /// @param pred 结束谓词；返回 true 停止，返回 false 继续下一轮。
    /// @param deps 可选前置依赖。
    /// @return ForkOperation，co_await 后得到 AsyncFuture<void>。
    template <bool InheritStop = true, mutable_graph_holder Gh, module_predicate P, async_future... Deps>
        requires capturable<P>
    [[nodiscard]] auto fork(Gh&& gh, P&& pred, Deps&&... deps) -> ForkOperation<void, std::decay_t<Deps>...>;

    /// @brief 创建由终止谓词控制、带完成回调的异步 Module 子任务。
    /// @tparam Gh 满足 mutable_graph_holder 的图持有者类型。
    /// @tparam P 满足 module_predicate 的子图终止谓词类型。
    /// @tparam C 满足 callback 的无参完成回调类型。
    /// @tparam Deps 前置异步依赖类型包。
    /// @param gh 要执行的子图。
    /// @param pred 结束谓词；返回 true 停止。
    /// @param cb 全部轮次结束后调用的回调。
    /// @param deps 可选前置依赖。
    /// @return ForkOperation，co_await 后得到 AsyncFuture<void>。
    template <bool InheritStop = true, mutable_graph_holder Gh, module_predicate P, callback C, async_future... Deps>
        requires capturable<P, C>
    [[nodiscard]] auto fork(Gh&& gh, P&& pred, C&& cb, Deps&&... deps) -> ForkOperation<void, std::decay_t<Deps>...>;

    /// @brief 创建直接执行一个或多个 Graph 并挂起等待本次执行完成的操作。
    /// @tparam InheritStop 是否继承当前 Work 的停止请求，默认为 true。
    /// @tparam Ghs 满足 mutable_graph_holder 的图持有者类型包，至少一个。
    /// @param ghs 左值按引用保存，右值按值构造到 Operation 内部。
    /// @return 必须 co_await 的 RunOperation。
    /// @pre 各参数引用不同的 Graph，且这些 Graph 当前均未在执行。
    /// @pre 本次执行的动态 join 计数不得超过其可表示范围。
    /// @note 只等待本次 Graph，不等待其他 fork / silent_fork 派生任务。
    /// @warning 借用的 Graph 必须存活到本次执行结束。
    template <bool InheritStop = true, mutable_graph_holder... Ghs>
        requires (sizeof...(Ghs) > 0 && (std::constructible_from<detail::captured_t<Ghs>, Ghs&&> && ...))
    [[nodiscard]] auto run(Ghs&&... ghs) noexcept(std::is_nothrow_constructible_v<std::tuple<detail::captured_t<Ghs>...>, Ghs&&...>) -> RunOperation<Ghs...>;

    /// @brief 挂起当前协程，等待外部完成通知；等待结果为 void。
    /// @param fn 接收 CoroToken 并返回 bool 的注册函数，仅在 co_await 时调用。
    /// @note 操作不绑定创建者；co_await 借用左值操作，按值接收右值操作。
    /// @note 返回 true 时必须通知一次 token.resume()，允许在注册期间同步通知。
    /// @warning 返回 false 或抛异常时不得已发出通知，也不得遗留有效回调。
    ///          停止请求不会自动唤醒等待中的协程。
    template <typename F>
        requires (capturable<F> && std::same_as<std::invoke_result_t<std::decay_t<F>&, CoroToken&&>, bool>)
    [[nodiscard]] auto suspend(F&& fn) noexcept(std::is_nothrow_constructible_v<std::decay_t<F>, F&&>) -> SuspendOperation<std::decay_t<F>>;

    /// @brief 主动让出当前 Worker，允许其他就绪任务运行。
    /// @note 不分配 Token，不保证切换线程或其他任务一定先执行。
    [[nodiscard]] YieldOperation yield() noexcept;

    /// @brief 创建可通过 co_await 等待当前 Work 已派生子任务的操作。
    /// @return 关联当前 Coro 的 JoinOperation；不会消费任何 Future。
    [[nodiscard]] JoinOperation join() noexcept;

private:
    /// @brief 尝试为当前已登记的外部挂起点提交一次恢复通知。
    ///
    /// 原子清除 SUSPENDED 位；Awaiter 已交接时调度 Work，否则只记录提前通知，
    /// 由当前 Awaiter 在交接处直接继续。没有 SUSPENDED 位时返回 false。
    ///
    /// @return 本次通知是否被接受。
    /// @pre Token 属于当前等待，且调用期间 Coro 仍然存活。
    [[nodiscard]] bool _resume() noexcept;

    /// @brief 获取内部原子状态，仅用于状态协议校验。
    [[nodiscard]] State::type _state() const noexcept;

    /// @brief 首次启动根 Coroutine。
    ///
    /// NONE -> RUNNING
    ///
    /// 初始化恢复句柄和 Coroutine 运行状态。
    void _start(std::coroutine_handle<> handle) noexcept;

    /// @brief 准备外部挂起，登记恢复句柄并开始接收完成通知。
    ///
    /// RUNNING -> SUSPENDED
    ///
    /// 必须由当前执行 Coroutine 的 Worker 调用。
    ///
    /// 必须早于用户异步操作的启动；此时只记录通知，由 _commit_suspend() 完成交接。
    void _prepare_suspend(std::coroutine_handle<> handle) noexcept;

    /// @brief 撤销返回 false 或抛异常的外部等待登记。
    /// @pre 用户操作没有提交恢复通知，也没有留下有效回调。
    void _cancel_suspend() noexcept;

    /// @brief 在用户操作返回 true 后交接外部等待。
    /// @pre m_resume 有效，cache 为空，用户操作已完成挂起注册。
    /// @return true：立即返回且不再访问当前节点；false：提前通知已到达，直接继续 co_await。
    [[nodiscard]] bool _commit_suspend() noexcept;

    /// @brief 结束本轮执行并重置 Coroutine 状态。
    ///
    /// RUNNING -> NONE；根 Coroutine 创建失败时保持 NONE。
    ///
    /// @pre 根 Coroutine Frame 已销毁或创建失败，不存在活动 Frame 或未完成的恢复操作。
    void _reset() noexcept;

    /// @brief 重新调度当前 Coroutine Work（不生成新的 Work，也不更改 m_state）。
    /// @pre 当前 Work 仍持有执行期引用，且只有当前 Worker 执行该方法。
    /// @pre 已保存恢复句柄，并将子 Work 移交给当前 Invoker 的 cache。
    /// @warning 发布后不得再访问当前 Coro 或 awaiter。
    void _schedule() noexcept;

private:
    std::atomic<State::type> m_state{State::NONE};
    std::coroutine_handle<> m_resume{};
    Work** m_cache{nullptr}; ///< 指向本次 Invoker 的 cache；每次 resume() 前重新绑定，退出时无需清空。
    bool* m_completion_flag{nullptr}; ///< 每次 resume() 前重新绑定；仅根 FinalAwaiter 写入，退出时无需清空。
};

// ============================================================================
// Coro：类外成员函数定义
// ============================================================================
// ============================================================================
// Coro::RunOperation
// ============================================================================

template <mutable_graph_holder... Ghs>
inline Coro::RunOperation<Ghs...>::RunOperation(Coro& coro, Topology* parent_topology, Ghs&&... ghs) noexcept(std::is_nothrow_constructible_v<storage_type, Ghs&&...>)
    : m_coro{coro}
    , m_anchor{coro.work(), coro.executor(), parent_topology, [](Work& work, Worker&, Executor&, Work*& cache) noexcept {
                   TFL_ASSERT(work.m_parent && !cache);
                   cache = work.m_parent;
               }}
    , m_graphs{std::forward<Ghs>(ghs)...} {}

template <mutable_graph_holder... Ghs>
inline bool Coro::RunOperation<Ghs...>::await_suspend(std::coroutine_handle<> handle) noexcept {
    TFL_ASSERT(handle);
    TFL_ASSERT(!m_coro.m_resume);
    TFL_ASSERT(m_coro.m_cache && !*m_coro.m_cache);
    TFL_ASSERT(m_coro._state() == State::RUNNING);
    TFL_ASSERT(m_anchor.m_join_counter.load(std::memory_order_relaxed) == 0);

    auto& exe = m_coro.executor();
    auto& wr = m_coro.worker();
    auto& counter = m_anchor.m_join_counter;
    auto& cache = *m_coro.m_cache;

    const auto launch = [&](Graph& graph) noexcept {
        std::size_t n = exe._set_up_graph(graph, m_anchor);

        if (n == 0) [[unlikely]] {
            return;
        }

        const auto data = graph.begin();

        // 首个具有 source 的 Graph 建立初始计数，并保留最后一个 source
        // 通过 cache 接力，防止挂起交接前锚点提前归零。
        if (!cache) {
            counter.store(n, std::memory_order_relaxed);
            cache = data[--n];
        } else {
            counter.fetch_add(n, std::memory_order_relaxed);
        }

        // 单个 source 直接发布，多个 source 批量发布。
        if (n != 0) [[likely]] {
            if (n > 1) [[likely]] {
                exe._schedule(wr, data, n);
            } else {
                exe._schedule(wr, data[0]);
            }
        }
    };

    std::apply([&](auto&... graphs) noexcept {
        (launch(detail::to_graph(detail::borrow(graphs))), ...);
    }, m_graphs);

    // 所有 Graph 均无 source，无须挂起当前 Coroutine。
    if (!cache) {
        return false;
    }

    // 当前 Invoker 退出后，通过 cache 接力执行保留的 source。
    m_coro.m_resume = handle;
    return true;
}

template <mutable_graph_holder... Ghs>
inline void Coro::RunOperation<Ghs...>::await_resume() {
    TFL_ASSERT(m_anchor.m_join_counter.load(std::memory_order_acquire) == 0);
    m_anchor._rethrow_exception();
}

template <bool InheritStop, mutable_graph_holder... Ghs>
    requires (sizeof...(Ghs) > 0 && (std::constructible_from<detail::captured_t<Ghs>, Ghs&&> && ...))
inline auto Coro::run(Ghs&&... ghs) noexcept(std::is_nothrow_constructible_v<std::tuple<detail::captured_t<Ghs>...>, Ghs&&...>) -> RunOperation<Ghs...> {
    return RunOperation<Ghs...>{*this, InheritStop ? work().m_topology : nullptr, std::forward<Ghs>(ghs)...};
}

// ============================================================================
// Coro::CallOperation
// ============================================================================

template <typename T>
inline Coro::CallOperation<T>::~CallOperation() noexcept {
    if (m_handle) {
        m_handle.destroy();
    }
}

template <typename T>
inline std::coroutine_handle<> Coro::CallOperation<T>::await_suspend(std::coroutine_handle<> parent) {
    TFL_ASSERT(parent);
    TFL_ASSERT(!m_handle);

    auto task = std::invoke(m_func, m_coro);

    TFL_ASSERT(task.m_handle);

    if (std::addressof(task.m_handle.promise().m_coro) != std::addressof(m_coro)) [[unlikely]] {
        TFL_THROW(Exception{"Coro::call: child Coroutine belongs to another Coro."});
    }

    m_handle = std::exchange(task.m_handle, handle_type{});
    m_handle.promise()._set_continuation(parent);

    return m_handle;
}

template <typename T>
inline auto Coro::CallOperation<T>::await_resume() -> R {
    TFL_ASSERT(m_handle && m_handle.done());

    // CoroTask 在返回结果或异常退出时统一回收子 Frame。
    task_type task{std::exchange(m_handle, handle_type{})};
    return task._result();
}

template <typename T>
template <typename U>
    requires std::constructible_from<T, U&&>
inline Coro::CallOperation<T>::CallOperation(Coro& coro, U&& func) noexcept(std::is_nothrow_constructible_v<T, U&&>)
    : m_coro{coro}
    , m_func{std::forward<U>(func)} {}

template <typename T>
    requires (coro_invocable<T> && capturable<T>)
inline auto Coro::call(T&& task) noexcept(std::is_nothrow_constructible_v<std::decay_t<T>, T&&>) -> CallOperation<std::decay_t<T>> {
    return CallOperation<std::decay_t<T>>{*this, std::forward<T>(task)};
}

// ============================================================================
// Coro::SuspendOperation
// ============================================================================

template <typename F>
inline Coro::SuspendOperation<F>::SuspendOperation(SuspendOperation&& other) noexcept(std::is_nothrow_copy_constructible_v<F>)
    requires (!std::is_move_constructible_v<F> && std::is_copy_constructible_v<F>)
    : m_register(std::as_const(other.m_register)) {}

template <typename F>
template <typename T>
    requires std::constructible_from<F, T&&>
inline Coro::SuspendOperation<F>::SuspendOperation(T&& fn) noexcept(std::is_nothrow_constructible_v<F, T&&>)
    : m_register(std::forward<T>(fn)) {}

template <typename F>
inline bool Coro::SuspendOperation<F>::await_suspend(CoroToken&& token) {
    return std::invoke(m_register, std::move(token));
}

template <typename F>
    requires (capturable<F> && std::same_as<std::invoke_result_t<std::decay_t<F>&, CoroToken&&>, bool>)
inline auto Coro::suspend(F&& fn) noexcept(std::is_nothrow_constructible_v<std::decay_t<F>, F&&>) -> SuspendOperation<std::decay_t<F>> {
    return SuspendOperation<std::decay_t<F>>{std::forward<F>(fn)};
}

// ============================================================================
// Coro::YieldOperation
// ============================================================================

inline Coro::YieldOperation::YieldOperation(Coro& coro) noexcept
    : m_coro{coro} {}

inline void Coro::YieldOperation::await_suspend(std::coroutine_handle<> handle) noexcept {
    TFL_ASSERT(handle);
    TFL_ASSERT(!m_coro.m_resume);
    TFL_ASSERT(m_coro.m_cache && !*m_coro.m_cache);
    TFL_ASSERT(m_coro._state() == State::RUNNING);

    // 直接发布到共享栈，保留基准 join slot，留空 cache 以返回调度循环。
    // 发布后其他 Worker 可能立即恢复并销毁当前帧。
    m_coro.m_resume = handle;
    m_coro.executor()._schedule(std::addressof(m_coro.work()));
}

inline Coro::YieldOperation Coro::yield() noexcept {
    return YieldOperation{*this};
}

// ============================================================================
// Coro::JoinOperation
// ============================================================================

inline bool Coro::JoinOperation::await_suspend(std::coroutine_handle<> handle) noexcept {
    TFL_ASSERT(handle);
    TFL_ASSERT(!m_coro.m_resume);
    TFL_ASSERT(m_coro._state() == State::RUNNING);

    auto& counter = m_coro.work().m_join_counter;
    m_coro.m_resume = handle;

    if (counter.fetch_sub(1, std::memory_order_acq_rel) != 1) {
        // 子 Work 随时可能恢复并销毁当前节点，此后不访问 Coro 或 awaiter。
        return true;
    }

    // 当前 Worker 最后归还，仍独占执行权，直接继续本次 co_await。
    m_coro.m_resume = {};
    return false;
}

inline void Coro::JoinOperation::await_resume() const {
    auto& work = m_coro.work();

    work.m_join_counter.fetch_add(1, std::memory_order_acq_rel);
    work._rethrow_exception();
}

inline Coro::JoinOperation::JoinOperation(Coro& coro) noexcept
    : m_coro{coro} {}

inline Coro::JoinOperation Coro::join() noexcept {
    return JoinOperation{*this};
}

// ============================================================================
// Coro：挂起与恢复
// ============================================================================

inline bool Coro::_resume() noexcept {
    const State::type previous = m_state.fetch_and(~State::SUSPENDED, std::memory_order_acq_rel);

    if (!(previous & State::SUSPENDED)) {
        return false;
    }

    if (previous & State::RUNNING) {
        // 只有 Awaiter 已交接才能访问执行上下文并调度。
        executor()._dispatch(std::addressof(work()));
    }
    // 提前通知路径在原子操作后不再访问成员，Awaiter 可能已经继续并销毁当前 Coro。
    return true;
}

inline Coro::State::type Coro::_state() const noexcept {
    return m_state.load(std::memory_order_acquire);
}

inline void Coro::_start(std::coroutine_handle<> handle) noexcept {
    TFL_ASSERT(handle);
    TFL_ASSERT(!m_resume);
    TFL_ASSERT(_state() == State::NONE);

    m_resume = handle;
    m_state.store(State::RUNNING, std::memory_order_release);
}

inline void Coro::_prepare_suspend(std::coroutine_handle<> handle) noexcept {
    TFL_ASSERT(handle);
    TFL_ASSERT(!m_resume);
    TFL_ASSERT(m_cache && !*m_cache);
    TFL_ASSERT(_state() == State::RUNNING);

    m_resume = handle;
    m_state.store(State::SUSPENDED, std::memory_order_release);
}

inline void Coro::_cancel_suspend() noexcept {
    TFL_ASSERT(m_resume);
    TFL_ASSERT(_state() == State::SUSPENDED);

    m_resume = {};
    m_state.store(State::RUNNING, std::memory_order_release);
}

inline bool Coro::_commit_suspend() noexcept {
    TFL_ASSERT(m_resume && m_cache && !*m_cache);

    if ((m_state.fetch_or(State::RUNNING, std::memory_order_acq_rel) & State::SUSPENDED) != 0) {
        // 已允许通知调度；另一个 Worker 随时可能恢复并销毁当前节点。
        return true;
    }

    // 提前通知已到达：当前 Worker 仍独占执行权，无需再次调度。
    m_resume = {};
    return false;
}

inline void Coro::_reset() noexcept {
    TFL_ASSERT(!m_resume);
    TFL_ASSERT(_state() == State::RUNNING || _state() == State::NONE);

    m_state.store(State::NONE, std::memory_order_release);
}

inline void Coro::_schedule() noexcept {
    executor()._schedule(worker(), std::addressof(work()));
}

// ============================================================================
// Coro::SilentForkOperation
// ============================================================================

inline Coro::SilentForkOperation::SilentForkOperation(Coro& coro, Work* child) noexcept
    : m_coro{coro}
    , m_child{child} {}

inline Coro::SilentForkOperation::~SilentForkOperation() noexcept {
    if (m_child) {
        tfl::destroy(m_child);
    }
}
inline bool Coro::SilentForkOperation::await_suspend(std::coroutine_handle<> handle) {
    TFL_ASSERT(handle);

    if (!m_child) [[unlikely]] {
        TFL_THROW(Exception{"Coro::silent_fork: operation already awaited."});
    }

    TFL_ASSERT(!m_coro.m_resume);
    TFL_ASSERT(m_coro.m_cache && !*m_coro.m_cache);
    TFL_ASSERT(m_coro._state() == State::RUNNING);

    // 子 Work 占用父 Work 的一个 join slot。
    m_coro.work().m_join_counter.fetch_add(1, std::memory_order_relaxed);

    // 保存父 Coroutine 的恢复句柄。
    m_coro.m_resume = handle;

    // 当前 Worker 接手子 Work；发布父 Work 后不再访问 Coro 或 awaiter。
    *m_coro.m_cache = std::exchange(m_child, nullptr);
    m_coro._schedule();
    return true;
}

// ============================================================================
// Coro::ForkOperation
// ============================================================================
template <typename R, async_future... Deps>
inline bool Coro::ForkOperation<R, Deps...>::await_suspend(std::coroutine_handle<> handle) {
    TFL_ASSERT(handle);

    if (!m_future.valid()) [[unlikely]] {
        TFL_THROW(Exception{"Coro::fork: operation already awaited."});
    }

    TFL_ASSERT(!m_coro.m_resume);
    TFL_ASSERT(m_coro.m_cache && !*m_coro.m_cache);
    TFL_ASSERT(m_coro._state() == State::RUNNING);

    Work* ready = std::apply([this](const Deps&... deps) {
        return _launch_fork(deps...);
    }, m_deps);

    if (!ready) {
        return false;
    }

    // 保存父 Coroutine 的恢复句柄。
    m_coro.m_resume = handle;

    // 当前 Worker 接手已就绪的子 Work；发布父 Work 前完成全部交接。
    *m_coro.m_cache = ready;
    m_coro._schedule();
    return true;
}

template <typename R, async_future... Deps>
inline AsyncFuture<R> Coro::ForkOperation<R, Deps...>::await_resume() noexcept {
    return std::move(m_future);
}

template <typename R, async_future... Deps>
inline Work* Coro::ForkOperation<R, Deps...>::_launch_fork(const Deps&... deps) {
    Work* child = m_future.m_work;

    TFL_ASSERT(child);
    TFL_ASSERT(child->m_edges.empty() && child->m_num_successors == 0);

    constexpr std::size_t num_dependencies = sizeof...(Deps);
    std::array<Work*, num_dependencies> predecessors{deps.m_work...};
    std::size_t num_predecessors = 0;

    if constexpr (num_dependencies != 0) {
        // 校验全部非空依赖均已启动。
        for (Work* predecessor : predecessors) {
            if (predecessor) {
                const auto current = predecessor->m_topology->m_control.load(std::memory_order_acquire);

                if (Topology::Control::status(current) == Topology::Control::Status::Idle) [[unlikely]] {
                    TFL_THROW(Exception{"Coro::fork: dependency has not been started."});
                }

                predecessors[num_predecessors++] = predecessor;
            }
        }
    }

    auto& control = child->m_topology->m_control;
    const auto current = control.load(std::memory_order_relaxed);

    TFL_ASSERT(Topology::Control::status(current) == Topology::Control::Status::Idle);
    TFL_ASSERT(!Topology::Control::locked(current));

    // 建立子 Work 的执行生命周期引用。
    control.store(Topology::Control::set_status(current, Topology::Control::Status::Running), std::memory_order_relaxed);
    child->m_topology->_increment_ref();

    // 子 Work 占用父 Work 的一个 join slot。
    m_coro.work().m_join_counter.fetch_add(1, std::memory_order_relaxed);

    if constexpr (num_dependencies != 0) {
        child->m_join_counter.store(num_predecessors + 1, std::memory_order_relaxed);
        TFL_TRY {
            child->_register_async_dependencies(predecessors.data(), predecessors.data() + num_predecessors);
        } TFL_CATCH_ALL {
            // 部分依赖已撤销，归还父 Coroutine 的子任务计数和执行引用。
            control.fetch_and(~Topology::Control::STATE_MASK, std::memory_order_relaxed);
            m_coro.work().m_join_counter.fetch_sub(1, std::memory_order_acq_rel);
            [[maybe_unused]] const bool last = child->m_topology->_decrement_ref();
            TFL_ASSERT(!last); // ForkOperation 的 Future 仍持有一份引用。
            TFL_RETHROW();
        }

        // 前驱尚未全部完成，由依赖完成路径调度子 Work。
        if (child->m_join_counter.fetch_sub(1, std::memory_order_acq_rel) != 1) {
            return nullptr;
        }
    }

    return child;
}

// ============================================================================
// Coro::silent_fork
// ============================================================================

template <bool InheritStop, typename T>
    requires (basic_invocable<T> && capturable<T>)
inline Coro::SilentForkOperation Coro::silent_fork(T&& task) {
    auto& parent = work();

    Work* child = make_silent_async_basic(
        std::addressof(parent), executor(), InheritStop ? parent.m_topology : nullptr,
        std::forward<T>(task));
    return SilentForkOperation{*this, child};
}

template <bool InheritStop, typename T>
    requires (runtime_invocable<T> && capturable<T>)
inline Coro::SilentForkOperation Coro::silent_fork(T&& task) {
    auto& parent = work();

    Work* child = make_silent_async_runtime(
        std::addressof(parent), executor(), InheritStop ? parent.m_topology : nullptr,
        std::forward<T>(task));
    return SilentForkOperation{*this, child};
}

template <bool InheritStop, typename T>
    requires (subflow_invocable<T> && capturable<T>)
inline Coro::SilentForkOperation Coro::silent_fork(T&& task) {
    auto& parent = work();

    Work* child = make_silent_async_subflow(
        std::addressof(parent), executor(), InheritStop ? parent.m_topology : nullptr,
        std::forward<T>(task));
    return SilentForkOperation{*this, child};
}

template <bool InheritStop, typename T>
    requires (coro_invocable<T> && capturable<T>)
inline Coro::SilentForkOperation Coro::silent_fork(T&& task) {
    auto& parent = work();

    Work* child = make_silent_async_coro(
        std::addressof(parent), executor(), InheritStop ? parent.m_topology : nullptr,
        std::forward<T>(task));
    return SilentForkOperation{*this, child};
}

template <bool InheritStop, mutable_graph_holder Gh, callback C>
    requires capturable<C>
inline Coro::SilentForkOperation Coro::silent_fork(Gh&& gh, C&& cb) {
    return silent_fork<InheritStop>(std::forward<Gh>(gh), iteration_t{1}, std::forward<C>(cb));
}

template <bool InheritStop, mutable_graph_holder Gh, std::integral I, callback C>
    requires capturable<C>
inline Coro::SilentForkOperation Coro::silent_fork(Gh&& gh, I num, C&& cb) {
    return silent_fork<InheritStop>(std::forward<Gh>(gh), detail::module_iteration_limit{num}, std::forward<C>(cb));
}

template <bool InheritStop, mutable_graph_holder Gh, module_predicate P, callback C>
    requires capturable<P, C>
inline Coro::SilentForkOperation Coro::silent_fork(Gh&& gh, P&& pred, C&& cb) {
    auto& parent = work();

    Work* child = make_silent_async_module(
        std::addressof(parent), executor(), InheritStop ? parent.m_topology : nullptr,
        std::forward<Gh>(gh), std::forward<P>(pred), std::forward<C>(cb));
    return SilentForkOperation{*this, child};
}

// ============================================================================
// Coro::fork
// ============================================================================

template <bool InheritStop, typename T, async_future... Deps>
    requires (basic_invocable<T> && capturable<T>)
inline auto Coro::fork(T&& task, Deps&&... deps) -> ForkOperation<basic_return_t<T>, std::decay_t<Deps>...> {
    using R = basic_return_t<T>;
    auto& parent = work();

    auto [child, result] = make_async_basic(
        std::addressof(parent), executor(), InheritStop ? parent.m_topology : nullptr,
        std::forward<T>(task));
    return ForkOperation<R, std::decay_t<Deps>...>{*this, AsyncFuture<R>{child, result}, std::forward<Deps>(deps)...};
}

template <bool InheritStop, typename T, async_future... Deps>
    requires (runtime_invocable<T> && capturable<T>)
inline auto Coro::fork(T&& task, Deps&&... deps) -> ForkOperation<runtime_return_t<T>, std::decay_t<Deps>...> {
    using R = runtime_return_t<T>;
    auto& parent = work();

    auto [child, result] = make_async_runtime(
        std::addressof(parent), executor(), InheritStop ? parent.m_topology : nullptr,
        std::forward<T>(task));
    return ForkOperation<R, std::decay_t<Deps>...>{*this, AsyncFuture<R>{child, result}, std::forward<Deps>(deps)...};
}

template <bool InheritStop, typename T, async_future... Deps>
    requires (subflow_invocable<T> && capturable<T>)
inline auto Coro::fork(T&& task, Deps&&... deps) -> ForkOperation<subflow_return_t<T>, std::decay_t<Deps>...> {
    using R = subflow_return_t<T>;
    auto& parent = work();

    auto [child, result] = make_async_subflow(
        std::addressof(parent), executor(), InheritStop ? parent.m_topology : nullptr,
        std::forward<T>(task));
    return ForkOperation<R, std::decay_t<Deps>...>{*this, AsyncFuture<R>{child, result}, std::forward<Deps>(deps)...};
}

template <bool InheritStop, typename T, async_future... Deps>
    requires (coro_invocable<T> && capturable<T>)
inline auto Coro::fork(T&& task, Deps&&... deps) -> ForkOperation<coro_result_t<T>, std::decay_t<Deps>...> {
    using R = coro_result_t<T>;
    auto& parent = work();

    auto [child, result] = make_async_coro(
        std::addressof(parent), executor(), InheritStop ? parent.m_topology : nullptr,
        std::forward<T>(task));
    return ForkOperation<R, std::decay_t<Deps>...>{*this, AsyncFuture<R>{child, result}, std::forward<Deps>(deps)...};
}

template <bool InheritStop, mutable_graph_holder Gh, async_future... Deps>
inline auto Coro::fork(Gh&& gh, Deps&&... deps) -> ForkOperation<void, std::decay_t<Deps>...> {
    return fork<InheritStop>(std::forward<Gh>(gh), iteration_t{1}, noop_callback{}, std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, callback C, async_future... Deps>
    requires capturable<C>
inline auto Coro::fork(Gh&& gh, C&& cb, Deps&&... deps) -> ForkOperation<void, std::decay_t<Deps>...> {
    return fork<InheritStop>(std::forward<Gh>(gh), iteration_t{1}, std::forward<C>(cb), std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, std::integral I, async_future... Deps>
inline auto Coro::fork(Gh&& gh, I num, Deps&&... deps) -> ForkOperation<void, std::decay_t<Deps>...> {
    return fork<InheritStop>(std::forward<Gh>(gh), num, noop_callback{}, std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, std::integral I, callback C, async_future... Deps>
    requires capturable<C>
inline auto Coro::fork(Gh&& gh, I num, C&& cb, Deps&&... deps) -> ForkOperation<void, std::decay_t<Deps>...> {
    return fork<InheritStop>(std::forward<Gh>(gh), detail::module_iteration_limit{num}, std::forward<C>(cb), std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, module_predicate P, async_future... Deps>
    requires capturable<P>
inline auto Coro::fork(Gh&& gh, P&& pred, Deps&&... deps) -> ForkOperation<void, std::decay_t<Deps>...> {
    return fork<InheritStop>(std::forward<Gh>(gh), std::forward<P>(pred), noop_callback{}, std::forward<Deps>(deps)...);
}

template <bool InheritStop, mutable_graph_holder Gh, module_predicate P, callback C, async_future... Deps>
    requires capturable<P, C>
inline auto Coro::fork(Gh&& gh, P&& pred, C&& cb, Deps&&... deps) -> ForkOperation<void, std::decay_t<Deps>...> {
    auto& parent = work();

    auto [child, result] = make_async_module(
        std::addressof(parent), executor(), InheritStop ? parent.m_topology : nullptr,
        std::forward<Gh>(gh), std::forward<P>(pred), std::forward<C>(cb));
    return ForkOperation<void, std::decay_t<Deps>...>{*this, AsyncFuture<void>{child, result}, std::forward<Deps>(deps)...};
}

} // namespace tfl
