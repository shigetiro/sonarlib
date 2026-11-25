// SPDX-License-Identifier: GPL-3.0-or-later
#include "log/crash.hpp"

#include "runtime/settings.hpp"

#include <sonar/sonar.h>
#include <sonar/base/config.h>

#include <cstring>
#include <string_view>

#if defined(SL_PLATFORM_WINDOWS)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// dbghelp.h needs windows.h first.
#include <dbghelp.h>
#include <signal.h>
#else
#include <cerrno>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#define SL_CRASH_HAS_BACKTRACE 1
#endif
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SL_CRASH_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define SL_CRASH_SANITIZED 1
#endif
#endif
#ifndef SL_CRASH_SANITIZED
#define SL_CRASH_SANITIZED 0
#endif

namespace sonar {

namespace {

// Room for the handler, the report writer and backtrace_symbols_fd; sanitizer runtimes add their own frames.
constexpr size_t alt_stack_size = SL_CRASH_SANITIZED ? size_t{256} << 10 : size_t{64} << 10;
constexpr int max_frames = 64;

// Formats into a small buffer and writes it out when full, so a report needs no heap and few writes.
class ReportWriter {
  public:
    explicit ReportWriter(NativeFile out) : out_(out) {}
    ~ReportWriter() { flush(); }
    ReportWriter(const ReportWriter&) = delete;
    ReportWriter& operator=(const ReportWriter&) = delete;

    void put(std::string_view text) {
        if (!text.empty())
            last_ = text.back();
        while (!text.empty()) {
            if (used_ == sizeof buffer_)
                flush();
            const size_t n = text.size() < sizeof buffer_ - used_ ? text.size() : sizeof buffer_ - used_;
            std::memcpy(buffer_ + used_, text.data(), n);
            used_ += n;
            text.remove_prefix(n);
        }
    }
    void put_dec(uint64_t value) {
        char digits[20];
        size_t n = 0;
        do {
            digits[sizeof digits - ++n] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value);
        put({digits + sizeof digits - n, n});
    }
    void put_hex(uint64_t value) {
        char digits[18];
        size_t n = 0;
        do {
            digits[sizeof digits - ++n] = "0123456789abcdef"[value & 15];
            value >>= 4;
        } while (value);
        digits[sizeof digits - ++n] = 'x';
        digits[sizeof digits - ++n] = '0';
        put({digits + sizeof digits - n, n});
    }
    void put_or(const char* text, std::string_view fallback) {
        put(text && text[0] ? std::string_view(text) : fallback);
    }
    void flush() {
        if (used_)
            (void)native_write(out_, buffer_, used_);
        used_ = 0;
    }
    NativeFile out() const { return out_; }
    char last() const { return last_; }

  private:
    NativeFile out_;
    size_t used_ = 0;
    char last_ = '\n';
    char buffer_[512];
};

const char* signal_name(int signal) {
    switch (signal) {
    case SIGSEGV: return "SIGSEGV (invalid memory access)";
#ifdef SIGBUS
    case SIGBUS: return "SIGBUS (bus error)";
#endif
    case SIGILL: return "SIGILL (illegal instruction)";
    case SIGFPE: return "SIGFPE (arithmetic error)";
    case SIGABRT: return "SIGABRT (abort)";
    default: return "signal";
    }
}

#if defined(SL_PLATFORM_WINDOWS)

const char* exception_name(uint32_t code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
    case EXCEPTION_INT_OVERFLOW: return "integer overflow";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_IN_PAGE_ERROR: return "in-page error";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "misaligned access";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "array bounds exceeded";
    case EXCEPTION_BREAKPOINT: return "breakpoint";
    case 0xC0000374u: return "heap corruption";
    case 0xE06D7363u: return "unhandled C++ exception";
    default: return "exception";
    }
}

// Walks the faulting thread's stack from its saved context. dbghelp is single-threaded; only the report writer
// uses it.
void write_stack(ReportWriter& w, const CrashCause& cause) {
    const auto* pointers = static_cast<const EXCEPTION_POINTERS*>(cause.platform);
    if (!pointers || !pointers->ContextRecord) {
        w.put("  (no context)\n");
        return;
    }
    CONTEXT context = *pointers->ContextRecord;
    STACKFRAME64 frame{};
    DWORD machine = 0;
#if defined(_M_X64) || defined(__x86_64__)
    machine = IMAGE_FILE_MACHINE_AMD64;
    frame.AddrPC.Offset = context.Rip;
    frame.AddrFrame.Offset = context.Rbp;
    frame.AddrStack.Offset = context.Rsp;
#elif defined(_M_ARM64) || defined(__aarch64__)
    machine = IMAGE_FILE_MACHINE_ARM64;
    frame.AddrPC.Offset = context.Pc;
    frame.AddrFrame.Offset = context.Fp;
    frame.AddrStack.Offset = context.Sp;
#elif defined(_M_IX86) || defined(__i386__)
    machine = IMAGE_FILE_MACHINE_I386;
    frame.AddrPC.Offset = context.Eip;
    frame.AddrFrame.Offset = context.Ebp;
    frame.AddrStack.Offset = context.Esp;
#else
    w.put("  (unsupported architecture)\n");
    return;
#endif
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Mode = AddrModeFlat;

    HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    const bool symbols = SymInitialize(process, nullptr, TRUE) != FALSE;
    for (int i = 0; i < max_frames; ++i) {
        // The thread handle matters only for x86 frames; the context carries what the walk needs.
        if (!StackWalk64(machine, process, GetCurrentThread(), &frame, &context, nullptr, SymFunctionTableAccess64,
                         SymGetModuleBase64, nullptr) ||
            frame.AddrPC.Offset == 0)
            break;
        w.put("  #");
        w.put_dec(static_cast<uint64_t>(i));
        w.put(" ");
        w.put_hex(frame.AddrPC.Offset);
        if (symbols) {
            IMAGEHLP_MODULE64 module{};
            module.SizeOfStruct = sizeof module;
            if (SymGetModuleInfo64(process, frame.AddrPC.Offset, &module)) {
                w.put(" ");
                w.put(module.ModuleName);
            }
            alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + 256];
            auto* symbol = reinterpret_cast<SYMBOL_INFO*>(storage);
            std::memset(storage, 0, sizeof storage);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 256;
            DWORD64 displacement = 0;
            if (SymFromAddr(process, frame.AddrPC.Offset, &displacement, symbol)) {
                w.put("!");
                w.put(symbol->Name);
                w.put("+");
                w.put_hex(displacement);
            }
            IMAGEHLP_LINE64 line{};
            line.SizeOfStruct = sizeof line;
            DWORD line_displacement = 0;
            if (SymGetLineFromAddr64(process, frame.AddrPC.Offset, &line_displacement, &line) && line.FileName) {
                w.put(" (");
                w.put(line.FileName);
                w.put(":");
                w.put_dec(line.LineNumber);
                w.put(")");
            }
        }
        w.put("\n");
    }
    if (symbols)
        SymCleanup(process);
}

#else

void write_stack(ReportWriter& w, const CrashCause&) {
#if SL_CRASH_HAS_BACKTRACE
    // glibc's unwinder steps through the signal frame, so the faulting code follows the handler's own frames.
    void* frames[max_frames];
    const int count = backtrace(frames, max_frames);
    w.flush();
    if (count > 0)
        backtrace_symbols_fd(frames, count, static_cast<int>(w.out()));
    else
        w.put("  (empty)\n");
#else
    w.put("  (no backtrace on this host)\n");
#endif
}

#endif

} // namespace

// sl_crash_info.write.
void hook_write(void* writer, const char* text) {
    if (writer && text)
        static_cast<ReportWriter*>(writer)->put(text);
}

void write_crash_report(NativeFile out, const CrashCause& cause, const CrashInfo& info) {
    ReportWriter w(out);
    w.put("sonarlib crash report\n\ncause: ");
    if (cause.signal) {
        w.put(signal_name(cause.signal));
        w.put(", signal ");
        w.put_dec(static_cast<uint64_t>(cause.signal));
    }
#if defined(SL_PLATFORM_WINDOWS)
    if (cause.exception_code) {
        if (cause.signal)
            w.put(", ");
        w.put(exception_name(cause.exception_code));
        w.put(" ");
        w.put_hex(cause.exception_code);
    }
#endif
    if (cause.address) {
        w.put(", address ");
        w.put_hex(reinterpret_cast<uintptr_t>(cause.address));
    }
    w.put("\napp: ");
    w.put_or(info.app, "unknown");
    w.put("\nport version: ");
    w.put_or(info.port_version, "unknown");
    w.put("\npackage version: ");
    w.put_or(info.package_version, "unknown");
    w.put("\nsonarlib version: ");
    w.put(SL_VERSION_STRING);
    w.put("\nprocess: ");
    w.put_dec(current_process_id());
    char time[24];
    const size_t time_size = format_utc(utc_now(), false, time);
    w.put("\ntime: ");
    w.put({time, time_size});
    w.put(" UTC\nlog file: ");
    const bool paths = info.has_paths.load(std::memory_order_acquire);
    w.put_or(paths ? info.log_path : nullptr, "none");
#if defined(SL_PLATFORM_WINDOWS)
    w.put("\nminidump: ");
    w.put_or(paths ? info.dump_path : nullptr, "none");
#endif

    w.put("\n\nstack:\n");
    write_stack(w, cause);

    w.put("\nlog tail:\n");
    bool any = false;
    if (info.tail)
        info.tail->for_each(0, [&](const char* line, size_t size) {
            w.put({line, size});
            any = true;
        });
    if (!any)
        w.put("(empty)\n");

    w.put("\nsettings in effect:\n");
    const std::string_view settings = settings_snapshot();
    w.put(settings.empty() ? std::string_view("(none registered)\n") : settings);

    if (info.hook) {
        w.put("\nport:\n");
        // Written out first: a crash in the hook keeps the report so far.
        w.flush();
        sl_crash_info view{};
        view.cause = "unknown";
        if (cause.signal)
            view.cause = signal_name(cause.signal);
#if defined(SL_PLATFORM_WINDOWS)
        if (cause.exception_code)
            view.cause = exception_name(cause.exception_code);
#endif
        view.address = cause.address;
        view.log_path = paths && info.log_path[0] ? info.log_path : nullptr;
        view.write = hook_write;
        view.writer = &w;
        info.hook(info.hook_user, &view);
        if (w.last() != '\n')
            w.put("\n");
    }
}

#if defined(SL_PLATFORM_WINDOWS)

namespace {

// Stack the filter keeps in reserve on each thread, so a stack overflow still has room to start the writer.
constexpr ULONG stack_guarantee = 64 << 10;

using SignalHandler = void(__cdecl*)(int);

struct WindowsState {
    std::atomic<const CrashInfo*> info{nullptr};
    std::atomic<bool> reporting{false};
    bool installed = false;
    LPTOP_LEVEL_EXCEPTION_FILTER previous_filter = nullptr;
    SignalHandler previous_abort = SIG_DFL;
};
WindowsState windows;

struct Job {
    const CrashInfo* info;
    CrashCause cause;
    EXCEPTION_POINTERS* pointers;
    DWORD thread_id;
};

void write_minidump(const Job& job, const char* path) {
    const NativeFile file = native_open(path, false);
    if (file == no_file)
        return;
    MINIDUMP_EXCEPTION_INFORMATION exception{};
    exception.ThreadId = job.thread_id;
    exception.ExceptionPointers = job.pointers;
    exception.ClientPointers = FALSE;
    const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo |
                                                 MiniDumpWithUnloadedModules);
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), reinterpret_cast<HANDLE>(file), type, &exception,
                      nullptr, nullptr);
    native_close(file);
}

DWORD WINAPI writer_main(LPVOID param) {
    const Job& job = *static_cast<const Job*>(param);
    const CrashInfo& info = *job.info;
    if (info.file)
        info.file->crash_flush();
    const bool paths = info.has_paths.load(std::memory_order_acquire) && info.report_path[0];
    NativeFile out = paths ? native_open(info.report_path, false) : no_file;
    const bool to_file = out != no_file;
    if (!to_file)
        out = native_stderr();
    write_crash_report(out, job.cause, info);
    if (to_file)
        native_close(out);
    if (paths && info.dump_path[0])
        write_minidump(job, info.dump_path);
    if (to_file) {
        ReportWriter w(native_stderr());
        w.put("sonarlib: crashed; report written to ");
        w.put(info.report_path);
        w.put("\n");
    }
    return 0;
}

// Writes the report from a new thread: the crashed one may have no stack left, and dbghelp walks a thread best
// from outside it.
void report(EXCEPTION_POINTERS* pointers, int signal) {
    const CrashInfo* info = windows.info.load(std::memory_order_acquire);
    if (!info || windows.reporting.exchange(true))
        return;
    Job job{info, {}, pointers, GetCurrentThreadId()};
    job.cause.signal = signal;
    job.cause.platform = pointers;
    if (const EXCEPTION_RECORD* record = pointers ? pointers->ExceptionRecord : nullptr) {
        if (!signal)
            job.cause.exception_code = static_cast<uint32_t>(record->ExceptionCode);
        job.cause.address = record->ExceptionAddress;
        if ((record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || record->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
            record->NumberParameters >= 2)
            job.cause.address = reinterpret_cast<const void*>(record->ExceptionInformation[1]);
    }
    HANDLE writer = CreateThread(nullptr, 256 << 10, writer_main, &job, 0, nullptr);
    if (writer) {
        WaitForSingleObject(writer, INFINITE);
        CloseHandle(writer);
    } else {
        writer_main(&job);
    }
}

LONG WINAPI exception_filter(EXCEPTION_POINTERS* pointers) {
    report(pointers, 0);
    if (windows.previous_filter)
        return windows.previous_filter(pointers);
    return EXCEPTION_CONTINUE_SEARCH;
}

// abort() raises SIGABRT without an exception, so the context is the handler's own.
void __cdecl abort_handler(int signal) {
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = 0x40000015u; // STATUS_FATAL_APP_EXIT, what abort() reports
#if defined(_M_X64) || defined(__x86_64__)
    record.ExceptionAddress = reinterpret_cast<PVOID>(context.Rip);
#elif defined(_M_ARM64) || defined(__aarch64__)
    record.ExceptionAddress = reinterpret_cast<PVOID>(context.Pc);
#elif defined(_M_IX86) || defined(__i386__)
    record.ExceptionAddress = reinterpret_cast<PVOID>(context.Eip);
#endif
    EXCEPTION_POINTERS pointers{&record, &context};
    report(&pointers, signal);
    // The CRT resets SIGABRT to SIG_DFL before calling a handler; abort() ends the process when this returns.
    const SignalHandler previous = windows.previous_abort;
    if (previous != SIG_DFL && previous != SIG_IGN && previous != SIG_ERR)
        previous(signal);
}

} // namespace

bool crash_install(const CrashInfo* info) {
    if (windows.installed)
        return true;
    windows.reporting.store(false);
    windows.info.store(info, std::memory_order_release);
    ULONG guarantee = stack_guarantee;
    SetThreadStackGuarantee(&guarantee);
    windows.previous_filter = SetUnhandledExceptionFilter(exception_filter);
    windows.previous_abort = signal(SIGABRT, abort_handler);
    windows.installed = true;
    return true;
}

void crash_uninstall() {
    if (!windows.installed)
        return;
    // Put back only what is still ours.
    const LPTOP_LEVEL_EXCEPTION_FILTER current = SetUnhandledExceptionFilter(windows.previous_filter);
    if (current != exception_filter)
        SetUnhandledExceptionFilter(current);
    const SignalHandler abort_current =
        signal(SIGABRT, windows.previous_abort == SIG_ERR ? SIG_DFL : windows.previous_abort);
    if (abort_current != abort_handler && abort_current != SIG_ERR)
        signal(SIGABRT, abort_current);
    windows.info.store(nullptr, std::memory_order_release);
    windows.installed = false;
}

void crash_thread_begin() {
    if (!windows.info.load(std::memory_order_acquire))
        return;
    ULONG guarantee = stack_guarantee;
    SetThreadStackGuarantee(&guarantee);
}

void crash_thread_end() {}

#else

namespace {

constexpr int crash_signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
constexpr size_t signal_count = sizeof crash_signals / sizeof crash_signals[0];

struct PosixState {
    std::atomic<const CrashInfo*> info{nullptr};
    std::atomic<bool> reporting{false};
    std::atomic<bool> installed{false};
    struct sigaction previous[signal_count];
    stack_t previous_stack;
    bool own_stack = false;
};
PosixState posix;
alignas(16) char main_stack[alt_stack_size];
thread_local void* thread_stack = nullptr;

void report(int signal, const siginfo_t* si, void* context, const CrashInfo& info) {
    if (info.file)
        info.file->crash_flush();
    const bool paths = info.has_paths.load(std::memory_order_acquire) && info.report_path[0];
    NativeFile out = paths ? native_open(info.report_path, false) : no_file;
    const bool to_file = out != no_file;
    if (!to_file)
        out = native_stderr();
    CrashCause cause;
    cause.signal = signal;
    // si_addr is the faulting address for these signals, and meaningless for one sent with kill().
    cause.address = si && si->si_code > 0 ? si->si_addr : nullptr;
    cause.platform = context;
    write_crash_report(out, cause, info);
    if (to_file) {
        native_close(out);
        ReportWriter w(native_stderr());
        w.put("sonarlib: crashed with ");
        w.put(signal_name(signal));
        w.put("; report written to ");
        w.put(info.report_path);
        w.put("\n");
    }
}

void handler(int signal, siginfo_t* si, void* context) {
    const int saved_errno = errno;
    // A second crash, on this thread or another, goes straight on to the previous action.
    if (!posix.reporting.exchange(true))
        if (const CrashInfo* info = posix.info.load(std::memory_order_acquire))
            report(signal, si, context, *info);

    size_t which = 0;
    while (which < signal_count && crash_signals[which] != signal)
        ++which;
    struct sigaction previous{};
    if (which < signal_count)
        previous = posix.previous[which];
    if (!(previous.sa_flags & SA_SIGINFO) && previous.sa_handler == SIG_IGN)
        previous.sa_handler = SIG_DFL;
    sigaction(signal, &previous, nullptr);
    // A fault happens again when the handler returns, now with the previous action and its real siginfo; that
    // keeps a sanitizer's or a debugger's report intact. A sent signal does not, so it is sent again.
    if (!si || si->si_code <= 0)
        raise(signal);
    errno = saved_errno;
}

bool set_alt_stack(void* memory, stack_t* previous) {
    stack_t current{};
    // A thread that has one already, from a sanitizer runtime or the port, keeps it.
    if (sigaltstack(nullptr, &current) != 0 || !(current.ss_flags & SS_DISABLE))
        return false;
    stack_t stack{};
    stack.ss_sp = memory;
    stack.ss_size = alt_stack_size;
    if (sigaltstack(&stack, previous) != 0)
        return false;
    return true;
}

} // namespace

bool crash_install(const CrashInfo* info) {
    if (posix.installed.load(std::memory_order_acquire))
        return true;
#if SL_CRASH_HAS_BACKTRACE
    // The first backtrace() loads the unwinder, which allocates; the handler must not be the first.
    void* frame[1];
    (void)backtrace(frame, 1);
#endif
    posix.own_stack = set_alt_stack(main_stack, &posix.previous_stack);
    posix.reporting.store(false);
    posix.info.store(info, std::memory_order_release);

    struct sigaction action{};
    action.sa_sigaction = handler;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    for (int signal : crash_signals)
        sigaddset(&action.sa_mask, signal);
    for (size_t i = 0; i < signal_count; ++i) {
        if (sigaction(crash_signals[i], &action, &posix.previous[i]) != 0) {
            while (i--)
                sigaction(crash_signals[i], &posix.previous[i], nullptr);
            posix.info.store(nullptr, std::memory_order_release);
            return false;
        }
    }
    posix.installed.store(true, std::memory_order_release);
    return true;
}

void crash_uninstall() {
    if (!posix.installed.load(std::memory_order_acquire))
        return;
    posix.installed.store(false, std::memory_order_release);
    for (size_t i = 0; i < signal_count; ++i) {
        struct sigaction current{};
        // Put back only what is still ours.
        if (sigaction(crash_signals[i], nullptr, &current) == 0 && (current.sa_flags & SA_SIGINFO) &&
            current.sa_sigaction == handler)
            sigaction(crash_signals[i], &posix.previous[i], nullptr);
    }
    if (posix.own_stack) {
        stack_t current{};
        if (sigaltstack(nullptr, &current) == 0 && current.ss_sp == main_stack && !(current.ss_flags & SS_ONSTACK))
            sigaltstack(&posix.previous_stack, nullptr);
        posix.own_stack = false;
    }
    posix.info.store(nullptr, std::memory_order_release);
}

void crash_thread_begin() {
    if (!posix.installed.load(std::memory_order_acquire) || thread_stack)
        return;
    void* memory = mmap(nullptr, alt_stack_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED)
        return;
    if (!set_alt_stack(memory, nullptr)) {
        munmap(memory, alt_stack_size);
        return;
    }
    thread_stack = memory;
}

void crash_thread_end() {
    if (!thread_stack)
        return;
    stack_t off{};
    off.ss_flags = SS_DISABLE;
    sigaltstack(&off, nullptr);
    munmap(thread_stack, alt_stack_size);
    thread_stack = nullptr;
}

#endif

} // namespace sonar
