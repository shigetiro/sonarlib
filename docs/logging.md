# Logging and crash reports

The library logs what it does through `sonar/log.h`, and a port logs through the same calls. Each record has a level
and a module, and goes to the console, a log file for the run and any sinks the port adds. A crash writes a report
beside the log file.

## Levels and modules

The levels run from `SL_LOG_TRACE` and `SL_LOG_DEBUG` through `SL_LOG_INFO`, the default, to `SL_LOG_WARN`,
`SL_LOG_ERROR` and `SL_LOG_FATAL`. A module is a short name for where a record comes from: the library uses names such
as `render`, `os` and `settings`, and a port picks its own, such as `port` or `game`. Each module writes records at or
above its level.

```c
sl_log_set_level(NULL, SL_LOG_WARN);        /* the default for every module */
sl_log_set_level("render", SL_LOG_DEBUG);   /* one module's own */
sl_log_set_level("render", SL_LOG_DEFAULT); /* back to the default */
```

`sl_init_desc.log_level` sets the default from the start.

## Writing records

```c
SL_INFO("port", "loaded stage %s", stage_name);
SL_WARN("port", "save %d is from a newer version; skipped", slot);
SL_LOG(SL_LOG_ERROR, "port", "no disc package at %s", path);
```

The macros format with `printf`'s rules, and only when the module's level lets the record through, so a disabled
record costs one level check. They evaluate `level` and `module` twice. Every call is safe on any thread. The console
writes each record to `stderr` as one line, with the seconds since the first log call, the level and the module:

```text
[   1.234] info  render: ...
```

A port that links the Dolphin SDK kit keeps the game's `OSReport` and `OSPanic` calls. `OSReport` writes whole lines
at `SL_LOG_INFO` in the `os` module, holding text without a newline until the rest of its line comes. `OSPanic` logs
an error with its file and line, flushes the log file and aborts, and the crash handler reports the abort.

A sink is a function that receives every record, for a port's own console or a debugger's output:

```c
static void to_debugger(void* user, const sl_log_record* record) {
    if (record->level >= SL_LOG_WARN)
        port_debugger_print(record->module ? record->module : "-", record->message);
}

sl_log_sink sink;
sl_log_add_sink(to_debugger, NULL, &sink);
```

A sink runs on the thread that writes the record, under the log lock, so it must not log, change levels, or add or
remove sinks.

## The log file

Each run writes one log file, named `log-` with the UTC date and time and the process ID. With `sl_init_desc.log_dir`
NULL it goes to `user:logs` in the player's data directory and opens with the file system; with a host directory it
opens at `sl_init`. Either way the file begins with the last records kept in memory, so it also holds what was logged
before it opened. Opening a log file deletes the oldest beyond `sl_init_desc.log_files_kept`, five by default.
`sl_log_file_path` gives the open file's host path.

Logging never allocates: records collect in a fixed buffer. A record at `SL_LOG_WARN` or above is written at once, and
the rest when the buffer fills, when a record comes a second or more after the last write, or at `sl_log_flush`,
shutdown or a crash. A written record survives the process dying.

## Crash reports

From `sl_init` to `sl_shutdown` the library catches crashes: on Linux and macOS `SIGSEGV`, `SIGBUS`, `SIGILL`, `SIGFPE`
and `SIGABRT`, on Windows an unhandled exception or `abort`. It writes a report named after the log file, `crash-` and
the same date with `.txt`, beside it; on Windows a minidump goes beside them too. Without a log file the report goes
to `stderr`. Old reports are pruned to `sl_init_desc.crash_reports_kept`.

The report holds the cause and faulting address, the app's name and versions from `sl_init_desc`, the crashed
thread's stack, the log tail, every registered setting's value in effect with `# override` after one set from the
command line, and the port's own lines. After the report the crash goes on as it would have without the handler: the
handler installed before `sl_init` runs, or the system's default action, which writes a core dump where the host is
set up to.

A stack overflow is reported only on the thread that called `sl_init` and on game threads, which on Linux and macOS
have an alternate signal stack for it. On other threads it ends the process without a report.

### The stack

On Linux with glibc the handler names each frame in the executable from its own symbol table, read from
`/proc/self/exe`, so static functions are named and the executable need not export its symbols. Names are mangled;
`c++filt` reads them, and the function's address from `nm` plus the offset is what `addr2line` takes. A stripped
executable gives offsets instead, and frames in other modules are named only where the module exports the function.
After a call through a null or wild pointer the stack has a line saying there is no code at that address, then goes
on from the caller's return address. macOS names frames as `backtrace_symbols_fd` does, and Windows uses the debug
help library.

### The port's lines

`sl_init_desc.crash_fn` adds the port's own lines to the report, such as the stage and what the game was doing. It is
called once, after the rest of the report is written:

```c
static char crash_stage[32] = "boot"; /* the game copies the stage's name here as it loads one */

static void port_crash_lines(void* user, const sl_crash_info* info) {
    info->write(info->writer, "stage: ");
    info->write(info->writer, crash_stage);
    info->write(info->writer, "\n");
}

sl_init_desc desc = {SL_SIZE(sl_init_desc)};
desc.crash_fn = port_crash_lines;
```

On Linux and macOS it runs in the signal handler on the crashed thread's small alternate stack. It may make only
async-signal-safe calls besides `info->write`: no allocation, no locks, no `stdio` and no logging, and only a few KiB
of locals. Format text ahead of time, as the example's stage name is. A crash inside it ends the report there.

## Turning them off

`SL_INIT_NO_LOG_FILE` in `sl_init_desc.flags` writes no log file; the console, the sinks and the tail still work, and a
crash report goes to `stderr`. `SL_INIT_NO_CRASH_HANDLER` installs no crash handler, for a port with a crash reporter of
its own, so the two do not race for the same signals.

The crash tests run on Linux with glibc on x86-64, with sonarlib linked statically. The stack on i386 and AArch64, in
a static executable or with sonarlib as a shared library, and the macOS and Windows handlers and minidumps are not
tested.
