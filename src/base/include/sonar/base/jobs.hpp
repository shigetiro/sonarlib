// SPDX-License-Identifier: GPL-3.0-or-later
// The job system: worker threads for asset loading, texture transcoding, pipeline compilation and frame
// preparation. C++ only.
//
// A job is a borrowed callable and the group it counts against. Submitting copies two pointers into a queue
// allocated at start, so steady-state submission never allocates. Queued jobs start in submission order on
// whichever thread takes them; nothing orders when they finish. A job must not throw. When the queue is full,
// submit runs the job on the submitting thread before it returns.
//
// Waiting on a group helps: the waiting thread runs queued jobs until its group is done, and sleeps only when
// the queue is empty and the group's last jobs are running elsewhere. A job may therefore submit work and wait
// for it. This cannot deadlock as long as jobs wait only on groups they or their ancestors submitted to
// (fork-join); a job that waits on a group filled by an unrelated, later job can.
#pragma once

#include <sonar/base/config.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <type_traits>

namespace sonar {

// Counts a set of jobs still to finish. Lives on the waiter's stack; must outlive every job submitted to it,
// which wait() guarantees.
class JobGroup {
  public:
    JobGroup() noexcept = default;
    JobGroup(const JobGroup&) = delete;
    JobGroup& operator=(const JobGroup&) = delete;

    // True once every job submitted so far has finished. Any thread.
    bool done() const noexcept { return pending_.load(std::memory_order_acquire) == 0; }

  private:
    friend class JobSystem;
    std::atomic<uint32_t> pending_{0};
};

class JobSystem {
  public:
    static constexpr size_t default_queue_capacity = 1024;

    // Does nothing: no threads and no memory until start().
    JobSystem() noexcept = default;
    // Stops if running.
    ~JobSystem();
    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    // Starts `workers` threads (0: default_worker_count()) and a queue of `queue_capacity` jobs (0: the
    // default). Returns false if already running or nothing could be allocated; may start fewer workers than
    // asked if the host refuses threads. Allocates. Any thread except a worker, not concurrently with stop().
    bool start(unsigned workers = 0, size_t queue_capacity = 0) noexcept;

    // Drains, then joins: every job already queued, and every job those jobs submit, runs before stop returns.
    // Submissions that arrive after the workers have exited run inline on the submitting thread. Frees what
    // start allocated. Any thread except a worker, not concurrently with start().
    void stop() noexcept;

    // Any thread.
    bool running() const noexcept { return running_.load(std::memory_order_acquire); }
    unsigned worker_count() const noexcept { return workers_.load(std::memory_order_acquire); }
    // True on one of this system's worker threads. Any thread.
    bool on_worker() const noexcept;

    // Usable hardware threads (the process affinity mask on Linux) minus one for the caller, at least one.
    // Any thread.
    static unsigned default_worker_count() noexcept;

    // Queues fn(user) in `group`. Runs it inline before returning when the queue is full or the system is not
    // running. Any thread, including from inside a job.
    void submit(JobGroup& group, void (*fn)(void* user), void* user) noexcept;

    // Queues a call of `fn`, which is borrowed, not copied: it must outlive the job, which waiting on `group`
    // before it goes out of scope guarantees. Temporaries are rejected for that reason. Any thread.
    template <class F>
    void submit(JobGroup& group, F& fn) noexcept {
        submit(group, &invoke<F>, const_cast<void*>(static_cast<const void*>(std::addressof(fn))));
    }
    template <class F>
    void submit(JobGroup& group, F&& fn) = delete;

    // Returns once every job in `group` has finished, running queued jobs (from any group) meanwhile. Any
    // thread, including from inside a job.
    void wait(JobGroup& group) noexcept;

    // Calls fn(begin, end) over [0, count) in chunks of at least `grain` items, on the workers and the calling
    // thread, and returns when all have run. Chunks run concurrently, so fn must only write to its own items.
    // Runs fn(0, count) inline when the range is one chunk or the system is not running. Any thread, including
    // from inside a job.
    template <class F>
    void parallel_for(size_t count, size_t grain, F&& fn) noexcept;

  private:
    struct Job {
        void (*fn)(void*);
        void* user;
        JobGroup* group;
    };

    template <class F>
    static void invoke(void* fn) {
        (*static_cast<F*>(fn))();
    }

    void worker_main(unsigned index) noexcept;
    bool try_pop(Job& job) noexcept;
    void run(const Job& job) noexcept;
    void drain_inline() noexcept;

    // Queue, idle workers and sleeping waiters, all behind one lock. Jobs are coarse (a texture, a pipeline, a
    // slice of a parallel_for), so the lock is not the bottleneck.
    std::mutex mutex_;
    std::condition_variable work_cv_;
    std::condition_variable wait_cv_;
    Job* queue_ = nullptr;
    size_t capacity_ = 0;
    size_t head_ = 0;
    size_t count_ = 0;
    unsigned idle_workers_ = 0;
    bool stopping_ = false;
    std::atomic<unsigned> sleeping_waiters_{0};

    std::thread* threads_ = nullptr;
    std::atomic<unsigned> workers_{0};
    std::atomic<bool> running_{false};
};

template <class F>
void JobSystem::parallel_for(size_t count, size_t grain, F&& fn) noexcept {
    if (count == 0)
        return;
    // Four chunks per lane balances uneven items without making chunks too small to be worth a job.
    const size_t lanes = size_t{worker_count()} + 1;
    size_t chunk = (count + lanes * 4 - 1) / (lanes * 4);
    if (chunk < grain)
        chunk = grain;
    if (chunk == 0)
        chunk = 1;
    const size_t chunks = count / chunk + (count % chunk != 0 ? size_t{1} : size_t{0});
    if (chunks <= 1 || !running()) {
        fn(size_t{0}, count);
        return;
    }
    std::atomic<size_t> next{0};
    auto runner = [&] {
        for (;;) {
            const size_t begin = next.fetch_add(chunk, std::memory_order_relaxed);
            if (begin >= count)
                return;
            fn(begin, count - begin < chunk ? count : begin + chunk);
        }
    };
    JobGroup group;
    const size_t helpers = chunks - 1 < lanes - 1 ? chunks - 1 : lanes - 1;
    for (size_t i = 0; i < helpers; ++i)
        submit(group, runner);
    runner();
    wait(group);
}

} // namespace sonar
