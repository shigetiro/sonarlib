// SPDX-License-Identifier: GPL-3.0-or-later
// The C API of log.h and the hooks in log.hpp, over one tail, one log file and the crash handler. One lock guards
// them; the log sink takes it under base's log lock, so nothing here logs while holding it.
#include "fs/host_io.hpp"
#include "log/crash.hpp"
#include "log/log.hpp"

#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/log.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace sonar {
namespace {

struct LogState {
    std::mutex mutex;
    LogTail tail;
    LogFile file;
    CrashInfo crash;
    fs::PathBuf logs_dir; // sl_init_desc.log_dir, or "<data>/logs" while the user directories are mounted
    bool own_dir = false; // logs_dir is sl_init_desc.log_dir: the file system does not move or close it
    uint32_t files_kept = SL_LOG_FILES_KEPT;
    uint32_t reports_kept = SL_LOG_CRASH_REPORTS_KEPT;
    char stamp[48] = {};    // made once per process, so a file reopened in the same run is the same file
    uint64_t file_from = 0; // the first tail record the file has not had
    sl_log_sink sink{};
    bool started = false;
    bool file_enabled = false;
    bool crash_installed = false;
};

LogState& state() {
    static LogState s;
    return s;
}

void copy_name(char (&out)[CrashInfo::name_size], const char* text) {
    std::snprintf(out, sizeof out, "%s", text ? text : "");
}

void sink(void* user, const sl_log_record* record) {
    LogState& s = *static_cast<LogState*>(user);
    char line[1280];
    const size_t size = format_record(*record, line, sizeof line);
    std::lock_guard lock(s.mutex);
    s.tail.push(line, size);
    s.file.append(line, size, record->level, record->time_ns);
}

// Deletes the oldest "<prefix>*<suffix>" files in `dir` beyond `keep`, by name, which sorts by stamp. `skip`
// is this run's own file, which never counts.
void rotate(const char* dir, const char* prefix, const char* suffix, const char* skip, size_t keep) {
    struct Listing {
        const char* prefix;
        const char* suffix;
        const char* skip;
        Vector<String> names;
    } listing{prefix, suffix, skip, {}};
    fs::host_list(
        dir,
        [](void* user, const char* name, bool is_directory) {
            auto& l = *static_cast<Listing*>(user);
            const std::string_view n(name), p(l.prefix), x(l.suffix);
            if (is_directory || n.size() < p.size() + x.size() || !n.starts_with(p) || !n.ends_with(x) || n == l.skip)
                return true;
            String copy;
            if (copy.assign(n))
                (void)l.names.push_back(std::move(copy));
            return true;
        },
        &listing);
    if (listing.names.size() <= keep)
        return;
    std::sort(listing.names.begin(), listing.names.end(),
              [](const String& a, const String& b) { return a.view() < b.view(); });
    for (size_t i = 0; i + keep < listing.names.size(); ++i) {
        fs::PathBuf path;
        if (path.assign(dir) && path.join(listing.names[i].c_str()))
            (void)fs::host_remove(path.c_str());
    }
}

bool make_path(char (&out)[fs::max_host_path], const fs::PathBuf& dir, const char* prefix, const char* stamp,
               const char* suffix) {
    const int n = std::snprintf(out, sizeof out, "%s/%s%s%s", dir.c_str(), prefix, stamp, suffix);
    return n > 0 && static_cast<size_t>(n) < sizeof out;
}

// Opens the log file when it should be open and is not. Returns why it could not, or nullptr.
const char* open_file_locked(LogState& s) {
    if (s.file.is_open() || !s.started || !s.file_enabled || s.logs_dir.empty())
        return nullptr;
    if (fs::host_create_directories(s.logs_dir.c_str()) != SL_OK)
        return "cannot create the log directory";
    if (!s.stamp[0]) {
        char time[24];
        format_utc(utc_now(), true, time);
        std::snprintf(s.stamp, sizeof s.stamp, "%s-%llu", time, static_cast<unsigned long long>(current_process_id()));
    }
    CrashInfo& c = s.crash;
    c.has_paths.store(false, std::memory_order_release);
    if (!make_path(c.log_path, s.logs_dir, "log-", s.stamp, ".log") ||
        !make_path(c.report_path, s.logs_dir, "crash-", s.stamp, ".txt") ||
        !make_path(c.dump_path, s.logs_dir, "crash-", s.stamp, ".dmp"))
        return "the log directory's path is too long";
    const char* log_name = std::strrchr(c.log_path, '/') + 1;
    const char* report_name = std::strrchr(c.report_path, '/') + 1;
    const char* dump_name = std::strrchr(c.dump_path, '/') + 1;
    rotate(s.logs_dir.c_str(), "log-", ".log", log_name, s.files_kept - 1);
    rotate(s.logs_dir.c_str(), "crash-", ".txt", report_name, s.reports_kept - 1);
    rotate(s.logs_dir.c_str(), "crash-", ".dmp", dump_name, s.reports_kept - 1);
    if (!s.file.open(c.log_path))
        return "cannot open the log file";
    // The records from before the file opened, as far as the tail still has them.
    s.tail.for_each(s.file_from, [&](const char* line, size_t size) { s.file.add(line, size); });
    s.file.flush();
    c.has_paths.store(true, std::memory_order_release);
    return nullptr;
}

void close_file_locked(LogState& s) {
    if (!s.file.is_open())
        return;
    s.crash.has_paths.store(false, std::memory_order_release);
    s.file.close();
    s.file_from = s.tail.count();
}

void open_file(LogState& s) {
    const char* failure;
    bool opened = false;
    char path[fs::max_host_path];
    {
        std::lock_guard lock(s.mutex);
        const bool was_open = s.file.is_open();
        failure = open_file_locked(s);
        opened = !was_open && s.file.is_open();
        std::snprintf(path, sizeof path, "%s", opened ? s.crash.log_path : s.logs_dir.c_str());
    }
    if (failure)
        SL_WARN("log", "no log file in %s: %s", path, failure);
    else if (opened)
        SL_INFO("log", "logging to %s", path);
}

} // namespace

void log_start(const sl_init_desc& desc) {
    LogState& s = state();
    bool dir_too_long = false;
    {
        std::lock_guard lock(s.mutex);
        s.started = true;
        s.file_enabled = !(desc.flags & SL_INIT_NO_LOG_FILE);
        s.files_kept = desc.log_files_kept ? desc.log_files_kept : SL_LOG_FILES_KEPT;
        s.reports_kept = desc.crash_reports_kept ? desc.crash_reports_kept : SL_LOG_CRASH_REPORTS_KEPT;
        s.own_dir = false;
        if (desc.log_dir && desc.log_dir[0]) {
            s.own_dir = s.logs_dir.assign(desc.log_dir);
            dir_too_long = !s.own_dir;
            if (!s.own_dir)
                s.logs_dir.truncate(0);
        }
        copy_name(s.crash.app, desc.app_name ? desc.app_name : "sonarlib");
        copy_name(s.crash.port_version, desc.port_version);
        copy_name(s.crash.package_version, desc.package_version);
        s.crash.tail = &s.tail;
        s.crash.file = &s.file;
        s.crash.hook = desc.crash_fn;
        s.crash.hook_user = desc.crash_user;
        s.tail.clear();
        s.file_from = 0;
    }
    if (dir_too_long)
        SL_WARN("log", "the log directory's path is too long, so the log goes to user:logs");
    const sl_result added = sl_log_add_sink(sink, &s, &s.sink);
    if (!(desc.flags & SL_INIT_NO_CRASH_HANDLER))
        s.crash_installed = crash_install(&s.crash);
    if (added != SL_OK)
        SL_WARN("log", "no free log sink; no log tail or log file this run");
    else
        open_file(s);
    if (!(desc.flags & SL_INIT_NO_CRASH_HANDLER) && !s.crash_installed)
        SL_WARN("log", "cannot install the crash handler");
}

void log_user_dirs(const char* data_dir) {
    LogState& s = state();
    if (!data_dir) {
        std::lock_guard lock(s.mutex);
        if (s.own_dir)
            return;
        close_file_locked(s);
        s.logs_dir.truncate(0);
        return;
    }
    {
        std::lock_guard lock(s.mutex);
        if (s.own_dir)
            return;
        if (!s.logs_dir.assign(data_dir) || !s.logs_dir.join("logs"))
            s.logs_dir.truncate(0);
    }
    open_file(s);
}

void log_shutdown() {
    LogState& s = state();
    sl_log_remove_sink(s.sink);
    s.sink = sl_log_sink{};
    {
        std::lock_guard lock(s.mutex);
        close_file_locked(s);
        s.started = false;
        if (s.own_dir) {
            s.own_dir = false;
            s.logs_dir.truncate(0);
        }
        s.crash.hook = nullptr;
        s.crash.hook_user = nullptr;
    }
    if (s.crash_installed)
        crash_uninstall();
    s.crash_installed = false;
}

void log_program(ProgramNames& out) {
    static_assert(ProgramNames::size == CrashInfo::name_size);
    LogState& s = state();
    std::lock_guard lock(s.mutex);
    std::memcpy(out.app, s.crash.app, sizeof out.app);
    std::memcpy(out.port_version, s.crash.port_version, sizeof out.port_version);
    std::memcpy(out.package_version, s.crash.package_version, sizeof out.package_version);
}

} // namespace sonar

using namespace sonar;

extern "C" {

void sl_log_flush(void) {
    LogState& s = state();
    std::lock_guard lock(s.mutex);
    s.file.flush();
}

sl_result sl_log_file_path(char* buffer, size_t capacity, size_t* length) {
    LogState& s = state();
    std::lock_guard lock(s.mutex);
    if (!s.file.is_open())
        return SL_ERROR_NOT_FOUND;
    const size_t size = std::strlen(s.crash.log_path);
    if (length)
        *length = size;
    if (!buffer || size >= capacity)
        return SL_ERROR_INVALID_ARGUMENT;
    std::memcpy(buffer, s.crash.log_path, size + 1);
    return SL_OK;
}

} // extern "C"
