/// @brief Cooperative yield, external operation handoff, token lifetime and stop.
#include "test_common.hpp"

#include <optional>

namespace {

template <typename T>
concept can_resume = requires(T& value) { value.resume(); };

static_assert(can_resume<tfl::CoroToken>);
static_assert(!can_resume<tfl::Coro>);

template <typename F>
concept can_suspend = requires(tfl::Coro& coro, F fn) { coro.suspend(fn); };

static_assert(can_suspend<bool (*)(tfl::CoroToken)>);
static_assert(!can_suspend<void (*)(tfl::CoroToken)>);
static_assert(!can_suspend<bool (*)()>);

using SuspendOp = decltype(std::declval<tfl::Coro&>().suspend([](tfl::CoroToken) { return false; }));
static_assert(std::movable<SuspendOp> && !std::is_copy_constructible_v<SuspendOp> && !std::is_copy_assignable_v<SuspendOp>);
static_assert(requires(tfl::CoroTask<>::promise_type& promise, SuspendOp& op) {
    { promise.await_transform(op) } -> std::same_as<tfl::CoroAwaiter<SuspendOp&>>;
    { promise.await_transform(std::move(op)) } -> std::same_as<tfl::CoroAwaiter<SuspendOp>>;
});

struct CopyOnlyRegistration {
    explicit CopyOnlyRegistration(int& count) : calls{count} {}
    CopyOnlyRegistration(const CopyOnlyRegistration&) = default;
    CopyOnlyRegistration(CopyOnlyRegistration&&) = delete;

    int& calls;
    bool operator()(tfl::CoroToken) noexcept {
        ++calls;
        return false;
    }
};

struct ImmediateOperation {
    bool ready;
    bool notify;
    std::optional<tfl::CoroToken>& saved;
    bool await_ready() const noexcept { return ready; }
    bool await_suspend(tfl::CoroToken token) {
        saved = token;
        if (!notify) return false;
        if (!token.resume() || token.resume()) throw std::runtime_error("invalid inline notification");
        return true;
    }
    int await_resume() const noexcept { return 42; }
};

struct ExternalOperation {
    std::promise<tfl::CoroToken>& registered;
    bool await_ready() const noexcept { return false; }
    bool await_suspend(tfl::CoroToken token) {
        registered.set_value(std::move(token));
        return true;
    }
    void await_resume() const noexcept {}
};

struct ThrowingOperation {
    int stage;
    bool await_ready() const {
        if (stage == 0) throw std::runtime_error("operation error");
        return false;
    }
    bool await_suspend(tfl::CoroToken) const {
        if (stage == 1) throw std::runtime_error("operation error");
        return false;
    }
    void await_resume() const { throw std::runtime_error("operation error"); }
};

} // namespace

TEST_CASE("Coro: yield lets queued work run on the only worker", "[coro][yield]") {
    bool ran = false;
    tfl::Executor executor(1);
    auto result = executor.async([&](tfl::Coro& coro) -> tfl::CoroTask<bool> {
        executor.silent_async([&] { ran = true; });
        co_await coro.yield();
        // Capture progress at the first resumption, without blocking the worker.
        co_return ran;
    });
    REQUIRE(result.get());
}

TEST_CASE("Coro: repeated yields allow an external submission to run on the only worker", "[coro][yield]") {
    bool ran = false;
    std::promise<void> entered, submitted;
    auto ready = submitted.get_future();
    tfl::Executor executor(1);
    auto result = executor.async([&](tfl::Coro& coro) -> tfl::CoroTask<bool> {
        entered.set_value();
        ready.wait();  // Only the submitting thread signals this barrier.
        auto turn = coro.yield();
        co_await turn;
        // The first shared batch can return this coroutine before the external work.
        co_await coro.yield();
        co_return ran;
    });
    entered.get_future().wait();
    executor.silent_async([&] { ran = true; });
    submitted.set_value();
    REQUIRE(result.get());
}

TEST_CASE("Coro: yield returns control to the cooperative wait predicate", "[coro][yield][cowait]") {
    tfl::Executor executor(1);
    auto result = executor.async([](tfl::Runtime& rt) {
        int started = 0;
        int completed = 0;
        for (int i = 0; i < 2; ++i) {
            rt.silent_async([&](tfl::Coro& coro) -> tfl::CoroTask<> {
                ++started;
                co_await coro.yield();
                ++completed;
            });
        }
        rt.cowait_until([&]() noexcept { return started != 0; });
        // A cache handoff would start the second coroutine before rechecking the predicate.
        const bool rechecked = started == 1 && completed == 0;
        rt.cowait();
        return rechecked && completed == 2;
    });
    REQUIRE(result.get());
}

TEST_CASE("Coro: repeated yields resume the active call frame", "[coro][yield][call]") {
    tfl::Executor executor(GENERATE(1, 4));
    auto result = executor.async([](tfl::Coro& coro) -> tfl::CoroTask<int> {
        const int value = co_await coro.call([](tfl::Coro& child) -> tfl::CoroTask<int> {
            int sum = 0;
            for (int i = 1; i <= 64; ++i) {
                co_await child.yield();
                sum += i;
            }
            co_return sum;
        });
        co_await coro.yield();
        co_return value;
    });
    REQUIRE(result.get() == 64 * 65 / 2);
}

TEST_CASE("Coro: suspend binds to the awaiting coroutine when passed to a fork", "[coro][suspend][fork]") {
    tfl::Executor executor(1);
    auto result = executor.async([](tfl::Coro& creator) -> tfl::CoroTask<bool> {
        bool resumed = false;
        auto op = creator.suspend([&](tfl::CoroToken token) {
            resumed = token.resume();
            return resumed;  // A rejected notification must not leave the child parked.
        });
        auto child = co_await creator.fork([&](tfl::Coro& waiter) -> tfl::CoroTask<bool> {
            co_await std::move(op);
            co_return &waiter != &creator && resumed;
        });
        co_await creator.join();
        co_return child.get();
    });
    REQUIRE(result.get());
}

TEST_CASE("Coro: a temporary suspend operation can own a copy-only registration", "[coro][suspend]") {
    tfl::Executor executor(1);
    auto result = executor.async([](tfl::Coro& coro) -> tfl::CoroTask<int> {
        int calls = 0;
        CopyOnlyRegistration fn{calls};
        co_await coro.suspend(fn);
        co_return calls;
    });
    REQUIRE(result.get() == 1);
}

TEST_CASE("Coro: suspend rolls back declined or throwing registrations before inline resume", "[coro][suspend]") {
    tfl::Executor executor(1);
    const bool fail = GENERATE(false, true);
    std::optional<tfl::CoroToken> rejected;
    auto result = executor.async([&](tfl::Coro& coro) -> tfl::CoroTask<int> {
        bool caught = false;
        try {
            co_await coro.suspend([&](tfl::CoroToken token) {
                rejected = token;
                if (fail) throw std::runtime_error("registration error");
                return false;
            });
        } catch (const std::runtime_error&) {
            caught = true;
        }
        if (caught != fail) co_return -1;

        int value = 0;
        auto complete = [&, owned = std::make_unique<int>(42)](tfl::CoroToken token) mutable {
            if (!token.resume() || token.resume()) throw std::runtime_error("invalid inline notification");
            value = *owned;
            return true;
        };
        auto registration = coro.suspend(std::move(complete));
        if (value != 0) co_return -1;
        co_await registration;
        co_return value;
    });
    REQUIRE(result.get() == 42);
    REQUIRE(rejected.has_value());
    REQUIRE_FALSE(rejected->resume());
}

TEST_CASE("CoroAwaiter: ready declined and inline-completed operations", "[coro][awaiter]") {
    STATIC_REQUIRE(tfl::CoroOperation<ImmediateOperation>);
    STATIC_REQUIRE_FALSE(tfl::CoroOperation<std::suspend_always>);
    tfl::Executor executor(1);
    const int mode = GENERATE(0, 1, 2);
    std::optional<tfl::CoroToken> saved;
    auto result = executor.async([&](tfl::Coro&) -> tfl::CoroTask<int> {
        ImmediateOperation operation{mode == 0, mode == 2, saved};
        co_return co_await operation;
    });
    REQUIRE(result.get() == 42);
    REQUIRE(saved.has_value() == (mode != 0));
    if (saved) {
        REQUIRE_FALSE(saved->resume());
        REQUIRE(saved->stop_requested());
    }
}

TEST_CASE("CoroAwaiter: each throwing phase unwinds and permits another await", "[coro][awaiter][exception]") {
    tfl::Executor executor(1);
    const int stage = GENERATE(0, 1, 2);
    std::optional<tfl::CoroToken> saved;
    auto result = executor.async([&](tfl::Coro&) -> tfl::CoroTask<int> {
        bool caught = false;
        try {
            co_await ThrowingOperation{stage};
        } catch (const std::runtime_error&) {
            caught = true;
        }
        const int value = co_await ImmediateOperation{false, true, saved};
        co_return caught ? value : 0;
    });
    REQUIRE(result.get() == 42);
}

TEST_CASE("CoroToken: an external wait releases the only worker and invalidates old tokens", "[coro][suspend][token]") {
    tfl::Executor executor(1);
    std::promise<tfl::CoroToken> first, second;
    auto first_token = first.get_future();
    auto second_token = second.get_future();
    auto parent = executor.async([&](tfl::Coro& coro) -> tfl::CoroTask<int> {
        // A child call can suspend externally, then return to the root frame.
        co_await coro.call([&](tfl::Coro& child) -> tfl::CoroTask<> {
            co_await child.suspend([&](tfl::CoroToken token) {
                first.set_value(std::move(token));
                return true;
            });
        });
        co_await ExternalOperation{second};
        co_return 42;
    });
    auto old = first_token.get();
    REQUIRE(executor.async([] { return 7; }).get() == 7);
    REQUIRE_FALSE(parent.done());
    REQUIRE(old.resume());
    auto current = second_token.get();
    REQUIRE_FALSE(old.resume());
    REQUIRE(old.stop_requested());
    REQUIRE_FALSE(current.stop_requested());
    REQUIRE(current.resume());
    REQUIRE(parent.get() == 42);
    REQUIRE_FALSE(current.resume());
    REQUIRE(current.stop_requested());
}

TEST_CASE("Coro: suspended join propagates scope errors", "[coro][fork][join][exception]") {
    tfl::Executor executor(1);
    const bool catch_locally = GENERATE(false, true);
    std::promise<tfl::CoroToken> registered;
    auto child_token = registered.get_future();
    std::promise<void> parent_yielded;
    auto suspended = parent_yielded.get_future();
    bool caught = false;
    bool continued = false;
    auto parent = executor.async([&](tfl::Coro& coro) -> tfl::CoroTask<int> {
        co_await coro.silent_fork([&](tfl::Coro&) -> tfl::CoroTask<> {
            co_await ExternalOperation{registered};
            throw std::runtime_error("suspended child error");
        });
        // With one Worker, this marker cannot run until the parent yields at join.
        executor.silent_async([&] { parent_yielded.set_value(); });
        try {
            co_await coro.join();
        } catch (const std::runtime_error& error) {
            if (!catch_locally || std::string_view(error.what()) != "suspended child error") throw;
            caught = true;
        }
        continued = true;
        co_await coro.join();
        auto child = co_await coro.fork([] { return 42; });
        co_await coro.join();
        co_return child.get();
    });

    auto token = child_token.get();
    suspended.get();
    REQUIRE_FALSE(parent.done());
    REQUIRE(token.resume());
    if (catch_locally) {
        REQUIRE(parent.get() == 42);
    } else {
        REQUIRE_THROWS_WITH(parent.get(), "suspended child error");
    }
    REQUIRE(caught == catch_locally);
    REQUIRE(continued == catch_locally);
    executor.wait_for_all();
    REQUIRE(executor.num_topologies() == 0);
}

TEST_CASE("CoroToken: stopping a suspended coroutine still requires completion notification", "[coro][suspend][token][stop]") {
    tfl::Executor executor(GENERATE(1, 4));
    std::promise<tfl::CoroToken> registered;
    auto ready = registered.get_future();
    auto parent = executor.async([&](tfl::Coro& coro) -> tfl::CoroTask<bool> {
        co_await coro.suspend([&](tfl::CoroToken token) {
            registered.set_value(std::move(token));
            return true;
        });
        co_return coro.stop_requested();
    });
    auto token = ready.get();
    REQUIRE(parent.request_stop());
    REQUIRE(token.stop_requested());
    REQUIRE_FALSE(parent.done());
    REQUIRE(token.resume());
    REQUIRE(parent.get());
    REQUIRE_FALSE(token.resume());
}
