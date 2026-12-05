#pragma once

#include <cstdio>
#include <exception>

namespace tfl_tools {

// Use the return code for expected failures and report exceptions at the process boundary.
template <typename... Args>
int run_program(int (*program)(Args...), Args... args) noexcept {
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
    try {
        return program(args...);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
    } catch (...) {
        std::fputs("Unexpected non-standard exception\n", stderr);
    }
    return 1;
#else
    return program(args...);
#endif
}

}  // namespace tfl_tools
