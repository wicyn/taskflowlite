
/// @file object_pool.hpp
/// @brief 基于 BlockPool 的并发类型化对象池。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <bit>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>

#include "block_pool.hpp"
#include "macros.hpp"

namespace tfl {

/// @brief 固定类型对象的并发对象池。
///
/// 由 BlockPool 统一管理原始存储、分桶、空闲链及 Slab；本类仅负责
/// T 的构造、析构和异常回滚，不额外维护内存块元数据。
///
/// @tparam T 完整、可析构的非数组对象类型，不允许 const 或 volatile 限定。
/// @tparam BucketCount 桶数量，必须为正的 2 的幂。
/// @tparam BlocksPerSlab 每次扩容的块数量，必须大于 0。
/// @tparam TaggedHead 与 BlockPool 一致的栈头兼容参数。
///
/// @note 支持跨线程创建和销毁；用户负责对象本身的并发访问同步。
/// @note 构造时预填充各桶的首个 Slab，沿用原 ObjectPool；后续按需扩容。
/// @warning 析构池之前必须销毁所有活动对象，并结束所有并发访问。
/// @warning destroy() 仅接受由本池 create() 返回且尚未销毁的原始对象指针或 nullptr。
template <typename T, std::size_t BucketCount = 32, std::size_t BlocksPerSlab = 64,
         tagged_head TaggedHead = DefaultTaggedHead>
    requires std::is_object_v<T> && (!std::is_array_v<T>) &&
             (!std::is_const_v<T>) && (!std::is_volatile_v<T>) &&
             (requires { sizeof(T); }) && std::is_destructible_v<T> &&
             (std::has_single_bit(BucketCount)) && (BlocksPerSlab > 0)
class ObjectPool final {
    using pool_type = BlockPool<BucketCount, TaggedHead>;
    struct ReturnBlock {
        void operator()(void* storage) const noexcept { pool_type::deallocate(storage); }
    };
    using BlockOwner = std::unique_ptr<void, ReturnBlock>;

public:
    static constexpr std::size_t bucket_count = BucketCount;
    static constexpr std::size_t blocks_per_slab = BlocksPerSlab;
    static constexpr bool free_stack_is_always_lock_free =
        pool_type::free_stack_is_always_lock_free;

    /// @brief 构造池并预填充各桶的首个 Slab，不构造用户对象。
    ObjectPool() = default;

    /// @brief 释放底层所有 Slab，不负责析构仍然存活的用户对象。
    ~ObjectPool() noexcept = default;

    ObjectPool(const ObjectPool&) = delete;
    ObjectPool& operator=(const ObjectPool&) = delete;
    ObjectPool(ObjectPool&&) = delete;
    ObjectPool& operator=(ObjectPool&&) = delete;

    /// @brief 申请存储并原位构造对象；构造失败时归还存储。
    /// @param args 转发给 T 构造函数的参数。
    /// @return 指向已构造对象的指针。
    template <typename... Args>
        requires std::is_constructible_v<T, Args...>
    [[nodiscard]] TFL_FORCE_INLINE T* create(Args&&... args) {
        BlockOwner storage{m_pool.allocate()};
        T* object = std::construct_at(static_cast<T*>(storage.get()), std::forward<Args>(args)...);
        (void)storage.release();
        return object;
    }

    /// @brief 析构对象并将存储归还原桶；nullptr 直接忽略。
    /// @note 对于可能抛异常的析构函数，异常传播前仍归还存储（启用异常时）。
    TFL_FORCE_INLINE void destroy(T* object) noexcept(std::is_nothrow_destructible_v<T>) {
        if (object) {
            BlockOwner storage{object};
            // 部分标准库将 destroy_at 声明为 noexcept；这里需保留 T 的异常约定。
            object->~T();
        }
    }

private:
    pool_type m_pool{sizeof(T), BlocksPerSlab, alignof(T), true};
};

}  // namespace tfl
