/// @brief Shared-pool allocation and release, including cross-thread handoff.
#include <array>
#include <barrier>
#include <cstddef>
#include <thread>
#include <vector>

#include <taskflowlite/core/memory_pool.hpp>

#include "../tools/run_program.hpp"
#include "bench_common.hpp"

namespace {

constexpr int batch_size = 64;
constexpr std::array<std::size_t, 4> sizes{16, 48, 256, 1024};
using Batch = std::array<unsigned char*, batch_size>;

template <typename Pool>
void fill(Pool& pool, Batch& batch) {
    for (int i = 0; i < batch_size; ++i) {
        batch[i] = static_cast<unsigned char*>(pool.allocate(sizes[i % sizes.size()]));
        *batch[i] = static_cast<unsigned char>(i);
    }
}

template <typename Pool>
int release(const Batch& batch) {
    int valid = 0;
    for (int i = 0; i < batch_size; ++i) {
        if (g_verify) valid += *batch[i] == i;
        Pool::deallocate(batch[i], sizes[i % sizes.size()]);
    }
    return valid;
}

template <typename Pool = tfl::DefaultMemoryPool>
void measure(int threads, bool handoff) {
    const int rounds = bench_runs(8192);
    Pool pool;
    std::vector<Batch> batches(threads);
    std::barrier gate(threads + 1);
    std::barrier exchange(threads);
    std::vector<std::jthread> workers;
    g_counter = 0;
    for (int id = 0; id < threads; ++id) {
        workers.emplace_back([&, id] {
            Batch& own = batches[id];
            const Batch& returned = batches[handoff ? (id + 1) % threads : id];
            fill(pool, own);
            release<Pool>(own);
            gate.arrive_and_wait();
            gate.arrive_and_wait();
            int valid = 0;
            for (int round = 0; round < rounds; ++round) {
                fill(pool, own);
                if (handoff) exchange.arrive_and_wait();
                valid += release<Pool>(returned);
                if (handoff) exchange.arrive_and_wait();
            }
            g_counter.fetch_add(valid, std::memory_order_relaxed);
            gate.arrive_and_wait();
        });
    }
    gate.arrive_and_wait();
    {
        Timer timer("MemoryPool | threads=" + std::to_string(threads) +
                    " | buckets=" + std::to_string(Pool::bucket_count) +
                    (Pool::single_class ? " | class=" + std::to_string(Pool::max_block_size) : "") + " | " +
                    (handoff ? "cross-thread" : "local") + " | " +
                    std::to_string(threads * rounds * batch_size) + " alloc/free pairs");
        gate.arrive_and_wait();
        gate.arrive_and_wait();
    }
    verify(threads * rounds * batch_size);
}

// One allocator keeps filling the next window while eight threads return the previous one.
void measure_remote_returns() {
    using Pool = tfl::DefaultMemoryPool;
    Pool pool;
    constexpr int consumers = 8;
    constexpr int batches_per_consumer = 8;
    const int rounds = bench_runs(512);
    std::array<std::array<Batch, consumers * batches_per_consumer>, 2> windows;
    std::barrier handoff(consumers + 1);
    std::vector<std::jthread> workers;
    g_counter = 0;
    for (int id = 0; id < consumers; ++id) {
        workers.emplace_back([&, id] {
            int valid = 0;
            handoff.arrive_and_wait();
            for (int round = 0; round < rounds; ++round) {
                handoff.arrive_and_wait();
                const auto& window = windows[round % 2];
                for (int b = 0; b < batches_per_consumer; ++b) {
                    valid += release<Pool>(window[id * batches_per_consumer + b]);
                }
            }
            g_counter.fetch_add(valid, std::memory_order_relaxed);
            handoff.arrive_and_wait();
        });
    }
    handoff.arrive_and_wait();
    const int pairs = rounds * consumers * batches_per_consumer * batch_size;
    {
        Timer timer("MemoryPool | 1 allocating thread, 8 returning threads | " +
                    std::to_string(pairs) + " alloc/free pairs");
        for (int round = 0; round < rounds; ++round) {
            for (Batch& batch : windows[round % 2]) fill(pool, batch);
            handoff.arrive_and_wait();
        }
        handoff.arrive_and_wait();
    }
    verify(pairs);
}

int run_benchmarks(int argc, char** argv) {
    const int args = parse_benchmark_args(argc, argv);
    if (args != 0) return args > 0 ? 0 : 2;
    measure(1, false);
    measure(8, false);
    measure(8, true);
    measure(16, false);  // Two allocating threads per bucket.
    measure<tfl::MemoryPool<tfl::DefaultMemoryPool::policy_type, 16>>(16, false);
    // Route all four request sizes to the same class to isolate bucket contention.
    using OneClass = tfl::PowerOfTwoSizeClass<1024, 1024>;
    measure<tfl::MemoryPool<OneClass, 1>>(16, false);
    measure<tfl::MemoryPool<OneClass, 16>>(16, false);
    measure_remote_returns();
    return g_failures == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    return tfl_tools::run_program(run_benchmarks, argc, argv);
}
