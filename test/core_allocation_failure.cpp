/// @file core_allocation_failure.cpp
/// @brief Allocation failure regressions, isolated from Catch2 and sanitizers.
#include "../tools/run_program.hpp"
#include "../taskflowlite/taskflowlite.hpp"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <thread>

namespace {
thread_local int fail_after = -1;
thread_local int* allocation_balance = nullptr;
thread_local std::atomic<int>* failure_phase = nullptr;
thread_local bool failed_aligned = false;
struct ThrowOnCopy {
    ThrowOnCopy() = default;
    ThrowOnCopy(const ThrowOnCopy&) { throw std::runtime_error("replacement construction"); }
    void operator()() const noexcept {}
};

void check(bool value) {
    if (!value) std::exit(1);
}

void await_concurrent_allocation(bool aligned) noexcept {
    failed_aligned = aligned;
    failure_phase->store(1, std::memory_order_release);
    failure_phase->notify_one();
    failure_phase->wait(1, std::memory_order_acquire);
}

void pool_allocation_failure() {
    int balance = 0;
    allocation_balance = &balance;
    fail_after = 2;
    try {
        tfl::BlockPool<4> pool(17, 2, 1, true);
        check(false);
    } catch (const std::bad_alloc&) {
        check(balance == 0);  // Both earlier buckets released their slabs.
    }
    {
        tfl::BlockPool<8> pool(17, 1);
        auto* first = static_cast<unsigned char*>(pool.allocate());
        *first = 42;
        fail_after = 0;
        try { (void)pool.allocate(); check(false); }
        catch (const std::bad_alloc&) { check(*first == 42 && balance == 1); }
        pool.deallocate(first);
        for (int i = 0; i < 16; ++i) {
            void* reused = pool.allocate();
            check(reused == first && balance == 1);
            pool.deallocate(reused);
        }
    }
    check(balance == 0);
    allocation_balance = nullptr;

    std::atomic<int> phase{0};
    tfl::BlockPool<1> pool(32, 1);
    void* held = pool.allocate();
    using Shared = tfl::MemoryPool<tfl::PowerOfTwoSizeClass<32, 32>, 1, 32>;
    for (const bool first_use : {false, true}) {
        if (first_use && !TFL_ENABLE_GLOBAL_MEMORY_POOL) continue;
        phase.store(0, std::memory_order_relaxed);
        std::jthread worker{[&] {
            phase.wait(0, std::memory_order_acquire);
            if (first_use) Shared::deallocate(Shared::allocate());
            else pool.deallocate(held);
            phase.store(2, std::memory_order_release);
            phase.notify_one();
        }};
        failure_phase = &phase;
        fail_after = 0;
        // Another thread returns a block or publishes the size class before new fails.
        if (first_use) {
            Shared::deallocate(Shared::allocate());
        } else {
            void* reused = pool.allocate();
            check(reused == held);
            pool.deallocate(reused);
        }
        failure_phase = nullptr;
        check(phase.load(std::memory_order_acquire) == 2);
        constexpr bool aligned_class = alignof(tfl::BlockPool<1>) > __STDCPP_DEFAULT_NEW_ALIGNMENT__;
        check(failed_aligned == (first_use && aligned_class));
    }
}

void submission_sweep(int scope) {
    tfl::Executor executor(4);
    int failures = 0, successes = 0;
    for (int fault = 0; fault < 12; ++fault) {
        std::atomic<bool> release{false};
        auto blocking = [&] { while (!release.load()) std::this_thread::yield(); };
        auto a = executor.async(blocking);
        auto b = executor.async(blocking);
        auto deferred = executor.defer_async([] { return 42; });
        tfl::AsyncFuture<int> child;
        tfl::AsyncFuture<void> empty;
        auto submit = [&](auto& submitter) {
            try {
                fail_after = fault;
                child = submitter.async([] { return 42; }, a, empty, b, a);
                fail_after = -1;
                ++successes;
            } catch (const std::bad_alloc&) {
                fail_after = -1;
                ++failures;
            }
            release = true;
        };
        if (scope == 0) {
            try {
                fail_after = fault;
                child = deferred.start(a, empty, b, a);
                fail_after = -1;
                ++successes;
            } catch (const std::bad_alloc&) {
                fail_after = -1;
                ++failures;
                check(!deferred.running());
                check(executor.num_topologies() == 2);
            }
            release = true;
            if (!child) child = deferred.start(a, empty, b, a);
        } else if (scope == 1) {
            submit(executor);
        } else {
            executor.async([&](tfl::Runtime& rt) {
                if (scope == 2) {
                    submit(rt);
                    rt.cowait();
                } else {
                    tfl::TaskGroup group(rt);
                    submit(group);
                    group.cowait();
                    check(group.size() == 0);
                }
            }).get();
        }
        if (child) check(child.get() == 42);
        a.get();
        b.get();
        executor.wait_for_all();
        child.reset();
        deferred.reset();
        check(a.use_count() == 1 && b.use_count() == 1);
        check(executor.num_topologies() == 0);
        check(executor.async([] { return 7; }).get() == 7);
        executor.wait_for_all();
    }
    check(failures > 0 && successes > 0);
}
}

// This target is never linked into Catch2 or an ASan binary. Only the submitting
// thread is faulted; worker allocations are unaffected.
void* operator new(std::size_t size) {
    if (fail_after == 0) {
        fail_after = -1;
        if (failure_phase) await_concurrent_allocation(false);
        throw std::bad_alloc{};
    }
    if (fail_after > 0) --fail_after;
    if (void* value = std::malloc(size ? size : 1)) {
        if (allocation_balance) ++*allocation_balance;
        return value;
    }
    throw std::bad_alloc{};
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    if (failure_phase && fail_after == 0) {
        fail_after = -1;
        await_concurrent_allocation(true);
        return nullptr;
    }
    try { return ::operator new(size, align); }
    catch (...) { return nullptr; }
}
void operator delete(void* value) noexcept {
    if (allocation_balance && value) --*allocation_balance;
    std::free(value);
}
void operator delete[](void* value) noexcept { ::operator delete(value); }
void operator delete(void* value, std::size_t) noexcept { ::operator delete(value); }
void operator delete[](void* value, std::size_t) noexcept { ::operator delete(value); }

static int run_failure_test(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc != 2) return 2;
    if (std::strcmp(argv[1], "pool") == 0) {
        pool_allocation_failure();
        return 0;
    }
    for (int scope = 0; scope < 4; ++scope) {
        const char* cases[] = {"deferred", "executor", "runtime", "group"};
        if (std::strcmp(argv[1], cases[scope]) == 0) {
            submission_sweep(scope);
            return 0;
        }
    }
    if (std::strcmp(argv[1], "payload_construction") == 0) {
        tfl::Flow flow;
        tfl::Executor executor(1);
        auto owner = std::make_shared<int>(0);
        std::weak_ptr<int> capture = owner;
        auto first = flow.emplace([owner] { ++*owner; });
        first.precede(flow.placeholder());
        owner.reset();
        ThrowOnCopy callable;
        try { (void)flow.emplace(callable); }
        catch (const std::runtime_error&) {
            check(flow.size() == 2 && first.num_successors() == 1);
            executor.corun(flow);
            auto value = capture.lock();
            check(value && *value == 1);
            value.reset();
            flow.clear();
            return capture.expired() ? 0 : 1;
        }
        return 1;
    }

    tfl::Executor executor(2);
    if (std::strcmp(argv[1], "completed_dependency") == 0) {
        auto predecessor = executor.async([] {});
        executor.wait_for_all();
        auto task = executor.defer_async([] {});
        bool caught = false;
        fail_after = 0; // Completed dependencies no longer allocate a predecessor table.
        try { task.start(predecessor); } catch (const std::bad_alloc&) { caught = true; }
        fail_after = -1;
        if (caught) return 3;
        task.get();
        executor.wait_for_all();
        return predecessor.use_count() == 1 ? 0 : 1;
    }
    if (std::strcmp(argv[1], "link_alloc") == 0) {
        std::atomic<bool> release{false};
        auto predecessor = executor.async([&] {
            while (!release.load()) std::this_thread::yield();
        });
        auto task = executor.defer_async([] {});
        bool caught = false;
        fail_after = 0; // The live predecessor's first successor allocation fails.
        try { task.start(predecessor); } catch (const std::bad_alloc&) { caught = true; }
        fail_after = -1;
        std::printf("caught=%d running=%d topologies=%zu; releasing predecessor\n",
                    caught, task.running(), executor.num_topologies());
        release = true;
        predecessor.get(); // No predecessor lock may survive failed registration.
        if (!caught) return 3;
        if (!task.running()) task.start(predecessor);
        task.get();
        executor.wait_for_all();
        return executor.num_topologies() == 0 ? 0 : 1;
    }
    return 2;
}

int main(int argc, char** argv) {
    return tfl_tools::run_program(run_failure_test, argc, argv);
}
