export const snippets = [
`#include <taskflowlite/taskflowlite.hpp>
#include <cstdio>

int main() {
    tfl::Executor executor(4);
    tfl::Flow flow;

    auto A = flow.emplace([] { std::puts("A"); });
    auto B = flow.emplace([] { std::puts("B"); });
    auto C = flow.emplace([] { std::puts("C"); });
    auto D = flow.emplace([] { std::puts("D"); });

    A.precede(B, C);
    D.succeed(B, C);
    executor.async(flow).get();
}`,
`#include <taskflowlite/taskflowlite.hpp>
#include <iostream>

int main() {
    tfl::Executor executor(2);
    auto left = executor.async([] { return 20; });
    auto right = executor.async([] { return 22; });

    auto sum = executor.async(
        [left, right] { return left.get() + right.get(); },
        left, right
    );
    std::cout << sum.get() << '\\n';
}`,
`#include <taskflowlite/taskflowlite.hpp>
#include <iostream>

int main() {
    tfl::Executor executor(2);
    auto answer = executor.async(
        [](tfl::Coro& coro) -> tfl::CoroTask<int> {
            auto child = co_await coro.fork([] { return 22; });
            co_await coro.join();
            co_return 20 + child.get();
        }
    );
    std::cout << answer.get() << '\\n';
}`,
]
