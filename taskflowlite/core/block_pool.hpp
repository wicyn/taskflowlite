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
#include <cstddef>
#include <limits>
#include <mutex>
#include <new>

#include "macros.hpp"
#include "spin_mutex.hpp"

namespace tfl {

namespace detail {

// 每个线程首次选择分配桶或归还链时递增一次。TLS 只保存序号。
inline std::size_t pool_thread_index() noexcept {
    static std::atomic<std::size_t> next{0};
    thread_local const auto index = next.fetch_add(1, std::memory_order_relaxed);
    return index;
}

}  // namespace detail

// ============================================================================
// BlockPool
// ============================================================================

/// @brief 分桶式并发固定块尺寸原始内存池。
///
/// 每个线程固定从一个桶分配。归还线程只向原桶的原子归还链发布块；分配线程
/// 在桶锁内通过 exchange 接管整条链，独占后再读取链指针，避免链表弹栈 ABA。
/// 空闲链优先于未使用的 Slab 块；Slab 保留至池析构。
/// @tparam BucketCount 桶数量，必须为正的 2 的幂。
/// @tparam ReturnLanes 每桶归还链数量，必须为正的 2 的幂。
/// @note 归还路径不获取桶锁；无锁进度取决于指针原子操作是否无锁。
/// @warning 用户负责对象生命周期，禁止重复或错误归还。
/// @warning 析构前必须归还全部活动块，并结束所有并发访问。
/// @warning 影响对象布局的配置在各翻译单元中必须一致。
template <std::size_t BucketCount = 32, unsigned ReturnLanes = 2>
    requires (std::has_single_bit(BucketCount) && std::has_single_bit(ReturnLanes))
class BlockPool final {
    static constexpr std::size_t default_alignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__;
    static constexpr std::size_t bucket_mask = BucketCount - 1;
    static constexpr unsigned return_mask = ReturnLanes - 1;

    struct Slab { std::byte* previous; };
    struct Bucket;

    // 块头常驻于用户存储之前。活动时记录所属桶，空闲时复用为链指针。
    union Header {
        Bucket* owner;
        std::byte* next_free;
    };

    struct alignas(TFL_CACHE_LINE_SIZE) Bucket {
        SpinMutex mutex;
        unsigned next_return = 0;
        std::byte* free = nullptr;
        std::byte* slab = nullptr;
        std::size_t unused = 0;

        alignas(TFL_CACHE_LINE_SIZE) std::array<std::atomic<std::byte*>, ReturnLanes> returned{};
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
    static constexpr unsigned return_lanes = ReturnLanes;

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
    /// @pre pointer 为空或来自同一 BlockPool 模板类型的有效活动分配。
    static TFL_FORCE_INLINE void deallocate(void* pointer) noexcept {
        if (!pointer) return;
        auto* slot = static_cast<std::byte*>(pointer) - sizeof(Header);
        auto* header = std::launder(reinterpret_cast<Header*>(slot));
        Bucket& bucket = *header->owner;
        auto& incoming = bucket.returned[_return_index()];
        auto* head = incoming.load(std::memory_order_relaxed);
        do {
            header->next_free = head;
        } while (!incoming.compare_exchange_weak(head, slot, std::memory_order_release,
                                                 std::memory_order_relaxed));
    }

private:
    [[nodiscard]] static TFL_FORCE_INLINE std::size_t _bucket_index() noexcept {
        if constexpr (BucketCount == 1) {
            return 0;
        } else {
            return detail::pool_thread_index() & bucket_mask;
        }
    }

    // 混合桶索引之外的高位，打散映射到同一分配桶的线程。
    [[nodiscard]] static TFL_FORCE_INLINE unsigned _return_index() noexcept {
        if constexpr (ReturnLanes == 1) {
            return 0;
        } else {
            const auto index = detail::pool_thread_index();
            if constexpr (BucketCount == 1) {
                return static_cast<unsigned>(index & return_mask);
            } else {
                constexpr auto shift = std::countr_zero(BucketCount);
                return static_cast<unsigned>((index ^ (index >> shift)) & return_mask);
            }
        }
    }

    // 仅持锁的分配线程摘链。归还方只发布自己的块，从不读取此前链头的内容。
    [[nodiscard]] static TFL_FORCE_INLINE std::byte* _take_returns(Bucket& bucket) noexcept {
        if constexpr (ReturnLanes == 1) {
            auto& incoming = bucket.returned[0];
            if (incoming.load(std::memory_order_relaxed)) {
                return incoming.exchange(nullptr, std::memory_order_acquire);
            }
        } else if constexpr (ReturnLanes == 2) {
            const unsigned index = bucket.next_return;
            auto& first = bucket.returned[index];
            if (first.load(std::memory_order_relaxed)) {
                bucket.next_return = index ^ 1;
                return first.exchange(nullptr, std::memory_order_acquire);
            }
            auto& second = bucket.returned[index ^ 1];
            if (second.load(std::memory_order_relaxed)) {
                // 第二条链为 index ^ 1，其下一轮起点正好是 index。
                return second.exchange(nullptr, std::memory_order_acquire);
            }
        } else {
            for (unsigned offset = 0; offset < ReturnLanes; ++offset) {
                const unsigned index = (bucket.next_return + offset) & return_mask;
                auto& incoming = bucket.returned[index];
                if (incoming.load(std::memory_order_relaxed)) {
                    bucket.next_return = (index + 1) & return_mask;
                    return incoming.exchange(nullptr, std::memory_order_acquire);
                }
            }
        }
        return nullptr;
    }

    // 调用者独占桶且 unused > 0。未使用的块在首次取用时构造块头。
    [[nodiscard]] TFL_FORCE_INLINE void* _take_unused(Bucket& bucket) const noexcept {
        auto* slot = bucket.slab + m_layout.first_header + --bucket.unused * m_layout.stride;
        ::new (static_cast<void*>(slot)) Header{&bucket};
        return slot + sizeof(Header);
    }

    // 调用者独占桶。slot 始终指向 Slab 中的字节存储，块头与用户对象互不覆盖。
    [[nodiscard]] TFL_FORCE_INLINE void* _try_take(Bucket& bucket) const noexcept {
        std::byte* slot = bucket.free;
        if (!slot) slot = _take_returns(bucket);
        if (slot) {
            bucket.free = std::launder(reinterpret_cast<Header*>(slot))->next_free;
            ::new (static_cast<void*>(slot)) Header{&bucket};
            return slot + sizeof(Header);
        }
        if (bucket.unused == 0) return nullptr;
        return _take_unused(bucket);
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

    [[nodiscard]] std::byte* _new_slab() const noexcept {
        void* memory = m_layout.alignment <= default_alignment
                           ? ::operator new(m_layout.slab_bytes, std::nothrow)
                           : ::operator new(m_layout.slab_bytes, std::align_val_t{m_layout.alignment}, std::nothrow);
        return memory ? ::new (memory) std::byte[m_layout.slab_bytes] : nullptr;
    }

    void _attach_slab(Bucket& bucket, std::byte* memory) const {
        if (!memory) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }
        ::new (static_cast<void*>(memory)) Slab{bucket.slab};
        bucket.slab = memory;
        bucket.unused = m_layout.count;
    }

    // 系统分配和释放均在桶锁外。即使系统分配失败，也先尝试接收期间归还的块。
    [[nodiscard]] TFL_NO_INLINE void* _refill(Bucket& bucket) {
        auto* memory = _new_slab();
        void* payload;
        {
            std::lock_guard lock{bucket.mutex};
            payload = _try_take(bucket);
            if (!payload) {
                _attach_slab(bucket, memory);
                // 新 Slab 必有未使用块，无须再次扫描归还链。
                return _take_unused(bucket);
            }
        }
        if (memory) _delete_slab(memory);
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
