// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   sonarlib: the native runtime for source ports of decompiled console games. Library lifetime, versions and
   results; each core module has its own header beside this one. */
#ifndef SONAR_SONAR_H
#define SONAR_SONAR_H

#include <sonar/alloc.h>
#include <sonar/config.h>
#include <sonar/log.h>
#include <sonar/result.h>
#include <sonar/version.h>

SL_EXTERN_C_BEGIN

/** @name sl_init_desc.flags */
/** @{ */
#define SL_INIT_NO_LOG_FILE 0x1u      /**< write no log file, neither in log_dir nor under user:logs (log.h) */
#define SL_INIT_NO_CRASH_HANDLER 0x2u /**< install no crash handler (log.h) */
/** @} */

/** How sl_init starts the library. A zeroed field means its documented default. */
typedef struct sl_init_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_init_desc); /**< in C: SL_SIZE(sl_init_desc) */
    /** The allocator for every library allocation; NULL uses the system allocator. */
    const sl_allocator* allocator;
    /** Shown in logs, crash reports and the overlay, and given to the platform as the program's name, which the
        desktop may show, as for its audio streams; NULL means "sonarlib". The user directory takes its name from
        sl_fs_desc.app_name (fs.h) instead. Copied, up to 63 bytes. */
    const char* app_name;
    /** Level for every log module without one of its own; SL_LOG_DEFAULT means SL_LOG_INFO. */
    sl_log_level log_level;
    /** The port's version, for logs and crash reports; NULL means unknown. Copied, up to 63 bytes. */
    const char* port_version;
    /** The version of the packages the port's importer wrote, for logs and crash reports; NULL means unknown. Copied,
        up to 63 bytes. */
    const char* package_version;
    /** SL_INIT_* flags; another bit fails sl_init with SL_ERROR_INVALID_ARGUMENT. */
    uint32_t flags;
    /** The game's ID, as its disc gives it: six characters for a GameCube disc ("GAFE01"). Texture packs are found by
        it (sonar.video.texture_packs, window.h). Copied; NULL means none, and no pack is used, as for an ID that is
        not 1 to 15 ASCII letters and digits, which sl_init logs. */
    const char* game_id;
    /** The program's desktop ID, a reverse-domain name such as "org.example.Game": the Wayland app ID and the X11
        window class, by which the desktop matches its windows to a desktop entry, its icon and its settings. It is
        also the name a desktop entry for the program should have. Given to the platform with port_version; NULL means
        none, as for a name that is not two or more dot-separated parts of ASCII letters, digits, '_' and '-', none
        empty or starting with a digit, 255 bytes at most, which sl_init logs. */
    const char* app_id;
    /** The host directory, UTF-8, for the log files and crash reports (log.h), made where it is missing: the log file
        opens there at sl_init, before the file system starts, and closes at sl_shutdown. NULL means "logs" in the user
        data directory while the file system has it mounted, as does a path too long for the host, which sl_init
        logs. Copied. */
    const char* log_dir;
    /** Log files kept there, this run's included; 0 means SL_LOG_FILES_KEPT. */
    uint32_t log_files_kept;
    /** Crash reports kept there, the next one included, and minidumps likewise; 0 means SL_LOG_CRASH_REPORTS_KEPT. */
    uint32_t crash_reports_kept;
    /** Adds the port's own lines to a crash report (log.h, sl_crash_fn), called with crash_user; NULL adds none. Never
        called under SL_INIT_NO_CRASH_HANDLER. */
    sl_crash_fn crash_fn;
    void* crash_user; /**< passed to crash_fn as its first argument */
} sl_init_desc;

/** Starts the library, with the log tail, the crash handler and, once the user directories are mounted, the log
    file (log.h). NULL means every default. SL_ERROR_VERSION_MISMATCH when the caller's headers are not compatible
    with the library: another major version, another minor before 1.0, or a newer minor from 1.0;
    SL_ERROR_INVALID_ARGUMENT for an unknown flag or a struct_size it cannot read; SL_ERROR_ALREADY_INITIALIZED while
    it is running. Main thread. */
#define sl_init(desc) sl_init_versioned((desc), SL_VERSION)
/** sl_init with the version of the caller's headers given explicitly, SL_VERSION, for callers that cannot use the
    macro, such as another language's bindings. Returns what sl_init does. Main thread. */
SL_API sl_result sl_init_versioned(const sl_init_desc* desc, uint32_t header_version);
/** Stops the library and every module still running, as each one's own shutdown does. A port releases its objects
    first; a module's shutdown frees only what it says it frees, such as the render module's resources. Main thread,
    not a game thread. */
SL_API void sl_shutdown(void);
/** Nonzero between sl_init and sl_shutdown. Any thread. */
SL_API int sl_is_initialized(void);

/** The running library's version, SL_VERSION as it was built, which may differ from the caller's headers'. Any
    thread. */
SL_API uint32_t sl_get_version(void);
/** The running library's version as text, SL_VERSION_STRING as it was built: "major.minor.patch". Never NULL. Any
    thread. */
SL_API const char* sl_get_version_string(void);
/** A short English description of `result`, never NULL: "unknown result" for a value sl_result does not name. Any
    thread. */
SL_API const char* sl_result_string(sl_result result);

SL_EXTERN_C_END

#endif
