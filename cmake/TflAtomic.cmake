# Probe the pointer and counter widths used by the queues and pools.
function(tfl_find_atomic_library result)
    set(${result} "" PARENT_SCOPE)
    if(MSVC OR APPLE)
        return()
    endif()
    # Individual consumers can request a lower dialect before linking this C++20 target.
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    include(CheckCXXSourceCompiles)
    include(CMakePushCheckState)
    cmake_push_check_state(RESET)
    set(_tfl_atomic_probe "
        #include <atomic>
        #include <cstdint>
        std::atomic<void*> head{};
        std::atomic<std::uint64_t> count{};
        int main() {
            void* expected = nullptr;
            count.fetch_add(1);
            return head.compare_exchange_strong(expected, &count) ? 0 : 1;
        }")
    check_cxx_source_compiles("${_tfl_atomic_probe}" TFL_HAS_NATIVE_WORD_ATOMICS)
    if(NOT TFL_HAS_NATIVE_WORD_ATOMICS)
        set(CMAKE_REQUIRED_LIBRARIES atomic)
        check_cxx_source_compiles("${_tfl_atomic_probe}" TFL_HAS_WORD_LIBATOMIC)
        if(NOT TFL_HAS_WORD_LIBATOMIC)
            message(FATAL_ERROR "The target needs pointer and 64-bit atomic operations")
        endif()
        set(${result} atomic PARENT_SCOPE)
    endif()
    cmake_pop_check_state()
endfunction()
