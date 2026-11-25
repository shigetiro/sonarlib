// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/log.h>
#include <sonar/base/config.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>

namespace sonar {
namespace {

constexpr size_t max_modules = 64;
constexpr size_t module_name_size = 32;

struct ModuleLevel {
    char name[module_name_size];
    sl_log_level level;
};

struct Sink {
    sl_log_sink_fn fn;
    void* user;
    uint32_t id; // 0 while the slot is free
};

// Module levels are a small table behind one lock. Until some module gets a level of its own, "is this enabled"
// reads only the default.
struct LogState {
    std::mutex mutex;
    std::array<ModuleLevel, max_modules> modules{};
    size_t module_count = 0;
    std::atomic<int> default_level{SL_LOG_INFO};
    std::atomic<bool> has_module_levels{false};
    std::array<Sink, SL_LOG_MAX_SINKS> sinks{};
    uint32_t next_sink_id = 0;
    bool console = true;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};

LogState& state() {
    static LogState s;
    return s;
}

const char* level_name(sl_log_level level) {
    switch (level) {
    case SL_LOG_TRACE: return "trace";
    case SL_LOG_DEBUG: return "debug";
    case SL_LOG_INFO: return "info";
    case SL_LOG_WARN: return "warn";
    case SL_LOG_ERROR: return "error";
    case SL_LOG_FATAL: return "fatal";
    default: return "?";
    }
}

ModuleLevel* find_module(LogState& s, const char* module) {
    for (size_t i = 0; i < s.module_count; ++i)
        if (std::strncmp(s.modules[i].name, module, module_name_size) == 0)
            return &s.modules[i];
    return nullptr;
}

sl_log_level level_locked(LogState& s, const char* module) {
    if (module)
        if (const ModuleLevel* m = find_module(s, module))
            return m->level;
    return static_cast<sl_log_level>(s.default_level.load(std::memory_order_relaxed));
}

void console_sink(const sl_log_record& r) {
    std::fprintf(stderr, "[%8.3f] %-5s %s: %s\n", static_cast<double>(r.time_ns) / 1e9, level_name(r.level),
                 r.module ? r.module : "-", r.message);
}

uint64_t thread_id() { return static_cast<uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id())); }

} // namespace
} // namespace sonar

using namespace sonar;

extern "C" {

void sl_log_set_level(const char* module, sl_log_level level) {
    LogState& s = state();
    std::lock_guard lock(s.mutex);
    if (!module) {
        s.default_level.store(level == SL_LOG_DEFAULT ? SL_LOG_INFO : level, std::memory_order_relaxed);
        return;
    }
    ModuleLevel* m = find_module(s, module);
    if (level == SL_LOG_DEFAULT) {
        if (m) {
            *m = s.modules[--s.module_count];
            s.has_module_levels.store(s.module_count != 0, std::memory_order_release);
        }
        return;
    }
    if (!m) {
        if (s.module_count == max_modules)
            return;
        m = &s.modules[s.module_count++];
        std::snprintf(m->name, module_name_size, "%s", module);
    }
    m->level = level;
    s.has_module_levels.store(true, std::memory_order_release);
}

sl_log_level sl_log_get_level(const char* module) {
    LogState& s = state();
    std::lock_guard lock(s.mutex);
    return level_locked(s, module);
}

int sl_log_is_enabled(const char* module, sl_log_level level) {
    LogState& s = state();
    if (level >= SL_LOG_OFF)
        return 0;
    if (!module || !s.has_module_levels.load(std::memory_order_acquire))
        return level >= s.default_level.load(std::memory_order_relaxed);
    std::lock_guard lock(s.mutex);
    return level >= level_locked(s, module);
}

sl_result sl_log_add_sink(sl_log_sink_fn fn, void* user, sl_log_sink* out) {
    if (!fn || !out)
        return SL_ERROR_INVALID_ARGUMENT;
    LogState& s = state();
    std::lock_guard lock(s.mutex);
    for (Sink& sink : s.sinks) {
        if (!sink.fn) {
            // Ids are never reused while one could still be held, so a removed handle names nothing.
            if (++s.next_sink_id == 0)
                s.next_sink_id = 1;
            sink = {fn, user, s.next_sink_id};
            out->id = sink.id;
            return SL_OK;
        }
    }
    return SL_ERROR_BUSY;
}

void sl_log_remove_sink(sl_log_sink sink) {
    if (sink.id == 0)
        return;
    LogState& s = state();
    std::lock_guard lock(s.mutex);
    for (Sink& slot : s.sinks)
        if (slot.id == sink.id)
            slot = {};
}

void sl_log_set_console(int enabled) {
    LogState& s = state();
    std::lock_guard lock(s.mutex);
    s.console = enabled != 0;
}

void sl_log_writev(sl_log_level level, const char* module, const char* file, int line, const char* format,
                   va_list args) {
    char message[1024];
    std::vsnprintf(message, sizeof message, format, args);
    size_t length = std::strlen(message);
    while (length && message[length - 1] == '\n')
        message[--length] = '\0';

    LogState& s = state();
    const auto now = std::chrono::steady_clock::now() - s.start;
    const sl_log_record record{
        level,      module, message,
        file,       line,   static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count()),
        thread_id()};
    std::lock_guard lock(s.mutex);
    if (s.console)
        console_sink(record);
    for (const Sink& sink : s.sinks)
        if (sink.fn)
            sink.fn(sink.user, &record);
}

void sl_log_write(sl_log_level level, const char* module, const char* file, int line, const char* format, ...) {
    va_list args;
    va_start(args, format);
    sl_log_writev(level, module, file, line, format, args);
    va_end(args);
}

void sl_assert_failed(const char* expression, const char* file, int line) {
    sl_log_write(SL_LOG_FATAL, "assert", file, line, "assertion failed: %s (%s:%d)", expression, file, line);
    std::fflush(stderr);
    std::abort();
}

} // extern "C"
