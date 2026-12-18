/// @file traits.hpp
/// @brief 类型概念与萃取 —— 框架的 C++20 concepts 集中定义。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <concepts>
#include <functional>
#include <type_traits>
#include <version>
#include <coroutine>
#include <string>
#include <memory>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <utility>

#include "forward.hpp"

namespace tfl {

// ── callable 与捕获存储规则 ──────────────────────────────────────────
// 任务 callable 直接保存自身，执行参数由 callable 自行捕获。
// captured_t 用于需要持有或借用外部对象的内部存储:
// 1. 普通左值 → reference_wrapper<T>
// 2. 普通右值 → decay_t<T>
//
// 速查表:
// | 输入                              | 结果                         |
// |-----------------------------------|------------------------------|
// | std::ref(x)                       | reference_wrapper<T>         |
// | std::cref(x)                      | reference_wrapper<const T>   |
// | T& / const T&                     | reference_wrapper<T>         |
// | T&&                               | T                            |
// | T                                 | T                            |

namespace detail {

/// @brief 将未匹配成完整信号量/计数对的参数序列判定为 false。
/// @tparam Ts 待验证的完整参数序列。
template <typename... Ts>
struct is_sem_count_seq : std::false_type {};

/// @brief 将空序列作为递归终点判定为合法的信号量/计数序列。
template <>
struct is_sem_count_seq<> : std::true_type {};

/// @brief 逐对验证 `Semaphore` 左值引用和可转换为 `size_t` 的计数。
/// @tparam S 当前信号量参数类型。
/// @tparam C 当前计数参数类型。
/// @tparam Rest 尚待递归验证的剩余参数。
template <typename S, typename C, typename... Rest>
struct is_sem_count_seq<S, C, Rest...>
    : std::bool_constant<
          std::is_lvalue_reference_v<S>
          && std::same_as<std::remove_reference_t<S>, Semaphore>
          && std::convertible_to<C, std::size_t>
          && is_sem_count_seq<Rest...>::value
          > {};

// ============================================================================
// reference_wrapper 探测
// ============================================================================

/// @brief 将普通类型判定为非 `std::reference_wrapper` 的内部类型萃取。
/// @tparam T 待检测类型。
template <typename T>
struct is_reference_wrapper : std::false_type {};

/// @brief 识别 `std::reference_wrapper<T>` 并保留其被引用类型参数。
/// @tparam T 包装器引用的对象类型。
template <typename T>
struct is_reference_wrapper<std::reference_wrapper<T>> : std::true_type {};

template <typename T>
inline constexpr bool is_reference_wrapper_v = is_reference_wrapper<std::remove_cvref_t<T>>::value;

// ============================================================================
// 捕获存储
// ============================================================================

/// @brief 根据实参值类别选择非拥有引用包装或衰减值存储。
/// @tparam T 原始实参类型。
template <typename T>
using captured_t = std::conditional_t<is_reference_wrapper_v<T>,
                                      std::decay_t<T>,
                                      std::conditional_t<std::is_lvalue_reference_v<T>,
                                                         std::reference_wrapper<std::remove_reference_t<T>>,
                                                         std::decay_t<T>>>;

static_assert(std::same_as<captured_t<int>, int>);
static_assert(std::same_as<captured_t<int&&>, int>);
static_assert(std::same_as<captured_t<int&>, std::reference_wrapper<int>>);
static_assert(std::same_as<captured_t<const int&>, std::reference_wrapper<const int>>);
static_assert(std::same_as<captured_t<std::reference_wrapper<int>&>, std::reference_wrapper<int>>);
static_assert(std::same_as<captured_t<std::unique_ptr<int>>, std::unique_ptr<int>>);
static_assert(std::same_as<captured_t<std::unique_ptr<int>&>, std::reference_wrapper<std::unique_ptr<int>>>);
static_assert(std::same_as<captured_t<Flow&>, std::reference_wrapper<Flow>>);

/// @brief 将实参转换为可存储表示。
/// @warning 普通左值按非拥有引用保存，调用方必须保证其生命周期。
template <typename T>
    requires std::constructible_from<captured_t<T>, T>
[[nodiscard]] constexpr auto capture(T&& value) noexcept(std::is_nothrow_constructible_v<captured_t<T>, T>) -> captured_t<T> {
    if constexpr (is_reference_wrapper_v<T>) {
        return std::forward<T>(value);
    } else if constexpr (std::is_lvalue_reference_v<T>) {
        return std::ref(value);
    } else {
        return std::forward<T>(value);
    }
}

/// @brief 从捕获存储中借出可调用的左值引用。
template <typename T>
[[nodiscard]] constexpr decltype(auto) borrow(T& value) noexcept {
    if constexpr (is_reference_wrapper_v<T>) {
        return value.get();
    } else {
        return (value);
    }
}

}  // namespace detail

/// @brief 检测单个实参能否按值持久化存储。
///
/// 框架使用 `std::decay_t<T>` 作为存储类型：
///   1. 普通左值需要能够复制到存储对象；
///   2. 普通右值需要能够移动或复制到存储对象；
///   3. `std::ref` 或 `std::cref` 产生的 reference_wrapper 按值保存包装器。
///
/// @note 该约束直接检查下面的构造是否合法：
///       `std::decay_t<T>(std::forward<T>(value))`
template <typename T>
concept capturable_one = std::constructible_from<std::decay_t<T>, T>;

/// @brief 检测参数包中的所有实参能否按值持久化存储。
template <typename... Ts>
concept capturable = (capturable_one<Ts> && ...);

static_assert(capturable<int>);
static_assert(capturable<int&>);
static_assert(capturable<const int&>);
static_assert(capturable<std::string&&>);
static_assert(capturable<std::unique_ptr<int>>);
static_assert(capturable<std::unique_ptr<int>&&>);
static_assert(!capturable<std::unique_ptr<int>&>);
static_assert(capturable<std::reference_wrapper<std::unique_ptr<int>>>);
static_assert(capturable<std::reference_wrapper<int>>);


/// @brief 检查是否为有效的回调类型（返回 void）。
template <typename C, typename... Args>
concept callback = std::invocable<std::decay_t<C>&, Args...> &&
                   std::same_as<std::invoke_result_t<std::decay_t<C>&, Args...>, void>;

/// @brief 表示可默认构造、无状态且调用后不执行任何操作的完成回调。
///
/// 用作可选回调的缺省类型，不保存资源且调用保证不抛异常。
struct noop_callback {
    constexpr void operator()() const noexcept {}
};

/// @brief 约束谓词按指定参数类型和值类别调用，并返回 bool。
template <typename P, typename... Args>
concept predicate = std::invocable<std::decay_t<P>&, Args...> &&
                    std::same_as<std::invoke_result_t<std::decay_t<P>&, Args...>, bool>;

/// @brief 约束谓词调用不抛出异常。
template <typename P, typename... Args>
concept noexcept_predicate = predicate<P, Args...> &&
                             std::is_nothrow_invocable_v<std::decay_t<P>&, Args...>;

/// @brief 子图的执行次数和从 0 开始的迭代索引类型。
using iteration_t = std::uintmax_t;

/// @brief 子图终止谓词，接收当前迭代索引，返回 true 时结束执行。
template <typename P>
concept module_predicate = predicate<P, const iteration_t&> &&
                           !callback<P>;

/// @brief 约束子图终止谓词调用不抛出异常。
template <typename P>
concept noexcept_module_predicate = module_predicate<P> &&
                                    std::is_nothrow_invocable_v<std::decay_t<P>&, const iteration_t&>;

namespace detail {

/// @brief 按值保存子图的执行次数，达到上限时终止迭代。
class module_iteration_limit {
public:
    template <std::integral I>
    explicit constexpr module_iteration_limit(I num) noexcept : m_count(static_cast<iteration_t>(num)) {}

    [[nodiscard]] constexpr bool operator()(iteration_t iteration) const noexcept {
        return iteration >= m_count;
    }

private:
    iteration_t m_count;
};

static_assert(noexcept_module_predicate<module_iteration_limit>);

}  // namespace detail

static_assert(predicate<decltype([]{ return true; })>);
static_assert(!predicate<decltype([]{})>);

static_assert(predicate<decltype([](iteration_t&) { return true; }), iteration_t&>);
static_assert(!predicate<decltype([](iteration_t&) { return true; }), iteration_t>);

static_assert(module_predicate<decltype([](iteration_t) { return true; })>);
static_assert(module_predicate<decltype([](const iteration_t) { return true; })>);
static_assert(module_predicate<decltype([](const iteration_t&) { return true; })>);

static_assert(!module_predicate<decltype([](iteration_t&) { return true; })>);
static_assert(!module_predicate<decltype([](iteration_t&&) { return true; })>);
static_assert(!module_predicate<decltype([](const iteration_t&&) { return true; })>);
static_assert(!module_predicate<decltype([] { return true; })>);
static_assert(!module_predicate<decltype([](iteration_t) { return 0; })>);

static_assert(noexcept_module_predicate<decltype([](iteration_t) noexcept { return true; })>);
static_assert(!noexcept_module_predicate<decltype([](iteration_t) { return true; })>);

static_assert(callback<decltype([]{})>);
static_assert(!callback<decltype([]{ return true; })>);

// ============================================================================
// Graph Holder：图持有者与访问约束
// ============================================================================

namespace detail {

/// @brief 检测 R 是否为可直接转换为 G& 的 Graph 左值引用。
/// @note 指针转换允许添加 const 限定，并排除用户定义的代理转换。
template <typename R, typename G>
concept graph_reference = std::is_lvalue_reference_v<R> &&
                          std::convertible_to<std::add_pointer_t<std::remove_reference_t<R>>, G*>;

} // namespace detail

/// @brief 约束类型为 Graph 或具有完整图访问接口的持有者。
///
/// 两种 graph() 调用都须为 noexcept。非 const 对象须返回 Graph&，
/// const 对象可返回 const Graph& 或 Graph&，供只读访问。
/// @note 本概念识别类型契约，忽略实参的 cv/ref 修饰。
template <typename Gh>
concept graph_holder = std::same_as<std::remove_cvref_t<Gh>, Graph> ||
                       requires(std::remove_cvref_t<Gh>& gh, const std::remove_cvref_t<Gh>& cgh) {
                           { gh.graph() } noexcept -> detail::graph_reference<Graph>;
                           { cgh.graph() } noexcept -> detail::graph_reference<const Graph>;
                       };

/// @brief 约束类型为可通过非 const、非 volatile 对象获取可修改 Graph 的持有者。
/// @note 接受可修改持有者的左值和右值，用于需要修改 Graph 运行状态或图结构的接口。
template <typename Gh>
concept mutable_graph_holder = graph_holder<Gh> &&
                               std::same_as<std::remove_reference_t<Gh>, std::remove_cvref_t<Gh>>;

namespace detail {

/// @brief 从可修改的图持有者获取 Graph 引用。
template <mutable_graph_holder Gh>
[[nodiscard]] inline auto to_graph(Gh& gh) noexcept -> Graph& {
    if constexpr (std::same_as<std::remove_cvref_t<Gh>, Graph>) {
        return gh;
    } else {
        return gh.graph();
    }
}

/// @brief 从图持有者获取只读 Graph 引用。
template <graph_holder Gh>
    requires (!std::is_volatile_v<std::remove_reference_t<Gh>>)
[[nodiscard]] inline auto to_graph(const Gh& gh) noexcept -> const Graph& {
    if constexpr (std::same_as<std::remove_cvref_t<Gh>, Graph>) {
        return gh;
    } else {
        return gh.graph();
    }
}

/// @brief 图引用只能从左值持有者借用，以免临时持有者销毁后引用悬空。
/// @note 单独推导实参类型，显式指定引用类型时也能识别右值。
template <typename = void, typename Arg>
void to_graph(const Arg&&) = delete;

/// @brief 检测返回类型是否满足协程返回对象协议。
template <typename R>
concept coroutine_returnable = requires {
    typename std::coroutine_traits<std::remove_cvref_t<R>>::promise_type;
};

/// @brief 从 CoroTask<R> 提取协程最终结果类型 R。
template <typename T>
struct coro_task_result;

template <typename R>
struct coro_task_result<CoroTask<R>> {
    using type = R;
};

/// @brief 从 CoroTask<R>（允许 cv/ref 修饰）提取结果类型 R。
template <typename T>
using coro_task_result_t = typename coro_task_result<std::remove_cvref_t<T>>::type;

} // namespace detail

/// @brief 检测类型是否为框架支持的 CoroTask<R>（忽略 cv/ref 修饰）。
template <typename T>
concept coro_task = requires {
    typename detail::coro_task_result_t<T>;
};

// ============================================================================
// 返回类型推导
// ============================================================================

/// @brief 普通 callable 的返回类型。
template <typename T>
using basic_return_t = std::invoke_result_t<std::decay_t<T>&>;

/// @brief 单目标分支 callable 的返回类型。
template <typename T>
using branch_return_t = std::invoke_result_t<std::decay_t<T>&, Branch&>;

/// @brief 多目标分支 callable 的返回类型。
template <typename T>
using multi_branch_return_t = std::invoke_result_t<std::decay_t<T>&, MultiBranch&>;

/// @brief 单目标跳转 callable 的返回类型。
template <typename T>
using jump_return_t = std::invoke_result_t<std::decay_t<T>&, Jump&>;

/// @brief 多目标跳转 callable 的返回类型。
template <typename T>
using multi_jump_return_t = std::invoke_result_t<std::decay_t<T>&, MultiJump&>;

/// @brief Runtime callable 的返回类型。
template <typename T>
using runtime_return_t = std::invoke_result_t<std::decay_t<T>&, Runtime&>;

/// @brief SubFlow callable 的返回类型。
template <typename T>
using subflow_return_t = std::invoke_result_t<std::decay_t<T>&, SubFlow&>;

/// @brief Coroutine callable 的返回类型。
template <typename T>
using coro_return_t = std::invoke_result_t<std::decay_t<T>&, Coro&>;

/// @brief Coroutine callable 的最终结果类型。
template <typename T>
    requires coro_task<coro_return_t<T>>
using coro_result_t = detail::coro_task_result_t<coro_return_t<T>>;

// ============================================================================
//  任务 callable 概念
//
//  每类 callable 只接收自身所需的执行上下文。
//  返回协程对象的 callable 不进入普通任务路径。
// ============================================================================

/// @brief `f()` 可调用 —— 普通同步任务签名。
template <typename T>
concept basic_invocable = std::invocable<std::decay_t<T>&> && !detail::coroutine_returnable<basic_return_t<T>>;

/// @brief `f(Branch&)` 可调用 —— 单目标条件分支任务签名。
template <typename T>
concept branch_invocable = std::invocable<std::decay_t<T>&, Branch&> && !detail::coroutine_returnable<branch_return_t<T>>;

/// @brief `f(MultiBranch&)` 可调用 —— 多目标广播分支任务签名。
template <typename T>
concept multi_branch_invocable = std::invocable<std::decay_t<T>&, MultiBranch&> && !detail::coroutine_returnable<multi_branch_return_t<T>>;

/// @brief `f(Jump&)` 可调用 —— 单目标强制跳转任务签名。
template <typename T>
concept jump_invocable = std::invocable<std::decay_t<T>&, Jump&> && !detail::coroutine_returnable<jump_return_t<T>>;

/// @brief `f(MultiJump&)` 可调用 —— 多目标广播跳转任务签名。
template <typename T>
concept multi_jump_invocable = std::invocable<std::decay_t<T>&, MultiJump&> && !detail::coroutine_returnable<multi_jump_return_t<T>>;

/// @brief `f(Runtime&)` 可调用 —— 运行时动态调度任务签名。
template <typename T>
concept runtime_invocable = std::invocable<std::decay_t<T>&, Runtime&> && !detail::coroutine_returnable<runtime_return_t<T>>;

/// @brief `f(SubFlow&)` 可调用。
template <typename T>
concept subflow_invocable = std::invocable<std::decay_t<T>&, SubFlow&> && !detail::coroutine_returnable<subflow_return_t<T>>;

/// @brief `f(Coro&)` 可调用，并按值返回无 cv 限定的 CoroTask 以转交帧所有权。
template <typename T>
concept coro_invocable = std::invocable<std::decay_t<T>&, Coro&> && coro_task<coro_return_t<T>> &&
                         std::same_as<coro_return_t<T>, std::remove_cvref_t<coro_return_t<T>>>;

/// @brief 约束 `Ts...` 为 `{Semaphore, count, Semaphore, count, ...}` 交替序列。
template <typename... Ts>
concept sem_count_sequence = detail::is_sem_count_seq<Ts...>::value;

/// @brief 将一次任务创建所需的 callable 和参数按衰减类型组合保存为元组。
///
/// `pack` 按值拥有内部元素，用于批量 `emplace` 时延后展开；左值也会被复制而非借用。
///
/// @tparam Ts 构造时推导出的原始参数类型。
template <typename... Ts>
struct pack {
    /// @brief 退化后的内部存储类型。
    using tuple_type = std::tuple<std::decay_t<Ts>...>;

    tuple_type data;

    /// @brief 按衰减规则保存全部参数。
    /// @param args 要保存的 callable 及其参数。
    constexpr pack(Ts&&... args)
        : data(std::forward<Ts>(args)...) {}
};

/// @brief 为 `pack{args...}` 推导原始参数类型。
/// @note 内部 tuple 负责对推导结果执行衰减。
template <typename... Ts>
pack(Ts&&...) -> pack<Ts...>;

// ============================================================================
// pack 探测
// ============================================================================

namespace detail {

/// @brief 将任意普通类型判定为非 `tfl::pack` 的内部类型萃取。
/// @tparam T 待检测类型。
template <typename T>
struct is_pack_impl : std::false_type {};

/// @brief 识别任意参数列表的 `tfl::pack` 特化。
/// @tparam Args `pack` 保存的参数类型。
template <typename... Args>
struct is_pack_impl<pack<Args...>> : std::true_type {};

}  // namespace detail

/// @brief 约束类型为 `tfl::pack`。
template <typename T>
concept task_pack = detail::is_pack_impl<std::remove_cvref_t<T>>::value;

// ============================================================================
// AsyncFuture —— 类型识别
// ============================================================================

template <typename T>
concept async_future = requires {typename std::remove_cvref_t<T>::result_type;} &&
                       std::derived_from<std::remove_cvref_t<T>, AsyncFuture<typename std::remove_cvref_t<T>::result_type>>;

// ============================================================================
// AsyncTask —— 类型识别
// ============================================================================

template <typename T>
struct is_async_task : std::false_type {};

template <typename R>
struct is_async_task<AsyncTask<R>> : std::true_type {};

template <typename T>
inline constexpr bool is_async_task_v = is_async_task<std::remove_cvref_t<T>>::value;

template <typename T>
concept async_task = is_async_task_v<T>;

// ============================================================================
// 转发返回类型
// ============================================================================

template <typename T>
using forward_return_t = std::conditional_t<std::is_lvalue_reference_v<T>, T, std::remove_cvref_t<T>>;

// ============================================================================
// Tuple 构造约束
// ============================================================================

/// @brief 判断指定类型是否为未经 cv/ref 修饰的 std::tuple 特化。
template <typename T>
inline constexpr bool is_tuple_v = false;

template <typename... Ts>
inline constexpr bool is_tuple_v<std::tuple<Ts...>> = true;

namespace detail {

template <typename T, typename Tuple, std::size_t... I>
consteval bool tuple_constructible(std::index_sequence<I...>) {
    return requires {
        requires std::constructible_from<T, decltype(std::get<I>(std::declval<Tuple>()))...>;
    };
}

} // namespace detail

/// @brief 判断按照 Tuple 的实际 cv/ref 属性展开元素后，能否构造 T。
/// @tparam T 待构造的目标类型。
/// @tparam Tuple 参数 tuple 的类型，保留实际传递时的 cv/ref 属性。
/// @note 用于转发引用参数时，应传入 Tuple&&。
/// @note 元素访问不合法或无法构造 T 时，约束结果为 false。
template <typename T, typename Tuple>
concept tuple_constructible_from = is_tuple_v<std::remove_cvref_t<Tuple>> &&
    detail::tuple_constructible<T, Tuple>(std::make_index_sequence<std::tuple_size_v<std::remove_cvref_t<Tuple>>>{});

} // namespace tfl
