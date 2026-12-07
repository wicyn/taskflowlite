/// @file system_allocator.hpp
/// @brief 无状态系统原始内存分配器。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <bit>
#include <cstddef>
#include <new>

#include "macros.hpp"

namespace tfl {

/// @brief 通过全局 operator new/delete 管理原始存储。
/// @note 无状态，不缓存内存，不受全局内存池开关影响。
/// @warning 非空地址必须使用与分配时匹配的尺寸、对齐及分配器归还。
class SystemAllocator final {
public:
    static constexpr std::size_t alignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__;

    /// @brief 申请 size 字节存储；size 为 0 时返回 nullptr。
    /// @throws std::bad_alloc 对齐无效或申请失败（禁用异常时终止）。
    [[nodiscard]] static TFL_FORCE_INLINE void* allocate(std::size_t size, std::size_t align = alignment) {
        if (!std::has_single_bit(align)) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }

        if (size == 0) {
            return nullptr;
        }

        void* pointer = align <= alignment
                            ? ::operator new(size, std::nothrow)
                            : ::operator new(size, std::align_val_t{align}, std::nothrow);

        if (!pointer) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }

        return pointer;
    }

    /// @brief 归还系统存储；nullptr 直接忽略。
    static TFL_FORCE_INLINE void deallocate(void* pointer, [[maybe_unused]] std::size_t size, std::size_t align = alignment) noexcept {
        if (!pointer) {
            return;
        }

        TFL_ASSERT(size > 0 && std::has_single_bit(align));

        if (align <= alignment) {
            ::operator delete(pointer);
        } else {
            ::operator delete(pointer, std::align_val_t{align});
        }
    }

    /// @brief 编译期确定尺寸和对齐，消除运行时路径选择。
    template <std::size_t Size, std::size_t Align = alignment>
        requires (std::has_single_bit(Align))
    [[nodiscard]] static TFL_FORCE_INLINE void* allocate() {
        return allocate(Size, Align);
    }

    /// @brief 编译期确定归还路径，可与匹配的运行时接口交叉使用。
    template <std::size_t Size, std::size_t Align = alignment>
        requires (std::has_single_bit(Align))
    static TFL_FORCE_INLINE void deallocate(void* pointer) noexcept {
        if constexpr (Size == 0) {
            TFL_ASSERT(pointer == nullptr);
        } else {
            deallocate(pointer, Size, Align);
        }
    }

    /// @brief 系统分配器不进行尺寸分级，返回请求尺寸。
    [[nodiscard]] static constexpr std::size_t capacity(std::size_t size, [[maybe_unused]] std::size_t align = alignment) noexcept {
        TFL_ASSERT(std::has_single_bit(align));
        return size;
    }
};

}  // namespace tfl
