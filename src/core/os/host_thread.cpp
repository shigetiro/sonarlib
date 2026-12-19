// SPDX-License-Identifier: GPL-3.0-or-later
#include "os/host_thread.hpp"

#include "log/crash.hpp"

#include <sonar/base/config.h>

#include <chrono>
#include <cstring>
#include <thread>

#if defined(SL_PLATFORM_WINDOWS)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <limits.h>
#include <pthread.h>
#include <unistd.h>
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SL_OS_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define SL_OS_SANITIZED 1
#endif
#endif
#ifndef SL_OS_SANITIZED
#define SL_OS_SANITIZED 0
#endif

namespace sonar::os {

namespace {

#if defined(SL_PLATFORM_WINDOWS)
DWORD WINAPI host_entry(LPVOID param) {
    auto* thread = static_cast<HostThread*>(param);
    crash_thread_begin();
    thread->fn(thread->arg);
    crash_thread_end();
    return 0;
}
#else
pthread_t native_handle(const HostThread& thread) {
    pthread_t handle;
    std::memcpy(&handle, &thread.native, sizeof handle);
    return handle;
}

void* host_entry(void* param) {
    auto* thread = static_cast<HostThread*>(param);
    crash_thread_begin();
    thread->fn(thread->arg);
    crash_thread_end();
    return nullptr;
}
#endif

} // namespace

size_t host_thread_default_stack() {
#if defined(SL_PLATFORM_DREAMCAST)
    return size_t{32} << 10;
#else
    return SL_OS_SANITIZED ? size_t{4} << 20 : size_t{1} << 20;
#endif
}

bool host_thread_start(HostThread& thread, void (*fn)(void* arg), void* arg, size_t stack_size) {
    thread.fn = fn;
    thread.arg = arg;
#if defined(SL_PLATFORM_WINDOWS)
    // The size is a reservation, committed as the stack grows.
    HANDLE handle = CreateThread(nullptr, stack_size, host_entry, &thread, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!handle)
        return false;
    thread.native = reinterpret_cast<uintptr_t>(handle);
#else
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0)
        return false;
    if (stack_size) {
#if defined(_SC_PAGESIZE)
        const long page = sysconf(_SC_PAGESIZE);
        const size_t page_size = page > 0 ? static_cast<size_t>(page) : 4096;
#else
        const size_t page_size = 4096;
#endif
        size_t size = (stack_size + page_size - 1) / page_size * page_size;
#if defined(PTHREAD_STACK_MIN)
        if (size < static_cast<size_t>(PTHREAD_STACK_MIN))
            size = static_cast<size_t>(PTHREAD_STACK_MIN);
#endif
        (void)pthread_attr_setstacksize(&attr, size);
    }
    pthread_t handle;
    const int error = pthread_create(&handle, &attr, host_entry, &thread);
    pthread_attr_destroy(&attr);
    if (error != 0)
        return false;
    static_assert(sizeof handle <= sizeof thread.native, "pthread_t must fit in HostThread::native");
    std::memcpy(&thread.native, &handle, sizeof handle);
#endif
    thread.joinable = true;
    return true;
}

void host_thread_join(HostThread& thread) {
    if (!thread.joinable)
        return;
#if defined(SL_PLATFORM_WINDOWS)
    HANDLE handle = reinterpret_cast<HANDLE>(thread.native);
    WaitForSingleObject(handle, INFINITE);
    CloseHandle(handle);
#else
    pthread_join(native_handle(thread), nullptr);
#endif
    thread.joinable = false;
}

void host_thread_detach(HostThread& thread) {
    if (!thread.joinable)
        return;
#if defined(SL_PLATFORM_WINDOWS)
    CloseHandle(reinterpret_cast<HANDLE>(thread.native));
#else
    pthread_detach(native_handle(thread));
#endif
    thread.joinable = false;
}

void host_thread_set_name(const char* name) {
    if (!name || !*name)
        return;
#if defined(SL_PLATFORM_LINUX)
    char short_name[16];
    std::strncpy(short_name, name, sizeof short_name - 1);
    short_name[sizeof short_name - 1] = 0;
    pthread_setname_np(pthread_self(), short_name);
#elif defined(SL_PLATFORM_MACOS)
    pthread_setname_np(name);
#elif defined(SL_PLATFORM_WINDOWS)
    using SetDescription = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (!kernel)
        return;
    auto set =
        reinterpret_cast<SetDescription>(reinterpret_cast<void*>(GetProcAddress(kernel, "SetThreadDescription")));
    if (!set)
        return;
    wchar_t wide[64];
    size_t i = 0;
    for (; name[i] && i + 1 < sizeof wide / sizeof wide[0]; ++i)
        wide[i] = static_cast<wchar_t>(static_cast<unsigned char>(name[i]));
    wide[i] = 0;
    set(GetCurrentThread(), wide);
#endif
}

uintptr_t host_thread_stack_low() {
#if defined(SL_PLATFORM_WINDOWS)
    ULONG_PTR low = 0;
    ULONG_PTR high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    return static_cast<uintptr_t>(low);
#elif defined(SL_PLATFORM_MACOS)
    // The address macOS gives is the stack's top.
    const pthread_t self = pthread_self();
    return reinterpret_cast<uintptr_t>(pthread_get_stackaddr_np(self)) - pthread_get_stacksize_np(self);
#elif defined(SL_PLATFORM_LINUX)
    pthread_attr_t attr;
    if (pthread_getattr_np(pthread_self(), &attr) != 0)
        return 0;
    void* low = nullptr;
    size_t size = 0;
    const int error = pthread_attr_getstack(&attr, &low, &size);
    pthread_attr_destroy(&attr);
    return error == 0 ? reinterpret_cast<uintptr_t>(low) : 0;
#else
    return 0;
#endif
}

void host_thread_park_forever() {
    for (;;)
        std::this_thread::sleep_for(std::chrono::hours(24));
}

} // namespace sonar::os
