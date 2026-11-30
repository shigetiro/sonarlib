// SPDX-License-Identifier: GPL-3.0-or-later
// The crash handler (include/sonar/log.h, Crash reports): POSIX signal handlers on an alternate stack, or on
// Windows an unhandled-exception filter that writes a minidump. log_api.cpp installs it and owns what it reads.
#pragma once

#include "fs/path.hpp"
#include "log/log_file.hpp"

#include <sonar/log.h>

#include <atomic>
#include <cstdint>

namespace sonar {

// What a report says beyond the cause. The handler reads it without locks; the paths are written only while
// has_paths is false.
struct CrashInfo {
    static constexpr size_t name_size = 64;
    char app[name_size] = {};
    char port_version[name_size] = {};
    char package_version[name_size] = {};
    char log_path[fs::max_host_path] = {};
    char report_path[fs::max_host_path] = {};
    char dump_path[fs::max_host_path] = {};
    std::atomic<bool> has_paths{false};
    const LogTail* tail = nullptr;
    const LogFile* file = nullptr;
    sl_crash_fn hook = nullptr; // sl_init_desc.crash_fn
    void* hook_user = nullptr;
};

struct CrashCause {
    int signal = 0;              // POSIX
    uint32_t exception_code = 0; // Windows
    const void* address = nullptr;
    // The ucontext_t or EXCEPTION_POINTERS, for the stack. On Linux the stack's walk moves the context's pc and sp
    // while it runs and puts them back.
    void* platform = nullptr;
};

// Installs the handler for the whole process, plus an alternate signal stack for the calling thread. Returns false
// when the host refuses. Main thread.
bool crash_install(const CrashInfo* info);
// Puts back what crash_install replaced, where nothing has replaced the handler since. The thread that installed it.
void crash_uninstall();

// Gives the calling thread an alternate signal stack while the handler is installed, so a stack overflow on it is
// reported; nothing on Windows. host_thread.cpp calls these at the start and end of each thread it starts.
void crash_thread_begin();
void crash_thread_end();

// Writes a report on `cause` into `out`. Async-signal-safe on POSIX hosts apart from the stack on the first call,
// which crash_install makes beforehand. On Linux with glibc the stack opens and maps /proc/self/exe and reads
// /proc/self/maps, and closes them again. Exposed for tests.
void write_crash_report(NativeFile out, const CrashCause& cause, const CrashInfo& info);

} // namespace sonar
