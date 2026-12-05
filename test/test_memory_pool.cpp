/// @brief Size classes, pooled raw storage, allocation boundaries and cross-thread returns.
#include "catch_amalgamated.hpp"
#include "../taskflowlite/core/memory_pool.hpp"

#include <algorithm>
#include <array>
#include <barrier>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <thread>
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
    constexpr bool pooled = TFL_ENABLE_GLOBAL_MEMORY_POOL != 0;
    STATIC_REQUIRE(Fixed::capacity(1) == (pooled ? 32 : 1));
    STATIC_REQUIRE(Pool::capacity(0) == 0);
    STATIC_REQUIRE(Pool::capacity(8) == (pooled ? 23 : 8));
    STATIC_REQUIRE(Pool::capacity(82) == 82);
    STATIC_REQUIRE(Pool::capacity(8, Pool::alignment * 2) == 8);
    CHECK(Pool::allocate(0) == nullptr);
    CHECK(Pool::allocate<0>() == nullptr);
    Pool::deallocate<0>(nullptr);
    Pool::deallocate(nullptr, 0);
    CHECK_THROWS_AS(Pool::allocate(0, 0), std::bad_alloc);
    CHECK_THROWS_AS(Pool::allocate(1, 3), std::bad_alloc);

    auto* fixed = Fixed::allocate();
    Fixed::deallocate<32>(fixed);
    auto* runtime = Fixed::allocate(17);
    if constexpr (pooled) CHECK(runtime == fixed);
    Fixed::deallocate(runtime, 17);
    auto* one = Fixed::allocate<1>();
    if constexpr (pooled) CHECK(one == runtime);
    Fixed::deallocate(one);
    Fixed::deallocate(nullptr);

    auto* p = Pool::allocate<8>();
    Pool::deallocate(p, 8);
    auto* same_class = Pool::allocate(23);
    if constexpr (pooled) CHECK(same_class == p);
    Pool::deallocate<23>(same_class);

    constexpr auto over = Pool::alignment * 8;
    p = Pool::allocate<7, over>();
    CHECK(reinterpret_cast<std::uintptr_t>(p) % over == 0);
    Pool::deallocate(p, 7, over);
    p = Pool::allocate(82);
    std::memset(p, 42, 82);
    Pool::deallocate<82>(p);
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

TEST_CASE("BlockPool: invalid and overflowing layouts leave other classes usable", "[allocator][bounds]") {
    using Blocks = tfl::BlockPool<1>;
    CHECK_THROWS_AS(Blocks(0, 1), std::bad_alloc);
    CHECK_THROWS_AS(Blocks(1, 0), std::bad_alloc);
    CHECK_THROWS_AS(Blocks(1, 1, 3), std::bad_alloc);
    CHECK_THROWS_AS(Blocks(limit, 1), std::bad_alloc);
    CHECK_THROWS_AS(Blocks(17, limit), std::bad_alloc);
    static constexpr std::array<std::size_t, 2> sizes{17, limit};
    using Extreme = tfl::MemoryPool<tfl::TableSizeClass<sizes>, 1>;
    if constexpr (TFL_ENABLE_GLOBAL_MEMORY_POOL) {
        CHECK_THROWS_AS(Extreme::allocate(limit), std::bad_alloc);
    }
    auto* p = Extreme::allocate<1>();
    REQUIRE(p != nullptr);
    Extreme::deallocate<1>(p);
}

TEST_CASE("MemoryPool: static owners may acquire storage after construction", "[allocator][lifetime]") {
    using Fixed = tfl::MemoryPool<tfl::PowerOfTwoSizeClass<8, 8>, 2, 8>;
    static std::unique_ptr<void, void(*)(void*)> owner(nullptr, [](void* p) { Fixed::deallocate(p); });
    owner.reset(Fixed::allocate());
    REQUIRE(owner != nullptr);
    // The owner's destructor returns the last block during process teardown.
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

TEST_CASE("MemoryPool: concurrent first use and cross-thread return to one bucket", "[allocator][mt]") {
    using Shared = tfl::MemoryPool<tfl::PowerOfTwoSizeClass<32, 32>, 1, 64>;
    constexpr int threads = 4;
    constexpr int batch = 12;
    std::array<std::array<unsigned char*, batch>, threads> blocks{};
    std::array<bool, threads> valid{};
    std::barrier phase(threads);
    std::vector<std::jthread> workers;
    for (int id = 0; id < threads; ++id) {
        workers.emplace_back([&, id] {
            valid[id] = true;
            phase.arrive_and_wait();
            for (int round = 0; round < 1024; ++round) {
                for (int i = 0; i < batch; ++i) {
                    auto* p = static_cast<unsigned char*>(Shared::allocate());
                    std::memset(p, id * batch + i, 32);
                    blocks[id][i] = p;
                }
                phase.arrive_and_wait();
                const int from = (id + 1) % threads;
                for (int i = 0; i < batch; ++i) {
                    auto* p = blocks[from][i];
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
