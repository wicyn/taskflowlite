/// @file executor.hpp
/// @brief Executor —— Worker 线程、任务队列、拓扑生命周期与 work-stealing 调度器。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @date 2026-05-28
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "macros.hpp"

#include "graph.hpp"
#include "traits.hpp"
#include "async_future.hpp"
#include "work_factory_fwd.hpp"
#include "worker.hpp"
#include "random.hpp"
#include "notifier.hpp"
#include "shared_work_stack.hpp"
#include "small_vector.hpp"

namespace tfl {

/// @brief 拥有 Worker 线程、调度队列和通知设施，并负责执行任务图及异步任务。
///
/// Executor 构造时创建固定数量的 Worker，并通过 Worker 本地 work-stealing 队列、
/// 分片共享队列和 Notifier 协同完成任务发布、窃取、休眠与唤醒。
///
/// 每个顶层 silent_async / async 执行链通过 `m_num_topologies` 参与 Executor
/// 生命周期管理；析构会先等待该计数归零，再通知 Worker 退出并回收线程。
///
/// Executor 不拥有以借用方式提交的外部对象，例如左值 Graph/Flow 和 WorkerHandler；
/// 调用方必须保证这些对象在框架仍可能访问期间保持有效。
///
/// @note 不同顶层任务可由多个线程并发提交；同一图结构的修改、同一 AsyncTask 的启动
///       以及其他具有独占配置语义的操作仍须遵守各自接口契约。
/// @warning `Executor` 不可复制或移动，且不得在其 Worker 或回调仍可能访问它时销毁。
class Executor : public Immovable<Executor> {
    friend class Context;
    friend class Runtime;
    friend class SubFlow;
    friend class Coro;
    friend class Work;
    friend class TaskGroup;

    template <typename> friend class AsyncTask;
    TFL_WORK_SUBCLASS_FRIENDS;

public:
    // ============================================================================
    // 构造与析构
    // ============================================================================

    /// @brief 创建不绑定 WorkerHandler 的 Executor 并立即启动工作线程。
    /// @param num_workers Worker 数量，默认使用 `std::thread::hardware_concurrency()`。
    /// @throws Exception num_workers 为 0 或达到 / 超过 Notifier 可表示的容量上限。
    explicit Executor(std::size_t num_workers = std::thread::hardware_concurrency());

    /// @brief 创建 Executor、启动工作线程，并为所有 Worker 借用同一个 WorkerHandler。
    ///
    /// Executor 不取得 @p handler 的所有权。Worker 启动、停止以及兜底异常路径
    /// 均可能访问该对象，因此其生命周期必须覆盖整个 Executor 生命周期。
    ///
    /// @param handler 外部拥有并由 Executor 借用的 WorkerHandler。
    /// @param num_workers Worker 数量，默认使用 `std::thread::hardware_concurrency()`。
    /// @throws Exception num_workers 为 0 或达到 / 超过 Notifier 可表示的容量上限。
    explicit Executor(WorkerHandler& handler, std::size_t num_workers = std::thread::hardware_concurrency());

    /// @brief 等待当前活跃顶层拓扑完成，停止所有 Worker 并回收线程资源。
    ///
    /// 析构首先通过 `wait_for_all()` 等待 `m_num_topologies` 归零，随后以 release
    /// 语义设置每个 Worker 的终止标志，唤醒可能阻塞在 Notifier 上的线程，
    /// 最后逐一 join。
    ///
    /// @note 析构开始后不得再从其他线程向该 Executor 提交新任务。
    ~Executor() noexcept;

    // ============================================================================
    // 即发即弃 API —— 提交任务并立即返回，不提供结果获取途径
    // ============================================================================

    /// @brief 即发即弃执行单个可调用任务。
    /// @tparam T 满足 basic_invocable concept 的任务体。
    /// @param task 可调用对象。
    template <typename T>
        requires (basic_invocable<T> && capturable<T>)
    void silent_async(T&& task);

    /// @brief 即发即弃执行单个运行时任务（可通过 Runtime 动态操作图）。
    /// @tparam T 满足 runtime_invocable concept。
    /// @param task 可调用对象；框架在调用时注入栈绑定 `Runtime&`。
    template <typename T>
        requires (runtime_invocable<T> && capturable<T>)
    void silent_async(T&& task);

    /// @brief 即发即弃执行可接收 `SubFlow&` 的动态子图 callable。
    /// @tparam T 满足 subflow_invocable concept 的任务体。
    /// @param task 要执行的 callable；框架在调用时注入栈绑定 `SubFlow&`。
    /// @warning callable 不得保存框架注入的 `SubFlow&`。
    template <typename T>
        requires (subflow_invocable<T> && capturable<T>)
    void silent_async(T&& task);

    /// @brief 即发即弃执行 Coroutine callable，并由 Executor 管理协程挂起与恢复。
    /// @tparam T 满足 coro_invocable concept 的任务体。
    /// @param task 接收 Coro& 并返回 CoroTask<R> 的 callable。
    template <typename T>
        requires (coro_invocable<T> && capturable<T>)
    void silent_async(T&& task);

    /// @brief 提交任务图执行一次（即发即弃）；给了 @p cb 则完成后执行。
    /// @tparam Gh 满足 mutable_graph_holder concept 的图持有者类型。
    /// @tparam C  完成回调类型，默认 noop_callback（无回调）。
    /// @param gh  任务图持有者（Flow 或其他 mutable_graph_holder）。
    /// @param cb  完成回调，省略则不回调。若任务抛异常，cb 仍会被调用。
    template <mutable_graph_holder Gh, callback C = noop_callback>
        requires capturable<C>
    void silent_async(Gh&& gh, C&& cb = C{});

    /// @brief 提交任务图循环执行 @p num 次（即发即弃）；给了 @p cb 则完成后执行。
    /// @tparam Gh  满足 mutable_graph_holder concept。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam C   完成回调类型，默认 noop_callback（无回调）。
    /// @param gh   任务图持有者。
    /// @param num  循环次数；0 表示不执行子图。
    /// @param cb   完成回调，省略则不回调。
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <mutable_graph_holder Gh, std::integral I, callback C = noop_callback>
        requires capturable<C>
    void silent_async(Gh&& gh, I num, C&& cb = C{});

    /// @brief 提交任务图按谓词条件循环执行（即发即弃）；给了 @p cb 则完成后执行。
    /// @tparam Gh   满足 mutable_graph_holder concept。
    /// @tparam P    满足 module_predicate 的子图终止谓词类型。
    /// @tparam C    完成回调类型，默认 noop_callback（无回调）。
    /// @param gh    任务图持有者。
    /// @param pred  循环谓词。返回 true 时停止，返回 false 时继续下一轮。
    /// @param cb    完成回调，省略则不回调。
    template <mutable_graph_holder Gh, module_predicate P, callback C = noop_callback>
        requires capturable<P, C>
    void silent_async(Gh&& gh, P&& pred, C&& cb = C{});

    // ============================================================================
    // 异步返回 API —— 提交任务并返回 AsyncFuture<R>，可附加动态前置依赖
    // ============================================================================

    /// @brief 异步执行单个可调用任务，并在全部前置依赖完成后开始执行。
    ///
    /// @tparam T 满足 basic_invocable concept 的任务体。
    /// @tparam Deps 前置 AsyncFuture / AsyncTask 依赖类型包。
    /// @param task 可调用对象。
    /// @param deps 前置依赖列表；已完成依赖立即视为满足。
    /// @return AsyncFuture<basic_return_t<T>>。调用 future.get()
    ///         阻塞等待任务完成并返回结果；若任务抛异常则 future.get() 重抛。
    ///
    /// @note 返回的 AsyncFuture 通过 Work 强引用保持任务状态存活，
    ///       `request_stop()` 直接作用于该任务的独立 Topology。
    template <typename T, async_future... Deps>
        requires (basic_invocable<T> && capturable<T>)
    [[nodiscard]] auto async(T&& task, Deps&&... deps) -> AsyncFuture<basic_return_t<T>>;

    /// @brief 异步执行单个运行时任务，并在全部前置依赖完成后开始执行。
    ///
    /// @tparam T 满足 runtime_invocable concept 的任务体。
    /// @tparam Deps 前置 AsyncFuture / AsyncTask 依赖类型包。
    /// @param task 可调用对象；框架在调用时注入栈绑定 `Runtime&`。
    /// @param deps 前置依赖列表；已完成依赖立即视为满足。
    /// @return AsyncFuture<runtime_return_t<T>>。
    template <typename T, async_future... Deps>
        requires (runtime_invocable<T> && capturable<T>)
    [[nodiscard]] auto async(T&& task, Deps&&... deps) -> AsyncFuture<runtime_return_t<T>>;

    /// @brief 异步执行可接收 `SubFlow&` 的 callable，并在全部前置依赖完成后开始执行。
    ///
    /// @tparam T 满足 subflow_invocable concept 的任务体。
    /// @tparam Deps 前置 AsyncFuture / AsyncTask 依赖类型包。
    /// @param task 要执行的 callable；框架在调用时注入栈绑定 `SubFlow&`。
    /// @param deps 前置依赖列表；已完成依赖立即视为满足。
    /// @return `AsyncFuture<R>`，其中 `R = subflow_return_t<T>`。
    /// @warning callable 不得保存框架注入的 `SubFlow&`。
    template <typename T, async_future... Deps>
        requires (subflow_invocable<T> && capturable<T>)
    [[nodiscard]] auto async(T&& task, Deps&&... deps) -> AsyncFuture<subflow_return_t<T>>;

    /// @brief 异步执行 Coroutine callable，返回其最终协程结果。
    /// @tparam T 满足 coro_invocable concept 的任务体。
    /// @tparam Deps 前置 AsyncFuture / AsyncTask 依赖类型包。
    /// @param task 接收 Coro& 并返回 CoroTask<R> 的 callable。
    /// @param deps 前置依赖列表。
    /// @return AsyncFuture<coro_result_t<T>>，直到根 Coroutine 和全部子 Work 完成才就绪。
    template <typename T, async_future... Deps>
        requires (coro_invocable<T> && capturable<T>)
    [[nodiscard]] auto async(T&& task, Deps&&... deps) -> AsyncFuture<coro_result_t<T>>;

    /// @brief 异步执行任务图一次，并在全部前置依赖完成后开始执行。
    /// @tparam Gh 满足 mutable_graph_holder concept。
    /// @tparam Deps 前置 AsyncFuture / AsyncTask 依赖类型包。
    /// @param gh 任务图持有者。
    /// @param deps 前置依赖列表。
    /// @return AsyncFuture<void>。
    template <mutable_graph_holder Gh, async_future... Deps>
    [[nodiscard]] auto async(Gh&& gh, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 异步执行任务图一次，并在完成后执行回调。
    /// @tparam Gh 满足 mutable_graph_holder concept。
    /// @tparam C 完成回调类型。
    /// @tparam Deps 前置 AsyncFuture / AsyncTask 依赖类型包。
    /// @param gh 任务图持有者。
    /// @param cb 完成回调；回调异常会归档到 AsyncFuture。
    /// @param deps 前置依赖列表。
    /// @return AsyncFuture<void>。
    template <mutable_graph_holder Gh, callback C, async_future... Deps>
        requires capturable<C>
    [[nodiscard]] auto async(Gh&& gh, C&& cb, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 异步执行任务图 @p num 次，并在全部前置依赖完成后开始执行。
    /// @tparam Gh 满足 mutable_graph_holder concept。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam Deps 前置 AsyncFuture / AsyncTask 依赖类型包。
    /// @param gh 任务图持有者。
    /// @param num 循环次数。
    /// @param deps 前置依赖列表。
    /// @return AsyncFuture<void>。
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <mutable_graph_holder Gh, std::integral I, async_future... Deps>
    [[nodiscard]] auto async(Gh&& gh, I num, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 异步执行任务图 @p num 次，并在完成后执行回调。
    /// @tparam Gh 满足 mutable_graph_holder concept。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam C 完成回调类型。
    /// @tparam Deps 前置 AsyncFuture / AsyncTask 依赖类型包。
    /// @param gh 任务图持有者。
    /// @param num 循环次数。
    /// @param cb 完成回调。
    /// @param deps 前置依赖列表。
    /// @return AsyncFuture<void>。
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <mutable_graph_holder Gh, std::integral I, callback C, async_future... Deps>
        requires capturable<C>
    [[nodiscard]] auto async(Gh&& gh, I num, C&& cb, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 异步执行任务图按谓词条件循环，并在全部前置依赖完成后开始执行。
    /// @tparam Gh 满足 mutable_graph_holder concept。
    /// @tparam P 满足 module_predicate 的子图终止谓词类型。
    /// @tparam Deps 前置 AsyncFuture / AsyncTask 依赖类型包。
    /// @param gh 任务图持有者。
    /// @param pred 循环谓词；返回 true 时停止，返回 false 时继续。
    /// @param deps 前置依赖列表。
    /// @return AsyncFuture<void>。
    template <mutable_graph_holder Gh, module_predicate P, async_future... Deps>
        requires capturable<P>
    [[nodiscard]] auto async(Gh&& gh, P&& pred, Deps&&... deps) -> AsyncFuture<void>;

    /// @brief 异步执行任务图按谓词条件循环，并在完成后执行回调。
    /// @tparam Gh 满足 mutable_graph_holder concept。
    /// @tparam P 满足 module_predicate 的子图终止谓词类型。
    /// @tparam C 完成回调类型。
    /// @tparam Deps 前置 AsyncFuture / AsyncTask 依赖类型包。
    /// @param gh 任务图持有者。
    /// @param pred 循环谓词；返回 true 时停止，返回 false 时继续。
    /// @param cb 完成回调。
    /// @param deps 前置依赖列表。
    /// @return AsyncFuture<void>。
    template <mutable_graph_holder Gh, module_predicate P, callback C, async_future... Deps>
        requires capturable<P, C>
    [[nodiscard]] auto async(Gh&& gh, P&& pred, C&& cb, Deps&&... deps) -> AsyncFuture<void>;


    // ============================================================================
    // 延迟异步 API —— 创建 AsyncTask，由句柄显式启动
    // ============================================================================

    /// @brief 创建绑定当前 Executor、尚未启动的普通异步任务。
    /// @tparam T 满足 basic_invocable 和 capturable concept 的 callable 类型。
    /// @param task 用户 callable。
    /// @return 关联新任务的 AsyncTask，结果类型为 basic_return_t<T>。
    /// @note 本函数不启动任务，不增加活动拓扑计数；调用 start() 后才参与等待。
    template <typename T>
        requires (basic_invocable<T> && capturable<T>)
    [[nodiscard]] auto defer_async(T&& task) -> AsyncTask<basic_return_t<T>>;

    /// @brief 创建绑定当前 Executor、尚未启动的 Runtime 异步任务。
    /// @tparam T 满足 runtime_invocable 和 capturable concept 的 callable 类型。
    /// @param task 用户 callable；执行时注入 Runtime&。
    /// @return 关联新任务的 AsyncTask，结果类型为 runtime_return_t<T>。
    /// @note 本函数不启动任务，不增加活动拓扑计数；调用 start() 后才参与等待。
    template <typename T>
        requires (runtime_invocable<T> && capturable<T>)
    [[nodiscard]] auto defer_async(T&& task) -> AsyncTask<runtime_return_t<T>>;

    /// @brief 创建绑定当前 Executor、尚未启动的 SubFlow 异步任务。
    /// @tparam T 满足 subflow_invocable 和 capturable concept 的 callable 类型。
    /// @param task 用户 callable；执行时注入 SubFlow&。
    /// @return 关联新任务的 AsyncTask，结果类型为 subflow_return_t<T>。
    /// @note 本函数不启动任务，不增加活动拓扑计数；调用 start() 后才参与等待。
    /// @warning callable 不得保存框架注入的 SubFlow&。
    template <typename T>
        requires (subflow_invocable<T> && capturable<T>)
    [[nodiscard]] auto defer_async(T&& task) -> AsyncTask<subflow_return_t<T>>;

    /// @brief 创建尚未启动的 Coroutine AsyncTask，支持结果与显式动态依赖。
    /// @tparam T 满足 coro_invocable concept 的 callable 类型。
    /// @param task 接收 Coro& 并返回 CoroTask<R> 的 callable。
    /// @return AsyncTask<coro_result_t<T>>；通过 start() 提交执行。
    /// @note 实现定义于 async_task.hpp，避免在此使用尚未完整定义的 AsyncTask。
    template <typename T>
        requires (coro_invocable<T> && capturable<T>)
    [[nodiscard]] auto defer_async(T&& task) -> AsyncTask<coro_result_t<T>>;

    /// @brief 创建执行一次任务图、尚未启动的异步任务。
    /// @tparam Gh 满足 mutable_graph_holder concept 的任务图持有者类型。
    /// @tparam C 完成回调类型，默认为 noop_callback。
    /// @param gh 任务图持有者，按统一 capture 规则保存。
    /// @param callback 完成回调，省略时使用默认空回调。
    /// @return 绑定当前 Executor 的 AsyncTask<void>。
    /// @note 本函数只创建任务，调用 start() 后才提交执行。
    template <mutable_graph_holder Gh, callback C = noop_callback>
        requires capturable<C>
    [[nodiscard]] auto defer_async(Gh&& gh, C&& callback = C{}) -> AsyncTask<void>;

    /// @brief 创建定次执行任务图、尚未启动的异步任务。
    /// @tparam Gh 满足 mutable_graph_holder concept 的任务图持有者类型。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam C 完成回调类型，默认为 noop_callback。
    /// @param gh 任务图持有者，按统一 capture 规则保存。
    /// @param num 任务图执行次数；0 表示不执行任务图。
    /// @param callback 完成回调，省略时使用默认空回调。
    /// @return 绑定当前 Executor 的 AsyncTask<void>。
    /// @note 本函数只创建任务，调用 start() 后才提交执行。
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <mutable_graph_holder Gh, std::integral I, callback C = noop_callback>
        requires capturable<C>
    [[nodiscard]] auto defer_async(Gh&& gh, I num, C&& callback = C{}) -> AsyncTask<void>;

    /// @brief 创建按谓词循环执行任务图、尚未启动的异步任务。
    /// @tparam Gh 满足 mutable_graph_holder concept 的任务图持有者类型。
    /// @tparam P 满足 module_predicate 的子图终止谓词类型。
    /// @tparam C 完成回调类型，默认为 noop_callback。
    /// @param gh 任务图持有者，按统一 capture 规则保存。
    /// @param pred 循环谓词；返回 true 时停止，返回 false 时执行下一轮。
    /// @param callback 完成回调，省略时使用默认空回调。
    /// @return 绑定当前 Executor 的 AsyncTask<void>。
    /// @note 本函数只创建任务，调用 start() 后才提交执行。
    template <mutable_graph_holder Gh, module_predicate P, callback C = noop_callback>
        requires capturable<P, C>
    [[nodiscard]] auto defer_async(Gh&& gh, P&& pred, C&& callback = C{}) -> AsyncTask<void>;

    /// @brief 原地构造普通 callable 对象，并创建尚未启动的异步任务。
    /// @tparam T 节点实际保存的 callable 类型。
    /// @tparam Args 构造参数类型包。
    /// @param args 完美转发给 T 构造函数的参数。
    /// @return 关联新任务及业务对象的 AsyncTaskObject。
    /// @note 不要求 T 可复制或可移动；调用 start() 后才提交执行。
    template <typename T, typename... Args>
        requires (std::same_as<T, std::decay_t<T>> && basic_invocable<T> && std::constructible_from<T, Args&&...>)
    [[nodiscard]] auto defer_async_object(Args&&... args) -> AsyncTaskObject<basic_return_t<T>, T>;

    /// @brief 原地构造 Runtime callable 对象，并创建尚未启动的异步任务。
    /// @tparam T 节点实际保存的 callable 类型。
    /// @tparam Args 构造参数类型包。
    /// @param args 完美转发给 T 构造函数的参数。
    /// @return 关联新任务及业务对象的 AsyncTaskObject。
    /// @note 执行时注入 Runtime&；调用 start() 后才提交执行。
    template <typename T, typename... Args>
        requires (std::same_as<T, std::decay_t<T>> && runtime_invocable<T> && std::constructible_from<T, Args&&...>)
    [[nodiscard]] auto defer_async_object(Args&&... args) -> AsyncTaskObject<runtime_return_t<T>, T>;

    /// @brief 原地构造 SubFlow callable 对象，并创建尚未启动的异步任务。
    /// @tparam T 节点实际保存的 callable 类型。
    /// @tparam Args 构造参数类型包。
    /// @param args 完美转发给 T 构造函数的参数。
    /// @return 关联新任务及业务对象的 AsyncTaskObject。
    /// @note 执行时注入 SubFlow&；调用 start() 后才提交执行。
    /// @warning callable 不得保存框架注入的 SubFlow&。
    template <typename T, typename... Args>
        requires (std::same_as<T, std::decay_t<T>> && subflow_invocable<T> && std::constructible_from<T, Args&&...>)
    [[nodiscard]] auto defer_async_object(Args&&... args) -> AsyncTaskObject<subflow_return_t<T>, T>;

    /// @brief 原地构造 Coroutine callable，并创建尚未启动的 AsyncTask。
    /// @tparam T Coroutine callable 类型，可以不可复制、不可移动。
    /// @param args 完美转发给 T 构造函数的参数。
    /// @return AsyncTaskObject<coro_result_t<T>, T>，关联任务与内部 callable 引用。
    /// @note 实现定义于 async_task_object.hpp。
    template <typename T, typename... Args>
        requires (std::same_as<T, std::decay_t<T>> && coro_invocable<T> && std::constructible_from<T, Args&&...>)
    [[nodiscard]] auto defer_async_object(Args&&... args) -> AsyncTaskObject<coro_result_t<T>, T>;

    // ============================================================================
    // 延迟异步 Module 对象节点 —— 默认构造
    // ============================================================================

    /// @brief 原地默认构造子图持有者，并创建执行该子图一次、尚未启动的异步任务。
    /// @tparam Gh 节点实际保存的子图持有者类型。
    /// @tparam C 完成回调类型，默认为 noop_callback。
    /// @param callback 完成回调，省略时使用默认空回调。
    /// @return 绑定当前 Executor、关联内部子图持有者的 AsyncTaskObject。
    /// @note 本函数只创建任务，调用 start() 后才提交执行。
    /// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
    template <mutable_graph_holder Gh, callback C = noop_callback>
        requires (std::same_as<Gh, std::decay_t<Gh>> && capturable<C> && std::constructible_from<Gh>)
    [[nodiscard]] auto defer_async_object(C&& callback = C{}) -> AsyncTaskObject<void, Gh>;

    /// @brief 原地默认构造子图持有者，并创建最多执行该子图 num 次、尚未启动的异步任务。
    /// @tparam Gh 节点实际保存的子图持有者类型。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam C 完成回调类型，默认为 noop_callback。
    /// @param num 最大执行次数；0 表示不执行子图，但仍会构造 Gh。
    /// @param callback 完成回调，省略时使用默认空回调。
    /// @return 绑定当前 Executor、关联内部子图持有者的 AsyncTaskObject。
    /// @note 本函数只创建任务，调用 start() 后才提交执行。
    /// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
    /// @note 子图为空、拓扑停止或执行异常时，实际执行次数可能少于 num。
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <mutable_graph_holder Gh, std::integral I, callback C = noop_callback>
        requires (std::same_as<Gh, std::decay_t<Gh>> && capturable<C> && std::constructible_from<Gh>)
    [[nodiscard]] auto defer_async_object(I num, C&& callback = C{}) -> AsyncTaskObject<void, Gh>;

    /// @brief 原地默认构造子图持有者，并创建由终止谓词控制迭代、尚未启动的异步任务。
    /// @tparam Gh 节点实际保存的子图持有者类型。
    /// @tparam P 接收从 0 开始的迭代索引的终止谓词类型。
    /// @tparam C 完成回调类型，默认为 noop_callback。
    /// @param pred 返回 true 时停止迭代，返回 false 时执行下一轮。
    /// @param callback 完成回调，省略时使用默认空回调。
    /// @return 绑定当前 Executor、关联内部子图持有者的 AsyncTaskObject。
    /// @note 本函数只创建任务，调用 start() 后才提交执行。
    /// @note 谓词和回调按衰减类型保存；使用 std::ref 显式借用外部对象。
    /// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
    template <mutable_graph_holder Gh, module_predicate P, callback C = noop_callback>
        requires (std::same_as<Gh, std::decay_t<Gh>> && capturable<P, C> && std::constructible_from<Gh>)
    [[nodiscard]] auto defer_async_object(P&& pred, C&& callback = C{}) -> AsyncTaskObject<void, Gh>;

    // ============================================================================
    // 延迟异步 Module 对象节点 —— Tuple 参数构造
    // ============================================================================

    /// @brief 使用 tuple 中的参数原地构造子图持有者，并创建执行该子图一次、尚未启动的异步任务。
    /// @tparam Gh 节点实际保存的子图持有者类型。
    /// @tparam Tuple 构造参数 tuple 类型，可带 cv/ref 属性。
    /// @tparam C 完成回调类型，默认为 noop_callback。
    /// @param args 构造参数 tuple，保留实际 cv/ref 属性展开并转发。
    /// @param callback 完成回调，省略时使用默认空回调。
    /// @return 绑定当前 Executor、关联内部子图持有者的 AsyncTaskObject。
    /// @note 本次调用内立即展开 args，不保存 tuple 本身。
    /// @note 本函数只创建任务，调用 start() 后才提交执行。
    /// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
    template <mutable_graph_holder Gh, typename Tuple, callback C = noop_callback>
        requires (std::same_as<Gh, std::decay_t<Gh>> && capturable<C> && tuple_constructible_from<Gh, Tuple&&>)
    [[nodiscard]] auto defer_async_object(Tuple&& args, C&& callback = C{}) -> AsyncTaskObject<void, Gh>;

    /// @brief 使用 tuple 中的参数原地构造子图持有者，并创建最多执行该子图 num 次、尚未启动的异步任务。
    /// @tparam Gh 节点实际保存的子图持有者类型。
    /// @tparam Tuple 构造参数 tuple 类型，可带 cv/ref 属性。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @tparam C 完成回调类型，默认为 noop_callback。
    /// @param args 构造参数 tuple，保留实际 cv/ref 属性展开并转发。
    /// @param num 最大执行次数；0 表示不执行子图，但仍会构造 Gh。
    /// @param callback 完成回调，省略时使用默认空回调。
    /// @return 绑定当前 Executor、关联内部子图持有者的 AsyncTaskObject。
    /// @note 本次调用内立即展开 args，不保存 tuple 本身。
    /// @note 本函数只创建任务，调用 start() 后才提交执行。
    /// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
    /// @note 子图为空、拓扑停止或执行异常时，实际执行次数可能少于 num。
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <mutable_graph_holder Gh, typename Tuple, std::integral I, callback C = noop_callback>
        requires (std::same_as<Gh, std::decay_t<Gh>> && capturable<C> && tuple_constructible_from<Gh, Tuple&&>)
    [[nodiscard]] auto defer_async_object(Tuple&& args, I num, C&& callback = C{}) -> AsyncTaskObject<void, Gh>;

    /// @brief 使用 tuple 中的参数原地构造子图持有者，并创建由终止谓词控制迭代、尚未启动的异步任务。
    /// @tparam Gh 节点实际保存的子图持有者类型。
    /// @tparam Tuple 构造参数 tuple 类型，可带 cv/ref 属性。
    /// @tparam P 接收从 0 开始的迭代索引的终止谓词类型。
    /// @tparam C 完成回调类型，默认为 noop_callback。
    /// @param args 构造参数 tuple，保留实际 cv/ref 属性展开并转发。
    /// @param pred 返回 true 时停止迭代，返回 false 时执行下一轮。
    /// @param callback 完成回调，省略时使用默认空回调。
    /// @return 绑定当前 Executor、关联内部子图持有者的 AsyncTaskObject。
    /// @note 本次调用内立即展开 args，不保存 tuple 本身。
    /// @note 本函数只创建任务，调用 start() 后才提交执行。
    /// @note 谓词和回调按衰减类型保存；使用 std::ref 显式借用外部对象。
    /// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
    template <mutable_graph_holder Gh, typename Tuple, module_predicate P, callback C = noop_callback>
        requires (std::same_as<Gh, std::decay_t<Gh>> && capturable<P, C> && tuple_constructible_from<Gh, Tuple&&>)
    [[nodiscard]] auto defer_async_object(Tuple&& args, P&& pred, C&& callback = C{}) -> AsyncTaskObject<void, Gh>;

    // ============================================================================
    // 同步与状态查询
    // ============================================================================

    /// @brief 同步提交一个或多个任务图，并等待本次执行的全部任务完成。
    ///
    /// 当前线程属于本 Executor 的 Worker 时采用协作式等待；
    /// 外部线程调用时阻塞等待。所有图共享本次执行的独立异常及完成锚点，
    /// 按参数顺序发布源节点，各图可以并发执行。
    ///
    /// @tparam Ghs 满足 mutable_graph_holder 的图持有者类型包，至少一个。
    /// @param ghs 互不重叠的任务图；左值与右值均借用至返回，期间不得重入任一物理图。
    /// @pre 各参数引用不同的 Graph，且这些图当前均未在执行。
    /// @warning 执行期间不得销毁或修改相关 Graph 的结构。
    /// @note 空图和没有源节点的图不发布任务；全部图完成后重新抛出归档异常。
    /// @note 本接口同步等待自己的执行，不计入 wait_for_all() 的顶层异步拓扑计数。
    /// @pre 运行期未完成计数（含外部线程的提交保护 slot）不得超过 join_counter 容量。
    template <mutable_graph_holder... Ghs>
        requires (sizeof...(Ghs) > 0)
    void corun(Ghs&&... ghs);

    /// @brief 阻塞等待当前观察到的所有活跃顶层拓扑完成。
    ///
    /// 通过 `m_num_topologies` 的 acquire 加载和 `std::atomic::wait` 等待计数归零。
    /// 最后一个顶层拓扑完成时 `_decrement_topology()` 负责 `notify_all()`。
    ///
    /// @note 本函数不是“禁止提交”的全局栅栏。若其他线程与返回边界并发提交新任务，
    ///       新任务可能发生在本次等待观察范围之外。
    void wait_for_all() const noexcept;

    /// @brief 返回构造时指定的工作线程数量。
    /// @return Worker 数组的固定长度，Executor 生命周期内不变。
    [[nodiscard]] std::size_t num_workers() const noexcept;

    /// @brief 返回当前因无任务可执行而阻塞在 Notifier 上的 Worker 数量。
    /// @return 调用瞬间的等待者计数；调度并发会使结果立即过时。
    [[nodiscard]] std::size_t num_waiters() const noexcept;

    /// @brief 返回 Worker 在窃取阶段可选择的队列总数。
    /// @return Worker 本地队列数量与共享分片数量之和，即
    ///         `num_workers() + bit_width(num_workers())`。
    [[nodiscard]] std::size_t num_queues() const noexcept;

    /// @brief 返回当前活跃顶层拓扑计数的瞬时值。
    /// @return relaxed 加载得到的 `m_num_topologies`。
    /// @note 该接口仅用于状态观察，不建立任何同步关系；返回后计数可能立即变化。
    [[nodiscard]] std::size_t num_topologies() const noexcept;

private:
    // 2 倍缓存行对齐，使高频修改的拓扑计数尽量独占缓存区域，降低与相邻成员的伪共享。
    alignas(TFL_CACHE_LINE_SIZE) std::atomic<std::size_t> m_num_topologies{0};

    std::vector<Worker>                             m_workers;          ///< Worker 线程实体数组。
    std::vector<SharedWorkStack>                    m_shared_stacks;    ///< 分片共享调度栈，接收跨线程提交和本地溢出任务。
    Notifier                                        m_notifier;         ///< Worker 两阶段 park / wake 通知器。
    WorkerHandler*                                  m_handler{nullptr}; ///< 外部拥有的 WorkerHandler；nullptr 表示未绑定处理器。

#if TFL_USE_WORKER_TLS
    /// @brief 当前线程绑定的 Executor / Worker，仅由本线程读写。
    struct WorkerTLS {
        Executor* executor; ///< 当前线程所属 Executor。
        Worker* worker;     ///< 当前线程对应的 Worker。
    };

    /// @note inline static 保证同一程序内遵守 ODR 的各翻译单元使用同一 TLS 定义。
    inline static thread_local WorkerTLS s_worker_tls{nullptr, nullptr};
#else
    /// @brief Worker thread_id 到稳定 Worker 地址的只读运行期映射。
    /// @note 启动屏障在映射全部构建完成后放行 Worker；运行期只读。
    /// @warning 外部线程不得在 Executor 构造完成前调用需要查询该映射的 API。
    std::unordered_map<std::thread::id, Worker*> m_tid_to_worker;
#endif

    /// @brief Worker 一次性启动状态；仅允许 Starting -> Ready / Failed。
    enum class StartupState : std::uint8_t {
        Starting,
        Ready,
        Failed
    };

    /// @brief 发布全部 Worker 线程句柄、调度参数及线程映射的初始化结果。
    std::atomic<StartupState> m_startup_state{StartupState::Starting};

    /// @brief 发布启动结果并唤醒全部等待启动的 Worker。
    /// @pre 仅由构造线程调用一次，state 必须为 Ready 或 Failed。
    void _publish_startup(StartupState state) noexcept;

    /// @brief 统一构造入口，完成成员初始化后创建并启动全部 Worker。
    ///
    /// @param handler 可选的外部 WorkerHandler；nullptr 表示不启用线程启动与停止钩子。
    /// @param num_workers Worker 数量，进入本构造函数前尚未校验。
    ///
    /// @note Executor 不拥有 handler；非空 handler 的生命周期由调用方负责。
    Executor(WorkerHandler* handler, std::size_t num_workers);

    /// @brief 校验 Worker 数量并原样返回合法值，供成员初始化列表直接使用。
    /// @param n 请求创建的 Worker 数量。
    /// @return 校验通过后的 n。
    /// @throws Exception n 为 0 或 `n >= Notifier::capacity()`。
    static std::size_t _check_worker_count(std::size_t n);

    /// @brief 初始化 Worker 调度参数并启动工作线程。
    /// @note 所有线程句柄及 Map 映射发布完成后，统一放行 Worker。
    /// @note TLS 模式在启动屏障之后、on_start 之前绑定线程上下文。
    /// @param num_workers 要启动的 Worker 数量。
    /// @pre num_workers 已通过 `_check_worker_count()` 校验。
    void _spawn(std::size_t num_workers);

    /// @brief 执行 Executor 关闭序列：等待顶层拓扑归零、请求终止、统一唤醒并 join Worker。
    void _shutdown() noexcept;

    /// @brief 发布一个顶层 SilentAsync Work，并维护 Executor 活跃 topology 计数.
    ///
    /// 发布前先增加 `m_num_topologies`；若调度在 Work 尚未成功发布前抛出异常，
    /// 则撤销 topology 计数并销毁该 SilentAsync Work.
    ///
    /// @param work 已完成构造、尚未发布的 SilentAsync Work.
    /// @pre work 非空，且 `_schedule()` 抛异常时保证 work 尚未被调度器发布。
    void _launch_silent_async(Work* work) noexcept;


    /// @brief 发布一个顶层 Async Work，并按动态前置依赖决定是否立即调度。
    ///
    /// 返回的 Future 持有一份外部强引用；任务执行期间额外持有一份执行强引用。
    /// 存在未完成依赖时，Work 暂不进入调度队列，由最后一个完成的前驱负责发布。
    /// 依赖登记失败时撤销部分建边和预占的执行引用、活动拓扑计数。
    ///
    /// @tparam R 任务结果类型。
    /// @tparam Deps 前置 AsyncFuture / AsyncTask 依赖类型包。
    /// @param work 已完成构造、尚未发布的 Async Work。
    /// @param result 与 work 绑定的结果槽。
    /// @param deps 前置依赖列表。
    /// @return 关联该顶层任务的 AsyncFuture。
    template <typename R, async_future... Deps>
    [[nodiscard]] AsyncFuture<R> _launch_async(Work* work, ResultSlot<R>* result, const Deps&... deps) noexcept(sizeof...(Deps) == 0);

    /// @brief 执行一个 Work，并沿 `cache` 接力链连续执行后续就绪任务。
    ///
    /// `Work::invoke()` 可以把一个立即就绪且适合当前线程继续执行的节点写入 cache。
    /// 本函数直接在当前调用栈中消费该节点，直到没有新的 cache，从而减少队列 push/pop、
    /// Notifier 唤醒以及再次窃取的调度成本。
    ///
    /// @param wr 当前执行 Worker。
    /// @param w 首个待执行 Work；必须非空。
    void _invoke(Worker& wr, Work* w) noexcept;

    /// @brief 在当前 Worker 无本地任务时执行自适应 work-stealing 与阻塞等待。
    ///
    /// 调度分为三阶段：持续探测可窃取队列；超过快速窃取阈值后通过 yield 退避；
    /// 达到本轮上限后进入 Notifier 的 prepare / recheck / commit 两阶段等待协议，
    /// 以避免任务发布与休眠之间发生 lost wake-up。
    ///
    /// @param wr 当前 Worker。
    /// @return 获取到的 Work；仅观察到终止请求时返回 nullptr。
    [[nodiscard]] Work* _wait_for_work(Worker& wr) noexcept;

    /// @brief 为一次 Graph 执行建立节点上下文、静态 join weight、运行期计数和 source 分区。
    ///
    /// 每个节点都会重新绑定到 @p parent 及其 Topology，清除上一轮异常传播状态，
    /// 根据 strong predecessor 重新计算静态 join weight，并为非 source 节点初始化
    /// `m_join_counter`。零物理入度节点被原地交换到 `m_works` 前段。
    ///
    /// source 的判定依据物理前驱数量，而不是 strong join weight：即使某个前驱属于
    /// weak dependency，只要物理边存在，该节点仍不能作为本轮初始 source。
    ///
    /// 异常状态通过一次 `fetch_and` 同时完成清位和旧值探测；只有上一轮真正持有
    /// `EXCEPTION_CAUGHT` 的归档节点需要释放 `m_exception_ptr`。
    ///
    /// @param g 要建立运行期状态的 Graph。
    /// @param parent 本次 Graph 执行所属父 Work。
    /// @return 零物理入度 source 数量；这些节点位于 `m_works[0, n)`。
    /// @pre 本轮执行尚未发布，不存在 Worker 并发执行 g 内节点。
    [[nodiscard]] std::size_t _set_up_graph(Graph& g, Work& parent) noexcept;

    /// @brief 在 Graph 再次执行前，把非 source 节点的运行期 join_counter 恢复为静态权重。
    ///
    /// `_set_up_graph()` 已把零物理入度 source 聚集到 `[0, num_sources)`；
    /// source 不通过 predecessor join 进入本轮调度，因此这里只检查其后的节点。
    ///
    /// Branch / MultiBranch 等控制流可能使某些路径在上一轮未真正执行，但其
    /// `m_join_counter` 已被部分前驱递减。本函数以 `_join_weight()` 为基准纠正
    /// 这些残留计数，避免下一轮继承上一轮的部分到达状态。
    ///
    /// @param g 要恢复运行期依赖状态的 Graph。
    /// @param num_sources `_set_up_graph()` 得到的 source 数量。
    /// @pre 上一轮 Graph 已完全结束，不存在 Worker 仍在访问 g 内节点。
    void _reset_graph_join_counters(Graph& g, std::size_t num_sources) noexcept;

    /// @brief 完成普通静态节点的依赖传播，并把一个就绪后继通过 cache 接力执行。
    ///
    /// @p w 被调度时已经占用 parent 的一个 join slot。tear-down 后该 slot 必须保持守恒：
    /// 若存在 ready 后继，第一个 ready 节点直接继承该 slot；额外 ready 后继在发布前
    /// 各自为 parent 增加一个 slot；若没有任何 ready 后继，则把原 slot 归还给 parent。
    ///
    /// 对具有 strong predecessor 的节点，执行结束后先通过 fetch_add 恢复自身静态
    /// join weight，再传播后继，以支持循环路径在当前 tear-down 尚未结束时提前到达。
    ///
    /// @param w 已完成执行的普通静态 Work。
    /// @param wr 当前 Worker。
    /// @param cache 当前 cache 接力槽，可为空。
    void _tear_down_task(Work& w, Worker& wr, Work*& cache) noexcept;

    /// @brief 完成 Branch 节点，并仅向本次选中的 target 传播一次 strong dependency 到达。
    ///
    /// Branch 先恢复自身静态 join weight；无 target 或异常时直接归还 parent slot。
    /// 有效 target 通过 `fetch_sub(1)` 参与统一 join 协议，最后一个到达者使其 ready，
    /// 并让 target 通过 cache 继承当前 slot。
    ///
    /// @param w 已完成的 Branch Work。
    /// @param wr 当前 Worker。
    /// @param cache cache 接力槽。
    /// @param target 本次分支选择的目标；nullptr 表示没有后续目标。
    void _tear_down_branch_task(Work& w, Worker& wr, Work*& cache, Work* target) noexcept;

    /// @brief 完成 MultiBranch 节点，并向本次选中的多个 target 传播 strong dependency 到达。
    ///
    /// 第一个 ready target 继承当前 parent slot 并进入 cache；其余 ready target
    /// 原地压缩到 targets 前段，在统一增加 parent slot 后批量调度。
    ///
    /// @param w 已完成的 MultiBranch Work。
    /// @param wr 当前 Worker。
    /// @param cache cache 接力槽。
    /// @param targets 本次分支选择出的目标集合，可为空。
    void _tear_down_multi_branch_task(Work& w, Worker& wr, Work*& cache, SmallVector<Work*>& targets) noexcept;

    /// @brief 完成 Jump 节点，并通过清零 target join_counter 绕过普通 strong join 屏障。
    ///
    /// Jump 不等待 target 的其余 strong predecessor，而是直接把其运行期 join_counter
    /// 置为 0，使 target 进入可执行状态并继承当前 parent slot。
    ///
    /// @param w 已完成的 Jump Work。
    /// @param wr 当前 Worker。
    /// @param cache cache 接力槽。
    /// @param target 跳转目标；nullptr 表示本次不跳转。
    void _tear_down_jump_task(Work& w, Worker& wr, Work*& cache, Work* target) noexcept;

    /// @brief 完成 MultiJump 节点，并强制激活本次选择的全部 target。
    ///
    /// 每个 target 的 join_counter 都直接置零。最后一个 target 通过 cache 继承当前
    /// parent slot，其余 target 各增加一个额外 slot 后批量发布。
    ///
    /// @param w 已完成的 MultiJump Work。
    /// @param wr 当前 Worker。
    /// @param cache cache 接力槽。
    /// @param targets 要强制激活的目标集合，可为空。
    void _tear_down_multi_jump_task(Work& w, Worker& wr, Work*& cache, SmallVector<Work*>& targets) noexcept;

    /// @brief 完成 SilentAsync Work，销毁节点并结束其父 slot 或顶层 topology 生命周期.
    ///
    /// SilentAsync 不持有外部 AsyncFuture 强引用，执行结束后立即 `destroy_work()`；
    /// 若存在 parent 则归还 parent slot，否则递减 Executor 的顶层 topology 计数.
    ///
    /// @param w 已完成的 SilentAsync Work.
    /// @param wr 当前 Worker.
    /// @param cache cache 接力槽.
    void _tear_down_silent_async_task(Work& w, Worker& wr, Work*& cache) noexcept;

    /// @brief 完成 Async Work，冻结动态后继表并向所有后继传播完成信号。
    ///
    /// 完成路径通过 CAS 与 `Work::_register_async_dependencies()` 的 LOCKED 插边协议竞争，只有在
    /// 未锁定 Running 状态下才能发布 Finished。成功后动态边表被冻结，随后逐个
    /// 递减后继 join_counter；ready 后继按其所属 Executor 在本地 cache / 队列
    /// 或跨 Executor 共享调度路径中发布。
    ///
    /// 最后释放执行期间持有的 Work 强引用，并归还 parent slot 或顶层 topology 计数。
    ///
    /// @param w 已完成的 AsyncTask Work。
    /// @param wr 当前 Worker。
    /// @param cache cache 接力槽。
    void _tear_down_async_task(Work& w, Worker& wr, Work*& cache) noexcept;

    /// @brief 将单个 Work 发布到共享调度分片。
    ///
    /// 以 Work 地址哈希选择目标 SharedWorkStack，并保证任务最终发布成功。
    ///
    /// @param work 待发布的 Work。
    /// @pre work 非空，且当前不属于其他使用 `m_next` 的调度链。
    void _push_shared(Work* work) noexcept;

    /// @brief 将 `[first, first + n)` 的 Work 均匀发布到多个共享调度分片。
    ///
    /// 当任务数量不超过共享调度分片数量时，从随机起始分片开始依次发布；
    /// 当任务数量超过共享调度分片数量时，将任务均匀切分为多个连续任务段，
    /// 并通过批量 push 发布到各个共享调度分片。
    ///
    /// @tparam Iterator 随机访问迭代器类型。
    /// @param first 待发布区间起点。
    /// @param n 区间元素数量。
    /// @pre n > 0，区间中的 Work 均非空且当前不属于其他使用 `m_next` 的调度链。
    template <std::random_access_iterator Iterator>
        requires std::same_as<std::remove_cvref_t<std::iter_reference_t<Iterator>>, Work*>
    void _push_shared(Iterator first, std::size_t n) noexcept;

    /// @brief 将一条已经连接完成的 Work 链均匀发布到多个共享调度分片。
    ///
    /// 当任务数量不超过共享调度分片数量时，从随机起始分片开始逐个发布；
    /// 当任务数量超过共享调度分片数量时，将原链切分为多个连续任务段，
    /// 并通过链式 push 发布到各个共享调度分片。
    ///
    /// @param first 链表首节点。
    /// @param last 链表尾节点。
    /// @param n 链表中的 Work 数量。
    /// @pre first 和 last 非空，n > 0，且 first 到 last 构成一条已经连接完成的 Work 链。
    /// @pre 整条链当前不属于其他使用 `m_next` 的调度链。
    void _push_shared(Work* first, Work* last, std::size_t n) noexcept;

    /// @brief 从已知 Worker 上下文批量调度任务，优先发布到该 Worker 本地队列。
    ///
    /// 本地队列无法容纳的剩余任务由回调批量发布到共享调度分片；
    /// 全部任务发布完成后按 n 通知等待中的 Worker。
    /// @param wr 当前 Worker。
    /// @param first 待调度区间起点。
    /// @param n 区间元素数量。
    /// @pre n > 0。
    template <std::random_access_iterator Iterator>
        requires std::same_as<std::remove_cvref_t<std::iter_reference_t<Iterator>>, Work*>
    void _schedule(Worker& wr, Iterator first, std::size_t n) noexcept;

    /// @brief 从非 Worker 上下文批量调度任务，直接发布到共享调度分片。
    ///
    /// 全部任务发布完成后按 n 通知等待中的 Worker。
    /// @param first 待调度区间起点。
    /// @param n 区间元素数量。
    /// @pre n > 0。
    template <std::random_access_iterator Iterator>
        requires std::same_as<std::remove_cvref_t<std::iter_reference_t<Iterator>>, Work*>
    void _schedule(Iterator first, std::size_t n) noexcept;

    /// @brief 从已知 Worker 上下文调度单个任务。
    ///
    /// 优先发布到该 Worker 本地队列；本地队列已满时发布到共享调度分片，
    /// 发布完成后通知一个等待中的 Worker。
    /// @param wr 当前 Worker。
    /// @param work 待调度的 Work。
    /// @pre work 非空。
    void _schedule(Worker& wr, Work* work) noexcept;

    /// @brief 从非 Worker 上下文调度单个任务。
    ///
    /// 直接发布到共享调度分片，发布完成后通知一个等待中的 Worker。
    /// @param work 待调度的 Work。
    /// @pre work 非空。
    void _schedule(Work* work) noexcept;

    /// @brief 从非 Worker 上下文批量调度一条已经连接完成的 Work 链。
    ///
    /// 整条任务链直接发布到共享调度分片，发布完成后按 n 通知等待中的 Worker。
    /// @param first 链表首节点。
    /// @param last 链表尾节点。
    /// @param n 链表中的 Work 数量。
    /// @pre first 和 last 非空，n > 0，且 first 到 last 构成一条已经连接完成的 Work 链。
    void _schedule(Work* first, Work* last, std::size_t n) noexcept;

    /// @brief 归还一个 parent join slot，并在 PREEMPTED 父节点归零时恢复其执行。
    ///
    /// 当前子链完成时通过 `fetch_sub(1)` 归还一个 slot。若该操作使 parent 归零：
    /// 普通父节点仅完成其等待条件，不在这里重新调度；PREEMPTED 父节点需要恢复
    /// 被子任务挂起的执行，因此接管 cache。若 cache 已被占用，原 cache 先入队。
    ///
    /// @param parent 要归还 slot 的父 Work，必须非空。
    /// @param wr 当前 Worker。
    /// @param cache cache 接力槽。
    void _schedule_parent(Work* parent, Worker& wr, Work*& cache) noexcept;

    /// @brief 将 Semaphore 唤醒或回滚得到的 waiter intrusive 链重新发布到各自所属 Executor。
    ///
    /// 按链表顺序依次摘除 Work，并在重新调度前清空其 `m_next`。
    /// waiter 属于当前 Executor 时走当前 Worker 的本地调度快路径；跨 Executor
    /// waiter 直接进入目标 Executor 的共享调度入口。
    ///
    /// @param w 当前 Worker。
    /// @param work waiter intrusive 链首节点；允许为 nullptr。
    /// @note 调用完成后输入链中的所有 Work 均已重新发布，原 intrusive 链被拆除。
    void _schedule_from_semaphore(Worker& w, Work* work) noexcept;

    /// @brief 根据当前执行上下文调度单个任务。
    ///
    /// 若当前线程属于本 Executor 的 Worker，则优先调度到其本地队列；
    /// 否则直接发布到共享调度分片。
    /// @param work 待调度的 Work。
    /// @pre work 非空。
    void _dispatch(Work* work) noexcept;

    /// @brief 在当前 Worker 上协作执行其他任务，直到 @p pred 返回 true。
    ///
    /// 该等待不会阻塞 Worker：优先消费本地队列，本地为空时持续从全部可见队列
    /// 窃取，并在连续失败后通过 yield 退避。每轮窃取过程中都会重新检查结束谓词。
    ///
    /// @tparam Pred 满足 predicate concept 的结束谓词类型。
    /// @param worker 当前 Worker。
    /// @param pred 返回 true 时结束协作等待的谓词。
    template <predicate Pred>
    void _cowait_until(Worker& worker, Pred&& pred) noexcept(std::is_nothrow_invocable_v<Pred&>);

    /// @brief 为一个新启动的顶层执行链增加 Executor 活跃 topology 计数。
    ///
    /// 增量本身只负责生命周期计数，因此使用 relaxed；完成侧通过 release 序列发布结束。
    void _increment_topology() noexcept;

    /// @brief 结束一个顶层执行链；最后一个 topology 离开时唤醒全部 `wait_for_all()` 等待者。
    ///
    /// `fetch_sub` 使用 acq_rel；当旧值为 1 时新值变为 0，并调用 `notify_all()`。
    void _decrement_topology() noexcept;

    /// @brief 查询调用线程在本 Executor 中对应的 Worker。
    /// @return 当前 Worker，外部线程或其他 Executor 的 Worker 返回 nullptr。
    /// @note TLS 模式通过 Executor 指针校验归属，Map 模式通过当前 thread_id 查找。
    [[nodiscard]] Worker* _this_worker() noexcept;

};

// ============================================================================
// 内联实现
// ============================================================================
inline std::size_t Executor::_check_worker_count(std::size_t n) {
    if (n == 0) {
        TFL_THROW(Exception("Executor must define at least one worker."));
    }

    if (n >= Notifier::capacity()) {
        TFL_THROW(Exception("Executor worker count exceeds Notifier 16-bit capacity (max 65534)."));
    }

    return n;
}

inline Executor::Executor(WorkerHandler* handler, std::size_t num_workers)
    : m_workers{_check_worker_count(num_workers)}
    , m_shared_stacks{num_workers}
    , m_notifier{num_workers}
    , m_handler{handler}
{
    TFL_TRY {
        _spawn(num_workers);
    } TFL_CATCH_ALL {
        // 线程创建或映射构建失败：先解除启动屏障，再回收已创建线程。
        _publish_startup(StartupState::Failed);
        _shutdown();
        TFL_RETHROW();
    }
}

inline Executor::Executor(std::size_t num_workers)
    : Executor(nullptr, num_workers) {}

inline Executor::Executor(WorkerHandler& handler, std::size_t num_workers)
    : Executor(std::addressof(handler), num_workers) {}

inline Executor::~Executor() noexcept {
    _shutdown();
}

inline void Executor::_launch_silent_async(Work* work) noexcept {
    TFL_ASSERT(work);

    _increment_topology();
    _dispatch(work);
}

template <typename R, async_future... Deps>
inline AsyncFuture<R> Executor::_launch_async(Work* work, ResultSlot<R>* result, const Deps&... deps) noexcept(sizeof...(Deps) == 0) {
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
                    TFL_THROW(Exception{"Executor::async: dependency has not been started."});
                }

                predecessors[num_predecessors++] = predecessor;
            }
        }
    }

    auto& control = work->m_topology->m_control;
    const auto current = control.load(std::memory_order_relaxed);

    TFL_ASSERT(Topology::Control::status(current) == Topology::Control::Status::Idle);
    TFL_ASSERT(!Topology::Control::locked(current));

    control.store(Topology::Control::set_status(current, Topology::Control::Status::Running), std::memory_order_relaxed);
    work->m_topology->_increment_ref();
    _increment_topology();

    if constexpr (num_dependencies != 0) {
        work->m_join_counter.store(static_cast<std::uint32_t>(num_predecessors + 1), std::memory_order_relaxed);
        TFL_TRY {
            work->_register_async_dependencies(predecessors.data(), predecessors.data() + num_predecessors);
        } TFL_CATCH_ALL {
            // 部分依赖已撤销，归还本入口预占的顶层拓扑计数和执行引用。
            control.fetch_and(~Topology::Control::STATE_MASK, std::memory_order_relaxed);
            _decrement_topology();
            [[maybe_unused]] const bool last = work->m_topology->_decrement_ref();
            TFL_ASSERT(!last); // 当前 Future 仍持有一份引用。
            TFL_RETHROW();
        }

        if (work->m_join_counter.fetch_sub(1, std::memory_order_acq_rel) != 1) {
            return future;
        }
    }
    _dispatch(work);
    return future;
}

// ============================================================================
// Executor：独立顶层 fire-and-forget
// ============================================================================
template <typename T>
    requires (basic_invocable<T> && capturable<T>)
inline void Executor::silent_async(T&& task) {
    Work* work = make_silent_async_basic(nullptr, *this, nullptr, std::forward<T>(task));
    _launch_silent_async(work);
}

template <typename T>
    requires (runtime_invocable<T> && capturable<T>)
inline void Executor::silent_async(T&& task) {
    Work* work = make_silent_async_runtime(nullptr, *this, nullptr, std::forward<T>(task));
    _launch_silent_async(work);
}

template <typename T>
    requires (subflow_invocable<T> && capturable<T>)
inline void Executor::silent_async(T&& task) {
    Work* work = make_silent_async_subflow(nullptr, *this, nullptr, std::forward<T>(task));
    _launch_silent_async(work);
}

template <typename T>
    requires (coro_invocable<T> && capturable<T>)
inline void Executor::silent_async(T&& task) {
    Work* work = make_silent_async_coro(nullptr, *this, nullptr, std::forward<T>(task));
    _launch_silent_async(work);
}

template <mutable_graph_holder Gh, callback C>
    requires capturable<C>
inline void Executor::silent_async(Gh&& gh, C&& cb) {
    silent_async(std::forward<Gh>(gh), 1ULL, std::forward<C>(cb));
}

template <mutable_graph_holder Gh, std::integral I, callback C>
    requires capturable<C>
inline void Executor::silent_async(Gh&& gh, I num, C&& cb) {
    silent_async(std::forward<Gh>(gh), [count = static_cast<std::uint64_t>(num)](std::uint64_t iteration) noexcept {
        return iteration >= count;
    }, std::forward<C>(cb));
}

template <mutable_graph_holder Gh, module_predicate P, callback C>
    requires capturable<P, C>
inline void Executor::silent_async(Gh&& gh, P&& pred, C&& cb) {
    Work* work = make_silent_async_module(nullptr, *this, nullptr, std::forward<Gh>(gh), std::forward<P>(pred), std::forward<C>(cb));
    _launch_silent_async(work);
}


// ============================================================================
// Executor：独立顶层带结果任务
// ============================================================================

template <typename T, async_future... Deps>
    requires (basic_invocable<T> && capturable<T>)
inline auto Executor::async(T&& task, Deps&&... deps) -> AsyncFuture<basic_return_t<T>> {
    auto [work, result] = make_async_basic(nullptr, *this, nullptr, std::forward<T>(task));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <typename T, async_future... Deps>
    requires (runtime_invocable<T> && capturable<T>)
inline auto Executor::async(T&& task, Deps&&... deps) -> AsyncFuture<runtime_return_t<T>> {
    auto [work, result] = make_async_runtime(nullptr, *this, nullptr, std::forward<T>(task));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <typename T, async_future... Deps>
    requires (subflow_invocable<T> && capturable<T>)
inline auto Executor::async(T&& task, Deps&&... deps) -> AsyncFuture<subflow_return_t<T>> {
    auto [work, result] = make_async_subflow(nullptr, *this, nullptr, std::forward<T>(task));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <typename T, async_future... Deps>
    requires (coro_invocable<T> && capturable<T>)
inline auto Executor::async(T&& task, Deps&&... deps) -> AsyncFuture<coro_result_t<T>> {
    auto [work, result] = make_async_coro(nullptr, *this, nullptr, std::forward<T>(task));
    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <mutable_graph_holder Gh, async_future... Deps>
inline auto Executor::async(Gh&& gh, Deps&&... deps) -> AsyncFuture<void> {
    return async(std::forward<Gh>(gh), std::uint64_t{1}, noop_callback{}, std::forward<Deps>(deps)...);
}

template <mutable_graph_holder Gh, callback C, async_future... Deps>
    requires capturable<C>
inline auto Executor::async(Gh&& gh, C&& cb, Deps&&... deps) -> AsyncFuture<void> {
    return async(std::forward<Gh>(gh), std::uint64_t{1}, std::forward<C>(cb), std::forward<Deps>(deps)...);
}

template <mutable_graph_holder Gh, std::integral I, async_future... Deps>
inline auto Executor::async(Gh&& gh, I num, Deps&&... deps) -> AsyncFuture<void> {
    return async(std::forward<Gh>(gh), num, noop_callback{}, std::forward<Deps>(deps)...);
}

template <mutable_graph_holder Gh, std::integral I, callback C, async_future... Deps>
    requires capturable<C>
inline auto Executor::async(Gh&& gh, I num, C&& cb, Deps&&... deps) -> AsyncFuture<void> {
    return async(std::forward<Gh>(gh), [count = static_cast<std::uint64_t>(num)](std::uint64_t iteration) noexcept {
        return iteration >= count;
    }, std::forward<C>(cb), std::forward<Deps>(deps)...);
}

template <mutable_graph_holder Gh, module_predicate P, async_future... Deps>
    requires capturable<P>
inline auto Executor::async(Gh&& gh, P&& pred, Deps&&... deps) -> AsyncFuture<void> {
    return async(std::forward<Gh>(gh),
                 std::forward<P>(pred),
                 noop_callback{},
                 std::forward<Deps>(deps)...);
}

template <mutable_graph_holder Gh, module_predicate P, callback C, async_future... Deps>
    requires capturable<P, C>
inline auto Executor::async(Gh&& gh, P&& pred, C&& cb, Deps&&... deps) -> AsyncFuture<void> {
    auto [work, result] = make_async_module(nullptr,
                                            *this,
                                            nullptr,
                                            std::forward<Gh>(gh),
                                            std::forward<P>(pred),
                                            std::forward<C>(cb));

    return _launch_async(work, result, std::forward<Deps>(deps)...);
}

template <mutable_graph_holder... Ghs>
    requires (sizeof...(Ghs) > 0)
inline void Executor::corun(Ghs&&... ghs) {
    // 命名的转发引用是左值；同步执行只借用图，不移动持有者。
    // workers 为空或包含当前 Worker，直接匹配相应的 _schedule 重载。
    const auto run = [&](Work& anchor, auto&... workers) noexcept {
        const auto launch = [&](Graph& graph) noexcept {
            const auto n = _set_up_graph(graph, anchor);

            if (n == 0) [[unlikely]] {
                return;
            }

            anchor.m_join_counter.fetch_add(n, std::memory_order_relaxed);
            _schedule(workers..., graph.begin(), n);
        };

        (launch(detail::to_graph(ghs)), ...);
    };

    if (Worker* wr = _this_worker()) {
        AnchorWork<false> anchor{*this};
        run(anchor, *wr);

        _cowait_until(*wr, [&anchor]() noexcept {
            return anchor.m_join_counter.load(std::memory_order_acquire) == 0;
        });

        anchor._rethrow_exception();
        return;
    }

    // 0 表示子任务全部完成；completed 表示完成通知已经返回。
    constexpr auto completed = std::numeric_limits<std::uint32_t>::max();

    AnchorWork<true> anchor{*this, [](Work& work, Worker&, Executor&, Work*&) noexcept {
                                work.m_join_counter.notify_one();
                                work.m_join_counter.store(completed, std::memory_order_release);
                            }};

    auto& counter = anchor.m_join_counter;

    // 提交方持有一个保护 slot，防止多图提交期间锚点提前归零。
    counter.store(1, std::memory_order_relaxed);
    run(anchor);

    // 若提交方最后归还 slot，则全部任务已完成，无须恢复锚点。
    // 否则最后完成的子任务通过 _schedule_parent() 恢复 PREEMPTED 锚点。
    if (counter.fetch_sub(1, std::memory_order_acq_rel) != 1) {
        auto n = counter.load(std::memory_order_acquire);

        while (n != completed) {
            if (n != 0) {
                counter.wait(n, std::memory_order_relaxed);
            } else {
                // 子任务已全部完成，等待锚点完成通知并发布最终状态。
                std::this_thread::yield();
            }

            n = counter.load(std::memory_order_acquire);
        }
    }

    anchor._rethrow_exception();
}

inline void Executor::wait_for_all() const noexcept {
    std::size_t n = m_num_topologies.load(std::memory_order_acquire);
    while (n != 0) {
        m_num_topologies.wait(n, std::memory_order_acquire);
        n = m_num_topologies.load(std::memory_order_acquire);
    }
}

inline std::size_t Executor::num_workers() const noexcept {
    return m_workers.size();
}

inline std::size_t Executor::num_waiters() const noexcept {
    return m_notifier.num_waiters();
}

inline std::size_t Executor::num_queues() const noexcept {
    return m_workers.size() + m_shared_stacks.size();
}

inline std::size_t Executor::num_topologies() const noexcept {
    return m_num_topologies.load(std::memory_order_relaxed);
}

inline void Executor::_shutdown() noexcept {
    wait_for_all();

    for (auto& wr : m_workers) {
        // release 发布终止请求；Worker 在调度循环中通过 acquire test() 观察该状态。
        wr.m_terminate.test_and_set(std::memory_order_release);
    }

    m_notifier.notify_all();

    for (auto& w : m_workers) {
        if (w.m_thread.joinable()) {
            w.m_thread.join();
        }
    }
}

// ============================================================================
// Work-Stealing 调度循环
// ============================================================================

inline void Executor::_publish_startup(StartupState state) noexcept {
    TFL_ASSERT(state != StartupState::Starting);
    TFL_ASSERT(m_startup_state.load(std::memory_order_relaxed) == StartupState::Starting);

    m_startup_state.store(state, std::memory_order_release);
    m_startup_state.notify_all();
}

inline void Executor::_spawn(std::size_t num_workers) {
    const std::size_t num_queues = this->num_queues();
    const auto max_steals = static_cast<std::uint32_t>(num_queues * 2);
    const auto max_yields = static_cast<std::uint32_t>(std::size_t{64} * std::bit_width(num_workers));
#if !TFL_USE_WORKER_TLS
    m_tid_to_worker.reserve(num_workers);
#endif

    for (std::size_t id = 0; id < num_workers; ++id) {
        auto& wr = m_workers[id];
        wr.m_id = id;
        wr.m_vtm = (id + 1) % num_queues;
        wr.m_max_steals = max_steals;
        wr.m_max_yields = max_yields;

        wr.m_thread = std::thread([this, &wr, num_queues]() noexcept {
            // acquire 与构造线程的 release 配对，确保所有初始化写入可见。
            m_startup_state.wait(StartupState::Starting, std::memory_order_acquire);

            // 构造失败时未进入 Worker 生命周期，不调用 on_start / on_stop。
            if (m_startup_state.load(std::memory_order_relaxed) != StartupState::Ready) [[unlikely]] {
                return;
            }

#if TFL_USE_WORKER_TLS
            // 在 on_start 之前绑定，允许生命周期钩子获取当前 Worker。
            s_worker_tls = {this, std::addressof(wr)};
#endif
            wr.m_rng.seed(std::hash<std::thread::id>{}(std::this_thread::get_id()), static_cast<std::uint32_t>(num_queues));

            if (m_handler) {
                m_handler->on_start(wr);
            }
            Work* w = nullptr;
            for (;;) {
                while (w) {
                    _invoke(wr, w);
                    w = wr.m_wslq.pop();
                }
                if ((w = _wait_for_work(wr)) == nullptr) [[unlikely]] {
                    break;
                }
            }
            if (m_handler) {
                m_handler->on_stop(wr);
            }
#if TFL_USE_WORKER_TLS
            // 在 on_stop 之后清理，避免线程退出前留下失效的绑定。
            s_worker_tls = {};
#endif
        });

#if !TFL_USE_WORKER_TLS
        m_tid_to_worker.emplace(wr.m_thread.get_id(), std::addressof(wr));
#endif
    }

    // 全部线程句柄、调度参数及线程映射均已初始化，统一放行 Worker。
    _publish_startup(StartupState::Ready);
}

inline Work* Executor::_wait_for_work(Worker& wr) noexcept {
    const std::size_t nw = m_workers.size();
    const std::size_t nb = m_shared_stacks.size();
    const std::size_t id = wr.m_id;

explore:
    std::size_t vtm = wr.m_vtm;
    std::uint32_t num_steals = 0;
    std::uint32_t num_yields = 0;

    // 阶段一、二：
    // 先在 m_max_steals 预算内持续快速窃取；
    // 超过快速窃取预算后进入 steal + yield 阶段；
    // 持续 yield 达到 m_max_yields 后才准备进入阻塞等待。
    for (;;) {
        Work* w = (vtm < nw)
        ? m_workers[vtm].m_wslq.steal()
        : m_shared_stacks[vtm - nw].steal();

        if (w) {
            wr.m_vtm = vtm;
            return w;
        }

        if (++num_steals > wr.m_max_steals) {
            std::this_thread::yield();

            if (++num_yields >= wr.m_max_yields) {
                break;
            }
        }

        if (wr.m_terminate.test(std::memory_order_acquire)) [[unlikely]] {
            return nullptr;
        }

        vtm = wr.m_rng();
    }

    // 阶段三：进入 Notifier 两阶段等待；prepare 后必须重新检查所有可见队列。
    m_notifier.prepare_wait(id);

    // 二次确认：prepare_wait 与 commit_wait 之间可能已有任务入队并 notify；
    // 此处重新扫描共享队列和其他 Worker 本地队列，发现工作则 cancel_wait，
    // 从而避免在已有可执行任务时错误进入休眠。
    for (std::size_t i = 0; i < nb; ++i) {
        if (!m_shared_stacks[i].empty()) {
            m_notifier.cancel_wait(id);
            wr.m_vtm = i + nw;
            goto explore;
        }
    }

    for (std::size_t i = 0; i < id; ++i) {
        if (!m_workers[i].m_wslq.empty()) {
            m_notifier.cancel_wait(id);
            wr.m_vtm = i;
            goto explore;
        }
    }

    for (std::size_t i = id + 1; i < nw; ++i) {
        if (!m_workers[i].m_wslq.empty()) {
            m_notifier.cancel_wait(id);
            wr.m_vtm = i;
            goto explore;
        }
    }

    if (wr.m_terminate.test(std::memory_order_acquire)) [[unlikely]] {
        m_notifier.cancel_wait(id);
        return nullptr;
    }

    m_notifier.commit_wait(id);
    goto explore;
}

TFL_FORCE_INLINE std::size_t Executor::_set_up_graph(Graph& g, Work& parent) noexcept {
    Work** const data = g.m_works.data();
    const std::size_t size = g.m_works.size();
    std::size_t n = 0;
    auto* parent_ptr = std::addressof(parent);
    auto* topology = parent.m_topology;

    constexpr auto exc_mask = Work::Control::EXCEPTION | Work::Control::EXCEPTION_CAUGHT;

    for (std::size_t i = 0; i < size; ++i) {
        Work* w = data[i];
        w->m_parent = parent_ptr;
        w->m_topology = topology;

        // 清除上一轮异常传播位，并利用 fetch_and 返回的旧值判断是否持有异常归档。
        // 只有 EXCEPTION_CAUGHT 节点实际保存 m_exception_ptr；仅带 EXCEPTION 的路径节点
        // 只是传播标记，因此无需额外清理 exception_ptr。
        if (w->m_control.fetch_and(~exc_mask, std::memory_order_relaxed) & Work::Control::EXCEPTION_CAUGHT) [[unlikely]] {
            w->m_exception_ptr = nullptr;
        }

        // 重新计算静态 strong predecessor 数量，并写入 Properties 的 join-weight 低位。
        const std::size_t join_weight = w->_compute_join_weight();
        TFL_ASSERT(join_weight <= Work::Properties::JOIN_WEIGHT_MAX);

        w->m_properties = (w->m_properties & Work::Properties::FLAG_MASK) | static_cast<Work::Properties::type>(join_weight);

        // 初始化所有节点的本轮 join_counter。
        // 包括删除前驱后由非源节点变成的源节点。
        w->m_join_counter.store(join_weight, std::memory_order_relaxed);

        // source 按“零物理入度”判定并原地聚集到 [0, n)。
        // weak predecessor 虽不计入 join weight，但仍是物理前驱，因此存在 weak 前驱的节点
        // 不能作为本轮初始 source。
        if (w->_num_predecessors() == 0) {
            std::swap(data[i], data[n++]);
        }
    }

    return n;
}

TFL_FORCE_INLINE void Executor::_reset_graph_join_counters(Graph& g, std::size_t num_sources) noexcept {
    Work** const data = g.m_works.data();
    const std::size_t size = g.m_works.size();

    TFL_ASSERT(num_sources <= size);

    for (std::size_t i = num_sources; i < size; ++i) {
        Work* const w = data[i];
        const auto join_weight = w->_join_weight();

        if (w->m_join_counter.load(std::memory_order_relaxed) != join_weight) [[unlikely]] {
            w->m_join_counter.store(join_weight, std::memory_order_relaxed);
        }
    }
}

TFL_FORCE_INLINE void Executor::_tear_down_task(Work& w, Worker& wr, Work*& cache) noexcept {
    auto* const parent = w.m_parent;
    const std::size_t sz = w.m_num_successors;
    const auto join_weight = w._join_weight();

    TFL_ASSERT(cache == nullptr);

    // 恢复当前节点下一次激活所需的 strong dependency join 计数。
    //
    // 当前节点本轮被调度执行前，最后一个 strong predecessor 已将
    // join_counter 递减到 0，因此执行阶段可以临时复用该计数器处理
    // Runtime / SubFlow 等动态完成计数。
    //
    // 当前节点完成后必须重新加回静态 join weight，使其重新进入
    // 下一轮依赖等待状态。
    //
    // 必须使用 fetch_add 而不能 store：循环控制流中下一轮 predecessor
    // 可能已经提前到达并递减当前计数，fetch_add 可以保留这些进度。
    //
    // 恢复必须发生在传播后继之前，避免后继沿循环路径重新激活当前节点时，
    // 当前节点的静态 join 状态尚未建立完成。
    if (join_weight != 0) [[likely]] {
        w.m_join_counter.fetch_add(join_weight, std::memory_order_relaxed);
    }

    // 异常路径停止向后传播，当前 w 占用的 parent slot 无后继继承，
    // 因此直接归还给 parent。
    if (w._has_exception()) [[unlikely]] {
        _schedule_parent(parent, wr, cache);
        return;
    }

    // 扫描全部 strong successor：
    //
    // 每个 predecessor 完成时递减 successor 的静态 join_counter；
    // 最后一个 predecessor 观察到旧值为 1，将其递减到 0，
    // 并取得该 successor 本轮的执行权。
    //
    // 第一个 ready successor 直接继承当前 w 已占用的 parent slot，
    // 并通过 cache 接力执行；其余 ready successor 原地聚集到
    // m_edges 前段 [0, num_ready)，随后统一增加 parent slot 并调度。
    std::size_t num_ready = 0;

    for (std::size_t i = 0; i < sz; ++i) {
        Work* const suc = w.m_edges[i];

        TFL_ASSERT(suc->_join_weight() != 0);

        if (suc->m_join_counter.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            if (cache) {
                // 第一个 ready successor 已由 cache 接管，因此当前 ready
                // successor 保存到前段待调度区域。
                std::swap(w.m_edges[i], w.m_edges[num_ready++]);
            } else {
                // 第一个 ready successor 直接继承当前 w 的 parent slot。
                cache = suc;
            }
        }
    }

    // 没有任何 successor ready，当前 w 占用的 parent slot 无人继承，
    // 因此直接归还给 parent。
    if (!cache) {
        _schedule_parent(parent, wr, cache);
        return;
    }

    // cache 已继承当前 w 的 parent slot，因此只需为其余 num_ready 个
    // ready successor 增加额外 parent slot。
    //
    // 必须先增加 parent 计数再发布任务，避免 successor 快速完成，
    // 导致 parent 在完整计数建立之前提前归零。
    if (num_ready != 0) {
        parent->m_join_counter.fetch_add(num_ready, std::memory_order_relaxed);

        if (num_ready == 1) {
            _schedule(wr, w.m_edges[0]);
        } else {
            _schedule(wr, w.m_edges.begin(), num_ready);
        }
    }
}

TFL_FORCE_INLINE void Executor::_tear_down_branch_task(Work& w, Worker& wr, Work*& cache, Work* target) noexcept {
    auto* const parent = w.m_parent;
    const auto join_weight = w._join_weight();

    TFL_ASSERT(cache == nullptr);

    // 恢复当前 Branch 下一次激活所需的静态 join 计数。
    //
    // 使用 fetch_add 保留循环控制流中下一轮 predecessor 已经提前
    // 发生的递减，避免 store 覆盖下一轮到达进度。
    if (join_weight != 0) [[likely]] {
        w.m_join_counter.fetch_add(join_weight, std::memory_order_relaxed);
    }

    // Branch 未选择目标或当前节点发生异常时，不继续向后传播，
    // 当前 w 占用的 parent slot 直接归还。
    if (target == nullptr || w._has_exception()) [[unlikely]] {
        _schedule_parent(parent, wr, cache);
        return;
    }

    TFL_ASSERT(target->_join_weight() != 0);

    // 当前 Branch 作为一个 strong predecessor 完成一次到达。
    //
    // 最后一个 strong predecessor 将 target 的 join_counter 从 1
    // 递减到 0，并取得 target 本轮执行权；target 随后直接继承
    // 当前 w 已占用的 parent slot。
    if (target->m_join_counter.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        cache = target;
        return;
    }

    // target 尚有其他 strong predecessor 未完成，当前 w 无后继可继承
    // parent slot，因此直接归还给 parent。
    _schedule_parent(parent, wr, cache);
}

TFL_FORCE_INLINE void Executor::_tear_down_multi_branch_task(Work& w, Worker& wr, Work*& cache, SmallVector<Work*>& targets) noexcept {
    auto* const parent = w.m_parent;
    const auto join_weight = w._join_weight();

    TFL_ASSERT(cache == nullptr);

    // 恢复当前 MultiBranch 下一次激活所需的静态 join 计数。
    //
    // 使用 fetch_add 保留循环控制流中下一轮 predecessor 已经提前
    // 发生的递减。
    if (join_weight != 0) [[likely]] {
        w.m_join_counter.fetch_add(join_weight, std::memory_order_relaxed);
    }

    // 本次没有选择任何目标或当前节点发生异常时，不继续向后传播。
    if (targets.empty() || w._has_exception()) [[unlikely]] {
        _schedule_parent(parent, wr, cache);
        return;
    }

    // 每个 target 都按照普通 strong dependency 协议完成一次到达：
    //
    // 最后一个 predecessor 将 target 的 join_counter 从 1 递减到 0，
    // 并取得该 target 本轮执行权。
    //
    // 第一个 ready target 继承当前 w 的 parent slot 并进入 cache；
    // 其余 ready target 原地压缩到 targets 前段 [0, num_ready)，
    // 随后统一增加额外 parent slot 并发布。
    std::size_t num_ready = 0;

    for (Work* const target : targets) {
        TFL_ASSERT(target->_join_weight() != 0);

        if (target->m_join_counter.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            if (cache) {
                targets[num_ready++] = target;
            } else {
                cache = target;
            }
        }
    }

    // 没有任何 target ready，当前 w 占用的 parent slot 无人继承。
    if (!cache) {
        _schedule_parent(parent, wr, cache);
        return;
    }

    // cache 已继承当前 w 的 parent slot，因此只需为其余 num_ready 个
    // ready target 增加新的 parent slot。
    //
    // 必须先建立完整 parent 计数，再将任务发布给 Worker。
    if (num_ready != 0) {
        parent->m_join_counter.fetch_add(num_ready, std::memory_order_relaxed);

        if (num_ready == 1) {
            _schedule(wr, targets[0]);
        } else {
            _schedule(wr, targets.begin(), num_ready);
        }
    }
}

TFL_FORCE_INLINE void Executor::_tear_down_jump_task(Work& w, Worker& wr, Work*& cache, Work* target) noexcept {
    auto* const parent = w.m_parent;
    const auto join_weight = w._join_weight();

    TFL_ASSERT(cache == nullptr);

    // 恢复当前 Jump 下一次激活所需的静态 join 计数。
    //
    // Jump 自身仍按照普通 strong dependency 生命周期恢复，
    // 因此这里同样使用 fetch_add 保留下一轮已经提前发生的到达。
    if (join_weight != 0) [[likely]] {
        w.m_join_counter.fetch_add(join_weight, std::memory_order_relaxed);
    }

    // 无目标或当前节点发生异常时不执行跳转，
    // 当前 w 占用的 parent slot 直接归还。
    if (target == nullptr || w._has_exception()) [[unlikely]] {
        _schedule_parent(parent, wr, cache);
        return;
    }

    // Jump 不等待 target 的普通 strong dependency join，而是强制激活 target。
    //
    // 因此需要直接将 target 切换到执行状态，使其 join_counter 为 0；
    // target 本轮执行完成后会由自身 tear-down 恢复下一轮静态 join weight。
    target->m_join_counter.store(0, std::memory_order_relaxed);

    // target 直接继承当前 w 已占用的 parent slot。
    cache = target;
}

TFL_FORCE_INLINE void Executor::_tear_down_multi_jump_task(Work& w, Worker& wr, Work*& cache, SmallVector<Work*>& targets) noexcept {
    auto* const parent = w.m_parent;
    const auto join_weight = w._join_weight();
    std::size_t n = targets.size();

    TFL_ASSERT(cache == nullptr);

    // 恢复当前 MultiJump 下一次激活所需的静态 join 计数。
    //
    // 使用 fetch_add 保留下一轮已经提前发生的 strong predecessor 到达。
    if (join_weight != 0) [[likely]] {
        w.m_join_counter.fetch_add(join_weight, std::memory_order_relaxed);
    }

    // 无目标或当前节点发生异常时不执行跳转，
    // 当前 w 占用的 parent slot 直接归还。
    if (n == 0 || w._has_exception()) [[unlikely]] {
        _schedule_parent(parent, wr, cache);
        return;
    }

    // MultiJump 绕过所有 target 的普通 strong dependency join，
    // 强制将每个 target 切换到执行状态。
    //
    // target 本轮完成后分别由自身 tear-down 恢复下一轮静态 join weight。
    for (Work* const target : targets) {
        target->m_join_counter.store(0, std::memory_order_relaxed);
    }

    // 最后一个 target 继承当前 w 已占用的 parent slot，
    // 并通过 cache 接力执行。
    cache = targets[--n];

    // 其余 n 个 target 无法共享当前 slot，因此每个 target
    // 分别占用一个新的 parent slot。
    //
    // 必须先增加 parent 计数，再发布任务，避免 target 快速完成后
    // parent 在计数尚未建立完整时提前归零。
    if (n != 0) {
        parent->m_join_counter.fetch_add(n, std::memory_order_relaxed);

        if (n == 1) {
            _schedule(wr, targets[0]);
        } else {
            _schedule(wr, targets.begin(), n);
        }
    }
}

/// @brief 完成 SilentAsync 异步任务，立即销毁 Work，并结束所属父 slot 或顶层 topology。
///
/// SilentAsync 不向调用方暴露结果句柄，因此执行完成后不需要为外部观察者保留 Work。
/// 函数先缓存 parent，再销毁当前节点；之后若存在 parent 则归还一个 join slot，
/// 否则递减 Executor 的顶层 topology 计数。
TFL_FORCE_INLINE void Executor::_tear_down_silent_async_task(Work& w, Worker& wr, Work*& cache) noexcept {
    Work* const parent = w.m_parent;

    // parent 已提前保存；SilentAsync 没有外部强引用，当前执行结束后即可立即回收 Work。
    destroy_work(std::addressof(w));

    if (parent) {
        _schedule_parent(parent, wr, cache);
    } else {
        _decrement_topology();
    }
}

TFL_FORCE_INLINE void Executor::_tear_down_async_task(Work& w, Worker& wr, Work*& cache) noexcept {
    Topology* const topology = w.m_topology;
    Work* const parent = w.m_parent;
    auto& control = topology->m_control;

    auto current = control.load(std::memory_order_acquire);

    // 只能从未锁定的 Running 状态进入 Finished。
    //
    // 如果 Work::_register_async_dependencies 正持有 LOCKED，CAS 会失败并把实际控制值
    // 写回 current；下一轮清除 expected 中的 LOCKED 后继续等待解锁。
    for (;;) {
        current &= ~Topology::Control::LOCKED;

        TFL_ASSERT(Topology::Control::status(current) == Topology::Control::Status::Running);

        const auto finished = Topology::Control::set_status(current, Topology::Control::Status::Finished);

        if (control.compare_exchange_weak(current,
                                          finished,
                                          std::memory_order_acq_rel,
                                          std::memory_order_acquire)) {
            break;
        }
    }

    // Finished 已通过成功 CAS 的 release 部分发布；此后唤醒等待当前 Topology 的线程。
    control.notify_all();

    // 成功发布 Finished 后，Work::_register_async_dependencies() 会直接把该前驱视为已完成，
    // 因而不会再向当前 Work 追加动态后继；此刻动态后继前缀已经冻结。
    const std::size_t num_successors = w.m_num_successors;

    for (std::size_t i = 0; i < num_successors; ++i) {
        Work* const successor = w.m_edges[i];

        if (successor->m_join_counter.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            Executor& executor = successor->m_topology->m_executor;
            if (std::addressof(executor) == this) {
                if (cache) {
                    _schedule(wr, successor);
                } else {
                    cache = successor;
                }
            } else {
                executor._schedule(successor);
            }
        }
    }

    // 释放本次执行持有的一份强引用；若没有外部 AsyncTask 句柄继续持有，
    // 当前线程可能成为最后一个引用释放者并立即销毁 Work。
    if (topology->_decrement_ref()) {
        destroy_work(std::addressof(w));
    }

    // 上一步可能已经销毁 w，因此从这里开始禁止再次访问 w，只使用提前缓存的 parent。
    if (parent) {
        _schedule_parent(parent, wr, cache);
    } else {
        _decrement_topology();
    }
}

inline void Executor::_push_shared(Work* work) noexcept {
    std::size_t const size = m_shared_stacks.size();
    std::size_t const index = detail::mulhi64(reinterpret_cast<std::uintptr_t>(work) * 11400714819323198485ULL, size);

    m_shared_stacks[index].push(work);
}

template <std::random_access_iterator Iterator>
    requires std::same_as<std::remove_cvref_t<std::iter_reference_t<Iterator>>, Work*>
inline void Executor::_push_shared(Iterator first, std::size_t n) noexcept {
    TFL_ASSERT(n != 0);

    std::size_t const size = m_shared_stacks.size();

    if (n <= size) {
        std::size_t index = detail::mulhi64(reinterpret_cast<std::uintptr_t>(first[0]) * 11400714819323198485ULL, size);

        for (std::size_t i = 0; i < n; ++i) {
            m_shared_stacks[index].push(first[i]);

            if (++index == size) {
                index = 0;
            }
        }

        return;
    }

    std::size_t const base = n / size;
    std::size_t const extra = n - base * size;
    Iterator current = first;

    for (std::size_t i = extra; i < size; ++i) {
        m_shared_stacks[i].push(current, base);
        current += static_cast<std::iter_difference_t<Iterator>>(base);
    }

    for (std::size_t i = 0; i < extra; ++i) {
        m_shared_stacks[i].push(current, base + 1);
        current += static_cast<std::iter_difference_t<Iterator>>(base + 1);
    }
}

inline void Executor::_push_shared(Work* first, Work* last, std::size_t n) noexcept {
    TFL_ASSERT(first);
    TFL_ASSERT(last);
    TFL_ASSERT(n != 0);
    TFL_ASSERT(last->m_next == nullptr);

    std::size_t const size = m_shared_stacks.size();

    if (n <= size) {
        std::size_t index = detail::mulhi64(reinterpret_cast<std::uintptr_t>(first) * 11400714819323198485ULL, size);
        Work* current = first;

        for (std::size_t i = 0; i < n; ++i) {
            Work* const next = current->m_next;
            current->m_next = nullptr;

            m_shared_stacks[index].push(current);

            current = next;

            if (++index == size) {
                index = 0;
            }
        }

        TFL_ASSERT(current == nullptr);
        return;
    }

    std::size_t const base = n / size;
    std::size_t const extra = n - base * size;
    Work* current = first;

    if (extra == 0) {
        for (std::size_t i = 0; i + 1 < size; ++i) {
            Work* const head = current;
            Work* tail = head;

            for (std::size_t j = 1; j < base; ++j) {
                tail = tail->m_next;
            }

            current = tail->m_next;
            tail->m_next = nullptr;

            m_shared_stacks[i].push(head, tail, base);
        }

        m_shared_stacks[size - 1].push(current, last, base);
        return;
    }

    for (std::size_t i = extra; i < size; ++i) {
        Work* const head = current;
        Work* tail = head;

        for (std::size_t j = 1; j < base; ++j) {
            tail = tail->m_next;
        }

        current = tail->m_next;
        tail->m_next = nullptr;

        m_shared_stacks[i].push(head, tail, base);
    }

    for (std::size_t i = 0; i + 1 < extra; ++i) {
        Work* const head = current;
        Work* tail = head;

        for (std::size_t j = 1; j < base + 1; ++j) {
            tail = tail->m_next;
        }

        current = tail->m_next;
        tail->m_next = nullptr;

        m_shared_stacks[i].push(head, tail, base + 1);
    }

    m_shared_stacks[extra - 1].push(current, last, base + 1);
}

// ============================================================================
// 任务调度入口
// ============================================================================

template <std::random_access_iterator Iterator>
    requires std::same_as<std::remove_cvref_t<std::iter_reference_t<Iterator>>, Work*>
inline void Executor::_schedule(Worker& wr, Iterator first, std::size_t n) noexcept {
    wr.m_wslq.push(first, n, [this](Iterator remaining, std::size_t count) noexcept {
        _push_shared(remaining, count);
    });

    m_notifier.notify_n(n);
}

template <std::random_access_iterator Iterator>
    requires std::same_as<std::remove_cvref_t<std::iter_reference_t<Iterator>>, Work*>
inline void Executor::_schedule(Iterator first, std::size_t n) noexcept {
    _push_shared(first, n);
    m_notifier.notify_n(n);
}

inline void Executor::_schedule(Worker& wr, Work* work) noexcept {
    wr.m_wslq.push(work, [this](Work* overflow) noexcept {
        _push_shared(overflow);
    });

    m_notifier.notify_one();
}

inline void Executor::_schedule(Work* work) noexcept {
    _push_shared(work);
    m_notifier.notify_one();
}

inline void Executor::_schedule(Work* first, Work* last, std::size_t n) noexcept {
    _push_shared(first, last, n);
    m_notifier.notify_n(n);
}

inline void Executor::_schedule_parent(Work* parent, Worker& wr, Work*& cache) noexcept {
    const bool preempted = parent->m_properties & Work::Properties::PREEMPTED;
    if (parent->m_join_counter.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        if (preempted) {
            if (cache) {
                _schedule(wr, cache);
            }
            cache = parent;
        }
    }
}

inline void Executor::_schedule_from_semaphore(Worker& wr, Work* work) noexcept {
    while (work) {
        Work* const current = work;
        work = current->m_next;
        current->m_next = nullptr;

        TFL_ASSERT(current->m_topology);

        Executor& executor = current->m_topology->m_executor;
        if (std::addressof(executor) == this) [[likely]] {
            _schedule(wr, current);
        } else {
            executor._schedule(current);
        }
    }
}

inline void Executor::_dispatch(Work* work) noexcept {
    if (Worker* worker = _this_worker()) {
        _schedule(*worker, work);
    } else {
        _schedule(work);
    }
}

// ============================================================================
// 协作式等待
// ============================================================================
template <predicate Pred>
inline void Executor::_cowait_until(Worker& wr, Pred&& pred) noexcept(std::is_nothrow_invocable_v<Pred&>) {
    const std::size_t nw = m_workers.size();

    while (!std::invoke(pred)) {
        if (auto* w = wr.m_wslq.pop()) [[likely]] {
            _invoke(wr, w);
            continue;
        }

        std::size_t vtm = wr.m_vtm;
        std::uint32_t num_steals = 0;
        std::uint32_t num_yields = 0;

        while (!std::invoke(pred)) {
            Work* w = (vtm < nw) ? m_workers[vtm].m_wslq.steal() : m_shared_stacks[vtm - nw].steal();

            if (w) [[likely]] {
                wr.m_vtm = vtm;
                _invoke(wr, w);
                break;
            }

            if (++num_steals > wr.m_max_steals) [[unlikely]] {
                std::this_thread::yield();

                if (++num_yields >= wr.m_max_yields) [[unlikely]] {
                    break;
                }
            }

            vtm = wr.m_rng();
        }
    }
}

// ============================================================================
// 拓扑计数管理
// ============================================================================

inline void Executor::_increment_topology() noexcept {
    m_num_topologies.fetch_add(1, std::memory_order_relaxed);
}

inline void Executor::_decrement_topology() noexcept {
    if (m_num_topologies.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        m_num_topologies.notify_all();
    }
}

#if TFL_USE_WORKER_TLS
// 旧版 Clang 协程在挂起/恢复之间可能错误缓存 TLS 地址；此时禁用内联。
// 参见 LLVM #63022。
TFL_CLANG_TLS_NOINLINE
#endif
    inline Worker* Executor::_this_worker() noexcept {
#if TFL_USE_WORKER_TLS
    return s_worker_tls.executor == this ? s_worker_tls.worker : nullptr;
#else
    auto itr = m_tid_to_worker.find(std::this_thread::get_id());
    return itr == m_tid_to_worker.end() ? nullptr : itr->second;
#endif
}

TFL_FORCE_INLINE void Executor::_invoke(Worker& wr, Work* w) noexcept {
    do {
        Work* cache{nullptr};
        w->invoke(wr, *this, cache);
        w = cache;
    } while (w);
}

} // namespace tfl
