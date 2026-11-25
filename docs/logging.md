# Logging and crash reports

The library logs what it does through `sonar/log.h`, and a port logs through the same calls. Each record has a level
and a module, and goes to the console, to a log file for the run and to any sinks the port adds. When the program
crashes, the library writes a crash report beside the log file with the stack, the last log lines and the settings in
effect, and the port may add its own lines. This page covers levels and modules, the log file, crash reports and how
to turn each off.

## Levels and modules

| Level | Use |
|---|---|
| `SL_LOG_TRACE` | the finest detail |
| `SL_LOG_DEBUG` | detail for debugging |
| `SL_LOG_INFO` | what the library and the port do; the default level |
| `SL_LOG_WARN` | a problem the program goes on past |
| `SL_LOG_ERROR` | a call or an operation failed |
| `SL_LOG_FATAL` | the process is ending, as on a failed assertion |
| `SL_LOG_OFF` | as a module's level, writes nothing |

A module is a short name for where a record comes from: the library uses names such as `render`, `os` and
`settings`, and a port picks its own, such as `port` or `game`. Each module writes records at or above its level.

```c
sl_log_set_level(NULL, SL_LOG_WARN);        /* the default for every module */
sl_log_set_level("render", SL_LOG_DEBUG);   /* one module's own */
sl_log_set_level("render", SL_LOG_DEFAULT); /* back to the default */
```

`sl_init_desc.log_level` sets the default from the start. Up to 64 modules have a level of their own, each name at
most 31 bytes. `sl_log_get_level` reads a module's level, and `sl_log_is_enabled` says whether a record would be
written. All three may be called from any thread.

## Writing records

```c
SL_INFO("port", "loaded stage %s", stage_name);
SL_WARN("port", "save %d is from a newer version; skipped", slot);
SL_LOG(SL_LOG_ERROR, "port", "no disc package at %s", path);
```

`SL_TRACE`, `SL_DEBUG`, `SL_INFO`, `SL_WARN` and `SL_ERROR` are `SL_LOG` at their level. They format with `printf`'s
rules, and only when the module's level lets the record through, so a disabled record costs one `sl_log_is_enabled`
call. The macros evaluate `level` and `module` twice. A message is cut at 1023 bytes and loses its trailing newlines.
`sl_log_write` and `sl_log_writev` write a record whatever the levels, for code that checks `sl_log_is_enabled`
itself or forwards another logger. Every call is safe on any thread.

The console writes each record to `stderr`, one line each:

```text
[   1.234] info  render: ...
```

The time is seconds since the first log call, then the level, the module, or `-` without one, and the message. The log
file and the log tail hold the same lines. `sl_log_set_console(0)` turns the console off.

### The SDK's report calls

A port that links the Dolphin SDK glue keeps the game's `OSReport` and `OSPanic` calls as they are. `OSReport` writes
whole lines to the log at `SL_LOG_INFO` in the `os` module: text without a newline waits for the rest of its line.
`OSPanic` logs an error with its file and line, flushes the log file and aborts, and the crash handler reports the
abort. [Kits and formats](kits-and-formats.md) covers the glue.

### Sinks

A sink is a function that receives every record written, such as for a port's own console or a debugger's output.

```c
static void to_debugger(void* user, const sl_log_record* record) {
    (void)user;
    if (record->level >= SL_LOG_WARN)
        port_debugger_print(record->module ? record->module : "-", record->message);
}

sl_log_sink sink;
sl_log_add_sink(to_debugger, NULL, &sink);
```

`sl_log_record` holds the level, the module, the message, the source file and line, the time and an opaque thread
number. A sink runs on the thread that writes the record, under the log lock, so it must not log, read or set levels,
or add or remove sinks. Up to `SL_LOG_MAX_SINKS` (8) sinks exist at once besides the console, and from `sl_init` to
`sl_shutdown` the library's log tail and log file take one of them. `sl_log_remove_sink` removes a sink; once it
returns, the sink is not called again.

## The log file

From `sl_init` to `sl_shutdown`, the library keeps its last `SL_LOG_TAIL_RECORDS` (128) records in memory, each line
cut at 255 bytes. This log tail goes into crash reports, and each log file begins with it, so a log file also holds
the records from before it opened.

Each run writes one log file, `log-` followed by the UTC date and time and the process ID, such as
`log-20260131-142512-48211.log`. Where it goes depends on `sl_init_desc.log_dir`:

| `log_dir` | The log file is in | Open |
|---|---|---|
| `NULL` | `user:logs`, the `logs` directory in the player's data directory | while the file system has the user directories mounted, from `sl_fs_init` to `sl_fs_shutdown` |
| a host directory, UTF-8 | that directory, made where it is missing | from `sl_init` to `sl_shutdown` |

A port that wants records from before the file system starts in the file needs nothing: the file begins with the
tail. [Files and saves](files-and-saves.md) covers the user directories. `sl_log_file_path` gives the open file's host
path, or `SL_ERROR_NOT_FOUND` while none is open.

Opening a log file deletes the oldest ones beyond `sl_init_desc.log_files_kept`, this run's included. It is
`SL_LOG_FILES_KEPT` (5) when the field is 0.

Records collect in a fixed buffer, so logging never allocates. They are written to the file:

- at once for a record at `SL_LOG_WARN` or above;
- when the buffer fills, or a record comes a second or more after the last write;
- by `sl_log_flush`, `sl_fs_shutdown`, `sl_shutdown` and the crash handler.

A write hands the data to the operating system, which keeps it when the process dies. Only a power loss or an
operating system crash loses records already written.

## Crash reports

From `sl_init` to `sl_shutdown` the library installs a crash handler. A crash is one of these:

| Host | Crash |
|---|---|
| Linux, macOS | `SIGSEGV`, `SIGBUS`, `SIGILL`, `SIGFPE`, or `SIGABRT` from `abort` and failed assertions |
| Windows | an unhandled exception, or `abort` |

While a log file is open, the handler writes the report beside it, named after it: `crash-20260131-142512-48211.txt`
beside `log-20260131-142512-48211.log`. On Windows a minidump for a debugger, `crash-20260131-142512-48211.dmp`, goes
beside them. Without a log file the report goes to `stderr`. After a report written to a file, `stderr` gets one line
naming its path. With `log_dir`, a crash before the file system starts still gets a report file.

A report looks like this:

```text
sonarlib crash report

cause: SIGSEGV (invalid memory access), signal 11, address 0x10
app: My port
port version: 1.2.0
package version: 3
sonarlib version: 0.1.0
process: 48211
time: 2026-01-31 14:25:40 UTC
log file: .../example/myport/logs/log-20260131-142512-48211.log

stack:
...

log tail:
[  28.004] info  port: loaded stage forest
...

settings in effect:
sonar.audio.volume = 80
sonar.video.mode = "borderless" # override
...

port:
stage: forest
```

| Section | Holds |
|---|---|
| the header | the cause and faulting address, the app's name and versions from `sl_init_desc`, the process, the time and the log file's path; on Windows the exception's name and code, and the minidump's path |
| `stack:` | the crashed thread's stack: from `backtrace` on Linux with glibc and on macOS, with the handler's own frames first, and from the debug help library with symbols on Windows; a host without either says so |
| `log tail:` | the last 128 records |
| `settings in effect:` | every registered setting's value in effect, with `# override` after one set by `sl_settings_override`, as from the command line |
| `port:` | the port's own lines, when it gave a crash function |

Opening a log file also deletes old crash reports, keeping the newest `sl_init_desc.crash_reports_kept` minus one, so
that with this run's report there are at most that many. Minidumps are kept the same way. It is
`SL_LOG_CRASH_REPORTS_KEPT` (5) when the field is 0.

After the report, the crash goes on as it would have without the handler: the handler installed before `sl_init`
runs, or the operating system's default action, which writes a core dump where the host is set up to. A second crash
while a report is written goes straight on without one.

A stack overflow is reported only on the thread that called `sl_init` and on game threads
([Threads, time and memory](threads-and-memory.md)), which on Linux and macOS have an alternate signal stack for it.
On other threads it ends the process without a report. The handler reads the log tail and the settings without
locks, so a report written while another thread logs may mix two records.

### The port's lines

`sl_init_desc.crash_fn` adds the port's own lines to the report's `port:` section: the stage, the build, what the
game was doing. It is called once, after the report's other sections are written, and the crash goes on when it
returns.

```c
static char crash_stage[32] = "boot"; /* the game copies the stage's name here as it loads one */

static void port_crash_lines(void* user, const sl_crash_info* info) {
    (void)user;
    info->write(info->writer, "stage: ");
    info->write(info->writer, crash_stage);
    info->write(info->writer, "\n");
}

sl_init_desc desc = {SL_SIZE(sl_init_desc)};
desc.app_name = "My port";
desc.port_version = "1.2.0";
desc.crash_fn = port_crash_lines;
desc.crash_user = NULL;
if (sl_init(&desc) != SL_OK)
    return 1;
```

`sl_crash_info` gives the cause as the report names it, the faulting address or `NULL`, this run's log file path or
`NULL`, and `write`, which adds text to the report as it is. The report gains a final newline where the port's text
has none.

The crash function runs inside the crash handler, so it must be careful:

- On Linux and macOS it runs in the signal handler, on the crashed thread's small alternate stack. It may make only
  async-signal-safe calls besides `info->write`: no allocation, locks, `stdio` or logging. Keep its locals to a few
  KiB, and format text ahead of time, as the example's stage name is.
- On Windows it runs on a thread of the handler's while the crashed thread waits.
- A crash inside it ends the report there, its lines perhaps cut short. On Windows that crash also leaves no
  minidump.

## Turning them off

| `sl_init_desc.flags` | Effect |
|---|---|
| `SL_INIT_NO_LOG_FILE` | no log file, in `user:logs` or in `log_dir`; the console, the sinks and the log tail still work |
| `SL_INIT_NO_CRASH_HANDLER` | no crash handler, so no report, and `crash_fn` is never called |

Without a log file, a crash report goes to `stderr`. A port with its own crash reporter sets
`SL_INIT_NO_CRASH_HANDLER`, so the two do not race for the same signals.

## What is not tested

The crash tests run on Linux. The macOS and Windows handlers, the Windows stack walk and minidumps are not tested.
