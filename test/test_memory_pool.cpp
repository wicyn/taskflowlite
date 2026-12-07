/// @brief Size classes, pooled raw storage, allocation boundaries and cross-thread returns.
#include "catch_amalgamated.hpp"
#include "../taskflowlite/core/memory_pool.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <bit>
#include <cstdint>
#include <cstring>
#include <limits>
#include <thread>
#include <type_traits>
#include <vector>

namespace {

inline constexpr std::array<std::size_t, 4> odd_sizes{1, 7, 23, 81};
using Table = tfl::TableSizeClass<odd_sizes>;
using Pool = tfl::MemoryPool<Table, 1, 31>;
constexpr auto limit = std::numeric_limits<std::size_t>::max();

template <typename Policy>
bool exact_indices() {
    using Traits = tfl::SizeClassTraits<Policy>;
    std::size_t index = 0;
    for (std::size_t bytes = 0; bytes <= Traits::max_size(); ++bytes) {
        if (bytes > Traits::size(index)) ++index;
        if (Traits::index(bytes) != index) return false;
    }
    return Traits::index(Traits::max_size() + 1) == Traits::count() &&
           Traits::index(limit) == Traits::count();
}

}  // namespace

TEST_CASE("Size classes select the smallest fitting capacity", "[allocator][size_class]") {
    CHECK(exact_indices<Table>());
    static constexpr std::array<std::size_t, 4> aligned_sizes{1024, 3072, 5120, 8192};
    CHECK(exact_indices<tfl::TableSizeClass<aligned_sizes>>());
    static constexpr std::array<std::size_t, 3> sparse_sizes{1, 4097, 8193};
    CHECK(exact_indices<tfl::TableSizeClass<sparse_sizes>>());
    CHECK(exact_indices<tfl::PowerOfTwoSizeClass<7, 99>>());
    CHECK(exact_indices<tfl::SubdividedSizeClass<13, 249, 4>>());
    CHECK(exact_indices<tfl::HybridSizeClass<4, 64, 64, 1>>());
    CHECK(exact_indices<tfl::DefaultMemoryPool::policy_type>());
    using Largest = tfl::SizeClassTraits<tfl::SubdividedSizeClass<1, std::bit_floor(limit), 1>>;
    STATIC_REQUIRE(Largest::index(Largest::max_size()) == Largest::count() - 1);
    STATIC_REQUIRE(Largest::index(limit) == Largest::count());
}

TEST_CASE("MemoryPool: matching fixed, template and runtime routes", "[allocator][memory_pool]") {
    using Fixed = tfl::MemoryPool<tfl::PowerOfTwoSizeClass<32, 32>, 1, 1>;
    Fixed fixed_pool;
    Pool pool;
    STATIC_REQUIRE(Fixed::capacity(1) == 32);
    STATIC_REQUIRE(Pool::capacity(0) == 0);
    STATIC_REQUIRE(Pool::capacity(8) == 23);
    STATIC_REQUIRE(Pool::capacity(82) == 82);
    STATIC_REQUIRE(Pool::capacity(8, Pool::alignment * 2) == 8);
    CHECK(pool.allocate(0) == nullptr);
    CHECK(pool.allocate<0>() == nullptr);
    Pool::deallocate<0>(nullptr);
    Pool::deallocate(nullptr, 0);
    CHECK_THROWS_AS(pool.allocate(0, 0), std::bad_alloc);
    CHECK_THROWS_AS(pool.allocate(1, 3), std::bad_alloc);

    auto* fixed = fixed_pool.allocate();
    Fixed::deallocate<32>(fixed);
    auto* runtime = fixed_pool.allocate(17);
    CHECK(runtime == fixed);
    Fixed::deallocate(runtime, 17);
    auto* one = fixed_pool.allocate<1>();
    CHECK(one == runtime);
    Fixed::deallocate(one);
    Fixed::deallocate(nullptr);

    auto* p = pool.allocate<8>();
    Pool::deallocate(p, 8);
    auto* same_class = pool.allocate(23);
    CHECK(same_class == p);
    Pool::deallocate<23>(same_class);

    constexpr auto over = Pool::alignment * 8;
    p = pool.allocate<7, over>();
    CHECK(reinterpret_cast<std::uintptr_t>(p) % over == 0);
    Pool::deallocate(p, 7, over);
    p = pool.allocate(82);
    std::memset(p, 42, 82);
    Pool::deallocate<82>(p);
}

TEST_CASE("The global allocation entry selects the configured backend", "[allocator][memory_pool]") {
    using Backend = std::conditional_t<TFL_ENABLE_GLOBAL_MEMORY_POOL != 0,
                                       tfl::DefaultMemoryPool, const tfl::SystemAllocator>;
    STATIC_REQUIRE(std::is_same_v<decltype(tfl::default_memory_pool), Backend>);
    STATIC_REQUIRE(tfl::default_memory_pool.capacity(17) == (TFL_ENABLE_GLOBAL_MEMORY_POOL ? 32 : 17));
    auto* p = tfl::default_memory_pool.allocate<17>();
    REQUIRE(p != nullptr);
    std::memset(p, 42, tfl::default_memory_pool.capacity(17));
    tfl::default_memory_pool.deallocate(p, 17);
}

TEST_CASE("BlockPool: odd payloads stay independent at every alignment", "[allocator][alignment]") {
    const std::size_t align = GENERATE(1, 8, 16, 64, 256);
    tfl::BlockPool<1> pool(19, 3, align);
    std::vector<unsigned char*> blocks;
    for (int i = 0; i < 17; ++i) {
        auto* p = static_cast<unsigned char*>(pool.allocate());
        REQUIRE(reinterpret_cast<std::uintptr_t>(p) % align == 0);
        std::memset(p, i, 19);
        blocks.push_back(p);
    }
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        CHECK(std::all_of(blocks[i], blocks[i] + 19, [i](auto byte) { return byte == i; }));
        pool.deallocate(blocks[i]);
    }
}

TEST_CASE("Pool construction rejects invalid and overflowing slab layouts", "[allocator][bounds]") {
    using Blocks = tfl::BlockPool<1>;
    CHECK_THROWS_AS(Blocks(0, 1), std::bad_alloc);
    CHECK_THROWS_AS(Blocks(1, 0), std::bad_alloc);
    CHECK_THROWS_AS(Blocks(1, 1, 3), std::bad_alloc);
    CHECK_THROWS_AS(Blocks(limit, 1), std::bad_alloc);
    CHECK_THROWS_AS(Blocks(17, limit), std::bad_alloc);
    static constexpr std::array<std::size_t, 2> sizes{17, limit};
    using Extreme = tfl::MemoryPool<tfl::TableSizeClass<sizes>, 1>;
    CHECK_THROWS_AS(Extreme{}, std::bad_alloc);
}

TEST_CASE("MemoryPool: static deallocation returns storage to the owning instance", "[allocator][lifetime]") {
    using Fixed = tfl::MemoryPool<tfl::PowerOfTwoSizeClass<8, 8>, 1, 8>;
    Fixed first;
    auto* p = first.allocate();
    {
        Fixed second;
        auto* q = second.allocate();
        CHECK(q != p);
        Fixed::deallocate(p);
        Fixed::deallocate(q);
        auto* reused = second.allocate();
        CHECK(reused == q);
        Fixed::deallocate(reused);
    }
    auto* reused = first.allocate();
    CHECK(reused == p);
    Fixed::deallocate(reused);
}

TEST_CASE("BlockPool: one allocator recovers every block published by many returners", "[allocator][mt]") {
    constexpr int threads = 8;
    constexpr int items_per_thread = 61;
    std::array<void*, threads * items_per_thread> original, recovered;
    tfl::BlockPool<1> pool(32, original.size());
    for (auto& block : original) block = pool.allocate();
    std::barrier start(threads);
    std::vector<std::jthread> workers;
    for (int id = 0; id < threads; ++id) {
        workers.emplace_back([&, id] {
            start.arrive_and_wait();
            for (int i = 0; i < items_per_thread; ++i) pool.deallocate(original[id * items_per_thread + i]);
        });
    }
    for (auto& worker : workers) worker.join();
    for (auto& block : recovered) block = pool.allocate();
    std::ranges::sort(original);
    std::ranges::sort(recovered);
    CHECK(recovered == original);
    for (void* block : recovered) pool.deallocate(block);
}

TEST_CASE("MemoryPool: concurrent allocation and cross-thread return to one bucket", "[allocator][mt]") {
    using Shared = tfl::MemoryPool<tfl::PowerOfTwoSizeClass<32, 32>, 1, 64>;
    Shared pool;
    constexpr int threads = 4;
    constexpr int batch = 12;
    std::array<std::array<std::atomic<unsigned char*>, batch>, threads> blocks{};
    std::array<bool, threads> valid{};
    std::barrier phase(threads);
    std::vector<std::jthread> workers;
    for (int id = 0; id < threads; ++id) {
        workers.emplace_back([&, id] {
            valid[id] = true;
            phase.arrive_and_wait();
            for (int round = 0; round < 1024; ++round) {
                for (int i = 0; i < batch; ++i) {
                    auto* p = static_cast<unsigned char*>(pool.allocate());
                    std::memset(p, id * batch + i, 32);
                    // Publish the payload explicitly so TSan sees the handoff across libc++'s barrier.
                    blocks[id][i].store(p, std::memory_order_release);
                }
                phase.arrive_and_wait();
                const int from = (id + 1) % threads;
                for (int i = 0; i < batch; ++i) {
                    auto* p = blocks[from][i].load(std::memory_order_acquire);
                    valid[id] &= std::all_of(p, p + 32, [=](auto b) { return b == from * batch + i; });
                    Shared::deallocate(p);
                }
                phase.arrive_and_wait();
            }
        });
    }
    for (auto& worker : workers) worker.join();
    CHECK(std::all_of(valid.begin(), valid.end(), [](bool ok) { return ok; }));
}
