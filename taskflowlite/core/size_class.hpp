/// @file size_class.hpp
/// @brief 尺寸等级策略及统一访问接口。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace tfl {

namespace detail {

// ============================================================================
// Size-class policy detection
// ============================================================================

template <typename T>
struct is_size_array : std::false_type {};

template <std::size_t N>
struct is_size_array<std::array<std::size_t, N>> : std::true_type {};

template <typename P>
concept has_size_table = requires {
    requires is_size_array<std::remove_cvref_t<decltype(P::sizes())>>::value;
    { P::sizes() } noexcept;
};

template <typename P>
concept has_size_mapping = requires(std::size_t i, std::size_t bytes) {
    { P::count() } noexcept -> std::same_as<std::size_t>;
    { P::size(i) } noexcept -> std::same_as<std::size_t>;
    { P::index(bytes) } noexcept -> std::same_as<std::size_t>;
};

/// @brief size_t 可表示的最大二次幂，限制 bit_ceil 的输入范围。
inline constexpr std::size_t max_size_power =
    std::bit_floor(std::numeric_limits<std::size_t>::max());

/// @brief 计算几何分级中严格大于 Base 的首档起算索引。
/// @pre Base < bytes，Base 和 Subdivisions 均为二次幂，且 Subdivisions <= Base。
/// @note 使用 bytes - 1，使二次幂边界落入前一个区间，避免向上取整溢出。
template <std::size_t Base, std::size_t Subdivisions>
[[nodiscard]] constexpr std::size_t geometric_index(std::size_t bytes) noexcept {
    constexpr std::size_t base_shift = std::countr_zero(Base);
    constexpr std::size_t sub_shift = std::countr_zero(Subdivisions);
    const std::size_t n = bytes - 1;
    const std::size_t shift = std::bit_width(n) - 1;
    return ((shift - base_shift) << sub_shift) +
           ((n >> (shift - sub_shift)) - Subdivisions);
}

}  // namespace detail

// ============================================================================
// size_class_policy / SizeClassTraits
// ============================================================================

/// @brief 尺寸等级策略约束。
///
/// 支持两种形式：提供 constexpr sizes()，或提供 constexpr count()、
/// size(index) 和 index(bytes)。全部尺寸必须为正且严格递增。
/// 公式策略在 [min_size, max_size] 内必须返回能够容纳请求的最小等级。
/// @note 同时提供两种形式时，以尺寸表为准。
/// @note Concept 检查接口形式；编译期尺寸表及边界由 SizeClassTraits 验证。
/// @warning 自定义公式策略必须保证整个档内的映射正确；默认仅校验档位边界。
///          可通过 SizeClassTraits::validate_mapping() 显式执行完整映射校验。
template <typename P>
concept size_class_policy = detail::has_size_table<P> || detail::has_size_mapping<P>;

/// @brief 统一尺寸等级访问，支持任意 std::size_t 请求。
/// @note 0 及不超过最小等级的请求映射至首档；超出最大等级返回 count()。
/// @note 公式策略直接计算索引；小尺寸表使用编译期索引表，其余表使用二分查找。
/// @tparam Policy 尺寸等级策略。
template <size_class_policy Policy>
struct SizeClassTraits final {
private:
    static constexpr std::size_t direct_lookup_limit = 4096;
    using index_type = std::uint8_t;

    // ========================================================================
    // Compile-time size table
    // ========================================================================

    /// @brief 生成统一的编译期尺寸表，表策略优先于公式策略。
    [[nodiscard]] static consteval auto _make_sizes() {
        if constexpr (detail::has_size_table<Policy>) {
            return Policy::sizes();
        } else {
            std::array<std::size_t, Policy::count()> result{};
            for (std::size_t i = 0; i < result.size(); ++i) {
                result[i] = Policy::size(i);
            }
            return result;
        }
    }

    inline static constexpr auto s_sizes = _make_sizes();

    /// @brief 校验非空、正尺寸、严格递增及公式策略的档位边界。
    [[nodiscard]] static consteval bool _valid() {
        if (s_sizes.empty()) {
            return false;
        }

        std::size_t previous = 0;
        for (std::size_t i = 0; i < s_sizes.size(); ++i) {
            const std::size_t current = s_sizes[i];
            if (current <= previous) {
                return false;
            }

            if constexpr (!detail::has_size_table<Policy>) {
                // 校验各档上下边界和精确反向映射；档内语义仍由自定义策略保证。
                if (Policy::index(current) != i ||
                    (i != 0 && Policy::index(previous + 1) != i)) {
                    return false;
                }
            }
            previous = current;
        }
        return true;
    }

    static_assert(_valid(), "Size-class policy must have positive, strictly increasing sizes and valid index boundaries");

    // ========================================================================
    // Direct index lookup
    // ========================================================================

    /// @brief 仅为小尺寸表启用直接索引，限制静态数据占用。
    [[nodiscard]] static consteval bool _use_direct_lookup() {
        if constexpr (detail::has_size_table<Policy> && s_sizes.size() > 1) {
            return s_sizes.back() <= direct_lookup_limit && s_sizes.size() - 1 <= std::numeric_limits<index_type>::max();
        } else {
            return false;
        }
    }

    static constexpr bool use_direct_lookup = _use_direct_lookup();

    /// @brief 预计算请求尺寸到最小可容纳等级的映射。
    /// @note 仅保存有效索引；超出最大尺寸的请求在 index() 中单独处理。
    ///       不启用直接查找时，不生成与最大尺寸相关的数组。
    [[nodiscard]] static consteval auto _make_indices() {
        if constexpr (use_direct_lookup) {
            std::array<index_type, s_sizes.back() + 1> result{};
            std::size_t idx = 0;
            for (std::size_t bytes = 0; bytes < result.size(); ++bytes) {
                while (bytes > s_sizes[idx]) {
                    ++idx;
                }
                result[bytes] = static_cast<index_type>(idx);
            }
            return result;
        } else {
            return std::array<index_type, 0>{};
        }
    }

    inline static constexpr auto s_indices = _make_indices();

public:
    using policy_type = Policy;

    /// @brief 返回所有尺寸等级的编译期快照，不复制尺寸表。
    [[nodiscard]] static constexpr const auto& sizes() noexcept {
        return s_sizes;
    }

    /// @brief 返回尺寸等级数量。
    [[nodiscard]] static constexpr std::size_t count() noexcept {
        return s_sizes.size();
    }

    /// @brief 返回指定等级的有效存储容量。
    /// @pre idx 必须小于 count()。
    [[nodiscard]] static constexpr std::size_t size(std::size_t idx) noexcept {
        return s_sizes[idx];
    }

    /// @brief 返回最小尺寸等级。
    [[nodiscard]] static constexpr std::size_t min_size() noexcept {
        return s_sizes.front();
    }

    /// @brief 返回最大尺寸等级。
    [[nodiscard]] static constexpr std::size_t max_size() noexcept {
        return s_sizes.back();
    }

    /// @brief 返回能够容纳 bytes 的最小尺寸等级索引。
    /// @return 超出最大等级时返回 count()，其余情况返回有效索引。
    [[nodiscard]] static constexpr std::size_t index(std::size_t bytes) noexcept {
        if constexpr (count() == 1) {
            return bytes > max_size() ? 1 : 0;
        } else if constexpr (use_direct_lookup) {
            if (bytes > max_size()) {
                return count();
            }
            return s_indices[bytes];
        } else if constexpr (detail::has_size_table<Policy>) {
            return static_cast<std::size_t>(
                std::lower_bound(s_sizes.begin(), s_sizes.end(), bytes) - s_sizes.begin());
        } else {
            if (bytes <= min_size()) {
                return 0;
            }
            if (bytes > max_size()) {
                return count();
            }
            return Policy::index(bytes);
        }
    }

    /// @brief 显式校验公式策略在整个有效尺寸区间内的映射。
    /// @return 所有有效请求均映射至最小可容纳等级时返回 true。
    /// @note 表策略由尺寸表直接生成映射，无须逐字节验证。
    /// @warning 此函数仅在显式调用时执行；计算量随有效尺寸区间增大，
    ///          大尺寸策略可能超过编译器的 constexpr 求值限制。
    [[nodiscard]] static consteval bool validate_mapping() noexcept {
        if constexpr (!detail::has_size_table<Policy>) {
            // Traits 负责首档及超界请求；_valid() 已校验首档上界。
            for (std::size_t i = 1; i < s_sizes.size(); ++i) {
                const auto upper = s_sizes[i];
                for (std::size_t bytes = s_sizes[i - 1] + 1;; ++bytes) {
                    if (Policy::index(bytes) != i) {
                        return false;
                    }
                    // 先判断再递增，避免 upper == SIZE_MAX 时发生回绕。
                    if (bytes == upper) {
                        break;
                    }
                }
            }
        }
        return true;
    }
};

// ============================================================================
// TableSizeClass
// ============================================================================

/// @brief 表驱动尺寸等级策略。
/// @tparam Sizes 编译期可读的 std::array<std::size_t, N>，通常为 inline constexpr 变量。
/// @note 尺寸必须为正且严格递增；不要求满足指针大小或默认对齐的整数倍。
template <auto& Sizes>
    requires detail::is_size_array<std::remove_cvref_t<decltype(Sizes)>>::value
struct TableSizeClass final {
    [[nodiscard]] static constexpr const auto& sizes() noexcept {
        return Sizes;
    }
};

// ============================================================================
// PowerOfTwoSizeClass
// ============================================================================

/// @brief 二次幂分级，例如 16、32、64、128。
/// @tparam MinSize 最小请求尺寸，向下取整到二次幂。
/// @tparam MaxSize 最大请求尺寸，向上取整到二次幂。
/// @note 支持单一尺寸等级；不允许 bit_ceil(MaxSize) 溢出。
template <std::size_t MinSize = 16, std::size_t MaxSize = 4096>
    requires (MinSize > 0) && (MinSize <= MaxSize) && (MaxSize <= detail::max_size_power)
struct PowerOfTwoSizeClass final {
    static constexpr std::size_t min_size = std::bit_floor(MinSize);
    static constexpr std::size_t max_size = std::bit_ceil(MaxSize);

    [[nodiscard]] static constexpr std::size_t count() noexcept {
        return std::bit_width(max_size) - std::bit_width(min_size) + 1;
    }

    /// @pre idx 必须小于 count()。
    [[nodiscard]] static constexpr std::size_t size(std::size_t idx) noexcept {
        return min_size << idx;
    }

    /// @brief 返回最小可容纳尺寸的索引；超出最大尺寸返回 count()。
    /// @note 0 及不超过最小等级的请求均映射至首档。
    [[nodiscard]] static constexpr std::size_t index(std::size_t bytes) noexcept {
        if (bytes <= min_size) {
            return 0;
        }
        if (bytes > max_size) {
            return count();
        }
        return std::bit_width(bytes - 1) - (std::bit_width(min_size) - 1);
    }
};

// ============================================================================
// SubdividedSizeClass
// ============================================================================

/// @brief 每个 2 的幂区间划分为 Subdivisions 个等距尺寸等级。
/// @tparam MinSize 最小请求尺寸，向下取整到二次幂。
/// @tparam MaxSize 最大请求尺寸，向上取整到二次幂。
/// @tparam Subdivisions 每个二次幂区间的细分数，必须为二次幂且不超过实际最小尺寸。
/// @note 例如 <16, 64, 4> 生成 16、20、24、28、32、40、48、56、64。
/// @note max_size 为最后一级，不再向其后的区间细分。
template <std::size_t MinSize = 16, std::size_t MaxSize = 4096, std::size_t Subdivisions = 4>
    requires (MinSize > 0) && (MinSize <= MaxSize) && (MaxSize <= detail::max_size_power) &&
            (std::has_single_bit(Subdivisions)) && (Subdivisions <= std::bit_floor(MinSize))
struct SubdividedSizeClass final {
    static constexpr std::size_t min_size = std::bit_floor(MinSize);
    static constexpr std::size_t max_size = std::bit_ceil(MaxSize);

private:
    static constexpr std::size_t sub_shift = std::countr_zero(Subdivisions);

public:
    [[nodiscard]] static constexpr std::size_t count() noexcept {
        return (std::bit_width(max_size) - std::bit_width(min_size)) * Subdivisions + 1;
    }

    /// @pre idx 必须小于 count()。
    [[nodiscard]] static constexpr std::size_t size(std::size_t idx) noexcept {
        const std::size_t base = min_size << (idx >> sub_shift);
        return base + (base >> sub_shift) * (idx & (Subdivisions - 1));
    }

    /// @brief 返回最小可容纳尺寸的索引；超出最大尺寸返回 count()。
    /// @note 0 及不超过最小等级的请求均映射至首档。
    [[nodiscard]] static constexpr std::size_t index(std::size_t bytes) noexcept {
        if (bytes <= min_size) {
            return 0;
        }
        if (bytes > max_size) {
            return count();
        }
        // 首档 min_size 位于几何分级之前，因此索引加一。
        return 1 + detail::geometric_index<min_size, Subdivisions>(bytes);
    }
};

// ============================================================================
// HybridSizeClass
// ============================================================================

/// @brief 小尺寸线性分级，大尺寸细分几何分级。
/// @tparam LinearStep 小尺寸线性区间的步长。
/// @tparam LinearMax 线性区间的最大尺寸（含）。
/// @tparam MaxSize 最大尺寸等级。
/// @tparam Subdivisions 每个几何区间的细分数。
/// @note 各参数均为二次幂；支持纯线性配置（LinearMax == MaxSize）。
template <std::size_t LinearStep = 8, std::size_t LinearMax = 64,
         std::size_t MaxSize = 4096, std::size_t Subdivisions = 4>
    requires (std::has_single_bit(LinearStep)) && (std::has_single_bit(LinearMax)) &&
            (std::has_single_bit(MaxSize)) && (std::has_single_bit(Subdivisions)) &&
            (LinearStep <= LinearMax) && (LinearMax <= MaxSize) && (Subdivisions <= LinearMax)
struct HybridSizeClass final {
    static constexpr std::size_t min_size = LinearStep;
    static constexpr std::size_t max_size = MaxSize;

private:
    static constexpr std::size_t step_shift = std::countr_zero(LinearStep);
    static constexpr std::size_t sub_shift = std::countr_zero(Subdivisions);
    static constexpr std::size_t linear_count = LinearMax / LinearStep;

public:
    [[nodiscard]] static constexpr std::size_t count() noexcept {
        return linear_count + (std::bit_width(MaxSize) - std::bit_width(LinearMax)) * Subdivisions;
    }

    /// @pre idx 必须小于 count()。
    [[nodiscard]] static constexpr std::size_t size(std::size_t idx) noexcept {
        if (idx < linear_count) {
            return (idx + 1) << step_shift;
        }
        const std::size_t rel = idx - linear_count;
        const std::size_t base = LinearMax << (rel >> sub_shift);
        return base + (base >> sub_shift) * ((rel & (Subdivisions - 1)) + 1);
    }

    /// @brief 返回最小可容纳尺寸的索引；超出最大尺寸返回 count()。
    /// @note 0 及不超过最小等级的请求均映射至首档。
    [[nodiscard]] static constexpr std::size_t index(std::size_t bytes) noexcept {
        if (bytes <= min_size) {
            return 0;
        }
        if (bytes > max_size) {
            return count();
        }
        if (bytes <= LinearMax) {
            return (bytes - 1) >> step_shift;
        }
        return linear_count + detail::geometric_index<LinearMax, Subdivisions>(bytes);
    }
};

}  // namespace tfl
