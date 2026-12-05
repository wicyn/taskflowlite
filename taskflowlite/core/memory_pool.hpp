/// @file memory_pool.hpp
/// @brief 基于尺寸策略与 BlockPool 的全局共享内存池。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <new>
#include <utility>

#include "block_pool.hpp"
#include "macros.hpp"
#include "size_class.hpp"

namespace tfl {

/// @brief 按尺寸策略管理多个固定块大小的 BlockPool。
///
/// 各尺寸等级的 BlockPool 在静态初始化阶段完成构造，Slab 按需分配。
/// 归还通过块头定位原桶。
///
/// @tparam Policy 尺寸等级策略。
/// @tparam BucketCount 每个尺寸等级的桶数量，必须为正的 2 的幂。
/// @tparam SlabSize 每个 Slab 的目标对齐后用户存储容量，不含管理元数据。
///
/// @note 相同模板实例共享各尺寸等级的池，Slab 按需分配。
/// @note 支持跨线程分配和归还，不管理用户对象的生命周期。
/// @note 超过最大尺寸或默认对齐要求时，使用系统分配器。
/// @note TFL_ENABLE_GLOBAL_MEMORY_POOL 为 0 时，所有尺寸均使用系统分配器。
/// @note 空闲 Slab 保留至池析构；并发策略由 BlockPool 决定。
/// @warning 带尺寸接口须使用同一模板实例、原始地址及匹配的尺寸和对齐归还。
/// @warning 无尺寸归还仅接受本实例默认对齐、单档容量范围内的分配。
/// @warning 静态池析构前须结束所有并发访问并归还全部活动分配。
template <size_class_policy Policy = HybridSizeClass<16, 256, 65536, 4>,
         std::size_t BucketCount = 8, std::size_t SlabSize = 16384>
    requires (std::has_single_bit(BucketCount)) && (SlabSize > 0)
class MemoryPool final {
    using traits_type = SizeClassTraits<Policy>;
    using pool_type = BlockPool<BucketCount>;

public:
    using policy_type = Policy;

    static constexpr std::size_t alignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__;
    static constexpr std::size_t class_count = traits_type::count();
    static constexpr bool single_class = class_count == 1;
    static constexpr std::size_t min_block_size = traits_type::min_size();
    static constexpr std::size_t max_block_size = traits_type::max_size();
    static constexpr std::size_t bucket_count = BucketCount;
    static constexpr std::size_t slab_size = SlabSize;

    static_assert(std::has_single_bit(alignment));
    static_assert(class_count > 0);

    MemoryPool() = delete;

    // ========================================================================
    // Fixed-size allocation
    // ========================================================================

    /// @brief 申请一个完整的固定尺寸块；仅单尺寸策略可用。
    /// @note 不进行尺寸、对齐或索引检查；容量为 max_block_size。
    [[nodiscard]] static TFL_FORCE_INLINE void* allocate()
        requires (single_class) {
        return allocate<max_block_size>();
    }

    /// @brief 归还单尺寸策略按默认对齐申请的块。
    /// @pre pointer 为空，或来自本实例且申请尺寸位于单档容量范围内。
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
    [[nodiscard]] static TFL_FORCE_INLINE void* allocate(
        std::size_t size, std::size_t align = alignment) {
        if (!std::has_single_bit(align)) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }

        if (size == 0) {
            return nullptr;
        }

        if (_pooled(size, align)) [[likely]] {
            return _pool(traits_type::index(size)).allocate();
        }

        return _allocate_system(size, align);
    }

    /// @brief 归还原始存储；nullptr 直接忽略。
    /// @pre 非空地址须与分配时使用的模板实例、size 和 align 匹配。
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
            _deallocate_system(pointer, align);
        }
    }

    // ========================================================================
    // Compile-time allocation
    // ========================================================================

    /// @brief 编译期确定分配路径和尺寸等级，消除运行时尺寸分派。
    template <std::size_t Size, std::size_t Align = alignment>
        requires (std::has_single_bit(Align))
    [[nodiscard]] static TFL_FORCE_INLINE void* allocate() {
        if constexpr (Size == 0) {
            return nullptr;
        } else if constexpr (_pooled(Size, Align)) {
            return _pool(traits_type::index(Size)).allocate();
        } else {
            return _allocate_system(Size, Align);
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
            _deallocate_system(pointer, Align);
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
        const std::size_t units = size / alignment + (size % alignment != 0);
        const std::size_t count = (SlabSize / alignment) / units;
        return count != 0 ? count : 1;
    }

    /// @brief 连续存储各尺寸等级的 BlockPool。
    /// @note 通过参数包展开直接构造各池，不进行复制、移动或 Slab 预分配。
    struct PoolTable {
        std::array<pool_type, class_count> pools;

        template <std::size_t... I>
        constexpr explicit PoolTable(std::index_sequence<I...>)
            : pools{pool_type{traits_type::size(I), _blocks_per_slab(traits_type::size(I)), alignment, false}...} {}
    };

    /// @brief 直接获取指定尺寸等级的 BlockPool。
    /// @pre index < class_count。
    [[nodiscard]] static TFL_FORCE_INLINE pool_type& _pool(std::size_t index) noexcept {
        return s_pools.pools[index];
    }

    inline static constinit PoolTable s_pools{std::make_index_sequence<class_count>{}};

    // ========================================================================
    // Allocation routing
    // ========================================================================

    [[nodiscard]] static constexpr bool _pooled(std::size_t size, std::size_t align) noexcept {
        return TFL_ENABLE_GLOBAL_MEMORY_POOL && size != 0 && size <= max_block_size && align <= alignment;
    }

    // ========================================================================
    // System allocation
    // ========================================================================

    [[nodiscard]] static void* _allocate_system(std::size_t size, std::size_t align) {
        void* pointer = align <= alignment
                            ? ::operator new(size, std::nothrow)
                            : ::operator new(size, std::align_val_t{align}, std::nothrow);

        if (!pointer) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }

        return pointer;
    }

    static void _deallocate_system(void* pointer, std::size_t align) noexcept {
        if (align <= alignment) {
            ::operator delete(pointer);
        } else {
            ::operator delete(pointer, std::align_val_t{align});
        }
    }
};

/// @brief 全局通用内存池，兼顾小型 Frame 与较大缓冲区。
using DefaultMemoryPool = MemoryPool<>;

}  // namespace tfl
