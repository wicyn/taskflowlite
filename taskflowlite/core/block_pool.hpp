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

#include "utility.hpp"
#include "macros.hpp"
#include "spin_mutex.hpp"

namespace tfl {

namespace detail {

/// @brief 获取当前线程的固定内存池索引。
/// @note 每个线程首次调用时登记一次；TLS 仅保存序号，不保存池或 Slab 指针。
[[nodiscard]] inline std::size_t pool_thread_index() noexcept {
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
/// 每个线程固定从一个桶分配，归还的块始终进入其原桶。归还线程通过 CAS 发布
/// 独占的块；分配线程持有桶锁，通过 exchange 接管整条归还链，再访问链内节点，
/// 避免逐节点 CAS 弹栈产生的 ABA 问题。
///
/// 优先复用本地空闲链及归还链，其次使用当前 Slab 的未用块，耗尽后按需扩容。
/// Slab 保留至池析构，未用块的块头在首次分配时构造。
/// @tparam BucketCount 桶数量，必须为正的 2 的幂。
/// @note 分配需要桶锁；归还不获取桶锁，无锁进度取决于指针原子操作是否无锁。
/// @note 固定分桶不等于线程独占桶；多个线程可以映射到同一个桶。
/// @note 未启用 prefill 时支持常量初始化，Slab 按需分配。
/// @warning 用户负责存储内对象的生命周期，禁止重复或错误归还。
/// @warning 析构前必须归还全部活动块，并结束所有并发访问。
/// @warning 影响对象布局的配置在各翻译单元中必须一致。
template <std::size_t BucketCount = 32>
    requires (std::has_single_bit(BucketCount))
class BlockPool final : public Immovable<BlockPool<BucketCount>> {
    static constexpr std::size_t default_alignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__;
    static constexpr std::size_t bucket_mask = BucketCount - 1;
    static constexpr unsigned return_lanes = 2;

    // ========================================================================
    // Storage layout
    // ========================================================================

    /// @brief Slab 链头；其后为经过对齐的连续块存储。
    struct Slab {
        std::byte* previous;  ///< 上一个 Slab 的原始地址。
    };

    struct Bucket;

    /// @brief 紧邻用户存储之前的块头，活动与空闲状态复用同一指针空间。
    union Header {
        Bucket* owner;         ///< 活动块所属的原桶。
        std::byte* next_free;  ///< 空闲链中下一块的块头地址。
    };

    /// @brief 独立管理消费端状态、Slab 链和两条原子归还链。
    struct alignas(TFL_CACHE_LINE_SIZE) Bucket {
        SpinMutex mutex;            ///< 保护消费端状态及 Slab 链。
        unsigned next_return = 0;   ///< 下次整链接管时的优先通道。
        std::byte* free = nullptr;  ///< 已独占接管的本地空闲链头。
        std::byte* slab = nullptr;  ///< 最新 Slab，同时为 Slab 链头。
        std::size_t unused = 0;     ///< 当前 Slab 中尚未首次使用的块数。

        // 单桶时隔离消费端与归还端；多桶时保持紧凑布局。
        alignas(BucketCount == 1 ? TFL_CACHE_LINE_SIZE : alignof(std::atomic<std::byte*>))
            std::array<std::atomic<std::byte*>, return_lanes> returned{};
    };

    /// @brief 构造时预计算的 Slab 内存布局。
    struct Layout {
        std::size_t alignment;     ///< Slab 的实际对齐要求。
        std::size_t stride;        ///< 相邻块头的字节距离。
        std::size_t first_header;  ///< 首个块头相对于 Slab 的偏移。
        std::size_t count;         ///< 每个 Slab 包含的块数。
        std::size_t slab_bytes;    ///< 单个 Slab 的总分配字节数。
    };

public:
    static constexpr std::size_t bucket_count = BucketCount;

    /// @brief 创建固定块池，按需扩容或为每个桶预留一个 Slab。
    /// @param block_size 每块用户存储的字节数，必须大于 0。
    /// @param blocks_per_slab 每个 Slab 的块数，必须大于 0。
    /// @param align 用户存储的对齐要求，必须为正的 2 的幂且受平台支持。
    /// @param prefill 是否为每个桶预先申请一个 Slab；块头仍延迟构造。
    /// @note prefill 为 false 时支持常量初始化。
    /// @throws std::bad_alloc 参数无效、布局溢出或预分配失败。
    constexpr explicit BlockPool(std::size_t block_size, std::size_t blocks_per_slab, std::size_t align = default_alignment, bool prefill = false)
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

    /// @brief 释放所有桶持有的 Slab，不负责析构用户对象。
    constexpr ~BlockPool() noexcept {
        if (!std::is_constant_evaluated()) {
            _clear();
        }
    }

    /// @brief 从当前线程对应的桶申请一个原始内存块。
    /// @return 满足构造时尺寸与对齐要求的用户存储地址。
    /// @throws std::bad_alloc 当前桶无可用块且扩容失败。
    [[nodiscard]] TFL_FORCE_INLINE void* allocate() {
        Bucket& bucket = m_buckets[_bucket_index()];
        {
            std::lock_guard lock{bucket.mutex};
            if (void* payload = _try_take(bucket)) {
                return payload;
            }
        }
        return _refill(bucket);
    }

    /// @brief 将活动块归还原桶，nullptr 直接忽略。
    /// @param pointer allocate() 返回的原始用户存储地址。
    /// @pre pointer 为空或来自同一 BlockPool 模板类型的有效活动分配。
    /// @note 支持跨线程归还；用户对象的生命周期须已结束。
    static TFL_FORCE_INLINE void deallocate(void* pointer) noexcept {
        if (!pointer) {
            return;
        }

        auto* slot = static_cast<std::byte*>(pointer) - sizeof(Header);
        auto* header = std::launder(reinterpret_cast<Header*>(slot));
        Bucket& bucket = *header->owner;
        auto& incoming = bucket.returned[_return_index()];
        auto* head = incoming.load(std::memory_order_relaxed);

        // 只修改当前独占块，不解引用旧链头。release 发布链指针及此前写入。
        // CAS 成功后，消费线程即可接管该块；归还线程不得再访问其块头。
        do {
            header->next_free = head;
        } while (!incoming.compare_exchange_weak(head, slot, std::memory_order_release,
                                                 std::memory_order_relaxed));
    }

private:
    // ========================================================================
    // Bucket selection
    // ========================================================================

    /// @brief 获取当前线程的固定分配桶索引。
    [[nodiscard]] static TFL_FORCE_INLINE std::size_t _bucket_index() noexcept {
        if constexpr (BucketCount == 1) {
            return 0;
        } else {
            return detail::pool_thread_index() & bucket_mask;
        }
    }

    /// @brief 选择原桶中的归还通道，混合线程索引的低位与桶索引之外的位。
    /// @note 同桶线程不再必然映射到同一归还通道，但不保证所有负载均匀分布。
    [[nodiscard]] static TFL_FORCE_INLINE unsigned _return_index() noexcept {
        const auto index = detail::pool_thread_index();
        if constexpr (BucketCount == 1) {
            return static_cast<unsigned>(index & 1);
        } else {
            constexpr auto shift = std::countr_zero(BucketCount);
            return static_cast<unsigned>((index ^ (index >> shift)) & 1);
        }
    }

    // ========================================================================
    // Free blocks
    // ========================================================================

    /// @brief 按轮转顺序检查两条归还链，接管首条非空链。
    /// @pre 调用者持有 bucket.mutex。
    /// @note 仅消费端清空链头；生产端只追加节点。acquire 接管后才能读取节点。
    [[nodiscard]] static TFL_FORCE_INLINE std::byte* _take_returns(Bucket& bucket) noexcept {
        const unsigned index = bucket.next_return;
        auto& first = bucket.returned[index];
        if (first.load(std::memory_order_relaxed)) {
            bucket.next_return = index ^ 1;
            return first.exchange(nullptr, std::memory_order_acquire);
        }

        auto& second = bucket.returned[index ^ 1];
        if (second.load(std::memory_order_relaxed)) {
            // 第二条链的下一轮起点仍为 index，无须更新 next_return。
            return second.exchange(nullptr, std::memory_order_acquire);
        }
        return nullptr;
    }

    /// @brief 从当前 Slab 尾部向前取得一个尚未使用的块，并首次构造块头。
    /// @pre 调用者持有 bucket.mutex，且 bucket.unused > 0。
    [[nodiscard]] TFL_FORCE_INLINE void* _take_unused(Bucket& bucket) const noexcept {
        --bucket.unused;
        auto* slot = bucket.slab + m_layout.first_header + bucket.unused * m_layout.stride;
        ::new (static_cast<void*>(slot)) Header{&bucket};
        return slot + sizeof(Header);
    }

    /// @brief 尝试复用空闲块，其次取得当前 Slab 尚未使用的块。
    /// @pre 调用者持有 bucket.mutex。
    /// @return 当前未观察到可用块时返回 nullptr。
    [[nodiscard]] TFL_FORCE_INLINE void* _try_take(Bucket& bucket) const noexcept {
        std::byte* slot = bucket.free;
        if (!slot) {
            slot = _take_returns(bucket);
        }
        if (slot) {
            auto* header = std::launder(reinterpret_cast<Header*>(slot));
            bucket.free = header->next_free;
            header->owner = &bucket;
            return slot + sizeof(Header);
        }
        return bucket.unused == 0 ? nullptr : _take_unused(bucket);
    }

    // ========================================================================
    // Layout calculation
    // ========================================================================

    /// @brief 检查加法溢出。
    [[nodiscard]] static constexpr std::size_t _checked_add(std::size_t a, std::size_t b) {
        if (b > std::numeric_limits<std::size_t>::max() - a) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }
        return a + b;
    }

    /// @brief 将字节数向上对齐，并检查结果是否溢出。
    /// @pre align 为正的 2 的幂。
    [[nodiscard]] static constexpr std::size_t _align_up(std::size_t bytes, std::size_t align) {
        return _checked_add(bytes, (std::size_t{0} - bytes) & (align - 1));
    }

    /// @brief 计算并校验整个 Slab 的布局。
    [[nodiscard]] static constexpr Layout _make_layout(std::size_t bytes, std::size_t count, std::size_t align) {
        if (bytes == 0 || count == 0 || !std::has_single_bit(align)) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }

        align = std::max({align, alignof(Header), alignof(Slab)});

        // 用户地址满足对齐要求；块头紧邻用户存储之前。
        const auto payload = _align_up(sizeof(Slab) + sizeof(Header), align);
        const auto stride = _align_up(_checked_add(sizeof(Header), bytes), align);
        const auto first_end = _checked_add(payload, bytes);

        // 最后一个块之后不需要额外的对齐填充。
        if (count - 1 > (std::numeric_limits<std::size_t>::max() - first_end) / stride) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }
        return {align, stride, payload - sizeof(Header), count, first_end + (count - 1) * stride};
    }

    // ========================================================================
    // Slab allocation / refill
    // ========================================================================

    /// @brief 申请一个尚未挂入桶的 Slab，失败时返回 nullptr。
    [[nodiscard]] std::byte* _new_slab() const noexcept {
        void* memory = m_layout.alignment <= default_alignment
                           ? ::operator new(m_layout.slab_bytes, std::nothrow)
                           : ::operator new(m_layout.slab_bytes, std::align_val_t{m_layout.alignment}, std::nothrow);
        return memory ? ::new (memory) std::byte[m_layout.slab_bytes] : nullptr;
    }

    /// @brief 将新 Slab 挂入桶，并初始化未用块计数。
    /// @pre 调用者独占桶，且旧 Slab 不存在未用块。
    void _attach_slab(Bucket& bucket, std::byte* memory) const {
        if (!memory) [[unlikely]] {
            TFL_THROW(std::bad_alloc{});
        }
        ::new (static_cast<void*>(memory)) Slab{bucket.slab};
        bucket.slab = memory;
        bucket.unused = m_layout.count;
    }

    /// @brief 锁外申请 Slab，持锁复查后决定是否挂载。
    /// @note 即使系统分配失败，也先尝试使用期间归还或新增的可用块。
    [[nodiscard]] TFL_NO_INLINE void* _refill(Bucket& bucket) {
        auto* memory = _new_slab();
        void* payload;
        {
            std::lock_guard lock{bucket.mutex};
            payload = _try_take(bucket);
            if (!payload) {
                _attach_slab(bucket, memory);
                return _take_unused(bucket);
            }
        }

        // 复查成功时，新 Slab 未被挂载，直接在锁外释放。
        if (memory) {
            _delete_slab(memory);
        }
        return payload;
    }

    /// @brief 以与申请时匹配的方式释放 Slab 原始存储。
    void _delete_slab(void* memory) const noexcept {
        if (m_layout.alignment <= default_alignment) {
            ::operator delete(memory);
        } else {
            ::operator delete(memory, std::align_val_t{m_layout.alignment});
        }
    }

    /// @brief 释放全部 Slab；用于析构及构造失败时的清理。
    /// @pre 不存在并发访问及活动分配。
    void _clear() noexcept {
        for (Bucket& bucket : m_buckets) {
            while (auto* slab = bucket.slab) {
                bucket.slab = std::launder(reinterpret_cast<Slab*>(slab))->previous;
                _delete_slab(slab);
            }
        }
    }

    // ========================================================================
    // Data members
    // ========================================================================

    const Layout m_layout;
    std::array<Bucket, BucketCount> m_buckets{};
};

}  // namespace tfl
