/// @brief System allocation boundaries and matching runtime/template deallocation.
#include "catch_amalgamated.hpp"
#include "../taskflowlite/core/system_allocator.hpp"

#include <cstdint>
#include <cstring>
#include <new>
#include <thread>

TEST_CASE("SystemAllocator validates alignment before handling an empty request", "[allocator][system]") {
    using Alloc = tfl::SystemAllocator;
    STATIC_REQUIRE(Alloc::capacity(37) == 37);
    CHECK(Alloc::allocate(0) == nullptr);
    CHECK(Alloc::allocate<0>() == nullptr);
    Alloc::deallocate(nullptr, 0);
    Alloc::deallocate<0>(nullptr);
    CHECK_THROWS_AS(Alloc::allocate(0, 0), std::bad_alloc);
    CHECK_THROWS_AS(Alloc::allocate(37, 3), std::bad_alloc);
}

TEST_CASE("SystemAllocator supports aligned blocks outliving their allocating thread", "[allocator][system]") {
    using Alloc = tfl::SystemAllocator;
    constexpr auto align = 4 * Alloc::alignment;
    unsigned char* p{};
    std::jthread([&] {
        p = static_cast<unsigned char*>(Alloc::allocate<37, align>());
        std::memset(p, 42, 37);
    }).join();
    CHECK(reinterpret_cast<std::uintptr_t>(p) % align == 0);
    CHECK(p[36] == 42);
    Alloc::deallocate(p, 37, align);

    void* q = Alloc::allocate(37);
    CHECK(reinterpret_cast<std::uintptr_t>(q) % Alloc::alignment == 0);
    Alloc::deallocate<37>(q);
}
