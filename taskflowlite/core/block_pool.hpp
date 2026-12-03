/// @file block_pool.hpp
/// @brief 固定块尺寸、分桶管理的并发原始内存池。
/// @author wicyn
/// @contact https://github.com/wicyn
/// @license MIT
/// @copyright Copyright (c) 2026 wicyn

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <new>
#include <type_traits>

#include "macros.hpp"
#include "spin_mutex.hpp"

namespace tfl {

// ============================================================================
// Tagged heads
// ============================================================================

/// @brief 完整指针与 64 位版本号组成的原子栈头。
/// @note 仅支持 64 位目标；16 字节对齐不代表原子操作一定无锁。
struct alignas(16) TaggedHead128 final {
    using pointer_type = void*;
    using tag_type = std::uintptr_t;

private:
    pointer_type m_pointer{nullptr};
    tag_type m_tag{0};

public:
    constexpr TaggedHead128() noexcept = default;

    constexpr TaggedHead128(pointer_type pointer, tag_type tag) noexcept
        : m_pointer{pointer}, m_tag{tag} {
    }

    [[nodiscard]] constexpr pointer_type pointer() const noexcept {
        return m_pointer;
    }

    [[nodiscard]] constexpr tag_type tag() const noexcept {
        return m_tag;
    }

    [[nodiscard]] static constexpr bool can_encode(pointer_type) noexcept {
        return true;
    }

    [[nodiscard]] static constexpr tag_type next_tag(tag_type current) noexcept {
        return current + tag_type{1};
    }
};

static_assert(sizeof(void*) == 8 && sizeof(std::uintptr_t) == 8);
static_assert(sizeof(TaggedHead128) == 16 && alignof(TaggedHead128) == 16);
static_assert(std::is_trivially_copyable_v<TaggedHead128>);

/// @brief 将指针低位与版本号编码为一个 64 位值。
/// @warning 仅可编码高位全为零的地址；有限版本号回绕后仍可能发生 ABA。
template <int PointerBits = TF_POINTER_BITS>
    requires (PointerBits > 0) && (PointerBits <= 48)
struct TaggedHead64 final {
    using pointer_type = void*;
    using storage_type = std::uintptr_t;
    static constexpr int pointer_bits = PointerBits;
    static constexpr int tag_bits = 64 - PointerBits;
    using tag_type = std::conditional_t<(tag_bits <= 16), std::uint16_t,
                                        std::conditional_t<(tag_bits <= 32), std::uint32_t, std::uint64_t>>;

private:
    static constexpr storage_type pointer_mask = (storage_type{1} << pointer_bits) - 1;
    static constexpr storage_type tag_mask = ~storage_type{0} >> pointer_bits;
    storage_type m_bits{0};

public:
    constexpr TaggedHead64() noexcept = default;

    TaggedHead64(pointer_type pointer, tag_type tag) noexcept
        : m_bits{(reinterpret_cast<storage_type>(pointer) & pointer_mask) |
                 ((static_cast<storage_type>(tag) & tag_mask) << pointer_bits)} {
        TFL_ASSERT(can_encode(pointer));
    }

    [[nodiscard]] pointer_type pointer() const noexcept {
        return reinterpret_cast<pointer_type>(m_bits & pointer_mask);
    }

    [[nodiscard]] constexpr tag_type tag() const noexcept {
        return static_cast<tag_type>((m_bits >> pointer_bits) & tag_mask);
    }

    [[nodiscard]] static bool can_encode(pointer_type pointer) noexcept {
        return (reinterpret_cast<storage_type>(pointer) & ~pointer_mask) == 0;
    }

    [[nodiscard]] static constexpr tag_type next_tag(tag_type current) noexcept {
        return static_cast<tag_type>((static_cast<storage_type>(current) + 1) & tag_mask);
    }
};

template <typename T>
concept tagged_head = std::is_trivially_copyable_v<T> &&
                      (sizeof(T) == 8 || sizeof(T) == 16) &&
                      requires(T head, void* pointer, typename T::tag_type tag) {
                          typename T::pointer_type;
                          requires std::same_as<typename T::pointer_type, void*>;
                          { T{pointer, tag} };
                          { head.pointer() } -> std::same_as<void*>;
                          { head.tag() } -> std::same_as<typename T::tag_type>;
                          { T::can_encode(pointer) } -> std::convertible_to<bool>;
                          { T::next_tag(tag) } -> std::same_as<typename T::tag_type>;
                      };

namespace detail {

// 仅在线程首次使用多桶池时递增一次；TLS 中没有池或 Slab 指针。
inline std::size_t pool_thread_index() noexcept {
    static std::atomic<std::size_t> next{0};
    thread_local const auto index = next.fetch_add(1, std::memory_order_relaxed);
    return index;
}

template <int PointerBits,
         bool UseCompact = (PointerBits <= 48 && !std::atomic<TaggedHead128>::is_always_lock_free)>
struct DefaultTaggedHeadSelector {
    using type = TaggedHead128;
};

template <int PointerBits>
struct DefaultTaggedHeadSelector<PointerBits, true> {
    using type = TaggedHead64<PointerBits>;
};

}  // namespace detail

using DefaultTaggedHead = typename detail::DefaultTaggedHeadSelector<TF_POINTER_BITS>::type;

// ============================================================================
// BlockPool
// ============================================================================

/// @brief 分桶式并发固定块尺寸原始内存池。
///
/// 每个线程固定从一个桶分配。桶内的锁保护空闲链和 Slab 游标，归还可以
/// 发生在任意线程。空闲链的读取和摘除在同一临界区完成，地址复用不会造成 ABA。
/// @tparam TaggedHead 保留原有栈头模板参数以兼容调用方；桶内使用完整指针。
/// @warning 析构前必须归还全部活动块，并结束所有并发访问。
template <std::size_t BucketCount = 32, tagged_head TaggedHead = DefaultTaggedHead>
    requires (std::has_single_bit(BucketCount))
class BlockPool final {
    static constexpr std::size_t default_alignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__;

    struct Slab { std::byte* previous; };
    struct Bucket;

    // 块头常驻于用户存储之前。活动时记录所属桶，空闲时复用为链指针。
    union Header {
        Bucket* owner;
        std::byte* next_free;
    };

    struct alignas(TFL_CACHE_LINE_SIZE) Bucket {
        SpinMutex mutex;
        std::byte* free = nullptr;
        std::byte* slab = nullptr;
        std::size_t unused = 0;
    };

    struct Layout {
        std::size_t alignment;
        std::size_t stride;
        std::size_t first_header;
        std::size_t count;
        std::size_t slab_bytes;
    };

public:
    static constexpr std::size_t bucket_count = BucketCount;
    static constexpr bool free_stack_is_always_lock_free = false;

    /// @brief 创建固定块池。prefill 为 true 时为每个桶预留一个 Slab。
    explicit BlockPool(std::size_t block_size, std::size_t blocks_per_slab,
                       std::size_t align = default_alignment, bool prefill = false)
        : m_layout{_make_layout(block_size, blocks_per_slab, align)} {
        if (prefill) {
            TFL_TRY {
                for (Bucket& bucket : m_buckets) {
                    _attach_slab(bucket, _new_slab());
                }
            } TFL_CATCH_ALL {
                _clear();
                TFL_RETHROW();
            }
        }
    }

    BlockPool(const BlockPool&) = delete;
    BlockPool& operator=(const BlockPool&) = delete;
    BlockPool(BlockPool&&) = delete;
    BlockPool& operator=(BlockPool&&) = delete;

    ~BlockPool() noexcept { _clear(); }

    /// @brief 优先复用归还的块，首次使用的块在取用时才构造块头。
    [[nodiscard]] TFL_FORCE_INLINE void* allocate() {
        Bucket& bucket = m_buckets[_bucket_index()];
        {
            std::lock_guard lock{bucket.mutex};
            if (void* payload = _try_take(bucket)) return payload;
        }
        return _refill(bucket);
    }

    /// @brief 归还活动块；用户对象的生命周期须已结束。
    static TFL_FORCE_INLINE void deallocate(void* pointer) noexcept {
        if (!pointer) return;
        auto* slot = static_cast<std::byte*>(pointer) - sizeof(Header);
        auto* header = std::launder(reinterpret_cast<Header*>(slot));
        Bucket& bucket = *header->owner;
        std::lock_guard lock{bucket.mutex};
        header->next_free = bucket.free;
        bucket.free = slot;
    }

private:
    // 调用者独占桶。slot 始终指向 Slab 中的字节存储，块头与用户对象互不覆盖。
    [[nodiscard]] TFL_FORCE_INLINE void* _try_take(Bucket& bucket) const noexcept {
        std::byte* slot = bucket.free;
        if (slot) {
            bucket.free = std::launder(reinterpret_cast<Header*>(slot))->next_free;
        } else {
            if (bucket.unused == 0) return nullptr;
            --bucket.unused;
            slot = bucket.slab + m_layout.first_header + bucket.unused * m_layout.stride;
        }
        ::new (static_cast<void*>(slot)) Header{&bucket};
        return slot + sizeof(Header);
    }

    [[nodiscard]] static TFL_FORCE_INLINE std::size_t _bucket_index() noexcept {
        if constexpr (BucketCount == 1) {
            return 0;
        } else {
            return detail::pool_thread_index() & (BucketCount - 1);
        }
    }

    [[nodiscard]] static constexpr std::size_t _checked_add(std::size_t a, std::size_t b) {
        if (b > std::numeric_limits<std::size_t>::max() - a) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }
        return a + b;
    }

    [[nodiscard]] static constexpr std::size_t _align_up(std::size_t bytes, std::size_t align) {
        return _checked_add(bytes, (std::size_t{0} - bytes) & (align - 1));
    }

    [[nodiscard]] static constexpr Layout _make_layout(std::size_t bytes, std::size_t count,
                                                       std::size_t align) {
        if (bytes == 0 || count == 0 || !std::has_single_bit(align)) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }
        align = std::max({align, alignof(Header), alignof(Slab)});
        const auto payload = _align_up(sizeof(Slab) + sizeof(Header), align);
        const auto stride = _align_up(_checked_add(sizeof(Header), bytes), align);
        const auto first_end = _checked_add(payload, bytes);
        if (count - 1 > (std::numeric_limits<std::size_t>::max() - first_end) / stride) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }
        return {align, stride, payload - sizeof(Header), count, first_end + (count - 1) * stride};
    }

    [[nodiscard]] std::byte* _new_slab() const {
        void* memory = m_layout.alignment <= default_alignment
            ? ::operator new(m_layout.slab_bytes, std::nothrow)
            : ::operator new(m_layout.slab_bytes, std::align_val_t{m_layout.alignment}, std::nothrow);
        if (!memory) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }
        return ::new (memory) std::byte[m_layout.slab_bytes];
    }

    void _attach_slab(Bucket& bucket, std::byte* memory) const noexcept {
        ::new (static_cast<void*>(memory)) Slab{bucket.slab};
        bucket.slab = memory;
        bucket.unused = m_layout.count;
    }

    // 系统分配和释放均在桶锁外。竞争期间已有块归还或补入时，释放备用 Slab。
    [[nodiscard]] TFL_NO_INLINE void* _refill(Bucket& bucket) {
        auto* memory = _new_slab();
        void* payload;
        {
            std::lock_guard lock{bucket.mutex};
            payload = _try_take(bucket);
            if (!payload) {
                _attach_slab(bucket, memory);
                return _try_take(bucket);
            }
        }
        _delete_slab(memory);
        return payload;
    }

    void _delete_slab(void* memory) const noexcept {
        if (m_layout.alignment <= default_alignment) {
            ::operator delete(memory);
        } else {
            ::operator delete(memory, std::align_val_t{m_layout.alignment});
        }
    }

    void _clear() noexcept {
        for (Bucket& bucket : m_buckets) {
            while (auto* slab = bucket.slab) {
                bucket.slab = std::launder(reinterpret_cast<Slab*>(slab))->previous;
                _delete_slab(slab);
            }
        }
    }

    const Layout m_layout;
    std::array<Bucket, BucketCount> m_buckets{};
};

}  // namespace tfl
