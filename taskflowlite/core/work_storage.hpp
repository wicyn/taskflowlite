/// @file work_storage.hpp
/// @brief 异步任务的拓扑状态与结果存储，提供 TopologyStorage 和 ResultStorage。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <memory>
#include <type_traits>
#include <utility>

#include "result_slot.hpp"
#include "topology.hpp"

namespace tfl {

/// @brief 为异步任务按值存储一个与任务生命周期一致的 `Topology`。
///
/// storage 拥有拓扑控制块，但不拥有传入的父 Topology 和 Executor。
/// SilentAsync、Async 和 AsyncTask 任务通过继承该类获得独立拓扑状态。
class TopologyStorage {
public:
    /// @brief 获取内部 Topology 的可修改地址。
    /// @return 在当前 storage 生命周期内有效的非空指针。
    [[nodiscard]] Topology* get_topology() noexcept {
        return std::addressof(m_topology);
    }

    /// @brief 获取内部 Topology 的只读地址。
    /// @return 在当前 storage 生命周期内有效的非空指针。
    [[nodiscard]] const Topology* get_topology() const noexcept {
        return std::addressof(m_topology);
    }

protected:
    /// @brief 构造绑定父拓扑和 Executor 的独立拓扑状态。
    /// @param parent_topology 父 Topology；为空表示不继承父拓扑的停止请求。
    /// @param executor 非拥有 Executor 引用；构造时绑定，绑定后不可更换。
    /// @pre executor 必须在任务执行期间及通过拓扑访问它时保持有效。
    /// @pre parent_topology 必须在任务仍可能访问其父拓扑链期间保持有效。
    explicit TopologyStorage(Executor& executor, Topology* parent_topology = nullptr) noexcept
        : m_topology{executor, parent_topology} {}

    ~TopologyStorage() noexcept = default;

private:
    Topology m_topology;
};


/// @brief 为需要结果通道的异步任务按值存储 `Topology` 和 `ResultSlot<R>`。
///
/// Async 和 AsyncTask 任务共享该存储层；两者的区别由各自生命周期和
/// tear-down 协议决定，而不是由结果存储方式决定。
///
/// @tparam R 任务返回类型。
template <typename R>
class ResultStorage : public TopologyStorage {
public:
    using result_type = R;

    /// @brief 获取内部结果槽的可修改地址。
    /// @return 在当前 storage 生命周期内有效的非空指针。
    [[nodiscard]] ResultSlot<R>* get_result_slot() noexcept {
        return std::addressof(m_result);
    }

    /// @brief 获取内部结果槽的只读地址。
    /// @return 在当前 storage 生命周期内有效的非空指针。
    [[nodiscard]] const ResultSlot<R>* get_result_slot() const noexcept {
        return std::addressof(m_result);
    }

protected:
    /// @brief 构造结果存储并初始化所属拓扑。
    /// @param parent_topology 父 Topology；为空表示不继承父拓扑的停止请求。
    /// @param executor 非拥有 Executor 引用；构造时绑定，绑定后不可更换。
    /// @pre executor 必须在任务执行期间及通过拓扑访问它时保持有效。
    /// @pre parent_topology 必须在任务仍可能访问其父拓扑链期间保持有效。
    explicit ResultStorage(Executor& executor, Topology* parent_topology = nullptr) noexcept(std::is_nothrow_default_constructible_v<ResultSlot<R>>)
        : TopologyStorage{executor, parent_topology} {}

    ~ResultStorage() noexcept = default;

    /// @brief 调用 callable，并将返回结果保存到内部结果槽。
    template <typename F, typename... Args>
        requires requires(ResultSlot<R>& result, F&& f, Args&&... args) {
            result.invoke(std::forward<F>(f), std::forward<Args>(args)...);
        }
    void set_result_from(F&& f, Args&&... args) noexcept(noexcept(m_result.invoke(std::forward<F>(f), std::forward<Args>(args)...))) {
        m_result.invoke(std::forward<F>(f), std::forward<Args>(args)...);
    }

private:
    TFL_NO_UNIQUE_ADDRESS ResultSlot<R> m_result;
};

}  // namespace tfl
