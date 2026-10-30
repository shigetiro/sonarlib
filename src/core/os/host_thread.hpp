// Host threads with a stack size of sonarlib's choosing, for game threads (decisions.md D33) and os's service
// thread. std::thread cannot size its stack, and game threads need it sized (platform.md, Game thread backends).
#pragma once

#include <cstddef>
#include <cstdint>

namespace sonar::os {

struct HostThread {
    void (*fn)(void* arg) = nullptr;
    void* arg = nullptr;
    uintptr_t native = 0; // pthread_t or HANDLE
    bool joinable = false;
};

// Starts fn(arg) on a new host thread with at least `stack_size` bytes of stack (0: the host default). `thread`
// must stay at the same address until the thread has started. Returns false when the host refuses. Any thread.
bool host_thread_start(HostThread& thread, void (*fn)(void* arg), void* arg, size_t stack_size);

// Waits for a joinable thread to finish. Any other thread.
void host_thread_join(HostThread& thread);

// Lets a joinable thread finish on its own. Any thread, including the thread itself.
void host_thread_detach(HostThread& thread);

// Names the calling thread for debuggers, truncated as the host requires.
void host_thread_set_name(const char* name);

// Blocks the calling thread for good without unwinding its stack. A game thread whose code must never run again
// (exit, cancel, stop) ends here, as the console abandoned such a thread's stack.
[[noreturn]] void host_thread_park_forever();

// 1 MiB, or 4 MiB under a sanitizer, which needs several times the stack.
size_t host_thread_default_stack();

} // namespace sonar::os
