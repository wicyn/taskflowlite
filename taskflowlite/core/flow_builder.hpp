/// @file flow_builder.hpp
/// @brief DAG 任务图公共构建接口。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <ranges>
#include <tuple>
#include <type_traits>
#include <utility>

#include "exception.hpp"
#include "graph.hpp"
#include "macros.hpp"
#include "task.hpp"
#include "task_object.hpp"
#include "traits.hpp"
#include "utility.hpp"
#include "work_factory_fwd.hpp"

namespace tfl {

/// @brief 为 `Flow` 与 `SubFlow` 提供统一的任务节点创建和图结构修改接口。
///
/// 构建器以非拥有引用绑定一个 `Graph`，通过 Work 工厂创建节点，再把节点所有权
/// 交给 Graph。它不单独管理图的生命周期，返回的 `Task` 和 `TaskObject` 也只是节点句柄。
/// @warning 图结构修改不得与图执行并发；构建器及其句柄不得超过底层图的生命周期。
class FlowBuilder : public Immovable<FlowBuilder> {
public:
    /// @brief 向当前图插入不执行用户 callable 的占位节点。
    /// @return 指向新节点的非拥有 `Task`；节点由当前图管理。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    Task placeholder();

    /// @brief 向当前图插入普通 callable 节点。
    /// @tparam T 满足 `basic_invocable` 的 callable 类型。
    /// @param task 要保存并在节点执行时调用的 callable。
    /// @return 指向新节点的非拥有 `Task`；节点由当前图管理。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... callable 的衰减存储构造失败时原样传播。
    /// @note callable 按衰减类型保存：左值构造副本，右值转发到节点存储。
    template <typename T>
        requires (basic_invocable<T> && capturable<T>)
    Task emplace(T&& task);

    /// @brief 向当前图插入可选择一个后继的条件分支节点。
    /// @tparam T 满足 `branch_invocable` 的 callable 类型。
    /// @param task 执行时接收框架注入的 `Branch&`，用于选择一个后继。
    /// @return 指向新节点的非拥有 `Task`；节点由当前图管理。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... callable 的衰减存储构造失败时原样传播。
    /// @note 注入的 `Branch&` 仅在本次 callable 调用期间有效，不得保存或跨线程使用。
    template <typename T>
        requires (branch_invocable<T> && capturable<T>)
    Task emplace(T&& task);

    /// @brief 向当前图插入可选择多个后继的条件分支节点。
    /// @tparam T 满足 `multi_branch_invocable` 的 callable 类型。
    /// @param task 执行时接收框架注入的 `MultiBranch&`，用于选择多个后继。
    /// @return 指向新节点的非拥有 `Task`；节点由当前图管理。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... callable 的衰减存储构造失败时原样传播。
    /// @note 注入的 `MultiBranch&` 仅在本次 callable 调用期间有效，不得保存或跨线程使用。
    template <typename T>
        requires (multi_branch_invocable<T> && capturable<T>)
    Task emplace(T&& task);

    /// @brief 向当前图插入可强制激活一个后继的跳转节点。
    /// @tparam T 满足 `jump_invocable` 的 callable 类型。
    /// @param task 执行时接收框架注入的 `Jump&`，用于指定一个跳转目标。
    /// @return 指向新节点的非拥有 `Task`；节点由当前图管理。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... callable 的衰减存储构造失败时原样传播。
    /// @note 注入的 `Jump&` 仅在本次 callable 调用期间有效，不得保存或跨线程使用。
    template <typename T>
        requires (jump_invocable<T> && capturable<T>)
    Task emplace(T&& task);

    /// @brief 向当前图插入可强制激活多个后继的跳转节点。
    /// @tparam T 满足 `multi_jump_invocable` 的 callable 类型。
    /// @param task 执行时接收框架注入的 `MultiJump&`，用于指定多个跳转目标。
    /// @return 指向新节点的非拥有 `Task`；节点由当前图管理。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... callable 的衰减存储构造失败时原样传播。
    /// @note 注入的 `MultiJump&` 仅在本次 callable 调用期间有效，不得保存或跨线程使用。
    template <typename T>
        requires (multi_jump_invocable<T> && capturable<T>)
    Task emplace(T&& task);

    /// @brief 向当前图插入可在执行期间动态派发任务的运行时节点。
    /// @tparam T 满足 `runtime_invocable` 的 callable 类型。
    /// @param task 执行时接收框架注入的 `Runtime&`。
    /// @return 指向新节点的非拥有 `Task`；节点由当前图管理。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... callable 的衰减存储构造失败时原样传播。
    /// @note 注入的 `Runtime&` 仅在本次 callable 调用期间有效，不得保存或跨线程使用。
    template <typename T>
        requires (runtime_invocable<T> && capturable<T>)
    Task emplace(T&& task);

    /// @brief 向当前图插入可在执行期间构建动态子图的节点。
    /// @tparam T 满足 `subflow_invocable` 的 callable 类型。
    /// @param task 执行时接收框架注入的 `SubFlow&`。
    /// @return 指向新节点的非拥有 `Task`；节点由当前图管理。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... callable 的衰减存储构造失败时原样传播。
    /// @note 注入的 `SubFlow&` 仅在本次 callable 调用期间有效，不得保存或跨线程使用。
    template <typename T>
        requires (subflow_invocable<T> && capturable<T>)
    Task emplace(T&& task);

    /// @brief 向当前图插入 Coroutine 节点。
    /// @tparam T 返回 CoroTask<R>、接受 Coro& 的 callable 类型。
    /// @param task 执行时接收框架注入的 Coro&，支持挂起恢复与对称转移。
    /// @return 指向新节点的非拥有 `Task`；节点由当前图管理。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... callable 的衰减存储构造失败时原样传播。
    /// @note callable 按衰减类型保存：左值构造副本，右值转发到节点存储。
    template <typename T>
        requires (coro_invocable<T> && capturable<T>)
    Task emplace(T&& task);

    /// @brief 向当前图插入执行指定子图一次的模块节点。
    /// @tparam Gh 满足 `mutable_graph_holder` 的子图持有者类型。
    /// @param gh 要执行的子图；左值按非拥有引用保存，右值按值保存到节点内。
    /// @return 指向新节点的非拥有 `Task`；节点由当前图管理。
    /// @throws Exception 子图与当前构建器绑定同一个 Graph。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... 子图持有者存储构造失败时原样传播。
    /// @warning 左值子图必须存活到该模块节点完成最后一次执行。
    /// @pre 子图不得通过其他 Module 间接引用当前 Graph。
    template <mutable_graph_holder Gh>
    Task emplace(Gh&& gh);

    /// @brief 向当前图插入最多执行指定子图 `num` 次的模块节点。
    /// @tparam Gh 满足 `mutable_graph_holder` 的子图持有者类型。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @param gh 要执行的子图；左值按非拥有引用保存，右值按值保存到节点内。
    /// @param num 最大迭代次数；0 表示不执行子图。
    /// @return 指向新节点的非拥有 `Task`；节点由当前图管理。
    /// @throws Exception 子图与当前构建器绑定同一个 Graph。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... 子图持有者存储构造失败时原样传播。
    /// @warning 左值子图必须存活到该模块节点完成最后一次执行。
    /// @pre 子图不得通过其他 Module 间接引用当前 Graph。
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    /// @note 子图为空、拓扑停止或执行异常时，实际迭代次数可能少于 `num`。
    template <mutable_graph_holder Gh, std::integral I>
    Task emplace(Gh&& gh, I num);

    /// @brief 向当前图插入由谓词控制迭代次数的模块节点。
    /// @tparam Gh 满足 `mutable_graph_holder` 的子图持有者类型。
    /// @tparam P 满足 `module_predicate` 的子图终止谓词类型，接收从 0 开始的迭代索引。
    /// @param gh 要执行的子图；左值按非拥有引用保存，右值按值保存到节点内。
    /// @param pred 每轮执行前调用的终止谓词；返回 true 时不再启动下一轮。
    /// @return 指向新节点的非拥有 `Task`；节点由当前图管理。
    /// @throws Exception 子图与当前构建器绑定同一个 Graph。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... 子图持有者或谓词的存储构造失败时原样传播。
    /// @warning 左值子图必须存活到该模块节点完成最后一次执行。
    /// @pre 子图不得通过其他 Module 间接引用当前 Graph。
    /// @note 谓词按衰减类型保存；空子图会直接结束迭代。
    template <mutable_graph_holder Gh, module_predicate P>
        requires capturable<P>
    Task emplace(Gh&& gh, P&& pred);

    /// @brief 按参数顺序批量插入任务，支持 callable、子图与 `tfl::pack` 混合传入。
    /// @tparam Ts 至少两个任务参数，具体由内部 emplace 重载校验合法性。
    /// @param tasks 可匹配单任务 emplace 的参数，或需要展开的任务参数包。
    /// @return 与参数顺序一致的结果元组；单节点插入返回的 `Task` 为非拥有句柄。
    /// @throws std::bad_alloc 任一节点或图存储分配失败。
    /// @throws ... 任一节点参数的存储构造失败时原样传播。
    /// @note 普通参数直接转发给 emplace；参数包展开其 data 后转发给 emplace。
    /// @note 参数包展开后的参数必须匹配有效的 emplace 重载；返回结果不做元组扁平化。
    /// @note 每个元素的保存方式和生命周期要求与对应的 emplace 重载相同。
    /// @warning 批量插入不提供事务回滚；后续元素创建失败时，先前节点仍保留在图中。
    template <typename... Ts>
        requires (sizeof...(Ts) > 1)
    auto emplace(Ts&&... tasks);

    /// @brief 原地构造普通 callable，并返回带对象类型信息的任务句柄。
    /// @tparam T 节点实际保存的 callable 类型。
    /// @param args 完美转发给 T 构造函数的参数。
    /// @return 非拥有的 TaskObject<T>；通过 object() 访问内部对象。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... T 构造失败时原样传播。
    /// @note 不创建 T 临时对象，不要求 T 可复制或可移动。
    /// @warning 对象随节点销毁；修改对象状态前须与该节点的执行同步。
    template <typename T, typename... Args>
        requires (std::same_as<T, std::decay_t<T>> && basic_invocable<T> && std::constructible_from<T, Args&&...>)
    [[nodiscard]] TaskObject<T> emplace_object(Args&&... args);

    /// @brief 原地构造单目标条件分支 callable，并返回带对象类型信息的任务句柄。
    /// @tparam T 节点实际保存的 callable 类型。
    /// @param args 完美转发给 T 构造函数的参数。
    /// @return 非拥有的 TaskObject<T>；通过 object() 访问内部对象。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... T 构造失败时原样传播。
    /// @note 不创建 T 临时对象，不要求 T 可复制或可移动。
    /// @warning 对象随节点销毁；修改对象状态前须与该节点的执行同步。
    template <typename T, typename... Args>
        requires (std::same_as<T, std::decay_t<T>> && branch_invocable<T> && std::constructible_from<T, Args&&...>)
    [[nodiscard]] TaskObject<T> emplace_object(Args&&... args);

    /// @brief 原地构造多目标条件分支 callable，并返回带对象类型信息的任务句柄。
    /// @tparam T 节点实际保存的 callable 类型。
    /// @param args 完美转发给 T 构造函数的参数。
    /// @return 非拥有的 TaskObject<T>；通过 object() 访问内部对象。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... T 构造失败时原样传播。
    /// @note 不创建 T 临时对象，不要求 T 可复制或可移动。
    /// @warning 对象随节点销毁；修改对象状态前须与该节点的执行同步。
    template <typename T, typename... Args>
        requires (std::same_as<T, std::decay_t<T>> && multi_branch_invocable<T> && std::constructible_from<T, Args&&...>)
    [[nodiscard]] TaskObject<T> emplace_object(Args&&... args);

    /// @brief 原地构造单目标跳转 callable，并返回带对象类型信息的任务句柄。
    /// @tparam T 节点实际保存的 callable 类型。
    /// @param args 完美转发给 T 构造函数的参数。
    /// @return 非拥有的 TaskObject<T>；通过 object() 访问内部对象。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... T 构造失败时原样传播。
    /// @note 不创建 T 临时对象，不要求 T 可复制或可移动。
    /// @warning 对象随节点销毁；修改对象状态前须与该节点的执行同步。
    template <typename T, typename... Args>
        requires (std::same_as<T, std::decay_t<T>> && jump_invocable<T> && std::constructible_from<T, Args&&...>)
    [[nodiscard]] TaskObject<T> emplace_object(Args&&... args);

    /// @brief 原地构造多目标跳转 callable，并返回带对象类型信息的任务句柄。
    /// @tparam T 节点实际保存的 callable 类型。
    /// @param args 完美转发给 T 构造函数的参数。
    /// @return 非拥有的 TaskObject<T>；通过 object() 访问内部对象。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... T 构造失败时原样传播。
    /// @note 不创建 T 临时对象，不要求 T 可复制或可移动。
    /// @warning 对象随节点销毁；修改对象状态前须与该节点的执行同步。
    template <typename T, typename... Args>
        requires (std::same_as<T, std::decay_t<T>> && multi_jump_invocable<T> && std::constructible_from<T, Args&&...>)
    [[nodiscard]] TaskObject<T> emplace_object(Args&&... args);

    /// @brief 原地构造 Runtime callable，并返回带对象类型信息的任务句柄。
    /// @tparam T 节点实际保存的 callable 类型。
    /// @param args 完美转发给 T 构造函数的参数。
    /// @return 非拥有的 TaskObject<T>；通过 object() 访问内部对象。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... T 构造失败时原样传播。
    /// @note 不创建 T 临时对象，不要求 T 可复制或可移动。
    /// @warning 对象随节点销毁；修改对象状态前须与该节点的执行同步。
    template <typename T, typename... Args>
        requires (std::same_as<T, std::decay_t<T>> && runtime_invocable<T> && std::constructible_from<T, Args&&...>)
    [[nodiscard]] TaskObject<T> emplace_object(Args&&... args);

    /// @brief 原地构造 SubFlow callable，并返回带对象类型信息的任务句柄。
    /// @tparam T 节点实际保存的 callable 类型。
    /// @param args 完美转发给 T 构造函数的参数。
    /// @return 非拥有的 TaskObject<T>；通过 object() 访问内部对象。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... T 构造失败时原样传播。
    /// @note 不创建 T 临时对象，不要求 T 可复制或可移动。
    /// @warning 对象随节点销毁；修改对象状态前须与该节点的执行同步。
    template <typename T, typename... Args>
        requires (std::same_as<T, std::decay_t<T>> && subflow_invocable<T> && std::constructible_from<T, Args&&...>)
    [[nodiscard]] TaskObject<T> emplace_object(Args&&... args);

    /// @brief 原地构造 Coroutine callable，并返回带对象类型信息的任务句柄。
    /// @tparam T 返回 CoroTask<R>、接受 Coro& 的 callable 类型。
    /// @param args 完美转发给 T 构造函数的参数。
    /// @return 非拥有的 TaskObject<T>；通过 object() 访问内部对象。
    /// @throws std::bad_alloc 节点或图存储分配失败。
    /// @throws ... T 构造失败时原样传播。
    /// @note 不创建 T 临时对象，不要求 T 可复制或可移动。
    /// @warning 对象随节点销毁；修改对象状态前须与该节点的执行同步。
    template <typename T, typename... Args>
        requires (std::same_as<T, std::decay_t<T>> && coro_invocable<T> && std::constructible_from<T, Args&&...>)
    [[nodiscard]] TaskObject<T> emplace_object(Args&&... args);

    // ============================================================================
    // Module 对象节点 —— 默认构造
    // ============================================================================

    /// @brief 原地默认构造子图持有者，并插入执行该子图一次的模块节点。
    /// @tparam Gh 节点实际保存的子图持有者类型。
    /// @return 关联新节点及内部子图持有者的非拥有 TaskObject。
    /// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
    /// @throws Exception 构造后的子图与当前构建器绑定同一个 Graph。
    /// @pre 子图不得通过其他 Module 间接引用当前 Graph。
    /// @warning 对象引用的有效期止于节点销毁；异步执行期间须自行同步状态访问。
    template <mutable_graph_holder Gh>
        requires (std::same_as<Gh, std::decay_t<Gh>> && std::constructible_from<Gh>)
    [[nodiscard]] TaskObject<Gh> emplace_object();

    /// @brief 原地默认构造子图持有者，并插入最多执行该子图 num 次的模块节点。
    /// @tparam Gh 节点实际保存的子图持有者类型。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @param num 最大执行次数；0 表示不执行子图，但仍会构造 Gh。
    /// @return 关联新节点及内部子图持有者的非拥有 TaskObject。
    /// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
    /// @note 子图为空、拓扑停止或执行异常时，实际执行次数可能少于 num。
    /// @throws Exception 构造后的子图与当前构建器绑定同一个 Graph。
    /// @pre 子图不得通过其他 Module 间接引用当前 Graph。
    /// @warning 对象引用的有效期止于节点销毁；异步执行期间须自行同步状态访问。
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <mutable_graph_holder Gh, std::integral I>
        requires (std::same_as<Gh, std::decay_t<Gh>> && std::constructible_from<Gh>)
    [[nodiscard]] TaskObject<Gh> emplace_object(I num);

    /// @brief 原地默认构造子图持有者，并插入由终止谓词控制迭代的模块节点。
    /// @tparam Gh 节点实际保存的子图持有者类型。
    /// @tparam P 接收从 0 开始的迭代索引的终止谓词类型。
    /// @param pred 返回 true 时停止迭代，返回 false 时执行下一轮。
    /// @return 关联新节点及内部子图持有者的非拥有 TaskObject。
    /// @note 谓词按衰减类型保存；使用 std::ref 显式借用外部谓词。
    /// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
    /// @throws Exception 构造后的子图与当前构建器绑定同一个 Graph。
    /// @pre 子图不得通过其他 Module 间接引用当前 Graph。
    /// @warning 对象引用的有效期止于节点销毁；异步执行期间须自行同步状态访问。
    template <mutable_graph_holder Gh, module_predicate P>
        requires (std::same_as<Gh, std::decay_t<Gh>> && capturable<P> && std::constructible_from<Gh>)
    [[nodiscard]] TaskObject<Gh> emplace_object(P&& pred);

    // ============================================================================
    // Module 对象节点 —— Tuple 参数构造
    // ============================================================================

    /// @brief 使用 tuple 中的参数原地构造子图持有者，并插入执行该子图一次的模块节点。
    /// @tparam Gh 节点实际保存的子图持有者类型。
    /// @tparam Tuple 构造参数 tuple 类型，可带 cv/ref 属性。
    /// @param args 构造参数 tuple，保留实际 cv/ref 属性展开并转发。
    /// @return 关联新节点及内部子图持有者的非拥有 TaskObject。
    /// @note 本次调用内立即展开 args，不保存 tuple 本身。
    /// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
    /// @throws Exception 构造后的子图与当前构建器绑定同一个 Graph。
    /// @pre 子图不得通过其他 Module 间接引用当前 Graph。
    /// @warning 对象引用的有效期止于节点销毁；异步执行期间须自行同步状态访问。
    template <mutable_graph_holder Gh, typename Tuple>
        requires (std::same_as<Gh, std::decay_t<Gh>> && tuple_constructible_from<Gh, Tuple&&>)
    [[nodiscard]] TaskObject<Gh> emplace_object(Tuple&& args);

    /// @brief 使用 tuple 中的参数原地构造子图持有者，并插入最多执行该子图 num 次的模块节点。
    /// @tparam Gh 节点实际保存的子图持有者类型。
    /// @tparam Tuple 构造参数 tuple 类型，可带 cv/ref 属性。
    /// @tparam I 满足 `std::integral` 的整数类型。
    /// @param args 构造参数 tuple，保留实际 cv/ref 属性展开并转发。
    /// @param num 最大执行次数；0 表示不执行子图，但仍会构造 Gh。
    /// @return 关联新节点及内部子图持有者的非拥有 TaskObject。
    /// @note 本次调用内立即展开 args，不保存 tuple 本身。
    /// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
    /// @note 子图为空、拓扑停止或执行异常时，实际执行次数可能少于 num。
    /// @throws Exception 构造后的子图与当前构建器绑定同一个 Graph。
    /// @pre 子图不得通过其他 Module 间接引用当前 Graph。
    /// @warning 对象引用的有效期止于节点销毁；异步执行期间须自行同步状态访问。
    /// @warning 有符号负数会按无符号转换规则转换为 `std::uint64_t`。
    template <mutable_graph_holder Gh, typename Tuple, std::integral I>
        requires (std::same_as<Gh, std::decay_t<Gh>> && tuple_constructible_from<Gh, Tuple&&>)
    [[nodiscard]] TaskObject<Gh> emplace_object(Tuple&& args, I num);

    /// @brief 使用 tuple 中的参数原地构造子图持有者，并插入由终止谓词控制迭代的模块节点。
    /// @tparam Gh 节点实际保存的子图持有者类型。
    /// @tparam Tuple 构造参数 tuple 类型，可带 cv/ref 属性。
    /// @tparam P 接收从 0 开始的迭代索引的终止谓词类型。
    /// @param args 构造参数 tuple，保留实际 cv/ref 属性展开并转发。
    /// @param pred 返回 true 时停止迭代，返回 false 时执行下一轮。
    /// @return 关联新节点及内部子图持有者的非拥有 TaskObject。
    /// @note 本次调用内立即展开 args，不保存 tuple 本身。
    /// @note 谓词按衰减类型保存；使用 std::ref 显式借用外部谓词。
    /// @note 不创建 Gh 临时对象，不要求 Gh 可复制或可移动。
    /// @throws Exception 构造后的子图与当前构建器绑定同一个 Graph。
    /// @pre 子图不得通过其他 Module 间接引用当前 Graph。
    /// @warning 对象引用的有效期止于节点销毁；异步执行期间须自行同步状态访问。
    template <mutable_graph_holder Gh, typename Tuple, module_predicate P>
        requires (std::same_as<Gh, std::decay_t<Gh>> && capturable<P> && tuple_constructible_from<Gh, Tuple&&>)
    [[nodiscard]] TaskObject<Gh> emplace_object(Tuple&& args, P&& pred);

    /// @brief 从当前图断开并销毁指定节点。
    /// @param task 待删除节点的非拥有句柄；空句柄或其他图的节点会被忽略。
    /// @post 成功删除后，节点及其全部连接关系失效；传入句柄本身不会被置空。
    /// @warning 成功删除后，所有指向该节点的句柄和业务对象引用都会悬空。
    void erase(Task task) noexcept;

    /// @brief 按参数顺序从当前图断开并销毁多个节点。
    /// @note 删除末项无需线性查找。若要删除整张图的全部节点，优先使用 clear()。
    /// @tparam Ts 一个或多个 Task 或其公有派生句柄类型。
    /// @param tasks 待删除节点的非拥有句柄；空句柄或其他图的节点会被忽略。
    /// @pre 任意两个有效句柄不得指向同一个底层节点。
    /// @post 每个成功删除的节点及其连接关系失效；传入句柄不会被置空。
    /// @warning 成功删除后，所有指向对应节点的句柄和业务对象引用都会悬空。
    template <typename... Ts>
        requires (sizeof...(Ts) > 0) && (std::derived_from<std::remove_cvref_t<Ts>, Task> && ...)
    void erase(Ts&&... tasks) noexcept;

    /// @brief 返回当前构建器所绑定图对象的身份哈希。
    /// @return 根据 `Graph` 对象地址计算的哈希值；图内容变化不会改变该值。
    [[nodiscard]] std::size_t hash_value() const noexcept;

    /// @brief 断开并销毁当前图中的全部节点。
    /// @post `empty()` 返回 true，原有节点及其连接关系全部失效。
    /// @warning 所有指向原有节点的句柄和业务对象引用都会悬空。
    void clear() noexcept;

    /// @brief 判断当前图是否不包含节点。
    /// @return 图中没有节点时返回 true。
    [[nodiscard]] bool empty() const noexcept;

    /// @brief 返回当前图拥有的节点数量。
    /// @return 调用时图中 `Work` 节点的数量。
    [[nodiscard]] std::size_t size() const noexcept;

    /// @brief 按当前图的物理存储顺序访问每个节点。
    /// @pre 不得与图执行并发。执行器可重排图中节点，遍历顺序不保证跨轮次稳定。
    /// @tparam F 可接收非拥有 `Task` 的 visitor 类型。
    /// @param visitor 对每个节点调用一次的 callable。
    /// @throws ... visitor 抛出的异常在其调用不是 noexcept 时原样传播。
    /// @pre visitor 不得在遍历期间插入、删除或清空当前图。
    /// @note 传给 visitor 的 `Task` 仅借用节点，不延长节点生命周期。
    template <typename F>
        requires std::invocable<F&, Task>
    void for_each(F&& visitor) noexcept(std::is_nothrow_invocable_v<F&, Task>);

    /// @brief 按范围的遍历顺序将任务串联为线性依赖链。
    ///
    /// 对范围中的每一对相邻任务建立前驱关系：
    /// `tasks[0] -> tasks[1] -> ... -> tasks[n - 1]`。
    ///
    /// 支持元素类型为 Task 或其公有派生类的 forward_range，例如：
    /// std::vector、std::array、std::list、std::span、std::set 以及 ranges view。
    ///
    /// @tparam Check 默认校验每条边；false 时由调用方保证句柄及拓扑合法。
    /// @tparam R 满足 forward_range，且迭代元素去除 cvref 后为 Task 或其公有派生类。
    /// @param tasks 待串联的任务范围。
    ///
    /// @note 空范围或仅包含一个任务时不执行任何操作。
    /// @note 任务串联顺序完全取决于范围的遍历顺序。
    /// @note 本函数只修改 Work 节点之间的依赖边，不修改范围本身。
    /// @note 应当仅在任务图构建阶段调用，不得与图执行并发进行。
    /// @note 跳过检查仍可能抛出分配异常；失败不撤销此前成功插入的边。
    template <bool Check = true, std::ranges::forward_range R>
        requires std::derived_from<std::remove_cvref_t<std::ranges::range_reference_t<R>>, Task>
    void linearize(R&& tasks);

    /// @brief 按参数排列顺序将多个任务串联为线性依赖链。
    ///
    /// 对每一对相邻任务建立前驱关系：
    /// `tasks[0] -> tasks[1] -> ... -> tasks[n - 1]`。
    ///
    /// 示例：
    /// @code
    /// flow.linearize(task1, task2, task3);
    /// // 等价于：task1.precede(task2); task2.precede(task3);
    /// @endcode
    ///
    /// @tparam Check 默认校验每条边；false 时由调用方保证句柄及拓扑合法。
    /// @tparam Ts Task 参数类型包。所有参数去除 cvref 后为 Task 或其公有派生类。
    /// @param tasks 待串联的任务句柄，至少需要两个。
    ///
    /// @note 参数顺序决定任务的依赖顺序。
    /// @note 本函数只修改底层 Work 节点之间的依赖边，不修改 Task 句柄。
    /// @note 应当仅在任务图构建阶段调用，不得与任务图执行并发进行。
    template <bool Check = true, typename... Ts>
        requires (sizeof...(Ts) > 1) && (std::derived_from<std::remove_cvref_t<Ts>, Task> && ...)
    void linearize(Ts&&... tasks);

    /// @brief 按初始化列表顺序将任务串联为线性依赖链。
    ///
    /// 提供该重载是为了支持直接使用花括号初始化列表：
    /// `linearize({task1, task2, task3})`。
    ///
    /// @param tasks 待串联的任务初始化列表。
    ///
    /// @note 本重载仅负责适配初始化列表，实际逻辑转发到 ranges 主实现。
    /// @tparam Check 默认校验每条边；false 时由调用方保证句柄及拓扑合法。
    template <bool Check = true>
    void linearize(std::initializer_list<Task> tasks);

    /// @brief 返回当前构建器所绑定图的可修改引用。
    /// @return 非拥有 `Graph&`；不得超过当前构建器及底层图的生命周期。
    /// @warning 通过该引用修改图结构时，不得与图执行或其他结构修改并发。
    [[nodiscard]] Graph& graph() noexcept;

    /// @brief 返回当前构建器所绑定图的只读引用。
    /// @return 非拥有 `const Graph&`；不得超过当前构建器及底层图的生命周期。
    [[nodiscard]] const Graph& graph() const noexcept;

protected:
    /// @brief 将构建器绑定到现有图对象。
    /// @param graph 由派生对象或外部上下文拥有的图，必须比本构建器存活更久。
    explicit FlowBuilder(Graph& graph) noexcept;

    /// @brief 销毁构建接口本身，不清空或销毁所绑定的图。
    ~FlowBuilder() = default;
private:
    Graph& m_graph;
};

inline FlowBuilder::FlowBuilder(Graph& graph) noexcept
    : m_graph{graph} {
}

inline Graph& FlowBuilder::graph() noexcept {
    return m_graph;
}

inline const Graph& FlowBuilder::graph() const noexcept {
    return m_graph;
}


// ============================================================================
// 节点创建
// ============================================================================
inline Task FlowBuilder::placeholder() {
    return Task{m_graph.emplace(make_placeholder(std::addressof(m_graph)))};
}

template <typename T>
    requires (basic_invocable<T> && capturable<T>)
inline Task FlowBuilder::emplace(T&& task) {
    return Task{m_graph.emplace(make_basic(std::addressof(m_graph), std::forward<T>(task)))};
}

template <typename T>
    requires (branch_invocable<T> && capturable<T>)
inline Task FlowBuilder::emplace(T&& task) {
    return Task{m_graph.emplace(make_branch(std::addressof(m_graph), std::forward<T>(task)))};
}

template <typename T>
    requires (multi_branch_invocable<T> && capturable<T>)
inline Task FlowBuilder::emplace(T&& task) {
    return Task{m_graph.emplace(make_multi_branch(std::addressof(m_graph), std::forward<T>(task)))};
}

template <typename T>
    requires (jump_invocable<T> && capturable<T>)
inline Task FlowBuilder::emplace(T&& task) {
    return Task{m_graph.emplace(make_jump(std::addressof(m_graph), std::forward<T>(task)))};
}

template <typename T>
    requires (multi_jump_invocable<T> && capturable<T>)
inline Task FlowBuilder::emplace(T&& task) {
    return Task{m_graph.emplace(make_multi_jump(std::addressof(m_graph), std::forward<T>(task)))};
}

template <typename T>
    requires (runtime_invocable<T> && capturable<T>)
inline Task FlowBuilder::emplace(T&& task) {
    return Task{m_graph.emplace(make_runtime(std::addressof(m_graph), std::forward<T>(task)))};
}

template <typename T>
    requires (subflow_invocable<T> && capturable<T>)
inline Task FlowBuilder::emplace(T&& task) {
    return Task{m_graph.emplace(make_subflow(std::addressof(m_graph), std::forward<T>(task)))};
}

template <typename T>
    requires (coro_invocable<T> && capturable<T>)
inline Task FlowBuilder::emplace(T&& task) {
    return Task{m_graph.emplace(make_coro(std::addressof(m_graph), std::forward<T>(task)))};
}

template <mutable_graph_holder Gh>
inline Task FlowBuilder::emplace(Gh&& gh) {
    return emplace(std::forward<Gh>(gh), std::uint64_t{1});
}

template <mutable_graph_holder Gh, std::integral I>
inline Task FlowBuilder::emplace(Gh&& gh, I num) {
    return emplace(std::forward<Gh>(gh), [count = static_cast<std::uint64_t>(num)](std::uint64_t iteration) noexcept {
        return iteration >= count;
    });
}

template <mutable_graph_holder Gh, module_predicate P>
    requires capturable<P>
inline Task FlowBuilder::emplace(Gh&& gh, P&& pred) {
    // 在捕获或移动子图持有者之前，拒绝直接引用当前图。
    if (std::addressof(detail::to_graph(gh)) == std::addressof(m_graph)) [[unlikely]] {
        TFL_THROW(Exception{"FlowBuilder::emplace: module cannot reference its own graph."});
    }

    return Task{m_graph.emplace(make_module(std::addressof(m_graph), std::forward<Gh>(gh), std::forward<P>(pred)))};
}

template <typename... Ts>
    requires (sizeof...(Ts) > 1)
inline auto FlowBuilder::emplace(Ts&&... tasks) {
    // 按参数类型选择直接插入或展开参数包。
    auto emplace_one = [this]<typename T>(T&& task) {
        if constexpr (task_pack<T>) {
            return std::apply([this](auto&&... args) {
                return this->emplace(std::forward<decltype(args)>(args)...);
            }, std::forward<T>(task).data);
        } else {
            return this->emplace(std::forward<T>(task));
        }
    };

    // 花括号初始化保证各次插入按参数顺序执行。
    return std::tuple{emplace_one(std::forward<Ts>(tasks))...};
}

template <typename T, typename... Args>
    requires (std::same_as<T, std::decay_t<T>> && basic_invocable<T> && std::constructible_from<T, Args&&...>)
inline TaskObject<T> FlowBuilder::emplace_object(Args&&... args) {
    auto [work, object] = make_basic_object<T>(std::addressof(m_graph), std::forward<Args>(args)...);
    return TaskObject<T>{Task{m_graph.emplace(work)}, object};
}

template <typename T, typename... Args>
    requires (std::same_as<T, std::decay_t<T>> && branch_invocable<T> && std::constructible_from<T, Args&&...>)
inline TaskObject<T> FlowBuilder::emplace_object(Args&&... args) {
    auto [work, object] = make_branch_object<T>(std::addressof(m_graph), std::forward<Args>(args)...);
    return TaskObject<T>{Task{m_graph.emplace(work)}, object};
}

template <typename T, typename... Args>
    requires (std::same_as<T, std::decay_t<T>> && multi_branch_invocable<T> && std::constructible_from<T, Args&&...>)
inline TaskObject<T> FlowBuilder::emplace_object(Args&&... args) {
    auto [work, object] = make_multi_branch_object<T>(std::addressof(m_graph), std::forward<Args>(args)...);
    return TaskObject<T>{Task{m_graph.emplace(work)}, object};
}

template <typename T, typename... Args>
    requires (std::same_as<T, std::decay_t<T>> && jump_invocable<T> && std::constructible_from<T, Args&&...>)
inline TaskObject<T> FlowBuilder::emplace_object(Args&&... args) {
    auto [work, object] = make_jump_object<T>(std::addressof(m_graph), std::forward<Args>(args)...);
    return TaskObject<T>{Task{m_graph.emplace(work)}, object};
}

template <typename T, typename... Args>
    requires (std::same_as<T, std::decay_t<T>> && multi_jump_invocable<T> && std::constructible_from<T, Args&&...>)
inline TaskObject<T> FlowBuilder::emplace_object(Args&&... args) {
    auto [work, object] = make_multi_jump_object<T>(std::addressof(m_graph), std::forward<Args>(args)...);
    return TaskObject<T>{Task{m_graph.emplace(work)}, object};
}

template <typename T, typename... Args>
    requires (std::same_as<T, std::decay_t<T>> && runtime_invocable<T> && std::constructible_from<T, Args&&...>)
inline TaskObject<T> FlowBuilder::emplace_object(Args&&... args) {
    auto [work, object] = make_runtime_object<T>(std::addressof(m_graph), std::forward<Args>(args)...);
    return TaskObject<T>{Task{m_graph.emplace(work)}, object};
}

template <typename T, typename... Args>
    requires (std::same_as<T, std::decay_t<T>> && subflow_invocable<T> && std::constructible_from<T, Args&&...>)
inline TaskObject<T> FlowBuilder::emplace_object(Args&&... args) {
    auto [work, object] = make_subflow_object<T>(std::addressof(m_graph), std::forward<Args>(args)...);
    return TaskObject<T>{Task{m_graph.emplace(work)}, object};
}

template <typename T, typename... Args>
    requires (std::same_as<T, std::decay_t<T>> && coro_invocable<T> && std::constructible_from<T, Args&&...>)
inline TaskObject<T> FlowBuilder::emplace_object(Args&&... args) {
    auto [work, object] = make_coro_object<T>(std::addressof(m_graph), std::forward<Args>(args)...);
    return TaskObject<T>{Task{m_graph.emplace(work)}, object};
}

// ============================================================================
// FlowBuilder::emplace_object —— 默认构造
// ============================================================================

template <mutable_graph_holder Gh>
    requires (std::same_as<Gh, std::decay_t<Gh>> && std::constructible_from<Gh>)
inline TaskObject<Gh> FlowBuilder::emplace_object() {
    return emplace_object<Gh>(std::tuple{});
}

template <mutable_graph_holder Gh, std::integral I>
    requires (std::same_as<Gh, std::decay_t<Gh>> && std::constructible_from<Gh>)
inline TaskObject<Gh> FlowBuilder::emplace_object(I num) {
    return emplace_object<Gh>(std::tuple{}, num);
}

template <mutable_graph_holder Gh, module_predicate P>
    requires (std::same_as<Gh, std::decay_t<Gh>> && capturable<P> && std::constructible_from<Gh>)
inline TaskObject<Gh> FlowBuilder::emplace_object(P&& pred) {
    return emplace_object<Gh>(std::tuple{}, std::forward<P>(pred));
}

// ============================================================================
// FlowBuilder::emplace_object —— Tuple 参数构造
// ============================================================================

template <mutable_graph_holder Gh, typename Tuple>
    requires (std::same_as<Gh, std::decay_t<Gh>> && tuple_constructible_from<Gh, Tuple&&>)
inline TaskObject<Gh> FlowBuilder::emplace_object(Tuple&& args) {
    return emplace_object<Gh>(std::forward<Tuple>(args), std::uint64_t{1});
}

template <mutable_graph_holder Gh, typename Tuple, std::integral I>
    requires (std::same_as<Gh, std::decay_t<Gh>> && tuple_constructible_from<Gh, Tuple&&>)
inline TaskObject<Gh> FlowBuilder::emplace_object(Tuple&& args, I num) {
    return emplace_object<Gh>(std::forward<Tuple>(args), [count = static_cast<std::uint64_t>(num)](std::uint64_t iteration) noexcept {
        return iteration >= count;
    });
}

template <mutable_graph_holder Gh, typename Tuple, module_predicate P>
    requires (std::same_as<Gh, std::decay_t<Gh>> && capturable<P> && tuple_constructible_from<Gh, Tuple&&>)
inline TaskObject<Gh> FlowBuilder::emplace_object(Tuple&& args, P&& pred) {
    return std::apply([this, &pred](auto&&... values) -> TaskObject<Gh> {
        auto [work, object] = make_module_object<Gh>(
            std::addressof(m_graph),
            std::forward<P>(pred),
            std::forward<decltype(values)>(values)...
            );

        // 原地构造的持有者也可能借用当前图；在插入前检查并销毁非法节点。
        if (std::addressof(detail::to_graph(object)) == std::addressof(m_graph)) [[unlikely]] {
            tfl::destroy(work);
            TFL_THROW(Exception{"FlowBuilder::emplace_object: module cannot reference its own graph."});
        }

        return TaskObject<Gh>{Task{m_graph.emplace(work)}, object};
    }, std::forward<Tuple>(args));
}

inline void FlowBuilder::erase(Task task) noexcept {
    m_graph.erase(task.m_work);
}

template <typename... Ts>
    requires (sizeof...(Ts) > 0) && (std::derived_from<std::remove_cvref_t<Ts>, Task> && ...)
inline void FlowBuilder::erase(Ts&&... tasks) noexcept {
    (m_graph.erase(tasks.m_work), ...);
}

inline std::size_t FlowBuilder::hash_value() const noexcept {
    return std::hash<const Graph*>{}(std::addressof(m_graph));
}

inline void FlowBuilder::clear() noexcept {
    m_graph.clear();
}

inline bool FlowBuilder::empty() const noexcept {
    return m_graph.empty();
}

inline std::size_t FlowBuilder::size() const noexcept {
    return m_graph.size();
}

template <typename F>
    requires std::invocable<F&, Task>
inline void FlowBuilder::for_each(F&& visitor) noexcept(std::is_nothrow_invocable_v<F&, Task>) {
    for (Work* work : m_graph.m_works) {
        std::invoke(visitor, Task{work});
    }
}

template <bool Check, std::ranges::forward_range R>
    requires std::derived_from<std::remove_cvref_t<std::ranges::range_reference_t<R>>, Task>
inline void FlowBuilder::linearize(R&& tasks) {
    auto current = std::ranges::begin(tasks);
    const auto last = std::ranges::end(tasks);

    // 空范围不包含任何可串联任务。
    if (current == last) {
        return;
    }

    // current 指向当前任务，next 始终指向它的下一个任务。
    auto next = current;

    for (++next; next != last; ++current, ++next) {
        (*current).m_work->template _precede<Check>((*next).m_work);
    }
}

template <bool Check, typename... Ts>
    requires (sizeof...(Ts) > 1) && (std::derived_from<std::remove_cvref_t<Ts>, Task> && ...)
inline void FlowBuilder::linearize(Ts&&... tasks) {
    const std::array<Work*, sizeof...(Ts)> works{tasks.m_work...};

    for (std::size_t i = 1; i < works.size(); ++i) {
        works[i - 1]->template _precede<Check>(works[i]);
    }
}

template <bool Check>
inline void FlowBuilder::linearize(std::initializer_list<Task> tasks) {
    this->template linearize<Check, std::initializer_list<Task>&>(tasks);
}

}  // namespace tfl
