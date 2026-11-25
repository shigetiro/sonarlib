// SPDX-License-Identifier: GPL-3.0-or-later
/* The file system: virtual mounts, synchronous and asynchronous reads, and the player's user directories. The save
   store, on a mount, is sonar/save.h.

   Virtual paths. A path is "<mount>:<path>", such as "game:stage/forest.pak" or "user:/settings.toml". Mount
   names are 1 to 31 characters of a-z, 0-9 and '_'. Both '/' and '\' separate components; empty components and
   "." are dropped, and ".." removes the component before it but never leaves the mount, so "game:../x" and
   "game:a/../../x" are rejected with SL_ERROR_INVALID_ARGUMENT. Components may not contain ':' or control
   characters. A normalized path is at most SL_FS_PATH_SIZE - 1 bytes. Paths are UTF-8.

   Layers. Several mounts may share a name. Reads search them newest first, so a later mount layers over an
   earlier one (mods over game data); writes, removals and new directories go to the newest writable layer.

   Case. Console disc file systems look names up without regard to ASCII case. A mount made with
   SL_MOUNT_CASE_INSENSITIVE finds "Stage/Forest.PAK" as "stage/forest.pak" on a case-sensitive host: an exact
   match wins, otherwise each component matches the directory entry equal to it under ASCII case folding (the
   byte-wise smallest such name when there are several), and the result is cached per mount. Other mounts match
   names exactly as the host does.

   Asynchronous reads. A read runs on the file system's I/O threads, but its completion is delivered only at a
   delivery point, never before sl_fs_read_async returns:

   - SL_READ_COMPLETE_TICK (the default): at the next tick boundary, on the game thread.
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
#define SL_FS_PATH_SIZE 1024

typedef struct sl_mount {
    uint32_t id;
} sl_mount;
typedef struct sl_file {
    uint32_t id;
} sl_file;
typedef struct sl_read_request {
    uint32_t id;
} sl_read_request;

/* ---- Lifetime ---- */

/* sl_fs_desc.flags */
#define SL_FS_INIT_NO_USER_MOUNT 0x1u /* do not create the user directories or mount user: and config: */

typedef struct sl_fs_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_fs_desc); /* in C: SL_SIZE(sl_fs_desc) */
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

typedef enum sl_user_dir_kind {
    SL_USER_DIR_DATA = 0,   /* user: (Linux $XDG_DATA_HOME/<org>/<app>; Windows %APPDATA%\<org>\<app>;
                               macOS ~/Library/Application Support/<org>/<app>) */
    SL_USER_DIR_SAVES = 1,  /* user:saves, the save store's directory */
    SL_USER_DIR_CONFIG = 2, /* config:, the settings file (Linux $XDG_CONFIG_HOME/<org>/<app>; elsewhere the
                               data directory) */
    SL_USER_DIR_CACHE = 3   /* caches that may be deleted (Linux $XDG_CACHE_HOME/<org>/<app>; Windows
                               %LOCALAPPDATA%\<org>\<app>\cache; macOS ~/Library/Caches/<org>/<app>) */
} sl_user_dir_kind;

/* Writes the host path of a user directory, NUL-terminated, into `buffer`. The path's length without the NUL
   goes to *length when length is not NULL, also when the buffer is too small (SL_ERROR_INVALID_ARGUMENT). The
   directory may not exist yet. Any thread, after sl_fs_init. */
SL_API sl_result sl_fs_user_dir(sl_user_dir_kind which, char* buffer, size_t capacity, size_t* length);

/* ---- Mounts ---- */

/* sl_mount_desc.flags */
#define SL_MOUNT_WRITABLE 0x1u         /* files may be created, written and removed */
#define SL_MOUNT_CASE_INSENSITIVE 0x2u /* look names up without regard to ASCII case (see above) */
#define SL_MOUNT_CREATE 0x4u           /* create the host directory if it is missing */
#define SL_MOUNT_PACKAGE 0x8u          /* host_path names a package file (see sl_fs_mount) */

typedef struct sl_mount_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_mount_desc); /* in C: SL_SIZE(sl_mount_desc) */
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

   With SL_MOUNT_PACKAGE it mounts a package instead: the native data a port's importer writes from the player's disc
   (sonar/import.h), read in place. Its entries are files, and the prefixes of their paths directories.
   SL_MOUNT_WRITABLE or SL_MOUNT_CREATE with it, or an importer that is NULL or not 1 to 31 characters of a-z, 0-9, '_',
   '-' and '.', is SL_ERROR_INVALID_ARGUMENT; a missing package, or a directory at host_path, is SL_ERROR_NOT_FOUND. A
   damaged package is SL_ERROR_IO. One from a newer format, from another importer id or version than the desc's, or for
   another ABI than the running build's (pointer and long sizes, byte order) is SL_ERROR_VERSION_MISMATCH. Each entry's
   data is checked against its hash at its first open, and a damaged entry is SL_ERROR_IO from that open on. Writes,
   removals, new directories and atomic writes are SL_ERROR_UNSUPPORTED. A disc image is no package: a port's own
   backend (sl_fs_mount_backend) can serve one through sonar/fmt/disc/disc.h. */
SL_API sl_result sl_fs_mount(const sl_mount_desc* desc, sl_mount* out);
/* Removes a mount. SL_ERROR_BUSY while a file opened through it is open. Any thread. */
SL_API sl_result sl_fs_unmount(sl_mount mount);

/* ---- Files ---- */

/* sl_fs_open flags; 0 opens an existing file for reading. */
#define SL_FS_OPEN_WRITE 0x1u /* create or truncate, in the newest writable layer; reads stay allowed */

typedef struct sl_file_info {
    uint32_t struct_size SL_SIZE_INIT(sl_file_info); /* in C: SL_SIZE(sl_file_info) */
    uint64_t size;
    int32_t is_directory; /* nonzero for a directory */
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

/* ---- A port's own mounts ---- */

/* The calls of a mount whose files a port serves itself: an archive in its game's own format, a disc image read
   through sonar/fmt/disc/disc.h, data in memory. The port fills one in and mounts it with sl_fs_mount_backend; an
   optional call left NULL leaves its operation unsupported.

   A path reaches the backend relative to the mount and normalized: components separated by '/', no leading or
   trailing '/', no "." or "..", and "" for the mount's root. SL_ERROR_NOT_FOUND from open, stat or list hands the
   call to the next older layer of the mount's name; any other result reaches the caller.

   Threads. open, close, stat, list, remove, create_directory, write_atomic and destroy run one at a time, under
   the file system's lock, so they must not call the file system. read, write and size run without it, on any
   thread and at once with the rest: several reads of one file may run at once, asynchronous reads run on the
   file system's I/O threads, and a file has one writer at a time (sl_fs_write). */
typedef struct sl_mount_backend {
    uint32_t struct_size SL_SIZE_INIT(sl_mount_backend); /* in C: SL_SIZE(sl_mount_backend) */
    /* Passed to every call. */
    void* user;
    /* Required. Opens the file at `path` and stores the port's handle for it in *file, which the file calls below
       get back. With SL_FS_OPEN_WRITE in flags it creates or truncates the file. SL_ERROR_NOT_FOUND when the
       file does not exist and is not being created, SL_ERROR_INVALID_ARGUMENT when the path names a directory. */
    sl_result (*open)(void* user, const char* path, uint32_t flags, void** file);
    /* Required. Reads up to `size` bytes at `offset` into `buffer`, fewer only at the end of the file, and stores
       the count in *bytes_read. A count above `size` is SL_ERROR_IO to the caller. */
    sl_result (*read)(void* user, void* file, uint64_t offset, void* buffer, size_t size, size_t* bytes_read);
    /* Writes all `size` bytes at `offset`. Called only for a file opened with SL_FS_OPEN_WRITE: a write to any
       other file, or with this NULL, is SL_ERROR_UNSUPPORTED. */
    sl_result (*write)(void* user, void* file, uint64_t offset, const void* data, size_t size);
    /* Required. The file's size in bytes. */
    sl_result (*size)(void* user, void* file, uint64_t* size);
    /* Required. Closes the file. */
    void (*close)(void* user, void* file);
    /* Required. Fills `info`, this build's sl_file_info with its struct_size set, for the file or directory at
       `path`. */
    sl_result (*stat)(void* user, const char* path, sl_file_info* info);
    /* Required. Calls fn(fn_user, name, is_directory) once per entry of the directory at `path`, in any order,
       stopping when fn returns nonzero. SL_ERROR_NOT_FOUND when there is no such directory. */
    sl_result (*list)(void* user, const char* path, sl_fs_list_fn fn, void* fn_user);
    /* What sl_fs_remove, sl_fs_create_directory and sl_fs_write_atomic do, for `path`. Called only on a mount made
       with SL_MOUNT_WRITABLE; NULL is SL_ERROR_UNSUPPORTED. */
    sl_result (*remove)(void* user, const char* path);
    sl_result (*create_directory)(void* user, const char* path);
    sl_result (*write_atomic)(void* user, const char* path, const void* data, size_t size);
    /* Called once the mount is gone: at sl_fs_unmount, or when the file system stops. May be NULL. */
    void (*destroy)(void* user);
} sl_mount_backend;

/* Mounts a port's own backend over `name`, layered above earlier mounts of the same name as sl_fs_mount's are, and
   keeps a copy of *backend. flags may hold SL_MOUNT_WRITABLE, so writes reach the backend, and
   SL_MOUNT_CASE_INSENSITIVE when the backend itself finds names without regard to ASCII case, so listings merge
   names that differ only in case. Other flags, a bad name or a NULL required call is SL_ERROR_INVALID_ARGUMENT.
   When the mount fails, destroy is not called. Such a mount cannot hold a save store (sonar/save.h). Any
   thread. */
SL_API sl_result sl_fs_mount_backend(const char* name, const sl_mount_backend* backend, uint32_t flags, sl_mount* out);

/* ---- Asynchronous reads ---- */

typedef enum sl_read_context {
    SL_READ_COMPLETE_TICK = 0,     /* at the next tick boundary, on the game thread */
    SL_READ_COMPLETE_INTERRUPT = 1 /* in interrupt context (see above) */
} sl_read_context;

typedef struct sl_read_result {
    uint32_t struct_size SL_SIZE_INIT(sl_read_result); /* in C: SL_SIZE(sl_read_result) */
    sl_read_request read;
    sl_result result;
    size_t bytes_read;
    /* Time-source nanoseconds at submission and at delivery; virtual time in deterministic mode. */
    uint64_t submit_time_ns;
    uint64_t complete_time_ns;
} sl_read_result;

/* Receives a completion at its delivery point, with the desc's `user`. The read is released when the callback
   returns. */
typedef void (*sl_read_request_fn)(void* user, const sl_read_result* result);

typedef struct sl_read_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_read_desc); /* in C: SL_SIZE(sl_read_desc) */
    sl_file file;
    uint64_t offset;
    /* Receives the data; must stay valid until the completion is delivered. */
    void* buffer;
    size_t size;
    /* NULL: poll with sl_fs_read_poll and release with sl_fs_read_release. */
    sl_read_request_fn callback;
    void* user;
    sl_read_context context;
} sl_read_desc;

/* Queues a read. The completion is never delivered before this returns. Any thread. */
SL_API sl_result sl_fs_read_async(const sl_read_desc* desc, sl_read_request* out);
/* SL_OK and the result once the completion has been delivered; SL_ERROR_BUSY before. Any thread. */
SL_API sl_result sl_fs_read_poll(sl_read_request read, sl_read_result* result);
/* Releases a delivered read without a callback. SL_ERROR_BUSY before delivery. Any thread. */
SL_API sl_result sl_fs_read_release(sl_read_request read);

SL_EXTERN_C_END

#endif
