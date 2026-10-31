// Hooks for the runtime and the file system, implemented by log_api.cpp, which owns the library's one log tail,
// log file and crash handler (include/sonar/log.h).
#pragma once

#include <sonar/sonar.h>

namespace sonar {

// sl_init calls it first: starts the tail, installs the crash handler and opens the log file when the user
// directories are mounted already. Main thread.
void log_start(const sl_init_desc& desc);
// sl_fs_init calls it with the data directory once the user directories are mounted, and sl_fs_shutdown with
// nullptr before they go. Opens or closes the log file. Any thread, never while holding the log lock.
void log_user_dirs(const char* data_dir);
// sl_shutdown calls it last, after its final record: closes the log file and removes the crash handler. Main
// thread.
void log_shutdown();

} // namespace sonar
