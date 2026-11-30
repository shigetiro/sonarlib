// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Logging: records with per-module levels, sinks that receive them, and the log files and crash reports the library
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
   Linux and macOS, and an unhandled exception or abort on Windows. On Linux with glibc the stack names the
   executable's functions, static ones too, from the symbol table of the executable's file, which a port keeps (does
   not strip) to have its frames named; exported symbols are not needed. The report goes beside the log file,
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

/** A record's severity, and the least severity a module writes. Zero is "the default" in descriptors, so a zeroed
    field never turns logging off. */
typedef enum sl_log_level {
    SL_LOG_DEFAULT = 0, /**< In a descriptor or sl_log_set_level: the default level. Not a record's level. */
    SL_LOG_TRACE = 1,   /**< The finest detail. */
    SL_LOG_DEBUG = 2,   /**< Detail for debugging. */
    SL_LOG_INFO = 3,    /**< What the library and the port do; the default level. */
    SL_LOG_WARN = 4,    /**< A problem the program goes on past. From here up the log file is written at once. */
    SL_LOG_ERROR = 5,   /**< A call or an operation failed. */
    SL_LOG_FATAL = 6,   /**< The process is ending, as on a failed assertion. */
    SL_LOG_OFF = 7      /**< As a level, writes nothing; no record is written at it. */
} sl_log_level;

/** A record the library owns, given to sinks by const pointer: it may gain fields at its end. */
typedef struct sl_log_record {
    sl_log_level level;  /**< the level it was written at */
    const char* module;  /**< "render", "os", "kit.jsys", a port's own name; NULL where the writer gave none */
    const char* message; /**< formatted, no trailing newline */
    const char* file;    /**< the writer's source file, as the SL_LOG macros give `__FILE__` */
    int line;            /**< the line in file */
    uint64_t time_ns;    /**< monotonic, since the first log call */
    uint64_t thread_id;  /**< the writing thread, as an opaque number the same for each of its records */
} sl_log_record;

/** Receives each record written: from the SL_LOG macros those at or above their module's level, and every
    sl_log_write. Called on the logging thread, under the log lock, so a sink must not log, read or set levels, or add
    or remove sinks. */
typedef void (*sl_log_sink_fn)(void* user, const sl_log_record* record);

/** Up to this many sinks at once, besides the console (sl_log_set_console). From sl_init to sl_shutdown the
    library's log tail and log file take one. */
#define SL_LOG_MAX_SINKS 8

/** Sets the level for one module, or the default for every module without its own when module is NULL.
    SL_LOG_DEFAULT removes a module's own level, or restores SL_LOG_INFO as the default. Up to 64 modules have a level
    of their own, and a module's name is at most 31 bytes: a further module, or a longer name, gets none. Any thread. */
SL_API void sl_log_set_level(const char* module, sl_log_level level);
/** The level `module` writes at: its own, or the default when it has none or module is NULL. Never SL_LOG_DEFAULT.
    Any thread. */
SL_API sl_log_level sl_log_get_level(const char* module);
/** Nonzero when a record at `level` from `module` (NULL for the default) is written: level is at or above
    sl_log_get_level(module) and below SL_LOG_OFF. The SL_LOG macros ask it before they format. Any thread. */
SL_API int sl_log_is_enabled(const char* module, sl_log_level level);

/** A log sink: sl_log_add_sink adds one and sl_log_remove_sink removes it. A zero id names none. */
typedef struct sl_log_sink {
    uint32_t id; /**< the sink's number, never reused while the process runs; 0 for none */
} sl_log_sink;

/** Adds a sink, called from the next record on. SL_ERROR_INVALID_ARGUMENT for a NULL fn or out, SL_ERROR_BUSY when
    SL_LOG_MAX_SINKS are added. Any thread. */
SL_API sl_result sl_log_add_sink(sl_log_sink_fn fn, void* user, sl_log_sink* out);
/** Removes a sink; once this returns it is not called again. A removed or zero handle does nothing. Any thread. */
SL_API void sl_log_remove_sink(sl_log_sink sink);
/** Turns the console, which writes each record to stderr, on (nonzero) or off. It is on until this turns it off.
    Any thread. */
SL_API void sl_log_set_console(int enabled);

/** @name Writing records */
/** @{ */
/** Writes a record to the console and every sink, the log tail and log file among them, whatever the levels: the
    SL_LOG macros ask sl_log_is_enabled first. `format` and what follows it, or `args`, are formatted as by printf; the
    message is cut at 1023 bytes and loses its trailing newlines. `module` may be NULL, and `file` and `line` name the
    source of the call. Any thread. */
SL_API void sl_log_write(sl_log_level level, const char* module, const char* file, int line, const char* format, ...)
    SL_PRINTF_LIKE(5, 6);
SL_API void sl_log_writev(sl_log_level level, const char* module, const char* file, int line, const char* format,
                          va_list args);
/** @} */

/** Records the log tail keeps. */
#define SL_LOG_TAIL_RECORDS 128
/** Longest line the tail keeps per record, including the terminating NUL. */
#define SL_LOG_TAIL_LINE 256
/** Log files kept in the log directory, the current run's included, unless sl_init_desc.log_files_kept says. */
#define SL_LOG_FILES_KEPT 5
/** Crash reports kept in the log directory, the next one included, and minidumps likewise, unless
    sl_init_desc.crash_reports_kept says. */
#define SL_LOG_CRASH_REPORTS_KEPT 5

/** What a crash hook is told of the crash, and the report it adds to. The library's, given by const pointer: it may
    gain fields at its end. */
typedef struct sl_crash_info {
    const char* cause;    /**< as the report's cause line names it: "SIGSEGV (invalid memory access)" */
    const void* address;  /**< the faulting address, or NULL where there is none */
    const char* log_path; /**< this run's log file, or NULL for none */
    /** Adds text to the report's "port" section as it is: the lines' newlines are the hook's. */
    void (*write)(void* writer, const char* text);
    void* writer; /**< the first argument to write */
} sl_crash_info;

/** Adds the port's own lines to a crash report: the stage, the build, what the game was doing. It is called once,
    after the report's own sections are written out, and the crash goes on when it returns. It runs in the crash
    handler: on POSIX hosts in the signal handler, on the crashed thread's small alternate signal stack, so it may
    make only async-signal-safe calls besides info->write (no allocation, locks, stdio or logging) and should keep
    its locals to a few KiB; on Windows on a thread of the handler's while the crashed thread waits. A crash inside it
    ends the report, the hook's lines perhaps cut short, and on Windows leaves no minidump. */
typedef void (*sl_crash_fn)(void* user, const sl_crash_info* info);

/** Writes the records the log file's buffer holds. Any thread. */
SL_API void sl_log_flush(void);

/** Writes the host path of this run's log file, NUL-terminated, into `buffer`. The path's length without the NUL
    goes to *length when length is not NULL, also when the buffer is NULL or too small (SL_ERROR_INVALID_ARGUMENT).
    SL_ERROR_NOT_FOUND while no log file is open. Any thread. */
SL_API sl_result sl_log_file_path(char* buffer, size_t capacity, size_t* length);

SL_EXTERN_C_END

/** Writes a record at `level` from `module` with sl_log_write, the calling file and line, and the format and values
    that follow, when sl_log_is_enabled lets it through. `level` and `module` are evaluated twice, the rest only for a
    record that is written. Any thread. */
#define SL_LOG(level, module, ...)                                                                                     \
    do {                                                                                                               \
        if (sl_log_is_enabled((module), (level)))                                                                      \
            sl_log_write((level), (module), __FILE__, __LINE__, __VA_ARGS__);                                          \
    } while (0)

/** @name Logging at one level */
/** @{ */
/** SL_LOG at the level each names: SL_LOG_TRACE, SL_LOG_DEBUG, SL_LOG_INFO, SL_LOG_WARN or SL_LOG_ERROR. Any thread. */
#define SL_TRACE(module, ...) SL_LOG(SL_LOG_TRACE, module, __VA_ARGS__)
#define SL_DEBUG(module, ...) SL_LOG(SL_LOG_DEBUG, module, __VA_ARGS__)
#define SL_INFO(module, ...) SL_LOG(SL_LOG_INFO, module, __VA_ARGS__)
#define SL_WARN(module, ...) SL_LOG(SL_LOG_WARN, module, __VA_ARGS__)
#define SL_ERROR(module, ...) SL_LOG(SL_LOG_ERROR, module, __VA_ARGS__)
/** @} */

#endif
