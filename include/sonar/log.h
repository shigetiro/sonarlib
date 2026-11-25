// SPDX-License-Identifier: GPL-3.0-or-later
/* Log files and crash reports. Records, levels and sinks are base's (sonar/base/log.h); this adds where they are
   kept.

   Log tail. From sl_init to sl_shutdown the library keeps its last SL_LOG_TAIL_RECORDS records in memory, one line
   each as the console shows it, cut at SL_LOG_TAIL_LINE - 1 bytes. Crash reports include them.

   Log file. While the file system has the user directories mounted (fs.h), each run writes every record to
   "user:logs/log-<UTC date>-<time>-<process id>.log", one line per record. The file begins with the log tail, so
   records from before the file system started are in it too. Opening a log file deletes the oldest ones beyond
   SL_LOG_FILES_KEPT, this run's included. sl_fs_shutdown closes it; SL_INIT_NO_LOG_FILE turns it off.

   Flushing. Records collect in a fixed buffer, so logging never allocates, and are written to the file at once at
   SL_LOG_WARN and above; otherwise when the buffer fills or a record comes a second or more after the last write,
   and by sl_log_flush, sl_fs_shutdown, sl_shutdown and the crash handler. A write hands the data to the host,
   which keeps it when the process dies; only a power loss or a host crash loses it.

   Crash reports. From sl_init to sl_shutdown, unless SL_INIT_NO_CRASH_HANDLER, a crash writes a report: the cause,
   the versions from sl_init_desc, the stack, the log tail and the settings in effect. A crash is SIGSEGV, SIGBUS,
   SIGILL, SIGFPE or SIGABRT (abort and failed assertions) on Linux and macOS, and an unhandled exception or abort
   on Windows. The report goes to "user:logs/crash-<the log file's stamp>.txt" while a log file is open,
   otherwise to stderr; on Windows a minidump, "crash-<stamp>.dmp", goes beside it. Opening a log file
   also deletes the oldest reports and minidumps beyond SL_CRASH_REPORTS_KEPT - 1 of each, leaving room for this
   run's. Then the crash goes on as it would have without the handler: the handler that was installed before
   sl_init runs, or the host's default action, which writes a core dump where the host is set up to.

   A stack overflow is reported on the thread that called sl_init and on game threads (os.h), which have an
   alternate signal stack on POSIX hosts; on other threads it ends the process without a report. The handler reads
   the tail and the settings without locks, so a report written while another thread logs may mix two records. */
#ifndef SONAR_LOG_H
#define SONAR_LOG_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/* Records the log tail keeps. */
#define SL_LOG_TAIL_RECORDS 128
/* Longest line the tail keeps per record, including the terminating NUL. */
#define SL_LOG_TAIL_LINE 256
/* Log files kept in user:logs, the current run's included. */
#define SL_LOG_FILES_KEPT 5
/* Crash reports kept in user:logs, the next one included; minidumps likewise. */
#define SL_CRASH_REPORTS_KEPT 5

/* Writes the records the log file's buffer holds. Any thread. */
SL_API void sl_log_flush(void);

/* Writes the host path of this run's log file, NUL-terminated, into `buffer`. The path's length without the NUL
   goes to *length when length is not NULL, also when the buffer is too small (SL_ERROR_INVALID_ARGUMENT).
   SL_ERROR_NOT_FOUND while no log file is open. Any thread. */
SL_API sl_result sl_log_file_path(char* buffer, size_t capacity, size_t* length);

SL_EXTERN_C_END

#endif
