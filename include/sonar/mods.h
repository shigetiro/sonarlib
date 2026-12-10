// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Mod manager: discovers data mods under `user:mods` and user-added paths, reads optional `mod.toml` manifests,
   persists enable state and load order, mounts enabled `files/` (or `game/`) overlays onto the virtual `game:` mount,
   and feeds enabled `textures/` overlays into sonarlib's texture pack stack. */
#ifndef SONAR_MODS_H
#define SONAR_MODS_H

#include <sonar/config.h>
#include <sonar/result.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/** Longest mod id, including the terminating NUL. */
#define SL_MOD_ID_SIZE 64
/** Longest mod display name, including the terminating NUL. */
#define SL_MOD_NAME_SIZE 128
/** Longest mod description or path, including the terminating NUL. */
#define SL_MOD_TEXT_SIZE 256

/** Information about one discovered or user-added mod (sl_mods_list). */
typedef struct sl_mod_info {
    uint32_t struct_size SL_SIZE_INIT(sl_mod_info); /**< in C: SL_SIZE(sl_mod_info) */
    char id[SL_MOD_ID_SIZE];                        /**< unique identifier (folder name), NUL-terminated */
    char name[SL_MOD_NAME_SIZE];                    /**< display name from mod.toml or folder name */
    char version[32];                               /**< version string from mod.toml, or empty */
    char author[64];                                /**< author string from mod.toml, or empty */
    char description[SL_MOD_TEXT_SIZE];             /**< description from mod.toml, or empty */
    char path[SL_MOD_TEXT_SIZE];                    /**< virtual or host directory path */
    int32_t enabled;                                /**< nonzero while active */
    int32_t external;                               /**< nonzero when added from an external path */
    int32_t has_files;                              /**< nonzero when a files/ or game/ VFS overlay exists */
    int32_t has_textures;                           /**< nonzero when a textures/ replacement folder exists */
    uint32_t priority;                              /**< load order (0 is highest priority) */
} sl_mod_info;

/** Scans `user:mods` and persisted external mod paths, reads optional `mod.toml` manifests, applies persisted enable
    state and load order, mounts enabled file overlays onto `game:`, and refreshes texture packs if active.
    SL_ERROR_NOT_INITIALIZED before sl_init or sl_fs_init. Main thread. */
SL_API sl_result sl_mods_scan(void);
/** Writes up to `capacity` mods in priority order (0 = highest priority) into `out` and returns the total count;
    `out` may be NULL to count them. Main thread. */
SL_API uint32_t sl_mods_list(sl_mod_info* out, uint32_t capacity);
/** Registers an external mod directory (host path or `user:...` virtual path), enables it at the top of the load
    order, persists the path, and reloads overlays. SL_ERROR_INVALID_ARGUMENT for NULL/empty path or non-directory;
    SL_ERROR_NOT_INITIALIZED before sl_fs_init. Main thread. */
SL_API sl_result sl_mods_add(const char* path);
/** Removes an external mod by `id` and reloads overlays. Mods inside `user:mods` can be disabled instead.
    SL_ERROR_NOT_FOUND when no external mod has that id; SL_ERROR_INVALID_ARGUMENT for NULL/empty id. Main thread. */
SL_API sl_result sl_mods_remove(const char* id);
/** Enables (nonzero) or disables (zero) the mod named `id`, persists the change, and reloads active overlays.
    SL_ERROR_NOT_FOUND when no mod has that id; SL_ERROR_INVALID_ARGUMENT for NULL/empty id. Main thread. */
SL_API sl_result sl_mods_set_enabled(const char* id, int enabled);
/** Moves the mod named `id` in load order (`delta < 0` moves toward higher priority 0, `delta > 0` moves lower),
    persists the order, and reloads active overlays. SL_ERROR_NOT_FOUND when no mod has that id. Main thread. */
SL_API sl_result sl_mods_move(const char* id, int32_t delta);
/** Unmounts active mod VFS overlays and clears in-memory mod state; called automatically by sl_shutdown. Main thread.
 */
SL_API void sl_mods_shutdown(void);

SL_EXTERN_C_END

#endif
