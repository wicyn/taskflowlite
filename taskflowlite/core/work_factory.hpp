/// @file work_factory.hpp
/// @brief Work 节点工厂函数族。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>

#include "work_factory_fwd.hpp"
#include "work_invokers.hpp"

namespace tfl {

// ============================================================================
// Graph 内同步节点
// ============================================================================

/// @brief 创建不执行用户 callable 的静态占位节点。
///
/// 节点参与普通静态图依赖传播和 join 计数，但不执行用户 callable。
///
/// @param graph 节点所属物理 Graph。
/// @return 创建完成的 Work。
[[nodiscard]] inline Work* make_placeholder(const Graph* graph) {
    return tfl::create<Work>(
        std::in_place_type<PlaceholderInvoker>,
        graph
        );
}

/// @brief 创建普通 callable 静态任务节点。
///
/// @tparam F callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param func 用户 callable。
/// @return 创建完成的 Work。
template <typename F>
    requires (basic_invocable<F> && capturable<F>)
[[nodiscard]] Work* make_basic(const Graph* graph, F&& func) {
    using Invoker = BasicInvoker<std::decay_t<F>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::forward<F>(func)
        );
}

/// @brief 创建选择单个后继的条件分支节点。
///
/// callable 返回单个后继索引，节点完成后仅激活对应后继。
///
/// @tparam F callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param func 条件 callable。
/// @return 创建完成的 Work。
template <typename F>
    requires (branch_invocable<F> && capturable<F>)
[[nodiscard]] Work* make_branch(const Graph* graph, F&& func) {
    using Invoker = BranchInvoker<std::decay_t<F>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::forward<F>(func)
        );
}

/// @brief 创建可选择多个后继的条件分支节点。
///
/// callable 返回多个后继索引，节点完成后激活对应后继集合。
///
/// @tparam F callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param func 条件 callable。
/// @return 创建完成的 Work。
template <typename F>
    requires (multi_branch_invocable<F> && capturable<F>)
[[nodiscard]] Work* make_multi_branch(const Graph* graph, F&& func) {
    using Invoker = MultiBranchInvoker<std::decay_t<F>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::forward<F>(func)
        );
}

/// @brief 创建选择单个后继位置的强制跳转节点。
///
/// Jump 不参与普通 JOIN 语义，由 callable 返回值直接选择跳转目标。
///
/// @tparam F callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param func 跳转 callable。
/// @return 创建完成的 Work。
template <typename F>
    requires (jump_invocable<F> && capturable<F>)
[[nodiscard]] Work* make_jump(const Graph* graph, F&& func) {
    using Invoker = JumpInvoker<std::decay_t<F>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::forward<F>(func)
        );
}

/// @brief 创建可选择多个后继位置的强制跳转节点。
///
/// MultiJump 不参与普通 JOIN 语义，由 callable 返回多个跳转目标。
///
/// @tparam F callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param func 跳转 callable。
/// @return 创建完成的 Work。
template <typename F>
    requires (multi_jump_invocable<F> && capturable<F>)
[[nodiscard]] Work* make_multi_jump(const Graph* graph, F&& func) {
    using Invoker = MultiJumpInvoker<std::decay_t<F>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::forward<F>(func)
        );
}

/// @brief 创建执行时注入 Runtime 上下文的静态任务节点。
///
/// @tparam F callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param func Runtime callable。
/// @return 创建完成的 Work。
template <typename F>
    requires (runtime_invocable<F> && capturable<F>)
[[nodiscard]] Work* make_runtime(const Graph* graph, F&& func) {
    using Invoker = RuntimeInvoker<std::decay_t<F>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::forward<F>(func)
        );
}

/// @brief 创建执行时注入 SubFlow 动态构建器的静态任务节点。
///
/// @tparam F callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param func SubFlow callable。
/// @return 创建完成的 Work。
template <typename F>
    requires (subflow_invocable<F> && capturable<F>)
[[nodiscard]] Work* make_subflow(const Graph* graph, F&& func) {
    using Invoker = SubFlowInvoker<std::decay_t<F>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::forward<F>(func)
        );
}

/// @brief 创建 Coroutine 静态任务节点。
///
/// callable 返回 CoroTask<R>，在执行时注入 Coro 上下文。
///
/// @tparam F callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param func Coroutine callable。
/// @return 创建完成的 Work。
template <typename F>
    requires (coro_invocable<F> && capturable<F>)
[[nodiscard]] Work* make_coro(const Graph* graph, F&& func) {
    using Invoker = CoroInvoker<std::decay_t<F>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::forward<F>(func)
        );
}

/// @brief 创建循环执行指定子图的静态 Module 节点。
///
/// Graph holder 按 captured_t 规则保存（左值借用、右值拥有），predicate 决定是否终止后续迭代。
///
/// @tparam Gh Graph holder 类型。
/// @tparam P 子图终止谓词类型。
/// @param graph 节点所属物理 Graph。
/// @param graph_holder 被执行的子图持有对象。
/// @param pred 迭代终止谓词。
/// @return 创建完成的 Work。
template <mutable_graph_holder Gh, module_predicate P>
    requires capturable<P>
[[nodiscard]] Work* make_module(const Graph* graph, Gh&& graph_holder, P&& pred) {
    using Invoker = ModuleInvoker<detail::captured_t<Gh>, std::decay_t<P>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::forward<Gh>(graph_holder),
        std::forward<P>(pred)
        );
}

/// @brief 原地构造指定类型的 callable，并创建普通静态任务节点。
///
/// @tparam F 节点实际保存的 callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param args 完美转发给 F 构造函数的参数。
/// @return 创建完成的 Work 和内部 callable 引用。
/// @note 不创建 F 临时对象，不要求 F 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename F, typename... Args>
    requires (std::same_as<F, std::decay_t<F>> && basic_invocable<F> && std::constructible_from<F, Args&&...>)
[[nodiscard]] std::pair<Work*, F&> make_basic_object(const Graph* graph, Args&&... args) {
    using Invoker = BasicInvoker<F>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::in_place,
        std::forward<Args>(args)...
        );

    return {work, work->template target<Invoker>().object()};
}

/// @brief 原地构造指定类型的 callable，并创建单目标条件分支节点。
///
/// @tparam F 节点实际保存的 callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param args 完美转发给 F 构造函数的参数。
/// @return 创建完成的 Work 和内部 callable 引用。
/// @note 不创建 F 临时对象，不要求 F 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename F, typename... Args>
    requires (std::same_as<F, std::decay_t<F>> && branch_invocable<F> && std::constructible_from<F, Args&&...>)
[[nodiscard]] std::pair<Work*, F&> make_branch_object(const Graph* graph, Args&&... args) {
    using Invoker = BranchInvoker<F>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::in_place,
        std::forward<Args>(args)...
        );

    return {work, work->template target<Invoker>().object()};
}

/// @brief 原地构造指定类型的 callable，并创建多目标条件分支节点。
///
/// @tparam F 节点实际保存的 callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param args 完美转发给 F 构造函数的参数。
/// @return 创建完成的 Work 和内部 callable 引用。
/// @note 不创建 F 临时对象，不要求 F 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename F, typename... Args>
    requires (std::same_as<F, std::decay_t<F>> && multi_branch_invocable<F> && std::constructible_from<F, Args&&...>)
[[nodiscard]] std::pair<Work*, F&> make_multi_branch_object(const Graph* graph, Args&&... args) {
    using Invoker = MultiBranchInvoker<F>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::in_place,
        std::forward<Args>(args)...
        );

    return {work, work->template target<Invoker>().object()};
}

/// @brief 原地构造指定类型的 callable，并创建单目标强制跳转节点。
///
/// @tparam F 节点实际保存的 callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param args 完美转发给 F 构造函数的参数。
/// @return 创建完成的 Work 和内部 callable 引用。
/// @note 不创建 F 临时对象，不要求 F 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename F, typename... Args>
    requires (std::same_as<F, std::decay_t<F>> && jump_invocable<F> && std::constructible_from<F, Args&&...>)
[[nodiscard]] std::pair<Work*, F&> make_jump_object(const Graph* graph, Args&&... args) {
    using Invoker = JumpInvoker<F>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::in_place,
        std::forward<Args>(args)...
        );

    return {work, work->template target<Invoker>().object()};
}


/// @brief 原地构造指定类型的 callable，并创建多目标强制跳转节点。
///
/// @tparam F 节点实际保存的 callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param args 完美转发给 F 构造函数的参数。
/// @return 创建完成的 Work 和内部 callable 引用。
/// @note 不创建 F 临时对象，不要求 F 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename F, typename... Args>
    requires (std::same_as<F, std::decay_t<F>> && multi_jump_invocable<F> && std::constructible_from<F, Args&&...>)
[[nodiscard]] std::pair<Work*, F&> make_multi_jump_object(const Graph* graph, Args&&... args) {
    using Invoker = MultiJumpInvoker<F>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::in_place,
        std::forward<Args>(args)...
        );

    return {work, work->template target<Invoker>().object()};
}

/// @brief 原地构造指定类型的 callable，并创建 Runtime 静态任务节点。
///
/// @tparam F 节点实际保存的 callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param args 完美转发给 F 构造函数的参数。
/// @return 创建完成的 Work 和内部 callable 引用。
/// @note 不创建 F 临时对象，不要求 F 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename F, typename... Args>
    requires (std::same_as<F, std::decay_t<F>> && runtime_invocable<F> && std::constructible_from<F, Args&&...>)
[[nodiscard]] std::pair<Work*, F&> make_runtime_object(const Graph* graph, Args&&... args) {
    using Invoker = RuntimeInvoker<F>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::in_place,
        std::forward<Args>(args)...
        );

    return {work, work->template target<Invoker>().object()};
}

/// @brief 原地构造指定类型的 callable，并创建 SubFlow 静态任务节点。
///
/// @tparam F 节点实际保存的 callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param args 完美转发给 F 构造函数的参数。
/// @return 创建完成的 Work 和内部 callable 引用。
/// @note 不创建 F 临时对象，不要求 F 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename F, typename... Args>
    requires (std::same_as<F, std::decay_t<F>> && subflow_invocable<F> && std::constructible_from<F, Args&&...>)
[[nodiscard]] std::pair<Work*, F&> make_subflow_object(const Graph* graph, Args&&... args) {
    using Invoker = SubFlowInvoker<F>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::in_place,
        std::forward<Args>(args)...
        );

    return {work, work->template target<Invoker>().object()};
}

/// @brief 原地构造 Coroutine callable，并创建静态任务节点。
///
/// @tparam F 节点实际保存的 callable 类型。
/// @param graph 节点所属物理 Graph。
/// @param args 完美转发给 F 构造函数的参数。
/// @return 创建完成的 Work 和内部 callable 引用。
/// @note 不创建 F 临时对象，不要求 F 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename F, typename... Args>
    requires (std::same_as<F, std::decay_t<F>> && coro_invocable<F> && std::constructible_from<F, Args&&...>)
[[nodiscard]] std::pair<Work*, F&> make_coro_object(const Graph* graph, Args&&... args) {
    using Invoker = CoroInvoker<F>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::in_place,
        std::forward<Args>(args)...
        );

    return {work, work->template target<Invoker>().object()};
}

/// @brief 原地构造子图持有者，并创建循环执行指定子图的静态 Module 节点。
///
/// @tparam Gh 节点实际保存的 Graph holder 类型。
/// @tparam P 子图终止谓词类型。
/// @tparam Args Graph holder 构造参数类型包。
/// @param graph 节点所属物理 Graph。
/// @param pred 迭代终止谓词。
/// @param args 完美转发给 Gh 构造函数的参数。
/// @return 创建完成的 Work 和内部 Graph holder 引用。
/// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename Gh, module_predicate P, typename... Args>
    requires (std::same_as<Gh, std::decay_t<Gh>> && mutable_graph_holder<Gh> && capturable<P> && std::constructible_from<Gh, Args&&...>)
[[nodiscard]] std::pair<Work*, Gh&> make_module_object(const Graph* graph, P&& pred, Args&&... args) {
    using Invoker = ModuleInvoker<Gh, std::decay_t<P>>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        graph,
        std::in_place,
        std::forward<P>(pred),
        std::forward<Args>(args)...
        );

    return {work, work->template target<Invoker>().object()};
}

// ============================================================================
// SilentAsync 异步节点
// ============================================================================

/// @brief 创建 fire-and-forget 普通异步任务。
///
/// SilentAsync 节点使用隐式归档锚点，不向调用方暴露 ResultSlot。
///
/// @tparam F callable 类型。
/// @param parent 父 Work；根级异步任务允许为空。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定。
/// @param parent_topology 新任务 Topology 的父 Topology；传 nullptr 表示独立停止域。
/// @param func 用户 callable。
/// @return 创建完成的 Work。
template <typename F>
    requires (basic_invocable<F> && capturable<F>)
[[nodiscard]] Work* make_silent_async_basic(Work* parent, Executor& executor, Topology* parent_topology, F&& func) {
    using Invoker = SilentAsyncBasicInvoker<std::decay_t<F>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        parent,
        executor,
        parent_topology,
        std::forward<F>(func)
        );
}

/// @brief 创建 fire-and-forget Runtime 异步任务。
///
/// @tparam F callable 类型。
/// @param parent 父 Work；根级异步任务允许为空。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定。
/// @param parent_topology 新任务 Topology 的父 Topology；传 nullptr 表示独立停止域。
/// @param func Runtime callable。
/// @return 创建完成的 Work。
template <typename F>
    requires (runtime_invocable<F> && capturable<F>)
[[nodiscard]] Work* make_silent_async_runtime(Work* parent, Executor& executor, Topology* parent_topology, F&& func) {
    using Invoker = SilentAsyncRuntimeInvoker<std::decay_t<F>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        parent,
        executor,
        parent_topology,
        std::forward<F>(func)
        );
}

/// @brief 创建 fire-and-forget SubFlow 异步任务。
///
/// @tparam F callable 类型。
/// @param parent 父 Work；根级异步任务允许为空。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定。
/// @param parent_topology 新任务 Topology 的父 Topology；传 nullptr 表示独立停止域。
/// @param func SubFlow callable。
/// @return 创建完成的 Work。
template <typename F>
    requires (subflow_invocable<F> && capturable<F>)
[[nodiscard]] Work* make_silent_async_subflow(Work* parent, Executor& executor, Topology* parent_topology, F&& func) {
    using Invoker = SilentAsyncSubFlowInvoker<std::decay_t<F>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        parent,
        executor,
        parent_topology,
        std::forward<F>(func)
        );
}

/// @brief 创建没有外部结果句柄的 Coroutine SilentAsync Work。
///
/// @tparam F Coroutine callable 类型。
/// @param parent 父 Work；根级异步任务允许为空。
/// @param executor 当前任务所属 Executor。
/// @param parent_topology 新任务 Topology 的父 Topology。
/// @param func Coroutine callable。
/// @return 创建完成的 Work。
template <typename F>
    requires (coro_invocable<F> && capturable<F>)
[[nodiscard]] Work* make_silent_async_coro(Work* parent, Executor& executor, Topology* parent_topology, F&& func) {
    using Invoker = SilentAsyncCoroInvoker<std::decay_t<F>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        parent,
        executor,
        parent_topology,
        std::forward<F>(func)
        );
}

/// @brief 创建 fire-and-forget Module 异步任务。
///
/// @tparam Gh Graph holder 类型。
/// @tparam P 子图终止谓词类型。
/// @tparam C callback 类型。
/// @param parent 父 Work；根级异步任务允许为空。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定。
/// @param parent_topology 新任务 Topology 的父 Topology；传 nullptr 表示独立停止域。
/// @param graph_holder 被执行的子图持有对象。
/// @param pred 迭代终止谓词。
/// @param callback 完成回调。
/// @return 创建完成的 Work。
template <mutable_graph_holder Gh, module_predicate P, callback C>
    requires capturable<P, C>
[[nodiscard]] Work* make_silent_async_module(Work* parent, Executor& executor, Topology* parent_topology, Gh&& graph_holder, P&& pred, C&& callback) {
    using Invoker = SilentAsyncModuleInvoker<detail::captured_t<Gh>, std::decay_t<P>, std::decay_t<C>>;

    return tfl::create<Work>(
        std::in_place_type<Invoker>,
        parent,
        executor,
        parent_topology,
        std::forward<Gh>(graph_holder),
        std::forward<P>(pred),
        std::forward<C>(callback)
        );
}

// ============================================================================
// Async 异步节点
// ============================================================================

/// @brief 创建带结果槽的普通 Async 异步任务。
///
/// Async 节点建立显式归档锚点，并返回 Work 与 ResultSlot。
///
/// @tparam F callable 类型。
/// @param parent 父 Work；根级异步任务允许为空。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定。
/// @param parent_topology 新任务 Topology 的父 Topology；传 nullptr 表示独立停止域。
/// @param func 用户 callable。
/// @return 创建完成的 Work 和 ResultSlot。
template <typename F>
    requires (basic_invocable<F> && capturable<F>)
[[nodiscard]] std::pair<Work*, ResultSlot<basic_return_t<F>>*> make_async_basic(Work* parent, Executor& executor, Topology* parent_topology, F&& func) {
    using Invoker = AsyncBasicInvoker<std::decay_t<F>>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        parent,
        executor,
        parent_topology,
        std::forward<F>(func)
        );

    return {work, work->template target<Invoker>().get_result_slot()};
}

/// @brief 创建带结果槽的 Runtime Async 异步任务。
///
/// @tparam F callable 类型。
/// @param parent 父 Work；根级异步任务允许为空。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定。
/// @param parent_topology 新任务 Topology 的父 Topology；传 nullptr 表示独立停止域。
/// @param func Runtime callable。
/// @return 创建完成的 Work 和 ResultSlot。
template <typename F>
    requires (runtime_invocable<F> && capturable<F>)
[[nodiscard]] std::pair<Work*, ResultSlot<runtime_return_t<F>>*> make_async_runtime(Work* parent, Executor& executor, Topology* parent_topology, F&& func) {
    using Invoker = AsyncRuntimeInvoker<std::decay_t<F>>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        parent,
        executor,
        parent_topology,
        std::forward<F>(func)
        );

    return {work, work->template target<Invoker>().get_result_slot()};
}

/// @brief 创建带结果槽的 SubFlow Async 异步任务。
///
/// @tparam F callable 类型。
/// @param parent 父 Work；根级异步任务允许为空。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定。
/// @param parent_topology 新任务 Topology 的父 Topology；传 nullptr 表示独立停止域。
/// @param func SubFlow callable。
/// @return 创建完成的 Work 和 ResultSlot。
template <typename F>
    requires (subflow_invocable<F> && capturable<F>)
[[nodiscard]] std::pair<Work*, ResultSlot<subflow_return_t<F>>*> make_async_subflow(Work* parent, Executor& executor, Topology* parent_topology, F&& func) {
    using Invoker = AsyncSubFlowInvoker<std::decay_t<F>>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        parent,
        executor,
        parent_topology,
        std::forward<F>(func)
        );

    return {work, work->template target<Invoker>().get_result_slot()};
}

/// @brief 创建带 Coroutine 结果槽的 Async 异步任务。
///
/// @tparam F Coroutine callable 类型。
/// @param parent 父 Work；根级异步任务允许为空。
/// @param executor 当前任务所属 Executor。
/// @param parent_topology 新任务 Topology 的父 Topology。
/// @param func Coroutine callable。
/// @return 创建完成的 Work 和 ResultSlot。
template <typename F>
    requires (coro_invocable<F> && capturable<F>)
[[nodiscard]] std::pair<Work*, ResultSlot<coro_result_t<F>>*> make_async_coro(Work* parent, Executor& executor, Topology* parent_topology, F&& func) {
    using Invoker = AsyncCoroInvoker<std::decay_t<F>>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        parent,
        executor,
        parent_topology,
        std::forward<F>(func)
        );

    return {work, work->template target<Invoker>().get_result_slot()};
}

/// @brief 创建带完成结果槽的 Module Async 异步任务。
///
/// Module 没有值结果，使用 `ResultSlot<void>` 表示任务完成状态。
///
/// @tparam Gh Graph holder 类型。
/// @tparam P 子图终止谓词类型。
/// @tparam C callback 类型。
/// @param parent 父 Work；根级异步任务允许为空。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定。
/// @param parent_topology 新任务 Topology 的父 Topology；传 nullptr 表示独立停止域。
/// @param graph_holder 被执行的子图持有对象。
/// @param pred 迭代终止谓词。
/// @param callback 完成回调。
/// @return 创建完成的 Work 和 ResultSlot<void>。
template <mutable_graph_holder Gh, module_predicate P, callback C>
    requires capturable<P, C>
[[nodiscard]] std::pair<Work*, ResultSlot<void>*> make_async_module(Work* parent, Executor& executor, Topology* parent_topology, Gh&& graph_holder, P&& pred, C&& callback) {
    using Invoker = AsyncModuleInvoker<detail::captured_t<Gh>, std::decay_t<P>, std::decay_t<C>>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        parent,
        executor,
        parent_topology,
        std::forward<Gh>(graph_holder),
        std::forward<P>(pred),
        std::forward<C>(callback)
        );

    return {work, work->template target<Invoker>().get_result_slot()};
}

// ============================================================================
// AsyncTask 异步节点
// ============================================================================

/// @brief 创建已绑定执行器、尚未启动的普通 AsyncTask 异步任务。
///
/// AsyncTask 节点在构造阶段创建独立 Topology 和结果槽，并绑定 Executor。
/// 父 Work 与父 Topology 初始为空。
///
/// @tparam F callable 类型。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定，绑定后不可更换。
/// @param func 用户 callable。
/// @return 创建完成的 Work 和 ResultSlot。
/// @note 本函数只创建节点，不启动任务。
template <typename F>
    requires (basic_invocable<F> && capturable<F>)
[[nodiscard]] std::pair<Work*, ResultSlot<basic_return_t<F>>*> make_async_task_basic(Executor& executor, F&& func) {
    using Invoker = AsyncTaskBasicInvoker<std::decay_t<F>>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        static_cast<Work*>(nullptr),
        executor,
        std::forward<F>(func)
        );

    return {work, work->template target<Invoker>().get_result_slot()};
}

/// @brief 创建已绑定执行器、尚未启动的 Runtime AsyncTask 异步任务。
///
/// @tparam F callable 类型。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定，绑定后不可更换。
/// @param func Runtime callable。
/// @return 创建完成的 Work 和 ResultSlot。
/// @note 本函数只创建节点，不启动任务。
template <typename F>
    requires (runtime_invocable<F> && capturable<F>)
[[nodiscard]] std::pair<Work*, ResultSlot<runtime_return_t<F>>*> make_async_task_runtime(Executor& executor, F&& func) {
    using Invoker = AsyncTaskRuntimeInvoker<std::decay_t<F>>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        static_cast<Work*>(nullptr),
        executor,
        std::forward<F>(func)
        );

    return {work, work->template target<Invoker>().get_result_slot()};
}

/// @brief 创建已绑定执行器、尚未启动的 SubFlow AsyncTask 异步任务。
///
/// @tparam F callable 类型。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定，绑定后不可更换。
/// @param func SubFlow callable。
/// @return 创建完成的 Work 和 ResultSlot。
/// @note 本函数只创建节点，不启动任务。
template <typename F>
    requires (subflow_invocable<F> && capturable<F>)
[[nodiscard]] std::pair<Work*, ResultSlot<subflow_return_t<F>>*> make_async_task_subflow(Executor& executor, F&& func) {
    using Invoker = AsyncTaskSubFlowInvoker<std::decay_t<F>>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        static_cast<Work*>(nullptr),
        executor,
        std::forward<F>(func)
        );

    return {work, work->template target<Invoker>().get_result_slot()};
}

/// @brief 创建已绑定执行器、尚未启动的 Coroutine AsyncTask Work。
///
/// @tparam F Coroutine callable 类型。
/// @param executor 当前任务所属 Executor。
/// @param func Coroutine callable。
/// @return 创建完成的 Work 和 ResultSlot。
/// @note 本函数只创建节点，不启动任务。
template <typename F>
    requires (coro_invocable<F> && capturable<F>)
[[nodiscard]] std::pair<Work*, ResultSlot<coro_result_t<F>>*> make_async_task_coro(Executor& executor, F&& func) {
    using Invoker = AsyncTaskCoroInvoker<std::decay_t<F>>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        static_cast<Work*>(nullptr),
        executor,
        std::forward<F>(func)
        );

    return {work, work->template target<Invoker>().get_result_slot()};
}

/// @brief 创建已绑定执行器、尚未启动的 Module AsyncTask 异步任务。
///
/// Module 没有值结果，使用 `ResultSlot<void>` 表示完成状态。
///
/// @tparam Gh Graph holder 类型。
/// @tparam P 子图终止谓词类型。
/// @tparam C callback 类型。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定，绑定后不可更换。
/// @param graph_holder 被执行的子图持有对象。
/// @param pred 迭代终止谓词。
/// @param callback 完成回调。
/// @return 创建完成的 Work 和 ResultSlot<void>。
/// @note 本函数只创建节点，不启动任务。
template <mutable_graph_holder Gh, module_predicate P, callback C>
    requires capturable<P, C>
[[nodiscard]] std::pair<Work*, ResultSlot<void>*> make_async_task_module(Executor& executor, Gh&& graph_holder, P&& pred, C&& callback) {
    using Invoker = AsyncTaskModuleInvoker<detail::captured_t<Gh>, std::decay_t<P>, std::decay_t<C>>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        static_cast<Work*>(nullptr),
        executor,
        std::forward<Gh>(graph_holder),
        std::forward<P>(pred),
        std::forward<C>(callback)
        );

    return {work, work->template target<Invoker>().get_result_slot()};
}

/// @brief 原地构造指定类型的 callable，并创建尚未启动的普通 AsyncTask 异步任务。
///
/// @tparam F 节点实际保存的 callable 类型。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定，绑定后不可更换。
/// @param args 完美转发给 F 构造函数的参数。
/// @return 创建完成的 Work、ResultSlot 和内部 callable 引用。
/// @note 本函数只创建节点，不启动任务；不要求 F 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename F, typename... Args>
    requires (std::same_as<F, std::decay_t<F>> && basic_invocable<F> && std::constructible_from<F, Args&&...>)
[[nodiscard]] std::tuple<Work*, ResultSlot<basic_return_t<F>>*, F&> make_async_task_basic_object(Executor& executor, Args&&... args) {
    using Invoker = AsyncTaskBasicInvoker<F>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        static_cast<Work*>(nullptr),
        executor,
        std::in_place,
        std::forward<Args>(args)...
        );

    Invoker& invoker = work->template target<Invoker>();
    return {work, invoker.get_result_slot(), invoker.object()};
}

/// @brief 原地构造指定类型的 callable，并创建尚未启动的 Runtime AsyncTask 异步任务。
///
/// @tparam F 节点实际保存的 callable 类型。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定，绑定后不可更换。
/// @param args 完美转发给 F 构造函数的参数。
/// @return 创建完成的 Work、ResultSlot 和内部 callable 引用。
/// @note 本函数只创建节点，不启动任务；不要求 F 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename F, typename... Args>
    requires (std::same_as<F, std::decay_t<F>> && runtime_invocable<F> && std::constructible_from<F, Args&&...>)
[[nodiscard]] std::tuple<Work*, ResultSlot<runtime_return_t<F>>*, F&> make_async_task_runtime_object(Executor& executor, Args&&... args) {
    using Invoker = AsyncTaskRuntimeInvoker<F>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        static_cast<Work*>(nullptr),
        executor,
        std::in_place,
        std::forward<Args>(args)...
        );

    Invoker& invoker = work->template target<Invoker>();
    return {work, invoker.get_result_slot(), invoker.object()};
}

/// @brief 原地构造指定类型的 callable，并创建尚未启动的 SubFlow AsyncTask 异步任务。
///
/// @tparam F 节点实际保存的 callable 类型。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定，绑定后不可更换。
/// @param args 完美转发给 F 构造函数的参数。
/// @return 创建完成的 Work、ResultSlot 和内部 callable 引用。
/// @note 本函数只创建节点，不启动任务；不要求 F 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename F, typename... Args>
    requires (std::same_as<F, std::decay_t<F>> && subflow_invocable<F> && std::constructible_from<F, Args&&...>)
[[nodiscard]] std::tuple<Work*, ResultSlot<subflow_return_t<F>>*, F&> make_async_task_subflow_object(Executor& executor, Args&&... args) {
    using Invoker = AsyncTaskSubFlowInvoker<F>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        static_cast<Work*>(nullptr),
        executor,
        std::in_place,
        std::forward<Args>(args)...
        );

    Invoker& invoker = work->template target<Invoker>();
    return {work, invoker.get_result_slot(), invoker.object()};
}

/// @brief 原地构造 Coroutine callable，并创建尚未启动的 AsyncTask Work。
///
/// @tparam F 节点实际保存的 callable 类型。
/// @param executor 当前任务所属 Executor。
/// @param args 完美转发给 F 构造函数的参数。
/// @return 创建完成的 Work、ResultSlot 和内部 callable 引用。
/// @note 不创建 F 临时对象，不要求 F 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename F, typename... Args>
    requires (std::same_as<F, std::decay_t<F>> && coro_invocable<F> && std::constructible_from<F, Args&&...>)
[[nodiscard]] std::tuple<Work*, ResultSlot<coro_result_t<F>>*, F&> make_async_task_coro_object(Executor& executor, Args&&... args) {
    using Invoker = AsyncTaskCoroInvoker<F>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        static_cast<Work*>(nullptr),
        executor,
        std::in_place,
        std::forward<Args>(args)...
        );

    Invoker& invoker = work->template target<Invoker>();
    return {work, invoker.get_result_slot(), invoker.object()};
}

/// @brief 原地构造子图持有者，并创建已绑定执行器、尚未启动的 Module AsyncTask 异步任务。
///
/// Module 没有值结果，使用 `ResultSlot<void>` 表示完成状态。
///
/// @tparam Gh 节点实际保存的 Graph holder 类型。
/// @tparam P 子图终止谓词类型。
/// @tparam C callback 类型。
/// @tparam Args Graph holder 构造参数类型包。
/// @param executor 当前任务所属 Executor，以非拥有引用绑定，绑定后不可更换。
/// @param pred 迭代终止谓词。
/// @param callback 完成回调。
/// @param args 完美转发给 Gh 构造函数的参数。
/// @return 创建完成的 Work、ResultSlot<void> 和内部 Graph holder 引用。
/// @note 本函数只创建节点，不启动任务；不创建 Gh 临时对象。
/// @note 不要求 Gh 可复制或可移动。
/// @warning 对象销毁后，返回的引用失效。
template <typename Gh, module_predicate P, callback C, typename... Args>
    requires (std::same_as<Gh, std::decay_t<Gh>> && mutable_graph_holder<Gh> && capturable<P, C> && std::constructible_from<Gh, Args&&...>)
[[nodiscard]] std::tuple<Work*, ResultSlot<void>*, Gh&> make_async_task_module_object(Executor& executor, P&& pred, C&& callback, Args&&... args) {
    using Invoker = AsyncTaskModuleInvoker<Gh, std::decay_t<P>, std::decay_t<C>>;

    Work* work = tfl::create<Work>(
        std::in_place_type<Invoker>,
        static_cast<Work*>(nullptr),
        executor,
        std::in_place,
        std::forward<P>(pred),
        std::forward<C>(callback),
        std::forward<Args>(args)...
        );

    Invoker& invoker = work->template target<Invoker>();
    return {work, invoker.get_result_slot(), invoker.object()};
}

}  // namespace tfl
