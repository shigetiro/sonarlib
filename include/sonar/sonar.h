// SPDX-License-Identifier: GPL-3.0-or-later
/* sonarlib: the native runtime for source ports of decompiled console games. Library lifetime, versions and
   results; each core module has its own header beside this one. */
#ifndef SONAR_SONAR_H
#define SONAR_SONAR_H

#include <sonar/base/alloc.h>
#include <sonar/base/config.h>
#include <sonar/base/log.h>
#include <sonar/base/result.h>

#define SL_API_VERSION_MAJOR 0
#define SL_API_VERSION_MINOR 1
#define SL_API_VERSION_PATCH 0
#define SL_API_VERSION ((SL_API_VERSION_MAJOR << 22) | (SL_API_VERSION_MINOR << 12) | SL_API_VERSION_PATCH)

SL_EXTERN_C_BEGIN

/* sl_init_desc.flags */
#define SL_INIT_NO_LOG_FILE 0x1u      /* write no log file under user:logs (log.h) */
#define SL_INIT_NO_CRASH_HANDLER 0x2u /* install no crash handler (log.h) */

/* A zeroed field means its documented default. */
typedef struct sl_init_desc {
    /* SL_API_VERSION of the headers the caller compiled against; 0 skips the check. */
    uint32_t api_version;
    /* The allocator for every library allocation; NULL uses the system allocator. */
    const sl_allocator* allocator;
    /* Shown in logs and used for the user directory; NULL means "sonarlib". */
    const char* app_name;
    /* Level for every log module without one of its own; SL_LOG_DEFAULT means SL_LOG_INFO. */
    sl_log_level log_level;
    /* The port's version and the version of the packages its importer wrote, for logs and crash reports; NULL means
       unknown. Copied, up to 63 bytes each. */
    const char* port_version;
    const char* package_version;
    /* SL_INIT_* */
    uint32_t flags;
    /* The game's ID, as its disc gives it: six characters for a GameCube disc ("GAFE01"). Texture packs are found by
       it (render.h, sl_render_set_texture_packs). Copied; NULL means none, and no pack is used, as for an ID that is
       not 1 to 15 ASCII letters and digits, which sl_init logs. */
    const char* game_id;
} sl_init_desc;

/* Starts the library, with the log tail, the crash handler and, once the user directories are mounted, the log
   file (log.h). NULL means every default. Main thread. */
SL_API sl_result sl_init(const sl_init_desc* desc);
/* Stops the library and every module still running, as each one's own shutdown does; every object must have been
   released. Main thread, not a game thread. */
SL_API void sl_shutdown(void);
/* Nonzero between sl_init and sl_shutdown. Any thread. */
SL_API int sl_is_initialized(void);

/* SL_API_VERSION of the compiled library. Any thread. */
SL_API uint32_t sl_api_version(void);
/* A short English description, never NULL. Any thread. */
SL_API const char* sl_result_string(sl_result result);

SL_EXTERN_C_END

#endif
