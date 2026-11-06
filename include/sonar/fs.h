/* The file system (platform.md, Files and Saves): virtual mounts, synchronous and asynchronous reads, the
   player's user directories, and the save store.

   Virtual paths. A path is "<mount>:<path>", such as "game:stage/forest.pak" or "user:/settings.toml". Mount
   names are 1 to 31 characters of a-z, 0-9 and '_'. Both '/' and '\' separate components; empty components and
   "." are dropped, and ".." removes the component before it but never leaves the mount, so "game:../x" and
   "game:a/../../x" are rejected with SL_ERROR_INVALID_ARGUMENT. Components may not contain ':' or control
   characters. A normalized path is at most SL_FS_MAX_PATH - 1 bytes. Paths are UTF-8.

   Layers. Several mounts may share a name. Reads search them newest first, so a later mount layers over an
   earlier one (mods over game data); writes, removals and new directories go to the newest writable layer.

   Case. Console disc file systems look names up without regard to ASCII case. A mount made with
   SL_MOUNT_CASE_INSENSITIVE finds "Stage/Forest.PAK" as "stage/forest.pak" on a case-sensitive host: an exact
   match wins, otherwise each component matches the directory entry equal to it under ASCII case folding (the
   byte-wise smallest such name when there are several), and the result is cached per mount. Other mounts match
   names exactly as the host does.

   Asynchronous reads (platform.md, Reads; decisions.md D29). A read runs on the file system's I/O threads, but
   its completion is delivered only at a delivery point, never before sl_fs_read_async returns:

   - SL_READ_COMPLETE_TICK (the default): at the next tick boundary, when the runtime calls sl_fs_dispatch on the
     game thread.
   - SL_READ_COMPLETE_INTERRUPT: in interrupt context as soon as the data is in, when the runtime has installed
     an interrupt runner; otherwise, and always in deterministic mode, at the next tick boundary.

   Completions are delivered in submission order, whatever order the host finished the reads in, so the game
   sees the same sequence on every run. In deterministic mode a tick boundary waits for every read submitted
   before it, so a read always completes at the first boundary after its submission, and completion times come
   from virtual time. */
#ifndef SONAR_FS_H
#define SONAR_FS_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/* Longest virtual path, including the terminating NUL. */
#define SL_FS_MAX_PATH 1024

typedef struct sl_mount {
    uint32_t id;
} sl_mount;
typedef struct sl_file {
    uint32_t id;
} sl_file;
typedef struct sl_read {
    uint32_t id;
} sl_read;

/* ---- Lifetime ---- */

/* sl_fs_desc.flags */
#define SL_FS_INIT_NO_USER_MOUNT 0x1u /* do not create the user directories or mount user: and config: */

typedef struct sl_fs_desc {
    /* Directory names for the user directories (sl_fs_user_dir). org_name NULL means none: the app's directory
       sits directly under the platform's root. app_name NULL means "sonarlib". Neither may contain a path
       separator, ':' or "..". */
    const char* org_name;
    const char* app_name;
    /* A host directory that holds every user directory instead of the platform's location: portable installs
       and tests. NULL means the platform's location. */
    const char* user_root;
    /* Threads that run asynchronous reads; 0 means 2. */
    uint32_t io_threads;
    /* SL_FS_INIT_* */
    uint32_t flags;
} sl_fs_desc;

/* Starts the file system: I/O threads, and unless SL_FS_INIT_NO_USER_MOUNT, the user directories, created if
   missing, with user: mounted writable at the data directory and config: at the config directory. NULL means
   every default. Main thread. */
SL_API sl_result sl_fs_init(const sl_fs_desc* desc);
/* Stops the file system. Reads already running finish; completions not yet delivered are dropped. Files still
   open are closed and every mount is removed. sl_shutdown does this too, after it stops the CPU model. Main thread. */
SL_API void sl_fs_shutdown(void);

/* ---- User directories ---- */

typedef enum sl_user_dir {
    SL_USER_DIR_DATA = 0,   /* user: (Linux $XDG_DATA_HOME/<org>/<app>; Windows %APPDATA%\<org>\<app>;
                               macOS ~/Library/Application Support/<org>/<app>) */
    SL_USER_DIR_SAVES = 1,  /* user:saves, the save store's directory */
    SL_USER_DIR_CONFIG = 2, /* config:, the settings file (Linux $XDG_CONFIG_HOME/<org>/<app>; elsewhere the
                               data directory) */
    SL_USER_DIR_CACHE = 3   /* caches that may be deleted (Linux $XDG_CACHE_HOME/<org>/<app>; Windows
                               %LOCALAPPDATA%\<org>\<app>\cache; macOS ~/Library/Caches/<org>/<app>) */
} sl_user_dir;

/* Writes the host path of a user directory, NUL-terminated, into `buffer`. The path's length without the NUL
   goes to *length when length is not NULL, also when the buffer is too small (SL_ERROR_INVALID_ARGUMENT). The
   directory may not exist yet. Any thread, after sl_fs_init. */
SL_API sl_result sl_fs_user_dir(sl_user_dir which, char* buffer, size_t capacity, size_t* length);

/* ---- Mounts ---- */

/* sl_mount_desc.flags */
#define SL_MOUNT_WRITABLE 0x1u         /* files may be created, written and removed */
#define SL_MOUNT_CASE_INSENSITIVE 0x2u /* look names up without regard to ASCII case (see above) */
#define SL_MOUNT_CREATE 0x4u           /* create the host directory if it is missing */
#define SL_MOUNT_PACKAGE 0x8u          /* host_path names a package file (see sl_fs_mount) */

typedef struct sl_mount_desc {
    /* The mount's name, without the colon: "game", "disc", "user", "mods". */
    const char* name;
    /* The host directory the mount shows, or with SL_MOUNT_PACKAGE the package file. */
    const char* host_path;
    /* SL_MOUNT_* */
    uint32_t flags;
    /* Read only with SL_MOUNT_PACKAGE: the id and version of the importer the package must come from. */
    const char* importer;
    uint32_t importer_version;
} sl_mount_desc;

/* Mounts a host directory over `name`, layered above earlier mounts of the same name. Any thread.

   With SL_MOUNT_PACKAGE it mounts a package instead: the native data a port's importer writes from the player's
   disc (sonar/import.h; porting-model.md, Import), read in place. Its entries are files, and the prefixes of their
   paths directories. SL_MOUNT_WRITABLE or SL_MOUNT_CREATE with it, or an importer that is NULL or not 1 to 31
   characters of a-z, 0-9, '_', '-' and '.', is SL_ERROR_INVALID_ARGUMENT; a missing package, or a directory at
   host_path, is SL_ERROR_NOT_FOUND. A damaged package is SL_ERROR_IO. One from a newer format, from another importer
   id or version than the desc's, or for another ABI than the running build's (pointer and long sizes, byte order)
   is SL_ERROR_VERSION_MISMATCH. Each entry's data is checked against its hash at its first open, and a damaged
   entry is SL_ERROR_IO from that open on. Writes, removals, new directories and atomic writes are
   SL_ERROR_UNSUPPORTED. Disc images are a later backend behind the same call. */
SL_API sl_result sl_fs_mount(const sl_mount_desc* desc, sl_mount* out);
/* Removes a mount. SL_ERROR_BUSY while a file opened through it is open. Any thread. */
SL_API sl_result sl_fs_unmount(sl_mount mount);

/* ---- Files ---- */

/* sl_fs_open flags; 0 opens an existing file for reading. */
#define SL_OPEN_WRITE 0x1u /* create or truncate, in the newest writable layer; reads stay allowed */

typedef struct sl_file_info {
    uint64_t size;
    uint32_t is_directory;
} sl_file_info;

/* Opens a file. SL_ERROR_NOT_FOUND when no layer has it, SL_ERROR_INVALID_ARGUMENT when the path names a
   directory, SL_ERROR_UNSUPPORTED when writing to a name with no writable layer. Any thread. */
SL_API sl_result sl_fs_open(const char* path, uint32_t flags, sl_file* out);
/* Closes a file. SL_ERROR_BUSY while an asynchronous read of it has not finished. Any thread. */
SL_API sl_result sl_fs_close(sl_file file);
/* Reads up to `size` bytes at `offset`. Fewer bytes are read only at the end of the file; *bytes_read (when not
   NULL) receives the count. Positional, so threads may read one file at once. Any thread. */
SL_API sl_result sl_fs_read(sl_file file, uint64_t offset, void* buffer, size_t size, size_t* bytes_read);
/* Writes all `size` bytes at `offset`. Any thread, one writer at a time per file. */
SL_API sl_result sl_fs_write(sl_file file, uint64_t offset, const void* data, size_t size);
/* The file's size in bytes. Any thread. */
SL_API sl_result sl_fs_size(sl_file file, uint64_t* size);

/* Information about a file or directory in the newest layer that has it. Any thread. */
SL_API sl_result sl_fs_stat(const char* path, sl_file_info* info);
/* Removes a file from the newest writable layer. Any thread. */
SL_API sl_result sl_fs_remove(const char* path);
/* Creates a directory and its parents in the newest writable layer. Any thread. */
SL_API sl_result sl_fs_create_directory(const char* path);
/* Replaces a file's contents atomically: the data goes to a temporary file beside it, is flushed to the disk and
   renamed over the file, so a crash leaves either the old contents or the new. For settings and other small
   files; saves use the save store. Any thread. */
SL_API sl_result sl_fs_write_atomic(const char* path, const void* data, size_t size);

/* Called once per entry name, in byte-wise order, without duplicates across layers. Return nonzero to stop. */
typedef int (*sl_fs_list_fn)(void* user, const char* name, int is_directory);
/* Lists a directory across every layer. Any thread; fn must not call back into the file system. */
SL_API sl_result sl_fs_list(const char* path, sl_fs_list_fn fn, void* user);

/* ---- Asynchronous reads ---- */

typedef enum sl_read_context {
    SL_READ_COMPLETE_TICK = 0,     /* at the next tick boundary, on the game thread */
    SL_READ_COMPLETE_INTERRUPT = 1 /* in interrupt context (see above) */
} sl_read_context;

typedef struct sl_read_result {
    sl_read read;
    sl_result result;
    size_t bytes_read;
    /* Time-source nanoseconds at submission and at delivery; virtual time in deterministic mode. */
    uint64_t submit_time_ns;
    uint64_t complete_time_ns;
    void* user;
} sl_read_result;

/* Receives a completion at its delivery point. The read is released when the callback returns. */
typedef void (*sl_read_callback)(const sl_read_result* result);

typedef struct sl_read_desc {
    sl_file file;
    uint64_t offset;
    /* Receives the data; must stay valid until the completion is delivered. */
    void* buffer;
    size_t size;
    /* NULL: poll with sl_fs_read_poll and release with sl_fs_read_release. */
    sl_read_callback callback;
    void* user;
    sl_read_context context;
} sl_read_desc;

/* Queues a read. The completion is never delivered before this returns. Any thread. */
SL_API sl_result sl_fs_read_async(const sl_read_desc* desc, sl_read* out);
/* SL_OK and the result once the completion has been delivered; SL_ERROR_BUSY before. Any thread. */
SL_API sl_result sl_fs_read_poll(sl_read read, sl_read_result* result);
/* Releases a delivered read without a callback. SL_ERROR_BUSY before delivery. Any thread. */
SL_API sl_result sl_fs_read_release(sl_read read);
/* The tick boundary: delivers due completions in submission order, calling callbacks on this thread, and
   returns how many it delivered. Called by the runtime's tick clock, or by the port until that exists. Game
   thread. */
SL_API uint32_t sl_fs_dispatch(void);

/* ---- Save store (decisions.md D36) ----

   Each save is one file, "<name>.slsave", in the store's directory, holding the save's sections and metadata
   in sonarlib's save container (src/core/fs/save_format.hpp). A write goes to "<name>.slsave.tmp", is flushed to
   the disk and renamed over the save; the save it replaces becomes "<name>.slsave.1" and older backups move up
   to "<name>.slsave.<backups>". Loading takes the newest copy whose checksums hold, so a damaged save falls back
   to its newest good backup. A memory store keeps the same files in memory (deterministic mode and tests) and
   behaves the same way. */

typedef struct sl_save_store {
    uint32_t id;
} sl_save_store;
typedef struct sl_save {
    uint32_t id;
} sl_save;

/* A section's data being migrated; see sl_save_buffer_resize. */
typedef struct sl_save_buffer sl_save_buffer;

/* Upgrades one section from version `from_version` to from_version + 1: reads `data` and writes the new data
   through sl_save_buffer_resize(out, ...). Returns SL_OK, or an error that fails the load. */
typedef sl_result (*sl_save_migrate_fn)(void* user, const void* data, size_t size, sl_save_buffer* out);

typedef struct sl_save_migration {
    const char* section;
    uint32_t from_version;
    sl_save_migrate_fn migrate;
    void* user;
} sl_save_migration;

/* The version of a section the running build writes. Loading migrates older sections step by step and refuses
   newer ones (SL_ERROR_VERSION_MISMATCH). Sections without a schema load as stored. */
typedef struct sl_save_schema {
    const char* section;
    uint32_t version;
} sl_save_schema;

/* sl_save_store_desc.flags */
#define SL_SAVE_STORE_MEMORY 0x1u     /* keep saves in memory, never on the disk */
#define SL_SAVE_STORE_NO_BACKUPS 0x2u /* keep no backups */

#define SL_SAVE_MAX_BACKUPS 16
#define SL_SAVE_MAX_NAME 64    /* save names: 1 to 64 characters of a-z, 0-9, '_' and '-' */
#define SL_SAVE_MAX_SECTION 63 /* section ids: 1 to 63 characters of a-z, 0-9, '_', '-' and '.' */
#define SL_SAVE_MAX_SECTIONS 1024

typedef struct sl_save_store_desc {
    /* A directory on a writable mount; NULL means "user:saves". Created if missing. Unused by memory stores. */
    const char* path;
    /* SL_SAVE_STORE_* */
    uint32_t flags;
    /* Backups kept per save; 0 means 2, at most SL_SAVE_MAX_BACKUPS. */
    uint32_t backups;
    /* Copied; the strings need not outlive the call. */
    const sl_save_schema* schemas;
    uint32_t schema_count;
    const sl_save_migration* migrations;
    uint32_t migration_count;
} sl_save_store_desc;

typedef struct sl_save_section {
    /* "game" for the game's data, "port" for the port's additions, "mod.<id>" for a mod's. Ids starting with
       "sonar." are reserved. */
    const char* id;
    uint32_t version;
    const void* data;
    size_t size;
} sl_save_section;

typedef struct sl_save_metadata {
    const char* port_id; /* NULL means "" */
    const char* build;   /* NULL means "" */
    const char* const* mods;
    uint32_t mod_count;
    uint64_t play_time_ms;
    /* Wall-clock time of the save, chosen by the caller (virtual time in deterministic mode). */
    int64_t saved_at_unix_ms;
    /* An RGBA8 image for the save manager, rows top first; NULL or zero size means none. */
    const void* image_rgba8;
    uint32_t image_width;
    uint32_t image_height;
} sl_save_metadata;

typedef struct sl_save_write_desc {
    const char* name;
    sl_save_metadata metadata;
    const sl_save_section* sections;
    uint32_t section_count;
} sl_save_write_desc;

typedef struct sl_save_info {
    /* 0 when the save itself loaded, n when its n-th backup did because newer copies were damaged. */
    uint32_t source;
    /* Damaged copies skipped. */
    uint32_t damaged_copies;
    /* Sections that ran at least one migration. */
    uint32_t migrated_sections;
    /* Counts the save's writes. */
    uint64_t sequence;
} sl_save_info;

/* Opens a store. Any thread. */
SL_API sl_result sl_save_store_open(const sl_save_store_desc* desc, sl_save_store* out);
/* Closes a store; saves loaded from it stay valid. Any thread. */
SL_API void sl_save_store_close(sl_save_store store);

/* Writes a save atomically, keeping the copy it replaces as a backup when that copy is good. Calls on one store
   are serialized. Any thread. */
SL_API sl_result sl_save_write(sl_save_store store, const sl_save_write_desc* desc);
/* Loads the newest good copy of a save and migrates its sections. SL_ERROR_NOT_FOUND when there is none,
   SL_ERROR_IO when every copy is damaged, SL_ERROR_VERSION_MISMATCH when the save is from a newer build. info
   may be NULL. Any thread. */
SL_API sl_result sl_save_load(sl_save_store store, const char* name, sl_save* out, sl_save_info* info);
/* Removes a save with its backups. Any thread. */
SL_API sl_result sl_save_remove(sl_save_store store, const char* name);
/* Calls fn for each save name in byte-wise order. Return nonzero to stop. Any thread; fn must not call into the
   same store. */
SL_API sl_result sl_save_list(sl_save_store store, int (*fn)(void* user, const char* name), void* user);

/* The container bytes of a save's newest good copy, for replays and copying between stores. Writes at most
   `capacity` bytes; *size receives the full size. SL_ERROR_INVALID_ARGUMENT when the buffer is too small (a NULL
   buffer asks for the size). Any thread. */
SL_API sl_result sl_save_export(sl_save_store store, const char* name, void* buffer, size_t capacity, size_t* size);
/* Checks container bytes and writes them as a save, atomically and with a backup like sl_save_write. Seeds the
   memory store of a replay from the save recorded with it. Any thread. */
SL_API sl_result sl_save_import(sl_save_store store, const char* name, const void* data, size_t size);

/* A loaded save's metadata. Strings and the image point into the save. Any thread. */
SL_API sl_result sl_save_get_metadata(sl_save save, sl_save_metadata* out);
/* Sections other than the reserved "sonar." ones, in stored order. Data is 16-byte aligned and lives as long as
   the save. Any thread. */
SL_API uint32_t sl_save_section_count(sl_save save);
SL_API sl_result sl_save_section_at(sl_save save, uint32_t index, sl_save_section* out);
SL_API sl_result sl_save_find_section(sl_save save, const char* id, sl_save_section* out);
/* Frees a loaded save. Any thread. */
SL_API void sl_save_release(sl_save save);

/* Resizes the migration output to `size` bytes, keeping its first bytes, and returns it (16-byte aligned), or
   NULL when out of memory. Inside a migration, on the thread running it. */
SL_API void* sl_save_buffer_resize(sl_save_buffer* buffer, size_t size);

SL_EXTERN_C_END

#endif
