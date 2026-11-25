// SPDX-License-Identifier: GPL-3.0-or-later
/* Logging: records with per-module levels, sinks that receive them, and the log files and crash reports the library
   keeps.

   Log tail. From sl_init to sl_shutdown the library keeps its last SL_LOG_TAIL_RECORDS records in memory, one line
   each as the console shows it, cut at SL_LOG_TAIL_LINE - 1 bytes. Crash reports include them.

   Log file. While the file system has the user directories mounted (fs.h), each run writes every record to
   "user:logs/log-<UTC date>-<time>-<process id>.log", one line per record; with sl_init_desc.log_dir, to that host
   directory instead, from sl_init to sl_shutdown. The file begins with the log tail, so records from before it
   opened are in it too. Opening a log file deletes the oldest ones beyond sl_init_desc.log_files_kept, this run's
   included. sl_fs_shutdown closes a file in user:logs, sl_shutdown one in log_dir; SL_INIT_NO_LOG_FILE turns it
   off.

   Flushing. Records collect in a fixed buffer, so logging never allocates, and are written to the file at once at
   SL_LOG_WARN and above; otherwise when the buffer fills or a record comes a second or more after the last write,
   and by sl_log_flush, sl_fs_shutdown, sl_shutdown and the crash handler. A write hands the data to the host,
   which keeps it when the process dies; only a power loss or a host crash loses it.

   Crash reports. From sl_init to sl_shutdown, unless SL_INIT_NO_CRASH_HANDLER, a crash writes a report: the cause,
   the versions from sl_init_desc, the stack, the log tail, the settings in effect and the port's own lines, from
   sl_init_desc.crash_fn. A crash is SIGSEGV, SIGBUS, SIGILL, SIGFPE or SIGABRT (abort and failed assertions) on
   Linux and macOS, and an unhandled exception or abort on Windows. The report goes beside the log file,
   "crash-<the log file's stamp>.txt", while one is open, otherwise to stderr; on Windows a minidump,
   "crash-<stamp>.dmp", goes beside it. Opening a log file also deletes the oldest reports and minidumps beyond
   sl_init_desc.crash_reports_kept - 1 of each, leaving room for this run's. Then the crash goes on as it would
   have without the handler: the handler that was installed before sl_init runs, or the host's default action,
   which writes a core dump where the host is set up to.

   A stack overflow is reported on the thread that called sl_init and on game threads (os.h), which have an
   alternate signal stack on POSIX hosts; on other threads it ends the process without a report. The handler reads
   the tail and the settings without locks, so a report written while another thread logs may mix two records. */
#ifndef SONAR_LOG_H
#define SONAR_LOG_H

#include <sonar/config.h>
#include <sonar/result.h>

#include <stdarg.h>
#include <stddef.h>

SL_EXTERN_C_BEGIN

/* Zero is "the default" in descriptors, so a zeroed field never turns logging off. */
typedef enum sl_log_level {
    SL_LOG_DEFAULT = 0,
    SL_LOG_TRACE = 1,
    SL_LOG_DEBUG = 2,
    SL_LOG_INFO = 3,
    SL_LOG_WARN = 4,
    SL_LOG_ERROR = 5,
    SL_LOG_FATAL = 6,
    SL_LOG_OFF = 7
} sl_log_level;

/* A record the library owns, given to sinks by const pointer: it may gain fields at its end. */
typedef struct sl_log_record {
    sl_log_level level;
    const char* module;  /* "render", "os", "kit.jsys", a port's own name */
    const char* message; /* formatted, no trailing newline */
    const char* file;
    int line;
    uint64_t time_ns; /* monotonic, since the first log call */
    uint64_t thread_id;
} sl_log_record;

/* Receives every record at or above its module's level. Called on the logging thread, under the log lock, so a
   sink must not log. */
typedef void (*sl_log_sink_fn)(void* user, const sl_log_record* record);

/* Up to this many sinks at once; the console sink is installed by default. */
#define SL_LOG_MAX_SINKS 8

/* Any thread. Sets the level for one module, or the default for every module without its own when module is
   NULL. SL_LOG_DEFAULT removes a module's own level, or restores SL_LOG_INFO as the default. */
SL_API void sl_log_set_level(const char* module, sl_log_level level);
SL_API sl_log_level sl_log_get_level(const char* module);
SL_API int sl_log_is_enabled(const char* module, sl_log_level level);

/* A sink sl_log_add_sink added; id 0 names none. */
typedef struct sl_log_sink {
    uint32_t id;
} sl_log_sink;

/* Adds a sink, called from the next record on. SL_ERROR_INVALID_ARGUMENT for a NULL fn or out, SL_ERROR_BUSY when
   SL_LOG_MAX_SINKS are added. Any thread. */
SL_API sl_result sl_log_add_sink(sl_log_sink_fn fn, void* user, sl_log_sink* out);
/* Removes a sink; once this returns it is not called again. A removed or zero handle does nothing. Any thread. */
SL_API void sl_log_remove_sink(sl_log_sink sink);
/* Turns the default stderr sink on or off. */
SL_API void sl_log_set_console(int enabled);

/* Any thread. */
SL_API void sl_log_write(sl_log_level level, const char* module, const char* file, int line, const char* format, ...)
    SL_PRINTF_LIKE(5, 6);
SL_API void sl_log_writev(sl_log_level level, const char* module, const char* file, int line, const char* format,
                          va_list args);

/* Records the log tail keeps. */
#define SL_LOG_TAIL_RECORDS 128
/* Longest line the tail keeps per record, including the terminating NUL. */
#define SL_LOG_TAIL_LINE 256
/* Log files kept in the log directory, the current run's included, unless sl_init_desc.log_files_kept says. */
#define SL_LOG_FILES_KEPT 5
/* Crash reports kept in the log directory, the next one included, and minidumps likewise, unless
   sl_init_desc.crash_reports_kept says. */
#define SL_LOG_CRASH_REPORTS_KEPT 5

/* What a crash hook is told of the crash, and the report it adds to. The library's, given by const pointer: it may
   gain fields at its end. */
typedef struct sl_crash_info {
    const char* cause;    /* as the report's cause line names it: "SIGSEGV (invalid memory access)" */
    const void* address;  /* the faulting address, or NULL where there is none */
    const char* log_path; /* this run's log file, or NULL for none */
    /* Adds text to the report's "port" section as it is: the lines' newlines are the hook's. */
    void (*write)(void* writer, const char* text);
    void* writer;
} sl_crash_info;

/* Adds the port's own lines to a crash report: the stage, the build, what the game was doing. It is called once,
   after the report's own sections are written out, and the crash goes on when it returns. It runs in the crash
   handler: on POSIX hosts in the signal handler, on the crashed thread's small alternate signal stack, so it may
   make only async-signal-safe calls besides info->write (no allocation, locks, stdio or logging) and should keep
   its locals to a few KiB; on Windows on a thread of the handler's while the crashed thread waits. A crash inside it
   ends the report, the hook's lines perhaps cut short, and on Windows leaves no minidump. */
typedef void (*sl_crash_fn)(void* user, const sl_crash_info* info);

/* Writes the records the log file's buffer holds. Any thread. */
SL_API void sl_log_flush(void);

/* Writes the host path of this run's log file, NUL-terminated, into `buffer`. The path's length without the NUL
   goes to *length when length is not NULL, also when the buffer is too small (SL_ERROR_INVALID_ARGUMENT).
   SL_ERROR_NOT_FOUND while no log file is open. Any thread. */
SL_API sl_result sl_log_file_path(char* buffer, size_t capacity, size_t* length);

SL_EXTERN_C_END

#define SL_LOG(level, module, ...)                                                                                     \
    do {                                                                                                               \
        if (sl_log_is_enabled((module), (level)))                                                                      \
            sl_log_write((level), (module), __FILE__, __LINE__, __VA_ARGS__);                                          \
    } while (0)

#define SL_TRACE(module, ...) SL_LOG(SL_LOG_TRACE, module, __VA_ARGS__)
#define SL_DEBUG(module, ...) SL_LOG(SL_LOG_DEBUG, module, __VA_ARGS__)
#define SL_INFO(module, ...) SL_LOG(SL_LOG_INFO, module, __VA_ARGS__)
#define SL_WARN(module, ...) SL_LOG(SL_LOG_WARN, module, __VA_ARGS__)
#define SL_ERROR(module, ...) SL_LOG(SL_LOG_ERROR, module, __VA_ARGS__)

#endif
