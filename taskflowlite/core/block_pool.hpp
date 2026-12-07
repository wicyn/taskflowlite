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
#include <initializer_list>
#include <limits>
#include <mutex>
#include <new>

#include "utility.hpp"
#include "macros.hpp"
#include "spin_mutex.hpp"

namespace tfl {

// ============================================================================
// BlockPool
// ============================================================================

/// @brief 分桶式并发固定块尺寸原始内存池。
///
/// 每个线程固定从一个桶分配，每个桶仅维护一条原子归还链。归还线程通过 CAS 发布
/// 独占的块至其原桶；分配线程持有桶锁，通过 exchange 接管整条归还链，再访问链内节点，
/// 避免逐节点 CAS 弹栈产生的 ABA 问题。
///
/// 构造时为前 PrefillCount 个桶各创建并直接挂载一个完整 Slab，其余桶按需分配。
/// 构造线程无须登记索引。相同模板特化共享线程索引，各实例独立管理内存。
/// 优先复用本地空闲链，其次接管归还链；耗尽后整批填充新 Slab。Slab 保留至池析构。
/// @tparam BucketCount 桶数量，必须为正的 2 的幂。
/// @tparam PrefillCount 初始预填充的桶数量，范围为 [0, BucketCount]，默认全部填充。
/// @note 分配需要桶锁；归还不获取桶锁，无锁进度取决于指针原子操作是否无锁。
/// @note 固定分桶不等于线程独占桶；多个线程可以映射到同一个桶。
/// @warning 用户负责存储内对象的生命周期，禁止重复或错误归还。
/// @warning 并发访问前须安全发布池实例；析构前须归还全部活动块并结束所有并发访问。
/// @warning 影响对象布局的配置在各翻译单元中必须一致。
template <std::size_t BucketCount = 32, std::size_t PrefillCount = BucketCount>
    requires (std::has_single_bit(BucketCount)) && (PrefillCount <= BucketCount)
class BlockPool final : public Immovable<BlockPool<BucketCount, PrefillCount>> {
    static constexpr std::size_t default_alignment = __STDCPP_DEFAULT_NEW_ALIGNMENT__;
    static constexpr std::size_t bucket_mask = BucketCount - 1;
    using ReturnHead = std::atomic<std::byte*>;

    // ========================================================================
    // Storage layout
    // ========================================================================

    /// @brief Slab 链头；其后为经过对齐的连续块存储。
    struct Slab {
        std::byte* previous;  ///< 上一个 Slab 的原始地址。
    };

    /// @brief 活动块保存归还链的地址，空闲块在同一位置保存后继。
    union Header {
        ReturnHead* home;
        std::byte* next;
    };

    /// @brief 原子归还链单独占用缓存行，与持锁访问的分配状态隔开。
    struct alignas(TFL_CACHE_LINE_SIZE) Bucket {
        SpinMutex mutex;            ///< 保护消费端状态及 Slab 链。
        std::byte* free = nullptr;  ///< 已独占接管的本地空闲链头。
        std::byte* slab = nullptr;  ///< 最新 Slab，同时为 Slab 链头。

        alignas(TFL_CACHE_LINE_SIZE) ReturnHead returned{nullptr};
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
    static constexpr std::size_t prefill_count = PrefillCount;

    /// @brief 创建固定块池，为前 PrefillCount 个桶直接挂载完整 Slab。
    /// @param block_size 每块用户存储的字节数，必须大于 0。
    /// @param blocks_per_slab 每个 Slab 的块数，必须大于 0。
    /// @param align 用户存储的对齐要求，必须为正的 2 的幂且受平台支持。
    /// @throws std::bad_alloc 参数无效、布局溢出或预分配失败。
    explicit BlockPool(std::size_t block_size, std::size_t blocks_per_slab, std::size_t align = default_alignment)
        : m_layout{_make_layout(block_size, blocks_per_slab, align)} {
        for (std::size_t i = 0; i < PrefillCount; ++i) {
            auto* slab = _new_slab();
            if (!slab) [[unlikely]] {
                _clear();
                TFL_THROW(std::bad_alloc{});
            }
            _attach_slab(m_buckets[i], slab);
        }
    }

    /// @brief 释放各桶持有的 Slab，不负责析构用户对象。
    ~BlockPool() noexcept {
        _clear();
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

        auto* address = static_cast<std::byte*>(pointer) - sizeof(Header);
        auto* header = std::launder(reinterpret_cast<Header*>(address));
        auto& incoming = *header->home;
        auto* head = incoming.load(std::memory_order_relaxed);

        // 只修改当前独占块，不解引用旧链头。release 发布链指针及此前写入。
        // CAS 成功后，消费线程即可接管该块；归还线程不得再访问其块头。
        do {
            header->next = head;
        } while (!incoming.compare_exchange_weak(head, address, std::memory_order_release,
                                                 std::memory_order_relaxed));
    }

private:
    // ========================================================================
    // Bucket selection
    // ========================================================================

    /// @brief 相同模板特化的池共享线程固定索引，每个线程仅登记一次。
    /// @note TLS 只保存桶号，不保存池实例地址或 Slab 指针。
    [[nodiscard]] static TFL_FORCE_INLINE std::size_t _bucket_index() noexcept {
        if constexpr (BucketCount == 1) {
            return 0;
        } else {
            static constinit std::atomic<std::size_t> next{0};
            thread_local const auto index = next.fetch_add(1, std::memory_order_relaxed) & bucket_mask;
            return index;
        }
    }

    // ========================================================================
    // Free blocks
    // ========================================================================

    /// @brief 尝试复用本地空闲块或批量接管归还链，不访问布局信息。
    /// @pre 调用者持有 bucket.mutex。
    /// @return 当前未观察到可用块时返回 nullptr。
    [[nodiscard]] static TFL_FORCE_INLINE void* _try_take(Bucket& bucket) noexcept {
        auto* block = bucket.free;
        if (!block && bucket.returned.load(std::memory_order_relaxed)) {
            // 只有持锁的分配端摘链。acquire 与归还端的 release CAS 配对。
            block = bucket.returned.exchange(nullptr, std::memory_order_acquire);
        }
        if (!block) [[unlikely]] {
            return nullptr;
        }

        auto* header = std::launder(reinterpret_cast<Header*>(block));
        bucket.free = header->next;
        header->home = &bucket.returned;
        return block + sizeof(Header);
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

    /// @brief 申请 Slab，并在锁外构造全部 Header、连接完整空闲链。
    /// @return Slab 原始地址；系统分配失败时返回 nullptr。
    [[nodiscard]] std::byte* _new_slab() const noexcept {
        void* memory = m_layout.alignment <= default_alignment
                           ? ::operator new(m_layout.slab_bytes, std::nothrow)
                           : ::operator new(m_layout.slab_bytes, std::align_val_t{m_layout.alignment}, std::nothrow);
        if (!memory) [[unlikely]] {
            return nullptr;
        }

        auto* slab = ::new (memory) std::byte[m_layout.slab_bytes];
        std::byte* head = nullptr;
        for (std::size_t i = 0; i < m_layout.count; ++i) {
            auto* address = slab + m_layout.first_header + i * m_layout.stride;
            ::new (static_cast<void*>(address)) Header{.next = head};
            head = address;
        }
        return slab;
    }

    /// @brief 将预先构造好的 Slab 与完整空闲链以 O(1) 操作挂入桶。
    /// @pre 调用者独占桶；memory 为来自 _new_slab() 的非空地址。
    void _attach_slab(Bucket& bucket, std::byte* memory) const noexcept {
        ::new (static_cast<void*>(memory)) Slab{bucket.slab};
        bucket.slab = memory;

        auto* tail = memory + m_layout.first_header;
        auto* header = std::launder(reinterpret_cast<Header*>(tail));
        header->next = bucket.free;
        bucket.free = tail + (m_layout.count - 1) * m_layout.stride;
    }

    /// @brief 锁外申请新 Slab，持锁复查空闲链后按需挂载。
    /// @note 即使系统分配失败，也先尝试使用期间归还或新增的可用块。
    [[nodiscard]] TFL_NO_INLINE void* _refill(Bucket& bucket) {
        auto* memory = _new_slab();
        void* payload;
        {
            std::lock_guard lock{bucket.mutex};
            payload = _try_take(bucket);
            if (!payload) {
                if (!memory) [[unlikely]] {
                    TFL_THROW(std::bad_alloc{});
                }
                _attach_slab(bucket, memory);
                return _try_take(bucket);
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

    /// @brief 释放所有桶持有的 Slab；用于析构及构造失败时的回滚。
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
