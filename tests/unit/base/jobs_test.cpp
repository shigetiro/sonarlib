// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/alloc.h>
#include <sonar/base/config.h>
#include <sonar/dev/alloc.h>
#include <sonar/base/jobs.hpp>

#include "sl_test.hpp"

#include <atomic>
#include <cstdlib>
#include <new>
#include <thread>
#include <vector>

// The harness's CHECK is not thread-safe, so jobs record into atomics and the test thread checks those.
//
// Every unaligned operator new and delete is replaced so the steady-state case can prove the job system makes
// no heap allocation at all, not only none through sl_mem_alloc. Aligned forms stay the runtime's, paired with
// the runtime's own deletes. Sanitizer runtimes define these operators themselves (Clang links them
// statically), so sanitized builds check sl_mem_alloc only.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SL_TEST_COUNT_NEW 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define SL_TEST_COUNT_NEW 0
#endif
#endif
#ifndef SL_TEST_COUNT_NEW
#define SL_TEST_COUNT_NEW 1
#endif

namespace {

std::atomic<bool> counting_new{false};
std::atomic<uint64_t> new_calls{0};

} // namespace

#if SL_TEST_COUNT_NEW
static void* counted_new(size_t size) {
    if (counting_new.load(std::memory_order_relaxed))
        new_calls.fetch_add(1, std::memory_order_relaxed);
    return std::malloc(size ? size : 1);
}

// GCC pairs the inlined replacement new with free() and reports a mismatch that the replacement makes correct.
#if defined(SL_COMPILER_GCC)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif
void* operator new(size_t size) {
    if (void* p = counted_new(size))
        return p;
    throw std::bad_alloc();
}
void* operator new[](size_t size) {
    if (void* p = counted_new(size))
        return p;
    throw std::bad_alloc();
}
void* operator new(size_t size, const std::nothrow_t&) noexcept { return counted_new(size); }
void* operator new[](size_t size, const std::nothrow_t&) noexcept { return counted_new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { std::free(p); }
#if defined(SL_COMPILER_GCC)
#pragma GCC diagnostic pop
#endif
#endif

namespace {

void add_one(void* user) { static_cast<std::atomic<int>*>(user)->fetch_add(1, std::memory_order_relaxed); }

// Fork-join recursion: each job splits its range into two child jobs and waits on them, so every level waits
// from inside a job.
struct TreeSum {
    sonar::JobSystem* jobs;
    uint64_t begin;
    uint64_t end;
    uint64_t result = 0;

    void operator()() {
        if (end - begin <= 16) {
            for (uint64_t i = begin; i < end; ++i)
                result += i;
            return;
        }
        const uint64_t middle = begin + (end - begin) / 2;
        TreeSum left{jobs, begin, middle};
        TreeSum right{jobs, middle, end};
        sonar::JobGroup group;
        jobs->submit(group, left);
        jobs->submit(group, right);
        jobs->wait(group);
        result = left.result + right.result;
    }
};

uint64_t sum_below(uint64_t n) { return n * (n - 1) / 2; }

} // namespace

TEST_CASE("start, stop and restart") {
    sonar::JobSystem jobs;
    CHECK(!jobs.running());
    CHECK_EQ(jobs.worker_count(), 0u);
    CHECK(sonar::JobSystem::default_worker_count() >= 1u);

    REQUIRE(jobs.start(3));
    CHECK(jobs.running());
    CHECK_EQ(jobs.worker_count(), 3u);
    CHECK(!jobs.start(2));
    CHECK(!jobs.on_worker());
    // Spinning instead of waiting leaves the job to a worker.
    std::atomic<int> on_worker{-1};
    auto probe = [&] { on_worker.store(jobs.on_worker() ? 1 : 0); };
    sonar::JobGroup probed;
    jobs.submit(probed, probe);
    while (!probed.done())
        std::this_thread::yield();
    CHECK_EQ(on_worker.load(), 1);
    jobs.stop();
    CHECK(!jobs.running());
    CHECK_EQ(jobs.worker_count(), 0u);
    jobs.stop();

    for (int round = 0; round < 5; ++round) {
        REQUIRE(jobs.start(0, 8));
        CHECK_EQ(jobs.worker_count(), sonar::JobSystem::default_worker_count());
        std::atomic<int> ran{0};
        sonar::JobGroup group;
        for (int i = 0; i < 100; ++i)
            jobs.submit(group, add_one, &ran);
        jobs.wait(group);
        CHECK_EQ(ran.load(), 100);
        jobs.stop();
    }
    // The destructor stops a running system.
    REQUIRE(jobs.start(2));
}

TEST_CASE("a stopped system runs jobs inline") {
    sonar::JobSystem jobs;
    std::atomic<int> ran{0};
    sonar::JobGroup group;
    jobs.submit(group, add_one, &ran);
    CHECK_EQ(ran.load(), 1);
    CHECK(group.done());
    jobs.wait(group);

    int calls = 0;
    jobs.parallel_for(1000, 1, [&](size_t begin, size_t end) {
        ++calls;
        CHECK_EQ(begin, size_t{0});
        CHECK_EQ(end, size_t{1000});
    });
    CHECK_EQ(calls, 1);
}

TEST_CASE("stop drains queued jobs and the jobs they submit") {
    sonar::JobSystem jobs;
    REQUIRE(jobs.start(2, 4096));
    std::atomic<int> ran{0};
    struct Spawner {
        sonar::JobSystem* jobs;
        std::atomic<int>* ran;
        sonar::JobGroup* children;
        void operator()() {
            for (int i = 0; i < 10; ++i)
                jobs->submit(*children, add_one, ran);
        }
    };
    sonar::JobGroup group;
    sonar::JobGroup children;
    Spawner spawner{&jobs, &ran, &children};
    for (int i = 0; i < 50; ++i)
        jobs.submit(group, spawner);
    for (int i = 0; i < 500; ++i)
        jobs.submit(group, add_one, &ran);
    jobs.stop();
    CHECK_EQ(ran.load(), 1000);
    CHECK(group.done());
    CHECK(children.done());
}

TEST_CASE("parallel_for covers large ranges exactly once") {
    sonar::JobSystem jobs;
    REQUIRE(jobs.start(4));

    const size_t count = 10'000'000;
    std::atomic<uint64_t> sum{0};
    std::atomic<int> chunks{0};
    jobs.parallel_for(count, 1024, [&](size_t begin, size_t end) {
        uint64_t local = 0;
        for (size_t i = begin; i < end; ++i)
            local += i;
        sum.fetch_add(local, std::memory_order_relaxed);
        chunks.fetch_add(1, std::memory_order_relaxed);
    });
    CHECK_EQ(sum.load(), sum_below(count));
    CHECK(chunks.load() > 1);

    // Each item exactly once, for odd sizes and grains, including a grain larger than the range.
    for (size_t n : {size_t{1}, size_t{2}, size_t{7}, size_t{1000}, size_t{65537}, size_t{1'000'003}}) {
        for (size_t grain : {size_t{0}, size_t{1}, size_t{3}, size_t{4096}, size_t{2'000'000}}) {
            std::vector<uint8_t> seen(n, 0);
            std::atomic<bool> bad_range{false};
            jobs.parallel_for(n, grain, [&](size_t begin, size_t end) {
                if (begin >= end || end > n || (grain > 1 && end - begin < grain && end != n))
                    bad_range.store(true);
                for (size_t i = begin; i < end && i < n; ++i)
                    ++seen[i];
            });
            CHECK(!bad_range.load());
            size_t once = 0;
            for (uint8_t s : seen)
                if (s == 1)
                    ++once;
            CHECK_EQ(once, n);
        }
    }

    int calls = 0;
    jobs.parallel_for(0, 1, [&](size_t, size_t) { ++calls; });
    CHECK_EQ(calls, 0);
}

TEST_CASE("waits from inside jobs make progress") {
    // One worker is the hardest case: the worker and the test thread must both help.
    for (unsigned workers : {1u, 2u, 7u}) {
        for (size_t capacity : {size_t{2}, size_t{1024}}) {
            sonar::JobSystem jobs;
            REQUIRE(jobs.start(workers, capacity));

            TreeSum tree{&jobs, 0, 1 << 16};
            tree();
            CHECK_EQ(tree.result, sum_below(1 << 16));

            // parallel_for nested in parallel_for.
            std::atomic<uint64_t> sum{0};
            jobs.parallel_for(64, 1, [&](size_t outer_begin, size_t outer_end) {
                for (size_t outer = outer_begin; outer < outer_end; ++outer) {
                    jobs.parallel_for(1000, 10, [&](size_t begin, size_t end) {
                        uint64_t local = 0;
                        for (size_t i = begin; i < end; ++i)
                            local += outer * 1000 + i;
                        sum.fetch_add(local, std::memory_order_relaxed);
                    });
                }
            });
            CHECK_EQ(sum.load(), sum_below(64 * 1000));
        }
    }
}

TEST_CASE("a full queue runs jobs on the submitting thread") {
    sonar::JobSystem jobs;
    const size_t capacity = 4;
    REQUIRE(jobs.start(1, capacity));

    // Hold the only worker inside a job so the queue fills.
    std::atomic<bool> held{false};
    std::atomic<bool> release{false};
    auto blocker = [&] {
        held.store(true);
        while (!release.load())
            std::this_thread::yield();
    };
    sonar::JobGroup group;
    jobs.submit(group, blocker);
    while (!held.load())
        std::this_thread::yield();

    const std::thread::id self = std::this_thread::get_id();
    std::atomic<int> queued_ran{0};
    std::atomic<int> inline_ran{0};
    std::atomic<int> elsewhere{0};
    auto queued = [&] { queued_ran.fetch_add(1); };
    auto overflow = [&] {
        if (std::this_thread::get_id() != self)
            elsewhere.fetch_add(1);
        inline_ran.fetch_add(1);
    };
    for (size_t i = 0; i < capacity; ++i)
        jobs.submit(group, queued);
    for (int i = 0; i < 10; ++i) {
        jobs.submit(group, overflow);
        // Inline means finished before submit returns.
        CHECK_EQ(inline_ran.load(), i + 1);
    }
    CHECK_EQ(elsewhere.load(), 0);
    CHECK_EQ(queued_ran.load(), 0);
    CHECK(!group.done());

    release.store(true);
    jobs.wait(group);
    CHECK_EQ(queued_ran.load(), static_cast<int>(capacity));
    CHECK(group.done());
}

TEST_CASE("many threads submit and wait at once") {
    sonar::JobSystem jobs;
    REQUIRE(jobs.start(3, 64));
    std::atomic<int> total{0};
    std::vector<std::thread> producers;
    for (int t = 0; t < 4; ++t) {
        producers.emplace_back([&] {
            for (int round = 0; round < 200; ++round) {
                std::atomic<int> ran{0};
                sonar::JobGroup group;
                for (int i = 0; i < 20; ++i)
                    jobs.submit(group, add_one, &ran);
                jobs.wait(group);
                if (ran.load() == 20)
                    total.fetch_add(1);
            }
        });
    }
    for (std::thread& t : producers)
        t.join();
    CHECK_EQ(total.load(), 4 * 200);
}

TEST_CASE("steady-state submission does not allocate") {
    sonar::JobSystem jobs;
    REQUIRE(jobs.start(3, 256));

    auto work = [&] {
        std::atomic<int> ran{0};
        for (int round = 0; round < 200; ++round) {
            sonar::JobGroup group;
            for (int i = 0; i < 100; ++i)
                jobs.submit(group, add_one, &ran);
            jobs.wait(group);
        }
        std::atomic<uint64_t> sum{0};
        jobs.parallel_for(100'000, 64, [&](size_t begin, size_t end) {
            uint64_t local = 0;
            for (size_t i = begin; i < end; ++i)
                local += i;
            sum.fetch_add(local, std::memory_order_relaxed);
        });
        TreeSum tree{&jobs, 0, 1 << 12};
        tree();
        return ran.load() == 200 * 100 && sum.load() == sum_below(100'000) && tree.result == sum_below(1 << 12);
    };
    // Warm up: the workers' first run may touch lazily created runtime state.
    CHECK(work());

    const sl_alloc_stats before = sl_mem_stats();
    sl_mem_thread_reset();
    new_calls.store(0);
    counting_new.store(true);
    const bool correct = work();
    counting_new.store(false);
    const sl_alloc_stats after = sl_mem_stats();

    CHECK(correct);
    CHECK_EQ(after.allocations - before.allocations, uint64_t{0});
    CHECK_EQ(sl_mem_thread_allocations(), uint64_t{0});
#if SL_TEST_COUNT_NEW
    CHECK_EQ(new_calls.load(), uint64_t{0});
    // The counter itself works: an explicit operator new call cannot be elided.
    counting_new.store(true);
    ::operator delete(::operator new(16));
    counting_new.store(false);
    CHECK_EQ(new_calls.load(), uint64_t{1});
#endif
}
