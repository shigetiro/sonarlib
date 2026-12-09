// SPDX-License-Identifier: GPL-3.0-or-later
// The pieces behind sonar/log.h: raw host files the crash handler can write, the console line format, the
// log tail and the log file's buffer. None of them locks; log_api.cpp holds one lock around all of them, and the
// crash handler reads them without it.
#pragma once

#include <sonar/base/config.h>
#include <sonar/log.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sonar {

// A POSIX descriptor or a Windows HANDLE. Opening, writing and closing call the host directly, so on POSIX hosts a
// signal handler may use them.
using NativeFile = intptr_t;
inline constexpr NativeFile no_file = -1;

// Opens a file for writing, created when missing. `append` keeps what it holds and writes after it; otherwise it
// is truncated.
NativeFile native_open(const char* path, bool append);
// Writes every byte or returns false.
bool native_write(NativeFile file, const void* data, size_t size);
inline bool native_write(NativeFile file, std::string_view text) {
    return native_write(file, text.data(), text.size());
}
void native_close(NativeFile file);
NativeFile native_stderr();

uint64_t current_process_id();

// Seconds since 1970 in UTC. Async-signal-safe on POSIX hosts.
int64_t utc_now();
// "YYYYMMDD-HHMMSS" when `compact`, else "YYYY-MM-DD HH:MM:SS", NUL-terminated; returns the length.
size_t format_utc(int64_t seconds, bool compact, char out[24]);

// Writes the record as the console sink does, newline included, cut to fit `capacity` with the newline kept.
// NUL-terminates and returns the length without it. `capacity` must be at least 2.
size_t format_record(const sl_log_record& record, char* out, size_t capacity);

// The last SL_LOG_TAIL_RECORDS lines. One writer at a time; readers without the writer's lock may see a line
// being replaced.
class LogTail {
  public:
#if defined(SL_PLATFORM_CONSOLE)
    static constexpr size_t record_count = 32;
#else
    static constexpr size_t record_count = SL_LOG_TAIL_RECORDS;
#endif
    void push(const char* line, size_t size);
    // Records pushed so far, the ones the tail has dropped included.
    uint64_t count() const { return count_.load(std::memory_order_acquire); }
    // Calls fn(line, size) for each line still kept whose index is `from` or later, oldest first.
    template <class Fn>
    void for_each(uint64_t from, Fn&& fn) const {
        const uint64_t end = count();
        uint64_t first = end > record_count ? end - record_count : 0;
        if (first < from)
            first = from;
        for (uint64_t i = first; i < end; ++i) {
            const Line& line = lines_[i % record_count];
            fn(line.text, static_cast<size_t>(line.size));
        }
    }
    void clear() { count_.store(0, std::memory_order_release); }

  private:
    struct Line {
        char text[SL_LOG_TAIL_LINE];
        uint16_t size;
    };
    Line lines_[record_count];
    std::atomic<uint64_t> count_{0};
};

// The log file and its buffer. Records collect in the buffer and go to the file at SL_LOG_WARN and above, when the
// buffer would overflow, and when a record comes `interval_ns` or more after the last write (or, before any, after
// the first record since opening). A failed write drops what the buffer held; the next write tries again.
class LogFile {
  public:
#if defined(SL_PLATFORM_CONSOLE)
    static constexpr size_t buffer_size = 2 << 10;
#else
    static constexpr size_t buffer_size = 32 << 10;
#endif
    static constexpr uint64_t interval_ns = 1'000'000'000;

    LogFile() = default;
    ~LogFile() { close(); }
    LogFile(const LogFile&) = delete;
    LogFile& operator=(const LogFile&) = delete;

    // Opens `path` to append to. False when the host refuses.
    bool open(const char* path);
    bool is_open() const { return file_ != no_file; }
    // Adds one formatted record.
    void append(const char* line, size_t size, sl_log_level level, uint64_t time_ns);
    // Adds text that is not a new record, such as the tail, without writing it yet.
    void add(const char* text, size_t size);
    void flush();
    // Writes the buffer without touching any other state, for the crash handler.
    void crash_flush() const;
    // Flushes and closes.
    void close();

  private:
    void write(const char* data, size_t size);

    NativeFile file_ = no_file;
    size_t used_ = 0;
    uint64_t last_write_ns_ = 0;
    uint64_t last_record_ns_ = 0;
    bool timed_ = false; // a record has come since opening
    char buffer_[buffer_size];
};

} // namespace sonar
