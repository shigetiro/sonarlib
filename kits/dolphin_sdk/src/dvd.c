// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library dvd, under its own names, on the disc's files as sl_fs mounts them.

   DVDInit lists the disc's mount (the desc's disc, "game:" by default) into a table of every file and directory
   sorted by path in byte order; an entry number is an index in it, the root's 0. A mount that holds an extracted
   disc, with sys/boot.bin and files/, has its files/ as the root and sys/boot.bin's first 32 bytes as the disk ID;
   any other mount is the root itself, and its disk ID is zeros unless it has sys/boot.bin. Each file gets a disc
   position, the one before it's end rounded up to 32 bytes, so DVDFileInfo's startAddr is the SDK's kind of number.
   Paths are looked up as the SDK walks them: from the current directory, '/' for the root, "." and "..", names
   compared without case.

   A path that names nothing is reported, since the SDK's failed open says nothing and a game seldom checks it. The
   kit asks sl_fs_left_out why. A file the port's importer left out as not converted yet (SL_IMPORT_LEFT_PENDING)
   ends the program with an error that names it and the importer's reason, as OSPanic ends it: the console had the
   file, so whatever the game does next is a path the original never took. A file the importer left out as unused
   fails to open as on a disc without it, and is logged once with its reason; so does one it left out as asked for
   ahead of its use (SL_IMPORT_LEFT_DEFERRED), as an error, since what uses the file will fail. Any other name is
   warned of once, up to MISSING_NAMES distinct names in a run.

   Reads copy the bytes when they are issued; past the file's end, up to the SDK's 32 bytes, they read zeros. A
   synchronous read returns at once. An asynchronous read is queued as the drive queued it: the first block is
   busy, the others wait, and the disc's interrupt source completes one block per run, in interrupt context, then
   calls the file's callback with the length read. Without core os the read completes before DVDReadAsyncPrio
   returns. DVDCancel takes a block out of the queue and calls its callback with the SDK's canceled result. The
   status functions are, in deterministic mode, a point where the interrupt runs, so a loop that polls them
   finishes. The drive is always ready and the disk always checked; nothing streams audio. */
#include "internal.h"

#include <sonar/log.h>
#include <sonar/fs.h>
#include <sonar/os.h>
#include <sonar/runtime.h>
#include <sonar/time.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* void DVDInit(void); */
void DVDInit(void);
/* BOOL DVDOpen(char* fileName, DVDFileInfo* fileInfo); */
int DVDOpen(char* file_name, sl_dolphin_sdk_dvd_file_info* file_info);
/* BOOL DVDFastOpen(s32 entrynum, DVDFileInfo* fileInfo); */
int DVDFastOpen(int32_t entrynum, sl_dolphin_sdk_dvd_file_info* file_info);
/* BOOL DVDClose(DVDFileInfo* fileInfo); */
int DVDClose(sl_dolphin_sdk_dvd_file_info* file_info);
/* s32 DVDReadPrio(DVDFileInfo* fileInfo, void* addr, s32 length, s32 offset, s32 prio); */
int32_t DVDReadPrio(sl_dolphin_sdk_dvd_file_info* file_info, void* addr, int32_t length, int32_t offset, int32_t prio);
/* BOOL DVDReadAsyncPrio(DVDFileInfo* fileInfo, void* addr, s32 length, s32 offset, DVDCallback callback,
   s32 prio); */
int DVDReadAsyncPrio(sl_dolphin_sdk_dvd_file_info* file_info, void* addr, int32_t length, int32_t offset,
                     sl_dolphin_sdk_dvd_callback callback, int32_t prio);
/* s32 DVDCancel(volatile DVDCommandBlock* block); */
int32_t DVDCancel(volatile sl_dolphin_sdk_dvd_command_block* block);
/* BOOL DVDChangeDir(char* dirName); */
int DVDChangeDir(char* dir_name);
/* s32 DVDConvertPathToEntrynum(char* pathPtr); */
int32_t DVDConvertPathToEntrynum(char* path);
/* BOOL DVDCheckDisk(void); */
int DVDCheckDisk(void);
/* s32 DVDGetCommandBlockStatus(const DVDCommandBlock* block); */
int32_t DVDGetCommandBlockStatus(const sl_dolphin_sdk_dvd_command_block* block);
/* s32 DVDGetDriveStatus(void); */
int32_t DVDGetDriveStatus(void);
/* s32 DVDGetTransferredSize(DVDFileInfo* fileInfo); */
int32_t DVDGetTransferredSize(sl_dolphin_sdk_dvd_file_info* file_info);
/* DVDDiskID* DVDGetCurrentDiskID(void); */
sl_dolphin_sdk_dvd_disk_id* DVDGetCurrentDiskID(void);
/* void __DVDFSInit(void); */
void __DVDFSInit(void);

typedef struct sl_dolphin_sdk_dvd_dir {
    uint32_t entry_num;
    uint32_t location;
    uint32_t next;
} sl_dolphin_sdk_dvd_dir;

typedef struct sl_dolphin_sdk_dvd_dir_entry {
    uint32_t entry_num;
    int is_dir;
    char* name;
} sl_dolphin_sdk_dvd_dir_entry;

/* BOOL DVDOpenDir(const char* dirName, DVDDir* dir); */
int DVDOpenDir(const char* dir_name, sl_dolphin_sdk_dvd_dir* dir);
/* BOOL DVDReadDir(DVDDir* dir, DVDDirEntry* dirent); */
int DVDReadDir(sl_dolphin_sdk_dvd_dir* dir, sl_dolphin_sdk_dvd_dir_entry* dirent);
/* BOOL DVDCloseDir(DVDDir* dir); */
int DVDCloseDir(sl_dolphin_sdk_dvd_dir* dir);

/* The SDK's command block states and results. */
#define STATE_FATAL_ERROR (-1)
#define STATE_END 0
#define STATE_BUSY 1
#define STATE_WAITING 2
#define STATE_COVER_CLOSED 3
#define STATE_CANCELED 10
#define RESULT_FATAL (-1)
#define RESULT_CANCELED (-3)
#define COMMAND_READ 1u
/* A read may run this far past the file's end. */
#define MIN_TRANSFER 32
/* Files the reads keep open. */
#define OPEN_FILES 8

typedef struct entry {
    uint32_t path_offset; /* offset into path_arena: from the root, '/' between names, "" for the root */
    int32_t parent;
    uint32_t position; /* files: the disc position */
    uint32_t length;   /* files: the size */
    uint8_t is_directory;
} entry;

typedef struct open_file {
    int32_t entry; /* -1: none */
    int in_flight; /* nonzero while an async read uses this handle */
    sl_file file;
} open_file;

static int initialized;
static entry* entries;
static char* path_arena;
static size_t path_arena_used;
static size_t path_arena_cap;
static int32_t entry_count;
static int32_t entry_capacity;
static int32_t* folded; /* entry numbers by path folded to lower case, then by path */
static int32_t* files;  /* the files' entry numbers, by position */
static int32_t file_count;
static char root[SL_FS_PATH_SIZE]; /* the root's sl_fs path, ending in ':' or '/' */
static int32_t current_directory;
static sl_dolphin_sdk_dvd_disk_id disk_id;
static open_file open_files[OPEN_FILES];
static int32_t next_open;
static sl_os_irq irq;
static sl_dolphin_sdk_dvd_command_block* queue_head;
static sl_dolphin_sdk_dvd_command_block* queue_tail;
static sl_dolphin_sdk_dvd_command_block* volatile active_block;
static int active_open_slot = -1;
static int active_canceled;
static int warned_range;
static int warned_read;
static int warned_busy;
/* The names report_missing has logged, each the hash of its path from the root folded to lower case. */
#define MISSING_NAMES 256
static uint32_t missing_names[MISSING_NAMES];
static int32_t missing_count;

static const char* entry_path(int32_t idx) { return path_arena + entries[idx].path_offset; }

static int use_async_io(void) { return sl_os_is_started() && !sl_os_is_deterministic() && sl_runtime_is_running(); }

static int fold(int c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; }

static int compare_folded(const char* a, const char* b) {
    for (;; a++, b++) {
        const int x = fold((unsigned char)*a);
        const int y = fold((unsigned char)*b);
        if (x != y || x == '\0')
            return x - y;
    }
}

static int compare_paths(const void* a, const void* b) {
    return strcmp(path_arena + ((const entry*)a)->path_offset, path_arena + ((const entry*)b)->path_offset);
}

static int compare_folded_entries(const void* a, const void* b) {
    const char* x = entry_path(*(const int32_t*)a);
    const char* y = entry_path(*(const int32_t*)b);
    const int order = compare_folded(x, y);
    return order != 0 ? order : strcmp(x, y);
}

/* The sl_fs path of a path from the root; 0 when it does not fit. A directory's path for sl_fs_list has no '/'
   at its end. */
static int fs_path(char* out, const char* path) {
    const size_t root_length = strlen(root);
    const size_t length = strlen(path);
    if (root_length + length + 1 > SL_FS_PATH_SIZE)
        return 0;
    memcpy(out, root, root_length);
    memcpy(out + root_length, path, length + 1);
    if (length == 0 && root_length > 0 && out[root_length - 1] == '/' &&
        (root_length < 2 || out[root_length - 2] != ':'))
        out[root_length - 1] = '\0';
    return 1;
}

static int append(int32_t dir_index, const char* name, int is_directory) {
    const char* directory = dir_index >= 0 ? entry_path(dir_index) : "";
    const size_t directory_length = strlen(directory);
    const size_t name_length = strlen(name);
    const size_t separator = directory_length != 0;
    const size_t needed = directory_length + separator + name_length + 1;
    uint32_t path_off;
    if (entry_count == entry_capacity) {
        const int32_t capacity = entry_capacity == 0 ? 256 : entry_capacity * 2;
        entry* const grown = (entry*)realloc(entries, (size_t)capacity * sizeof *entries);
        if (grown == NULL)
            return 0;
        entries = grown;
        entry_capacity = capacity;
    }
    if (path_arena_used + needed > path_arena_cap) {
        size_t cap = path_arena_cap == 0 ? 4096 : path_arena_cap * 2;
        while (cap < path_arena_used + needed)
            cap *= 2;
        char* const grown = (char*)realloc(path_arena, cap);
        if (grown == NULL)
            return 0;
        path_arena = grown;
        path_arena_cap = cap;
        if (dir_index >= 0)
            directory = entry_path(dir_index);
    }
    path_off = (uint32_t)path_arena_used;
    memcpy(path_arena + path_off, directory, directory_length);
    if (separator)
        path_arena[path_off + directory_length] = '/';
    memcpy(path_arena + path_off + directory_length + separator, name, name_length + 1);
    path_arena_used += needed;
    entries[entry_count].path_offset = path_off;
    entries[entry_count].parent = 0;
    entries[entry_count].is_directory = (uint8_t)(is_directory != 0);
    entries[entry_count].position = 0;
    entries[entry_count].length = 0;
    entry_count++;
    return 1;
}

typedef struct listing {
    int32_t dir_index;
    int failed;
} listing;

/* sl_fs_list's callback, which may not call into the file system: it only collects the names. */
static int collect(void* user, const char* name, int is_directory) {
    listing* const l = (listing*)user;
    if (!append(l->dir_index, name, is_directory)) {
        l->failed = 1;
        return 1;
    }
    return 0;
}

static int is_kind(const char* path, int directory) {
    sl_file_info info = {SL_SIZE(sl_file_info)};
    return sl_fs_stat(path, &info) == SL_OK && (info.is_directory != 0) == directory;
}

/* The mount's root and the disk ID. */
static void find_root(void) {
    const char* disc = sl_dsdk_desc()->disc;
    char path[SL_FS_PATH_SIZE];
    size_t length;
    sl_file file;
    if (disc == NULL)
        disc = "game:";
    length = strlen(disc);
    if (length + sizeof "sys/boot.bin" + 1 > SL_FS_PATH_SIZE) {
        SL_ERROR("dvd", "DVDInit: the disc's path %s is too long", disc);
        length = 0;
        disc = "";
    }
    memcpy(root, disc, length + 1);
    if (length != 0 && root[length - 1] != ':' && root[length - 1] != '/') {
        root[length++] = '/';
        root[length] = '\0';
    }
    memset(&disk_id, 0, sizeof disk_id);
    memcpy(path, root, length);
    memcpy(path + length, "sys/boot.bin", sizeof "sys/boot.bin");
    if (is_kind(path, 0) && sl_fs_open(path, 0, &file) == SL_OK) {
        size_t bytes = 0;
        if (sl_fs_read(file, 0, &disk_id, sizeof disk_id, &bytes) != SL_OK || bytes != sizeof disk_id) {
            SL_WARN("dvd", "DVDInit: %s holds no disk ID", path);
            memset(&disk_id, 0, sizeof disk_id);
        }
        sl_fs_close(file);
        memcpy(path + length, "files", sizeof "files");
        if (is_kind(path, 1))
            memcpy(root + length, "files/", sizeof "files/");
    } else {
        SL_WARN("dvd", "DVDInit: %s has no sys/boot.bin; the disk ID is zeros", root);
    }
}

static int32_t find_exact(const char* path) {
    int32_t low = 0;
    int32_t high = entry_count;
    while (low < high) {
        const int32_t middle = low + (high - low) / 2;
        const int order = strcmp(entry_path(middle), path);
        if (order == 0)
            return middle;
        if (order < 0)
            low = middle + 1;
        else
            high = middle;
    }
    return -1;
}

static void forget_table(void) {
    free(path_arena);
    free(entries);
    free(folded);
    free(files);
    path_arena = NULL;
    path_arena_used = path_arena_cap = 0;
    entries = NULL;
    folded = NULL;
    files = NULL;
    entry_count = entry_capacity = file_count = 0;
}

static void build_table(void) {
    char path[SL_FS_PATH_SIZE];
    uint64_t position = 0;
    int overflowed = 0;
    int32_t i;
    if (!append(-1, "", 1))
        goto out_of_memory;
    /* Each directory's entries go after the table's end: the table is its own work list, and no listing runs
       inside another's callback. */
    for (i = 0; i < entry_count; i++) {
        listing l;
        sl_result result;
        if (!entries[i].is_directory)
            continue;
        if (!fs_path(path, entry_path(i))) {
            SL_ERROR("dvd", "DVDInit: a path under %s is too long", entry_path(i));
            continue;
        }
        l.dir_index = i;
        l.failed = 0;
        result = sl_fs_list(path, collect, &l);
        if (l.failed)
            goto out_of_memory;
        if (result != SL_OK)
            SL_ERROR("dvd", "DVDInit: cannot list %s: %s", path, sl_result_string(result));
    }
    if (entry_count > 0 && entry_capacity > entry_count) {
        entry* const shrunk = (entry*)realloc(entries, (size_t)entry_count * sizeof *entries);
        if (shrunk != NULL) {
            entries = shrunk;
            entry_capacity = entry_count;
        }
    }
    if (path_arena_used > 0 && path_arena_cap > path_arena_used) {
        char* const shrunk = (char*)realloc(path_arena, path_arena_used);
        if (shrunk != NULL) {
            path_arena = shrunk;
            path_arena_cap = path_arena_used;
        }
    }
    for (i = 0; i < entry_count; i++) {
        sl_file_info info = {SL_SIZE(sl_file_info)};
        if (entries[i].is_directory)
            continue;
        if (!fs_path(path, entry_path(i)) || sl_fs_stat(path, &info) != SL_OK) {
            SL_ERROR("dvd", "DVDInit: cannot read the size of %s", entry_path(i));
            continue;
        }
        if (info.size > UINT32_MAX - MIN_TRANSFER) {
            SL_ERROR("dvd", "DVDInit: %s is larger than a disc", entry_path(i));
            continue;
        }
        entries[i].length = (uint32_t)info.size;
    }
    qsort(entries, (size_t)entry_count, sizeof *entries, compare_paths);
    folded = (int32_t*)malloc((size_t)entry_count * sizeof *folded);
    files = (int32_t*)malloc((size_t)entry_count * sizeof *files);
    if (folded == NULL || files == NULL)
        goto out_of_memory;
    for (i = 0; i < entry_count; i++) {
        char* const p = path_arena + entries[i].path_offset;
        char* const slash = strrchr(p, '/');
        folded[i] = i;
        if (i != 0) {
            if (slash == NULL) {
                entries[i].parent = 0;
            } else {
                *slash = '\0';
                entries[i].parent = find_exact(p);
                *slash = '/';
            }
        }
        if (!entries[i].is_directory) {
            /* At least one transfer apart, so that every file has a position of its own. */
            const uint64_t span = entries[i].length > MIN_TRANSFER ? entries[i].length : MIN_TRANSFER;
            if (position > UINT32_MAX && !overflowed) {
                SL_ERROR("dvd", "DVDInit: the disc's files pass 4 GB; reads past it fail");
                overflowed = 1;
            }
            entries[i].position = overflowed ? UINT32_MAX : (uint32_t)position;
            position = (position + span + MIN_TRANSFER - 1) & ~(uint64_t)(MIN_TRANSFER - 1);
            files[file_count++] = i;
        }
    }
    qsort(folded, (size_t)entry_count, sizeof *folded, compare_folded_entries);
    SL_INFO("dvd", "DVDInit: %d files and directories under %s", (int)entry_count, root);
    return;
out_of_memory:
    SL_ERROR("dvd", "DVDInit: out of memory listing the disc");
    forget_table();
}

void DVDInit(void) {
    if (initialized)
        return;
    initialized = 1;
    current_directory = 0;
    for (int i = 0; i < OPEN_FILES; i++) {
        open_files[i].entry = -1;
        open_files[i].in_flight = 0;
    }
    find_root();
    build_table();
}

/* The child of `directory` named by `name`'s first `length` bytes, a directory only when `want_directory`: the
   exact name, or else the first in byte order that matches it without case. */
static int32_t find_child(int32_t directory, const char* name, size_t length, int want_directory) {
    char path[SL_FS_PATH_SIZE];
    const char* parent = entry_path(directory);
    const size_t parent_length = strlen(parent);
    const size_t separator = parent_length != 0;
    int32_t low = 0;
    int32_t high = entry_count;
    int32_t found;
    int32_t i;
    if (parent_length + separator + length + 1 > sizeof path)
        return -1;
    memcpy(path, parent, parent_length);
    if (separator)
        path[parent_length] = '/';
    memcpy(path + parent_length + separator, name, length);
    path[parent_length + separator + length] = '\0';
    found = find_exact(path);
    if (found >= 0 && (entries[found].is_directory || !want_directory))
        return found;
    while (low < high) {
        const int32_t middle = low + (high - low) / 2;
        if (compare_folded(entry_path(folded[middle]), path) < 0)
            low = middle + 1;
        else
            high = middle;
    }
    for (i = low; i < entry_count && compare_folded(entry_path(folded[i]), path) == 0; i++) {
        if (entries[folded[i]].is_directory || !want_directory)
            return folded[i];
    }
    return -1;
}

/* DVDConvertPathToEntrynum's walk: -1 for a path that names nothing, which its callers report. */
static int32_t convert_path(char* path) {
    int32_t directory;
    DVDInit();
    if (path == NULL || entry_count == 0)
        return -1;
    directory = current_directory;
    for (;;) {
        const char* end;
        int is_directory;
        int32_t child;
        if (*path == '\0')
            return directory;
        if (*path == '/') {
            directory = 0;
            path++;
            continue;
        }
        if (path[0] == '.') {
            if (path[1] == '.') {
                if (path[2] == '/') {
                    directory = entries[directory].parent;
                    path += 3;
                    continue;
                }
                if (path[2] == '\0')
                    return entries[directory].parent;
            } else if (path[1] == '/') {
                path += 2;
                continue;
            } else if (path[1] == '\0') {
                return directory;
            }
        }
        for (end = path; *end != '\0' && *end != '/'; end++) {}
        is_directory = *end != '\0';
        child = find_child(directory, path, (size_t)(end - path), is_directory);
        if (child < 0)
            return -1;
        if (!is_directory)
            return child;
        directory = child;
        path = (char*)end + 1;
    }
}

/* The path from the root that a path names by convert_path's walk, whether anything is there or not; 0 when it
   does not fit SL_FS_PATH_SIZE bytes. */
static int resolve_path(char* out, const char* path) {
    size_t length = strlen(entry_path(current_directory));
    if (length + 1 > SL_FS_PATH_SIZE)
        return 0;
    memcpy(out, entry_path(current_directory), length + 1);
    for (;;) {
        const char* end;
        size_t size;
        if (*path == '\0')
            return 1;
        if (*path == '/') {
            length = 0;
            path++;
            out[0] = '\0';
            continue;
        }
        for (end = path; *end != '\0' && *end != '/'; end++) {}
        size = (size_t)(end - path);
        if (size == 2 && path[0] == '.' && path[1] == '.') {
            while (length > 0 && out[length - 1] != '/')
                length--;
            if (length > 0)
                length--;
        } else if (size != 1 || path[0] != '.') {
            const size_t separator = length != 0;
            if (length + separator + size + 1 > SL_FS_PATH_SIZE)
                return 0;
            if (separator)
                out[length++] = '/';
            memcpy(out + length, path, size);
            length += size;
        }
        out[length] = '\0';
        if (*end == '\0')
            return 1;
        path = end + 1;
    }
}

/* Reports a path convert_path did not find, as this file's first comment says. */
static void report_missing(const char* function, const char* asked) {
    char path[SL_FS_PATH_SIZE]; /* from the root */
    char full[SL_FS_PATH_SIZE]; /* sl_fs's */
    sl_fs_left_info info = {SL_SIZE(sl_fs_left_info)};
    /* Without a path there is nothing to ask of sl_fs: NULL, no disc, or a name too long to be a file's. */
    const int has_path = asked != NULL && entry_count != 0 && resolve_path(path, asked) && fs_path(full, path);
    uint32_t hash = 2166136261u;
    int logged = 0;
    int full_now = 0;
    int disabled;
    int32_t i;
    const char* c;
    if (!has_path)
        snprintf(full, sizeof full, "%s", asked != NULL ? asked : "(null)");
    for (c = full; *c != '\0'; c++)
        hash = (hash ^ (uint32_t)(unsigned char)fold(*c)) * 16777619u;
    disabled = sl_os_irq_disable();
    for (i = 0; i < missing_count && !logged; i++)
        logged = missing_names[i] == hash;
    sl_os_irq_restore(disabled);
    if (logged)
        return;
    if (!has_path || sl_fs_left_out(full, &info) != SL_OK) {
        info.reason[0] = '\0';
    } else if (info.pending && !info.deferred) {
        SL_ERROR("dvd",
                 "%s(): '%s' is not in the package: the port does not convert it yet (%s). The game cannot go on "
                 "without a file the disc has.",
                 function, full, info.reason);
        sl_log_flush();
        abort();
    }
    disabled = sl_os_irq_disable();
    if (missing_count < MISSING_NAMES) {
        missing_names[missing_count++] = hash;
        full_now = missing_count == MISSING_NAMES;
    } else {
        logged = 1;
    }
    sl_os_irq_restore(disabled);
    if (logged)
        return;
    if (info.reason[0] != '\0' && info.pending)
        SL_ERROR("dvd",
                 "%s(): '%s' is not in the package: the port does not convert it yet (%s). The game goes on until "
                 "what uses the file, which fails.",
                 function, full, info.reason);
    else if (info.reason[0] != '\0')
        SL_INFO("dvd", "%s(): '%s' is not in the package: the port has no use for it (%s)", function, full,
                info.reason);
    else
        SL_WARN("dvd", "%s(): '%s' was not found (each name is logged once)", function, full);
    if (full_now)
        SL_WARN("dvd", "%d names were not found; further ones are not logged", MISSING_NAMES);
}

int32_t DVDConvertPathToEntrynum(char* path) {
    const int32_t found = convert_path(path);
    if (found < 0)
        report_missing("DVDConvertPathToEntrynum", path);
    return found;
}

int DVDFastOpen(int32_t entrynum, sl_dolphin_sdk_dvd_file_info* file_info) {
    DVDInit();
    if (file_info == NULL || entrynum < 0 || entrynum >= entry_count || entries[entrynum].is_directory)
        return 0;
    file_info->start_addr = entries[entrynum].position;
    file_info->length = entries[entrynum].length;
    file_info->callback = NULL;
    file_info->cb.state = STATE_END;
    return 1;
}

int DVDOpen(char* file_name, sl_dolphin_sdk_dvd_file_info* file_info) {
    const int32_t found = convert_path(file_name);
    if (found < 0) {
        report_missing("DVDOpen", file_name);
        return 0;
    }
    return DVDFastOpen(found, file_info);
}

int DVDChangeDir(char* dir_name) {
    const int32_t found = convert_path(dir_name);
    if (found < 0) {
        report_missing("DVDChangeDir", dir_name);
        return 0;
    }
    if (!entries[found].is_directory)
        return 0;
    current_directory = found;
    return 1;
}

/* The file at a disc position, by binary search of the positions. */
static int32_t file_at(uint32_t position) {
    int32_t low = 0;
    int32_t high = file_count;
    while (low < high) {
        const int32_t middle = low + (high - low) / 2;
        if (entries[files[middle]].position <= position)
            low = middle + 1;
        else
            high = middle;
    }
    if (low == 0)
        return -1;
    return files[low - 1];
}

/* A file of the table opened for reading; files stay open until the glue's shutdown. */
static int open_entry_slot(int32_t found, sl_file* out, int* slot_out) {
    char path[SL_FS_PATH_SIZE];
    const int disabled = sl_os_irq_disable();
    int ok = 0;
    int i;
    for (i = 0; i < OPEN_FILES; i++) {
        if (open_files[i].entry == found) {
            *out = open_files[i].file;
            if (slot_out != NULL)
                *slot_out = i;
            sl_os_irq_restore(disabled);
            return 1;
        }
    }
    if (fs_path(path, entry_path(found)) && sl_fs_open(path, 0, out) == SL_OK) {
        int pick = -1;
        for (i = 0; i < OPEN_FILES; i++) {
            const int candidate = (next_open + i) % OPEN_FILES;
            if (!open_files[candidate].in_flight) {
                pick = candidate;
                break;
            }
        }
        if (pick < 0) {
            sl_fs_close(*out);
            sl_os_irq_restore(disabled);
            return 0;
        }
        next_open = (pick + 1) % OPEN_FILES;
        if (open_files[pick].entry >= 0)
            sl_fs_close(open_files[pick].file);
        open_files[pick].entry = found;
        open_files[pick].file = *out;
        if (slot_out != NULL)
            *slot_out = pick;
        ok = 1;
    }
    sl_os_irq_restore(disabled);
    return ok;
}

static int open_entry(int32_t found, sl_file* out) { return open_entry_slot(found, out, NULL); }

/* Copies a read's bytes into addr; 0 when the area is outside the file or the file cannot be read. */
static int copy(const sl_dolphin_sdk_dvd_file_info* file_info, void* addr, int32_t length, int32_t offset,
                const char* function, int release_token) {
    int32_t found;
    sl_file file;
    size_t bytes = 0;
    sl_result result;
    if (addr == NULL || offset < 0 || (uint32_t)offset >= file_info->length || length < 0 ||
        (uint64_t)offset + (uint64_t)length >= (uint64_t)file_info->length + MIN_TRANSFER) {
        if (!warned_range) {
            SL_ERROR("dvd", "%s(): specified area is out of the file (offset %d, length %d, file %u bytes)", function,
                     (int)offset, (int)length, (unsigned)file_info->length);
            warned_range = 1;
        }
        return 0;
    }
    found = file_at(file_info->start_addr);
    if (found < 0 || entries[found].position != file_info->start_addr || !open_entry(found, &file)) {
        if (!warned_read) {
            SL_ERROR("dvd", "%s(): cannot read the file at disc position %u", function,
                     (unsigned)file_info->start_addr);
            warned_read = 1;
        }
        return 0;
    }
    if (release_token)
        sl_os_token_release();
    result = sl_fs_read(file, (uint64_t)offset, addr, (size_t)length, &bytes);
    if (release_token)
        sl_os_token_acquire();
    if (result != SL_OK) {
        if (!warned_read) {
            SL_ERROR("dvd", "%s(): cannot read the file at disc position %u", function,
                     (unsigned)file_info->start_addr);
            warned_read = 1;
        }
        return 0;
    }
    if (bytes < (size_t)length)
        memset((uint8_t*)addr + bytes, 0, (size_t)length - bytes);
    return 1;
}

static int queued(const sl_dolphin_sdk_dvd_command_block* block) {
    const sl_dolphin_sdk_dvd_command_block* b;
    for (b = queue_head; b != NULL; b = b->next) {
        if (b == block)
            return 1;
    }
    return 0;
}

static void unlink_block(sl_dolphin_sdk_dvd_command_block* block) {
    if (block->prev != NULL)
        block->prev->next = block->next;
    else
        queue_head = block->next;
    if (block->next != NULL)
        block->next->prev = block->prev;
    else
        queue_tail = block->prev;
    block->next = block->prev = NULL;
    if (queue_head != NULL && queue_head->state == STATE_WAITING)
        queue_head->state = STATE_BUSY;
}

/* The command block's callback for a read: the file's. */
static void read_done(int32_t result, sl_dolphin_sdk_dvd_command_block* block) {
    sl_dolphin_sdk_dvd_file_info* const file_info = (sl_dolphin_sdk_dvd_file_info*)block;
    if (file_info->callback != NULL)
        file_info->callback(result, file_info);
}

/* Finishes the first block of the queue. Interrupts are disabled. */
static void complete_first(void) {
    sl_dolphin_sdk_dvd_command_block* const block = queue_head;
    if (block == NULL)
        return;
    unlink_block(block);
    block->transferred_size = block->length;
    block->curr_transfer_size = 0;
    block->state = STATE_END;
    if (block->callback != NULL)
        block->callback((int32_t)block->transferred_size, block);
}

static void disc_interrupt(void* user) {
    (void)user;
    complete_first();
}

static void start_next_async(void);

static void on_async_read_done(void* user, const sl_read_result* res) {
    sl_dolphin_sdk_dvd_command_block* const block = (sl_dolphin_sdk_dvd_command_block*)user;
    const int canceled = active_canceled;
    if (active_open_slot >= 0 && active_open_slot < OPEN_FILES)
        open_files[active_open_slot].in_flight = 0;
    active_open_slot = -1;
    active_block = NULL;
    active_canceled = 0;
    if (canceled) {
        start_next_async();
        return;
    }
    if (queued(block))
        unlink_block(block);
    if (res != NULL && res->result == SL_OK) {
        if (res->bytes_read < (size_t)block->length)
            memset((uint8_t*)block->addr + res->bytes_read, 0, (size_t)block->length - res->bytes_read);
        block->transferred_size = block->length;
        block->curr_transfer_size = 0;
        block->state = STATE_END;
        if (block->callback != NULL)
            block->callback((int32_t)block->transferred_size, block);
    } else {
        if (!warned_read) {
            SL_ERROR("dvd", "DVDReadAsync(): cannot read the file at disc position %u",
                     (unsigned)((const sl_dolphin_sdk_dvd_file_info*)block)->start_addr);
            warned_read = 1;
        }
        block->curr_transfer_size = 0;
        block->state = STATE_FATAL_ERROR;
        if (block->callback != NULL)
            block->callback(RESULT_FATAL, block);
    }
    start_next_async();
}

/* Starts the head of the async queue on sl_fs's I/O worker (real-time mode). Interrupts are disabled or in IRQ. */
static void start_next_async(void) {
    while (active_block == NULL && queue_head != NULL) {
        sl_dolphin_sdk_dvd_command_block* const block = queue_head;
        const sl_dolphin_sdk_dvd_file_info* const file_info = (const sl_dolphin_sdk_dvd_file_info*)block;
        const int32_t offset = (int32_t)(block->offset - file_info->start_addr);
        const int32_t length = (int32_t)block->length;
        int32_t found;
        sl_file file;
        int slot = -1;
        sl_read_desc desc = {SL_SIZE(sl_read_desc)};
        sl_read_request req;
        if (block->addr == NULL || offset < 0 || (uint32_t)offset >= file_info->length || length < 0 ||
            (uint64_t)offset + (uint64_t)length >= (uint64_t)file_info->length + MIN_TRANSFER) {
            if (!warned_range) {
                SL_ERROR("dvd",
                         "DVDReadAsync(): specified area is out of the file (offset %d, length %d, file %u bytes)",
                         (int)offset, (int)length, (unsigned)file_info->length);
                warned_range = 1;
            }
            unlink_block(block);
            block->curr_transfer_size = 0;
            block->state = STATE_FATAL_ERROR;
            if (block->callback != NULL)
                block->callback(RESULT_FATAL, block);
            continue;
        }
        found = file_at(file_info->start_addr);
        if (found < 0 || entries[found].position != file_info->start_addr || !open_entry_slot(found, &file, &slot)) {
            if (!warned_read) {
                SL_ERROR("dvd", "DVDReadAsync(): cannot read the file at disc position %u",
                         (unsigned)file_info->start_addr);
                warned_read = 1;
            }
            unlink_block(block);
            block->curr_transfer_size = 0;
            block->state = STATE_FATAL_ERROR;
            if (block->callback != NULL)
                block->callback(RESULT_FATAL, block);
            continue;
        }
        open_files[slot].in_flight = 1;
        active_block = block;
        active_open_slot = slot;
        active_canceled = 0;
        desc.file = file;
        desc.offset = (uint64_t)offset;
        desc.buffer = block->addr;
        desc.size = (size_t)length;
        desc.callback = on_async_read_done;
        desc.user = block;
        desc.context = SL_READ_COMPLETE_INTERRUPT;
        if (sl_fs_read_async(&desc, &req) != SL_OK) {
            open_files[slot].in_flight = 0;
            active_open_slot = -1;
            active_block = NULL;
            unlink_block(block);
            block->curr_transfer_size = 0;
            block->state = STATE_FATAL_ERROR;
            if (block->callback != NULL)
                block->callback(RESULT_FATAL, block);
            continue;
        }
        return;
    }
}

/* In deterministic mode, a point where the disc's interrupt runs, on a game thread that may take it. */
static void dispatch_point(void) {
    if (!sl_os_is_deterministic() || sl_os_is_irq_active() || sl_os_thread_current().id == 0)
        return;
    (void)sl_os_irq_dispatch();
}

int32_t DVDReadPrio(sl_dolphin_sdk_dvd_file_info* file_info, void* addr, int32_t length, int32_t offset, int32_t prio) {
    sl_dolphin_sdk_dvd_command_block* block;
    int release_token;
    int ok;
    (void)prio;
    DVDInit();
    if (file_info == NULL)
        return RESULT_FATAL;
    block = &file_info->cb;
    if (queued(block)) {
        if (!warned_busy) {
            SL_ERROR("dvd", "DVDReadPrio(): the file's command block is still reading");
            warned_busy = 1;
        }
        return RESULT_FATAL;
    }
    block->next = block->prev = NULL;
    block->command = COMMAND_READ;
    block->addr = addr;
    block->length = (uint32_t)length;
    block->offset = file_info->start_addr + (uint32_t)offset;
    block->curr_transfer_size = 0;
    block->transferred_size = 0;
    release_token = 0;
    if (use_async_io() && !sl_os_is_irq_active()) {
        const sl_os_thread cur = sl_os_thread_current();
        if (cur.id != 0) {
            sl_os_thread_info info;
            memset(&info, 0, sizeof info);
            info.struct_size = sizeof info;
            if (sl_os_thread_get_info(cur, &info) == SL_OK && info.state == SL_OS_THREAD_RUNNING &&
                info.interrupts_disabled == 0)
                release_token = 1;
        }
    }
    ok = copy(file_info, addr, length, offset, "DVDRead", release_token);
    if (!ok) {
        block->state = STATE_FATAL_ERROR;
        return RESULT_FATAL;
    }
    block->transferred_size = (uint32_t)length;
    block->state = STATE_END;
    return length;
}

int DVDReadAsyncPrio(sl_dolphin_sdk_dvd_file_info* file_info, void* addr, int32_t length, int32_t offset,
                     sl_dolphin_sdk_dvd_callback callback, int32_t prio) {
    sl_dolphin_sdk_dvd_command_block* block;
    int disabled;
    (void)prio;
    DVDInit();
    if (file_info == NULL)
        return 0;
    block = &file_info->cb;
    file_info->callback = callback;
    disabled = sl_os_irq_disable();
    if (queued(block)) {
        sl_os_irq_restore(disabled);
        if (!warned_busy) {
            SL_ERROR("dvd", "DVDReadAsync(): the file's command block is still reading");
            warned_busy = 1;
        }
        return 0;
    }
    block->next = block->prev = NULL;
    block->command = COMMAND_READ;
    block->addr = addr;
    block->length = (uint32_t)length;
    block->offset = file_info->start_addr + (uint32_t)offset;
    block->transferred_size = 0;
    block->curr_transfer_size = (uint32_t)length;
    block->callback = read_done;
    if (use_async_io()) {
        block->state = queue_head == NULL ? STATE_BUSY : STATE_WAITING;
        block->prev = queue_tail;
        if (queue_tail != NULL)
            queue_tail->next = block;
        else
            queue_head = block;
        queue_tail = block;
        start_next_async();
        sl_os_irq_restore(disabled);
        return 1;
    }
    if (!copy(file_info, addr, length, offset, "DVDReadAsync", 0)) {
        block->curr_transfer_size = 0;
        block->state = STATE_FATAL_ERROR;
        read_done(RESULT_FATAL, block);
        sl_os_irq_restore(disabled);
        return 1;
    }
    if (irq.id == 0) {
        sl_os_irq_desc desc = {SL_SIZE(sl_os_irq_desc)};
        desc.fn = disc_interrupt;
        desc.user = NULL;
        desc.name = "dvd";
        irq = sl_os_irq_create(&desc);
    }
    block->state = queue_head == NULL ? STATE_BUSY : STATE_WAITING;
    block->prev = queue_tail;
    if (queue_tail != NULL)
        queue_tail->next = block;
    else
        queue_head = block;
    queue_tail = block;
    if (irq.id == 0 || sl_os_irq_raise(irq) != SL_OK) {
        /* No interrupt to finish it: the read finishes now, and every read queued before it. */
        while (queue_head != NULL && queued(block))
            complete_first();
    }
    sl_os_irq_restore(disabled);
    return 1;
}

int32_t DVDCancel(volatile sl_dolphin_sdk_dvd_command_block* volatile_block) {
    sl_dolphin_sdk_dvd_command_block* const block = (sl_dolphin_sdk_dvd_command_block*)volatile_block;
    int disabled;
    if (block == NULL)
        return -1;
    disabled = sl_os_irq_disable();
    if (block == active_block) {
        active_canceled = 1;
        if (queued(block))
            unlink_block(block);
        if (!sl_os_is_irq_active() && sl_os_thread_current().id != 0 && !disabled) {
            sl_os_irq_restore(disabled);
            for (;;) {
                const int d = sl_os_irq_disable();
                const int done = active_block != block;
                sl_os_irq_restore(d);
                if (done)
                    break;
                /* Keep the sonar/os CPU token while yielding the host thread so lower-priority busy-wait OS threads
                   (such as CRI ADX's adx_lock guard thread) cannot starve the caller before the I/O worker raises
                   fs_irq; sl_os_irq_dispatch() delivers the completion interrupt directly on this thread. */
                sl_time_sleep_ns(1000000u);
                (void)sl_os_irq_dispatch();
            }
            disabled = sl_os_irq_disable();
        }
        block->curr_transfer_size = 0;
        block->state = STATE_CANCELED;
        if (block->callback != NULL)
            block->callback(RESULT_CANCELED, block);
    } else if (queued(block)) {
        unlink_block(block);
        block->curr_transfer_size = 0;
        block->state = STATE_CANCELED;
        if (block->callback != NULL)
            block->callback(RESULT_CANCELED, block);
    }
    sl_os_irq_restore(disabled);
    return 0;
}

int DVDClose(sl_dolphin_sdk_dvd_file_info* file_info) {
    if (file_info != NULL)
        DVDCancel(&file_info->cb);
    return 1;
}

int32_t DVDGetCommandBlockStatus(const sl_dolphin_sdk_dvd_command_block* block) {
    int disabled;
    int32_t state;
    dispatch_point();
    disabled = sl_os_irq_disable();
    state = block->state == STATE_COVER_CLOSED ? STATE_BUSY : block->state;
    sl_os_irq_restore(disabled);
    return state;
}

int32_t DVDGetDriveStatus(void) {
    int disabled;
    int32_t state;
    dispatch_point();
    disabled = sl_os_irq_disable();
    state = queue_head != NULL ? queue_head->state : STATE_END;
    sl_os_irq_restore(disabled);
    return state;
}

int32_t DVDGetTransferredSize(sl_dolphin_sdk_dvd_file_info* file_info) {
    const sl_dolphin_sdk_dvd_command_block* const block = &file_info->cb;
    int disabled;
    int32_t bytes;
    dispatch_point();
    disabled = sl_os_irq_disable();
    switch (block->state) {
    case STATE_WAITING: bytes = 0; break;
    case STATE_BUSY:
        /* Deterministic mode copies when issued; real-time async mode copies on the I/O thread. */
        bytes = use_async_io() ? (int32_t)block->transferred_size
                               : (int32_t)(block->transferred_size + block->curr_transfer_size);
        break;
    default: bytes = (int32_t)block->transferred_size; break;
    }
    sl_os_irq_restore(disabled);
    return bytes;
}

int DVDCheckDisk(void) { return 1; }

sl_dolphin_sdk_dvd_disk_id* DVDGetCurrentDiskID(void) {
    DVDInit();
    return &disk_id;
}

void __DVDFSInit(void) { DVDInit(); }

int DVDOpenDir(const char* dir_name, sl_dolphin_sdk_dvd_dir* dir) {
    int32_t entrynum;
    DVDInit();
    if (dir_name == NULL || dir == NULL)
        return 0;
    entrynum = convert_path((char*)dir_name);
    if (entrynum < 0 || entrynum >= entry_count || !entries[entrynum].is_directory)
        return 0;
    dir->entry_num = (uint32_t)entrynum;
    dir->location = (uint32_t)(entrynum + 1);
    dir->next = (uint32_t)entry_count;
    return 1;
}

int DVDReadDir(sl_dolphin_sdk_dvd_dir* dir, sl_dolphin_sdk_dvd_dir_entry* dirent) {
    if (dir == NULL || dirent == NULL)
        return 0;
    while (dir->location < dir->next && dir->location < (uint32_t)entry_count) {
        const uint32_t idx = dir->location++;
        if (entries[idx].parent == (int32_t)dir->entry_num) {
            char* full = path_arena + entries[idx].path_offset;
            char* slash = strrchr(full, '/');
            dirent->entry_num = idx;
            dirent->is_dir = entries[idx].is_directory ? 1 : 0;
            dirent->name = slash != NULL ? slash + 1 : full;
            return 1;
        }
    }
    return 0;
}

int DVDCloseDir(sl_dolphin_sdk_dvd_dir* dir) {
    (void)dir;
    return 1;
}

void sl_dsdk_dvd_shutdown(void) {
    int i;
    if (irq.id != 0)
        sl_os_irq_destroy(irq);
    irq.id = 0;
    active_block = NULL;
    active_open_slot = -1;
    active_canceled = 0;
    for (i = 0; i < OPEN_FILES; i++) {
        if (initialized && open_files[i].entry >= 0)
            sl_fs_close(open_files[i].file);
        open_files[i].entry = -1;
        open_files[i].in_flight = 0;
    }
    next_open = 0;
    while (queue_head != NULL) {
        sl_dolphin_sdk_dvd_command_block* const block = queue_head;
        queue_head = block->next;
        block->next = block->prev = NULL;
    }
    queue_tail = NULL;
    forget_table();
    memset(&disk_id, 0, sizeof disk_id);
    root[0] = '\0';
    current_directory = 0;
    warned_range = warned_read = warned_busy = 0;
    missing_count = 0;
    initialized = 0;
}
