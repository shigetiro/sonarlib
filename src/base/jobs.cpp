// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/base/jobs.hpp>
#include <sonar/base/config.h>

#include <sonar/alloc.h>
#include <sonar/log.h>

#include <cstdio>
#include <new>
#include <system_error>

#if defined(SL_PLATFORM_WINDOWS)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(SL_PLATFORM_LINUX) || defined(SL_PLATFORM_MACOS)
#include <pthread.h>
#endif
#if defined(SL_PLATFORM_LINUX)
#include <sched.h>
#endif

namespace sonar {
namespace {

// The system whose worker this thread is, so on_worker() and nested waits can tell.
thread_local const JobSystem* current_system = nullptr;

// A waiter spins this many times, checking for its group and for queued jobs, before it sleeps. Workers never
// spin: idle spinning workers take clock and power budget from the main and game threads.
constexpr unsigned waiter_spins = 256;

// Names the calling thread where the platform makes it cheap; a debugger or profiler shows the name.
void name_this_thread(unsigned index) {
    char name[16];
    std::snprintf(name, sizeof name, "sonar-job-%u", index);
#if defined(SL_PLATFORM_LINUX)
    pthread_setname_np(pthread_self(), name);
#elif defined(SL_PLATFORM_MACOS)
    pthread_setname_np(name);
#elif defined(SL_PLATFORM_WINDOWS)
    // SetThreadDescription exists from Windows 10 1607; look it up so older SDKs and systems still build and run.
    using SetDescription = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (!kernel)
        return;
    auto set =
        reinterpret_cast<SetDescription>(reinterpret_cast<void*>(GetProcAddress(kernel, "SetThreadDescription")));
    if (!set)
        return;
    wchar_t wide[sizeof name];
    size_t i = 0;
    for (; name[i] != '\0'; ++i)
        wide[i] = static_cast<wchar_t>(name[i]);
    wide[i] = L'\0';
    set(GetCurrentThread(), wide);
#else
    (void)name;
#endif
}

} // namespace

JobSystem::~JobSystem() { stop(); }

bool JobSystem::on_worker() const noexcept { return current_system == this; }

unsigned JobSystem::default_worker_count() noexcept {
    unsigned threads = std::thread::hardware_concurrency();
#if defined(SL_PLATFORM_LINUX) && defined(CPU_COUNT)
    // A container or taskset can give the process fewer CPUs than the machine has.
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof set, &set) == 0) {
        const int usable = CPU_COUNT(&set);
        if (usable > 0)
            threads = static_cast<unsigned>(usable);
    }
#endif
    return threads > 1 ? threads - 1 : 1;
}

bool JobSystem::start(unsigned workers, size_t queue_capacity) noexcept {
    SL_ASSERT(!on_worker());
    if (running())
        return false;
    if (workers == 0)
        workers = default_worker_count();
    if (queue_capacity == 0)
        queue_capacity = default_queue_capacity;

    Job* queue = static_cast<Job*>(sl_mem_alloc(sizeof(Job) * queue_capacity, alignof(Job)));
    std::thread* threads = static_cast<std::thread*>(sl_mem_alloc(sizeof(std::thread) * workers, alignof(std::thread)));
    if (!queue || !threads) {
        sl_mem_free(queue, sizeof(Job) * queue_capacity, alignof(Job));
        sl_mem_free(threads, sizeof(std::thread) * workers, alignof(std::thread));
        SL_ERROR("base.jobs", "cannot allocate %u workers and %zu queue slots", workers, queue_capacity);
        return false;
    }
    {
        std::lock_guard lock(mutex_);
        queue_ = queue;
        capacity_ = queue_capacity;
        head_ = 0;
        count_ = 0;
        idle_workers_ = 0;
        stopping_ = false;
    }
    threads_ = threads;

    unsigned started = 0;
    for (; started < workers; ++started) {
        try {
            new (&threads_[started]) std::thread([this, started] { worker_main(started); });
        } catch (const std::system_error& e) {
            SL_WARN("base.jobs", "started %u of %u workers: %s", started, workers, e.what());
            break;
        }
    }
    workers_.store(started, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    if (started == 0) {
        // Nothing would ever drain the queue, so undo everything.
        stop();
        return false;
    }
    return true;
}

void JobSystem::stop() noexcept {
    SL_ASSERT(!on_worker());
    if (!running())
        return;
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    work_cv_.notify_all();
    const unsigned workers = workers_.load(std::memory_order_acquire);
    for (unsigned i = 0; i < workers; ++i) {
        threads_[i].join();
        threads_[i].~thread();
    }

    // From here every submit runs inline. Jobs queued by threads that raced the workers' exit still run.
    {
        std::lock_guard lock(mutex_);
        running_.store(false, std::memory_order_release);
    }
    drain_inline();

    Job* queue;
    size_t capacity;
    {
        std::lock_guard lock(mutex_);
        queue = queue_;
        capacity = capacity_;
        queue_ = nullptr;
        capacity_ = 0;
        head_ = 0;
        count_ = 0;
    }
    // A waiter asleep on a group that drain_inline finished is woken by that job's completion.
    sl_mem_free(queue, sizeof(Job) * capacity, alignof(Job));
    sl_mem_free(threads_, sizeof(std::thread) * workers, alignof(std::thread));
    threads_ = nullptr;
    workers_.store(0, std::memory_order_release);
}

void JobSystem::submit(JobGroup& group, void (*fn)(void* user), void* user) noexcept {
    group.pending_.fetch_add(1, std::memory_order_relaxed);
    const Job job{fn, user, &group};
    bool queued = false;
    bool wake_worker = false;
    bool wake_waiters = false;
    {
        std::lock_guard lock(mutex_);
        if (running_.load(std::memory_order_relaxed) && count_ < capacity_) {
            size_t tail = head_ + count_;
            if (tail >= capacity_)
                tail -= capacity_;
            queue_[tail] = job;
            ++count_;
            queued = true;
            wake_worker = idle_workers_ != 0;
            wake_waiters = sleeping_waiters_.load(std::memory_order_relaxed) != 0;
        }
    }
    if (!queued) {
        // Full, or not running: the submitter does the work, which also throttles a producer that outruns the
        // workers.
        run(job);
        return;
    }
    if (wake_worker)
        work_cv_.notify_one();
    if (wake_waiters)
        wait_cv_.notify_all();
}

bool JobSystem::try_pop(Job& job) noexcept {
    std::lock_guard lock(mutex_);
    if (count_ == 0)
        return false;
    job = queue_[head_];
    if (++head_ == capacity_)
        head_ = 0;
    --count_;
    return true;
}

void JobSystem::run(const Job& job) noexcept {
    JobGroup* group = job.group;
    job.fn(job.user);
    // After this decrement the group may be gone (its waiter can return at once), so only the system is touched.
    // Both sides use sequentially consistent operations: either the waiter sees zero before it sleeps, or this
    // thread sees the waiter and wakes it.
    if (group->pending_.fetch_sub(1, std::memory_order_seq_cst) == 1 &&
        sleeping_waiters_.load(std::memory_order_seq_cst) != 0) {
        { std::lock_guard lock(mutex_); }
        wait_cv_.notify_all();
    }
}

void JobSystem::wait(JobGroup& group) noexcept {
    Job job;
    unsigned spins = 0;
    while (group.pending_.load(std::memory_order_acquire) != 0) {
        if (try_pop(job)) {
            run(job);
            spins = 0;
            continue;
        }
        if (spins < waiter_spins) {
            ++spins;
            std::this_thread::yield();
            continue;
        }
        std::unique_lock lock(mutex_);
        sleeping_waiters_.fetch_add(1, std::memory_order_seq_cst);
        wait_cv_.wait(lock, [&] { return group.pending_.load(std::memory_order_seq_cst) == 0 || count_ != 0; });
        sleeping_waiters_.fetch_sub(1, std::memory_order_relaxed);
        spins = 0;
    }
}

void JobSystem::worker_main(unsigned index) noexcept {
    current_system = this;
    name_this_thread(index);
    Job job;
    for (;;) {
        {
            std::unique_lock lock(mutex_);
            if (count_ == 0 && !stopping_) {
                ++idle_workers_;
                work_cv_.wait(lock, [&] { return count_ != 0 || stopping_; });
                --idle_workers_;
            }
            if (count_ == 0)
                break; // stopping, and nothing left to drain
            job = queue_[head_];
            if (++head_ == capacity_)
                head_ = 0;
            --count_;
        }
        run(job);
    }
    current_system = nullptr;
}

void JobSystem::drain_inline() noexcept {
    Job job;
    while (try_pop(job))
        run(job);
}

} // namespace sonar
