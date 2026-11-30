// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The file system: virtual mounts, synchronous and asynchronous reads, and the player's user directories. The save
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
   - SL_READ_COMPLETE_INTERRUPT: in interrupt context as soon as the data is in, once the file system has an
     interrupt runner, which the runtime does not install yet; until then, and always in deterministic mode, at
     the next tick boundary.

   Completions are delivered in submission order, whatever order the host finished the reads in, so the game
   sees the same sequence on every run. In deterministic mode a tick boundary waits for every read submitted
   before it, so a read always completes at the first boundary after its submission, and completion times come
   from virtual time.

   Errors. A call that takes a virtual path returns SL_ERROR_NOT_INITIALIZED while the file system is stopped, and
   SL_ERROR_INVALID_ARGUMENT for a path that breaks the rules above. A zero or stale handle is
   SL_ERROR_INVALID_ARGUMENT. Host failures map to SL_ERROR_NOT_FOUND (no such file or directory), SL_ERROR_BUSY
   (the file is locked or in use), SL_ERROR_OUT_OF_MEMORY, SL_ERROR_INVALID_ARGUMENT (a name the host refuses or
   finds too long) and SL_ERROR_IO (anything else); a port's own backend returns its own results. */
#ifndef SONAR_FS_H
#define SONAR_FS_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/** Longest virtual path, including the terminating NUL. */
#define SL_FS_PATH_SIZE 1024

/** A mount, made by sl_fs_mount or sl_fs_mount_backend and removed by sl_fs_unmount or when the file system stops.
    A zero id is no mount. */
typedef struct sl_mount {
    uint32_t id; /**< the mount's id; 0 is none */
} sl_mount;
/** An open file, made by sl_fs_open and freed by sl_fs_close or when the file system stops. A zero id is no file. */
typedef struct sl_file {
    uint32_t id; /**< the file's id; 0 is none */
} sl_file;
/** An asynchronous read, made by sl_fs_read_async and freed when its callback returns, or for a read without one,
    by sl_fs_read_release. A zero id is no read. */
typedef struct sl_read_request {
    uint32_t id; /**< the read's id; 0 is none */
} sl_read_request;

/* ---- Lifetime ---- */

/** @name sl_fs_desc.flags */
/** @{ */
#define SL_FS_INIT_NO_USER_MOUNT 0x1u /**< do not create the user directories or mount user: and config: */
/** @} */

/** Describes the file system for sl_fs_init. */
typedef struct sl_fs_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_fs_desc); /**< in C: SL_SIZE(sl_fs_desc) */
    /** The organization's directory name in the user directories (sl_fs_user_dir), above the app's. NULL means
        none: the app's directory sits directly under the platform's root. A name is 1 to 255 bytes, not "." or
        "..", without control characters or any of `/ \ : * ? " < > |`. */
    const char* org_name;
    /** The app's directory name in the user directories, under org_name's. NULL means "sonarlib". The same rules
        as org_name. */
    const char* app_name;
    /** A host directory that holds every user directory instead of the platform's location: portable installs
        and tests. NULL means the platform's location. The data directory is the root itself, and the saves,
        config and cache directories are its saves, config and cache subdirectories. */
    const char* user_root;
    /** Threads that run asynchronous reads; 0 means 2, at most 64. */
    uint32_t io_threads;
    /** SL_FS_INIT_* */
    uint32_t flags;
} sl_fs_desc;

/** Starts the file system: I/O threads, and unless SL_FS_INIT_NO_USER_MOUNT, the user directories, created if
    missing, with user: mounted writable at the data directory and config: at the config directory. NULL means
    every default. Returns SL_ERROR_ALREADY_INITIALIZED while the file system runs; SL_ERROR_INVALID_ARGUMENT for
    a bad org_name or app_name, an empty user_root, or a directory path too long for the host;
    SL_ERROR_NOT_FOUND when the platform's location cannot be found (no home directory); SL_ERROR_UNSUPPORTED when
    no I/O thread starts, or on a host with no known location for user directories and no user_root;
    SL_ERROR_OUT_OF_MEMORY; or the host's error when the user directories cannot be created or mounted. The
    directory names are checked even with SL_FS_INIT_NO_USER_MOUNT. Main thread. */
SL_API sl_result sl_fs_init(const sl_fs_desc* desc);
/** Stops the file system. Reads already running finish; completions not yet delivered are dropped. Files still
    open are closed and every mount is removed. sl_shutdown does this too, after it stops the CPU model. Does
    nothing while the file system is stopped. Main thread. */
SL_API void sl_fs_shutdown(void);

/* ---- User directories ---- */

/** The player's user directories, at the platform's location or under sl_fs_desc.user_root. On Linux, an XDG
    variable that is unset or not an absolute path means its default under the home directory. */
typedef enum sl_user_dir_kind {
    SL_USER_DIR_DATA = 0,   /**< user: (Linux `$XDG_DATA_HOME/<org>/<app>`; Windows `%APPDATA%\<org>\<app>`;
                                 macOS `~/Library/Application Support/<org>/<app>`) */
    SL_USER_DIR_SAVES = 1,  /**< user:saves, the save store's directory */
    SL_USER_DIR_CONFIG = 2, /**< config:, the settings file (Linux `$XDG_CONFIG_HOME/<org>/<app>`; elsewhere the
                                 data directory) */
    SL_USER_DIR_CACHE = 3   /**< caches that may be deleted (Linux `$XDG_CACHE_HOME/<org>/<app>`; Windows
                                 `%LOCALAPPDATA%\<org>\<app>\cache`; macOS `~/Library/Caches/<org>/<app>`) */
} sl_user_dir_kind;

/** Writes the host path of a user directory, NUL-terminated, into `buffer`. The path's length without the NUL
    goes to *length when length is not NULL, also when the buffer is too small (SL_ERROR_INVALID_ARGUMENT). The
    directory may not exist yet. Returns SL_ERROR_NOT_INITIALIZED while the file system is stopped, and
    SL_ERROR_INVALID_ARGUMENT for an unknown kind or a NULL buffer. Any thread, after sl_fs_init. */
SL_API sl_result sl_fs_user_dir(sl_user_dir_kind which, char* buffer, size_t capacity, size_t* length);

/* ---- Mounts ---- */

/** @name sl_mount_desc.flags */
/** @{ */
#define SL_MOUNT_WRITABLE 0x1u         /**< files may be created, written and removed */
#define SL_MOUNT_CASE_INSENSITIVE 0x2u /**< look names up without regard to ASCII case (see above) */
#define SL_MOUNT_CREATE 0x4u           /**< create the host directory if it is missing */
#define SL_MOUNT_PACKAGE 0x8u          /**< host_path names a package file (see sl_fs_mount) */
/** @} */

/** Describes a mount for sl_fs_mount. */
typedef struct sl_mount_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_mount_desc); /**< in C: SL_SIZE(sl_mount_desc) */
    /** The mount's name, without the colon, such as "game". The file system makes "user" and "config" itself
        unless it started with SL_FS_INIT_NO_USER_MOUNT. */
    const char* name;
    /** The host directory the mount shows, or with SL_MOUNT_PACKAGE the package file. */
    const char* host_path;
    /** SL_MOUNT_* */
    uint32_t flags;
    /** Read only with SL_MOUNT_PACKAGE: the id of the importer the package must come from. */
    const char* importer;
    /** Read only with SL_MOUNT_PACKAGE: the version of the importer the package must come from. */
    uint32_t importer_version;
} sl_mount_desc;

/** Mounts a host directory over `name`, layered above earlier mounts of the same name. Returns
    SL_ERROR_NOT_INITIALIZED while the file system is stopped; SL_ERROR_INVALID_ARGUMENT when desc or out is NULL,
    the name is bad, host_path is NULL or empty, or flags hold other bits; SL_ERROR_NOT_FOUND when host_path is no
    directory, unless SL_MOUNT_CREATE creates a missing one; SL_ERROR_OUT_OF_MEMORY. With
    SL_MOUNT_PACKAGE it mounts a package instead: the native data a port's importer writes from the player's disc
    (sonar/import.h), read in place. Its entries are files, and the prefixes of their paths directories.
    SL_MOUNT_WRITABLE or SL_MOUNT_CREATE with it, or an importer that is NULL or not 1 to 31 characters of a-z, 0-9,
    '_', '-' and '.', is SL_ERROR_INVALID_ARGUMENT; a missing package, or a directory at host_path, is
    SL_ERROR_NOT_FOUND. A damaged package is SL_ERROR_IO. One from a newer format, from another importer id or version
    than the desc's, or for another ABI than the running build's (pointer and long sizes, byte order) is
    SL_ERROR_VERSION_MISMATCH. Each entry's data is checked against its hash at its first open, and a damaged entry is
    SL_ERROR_IO from that open on. Writes, removals, new directories and atomic writes are SL_ERROR_UNSUPPORTED. A disc
    image is no package: a port's own backend (sl_fs_mount_backend) can serve one through sonar/fmt/disc/disc.h.
    Any thread. */
SL_API sl_result sl_fs_mount(const sl_mount_desc* desc, sl_mount* out);
/** Removes a mount; a port's backend gets its destroy call. SL_ERROR_BUSY while a file opened through it is open,
    SL_ERROR_INVALID_ARGUMENT for a zero or stale handle. Any thread. */
SL_API sl_result sl_fs_unmount(sl_mount mount);

/* ---- Files ---- */

/** @name sl_fs_open flags; 0 opens an existing file for reading. */
/** @{ */
#define SL_FS_OPEN_WRITE 0x1u /**< create or truncate, in the newest writable layer; reads stay allowed */
/** @} */

/** Information about a file or directory, filled by sl_fs_stat. */
typedef struct sl_file_info {
    uint32_t struct_size SL_SIZE_INIT(sl_file_info); /**< in C: SL_SIZE(sl_file_info) */
    uint64_t size;        /**< a file's size in bytes; 0 for a directory on host directory and package mounts */
    int32_t is_directory; /**< nonzero for a directory */
} sl_file_info;

/** Opens a file. SL_ERROR_NOT_FOUND when no layer has it, SL_ERROR_INVALID_ARGUMENT when the path names a
    directory, SL_ERROR_UNSUPPORTED when writing to a name with no writable layer. Also SL_ERROR_INVALID_ARGUMENT
    when out is NULL, flags hold other bits or the path is a mount's root, and SL_ERROR_OUT_OF_MEMORY. A layer's
    error other than SL_ERROR_NOT_FOUND ends the search and is returned. Any thread. */
SL_API sl_result sl_fs_open(const char* path, uint32_t flags, sl_file* out);
/** Closes a file. SL_ERROR_BUSY while an asynchronous read of it has not finished or another thread is in a call
    on it, SL_ERROR_INVALID_ARGUMENT for a zero or stale handle. Any thread. */
SL_API sl_result sl_fs_close(sl_file file);
/** Reads up to `size` bytes at `offset`. Fewer bytes are read only at the end of the file; *bytes_read (when not
    NULL) receives the count. Positional, so threads may read one file at once. SL_ERROR_INVALID_ARGUMENT for a
    zero or stale handle, a NULL buffer with a nonzero size, or an offset the host cannot reach; a port's backend
    that reports more bytes than asked is SL_ERROR_IO. Any thread. */
SL_API sl_result sl_fs_read(sl_file file, uint64_t offset, void* buffer, size_t size, size_t* bytes_read);
/** Writes all `size` bytes at `offset`. A file opened without SL_FS_OPEN_WRITE is not written: SL_ERROR_UNSUPPORTED
    on a package or a port's mount, the host's error (SL_ERROR_IO) on a host directory's. SL_ERROR_INVALID_ARGUMENT
    for a zero or stale handle, NULL data with a nonzero size, or an offset the host cannot reach. Any thread, one
    writer at a time per file. */
SL_API sl_result sl_fs_write(sl_file file, uint64_t offset, const void* data, size_t size);
/** The file's size in bytes, into *size. SL_ERROR_INVALID_ARGUMENT when size is NULL or the handle is zero or
    stale. Any thread. */
SL_API sl_result sl_fs_size(sl_file file, uint64_t* size);

/** Information about a file or directory in the newest layer that has it. SL_ERROR_NOT_FOUND when no layer has
    it, SL_ERROR_INVALID_ARGUMENT when info is NULL. Any thread. */
SL_API sl_result sl_fs_stat(const char* path, sl_file_info* info);
/** Removes a file from the newest writable layer; a file only in older layers is not there, SL_ERROR_NOT_FOUND.
    SL_ERROR_NOT_FOUND also when no mount has the name, SL_ERROR_UNSUPPORTED when the name has no writable layer,
    SL_ERROR_INVALID_ARGUMENT for a mount's root. A host directory's mount does not remove directories (SL_ERROR_IO).
    Any thread. */
SL_API sl_result sl_fs_remove(const char* path);
/** Creates a directory and its parents in the newest writable layer; one that exists is SL_OK. SL_ERROR_NOT_FOUND
    when no mount has the name, SL_ERROR_UNSUPPORTED when the name has no writable layer, SL_ERROR_IO on a host
    directory's mount when a file stands in the way. Any thread. */
SL_API sl_result sl_fs_create_directory(const char* path);
/** Replaces a file's contents atomically: the data goes to a temporary file beside it, is flushed to the disk and
    renamed over the file, so a crash leaves either the old contents or the new. For settings and other small
    files; saves use the save store. On a host directory's mount the temporary file is the file's name with ".tmp"
    added, and a missing directory is SL_ERROR_NOT_FOUND. SL_ERROR_NOT_FOUND also when no mount has the name,
    SL_ERROR_UNSUPPORTED when the name has no writable layer, SL_ERROR_INVALID_ARGUMENT for NULL data with a
    nonzero size or a mount's root. Any thread. */
SL_API sl_result sl_fs_write_atomic(const char* path, const void* data, size_t size);

/** Receives one entry of a listing: its name, and is_directory nonzero for a directory. Returns nonzero to stop.
    sl_fs_list calls it once per name, in byte-wise order, without duplicates across layers. When any layer of the
    name is SL_MOUNT_CASE_INSENSITIVE, the order ignores ASCII case and names that differ only in case count as one,
    the newest layer's. */
typedef int (*sl_fs_list_fn)(void* user, const char* name, int is_directory);
/** Lists a directory across every layer. SL_ERROR_NOT_FOUND when no layer has the directory,
    SL_ERROR_INVALID_ARGUMENT when fn is NULL, SL_ERROR_OUT_OF_MEMORY. A layer's error other than
    SL_ERROR_NOT_FOUND ends the listing before fn is called and is returned. Any thread; fn must not call back into
    the file system. */
SL_API sl_result sl_fs_list(const char* path, sl_fs_list_fn fn, void* user);

/* ---- Files a package left out ---- */

/** Longest reason sl_fs_left_out gives, including the terminating NUL. */
#define SL_FS_LEFT_REASON_SIZE 256

/** Why a package has no entry at a path, as its importer recorded it (sonar/import.h, sl_import_leave). */
typedef struct sl_fs_left_info {
    uint32_t struct_size SL_SIZE_INIT(sl_fs_left_info); /**< in C: SL_SIZE(sl_fs_left_info) */
    /** Nonzero when the port does not convert the file yet (SL_IMPORT_LEFT_PENDING, SL_IMPORT_LEFT_DEFERRED), so a
        game that asks for it cannot go on as the original did; 0 when the port has no use for the file
        (SL_IMPORT_LEFT_UNUSED). */
    int32_t pending;
    /** Nonzero when the game asks for the pending file ahead of its use (SL_IMPORT_LEFT_DEFERRED): it goes on
        without the file until what uses it. 0 for any other. */
    int32_t deferred;
    /** The importer's reason, NUL-terminated. */
    char reason[SL_FS_LEFT_REASON_SIZE];
} sl_fs_left_info;

/** Tells a file the disc never had from one the port's importer left out of its package: fills *info when a package
    mounted under the path's name recorded the path with sl_import_leave, the newest such layer's record, found
    without regard to ASCII case on any mount. It does not look whether a layer has a file at the path, so it is asked
    once an open or a stat found none. SL_ERROR_NOT_FOUND when no layer recorded the path, which is every path on a
    host directory's or a port's own mount; SL_ERROR_INVALID_ARGUMENT when info is NULL; SL_ERROR_OUT_OF_MEMORY. Any
    thread. */
SL_API sl_result sl_fs_left_out(const char* path, sl_fs_left_info* info);

/* ---- A port's own mounts ---- */

/** The calls of a mount whose files a port serves itself: an archive in its game's own format, a disc image read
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
    uint32_t struct_size SL_SIZE_INIT(sl_mount_backend); /**< in C: SL_SIZE(sl_mount_backend) */
    /** Passed to every call. */
    void* user;
    /** Required. Opens the file at `path` and stores the port's handle for it in *file, which the file calls below
        get back. With SL_FS_OPEN_WRITE in flags it creates or truncates the file. SL_ERROR_NOT_FOUND when the
        file does not exist and is not being created, SL_ERROR_INVALID_ARGUMENT when the path names a directory. */
    sl_result (*open)(void* user, const char* path, uint32_t flags, void** file);
    /** Required. Reads up to `size` bytes at `offset` into `buffer`, fewer only at the end of the file, and stores
        the count in *bytes_read. A count above `size` is SL_ERROR_IO to the caller. */
    sl_result (*read)(void* user, void* file, uint64_t offset, void* buffer, size_t size, size_t* bytes_read);
    /** Writes all `size` bytes at `offset`. Called only for a file opened with SL_FS_OPEN_WRITE: a write to any
        other file, or with this NULL, is SL_ERROR_UNSUPPORTED. */
    sl_result (*write)(void* user, void* file, uint64_t offset, const void* data, size_t size);
    /** Required. The file's size in bytes. */
    sl_result (*size)(void* user, void* file, uint64_t* size);
    /** Required. Closes the file. */
    void (*close)(void* user, void* file);
    /** Required. Fills `info`, this build's sl_file_info with its struct_size set, for the file or directory at
        `path`. */
    sl_result (*stat)(void* user, const char* path, sl_file_info* info);
    /** Required. Calls fn(fn_user, name, is_directory) once per entry of the directory at `path`, in any order,
        stopping when fn returns nonzero. SL_ERROR_NOT_FOUND when there is no such directory. */
    sl_result (*list)(void* user, const char* path, sl_fs_list_fn fn, void* fn_user);
    /** What sl_fs_remove does, for `path`. Called only on a mount made with SL_MOUNT_WRITABLE; NULL is
        SL_ERROR_UNSUPPORTED. */
    sl_result (*remove)(void* user, const char* path);
    /** What sl_fs_create_directory does, for `path`. Called only on a mount made with SL_MOUNT_WRITABLE; NULL is
        SL_ERROR_UNSUPPORTED. */
    sl_result (*create_directory)(void* user, const char* path);
    /** What sl_fs_write_atomic does, for `path`. Called only on a mount made with SL_MOUNT_WRITABLE; NULL is
        SL_ERROR_UNSUPPORTED. */
    sl_result (*write_atomic)(void* user, const char* path, const void* data, size_t size);
    /** Called once the mount is gone: at sl_fs_unmount, or when the file system stops. May be NULL. */
    void (*destroy)(void* user);
} sl_mount_backend;

/** Mounts a port's own backend over `name`, layered above earlier mounts of the same name as sl_fs_mount's are, and
    keeps a copy of *backend. flags may hold SL_MOUNT_WRITABLE, so writes reach the backend, and
    SL_MOUNT_CASE_INSENSITIVE when the backend itself finds names without regard to ASCII case, so listings merge
    names that differ only in case. Other flags, a bad name, a NULL backend or out, or a NULL required call is
    SL_ERROR_INVALID_ARGUMENT; SL_ERROR_NOT_INITIALIZED while the file system is stopped; SL_ERROR_OUT_OF_MEMORY.
    When the mount fails, destroy is not called. Such a mount cannot hold a save store (sonar/save.h). Any
    thread. */
SL_API sl_result sl_fs_mount_backend(const char* name, const sl_mount_backend* backend, uint32_t flags, sl_mount* out);

/* ---- Asynchronous reads ---- */

/** Where an asynchronous read's completion is delivered. */
typedef enum sl_read_context {
    SL_READ_COMPLETE_TICK = 0,     /**< at the next tick boundary, on the game thread */
    SL_READ_COMPLETE_INTERRUPT = 1 /**< in interrupt context (see above) */
} sl_read_context;

/** A delivered asynchronous read, passed to its callback or filled by sl_fs_read_poll. */
typedef struct sl_read_result {
    uint32_t struct_size SL_SIZE_INIT(sl_read_result); /**< in C: SL_SIZE(sl_read_result) */
    sl_read_request read;                              /**< the read */
    sl_result result;                                  /**< its outcome, as sl_fs_read gives it */
    size_t bytes_read;                                 /**< bytes read; fewer than asked only at the end of the file */
    /** Time-source nanoseconds at submission; virtual time in deterministic mode. */
    uint64_t submit_time_ns;
    /** Time-source nanoseconds at delivery; virtual time in deterministic mode. */
    uint64_t complete_time_ns;
} sl_read_result;

/** Receives a completion at its delivery point, with the desc's `user`. The read is released when the callback
    returns. */
typedef void (*sl_read_request_fn)(void* user, const sl_read_result* result);

/** Describes an asynchronous read for sl_fs_read_async. */
typedef struct sl_read_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_read_desc); /**< in C: SL_SIZE(sl_read_desc) */
    sl_file file;                                    /**< required: an open file */
    uint64_t offset;                                 /**< where the read starts, in bytes */
    /** Receives the data; must stay valid until the completion is delivered. */
    void* buffer;
    size_t size; /**< bytes to read */
    /** NULL: poll with sl_fs_read_poll and release with sl_fs_read_release. */
    sl_read_request_fn callback;
    void* user;              /**< passed to the callback */
    sl_read_context context; /**< where the completion is delivered; 0 means SL_READ_COMPLETE_TICK */
} sl_read_desc;

/** Queues a read. The completion is never delivered before this returns. The file counts as busy for sl_fs_close
    until the read has finished. SL_ERROR_NOT_INITIALIZED while the file system is stopped;
    SL_ERROR_INVALID_ARGUMENT when desc or out is NULL, the buffer is NULL with a nonzero size, the context is
    unknown, or the file handle is zero or stale; SL_ERROR_OUT_OF_MEMORY. Any thread. */
SL_API sl_result sl_fs_read_async(const sl_read_desc* desc, sl_read_request* out);
/** SL_OK and the result once the completion has been delivered; SL_ERROR_BUSY before. SL_ERROR_INVALID_ARGUMENT
    when result is NULL, or the read is zero, stale or already released (a read with a callback is released when
    the callback returns). Any thread. */
SL_API sl_result sl_fs_read_poll(sl_read_request read, sl_read_result* result);
/** Releases a delivered read without a callback. SL_ERROR_BUSY before delivery; SL_ERROR_INVALID_ARGUMENT when the
    read is zero, stale or already released. Any thread. */
SL_API sl_result sl_fs_read_release(sl_read_request read);

SL_EXTERN_C_END

#endif
