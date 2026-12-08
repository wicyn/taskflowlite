/// @file memory_pool.hpp
/// @brief 基于尺寸策略与 BlockPool 的实例化通用内存池。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

#include "block_pool.hpp"
#include "macros.hpp"
#include "size_class.hpp"
#include "system_allocator.hpp"
#include "utility.hpp"

namespace tfl {

/// @brief 按尺寸策略管理多个固定块大小的 BlockPool。
///
/// 直接持有各尺寸等级的 BlockPool；构造时直接预填充各档前 PrefillCount 个桶，其余桶按需分配，耗尽后整批扩容。
/// 归还通过块头定位原桶。
///
/// @tparam Policy 尺寸等级策略。
/// @tparam BucketCount 每个尺寸等级的桶数量，必须为正的 2 的幂。
/// @tparam SlabSize 每个 Slab 的目标对齐后用户存储容量，不含管理元数据。
/// @tparam PrefillCount 每个尺寸档初始预填充的桶数量，范围为 [0, BucketCount]，默认全部填充。
///
/// @note 每个实例独立管理各尺寸等级的池，不可复制或移动。
/// @note 支持跨线程分配和归还，不管理用户对象的生命周期。
/// @note 超过最大尺寸或默认对齐要求时，使用系统分配器。
/// @note 独立实例始终启用池化，不受全局内存池配置影响。
/// @note 空闲 Slab 保留至池析构；并发策略由 BlockPool 决定。
/// @warning 带尺寸接口须使用相同模板类型、原始地址及匹配的尺寸和对齐归还。
/// @warning 无尺寸归还仅接受同一模板类型默认对齐、单档容量范围内的分配。
/// @warning 池析构前须结束所有相关并发访问并归还全部活动分配。
template <size_class_policy Policy = HybridSizeClass<16, 256, 65536, 4>,
         std::size_t BucketCount = 8, std::size_t SlabSize = 16384, std::size_t PrefillCount = BucketCount>
    requires (std::has_single_bit(BucketCount)) && (SlabSize > 0) && (PrefillCount <= BucketCount)
class MemoryPool final : public Immovable<MemoryPool<Policy, BucketCount, SlabSize, PrefillCount>> {
    using traits_type = SizeClassTraits<Policy>;
    using pool_type = BlockPool<BucketCount, PrefillCount>;

public:
    using policy_type = Policy;

    static constexpr std::size_t alignment = SystemAllocator::alignment;
    static constexpr std::size_t class_count = traits_type::count();
    static constexpr bool single_class = class_count == 1;
    static constexpr std::size_t min_block_size = traits_type::min_size();
    static constexpr std::size_t max_block_size = traits_type::max_size();
    static constexpr std::size_t bucket_count = BucketCount;
    static constexpr std::size_t slab_size = SlabSize;
    static constexpr std::size_t prefill_count = PrefillCount;

    static_assert(std::has_single_bit(alignment));
    static_assert(class_count > 0);

    /// @brief 构造各尺寸池，并直接预填充各档前 PrefillCount 个桶。
    /// @throws std::bad_alloc 任一初始 Slab 分配失败。
    MemoryPool()
        : MemoryPool(std::make_index_sequence<class_count>{}) {}

    // ========================================================================
    // Fixed-size allocation
    // ========================================================================

    /// @brief 申请一个完整的固定尺寸块；仅单尺寸策略可用。
    /// @note 不进行尺寸、对齐或索引检查；容量为 max_block_size。
    [[nodiscard]] TFL_FORCE_INLINE void* allocate()
        requires (single_class) {
        return allocate<max_block_size>();
    }

    /// @brief 归还单尺寸策略按默认对齐申请的块。
    /// @pre pointer 为空，或来自同一模板类型的存活池且申请尺寸位于单档容量范围内。
    /// @pre 用户对象的生命周期已经结束。
    static TFL_FORCE_INLINE void deallocate(void* pointer) noexcept
        requires (single_class) {
        deallocate<max_block_size>(pointer);
    }

    // ========================================================================
    // Runtime allocation
    // ========================================================================

    /// @brief 申请至少 size 字节的原始存储。
    /// @param size 请求分配的字节数。
    /// @param align 正的 2 的幂，且为平台支持的对齐值。
    /// @return 分配的存储地址；size 为 0 时返回 nullptr。
    /// @throws std::bad_alloc 分配失败或对齐参数无效（禁用异常时终止）。
    [[nodiscard]] TFL_FORCE_INLINE void* allocate(
        std::size_t size, std::size_t align = alignment) {
        if (!std::has_single_bit(align)) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }

        if (_pooled(size, align)) [[likely]] {
            return m_pools[traits_type::index(size)].allocate();
        }

        return SystemAllocator::allocate(size, align);
    }

    /// @brief 归还原始存储；nullptr 直接忽略。
    /// @note 根据块头定位原桶，无须访问 MemoryPool 实例。
    /// @pre 非空地址须与分配时使用的模板类型、size 和 align 匹配，原池仍存活。
    /// @pre 用户对象的生命周期已经结束。
    static TFL_FORCE_INLINE void deallocate(
        void* pointer, std::size_t size, std::size_t align = alignment) noexcept {
        if (!pointer) {
            return;
        }

        TFL_ASSERT(size > 0 && std::has_single_bit(align));

        if (_pooled(size, align)) [[likely]] {
            // BlockPool 根据常驻块头定位原桶，无须访问池数组或计算索引。
            pool_type::deallocate(pointer);
        } else {
            SystemAllocator::deallocate(pointer, size, align);
        }
    }

    // ========================================================================
    // Compile-time allocation
    // ========================================================================

    /// @brief 编译期确定分配路径和尺寸等级，消除运行时尺寸分派。
    template <std::size_t Size, std::size_t Align = alignment>
        requires (std::has_single_bit(Align))
    [[nodiscard]] TFL_FORCE_INLINE void* allocate() {
        if constexpr (Size == 0) {
            return nullptr;
        } else if constexpr (_pooled(Size, Align)) {
            constexpr auto index = traits_type::index(Size);
            return m_pools[index].allocate();
        } else {
            return SystemAllocator::allocate<Size, Align>();
        }
    }

    /// @brief 编译期确定归还路径；可与匹配参数的运行时接口交叉使用。
    template <std::size_t Size, std::size_t Align = alignment>
        requires (std::has_single_bit(Align))
    static TFL_FORCE_INLINE void deallocate(void* pointer) noexcept {
        if constexpr (Size == 0) {
            TFL_ASSERT(pointer == nullptr);
        } else if constexpr (_pooled(Size, Align)) {
            pool_type::deallocate(pointer);
        } else {
            SystemAllocator::deallocate<Size, Align>(pointer);
        }
    }

    // ========================================================================
    // Capacity
    // ========================================================================

    /// @brief 返回请求对应的可用容量，不含管理元数据和对齐填充。
    /// @pre align 为正的 2 的幂，且为平台支持的对齐值。
    [[nodiscard]] static constexpr std::size_t capacity(
        std::size_t size, std::size_t align = alignment) noexcept {
        TFL_ASSERT(std::has_single_bit(align));

        if (!_pooled(size, align)) {
            return size;
        }

        return traits_type::size(traits_type::index(size));
    }

private:
    // ========================================================================
    // Pool construction
    // ========================================================================

    /// @brief 按默认对齐后的用户存储计算每个 Slab 的目标块数。
    /// @pre size > 0。
    /// @note 至少包含一块；按对齐单位计算，避免向上取整时溢出。
    [[nodiscard]] static constexpr std::size_t _blocks_per_slab(std::size_t size) noexcept {
        const std::size_t units = 1 + (size - 1) / alignment;
        const std::size_t count = (SlabSize / alignment) / units;
        return count != 0 ? count : 1;
    }

    template <std::size_t... Is>
    explicit MemoryPool(std::index_sequence<Is...>)
        : m_pools{pool_type{traits_type::size(Is), _blocks_per_slab(traits_type::size(Is)), alignment}...} {}

    // ========================================================================
    // Allocation routing
    // ========================================================================

    [[nodiscard]] static constexpr bool _pooled(std::size_t size, std::size_t align) noexcept {
        // 无符号区间检查同时排除零和超过最大档的请求。
        return size - 1 < max_block_size && align <= alignment;
    }

    // ========================================================================
    // Data members
    // ========================================================================

    std::array<pool_type, class_count> m_pools;
};

/// @brief 默认通用内存池类型，兼顾小型 Frame 与较大缓冲区，所有桶预填充。
using DefaultMemoryPool = MemoryPool<>;

// ============================================================================
// Global memory pool
// ============================================================================

/// @brief 全局分配入口；关闭池化时直接使用系统分配器。
/// @note 此配置只影响全局入口，不影响用户创建的独立内存池。
/// @warning 所有翻译单元必须使用相同的 TFL_ENABLE_GLOBAL_MEMORY_POOL 配置。
/// @warning 启用池化时，静态客户必须在全局池构造完成后使用，并在其析构前结束使用。
#if TFL_ENABLE_GLOBAL_MEMORY_POOL
inline DefaultMemoryPool default_memory_pool;
#else
inline constexpr SystemAllocator default_memory_pool;
#endif

// ============================================================================
// Global object lifetime
// ============================================================================

/// @brief 通过全局内存分配入口申请存储并原位构造对象。
/// @tparam T 完整、可构造及可析构的非数组对象类型，不允许 const 或 volatile 限定。
/// @tparam Args 对象构造参数类型。
/// @param args 转发给 T 构造函数的参数。
/// @return 指向已构造对象的非空指针。
/// @note 对象尺寸、对齐要求及分配路径均在编译期确定。
/// @note 构造失败时自动归还原始存储。
/// @note 支持跨线程创建和销毁，但不负责对象自身的并发访问同步。
/// @warning 返回的对象必须通过匹配类型的 destroy() 销毁，不得使用 delete。
template <typename T, typename... Args>
    requires std::is_object_v<T> && (!std::is_array_v<T>) &&
             (!std::is_const_v<T>) && (!std::is_volatile_v<T>) &&
             (requires { sizeof(T); }) && std::is_destructible_v<T> &&
             std::is_constructible_v<T, Args&&...>
[[nodiscard]] TFL_FORCE_INLINE T* create(Args&&... args) {
    auto return_block = [](void* pointer) noexcept {
        default_memory_pool.deallocate<sizeof(T), alignof(T)>(pointer);
    };

    std::unique_ptr<void, decltype(return_block)> storage{
        default_memory_pool.allocate<sizeof(T), alignof(T)>()
    };

    T* object = std::construct_at(static_cast<T*>(storage.get()), std::forward<Args>(args)...);
    (void)storage.release();
    return object;
}

/// @brief 销毁对象并通过全局内存分配入口归还存储；nullptr 直接忽略。
/// @tparam T 与创建时完全一致的对象类型。
/// @param object 待销毁对象的原始地址。
/// @note 支持跨线程销毁，无须访问创建对象的线程。
/// @note 析构函数抛出异常时，仍通过 RAII 自动归还原始存储。
/// @pre object 为空，或由 create<T>() 创建且尚未销毁。
/// @warning 不得传入栈对象、基类子对象或其他分配器创建的对象。
template <typename T>
    requires std::is_object_v<T> && (!std::is_array_v<T>) &&
             (!std::is_const_v<T>) && (!std::is_volatile_v<T>) &&
             (requires { sizeof(T); }) && std::is_destructible_v<T>
TFL_FORCE_INLINE void destroy(T* object) noexcept(std::is_nothrow_destructible_v<T>) {
    if (object) {
        auto return_block = [](void* pointer) noexcept {
            default_memory_pool.deallocate<sizeof(T), alignof(T)>(pointer);
        };

        std::unique_ptr<void, decltype(return_block)> storage{object};

        // 直接调用析构函数，保留 T 的异常约定。
        object->~T();
    }
}

}  // namespace tfl
