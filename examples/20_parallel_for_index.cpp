/// @file 20_parallel_for_index.cpp
/// @brief 并行 for 循环：将线性索引范围分片，批量创建任务并行执行。
///
/// 构建: g++ -std=c++20 -O2 -pthread 20_parallel_for_index.cpp -o 20_parallel_for_index -latomic

#include "../tools/run_program.hpp"
#include "../taskflowlite/taskflowlite.hpp"
#include <algorithm>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#include <atomic>
#include <cstdint>
#include <syncstream>

static int run_example() {
    std::osyncstream(std::cout) << "=== Example 20: Parallel For-Index ===\n\n";

    constexpr std::size_t N = 10'000'000;

    tfl::Executor executor((std::max)(1u, std::thread::hardware_concurrency()));

    // ================================================================
    //  场景 1：计算每个元素的平方，验证正确性
    // ================================================================
    {
        tfl::Flow flow;
        flow.name("Compute_Squares");

        std::vector<std::int64_t> results(N, 0);
        std::atomic<std::size_t> verified{0};

        const std::size_t num_chunks = executor.num_workers() * 4;
        // 每个 chunk 的 lambda 在整个 chunk 内迭代，减少了任务提交开销
        for (std::size_t c = 0; c < num_chunks; ++c) {
            const std::size_t start = c * (N / num_chunks);
            const std::size_t end   = (c == num_chunks - 1) ? N : start + N / num_chunks;

            flow.emplace([&results, &verified, start, end] {
                for (std::size_t i = start; i < end; ++i) {
                    const auto value = static_cast<std::int64_t>(i);
                    results[i] = value * value;
                }
                verified.fetch_add(end - start, std::memory_order_relaxed);
            }).name("Chunk_" + std::to_string(c));
        }

        executor.async(flow).get();

        // 快速抽查验证
        bool ok = (results[0] == 0) && (results[1] == 1) &&
                  (results[100] == 10000LL) &&
                  (results[N-1] == static_cast<std::int64_t>(N-1) * static_cast<std::int64_t>(N-1));
        std::osyncstream(std::cout) << "Square computation: " << (ok ? "✓ Correct" : "✗ ERROR")
                  << " (verified " << verified.load() << " elements)\n";
        if (!ok || verified.load() != N) return 1;
    }

    // ================================================================
    //  场景 2：并行筛法标记素数（演示共享数组写入无竞争）
    // ================================================================
    {
        std::vector<std::atomic<bool>> is_prime(N);
        // 初始化：全部标记为 true（单线程足够快）
        for (auto& flag : is_prime) flag.store(true, std::memory_order_relaxed);
        is_prime[0].store(false, std::memory_order_relaxed);
        is_prime[1].store(false, std::memory_order_relaxed);

        const std::size_t num_chunks = executor.num_workers() * 2;

        // 外层串行遍历小素数，内层并行标记倍数
        for (std::size_t p = 2; p <= (N - 1) / p; ++p) {
            if (!is_prime[p].load(std::memory_order_relaxed)) continue;

            tfl::Flow inner_flow;
            inner_flow.name("Mark_Multiples_of_" + std::to_string(p));

            // 按倍数的序号划分，每个区块都从 p 的倍数开始。
            const std::size_t multiples = (N - 1 - p * p) / p + 1;
            const std::size_t batch = (std::max)(multiples / num_chunks, std::size_t{1000});
            for (std::size_t first = 0; first < multiples; first += batch) {
                const std::size_t last = (std::min)(first + batch, multiples);
                inner_flow.emplace([&is_prime, p, first, last] {
                    for (std::size_t i = first; i < last; ++i) {
                        is_prime[p * p + i * p].store(false, std::memory_order_relaxed);
                    }
                });
            }

            executor.async(std::move(inner_flow)).get();
        }

        // 统计素数个数
        std::atomic<std::size_t> prime_count{0};
        tfl::Flow count_flow;
        const std::size_t count_chunks = num_chunks * 2;
        for (std::size_t c = 0; c < count_chunks; ++c) {
            const std::size_t start = c * (N / count_chunks);
            const std::size_t end   = (c == count_chunks - 1) ? N : start + N / count_chunks;

            count_flow.emplace([&is_prime, &prime_count, start, end] {
                std::size_t local = 0;
                for (std::size_t i = start; i < end; ++i) {
                    if (is_prime[i].load(std::memory_order_relaxed)) ++local;
                }
                prime_count.fetch_add(local, std::memory_order_relaxed);
            });
        }
        executor.async(std::move(count_flow)).get();

        std::osyncstream(std::cout) << "Primes under " << N << ": " << prime_count.load() << "\n";
        if (prime_count.load() != 664579) return 1;
    }

    executor.wait_for_all();
    std::osyncstream(std::cout) << "Done.\n";
    return 0;
}

int main() {
    return tfl_tools::run_program(run_example);
}
