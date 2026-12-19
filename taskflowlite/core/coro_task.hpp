/// @file coro_task.hpp
/// @brief CoroTask —— Coroutine Frame、结果存储与 Promise 管理。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <concepts>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

#include "coro.hpp"
#include "coro_awaiter.hpp"
#include "forward.hpp"
#include "memory_pool.hpp"
#include "result_slot.hpp"
#include "traits.hpp"
#include "macros.hpp"

namespace tfl {

/// @brief 独占 Coroutine frame 的返回对象；子协程由 Coro::call() 对称转移。
///
/// CoroTask 必须由包含非 const Coro& 参数的协程函数创建，并自动绑定第一个 Coro&。
/// 默认构造、移动、显式回收和结果访问仅供 Coro 与内部 Invoker 使用。
/// 用户通过协程函数返回 CoroTask；不可手动移动或 _reset() 改变 Frame 的回收顺序。
/// 子协程只能通过 Coro::call() 对称转移；CoroTask 不提供 operator co_await。
/// Frame 的原始存储由共享内存池管理，挂起和恢复期间保持有效。
/// CoroTask 可交给 TFL 的 CoroInvoker 管理，外部唤醒只能通过 CoroToken::resume() 进入 Executor。
/// @warning 所属 Coro 和所有借用对象必须覆盖 Frame 的生命周期。
///
/// @tparam R 返回值类型，支持普通对象、左值引用和 void。
template <typename R = void>
class CoroTask final {
    static_assert(!std::is_rvalue_reference_v<R>, "CoroTask does not support rvalue reference results");

    TFL_WORK_SUBCLASS_FRIENDS;

    friend class Coro;

public:
    /// @brief 编译器通过 coroutine_traits 查找的 Promise 类型，必须公开可访问。
    struct promise_type;

    using result_type = R;

    CoroTask(const CoroTask&) = delete;
    CoroTask& operator=(const CoroTask&) = delete;

    ~CoroTask() noexcept {
        _reset();
    }

private:
    using handle_type = std::coroutine_handle<promise_type>;

    /// @brief 仅允许内部 Invoker 构造尚未绑定 Coroutine frame 的空任务。
    /// @note 用户不能直接构造 CoroTask；有效任务只能由 Promise 创建。
    CoroTask() noexcept = default;

    CoroTask(CoroTask&& other) noexcept
        : m_handle{std::exchange(other.m_handle, {})} {}

    CoroTask& operator=(CoroTask&& other) noexcept {
        if (this != std::addressof(other)) {
            _reset();
            m_handle = std::exchange(other.m_handle, {});
        }
        return *this;
    }

    explicit CoroTask(handle_type handle) noexcept : m_handle{handle} {
        TFL_ASSERT(m_handle);
    }

    /// @brief 是否拥有 Coroutine frame。
    [[nodiscard]] bool _valid() const noexcept {
        return static_cast<bool>(m_handle);
    }

    [[nodiscard]] explicit operator bool() const noexcept {
        return _valid();
    }

    /// @brief Coroutine 是否到达 final_suspend。
    [[nodiscard]] bool _done() const noexcept {
        return m_handle && m_handle.done();
    }

    /// @brief 获取 Coroutine 结果，并传播未处理异常。
    ///
    /// @pre Coroutine 已完成。
    R _result() {
        TFL_ASSERT(_done());

        if (auto eptr = m_handle.promise()._exception()) [[unlikely]] {
            std::rethrow_exception(eptr);
        }

        return _take_result();
    }

    /// @brief 查看已完成 Coroutine 捕获的异常，不清除异常。
    /// @pre Coroutine 已完成。
    [[nodiscard]] std::exception_ptr _exception() const noexcept {
        TFL_ASSERT(_done());
        return m_handle.promise()._exception();
    }

    /// @brief 销毁 Coroutine frame。
    /// @pre Coroutine 不在运行，且没有未完成的外部恢复操作。
    void _reset() noexcept {
        auto handle = std::exchange(m_handle, handle_type{});
        if (handle) {
            handle.destroy();
        }
    }

    /// @brief 观察根协程句柄，不转移 frame 所有权。
    [[nodiscard]] handle_type _handle() const noexcept {
        TFL_ASSERT(m_handle);
        return m_handle;
    }

    /// @brief 取出根协程异常，由 CoroInvoker 在完成后调用。
    [[nodiscard]] std::exception_ptr _take_exception() noexcept {
        TFL_ASSERT(_done());
        return m_handle.promise()._take_exception();
    }

    /// @brief 直接取出 Coroutine 结果，不检查异常；供根任务 Invoker 使用。
    /// @pre Coroutine 已完成，且不存在未处理异常。
    [[nodiscard]] decltype(auto) _take_result() noexcept {
        TFL_ASSERT(_done());
        return std::move(m_handle.promise()).take();
    }

private:
    handle_type m_handle{};
};

// ============================================================================
// CoroTask<R>::promise_type
// ============================================================================

template <typename R>
struct CoroTask<R>::promise_type : ResultSlot<R> {
private:
    template <typename>
    friend class CoroTask;

    friend class Coro;

    /// @brief 从协程函数参数中查找第一个非 const Coro&。
    /// @note Promise 构造收到的协程参数为左值；这里只借用查找，不转移参数。
    template <typename T, typename... Rest>
    [[nodiscard]] static Coro& _find_coro(T& value, Rest&... rest) noexcept {
        if constexpr (std::same_as<T, Coro>) {
            return value;
        } else {
            static_assert(sizeof...(Rest) > 0, "CoroTask coroutine requires a Coro& argument");
            if constexpr (sizeof...(Rest) > 0) {
                return _find_coro(rest...);
            }
        }
    }

    /// @brief 子协程对称转移到父协程；根协程通知当前 Invoker 已完成。
    /// @note 正常返回和未处理异常均经过此处；完成不代表执行成功。
    struct FinalAwaiter : std::suspend_always {
        [[nodiscard]] std::coroutine_handle<> await_suspend(handle_type handle) const noexcept {
            auto& promise = handle.promise();
            if (auto continuation = promise.m_continuation) {
                return continuation;
            }

            TFL_ASSERT(promise.m_coro.m_completion_flag);
            *promise.m_coro.m_completion_flag = true;
            return std::noop_coroutine();
        }
    };

public:
    /// @brief 从全局共享内存池申请 Coroutine Frame 的原始存储。
    /// @note 不依赖协程参数、所属 Coro 或当前 Worker。
    [[nodiscard]] static void* operator new(std::size_t size) {
        return default_memory_pool.allocate(size, alignof(promise_type));
    }

    /// @brief 支持传递实际 Frame 对齐的编译器。
    [[nodiscard]] static void* operator new(std::size_t size, std::align_val_t align) {
        return default_memory_pool.allocate(size, static_cast<std::size_t>(align));
    }

/// @brief 根据编译器提供的 Frame 尺寸归还原始存储。
#if defined(__clang__)
    static void operator delete(void* pointer, std::size_t size,
                                std::align_val_t align = std::align_val_t{alignof(promise_type)}) noexcept {
        default_memory_pool.deallocate(pointer, size, static_cast<std::size_t>(align));
    }
#else
    static void operator delete(void* pointer, std::size_t size) noexcept {
        operator delete(pointer, size, std::align_val_t{alignof(promise_type)});
    }

    static void operator delete(void* pointer, std::size_t size, std::align_val_t align) noexcept {
        default_memory_pool.deallocate(pointer, size, static_cast<std::size_t>(align));
    }
#endif

    promise_type() = delete;

    /// @brief 创建 Promise 时自动绑定协程函数参数中的第一个非 const Coro&。
    /// @note 结果槽构造可能抛异常，此时由 Coroutine 创建路径回收已申请的 Frame。
    /// @note 使用左值引用，避开 GCC PR115550 对隐式对象参数的转发引用推导问题。
    template <typename... Args>
    explicit promise_type(Args&... args) noexcept(std::is_nothrow_default_constructible_v<ResultSlot<R>>)
        : m_coro{_find_coro(args...)} {}

    [[nodiscard]] CoroTask get_return_object() noexcept {
        return CoroTask{handle_type::from_promise(*this)};
    }

    [[nodiscard]] std::suspend_always initial_suspend() const noexcept {
        return {};
    }

    [[nodiscard]] FinalAwaiter final_suspend() const noexcept {
        return {};
    }

    void unhandled_exception() noexcept {
        m_exception = std::current_exception();
    }

    /// @brief 把 TFL 自定义操作转换为 CoroAwaiter。
    template <CoroOperation A>
        requires std::constructible_from<A, A&&>
    [[nodiscard]] auto await_transform(A&& op) {
        return CoroAwaiter<A>{m_coro, std::forward<A>(op)};
    }

    /// @brief 校验所属 Coro，以引用传递让出操作。
    [[nodiscard]] Coro::YieldOperation& await_transform(Coro::YieldOperation& op) {
        if (std::addressof(op.m_coro) != std::addressof(m_coro)) [[unlikely]] {
            TFL_THROW(Exception{"CoroTask: YieldOperation belongs to another Coro."});
        }
        return op;
    }

    [[nodiscard]] Coro::YieldOperation&& await_transform(Coro::YieldOperation&& op) {
        return std::move(await_transform(op));
    }

    /// @brief 复用外部等待协议，借用当前 co_await 表达式中的注册函数。
    template <typename F>
    [[nodiscard]] auto await_transform(Coro::SuspendOperation<F>& op) {
        if (std::addressof(op.m_coro) != std::addressof(m_coro)) [[unlikely]] {
            TFL_THROW(Exception{"CoroTask: SuspendOperation belongs to another Coro."});
        }
        return CoroAwaiter<Coro::SuspendOperation<F>&>{m_coro, op};
    }

    template <typename F>
    [[nodiscard]] auto await_transform(Coro::SuspendOperation<F>&& op) {
        return await_transform(op);
    }

    /// @brief 校验并透传同一 Coro 的延迟协程调用。
    template <typename T>
    [[nodiscard]] Coro::CallOperation<T>& await_transform(Coro::CallOperation<T>& op) {
        if (std::addressof(op.m_coro) != std::addressof(m_coro)) [[unlikely]] {
            TFL_THROW(Exception{"CoroTask: CallOperation belongs to another Coro."});
        }

        return op;
    }

    /// @brief 校验并透传右值 CallOperation，不移动操作对象。
    template <typename T>
    [[nodiscard]] Coro::CallOperation<T>&& await_transform(Coro::CallOperation<T>&& op) {
        return std::move(await_transform(op));
    }

    /// @brief 校验并透传左值 JoinOperation，不复制操作对象。
    [[nodiscard]] Coro::JoinOperation& await_transform(Coro::JoinOperation& op) {
        if (std::addressof(op.m_coro) != std::addressof(m_coro)) [[unlikely]] {
            TFL_THROW(Exception{"CoroTask: JoinOperation belongs to another Coro."});
        }

        return op;
    }

    /// @brief 校验并透传右值 JoinOperation，不移动操作对象。
    [[nodiscard]] Coro::JoinOperation&& await_transform(Coro::JoinOperation&& op) {
        return std::move(await_transform(op));
    }

    /// @brief 校验并透传左值 RunOperation，不复制操作对象。
    template <mutable_graph_holder... Ghs>
    [[nodiscard]] Coro::RunOperation<Ghs...>& await_transform(Coro::RunOperation<Ghs...>& op) {
        if (std::addressof(op.m_coro) != std::addressof(m_coro)) [[unlikely]] {
            TFL_THROW(Exception{"CoroTask: RunOperation belongs to another Coro."});
        }

        return op;
    }

    /// @brief 校验并透传右值 RunOperation，不移动操作对象。
    template <mutable_graph_holder... Ghs>
    [[nodiscard]] Coro::RunOperation<Ghs...>&& await_transform(Coro::RunOperation<Ghs...>&& op) {
        return std::move(await_transform(op));
    }

    /// @brief 校验并透传左值 SilentForkOperation，不复制操作对象。
    [[nodiscard]] Coro::SilentForkOperation& await_transform(Coro::SilentForkOperation& op) {
        if (std::addressof(op.m_coro) != std::addressof(m_coro)) [[unlikely]] {
            TFL_THROW(Exception{"CoroTask: SilentForkOperation belongs to another Coro."});
        }

        return op;
    }

    /// @brief 校验并透传右值 SilentForkOperation，不移动操作对象。
    [[nodiscard]] Coro::SilentForkOperation&& await_transform(Coro::SilentForkOperation&& op) {
        return std::move(await_transform(op));
    }

    /// @brief 校验并透传左值 ForkOperation，不复制操作对象。
    template <typename T, async_future... Deps>
    [[nodiscard]] Coro::ForkOperation<T, Deps...>& await_transform(Coro::ForkOperation<T, Deps...>& op) {
        if (std::addressof(op.m_coro) != std::addressof(m_coro)) [[unlikely]] {
            TFL_THROW(Exception{"CoroTask: ForkOperation belongs to another Coro."});
        }

        return op;
    }

    /// @brief 校验并透传右值 ForkOperation，不移动操作对象。
    template <typename T, async_future... Deps>
    [[nodiscard]] Coro::ForkOperation<T, Deps...>&& await_transform(Coro::ForkOperation<T, Deps...>&& op) {
        return std::move(await_transform(op));
    }

private:
    void _set_continuation(std::coroutine_handle<> parent) noexcept {
        TFL_ASSERT(parent);
        TFL_ASSERT(!m_continuation);
        m_continuation = parent;
    }

    [[nodiscard]] std::exception_ptr _exception() const noexcept {
        return m_exception;
    }

    [[nodiscard]] std::exception_ptr _take_exception() noexcept {
        return std::exchange(m_exception, {});
    }

private:
    Coro& m_coro;
    std::coroutine_handle<> m_continuation{};
    std::exception_ptr m_exception{};
};

} // namespace tfl

