// SPDX-License-Identifier: GPL-3.0-or-later
/* Structured logging with per-module levels. */
#ifndef SONAR_BASE_LOG_H
#define SONAR_BASE_LOG_H

#include <sonar/base/config.h>

#include <stdarg.h>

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
SL_API int sl_log_enabled(const char* module, sl_log_level level);

/* Any thread. Returns SL_LOG_MAX_SINKS when full. */
SL_API int sl_log_add_sink(sl_log_sink_fn sink, void* user);
SL_API void sl_log_remove_sink(int index);
/* Turns the default stderr sink on or off. */
SL_API void sl_log_console(int enabled);

/* Any thread. */
SL_API void sl_log_write(sl_log_level level, const char* module, const char* file, int line, const char* format, ...)
    SL_PRINTF_LIKE(5, 6);
SL_API void sl_log_writev(sl_log_level level, const char* module, const char* file, int line, const char* format,
                          va_list args);

SL_EXTERN_C_END

#define SL_LOG(level, module, ...)                                                                                     \
    do {                                                                                                               \
        if (sl_log_enabled((module), (level)))                                                                         \
            sl_log_write((level), (module), __FILE__, __LINE__, __VA_ARGS__);                                          \
    } while (0)

#define SL_TRACE(module, ...) SL_LOG(SL_LOG_TRACE, module, __VA_ARGS__)
#define SL_DEBUGLOG(module, ...) SL_LOG(SL_LOG_DEBUG, module, __VA_ARGS__)
#define SL_INFO(module, ...) SL_LOG(SL_LOG_INFO, module, __VA_ARGS__)
#define SL_WARN(module, ...) SL_LOG(SL_LOG_WARN, module, __VA_ARGS__)
#define SL_ERROR(module, ...) SL_LOG(SL_LOG_ERROR, module, __VA_ARGS__)

#endif
