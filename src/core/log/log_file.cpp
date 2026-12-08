// SPDX-License-Identifier: GPL-3.0-or-later
#include "log/log_file.hpp"

#include <sonar/base/config.h>

#include <cstdio>
#include <cstring>

#if defined(SL_PLATFORM_WINDOWS)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#endif

namespace sonar {

#if defined(SL_PLATFORM_WINDOWS)

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

NativeFile native_open(const char* path, bool append) {
    wchar_t wide[4096];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 4096) <= 0)
        return no_file;
    // FILE_APPEND_DATA without FILE_WRITE_DATA makes every write go to the end.
    const DWORD access = append ? FILE_APPEND_DATA | SYNCHRONIZE : GENERIC_WRITE;
    HANDLE h = CreateFileW(wide, access, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                           append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    return h == INVALID_HANDLE_VALUE ? no_file : reinterpret_cast<NativeFile>(h);
}

bool native_write(NativeFile file, const void* data, size_t size) {
    const char* bytes = static_cast<const char*>(data);
    while (size) {
        const DWORD chunk = size < (DWORD{1} << 30) ? static_cast<DWORD>(size) : DWORD{1} << 30;
        DWORD wrote = 0;
        if (!WriteFile(reinterpret_cast<HANDLE>(file), bytes, chunk, &wrote, nullptr) || wrote == 0)
            return false;
        bytes += wrote;
        size -= wrote;
    }
    return true;
}

void native_close(NativeFile file) {
    if (file != no_file)
        CloseHandle(reinterpret_cast<HANDLE>(file));
}

NativeFile native_stderr() { return reinterpret_cast<NativeFile>(GetStdHandle(STD_ERROR_HANDLE)); }

uint64_t current_process_id() { return GetCurrentProcessId(); }

int64_t utc_now() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const uint64_t ticks = (uint64_t{ft.dwHighDateTime} << 32) | ft.dwLowDateTime;
    // 100 ns ticks since 1601.
    return static_cast<int64_t>(ticks / 10'000'000) - 11'644'473'600;
}

#else

#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif

NativeFile native_open(const char* path, bool append) {
    const int flags = O_WRONLY | O_CREAT | O_CLOEXEC | (append ? O_APPEND : O_TRUNC);
    int fd;
    do {
        fd = ::open(path, flags, 0644);
    } while (fd < 0 && errno == EINTR);
    return fd < 0 ? no_file : fd;
}

bool native_write(NativeFile file, const void* data, size_t size) {
    const char* bytes = static_cast<const char*>(data);
    while (size) {
        const ssize_t wrote = ::write(static_cast<int>(file), bytes, size);
        if (wrote < 0 && errno == EINTR)
            continue;
        if (wrote <= 0)
            return false;
        bytes += wrote;
        size -= static_cast<size_t>(wrote);
    }
    return true;
}

void native_close(NativeFile file) {
    if (file != no_file)
        ::close(static_cast<int>(file));
}

NativeFile native_stderr() { return STDERR_FILENO; }

uint64_t current_process_id() { return static_cast<uint64_t>(getpid()); }

int64_t utc_now() {
#if defined(SL_PLATFORM_CONSOLE)
    return static_cast<int64_t>(::time(nullptr));
#else
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec);
#endif
}

#endif

size_t format_utc(int64_t seconds, bool compact, char out[24]) {
    // Howard Hinnant's days-to-civil, which needs no tables and no library calls.
    int64_t days = seconds / 86400;
    int64_t rest = seconds % 86400;
    if (rest < 0) {
        rest += 86400;
        --days;
    }
    days += 719468;
    const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const int64_t doe = days - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t day = doy - (153 * mp + 2) / 5 + 1;
    const int64_t month = mp < 10 ? mp + 3 : mp - 9;
    const int64_t year = yoe + era * 400 + (month <= 2 ? 1 : 0);

    const int64_t fields[6] = {year, month, day, rest / 3600, rest / 60 % 60, rest % 60};
    const int widths[6] = {4, 2, 2, 2, 2, 2};
    // The separator before each field.
    static constexpr char compact_separators[6] = {0, 0, 0, '-', 0, 0};
    static constexpr char long_separators[6] = {0, '-', '-', ' ', ':', ':'};
    const char* separators = compact ? compact_separators : long_separators;
    size_t n = 0;
    for (int i = 0; i < 6; ++i) {
        if (i && separators[i])
            out[n++] = separators[i];
        int64_t value = fields[i] < 0 ? 0 : fields[i] % 10000;
        for (int w = widths[i] - 1; w >= 0; --w) {
            out[n + static_cast<size_t>(w)] = static_cast<char>('0' + value % 10);
            value /= 10;
        }
        n += static_cast<size_t>(widths[i]);
    }
    out[n] = '\0';
    return n;
}

namespace {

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

} // namespace

size_t format_record(const sl_log_record& record, char* out, size_t capacity) {
    const int written = std::snprintf(out, capacity, "[%8.3f] %-5s %s: %s\n", static_cast<double>(record.time_ns) / 1e9,
                                      level_name(record.level), record.module ? record.module : "-",
                                      record.message ? record.message : "");
    if (written < 0) {
        out[0] = '\0';
        return 0;
    }
    size_t size = static_cast<size_t>(written);
    if (size >= capacity) {
        size = capacity - 1;
        out[size - 1] = '\n';
        out[size] = '\0';
    }
    return size;
}

void LogTail::push(const char* line, size_t size) {
    const uint64_t index = count_.load(std::memory_order_relaxed);
    Line& slot = lines_[index % SL_LOG_TAIL_RECORDS];
    if (size >= SL_LOG_TAIL_LINE) {
        size = SL_LOG_TAIL_LINE - 1;
        std::memcpy(slot.text, line, size - 1);
        slot.text[size - 1] = '\n';
    } else {
        std::memcpy(slot.text, line, size);
    }
    slot.text[size] = '\0';
    slot.size = static_cast<uint16_t>(size);
    count_.store(index + 1, std::memory_order_release);
}

bool LogFile::open(const char* path) {
    close();
    file_ = native_open(path, true);
    used_ = 0;
    timed_ = false;
    return file_ != no_file;
}

void LogFile::append(const char* line, size_t size, sl_log_level level, uint64_t time_ns) {
    if (file_ == no_file)
        return;
    if (!timed_) {
        timed_ = true;
        last_write_ns_ = time_ns;
    }
    last_record_ns_ = time_ns;
    add(line, size);
    if (level >= SL_LOG_WARN || time_ns >= last_write_ns_ + interval_ns)
        flush();
}

void LogFile::add(const char* text, size_t size) {
    if (file_ == no_file)
        return;
    if (size > buffer_size - used_) {
        flush();
        if (size > buffer_size) {
            write(text, size);
            return;
        }
    }
    std::memcpy(buffer_ + used_, text, size);
    used_ += size;
}

void LogFile::flush() {
    if (file_ == no_file || used_ == 0)
        return;
    write(buffer_, used_);
    used_ = 0;
}

void LogFile::write(const char* data, size_t size) {
    // A failed write leaves nothing to retry with; the data is dropped either way.
    (void)native_write(file_, data, size);
    last_write_ns_ = last_record_ns_;
}

void LogFile::crash_flush() const {
    const size_t used = used_;
    if (file_ != no_file && used && used <= buffer_size)
        (void)native_write(file_, buffer_, used);
}

void LogFile::close() {
    if (file_ == no_file)
        return;
    flush();
    native_close(file_);
    file_ = no_file;
}

} // namespace sonar
