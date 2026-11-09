// Host threads with a stack size of sonarlib's choosing, for game threads (decisions.md D33) and os's service
// thread. std::thread cannot size its stack, and game threads need it sized (platform.md, Game thread backends).
#pragma once

#include <sonar/base/config.h>

#include <cstddef>
#include <cstdint>

#if defined(SL_COMPILER_MSVC)
#include <intrin.h>
#endif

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

// The lowest address of the calling thread's stack, as the host gives it, or 0 where it gives none. It may take a
// system call, so callers read it outside os's lock.
uintptr_t host_thread_stack_low();

// The calling function's canonical frame address: the stack pointer its caller had at the call, above the
// function's whole frame, so every frame the caller makes after it returns lies below it too. Clang on AArch64
// gives the frame record's address instead, 16 bytes lower. A macro, as it reads the frame it expands in.
#if defined(SL_COMPILER_MSVC)
#define SL_OS_FRAME_TOP() (reinterpret_cast<uintptr_t>(_AddressOfReturnAddress()) + sizeof(void*))
#else
#define SL_OS_FRAME_TOP() reinterpret_cast<uintptr_t>(__builtin_dwarf_cfa())
#endif

} // namespace sonar::os
